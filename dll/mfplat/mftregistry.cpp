/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Transform registrations in the registry
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <cfgmgr32.h>
#include <stdio.h>

#pragma comment(lib, "cfgmgr32.lib")

/* Under HKEY_CLASSES_ROOT, and under a display driver's software key */
#define MP_TRANSFORMS_KEY           L"MediaFoundation\\Transforms"
#define MP_CATEGORIES_KEY           L"Categories"
#define MP_FILTER_CACHE_KEY         L"Software\\Microsoft\\Multimedia\\ActiveMovie\\Filter Cache"

/* Longest friendly name MFTRegister accepts */
#define MP_MAX_TRANSFORM_NAME       80

/* Bits of a registration that only match when the caller asks for them */
#define MP_OPTIONAL_FLAGS           (MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_FIELDOFUSE | MFT_ENUM_FLAG_LOCALMFT | \
                                     MFT_ENUM_FLAG_TRANSCODE_ONLY)
#define MP_KIND_FLAGS               (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE)

/* Display adapters, the interface class whose drivers carry their own transforms */
static const GUID MpDisplayDeviceArrival =
    { 0x1ca05180, 0xa699, 0x450a, { 0x9a, 0x0c, 0xde, 0x4f, 0xbe, 0x3d, 0xdd, 0x89 } };

/* DEVPKEY_Device_InstanceId */
static const DEVPROPKEY MpDeviceInstanceIdKey =
    { { 0x78c34fc8, 0x104a, 0x4aca, { 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57 } }, 256 };

static const GUID MpDeviceInstanceIdAttribute =
    { 0x556155e0, 0x8b27, 0x44ac, { 0x8d, 0xbf, 0x25, 0x47, 0xb9, 0xbd, 0x71, 0x12 } };

static
HRESULT
MpRegResult(
    _In_ LSTATUS Status)
{
    return Status == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(Status);
}

VOID
MpMftKeyName(
    _In_ REFGUID Guid,
    _Out_writes_(37) PWSTR Name)
{
    swprintf_s(Name, 37, L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", Guid.Data1, Guid.Data2, Guid.Data3,
               Guid.Data4[0], Guid.Data4[1], Guid.Data4[2], Guid.Data4[3], Guid.Data4[4], Guid.Data4[5],
               Guid.Data4[6], Guid.Data4[7]);
}

/* A key name of the form the registrations use, a GUID without braces */
static
BOOLEAN
MpParseKeyName(
    _In_z_ PCWSTR Name,
    _Out_ GUID* Guid)
{
    WCHAR Braced[40];

    if (wcslen(Name) != 36)
        return FALSE;
    swprintf_s(Braced, L"{%s}", Name);
    return SUCCEEDED(IIDFromString(Braced, Guid));
}

static
HRESULT
MpOpenSubkey(
    _In_ HKEY Parent,
    _In_ REFGUID Guid,
    _In_ REGSAM Access,
    _Out_ HKEY* Key)
{
    WCHAR Name[37];

    MpMftKeyName(Guid, Name);
    return MpRegResult(RegOpenKeyExW(Parent, Name, 0, Access, Key));
}

/* An InputTypes or OutputTypes value, which is an array of MFT_REGISTER_TYPE_INFO */
static
HRESULT
MpReadTypes(
    _In_ HKEY Key,
    _In_ BOOLEAN Output,
    _Outptr_result_maybenull_ MFT_REGISTER_TYPE_INFO** Types,
    _Out_ UINT32* Count)
{
    PCWSTR Name = Output ? L"OutputTypes" : L"InputTypes";
    DWORD Size = 0;
    DWORD Type;
    BYTE* Data;
    LSTATUS Status;

    *Types = nullptr;
    *Count = 0;

    Status = RegQueryValueExW(Key, Name, nullptr, &Type, nullptr, &Size);
    if (Status == ERROR_FILE_NOT_FOUND)
        return S_OK;
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    Data = static_cast<BYTE*>(CoTaskMemAlloc(Size != 0 ? Size : 1));
    if (Data == nullptr)
        return E_OUTOFMEMORY;
    Status = RegQueryValueExW(Key, Name, nullptr, &Type, Data, &Size);
    if (Status != ERROR_SUCCESS)
    {
        CoTaskMemFree(Data);
        return HRESULT_FROM_WIN32(Status);
    }

    /* A value of another type or too short for one entry reads as no types */
    if (Type != REG_BINARY || Size < sizeof(**Types))
    {
        CoTaskMemFree(Data);
        return S_OK;
    }

    *Types = reinterpret_cast<MFT_REGISTER_TYPE_INFO*>(Data);
    *Count = Size / sizeof(**Types);
    return S_OK;
}

/* The default value of a transform key, its friendly name */
static
HRESULT
MpReadName(
    _In_ HKEY Key,
    _Outptr_ PWSTR* Name)
{
    DWORD Size = 0;
    PWSTR Text;
    LSTATUS Status;

    *Name = nullptr;
    Status = RegGetValueW(Key, nullptr, nullptr, RRF_RT_REG_SZ, nullptr, nullptr, &Size);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    Text = static_cast<PWSTR>(CoTaskMemAlloc(Size));
    if (Text == nullptr)
        return E_OUTOFMEMORY;
    Status = RegGetValueW(Key, nullptr, nullptr, RRF_RT_REG_SZ, nullptr, Text, &Size);
    if (Status != ERROR_SUCCESS)
    {
        CoTaskMemFree(Text);
        return HRESULT_FROM_WIN32(Status);
    }

    *Name = Text;
    return S_OK;
}

/* The Attributes value, an attribute blob, merged into a store */
static
HRESULT
MpReadAttributes(
    _In_ HKEY Key,
    _In_ IMFAttributes* Attributes)
{
    DWORD Size = 0;
    DWORD Type;
    BYTE* Data;
    LSTATUS Status;
    HRESULT hr;

    Status = RegQueryValueExW(Key, L"Attributes", nullptr, &Type, nullptr, &Size);
    if (Status == ERROR_FILE_NOT_FOUND)
        return S_OK;
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    Data = static_cast<BYTE*>(CoTaskMemAlloc(Size != 0 ? Size : 1));
    if (Data == nullptr)
        return E_OUTOFMEMORY;
    Status = RegQueryValueExW(Key, L"Attributes", nullptr, &Type, Data, &Size);
    hr = Status == ERROR_SUCCESS ? MFInitAttributesFromBlob(Attributes, Data, Size) : HRESULT_FROM_WIN32(Status);
    CoTaskMemFree(Data);
    return hr;
}

/* Whether the query type is one of the registered ones; only an exact major and subtype pair counts */
static
BOOLEAN
MpHasType(
    _In_reads_(Count) const MFT_REGISTER_TYPE_INFO* Types,
    _In_ UINT32 Count,
    _In_ const MFT_REGISTER_TYPE_INFO* Wanted)
{
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (IsEqualGUID(Types[Index].guidSubtype, Wanted->guidSubtype) &&
            IsEqualGUID(Types[Index].guidMajorType, Wanted->guidMajorType))
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* Builds the activate for one registration that matched */
static
HRESULT
MpCreateRegistryActivate(
    _In_ HKEY Key,
    _In_ REFCLSID Clsid,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ PCWSTR DeviceInstanceId,
    _In_ IMFAttributes* Registered,
    _Outptr_ IMFActivate** Result)
{
    MFT_REGISTER_TYPE_INFO* Inputs = nullptr;
    MFT_REGISTER_TYPE_INFO* Outputs = nullptr;
    IMFActivate* Activate = nullptr;
    UINT32 InputCount = 0;
    UINT32 OutputCount = 0;
    PWSTR Name = nullptr;
    HRESULT hr;

    hr = MpReadTypes(Key, FALSE, &Inputs, &InputCount);
    if (SUCCEEDED(hr))
        hr = MpReadTypes(Key, TRUE, &Outputs, &OutputCount);
    if (SUCCEEDED(hr))
        hr = MpCreateTransformActivate(&Activate);
    if (SUCCEEDED(hr))
        hr = Registered->CopyAllItems(Activate);
    if (SUCCEEDED(hr))
        hr = Activate->SetGUID(MF_TRANSFORM_CATEGORY_Attribute, Category);
    if (SUCCEEDED(hr))
        hr = Activate->SetGUID(MFT_TRANSFORM_CLSID_Attribute, Clsid);
    if (SUCCEEDED(hr))
        hr = Activate->SetBlob(MFT_OUTPUT_TYPES_Attributes, reinterpret_cast<UINT8*>(Outputs),
                               OutputCount * sizeof(*Outputs));
    if (SUCCEEDED(hr) && SUCCEEDED(MpReadName(Key, &Name)))
        hr = Activate->SetString(MFT_FRIENDLY_NAME_Attribute, Name);
    if (SUCCEEDED(hr))
        hr = Activate->SetUINT32(MF_TRANSFORM_FLAGS_Attribute, Flags);
    if (SUCCEEDED(hr) && DeviceInstanceId != nullptr)
        hr = Activate->SetString(MpDeviceInstanceIdAttribute, DeviceInstanceId);
    if (SUCCEEDED(hr))
        hr = Activate->SetBlob(MFT_INPUT_TYPES_Attributes, reinterpret_cast<UINT8*>(Inputs),
                               InputCount * sizeof(*Inputs));

    CoTaskMemFree(Name);
    CoTaskMemFree(Inputs);
    CoTaskMemFree(Outputs);
    if (FAILED(hr))
    {
        if (Activate != nullptr)
            Activate->Release();
        return hr;
    }

    *Result = Activate;
    return S_OK;
}

/*
 * Checks one registration against a query. Matched is FALSE for one that is skipped,
 * a failure aborts the whole enumeration as on Windows.
 */
static
HRESULT
MpCheckRegistration(
    _In_ HKEY Root,
    _In_ REFCLSID Clsid,
    _In_opt_ PCWSTR DeviceInstanceId,
    _In_ REFGUID Category,
    _In_ UINT32 Wanted,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List)
{
    MFT_REGISTER_TYPE_INFO* Types;
    IMFAttributes* Registered = nullptr;
    IMFActivate* Activate;
    UINT32 TypeCount;
    UINT32 Merit;
    DWORD Flags = 0;
    DWORD Size = sizeof(Flags);
    DWORD Type;
    BOOLEAN Matched;
    LSTATUS Status;
    HKEY Key;
    HRESULT hr;

    if (FAILED(MpOpenSubkey(Root, Clsid, KEY_READ, &Key)))
        return S_OK;

    /* A registration without MFTFlags is a synchronous transform */
    Status = RegQueryValueExW(Key, L"MFTFlags", nullptr, &Type, reinterpret_cast<BYTE*>(&Flags), &Size);
    if (Status == ERROR_FILE_NOT_FOUND)
        Flags = MFT_ENUM_FLAG_SYNCMFT;
    else if (Status != ERROR_SUCCESS || Type != REG_DWORD)
        goto Skip;

    if ((~Wanted & Flags & MP_OPTIONAL_FLAGS) != 0 || (Flags & Wanted & MP_KIND_FLAGS) == 0)
        goto Skip;

    Matched = TRUE;
    if (Input != nullptr)
    {
        if (FAILED(MpReadTypes(Key, FALSE, &Types, &TypeCount)))
            goto Skip;
        Matched = MpHasType(Types, TypeCount, Input);
        CoTaskMemFree(Types);
    }
    if (Matched && Output != nullptr)
    {
        if (FAILED(MpReadTypes(Key, TRUE, &Types, &TypeCount)))
            goto Skip;
        Matched = MpHasType(Types, TypeCount, Output);
        CoTaskMemFree(Types);
    }
    if (!Matched)
        goto Skip;

    hr = MpCreateAttributes(&Registered);
    if (SUCCEEDED(hr))
        hr = MpReadAttributes(Key, Registered);
    if (FAILED(hr))
    {
        if (Registered != nullptr)
            Registered->Release();
        RegCloseKey(Key);
        return hr;
    }

    /* Transforms that claim a merit are hardware ones, whatever their flags say */
    if (SUCCEEDED(Registered->GetUINT32(MFT_CODEC_MERIT_Attribute, &Merit)) && Merit != 0 &&
        (Wanted & MFT_ENUM_FLAG_HARDWARE) == 0)
    {
        Registered->Release();
        goto Skip;
    }

    hr = MpCreateRegistryActivate(Key, Clsid, Category, Flags, DeviceInstanceId, Registered, &Activate);
    Registered->Release();
    RegCloseKey(Key);
    if (FAILED(hr))
        return hr;

    hr = MpActivateListAdd(List, Activate);
    Activate->Release();
    return hr;

Skip:
    RegCloseKey(Key);
    return S_OK;
}

HRESULT
MpMftEnumRegistry(
    _In_ HKEY Root,
    _In_opt_ PCWSTR DeviceInstanceId,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List)
{
    HKEY Enumerated = Root;
    HKEY Categories;
    WCHAR Name[37];
    DWORD NameLength;
    DWORD Index;
    LSTATUS Status;
    CLSID Clsid;
    HRESULT hr;

    /* GUID_NULL lists every registration, any other category lists its own subkey */
    if (!IsEqualGUID(Category, GUID_NULL))
    {
        hr = MpRegResult(RegOpenKeyExW(Root, MP_CATEGORIES_KEY, 0, KEY_READ, &Categories));
        if (SUCCEEDED(hr))
        {
            hr = MpOpenSubkey(Categories, Category, KEY_READ, &Enumerated);
            RegCloseKey(Categories);
        }
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return S_OK;
        if (FAILED(hr))
            return hr;
    }

    hr = S_OK;
    for (Index = 0;; Index++)
    {
        NameLength = _countof(Name);
        Status = RegEnumKeyExW(Enumerated, Index, Name, &NameLength, nullptr, nullptr, nullptr, nullptr);
        if (Status == ERROR_NO_MORE_ITEMS)
            break;
        if (Status == ERROR_MORE_DATA)
            continue;
        if (Status != ERROR_SUCCESS)
        {
            hr = HRESULT_FROM_WIN32(Status);
            break;
        }
        if (!MpParseKeyName(Name, &Clsid))
            continue;

        hr = MpCheckRegistration(Root, Clsid, DeviceInstanceId, Category, Flags, Input, Output, List);
        if (FAILED(hr))
            break;
    }

    if (Enumerated != Root)
        RegCloseKey(Enumerated);
    return hr;
}

/* The registrations in one adapter's driver key */
static
HRESULT
MpMftEnumDevice(
    _In_z_ PCWSTR Interface,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List)
{
    WCHAR InstanceId[MAX_DEVICE_ID_LEN];
    DEVPROPTYPE Type;
    DEVINST Instance;
    ULONG Size = sizeof(InstanceId);
    HKEY Software;
    HKEY Root;
    HRESULT hr;

    if (CM_Get_Device_Interface_PropertyW(Interface, &MpDeviceInstanceIdKey, &Type, reinterpret_cast<BYTE*>(InstanceId),
                                          &Size, 0) != CR_SUCCESS ||
        CM_Locate_DevNodeW(&Instance, InstanceId, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Open_DevNode_Key(Instance, KEY_READ, 0, RegDisposition_OpenExisting, &Software, CM_REGISTRY_SOFTWARE) !=
            CR_SUCCESS)
    {
        return S_OK;
    }

    hr = MpRegResult(RegOpenKeyExW(Software, MP_TRANSFORMS_KEY, 0, KEY_READ, &Root));
    RegCloseKey(Software);
    if (FAILED(hr))
        return S_OK;

    hr = MpMftEnumRegistry(Root, InstanceId, Category, Flags, Input, Output, List);
    RegCloseKey(Root);
    return hr;
}

HRESULT
MpMftEnumDevices(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List)
{
    GUID Interfaces = MpDisplayDeviceArrival;
    PWSTR Names;
    PWSTR Each;
    ULONG Length = 0;
    CONFIGRET Result;
    HRESULT hr;

    Result = CM_Get_Device_Interface_List_SizeW(&Length, &Interfaces, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (Result != CR_SUCCESS)
        return HRESULT_FROM_WIN32(CM_MapCrToWin32Err(Result, ERROR_INVALID_DATA));

    Names = static_cast<PWSTR>(CoTaskMemAlloc(Length * sizeof(*Names)));
    if (Names == nullptr)
        return E_OUTOFMEMORY;
    Result = CM_Get_Device_Interface_ListW(&Interfaces, nullptr, Names, Length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (Result != CR_SUCCESS)
    {
        CoTaskMemFree(Names);
        return HRESULT_FROM_WIN32(CM_MapCrToWin32Err(Result, ERROR_INVALID_DATA));
    }

    hr = S_OK;
    for (Each = Names; *Each != UNICODE_NULL && SUCCEEDED(hr); Each += wcslen(Each) + 1)
        hr = MpMftEnumDevice(Each, Category, Flags, Input, Output, List);

    CoTaskMemFree(Names);
    return hr;
}

/* Removes a transform key and its entry in every category */
static
HRESULT
MpDeleteRegistration(
    _In_ REFCLSID Clsid)
{
    WCHAR Name[37];
    WCHAR CategoryName[MAX_PATH];
    DWORD Length;
    DWORD Index;
    HKEY Categories;
    HKEY Category;
    HKEY Root;
    LSTATUS Status;
    HRESULT Result = S_OK;
    HRESULT hr;

    hr = MpRegResult(RegOpenKeyExW(HKEY_CLASSES_ROOT, MP_TRANSFORMS_KEY, 0, KEY_READ | KEY_WRITE | DELETE, &Root));
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        return S_OK;
    if (FAILED(hr))
        return hr;

    MpMftKeyName(Clsid, Name);
    Status = RegDeleteTreeW(Root, Name);
    if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
        Result = HRESULT_FROM_WIN32(Status);

    if (RegOpenKeyExW(Root, MP_CATEGORIES_KEY, 0, KEY_READ, &Categories) == ERROR_SUCCESS)
    {
        for (Index = 0;; Index++)
        {
            Length = _countof(CategoryName);
            Status = RegEnumKeyExW(Categories, Index, CategoryName, &Length, nullptr, nullptr, nullptr, nullptr);
            if (Status == ERROR_NO_MORE_ITEMS)
                break;
            if (Status != ERROR_SUCCESS)
            {
                Result = HRESULT_FROM_WIN32(Status);
                continue;
            }

            Status = RegOpenKeyExW(Categories, CategoryName, 0, KEY_READ | KEY_WRITE | DELETE, &Category);
            if (Status == ERROR_SUCCESS)
            {
                Status = RegDeleteTreeW(Category, Name);
                RegCloseKey(Category);
            }
            if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
                Result = HRESULT_FROM_WIN32(Status);
        }
        RegCloseKey(Categories);
    }

    RegCloseKey(Root);
    return Result;
}

/* Whatever the old DirectShow filter cache held is stale once a transform registration changes */
static
HRESULT
MpFlushFilterCache(VOID)
{
    LSTATUS Status = RegDeleteTreeW(HKEY_CURRENT_USER, MP_FILTER_CACHE_KEY);

    return Status == ERROR_SUCCESS || Status == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(Status);
}

static
HRESULT
MpSetBinary(
    _In_ HKEY Key,
    _In_z_ PCWSTR Name,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size)
{
    return MpRegResult(RegSetValueExW(Key, Name, 0, REG_BINARY, static_cast<const BYTE*>(Data), Size));
}

/* Writes the values of a registration into its key */
static
HRESULT
MpWriteRegistration(
    _In_ HKEY Key,
    _In_z_ PCWSTR Name,
    _In_ UINT32 Flags,
    _In_ UINT32 InputCount,
    _In_reads_opt_(InputCount) const MFT_REGISTER_TYPE_INFO* Inputs,
    _In_ UINT32 OutputCount,
    _In_reads_opt_(OutputCount) const MFT_REGISTER_TYPE_INFO* Outputs,
    _In_opt_ IMFAttributes* Attributes)
{
    UINT8* Blob;
    UINT32 Size;
    SIZE_T Length;
    HRESULT hr;

    Length = wcslen(Name);
    if (Length > MP_MAX_TRANSFORM_NAME)
        return E_INVALIDARG;

    hr = MpRegResult(RegSetValueExW(Key, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(Name),
                                    static_cast<DWORD>((Length + 1) * sizeof(*Name))));
    if (SUCCEEDED(hr) && InputCount != 0 && Inputs != nullptr)
        hr = MpSetBinary(Key, L"InputTypes", Inputs, InputCount * sizeof(*Inputs));
    if (SUCCEEDED(hr) && OutputCount != 0 && Outputs != nullptr)
        hr = MpSetBinary(Key, L"OutputTypes", Outputs, OutputCount * sizeof(*Outputs));
    if (FAILED(hr))
        return hr;

    if (Attributes != nullptr)
    {
        hr = MFGetAttributesAsBlobSize(Attributes, &Size);
        if (FAILED(hr))
            return hr;
        Blob = static_cast<UINT8*>(CoTaskMemAlloc(Size));
        if (Blob == nullptr)
            return E_OUTOFMEMORY;
        hr = MFGetAttributesAsBlob(Attributes, Blob, Size);
        if (SUCCEEDED(hr))
            hr = MpSetBinary(Key, L"Attributes", Blob, Size);
        CoTaskMemFree(Blob);
        if (FAILED(hr))
            return hr;
    }

    if (Flags != 0)
    {
        hr = MpRegResult(RegSetValueExW(Key, L"MFTFlags", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&Flags),
                                        sizeof(Flags)));
    }
    return hr;
}

/* Creates Categories\<category>\<clsid> */
static
HRESULT
MpAddToCategory(
    _In_ HKEY Root,
    _In_ REFCLSID Clsid,
    _In_ REFGUID Category)
{
    WCHAR Path[100];
    WCHAR CategoryName[37];
    WCHAR Name[37];
    HKEY Key;
    HRESULT hr;

    MpMftKeyName(Category, CategoryName);
    MpMftKeyName(Clsid, Name);
    swprintf_s(Path, MP_CATEGORIES_KEY L"\\%s\\%s", CategoryName, Name);
    hr = MpRegResult(RegCreateKeyExW(Root, Path, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &Key, nullptr));
    if (SUCCEEDED(hr))
        RegCloseKey(Key);
    return hr;
}

STDAPI
MFTRegister(
    _In_ CLSID clsidMFT,
    _In_ GUID guidCategory,
    _In_ LPWSTR pszName,
    _In_ UINT32 Flags,
    _In_ UINT32 cInputTypes,
    _In_reads_opt_(cInputTypes) MFT_REGISTER_TYPE_INFO* pInputTypes,
    _In_ UINT32 cOutputTypes,
    _In_reads_opt_(cOutputTypes) MFT_REGISTER_TYPE_INFO* pOutputTypes,
    _In_opt_ IMFAttributes* pAttributes)
{
    WCHAR Name[37];
    HKEY Root;
    HKEY Key = nullptr;
    HRESULT hr;

    hr = MpRegResult(RegCreateKeyExW(HKEY_CLASSES_ROOT, MP_TRANSFORMS_KEY, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr,
                                     &Root, nullptr));
    if (SUCCEEDED(hr))
    {
        MpMftKeyName(clsidMFT, Name);
        hr = MpRegResult(RegCreateKeyExW(Root, Name, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &Key, nullptr));
        if (SUCCEEDED(hr) && pszName == nullptr)
            hr = E_POINTER;
        if (SUCCEEDED(hr))
            hr = MpWriteRegistration(Key, pszName, Flags, cInputTypes, pInputTypes, cOutputTypes, pOutputTypes,
                                     pAttributes);
        if (SUCCEEDED(hr))
            hr = MpAddToCategory(Root, clsidMFT, guidCategory);
        if (Key != nullptr)
            RegCloseKey(Key);
        RegCloseKey(Root);
    }

    if (SUCCEEDED(hr))
        MpFlushFilterCache();
    else
        MpDeleteRegistration(clsidMFT);
    return hr;
}

STDAPI
MFTUnregister(
    _In_ CLSID clsidMFT)
{
    HRESULT Result;
    HRESULT hr;

    Result = MpDeleteRegistration(clsidMFT);
    hr = MpFlushFilterCache();
    return FAILED(Result) ? Result : hr;
}

STDAPI
MFTGetInfo(
    _In_ CLSID clsidMFT,
    _Out_opt_ LPWSTR* pszName,
    _Outptr_opt_result_buffer_(*pcInputTypes) MFT_REGISTER_TYPE_INFO** ppInputTypes,
    _Out_opt_ UINT32* pcInputTypes,
    _Outptr_opt_result_buffer_(*pcOutputTypes) MFT_REGISTER_TYPE_INFO** ppOutputTypes,
    _Out_opt_ UINT32* pcOutputTypes,
    _Outptr_opt_result_maybenull_ IMFAttributes** ppAttributes)
{
    HKEY Root;
    HKEY Key;
    HRESULT hr;

    if (pszName != nullptr)
        *pszName = nullptr;
    if (ppInputTypes != nullptr)
        *ppInputTypes = nullptr;
    if (pcInputTypes != nullptr)
        *pcInputTypes = 0;
    if (ppOutputTypes != nullptr)
        *ppOutputTypes = nullptr;
    if (pcOutputTypes != nullptr)
        *pcOutputTypes = 0;
    if (ppAttributes != nullptr)
        *ppAttributes = nullptr;
    if ((ppInputTypes != nullptr && pcInputTypes == nullptr) || (ppOutputTypes != nullptr && pcOutputTypes == nullptr))
        return E_POINTER;

    hr = MpRegResult(RegOpenKeyExW(HKEY_CLASSES_ROOT, MP_TRANSFORMS_KEY, 0, KEY_READ, &Root));
    if (FAILED(hr))
        return hr;
    hr = MpOpenSubkey(Root, clsidMFT, KEY_READ, &Key);
    RegCloseKey(Root);
    if (FAILED(hr))
        return hr;

    if (pszName != nullptr)
        hr = MpReadName(Key, pszName);
    if (SUCCEEDED(hr) && ppInputTypes != nullptr)
        hr = MpReadTypes(Key, FALSE, ppInputTypes, pcInputTypes);
    if (SUCCEEDED(hr) && ppOutputTypes != nullptr)
        hr = MpReadTypes(Key, TRUE, ppOutputTypes, pcOutputTypes);
    if (SUCCEEDED(hr) && ppAttributes != nullptr)
    {
        hr = MpCreateAttributes(ppAttributes);
        if (SUCCEEDED(hr))
            hr = MpReadAttributes(Key, *ppAttributes);
    }
    RegCloseKey(Key);

    if (FAILED(hr))
    {
        if (pszName != nullptr)
        {
            CoTaskMemFree(*pszName);
            *pszName = nullptr;
        }
        if (ppInputTypes != nullptr)
        {
            CoTaskMemFree(*ppInputTypes);
            *ppInputTypes = nullptr;
            *pcInputTypes = 0;
        }
        if (ppOutputTypes != nullptr)
        {
            CoTaskMemFree(*ppOutputTypes);
            *ppOutputTypes = nullptr;
            *pcOutputTypes = 0;
        }
        if (ppAttributes != nullptr && *ppAttributes != nullptr)
        {
            (*ppAttributes)->Release();
            *ppAttributes = nullptr;
        }
    }
    return hr;
}
