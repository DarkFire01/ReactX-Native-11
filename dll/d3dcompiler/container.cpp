/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DXBC container reading and writing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* Header: tag, 16 byte digest, major and minor version, total size, chunk count */
#define HC_HEADER_SIZE 32
#define HC_DIGEST_OFFSET 4
#define HC_SIGNED_OFFSET 20
#define HC_MAX_CONTAINER 0x80000000u

BOOL
HcCheckContainerLayout(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size)
{
    UINT64 Expected;
    UINT Count;

    if (Data == nullptr || Size < HC_HEADER_SIZE || Size > MAXUINT)
        return FALSE;
    if (HcReadUint(Data) != HC_TAG_DXBC || HcReadUint(Data + 24) != Size)
        return FALSE;
    if (HcReadUshort(Data + 20) != 1 || HcReadUshort(Data + 22) != 0)
        return FALSE;

    Count = HcReadUint(Data + 28);
    Expected = HC_HEADER_SIZE + 4ull * Count;
    if (Expected - 1 > Size)
        return FALSE;

    /* Chunks follow the offset table back to back; the last one may claim a byte past the end */
    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT64 Offset = HcReadUint(Data + HC_HEADER_SIZE + 4 * Index);
        UINT64 Length;

        if (Offset != Expected || Offset + 8 > Size)
            return FALSE;

        Length = HcReadUint(Data + Offset + 4);
        if (Offset + 7 + Length > Size)
            return FALSE;

        Expected = Offset + 8 + Length;
    }

    return TRUE;
}

/* TRUE when the digest is the 0x01 fill that stands for an unsigned container */
static BOOL
HcIsUnsignedDigest(
    _In_reads_bytes_(16) const BYTE* Digest)
{
    for (UINT Index = 0; Index < 16; Index++)
    {
        if (Digest[Index] != 0x01)
            return FALSE;
    }

    return TRUE;
}

static BOOL
HcDigestMatches(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _In_ HC_HASH_ROUTINE Routine)
{
    BYTE Digest[16];

    Routine(Data + HC_SIGNED_OFFSET, Size - HC_SIGNED_OFFSET, Digest);
    return memcmp(Digest, Data + HC_DIGEST_OFFSET, sizeof(Digest)) == 0;
}

HRESULT
HcContainer::Open(
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ SIZE_T Size,
    _In_ BOOL RequireContainer)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Data);

    Base = nullptr;
    TotalSize = 0;
    HashRoutine = HcHashRetailData;

    if (Bytes == nullptr || Size > MAXUINT)
        return HC_E_INVALIDCALL;
    if (RequireContainer && (Size < HC_HEADER_SIZE || Size > HC_MAX_CONTAINER))
        return HC_E_INVALIDCALL;

    if (!HcCheckContainerLayout(Bytes, Size))
        return RequireContainer ? HC_E_INVALIDCALL : S_OK;

    if (HcIsUnsignedDigest(Bytes + HC_DIGEST_OFFSET) || HcDigestMatches(Bytes, (UINT)Size, HcHashRetailData))
        HashRoutine = HcHashRetailData;
    else if (HcDigestMatches(Bytes, (UINT)Size, HcHashDebugData))
        HashRoutine = HcHashDebugData;
    else
        return E_FAIL;

    Base = Bytes;
    TotalSize = (UINT)Size;
    return S_OK;
}

UINT
HcContainer::GetChunkCount(VOID) const
{
    return Base ? HcReadUint(Base + 28) : 0;
}

UINT
HcContainer::Find(
    _In_ UINT Tag,
    _In_ UINT Start) const
{
    for (UINT Index = Start; Index < GetChunkCount(); Index++)
    {
        if (GetTag(Index) == Tag)
            return Index;
    }

    return MAXUINT;
}

UINT
HcContainer::GetTag(
    _In_ UINT Index) const
{
    if (Index >= GetChunkCount())
        return 0;

    return HcReadUint(Base + HcReadUint(Base + HC_HEADER_SIZE + 4 * Index));
}

UINT
HcContainer::GetSize(
    _In_ UINT Index) const
{
    if (Index >= GetChunkCount())
        return 0;

    return HcReadUint(Base + HcReadUint(Base + HC_HEADER_SIZE + 4 * Index) + 4);
}

const BYTE*
HcContainer::GetData(
    _In_ UINT Index) const
{
    if (Index >= GetChunkCount())
        return nullptr;

    return Base + HcReadUint(Base + HC_HEADER_SIZE + 4 * Index) + 8;
}

BOOL
HcContainer::Lookup(
    _In_ UINT Tag,
    _Out_ const BYTE** Data,
    _Out_ UINT* Size) const
{
    UINT Index = Find(Tag);

    *Data = nullptr;
    *Size = 0;
    if (Index == MAXUINT)
        return FALSE;

    *Data = GetData(Index);
    *Size = GetSize(Index);
    return TRUE;
}

HRESULT
HcContainerWriter::Add(
    _In_ UINT Tag,
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ UINT Size)
{
    UINT64 Grown = (UINT64)TotalSize + Size + 12;
    HC_PENDING_CHUNK Chunk;

    if (Size != 0 && Data == nullptr)
        return E_FAIL;
    if (Grown > HC_MAX_CONTAINER)
        return E_FAIL;

    Chunk.Tag = Tag;
    if (Size != 0)
        Chunk.Bytes.assign(static_cast<const BYTE*>(Data), static_cast<const BYTE*>(Data) + Size);

    Chunks.push_back(std::move(Chunk));
    TotalSize = (UINT)Grown;
    return S_OK;
}

HRESULT
HcContainerWriter::AddFrom(
    _In_ const HcContainer& Source,
    _In_ UINT Tag)
{
    UINT Index = Source.Find(Tag);

    if (Index == MAXUINT)
        return S_FALSE;

    return Add(Tag, Source.GetData(Index), Source.GetSize(Index));
}

VOID
HcContainerWriter::Write(
    _Out_writes_bytes_(GetTotalSize()) BYTE* Output,
    _In_ HC_HASH_ROUTINE Hash) const
{
    UINT Count = (UINT)Chunks.size();
    UINT Cursor = HC_HEADER_SIZE + 4 * Count;
    UINT Major = 1;

    memset(Output, 0, HC_HEADER_SIZE);
    for (UINT Index = 0; Index < Count; Index++)
    {
        const HC_PENDING_CHUNK& Chunk = Chunks[Index];
        UINT Length = (UINT)Chunk.Bytes.size();

        memcpy(Output + HC_HEADER_SIZE + 4 * Index, &Cursor, sizeof(Cursor));
        memcpy(Output + Cursor, &Chunk.Tag, sizeof(Chunk.Tag));
        memcpy(Output + Cursor + 4, &Length, sizeof(Length));
        if (Length != 0)
            memcpy(Output + Cursor + 8, Chunk.Bytes.data(), Length);
        Cursor += 8 + Length;
    }

    memcpy(Output, "DXBC", 4);
    memcpy(Output + 20, &Major, sizeof(Major));
    memcpy(Output + 24, &TotalSize, sizeof(TotalSize));
    memcpy(Output + 28, &Count, sizeof(Count));
    Hash(Output + HC_SIGNED_OFFSET, TotalSize - HC_SIGNED_OFFSET, Output + HC_DIGEST_OFFSET);
}

HRESULT
HcContainerWriter::ToBlob(
    _In_ HC_HASH_ROUTINE Hash,
    _Outptr_ ID3DBlob** Blob) const
{
    HcBlob* Created;
    HRESULT hr;

    hr = HcBlob::Create(TotalSize, &Created);
    if (FAILED(hr))
        return hr;

    Write(static_cast<BYTE*>(Created->GetBufferPointer()), Hash);
    *Blob = Created;
    return S_OK;
}
