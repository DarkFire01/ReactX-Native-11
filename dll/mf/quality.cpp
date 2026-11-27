/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Standard quality manager and the protected pipeline entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

/* Watches the topology the session runs; ReactX does not drop or degrade anything on its own */
class RxQualityManager final : public IMFQualityManager, public IMFClockStateSink
{
public:
    RxQualityManager()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~RxQualityManager()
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
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFQualityManager))
            *Object = static_cast<IMFQualityManager*>(this);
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
    NotifyTopology(
        _In_opt_ IMFTopology* Topology) override
    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        Current = RxComPtr<IMFTopology>(Topology);
        return S_OK;
    }

    STDMETHODIMP
    NotifyPresentationClock(
        _In_opt_ IMFPresentationClock* NewClock) override
    {
        RxComPtr<IMFPresentationClock> Previous;

        {
            RxMfLock Guard(&Lock);

            if (IsShutdown)
                return MF_E_SHUTDOWN;
            if (NewClock == nullptr)
                return E_POINTER;
            Previous = Clock;
            Clock = RxComPtr<IMFPresentationClock>(NewClock);
        }
        if (Previous.Get() != nullptr)
            Previous->RemoveClockStateSink(this);
        return NewClock->AddClockStateSink(this);
    }

    STDMETHODIMP
    NotifyProcessInput(
        _In_ IMFTopologyNode* Node,
        _In_ long InputIndex,
        _In_ IMFSample* Sample) override
    {
        return Node != nullptr && Sample != nullptr ? S_OK : E_POINTER;
    }

    STDMETHODIMP
    NotifyProcessOutput(
        _In_ IMFTopologyNode* Node,
        _In_ long OutputIndex,
        _In_ IMFSample* Sample) override
    {
        return Node != nullptr && Sample != nullptr ? S_OK : E_POINTER;
    }

    STDMETHODIMP
    NotifyQualityEvent(
        _In_opt_ IUnknown* Object,
        _In_ IMFMediaEvent* Event) override
    {
        return Event != nullptr ? S_OK : E_POINTER;
    }

    STDMETHODIMP
    Shutdown(VOID) override
    {
        RxComPtr<IMFPresentationClock> Previous;

        {
            RxMfLock Guard(&Lock);

            IsShutdown = TRUE;
            Previous = Clock;
            Clock.Reset();
            Current.Reset();
        }
        if (Previous.Get() != nullptr)
            Previous->RemoveClockStateSink(this);
        return S_OK;
    }

    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG Offset) override
    {
        return S_OK;
    }

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override
    {
        return S_OK;
    }

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override
    {
        return S_OK;
    }

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override
    {
        return S_OK;
    }

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float Rate) override
    {
        return S_OK;
    }

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    BOOLEAN IsShutdown = FALSE;
    RxComPtr<IMFTopology> Current;
    RxComPtr<IMFPresentationClock> Clock;
};

HRESULT
WINAPI
MFCreateStandardQualityManager(
    _Outptr_ IMFQualityManager** Manager)
{
    if (Manager == nullptr)
        return E_POINTER;
    *Manager = new (std::nothrow) RxQualityManager();
    return *Manager != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* The protected media path runs in its own process on Windows; ReactX has none */
HRESULT
WINAPI
MFCreatePMPServer(
    _In_ DWORD CreationFlags,
    _Outptr_ IMFPMPServer** Server)
{
    UNREFERENCED_PARAMETER(CreationFlags);

    if (Server == nullptr)
        return E_POINTER;
    *Server = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreatePMPHost(
    _In_opt_ IUnknown* Server,
    _In_ REFIID Riid,
    _COM_Outptr_opt_ void** Host)
{
    UNREFERENCED_PARAMETER(Server);
    UNREFERENCED_PARAMETER(Riid);

    if (Host != nullptr)
        *Host = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

/* The media processor drives a topology without a clock; transcoding apps use the session instead */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateMediaProcessor(
    _COM_Outptr_ IUnknown** Processor)
{
    if (Processor == nullptr)
        return E_POINTER;
    *Processor = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}
