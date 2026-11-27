/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the buffer part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* Alignment every new system memory buffer gets at least, zero for the heap's own */
extern DWORD MpMinimumAlignment;

/*
 * Every mfplat buffer takes a parent. The buffer keeps its parent alive while anyone
 * besides the parent holds the buffer, so a tracked sample comes back only once its buffers are free.
 */
MIDL_INTERFACE("b14fd958-f1fa-4329-b279-29ecaf1ccf60")
IMpParentedBuffer : public IUnknown
{
public:
    virtual
    VOID
    STDMETHODCALLTYPE
    SetParent(
        _In_opt_ IUnknown* Parent) = 0;
};

/* The parent of one buffer and whether the buffer holds a reference on it now */
class MpBufferParent
{
public:
    MpBufferParent() : Parent(nullptr), Held(FALSE)
    {
        InitializeSRWLock(&Lock);
    }

    ~MpBufferParent()
    {
        Set(nullptr, 0);
    }

    /* Refs is the count of the buffer at the time, as one reference belongs to the parent itself */
    VOID
    Set(
        _In_opt_ IUnknown* NewParent,
        _In_ ULONG Refs)
    {
        IUnknown* Drop = nullptr;

        AcquireSRWLockExclusive(&Lock);
        if (Held)
            Drop = Parent;
        Parent = NewParent;
        Held = NewParent != nullptr && Refs > 1;
        if (Held)
            NewParent->AddRef();
        ReleaseSRWLockExclusive(&Lock);

        if (Drop != nullptr)
            Drop->Release();
    }

    VOID
    OnAddRef(
        _In_ ULONG Count)
    {
        if (Count != 2)
            return;

        AcquireSRWLockExclusive(&Lock);
        if (Parent != nullptr && !Held)
        {
            Parent->AddRef();
            Held = TRUE;
        }
        ReleaseSRWLockExclusive(&Lock);
    }

    VOID
    OnRelease(
        _In_ ULONG Count)
    {
        IUnknown* Drop = nullptr;

        if (Count != 1)
            return;

        AcquireSRWLockExclusive(&Lock);
        if (Held)
        {
            Drop = Parent;
            Held = FALSE;
        }
        ReleaseSRWLockExclusive(&Lock);

        if (Drop != nullptr)
            Drop->Release();
    }

private:
    IUnknown* Parent;
    BOOLEAN Held;
    SRWLOCK Lock;
};

/*
 * How a 2D buffer lays out a format. Planar formats keep a second region after
 * the first plane, sized from the pitch by the three factors.
 */
typedef struct _MP_2D_LAYOUT
{
    DWORD FourCC;
    DWORD Width;
    DWORD Height;
    LONG Stride;            /* Unpadded stride, negative when bottom up */
    DWORD Divisor;          /* Second region pitch divisor, zero when not planar */
    DWORD RowDivisor;
    DWORD Multiplier;
    DWORD PitchAlignment;   /* Alignment of the padded pitch */
} MP_2D_LAYOUT;

HRESULT
MpGet2DLayout(
    _In_ DWORD FourCC,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ BOOL BottomUp,
    _Out_ MP_2D_LAYOUT* Layout);

/* Bytes of a 2D image with the layout and an absolute pitch */
DWORD
MpGet2DPlaneSize(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ DWORD Pitch);

/* The padded pitch a system memory 2D buffer uses, signed like the stride */
LONG
MpAlign2DPitch(
    _In_ const MP_2D_LAYOUT* Layout);

/* Copies between a 2D image at Scanline0 and its contiguous form */
VOID
MpCopy2DToContiguous(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ const BYTE* Scanline0,
    _In_ LONG Pitch,
    _Out_ BYTE* Contiguous);

VOID
MpCopyContiguousTo2D(
    _In_ const MP_2D_LAYOUT* Layout,
    _In_ const BYTE* Contiguous,
    _Out_ BYTE* Scanline0,
    _In_ LONG Pitch);

/* Base of the 2D buffers: the contiguous view, lock rules and copies on top of a 2D lock */
class Mp2DBuffer : public IMFMediaBuffer, public IMF2DBuffer2, public IMFGetService, public IMpParentedBuffer
{
public:
    Mp2DBuffer();

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFMediaBuffer */
    STDMETHODIMP
    Lock(
        _Outptr_result_bytebuffer_to_(*pcbMaxLength, *pcbCurrentLength) BYTE** ppbBuffer,
        _Out_opt_ DWORD* pcbMaxLength,
        _Out_opt_ DWORD* pcbCurrentLength) override;

    STDMETHODIMP
    Unlock(VOID) override;

    STDMETHODIMP
    GetCurrentLength(
        _Out_ DWORD* pcbCurrentLength) override;

    STDMETHODIMP
    SetCurrentLength(
        _In_ DWORD cbCurrentLength) override;

    STDMETHODIMP
    GetMaxLength(
        _Out_ DWORD* pcbMaxLength) override;

    /* IMF2DBuffer */
    STDMETHODIMP
    Lock2D(
        _Outptr_result_bytebuffer_(_Inexpressible_(*plPitch)) BYTE** ppbScanline0,
        _Out_ LONG* plPitch) override;

    STDMETHODIMP
    Unlock2D(VOID) override;

    STDMETHODIMP
    GetScanline0AndPitch(
        _Out_ BYTE** pbScanline0,
        _Out_ LONG* plPitch) override;

    STDMETHODIMP
    IsContiguousFormat(
        _Out_ BOOL* pfIsContiguous) override;

    STDMETHODIMP
    GetContiguousLength(
        _Out_ DWORD* pcbLength) override;

    STDMETHODIMP
    ContiguousCopyTo(
        _Out_writes_bytes_(cbDestBuffer) BYTE* pbDestBuffer,
        _In_ DWORD cbDestBuffer) override;

    STDMETHODIMP
    ContiguousCopyFrom(
        _In_reads_bytes_(cbSrcBuffer) const BYTE* pbSrcBuffer,
        _In_ DWORD cbSrcBuffer) override;

    /* IMF2DBuffer2 */
    STDMETHODIMP
    Lock2DSize(
        _In_ MF2DBuffer_LockFlags lockFlags,
        _Outptr_result_bytebuffer_(_Inexpressible_(*plPitch)) BYTE** ppbScanline0,
        _Out_ LONG* plPitch,
        _Outptr_result_bytebuffer_(*pcbBufferLength) BYTE** ppbBufferStart,
        _Out_ DWORD* pcbBufferLength) override;

    STDMETHODIMP
    Copy2DTo(
        _In_ IMF2DBuffer2* pDestBuffer) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID guidService,
        _In_ REFIID riid,
        _Outptr_ LPVOID* ppvObject) override;

    VOID
    STDMETHODCALLTYPE
    SetParent(
        _In_opt_ IUnknown* NewParent) override
    {
        Parent.Set(NewParent, static_cast<ULONG>(ReadNoFence(&RefCount)));
    }

protected:
    virtual
    ~Mp2DBuffer();

    /* Maps the image, giving the first scanline, the signed pitch and the whole mapped range */
    virtual
    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* Pitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) = 0;

    virtual
    HRESULT
    InternalUnlock2D(VOID) = 0;

    /* Extra interfaces of a derived buffer, asked before the common ones */
    virtual
    HRESULT
    QueryExtra(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject);

    virtual
    HRESULT
    GetExtraService(
        _In_ REFGUID Service,
        _In_ REFIID riid,
        _Outptr_ LPVOID* Object);

    MP_2D_LAYOUT Layout;
    DWORD MaxLength;
    DWORD CurrentLength;
    BOOLEAN HasService;
    CRITICAL_SECTION Section;

private:
    LONG RefCount;
    MpBufferParent Parent;
    LONG Lock2DCount;
    LONG Lock1DCount;
    BYTE* LockedScanline0;
    LONG LockedPitch;
    BYTE* LockedStart;
    DWORD LockedLength;
    BYTE* Contiguous;
    MF2DBuffer_LockFlags ContiguousFlags;
};

/* buffer2d.cpp */
HRESULT
MpCreate2DMemoryBuffer(
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ DWORD FourCC,
    _In_ BOOL BottomUp,
    _Outptr_ IMFMediaBuffer** Buffer);

/* sample.cpp */
HRESULT
MpCreateSample(
    _Outptr_ IMFSample** Sample);

/* dxgibuffer.cpp: a buffer on one subresource of a Direct3D 11 texture */
HRESULT
MpCreateDXGISurfaceBuffer(
    _In_ ID3D11Texture2D* Texture,
    _In_ UINT Subresource,
    _In_ BOOL BottomUpWhenLinear,
    _Outptr_ IMFMediaBuffer** Buffer);
