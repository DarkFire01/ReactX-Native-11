/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Codec configuration records carried by the containers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "codecconfig.hpp"
#include "bitreader.hpp"

static
UINT32
RxNalLength16(
    _In_reads_bytes_(2) const UINT8* Data)
{
    return ((UINT32)Data[0] << 8) | Data[1];
}

BOOLEAN
RxParseAvcConfig(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ std::vector<UINT8>& ParameterSets,
    _Out_ UINT32* LengthSize,
    _Out_ std::string& Error)
{
    static const UINT8 StartCode[4] = { 0, 0, 0, 1 };
    RxNalConfig Record;

    ParameterSets.clear();
    *LengthSize = 4;

    if (!RxReadAvcRecord(Config, Size, &Record))
    {
        Error = "avcC record is missing or malformed";
        return FALSE;
    }

    *LengthSize = Record.LengthSize;
    for (const std::vector<UINT8>& Unit : Record.Units)
    {
        ParameterSets.insert(ParameterSets.end(), StartCode, StartCode + 4);
        ParameterSets.insert(ParameterSets.end(), Unit.begin(), Unit.end());
    }

    return TRUE;
}

BOOLEAN
RxParseAv1Config(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ std::vector<UINT8>& ConfigObus,
    _Out_ std::string& Error)
{
    ConfigObus.clear();

    /* marker bit and version 1 make the first byte 0x81 */
    if (Size < 4 || Config[0] != 0x81)
    {
        Error = "av1C record is missing or malformed";
        return FALSE;
    }

    ConfigObus.assign(Config + 4, Config + Size);
    return TRUE;
}

VOID
RxAppendAnnexB(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ UINT32 LengthSize,
    _Inout_ std::vector<UINT8>& Out)
{
    SIZE_T Offset = 0;
    UINT32 Length;
    UINT32 Byte;

    while (Offset + LengthSize <= Size)
    {
        Length = 0;
        for (Byte = 0; Byte < LengthSize; Byte++)
            Length = (Length << 8) | Data[Offset + Byte];
        Offset += LengthSize;
        if (Length == 0 || Length > Size - Offset)
            break;

        Out.push_back(0);
        Out.push_back(0);
        Out.push_back(1);
        Out.insert(Out.end(), Data + Offset, Data + Offset + Length);
        Offset += Length;
    }
}

/* Reads Count units each led by a 16 bit length; FALSE when one overruns the record */
static
BOOLEAN
RxReadNalUnits(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Inout_ SIZE_T* Offset,
    _In_ UINT32 Count,
    _Inout_ RxNalConfig* Record)
{
    UINT32 Length;
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (*Offset + 2 > Size)
            return FALSE;
        Length = RxNalLength16(Config + *Offset);
        *Offset += 2;
        if (Length > Size - *Offset)
            return FALSE;
        Record->Units.emplace_back(Config + *Offset, Config + *Offset + Length);
        *Offset += Length;
    }

    return TRUE;
}

BOOLEAN
RxReadAvcRecord(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxNalConfig* Record)
{
    SIZE_T Offset = 6;

    *Record = RxNalConfig();
    if (Config == nullptr || Size < 7 || Config[0] != 1)
        return FALSE;

    Record->ProfileIdc = Config[1];
    Record->LevelIdc = Config[3];
    Record->LengthSize = (Config[4] & 3) + 1;

    /* SPS group first, then the PPS group with its own count byte */
    if (!RxReadNalUnits(Config, Size, &Offset, Config[5] & 0x1F, Record))
        return TRUE;
    if (Offset < Size)
    {
        UINT32 Count = Config[Offset++];

        RxReadNalUnits(Config, Size, &Offset, Count, Record);
    }

    return TRUE;
}

BOOLEAN
RxReadHevcRecord(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxNalConfig* Record)
{
    SIZE_T Offset = 23;
    UINT32 Arrays;
    UINT32 Array;

    *Record = RxNalConfig();
    if (Config == nullptr || Size < 23 || Config[0] != 1)
        return FALSE;

    Record->ProfileIdc = Config[1] & 0x1F;
    Record->LevelIdc = Config[12];
    Record->AverageFrameRate = (UINT16)RxNalLength16(Config + 19);
    Record->LengthSize = (Config[21] & 3) + 1;

    Arrays = Config[22];
    for (Array = 0; Array < Arrays; Array++)
    {
        UINT32 Count;

        /* Each array is a NAL type byte and a unit count */
        if (Offset + 3 > Size)
            break;
        Count = RxNalLength16(Config + Offset + 1);
        Offset += 3;
        if (!RxReadNalUnits(Config, Size, &Offset, Count, Record))
            break;
    }

    return TRUE;
}

/* Expandable size field of an MPEG-4 descriptor */
static
BOOLEAN
RxReadDescriptorHeader(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Inout_ SIZE_T* Offset,
    _Out_ UINT8* Tag,
    _Out_ SIZE_T* Length)
{
    UINT32 Count;
    UINT8 Byte;

    if (*Offset >= Size)
        return FALSE;
    *Tag = Data[(*Offset)++];
    *Length = 0;
    for (Count = 0; Count < 4; Count++)
    {
        if (*Offset >= Size)
            return FALSE;
        Byte = Data[(*Offset)++];
        *Length = (*Length << 7) | (Byte & 0x7F);
        if ((Byte & 0x80) == 0)
            break;
    }

    if (*Length > Size - *Offset)
        *Length = Size - *Offset;
    return TRUE;
}

BOOLEAN
RxReadEsDescriptor(
    _In_reads_bytes_(Size) const UINT8* Payload,
    _In_ SIZE_T Size,
    _Out_ RxEsDescriptor* Descriptor)
{
    SIZE_T Offset = 4;
    SIZE_T Length;
    SIZE_T End;
    UINT8 Flags;
    UINT8 Tag;

    *Descriptor = RxEsDescriptor();
    if (!RxReadDescriptorHeader(Payload, Size, &Offset, &Tag, &Length) || Tag != 3 || Length < 3)
        return FALSE;

    /* ES_ID, then optional dependsOn, URL and OCR fields named by the flags */
    End = Offset + Length;
    Flags = Payload[Offset + 2];
    Offset += 3;
    if (Flags & 0x80)
        Offset += 2;
    if ((Flags & 0x40) && Offset < End)
        Offset += 1 + Payload[Offset];
    if (Flags & 0x20)
        Offset += 2;

    if (!RxReadDescriptorHeader(Payload, End, &Offset, &Tag, &Length) || Tag != 4 || Length < 13)
        return FALSE;

    End = Offset + Length;
    Descriptor->ObjectType = Payload[Offset];
    Descriptor->BufferSize = ((UINT32)Payload[Offset + 2] << 16) | ((UINT32)Payload[Offset + 3] << 8) |
                             Payload[Offset + 4];
    Descriptor->MaxBitrate = ((UINT32)Payload[Offset + 5] << 24) | ((UINT32)Payload[Offset + 6] << 16) |
                             ((UINT32)Payload[Offset + 7] << 8) | Payload[Offset + 8];
    Descriptor->AverageBitrate = ((UINT32)Payload[Offset + 9] << 24) | ((UINT32)Payload[Offset + 10] << 16) |
                                 ((UINT32)Payload[Offset + 11] << 8) | Payload[Offset + 12];
    Offset += 13;

    if (RxReadDescriptorHeader(Payload, End, &Offset, &Tag, &Length) && Tag == 5)
        Descriptor->DecoderSpecific.assign(Payload + Offset, Payload + Offset + Length);
    return TRUE;
}

UINT32
RxAacSampleRate(
    _In_ UINT32 Index)
{
    static const UINT32 Rates[13] =
    {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350,
    };

    return (Index < _countof(Rates)) ? Rates[Index] : 0;
}

UINT32
RxAacSampleRateIndex(
    _In_ UINT32 SampleRate)
{
    UINT32 Index;

    for (Index = 0; Index < 13; Index++)
    {
        if (RxAacSampleRate(Index) == SampleRate)
            return Index;
    }

    return 15;
}

BOOLEAN
RxReadAacConfig(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxAacConfig* Aac)
{
    BitReader Reader(Config, Size);
    UINT32 Index;

    *Aac = RxAacConfig();
    if (Size < 2)
        return FALSE;

    Aac->ObjectType = Reader.ReadBits(5);
    if (Aac->ObjectType == 31)
        Aac->ObjectType = 32 + Reader.ReadBits(6);
    Index = Reader.ReadBits(4);
    Aac->SampleRate = (Index == 15) ? Reader.ReadBits(24) : RxAacSampleRate(Index);
    Aac->Channels = Reader.ReadBits(4);
    return !Reader.HasFailed();
}

/* Skips profile_tier_level() for an SPS, whose profile is always present */
static
VOID
RxSkipProfileTierLevel(
    _Inout_ BitReader& Reader,
    _In_ UINT32 MaxSubLayersMinus1)
{
    BOOLEAN ProfilePresent[8] = {};
    BOOLEAN LevelPresent[8] = {};
    UINT32 Index;

    /* General profile space through general_level_idc */
    Reader.SkipBits(96);
    for (Index = 0; Index < MaxSubLayersMinus1; Index++)
    {
        ProfilePresent[Index] = Reader.ReadFlag();
        LevelPresent[Index] = Reader.ReadFlag();
    }
    if (MaxSubLayersMinus1 > 0)
    {
        for (Index = MaxSubLayersMinus1; Index < 8; Index++)
            Reader.SkipBits(2);
    }
    for (Index = 0; Index < MaxSubLayersMinus1; Index++)
    {
        if (ProfilePresent[Index])
            Reader.SkipBits(88);
        if (LevelPresent[Index])
            Reader.SkipBits(8);
    }
}

static
VOID
RxSkipScalingListData(
    _Inout_ BitReader& Reader)
{
    UINT32 SizeId;
    UINT32 MatrixId;
    UINT32 Count;
    UINT32 Index;

    for (SizeId = 0; SizeId < 4; SizeId++)
    {
        for (MatrixId = 0; MatrixId < 6; MatrixId += (SizeId == 3) ? 3 : 1)
        {
            if (!Reader.ReadFlag())
            {
                Reader.ReadUe();
                continue;
            }

            Count = (1u << (4 + (SizeId << 1)));
            if (Count > 64)
                Count = 64;
            if (SizeId > 1)
                Reader.ReadSe();
            for (Index = 0; Index < Count && !Reader.HasFailed(); Index++)
                Reader.ReadSe();
        }
    }
}

BOOLEAN
RxReadHevcSps(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _Out_ RxHevcSps* Sps)
{
    std::vector<UINT32> DeltaPocs;
    std::vector<UINT8> Rbsp;
    UINT32 MaxSubLayersMinus1;
    UINT32 ChromaFormat;
    UINT32 SubWidth;
    UINT32 SubHeight;
    UINT32 PocLsbBits;
    UINT32 SetCount;
    UINT32 Set;
    UINT32 Index;

    *Sps = RxHevcSps();
    if (Size < 3)
        return FALSE;

    Rbsp = NvdUnescapeRbsp(Nal + 2, Size - 2);
    BitReader Reader(Rbsp.data(), Rbsp.size());

    if (Rbsp.size() < 13)
        return FALSE;
    memcpy(Sps->GeneralProfile, Rbsp.data() + 1, sizeof(Sps->GeneralProfile));

    Reader.SkipBits(4);
    MaxSubLayersMinus1 = Reader.ReadBits(3);
    Sps->MaxSubLayers = MaxSubLayersMinus1 + 1;
    Sps->TemporalIdNesting = Reader.ReadFlag();
    RxSkipProfileTierLevel(Reader, MaxSubLayersMinus1);
    Reader.ReadUe();

    ChromaFormat = Reader.ReadUe();
    Sps->ChromaFormat = ChromaFormat;
    if (ChromaFormat == 3)
        Reader.SkipBits(1);
    Sps->Width = Reader.ReadUe();
    Sps->Height = Reader.ReadUe();

    SubWidth = (ChromaFormat == 1 || ChromaFormat == 2) ? 2 : 1;
    SubHeight = (ChromaFormat == 1) ? 2 : 1;
    if (Reader.ReadFlag())
    {
        Sps->CropLeft = Reader.ReadUe() * SubWidth;
        Sps->CropRight = Reader.ReadUe() * SubWidth;
        Sps->CropTop = Reader.ReadUe() * SubHeight;
        Sps->CropBottom = Reader.ReadUe() * SubHeight;
    }

    Sps->BitDepthLuma = Reader.ReadUe() + 8;
    Sps->BitDepthChroma = Reader.ReadUe() + 8;
    PocLsbBits = Reader.ReadUe() + 4;
    Index = Reader.ReadFlag() ? 0 : MaxSubLayersMinus1;
    for (; Index <= MaxSubLayersMinus1; Index++)
    {
        Reader.ReadUe();
        Reader.ReadUe();
        Reader.ReadUe();
    }

    for (Index = 0; Index < 6; Index++)
        Reader.ReadUe();

    if (Reader.ReadFlag() && Reader.ReadFlag())
        RxSkipScalingListData(Reader);

    /* amp, sample adaptive offset, then PCM with its own fields */
    Reader.SkipBits(2);
    if (Reader.ReadFlag())
    {
        Reader.SkipBits(8);
        Reader.ReadUe();
        Reader.ReadUe();
        Reader.SkipBits(1);
    }

    /* Short term reference picture sets; predicted ones depend on the previous set */
    SetCount = Reader.ReadUe();
    if (SetCount > 64)
        return FALSE;
    DeltaPocs.assign(SetCount, 0);
    for (Set = 0; Set < SetCount && !Reader.HasFailed(); Set++)
    {
        if (Set != 0 && Reader.ReadFlag())
        {
            UINT32 Reference = DeltaPocs[Set - 1];
            UINT32 Used = 0;

            Reader.SkipBits(1);
            Reader.ReadUe();
            for (Index = 0; Index <= Reference; Index++)
            {
                if (Reader.ReadFlag())
                    Used++;
                else if (Reader.ReadFlag())
                    Used++;
            }
            DeltaPocs[Set] = Used;
        }
        else
        {
            UINT32 Negative = Reader.ReadUe();
            UINT32 Positive = Reader.ReadUe();

            if (Negative > 16 || Positive > 16)
                return FALSE;
            for (Index = 0; Index < Negative + Positive; Index++)
            {
                Reader.ReadUe();
                Reader.SkipBits(1);
            }
            DeltaPocs[Set] = Negative + Positive;
        }
    }

    if (Reader.ReadFlag())
    {
        SetCount = Reader.ReadUe();
        for (Index = 0; Index < SetCount && !Reader.HasFailed(); Index++)
            Reader.SkipBits(PocLsbBits + 1);
    }

    /* Temporal MVP and strong intra smoothing, then the VUI */
    Reader.SkipBits(2);
    if (Reader.ReadFlag())
    {
        if (Reader.ReadFlag())
        {
            Index = Reader.ReadBits(8);
            if (Index == 255)
            {
                Sps->AspectWidth = Reader.ReadBits(16);
                Sps->AspectHeight = Reader.ReadBits(16);
                Sps->HasAspectRatio = TRUE;
            }
            else if (Index == 1)
            {
                Sps->HasAspectRatio = TRUE;
            }
        }
        if (Reader.ReadFlag())
            Reader.SkipBits(1);
        if (Reader.ReadFlag())
        {
            Sps->HasSignalType = TRUE;
            Reader.SkipBits(3);
            Sps->FullRange = Reader.ReadFlag();
            if (Reader.ReadFlag())
            {
                Sps->HasColour = TRUE;
                Sps->ColourPrimaries = (UINT8)Reader.ReadBits(8);
                Sps->TransferCharacteristics = (UINT8)Reader.ReadBits(8);
                Sps->MatrixCoefficients = (UINT8)Reader.ReadBits(8);
            }
        }
    }

    return !Reader.HasFailed() && Sps->Width != 0 && Sps->Height != 0;
}

BOOLEAN
RxReadHevcPps(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _Out_ RxHevcPps* Pps)
{
    std::vector<UINT8> Rbsp;

    *Pps = RxHevcPps();
    if (Size < 3)
        return FALSE;

    Rbsp = NvdUnescapeRbsp(Nal + 2, Size - 2 < 32 ? Size - 2 : 32);
    BitReader Reader(Rbsp.data(), Rbsp.size());

    Reader.ReadUe();
    Reader.ReadUe();
    Pps->DependentSlices = Reader.ReadFlag();
    Reader.SkipBits(1);
    Pps->ExtraSliceHeaderBits = Reader.ReadBits(3);
    return !Reader.HasFailed();
}

INT32
RxReadHevcSliceType(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _In_ const RxHevcPps* Pps)
{
    std::vector<UINT8> Rbsp;
    UINT32 Type;

    if (Size < 3)
        return -1;

    Type = (Nal[0] >> 1) & 0x3F;
    Rbsp = NvdUnescapeRbsp(Nal + 2, Size - 2 < 32 ? Size - 2 : 32);
    BitReader Reader(Rbsp.data(), Rbsp.size());

    /* Only the first segment of a picture is read, so no address or dependent flag follows */
    if (!Reader.ReadFlag())
        return -1;
    if (Type >= 16 && Type <= 23)
        Reader.SkipBits(1);
    Reader.ReadUe();
    Reader.SkipBits(Pps->ExtraSliceHeaderBits);
    Type = Reader.ReadUe();
    return Reader.HasFailed() ? -1 : (INT32)Type;
}

INT32
RxReadAvcSliceType(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size)
{
    std::vector<UINT8> Rbsp;
    UINT32 Type;

    if (Size < 2)
        return -1;

    Rbsp = NvdUnescapeRbsp(Nal + 1, Size - 1 < 16 ? Size - 1 : 16);
    BitReader Reader(Rbsp.data(), Rbsp.size());

    Reader.ReadUe();
    Type = Reader.ReadUe();
    return Reader.HasFailed() ? -1 : (INT32)(Type % 5);
}
