/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reader for the program database a debug shader carries in its SPDB chunk
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <map>

/* Source position of an instruction */
struct HC_PDB_LINE
{
    UINT File;
    UINT Line;
    BOOL Statement;
    const char* FileName;
};

/* One live range of a local, as the debugger would report it */
struct HC_PDB_PIECE
{
    UINT Id;
    const char* Name;
    UINT Type;
    BOOL Spilled;
    UINT RegisterType;
    UINT IndexCount;
    UINT Index[3];
    UINT OffsetInParent;
    UINT Start;
    UINT Length;
};

/* A row of the line table an inline site builds from its annotations */
struct HC_PDB_ROW
{
    UINT Address;
    UINT Line;
    BOOL End;
    BOOL Statement;
    UINT File;
};

/* Function, inline site or other scope found in the module symbols */
struct HC_PDB_SCOPE
{
    UINT Kind;
    UINT Record;
    UINT RecordEnd;
    UINT Parent;
    UINT Start;
    UINT Length;
    BOOL RowsReady;
    std::vector<HC_PDB_ROW> Rows;
    std::vector<HC_PDB_PIECE> Pieces;
};

class HcShaderPdb
{
public:
    HRESULT Open(_In_reads_bytes_(Size) const BYTE* Data, _In_ UINT Size);

    /* Picks the line reported for [Start, Start + Length); S_FALSE when the tables have nothing */
    HRESULT FindLine(_In_ UINT Start, _In_ UINT Length, _Out_ HC_PDB_LINE* Line);

    /* Innermost scope at an address followed by its lexical parents; FALSE when no function holds it */
    BOOL GetFrames(_In_ UINT Address, _Out_ std::vector<UINT>* Frames);
    const HC_PDB_SCOPE& GetScope(_In_ UINT Index) const { return Scopes[Index]; }

    /* Appends the member path of Offset inside Type, like .a.x or [2]._m01 */
    HRESULT PrintTypeOffset(_Inout_ HcDisasmText* Out, _In_ UINT Type, _In_ UINT Offset);

private:
    struct HC_PDB_TYPE
    {
        UINT Leaf;
        const BYTE* Data;
        UINT Size;
    };

    struct HC_PDB_TYPE_INFO
    {
        UINT Kind;
        UINT64 Length;
        UINT Element;
        UINT Count;
        UINT Rows;
        UINT Columns;
        UINT Stride;
        BOOL HasStride;
        BOOL RowMajor;
        UINT FieldList;
        UINT HlslKind;
    };

    struct HC_PDB_SOURCE_LINE
    {
        UINT Offset;
        UINT End;
        UINT Line;
        BOOL Statement;
        UINT File;
    };

    BOOL ReadStream(_In_ UINT Index, _Out_ std::vector<BYTE>* Stream) const;
    HRESULT ReadModule(VOID);
    VOID ReadSubsections(_In_ const BYTE* Data, _In_ UINT Size);
    VOID ReadSymbols(_In_ const BYTE* Data, _In_ UINT Size);
    VOID ReadTypes(VOID);
    VOID BuildRows(_In_ UINT Scope);
    const char* FileName(_In_ UINT File) const;
    UINT ContainingFunction(_In_ UINT Address) const;

    BOOL Describe(_In_ UINT Type, _Out_ HC_PDB_TYPE_INFO* Info) const;
    UINT Unalias(_In_ UINT Type) const;

    const BYTE* Data = nullptr;
    UINT Size = 0;
    UINT BlockSize = 0;
    std::vector<std::vector<UINT>> StreamBlocks;
    std::vector<UINT> StreamSizes;

    std::vector<BYTE> Names;
    std::vector<BYTE> Module;
    std::vector<BYTE> Tpi;
    UINT SymbolBytes = 0;
    const BYTE* Checksums = nullptr;
    UINT ChecksumSize = 0;
    const BYTE* Inlinees = nullptr;
    UINT InlineeSize = 0;
    std::vector<HC_PDB_SOURCE_LINE> Lines;
    std::vector<HC_PDB_SCOPE> Scopes;
    std::vector<HC_PDB_TYPE> Types;
    UINT FirstType = 0x1000;
    UINT NextPieceId = 1;
};
