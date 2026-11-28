/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Program database a debug shader carries in its SPDB chunk
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "gen.hpp"

/* CodeView symbol kinds */
#define HC_CV_S_END 0x0006
#define HC_CV_S_GPROC32 0x1110
#define HC_CV_S_PROCREF 0x1125
#define HC_CV_S_COMPILE3 0x113C
#define HC_CV_S_ENVBLOCK 0x113D
#define HC_CV_S_LOCAL 0x113E
#define HC_CV_S_INLINESITE 0x114D
#define HC_CV_S_INLINESITE_END 0x114E
#define HC_CV_S_DEFRANGE_HLSL 0x1150
#define HC_CV_S_GDATA_HLSL 0x1151

/* CodeView type leaves */
#define HC_CV_LF_PROCEDURE 0x1008
#define HC_CV_LF_ARGLIST 0x1201
#define HC_CV_LF_FIELDLIST 0x1203
#define HC_CV_LF_ARRAY 0x1503
#define HC_CV_LF_STRUCTURE 0x1505
#define HC_CV_LF_STRIDED_ARRAY 0x1516
#define HC_CV_LF_MEMBER 0x150D
#define HC_CV_LF_HLSL 0x1517
#define HC_CV_LF_MODIFIER_EX 0x1518
#define HC_CV_LF_VECTOR 0x151B
#define HC_CV_LF_MATRIX 0x151C
#define HC_CV_LF_FUNC_ID 0x1601
#define HC_CV_LF_ULONG 0x8004

/* Debug subsections of a module */
#define HC_CV_SUB_SYMBOLS 0xF1
#define HC_CV_SUB_LINES 0xF2
#define HC_CV_SUB_CHECKSUMS 0xF4
#define HC_CV_SUB_INLINEE_LINES 0xF6

/* A source file whose text goes into the database */
struct HC_PDB_SOURCE_FILE
{
    std::string Name;
    std::string Text;
};

/* Everything the database writer lays out into streams */
struct HC_PDB_CONTENT
{
    std::vector<HC_PDB_SOURCE_FILE> Files;
    std::string ModuleName;
    /* Size of the shader code chunk, which stands in for the code section */
    UINT CodeSize = 0;
    /* Module symbol records; record offsets count from the 4 byte stream signature */
    std::vector<BYTE> Symbols;
    /* Global data records, moved to the global symbol stream like the linker does */
    std::vector<BYTE> Globals;
    /* Bodies of the line and inlinee line subsections; file ids are checksum offsets (24 per file) */
    std::vector<BYTE> Lines;
    std::vector<BYTE> Inlinees;
    /* Type and id records, each with its length prefix */
    std::vector<std::vector<BYTE>> Types;
    std::vector<std::vector<BYTE>> Ids;
};

/* Builds the MSF file the SPDB chunk holds */
HRESULT
HcWriteShaderPdb(
    _In_ const HC_PDB_CONTENT& Content,
    _Out_ std::vector<BYTE>& File);

/* Appends the SPDB chunk, and ILDN when a debug name was asked for, to a compiled container */
HRESULT
HcAddDebugChunks(
    _In_ const HcPreprocessor& Pp,
    _Inout_ HcProgram& Program,
    _In_ const HcIr& Ir,
    _In_ const HC_SHADER_CODE& Code,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ ID3DBlob** Blob);

/* Byte buffer with the little endian appenders CodeView records need */
class HcCvBuffer
{
public:
    VOID Byte(_In_ UINT Value) { Data.push_back((BYTE)Value); }
    VOID Ushort(_In_ UINT Value);
    VOID Uint(_In_ UINT Value);
    VOID Bytes(_In_reads_bytes_(Size) const void* Source, _In_ SIZE_T Size);
    VOID String(_In_ const std::string& Text);
    VOID PadTo4(_In_ BOOL Filler);
    VOID PutUint(_In_ SIZE_T Offset, _In_ UINT Value);
    VOID PutUshort(_In_ SIZE_T Offset, _In_ UINT Value);
    UINT Size(VOID) const { return (UINT)Data.size(); }

    std::vector<BYTE> Data;
};
