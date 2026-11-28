/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect compilation for the fx_2_0, fx_4_0, fx_4_1 and fx_5_0 targets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "gen.hpp"

/* Compiles a whole effect file into the binary ID3D10Effect and ID3DX11Effect load */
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
    _Out_opt_ ID3DBlob** ppErrorMsgs);
