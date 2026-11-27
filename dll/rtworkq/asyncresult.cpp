/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Async results and invoking their callbacks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "rtworkq.hpp"

/* Answered only by the results this module makes, so it can tell them apart */
static const GUID RqIidAsyncResult = { 0xa1bfd2d9, 0x3150, 0x44a0, { 0x9a, 0x70, 0x6f, 0x9d, 0x3e, 0xbc, 0x85, 0xd0 } };

/*
 * Callers cast the result to RTWQASYNCRESULT or MFASYNCRESULT, so the public
 * layout comes first. Windows components also read the object and the state
 * by offset, so those sit where the Windows result keeps them.
 */
class RqAsyncResult final : public RTWQASYNCRESULT
{
public:
    RqAsyncResult(
        _In_opt_ IUnknown* Object,
        _In_opt_ IRtwqAsyncCallback* Callback,
        _In_opt_ IUnknown* State) : Spare(nullptr), RefCount(1), Object(Object), State(State), TaskId(0)
    {
        ZeroMemory(&overlapped, sizeof(overlapped));
        pCallback = Callback;
        hrStatusResult = S_OK;
        dwBytesTransferred = 0;
        hEvent = nullptr;
        if (Object != nullptr)
            Object->AddRef();
        if (Callback != nullptr)
            Callback->AddRef();
        if (State != nullptr)
            State->AddRef();
#ifdef _WIN64
        static_assert(FIELD_OFFSET(RqAsyncResult, Object) == 0x50, "object moved");
        static_assert(FIELD_OFFSET(RqAsyncResult, State) == 0x58, "state moved");
#endif
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IRtwqAsyncResult)) ||
            IsEqualIID(riid, RqIidAsyncResult))
        {
            *ppvObject = static_cast<IRtwqAsyncResult*>(this);
            AddRef();
            return S_OK;
        }

        *ppvObject = nullptr;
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
    GetState(
        _Out_ IUnknown** ppunkState) override
    {
        if (ppunkState == nullptr || State == nullptr)
            return E_POINTER;
        State->AddRef();
        *ppunkState = State;
        return S_OK;
    }

    STDMETHODIMP
    GetStatus(VOID) override
    {
        return hrStatusResult;
    }

    STDMETHODIMP
    SetStatus(
        _In_ HRESULT hrStatus) override
    {
        hrStatusResult = hrStatus;
        return S_OK;
    }

    STDMETHODIMP
    GetObject(
        _Out_ IUnknown** ppObject) override
    {
        if (ppObject == nullptr || Object == nullptr)
            return E_POINTER;
        Object->AddRef();
        *ppObject = Object;
        return S_OK;
    }

    STDMETHODIMP_(IUnknown*)
    GetStateNoAddRef(VOID) override
    {
        return State;
    }

    DWORD
    GetTaskId(VOID) const
    {
        return TaskId;
    }

    VOID
    SetTaskId(
        _In_ DWORD Value)
    {
        TaskId = Value;
    }

private:
    ~RqAsyncResult()
    {
        if (Object != nullptr)
            Object->Release();
        if (pCallback != nullptr)
            pCallback->Release();
        if (State != nullptr)
            State->Release();
    }

    PVOID Spare;
    LONG RefCount;
    IUnknown* Object;
    IUnknown* State;
    DWORD TaskId;
};

STDAPI
RtwqCreateAsyncResult(
    _In_ IUnknown* appObject,
    _In_ IRtwqAsyncCallback* callback,
    _In_ IUnknown* appState,
    _Out_ IRtwqAsyncResult** asyncResult)
{
    if (asyncResult == nullptr)
        return E_POINTER;

    *asyncResult = new (std::nothrow) RqAsyncResult(appObject, callback, appState);
    return *asyncResult != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
RqCreateMmcssResult(
    _In_opt_ IRtwqAsyncCallback* Callback,
    _In_opt_ IUnknown* State,
    _Outptr_ IRtwqAsyncResult** Result)
{
    return RtwqCreateAsyncResult(nullptr, Callback, State, Result);
}

/* The result if this module made it, without a reference */
static
RqAsyncResult*
RqOwnResult(
    _In_ IRtwqAsyncResult* Result)
{
    IRtwqAsyncResult* Own;

    if (FAILED(Result->QueryInterface(RqIidAsyncResult, reinterpret_cast<void**>(&Own))))
        return nullptr;
    Own->Release();
    return static_cast<RqAsyncResult*>(Own);
}

VOID
RqSetMmcssTaskId(
    _In_ IRtwqAsyncResult* Result,
    _In_ DWORD TaskId)
{
    RqAsyncResult* Own = RqOwnResult(Result);

    if (Own != nullptr)
        Own->SetTaskId(TaskId);
}

BOOLEAN
RqGetMmcssTaskId(
    _In_ IRtwqAsyncResult* Result,
    _Out_ DWORD* TaskId)
{
    RqAsyncResult* Own = RqOwnResult(Result);

    *TaskId = 0;
    if (Own == nullptr)
        return FALSE;
    *TaskId = Own->GetTaskId();
    return TRUE;
}

STDAPI
RtwqInvokeCallback(
    IRtwqAsyncResult* result)
{
    RqQueue* Queue;
    DWORD QueueId;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (result == nullptr)
        return E_POINTER;

    /* The callback runs on the queue it names, which here may be the I/O or timer queue */
    RqCallbackQueue(result, FALSE, &QueueId);
    hr = RqLookupQueue(QueueId, &Queue);
    if (FAILED(hr))
        return hr;

    hr = Queue->PutResult(result, 0);
    Queue->Release();
    return hr;
}
