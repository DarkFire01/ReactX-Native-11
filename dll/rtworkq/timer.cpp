/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Scheduled and waiting work items and periodic callbacks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "rtworkq.hpp"

/* The high byte of a key tells a scheduled item from a waiting one, as on Windows */
#define RQ_KEY_SCHEDULED        0x8000000000000000ULL
#define RQ_KEY_WAITING          0x8200000000000000ULL

/* How often periodic callbacks run, in milliseconds */
#define RQ_PERIODIC_INTERVAL    10

typedef struct _RQ_TIMED
{
    LIST_ENTRY Link;
    RTWQWORKITEM_KEY Key;
    PTP_TIMER Timer;
    PTP_WAIT Wait;
    IRtwqAsyncResult* Result;
    DWORD QueueId;
    LONG Priority;
} RQ_TIMED, *PRQ_TIMED;

typedef struct _RQ_PERIODIC
{
    LIST_ENTRY Link;
    DWORD Key;
    RTWQPERIODICCALLBACK Callback;
    IUnknown* Context;
    BOOLEAN Removed;
} RQ_PERIODIC, *PRQ_PERIODIC;

static SRWLOCK RqTimedLock = SRWLOCK_INIT;
static LIST_ENTRY RqTimedItems = { &RqTimedItems, &RqTimedItems };
static ULONGLONG RqNextKey = 1;

/* Recursive, so a periodic callback can remove itself */
static INIT_ONCE RqPeriodicOnce = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION RqPeriodicLock;
static LIST_ENTRY RqPeriodicItems = { &RqPeriodicItems, &RqPeriodicItems };
static PTP_TIMER RqPeriodicTimer;
static DWORD RqNextPeriodicKey = 1;
static BOOLEAN RqPeriodicDispatching;

static
BOOL
CALLBACK
RqInitializePeriodic(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID* Context)
{
    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    InitializeCriticalSection(&RqPeriodicLock);
    return TRUE;
}

static
VOID
RqEnterPeriodic(VOID)
{
    InitOnceExecuteOnce(&RqPeriodicOnce, RqInitializePeriodic, nullptr, nullptr);
    EnterCriticalSection(&RqPeriodicLock);
}

/* Takes an item out of the table; whoever gets it owns its cleanup */
static
BOOLEAN
RqClaimTimed(
    _In_ PRQ_TIMED Timed)
{
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;

    AcquireSRWLockExclusive(&RqTimedLock);
    for (Entry = RqTimedItems.Flink; Entry != &RqTimedItems; Entry = Entry->Flink)
    {
        if (Entry == &Timed->Link)
        {
            RqRemoveEntry(Entry);
            Found = TRUE;
            break;
        }
    }
    ReleaseSRWLockExclusive(&RqTimedLock);
    return Found;
}

/* Hands the result to the queue its callback named; a queue gone since then drops it */
static
VOID
RqDispatchTimed(
    _In_ PRQ_TIMED Timed)
{
    RqQueue* Queue;

    if (SUCCEEDED(RqLookupQueue(Timed->QueueId, &Queue)))
    {
        Queue->PutResult(Timed->Result, Timed->Priority);
        Queue->Release();
    }
}

static
VOID
RqFreeTimed(
    _In_ PRQ_TIMED Timed)
{
    Timed->Result->Release();
    HeapFree(GetProcessHeap(), 0, Timed);
}

static
VOID
CALLBACK
RqTimerFired(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_TIMER Timer)
{
    PRQ_TIMED Timed = static_cast<PRQ_TIMED>(Context);

    UNREFERENCED_PARAMETER(Instance);

    if (!RqClaimTimed(Timed))
        return;

    RqDispatchTimed(Timed);
    CloseThreadpoolTimer(Timer);
    RqFreeTimed(Timed);
}

static
VOID
CALLBACK
RqWaitFired(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_WAIT Wait,
    _In_ TP_WAIT_RESULT WaitResult)
{
    PRQ_TIMED Timed = static_cast<PRQ_TIMED>(Context);

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(WaitResult);

    if (!RqClaimTimed(Timed))
        return;

    Timed->Result->SetStatus(S_OK);
    RqDispatchTimed(Timed);
    CloseThreadpoolWait(Wait);
    RqFreeTimed(Timed);
}

/* Checks the queue the callback of a result names and makes the table entry for it */
static
HRESULT
RqCreateTimed(
    _In_ IRtwqAsyncResult* Result,
    _In_ LONG Priority,
    _Outptr_ PRQ_TIMED* Timed)
{
    PRQ_TIMED Created;
    RqQueue* Queue;
    DWORD QueueId;
    HRESULT hr;

    *Timed = nullptr;
    hr = RqCallbackQueue(Result, TRUE, &QueueId);
    if (FAILED(hr))
        return hr;

    hr = RqLookupQueue(QueueId, &Queue);
    if (FAILED(hr))
        return hr;
    Queue->Release();

    Created = static_cast<PRQ_TIMED>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Created)));
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Result->AddRef();
    Created->Result = Result;
    Created->QueueId = QueueId;
    Created->Priority = Priority;
    RqInitList(&Created->Link);
    *Timed = Created;
    return S_OK;
}

/*
 * Enters the item and arms its timer or wait under the table lock, so neither a cancel nor the callback sees it
 * half made. Only a caller that asked for a key uses up a number, as on Windows.
 */
static
RTWQWORKITEM_KEY
RqAddTimed(
    _In_ PRQ_TIMED Timed,
    _In_ ULONGLONG Kind,
    _In_opt_ PFILETIME DueTime,
    _In_opt_ HANDLE Handle,
    _In_ BOOLEAN WantKey)
{
    RTWQWORKITEM_KEY Key = 0;

    AcquireSRWLockExclusive(&RqTimedLock);
    if (WantKey)
        Key = Kind | RqNextKey++;
    Timed->Key = Key;
    RqInsertBefore(&RqTimedItems, &Timed->Link);
    if (Timed->Timer != nullptr)
        SetThreadpoolTimer(Timed->Timer, DueTime, 0, 0);
    else
        SetThreadpoolWait(Timed->Wait, Handle, nullptr);
    ReleaseSRWLockExclusive(&RqTimedLock);
    return Key;
}

STDAPI
RtwqScheduleWorkItem(
    IRtwqAsyncResult* result,
    INT64 Timeout,
    _Out_opt_ RTWQWORKITEM_KEY* key)
{
    RTWQWORKITEM_KEY Key;
    ULARGE_INTEGER Due;
    FILETIME DueTime;
    PRQ_TIMED Timed;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (result == nullptr)
        return E_POINTER;

    hr = RqCreateTimed(result, 0, &Timed);
    if (FAILED(hr))
        return hr;

    Timed->Timer = CreateThreadpoolTimer(RqTimerFired, Timed, nullptr);
    if (Timed->Timer == nullptr)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        RqFreeTimed(Timed);
        return hr;
    }

    /* Either sign of the timeout counts as milliseconds from now */
    Due.QuadPart = static_cast<ULONGLONG>(-((Timeout < 0 ? -Timeout : Timeout) * 10000));
    DueTime.dwLowDateTime = Due.LowPart;
    DueTime.dwHighDateTime = Due.HighPart;
    Key = RqAddTimed(Timed, RQ_KEY_SCHEDULED, &DueTime, nullptr, key != nullptr);
    if (key != nullptr)
        *key = Key;
    return S_OK;
}

STDAPI
RtwqPutWaitingWorkItem(
    HANDLE hEvent,
    LONG lPriority,
    _In_ IRtwqAsyncResult* result,
    _Out_opt_ RTWQWORKITEM_KEY* key)
{
    RTWQWORKITEM_KEY Key;
    PRQ_TIMED Timed;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (result == nullptr)
        return E_POINTER;

    hr = RqCreateTimed(result, lPriority, &Timed);
    if (FAILED(hr))
        return hr;

    Timed->Wait = CreateThreadpoolWait(RqWaitFired, Timed, nullptr);
    if (Timed->Wait == nullptr)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        RqFreeTimed(Timed);
        return hr;
    }

    /* A NULL handle never signals, so the item waits until it is canceled */
    Key = RqAddTimed(Timed, RQ_KEY_WAITING, nullptr, hEvent, key != nullptr);
    if (key != nullptr)
        *key = Key;
    return S_OK;
}

/* Stops the timer or wait of an item the caller claimed; a waiting item still reaches its callback */
static
VOID
RqCancelTimed(
    _In_ PRQ_TIMED Timed,
    _In_ BOOLEAN Dispatch)
{
    if (Timed->Timer != nullptr)
    {
        SetThreadpoolTimer(Timed->Timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(Timed->Timer, TRUE);
        CloseThreadpoolTimer(Timed->Timer);
    }
    else
    {
        SetThreadpoolWait(Timed->Wait, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(Timed->Wait, TRUE);
        CloseThreadpoolWait(Timed->Wait);
        if (Dispatch)
        {
            Timed->Result->SetStatus(RTWQ_E_OPERATION_CANCELLED);
            RqDispatchTimed(Timed);
        }
    }
    RqFreeTimed(Timed);
}

STDAPI
RtwqCancelWorkItem(
    RTWQWORKITEM_KEY Key)
{
    PLIST_ENTRY Entry;
    PRQ_TIMED Timed = nullptr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (Key == 0)
        return RTWQ_E_NOT_FOUND;

    AcquireSRWLockExclusive(&RqTimedLock);
    for (Entry = RqTimedItems.Flink; Entry != &RqTimedItems; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RQ_TIMED, Link)->Key == Key)
        {
            Timed = CONTAINING_RECORD(Entry, RQ_TIMED, Link);
            RqRemoveEntry(Entry);
            break;
        }
    }
    ReleaseSRWLockExclusive(&RqTimedLock);

    if (Timed == nullptr)
        return RTWQ_E_NOT_FOUND;

    RqCancelTimed(Timed, TRUE);
    return S_OK;
}

static
VOID
CALLBACK
RqPeriodicFired(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_TIMER Timer)
{
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PRQ_PERIODIC Periodic;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Timer);

    /* Holding the lock while calling out keeps a removed callback from running afterwards */
    RqEnterPeriodic();
    RqPeriodicDispatching = TRUE;
    for (Entry = RqPeriodicItems.Flink; Entry != &RqPeriodicItems; Entry = Entry->Flink)
    {
        Periodic = CONTAINING_RECORD(Entry, RQ_PERIODIC, Link);
        if (!Periodic->Removed)
            Periodic->Callback(Periodic->Context);
    }
    RqPeriodicDispatching = FALSE;

    for (Entry = RqPeriodicItems.Flink; Entry != &RqPeriodicItems; Entry = Next)
    {
        Next = Entry->Flink;
        Periodic = CONTAINING_RECORD(Entry, RQ_PERIODIC, Link);
        if (!Periodic->Removed)
            continue;
        RqRemoveEntry(Entry);
        if (Periodic->Context != nullptr)
            Periodic->Context->Release();
        HeapFree(GetProcessHeap(), 0, Periodic);
    }
    LeaveCriticalSection(&RqPeriodicLock);
}

STDAPI
RtwqAddPeriodicCallback(
    RTWQPERIODICCALLBACK Callback,
    IUnknown* context,
    _Out_opt_ DWORD* key)
{
    PRQ_PERIODIC Periodic;
    FILETIME Due;
    LONGLONG Relative;
    HRESULT hr = S_OK;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (Callback == nullptr)
        return E_POINTER;

    Periodic = static_cast<PRQ_PERIODIC>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Periodic)));
    if (Periodic == nullptr)
        return E_OUTOFMEMORY;

    Periodic->Callback = Callback;
    Periodic->Context = context;
    if (context != nullptr)
        context->AddRef();

    RqEnterPeriodic();
    if (RqPeriodicTimer == nullptr)
    {
        RqPeriodicTimer = CreateThreadpoolTimer(RqPeriodicFired, nullptr, nullptr);
        if (RqPeriodicTimer == nullptr)
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
        else
        {
            Relative = -RQ_PERIODIC_INTERVAL * 10000LL;
            Due.dwLowDateTime = static_cast<DWORD>(Relative);
            Due.dwHighDateTime = static_cast<DWORD>(Relative >> 32);
            SetThreadpoolTimer(RqPeriodicTimer, &Due, RQ_PERIODIC_INTERVAL, 0);
        }
    }

    if (SUCCEEDED(hr))
    {
        Periodic->Key = RqNextPeriodicKey++;
        RqInsertBefore(&RqPeriodicItems, &Periodic->Link);
        if (key != nullptr)
            *key = Periodic->Key;
    }
    LeaveCriticalSection(&RqPeriodicLock);

    if (FAILED(hr))
    {
        if (context != nullptr)
            context->Release();
        HeapFree(GetProcessHeap(), 0, Periodic);
    }
    return hr;
}

STDAPI
RtwqRemovePeriodicCallback(
    DWORD dwKey)
{
    PLIST_ENTRY Entry;
    PRQ_PERIODIC Periodic;
    PRQ_PERIODIC Found = nullptr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;

    RqEnterPeriodic();
    for (Entry = RqPeriodicItems.Flink; Entry != &RqPeriodicItems; Entry = Entry->Flink)
    {
        Periodic = CONTAINING_RECORD(Entry, RQ_PERIODIC, Link);
        if (Periodic->Key == dwKey && !Periodic->Removed)
        {
            Found = Periodic;
            break;
        }
    }

    /* Removing from inside a callback leaves the entry for the dispatcher to free */
    if (Found != nullptr)
    {
        if (RqPeriodicDispatching)
        {
            Found->Removed = TRUE;
            Found = nullptr;
        }
        else
        {
            RqRemoveEntry(&Found->Link);
        }
        LeaveCriticalSection(&RqPeriodicLock);
        if (Found != nullptr)
        {
            if (Found->Context != nullptr)
                Found->Context->Release();
            HeapFree(GetProcessHeap(), 0, Found);
        }
        return S_OK;
    }

    LeaveCriticalSection(&RqPeriodicLock);
    return RTWQ_E_NOT_FOUND;
}

VOID
RqShutdownTimers(VOID)
{
    LIST_ENTRY Timed;
    LIST_ENTRY Periodic;
    PLIST_ENTRY Entry;
    PTP_TIMER Timer;
    PRQ_PERIODIC Item;

    /* Items still pending at shutdown never reach their callbacks */
    RqInitList(&Timed);
    AcquireSRWLockExclusive(&RqTimedLock);
    if (!RqIsListEmpty(&RqTimedItems))
    {
        Timed = RqTimedItems;
        Timed.Flink->Blink = &Timed;
        Timed.Blink->Flink = &Timed;
        RqInitList(&RqTimedItems);
    }
    ReleaseSRWLockExclusive(&RqTimedLock);

    while (!RqIsListEmpty(&Timed))
    {
        Entry = Timed.Flink;
        RqRemoveEntry(Entry);
        RqCancelTimed(CONTAINING_RECORD(Entry, RQ_TIMED, Link), FALSE);
    }

    RqInitList(&Periodic);
    RqEnterPeriodic();
    Timer = RqPeriodicTimer;
    RqPeriodicTimer = nullptr;
    if (!RqIsListEmpty(&RqPeriodicItems))
    {
        Periodic = RqPeriodicItems;
        Periodic.Flink->Blink = &Periodic;
        Periodic.Blink->Flink = &Periodic;
        RqInitList(&RqPeriodicItems);
    }
    LeaveCriticalSection(&RqPeriodicLock);

    if (Timer != nullptr)
    {
        SetThreadpoolTimer(Timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(Timer, TRUE);
        CloseThreadpoolTimer(Timer);
    }

    while (!RqIsListEmpty(&Periodic))
    {
        Entry = Periodic.Flink;
        RqRemoveEntry(Entry);
        Item = CONTAINING_RECORD(Entry, RQ_PERIODIC, Link);
        if (Item->Context != nullptr)
            Item->Context->Release();
        HeapFree(GetProcessHeap(), 0, Item);
    }
}
