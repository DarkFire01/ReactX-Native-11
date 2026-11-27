/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MMCSS classes of work queues and the shared queues of a class
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "rtworkq.hpp"

/* Where MMCSS keeps the task names it accepts */
static const WCHAR RqTasksKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile\\Tasks";

/* Held across a registration that waits for a worker, so two callers cannot make one shared queue twice */
static SRWLOCK RqMmcssLock = SRWLOCK_INIT;

/* Registrations stack: each one past the first answers S_FALSE and needs its own unregister */
static LONG RqPlatformRegistrations;

VOID
RqResetPlatformMmcss(VOID)
{
    AcquireSRWLockExclusive(&RqMmcssLock);
    RqPlatformRegistrations = 0;
    ReleaseSRWLockExclusive(&RqMmcssLock);
}

HRESULT
RqCheckMmcssClass(
    _In_opt_ PCWSTR Class)
{
    WCHAR Path[ARRAYSIZE(RqTasksKey) + RQ_MMCSS_CLASS_LENGTH + 1];
    HKEY Key;

    if (Class == nullptr || Class[0] == UNICODE_NULL || wcslen(Class) >= RQ_MMCSS_CLASS_LENGTH)
        return HRESULT_FROM_WIN32(ERROR_INVALID_TASK_NAME);

    swprintf_s(Path, L"%s\\%s", RqTasksKey, Class);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(ERROR_INVALID_TASK_NAME);
    RegCloseKey(Key);
    return S_OK;
}

/* A worker takes the class its queue is in the first time it wakes after a change */
VOID
RqQueue::ApplyMmcss(
    _Inout_ RQ_WORKER_STATE* State)
{
    WCHAR Class[RQ_MMCSS_CLASS_LENGTH];
    BOOLEAN Registered;
    LONG Generation;
    LONG Priority;
    DWORD TaskId;
    HANDLE Avrt = nullptr;
    HRESULT Status = S_OK;

    if (State->Generation == ReadAcquire(&MmcssGeneration))
        return;

    EnterCriticalSection(&Lock);
    Generation = MmcssGeneration;
    Registered = IsMmcssActive();
    TaskId = MmcssTaskId;
    Priority = MmcssPriority;
    wcscpy_s(Class, MmcssClass);
    LeaveCriticalSection(&Lock);

    if (State->Avrt != nullptr)
    {
        AvRevertMmThreadCharacteristics(State->Avrt);
        State->Avrt = nullptr;
    }

    if (Registered)
    {
        Avrt = AvSetMmThreadCharacteristicsW(Class, &TaskId);
        if (Avrt == nullptr)
            Status = HRESULT_FROM_WIN32(GetLastError());
        else
            AvSetMmThreadPriority(Avrt, static_cast<AVRT_PRIORITY>(Priority < -2 ? -2 : (Priority > 2 ? 2 : Priority)));

        /* The first thread of a queue makes the task, the others join it */
        EnterCriticalSection(&Lock);
        if (Generation == MmcssGeneration)
        {
            MmcssStatus = Status;
            if (Avrt != nullptr && MmcssTaskId == 0)
                MmcssTaskId = TaskId;
        }
        LeaveCriticalSection(&Lock);
    }

    State->Avrt = Avrt;
    State->Generation = Generation;
}

HRESULT
RqRegisterQueueMmcss(
    _In_ RqQueue* Queue,
    _In_ PCWSTR Class,
    _In_ DWORD TaskId,
    _In_ LONG Priority,
    _Out_opt_ DWORD* TaskIdOut)
{
    HRESULT Status;
    HRESULT hr;

    EnterCriticalSection(&Queue->Lock);
    wcsncpy_s(Queue->MmcssClass, Class, _TRUNCATE);
    Queue->MmcssRegistrations = 1;
    Queue->MmcssTaskId = TaskId;
    Queue->MmcssPriority = Priority;
    Queue->MmcssStatus = S_OK;
    Queue->MmcssGeneration++;
    LeaveCriticalSection(&Queue->Lock);

    hr = Queue->RunInternal(nullptr, TRUE);
    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&Queue->Lock);
    Status = Queue->MmcssStatus;
    if (FAILED(Status))
        Queue->MmcssRegistrations = 0;
    if (TaskIdOut != nullptr)
        *TaskIdOut = Queue->MmcssTaskId;
    LeaveCriticalSection(&Queue->Lock);
    return Status;
}

VOID
RqUnregisterQueueMmcss(
    _In_ RqQueue* Queue,
    _In_ BOOLEAN ForgetClass)
{
    EnterCriticalSection(&Queue->Lock);
    Queue->MmcssRegistrations = 0;
    Queue->MmcssTaskId = 0;
    if (ForgetClass)
        Queue->MmcssClass[0] = UNICODE_NULL;
    Queue->MmcssGeneration++;
    LeaveCriticalSection(&Queue->Lock);
}

STDAPI
RtwqRegisterPlatformWithMMCSS(
    _In_ PCWSTR usageClass,
    _Inout_ DWORD* taskId,
    _In_ LONG lPriority)
{
    RqQueue* Standard;
    RqQueue* Multithreaded;
    DWORD Task = 0;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;

    AcquireSRWLockExclusive(&RqMmcssLock);
    if (RqPlatformRegistrations > 0)
    {
        RqPlatformRegistrations++;
        ReleaseSRWLockExclusive(&RqMmcssLock);
        return S_FALSE;
    }

    hr = RqCheckMmcssClass(usageClass);
    if (SUCCEEDED(hr) && taskId == nullptr)
        hr = E_POINTER;
    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&RqMmcssLock);
        return hr;
    }

    /* The standard queue and the multithreaded one share one task */
    RqGetPlatformQueues(&Standard, &Multithreaded);
    if (Standard == nullptr || Multithreaded == nullptr)
    {
        hr = RTWQ_E_SHUTDOWN;
    }
    else
    {
        hr = RqRegisterQueueMmcss(Standard, usageClass, *taskId, lPriority, &Task);
        if (SUCCEEDED(hr))
            hr = RqRegisterQueueMmcss(Multithreaded, usageClass, Task, lPriority, nullptr);
    }
    if (SUCCEEDED(hr))
    {
        *taskId = Task;
        RqPlatformRegistrations = 1;
    }
    ReleaseSRWLockExclusive(&RqMmcssLock);

    if (Standard != nullptr)
        Standard->Release();
    if (Multithreaded != nullptr)
        Multithreaded->Release();
    return hr;
}

STDAPI
RtwqUnregisterPlatformFromMMCSS()
{
    RqQueue* Standard;
    RqQueue* Multithreaded;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;

    AcquireSRWLockExclusive(&RqMmcssLock);
    if (RqPlatformRegistrations == 0 || --RqPlatformRegistrations > 0)
    {
        ReleaseSRWLockExclusive(&RqMmcssLock);
        return S_OK;
    }

    RqGetPlatformQueues(&Standard, &Multithreaded);
    if (Standard != nullptr)
    {
        RqUnregisterQueueMmcss(Standard, TRUE);
        Standard->Release();
    }
    if (Multithreaded != nullptr)
    {
        RqUnregisterQueueMmcss(Multithreaded, TRUE);
        Multithreaded->Release();
    }
    ReleaseSRWLockExclusive(&RqMmcssLock);
    return S_OK;
}

STDAPI
RtwqBeginRegisterWorkQueueWithMMCSS(
    DWORD workQueueId,
    _In_ PCWSTR usageClass,
    DWORD dwTaskId,
    LONG lPriority,
    _In_ IRtwqAsyncCallback* doneCallback,
    _In_ IUnknown* doneState)
{
    IRtwqAsyncResult* Result;
    RqQueue* Queue;
    RqQueue* Root;
    BOOLEAN Registered;
    BOOLEAN ViaSerial;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    /* A serial queue counts its own registrations but moves the threads of its root */
    Root = Queue->Root();
    ViaSerial = Root != Queue;

    hr = RqCreateMmcssResult(doneCallback, doneState, &Result);
    if (FAILED(hr))
    {
        Queue->Release();
        return hr;
    }

    EnterCriticalSection(&Root->Lock);
    Registered = Queue->MmcssRegistrations > 0;
    if (Registered)
        Queue->MmcssRegistrations++;
    LeaveCriticalSection(&Root->Lock);

    /* A queue that already has a class keeps it: the caller hears S_FALSE, and a serial queue's callback S_OK */
    if (Registered)
    {
        RqSetMmcssTaskId(Result, Root->MmcssTaskId);
        Result->SetStatus(ViaSerial ? S_OK : S_FALSE);
        if (doneCallback != nullptr)
            RtwqInvokeCallback(Result);
        hr = S_FALSE;
    }
    else
    {
        hr = RqCheckMmcssClass(usageClass);
        if (SUCCEEDED(hr))
        {
            EnterCriticalSection(&Root->Lock);
            wcsncpy_s(Root->MmcssClass, usageClass, _TRUNCATE);
            Queue->MmcssRegistrations = 1;
            if (ViaSerial)
                Root->MmcssBorrowed++;
            Root->MmcssTaskId = dwTaskId;
            Root->MmcssPriority = lPriority;
            Root->MmcssStatus = S_OK;
            Root->MmcssGeneration++;
            LeaveCriticalSection(&Root->Lock);
            hr = Root->RunInternal(doneCallback != nullptr ? Result : nullptr, FALSE, ViaSerial);
        }
    }

    Result->Release();
    Queue->Release();
    return hr;
}

STDAPI
RtwqBeginUnregisterWorkQueueWithMMCSS(
    DWORD workQueueId,
    _In_ IRtwqAsyncCallback* doneCallback,
    _In_ IUnknown* doneState)
{
    IRtwqAsyncResult* Result;
    RqQueue* Queue;
    RqQueue* Root;
    LONG Remaining;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    hr = RqCreateMmcssResult(doneCallback, doneState, &Result);
    if (SUCCEEDED(hr))
    {
        Root = Queue->Root();
        EnterCriticalSection(&Root->Lock);
        Remaining = Queue->MmcssRegistrations;
        if (Remaining > 0)
        {
            Remaining = --Queue->MmcssRegistrations;
            if (Remaining == 0 && Queue != Root)
                Root->MmcssBorrowed--;
            if (Remaining == 0 && Root->IsMmcssActive())
                Remaining = 1;
        }
        else
        {
            Remaining = -1;
        }
        LeaveCriticalSection(&Root->Lock);

        /* Only the last unregister drops the class; one too many fails, though the callback still runs */
        if (Remaining < 0)
        {
            hr = RTWQ_E_NOT_INITIALIZED;
            Result->SetStatus(hr);
            if (doneCallback != nullptr)
                RtwqInvokeCallback(Result);
        }
        else
        {
            if (Remaining == 0)
                RqUnregisterQueueMmcss(Root, TRUE);
            hr = Root->RunInternal(doneCallback != nullptr ? Result : nullptr, FALSE);
        }
        Result->Release();
    }
    Queue->Release();
    return hr;
}

STDAPI
RtwqEndRegisterWorkQueueWithMMCSS(
    _In_ IRtwqAsyncResult* result,
    _Out_ DWORD* taskId)
{
    DWORD Task;

    if (result == nullptr)
        return E_POINTER;

    if (taskId != nullptr && RqGetMmcssTaskId(result, &Task))
        *taskId = Task;
    return result->GetStatus();
}

STDAPI
RtwqEndUnregisterWorkQueueWithMMCSS(
    _In_ IRtwqAsyncResult* Result)
{
    if (Result == nullptr)
        return E_POINTER;
    return Result->GetStatus();
}

STDAPI
RtwqGetWorkQueueMMCSSClass(
    DWORD workQueueId,
    _Out_writes_to_opt_(*usageClassLength, *usageClassLength) PWSTR usageClass,
    _Inout_ DWORD* usageClassLength)
{
    RqQueue* Queue;
    RqQueue* Root;
    DWORD Needed;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    if (usageClass == nullptr || usageClassLength == nullptr)
    {
        Queue->Release();
        return E_POINTER;
    }

    /* The length only changes when the buffer is too small */
    Root = Queue->Root();
    EnterCriticalSection(&Root->Lock);
    Needed = static_cast<DWORD>(wcslen(Root->MmcssClass)) + 1;
    if (*usageClassLength < Needed)
    {
        *usageClassLength = Needed;
        hr = RTWQ_E_BUFFERTOOSMALL;
    }
    else
    {
        memcpy(usageClass, Root->MmcssClass, Needed * sizeof(*usageClass));
    }
    LeaveCriticalSection(&Root->Lock);
    Queue->Release();
    return hr;
}

STDAPI
RtwqGetWorkQueueMMCSSTaskId(
    DWORD workQueueId,
    _Out_ DWORD* taskId)
{
    RqQueue* Queue;
    RqQueue* Root;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    if (taskId == nullptr)
    {
        Queue->Release();
        return E_POINTER;
    }

    Root = Queue->Root();
    EnterCriticalSection(&Root->Lock);
    if (!Root->IsMmcssActive() || Root->MmcssTaskId == 0)
        hr = E_FAIL;
    else
        *taskId = Root->MmcssTaskId;
    LeaveCriticalSection(&Root->Lock);
    Queue->Release();
    return hr;
}

STDAPI
RtwqGetWorkQueueMMCSSPriority(
    DWORD workQueueId,
    _Out_ LONG* priority)
{
    RqQueue* Queue;
    RqQueue* Root;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    if (priority == nullptr)
    {
        Queue->Release();
        return E_POINTER;
    }

    Root = Queue->Root();
    EnterCriticalSection(&Root->Lock);
    *priority = Root->MmcssPriority;
    LeaveCriticalSection(&Root->Lock);
    Queue->Release();
    return S_OK;
}

STDAPI
RtwqLockSharedWorkQueue(
    _In_ PCWSTR usageClass,
    _In_ LONG basePriority,
    _Inout_ DWORD* taskId,
    _Out_ DWORD* id)
{
    PLIST_ENTRY Entry;
    RqQueue* Queue = nullptr;
    RqQueue* Found = nullptr;
    DWORD Task = 0;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (usageClass == nullptr || taskId == nullptr || id == nullptr)
        return E_POINTER;
    if (usageClass[0] == UNICODE_NULL)
        return E_INVALIDARG;

    AcquireSRWLockExclusive(&RqMmcssLock);

    /* One shared queue per class name and base priority, the name compared as given */
    RqLockPlatformState();
    for (Entry = RqSharedQueues.Flink; Entry != &RqSharedQueues; Entry = Entry->Flink)
    {
        Queue = CONTAINING_RECORD(Entry, RqQueue, SharedLink);
        if (Queue->SharedPriority == basePriority && wcscmp(Queue->MmcssClass, usageClass) == 0)
        {
            Queue->LockCount++;
            Found = Queue;
            *id = Queue->Id;
            *taskId = Queue->MmcssTaskId;
            break;
        }
    }
    RqUnlockPlatformState();
    if (Found != nullptr)
    {
        ReleaseSRWLockExclusive(&RqMmcssLock);
        return S_OK;
    }

    hr = RqCheckMmcssClass(usageClass);
    if (SUCCEEDED(hr))
        hr = RqQueue::Create(RqQueueKind::Multithreaded, nullptr, &Queue);
    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&RqMmcssLock);
        return hr;
    }

    hr = RqRegisterQueueMmcss(Queue, usageClass, *taskId, basePriority, &Task);
    if (SUCCEEDED(hr))
    {
        Queue->Shared = TRUE;
        Queue->SharedPriority = basePriority;
        hr = RqInsertQueue(Queue, id);
    }
    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&RqMmcssLock);
        Queue->Release();
        return hr;
    }

    RqLockPlatformState();
    RqInsertBefore(&RqSharedQueues, &Queue->SharedLink);
    RqUnlockPlatformState();
    ReleaseSRWLockExclusive(&RqMmcssLock);

    *taskId = Task;
    return S_OK;
}
