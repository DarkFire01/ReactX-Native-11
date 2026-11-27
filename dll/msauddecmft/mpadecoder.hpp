/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-1 and MPEG-2 audio layer I and II decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

constexpr UINT32 MpaMaxFrameSamples = 1152;

struct MpaFrameHeader
{
    UINT32 Version;
    UINT32 Layer;
    BOOLEAN HasCrc;
    UINT32 Bitrate;
    UINT32 SampleRate;
    UINT32 Padding;
    UINT32 Mode;
    UINT32 ModeExtension;
    UINT32 Channels;
    UINT32 FrameBytes;
    UINT32 Samples;
};

enum MpaVersion : UINT32
{
    MpaVersion25 = 0,
    MpaVersion2 = 2,
    MpaVersion1 = 3,
};

enum MpaMode : UINT32
{
    MpaModeStereo = 0,
    MpaModeJoint = 1,
    MpaModeDual = 2,
    MpaModeMono = 3,
};

/* Needs four bytes; FALSE for anything that is not a usable frame header */
BOOLEAN
MpaParseHeader(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ MpaFrameHeader* Header);

class MpaDecoder
{
public:
    MpaDecoder();

    VOID
    Reset();

    /* Decodes one complete layer I or II frame into planar samples scaled to plus or minus one */
    BOOLEAN
    DecodeFrame(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _In_ const MpaFrameHeader& Header);

    const float*
    GetChannel(
        _In_ UINT32 Index) const
    {
        return Output[Index];
    }

private:
    BOOLEAN
    DecodeLayer1(
        _Inout_ AudBitReader& Reader,
        _In_ const MpaFrameHeader& Header);

    BOOLEAN
    DecodeLayer2(
        _Inout_ AudBitReader& Reader,
        _In_ const MpaFrameHeader& Header);

    /* Turns 32 subband samples into 32 output samples of one channel */
    VOID
    Synthesize(
        _In_ UINT32 Channel,
        _In_reads_(32) const float* Subbands,
        _Out_writes_(32) float* Samples);

    float History[2][1024];
    UINT32 HistoryStart[2];
    float Output[2][MpaMaxFrameSamples];
};
