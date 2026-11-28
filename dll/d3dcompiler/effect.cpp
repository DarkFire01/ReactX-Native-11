/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect compilation entry point
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect.hpp"

HRESULT
HcCompileEffect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;

    UNREFERENCED_PARAMETER(pSrcData);
    UNREFERENCED_PARAMETER(SrcDataSize);
    UNREFERENCED_PARAMETER(pSourceName);
    UNREFERENCED_PARAMETER(pDefines);
    UNREFERENCED_PARAMETER(pInclude);
    UNREFERENCED_PARAMETER(Flags1);
    UNREFERENCED_PARAMETER(Flags2);
    UNREFERENCED_PARAMETER(ppCode);

    Diag.Error(nullptr, 3506, "compiler target '%s' is not supported yet", pTarget);
    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);
    return E_NOTIMPL;
}
