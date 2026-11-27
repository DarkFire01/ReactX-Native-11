/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Platform startup and shutdown, the queue table and platform events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "rtworkq.hpp"

extern const WCHAR RxTraceModule[] = L"rtworkq";

/* What RtwqGetPlatform hands out and the rest of the module keeps */
typedef struct _RQ_PLATFORM
{
    SRWLOCK Lock;
    LONG StartupCount;
    BOOLEAN Started;
    BOOLEAN CleanShutdown;
    BOOLEAN Pinned;
    LONG LockCount;

    /* Private queues by the high word of their identifier */
    RqQueue** Slots;
    ULONG SlotCount;

    /* The low word of the next private identifier, which survives a restart */
    ULONG NextSerial;

    RqQueue* Standard;
    RqQueue* Multithreaded;
    RqQueue* LongFunction;

    IRtwqPlatformEvents* Events;
} RQ_PLATFORM;

static RQ_PLATFORM RqPlatform = { SRWLOCK_INIT, 0, FALSE, FALSE, FALSE, 0, nullptr, 0, 1 };

LIST_ENTRY RqSharedQueues = { &RqSharedQueues, &RqSharedQueues };

VOID
RqLockPlatformState(VOID)
{
    AcquireSRWLockExclusive(&RqPlatform.Lock);
}

VOID
RqUnlockPlatformState(VOID)
{
    ReleaseSRWLockExclusive(&RqPlatform.Lock);
}

BOOLEAN
RqIsStarted(VOID)
{
    BOOLEAN Started;

    AcquireSRWLockShared(&RqPlatform.Lock);
    Started = RqPlatform.Started;
    ReleaseSRWLockShared(&RqPlatform.Lock);
    return Started;
}

/* The queue behind an identifier, under the platform lock */
static
RqQueue*
RqFindQueue(
    _In_ DWORD QueueId)
{
    ULONG Slot;

    if ((QueueId & RQ_QUEUE_PRIVATE_MASK) == 0)
    {
        if (QueueId == RQ_QUEUE_MULTITHREADED)
            return RqPlatform.Multithreaded;
        if (QueueId == RQ_QUEUE_LONG_FUNCTION)
            return RqPlatform.LongFunction;
        return RqPlatform.Standard;
    }

    Slot = QueueId >> 16;
    if (Slot >= RqPlatform.SlotCount || RqPlatform.Slots[Slot] == nullptr || RqPlatform.Slots[Slot]->Id != QueueId)
        return nullptr;
    return RqPlatform.Slots[Slot];
}

HRESULT
RqLookupQueue(
    _In_ DWORD QueueId,
    _Outptr_ RqQueue** Queue)
{
    RqQueue* Found;

    *Queue = nullptr;
    AcquireSRWLockShared(&RqPlatform.Lock);
    if (!RqPlatform.Started)
    {
        ReleaseSRWLockShared(&RqPlatform.Lock);
        return RTWQ_E_SHUTDOWN;
    }

    Found = RqFindQueue(QueueId);
    if (Found != nullptr)
        Found->AddRef();
    ReleaseSRWLockShared(&RqPlatform.Lock);

    if (Found == nullptr)
        return RTWQ_E_INVALID_WORKQUEUE;
    *Queue = Found;
    return S_OK;
}

HRESULT
RqInsertQueue(
    _In_ RqQueue* Queue,
    _Out_ DWORD* QueueId)
{
    RqQueue** Grown;
    ULONG Slot;
    ULONG Count;

    RqLockPlatformState();
    if (!RqPlatform.Started)
    {
        RqUnlockPlatformState();
        return RTWQ_E_SHUTDOWN;
    }

    for (Slot = RQ_FIRST_PRIVATE_SLOT; Slot < RqPlatform.SlotCount; Slot++)
    {
        if (RqPlatform.Slots[Slot] == nullptr)
            break;
    }

    if (Slot >= 0xFFFF)
    {
        RqUnlockPlatformState();
        return E_OUTOFMEMORY;
    }

    if (Slot >= RqPlatform.SlotCount)
    {
        Count = RqPlatform.SlotCount == 0 ? 32 : RqPlatform.SlotCount * 2;
        if (RqPlatform.Slots == nullptr)
            Grown = static_cast<RqQueue**>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*Grown)));
        else
            Grown = static_cast<RqQueue**>(HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, RqPlatform.Slots,
                                                       Count * sizeof(*Grown)));
        if (Grown == nullptr)
        {
            RqUnlockPlatformState();
            return E_OUTOFMEMORY;
        }
        RqPlatform.Slots = Grown;
        RqPlatform.SlotCount = Count;
    }

    Queue->Id = (Slot << 16) | (RqPlatform.NextSerial & 0xFFFF);
    Queue->LockCount = 1;
    RqPlatform.NextSerial++;
    RqPlatform.Slots[Slot] = Queue;
    *QueueId = Queue->Id;
    RqUnlockPlatformState();
    return S_OK;
}

HRESULT
RqCallbackQueue(
    _In_ IRtwqAsyncResult* Result,
    _In_ BOOLEAN RejectSpecial,
    _Out_ DWORD* QueueId)
{
    IRtwqAsyncCallback* Callback = static_cast<RTWQASYNCRESULT*>(Result)->pCallback;
    DWORD Flags = 0;
    DWORD Queue = RQ_QUEUE_STANDARD;

    /* A callback that cannot say where it runs, or succeeds without saying, goes to the standard queue */
    *QueueId = RQ_QUEUE_STANDARD;
    if (Callback != nullptr && SUCCEEDED(Callback->GetParameters(&Flags, &Queue)))
        *QueueId = Queue;

    if (RejectSpecial && (*QueueId == RQ_QUEUE_IO || *QueueId == RQ_QUEUE_TIMER))
        return RTWQ_E_INVALID_WORKQUEUE;
    return S_OK;
}

VOID
RqGetPlatformQueues(
    _Outptr_result_maybenull_ RqQueue** Standard,
    _Outptr_result_maybenull_ RqQueue** Multithreaded)
{
    AcquireSRWLockShared(&RqPlatform.Lock);
    *Standard = RqPlatform.Standard;
    *Multithreaded = RqPlatform.Multithreaded;
    if (*Standard != nullptr)
        (*Standard)->AddRef();
    if (*Multithreaded != nullptr)
        (*Multithreaded)->AddRef();
    ReleaseSRWLockShared(&RqPlatform.Lock);
}

/* Takes a reference on the registered platform events, if any */
static
IRtwqPlatformEvents*
RqGetEvents(VOID)
{
    IRtwqPlatformEvents* Events;

    AcquireSRWLockShared(&RqPlatform.Lock);
    Events = RqPlatform.Events;
    if (Events != nullptr)
        Events->AddRef();
    ReleaseSRWLockShared(&RqPlatform.Lock);
    return Events;
}

STDAPI
RtwqStartup()
{
    RqQueue* Standard = nullptr;
    RqQueue* Multithreaded = nullptr;
    RqQueue* LongFunction = nullptr;
    IRtwqPlatformEvents* Events;
    HMODULE Self;
    HRESULT hr;

    RqLockPlatformState();
    if (RqPlatform.StartupCount > 0)
    {
        RqPlatform.StartupCount++;
        RqUnlockPlatformState();
        return S_OK;
    }

    hr = RqQueue::Create(RqQueueKind::Standard, nullptr, &Standard);
    if (SUCCEEDED(hr))
        hr = RqQueue::Create(RqQueueKind::Multithreaded, nullptr, &Multithreaded);
    if (SUCCEEDED(hr))
        hr = RqQueue::Create(RqQueueKind::Multithreaded, nullptr, &LongFunction);
    if (FAILED(hr))
    {
        RqUnlockPlatformState();
        if (Standard != nullptr)
            Standard->Release();
        if (Multithreaded != nullptr)
            Multithreaded->Release();
        return hr;
    }

    /* Worker threads may outlive the last FreeLibrary, so the module stays */
    if (!RqPlatform.Pinned)
    {
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&RtwqStartup), &Self);
        RqPlatform.Pinned = TRUE;
    }

    LongFunction->SetLongRunning(TRUE);
    Standard->Id = RQ_QUEUE_STANDARD;
    Multithreaded->Id = RQ_QUEUE_MULTITHREADED;
    LongFunction->Id = RQ_QUEUE_LONG_FUNCTION;
    RqPlatform.Standard = Standard;
    RqPlatform.Multithreaded = Multithreaded;
    RqPlatform.LongFunction = LongFunction;
    RqPlatform.StartupCount = 1;
    RqPlatform.Started = TRUE;
    RqUnlockPlatformState();

    RX_TRACE(L"platform started");
    Events = RqGetEvents();
    if (Events != nullptr)
    {
        Events->InitializationComplete();
        Events->Release();
    }
    return S_OK;
}

STDAPI
RtwqShutdown()
{
    IRtwqPlatformEvents* Events;
    RqQueue** Slots;
    RqQueue* Platform[3];
    ULONG SlotCount;
    ULONG Index;

    RqLockPlatformState();
    if (RqPlatform.StartupCount == 0)
    {
        RqUnlockPlatformState();
        return S_OK;
    }
    if (--RqPlatform.StartupCount > 0)
    {
        RqUnlockPlatformState();
        return S_OK;
    }
    RqUnlockPlatformState();

    Events = RqGetEvents();
    if (Events != nullptr)
        Events->ShutdownStart();

    /* Every queue leaves the table at once, then the table references go outside the lock */
    RqLockPlatformState();
    RqPlatform.Started = FALSE;
    Slots = RqPlatform.Slots;
    SlotCount = RqPlatform.SlotCount;
    RqPlatform.Slots = nullptr;
    RqPlatform.SlotCount = 0;
    Platform[0] = RqPlatform.Standard;
    Platform[1] = RqPlatform.Multithreaded;
    Platform[2] = RqPlatform.LongFunction;
    RqPlatform.Standard = nullptr;
    RqPlatform.Multithreaded = nullptr;
    RqPlatform.LongFunction = nullptr;
    RqInitList(&RqSharedQueues);
    RqUnlockPlatformState();

    RqShutdownTimers();
    RqResetPlatformMmcss();

    for (Index = 0; Index < SlotCount; Index++)
    {
        if (Slots[Index] != nullptr)
            Slots[Index]->Release();
    }
    if (Slots != nullptr)
        HeapFree(GetProcessHeap(), 0, Slots);
    for (Index = 0; Index < ARRAYSIZE(Platform); Index++)
    {
        if (Platform[Index] != nullptr)
            Platform[Index]->Release();
    }

    RX_TRACE(L"platform shut down");
    if (Events != nullptr)
    {
        Events->ShutdownComplete();
        Events->Release();
    }
    return S_OK;
}

STDAPI
RtwqLockPlatform()
{
    InterlockedIncrement(&RqPlatform.LockCount);
    return S_OK;
}

STDAPI
RtwqUnlockPlatform()
{
    /* Windows ignores an unlock without a lock */
    if (InterlockedDecrement(&RqPlatform.LockCount) < 0)
        InterlockedIncrement(&RqPlatform.LockCount);
    return S_OK;
}

STDAPI
RtwqLockWorkQueue(
    _In_ DWORD workQueueId)
{
    RqQueue* Queue;

    RqLockPlatformState();
    if (!RqPlatform.Started)
    {
        RqUnlockPlatformState();
        return RTWQ_E_SHUTDOWN;
    }

    Queue = RqFindQueue(workQueueId);
    if (Queue != nullptr && (workQueueId & RQ_QUEUE_PRIVATE_MASK) != 0)
        Queue->LockCount++;
    RqUnlockPlatformState();
    return Queue != nullptr ? S_OK : RTWQ_E_INVALID_WORKQUEUE;
}

STDAPI
RtwqUnlockWorkQueue(
    _In_ DWORD workQueueId)
{
    RqQueue* Queue;
    RqQueue* Removed = nullptr;

    RqLockPlatformState();
    if (!RqPlatform.Started)
    {
        RqUnlockPlatformState();
        return RTWQ_E_SHUTDOWN;
    }

    Queue = RqFindQueue(workQueueId);
    if (Queue != nullptr && (workQueueId & RQ_QUEUE_PRIVATE_MASK) != 0 && --Queue->LockCount == 0)
    {
        RqPlatform.Slots[workQueueId >> 16] = nullptr;
        if (Queue->Shared)
            RqRemoveEntry(&Queue->SharedLink);
        Removed = Queue;
    }
    RqUnlockPlatformState();

    if (Removed != nullptr)
        Removed->Release();
    return Queue != nullptr ? S_OK : RTWQ_E_INVALID_WORKQUEUE;
}

STDAPI
RtwqRegisterPlatformEvents(
    _In_ IRtwqPlatformEvents* platformEvents)
{
    HRESULT hr = S_OK;

    if (platformEvents == nullptr)
        return E_POINTER;

    /* One sink at a time, which on Windows mfplat.dll takes when it loads */
    RqLockPlatformState();
    if (RqPlatform.Events != nullptr)
    {
        hr = E_UNEXPECTED;
    }
    else
    {
        platformEvents->AddRef();
        RqPlatform.Events = platformEvents;
    }
    RqUnlockPlatformState();
    return hr;
}

STDAPI
RtwqUnregisterPlatformEvents(
    _In_ IRtwqPlatformEvents* platformEvents)
{
    IRtwqPlatformEvents* Old = nullptr;
    HRESULT hr = S_OK;

    if (platformEvents == nullptr)
        return E_POINTER;

    RqLockPlatformState();
    if (RqPlatform.Events != platformEvents)
    {
        hr = E_INVALIDARG;
    }
    else
    {
        Old = RqPlatform.Events;
        RqPlatform.Events = nullptr;
    }
    RqUnlockPlatformState();

    if (Old != nullptr)
        Old->Release();
    return hr;
}

EXTERN_C
PVOID
WINAPI
RtwqGetPlatform(VOID)
{
    return &RqPlatform;
}

EXTERN_C
LONG
WINAPI
RtwqDebugGetOutstandingRefs(VOID)
{
    return ReadAcquire(&RqPlatform.LockCount);
}

EXTERN_C
VOID
WINAPI
RtwqDebugSetCleanShutdown(VOID)
{
    RqPlatform.CleanShutdown = TRUE;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
