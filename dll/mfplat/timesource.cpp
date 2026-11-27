/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The system time source behind presentation clocks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* Clock tolerance Windows reports, MFCLOCK_TOLERANCE_UNKNOWN */
#define MP_CLOCK_TOLERANCE      50000
#define MP_CLOCK_CHARACTERISTICS \
    (MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ | MFCLOCK_CHARACTERISTICS_FLAG_IS_SYSTEM_CLOCK)

/* Presentation clocks run on the same time base as MFGetSystemTime */
static
MFTIME
MpSystemTime(VOID)
{
    return MFGetSystemTime();
}

static
VOID
MpClockProperties(
    _Out_ MFCLOCK_PROPERTIES* Properties)
{
    ZeroMemory(Properties, sizeof(*Properties));
    Properties->qwClockFrequency = MFCLOCK_FREQUENCY_HNS;
    Properties->dwClockTolerance = MP_CLOCK_TOLERANCE;
    Properties->dwClockJitter = 1;
}

/* The clock under the time source, which is plain system time */
class MpSystemClock final : public IMFClock
{
public:
    MpSystemClock() : RefCount(1) {}

    RX_DECLARE_IUNKNOWN

    /* System time never stops, unlike the time source on top of it */
    STDMETHODIMP
    GetClockCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        *Characteristics = MP_CLOCK_CHARACTERISTICS | MFCLOCK_CHARACTERISTICS_FLAG_ALWAYS_RUNNING;
        return S_OK;
    }

    STDMETHODIMP
    GetCorrelatedTime(
        _In_ DWORD Reserved,
        _Out_ LONGLONG* ClockTime,
        _Out_ MFTIME* SystemTime) override
    {
        *SystemTime = MpSystemTime();
        *ClockTime = *SystemTime;
        return S_OK;
    }

    STDMETHODIMP
    GetContinuityKey(
        _Out_ DWORD* Key) override
    {
        *Key = 0;
        return S_OK;
    }

    STDMETHODIMP
    GetState(
        _In_ DWORD Reserved,
        _Out_ MFCLOCK_STATE* State) override
    {
        *State = MFCLOCK_STATE_RUNNING;
        return S_OK;
    }

    STDMETHODIMP
    GetProperties(
        _Out_ MFCLOCK_PROPERTIES* Properties) override
    {
        MpClockProperties(Properties);
        return S_OK;
    }

private:
    ~MpSystemClock() = default;

    LONG RefCount;
};

RX_IMPLEMENT_REFCOUNT(MpSystemClock)

HRESULT
STDMETHODCALLTYPE
MpSystemClock::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFClock))
    {
        *ppvObject = static_cast<IMFClock*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

class MpSystemTimeSource final : public IMFPresentationTimeSource, public IMFClockStateSink
{
public:
    MpSystemTimeSource() : RefCount(1), State(MFCLOCK_STATE_INVALID), Base(0), BaseSystem(0), Rate(1.0f)
    {
        InitializeCriticalSection(&Lock);
    }

    RX_DECLARE_IUNKNOWN

    /* IMFClock */
    STDMETHODIMP
    GetClockCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        *Characteristics = MP_CLOCK_CHARACTERISTICS;
        return S_OK;
    }

    STDMETHODIMP
    GetCorrelatedTime(
        _In_ DWORD Reserved,
        _Out_ LONGLONG* ClockTime,
        _Out_ MFTIME* SystemTime) override
    {
        MpLock Guard(&Lock);

        *SystemTime = MpSystemTime();
        *ClockTime = TimeAt(*SystemTime);
        return S_OK;
    }

    STDMETHODIMP
    GetContinuityKey(
        _Out_ DWORD* Key) override
    {
        *Key = 0;
        return S_OK;
    }

    STDMETHODIMP
    GetState(
        _In_ DWORD Reserved,
        _Out_ MFCLOCK_STATE* Result) override
    {
        MpLock Guard(&Lock);

        *Result = State;
        return S_OK;
    }

    STDMETHODIMP
    GetProperties(
        _Out_ MFCLOCK_PROPERTIES* Properties) override
    {
        MpClockProperties(Properties);
        return S_OK;
    }

    /* IMFPresentationTimeSource */
    STDMETHODIMP
    GetUnderlyingClock(
        _Outptr_ IMFClock** Clock) override
    {
        *Clock = new (std::nothrow) MpSystemClock;
        return *Clock != nullptr ? S_OK : E_OUTOFMEMORY;
    }

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG StartOffset) override
    {
        MpLock Guard(&Lock);

        Base = StartOffset == PRESENTATION_CURRENT_POSITION ? TimeAt(SystemTime) : StartOffset;
        BaseSystem = SystemTime;
        State = MFCLOCK_STATE_RUNNING;
        return S_OK;
    }

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override
    {
        MpLock Guard(&Lock);

        UNREFERENCED_PARAMETER(SystemTime);
        Base = 0;
        State = MFCLOCK_STATE_STOPPED;
        return S_OK;
    }

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override
    {
        MpLock Guard(&Lock);

        if (State != MFCLOCK_STATE_RUNNING)
            return MF_E_INVALIDREQUEST;
        Base = TimeAt(SystemTime);
        State = MFCLOCK_STATE_PAUSED;
        return S_OK;
    }

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override
    {
        MpLock Guard(&Lock);

        if (State != MFCLOCK_STATE_PAUSED)
            return MF_E_INVALIDREQUEST;
        BaseSystem = SystemTime;
        State = MFCLOCK_STATE_RUNNING;
        return S_OK;
    }

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float NewRate) override
    {
        MpLock Guard(&Lock);

        if (NewRate == 0.0f)
            return MF_E_UNSUPPORTED_RATE;

        if (State == MFCLOCK_STATE_RUNNING)
        {
            Base = TimeAt(SystemTime);
            BaseSystem = SystemTime;
        }
        Rate = NewRate;
        return S_OK;
    }

private:
    ~MpSystemTimeSource()
    {
        DeleteCriticalSection(&Lock);
    }

    /* Clock time at a system time, with the lock held */
    LONGLONG
    TimeAt(
        _In_ MFTIME SystemTime) const
    {
        if (State == MFCLOCK_STATE_RUNNING)
            return Base + static_cast<LONGLONG>((SystemTime - BaseSystem) * static_cast<double>(Rate));
        if (State == MFCLOCK_STATE_PAUSED)
            return Base;
        return 0;
    }

    LONG RefCount;
    CRITICAL_SECTION Lock;
    MFCLOCK_STATE State;
    LONGLONG Base;
    MFTIME BaseSystem;
    float Rate;
};

RX_IMPLEMENT_REFCOUNT(MpSystemTimeSource)

HRESULT
STDMETHODCALLTYPE
MpSystemTimeSource::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFClock) ||
        IsEqualIID(riid, IID_IMFPresentationTimeSource))
    {
        *ppvObject = static_cast<IMFPresentationTimeSource*>(this);
    }
    else if (IsEqualIID(riid, IID_IMFClockStateSink))
    {
        *ppvObject = static_cast<IMFClockStateSink*>(this);
    }
    else
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDAPI
MFCreateSystemTimeSource(
    _Outptr_ IMFPresentationTimeSource** ppSystemTimeSource)
{
    if (ppSystemTimeSource == nullptr)
        return E_POINTER;

    *ppSystemTimeSource = new (std::nothrow) MpSystemTimeSource;
    return *ppSystemTimeSource != nullptr ? S_OK : E_OUTOFMEMORY;
}
