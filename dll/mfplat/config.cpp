/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Platform configuration values and the policy queries around them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#define MP_CONFIGURATION_KEY        L"SOFTWARE\\Microsoft\\Windows Media Foundation"

/* Area 0 is the machine wide configuration, area 1 the user's; Windows finds nothing under the others here */
static
HRESULT
MpOpenConfiguration(
    _In_ DWORD Area,
    _Out_ HKEY* Key)
{
    HKEY Root;
    LONG Status;

    *Key = nullptr;
    if (Area == 0)
        Root = HKEY_LOCAL_MACHINE;
    else if (Area == 1)
        Root = HKEY_CURRENT_USER;
    else
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    Status = RegOpenKeyExW(Root, MP_CONFIGURATION_KEY, 0, KEY_READ, Key);
    return HRESULT_FROM_WIN32(Status);
}

EXTERN_C
HRESULT
WINAPI
MFGetConfigurationDWORD(
    _In_ DWORD Area,
    _In_z_ PCWSTR Name,
    _Out_ DWORD* Value)
{
    DWORD Size = sizeof(*Value);
    HKEY Key;
    HRESULT hr;

    *Value = 0;
    hr = MpOpenConfiguration(Area, &Key);
    if (FAILED(hr))
        return hr;

    if (RegGetValueW(Key, nullptr, Name, RRF_RT_REG_DWORD, nullptr, Value, &Size) != ERROR_SUCCESS)
    {
        *Value = 0;
        hr = E_FAIL;
    }
    RegCloseKey(Key);
    return hr;
}

EXTERN_C
HRESULT
WINAPI
MFGetConfigurationString(
    _In_ DWORD Area,
    _In_z_ PCWSTR Name,
    _Out_writes_(Length) PWSTR Buffer,
    _In_ DWORD Length)
{
    DWORD Size = Length * sizeof(*Buffer);
    HKEY Key;
    HRESULT hr;

    if (Length != 0)
        Buffer[0] = UNICODE_NULL;
    hr = MpOpenConfiguration(Area, &Key);
    if (FAILED(hr))
        return hr;

    if (RegGetValueW(Key, nullptr, Name, RRF_RT_REG_SZ, nullptr, Buffer, &Size) != ERROR_SUCCESS)
    {
        if (Length != 0)
            Buffer[0] = UNICODE_NULL;
        hr = E_FAIL;
    }
    RegCloseKey(Key);
    return hr;
}

/* The policy and store forms sit on Windows' private configuration objects */
EXTERN_C
HRESULT
WINAPI
MFGetConfigurationPolicy(
    _In_ DWORD Area,
    _In_opt_ PCWSTR Name,
    _In_opt_ PVOID Policy,
    _In_opt_ PVOID Result)
{
    UNREFERENCED_PARAMETER(Area);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Policy);
    UNREFERENCED_PARAMETER(Result);

    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFGetConfigurationStore(
    _In_ DWORD Area,
    _In_opt_ PCWSTR Name,
    _In_ DWORD Flags,
    _Outptr_opt_ IUnknown** Store)
{
    UNREFERENCED_PARAMETER(Area);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Flags);

    RX_UNIMPLEMENTED();
    if (Store != nullptr)
        *Store = nullptr;
    return E_NOTIMPL;
}

/* Hardware DRM needs a content protection device, which ReactX does not offer */
EXTERN_C
BOOL
WINAPI
MFCanEnableHWDRMByDefault(VOID)
{
    return FALSE;
}

EXTERN_C
HRESULT
WINAPI
MFCheckEnabledViaAppService(
    _In_opt_ PCWSTR Feature,
    _Out_opt_ BOOL* Enabled)
{
    UNREFERENCED_PARAMETER(Feature);

    RX_UNIMPLEMENTED();
    if (Enabled != nullptr)
        *Enabled = FALSE;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateTelemetrySession(
    _Outptr_opt_ IUnknown** Session)
{
    RX_UNIMPLEMENTED();
    if (Session != nullptr)
        *Session = nullptr;
    return E_NOTIMPL;
}
