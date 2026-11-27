/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-4 AAC low complexity decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

constexpr UINT32 AacFrameLength = 1024;
constexpr UINT32 AacMaxChannels = 8;
constexpr UINT32 AacMaxBands = 64;

enum AacObjectType : UINT32
{
    AacObjectMain = 1,
    AacObjectLowComplexity = 2,
    AacObjectSbr = 5,
    AacObjectPs = 29,
};

/* What an AudioSpecificConfig or ADTS header says about the stream */
struct AacStreamConfig
{
    UINT32 ObjectType;
    UINT32 SampleRateIndex;
    UINT32 SampleRate;
    UINT32 ChannelConfig;
    UINT32 Channels;
    BOOLEAN HasSbr;
    BOOLEAN HasPs;
    UINT32 OutputRate;
};

struct AacAdtsHeader
{
    UINT32 ObjectType;
    UINT32 SampleRateIndex;
    UINT32 ChannelConfig;
    UINT32 FrameLength;
    UINT32 HeaderLength;
    UINT32 RawBlocks;
};

UINT32
AacRateFromIndex(
    _In_ UINT32 Index);

BOOLEAN
AacIndexFromRate(
    _In_ UINT32 Rate,
    _Out_ UINT32* Index);

UINT32
AacChannelsFromConfig(
    _In_ UINT32 ChannelConfig);

BOOLEAN
AacParseStreamConfig(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ AacStreamConfig* Config);

/* Reads an AudioSpecificConfig in place; without AllowExtension nothing past the core part is read */
BOOLEAN
AacReadStreamConfig(
    _Inout_ AudBitReader& Reader,
    _In_ BOOLEAN AllowExtension,
    _Out_ AacStreamConfig* Config);

/* Needs at least seven bytes; checks the sync word and the fixed fields */
BOOLEAN
AacParseAdtsHeader(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ AacAdtsHeader* Header);

/* One scalefactor band layout */
struct AacBandLayout
{
    const UINT16* Offsets;
    UINT32 Count;
};

/* The tables in aactables.cpp */
struct AacHuffmanBook
{
    const UINT8* Counts;
    UINT32 MaxLength;
    const void* Symbols;
    BOOLEAN IsWide;
};

extern const AacHuffmanBook AacScalefactorBook;
extern const AacHuffmanBook AacSpectrumBooks[12];

AacBandLayout
AacLongBands(
    _In_ UINT32 SampleRateIndex);

AacBandLayout
AacShortBands(
    _In_ UINT32 SampleRateIndex);

UINT32
AacTnsMaxBands(
    _In_ UINT32 SampleRateIndex,
    _In_ BOOLEAN IsShort);

class AacDecoder
{
public:
    AacDecoder();

    VOID
    Configure(
        _In_ UINT32 SampleRateIndex);

    /* Forgets the overlap and window history */
    VOID
    Reset();

    /* Decodes one raw_data_block; the channels come out in element order */
    BOOLEAN
    DecodeBlock(
        _Inout_ AudBitReader& Reader);

    UINT32
    GetDecodedChannels() const
    {
        return DecodedChannels;
    }

    /* 1024 samples scaled so that full scale is one */
    const float*
    GetChannel(
        _In_ UINT32 Index) const
    {
        return Channels[Index].Output;
    }

private:
    enum WindowSequence : UINT32
    {
        OnlyLong = 0,
        LongStart = 1,
        EightShort = 2,
        LongStop = 3,
    };

    struct IcsInfo
    {
        UINT32 WindowSequence;
        UINT32 WindowShape;
        UINT32 MaxSfb;
        UINT32 WindowGroups;
        UINT32 GroupLength[8];
        UINT32 Windows;
        AacBandLayout Bands;
    };

    struct TnsFilter
    {
        UINT32 Length;
        UINT32 Order;
        BOOLEAN IsDownward;
        float Coefficients[32];
    };

    struct TnsData
    {
        UINT32 FilterCount[8];
        TnsFilter Filters[8][4];
    };

    struct Channel
    {
        IcsInfo Info;
        UINT8 Codebooks[8][AacMaxBands];
        INT32 Scalefactors[8][AacMaxBands];
        BOOLEAN HasTns;
        TnsData Tns;
        float Spectrum[AacFrameLength];
        float Overlap[AacFrameLength];
        float Output[AacFrameLength];
        UINT32 PreviousShape;
    };

    BOOLEAN
    ReadIcsInfo(
        _Inout_ AudBitReader& Reader,
        _Out_ IcsInfo* Info);

    BOOLEAN
    ReadChannelStream(
        _Inout_ AudBitReader& Reader,
        _In_ BOOLEAN CommonWindow,
        _Inout_ Channel& Target);

    BOOLEAN
    ReadSections(
        _Inout_ AudBitReader& Reader,
        _Inout_ Channel& Target);

    BOOLEAN
    ReadScalefactors(
        _Inout_ AudBitReader& Reader,
        _In_ UINT32 GlobalGain,
        _Inout_ Channel& Target);

    BOOLEAN
    ReadTns(
        _Inout_ AudBitReader& Reader,
        _Inout_ Channel& Target);

    BOOLEAN
    ReadSpectrum(
        _Inout_ AudBitReader& Reader,
        _Inout_ Channel& Target,
        _Out_writes_(AacFrameLength) INT32* Quantized);

    VOID
    Dequantize(
        _In_reads_(AacFrameLength) const INT32* Quantized,
        _Inout_ Channel& Target);

    VOID
    FillNoise(
        _Inout_ Channel& Target,
        _In_ UINT32 Group,
        _In_ UINT32 Band,
        _In_opt_ const float* Shared);

    VOID
    ApplyStereo(
        _Inout_ Channel& Left,
        _Inout_ Channel& Right,
        _In_ UINT32 MsMaskPresent);

    VOID
    ApplyTns(
        _Inout_ Channel& Target);

    VOID
    Synthesize(
        _Inout_ Channel& Target);

    BOOLEAN
    SkipProgramConfig(
        _Inout_ AudBitReader& Reader);

    UINT32
    NextRandom();

    UINT32 SampleRateIndex = 0;
    UINT32 DecodedChannels = 0;
    UINT32 RandomState = 0x1f2e3d4c;
    UINT8 MsUsed[8][AacMaxBands];
    Channel Channels[AacMaxChannels];
};
