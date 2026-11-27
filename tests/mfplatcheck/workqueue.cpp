/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Work queues, async results, timers, MMCSS, event queues and media events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"


typedef HRESULT (WINAPI PC_END_UNREGISTER)(IRtwqAsyncResult*);
typedef HRESULT (WINAPI PC_EVENT_RESULT)(IUnknown*, IMFAsyncResult**);
typedef HRESULT (WINAPI PC_SERIALIZE_EVENT)(IMFMediaEvent*, DWORD*, BYTE**);
typedef HRESULT (WINAPI PC_DESERIALIZE_EVENT)(const BYTE*, DWORD, IMFMediaEvent**);

/* Long enough that a blocked queue is plainly blocked, short enough to keep the run quick */
#define PC_BLOCK_MS     300
#define PC_WAIT_MS      2000

/* A callback that records how it ran and signals when it did */
class PcCallback : public IMFAsyncCallback
{
public:
    explicit
    PcCallback(
        _In_ DWORD Queue = MFASYNC_CALLBACK_QUEUE_STANDARD) : RefCount(1), Queue(Queue), Flags(0),
                                                             ParametersResult(S_OK), Sleep(0), Thread(0),
                                                             Status(S_OK), Count(0), State(nullptr),
                                                             Bytes(0), InternalHigh(0), Order(nullptr)
    {
        Done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    virtual
    ~PcCallback()
    {
        CloseHandle(Done);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback))
        {
            *ppvObject = static_cast<IMFAsyncCallback*>(this);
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
        return InterlockedDecrement(&RefCount);
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* pdwFlags,
        _Out_ DWORD* pdwQueue) override
    {
        if (FAILED(ParametersResult))
            return ParametersResult;
        *pdwFlags = Flags;
        *pdwQueue = Queue;
        return S_OK;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* pAsyncResult) override
    {
        MFASYNCRESULT* Raw = static_cast<MFASYNCRESULT*>(pAsyncResult);

        Thread = GetCurrentThreadId();
        Status = pAsyncResult->GetStatus();
        State = pAsyncResult->GetStateNoAddRef();
        Bytes = Raw->dwBytesTransferred;
        InternalHigh = Raw->overlapped.InternalHigh;
        if (Order != nullptr)
            Order->push_back(Queue);
        InterlockedIncrement(&Count);
        if (Sleep != 0)
            ::Sleep(Sleep);
        SetEvent(Done);
        return S_OK;
    }

    BOOLEAN
    Wait(
        _In_ DWORD Milliseconds = PC_WAIT_MS)
    {
        return WaitForSingleObject(Done, Milliseconds) == WAIT_OBJECT_0;
    }

    LONG RefCount;
    DWORD Queue;
    DWORD Flags;
    HRESULT ParametersResult;
    DWORD Sleep;
    DWORD Thread;
    HRESULT Status;
    LONG Count;
    IUnknown* State;
    DWORD Bytes;
    ULONG_PTR InternalHigh;
    std::vector<DWORD>* Order;
    HANDLE Done;
};

/* An object that only counts references */
class PcUnknown : public IUnknown
{
public:
    PcUnknown() : RefCount(1) {}

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown))
        {
            *ppvObject = this;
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
        return InterlockedDecrement(&RefCount);
    }

    LONG RefCount;
};

static
FARPROC
PcMfplatExport(
    _In_z_ PCSTR Name)
{
    return GetProcAddress(GetModuleHandleW(L"mfplat.dll"), Name);
}

static
FARPROC
PcRtworkqExport(
    _In_z_ PCSTR Name)
{
    return GetProcAddress(GetModuleHandleW(L"rtworkq.dll"), Name);
}

/* Puts a callback on a queue and reports whether it ran */
static
VOID
PcPutAndWait(
    _In_z_ PCSTR Key,
    _In_ DWORD Queue,
    _In_ DWORD CallbackQueue)
{
    PcCallback Callback(CallbackQueue);
    HRESULT hr;

    hr = MFPutWorkItem(Queue, &Callback, nullptr);
    PcReport(Key, "0x%08lX ran %d", hr, SUCCEEDED(hr) ? Callback.Wait() : Callback.Wait(200));
}

/* Whether a second item on a queue ran while the first one was still busy */
static
BOOLEAN
PcRunsInParallel(
    _In_ DWORD Queue)
{
    PcCallback First(Queue);
    PcCallback Second(Queue);
    BOOLEAN Parallel;

    First.Sleep = PC_BLOCK_MS;
    MFPutWorkItem(Queue, &First, nullptr);
    Sleep(30);
    MFPutWorkItem(Queue, &Second, nullptr);
    Parallel = Second.Wait(PC_BLOCK_MS / 2);
    First.Wait();
    Second.Wait();
    return Parallel;
}

static
VOID
PcWorkQueueBeforeStartup(VOID)
{
    PcCallback Callback;
    ComPtr<IMFAsyncResult> Result;
    ComPtr<IMFMediaEventQueue> Queue;
    ComPtr<IMFMediaEvent> Event;
    MFWORKITEM_KEY Key = 0;
    DWORD QueueId = 0;
    DWORD Task = 0;
    HRESULT hr;

    PcReport("before_put", "0x%08lX", MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &Callback, nullptr));
    PcReport("before_alloc", "0x%08lX", MFAllocateWorkQueue(&QueueId));
    PcReport("before_lock_platform", "0x%08lX", MFLockPlatform());
    PcReport("before_unlock_platform", "0x%08lX", MFUnlockPlatform());
    hr = MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
    PcReport("before_create_result", "0x%08lX", hr);
    if (Result != nullptr)
    {
        PcReport("before_invoke", "0x%08lX", MFInvokeCallback(Result.Get()));
        PcReport("before_schedule", "0x%08lX", MFScheduleWorkItemEx(Result.Get(), -10, &Key));
    }
    PcReport("before_cancel", "0x%08lX", MFCancelWorkItem(0x8000000000000001ULL));
    PcReport("before_lock_queue", "0x%08lX", MFLockWorkQueue(MFASYNC_CALLBACK_QUEUE_STANDARD));
    PcReport("before_shared", "0x%08lX", MFLockSharedWorkQueue(L"Audio", 0, &Task, &QueueId));
    PcReport("before_mmcss", "0x%08lX", RtwqRegisterPlatformWithMMCSS(L"Audio", &Task, 0));
    PcReport("before_periodicity", "0x%08lX", MFGetTimerPeriodicity(&Task));
    PcReport("before_event_queue", "0x%08lX", MFCreateEventQueue(&Queue));
    PcReport("before_event", "0x%08lX", MFCreateMediaEvent(MEError, GUID_NULL, S_OK, nullptr, &Event));
}

static
VOID
PcWorkQueueStartup(VOID)
{
    PcCallback Callback;

    /* MFStartup and RtwqStartup share one count */
    PcReport("rtwq_startup", "0x%08lX", RtwqStartup());
    PcReport("mf_shutdown", "0x%08lX", MFShutdown());
    PcReport("put_after_mf_shutdown", "0x%08lX", MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &Callback, nullptr));
    PcReport("rtwq_shutdown_extra", "0x%08lX", RtwqShutdown());
    PcReport("mf_startup", "0x%08lX", MFStartup(MF_VERSION, MFSTARTUP_FULL));
    PcReport("rtwq_shutdown", "0x%08lX", RtwqShutdown());
    PcReport("put_after_rtwq_shutdown", "0x%08lX", MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &Callback,
                                                                  nullptr));

    PcReport("startup_one", "0x%08lX", RtwqStartup());
    PcReport("startup_two", "0x%08lX", RtwqStartup());
    PcReport("shutdown_one", "0x%08lX", RtwqShutdown());
    PcPutAndWait("put_after_one_shutdown", MFASYNC_CALLBACK_QUEUE_STANDARD, MFASYNC_CALLBACK_QUEUE_STANDARD);
}

static
VOID
PcWorkQueueIds(VOID)
{
    static const DWORD Platform[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x11, 0xFFFF, 0x10000, 0x12345, 0xFFFFFFFF };
    static const RTWQ_WORKQUEUE_TYPE Types[] = { RTWQ_STANDARD_WORKQUEUE, RTWQ_WINDOW_WORKQUEUE,
                                                 RTWQ_MULTITHREADED_WORKQUEUE };
    DWORD Queues[8];
    DWORD Serial = 0;
    DWORD Base;
    DWORD Index;
    DWORD Wrong;
    char Name[64];
    HRESULT hr;

    /* Identifiers keep counting across the process, so only their shape and steps are compared */
    hr = MFAllocateWorkQueue(&Queues[0]);
    Base = Queues[0];
    PcReport("alloc", "0x%08lX slot %lu", hr, Base >> 16);
    for (Index = 1; Index < 4; Index++)
    {
        hr = MFAllocateWorkQueue(&Queues[Index]);
        sprintf_s(Name, "alloc_%lu", Index);
        PcReport(Name, "0x%08lX slot %lu step %lu", hr, Queues[Index] >> 16, (Queues[Index] & 0xFFFF) - (Base & 0xFFFF));
    }
    for (Index = 0; Index < _countof(Types); Index++)
    {
        hr = MFAllocateWorkQueueEx(static_cast<MFASYNC_WORKQUEUE_TYPE>(Types[Index]), &Queues[4 + Index]);
        sprintf_s(Name, "alloc_type_%d", Types[Index]);
        PcReport(Name, "0x%08lX slot %lu step %lu", hr, Queues[4 + Index] >> 16,
                 (Queues[4 + Index] & 0xFFFF) - (Base & 0xFFFF));
    }
    PcReport("alloc_bad_type", "0x%08lX", MFAllocateWorkQueueEx(static_cast<MFASYNC_WORKQUEUE_TYPE>(7), &Queues[7]));
    PcReport("alloc_null", "0x%08lX", MFAllocateWorkQueue(nullptr));

    hr = MFAllocateSerialWorkQueue(Queues[6], &Serial);
    PcReport("serial_on_mt", "0x%08lX slot %lu step %lu", hr, Serial >> 16, (Serial & 0xFFFF) - (Base & 0xFFFF));
    PcReport("serial_on_bad", "0x%08lX", MFAllocateSerialWorkQueue(0x12345, &Serial));
    hr = MFAllocateSerialWorkQueue(MFASYNC_CALLBACK_QUEUE_STANDARD, &Serial);
    PcReport("serial_on_standard", "0x%08lX", hr);
    MFUnlockWorkQueue(Serial);

    for (DWORD Each : Platform)
    {
        sprintf_s(Name, "put_%lX", Each);
        PcPutAndWait(Name, Each, Each);
        sprintf_s(Name, "lock_%lX", Each);
        PcReport(Name, "0x%08lX", MFLockWorkQueue(Each));
        sprintf_s(Name, "unlock_%lX", Each);
        PcReport(Name, "0x%08lX", MFUnlockWorkQueue(Each));
    }

    /* The queue a callback names only matters when it is the I/O or timer queue */
    PcPutAndWait("put_io_callback_standard", MFASYNC_CALLBACK_QUEUE_IO, MFASYNC_CALLBACK_QUEUE_STANDARD);
    PcPutAndWait("put_standard_callback_io", MFASYNC_CALLBACK_QUEUE_STANDARD, MFASYNC_CALLBACK_QUEUE_IO);
    PcPutAndWait("put_standard_callback_timer", MFASYNC_CALLBACK_QUEUE_STANDARD, MFASYNC_CALLBACK_QUEUE_TIMER);
    PcPutAndWait("put_standard_callback_bad", MFASYNC_CALLBACK_QUEUE_STANDARD, 0x12345);
    PcPutAndWait("put_private_callback_io", Queues[0], MFASYNC_CALLBACK_QUEUE_IO);
    PcPutAndWait("put_private_callback_other", Queues[0], Queues[1]);
    {
        PcCallback Failing;

        Failing.ParametersResult = E_NOTIMPL;
        hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &Failing, nullptr);
        PcReport("put_parameters_fail", "0x%08lX ran %d", hr, Failing.Wait());
    }

    /* A private queue goes away with its last unlock */
    PcReport("unlock_private", "0x%08lX", MFUnlockWorkQueue(Queues[3]));
    PcPutAndWait("put_unlocked", Queues[3], Queues[3]);
    PcReport("unlock_again", "0x%08lX", MFUnlockWorkQueue(Queues[3]));
    hr = MFAllocateWorkQueue(&Queues[3]);
    PcReport("alloc_reuse", "0x%08lX slot %lu", hr, Queues[3] >> 16);
    Wrong = (Queues[3] & 0xFFFF) | 0x00990000;
    PcPutAndWait("put_wrong_slot", Wrong, Wrong);
    Wrong = (Queues[3] & 0xFFFF0000) | ((Queues[3] + 1) & 0xFFFF);
    PcPutAndWait("put_wrong_serial", Wrong, Wrong);
    PcReport("lock_twice", "0x%08lX", MFLockWorkQueue(Queues[3]));
    PcReport("unlock_once", "0x%08lX", MFUnlockWorkQueue(Queues[3]));
    PcPutAndWait("put_still_locked", Queues[3], Queues[3]);

    for (Index = 0; Index < 7; Index++)
        MFUnlockWorkQueue(Queues[Index]);
}

static
VOID
PcWorkQueueThreads(VOID)
{
    DWORD Standard;
    DWORD Window;
    DWORD Multi;
    DWORD Serial;
    DWORD SerialOnSerial;

    MFAllocateWorkQueue(&Standard);
    MFAllocateWorkQueueEx(MF_WINDOW_WORKQUEUE, &Window);
    MFAllocateWorkQueueEx(MF_MULTITHREADED_WORKQUEUE, &Multi);
    MFAllocateSerialWorkQueue(Multi, &Serial);
    MFAllocateSerialWorkQueue(Serial, &SerialOnSerial);

    PcReport("parallel_standard", "%d", PcRunsInParallel(MFASYNC_CALLBACK_QUEUE_STANDARD));
    PcReport("parallel_rt", "%d", PcRunsInParallel(MFASYNC_CALLBACK_QUEUE_RT));
    PcReport("parallel_multithreaded", "%d", PcRunsInParallel(MFASYNC_CALLBACK_QUEUE_MULTITHREADED));
    PcReport("parallel_long_function", "%d", PcRunsInParallel(MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION));
    PcReport("parallel_private", "%d", PcRunsInParallel(Standard));
    PcReport("parallel_window", "%d", PcRunsInParallel(Window));
    PcReport("parallel_private_mt", "%d", PcRunsInParallel(Multi));
    PcReport("parallel_serial", "%d", PcRunsInParallel(Serial));
    PcReport("parallel_serial_on_serial", "%d", PcRunsInParallel(SerialOnSerial));

    /* Items behind a busy queue run by priority, then in the order they came */
    {
        static const LONG Priorities[] = { 0, 5, -5, 5, 1 };
        std::vector<DWORD> Order;
        PcCallback Blocker(Standard);
        PcCallback* Items[_countof(Priorities)];
        std::string Text;
        DWORD Index;
        char Step[16];

        Blocker.Sleep = PC_BLOCK_MS;
        MFPutWorkItem(Standard, &Blocker, nullptr);
        Sleep(30);
        for (Index = 0; Index < _countof(Priorities); Index++)
        {
            Items[Index] = new PcCallback(Index);
            Items[Index]->Order = &Order;
            MFPutWorkItem2(Standard, Priorities[Index], Items[Index], nullptr);
        }
        for (Index = 0; Index < _countof(Priorities); Index++)
            Items[Index]->Wait();
        for (DWORD Each : Order)
        {
            sprintf_s(Step, "%lu ", Each);
            Text += Step;
        }
        PcReport("priority_order", "%s", Text.c_str());
        Blocker.Wait();
        for (Index = 0; Index < _countof(Priorities); Index++)
            delete Items[Index];
    }

    /* A serial queue outlives the unlock of its parent */
    PcReport("unlock_serial_parent", "0x%08lX", MFUnlockWorkQueue(Multi));
    PcPutAndWait("put_serial_after_parent", Serial, Serial);
    MFUnlockWorkQueue(SerialOnSerial);
    MFUnlockWorkQueue(Serial);
    MFUnlockWorkQueue(Window);
    MFUnlockWorkQueue(Standard);
}

static
VOID
PcWorkQueueResults(VOID)
{
    BOOLEAN Ran;
    ComPtr<IMFAsyncResult> Result;
    ComPtr<IUnknown> Unknown;
    PcCallback Callback;
    PcUnknown Object;
    PcUnknown State;
    MFASYNCRESULT* Raw;
    IUnknown* Out;
    HRESULT hr;

    hr = MFCreateAsyncResult(&Object, &Callback, &State, &Result);
    PcReport("create", "0x%08lX refs %ld %ld %ld", hr, Object.RefCount, State.RefCount, Callback.RefCount);
    if (FAILED(hr))
        return;

    PcReport("qi_marshal", "0x%08lX", Result->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("qi_agile", "0x%08lX", Result->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();
    PcReport("qi_rtwq", "0x%08lX", Result->QueryInterface(__uuidof(IRtwqAsyncResult), &Unknown));
    Unknown.Reset();

    Out = nullptr;
    hr = Result->GetObject(&Out);
    PcReport("get_object", "0x%08lX same %d", hr, Out == &Object);
    if (Out != nullptr)
        Out->Release();
    Out = nullptr;
    hr = Result->GetState(&Out);
    PcReport("get_state", "0x%08lX same %d", hr, Out == &State);
    if (Out != nullptr)
        Out->Release();
    PcReport("state_no_addref", "same %d refs %ld", Result->GetStateNoAddRef() == &State, State.RefCount);
    PcReport("status", "0x%08lX", Result->GetStatus());
    PcReport("set_status", "0x%08lX", Result->SetStatus(E_FAIL));

    Raw = static_cast<MFASYNCRESULT*>(Result.Get());
    PcReport("layout", "callback %d status 0x%08lX bytes %lu event %d internal %llu", Raw->pCallback == &Callback,
             Raw->hrStatusResult, Raw->dwBytesTransferred, Raw->hEvent != nullptr,
             static_cast<ULONGLONG>(Raw->overlapped.Internal));

    PcReport("invoke", "0x%08lX", MFInvokeCallback(Result.Get()));
    Ran = Callback.Wait();
    PcReport("invoke_ran", "%d status 0x%08lX other_thread %d", Ran, Callback.Status,
             Callback.Thread != GetCurrentThreadId());
    Result.Reset();
    PcReport("released", "refs %ld %ld %ld", Object.RefCount, State.RefCount, Callback.RefCount);

    hr = MFCreateAsyncResult(nullptr, nullptr, nullptr, &Result);
    PcReport("create_empty", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Out = reinterpret_cast<IUnknown*>(1);
        hr = Result->GetObject(&Out);
        PcReport("get_object_null", "0x%08lX untouched %d", hr, Out == reinterpret_cast<IUnknown*>(1));
        Out = reinterpret_cast<IUnknown*>(1);
        hr = Result->GetState(&Out);
        PcReport("get_state_null", "0x%08lX untouched %d", hr, Out == reinterpret_cast<IUnknown*>(1));
        Result.Reset();
    }

    /* Results put with Ex keep the status they carry */
    MFCreateAsyncResult(nullptr, &Callback, &State, &Result);
    Result->SetStatus(static_cast<HRESULT>(0x80005678));
    hr = MFPutWorkItemEx(MFASYNC_CALLBACK_QUEUE_STANDARD, Result.Get());
    Ran = Callback.Wait();
    PcReport("put_ex", "0x%08lX ran %d status 0x%08lX state %d", hr, Ran, Callback.Status, Callback.State == &State);
    hr = MFPutWorkItemEx2(MFASYNC_CALLBACK_QUEUE_MULTITHREADED, 3, Result.Get());
    PcReport("put_ex2", "0x%08lX ran %d", hr, Callback.Wait());
    hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_STANDARD, -2, &Callback, nullptr);
    PcReport("put2", "0x%08lX ran %d", hr, Callback.Wait());
    Sleep(50);
    PcReport("put_released", "refs %ld %ld", State.RefCount, Callback.RefCount);

    {
        PcCallback Io(MFASYNC_CALLBACK_QUEUE_IO);
        PcCallback Bad(0x12345);
        PcCallback Failing;

        Failing.ParametersResult = E_NOTIMPL;
        MFCreateAsyncResult(nullptr, &Io, nullptr, &Result);
        hr = MFInvokeCallback(Result.Get());
        PcReport("invoke_io", "0x%08lX ran %d", hr, Io.Wait());
        MFCreateAsyncResult(nullptr, &Bad, nullptr, &Result);
        hr = MFInvokeCallback(Result.Get());
        PcReport("invoke_bad", "0x%08lX ran %d", hr, Bad.Wait(200));
        MFCreateAsyncResult(nullptr, &Failing, nullptr, &Result);
        hr = MFInvokeCallback(Result.Get());
        PcReport("invoke_parameters_fail", "0x%08lX ran %d", hr, Failing.Wait());
        Result.Reset();
    }
}

static
VOID
CALLBACK
PcPeriodic(
    _In_ IUnknown* Context)
{
    InterlockedIncrement(&static_cast<PcUnknown*>(Context)->RefCount);
}

static
VOID
PcWorkQueueTimers(VOID)
{
    BOOLEAN Ran;
    ComPtr<IMFAsyncResult> Result;
    MFWORKITEM_KEY First = 0;
    MFWORKITEM_KEY Key = 0;
    HANDLE Event;
    DWORD PeriodicKey = 0;
    DWORD SecondKey = 0;
    LONG Before;
    HRESULT hr;

    {
        PcCallback Callback;

        hr = MFScheduleWorkItem(&Callback, nullptr, -50, &First);
        PcReport("schedule", "0x%08lX kind 0x%02llX ran %d", hr, First >> 56, Callback.Wait());
        hr = MFScheduleWorkItem(&Callback, nullptr, 40, &Key);
        PcReport("schedule_positive", "0x%08lX step %llu ran %d", hr, Key - First, Callback.Wait());
        hr = MFScheduleWorkItem(&Callback, nullptr, 0, &Key);
        PcReport("schedule_zero", "0x%08lX step %llu ran %d", hr, Key - First, Callback.Wait());
        hr = MFScheduleWorkItem(&Callback, nullptr, -5000, &Key);
        PcReport("schedule_long", "0x%08lX step %llu", hr, Key - First);
        PcReport("cancel", "0x%08lX", MFCancelWorkItem(Key));
        PcReport("cancel_ran", "%d", Callback.Wait(200));
        PcReport("cancel_again", "0x%08lX", MFCancelWorkItem(Key));
        PcReport("cancel_bogus", "0x%08lX", MFCancelWorkItem(0x1234));
        PcReport("cancel_fired", "0x%08lX", MFCancelWorkItem(First));
        hr = MFScheduleWorkItem(&Callback, nullptr, -10, nullptr);
        PcReport("schedule_no_key", "0x%08lX ran %d", hr, Callback.Wait());
    }
    {
        PcCallback Io(MFASYNC_CALLBACK_QUEUE_IO);
        PcCallback Bad(0x12345);

        Key = 7;
        hr = MFScheduleWorkItem(&Io, nullptr, -10, &Key);
        PcReport("schedule_callback_io", "0x%08lX key %llu", hr, Key);
        hr = MFScheduleWorkItem(&Bad, nullptr, -10, &Key);
        PcReport("schedule_callback_bad", "0x%08lX key %llu", hr, Key);
    }

    /* Waiting items finish with S_OK, or with the cancel status when canceled */
    Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    {
        PcCallback Callback;

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        Result->SetStatus(E_FAIL);
        hr = MFPutWaitingWorkItem(Event, 0, Result.Get(), &Key);
        PcReport("waiting", "0x%08lX kind 0x%02llX step %llu", hr, Key >> 56, (Key & 0xFFFFFFFFFFFFFFULL) -
                 (First & 0xFFFFFFFFFFFFFFULL));
        SetEvent(Event);
        Ran = Callback.Wait();
        PcReport("waiting_ran", "%d status 0x%08lX", Ran, Callback.Status);
        PcReport("waiting_cancel_fired", "0x%08lX", MFCancelWorkItem(Key));

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        hr = MFPutWaitingWorkItem(Event, 0, Result.Get(), &Key);
        PcReport("waiting_cancel", "0x%08lX 0x%08lX", hr, MFCancelWorkItem(Key));
        Ran = Callback.Wait();
        PcReport("waiting_cancel_ran", "%d status 0x%08lX", Ran, Callback.Status);

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        hr = MFPutWaitingWorkItem(nullptr, 0, Result.Get(), &Key);
        PcReport("waiting_null", "0x%08lX ran %d", hr, Callback.Wait(300));
        MFCancelWorkItem(Key);
        Callback.Wait();

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        hr = MFPutWaitingWorkItem(Event, 0, Result.Get(), nullptr);
        SetEvent(Event);
        PcReport("waiting_no_key", "0x%08lX ran %d", hr, Callback.Wait());
    }
    {
        PcCallback Io(MFASYNC_CALLBACK_QUEUE_IO);
        PcCallback Bad(0x12345);

        MFCreateAsyncResult(nullptr, &Io, nullptr, &Result);
        PcReport("waiting_callback_io", "0x%08lX", MFPutWaitingWorkItem(Event, 0, Result.Get(), &Key));
        MFCreateAsyncResult(nullptr, &Bad, nullptr, &Result);
        PcReport("waiting_callback_bad", "0x%08lX", MFPutWaitingWorkItem(Event, 0, Result.Get(), &Key));
        Result.Reset();
    }
    CloseHandle(Event);

    {
        /* A callback added without a key stays for the rest of the run, so its context must too */
        static PcUnknown Context;

        hr = MFAddPeriodicCallback(PcPeriodic, &Context, &PeriodicKey);
        PcReport("periodic", "0x%08lX refs %ld", hr, Context.RefCount);
        hr = MFAddPeriodicCallback(PcPeriodic, &Context, &SecondKey);
        PcReport("periodic_second", "0x%08lX step %lu", hr, SecondKey - PeriodicKey);
        Before = Context.RefCount;
        Sleep(200);
        PcReport("periodic_ticks", "%d", Context.RefCount - Before > 10);
        PcReport("periodic_remove", "0x%08lX 0x%08lX", MFRemovePeriodicCallback(PeriodicKey),
                 MFRemovePeriodicCallback(SecondKey));
        Before = Context.RefCount;
        Sleep(60);
        PcReport("periodic_stopped", "%d", Context.RefCount == Before);
        PcReport("periodic_remove_again", "0x%08lX", MFRemovePeriodicCallback(PeriodicKey));
        PcReport("periodic_remove_bogus", "0x%08lX", MFRemovePeriodicCallback(0x12345));
        PcReport("periodic_no_key", "0x%08lX", MFAddPeriodicCallback(PcPeriodic, &Context, nullptr));
        PcReport("periodic_timer", "0x%08lX", MFGetTimerPeriodicity(&PeriodicKey));
        PcReport("periodicity", "%lu", PeriodicKey);
    }
}

static
VOID
PcWorkQueueMmcss(VOID)
{
    HRESULT hrClass;
    DWORD Fresh;
    DWORD Index;
    BOOLEAN Ran;
    HRESULT hrTask;
    HRESULT hrPriority;
    ComPtr<IMFAsyncResult> Result;
    PC_END_UNREGISTER* EndUnregister;
    WCHAR Class[64];
    DWORD Length;
    DWORD Task;
    DWORD Queue;
    DWORD Serial;
    DWORD Shared;
    DWORD Again;
    LONG Priority;
    char Name[64];
    HRESULT hr;

    Task = 0;
    hr = RtwqRegisterPlatformWithMMCSS(L"Bogus", &Task, 0);
    PcReport("platform_bogus", "0x%08lX task %lu", hr, Task);
    Task = 0;
    hr = RtwqRegisterPlatformWithMMCSS(L"Audio", &Task, 3);
    PcReport("platform", "0x%08lX task %d", hr, Task != 0);
    PcReport("platform_again", "0x%08lX", RtwqRegisterPlatformWithMMCSS(L"Capture", &Task, 0));
    for (DWORD Each : { 1u, 2u, 3u, 4u, 5u, 6u, 7u })
    {
        Length = _countof(Class);
        Class[0] = UNICODE_NULL;
        hr = MFGetWorkQueueMMCSSClass(Each, Class, &Length);
        Task = 77;
        Priority = 77;
        hrTask = MFGetWorkQueueMMCSSTaskId(Each, &Task);
        hrPriority = MFGetWorkQueueMMCSSPriority(Each, &Priority);
        sprintf_s(Name, "platform_queue_%lu", Each);
        PcReport(Name, "class 0x%08lX \"%ls\" %lu task 0x%08lX %d priority 0x%08lX %ld", hr, Class, Length, hrTask,
                 Task != 0 && Task != 77, hrPriority, Priority);
    }
    PcReport("platform_unregister", "0x%08lX", RtwqUnregisterPlatformFromMMCSS());
    Length = _countof(Class);
    hr = MFGetWorkQueueMMCSSClass(MFASYNC_CALLBACK_QUEUE_STANDARD, Class, &Length);
    PcReport("platform_after", "0x%08lX \"%ls\"", hr, Class);
    PcReport("platform_unregister_again", "0x%08lX", RtwqUnregisterPlatformFromMMCSS());

    MFAllocateWorkQueue(&Queue);
    Length = _countof(Class);
    Class[0] = L'x';
    Class[1] = UNICODE_NULL;
    hr = MFGetWorkQueueMMCSSClass(Queue, Class, &Length);
    PcReport("class_fresh", "0x%08lX \"%ls\" %lu", hr, Class, Length);
    Task = 77;
    hr = MFGetWorkQueueMMCSSTaskId(Queue, &Task);
    PcReport("task_fresh", "0x%08lX %lu", hr, Task);
    Length = 0;
    hr = MFGetWorkQueueMMCSSClass(Queue, Class, &Length);
    PcReport("class_length_zero", "0x%08lX %lu", hr, Length);
    Length = 0;
    hr = MFGetWorkQueueMMCSSClass(Queue, nullptr, &Length);
    PcReport("class_null_buffer", "0x%08lX %lu", hr, Length);
    PcReport("class_bad_queue", "0x%08lX", MFGetWorkQueueMMCSSClass(0x12345, Class, &Length));

    {
        PcCallback Done;
        PcUnknown State;

        hr = MFBeginRegisterWorkQueueWithMMCSSEx(Queue, L"Pro Audio", 0, 2, &Done, &State);
        Ran = Done.Wait();
        PcReport("begin_register", "0x%08lX ran %d status 0x%08lX state %d", hr, Ran, Done.Status,
                 Done.State == &State);
        Length = _countof(Class);
        hr = MFGetWorkQueueMMCSSClass(Queue, Class, &Length);
        Priority = 77;
        MFGetWorkQueueMMCSSPriority(Queue, &Priority);
        Task = 0;
        PcReport("registered", "0x%08lX \"%ls\" priority %ld task 0x%08lX", hr, Class, Priority,
                 MFGetWorkQueueMMCSSTaskId(Queue, &Task));

        /* Registrations stack, and the class only goes once each one is undone */
        hr = MFBeginRegisterWorkQueueWithMMCSS(Queue, L"Audio", 0, &Done, &State);
        Ran = Done.Wait();
        PcReport("begin_register_again", "0x%08lX ran %d status 0x%08lX", hr, Ran, Done.Status);
        for (Index = 0; Index < 2; Index++)
        {
            hr = MFBeginUnregisterWorkQueueWithMMCSS(Queue, &Done, &State);
            Ran = Done.Wait();
            Length = _countof(Class);
            hrClass = MFGetWorkQueueMMCSSClass(Queue, Class, &Length);
            Task = 77;
            hrTask = MFGetWorkQueueMMCSSTaskId(Queue, &Task);
            sprintf_s(Name, "begin_unregister_%lu", Index);
            PcReport(Name, "0x%08lX ran %d status 0x%08lX class 0x%08lX \"%ls\" task 0x%08lX", hr, Ran, Done.Status,
                     hrClass, Class, hrTask);
        }

        MFAllocateWorkQueue(&Fresh);
        hr = MFBeginRegisterWorkQueueWithMMCSS(Fresh, L"Bogus", 0, &Done, &State);
        Ran = Done.Wait(200);
        PcReport("begin_register_bogus", "0x%08lX ran %d", hr, Ran);
        hr = MFBeginRegisterWorkQueueWithMMCSS(Fresh, nullptr, 0, &Done, &State);
        Ran = Done.Wait(200);
        PcReport("begin_register_null", "0x%08lX ran %d", hr, Ran);
        hr = MFBeginRegisterWorkQueueWithMMCSS(0x12345, L"Audio", 0, &Done, &State);
        PcReport("begin_register_bad_queue", "0x%08lX", hr);
        hr = MFBeginUnregisterWorkQueueWithMMCSS(0x12345, &Done, &State);
        PcReport("begin_unregister_bad_queue", "0x%08lX", hr);

        /* A serial queue takes its class through its parent */
        MFAllocateSerialWorkQueue(Fresh, &Serial);
        hr = MFBeginRegisterWorkQueueWithMMCSS(Serial, L"Audio", 0, &Done, &State);
        Ran = Done.Wait();
        PcReport("begin_register_serial", "0x%08lX ran %d status 0x%08lX", hr, Ran, Done.Status);
        Length = _countof(Class);
        MFGetWorkQueueMMCSSClass(Fresh, Class, &Length);
        PcReport("serial_parent_class", "\"%ls\"", Class);
        hr = MFBeginRegisterWorkQueueWithMMCSS(Serial, L"Capture", 0, &Done, &State);
        Ran = Done.Wait();
        PcReport("begin_register_serial_again", "0x%08lX ran %d status 0x%08lX", hr, Ran, Done.Status);
        hr = MFBeginRegisterWorkQueueWithMMCSS(Fresh, L"Audio", 0, nullptr, nullptr);
        PcReport("begin_register_no_callback", "0x%08lX", hr);
        Sleep(50);
        MFUnlockWorkQueue(Serial);
        MFUnlockWorkQueue(Fresh);

        /* End reads the status the done callback saw */
        MFCreateAsyncResult(nullptr, &Done, nullptr, &Result);
        Result->SetStatus(E_FAIL);
        PcReport("end_register_failed", "0x%08lX", MFEndRegisterWorkQueueWithMMCSS(Result.Get(), &Task));
        PcReport("end_unregister_failed", "0x%08lX", MFEndUnregisterWorkQueueWithMMCSS(Result.Get()));
        EndUnregister = reinterpret_cast<PC_END_UNREGISTER*>(PcRtworkqExport("RtwqEndUnregisterWorkQueueWithMMCSS"));
        if (EndUnregister != nullptr)
            PcReport("rtwq_end_unregister", "0x%08lX", EndUnregister(reinterpret_cast<IRtwqAsyncResult*>(Result.Get())));
        Result.Reset();
    }
    MFUnlockWorkQueue(Queue);

    /* One shared queue per class and base priority */
    Task = 0;
    hr = MFLockSharedWorkQueue(L"Audio", 0, &Task, &Shared);
    PcReport("shared", "0x%08lX task %d private %d", hr, Task != 0, (Shared & 0xFFFF0000) != 0);
    Again = 0;
    Task = 12345;
    hr = MFLockSharedWorkQueue(L"Audio", 0, &Task, &Again);
    PcReport("shared_again", "0x%08lX same %d", hr, Again == Shared);
    hr = MFLockSharedWorkQueue(L"Audio", 5, &Task, &Again);
    PcReport("shared_priority", "0x%08lX same %d", hr, Again == Shared);
    Priority = 77;
    MFGetWorkQueueMMCSSPriority(Again, &Priority);
    PcReport("shared_priority_value", "%ld", Priority);
    MFUnlockWorkQueue(Again);
    hr = MFLockSharedWorkQueue(L"audio", 0, &Task, &Again);
    PcReport("shared_lowercase", "0x%08lX same %d", hr, Again == Shared);
    MFUnlockWorkQueue(Again);
    Length = _countof(Class);
    hr = MFGetWorkQueueMMCSSClass(Shared, Class, &Length);
    PcReport("shared_class", "0x%08lX \"%ls\"", hr, Class);
    PcReport("shared_parallel", "%d", PcRunsInParallel(Shared));
    for (PCWSTR Each : { L"", L"Capture", L"Pro Audio", L"Playback", L"Games", L"Bogus" })
    {
        Task = 0;
        Again = 0;
        hr = MFLockSharedWorkQueue(Each, 0, &Task, &Again);
        WideCharToMultiByte(CP_UTF8, 0, Each, -1, Name, sizeof(Name), nullptr, nullptr);
        PcReport((std::string("shared_class_") + Name).c_str(), "0x%08lX task %d", hr, Task != 0);
        if (SUCCEEDED(hr))
            MFUnlockWorkQueue(Again);
    }
    PcReport("shared_null_task", "0x%08lX", MFLockSharedWorkQueue(L"Audio", 0, nullptr, &Again));
    PcReport("shared_null_class", "0x%08lX", MFLockSharedWorkQueue(nullptr, 0, &Task, &Again));
    PcReport("shared_unlock", "0x%08lX 0x%08lX 0x%08lX", MFUnlockWorkQueue(Shared), MFUnlockWorkQueue(Shared),
             MFUnlockWorkQueue(Shared));
    hr = MFLockSharedWorkQueue(L"Audio", 0, &Task, &Again);
    PcReport("shared_after_free", "0x%08lX same %d", hr, Again == Shared);
    MFUnlockWorkQueue(Again);
}

static
VOID
PcWorkQueueJoin(VOID)
{
    BOOLEAN Ran;
    ComPtr<IMFAsyncResult> Result;
    OVERLAPPED Plain = {};
    MFASYNCRESULT* Raw;
    HANDLE Cookie = nullptr;
    HANDLE Second = nullptr;
    HANDLE File;
    WCHAR Path[MAX_PATH];
    BYTE Data[4096];
    DWORD Done;
    DWORD Queue;
    BOOL Started;
    HRESULT hr;

    MFAllocateWorkQueue(&Queue);
    GetTempPathW(_countof(Path), Path);
    wcscat_s(Path, L"mfplatcheck_join.bin");
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                       FILE_FLAG_OVERLAPPED | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (File == INVALID_HANDLE_VALUE)
    {
        PcReport("file", "failed");
        return;
    }

    memset(Data, 7, sizeof(Data));
    Plain.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    WriteFile(File, Data, sizeof(Data), nullptr, &Plain);
    GetOverlappedResult(File, &Plain, &Done, TRUE);
    CloseHandle(Plain.hEvent);

    hr = RtwqJoinWorkQueue(Queue, File, &Cookie);
    PcReport("join", "0x%08lX cookie %d", hr, Cookie != nullptr);
    PcReport("join_twice", "0x%08lX", RtwqJoinWorkQueue(Queue, File, &Second));
    PcReport("join_other", "0x%08lX", RtwqJoinWorkQueue(MFASYNC_CALLBACK_QUEUE_STANDARD, File, &Second));
    PcReport("join_bad_queue", "0x%08lX", RtwqJoinWorkQueue(0x12345, File, &Second));

    /* The completion lands as the result, and Windows clears the I/O fields once the callback returns */
    {
        PcCallback Callback;

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        Raw = static_cast<MFASYNCRESULT*>(Result.Get());
        Raw->hEvent = reinterpret_cast<HANDLE>(0x55);
        Started = ReadFile(File, Data, 1000, nullptr, &Raw->overlapped);
        PcReport("read", "%d %lu", Started, Started ? 0 : GetLastError());
        Ran = Callback.Wait();
        PcReport("read_ran", "%d status 0x%08lX bytes %lu internal_high %llu", Ran, Callback.Status,
                 Callback.Bytes, static_cast<ULONGLONG>(Callback.InternalHigh));
        Sleep(30);
        PcReport("read_after", "bytes %lu internal_high %llu event %d", Raw->dwBytesTransferred,
                 static_cast<ULONGLONG>(Raw->overlapped.InternalHigh), Raw->hEvent == reinterpret_cast<HANDLE>(0x55));

        MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
        Raw = static_cast<MFASYNCRESULT*>(Result.Get());
        Raw->overlapped.Offset = 100000;
        ReadFile(File, Data, 1000, nullptr, &Raw->overlapped);
        Ran = Callback.Wait();
        PcReport("read_eof", "ran %d status 0x%08lX", Ran, Callback.Status);
        Result.Reset();
    }

    PcReport("unjoin_bogus", "0x%08lX", RtwqUnjoinWorkQueue(Queue, reinterpret_cast<HANDLE>(0x1234)));
    PcReport("unjoin", "0x%08lX", RtwqUnjoinWorkQueue(Queue, Cookie));
    PcReport("unjoin_again", "0x%08lX", RtwqUnjoinWorkQueue(Queue, Cookie));
    CloseHandle(File);

    {
        HANDLE Request = reinterpret_cast<HANDLE>(77);

        PcReport("long_running", "0x%08lX 0x%08lX 0x%08lX", RtwqSetLongRunning(Queue, TRUE),
                 RtwqSetLongRunning(MFASYNC_CALLBACK_QUEUE_STANDARD, TRUE), RtwqSetLongRunning(0x12345, TRUE));
        hr = RtwqSetDeadline(Queue, 10000000, &Request);
        PcReport("deadline", "0x%08lX %d", hr, Request != reinterpret_cast<HANDLE>(77) && Request != nullptr);
        if (SUCCEEDED(hr))
            PcReport("deadline_cancel", "0x%08lX", RtwqCancelDeadline(Request));
        Request = reinterpret_cast<HANDLE>(77);
        hr = RtwqSetDeadline2(MFASYNC_CALLBACK_QUEUE_STANDARD, 10000000, 5000000, &Request);
        PcReport("deadline2", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            RtwqCancelDeadline(Request);
        PcReport("deadline_bad_queue", "0x%08lX", RtwqSetDeadline(0x12345, 10000000, &Request));
        PcReport("deadline_cancel_null", "0x%08lX", RtwqCancelDeadline(nullptr));
    }
    MFUnlockWorkQueue(Queue);
}

/* Platform events only pass on this host because mfplat holds the one sink on both runtimes */
class PcPlatformEvents : public IRtwqPlatformEvents
{
public:
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IRtwqPlatformEvents)))
        {
            *ppvObject = this;
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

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
};

static
VOID
PcWorkQueuePlatform(VOID)
{
    PcPlatformEvents Events;

    PcReport("events_register", "0x%08lX", RtwqRegisterPlatformEvents(&Events));
    PcReport("events_register_null", "0x%08lX", RtwqRegisterPlatformEvents(nullptr));
    PcReport("events_unregister", "0x%08lX", RtwqUnregisterPlatformEvents(&Events));
    PcReport("events_unregister_null", "0x%08lX", RtwqUnregisterPlatformEvents(nullptr));
    PcReport("lock_platform", "0x%08lX 0x%08lX 0x%08lX", MFLockPlatform(), MFUnlockPlatform(), MFUnlockPlatform());
    PcReport("get_platform", "%d", PcRtworkqExport("RtwqGetPlatform") != nullptr);
}

static
VOID
PcReportEvent(
    _In_z_ PCSTR Key,
    _In_opt_ IMFMediaEvent* Event)
{
    MediaEventType Type = 0;
    GUID Extended = GUID_NULL;
    HRESULT Status = S_OK;
    PROPVARIANT Value;
    UINT32 Count = 0;

    if (Event == nullptr)
    {
        PcReport(Key, "(null)");
        return;
    }

    PropVariantInit(&Value);
    Event->GetType(&Type);
    Event->GetExtendedType(&Extended);
    Event->GetStatus(&Status);
    Event->GetValue(&Value);
    Event->GetCount(&Count);
    PcReport(Key, "type %lu extended %s status 0x%08lX value %s count %u", Type, PcGuidName(Extended).c_str(), Status,
             PcValueText(&Value).c_str(), Count);
    PropVariantClear(&Value);
}

/* Ends the BeginGetEvent it was handed and records what it got */
class PcEventCallback : public PcCallback
{
public:
    PcEventCallback() : Queue(nullptr), EndResult(S_OK), Type(0) {}

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* pAsyncResult) override
    {
        ComPtr<IMFMediaEvent> Event;

        Status = pAsyncResult->GetStatus();
        EndResult = Queue->EndGetEvent(pAsyncResult, &Event);
        Type = 0;
        if (Event != nullptr)
            Event->GetType(&Type);
        SetEvent(Done);
        return S_OK;
    }

    IMFMediaEventQueue* Queue;
    HRESULT EndResult;
    MediaEventType Type;
};

static
DWORD
WINAPI
PcQueueLater(
    _In_ LPVOID Context)
{
    Sleep(100);
    static_cast<IMFMediaEventQueue*>(Context)->QueueEventParamVar(MEError, GUID_NULL, S_OK, nullptr);
    return 0;
}

static
DWORD
WINAPI
PcShutdownLater(
    _In_ LPVOID Context)
{
    Sleep(100);
    static_cast<IMFMediaEventQueue*>(Context)->Shutdown();
    return 0;
}

static
VOID
PcWorkQueueEvents(VOID)
{
    BOOLEAN Ran;
    static const GUID Extended = { 0x1234, 0x5678, 0x9abc, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    ComPtr<IMFMediaEventQueue> Queue;
    ComPtr<IMFMediaEvent> Event;
    ComPtr<IMFAsyncResult> Result;
    ComPtr<IUnknown> Unknown;
    PcEventCallback Callback;
    PcUnknown State;
    PROPVARIANT Value;
    HANDLE Thread;
    char Name[32];
    int Index;
    HRESULT hr;

    PropVariantInit(&Value);
    Value.vt = VT_UI4;
    Value.ulVal = 7;
    hr = MFCreateMediaEvent(MEError, Extended, E_FAIL, &Value, &Event);
    PcReport("event", "0x%08lX", hr);
    PcReportEvent("event_fields", Event.Get());
    PcReport("event_qi_marshal", "0x%08lX", Event->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("event_qi_agile", "0x%08lX", Event->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();
    PcReport("event_qi_attributes", "0x%08lX", Event->QueryInterface(IID_IMFAttributes, &Unknown));
    Unknown.Reset();
    PcReport("event_null_out", "0x%08lX", MFCreateMediaEvent(MEError, Extended, E_FAIL, &Value, nullptr));
    Value.vt = VT_I4;
    hr = MFCreateMediaEvent(MEError, GUID_NULL, S_OK, &Value, &Event);
    PcReport("event_i4", "0x%08lX", hr);
    PcReportEvent("event_i4_fields", Event.Get());
    hr = MFCreateMediaEvent(0xFFFFFFFF, GUID_NULL, S_OK, nullptr, &Event);
    PcReportEvent("event_no_value", Event.Get());

    hr = MFCreateEventQueue(&Queue);
    PcReport("queue", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReport("queue_qi_marshal", "0x%08lX", Queue->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("queue_qi_agile", "0x%08lX", Queue->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();
    PcReport("queue_qi_generator", "0x%08lX", Queue->QueryInterface(IID_IMFMediaEventGenerator, &Unknown));
    Unknown.Reset();
    PcReport("get_empty", "0x%08lX", Queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event));

    Value.vt = VT_UI4;
    Value.ulVal = 9;
    PcReport("queue_var", "0x%08lX", Queue->QueueEventParamVar(MESessionStarted, Extended, S_OK, &Value));
    PcReport("queue_var_null", "0x%08lX", Queue->QueueEventParamVar(MESessionStarted, Extended, S_OK, nullptr));
    PcReport("queue_unk", "0x%08lX", Queue->QueueEventParamUnk(MESessionClosed, GUID_NULL, E_ABORT, &State));
    PcReport("queue_unk_null", "0x%08lX", Queue->QueueEventParamUnk(MESessionClosed, GUID_NULL, E_ABORT, nullptr));
    PcReport("queue_null", "0x%08lX", Queue->QueueEvent(nullptr));
    for (Index = 0; Index < 6; Index++)
    {
        Event.Reset();
        hr = Queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event);
        sprintf_s(Name, "get_%d", Index);
        PcReport(Name, "0x%08lX", hr);
        sprintf_s(Name, "get_%d_event", Index);
        if (SUCCEEDED(hr))
            PcReportEvent(Name, Event.Get());
    }
    Event.Reset();
    PcReport("unk_refs", "%ld", State.RefCount);

    Callback.Queue = Queue.Get();
    PcReport("begin", "0x%08lX", Queue->BeginGetEvent(&Callback, &State));
    PcReport("begin_again", "0x%08lX", Queue->BeginGetEvent(&Callback, &State));
    PcReport("get_while_begin", "0x%08lX", Queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event));
    hr = Queue->QueueEventParamVar(MEBufferingStarted, GUID_NULL, S_OK, nullptr);
    Ran = Callback.Wait();
    PcReport("begin_queue", "0x%08lX ran %d status 0x%08lX end 0x%08lX type %lu", hr, Ran, Callback.Status,
             Callback.EndResult, Callback.Type);
    MFCreateAsyncResult(nullptr, &Callback, nullptr, &Result);
    PcReport("end_foreign", "0x%08lX", Queue->EndGetEvent(Result.Get(), &Event));
    Result.Reset();
    Queue->QueueEventParamVar(MEBufferingStopped, GUID_NULL, S_OK, nullptr);
    hr = Queue->BeginGetEvent(&Callback, nullptr);
    Ran = Callback.Wait();
    PcReport("begin_with_queued", "0x%08lX ran %d type %lu", hr, Ran, Callback.Type);
    PcReport("begin_pending", "0x%08lX", Queue->BeginGetEvent(&Callback, nullptr));
    Sleep(30);
    PcReport("callback_refs", "%ld", Callback.RefCount);
    hr = Queue->Shutdown();
    Ran = Callback.Wait(200);
    PcReport("shutdown", "0x%08lX ran %d refs %ld", hr, Ran, Callback.RefCount);
    PcReport("after_shutdown", "0x%08lX 0x%08lX 0x%08lX 0x%08lX", Queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event),
             Queue->BeginGetEvent(&Callback, nullptr), Queue->QueueEventParamVar(MEError, GUID_NULL, S_OK, nullptr),
             Queue->Shutdown());

    /* GetEvent blocks until an event comes or the queue shuts down */
    MFCreateEventQueue(&Queue);
    Thread = CreateThread(nullptr, 0, PcQueueLater, Queue.Get(), 0, nullptr);
    hr = Queue->GetEvent(0, &Event);
    PcReport("blocking_get", "0x%08lX", hr);
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    Thread = CreateThread(nullptr, 0, PcShutdownLater, Queue.Get(), 0, nullptr);
    PcReport("blocking_get_shutdown", "0x%08lX", Queue->GetEvent(0, &Event));
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);

    MFCreateEventQueue(&Queue);
    Queue->QueueEventParamVar(MEError, GUID_NULL, S_OK, nullptr);
    Queue->Shutdown();
    PcReport("get_queued_after_shutdown", "0x%08lX", Queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event));

    {
        PcEventCallback Pending;

        MFCreateEventQueue(&Queue);
        Pending.Queue = Queue.Get();
        Queue->BeginGetEvent(&Pending, nullptr);
        PcReport("release_pending", "refs %ld", Pending.RefCount);
        Queue.Reset();
        Ran = Pending.Wait(200);
        PcReport("released_pending", "refs %ld ran %d", Pending.RefCount, Ran);
    }
}

static
VOID
PcWorkQueueEventBinary(VOID)
{
    PC_EVENT_RESULT* CreateEventResult;
    PC_SERIALIZE_EVENT* Serialize;
    PC_DESERIALIZE_EVENT* Deserialize;
    ComPtr<IMFMediaEvent> Event;
    ComPtr<IMFMediaEvent> Read;
    ComPtr<IMFAttributes> Store;
    ComPtr<IUnknown> Result;
    ComPtr<IMFAsyncResult> AsResult;
    PROPVARIANT Value;
    IUnknown* Out;
    GUID Guid = { 0xaabbccdd, 1, 2, { 3, 4, 5, 6, 7, 8, 9, 10 } };
    ULONG Vector[2] = { 1, 2 };
    BYTE Bytes[3] = { 1, 2, 3 };
    BYTE* Data;
    DWORD Size;
    HRESULT hr;

    CreateEventResult = reinterpret_cast<PC_EVENT_RESULT*>(PcMfplatExport("MFCreateMediaEventResult"));
    Serialize = reinterpret_cast<PC_SERIALIZE_EVENT*>(PcMfplatExport("MFSerializeEvent"));
    Deserialize = reinterpret_cast<PC_DESERIALIZE_EVENT*>(PcMfplatExport("MFDeserializeEvent"));
    if (CreateEventResult == nullptr || Serialize == nullptr || Deserialize == nullptr)
    {
        PcReport("exports", "missing");
        return;
    }

    PropVariantInit(&Value);
    Value.vt = VT_UI4;
    Value.ulVal = 0x77;
    MFCreateMediaEvent(MEError, Guid, E_FAIL, &Value, &Event);
    Event->SetUINT32(MF_EVENT_TOPOLOGY_STATUS, 5);
    Event->SetString(MF_EVENT_SOURCE_ACTUAL_START, L"x");
    MFCreateAttributes(&Store, 0);
    Event->SetUnknown(MF_EVENT_PRESENTATION_TIME_OFFSET, Store.Get());

    hr = CreateEventResult(Event.Get(), reinterpret_cast<IMFAsyncResult**>(Result.GetAddressOf()));
    PcReport("event_result", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReport("event_result_qi", "0x%08lX", Result.As(&AsResult));
        if (AsResult != nullptr)
        {
            Out = nullptr;
            PcReport("event_result_object", "0x%08lX", AsResult->GetObject(&Out));
            if (Out != nullptr)
                Out->Release();
            PcReport("event_result_state", "0x%08lX status 0x%08lX", AsResult->GetState(&Out), AsResult->GetStatus());
        }
    }
    PcReport("event_result_null_out", "0x%08lX", CreateEventResult(Event.Get(), nullptr));
    hr = CreateEventResult(nullptr, reinterpret_cast<IMFAsyncResult**>(Result.ReleaseAndGetAddressOf()));
    PcReport("event_result_null", "0x%08lX", hr);

    Data = nullptr;
    Size = 0;
    hr = Serialize(Event.Get(), &Size, &Data);
    PcReport("serialize", "0x%08lX %lu %s", hr, Size, Data != nullptr ? PcHex(Data, Size).c_str() : "");
    if (SUCCEEDED(hr))
    {
        hr = Deserialize(Data, Size, &Read);
        PcReport("deserialize", "0x%08lX", hr);
        PcReportEvent("deserialize_fields", Read.Get());
        PcReportAttributes("deserialize_items", Read.Get());
        PcReport("deserialize_short", "0x%08lX", Deserialize(Data, Size - 1, &Read));
        PcReport("deserialize_four", "0x%08lX", Deserialize(Data, 4, &Read));
        CoTaskMemFree(Data);
    }

    struct
    {
        PCSTR Name;
        VARTYPE Type;
    } Values[] =
    {
        { "empty", VT_EMPTY }, { "null", VT_NULL }, { "i1", VT_I1 }, { "ui1", VT_UI1 }, { "i2", VT_I2 },
        { "ui2", VT_UI2 }, { "bool", VT_BOOL }, { "i4", VT_I4 }, { "ui4", VT_UI4 }, { "int", VT_INT },
        { "uint", VT_UINT }, { "r4", VT_R4 }, { "error", VT_ERROR }, { "i8", VT_I8 }, { "ui8", VT_UI8 },
        { "r8", VT_R8 }, { "cy", VT_CY }, { "date", VT_DATE }, { "filetime", VT_FILETIME }, { "clsid", VT_CLSID },
        { "lpstr", VT_LPSTR }, { "lpwstr", VT_LPWSTR }, { "bstr", VT_BSTR }, { "blob", VT_BLOB },
        { "vector_ui1", VT_VECTOR | VT_UI1 }, { "vector_ui4", VT_VECTOR | VT_UI4 }, { "unknown_null", VT_UNKNOWN },
    };
    for (const auto& Each : Values)
    {
        PropVariantInit(&Value);
        Value.vt = Each.Type;
        Value.uhVal.QuadPart = 0x1122334455667788ULL;
        switch (Each.Type)
        {
            case VT_CLSID:
                Value.puuid = &Guid;
                break;
            case VT_LPSTR:
                Value.pszVal = const_cast<LPSTR>("ab");
                break;
            case VT_LPWSTR:
                Value.pwszVal = const_cast<LPWSTR>(L"ab");
                break;
            case VT_BSTR:
                Value.bstrVal = SysAllocString(L"ab");
                break;
            case VT_BLOB:
                Value.blob.cbSize = sizeof(Bytes);
                Value.blob.pBlobData = Bytes;
                break;
            case VT_VECTOR | VT_UI1:
                Value.caub.cElems = sizeof(Bytes);
                Value.caub.pElems = Bytes;
                break;
            case VT_VECTOR | VT_UI4:
                Value.caul.cElems = _countof(Vector);
                Value.caul.pElems = Vector;
                break;
            case VT_UNKNOWN:
                Value.punkVal = nullptr;
                break;
        }

        MFCreateMediaEvent(1, GUID_NULL, S_OK, &Value, &Event);
        if (Each.Type == VT_BSTR)
            SysFreeString(Value.bstrVal);
        Data = nullptr;
        Size = 0;
        hr = Serialize(Event.Get(), &Size, &Data);
        PcReport((std::string("value_") + Each.Name).c_str(), "0x%08lX %s", hr,
                 SUCCEEDED(hr) && Size > 36 ? PcHex(Data + 36, Size - 36).c_str() : "");
        if (SUCCEEDED(hr))
        {
            hr = Deserialize(Data, Size, &Read);
            PropVariantInit(&Value);
            if (SUCCEEDED(hr))
                Read->GetValue(&Value);
            PcReport((std::string("value_") + Each.Name + "_read").c_str(), "0x%08lX vt %u", hr, Value.vt);
            PropVariantClear(&Value);
            CoTaskMemFree(Data);
        }
    }

    /* A marshaled object differs per run, so only its framing is compared */
    PropVariantInit(&Value);
    Value.vt = VT_UNKNOWN;
    Value.punkVal = Store.Get();
    MFCreateMediaEvent(1, GUID_NULL, S_OK, &Value, &Event);
    hr = Serialize(Event.Get(), &Size, &Data);
    PcReport("value_unknown", "0x%08lX %lu %s", hr, Size, SUCCEEDED(hr) ? PcHex(Data + 36, 22).c_str() : "");
    if (SUCCEEDED(hr))
    {
        ComPtr<IMFAttributes> Unmarshaled;

        hr = Deserialize(Data, Size, &Read);
        PropVariantInit(&Value);
        if (SUCCEEDED(hr))
            Read->GetValue(&Value);
        if (Value.vt == VT_UNKNOWN && Value.punkVal != nullptr)
            Value.punkVal->QueryInterface(IID_PPV_ARGS(&Unmarshaled));
        PcReport("value_unknown_read", "0x%08lX vt %u same %d", hr, Value.vt, Unmarshaled.Get() == Store.Get());
        PropVariantClear(&Value);
        CoTaskMemFree(Data);
    }
}

static
VOID
PcWorkQueueShutdown(VOID)
{
    PcCallback Scheduled;
    PcCallback Waiting;
    PcCallback After;
    ComPtr<IMFAsyncResult> Result;
    MFWORKITEM_KEY Key;
    HANDLE Event;

    Event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    MFScheduleWorkItem(&Scheduled, nullptr, -3000, &Key);
    MFCreateAsyncResult(nullptr, &Waiting, nullptr, &Result);
    MFPutWaitingWorkItem(Event, 0, Result.Get(), &Key);
    Result.Reset();

    /* Locking the platform does not hold MFShutdown up */
    PcReport("lock_platform", "0x%08lX", MFLockPlatform());
    PcReport("shutdown", "0x%08lX", RtwqShutdown());
    PcReport("put_after_shutdown", "0x%08lX", MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &After, nullptr));
    PcReport("unlock_platform", "0x%08lX", MFUnlockPlatform());
    SetEvent(Event);
    PcReport("pending_ran", "%d %d", Scheduled.Wait(300), Waiting.Wait(300));
    PcReport("shutdown_extra", "0x%08lX", RtwqShutdown());
    PcReport("alloc_after_shutdown", "0x%08lX", MFAllocateWorkQueue(&After.Queue));
    CloseHandle(Event);
}

VOID
PcRunWorkQueues(VOID)
{
    PcWorkQueueBeforeStartup();
    PcWorkQueueStartup();
    PcWorkQueueIds();
    PcWorkQueueThreads();
    PcWorkQueueResults();
    PcWorkQueueTimers();
    PcWorkQueueMmcss();
    PcWorkQueueJoin();
    PcWorkQueuePlatform();
    PcWorkQueueEvents();
    PcWorkQueueEventBinary();
    PcWorkQueueShutdown();
}
