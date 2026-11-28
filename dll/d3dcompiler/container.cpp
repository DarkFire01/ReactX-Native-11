/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DXBC containers: blobs, parts, stripping and signatures
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "d3dcompiler.hpp"

/* Container header, the layout every DXBC file starts with */
typedef struct _DC_CONTAINER_HEADER
{
    UINT Magic;
    BYTE Checksum[16];
    USHORT MajorVersion;
    USHORT MinorVersion;
    UINT TotalSize;
    UINT ChunkCount;
} DC_CONTAINER_HEADER;

static
UINT
DcReadUint(
    _In_reads_bytes_(4) const BYTE* Data)
{
    UINT Value;

    memcpy(&Value, Data, sizeof(Value));
    return Value;
}

HRESULT
DcCreateBlob(
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob)
{
    RxBlob* NewBlob;
    HRESULT hr;

    hr = RxBlob::Create(Size, &NewBlob);
    *Blob = NewBlob;
    return hr;
}

HRESULT
DcCopyToBlob(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob)
{
    HRESULT hr;

    hr = DcCreateBlob(Size, Blob);
    if (SUCCEEDED(hr) && Size)
        memcpy((*Blob)->GetBufferPointer(), Data, Size);
    return hr;
}

/* Checks the container layout and its checksum, then lists its chunks */
HRESULT
DcParseContainer(
    _In_reads_bytes_opt_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _Out_ PDC_CONTAINER Container)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Data);
    DC_CONTAINER_HEADER Header;
    BYTE Checksum[16];
    UINT Index;

    Container->Count = 0;
    if (Data == nullptr || Size < sizeof(Header) || Size > 0x7FFFFFFF)
        return DC_INVALID_CALL;

    memcpy(&Header, Bytes, sizeof(Header));
    if (Header.Magic != DC_TAG_DXBC || Header.MajorVersion != 1 || Header.TotalSize < sizeof(Header) ||
        Header.TotalSize > Size || Header.ChunkCount > DC_MAX_CHUNKS ||
        sizeof(Header) + (SIZE_T)Header.ChunkCount * 4 > Header.TotalSize)
    {
        return DC_INVALID_CALL;
    }

    for (Index = 0; Index < Header.ChunkCount; Index++)
    {
        UINT Offset = DcReadUint(Bytes + sizeof(Header) + Index * 4);
        UINT ChunkSize;

        if ((SIZE_T)Offset + 8 > Header.TotalSize)
            return DC_INVALID_CALL;
        ChunkSize = DcReadUint(Bytes + Offset + 4);
        if ((SIZE_T)Offset + 8 + ChunkSize > Header.TotalSize)
            return DC_INVALID_CALL;

        Container->Chunks[Index].Tag = DcReadUint(Bytes + Offset);
        Container->Chunks[Index].Size = ChunkSize;
        Container->Chunks[Index].Data = Bytes + Offset + 8;
    }

    RxDxbcHash(Bytes + 20, Header.TotalSize - 20, Checksum);
    if (memcmp(Checksum, Header.Checksum, sizeof(Checksum)) != 0)
        return E_FAIL;

    Container->Count = Header.ChunkCount;
    return S_OK;
}

const DC_CHUNK*
DcFindChunk(
    _In_ const DC_CONTAINER* Container,
    _In_ UINT Tag)
{
    for (UINT Index = 0; Index < Container->Count; Index++)
    {
        if (Container->Chunks[Index].Tag == Tag)
            return &Container->Chunks[Index];
    }

    return nullptr;
}

/* Lays the chunks out back to back after the offset table and signs the result */
HRESULT
DcBuildContainer(
    _In_reads_(Count) const DC_CHUNK* Chunks,
    _In_ UINT Count,
    _Outptr_ ID3DBlob** Blob)
{
    DC_CONTAINER_HEADER Header = {};
    SIZE_T Total = sizeof(Header);
    BYTE* Out;
    UINT Offset;
    HRESULT hr;

    *Blob = nullptr;
    for (UINT Index = 0; Index < Count; Index++)
        Total += 12 + (SIZE_T)Chunks[Index].Size;
    if (Total > 0x80000000)
        return E_FAIL;

    hr = DcCreateBlob(Total, Blob);
    if (FAILED(hr))
        return hr;

    Out = static_cast<BYTE*>((*Blob)->GetBufferPointer());
    Header.Magic = DC_TAG_DXBC;
    Header.MajorVersion = 1;
    Header.TotalSize = (UINT)Total;
    Header.ChunkCount = Count;
    memcpy(Out, &Header, sizeof(Header));

    Offset = (UINT)(sizeof(Header) + Count * 4);
    for (UINT Index = 0; Index < Count; Index++)
    {
        memcpy(Out + sizeof(Header) + Index * 4, &Offset, sizeof(Offset));
        memcpy(Out + Offset, &Chunks[Index].Tag, 4);
        memcpy(Out + Offset + 4, &Chunks[Index].Size, 4);
        if (Chunks[Index].Size)
            memcpy(Out + Offset + 8, Chunks[Index].Data, Chunks[Index].Size);
        Offset += 8 + Chunks[Index].Size;
    }

    RxDxbcHash(Out + 20, (UINT)Total - 20, Out + 4);
    return S_OK;
}

/* The chunk that stands for Tag in this container, following the newer signature layouts */
static
const DC_CHUNK*
DcFindSignature(
    _In_ const DC_CONTAINER* Container,
    _In_ UINT Tag)
{
    const DC_CHUNK* Chunk = nullptr;

    if (Tag == DC_TAG_ISGN)
        Chunk = DcFindChunk(Container, DC_TAG_ISG1);
    else if (Tag == DC_TAG_OSGN)
    {
        Chunk = DcFindChunk(Container, DC_TAG_OSG5);
        if (Chunk == nullptr)
            Chunk = DcFindChunk(Container, DC_TAG_OSG1);
    }
    else if (Tag == DC_TAG_PCSG)
        Chunk = DcFindChunk(Container, DC_TAG_PSG1);

    return Chunk ? Chunk : DcFindChunk(Container, Tag);
}

static
HRESULT
DcGetPart(
    _In_reads_bytes_opt_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _In_ D3D_BLOB_PART Part,
    _Outptr_ ID3DBlob** Out)
{
    static const UINT InputAndOutput[] = { DC_TAG_ISGN, DC_TAG_OSGN };
    static const UINT AllSignatures[] = { DC_TAG_ISGN, DC_TAG_OSGN, DC_TAG_PCSG };
    DC_CONTAINER Container;
    DC_CHUNK Picked[3];
    const UINT* Tags = nullptr;
    UINT TagCount = 1;
    UINT Single = 0;
    BOOL Raw = TRUE;
    HRESULT hr;

    if (Out == nullptr)
        return DC_INVALID_CALL;

    hr = DcParseContainer(Data, Size, &Container);
    if (FAILED(hr))
        return hr;

    switch (Part)
    {
        case D3D_BLOB_INPUT_SIGNATURE_BLOB:
            Single = DC_TAG_ISGN;
            Raw = FALSE;
            break;
        case D3D_BLOB_OUTPUT_SIGNATURE_BLOB:
            Single = DC_TAG_OSGN;
            Raw = FALSE;
            break;
        case D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB:
            Tags = InputAndOutput;
            TagCount = 2;
            Raw = FALSE;
            break;
        case D3D_BLOB_PATCH_CONSTANT_SIGNATURE_BLOB:
            Single = DC_TAG_PCSG;
            Raw = FALSE;
            break;
        case D3D_BLOB_ALL_SIGNATURE_BLOB:
            Tags = AllSignatures;
            TagCount = 3;
            Raw = FALSE;
            break;
        case D3D_BLOB_ROOT_SIGNATURE:
            Single = DC_TAG_RTS0;
            Raw = FALSE;
            break;
        case D3D_BLOB_DEBUG_INFO:
            Single = DC_TAG_SDBG;
            break;
        case D3D_BLOB_LEGACY_SHADER:
            Single = DC_TAG_AON9;
            break;
        case D3D_BLOB_XNA_PREPASS_SHADER:
            Single = DC_TAG_XNAP;
            break;
        case D3D_BLOB_XNA_SHADER:
            Single = DC_TAG_XNAS;
            break;
        case D3D_BLOB_PDB:
            Single = DC_TAG_SPDB;
            break;
        case D3D_BLOB_PRIVATE_DATA:
            Single = DC_TAG_PRIV;
            break;
        case D3D_BLOB_DEBUG_NAME:
            Single = DC_TAG_ILDN;
            break;
        case D3D_BLOB_TEST_ALTERNATE_SHADER:
            Single = DC_TAG_SMID;
            break;
        case D3D_BLOB_TEST_COMPILE_DETAILS:
            Single = DC_TAG_SDTL;
            break;
        case D3D_BLOB_TEST_COMPILE_PERF:
            Single = DC_TAG_PERF;
            break;
        case D3D_BLOB_TEST_COMPILE_REPORT:
            Single = DC_TAG_CRPT;
            break;
        default:
            return DC_INVALID_CALL;
    }

    if (Tags == nullptr)
        Tags = &Single;

    /* Raw parts hand back the chunk contents, the rest a container of their own */
    if (Raw)
    {
        const DC_CHUNK* Chunk = DcFindChunk(&Container, Single);

        if (Chunk == nullptr)
            return E_FAIL;
        return DcCopyToBlob(Chunk->Data, Chunk->Size, Out);
    }

    for (UINT Index = 0; Index < TagCount; Index++)
    {
        const DC_CHUNK* Chunk = DcFindSignature(&Container, Tags[Index]);

        if (Chunk == nullptr)
            return E_FAIL;
        Picked[Index] = *Chunk;
    }

    return DcBuildContainer(Picked, TagCount, Out);
}

HRESULT
WINAPI
D3DCreateBlob(
    _In_ SIZE_T Size,
    _Out_ ID3DBlob** ppBlob)
{
    if (ppBlob == nullptr)
        return DC_INVALID_CALL;

    return DcCreateBlob(Size, ppBlob);
}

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
        return DC_INVALID_CALL;

    return DcGetPart(pSrcData, SrcDataSize, Part, ppPart);
}

HRESULT
WINAPI
D3DGetDebugInfo(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppDebugInfo)
{
    return DcGetPart(pSrcData, SrcDataSize, D3D_BLOB_DEBUG_INFO, ppDebugInfo);
}

HRESULT
WINAPI
D3DGetInputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return DcGetPart(pSrcData, SrcDataSize, D3D_BLOB_INPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

HRESULT
WINAPI
D3DGetOutputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return DcGetPart(pSrcData, SrcDataSize, D3D_BLOB_OUTPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

HRESULT
WINAPI
D3DGetInputAndOutputSignatureBlob(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _Out_ ID3DBlob** ppSignatureBlob)
{
    return DcGetPart(pSrcData, SrcDataSize, D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB, ppSignatureBlob);
}

/* A library keeps its reflection data whatever the flags say */
static
BOOL
DcIsLibrary(
    _In_ const DC_CONTAINER* Container)
{
    const DC_CHUNK* Program;
    USHORT Type;

    if (DcFindChunk(Container, DC_TAG_LIBH))
        return TRUE;

    Program = DcFindChunk(Container, DC_TAG_SHEX);
    if (Program == nullptr)
        Program = DcFindChunk(Container, DC_TAG_SHDR);
    if (Program == nullptr || Program->Size < 4)
        return FALSE;

    memcpy(&Type, Program->Data + 2, sizeof(Type));
    return Type == 0xFFF0;
}

HRESULT
WINAPI
D3DStripShader(
    _In_reads_bytes_(BytecodeLength) LPCVOID pShaderBytecode,
    _In_ SIZE_T BytecodeLength,
    _In_ UINT uStripFlags,
    _Out_ ID3DBlob** ppStrippedBlob)
{
    DC_CONTAINER Container;
    DC_CHUNK Kept[DC_MAX_CHUNKS];
    UINT KeptCount = 0;
    BOOL Library;
    HRESULT hr;

    if (ppStrippedBlob == nullptr)
        return E_FAIL;

    hr = DcParseContainer(pShaderBytecode, BytecodeLength, &Container);
    if (FAILED(hr))
        return hr;

    Library = DcIsLibrary(&Container);
    for (UINT Index = 0; Index < Container.Count; Index++)
    {
        const DC_CHUNK* Chunk = &Container.Chunks[Index];
        UINT Flag = 0;

        switch (Chunk->Tag)
        {
            case DC_TAG_RDEF:
            case DC_TAG_STAT:
                Flag = Library ? 0 : D3DCOMPILER_STRIP_REFLECTION_DATA;
                break;
            case DC_TAG_SDBG:
            case DC_TAG_SPDB:
            case DC_TAG_RPLY:
                Flag = D3DCOMPILER_STRIP_DEBUG_INFO;
                break;
            case DC_TAG_SMID:
            case DC_TAG_SDTL:
            case DC_TAG_PERF:
            case DC_TAG_CRPT:
                Flag = D3DCOMPILER_STRIP_TEST_BLOBS;
                break;
            case DC_TAG_PRIV:
                Flag = D3DCOMPILER_STRIP_PRIVATE_DATA;
                break;
            case DC_TAG_RTS0:
                Flag = D3DCOMPILER_STRIP_ROOT_SIGNATURE;
                break;
        }

        if ((uStripFlags & Flag) == 0)
            Kept[KeptCount++] = *Chunk;
    }

    return DcBuildContainer(Kept, KeptCount, ppStrippedBlob);
}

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
    DC_CONTAINER Container;
    DC_CHUNK Chunks[DC_MAX_CHUNKS + 1];
    DC_CHUNK Added;
    UINT Count = 0;
    HRESULT hr;

    if (Flags != 0 || pPart == nullptr || PartSize == 0 || PartSize > 0xFFFFFFFF || ppNewShader == nullptr)
        return DC_INVALID_CALL;

    Added.Data = static_cast<const BYTE*>(pPart);
    Added.Size = (UINT)PartSize;
    if (Part == D3D_BLOB_PRIVATE_DATA)
        Added.Tag = DC_TAG_PRIV;
    else if (Part == D3D_BLOB_ROOT_SIGNATURE)
        Added.Tag = DC_TAG_RTS0;
    else if (Part == D3D_BLOB_DEBUG_NAME)
        Added.Tag = DC_TAG_ILDN;
    else
        return DC_INVALID_CALL;

    hr = DcParseContainer(pSrcData, SrcDataSize, &Container);
    if (FAILED(hr))
        return hr;

    for (UINT Index = 0; Index < Container.Count; Index++)
    {
        if (Container.Chunks[Index].Tag != Added.Tag)
            Chunks[Count++] = Container.Chunks[Index];
    }

    /* A root signature comes in as a container of its own and only its RTS0 chunk goes over */
    if (Added.Tag == DC_TAG_RTS0)
    {
        DC_CONTAINER Signature;
        const DC_CHUNK* Root;

        hr = DcParseContainer(pPart, PartSize, &Signature);
        if (FAILED(hr))
            return hr;
        Root = DcFindChunk(&Signature, DC_TAG_RTS0);
        if (Root == nullptr)
            return E_FAIL;
        Added = *Root;
    }

    Chunks[Count++] = Added;
    return DcBuildContainer(Chunks, Count, ppNewShader);
}
