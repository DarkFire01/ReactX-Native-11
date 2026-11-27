/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ISO base media file format (MP4, MOV, 3GP) reading and writing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "isobmff.hpp"

/* tfhd and trun flag bits from ISO/IEC 14496-12 */
#define RX_TFHD_BASE_DATA_OFFSET 0x000001
#define RX_TFHD_DESCRIPTION_INDEX 0x000002
#define RX_TFHD_DEFAULT_DURATION 0x000008
#define RX_TFHD_DEFAULT_SIZE 0x000010
#define RX_TFHD_DEFAULT_FLAGS 0x000020
#define RX_TFHD_BASE_IS_MOOF 0x020000

#define RX_TRUN_DATA_OFFSET 0x000001
#define RX_TRUN_FIRST_FLAGS 0x000004
#define RX_TRUN_DURATION 0x000100
#define RX_TRUN_SIZE 0x000200
#define RX_TRUN_FLAGS 0x000400
#define RX_TRUN_COMPOSITION 0x000800

#define RX_SAMPLE_NON_SYNC 0x00010000

/* Parsed boxes are capped so a corrupt size cannot exhaust memory */
#define RX_MAX_HEADER_BOX (256u * 1024 * 1024)

BOOLEAN
RxReadBox(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ SIZE_T Offset,
    _Out_ RxBox* Box)
{
    UINT64 BoxSize;

    if (Offset > Size || Size - Offset < 8)
        return FALSE;

    BoxSize = RxBe32(Data + Offset);
    Box->Type = RxBe32(Data + Offset + 4);
    Box->HeaderSize = 8;
    if (BoxSize == 1)
    {
        if (Size - Offset < 16)
            return FALSE;
        BoxSize = RxBe64(Data + Offset + 8);
        Box->HeaderSize = 16;
    }
    else if (BoxSize == 0)
    {
        BoxSize = Size - Offset;
    }

    if (BoxSize < Box->HeaderSize || BoxSize > Size - Offset)
        return FALSE;

    Box->Size = (SIZE_T)BoxSize;
    return TRUE;
}

_Ret_maybenull_
const std::vector<UINT8>*
RxIsoTrack::FindEntryBox(
    _In_ UINT32 Type) const
{
    for (const RxIsoEntryBox& Entry : EntryBoxes)
    {
        if (Entry.Type == Type)
            return &Entry.Payload;
    }

    return nullptr;
}

_Ret_maybenull_
RxIsoTrack*
RxIsoMovie::FindTrack(
    _In_ UINT32 Id)
{
    for (RxIsoTrack& Track : Tracks)
    {
        if (Track.Id == Id)
            return &Track;
    }

    return nullptr;
}

VOID
RxIsoMovie::ParseSampleDescription(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Inout_ RxIsoTrack& Track)
{
    const UINT8* Entry;
    SIZE_T FieldsSize;
    SIZE_T Offset;
    RxBox Header;
    RxBox Child;
    UINT16 SoundVersion;

    /* Full box header and entry count, then the first entry */
    if (!RxReadBox(Data, Size, 8, &Header))
        return;

    Entry = Data + 8;
    Track.EntryType = Header.Type;
    Track.SampleEntry.assign(Entry, Entry + Header.Size);

    if (Track.Handler == RxFourCc('v', 'i', 'd', 'e'))
    {
        /* SampleEntry, then 16 bytes of reserved fields ahead of width and height */
        FieldsSize = 78;
        if (Header.Size < Header.HeaderSize + FieldsSize)
            return;
        Track.Width = RxBe16(Entry + Header.HeaderSize + 24);
        Track.Height = RxBe16(Entry + Header.HeaderSize + 26);
    }
    else if (Track.Handler == RxFourCc('s', 'o', 'u', 'n'))
    {
        FieldsSize = 28;
        if (Header.Size < Header.HeaderSize + FieldsSize)
            return;
        SoundVersion = RxBe16(Entry + Header.HeaderSize + 8);
        Track.Channels = RxBe16(Entry + Header.HeaderSize + 16);
        Track.SampleSize = RxBe16(Entry + Header.HeaderSize + 18);
        Track.SampleRate = RxBe32(Entry + Header.HeaderSize + 24) >> 16;

        /* QuickTime sound descriptions grow with their version */
        if (SoundVersion == 1)
            FieldsSize += 16;
        else if (SoundVersion == 2)
            FieldsSize += 36;
    }
    else
    {
        return;
    }

    Offset = Header.HeaderSize + FieldsSize;
    while (RxReadBox(Entry, Header.Size, Offset, &Child))
    {
        RxIsoEntryBox Box;

        Box.Type = Child.Type;
        Box.Payload.assign(Entry + Offset + Child.HeaderSize, Entry + Offset + Child.Size);
        Track.EntryBoxes.push_back(std::move(Box));
        Offset += Child.Size;
    }
}

VOID
RxIsoMovie::ParseSampleTable(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Inout_ RxIsoTrack& Track)
{
    struct ChunkRun
    {
        UINT32 FirstChunk;
        UINT32 SamplesPerChunk;
    };

    std::vector<std::pair<UINT32, UINT32>> TimeToSample;
    std::vector<std::pair<UINT32, INT32>> CompositionOffsets;
    std::vector<UINT32> SyncSamples;
    std::vector<UINT32> SampleSizes;
    std::vector<UINT64> ChunkOffsets;
    std::vector<ChunkRun> SampleToChunk;
    UINT32 ConstantSize = 0;
    UINT32 SampleCount = 0;
    BOOLEAN HasSyncTable = FALSE;
    SIZE_T Offset = 0;
    SIZE_T Index;
    RxBox Box;

    while (RxReadBox(Data, Size, Offset, &Box))
    {
        const UINT8* Body = Data + Offset + Box.HeaderSize;
        SIZE_T BodySize = Box.Size - Box.HeaderSize;
        UINT32 Count = (BodySize >= 8) ? RxBe32(Body + 4) : 0;
        UINT32 Entry;

        switch (Box.Type)
        {
            case RxFourCc('s', 't', 's', 'd'):
                Track.SampleDescription.assign(Data + Offset, Data + Offset + Box.Size);
                ParseSampleDescription(Body, BodySize, Track);
                break;

            case RxFourCc('s', 't', 't', 's'):
                for (Entry = 0; Entry < Count && 16 + (SIZE_T)Entry * 8 <= BodySize; Entry++)
                    TimeToSample.emplace_back(RxBe32(Body + 8 + Entry * 8), RxBe32(Body + 12 + Entry * 8));
                break;

            case RxFourCc('c', 't', 't', 's'):
                Track.HasCompositionTable = TRUE;
                for (Entry = 0; Entry < Count && 16 + (SIZE_T)Entry * 8 <= BodySize; Entry++)
                {
                    CompositionOffsets.emplace_back(RxBe32(Body + 8 + Entry * 8),
                                                    (INT32)RxBe32(Body + 12 + Entry * 8));
                }
                break;

            case RxFourCc('s', 't', 's', 's'):
                HasSyncTable = TRUE;
                for (Entry = 0; Entry < Count && 12 + (SIZE_T)Entry * 4 <= BodySize; Entry++)
                    SyncSamples.push_back(RxBe32(Body + 8 + Entry * 4));
                break;

            case RxFourCc('s', 't', 's', 'z'):
                if (BodySize < 12)
                    break;
                ConstantSize = RxBe32(Body + 4);
                SampleCount = RxBe32(Body + 8);
                if (ConstantSize == 0)
                {
                    for (Entry = 0; Entry < SampleCount && 16 + (SIZE_T)Entry * 4 <= BodySize; Entry++)
                        SampleSizes.push_back(RxBe32(Body + 12 + Entry * 4));
                    SampleCount = (UINT32)SampleSizes.size();
                }
                break;

            case RxFourCc('s', 't', 's', 'c'):
                for (Entry = 0; Entry < Count && 20 + (SIZE_T)Entry * 12 <= BodySize; Entry++)
                    SampleToChunk.push_back({ RxBe32(Body + 8 + Entry * 12), RxBe32(Body + 12 + Entry * 12) });
                break;

            case RxFourCc('s', 't', 'c', 'o'):
                for (Entry = 0; Entry < Count && 12 + (SIZE_T)Entry * 4 <= BodySize; Entry++)
                    ChunkOffsets.push_back(RxBe32(Body + 8 + Entry * 4));
                break;

            case RxFourCc('c', 'o', '6', '4'):
                for (Entry = 0; Entry < Count && 16 + (SIZE_T)Entry * 8 <= BodySize; Entry++)
                    ChunkOffsets.push_back(RxBe64(Body + 8 + Entry * 8));
                break;
        }

        Offset += Box.Size;
    }

    if (SampleCount == 0 || ChunkOffsets.empty() || SampleToChunk.empty())
        return;

    /* Walk chunks in order, using the stsc run that covers each one */
    Track.Samples.resize(SampleCount);
    {
        SIZE_T Run = 0;
        UINT32 SampleIndex = 0;
        UINT32 Chunk;
        UINT32 InChunk;
        UINT64 Position;

        for (Chunk = 1; Chunk <= ChunkOffsets.size() && SampleIndex < SampleCount; Chunk++)
        {
            while (Run + 1 < SampleToChunk.size() && SampleToChunk[Run + 1].FirstChunk <= Chunk)
                Run++;

            Position = ChunkOffsets[Chunk - 1];
            for (InChunk = 0; InChunk < SampleToChunk[Run].SamplesPerChunk && SampleIndex < SampleCount;
                 InChunk++, SampleIndex++)
            {
                RxIsoSample& Sample = Track.Samples[SampleIndex];

                Sample = {};
                Sample.Offset = Position;
                Sample.Size = ConstantSize ? ConstantSize : SampleSizes[SampleIndex];
                Sample.IsSync = !HasSyncTable;
                Position += Sample.Size;
            }
        }
        Track.Samples.resize(SampleIndex);
    }

    {
        UINT64 DecodeTime = 0;
        UINT32 Remaining;

        Index = 0;
        for (const auto& Delta : TimeToSample)
        {
            for (Remaining = Delta.first; Remaining > 0 && Index < Track.Samples.size(); Remaining--, Index++)
            {
                Track.Samples[Index].DecodeTime = DecodeTime;
                Track.Samples[Index].Duration = Delta.second;
                DecodeTime += Delta.second;
            }
        }

        Index = 0;
        for (const auto& Shift : CompositionOffsets)
        {
            for (Remaining = Shift.first; Remaining > 0 && Index < Track.Samples.size(); Remaining--, Index++)
                Track.Samples[Index].CompositionOffset = Shift.second;
        }
    }

    for (UINT32 Sync : SyncSamples)
    {
        if (Sync >= 1 && Sync <= Track.Samples.size())
            Track.Samples[Sync - 1].IsSync = TRUE;
    }
}

VOID
RxIsoMovie::ParseTrack(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Inout_ RxIsoTrack& Track)
{
    SIZE_T Offset = 0;
    SIZE_T Field;
    RxBox Box;

    while (RxReadBox(Data, Size, Offset, &Box))
    {
        const UINT8* Body = Data + Offset + Box.HeaderSize;
        SIZE_T BodySize = Box.Size - Box.HeaderSize;

        switch (Box.Type)
        {
            case RxFourCc('m', 'd', 'i', 'a'):
            case RxFourCc('m', 'i', 'n', 'f'):
            case RxFourCc('e', 'd', 't', 's'):
                ParseTrack(Body, BodySize, Track);
                break;

            case RxFourCc('s', 't', 'b', 'l'):
                ParseSampleTable(Body, BodySize, Track);
                break;

            case RxFourCc('t', 'k', 'h', 'd'):
                /* Version 1 widens the times; the 16.16 size follows the matrix */
                Field = (BodySize > 0 && Body[0] == 1) ? 20 : 12;
                if (BodySize >= Field + 4)
                    Track.Id = RxBe32(Body + Field);
                if (BodySize >= 32 && Body[0] == 1)
                    Track.PresentationDuration = RxBe64(Body + 28);
                else if (BodySize >= 24 && Body[0] == 0)
                    Track.PresentationDuration = RxBe32(Body + 20);
                Field = (BodySize > 0 && Body[0] == 1) ? 88 : 76;
                if (BodySize >= Field + 8)
                {
                    Track.PresentationWidth = RxBe32(Body + Field) >> 16;
                    Track.PresentationHeight = RxBe32(Body + Field + 4) >> 16;
                }
                break;

            case RxFourCc('m', 'd', 'h', 'd'):
                if (BodySize >= 34 && Body[0] == 1)
                {
                    Track.Timescale = RxBe32(Body + 20);
                    Track.MediaDuration = RxBe64(Body + 24);
                    Track.Language = RxBe16(Body + 32);
                }
                else if (BodySize >= 22)
                {
                    Track.Timescale = RxBe32(Body + 12);
                    Track.MediaDuration = RxBe32(Body + 16);
                    Track.Language = RxBe16(Body + 20);
                }
                break;

            case RxFourCc('h', 'd', 'l', 'r'):
                if (BodySize >= 12)
                    Track.Handler = RxBe32(Body + 8);
                break;

            case RxFourCc('e', 'l', 's', 't'):
                if (BodySize >= 8 && RxBe32(Body + 4) > 0)
                {
                    if (Body[0] == 1 && BodySize >= 24)
                        Track.EditMediaTime = (INT64)RxBe64(Body + 16);
                    else if (Body[0] == 0 && BodySize >= 16)
                        Track.EditMediaTime = (INT32)RxBe32(Body + 12);
                }
                break;
        }

        Offset += Box.Size;
    }
}

VOID
RxIsoMovie::ParseMovie(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size)
{
    SIZE_T Offset = 0;
    SIZE_T Inner;
    RxBox Box;
    RxBox Child;

    while (RxReadBox(Data, Size, Offset, &Box))
    {
        const UINT8* Body = Data + Offset + Box.HeaderSize;
        SIZE_T BodySize = Box.Size - Box.HeaderSize;

        switch (Box.Type)
        {
            case RxFourCc('m', 'v', 'h', 'd'):
                if (BodySize >= 32 && Body[0] == 1)
                {
                    MovieTimescale = RxBe32(Body + 20);
                    MovieDuration = RxBe64(Body + 24);
                }
                else if (BodySize >= 20)
                {
                    MovieTimescale = RxBe32(Body + 12);
                    MovieDuration = RxBe32(Body + 16);
                }
                break;

            case RxFourCc('t', 'r', 'a', 'k'):
            {
                RxIsoTrack Track;

                ParseTrack(Body, BodySize, Track);
                Tracks.push_back(std::move(Track));
                break;
            }

            case RxFourCc('m', 'v', 'e', 'x'):
                IsFragmented = TRUE;
                for (Inner = 0; RxReadBox(Body, BodySize, Inner, &Child); Inner += Child.Size)
                {
                    const UINT8* Trex = Body + Inner + Child.HeaderSize;
                    RxIsoTrack* Target;

                    if (Child.Type != RxFourCc('t', 'r', 'e', 'x') || Child.Size - Child.HeaderSize < 24)
                        continue;
                    Target = FindTrack(RxBe32(Trex + 4));
                    if (Target == nullptr)
                        continue;
                    Target->DefaultDuration = RxBe32(Trex + 12);
                    Target->DefaultSize = RxBe32(Trex + 16);
                    Target->DefaultFlags = RxBe32(Trex + 20);
                }
                break;
        }

        Offset += Box.Size;
    }
}

VOID
RxIsoMovie::ParseFragment(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ UINT64 MoofOffset)
{
    UINT64 NextDataOffset = MoofOffset;
    SIZE_T Offset = 0;
    RxBox Box;

    while (RxReadBox(Data, Size, Offset, &Box))
    {
        const UINT8* Traf = Data + Offset + Box.HeaderSize;
        SIZE_T TrafSize = Box.Size - Box.HeaderSize;
        RxIsoTrack* Track = nullptr;
        UINT32 Duration = 0;
        UINT32 SampleSize = 0;
        UINT32 Flags = 0;
        UINT64 BaseOffset = NextDataOffset;
        UINT64 DecodeTime = 0;
        BOOLEAN HasDecodeTime = FALSE;
        SIZE_T TrackIndex = 0;
        SIZE_T Inner;
        RxBox Child;

        Offset += Box.Size;
        if (Box.Type != RxFourCc('t', 'r', 'a', 'f'))
            continue;

        for (Inner = 0; RxReadBox(Traf, TrafSize, Inner, &Child); Inner += Child.Size)
        {
            const UINT8* Body = Traf + Inner + Child.HeaderSize;
            SIZE_T BodySize = Child.Size - Child.HeaderSize;
            UINT32 BoxFlags = (BodySize >= 4) ? (RxBe32(Body) & 0xFFFFFF) : 0;
            SIZE_T Field = 8;

            if (Child.Type == RxFourCc('t', 'f', 'h', 'd') && BodySize >= 8)
            {
                Track = FindTrack(RxBe32(Body + 4));
                if (Track == nullptr)
                    break;
                TrackIndex = Track - Tracks.data();
                Duration = Track->DefaultDuration;
                SampleSize = Track->DefaultSize;
                Flags = Track->DefaultFlags;
                BaseOffset = (BoxFlags & RX_TFHD_BASE_IS_MOOF) ? MoofOffset : NextDataOffset;

                if ((BoxFlags & RX_TFHD_BASE_DATA_OFFSET) && BodySize >= Field + 8)
                {
                    BaseOffset = RxBe64(Body + Field);
                    Field += 8;
                }
                if (BoxFlags & RX_TFHD_DESCRIPTION_INDEX)
                    Field += 4;
                if ((BoxFlags & RX_TFHD_DEFAULT_DURATION) && BodySize >= Field + 4)
                {
                    Duration = RxBe32(Body + Field);
                    Field += 4;
                }
                if ((BoxFlags & RX_TFHD_DEFAULT_SIZE) && BodySize >= Field + 4)
                {
                    SampleSize = RxBe32(Body + Field);
                    Field += 4;
                }
                if ((BoxFlags & RX_TFHD_DEFAULT_FLAGS) && BodySize >= Field + 4)
                    Flags = RxBe32(Body + Field);
            }
            else if (Child.Type == RxFourCc('t', 'f', 'd', 't') && BodySize >= 8)
            {
                DecodeTime = (Body[0] == 1 && BodySize >= 12) ? RxBe64(Body + 4) : RxBe32(Body + 4);
                HasDecodeTime = TRUE;
            }
            else if (Child.Type == RxFourCc('t', 'r', 'u', 'n') && Track != nullptr && BodySize >= 8)
            {
                UINT32 Count = RxBe32(Body + 4);
                UINT32 FirstFlags = Flags;
                BOOLEAN HasFirstFlags = FALSE;
                UINT64 Position = BaseOffset;
                UINT32 Index;

                if (!HasDecodeTime)
                    DecodeTime = FragmentEnds[TrackIndex];
                HasDecodeTime = TRUE;
                LastFragmentTrack = Track->Id;
                LastFragmentTime = DecodeTime;

                if (BoxFlags & RX_TRUN_DATA_OFFSET)
                {
                    if (BodySize < Field + 4)
                        break;
                    Position = BaseOffset + (INT32)RxBe32(Body + Field);
                    Field += 4;
                }
                if (BoxFlags & RX_TRUN_FIRST_FLAGS)
                {
                    if (BodySize < Field + 4)
                        break;
                    FirstFlags = RxBe32(Body + Field);
                    HasFirstFlags = TRUE;
                    Field += 4;
                }

                for (Index = 0; Index < Count; Index++)
                {
                    RxIsoSample Sample = {};
                    UINT32 SampleFlags = (Index == 0 && HasFirstFlags) ? FirstFlags : Flags;

                    Sample.Duration = Duration;
                    Sample.Size = SampleSize;
                    if (BoxFlags & RX_TRUN_DURATION)
                    {
                        if (BodySize < Field + 4)
                            break;
                        Sample.Duration = RxBe32(Body + Field);
                        Field += 4;
                    }
                    if (BoxFlags & RX_TRUN_SIZE)
                    {
                        if (BodySize < Field + 4)
                            break;
                        Sample.Size = RxBe32(Body + Field);
                        Field += 4;
                    }
                    if (BoxFlags & RX_TRUN_FLAGS)
                    {
                        if (BodySize < Field + 4)
                            break;
                        SampleFlags = RxBe32(Body + Field);
                        Field += 4;
                    }
                    if (BoxFlags & RX_TRUN_COMPOSITION)
                    {
                        if (BodySize < Field + 4)
                            break;
                        Sample.CompositionOffset = (INT32)RxBe32(Body + Field);
                        Field += 4;
                    }

                    Sample.Offset = Position;
                    Sample.DecodeTime = DecodeTime;
                    Sample.IsSync = (SampleFlags & RX_SAMPLE_NON_SYNC) == 0;
                    Position += Sample.Size;
                    DecodeTime += Sample.Duration;
                    Track->Samples.push_back(Sample);
                }

                FragmentEnds[TrackIndex] = DecodeTime;
                NextDataOffset = Position;
            }
        }
    }
}

BOOLEAN
RxIsoMovie::Open(
    _In_ RxContainerInput* Input,
    _Out_ std::string& Error)
{
    std::vector<UINT8> Payload;
    UINT64 FileSize = Input->GetSize();
    UINT64 Offset = 0;
    UINT64 BoxSize;
    UINT8 Header[16];
    UINT32 HeaderSize;
    UINT32 Type;
    BOOLEAN HasMovie = FALSE;
    BOOLEAN First = TRUE;

    Error.clear();
    while (Offset + 8 <= FileSize)
    {
        if (!Input->ReadAt(Offset, Header, (FileSize - Offset >= 16) ? 16 : 8))
            break;

        BoxSize = RxBe32(Header);
        Type = RxBe32(Header + 4);
        HeaderSize = 8;
        if (BoxSize == 1)
        {
            BoxSize = RxBe64(Header + 8);
            HeaderSize = 16;
        }
        else if (BoxSize == 0)
        {
            BoxSize = FileSize - Offset;
        }
        if (BoxSize < HeaderSize || BoxSize > FileSize - Offset)
        {
            /* A truncated last box still lets what came before play */
            if (First)
            {
                Error = "not an ISO media file";
                return FALSE;
            }
            break;
        }

        /* The first box of an ISO file is one of a few known types */
        if (First && Type != RxFourCc('f', 't', 'y', 'p') && Type != RxFourCc('m', 'o', 'o', 'v') &&
            Type != RxFourCc('m', 'd', 'a', 't') && Type != RxFourCc('f', 'r', 'e', 'e') &&
            Type != RxFourCc('s', 'k', 'i', 'p') && Type != RxFourCc('w', 'i', 'd', 'e') &&
            Type != RxFourCc('s', 't', 'y', 'p'))
        {
            Error = "not an ISO media file";
            return FALSE;
        }
        First = FALSE;

        if (Type == RxFourCc('f', 't', 'y', 'p') || Type == RxFourCc('m', 'o', 'o', 'v') ||
            (Type == RxFourCc('m', 'o', 'o', 'f') && HasMovie))
        {
            if (BoxSize - HeaderSize > RX_MAX_HEADER_BOX)
                break;
            Payload.resize((SIZE_T)(BoxSize - HeaderSize));
            if (!Payload.empty() && !Input->ReadAt(Offset + HeaderSize, Payload.data(), (UINT32)Payload.size()))
                break;

            if (Type == RxFourCc('f', 't', 'y', 'p') && Payload.size() >= 8)
            {
                SIZE_T Brand;

                MajorBrand = RxBe32(Payload.data());
                for (Brand = 8; Brand + 4 <= Payload.size(); Brand += 4)
                    CompatibleBrands.push_back(RxBe32(Payload.data() + Brand));
            }
            else if (Type == RxFourCc('m', 'o', 'o', 'v') && !HasMovie)
            {
                ParseMovie(Payload.data(), Payload.size());
                FragmentEnds.assign(Tracks.size(), 0);
                HasMovie = TRUE;
            }
            else if (Type == RxFourCc('m', 'o', 'o', 'f'))
            {
                ParseFragment(Payload.data(), Payload.size(), Offset);
            }
        }

        Offset += BoxSize;
    }

    if (!HasMovie)
    {
        Error = "no moov box";
        return FALSE;
    }

    return TRUE;
}

VOID
RxBoxWriter::Begin(
    _In_ UINT32 Type)
{
    OpenBoxes.push_back(Data.size());
    U32(0);
    U32(Type);
}

VOID
RxBoxWriter::BeginFull(
    _In_ UINT32 Type,
    _In_ UINT8 Version,
    _In_ UINT32 Flags)
{
    Begin(Type);
    U32(((UINT32)Version << 24) | (Flags & 0xFFFFFF));
}

VOID
RxBoxWriter::End(VOID)
{
    SIZE_T Start = OpenBoxes.back();

    OpenBoxes.pop_back();
    PatchU32(Start, (UINT32)(Data.size() - Start));
}

VOID
RxBoxWriter::U16(
    _In_ UINT16 Value)
{
    Data.push_back((UINT8)(Value >> 8));
    Data.push_back((UINT8)Value);
}

VOID
RxBoxWriter::U32(
    _In_ UINT32 Value)
{
    U16((UINT16)(Value >> 16));
    U16((UINT16)Value);
}

VOID
RxBoxWriter::U64(
    _In_ UINT64 Value)
{
    U32((UINT32)(Value >> 32));
    U32((UINT32)Value);
}

VOID
RxBoxWriter::Bytes(
    _In_reads_bytes_(Size) const VOID* Buffer,
    _In_ SIZE_T Size)
{
    const UINT8* Bytes = static_cast<const UINT8*>(Buffer);

    Data.insert(Data.end(), Bytes, Bytes + Size);
}

VOID
RxBoxWriter::PatchU32(
    _In_ SIZE_T Offset,
    _In_ UINT32 Value)
{
    Data[Offset] = (UINT8)(Value >> 24);
    Data[Offset + 1] = (UINT8)(Value >> 16);
    Data[Offset + 2] = (UINT8)(Value >> 8);
    Data[Offset + 3] = (UINT8)Value;
}
