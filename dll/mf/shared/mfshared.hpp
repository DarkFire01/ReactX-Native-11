/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Pieces shared by mf, mfreadwrite and mfsrcsnk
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
#include <mfreadwrite.h>

#include <new>

#include "trace.hpp"
#include "rxcomptr.hpp"

/* Takes a lock for the lifetime of the scope */
class RxMfLock
{
public:
    explicit
    RxMfLock(
        _Inout_ CRITICAL_SECTION* Section) : Section(Section)
    {
        EnterCriticalSection(Section);
    }

    ~RxMfLock()
    {
        LeaveCriticalSection(Section);
    }

    RxMfLock(const RxMfLock&) = delete;
    RxMfLock& operator=(const RxMfLock&) = delete;

private:
    CRITICAL_SECTION* Section;
};

/*
 * Implements IMFAttributes on top of an attribute store from mfplat.
 * Base is the interface that derives from IMFAttributes, such as IMFTopology.
 */
template <typename Base>
class RxMfAttributes : public Base
{
public:
    STDMETHODIMP
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes->GetItem(Key, Value);
    }

    STDMETHODIMP
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type) override
    {
        return Attributes->GetItemType(Key, Type);
    }

    STDMETHODIMP
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result) override
    {
        return Attributes->CompareItem(Key, Value, Result);
    }

    STDMETHODIMP
    Compare(
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result) override
    {
        return Attributes->Compare(Theirs, MatchType, Result);
    }

    STDMETHODIMP
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value) override
    {
        return Attributes->GetUINT32(Key, Value);
    }

    STDMETHODIMP
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value) override
    {
        return Attributes->GetUINT64(Key, Value);
    }

    STDMETHODIMP
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value) override
    {
        return Attributes->GetDouble(Key, Value);
    }

    STDMETHODIMP
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value) override
    {
        return Attributes->GetGUID(Key, Value);
    }

    STDMETHODIMP
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length) override
    {
        return Attributes->GetStringLength(Key, Length);
    }

    STDMETHODIMP
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(Size) LPWSTR Value,
        _In_ UINT32 Size,
        _Inout_opt_ UINT32* Length) override
    {
        return Attributes->GetString(Key, Value, Size, Length);
    }

    STDMETHODIMP
    GetAllocatedString(
        _In_ REFGUID Key,
        _Out_ LPWSTR* Value,
        _Out_ UINT32* Length) override
    {
        return Attributes->GetAllocatedString(Key, Value, Length);
    }

    STDMETHODIMP
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size) override
    {
        return Attributes->GetBlobSize(Key, Size);
    }

    STDMETHODIMP
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(Size) UINT8* Buffer,
        _In_ UINT32 Size,
        _Inout_opt_ UINT32* BlobSize) override
    {
        return Attributes->GetBlob(Key, Buffer, Size, BlobSize);
    }

    STDMETHODIMP
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Out_ UINT8** Buffer,
        _Out_ UINT32* Size) override
    {
        return Attributes->GetAllocatedBlob(Key, Buffer, Size);
    }

    STDMETHODIMP
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override
    {
        return Attributes->GetUnknown(Key, Riid, Object);
    }

    STDMETHODIMP
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value) override
    {
        return Attributes->SetItem(Key, Value);
    }

    STDMETHODIMP
    DeleteItem(
        _In_ REFGUID Key) override
    {
        return Attributes->DeleteItem(Key);
    }

    STDMETHODIMP
    DeleteAllItems(VOID) override
    {
        return Attributes->DeleteAllItems();
    }

    STDMETHODIMP
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value) override
    {
        return Attributes->SetUINT32(Key, Value);
    }

    STDMETHODIMP
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value) override
    {
        return Attributes->SetUINT64(Key, Value);
    }

    STDMETHODIMP
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value) override
    {
        return Attributes->SetDouble(Key, Value);
    }

    STDMETHODIMP
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value) override
    {
        return Attributes->SetGUID(Key, Value);
    }

    STDMETHODIMP
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value) override
    {
        return Attributes->SetString(Key, Value);
    }

    STDMETHODIMP
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(Size) const UINT8* Buffer,
        _In_ UINT32 Size) override
    {
        return Attributes->SetBlob(Key, Buffer, Size);
    }

    STDMETHODIMP
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Value) override
    {
        return Attributes->SetUnknown(Key, Value);
    }

    STDMETHODIMP
    LockStore(VOID) override
    {
        return Attributes->LockStore();
    }

    STDMETHODIMP
    UnlockStore(VOID) override
    {
        return Attributes->UnlockStore();
    }

    STDMETHODIMP
    GetCount(
        _Out_ UINT32* Count) override
    {
        return Attributes->GetCount(Count);
    }

    STDMETHODIMP
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes->GetItemByIndex(Index, Key, Value);
    }

    STDMETHODIMP
    CopyAllItems(
        _In_ IMFAttributes* Destination) override
    {
        return Attributes->CopyAllItems(Destination);
    }

protected:
    HRESULT
    InitializeAttributes(
        _In_ UINT32 InitialSize)
    {
        return MFCreateAttributes(Attributes.Put(), InitialSize);
    }

    RxComPtr<IMFAttributes> Attributes;
};

/*
 * An IMFAsyncCallback embedded in its owner. References go to the owner, and
 * Invoke calls Method on it.
 */
template <typename Owner>
class RxMfCallback final : public IMFAsyncCallback
{
public:
    using Handler = HRESULT (Owner::*)(_In_ IMFAsyncResult* Result);

    RxMfCallback(
        _In_ Owner* Parent,
        _In_ Handler Method,
        _In_ DWORD Queue = MFASYNC_CALLBACK_QUEUE_STANDARD) : Parent(Parent), Method(Method), Queue(Queue)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return Parent->AddRef();
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return Parent->Release();
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* QueueId) override
    {
        *Flags = 0;
        *QueueId = Queue;
        return S_OK;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        return (Parent->*Method)(Result);
    }

    VOID
    SetQueue(
        _In_ DWORD NewQueue)
    {
        Queue = NewQueue;
    }

private:
    Owner* Parent;
    Handler Method;
    DWORD Queue;
};

/*
 * Lets the containers in mfsrcsnk build a sink for any set of streams; the
 * public creation functions only take one video and one audio type.
 */
MIDL_INTERFACE("5c0e8b2e-7d31-4a4f-9b8e-2f6c1d4a7e10")
IRxMfSinkFactory : public IUnknown
{
public:
    /* Types may hold null entries for streams the caller adds later */
    virtual
    HRESULT
    STDMETHODCALLTYPE
    CreateMediaSink(
        _In_ IMFByteStream* ByteStream,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_opt_ IMFAttributes* Configuration,
        _COM_Outptr_ IMFMediaSink** Sink) = 0;
};

/* Media Foundation classes the ReactX modules serve, by the registry's CLSIDs */
EXTERN_C const CLSID CLSID_RxMfFileSchemeHandler;
EXTERN_C const CLSID CLSID_RxMfVideoRendererActivate;
EXTERN_C const CLSID CLSID_RxMfMpeg4ByteStreamHandler;
EXTERN_C const CLSID CLSID_RxMfMpeg4SinkFactory;
EXTERN_C const CLSID CLSID_RxMfFragmentedMpeg4SinkFactory;
EXTERN_C const CLSID CLSID_RxMf3gpSinkFactory;
EXTERN_C const CLSID CLSID_RxMfMp3ByteStreamHandler;
EXTERN_C const CLSID CLSID_RxMfMp3SinkFactory;
EXTERN_C const CLSID CLSID_RxMfWavByteStreamHandler;
EXTERN_C const CLSID CLSID_RxMfWaveSinkFactory;
EXTERN_C const CLSID CLSID_RxMfAdtsByteStreamHandler;
EXTERN_C const CLSID CLSID_RxMfAdtsSinkFactory;
EXTERN_C const CLSID CLSID_RxMfAviSinkFactory;
EXTERN_C const CLSID CLSID_RxMfMkvByteStreamHandler;

/*
 * Creates a COM class. Classes a ReactX module serves come from that module,
 * preferring a copy already loaded, then the one next to the caller, so a
 * side by side install behaves like the registered one.
 */
HRESULT
RxMfCreateInstance(
    _In_ REFCLSID Clsid,
    _In_opt_ IUnknown* Outer,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* Loads a ReactX module from the directory of the calling module, or finds it already loaded */
_Ret_maybenull_
HMODULE
RxMfLoadSibling(
    _In_z_ PCWSTR ModuleName);

/* Short name of a media type GUID for traces; NULL when it is not one we know */
_Ret_maybenull_z_
PCWSTR
RxMfGuidName(
    _In_ REFGUID Guid);
