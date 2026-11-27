/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Content protection, out of process transforms and the other system services mfplat fronts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

interface ID3D12Device;

#define MP_PROTECTION_SYSTEMS_KEY   L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ContentProtectionSystems\\"

/* The class registered for a protection system, under its system id */
STDAPI
MFGetContentProtectionSystemCLSID(
    _In_ REFGUID guidProtectionSystemID,
    _Out_ CLSID* pclsid)
{
    WCHAR Path[_countof(MP_PROTECTION_SYSTEMS_KEY) + 40];
    WCHAR Text[64];
    DWORD Size = sizeof(Text);

    wcscpy_s(Path, MP_PROTECTION_SYSTEMS_KEY);
    StringFromGUID2(guidProtectionSystemID, Path + wcslen(Path), 40);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Path, nullptr, RRF_RT_REG_SZ, nullptr, Text, &Size) != ERROR_SUCCESS ||
        FAILED(CLSIDFromString(Text, pclsid)))
    {
        return MF_E_NOT_FOUND;
    }
    return S_OK;
}

/* ReactX has no hardware content protection device to offer */
STDAPI
MFIsContentProtectionDeviceSupported(
    _In_ REFGUID ProtectionSystemId,
    _Out_ BOOL* isSupported)
{
    UNREFERENCED_PARAMETER(ProtectionSystemId);

    if (isSupported == nullptr)
        return E_POINTER;
    *isSupported = FALSE;
    return S_OK;
}

STDAPI
MFCreateContentProtectionDevice(
    _In_ REFGUID ProtectionSystemId,
    _Outptr_ IMFContentProtectionDevice** ContentProtectionDevice)
{
    UNREFERENCED_PARAMETER(ProtectionSystemId);

    RX_UNIMPLEMENTED();
    if (ContentProtectionDevice == nullptr)
        return E_POINTER;
    *ContentProtectionDevice = nullptr;
    return E_NOTIMPL;
}

STDAPI
MFCreateContentDecryptorContext(
    _In_ REFGUID guidMediaProtectionSystemId,
    _In_opt_ IMFDXGIDeviceManager* pD3DManager,
    _In_ IMFContentProtectionDevice* pContentProtectionDevice,
    _Outptr_ IMFContentDecryptorContext** ppContentDecryptorContext)
{
    UNREFERENCED_PARAMETER(guidMediaProtectionSystemId);
    UNREFERENCED_PARAMETER(pD3DManager);
    UNREFERENCED_PARAMETER(pContentProtectionDevice);

    RX_UNIMPLEMENTED();
    if (ppContentDecryptorContext == nullptr)
        return E_POINTER;
    *ppContentDecryptorContext = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateVideoDecryptorContext(
    _In_opt_ IUnknown* Device,
    _In_opt_ IUnknown* Session,
    _Outptr_opt_ IUnknown** Context)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Session);

    RX_UNIMPLEMENTED();
    if (Context != nullptr)
        *Context = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFSetWindowForContentProtection(
    _In_opt_ HWND Window)
{
    UNREFERENCED_PARAMETER(Window);

    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateEMEStoreObject(
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateSecureBufferAllocator(
    _In_opt_ IUnknown* Device,
    _Outptr_opt_ IUnknown** Allocator)
{
    UNREFERENCED_PARAMETER(Device);

    RX_UNIMPLEMENTED();
    if (Allocator != nullptr)
        *Allocator = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateD3D12SynchronizationObject(
    _In_ ID3D12Device* pDevice,
    _In_ REFIID riid,
    _Outptr_ void** ppvSyncObject)
{
    UNREFERENCED_PARAMETER(pDevice);
    UNREFERENCED_PARAMETER(riid);

    RX_UNIMPLEMENTED();
    if (ppvSyncObject == nullptr)
        return E_POINTER;
    *ppvSyncObject = nullptr;
    return E_NOTIMPL;
}

/* Out of process transforms and the WIC decoder proxy run in Windows' media service, which ReactX lacks */
EXTERN_C
HRESULT
WINAPI
MFCreateOOPMFTProxy(
    _In_opt_ IUnknown* Activate,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Activate);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateOOPMFTRemote(
    _In_opt_ IUnknown* Transform,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateWICDecoderProxy(
    _In_ REFCLSID Decoder,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Decoder);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}
