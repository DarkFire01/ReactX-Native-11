/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sample grabber sink and its activate
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

#include <float.h>

#include <deque>

/* Samples a clocked grabber keeps ahead of presentation */
#define RX_GRABBER_QUEUE_DEPTH 3

enum class RxGrabberState
{
    Stopped,
    Paused,
    Running,
};

/* One entry of the stream's queue: a sample or a marker that waits for the samples before it */
struct RxGrabberItem
{
    RxComPtr<IMFSample> Sample;
    BOOLEAN IsMarker = FALSE;
    PROPVARIANT Context = {};
};

class RxGrabberSink;

/* The stream sink is its own COM object, so it does not answer for the media sink */
class RxGrabberStream final : public IMFStreamSink, public IMFMediaTypeHandler
{
public:
    explicit
    RxGrabberStream(
        _In_ RxGrabberSink* Parent);

    ~RxGrabberStream();

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFStreamSink) || Riid == __uuidof(IMFMediaEventGenerator))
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
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* Context) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    STDMETHODIMP
    GetMediaSink(
        _Outptr_ IMFMediaSink** Sink) override;

    STDMETHODIMP
    GetIdentifier(
        _Out_ DWORD* Identifier) override;

    STDMETHODIMP
    GetMediaTypeHandler(
        _Outptr_ IMFMediaTypeHandler** Handler) override;

    STDMETHODIMP
    ProcessSample(
        _In_ IMFSample* Sample) override;

    STDMETHODIMP
    PlaceMarker(
        _In_ MFSTREAMSINK_MARKER_TYPE Type,
        _In_opt_ const PROPVARIANT* Value,
        _In_opt_ const PROPVARIANT* Context) override;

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
        _Out_ GUID* Major) override;

private:
    LONG RefCount = 1;
    RxGrabberSink* Parent;
};

class RxGrabberSink final : public IMFMediaSink, public IMFClockStateSink, public IMFStreamSink,
                            public IMFMediaTypeHandler, public IMFGetService, public IMFRateSupport
{
public:
    RxGrabberSink(
        _In_ IMFSampleGrabberSinkCallback* Callback,
        _In_ IMFMediaType* Type,
        _In_ BOOLEAN IgnoreClock,
        _In_ LONGLONG TimeOffset) : Callback(Callback), StreamType(Type), CurrentType(Type), IgnoreClock(IgnoreClock),
                                    TimeOffset(TimeOffset), ScheduleCallback(this, &RxGrabberSink::OnSchedule)
    {
        InitializeCriticalSection(&Lock);
        Callback->QueryInterface(IID_PPV_ARGS(Callback2.Put()));
        Type->GetMajorType(&Major);
        MfModuleLock();
    }

    ~RxGrabberSink()
    {
        for (RxGrabberItem& Item : Queue)
            PropVariantClear(&Item.Context);
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        Stream.Attach(new (std::nothrow) RxGrabberStream(this));
        if (Stream.Get() == nullptr)
            return E_OUTOFMEMORY;
        return MFCreateEventQueue(Events.Put());
    }

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaSink))
            *Object = static_cast<IMFMediaSink*>(this);
        else if (Riid == __uuidof(IMFClockStateSink))
            *Object = static_cast<IMFClockStateSink*>(this);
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
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        if (!IsEqualGUID(Service, MF_RATE_CONTROL_SERVICE))
            return MF_E_UNSUPPORTED_SERVICE;
        if (Riid != __uuidof(IMFRateSupport))
            return E_NOINTERFACE;
        *Object = static_cast<IMFRateSupport*>(this);
        AddRef();
        return S_OK;
    }

    /* IMFRateSupport: the grabber itself puts no bound on the rate */
    STDMETHODIMP
    GetSlowestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = 0.0f;
        return S_OK;
    }

    STDMETHODIMP
    GetFastestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Direction == MFRATE_REVERSE ? -FLT_MAX : FLT_MAX;
        return S_OK;
    }

    STDMETHODIMP
    IsRateSupported(
        _In_ BOOL Thin,
        _In_ float Wanted,
        _Inout_opt_ float* Nearest) override
    {
        if (Nearest != nullptr)
            *Nearest = Wanted;
        return S_OK;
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
        RxMfLock Guard(&Lock);

        if (Characteristics == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Characteristics = MEDIASINK_FIXED_STREAMS | (IgnoreClock ? MEDIASINK_RATELESS : 0);
        return S_OK;
    }

    STDMETHODIMP
    AddStreamSink(
        _In_ DWORD Identifier,
        _In_opt_ IMFMediaType* Type,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        RxMfLock Guard(&Lock);

        return IsShutdown ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }

    STDMETHODIMP
    RemoveStreamSink(
        _In_ DWORD Identifier) override
    {
        RxMfLock Guard(&Lock);

        return IsShutdown ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }

    STDMETHODIMP
    GetStreamSinkCount(
        _Out_ DWORD* Count) override
    {
        RxMfLock Guard(&Lock);

        if (Count == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Count = 1;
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
        if (Index != 0)
            return MF_E_INVALIDINDEX;
        *StreamSink = Stream.Copy();
        return S_OK;
    }

    STDMETHODIMP
    GetStreamSinkById(
        _In_ DWORD Identifier,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        RxMfLock Guard(&Lock);

        if (StreamSink == nullptr)
            return E_POINTER;
        *StreamSink = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Identifier != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        *StreamSink = Stream.Copy();
        return S_OK;
    }

    STDMETHODIMP
    SetPresentationClock(
        _In_opt_ IMFPresentationClock* NewClock) override
    {
        RxComPtr<IMFPresentationClock> Previous;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            Previous = Clock;
            Clock = RxComPtr<IMFPresentationClock>(NewClock);
        }

        if (Previous.Get() != nullptr)
            Previous->RemoveClockStateSink(this);
        if (NewClock != nullptr)
            NewClock->AddClockStateSink(this);
        Callback->OnSetPresentationClock(NewClock);
        return S_OK;
    }

    STDMETHODIMP
    GetPresentationClock(
        _Outptr_ IMFPresentationClock** Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Clock.Get() == nullptr)
            return MF_E_NO_CLOCK;
        *Result = Clock.Copy();
        return S_OK;
    }

    STDMETHODIMP
    Shutdown(VOID) override
    {
        RxComPtr<IMFPresentationClock> Previous;
        RxComPtr<RxGrabberStream> Detached;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            IsShutdown = TRUE;
            Previous = Clock;
            Clock.Reset();
            Detached = Stream;
            Stream.Reset();
            DropQueue(E_ABORT);
            if (TimerKey != 0)
                MFCancelWorkItem(TimerKey);
            TimerKey = 0;
        }

        if (Previous.Get() != nullptr)
        {
            Previous->RemoveClockStateSink(this);
            Callback->OnSetPresentationClock(nullptr);
        }
        Callback->OnShutdown();
        Events->Shutdown();
        return S_OK;
    }

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG Offset) override
    {
        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            if (Offset != PRESENTATION_CURRENT_POSITION && State != RxGrabberState::Stopped)
                DropQueue(E_ABORT);
            /* A start at a new position begins a new stream; old requests are gone with the flush */
            if (Offset != PRESENTATION_CURRENT_POSITION)
            {
                ScrubHeld = FALSE;
                Outstanding = 0;
            }
            State = RxGrabberState::Running;
        }

        Callback->OnClockStart(SystemTime, Offset);
        Started();
        return S_OK;
    }

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override
    {
        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            State = RxGrabberState::Stopped;
            DropQueue(E_ABORT);
            Outstanding = 0;
            ScrubHeld = FALSE;
        }

        Callback->OnClockStop(SystemTime);
        Events->QueueEventParamVar(MEStreamSinkStopped, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override
    {
        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;

            /* A stopped grabber stays stopped and says nothing */
            if (State == RxGrabberState::Stopped)
                return S_OK;
            State = RxGrabberState::Paused;
        }

        Callback->OnClockPause(SystemTime);
        Events->QueueEventParamVar(MEStreamSinkPaused, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override
    {
        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            State = RxGrabberState::Running;
        }

        /* The callback hears a restart as a start from the current position */
        Callback->OnClockStart(SystemTime, PRESENTATION_CURRENT_POSITION);
        Started();
        return S_OK;
    }

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float NewRate) override
    {
        PROPVARIANT Value;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            Rate = NewRate;
        }

        Callback->OnClockSetRate(SystemTime, NewRate);
        Value.vt = VT_R4;
        Value.fltVal = NewRate;
        Events->QueueEventParamVar(MEStreamSinkRateChanged, GUID_NULL, S_OK, &Value);
        Schedule();
        return S_OK;
    }

    /* IMFMediaEventGenerator */
    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override
    {
        return Events->GetEvent(Flags, Event);
    }

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* AsyncCallback,
        _In_opt_ IUnknown* Context) override
    {
        return Events->BeginGetEvent(AsyncCallback, Context);
    }

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override
    {
        return Events->EndGetEvent(Result, Event);
    }

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override
    {
        return Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
    }

    /* IMFStreamSink */
    STDMETHODIMP
    GetMediaSink(
        _Outptr_ IMFMediaSink** Sink) override
    {
        RxMfLock Guard(&Lock);

        if (Sink == nullptr)
            return E_POINTER;
        *Sink = nullptr;
        if (IsShutdown)
            return MF_E_STREAMSINK_REMOVED;
        *Sink = static_cast<IMFMediaSink*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP
    GetIdentifier(
        _Out_ DWORD* Identifier) override
    {
        RxMfLock Guard(&Lock);

        if (Identifier == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_STREAMSINK_REMOVED;
        *Identifier = 0;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaTypeHandler(
        _Outptr_ IMFMediaTypeHandler** Handler) override
    {
        RxMfLock Guard(&Lock);

        if (Handler == nullptr)
            return E_POINTER;
        *Handler = nullptr;
        if (IsShutdown)
            return MF_E_STREAMSINK_REMOVED;
        *Handler = Stream.Copy();
        return S_OK;
    }

    STDMETHODIMP
    ProcessSample(
        _In_ IMFSample* Sample) override
    {
        RxGrabberItem Item;

        if (Sample == nullptr)
            return E_POINTER;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_STREAMSINK_REMOVED;
            if (Outstanding != 0)
                Outstanding--;
            Item.Sample = RxComPtr<IMFSample>(Sample);
            Queue.push_back(Item);
        }

        Schedule();
        return S_OK;
    }

    STDMETHODIMP
    PlaceMarker(
        _In_ MFSTREAMSINK_MARKER_TYPE Type,
        _In_opt_ const PROPVARIANT* Value,
        _In_opt_ const PROPVARIANT* Context) override
    {
        RxGrabberItem Item;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_STREAMSINK_REMOVED;
            Item.IsMarker = TRUE;
            if (Context != nullptr)
                PropVariantCopy(&Item.Context, Context);
            Queue.push_back(Item);
        }

        Schedule();
        return S_OK;
    }

    STDMETHODIMP
    Flush(VOID) override
    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_STREAMSINK_REMOVED;
        DropQueue(E_ABORT);
        Outstanding = 0;
        return S_OK;
    }

    /* IMFMediaTypeHandler */
    STDMETHODIMP
    IsMediaTypeSupported(
        _In_ IMFMediaType* Type,
        _Outptr_opt_result_maybenull_ IMFMediaType** Closest) override
    {
        if (Closest != nullptr)
            *Closest = nullptr;
        if (Type == nullptr)
            return E_POINTER;
        return RxMfTypeHasItems(Type, StreamType.Get()) ? S_OK : MF_E_INVALIDMEDIATYPE;
    }

    /* The grabber lists no types; it only checks what it is offered */
    STDMETHODIMP
    GetMediaTypeCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;
        *Count = 0;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaTypeByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override
    {
        if (Type == nullptr)
            return E_POINTER;
        *Type = nullptr;
        return MF_E_NO_MORE_TYPES;
    }

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* Type) override
    {
        RxMfLock Guard(&Lock);

        if (Type == nullptr)
            return E_POINTER;
        if (!RxMfTypeHasItems(Type, StreamType.Get()))
            return MF_E_INVALIDMEDIATYPE;
        CurrentType = RxComPtr<IMFMediaType>(Type);
        return S_OK;
    }

    STDMETHODIMP
    GetCurrentMediaType(
        _Outptr_ IMFMediaType** Type) override
    {
        RxMfLock Guard(&Lock);

        if (Type == nullptr)
            return E_POINTER;
        *Type = CurrentType.Copy();
        return S_OK;
    }

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Major;
        return S_OK;
    }

private:
    /* Fails every queued marker with Status and drops the samples; the lock must be held */
    VOID
    DropQueue(
        _In_ HRESULT Status)
    {
        for (RxGrabberItem& Item : Queue)
        {
            if (Item.IsMarker)
                Events->QueueEventParamVar(MEStreamSinkMarker, GUID_NULL, Status, &Item.Context);
            PropVariantClear(&Item.Context);
        }
        Queue.clear();
    }

    /* Announces the start and asks for the samples the grabber wants to hold */
    VOID
    Started(VOID)
    {
        BOOLEAN Scrubbed;
        DWORD Wanted;

        Events->QueueEventParamVar(MEStreamSinkStarted, GUID_NULL, S_OK, nullptr);
        {
            RxMfLock Guard(&Lock);

            /* A scrub frame shown before a pause still counts after the restart */
            Scrubbed = Rate == 0.0f && ScrubHeld;
            Wanted = (IgnoreClock || Rate == 0.0f) ? 1 : RX_GRABBER_QUEUE_DEPTH;
            Wanted = Outstanding + Queue.size() < Wanted ? Wanted - Outstanding - (DWORD)Queue.size() : 0;
            if (Scrubbed)
                Wanted = 0;
            Outstanding += Wanted;
        }
        if (Scrubbed)
            Events->QueueEventParamVar(MEStreamSinkScrubSampleComplete, GUID_NULL, S_OK, nullptr);
        while (Wanted-- != 0)
            Events->QueueEventParamVar(MEStreamSinkRequestSample, GUID_NULL, S_OK, nullptr);
        Schedule();
    }

    /* Hands out what is due and arranges a wake up for the next sample */
    VOID
    Schedule(VOID)
    {
        RxGrabberItem Item;
        LONGLONG Due = 0;
        LONGLONG Now = 0;
        MFTIME System;
        HRESULT hr;
        BOOLEAN Request;
        BOOLEAN Scrub;

        for (;;)
        {
            {
                RxMfLock Guard(&Lock);

                if (IsShutdown || State == RxGrabberState::Stopped || Queue.empty())
                    return;

                Scrub = FALSE;
                if (!Queue.front().IsMarker && Rate == 0.0f)
                {
                    /* Scrubbing shows the first sample at once and keeps the rest back */
                    if (State != RxGrabberState::Running || ScrubHeld)
                        return;
                    ScrubHeld = TRUE;
                    Scrub = TRUE;
                }
                else if (!Queue.front().IsMarker)
                {
                    if (State != RxGrabberState::Running && !IgnoreClock)
                        return;
                    if (!IgnoreClock && Clock.Get() != nullptr)
                    {
                        if (FAILED(Queue.front().Sample->GetSampleTime(&Due)))
                            Due = 0;
                        if (SUCCEEDED(Clock->GetCorrelatedTime(0, &Now, &System)) && Due > Now)
                        {
                            Arm(Due - Now);
                            return;
                        }
                    }
                }

                Item = Queue.front();
                Queue.pop_front();
                Request = !Item.IsMarker && !Scrub && State != RxGrabberState::Stopped;
                if (Request)
                    Outstanding++;
            }

            if (Item.IsMarker)
            {
                Events->QueueEventParamVar(MEStreamSinkMarker, GUID_NULL, S_OK, &Item.Context);
                PropVariantClear(&Item.Context);
                continue;
            }

            hr = Deliver(Item.Sample.Get());
            if (FAILED(hr))
                RX_TRACE(L"grabber callback failed 0x%08lX", hr);
            if (Scrub)
                Events->QueueEventParamVar(MEStreamSinkScrubSampleComplete, GUID_NULL, S_OK, nullptr);
            if (Request)
                Events->QueueEventParamVar(MEStreamSinkRequestSample, GUID_NULL, S_OK, nullptr);
        }
    }

    /* Wakes the grabber when a sample comes due; the lock must be held */
    VOID
    Arm(
        _In_ LONGLONG Delay)
    {
        INT64 Milliseconds;

        if (TimerKey != 0)
            return;
        if (Rate > 0.0f)
            Delay = (LONGLONG)(Delay / Rate);
        Milliseconds = Delay / 10000;
        if (Milliseconds < 1)
            Milliseconds = 1;
        AddRef();
        if (FAILED(MFScheduleWorkItem(&ScheduleCallback, nullptr, -Milliseconds, &TimerKey)))
        {
            TimerKey = 0;
            Release();
        }
    }

    HRESULT
    OnSchedule(
        _In_ IMFAsyncResult* Result)
    {
        UNREFERENCED_PARAMETER(Result);

        {
            RxMfLock Guard(&Lock);

            TimerKey = 0;
        }
        Schedule();
        Release();
        return S_OK;
    }

    HRESULT
    Deliver(
        _In_ IMFSample* Sample)
    {
        RxComPtr<IMFMediaBuffer> Buffer;
        LONGLONG Time = 0;
        LONGLONG Duration = 0;
        BYTE* Data = nullptr;
        DWORD Length = 0;
        HRESULT hr;

        Sample->GetSampleTime(&Time);
        Sample->GetSampleDuration(&Duration);
        hr = Sample->ConvertToContiguousBuffer(Buffer.Put());
        if (SUCCEEDED(hr))
            hr = Buffer->Lock(&Data, nullptr, &Length);
        if (FAILED(hr))
            return hr;

        if (Callback2.Get() != nullptr)
            hr = Callback2->OnProcessSampleEx(Major, 0, Time + TimeOffset, Duration, Data, Length, Sample);
        else
            hr = Callback->OnProcessSample(Major, 0, Time + TimeOffset, Duration, Data, Length);
        Buffer->Unlock();
        return hr;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFSampleGrabberSinkCallback> Callback;
    RxComPtr<IMFSampleGrabberSinkCallback2> Callback2;
    RxComPtr<IMFMediaType> StreamType;
    RxComPtr<IMFMediaType> CurrentType;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFPresentationClock> Clock;
    GUID Major = GUID_NULL;
    BOOLEAN IgnoreClock;
    LONGLONG TimeOffset;
    BOOLEAN IsShutdown = FALSE;
    RxGrabberState State = RxGrabberState::Stopped;
    float Rate = 1.0f;
    DWORD Outstanding = 0;

    /* At rate zero the grabber hands out one sample per start and holds the rest */
    BOOLEAN ScrubHeld = FALSE;
    std::deque<RxGrabberItem> Queue;
    RxMfCallback<RxGrabberSink> ScheduleCallback;
    MFWORKITEM_KEY TimerKey = 0;
    RxComPtr<RxGrabberStream> Stream;
};

RxGrabberStream::RxGrabberStream(
    _In_ RxGrabberSink* Parent) : Parent(Parent)
{
    static_cast<IMFMediaSink*>(Parent)->AddRef();
}

RxGrabberStream::~RxGrabberStream()
{
    static_cast<IMFMediaSink*>(Parent)->Release();
}

/* The stream methods live on the sink, which owns the queue and the state */

STDMETHODIMP
RxGrabberStream::GetEvent(
    _In_ DWORD Flags,
    _Outptr_ IMFMediaEvent** Event)
{
    return static_cast<IMFStreamSink*>(Parent)->GetEvent(Flags, Event);
}

STDMETHODIMP
RxGrabberStream::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* Context)
{
    return static_cast<IMFStreamSink*>(Parent)->BeginGetEvent(Callback, Context);
}

STDMETHODIMP
RxGrabberStream::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _Outptr_ IMFMediaEvent** Event)
{
    return static_cast<IMFStreamSink*>(Parent)->EndGetEvent(Result, Event);
}

STDMETHODIMP
RxGrabberStream::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    return static_cast<IMFStreamSink*>(Parent)->QueueEvent(Type, ExtendedType, Status, Value);
}

STDMETHODIMP
RxGrabberStream::GetMediaSink(
    _Outptr_ IMFMediaSink** Sink)
{
    return static_cast<IMFStreamSink*>(Parent)->GetMediaSink(Sink);
}

STDMETHODIMP
RxGrabberStream::GetIdentifier(
    _Out_ DWORD* Identifier)
{
    return static_cast<IMFStreamSink*>(Parent)->GetIdentifier(Identifier);
}

STDMETHODIMP
RxGrabberStream::GetMediaTypeHandler(
    _Outptr_ IMFMediaTypeHandler** Handler)
{
    return static_cast<IMFStreamSink*>(Parent)->GetMediaTypeHandler(Handler);
}

STDMETHODIMP
RxGrabberStream::ProcessSample(
    _In_ IMFSample* Sample)
{
    return static_cast<IMFStreamSink*>(Parent)->ProcessSample(Sample);
}

STDMETHODIMP
RxGrabberStream::PlaceMarker(
    _In_ MFSTREAMSINK_MARKER_TYPE Type,
    _In_opt_ const PROPVARIANT* Value,
    _In_opt_ const PROPVARIANT* Context)
{
    return static_cast<IMFStreamSink*>(Parent)->PlaceMarker(Type, Value, Context);
}

STDMETHODIMP
RxGrabberStream::Flush(VOID)
{
    return static_cast<IMFStreamSink*>(Parent)->Flush();
}

STDMETHODIMP
RxGrabberStream::IsMediaTypeSupported(
    _In_ IMFMediaType* Type,
    _Outptr_opt_result_maybenull_ IMFMediaType** Closest)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->IsMediaTypeSupported(Type, Closest);
}

STDMETHODIMP
RxGrabberStream::GetMediaTypeCount(
    _Out_ DWORD* Count)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->GetMediaTypeCount(Count);
}

STDMETHODIMP
RxGrabberStream::GetMediaTypeByIndex(
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->GetMediaTypeByIndex(Index, Type);
}

STDMETHODIMP
RxGrabberStream::SetCurrentMediaType(
    _In_ IMFMediaType* Type)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->SetCurrentMediaType(Type);
}

STDMETHODIMP
RxGrabberStream::GetCurrentMediaType(
    _Outptr_ IMFMediaType** Type)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->GetCurrentMediaType(Type);
}

STDMETHODIMP
RxGrabberStream::GetMajorType(
    _Out_ GUID* Major)
{
    return static_cast<IMFMediaTypeHandler*>(Parent)->GetMajorType(Major);
}

class RxGrabberActivate final : public RxMfAttributes<IMFActivate>
{
public:
    RxGrabberActivate(
        _In_ IMFMediaType* Type,
        _In_ IMFSampleGrabberSinkCallback* Callback) : Type(Type), Callback(Callback)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~RxGrabberActivate()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return InitializeAttributes(0);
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
        _COM_Outptr_ void** Object) override
    {
        RxMfLock Guard(&Lock);
        RxGrabberSink* Created;
        UINT64 Offset = 0;
        UINT32 IgnoreClock = 0;
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;

        if (Sink.Get() == nullptr)
        {
            Attributes->GetUINT32(MF_SAMPLEGRABBERSINK_IGNORE_CLOCK, &IgnoreClock);
            Attributes->GetUINT64(MF_SAMPLEGRABBERSINK_SAMPLE_TIME_OFFSET, &Offset);
            Created = new (std::nothrow) RxGrabberSink(Callback.Get(), Type.Get(), IgnoreClock != 0, (LONGLONG)Offset);
            if (Created == nullptr)
                return E_OUTOFMEMORY;
            hr = Created->Initialize();
            if (FAILED(hr))
            {
                Created->Release();
                return hr;
            }
            Sink.Attach(static_cast<IMFMediaSink*>(Created));
        }
        return Sink->QueryInterface(Riid, Object);
    }

    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        RxComPtr<IMFMediaSink> Previous;

        {
            RxMfLock Guard(&Lock);

            Previous = Sink;
            Sink.Reset();
            IsShutdown = TRUE;
        }
        if (Previous.Get() != nullptr)
            Previous->Shutdown();
        return S_OK;
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        return E_NOTIMPL;
    }

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IMFSampleGrabberSinkCallback> Callback;
    RxComPtr<IMFMediaSink> Sink;
    BOOLEAN IsShutdown = FALSE;
};

HRESULT
WINAPI
MFCreateSampleGrabberSinkActivate(
    _In_ IMFMediaType* MediaType,
    _In_ IMFSampleGrabberSinkCallback* Callback,
    _Outptr_ IMFActivate** Activate)
{
    RxGrabberActivate* Created;
    HRESULT hr;

    if (Activate == nullptr)
        return E_POINTER;
    *Activate = nullptr;
    if (MediaType == nullptr || Callback == nullptr)
        return E_POINTER;

    Created = new (std::nothrow) RxGrabberActivate(MediaType, Callback);
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Activate = Created;
    return S_OK;
}
