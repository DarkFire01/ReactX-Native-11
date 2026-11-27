/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Transform enumeration, sorting and filtering
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <dxgi1_4.h>
#include <stdio.h>

#define MP_TRANSFORMS_KEY           L"MediaFoundation\\Transforms"
#define MP_HARDWARE_MFT_KEY         L"Software\\Microsoft\\Windows Media Foundation\\HardwareMFT"

/* Every flag MFTEnumEx accepts */
#define MP_VALID_ENUM_FLAGS         0x100007FF

/* What a flags value of zero stands for */
#define MP_DEFAULT_ENUM_FLAGS       (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER)

/* Registry lists consulted by sorting, which IMFPluginControl also names */
#define MP_PLUGIN_TYPE_NONE         0xFFFFFFFF

/* MFGetMFTMerit sets this bit on a merit the transform proved */
#define MP_VERIFIED_MERIT           0x80000000

/* What MFGetMFTMerit returns for a verifier of the wrong length */
#define MP_E_MERIT_VERIFIER         static_cast<HRESULT>(0xC2120007)

HRESULT
MpActivateListAdd(
    _Inout_ MP_ACTIVATE_LIST* List,
    _In_ IMFActivate* Activate)
{
    IMFActivate** Grown;
    UINT32 Capacity;

    if (List->Count == List->Capacity)
    {
        Capacity = List->Capacity == 0 ? 16 : List->Capacity * 2;
        Grown = static_cast<IMFActivate**>(CoTaskMemRealloc(List->Items, Capacity * sizeof(*Grown)));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        List->Items = Grown;
        List->Capacity = Capacity;
    }

    Activate->AddRef();
    List->Items[List->Count++] = Activate;
    return S_OK;
}

VOID
MpActivateListFree(
    _Inout_ MP_ACTIVATE_LIST* List)
{
    UINT32 Index;

    for (Index = 0; Index < List->Count; Index++)
        List->Items[Index]->Release();
    CoTaskMemFree(List->Items);
    ZeroMemory(List, sizeof(*List));
}

/* Moves one source's results to the end of the combined list */
static
VOID
MpActivateListAppend(
    _Inout_ MP_ACTIVATE_LIST* List,
    _Inout_ MP_ACTIVATE_LIST* Source,
    _In_ HRESULT Status)
{
    UINT32 Index;

    /* A source that failed adds nothing */
    if (SUCCEEDED(Status))
    {
        for (Index = 0; Index < Source->Count; Index++)
        {
            if (FAILED(MpActivateListAdd(List, Source->Items[Index])))
                break;
        }
    }
    MpActivateListFree(Source);
}

static
UINT32
MpGetUInt32(
    _In_ IMFAttributes* Attributes,
    _In_ REFGUID Key,
    _In_ UINT32 Default)
{
    UINT32 Value;

    return SUCCEEDED(Attributes->GetUINT32(Key, &Value)) ? Value : Default;
}

/* Whether hardware transforms of a category are switched on under the HardwareMFT key */
static
BOOLEAN
MpIsHardwareEnabled(
    _In_ REFGUID Category)
{
    static const struct
    {
        const GUID* Category;
        PCWSTR Value;
        DWORD Default;
    } Switches[] =
    {
        { &MFT_CATEGORY_VIDEO_DECODER, L"EnableDecoders", 0 },
        { &MFT_CATEGORY_AUDIO_DECODER, L"EnableDecoders", 0 },
        { &MFT_CATEGORY_VIDEO_ENCODER, L"EnableEncoders", 1 },
        { &MFT_CATEGORY_AUDIO_ENCODER, L"EnableEncoders", 1 },
        { &MFT_CATEGORY_VIDEO_PROCESSOR, L"EnableVideoProcessors", 1 },
    };
    DWORD Value;
    DWORD Size;

    for (const auto& Switch : Switches)
    {
        if (!IsEqualGUID(*Switch.Category, Category))
            continue;

        Size = sizeof(Value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, MP_HARDWARE_MFT_KEY, Switch.Value, RRF_RT_REG_DWORD, nullptr, &Value,
                         &Size) != ERROR_SUCCESS)
        {
            return Switch.Default != 0;
        }
        return Value != 0;
    }
    return TRUE;
}

/*
 * Video formats whose own Microsoft decoder goes ahead of everything but local transforms.
 * Windows keeps the same table.
 */
static const struct
{
    GUID Subtype;
    CLSID Decoder;
} MpPriorityDecoders[] =
{
    { { 0x34363248, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } },
      { 0x62ce7e72, 0x4c71, 0x4d20, { 0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d } } },
    { { 0x3f40f4f0, 0x5622, 0x4ff8, { 0xb6, 0xd8, 0xa1, 0x7a, 0x58, 0x4b, 0xee, 0x5e } },
      { 0x62ce7e72, 0x4c71, 0x4d20, { 0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d } } },
    { { 0x31435657, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } },
      { 0x82d353df, 0x90bd, 0x4382, { 0x8b, 0xc2, 0x3f, 0x61, 0x92, 0xb7, 0x6e, 0x34 } } },
    { { 0x3147504d, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } },
      { 0x2d709e52, 0x123f, 0x49b5, { 0x9c, 0xbc, 0x9a, 0xf5, 0xcd, 0xe2, 0x8f, 0xb9 } } },
    { { 0xe06d8026, 0xdb46, 0x11cf, { 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea } },
      { 0x2d709e52, 0x123f, 0x49b5, { 0x9c, 0xbc, 0x9a, 0xf5, 0xcd, 0xe2, 0x8f, 0xb9 } } },
};

static
BOOLEAN
MpIsPrioritySubtype(
    _In_ REFGUID Subtype)
{
    for (const auto& Entry : MpPriorityDecoders)
    {
        if (IsEqualGUID(Entry.Subtype, Subtype))
            return TRUE;
    }
    return FALSE;
}

static
BOOLEAN
MpIsPriorityDecoder(
    _In_ REFGUID Subtype,
    _In_ REFCLSID Clsid)
{
    for (const auto& Entry : MpPriorityDecoders)
    {
        if (IsEqualGUID(Entry.Subtype, Subtype) && IsEqualGUID(Entry.Decoder, Clsid))
            return TRUE;
    }
    return FALSE;
}

/* The CLSID a Preferred or PreferredByOutputType list names for a subtype */
static
BOOLEAN
MpGetPreferredClsid(
    _In_ DWORD PluginType,
    _In_z_ PCWSTR Selector,
    _Out_ CLSID* Clsid)
{
    WCHAR Text[64];
    DWORD Size = sizeof(Text);
    PCWSTR Key;

    if (PluginType == MF_Plugin_Type_MFT)
        Key = MP_TRANSFORMS_KEY L"\\Preferred";
    else if (PluginType == MF_Plugin_Type_MFT_MatchOutputType)
        Key = MP_TRANSFORMS_KEY L"\\PreferredByOutputType";
    else
        return FALSE;

    if (RegGetValueW(HKEY_CLASSES_ROOT, Key, Selector, RRF_RT_REG_SZ, nullptr, Text, &Size) != ERROR_SUCCESS)
        return FALSE;
    return SUCCEEDED(IIDFromString(Text, Clsid));
}

/* Whether the DoNotUse list names a transform */
static
BOOLEAN
MpIsDisabled(
    _In_ DWORD PluginType,
    _In_ REFCLSID Clsid)
{
    WCHAR Name[64];
    DWORD Length;
    DWORD Index;
    CLSID Listed;
    HKEY Key;
    BOOLEAN Disabled = FALSE;

    if (PluginType != MF_Plugin_Type_MFT && PluginType != MF_Plugin_Type_MFT_MatchOutputType)
        return FALSE;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, MP_TRANSFORMS_KEY L"\\DoNotUse", 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;

    for (Index = 0; !Disabled; Index++)
    {
        Length = _countof(Name);
        if (RegEnumValueW(Key, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        Disabled = SUCCEEDED(IIDFromString(Name, &Listed)) && IsEqualGUID(Listed, Clsid);
    }
    RegCloseKey(Key);
    return Disabled;
}

/* Places Item at Position in the first Written entries of Sorted */
static
VOID
MpInsertAt(
    _Inout_updates_(Written + 1) IMFActivate** Sorted,
    _In_ UINT32 Written,
    _In_ UINT32 Position,
    _In_ IMFActivate* Item)
{
    memmove(&Sorted[Position + 1], &Sorted[Position], (Written - Position) * sizeof(*Sorted));
    Sorted[Position] = Item;
}

/*
 * MFT_ENUM_FLAG_SORTANDFILTER: local transforms, the Microsoft decoder of a priority format, merit order,
 * then the preferred one and the rest, without the disabled ones. Like Windows it can return a positive status.
 */
static
HRESULT
MpSortAndFilter(
    _In_ REFGUID Category,
    _In_ REFGUID InputSubtype,
    _In_ REFGUID OutputSubtype,
    _Inout_updates_(*Count) IMFActivate** Items,
    _Inout_ UINT32* Count)
{
    IMFActivate** Sorted;
    IMFActivate* Item;
    WCHAR Selector[40] = L"";
    DWORD PluginType = MP_PLUGIN_TYPE_NONE;
    BOOLEAN PriorityDecoders;
    BOOLEAN PreferredFound = FALSE;
    BOOLEAN Preferred;
    UINT32 Total = *Count;
    UINT32 Written = 0;
    UINT32 Locals = 0;
    UINT32 Priorities = 0;
    UINT32 Merits = 0;
    UINT32 Merit;
    UINT32 Index;
    UINT32 Slot;
    UINT32 UrlLength;
    CLSID Clsid;
    CLSID PreferredClsid;
    HRESULT hr = S_OK;

    if (IsEqualGUID(Category, MFT_CATEGORY_VIDEO_DECODER) || IsEqualGUID(Category, MFT_CATEGORY_AUDIO_DECODER) ||
        IsEqualGUID(Category, MFT_CATEGORY_DEMULTIPLEXER))
    {
        PluginType = MF_Plugin_Type_MFT;
        hr = StringFromGUID2(InputSubtype, Selector, _countof(Selector));
    }
    else if (IsEqualGUID(Category, MFT_CATEGORY_VIDEO_ENCODER) || IsEqualGUID(Category, MFT_CATEGORY_AUDIO_ENCODER) ||
             IsEqualGUID(Category, MFT_CATEGORY_MULTIPLEXER))
    {
        PluginType = MF_Plugin_Type_MFT_MatchOutputType;
        hr = StringFromGUID2(OutputSubtype, Selector, _countof(Selector));
    }
    PriorityDecoders = IsEqualGUID(Category, MFT_CATEGORY_VIDEO_DECODER) && MpIsPrioritySubtype(InputSubtype);

    if (Total == 0)
        return hr;
    Sorted = static_cast<IMFActivate**>(CoTaskMemAlloc(Total * sizeof(*Sorted)));
    if (Sorted == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < Total; Index++)
    {
        Item = Items[Index];

        /* Each new local transform goes in front of the earlier ones */
        if (Total > 1 && MpGetUInt32(Item, MFT_PROCESS_LOCAL_Attribute, 0) != 0)
        {
            MpInsertAt(Sorted, Written++, 0, Item);
            Locals++;
            continue;
        }

        Clsid = GUID_NULL;
        Item->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid);
        if (PriorityDecoders && Total > 1 && MpIsPriorityDecoder(InputSubtype, Clsid))
        {
            MpInsertAt(Sorted, Written++, Locals, Item);
            Priorities++;
            continue;
        }

        /* Higher merit first, a later transform going ahead of an equal one */
        Merit = MpGetUInt32(Item, MFT_CODEC_MERIT_Attribute, 0);
        if (Total > 1 && Merit != 0)
        {
            hr = S_OK;
            for (Slot = 0; Slot < Merits; Slot++)
            {
                if (Merit >= MpGetUInt32(Sorted[Locals + Priorities + Slot], MFT_CODEC_MERIT_Attribute, 0))
                    break;
            }
            MpInsertAt(Sorted, Written++, Locals + Priorities + Slot, Item);
            Merits++;
            continue;
        }

        Preferred = FALSE;
        if (!IsEqualGUID(Clsid, GUID_NULL))
        {
            if (MpIsDisabled(PluginType, Clsid))
            {
                Item->Release();
                continue;
            }
            if (!PreferredFound && Total > 1 && MpGetPreferredClsid(PluginType, Selector, &PreferredClsid) &&
                IsEqualGUID(PreferredClsid, Clsid))
            {
                Preferred = TRUE;
                PreferredFound = TRUE;
            }
        }

        /* The policy checks pass under the default policy, and their status replaces the one so far */
        if (SUCCEEDED(Item->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &UrlLength)) ||
            PluginType != MP_PLUGIN_TYPE_NONE)
        {
            hr = S_OK;
        }

        if (Preferred)
            MpInsertAt(Sorted, Written++, Locals + Priorities + Merits, Item);
        else
            Sorted[Written++] = Item;
    }

    memcpy(Items, Sorted, Written * sizeof(*Items));
    CoTaskMemFree(Sorted);
    *Count = Written;
    return hr;
}

STDAPI
MFTEnumEx(
    _In_ GUID guidCategory,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* pInputType,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* pOutputType,
    _Outptr_result_buffer_(*pnumMFTActivate) IMFActivate*** pppMFTActivate,
    _Out_ UINT32* pnumMFTActivate)
{
    MP_ACTIVATE_LIST All = {};
    MP_ACTIVATE_LIST Source = {};
    UINT32 Requested;
    UINT32 Wanted;
    HKEY Root;
    HRESULT hr;

    if (pppMFTActivate == nullptr || pnumMFTActivate == nullptr)
        return E_POINTER;
    *pnumMFTActivate = 0;
    *pppMFTActivate = nullptr;

    if ((Flags & ~MP_VALID_ENUM_FLAGS) != 0)
        return HRESULT_FROM_WIN32(ERROR_INVALID_FLAGS);

    Requested = Flags != 0 ? Flags : MP_DEFAULT_ENUM_FLAGS;
    if ((Requested & (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE)) == 0)
        Requested |= MFT_ENUM_FLAG_SYNCMFT;

    /* Driver registered transforms still come when the HardwareMFT switch turns the others off */
    Wanted = Requested;
    if ((Wanted & MFT_ENUM_FLAG_HARDWARE) != 0 && !MpIsHardwareEnabled(guidCategory))
        Wanted &= ~MFT_ENUM_FLAG_HARDWARE;

    if ((Wanted & MFT_ENUM_FLAG_LOCALMFT) != 0)
    {
        hr = MpMftEnumLocal(guidCategory, Wanted, pInputType, pOutputType, &All);
        if (FAILED(hr))
        {
            MpActivateListFree(&All);
            return hr;
        }
    }

    hr = HRESULT_FROM_WIN32(RegOpenKeyExW(HKEY_CLASSES_ROOT, MP_TRANSFORMS_KEY, 0, KEY_READ, &Root));
    if (SUCCEEDED(hr))
    {
        hr = MpMftEnumRegistry(Root, nullptr, guidCategory, Wanted, pInputType, pOutputType, &Source);
        RegCloseKey(Root);
    }
    MpActivateListAppend(&All, &Source, hr);

    if ((Requested & MFT_ENUM_FLAG_HARDWARE) != 0)
    {
        hr = MpMftEnumDevices(guidCategory, Requested, pInputType, pOutputType, &Source);
        MpActivateListAppend(&All, &Source, hr);
    }

    hr = S_OK;
    if (All.Count != 0 && (Wanted & MFT_ENUM_FLAG_SORTANDFILTER) != 0)
    {
        hr = MpSortAndFilter(guidCategory, pInputType != nullptr ? pInputType->guidSubtype : GUID_NULL,
                             pOutputType != nullptr ? pOutputType->guidSubtype : GUID_NULL, All.Items, &All.Count);
        if (FAILED(hr))
        {
            MpActivateListFree(&All);
            return hr;
        }
    }

    if (All.Count == 0)
    {
        MpActivateListFree(&All);
        return hr;
    }

    /* The list's buffer is CoTaskMem, so it is handed over as it is */
    *pppMFTActivate = All.Items;
    *pnumMFTActivate = All.Count;
    return hr;
}

/* Whether a hardware transform belongs to the adapter MFTEnum2 was asked about */
static
BOOLEAN
MpIsAdapterTransform(
    _In_ IMFActivate* Activate,
    _In_ REFGUID Category,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _In_ const DXGI_ADAPTER_DESC1* Adapter)
{
    WCHAR Expected[16];
    PWSTR Vendor;
    UINT32 Length;
    UINT32 Flags;
    UINT32 Merit;
    BOOLEAN Keep;

    if (FAILED(Activate->GetAllocatedString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, &Vendor, &Length)))
        return FALSE;

    Keep = TRUE;
    if (IsEqualGUID(Category, MFT_CATEGORY_VIDEO_ENCODER))
    {
        if (FAILED(Activate->GetUINT32(MF_TRANSFORM_FLAGS_Attribute, &Flags)) ||
            (Flags & (MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE)) == 0)
        {
            Keep = FALSE;
        }
        else if (wcscmp(Vendor, L"VEN_1414") == 0)
        {
            /* Microsoft's Direct3D 12 encoders depend on codec support this layer does not probe */
            CoTaskMemFree(Vendor);
            return Output == nullptr;
        }
    }
    else if (!IsEqualGUID(Category, MFT_CATEGORY_ENCRYPTOR))
    {
        Keep = SUCCEEDED(Activate->GetUINT32(MFT_CODEC_MERIT_Attribute, &Merit));
    }

    if (Keep)
    {
        swprintf_s(Expected, L"VEN_%04X", Adapter->VendorId);
        Keep = _wcsicmp(Vendor, Expected) == 0 ||
               (Adapter->VendorId == 0x1002 && _wcsicmp(Vendor, L"AMD") == 0) ||
               (Adapter->VendorId == 0x4D4F4351 && _wcsicmp(Vendor, L"VEN_QCOM") == 0);
    }
    CoTaskMemFree(Vendor);
    return Keep;
}

/* The description of the adapter with the given LUID */
static
HRESULT
MpDescribeAdapter(
    _In_ const LUID* Luid,
    _Out_ DXGI_ADAPTER_DESC1* Desc)
{
    typedef HRESULT (WINAPI *PFN_CREATE_FACTORY)(REFIID, void**);
    PFN_CREATE_FACTORY CreateFactory;
    IDXGIFactory4* Factory;
    IDXGIAdapter1* Adapter;
    HMODULE Dxgi;
    HRESULT hr;

    Dxgi = LoadLibraryW(L"dxgi.dll");
    if (Dxgi == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    CreateFactory = reinterpret_cast<PFN_CREATE_FACTORY>(GetProcAddress(Dxgi, "CreateDXGIFactory"));
    if (CreateFactory == nullptr)
    {
        FreeLibrary(Dxgi);
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    hr = CreateFactory(IID_PPV_ARGS(&Factory));
    if (SUCCEEDED(hr))
    {
        hr = Factory->EnumAdapterByLuid(*Luid, IID_PPV_ARGS(&Adapter));
        if (SUCCEEDED(hr))
        {
            hr = Adapter->GetDesc1(Desc);
            Adapter->Release();
        }
        Factory->Release();
    }
    FreeLibrary(Dxgi);
    return hr;
}

STDAPI
MFTEnum2(
    _In_ GUID guidCategory,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* pInputType,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* pOutputType,
    _In_opt_ IMFAttributes* pAttributes,
    _Outptr_result_buffer_(*pnumMFTActivate) IMFActivate*** pppMFTActivate,
    _Out_ UINT32* pnumMFTActivate)
{
    DXGI_ADAPTER_DESC1 Desc;
    IMFActivate** Found = nullptr;
    IMFActivate** Kept;
    UINT32 FoundCount = 0;
    UINT32 KeptCount;
    UINT32 LuidSize = 0;
    UINT32 Index;
    LUID Luid = {};
    HRESULT hr;

    if (pppMFTActivate == nullptr || pnumMFTActivate == nullptr)
        return E_POINTER;
    *pnumMFTActivate = 0;

    /* The adapter only narrows hardware enumerations */
    if (pAttributes != nullptr && SUCCEEDED(pAttributes->GetBlobSize(MFT_ENUM_ADAPTER_LUID, &LuidSize)) &&
        (Flags & MFT_ENUM_FLAG_HARDWARE) == 0)
    {
        return E_INVALIDARG;
    }

    hr = MFTEnumEx(guidCategory, Flags, pInputType, pOutputType, &Found, &FoundCount);
    if (FAILED(hr))
        return hr;

    if (LuidSize == 0 || FoundCount == 0)
    {
        if (LuidSize == 0)
        {
            *pppMFTActivate = Found;
            *pnumMFTActivate = FoundCount;
            return hr;
        }
        CoTaskMemFree(Found);
        return hr;
    }

    hr = pAttributes->GetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<UINT8*>(&Luid), sizeof(Luid), nullptr);
    if (SUCCEEDED(hr))
        hr = MpDescribeAdapter(&Luid, &Desc);

    KeptCount = 0;
    Kept = nullptr;
    if (SUCCEEDED(hr))
    {
        Kept = static_cast<IMFActivate**>(CoTaskMemAlloc(FoundCount * sizeof(*Kept)));
        if (Kept == nullptr)
            hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr))
    {
        for (Index = 0; Index < FoundCount; Index++)
        {
            if (!MpIsAdapterTransform(Found[Index], guidCategory, pOutputType, &Desc))
                continue;
            Found[Index]->AddRef();
            Kept[KeptCount++] = Found[Index];
        }

        if (KeptCount != 0)
        {
            *pppMFTActivate = Kept;
            *pnumMFTActivate = KeptCount;
        }
        else
        {
            CoTaskMemFree(Kept);
        }
    }

    for (Index = 0; Index < FoundCount; Index++)
        Found[Index]->Release();
    CoTaskMemFree(Found);
    return hr;
}

STDAPI
MFTEnum(
    _In_ GUID guidCategory,
    _In_ UINT32 Flags,
    _In_opt_ MFT_REGISTER_TYPE_INFO* pInputType,
    _In_opt_ MFT_REGISTER_TYPE_INFO* pOutputType,
    _In_opt_ IMFAttributes* pAttributes,
    _Outptr_result_buffer_(*pcMFTs) CLSID** ppclsidMFT,
    _Out_ UINT32* pcMFTs)
{
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    CLSID* Clsids;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(pAttributes);

    if (ppclsidMFT == nullptr || pcMFTs == nullptr)
        return E_POINTER;
    *ppclsidMFT = nullptr;
    *pcMFTs = 0;

    /* Only system synchronous transforms, in registry order */
    hr = MFTEnumEx(guidCategory, MFT_ENUM_FLAG_SYNCMFT, pInputType, pOutputType, &Activates, &Count);
    if (FAILED(hr))
        return hr;
    if (Count == 0)
        return S_OK;

    Clsids = static_cast<CLSID*>(CoTaskMemAlloc(Count * sizeof(*Clsids)));
    if (Clsids == nullptr)
        hr = E_OUTOFMEMORY;
    else
        *ppclsidMFT = Clsids;

    for (Index = 0; Index < Count; Index++)
    {
        if (Clsids != nullptr && SUCCEEDED(Activates[Index]->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsids[Index])))
            (*pcMFTs)++;
        Activates[Index]->Release();
    }
    CoTaskMemFree(Activates);
    return SUCCEEDED(hr) ? S_OK : hr;
}

/*
 * Windows proves a transform's merit from a certificate in its binary. This takes the merit the
 * transform reports through its own attributes, which is what a certified hardware transform claims.
 */
STDAPI
MFGetMFTMerit(
    _Inout_ IUnknown* pMFT,
    _In_ UINT32 cbVerifier,
    _In_reads_bytes_(cbVerifier) const BYTE* verifier,
    _Out_ DWORD* merit)
{
    IMFTransform* Transform;
    IMFAttributes* Attributes;
    UINT32 Claimed = 0;

    UNREFERENCED_PARAMETER(verifier);

    if (pMFT == nullptr || merit == nullptr)
        return E_POINTER;
    *merit = 0;

    if (SUCCEEDED(pMFT->QueryInterface(IID_PPV_ARGS(&Transform))))
    {
        if (SUCCEEDED(Transform->GetAttributes(&Attributes)))
        {
            Claimed = MpGetUInt32(Attributes, MFT_CODEC_MERIT_Attribute, 0);
            Attributes->Release();
        }
        Transform->Release();
    }

    /* A transform that claims no merit fails before the verifier is looked at */
    if (Claimed == 0)
        return E_UNEXPECTED;
    if (cbVerifier != 0 && cbVerifier != sizeof(CLSID))
        return MP_E_MERIT_VERIFIER;
    *merit = MP_VERIFIED_MERIT | Claimed;
    return S_OK;
}

/* Enumerations read the registry each time, so there is no cache to drop */
EXTERN_C
VOID
WINAPI
MFInvalidateMFTEnumCache(VOID)
{
}
