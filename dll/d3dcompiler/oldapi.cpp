/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Entry point names of d3dcompiler_33 to 39
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

extern "C"
HRESULT
WINAPI
D3DCompileFromMemory(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_opt_ ID3DBlob** ppShader,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return D3DCompile(pSrcData, SrcDataSize, pFileName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2,
                      ppShader, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DPreprocessFromMemory(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _Out_ ID3DBlob** ppShaderText,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return D3DPreprocess(pSrcData, SrcDataSize, pFileName, pDefines, pInclude, ppShaderText, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DDisassembleCode(
    _In_reads_bytes_(BytecodeLength) LPCVOID pShader,
    _In_ SIZE_T BytecodeLength,
    _In_ UINT Flags,
    _In_opt_ LPCSTR pComments,
    _Out_ ID3DBlob** ppDisassembly)
{
    return D3DDisassemble(pShader, BytecodeLength, Flags, pComments, ppDisassembly);
}

extern "C"
HRESULT
WINAPI
D3DDisassembleEffect(
    _In_ ID3D10Effect* pEffect,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    return D3DDisassemble10Effect(pEffect, Flags, ppDisassembly);
}

extern "C"
HRESULT
WINAPI
D3DGetCodeDebugInfo(
    _In_reads_bytes_(BytecodeLength) LPCVOID pShader,
    _In_ SIZE_T BytecodeLength,
    _Out_ ID3DBlob** ppDebugInfo)
{
    return D3DGetDebugInfo(pShader, BytecodeLength, ppDebugInfo);
}
