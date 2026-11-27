/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DirectShow enhanced video renderer filter, feeding its pins into the EVR mixer and presenter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "evr.hpp"

#include <uuids.h>
#include <vfwmsgs.h>

/* Inputs the mixer can take, the reference stream included */
#define EV_FILTER_MAX_STREAMS   16

/* What IPersistStream::GetSizeMax reports, as the Windows filter does */
#define EV_FILTER_PERSIST_SIZE  352

/* How long a sample waits for the mixer before asking again, in milliseconds */
#define EV_FILTER_RETRY_MS      10

class EvFilter;

/*
 * What the mixer and the presenter see of the filter: its services, its event sink and
 * the graph clock as an IMFClock. It holds the filter weakly, so the two do not keep each other alive.
 */
class EvFilterSite final : public IMFTopologyServiceLookup,
                           public IMediaEventSink,
                           public IMFClock
{
public:
    explicit
    EvFilterSite(
        _In_ EvFilter* Owner) : Owner(Owner)
    {
        InitializeSRWLock(&Guard);
    }

    VOID
    Detach(VOID)
    {
        AcquireSRWLockExclusive(&Guard);
        Owner = nullptr;
        ReleaseSRWLockExclusive(&Guard);
    }

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;

    /* IMFTopologyServiceLookup */
    STDMETHODIMP LookupService(_In_ MF_SERVICE_LOOKUP_TYPE Type, _In_ DWORD Index, _In_ REFGUID Service,
                               _In_ REFIID Riid, _Out_writes_(*Count) LPVOID* Objects, _Inout_ DWORD* Count) override;

    /* IMediaEventSink */
    STDMETHODIMP Notify(_In_ long Code, _In_ LONG_PTR Param1, _In_ LONG_PTR Param2) override;

    /* IMFClock */
    STDMETHODIMP
    GetClockCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        if (Characteristics == nullptr)
            return E_POINTER;
        *Characteristics = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ | MFCLOCK_CHARACTERISTICS_FLAG_IS_SYSTEM_CLOCK;
        return S_OK;
    }

    STDMETHODIMP
    GetCorrelatedTime(
        _In_ DWORD Reserved,
        _Out_ LONGLONG* ClockTime,
        _Out_ MFTIME* SystemTime) override;

    STDMETHODIMP
    GetContinuityKey(
        _Out_ DWORD* Key) override
    {
        if (Key == nullptr)
            return E_POINTER;
        *Key = 0;
        return S_OK;
    }

    STDMETHODIMP
    GetState(
        _In_ DWORD Reserved,
        _Out_ MFCLOCK_STATE* State) override;

    STDMETHODIMP
    GetProperties(
        _Out_ MFCLOCK_PROPERTIES* Properties) override
    {
        if (Properties == nullptr)
            return E_POINTER;
        ZeroMemory(Properties, sizeof(*Properties));
        Properties->qwClockFrequency = MFCLOCK_FREQUENCY_HNS;
        Properties->dwClockTolerance = MFCLOCK_TOLERANCE_UNKNOWN;
        Properties->dwClockJitter = 1;
        return S_OK;
    }

private:
    ~EvFilterSite() = default;

    LONG RefCount = 1;
    SRWLOCK Guard;
    EvFilter* Owner;
};

/* One input of the filter, which becomes one input stream of the mixer */
class EvPin final : public IPin,
                    public IMemInputPin,
                    public IMFGetService,
                    public IQualityControl,
                    public IEVRVideoStreamControl
{
public:
    EvPin(
        _In_ EvFilter* Owner,
        _In_ DWORD Id);

    ~EvPin();

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;

    /* IPin */
    STDMETHODIMP Connect(_In_ IPin* Receiver, _In_opt_ const AM_MEDIA_TYPE* Type) override;
    STDMETHODIMP ReceiveConnection(_In_ IPin* Connector, _In_ const AM_MEDIA_TYPE* Type) override;
    STDMETHODIMP Disconnect(VOID) override;
    STDMETHODIMP ConnectedTo(_Out_ IPin** Pin) override;
    STDMETHODIMP ConnectionMediaType(_Out_ AM_MEDIA_TYPE* Type) override;
    STDMETHODIMP QueryPinInfo(_Out_ PIN_INFO* Info) override;
    STDMETHODIMP QueryDirection(_Out_ PIN_DIRECTION* Direction) override;
    STDMETHODIMP QueryId(_Out_ LPWSTR* Id) override;
    STDMETHODIMP QueryAccept(_In_ const AM_MEDIA_TYPE* Type) override;
    STDMETHODIMP EnumMediaTypes(_Out_ IEnumMediaTypes** Enum) override;
    STDMETHODIMP QueryInternalConnections(_Out_writes_to_opt_(*Count, *Count) IPin** Pins, _Inout_ ULONG* Count) override;
    STDMETHODIMP EndOfStream(VOID) override;
    STDMETHODIMP BeginFlush(VOID) override;
    STDMETHODIMP EndFlush(VOID) override;
    STDMETHODIMP NewSegment(_In_ REFERENCE_TIME Start, _In_ REFERENCE_TIME Stop, _In_ double Rate) override;

    /* IMemInputPin */
    STDMETHODIMP GetAllocator(_Out_ IMemAllocator** Allocator) override;
    STDMETHODIMP NotifyAllocator(_In_ IMemAllocator* Allocator, _In_ BOOL ReadOnly) override;
    STDMETHODIMP GetAllocatorRequirements(_Out_ ALLOCATOR_PROPERTIES* Properties) override;
    STDMETHODIMP Receive(_In_ IMediaSample* Sample) override;
    STDMETHODIMP ReceiveMultiple(_In_reads_(Count) IMediaSample** Samples, _In_ long Count, _Out_ long* Processed) override;
    STDMETHODIMP ReceiveCanBlock(VOID) override;

    /* IMFGetService */
    STDMETHODIMP GetService(_In_ REFGUID Service, _In_ REFIID Riid, _Outptr_ LPVOID* Object) override;

    /* IQualityControl */
    STDMETHODIMP Notify(_In_ IBaseFilter* Sender, _In_ Quality Message) override;
    STDMETHODIMP SetSink(_In_opt_ IQualityControl* Sink) override;

    /* IEVRVideoStreamControl */
    STDMETHODIMP SetStreamActiveState(_In_ BOOL Active) override;
    STDMETHODIMP GetStreamActiveState(_Out_ BOOL* Active) override;

    /* Called by the filter with its lock held */
    VOID
    OnStop(VOID);

    BOOLEAN
    IsConnected(VOID) const
    {
        return Peer.Get() != nullptr;
    }

    BOOLEAN
    HasEnded(VOID) const
    {
        return Ended;
    }

    BOOLEAN
    HasPrerolled(VOID) const
    {
        return Prerolled;
    }

    IPin*
    Upstream(VOID) const
    {
        return Peer.Get();
    }

    DWORD Id;
    WCHAR Name[16];

private:
    HRESULT
    CheckType(
        _In_ const AM_MEDIA_TYPE* Type,
        _Outptr_opt_ IMFMediaType** Converted);

    HRESULT
    SetType(
        _In_ const AM_MEDIA_TYPE* Type);

    HRESULT
    WrapSample(
        _In_ IMediaSample* Sample,
        _Outptr_ IMFSample** Wrapped);

    EvFilter* Owner;
    RxComPtr<IPin> Peer;
    AM_MEDIA_TYPE MediaType = {};
    RxComPtr<IMemAllocator> Allocator;
    RxComPtr<IQualityControl> QualitySink;
    BOOLEAN Flushing = FALSE;
    BOOLEAN Ended = FALSE;
    BOOLEAN Prerolled = FALSE;
    BOOL Active = TRUE;
};

class EvFilter final : public IBaseFilter,
                       public IMFGetService,
                       public IMFVideoRenderer,
                       public IEVRFilterConfig,
                       public IAMFilterMiscFlags,
                       public IQualProp,
                       public IPersistStream,
                       public IMediaSeeking,
                       public IKsPropertySet
{
public:
    EvFilter();
    ~EvFilter();

    HRESULT
    Initialize(VOID);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;

    /* IPersist */
    STDMETHODIMP GetClassID(_Out_ CLSID* Clsid) override;

    /* IMediaFilter */
    STDMETHODIMP Stop(VOID) override;
    STDMETHODIMP Pause(VOID) override;
    STDMETHODIMP Run(_In_ REFERENCE_TIME Start) override;
    STDMETHODIMP GetState(_In_ DWORD Timeout, _Out_ FILTER_STATE* State) override;
    STDMETHODIMP SetSyncSource(_In_opt_ IReferenceClock* Clock) override;
    STDMETHODIMP GetSyncSource(_Outptr_result_maybenull_ IReferenceClock** Clock) override;

    /* IBaseFilter */
    STDMETHODIMP EnumPins(_Out_ IEnumPins** Enum) override;
    STDMETHODIMP FindPin(_In_ LPCWSTR Id, _Out_ IPin** Pin) override;
    STDMETHODIMP QueryFilterInfo(_Out_ FILTER_INFO* Info) override;
    STDMETHODIMP JoinFilterGraph(_In_opt_ IFilterGraph* Graph, _In_opt_ LPCWSTR Name) override;
    STDMETHODIMP QueryVendorInfo(_Out_ LPWSTR* Info) override;

    /* IMFGetService */
    STDMETHODIMP GetService(_In_ REFGUID Service, _In_ REFIID Riid, _Outptr_ LPVOID* Object) override;

    /* IMFVideoRenderer */
    STDMETHODIMP InitializeRenderer(_In_opt_ IMFTransform* VideoMixer, _In_opt_ IMFVideoPresenter* VideoPresenter) override;

    /* IEVRFilterConfig */
    STDMETHODIMP SetNumberOfStreams(_In_ DWORD Count) override;
    STDMETHODIMP GetNumberOfStreams(_Out_ DWORD* Count) override;

    /* IAMFilterMiscFlags */
    STDMETHODIMP_(ULONG) GetMiscFlags(VOID) override;

    /* IQualProp */
    STDMETHODIMP get_FramesDroppedInRenderer(_Out_ int* Frames) override;
    STDMETHODIMP get_FramesDrawn(_Out_ int* Frames) override;
    STDMETHODIMP get_AvgFrameRate(_Out_ int* Rate) override;
    STDMETHODIMP get_Jitter(_Out_ int* Jitter) override;
    STDMETHODIMP get_AvgSyncOffset(_Out_ int* Offset) override;
    STDMETHODIMP get_DevSyncOffset(_Out_ int* Offset) override;

    /* IPersistStream */
    STDMETHODIMP IsDirty(VOID) override;
    STDMETHODIMP Load(_In_ IStream* Stream) override;
    STDMETHODIMP Save(_In_ IStream* Stream, _In_ BOOL ClearDirty) override;
    STDMETHODIMP GetSizeMax(_Out_ ULARGE_INTEGER* Size) override;

    /* IMediaSeeking, answered by the filter upstream of the first input */
    STDMETHODIMP GetCapabilities(_Out_ DWORD* Capabilities) override;
    STDMETHODIMP CheckCapabilities(_Inout_ DWORD* Capabilities) override;
    STDMETHODIMP IsFormatSupported(_In_ const GUID* Format) override;
    STDMETHODIMP QueryPreferredFormat(_Out_ GUID* Format) override;
    STDMETHODIMP GetTimeFormat(_Out_ GUID* Format) override;
    STDMETHODIMP IsUsingTimeFormat(_In_ const GUID* Format) override;
    STDMETHODIMP SetTimeFormat(_In_ const GUID* Format) override;
    STDMETHODIMP GetDuration(_Out_ LONGLONG* Duration) override;
    STDMETHODIMP GetStopPosition(_Out_ LONGLONG* Stop) override;
    STDMETHODIMP GetCurrentPosition(_Out_ LONGLONG* Current) override;
    STDMETHODIMP ConvertTimeFormat(_Out_ LONGLONG* Target, _In_opt_ const GUID* TargetFormat, _In_ LONGLONG Source,
                                   _In_opt_ const GUID* SourceFormat) override;
    STDMETHODIMP SetPositions(_Inout_opt_ LONGLONG* Current, _In_ DWORD CurrentFlags, _Inout_opt_ LONGLONG* Stop,
                              _In_ DWORD StopFlags) override;
    STDMETHODIMP GetPositions(_Out_opt_ LONGLONG* Current, _Out_opt_ LONGLONG* Stop) override;
    STDMETHODIMP GetAvailable(_Out_opt_ LONGLONG* Earliest, _Out_opt_ LONGLONG* Latest) override;
    STDMETHODIMP SetRate(_In_ double Rate) override;
    STDMETHODIMP GetRate(_Out_ double* Rate) override;
    STDMETHODIMP GetPreroll(_Out_ LONGLONG* Preroll) override;

    /* IKsPropertySet */
    STDMETHODIMP Set(_In_ REFGUID Set, _In_ DWORD Id, _In_reads_bytes_(InstanceSize) LPVOID Instance,
                     _In_ DWORD InstanceSize, _In_reads_bytes_(DataSize) LPVOID Data, _In_ DWORD DataSize) override;
    STDMETHODIMP Get(_In_ REFGUID Set, _In_ DWORD Id, _In_reads_bytes_(InstanceSize) LPVOID Instance,
                     _In_ DWORD InstanceSize, _Out_writes_bytes_(DataSize) LPVOID Data, _In_ DWORD DataSize,
                     _Out_ DWORD* Returned) override;
    STDMETHODIMP QuerySupported(_In_ REFGUID Set, _In_ DWORD Id, _Out_ DWORD* Support) override;

    /* Used by the pins and the site; none of these take the filter lock */
    HRESULT
    FindService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object);

    HRESULT
    NotifyGraph(
        _In_ long Code,
        _In_ LONG_PTR Param1,
        _In_ LONG_PTR Param2);

    VOID
    WakeInput(VOID)
    {
        SetEvent(Space);
    }
    HRESULT
    TestInputType(
        _In_ DWORD Id,
        _In_ IMFMediaType* Type);

    HRESULT
    SetInputType(
        _In_ DWORD Id,
        _In_opt_ IMFMediaType* Type);

    HRESULT
    Deliver(
        _In_ DWORD Id,
        _In_ IMFSample* Sample,
        _In_ const BOOLEAN* Flushing);

    VOID
    EndStream(
        _In_ DWORD Id);

    VOID
    Flush(
        _In_ DWORD Id);

    HRESULT
    DeviceManager(
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object);

    BOOLEAN
    IsStopped(VOID) const
    {
        return State == State_Stopped;
    }

    HRESULT
    ClockTime(
        _Out_ LONGLONG* Time,
        _Out_ MFCLOCK_STATE* ClockState);

    CRITICAL_SECTION Lock;

private:
    HRESULT
    ConnectRenderer(VOID);

    VOID
    DisconnectRenderer(VOID);

    HRESULT
    Seeking(
        _Outptr_ IMediaSeeking** Seek);

    LONG RefCount = 1;
    FILTER_STATE State = State_Stopped;
    SRWLOCK ClockGuard;
    REFERENCE_TIME StartTime = 0;
    REFERENCE_TIME PausedAt = 0;
    BOOLEAN ClockStarted = FALSE;
    BOOLEAN Streaming = FALSE;
    IFilterGraph* Graph = nullptr;
    IMediaEventSink* GraphSink = nullptr;
    WCHAR Name[MAX_FILTER_NAME] = {};
    RxComPtr<IReferenceClock> Reference;
    RxComPtr<IMFTransform> Mixer;
    RxComPtr<IMFVideoPresenter> Presenter;
    EvFilterSite* Site = nullptr;
    BOOLEAN Connected = FALSE;
    std::vector<EvPin*> Pins;
    HANDLE Space = nullptr;
};

/* A snapshot of the pins, each holding the filter */
class EvPinEnum final : public IEnumPins
{
public:
    EvPinEnum(
        _In_ const std::vector<EvPin*>& Source,
        _In_ ULONG Start) : Pins(Source), Position(Start)
    {
        for (EvPin* Pin : Pins)
            Pin->AddRef();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == IID_IEnumPins)
        {
            *Object = static_cast<IEnumPins*>(this);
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
    Next(
        _In_ ULONG Count,
        _Out_writes_to_(Count, *Fetched) IPin** Out,
        _Out_opt_ ULONG* Fetched) override
    {
        ULONG Taken = 0;

        if (Out == nullptr || (Count > 1 && Fetched == nullptr))
            return E_POINTER;
        while (Taken < Count && Position < Pins.size())
        {
            Out[Taken] = Pins[Position++];
            Out[Taken]->AddRef();
            Taken++;
        }
        if (Fetched != nullptr)
            *Fetched = Taken;
        return Taken == Count ? S_OK : S_FALSE;
    }

    STDMETHODIMP
    Skip(
        _In_ ULONG Count) override
    {
        if (Pins.size() - Position < Count)
        {
            Position = static_cast<ULONG>(Pins.size());
            return S_FALSE;
        }
        Position += Count;
        return S_OK;
    }

    STDMETHODIMP
    Reset(VOID) override
    {
        Position = 0;
        return S_OK;
    }

    STDMETHODIMP
    Clone(
        _Out_ IEnumPins** Enum) override
    {
        if (Enum == nullptr)
            return E_POINTER;
        *Enum = new (std::nothrow) EvPinEnum(Pins, Position);
        return *Enum != nullptr ? S_OK : E_OUTOFMEMORY;
    }

private:
    ~EvPinEnum()
    {
        for (EvPin* Pin : Pins)
            Pin->Release();
    }

    LONG RefCount = 1;
    std::vector<EvPin*> Pins;
    ULONG Position;
};

/* The renderer proposes no types of its own */
class EvTypeEnum final : public IEnumMediaTypes
{
public:
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == IID_IEnumMediaTypes)
        {
            *Object = static_cast<IEnumMediaTypes*>(this);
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
    Next(
        _In_ ULONG Count,
        _Out_writes_to_(Count, *Fetched) AM_MEDIA_TYPE** Types,
        _Out_opt_ ULONG* Fetched) override
    {
        if (Types == nullptr || (Count > 1 && Fetched == nullptr))
            return E_POINTER;
        if (Fetched != nullptr)
            *Fetched = 0;
        return Count == 0 ? S_OK : S_FALSE;
    }

    STDMETHODIMP
    Skip(
        _In_ ULONG Count) override
    {
        return Count == 0 ? S_OK : S_FALSE;
    }

    STDMETHODIMP
    Reset(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    Clone(
        _Out_ IEnumMediaTypes** Enum) override
    {
        if (Enum == nullptr)
            return E_POINTER;
        *Enum = new (std::nothrow) EvTypeEnum;
        return *Enum != nullptr ? S_OK : E_OUTOFMEMORY;
    }

private:
    ~EvTypeEnum() = default;

    LONG RefCount = 1;
};

static
VOID
EvFreeMediaType(
    _Inout_ AM_MEDIA_TYPE* Type)
{
    if (Type->cbFormat != 0)
        CoTaskMemFree(Type->pbFormat);
    if (Type->pUnk != nullptr)
        Type->pUnk->Release();
    ZeroMemory(Type, sizeof(*Type));
}

static
HRESULT
EvCopyMediaType(
    _Out_ AM_MEDIA_TYPE* Target,
    _In_ const AM_MEDIA_TYPE* Source)
{
    *Target = *Source;
    if (Source->cbFormat != 0)
    {
        Target->pbFormat = static_cast<BYTE*>(CoTaskMemAlloc(Source->cbFormat));
        if (Target->pbFormat == nullptr)
        {
            Target->cbFormat = 0;
            Target->pUnk = nullptr;
            return E_OUTOFMEMORY;
        }
        memcpy(Target->pbFormat, Source->pbFormat, Source->cbFormat);
    }
    if (Target->pUnk != nullptr)
        Target->pUnk->AddRef();
    return S_OK;
}

EvPin::EvPin(
    _In_ EvFilter* Owner,
    _In_ DWORD Id) : Id(Id), Owner(Owner)
{
    swprintf_s(Name, L"EVR Input%lu", Id);
}

EvPin::~EvPin()
{
    EvFreeMediaType(&MediaType);
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == IID_IPin)
        *Object = static_cast<IPin*>(this);
    else if (Riid == IID_IMemInputPin)
        *Object = static_cast<IMemInputPin*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == IID_IQualityControl)
        *Object = static_cast<IQualityControl*>(this);
    else if (Riid == __uuidof(IEVRVideoStreamControl))
        *Object = static_cast<IEVRVideoStreamControl*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

/* A pin lives as long as its filter */
ULONG
STDMETHODCALLTYPE
EvPin::AddRef(VOID)
{
    return Owner->AddRef();
}

ULONG
STDMETHODCALLTYPE
EvPin::Release(VOID)
{
    return Owner->Release();
}

/* The upstream pin starts every connection */
HRESULT
STDMETHODCALLTYPE
EvPin::Connect(
    _In_ IPin* Receiver,
    _In_opt_ const AM_MEDIA_TYPE* Type)
{
    UNREFERENCED_PARAMETER(Type);

    if (Receiver == nullptr)
        return E_POINTER;
    return Peer.Get() != nullptr ? VFW_E_ALREADY_CONNECTED : E_UNEXPECTED;
}

/* A type is good when it converts to a media type the mixer takes on this stream */
HRESULT
EvPin::CheckType(
    _In_ const AM_MEDIA_TYPE* Type,
    _Outptr_opt_ IMFMediaType** Converted)
{
    RxComPtr<IMFMediaType> Candidate;
    HRESULT hr;

    if (Converted != nullptr)
        *Converted = nullptr;
    if (Type->majortype != MEDIATYPE_Video)
        return VFW_E_TYPE_NOT_ACCEPTED;

    hr = MFCreateMediaType(Candidate.Put());
    if (SUCCEEDED(hr))
        hr = MFInitMediaTypeFromAMMediaType(Candidate.Get(), Type);
    if (SUCCEEDED(hr))
        hr = Owner->TestInputType(Id, Candidate.Get());
    if (FAILED(hr))
        return VFW_E_TYPE_NOT_ACCEPTED;
    if (Converted != nullptr)
        *Converted = Candidate.Copy();
    return S_OK;
}

HRESULT
EvPin::SetType(
    _In_ const AM_MEDIA_TYPE* Type)
{
    RxComPtr<IMFMediaType> Converted;
    HRESULT hr;

    hr = CheckType(Type, Converted.Put());
    if (SUCCEEDED(hr))
        hr = Owner->SetInputType(Id, Converted.Get());
    if (FAILED(hr))
        return VFW_E_TYPE_NOT_ACCEPTED;

    EvFreeMediaType(&MediaType);
    return EvCopyMediaType(&MediaType, Type);
}

HRESULT
STDMETHODCALLTYPE
EvPin::ReceiveConnection(
    _In_ IPin* Connector,
    _In_ const AM_MEDIA_TYPE* Type)
{
    PIN_DIRECTION Direction;
    HRESULT hr;

    if (Connector == nullptr || Type == nullptr)
        return E_POINTER;

    EnterCriticalSection(&Owner->Lock);
    if (Peer.Get() != nullptr)
        hr = VFW_E_ALREADY_CONNECTED;
    else if (!Owner->IsStopped())
        hr = VFW_E_NOT_STOPPED;
    else if (FAILED(Connector->QueryDirection(&Direction)) || Direction != PINDIR_OUTPUT)
        hr = VFW_E_INVALID_DIRECTION;
    else
        hr = SetType(Type);
    if (SUCCEEDED(hr))
    {
        Peer = RxComPtr<IPin>(Connector);
        Ended = FALSE;
        Prerolled = FALSE;
    }
    LeaveCriticalSection(&Owner->Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::Disconnect(VOID)
{
    HRESULT hr = S_OK;

    EnterCriticalSection(&Owner->Lock);
    if (!Owner->IsStopped())
    {
        hr = VFW_E_NOT_STOPPED;
    }
    else if (Peer.Get() == nullptr)
    {
        hr = S_FALSE;
    }
    else
    {
        Peer.Reset();
        Allocator.Reset();
        EvFreeMediaType(&MediaType);
        Owner->SetInputType(Id, nullptr);
    }
    LeaveCriticalSection(&Owner->Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::ConnectedTo(
    _Out_ IPin** Pin)
{
    HRESULT hr = S_OK;

    if (Pin == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Owner->Lock);
    *Pin = Peer.Copy();
    if (*Pin == nullptr)
        hr = VFW_E_NOT_CONNECTED;
    LeaveCriticalSection(&Owner->Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::ConnectionMediaType(
    _Out_ AM_MEDIA_TYPE* Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Owner->Lock);
    if (Peer.Get() == nullptr)
    {
        ZeroMemory(Type, sizeof(*Type));
        hr = VFW_E_NOT_CONNECTED;
    }
    else
    {
        hr = EvCopyMediaType(Type, &MediaType);
    }
    LeaveCriticalSection(&Owner->Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryPinInfo(
    _Out_ PIN_INFO* Info)
{
    if (Info == nullptr)
        return E_POINTER;
    Info->pFilter = static_cast<IBaseFilter*>(Owner);
    Info->pFilter->AddRef();
    Info->dir = PINDIR_INPUT;
    wcscpy_s(Info->achName, Name);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryDirection(
    _Out_ PIN_DIRECTION* Direction)
{
    if (Direction == nullptr)
        return E_POINTER;
    *Direction = PINDIR_INPUT;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryId(
    _Out_ LPWSTR* PinId)
{
    SIZE_T Size = (wcslen(Name) + 1) * sizeof(WCHAR);

    if (PinId == nullptr)
        return E_POINTER;
    *PinId = static_cast<LPWSTR>(CoTaskMemAlloc(Size));
    if (*PinId == nullptr)
        return E_OUTOFMEMORY;
    memcpy(*PinId, Name, Size);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryAccept(
    _In_ const AM_MEDIA_TYPE* Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Owner->Lock);
    hr = CheckType(Type, nullptr);
    LeaveCriticalSection(&Owner->Lock);
    return hr == S_OK ? S_OK : S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
EvPin::EnumMediaTypes(
    _Out_ IEnumMediaTypes** Enum)
{
    if (Enum == nullptr)
        return E_POINTER;
    *Enum = new (std::nothrow) EvTypeEnum;
    return *Enum != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
STDMETHODCALLTYPE
EvPin::QueryInternalConnections(
    _Out_writes_to_opt_(*Count, *Count) IPin** Pins,
    _Inout_ ULONG* Count)
{
    UNREFERENCED_PARAMETER(Pins);
    UNREFERENCED_PARAMETER(Count);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
EvPin::EndOfStream(VOID)
{
    EnterCriticalSection(&Owner->Lock);
    if (!Flushing && !Ended)
    {
        Ended = TRUE;
        Prerolled = TRUE;
        Owner->EndStream(Id);
    }
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::BeginFlush(VOID)
{
    EnterCriticalSection(&Owner->Lock);
    Flushing = TRUE;
    Owner->Flush(Id);
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::EndFlush(VOID)
{
    EnterCriticalSection(&Owner->Lock);
    Flushing = FALSE;
    Ended = FALSE;
    Prerolled = FALSE;
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::NewSegment(
    _In_ REFERENCE_TIME Start,
    _In_ REFERENCE_TIME Stop,
    _In_ double Rate)
{
    UNREFERENCED_PARAMETER(Start);
    UNREFERENCED_PARAMETER(Stop);
    UNREFERENCED_PARAMETER(Rate);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::GetAllocator(
    _Out_ IMemAllocator** Out)
{
    HRESULT hr = S_OK;

    if (Out == nullptr)
        return E_POINTER;
    *Out = nullptr;
    EnterCriticalSection(&Owner->Lock);
    if (Allocator.Get() == nullptr)
        hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Allocator.Put()));
    if (SUCCEEDED(hr))
        *Out = Allocator.Copy();
    LeaveCriticalSection(&Owner->Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::NotifyAllocator(
    _In_ IMemAllocator* NewAllocator,
    _In_ BOOL ReadOnly)
{
    UNREFERENCED_PARAMETER(ReadOnly);

    if (NewAllocator == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Owner->Lock);
    Allocator = RxComPtr<IMemAllocator>(NewAllocator);
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::GetAllocatorRequirements(
    _Out_ ALLOCATOR_PROPERTIES* Properties)
{
    UNREFERENCED_PARAMETER(Properties);
    return E_NOTIMPL;
}

/* Copies a DirectShow sample into a Media Foundation one the mixer takes */
HRESULT
EvPin::WrapSample(
    _In_ IMediaSample* Sample,
    _Outptr_ IMFSample** Wrapped)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFSample> Created;
    REFERENCE_TIME Start = 0;
    REFERENCE_TIME End = 0;
    BYTE* Source = nullptr;
    BYTE* Target = nullptr;
    LONG Length;
    HRESULT hr;

    *Wrapped = nullptr;
    Length = Sample->GetActualDataLength();
    hr = Sample->GetPointer(&Source);
    if (SUCCEEDED(hr))
        hr = MFCreateMemoryBuffer(static_cast<DWORD>(std::max<LONG>(Length, 1)), Buffer.Put());
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Target, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    if (Length > 0)
        memcpy(Target, Source, Length);
    Buffer->Unlock();
    Buffer->SetCurrentLength(static_cast<DWORD>(std::max<LONG>(Length, 0)));

    hr = MFCreateSample(Created.Put());
    if (SUCCEEDED(hr))
        hr = Created->AddBuffer(Buffer.Get());
    if (FAILED(hr))
        return hr;

    hr = Sample->GetTime(&Start, &End);
    if (hr == S_OK)
    {
        Created->SetSampleTime(Start);
        Created->SetSampleDuration(End - Start);
    }
    else if (hr == VFW_S_NO_STOP_TIME)
    {
        Created->SetSampleTime(Start);
    }
    if (Sample->IsDiscontinuity() == S_OK)
        Created->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
    if (Sample->IsSyncPoint() == S_OK)
        Created->SetUINT32(MFSampleExtension_CleanPoint, TRUE);

    *Wrapped = Created.Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::Receive(
    _In_ IMediaSample* Sample)
{
    RxComPtr<IMFSample> Wrapped;
    AM_MEDIA_TYPE* Changed = nullptr;
    HRESULT hr;

    if (Sample == nullptr)
        return E_POINTER;

    EnterCriticalSection(&Owner->Lock);
    if (Peer.Get() == nullptr)
        hr = VFW_E_NOT_CONNECTED;
    else if (Flushing)
        hr = S_FALSE;
    else if (Owner->IsStopped())
        hr = VFW_E_WRONG_STATE;
    else if (Ended)
        hr = VFW_E_SAMPLE_REJECTED_EOS;
    else
        hr = S_OK;

    /* A format change rides on the sample that starts it */
    if (hr == S_OK && Sample->GetMediaType(&Changed) == S_OK && Changed != nullptr)
    {
        hr = SetType(Changed);
        EvFreeMediaType(Changed);
        CoTaskMemFree(Changed);
    }
    if (hr == S_OK)
        hr = WrapSample(Sample, Wrapped.Put());
    LeaveCriticalSection(&Owner->Lock);
    if (hr != S_OK)
        return hr;

    /* The mixer holds one picture per stream, so the upstream thread waits here for the presenter */
    hr = Owner->Deliver(Id, Wrapped.Get(), &Flushing);
    if (SUCCEEDED(hr) && Id == 0 && !Prerolled)
    {
        EnterCriticalSection(&Owner->Lock);
        Prerolled = TRUE;
        LeaveCriticalSection(&Owner->Lock);
    }
    return SUCCEEDED(hr) ? S_OK : hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::ReceiveMultiple(
    _In_reads_(Count) IMediaSample** Samples,
    _In_ long Count,
    _Out_ long* Processed)
{
    HRESULT hr = S_OK;
    long Index;

    if (Samples == nullptr || Processed == nullptr)
        return E_POINTER;
    *Processed = 0;
    for (Index = 0; Index < Count && hr == S_OK; Index++)
    {
        hr = Receive(Samples[Index]);
        if (hr == S_OK)
            (*Processed)++;
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPin::ReceiveCanBlock(VOID)
{
    return S_OK;
}

/* Decoders find the presenter's device here */
HRESULT
STDMETHODCALLTYPE
EvPin::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Service == MR_VIDEO_ACCELERATION_SERVICE)
        return Owner->DeviceManager(Riid, Object);
    return Owner->GetService(Service, Riid, Object);
}

HRESULT
STDMETHODCALLTYPE
EvPin::Notify(
    _In_ IBaseFilter* Sender,
    _In_ Quality Message)
{
    UNREFERENCED_PARAMETER(Sender);
    UNREFERENCED_PARAMETER(Message);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::SetSink(
    _In_opt_ IQualityControl* Sink)
{
    EnterCriticalSection(&Owner->Lock);
    QualitySink = RxComPtr<IQualityControl>(Sink);
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::SetStreamActiveState(
    _In_ BOOL NewActive)
{
    EnterCriticalSection(&Owner->Lock);
    Active = NewActive;
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPin::GetStreamActiveState(
    _Out_ BOOL* Out)
{
    if (Out == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Owner->Lock);
    *Out = Active;
    LeaveCriticalSection(&Owner->Lock);
    return S_OK;
}

VOID
EvPin::OnStop(VOID)
{
    Ended = FALSE;
    Prerolled = FALSE;
}

EvFilter::EvFilter()
{
    InitializeCriticalSection(&Lock);
    InitializeSRWLock(&ClockGuard);
    EvModuleLock();
}

EvFilter::~EvFilter()
{
    RxComPtr<IMFShutdown> Shutdown;

    DisconnectRenderer();
    if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Shutdown.Put()))))
        Shutdown->Shutdown();
    Presenter.Reset();
    Mixer.Reset();
    if (Site != nullptr)
    {
        Site->Detach();
        Site->Release();
    }
    for (EvPin* Pin : Pins)
        delete Pin;
    if (Space != nullptr)
        CloseHandle(Space);
    DeleteCriticalSection(&Lock);
    EvModuleUnlock();
}

/* The default mixer and presenter are in place from the start, with the reference stream's pin */
HRESULT
EvFilter::Initialize(VOID)
{
    EvPin* First;

    Space = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (Space == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    Site = new (std::nothrow) EvFilterSite(this);
    if (Site == nullptr)
        return E_OUTOFMEMORY;
    First = new (std::nothrow) EvPin(this, 0);
    if (First == nullptr)
        return E_OUTOFMEMORY;
    Pins.push_back(First);
    return InitializeRenderer(nullptr, nullptr);
}

HRESULT
STDMETHODCALLTYPE
EvFilter::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == IID_IBaseFilter || Riid == IID_IMediaFilter || Riid == IID_IPersist)
        *Object = static_cast<IBaseFilter*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFVideoRenderer))
        *Object = static_cast<IMFVideoRenderer*>(this);
    else if (Riid == __uuidof(IEVRFilterConfig))
        *Object = static_cast<IEVRFilterConfig*>(this);
    else if (Riid == IID_IAMFilterMiscFlags)
        *Object = static_cast<IAMFilterMiscFlags*>(this);
    else if (Riid == IID_IQualProp)
        *Object = static_cast<IQualProp*>(this);
    else if (Riid == IID_IPersistStream)
        *Object = static_cast<IPersistStream*>(this);
    else if (Riid == IID_IMediaSeeking)
        *Object = static_cast<IMediaSeeking*>(this);
    else if (Riid == IID_IKsPropertySet)
        *Object = static_cast<IKsPropertySet*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
EvFilter::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
EvFilter::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::GetClassID(
    _Out_ CLSID* Clsid)
{
    if (Clsid == nullptr)
        return E_POINTER;
    *Clsid = CLSID_EnhancedVideoRenderer;
    return S_OK;
}

HRESULT
EvFilter::ClockTime(
    _Out_ LONGLONG* Time,
    _Out_ MFCLOCK_STATE* ClockState)
{
    REFERENCE_TIME Now = 0;

    AcquireSRWLockShared(&ClockGuard);
    *Time = 0;
    *ClockState = MFCLOCK_STATE_STOPPED;
    if (State == State_Running && Reference.Get() != nullptr && SUCCEEDED(Reference->GetTime(&Now)))
    {
        *Time = Now - StartTime;
        *ClockState = MFCLOCK_STATE_RUNNING;
    }
    else if (State == State_Paused)
    {
        *Time = PausedAt;
        *ClockState = MFCLOCK_STATE_PAUSED;
    }
    ReleaseSRWLockShared(&ClockGuard);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Stop(VOID)
{
    RxComPtr<IMFClockStateSink> Sink;

    EnterCriticalSection(&Lock);
    if (State != State_Stopped)
    {
        AcquireSRWLockExclusive(&ClockGuard);
        State = State_Stopped;
        PausedAt = 0;
        ReleaseSRWLockExclusive(&ClockGuard);
        if (ClockStarted && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
            Sink->OnClockStop(MFGetSystemTime());
        ClockStarted = FALSE;
        Mixer->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        Presenter->ProcessMessage(MFVP_MESSAGE_FLUSH, 0);
        if (Streaming)
        {
            Presenter->ProcessMessage(MFVP_MESSAGE_ENDSTREAMING, 0);
            Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            Streaming = FALSE;
        }
        for (EvPin* Pin : Pins)
            Pin->OnStop();
    }
    LeaveCriticalSection(&Lock);
    SetEvent(Space);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Pause(VOID)
{
    RxComPtr<IMFClockStateSink> Sink;
    REFERENCE_TIME Now = 0;
    HRESULT hr;

    EnterCriticalSection(&Lock);
    if (!Streaming)
    {
        Presenter->ProcessMessage(MFVP_MESSAGE_BEGINSTREAMING, 0);
        Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        Streaming = TRUE;
    }
    AcquireSRWLockExclusive(&ClockGuard);
    if (State == State_Running && Reference.Get() != nullptr && SUCCEEDED(Reference->GetTime(&Now)))
        PausedAt = Now - StartTime;
    Sink.Reset();
    if (State == State_Running)
        Presenter->QueryInterface(IID_PPV_ARGS(Sink.Put()));
    State = State_Paused;
    ReleaseSRWLockExclusive(&ClockGuard);
    if (Sink.Get() != nullptr)
        Sink->OnClockPause(MFGetSystemTime());

    /* Until the reference stream brings its first picture the pause is still under way */
    hr = Pins[0]->IsConnected() && !Pins[0]->HasPrerolled() ? S_FALSE : S_OK;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Run(
    _In_ REFERENCE_TIME Start)
{
    RxComPtr<IMFClockStateSink> Sink;
    HRESULT hr = S_OK;

    if (State == State_Stopped)
        hr = Pause();
    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&Lock);
    if (State != State_Running)
    {
        AcquireSRWLockExclusive(&ClockGuard);
        StartTime = Start;
        State = State_Running;
        ReleaseSRWLockExclusive(&ClockGuard);
        if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
        {
            if (ClockStarted)
                Sink->OnClockRestart(MFGetSystemTime());
            else
                Sink->OnClockStart(MFGetSystemTime(), PRESENTATION_CURRENT_POSITION);
        }
        ClockStarted = TRUE;
    }
    LeaveCriticalSection(&Lock);
    SetEvent(Space);
    return S_OK;
}

/* A pause stays in transition until the reference stream has a picture up or has ended */
HRESULT
STDMETHODCALLTYPE
EvFilter::GetState(
    _In_ DWORD Timeout,
    _Out_ FILTER_STATE* Out)
{
    HRESULT hr = S_OK;

    UNREFERENCED_PARAMETER(Timeout);

    if (Out == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Out = State;
    if (State == State_Paused && Pins[0]->IsConnected() && !Pins[0]->HasPrerolled())
        hr = VFW_S_STATE_INTERMEDIATE;
    LeaveCriticalSection(&Lock);
    return hr;
}

/* The presenter looks the clock up again, so a graph without a clock shows pictures as they come */
HRESULT
STDMETHODCALLTYPE
EvFilter::SetSyncSource(
    _In_opt_ IReferenceClock* NewClock)
{
    RxComPtr<IMFTopologyServiceLookupClient> Client;

    EnterCriticalSection(&Lock);
    AcquireSRWLockExclusive(&ClockGuard);
    Reference = RxComPtr<IReferenceClock>(NewClock);
    ReleaseSRWLockExclusive(&ClockGuard);
    if (Connected && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Client.Put()))))
    {
        Client->ReleaseServicePointers();
        Client->InitServicePointers(Site);
    }
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::GetSyncSource(
    _Outptr_result_maybenull_ IReferenceClock** Out)
{
    if (Out == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Out = Reference.Copy();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::EnumPins(
    _Out_ IEnumPins** Enum)
{
    if (Enum == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Enum = new (std::nothrow) EvPinEnum(Pins, 0);
    LeaveCriticalSection(&Lock);
    return *Enum != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::FindPin(
    _In_ LPCWSTR Id,
    _Out_ IPin** Pin)
{
    HRESULT hr = VFW_E_NOT_FOUND;

    if (Id == nullptr || Pin == nullptr)
        return E_POINTER;
    *Pin = nullptr;
    EnterCriticalSection(&Lock);
    for (EvPin* Each : Pins)
    {
        if (wcscmp(Each->Name, Id) == 0)
        {
            *Pin = static_cast<IPin*>(Each);
            Each->AddRef();
            hr = S_OK;
            break;
        }
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::QueryFilterInfo(
    _Out_ FILTER_INFO* Info)
{
    if (Info == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    wcscpy_s(Info->achName, Name);
    Info->pGraph = Graph;
    if (Graph != nullptr)
        Graph->AddRef();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

/* The graph owns the filter, so neither the graph nor its event sink is held */
HRESULT
STDMETHODCALLTYPE
EvFilter::JoinFilterGraph(
    _In_opt_ IFilterGraph* NewGraph,
    _In_opt_ LPCWSTR NewName)
{
    EnterCriticalSection(&Lock);
    Graph = NewGraph;
    GraphSink = nullptr;
    if (NewGraph != nullptr && SUCCEEDED(NewGraph->QueryInterface(IID_PPV_ARGS(&GraphSink))))
        GraphSink->Release();
    Name[0] = UNICODE_NULL;
    if (NewName != nullptr)
        wcsncpy_s(Name, NewName, _TRUNCATE);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::QueryVendorInfo(
    _Out_ LPWSTR* Info)
{
    UNREFERENCED_PARAMETER(Info);
    return E_NOTIMPL;
}

/* Lets the mixer and the presenter find their services through this filter */
HRESULT
EvFilter::ConnectRenderer(VOID)
{
    RxComPtr<IMFTopologyServiceLookupClient> MixerClient;
    RxComPtr<IMFTopologyServiceLookupClient> PresenterClient;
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

    if (SUCCEEDED(DeviceManager(__uuidof(IDirect3DDeviceManager9), Manager.PutVoid())))
        Mixer->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(Manager.Get()));

    hr = Mixer->QueryInterface(IID_PPV_ARGS(MixerClient.Put()));
    if (SUCCEEDED(hr))
        hr = MixerClient->InitServicePointers(Site);
    if (FAILED(hr))
        return hr;

    hr = Presenter->QueryInterface(IID_PPV_ARGS(PresenterClient.Put()));
    if (SUCCEEDED(hr))
        hr = PresenterClient->InitServicePointers(Site);
    if (FAILED(hr))
    {
        MixerClient->ReleaseServicePointers();
        return hr;
    }
    Connected = TRUE;
    return S_OK;
}

VOID
EvFilter::DisconnectRenderer(VOID)
{
    RxComPtr<IMFTopologyServiceLookupClient> Client;

    if (!Connected)
        return;
    Connected = FALSE;
    if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Client.Put()))))
        Client->ReleaseServicePointers();
    Client.Reset();
    Mixer->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
    if (SUCCEEDED(Mixer->QueryInterface(IID_PPV_ARGS(Client.Put()))))
        Client->ReleaseServicePointers();
}

HRESULT
EvFilter::DeviceManager(
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IMFGetService> Services;

    *Object = nullptr;
    if (Presenter.Get() == nullptr || FAILED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
        return MF_E_UNSUPPORTED_SERVICE;
    return Services->GetService(MR_VIDEO_ACCELERATION_SERVICE, Riid, Object);
}

HRESULT
STDMETHODCALLTYPE
EvFilter::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IMFGetService> Services;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    if (Service == MR_VIDEO_MIXER_SERVICE)
    {
        if (SUCCEEDED(Mixer->QueryInterface(IID_PPV_ARGS(Services.Put()))))
            return Services->GetService(Service, Riid, Object);
        return Mixer->QueryInterface(Riid, Object);
    }
    if (Service == MR_VIDEO_ACCELERATION_SERVICE)
        return DeviceManager(Riid, Object);
    if (Service == MR_VIDEO_RENDER_SERVICE)
    {
        if (Riid == __uuidof(IMFVideoRenderer))
            return QueryInterface(Riid, Object);
        if (SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
        {
            hr = Services->GetService(Service, Riid, Object);
            if (SUCCEEDED(hr))
                return hr;
        }
        return Presenter->QueryInterface(Riid, Object);
    }
    return MF_E_UNSUPPORTED_SERVICE;
}

/* The mixer and presenter change only while no input has a type */
HRESULT
STDMETHODCALLTYPE
EvFilter::InitializeRenderer(
    _In_opt_ IMFTransform* VideoMixer,
    _In_opt_ IMFVideoPresenter* VideoPresenter)
{
    RxComPtr<IMFTransform> NewMixer(VideoMixer);
    RxComPtr<IMFVideoPresenter> NewPresenter(VideoPresenter);
    DWORD Index;
    HRESULT hr;

    EnterCriticalSection(&Lock);
    for (EvPin* Pin : Pins)
    {
        if (Pin->IsConnected())
        {
            LeaveCriticalSection(&Lock);
            return VFW_E_WRONG_STATE;
        }
    }

    hr = S_OK;
    if (NewMixer.Get() == nullptr)
        hr = EvCreateMixer(IID_PPV_ARGS(NewMixer.Put()));
    if (SUCCEEDED(hr) && NewPresenter.Get() == nullptr)
        hr = EvCreatePresenter(IID_PPV_ARGS(NewPresenter.Put()));

    /* The new mixer gets the streams the filter already has pins for */
    for (Index = 1; SUCCEEDED(hr) && Index < Pins.size(); Index++)
        hr = NewMixer->AddInputStreams(1, &Index);
    if (SUCCEEDED(hr))
    {
        if (Mixer.Get() != nullptr)
            DisconnectRenderer();
        Mixer = NewMixer;
        Presenter = NewPresenter;
        hr = ConnectRenderer();
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

/* Streams can only be added, up to the mixer's sixteen */
HRESULT
STDMETHODCALLTYPE
EvFilter::SetNumberOfStreams(
    _In_ DWORD Count)
{
    HRESULT hr = S_OK;
    EvPin* Created;
    DWORD Id;

    if (Count == 0 || Count > EV_FILTER_MAX_STREAMS)
        return E_INVALIDARG;

    EnterCriticalSection(&Lock);
    if (Count < Pins.size())
        hr = VFW_E_WRONG_STATE;
    while (SUCCEEDED(hr) && Pins.size() < Count)
    {
        Id = static_cast<DWORD>(Pins.size());
        hr = Mixer->AddInputStreams(1, &Id);
        if (FAILED(hr))
            break;
        Created = new (std::nothrow) EvPin(this, Id);
        if (Created == nullptr)
        {
            Mixer->DeleteInputStream(Id);
            hr = E_OUTOFMEMORY;
            break;
        }
        Pins.push_back(Created);
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::GetNumberOfStreams(
    _Out_ DWORD* Count)
{
    if (Count == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Count = static_cast<DWORD>(Pins.size());
    LeaveCriticalSection(&Lock);
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
EvFilter::GetMiscFlags(VOID)
{
    return AM_FILTER_MISC_FLAGS_IS_RENDERER;
}

/* Quality figures exist once the reference stream is connected */
#define EV_FILTER_QUALITY(Method, Type) \
    HRESULT \
    STDMETHODCALLTYPE \
    EvFilter::Method( \
        _Out_ Type* Value) \
    { \
        RxComPtr<IQualProp> Quality; \
        \
        if (Value == nullptr) \
            return E_POINTER; \
        if (!Pins[0]->IsConnected() || FAILED(Presenter->QueryInterface(IID_IQualProp, Quality.PutVoid()))) \
            return E_NOTIMPL; \
        return Quality->Method(Value); \
    }

EV_FILTER_QUALITY(get_FramesDroppedInRenderer, int)
EV_FILTER_QUALITY(get_FramesDrawn, int)
EV_FILTER_QUALITY(get_AvgFrameRate, int)
EV_FILTER_QUALITY(get_Jitter, int)
EV_FILTER_QUALITY(get_AvgSyncOffset, int)
EV_FILTER_QUALITY(get_DevSyncOffset, int)

HRESULT
STDMETHODCALLTYPE
EvFilter::IsDirty(VOID)
{
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Load(
    _In_ IStream* Stream)
{
    if (Stream == nullptr)
        return E_POINTER;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Save(
    _In_ IStream* Stream,
    _In_ BOOL ClearDirty)
{
    UNREFERENCED_PARAMETER(ClearDirty);

    if (Stream == nullptr)
        return E_POINTER;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::GetSizeMax(
    _Out_ ULARGE_INTEGER* Size)
{
    if (Size == nullptr)
        return E_POINTER;
    Size->QuadPart = EV_FILTER_PERSIST_SIZE;
    return S_OK;
}

/* Seeking goes to the filter upstream of the reference stream, and is not there before it connects */
HRESULT
EvFilter::Seeking(
    _Outptr_ IMediaSeeking** Seek)
{
    RxComPtr<IPin> Upstream;
    HRESULT hr;

    *Seek = nullptr;
    EnterCriticalSection(&Lock);
    Upstream = RxComPtr<IPin>(Pins[0]->Upstream());
    LeaveCriticalSection(&Lock);
    if (Upstream.Get() == nullptr)
        return E_NOTIMPL;
    hr = Upstream->QueryInterface(IID_PPV_ARGS(Seek));
    return SUCCEEDED(hr) ? S_OK : E_NOTIMPL;
}

#define EV_FILTER_SEEK(Method, Parameters, Arguments) \
    HRESULT \
    STDMETHODCALLTYPE \
    EvFilter::Method Parameters \
    { \
        RxComPtr<IMediaSeeking> Seek; \
        HRESULT hr = Seeking(Seek.Put()); \
        \
        if (FAILED(hr)) \
            return hr; \
        return Seek->Method Arguments; \
    }

EV_FILTER_SEEK(GetCapabilities, (_Out_ DWORD* Capabilities), (Capabilities))
EV_FILTER_SEEK(CheckCapabilities, (_Inout_ DWORD* Capabilities), (Capabilities))
EV_FILTER_SEEK(IsFormatSupported, (_In_ const GUID* Format), (Format))
EV_FILTER_SEEK(QueryPreferredFormat, (_Out_ GUID* Format), (Format))
EV_FILTER_SEEK(GetTimeFormat, (_Out_ GUID* Format), (Format))
EV_FILTER_SEEK(IsUsingTimeFormat, (_In_ const GUID* Format), (Format))
EV_FILTER_SEEK(SetTimeFormat, (_In_ const GUID* Format), (Format))
EV_FILTER_SEEK(GetDuration, (_Out_ LONGLONG* Duration), (Duration))
EV_FILTER_SEEK(GetStopPosition, (_Out_ LONGLONG* Stop), (Stop))
EV_FILTER_SEEK(GetCurrentPosition, (_Out_ LONGLONG* Current), (Current))
EV_FILTER_SEEK(ConvertTimeFormat, (_Out_ LONGLONG* Target, _In_opt_ const GUID* TargetFormat, _In_ LONGLONG Source,
                                   _In_opt_ const GUID* SourceFormat), (Target, TargetFormat, Source, SourceFormat))
EV_FILTER_SEEK(SetPositions, (_Inout_opt_ LONGLONG* Current, _In_ DWORD CurrentFlags, _Inout_opt_ LONGLONG* Stop,
                              _In_ DWORD StopFlags), (Current, CurrentFlags, Stop, StopFlags))
EV_FILTER_SEEK(GetPositions, (_Out_opt_ LONGLONG* Current, _Out_opt_ LONGLONG* Stop), (Current, Stop))
EV_FILTER_SEEK(GetAvailable, (_Out_opt_ LONGLONG* Earliest, _Out_opt_ LONGLONG* Latest), (Earliest, Latest))
EV_FILTER_SEEK(SetRate, (_In_ double Rate), (Rate))
EV_FILTER_SEEK(GetRate, (_Out_ double* Rate), (Rate))
EV_FILTER_SEEK(GetPreroll, (_Out_ LONGLONG* Preroll), (Preroll))

/* No property sets are offered */
HRESULT
STDMETHODCALLTYPE
EvFilter::Set(
    _In_ REFGUID PropertySet,
    _In_ DWORD Id,
    _In_reads_bytes_(InstanceSize) LPVOID Instance,
    _In_ DWORD InstanceSize,
    _In_reads_bytes_(DataSize) LPVOID Data,
    _In_ DWORD DataSize)
{
    UNREFERENCED_PARAMETER(PropertySet);
    UNREFERENCED_PARAMETER(Id);
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(InstanceSize);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(DataSize);
    return E_PROP_SET_UNSUPPORTED;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::Get(
    _In_ REFGUID PropertySet,
    _In_ DWORD Id,
    _In_reads_bytes_(InstanceSize) LPVOID Instance,
    _In_ DWORD InstanceSize,
    _Out_writes_bytes_(DataSize) LPVOID Data,
    _In_ DWORD DataSize,
    _Out_ DWORD* Returned)
{
    UNREFERENCED_PARAMETER(PropertySet);
    UNREFERENCED_PARAMETER(Id);
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(InstanceSize);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(DataSize);
    UNREFERENCED_PARAMETER(Returned);
    return E_PROP_SET_UNSUPPORTED;
}

HRESULT
STDMETHODCALLTYPE
EvFilter::QuerySupported(
    _In_ REFGUID PropertySet,
    _In_ DWORD Id,
    _Out_ DWORD* Support)
{
    UNREFERENCED_PARAMETER(PropertySet);
    UNREFERENCED_PARAMETER(Id);
    UNREFERENCED_PARAMETER(Support);
    return E_PROP_SET_UNSUPPORTED;
}

/* Answers the lookups of the mixer and the presenter */
HRESULT
EvFilter::FindService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IMFGetService> Services;

    *Object = nullptr;
    if (Service == MR_VIDEO_RENDER_SERVICE)
    {
        if (Riid == __uuidof(IMediaEventSink))
            return Site->QueryInterface(Riid, Object);
        if (Riid == __uuidof(IMFClock))
            return Reference.Get() != nullptr ? Site->QueryInterface(Riid, Object) : MF_E_NOT_FOUND;
        if (Presenter.Get() != nullptr && SUCCEEDED(Presenter->QueryInterface(IID_PPV_ARGS(Services.Put()))))
            return Services->GetService(Service, Riid, Object);
        return MF_E_NOT_FOUND;
    }
    if (Service == MR_VIDEO_MIXER_SERVICE)
        return Mixer.Get() != nullptr ? Mixer->QueryInterface(Riid, Object) : MF_E_NOT_FOUND;
    if (Service == MR_VIDEO_ACCELERATION_SERVICE)
        return DeviceManager(Riid, Object);
    return MF_E_NOT_FOUND;
}

/* Events the graph should hear go on to it; a completion names this filter */
HRESULT
EvFilter::NotifyGraph(
    _In_ long Code,
    _In_ LONG_PTR Param1,
    _In_ LONG_PTR Param2)
{
    IMediaEventSink* Sink = GraphSink;

    if (Sink == nullptr)
        return S_OK;
    if (Code == EC_COMPLETE)
        Param2 = reinterpret_cast<LONG_PTR>(static_cast<IBaseFilter*>(this));
    return Sink->Notify(Code, Param1, Param2);
}

HRESULT
EvFilter::TestInputType(
    _In_ DWORD Id,
    _In_ IMFMediaType* Type)
{
    return Mixer->SetInputType(Id, Type, MFT_SET_TYPE_TEST_ONLY);
}

/* A new type on the reference stream changes the picture, so the presenter picks its output again */
HRESULT
EvFilter::SetInputType(
    _In_ DWORD Id,
    _In_opt_ IMFMediaType* Type)
{
    HRESULT hr;

    hr = Mixer->SetInputType(Id, Type, 0);
    if (SUCCEEDED(hr) && Type != nullptr && Id == 0)
        Presenter->ProcessMessage(MFVP_MESSAGE_INVALIDATEMEDIATYPE, 0);
    return hr;
}

HRESULT
EvFilter::Deliver(
    _In_ DWORD Id,
    _In_ IMFSample* Sample,
    _In_ const BOOLEAN* Flushing)
{
    HRESULT hr;

    for (;;)
    {
        EnterCriticalSection(&Lock);
        if (*Flushing || State == State_Stopped)
        {
            LeaveCriticalSection(&Lock);
            return S_FALSE;
        }
        hr = Mixer->ProcessInput(Id, Sample, 0);
        if (SUCCEEDED(hr))
            Presenter->ProcessMessage(MFVP_MESSAGE_PROCESSINPUTNOTIFY, 0);
        LeaveCriticalSection(&Lock);
        if (hr != MF_E_NOTACCEPTING)
            return hr;
        WaitForSingleObject(Space, EV_FILTER_RETRY_MS);
    }
}

VOID
EvFilter::EndStream(
    _In_ DWORD Id)
{
    Mixer->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, Id);
    if (Id == 0)
        Presenter->ProcessMessage(MFVP_MESSAGE_ENDOFSTREAM, 0);
}

VOID
EvFilter::Flush(
    _In_ DWORD Id)
{
    Mixer->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    if (Id == 0)
        Presenter->ProcessMessage(MFVP_MESSAGE_FLUSH, 0);
    SetEvent(Space);
}

HRESULT
STDMETHODCALLTYPE
EvFilterSite::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == __uuidof(IMFTopologyServiceLookup))
        *Object = static_cast<IMFTopologyServiceLookup*>(this);
    else if (Riid == __uuidof(IMediaEventSink))
        *Object = static_cast<IMediaEventSink*>(this);
    else if (Riid == __uuidof(IMFClock))
        *Object = static_cast<IMFClock*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
EvFilterSite::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
EvFilterSite::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
STDMETHODCALLTYPE
EvFilterSite::LookupService(
    _In_ MF_SERVICE_LOOKUP_TYPE Type,
    _In_ DWORD Index,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Out_writes_(*Count) LPVOID* Objects,
    _Inout_ DWORD* Count)
{
    HRESULT hr = MF_E_NOT_FOUND;

    UNREFERENCED_PARAMETER(Type);

    if (Objects == nullptr || Count == nullptr)
        return E_POINTER;
    if (*Count == 0 || Index != 0)
        return MF_E_NOT_FOUND;
    Objects[0] = nullptr;

    AcquireSRWLockShared(&Guard);
    if (Owner != nullptr)
        hr = Owner->FindService(Service, Riid, &Objects[0]);
    ReleaseSRWLockShared(&Guard);
    if (FAILED(hr))
    {
        Objects[0] = nullptr;
        return MF_E_NOT_FOUND;
    }
    *Count = 1;
    return S_OK;
}

/* The mixer asking for input frees a waiting pin, the rest goes to the graph */
HRESULT
STDMETHODCALLTYPE
EvFilterSite::Notify(
    _In_ long Code,
    _In_ LONG_PTR Param1,
    _In_ LONG_PTR Param2)
{
    HRESULT hr = S_OK;

    AcquireSRWLockShared(&Guard);
    if (Owner != nullptr)
    {
        if (Code == EC_SAMPLE_NEEDED)
            Owner->WakeInput();
        else
            hr = Owner->NotifyGraph(Code, Param1, Param2);
    }
    ReleaseSRWLockShared(&Guard);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvFilterSite::GetCorrelatedTime(
    _In_ DWORD Reserved,
    _Out_ LONGLONG* ClockTime,
    _Out_ MFTIME* SystemTime)
{
    MFCLOCK_STATE Ignored;
    HRESULT hr = MF_E_SHUTDOWN;

    if (ClockTime == nullptr || SystemTime == nullptr)
        return E_POINTER;
    if (Reserved != 0)
        return E_INVALIDARG;
    *ClockTime = 0;
    *SystemTime = MFGetSystemTime();
    AcquireSRWLockShared(&Guard);
    if (Owner != nullptr)
        hr = Owner->ClockTime(ClockTime, &Ignored);
    ReleaseSRWLockShared(&Guard);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvFilterSite::GetState(
    _In_ DWORD Reserved,
    _Out_ MFCLOCK_STATE* State)
{
    LONGLONG Ignored;
    HRESULT hr = MF_E_SHUTDOWN;

    UNREFERENCED_PARAMETER(Reserved);

    if (State == nullptr)
        return E_POINTER;
    *State = MFCLOCK_STATE_INVALID;
    AcquireSRWLockShared(&Guard);
    if (Owner != nullptr)
        hr = Owner->ClockTime(&Ignored, State);
    ReleaseSRWLockShared(&Guard);
    return hr;
}

HRESULT
EvCreateFilter(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    EvFilter* Filter;
    HRESULT hr;

    *Object = nullptr;
    Filter = new (std::nothrow) EvFilter;
    if (Filter == nullptr)
        return E_OUTOFMEMORY;
    hr = Filter->Initialize();
    if (SUCCEEDED(hr))
        hr = Filter->QueryInterface(Riid, Object);
    Filter->Release();
    return hr;
}
