/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CABAC engine and the CAVLC and CABAC residual block syntax (9.2, 9.3)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"
#include "swh264tables.hpp"

#include <intrin.h>

/* coeff_token lookups indexed by the next 16 bits: length << 8 | TrailingOnes << 5 | TotalCoeff */
static UINT16 SwCoeffTokenLookup[4][65536];
static INIT_ONCE SwCoeffTokenOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
SwBuildCoeffTokenLookup(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID* Context)
{
    UINT Table;
    UINT Entry;
    UINT Length;
    UINT First;
    UINT Count;
    UINT Index;

    for (Table = 0; Table < 4; Table++)
    {
        for (Entry = 0; Entry < ((Table == 3) ? 5u : 17u) * 4; Entry++)
        {
            Length = SwCoeffTokenLength[Table][Entry];
            if (Length == 0)
                continue;

            First = (UINT)SwCoeffTokenCode[Table][Entry] << (16 - Length);
            Count = 1u << (16 - Length);
            for (Index = 0; Index < Count; Index++)
                SwCoeffTokenLookup[Table][First + Index] = (UINT16)((Length << 8) | ((Entry & 3) << 5) | (Entry >> 2));
        }
    }

    return TRUE;
}

VOID
SwCabac::Start(
    _Inout_ SwBitReader& NewReader,
    _In_ H264SliceType SliceType,
    _In_ UINT CabacInitIdc,
    _In_ INT SliceQp)
{
    Reader = &NewReader;
    SwCabacInitialize(State, SliceType == H264SliceI || SliceType == H264SliceSi, CabacInitIdc, SliceQp);
    Restart();
}

VOID
SwCabac::Restart(VOID)
{
    Range = 510;
    Offset = Reader->Read(9);
}

VOID
SwCabac::Renormalize(VOID)
{
    UINT Shift;

    if (Range >= 256)
        return;

    Shift = (UINT)__lzcnt(Range) - 23;
    Range <<= Shift;
    Offset = (Offset << Shift) | Reader->Read(Shift);
}

UINT
SwCabac::Decision(
    _In_ UINT ContextIndex)
{
    UINT8 Model = State[ContextIndex];
    UINT StateIdx = Model >> 1;
    UINT Mps = Model & 1;
    UINT Lps = SwRangeLps[StateIdx][(Range >> 6) & 3];
    UINT Bin;

    Range -= Lps;
    if (Offset < Range)
    {
        Bin = Mps;
        if (StateIdx < 62)
            StateIdx++;
    }
    else
    {
        Offset -= Range;
        Range = Lps;
        Bin = !Mps;
        if (StateIdx == 0)
            Mps = !Mps;
        StateIdx = SwTransitionLps[StateIdx];
    }

    State[ContextIndex] = (UINT8)((StateIdx << 1) | Mps);
    Renormalize();
    return Bin;
}

UINT
SwCabac::Bypass(VOID)
{
    Offset = (Offset << 1) | Reader->ReadBit();
    if (Offset < Range)
        return 0;

    Offset -= Range;
    return 1;
}

UINT
SwCabac::Terminate(VOID)
{
    Range -= 2;
    if (Offset >= Range)
        return 1;

    Renormalize();
    return 0;
}

/* Reads one VLC of a small (length, code) table by trying each entry */
static
INT
SwReadSmallVlc(
    _Inout_ SwBitReader& Reader,
    _In_reads_(Count) const UINT8* Lengths,
    _In_reads_(Count) const UINT8* Codes,
    _In_ UINT Count)
{
    UINT Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (Lengths[Index] != 0 && Reader.Peek(Lengths[Index]) == Codes[Index])
        {
            Reader.Skip(Lengths[Index]);
            return (INT)Index;
        }
    }

    return -1;
}

/* 9.2: one CAVLC residual block; returns TotalCoeff, or -1 on a bad code */
INT
SwH264Decoder::ReadCavlcBlock(
    _Out_writes_(MaxCoeff) INT16* Levels,
    _In_ UINT MaxCoeff,
    _In_ INT Nc)
{
    INT LevelValues[16];
    UINT Runs[16];
    UINT TrailingOnes;
    UINT TotalCoeff;
    UINT SuffixLength;
    UINT Prefix;
    UINT SuffixSize;
    INT LevelCode;
    INT ZerosLeft;
    INT Position;
    UINT Token;
    UINT Index;
    INT Value;

    memset(Levels, 0, MaxCoeff * sizeof(*Levels));
    InitOnceExecuteOnce(&SwCoeffTokenOnce, SwBuildCoeffTokenLookup, nullptr, nullptr);

    if (Nc >= 8)
    {
        Token = Reader.Read(6);
        if (Token == 3)
            return 0;
        TotalCoeff = (Token >> 2) + 1;
        TrailingOnes = Token & 3;
        if (TrailingOnes > TotalCoeff)
            return -1;
    }
    else
    {
        Token = SwCoeffTokenLookup[(Nc < 0) ? 3 : ((Nc < 2) ? 0 : ((Nc < 4) ? 1 : 2))][Reader.Peek(16)];
        if (Token == 0)
            return -1;
        Reader.Skip(Token >> 8);
        TotalCoeff = Token & 31;
        TrailingOnes = (Token >> 5) & 3;
    }

    if (TotalCoeff == 0)
        return 0;
    if (TotalCoeff > MaxCoeff)
        return -1;

    /* Levels, highest frequency first (9.2.2) */
    SuffixLength = (TotalCoeff > 10 && TrailingOnes < 3) ? 1 : 0;
    for (Index = 0; Index < TotalCoeff; Index++)
    {
        if (Index < TrailingOnes)
        {
            LevelValues[Index] = Reader.ReadBit() ? -1 : 1;
            continue;
        }

        Prefix = 0;
        while (Reader.ReadBit() == 0)
        {
            if (++Prefix > 32)
                return -1;
        }

        if (Prefix == 14 && SuffixLength == 0)
            SuffixSize = 4;
        else if (Prefix >= 15)
            SuffixSize = Prefix - 3;
        else
            SuffixSize = SuffixLength;

        LevelCode = (INT)((std::min<UINT>(15, Prefix) << SuffixLength) + ((SuffixSize != 0) ? Reader.Read(SuffixSize) : 0));
        if (Prefix >= 15 && SuffixLength == 0)
            LevelCode += 15;
        if (Prefix >= 16)
            LevelCode += (1 << (Prefix - 3)) - 4096;
        if (Index == TrailingOnes && TrailingOnes < 3)
            LevelCode += 2;

        LevelValues[Index] = (LevelCode % 2 == 0) ? (LevelCode + 2) >> 1 : (-LevelCode - 1) >> 1;

        if (SuffixLength == 0)
            SuffixLength = 1;
        if (abs(LevelValues[Index]) > (3 << (SuffixLength - 1)) && SuffixLength < 6)
            SuffixLength++;
    }

    /* Runs of zeros in front of each level */
    ZerosLeft = 0;
    if (TotalCoeff < MaxCoeff)
    {
        if (MaxCoeff == 4)
            ZerosLeft = SwReadSmallVlc(Reader, SwChromaDcTotalZerosLength[TotalCoeff - 1], SwChromaDcTotalZerosCode[TotalCoeff - 1],
                                       5 - TotalCoeff);
        else
            ZerosLeft = SwReadSmallVlc(Reader, SwTotalZerosLength[TotalCoeff - 1], SwTotalZerosCode[TotalCoeff - 1], 17 - TotalCoeff);
        if (ZerosLeft < 0 || ZerosLeft > (INT)(MaxCoeff - TotalCoeff))
            return -1;
    }

    for (Index = 0; Index + 1 < TotalCoeff; Index++)
    {
        Runs[Index] = 0;
        if (ZerosLeft > 0)
        {
            Value = SwReadSmallVlc(Reader, SwRunBeforeLength[std::min(ZerosLeft, 7) - 1], SwRunBeforeCode[std::min(ZerosLeft, 7) - 1],
                                   (ZerosLeft > 6) ? 15 : (UINT)ZerosLeft + 1);
            if (Value < 0 || Value > ZerosLeft)
                return -1;
            Runs[Index] = (UINT)Value;
            ZerosLeft -= Value;
        }
    }
    Runs[TotalCoeff - 1] = (UINT)ZerosLeft;

    Position = -1;
    for (Index = TotalCoeff; Index-- > 0;)
    {
        Position += (INT)Runs[Index] + 1;
        if (Position >= (INT)MaxCoeff)
            return -1;
        Levels[Position] = (INT16)LevelValues[Index];
    }

    return (INT)TotalCoeff;
}

/* 9.3.2 and 9.3.3.1.3: significance map and levels of one CABAC residual block */
INT
SwH264Decoder::ReadCabacBlock(
    _Out_writes_(MaxCoeff) INT16* Levels,
    _In_ UINT MaxCoeff,
    _In_ UINT Category,
    _In_ UINT CodedFlagCtx)
{
    static const UINT8 CodedFlagOffset[5] = { 0, 4, 8, 12, 16 };
    static const UINT8 SignificantOffset[5] = { 0, 15, 29, 44, 47 };
    static const UINT8 LevelOffset[5] = { 0, 10, 20, 30, 39 };
    UINT8 Positions[64];
    UINT SignificantBase;
    UINT LastBase;
    UINT LevelBase;
    UINT NumCoeff = MaxCoeff;
    UINT Count = 0;
    UINT Greater = 0;
    UINT Equal = 0;
    UINT Increment;
    UINT Index;
    UINT Value;
    UINT Exponent;
    BOOLEAN HasLast = FALSE;

    memset(Levels, 0, MaxCoeff * sizeof(*Levels));

    if (Category == 5)
    {
        SignificantBase = 402;
        LastBase = 417;
        LevelBase = 426;
    }
    else
    {
        if (!Cabac.Decision(85 + CodedFlagOffset[Category] + CodedFlagCtx))
            return 0;
        SignificantBase = 105 + SignificantOffset[Category];
        LastBase = 166 + SignificantOffset[Category];
        LevelBase = 227 + LevelOffset[Category];
    }

    for (Index = 0; Index + 1 < NumCoeff; Index++)
    {
        if (Category == 3)
            Increment = std::min<UINT>(Index, 2);
        else if (Category == 5)
            Increment = SwSignificant8x8Inc[Index];
        else
            Increment = Index;

        if (!Cabac.Decision(SignificantBase + Increment))
            continue;

        Positions[Count++] = (UINT8)Index;
        if (Category == 3)
            Increment = std::min<UINT>(Index, 2);
        else if (Category == 5)
            Increment = SwLast8x8Inc[Index];
        else
            Increment = Index;

        if (Cabac.Decision(LastBase + Increment))
        {
            HasLast = TRUE;
            break;
        }
    }

    /* Without a last flag the final coefficient is significant by inference */
    if (!HasLast)
        Positions[Count++] = (UINT8)(NumCoeff - 1);

    for (Index = Count; Index-- > 0;)
    {
        Increment = (Greater != 0) ? 0 : std::min<UINT>(4, 1 + Equal);
        Value = 0;
        if (Cabac.Decision(LevelBase + Increment))
        {
            Increment = 5 + std::min<UINT>((Category == 3) ? 3 : 4, Greater);
            Value = 1;
            while (Value < 14 && Cabac.Decision(LevelBase + Increment))
                Value++;

            if (Value == 14)
            {
                Exponent = 0;
                while (Cabac.Bypass())
                {
                    Value += 1u << Exponent;
                    if (++Exponent > 24)
                        return -1;
                }
                while (Exponent-- > 0)
                    Value += Cabac.Bypass() << Exponent;
            }
        }

        if (Value == 0)
            Equal++;
        else
            Greater++;

        Levels[Positions[Index]] = (INT16)(Cabac.Bypass() ? -(INT)(Value + 1) : (INT)(Value + 1));
    }

    return (INT)Count;
}
