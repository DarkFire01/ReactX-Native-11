/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Codec configuration records carried by the containers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

#include <string>
#include <vector>

/* avcC: start code prefixed SPS and PPS units, and the NAL length field size */
BOOLEAN
RxParseAvcConfig(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ std::vector<UINT8>& ParameterSets,
    _Out_ UINT32* LengthSize,
    _Out_ std::string& Error);

/* av1C: the configOBUs that follow the four byte header (usually a sequence header) */
BOOLEAN
RxParseAv1Config(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ std::vector<UINT8>& ConfigObus,
    _Out_ std::string& Error);

/* Appends length prefixed NAL units to Out as start code prefixed ones */
VOID
RxAppendAnnexB(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ UINT32 LengthSize,
    _Inout_ std::vector<UINT8>& Out);

/* NAL units of an avcC or hvcC record, each without a prefix */
struct RxNalConfig
{
    UINT8 ProfileIdc = 0;
    UINT8 LevelIdc = 0;
    UINT32 LengthSize = 4;

    /* hvcC only: frames per 256 seconds, zero when unspecified */
    UINT16 AverageFrameRate = 0;

    std::vector<std::vector<UINT8>> Units;
};

BOOLEAN
RxReadAvcRecord(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxNalConfig* Record);

BOOLEAN
RxReadHevcRecord(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxNalConfig* Record);

/* The DecoderConfigDescriptor of an esds box */
struct RxEsDescriptor
{
    UINT8 ObjectType = 0;
    UINT32 BufferSize = 0;
    UINT32 MaxBitrate = 0;
    UINT32 AverageBitrate = 0;
    std::vector<UINT8> DecoderSpecific;
};

/* Payload is the esds box after its header, version and flags included */
BOOLEAN
RxReadEsDescriptor(
    _In_reads_bytes_(Size) const UINT8* Payload,
    _In_ SIZE_T Size,
    _Out_ RxEsDescriptor* Descriptor);

/* The fields of an AAC AudioSpecificConfig the media types report */
struct RxAacConfig
{
    UINT32 ObjectType = 0;
    UINT32 SampleRate = 0;
    UINT32 Channels = 0;
};

BOOLEAN
RxReadAacConfig(
    _In_reads_bytes_(Size) const UINT8* Config,
    _In_ SIZE_T Size,
    _Out_ RxAacConfig* Aac);

/* Sampling frequency index of an AAC config or ADTS header; zero when out of range */
UINT32
RxAacSampleRate(
    _In_ UINT32 Index);

/* Index for a sampling frequency, 15 when it has none */
UINT32
RxAacSampleRateIndex(
    _In_ UINT32 SampleRate);

/* What the media types report from an HEVC SPS */
struct RxHevcSps
{
    /* The twelve general profile_tier_level bytes, as hvcC carries them */
    UINT8 GeneralProfile[12] = {};
    UINT32 MaxSubLayers = 1;
    BOOLEAN TemporalIdNesting = FALSE;
    UINT32 ChromaFormat = 1;
    UINT32 BitDepthLuma = 8;
    UINT32 BitDepthChroma = 8;

    UINT32 Width = 0;
    UINT32 Height = 0;

    /* Conformance window in luma samples */
    UINT32 CropLeft = 0;
    UINT32 CropRight = 0;
    UINT32 CropTop = 0;
    UINT32 CropBottom = 0;

    BOOLEAN HasAspectRatio = FALSE;
    UINT32 AspectWidth = 1;
    UINT32 AspectHeight = 1;

    BOOLEAN HasSignalType = FALSE;
    BOOLEAN FullRange = FALSE;
    BOOLEAN HasColour = FALSE;
    UINT8 ColourPrimaries = 2;
    UINT8 TransferCharacteristics = 2;
    UINT8 MatrixCoefficients = 2;
};

/* Nal is a whole SPS unit, its two byte header included */
BOOLEAN
RxReadHevcSps(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _Out_ RxHevcSps* Sps);

/* PPS fields that the start of a slice header depends on */
struct RxHevcPps
{
    BOOLEAN DependentSlices = FALSE;
    UINT32 ExtraSliceHeaderBits = 0;
};

BOOLEAN
RxReadHevcPps(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _Out_ RxHevcPps* Pps);

/*
 * slice_type of the first slice of a picture: 0 B, 1 P, 2 I for HEVC, and
 * 0 P, 1 B, 2 I, 3 SP, 4 SI for H.264. -1 when the unit cannot be read.
 */
INT32
RxReadHevcSliceType(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size,
    _In_ const RxHevcPps* Pps);

INT32
RxReadAvcSliceType(
    _In_reads_bytes_(Size) const UINT8* Nal,
    _In_ SIZE_T Size);
