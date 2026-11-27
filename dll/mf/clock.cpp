/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Presentation clock
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

class RxPresentationClock;

/* A pending IMFTimer callback; the object itself is the cancel key */
class RxClockTimer final : public IUnknown
{
public:
    RxClockTimer(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State,
        _In_ LONGLONG Due) : Callback(Callback), State(State), Due(Due)
    {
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

    RxComPtr<IMFAsyncCallback> Callback;
    RxComPtr<IUnknown> State;
    LONGLONG Due;
    MFWORKITEM_KEY WorkItem = 0;

private:
    LONG RefCount = 1;
};

class RxPresentationClock final : public IMFPresentationClock, public IMFRateControl, public IMFTimer,
                                  public IMFShutdown
{
public:
    RxPresentationClock() : WakeCallback(this, &RxPresentationClock::OnWake)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~RxPresentationClock()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFClock) || Riid == __uuidof(IMFPresentationClock))
            *Object = static_cast<IMFPresentationClock*>(this);
        else if (Riid == __uuidof(IMFRateControl))
            *Object = static_cast<IMFRateControl*>(this);
        else if (Riid == __uuidof(IMFTimer))
            *Object = static_cast<IMFTimer*>(this);
        else if (Riid == __uuidof(IMFShutdown))
            *Object = static_cast<IMFShutdown*>(this);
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

    /* IMFClock */
    STDMETHODIMP
    GetClockCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        RxComPtr<IMFPresentationTimeSource> Source;

        if (Characteristics == nullptr)
            return E_POINTER;
        if (!GetSource(Source))
            return MF_E_CLOCK_NO_TIME_SOURCE;
        return Source->GetClockCharacteristics(Characteristics);
    }

    STDMETHODIMP
    GetCorrelatedTime(
        _In_ DWORD Reserved,
        _Out_ LONGLONG* ClockTime,
        _Out_ MFTIME* SystemTime) override
    {
        RxComPtr<IMFPresentationTimeSource> Source;
        MFCLOCK_STATE Current;
        BOOLEAN Follows;
        LONGLONG Raw;

        if (ClockTime == nullptr || SystemTime == nullptr)
            return E_POINTER;
        if (!GetSource(Source))
            return MF_E_CLOCK_NO_TIME_SOURCE;

        {
            RxMfLock Guard(&Lock);

            Current = State;
            Follows = SourceFollowsRate;
        }

        /* The time source keeps the time unless it turned down the rate the clock runs at */
        if (Follows && (Current == MFCLOCK_STATE_RUNNING || Current == MFCLOCK_STATE_PAUSED))
            return Source->GetCorrelatedTime(Reserved, ClockTime, SystemTime);

        ReadUnderlying(Source.Get(), &Raw, SystemTime);

        RxMfLock Guard(&Lock);

        *ClockTime = TimeAt(Raw);
        return S_OK;
    }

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
        _Out_ MFCLOCK_STATE* Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = State;
        return S_OK;
    }

    STDMETHODIMP
    GetProperties(
        _Out_ MFCLOCK_PROPERTIES* Properties) override
    {
        RxComPtr<IMFPresentationTimeSource> Source;

        if (Properties == nullptr)
            return E_POINTER;
        if (!GetSource(Source))
            return MF_E_CLOCK_NO_TIME_SOURCE;
        return Source->GetProperties(Properties);
    }

    /* IMFPresentationClock */
    STDMETHODIMP
    SetTimeSource(
        _In_opt_ IMFPresentationTimeSource* NewSource) override
    {
        RxComPtr<IMFClockStateSink> Sink;

        if (NewSource == nullptr)
            return E_INVALIDARG;
        if (FAILED(NewSource->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
            return E_INVALIDARG;

        RxMfLock Guard(&Lock);

        TimeSource = RxComPtr<IMFPresentationTimeSource>(NewSource);
        SourceSink = Sink;
        return S_OK;
    }

    STDMETHODIMP
    GetTimeSource(
        _Outptr_ IMFPresentationTimeSource** Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = TimeSource.Copy();
        return *Result != nullptr ? S_OK : MF_E_CLOCK_NO_TIME_SOURCE;
    }

    STDMETHODIMP
    GetTime(
        _Out_ MFTIME* Time) override
    {
        MFTIME System;

        if (Time == nullptr)
            return E_POINTER;
        return GetCorrelatedTime(0, Time, &System);
    }

    STDMETHODIMP
    AddClockStateSink(
        _In_ IMFClockStateSink* Sink) override
    {
        RxMfLock Guard(&Lock);

        if (Sink == nullptr)
            return E_INVALIDARG;
        for (const RxComPtr<IMFClockStateSink>& Entry : Sinks)
        {
            if (Entry.Get() == Sink)
                return E_INVALIDARG;
        }
        Sinks.emplace_back(Sink);
        return S_OK;
    }

    STDMETHODIMP
    RemoveClockStateSink(
        _In_ IMFClockStateSink* Sink) override
    {
        RxComPtr<IMFClockStateSink> Removed;
        SIZE_T Index;

        RxMfLock Guard(&Lock);

        for (Index = 0; Index < Sinks.size(); Index++)
        {
            if (Sinks[Index].Get() == Sink)
            {
                Removed = Sinks[Index];
                Sinks.erase(Sinks.begin() + Index);
                break;
            }
        }
        return S_OK;
    }

    STDMETHODIMP
    Start(
        _In_ LONGLONG Offset) override
    {
        RxComPtr<IMFPresentationTimeSource> Source;
        LONGLONG Raw;
        MFTIME System;
        BOOLEAN Restart;

        if (!GetSource(Source))
            return MF_E_CLOCK_NO_TIME_SOURCE;
        ReadUnderlying(Source.Get(), &Raw, &System);

        {
            RxMfLock Guard(&Lock);

            Restart = State == MFCLOCK_STATE_PAUSED && Offset == PRESENTATION_CURRENT_POSITION;
            Anchor = Offset != PRESENTATION_CURRENT_POSITION ? Offset : TimeAt(Raw);
            AnchorRaw = Raw;
            State = MFCLOCK_STATE_RUNNING;
        }

        if (Restart)
            Notify(RxClockEvent::Restart, 0, 0.0f);
        else
            Notify(RxClockEvent::Start, Offset, 0.0f);
        RescheduleTimers();
        return S_OK;
    }

    STDMETHODIMP
    Stop(VOID) override
    {
        {
            RxMfLock Guard(&Lock);

            if (TimeSource.Get() == nullptr)
                return MF_E_CLOCK_NO_TIME_SOURCE;
            State = MFCLOCK_STATE_STOPPED;
            Anchor = 0;
        }

        Notify(RxClockEvent::Stop, 0, 0.0f);
        return S_OK;
    }

    STDMETHODIMP
    Pause(VOID) override
    {
        RxComPtr<IMFPresentationTimeSource> Source;
        LONGLONG Raw;
        MFTIME System;

        if (!GetSource(Source))
            return MF_E_CLOCK_NO_TIME_SOURCE;
        ReadUnderlying(Source.Get(), &Raw, &System);

        {
            RxMfLock Guard(&Lock);

            if (State == MFCLOCK_STATE_PAUSED)
                return MF_E_CLOCK_STATE_ALREADY_SET;
            Anchor = TimeAt(Raw);
            AnchorRaw = Raw;
            State = MFCLOCK_STATE_PAUSED;
        }

        Notify(RxClockEvent::Pause, 0, 0.0f);
        return S_OK;
    }

    /* IMFRateControl */
    STDMETHODIMP
    SetRate(
        _In_ BOOL Thin,
        _In_ float NewRate) override
    {
        RxComPtr<IMFPresentationTimeSource> TimeKeeper;
        RxComPtr<IMFClockStateSink> Source;
        LONGLONG Raw;
        MFTIME System;
        HRESULT hr;

        if (Thin)
            return MF_E_THINNING_UNSUPPORTED;
        if (!GetSource(TimeKeeper))
            return MF_E_CLOCK_NO_TIME_SOURCE;
        ReadUnderlying(TimeKeeper.Get(), &Raw, &System);

        {
            RxMfLock Guard(&Lock);

            Source = SourceSink;
            Anchor = TimeAt(Raw);
            AnchorRaw = Raw;
        }

        /* The time source follows the rate the clock was given, even one it would not run at by itself */
        hr = Source->OnClockSetRate(MFGetSystemTime(), NewRate);
        if (FAILED(hr))
            RX_TRACE(L"time source refused rate %f (0x%08lX)", NewRate, hr);
        {
            RxMfLock Guard(&Lock);

            SourceFollowsRate = SUCCEEDED(hr);
        }

        {
            RxMfLock Guard(&Lock);

            Rate = NewRate;
        }
        Notify(RxClockEvent::Rate, 0, NewRate, FALSE);
        RescheduleTimers();
        return S_OK;
    }

    STDMETHODIMP
    GetRate(
        _Inout_opt_ BOOL* Thin,
        _Inout_opt_ float* Result) override
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        if (Thin != nullptr)
            *Thin = FALSE;
        *Result = Rate;
        return S_OK;
    }

    /* IMFTimer */
    STDMETHODIMP
    SetTimer(
        _In_ DWORD Flags,
        _In_ LONGLONG ClockTime,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* Context,
        _Outptr_opt_ IUnknown** Key) override
    {
        RxClockTimer* Timer;
        LONGLONG Now = 0;
        HRESULT hr;

        if (Callback == nullptr)
            return E_POINTER;
        if (Key != nullptr)
            *Key = nullptr;

        if (Flags & MFTIMER_RELATIVE)
        {
            hr = GetTime(&Now);
            if (FAILED(hr))
                return hr;
            ClockTime += Now;
        }

        Timer = new (std::nothrow) RxClockTimer(Callback, Context, ClockTime);
        if (Timer == nullptr)
            return E_OUTOFMEMORY;

        {
            RxMfLock Guard(&Lock);

            Timers.emplace_back(Timer);
        }
        if (Key != nullptr)
        {
            Timer->AddRef();
            *Key = Timer;
        }
        Timer->Release();
        RescheduleTimers();
        return S_OK;
    }

    STDMETHODIMP
    CancelTimer(
        _In_ IUnknown* Key) override
    {
        RxComPtr<RxClockTimer> Removed;
        SIZE_T Index;

        {
            RxMfLock Guard(&Lock);

            for (Index = 0; Index < Timers.size(); Index++)
            {
                if (static_cast<IUnknown*>(Timers[Index].Get()) == Key)
                {
                    Removed = Timers[Index];
                    Timers.erase(Timers.begin() + Index);
                    break;
                }
            }
        }
        return S_OK;
    }

    /* IMFShutdown */
    STDMETHODIMP
    Shutdown(VOID) override
    {
        std::vector<RxComPtr<RxClockTimer>> Dropped;

        {
            RxMfLock Guard(&Lock);

            IsShutdown = TRUE;
            Dropped.swap(Timers);
            if (WakeKey != 0)
                MFCancelWorkItem(WakeKey);
        }
        return S_OK;
    }

    STDMETHODIMP
    GetShutdownStatus(
        _Out_ MFSHUTDOWN_STATUS* Status) override
    {
        RxMfLock Guard(&Lock);

        if (Status == nullptr)
            return E_POINTER;
        if (!IsShutdown)
            return MF_E_INVALIDREQUEST;
        *Status = MFSHUTDOWN_COMPLETED;
        return S_OK;
    }

private:
    enum class RxClockEvent
    {
        Start,
        Stop,
        Pause,
        Restart,
        Rate,
    };

    /* Time of the clock the time source runs on, which keeps going whatever the presentation does */
    static
    VOID
    ReadUnderlying(
        _In_ IMFPresentationTimeSource* Source,
        _Out_ LONGLONG* Raw,
        _Out_ MFTIME* System)
    {
        RxComPtr<IMFClock> Underlying;

        if (SUCCEEDED(Source->GetUnderlyingClock(Underlying.Put())) &&
            SUCCEEDED(Underlying->GetCorrelatedTime(0, Raw, System)))
        {
            return;
        }
        *System = MFGetSystemTime();
        *Raw = *System;
    }

    /* Presentation time for an underlying clock reading; the lock must be held */
    LONGLONG
    TimeAt(
        _In_ LONGLONG Raw)
    {
        if (State == MFCLOCK_STATE_RUNNING)
            return Anchor + (LONGLONG)((Raw - AnchorRaw) * (double)Rate);
        if (State == MFCLOCK_STATE_PAUSED)
            return Anchor;
        return 0;
    }

    BOOLEAN
    GetSource(
        _Out_ RxComPtr<IMFPresentationTimeSource>& Source)
    {
        RxMfLock Guard(&Lock);

        Source = TimeSource;
        return Source.Get() != nullptr;
    }

    /* The time source hears every change first, then the sinks in the order they were added */
    VOID
    Notify(
        _In_ RxClockEvent Event,
        _In_ LONGLONG Offset,
        _In_ float NewRate,
        _In_ BOOLEAN WithSource = TRUE)
    {
        std::vector<RxComPtr<IMFClockStateSink>> Targets;
        MFTIME System = MFGetSystemTime();

        {
            RxMfLock Guard(&Lock);

            if (WithSource)
                Targets.push_back(SourceSink);
            Targets.insert(Targets.end(), Sinks.begin(), Sinks.end());
        }

        for (const RxComPtr<IMFClockStateSink>& Target : Targets)
        {
            switch (Event)
            {
                case RxClockEvent::Start:
                    Target->OnClockStart(System, Offset);
                    break;
                case RxClockEvent::Stop:
                    Target->OnClockStop(System);
                    break;
                case RxClockEvent::Pause:
                    Target->OnClockPause(System);
                    break;
                case RxClockEvent::Restart:
                    Target->OnClockRestart(System);
                    break;
                case RxClockEvent::Rate:
                    Target->OnClockSetRate(System, NewRate);
                    break;
            }
        }
    }

    /* Fires due timers and sets one wake up for the earliest of the rest */
    VOID
    RescheduleTimers(VOID)
    {
        std::vector<RxComPtr<RxClockTimer>> Due;
        LONGLONG Earliest = MAXLONGLONG;
        LONGLONG Now = 0;
        LONGLONG Wait;
        MFTIME System;
        SIZE_T Index;

        if (FAILED(GetCorrelatedTime(0, &Now, &System)))
            return;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown || State != MFCLOCK_STATE_RUNNING)
                return;
            for (Index = 0; Index < Timers.size();)
            {
                if (Timers[Index]->Due <= Now)
                {
                    Due.push_back(Timers[Index]);
                    Timers.erase(Timers.begin() + Index);
                    continue;
                }
                if (Timers[Index]->Due < Earliest)
                    Earliest = Timers[Index]->Due;
                Index++;
            }

            if (Earliest != MAXLONGLONG && WakeKey == 0 && Rate > 0.0f)
            {
                Wait = (LONGLONG)((Earliest - Now) / Rate) / 10000;
                if (Wait < 1)
                    Wait = 1;
                AddRef();
                if (FAILED(MFScheduleWorkItem(&WakeCallback, nullptr, -Wait, &WakeKey)))
                {
                    WakeKey = 0;
                    Release();
                }
            }
        }

        for (const RxComPtr<RxClockTimer>& Timer : Due)
        {
            RxComPtr<IMFAsyncResult> Result;

            if (SUCCEEDED(MFCreateAsyncResult(nullptr, Timer->Callback.Get(), Timer->State.Get(), Result.Put())))
                MFInvokeCallback(Result.Get());
        }
    }

    HRESULT
    OnWake(
        _In_ IMFAsyncResult* Result)
    {
        UNREFERENCED_PARAMETER(Result);

        {
            RxMfLock Guard(&Lock);

            WakeKey = 0;
        }
        RescheduleTimers();
        Release();
        return S_OK;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    MFCLOCK_STATE State = MFCLOCK_STATE_INVALID;
    float Rate = 1.0f;

    /* Presentation time at the last state or rate change, and the underlying time then */
    LONGLONG Anchor = 0;
    LONGLONG AnchorRaw = 0;
    BOOLEAN SourceFollowsRate = TRUE;
    BOOLEAN IsShutdown = FALSE;
    RxComPtr<IMFPresentationTimeSource> TimeSource;
    RxComPtr<IMFClockStateSink> SourceSink;
    std::vector<RxComPtr<IMFClockStateSink>> Sinks;
    std::vector<RxComPtr<RxClockTimer>> Timers;
    RxMfCallback<RxPresentationClock> WakeCallback;
    MFWORKITEM_KEY WakeKey = 0;
};

HRESULT
WINAPI
MFCreatePresentationClock(
    _Outptr_ IMFPresentationClock** Clock)
{
    if (Clock == nullptr)
        return E_POINTER;
    *Clock = new (std::nothrow) RxPresentationClock();
    return *Clock != nullptr ? S_OK : E_OUTOFMEMORY;
}
