/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DLL entry, OpenAdapter, OpenAdapter10_2 and OpenAdapter12
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "adapter.hpp"
#include "format.hpp"
#include "dxil.hpp"
#include "d3d9.hpp"
#include <d3d12umddi.h>

static CRITICAL_SECTION RxWarpDdiLock;
VOID *RxWarpLastDevice;

RxWarpLock::RxWarpLock()
{
    EnterCriticalSection(&RxWarpDdiLock);
}

RxWarpLock::~RxWarpLock()
{
    LeaveCriticalSection(&RxWarpDdiLock);
}

#ifdef REACTX_WARP_TRACE
VOID
RxWarpTrace(
    _In_z_ PCSTR Format,
    ...)
{
    CHAR Buffer[512];
    va_list Arguments;

    va_start(Arguments, Format);
    _vsnprintf_s(Buffer, _TRUNCATE, Format, Arguments);
    va_end(Arguments);
    OutputDebugStringA(Buffer);
}
#endif

extern "C"
HRESULT
APIENTRY
OpenAdapter10_2(
    _Inout_ D3D10DDIARG_OPENADAPTER *Args)
{
    RxWarpLock Lock;

    return RxWarpAdapter::Open(Args);
}

extern "C"
HRESULT
APIENTRY
OpenAdapter12(
    _Inout_ D3D12DDIARG_OPENADAPTER *Args)
{
    RxWarpLock Lock;

    return RxWarpAdapter::Open12(Args);
}

/*
 * Private commands used by Direct2D and the compositor, exported by ordinal only. The
 * Direct3D runtime looks this ordinal up to know a software module is WARP, which then runs
 * on the Basic Render adapter instead of needing its own kernel thunks. No command is
 * implemented yet.
 */
extern "C"
VOID
APIENTRY
RxWarpPrivateApi(
    _In_opt_ VOID *Device,
    _Inout_ VOID *Command)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Command);
}

/* The software adapter path asks for the device it just created */
extern "C"
HRESULT
APIENTRY
D3D11RefGetLastCreation(
    _Out_ VOID **Device)
{
    RxWarpLock Lock;

    if (Device == nullptr)
        return E_INVALIDARG;
    *Device = RxWarpLastDevice;
    return S_OK;
}

/* Direct3D 9 DDI entry, in d3d9adapter.cpp */
extern "C"
HRESULT
APIENTRY
OpenAdapter(
    _Inout_ D3DDDIARG_OPENADAPTER *Args)
{
    RxWarpLock Lock;

    if (Args == nullptr)
        return E_INVALIDARG;
    return RxWarp9Adapter::Open(Args);
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        InitializeCriticalSection(&RxWarpDdiLock);
        RxWarpInitFormats();
        if (!RxWarpDxilAttach())
            return FALSE;
    }
    else if (Reason == DLL_PROCESS_DETACH && Reserved == nullptr)
    {
        RxWarpDxilDetach();
        DeleteCriticalSection(&RxWarpDdiLock);
    }
    return TRUE;
}
