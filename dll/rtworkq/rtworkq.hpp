/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     rtworkq.dll internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <objbase.h>
#include <rtworkq.h>
#include <avrt.h>

#include <new>
#include <stdio.h>

#include "trace.hpp"

/* Exported by rtworkq.dll without a prototype in the SDK */
STDAPI
RtwqEndUnregisterWorkQueueWithMMCSS(
    _In_ IRtwqAsyncResult* Result);

/* Queue identifiers with a zero high word name the platform queues */
#define RQ_QUEUE_UNDEFINED          0x00000000
#define RQ_QUEUE_STANDARD           0x00000001
#define RQ_QUEUE_RT                 0x00000002
#define RQ_QUEUE_IO                 0x00000003
#define RQ_QUEUE_TIMER              0x00000004
#define RQ_QUEUE_MULTITHREADED      0x00000005
#define RQ_QUEUE_LONG_FUNCTION      0x00000007
#define RQ_QUEUE_PRIVATE_MASK       0xFFFF0000

/* Slots below this one are kept for the platform, as on Windows */
#define RQ_FIRST_PRIVATE_SLOT       5

/* Longest MMCSS task name a queue remembers */
#define RQ_MMCSS_CLASS_LENGTH       64

class RqQueue;

/* Doubly linked list helpers, as the kernel headers have them */
static
inline
VOID
RqInitList(
    _Out_ PLIST_ENTRY Head)
{
    Head->Flink = Head->Blink = Head;
}

static
inline
BOOLEAN
RqIsListEmpty(
    _In_ const LIST_ENTRY* Head)
{
    return Head->Flink == Head;
}

static
inline
VOID
RqInsertBefore(
    _Inout_ PLIST_ENTRY Next,
    _Out_ PLIST_ENTRY Entry)
{
    Entry->Flink = Next;
    Entry->Blink = Next->Blink;
    Next->Blink->Flink = Entry;
    Next->Blink = Entry;
}

static
inline
VOID
RqRemoveEntry(
    _Inout_ PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink;
    Entry->Flink->Blink = Entry->Blink;
    Entry->Flink = Entry->Blink = Entry;
}

/* One entry in the list of a queue */
typedef struct _RQ_ITEM
{
    LIST_ENTRY Link;
    LONG Priority;

    /* A work item, or for internal items NULL */
    IRtwqAsyncResult* Result;

    /* Runs the next item of this serial queue */
    RqQueue* Serial;

    /* An I/O completion handed over by the relay of a window queue */
    LPOVERLAPPED Overlapped;
    DWORD Bytes;
    HRESULT IoStatus;

    /* Set once an internal item has run */
    HANDLE Done;

    /* Completes an MMCSS request once the worker took the new class */
    IRtwqAsyncResult* MmcssResult;

    /* The request named a serial queue, which Windows reports as an invalid queue once done */
    BOOLEAN MmcssViaSerial;
} RQ_ITEM, *PRQ_ITEM;

enum class RqQueueKind
{
    Standard,
    Multithreaded,
    Window,
    Serial,
};

/* What a worker thread knows about the MMCSS class it took */
typedef struct _RQ_WORKER_STATE
{
    HANDLE Avrt;
    LONG Generation;
} RQ_WORKER_STATE;

class RqQueue
{
public:
    static
    HRESULT
    Create(
        _In_ RqQueueKind Kind,
        _In_opt_ RqQueue* Parent,
        _Outptr_ RqQueue** Queue);

    VOID
    AddRef(VOID);

    VOID
    Release(VOID);

    /* Queues a work item, taking a reference on the result */
    HRESULT
    PutResult(
        _In_ IRtwqAsyncResult* Result,
        _In_ LONG Priority);

    /* Runs an internal item on a worker and waits for it */
    HRESULT
    RunInternal(
        _In_opt_ IRtwqAsyncResult* MmcssResult,
        _In_ BOOLEAN Wait,
        _In_ BOOLEAN ViaSerial = FALSE);

    /* Whether the threads of a root queue are in an MMCSS class, under Lock */
    BOOLEAN
    IsMmcssActive(VOID) const
    {
        return MmcssRegistrations + MmcssBorrowed > 0;
    }

    /* The queue that owns the threads, which for a serial queue is its first non serial parent */
    RqQueue*
    Root(VOID);

    HRESULT
    Join(
        _In_ HANDLE File,
        _Out_ HANDLE* Cookie);

    HRESULT
    Unjoin(
        _In_ HANDLE Cookie);

    VOID
    SetLongRunning(
        _In_ BOOL Enable);

    /* TRUE on a worker thread of this queue */
    BOOLEAN
    IsCurrentThread(VOID);

    DWORD Id;
    LONG LockCount;
    RqQueueKind Kind;

    /* MMCSS state of a root queue, under Lock */
    CRITICAL_SECTION Lock;
    WCHAR MmcssClass[RQ_MMCSS_CLASS_LENGTH];
    LONG MmcssRegistrations;

    /* Serial queues on this root that hold a registration of their own */
    LONG MmcssBorrowed;
    DWORD MmcssTaskId;
    LONG MmcssPriority;
    HRESULT MmcssStatus;
    LONG MmcssGeneration;

    /* Set for the queues RtwqLockSharedWorkQueue hands out */
    BOOLEAN Shared;
    LONG SharedPriority;
    LIST_ENTRY SharedLink;

private:
    RqQueue();
    ~RqQueue();

    HRESULT
    Initialize(
        _In_ RqQueueKind Kind,
        _In_opt_ RqQueue* Parent);

    VOID
    Insert(
        _In_ PRQ_ITEM Item);

    VOID
    Wake(VOID);

    HRESULT
    Submit(
        _In_ PRQ_ITEM Item);

    PRQ_ITEM
    Pop(VOID);

    VOID
    StartThread(VOID);

    VOID
    ApplyMmcss(
        _Inout_ RQ_WORKER_STATE* State);

    VOID
    RunItem(
        _In_ PRQ_ITEM Item);

    VOID
    RunSerial(VOID);

    VOID
    WorkerLoop(VOID);

    VOID
    WindowLoop(VOID);

    VOID
    RelayLoop(VOID);

    VOID
    ThreadExit(VOID);

    static
    DWORD
    WINAPI
    WorkerThread(
        _In_ LPVOID Context);

    static
    DWORD
    WINAPI
    WindowThread(
        _In_ LPVOID Context);

    static
    DWORD
    WINAPI
    RelayThread(
        _In_ LPVOID Context);

    LONG RefCount;
    RqQueue* Parent;
    LIST_ENTRY Items;
    HANDLE Port;
    HANDLE WakeEvent;
    BOOLEAN Quit;
    BOOLEAN SerialBusy;
    LONG Threads;
    LONG IdleThreads;
    LONG LiveThreads;
    LONG MaxThreads;
    LIST_ENTRY Joins;
};

/* platform.cpp */
BOOLEAN
RqIsStarted(VOID);

/* Resolves a queue identifier, handing out a reference */
HRESULT
RqLookupQueue(
    _In_ DWORD QueueId,
    _Outptr_ RqQueue** Queue);

/* Enters a new private queue in the table, which takes over the caller's reference */
HRESULT
RqInsertQueue(
    _In_ RqQueue* Queue,
    _Out_ DWORD* QueueId);

/* The queue an item for this callback goes to, and whether that queue may take it */
HRESULT
RqCallbackQueue(
    _In_ IRtwqAsyncResult* Result,
    _In_ BOOLEAN RejectSpecial,
    _Out_ DWORD* QueueId);

/* Serializes the platform state the other parts keep */
VOID
RqLockPlatformState(VOID);

VOID
RqUnlockPlatformState(VOID);

/* The shared queues, under the platform state lock */
extern LIST_ENTRY RqSharedQueues;

/* The platform queues that RtwqRegisterPlatformWithMMCSS moves into a class */
VOID
RqGetPlatformQueues(
    _Outptr_result_maybenull_ RqQueue** Standard,
    _Outptr_result_maybenull_ RqQueue** Multithreaded);

/* asyncresult.cpp */

/* The result handed to the callback of an MMCSS request, which carries the task identifier */
HRESULT
RqCreateMmcssResult(
    _In_opt_ IRtwqAsyncCallback* Callback,
    _In_opt_ IUnknown* State,
    _Outptr_ IRtwqAsyncResult** Result);

VOID
RqSetMmcssTaskId(
    _In_ IRtwqAsyncResult* Result,
    _In_ DWORD TaskId);

BOOLEAN
RqGetMmcssTaskId(
    _In_ IRtwqAsyncResult* Result,
    _Out_ DWORD* TaskId);

/* mmcss.cpp */

/* Forgets that RtwqRegisterPlatformWithMMCSS ran, at the last shutdown */
VOID
RqResetPlatformMmcss(VOID);

/* Checks that MMCSS knows a task name */
HRESULT
RqCheckMmcssClass(
    _In_opt_ PCWSTR Class);

/* Moves a root queue into an MMCSS class and waits until a worker took it */
HRESULT
RqRegisterQueueMmcss(
    _In_ RqQueue* Queue,
    _In_ PCWSTR Class,
    _In_ DWORD TaskId,
    _In_ LONG Priority,
    _Out_opt_ DWORD* TaskIdOut);

VOID
RqUnregisterQueueMmcss(
    _In_ RqQueue* Queue,
    _In_ BOOLEAN ForgetClass);

/* timer.cpp */
VOID
RqShutdownTimers(VOID);
