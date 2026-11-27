/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Work queues, their worker threads and the exports that put work on them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "rtworkq.hpp"

/* Completion keys of the port behind a queue */
#define RQ_KEY_WAKE         0
#define RQ_KEY_IO           1
#define RQ_KEY_QUIT         2

/* Threads a multithreaded queue grows to, and a long running one */
#define RQ_MIN_POOL_THREADS     4
#define RQ_LONG_POOL_THREADS    64

/* Tags the handles RtwqSetDeadline hands out */
#define RQ_DEADLINE_MAGIC   0x4C445152

typedef struct _RQ_JOIN
{
    LIST_ENTRY Link;
    HANDLE File;
} RQ_JOIN, *PRQ_JOIN;

typedef struct _RQ_DEADLINE
{
    DWORD Magic;
    DWORD QueueId;
    LONGLONG Deadline;
    LONGLONG PreDeadline;
} RQ_DEADLINE, *PRQ_DEADLINE;

/* The queue a worker thread serves, and the MMCSS class it took */
static thread_local RqQueue* RqCurrentQueue;
static thread_local RQ_WORKER_STATE RqWorkerState;

static
PRQ_ITEM
RqAllocateItem(VOID)
{
    return static_cast<PRQ_ITEM>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(RQ_ITEM)));
}

static
VOID
RqFreeItem(
    _In_ PRQ_ITEM Item)
{
    HeapFree(GetProcessHeap(), 0, Item);
}

static
LONG
RqPoolThreads(VOID)
{
    SYSTEM_INFO Info;

    GetSystemInfo(&Info);
    return Info.dwNumberOfProcessors > RQ_MIN_POOL_THREADS ? static_cast<LONG>(Info.dwNumberOfProcessors) :
                                                              RQ_MIN_POOL_THREADS;
}

RqQueue::RqQueue() : Id(0), LockCount(0), Kind(RqQueueKind::Standard), MmcssRegistrations(0), MmcssBorrowed(0), MmcssTaskId(0),
                     MmcssPriority(0), MmcssStatus(S_OK), MmcssGeneration(0), Shared(FALSE), SharedPriority(0),
                     RefCount(1), Parent(nullptr), Port(nullptr), WakeEvent(nullptr), Quit(FALSE),
                     SerialBusy(FALSE), Threads(0), IdleThreads(0), LiveThreads(0), MaxThreads(1)
{
    InitializeCriticalSection(&Lock);
    MmcssClass[0] = UNICODE_NULL;
    RqInitList(&Items);
    RqInitList(&Joins);
    RqInitList(&SharedLink);
}

RqQueue::~RqQueue()
{
    PLIST_ENTRY Entry;
    PRQ_ITEM Item;

    /* Nothing should be left, but an internal waiter must not hang on a queue that went away */
    while (!RqIsListEmpty(&Items))
    {
        Entry = Items.Flink;
        RqRemoveEntry(Entry);
        Item = CONTAINING_RECORD(Entry, RQ_ITEM, Link);
        if (Item->Result != nullptr)
            Item->Result->Release();
        if (Item->MmcssResult != nullptr)
            Item->MmcssResult->Release();
        if (Item->Done != nullptr)
            SetEvent(Item->Done);
        RqFreeItem(Item);
    }

    while (!RqIsListEmpty(&Joins))
    {
        Entry = Joins.Flink;
        RqRemoveEntry(Entry);
        HeapFree(GetProcessHeap(), 0, CONTAINING_RECORD(Entry, RQ_JOIN, Link));
    }

    if (Port != nullptr)
        CloseHandle(Port);
    if (WakeEvent != nullptr)
        CloseHandle(WakeEvent);
    if (Parent != nullptr)
        Parent->Release();
    DeleteCriticalSection(&Lock);
}

HRESULT
RqQueue::Create(
    _In_ RqQueueKind Kind,
    _In_opt_ RqQueue* Parent,
    _Outptr_ RqQueue** Queue)
{
    RqQueue* Created;
    HRESULT hr;

    *Queue = nullptr;
    Created = new (std::nothrow) RqQueue;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(Kind, Parent);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Queue = Created;
    return S_OK;
}

HRESULT
RqQueue::Initialize(
    _In_ RqQueueKind QueueKind,
    _In_opt_ RqQueue* ParentQueue)
{
    HANDLE Thread;

    Kind = QueueKind;
    if (Kind == RqQueueKind::Serial)
    {
        ParentQueue->AddRef();
        Parent = ParentQueue;
        return S_OK;
    }

    Port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);
    if (Port == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());

    MaxThreads = Kind == RqQueueKind::Multithreaded ? RqPoolThreads() : 1;
    if (Kind != RqQueueKind::Window)
        return S_OK;

    /* A window queue keeps one thread with a message loop and one that hands it I/O completions */
    WakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (WakeEvent == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());

    Threads = 2;
    LiveThreads = 2;
    Thread = CreateThread(nullptr, 0, WindowThread, this, 0, nullptr);
    if (Thread == nullptr)
    {
        Threads = LiveThreads = 0;
        return HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(Thread);

    Thread = CreateThread(nullptr, 0, RelayThread, this, 0, nullptr);
    if (Thread == nullptr)
    {
        EnterCriticalSection(&Lock);
        Threads--;
        LiveThreads--;
        LeaveCriticalSection(&Lock);
        return HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(Thread);
    return S_OK;
}

VOID
RqQueue::AddRef(VOID)
{
    InterlockedIncrement(&RefCount);
}

VOID
RqQueue::Release(VOID)
{
    LONG Live;
    LONG Started;
    LONG Index;

    if (InterlockedDecrement(&RefCount) != 0)
        return;

    /* The last thread to leave frees the queue, so a worker may drop the final reference itself */
    EnterCriticalSection(&Lock);
    Quit = TRUE;
    Live = LiveThreads;
    Started = Threads;
    LeaveCriticalSection(&Lock);

    if (Live == 0)
    {
        delete this;
        return;
    }

    if (Kind == RqQueueKind::Window)
    {
        SetEvent(WakeEvent);
        PostQueuedCompletionStatus(Port, 0, RQ_KEY_QUIT, nullptr);
        return;
    }

    for (Index = 0; Index < Started; Index++)
        PostQueuedCompletionStatus(Port, 0, RQ_KEY_QUIT, nullptr);
}

RqQueue*
RqQueue::Root(VOID)
{
    RqQueue* Queue = this;

    while (Queue->Kind == RqQueueKind::Serial)
        Queue = Queue->Parent;
    return Queue;
}

BOOLEAN
RqQueue::IsCurrentThread(VOID)
{
    return RqCurrentQueue == this;
}

/* Higher priorities run first, items of one priority in the order they came */
VOID
RqQueue::Insert(
    _In_ PRQ_ITEM Item)
{
    PLIST_ENTRY Entry;

    for (Entry = Items.Flink; Entry != &Items; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RQ_ITEM, Link)->Priority < Item->Priority)
            break;
    }
    RqInsertBefore(Entry, &Item->Link);
}

VOID
RqQueue::Wake(VOID)
{
    if (Kind == RqQueueKind::Window)
        SetEvent(WakeEvent);
    else
        PostQueuedCompletionStatus(Port, 0, RQ_KEY_WAKE, nullptr);
}

PRQ_ITEM
RqQueue::Pop(VOID)
{
    PLIST_ENTRY Entry;

    EnterCriticalSection(&Lock);
    if (RqIsListEmpty(&Items))
    {
        LeaveCriticalSection(&Lock);
        return nullptr;
    }
    Entry = Items.Flink;
    RqRemoveEntry(Entry);
    LeaveCriticalSection(&Lock);
    return CONTAINING_RECORD(Entry, RQ_ITEM, Link);
}

/* Queues an item that already holds what it needs; the queue keeps a reference until it ran */
HRESULT
RqQueue::Submit(
    _In_ PRQ_ITEM Item)
{
    PRQ_ITEM Pump = nullptr;
    BOOLEAN Spawn = FALSE;

    AddRef();
    EnterCriticalSection(&Lock);
    Insert(Item);

    if (Kind == RqQueueKind::Serial)
    {
        if (!SerialBusy)
        {
            Pump = RqAllocateItem();
            if (Pump != nullptr)
            {
                SerialBusy = TRUE;
                Pump->Serial = this;
                AddRef();
            }
        }
        LeaveCriticalSection(&Lock);

        if (Pump != nullptr)
            Parent->Submit(Pump);
        return S_OK;
    }

    if (Kind != RqQueueKind::Window && ReadAcquire(&IdleThreads) == 0 && Threads < MaxThreads && !Quit)
    {
        Threads++;
        LiveThreads++;
        Spawn = TRUE;
    }
    LeaveCriticalSection(&Lock);

    Wake();
    if (Spawn)
        StartThread();
    return S_OK;
}

VOID
RqQueue::StartThread(VOID)
{
    HANDLE Thread;

    Thread = CreateThread(nullptr, 0, WorkerThread, this, 0, nullptr);
    if (Thread != nullptr)
    {
        CloseHandle(Thread);
        return;
    }

    EnterCriticalSection(&Lock);
    Threads--;
    LiveThreads--;
    LeaveCriticalSection(&Lock);
}

HRESULT
RqQueue::PutResult(
    _In_ IRtwqAsyncResult* Result,
    _In_ LONG Priority)
{
    PRQ_ITEM Item;

    Item = RqAllocateItem();
    if (Item == nullptr)
        return E_OUTOFMEMORY;

    Result->AddRef();
    Item->Result = Result;
    Item->Priority = Priority;
    return Submit(Item);
}

HRESULT
RqQueue::RunInternal(
    _In_opt_ IRtwqAsyncResult* MmcssResult,
    _In_ BOOLEAN Wait,
    _In_ BOOLEAN ViaSerial)
{
    RqQueue* Target = Root();
    PRQ_ITEM Item;
    HANDLE Done = nullptr;

    /* The single thread of a queue cannot wait on itself, so it takes the new state right here */
    if (Wait && Target->IsCurrentThread())
    {
        Target->ApplyMmcss(&RqWorkerState);
        if (MmcssResult != nullptr)
        {
            RqSetMmcssTaskId(MmcssResult, Target->MmcssTaskId);
            MmcssResult->SetStatus(ViaSerial ? RTWQ_E_INVALID_WORKQUEUE : Target->MmcssStatus);
            RtwqInvokeCallback(MmcssResult);
        }
        return S_OK;
    }

    Item = RqAllocateItem();
    if (Item == nullptr)
        return E_OUTOFMEMORY;

    if (Wait)
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (Done == nullptr)
        {
            RqFreeItem(Item);
            return HRESULT_FROM_WIN32(GetLastError());
        }
    }

    /* Internal items go ahead of everything else */
    Item->Priority = MAXLONG;
    Item->Done = Done;
    Item->MmcssViaSerial = ViaSerial;
    if (MmcssResult != nullptr)
    {
        MmcssResult->AddRef();
        Item->MmcssResult = MmcssResult;
    }
    Target->Submit(Item);

    if (Done != nullptr)
    {
        WaitForSingleObject(Done, INFINITE);
        CloseHandle(Done);
    }
    return S_OK;
}

static
VOID
RqInvokeResult(
    _In_ IRtwqAsyncResult* Result)
{
    IRtwqAsyncCallback* Callback = static_cast<RTWQASYNCRESULT*>(Result)->pCallback;

    if (Callback != nullptr)
        Callback->Invoke(Result);
}

/* An I/O on a joined handle finished; Windows clears the record of the I/O once the callback returns */
static
VOID
RqRunIo(
    _In_ LPOVERLAPPED Overlapped,
    _In_ DWORD Bytes,
    _In_ HRESULT Status)
{
    RTWQASYNCRESULT* Result = CONTAINING_RECORD(Overlapped, RTWQASYNCRESULT, overlapped);

    Result->AddRef();
    Result->SetStatus(Status);
    Result->dwBytesTransferred = Bytes;
    RqInvokeResult(Result);
    ZeroMemory(&Result->overlapped, sizeof(Result->overlapped));
    Result->dwBytesTransferred = 0;
    Result->Release();
}

VOID
RqQueue::RunItem(
    _In_ PRQ_ITEM Item)
{
    RqQueue* Root;

    if (Item->Serial != nullptr)
    {
        Item->Serial->RunSerial();
    }
    else if (Item->Overlapped != nullptr)
    {
        RqRunIo(Item->Overlapped, Item->Bytes, Item->IoStatus);
    }
    else if (Item->Result != nullptr)
    {
        RqInvokeResult(Item->Result);
        Item->Result->Release();
    }
    else
    {
        if (Item->MmcssResult != nullptr)
        {
            Root = this->Root();
            RqSetMmcssTaskId(Item->MmcssResult, Root->MmcssTaskId);
            Item->MmcssResult->SetStatus(Item->MmcssViaSerial ? RTWQ_E_INVALID_WORKQUEUE : Root->MmcssStatus);
            RtwqInvokeCallback(Item->MmcssResult);
            Item->MmcssResult->Release();
        }
        if (Item->Done != nullptr)
            SetEvent(Item->Done);
    }

    RqFreeItem(Item);
    Release();
}

/* Runs one item of a serial queue on a thread of its parent, then lines up the next */
VOID
RqQueue::RunSerial(VOID)
{
    PRQ_ITEM Item;
    PRQ_ITEM Pump = nullptr;

    Item = Pop();
    if (Item != nullptr)
        RunItem(Item);

    EnterCriticalSection(&Lock);
    if (!RqIsListEmpty(&Items))
    {
        Pump = RqAllocateItem();
        if (Pump != nullptr)
        {
            Pump->Serial = this;
            AddRef();
        }
    }
    if (Pump == nullptr)
        SerialBusy = FALSE;
    LeaveCriticalSection(&Lock);

    if (Pump != nullptr)
        Parent->Submit(Pump);

    /* The pump that brought us here held this reference */
    Release();
}

VOID
RqQueue::ThreadExit(VOID)
{
    BOOLEAN Last;

    if (RqWorkerState.Avrt != nullptr)
    {
        AvRevertMmThreadCharacteristics(RqWorkerState.Avrt);
        RqWorkerState.Avrt = nullptr;
    }
    RqCurrentQueue = nullptr;

    EnterCriticalSection(&Lock);
    LiveThreads--;
    Last = Quit && LiveThreads == 0;
    LeaveCriticalSection(&Lock);

    if (Last)
        delete this;
}

VOID
RqQueue::WorkerLoop(VOID)
{
    LPOVERLAPPED Overlapped;
    ULONG_PTR Key;
    DWORD Bytes;
    BOOL Done;
    PRQ_ITEM Item;
    HRESULT hrCom;

    RqCurrentQueue = this;
    RqWorkerState.Avrt = nullptr;
    RqWorkerState.Generation = 0;
    hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    for (;;)
    {
        InterlockedIncrement(&IdleThreads);
        Done = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, INFINITE);
        InterlockedDecrement(&IdleThreads);
        ApplyMmcss(&RqWorkerState);

        if (Overlapped == nullptr)
        {
            if (!Done || Key == RQ_KEY_QUIT)
                break;
            Item = Pop();
            if (Item != nullptr)
                RunItem(Item);
            continue;
        }

        RqRunIo(Overlapped, Bytes, Done ? S_OK : HRESULT_FROM_WIN32(GetLastError()));
    }

    if (SUCCEEDED(hrCom))
        CoUninitialize();
    ThreadExit();
}

VOID
RqQueue::WindowLoop(VOID)
{
    PRQ_ITEM Item;
    BOOLEAN Leave;
    HRESULT hrCom;
    MSG Message;

    RqCurrentQueue = this;
    RqWorkerState.Avrt = nullptr;
    RqWorkerState.Generation = 0;
    hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PeekMessageW(&Message, nullptr, 0, 0, PM_NOREMOVE);

    for (;;)
    {
        MsgWaitForMultipleObjectsEx(1, &WakeEvent, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }

        ApplyMmcss(&RqWorkerState);
        while ((Item = Pop()) != nullptr)
            RunItem(Item);

        EnterCriticalSection(&Lock);
        Leave = Quit;
        LeaveCriticalSection(&Lock);
        if (Leave)
            break;
    }

    if (SUCCEEDED(hrCom))
        CoUninitialize();
    ThreadExit();
}

/* Moves I/O completions from the port of a window queue onto its message loop thread */
VOID
RqQueue::RelayLoop(VOID)
{
    LPOVERLAPPED Overlapped;
    ULONG_PTR Key;
    DWORD Bytes;
    BOOL Done;
    PRQ_ITEM Item;

    for (;;)
    {
        Done = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, INFINITE);
        if (Overlapped == nullptr)
        {
            if (!Done || Key == RQ_KEY_QUIT)
                break;
            continue;
        }

        Item = RqAllocateItem();
        if (Item == nullptr)
            continue;
        Item->Overlapped = Overlapped;
        Item->Bytes = Bytes;
        Item->IoStatus = Done ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        Submit(Item);
    }

    EnterCriticalSection(&Lock);
    LiveThreads--;
    Done = Quit && LiveThreads == 0;
    LeaveCriticalSection(&Lock);
    if (Done)
        delete this;
}

DWORD
WINAPI
RqQueue::WorkerThread(
    _In_ LPVOID Context)
{
    static_cast<RqQueue*>(Context)->WorkerLoop();
    return 0;
}

DWORD
WINAPI
RqQueue::WindowThread(
    _In_ LPVOID Context)
{
    static_cast<RqQueue*>(Context)->WindowLoop();
    return 0;
}

DWORD
WINAPI
RqQueue::RelayThread(
    _In_ LPVOID Context)
{
    static_cast<RqQueue*>(Context)->RelayLoop();
    return 0;
}

HRESULT
RqQueue::Join(
    _In_ HANDLE File,
    _Out_ HANDLE* Cookie)
{
    RqQueue* Target = Root();
    PRQ_JOIN Join;
    BOOLEAN Spawn = FALSE;

    Join = static_cast<PRQ_JOIN>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Join)));
    if (Join == nullptr)
        return E_OUTOFMEMORY;

    if (CreateIoCompletionPort(File, Target->Port, RQ_KEY_IO, 0) == nullptr)
    {
        HeapFree(GetProcessHeap(), 0, Join);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* Completions need a thread to land on even before any work item was put */
    Join->File = File;
    EnterCriticalSection(&Target->Lock);
    RqInsertBefore(&Target->Joins, &Join->Link);
    if (Target->Kind != RqQueueKind::Window && Target->Threads == 0 && !Target->Quit)
    {
        Target->Threads++;
        Target->LiveThreads++;
        Spawn = TRUE;
    }
    LeaveCriticalSection(&Target->Lock);

    if (Spawn)
        Target->StartThread();
    *Cookie = Join;
    return S_OK;
}

HRESULT
RqQueue::Unjoin(
    _In_ HANDLE Cookie)
{
    RqQueue* Target = Root();
    PLIST_ENTRY Entry;

    EnterCriticalSection(&Target->Lock);
    for (Entry = Target->Joins.Flink; Entry != &Target->Joins; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RQ_JOIN, Link) == Cookie)
        {
            RqRemoveEntry(Entry);
            LeaveCriticalSection(&Target->Lock);
            HeapFree(GetProcessHeap(), 0, Cookie);
            return S_OK;
        }
    }
    LeaveCriticalSection(&Target->Lock);
    return RTWQ_E_NOT_FOUND;
}

VOID
RqQueue::SetLongRunning(
    _In_ BOOL Enable)
{
    RqQueue* Target = Root();

    EnterCriticalSection(&Target->Lock);
    if (Target->Kind == RqQueueKind::Multithreaded)
        Target->MaxThreads = Enable ? RQ_LONG_POOL_THREADS : RqPoolThreads();
    LeaveCriticalSection(&Target->Lock);
}

STDAPI
RtwqAllocateWorkQueue(
    _In_ RTWQ_WORKQUEUE_TYPE WorkQueueType,
    _Out_ DWORD* workQueueId)
{
    RqQueueKind Kind;
    RqQueue* Queue;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (workQueueId == nullptr)
        return E_POINTER;

    switch (WorkQueueType)
    {
        case RTWQ_STANDARD_WORKQUEUE:
            Kind = RqQueueKind::Standard;
            break;
        case RTWQ_WINDOW_WORKQUEUE:
            Kind = RqQueueKind::Window;
            break;
        case RTWQ_MULTITHREADED_WORKQUEUE:
            Kind = RqQueueKind::Multithreaded;
            break;
        default:
            return E_INVALIDARG;
    }

    hr = RqQueue::Create(Kind, nullptr, &Queue);
    if (FAILED(hr))
        return hr;

    hr = RqInsertQueue(Queue, workQueueId);
    if (FAILED(hr))
        Queue->Release();
    return hr;
}

STDAPI
RtwqAllocateSerialWorkQueue(
    _In_ DWORD workQueueIdIn,
    _Out_ DWORD* workQueueIdOut)
{
    RqQueue* Parent;
    RqQueue* Queue;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (workQueueIdOut == nullptr)
        return E_POINTER;

    hr = RqLookupQueue(workQueueIdIn, &Parent);
    if (FAILED(hr))
        return hr;

    hr = RqQueue::Create(RqQueueKind::Serial, Parent, &Queue);
    Parent->Release();
    if (FAILED(hr))
        return hr;

    hr = RqInsertQueue(Queue, workQueueIdOut);
    if (FAILED(hr))
        Queue->Release();
    return hr;
}

STDAPI
RtwqPutWorkItem(
    DWORD dwQueue,
    LONG lPriority,
    _In_ IRtwqAsyncResult* result)
{
    RqQueue* Queue;
    DWORD CallbackQueue;
    HRESULT hr;

    if (!RqIsStarted())
        return RTWQ_E_SHUTDOWN;
    if (result == nullptr)
        return E_POINTER;

    /* The queue the callback asks for only matters when it names the I/O or timer queue */
    hr = RqCallbackQueue(result, TRUE, &CallbackQueue);
    if (FAILED(hr))
        return hr;

    hr = RqLookupQueue(dwQueue, &Queue);
    if (FAILED(hr))
        return hr;

    hr = Queue->PutResult(result, lPriority);
    Queue->Release();
    return hr;
}

STDAPI
RtwqJoinWorkQueue(
    DWORD workQueueId,
    HANDLE hFile,
    _Out_ HANDLE* out)
{
    RqQueue* Queue;
    HRESULT hr;

    if (out == nullptr)
        return E_POINTER;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    hr = Queue->Join(hFile, out);
    Queue->Release();
    return hr;
}

STDAPI
RtwqUnjoinWorkQueue(
    DWORD workQueueId,
    HANDLE hFile)
{
    RqQueue* Queue;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    hr = Queue->Unjoin(hFile);
    Queue->Release();
    return hr;
}

STDAPI
RtwqSetLongRunning(
    DWORD workQueueId,
    BOOL enable)
{
    RqQueue* Queue;
    HRESULT hr;

    hr = RqLookupQueue(workQueueId, &Queue);
    if (FAILED(hr))
        return hr;

    Queue->SetLongRunning(enable);
    Queue->Release();
    return S_OK;
}

static
HRESULT
RqSetDeadline(
    _In_ DWORD QueueId,
    _In_ LONGLONG Deadline,
    _In_ LONGLONG PreDeadline,
    _Out_ HANDLE* Request)
{
    PRQ_DEADLINE Record;
    RqQueue* Queue;
    HRESULT hr;

    if (Request == nullptr)
        return E_POINTER;

    hr = RqLookupQueue(QueueId, &Queue);
    if (FAILED(hr))
        return hr;
    Queue->Release();

    /* The scheduler has no deadline classes, so the request is only remembered until it is canceled */
    Record = static_cast<PRQ_DEADLINE>(HeapAlloc(GetProcessHeap(), 0, sizeof(*Record)));
    if (Record == nullptr)
        return E_OUTOFMEMORY;

    Record->Magic = RQ_DEADLINE_MAGIC;
    Record->QueueId = QueueId;
    Record->Deadline = Deadline;
    Record->PreDeadline = PreDeadline;
    *Request = Record;
    return S_OK;
}

STDAPI
RtwqSetDeadline(
    DWORD workQueueId,
    LONGLONG deadlineInHNS,
    _Out_ HANDLE* pRequest)
{
    return RqSetDeadline(workQueueId, deadlineInHNS, 0, pRequest);
}

STDAPI
RtwqSetDeadline2(
    DWORD workQueueId,
    LONGLONG deadlineInHNS,
    LONGLONG preDeadlineInHNS,
    _Out_ HANDLE* pRequest)
{
    return RqSetDeadline(workQueueId, deadlineInHNS, preDeadlineInHNS, pRequest);
}

STDAPI
RtwqCancelDeadline(
    _In_ HANDLE pRequest)
{
    PRQ_DEADLINE Record = static_cast<PRQ_DEADLINE>(pRequest);

    if (Record == nullptr)
        return E_POINTER;
    if (Record->Magic != RQ_DEADLINE_MAGIC)
        return E_INVALIDARG;

    Record->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Record);
    return S_OK;
}
