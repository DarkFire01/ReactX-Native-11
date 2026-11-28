/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Blob part extraction, replacement, stripping and file helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* Chunks a D3D_BLOB_PART maps to and whether the result is wrapped in a container */
struct HC_PART_MAP
{
    UINT Tags[3];
    UINT TagCount;
    BOOL Wrapped;
};

static BOOL
HcMapPart(
    _In_ D3D_BLOB_PART Part,
    _Out_ HC_PART_MAP* Map)
{
    memset(Map, 0, sizeof(*Map));
    Map->TagCount = 1;
    Map->Wrapped = FALSE;

    switch (Part)
    {
        case D3D_BLOB_INPUT_SIGNATURE_BLOB:
            Map->Tags[0] = HC_TAG_ISGN;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_OUTPUT_SIGNATURE_BLOB:
            Map->Tags[0] = HC_TAG_OSGN;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB:
            Map->Tags[0] = HC_TAG_ISGN;
            Map->Tags[1] = HC_TAG_OSGN;
            Map->TagCount = 2;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_PATCH_CONSTANT_SIGNATURE_BLOB:
            Map->Tags[0] = HC_TAG_PCSG;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_ALL_SIGNATURE_BLOB:
            Map->Tags[0] = HC_TAG_ISGN;
            Map->Tags[1] = HC_TAG_OSGN;
            Map->Tags[2] = HC_TAG_PCSG;
            Map->TagCount = 3;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_DEBUG_INFO:
            Map->Tags[0] = HC_TAG_SDBG;
            break;
        case D3D_BLOB_LEGACY_SHADER:
            Map->Tags[0] = HC_TAG_AON9;
            break;
        case D3D_BLOB_XNA_PREPASS_SHADER:
            Map->Tags[0] = HC_TAG_XNAP;
            break;
        case D3D_BLOB_XNA_SHADER:
            Map->Tags[0] = HC_TAG_XNAS;
            break;
        case D3D_BLOB_PDB:
            Map->Tags[0] = HC_TAG_SPDB;
            break;
        case D3D_BLOB_PRIVATE_DATA:
            Map->Tags[0] = HC_TAG_PRIV;
            break;
        case D3D_BLOB_ROOT_SIGNATURE:
            Map->Tags[0] = HC_TAG_RTS0;
            Map->Wrapped = TRUE;
            break;
        case D3D_BLOB_DEBUG_NAME:
            Map->Tags[0] = HC_TAG_ILDN;
            break;
        case D3D_BLOB_TEST_ALTERNATE_SHADER:
            Map->Tags[0] = HC_TAG_SMID;
            break;
        case D3D_BLOB_TEST_COMPILE_DETAILS:
            Map->Tags[0] = HC_TAG_SDTL;
            break;
        case D3D_BLOB_TEST_COMPILE_PERF:
            Map->Tags[0] = HC_TAG_PERF;
            break;
        case D3D_BLOB_TEST_COMPILE_REPORT:
            Map->Tags[0] = HC_TAG_CRPT;
            break;
        default:
            return FALSE;
    }

    return TRUE;
}

/* Signature chunks have newer spellings that take precedence when present */
static UINT
HcResolveSignatureTag(
    _In_ const HcContainer& Source,
    _In_ UINT Tag)
{
    if (Tag == HC_TAG_ISGN && Source.Find(HC_TAG_ISG1) != MAXUINT)
        return HC_TAG_ISG1;
    if (Tag == HC_TAG_PCSG && Source.Find(HC_TAG_PSG1) != MAXUINT)
        return HC_TAG_PSG1;
    if (Tag == HC_TAG_OSGN)
    {
        if (Source.Find(HC_TAG_OSG5) != MAXUINT)
            return HC_TAG_OSG5;
        if (Source.Find(HC_TAG_OSG1) != MAXUINT)
            return HC_TAG_OSG1;
    }

    return Tag;
}

static HRESULT
HcGetPart(
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ SIZE_T Size,
    _In_ D3D_BLOB_PART Part,
    _Out_ ID3DBlob** Result)
{
    HcContainer Source;
    HcContainerWriter Writer;
    HC_PART_MAP Map;
    HRESULT hr;
    UINT Index;

    if (Result == nullptr)
        return HC_E_INVALIDCALL;

    hr = Source.Open(Data, Size, TRUE);
    if (FAILED(hr))
        return hr;
    if (!HcMapPart(Part, &Map))
        return HC_E_INVALIDCALL;

    if (!Map.Wrapped)
    {
        Index = Source.Find(Map.Tags[0]);
        if (Index == MAXUINT)
            return E_FAIL;

        return HcCreateBlobFrom(Source.GetData(Index), Source.GetSize(Index), Result);
    }

    for (UINT Slot = 0; Slot < Map.TagCount; Slot++)
    {
        hr = Writer.AddFrom(Source, HcResolveSignatureTag(Source, Map.Tags[Slot]));
        if (FAILED(hr))
            return hr;
        if (hr == S_FALSE)
            return E_FAIL;
    }

    return Writer.ToBlob(HcHashRetailData, Result);
}

extern "C"
HRESULT
WINAPI
D3DGetBlobPart(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ D3D_BLOB_PART Part,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppPart)
{
    if (Flags != 0)
        return HC_E_INVALIDCALL;

    return HcGetPart(pSrcData, SrcDataSize, Part, ppPart);
}

extern "C"
HRESULT
WINAPI
D3DGetDebugInfo(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppDebugInfo)
{
    return HcGetPart(pSrcData, SrcDataSize, D3D_BLOB_DEBUG_INFO, ppDebugInfo);
}

extern "C"
HRESULT
WINAPI
D3DGetInputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return HcGetPart(pSrcData, SrcDataSize, D3D_BLOB_INPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

extern "C"
HRESULT
WINAPI
D3DGetOutputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return HcGetPart(pSrcData, SrcDataSize, D3D_BLOB_OUTPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

extern "C"
HRESULT
WINAPI
D3DGetInputAndOutputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return HcGetPart(pSrcData, SrcDataSize, D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

extern "C"
HRESULT
WINAPI
D3DSetBlobPart(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ D3D_BLOB_PART Part,
    _In_ UINT Flags,
    _In_reads_bytes_(PartSize) LPCVOID pPart,
    _In_ SIZE_T PartSize,
    _Out_ ID3DBlob** ppNewShader)
{
    HcContainer Source;
    HcContainerWriter Writer;
    const void* Payload = pPart;
    UINT PayloadSize;
    UINT Tag;
    HRESULT hr;

    if (Flags != 0 || pPart == nullptr || PartSize == 0 || PartSize > MAXUINT || ppNewShader == nullptr)
        return HC_E_INVALIDCALL;

    if (Part == D3D_BLOB_PRIVATE_DATA)
        Tag = HC_TAG_PRIV;
    else if (Part == D3D_BLOB_ROOT_SIGNATURE)
        Tag = HC_TAG_RTS0;
    else if (Part == D3D_BLOB_DEBUG_NAME)
        Tag = HC_TAG_ILDN;
    else
        return HC_E_INVALIDCALL;

    PayloadSize = (UINT)PartSize;
    hr = Source.Open(pSrcData, SrcDataSize, TRUE);
    if (FAILED(hr))
        return hr;

    for (UINT Index = 0; Index < Source.GetChunkCount(); Index++)
    {
        if (Source.GetTag(Index) == Tag)
            continue;

        hr = Writer.AddFrom(Source, Source.GetTag(Index));
        if (FAILED(hr))
            return hr;
    }

    /* A root signature arrives as a container of its own and only its RTS0 chunk is taken */
    if (Tag == HC_TAG_RTS0)
    {
        HcContainer Inner;
        const BYTE* Found;

        hr = Inner.Open(pPart, PartSize, TRUE);
        if (FAILED(hr))
            return hr;
        if (!Inner.Lookup(HC_TAG_RTS0, &Found, &PayloadSize))
            return E_FAIL;

        Payload = Found;
    }

    hr = Writer.Add(Tag, Payload, PayloadSize);
    if (FAILED(hr))
        return hr;

    return Writer.ToBlob(Source.GetHashRoutine(), ppNewShader);
}

/* Libraries keep their reflection chunks whatever the strip flags say */
static BOOL
HcIsLibraryContainer(
    _In_ const HcContainer& Source)
{
    UINT Index;

    if (Source.Find(HC_TAG_LIBH) != MAXUINT)
        return TRUE;

    Index = Source.Find(HC_TAG_SHEX);
    if (Index == MAXUINT)
        Index = Source.Find(HC_TAG_SHDR);
    if (Index == MAXUINT || Source.GetSize(Index) < 4)
        return FALSE;

    return HcReadUshort(Source.GetData(Index) + 2) == 0xFFF0;
}

static BOOL
HcStripsChunk(
    _In_ UINT Tag,
    _In_ UINT StripFlags,
    _In_ BOOL Library)
{
    switch (Tag)
    {
        case HC_TAG_RDEF:
        case HC_TAG_STAT:
            return !Library && (StripFlags & D3DCOMPILER_STRIP_REFLECTION_DATA);
        case HC_TAG_SDBG:
        case HC_TAG_SPDB:
        case HC_TAG_RPLY:
            return (StripFlags & D3DCOMPILER_STRIP_DEBUG_INFO) != 0;
        case HC_TAG_SDTL:
        case HC_TAG_CRPT:
        case HC_TAG_SMID:
        case HC_TAG_PERF:
            return (StripFlags & D3DCOMPILER_STRIP_TEST_BLOBS) != 0;
        case HC_TAG_PRIV:
            return (StripFlags & D3DCOMPILER_STRIP_PRIVATE_DATA) != 0;
        case HC_TAG_RTS0:
            return (StripFlags & D3DCOMPILER_STRIP_ROOT_SIGNATURE) != 0;
        default:
            return FALSE;
    }
}

extern "C"
HRESULT
WINAPI
D3DStripShader(
    _In_reads_bytes_(BytecodeLength) LPCVOID pShaderBytecode,
    _In_ SIZE_T BytecodeLength,
    _In_ UINT uStripFlags,
    _Out_ ID3DBlob** ppStrippedBlob)
{
    HcContainer Source;
    HcContainerWriter Writer;
    BOOL Library;
    HRESULT hr;

    if (ppStrippedBlob == nullptr)
        return E_FAIL;

    hr = Source.Open(pShaderBytecode, BytecodeLength, TRUE);
    if (FAILED(hr))
        return hr;

    Library = HcIsLibraryContainer(Source);
    for (UINT Index = 0; Index < Source.GetChunkCount(); Index++)
    {
        UINT Tag = Source.GetTag(Index);

        if (HcStripsChunk(Tag, uStripFlags, Library))
            continue;

        hr = Writer.Add(Tag, Source.GetData(Index), Source.GetSize(Index));
        if (FAILED(hr))
            return hr;
    }

    return Writer.ToBlob(Source.GetHashRoutine(), ppStrippedBlob);
}

static HRESULT
HcLastErrorResult(VOID)
{
    DWORD Error = GetLastError();

    return (LONG)Error > 0 ? HRESULT_FROM_WIN32(Error) : (HRESULT)Error;
}

extern "C"
HRESULT
WINAPI
D3DReadFileToBlob(
    _In_ LPCWSTR pFileName,
    _Out_ ID3DBlob** ppContents)
{
    HANDLE File;
    LARGE_INTEGER Length;
    HcBlob* Contents = nullptr;
    HRESULT hr = S_OK;
    BYTE* Cursor;
    UINT64 Remaining;

    File = CreateFile2(pFileName, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return HcLastErrorResult();

    Length.QuadPart = 0;
    if (!GetFileSizeEx(File, &Length))
        hr = HcLastErrorResult();

    if (SUCCEEDED(hr))
        hr = HcBlob::Create((SIZE_T)Length.QuadPart, &Contents);

    if (SUCCEEDED(hr))
    {
        Cursor = static_cast<BYTE*>(Contents->GetBufferPointer());
        Remaining = (UINT64)Length.QuadPart;
        while (Remaining != 0)
        {
            DWORD Wanted = Remaining > MAXDWORD ? MAXDWORD : (DWORD)Remaining;
            DWORD Got = 0;

            if (!ReadFile(File, Cursor, Wanted, &Got, nullptr))
            {
                hr = HcLastErrorResult();
                if (FAILED(hr))
                    break;
            }

            if (Got < Wanted)
            {
                hr = E_FAIL;
                break;
            }

            Cursor += Got;
            Remaining -= Got;
        }
    }

    CloseHandle(File);
    if (SUCCEEDED(hr))
    {
        *ppContents = Contents;
        return S_OK;
    }

    if (Contents != nullptr)
        Contents->Release();
    return hr;
}

extern "C"
HRESULT
WINAPI
D3DWriteBlobToFile(
    _In_ ID3DBlob* pBlob,
    _In_ LPCWSTR pFileName,
    _In_ BOOL bOverwrite)
{
    HANDLE File;
    const BYTE* Cursor;
    SIZE_T Remaining;
    HRESULT hr = S_OK;

    /* Disposition is CREATE_NEW plus the flag, so only FALSE and TRUE make sense */
    File = CreateFile2(pFileName, GENERIC_WRITE, FILE_SHARE_READ, (DWORD)bOverwrite + 1, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return HcLastErrorResult();

    Cursor = static_cast<const BYTE*>(pBlob->GetBufferPointer());
    Remaining = pBlob->GetBufferSize();
    while (Remaining != 0)
    {
        DWORD Wanted = Remaining > MAXDWORD ? MAXDWORD : (DWORD)Remaining;
        DWORD Put = 0;

        if (!WriteFile(File, Cursor, Wanted, &Put, nullptr))
        {
            hr = HcLastErrorResult();
            if (FAILED(hr))
                break;
        }

        if (Put < Wanted)
        {
            hr = E_FAIL;
            break;
        }

        Cursor += Put;
        Remaining -= Put;
    }

    CloseHandle(File);
    return hr;
}
