/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Buffers on Direct3D 9 surfaces and WIC bitmaps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <d3d9.h>
#include <wincodec.h>

/* A Direct3D 9 surface, locked through LockRect */
class MpSurface9Buffer final : public Mp2DBuffer
{
public:
    MpSurface9Buffer() : Locked(FALSE) {}

    HRESULT
    Initialize(
        _In_ IDirect3DSurface9* NewSurface,
        _In_ BOOL BottomUpWhenLinear)
    {
        D3DSURFACE_DESC Desc;
        HRESULT hr;

        hr = NewSurface->GetDesc(&Desc);
        if (FAILED(hr))
            return hr;

        Surface = NewSurface;
        hr = MpGet2DLayout(static_cast<DWORD>(Desc.Format), Desc.Width, Desc.Height, BottomUpWhenLinear, &Layout);
        if (FAILED(hr))
            return hr;

        MaxLength = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride : Layout.Stride));
        return S_OK;
    }

protected:
    ~MpSurface9Buffer() = default;

    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* Pitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) override
    {
        D3DLOCKED_RECT Rect;
        HRESULT hr;

        hr = Surface->LockRect(&Rect, nullptr, (Flags & MF2DBuffer_LockFlags_Write) == 0 ? D3DLOCK_READONLY : 0);
        if (FAILED(hr))
            return hr;

        Locked = TRUE;
        *Scanline0 = static_cast<BYTE*>(Rect.pBits);
        *Pitch = Rect.Pitch;
        *Start = static_cast<BYTE*>(Rect.pBits);
        *Length = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Rect.Pitch));
        return S_OK;
    }

    HRESULT
    InternalUnlock2D(VOID) override
    {
        if (!Locked)
            return S_OK;
        Locked = FALSE;
        return Surface->UnlockRect();
    }

    HRESULT
    GetExtraService(
        _In_ REFGUID Service,
        _In_ REFIID riid,
        _Outptr_ LPVOID* Object) override
    {
        if (!IsEqualGUID(Service, MR_BUFFER_SERVICE))
        {
            *Object = nullptr;
            return MF_E_UNSUPPORTED_SERVICE;
        }
        return Surface->QueryInterface(riid, Object);
    }

private:
    RxComPtr<IDirect3DSurface9> Surface;
    BOOLEAN Locked;
};

STDAPI
MFCreateDXSurfaceBuffer(
    _In_ REFIID riid,
    _In_ IUnknown* punkSurface,
    _In_ BOOL fBottomUpWhenLinear,
    _Outptr_ IMFMediaBuffer** ppBuffer)
{
    IDirect3DSurface9* Surface;
    MpSurface9Buffer* Created;
    HRESULT hr;

    if (!IsEqualIID(riid, __uuidof(IDirect3DSurface9)))
        return E_INVALIDARG;
    if (punkSurface == nullptr || ppBuffer == nullptr)
        return E_POINTER;

    hr = punkSurface->QueryInterface(IID_PPV_ARGS(&Surface));
    if (FAILED(hr))
        return hr;

    Created = new (std::nothrow) MpSurface9Buffer;
    if (Created == nullptr)
    {
        Surface->Release();
        return E_OUTOFMEMORY;
    }

    hr = Created->Initialize(Surface, fBottomUpWhenLinear);
    Surface->Release();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *ppBuffer = static_cast<IMFMediaBuffer*>(Created);
    return S_OK;
}

/* WIC pixel formats a bitmap buffer takes, by the bits of one pixel */
static const struct
{
    GUID Format;
    DWORD Bits;
} MpWicFormats[] =
{
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x04 } }, 8 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x08 } }, 8 },
    { { 0xe6cd0116, 0xeeba, 0x4161, { 0xaa, 0x85, 0x27, 0xdd, 0x9f, 0xb3, 0xa8, 0x95 } }, 8 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0e } }, 32 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f } }, 32 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } }, 32 },
    { { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } }, 32 },
    { { 0x3cc4a650, 0xa527, 0x4d37, { 0xa9, 0x16, 0x31, 0x42, 0xc7, 0xeb, 0xed, 0xba } }, 32 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x16 } }, 64 },
    { { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x17 } }, 64 },
    { { 0x1562ff7c, 0xd352, 0x46f9, { 0x97, 0x9e, 0x42, 0x97, 0x6b, 0x79, 0x22, 0x46 } }, 64 },
};

/* A WIC bitmap, locked through IWICBitmap::Lock */
class MpWicBitmapBuffer final : public Mp2DBuffer
{
public:
    HRESULT
    Initialize(
        _In_ IWICBitmap* NewBitmap)
    {
        WICPixelFormatGUID Format;
        UINT Width;
        UINT Height;
        DWORD FourCC = 0;
        HRESULT hr;

        hr = NewBitmap->GetSize(&Width, &Height);
        if (SUCCEEDED(hr))
            hr = NewBitmap->GetPixelFormat(&Format);
        if (FAILED(hr))
            return hr;

        /* The layout follows a Direct3D 9 format of the same pixel size */
        for (const auto& Each : MpWicFormats)
        {
            if (!IsEqualGUID(Each.Format, Format))
                continue;
            if (Each.Bits == 8)
                FourCC = D3DFMT_L8;
            else if (Each.Bits == 32)
                FourCC = D3DFMT_A8R8G8B8;
            else
                FourCC = D3DFMT_A16B16G16R16;
            break;
        }
        if (FourCC == 0)
            return E_INVALIDARG;

        Bitmap = NewBitmap;
        Rect.X = 0;
        Rect.Y = 0;
        Rect.Width = static_cast<INT>(Width);
        Rect.Height = static_cast<INT>(Height);
        hr = MpGet2DLayout(FourCC, Width, Height, FALSE, &Layout);
        if (FAILED(hr))
            return hr;

        MaxLength = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride));
        return S_OK;
    }

protected:
    ~MpWicBitmapBuffer() = default;

    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* Pitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) override
    {
        DWORD LockFlags = 0;
        UINT Size = 0;
        UINT Stride = 0;
        WICInProcPointer Data = nullptr;
        HRESULT hr;

        if ((Flags & MF2DBuffer_LockFlags_Read) != 0)
            LockFlags |= WICBitmapLockRead;
        if ((Flags & MF2DBuffer_LockFlags_Write) != 0)
            LockFlags |= WICBitmapLockWrite;

        hr = Bitmap->Lock(&Rect, LockFlags, BitmapLock.Put());
        if (SUCCEEDED(hr))
            hr = BitmapLock->GetStride(&Stride);
        if (SUCCEEDED(hr))
            hr = BitmapLock->GetDataPointer(&Size, &Data);
        if (FAILED(hr))
        {
            BitmapLock.Reset();
            return hr;
        }

        /* The whole last row counts, as Windows reports it */
        UNREFERENCED_PARAMETER(Size);
        *Scanline0 = Data;
        *Pitch = static_cast<LONG>(Stride);
        *Start = Data;
        *Length = MpGet2DPlaneSize(&Layout, Stride);
        return S_OK;
    }

    HRESULT
    InternalUnlock2D(VOID) override
    {
        BitmapLock.Reset();
        return S_OK;
    }

    HRESULT
    GetExtraService(
        _In_ REFGUID Service,
        _In_ REFIID riid,
        _Outptr_ LPVOID* Object) override
    {
        if (!IsEqualGUID(Service, MR_BUFFER_SERVICE))
        {
            *Object = nullptr;
            return MF_E_UNSUPPORTED_SERVICE;
        }
        return Bitmap->QueryInterface(riid, Object);
    }

private:
    RxComPtr<IWICBitmap> Bitmap;
    RxComPtr<IWICBitmapLock> BitmapLock;
    WICRect Rect;
};

STDAPI
MFCreateWICBitmapBuffer(
    _In_ REFIID riid,
    _In_ IUnknown* punkSurface,
    _Outptr_ IMFMediaBuffer** ppBuffer)
{
    MpWicBitmapBuffer* Created;
    IWICBitmap* Bitmap;
    HRESULT hr;

    /* Windows takes any interface id here and asks the object for a bitmap itself */
    UNREFERENCED_PARAMETER(riid);

    if (punkSurface == nullptr || ppBuffer == nullptr)
        return E_POINTER;

    hr = punkSurface->QueryInterface(IID_PPV_ARGS(&Bitmap));
    if (FAILED(hr))
        return hr;

    Created = new (std::nothrow) MpWicBitmapBuffer;
    if (Created == nullptr)
    {
        Bitmap->Release();
        return E_OUTOFMEMORY;
    }

    hr = Created->Initialize(Bitmap);
    Bitmap->Release();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *ppBuffer = static_cast<IMFMediaBuffer*>(Created);
    return S_OK;
}
