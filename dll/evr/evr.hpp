/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Enhanced video renderer internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <evr.h>
#include <evr9.h>
#include <strmif.h>
#include <amvideo.h>
#include <evcode.h>

#include <new>
#include <algorithm>
#include <deque>
#include <vector>

#include "rxcomptr.hpp"
#include "trace.hpp"

/* Forwards one IMFAttributes or IMFSample method to the object in the Inner member */
#define EV_FORWARD(Name, Parameters, Arguments) \
    HRESULT \
    STDMETHODCALLTYPE \
    Name Parameters override \
    { \
        return Inner->Name Arguments; \
    }

/* The IMFAttributes methods, forwarded */
#define EV_FORWARD_ATTRIBUTES \
    EV_FORWARD(GetItem, (_In_ REFGUID Key, _Inout_opt_ PROPVARIANT* Value), (Key, Value)) \
    EV_FORWARD(GetItemType, (_In_ REFGUID Key, _Out_ MF_ATTRIBUTE_TYPE* Type), (Key, Type)) \
    EV_FORWARD(CompareItem, (_In_ REFGUID Key, _In_ REFPROPVARIANT Value, _Out_ BOOL* Result), (Key, Value, Result)) \
    EV_FORWARD(Compare, (_In_ IMFAttributes* Theirs, _In_ MF_ATTRIBUTES_MATCH_TYPE Type, _Out_ BOOL* Result), \
               (Theirs, Type, Result)) \
    EV_FORWARD(GetUINT32, (_In_ REFGUID Key, _Out_ UINT32* Value), (Key, Value)) \
    EV_FORWARD(GetUINT64, (_In_ REFGUID Key, _Out_ UINT64* Value), (Key, Value)) \
    EV_FORWARD(GetDouble, (_In_ REFGUID Key, _Out_ double* Value), (Key, Value)) \
    EV_FORWARD(GetGUID, (_In_ REFGUID Key, _Out_ GUID* Value), (Key, Value)) \
    EV_FORWARD(GetStringLength, (_In_ REFGUID Key, _Out_ UINT32* Length), (Key, Length)) \
    EV_FORWARD(GetString, (_In_ REFGUID Key, _Out_writes_(Size) LPWSTR Value, _In_ UINT32 Size, \
                           _Inout_opt_ UINT32* Length), (Key, Value, Size, Length)) \
    EV_FORWARD(GetAllocatedString, (_In_ REFGUID Key, _Out_ LPWSTR* Value, _Out_ UINT32* Length), (Key, Value, Length)) \
    EV_FORWARD(GetBlobSize, (_In_ REFGUID Key, _Out_ UINT32* Size), (Key, Size)) \
    EV_FORWARD(GetBlob, (_In_ REFGUID Key, _Out_writes_bytes_(Size) UINT8* Buffer, _In_ UINT32 Size, \
                         _Inout_opt_ UINT32* Used), (Key, Buffer, Size, Used)) \
    EV_FORWARD(GetAllocatedBlob, (_In_ REFGUID Key, _Out_ UINT8** Buffer, _Out_ UINT32* Size), (Key, Buffer, Size)) \
    EV_FORWARD(GetUnknown, (_In_ REFGUID Key, _In_ REFIID Riid, _Out_ LPVOID* Object), (Key, Riid, Object)) \
    EV_FORWARD(SetItem, (_In_ REFGUID Key, _In_ REFPROPVARIANT Value), (Key, Value)) \
    EV_FORWARD(DeleteItem, (_In_ REFGUID Key), (Key)) \
    EV_FORWARD(DeleteAllItems, (VOID), ()) \
    EV_FORWARD(SetUINT32, (_In_ REFGUID Key, _In_ UINT32 Value), (Key, Value)) \
    EV_FORWARD(SetUINT64, (_In_ REFGUID Key, _In_ UINT64 Value), (Key, Value)) \
    EV_FORWARD(SetDouble, (_In_ REFGUID Key, _In_ double Value), (Key, Value)) \
    EV_FORWARD(SetGUID, (_In_ REFGUID Key, _In_ REFGUID Value), (Key, Value)) \
    EV_FORWARD(SetString, (_In_ REFGUID Key, _In_ LPCWSTR Value), (Key, Value)) \
    EV_FORWARD(SetBlob, (_In_ REFGUID Key, _In_reads_bytes_(Size) const UINT8* Buffer, _In_ UINT32 Size), \
               (Key, Buffer, Size)) \
    EV_FORWARD(SetUnknown, (_In_ REFGUID Key, _In_opt_ IUnknown* Value), (Key, Value)) \
    EV_FORWARD(LockStore, (VOID), ()) \
    EV_FORWARD(UnlockStore, (VOID), ()) \
    EV_FORWARD(GetCount, (_Out_ UINT32* Count), (Count)) \
    EV_FORWARD(GetItemByIndex, (_In_ UINT32 Index, _Out_ GUID* Key, _Inout_opt_ PROPVARIANT* Value), (Index, Key, Value)) \
    EV_FORWARD(CopyAllItems, (_In_ IMFAttributes* Destination), (Destination))

/* main.cpp */
VOID
EvModuleLock(VOID);

VOID
EvModuleUnlock(VOID);

/* dxva2.dll is loaded on first use so evr.dll loads even where it is missing */
HRESULT
EvCreateDeviceManager(
    _Out_ UINT* Token,
    _Outptr_ IDirect3DDeviceManager9** Manager);

/* The Direct3D 9 surface behind a sample's first buffer */
HRESULT
EvSampleSurface(
    _In_ IMFSample* Sample,
    _Outptr_ IDirect3DSurface9** Surface);

/* Uses the device of a Direct3D device manager for the rest of the scope */
class EvDeviceLock
{
public:
    EvDeviceLock(
        _In_ IDirect3DDeviceManager9* Manager);

    ~EvDeviceLock();

    HRESULT
    Status(VOID) const
    {
        return Result;
    }

    IDirect3DDevice9* Device = nullptr;

private:
    IDirect3DDeviceManager9* Owner;
    HANDLE Handle = nullptr;
    HRESULT Result;
};

/* sample.cpp */
HRESULT
EvCreateVideoSample(
    _In_opt_ IUnknown* Surface,
    _Outptr_ IMFSample** Sample);

HRESULT
EvCreateSampleAllocator(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* mixer.cpp */
HRESULT
EvCreateMixer(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* filter.cpp */
HRESULT
EvCreateFilter(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* presenter.cpp */
HRESULT
EvCreatePresenter(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* Video formats the mixer takes, as D3DFORMAT or FOURCC codes */
BOOLEAN
EvIsMixerInputFormat(
    _In_ DWORD Format);
