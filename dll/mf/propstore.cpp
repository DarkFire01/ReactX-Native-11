/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Property store and PROPVARIANT helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <propvarutil.h>

/* An in memory store of values by name */
class MfNamedPropertyStore final : public INamedPropertyStore
{
public:
    MfNamedPropertyStore()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfNamedPropertyStore()
    {
        for (Entry& Item : Entries)
            PropVariantClear(&Item.Value);
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(INamedPropertyStore))
        {
            *Object = static_cast<INamedPropertyStore*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    GetNamedValue(
        _In_ LPCWSTR Name,
        _Out_ PROPVARIANT* Value) override
    {
        RxMfLock Guard(&Lock);
        Entry* Item;

        if (Name == nullptr || Value == nullptr)
            return E_POINTER;
        PropVariantInit(Value);
        Item = Find(Name);
        if (Item == nullptr)
            return S_OK;
        return PropVariantCopy(Value, &Item->Value);
    }

    STDMETHODIMP
    SetNamedValue(
        _In_ LPCWSTR Name,
        _In_ REFPROPVARIANT Value) override
    {
        RxMfLock Guard(&Lock);
        PROPVARIANT Copy;
        Entry* Item;
        HRESULT hr;

        if (Name == nullptr)
            return E_POINTER;
        hr = PropVariantCopy(&Copy, &Value);
        if (FAILED(hr))
            return hr;

        Item = Find(Name);
        if (Item == nullptr)
        {
            Entries.push_back(Entry());
            Item = &Entries.back();
            Item->Name = Name;
        }
        else
        {
            PropVariantClear(&Item->Value);
        }
        Item->Value = Copy;
        return S_OK;
    }

    STDMETHODIMP
    GetNameCount(
        _Out_ DWORD* Count) override
    {
        RxMfLock Guard(&Lock);

        if (Count == nullptr)
            return E_POINTER;
        *Count = (DWORD)Entries.size();
        return S_OK;
    }

    STDMETHODIMP
    GetNameAt(
        _In_ DWORD Index,
        _Out_ BSTR* Name) override
    {
        RxMfLock Guard(&Lock);

        if (Name == nullptr)
            return E_POINTER;
        *Name = nullptr;
        if (Index >= Entries.size())
            return E_INVALIDARG;
        *Name = SysAllocString(Entries[Index].Name.c_str());
        return *Name != nullptr ? S_OK : E_OUTOFMEMORY;
    }

private:
    struct Entry
    {
        std::wstring Name;
        PROPVARIANT Value = {};
    };

    Entry*
    Find(
        _In_z_ PCWSTR Name)
    {
        for (Entry& Item : Entries)
        {
            if (_wcsicmp(Item.Name.c_str(), Name) == 0)
                return &Item;
        }
        return nullptr;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    std::vector<Entry> Entries;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
CreateNamedPropertyStore(
    _Outptr_ INamedPropertyStore** Store)
{
    if (Store == nullptr)
        return E_POINTER;
    *Store = new (std::nothrow) MfNamedPropertyStore;
    return *Store != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* Copies the values in one format id, or all of them for GUID_NULL, from Source to Target */
EXTERN_C
HRESULT
STDAPICALLTYPE
CopyPropertyStore(
    _In_ REFGUID FormatId,
    _In_ IPropertyStore* Target,
    _In_ IPropertyStore* Source)
{
    PROPERTYKEY Key;
    PROPVARIANT Value;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    if (Target == nullptr || Source == nullptr)
        return E_INVALIDARG;

    hr = Source->GetCount(&Count);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count; Index++)
    {
        hr = Source->GetAt(Index, &Key);
        if (FAILED(hr))
            return hr;
        if (FormatId != GUID_NULL && Key.fmtid != FormatId)
            continue;

        PropVariantInit(&Value);
        hr = Source->GetValue(Key, &Value);
        if (FAILED(hr))
            return hr;
        hr = Target->SetValue(Key, Value);
        PropVariantClear(&Value);

        /* Keys the target holds read only are skipped */
        if (hr == MF_E_PROPERTY_READ_ONLY)
            hr = S_OK;
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

/* Merging is not supported on Windows either; only the arguments are checked */
EXTERN_C
HRESULT
STDAPICALLTYPE
MergePropertyStore(
    _In_ IPropertyStore* Target,
    _In_ IPropertyStore* Source)
{
    if (Target == nullptr || Source == nullptr)
        return E_INVALIDARG;
    return E_NOTIMPL;
}

/* Changes Value to Type in place */
EXTERN_C
HRESULT
STDAPICALLTYPE
ConvertPropVariant(
    _Inout_ PROPVARIANT* Value,
    _In_ VARTYPE Type)
{
    PROPVARIANT Converted;
    HRESULT hr;

    if (Value == nullptr)
        return E_POINTER;
    if (Value->vt == Type)
        return S_OK;

    PropVariantInit(&Converted);
    hr = PropVariantChangeType(&Converted, *Value, 0, Type);
    if (FAILED(hr))
        return hr;
    PropVariantClear(Value);
    *Value = Converted;
    return S_OK;
}

/* Element Index of a vector value, or the value itself when it is not a vector */
EXTERN_C
HRESULT
STDAPICALLTYPE
ExtractPropVariant(
    _In_ const PROPVARIANT* Source,
    _In_ ULONG Index,
    _Out_ PROPVARIANT* Target)
{
    if (Source == nullptr || Target == nullptr)
        return E_POINTER;
    PropVariantInit(Target);

    if (!(Source->vt & VT_VECTOR))
        return Index == 0 ? PropVariantCopy(Target, Source) : E_INVALIDARG;
    if (Index >= PropVariantGetElementCount(*Source))
        return E_INVALIDARG;
    return PropVariantGetElem(*Source, Index, Target);
}

/* Appends the elements of Source to Target; a scalar or empty Target becomes a vector */
EXTERN_C
HRESULT
STDAPICALLTYPE
AppendPropVariant(
    _Inout_ PROPVARIANT* Target,
    _In_ const PROPVARIANT* Source)
{
    std::vector<PROPVARIANT> Elements;
    PROPVARIANT Element;
    PROPVARIANT Result;
    PROPVARIANT Copy;
    VARTYPE Base;
    ULONG Count;
    ULONG Index;
    HRESULT hr = S_OK;

    if (Target == nullptr || Source == nullptr)
        return E_POINTER;
    if (Source->vt == VT_EMPTY)
        return S_OK;

    /* Appending a value to itself works on a copy */
    hr = PropVariantCopy(&Copy, Source);
    if (FAILED(hr))
        return hr;
    if (Target->vt == VT_EMPTY)
    {
        *Target = Copy;
        return S_OK;
    }

    Base = Target->vt & ~VT_VECTOR;
    if ((Copy.vt & ~VT_VECTOR) != Base)
    {
        PropVariantClear(&Copy);
        return E_INVALIDARG;
    }

    for (const PROPVARIANT* Part : { static_cast<const PROPVARIANT*>(Target), static_cast<const PROPVARIANT*>(&Copy) })
    {
        Count = (Part->vt & VT_VECTOR) ? PropVariantGetElementCount(*Part) : 1;
        for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
        {
            PropVariantInit(&Element);
            hr = (Part->vt & VT_VECTOR) ? PropVariantGetElem(*Part, Index, &Element) : PropVariantCopy(&Element, Part);
            if (SUCCEEDED(hr))
                Elements.push_back(Element);
        }
    }

    PropVariantInit(&Result);
    if (SUCCEEDED(hr))
    {
        /* PROPVARIANT vectors share one layout: a count and an element array */
        Result.vt = Base | VT_VECTOR;
        switch (Base)
        {
        case VT_LPWSTR:
            Result.calpwstr.pElems = static_cast<LPWSTR*>(CoTaskMemAlloc(sizeof(LPWSTR) * Elements.size()));
            if (Result.calpwstr.pElems == nullptr)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            for (Index = 0; Index < Elements.size(); Index++)
            {
                Result.calpwstr.pElems[Index] = Elements[Index].pwszVal;
                Elements[Index].vt = VT_EMPTY;
            }
            Result.calpwstr.cElems = (ULONG)Elements.size();
            break;
        case VT_UI4:
        case VT_I4:
        case VT_R4:
            Result.caul.pElems = static_cast<ULONG*>(CoTaskMemAlloc(sizeof(ULONG) * Elements.size()));
            if (Result.caul.pElems == nullptr)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            for (Index = 0; Index < Elements.size(); Index++)
                Result.caul.pElems[Index] = Elements[Index].ulVal;
            Result.caul.cElems = (ULONG)Elements.size();
            break;
        case VT_UI8:
        case VT_I8:
        case VT_R8:
        case VT_FILETIME:
            Result.cauh.pElems = static_cast<ULARGE_INTEGER*>(CoTaskMemAlloc(sizeof(ULARGE_INTEGER) * Elements.size()));
            if (Result.cauh.pElems == nullptr)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            for (Index = 0; Index < Elements.size(); Index++)
                Result.cauh.pElems[Index] = Elements[Index].uhVal;
            Result.cauh.cElems = (ULONG)Elements.size();
            break;
        case VT_UI2:
        case VT_I2:
        case VT_BOOL:
            Result.caui.pElems = static_cast<USHORT*>(CoTaskMemAlloc(sizeof(USHORT) * Elements.size()));
            if (Result.caui.pElems == nullptr)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            for (Index = 0; Index < Elements.size(); Index++)
                Result.caui.pElems[Index] = Elements[Index].uiVal;
            Result.caui.cElems = (ULONG)Elements.size();
            break;
        default:
            hr = E_INVALIDARG;
            break;
        }
    }

    for (PROPVARIANT& Item : Elements)
        PropVariantClear(&Item);
    PropVariantClear(&Copy);
    if (FAILED(hr))
    {
        Result.vt = VT_EMPTY;
        return hr;
    }
    PropVariantClear(Target);
    *Target = Result;
    return S_OK;
}
