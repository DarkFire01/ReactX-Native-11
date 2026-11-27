/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media events, event queues and the binary form of an event
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

class MpMediaEvent final : public MpAttributes<IMFMediaEvent>
{
public:
    MpMediaEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status) : RefCount(1), Type(Type), ExtendedType(ExtendedType), Status(Status)
    {
        PropVariantInit(&Value);
    }

    HRESULT
    SetValue(
        _In_opt_ const PROPVARIANT* NewValue)
    {
        if (NewValue == nullptr)
            return S_OK;
        return PropVariantCopy(&Value, NewValue);
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetType(
        _Out_ MediaEventType* pmet) override
    {
        if (pmet == nullptr)
            return E_POINTER;
        *pmet = Type;
        return S_OK;
    }

    STDMETHODIMP
    GetExtendedType(
        _Out_ GUID* pguidExtendedType) override
    {
        if (pguidExtendedType == nullptr)
            return E_POINTER;
        *pguidExtendedType = ExtendedType;
        return S_OK;
    }

    STDMETHODIMP
    GetStatus(
        _Out_ HRESULT* phrStatus) override
    {
        if (phrStatus == nullptr)
            return E_POINTER;
        *phrStatus = Status;
        return S_OK;
    }

    STDMETHODIMP
    GetValue(
        _Out_ PROPVARIANT* pvValue) override
    {
        if (pvValue == nullptr)
            return E_POINTER;
        return PropVariantCopy(pvValue, &Value);
    }

private:
    ~MpMediaEvent()
    {
        PropVariantClear(&Value);
    }

    LONG RefCount;
    MediaEventType Type;
    GUID ExtendedType;
    HRESULT Status;
    PROPVARIANT Value;
};

RX_IMPLEMENT_REFCOUNT(MpMediaEvent)

HRESULT
STDMETHODCALLTYPE
MpMediaEvent::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) || IsEqualIID(riid, IID_IMFMediaEvent))
    {
        *ppvObject = static_cast<IMFMediaEvent*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
MpCreateMediaEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value,
    _Outptr_ IMFMediaEvent** Event)
{
    MpMediaEvent* Created;
    HRESULT hr;

    *Event = nullptr;
    Created = new (std::nothrow) MpMediaEvent(Type, ExtendedType, Status);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->SetValue(Value);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Event = Created;
    return S_OK;
}

STDAPI
MFCreateMediaEvent(
    _In_ MediaEventType met,
    _In_ REFGUID guidExtendedType,
    _In_ HRESULT hrStatus,
    _In_opt_ const PROPVARIANT* pvValue,
    _Out_ IMFMediaEvent** ppEvent)
{
    if (ppEvent == nullptr)
        return E_POINTER;
    return MpCreateMediaEvent(met, guidExtendedType, hrStatus, pvValue, ppEvent);
}

/* One queued event, which may be NULL when the caller queued NULL */
typedef struct _MP_QUEUED_EVENT
{
    struct _MP_QUEUED_EVENT* Next;
    IMFMediaEvent* Event;
} MP_QUEUED_EVENT, *PMP_QUEUED_EVENT;

class MpEventQueue final : public IMFMediaEventQueue
{
public:
    MpEventQueue() : RefCount(1), Head(nullptr), Tail(nullptr), PendingCallback(nullptr), PendingState(nullptr),
                     IsShutdown(FALSE), Waiters(0)
    {
        InitializeCriticalSection(&Lock);
        InitializeConditionVariable(&Ready);
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetEvent(
        _In_ DWORD dwFlags,
        _Out_ IMFMediaEvent** ppEvent) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* pCallback,
        _In_opt_ IUnknown* punkState) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* pResult,
        _Out_ IMFMediaEvent** ppEvent) override;

    STDMETHODIMP
    QueueEvent(
        _In_ IMFMediaEvent* pEvent) override;

    STDMETHODIMP
    QueueEventParamVar(
        _In_ MediaEventType met,
        _In_ REFGUID guidExtendedType,
        _In_ HRESULT hrStatus,
        _In_opt_ const PROPVARIANT* pvValue) override;

    STDMETHODIMP
    QueueEventParamUnk(
        _In_ MediaEventType met,
        _In_ REFGUID guidExtendedType,
        _In_ HRESULT hrStatus,
        _In_opt_ IUnknown* pUnk) override;

    STDMETHODIMP
    Shutdown(VOID) override;

private:
    ~MpEventQueue()
    {
        Clear();
        DeleteCriticalSection(&Lock);
    }

    VOID
    Clear(VOID);

    PMP_QUEUED_EVENT
    Pop(VOID);

    HRESULT
    TakePending(
        _Outptr_result_maybenull_ IMFAsyncResult** Result);

    LONG RefCount;
    CRITICAL_SECTION Lock;
    CONDITION_VARIABLE Ready;
    PMP_QUEUED_EVENT Head;
    PMP_QUEUED_EVENT Tail;
    IMFAsyncCallback* PendingCallback;
    IUnknown* PendingState;
    BOOLEAN IsShutdown;
    LONG Waiters;
};

RX_IMPLEMENT_REFCOUNT(MpEventQueue)

HRESULT
STDMETHODCALLTYPE
MpEventQueue::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaEventQueue))
    {
        *ppvObject = static_cast<IMFMediaEventQueue*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

/* Drops every queued event and a pending BeginGetEvent, under the lock */
VOID
MpEventQueue::Clear(VOID)
{
    PMP_QUEUED_EVENT Entry;

    while ((Entry = Pop()) != nullptr)
    {
        if (Entry->Event != nullptr)
            Entry->Event->Release();
        delete Entry;
    }

    if (PendingCallback != nullptr)
    {
        PendingCallback->Release();
        PendingCallback = nullptr;
    }
    if (PendingState != nullptr)
    {
        PendingState->Release();
        PendingState = nullptr;
    }
}

PMP_QUEUED_EVENT
MpEventQueue::Pop(VOID)
{
    PMP_QUEUED_EVENT Entry = Head;

    if (Entry == nullptr)
        return nullptr;

    Head = Entry->Next;
    if (Head == nullptr)
        Tail = nullptr;
    return Entry;
}

/* Pairs the waiting BeginGetEvent with the oldest event; the caller invokes the result outside the lock */
HRESULT
MpEventQueue::TakePending(
    _Outptr_result_maybenull_ IMFAsyncResult** Result)
{
    PMP_QUEUED_EVENT Entry;
    HRESULT hr;

    *Result = nullptr;
    if (PendingCallback == nullptr || Head == nullptr)
        return S_OK;

    Entry = Pop();
    hr = MpCreateAsyncResult(Entry->Event, PendingCallback, PendingState, Result);
    if (Entry->Event != nullptr)
        Entry->Event->Release();
    delete Entry;

    PendingCallback->Release();
    PendingCallback = nullptr;
    if (PendingState != nullptr)
    {
        PendingState->Release();
        PendingState = nullptr;
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::GetEvent(
    _In_ DWORD dwFlags,
    _Out_ IMFMediaEvent** ppEvent)
{
    PMP_QUEUED_EVENT Entry;

    if (ppEvent == nullptr)
        return E_POINTER;

    MpLock Locked(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (PendingCallback != nullptr || Waiters != 0)
        return MF_E_MULTIPLE_SUBSCRIBERS;

    if (Head == nullptr)
    {
        if ((dwFlags & MF_EVENT_FLAG_NO_WAIT) != 0)
            return MF_E_NO_EVENTS_AVAILABLE;

        Waiters++;
        while (Head == nullptr && !IsShutdown)
            SleepConditionVariableCS(&Ready, &Lock, INFINITE);
        Waiters--;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
    }

    Entry = Pop();
    *ppEvent = Entry->Event;
    delete Entry;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::BeginGetEvent(
    _In_ IMFAsyncCallback* pCallback,
    _In_opt_ IUnknown* punkState)
{
    IMFAsyncResult* Result;
    HRESULT hr;

    if (pCallback == nullptr)
        return E_POINTER;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }

    /* A second BeginGetEvent before the first completed is a success that changes nothing */
    if (PendingCallback != nullptr)
    {
        LeaveCriticalSection(&Lock);
        return MF_S_MULTIPLE_BEGIN;
    }
    if (Waiters != 0)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_MULTIPLE_SUBSCRIBERS;
    }

    pCallback->AddRef();
    PendingCallback = pCallback;
    if (punkState != nullptr)
        punkState->AddRef();
    PendingState = punkState;

    hr = TakePending(&Result);
    LeaveCriticalSection(&Lock);

    if (Result != nullptr)
    {
        hr = MpInvokeCallback(Result);
        Result->Release();
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::EndGetEvent(
    _In_ IMFAsyncResult* pResult,
    _Out_ IMFMediaEvent** ppEvent)
{
    IUnknown* Object;
    HRESULT hr;

    if (pResult == nullptr || ppEvent == nullptr)
        return E_POINTER;

    /* The result of a completed BeginGetEvent carries its event as the object */
    if (FAILED(pResult->GetObject(&Object)))
        return E_FAIL;
    hr = Object->QueryInterface(IID_IMFMediaEvent, reinterpret_cast<void**>(ppEvent));
    Object->Release();
    return SUCCEEDED(hr) ? S_OK : E_FAIL;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::QueueEvent(
    _In_ IMFMediaEvent* pEvent)
{
    PMP_QUEUED_EVENT Entry;
    IMFAsyncResult* Result;
    HRESULT hr;

    Entry = new (std::nothrow) MP_QUEUED_EVENT;
    if (Entry == nullptr)
        return E_OUTOFMEMORY;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        delete Entry;
        return MF_E_SHUTDOWN;
    }

    Entry->Next = nullptr;
    Entry->Event = pEvent;
    if (pEvent != nullptr)
        pEvent->AddRef();
    if (Tail != nullptr)
        Tail->Next = Entry;
    else
        Head = Entry;
    Tail = Entry;

    hr = TakePending(&Result);
    WakeConditionVariable(&Ready);
    LeaveCriticalSection(&Lock);

    if (Result != nullptr)
    {
        hr = MpInvokeCallback(Result);
        Result->Release();
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::QueueEventParamVar(
    _In_ MediaEventType met,
    _In_ REFGUID guidExtendedType,
    _In_ HRESULT hrStatus,
    _In_opt_ const PROPVARIANT* pvValue)
{
    IMFMediaEvent* Event;
    HRESULT hr;

    hr = MpCreateMediaEvent(met, guidExtendedType, hrStatus, pvValue, &Event);
    if (FAILED(hr))
        return hr;

    hr = QueueEvent(Event);
    Event->Release();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::QueueEventParamUnk(
    _In_ MediaEventType met,
    _In_ REFGUID guidExtendedType,
    _In_ HRESULT hrStatus,
    _In_opt_ IUnknown* pUnk)
{
    PROPVARIANT Value;

    /* A NULL object makes an event without a value */
    if (pUnk == nullptr)
        return QueueEventParamVar(met, guidExtendedType, hrStatus, nullptr);

    Value.vt = VT_UNKNOWN;
    Value.wReserved1 = Value.wReserved2 = Value.wReserved3 = 0;
    Value.punkVal = pUnk;
    return QueueEventParamVar(met, guidExtendedType, hrStatus, &Value);
}

HRESULT
STDMETHODCALLTYPE
MpEventQueue::Shutdown(VOID)
{
    /* A pending BeginGetEvent is dropped without its callback running */
    MpLock Locked(&Lock);
    if (!IsShutdown)
    {
        IsShutdown = TRUE;
        Clear();
        WakeAllConditionVariable(&Ready);
    }
    return S_OK;
}

STDAPI
MFCreateEventQueue(
    _Out_ IMFMediaEventQueue** ppMediaEventQueue)
{
    if (ppMediaEventQueue == nullptr)
        return E_POINTER;

    *ppMediaEventQueue = new (std::nothrow) MpEventQueue;
    return *ppMediaEventQueue != nullptr ? S_OK : E_OUTOFMEMORY;
}

/*
 * What MFCreateMediaEventResult hands out. Event generators in the Windows
 * sources fill in the state, link the result into their own list and take the
 * event back by offset, so the fields below sit where theirs do.
 */
class MpEventResult final : public MFASYNCRESULT
{
public:
    explicit
    MpEventResult(
        _In_opt_ IUnknown* Held)
    {
        ZeroMemory(&overlapped, sizeof(overlapped));
        pCallback = nullptr;
        hrStatusResult = S_OK;
        dwBytesTransferred = 0;
        hEvent = nullptr;
        Spare = nullptr;
        RefCount = 1;
        Object = nullptr;
        State = nullptr;
        Flags[0] = Flags[1] = 0;
        ZeroMemory(Pool, sizeof(Pool));
        Link.Flink = Link.Blink = nullptr;
        Event = Held;
        if (Held != nullptr)
            Held->AddRef();
#ifdef _WIN64
        static_assert(FIELD_OFFSET(MpEventResult, State) == 0x58, "state moved");
        static_assert(FIELD_OFFSET(MpEventResult, Link) == 0x80, "link moved");
        static_assert(FIELD_OFFSET(MpEventResult, Event) == 0x90, "event moved");
#endif
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncResult))
        {
            *ppvObject = static_cast<IMFAsyncResult*>(this);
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
        if (State == nullptr)
            return E_POINTER;
        *ppunkState = State;
        State->AddRef();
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
        if (Object == nullptr)
            return E_POINTER;
        *ppObject = Object;
        Object->AddRef();
        return S_OK;
    }

    STDMETHODIMP_(IUnknown*)
    GetStateNoAddRef(VOID) override
    {
        return State;
    }

private:
    ~MpEventResult()
    {
        if (pCallback != nullptr)
            pCallback->Release();
        if (Object != nullptr)
            Object->Release();
        if (State != nullptr)
            State->Release();
        if (Event != nullptr)
            Event->Release();
        if (hEvent != nullptr)
            CloseHandle(hEvent);
    }

    PVOID Spare;
    LONG RefCount;
    IUnknown* Object;
    IUnknown* State;
    DWORD Flags[2];
    PVOID Pool[3];
    LIST_ENTRY Link;
    IUnknown* Event;
};

EXTERN_C
HRESULT
WINAPI
MFCreateMediaEventResult(
    _In_opt_ IUnknown* Object,
    _Outptr_ IMFAsyncResult** Result)
{
    if (Result == nullptr)
        return E_POINTER;

    *Result = new (std::nothrow) MpEventResult(Object);
    return *Result != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* Appends bytes to a buffer that grows as needed */
static
HRESULT
MpAppend(
    _Inout_ BYTE** Buffer,
    _Inout_ DWORD* Size,
    _Inout_ DWORD* Capacity,
    _In_reads_bytes_opt_(Length) const VOID* Data,
    _In_ DWORD Length)
{
    BYTE* Grown;
    DWORD NewCapacity;

    if (Length > MAXDWORD - *Size)
        return E_OUTOFMEMORY;

    if (*Size + Length > *Capacity)
    {
        NewCapacity = *Capacity == 0 ? 256 : *Capacity;
        while (NewCapacity < *Size + Length)
            NewCapacity *= 2;
        Grown = static_cast<BYTE*>(CoTaskMemRealloc(*Buffer, NewCapacity));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        *Buffer = Grown;
        *Capacity = NewCapacity;
    }

    if (Length != 0)
        memcpy(*Buffer + *Size, Data, Length);
    *Size += Length;
    return S_OK;
}

static
HRESULT
MpAppendDword(
    _Inout_ BYTE** Buffer,
    _Inout_ DWORD* Size,
    _Inout_ DWORD* Capacity,
    _In_ DWORD Value)
{
    return MpAppend(Buffer, Size, Capacity, &Value, sizeof(Value));
}

/* Bytes of one element of the fixed size types, or zero for the rest */
static
DWORD
MpScalarSize(
    _In_ VARTYPE Type)
{
    switch (Type)
    {
        case VT_I1:
        case VT_UI1:
            return 1;
        case VT_I2:
        case VT_UI2:
        case VT_BOOL:
            return 2;
        case VT_I4:
        case VT_UI4:
        case VT_INT:
        case VT_UINT:
        case VT_R4:
        case VT_ERROR:
            return 4;
        case VT_I8:
        case VT_UI8:
        case VT_R8:
        case VT_CY:
        case VT_DATE:
        case VT_FILETIME:
            return 8;
        case VT_CLSID:
            return sizeof(GUID);
        default:
            return 0;
    }
}

/* An IUnknown value travels as a flag, then its marshaled form as attribute streams carry it */
static
HRESULT
MpWriteUnknown(
    _In_opt_ IUnknown* Unknown,
    _Inout_ BYTE** Buffer,
    _Inout_ DWORD* Size,
    _Inout_ DWORD* Capacity)
{
    IStream* Stream;
    HGLOBAL Memory = nullptr;
    STATSTG Stat = {};
    DWORD Header[4];
    HRESULT hr;

    if (Unknown == nullptr)
        return MpAppendDword(Buffer, Size, Capacity, 0);

    hr = CreateStreamOnHGlobal(nullptr, TRUE, &Stream);
    if (FAILED(hr))
        return hr;

    hr = CoMarshalInterface(Stream, IID_IUnknown, Unknown, MSHCTX_LOCAL, nullptr, MSHLFLAGS_NORMAL);
    if (SUCCEEDED(hr))
        hr = Stream->Stat(&Stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr))
        hr = GetHGlobalFromStream(Stream, &Memory);
    if (SUCCEEDED(hr))
    {
        Header[0] = 1;
        Header[1] = 1;
        Header[2] = Stat.cbSize.LowPart;
        Header[3] = 0;
        hr = MpAppendDword(Buffer, Size, Capacity, 1);
        if (SUCCEEDED(hr))
            hr = MpAppend(Buffer, Size, Capacity, Header, sizeof(Header));
        if (SUCCEEDED(hr))
        {
            hr = MpAppend(Buffer, Size, Capacity, GlobalLock(Memory), Stat.cbSize.LowPart);
            GlobalUnlock(Memory);
        }
    }
    Stream->Release();
    return hr;
}

HRESULT
MpWriteEventValue(
    _In_ const PROPVARIANT* Value,
    _Inout_ BYTE** Buffer,
    _Inout_ DWORD* Size,
    _Inout_ DWORD* Capacity)
{
    VARTYPE Element = Value->vt & ~VT_VECTOR;
    DWORD Length;
    HRESULT hr;

    hr = MpAppend(Buffer, Size, Capacity, &Value->vt, sizeof(Value->vt));
    if (FAILED(hr))
        return hr;

    if ((Value->vt & VT_VECTOR) != 0)
    {
        if (MpScalarSize(Element) == 0)
            return E_INVALIDARG;
        hr = MpAppendDword(Buffer, Size, Capacity, Value->cac.cElems);
        if (SUCCEEDED(hr))
            hr = MpAppend(Buffer, Size, Capacity, Value->cac.pElems, Value->cac.cElems * MpScalarSize(Element));
        return hr;
    }

    switch (Value->vt)
    {
        case VT_EMPTY:
        case VT_NULL:
            return S_OK;
        case VT_CLSID:
            return MpAppend(Buffer, Size, Capacity, Value->puuid, sizeof(GUID));
        case VT_LPSTR:
            Length = Value->pszVal != nullptr ? static_cast<DWORD>(strlen(Value->pszVal)) + 1 : 1;
            hr = MpAppendDword(Buffer, Size, Capacity, Length);
            if (SUCCEEDED(hr))
                hr = MpAppend(Buffer, Size, Capacity, Value->pszVal != nullptr ? Value->pszVal : "", Length);
            return hr;
        case VT_LPWSTR:
            Length = (Value->pwszVal != nullptr ? static_cast<DWORD>(wcslen(Value->pwszVal)) + 1 : 1) * sizeof(WCHAR);
            hr = MpAppendDword(Buffer, Size, Capacity, Length);
            if (SUCCEEDED(hr))
                hr = MpAppend(Buffer, Size, Capacity, Value->pwszVal != nullptr ? Value->pwszVal : L"", Length);
            return hr;
        case VT_BSTR:
            Length = SysStringByteLen(Value->bstrVal);
            hr = MpAppendDword(Buffer, Size, Capacity, Length);
            if (SUCCEEDED(hr))
                hr = MpAppend(Buffer, Size, Capacity, Value->bstrVal, Length);
            return hr;
        case VT_BLOB:
            hr = MpAppendDword(Buffer, Size, Capacity, Value->blob.cbSize);
            if (SUCCEEDED(hr))
                hr = MpAppend(Buffer, Size, Capacity, Value->blob.pBlobData, Value->blob.cbSize);
            return hr;
        case VT_UNKNOWN:
            return MpWriteUnknown(Value->punkVal, Buffer, Size, Capacity);
        default:
            if (MpScalarSize(Value->vt) == 0)
                return E_INVALIDARG;
            return MpAppend(Buffer, Size, Capacity, &Value->bVal, MpScalarSize(Value->vt));
    }
}

/* Copies Length bytes out of the buffer, failing on a short one */
static
HRESULT
MpTake(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Inout_ DWORD* Offset,
    _Out_writes_bytes_(Length) VOID* Data,
    _In_ DWORD Length)
{
    if (*Offset > Size || Length > Size - *Offset)
        return E_INVALIDARG;
    memcpy(Data, Buffer + *Offset, Length);
    *Offset += Length;
    return S_OK;
}

/* Copies a counted run of bytes into a new CoTaskMem block */
static
HRESULT
MpTakeAllocated(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Inout_ DWORD* Offset,
    _In_ DWORD Length,
    _Outptr_result_bytebuffer_(Length) VOID** Data)
{
    VOID* Copy;
    HRESULT hr;

    if (*Offset > Size || Length > Size - *Offset)
        return E_INVALIDARG;

    Copy = CoTaskMemAlloc(Length != 0 ? Length : 1);
    if (Copy == nullptr)
        return E_OUTOFMEMORY;
    hr = MpTake(Buffer, Size, Offset, Copy, Length);
    *Data = Copy;
    return hr;
}

static
HRESULT
MpReadUnknown(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Inout_ DWORD* Offset,
    _Outptr_result_maybenull_ IUnknown** Unknown)
{
    IStream* Stream;
    HGLOBAL Memory;
    DWORD Header[4];
    DWORD Present;
    HRESULT hr;

    *Unknown = nullptr;
    hr = MpTake(Buffer, Size, Offset, &Present, sizeof(Present));
    if (FAILED(hr) || Present == 0)
        return hr;

    hr = MpTake(Buffer, Size, Offset, Header, sizeof(Header));
    if (FAILED(hr))
        return hr;
    if (*Offset > Size || Header[2] > Size - *Offset)
        return E_INVALIDARG;

    Memory = GlobalAlloc(GMEM_MOVEABLE, Header[2]);
    if (Memory == nullptr)
        return E_OUTOFMEMORY;
    memcpy(GlobalLock(Memory), Buffer + *Offset, Header[2]);
    GlobalUnlock(Memory);
    *Offset += Header[2];

    hr = CreateStreamOnHGlobal(Memory, TRUE, &Stream);
    if (FAILED(hr))
    {
        GlobalFree(Memory);
        return hr;
    }
    hr = CoUnmarshalInterface(Stream, IID_IUnknown, reinterpret_cast<void**>(Unknown));
    Stream->Release();
    return hr;
}

HRESULT
MpReadEventValue(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Inout_ DWORD* Offset,
    _Out_ PROPVARIANT* Value)
{
    VARTYPE Type;
    VARTYPE Element;
    DWORD Length;
    HRESULT hr;

    PropVariantInit(Value);
    hr = MpTake(Buffer, Size, Offset, &Type, sizeof(Type));
    if (FAILED(hr))
        return hr;

    Element = Type & ~VT_VECTOR;
    if ((Type & VT_VECTOR) != 0)
    {
        if (MpScalarSize(Element) == 0)
            return E_INVALIDARG;
        hr = MpTake(Buffer, Size, Offset, &Length, sizeof(Length));
        if (SUCCEEDED(hr) && Length > (Size - *Offset) / MpScalarSize(Element))
            hr = E_INVALIDARG;
        if (SUCCEEDED(hr))
            hr = MpTakeAllocated(Buffer, Size, Offset, Length * MpScalarSize(Element),
                                 reinterpret_cast<VOID**>(&Value->cac.pElems));
        if (FAILED(hr))
            return hr;
        Value->cac.cElems = Length;
        Value->vt = Type;
        return S_OK;
    }

    switch (Type)
    {
        case VT_EMPTY:
        case VT_NULL:
            break;
        case VT_CLSID:
            hr = MpTakeAllocated(Buffer, Size, Offset, sizeof(GUID), reinterpret_cast<VOID**>(&Value->puuid));
            break;
        case VT_LPSTR:
        case VT_LPWSTR:
            hr = MpTake(Buffer, Size, Offset, &Length, sizeof(Length));
            if (SUCCEEDED(hr))
                hr = MpTakeAllocated(Buffer, Size, Offset, Length, reinterpret_cast<VOID**>(&Value->pszVal));
            break;
        case VT_BSTR:
            hr = MpTake(Buffer, Size, Offset, &Length, sizeof(Length));
            if (SUCCEEDED(hr) && Length > Size - *Offset)
                hr = E_INVALIDARG;
            if (SUCCEEDED(hr))
            {
                Value->bstrVal = SysAllocStringByteLen(reinterpret_cast<LPCSTR>(Buffer + *Offset), Length);
                if (Value->bstrVal == nullptr)
                    hr = E_OUTOFMEMORY;
                *Offset += Length;
            }
            break;
        case VT_BLOB:
            hr = MpTake(Buffer, Size, Offset, &Length, sizeof(Length));
            if (SUCCEEDED(hr))
                hr = MpTakeAllocated(Buffer, Size, Offset, Length, reinterpret_cast<VOID**>(&Value->blob.pBlobData));
            Value->blob.cbSize = Length;
            break;
        case VT_UNKNOWN:
            hr = MpReadUnknown(Buffer, Size, Offset, &Value->punkVal);
            break;
        default:
            if (MpScalarSize(Type) == 0)
                return E_INVALIDARG;
            hr = MpTake(Buffer, Size, Offset, &Value->bVal, MpScalarSize(Type));
            break;
    }

    if (FAILED(hr))
    {
        Value->vt = Type;
        PropVariantClear(Value);
        return hr;
    }
    Value->vt = Type;
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFSerializeEvent(
    _In_ IMFMediaEvent* Event,
    _Out_ DWORD* Size,
    _Outptr_result_bytebuffer_(*Size) BYTE** Buffer)
{
    PROPVARIANT Value;
    MediaEventType Type = MEUnknown;
    GUID Extended = GUID_NULL;
    HRESULT Status = S_OK;
    BYTE* Data = nullptr;
    DWORD Used = 0;
    DWORD Capacity = 0;
    UINT8* Blob = nullptr;
    UINT32 BlobSize = 0;
    HRESULT hr;

    if (Event == nullptr || Size == nullptr || Buffer == nullptr)
        return E_POINTER;

    PropVariantInit(&Value);
    hr = Event->GetType(&Type);
    if (SUCCEEDED(hr))
        hr = Event->GetExtendedType(&Extended);
    if (SUCCEEDED(hr))
        hr = Event->GetStatus(&Status);
    if (SUCCEEDED(hr))
        hr = Event->GetValue(&Value);
    if (FAILED(hr))
        return hr;

    /* Type, extended type and status, the attribute blob with its size, a reserved DWORD, then the value */
    Event->LockStore();
    hr = MFGetAttributesAsBlobSize(Event, &BlobSize);
    if (SUCCEEDED(hr))
    {
        Blob = static_cast<UINT8*>(CoTaskMemAlloc(BlobSize));
        hr = Blob != nullptr ? MFGetAttributesAsBlob(Event, Blob, BlobSize) : E_OUTOFMEMORY;
    }
    Event->UnlockStore();

    if (SUCCEEDED(hr))
        hr = MpAppendDword(&Data, &Used, &Capacity, Type);
    if (SUCCEEDED(hr))
        hr = MpAppend(&Data, &Used, &Capacity, &Extended, sizeof(Extended));
    if (SUCCEEDED(hr))
        hr = MpAppendDword(&Data, &Used, &Capacity, static_cast<DWORD>(Status));
    if (SUCCEEDED(hr))
        hr = MpAppendDword(&Data, &Used, &Capacity, BlobSize);
    if (SUCCEEDED(hr))
        hr = MpAppend(&Data, &Used, &Capacity, Blob, BlobSize);
    CoTaskMemFree(Blob);

    if (SUCCEEDED(hr))
        hr = MpAppendDword(&Data, &Used, &Capacity, 0);
    if (SUCCEEDED(hr))
        hr = MpWriteEventValue(&Value, &Data, &Used, &Capacity);
    PropVariantClear(&Value);

    if (FAILED(hr))
    {
        CoTaskMemFree(Data);
        return hr;
    }

    *Buffer = Data;
    *Size = Used;
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFDeserializeEvent(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Outptr_ IMFMediaEvent** Event)
{
    IMFMediaEvent* Created;
    PROPVARIANT Value;
    DWORD Offset = 0;
    DWORD Type = 0;
    GUID Extended = GUID_NULL;
    DWORD Status = 0;
    DWORD BlobSize = 0;
    DWORD Reserved;
    DWORD BlobOffset;
    HRESULT hr;

    if (Buffer == nullptr || Event == nullptr)
        return E_POINTER;

    hr = MpTake(Buffer, Size, &Offset, &Type, sizeof(Type));
    if (SUCCEEDED(hr))
        hr = MpTake(Buffer, Size, &Offset, &Extended, sizeof(Extended));
    if (SUCCEEDED(hr))
        hr = MpTake(Buffer, Size, &Offset, &Status, sizeof(Status));
    if (SUCCEEDED(hr))
        hr = MpTake(Buffer, Size, &Offset, &BlobSize, sizeof(BlobSize));
    if (SUCCEEDED(hr) && BlobSize > Size - Offset)
        hr = E_INVALIDARG;
    if (FAILED(hr))
        return hr;

    BlobOffset = Offset;
    Offset += BlobSize;
    hr = MpTake(Buffer, Size, &Offset, &Reserved, sizeof(Reserved));
    if (SUCCEEDED(hr))
        hr = MpReadEventValue(Buffer, Size, &Offset, &Value);
    if (FAILED(hr))
        return hr;

    hr = MpCreateMediaEvent(Type, Extended, static_cast<HRESULT>(Status), &Value, &Created);
    PropVariantClear(&Value);
    if (FAILED(hr))
        return hr;

    hr = MFInitAttributesFromBlob(Created, Buffer + BlobOffset, BlobSize);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Event = Created;
    return S_OK;
}
