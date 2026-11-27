/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The process wide plugin control and its preferred and disabled lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#define MP_TRANSFORMS_ROOT          L"MediaFoundation\\Transforms"
#define MP_SOURCES_ROOT             L"MediaFoundation\\MediaSources"
#define MP_USER_ROOT                L"Software\\Microsoft\\Windows Media Foundation"

/* The plugin types the lists exist for */
#define MP_PLUGIN_TYPES             3

typedef struct _MP_PLUGIN_ENTRY
{
    PWSTR Selector;
    CLSID Clsid;
} MP_PLUGIN_ENTRY;

typedef struct _MP_PLUGIN_LIST
{
    MP_PLUGIN_ENTRY* Entries;
    DWORD Count;
    DWORD Capacity;
} MP_PLUGIN_LIST;

static
HRESULT
MpPluginListInsert(
    _Inout_ MP_PLUGIN_LIST* List,
    _In_ DWORD Position,
    _In_opt_z_ PCWSTR Selector,
    _In_ REFCLSID Clsid)
{
    MP_PLUGIN_ENTRY* Grown;
    PWSTR Copy = nullptr;
    SIZE_T Size;

    if (Selector != nullptr)
    {
        Size = (wcslen(Selector) + 1) * sizeof(*Selector);
        Copy = static_cast<PWSTR>(CoTaskMemAlloc(Size));
        if (Copy == nullptr)
            return E_OUTOFMEMORY;
        memcpy(Copy, Selector, Size);
    }

    if (List->Count == List->Capacity)
    {
        DWORD NewCapacity = List->Capacity == 0 ? 16 : List->Capacity * 2;

        Grown = static_cast<MP_PLUGIN_ENTRY*>(CoTaskMemRealloc(List->Entries, NewCapacity * sizeof(*Grown)));
        if (Grown == nullptr)
        {
            CoTaskMemFree(Copy);
            return E_OUTOFMEMORY;
        }
        List->Entries = Grown;
        List->Capacity = NewCapacity;
    }

    memmove(&List->Entries[Position + 1], &List->Entries[Position],
            (List->Count - Position) * sizeof(*List->Entries));
    List->Entries[Position].Selector = Copy;
    List->Entries[Position].Clsid = Clsid;
    List->Count++;
    return S_OK;
}

static
VOID
MpPluginListRemove(
    _Inout_ MP_PLUGIN_LIST* List,
    _In_ DWORD Position)
{
    CoTaskMemFree(List->Entries[Position].Selector);
    memmove(&List->Entries[Position], &List->Entries[Position + 1],
            (List->Count - Position - 1) * sizeof(*List->Entries));
    List->Count--;
}

static
LONG
MpPluginFindSelector(
    _In_ const MP_PLUGIN_LIST* List,
    _In_z_ PCWSTR Selector)
{
    DWORD Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (_wcsicmp(List->Entries[Index].Selector, Selector) == 0)
            return static_cast<LONG>(Index);
    }
    return -1;
}

static
LONG
MpPluginFindClsid(
    _In_ const MP_PLUGIN_LIST* List,
    _In_ REFCLSID Clsid)
{
    DWORD Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (IsEqualGUID(List->Entries[Index].Clsid, Clsid))
            return static_cast<LONG>(Index);
    }
    return -1;
}

/* Each value of a key goes in front of the ones read before it, as Windows lists them */
static
VOID
MpPluginLoadValues(
    _Inout_ MP_PLUGIN_LIST* List,
    _In_ HKEY Root,
    _In_z_ PCWSTR Path,
    _In_ BOOLEAN NamesAreClsids)
{
    WCHAR Name[MAX_PATH];
    WCHAR Data[64];
    DWORD NameLength;
    DWORD DataSize;
    DWORD Type;
    DWORD Index;
    CLSID Clsid;
    LONG Existing;
    LONG Status;
    HKEY Key;

    if (RegOpenKeyExW(Root, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return;

    for (Index = 0;; Index++)
    {
        NameLength = _countof(Name);
        DataSize = sizeof(Data) - sizeof(WCHAR);
        ZeroMemory(Data, sizeof(Data));
        Status = RegEnumValueW(Key, Index, Name, &NameLength, nullptr, &Type, reinterpret_cast<BYTE*>(Data),
                               &DataSize);
        if (Status == ERROR_NO_MORE_ITEMS)
            break;
        if (Status != ERROR_SUCCESS)
            continue;

        if (NamesAreClsids)
        {
            if (SUCCEEDED(CLSIDFromString(Name, &Clsid)) && MpPluginFindClsid(List, Clsid) < 0)
                MpPluginListInsert(List, 0, nullptr, Clsid);
            continue;
        }
        if (Type != REG_SZ || FAILED(CLSIDFromString(Data, &Clsid)))
            continue;

        /* A user choice for a selector the machine list has takes its place */
        Existing = MpPluginFindSelector(List, Name);
        if (Existing >= 0)
            List->Entries[Existing].Clsid = Clsid;
        else
            MpPluginListInsert(List, 0, Name, Clsid);
    }
    RegCloseKey(Key);
}

class MpPluginControl final : public IMFPluginControl2
{
public:
    MpPluginControl() : PolicySet(FALSE)
    {
        InitializeCriticalSection(&Section);
        ZeroMemory(Preferred, sizeof(Preferred));
        ZeroMemory(Disabled, sizeof(Disabled));

        MpPluginLoadValues(&Preferred[MF_Plugin_Type_MFT], HKEY_CLASSES_ROOT, MP_TRANSFORMS_ROOT L"\\Preferred", FALSE);
        MpPluginLoadValues(&Preferred[MF_Plugin_Type_MFT], HKEY_CURRENT_USER,
                           MP_USER_ROOT L"\\Transforms\\UserPreferred", FALSE);
        MpPluginLoadValues(&Preferred[MF_Plugin_Type_MFT_MatchOutputType], HKEY_CLASSES_ROOT,
                           MP_TRANSFORMS_ROOT L"\\PreferredByOutputType", FALSE);
        MpPluginLoadValues(&Preferred[MF_Plugin_Type_MediaSource], HKEY_CLASSES_ROOT,
                           MP_SOURCES_ROOT L"\\Preferred", FALSE);
        MpPluginLoadValues(&Preferred[MF_Plugin_Type_MediaSource], HKEY_CURRENT_USER,
                           MP_USER_ROOT L"\\MediaSources\\UserPreferred", FALSE);
        MpPluginLoadValues(&Disabled[MF_Plugin_Type_MFT], HKEY_CLASSES_ROOT, MP_TRANSFORMS_ROOT L"\\DoNotUse", TRUE);
        MpPluginLoadValues(&Disabled[MF_Plugin_Type_MediaSource], HKEY_CLASSES_ROOT,
                           MP_SOURCES_ROOT L"\\DoNotUse", TRUE);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFPluginControl) ||
            IsEqualIID(riid, IID_IMFPluginControl2))
        {
            *ppvObject = static_cast<IMFPluginControl2*>(this);
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    /* One object lives as long as the module */
    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return 2;
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return 1;
    }

    STDMETHODIMP
    GetPreferredClsid(
        _In_ DWORD pluginType,
        _In_ LPCWSTR selector,
        _Out_ CLSID* clsid) override
    {
        MpLock Lock(&Section);
        LONG Found;

        if (pluginType >= MP_PLUGIN_TYPES || selector == nullptr || clsid == nullptr)
            return E_INVALIDARG;

        Found = MpPluginFindSelector(&Preferred[pluginType], selector);
        if (Found < 0)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        *clsid = Preferred[pluginType].Entries[Found].Clsid;
        return S_OK;
    }

    STDMETHODIMP
    GetPreferredClsidByIndex(
        _In_ DWORD pluginType,
        _In_ DWORD index,
        _Out_ LPWSTR* selector,
        _Out_ CLSID* clsid) override
    {
        MpLock Lock(&Section);
        const MP_PLUGIN_ENTRY* Entry;
        SIZE_T Size;

        if (pluginType >= MP_PLUGIN_TYPES || selector == nullptr || clsid == nullptr)
            return E_INVALIDARG;
        if (index >= Preferred[pluginType].Count)
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);

        Entry = &Preferred[pluginType].Entries[index];
        Size = (wcslen(Entry->Selector) + 1) * sizeof(*Entry->Selector);
        *selector = static_cast<LPWSTR>(CoTaskMemAlloc(Size));
        if (*selector == nullptr)
            return E_OUTOFMEMORY;
        memcpy(*selector, Entry->Selector, Size);
        *clsid = Entry->Clsid;
        return S_OK;
    }

    /* A NULL CLSID drops the selector from the list */
    STDMETHODIMP
    SetPreferredClsid(
        _In_ DWORD pluginType,
        _In_ LPCWSTR selector,
        _In_opt_ const CLSID* clsid) override
    {
        MpLock Lock(&Section);
        LONG Found;

        if (pluginType >= MP_PLUGIN_TYPES || selector == nullptr)
            return E_INVALIDARG;

        Found = MpPluginFindSelector(&Preferred[pluginType], selector);
        if (clsid == nullptr)
        {
            if (Found >= 0)
                MpPluginListRemove(&Preferred[pluginType], static_cast<DWORD>(Found));
            return S_OK;
        }

        if (Found >= 0)
        {
            Preferred[pluginType].Entries[Found].Clsid = *clsid;
            return S_OK;
        }
        return MpPluginListInsert(&Preferred[pluginType], 0, selector, *clsid);
    }

    STDMETHODIMP
    IsDisabled(
        _In_ DWORD pluginType,
        _In_ REFCLSID clsid) override
    {
        MpLock Lock(&Section);

        if (pluginType >= MP_PLUGIN_TYPES)
            return E_INVALIDARG;
        return MpPluginFindClsid(&Disabled[pluginType], clsid) >= 0 ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    STDMETHODIMP
    GetDisabledByIndex(
        _In_ DWORD pluginType,
        _In_ DWORD index,
        _Out_ CLSID* clsid) override
    {
        MpLock Lock(&Section);

        if (pluginType >= MP_PLUGIN_TYPES || clsid == nullptr)
            return E_INVALIDARG;
        if (index >= Disabled[pluginType].Count)
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        *clsid = Disabled[pluginType].Entries[index].Clsid;
        return S_OK;
    }

    STDMETHODIMP
    SetDisabled(
        _In_ DWORD pluginType,
        _In_ REFCLSID clsid,
        _In_ BOOL disabled) override
    {
        MpLock Lock(&Section);
        LONG Found;

        if (pluginType >= MP_PLUGIN_TYPES)
            return E_INVALIDARG;

        Found = MpPluginFindClsid(&Disabled[pluginType], clsid);
        if (!disabled)
        {
            if (Found >= 0)
                MpPluginListRemove(&Disabled[pluginType], static_cast<DWORD>(Found));
            return S_OK;
        }
        if (Found >= 0)
            return S_OK;
        return MpPluginListInsert(&Disabled[pluginType], 0, nullptr, clsid);
    }

    /* The policy can be chosen once per process */
    STDMETHODIMP
    SetPolicy(
        _In_ MF_PLUGIN_CONTROL_POLICY policy) override
    {
        MpLock Lock(&Section);

        UNREFERENCED_PARAMETER(policy);

        if (PolicySet)
            return MF_E_INVALIDREQUEST;
        PolicySet = TRUE;
        return S_OK;
    }

private:
    CRITICAL_SECTION Section;
    MP_PLUGIN_LIST Preferred[MP_PLUGIN_TYPES];
    MP_PLUGIN_LIST Disabled[MP_PLUGIN_TYPES];
    BOOLEAN PolicySet;
};

static INIT_ONCE MpPluginControlOnce = INIT_ONCE_STATIC_INIT;
static MpPluginControl* MpPluginControlObject;

static
BOOL
CALLBACK
MpCreatePluginControl(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID* Context)
{
    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    MpPluginControlObject = new (std::nothrow) MpPluginControl;
    return MpPluginControlObject != nullptr;
}

STDAPI
MFGetPluginControl(
    _Out_ IMFPluginControl** ppPluginControl)
{
    if (ppPluginControl == nullptr)
        return E_INVALIDARG;

    *ppPluginControl = nullptr;
    if (!InitOnceExecuteOnce(&MpPluginControlOnce, MpCreatePluginControl, nullptr, nullptr))
        return E_OUTOFMEMORY;

    *ppPluginControl = MpPluginControlObject;
    return S_OK;
}
