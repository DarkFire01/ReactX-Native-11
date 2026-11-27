/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     In memory property stores
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* Keys in the order they were first set, saved as a count and then key and value pairs */
class MpPropertyStore final : public IPropertyStore, public IPersistStream
{
public:
    MpPropertyStore() : RefCount(1), Items(nullptr), Count(0), Capacity(0)
    {
        InitializeCriticalSection(&Section);
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetCount(
        _Out_ DWORD* cProps) override;

    STDMETHODIMP
    GetAt(
        _In_ DWORD iProp,
        _Out_ PROPERTYKEY* pkey) override;

    STDMETHODIMP
    GetValue(
        _In_ REFPROPERTYKEY key,
        _Out_ PROPVARIANT* pv) override;

    STDMETHODIMP
    SetValue(
        _In_ REFPROPERTYKEY key,
        _In_ REFPROPVARIANT propvar) override;

    STDMETHODIMP
    Commit(VOID) override;

    STDMETHODIMP
    GetClassID(
        _Out_ CLSID* pClassID) override;

    STDMETHODIMP
    IsDirty(VOID) override;

    STDMETHODIMP
    Load(
        _In_ IStream* pStm) override;

    STDMETHODIMP
    Save(
        _In_ IStream* pStm,
        _In_ BOOL fClearDirty) override;

    STDMETHODIMP
    GetSizeMax(
        _Out_ ULARGE_INTEGER* pcbSize) override;

private:
    struct Item
    {
        PROPERTYKEY Key;
        PROPVARIANT Value;
    };

    ~MpPropertyStore();

    Item*
    Find(
        _In_ REFPROPERTYKEY Key);

    LONG RefCount;
    CRITICAL_SECTION Section;
    Item* Items;
    DWORD Count;
    DWORD Capacity;
};

ULONG
STDMETHODCALLTYPE
MpPropertyStore::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
MpPropertyStore::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;
    return Remaining;
}

MpPropertyStore::~MpPropertyStore()
{
    DWORD Index;

    for (Index = 0; Index < Count; Index++)
        PropVariantClear(&Items[Index].Value);
    CoTaskMemFree(Items);
    DeleteCriticalSection(&Section);
}

HRESULT
STDMETHODCALLTYPE
MpPropertyStore::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPropertyStore))
        *ppvObject = static_cast<IPropertyStore*>(this);
    else if (IsEqualIID(riid, IID_IPersistStream))
        *ppvObject = static_cast<IPersistStream*>(this);
    else
        *ppvObject = nullptr;

    if (*ppvObject == nullptr)
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

MpPropertyStore::Item*
MpPropertyStore::Find(
    _In_ REFPROPERTYKEY Key)
{
    DWORD Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (IsEqualPropertyKey(Items[Index].Key, Key))
            return &Items[Index];
    }
    return nullptr;
}

STDMETHODIMP
MpPropertyStore::GetCount(
    _Out_ DWORD* cProps)
{
    MpLock Lock(&Section);

    if (cProps == nullptr)
        return E_POINTER;
    *cProps = Count;
    return S_OK;
}

STDMETHODIMP
MpPropertyStore::GetAt(
    _In_ DWORD iProp,
    _Out_ PROPERTYKEY* pkey)
{
    MpLock Lock(&Section);

    if (pkey == nullptr)
        return E_POINTER;
    if (iProp >= Count)
        return E_INVALIDARG;
    *pkey = Items[iProp].Key;
    return S_OK;
}

/* A key that was never set reads as empty with S_FALSE */
STDMETHODIMP
MpPropertyStore::GetValue(
    _In_ REFPROPERTYKEY key,
    _Out_ PROPVARIANT* pv)
{
    MpLock Lock(&Section);
    Item* Found;

    if (pv == nullptr)
        return E_POINTER;

    PropVariantInit(pv);
    Found = Find(key);
    if (Found == nullptr)
        return S_FALSE;
    return PropVariantCopy(pv, &Found->Value);
}

STDMETHODIMP
MpPropertyStore::SetValue(
    _In_ REFPROPERTYKEY key,
    _In_ REFPROPVARIANT propvar)
{
    MpLock Lock(&Section);
    PROPVARIANT Copy;
    Item* Found;
    Item* Grown;
    HRESULT hr;

    hr = PropVariantCopy(&Copy, &propvar);
    if (FAILED(hr))
        return hr;

    Found = Find(key);
    if (Found != nullptr)
    {
        PropVariantClear(&Found->Value);
        Found->Value = Copy;
        return S_OK;
    }

    if (Count == Capacity)
    {
        DWORD NewCapacity = Capacity == 0 ? 8 : Capacity * 2;

        Grown = static_cast<Item*>(CoTaskMemRealloc(Items, NewCapacity * sizeof(*Items)));
        if (Grown == nullptr)
        {
            PropVariantClear(&Copy);
            return E_OUTOFMEMORY;
        }
        Items = Grown;
        Capacity = NewCapacity;
    }

    Items[Count].Key = key;
    Items[Count].Value = Copy;
    Count++;
    return S_OK;
}

STDMETHODIMP
MpPropertyStore::Commit(VOID)
{
    return E_NOTIMPL;
}

/* Windows names the store by the IID of IPropertyStore */
STDMETHODIMP
MpPropertyStore::GetClassID(
    _Out_ CLSID* pClassID)
{
    if (pClassID == nullptr)
        return E_POINTER;
    *pClassID = IID_IPropertyStore;
    return S_OK;
}

STDMETHODIMP
MpPropertyStore::IsDirty(VOID)
{
    return S_FALSE;
}

STDMETHODIMP
MpPropertyStore::Load(
    _In_ IStream* pStm)
{
    PROPERTYKEY Key;
    PROPVARIANT Value;
    DWORD Stored = 0;
    DWORD Index;
    ULONG Read;
    HRESULT hr;

    if (pStm == nullptr)
        return E_POINTER;

    hr = pStm->Read(&Stored, sizeof(Stored), &Read);
    for (Index = 0; Index < Stored && SUCCEEDED(hr); Index++)
    {
        PropVariantInit(&Value);
        hr = pStm->Read(&Key, sizeof(Key), &Read);
        if (SUCCEEDED(hr))
            hr = MpReadPropVariant(pStm, &Value);
        if (SUCCEEDED(hr))
            hr = SetValue(Key, Value);
        PropVariantClear(&Value);
    }
    return hr;
}

STDMETHODIMP
MpPropertyStore::Save(
    _In_ IStream* pStm,
    _In_ BOOL fClearDirty)
{
    MpLock Lock(&Section);
    DWORD Index;
    ULONG Written;
    HRESULT hr;

    UNREFERENCED_PARAMETER(fClearDirty);

    if (pStm == nullptr)
        return E_POINTER;

    hr = pStm->Write(&Count, sizeof(Count), &Written);
    for (Index = 0; Index < Count && SUCCEEDED(hr); Index++)
    {
        hr = pStm->Write(&Items[Index].Key, sizeof(Items[Index].Key), &Written);
        if (SUCCEEDED(hr))
            hr = MpWritePropVariant(pStm, &Items[Index].Value);
    }
    return hr;
}

STDMETHODIMP
MpPropertyStore::GetSizeMax(
    _Out_ ULARGE_INTEGER* pcbSize)
{
    if (pcbSize != nullptr)
        pcbSize->QuadPart = 0;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
CreatePropertyStore(
    _Outptr_ IPropertyStore** ppStore)
{
    if (ppStore == nullptr)
        return E_INVALIDARG;

    *ppStore = new (std::nothrow) MpPropertyStore;
    return *ppStore != nullptr ? S_OK : E_OUTOFMEMORY;
}
