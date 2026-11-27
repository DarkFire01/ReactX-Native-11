/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     2D buffers, their layouts and the contiguous view of them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <d3d9types.h>

/* Planar formats: the second region pitch divisor, its row divisor, its multiplier and the pitch alignment */
static const struct
{
    DWORD FourCC;
    DWORD Divisor;
    DWORD RowDivisor;
    DWORD Multiplier;
    DWORD PitchAlignment;
} MpPlanarFormats[] =
{
    { MAKEFOURCC('N', 'V', '1', '2'), 1, 2, 1, 0 },
    { MAKEFOURCC('N', 'V', '2', '4'), 1, 2, 1, 0 },
    { MAKEFOURCC('N', 'V', '1', '1'), 2, 1, 1, 128 },
    { MAKEFOURCC('I', 'Y', 'U', 'V'), 2, 1, 1, 128 },
    { MAKEFOURCC('I', '4', '2', '0'), 2, 1, 1, 128 },
    { MAKEFOURCC('Y', 'V', '1', '2'), 2, 1, 1, 128 },
    { MAKEFOURCC('I', 'M', 'C', '2'), 2, 1, 1, 128 },
    { MAKEFOURCC('I', 'M', 'C', '4'), 2, 1, 1, 128 },
    { MAKEFOURCC('I', 'M', 'C', '1'), 2, 1, 2, 128 },
    { MAKEFOURCC('I', 'M', 'C', '3'), 2, 1, 2, 128 },
    { MAKEFOURCC('P', '0', '1', '0'), 1, 2, 1, 0 },
    { MAKEFOURCC('P', '0', '1', '6'), 1, 2, 1, 0 },
};

/* Rows of a 2D buffer start on this boundary unless the format asks for more */
#define MP_2D_PITCH_ALIGNMENT   64

/* Bits per pixel of the Direct3D 9 formats a 2D buffer knows even when the stride helper does not */
static
DWORD
MpFallbackBitsPerPixel(
    _In_ DWORD FourCC)
{
    switch (FourCC)
    {
        case D3DFMT_L8:
            return 8;
        case D3DFMT_L16:
            return 16;
        case D3DFMT_Q8W8V8U8:
            return 32;
        case D3DFMT_Q16W16V16U16:
            return 64;
        default:
            return 0;
    }
}

HRESULT
MpGet2DLayout(
    _In_ DWORD FourCC,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ BOOL BottomUp,
    _Out_ MP_2D_LAYOUT* Layout)
{
    DWORD Bits;
    LONG Stride = 0;
    HRESULT hr;

    ZeroMemory(Layout, sizeof(*Layout));
    Layout->FourCC = FourCC;
    Layout->Width = Width;
    Layout->Height = Height;
    Layout->PitchAlignment = MP_2D_PITCH_ALIGNMENT;

    hr = MFGetStrideForBitmapInfoHeader(FourCC, Width, &Stride);
    if (FAILED(hr))
    {
        Bits = MpFallbackBitsPerPixel(FourCC);
        if (Bits == 0)
            return hr;
        Stride = static_cast<LONG>(((Bits / 8) * Width + 3) & ~3UL);
    }

    if (Stride == 0)
        return MF_E_INVALIDMEDIATYPE;
    if (Stride < 0)
        Stride = -Stride;
    Layout->Stride = BottomUp ? -Stride : Stride;

    for (const auto& Format : MpPlanarFormats)
    {
        if (Format.FourCC != FourCC)
            continue;
        Layout->Divisor = Format.Divisor;
        Layout->RowDivisor = Format.RowDivisor;
        Layout->Multiplier = Format.Multiplier;
        if (Format.PitchAlignment != 0)
            Layout->PitchAlignment = Format.PitchAlignment;
        break;
    }

    /* Planar images only come top down */
    if (Layout->Divisor != 0 && Layout->Stride < 0)
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

DWORD
MpGet2DPlaneSize(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ DWORD Pitch)
{
    DWORD Size = Layout->Height * Pitch;

    if (Layout->Divisor != 0 && Layout->RowDivisor != 0)
        Size += Pitch / Layout->Divisor * Layout->Multiplier * Layout->Height / Layout->RowDivisor;
    return Size;
}

LONG
MpAlign2DPitch(
    _In_ const MP_2D_LAYOUT* Layout)
{
    DWORD Mask = Layout->PitchAlignment - 1;
    DWORD Stride = static_cast<DWORD>(Layout->Stride < 0 ? -Layout->Stride : Layout->Stride);
    LONG Pitch = static_cast<LONG>((Stride + Mask) & ~Mask);

    return Layout->Stride < 0 ? -Pitch : Pitch;
}

/*
 * Walks the rows of both forms. A bottom up layout keeps the last image row first in
 * the contiguous form, whichever way the 2D lock runs; then comes the second region of a planar format.
 */
static
VOID
MpCopy2D(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ BYTE* Scanline0,
    _In_ LONG Pitch,
    _In_ BYTE* Contiguous,
    _In_ BOOLEAN ToContiguous)
{
    DWORD Width = static_cast<DWORD>(Layout->Stride < 0 ? -Layout->Stride : Layout->Stride);
    BYTE* Image = Scanline0;
    LONGLONG Step = Pitch;
    DWORD Row;
    DWORD Rows;
    DWORD ImagePitch;
    DWORD ContiguousPitch;
    DWORD RowBytes;

    if (Layout->Stride < 0 && Layout->Height != 0)
    {
        Image = Scanline0 + static_cast<LONGLONG>(Pitch) * (Layout->Height - 1);
        Step = -static_cast<LONGLONG>(Pitch);
    }

    for (Row = 0; Row < Layout->Height; Row++)
    {
        if (ToContiguous)
            memcpy(Contiguous + static_cast<SIZE_T>(Row) * Width, Image + Step * Row, Width);
        else
            memcpy(Image + Step * Row, Contiguous + static_cast<SIZE_T>(Row) * Width, Width);
    }

    if (Layout->Divisor == 0 || Layout->RowDivisor == 0)
        return;

    /* Planar formats are top down only, so the pitch is positive here */
    Image = Scanline0 + static_cast<SIZE_T>(Pitch) * Layout->Height;
    Contiguous += static_cast<SIZE_T>(Width) * Layout->Height;
    Rows = Layout->Height / Layout->RowDivisor;
    ImagePitch = static_cast<DWORD>(Pitch) * Layout->Multiplier / Layout->Divisor;
    ContiguousPitch = Width * Layout->Multiplier / Layout->Divisor;
    RowBytes = Width / Layout->Divisor;
    for (Row = 0; Row < Rows; Row++)
    {
        if (ToContiguous)
            memcpy(Contiguous + static_cast<SIZE_T>(Row) * ContiguousPitch,
                   Image + static_cast<SIZE_T>(Row) * ImagePitch, RowBytes);
        else
            memcpy(Image + static_cast<SIZE_T>(Row) * ImagePitch,
                   Contiguous + static_cast<SIZE_T>(Row) * ContiguousPitch, RowBytes);
    }
}

VOID
MpCopy2DToContiguous(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ const BYTE* Scanline0,
    _In_ LONG Pitch,
    _Out_ BYTE* Contiguous)
{
    MpCopy2D(Layout, const_cast<BYTE*>(Scanline0), Pitch, Contiguous, TRUE);
}

VOID
MpCopyContiguousTo2D(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ const BYTE* Contiguous,
    _Out_ BYTE* Scanline0,
    _In_ LONG Pitch)
{
    MpCopy2D(Layout, Scanline0, Pitch, const_cast<BYTE*>(Contiguous), FALSE);
}

Mp2DBuffer::Mp2DBuffer() : MaxLength(0), CurrentLength(0), HasService(TRUE), RefCount(1), Lock2DCount(0),
                           Lock1DCount(0), LockedScanline0(nullptr), LockedPitch(0), LockedStart(nullptr),
                           LockedLength(0), Contiguous(nullptr), ContiguousFlags(MF2DBuffer_LockFlags_ReadWrite)
{
    ZeroMemory(&Layout, sizeof(Layout));
    InitializeCriticalSection(&Section);
}

Mp2DBuffer::~Mp2DBuffer()
{
    delete[] Contiguous;
    DeleteCriticalSection(&Section);
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    HRESULT hr;

    if (ppvObject == nullptr)
        return E_POINTER;

    hr = QueryExtra(riid, ppvObject);
    if (hr != E_NOINTERFACE)
        return hr;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaBuffer))
        *ppvObject = static_cast<IMFMediaBuffer*>(this);
    else if (IsEqualIID(riid, IID_IMF2DBuffer) || IsEqualIID(riid, IID_IMF2DBuffer2))
        *ppvObject = static_cast<IMF2DBuffer2*>(this);
    else if (HasService && IsEqualIID(riid, IID_IMFGetService))
        *ppvObject = static_cast<IMFGetService*>(this);
    else if (IsEqualIID(riid, __uuidof(IMpParentedBuffer)))
        *ppvObject = static_cast<IMpParentedBuffer*>(this);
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
Mp2DBuffer::AddRef(VOID)
{
    ULONG Count = InterlockedIncrement(&RefCount);

    Parent.OnAddRef(Count);
    return Count;
}

ULONG
STDMETHODCALLTYPE
Mp2DBuffer::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    Parent.OnRelease(Count);
    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
Mp2DBuffer::QueryExtra(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    UNREFERENCED_PARAMETER(riid);

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
Mp2DBuffer::GetExtraService(
    _In_ REFGUID Service,
    _In_ REFIID riid,
    _Outptr_ LPVOID* Object)
{
    UNREFERENCED_PARAMETER(Service);
    UNREFERENCED_PARAMETER(riid);

    *Object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Lock(
    _Outptr_result_bytebuffer_to_(*pcbMaxLength, *pcbCurrentLength) BYTE** ppbBuffer,
    _Out_opt_ DWORD* pcbMaxLength,
    _Out_opt_ DWORD* pcbCurrentLength)
{
    MpLock Guard(&Section);
    DWORD Length;
    BYTE* Scanline0;
    BYTE* Start;
    DWORD Mapped;
    LONG Pitch;
    HRESULT hr;

    if (ppbBuffer == nullptr)
        return E_POINTER;
    if (Lock2DCount != 0)
        return MF_E_INVALIDREQUEST;

    Length = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride : Layout.Stride));
    if (Lock1DCount == 0)
    {
        /*
         * The contiguous view is a copy, written back on the last unlock. It lives as long
         * as the buffer, so a pointer kept past the unlock still reads the image, as on Windows.
         */
        if (Contiguous == nullptr)
            Contiguous = new (std::nothrow) BYTE[Length != 0 ? Length : 1]();
        if (Contiguous == nullptr)
            return E_OUTOFMEMORY;

        hr = InternalLock2D(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &Start, &Mapped);
        if (FAILED(hr))
            return hr;
        MpCopy2DToContiguous(&Layout, Scanline0, Pitch, Contiguous);
        InternalUnlock2D();

        if (CurrentLength == 0)
            CurrentLength = Length;
    }
    Lock1DCount++;

    *ppbBuffer = Contiguous;
    if (pcbMaxLength != nullptr)
        *pcbMaxLength = Length;
    if (pcbCurrentLength != nullptr)
        *pcbCurrentLength = Length;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Unlock(VOID)
{
    MpLock Guard(&Section);
    BYTE* Scanline0;
    BYTE* Start;
    DWORD Mapped;
    LONG Pitch;
    HRESULT hr;

    if (Lock1DCount == 0)
        return HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);
    if (--Lock1DCount != 0)
        return S_OK;

    hr = InternalLock2D(MF2DBuffer_LockFlags_Write, &Scanline0, &Pitch, &Start, &Mapped);
    if (SUCCEEDED(hr))
    {
        MpCopyContiguousTo2D(&Layout, Contiguous, Scanline0, Pitch);
        InternalUnlock2D();
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::GetCurrentLength(
    _Out_ DWORD* pcbCurrentLength)
{
    MpLock Guard(&Section);

    if (pcbCurrentLength == nullptr)
        return E_POINTER;

    *pcbCurrentLength = CurrentLength;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::SetCurrentLength(
    _In_ DWORD cbCurrentLength)
{
    MpLock Guard(&Section);

    if (cbCurrentLength > MaxLength)
        return E_INVALIDARG;

    CurrentLength = cbCurrentLength;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::GetMaxLength(
    _Out_ DWORD* pcbMaxLength)
{
    if (pcbMaxLength == nullptr)
        return E_POINTER;

    *pcbMaxLength = MaxLength;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Lock2D(
    _Outptr_result_bytebuffer_(_Inexpressible_(*plPitch)) BYTE** ppbScanline0,
    _Out_ LONG* plPitch)
{
    BYTE* Start;
    DWORD Length;

    return Lock2DSize(MF2DBuffer_LockFlags_ReadWrite, ppbScanline0, plPitch, &Start, &Length);
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Unlock2D(VOID)
{
    MpLock Guard(&Section);

    if (Lock2DCount == 0)
        return HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);
    if (--Lock2DCount == 0)
        return InternalUnlock2D();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::GetScanline0AndPitch(
    _Out_ BYTE** pbScanline0,
    _Out_ LONG* plPitch)
{
    MpLock Guard(&Section);

    if (pbScanline0 == nullptr || plPitch == nullptr)
        return E_POINTER;
    if (Lock2DCount == 0)
        return HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED);

    *pbScanline0 = LockedScanline0;
    *plPitch = LockedPitch;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::IsContiguousFormat(
    _Out_ BOOL* pfIsContiguous)
{
    if (pfIsContiguous == nullptr)
        return E_POINTER;

    *pfIsContiguous = FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::GetContiguousLength(
    _Out_ DWORD* pcbLength)
{
    if (pcbLength == nullptr)
        return E_POINTER;

    *pcbLength = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride : Layout.Stride));
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::ContiguousCopyTo(
    _Out_writes_bytes_(cbDestBuffer) BYTE* pbDestBuffer,
    _In_ DWORD cbDestBuffer)
{
    MpLock Guard(&Section);
    BYTE* Scanline0;
    BYTE* Start;
    DWORD Mapped;
    LONG Pitch;
    HRESULT hr;

    if (pbDestBuffer == nullptr)
        return E_POINTER;
    if (cbDestBuffer < MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride :
                                                                   Layout.Stride)))
    {
        return E_INVALIDARG;
    }

    hr = InternalLock2D(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &Start, &Mapped);
    if (FAILED(hr))
        return hr;
    MpCopy2DToContiguous(&Layout, Scanline0, Pitch, pbDestBuffer);
    return InternalUnlock2D();
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::ContiguousCopyFrom(
    _In_reads_bytes_(cbSrcBuffer) const BYTE* pbSrcBuffer,
    _In_ DWORD cbSrcBuffer)
{
    MpLock Guard(&Section);
    BYTE* Scanline0;
    BYTE* Start;
    DWORD Mapped;
    LONG Pitch;
    HRESULT hr;

    if (pbSrcBuffer == nullptr)
        return E_POINTER;
    if (cbSrcBuffer < MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride :
                                                                  Layout.Stride)))
    {
        return E_INVALIDARG;
    }

    hr = InternalLock2D(MF2DBuffer_LockFlags_Write, &Scanline0, &Pitch, &Start, &Mapped);
    if (FAILED(hr))
        return hr;
    MpCopyContiguousTo2D(&Layout, pbSrcBuffer, Scanline0, Pitch);
    return InternalUnlock2D();
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Lock2DSize(
    _In_ MF2DBuffer_LockFlags lockFlags,
    _Outptr_result_bytebuffer_(_Inexpressible_(*plPitch)) BYTE** ppbScanline0,
    _Out_ LONG* plPitch,
    _Outptr_result_bytebuffer_(*pcbBufferLength) BYTE** ppbBufferStart,
    _Out_ DWORD* pcbBufferLength)
{
    MpLock Guard(&Section);
    HRESULT hr;

    if (ppbScanline0 == nullptr || plPitch == nullptr || ppbBufferStart == nullptr || pcbBufferLength == nullptr)
        return E_POINTER;
    if (Lock1DCount != 0)
        return MF_E_UNEXPECTED;

    if (Lock2DCount == 0)
    {
        hr = InternalLock2D(lockFlags, &LockedScanline0, &LockedPitch, &LockedStart, &LockedLength);
        if (FAILED(hr))
            return hr;
    }
    Lock2DCount++;

    *ppbScanline0 = LockedScanline0;
    *plPitch = LockedPitch;
    *ppbBufferStart = LockedStart;
    *pcbBufferLength = LockedLength;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::Copy2DTo(
    _In_ IMF2DBuffer2* pDestBuffer)
{
    BYTE* Copy;
    BYTE* Scanline0 = nullptr;
    BYTE* Start = nullptr;
    DWORD Length = 0;
    DWORD DestLength = 0;
    DWORD Mapped = 0;
    LONG Pitch = 0;
    HRESULT hr;

    if (pDestBuffer == nullptr)
        return E_POINTER;

    /* The destination has to hold the whole image, in whatever format it says it has */
    hr = GetContiguousLength(&Length);
    if (SUCCEEDED(hr))
        hr = pDestBuffer->GetContiguousLength(&DestLength);
    if (FAILED(hr))
        return hr;
    if (DestLength < Length)
        return E_INVALIDARG;

    Copy = new (std::nothrow) BYTE[Length != 0 ? Length : 1];
    if (Copy == nullptr)
        return E_OUTOFMEMORY;

    hr = ContiguousCopyTo(Copy, Length);
    if (SUCCEEDED(hr))
        hr = pDestBuffer->Lock2DSize(MF2DBuffer_LockFlags_Write, &Scanline0, &Pitch, &Start, &Mapped);
    if (SUCCEEDED(hr))
    {
        /* The rows land in the destination at its own pitch, as far as its mapping goes */
        if (MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Pitch < 0 ? -Pitch : Pitch)) <= Mapped)
            MpCopyContiguousTo2D(&Layout, Copy, Scanline0, Pitch);
        else
            memcpy(Start, Copy, Length <= Mapped ? Length : Mapped);
        pDestBuffer->Unlock2D();
    }
    delete[] Copy;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
Mp2DBuffer::GetService(
    _In_ REFGUID guidService,
    _In_ REFIID riid,
    _Outptr_ LPVOID* ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    return GetExtraService(guidService, riid, ppvObject);
}

/* A 2D image in system memory, rows padded to the format's pitch alignment */
class Mp2DMemoryBuffer final : public Mp2DBuffer
{
public:
    Mp2DMemoryBuffer() : Allocation(nullptr), Data(nullptr), Pitch(0) {}

    HRESULT
    Initialize(
        _In_ DWORD Width,
        _In_ DWORD Height,
        _In_ DWORD FourCC,
        _In_ BOOL BottomUp)
    {
        HRESULT hr;

        hr = MpGet2DLayout(FourCC, Width, Height, BottomUp, &Layout);
        if (FAILED(hr))
            return hr;

        Pitch = MpAlign2DPitch(&Layout);
        MaxLength = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Pitch < 0 ? -Pitch : Pitch));
        Allocation = new (std::nothrow) BYTE[MaxLength + MP_2D_PITCH_ALIGNMENT];
        if (Allocation == nullptr)
            return E_OUTOFMEMORY;
        Data = reinterpret_cast<BYTE*>((reinterpret_cast<ULONG_PTR>(Allocation) + MP_2D_PITCH_ALIGNMENT - 1) &
                                       ~static_cast<ULONG_PTR>(MP_2D_PITCH_ALIGNMENT - 1));
        return S_OK;
    }

protected:
    ~Mp2DMemoryBuffer()
    {
        delete[] Allocation;
    }

    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* OutPitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) override
    {
        UNREFERENCED_PARAMETER(Flags);

        *Scanline0 = Data;
        if (Pitch < 0 && Layout.Height != 0)
            *Scanline0 = Data + static_cast<SIZE_T>(-Pitch) * (Layout.Height - 1);
        *OutPitch = Pitch;
        *Start = Data;
        *Length = MaxLength;
        return S_OK;
    }

    HRESULT
    InternalUnlock2D(VOID) override
    {
        return S_OK;
    }

private:
    BYTE* Allocation;
    BYTE* Data;
    LONG Pitch;
};

HRESULT
MpCreate2DMemoryBuffer(
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ DWORD FourCC,
    _In_ BOOL BottomUp,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    Mp2DMemoryBuffer* Created;
    HRESULT hr;

    /* NV24 rows come in groups of 32 */
    if (FourCC == MAKEFOURCC('N', 'V', '2', '4') && (Height & 31) != 0)
        return E_INVALIDARG;

    Created = new (std::nothrow) Mp2DMemoryBuffer;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(Width, Height, FourCC, BottomUp);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Buffer = static_cast<IMFMediaBuffer*>(Created);
    return S_OK;
}

STDAPI
MFCreate2DMediaBuffer(
    _In_ DWORD dwWidth,
    _In_ DWORD dwHeight,
    _In_ DWORD dwFourCC,
    _In_ BOOL fBottomUp,
    _Out_ IMFMediaBuffer** ppBuffer)
{
    if (ppBuffer == nullptr)
        return E_POINTER;

    *ppBuffer = nullptr;
    return MpCreate2DMemoryBuffer(dwWidth, dwHeight, dwFourCC, fBottomUp, ppBuffer);
}

/* A 2D view of the memory of a plain buffer, at a pitch the caller picks */
class Mp2DOn1DBuffer final : public Mp2DBuffer
{
public:
    Mp2DOn1DBuffer() : Pitch(0) {}

    HRESULT
    Initialize(
        _In_ IMFMediaBuffer* NewInner,
        _In_ DWORD Width,
        _In_ DWORD Height,
        _In_ LONG NewPitch,
        _In_ DWORD FourCC,
        _In_ BOOL BottomUp)
    {
        DWORD InnerLength;
        HRESULT hr;

        hr = MpGet2DLayout(FourCC, Width, Height, BottomUp, &Layout);
        if (FAILED(hr))
            return hr;

        /* No pitch means the unpadded stride, and a given pitch has to run the same way as the image */
        if (NewPitch == 0)
            NewPitch = Layout.Stride;
        if ((NewPitch < 0) != (Layout.Stride < 0))
            return E_INVALIDARG;

        hr = NewInner->GetMaxLength(&InnerLength);
        if (FAILED(hr))
            return hr;
        if (MpGet2DPlaneSize(&Layout, static_cast<DWORD>(NewPitch < 0 ? -NewPitch : NewPitch)) > InnerLength)
            return E_INVALIDARG;

        Inner = NewInner;
        Pitch = NewPitch;
        MaxLength = InnerLength;
        return S_OK;
    }

protected:
    ~Mp2DOn1DBuffer() = default;

    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* OutPitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) override
    {
        DWORD AbsPitch = static_cast<DWORD>(Pitch < 0 ? -Pitch : Pitch);
        BYTE* Data;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Flags);

        hr = Inner->Lock(&Data, nullptr, nullptr);
        if (FAILED(hr))
            return hr;

        *Scanline0 = Data;
        if (Pitch < 0 && Layout.Height != 0)
            *Scanline0 = Data + static_cast<SIZE_T>(AbsPitch) * (Layout.Height - 1);
        *OutPitch = Pitch;
        *Start = Data;
        *Length = MpGet2DPlaneSize(&Layout, AbsPitch);
        return S_OK;
    }

    HRESULT
    InternalUnlock2D(VOID) override
    {
        return Inner->Unlock();
    }

private:
    RxComPtr<IMFMediaBuffer> Inner;
    LONG Pitch;
};

EXTERN_C
HRESULT
WINAPI
MFCreate2DMediaBufferOn1DMediaBuffer(
    _In_ IMFMediaBuffer* Buffer,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ LONG Pitch,
    _In_ DWORD FourCC,
    _In_ BOOL BottomUp,
    _Outptr_ IMFMediaBuffer** Result)
{
    Mp2DOn1DBuffer* Created;
    HRESULT hr;

    if (Buffer == nullptr || Result == nullptr)
        return E_POINTER;
    *Result = nullptr;

    Created = new (std::nothrow) Mp2DOn1DBuffer;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(Buffer, Width, Height, Pitch, FourCC, BottomUp);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Result = static_cast<IMFMediaBuffer*>(Created);
    return S_OK;
}
