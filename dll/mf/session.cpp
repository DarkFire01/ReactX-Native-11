/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media session: runs a resolved topology against the presentation clock
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

#include <float.h>
#include <math.h>

#include <deque>
#include <memory>

/* Capabilities a session reports for a loaded topology before the source adds its own */
#define RX_SESSION_BASE_CAPS (MFSESSIONCAP_START | MFSESSIONCAP_RATE_FORWARD | MFSESSIONCAP_RATE_REVERSE | \
                              MFSESSIONCAP_DOES_NOT_USE_NETWORK)

enum class RxCommandType
{
    SetTopology,
    ClearTopologies,
    Start,
    Pause,
    Stop,
    Close,
    SetRate,
};

struct RxSessionCommand
{
    RxCommandType Type;
    DWORD Flags = 0;
    RxComPtr<IMFTopology> Topology;
    GUID TimeFormat = GUID_NULL;
    PROPVARIANT Position = {};
    BOOL Thin = FALSE;
    float Rate = 1.0f;
};

enum class RxPlayState
{
    Stopped,
    Started,
    Paused,
};

/* What the session waits for before the running command can finish */
enum class RxWait
{
    None,
    SourceStart,
    SourcePause,
    SourceStop,
    Preroll,
};

/* One node of the running topology and the samples moving through it */
struct RxSessionNode
{
    RxComPtr<IMFTopologyNode> Node;
    MF_TOPOLOGY_TYPE Type = MF_TOPOLOGY_OUTPUT_NODE;

    /* Links: one input, any number of outputs */
    RxSessionNode* Upstream = nullptr;
    DWORD UpstreamOutput = 0;
    std::vector<std::pair<RxSessionNode*, DWORD>> Downstream;

    /* Source stream nodes */
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaStream> Stream;
    DWORD StreamId = 0;
    BOOLEAN Selected = FALSE;

    /* Transform nodes */
    RxComPtr<IMFTransform> Transform;
    BOOLEAN ProvidesSamples = FALSE;
    BOOLEAN Draining = FALSE;
    BOOLEAN InputRequested = FALSE;
    std::deque<RxComPtr<IMFSample>> HeldInput;

    /* Output nodes */
    RxComPtr<IMFStreamSink> StreamSink;
    BOOLEAN SinkEnded = FALSE;
    BOOLEAN IsVideo = FALSE;
    BOOLEAN Scrubbed = FALSE;
    BOOLEAN Prerolling = FALSE;

    /* Tee nodes keep what each output has not asked for yet */
    std::vector<std::deque<RxComPtr<IMFSample>>> TeeQueues;
    std::vector<DWORD> TeeDemand;

    /* Flow state shared by every kind */
    DWORD Demand = 0;
    BOOLEAN Ended = FALSE;
    BOOLEAN MarkIn = FALSE;
};

class RxMediaSession final : public IMFMediaSession, public IMFGetService, public IMFRateControl,
                             public IMFRateSupport
{
public:
    RxMediaSession() : CommandCallback(this, &RxMediaSession::OnCommand),
                       EventCallback(this, &RxMediaSession::OnGeneratorEvent)
    {
        InitializeCriticalSection(&Lock);
        InitializeCriticalSection(&WorkLock);
        MfModuleLock();
    }

    ~RxMediaSession()
    {
        for (RxSessionCommand& Command : Commands)
            PropVariantClear(&Command.Position);
        DeleteCriticalSection(&WorkLock);
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(
        _In_opt_ IMFAttributes* Attributes);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaEventGenerator) ||
            Riid == __uuidof(IMFMediaSession))
        {
            *Object = static_cast<IMFMediaSession*>(this);
        }
        else if (Riid == __uuidof(IMFGetService))
        {
            *Object = static_cast<IMFGetService*>(this);
        }
        else
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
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

    /* IMFMediaEventGenerator */
    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override
    {
        RxComPtr<IMFMediaEventQueue> Queue;

        if (!GetQueue(Queue))
            return MF_E_SHUTDOWN;
        return Queue->GetEvent(Flags, Event);
    }

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        RxComPtr<IMFMediaEventQueue> Queue;

        if (!GetQueue(Queue))
            return MF_E_SHUTDOWN;
        return Queue->BeginGetEvent(Callback, State);
    }

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override
    {
        RxComPtr<IMFMediaEventQueue> Queue;

        if (!GetQueue(Queue))
            return MF_E_SHUTDOWN;
        return Queue->EndGetEvent(Result, Event);
    }

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override
    {
        RxComPtr<IMFMediaEventQueue> Queue;

        if (!GetQueue(Queue))
            return MF_E_SHUTDOWN;
        return Queue->QueueEventParamVar(Type, ExtendedType, Status, Value);
    }

    /* IMFMediaSession */
    STDMETHODIMP
    SetTopology(
        _In_ DWORD Flags,
        _In_opt_ IMFTopology* Topology) override
    {
        RxSessionCommand Command;

        if (Topology == nullptr && !(Flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT))
            return E_INVALIDARG;
        Command.Type = RxCommandType::SetTopology;
        Command.Flags = Flags;
        Command.Topology = RxComPtr<IMFTopology>(Topology);
        return Submit(Command);
    }

    STDMETHODIMP
    ClearTopologies(VOID) override
    {
        RxSessionCommand Command;

        Command.Type = RxCommandType::ClearTopologies;
        return Submit(Command);
    }

    STDMETHODIMP
    Start(
        _In_opt_ const GUID* TimeFormat,
        _In_opt_ const PROPVARIANT* Position) override
    {
        RxSessionCommand Command;
        HRESULT hr;

        Command.Type = RxCommandType::Start;
        if (TimeFormat != nullptr)
            Command.TimeFormat = *TimeFormat;
        if (Position != nullptr)
        {
            hr = PropVariantCopy(&Command.Position, Position);
            if (FAILED(hr))
                return hr;
        }
        hr = Submit(Command);
        if (FAILED(hr))
            PropVariantClear(&Command.Position);
        return hr;
    }

    STDMETHODIMP
    Pause(VOID) override
    {
        RxSessionCommand Command;

        Command.Type = RxCommandType::Pause;
        return Submit(Command);
    }

    STDMETHODIMP
    Stop(VOID) override
    {
        RxSessionCommand Command;

        Command.Type = RxCommandType::Stop;
        return Submit(Command);
    }

    STDMETHODIMP
    Close(VOID) override
    {
        RxSessionCommand Command;

        Command.Type = RxCommandType::Close;
        return Submit(Command);
    }

    STDMETHODIMP
    Shutdown(VOID) override;

    STDMETHODIMP
    GetClock(
        _Outptr_ IMFClock** Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        return Clock->QueryInterface(IID_PPV_ARGS(Result));
    }

    STDMETHODIMP
    GetSessionCapabilities(
        _Out_ DWORD* Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Result = Caps;
        return S_OK;
    }

    STDMETHODIMP
    GetFullTopology(
        _In_ DWORD Flags,
        _In_ TOPOID TopologyId,
        _Outptr_ IMFTopology** Result) override
    {
        RxMfLock Guard(&Lock);
        TOPOID Current;

        if (Result == nullptr)
            return E_POINTER;
        *Result = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Full.Get() == nullptr)
            return MF_E_INVALIDREQUEST;
        if (!(Flags & MFSESSION_GETFULLTOPOLOGY_CURRENT) && SUCCEEDED(Full->GetTopologyID(&Current)) &&
            Current != TopologyId)
        {
            return MF_E_NOT_FOUND;
        }
        *Result = Full.Copy();
        return S_OK;
    }

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    /* IMFRateControl */
    STDMETHODIMP
    SetRate(
        _In_ BOOL Thin,
        _In_ float NewRate) override
    {
        RxSessionCommand Command;

        Command.Type = RxCommandType::SetRate;
        Command.Thin = Thin;
        Command.Rate = NewRate;
        return Submit(Command);
    }

    STDMETHODIMP
    GetRate(
        _Inout_opt_ BOOL* Thin,
        _Inout_opt_ float* Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Thin != nullptr)
            *Thin = Thinned;
        *Result = Rate;
        return S_OK;
    }

    /* IMFRateSupport */
    STDMETHODIMP
    GetSlowestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Result) override
    {
        return BoundRate(Direction, Thin, FALSE, Result);
    }

    STDMETHODIMP
    GetFastestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Result) override
    {
        return BoundRate(Direction, Thin, TRUE, Result);
    }

    STDMETHODIMP
    IsRateSupported(
        _In_ BOOL Thin,
        _In_ float Wanted,
        _Inout_opt_ float* Nearest) override;

private:
    BOOLEAN
    GetQueue(
        _Out_ RxComPtr<IMFMediaEventQueue>& Queue)
    {
        RxMfLock Guard(&Lock);

        Queue = Events;
        return !IsShutdown && Queue.Get() != nullptr;
    }

    HRESULT
    Submit(
        _Inout_ RxSessionCommand& Command);

    HRESULT
    OnCommand(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnGeneratorEvent(
        _In_ IMFAsyncResult* Result);

    VOID
    RunNextCommand(VOID);

    VOID
    FinishCommand(VOID);

    VOID
    Notify(
        _In_ MediaEventType Type,
        _In_ HRESULT Status,
        _In_opt_ IUnknown* Value = nullptr);

    VOID
    NotifyTopologyStatus(
        _In_ MF_TOPOSTATUS Status);

    VOID
    UpdateCaps(
        _In_ DWORD NewCaps);

    VOID
    Fail(
        _In_ HRESULT Status);

    VOID
    FailNode(
        _In_ RxSessionNode* Node,
        _In_ HRESULT Status);

    /* Commands */
    VOID
    DoSetTopology(
        _In_ RxSessionCommand& Command);

    VOID
    DoStart(
        _In_ RxSessionCommand& Command);

    VOID
    FinishStart(
        _In_ HRESULT Status);

    BOOLEAN
    BeginPreroll(VOID);

    VOID
    CompleteStart(VOID);

    VOID
    CheckScrubComplete(VOID);

    VOID
    DoPause(VOID);

    VOID
    FinishPause(
        _In_ HRESULT Status);

    VOID
    DoStop(VOID);

    VOID
    FinishStop(
        _In_ HRESULT Status);

    VOID
    DoClose(VOID);

    VOID
    DoSetRate(
        _In_ RxSessionCommand& Command);

    HRESULT
    GiveSinksClock(VOID);

    /* Topology setup and teardown */
    HRESULT
    BuildPresentation(
        _In_ IMFTopology* Topology);

    VOID
    TearDownPresentation(VOID);

    HRESULT
    ActivateOutputs(
        _In_ IMFTopology* Topology);

    /* Sample flow */
    VOID
    HandleSourceEvent(
        _In_ IMFMediaEvent* Event);

    VOID
    HandleStreamEvent(
        _In_ RxSessionNode* Node,
        _In_ IMFMediaEvent* Event);

    VOID
    HandleSinkEvent(
        _In_ RxSessionNode* Node,
        _In_ IMFMediaEvent* Event);

    VOID
    Pull(
        _In_ RxSessionNode* Node,
        _In_ DWORD Output);

    VOID
    Pump(
        _In_ RxSessionNode* Node);

    VOID
    Push(
        _In_ RxSessionNode* From,
        _In_ DWORD Output,
        _In_ IMFSample* Sample);

    VOID
    Deliver(
        _In_ RxSessionNode* Node,
        _In_ IMFSample* Sample);

    VOID
    EndStream(
        _In_ RxSessionNode* Node);

    VOID
    PropagateEnd(
        _In_ RxSessionNode* From);

    HRESULT
    RenegotiateOutput(
        _In_ RxSessionNode* Node);

    HRESULT
    RestoreSinkFormat(
        _In_ RxSessionNode* Node);

    BOOLEAN
    TrimAtMarkIn(
        _In_ RxSessionNode* Node,
        _In_ IMFSample* Sample,
        _Outptr_result_maybenull_ IMFSample** Trimmed);

    VOID
    CheckEndOfPresentation(VOID);

    VOID
    ResetFlow(
        _In_ BOOLEAN Flush);

    RxSessionNode*
    FindNode(
        _In_ IUnknown* Generator);

    HRESULT
    BoundRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _In_ BOOLEAN Fastest,
        _Out_ float* Result);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;

    /* Held while the presentation below changes, so Shutdown and GetService see it whole */
    CRITICAL_SECTION WorkLock;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFPresentationClock> Clock;
    RxComPtr<IMFAttributes> Configuration;
    RxComPtr<IMFQualityManager> Quality;
    DWORD WorkQueue = 0;
    BOOLEAN IsShutdown = FALSE;
    BOOLEAN IsClosed = FALSE;

    /* Commands run one at a time on the session's own work queue */
    std::deque<RxSessionCommand> Commands;
    BOOLEAN Busy = FALSE;
    RxMfCallback<RxMediaSession> CommandCallback;
    RxMfCallback<RxMediaSession> EventCallback;

    /* The running presentation; touched only on the work queue */
    RxComPtr<IMFTopology> Full;
    RxComPtr<IMFMediaSource> Source;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    std::vector<std::unique_ptr<RxSessionNode>> Nodes;
    std::vector<RxComPtr<IMFActivate>> SinkActivates;
    std::vector<RxComPtr<IMFMediaSink>> Sinks;
    RxPlayState PlayState = RxPlayState::Stopped;
    RxWait Waiting = RxWait::None;
    DWORD PendingStreams = 0;
    BOOLEAN SourceAcknowledged = FALSE;
    HRESULT WaitStatus = S_OK;
    BOOLEAN StartedOnce = FALSE;
    BOOLEAN SinksHaveClock = FALSE;
    BOOLEAN Scrubbing = FALSE;
    BOOLEAN Resuming = FALSE;
    BOOLEAN SourceEnded = FALSE;
    BOOLEAN PresentationEnded = FALSE;
    LONGLONG StartPosition = 0;
    LONGLONG PendingPosition = 0;
    HRESULT ErrorStatus = S_OK;
    DWORD Caps = 0;
    DWORD SourceCharacteristics = 0;
    float Rate = 1.0f;
    BOOL Thinned = FALSE;
};

HRESULT
RxMediaSession::Initialize(
    _In_opt_ IMFAttributes* Attributes)
{
    RxComPtr<IMFPresentationTimeSource> TimeSource;
    GUID Clsid;
    HRESULT hr;

    hr = MFCreateEventQueue(Events.Put());
    if (SUCCEEDED(hr))
        hr = MFCreatePresentationClock(Clock.Put());
    if (SUCCEEDED(hr))
        hr = MFAllocateWorkQueue(&WorkQueue);
    if (FAILED(hr))
        return hr;
    CommandCallback.SetQueue(WorkQueue);
    EventCallback.SetQueue(WorkQueue);

    hr = MFCreateAttributes(Configuration.Put(), 4);
    if (FAILED(hr))
        return hr;
    if (Attributes != nullptr)
        Attributes->CopyAllItems(Configuration.Get());

    if (SUCCEEDED(Configuration->GetGUID(MF_SESSION_QUALITY_MANAGER, &Clsid)))
    {
        if (!IsEqualGUID(Clsid, GUID_NULL))
            CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Quality.Put()));
    }
    else
    {
        MFCreateStandardQualityManager(Quality.Put());
    }
    return S_OK;
}

HRESULT
RxMediaSession::Submit(
    _Inout_ RxSessionCommand& Command)
{
    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (IsClosed && Command.Type != RxCommandType::Close)
            return MF_E_INVALIDREQUEST;
        Commands.push_back(Command);
        Command.Position = {};
    }
    return MFPutWorkItem(WorkQueue, &CommandCallback, nullptr);
}

HRESULT
RxMediaSession::OnCommand(
    _In_ IMFAsyncResult* Result)
{
    UNREFERENCED_PARAMETER(Result);

    RunNextCommand();
    return S_OK;
}

/* Runs queued commands until one has to wait for the source */
VOID
RxMediaSession::RunNextCommand(VOID)
{
    RxMfLock Work(&WorkLock);
    RxSessionCommand Command;

    for (;;)
    {
        {
            RxMfLock Guard(&Lock);

            if (Busy || Commands.empty() || IsShutdown)
                return;
            Command = Commands.front();
            Commands.pop_front();
            Busy = TRUE;
        }

        switch (Command.Type)
        {
            case RxCommandType::SetTopology:
                DoSetTopology(Command);
                break;
            case RxCommandType::ClearTopologies:
                Notify(MESessionTopologiesCleared, S_OK);
                FinishCommand();
                break;
            case RxCommandType::Start:
                DoStart(Command);
                break;
            case RxCommandType::Pause:
                DoPause();
                break;
            case RxCommandType::Stop:
                DoStop();
                break;
            case RxCommandType::Close:
                DoClose();
                break;
            case RxCommandType::SetRate:
                DoSetRate(Command);
                break;
        }
        PropVariantClear(&Command.Position);

        {
            RxMfLock Guard(&Lock);

            if (Busy)
                return;
        }
    }
}

VOID
RxMediaSession::FinishCommand(VOID)
{
    RxMfLock Guard(&Lock);

    Busy = FALSE;
}

VOID
RxMediaSession::Notify(
    _In_ MediaEventType Type,
    _In_ HRESULT Status,
    _In_opt_ IUnknown* Value)
{
    RxComPtr<IMFMediaEventQueue> Queue;

    if (!GetQueue(Queue))
        return;
    if (Value != nullptr)
        Queue->QueueEventParamUnk(Type, GUID_NULL, Status, Value);
    else
        Queue->QueueEventParamVar(Type, GUID_NULL, Status, nullptr);
}

VOID
RxMediaSession::NotifyTopologyStatus(
    _In_ MF_TOPOSTATUS Status)
{
    RxComPtr<IMFMediaEventQueue> Queue;
    RxComPtr<IMFMediaEvent> Event;
    PROPVARIANT Value;

    if (!GetQueue(Queue))
        return;
    Value.vt = VT_UNKNOWN;
    Value.punkVal = Full.Get();
    if (FAILED(MFCreateMediaEvent(MESessionTopologyStatus, GUID_NULL, S_OK, &Value, Event.Put())))
        return;
    Event->SetUINT32(MF_EVENT_TOPOLOGY_STATUS, Status);
    Queue->QueueEvent(Event.Get());
}

VOID
RxMediaSession::UpdateCaps(
    _In_ DWORD NewCaps)
{
    RxComPtr<IMFMediaEventQueue> Queue;
    RxComPtr<IMFMediaEvent> Event;
    DWORD Delta;

    {
        RxMfLock Guard(&Lock);

        Delta = Caps ^ NewCaps;
        Caps = NewCaps;
    }
    if (Delta == 0 || !GetQueue(Queue))
        return;
    if (FAILED(MFCreateMediaEvent(MESessionCapabilitiesChanged, GUID_NULL, S_OK, nullptr, Event.Put())))
        return;
    Event->SetUINT32(MF_EVENT_SESSIONCAPS, NewCaps);
    Event->SetUINT32(MF_EVENT_SESSIONCAPS_DELTA, Delta);
    Queue->QueueEvent(Event.Get());
}

/* The first error while playing is reported once and kept for Close */
VOID
RxMediaSession::Fail(
    _In_ HRESULT Status)
{
    if (FAILED(ErrorStatus))
        return;
    RX_TRACE(L"session error 0x%08lX", Status);
    ErrorStatus = Status;
    Notify(MEError, Status);
}

/* A node that failed takes no more samples; the branches beside it keep going */
VOID
RxMediaSession::FailNode(
    _In_ RxSessionNode* Node,
    _In_ HRESULT Status)
{
    Node->Ended = TRUE;
    Node->Demand = 0;
    Fail(Status);
}

HRESULT
RxMediaSession::ActivateOutputs(
    _In_ IMFTopology* Topology)
{
    RxComPtr<IMFCollection> Outputs;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    hr = Topology->GetOutputNodeCollection(Outputs.Put());
    if (FAILED(hr))
        return hr;
    Outputs->GetElementCount(&Count);

    for (Index = 0; Index < Count; Index++)
    {
        RxComPtr<IMFTopologyNode> Node;
        RxComPtr<IUnknown> Element;
        RxComPtr<IUnknown> Object;
        RxComPtr<IMFActivate> Activate;
        RxComPtr<IMFMediaSink> Sink;
        RxComPtr<IMFStreamSink> StreamSink;
        UINT32 StreamId = 0;
        BOOLEAN Known = FALSE;

        Outputs->GetElement(Index, Element.Put());
        if (Element.Get() == nullptr || FAILED(Element->QueryInterface(IID_PPV_ARGS(Node.Put()))))
            continue;
        if (FAILED(Node->GetObject(Object.Put())))
            return MF_E_TOPO_UNSUPPORTED;

        if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Activate.Put()))))
        {
            hr = Activate->ActivateObject(IID_PPV_ARGS(Sink.Put()));
            if (FAILED(hr))
                return hr;
            Node->GetUINT32(MF_TOPONODE_STREAMID, &StreamId);
            hr = Sink->GetStreamSinkById(StreamId, StreamSink.Put());
            if (FAILED(hr))
                hr = Sink->GetStreamSinkByIndex(0, StreamSink.Put());
            if (FAILED(hr))
                return hr;
            Node->SetObject(StreamSink.Get());
            SinkActivates.push_back(Activate);
        }
        else if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
        {
            Node->GetUINT32(MF_TOPONODE_STREAMID, &StreamId);
            hr = Sink->GetStreamSinkById(StreamId, StreamSink.Put());
            if (FAILED(hr))
                hr = Sink->GetStreamSinkByIndex(0, StreamSink.Put());
            if (FAILED(hr))
                return hr;
            Node->SetObject(StreamSink.Get());
        }
        else if (FAILED(Object->QueryInterface(IID_PPV_ARGS(StreamSink.Put()))))
        {
            return MF_E_TOPO_UNSUPPORTED;
        }

        Sink.Reset();
        if (FAILED(StreamSink->GetMediaSink(Sink.Put())))
            return MF_E_TOPO_UNSUPPORTED;
        for (const RxComPtr<IMFMediaSink>& Entry : Sinks)
            Known = Known || Entry.Get() == Sink.Get();
        if (!Known)
            Sinks.push_back(Sink);
    }

    return S_OK;
}

/* Builds the session's view of a resolved topology */
HRESULT
RxMediaSession::BuildPresentation(
    _In_ IMFTopology* Topology)
{
    WORD Count = 0;
    WORD Index;
    HRESULT hr;

    Topology->GetNodeCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        std::unique_ptr<RxSessionNode> Entry(new (std::nothrow) RxSessionNode);
        RxComPtr<IUnknown> Object;

        if (Entry == nullptr)
            return E_OUTOFMEMORY;
        hr = Topology->GetNode(Index, Entry->Node.Put());
        if (FAILED(hr))
            return hr;
        Entry->Node->GetNodeType(&Entry->Type);

        switch (Entry->Type)
        {
            case MF_TOPOLOGY_SOURCESTREAM_NODE:
            {
                RxComPtr<IMFMediaSource> NodeSource;
                RxComPtr<IMFPresentationDescriptor> NodePresentation;
                BOOL Selected = FALSE;
                DWORD Streams = 0;
                DWORD Stream;

                hr = Entry->Node->GetUnknown(MF_TOPONODE_SOURCE, IID_PPV_ARGS(NodeSource.Put()));
                if (SUCCEEDED(hr))
                    hr = Entry->Node->GetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR,
                                                 IID_PPV_ARGS(NodePresentation.Put()));
                if (SUCCEEDED(hr))
                    hr = Entry->Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(Entry->Descriptor.Put()));
                if (FAILED(hr))
                    return MF_E_TOPO_UNSUPPORTED;
                if (Source.Get() == nullptr)
                {
                    Source = NodeSource;
                    Presentation = NodePresentation;
                }
                else if (Source.Get() != NodeSource.Get())
                {
                    /* Several sources need an aggregate source, as on Windows */
                    return MF_E_TOPO_UNSUPPORTED;
                }
                Entry->Descriptor->GetStreamIdentifier(&Entry->StreamId);

                Presentation->GetStreamDescriptorCount(&Streams);
                for (Stream = 0; Stream < Streams; Stream++)
                {
                    RxComPtr<IMFStreamDescriptor> Descriptor;
                    DWORD Id = 0;

                    if (SUCCEEDED(Presentation->GetStreamDescriptorByIndex(Stream, &Selected, Descriptor.Put())) &&
                        SUCCEEDED(Descriptor->GetStreamIdentifier(&Id)) && Id == Entry->StreamId)
                    {
                        Entry->Selected = Selected != FALSE;
                        break;
                    }
                }
                break;
            }

            case MF_TOPOLOGY_TRANSFORM_NODE:
            {
                MFT_OUTPUT_STREAM_INFO Info = {};

                if (FAILED(Entry->Node->GetObject(Object.Put())) ||
                    FAILED(Object->QueryInterface(IID_PPV_ARGS(Entry->Transform.Put()))))
                {
                    return MF_E_TOPO_UNSUPPORTED;
                }
                if (SUCCEEDED(Entry->Transform->GetOutputStreamInfo(0, &Info)))
                {
                    Entry->ProvidesSamples = (Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                                              MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                }
                break;
            }

            case MF_TOPOLOGY_OUTPUT_NODE:
            {
                RxComPtr<IMFMediaTypeHandler> Handler;
                GUID Major = GUID_NULL;

                hr = RxMfGetOutputStreamSink(Entry->Node.Get(), Entry->StreamSink.Put());
                if (FAILED(hr))
                    return MF_E_TOPO_UNSUPPORTED;
                if (SUCCEEDED(Entry->StreamSink->GetMediaTypeHandler(Handler.Put())) &&
                    SUCCEEDED(Handler->GetMajorType(&Major)))
                {
                    Entry->IsVideo = IsEqualGUID(Major, MFMediaType_Video) != FALSE;
                }
                break;
            }

            default:
                break;
        }

        {
            UINT32 Mark = 0;

            Entry->MarkIn = SUCCEEDED(Entry->Node->GetUINT32(MF_TOPONODE_MARKIN_HERE, &Mark)) && Mark != 0;
        }
        Nodes.push_back(std::move(Entry));
    }

    /* Links between the nodes */
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        DWORD Outputs = 0;
        DWORD Output;

        Entry->Node->GetOutputCount(&Outputs);
        Entry->Downstream.resize(Outputs, { nullptr, 0 });
        for (Output = 0; Output < Outputs; Output++)
        {
            RxComPtr<IMFTopologyNode> Peer;
            DWORD Input;

            if (FAILED(Entry->Node->GetOutput(Output, Peer.Put(), &Input)))
                continue;
            for (const std::unique_ptr<RxSessionNode>& Other : Nodes)
            {
                if (Other->Node.Get() == Peer.Get())
                {
                    Entry->Downstream[Output] = { Other.get(), Input };
                    Other->Upstream = Entry.get();
                    Other->UpstreamOutput = Output;
                    break;
                }
            }
        }
        if (Entry->Type == MF_TOPOLOGY_TEE_NODE)
        {
            Entry->TeeQueues.resize(Outputs);
            Entry->TeeDemand.resize(Outputs, 0);
        }
    }

    if (Source.Get() == nullptr)
        return MF_E_TOPO_UNSUPPORTED;
    Source->GetCharacteristics(&SourceCharacteristics);
    return S_OK;
}

VOID
RxMediaSession::TearDownPresentation(VOID)
{
    for (const RxComPtr<IMFActivate>& Activate : SinkActivates)
        Activate->ShutdownObject();
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->Transform.Get() != nullptr)
            Entry->Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
    SinkActivates.clear();
    Sinks.clear();
    Nodes.clear();
    Source.Reset();
    Presentation.Reset();

    RxMfLock Guard(&Lock);

    Full.Reset();
}

VOID
RxMediaSession::DoSetTopology(
    _In_ RxSessionCommand& Command)
{
    RxComPtr<IMFPresentationTimeSource> TimeSource;
    RxComPtr<IMFTopoLoader> Loader;
    RxComPtr<IMFTopology> Partial;
    RxComPtr<IMFTopology> Resolved;
    RxComPtr<IMFMediaEventQueue> Queue;
    RxComPtr<IMFMediaEvent> Event;
    GUID LoaderClsid;
    HRESULT hr;

    /* A new topology replaces the one playing */
    if (Full.Get() != nullptr)
    {
        if (Source.Get() != nullptr && PlayState != RxPlayState::Stopped)
            Source->Stop();
        Clock->Stop();
        TearDownPresentation();
        PlayState = RxPlayState::Stopped;
    }
    if (Command.Topology.Get() == nullptr)
    {
        FinishCommand();
        return;
    }

    hr = MFCreateTopology(Partial.Put());
    if (SUCCEEDED(hr))
        hr = Partial->CloneFrom(Command.Topology.Get());
    if (SUCCEEDED(hr))
        hr = ActivateOutputs(Partial.Get());

    if (SUCCEEDED(hr) && (Command.Flags & MFSESSION_SETTOPOLOGY_NORESOLUTION))
    {
        Resolved = Partial;
    }
    else if (SUCCEEDED(hr))
    {
        if (SUCCEEDED(Configuration->GetGUID(MF_SESSION_TOPOLOADER, &LoaderClsid)))
            hr = CoCreateInstance(LoaderClsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Loader.Put()));
        else
            hr = MFCreateTopoLoader(Loader.Put());
        if (SUCCEEDED(hr))
            hr = Loader->Load(Partial.Get(), Resolved.Put(), nullptr);
    }
    if (SUCCEEDED(hr))
        hr = BuildPresentation(Resolved.Get());

    /* Sinks that keep time drive the clock; otherwise the system clock does */
    for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
    {
        if (FAILED(hr) || TimeSource.Get() != nullptr)
            break;
        Sink->QueryInterface(IID_PPV_ARGS(TimeSource.Put()));
    }
    if (SUCCEEDED(hr) && TimeSource.Get() == nullptr)
        hr = MFCreateSystemTimeSource(TimeSource.Put());
    if (SUCCEEDED(hr))
        hr = Clock->SetTimeSource(TimeSource.Get());

    if (FAILED(hr))
    {
        RX_TRACE(L"session topology failed 0x%08lX", hr);
        TearDownPresentation();
        Notify(MESessionTopologySet, hr, Command.Topology.Get());
        FinishCommand();
        return;
    }

    {
        RxMfLock Guard(&Lock);

        Full = Resolved;
    }
    StartedOnce = FALSE;
    SinksHaveClock = FALSE;
    PlayState = RxPlayState::Stopped;
    StartPosition = 0;
    ErrorStatus = S_OK;

    if (Quality.Get() != nullptr)
    {
        Quality->NotifyTopology(Full.Get());
        Quality->NotifyPresentationClock(Clock.Get());
    }

    /* Listen to the source and every stream sink */
    Source->BeginGetEvent(&EventCallback, Source.Get());
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->StreamSink.Get() != nullptr)
            Entry->StreamSink->BeginGetEvent(&EventCallback, Entry->StreamSink.Get());
    }

    Notify(MESessionTopologySet, S_OK, Full.Get());
    if (GetQueue(Queue) && SUCCEEDED(MFCreateMediaEvent(MESessionNotifyPresentationTime, GUID_NULL, S_OK, nullptr,
                                                         Event.Put())))
    {
        Event->SetUINT64(MF_EVENT_START_PRESENTATION_TIME, 0);
        Event->SetUINT64(MF_EVENT_PRESENTATION_TIME_OFFSET, 0);
        Event->SetUINT64(MF_EVENT_START_PRESENTATION_TIME_AT_OUTPUT, 0);
        Queue->QueueEvent(Event.Get());
    }
    UpdateCaps(RX_SESSION_BASE_CAPS | ((SourceCharacteristics & MFMEDIASOURCE_CAN_SEEK) ? MFSESSIONCAP_SEEK : 0));
    NotifyTopologyStatus(MF_TOPOSTATUS_READY);
    FinishCommand();
}

VOID
RxMediaSession::DoStart(
    _In_ RxSessionCommand& Command)
{
    HRESULT hr;

    if (Full.Get() == nullptr || FAILED(ErrorStatus))
    {
        Notify(MESessionStarted, FAILED(ErrorStatus) ? ErrorStatus : MF_E_INVALIDREQUEST);
        FinishCommand();
        return;
    }

    hr = GiveSinksClock();
    if (FAILED(hr))
    {
        Notify(MESessionStarted, hr);
        FinishCommand();
        return;
    }

    /* An empty position resumes from a pause and starts over otherwise */
    Resuming = Command.Position.vt == VT_EMPTY && PlayState == RxPlayState::Paused;
    if (Command.Position.vt == VT_I8)
        PendingPosition = Command.Position.hVal.QuadPart;
    else if (!Resuming && PlayState != RxPlayState::Started)
        PendingPosition = 0;
    else
        PendingPosition = PRESENTATION_CURRENT_POSITION;

    /* Starting from a stopped or ended state, or seeking, drops whatever is in flight */
    if (!Resuming)
        ResetFlow(TRUE);

    /* Each selected stream in the topology reports its own start */
    PendingStreams = 0;
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->Type == MF_TOPOLOGY_SOURCESTREAM_NODE && Entry->Selected)
            PendingStreams++;
    }

    /* A stopped or ended source starts over rather than from where it ended */
    if (Command.Position.vt == VT_EMPTY && PlayState == RxPlayState::Stopped)
    {
        Command.Position.vt = VT_I8;
        Command.Position.hVal.QuadPart = 0;
    }

    Waiting = RxWait::SourceStart;
    SourceAcknowledged = FALSE;
    WaitStatus = S_OK;
    hr = Source->Start(Presentation.Get(), &Command.TimeFormat, &Command.Position);
    if (FAILED(hr))
    {
        Waiting = RxWait::None;
        Notify(MESessionStarted, hr);
        FinishCommand();
    }
}

VOID
RxMediaSession::FinishStart(
    _In_ HRESULT Status)
{
    MFTIME Now = 0;
    BOOLEAN First;

    Waiting = RxWait::None;
    if (FAILED(Status))
    {
        Notify(MESessionStarted, Status);
        FinishCommand();
        return;
    }

    if (PendingPosition != PRESENTATION_CURRENT_POSITION)
        StartPosition = PendingPosition;
    else if (SUCCEEDED(Clock->GetTime(&Now)))
        StartPosition = Now;

    First = !StartedOnce;
    StartedOnce = TRUE;
    SourceEnded = FALSE;
    PresentationEnded = FALSE;
    PlayState = RxPlayState::Started;
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->Transform.Get() != nullptr && !Resuming)
        {
            Entry->Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
            Entry->Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        }
    }

    if (First)
        NotifyTopologyStatus(MF_TOPOSTATUS_STARTED_SOURCE);
    /* A scrub shows its frame when the clock starts at rate zero, so it is not prerolled */
    if (!Resuming && Rate != 0.0f && BeginPreroll())
        return;
    CompleteStart();
}

/* Sinks that can preroll get samples up to the start position before the clock runs */
BOOLEAN
RxMediaSession::BeginPreroll(VOID)
{
    DWORD Pending = 0;

    for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
    {
        RxComPtr<IMFMediaSinkPreroll> Preroll;
        DWORD Characteristics = 0;

        if (FAILED(Sink->GetCharacteristics(&Characteristics)) || !(Characteristics & MEDIASINK_CAN_PREROLL) ||
            FAILED(Sink->QueryInterface(IID_PPV_ARGS(Preroll.Put()))))
        {
            continue;
        }

        for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
        {
            RxComPtr<IMFMediaSink> Owner;

            if (Entry->StreamSink.Get() != nullptr && SUCCEEDED(Entry->StreamSink->GetMediaSink(Owner.Put())) &&
                Owner.Get() == Sink.Get())
            {
                Entry->Prerolling = TRUE;
                Pending++;
            }
        }
        if (FAILED(Preroll->NotifyPreroll(StartPosition)))
        {
            for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
                Entry->Prerolling = FALSE;
            return FALSE;
        }
    }

    if (Pending == 0)
        return FALSE;
    Waiting = RxWait::Preroll;
    return TRUE;
}

VOID
RxMediaSession::CompleteStart(VOID)
{
    Waiting = RxWait::None;

    /* At rate zero each video sink shows one frame and the session reports when all have */
    Scrubbing = Rate == 0.0f;
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        Entry->Scrubbed = FALSE;
        Entry->Prerolling = FALSE;
    }

    Clock->Start(Resuming ? PRESENTATION_CURRENT_POSITION : StartPosition);
    UpdateCaps(Caps | ((SourceCharacteristics & MFMEDIASOURCE_CAN_PAUSE) ? MFSESSIONCAP_PAUSE : 0));
    Notify(MESessionStarted, S_OK);
    CheckScrubComplete();
    FinishCommand();
}

/* Reports the scrub once every selected video branch has shown its frame */
VOID
RxMediaSession::CheckScrubComplete(VOID)
{
    if (!Scrubbing)
        return;
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->Type == MF_TOPOLOGY_OUTPUT_NODE && Entry->IsVideo && !Entry->Scrubbed && !Entry->SinkEnded)
            return;
    }
    Scrubbing = FALSE;
    Notify(MESessionScrubSampleComplete, S_OK);
}

VOID
RxMediaSession::DoPause(VOID)
{
    HRESULT hr;

    if (PlayState != RxPlayState::Started || Full.Get() == nullptr)
    {
        Notify(MESessionPaused,
               PlayState == RxPlayState::Paused ? MF_E_INVALIDREQUEST : MF_E_SESSION_PAUSEWHILESTOPPED);
        FinishCommand();
        return;
    }

    Scrubbing = FALSE;
    Waiting = RxWait::SourcePause;
    hr = Source->Pause();
    if (FAILED(hr))
        FinishPause(hr);
}

VOID
RxMediaSession::FinishPause(
    _In_ HRESULT Status)
{
    Waiting = RxWait::None;
    if (SUCCEEDED(Status))
    {
        Clock->Pause();
        PlayState = RxPlayState::Paused;
        UpdateCaps(Caps & ~MFSESSIONCAP_PAUSE);
    }
    Notify(MESessionPaused, Status);
    FinishCommand();
}

VOID
RxMediaSession::DoStop(VOID)
{
    HRESULT hr;

    if (PlayState == RxPlayState::Stopped || Full.Get() == nullptr)
    {
        Notify(MESessionStopped, S_OK);
        FinishCommand();
        return;
    }

    Scrubbing = FALSE;
    Waiting = RxWait::SourceStop;
    hr = Source->Stop();
    if (FAILED(hr))
        FinishStop(hr);
}

VOID
RxMediaSession::FinishStop(
    _In_ HRESULT Status)
{
    Waiting = RxWait::None;
    Clock->Stop();
    PlayState = RxPlayState::Stopped;
    ResetFlow(TRUE);
    UpdateCaps(Caps & ~MFSESSIONCAP_PAUSE);
    Notify(MESessionStopped, Status);
    FinishCommand();
}

VOID
RxMediaSession::DoClose(VOID)
{
    if (Full.Get() != nullptr)
    {
        if (PlayState != RxPlayState::Stopped)
        {
            Source->Stop();
            Clock->Stop();
            PlayState = RxPlayState::Stopped;
        }
        ResetFlow(TRUE);
        TearDownPresentation();
    }
    if (Quality.Get() != nullptr)
        Quality->NotifyTopology(nullptr);

    {
        RxMfLock Guard(&Lock);

        IsClosed = TRUE;
    }
    if (SUCCEEDED(ErrorStatus))
        UpdateCaps(Caps & ~(MFSESSIONCAP_START | MFSESSIONCAP_SEEK | MFSESSIONCAP_PAUSE));
    Notify(MESessionClosed, ErrorStatus);
    FinishCommand();
}

/* Sinks get the clock once the presentation first needs it, at a start or a rate change */
HRESULT
RxMediaSession::GiveSinksClock(VOID)
{
    HRESULT hr;

    if (SinksHaveClock)
        return S_OK;
    for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
    {
        hr = Sink->SetPresentationClock(Clock.Get());
        if (FAILED(hr))
            return hr;
    }
    SinksHaveClock = TRUE;
    return S_OK;
}

VOID
RxMediaSession::DoSetRate(
    _In_ RxSessionCommand& Command)
{
    RxComPtr<IMFRateControl> SourceRate;
    RxComPtr<IMFRateControl> ClockRate;
    PROPVARIANT Value;
    HRESULT hr = S_OK;

    /* Windows takes a rate change out of rate zero while started and never applies it */
    if (PlayState == RxPlayState::Started && Rate == 0.0f && Command.Rate != 0.0f)
    {
        FinishCommand();
        return;
    }

    if (Source.Get() != nullptr &&
        SUCCEEDED(MFGetService(Source.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(SourceRate.Put()))))
    {
        hr = SourceRate->SetRate(Command.Thin, Command.Rate);
    }
    if (SUCCEEDED(hr) && Full.Get() != nullptr)
        hr = GiveSinksClock();

    /* The clock only hears about a rate that actually changes */
    if (SUCCEEDED(hr) && Command.Rate != Rate && SUCCEEDED(Clock->QueryInterface(IID_PPV_ARGS(ClockRate.Put()))))
        hr = ClockRate->SetRate(FALSE, Command.Rate);
    if (SUCCEEDED(hr))
    {
        RxMfLock Guard(&Lock);

        Rate = Command.Rate;
        Thinned = Command.Thin;
    }

    Value.vt = VT_R4;
    Value.fltVal = Command.Rate;
    {
        RxComPtr<IMFMediaEventQueue> Queue;

        if (GetQueue(Queue))
            Queue->QueueEventParamVar(MESessionRateChanged, GUID_NULL, hr, &Value);
    }
    FinishCommand();
}

/* Drops samples in flight; with Flush the transforms and sinks are flushed as well */
VOID
RxMediaSession::ResetFlow(
    _In_ BOOLEAN Flush)
{
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        Entry->Demand = 0;
        Entry->Ended = FALSE;
        Entry->Draining = FALSE;
        Entry->InputRequested = FALSE;
        Entry->SinkEnded = FALSE;
        Entry->HeldInput.clear();
        for (std::deque<RxComPtr<IMFSample>>& Queue : Entry->TeeQueues)
            Queue.clear();
        for (DWORD& Demand : Entry->TeeDemand)
            Demand = 0;
        if (Flush && Entry->Transform.Get() != nullptr)
            Entry->Transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        if (Flush && Entry->StreamSink.Get() != nullptr)
            Entry->StreamSink->Flush();
    }
}

RxSessionNode*
RxMediaSession::FindNode(
    _In_ IUnknown* Generator)
{
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (static_cast<IUnknown*>(Entry->Stream.Get()) == Generator ||
            static_cast<IUnknown*>(Entry->StreamSink.Get()) == Generator)
        {
            return Entry.get();
        }
    }
    return nullptr;
}

/* Every event generator the session listens to calls back here, on the session's queue */
HRESULT
RxMediaSession::OnGeneratorEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IMFMediaEventGenerator> Generator;
    RxComPtr<IMFMediaEvent> Event;
    RxComPtr<IUnknown> State;
    RxSessionNode* Node;
    MediaEventType Type = MEUnknown;
    HRESULT hr;

    hr = Result->GetState(State.Put());
    if (FAILED(hr) || State.Get() == nullptr || FAILED(State->QueryInterface(IID_PPV_ARGS(Generator.Put()))))
        return S_OK;
    hr = Generator->EndGetEvent(Result, Event.Put());
    if (FAILED(hr))
        return S_OK;

    RxMfLock Work(&WorkLock);
    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return S_OK;
    }

    Event->GetType(&Type);
    if (static_cast<IUnknown*>(Source.Get()) == State.Get())
    {
        HandleSourceEvent(Event.Get());
        if (Source.Get() != nullptr && static_cast<IUnknown*>(Source.Get()) == State.Get())
            Source->BeginGetEvent(&EventCallback, Source.Get());
    }
    else
    {
        Node = FindNode(State.Get());
        if (Node == nullptr)
            return S_OK;
        if (Node->Stream.Get() != nullptr && static_cast<IUnknown*>(Node->Stream.Get()) == State.Get())
            HandleStreamEvent(Node, Event.Get());
        else
            HandleSinkEvent(Node, Event.Get());

        /* The node may be gone when the event tore the presentation down */
        Node = FindNode(State.Get());
        if (Node != nullptr)
            Generator->BeginGetEvent(&EventCallback, State.Get());
    }

    RunNextCommand();
    return S_OK;
}

VOID
RxMediaSession::HandleSourceEvent(
    _In_ IMFMediaEvent* Event)
{
    MediaEventType Type = MEUnknown;
    HRESULT Status = S_OK;
    PROPVARIANT Value;

    Event->GetType(&Type);
    Event->GetStatus(&Status);

    switch (Type)
    {
        case MENewStream:
        case MEUpdatedStream:
        {
            RxComPtr<IMFMediaStream> Stream;
            RxComPtr<IMFStreamDescriptor> Descriptor;
            DWORD Id = 0;

            PropVariantInit(&Value);
            if (FAILED(Event->GetValue(&Value)) || Value.vt != VT_UNKNOWN || Value.punkVal == nullptr ||
                FAILED(Value.punkVal->QueryInterface(IID_PPV_ARGS(Stream.Put()))))
            {
                PropVariantClear(&Value);
                return;
            }
            PropVariantClear(&Value);
            if (FAILED(Stream->GetStreamDescriptor(Descriptor.Put())) || FAILED(Descriptor->GetStreamIdentifier(&Id)))
                return;
            for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
            {
                if (Entry->Type == MF_TOPOLOGY_SOURCESTREAM_NODE && Entry->StreamId == Id &&
                    Entry->Stream.Get() != Stream.Get())
                {
                    Entry->Stream = Stream;
                    Stream->BeginGetEvent(&EventCallback, Stream.Get());
                }
            }
            break;
        }

        case MESourceStarted:
        case MESourceSeeked:
            if (Waiting == RxWait::SourceStart)
            {
                SourceAcknowledged = TRUE;
                WaitStatus = Status;
                if (FAILED(Status) || PendingStreams == 0)
                    FinishStart(Status);
            }
            break;

        case MESourcePaused:
            if (Waiting == RxWait::SourcePause)
                FinishPause(Status);
            break;

        case MESourceStopped:
            if (Waiting == RxWait::SourceStop)
                FinishStop(Status);
            break;

        case MEEndOfPresentation:
            SourceEnded = TRUE;
            CheckEndOfPresentation();
            break;

        case MEError:
            Fail(Status);
            break;

        default:
            break;
    }
}

VOID
RxMediaSession::HandleStreamEvent(
    _In_ RxSessionNode* Node,
    _In_ IMFMediaEvent* Event)
{
    MediaEventType Type = MEUnknown;
    HRESULT Status = S_OK;
    PROPVARIANT Value;

    Event->GetType(&Type);
    Event->GetStatus(&Status);

    switch (Type)
    {
        case MEStreamStarted:
        case MEStreamSeeked:
            if (Waiting == RxWait::SourceStart && PendingStreams != 0)
            {
                PendingStreams--;
                if (PendingStreams == 0 && SourceAcknowledged)
                    FinishStart(WaitStatus);
            }
            break;

        case MEMediaSample:
        {
            RxComPtr<IMFSample> Sample;

            PropVariantInit(&Value);
            if (SUCCEEDED(Event->GetValue(&Value)) && Value.vt == VT_UNKNOWN && Value.punkVal != nullptr)
                Value.punkVal->QueryInterface(IID_PPV_ARGS(Sample.Put()));
            PropVariantClear(&Value);
            if (Node->Demand != 0)
                Node->Demand--;
            if (Sample.Get() != nullptr && PlayState != RxPlayState::Stopped)
                Push(Node, 0, Sample.Get());
            break;
        }

        case MEEndOfStream:
            Node->Demand = 0;
            EndStream(Node);
            break;

        case MEError:
            Fail(Status);
            break;

        default:
            break;
    }
}

VOID
RxMediaSession::HandleSinkEvent(
    _In_ RxSessionNode* Node,
    _In_ IMFMediaEvent* Event)
{
    MediaEventType Type = MEUnknown;
    HRESULT Status = S_OK;

    Event->GetType(&Type);
    Event->GetStatus(&Status);

    switch (Type)
    {
        case MEStreamSinkRequestSample:
            if (PlayState == RxPlayState::Stopped || Node->Ended || Node->Upstream == nullptr)
                break;
            Pull(Node->Upstream, Node->UpstreamOutput);
            break;

        case MEStreamSinkPrerolled:
            if (Waiting != RxWait::Preroll || !Node->Prerolling)
                break;
            Node->Prerolling = FALSE;
            for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
            {
                if (Entry->Prerolling)
                    return;
            }
            CompleteStart();
            break;

        case MEStreamSinkFormatInvalidated:
            if (FAILED(RestoreSinkFormat(Node)))
                RX_TRACE(L"session could not give the sink a format again");
            break;

        case MEStreamSinkScrubSampleComplete:
            if (!Scrubbing)
                break;
            Node->Scrubbed = TRUE;
            CheckScrubComplete();
            break;

        case MEStreamSinkMarker:
            if (SUCCEEDED(Status) && Node->Ended && !Node->SinkEnded)
            {
                Node->SinkEnded = TRUE;
                CheckEndOfPresentation();
            }
            break;

        case MEError:
            Fail(Status);
            break;

        default:
            break;
    }
}

/* A downstream node wants one more sample from Output of Node */
VOID
RxMediaSession::Pull(
    _In_ RxSessionNode* Node,
    _In_ DWORD Output)
{
    HRESULT hr;

    switch (Node->Type)
    {
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            if (Node->Ended || Node->Stream.Get() == nullptr)
                return;
            Node->Demand++;
            hr = Node->Stream->RequestSample(nullptr);
            if (FAILED(hr) && hr != MF_E_END_OF_STREAM)
            {
                Node->Demand--;
                RX_TRACE(L"session sample request failed 0x%08lX", hr);
            }
            break;

        case MF_TOPOLOGY_TRANSFORM_NODE:
            Node->Demand++;
            Pump(Node);
            break;

        case MF_TOPOLOGY_TEE_NODE:
            if (Output >= Node->TeeQueues.size())
                return;
            if (!Node->TeeQueues[Output].empty())
            {
                RxComPtr<IMFSample> Sample = Node->TeeQueues[Output].front();

                Node->TeeQueues[Output].pop_front();
                Deliver(Node->Downstream[Output].first, Sample.Get());
                return;
            }
            Node->TeeDemand[Output]++;
            if (Node->Ended)
            {
                PropagateEnd(Node);
                return;
            }
            if (!Node->InputRequested && Node->Upstream != nullptr)
            {
                Node->InputRequested = TRUE;
                Pull(Node->Upstream, Node->UpstreamOutput);
            }
            break;

        default:
            break;
    }
}

/* Takes what a transform can produce while something downstream wants it */
VOID
RxMediaSession::Pump(
    _In_ RxSessionNode* Node)
{
    MFT_OUTPUT_DATA_BUFFER Output;
    MFT_OUTPUT_STREAM_INFO Info;
    DWORD Status;
    HRESULT hr;

    while (Node->Demand != 0 && !Node->Ended)
    {
        RxComPtr<IMFSample> Allocated;

        Output = {};
        if (!Node->ProvidesSamples)
        {
            RxComPtr<IMFMediaBuffer> Buffer;

            Info = {};
            hr = Node->Transform->GetOutputStreamInfo(0, &Info);
            if (SUCCEEDED(hr))
                hr = MFCreateSample(Allocated.Put());
            if (SUCCEEDED(hr))
            {
                hr = Info.cbAlignment > 1 ? MFCreateAlignedMemoryBuffer(Info.cbSize, Info.cbAlignment - 1, Buffer.Put())
                                          : MFCreateMemoryBuffer(Info.cbSize, Buffer.Put());
            }
            if (SUCCEEDED(hr))
                hr = Allocated->AddBuffer(Buffer.Get());
            if (FAILED(hr))
            {
                FailNode(Node, hr);
                return;
            }
            Output.pSample = Allocated.Get();
        }

        Status = 0;
        hr = Node->Transform->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
            Output.pEvents->Release();

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
        {
            if (Node->Draining)
            {
                Node->Ended = TRUE;
                PropagateEnd(Node);
                return;
            }

            /* Input held back while the transform was full goes in first */
            if (!Node->HeldInput.empty())
            {
                RxComPtr<IMFSample> Held = Node->HeldInput.front();

                Node->HeldInput.pop_front();
                hr = Node->Transform->ProcessInput(0, Held.Get(), 0);
                if (FAILED(hr))
                {
                    FailNode(Node, hr);
                    return;
                }
                continue;
            }
            if (!Node->InputRequested && Node->Upstream != nullptr)
            {
                Node->InputRequested = TRUE;
                Pull(Node->Upstream, Node->UpstreamOutput);
            }
            return;
        }

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            if (Output.pSample != nullptr && Output.pSample != Allocated.Get())
                Output.pSample->Release();
            hr = RenegotiateOutput(Node);
            if (FAILED(hr))
            {
                FailNode(Node, hr);
                return;
            }
            Node->ProvidesSamples = FALSE;
            Info = {};
            if (SUCCEEDED(Node->Transform->GetOutputStreamInfo(0, &Info)))
            {
                Node->ProvidesSamples =
                    (Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            }
            continue;
        }

        if (FAILED(hr))
        {
            if (Output.pSample != nullptr && Output.pSample != Allocated.Get())
                Output.pSample->Release();
            FailNode(Node, hr);
            return;
        }

        {
            RxComPtr<IMFSample> Produced;

            if (Output.pSample == Allocated.Get())
                Produced = Allocated;
            else
                Produced.Attach(Output.pSample);
            if (Produced.Get() == nullptr)
                continue;
            if (Quality.Get() != nullptr)
                Quality->NotifyProcessOutput(Node->Node.Get(), 0, Produced.Get());
            Node->Demand--;
            Push(Node, 0, Produced.Get());
        }
    }
}

/* Changes a transform's output after it reported a format change, keeping the same subtype */
HRESULT
RxMediaSession::RenegotiateOutput(
    _In_ RxSessionNode* Node)
{
    RxComPtr<IMFMediaType> Previous;
    RxComPtr<IMFMediaType> Candidate;
    RxComPtr<IMFMediaType> Chosen;
    RxSessionNode* Next;
    GUID Wanted = GUID_NULL;
    GUID Subtype;
    DWORD Index;
    HRESULT hr;

    if (SUCCEEDED(Node->Transform->GetOutputCurrentType(0, Previous.Put())))
        Previous->GetGUID(MF_MT_SUBTYPE, &Wanted);

    for (Index = 0; SUCCEEDED(Node->Transform->GetOutputAvailableType(0, Index, Candidate.Put())); Index++)
    {
        if (Chosen.Get() == nullptr)
            Chosen = Candidate;
        if (SUCCEEDED(Candidate->GetGUID(MF_MT_SUBTYPE, &Subtype)) && IsEqualGUID(Subtype, Wanted))
        {
            Chosen = Candidate;
            break;
        }
    }
    if (Chosen.Get() == nullptr)
        return MF_E_INVALIDMEDIATYPE;
    hr = Node->Transform->SetOutputType(0, Chosen.Get(), 0);
    if (FAILED(hr))
        return hr;

    /* Whoever consumes the output follows the new format */
    Next = Node->Downstream.empty() ? nullptr : Node->Downstream[0].first;
    while (Next != nullptr && Next->Type == MF_TOPOLOGY_TEE_NODE)
        Next = Next->Downstream.empty() ? nullptr : Next->Downstream[0].first;
    if (Next == nullptr)
        return S_OK;

    if (Next->Type == MF_TOPOLOGY_OUTPUT_NODE)
    {
        RxComPtr<IMFMediaTypeHandler> Handler;
        RxComPtr<IMFMediaType> Current;

        hr = Next->StreamSink->GetMediaTypeHandler(Handler.Put());
        if (FAILED(hr))
            return hr;
        if (FAILED(Handler->GetCurrentMediaType(Current.Put())) || !RxMfTypeHasItems(Chosen.Get(), Current.Get()))
        {
            hr = Handler->SetCurrentMediaType(Chosen.Get());
            if (FAILED(hr))
                return hr;
        }
        Notify(MESessionStreamSinkFormatChanged, S_OK);
        return S_OK;
    }

    if (Next->Type == MF_TOPOLOGY_TRANSFORM_NODE)
    {
        RxSessionNode* Sink = Next->Downstream.empty() ? nullptr : Next->Downstream[0].first;
        RxComPtr<IMFMediaTypeHandler> Handler;
        RxComPtr<IMFMediaType> SinkType;
        RxComPtr<IMFMediaType> Offer;
        GUID Major = GUID_NULL;
        GUID OfferSubtype;
        UINT64 Size = 0;
        UINT64 OfferSize;

        /* The old output no longer fits the new input, so it goes first */
        Next->Transform->SetOutputType(0, nullptr, 0);
        hr = Next->Transform->SetInputType(0, Chosen.Get(), 0);
        if (FAILED(hr))
            return hr;
        if (Sink == nullptr || Sink->Type != MF_TOPOLOGY_OUTPUT_NODE)
            return RenegotiateOutput(Next);

        /* The converter keeps producing what the sink holds, at the sink's picture size */
        hr = Sink->StreamSink->GetMediaTypeHandler(Handler.Put());
        if (SUCCEEDED(hr))
            hr = Handler->GetCurrentMediaType(SinkType.Put());
        if (FAILED(hr))
            return hr;
        SinkType->GetGUID(MF_MT_MAJOR_TYPE, &Major);
        SinkType->GetGUID(MF_MT_SUBTYPE, &Wanted);
        if (IsEqualGUID(Major, MFMediaType_Video))
        {
            hr = SinkType->GetUINT64(MF_MT_FRAME_SIZE, &Size);
            if (FAILED(hr))
                return hr;
        }

        hr = MF_E_INVALIDMEDIATYPE;
        for (Index = 0; FAILED(hr) && SUCCEEDED(Next->Transform->GetOutputAvailableType(0, Index, Offer.Put()));
             Index++)
        {
            OfferSize = 0;
            Offer->GetUINT64(MF_MT_FRAME_SIZE, &OfferSize);
            if (SUCCEEDED(Offer->GetGUID(MF_MT_SUBTYPE, &OfferSubtype)) && IsEqualGUID(OfferSubtype, Wanted) &&
                OfferSize == Size)
            {
                hr = Next->Transform->SetOutputType(0, Offer.Get(), 0);
            }
        }
        if (FAILED(hr))
            hr = Next->Transform->SetOutputType(0, SinkType.Get(), 0);
        if (FAILED(hr))
            return hr;
        Notify(MESessionStreamSinkFormatChanged, S_OK);
        return S_OK;
    }

    return S_OK;
}

/* Sets a type on a stream sink that invalidated its format, changing the upstream output when it must */
HRESULT
RxMediaSession::RestoreSinkFormat(
    _In_ RxSessionNode* Node)
{
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Current;
    RxComPtr<IMFMediaType> Offer;
    RxSessionNode* Upstream = Node->Upstream;
    DWORD Output = Node->UpstreamOutput;
    DWORD Index;
    HRESULT hr;

    if (Upstream == nullptr || Node->StreamSink.Get() == nullptr)
        return E_UNEXPECTED;
    hr = Node->StreamSink->GetMediaTypeHandler(Handler.Put());
    if (FAILED(hr))
        return hr;

    hr = MFGetTopoNodeCurrentType(Upstream->Node.Get(), Output, TRUE, Current.Put());
    if (SUCCEEDED(hr) && Handler->IsMediaTypeSupported(Current.Get(), nullptr) == S_OK)
    {
        hr = Handler->SetCurrentMediaType(Current.Get());
    }
    else if (Upstream->Type == MF_TOPOLOGY_TRANSFORM_NODE)
    {
        hr = MF_E_INVALIDMEDIATYPE;
        for (Index = 0; FAILED(hr) && SUCCEEDED(Upstream->Transform->GetOutputAvailableType(0, Index, Offer.Put()));
             Index++)
        {
            if (Handler->IsMediaTypeSupported(Offer.Get(), nullptr) == S_OK &&
                SUCCEEDED(Upstream->Transform->SetOutputType(0, Offer.Get(), 0)))
            {
                hr = Handler->SetCurrentMediaType(Offer.Get());
            }
        }
    }
    else
    {
        hr = MF_E_INVALIDMEDIATYPE;
    }
    if (FAILED(hr))
        return hr;

    Notify(MESessionStreamSinkFormatChanged, S_OK);
    return S_OK;
}

/* Drops samples that end before the start position and trims uncompressed audio that straddles it */
BOOLEAN
RxMediaSession::TrimAtMarkIn(
    _In_ RxSessionNode* Node,
    _In_ IMFSample* Sample,
    _Outptr_result_maybenull_ IMFSample** Trimmed)
{
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFMediaBuffer> Copy;
    RxComPtr<IMFSample> Result;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    UINT32 SampleRate = 0;
    UINT32 Block = 0;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    BYTE* Bytes = nullptr;
    BYTE* Target = nullptr;
    DWORD Length = 0;
    DWORD Skip;
    HRESULT hr;

    *Trimmed = nullptr;
    if (!Node->MarkIn || FAILED(Sample->GetSampleTime(&Time)))
        return TRUE;
    Sample->GetSampleDuration(&Duration);
    if (Time >= StartPosition)
        return TRUE;

    /* Compressed samples pass untouched, a decoder needs them from the key frame on */
    if (FAILED(MFGetTopoNodeCurrentType(Node->Node.Get(), 0, TRUE, Type.Put())))
        return TRUE;
    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (IsEqualGUID(Major, MFMediaType_Video))
    {
        UINT32 Independent = 0;

        Type->GetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, &Independent);
        return Independent == 0 || Time + Duration > StartPosition;
    }
    if (!IsEqualGUID(Major, MFMediaType_Audio) ||
        (!IsEqualGUID(Subtype, MFAudioFormat_PCM) && !IsEqualGUID(Subtype, MFAudioFormat_Float)))
    {
        return TRUE;
    }
    if (Time + Duration <= StartPosition)
        return FALSE;
    if (FAILED(Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &SampleRate)) ||
        FAILED(Type->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &Block)) || SampleRate == 0 || Block == 0)
    {
        return TRUE;
    }

    Skip = (DWORD)(((StartPosition - Time) * SampleRate) / 10000000) * Block;
    hr = Sample->ConvertToContiguousBuffer(Buffer.Put());
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Bytes, nullptr, &Length);
    if (FAILED(hr))
        return TRUE;
    if (Skip >= Length)
    {
        Buffer->Unlock();
        return FALSE;
    }

    hr = MFCreateMemoryBuffer(Length - Skip, Copy.Put());
    if (SUCCEEDED(hr))
        hr = Copy->Lock(&Target, nullptr, nullptr);
    if (SUCCEEDED(hr))
    {
        memcpy(Target, Bytes + Skip, Length - Skip);
        Copy->Unlock();
        Copy->SetCurrentLength(Length - Skip);
    }
    Buffer->Unlock();
    if (SUCCEEDED(hr))
        hr = MFCreateSample(Result.Put());
    if (SUCCEEDED(hr))
        hr = Sample->CopyAllItems(Result.Get());
    if (SUCCEEDED(hr))
        hr = Result->AddBuffer(Copy.Get());
    if (FAILED(hr))
        return TRUE;
    Result->SetSampleTime(StartPosition);
    Result->SetSampleDuration(Time + Duration - StartPosition);
    *Trimmed = Result.Copy();
    return TRUE;
}

/* Hands a sample from an output of From to the node linked there */
VOID
RxMediaSession::Push(
    _In_ RxSessionNode* From,
    _In_ DWORD Output,
    _In_ IMFSample* Sample)
{
    RxComPtr<IMFSample> Trimmed;
    RxSessionNode* To;

    if (Output >= From->Downstream.size() || From->Downstream[Output].first == nullptr)
        return;
    To = From->Downstream[Output].first;

    if (From->MarkIn)
    {
        if (!TrimAtMarkIn(From, Sample, Trimmed.Put()))
        {
            /* The sample is dropped, so the request it answered is still open */
            if (From->Type == MF_TOPOLOGY_SOURCESTREAM_NODE)
                Pull(From, Output);
            else
                From->Demand++;
            return;
        }
        if (Trimmed.Get() != nullptr)
            Sample = Trimmed.Get();
    }

    Deliver(To, Sample);
}

VOID
RxMediaSession::Deliver(
    _In_ RxSessionNode* Node,
    _In_ IMFSample* Sample)
{
    HRESULT hr;
    SIZE_T Index;

    switch (Node->Type)
    {
        case MF_TOPOLOGY_OUTPUT_NODE:
            hr = Node->StreamSink->ProcessSample(Sample);
            if (FAILED(hr) && hr != MF_E_INVALIDREQUEST)
                FailNode(Node, hr);
            break;

        case MF_TOPOLOGY_TRANSFORM_NODE:
            Node->InputRequested = FALSE;
            if (Quality.Get() != nullptr)
                Quality->NotifyProcessInput(Node->Node.Get(), 0, Sample);
            hr = Node->Transform->ProcessInput(0, Sample, 0);
            if (hr == MF_E_NOTACCEPTING)
            {
                Node->HeldInput.emplace_back(Sample);
                hr = S_OK;
            }
            if (FAILED(hr))
            {
                FailNode(Node, hr);
                return;
            }
            Pump(Node);
            break;

        case MF_TOPOLOGY_TEE_NODE:
            Node->InputRequested = FALSE;
            for (Index = 0; Index < Node->Downstream.size(); Index++)
            {
                if (Node->Downstream[Index].first == nullptr)
                    continue;
                if (Node->TeeDemand[Index] != 0)
                {
                    Node->TeeDemand[Index]--;
                    Deliver(Node->Downstream[Index].first, Sample);
                }
                else
                {
                    Node->TeeQueues[Index].emplace_back(Sample);
                }
            }
            for (Index = 0; Index < Node->TeeDemand.size(); Index++)
            {
                if (Node->TeeDemand[Index] != 0 && !Node->InputRequested && Node->Upstream != nullptr)
                {
                    Node->InputRequested = TRUE;
                    Pull(Node->Upstream, Node->UpstreamOutput);
                    break;
                }
            }
            break;

        default:
            break;
    }
}

/* The source stream of Node has no more samples */
VOID
RxMediaSession::EndStream(
    _In_ RxSessionNode* Node)
{
    if (Node->Ended)
        return;
    Node->Ended = TRUE;
    PropagateEnd(Node);
}

/* Passes the end of a stream from From to everything it feeds */
VOID
RxMediaSession::PropagateEnd(
    _In_ RxSessionNode* From)
{
    PROPVARIANT Context;
    SIZE_T Index;

    for (Index = 0; Index < From->Downstream.size(); Index++)
    {
        RxSessionNode* To = From->Downstream[Index].first;

        if (To == nullptr)
            continue;
        if (From->Type == MF_TOPOLOGY_TEE_NODE && !From->TeeQueues[Index].empty())
            continue;

        switch (To->Type)
        {
            case MF_TOPOLOGY_OUTPUT_NODE:
                if (To->Ended)
                    break;
                To->Ended = TRUE;
                PropVariantInit(&Context);
                To->StreamSink->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, &Context);
                break;

            case MF_TOPOLOGY_TRANSFORM_NODE:
                if (To->Draining || To->Ended)
                    break;
                To->Draining = TRUE;
                while (!To->HeldInput.empty())
                {
                    To->Transform->ProcessInput(0, To->HeldInput.front().Get(), 0);
                    To->HeldInput.pop_front();
                }
                To->Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
                To->Transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
                if (To->Demand != 0)
                    Pump(To);
                break;

            case MF_TOPOLOGY_TEE_NODE:
                if (To->Ended)
                    break;
                To->Ended = TRUE;
                PropagateEnd(To);
                break;

            default:
                break;
        }
    }
}

/* The presentation ends once the source is done and every sink played out its last sample */
VOID
RxMediaSession::CheckEndOfPresentation(VOID)
{
    if (!SourceEnded || PresentationEnded || PlayState != RxPlayState::Started)
        return;
    for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
    {
        if (Entry->Type == MF_TOPOLOGY_OUTPUT_NODE && Entry->Upstream != nullptr && !Entry->SinkEnded)
        {
            RxSessionNode* Root = Entry->Upstream;

            while (Root->Upstream != nullptr)
                Root = Root->Upstream;
            if (Root->Selected)
                return;
        }
    }

    PresentationEnded = TRUE;
    Notify(MEEndOfPresentation, S_OK);
    if (Scrubbing)
    {
        Scrubbing = FALSE;
        Notify(MESessionScrubSampleComplete, S_OK);
    }
    NotifyTopologyStatus(MF_TOPOSTATUS_ENDED);
    UpdateCaps(Caps & ~MFSESSIONCAP_PAUSE);
    Clock->Stop();
    PlayState = RxPlayState::Stopped;
    Notify(MESessionEnded, S_OK);
}

STDMETHODIMP
RxMediaSession::Shutdown(VOID)
{
    RxComPtr<IMFMediaEventQueue> Queue;
    RxComPtr<IMFShutdown> ClockShutdown;

    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        IsShutdown = TRUE;
        Queue = Events;
        Commands.clear();
    }

    /* Whatever Close did not release goes now */
    {
        RxMfLock Work(&WorkLock);

        if (Source.Get() != nullptr && PlayState != RxPlayState::Stopped)
            Source->Stop();
        TearDownPresentation();
    }
    if (Quality.Get() != nullptr)
        Quality->Shutdown();
    if (SUCCEEDED(Clock->QueryInterface(IID_PPV_ARGS(ClockShutdown.Put()))))
        ClockShutdown->Shutdown();
    if (Queue.Get() != nullptr)
        Queue->Shutdown();
    MFUnlockWorkQueue(WorkQueue);
    return S_OK;
}

/* Services come from the session itself first, then from the sinks, the transforms and the source */
STDMETHODIMP
RxMediaSession::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    std::vector<RxComPtr<IUnknown>> Providers;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
    }

    if (IsEqualGUID(Service, MF_RATE_CONTROL_SERVICE))
    {
        if (Riid == __uuidof(IMFRateControl))
        {
            *Object = static_cast<IMFRateControl*>(this);
            AddRef();
            return S_OK;
        }
        if (Riid == __uuidof(IMFRateSupport))
        {
            *Object = static_cast<IMFRateSupport*>(this);
            AddRef();
            return S_OK;
        }
    }
    if (IsEqualGUID(Service, MF_LOCAL_MFT_REGISTRATION_SERVICE) || IsEqualGUID(Service, MFNETSOURCE_STATISTICS_SERVICE))
        return MF_E_UNSUPPORTED_SERVICE;

    {
        RxMfLock Work(&WorkLock);

        for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
            Providers.emplace_back(Sink.Get());
        for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
        {
            if (Entry->Transform.Get() != nullptr)
                Providers.emplace_back(Entry->Transform.Get());
        }
        if (Source.Get() != nullptr)
            Providers.emplace_back(Source.Get());
    }

    for (const RxComPtr<IUnknown>& Provider : Providers)
    {
        if (SUCCEEDED(MFGetService(Provider.Get(), Service, Riid, Object)))
            return S_OK;
    }
    return MF_E_UNSUPPORTED_SERVICE;
}

/* The fastest the presentation can go is the slowest of what every part allows */
HRESULT
RxMediaSession::BoundRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _In_ BOOLEAN Fastest,
    _Out_ float* Result)
{
    std::vector<RxComPtr<IUnknown>> Parts;
    float Bound = Fastest ? FLT_MAX : 0.0f;
    float Value;
    BOOLEAN Found = FALSE;

    if (Result == nullptr)
        return E_POINTER;
    *Result = 0.0f;

    {
        RxMfLock Work(&WorkLock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Source.Get() != nullptr)
            Parts.emplace_back(Source.Get());
        for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
        {
            if (Entry->Transform.Get() != nullptr)
                Parts.emplace_back(Entry->Transform.Get());
        }
        for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
            Parts.emplace_back(Sink.Get());
    }

    for (const RxComPtr<IUnknown>& Part : Parts)
    {
        RxComPtr<IMFRateSupport> Support;
        HRESULT hr;

        if (FAILED(MFGetService(Part.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(Support.Put()))) &&
            FAILED(Part->QueryInterface(IID_PPV_ARGS(Support.Put()))))
        {
            continue;
        }
        Value = 0.0f;
        if (Fastest)
            hr = Support->GetFastestRate(Direction, Thin, &Value);
        else
            hr = Support->GetSlowestRate(Direction, Thin, &Value);
        if (FAILED(hr))
            return hr;
        Value = fabsf(Value);
        Found = TRUE;
        if (Fastest ? Value < Bound : Value > Bound)
            Bound = Value;
    }

    if (!Found)
        Bound = Fastest ? 1.0f : 0.0f;
    *Result = Direction == MFRATE_REVERSE ? -Bound : Bound;
    return S_OK;
}

/* Every part of the presentation has to take the rate; the first one that does not decides the answer */
STDMETHODIMP
RxMediaSession::IsRateSupported(
    _In_ BOOL Thin,
    _In_ float Wanted,
    _Inout_opt_ float* Nearest)
{
    std::vector<RxComPtr<IUnknown>> Parts;
    HRESULT hr;

    {
        RxMfLock Work(&WorkLock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Source.Get() != nullptr)
            Parts.emplace_back(Source.Get());
        for (const std::unique_ptr<RxSessionNode>& Entry : Nodes)
        {
            if (Entry->Transform.Get() != nullptr)
                Parts.emplace_back(Entry->Transform.Get());
        }
        for (const RxComPtr<IMFMediaSink>& Sink : Sinks)
            Parts.emplace_back(Sink.Get());
    }

    /* Going backwards needs every part to have a reverse rate at all */
    if (Wanted < 0.0f)
    {
        float Reverse = 0.0f;

        if (Nearest != nullptr)
            *Nearest = Wanted;
        hr = BoundRate(MFRATE_REVERSE, Thin, TRUE, &Reverse);
        if (FAILED(hr))
            return hr;
        if (Reverse == 0.0f)
            return MF_E_REVERSE_UNSUPPORTED;

        /* A transform that says nothing about rates is taken to play forward only */
        for (const RxComPtr<IUnknown>& Part : Parts)
        {
            RxComPtr<IMFTransform> Transform;
            RxComPtr<IMFRateSupport> Support;

            if (SUCCEEDED(Part->QueryInterface(IID_PPV_ARGS(Transform.Put()))) &&
                FAILED(MFGetService(Part.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(Support.Put()))) &&
                FAILED(Part->QueryInterface(IID_PPV_ARGS(Support.Put()))))
            {
                return MF_E_REVERSE_UNSUPPORTED;
            }
        }
    }

    for (const RxComPtr<IUnknown>& Part : Parts)
    {
        RxComPtr<IMFRateSupport> Support;
        float Closest = Wanted;

        if (FAILED(MFGetService(Part.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(Support.Put()))) &&
            FAILED(Part->QueryInterface(IID_PPV_ARGS(Support.Put()))))
        {
            continue;
        }
        hr = Support->IsRateSupported(Thin, Wanted, &Closest);
        if (FAILED(hr))
        {
            if (Nearest != nullptr)
                *Nearest = Wanted;
            return hr;
        }
    }

    /* Windows answers a supported rate of zero with one as the nearest rate */
    if (Nearest != nullptr)
        *Nearest = Wanted == 0.0f ? 1.0f : Wanted;
    return S_OK;
}

HRESULT
WINAPI
MFCreateMediaSession(
    _In_opt_ IMFAttributes* Configuration,
    _Outptr_ IMFMediaSession** Session)
{
    RxMediaSession* Created;
    HRESULT hr;

    if (Session == nullptr)
        return E_POINTER;
    *Session = nullptr;

    Created = new (std::nothrow) RxMediaSession();
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize(Configuration);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Session = Created;
    return S_OK;
}

/* Unprotected content plays through the normal session; the protected path is not provided */
HRESULT
WINAPI
MFCreatePMPMediaSession(
    _In_ DWORD CreationFlags,
    _In_opt_ IMFAttributes* Configuration,
    _Outptr_ IMFMediaSession** Session,
    _Outptr_opt_ IMFActivate** EnablerActivate)
{
    UNREFERENCED_PARAMETER(CreationFlags);

    if (EnablerActivate != nullptr)
        *EnablerActivate = nullptr;
    return MFCreateMediaSession(Configuration, Session);
}
