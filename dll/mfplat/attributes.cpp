/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Attribute stores, their blob and stream forms
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* "AFMI" as it lands in memory, the first field of an attribute blob */
#define MP_BLOB_MAGIC           0x494D4641

/* Header and per item record of an attribute blob */
typedef struct _MP_BLOB_HEADER
{
    DWORD Magic;
    DWORD Count;
} MP_BLOB_HEADER;

typedef struct _MP_BLOB_ITEM
{
    GUID Key;
    DWORD Type;
    DWORD Reserved;
    union
    {
        UINT32 UInt32;
        UINT64 UInt64;
        double Double;
        struct
        {
            DWORD Size;
            DWORD Offset;
        } Data;
    };
} MP_BLOB_ITEM;

static_assert(sizeof(MP_BLOB_ITEM) == 32, "attribute blob records are 32 bytes");

static
BOOLEAN
MpIsAttributeType(
    _In_ VARTYPE Type)
{
    switch (Type)
    {
        case VT_UI4:
        case VT_UI8:
        case VT_R8:
        case VT_CLSID:
        case VT_LPWSTR:
        case VT_VECTOR | VT_UI1:
        case VT_UNKNOWN:
            return TRUE;
        default:
            return FALSE;
    }
}

/* Whether two attribute values are equal, which any two IUnknown values are */
static
BOOL
MpIsSameValue(
    _In_ const PROPVARIANT* Left,
    _In_ const PROPVARIANT* Right)
{
    if (Left->vt != Right->vt)
        return FALSE;

    switch (Left->vt)
    {
        case VT_EMPTY:
        case VT_UNKNOWN:
            return TRUE;
        case VT_UI4:
            return Left->ulVal == Right->ulVal;
        case VT_UI8:
            return Left->uhVal.QuadPart == Right->uhVal.QuadPart;
        case VT_R8:
            return Left->dblVal == Right->dblVal;
        case VT_CLSID:
            if (Left->puuid == nullptr || Right->puuid == nullptr)
                return Left->puuid == Right->puuid;
            return IsEqualGUID(*Left->puuid, *Right->puuid);
        case VT_LPWSTR:
            if (Left->pwszVal == nullptr || Right->pwszVal == nullptr)
                return Left->pwszVal == Right->pwszVal;
            return wcscmp(Left->pwszVal, Right->pwszVal) == 0;
        case VT_VECTOR | VT_UI1:
            return Left->caub.cElems == Right->caub.cElems &&
                   (Left->caub.cElems == 0 || memcmp(Left->caub.pElems, Right->caub.pElems, Left->caub.cElems) == 0);
        default:
            return FALSE;
    }
}

MpAttributeStore::MpAttributeStore() : Items(nullptr), Count(0), Capacity(0)
{
    InitializeCriticalSection(&Section);
}

MpAttributeStore::~MpAttributeStore()
{
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
        PropVariantClear(&Items[Index].Value);
    CoTaskMemFree(Items);
    DeleteCriticalSection(&Section);
}

MpAttributeStore::Item*
MpAttributeStore::Find(
    _In_ REFGUID Key)
{
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (IsEqualGUID(Items[Index].Key, Key))
            return &Items[Index];
    }
    return nullptr;
}

HRESULT
MpAttributeStore::FindOrInsert(
    _In_ REFGUID Key,
    _Outptr_ Item** Result)
{
    Item* Grown;
    UINT32 Position;

    *Result = Find(Key);
    if (*Result != nullptr)
        return S_OK;

    if (Count == Capacity)
    {
        UINT32 NewCapacity = Capacity == 0 ? 8 : Capacity * 2;

        Grown = static_cast<Item*>(CoTaskMemRealloc(Items, NewCapacity * sizeof(*Items)));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        Items = Grown;
        Capacity = NewCapacity;
    }

    for (Position = 0; Position < Count; Position++)
    {
        if (Items[Position].Key.Data1 >= Key.Data1)
            break;
    }

    memmove(&Items[Position + 1], &Items[Position], (Count - Position) * sizeof(*Items));
    Items[Position].Key = Key;
    PropVariantInit(&Items[Position].Value);
    Count++;
    *Result = &Items[Position];
    return S_OK;
}

HRESULT
MpAttributeStore::GetItem(
    _In_ REFGUID Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Value == nullptr)
        return S_OK;
    return PropVariantCopy(Value, &Found->Value);
}

HRESULT
MpAttributeStore::GetItemType(
    _In_ REFGUID Key,
    _Out_ MF_ATTRIBUTE_TYPE* Type)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    *Type = static_cast<MF_ATTRIBUTE_TYPE>(Found->Value.vt);
    return S_OK;
}

HRESULT
MpAttributeStore::CompareItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value,
    _Out_ BOOL* Result)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    *Result = Found != nullptr && MpIsSameValue(&Found->Value, &Value);
    return S_OK;
}

/* Whether every item of From is in To with the same value */
static
HRESULT
MpContainsAll(
    _In_ IMFAttributes* From,
    _In_ IMFAttributes* To,
    _In_ BOOLEAN SharedOnly,
    _Out_ BOOL* Result)
{
    PROPVARIANT Value;
    PROPVARIANT Other;
    UINT32 Count;
    UINT32 Index;
    GUID Key;
    HRESULT hr;

    *Result = TRUE;
    hr = From->GetCount(&Count);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count && *Result; Index++)
    {
        PropVariantInit(&Value);
        hr = From->GetItemByIndex(Index, &Key, &Value);
        if (FAILED(hr))
            return hr;

        if (SharedOnly)
        {
            PropVariantInit(&Other);
            if (SUCCEEDED(To->GetItem(Key, &Other)))
                *Result = MpIsSameValue(&Value, &Other);
            PropVariantClear(&Other);
        }
        else
        {
            hr = To->CompareItem(Key, Value, Result);
        }
        PropVariantClear(&Value);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

HRESULT
MpAttributeStore::Compare(
    _In_ IMFAttributes* Self,
    _In_ IMFAttributes* Theirs,
    _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
    _Out_ BOOL* Result)
{
    UINT32 TheirCount;
    HRESULT hr;

    if (static_cast<UINT32>(MatchType) > MF_ATTRIBUTES_MATCH_SMALLER)
        return E_INVALIDARG;

    MpLock Lock(&Section);

    Theirs->LockStore();
    hr = Theirs->GetCount(&TheirCount);
    if (SUCCEEDED(hr))
    {
        switch (MatchType)
        {
            case MF_ATTRIBUTES_MATCH_OUR_ITEMS:
                hr = MpContainsAll(Self, Theirs, FALSE, Result);
                break;
            case MF_ATTRIBUTES_MATCH_THEIR_ITEMS:
                hr = MpContainsAll(Theirs, Self, FALSE, Result);
                break;
            case MF_ATTRIBUTES_MATCH_ALL_ITEMS:
                if (TheirCount != Count)
                    *Result = FALSE;
                else
                    hr = MpContainsAll(Self, Theirs, FALSE, Result);
                break;
            case MF_ATTRIBUTES_MATCH_INTERSECTION:
                hr = MpContainsAll(Self, Theirs, TRUE, Result);
                break;
            default:
                if (Count <= TheirCount)
                    hr = MpContainsAll(Self, Theirs, FALSE, Result);
                else
                    hr = MpContainsAll(Theirs, Self, FALSE, Result);
                break;
        }
    }
    Theirs->UnlockStore();
    return hr;
}

HRESULT
MpAttributeStore::GetUINT32(
    _In_ REFGUID Key,
    _Out_ UINT32* Value)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_UI4)
        return MF_E_INVALIDTYPE;
    *Value = Found->Value.ulVal;
    return S_OK;
}

HRESULT
MpAttributeStore::GetUINT64(
    _In_ REFGUID Key,
    _Out_ UINT64* Value)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_UI8)
        return MF_E_INVALIDTYPE;
    *Value = Found->Value.uhVal.QuadPart;
    return S_OK;
}

HRESULT
MpAttributeStore::GetDouble(
    _In_ REFGUID Key,
    _Out_ double* Value)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_R8)
        return MF_E_INVALIDTYPE;
    *Value = Found->Value.dblVal;
    return S_OK;
}

HRESULT
MpAttributeStore::GetGUID(
    _In_ REFGUID Key,
    _Out_ GUID* Value)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_CLSID || Found->Value.puuid == nullptr)
        return MF_E_INVALIDTYPE;
    *Value = *Found->Value.puuid;
    return S_OK;
}

HRESULT
MpAttributeStore::GetStringLength(
    _In_ REFGUID Key,
    _Out_ UINT32* Length)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_LPWSTR)
        return MF_E_INVALIDTYPE;
    *Length = Found->Value.pwszVal != nullptr ? static_cast<UINT32>(wcslen(Found->Value.pwszVal)) : 0;
    return S_OK;
}

HRESULT
MpAttributeStore::GetString(
    _In_ REFGUID Key,
    _Out_writes_(BufferLength) LPWSTR Buffer,
    _In_ UINT32 BufferLength,
    _Inout_opt_ UINT32* Length)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);
    PCWSTR Text;
    UINT32 TextLength;

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_LPWSTR)
        return MF_E_INVALIDTYPE;

    Text = Found->Value.pwszVal != nullptr ? Found->Value.pwszVal : L"";
    TextLength = static_cast<UINT32>(wcslen(Text));
    if (Length != nullptr)
        *Length = TextLength;
    if (TextLength >= BufferLength)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    memcpy(Buffer, Text, (TextLength + 1) * sizeof(*Text));
    return S_OK;
}

HRESULT
MpAttributeStore::GetAllocatedString(
    _In_ REFGUID Key,
    _Outptr_ LPWSTR* Value,
    _Out_ UINT32* Length)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);
    PCWSTR Text;
    UINT32 TextLength;
    PWSTR Copy;

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_LPWSTR)
        return MF_E_INVALIDTYPE;

    Text = Found->Value.pwszVal != nullptr ? Found->Value.pwszVal : L"";
    TextLength = static_cast<UINT32>(wcslen(Text));
    Copy = static_cast<PWSTR>(CoTaskMemAlloc((TextLength + 1) * sizeof(*Copy)));
    if (Copy == nullptr)
        return E_OUTOFMEMORY;

    memcpy(Copy, Text, (TextLength + 1) * sizeof(*Copy));
    *Value = Copy;
    *Length = TextLength;
    return S_OK;
}

HRESULT
MpAttributeStore::GetBlobSize(
    _In_ REFGUID Key,
    _Out_ UINT32* Size)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != (VT_VECTOR | VT_UI1))
        return MF_E_INVALIDTYPE;
    *Size = Found->Value.caub.cElems;
    return S_OK;
}

HRESULT
MpAttributeStore::GetBlob(
    _In_ REFGUID Key,
    _Out_writes_bytes_(BufferSize) UINT8* Buffer,
    _In_ UINT32 BufferSize,
    _Inout_opt_ UINT32* Size)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != (VT_VECTOR | VT_UI1))
        return MF_E_INVALIDTYPE;

    if (Size != nullptr)
        *Size = Found->Value.caub.cElems;
    if (Found->Value.caub.cElems > BufferSize)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    if (Found->Value.caub.cElems != 0)
        memcpy(Buffer, Found->Value.caub.pElems, Found->Value.caub.cElems);
    return S_OK;
}

HRESULT
MpAttributeStore::GetAllocatedBlob(
    _In_ REFGUID Key,
    _Outptr_result_bytebuffer_(*Size) UINT8** Buffer,
    _Out_ UINT32* Size)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);
    UINT8* Copy;

    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != (VT_VECTOR | VT_UI1))
        return MF_E_INVALIDTYPE;

    Copy = static_cast<UINT8*>(CoTaskMemAlloc(Found->Value.caub.cElems));
    if (Copy == nullptr)
        return E_OUTOFMEMORY;

    if (Found->Value.caub.cElems != 0)
        memcpy(Copy, Found->Value.caub.pElems, Found->Value.caub.cElems);
    *Buffer = Copy;
    *Size = Found->Value.caub.cElems;
    return S_OK;
}

HRESULT
MpAttributeStore::GetUnknown(
    _In_ REFGUID Key,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);

    *Object = nullptr;
    if (Found == nullptr)
        return MF_E_ATTRIBUTENOTFOUND;
    if (Found->Value.vt != VT_UNKNOWN || Found->Value.punkVal == nullptr)
        return MF_E_INVALIDTYPE;
    return Found->Value.punkVal->QueryInterface(Riid, Object);
}

HRESULT
MpAttributeStore::SetItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value)
{
    MpLock Lock(&Section);
    PROPVARIANT Copy;
    Item* Slot;
    HRESULT hr;

    /* The copy is made first so that storing a value read from this item works */
    PropVariantInit(&Copy);
    if (MpIsAttributeType(Value.vt))
    {
        hr = PropVariantCopy(&Copy, &Value);
        if (FAILED(hr))
            return hr;
    }

    hr = FindOrInsert(Key, &Slot);
    if (FAILED(hr))
    {
        PropVariantClear(&Copy);
        return hr;
    }

    /* A rejected type still leaves the key behind, emptied */
    PropVariantClear(&Slot->Value);
    if (!MpIsAttributeType(Value.vt))
        return MF_E_INVALIDTYPE;

    Slot->Value = Copy;
    return S_OK;
}

HRESULT
MpAttributeStore::DeleteItem(
    _In_ REFGUID Key)
{
    MpLock Lock(&Section);
    Item* Found = Find(Key);
    UINT32 Index;

    if (Found == nullptr)
        return S_OK;

    Index = static_cast<UINT32>(Found - Items);
    PropVariantClear(&Found->Value);
    memmove(&Items[Index], &Items[Index + 1], (Count - Index - 1) * sizeof(*Items));
    Count--;
    return S_OK;
}

HRESULT
MpAttributeStore::DeleteAllItems(VOID)
{
    MpLock Lock(&Section);
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
        PropVariantClear(&Items[Index].Value);
    Count = 0;
    return S_OK;
}

HRESULT
MpAttributeStore::SetUINT32(
    _In_ REFGUID Key,
    _In_ UINT32 Value)
{
    PROPVARIANT Variant;

    Variant.vt = VT_UI4;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.ulVal = Value;
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetUINT64(
    _In_ REFGUID Key,
    _In_ UINT64 Value)
{
    PROPVARIANT Variant;

    Variant.vt = VT_UI8;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.uhVal.QuadPart = Value;
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetDouble(
    _In_ REFGUID Key,
    _In_ double Value)
{
    PROPVARIANT Variant;

    Variant.vt = VT_R8;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.dblVal = Value;
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetGUID(
    _In_ REFGUID Key,
    _In_ REFGUID Value)
{
    PROPVARIANT Variant;
    GUID Copy = Value;

    Variant.vt = VT_CLSID;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.puuid = &Copy;
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetString(
    _In_ REFGUID Key,
    _In_ LPCWSTR Value)
{
    PROPVARIANT Variant;
    Item* Slot;
    HRESULT hr;

    if (Value == nullptr)
    {
        MpLock Lock(&Section);

        /* Windows empties the key before it looks at the string */
        hr = FindOrInsert(Key, &Slot);
        if (FAILED(hr))
            return hr;
        PropVariantClear(&Slot->Value);
        return E_INVALIDARG;
    }

    Variant.vt = VT_LPWSTR;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.pwszVal = const_cast<LPWSTR>(Value);
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetBlob(
    _In_ REFGUID Key,
    _In_reads_bytes_(Size) const UINT8* Buffer,
    _In_ UINT32 Size)
{
    PROPVARIANT Variant;

    Variant.vt = VT_VECTOR | VT_UI1;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.caub.cElems = Size;
    Variant.caub.pElems = const_cast<UINT8*>(Buffer);
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::SetUnknown(
    _In_ REFGUID Key,
    _In_opt_ IUnknown* Unknown)
{
    PROPVARIANT Variant;

    Variant.vt = VT_UNKNOWN;
    Variant.wReserved1 = Variant.wReserved2 = Variant.wReserved3 = 0;
    Variant.punkVal = Unknown;
    return SetItem(Key, Variant);
}

HRESULT
MpAttributeStore::LockStore(VOID)
{
    EnterCriticalSection(&Section);
    return S_OK;
}

HRESULT
MpAttributeStore::UnlockStore(VOID)
{
    LeaveCriticalSection(&Section);
    return S_OK;
}

HRESULT
MpAttributeStore::GetCount(
    _Out_ UINT32* Result)
{
    MpLock Lock(&Section);

    *Result = Count;
    return S_OK;
}

HRESULT
MpAttributeStore::GetItemByIndex(
    _In_ UINT32 Index,
    _Out_ GUID* Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    MpLock Lock(&Section);

    if (Index >= Count)
        return E_INVALIDARG;

    *Key = Items[Index].Key;
    if (Value == nullptr)
        return S_OK;
    return PropVariantCopy(Value, &Items[Index].Value);
}

HRESULT
MpAttributeStore::CopyAllItems(
    _In_ IMFAttributes* Destination)
{
    MpLock Lock(&Section);
    UINT32 Index;
    HRESULT hr;

    Destination->LockStore();
    hr = Destination->DeleteAllItems();
    for (Index = 0; Index < Count && SUCCEEDED(hr); Index++)
        hr = Destination->SetItem(Items[Index].Key, Items[Index].Value);
    Destination->UnlockStore();
    return hr;
}

/* What MFCreateAttributes hands out */
class MpAttributeObject final : public MpAttributes<IMFAttributes>
{
public:
    MpAttributeObject() : RefCount(1) {}

    RX_DECLARE_IUNKNOWN

private:
    ~MpAttributeObject() = default;

    LONG RefCount;
};

RX_IMPLEMENT_REFCOUNT(MpAttributeObject)

HRESULT
STDMETHODCALLTYPE
MpAttributeObject::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes))
    {
        *ppvObject = static_cast<IMFAttributes*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
MpCreateAttributes(
    _Outptr_ IMFAttributes** Attributes)
{
    *Attributes = new (std::nothrow) MpAttributeObject;
    return *Attributes != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDAPI
MFCreateAttributes(
    _Out_ IMFAttributes** ppMFAttributes,
    _In_ UINT32 cInitialSize)
{
    UNREFERENCED_PARAMETER(cInitialSize);

    if (ppMFAttributes == nullptr)
        return E_POINTER;
    return MpCreateAttributes(ppMFAttributes);
}

/* Bytes an item needs past its record, or zero for values kept in the record */
static
UINT32
MpBlobDataSize(
    _In_ const PROPVARIANT* Value)
{
    switch (Value->vt)
    {
        case VT_CLSID:
            return sizeof(GUID);
        case VT_LPWSTR:
            return static_cast<UINT32>((wcslen(Value->pwszVal != nullptr ? Value->pwszVal : L"") + 1) * sizeof(WCHAR));
        case VT_VECTOR | VT_UI1:
            return Value->caub.cElems;
        default:
            return 0;
    }
}

static
BOOLEAN
MpIsBlobType(
    _In_ VARTYPE Type)
{
    return MpIsAttributeType(Type) && Type != VT_UNKNOWN;
}

HRESULT
MpGetBlobSize(
    _In_ IMFAttributes* Attributes,
    _Out_ UINT32* Size)
{
    PROPVARIANT Value;
    UINT32 Count;
    UINT32 Index;
    UINT32 Total;
    GUID Key;
    HRESULT hr;

    hr = Attributes->GetCount(&Count);
    if (FAILED(hr))
        return hr;

    Total = sizeof(MP_BLOB_HEADER);
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        hr = Attributes->GetItemByIndex(Index, &Key, &Value);
        if (FAILED(hr))
            return hr;
        if (MpIsBlobType(Value.vt))
            Total += sizeof(MP_BLOB_ITEM) + MpBlobDataSize(&Value);
        PropVariantClear(&Value);
    }

    *Size = Total;
    return S_OK;
}

/* Writes the blob form of a store the caller has locked */
static
HRESULT
MpWriteBlob(
    _In_ IMFAttributes* Attributes,
    _Out_writes_bytes_(Size) UINT8* Buffer,
    _In_ UINT32 Size)
{
    MP_BLOB_HEADER* Header = reinterpret_cast<MP_BLOB_HEADER*>(Buffer);
    MP_BLOB_ITEM* Record;
    PROPVARIANT Value;
    UINT32 Needed;
    UINT32 Count;
    UINT32 Index;
    UINT32 Kept;
    UINT32 Data;
    UINT32 DataSize;
    GUID Key;
    HRESULT hr;

    hr = MpGetBlobSize(Attributes, &Needed);
    if (FAILED(hr))
        return hr;
    if (Needed > Size)
        return MF_E_BUFFERTOOSMALL;

    hr = Attributes->GetCount(&Count);
    if (FAILED(hr))
        return hr;

    /* Records come first, then the data of the strings, blobs and GUIDs in the same order */
    Kept = 0;
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        if (SUCCEEDED(Attributes->GetItemByIndex(Index, &Key, &Value)) && MpIsBlobType(Value.vt))
            Kept++;
        PropVariantClear(&Value);
    }

    Header->Magic = MP_BLOB_MAGIC;
    Header->Count = Kept;
    Record = reinterpret_cast<MP_BLOB_ITEM*>(Header + 1);
    Data = sizeof(*Header) + Kept * sizeof(*Record);

    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        hr = Attributes->GetItemByIndex(Index, &Key, &Value);
        if (FAILED(hr))
            return hr;
        if (!MpIsBlobType(Value.vt))
        {
            PropVariantClear(&Value);
            continue;
        }

        ZeroMemory(Record, sizeof(*Record));
        Record->Key = Key;
        Record->Type = Value.vt;
        DataSize = MpBlobDataSize(&Value);
        switch (Value.vt)
        {
            case VT_UI4:
                Record->UInt32 = Value.ulVal;
                break;
            case VT_UI8:
                Record->UInt64 = Value.uhVal.QuadPart;
                break;
            case VT_R8:
                Record->Double = Value.dblVal;
                break;
            case VT_CLSID:
                memcpy(Buffer + Data, Value.puuid, DataSize);
                break;
            case VT_LPWSTR:
                memcpy(Buffer + Data, Value.pwszVal != nullptr ? Value.pwszVal : L"", DataSize);
                break;
            default:
                if (DataSize != 0)
                    memcpy(Buffer + Data, Value.caub.pElems, DataSize);
                break;
        }
        if (Value.vt == VT_CLSID || Value.vt == VT_LPWSTR || Value.vt == (VT_VECTOR | VT_UI1))
        {
            Record->Data.Size = DataSize;
            Record->Data.Offset = Data;
            Data += DataSize;
        }
        Record++;
        PropVariantClear(&Value);
    }
    return S_OK;
}

STDAPI
MFGetAttributesAsBlobSize(
    _In_ IMFAttributes* pAttributes,
    _Out_ UINT32* pcbBufSize)
{
    HRESULT hr;

    pAttributes->LockStore();
    hr = MpGetBlobSize(pAttributes, pcbBufSize);
    pAttributes->UnlockStore();
    return hr;
}

STDAPI
MFGetAttributesAsBlob(
    _In_ IMFAttributes* pAttributes,
    _Out_writes_bytes_(cbBufSize) UINT8* pBuf,
    _In_ UINT cbBufSize)
{
    HRESULT hr;

    pAttributes->LockStore();
    hr = MpWriteBlob(pAttributes, pBuf, cbBufSize);
    pAttributes->UnlockStore();
    return hr;
}

/* Adds one blob record to a store, checking where its data lies */
static
HRESULT
MpReadBlobItem(
    _In_ IMFAttributes* Attributes,
    _In_ const MP_BLOB_ITEM* Record,
    _In_reads_bytes_(Size) const UINT8* Buffer,
    _In_ UINT32 Size,
    _In_ UINT32 TableEnd)
{
    PROPVARIANT Value;
    PWSTR Text;
    GUID Guid;
    HRESULT hr;

    switch (Record->Type)
    {
        case VT_UI4:
            return Attributes->SetUINT32(Record->Key, Record->UInt32);
        case VT_UI8:
            return Attributes->SetUINT64(Record->Key, Record->UInt64);
        case VT_R8:
            return Attributes->SetDouble(Record->Key, Record->Double);
        case VT_CLSID:
        case VT_LPWSTR:
        case VT_VECTOR | VT_UI1:
            break;
        default:
            return E_INVALIDARG;
    }

    if (Record->Data.Offset < TableEnd || Record->Data.Offset > Size)
        return E_INVALIDARG;

    /* A GUID is always 16 bytes, whatever size its record gives */
    if (Record->Type == VT_CLSID)
    {
        if (Size - Record->Data.Offset < sizeof(Guid))
            return E_INVALIDARG;
        memcpy(&Guid, Buffer + Record->Data.Offset, sizeof(Guid));
        return Attributes->SetGUID(Record->Key, Guid);
    }

    if (Record->Data.Size > Size - Record->Data.Offset)
        return E_INVALIDARG;

    if (Record->Type == (VT_VECTOR | VT_UI1))
        return Attributes->SetBlob(Record->Key, Buffer + Record->Data.Offset, Record->Data.Size);

    /* A string keeps its terminator */
    if (Record->Data.Size == 0 || (Record->Data.Size % sizeof(WCHAR)) != 0)
        return E_INVALIDARG;

    Text = static_cast<PWSTR>(CoTaskMemAlloc(Record->Data.Size));
    if (Text == nullptr)
        return E_OUTOFMEMORY;
    memcpy(Text, Buffer + Record->Data.Offset, Record->Data.Size);
    if (Text[Record->Data.Size / sizeof(WCHAR) - 1] != UNICODE_NULL)
    {
        CoTaskMemFree(Text);
        return E_INVALIDARG;
    }

    Value.vt = VT_LPWSTR;
    Value.wReserved1 = Value.wReserved2 = Value.wReserved3 = 0;
    Value.pwszVal = Text;
    hr = Attributes->SetItem(Record->Key, Value);
    CoTaskMemFree(Text);
    return hr;
}

STDAPI
MFInitAttributesFromBlob(
    _In_ IMFAttributes* pAttributes,
    _In_reads_bytes_(cbBufSize) const UINT8* pBuf,
    _In_ UINT cbBufSize)
{
    const MP_BLOB_HEADER* Header = reinterpret_cast<const MP_BLOB_HEADER*>(pBuf);
    const MP_BLOB_ITEM* Records;
    UINT64 TableEnd;
    UINT32 Index;
    HRESULT hr;

    if (cbBufSize < sizeof(*Header) || Header->Magic != MP_BLOB_MAGIC)
        return E_INVALIDARG;

    TableEnd = sizeof(*Header) + static_cast<UINT64>(Header->Count) * sizeof(*Records);
    if (TableEnd > cbBufSize)
        return E_INVALIDARG;

    Records = reinterpret_cast<const MP_BLOB_ITEM*>(Header + 1);
    pAttributes->LockStore();
    hr = pAttributes->DeleteAllItems();
    for (Index = 0; Index < Header->Count && SUCCEEDED(hr); Index++)
        hr = MpReadBlobItem(pAttributes, &Records[Index], pBuf, cbBufSize, static_cast<UINT32>(TableEnd));
    pAttributes->UnlockStore();
    return hr;
}

static
HRESULT
MpWriteStream(
    _In_ IStream* Stream,
    _In_reads_bytes_(Size) const void* Data,
    _In_ ULONG Size)
{
    ULONG Written = 0;
    HRESULT hr;

    hr = Stream->Write(Data, Size, &Written);
    if (SUCCEEDED(hr) && Written != Size)
        hr = E_FAIL;
    return hr;
}

static
HRESULT
MpReadStream(
    _In_ IStream* Stream,
    _Out_writes_bytes_(Size) void* Data,
    _In_ ULONG Size)
{
    ULONG Read = 0;
    HRESULT hr;

    hr = Stream->Read(Data, Size, &Read);
    if (SUCCEEDED(hr) && Read != Size)
        hr = E_INVALIDARG;
    return hr;
}

/* Marshals each IUnknown item into the stream after the blob, for MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF */
static
HRESULT
MpWriteUnknowns(
    _In_ IMFAttributes* Attributes,
    _In_ IStream* Stream)
{
    PROPVARIANT Value;
    IStream* Marshaled;
    IUnknown* Unknown;
    HGLOBAL Memory = nullptr;
    STATSTG Stat = {};
    UINT32 Count;
    UINT32 Index;
    DWORD Unknowns;
    DWORD Header[2];
    GUID Key;
    HRESULT hr;

    hr = Attributes->GetCount(&Count);
    if (FAILED(hr))
        return hr;

    Unknowns = 0;
    for (Index = 0; Index < Count; Index++)
    {
        MF_ATTRIBUTE_TYPE Type;

        if (SUCCEEDED(Attributes->GetItemByIndex(Index, &Key, nullptr)) &&
            SUCCEEDED(Attributes->GetItemType(Key, &Type)) && Type == MF_ATTRIBUTE_IUNKNOWN)
        {
            Unknowns++;
        }
    }
    hr = MpWriteStream(Stream, &Unknowns, sizeof(Unknowns));
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        hr = Attributes->GetItemByIndex(Index, &Key, &Value);
        if (FAILED(hr))
            return hr;
        if (Value.vt != VT_UNKNOWN)
        {
            PropVariantClear(&Value);
            continue;
        }
        PropVariantClear(&Value);

        hr = Attributes->GetUnknown(Key, IID_IUnknown, reinterpret_cast<void**>(&Unknown));
        if (FAILED(hr))
            return hr;

        hr = CreateStreamOnHGlobal(nullptr, TRUE, &Marshaled);
        if (SUCCEEDED(hr))
        {
            hr = CoMarshalInterface(Marshaled, IID_IUnknown, Unknown, MSHCTX_LOCAL, nullptr, MSHLFLAGS_NORMAL);
            if (SUCCEEDED(hr))
                hr = Marshaled->Stat(&Stat, STATFLAG_NONAME);
            if (SUCCEEDED(hr))
                hr = GetHGlobalFromStream(Marshaled, &Memory);
            if (SUCCEEDED(hr))
            {
                Header[0] = Stat.cbSize.LowPart;
                Header[1] = 0;
                hr = MpWriteStream(Stream, &Key, sizeof(Key));
                if (SUCCEEDED(hr))
                    hr = MpWriteStream(Stream, Header, sizeof(Header));
                if (SUCCEEDED(hr))
                {
                    hr = MpWriteStream(Stream, GlobalLock(Memory), Header[0]);
                    GlobalUnlock(Memory);
                }
            }
            Marshaled->Release();
        }
        Unknown->Release();
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

static
HRESULT
MpReadUnknowns(
    _In_ IMFAttributes* Attributes,
    _In_ IStream* Stream)
{
    IStream* Marshaled;
    IUnknown* Unknown;
    HGLOBAL Memory = nullptr;
    DWORD Unknowns;
    DWORD Header[2];
    DWORD Index;
    PVOID Data;
    GUID Key;
    HRESULT hr;

    hr = MpReadStream(Stream, &Unknowns, sizeof(Unknowns));
    for (Index = 0; Index < Unknowns && SUCCEEDED(hr); Index++)
    {
        hr = MpReadStream(Stream, &Key, sizeof(Key));
        if (SUCCEEDED(hr))
            hr = MpReadStream(Stream, Header, sizeof(Header));
        if (FAILED(hr))
            break;

        Memory = GlobalAlloc(GMEM_MOVEABLE, Header[0]);
        if (Memory == nullptr)
            return E_OUTOFMEMORY;
        Data = GlobalLock(Memory);
        hr = MpReadStream(Stream, Data, Header[0]);
        GlobalUnlock(Memory);
        if (FAILED(hr))
        {
            GlobalFree(Memory);
            break;
        }

        hr = CreateStreamOnHGlobal(Memory, TRUE, &Marshaled);
        if (FAILED(hr))
        {
            GlobalFree(Memory);
            break;
        }
        hr = CoUnmarshalInterface(Marshaled, IID_IUnknown, reinterpret_cast<void**>(&Unknown));
        Marshaled->Release();
        if (SUCCEEDED(hr))
        {
            hr = Attributes->SetUnknown(Key, Unknown);
            Unknown->Release();
        }
    }
    return hr;
}

STDAPI
MFSerializeAttributesToStream(
    _In_ IMFAttributes* pAttr,
    _In_ DWORD dwOptions,
    _In_ IStream* pStm)
{
    UINT8* Blob;
    UINT32 Size;
    HRESULT hr;

    pAttr->LockStore();
    hr = MpGetBlobSize(pAttr, &Size);
    if (SUCCEEDED(hr))
    {
        Blob = static_cast<UINT8*>(CoTaskMemAlloc(Size));
        if (Blob == nullptr)
        {
            hr = E_OUTOFMEMORY;
        }
        else
        {
            hr = MpWriteBlob(pAttr, Blob, Size);
            if (SUCCEEDED(hr))
                hr = MpWriteStream(pStm, &Size, sizeof(Size));
            if (SUCCEEDED(hr))
                hr = MpWriteStream(pStm, Blob, Size);
            CoTaskMemFree(Blob);
        }
    }
    if (SUCCEEDED(hr) && (dwOptions & MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF) != 0)
        hr = MpWriteUnknowns(pAttr, pStm);
    pAttr->UnlockStore();
    return hr;
}

STDAPI
MFDeserializeAttributesFromStream(
    _In_ IMFAttributes* pAttr,
    _In_ DWORD dwOptions,
    _In_ IStream* pStm)
{
    UINT8* Blob;
    UINT32 Size;
    HRESULT hr;

    hr = MpReadStream(pStm, &Size, sizeof(Size));
    if (FAILED(hr))
        return hr;

    Blob = static_cast<UINT8*>(CoTaskMemAlloc(Size));
    if (Blob == nullptr)
        return E_OUTOFMEMORY;

    hr = MpReadStream(pStm, Blob, Size);
    if (SUCCEEDED(hr))
        hr = MFInitAttributesFromBlob(pAttr, Blob, Size);
    CoTaskMemFree(Blob);

    if (SUCCEEDED(hr) && (dwOptions & MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF) != 0)
        hr = MpReadUnknowns(pAttr, pStm);
    return hr;
}
