/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     System memory buffers and windows into other buffers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <mediaobj.h>

DWORD MpMinimumAlignment;

/* Rounds an alignment request up to a power of two, zero meaning none */
static
DWORD
MpRoundAlignment(
    _In_ DWORD Request)
{
    DWORD Value = Request - 1;

    Value |= Value >> 1;
    Value |= Value >> 2;
    Value |= Value >> 4;
    Value |= Value >> 8;
    Value |= Value >> 16;
    return Value + 1;
}

/* A block of system memory with a current length */
class MpMemoryBuffer final : public IMFMediaBuffer, public IMpParentedBuffer
{
public:
    MpMemoryBuffer(
        _In_ BYTE* Allocation,
        _In_ BYTE* Data,
        _In_ DWORD MaxLength) : RefCount(1), Allocation(Allocation), Data(Data), MaxLength(MaxLength),
                                CurrentLength(0)
    {
    }

    RX_DECLARE_IUNKNOWN

    VOID
    STDMETHODCALLTYPE
    SetParent(
        _In_opt_ IUnknown* NewParent) override
    {
        Parent.Set(NewParent, static_cast<ULONG>(ReadNoFence(&RefCount)));
    }

    STDMETHODIMP
    Lock(
        _Outptr_result_bytebuffer_to_(*pcbMaxLength, *pcbCurrentLength) BYTE** ppbBuffer,
        _Out_opt_ DWORD* pcbMaxLength,
        _Out_opt_ DWORD* pcbCurrentLength) override
    {
        if (ppbBuffer == nullptr)
            return E_POINTER;

        *ppbBuffer = Data;
        if (pcbMaxLength != nullptr)
            *pcbMaxLength = MaxLength;
        if (pcbCurrentLength != nullptr)
            *pcbCurrentLength = ReadNoFence(reinterpret_cast<volatile LONG*>(&CurrentLength));
        return S_OK;
    }

    STDMETHODIMP
    Unlock(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    GetCurrentLength(
        _Out_ DWORD* pcbCurrentLength) override
    {
        if (pcbCurrentLength == nullptr)
            return E_POINTER;

        *pcbCurrentLength = ReadNoFence(reinterpret_cast<volatile LONG*>(&CurrentLength));
        return S_OK;
    }

    STDMETHODIMP
    SetCurrentLength(
        _In_ DWORD cbCurrentLength) override
    {
        if (cbCurrentLength > MaxLength)
            return E_INVALIDARG;

        WriteNoFence(reinterpret_cast<volatile LONG*>(&CurrentLength), static_cast<LONG>(cbCurrentLength));
        return S_OK;
    }

    STDMETHODIMP
    GetMaxLength(
        _Out_ DWORD* pcbMaxLength) override
    {
        if (pcbMaxLength == nullptr)
            return E_POINTER;

        *pcbMaxLength = MaxLength;
        return S_OK;
    }

private:
    ~MpMemoryBuffer()
    {
        delete[] Allocation;
    }

    LONG RefCount;
    MpBufferParent Parent;
    BYTE* Allocation;
    BYTE* Data;
    DWORD MaxLength;
    DWORD CurrentLength;
};

ULONG
STDMETHODCALLTYPE
MpMemoryBuffer::AddRef(VOID)
{
    ULONG Count = InterlockedIncrement(&RefCount);

    Parent.OnAddRef(Count);
    return Count;
}

ULONG
STDMETHODCALLTYPE
MpMemoryBuffer::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    Parent.OnRelease(Count);
    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
STDMETHODCALLTYPE
MpMemoryBuffer::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaBuffer))
    {
        *ppvObject = static_cast<IMFMediaBuffer*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, __uuidof(IMpParentedBuffer)))
    {
        *ppvObject = static_cast<IMpParentedBuffer*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
MpCreateMemoryBuffer(
    _In_ DWORD MaxLength,
    _In_ DWORD Alignment,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    BYTE* Allocation;
    BYTE* Data;
    DWORD Mask;
    DWORD Floor = MpMinimumAlignment;

    /* The process wide minimum wins over a smaller request and pads the length too */
    if (Floor > Alignment)
        Alignment = Floor;
    Mask = Alignment != 0 ? Alignment - 1 : 0;
    if (Floor != 0)
        MaxLength = (MaxLength + Mask) & ~Mask;
    if (MaxLength + Mask < Mask)
        return E_FAIL;

    Allocation = new (std::nothrow) BYTE[MaxLength + Mask];
    if (Allocation == nullptr)
        return E_OUTOFMEMORY;
    if (Buffer == nullptr)
    {
        delete[] Allocation;
        return E_POINTER;
    }

    Data = reinterpret_cast<BYTE*>((reinterpret_cast<ULONG_PTR>(Allocation) + Mask) & ~static_cast<ULONG_PTR>(Mask));
    *Buffer = new (std::nothrow) MpMemoryBuffer(Allocation, Data, MaxLength);
    if (*Buffer == nullptr)
    {
        delete[] Allocation;
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

STDAPI
MFCreateMemoryBuffer(
    _In_ DWORD cbMaxLength,
    _Out_ IMFMediaBuffer** ppBuffer)
{
    return MpCreateMemoryBuffer(cbMaxLength, 1, ppBuffer);
}

STDAPI
MFCreateAlignedMemoryBuffer(
    _In_ DWORD cbMaxLength,
    _In_ DWORD cbAligment,
    _Out_ IMFMediaBuffer** ppBuffer)
{
    /* The argument is an alignment mask, which a power of two above it covers */
    return MpCreateMemoryBuffer(cbMaxLength, MpRoundAlignment(cbAligment), ppBuffer);
}

/* A window of another buffer, from an offset to a length */
class MpWrapperBuffer final : public IMFMediaBuffer, public IMpParentedBuffer
{
public:
    MpWrapperBuffer(
        _In_ IMFMediaBuffer* Source,
        _In_ DWORD Offset,
        _In_ DWORD Length) : RefCount(1), Inner(Source), Offset(Offset), MaxLength(Length), CurrentLength(Length)
    {
    }

    RX_DECLARE_IUNKNOWN

    VOID
    STDMETHODCALLTYPE
    SetParent(
        _In_opt_ IUnknown* NewParent) override
    {
        Parent.Set(NewParent, static_cast<ULONG>(ReadNoFence(&RefCount)));
    }

    STDMETHODIMP
    Lock(
        _Outptr_result_bytebuffer_to_(*pcbMaxLength, *pcbCurrentLength) BYTE** ppbBuffer,
        _Out_opt_ DWORD* pcbMaxLength,
        _Out_opt_ DWORD* pcbCurrentLength) override
    {
        BYTE* Data;
        HRESULT hr;

        if (ppbBuffer == nullptr)
            return E_POINTER;

        hr = Inner->Lock(&Data, nullptr, nullptr);
        if (FAILED(hr))
            return hr;

        *ppbBuffer = Data + Offset;
        if (pcbMaxLength != nullptr)
            *pcbMaxLength = MaxLength;
        if (pcbCurrentLength != nullptr)
            *pcbCurrentLength = CurrentLength;
        return S_OK;
    }

    STDMETHODIMP
    Unlock(VOID) override
    {
        Inner->Unlock();
        return S_OK;
    }

    STDMETHODIMP
    GetCurrentLength(
        _Out_ DWORD* pcbCurrentLength) override
    {
        if (pcbCurrentLength == nullptr)
            return E_POINTER;

        *pcbCurrentLength = CurrentLength;
        return S_OK;
    }

    STDMETHODIMP
    SetCurrentLength(
        _In_ DWORD cbCurrentLength) override
    {
        if (cbCurrentLength > MaxLength)
            return E_INVALIDARG;

        CurrentLength = cbCurrentLength;
        return S_OK;
    }

    STDMETHODIMP
    GetMaxLength(
        _Out_ DWORD* pcbMaxLength) override
    {
        if (pcbMaxLength == nullptr)
            return E_POINTER;

        *pcbMaxLength = MaxLength;
        return S_OK;
    }

private:
    ~MpWrapperBuffer() = default;

    LONG RefCount;
    MpBufferParent Parent;
    RxComPtr<IMFMediaBuffer> Inner;
    DWORD Offset;
    DWORD MaxLength;
    DWORD CurrentLength;
};

ULONG
STDMETHODCALLTYPE
MpWrapperBuffer::AddRef(VOID)
{
    ULONG Count = InterlockedIncrement(&RefCount);

    Parent.OnAddRef(Count);
    return Count;
}

ULONG
STDMETHODCALLTYPE
MpWrapperBuffer::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    Parent.OnRelease(Count);
    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
STDMETHODCALLTYPE
MpWrapperBuffer::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaBuffer))
    {
        *ppvObject = static_cast<IMFMediaBuffer*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, __uuidof(IMpParentedBuffer)))
    {
        *ppvObject = static_cast<IMpParentedBuffer*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

STDAPI
MFCreateMediaBufferWrapper(
    _In_ IMFMediaBuffer* pBuffer,
    _In_ DWORD cbOffset,
    _In_ DWORD dwLength,
    _Out_ IMFMediaBuffer** ppBuffer)
{
    DWORD Current;
    HRESULT hr;

    if (pBuffer == nullptr || ppBuffer == nullptr)
        return E_POINTER;

    /* The window has to lie in the data the parent holds now */
    hr = pBuffer->GetCurrentLength(&Current);
    if (FAILED(hr))
        return hr;
    if (cbOffset > Current || dwLength > Current - cbOffset)
        return E_OUTOFMEMORY;

    *ppBuffer = new (std::nothrow) MpWrapperBuffer(pBuffer, cbOffset, dwLength);
    return *ppBuffer != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* IMediaBuffer for DMOs on a range of a Media Foundation buffer */
class MpLegacyBuffer final : public IMediaBuffer
{
public:
    MpLegacyBuffer(
        _In_opt_ IMFSample* Sample,
        _In_ IMFMediaBuffer* Buffer,
        _In_ DWORD Offset) : RefCount(1), Sample(Sample), Buffer(Buffer), Offset(Offset)
    {
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    SetLength(
        _In_ DWORD cbLength) override
    {
        return Buffer->SetCurrentLength(cbLength + Offset);
    }

    STDMETHODIMP
    GetMaxLength(
        _Out_ DWORD* pcbMaxLength) override
    {
        DWORD Max;
        HRESULT hr;

        if (pcbMaxLength == nullptr)
            return E_POINTER;

        hr = Buffer->GetMaxLength(&Max);
        if (FAILED(hr))
            return hr;
        *pcbMaxLength = Max - Offset;
        return S_OK;
    }

    STDMETHODIMP
    GetBufferAndLength(
        _Outptr_opt_result_bytebuffer_(*pcbLength) BYTE** ppBuffer,
        _Out_opt_ DWORD* pcbLength) override
    {
        BYTE* Data;
        DWORD Current;
        HRESULT hr;

        if (ppBuffer == nullptr && pcbLength == nullptr)
            return S_OK;

        /* The pointer stays good while this object lives, as DMOs expect */
        hr = Buffer->Lock(&Data, nullptr, &Current);
        if (FAILED(hr))
            return hr;
        Buffer->Unlock();

        if (ppBuffer != nullptr)
            *ppBuffer = Data + Offset;
        if (pcbLength != nullptr)
            *pcbLength = Current > Offset ? Current - Offset : 0;
        return S_OK;
    }

private:
    ~MpLegacyBuffer() = default;

    LONG RefCount;
    RxComPtr<IMFSample> Sample;
    RxComPtr<IMFMediaBuffer> Buffer;
    DWORD Offset;
};

RX_IMPLEMENT_REFCOUNT(MpLegacyBuffer)

HRESULT
STDMETHODCALLTYPE
MpLegacyBuffer::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IMediaBuffer)))
    {
        *ppvObject = static_cast<IMediaBuffer*>(this);
        AddRef();
        return S_OK;
    }

    /* The sample the buffer came from answers for itself */
    if (Sample.Get() != nullptr && IsEqualIID(riid, IID_IMFSample))
        return Sample->QueryInterface(riid, ppvObject);

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

STDAPI
MFCreateLegacyMediaBufferOnMFMediaBuffer(
    _In_opt_ IMFSample* pSample,
    _In_ IMFMediaBuffer* pMFMediaBuffer,
    _In_ DWORD cbOffset,
    _Outptr_ IMediaBuffer** ppMediaBuffer)
{
    DWORD Max;
    HRESULT hr;

    if (pMFMediaBuffer == nullptr || ppMediaBuffer == nullptr)
        return E_POINTER;

    hr = pMFMediaBuffer->GetMaxLength(&Max);
    if (FAILED(hr))
        return hr;
    if (cbOffset > Max)
        return E_INVALIDARG;

    *ppMediaBuffer = new (std::nothrow) MpLegacyBuffer(pSample, pMFMediaBuffer, cbOffset);
    return *ppMediaBuffer != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* Audio buffers hold the duration at the average rate, rounded to milliseconds, plus this and one block */
#define MP_AUDIO_BUFFER_PADDING 16

static
HRESULT
MpCreateBufferFromMediaType(
    _In_ IMFMediaType* MediaType,
    _In_ LONGLONG Duration,
    _In_ DWORD MinLength,
    _In_ DWORD MinAlignment,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 AverageBytes = 0;
    UINT32 BlockAlign = 0;
    UINT32 ImageSize;
    INT32 Stride = 0;
    UINT64 Length;
    GUID Major;
    GUID Subtype;
    HRESULT hr;

    if (MediaType == nullptr || Buffer == nullptr)
        return E_INVALIDARG;

    hr = MediaType->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    if (FAILED(hr))
        return hr;

    if (IsEqualGUID(Major, MFMediaType_Video))
    {
        hr = MediaType->GetGUID(MF_MT_SUBTYPE, &Subtype);
        if (SUCCEEDED(hr))
            hr = MFGetAttributeSize(MediaType, MF_MT_FRAME_SIZE, &Width, &Height);
        if (SUCCEEDED(hr))
            hr = MFCalculateImageSize(Subtype, Width, Height, &ImageSize);
        if (FAILED(hr))
            return hr;

        /* Video gets a 2D buffer, bottom up when the default stride says so */
        MediaType->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32*>(&Stride));
        return MpCreate2DMemoryBuffer(Width, Height, Subtype.Data1, Stride < 0, Buffer);
    }

    if (IsEqualGUID(Major, MFMediaType_Audio))
    {
        MediaType->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &AverageBytes);
        MediaType->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &BlockAlign);
        Length = static_cast<UINT64>(AverageBytes) * static_cast<UINT64>(Duration > 0 ? Duration / 10000 : 0) / 1000;
        Length += MP_AUDIO_BUFFER_PADDING + BlockAlign;
        if (Length < MinLength)
            Length = MinLength;
        if (Length > MAXDWORD)
            return E_INVALIDARG;
        return MFCreateAlignedMemoryBuffer(static_cast<DWORD>(Length), MinAlignment, Buffer);
    }

    /* Anything else needs the caller to say how much */
    if (MinLength == 0)
        return E_INVALIDARG;
    return MFCreateAlignedMemoryBuffer(MinLength, MinAlignment, Buffer);
}

STDAPI
MFCreateMediaBufferFromMediaType(
    _In_ IMFMediaType* pMediaType,
    _In_ LONGLONG llDuration,
    _In_ DWORD dwMinLength,
    _In_ DWORD dwMinAlignment,
    _Outptr_ IMFMediaBuffer** ppBuffer)
{
    return MpCreateBufferFromMediaType(pMediaType, llDuration, dwMinLength, dwMinAlignment, ppBuffer);
}

/* The shared memory flavor; this build hands out the same private memory buffers */
EXTERN_C
HRESULT
WINAPI
MFCreateSharedMemoryMediaBufferFromMediaType(
    _In_ IMFMediaType* pMediaType,
    _In_ LONGLONG llDuration,
    _In_ DWORD dwMinLength,
    _In_ DWORD dwMinAlignment,
    _Outptr_ IMFMediaBuffer** ppBuffer)
{
    return MpCreateBufferFromMediaType(pMediaType, llDuration, dwMinLength, dwMinAlignment, ppBuffer);
}

/* Exports that stay unimplemented, with the argument checks Windows makes first */
EXTERN_C
HRESULT
WINAPI
MFCreateAlignedSharedMemoryBuffer(
    _In_ DWORD MaxLength,
    _In_ DWORD Alignment,
    _In_opt_ HANDLE Section,
    _In_ DWORD Flags,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    UNREFERENCED_PARAMETER(MaxLength);
    UNREFERENCED_PARAMETER(Alignment);
    UNREFERENCED_PARAMETER(Section);
    UNREFERENCED_PARAMETER(Flags);

    RX_UNIMPLEMENTED();
    if (Buffer == nullptr)
        return E_POINTER;
    *Buffer = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateMemoryBufferFromRawBuffer(
    _In_ BYTE* Data,
    _In_ DWORD MaxLength,
    _In_ DWORD CurrentLength,
    _In_opt_ IUnknown* Owner,
    _In_ DWORD Flags,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(MaxLength);
    UNREFERENCED_PARAMETER(CurrentLength);
    UNREFERENCED_PARAMETER(Owner);
    UNREFERENCED_PARAMETER(Flags);

    RX_UNIMPLEMENTED();
    if (Buffer != nullptr)
        *Buffer = nullptr;
    return E_NOTIMPL;
}

STDAPI
MFCreateDXGICrossAdapterBuffer(
    _In_ REFIID riid,
    _In_ IUnknown* punkDevice,
    _In_ IMFMediaType* pMediaType,
    _In_ UINT uSubresource,
    _COM_Outptr_ IMFMediaBuffer** ppBuffer)
{
    UNREFERENCED_PARAMETER(riid);
    UNREFERENCED_PARAMETER(punkDevice);
    UNREFERENCED_PARAMETER(pMediaType);
    UNREFERENCED_PARAMETER(uSubresource);

    RX_UNIMPLEMENTED();
    if (ppBuffer == nullptr)
        return E_POINTER;
    *ppBuffer = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateStagingSurfaceWrapper(
    _In_ IUnknown* Surface,
    _In_ UINT Subresource,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    UNREFERENCED_PARAMETER(Surface);
    UNREFERENCED_PARAMETER(Subresource);

    RX_UNIMPLEMENTED();
    if (Buffer == nullptr)
        return E_POINTER;
    *Buffer = nullptr;
    return E_NOTIMPL;
}

STDAPI
MFCreateMuxStreamSample(
    _In_ IMFCollection* pSamplesToMux,
    _COM_Outptr_ IMFSample** ppMuxSample)
{
    UNREFERENCED_PARAMETER(pSamplesToMux);

    RX_UNIMPLEMENTED();
    if (ppMuxSample == nullptr)
        return E_INVALIDARG;
    *ppMuxSample = nullptr;
    return E_NOTIMPL;
}
