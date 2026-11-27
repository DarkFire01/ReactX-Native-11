/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfplat.dll internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <objbase.h>
#include <propvarutil.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <rtworkq.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <new>

#include "trace.hpp"
#include "rxcomptr.hpp"

/* Takes a critical section for the lifetime of the scope */
class MpLock
{
public:
    explicit
    MpLock(
        _Inout_ CRITICAL_SECTION* Section) : Section(Section)
    {
        EnterCriticalSection(Section);
    }

    ~MpLock()
    {
        LeaveCriticalSection(Section);
    }

    MpLock(const MpLock&) = delete;
    MpLock& operator=(const MpLock&) = delete;

private:
    CRITICAL_SECTION* Section;
};

/* main.cpp */
extern HINSTANCE MpInstance;

/* TRUE between MFStartup and the matching MFShutdown */
BOOLEAN
MpIsStarted(VOID);

/* attributes.cpp */

/*
 * The attribute store behind every IMFAttributes in mfplat. Items stay ordered by
 * the first 32 bits of their key, a new key going ahead of the ones that share them.
 */
class MpAttributeStore
{
public:
    MpAttributeStore();
    ~MpAttributeStore();

    MpAttributeStore(const MpAttributeStore&) = delete;
    MpAttributeStore& operator=(const MpAttributeStore&) = delete;

    HRESULT
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value);

    HRESULT
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type);

    HRESULT
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result);

    HRESULT
    Compare(
        _In_ IMFAttributes* Self,
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result);

    HRESULT
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value);

    HRESULT
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value);

    HRESULT
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value);

    HRESULT
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value);

    HRESULT
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length);

    HRESULT
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(BufferLength) LPWSTR Buffer,
        _In_ UINT32 BufferLength,
        _Inout_opt_ UINT32* Length);

    HRESULT
    GetAllocatedString(
        _In_ REFGUID Key,
        _Outptr_ LPWSTR* Value,
        _Out_ UINT32* Length);

    HRESULT
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size);

    HRESULT
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(BufferSize) UINT8* Buffer,
        _In_ UINT32 BufferSize,
        _Inout_opt_ UINT32* Size);

    HRESULT
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Outptr_result_bytebuffer_(*Size) UINT8** Buffer,
        _Out_ UINT32* Size);

    HRESULT
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object);

    HRESULT
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value);

    HRESULT
    DeleteItem(
        _In_ REFGUID Key);

    HRESULT
    DeleteAllItems(VOID);

    HRESULT
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value);

    HRESULT
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value);

    HRESULT
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value);

    HRESULT
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value);

    HRESULT
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value);

    HRESULT
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(Size) const UINT8* Buffer,
        _In_ UINT32 Size);

    HRESULT
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Unknown);

    HRESULT
    LockStore(VOID);

    HRESULT
    UnlockStore(VOID);

    HRESULT
    GetCount(
        _Out_ UINT32* Count);

    HRESULT
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value);

    HRESULT
    CopyAllItems(
        _In_ IMFAttributes* Destination);

    /* Held by every method above; an owner may take it around its own state too */
    CRITICAL_SECTION Section;

private:
    struct Item
    {
        GUID Key;
        PROPVARIANT Value;
    };

    Item*
    Find(
        _In_ REFGUID Key);

    HRESULT
    FindOrInsert(
        _In_ REFGUID Key,
        _Outptr_ Item** Result);

    Item* Items;
    UINT32 Count;
    UINT32 Capacity;
};

/*
 * IMFAttributes on an MpAttributeStore for an interface that derives from it.
 * The deriving class implements IUnknown.
 */
template <typename Base>
class MpAttributes : public Base
{
public:
    STDMETHODIMP
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes.GetItem(Key, Value);
    }

    STDMETHODIMP
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type) override
    {
        return Attributes.GetItemType(Key, Type);
    }

    STDMETHODIMP
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result) override
    {
        return Attributes.CompareItem(Key, Value, Result);
    }

    STDMETHODIMP
    Compare(
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result) override
    {
        return Attributes.Compare(this, Theirs, MatchType, Result);
    }

    STDMETHODIMP
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value) override
    {
        return Attributes.GetUINT32(Key, Value);
    }

    STDMETHODIMP
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value) override
    {
        return Attributes.GetUINT64(Key, Value);
    }

    STDMETHODIMP
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value) override
    {
        return Attributes.GetDouble(Key, Value);
    }

    STDMETHODIMP
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value) override
    {
        return Attributes.GetGUID(Key, Value);
    }

    STDMETHODIMP
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length) override
    {
        return Attributes.GetStringLength(Key, Length);
    }

    STDMETHODIMP
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(BufferLength) LPWSTR Buffer,
        _In_ UINT32 BufferLength,
        _Inout_opt_ UINT32* Length) override
    {
        return Attributes.GetString(Key, Buffer, BufferLength, Length);
    }

    STDMETHODIMP
    GetAllocatedString(
        _In_ REFGUID Key,
        _Outptr_ LPWSTR* Value,
        _Out_ UINT32* Length) override
    {
        return Attributes.GetAllocatedString(Key, Value, Length);
    }

    STDMETHODIMP
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size) override
    {
        return Attributes.GetBlobSize(Key, Size);
    }

    STDMETHODIMP
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(BufferSize) UINT8* Buffer,
        _In_ UINT32 BufferSize,
        _Inout_opt_ UINT32* Size) override
    {
        return Attributes.GetBlob(Key, Buffer, BufferSize, Size);
    }

    STDMETHODIMP
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Outptr_result_bytebuffer_(*Size) UINT8** Buffer,
        _Out_ UINT32* Size) override
    {
        return Attributes.GetAllocatedBlob(Key, Buffer, Size);
    }

    STDMETHODIMP
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override
    {
        return Attributes.GetUnknown(Key, Riid, Object);
    }

    STDMETHODIMP
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value) override
    {
        return Attributes.SetItem(Key, Value);
    }

    STDMETHODIMP
    DeleteItem(
        _In_ REFGUID Key) override
    {
        return Attributes.DeleteItem(Key);
    }

    STDMETHODIMP
    DeleteAllItems(VOID) override
    {
        return Attributes.DeleteAllItems();
    }

    STDMETHODIMP
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value) override
    {
        return Attributes.SetUINT32(Key, Value);
    }

    STDMETHODIMP
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value) override
    {
        return Attributes.SetUINT64(Key, Value);
    }

    STDMETHODIMP
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value) override
    {
        return Attributes.SetDouble(Key, Value);
    }

    STDMETHODIMP
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value) override
    {
        return Attributes.SetGUID(Key, Value);
    }

    STDMETHODIMP
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value) override
    {
        return Attributes.SetString(Key, Value);
    }

    STDMETHODIMP
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(Size) const UINT8* Buffer,
        _In_ UINT32 Size) override
    {
        return Attributes.SetBlob(Key, Buffer, Size);
    }

    STDMETHODIMP
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Unknown) override
    {
        return Attributes.SetUnknown(Key, Unknown);
    }

    STDMETHODIMP
    LockStore(VOID) override
    {
        return Attributes.LockStore();
    }

    STDMETHODIMP
    UnlockStore(VOID) override
    {
        return Attributes.UnlockStore();
    }

    STDMETHODIMP
    GetCount(
        _Out_ UINT32* Count) override
    {
        return Attributes.GetCount(Count);
    }

    STDMETHODIMP
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes.GetItemByIndex(Index, Key, Value);
    }

    STDMETHODIMP
    CopyAllItems(
        _In_ IMFAttributes* Destination) override
    {
        return Attributes.CopyAllItems(Destination);
    }

protected:
    MpAttributeStore Attributes;
};

/* A plain attribute store object, what MFCreateAttributes returns */
HRESULT
MpCreateAttributes(
    _Outptr_ IMFAttributes** Attributes);

/* Bytes MFGetAttributesAsBlob writes for a store, which the caller has locked */
HRESULT
MpGetBlobSize(
    _In_ IMFAttributes* Attributes,
    _Out_ UINT32* Size);

/* collection.cpp */
HRESULT
MpCreateCollection(
    _Outptr_ IMFCollection** Collection);

/* workqueue.cpp: the async result mfplat hands out, from rtworkq */
HRESULT
MpCreateAsyncResult(
    _In_opt_ IUnknown* Object,
    _In_opt_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State,
    _Outptr_ IMFAsyncResult** Result);

/* mediatype.cpp */
HRESULT
MpCreateMediaType(
    _Outptr_ IMFMediaType** MediaType);

/* buffer.cpp */
HRESULT
MpCreateMemoryBuffer(
    _In_ DWORD MaxLength,
    _In_ DWORD Alignment,
    _Outptr_ IMFMediaBuffer** Buffer);

/* events.cpp */
HRESULT
MpCreateMediaEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value,
    _Outptr_ IMFMediaEvent** Event);

/* What each part of the module shares with the others */
#include "workqueue.hpp"
#include "mediatype.hpp"
#include "buffer.hpp"
#include "bytestream.hpp"
#include "mft.hpp"
#include "misc.hpp"
