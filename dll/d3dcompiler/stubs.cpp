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
D3DCompile2(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _In_ UINT SecondaryDataFlags,
    _In_reads_bytes_opt_(SecondaryDataSize) LPCVOID pSecondaryData,
    _In_ SIZE_T SecondaryDataSize,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return HcClearOutputs(ppCode, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DCompile(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return D3DCompile2(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, 0,
                       nullptr, 0, ppCode, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DCompileFromFile(
    _In_ LPCWSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return HcClearOutputs(ppCode, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DPreprocess(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _Out_ ID3DBlob** ppCodeText,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return HcClearOutputs(ppCodeText, ppErrorMsgs);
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

extern "C"
HRESULT
WINAPI
D3DReflect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID pInterface,
    _Out_ void** ppReflector)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DReflectLibrary(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID riid,
    _Out_ LPVOID* ppReflector)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DDisassemble(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_opt_ LPCSTR szComments,
    _Out_ ID3DBlob** ppDisassembly)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DDisassembleRegion(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_opt_ LPCSTR szComments,
    _In_ SIZE_T StartByteOffset,
    _In_ SIZE_T NumInsts,
    _Out_opt_ SIZE_T* pFinishByteOffset,
    _Out_ ID3DBlob** ppDisassembly)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DDisassemble10Effect(
    _In_ ID3D10Effect* pEffect,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    return E_NOTIMPL;
}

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

extern "C"
HRESULT
WINAPI
D3DGetTraceInstructionOffsets(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_ SIZE_T StartInstIndex,
    _In_ SIZE_T NumInsts,
    _Out_opt_ SIZE_T* pOffsets,
    _Out_opt_ SIZE_T* pTotalInsts)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DCompressShaders(
    _In_ UINT uNumShaders,
    _In_reads_(uNumShaders) D3D_SHADER_DATA* pShaderData,
    _In_ UINT uFlags,
    _Out_ ID3DBlob** ppCompressedData)
{
    return E_NOTIMPL;
}

extern "C"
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
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DCreateLinker(
    _Out_ ID3D11Linker** ppLinker)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DLoadModule(
    _In_ LPCVOID pSrcData,
    _In_ SIZE_T cbSrcDataSize,
    _Out_ ID3D11Module** ppModule)
{
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
D3DCreateFunctionLinkingGraph(
    _In_ UINT uFlags,
    _Out_ ID3D11FunctionLinkingGraph** ppFunctionLinkingGraph)
{
    return E_NOTIMPL;
}

/* Exported by ordinal 2 and does nothing in release builds */
extern "C"
VOID
WINAPI
DebugSetMute(
    _In_ INT Mute)
{
}

extern "C"
HRESULT
WINAPI
D3DReturnFailure1(VOID)
{
    return S_OK;
}
