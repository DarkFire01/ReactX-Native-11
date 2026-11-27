/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media source and media streams over a container reader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

#include <deque>

class SsMediaSource;

enum class SsSourceState
{
    Stopped,
    Paused,
    Started,
    Shutdown,
};

/* Work the source runs on its queue, in the order it was asked for */
enum class SsOperationType
{
    Start,
    Pause,
    Stop,
    Request,
    SetRate,
};

class SsOperation final : public IUnknown
{
public:
    SsOperation(
        _In_ SsOperationType Type) : Type(Type)
    {
        PropVariantInit(&Position);
    }

    ~SsOperation()
    {
        PropVariantClear(&Position);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown))
        {
            *Object = static_cast<IUnknown*>(this);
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

    SsOperationType Type;
    RxComPtr<IMFPresentationDescriptor> Descriptor;
    PROPVARIANT Position;
    DWORD Stream = 0;
    RxComPtr<IUnknown> Token;
    BOOL Thin = FALSE;
    float Rate = 1.0f;

private:
    LONG RefCount = 1;
};

class SsMediaStream final : public IMFMediaStream
{
public:
    SsMediaStream(
        _In_ SsMediaSource* Source,
        _In_ DWORD Index,
        _In_ IMFStreamDescriptor* Descriptor);

    ~SsMediaStream();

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

    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _COM_Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _COM_Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    STDMETHODIMP
    GetMediaSource(
        _COM_Outptr_ IMFMediaSource** Source) override;

    STDMETHODIMP
    GetStreamDescriptor(
        _COM_Outptr_ IMFStreamDescriptor** Descriptor) override;

    STDMETHODIMP
    RequestSample(
        _In_opt_ IUnknown* Token) override;

    VOID
    Shutdown(VOID);

    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFStreamDescriptor> Descriptor;
    DWORD Index;
    BOOLEAN Active = FALSE;
    BOOLEAN Ended = FALSE;

private:
    LONG RefCount = 1;
    SsMediaSource* Source;
};

class SsMediaSource final : public IMFMediaSourceEx, public IMFGetService, public IMFRateSupport, public IMFRateControl
{
public:
    SsMediaSource(
        _Inout_ std::unique_ptr<SsDemuxer>& Reader) : Demuxer(std::move(Reader)), Worker(this, &SsMediaSource::Run)
    {
        InitializeCriticalSection(&Lock);
        SsModuleLock();
    }

    ~SsMediaSource()
    {
        DeleteCriticalSection(&Lock);
        SsModuleUnlock();
    }

    HRESULT
    Initialize(VOID);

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

    /* IMFMediaEventGenerator */
    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _COM_Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* Context) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _COM_Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    /* IMFMediaSource */
    STDMETHODIMP
    GetCharacteristics(
        _Out_ DWORD* Characteristics) override;

    STDMETHODIMP
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Descriptor) override;

    STDMETHODIMP
    Start(
        _In_opt_ IMFPresentationDescriptor* Descriptor,
        _In_opt_ const GUID* TimeFormat,
        _In_opt_ const PROPVARIANT* StartPosition) override;

    STDMETHODIMP
    Stop(VOID) override;

    STDMETHODIMP
    Pause(VOID) override;

    STDMETHODIMP
    Shutdown(VOID) override;

    /* IMFMediaSourceEx */
    STDMETHODIMP
    GetSourceAttributes(
        _COM_Outptr_ IMFAttributes** Attributes) override;

    STDMETHODIMP
    GetStreamAttributes(
        _In_ DWORD StreamIdentifier,
        _COM_Outptr_ IMFAttributes** Attributes) override;

    STDMETHODIMP
    SetD3DManager(
        _In_opt_ IUnknown* Manager) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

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
        _Inout_opt_ float* NearestSupportedRate) override;

    /* IMFRateControl */
    STDMETHODIMP
    SetRate(
        _In_ BOOL Thin,
        _In_ float Rate) override;

    STDMETHODIMP
    GetRate(
        _Inout_opt_ BOOL* Thin,
        _Out_opt_ float* Rate) override;

    /* Called by the streams */
    HRESULT
    QueueRequest(
        _In_ SsMediaStream* Stream,
        _In_opt_ IUnknown* Token);

    HRESULT
    CheckShutdown(VOID) const
    {
        return (State == SsSourceState::Shutdown) ? MF_E_SHUTDOWN : S_OK;
    }

    CRITICAL_SECTION Lock;

private:
    HRESULT
    Submit(
        _In_ SsOperation* Operation);

    HRESULT
    Run(
        _In_ IMFAsyncResult* Result);

    VOID
    DoStart(
        _In_ SsOperation* Operation);

    VOID
    DoRequest(
        _In_ SsOperation* Operation);

    VOID
    DeliverSample(
        _In_ SsMediaStream* Stream,
        _In_opt_ IUnknown* Token);

    LONG RefCount = 1;
    std::unique_ptr<SsDemuxer> Demuxer;
    RxMfCallback<SsMediaSource> Worker;
    DWORD Queue = 0;
    SsSourceState State = SsSourceState::Stopped;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    RxComPtr<IMFAttributes> SourceAttributes;
    std::vector<RxComPtr<SsMediaStream>> Streams;

    /* Requests that came in while paused, served on the next start */
    std::deque<RxComPtr<SsOperation>> Pending;
    BOOL Thinning = FALSE;
    float CurrentRate = 1.0f;
};

SsMediaStream::SsMediaStream(
    _In_ SsMediaSource* Source,
    _In_ DWORD Index,
    _In_ IMFStreamDescriptor* Descriptor) : Descriptor(Descriptor), Index(Index), Source(Source)
{
    Source->AddRef();
}

SsMediaStream::~SsMediaStream()
{
    Source->Release();
}

STDMETHODIMP
SsMediaStream::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaEventGenerator) || Riid == __uuidof(IMFMediaStream))
    {
        *Object = static_cast<IMFMediaStream*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP
SsMediaStream::GetEvent(
    _In_ DWORD Flags,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> Queue;

    {
        RxMfLock Guard(&Source->Lock);

        if (Events.Get() == nullptr)
            return MF_E_SHUTDOWN;
        Queue = Events;
    }

    /* A blocking wait must not hold the source lock */
    return Queue->GetEvent(Flags, Event);
}

STDMETHODIMP
SsMediaStream::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    RxMfLock Guard(&Source->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->BeginGetEvent(Callback, State);
}

STDMETHODIMP
SsMediaStream::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxMfLock Guard(&Source->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
SsMediaStream::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    RxMfLock Guard(&Source->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
}

STDMETHODIMP
SsMediaStream::GetMediaSource(
    _COM_Outptr_ IMFMediaSource** MediaSource)
{
    RxMfLock Guard(&Source->Lock);

    if (MediaSource == nullptr)
        return E_POINTER;
    *MediaSource = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    *MediaSource = static_cast<IMFMediaSourceEx*>(Source);
    (*MediaSource)->AddRef();
    return S_OK;
}

STDMETHODIMP
SsMediaStream::GetStreamDescriptor(
    _COM_Outptr_ IMFStreamDescriptor** Result)
{
    RxMfLock Guard(&Source->Lock);

    if (Result == nullptr)
        return E_POINTER;
    *Result = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    *Result = Descriptor.Copy();
    return S_OK;
}

STDMETHODIMP
SsMediaStream::RequestSample(
    _In_opt_ IUnknown* Token)
{
    return Source->QueueRequest(this, Token);
}

VOID
SsMediaStream::Shutdown(VOID)
{
    if (Events.Get() != nullptr)
    {
        Events->Shutdown();
        Events.Reset();
    }
}

HRESULT
SsMediaSource::Initialize(VOID)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    DWORD Count = 0;
    DWORD Index;
    BOOL Selected;
    HRESULT hr;

    hr = MFAllocateWorkQueue(&Queue);
    if (FAILED(hr))
        return hr;
    Worker.SetQueue(Queue);

    hr = MFCreateEventQueue(Events.Put());
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(SourceAttributes.Put(), 1);
    if (SUCCEEDED(hr))
        hr = Demuxer->CreatePresentationDescriptor(Presentation.Put());
    if (SUCCEEDED(hr))
        hr = Presentation->GetStreamDescriptorCount(&Count);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count; Index++)
    {
        RxComPtr<SsMediaStream> Stream;

        hr = Presentation->GetStreamDescriptorByIndex(Index, &Selected, Descriptor.Put());
        if (FAILED(hr))
            return hr;
        Stream.Attach(new (std::nothrow) SsMediaStream(this, Index, Descriptor.Get()));
        if (Stream.Get() == nullptr)
            return E_OUTOFMEMORY;
        hr = MFCreateEventQueue(Stream->Events.Put());
        if (FAILED(hr))
            return hr;
        Streams.push_back(Stream);
    }

    return S_OK;
}

STDMETHODIMP
SsMediaSource::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaEventGenerator) || Riid == __uuidof(IMFMediaSource) ||
        Riid == __uuidof(IMFMediaSourceEx))
    {
        *Object = static_cast<IMFMediaSourceEx*>(this);
    }
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFRateSupport))
        *Object = static_cast<IMFRateSupport*>(this);
    else if (Riid == __uuidof(IMFRateControl))
        *Object = static_cast<IMFRateControl*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP
SsMediaSource::GetEvent(
    _In_ DWORD Flags,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> EventQueue;

    {
        RxMfLock Guard(&Lock);

        if (State == SsSourceState::Shutdown)
            return MF_E_SHUTDOWN;
        EventQueue = Events;
    }

    return EventQueue->GetEvent(Flags, Event);
}

STDMETHODIMP
SsMediaSource::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* Context)
{
    RxMfLock Guard(&Lock);
    HRESULT hr = CheckShutdown();

    if (FAILED(hr))
        return hr;
    return Events->BeginGetEvent(Callback, Context);
}

STDMETHODIMP
SsMediaSource::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxMfLock Guard(&Lock);
    HRESULT hr = CheckShutdown();

    if (FAILED(hr))
        return hr;
    return Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
SsMediaSource::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    RxMfLock Guard(&Lock);
    HRESULT hr = CheckShutdown();

    if (FAILED(hr))
        return hr;
    return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
}

STDMETHODIMP
SsMediaSource::GetCharacteristics(
    _Out_ DWORD* Characteristics)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Characteristics == nullptr)
        return E_POINTER;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    *Characteristics = MFMEDIASOURCE_CAN_SEEK | MFMEDIASOURCE_CAN_PAUSE | MFMEDIASOURCE_DOES_NOT_USE_NETWORK;
    return S_OK;
}

STDMETHODIMP
SsMediaSource::CreatePresentationDescriptor(
    _COM_Outptr_ IMFPresentationDescriptor** Descriptor)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Descriptor == nullptr)
        return E_POINTER;
    *Descriptor = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    return Presentation->Clone(Descriptor);
}

HRESULT
SsMediaSource::Submit(
    _In_ SsOperation* Operation)
{
    return MFPutWorkItem(Queue, &Worker, Operation);
}

STDMETHODIMP
SsMediaSource::Start(
    _In_opt_ IMFPresentationDescriptor* Descriptor,
    _In_opt_ const GUID* TimeFormat,
    _In_opt_ const PROPVARIANT* StartPosition)
{
    RxComPtr<SsOperation> Operation;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Descriptor == nullptr || StartPosition == nullptr)
        return E_INVALIDARG;
    if (TimeFormat != nullptr && !IsEqualGUID(*TimeFormat, GUID_NULL))
        return MF_E_UNSUPPORTED_TIME_FORMAT;
    if (StartPosition->vt != VT_I8 && StartPosition->vt != VT_EMPTY)
        return MF_E_UNSUPPORTED_TIME_FORMAT;

    Operation.Attach(new (std::nothrow) SsOperation(SsOperationType::Start));
    if (Operation.Get() == nullptr)
        return E_OUTOFMEMORY;
    Operation->Descriptor = Descriptor;
    PropVariantCopy(&Operation->Position, StartPosition);
    return Submit(Operation.Get());
}

STDMETHODIMP
SsMediaSource::Stop(VOID)
{
    RxComPtr<SsOperation> Operation;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    Operation.Attach(new (std::nothrow) SsOperation(SsOperationType::Stop));
    if (Operation.Get() == nullptr)
        return E_OUTOFMEMORY;
    return Submit(Operation.Get());
}

STDMETHODIMP
SsMediaSource::Pause(VOID)
{
    RxComPtr<SsOperation> Operation;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (State != SsSourceState::Started)
        return MF_E_INVALID_STATE_TRANSITION;

    Operation.Attach(new (std::nothrow) SsOperation(SsOperationType::Pause));
    if (Operation.Get() == nullptr)
        return E_OUTOFMEMORY;
    return Submit(Operation.Get());
}

STDMETHODIMP
SsMediaSource::Shutdown(VOID)
{
    std::vector<RxComPtr<SsMediaStream>> Released;
    std::unique_ptr<SsDemuxer> Reader;
    DWORD OldQueue;

    {
        RxMfLock Guard(&Lock);

        if (State == SsSourceState::Shutdown)
            return MF_E_SHUTDOWN;
        State = SsSourceState::Shutdown;

        for (RxComPtr<SsMediaStream>& Stream : Streams)
            Stream->Shutdown();
        Events->Shutdown();
        Pending.clear();
        Released.swap(Streams);
        Reader = std::move(Demuxer);
        OldQueue = Queue;
        Queue = 0;
    }

    /* The work queue drains on its own; the streams keep this object alive until then */
    MFUnlockWorkQueue(OldQueue);
    return S_OK;
}

STDMETHODIMP
SsMediaSource::GetSourceAttributes(
    _COM_Outptr_ IMFAttributes** Attributes)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Attributes == nullptr)
        return E_POINTER;
    *Attributes = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    *Attributes = SourceAttributes.Copy();
    return S_OK;
}

STDMETHODIMP
SsMediaSource::GetStreamAttributes(
    _In_ DWORD StreamIdentifier,
    _COM_Outptr_ IMFAttributes** Attributes)
{
    RxMfLock Guard(&Lock);
    DWORD Identifier;
    HRESULT hr;

    if (Attributes == nullptr)
        return E_POINTER;
    *Attributes = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    for (RxComPtr<SsMediaStream>& Stream : Streams)
    {
        if (SUCCEEDED(Stream->Descriptor->GetStreamIdentifier(&Identifier)) && Identifier == StreamIdentifier)
            return Stream->Descriptor->QueryInterface(IID_PPV_ARGS(Attributes));
    }

    return MF_E_INVALIDSTREAMNUMBER;
}

STDMETHODIMP
SsMediaSource::SetD3DManager(
    _In_opt_ IUnknown* Manager)
{
    UNREFERENCED_PARAMETER(Manager);

    /* The containers hand out compressed samples only */
    return CheckShutdown();
}

STDMETHODIMP
SsMediaSource::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    if (!IsEqualGUID(Service, MF_RATE_CONTROL_SERVICE))
        return MF_E_UNSUPPORTED_SERVICE;
    if (Riid == __uuidof(IMFRateSupport) || Riid == __uuidof(IMFRateControl))
        return QueryInterface(Riid, Object);
    return E_NOINTERFACE;
}

STDMETHODIMP
SsMediaSource::GetSlowestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* Rate)
{
    SsRateTraits Traits;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Rate == nullptr)
        return E_POINTER;
    *Rate = 0.0f;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    Traits = Demuxer->GetRateTraits();
    if (Thin && !Traits.Thinning)
        return MF_E_THINNING_UNSUPPORTED;
    if (Direction == MFRATE_REVERSE && !Traits.Reverse)
        return MF_E_REVERSE_UNSUPPORTED;
    return S_OK;
}

STDMETHODIMP
SsMediaSource::GetFastestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* Rate)
{
    SsRateTraits Traits;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Rate == nullptr)
        return E_POINTER;
    *Rate = 0.0f;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    Traits = Demuxer->GetRateTraits();
    if (Thin && !Traits.Thinning)
        return MF_E_THINNING_UNSUPPORTED;
    if (Direction == MFRATE_REVERSE && !Traits.Reverse)
        return MF_E_REVERSE_UNSUPPORTED;

    /* Pull sources have no rate ceiling of their own */
    *Rate = (Direction == MFRATE_FORWARD) ? 1000000.0f : -1000000.0f;
    return S_OK;
}

STDMETHODIMP
SsMediaSource::IsRateSupported(
    _In_ BOOL Thin,
    _In_ float Rate,
    _Inout_opt_ float* NearestSupportedRate)
{
    SsRateTraits Traits;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    Traits = Demuxer->GetRateTraits();
    if (Thin && !Traits.Thinning)
        return MF_E_THINNING_UNSUPPORTED;
    if (Rate < 0.0f && !Traits.Reverse)
    {
        if (NearestSupportedRate != nullptr)
            *NearestSupportedRate = 0.0f;
        return MF_E_REVERSE_UNSUPPORTED;
    }
    if (NearestSupportedRate != nullptr)
        *NearestSupportedRate = Rate;
    return S_OK;
}

STDMETHODIMP
SsMediaSource::SetRate(
    _In_ BOOL Thin,
    _In_ float Rate)
{
    RxComPtr<SsOperation> Operation;
    SsRateTraits Traits;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    Traits = Demuxer->GetRateTraits();
    if (Thin && !Traits.Thinning)
        return MF_E_THINNING_UNSUPPORTED;
    if (Rate < 0.0f && !Traits.Reverse)
        return MF_E_REVERSE_UNSUPPORTED;

    Operation.Attach(new (std::nothrow) SsOperation(SsOperationType::SetRate));
    if (Operation.Get() == nullptr)
        return E_OUTOFMEMORY;
    Operation->Thin = Thin;
    Operation->Rate = Rate;
    return Submit(Operation.Get());
}

STDMETHODIMP
SsMediaSource::GetRate(
    _Inout_opt_ BOOL* Thin,
    _Out_opt_ float* Rate)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Rate == nullptr)
        return E_POINTER;

    if (Thin != nullptr)
        *Thin = Thinning;
    *Rate = CurrentRate;
    return S_OK;
}

HRESULT
SsMediaSource::QueueRequest(
    _In_ SsMediaStream* Stream,
    _In_opt_ IUnknown* Token)
{
    RxComPtr<SsOperation> Operation;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (State == SsSourceState::Stopped)
        return MF_E_MEDIA_SOURCE_WRONGSTATE;
    if (!Stream->Active)
        return MF_E_INVALIDREQUEST;
    if (Stream->Ended)
        return MF_E_END_OF_STREAM;

    Operation.Attach(new (std::nothrow) SsOperation(SsOperationType::Request));
    if (Operation.Get() == nullptr)
        return E_OUTOFMEMORY;
    Operation->Stream = Stream->Index;
    Operation->Token = Token;
    return Submit(Operation.Get());
}

VOID
SsMediaSource::DoStart(
    _In_ SsOperation* Operation)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    PROPVARIANT Value;
    BOOLEAN WasStopped = (State == SsSourceState::Stopped);
    BOOLEAN Seeking;
    BOOLEAN Reposition;
    DWORD Count = 0;
    DWORD Index;
    BOOL Selected;
    HRESULT hr = S_OK;

    /* A start while running is a seek; one without a position resumes in place */
    Seeking = (State == SsSourceState::Started || State == SsSourceState::Paused) &&
              Operation->Position.vt == VT_I8;
    Reposition = Operation->Position.vt == VT_I8 || State == SsSourceState::Stopped;

    Operation->Descriptor->GetStreamDescriptorCount(&Count);
    if (Count != Streams.size())
        hr = E_INVALIDARG;

    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        SsMediaStream* Stream = Streams[Index].Get();

        hr = Operation->Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Descriptor.Put());
        if (FAILED(hr))
            break;

        if (!Selected)
        {
            Stream->Active = FALSE;
            continue;
        }

        /* New streams are announced, ones already running are updated */
        Events->QueueEventParamUnk(Stream->Active ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                                   static_cast<IMFMediaStream*>(Stream));
        Stream->Active = TRUE;
        if (Reposition)
            Stream->Ended = FALSE;
    }

    if (SUCCEEDED(hr) && Reposition)
    {
        hr = Demuxer->Seek(Operation->Position.vt == VT_I8 ? Operation->Position.hVal.QuadPart : 0);
        Pending.clear();
    }

    if (FAILED(hr))
    {
        Events->QueueEventParamVar(MESourceStarted, GUID_NULL, hr, nullptr);
        return;
    }

    State = SsSourceState::Started;

    /* The events carry the start time; a resume in place carries none */
    PropVariantInit(&Value);
    if (Operation->Position.vt == VT_I8 && (!Seeking || Demuxer->SeekEventsCarryTime()))
        PropVariantCopy(&Value, &Operation->Position);
    else if (Operation->Position.vt != VT_I8 && WasStopped)
    {
        Value.vt = VT_I8;
        Value.hVal.QuadPart = 0;
    }

    Events->QueueEventParamVar(Seeking ? MESourceSeeked : MESourceStarted, GUID_NULL, S_OK, &Value);
    for (RxComPtr<SsMediaStream>& Stream : Streams)
    {
        if (Stream->Active)
            Stream->Events->QueueEventParamVar(Seeking ? MEStreamSeeked : MEStreamStarted, GUID_NULL, S_OK, &Value);
    }
    PropVariantClear(&Value);

    /* Requests held while paused are served now */
    while (!Pending.empty())
    {
        RxComPtr<SsOperation> Held = Pending.front();

        Pending.pop_front();
        DoRequest(Held.Get());
    }
}

VOID
SsMediaSource::DeliverSample(
    _In_ SsMediaStream* Stream,
    _In_opt_ IUnknown* Token)
{
    RxComPtr<IMFSample> Sample;
    BOOLEAN Finished = TRUE;
    HRESULT hr;

    hr = Demuxer->ReadSample(Stream->Index, Sample.Put());
    if (hr == MF_E_END_OF_STREAM)
    {
        Stream->Ended = TRUE;
        Stream->Events->QueueEventParamVar(MEEndOfStream, GUID_NULL, S_OK, nullptr);

        for (RxComPtr<SsMediaStream>& Each : Streams)
        {
            if (Each->Active && !Each->Ended)
                Finished = FALSE;
        }
        if (Finished)
            Events->QueueEventParamVar(MEEndOfPresentation, GUID_NULL, S_OK, nullptr);
        return;
    }

    if (FAILED(hr))
    {
        Events->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
        return;
    }

    Sample->SetUnknown(MFSampleExtension_Token, Token);
    Stream->Events->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, Sample.Get());
}

VOID
SsMediaSource::DoRequest(
    _In_ SsOperation* Operation)
{
    SsMediaStream* Stream;

    if (Operation->Stream >= Streams.size())
        return;
    Stream = Streams[Operation->Stream].Get();
    if (!Stream->Active || Stream->Ended)
        return;

    if (State == SsSourceState::Paused)
    {
        Pending.push_back(RxComPtr<SsOperation>(Operation));
        return;
    }
    if (State != SsSourceState::Started)
        return;

    DeliverSample(Stream, Operation->Token.Get());
}

HRESULT
SsMediaSource::Run(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IUnknown> Work;
    SsOperation* Operation;
    PROPVARIANT Value;
    RxMfLock Guard(&Lock);

    if (State == SsSourceState::Shutdown)
        return S_OK;
    if (FAILED(Result->GetState(Work.Put())))
        return S_OK;
    Operation = static_cast<SsOperation*>(Work.Get());

    switch (Operation->Type)
    {
        case SsOperationType::Start:
            DoStart(Operation);
            break;

        case SsOperationType::Pause:
            if (State != SsSourceState::Started)
            {
                Events->QueueEventParamVar(MESourcePaused, GUID_NULL, MF_E_INVALID_STATE_TRANSITION, nullptr);
                break;
            }
            State = SsSourceState::Paused;
            Events->QueueEventParamVar(MESourcePaused, GUID_NULL, S_OK, nullptr);
            for (RxComPtr<SsMediaStream>& Stream : Streams)
            {
                if (Stream->Active)
                    Stream->Events->QueueEventParamVar(MEStreamPaused, GUID_NULL, S_OK, nullptr);
            }
            break;

        case SsOperationType::Stop:
            State = SsSourceState::Stopped;
            Pending.clear();
            Events->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
            for (RxComPtr<SsMediaStream>& Stream : Streams)
            {
                if (Stream->Active)
                    Stream->Events->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
            }
            break;

        case SsOperationType::Request:
            DoRequest(Operation);
            break;

        case SsOperationType::SetRate:
            Thinning = Operation->Thin;
            CurrentRate = Operation->Rate;
            PropVariantInit(&Value);
            Value.vt = VT_R4;
            Value.fltVal = CurrentRate;
            Events->QueueEventParamVar(MESourceRateChanged, GUID_NULL, S_OK, &Value);
            break;
    }

    return S_OK;
}

HRESULT
SsCreateMediaSource(
    _Inout_ std::unique_ptr<SsDemuxer>& Demuxer,
    _COM_Outptr_ IMFMediaSource** Source)
{
    RxComPtr<SsMediaSource> Result;
    HRESULT hr;

    *Source = nullptr;
    Result.Attach(new (std::nothrow) SsMediaSource(Demuxer));
    if (Result.Get() == nullptr)
        return E_OUTOFMEMORY;

    hr = Result->Initialize();
    if (FAILED(hr))
    {
        Result->Shutdown();
        return hr;
    }

    *Source = static_cast<IMFMediaSourceEx*>(Result.Copy());
    return S_OK;
}
