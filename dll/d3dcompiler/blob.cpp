/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3DBlob and D3DCreateBlob
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

HRESULT
HcBlob::Create(
    _In_ SIZE_T Size,
    _Outptr_ HcBlob** Blob)
{
    HcBlob* Created;

    if (Blob == nullptr)
        return HC_E_INVALIDCALL;

    Created = new (std::nothrow) HcBlob();
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Created->Data = new (std::nothrow) BYTE[Size];
    if (Created->Data == nullptr)
    {
        Created->Release();
        return E_OUTOFMEMORY;
    }

    Created->Size = Size;
    *Blob = Created;
    return S_OK;
}

HcBlob::~HcBlob(VOID)
{
    delete[] Data;
}

STDMETHODIMP
HcBlob::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    *Object = nullptr;
    if (!IsEqualGUID(Riid, __uuidof(IUnknown)) && !IsEqualGUID(Riid, __uuidof(ID3D10Blob)))
        return E_NOINTERFACE;

    *Object = static_cast<ID3DBlob*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcBlob::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcBlob::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

STDMETHODIMP_(LPVOID)
HcBlob::GetBufferPointer(VOID)
{
    return Data;
}

STDMETHODIMP_(SIZE_T)
HcBlob::GetBufferSize(VOID)
{
    return Size;
}

HRESULT
HcCreateBlobFrom(
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob)
{
    HcBlob* Created;
    HRESULT hr;

    hr = HcBlob::Create(Size, &Created);
    if (FAILED(hr))
        return hr;

    if (Size != 0)
        memcpy(Created->GetBufferPointer(), Data, Size);

    *Blob = Created;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
D3DCreateBlob(
    _In_ SIZE_T Size,
    _Out_ ID3DBlob** Blob)
{
    return HcBlob::Create(Size, reinterpret_cast<HcBlob**>(Blob));
}
