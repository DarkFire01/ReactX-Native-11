/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Buffers on Direct3D 11 texture subresources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <vector>

/* One subresource of a texture; the CPU reaches it through a staging copy unless it is staging itself */
class MpDXGISurfaceBuffer final : public Mp2DBuffer, public IMFDXGIBuffer
{
public:
    MpDXGISurfaceBuffer() : Subresource(0), MapFlags(MF2DBuffer_LockFlags_ReadWrite), Mapped(FALSE), Direct(FALSE)
    {
        HasService = FALSE;
    }

    HRESULT
    Initialize(
        _In_ ID3D11Texture2D* NewTexture,
        _In_ UINT NewSubresource,
        _In_ BOOL BottomUpWhenLinear)
    {
        D3D11_TEXTURE2D_DESC Desc;
        DWORD FourCC;
        UINT Mip;
        HRESULT hr;

        NewTexture->GetDesc(&Desc);
        Texture = NewTexture;
        Subresource = NewSubresource;
        Direct = Desc.Usage == D3D11_USAGE_STAGING;
        NewTexture->GetDevice(Device.Put());
        Device->GetImmediateContext(Context.Put());

        /* The size of the mip level the subresource sits on */
        Mip = Desc.MipLevels != 0 ? NewSubresource % Desc.MipLevels : 0;
        FourCC = MFMapDXGIFormatToDX9Format(Desc.Format);
        if (FourCC == 0)
            return MF_E_INVALIDMEDIATYPE;

        hr = MpGet2DLayout(FourCC, (Desc.Width >> Mip) != 0 ? Desc.Width >> Mip : 1,
                           (Desc.Height >> Mip) != 0 ? Desc.Height >> Mip : 1, BottomUpWhenLinear, &Layout);
        if (FAILED(hr))
            return hr;

        MaxLength = MpGet2DPlaneSize(&Layout, static_cast<DWORD>(Layout.Stride < 0 ? -Layout.Stride : Layout.Stride));
        return S_OK;
    }

    /* IUnknown, shared with the 2D base */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        return Mp2DBuffer::QueryInterface(riid, ppvObject);
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return Mp2DBuffer::AddRef();
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return Mp2DBuffer::Release();
    }

    /* IMFDXGIBuffer */
    STDMETHODIMP
    GetResource(
        _In_ REFIID riid,
        _Outptr_ LPVOID* ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        return Texture->QueryInterface(riid, ppvObject);
    }

    STDMETHODIMP
    GetSubresourceIndex(
        _Out_ UINT* puSubresource) override
    {
        if (puSubresource == nullptr)
            return E_POINTER;

        *puSubresource = Subresource;
        return S_OK;
    }

    STDMETHODIMP
    GetUnknown(
        _In_ REFIID guid,
        _In_ REFIID riid,
        _Outptr_ LPVOID* ppvObject) override
    {
        MpLock Guard(&Section);

        if (ppvObject == nullptr)
            return E_POINTER;
        *ppvObject = nullptr;

        for (const Attached& Each : Unknowns)
        {
            if (IsEqualGUID(Each.Key, guid))
                return Each.Value->QueryInterface(riid, ppvObject);
        }
        return MF_E_NOT_FOUND;
    }

    STDMETHODIMP
    SetUnknown(
        _In_ REFIID guid,
        _In_opt_ IUnknown* pUnkData) override
    {
        MpLock Guard(&Section);
        SIZE_T Index;

        for (Index = 0; Index < Unknowns.size(); Index++)
        {
            if (!IsEqualGUID(Unknowns[Index].Key, guid))
                continue;

            /* Only clearing replaces a value already there */
            if (pUnkData != nullptr)
                return HRESULT_FROM_WIN32(ERROR_OBJECT_ALREADY_EXISTS);
            Unknowns.erase(Unknowns.begin() + Index);
            return S_OK;
        }

        if (pUnkData != nullptr)
            Unknowns.push_back({ guid, RxComPtr<IUnknown>(pUnkData) });
        return S_OK;
    }

protected:
    ~MpDXGISurfaceBuffer() = default;

    HRESULT
    QueryExtra(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IMFDXGIBuffer))
        {
            *ppvObject = static_cast<IMFDXGIBuffer*>(this);
            AddRef();
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT
    InternalLock2D(
        _In_ MF2DBuffer_LockFlags Flags,
        _Outptr_ BYTE** Scanline0,
        _Out_ LONG* Pitch,
        _Outptr_ BYTE** Start,
        _Out_ DWORD* Length) override;

    HRESULT
    InternalUnlock2D(VOID) override;

private:
    struct Attached
    {
        GUID Key;
        RxComPtr<IUnknown> Value;
    };

    HRESULT
    EnsureStaging(VOID);

    RxComPtr<ID3D11Texture2D> Texture;
    RxComPtr<ID3D11Texture2D> Staging;
    RxComPtr<ID3D11Device> Device;
    RxComPtr<ID3D11DeviceContext> Context;
    UINT Subresource;
    MF2DBuffer_LockFlags MapFlags;
    BOOLEAN Mapped;
    BOOLEAN Direct;
    std::vector<Attached> Unknowns;
};

/* Enters the device's own lock around immediate context work when it has one */
class MpDeviceGuard
{
public:
    explicit
    MpDeviceGuard(
        _In_ ID3D11Device* Device)
    {
        if (FAILED(Device->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&Multithread))))
            Multithread = nullptr;
        if (Multithread != nullptr)
            Multithread->Enter();
    }

    ~MpDeviceGuard()
    {
        if (Multithread != nullptr)
        {
            Multithread->Leave();
            Multithread->Release();
        }
    }

    MpDeviceGuard(const MpDeviceGuard&) = delete;
    MpDeviceGuard& operator=(const MpDeviceGuard&) = delete;

private:
    ID3D10Multithread* Multithread;
};

HRESULT
MpDXGISurfaceBuffer::EnsureStaging(VOID)
{
    D3D11_TEXTURE2D_DESC Desc;
    UINT Mip;

    if (Staging.Get() != nullptr)
        return S_OK;

    /* A single level copy of the subresource the CPU can read and write */
    Texture->GetDesc(&Desc);
    Mip = Desc.MipLevels != 0 ? Subresource % Desc.MipLevels : 0;
    Desc.Width = (Desc.Width >> Mip) != 0 ? Desc.Width >> Mip : 1;
    Desc.Height = (Desc.Height >> Mip) != 0 ? Desc.Height >> Mip : 1;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.SampleDesc.Count = 1;
    Desc.SampleDesc.Quality = 0;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
    Desc.MiscFlags = 0;
    return Device->CreateTexture2D(&Desc, nullptr, Staging.Put());
}

HRESULT
MpDXGISurfaceBuffer::InternalLock2D(
    _In_ MF2DBuffer_LockFlags Flags,
    _Outptr_ BYTE** Scanline0,
    _Out_ LONG* Pitch,
    _Outptr_ BYTE** Start,
    _Out_ DWORD* Length)
{
    MpDeviceGuard Guard(Device.Get());
    D3D11_MAPPED_SUBRESOURCE Map;
    D3D11_MAP Mode;
    HRESULT hr;

    if ((Flags & MF2DBuffer_LockFlags_Write) == 0)
        Mode = D3D11_MAP_READ;
    else if ((Flags & MF2DBuffer_LockFlags_Read) == 0)
        Mode = D3D11_MAP_WRITE;
    else
        Mode = D3D11_MAP_READ_WRITE;

    if (Direct)
    {
        hr = Context->Map(Texture.Get(), Subresource, Mode, 0, &Map);
    }
    else
    {
        hr = EnsureStaging();
        if (FAILED(hr))
            return hr;

        /* A write only lock still starts from the texture, as a partial write must keep the rest */
        Context->CopySubresourceRegion(Staging.Get(), 0, 0, 0, 0, Texture.Get(), Subresource, nullptr);
        hr = Context->Map(Staging.Get(), 0, Mode, 0, &Map);
    }
    if (FAILED(hr))
        return hr;

    Mapped = TRUE;
    MapFlags = Flags;
    *Scanline0 = static_cast<BYTE*>(Map.pData);
    *Pitch = static_cast<LONG>(Map.RowPitch);
    *Start = static_cast<BYTE*>(Map.pData);
    *Length = MpGet2DPlaneSize(&Layout, Map.RowPitch);
    return S_OK;
}

HRESULT
MpDXGISurfaceBuffer::InternalUnlock2D(VOID)
{
    MpDeviceGuard Guard(Device.Get());

    if (!Mapped)
        return S_OK;
    Mapped = FALSE;

    if (Direct)
    {
        Context->Unmap(Texture.Get(), Subresource);
        return S_OK;
    }

    Context->Unmap(Staging.Get(), 0);
    if ((MapFlags & MF2DBuffer_LockFlags_Write) != 0)
        Context->CopySubresourceRegion(Texture.Get(), Subresource, 0, 0, 0, Staging.Get(), 0, nullptr);
    return S_OK;
}

HRESULT
MpCreateDXGISurfaceBuffer(
    _In_ ID3D11Texture2D* Texture,
    _In_ UINT Subresource,
    _In_ BOOL BottomUpWhenLinear,
    _Outptr_ IMFMediaBuffer** Buffer)
{
    MpDXGISurfaceBuffer* Created;
    HRESULT hr;

    Created = new (std::nothrow) MpDXGISurfaceBuffer;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(Texture, Subresource, BottomUpWhenLinear);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Buffer = static_cast<IMFMediaBuffer*>(static_cast<Mp2DBuffer*>(Created));
    return S_OK;
}

STDAPI
MFCreateDXGISurfaceBuffer(
    _In_ REFIID riid,
    _In_ IUnknown* punkSurface,
    _In_ UINT uSubresourceIndex,
    _In_ BOOL fBottomUpWhenLinear,
    _Outptr_ IMFMediaBuffer** ppBuffer)
{
    ID3D11Texture2D* Texture;
    HRESULT hr;

    if (punkSurface == nullptr || ppBuffer == nullptr)
        return E_POINTER;
    if (!IsEqualIID(riid, __uuidof(ID3D11Texture2D)))
        return E_INVALIDARG;

    hr = punkSurface->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&Texture));
    if (FAILED(hr))
        return hr;

    hr = MpCreateDXGISurfaceBuffer(Texture, uSubresourceIndex, fBottomUpWhenLinear, ppBuffer);
    Texture->Release();
    return hr;
}
