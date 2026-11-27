/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media session playback to a sample grabber
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <propvarutil.h>
#include <stdio.h>

#include <string>

static const GUID CheckClsidMpeg4 = { 0x271c3902, 0x6095, 0x4c45, { 0xa2, 0x2f, 0x20, 0x09, 0x18, 0x16, 0xee, 0x9e } };

/* Records what a sample grabber sink hands its callback */
class CheckGrabber final : public IMFSampleGrabberSinkCallback
{
public:
    explicit
    CheckGrabber(
        _In_z_ PCSTR Name) : Name(Name)
    {
        InitializeCriticalSection(&Lock);
    }

    ~CheckGrabber()
    {
        DeleteCriticalSection(&Lock);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFClockStateSink) ||
            Riid == __uuidof(IMFSampleGrabberSinkCallback))
        {
            *Object = static_cast<IMFSampleGrabberSinkCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&References);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&References);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG Offset) override
    {
        CHAR Text[64];

        sprintf_s(Text, "start %lld", Offset == PRESENTATION_CURRENT_POSITION ? -1 : Offset);
        Record(Text);
        return S_OK;
    }

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override
    {
        Record("stop");
        return S_OK;
    }

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override
    {
        Record("pause");
        return S_OK;
    }

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override
    {
        Record("restart");
        return S_OK;
    }

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float Rate) override
    {
        CHAR Text[32];

        sprintf_s(Text, "rate %g", Rate);
        Record(Text);
        return S_OK;
    }

    STDMETHODIMP
    OnSetPresentationClock(
        _In_ IMFPresentationClock* Clock) override
    {
        Record(Clock != nullptr ? "clock" : "clock null");
        return S_OK;
    }

    STDMETHODIMP
    OnProcessSample(
        _In_ REFGUID MajorType,
        _In_ DWORD Flags,
        _In_ LONGLONG Time,
        _In_ LONGLONG Duration,
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ DWORD Size) override
    {
        CHAR Text[96];

        EnterCriticalSection(&Lock);
        if (Samples < 2)
        {
            sprintf_s(Text, "sample %lld duration %lld size %lu flags %lu", Time, Duration, Size, Flags);
            Log += std::string(" | ") + Text;
        }
        if (Samples == 0)
            First = Time;
        Last = Time;
        Samples++;
        Bytes += Size;
        LeaveCriticalSection(&Lock);
        return S_OK;
    }

    STDMETHODIMP
    OnShutdown(VOID) override
    {
        Record("shutdown");
        return S_OK;
    }

    /* Prints and clears what came in since the last call; counts only when the run was not timed */
    VOID
    Flush(
        _In_ BOOLEAN Counts = TRUE)
    {
        EnterCriticalSection(&Lock);
        if (Samples != 0 && Counts)
        {
            CheckPrint("  %s:%s | samples %lu first %lld last %lld bytes %llu", Name, Log.c_str(), Samples, First, Last,
                       Bytes);
        }
        else
        {
            CheckPrint("  %s:%s", Name, Log.c_str());
        }
        Log.clear();
        Samples = 0;
        Bytes = 0;
        LeaveCriticalSection(&Lock);
    }

private:
    VOID
    Record(
        _In_z_ PCSTR What)
    {
        EnterCriticalSection(&Lock);
        Log += std::string(" ") + What;
        LeaveCriticalSection(&Lock);
    }

    LONG References = 1;
    PCSTR Name;
    CRITICAL_SECTION Lock;
    std::string Log;
    ULONG Samples = 0;
    LONGLONG First = 0;
    LONGLONG Last = 0;
    ULONGLONG Bytes = 0;
};

/* Signals an event when a timer callback runs */
class CheckTimerWait final : public IMFAsyncCallback
{
public:
    CheckTimerWait()
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~CheckTimerWait()
    {
        CloseHandle(Done);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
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
        return InterlockedIncrement(&References);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&References);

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
        SetEvent(Done);
        return S_OK;
    }

    HANDLE Done;

private:
    LONG References = 1;
};

static
std::string
CheckTopoStatusName(
    _In_ UINT32 Status)
{
    CHAR Text[32];

    switch (Status)
    {
        case MF_TOPOSTATUS_INVALID:
            return "INVALID";
        case MF_TOPOSTATUS_READY:
            return "READY";
        case MF_TOPOSTATUS_STARTED_SOURCE:
            return "STARTED_SOURCE";
        case MF_TOPOSTATUS_DYNAMIC_CHANGED:
            return "DYNAMIC_CHANGED";
        case MF_TOPOSTATUS_SINK_SWITCHED:
            return "SINK_SWITCHED";
        case MF_TOPOSTATUS_ENDED:
            return "ENDED";
        default:
            sprintf_s(Text, "%u", Status);
            return Text;
    }
}

/* Prints session events until one of type Until arrives; FALSE on a timeout */
static
BOOLEAN
CheckPumpUntil(
    _In_ IMFMediaSession* Session,
    _In_ MediaEventType Until,
    _In_ DWORD TimeoutMs,
    _In_ UINT32 UntilStatus = MAXDWORD)
{
    ComPtr<IMFMediaEvent> Event;
    MediaEventType Type;
    HRESULT Status;
    HRESULT hr;
    PROPVARIANT Value;
    UINT32 TopoStatus;
    std::string Text;
    CHAR Part[96];

    for (;;)
    {
        Event.Reset();
        hr = CheckWaitEvent(Session, TimeoutMs, Event);
        if (FAILED(hr))
        {
            CheckPrint("  event: %s", CheckHrName(hr).c_str());
            return FALSE;
        }

        Event->GetType(&Type);
        Event->GetStatus(&Status);
        PropVariantInit(&Value);
        Event->GetValue(&Value);
        Text = "  event " + CheckEventName(Type) + " " + CheckHrName(Status);
        if (Value.vt != VT_EMPTY)
        {
            if (Value.vt == VT_I8 || Value.vt == VT_UI8)
                sprintf_s(Part, " value %lld", Value.hVal.QuadPart);
            else if (Value.vt == VT_UNKNOWN)
                sprintf_s(Part, " value IUnknown");
            else if (Value.vt == VT_UI4)
                sprintf_s(Part, " value %lu", Value.ulVal);
            else if (Value.vt == VT_R4)
                sprintf_s(Part, " value %g", Value.fltVal);
            else
                sprintf_s(Part, " value vt%u", Value.vt);
            Text += Part;
        }
        PropVariantClear(&Value);

        TopoStatus = MAXDWORD;
        if (Type == MESessionTopologyStatus && SUCCEEDED(Event->GetUINT32(MF_EVENT_TOPOLOGY_STATUS, &TopoStatus)))
            Text += " " + CheckTopoStatusName(TopoStatus);
        if (Type == MESessionCapabilitiesChanged)
        {
            UINT32 Caps = 0;
            UINT32 Delta = 0;

            Event->GetUINT32(MF_EVENT_SESSIONCAPS, &Caps);
            Event->GetUINT32(MF_EVENT_SESSIONCAPS_DELTA, &Delta);
            sprintf_s(Part, " caps 0x%X delta 0x%X", Caps, Delta);
            Text += Part;
        }
        if (Type == MESessionNotifyPresentationTime)
        {
            UINT64 Start = 0;

            Event->GetUINT64(MF_EVENT_START_PRESENTATION_TIME, &Start);
            sprintf_s(Part, " start %llu", Start);
            Text += Part;
        }
        CheckPrint("%s", Text.c_str());

        if (Type == Until && (UntilStatus == MAXDWORD || TopoStatus == UntilStatus))
            return TRUE;
    }
}

/* Prints every session event that arrives within TimeoutMs */
static
VOID
CheckPumpFor(
    _In_ IMFMediaSession* Session,
    _In_ DWORD TimeoutMs)
{
    CheckPumpUntil(Session, MEUnknown, TimeoutMs, MAXDWORD - 1);
}

struct CheckSessionPlan
{
    PCSTR Name;
    const GUID* Video;
    const GUID* Audio;
    BOOLEAN IgnoreClock;
    BOOLEAN RateCheck;
};

static
HRESULT
CheckBuildTopology(
    _Inout_ CheckContext& Context,
    _In_ const CheckSessionPlan& Plan,
    _In_ IMFMediaSource* Source,
    _In_ CheckGrabber* VideoGrabber,
    _In_ CheckGrabber* AudioGrabber,
    _Out_ ComPtr<IMFTopology>& Topology)
{
    ComPtr<IMFPresentationDescriptor> Presentation;
    DWORD Streams = 0;
    DWORD Index;
    HRESULT hr;

    hr = Source->CreatePresentationDescriptor(&Presentation);
    if (FAILED(hr))
        return hr;
    Presentation->GetStreamDescriptorCount(&Streams);
    MFCreateTopology(&Topology);

    for (Index = 0; Index < Streams; Index++)
    {
        ComPtr<IMFStreamDescriptor> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFTopologyNode> SourceNode;
        ComPtr<IMFTopologyNode> OutputNode;
        ComPtr<IMFMediaType> Type;
        ComPtr<IMFActivate> Activate;
        const GUID* Subtype;
        BOOL Selected;
        GUID Major;

        Presentation->GetStreamDescriptorByIndex(Index, &Selected, &Stream);
        Stream->GetMediaTypeHandler(&Handler);
        Handler->GetMajorType(&Major);
        Subtype = IsEqualGUID(Major, MFMediaType_Video) ? Plan.Video : Plan.Audio;
        if (Subtype == nullptr)
        {
            Presentation->DeselectStream(Index);
            continue;
        }

        MFCreateMediaType(&Type);
        Type->SetGUID(MF_MT_MAJOR_TYPE, Major);
        Type->SetGUID(MF_MT_SUBTYPE, *Subtype);
        hr = MFCreateSampleGrabberSinkActivate(Type.Get(),
                                               IsEqualGUID(Major, MFMediaType_Video) ? VideoGrabber : AudioGrabber,
                                               &Activate);
        if (FAILED(hr))
            return hr;
        if (Plan.IgnoreClock)
            Activate->SetUINT32(MF_SAMPLEGRABBERSINK_IGNORE_CLOCK, TRUE);

        MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &SourceNode);
        SourceNode->SetUnknown(MF_TOPONODE_SOURCE, Source);
        SourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, Presentation.Get());
        SourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, Stream.Get());
        MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &OutputNode);
        OutputNode->SetObject(Activate.Get());
        Topology->AddNode(SourceNode.Get());
        Topology->AddNode(OutputNode.Get());
        SourceNode->ConnectOutput(0, OutputNode.Get(), 0);
    }

    return S_OK;
}

static
VOID
CheckPlay(
    _Inout_ CheckContext& Context,
    _In_ const CheckSessionPlan& Plan)
{
    ComPtr<IMFPresentationClock> PresentationClock;
    ComPtr<IMFMediaSession> Session;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFTopology> Full;
    ComPtr<IMFClock> Clock;
    ComPtr<IMFRateControl> RateControl;
    ComPtr<IMFRateSupport> RateSupport;
    CheckGrabber* VideoGrabber;
    CheckGrabber* AudioGrabber;
    PROPVARIANT Position;
    DWORD Caps = 0;
    HRESULT hr;
    float Rate;
    BOOL Thin;

    CheckPrint("[session] %s", Plan.Name);
    hr = CheckCreateSource(Context, CheckClsidMpeg4, Context.Clips.AvcAac, FALSE, Source);
    if (FAILED(hr))
    {
        CheckPrint("  source: %s", CheckHrName(hr).c_str());
        return;
    }

    VideoGrabber = new CheckGrabber("video");
    AudioGrabber = new CheckGrabber("audio");
    hr = CheckBuildTopology(Context, Plan, Source.Get(), VideoGrabber, AudioGrabber, Topology);
    CheckPrint("  topology: %s", CheckHrName(hr).c_str());

    hr = MFCreateMediaSession(nullptr, &Session);
    CheckPrint("  create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        goto Exit;

    hr = Session->GetSessionCapabilities(&Caps);
    CheckPrint("  caps before topology: %s 0x%lX", CheckHrName(hr).c_str(), Caps);
    hr = Session->GetClock(&Clock);
    CheckPrint("  clock: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        MFCLOCK_STATE State = (MFCLOCK_STATE)99;
        LONGLONG Time = -1;
        MFTIME System = 0;

        Clock->GetState(0, &State);
        hr = Clock->GetCorrelatedTime(0, &Time, &System);
        CheckPrint("  clock state %d correlated %s", State, CheckHrName(hr).c_str());
        CheckPrint("  clock is presentation clock: %d", SUCCEEDED(Clock.As(&PresentationClock)));
    }

    PropVariantInit(&Position);
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start without topology: %s", CheckHrName(hr).c_str());
    CheckPumpUntil(Session.Get(), MESessionStarted, 2000);

    hr = Session->SetTopology(0, Topology.Get());
    CheckPrint("  set topology: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionTopologyStatus, 5000, MF_TOPOSTATUS_READY))
        goto Exit;

    hr = Session->GetSessionCapabilities(&Caps);
    CheckPrint("  caps: %s 0x%lX", CheckHrName(hr).c_str(), Caps);
    hr = Session->GetFullTopology(MFSESSION_GETFULLTOPOLOGY_CURRENT, 0, &Full);
    CheckPrint("  full topology: %s", CheckHrName(hr).c_str());
    if (Full)
    {
        TOPOID Id = 0;
        TOPOID FullId = 0;
        WORD Nodes = 0;

        Topology->GetTopologyID(&Id);
        Full->GetTopologyID(&FullId);
        Full->GetNodeCount(&Nodes);
        CheckPrint("  full topology nodes %u same id %d", Nodes, Id == FullId);
    }

    hr = MFGetService(Session.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateControl));
    CheckPrint("  rate control: %s", CheckHrName(hr).c_str());
    if (RateControl)
    {
        Rate = 0;
        Thin = TRUE;
        hr = RateControl->GetRate(&Thin, &Rate);
        CheckPrint("  rate: %s %g thin %d", CheckHrName(hr).c_str(), Rate, Thin);
    }
    hr = MFGetService(Session.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateSupport));
    CheckPrint("  rate support: %s", CheckHrName(hr).c_str());
    if (RateSupport)
    {
        Rate = 0;
        hr = RateSupport->GetFastestRate(MFRATE_FORWARD, FALSE, &Rate);
        CheckPrint("  fastest: %s %g", CheckHrName(hr).c_str(), Rate);
        Rate = 0;
        hr = RateSupport->GetSlowestRate(MFRATE_FORWARD, FALSE, &Rate);
        CheckPrint("  slowest: %s %g", CheckHrName(hr).c_str(), Rate);
        {
            static const float Probes[] = { 0.0f, 0.1f, 0.5f, 2.0f, 5.0f, -1.0f };
            ULONG Probe;

            for (Probe = 0; Probe < _countof(Probes); Probe++)
            {
                Rate = 99;
                hr = RateSupport->IsRateSupported(FALSE, Probes[Probe], &Rate);
                CheckPrint("  rate %g supported: %s nearest %g", Probes[Probe], CheckHrName(hr).c_str(), Rate);
            }
            Rate = 99;
            hr = RateSupport->IsRateSupported(TRUE, 2.0f, &Rate);
            CheckPrint("  rate 2 thinned supported: %s nearest %g", CheckHrName(hr).c_str(), Rate);
        }
    }

    VideoGrabber->Flush();
    AudioGrabber->Flush();

    if (Plan.RateCheck && RateControl)
    {
        hr = RateControl->SetRate(FALSE, 2.0f);
        CheckPrint("  set rate 2: %s", CheckHrName(hr).c_str());
        CheckPumpUntil(Session.Get(), MESessionRateChanged, 5000);
        Rate = 0;
        hr = RateControl->GetRate(&Thin, &Rate);
        CheckPrint("  rate after: %s %g", CheckHrName(hr).c_str(), Rate);
        hr = RateControl->SetRate(TRUE, 1.0f);
        CheckPrint("  set thinned: %s", CheckHrName(hr).c_str());
        CheckPumpUntil(Session.Get(), MESessionRateChanged, 5000);
        hr = RateControl->SetRate(FALSE, 1.0f);
        CheckPrint("  set rate 1: %s", CheckHrName(hr).c_str());
        CheckPumpUntil(Session.Get(), MESessionRateChanged, 5000);
    }

    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionEnded, 10000))
        goto Exit;
    VideoGrabber->Flush();
    AudioGrabber->Flush();

    if (Plan.IgnoreClock)
    {
        /* Without a clock the run is too fast to pause in; play it once more from where it ended */
        PropVariantClear(&Position);
        hr = Session->Start(&GUID_NULL, &Position);
        CheckPrint("  start after end: %s", CheckHrName(hr).c_str());
        if (!CheckPumpUntil(Session.Get(), MESessionEnded, 10000))
            goto Exit;
        VideoGrabber->Flush();
        AudioGrabber->Flush();
        goto Exit;
    }

    /* Seek back to one second, run a little, pause and resume */
    Position.vt = VT_I8;
    Position.hVal.QuadPart = 10000000;
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start at 1 s: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionStarted, 5000))
        goto Exit;
    Sleep(200);
    hr = Session->Pause();
    CheckPrint("  pause: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionPaused, 5000))
        goto Exit;
    hr = Session->Pause();
    CheckPrint("  pause again: %s", CheckHrName(hr).c_str());
    CheckPumpUntil(Session.Get(), MESessionPaused, 2000);
    PropVariantClear(&Position);
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  resume: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionStarted, 5000))
        goto Exit;
    hr = Session->Stop();
    CheckPrint("  stop: %s", CheckHrName(hr).c_str());
    if (!CheckPumpUntil(Session.Get(), MESessionStopped, 5000))
        goto Exit;
    VideoGrabber->Flush(FALSE);
    AudioGrabber->Flush(FALSE);

    hr = Session->Stop();
    CheckPrint("  stop again: %s", CheckHrName(hr).c_str());
    CheckPumpUntil(Session.Get(), MESessionStopped, 2000);

Exit:
    if (Session)
    {
        hr = Session->Close();
        CheckPrint("  close: %s", CheckHrName(hr).c_str());
        CheckPumpUntil(Session.Get(), MESessionClosed, 5000);
        hr = Session->Shutdown();
        CheckPrint("  shutdown: %s", CheckHrName(hr).c_str());
        hr = Session->Start(&GUID_NULL, &Position);
        CheckPrint("  start after shutdown: %s", CheckHrName(hr).c_str());
        hr = Session->GetSessionCapabilities(&Caps);
        CheckPrint("  caps after shutdown: %s", CheckHrName(hr).c_str());
    }
    Source->Shutdown();
    VideoGrabber->Flush();
    AudioGrabber->Flush();
    VideoGrabber->Release();
    AudioGrabber->Release();
    PropVariantClear(&Position);
}

static
VOID
CheckClock(VOID)
{
    ComPtr<IMFPresentationClock> Clock;
    ComPtr<IMFPresentationTimeSource> TimeSource;
    ComPtr<IMFPresentationTimeSource> Got;
    ComPtr<IMFRateControl> RateControl;
    ComPtr<IMFTimer> Timer;
    ComPtr<IMFShutdown> Shutdown;
    ComPtr<IMFMediaType> GrabType;
    ComPtr<IMFActivate> GrabActivate;
    ComPtr<IMFMediaSink> GrabSink;
    CheckGrabber* GrabCallback = nullptr;
    CheckGrabber* Sink;
    MFCLOCK_STATE State;
    MFCLOCK_PROPERTIES Properties;
    MFTIME Time = 0;
    MFTIME System = 0;
    DWORD Flags = 0;
    HRESULT hr;
    float Rate;
    BOOL Thin;

    CheckPrint("[session] presentation clock");
    hr = MFCreatePresentationClock(nullptr);
    CheckPrint("  create null: %s", CheckHrName(hr).c_str());
    if (!CheckResult("  create", MFCreatePresentationClock(&Clock)))
        return;

    hr = Clock->GetTime(&Time);
    CheckPrint("  time without source: %s", CheckHrName(hr).c_str());
    hr = Clock->GetState(0, &State);
    CheckPrint("  state: %s %d", CheckHrName(hr).c_str(), State);
    hr = Clock->GetClockCharacteristics(&Flags);
    CheckPrint("  characteristics without source: %s", CheckHrName(hr).c_str());
    hr = Clock->GetTimeSource(&Got);
    CheckPrint("  time source none: %s", CheckHrName(hr).c_str());
    hr = Clock->Start(0);
    CheckPrint("  start without source: %s", CheckHrName(hr).c_str());
    hr = Clock->GetProperties(&Properties);
    CheckPrint("  properties without source: %s", CheckHrName(hr).c_str());

    MFCreateSystemTimeSource(&TimeSource);
    hr = Clock->SetTimeSource(TimeSource.Get());
    CheckPrint("  set source: %s", CheckHrName(hr).c_str());
    hr = Clock->GetClockCharacteristics(&Flags);
    CheckPrint("  characteristics: %s 0x%lX", CheckHrName(hr).c_str(), Flags);
    hr = Clock->GetContinuityKey(&Flags);
    CheckPrint("  continuity: %s %lu", CheckHrName(hr).c_str(), Flags);
    hr = Clock->GetProperties(&Properties);
    CheckPrint("  properties: %s frequency %llu tolerance %lu jitter %lu flags 0x%lX", CheckHrName(hr).c_str(),
               Properties.qwClockFrequency, Properties.dwClockTolerance, Properties.dwClockJitter,
               Properties.dwClockFlags);
    hr = Clock->GetTime(&Time);
    CheckPrint("  time stopped: %s %lld", CheckHrName(hr).c_str(), Time);
    hr = Clock->GetCorrelatedTime(0, &Time, &System);
    CheckPrint("  correlated stopped: %s %lld", CheckHrName(hr).c_str(), Time);

    Sink = new CheckGrabber("clock sink");
    hr = Clock->AddClockStateSink(Sink);
    CheckPrint("  add sink: %s", CheckHrName(hr).c_str());
    hr = Clock->AddClockStateSink(Sink);
    CheckPrint("  add sink again: %s", CheckHrName(hr).c_str());
    hr = Clock->AddClockStateSink(nullptr);
    CheckPrint("  add null: %s", CheckHrName(hr).c_str());

    Sleep(30);
    hr = MFCreateMediaType(&GrabType);
    GrabType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    GrabType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    GrabCallback = new CheckGrabber("grabber sink");
    hr = MFCreateSampleGrabberSinkActivate(GrabType.Get(), GrabCallback, &GrabActivate);
    if (SUCCEEDED(hr))
        hr = GrabActivate->ActivateObject(IID_PPV_ARGS(&GrabSink));
    if (SUCCEEDED(hr))
        hr = GrabSink->SetPresentationClock(Clock.Get());
    CheckPrint("  grabber on clock: %s", CheckHrName(hr).c_str());

    Sleep(30);
    hr = Clock->Pause();
    CheckPrint("  pause stopped: %s", CheckHrName(hr).c_str());
    Sleep(30);
    hr = Clock->Stop();
    CheckPrint("  stop stopped: %s", CheckHrName(hr).c_str());
    hr = Clock->Start(5000000);
    Clock->GetState(0, &State);
    CheckPrint("  start 0.5 s: %s state %d", CheckHrName(hr).c_str(), State);
    Sleep(100);
    Clock->GetTime(&Time);
    CheckPrint("  running time near 0.6 s: %d", Time >= 5500000 && Time < 9000000);
    Sleep(30);
    hr = Clock->Start(PRESENTATION_CURRENT_POSITION);
    CheckPrint("  start current running: %s", CheckHrName(hr).c_str());
    Sleep(30);
    hr = Clock->Pause();
    Clock->GetState(0, &State);
    CheckPrint("  pause: %s state %d", CheckHrName(hr).c_str(), State);
    hr = Clock->Pause();
    CheckPrint("  pause again: %s", CheckHrName(hr).c_str());
    Sleep(30);
    hr = Clock->Start(PRESENTATION_CURRENT_POSITION);
    CheckPrint("  restart: %s", CheckHrName(hr).c_str());

    hr = Clock.As(&RateControl);
    CheckPrint("  rate control: %s", CheckHrName(hr).c_str());
    if (RateControl)
    {
    Sleep(30);
        hr = RateControl->SetRate(FALSE, 2.0f);
        CheckPrint("  set rate 2: %s", CheckHrName(hr).c_str());
        hr = RateControl->SetRate(TRUE, 1.0f);
        CheckPrint("  set thinned: %s", CheckHrName(hr).c_str());
    Sleep(30);
        hr = RateControl->SetRate(FALSE, 0.0f);
        CheckPrint("  set rate 0 running: %s", CheckHrName(hr).c_str());
        Rate = 0;
        Thin = TRUE;
        hr = RateControl->GetRate(&Thin, &Rate);
        CheckPrint("  get rate: %s %g thin %d", CheckHrName(hr).c_str(), Rate, Thin);
        RateControl->SetRate(FALSE, 1.0f);
    }

    hr = Clock.As(&Timer);
    CheckPrint("  timer: %s", CheckHrName(hr).c_str());
    if (Timer)
    {
        CheckTimerWait* Wait = new CheckTimerWait;
        ComPtr<IUnknown> Key;

        hr = Timer->SetTimer(MFTIMER_RELATIVE, 500000, Wait, nullptr, &Key);
        CheckPrint("  set relative timer: %s key %d", CheckHrName(hr).c_str(), Key.Get() != nullptr);
        CheckPrint("  timer fired: %d", WaitForSingleObject(Wait->Done, 2000) == WAIT_OBJECT_0);
        Key.Reset();
        Clock->GetTime(&Time);
        hr = Timer->SetTimer(0, Time + 3000000, Wait, nullptr, &Key);
        CheckPrint("  set absolute timer: %s", CheckHrName(hr).c_str());
        hr = Timer->CancelTimer(Key.Get());
        CheckPrint("  cancel timer: %s", CheckHrName(hr).c_str());
        ResetEvent(Wait->Done);
        CheckPrint("  canceled timer fired: %d", WaitForSingleObject(Wait->Done, 500) == WAIT_OBJECT_0);
        Wait->Release();
    }
    Sleep(30);
    hr = Clock->Stop();
    Clock->GetState(0, &State);
    Clock->GetTime(&Time);
    CheckPrint("  stop: %s state %d time %lld", CheckHrName(hr).c_str(), State, Time);
    Sleep(30);
    hr = Clock->RemoveClockStateSink(Sink);
    CheckPrint("  remove sink: %s", CheckHrName(hr).c_str());
    hr = Clock->RemoveClockStateSink(Sink);
    CheckPrint("  remove sink again: %s", CheckHrName(hr).c_str());
    Sink->Flush();

    if (GrabSink)
    {
        GrabSink->Shutdown();
        GrabCallback->Flush();
    }
    if (GrabCallback != nullptr)
        GrabCallback->Release();

    hr = Clock.As(&Shutdown);
    CheckPrint("  shutdown interface: %s", CheckHrName(hr).c_str());
    if (Shutdown)
    {
        MFSHUTDOWN_STATUS Status = (MFSHUTDOWN_STATUS)9;

        hr = Shutdown->GetShutdownStatus(&Status);
        CheckPrint("  status before: %s", CheckHrName(hr).c_str());
        hr = Shutdown->Shutdown();
        CheckPrint("  shutdown: %s", CheckHrName(hr).c_str());
        hr = Shutdown->GetShutdownStatus(&Status);
        CheckPrint("  status after: %s %d", CheckHrName(hr).c_str(), Status);
        hr = Clock->Start(0);
        CheckPrint("  start after shutdown: %s", CheckHrName(hr).c_str());
        hr = Clock->GetTime(&Time);
        CheckPrint("  time after shutdown: %s", CheckHrName(hr).c_str());
    }
    Sink->Release();
}

/* Scrubbing: rate zero while paused, starts at new positions, then leaving rate zero */
static
VOID
CheckScrub(
    _Inout_ CheckContext& Context,
    _In_ BOOLEAN Hold)
{
    ComPtr<IMFActivate> Renderer;
    HWND Window = nullptr;
    static const CheckSessionPlan Plan = { "scrub", &MFVideoFormat_NV12, nullptr, FALSE, FALSE };
    ComPtr<IMFMediaSession> Session;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFRateControl> RateControl;
    ComPtr<IMFClock> Clock;
    CheckGrabber* VideoGrabber;
    CheckGrabber* AudioGrabber;
    PROPVARIANT Position;
    MFTIME Time = 0;
    MFTIME System = 0;
    HRESULT hr;
    float Rate;
    BOOL Thin;

    CheckPrint("[session] scrub %s", Hold ? "renderer" : "grabber");
    hr = CheckCreateSource(Context, CheckClsidMpeg4, Context.Clips.AvcAac, FALSE, Source);
    if (FAILED(hr))
    {
        CheckPrint("  source: %s", CheckHrName(hr).c_str());
        return;
    }
    VideoGrabber = new CheckGrabber("video");
    AudioGrabber = new CheckGrabber("audio");
    PropVariantInit(&Position);
    hr = CheckBuildTopology(Context, Plan, Source.Get(), VideoGrabber, AudioGrabber, Topology);
    if (SUCCEEDED(hr) && Hold)
    {
        ComPtr<IMFCollection> Outputs;
        ComPtr<IUnknown> Element;
        ComPtr<IMFTopologyNode> Node;

        /* The enhanced video renderer holds the scrubbed frame instead of consuming the stream */
        Window = CreateWindowExW(0, L"STATIC", L"scrub", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 320, 200, nullptr,
                                 nullptr, nullptr, nullptr);
        hr = MFCreateVideoRendererActivate(Window, &Renderer);
        if (SUCCEEDED(hr))
            hr = Topology->GetOutputNodeCollection(&Outputs);
        if (SUCCEEDED(hr))
            hr = Outputs->GetElement(0, &Element);
        if (SUCCEEDED(hr))
            hr = Element.As(&Node);
        if (SUCCEEDED(hr))
            hr = Node->SetObject(Renderer.Get());
    }
    if (SUCCEEDED(hr))
        hr = MFCreateMediaSession(nullptr, &Session);
    if (SUCCEEDED(hr))
        hr = Session->SetTopology(0, Topology.Get());
    if (SUCCEEDED(hr))
        hr = MFGetService(Session.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateControl));
    if (SUCCEEDED(hr))
        hr = Session->GetClock(&Clock);
    CheckPrint("  setup: %s", CheckHrName(hr).c_str());
    if (FAILED(hr) || !CheckPumpUntil(Session.Get(), MESessionTopologyStatus, 5000, MF_TOPOSTATUS_READY))
        goto Exit;

    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start: %s", CheckHrName(hr).c_str());
    CheckPumpUntil(Session.Get(), MESessionStarted, 5000);
    Sleep(300);
    hr = Session->Pause();
    CheckPrint("  pause: %s", CheckHrName(hr).c_str());
    CheckPumpUntil(Session.Get(), MESessionPaused, 5000);
    VideoGrabber->Flush(FALSE);

    hr = RateControl->SetRate(FALSE, 0.0f);
    CheckPrint("  set rate 0: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1000);
    Rate = -1;
    RateControl->GetRate(&Thin, &Rate);
    CheckPrint("  rate: %g", Rate);
    VideoGrabber->Flush();

    Position.vt = VT_I8;
    Position.hVal.QuadPart = 10000000;
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start at 1 s: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1500);
    Clock->GetCorrelatedTime(0, &Time, &System);
    CheckPrint("  clock time %lld", Time);
    VideoGrabber->Flush();

    hr = RateControl->SetRate(FALSE, 1.0f);
    CheckPrint("  set rate 1: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1500);
    Rate = -1;
    RateControl->GetRate(&Thin, &Rate);
    CheckPrint("  rate: %g", Rate);
    VideoGrabber->Flush();

    Position.hVal.QuadPart = 15000000;
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  start at 1.5 s: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1500);
    VideoGrabber->Flush();

    hr = Session->Pause();
    CheckPrint("  pause: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1500);
    Rate = -1;
    RateControl->GetRate(&Thin, &Rate);
    CheckPrint("  rate: %g", Rate);
    VideoGrabber->Flush();

    PropVariantClear(&Position);
    hr = Session->Start(&GUID_NULL, &Position);
    CheckPrint("  resume: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 2500);
    VideoGrabber->Flush(FALSE);

    hr = Session->Stop();
    CheckPrint("  stop: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1000);
    Rate = -1;
    RateControl->GetRate(&Thin, &Rate);
    CheckPrint("  rate: %g", Rate);
    hr = RateControl->SetRate(FALSE, 1.0f);
    CheckPrint("  set rate 1 stopped: %s", CheckHrName(hr).c_str());
    CheckPumpFor(Session.Get(), 1000);
    VideoGrabber->Flush(FALSE);

Exit:
    if (Session)
    {
        Session->Close();
        CheckPumpUntil(Session.Get(), MESessionClosed, 5000);
        Session->Shutdown();
    }
    Source->Shutdown();
    VideoGrabber->Flush(FALSE);
    VideoGrabber->Release();
    AudioGrabber->Release();
    if (Renderer)
        Renderer->ShutdownObject();
    if (Window != nullptr)
        DestroyWindow(Window);
    PropVariantClear(&Position);
}

static
VOID
CheckGrabberApi(VOID)
{
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Other;
    ComPtr<IMFMediaType> Got;
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFMediaSink> Again;
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFPresentationClock> Clock;
    ComPtr<IMFSample> Sample;
    ComPtr<IMFClockStateSink> StateSink;
    ComPtr<IMFRateSupport> RateSupport;
    CheckGrabber* Callback;
    DWORD Value = 0;
    UINT32 Count = 0;
    HRESULT hr;
    GUID Major = GUID_NULL;

    CheckPrint("[session] sample grabber");
    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    Callback = new CheckGrabber("grabber");

    hr = MFCreateSampleGrabberSinkActivate(nullptr, Callback, &Activate);
    CheckPrint("  create null type: %s", CheckHrName(hr).c_str());
    hr = MFCreateSampleGrabberSinkActivate(Type.Get(), nullptr, &Activate);
    CheckPrint("  create null callback: %s", CheckHrName(hr).c_str());
    hr = MFCreateSampleGrabberSinkActivate(Type.Get(), Callback, &Activate);
    CheckPrint("  create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        Callback->Release();
        return;
    }
    Activate->GetCount(&Count);
    CheckPrint("  activate attributes: %u", Count);
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
    CheckPrint("  activate: %s", CheckHrName(hr).c_str());
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    CheckPrint("  activate again: %s same %d", CheckHrName(hr).c_str(), Again.Get() == Sink.Get());
    Again.Reset();
    if (Sink == nullptr)
    {
        Callback->Release();
        return;
    }

    hr = Sink->GetCharacteristics(&Value);
    CheckPrint("  characteristics: %s 0x%lX", CheckHrName(hr).c_str(), Value);
    CheckPrint("  clock state sink: %d rate support: %d", SUCCEEDED(Sink.As(&StateSink)),
               SUCCEEDED(MFGetService(Sink.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateSupport))));
    if (RateSupport)
    {
        float Rate = 0;

        hr = RateSupport->GetFastestRate(MFRATE_FORWARD, FALSE, &Rate);
        CheckPrint("  sink fastest: %s %g", CheckHrName(hr).c_str(), Rate);
        Rate = 0;
        hr = RateSupport->GetFastestRate(MFRATE_FORWARD, TRUE, &Rate);
        CheckPrint("  sink fastest thinned: %s %g", CheckHrName(hr).c_str(), Rate);
        Rate = 0;
        hr = RateSupport->GetFastestRate(MFRATE_REVERSE, FALSE, &Rate);
        CheckPrint("  sink fastest reverse: %s %g", CheckHrName(hr).c_str(), Rate);
        Rate = 9;
        hr = RateSupport->GetSlowestRate(MFRATE_FORWARD, FALSE, &Rate);
        CheckPrint("  sink slowest: %s %g", CheckHrName(hr).c_str(), Rate);
        Rate = 9;
        hr = RateSupport->IsRateSupported(FALSE, 5.0f, &Rate);
        CheckPrint("  sink rate 5: %s %g", CheckHrName(hr).c_str(), Rate);
    }
    hr = Sink->GetStreamSinkCount(&Value);
    CheckPrint("  streams: %s %lu", CheckHrName(hr).c_str(), Value);
    hr = Sink->GetStreamSinkByIndex(1, &Stream);
    CheckPrint("  stream 1 by index: %s", CheckHrName(hr).c_str());
    hr = Sink->GetStreamSinkById(1, &Stream);
    CheckPrint("  stream 1 by id: %s", CheckHrName(hr).c_str());
    hr = Sink->AddStreamSink(1, nullptr, &Stream);
    CheckPrint("  add stream: %s", CheckHrName(hr).c_str());
    hr = Sink->RemoveStreamSink(0);
    CheckPrint("  remove stream: %s", CheckHrName(hr).c_str());
    hr = Sink->GetPresentationClock(&Clock);
    CheckPrint("  clock none: %s", CheckHrName(hr).c_str());

    hr = Sink->GetStreamSinkByIndex(0, &Stream);
    CheckPrint("  stream 0: %s", CheckHrName(hr).c_str());
    if (Stream)
    {
        ComPtr<IMFMediaSink> Owner;

        Value = 99;
        hr = Stream->GetIdentifier(&Value);
        CheckPrint("  stream id: %s %lu", CheckHrName(hr).c_str(), Value);
        hr = Stream->GetMediaSink(&Owner);
        CheckPrint("  stream owner: %s same %d", CheckHrName(hr).c_str(), Owner.Get() == Sink.Get());
        hr = Stream->GetMediaTypeHandler(&Handler);
        CheckPrint("  handler: %s", CheckHrName(hr).c_str());
        MFCreateSample(&Sample);
        hr = Stream->ProcessSample(Sample.Get());
        CheckPrint("  sample while stopped: %s", CheckHrName(hr).c_str());
        hr = Stream->Flush();
        CheckPrint("  flush: %s", CheckHrName(hr).c_str());
    }
    if (Handler)
    {
        hr = Handler->GetMajorType(&Major);
        CheckPrint("  major: %s %s", CheckHrName(hr).c_str(), CheckGuidName(Major).c_str());
        Value = 0;
        hr = Handler->GetMediaTypeCount(&Value);
        CheckPrint("  type count: %s %lu", CheckHrName(hr).c_str(), Value);
        hr = Handler->GetMediaTypeByIndex(0, &Got);
        CheckPrint("  type 0: %s", CheckHrName(hr).c_str());
        Got.Reset();
        hr = Handler->GetMediaTypeByIndex(1, &Got);
        CheckPrint("  type 1: %s", CheckHrName(hr).c_str());
        hr = Handler->GetCurrentMediaType(&Got);
        CheckPrint("  current same as given: %s %d", CheckHrName(hr).c_str(), Got.Get() == Type.Get());
        Got.Reset();
        MFCreateMediaType(&Other);
        Other->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Other->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        hr = Handler->IsMediaTypeSupported(Other.Get(), nullptr);
        CheckPrint("  nv12 supported: %s", CheckHrName(hr).c_str());
        hr = Handler->SetCurrentMediaType(Other.Get());
        CheckPrint("  set nv12: %s", CheckHrName(hr).c_str());
        Other->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        Other->SetUINT64(MF_MT_FRAME_SIZE, ((UINT64)320 << 32) | 240);
        hr = Handler->IsMediaTypeSupported(Other.Get(), nullptr);
        CheckPrint("  full rgb32 supported: %s", CheckHrName(hr).c_str());
        hr = Handler->SetCurrentMediaType(Other.Get());
        CheckPrint("  set full rgb32: %s", CheckHrName(hr).c_str());
        hr = Handler->GetCurrentMediaType(&Got);
        CheckPrint("  current is full: %s %d", CheckHrName(hr).c_str(), Got.Get() == Other.Get());
        Got.Reset();
    }

    hr = Sink->Shutdown();
    CheckPrint("  shutdown: %s", CheckHrName(hr).c_str());
    hr = Sink->Shutdown();
    CheckPrint("  shutdown again: %s", CheckHrName(hr).c_str());
    hr = Sink->GetCharacteristics(&Value);
    CheckPrint("  characteristics after shutdown: %s", CheckHrName(hr).c_str());
    if (Stream)
    {
        hr = Stream->GetIdentifier(&Value);
        CheckPrint("  stream id after shutdown: %s", CheckHrName(hr).c_str());
    }
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    CheckPrint("  activate after sink shutdown: %s same %d", CheckHrName(hr).c_str(), Again.Get() == Sink.Get());
    Again.Reset();
    hr = Activate->DetachObject();
    CheckPrint("  detach: %s", CheckHrName(hr).c_str());
    hr = Activate->ShutdownObject();
    CheckPrint("  shutdown object: %s", CheckHrName(hr).c_str());
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    CheckPrint("  activate after shutdown object: %s", CheckHrName(hr).c_str());
    Callback->Flush();
    Callback->Release();
}

VOID
CheckSession(
    _Inout_ CheckContext& Context)
{
    static const CheckSessionPlan Plans[] =
    {
        { "nv12 + pcm, no clock", &MFVideoFormat_NV12, &MFAudioFormat_PCM, TRUE, FALSE },
        { "nv12 + float, clock", &MFVideoFormat_NV12, &MFAudioFormat_Float, FALSE, FALSE },
        { "rgb32 + pcm, clock", &MFVideoFormat_RGB32, &MFAudioFormat_PCM, FALSE, FALSE },
        { "audio only pcm, clock", nullptr, &MFAudioFormat_PCM, FALSE, TRUE },
    };
    ULONG Index;

    CheckClock();
    CheckGrabberApi();

    {
        ComPtr<IMFMediaSession> Protected;
        ComPtr<IMFActivate> Enabler;
        HRESULT hr;

        CheckPrint("[session] protected session");
        hr = MFCreatePMPMediaSession(0, nullptr, &Protected, &Enabler);
        CheckPrint("  create: %s session %d enabler %d", CheckHrName(hr).c_str(), Protected != nullptr,
                   Enabler != nullptr);
        if (Protected)
            Protected->Shutdown();
    }
    for (Index = 0; Index < _countof(Plans); Index++)
        CheckPlay(Context, Plans[Index]);
    CheckScrub(Context, FALSE);
    CheckScrub(Context, TRUE);
}
