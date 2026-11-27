/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Proxy media source shared by the aggregate and sequencer sources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "proxysource.hpp"

#include <algorithm>

/* Stream */

MfProxyStream::MfProxyStream(
    _In_ MfProxySource* Owner,
    _In_ IMFStreamDescriptor* ProxyDescriptor) :
    Parent(Owner), Descriptor(ProxyDescriptor), InnerCallback(this, &MfProxyStream::OnInnerEvent)
{
    Parent->AddRef();
}

MfProxyStream::~MfProxyStream()
{
    Parent->Release();
}

STDMETHODIMP
MfProxyStream::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaStream) || Riid == __uuidof(IMFMediaEventGenerator))
    {
        *Object = static_cast<IMFMediaStream*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
MfProxyStream::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
MfProxyStream::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
MfProxyStream::GetEvent(
    _In_ DWORD Flags,
    _Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> Queue = Events;

    if (Queue.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Queue->GetEvent(Flags, Event);
}

STDMETHODIMP
MfProxyStream::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->BeginGetEvent(Callback, State);
}

STDMETHODIMP
MfProxyStream::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _Outptr_ IMFMediaEvent** Event)
{
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
MfProxyStream::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
}

STDMETHODIMP
MfProxyStream::GetMediaSource(
    _Outptr_ IMFMediaSource** Source)
{
    if (Source == nullptr)
        return E_POINTER;
    *Source = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    *Source = static_cast<IMFMediaSource*>(Parent);
    Parent->AddRef();
    return S_OK;
}

STDMETHODIMP
MfProxyStream::GetStreamDescriptor(
    _Outptr_ IMFStreamDescriptor** StreamDescriptor)
{
    if (StreamDescriptor == nullptr)
        return E_POINTER;
    *StreamDescriptor = nullptr;
    if (Events.Get() == nullptr)
        return MF_E_SHUTDOWN;
    *StreamDescriptor = Descriptor.Copy();
    return S_OK;
}

STDMETHODIMP
MfProxyStream::RequestSample(
    _In_opt_ IUnknown* Token)
{
    RxComPtr<IMFMediaStream> Current;

    {
        RxMfLock Guard(&Parent->Lock);

        if (Events.Get() == nullptr)
            return MF_E_SHUTDOWN;
        Current = Inner;
    }
    if (Current.Get() == nullptr)
        return MF_E_MEDIA_SOURCE_WRONGSTATE;
    return Current->RequestSample(Token);
}

/* Listens to a new inner stream; the same stream again keeps its listener */
VOID
MfProxyStream::Attach(
    _In_opt_ IMFMediaStream* NewInner)
{
    if (NewInner == Inner.Get())
        return;
    Inner = RxComPtr<IMFMediaStream>(NewInner);
    if (Inner.Get() != nullptr)
        Inner->BeginGetEvent(&InnerCallback, Inner.Get());
}

/* Passes each event of the inner stream on unchanged; samples keep their tokens */
HRESULT
MfProxyStream::OnInnerEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IMFMediaEventGenerator> Source;
    RxComPtr<IUnknown> State;
    RxComPtr<IMFMediaEvent> Event;
    MediaEventType Type = MEUnknown;
    GUID Extended = GUID_NULL;
    HRESULT Status = S_OK;
    PROPVARIANT Value;
    BOOLEAN Current;

    if (FAILED(Result->GetState(State.Put())) || FAILED(State->QueryInterface(IID_PPV_ARGS(Source.Put()))))
        return S_OK;
    if (FAILED(Source->EndGetEvent(Result, Event.Put())))
        return S_OK;

    PropVariantInit(&Value);
    Event->GetType(&Type);
    Event->GetExtendedType(&Extended);
    Event->GetStatus(&Status);
    Event->GetValue(&Value);

    {
        RxMfLock Guard(&Parent->Lock);

        Current = Events.Get() != nullptr && static_cast<IUnknown*>(Inner.Get()) == State.Get();
        if (Current)
            Events->QueueEventParamVar(Type, Extended, Status, &Value);
    }
    PropVariantClear(&Value);

    if (Current)
        Source->BeginGetEvent(&InnerCallback, State.Get());
    return S_OK;
}

/* Source */

/* Waits on the events of one inner source */
class MfProxySource::Listener final : public IMFAsyncCallback
{
public:
    Listener(
        _In_ MfProxySource* Owner,
        _In_ SIZE_T InnerIndex,
        _In_ UINT32 OwnerGeneration,
        _In_ IMFMediaEventGenerator* InnerSource) :
        Parent(Owner), Index(InnerIndex), Generation(OwnerGeneration), Source(InnerSource)
    {
        Parent->AddRef();
    }

    ~Listener()
    {
        Parent->Release();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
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
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        RxComPtr<IMFMediaEvent> Event;
        BOOLEAN Live;

        if (FAILED(Source->EndGetEvent(Result, Event.Put())))
            return S_OK;

        {
            RxMfLock Guard(&Parent->Lock);

            Live = !Parent->IsShutdown && Parent->Generation == Generation;
            if (Live)
                Parent->OnInnerEvent(Index, Event.Get());
        }
        if (Live)
            Source->BeginGetEvent(this, nullptr);
        return S_OK;
    }

private:
    LONG RefCount = 1;
    MfProxySource* Parent;
    SIZE_T Index;
    UINT32 Generation;
    RxComPtr<IMFMediaEventGenerator> Source;
};

MfProxySource::MfProxySource()
{
    InitializeCriticalSection(&Lock);
    MfModuleLock();
}

MfProxySource::~MfProxySource()
{
    PropVariantClear(&PendingValue);
    DeleteCriticalSection(&Lock);
    MfModuleUnlock();
}

HRESULT
MfProxySource::InitializeEvents(VOID)
{
    return MFCreateEventQueue(Events.Put());
}

STDMETHODIMP
MfProxySource::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaSource) || Riid == __uuidof(IMFMediaEventGenerator))
        *Object = static_cast<IMFMediaSource*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
MfProxySource::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
MfProxySource::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
MfProxySource::GetEvent(
    _In_ DWORD Flags,
    _Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> Queue;

    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        Queue = Events;
    }
    return Queue->GetEvent(Flags, Event);
}

STDMETHODIMP
MfProxySource::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    return Events->BeginGetEvent(Callback, State);
}

STDMETHODIMP
MfProxySource::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _Outptr_ IMFMediaEvent** Event)
{
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    return Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
MfProxySource::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
}

/* Capabilities every source has, plus warnings any one of them gives */
STDMETHODIMP
MfProxySource::GetCharacteristics(
    _Out_ DWORD* Characteristics)
{
    RxMfLock Guard(&Lock);
    DWORD Shared = ~0UL;
    DWORD Any = 0;
    DWORD Flags;

    if (Characteristics == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;

    for (const MfProxyInner& Inner : Inners)
    {
        Flags = 0;
        if (SUCCEEDED(Inner.Source->GetCharacteristics(&Flags)))
        {
            Shared &= Flags;
            Any |= Flags;
        }
    }
    if (Inners.empty())
        Shared = 0;
    *Characteristics = (Shared & ~(MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_HAS_SLOW_SEEK)) |
                       (Any & (MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_HAS_SLOW_SEEK));
    return S_OK;
}

STDMETHODIMP
MfProxySource::CreatePresentationDescriptor(
    _Outptr_ IMFPresentationDescriptor** Descriptor)
{
    RxMfLock Guard(&Lock);

    if (Descriptor == nullptr)
        return E_POINTER;
    *Descriptor = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Presentation.Get() == nullptr)
        return E_POINTER;
    return Presentation->Clone(Descriptor);
}

/* A stream descriptor with the inner one's types, attributes and current type under a new id */
static
HRESULT
MfCopyStreamDescriptor(
    _In_ IMFStreamDescriptor* Inner,
    _In_ DWORD Identifier,
    _Outptr_ IMFStreamDescriptor** Proxy)
{
    RxComPtr<IMFMediaTypeHandler> InnerHandler;
    RxComPtr<IMFMediaTypeHandler> ProxyHandler;
    RxComPtr<IMFMediaType> Current;
    std::vector<IMFMediaType*> Types;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    *Proxy = nullptr;
    hr = Inner->GetMediaTypeHandler(InnerHandler.Put());
    if (SUCCEEDED(hr))
        hr = InnerHandler->GetMediaTypeCount(&Count);
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        IMFMediaType* Type = nullptr;

        hr = InnerHandler->GetMediaTypeByIndex(Index, &Type);
        if (SUCCEEDED(hr))
            Types.push_back(Type);
    }
    if (SUCCEEDED(hr))
        hr = MFCreateStreamDescriptor(Identifier, (DWORD)Types.size(), Types.data(), Proxy);
    if (SUCCEEDED(hr))
    {
        Inner->CopyAllItems(*Proxy);
        if (SUCCEEDED(InnerHandler->GetCurrentMediaType(Current.Put())) && Current.Get() != nullptr &&
            SUCCEEDED((*Proxy)->GetMediaTypeHandler(ProxyHandler.Put())))
        {
            ProxyHandler->SetCurrentMediaType(Current.Get());
        }
    }
    for (IMFMediaType* Type : Types)
        Type->Release();
    return hr;
}

HRESULT
MfProxySource::SetInners(
    _In_ std::vector<RxComPtr<IMFMediaSource>>& Sources,
    _In_ DWORD FirstId)
{
    std::vector<IMFStreamDescriptor*> Descriptors;
    std::vector<BOOL> Selection;
    UINT64 Duration = 0;
    UINT64 InnerDuration;
    DWORD Identifier = FirstId;
    DWORD Count;
    DWORD Index;
    SIZE_T Source;
    HRESULT hr = S_OK;

    ReleaseInners();
    Generation++;

    for (Source = 0; SUCCEEDED(hr) && Source < Sources.size(); Source++)
    {
        MfProxyInner Inner;

        Inner.Source = Sources[Source];
        hr = Inner.Source->CreatePresentationDescriptor(Inner.Descriptor.Put());
        Count = 0;
        if (SUCCEEDED(hr))
            hr = Inner.Descriptor->GetStreamDescriptorCount(&Count);
        if (SUCCEEDED(hr) && SUCCEEDED(Inner.Descriptor->GetUINT64(MF_PD_DURATION, &InnerDuration)))
            Duration = std::max(Duration, InnerDuration);

        for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
        {
            MfProxyMapping Mapping;
            BOOL Selected = FALSE;

            Mapping.Source = Source;
            Mapping.InnerIndex = Index;
            hr = Inner.Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Mapping.InnerDescriptor.Put());
            if (SUCCEEDED(hr))
                hr = MfCopyStreamDescriptor(Mapping.InnerDescriptor.Get(), Identifier++, Mapping.ProxyDescriptor.Put());
            if (SUCCEEDED(hr))
            {
                Descriptors.push_back(Mapping.ProxyDescriptor.Get());
                Selection.push_back(Selected);
                Mappings.push_back(Mapping);
            }
        }
        if (SUCCEEDED(hr))
            Inners.push_back(Inner);
    }

    if (SUCCEEDED(hr))
        hr = MFCreatePresentationDescriptor((DWORD)Descriptors.size(), Descriptors.data(), Presentation.Put());
    if (SUCCEEDED(hr))
    {
        for (Index = 0; Index < Selection.size(); Index++)
        {
            if (Selection[Index])
                Presentation->SelectStream(Index);
            else
                Presentation->DeselectStream(Index);
        }
        if (Duration != 0)
            Presentation->SetUINT64(MF_PD_DURATION, Duration);
    }

    for (Source = 0; SUCCEEDED(hr) && Source < Inners.size(); Source++)
    {
        Listener* Created = new (std::nothrow) Listener(this, Source, Generation, Inners[Source].Source.Get());

        if (Created == nullptr)
        {
            hr = E_OUTOFMEMORY;
            break;
        }
        Listeners.push_back(RxComPtr<IMFAsyncCallback>(Created));
        Created->Release();
        hr = Inners[Source].Source->BeginGetEvent(Created, nullptr);
    }

    if (FAILED(hr))
        ReleaseInners();
    return hr;
}

VOID
MfProxySource::ReleaseInners(VOID)
{
    Generation++;
    for (MfProxyMapping& Mapping : Mappings)
    {
        if (Mapping.Stream.Get() != nullptr)
        {
            if (Mapping.Stream->Events.Get() != nullptr)
                Mapping.Stream->Events->Shutdown();
            Mapping.Stream->Events.Reset();
            Mapping.Stream->Inner.Reset();
        }
    }
    Mappings.clear();
    Inners.clear();
    Listeners.clear();
    Presentation.Reset();
    PendingReplies = 0;
    EndedSources = 0;
}

STDMETHODIMP
MfProxySource::Start(
    _In_opt_ IMFPresentationDescriptor* Descriptor,
    _In_opt_ const GUID* TimeFormat,
    _In_opt_ const PROPVARIANT* StartPosition)
{
    RxMfLock Guard(&Lock);
    RxComPtr<IMFStreamDescriptor> Stream;
    RxComPtr<IMFMediaTypeHandler> ProxyHandler;
    RxComPtr<IMFMediaTypeHandler> InnerHandler;
    RxComPtr<IMFMediaType> Current;
    DWORD Count = 0;
    DWORD Index;
    DWORD Identifier;
    BOOL Selected;
    SIZE_T Map;
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor == nullptr || StartPosition == nullptr)
        return E_INVALIDARG;
    if (TimeFormat != nullptr && *TimeFormat != GUID_NULL)
        return MF_E_UNSUPPORTED_TIME_FORMAT;

    /* The caller's selection and types go to the inner presentations */
    for (MfProxyMapping& Mapping : Mappings)
        Mapping.Active = FALSE;
    hr = Descriptor->GetStreamDescriptorCount(&Count);
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        Stream.Reset();
        hr = Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Stream.Put());
        if (FAILED(hr) || FAILED(Stream->GetStreamIdentifier(&Identifier)))
            continue;
        for (Map = 0; Map < Mappings.size(); Map++)
        {
            MfProxyMapping& Mapping = Mappings[Map];
            DWORD ProxyId = 0;

            Mapping.ProxyDescriptor->GetStreamIdentifier(&ProxyId);
            if (ProxyId != Identifier)
                continue;
            Mapping.Active = Selected != FALSE;
            ProxyHandler.Reset();
            InnerHandler.Reset();
            Current.Reset();
            if (Selected && SUCCEEDED(Stream->GetMediaTypeHandler(ProxyHandler.Put())) &&
                SUCCEEDED(ProxyHandler->GetCurrentMediaType(Current.Put())) && Current.Get() != nullptr &&
                SUCCEEDED(Mapping.InnerDescriptor->GetMediaTypeHandler(InnerHandler.Put())))
            {
                InnerHandler->SetCurrentMediaType(Current.Get());
            }
        }
    }
    if (FAILED(hr))
        return hr;

    for (const MfProxyMapping& Mapping : Mappings)
    {
        if (Mapping.Active)
            Inners[Mapping.Source].Descriptor->SelectStream(Mapping.InnerIndex);
        else
            Inners[Mapping.Source].Descriptor->DeselectStream(Mapping.InnerIndex);
    }

    PropVariantClear(&PendingValue);
    PendingEvent = MESourceStarted;
    PendingReplies = Inners.size();
    PendingStatus = S_OK;
    EndedSources = 0;
    for (const MfProxyInner& Inner : Inners)
    {
        hr = Inner.Source->Start(Inner.Descriptor.Get(), TimeFormat, StartPosition);
        if (FAILED(hr))
        {
            PendingReplies = 0;
            return hr;
        }
    }
    return S_OK;
}

STDMETHODIMP
MfProxySource::Stop(VOID)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    PropVariantClear(&PendingValue);
    PendingEvent = MESourceStopped;
    PendingReplies = Inners.size();
    PendingStatus = S_OK;
    for (const MfProxyInner& Inner : Inners)
    {
        hr = Inner.Source->Stop();
        if (FAILED(hr))
        {
            PendingReplies = 0;
            return hr;
        }
    }
    return S_OK;
}

STDMETHODIMP
MfProxySource::Pause(VOID)
{
    RxMfLock Guard(&Lock);
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    PropVariantClear(&PendingValue);
    PendingEvent = MESourcePaused;
    PendingReplies = Inners.size();
    PendingStatus = S_OK;
    for (const MfProxyInner& Inner : Inners)
    {
        hr = Inner.Source->Pause();
        if (FAILED(hr))
        {
            PendingReplies = 0;
            return hr;
        }
    }
    return S_OK;
}

STDMETHODIMP
MfProxySource::Shutdown(VOID)
{
    std::vector<MfProxyInner> Owned;
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    IsShutdown = TRUE;

    if (OwnsInners())
        Owned = Inners;
    ReleaseInners();
    for (const MfProxyInner& Inner : Owned)
        Inner.Source->Shutdown();
    Events->Shutdown();
    return S_OK;
}

STDMETHODIMP
MfProxySource::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxMfLock Guard(&Lock);

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Inners.empty())
        return MF_E_UNSUPPORTED_SERVICE;
    return MFGetService(Inners[0].Source.Get(), Service, Riid, Object);
}

VOID
MfProxySource::OnPresentationEnded(VOID)
{
    Post(MEEndOfPresentation, S_OK, nullptr);
}

/* Runs with the lock held, from a listener */
VOID
MfProxySource::OnInnerEvent(
    _In_ SIZE_T Index,
    _In_ IMFMediaEvent* Event)
{
    RxComPtr<IMFMediaStream> InnerStream;
    RxComPtr<IMFStreamDescriptor> InnerDescriptor;
    MediaEventType Type = MEUnknown;
    HRESULT Status = S_OK;
    PROPVARIANT Value;
    PROPVARIANT StreamValue;
    DWORD InnerId = 0;
    DWORD MappedId;
    SIZE_T ActiveSources = 0;
    SIZE_T Source;

    PropVariantInit(&Value);
    Event->GetType(&Type);
    Event->GetStatus(&Status);
    Event->GetValue(&Value);

    switch (Type)
    {
    case MENewStream:
    case MEUpdatedStream:
        if (Value.vt != VT_UNKNOWN || Value.punkVal == nullptr ||
            FAILED(Value.punkVal->QueryInterface(IID_PPV_ARGS(InnerStream.Put()))) ||
            FAILED(InnerStream->GetStreamDescriptor(InnerDescriptor.Put())) ||
            FAILED(InnerDescriptor->GetStreamIdentifier(&InnerId)))
        {
            break;
        }
        for (MfProxyMapping& Mapping : Mappings)
        {
            if (Mapping.Source != Index || FAILED(Mapping.InnerDescriptor->GetStreamIdentifier(&MappedId)) ||
                MappedId != InnerId)
            {
                continue;
            }
            if (Mapping.Stream.Get() == nullptr)
            {
                MfProxyStream* Created = new (std::nothrow) MfProxyStream(this, Mapping.ProxyDescriptor.Get());

                if (Created == nullptr || FAILED(MFCreateEventQueue(Created->Events.Put())))
                {
                    if (Created != nullptr)
                        Created->Release();
                    break;
                }
                Mapping.Stream.Attach(Created);
                Type = MENewStream;
            }
            else
            {
                Type = MEUpdatedStream;
            }
            Mapping.Stream->Attach(InnerStream.Get());
            PropVariantInit(&StreamValue);
            StreamValue.vt = VT_UNKNOWN;
            StreamValue.punkVal = static_cast<IMFMediaStream*>(Mapping.Stream.Get());
            Post(Type, Status, &StreamValue);
            break;
        }
        break;

    case MESourceStarted:
    case MESourceSeeked:
    case MESourceStopped:
    case MESourcePaused:
        /* One reply goes out once every inner source answered */
        if (PendingReplies == 0)
        {
            Post(Type, Status, &Value);
            break;
        }
        if (PendingReplies == Inners.size())
        {
            PendingEvent = Type;
            PropVariantCopy(&PendingValue, &Value);
        }
        if (FAILED(Status) && SUCCEEDED(PendingStatus))
            PendingStatus = Status;
        if (--PendingReplies == 0)
        {
            Post(PendingEvent, PendingStatus, &PendingValue);
            PropVariantClear(&PendingValue);
        }
        break;

    case MEEndOfPresentation:
        for (Source = 0; Source < Inners.size(); Source++)
        {
            for (const MfProxyMapping& Mapping : Mappings)
            {
                if (Mapping.Source == Source && Mapping.Active)
                {
                    ActiveSources++;
                    break;
                }
            }
        }
        if (++EndedSources >= ActiveSources)
            OnPresentationEnded();
        break;

    default:
        Post(Type, Status, &Value);
        break;
    }

    PropVariantClear(&Value);
}

/* The aggregate source numbers its streams after the inner ones, starting at two like Windows */
class MfAggregateSource final : public MfProxySource
{
public:
    HRESULT
    Initialize(
        _In_ IMFCollection* Collection)
    {
        std::vector<RxComPtr<IMFMediaSource>> Sources;
        RxComPtr<IUnknown> Element;
        RxComPtr<IMFMediaSource> Source;
        DWORD Count = 0;
        DWORD Index;
        HRESULT hr;

        hr = InitializeEvents();
        if (SUCCEEDED(hr))
            hr = Collection->GetElementCount(&Count);
        if (FAILED(hr))
            return hr;
        if (Count == 0)
            return E_INVALIDARG;

        for (Index = 0; Index < Count; Index++)
        {
            Element.Reset();
            Source.Reset();
            hr = Collection->GetElement(Index, Element.Put());
            if (SUCCEEDED(hr))
                hr = Element->QueryInterface(IID_PPV_ARGS(Source.Put()));
            if (FAILED(hr))
                return E_INVALIDARG;
            Sources.push_back(Source);
        }

        RxMfLock Guard(&Lock);

        return SetInners(Sources, 2);
    }
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAggregateSource(
    _In_ IMFCollection* Collection,
    _Outptr_ IMFMediaSource** Source)
{
    MfAggregateSource* Created;
    HRESULT hr;

    if (Collection == nullptr || Source == nullptr)
        return E_POINTER;
    *Source = nullptr;

    Created = new (std::nothrow) MfAggregateSource;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize(Collection);
    if (FAILED(hr))
    {
        Created->Shutdown();
        Created->Release();
        return hr;
    }
    *Source = Created;
    return S_OK;
}
