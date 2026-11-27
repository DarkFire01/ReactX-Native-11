/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MF work queue exports, which Windows builds on rtworkq
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* How often the platform timer ticks, in milliseconds */
#define MP_TIMER_PERIODICITY    10

/*
 * Windows mfplat takes the one platform event sink of rtworkq when it loads,
 * so a second RtwqRegisterPlatformEvents sees E_UNEXPECTED either way.
 */
class MpPlatformSink final : public IRtwqPlatformEvents
{
public:
    MpPlatformSink() : Registered(FALSE)
    {
        Registered = SUCCEEDED(RtwqRegisterPlatformEvents(this));
    }

    ~MpPlatformSink()
    {
        if (Registered)
            RtwqUnregisterPlatformEvents(this);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IRtwqPlatformEvents)))
        {
            *ppvObject = static_cast<IRtwqPlatformEvents*>(this);
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    /* Lives as long as the module */
    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return 2;
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return 1;
    }

    STDMETHODIMP
    InitializationComplete(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    ShutdownStart(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    ShutdownComplete(VOID) override
    {
        return S_OK;
    }

private:
    BOOLEAN Registered;
};

static MpPlatformSink MpSink;

HRESULT
MpCreateAsyncResult(
    _In_opt_ IUnknown* Object,
    _In_opt_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State,
    _Outptr_ IMFAsyncResult** Result)
{
    return RtwqCreateAsyncResult(Object, reinterpret_cast<IRtwqAsyncCallback*>(Callback), State,
                                 reinterpret_cast<IRtwqAsyncResult**>(Result));
}

STDAPI
MFAllocateWorkQueue(
    _Out_ DWORD* pdwWorkQueue)
{
    return RtwqAllocateWorkQueue(RTWQ_STANDARD_WORKQUEUE, pdwWorkQueue);
}

/* Wraps a callback and its state in a new result and puts it on a queue */
static
HRESULT
MpPutCallback(
    _In_ DWORD Queue,
    _In_ LONG Priority,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    IMFAsyncResult* Result;
    HRESULT hr;

    hr = MpCreateAsyncResult(nullptr, Callback, State, &Result);
    if (FAILED(hr))
        return hr;

    hr = RtwqPutWorkItem(Queue, Priority, reinterpret_cast<IRtwqAsyncResult*>(Result));
    Result->Release();
    return hr;
}

STDAPI
MFPutWorkItem(
    DWORD dwQueue,
    IMFAsyncCallback* pCallback,
    IUnknown* pState)
{
    return MpPutCallback(dwQueue, 0, pCallback, pState);
}

STDAPI
MFPutWorkItem2(
    DWORD dwQueue,
    LONG Priority,
    _In_ IMFAsyncCallback* pCallback,
    _In_opt_ IUnknown* pState)
{
    return MpPutCallback(dwQueue, Priority, pCallback, pState);
}

STDAPI
MFPutWorkItemEx(
    DWORD dwQueue,
    IMFAsyncResult* pResult)
{
    return RtwqPutWorkItem(dwQueue, 0, reinterpret_cast<IRtwqAsyncResult*>(pResult));
}

STDAPI
MFPutWorkItemEx2(
    DWORD dwQueue,
    LONG Priority,
    _In_ IMFAsyncResult* pResult)
{
    return RtwqPutWorkItem(dwQueue, Priority, reinterpret_cast<IRtwqAsyncResult*>(pResult));
}

STDAPI
MFScheduleWorkItem(
    IMFAsyncCallback* pCallback,
    IUnknown* pState,
    INT64 Timeout,
    _Out_opt_ MFWORKITEM_KEY* pKey)
{
    IMFAsyncResult* Result;
    HRESULT hr;

    hr = MpCreateAsyncResult(nullptr, pCallback, pState, &Result);
    if (FAILED(hr))
        return hr;

    hr = RtwqScheduleWorkItem(reinterpret_cast<IRtwqAsyncResult*>(Result), Timeout, pKey);
    Result->Release();
    return hr;
}

STDAPI
MFBeginRegisterWorkQueueWithMMCSS(
    DWORD dwWorkQueueId,
    _In_ LPCWSTR wszClass,
    DWORD dwTaskId,
    _In_ IMFAsyncCallback* pDoneCallback,
    _In_ IUnknown* pDoneState)
{
    return RtwqBeginRegisterWorkQueueWithMMCSS(dwWorkQueueId, wszClass, dwTaskId, 0,
                                               reinterpret_cast<IRtwqAsyncCallback*>(pDoneCallback), pDoneState);
}

STDAPI
MFGetTimerPeriodicity(
    _Out_ DWORD* Periodicity)
{
    HRESULT hr;

    /* Windows asks rtworkq about a queue only to learn whether the platform runs */
    hr = RtwqGetWorkQueueMMCSSPriority(MFASYNC_CALLBACK_QUEUE_UNDEFINED, nullptr);
    if (hr == MF_E_SHUTDOWN)
        return hr;
    if (Periodicity == nullptr)
        return E_POINTER;

    *Periodicity = MP_TIMER_PERIODICITY;
    return S_OK;
}
