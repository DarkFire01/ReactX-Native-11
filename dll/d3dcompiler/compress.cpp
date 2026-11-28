/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packing several shaders into one compressed blob
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "d3dcompiler.hpp"

HRESULT
WINAPI
D3DCompressShaders(
    _In_ UINT uNumShaders,
    _In_reads_(uNumShaders) D3D_SHADER_DATA* pShaderData,
    _In_ UINT uFlags,
    _Out_ ID3DBlob** ppCompressedData)
{
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DDecompressShaders(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT uNumShaders,
    _In_ UINT uStartIndex,
    _In_reads_opt_(uNumShaders) UINT* pIndices,
    _In_ UINT uFlags,
    _Out_writes_(uNumShaders) ID3DBlob** ppShaders,
    _Out_opt_ UINT* pTotalShaders)
{
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}
