/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MSF container and program database streams of a shader's SPDB chunk
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "spdb.hpp"

#define HC_MSF_BLOCK 512u
#define HC_MSF_SIGNATURE "Microsoft C/C++ MSF 7.00\r\n\x1a" "DS\0\0\0"

/* Stream versions and signatures the reader checks */
#define HC_PDB_INFO_VERSION 20000404u
#define HC_PDB_FEATURE_VC140 20140508u
#define HC_PDB_DBI_VERSION 19990903u
#define HC_PDB_TPI_VERSION 20040203u
#define HC_PDB_SOURCE_VERSION 19980827u
#define HC_PDB_SECTION_CONTRIB_V60 0xF12EBA2Du
#define HC_PDB_HASH_VERSION 0xF12F091Au
#define HC_PDB_NAMES_MAGIC 0xEFFEEFFEu
#define HC_PDB_TYPE_BUCKETS 0x3FFFFu
#define HC_PDB_GLOBAL_BUCKETS 4096u
#define HC_PDB_TYPE_INDEX_CHUNK 8192u
#define HC_PDB_CODE_CHARACTERISTICS 0x60000020u

VOID
HcCvBuffer::Ushort(
    _In_ UINT Value)
{
    Data.push_back((BYTE)Value);
    Data.push_back((BYTE)(Value >> 8));
}

VOID
HcCvBuffer::Uint(
    _In_ UINT Value)
{
    for (UINT Shift = 0; Shift < 32; Shift += 8)
        Data.push_back((BYTE)(Value >> Shift));
}

VOID
HcCvBuffer::Bytes(
    _In_reads_bytes_(Size) const void* Source,
    _In_ SIZE_T Size)
{
    const BYTE* From = static_cast<const BYTE*>(Source);

    Data.insert(Data.end(), From, From + Size);
}

VOID
HcCvBuffer::String(
    _In_ const std::string& Text)
{
    Data.insert(Data.end(), Text.begin(), Text.end());
    Data.push_back(0);
}

/* Type records pad with LF_PAD bytes, everything else with zeros */
VOID
HcCvBuffer::PadTo4(
    _In_ BOOL Filler)
{
    while (Data.size() & 3)
        Data.push_back(Filler ? (BYTE)(0xF0 | (4 - (Data.size() & 3))) : 0);
}

VOID
HcCvBuffer::PutUint(
    _In_ SIZE_T Offset,
    _In_ UINT Value)
{
    memcpy(&Data[Offset], &Value, sizeof(Value));
}

VOID
HcCvBuffer::PutUshort(
    _In_ SIZE_T Offset,
    _In_ UINT Value)
{
    USHORT Short = (USHORT)Value;

    memcpy(&Data[Offset], &Short, sizeof(Short));
}

/* The case folding dword hash the database uses for names */
static UINT
HcPdbHash(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size,
    _In_ UINT Modulus)
{
    UINT Value = 0;
    SIZE_T Offset = 0;

    for (; Offset + 4 <= Size; Offset += 4)
        Value ^= HcReadUint(Data + Offset);
    if (Size & 2)
    {
        Value ^= HcReadUshort(Data + Offset);
        Offset += 2;
    }
    if (Size & 1)
        Value ^= Data[Offset];

    Value |= 0x20202020;
    Value ^= Value >> 11;
    Value ^= Value >> 16;
    return Value % Modulus;
}

static UINT
HcPdbHashText(
    _In_ const std::string& Text,
    _In_ UINT Modulus)
{
    return HcPdbHash(reinterpret_cast<const BYTE*>(Text.data()), Text.size(), Modulus);
}

/* Reflected CRC-32 without the usual pre and post inversion */
static UINT
HcPdbCrc(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size)
{
    UINT Crc = 0;

    for (SIZE_T Index = 0; Index < Size; Index++)
    {
        Crc ^= Data[Index];
        for (UINT Bit = 0; Bit < 8; Bit++)
            Crc = (Crc >> 1) ^ ((Crc & 1) ? 0xEDB88320u : 0);
    }

    return Crc;
}

static std::string
HcPdbLower(
    _In_ const std::string& Text)
{
    std::string Lower = Text;

    for (CHAR& Character : Lower)
    {
        if (Character >= 'A' && Character <= 'Z')
            Character = (CHAR)(Character - 'A' + 'a');
    }

    return Lower;
}

/* String table of the /names stream with its open addressed index */
class HcPdbNames
{
public:
    HcPdbNames(VOID) : Buffer(1, 0), Buckets(1, 0) {}

    UINT
    Add(
        _In_ const std::string& Text)
    {
        UINT Slot = HcPdbHashText(Text, 0xFFFFFFFF) % (UINT)Buckets.size();
        UINT Offset;

        while (Buckets[Slot] != 0)
        {
            if (strcmp(reinterpret_cast<const char*>(&Buffer[Buckets[Slot]]), Text.c_str()) == 0)
                return Buckets[Slot];
            Slot = (Slot + 1) % (UINT)Buckets.size();
        }

        Offset = (UINT)Buffer.size();
        Buffer.insert(Buffer.end(), Text.begin(), Text.end());
        Buffer.push_back(0);
        Buckets[Slot] = Offset;
        Count++;
        if (Count > (3 * (UINT)Buckets.size()) / 4)
            Rehash((3 * (UINT)Buckets.size()) / 2 + 1);
        return Offset;
    }

    VOID
    Save(
        _Inout_ HcCvBuffer& Out) const
    {
        Out.Uint(HC_PDB_NAMES_MAGIC);
        Out.Uint(1);
        Out.Uint((UINT)Buffer.size());
        Out.Bytes(Buffer.data(), Buffer.size());
        Out.Uint((UINT)Buckets.size());
        for (UINT Bucket : Buckets)
            Out.Uint(Bucket);
        Out.Uint(Count);
    }

private:
    VOID
    Rehash(
        _In_ UINT Size)
    {
        std::vector<UINT> Old;

        Old.swap(Buckets);
        Buckets.assign(Size, 0);
        for (UINT Offset : Old)
        {
            UINT Slot;

            if (Offset == 0)
                continue;
            Slot = HcPdbHashText(reinterpret_cast<const char*>(&Buffer[Offset]), 0xFFFFFFFF) % Size;
            while (Buckets[Slot] != 0)
                Slot = (Slot + 1) % Size;
            Buckets[Slot] = Offset;
        }
    }

    std::vector<BYTE> Buffer;
    std::vector<UINT> Buckets;
    UINT Count = 0;
};

/* Hash map serialized with present and deleted bit sets, the layout of the info and source header maps */
class HcPdbMap
{
public:
    VOID
    Add(
        _In_ UINT Hash,
        _In_ UINT Key,
        _In_ const std::vector<BYTE>& Value)
    {
        Place({ Hash, Key, Value });
        Count++;
        if (Count >= (2 * (UINT)Slots.size()) / 3 + 1)
        {
            std::vector<HC_ENTRY> Old;

            Old.swap(Slots);
            Slots.resize(2 * ((2 * (UINT)Old.size()) / 3) + 2);
            for (HC_ENTRY& Entry : Old)
            {
                if (Entry.Used)
                    Place(Entry);
            }
        }
    }

    VOID
    Save(
        _Inout_ HcCvBuffer& Out) const
    {
        UINT Words = 0;

        for (UINT Index = 0; Index < Slots.size(); Index++)
        {
            if (Slots[Index].Used)
                Words = Index / 32 + 1;
        }

        Out.Uint(Count);
        Out.Uint((UINT)Slots.size());
        Out.Uint(Words);
        for (UINT Word = 0; Word < Words; Word++)
        {
            UINT Bits = 0;

            for (UINT Bit = 0; Bit < 32 && Word * 32 + Bit < Slots.size(); Bit++)
            {
                if (Slots[Word * 32 + Bit].Used)
                    Bits |= 1u << Bit;
            }
            Out.Uint(Bits);
        }

        Out.Uint(0);
        for (const HC_ENTRY& Entry : Slots)
        {
            if (!Entry.Used)
                continue;
            Out.Uint(Entry.Key);
            Out.Bytes(Entry.Value.data(), Entry.Value.size());
        }
    }

private:
    struct HC_ENTRY
    {
        UINT Hash = 0;
        UINT Key = 0;
        std::vector<BYTE> Value;
        BOOL Used = FALSE;
    };

    VOID
    Place(
        _In_ HC_ENTRY Entry)
    {
        UINT Slot = Entry.Hash % (UINT)Slots.size();

        while (Slots[Slot].Used)
            Slot = (Slot + 1) % (UINT)Slots.size();
        Entry.Used = TRUE;
        Slots[Slot] = std::move(Entry);
    }

    std::vector<HC_ENTRY> Slots = std::vector<HC_ENTRY>(1);
    UINT Count = 0;
};

/* Streams of the file in their final numbering, plus the named stream table */
class HcPdbStreams
{
public:
    UINT
    Add(
        _In_ std::vector<BYTE> Bytes)
    {
        Streams.push_back(std::move(Bytes));
        return (UINT)Streams.size() - 1;
    }

    UINT
    AddNamed(
        _In_ const std::string& Name,
        _In_ std::vector<BYTE> Bytes)
    {
        UINT Index = Add(std::move(Bytes));
        UINT Offset = (UINT)NameBuffer.size();
        std::vector<BYTE> Value(4);

        NameBuffer.insert(NameBuffer.end(), Name.begin(), Name.end());
        NameBuffer.push_back(0);
        memcpy(Value.data(), &Index, sizeof(Index));
        NamedMap.Add(HcPdbHashText(Name, 0xFFFFFFFF) & 0xFFFF, Offset, Value);
        return Index;
    }

    VOID
    SaveNamed(
        _Inout_ HcCvBuffer& Out) const
    {
        Out.Uint((UINT)NameBuffer.size());
        Out.Bytes(NameBuffer.data(), NameBuffer.size());
        NamedMap.Save(Out);
        Out.Uint(0);
    }

    std::vector<std::vector<BYTE>> Streams;

private:
    std::vector<BYTE> NameBuffer;
    HcPdbMap NamedMap;
};

/* Type or id stream header followed by the records, and the hash stream that indexes them */
static VOID
HcPdbBuildTypes(
    _In_ const std::vector<std::vector<BYTE>>& Records,
    _In_ UINT HashStream,
    _Inout_ HcCvBuffer& Out,
    _Inout_ HcCvBuffer& Hash)
{
    HcCvBuffer Offsets;
    UINT RecordBytes = 0;
    UINT LastIndexed = 0;
    BOOL AnyIndexed = FALSE;

    for (UINT Index = 0; Index < Records.size(); Index++)
    {
        const std::vector<BYTE>& Record = Records[Index];
        USHORT Leaf = HcReadUshort(Record.data() + 2);
        UINT Value;

        /* Named user types that are full definitions hash by name, the rest by content */
        if (Leaf == HC_CV_LF_STRUCTURE && (HcReadUshort(Record.data() + 6) & 0x180) == 0)
        {
            const char* Name = reinterpret_cast<const char*>(Record.data() + 22);

            Value = HcPdbHash(reinterpret_cast<const BYTE*>(Name), strlen(Name), HC_PDB_TYPE_BUCKETS);
        }
        else
        {
            Value = HcPdbCrc(Record.data(), Record.size()) % HC_PDB_TYPE_BUCKETS;
        }
        Hash.Uint(Value);

        if (!AnyIndexed || RecordBytes - LastIndexed >= HC_PDB_TYPE_INDEX_CHUNK)
        {
            Offsets.Uint(0x1000 + Index);
            Offsets.Uint(RecordBytes);
            LastIndexed = RecordBytes;
            AnyIndexed = TRUE;
        }
        RecordBytes += (UINT)Record.size();
    }

    Out.Uint(HC_PDB_TPI_VERSION);
    Out.Uint(56);
    Out.Uint(0x1000);
    Out.Uint(0x1000 + (UINT)Records.size());
    Out.Uint(RecordBytes);
    Out.Ushort(HashStream);
    Out.Ushort(0xFFFF);
    Out.Uint(4);
    Out.Uint(HC_PDB_TYPE_BUCKETS);
    Out.Uint(0);
    Out.Uint(Hash.Size());
    Out.Uint(Hash.Size());
    Out.Uint(Offsets.Size());
    Out.Uint(Hash.Size() + Offsets.Size());
    Out.Uint(0);
    for (const std::vector<BYTE>& Record : Records)
        Out.Bytes(Record.data(), Record.size());

    Hash.Bytes(Offsets.Data.data(), Offsets.Size());
}

/* Global symbol hash over the records of the symbol record stream */
static VOID
HcPdbBuildGlobalHash(
    _In_ const std::vector<std::pair<UINT, std::string>>& Records,
    _Inout_ HcCvBuffer& Out)
{
    std::vector<UINT> Order(Records.size());
    std::vector<UINT> Buckets(Records.size());
    UINT Bitmap[(HC_PDB_GLOBAL_BUCKETS + 32) / 32] = {};
    HcCvBuffer Starts;

    for (UINT Index = 0; Index < Records.size(); Index++)
    {
        Order[Index] = Index;
        Buckets[Index] = HcPdbHashText(Records[Index].second, HC_PDB_GLOBAL_BUCKETS);
    }
    std::stable_sort(Order.begin(), Order.end(), [&](UINT Left, UINT Right) { return Buckets[Left] < Buckets[Right]; });

    Out.Uint(0xFFFFFFFF);
    Out.Uint(HC_PDB_HASH_VERSION);
    Out.Uint((UINT)Records.size() * 8);
    if (Records.empty())
    {
        Out.Uint(0);
        return;
    }

    for (UINT Position = 0; Position < Order.size(); Position++)
    {
        UINT Bucket = Buckets[Order[Position]];

        if (Position == 0 || Buckets[Order[Position - 1]] != Bucket)
        {
            Bitmap[Bucket / 32] |= 1u << (Bucket % 32);
            Starts.Uint(Position * 12);
        }
    }

    Out.Uint(sizeof(Bitmap) + Starts.Size());
    for (UINT Index : Order)
    {
        Out.Uint(Records[Index].first + 1);
        Out.Uint(1);
    }
    Out.Bytes(Bitmap, sizeof(Bitmap));
    Out.Bytes(Starts.Data.data(), Starts.Size());
}

/* A fresh pseudo random identity for the info stream */
static VOID
HcPdbMakeGuid(
    _In_ const HC_PDB_CONTENT& Content,
    _Out_writes_bytes_(16) BYTE* Guid)
{
    HcCvBuffer Seed;
    LARGE_INTEGER Counter;
    FILETIME Now;

    QueryPerformanceCounter(&Counter);
    GetSystemTimeAsFileTime(&Now);
    Seed.Bytes(&Counter, sizeof(Counter));
    Seed.Bytes(&Now, sizeof(Now));
    Seed.Uint(GetCurrentProcessId());
    Seed.Uint(GetCurrentThreadId());
    for (const HC_PDB_SOURCE_FILE& File : Content.Files)
        Seed.String(File.Name);
    HcHashMd5(Seed.Data.data(), Seed.Size(), Guid);

    /* Version 4 layout */
    Guid[7] = (BYTE)((Guid[7] & 0x0F) | 0x40);
    Guid[8] = (BYTE)((Guid[8] & 0x3F) | 0x80);
}

/* Lays the streams out in blocks behind the header and free block maps, directory last */
static VOID
HcPdbLayout(
    _In_ const std::vector<std::vector<BYTE>>& Streams,
    _Out_ std::vector<BYTE>& File)
{
    std::vector<std::vector<UINT>> Blocks(Streams.size());
    std::vector<UINT> DirectoryBlocks;
    HcCvBuffer Directory;
    UINT Next = 3;
    UINT MapBlock;

    auto Allocate = [&]() -> UINT
    {
        /* Every interval of a block's worth of blocks starts with two free block map blocks */
        while ((Next % HC_MSF_BLOCK) == 1 || (Next % HC_MSF_BLOCK) == 2)
            Next++;
        return Next++;
    };

    for (UINT Index = 0; Index < Streams.size(); Index++)
    {
        for (UINT Offset = 0; Offset < Streams[Index].size(); Offset += HC_MSF_BLOCK)
            Blocks[Index].push_back(Allocate());
    }

    Directory.Uint((UINT)Streams.size());
    for (const std::vector<BYTE>& Stream : Streams)
        Directory.Uint((UINT)Stream.size());
    for (const std::vector<UINT>& List : Blocks)
    {
        for (UINT Block : List)
            Directory.Uint(Block);
    }

    for (UINT Offset = 0; Offset < Directory.Size(); Offset += HC_MSF_BLOCK)
        DirectoryBlocks.push_back(Allocate());
    MapBlock = Allocate();

    File.assign((SIZE_T)Next * HC_MSF_BLOCK, 0);
    for (UINT Index = 0; Index < Streams.size(); Index++)
    {
        for (UINT Piece = 0; Piece < Blocks[Index].size(); Piece++)
        {
            UINT Offset = Piece * HC_MSF_BLOCK;
            UINT Take = std::min(HC_MSF_BLOCK, (UINT)Streams[Index].size() - Offset);

            memcpy(&File[(SIZE_T)Blocks[Index][Piece] * HC_MSF_BLOCK], Streams[Index].data() + Offset, Take);
        }
    }
    for (UINT Piece = 0; Piece < DirectoryBlocks.size(); Piece++)
    {
        UINT Offset = Piece * HC_MSF_BLOCK;
        UINT Take = std::min(HC_MSF_BLOCK, Directory.Size() - Offset);

        memcpy(&File[(SIZE_T)DirectoryBlocks[Piece] * HC_MSF_BLOCK], Directory.Data.data() + Offset, Take);
    }
    for (UINT Piece = 0; Piece < DirectoryBlocks.size(); Piece++)
        memcpy(&File[(SIZE_T)MapBlock * HC_MSF_BLOCK + 4 * Piece], &DirectoryBlocks[Piece], sizeof(UINT));

    /* Free block maps: a set bit is a free block; the previous directory counts as free like after a commit */
    for (UINT Interval = 0; Interval * HC_MSF_BLOCK < Next; Interval++)
    {
        BYTE* Map = &File[((SIZE_T)Interval * HC_MSF_BLOCK + 1) * HC_MSF_BLOCK];
        UINT First = Interval * HC_MSF_BLOCK * 8;

        memset(Map, 0xFF, HC_MSF_BLOCK);
        for (UINT Bit = 0; Bit < HC_MSF_BLOCK * 8 && First + Bit < Next; Bit++)
        {
            if (std::find(Blocks[0].begin(), Blocks[0].end(), First + Bit) == Blocks[0].end())
                Map[Bit / 8] &= (BYTE)~(1u << (Bit % 8));
        }
    }

    memcpy(File.data(), HC_MSF_SIGNATURE, 32);
    {
        UINT Header[5] = { HC_MSF_BLOCK, 1, Next, Directory.Size(), 0 };

        memcpy(&File[32], Header, sizeof(Header));
        memcpy(&File[52], &MapBlock, sizeof(MapBlock));
    }
}

HRESULT
HcWriteShaderPdb(
    _In_ const HC_PDB_CONTENT& Content,
    _Out_ std::vector<BYTE>& File)
{
    HcPdbStreams Out;
    HcPdbNames Names;
    HcPdbMap Sources;
    HcCvBuffer Info;
    HcCvBuffer Dbi;
    HcCvBuffer ModuleInfo;
    HcCvBuffer Checksums;
    HcCvBuffer Module;
    HcCvBuffer FileInfo;
    HcCvBuffer Records;
    HcCvBuffer GlobalRefs;
    std::vector<std::pair<UINT, std::string>> RecordNames;
    std::vector<UINT> FileNames;
    UINT NamesStream;
    UINT ModuleStream;
    UINT HeaderStream;
    UINT GlobalStream;
    UINT PublicStream;
    UINT RecordStream;
    UINT SectionStream;
    BYTE Guid[16];
    FILETIME Now;

    File.clear();
    GetSystemTimeAsFileTime(&Now);
    HcPdbMakeGuid(Content, Guid);

    /* Fixed streams first, then the named ones in the order they come to exist */
    {
        HcCvBuffer Previous;

        /* Directory of the empty file as it stood when the database was first committed */
        Previous.Uint(6);
        Previous.Uint(0x20);
        Previous.Uint(0x3C);
        Previous.Uint(0);
        Previous.Uint(0x40);
        Previous.Uint(0);
        Previous.Uint(0);
        Previous.Uint(3);
        Previous.Uint(5);
        Previous.Uint(6);
        Out.Add(std::move(Previous.Data));
    }
    Out.Add({});
    Out.Add({});
    Out.Add({});
    Out.Add({});
    Out.AddNamed("/LinkInfo", {});
    Out.AddNamed("/TMCache", {});
    NamesStream = Out.AddNamed("/names", {});
    HeaderStream = Out.AddNamed("/src/headerblock", {});

    /* Injected sources, then the module's checksums naming the same strings */
    for (const HC_PDB_SOURCE_FILE& Source : Content.Files)
    {
        std::string Lower = HcPdbLower(Source.Name);
        UINT NameIndex = Names.Add(Source.Name);
        UINT ObjectIndex = Names.Add("");
        UINT VirtualIndex = Names.Add(Lower);
        HcCvBuffer Header;
        BYTE Digest[16];

        Header.Uint(40);
        Header.Uint(HC_PDB_SOURCE_VERSION);
        Header.Uint(HcPdbCrc(reinterpret_cast<const BYTE*>(Source.Text.data()), Source.Text.size()));
        Header.Uint((UINT)Source.Text.size());
        Header.Uint(NameIndex);
        Header.Uint(ObjectIndex);
        Header.Uint(VirtualIndex);
        Header.Uint(0);
        Header.Uint(0);
        Header.Uint(0);
        Sources.Add(VirtualIndex, VirtualIndex, Header.Data);

        Out.AddNamed("/src/files/" + Lower, std::vector<BYTE>(Source.Text.begin(), Source.Text.end()));
        FileNames.push_back(NameIndex);

        HcHashMd5(reinterpret_cast<const BYTE*>(Source.Text.data()), (UINT)Source.Text.size(), Digest);
        Checksums.Uint(NameIndex);
        Checksums.Byte(16);
        Checksums.Byte(1);
        Checksums.Bytes(Digest, sizeof(Digest));
        Checksums.PadTo4(FALSE);
    }

    /* The string table subsection the compiler hands over carries names and text alike */
    for (const HC_PDB_SOURCE_FILE& Source : Content.Files)
    {
        Names.Add(Source.Name);
        Names.Add(Source.Text);
    }

    /* Module stream: symbols, checksums, lines, inlinee lines, then the global references */
    Module.Uint(4);
    Module.Bytes(Content.Symbols.data(), Content.Symbols.size());
    {
        UINT LineStart = Module.Size();

        Module.Uint(HC_CV_SUB_CHECKSUMS);
        Module.Uint(Checksums.Size());
        Module.Bytes(Checksums.Data.data(), Checksums.Size());
        if (!Content.Lines.empty())
        {
            Module.Uint(HC_CV_SUB_LINES);
            Module.Uint((UINT)Content.Lines.size());
            Module.Bytes(Content.Lines.data(), Content.Lines.size());
            Module.PadTo4(FALSE);
        }
        Module.Uint(HC_CV_SUB_INLINEE_LINES);
        Module.Uint((UINT)Content.Inlinees.size());
        Module.Bytes(Content.Inlinees.data(), Content.Inlinees.size());
        Module.PadTo4(FALSE);

        /* Procedures get a reference record; data symbols move over as they are */
        for (UINT Offset = 0; Offset + 4 <= Content.Symbols.size();)
        {
            USHORT Length = HcReadUshort(&Content.Symbols[Offset]);
            USHORT Kind = HcReadUshort(&Content.Symbols[Offset + 2]);

            if (Kind == HC_CV_S_GPROC32)
            {
                std::string Name = reinterpret_cast<const char*>(&Content.Symbols[Offset + 39]);
                UINT Start = Records.Size();

                RecordNames.push_back({ Start, Name });
                GlobalRefs.Uint(Start);
                Records.Ushort(0);
                Records.Ushort(HC_CV_S_PROCREF);
                Records.Uint(0);
                Records.Uint(4 + Offset);
                Records.Ushort(1);
                Records.String(Name);
                Records.PadTo4(FALSE);
                Records.PutUshort(Start, Records.Size() - Start - 2);

                /* Skip to the end of the procedure */
                Offset = HcReadUint(&Content.Symbols[Offset + 8]) - 4;
                continue;
            }
            Offset += 2 + Length;
        }

        for (UINT Offset = 0; Offset + 4 <= Content.Globals.size();)
        {
            USHORT Length = HcReadUshort(&Content.Globals[Offset]);

            RecordNames.push_back({ Records.Size(), reinterpret_cast<const char*>(&Content.Globals[Offset + 20]) });
            GlobalRefs.Uint(Records.Size());
            Records.Bytes(&Content.Globals[Offset], 2 + Length);
            Offset += 2 + Length;
        }

        Module.Uint(GlobalRefs.Size());
        Module.Bytes(GlobalRefs.Data.data(), GlobalRefs.Size());

        ModuleInfo.Uint(0);
        ModuleInfo.Ushort(1);
        ModuleInfo.Ushort(0);
        ModuleInfo.Uint(0);
        ModuleInfo.Uint(Content.CodeSize);
        ModuleInfo.Uint(HC_PDB_CODE_CHARACTERISTICS);
        ModuleInfo.Ushort(0);
        ModuleInfo.Ushort(0);
        ModuleInfo.Uint(0);
        ModuleInfo.Uint(0);
        ModuleInfo.Ushort(2);
        ModuleInfo.Ushort(0);
        ModuleInfo.Uint(4 + (UINT)Content.Symbols.size());
        ModuleInfo.Uint(0);
        ModuleInfo.Uint(Module.Size() - LineStart - 4 - GlobalRefs.Size());
        ModuleInfo.Ushort((UINT)Content.Files.size());
        ModuleInfo.Ushort(0);
        ModuleInfo.Uint(0);
        ModuleInfo.Uint(0);
        ModuleInfo.Uint(0);
        ModuleInfo.String(Content.ModuleName);
        ModuleInfo.String("none");
        ModuleInfo.PadTo4(FALSE);
    }

    ModuleStream = Out.Add(std::move(Module.Data));
    ModuleInfo.PutUshort(34, ModuleStream);

    /* Types and ids with their hash streams; the undone line table stream sits between them */
    {
        HcCvBuffer Types;
        HcCvBuffer TypeHash;
        HcCvBuffer Ids;
        HcCvBuffer IdHash;
        UINT TypeHashStream = (UINT)Out.Streams.size();
        UINT IdHashStream = TypeHashStream + 2;

        HcPdbBuildTypes(Content.Types, TypeHashStream, Types, TypeHash);
        HcPdbBuildTypes(Content.Ids, IdHashStream, Ids, IdHash);
        Out.Add(std::move(TypeHash.Data));
        Out.AddNamed("/UDTSRCLINEUNDONE", {});
        Out.Add(std::move(IdHash.Data));
        Out.Streams[2] = std::move(Types.Data);
        Out.Streams[4] = std::move(Ids.Data);
    }

    {
        HcCvBuffer Section;
        static const char Name[8] = "D3DSHDR";

        Section.Bytes(Name, sizeof(Name));
        Section.Uint(Content.CodeSize);
        for (UINT Index = 0; Index < 7; Index++)
            Section.Uint(0);
        Section.Uint(HC_PDB_CODE_CHARACTERISTICS);
        SectionStream = Out.Add(std::move(Section.Data));
    }

    {
        HcCvBuffer Global;
        HcCvBuffer Public;

        HcPdbBuildGlobalHash(RecordNames, Global);
        Public.Uint(16);
        for (UINT Index = 0; Index < 6; Index++)
            Public.Uint(0);
        HcPdbBuildGlobalHash({}, Public);
        GlobalStream = Out.Add(std::move(Global.Data));
        PublicStream = Out.Add(std::move(Public.Data));
        RecordStream = Out.Add(std::move(Records.Data));
    }

    /* Names and source headers are complete now */
    {
        HcCvBuffer Table;
        HcCvBuffer Header;

        Names.Save(Table);
        Out.Streams[NamesStream] = std::move(Table.Data);

        Header.Uint(HC_PDB_SOURCE_VERSION);
        Header.Uint(0);
        Header.Bytes(&Now, sizeof(Now));
        Header.Uint(1);
        for (UINT Index = 0; Index < 11; Index++)
            Header.Uint(0);
        Sources.Save(Header);
        Header.PutUint(4, Header.Size());
        Out.Streams[HeaderStream] = std::move(Header.Data);
    }

    /* File info for the one module */
    FileInfo.Ushort(1);
    FileInfo.Ushort((UINT)Content.Files.size());
    FileInfo.Ushort(0);
    FileInfo.Ushort((UINT)Content.Files.size());
    {
        UINT Offset = 0;

        for (const HC_PDB_SOURCE_FILE& Source : Content.Files)
        {
            FileInfo.Uint(Offset);
            Offset += (UINT)Source.Name.size() + 1;
        }
        for (const HC_PDB_SOURCE_FILE& Source : Content.Files)
            FileInfo.String(Source.Name);
        FileInfo.PadTo4(FALSE);
    }

    {
        HcCvBuffer Contributions;
        HcCvBuffer SectionMap;
        HcCvBuffer EditInfo;
        HcPdbNames NoNames;

        Contributions.Uint(HC_PDB_SECTION_CONTRIB_V60);
        Contributions.Bytes(&ModuleInfo.Data[4], 28);

        SectionMap.Ushort(2);
        SectionMap.Ushort(2);
        SectionMap.Ushort(7);
        SectionMap.Ushort(0);
        SectionMap.Ushort(0);
        SectionMap.Ushort(1);
        SectionMap.Ushort(0xFFFF);
        SectionMap.Ushort(0xFFFF);
        SectionMap.Uint(0);
        SectionMap.Uint(Content.CodeSize);
        SectionMap.Ushort(0x208);
        SectionMap.Ushort(0);
        SectionMap.Ushort(0);
        SectionMap.Ushort(0);
        SectionMap.Ushort(0xFFFF);
        SectionMap.Ushort(0xFFFF);
        SectionMap.Uint(0);
        SectionMap.Uint(0xFFFFFFFF);

        NoNames.Save(EditInfo);

        Dbi.Uint(0xFFFFFFFF);
        Dbi.Uint(HC_PDB_DBI_VERSION);
        Dbi.Uint(1);
        Dbi.Ushort(GlobalStream);
        Dbi.Ushort(0x8E26);
        Dbi.Ushort(PublicStream);
        Dbi.Ushort(0x8179);
        Dbi.Ushort(RecordStream);
        Dbi.Ushort(0x64);
        Dbi.Uint(ModuleInfo.Size());
        Dbi.Uint(Contributions.Size());
        Dbi.Uint(SectionMap.Size());
        Dbi.Uint(FileInfo.Size());
        Dbi.Uint(0);
        Dbi.Uint(0);
        Dbi.Uint(24);
        Dbi.Uint(EditInfo.Size());
        Dbi.Ushort(0);
        Dbi.Ushort(0);
        Dbi.Uint(0);
        Dbi.Bytes(ModuleInfo.Data.data(), ModuleInfo.Size());
        Dbi.Bytes(Contributions.Data.data(), Contributions.Size());
        Dbi.Bytes(SectionMap.Data.data(), SectionMap.Size());
        Dbi.Bytes(FileInfo.Data.data(), FileInfo.Size());
        Dbi.Bytes(EditInfo.Data.data(), EditInfo.Size());

        /* Optional debug header: only the section header stream is present */
        for (UINT Index = 0; Index < 12; Index++)
            Dbi.Ushort(Index == 5 ? SectionStream : 0xFFFF);
        Out.Streams[3] = std::move(Dbi.Data);
    }

    Info.Uint(HC_PDB_INFO_VERSION);
    {
        ULARGE_INTEGER Ticks;

        /* Seconds since 1970 like a time stamp */
        Ticks.LowPart = Now.dwLowDateTime;
        Ticks.HighPart = Now.dwHighDateTime;
        Info.Uint((UINT)((Ticks.QuadPart - 116444736000000000ull) / 10000000ull));
    }
    Info.Uint(1);
    Info.Bytes(Guid, sizeof(Guid));
    Out.SaveNamed(Info);
    Info.Uint(HC_PDB_FEATURE_VC140);
    Out.Streams[1] = std::move(Info.Data);

    HcPdbLayout(Out.Streams, File);
    return S_OK;
}
