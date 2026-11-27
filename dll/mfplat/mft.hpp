/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the mft part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* Activates gathered by one enumeration, each holding a reference */
typedef struct _MP_ACTIVATE_LIST
{
    IMFActivate** Items;
    UINT32 Count;
    UINT32 Capacity;
} MP_ACTIVATE_LIST;

/* mftenum.cpp */
HRESULT
MpActivateListAdd(
    _Inout_ MP_ACTIVATE_LIST* List,
    _In_ IMFActivate* Activate);

VOID
MpActivateListFree(
    _Inout_ MP_ACTIVATE_LIST* List);

/* mftactivate.cpp */
HRESULT
MpCreateTransformActivate(
    _Outptr_ IMFActivate** Activate);

/* An activate that creates its object from a class factory registered in this process */
HRESULT
MpCreateFactoryActivate(
    _In_ IClassFactory* Factory,
    _Outptr_ IMFActivate** Activate);

/* mftregistry.cpp */

/* Lower case GUID text without braces, as transform keys are named */
VOID
MpMftKeyName(
    _In_ REFGUID Guid,
    _Out_writes_(37) PWSTR Name);

/*
 * Adds an activate for every transform under Root (a Transforms key) that matches. DeviceInstanceId
 * names the adapter whose driver key Root is, or is NULL for the system registrations.
 */
HRESULT
MpMftEnumRegistry(
    _In_ HKEY Root,
    _In_opt_ PCWSTR DeviceInstanceId,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List);

/* The transforms that display drivers register in their own device keys */
HRESULT
MpMftEnumDevices(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List);

/* mftlocal.cpp */
HRESULT
MpMftEnumLocal(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ MP_ACTIVATE_LIST* List);
