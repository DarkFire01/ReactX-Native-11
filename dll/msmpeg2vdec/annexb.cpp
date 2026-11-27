/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Access unit boundaries in an H.264 Annex B byte stream
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* Bytes kept in front of the current access unit before the buffer is compacted */
constexpr SIZE_T MvdCompactThreshold = 64 * 1024;

SIZE_T
MvdFindStartCode(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ SIZE_T Offset)
{
    SIZE_T Index;

    for (Index = Offset; Index + 2 < Size; Index++)
    {
        if (Data[Index + 2] > 1)
        {
            Index += 2;
            continue;
        }

        if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
            return Index;
    }

    return Size;
}

BOOLEAN
MvdIsFirstSliceOfPicture(
    _In_reads_bytes_(Size) const UINT8* Payload,
    _In_ SIZE_T Size)
{
    /* first_mb_in_slice is ue(v), so a zero value is a single set bit */
    return Size >= 2 && (Payload[1] & 0x80) != 0;
}

static
BOOLEAN
MvdStartsAccessUnit(
    _In_ UINT8 Type)
{
    /* SEI, SPS, PPS, delimiter and the reserved 14 to 18 range all open a new unit after a picture */
    return Type == 6 || Type == 7 || Type == 8 || Type == 9 || (Type >= 14 && Type <= 18);
}

VOID
MvdAccessUnitSplitter::Append(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _In_ BOOLEAN HasTime,
    _In_ BOOLEAN IsDiscontinuity)
{
    Mark Entry;

    if (Size == 0)
        return;

    Entry.Offset = Buffer.size();
    Entry.Time = Time;
    Entry.Duration = Duration;
    Entry.HasTime = HasTime;
    Entry.IsDiscontinuity = IsDiscontinuity;
    Marks.push_back(Entry);
    Buffer.insert(Buffer.end(), Data, Data + Size);
}

BOOLEAN
MvdAccessUnitSplitter::Next(
    _In_ BOOLEAN EndOfStream,
    _Out_ MvdUnit& Unit)
{
    SIZE_T UnitEnd = SIZE_MAX;
    SIZE_T Code;
    SIZE_T NextCode;
    SIZE_T Begin;
    SIZE_T Index;
    BOOLEAN IsBoundary;
    UINT8 Type;

    Unit = MvdUnit();

    while (UnitEnd == SIZE_MAX)
    {
        Code = MvdFindStartCode(Buffer.data(), Buffer.size(), ScanOffset);
        if (Code == Buffer.size())
        {
            if (!EndOfStream || !HasStart)
                return FALSE;

            UnitEnd = Buffer.size();
            ScanOffset = Buffer.size();
            break;
        }

        NextCode = MvdFindStartCode(Buffer.data(), Buffer.size(), Code + 3);
        if (NextCode == Buffer.size() && !EndOfStream)
            return FALSE;

        Begin = (Code > UnitStart && Buffer[Code - 1] == 0) ? Code - 1 : Code;
        Type = (Code + 3 < Buffer.size()) ? (Buffer[Code + 3] & 0x1F) : 0;

        IsBoundary = MvdStartsAccessUnit(Type) ||
                     ((Type == 1 || Type == 5) && MvdIsFirstSliceOfPicture(&Buffer[Code + 3], NextCode - Code - 3));
        if (HasSlice && IsBoundary)
            UnitEnd = Begin;

        if (UnitEnd != SIZE_MAX)
        {
            /* The NAL that closed the unit is classified again as the head of the next one */
            ScanOffset = Code;
            break;
        }

        HasStart = TRUE;
        if (Type == 1 || Type == 5)
            HasSlice = TRUE;
        ScanOffset = (NextCode == Buffer.size()) ? Buffer.size() : NextCode;
    }

    if (UnitEnd <= UnitStart)
        return FALSE;

    Unit.Data.assign(Buffer.begin() + UnitStart, Buffer.begin() + UnitEnd);
    for (Index = 0; Index < Marks.size(); Index++)
    {
        if (Marks[Index].Offset >= UnitEnd)
            break;

        if (Marks[Index].Offset <= UnitStart)
        {
            Unit.Time = Marks[Index].Time;
            Unit.Duration = Marks[Index].Duration;
            Unit.HasTime = Marks[Index].HasTime;
        }

        if (Marks[Index].IsDiscontinuity)
            Unit.IsDiscontinuity = TRUE;
    }

    /* Each discontinuity and time stamp belongs to one unit only */
    for (Mark& Entry : Marks)
    {
        if (Entry.Offset < UnitEnd)
        {
            Entry.IsDiscontinuity = FALSE;
            Entry.HasTime = FALSE;
        }
    }

    UnitStart = UnitEnd;
    HasSlice = FALSE;
    HasStart = FALSE;

    if (UnitStart >= MvdCompactThreshold || UnitStart == Buffer.size())
    {
        std::vector<Mark> Kept;

        /* Only the last sample that began before the cut still owns bytes after it */
        for (const Mark& Entry : Marks)
        {
            if (Entry.Offset <= UnitStart)
                Kept.clear();
            Kept.push_back(Entry);
            Kept.back().Offset = (Entry.Offset > UnitStart) ? Entry.Offset - UnitStart : 0;
        }

        Buffer.erase(Buffer.begin(), Buffer.begin() + UnitStart);
        if (Buffer.empty())
            Kept.clear();
        Marks.swap(Kept);
        ScanOffset -= UnitStart;
        UnitStart = 0;
    }

    return TRUE;
}

VOID
MvdAccessUnitSplitter::Clear()
{
    Buffer.clear();
    Marks.clear();
    ScanOffset = 0;
    UnitStart = 0;
    HasSlice = FALSE;
    HasStart = FALSE;
}
