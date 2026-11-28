/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 1 to 3 listing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"

HRESULT
HcDisassembleSm2(
    _Inout_ HcDisasmText* Out,
    _In_opt_z_ const char* Comments,
    _In_ BOOL Standalone,
    _In_reads_(Count) const UINT* Tokens,
    _In_ UINT Count)
{
    return E_NOTIMPL;
}

VOID
HcPrintLegacyMapping(
    _Inout_ HcDisasmText* Out,
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size)
{
}
