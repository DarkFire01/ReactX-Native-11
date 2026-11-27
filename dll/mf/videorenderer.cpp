/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Enhanced video renderer media sink and its activate; the mixer and presenter come from evr.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <d3d9.h>
#include <dxva2api.h>
#include <strmif.h>
#include <evcode.h>
#include <uuids.h>

#include <deque>
#include <memory>

/* Samples a stream keeps requested ahead of the mixer */
#define MF_EVR_REQUEST_DEPTH        2

/* How soon a sample the mixer turned away is offered again, in milliseconds */
#define MF_EVR_RETRY_MS             5

/* Creates an evr.dll class, from the ReactX copy next to this module when there is one */
static
HRESULT
MfCreateEvrClass(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RxComPtr<IClassFactory> Factory;
    LPFNGETCLASSOBJECT GetClassObject;
    HMODULE Module;

    *Object = nullptr;

    Module = RxMfLoadSibling(L"evr.dll");
    if (Module != NULL)
    {
        GetClassObject = reinterpret_cast<LPFNGETCLASSOBJECT>(GetProcAddress(Module, "DllGetClassObject"));
        if (GetClassObject != nullptr && SUCCEEDED(GetClassObject(Clsid, IID_PPV_ARGS(Factory.Put()))))
            return Factory->CreateInstance(nullptr, Riid, Object);
    }
    return CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, Riid, Object);
}

class MfVideoRenderer;

/* The renderer takes uncompressed video only, where every sample stands alone */
static
BOOLEAN
MfIsRenderableType(
    _In_ IMFMediaType* Type)
{
    GUID Major = GUID_NULL;

    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video)
        return FALSE;
    return MFGetAttributeUINT32(Type, MF_MT_ALL_SAMPLES_INDEPENDENT, FALSE) != FALSE;
}

struct MfVideoItem
{
    RxComPtr<IMFSample> Sample;
    BOOLEAN IsMarker = FALSE;
    MFSTREAMSINK_MARKER_TYPE MarkerType = MFSTREAMSINK_MARKER_DEFAULT;
    PROPVARIANT Context = {};
};

/* One input of the mixer; stream 0 is the reference stream */
class MfVideoStream final :
    public IMFStreamSink,
    public IMFMediaTypeHandler,
    public IMFGetService,
    public RxMfAttributes<IMFAttributes>
{
    friend class MfVideoRenderer;

public:
    MfVideoStream(
        _In_ MfVideoRenderer* Owner,
        _In_ DWORD StreamId) : Parent(Owner), Id(StreamId)
    {
    }

    ~MfVideoStream()
    {
        for (MfVideoItem& Item : Queue)
            PropVariantClear(&Item.Context);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    HRESULT
    InitializeStream(VOID)
    {
        HRESULT hr = InitializeAttributes(2);

        if (SUCCEEDED(hr))
            hr = MFCreateEventQueue(Events.Put());
        return hr;
    }

    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override
    {
        RxComPtr<IMFMediaEventQueue> Current = Events;

        if (Removed || Current.Get() == nullptr)
            return MF_E_STREAMSINK_REMOVED;
        return Current->GetEvent(Flags, Event);
    }

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        if (Removed || Events.Get() == nullptr)
            return MF_E_STREAMSINK_REMOVED;
        return Events->BeginGetEvent(Callback, State);
    }

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override
    {
        if (Removed || Events.Get() == nullptr)
            return MF_E_STREAMSINK_REMOVED;
        return Events->EndGetEvent(Result, Event);
    }

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override
    {
        if (Removed || Events.Get() == nullptr)
            return MF_E_STREAMSINK_REMOVED;
        return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
    }

    STDMETHODIMP
    GetMediaSink(
        _Outptr_ IMFMediaSink** Sink) override;

    STDMETHODIMP
    GetIdentifier(
        _Out_ DWORD* Identifier) override
    {
        if (Identifier == nullptr)
            return E_POINTER;
        if (Removed)
            return MF_E_STREAMSINK_REMOVED;
        *Identifier = Id;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaTypeHandler(
        _Outptr_ IMFMediaTypeHandler** Handler) override
    {
        if (Handler == nullptr)
            return E_POINTER;
        *Handler = nullptr;
        if (Removed)
            return MF_E_STREAMSINK_REMOVED;
        *Handler = static_cast<IMFMediaTypeHandler*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP
    ProcessSample(
        _In_opt_ IMFSample* Sample) override;

    STDMETHODIMP
    PlaceMarker(
        _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
        _In_opt_ const PROPVARIANT* MarkerValue,
        _In_opt_ const PROPVARIANT* ContextValue) override;

    STDMETHODIMP
    Flush(VOID) override;

    STDMETHODIMP
    IsMediaTypeSupported(
        _In_ IMFMediaType* Type,
        _Outptr_opt_result_maybenull_ IMFMediaType** Closest) override;

    STDMETHODIMP
    GetMediaTypeCount(
        _Out_ DWORD* Count) override;

    STDMETHODIMP
    GetMediaTypeByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    GetCurrentMediaType(
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* Major) override
    {
        if (Major == nullptr)
            return E_POINTER;
        if (Removed)
            return MF_E_STREAMSINK_REMOVED;
        *Major = MFMediaType_Video;
        return S_OK;
    }

    /* IMFGetService: the stream hands out its sample allocator, the rest is the renderer's */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    VOID
    Post(
        _In_ MediaEventType Type,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value)
    {
        if (Events.Get() != nullptr)
            Events->QueueEventParamVar(Type, GUID_NULL, Status, Value);
    }

private:
    MfVideoRenderer* Parent;
    RxComPtr<IMFVideoSampleAllocator> Allocator;
    DWORD Id;
    BOOLEAN Removed = FALSE;
    RxComPtr<IMFMediaEventQueue> Events;
    std::deque<MfVideoItem> Queue;
    UINT32 Outstanding = 0;
    BOOLEAN HasType = FALSE;
    BOOLEAN Scrubbing = FALSE;
    BOOLEAN EndOfStreamSent = FALSE;
    std::deque<PROPVARIANT> WaitingForComplete;
};

class MfVideoRenderer final :
    public IMFMediaSink,
    public IMFVideoRenderer,
    public IMFMediaSinkPreroll,
    public IMFClockStateSink,
    public IMFGetService,
    public IMFTopologyServiceLookup,
    public IMediaEventSink,
    public IMFMediaEventGenerator,
    public IMFRateSupport,
    public IMFQualityAdvise,
    public RxMfAttributes<IMFAttributes>
{
    friend class MfVideoStream;

public:
    MfVideoRenderer() :
        RetryCallback(this, &MfVideoRenderer::OnRetry), CompleteCallback(this, &MfVideoRenderer::OnComplete),
        PresenterEventCallback(this, &MfVideoRenderer::OnPresenterEvent)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfVideoRenderer()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    /* The renderer's own attributes are its configuration switches, all off */
    HRESULT
    Initialize(VOID)
    {
        static const GUID* Switches[] =
        {
            &EVRConfig_ForceBob, &EVRConfig_AllowDropToBob, &EVRConfig_ForceThrottle, &EVRConfig_AllowDropToThrottle,
            &EVRConfig_ForceHalfInterlace, &EVRConfig_AllowDropToHalfInterlace, &EVRConfig_ForceScaling,
            &EVRConfig_AllowScaling, &EVRConfig_ForceBatching, &EVRConfig_AllowBatching,
        };
        HRESULT hr;

        hr = InitializeAttributes(_countof(Switches));
        for (const GUID* Switch : Switches)
        {
            if (SUCCEEDED(hr))
                hr = Attributes->SetUINT32(*Switch, 0);
        }
        if (SUCCEEDED(hr))
            hr = MFCreateEventQueue(Events.Put());
        if (SUCCEEDED(hr))
            hr = AddStream(0, nullptr);
        return hr;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    /* IMFMediaSink */
    STDMETHODIMP
    GetCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        if (Characteristics == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Characteristics = MEDIASINK_CAN_PREROLL | MEDIASINK_CLOCK_REQUIRED;
        return S_OK;
    }

    STDMETHODIMP
    AddStreamSink(
        _In_ DWORD Identifier,
        _In_opt_ IMFMediaType* Type,
        _Outptr_ IMFStreamSink** StreamSink) override;

    STDMETHODIMP
    RemoveStreamSink(
        _In_ DWORD Identifier) override;

    STDMETHODIMP
    GetStreamSinkCount(
        _Out_ DWORD* Count) override
    {
        RxMfLock Guard(&Lock);

        if (Count == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Count = (DWORD)Streams.size();
        return S_OK;
    }

    STDMETHODIMP
    GetStreamSinkByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        RxMfLock Guard(&Lock);

        if (StreamSink == nullptr)
            return E_POINTER;
        *StreamSink = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Index >= Streams.size())
            return MF_E_INVALIDINDEX;
        *StreamSink = Streams[Index].get();
        (*StreamSink)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    GetStreamSinkById(
        _In_ DWORD Identifier,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        RxMfLock Guard(&Lock);
        MfVideoStream* Found;

        if (StreamSink == nullptr)
            return E_POINTER;
        *StreamSink = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        Found = FindStream(Identifier);
        if (Found == nullptr)
            return MF_E_INVALIDSTREAMNUMBER;
        *StreamSink = Found;
        Found->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    SetPresentationClock(
        _In_opt_ IMFPresentationClock* NewClock) override;

    STDMETHODIMP
    GetPresentationClock(
        _Outptr_ IMFPresentationClock** CurrentClock) override
    {
        RxMfLock Guard(&Lock);

        if (CurrentClock == nullptr)
            return E_POINTER;
        *CurrentClock = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Clock.Get() == nullptr)
            return MF_E_NO_CLOCK;
        *CurrentClock = Clock.Copy();
        return S_OK;
    }

    STDMETHODIMP
    Shutdown(VOID) override;

    /* IMFVideoRenderer */
    STDMETHODIMP
    InitializeRenderer(
        _In_opt_ IMFTransform* VideoMixer,
        _In_opt_ IMFVideoPresenter* VideoPresenter) override;

    /* IMFMediaSinkPreroll */
    STDMETHODIMP
    NotifyPreroll(
        _In_ MFTIME UpcomingStartTime) override;

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG StartOffset) override;

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float NewRate) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    /* IMFTopologyServiceLookup, for the mixer and presenter */
    STDMETHODIMP
    LookupService(
        _In_ MF_SERVICE_LOOKUP_TYPE Type,
        _In_ DWORD Index,
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Out_writes_(*ObjectCount) LPVOID* Objects,
        _Inout_ DWORD* ObjectCount) override;

    /* IMediaEventSink, for the presenter */
    STDMETHODIMP
    Notify(
        _In_ long EventCode,
        _In_ LONG_PTR Param1,
        _In_ LONG_PTR Param2) override;

    /* IMFMediaEventGenerator */
    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override
    {
        RxComPtr<IMFMediaEventQueue> Current = Events;

        if (IsShutdown || Current.Get() == nullptr)
            return MF_E_SHUTDOWN;
        return Current->GetEvent(Flags, Event);
    }

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        return Events->BeginGetEvent(Callback, State);
    }

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override
    {
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        return Events->EndGetEvent(Result, Event);
    }

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override
    {
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
    }

    /* IMFRateSupport */
    STDMETHODIMP
    GetSlowestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Rate) override;

    STDMETHODIMP
    GetFastestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Rate) override;

    STDMETHODIMP
    IsRateSupported(
        _In_ BOOL Thin,
        _In_ float Rate,
        _Inout_opt_ float* Nearest) override;

    /* IMFQualityAdvise */
    STDMETHODIMP
    SetDropMode(
        _In_ MF_QUALITY_DROP_MODE Mode) override;

    STDMETHODIMP
    SetQualityLevel(
        _In_ MF_QUALITY_LEVEL Level) override;

    STDMETHODIMP
    GetDropMode(
        _Out_ MF_QUALITY_DROP_MODE* Mode) override;

    STDMETHODIMP
    GetQualityLevel(
        _Out_ MF_QUALITY_LEVEL* Level) override;

    STDMETHODIMP
    DropTime(
        _In_ LONGLONG Amount) override;

private:
    /* Unthinned playback can go as fast as the display shows frames */
    float
    FastestUnthinned(VOID);

    HRESULT
    OnPresenterEvent(
        _In_ IMFAsyncResult* Result);

    HRESULT
    AddStream(
        _In_ DWORD Identifier,
        _Outptr_opt_ MfVideoStream** Created);

    MfVideoStream*
    FindStream(
        _In_ DWORD Identifier)
    {
        for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
        {
            if (Stream->Id == Identifier)
                return Stream.get();
        }
        return nullptr;
    }

    HRESULT
    EnsureRenderer(VOID);

    HRESULT
    ConnectRenderer(VOID);

    VOID
    DisconnectRenderer(VOID);

    HRESULT
    Pump(VOID);

    VOID
    RequestSamples(
        _In_ MfVideoStream* Stream);

    VOID
    DropQueues(VOID);

    HRESULT
    OnRetry(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnComplete(
        _In_ IMFAsyncResult* Result);

    VOID
    PresenterMessage(
        _In_ MFVP_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Param)
    {
        if (Presenter.Get() != nullptr)
            Presenter->ProcessMessage(Message, Param);
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    BOOLEAN IsShutdown = FALSE;
    std::vector<std::unique_ptr<MfVideoStream>> Streams;
    RxComPtr<IMFPresentationClock> Clock;
    RxComPtr<IMFTransform> Mixer;
    RxComPtr<IMFVideoPresenter> Presenter;
    BOOLEAN Connected = FALSE;
    BOOLEAN Streaming = FALSE;
    BOOLEAN Running = FALSE;
    BOOLEAN Prerolling = FALSE;
    BOOLEAN RetryPending = FALSE;
    float Rate = 1.0f;
    MF_QUALITY_DROP_MODE DropMode = MF_DROP_MODE_NONE;
    RxComPtr<IMFMediaEventQueue> Events;
    RxMfCallback<MfVideoRenderer> RetryCallback;
    RxMfCallback<MfVideoRenderer> CompleteCallback;
    RxMfCallback<MfVideoRenderer> PresenterEventCallback;
};

STDMETHODIMP
MfVideoRenderer::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaSink))
        *Object = static_cast<IMFMediaSink*>(this);
    else if (Riid == __uuidof(IMFVideoRenderer))
        *Object = static_cast<IMFVideoRenderer*>(this);
    else if (Riid == __uuidof(IMFMediaSinkPreroll))
        *Object = static_cast<IMFMediaSinkPreroll*>(this);
    else if (Riid == __uuidof(IMFClockStateSink))
        *Object = static_cast<IMFClockStateSink*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFMediaEventGenerator))
        *Object = static_cast<IMFMediaEventGenerator*>(this);
    else if (Riid == __uuidof(IMFRateSupport))
        *Object = static_cast<IMFRateSupport*>(this);
    else if (Riid == __uuidof(IMFQualityAdvise))
        *Object = static_cast<IMFQualityAdvise*>(this);
    else if (Riid == __uuidof(IMFAttributes))
        *Object = static_cast<IMFAttributes*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

HRESULT
MfVideoRenderer::AddStream(
    _In_ DWORD Identifier,
    _Outptr_opt_ MfVideoStream** Created)
{
    std::unique_ptr<MfVideoStream> Stream(new (std::nothrow) MfVideoStream(this, Identifier));
    HRESULT hr;

    if (Created != nullptr)
        *Created = nullptr;
    if (Stream == nullptr)
        return E_OUTOFMEMORY;
    hr = Stream->InitializeStream();
    if (FAILED(hr))
        return hr;
    if (Created != nullptr)
        *Created = Stream.get();
    Streams.push_back(std::move(Stream));
    return S_OK;
}

/* Default mixer and presenter for a renderer nobody initialized */
HRESULT
MfVideoRenderer::EnsureRenderer(VOID)
{
    if (Connected)
        return S_OK;
    return InitializeRenderer(nullptr, nullptr);
}

/* Hands the device to the mixer and lets both components find their services */
HRESULT
MfVideoRenderer::ConnectRenderer(VOID)
{
    RxComPtr<IMFTopologyServiceLookupClient> MixerClient;
    RxComPtr<IMFTopologyServiceLookupClient> PresenterClient;
    RxComPtr<IMFGetService> PresenterServices;
    RxComPtr<IMFVideoDeviceID> MixerDevice;
    RxComPtr<IMFVideoDeviceID> PresenterDevice;
    RxComPtr<IUnknown> Manager;
    IID MixerId = GUID_NULL;
    IID PresenterId = GUID_NULL;
    HRESULT hr;

    if (SUCCEEDED(Mixer->QueryInterface(IID_PPV_ARGS(MixerDevice.Put()))) &&
        SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterDevice.Put()))) &&
        SUCCEEDED(MixerDevice->GetDeviceID(&MixerId)) && SUCCEEDED(PresenterDevice->GetDeviceID(&PresenterId)) &&
        MixerId != PresenterId)
    {
        return MF_E_INVALIDREQUEST;
    }

    if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterServices.Put()))) &&
        SUCCEEDED(PresenterServices->GetService(MR_VIDEO_ACCELERATION_SERVICE, __uuidof(IDirect3DDeviceManager9),
                                                Manager.PutVoid())))
    {
        Mixer->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(Manager.Get()));

        /* With a device, decoders upstream can hand over Direct3D surfaces */
        for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
        {
            Stream->SetUINT32(MF_SA_D3D_AWARE, TRUE);
            Stream->SetUINT32(MF_SA_REQUIRED_SAMPLE_COUNT, 1);
        }
    }

    hr = Mixer->QueryInterface(IID_PPV_ARGS(MixerClient.Put()));
    if (SUCCEEDED(hr))
        hr = MixerClient->InitServicePointers(this);
    if (FAILED(hr))
        return hr;

    hr = Presenter->QueryInterface(IID_PPV_ARGS(PresenterClient.Put()));
    if (SUCCEEDED(hr))
        hr = PresenterClient->InitServicePointers(this);
    if (FAILED(hr))
    {
        MixerClient->ReleaseServicePointers();
        return hr;
    }

    Connected = TRUE;
    return S_OK;
}

VOID
MfVideoRenderer::DisconnectRenderer(VOID)
{
    RxComPtr<IMFTopologyServiceLookupClient> Client;

    if (!Connected)
        return;
    Connected = FALSE;
    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Client.Put()))))
        Client->ReleaseServicePointers();
    Client.Reset();
    if (Mixer.Get() != nullptr)
    {
        Mixer->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
        if (SUCCEEDED(Mixer->QueryInterface(IID_PPV_ARGS(Client.Put()))))
            Client->ReleaseServicePointers();
    }
}

STDMETHODIMP
MfVideoRenderer::InitializeRenderer(
    _In_opt_ IMFTransform* VideoMixer,
    _In_opt_ IMFVideoPresenter* VideoPresenter)
{
    RxMfLock Guard(&Lock);
    RxComPtr<IMFTransform> NewMixer(VideoMixer);
    RxComPtr<IMFVideoPresenter> NewPresenter(VideoPresenter);
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Streaming)
        return MF_E_INVALIDREQUEST;

    /* The mixer and presenter can only change before any stream has a type */
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (Stream->HasType)
            return MF_E_INVALIDREQUEST;
    }

    if (NewMixer.Get() == nullptr)
    {
        hr = MfCreateEvrClass(CLSID_MFVideoMixer9, IID_PPV_ARGS(NewMixer.Put()));
        if (FAILED(hr))
            return hr;
    }
    if (NewPresenter.Get() == nullptr)
    {
        hr = MfCreateEvrClass(CLSID_MFVideoPresenter9, IID_PPV_ARGS(NewPresenter.Put()));
        if (FAILED(hr))
            return hr;
    }

    DisconnectRenderer();
    Mixer = NewMixer;
    Presenter = NewPresenter;
    hr = ConnectRenderer();
    if (FAILED(hr))
    {
        RX_TRACE(L"mixer and presenter did not connect (0x%08lX)", hr);
        Mixer.Reset();
        Presenter.Reset();
    }
    return hr;
}

STDMETHODIMP
MfVideoRenderer::AddStreamSink(
    _In_ DWORD Identifier,
    _In_opt_ IMFMediaType* Type,
    _Outptr_ IMFStreamSink** StreamSink)
{
    RxMfLock Guard(&Lock);
    MfVideoStream* Created;
    DWORD MixerId = Identifier;
    HRESULT hr;

    if (StreamSink == nullptr)
        return E_POINTER;
    *StreamSink = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FindStream(Identifier) != nullptr)
        return MF_E_STREAMSINK_EXISTS;

    hr = EnsureRenderer();
    if (SUCCEEDED(hr))
        hr = Mixer->AddInputStreams(1, &MixerId);
    if (FAILED(hr))
        return hr;
    hr = AddStream(Identifier, &Created);
    if (FAILED(hr))
    {
        Mixer->DeleteInputStream(Identifier);
        return hr;
    }
    if (Type != nullptr)
        Mixer->SetInputType(Identifier, Type, 0);
    *StreamSink = Created;
    Created->AddRef();
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::RemoveStreamSink(
    _In_ DWORD Identifier)
{
    RxMfLock Guard(&Lock);
    SIZE_T Index;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Identifier == 0)
        return E_INVALIDARG;

    for (Index = 0; Index < Streams.size(); Index++)
    {
        if (Streams[Index]->Id != Identifier)
            continue;
        if (Mixer.Get() != nullptr)
            Mixer->DeleteInputStream(Identifier);

        /* The stream object lives as long as the renderer; it only stops answering */
        Streams[Index]->Removed = TRUE;
        if (Streams[Index]->Events.Get() != nullptr)
            Streams[Index]->Events->Shutdown();
        return S_OK;
    }
    return MF_E_INVALIDSTREAMNUMBER;
}

STDMETHODIMP
MfVideoRenderer::SetPresentationClock(
    _In_opt_ IMFPresentationClock* NewClock)
{
    RxComPtr<IMFTopologyServiceLookupClient> Client;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (Clock.Get() != nullptr)
        Clock->RemoveClockStateSink(this);
    Clock = RxComPtr<IMFPresentationClock>(NewClock);
    if (Clock.Get() != nullptr)
        Clock->AddClockStateSink(this);

    /* The presenter picks the clock up when it looks its services up again */
    if (Connected && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Client.Put()))))
    {
        Client->ReleaseServicePointers();
        Client->InitServicePointers(this);
    }
    return S_OK;
}

VOID
MfVideoRenderer::DropQueues(VOID)
{
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        for (MfVideoItem& Item : Stream->Queue)
        {
            if (Item.IsMarker)
            {
                Stream->Post(MEStreamSinkMarker, E_ABORT, &Item.Context);
                PropVariantClear(&Item.Context);
            }
        }
        Stream->Queue.clear();
        for (PROPVARIANT& Context : Stream->WaitingForComplete)
        {
            Stream->Post(MEStreamSinkMarker, E_ABORT, &Context);
            PropVariantClear(&Context);
        }
        Stream->WaitingForComplete.clear();
        Stream->Outstanding = 0;
        Stream->EndOfStreamSent = FALSE;
    }
}

STDMETHODIMP
MfVideoRenderer::Shutdown(VOID)
{
    RxComPtr<IMFPresentationClock> OldClock;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    IsShutdown = TRUE;

    DropQueues();
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (Stream->Events.Get() != nullptr)
            Stream->Events->Shutdown();
    }
    if (Streaming)
        PresenterMessage(MFVP_MESSAGE_ENDSTREAMING, 0);
    Streaming = FALSE;
    if (Events.Get() != nullptr)
        Events->Shutdown();
    DisconnectRenderer();
    MFShutdownObject(Presenter.Get());
    MFShutdownObject(Mixer.Get());
    Presenter.Reset();
    Mixer.Reset();
    OldClock = Clock;
    Clock.Reset();
    if (OldClock.Get() != nullptr)
        OldClock->RemoveClockStateSink(this);
    return S_OK;
}

VOID
MfVideoRenderer::RequestSamples(
    _In_ MfVideoStream* Stream)
{
    SIZE_T Queued = 0;

    if ((!Running && !Prerolling) || Stream->Removed || (Rate == 0.0f && !Stream->Scrubbing))
        return;
    for (const MfVideoItem& Item : Stream->Queue)
    {
        if (Item.IsMarker)
            return;
        Queued++;
    }
    while (Stream->Outstanding + Queued < MF_EVR_REQUEST_DEPTH)
    {
        Stream->Outstanding++;
        Stream->Post(MEStreamSinkRequestSample, S_OK, nullptr);
    }
}

/* Moves queued samples into the mixer in order; markers fire once the samples before them are in */
HRESULT
MfVideoRenderer::Pump(VOID)
{
    BOOLEAN Blocked = FALSE;
    HRESULT Failure = S_OK;
    HRESULT hr;

    if (Mixer.Get() == nullptr)
        return S_OK;

    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        while (!Stream->Queue.empty())
        {
            MfVideoItem& Head = Stream->Queue.front();

            if (Head.IsMarker)
            {
                if (Head.MarkerType == MFSTREAMSINK_MARKER_ENDOFSEGMENT && Stream->Id == 0 && Presenter.Get() != nullptr)
                {
                    /* The presenter says when the last frame is up; the marker waits for that */
                    Stream->WaitingForComplete.push_back(Head.Context);
                    Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
                    PresenterMessage(MFVP_MESSAGE_ENDOFSTREAM, 0);
                    Stream->EndOfStreamSent = TRUE;
                }
                else
                {
                    Stream->Post(MEStreamSinkMarker, S_OK, &Head.Context);
                    PropVariantClear(&Head.Context);
                }
                Stream->Queue.pop_front();
                continue;
            }

            if (!Running && !Prerolling)
                break;
            hr = Mixer->ProcessInput(Stream->Id, Head.Sample.Get(), 0);
            if (hr == MF_E_NOTACCEPTING)
            {
                Blocked = TRUE;
                break;
            }
            if (FAILED(hr))
            {
                /* The sample is dropped and its sender hears why */
                RX_TRACE(L"mixer refused a sample (0x%08lX)", hr);
                if (SUCCEEDED(Failure))
                    Failure = hr;
                Stream->Queue.pop_front();
                continue;
            }
            Stream->Queue.pop_front();
            PresenterMessage(MFVP_MESSAGE_PROCESSINPUTNOTIFY, 0);
            if (Prerolling && Stream->Id == 0)
            {
                Prerolling = FALSE;
                Stream->Post(MEStreamSinkPrerolled, S_OK, nullptr);
            }
            RequestSamples(Stream.get());
        }
    }

    if (Blocked && !RetryPending)
    {
        RetryPending = TRUE;
        if (FAILED(MFScheduleWorkItem(&RetryCallback, nullptr, -MF_EVR_RETRY_MS, nullptr)))
            RetryPending = FALSE;
    }
    return Failure;
}

HRESULT
MfVideoRenderer::OnRetry(
    _In_ IMFAsyncResult* Result)
{
    RxMfLock Guard(&Lock);

    UNREFERENCED_PARAMETER(Result);

    RetryPending = FALSE;
    if (!IsShutdown)
        Pump();
    return S_OK;
}

/* Runs on a work queue so the presenter's thread never waits on the renderer's lock */
HRESULT
MfVideoRenderer::OnComplete(
    _In_ IMFAsyncResult* Result)
{
    RxMfLock Guard(&Lock);
    MfVideoStream* Stream;

    if (IsShutdown)
        return S_OK;
    Stream = FindStream(0);
    if (Stream == nullptr)
        return S_OK;
    while (!Stream->WaitingForComplete.empty())
    {
        Stream->Post(MEStreamSinkMarker, Result->GetStatus(), &Stream->WaitingForComplete.front());
        PropVariantClear(&Stream->WaitingForComplete.front());
        Stream->WaitingForComplete.pop_front();
    }
    Stream->EndOfStreamSent = FALSE;
    return S_OK;
}

/* Scrub pictures and the mixer asking for input */
HRESULT
MfVideoRenderer::OnPresenterEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IUnknown> Object;
    RxComPtr<IMFMediaEvent> Event;
    RxMfLock Guard(&Lock);
    MfVideoStream* Stream;
    PROPVARIANT Value;
    HRESULT Code = 0;

    if (IsShutdown || FAILED(Result->GetObject(Object.Put())) ||
        FAILED(Object->QueryInterface(IID_PPV_ARGS(Event.Put()))))
    {
        return S_OK;
    }
    Event->GetStatus(&Code);
    PropVariantInit(&Value);
    Event->GetValue(&Value);

    switch ((long)Code)
    {
    case EC_SCRUB_TIME:
        /* The step that carried the scrub completes too; only the scrub time counts */
        Stream = FindStream(0);
        if (Stream != nullptr && Stream->Scrubbing && Rate == 0.0f)
        {
            Stream->Scrubbing = FALSE;
            Stream->Post(MEStreamSinkScrubSampleComplete, S_OK, &Value);
        }
        break;
    case EC_SAMPLE_NEEDED:
        Stream = FindStream((DWORD)Value.hVal.QuadPart);
        if (Stream != nullptr && Stream->Queue.empty() && Stream->Outstanding == 0)
            RequestSamples(Stream);
        break;
    default:
        break;
    }
    PropVariantClear(&Value);
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::GetSlowestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* SlowestRate)
{
    UNREFERENCED_PARAMETER(Direction);
    UNREFERENCED_PARAMETER(Thin);

    if (SlowestRate == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *SlowestRate = 0.0f;
    return S_OK;
}

float
MfVideoRenderer::FastestUnthinned(VOID)
{
    RxComPtr<IMFMediaType> Type;
    DEVMODEW Mode = {};
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    DWORD Refresh;

    Mode.dmSize = sizeof(Mode);
    if (Mixer.Get() == nullptr || FAILED(Mixer->GetInputCurrentType(0, Type.Put())) ||
        FAILED(MFGetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, &Numerator, &Denominator)) || Numerator == 0 ||
        Denominator == 0 || !EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &Mode) || Mode.dmDisplayFrequency <= 1)
    {
        return FLT_MAX;
    }
    /* Fractional refresh rates such as 59.94 Hz come back one short of the nominal rate */
    Refresh = Mode.dmDisplayFrequency;
    if ((Refresh + 1) % 24 == 0 || (Refresh + 1) % 30 == 0)
        Refresh++;
    return (float)Refresh * Denominator / Numerator;
}

STDMETHODIMP
MfVideoRenderer::GetFastestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* FastestRate)
{
    RxMfLock Guard(&Lock);

    if (FastestRate == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *FastestRate = Thin ? FLT_MAX : FastestUnthinned();
    if (Direction == MFRATE_REVERSE)
        *FastestRate = -*FastestRate;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::IsRateSupported(
    _In_ BOOL Thin,
    _In_ float NewRate,
    _Inout_opt_ float* Nearest)
{
    RxMfLock Guard(&Lock);
    float Fastest;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Fastest = Thin ? FLT_MAX : FastestUnthinned();
    if (NewRate > Fastest || NewRate < -Fastest)
    {
        if (Nearest != nullptr)
            *Nearest = NewRate > 0.0f ? Fastest : -Fastest;
        return MF_E_UNSUPPORTED_RATE;
    }
    if (Nearest != nullptr)
        *Nearest = NewRate;
    return S_OK;
}

/* The renderer drops at most at the first level and runs at normal quality only */
STDMETHODIMP
MfVideoRenderer::SetDropMode(
    _In_ MF_QUALITY_DROP_MODE Mode)
{
    if (Mode > MF_DROP_MODE_1)
        return MF_E_NO_MORE_DROP_MODES;
    DropMode = Mode;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::SetQualityLevel(
    _In_ MF_QUALITY_LEVEL Level)
{
    if (Level != MF_QUALITY_NORMAL)
        return MF_E_NO_MORE_QUALITY_LEVELS;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::GetDropMode(
    _Out_ MF_QUALITY_DROP_MODE* Mode)
{
    if (Mode == nullptr)
        return E_POINTER;
    *Mode = DropMode;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::GetQualityLevel(
    _Out_ MF_QUALITY_LEVEL* Level)
{
    if (Level == nullptr)
        return E_POINTER;
    *Level = MF_QUALITY_NORMAL;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::DropTime(
    _In_ LONGLONG Amount)
{
    UNREFERENCED_PARAMETER(Amount);

    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::NotifyPreroll(
    _In_ MFTIME UpcomingStartTime)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    UNREFERENCED_PARAMETER(UpcomingStartTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = EnsureRenderer();
    if (FAILED(hr))
        return hr;
    if (!Streaming)
    {
        PresenterMessage(MFVP_MESSAGE_BEGINSTREAMING, 0);
        Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        Streaming = TRUE;
    }
    Prerolling = TRUE;
    RequestSamples(FindStream(0));
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::OnClockStart(
    _In_ MFTIME SystemTime,
    _In_ LONGLONG StartOffset)
{
    RxComPtr<IMFClockStateSink> PresenterClock;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = EnsureRenderer();
    if (FAILED(hr))
        return hr;

    if (!Streaming)
    {
        PresenterMessage(MFVP_MESSAGE_BEGINSTREAMING, 0);
        Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        Streaming = TRUE;
    }
    if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterClock.Put()))))
        PresenterClock->OnClockStart(SystemTime, StartOffset);

    Running = TRUE;
    Prerolling = FALSE;

    /* At rate zero a start is a scrub: the presenter shows one picture and says when */
    if (Rate == 0.0f)
        PresenterMessage(MFVP_MESSAGE_STEP, 1);
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (Stream->Removed)
            continue;
        Stream->Scrubbing = Rate == 0.0f && Stream->Id == 0;
        Stream->Post(MEStreamSinkStarted, S_OK, nullptr);
        RequestSamples(Stream.get());
    }
    Pump();
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::OnClockStop(
    _In_ MFTIME SystemTime)
{
    RxComPtr<IMFClockStateSink> PresenterClock;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    Running = FALSE;
    Prerolling = FALSE;
    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterClock.Put()))))
        PresenterClock->OnClockStop(SystemTime);
    if (Mixer.Get() != nullptr)
        Mixer->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    PresenterMessage(MFVP_MESSAGE_FLUSH, 0);
    if (Streaming)
    {
        PresenterMessage(MFVP_MESSAGE_ENDSTREAMING, 0);
        if (Mixer.Get() != nullptr)
            Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        Streaming = FALSE;
    }
    DropQueues();
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (!Stream->Removed)
            Stream->Post(MEStreamSinkStopped, S_OK, nullptr);
    }
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::OnClockPause(
    _In_ MFTIME SystemTime)
{
    RxComPtr<IMFClockStateSink> PresenterClock;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    Running = FALSE;
    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterClock.Put()))))
        PresenterClock->OnClockPause(SystemTime);
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (!Stream->Removed)
            Stream->Post(MEStreamSinkPaused, S_OK, nullptr);
    }
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::OnClockRestart(
    _In_ MFTIME SystemTime)
{
    RxComPtr<IMFClockStateSink> PresenterClock;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    /* Resuming at rate zero scrubs to the picture already up, which the presenter reports */
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
        Stream->Scrubbing = !Stream->Removed && Rate == 0.0f && Stream->Id == 0;
    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterClock.Put()))))
        PresenterClock->OnClockRestart(SystemTime);
    Running = TRUE;
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (Stream->Removed)
            continue;
        Stream->Post(MEStreamSinkStarted, S_OK, nullptr);
        RequestSamples(Stream.get());
    }
    Pump();
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::OnClockSetRate(
    _In_ MFTIME SystemTime,
    _In_ float NewRate)
{
    RxComPtr<IMFClockStateSink> PresenterClock;
    RxMfLock Guard(&Lock);
    PROPVARIANT Value;

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(PresenterClock.Put()))))
        PresenterClock->OnClockSetRate(SystemTime, NewRate);
    Rate = NewRate;
    PropVariantInit(&Value);
    Value.vt = VT_R4;
    Value.fltVal = NewRate;
    for (const std::unique_ptr<MfVideoStream>& Stream : Streams)
    {
        if (!Stream->Removed)
            Stream->Post(MEStreamSinkRateChanged, S_OK, &Value);
    }
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IMFGetService> Services;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;

    hr = EnsureRenderer();
    if (FAILED(hr))
        return hr;

    if (Service == MR_VIDEO_MIXER_SERVICE)
    {
        if (SUCCEEDED(Mixer->QueryInterface(IID_PPV_ARGS(Services.Put()))))
            return Services->GetService(Service, Riid, Object);
        return Mixer->QueryInterface(Riid, Object);
    }

    if (Service == MR_VIDEO_RENDER_SERVICE || Service == MR_VIDEO_ACCELERATION_SERVICE)
    {
        if (Service == MR_VIDEO_RENDER_SERVICE && Riid == __uuidof(IMFVideoRenderer))
            return QueryInterface(Riid, Object);
        if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
        {
            hr = Services->GetService(Service, Riid, Object);
            if (SUCCEEDED(hr) || Service == MR_VIDEO_ACCELERATION_SERVICE)
                return hr;
        }
        return Presenter->QueryInterface(Riid, Object);
    }

    return MF_E_UNSUPPORTED_SERVICE;
}

STDMETHODIMP
MfVideoRenderer::LookupService(
    _In_ MF_SERVICE_LOOKUP_TYPE Type,
    _In_ DWORD Index,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Out_writes_(*ObjectCount) LPVOID* Objects,
    _Inout_ DWORD* ObjectCount)
{
    RxComPtr<IMFGetService> Services;
    HRESULT hr = MF_E_NOT_FOUND;

    UNREFERENCED_PARAMETER(Type);

    if (Objects == nullptr || ObjectCount == nullptr)
        return E_POINTER;
    if (*ObjectCount == 0 || Index != 0)
        return MF_E_NOT_FOUND;
    Objects[0] = nullptr;

    if (Service == MR_VIDEO_RENDER_SERVICE)
    {
        if (Riid == __uuidof(IMediaEventSink))
        {
            Objects[0] = static_cast<IMediaEventSink*>(this);
            AddRef();
            hr = S_OK;
        }
        else if (Riid == __uuidof(IMFClock))
        {
            hr = Clock.Get() != nullptr ? Clock->QueryInterface(Riid, &Objects[0]) : MF_E_NOT_FOUND;
        }
        else if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
        {
            hr = Services->GetService(Service, Riid, &Objects[0]);
        }
    }
    else if (Service == MR_VIDEO_MIXER_SERVICE)
    {
        if (Mixer.Get() != nullptr)
            hr = Mixer->QueryInterface(Riid, &Objects[0]);
    }
    else if (Service == MR_VIDEO_ACCELERATION_SERVICE)
    {
        if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
            hr = Services->GetService(Service, Riid, &Objects[0]);
    }

    if (FAILED(hr))
    {
        Objects[0] = nullptr;
        return MF_E_NOT_FOUND;
    }
    *ObjectCount = 1;
    return S_OK;
}

STDMETHODIMP
MfVideoRenderer::Notify(
    _In_ long EventCode,
    _In_ LONG_PTR Param1,
    _In_ LONG_PTR Param2)
{
    RxComPtr<IMFAsyncResult> Result;

    UNREFERENCED_PARAMETER(Param2);

    PROPVARIANT Value;

    switch (EventCode)
    {
    case EC_COMPLETE:
        if (SUCCEEDED(MFCreateAsyncResult(nullptr, &CompleteCallback, nullptr, Result.Put())))
        {
            Result->SetStatus((HRESULT)Param1);
            MFPutWorkItemEx(MFASYNC_CALLBACK_QUEUE_STANDARD, Result.Get());
        }
        break;
    case EC_SCRUB_TIME:
    case EC_SAMPLE_NEEDED:
        /* Handled on a work queue: the event code and its parameter travel in the result's object */
        PropVariantInit(&Value);
        Value.vt = VT_I8;
        Value.hVal.QuadPart = (EventCode == EC_SCRUB_TIME) ? (LONGLONG)(((ULONGLONG)(ULONG)Param2 << 32) | (ULONG)Param1)
                                                           : (LONGLONG)Param1;
        {
            RxComPtr<IMFMediaEvent> Event;

            if (SUCCEEDED(MFCreateMediaEvent(MEExtendedType, GUID_NULL, (HRESULT)EventCode, &Value, Event.Put())) &&
                SUCCEEDED(MFCreateAsyncResult(Event.Get(), &PresenterEventCallback, nullptr, Result.Put())))
            {
                MFPutWorkItemEx(MFASYNC_CALLBACK_QUEUE_STANDARD, Result.Get());
            }
        }
        break;
    case EC_ERRORABORT:
        RX_TRACE(L"presenter aborted (0x%08lX)", (HRESULT)Param1);
        break;
    default:
        break;
    }
    return S_OK;
}

/* Stream */

STDMETHODIMP
MfVideoStream::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFStreamSink) || Riid == __uuidof(IMFMediaEventGenerator))
        *Object = static_cast<IMFStreamSink*>(this);
    else if (Riid == __uuidof(IMFMediaTypeHandler))
        *Object = static_cast<IMFMediaTypeHandler*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFAttributes))
        *Object = static_cast<IMFAttributes*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP
MfVideoStream::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    using AllocatorFunction = HRESULT (STDAPICALLTYPE *)(REFIID, void**);
    RxComPtr<IMFGetService> PresenterServices;
    RxComPtr<IUnknown> Manager;
    AllocatorFunction CreateAllocator;
    HMODULE Module;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Service != MR_VIDEO_ACCELERATION_SERVICE || Riid != __uuidof(IMFVideoSampleAllocator))
        return Parent->GetService(Service, Riid, Object);

    RxMfLock Guard(&Parent->Lock);

    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    if (Allocator.Get() == nullptr)
    {
        hr = Parent->EnsureRenderer();
        if (FAILED(hr))
            return hr;

        Module = RxMfLoadSibling(L"evr.dll");
        if (Module == NULL)
            Module = LoadLibraryExW(L"evr.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        CreateAllocator = Module != NULL
                              ? reinterpret_cast<AllocatorFunction>(GetProcAddress(Module, "MFCreateVideoSampleAllocator"))
                              : nullptr;
        if (CreateAllocator == nullptr)
            return MF_E_UNSUPPORTED_SERVICE;
        hr = CreateAllocator(IID_PPV_ARGS(Allocator.Put()));
        if (SUCCEEDED(hr) && SUCCEEDED(Parent->Presenter->QueryInterface(IID_PPV_ARGS(PresenterServices.Put()))) &&
            SUCCEEDED(PresenterServices->GetService(MR_VIDEO_ACCELERATION_SERVICE, __uuidof(IDirect3DDeviceManager9),
                                                    Manager.PutVoid())))
        {
            hr = Allocator->SetDirectXManager(Manager.Get());
        }
        if (FAILED(hr))
        {
            Allocator.Reset();
            return hr;
        }
    }
    return Allocator->QueryInterface(Riid, Object);
}

STDMETHODIMP_(ULONG)
MfVideoStream::AddRef(VOID)
{
    return Parent->AddRef();
}

STDMETHODIMP_(ULONG)
MfVideoStream::Release(VOID)
{
    return Parent->Release();
}

STDMETHODIMP
MfVideoStream::GetMediaSink(
    _Outptr_ IMFMediaSink** Sink)
{
    if (Sink == nullptr)
        return E_POINTER;
    *Sink = nullptr;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Sink = static_cast<IMFMediaSink*>(Parent);
    Parent->AddRef();
    return S_OK;
}

STDMETHODIMP
MfVideoStream::ProcessSample(
    _In_opt_ IMFSample* Sample)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxMfLock Guard(&Parent->Lock);
    MfVideoItem Item;
    HRESULT hr;

    if (Sample == nullptr)
        return E_POINTER;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;

    /* Surfaces and plain memory are both taken, the mixer uploads memory samples itself */
    hr = Sample->GetBufferByIndex(0, Buffer.Put());
    if (FAILED(hr))
    {
        /* The request it answered is asked again */
        if (Outstanding != 0)
            Outstanding--;
        Parent->RequestSamples(this);
        return hr;
    }

    Item.Sample = RxComPtr<IMFSample>(Sample);
    Queue.push_back(Item);
    if (Outstanding != 0)
        Outstanding--;
    return Parent->Pump();
}

STDMETHODIMP
MfVideoStream::PlaceMarker(
    _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
    _In_opt_ const PROPVARIANT* MarkerValue,
    _In_opt_ const PROPVARIANT* ContextValue)
{
    RxMfLock Guard(&Parent->Lock);
    MfVideoItem Item;

    UNREFERENCED_PARAMETER(MarkerValue);

    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;

    Item.IsMarker = TRUE;
    Item.MarkerType = MarkerType;
    if (ContextValue != nullptr)
        PropVariantCopy(&Item.Context, ContextValue);
    Queue.push_back(Item);
    Parent->Pump();
    return S_OK;
}

STDMETHODIMP
MfVideoStream::Flush(VOID)
{
    RxMfLock Guard(&Parent->Lock);

    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;

    for (MfVideoItem& Item : Queue)
    {
        if (Item.IsMarker)
        {
            Post(MEStreamSinkMarker, E_ABORT, &Item.Context);
            PropVariantClear(&Item.Context);
        }
    }
    Queue.clear();
    Outstanding = 0;
    if (Parent->Mixer.Get() != nullptr && Id == 0)
        Parent->Mixer->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    if (Id == 0)
        Parent->PresenterMessage(MFVP_MESSAGE_FLUSH, 0);
    Parent->RequestSamples(this);
    return S_OK;
}

STDMETHODIMP
MfVideoStream::IsMediaTypeSupported(
    _In_ IMFMediaType* Type,
    _Outptr_opt_result_maybenull_ IMFMediaType** Closest)
{
    RxMfLock Guard(&Parent->Lock);
    HRESULT hr;

    if (Closest != nullptr)
        *Closest = nullptr;
    if (Type == nullptr)
        return E_POINTER;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    hr = Parent->EnsureRenderer();
    if (FAILED(hr))
        return hr;
    if (!MfIsRenderableType(Type))
        return MF_E_INVALIDMEDIATYPE;
    hr = Parent->Mixer->SetInputType(Id, Type, MFT_SET_TYPE_TEST_ONLY);
    return FAILED(hr) ? MF_E_INVALIDMEDIATYPE : S_OK;
}

STDMETHODIMP
MfVideoStream::GetMediaTypeCount(
    _Out_ DWORD* Count)
{
    RxComPtr<IMFMediaType> Type;
    RxMfLock Guard(&Parent->Lock);
    DWORD Index;

    if (Count == nullptr)
        return E_POINTER;
    *Count = 0;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    if (FAILED(Parent->EnsureRenderer()))
        return S_OK;
    for (Index = 0; SUCCEEDED(Parent->Mixer->GetInputAvailableType(Id, Index, Type.Put())); Index++)
        Type.Reset();
    *Count = Index;
    return S_OK;
}

STDMETHODIMP
MfVideoStream::GetMediaTypeByIndex(
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    RxMfLock Guard(&Parent->Lock);
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    hr = Parent->EnsureRenderer();
    if (FAILED(hr))
        return hr;
    hr = Parent->Mixer->GetInputAvailableType(Id, Index, Type);
    return FAILED(hr) ? MF_E_NO_MORE_TYPES : hr;
}

STDMETHODIMP
MfVideoStream::SetCurrentMediaType(
    _In_ IMFMediaType* Type)
{
    RxMfLock Guard(&Parent->Lock);
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    hr = Parent->EnsureRenderer();
    if (FAILED(hr))
        return hr;
    if (!MfIsRenderableType(Type))
        return MF_E_INVALIDMEDIATYPE;
    hr = Parent->Mixer->SetInputType(Id, Type, 0);
    if (FAILED(hr))
        return MF_E_INVALIDMEDIATYPE;
    HasType = TRUE;
    if (Id == 0)
        Parent->PresenterMessage(MFVP_MESSAGE_INVALIDATEMEDIATYPE, 0);
    return S_OK;
}

STDMETHODIMP
MfVideoStream::GetCurrentMediaType(
    _Outptr_ IMFMediaType** Type)
{
    RxMfLock Guard(&Parent->Lock);
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Removed || Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    hr = Parent->EnsureRenderer();
    if (FAILED(hr))
        return hr;
    return Parent->Mixer->GetInputCurrentType(Id, Type);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateVideoRenderer(
    _In_ REFIID Riid,
    _Outptr_result_maybenull_ void** Renderer)
{
    MfVideoRenderer* Created;
    HRESULT hr;

    if (Renderer == nullptr)
        return E_POINTER;
    *Renderer = nullptr;

    Created = new (std::nothrow) MfVideoRenderer;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (SUCCEEDED(hr))
        hr = Created->QueryInterface(Riid, Renderer);
    Created->Release();
    return hr;
}

/* Creates the EVR with the mixer and presenter its attributes name, on the window it was made for */
class MfVideoRendererActivate final : public RxMfAttributes<IMFActivate>
{
public:
    explicit
    MfVideoRendererActivate(
        _In_opt_ HWND VideoWindow) : Window(VideoWindow)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfVideoRendererActivate()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        HRESULT hr = InitializeAttributes(1);

        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT64(MF_ACTIVATE_VIDEO_WINDOW, (UINT64)(ULONG_PTR)Window);
        return hr;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAttributes) || Riid == __uuidof(IMFActivate))
        {
            *Object = static_cast<IMFActivate*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    ActivateObject(
        _In_ REFIID Riid,
        _Outptr_ void** Object) override
    {
        RxComPtr<IMFVideoRenderer> Renderer;
        RxComPtr<IMFTransform> Mixer;
        RxComPtr<IMFVideoPresenter> Presenter;
        RxComPtr<IMFGetService> Services;
        RxComPtr<IMFVideoDisplayControl> Display;
        RxMfLock Guard(&Lock);
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (Sink.Get() == nullptr)
        {
            hr = MFCreateVideoRenderer(IID_PPV_ARGS(Renderer.Put()));
            if (FAILED(hr))
                return hr;

            hr = CreateComponent(MF_ACTIVATE_CUSTOM_VIDEO_MIXER_ACTIVATE, MF_ACTIVATE_CUSTOM_VIDEO_MIXER_CLSID,
                                 MF_ACTIVATE_CUSTOM_VIDEO_MIXER_FLAGS, MF_ACTIVATE_CUSTOM_MIXER_ALLOWFAIL,
                                 __uuidof(IMFTransform), Mixer.PutVoid());
            if (SUCCEEDED(hr))
                hr = CreateComponent(MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_ACTIVATE,
                                     MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_CLSID, MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_FLAGS,
                                     MF_ACTIVATE_CUSTOM_PRESENTER_ALLOWFAIL, __uuidof(IMFVideoPresenter),
                                     Presenter.PutVoid());
            if (SUCCEEDED(hr))
                hr = Renderer->InitializeRenderer(Mixer.Get(), Presenter.Get());
            if (FAILED(hr))
            {
                RxComPtr<IMFMediaSink> Failed;

                if (SUCCEEDED(Renderer->QueryInterface(IID_PPV_ARGS(Failed.Put()))))
                    Failed->Shutdown();
                return hr;
            }

            if (Window != NULL && SUCCEEDED(Renderer->QueryInterface(IID_PPV_ARGS(Services.Put()))) &&
                SUCCEEDED(Services->GetService(MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(Display.Put()))))
            {
                RECT Client;

                /* The picture fills the client area until the application positions it */
                Display->SetVideoWindow(Window);
                if (GetClientRect(Window, &Client) && !IsRectEmpty(&Client))
                    Display->SetVideoPosition(nullptr, &Client);
            }

            hr = Renderer->QueryInterface(IID_PPV_ARGS(Sink.Put()));
            if (FAILED(hr))
                return hr;
        }
        return Sink->QueryInterface(Riid, Object);
    }

    /* Lets go of the renderer; whoever still holds it shuts it down */
    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        Sink.Reset();
        return S_OK;
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        Sink.Reset();
        return S_OK;
    }

private:
    /* A custom component from an activate or a CLSID attribute; null asks for the default */
    HRESULT
    CreateComponent(
        _In_ REFGUID ActivateKey,
        _In_ REFGUID ClsidKey,
        _In_ REFGUID FlagsKey,
        _In_ UINT32 AllowFailFlag,
        _In_ REFIID Riid,
        _Outptr_result_maybenull_ void** Object)
    {
        RxComPtr<IMFActivate> Custom;
        CLSID Clsid;
        HRESULT hr = S_OK;

        *Object = nullptr;
        if (SUCCEEDED(Attributes->GetUnknown(ActivateKey, IID_PPV_ARGS(Custom.Put()))))
            hr = Custom->ActivateObject(Riid, Object);
        else if (SUCCEEDED(Attributes->GetGUID(ClsidKey, &Clsid)))
            hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, Riid, Object);

        if (FAILED(hr) && (MFGetAttributeUINT32(Attributes.Get(), FlagsKey, 0) & AllowFailFlag))
        {
            *Object = nullptr;
            hr = S_OK;
        }
        return hr;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    HWND Window;
    RxComPtr<IMFMediaSink> Sink;
};

HRESULT
MfCreateVideoRendererActivateObject(
    _In_opt_ HWND Window,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MfVideoRendererActivate* Created;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    Created = new (std::nothrow) MfVideoRendererActivate(Window);
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (SUCCEEDED(hr))
        hr = Created->QueryInterface(Riid, Object);
    Created->Release();
    return hr;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateVideoRendererActivate(
    _In_ HWND Window,
    _Outptr_ IMFActivate** Activate)
{
    return MfCreateVideoRendererActivateObject(Window, IID_PPV_ARGS(Activate));
}
