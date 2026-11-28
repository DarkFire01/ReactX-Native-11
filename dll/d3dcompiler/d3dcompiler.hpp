/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of the d3dcompiler exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <d3d12shader.h>
#include <d3d11shadertracing.h>

#include <new>

#include "trace.hpp"
#include "blob.hpp"
#include "dxbchash.hpp"

extern "C"
{
#include <vkd3d_shader.h>
}

/* What the Windows compiler returns for a bad argument or a part it does not know */
#define DC_INVALID_CALL             ((HRESULT)0x8876086CL)

/* Returned when D3DCOMPILE_WARNINGS_ARE_ERRORS turns a warning into a failure */
#define DC_WARNING_AS_ERROR         ((HRESULT)0x88760B59L)

/* Which d3dcompiler this build stands in for, 43 or 47 */
#ifndef DC_COMPILER_VERSION
#define DC_COMPILER_VERSION         47
#endif

#define DC_FOURCC(a, b, c, d)       ((UINT)(a) | ((UINT)(b) << 8) | ((UINT)(c) << 16) | ((UINT)(d) << 24))

#define DC_TAG_DXBC                 DC_FOURCC('D', 'X', 'B', 'C')
#define DC_TAG_RDEF                 DC_FOURCC('R', 'D', 'E', 'F')
#define DC_TAG_ISGN                 DC_FOURCC('I', 'S', 'G', 'N')
#define DC_TAG_ISG1                 DC_FOURCC('I', 'S', 'G', '1')
#define DC_TAG_OSGN                 DC_FOURCC('O', 'S', 'G', 'N')
#define DC_TAG_OSG5                 DC_FOURCC('O', 'S', 'G', '5')
#define DC_TAG_OSG1                 DC_FOURCC('O', 'S', 'G', '1')
#define DC_TAG_PCSG                 DC_FOURCC('P', 'C', 'S', 'G')
#define DC_TAG_PSG1                 DC_FOURCC('P', 'S', 'G', '1')
#define DC_TAG_SHDR                 DC_FOURCC('S', 'H', 'D', 'R')
#define DC_TAG_SHEX                 DC_FOURCC('S', 'H', 'E', 'X')
#define DC_TAG_STAT                 DC_FOURCC('S', 'T', 'A', 'T')
#define DC_TAG_SFI0                 DC_FOURCC('S', 'F', 'I', '0')
#define DC_TAG_SDBG                 DC_FOURCC('S', 'D', 'B', 'G')
#define DC_TAG_SPDB                 DC_FOURCC('S', 'P', 'D', 'B')
#define DC_TAG_RPLY                 DC_FOURCC('R', 'P', 'L', 'Y')
#define DC_TAG_PRIV                 DC_FOURCC('P', 'R', 'I', 'V')
#define DC_TAG_RTS0                 DC_FOURCC('R', 'T', 'S', '0')
#define DC_TAG_ILDN                 DC_FOURCC('I', 'L', 'D', 'N')
#define DC_TAG_AON9                 DC_FOURCC('A', 'o', 'n', '9')
#define DC_TAG_XNAP                 DC_FOURCC('X', 'N', 'A', 'P')
#define DC_TAG_XNAS                 DC_FOURCC('X', 'N', 'A', 'S')
#define DC_TAG_LIBH                 DC_FOURCC('L', 'I', 'B', 'H')
#define DC_TAG_SMID                 DC_FOURCC('S', 'M', 'I', 'D')
#define DC_TAG_SDTL                 DC_FOURCC('S', 'D', 'T', 'L')
#define DC_TAG_PERF                 DC_FOURCC('P', 'E', 'R', 'F')
#define DC_TAG_CRPT                 DC_FOURCC('C', 'R', 'P', 'T')

#define DC_MAX_CHUNKS               64

/* One chunk of a DXBC container, pointing into the container it came from */
typedef struct _DC_CHUNK
{
    UINT Tag;
    UINT Size;
    const BYTE* Data;
} DC_CHUNK, *PDC_CHUNK;

typedef struct _DC_CONTAINER
{
    UINT Count;
    DC_CHUNK Chunks[DC_MAX_CHUNKS];
} DC_CONTAINER, *PDC_CONTAINER;

/* container.cpp */
HRESULT
DcParseContainer(
    _In_reads_bytes_opt_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _Out_ PDC_CONTAINER Container);

const DC_CHUNK*
DcFindChunk(
    _In_ const DC_CONTAINER* Container,
    _In_ UINT Tag);

HRESULT
DcBuildContainer(
    _In_reads_(Count) const DC_CHUNK* Chunks,
    _In_ UINT Count,
    _Outptr_ ID3DBlob** Blob);

HRESULT
DcCreateBlob(
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob);

HRESULT
DcCopyToBlob(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _Outptr_ ID3DBlob** Blob);

/* compile.cpp */
HRESULT
DcResultFromVkd3d(
    _In_ int Result);

/* reflect.cpp */
HRESULT
DcCreateReflection(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _In_ REFIID Riid,
    _Outptr_ void** Reflection);
