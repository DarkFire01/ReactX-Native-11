/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations for the d3dcompiler_47 implementation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <objbase.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <d3d12shader.h>
#include <d3d10effect.h>

#include <new>
#include <vector>
#include <string>
#include <algorithm>

#include "version.hpp"

/* Returned for bad arguments and malformed input, like D3DERR_INVALIDCALL */
#define HC_E_INVALIDCALL ((HRESULT)0x8876086CL)

#define HC_FOURCC(a, b, c, d) ((UINT)(a) | ((UINT)(b) << 8) | ((UINT)(c) << 16) | ((UINT)(d) << 24))

/* Container chunk tags */
#define HC_TAG_DXBC HC_FOURCC('D', 'X', 'B', 'C')
#define HC_TAG_RDEF HC_FOURCC('R', 'D', 'E', 'F')
#define HC_TAG_ISGN HC_FOURCC('I', 'S', 'G', 'N')
#define HC_TAG_ISG1 HC_FOURCC('I', 'S', 'G', '1')
#define HC_TAG_OSGN HC_FOURCC('O', 'S', 'G', 'N')
#define HC_TAG_OSG1 HC_FOURCC('O', 'S', 'G', '1')
#define HC_TAG_OSG5 HC_FOURCC('O', 'S', 'G', '5')
#define HC_TAG_PCSG HC_FOURCC('P', 'C', 'S', 'G')
#define HC_TAG_PSG1 HC_FOURCC('P', 'S', 'G', '1')
#define HC_TAG_SHDR HC_FOURCC('S', 'H', 'D', 'R')
#define HC_TAG_SHEX HC_FOURCC('S', 'H', 'E', 'X')
#define HC_TAG_STAT HC_FOURCC('S', 'T', 'A', 'T')
#define HC_TAG_SFI0 HC_FOURCC('S', 'F', 'I', '0')
#define HC_TAG_IFCE HC_FOURCC('I', 'F', 'C', 'E')
#define HC_TAG_LIBF HC_FOURCC('L', 'I', 'B', 'F')
#define HC_TAG_LIBH HC_FOURCC('L', 'I', 'B', 'H')
#define HC_TAG_LFS0 HC_FOURCC('L', 'F', 'S', '0')
#define HC_TAG_SDBG HC_FOURCC('S', 'D', 'B', 'G')
#define HC_TAG_SPDB HC_FOURCC('S', 'P', 'D', 'B')
#define HC_TAG_AON9 HC_FOURCC('A', 'o', 'n', '9')
#define HC_TAG_XNAP HC_FOURCC('X', 'N', 'A', 'P')
#define HC_TAG_XNAS HC_FOURCC('X', 'N', 'A', 'S')
#define HC_TAG_PRIV HC_FOURCC('P', 'R', 'I', 'V')
#define HC_TAG_RTS0 HC_FOURCC('R', 'T', 'S', '0')
#define HC_TAG_ILDN HC_FOURCC('I', 'L', 'D', 'N')
#define HC_TAG_SMID HC_FOURCC('S', 'M', 'I', 'D')
#define HC_TAG_SDTL HC_FOURCC('S', 'D', 'T', 'L')
#define HC_TAG_PERF HC_FOURCC('P', 'E', 'R', 'F')
#define HC_TAG_CRPT HC_FOURCC('C', 'R', 'P', 'T')
#define HC_TAG_RPLY HC_FOURCC('R', 'P', 'L', 'Y')
#define HC_TAG_FX10 HC_FOURCC('F', 'X', '1', '0')

/* Checksum flavors a container can be signed with */
enum HC_HASH_KIND
{
    HcHashRetail,
    HcHashDebug,
};

typedef VOID (*HC_HASH_ROUTINE)(_In_reads_bytes_(Size) const BYTE* Data, _In_ UINT Size, _Out_writes_bytes_(16) BYTE* Digest);

VOID
HcHashRetailData(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest);

VOID
HcHashDebugData(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest);

/* Plain RFC 1321 digest */
VOID
HcHashMd5(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest);

/* ID3DBlob backed by a heap buffer */
class HcBlob final : public ID3DBlob
{
public:
    static HRESULT Create(_In_ SIZE_T Size, _Outptr_ HcBlob** Blob);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP_(LPVOID) GetBufferPointer(VOID) override;
    STDMETHODIMP_(SIZE_T) GetBufferSize(VOID) override;

private:
    HcBlob(VOID) = default;
    ~HcBlob(VOID);

    LONG RefCount = 1;
    BYTE* Data = nullptr;
    SIZE_T Size = 0;
};

HRESULT
HcCreateBlobFrom(
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob);

/* Read only view of a DXBC container */
class HcContainer
{
public:
    HRESULT Open(_In_reads_bytes_opt_(Size) const void* Data, _In_ SIZE_T Size, _In_ BOOL RequireContainer);

    BOOL IsContainer(VOID) const { return Base != nullptr; }
    UINT GetChunkCount(VOID) const;
    UINT Find(_In_ UINT Tag, _In_ UINT Start = 0) const;
    UINT GetTag(_In_ UINT Index) const;
    UINT GetSize(_In_ UINT Index) const;
    const BYTE* GetData(_In_ UINT Index) const;
    BOOL Lookup(_In_ UINT Tag, _Out_ const BYTE** Data, _Out_ UINT* Size) const;
    HC_HASH_ROUTINE GetHashRoutine(VOID) const { return HashRoutine; }
    UINT GetTotalSize(VOID) const { return TotalSize; }
    const BYTE* GetBase(VOID) const { return Base; }

private:
    const BYTE* Base = nullptr;
    UINT TotalSize = 0;
    HC_HASH_ROUTINE HashRoutine = HcHashRetailData;
};

/* Checks the container layout and returns TRUE when it is well formed */
BOOL
HcCheckContainerLayout(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size);

/* Collects chunks and writes a signed container */
class HcContainerWriter
{
public:
    HcContainerWriter(VOID) = default;
    HcContainerWriter(const HcContainerWriter&) = delete;
    HcContainerWriter& operator=(const HcContainerWriter&) = delete;

    HRESULT Add(_In_ UINT Tag, _In_reads_bytes_opt_(Size) const void* Data, _In_ UINT Size);
    HRESULT AddFrom(_In_ const HcContainer& Source, _In_ UINT Tag);
    UINT GetTotalSize(VOID) const { return TotalSize; }
    VOID Write(_Out_writes_bytes_(GetTotalSize()) BYTE* Output, _In_ HC_HASH_ROUTINE Hash) const;
    HRESULT ToBlob(_In_ HC_HASH_ROUTINE Hash, _Outptr_ ID3DBlob** Blob) const;

private:
    struct HC_PENDING_CHUNK
    {
        UINT Tag;
        std::vector<BYTE> Bytes;
    };

    std::vector<HC_PENDING_CHUNK> Chunks;
    UINT TotalSize = 32;
};

/* Little endian helpers for parsing untrusted buffers */
static inline UINT
HcReadUint(
    _In_reads_bytes_(4) const BYTE* Data)
{
    UINT Value;

    memcpy(&Value, Data, sizeof(Value));
    return Value;
}

static inline USHORT
HcReadUshort(
    _In_reads_bytes_(2) const BYTE* Data)
{
    USHORT Value;

    memcpy(&Value, Data, sizeof(Value));
    return Value;
}
