/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Archive media sink and stream sinks over a container writer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

class SsMediaSink;

class SsStreamSink final : public IMFStreamSink, public IMFMediaTypeHandler
{
public:
    SsStreamSink(
        _In_ SsMediaSink* Sink,
        _In_ DWORD Identifier,
        _In_ DWORD Index,
        _In_opt_ IMFMediaType* Type);

    ~SsStreamSink();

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

    /* IMFStreamSink */
    STDMETHODIMP
    GetMediaSink(
        _COM_Outptr_ IMFMediaSink** MediaSink) override;

    STDMETHODIMP
    GetIdentifier(
        _Out_ DWORD* Identifier) override;

    STDMETHODIMP
    GetMediaTypeHandler(
        _COM_Outptr_ IMFMediaTypeHandler** Handler) override;

    STDMETHODIMP
    ProcessSample(
        _In_ IMFSample* Sample) override;

    STDMETHODIMP
    PlaceMarker(
        _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
        _In_opt_ const PROPVARIANT* MarkerValue,
        _In_opt_ const PROPVARIANT* ContextValue) override;

    STDMETHODIMP
    Flush(VOID) override;

    /* IMFMediaTypeHandler */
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
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    GetCurrentMediaType(
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* MajorType) override;

    VOID
    Shutdown(VOID);

    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFMediaType> Type;
    DWORD Identifier;
    DWORD Index;
    BOOLEAN Ended = FALSE;

private:
    LONG RefCount = 1;
    SsMediaSink* Sink;
};

enum class SsSinkState
{
    Stopped,
    Started,
    Paused,
    Finalized,
    Shutdown,
};

class SsMediaSink final : public IMFFinalizableMediaSink, public IMFClockStateSink
{
public:
    SsMediaSink(
        _In_ IMFByteStream* Output,
        _Inout_ std::unique_ptr<SsMuxer>& Writer) : Output(Output), Muxer(std::move(Writer))
    {
        InitializeCriticalSection(&Lock);
        SsModuleLock();
    }

    ~SsMediaSink()
    {
        DeleteCriticalSection(&Lock);
        SsModuleUnlock();
    }

    HRESULT
    Initialize(
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_reads_opt_(StreamCount) const DWORD* Identifiers);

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
        _Out_ DWORD* Characteristics) override;

    STDMETHODIMP
    AddStreamSink(
        _In_ DWORD StreamSinkIdentifier,
        _In_opt_ IMFMediaType* MediaType,
        _COM_Outptr_ IMFStreamSink** StreamSink) override;

    STDMETHODIMP
    RemoveStreamSink(
        _In_ DWORD StreamSinkIdentifier) override;

    STDMETHODIMP
    GetStreamSinkCount(
        _Out_ DWORD* Count) override;

    STDMETHODIMP
    GetStreamSinkByIndex(
        _In_ DWORD Index,
        _COM_Outptr_ IMFStreamSink** StreamSink) override;

    STDMETHODIMP
    GetStreamSinkById(
        _In_ DWORD StreamSinkIdentifier,
        _COM_Outptr_ IMFStreamSink** StreamSink) override;

    STDMETHODIMP
    SetPresentationClock(
        _In_opt_ IMFPresentationClock* PresentationClock) override;

    STDMETHODIMP
    GetPresentationClock(
        _COM_Outptr_ IMFPresentationClock** PresentationClock) override;

    STDMETHODIMP
    Shutdown(VOID) override;

    /* IMFFinalizableMediaSink */
    STDMETHODIMP
    BeginFinalize(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* Context) override;

    STDMETHODIMP
    EndFinalize(
        _In_ IMFAsyncResult* Result) override;

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG ClockStartOffset) override;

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
        _In_ float Rate) override;

    /* Called by the stream sinks under the lock */
    HRESULT
    WriteSample(
        _In_ SsStreamSink* Stream,
        _In_ IMFSample* Sample);

    HRESULT
    CheckType(
        _In_ SsStreamSink* Stream,
        _In_ IMFMediaType* Type)
    {
        return Muxer->CheckType(Stream->Index, Type);
    }

    HRESULT
    CheckShutdown(VOID) const
    {
        return (State == SsSinkState::Shutdown) ? MF_E_SHUTDOWN : S_OK;
    }

    BOOLEAN
    IsStarted(VOID) const
    {
        return State == SsSinkState::Started;
    }

    BOOLEAN
    MarkersNeedContext(VOID) const
    {
        return Muxer->MarkersNeedContext();
    }

    HRESULT
    GetPreferredType(
        _COM_Outptr_result_maybenull_ IMFMediaType** Type)
    {
        return Muxer->GetPreferredType(Type);
    }

    CRITICAL_SECTION Lock;

private:
    VOID
    RequestFromAll(VOID);

    LONG RefCount = 1;
    RxComPtr<IMFByteStream> Output;
    std::unique_ptr<SsMuxer> Muxer;
    std::vector<RxComPtr<SsStreamSink>> Streams;
    RxComPtr<IMFPresentationClock> Clock;
    SsSinkState State = SsSinkState::Stopped;
    BOOLEAN Begun = FALSE;
};

SsStreamSink::SsStreamSink(
    _In_ SsMediaSink* Sink,
    _In_ DWORD Identifier,
    _In_ DWORD Index,
    _In_opt_ IMFMediaType* Type) : Type(Type), Identifier(Identifier), Index(Index), Sink(Sink)
{
    Sink->AddRef();
}

SsStreamSink::~SsStreamSink()
{
    Sink->Release();
}

STDMETHODIMP
SsStreamSink::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaEventGenerator) || Riid == __uuidof(IMFStreamSink))
        *Object = static_cast<IMFStreamSink*>(this);
    else if (Riid == __uuidof(IMFMediaTypeHandler))
        *Object = static_cast<IMFMediaTypeHandler*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetEvent(
    _In_ DWORD Flags,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> Queue;

    {
        RxMfLock Guard(&Sink->Lock);

        if (Events.Get() == nullptr)
            return MF_E_SHUTDOWN;
        Queue = Events;
    }

    return Queue->GetEvent(Flags, Event);
}

STDMETHODIMP
SsStreamSink::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    RxMfLock Guard(&Sink->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->BeginGetEvent(Callback, State);
}

STDMETHODIMP
SsStreamSink::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _COM_Outptr_ IMFMediaEvent** Event)
{
    RxMfLock Guard(&Sink->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
SsStreamSink::QueueEvent(
    _In_ MediaEventType EventType,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    RxMfLock Guard(&Sink->Lock);

    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->QueueEventParamVar(EventType, ExtendedType, Status, Value);
}

STDMETHODIMP
SsStreamSink::GetMediaSink(
    _COM_Outptr_ IMFMediaSink** MediaSink)
{
    RxMfLock Guard(&Sink->Lock);

    if (MediaSink == nullptr)
        return E_POINTER;
    *MediaSink = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;

    *MediaSink = static_cast<IMFFinalizableMediaSink*>(Sink);
    (*MediaSink)->AddRef();
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetIdentifier(
    _Out_ DWORD* Result)
{
    RxMfLock Guard(&Sink->Lock);

    if (Result == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    *Result = Identifier;
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetMediaTypeHandler(
    _COM_Outptr_ IMFMediaTypeHandler** Handler)
{
    RxMfLock Guard(&Sink->Lock);

    if (Handler == nullptr)
        return E_POINTER;
    *Handler = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;

    *Handler = static_cast<IMFMediaTypeHandler*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP
SsStreamSink::ProcessSample(
    _In_ IMFSample* Sample)
{
    RxMfLock Guard(&Sink->Lock);
    HRESULT hr;

    if (Sample == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    if (Type.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    if (!Sink->IsStarted())
        return MF_E_INVALIDREQUEST;

    hr = Sink->WriteSample(this, Sample);
    if (FAILED(hr))
    {
        Events->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
        return hr;
    }

    /* Archive sinks take samples as fast as they come */
    return Events->QueueEventParamVar(MEStreamSinkRequestSample, GUID_NULL, S_OK, nullptr);
}

STDMETHODIMP
SsStreamSink::PlaceMarker(
    _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
    _In_opt_ const PROPVARIANT* MarkerValue,
    _In_opt_ const PROPVARIANT* ContextValue)
{
    RxMfLock Guard(&Sink->Lock);

    UNREFERENCED_PARAMETER(MarkerValue);

    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    if (ContextValue == nullptr && Sink->MarkersNeedContext())
        return MF_E_INVALIDTYPE;
    if (MarkerType == MFSTREAMSINK_MARKER_ENDOFSEGMENT)
        Ended = TRUE;

    /* Samples are written as they arrive, so the marker is reached at once */
    return Events->QueueEventParamVar(MEStreamSinkMarker, GUID_NULL, S_OK, ContextValue);
}

STDMETHODIMP
SsStreamSink::Flush(VOID)
{
    RxMfLock Guard(&Sink->Lock);

    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    return S_OK;
}

STDMETHODIMP
SsStreamSink::IsMediaTypeSupported(
    _In_ IMFMediaType* Candidate,
    _Outptr_opt_result_maybenull_ IMFMediaType** Closest)
{
    RxMfLock Guard(&Sink->Lock);
    DWORD Flags = 0;
    HRESULT hr;

    if (Closest != nullptr)
        *Closest = nullptr;
    if (Candidate == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;

    /* A type fixed at creation only accepts its equal */
    if (Type.Get() != nullptr)
    {
        hr = Type->IsEqual(Candidate, &Flags);
        if (hr == S_OK)
            return S_OK;
        if ((Flags & (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES)) !=
            (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES))
        {
            return MF_E_INVALIDMEDIATYPE;
        }
    }

    return Sink->CheckType(this, Candidate);
}

STDMETHODIMP
SsStreamSink::GetMediaTypeCount(
    _Out_ DWORD* Count)
{
    RxMfLock Guard(&Sink->Lock);

    RxComPtr<IMFMediaType> Preferred;

    if (Count == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    *Count = (Type.Get() != nullptr || Sink->GetPreferredType(Preferred.Put()) == S_OK) ? 1 : 0;
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetMediaTypeByIndex(
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Result)
{
    RxMfLock Guard(&Sink->Lock);

    if (Result == nullptr)
        return E_POINTER;
    *Result = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    if (TypeIndex > 0)
        return MF_E_NO_MORE_TYPES;
    if (Type.Get() == nullptr)
        return (Sink->GetPreferredType(Result) == S_OK) ? S_OK : MF_E_NO_MORE_TYPES;
    *Result = Type.Copy();
    return S_OK;
}

STDMETHODIMP
SsStreamSink::SetCurrentMediaType(
    _In_ IMFMediaType* NewType)
{
    RxMfLock Guard(&Sink->Lock);
    HRESULT hr;

    if (NewType == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    if (Sink->IsStarted())
        return MF_E_INVALIDREQUEST;

    hr = Sink->CheckType(this, NewType);
    if (FAILED(hr))
        return hr;
    Type = NewType;
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetCurrentMediaType(
    _COM_Outptr_ IMFMediaType** Result)
{
    RxMfLock Guard(&Sink->Lock);

    if (Result == nullptr)
        return E_POINTER;
    *Result = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    if (Type.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    *Result = Type.Copy();
    return S_OK;
}

STDMETHODIMP
SsStreamSink::GetMajorType(
    _Out_ GUID* MajorType)
{
    RxMfLock Guard(&Sink->Lock);

    if (MajorType == nullptr)
        return E_POINTER;
    if (Events.Get() == nullptr)
        return MF_E_STREAMSINK_REMOVED;
    /* Only the audio only containers start a stream without a type */
    if (Type.Get() == nullptr)
    {
        *MajorType = MFMediaType_Audio;
        return S_OK;
    }
    return Type->GetGUID(MF_MT_MAJOR_TYPE, MajorType);
}

VOID
SsStreamSink::Shutdown(VOID)
{
    if (Events.Get() != nullptr)
    {
        Events->Shutdown();
        Events.Reset();
    }
}

HRESULT
SsMediaSink::Initialize(
    _In_ DWORD StreamCount,
    _In_reads_(StreamCount) IMFMediaType** Types,
    _In_reads_opt_(StreamCount) const DWORD* Identifiers)
{
    DWORD Index;
    HRESULT hr;

    for (Index = 0; Index < StreamCount; Index++)
    {
        RxComPtr<SsStreamSink> Stream;

        if (Types[Index] != nullptr)
        {
            hr = Muxer->CheckType(Index, Types[Index]);
            if (FAILED(hr))
                return hr;
        }

        Stream.Attach(new (std::nothrow) SsStreamSink(this, Identifiers ? Identifiers[Index] : Index + 1, Index,
                                                      Types[Index]));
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
SsMediaSink::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaSink))
        *Object = static_cast<IMFMediaSink*>(this);
    else if (Riid == __uuidof(IMFFinalizableMediaSink) && Muxer && Muxer->NeedsFinalize())
        *Object = static_cast<IMFFinalizableMediaSink*>(this);
    else if (Riid == __uuidof(IMFClockStateSink))
        *Object = static_cast<IMFClockStateSink*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::GetCharacteristics(
    _Out_ DWORD* Characteristics)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Characteristics == nullptr)
        return E_POINTER;
    hr = CheckShutdown();
    if (FAILED(hr) && !Muxer->AnswersAfterShutdown())
        return hr;

    *Characteristics = Muxer->GetCharacteristics();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::AddStreamSink(
    _In_ DWORD StreamSinkIdentifier,
    _In_opt_ IMFMediaType* MediaType,
    _COM_Outptr_ IMFStreamSink** StreamSink)
{
    RxComPtr<SsStreamSink> Stream;
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (StreamSink != nullptr)
        *StreamSink = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Muxer->GetCharacteristics() & MEDIASINK_FIXED_STREAMS)
        return MF_E_STREAMSINKS_FIXED;
    if (StreamSink == nullptr || MediaType == nullptr)
        return E_INVALIDARG;
    if (Begun)
        return MF_E_INVALIDREQUEST;

    for (RxComPtr<SsStreamSink>& Each : Streams)
    {
        if (Each->Identifier == StreamSinkIdentifier)
            return MF_E_STREAMSINK_EXISTS;
    }

    hr = Muxer->CheckType((DWORD)Streams.size(), MediaType);
    if (FAILED(hr))
        return hr;

    Stream.Attach(new (std::nothrow) SsStreamSink(this, StreamSinkIdentifier, (DWORD)Streams.size(), MediaType));
    if (Stream.Get() == nullptr)
        return E_OUTOFMEMORY;
    hr = MFCreateEventQueue(Stream->Events.Put());
    if (FAILED(hr))
        return hr;
    Streams.push_back(Stream);

    *StreamSink = static_cast<IMFStreamSink*>(Stream.Copy());
    return S_OK;
}

STDMETHODIMP
SsMediaSink::RemoveStreamSink(
    _In_ DWORD StreamSinkIdentifier)
{
    RxMfLock Guard(&Lock);
    SIZE_T Index;
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Muxer->GetCharacteristics() & MEDIASINK_FIXED_STREAMS)
        return MF_E_STREAMSINKS_FIXED;

    for (Index = 0; Index < Streams.size(); Index++)
    {
        if (Streams[Index]->Identifier != StreamSinkIdentifier)
            continue;
        if (Begun)
            return MF_E_INVALIDREQUEST;

        Streams[Index]->Shutdown();
        Streams.erase(Streams.begin() + Index);
        for (; Index < Streams.size(); Index++)
            Streams[Index]->Index = (DWORD)Index;
        return S_OK;
    }

    return MF_E_INVALIDSTREAMNUMBER;
}

STDMETHODIMP
SsMediaSink::GetStreamSinkCount(
    _Out_ DWORD* Count)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (Count == nullptr)
        return E_POINTER;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    *Count = (DWORD)Streams.size();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::GetStreamSinkByIndex(
    _In_ DWORD Index,
    _COM_Outptr_ IMFStreamSink** StreamSink)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (StreamSink == nullptr)
        return E_POINTER;
    *StreamSink = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Index >= Streams.size())
        return MF_E_INVALIDINDEX;

    *StreamSink = static_cast<IMFStreamSink*>(Streams[Index].Copy());
    return S_OK;
}

STDMETHODIMP
SsMediaSink::GetStreamSinkById(
    _In_ DWORD StreamSinkIdentifier,
    _COM_Outptr_ IMFStreamSink** StreamSink)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (StreamSink == nullptr)
        return E_POINTER;
    *StreamSink = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    for (RxComPtr<SsStreamSink>& Stream : Streams)
    {
        if (Stream->Identifier == StreamSinkIdentifier)
        {
            *StreamSink = static_cast<IMFStreamSink*>(Stream.Copy());
            return S_OK;
        }
    }

    return MF_E_INVALIDSTREAMNUMBER;
}

STDMETHODIMP
SsMediaSink::SetPresentationClock(
    _In_opt_ IMFPresentationClock* PresentationClock)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    if (Clock.Get() != nullptr)
        Clock->RemoveClockStateSink(this);
    Clock.Reset();
    if (PresentationClock != nullptr)
    {
        hr = PresentationClock->AddClockStateSink(this);
        if (FAILED(hr))
            return hr;
        Clock = PresentationClock;
    }

    return S_OK;
}

STDMETHODIMP
SsMediaSink::GetPresentationClock(
    _COM_Outptr_ IMFPresentationClock** PresentationClock)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (PresentationClock == nullptr)
        return E_POINTER;
    *PresentationClock = nullptr;
    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;
    if (Clock.Get() == nullptr)
        return MF_E_NO_CLOCK;
    *PresentationClock = Clock.Copy();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::Shutdown(VOID)
{
    std::vector<RxComPtr<SsStreamSink>> Released;
    RxComPtr<IMFPresentationClock> OldClock;

    {
        RxMfLock Guard(&Lock);

        if (State == SsSinkState::Shutdown)
            return MF_E_SHUTDOWN;
        State = SsSinkState::Shutdown;

        for (RxComPtr<SsStreamSink>& Stream : Streams)
            Stream->Shutdown();
        Released.swap(Streams);
        OldClock = std::move(Clock);
        Output.Reset();
    }

    if (OldClock.Get() != nullptr)
        OldClock->RemoveClockStateSink(this);
    return S_OK;
}

HRESULT
SsMediaSink::WriteSample(
    _In_ SsStreamSink* Stream,
    _In_ IMFSample* Sample)
{
    std::vector<IMFMediaType*> Types;
    std::vector<DWORD> Identifiers;
    HRESULT hr;

    if (State == SsSinkState::Finalized)
        return MF_E_INVALIDREQUEST;

    /* Every stream's type is known by the first sample, so the headers can start */
    if (!Begun)
    {
        for (RxComPtr<SsStreamSink>& Each : Streams)
        {
            if (Each->Type.Get() == nullptr)
                return MF_E_NOT_INITIALIZED;
            Types.push_back(Each->Type.Get());
            Identifiers.push_back(Each->Identifier);
        }

        hr = Muxer->Begin(Output.Get(), (DWORD)Types.size(), Types.data(), Identifiers.data());
        if (FAILED(hr))
            return hr;
        Begun = TRUE;
    }

    return Muxer->WriteSample(Stream->Index, Sample);
}

VOID
SsMediaSink::RequestFromAll(VOID)
{
    for (RxComPtr<SsStreamSink>& Stream : Streams)
        Stream->Events->QueueEventParamVar(MEStreamSinkRequestSample, GUID_NULL, S_OK, nullptr);
}

STDMETHODIMP
SsMediaSink::BeginFinalize(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* Context)
{
    RxComPtr<IMFAsyncResult> Result;
    std::vector<IMFMediaType*> Types;
    std::vector<DWORD> Identifiers;
    HRESULT Status = S_OK;
    HRESULT hr;

    {
        RxMfLock Guard(&Lock);

        hr = CheckShutdown();
        if (FAILED(hr))
            return hr;
        if (Callback == nullptr)
            return E_INVALIDARG;

        /* A sink that never saw a sample still writes a playable empty file */
        if (!Begun)
        {
            for (RxComPtr<SsStreamSink>& Each : Streams)
            {
                if (Each->Type.Get() != nullptr)
                {
                    Types.push_back(Each->Type.Get());
                    Identifiers.push_back(Each->Identifier);
                }
            }
            if (Types.size() == Streams.size())
            {
                Status = Muxer->Begin(Output.Get(), (DWORD)Types.size(), Types.data(), Identifiers.data());
                Begun = SUCCEEDED(Status);
            }
        }

        if (SUCCEEDED(Status) && Begun && State != SsSinkState::Finalized)
            Status = Muxer->Finish();
        State = SsSinkState::Finalized;
    }

    hr = MFCreateAsyncResult(nullptr, Callback, Context, Result.Put());
    if (FAILED(hr))
        return hr;
    Result->SetStatus(Status);
    return MFPutWorkItemEx(MFASYNC_CALLBACK_QUEUE_STANDARD, Result.Get());
}

STDMETHODIMP
SsMediaSink::EndFinalize(
    _In_ IMFAsyncResult* Result)
{
    if (Result == nullptr)
        return E_INVALIDARG;
    return Result->GetStatus();
}

STDMETHODIMP
SsMediaSink::OnClockStart(
    _In_ MFTIME SystemTime,
    _In_ LONGLONG ClockStartOffset)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    UNREFERENCED_PARAMETER(SystemTime);
    UNREFERENCED_PARAMETER(ClockStartOffset);

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    State = SsSinkState::Started;
    if (Muxer->RequestsBeforeStart())
        RequestFromAll();
    for (RxComPtr<SsStreamSink>& Stream : Streams)
        Stream->Events->QueueEventParamVar(MEStreamSinkStarted, GUID_NULL, S_OK, nullptr);
    if (!Muxer->RequestsBeforeStart())
        RequestFromAll();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::OnClockStop(
    _In_ MFTIME SystemTime)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    UNREFERENCED_PARAMETER(SystemTime);

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    if (State != SsSinkState::Finalized)
        State = SsSinkState::Stopped;
    for (RxComPtr<SsStreamSink>& Stream : Streams)
        Stream->Events->QueueEventParamVar(MEStreamSinkStopped, GUID_NULL, S_OK, nullptr);
    return S_OK;
}

STDMETHODIMP
SsMediaSink::OnClockPause(
    _In_ MFTIME SystemTime)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    UNREFERENCED_PARAMETER(SystemTime);

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    State = SsSinkState::Paused;
    for (RxComPtr<SsStreamSink>& Stream : Streams)
        Stream->Events->QueueEventParamVar(MEStreamSinkPaused, GUID_NULL, S_OK, nullptr);
    return S_OK;
}

STDMETHODIMP
SsMediaSink::OnClockRestart(
    _In_ MFTIME SystemTime)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    UNREFERENCED_PARAMETER(SystemTime);

    hr = CheckShutdown();
    if (FAILED(hr))
        return hr;

    State = SsSinkState::Started;
    for (RxComPtr<SsStreamSink>& Stream : Streams)
        Stream->Events->QueueEventParamVar(MEStreamSinkStarted, GUID_NULL, S_OK, nullptr);
    RequestFromAll();
    return S_OK;
}

STDMETHODIMP
SsMediaSink::OnClockSetRate(
    _In_ MFTIME SystemTime,
    _In_ float Rate)
{
    UNREFERENCED_PARAMETER(SystemTime);
    UNREFERENCED_PARAMETER(Rate);

    return CheckShutdown();
}

HRESULT
SsCreateMediaSink(
    _In_ IMFByteStream* Output,
    _In_ DWORD StreamCount,
    _In_reads_(StreamCount) IMFMediaType** Types,
    _In_reads_opt_(StreamCount) const DWORD* Identifiers,
    _Inout_ std::unique_ptr<SsMuxer>& Muxer,
    _COM_Outptr_ IMFMediaSink** Sink)
{
    RxComPtr<SsMediaSink> Result;
    DWORD Characteristics = 0;
    HRESULT hr;

    *Sink = nullptr;
    if (Output == nullptr)
        return E_INVALIDARG;

    /* Headers are patched once the samples are in, so the stream must take writes and seeks */
    if (SUCCEEDED(Output->GetCapabilities(&Characteristics)) &&
        (Characteristics & (MFBYTESTREAM_IS_WRITABLE | MFBYTESTREAM_IS_SEEKABLE)) !=
            (MFBYTESTREAM_IS_WRITABLE | MFBYTESTREAM_IS_SEEKABLE))
    {
        return MF_E_BYTESTREAM_NOT_SEEKABLE;
    }

    Result.Attach(new (std::nothrow) SsMediaSink(Output, Muxer));
    if (Result.Get() == nullptr)
        return E_OUTOFMEMORY;

    hr = Result->Initialize(StreamCount, Types, Identifiers);
    if (FAILED(hr))
    {
        Result->Shutdown();
        return hr;
    }

    *Sink = static_cast<IMFMediaSink*>(static_cast<IMFFinalizableMediaSink*>(Result.Copy()));
    return S_OK;
}
