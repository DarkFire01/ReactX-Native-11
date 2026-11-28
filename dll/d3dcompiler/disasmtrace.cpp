/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DDisassemble11Trace
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

extern "C"
HRESULT
WINAPI
D3DDisassemble11Trace(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ void* pTrace,
    _In_ UINT StartStep,
    _In_ UINT NumSteps,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    return E_NOTIMPL;
}
