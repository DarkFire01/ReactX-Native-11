/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reader for the program database a debug shader carries in its SPDB chunk
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"
#include "disasmpdb.hpp"

#define HC_MSF_MAGIC "Microsoft C/C++ MSF 7.00\r\n\x1a" "DS\0\0\0"
#define HC_MSF_MAGIC_SIZE 32

#define HC_PDB_STREAM_INFO 1
#define HC_PDB_STREAM_TPI 2
#define HC_PDB_STREAM_DBI 3

/* CodeView symbol record kinds the listing cares about */
#define HC_CV_S_END 0x0006
#define HC_CV_S_BLOCK32 0x1103
#define HC_CV_S_LPROC32 0x110F
#define HC_CV_S_GPROC32 0x1110
#define HC_CV_S_LOCAL 0x113E
#define HC_CV_S_LPROC32_ID 0x1146
#define HC_CV_S_GPROC32_ID 0x1147
#define HC_CV_S_INLINESITE 0x114D
#define HC_CV_S_INLINESITE_END 0x114E
#define HC_CV_S_PROC_ID_END 0x114F
#define HC_CV_S_DEFRANGE_HLSL 0x1150
#define HC_CV_S_INLINESITE2 0x115D

/* Debug subsections of a module stream */
#define HC_CV_LINES 0xF2
#define HC_CV_FILECHKSMS 0xF4
#define HC_CV_INLINEELINES 0xF6

/* Type record leaves */
#define HC_LF_MODIFIER 0x1001
#define HC_LF_FIELDLIST 0x1203
#define HC_LF_BCLASS 0x1400
#define HC_LF_ARRAY 0x1503
#define HC_LF_CLASS 0x1504
#define HC_LF_STRUCTURE 0x1505
#define HC_LF_UNION 0x1506
#define HC_LF_MEMBER 0x150D
#define HC_LF_METHOD 0x150F
#define HC_LF_ONEMETHOD 0x1511
#define HC_LF_HLSL 0x1513
#define HC_LF_STRIDED_ARRAY 0x1516
#define HC_LF_MODIFIER_EX 0x1518
#define HC_LF_VECTOR 0x151B
#define HC_LF_MATRIX 0x151C
#define HC_LF_NUMERIC 0x8000

/* Symbol tags the type walk distinguishes, numbered like the debug interface access SDK */
#define HC_TAG_FUNCTION 5
#define HC_TAG_DATA 7
#define HC_TAG_UDT 11
#define HC_TAG_ARRAY 15
#define HC_TAG_BASE 16
#define HC_TAG_BASECLASS 18
#define HC_TAG_VECTOR 34
#define HC_TAG_MATRIX 35
#define HC_TAG_HLSL 36
#define HC_TAG_OTHER 0

#define HC_HLSL_KIND_VECTOR_LIKE 512

enum HC_PDB_SCOPE_KIND
{
    HcPdbFunction,
    HcPdbInline,
    HcPdbBlock,
};

static const char HcComponentNames[] = "xyzw";

/* Reads a numeric leaf and advances past it; FALSE when the leaf does not fit */
static BOOL
HcReadNumeric(
    _Inout_ const BYTE** Cursor,
    _In_ const BYTE* End,
    _Out_ UINT64* Value)
{
    const BYTE* At = *Cursor;
    USHORT Leaf;
    UINT Width;

    if (At + 2 > End)
        return FALSE;

    Leaf = HcReadUshort(At);
    At += 2;
    if (Leaf < HC_LF_NUMERIC)
    {
        *Value = Leaf;
        *Cursor = At;
        return TRUE;
    }

    switch (Leaf)
    {
        case 0x8000: Width = 1; break;
        case 0x8001:
        case 0x8002: Width = 2; break;
        case 0x8003:
        case 0x8004: Width = 4; break;
        case 0x8009:
        case 0x800A: Width = 8; break;
        default: return FALSE;
    }

    if (At + Width > End)
        return FALSE;

    *Value = 0;
    memcpy(Value, At, Width);
    *Cursor = At + Width;
    return TRUE;
}

/* Compressed annotation operand; MAXUINT marks a bad encoding */
static UINT
HcReadCompressed(
    _Inout_ const BYTE** Cursor,
    _In_ const BYTE* End)
{
    const BYTE* At = *Cursor;
    UINT Value;

    if (At >= End)
        return MAXUINT;

    if ((At[0] & 0x80) == 0)
    {
        Value = At[0];
        At += 1;
    }
    else if ((At[0] & 0xC0) == 0x80)
    {
        if (At + 2 > End)
            return MAXUINT;
        Value = ((At[0] & 0x3F) << 8) | At[1];
        At += 2;
    }
    else if ((At[0] & 0xE0) == 0xC0)
    {
        if (At + 4 > End)
            return MAXUINT;
        Value = ((At[0] & 0x1F) << 24) | (At[1] << 16) | (At[2] << 8) | At[3];
        At += 4;
    }
    else
    {
        return MAXUINT;
    }

    *Cursor = At;
    return Value;
}

static INT
HcDecodeSigned(
    _In_ UINT Value)
{
    return (Value & 1) ? -(INT)(Value >> 1) : (INT)(Value >> 1);
}

/* The three way overlap test the debugger applies to line ranges */
static BOOL
HcRangesTouch(
    _In_ UINT First,
    _In_ UINT Last,
    _In_ UINT Start,
    _In_ UINT End)
{
    return (First >= Start && First < End) || (Last > Start && Last <= End) || (First <= Start && Last >= End);
}

BOOL
HcShaderPdb::ReadStream(
    _In_ UINT Index,
    _Out_ std::vector<BYTE>* Stream) const
{
    UINT Remaining;

    Stream->clear();
    if (Index >= StreamSizes.size() || StreamSizes[Index] == MAXUINT)
        return FALSE;

    Remaining = StreamSizes[Index];
    Stream->reserve(Remaining);
    for (UINT Block : StreamBlocks[Index])
    {
        UINT Take = std::min(Remaining, BlockSize);

        if ((UINT64)Block * BlockSize + Take > Size)
            return FALSE;

        Stream->insert(Stream->end(), Data + (SIZE_T)Block * BlockSize, Data + (SIZE_T)Block * BlockSize + Take);
        Remaining -= Take;
    }

    return Remaining == 0;
}

HRESULT
HcShaderPdb::Open(
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT ChunkSize)
{
    std::vector<BYTE> Directory;
    std::vector<BYTE> Info;
    UINT DirectoryBytes;
    UINT MapBlock;
    UINT StreamCount;
    UINT Cursor;

    Data = Chunk;
    Size = ChunkSize;
    if (Size < 56 || memcmp(Data, HC_MSF_MAGIC, HC_MSF_MAGIC_SIZE) != 0)
        return E_FAIL;

    BlockSize = HcReadUint(Data + 32);
    DirectoryBytes = HcReadUint(Data + 44);
    MapBlock = HcReadUint(Data + 52);
    if (BlockSize < 512 || BlockSize > 0x10000 || (BlockSize & (BlockSize - 1)) != 0)
        return E_FAIL;

    /* The directory is itself spread over blocks listed at the map block */
    for (UINT Offset = 0, Slot = 0; Offset < DirectoryBytes; Offset += BlockSize, Slot++)
    {
        UINT64 Entry = (UINT64)MapBlock * BlockSize + 4ull * Slot;
        UINT Block;
        UINT Take = std::min(BlockSize, DirectoryBytes - Offset);

        if (Entry + 4 > Size)
            return E_FAIL;
        Block = HcReadUint(Data + Entry);
        if ((UINT64)Block * BlockSize + Take > Size)
            return E_FAIL;
        Directory.insert(Directory.end(), Data + (SIZE_T)Block * BlockSize, Data + (SIZE_T)Block * BlockSize + Take);
    }

    if (Directory.size() < 4)
        return E_FAIL;

    StreamCount = HcReadUint(Directory.data());
    if (4ull + 4ull * StreamCount > Directory.size())
        return E_FAIL;

    StreamSizes.resize(StreamCount);
    StreamBlocks.resize(StreamCount);
    Cursor = 4 + 4 * StreamCount;
    for (UINT Index = 0; Index < StreamCount; Index++)
    {
        UINT Bytes = HcReadUint(Directory.data() + 4 + 4 * Index);
        UINT Blocks = Bytes == MAXUINT ? 0 : (Bytes + BlockSize - 1) / BlockSize;

        StreamSizes[Index] = Bytes;
        if ((UINT64)Cursor + 4ull * Blocks > Directory.size())
            return E_FAIL;
        for (UINT Block = 0; Block < Blocks; Block++)
            StreamBlocks[Index].push_back(HcReadUint(Directory.data() + Cursor + 4 * Block));
        Cursor += 4 * Blocks;
    }

    /* The named stream map in the info stream locates the string table */
    if (ReadStream(HC_PDB_STREAM_INFO, &Info) && Info.size() >= 32)
    {
        const BYTE* At = Info.data() + 28;
        const BYTE* End = Info.data() + Info.size();
        UINT StringBytes = HcReadUint(At);
        const BYTE* Strings = At + 4;

        At = Strings + StringBytes;
        if (At + 12 <= End)
        {
            UINT Capacity = HcReadUint(At + 4);
            UINT PresentWords = HcReadUint(At + 8);
            const BYTE* Present = At + 12;
            const BYTE* Pairs;
            UINT DeletedWords;

            if (Present + 4ull * PresentWords + 4 <= End)
            {
                DeletedWords = HcReadUint(Present + 4 * PresentWords);
                Pairs = Present + 4 * PresentWords + 4 + 4ull * DeletedWords;
                for (UINT Bucket = 0; Bucket < Capacity && Bucket / 32 < PresentWords; Bucket++)
                {
                    if (!((HcReadUint(Present + 4 * (Bucket / 32)) >> (Bucket % 32)) & 1))
                        continue;
                    if (Pairs + 8 > End)
                        break;

                    UINT Key = HcReadUint(Pairs);
                    UINT Value = HcReadUint(Pairs + 4);

                    Pairs += 8;
                    if (Key < StringBytes && strcmp(reinterpret_cast<const char*>(Strings + Key), "/names") == 0)
                        ReadStream(Value, &Names);
                }
            }
        }
    }

    ReadTypes();
    return ReadModule();
}

VOID
HcShaderPdb::ReadTypes(VOID)
{
    UINT HeaderSize;
    UINT RecordBytes;
    const BYTE* At;
    const BYTE* End;

    if (!ReadStream(HC_PDB_STREAM_TPI, &Tpi) || Tpi.size() < 20)
        return;

    HeaderSize = HcReadUint(Tpi.data() + 4);
    FirstType = HcReadUint(Tpi.data() + 8);
    RecordBytes = HcReadUint(Tpi.data() + 16);
    if ((UINT64)HeaderSize + RecordBytes > Tpi.size())
        return;

    At = Tpi.data() + HeaderSize;
    End = At + RecordBytes;
    while (At + 4 <= End)
    {
        USHORT Length = HcReadUshort(At);
        HC_PDB_TYPE Type;

        if (Length < 2 || At + 2 + Length > End)
            break;

        Type.Leaf = HcReadUshort(At + 2);
        Type.Data = At + 4;
        Type.Size = Length - 2;
        Types.push_back(Type);
        At += 2 + Length;
    }
}

HRESULT
HcShaderPdb::ReadModule(VOID)
{
    std::vector<BYTE> Dbi;
    UINT ModuleInfoSize;
    USHORT ModuleStream;
    UINT LineBytes;
    UINT SubsectionBytes;

    if (!ReadStream(HC_PDB_STREAM_DBI, &Dbi) || Dbi.size() < 64 + 64)
        return E_FAIL;

    ModuleInfoSize = HcReadUint(Dbi.data() + 24);
    if (ModuleInfoSize < 64 || 64ull + ModuleInfoSize > Dbi.size())
        return E_FAIL;

    /* Shaders come out as a single module */
    ModuleStream = HcReadUshort(Dbi.data() + 64 + 34);
    SymbolBytes = HcReadUint(Dbi.data() + 64 + 36);
    LineBytes = HcReadUint(Dbi.data() + 64 + 40);
    SubsectionBytes = HcReadUint(Dbi.data() + 64 + 44);

    if (!ReadStream(ModuleStream, &Module))
        return E_FAIL;
    if ((UINT64)SymbolBytes + LineBytes + SubsectionBytes > Module.size() || SymbolBytes < 4)
        return E_FAIL;

    ReadSubsections(Module.data() + SymbolBytes + LineBytes, SubsectionBytes);
    ReadSymbols(Module.data(), SymbolBytes);
    return S_OK;
}

VOID
HcShaderPdb::ReadSubsections(
    _In_ const BYTE* At,
    _In_ UINT Bytes)
{
    const BYTE* End = At + Bytes;

    while (At + 8 <= End)
    {
        UINT Kind = HcReadUint(At);
        UINT Length = HcReadUint(At + 4);
        const BYTE* Body = At + 8;

        if (Body + Length > End)
            break;

        switch (Kind)
        {
            case HC_CV_FILECHKSMS:
                Checksums = Body;
                ChecksumSize = Length;
                break;

            case HC_CV_INLINEELINES:
                Inlinees = Body;
                InlineeSize = Length;
                break;

            case HC_CV_LINES:
            {
                UINT Base;
                USHORT Flags;
                UINT CodeSize;
                const BYTE* Block;

                if (Length < 12)
                    break;

                Base = HcReadUint(Body);
                Flags = HcReadUshort(Body + 6);
                CodeSize = HcReadUint(Body + 8);
                Block = Body + 12;
                while (Block + 12 <= Body + Length)
                {
                    UINT File = HcReadUint(Block);
                    UINT Count = HcReadUint(Block + 4);
                    UINT BlockBytes = HcReadUint(Block + 8);
                    const BYTE* Entries = Block + 12;

                    if (BlockBytes < 12 || Block + BlockBytes > Body + Length || 12ull + 8ull * Count > BlockBytes)
                        break;

                    for (UINT Index = 0; Index < Count; Index++)
                    {
                        HC_PDB_SOURCE_LINE Line;
                        UINT Bits = HcReadUint(Entries + 8 * Index + 4);

                        Line.Offset = Base + HcReadUint(Entries + 8 * Index);
                        Line.End = Index + 1 < Count ? Base + HcReadUint(Entries + 8 * (Index + 1)) : Base + CodeSize;
                        Line.Line = Bits & 0xFFFFFF;
                        Line.Statement = (Bits >> 31) & 1;
                        Line.File = File;
                        Lines.push_back(Line);
                    }

                    UNREFERENCED_PARAMETER(Flags);
                    Block += BlockBytes;
                }
                break;
            }

            default:
                break;
        }

        At = Body + ((Length + 3) & ~3u);
    }
}

VOID
HcShaderPdb::ReadSymbols(
    _In_ const BYTE* Base,
    _In_ UINT Bytes)
{
    std::vector<UINT> Open;
    const char* LocalName = nullptr;
    UINT LocalType = 0;
    BOOL HaveLocal = FALSE;

    for (UINT Offset = 4; Offset + 4 <= Bytes;)
    {
        const BYTE* Record = Base + Offset;
        USHORT Length = HcReadUshort(Record);
        USHORT Kind = HcReadUshort(Record + 2);
        UINT Next = Offset + 2 + Length;

        if (Length < 2 || Next > Bytes)
            break;

        switch (Kind)
        {
            case HC_CV_S_GPROC32:
            case HC_CV_S_LPROC32:
            case HC_CV_S_GPROC32_ID:
            case HC_CV_S_LPROC32_ID:
            case HC_CV_S_INLINESITE:
            case HC_CV_S_INLINESITE2:
            case HC_CV_S_BLOCK32:
            {
                HC_PDB_SCOPE Scope = {};

                if (Length < 14)
                    break;

                Scope.Record = Offset;
                Scope.RecordEnd = HcReadUint(Record + 8);
                Scope.Parent = Open.empty() ? MAXUINT : Open.back();
                if (Kind == HC_CV_S_INLINESITE || Kind == HC_CV_S_INLINESITE2)
                {
                    Scope.Kind = HcPdbInline;
                }
                else if (Kind == HC_CV_S_BLOCK32)
                {
                    Scope.Kind = HcPdbBlock;
                    Scope.Length = HcReadUint(Record + 12);
                    Scope.Start = Length >= 18 ? HcReadUint(Record + 16) : 0;
                }
                else if (Length >= 38)
                {
                    Scope.Kind = HcPdbFunction;
                    Scope.Length = HcReadUint(Record + 16);
                    Scope.Start = HcReadUint(Record + 32);
                }
                else
                {
                    break;
                }

                Scopes.push_back(Scope);
                Open.push_back((UINT)Scopes.size() - 1);
                HaveLocal = FALSE;
                break;
            }

            case HC_CV_S_END:
            case HC_CV_S_INLINESITE_END:
            case HC_CV_S_PROC_ID_END:
                if (!Open.empty())
                    Open.pop_back();
                HaveLocal = FALSE;
                break;

            case HC_CV_S_LOCAL:
                if (Length < 9)
                    break;
                LocalType = HcReadUint(Record + 4);
                LocalName = reinterpret_cast<const char*>(Record + 10);
                HaveLocal = TRUE;
                break;

            case HC_CV_S_DEFRANGE_HLSL:
            {
                USHORT Flags;
                UINT IndexCount;
                UINT GapCount;
                UINT RangeStart;
                UINT RangeLength;
                const BYTE* Indices;

                if (!HaveLocal || Open.empty() || Length < 18)
                    break;

                Flags = HcReadUshort(Record + 6);
                IndexCount = Flags & 3;
                if (Length < 18 + 4 * IndexCount)
                    break;

                GapCount = (Length - 4 * IndexCount - 18) / 4;
                RangeStart = HcReadUint(Record + 12);
                RangeLength = HcReadUshort(Record + 18);
                Indices = Record + 4 * GapCount + 20;

                /* Every gap splits the live range in two, the way the debugger reports it */
                for (UINT Piece = 0; Piece <= GapCount; Piece++)
                {
                    HC_PDB_PIECE Entry = {};
                    UINT Start = RangeStart;
                    UINT Span = RangeLength;

                    if (Piece != 0)
                    {
                        const BYTE* Gap = Record + 20 + 4 * (Piece - 1);
                        UINT GapStart = HcReadUshort(Gap);
                        UINT GapLength = HcReadUshort(Gap + 2);

                        Start += GapStart + GapLength;
                        if (Piece == GapCount)
                            Span = RangeLength - GapStart - GapLength;
                        else
                            Span = HcReadUshort(Gap + 4) - GapStart - GapLength;
                    }
                    else if (GapCount != 0)
                    {
                        Span = HcReadUshort(Record + 20);
                    }

                    Entry.Id = NextPieceId++;
                    Entry.Name = LocalName;
                    Entry.Type = LocalType;
                    Entry.Spilled = (Flags >> 2) & 1;
                    Entry.RegisterType = HcReadUshort(Record + 4);
                    Entry.IndexCount = IndexCount;
                    for (UINT Slot = 0; Slot < IndexCount; Slot++)
                        Entry.Index[Slot] = HcReadUint(Indices + 4 * Slot);
                    Entry.OffsetInParent = HcReadUshort(Record + 8);
                    Entry.Start = Start;
                    Entry.Length = Span;
                    Scopes[Open.back()].Pieces.push_back(Entry);
                }
                break;
            }

            default:
                break;
        }

        Offset = Next;
    }
}

const char*
HcShaderPdb::FileName(
    _In_ UINT File) const
{
    UINT NameOffset;

    if (Checksums == nullptr || (UINT64)File + 4 > ChecksumSize || Names.size() < 12)
        return "";

    NameOffset = HcReadUint(Checksums + File);
    if (12ull + NameOffset >= Names.size())
        return "";

    return reinterpret_cast<const char*>(Names.data() + 12 + NameOffset);
}

UINT
HcShaderPdb::ContainingFunction(
    _In_ UINT Address) const
{
    for (UINT Index = 0; Index < Scopes.size(); Index++)
    {
        const HC_PDB_SCOPE& Scope = Scopes[Index];

        if (Scope.Kind == HcPdbFunction && Address >= Scope.Start && Address < Scope.Start + Scope.Length)
            return Index;
    }

    return MAXUINT;
}

/* Replays the binary annotations of an inline site into address rows */
VOID
HcShaderPdb::BuildRows(
    _In_ UINT Index)
{
    HC_PDB_SCOPE* Site = &Scopes[Index];
    const BYTE* Record = Module.data() + Site->Record;
    USHORT Kind = HcReadUshort(Record + 2);
    UINT Inlinee = HcReadUint(Record + 12);
    const BYTE* At = Record + (Kind == HC_CV_S_INLINESITE2 ? 20 : 16);
    const BYTE* End = Record + 2 + HcReadUshort(Record);
    UINT Parent = Site->Parent;
    UINT Address;
    UINT Line = 0;
    UINT File = 0;
    BOOL Statement = TRUE;
    BOOL Found = FALSE;

    Site->RowsReady = TRUE;

    while (Parent != MAXUINT && Scopes[Parent].Kind != HcPdbFunction)
        Parent = Scopes[Parent].Parent;
    if (Parent == MAXUINT || Inlinees == nullptr || InlineeSize < 4)
        return;
    Address = Scopes[Parent].Start;

    /* Starting line and file come from the inlinee table */
    {
        BOOL Extended = HcReadUint(Inlinees) == 1;
        const BYTE* Entry = Inlinees + 4;
        const BYTE* Last = Inlinees + InlineeSize;

        while (Entry + 12 <= Last)
        {
            UINT Extra = Extended && Entry + 16 <= Last ? HcReadUint(Entry + 12) : 0;

            if (HcReadUint(Entry) == Inlinee)
            {
                File = HcReadUint(Entry + 4);
                Line = HcReadUint(Entry + 8) & 0xFFFFFF;
                Found = TRUE;
                break;
            }
            Entry += Extended ? 16 + 4ull * Extra : 12;
        }
    }

    if (!Found)
        return;

    while (At < End)
    {
        UINT Operation = HcReadCompressed(&At, End);
        UINT Operand[2] = {};
        UINT Wanted;
        BOOL Bad = FALSE;

        if (Operation == 0 || Operation == MAXUINT || Operation > 0x1FFFFFFF)
            break;

        Wanted = Operation == 12 ? 2 : 1;
        for (UINT Slot = 0; Slot < Wanted; Slot++)
        {
            Operand[Slot] = HcReadCompressed(&At, End);
            if (Operand[Slot] == MAXUINT)
                Bad = TRUE;
        }
        if (Bad)
            break;

        switch (Operation)
        {
            case 1:
                Address = Operand[0];
                break;
            case 3:
                Address += Operand[0];
                Site->Rows.push_back({ Address, Line, FALSE, Statement, File });
                break;
            case 4:
                Address += Operand[0];
                Site->Rows.push_back({ Address, Line, TRUE, Statement, File });
                break;
            case 5:
                File = Operand[0];
                break;
            case 6:
                Line += HcDecodeSigned(Operand[0]);
                break;
            case 8:
                Statement = Operand[0] != 0;
                break;
            case 11:
                Address += Operand[0] & 0xF;
                Line += HcDecodeSigned(Operand[0] >> 4);
                Site->Rows.push_back({ Address, Line, FALSE, Statement, File });
                break;
            case 12:
                Address += Operand[1];
                Site->Rows.push_back({ Address, Line, FALSE, Statement, File });
                Site->Rows.push_back({ Address + Operand[0], Line, TRUE, Statement, File });
                break;
            default:
                break;
        }
        Line &= 0xFFFFFF;
    }
}

BOOL
HcShaderPdb::GetFrames(
    _In_ UINT Address,
    _Out_ std::vector<UINT>* Frames)
{
    UINT Function = ContainingFunction(Address);
    UINT Innermost = MAXUINT;
    UINT Limit;
    UINT Offset;

    Frames->clear();
    if (Function == MAXUINT)
        return FALSE;

    /* Walk the function body, descending into inline sites that cover the address */
    Offset = Scopes[Function].Record + 2 + HcReadUshort(Module.data() + Scopes[Function].Record);
    Limit = Scopes[Function].RecordEnd;
    while (Offset < Limit && Offset + 4 <= SymbolBytes)
    {
        const BYTE* Record = Module.data() + Offset;
        UINT Next = Offset + 2 + HcReadUshort(Record);
        UINT Scope = MAXUINT;

        for (UINT Index = 0; Index < Scopes.size(); Index++)
        {
            if (Scopes[Index].Record == Offset)
            {
                Scope = Index;
                break;
            }
        }

        if (Scope != MAXUINT && Scopes[Scope].Kind == HcPdbInline)
        {
            BOOL Covers = FALSE;

            if (!Scopes[Scope].RowsReady)
                BuildRows(Scope);

            const std::vector<HC_PDB_ROW>& Rows = Scopes[Scope].Rows;
            for (UINT Row = 0; Row + 1 < Rows.size() && !Covers; Row++)
            {
                if (!Rows[Row].End)
                    Covers = HcRangesTouch(Address, Address + 1, Rows[Row].Address, Rows[Row + 1].Address);
            }

            if (Covers)
            {
                Innermost = Scope;
                Limit = Scopes[Scope].RecordEnd;
                Offset = Next;
                continue;
            }
        }

        if (Scope != MAXUINT)
            Next = Scopes[Scope].RecordEnd;
        if (Next <= Offset)
            break;
        Offset = Next;
    }

    for (UINT Frame = Innermost != MAXUINT ? Innermost : Function; Frame != MAXUINT; Frame = Scopes[Frame].Parent)
        Frames->push_back(Frame);

    return TRUE;
}

HRESULT
HcShaderPdb::FindLine(
    _In_ UINT Start,
    _In_ UINT Length,
    _Out_ HC_PDB_LINE* Line)
{
    std::vector<UINT> Frames;
    std::vector<HC_PDB_LINE> Found;
    UINT Finish = Start + (Length != 0 ? Length : 1);

    if (GetFrames(Start, &Frames) && Scopes[Frames[0]].Kind == HcPdbInline)
    {
        const std::vector<HC_PDB_ROW>& Rows = Scopes[Frames[0]].Rows;

        for (UINT Row = 0; Row + 1 < Rows.size(); Row++)
        {
            if (!Rows[Row].End && HcRangesTouch(Start, Finish, Rows[Row].Address, Rows[Row + 1].Address))
                Found.push_back({ Rows[Row].File, Rows[Row].Line, Rows[Row].Statement, nullptr });
        }
    }
    else
    {
        for (const HC_PDB_SOURCE_LINE& Source : Lines)
        {
            if (HcRangesTouch(Start, Start + Length, Source.Offset, Source.End))
                Found.push_back({ Source.File, Source.Line, Source.Statement, nullptr });
        }
    }

    if (Found.empty())
        return S_FALSE;

    /* The first statement wins, otherwise the last line seen */
    *Line = Found.back();
    for (const HC_PDB_LINE& Candidate : Found)
    {
        if (Candidate.Statement)
        {
            *Line = Candidate;
            break;
        }
    }

    Line->FileName = FileName(Line->File);
    return S_OK;
}

UINT
HcShaderPdb::Unalias(
    _In_ UINT Type) const
{
    for (UINT Depth = 0; Depth < 16 && Type >= FirstType && Type - FirstType < Types.size(); Depth++)
    {
        const HC_PDB_TYPE& Record = Types[Type - FirstType];

        if ((Record.Leaf == HC_LF_MODIFIER || Record.Leaf == HC_LF_MODIFIER_EX) && Record.Size >= 4)
            Type = HcReadUint(Record.Data);
        else
            break;
    }

    return Type;
}

static UINT64
HcPrimitiveSize(
    _In_ UINT Type)
{
    if (Type & 0xF00)
        return 8;

    switch (Type & 0xFF)
    {
        case 0x10: case 0x20: case 0x30: case 0x60: case 0x61: case 0x68: case 0x69: case 0x70: case 0x7C: return 1;
        case 0x11: case 0x21: case 0x31: case 0x46: case 0x71: case 0x72: case 0x73: case 0x7A: return 2;
        case 0x12: case 0x22: case 0x32: case 0x40: case 0x45: case 0x62: case 0x74: case 0x75: case 0x7B: return 4;
        case 0x13: case 0x23: case 0x33: case 0x41: case 0x76: case 0x77: return 8;
        case 0x42: return 10;
        case 0x43: case 0x14: case 0x24: case 0x78: case 0x79: return 16;
        default: return 0;
    }
}

BOOL
HcShaderPdb::Describe(
    _In_ UINT Type,
    _Out_ HC_PDB_TYPE_INFO* Info) const
{
    const HC_PDB_TYPE* Record;
    const BYTE* At;
    const BYTE* End;
    UINT64 Value;

    *Info = HC_PDB_TYPE_INFO();
    if (Type < FirstType)
    {
        Info->Kind = HC_TAG_BASE;
        Info->Length = HcPrimitiveSize(Type);
        return TRUE;
    }

    if (Type - FirstType >= Types.size())
        return FALSE;

    Record = &Types[Type - FirstType];
    At = Record->Data;
    End = Record->Data + Record->Size;
    switch (Record->Leaf)
    {
        case HC_LF_STRUCTURE:
        case HC_LF_CLASS:
            if (Record->Size < 18)
                return FALSE;
            Info->Kind = HC_TAG_UDT;
            Info->FieldList = HcReadUint(At + 4);
            At += 16;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_UNION:
            if (Record->Size < 10)
                return FALSE;
            Info->Kind = HC_TAG_UDT;
            Info->FieldList = HcReadUint(At + 4);
            At += 8;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_ARRAY:
            if (Record->Size < 10)
                return FALSE;
            Info->Kind = HC_TAG_ARRAY;
            Info->Element = HcReadUint(At);
            At += 8;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_STRIDED_ARRAY:
            if (Record->Size < 14)
                return FALSE;
            Info->Kind = HC_TAG_ARRAY;
            Info->Element = HcReadUint(At);
            Info->Stride = HcReadUint(At + 8);
            Info->HasStride = TRUE;
            At += 12;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_VECTOR:
            if (Record->Size < 10)
                return FALSE;
            Info->Kind = HC_TAG_VECTOR;
            Info->Element = HcReadUint(At);
            Info->Count = HcReadUint(At + 4);
            At += 8;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_MATRIX:
            if (Record->Size < 19)
                return FALSE;
            Info->Kind = HC_TAG_MATRIX;
            Info->Element = HcReadUint(At);
            Info->Rows = HcReadUint(At + 4);
            Info->Columns = HcReadUint(At + 8);
            Info->Stride = HcReadUint(At + 12);
            Info->RowMajor = At[16] & 1;
            At += 17;
            return HcReadNumeric(&At, End, &Info->Length);

        case HC_LF_HLSL:
            if (Record->Size < 8)
                return FALSE;
            Info->Kind = HC_TAG_HLSL;
            Info->Element = HcReadUint(At);
            Info->HlslKind = HcReadUshort(At + 4);
            At += 8;
            if (HcReadNumeric(&At, End, &Value))
                Info->Length = Value;
            else
                Info->Length = 0;
            return TRUE;

        default:
            Info->Kind = HC_TAG_OTHER;
            return TRUE;
    }
}

HRESULT
HcShaderPdb::PrintTypeOffset(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Type,
    _In_ UINT Offset)
{
    HC_PDB_TYPE_INFO Info;
    HC_PDB_TYPE_INFO Element;

    for (UINT Depth = 0; Depth < 64; Depth++)
    {
        Type = Unalias(Type);
        if (!Describe(Type, &Info))
            return E_FAIL;

        if (Offset >= Info.Length)
        {
            HcErrorComment(Out, "// <internal error> offset overruns length for type in PDB\n");
            return E_FAIL;
        }

        switch (Info.Kind)
        {
            case HC_TAG_UDT:
            {
                const HC_PDB_TYPE* List;
                const BYTE* At;
                const BYTE* End;
                BOOL Matched = FALSE;

                if (Info.FieldList < FirstType || Info.FieldList - FirstType >= Types.size())
                {
                    HcErrorComment(Out, "// <internal error> could not get find UDT child with correct offset in PDB\n");
                    return E_FAIL;
                }

                List = &Types[Info.FieldList - FirstType];
                At = List->Data;
                End = List->Data + List->Size;
                while (At + 2 <= End && !Matched)
                {
                    USHORT Leaf = HcReadUshort(At);
                    UINT64 MemberOffset;
                    UINT MemberType;
                    const char* Name = nullptr;
                    HC_PDB_TYPE_INFO MemberInfo;

                    if (Leaf >= 0xF0 && Leaf <= 0xFF)
                    {
                        At += Leaf & 0x0F;
                        continue;
                    }

                    if (Leaf == HC_LF_MEMBER || Leaf == HC_LF_BCLASS)
                    {
                        if (At + 8 > End)
                            break;
                        MemberType = HcReadUint(At + 4);
                        At += 8;
                        if (!HcReadNumeric(&At, End, &MemberOffset))
                            break;
                        if (Leaf == HC_LF_MEMBER)
                        {
                            Name = reinterpret_cast<const char*>(At);
                            At += strnlen(Name, End - At) + 1;
                        }

                        if (!Describe(Unalias(MemberType), &MemberInfo))
                            break;
                        if (Offset >= MemberOffset && Offset < MemberOffset + MemberInfo.Length)
                        {
                            if (Name != nullptr)
                                Out->Printf(".%s", Name);
                            Offset -= (UINT)MemberOffset;
                            Type = MemberType;
                            Matched = TRUE;
                        }

                        while (At < End && *At >= 0xF0)
                            At += *At & 0x0F;
                        continue;
                    }

                    if (Leaf == HC_LF_ONEMETHOD && At + 8 <= End)
                    {
                        USHORT Property = (HcReadUshort(At + 2) >> 2) & 7;

                        At += 8 + ((Property == 4 || Property == 6) ? 4 : 0);
                        At += strnlen(reinterpret_cast<const char*>(At), End - At) + 1;
                        while (At < End && *At >= 0xF0)
                            At += *At & 0x0F;
                        continue;
                    }
                    if (Leaf == HC_LF_METHOD && At + 8 <= End)
                    {
                        At += 8;
                        At += strnlen(reinterpret_cast<const char*>(At), End - At) + 1;
                        while (At < End && *At >= 0xF0)
                            At += *At & 0x0F;
                        continue;
                    }

                    /* Nested types and the like carry no offset */
                    break;
                }

                if (!Matched)
                {
                    HcErrorComment(Out, "// <internal error> could not get find UDT child with correct offset in PDB\n");
                    return E_FAIL;
                }
                break;
            }

            case HC_TAG_ARRAY:
            {
                UINT Stride = Info.Stride;

                if (!Info.HasStride)
                {
                    if (!Describe(Unalias(Info.Element), &Element) || Element.Length > MAXUINT)
                        Stride = 0;
                    else
                        Stride = (UINT)Element.Length;
                }
                if (Stride == 0)
                {
                    HcErrorComment(Out, "// <internal error> could not get array element stride from PDB\n");
                    return E_FAIL;
                }

                Out->Printf("[%u]", Offset / Stride);
                Offset -= Stride * (Offset / Stride);
                Type = Info.Element;
                break;
            }

            case HC_TAG_BASE:
                return S_OK;

            case HC_TAG_VECTOR:
            {
                UINT Lane;

                if (!Describe(Unalias(Info.Element), &Element) || Element.Length - 1 > 0xFFFFFFFEull)
                {
                    HcErrorComment(Out, "// <internal error> could not get vector element length from PDB\n");
                    return E_FAIL;
                }
                if (Info.Count == 0)
                {
                    HcErrorComment(Out, "// <internal error> could not get vector length from PDB\n");
                    return E_FAIL;
                }

                Lane = Offset / (UINT)Element.Length;
                if (Offset != Lane * (UINT)Element.Length || Lane >= Info.Count || Lane > 3)
                {
                    HcErrorComment(Out, "// <internal error> invalid vector member\n");
                    return E_FAIL;
                }

                Out->Printf(".%c", HcComponentNames[Lane]);
                return S_OK;
            }

            case HC_TAG_MATRIX:
            {
                UINT Major;
                UINT Minor;
                UINT Row;
                UINT Column;

                if (!Describe(Unalias(Info.Element), &Element) || Element.Length - 1 > 0xFFFFFFFEull)
                {
                    HcErrorComment(Out, "// <internal error> could not get matrix element length from PDB\n");
                    return E_FAIL;
                }
                if (Info.Columns == 0)
                {
                    HcErrorComment(Out, "// <internal error> could not get matrix columns from PDB\n");
                    return E_FAIL;
                }
                if (Info.Rows == 0)
                {
                    HcErrorComment(Out, "// <internal error> could not get matrix rows from PDB\n");
                    return E_FAIL;
                }
                if (Info.Stride == 0 || Info.Columns > 4 || Info.Rows > 4)
                {
                    HcErrorComment(Out, "// <internal error> invalid matrix member\n");
                    return E_FAIL;
                }

                Major = Offset / Info.Stride;
                Minor = (Offset - Major * Info.Stride) / (UINT)Element.Length;
                Row = Info.RowMajor ? Major : Minor;
                Column = Info.RowMajor ? Minor : Major;
                if (Column >= Info.Columns || Row >= Info.Rows)
                {
                    HcErrorComment(Out, "// <internal error> invalid matrix member\n");
                    return E_FAIL;
                }

                Out->Printf("._m%u%u", Row, Column);
                return S_OK;
            }

            case HC_TAG_HLSL:
                if (Info.HlslKind != HC_HLSL_KIND_VECTOR_LIKE)
                {
                    Out->Printf("<unknown HLSL built-in %u offset %u>", Info.HlslKind, Offset);
                    return S_OK;
                }
                Out->Printf(".%c", HcComponentNames[std::min(Offset >> 2, 3u)]);
                return S_OK;

            default:
                HcErrorComment(Out, "// <internal error> unexpected data kind in PDB\n");
                return E_NOTIMPL;
        }
    }

    return E_FAIL;
}
