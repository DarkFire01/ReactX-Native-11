/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module entry, vkd3d-shader logging and the exports Windows keeps as no-ops
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "d3dcompiler.hpp"

#include <stdio.h>

extern const WCHAR RxTraceModule[] = L"d3dcompiler";

/* vkd3d-shader's own debug output goes to the ReactX trace instead of stderr */
static
void
DcVkd3dLog(
    _In_z_ _Printf_format_string_ const char* Format,
    _In_ va_list Arguments)
{
    CHAR Line[512];

    if (!RxIsTraceEnabled())
        return;

    vsnprintf(Line, sizeof(Line), Format, Arguments);
    RxTrace(L"vkd3d: %S", Line);
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        vkd3d_shader_set_log_callback(DcVkd3dLog);
    }

    return TRUE;
}

/* Windows keeps this export for its debug builds; the retail one does nothing */
extern "C"
VOID
WINAPI
DebugSetMute(VOID)
{
}

/* Always reports no failure, as the retail Windows export does */
extern "C"
BOOL
WINAPI
D3DReturnFailure1(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2,
    _In_opt_ PVOID Argument3)
{
    return FALSE;
}

extern "C"
HRESULT
WINAPI
D3DAssemble(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ UINT Flags,
    _Out_opt_ ID3DBlob** ppShader,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    static const char Text[] = "error X1000: the shader assembler is not supported by this compiler\n";

    if (ppShader)
        *ppShader = nullptr;
    if (ppErrorMsgs)
        *ppErrorMsgs = nullptr;
    if (Flags & ~3u)
        return DC_INVALID_CALL;

    RX_UNIMPLEMENTED();
    if (ppErrorMsgs)
        DcCopyToBlob(Text, sizeof(Text), ppErrorMsgs);
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DLoadModule(
    _In_reads_bytes_(cbSrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T cbSrcDataSize,
    _Out_ ID3D11Module** ppModule)
{
    /* Only lib_* targets make modules, and this compiler does not build them */
    if (ppModule)
        *ppModule = nullptr;
    RX_UNIMPLEMENTED();
    return E_INVALIDARG;
}

HRESULT
WINAPI
D3DCreateLinker(
    _Out_ ID3D11Linker** ppLinker)
{
    if (ppLinker)
        *ppLinker = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DCreateFunctionLinkingGraph(
    _In_ UINT uFlags,
    _Out_ ID3D11FunctionLinkingGraph** ppFunctionLinkingGraph)
{
    if (ppFunctionLinkingGraph)
        *ppFunctionLinkingGraph = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DReflectLibrary(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID riid,
    _Out_ LPVOID* ppReflector)
{
    DC_CONTAINER Container;
    HRESULT hr;

    if (ppReflector)
        *ppReflector = nullptr;

    hr = DcParseContainer(pSrcData, SrcDataSize, &Container);
    if (FAILED(hr))
        return hr;

    /* No library chunk, nothing to reflect; a real library is a lib_* build this compiler cannot make */
    if (DcFindChunk(&Container, DC_TAG_LIBH) == nullptr)
        return E_INVALIDARG;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DDisassemble10Effect(
    _In_ ID3D10Effect* pEffect,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    if (ppDisassembly)
        *ppDisassembly = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DDisassemble11Trace(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ ID3D11ShaderTrace* pTrace,
    _In_ UINT StartStep,
    _In_ UINT NumSteps,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    if (ppDisassembly)
        *ppDisassembly = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
WINAPI
D3DReadFileToBlob(
    _In_z_ LPCWSTR pFileName,
    _Out_ ID3DBlob** ppContents)
{
    LARGE_INTEGER Size;
    ID3DBlob* Blob = nullptr;
    HANDLE File;
    HRESULT hr = S_OK;
    BYTE* Cursor;
    ULONGLONG Left;

    File = CreateFile2(pFileName, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    if (!GetFileSizeEx(File, &Size))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (SUCCEEDED(hr))
        hr = DcCreateBlob((SIZE_T)Size.QuadPart, &Blob);

    if (SUCCEEDED(hr))
    {
        Cursor = static_cast<BYTE*>(Blob->GetBufferPointer());
        for (Left = (ULONGLONG)Size.QuadPart; Left != 0;)
        {
            DWORD Chunk = Left > MAXDWORD ? MAXDWORD : (DWORD)Left;
            DWORD Read = 0;

            if (!ReadFile(File, Cursor, Chunk, &Read, nullptr))
            {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            if (Read < Chunk)
            {
                hr = E_FAIL;
                break;
            }
            Cursor += Read;
            Left -= Read;
        }
    }

    CloseHandle(File);
    if (SUCCEEDED(hr))
        *ppContents = Blob;
    else if (Blob)
        Blob->Release();
    return hr;
}

HRESULT
WINAPI
D3DWriteBlobToFile(
    _In_ ID3DBlob* pBlob,
    _In_z_ LPCWSTR pFileName,
    _In_ BOOL bOverwrite)
{
    const BYTE* Cursor;
    SIZE_T Left;
    HANDLE File;
    HRESULT hr = S_OK;

    File = CreateFile2(pFileName, GENERIC_WRITE, FILE_SHARE_READ, bOverwrite ? CREATE_ALWAYS : CREATE_NEW, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    Cursor = static_cast<const BYTE*>(pBlob->GetBufferPointer());
    for (Left = pBlob->GetBufferSize(); Left != 0;)
    {
        DWORD Chunk = Left > MAXDWORD ? MAXDWORD : (DWORD)Left;
        DWORD Written = 0;

        if (!WriteFile(File, Cursor, Chunk, &Written, nullptr))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            break;
        }
        if (Written < Chunk)
        {
            hr = E_FAIL;
            break;
        }
        Cursor += Written;
        Left -= Written;
    }

    CloseHandle(File);
    return hr;
}
