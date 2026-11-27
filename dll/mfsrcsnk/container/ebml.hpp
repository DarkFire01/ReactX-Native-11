/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     EBML element reading for Matroska and WebM
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

#include <string.h>

enum MatroskaId : UINT32
{
    MkvEbml = 0x1A45DFA3,
    MkvSegment = 0x18538067,
    MkvSeekHead = 0x114D9B74,
    MkvSeek = 0x4DBB,
    MkvSeekId = 0x53AB,
    MkvSeekPosition = 0x53AC,
    MkvInfo = 0x1549A966,
    MkvTimecodeScale = 0x2AD7B1,
    MkvDuration = 0x4489,
    MkvTracks = 0x1654AE6B,
    MkvTrackEntry = 0xAE,
    MkvTrackNumber = 0xD7,
    MkvTrackType = 0x83,
    MkvCodecId = 0x86,
    MkvCodecPrivate = 0x63A2,
    MkvDefaultDuration = 0x23E383,
    MkvVideo = 0xE0,
    MkvPixelWidth = 0xB0,
    MkvPixelHeight = 0xBA,
    MkvCluster = 0x1F43B675,
    MkvTimecode = 0xE7,
    MkvSimpleBlock = 0xA3,
    MkvBlockGroup = 0xA0,
    MkvBlock = 0xA1,
    MkvReferenceBlock = 0xFB,
    MkvCues = 0x1C53BB6B,
    MkvCuePoint = 0xBB,
    MkvCueTime = 0xB3,
    MkvCueTrackPositions = 0xB7,
    MkvCueTrack = 0xF7,
    MkvCueClusterPosition = 0xF1,
    MkvDocType = 0x4282,
    MkvLanguage = 0x22B59C,
    MkvFlagDefault = 0x88,
    MkvFlagForced = 0x55AA,
    MkvDisplayWidth = 0x54B0,
    MkvDisplayHeight = 0x54BA,
    MkvAudio = 0xE1,
    MkvSamplingFrequency = 0xB5,
    MkvChannels = 0x9F,
    MkvBitDepth = 0x6264,
    MkvBlockDuration = 0x9B,
};

constexpr UINT64 MkvUnknownSize = ~0ull;

struct MkvElement
{
    UINT32 Id;
    UINT64 Size;
    UINT64 DataOffset;
};

/* In-memory cursor over an element's payload */
class MkvReader
{
public:
    MkvReader(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size)
        : Data(Data),
          Size(Size)
    {
    }

    BOOLEAN
    Next(
        _Out_ UINT32* Id,
        _Out_ const UINT8** Payload,
        _Out_ SIZE_T* PayloadSize)
    {
        UINT64 Length;

        if (!ReadId(Id) || !ReadSize(&Length) || Length == MkvUnknownSize || Length > Size - Offset)
            return FALSE;

        *Payload = Data + Offset;
        *PayloadSize = (SIZE_T)Length;
        Offset += (SIZE_T)Length;
        return TRUE;
    }

    BOOLEAN
    ReadId(
        _Out_ UINT32* Id)
    {
        UINT Length = 1;
        UINT Index;

        if (Offset >= Size || Data[Offset] == 0)
            return FALSE;
        while (!(Data[Offset] & (0x80 >> (Length - 1))) && Length < 4)
            Length++;
        if (Offset + Length > Size)
            return FALSE;

        *Id = 0;
        for (Index = 0; Index < Length; Index++)
            *Id = (*Id << 8) | Data[Offset + Index];
        Offset += Length;
        return TRUE;
    }

    BOOLEAN
    ReadSize(
        _Out_ UINT64* Value)
    {
        UINT Length = 1;
        UINT Index;
        BOOLEAN IsAllOnes;

        if (Offset >= Size || Data[Offset] == 0)
            return FALSE;
        while (!(Data[Offset] & (0x80 >> (Length - 1))))
            Length++;
        if (Offset + Length > Size)
            return FALSE;

        *Value = Data[Offset] & (0xFF >> Length);
        IsAllOnes = (*Value == (0xFFu >> Length));
        for (Index = 1; Index < Length; Index++)
        {
            *Value = (*Value << 8) | Data[Offset + Index];
            IsAllOnes = IsAllOnes && Data[Offset + Index] == 0xFF;
        }
        Offset += Length;

        if (IsAllOnes)
            *Value = MkvUnknownSize;
        return TRUE;
    }

    SIZE_T
    GetOffset() const
    {
        return Offset;
    }

private:
    const UINT8* Data;
    SIZE_T Size;
    SIZE_T Offset = 0;
};

inline
UINT64
MkvUnsigned(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size)
{
    UINT64 Value = 0;
    SIZE_T Index;

    for (Index = 0; Index < Size && Index < 8; Index++)
        Value = (Value << 8) | Data[Index];
    return Value;
}

inline
double
MkvFloat(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size)
{
    UINT64 Bits = MkvUnsigned(Data, Size);
    UINT32 Narrow;
    double Wide;
    float Single;

    if (Size == 4)
    {
        Narrow = (UINT32)Bits;
        memcpy(&Single, &Narrow, sizeof(Single));
        return Single;
    }

    memcpy(&Wide, &Bits, sizeof(Wide));
    return (Size == 8) ? Wide : 0;
}

