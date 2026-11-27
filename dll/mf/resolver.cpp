/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Scheme and MIME type lists from the handler registry
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <algorithm>
#include <vector>

static const WCHAR MfHandlerRoot[] = L"Software\\Microsoft\\Windows Media Foundation\\";

/* Calls Visit for each subkey name under a handler category, HKCU before HKLM, without repeats */
template <typename Visitor>
static
VOID
MfForEachHandlerKey(
    _In_z_ PCWSTR Category,
    _In_ Visitor Visit)
{
    static const HKEY Roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    std::wstring Path = std::wstring(MfHandlerRoot) + Category;
    std::vector<std::wstring> Seen;
    WCHAR Name[256];
    DWORD NameLength;
    DWORD Index;
    HKEY Key;
    HKEY SubKey;

    for (HKEY Root : Roots)
    {
        if (RegOpenKeyExW(Root, Path.c_str(), 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;

        for (Index = 0;; Index++)
        {
            NameLength = _countof(Name);
            if (RegEnumKeyExW(Key, Index, Name, &NameLength, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            if (std::find_if(Seen.begin(), Seen.end(), [&](const std::wstring& Other)
                {
                    return _wcsicmp(Other.c_str(), Name) == 0;
                }) != Seen.end())
            {
                continue;
            }
            Seen.push_back(Name);
            if (RegOpenKeyExW(Key, Name, 0, KEY_READ, &SubKey) != ERROR_SUCCESS)
                continue;
            Visit(Name, SubKey);
            RegCloseKey(SubKey);
        }
        RegCloseKey(Key);
    }
}

/* Builds a VT_VECTOR | VT_LPWSTR of the subkey names under a category, MIME types only when asked */
static
HRESULT
MfListHandlerKeys(
    _In_z_ PCWSTR Category,
    _In_ BOOLEAN MimeTypesOnly,
    _Out_ PROPVARIANT* Value)
{
    std::vector<std::wstring> Names;
    SIZE_T Index;
    SIZE_T Size;

    if (Value == nullptr)
        return E_POINTER;
    PropVariantInit(Value);

    MfForEachHandlerKey(Category, [&](_In_z_ PCWSTR Name, _In_ HKEY)
    {
        if (!MimeTypesOnly || wcschr(Name, L'/') != nullptr)
            Names.push_back(Name);
    });

    Value->calpwstr.pElems = static_cast<LPWSTR*>(CoTaskMemAlloc(sizeof(*Value->calpwstr.pElems) * (Names.size() + 1)));
    if (Value->calpwstr.pElems == nullptr)
        return E_OUTOFMEMORY;
    Value->vt = VT_VECTOR | VT_LPWSTR;
    for (Index = 0; Index < Names.size(); Index++)
    {
        Size = (Names[Index].size() + 1) * sizeof(WCHAR);
        Value->calpwstr.pElems[Index] = static_cast<LPWSTR>(CoTaskMemAlloc(Size));
        if (Value->calpwstr.pElems[Index] == nullptr)
        {
            PropVariantClear(Value);
            return E_OUTOFMEMORY;
        }
        memcpy(Value->calpwstr.pElems[Index], Names[Index].c_str(), Size);
        Value->calpwstr.cElems = (ULONG)(Index + 1);
    }
    return S_OK;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetSupportedSchemes(
    _Out_ PROPVARIANT* Schemes)
{
    return MfListHandlerKeys(L"SchemeHandlers", FALSE, Schemes);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetSupportedMimeTypes(
    _Out_ PROPVARIANT* MimeTypes)
{
    return MfListHandlerKeys(L"ByteStreamHandlers", TRUE, MimeTypes);
}
