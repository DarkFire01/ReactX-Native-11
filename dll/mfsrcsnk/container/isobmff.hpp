/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ISO base media file format (MP4, MOV, 3GP) reading and writing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "containerio.hpp"

#include <string>
#include <vector>

inline
UINT16
RxBe16(
    _In_reads_bytes_(2) const UINT8* Data)
{
    return (UINT16)((Data[0] << 8) | Data[1]);
}

inline
UINT32
RxBe32(
    _In_reads_bytes_(4) const UINT8* Data)
{
    return ((UINT32)Data[0] << 24) | ((UINT32)Data[1] << 16) | ((UINT32)Data[2] << 8) | Data[3];
}

inline
UINT64
RxBe64(
    _In_reads_bytes_(8) const UINT8* Data)
{
    return ((UINT64)RxBe32(Data) << 32) | RxBe32(Data + 4);
}

constexpr
UINT32
RxFourCc(
    _In_ char A,
    _In_ char B,
    _In_ char C,
    _In_ char D)
{
    return ((UINT32)(UINT8)A << 24) | ((UINT32)(UINT8)B << 16) | ((UINT32)(UINT8)C << 8) | (UINT8)D;
}

struct RxBox
{
    UINT32 Type;
    SIZE_T HeaderSize;
    SIZE_T Size;
};

/* Reads one box header out of an in-memory parent; FALSE at the end or on a bad size */
BOOLEAN
RxReadBox(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ SIZE_T Offset,
    _Out_ RxBox* Box);

struct RxIsoSample
{
    UINT64 Offset;
    UINT32 Size;
    UINT32 Duration;
    UINT64 DecodeTime;
    INT32 CompositionOffset;
    BOOLEAN IsSync;
};

/* A child box of a sample entry, such as avcC or esds, without its header */
struct RxIsoEntryBox
{
    UINT32 Type;
    std::vector<UINT8> Payload;
};

struct RxIsoTrack
{
    UINT32 Id = 0;
    UINT32 Handler = 0;
    UINT32 Timescale = 0;
    UINT64 MediaDuration = 0;

    /* tkhd duration, in the movie timescale */
    UINT64 PresentationDuration = 0;
    UINT16 Language = 0;
    UINT32 PresentationWidth = 0;
    UINT32 PresentationHeight = 0;

    /* Media time of the first edit, -1 without an edit list */
    INT64 EditMediaTime = -1;

    /* The whole stsd box, and its first entry with header */
    std::vector<UINT8> SampleDescription;
    std::vector<UINT8> SampleEntry;
    UINT32 EntryType = 0;

    /* Visual sample entry fields */
    UINT16 Width = 0;
    UINT16 Height = 0;

    /* Audio sample entry fields */
    UINT16 Channels = 0;
    UINT16 SampleSize = 0;
    UINT32 SampleRate = 0;

    std::vector<RxIsoEntryBox> EntryBoxes;
    std::vector<RxIsoSample> Samples;
    BOOLEAN HasCompositionTable = FALSE;

    /* trex defaults for fragments */
    UINT32 DefaultDuration = 0;
    UINT32 DefaultSize = 0;
    UINT32 DefaultFlags = 0;

    _Ret_maybenull_
    const std::vector<UINT8>*
    FindEntryBox(
        _In_ UINT32 Type) const;
};

class RxIsoMovie
{
public:
    /* Reads ftyp, moov and every moof; mdat payloads stay in the input */
    BOOLEAN
    Open(
        _In_ RxContainerInput* Input,
        _Out_ std::string& Error);

    UINT32 MajorBrand = 0;
    std::vector<UINT32> CompatibleBrands;
    UINT32 MovieTimescale = 0;
    UINT64 MovieDuration = 0;
    BOOLEAN IsFragmented = FALSE;

    /* Track of the last traf in the file and the decode time it starts at */
    UINT32 LastFragmentTrack = 0;
    UINT64 LastFragmentTime = 0;

    std::vector<RxIsoTrack> Tracks;

private:
    VOID
    ParseMovie(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size);

    VOID
    ParseTrack(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _Inout_ RxIsoTrack& Track);

    VOID
    ParseSampleTable(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _Inout_ RxIsoTrack& Track);

    VOID
    ParseSampleDescription(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _Inout_ RxIsoTrack& Track);

    VOID
    ParseFragment(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _In_ UINT64 MoofOffset);

    _Ret_maybenull_
    RxIsoTrack*
    FindTrack(
        _In_ UINT32 Id);

    /* Per track decode time where the next fragment without tfdt continues */
    std::vector<UINT64> FragmentEnds;
};

/* Builds boxes in memory, patching sizes as boxes close */
class RxBoxWriter
{
public:
    VOID
    Begin(
        _In_ UINT32 Type);

    VOID
    BeginFull(
        _In_ UINT32 Type,
        _In_ UINT8 Version,
        _In_ UINT32 Flags);

    VOID
    End(VOID);

    VOID
    U8(
        _In_ UINT8 Value)
    {
        Data.push_back(Value);
    }

    VOID
    U16(
        _In_ UINT16 Value);

    VOID
    U32(
        _In_ UINT32 Value);

    VOID
    U64(
        _In_ UINT64 Value);

    VOID
    Zeros(
        _In_ SIZE_T Count)
    {
        Data.insert(Data.end(), Count, 0);
    }

    VOID
    Bytes(
        _In_reads_bytes_(Size) const VOID* Buffer,
        _In_ SIZE_T Size);

    /* Rewrites a 32 bit value written earlier */
    VOID
    PatchU32(
        _In_ SIZE_T Offset,
        _In_ UINT32 Value);

    SIZE_T
    GetSize(VOID) const
    {
        return Data.size();
    }

    std::vector<UINT8> Data;

private:
    std::vector<SIZE_T> OpenBoxes;
};
