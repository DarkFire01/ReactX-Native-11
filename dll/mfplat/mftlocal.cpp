/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Transforms registered for this process only
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* Private interface mf.dll walks the local registrations with */
static const IID MpLocalIteratorIid =
    { 0x776d0037, 0x0867, 0x4147, { 0xac, 0xcc, 0x38, 0x61, 0x29, 0xbd, 0xdf, 0xfc } };

/* One registration. A transform is named either by a class factory or by a CLSID */
typedef struct _MP_LOCAL_MFT
{
    struct _MP_LOCAL_MFT* Next;
    IClassFactory* Factory;
    CLSID Clsid;
    GUID Category;
    UINT32 Flags;
    PWSTR Name;
    UINT32 InputCount;
    MFT_REGISTER_TYPE_INFO* Inputs;
    UINT32 OutputCount;
    MFT_REGISTER_TYPE_INFO* Outputs;
} MP_LOCAL_MFT;

/* Newest registration first */
static MP_LOCAL_MFT* MpLocalMfts;
static SRWLOCK MpLocalLock = SRWLOCK_INIT;

static
VOID
MpFreeLocalMft(
    _In_ MP_LOCAL_MFT* Entry)
{
    if (Entry->Factory != nullptr)
        Entry->Factory->Release();
    CoTaskMemFree(Entry->Name);
    CoTaskMemFree(Entry->Inputs);
    CoTaskMemFree(Entry->Outputs);
    CoTaskMemFree(Entry);
}

/* Empties the list; the caller holds the lock */
static
VOID
MpFreeLocalList(VOID)
{
    MP_LOCAL_MFT* Entry;

    while (MpLocalMfts != nullptr)
    {
        Entry = MpLocalMfts;
        MpLocalMfts = Entry->Next;
        MpFreeLocalMft(Entry);
    }
}

static
HRESULT
MpCopyTypes(
    _In_ UINT32 Count,
    _In_reads_opt_(Count) const MFT_REGISTER_TYPE_INFO* Types,
    _Out_ UINT32* CopiedCount,
    _Outptr_result_maybenull_ MFT_REGISTER_TYPE_INFO** Copied)
{
    *Copied = nullptr;
    *CopiedCount = 0;
    if (Count == 0 || Types == nullptr)
        return S_OK;

    *Copied = static_cast<MFT_REGISTER_TYPE_INFO*>(CoTaskMemAlloc(Count * sizeof(*Types)));
    if (*Copied == nullptr)
        return E_OUTOFMEMORY;
    memcpy(*Copied, Types, Count * sizeof(*Types));
    *CopiedCount = Count;
    return S_OK;
}

static
HRESULT
MpCopyName(
    _In_z_ PCWSTR Name,
    _Outptr_ PWSTR* Copied)
{
    SIZE_T Size = (wcslen(Name) + 1) * sizeof(*Name);

    *Copied = static_cast<PWSTR>(CoTaskMemAlloc(Size));
    if (*Copied == nullptr)
        return E_OUTOFMEMORY;
    memcpy(*Copied, Name, Size);
    return S_OK;
}

static
HRESULT
MpCreateLocalMft(
    _In_opt_ IClassFactory* Factory,
    _In_ REFCLSID Clsid,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_z_ PCWSTR Name,
    _In_ UINT32 InputCount,
    _In_reads_opt_(InputCount) const MFT_REGISTER_TYPE_INFO* Inputs,
    _In_ UINT32 OutputCount,
    _In_reads_opt_(OutputCount) const MFT_REGISTER_TYPE_INFO* Outputs,
    _Outptr_ MP_LOCAL_MFT** Result)
{
    MP_LOCAL_MFT* Entry;
    HRESULT hr;

    Entry = static_cast<MP_LOCAL_MFT*>(CoTaskMemAlloc(sizeof(*Entry)));
    if (Entry == nullptr)
        return E_OUTOFMEMORY;
    ZeroMemory(Entry, sizeof(*Entry));

    Entry->Clsid = Clsid;
    Entry->Category = Category;
    Entry->Flags = Flags;
    hr = MpCopyName(Name, &Entry->Name);
    if (SUCCEEDED(hr))
        hr = MpCopyTypes(InputCount, Inputs, &Entry->InputCount, &Entry->Inputs);
    if (SUCCEEDED(hr))
        hr = MpCopyTypes(OutputCount, Outputs, &Entry->OutputCount, &Entry->Outputs);
    if (FAILED(hr))
    {
        MpFreeLocalMft(Entry);
        return hr;
    }

    if (Factory != nullptr)
    {
        Entry->Factory = Factory;
        Factory->AddRef();
    }
    *Result = Entry;
    return S_OK;
}

/* Takes the entry out of the list and frees it; the caller holds the lock */
static
BOOLEAN
MpRemoveLocalMft(
    _In_opt_ IClassFactory* Factory,
    _In_opt_ const CLSID* Clsid)
{
    MP_LOCAL_MFT** Link;
    MP_LOCAL_MFT* Entry;

    for (Link = &MpLocalMfts; *Link != nullptr; Link = &(*Link)->Next)
    {
        Entry = *Link;
        if (Clsid != nullptr ? IsEqualGUID(Entry->Clsid, *Clsid) : Entry->Factory == Factory)
        {
            *Link = Entry->Next;
            MpFreeLocalMft(Entry);
            return TRUE;
        }
    }
    return FALSE;
}

/* A local registration without types takes any type */
static
BOOLEAN
MpLocalTypesMatch(
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Wanted,
    _In_reads_(Count) const MFT_REGISTER_TYPE_INFO* Types,
    _In_ UINT32 Count)
{
    UINT32 Index;

    if (Wanted == nullptr || Count == 0)
        return TRUE;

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

HRESULT
MpMftEnumLocal(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List)
{
    IMFActivate* Activate;
    MP_LOCAL_MFT* Entry;
    HRESULT hr = S_OK;

    AcquireSRWLockShared(&MpLocalLock);
    for (Entry = MpLocalMfts; Entry != nullptr && SUCCEEDED(hr); Entry = Entry->Next)
    {
        if ((Entry->Flags & Flags & (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT)) == 0 ||
            (~Flags & Entry->Flags & MFT_ENUM_FLAG_FIELDOFUSE) != 0)
        {
            continue;
        }
        if (!IsEqualGUID(Category, GUID_NULL) && !IsEqualGUID(Category, Entry->Category))
            continue;
        if (!MpLocalTypesMatch(Input, Entry->Inputs, Entry->InputCount) ||
            !MpLocalTypesMatch(Output, Entry->Outputs, Entry->OutputCount))
        {
            continue;
        }

        if (Entry->Factory != nullptr)
            hr = MpCreateFactoryActivate(Entry->Factory, &Activate);
        else
            hr = MpCreateTransformActivate(&Activate);
        if (FAILED(hr))
            break;

        /* Only a CLSID registration names its class, a factory one is known by MFT_PROCESS_LOCAL_Attribute */
        hr = Entry->Factory == nullptr ? Activate->SetGUID(MFT_TRANSFORM_CLSID_Attribute, Entry->Clsid) : S_OK;
        if (SUCCEEDED(hr))
            hr = Activate->SetGUID(MF_TRANSFORM_CATEGORY_Attribute, Entry->Category);
        if (SUCCEEDED(hr))
            hr = Activate->SetUINT32(MF_TRANSFORM_FLAGS_Attribute, Entry->Flags);
        if (SUCCEEDED(hr))
            hr = Activate->SetUINT32(MFT_PROCESS_LOCAL_Attribute, 1);
        if (SUCCEEDED(hr))
            hr = MpActivateListAdd(List, Activate);
        Activate->Release();
    }
    ReleaseSRWLockShared(&MpLocalLock);
    return hr;
}

STDAPI
MFTRegisterLocal(
    _In_ IClassFactory* pClassFactory,
    _In_ REFGUID guidCategory,
    _In_ LPCWSTR pszName,
    _In_ UINT32 Flags,
    _In_ UINT32 cInputTypes,
    _In_reads_opt_(cInputTypes) const MFT_REGISTER_TYPE_INFO* pInputTypes,
    _In_ UINT32 cOutputTypes,
    _In_reads_opt_(cOutputTypes) const MFT_REGISTER_TYPE_INFO* pOutputTypes)
{
    MP_LOCAL_MFT* Entry;
    HRESULT hr;

    if (pszName == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&MpLocalLock);

    /* A factory replaces its earlier registration, and a NULL one drops every registration */
    if (pClassFactory == nullptr)
        MpFreeLocalList();
    else
        MpRemoveLocalMft(pClassFactory, nullptr);

    hr = MpCreateLocalMft(pClassFactory, GUID_NULL, guidCategory, Flags != 0 ? Flags : MFT_ENUM_FLAG_SYNCMFT,
                          pszName, cInputTypes, pInputTypes, cOutputTypes, pOutputTypes, &Entry);
    if (SUCCEEDED(hr))
    {
        Entry->Next = MpLocalMfts;
        MpLocalMfts = Entry;
    }
    ReleaseSRWLockExclusive(&MpLocalLock);
    return hr;
}

STDAPI
MFTRegisterLocalByCLSID(
    _In_ REFCLSID clisdMFT,
    _In_ REFGUID guidCategory,
    _In_ LPCWSTR pszName,
    _In_ UINT32 Flags,
    _In_ UINT32 cInputTypes,
    _In_reads_opt_(cInputTypes) const MFT_REGISTER_TYPE_INFO* pInputTypes,
    _In_ UINT32 cOutputTypes,
    _In_reads_opt_(cOutputTypes) const MFT_REGISTER_TYPE_INFO* pOutputTypes)
{
    MP_LOCAL_MFT* Entry;
    HRESULT hr;

    if (pszName == nullptr)
        return E_POINTER;
    if (IsEqualGUID(clisdMFT, GUID_NULL))
        return E_INVALIDARG;

    AcquireSRWLockExclusive(&MpLocalLock);
    MpRemoveLocalMft(nullptr, &clisdMFT);
    hr = MpCreateLocalMft(nullptr, clisdMFT, guidCategory, Flags != 0 ? Flags : MFT_ENUM_FLAG_SYNCMFT, pszName,
                          cInputTypes, pInputTypes, cOutputTypes, pOutputTypes, &Entry);
    if (SUCCEEDED(hr))
    {
        Entry->Next = MpLocalMfts;
        MpLocalMfts = Entry;
    }
    ReleaseSRWLockExclusive(&MpLocalLock);
    return hr;
}

STDAPI
MFTUnregisterLocal(
    _In_opt_ IClassFactory* pClassFactory)
{
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&MpLocalLock);
    if (pClassFactory == nullptr)
        MpFreeLocalList();
    else if (!MpRemoveLocalMft(pClassFactory, nullptr))
        hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    ReleaseSRWLockExclusive(&MpLocalLock);
    return hr;
}

STDAPI
MFTUnregisterLocalByCLSID(
    _In_ CLSID clsidMFT)
{
    HRESULT hr = S_OK;

    if (IsEqualGUID(clsidMFT, GUID_NULL))
        return E_INVALIDARG;

    AcquireSRWLockExclusive(&MpLocalLock);
    if (!MpRemoveLocalMft(nullptr, &clsidMFT))
        hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    ReleaseSRWLockExclusive(&MpLocalLock);
    return hr;
}

EXTERN_C
VOID
WINAPI
MFClearLocalMFTs(VOID)
{
    AcquireSRWLockExclusive(&MpLocalLock);
    MpFreeLocalList();
    ReleaseSRWLockExclusive(&MpLocalLock);
}

/* What MFEnumLocalMFTRegistrations hands out */
DECLARE_INTERFACE_IID_(IMpLocalMftIterator, IUnknown, "776d0037-0867-4147-accc-386129bddffc")
{
    STDMETHOD(MoveFirst)(THIS) PURE;
    STDMETHOD(MoveNext)(THIS) PURE;
    STDMETHOD(GetCurrentItem)(THIS_ _Out_ MFT_REGISTRATION_INFO* Info, _Outptr_result_maybenull_ IClassFactory** Factory)
        PURE;
};

/* Walks the registration list itself, as the Windows iterator does */
class MpLocalMftIterator final : public IMpLocalMftIterator
{
public:
    MpLocalMftIterator() : RefCount(1), Current(nullptr) {}

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, MpLocalIteratorIid))
        {
            *ppvObject = static_cast<IMpLocalMftIterator*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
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
    MoveFirst(VOID) override
    {
        AcquireSRWLockShared(&MpLocalLock);
        Current = MpLocalMfts;
        ReleaseSRWLockShared(&MpLocalLock);
        return Current != nullptr ? S_OK : MF_E_NOT_FOUND;
    }

    STDMETHODIMP
    MoveNext(VOID) override
    {
        AcquireSRWLockShared(&MpLocalLock);
        if (Current != nullptr)
            Current = Current->Next;
        ReleaseSRWLockShared(&MpLocalLock);
        return Current != nullptr ? S_OK : MF_E_NOT_FOUND;
    }

    STDMETHODIMP
    GetCurrentItem(
        _Out_ MFT_REGISTRATION_INFO* Info,
        _Outptr_result_maybenull_ IClassFactory** Factory) override;

private:
    LONG RefCount;
    MP_LOCAL_MFT* Current;
};

HRESULT
STDMETHODCALLTYPE
MpLocalMftIterator::GetCurrentItem(
    _Out_ MFT_REGISTRATION_INFO* Info,
    _Outptr_result_maybenull_ IClassFactory** Factory)
{
    PWSTR Name = nullptr;
    HRESULT hr;

    ZeroMemory(Info, sizeof(*Info));
    *Factory = nullptr;

    AcquireSRWLockShared(&MpLocalLock);
    if (Current == nullptr)
    {
        ReleaseSRWLockShared(&MpLocalLock);
        return MF_E_NOT_FOUND;
    }

    hr = Current->Name != nullptr ? MpCopyName(Current->Name, &Name) : S_OK;
    if (SUCCEEDED(hr))
        hr = MpCopyTypes(Current->InputCount, Current->Inputs, reinterpret_cast<UINT32*>(&Info->cInTypes),
                         &Info->pInTypes);
    if (SUCCEEDED(hr))
        hr = MpCopyTypes(Current->OutputCount, Current->Outputs, reinterpret_cast<UINT32*>(&Info->cOutTypes),
                         &Info->pOutTypes);
    if (SUCCEEDED(hr))
    {
        Info->clsid = Current->Clsid;
        Info->guidCategory = Current->Category;
        Info->uiFlags = Current->Flags;
        Info->pszName = Name;
        if (Current->Factory != nullptr)
        {
            *Factory = Current->Factory;
            Current->Factory->AddRef();
        }
    }
    ReleaseSRWLockShared(&MpLocalLock);

    if (FAILED(hr))
    {
        CoTaskMemFree(Name);
        CoTaskMemFree(Info->pInTypes);
        CoTaskMemFree(Info->pOutTypes);
        ZeroMemory(Info, sizeof(*Info));
    }
    return hr;
}

EXTERN_C
HRESULT
WINAPI
MFEnumLocalMFTRegistrations(
    _Outptr_ IUnknown** Iterator)
{
    if (Iterator == nullptr)
        return E_POINTER;

    *Iterator = new (std::nothrow) MpLocalMftIterator;
    return *Iterator != nullptr ? S_OK : E_OUTOFMEMORY;
}
