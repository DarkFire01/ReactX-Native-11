/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Samples and tracked samples
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <vector>

/* Answered only by samples from this module, for combining and splitting them */
static const GUID MpSampleIdentity = { 0xd8595e3c, 0xcc9c, 0x4b4e, { 0xa4, 0x6e, 0x97, 0x2d, 0x6e, 0x73, 0x7f, 0x26 } };

/* One sample folded into another by MFCombineSamples */
typedef struct _MP_COMBINED_PART
{
    LONGLONG Time;
    LONGLONG Duration;
    DWORD Buffers;
} MP_COMBINED_PART;

/* A list of buffers with timing, on an attribute store; tracked ones report back to an allocator */
class MpSample final : public MpAttributes<IMFSample>, public IMFTrackedSample
{
public:
    explicit
    MpSample(
        _In_ BOOLEAN Tracked) : RefCount(1), Tracked(Tracked), Time(0), Duration(0), HasTime(FALSE),
                                HasDuration(FALSE), Flags(0), Buffers(nullptr), BufferCount(0), BufferCapacity(0),
                                Result(nullptr)
    {
    }

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFSample */
    STDMETHODIMP
    GetSampleFlags(
        _Out_ DWORD* pdwSampleFlags) override
    {
        MpLock Guard(&Attributes.Section);

        if (pdwSampleFlags == nullptr)
            return E_POINTER;

        *pdwSampleFlags = Flags;
        return S_OK;
    }

    STDMETHODIMP
    SetSampleFlags(
        _In_ DWORD dwSampleFlags) override
    {
        MpLock Guard(&Attributes.Section);

        Flags = dwSampleFlags;
        return S_OK;
    }

    STDMETHODIMP
    GetSampleTime(
        _Out_ LONGLONG* phnsSampleTime) override
    {
        MpLock Guard(&Attributes.Section);

        if (phnsSampleTime == nullptr)
            return E_POINTER;
        if (!HasTime)
            return MF_E_NO_SAMPLE_TIMESTAMP;

        *phnsSampleTime = Time;
        return S_OK;
    }

    STDMETHODIMP
    SetSampleTime(
        _In_ LONGLONG hnsSampleTime) override
    {
        MpLock Guard(&Attributes.Section);

        Time = hnsSampleTime;
        HasTime = TRUE;
        return S_OK;
    }

    STDMETHODIMP
    GetSampleDuration(
        _Out_ LONGLONG* phnsSampleDuration) override
    {
        MpLock Guard(&Attributes.Section);

        if (phnsSampleDuration == nullptr)
            return E_POINTER;
        if (!HasDuration)
            return MF_E_NO_SAMPLE_DURATION;

        *phnsSampleDuration = Duration;
        return S_OK;
    }

    STDMETHODIMP
    SetSampleDuration(
        _In_ LONGLONG hnsSampleDuration) override
    {
        MpLock Guard(&Attributes.Section);

        Duration = hnsSampleDuration;
        HasDuration = TRUE;
        return S_OK;
    }

    STDMETHODIMP
    GetBufferCount(
        _Out_ DWORD* pdwBufferCount) override
    {
        MpLock Guard(&Attributes.Section);

        if (pdwBufferCount == nullptr)
            return E_POINTER;

        *pdwBufferCount = BufferCount;
        return S_OK;
    }

    STDMETHODIMP
    GetBufferByIndex(
        _In_ DWORD dwIndex,
        _Out_ IMFMediaBuffer** ppBuffer) override
    {
        MpLock Guard(&Attributes.Section);

        if (ppBuffer == nullptr)
            return E_POINTER;
        if (dwIndex >= BufferCount)
            return E_INVALIDARG;

        *ppBuffer = Buffers[dwIndex];
        (*ppBuffer)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    ConvertToContiguousBuffer(
        _Out_ IMFMediaBuffer** ppBuffer) override;

    STDMETHODIMP
    AddBuffer(
        _In_ IMFMediaBuffer* pBuffer) override;

    STDMETHODIMP
    RemoveBufferByIndex(
        _In_ DWORD dwIndex) override;

    STDMETHODIMP
    RemoveAllBuffers(VOID) override;

    STDMETHODIMP
    GetTotalLength(
        _Out_ DWORD* pcbTotalLength) override;

    STDMETHODIMP
    CopyToBuffer(
        _In_ IMFMediaBuffer* pBuffer) override;

    /* IMFTrackedSample */
    STDMETHODIMP
    SetAllocator(
        _In_ IMFAsyncCallback* pSampleAllocator,
        _In_opt_ IUnknown* pUnkState) override;

    HRESULT
    Combine(
        _In_ IMFSample* Other,
        _In_ DWORD MaxDurationMs,
        _Out_ BOOL* Merged);

    HRESULT
    Split(
        _Out_writes_to_(MaxCount, *Count) IMFSample** Samples,
        _In_ DWORD MaxCount,
        _Out_ DWORD* Count);

private:
    ~MpSample()
    {
        if (Tracked)
            SetBufferParents(FALSE);
        DropBuffers();
        CoTaskMemFree(Buffers);
    }

    /* Points the buffers back at this sample, or clears that */
    VOID
    SetBufferParents(
        _In_ BOOLEAN Attach);

    VOID
    DropBuffers(VOID);

    HRESULT
    Total(
        _Out_ DWORD* Length);

    LONG RefCount;
    BOOLEAN Tracked;
    LONGLONG Time;
    LONGLONG Duration;
    BOOLEAN HasTime;
    BOOLEAN HasDuration;
    DWORD Flags;
    IMFMediaBuffer** Buffers;
    DWORD BufferCount;
    DWORD BufferCapacity;
    IMFAsyncResult* Result;
    std::vector<MP_COMBINED_PART> Parts;
};

HRESULT
STDMETHODCALLTYPE
MpSample::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) || IsEqualIID(riid, IID_IMFSample))
        *ppvObject = static_cast<IMFSample*>(this);
    else if (Tracked && IsEqualIID(riid, IID_IMFTrackedSample))
        *ppvObject = static_cast<IMFTrackedSample*>(this);
    else if (IsEqualIID(riid, MpSampleIdentity))
        *ppvObject = this;
    else
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
MpSample::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
MpSample::Release(VOID)
{
    IMFAsyncResult* Pending;
    IMFAsyncCallback* Callback;
    DWORD CallbackFlags = 0;
    DWORD Queue = 0;
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
    {
        delete this;
        return 0;
    }

    /* The one reference left belongs to the pending result: hand the sample back to its allocator */
    if (Count == 1 && Tracked)
    {
        Pending = static_cast<IMFAsyncResult*>(InterlockedExchangePointer(reinterpret_cast<PVOID*>(&Result), nullptr));
        if (Pending == nullptr)
            return Count;

        /* The result keeps the allocator callback in its public layout */
        SetBufferParents(FALSE);
        Pending->SetStatus(S_OK);
        Callback = reinterpret_cast<MFASYNCRESULT*>(Pending)->pCallback;
        if (Callback == nullptr || FAILED(Callback->GetParameters(&CallbackFlags, &Queue)))
            Queue = MFASYNC_CALLBACK_QUEUE_STANDARD;
        RtwqPutWorkItem(Queue, 0, reinterpret_cast<IRtwqAsyncResult*>(Pending));
        Pending->Release();
    }
    return Count;
}

VOID
MpSample::SetBufferParents(
    _In_ BOOLEAN Attach)
{
    IMpParentedBuffer* Parented;
    DWORD Index;

    for (Index = 0; Index < BufferCount; Index++)
    {
        if (FAILED(Buffers[Index]->QueryInterface(__uuidof(IMpParentedBuffer), reinterpret_cast<void**>(&Parented))))
            continue;
        Parented->SetParent(Attach ? static_cast<IMFSample*>(this) : nullptr);
        Parented->Release();
    }
}

VOID
MpSample::DropBuffers(VOID)
{
    DWORD Index;

    for (Index = 0; Index < BufferCount; Index++)
        Buffers[Index]->Release();
    BufferCount = 0;
}

HRESULT
MpSample::Total(
    _Out_ DWORD* Length)
{
    DWORD Index;
    DWORD Current;
    DWORD Sum = 0;
    HRESULT hr;

    for (Index = 0; Index < BufferCount; Index++)
    {
        hr = Buffers[Index]->GetCurrentLength(&Current);
        if (FAILED(hr))
            return hr;
        if (Sum + Current < Sum)
            return E_UNEXPECTED;
        Sum += Current;
    }

    *Length = Sum;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSample::GetTotalLength(
    _Out_ DWORD* pcbTotalLength)
{
    MpLock Guard(&Attributes.Section);

    if (pcbTotalLength == nullptr)
        return E_POINTER;

    return Total(pcbTotalLength);
}

HRESULT
STDMETHODCALLTYPE
MpSample::AddBuffer(
    _In_ IMFMediaBuffer* pBuffer)
{
    MpLock Guard(&Attributes.Section);
    IMpParentedBuffer* Parented;
    IMFMediaBuffer** Grown;

    if (pBuffer == nullptr)
        return E_INVALIDARG;

    if (BufferCount == BufferCapacity)
    {
        DWORD NewCapacity = BufferCapacity == 0 ? 2 : BufferCapacity * 2;

        Grown = static_cast<IMFMediaBuffer**>(CoTaskMemRealloc(Buffers, NewCapacity * sizeof(*Buffers)));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        Buffers = Grown;
        BufferCapacity = NewCapacity;
    }

    pBuffer->AddRef();
    Buffers[BufferCount++] = pBuffer;

    /* A buffer joining a sample its allocator waits for keeps the sample out too */
    if (Result != nullptr &&
        SUCCEEDED(pBuffer->QueryInterface(__uuidof(IMpParentedBuffer), reinterpret_cast<void**>(&Parented))))
    {
        Parented->SetParent(static_cast<IMFSample*>(this));
        Parented->Release();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSample::RemoveBufferByIndex(
    _In_ DWORD dwIndex)
{
    IMFMediaBuffer* Removed;
    IMpParentedBuffer* Parented;

    {
        MpLock Guard(&Attributes.Section);

        if (dwIndex >= BufferCount)
            return E_INVALIDARG;

        Removed = Buffers[dwIndex];
        memmove(&Buffers[dwIndex], &Buffers[dwIndex + 1], (BufferCount - dwIndex - 1) * sizeof(*Buffers));
        BufferCount--;
    }

    if (Tracked && SUCCEEDED(Removed->QueryInterface(__uuidof(IMpParentedBuffer), reinterpret_cast<void**>(&Parented))))
    {
        Parented->SetParent(nullptr);
        Parented->Release();
    }
    Removed->Release();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSample::RemoveAllBuffers(VOID)
{
    IMFMediaBuffer** Removed;
    DWORD Count;
    DWORD Index;

    {
        MpLock Guard(&Attributes.Section);

        Removed = Buffers;
        Count = BufferCount;
        Buffers = nullptr;
        BufferCount = 0;
        BufferCapacity = 0;
    }

    /* Released outside the lock, as a buffer letting go of its parent can come back here */
    for (Index = 0; Index < Count; Index++)
    {
        IMpParentedBuffer* Parented;

        if (Tracked &&
            SUCCEEDED(Removed[Index]->QueryInterface(__uuidof(IMpParentedBuffer), reinterpret_cast<void**>(&Parented))))
        {
            Parented->SetParent(nullptr);
            Parented->Release();
        }
        Removed[Index]->Release();
    }
    CoTaskMemFree(Removed);
    return S_OK;
}

/* Appends the current data of each buffer to Data, which holds Size bytes */
static
HRESULT
MpGatherBuffers(
    _In_reads_(Count) IMFMediaBuffer* const* Buffers,
    _In_ DWORD Count,
    _Out_writes_bytes_(Size) BYTE* Data,
    _In_ DWORD Size)
{
    DWORD Index;
    DWORD Offset = 0;
    DWORD Current;
    BYTE* Source;
    HRESULT hr;

    for (Index = 0; Index < Count; Index++)
    {
        hr = Buffers[Index]->Lock(&Source, nullptr, &Current);
        if (FAILED(hr))
            return hr;
        if (Current > Size - Offset)
            Current = Size - Offset;
        memcpy(Data + Offset, Source, Current);
        Buffers[Index]->Unlock();
        Offset += Current;
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSample::ConvertToContiguousBuffer(
    _Out_ IMFMediaBuffer** ppBuffer)
{
    MpLock Guard(&Attributes.Section);
    IMFMediaBuffer* Joined;
    BYTE* Data;
    DWORD Length;
    HRESULT hr;

    if (ppBuffer == nullptr)
        return E_POINTER;
    if (BufferCount == 0)
        return E_UNEXPECTED;

    if (BufferCount == 1)
    {
        *ppBuffer = Buffers[0];
        (*ppBuffer)->AddRef();
        return S_OK;
    }

    hr = Total(&Length);
    if (FAILED(hr))
        return hr;
    hr = MpCreateMemoryBuffer(Length, 1, &Joined);
    if (FAILED(hr))
        return hr;

    hr = Joined->Lock(&Data, nullptr, nullptr);
    if (SUCCEEDED(hr))
    {
        hr = MpGatherBuffers(Buffers, BufferCount, Data, Length);
        Joined->Unlock();
    }
    if (SUCCEEDED(hr))
        hr = Joined->SetCurrentLength(Length);
    if (FAILED(hr))
    {
        Joined->Release();
        return hr;
    }

    /* The joined buffer takes the place of the pieces */
    DropBuffers();
    Joined->AddRef();
    Buffers[0] = Joined;
    BufferCount = 1;
    if (Result != nullptr)
        SetBufferParents(TRUE);

    *ppBuffer = Joined;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSample::CopyToBuffer(
    _In_ IMFMediaBuffer* pBuffer)
{
    MpLock Guard(&Attributes.Section);
    BYTE* Data;
    DWORD Max;
    DWORD Length;
    HRESULT hr;

    if (pBuffer == nullptr)
        return E_POINTER;

    hr = Total(&Length);
    if (FAILED(hr))
        return hr;

    hr = pBuffer->Lock(&Data, &Max, nullptr);
    if (FAILED(hr))
        return hr;
    if (Max < Length)
    {
        pBuffer->Unlock();
        return MF_E_BUFFERTOOSMALL;
    }
    hr = MpGatherBuffers(Buffers, BufferCount, Data, Length);
    pBuffer->Unlock();
    if (FAILED(hr))
        return hr;
    return pBuffer->SetCurrentLength(Length);
}

HRESULT
STDMETHODCALLTYPE
MpSample::SetAllocator(
    _In_ IMFAsyncCallback* pSampleAllocator,
    _In_opt_ IUnknown* pUnkState)
{
    MpLock Guard(&Attributes.Section);
    IRtwqAsyncResult* Created;
    HRESULT hr;

    if (pSampleAllocator == nullptr)
        return E_POINTER;
    if (Result != nullptr)
        return MF_E_NOTACCEPTING;

    /* The result holds the sample as its object, the reference the allocator gets back */
    hr = RtwqCreateAsyncResult(static_cast<IMFSample*>(this), reinterpret_cast<IRtwqAsyncCallback*>(pSampleAllocator),
                               pUnkState, &Created);
    if (FAILED(hr))
        return hr;

    Result = reinterpret_cast<IMFAsyncResult*>(Created);
    SetBufferParents(TRUE);
    return S_OK;
}

HRESULT
MpCreateSample(
    _Outptr_ IMFSample** Sample)
{
    *Sample = new (std::nothrow) MpSample(FALSE);
    return *Sample != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDAPI
MFCreateSample(
    _Out_ IMFSample** ppIMFSample)
{
    if (ppIMFSample == nullptr)
        return E_POINTER;

    return MpCreateSample(ppIMFSample);
}

STDAPI
MFCreateTrackedSample(
    _Outptr_ IMFTrackedSample** ppMFSample)
{
    MpSample* Sample;

    if (ppMFSample == nullptr)
        return E_POINTER;

    Sample = new (std::nothrow) MpSample(TRUE);
    if (Sample == nullptr)
        return E_OUTOFMEMORY;

    *ppMFSample = static_cast<IMFTrackedSample*>(Sample);
    return S_OK;
}

HRESULT
MpSample::Combine(
    _In_ IMFSample* Other,
    _In_ DWORD MaxDurationMs,
    _Out_ BOOL* Merged)
{
    IMFMediaBuffer* Buffer;
    LONGLONG OtherTime;
    LONGLONG OtherDuration;
    DWORD OtherBuffers;
    DWORD Index;
    HRESULT hr;

    *Merged = FALSE;
    if (FAILED(Other->GetSampleTime(&OtherTime)) || FAILED(Other->GetSampleDuration(&OtherDuration)) ||
        FAILED(Other->GetBufferCount(&OtherBuffers)))
    {
        return S_OK;
    }

    MpLock Guard(&Attributes.Section);

    /* Both need timing, and together they have to fit the duration asked for */
    if (!HasTime || !HasDuration)
        return S_OK;
    if (Duration + OtherDuration > static_cast<LONGLONG>(MaxDurationMs) * 10000)
        return S_OK;

    if (Parts.empty())
        Parts.push_back({ Time, Duration, BufferCount });
    for (Index = 0; Index < OtherBuffers; Index++)
    {
        hr = Other->GetBufferByIndex(Index, &Buffer);
        if (FAILED(hr))
            return hr;
        hr = AddBuffer(Buffer);
        Buffer->Release();
        if (FAILED(hr))
            return hr;
    }
    Parts.push_back({ OtherTime, OtherDuration, OtherBuffers });
    Duration += OtherDuration;
    *Merged = TRUE;
    return S_OK;
}

HRESULT
MpSample::Split(
    _Out_writes_to_(MaxCount, *Count) IMFSample** Samples,
    _In_ DWORD MaxCount,
    _Out_ DWORD* Count)
{
    MpLock Guard(&Attributes.Section);
    IMFSample* Piece;
    DWORD First;
    DWORD Index;
    DWORD Buffer;
    DWORD Made;
    HRESULT hr;

    *Count = 0;
    if (Parts.empty())
        return S_OK;
    if (Parts.size() > MaxCount)
        return MF_E_BUFFERTOOSMALL;

    /* The first part stays in this sample, the rest move to new ones */
    First = Parts[0].Buffers;
    Made = 1;
    for (Index = 1; Index < Parts.size(); Index++)
    {
        hr = MpCreateSample(&Piece);
        if (FAILED(hr))
            break;
        Piece->SetSampleTime(Parts[Index].Time);
        Piece->SetSampleDuration(Parts[Index].Duration);
        Piece->SetSampleFlags(Flags);
        Attributes.CopyAllItems(Piece);
        for (Buffer = 0; Buffer < Parts[Index].Buffers && First < BufferCount; Buffer++)
        {
            Piece->AddBuffer(Buffers[First]);
            Buffers[First]->Release();
            memmove(&Buffers[First], &Buffers[First + 1], (BufferCount - First - 1) * sizeof(*Buffers));
            BufferCount--;
        }
        Samples[Made++] = Piece;
    }

    Duration = Parts[0].Duration;
    Parts.resize(1);
    AddRef();
    Samples[0] = static_cast<IMFSample*>(this);
    *Count = Made;
    return S_OK;
}

/* The mfplat sample behind an interface, referenced, or nullptr for a foreign one */
static
MpSample*
MpSampleFromInterface(
    _In_ IMFSample* Sample)
{
    MpSample* Ours;

    if (FAILED(Sample->QueryInterface(MpSampleIdentity, reinterpret_cast<void**>(&Ours))))
        return nullptr;
    return Ours;
}

STDAPI
MFCombineSamples(
    _In_ IMFSample* pSample,
    _In_ IMFSample* pSampleToAdd,
    _In_ DWORD dwMaxMergedDurationInMS,
    _Out_ BOOL* pMerged)
{
    MpSample* Ours;
    HRESULT hr;

    if (pSample == nullptr || pSampleToAdd == nullptr || pMerged == nullptr)
        return E_POINTER;

    *pMerged = FALSE;
    Ours = MpSampleFromInterface(pSample);
    if (Ours == nullptr)
        return E_INVALIDARG;

    hr = Ours->Combine(pSampleToAdd, dwMaxMergedDurationInMS, pMerged);
    Ours->Release();
    return hr;
}

STDAPI
MFSplitSample(
    _In_ IMFSample* pSample,
    _Out_writes_to_(dwOutputSampleMaxCount, *pdwOutputSampleCount) IMFSample** pOutputSamples,
    _In_ DWORD dwOutputSampleMaxCount,
    _Out_ DWORD* pdwOutputSampleCount)
{
    MpSample* Ours;
    HRESULT hr;

    if (pSample == nullptr || pOutputSamples == nullptr || pdwOutputSampleCount == nullptr)
        return E_POINTER;

    *pdwOutputSampleCount = 0;
    Ours = MpSampleFromInterface(pSample);
    if (Ours == nullptr)
        return E_INVALIDARG;

    hr = Ours->Split(pOutputSamples, dwOutputSampleMaxCount, pdwOutputSampleCount);
    Ours->Release();
    return hr;
}
