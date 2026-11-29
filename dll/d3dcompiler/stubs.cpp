/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports that are not implemented yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

static HRESULT
HcClearOutputs(
    _Out_opt_ ID3DBlob** Code,
    _Out_opt_ ID3DBlob** Errors)
{
    if (Code != nullptr)
        *Code = nullptr;
    if (Errors != nullptr)
        *Errors = nullptr;
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DAssemble(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return HcClearOutputs(ppCode, ppErrorMsgs);
}

/* Does nothing in release builds; cdecl like the reference, which matters on x86 */
extern "C"
VOID
__cdecl
DebugSetMute(
    _In_ INT Mute)
{
}

/* A stub returning zero; on x86 it takes three arguments off the stack */
extern "C"
BOOL
WINAPI
D3DReturnFailure1(
    _In_opt_z_ PCSTR Text,
    _In_ UINT Value,
    _In_opt_z_ PCSTR Other)
{
    return FALSE;
}
