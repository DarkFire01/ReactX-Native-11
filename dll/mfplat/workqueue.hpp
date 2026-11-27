/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the workqueue part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/*
 * The MF work queue exports that Windows forwards to rtworkq have no body in mfplat,
 * so code in this module calls rtworkq through these instead.
 */
static
inline
HRESULT
MpInvokeCallback(
    _In_ IMFAsyncResult* Result)
{
    return RtwqInvokeCallback(reinterpret_cast<IRtwqAsyncResult*>(Result));
}

static
inline
HRESULT
MpCancelWorkItem(
    _In_ MFWORKITEM_KEY Key)
{
    return RtwqCancelWorkItem(Key);
}

static
inline
HRESULT
MpPutWaitingWorkItem(
    _In_ HANDLE Event,
    _In_ LONG Priority,
    _In_ IMFAsyncResult* Result,
    _Out_opt_ MFWORKITEM_KEY* Key)
{
    return RtwqPutWaitingWorkItem(Event, Priority, reinterpret_cast<IRtwqAsyncResult*>(Result), Key);
}

static
inline
HRESULT
MpScheduleWorkItemEx(
    _In_ IMFAsyncResult* Result,
    _In_ INT64 Timeout,
    _Out_opt_ MFWORKITEM_KEY* Key)
{
    return RtwqScheduleWorkItem(reinterpret_cast<IRtwqAsyncResult*>(Result), Timeout, Key);
}

static
inline
HRESULT
MpLockWorkQueue(
    _In_ DWORD Queue)
{
    return RtwqLockWorkQueue(Queue);
}

static
inline
HRESULT
MpUnlockWorkQueue(
    _In_ DWORD Queue)
{
    return RtwqUnlockWorkQueue(Queue);
}

static
inline
HRESULT
MpLockPlatform(VOID)
{
    return RtwqLockPlatform();
}

static
inline
HRESULT
MpUnlockPlatform(VOID)
{
    return RtwqUnlockPlatform();
}

/* events.cpp: the binary form MFSerializeEvent writes for a PROPVARIANT, appended to a growing buffer */
HRESULT
MpWriteEventValue(
    _In_ const PROPVARIANT* Value,
    _Inout_ BYTE** Buffer,
    _Inout_ DWORD* Size,
    _Inout_ DWORD* Capacity);

/* Reads what MpWriteEventValue wrote, moving Offset past it */
HRESULT
MpReadEventValue(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ DWORD Size,
    _Inout_ DWORD* Offset,
    _Out_ PROPVARIANT* Value);
