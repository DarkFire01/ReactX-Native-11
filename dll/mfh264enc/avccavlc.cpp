/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CAVLC coding of residual blocks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

struct AVC_VLC
{
    UINT16 Code;
    UINT8 Length;
};

/* Table 9-5, indexed by the nC range, TotalCoeff and TrailingOnes */
static const AVC_VLC AvcCoeffTokenCodes[3][17][4] =
{
    {
        { { 0x1, 1 }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
        { { 0x5, 6 }, { 0x1, 2 }, { 0, 0 }, { 0, 0 } },
        { { 0x7, 8 }, { 0x4, 6 }, { 0x1, 3 }, { 0, 0 } },
        { { 0x7, 9 }, { 0x6, 8 }, { 0x5, 7 }, { 0x3, 5 } },
        { { 0x7, 10 }, { 0x6, 9 }, { 0x5, 8 }, { 0x3, 6 } },
        { { 0x7, 11 }, { 0x6, 10 }, { 0x5, 9 }, { 0x4, 7 } },
        { { 0xf, 13 }, { 0x6, 11 }, { 0x5, 10 }, { 0x4, 8 } },
        { { 0xb, 13 }, { 0xe, 13 }, { 0x5, 11 }, { 0x4, 9 } },
        { { 0x8, 13 }, { 0xa, 13 }, { 0xd, 13 }, { 0x4, 10 } },
        { { 0xf, 14 }, { 0xe, 14 }, { 0x9, 13 }, { 0x4, 11 } },
        { { 0xb, 14 }, { 0xa, 14 }, { 0xd, 14 }, { 0xc, 13 } },
        { { 0xf, 15 }, { 0xe, 15 }, { 0x9, 14 }, { 0xc, 14 } },
        { { 0xb, 15 }, { 0xa, 15 }, { 0xd, 15 }, { 0x8, 14 } },
        { { 0xf, 16 }, { 0x1, 15 }, { 0x9, 15 }, { 0xc, 15 } },
        { { 0xb, 16 }, { 0xe, 16 }, { 0xd, 16 }, { 0x8, 15 } },
        { { 0x7, 16 }, { 0xa, 16 }, { 0x9, 16 }, { 0xc, 16 } },
        { { 0x4, 16 }, { 0x6, 16 }, { 0x5, 16 }, { 0x8, 16 } },
    },
    {
        { { 0x3, 2 }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
        { { 0xb, 6 }, { 0x2, 2 }, { 0, 0 }, { 0, 0 } },
        { { 0x7, 6 }, { 0x7, 5 }, { 0x3, 3 }, { 0, 0 } },
        { { 0x7, 7 }, { 0xa, 6 }, { 0x9, 6 }, { 0x5, 4 } },
        { { 0x7, 8 }, { 0x6, 6 }, { 0x5, 6 }, { 0x4, 4 } },
        { { 0x4, 8 }, { 0x6, 7 }, { 0x5, 7 }, { 0x6, 5 } },
        { { 0x7, 9 }, { 0x6, 8 }, { 0x5, 8 }, { 0x8, 6 } },
        { { 0xf, 11 }, { 0x6, 9 }, { 0x5, 9 }, { 0x4, 6 } },
        { { 0xb, 11 }, { 0xe, 11 }, { 0xd, 11 }, { 0x4, 7 } },
        { { 0xf, 12 }, { 0xa, 11 }, { 0x9, 11 }, { 0x4, 9 } },
        { { 0xb, 12 }, { 0xe, 12 }, { 0xd, 12 }, { 0xc, 11 } },
        { { 0x8, 12 }, { 0xa, 12 }, { 0x9, 12 }, { 0x8, 11 } },
        { { 0xf, 13 }, { 0xe, 13 }, { 0xd, 13 }, { 0xc, 12 } },
        { { 0xb, 13 }, { 0xa, 13 }, { 0x9, 13 }, { 0xc, 13 } },
        { { 0x7, 13 }, { 0xb, 14 }, { 0x6, 13 }, { 0x8, 13 } },
        { { 0x9, 14 }, { 0x8, 14 }, { 0xa, 14 }, { 0x1, 13 } },
        { { 0x7, 14 }, { 0x6, 14 }, { 0x5, 14 }, { 0x4, 14 } },
    },
    {
        { { 0xf, 4 }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
        { { 0xf, 6 }, { 0xe, 4 }, { 0, 0 }, { 0, 0 } },
        { { 0xb, 6 }, { 0xf, 5 }, { 0xd, 4 }, { 0, 0 } },
        { { 0x8, 6 }, { 0xc, 5 }, { 0xe, 5 }, { 0xc, 4 } },
        { { 0xf, 7 }, { 0xa, 5 }, { 0xb, 5 }, { 0xb, 4 } },
        { { 0xb, 7 }, { 0x8, 5 }, { 0x9, 5 }, { 0xa, 4 } },
        { { 0x9, 7 }, { 0xe, 6 }, { 0xd, 6 }, { 0x9, 4 } },
        { { 0x8, 7 }, { 0xa, 6 }, { 0x9, 6 }, { 0x8, 4 } },
        { { 0xf, 8 }, { 0xe, 7 }, { 0xd, 7 }, { 0xd, 5 } },
        { { 0xb, 8 }, { 0xe, 8 }, { 0xa, 7 }, { 0xc, 6 } },
        { { 0xf, 9 }, { 0xa, 8 }, { 0xd, 8 }, { 0xc, 7 } },
        { { 0xb, 9 }, { 0xe, 9 }, { 0x9, 8 }, { 0xc, 8 } },
        { { 0x8, 9 }, { 0xa, 9 }, { 0xd, 9 }, { 0x8, 8 } },
        { { 0xd, 10 }, { 0x7, 9 }, { 0x9, 9 }, { 0xc, 9 } },
        { { 0x9, 10 }, { 0xc, 10 }, { 0xb, 10 }, { 0xa, 10 } },
        { { 0x5, 10 }, { 0x8, 10 }, { 0x7, 10 }, { 0x6, 10 } },
        { { 0x1, 10 }, { 0x4, 10 }, { 0x3, 10 }, { 0x2, 10 } },
    },
};

/* Table 9-5 for chroma DC with nC equal to -1 */
static const AVC_VLC AvcChromaDcCoeffTokenCodes[5][4] =
{
    { { 0x1, 2 }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
    { { 0x7, 6 }, { 0x1, 1 }, { 0, 0 }, { 0, 0 } },
    { { 0x4, 6 }, { 0x6, 6 }, { 0x1, 3 }, { 0, 0 } },
    { { 0x3, 6 }, { 0x3, 7 }, { 0x2, 7 }, { 0x5, 6 } },
    { { 0x2, 6 }, { 0x3, 8 }, { 0x2, 8 }, { 0x0, 7 } },
};

/* Tables 9-7 and 9-8, indexed by TotalCoeff minus one and total_zeros */
static const AVC_VLC AvcTotalZerosCodes[15][16] =
{
    { { 0x1, 1 }, { 0x3, 3 }, { 0x2, 3 }, { 0x3, 4 }, { 0x2, 4 }, { 0x3, 5 }, { 0x2, 5 }, { 0x3, 6 }, { 0x2, 6 }, { 0x3, 7 }, { 0x2, 7 }, { 0x3, 8 }, { 0x2, 8 }, { 0x3, 9 }, { 0x2, 9 }, { 0x1, 9 } },
    { { 0x7, 3 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 3 }, { 0x5, 4 }, { 0x4, 4 }, { 0x3, 4 }, { 0x2, 4 }, { 0x3, 5 }, { 0x2, 5 }, { 0x3, 6 }, { 0x2, 6 }, { 0x1, 6 }, { 0x0, 6 } },
    { { 0x5, 4 }, { 0x7, 3 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 4 }, { 0x3, 4 }, { 0x4, 3 }, { 0x3, 3 }, { 0x2, 4 }, { 0x3, 5 }, { 0x2, 5 }, { 0x1, 6 }, { 0x1, 5 }, { 0x0, 6 } },
    { { 0x3, 5 }, { 0x7, 3 }, { 0x5, 4 }, { 0x4, 4 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 4 }, { 0x3, 3 }, { 0x2, 4 }, { 0x2, 5 }, { 0x1, 5 }, { 0x0, 5 } },
    { { 0x5, 4 }, { 0x4, 4 }, { 0x3, 4 }, { 0x7, 3 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 3 }, { 0x2, 4 }, { 0x1, 5 }, { 0x1, 4 }, { 0x0, 5 } },
    { { 0x1, 6 }, { 0x1, 5 }, { 0x7, 3 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 3 }, { 0x2, 3 }, { 0x1, 4 }, { 0x1, 3 }, { 0x0, 6 } },
    { { 0x1, 6 }, { 0x1, 5 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 3 }, { 0x3, 2 }, { 0x2, 3 }, { 0x1, 4 }, { 0x1, 3 }, { 0x0, 6 } },
    { { 0x1, 6 }, { 0x1, 4 }, { 0x1, 5 }, { 0x3, 3 }, { 0x3, 2 }, { 0x2, 2 }, { 0x2, 3 }, { 0x1, 3 }, { 0x0, 6 } },
    { { 0x1, 6 }, { 0x0, 6 }, { 0x1, 4 }, { 0x3, 2 }, { 0x2, 2 }, { 0x1, 3 }, { 0x1, 2 }, { 0x1, 5 } },
    { { 0x1, 5 }, { 0x0, 5 }, { 0x1, 3 }, { 0x3, 2 }, { 0x2, 2 }, { 0x1, 2 }, { 0x1, 4 } },
    { { 0x0, 4 }, { 0x1, 4 }, { 0x1, 3 }, { 0x2, 3 }, { 0x1, 1 }, { 0x3, 3 } },
    { { 0x0, 4 }, { 0x1, 4 }, { 0x1, 2 }, { 0x1, 1 }, { 0x1, 3 } },
    { { 0x0, 3 }, { 0x1, 3 }, { 0x1, 1 }, { 0x1, 2 } },
    { { 0x0, 2 }, { 0x1, 2 }, { 0x1, 1 } },
    { { 0x0, 1 }, { 0x1, 1 } },
};

/* Table 9-9 for chroma DC, indexed by TotalCoeff minus one and total_zeros */
static const AVC_VLC AvcChromaDcTotalZerosCodes[3][4] =
{
    { { 0x1, 1 }, { 0x1, 2 }, { 0x1, 3 }, { 0x0, 3 } },
    { { 0x1, 1 }, { 0x1, 2 }, { 0x0, 2 } },
    { { 0x1, 1 }, { 0x0, 1 } },
};

/* Table 9-10, indexed by Min(zerosLeft, 7) minus one and run_before */
static const AVC_VLC AvcRunBeforeCodes[7][15] =
{
    { { 0x1, 1 }, { 0x0, 1 } },
    { { 0x1, 1 }, { 0x1, 2 }, { 0x0, 2 } },
    { { 0x3, 2 }, { 0x2, 2 }, { 0x1, 2 }, { 0x0, 2 } },
    { { 0x3, 2 }, { 0x2, 2 }, { 0x1, 2 }, { 0x1, 3 }, { 0x0, 3 } },
    { { 0x3, 2 }, { 0x2, 2 }, { 0x3, 3 }, { 0x2, 3 }, { 0x1, 3 }, { 0x0, 3 } },
    { { 0x3, 2 }, { 0x0, 3 }, { 0x1, 3 }, { 0x3, 3 }, { 0x2, 3 }, { 0x5, 3 }, { 0x4, 3 } },
    { { 0x7, 3 }, { 0x6, 3 }, { 0x5, 3 }, { 0x4, 3 }, { 0x3, 3 }, { 0x2, 3 }, { 0x1, 3 }, { 0x1, 4 }, { 0x1, 5 }, { 0x1, 6 }, { 0x1, 7 }, { 0x1, 8 }, { 0x1, 9 }, { 0x1, 10 }, { 0x1, 11 } },
};


static
VOID
AvcWriteVlc(
    _Inout_ AvcBitWriter& Bits,
    _In_ const AVC_VLC& Vlc)
{
    Bits.WriteBits(Vlc.Code, Vlc.Length);
}

static
VOID
AvcWriteLevel(
    _Inout_ AvcBitWriter& Bits,
    _In_ UINT LevelCode,
    _In_ UINT SuffixLength)
{
    UINT Prefix;

    if (SuffixLength == 0)
    {
        if (LevelCode < 14)
        {
            Bits.WriteBits(1, LevelCode + 1);
        }
        else if (LevelCode < 30)
        {
            Bits.WriteBits(1, 15);
            Bits.WriteBits(LevelCode - 14, 4);
        }
        else
        {
            Bits.WriteBits(1, 16);
            Bits.WriteBits(LevelCode - 30, 12);
        }
        return;
    }

    if (LevelCode < (15u << SuffixLength))
    {
        Prefix = LevelCode >> SuffixLength;
        Bits.WriteBits(1, Prefix + 1);
        Bits.WriteBits(LevelCode & ((1u << SuffixLength) - 1), SuffixLength);
    }
    else
    {
        Bits.WriteBits(1, 16);
        Bits.WriteBits(LevelCode - (15u << SuffixLength), 12);
    }
}

UINT
AvcWriteResidual(
    _Inout_ AvcBitWriter& Bits,
    _In_reads_(MaxCoeff) const INT16* Levels,
    _In_ UINT MaxCoeff,
    _In_ INT Nc)
{
    INT Values[16];
    UINT Runs[16];
    UINT TotalCoeff = 0;
    UINT TrailingOnes = 0;
    UINT TotalZeros = 0;
    UINT SuffixLength;
    UINT ZerosLeft;
    UINT LevelCode;
    INT Index;
    INT Last = -1;
    UINT Count;
    INT Magnitude;

    /* Collected from the highest frequency down, with the zeros below each one */
    for (Index = (INT)MaxCoeff - 1; Index >= 0; Index--)
    {
        if (Levels[Index] == 0)
        {
            if (TotalCoeff != 0)
                Runs[TotalCoeff - 1]++;
            continue;
        }

        if (Last < 0)
            Last = Index;
        Values[TotalCoeff] = Levels[Index];
        Runs[TotalCoeff] = 0;
        TotalCoeff++;
    }

    if (TotalCoeff != 0)
        TotalZeros = (UINT)Last + 1 - TotalCoeff;

    while (TrailingOnes < TotalCoeff && TrailingOnes < 3 && (Values[TrailingOnes] == 1 || Values[TrailingOnes] == -1))
        TrailingOnes++;

    if (Nc == -1)
        AvcWriteVlc(Bits, AvcChromaDcCoeffTokenCodes[TotalCoeff][TrailingOnes]);
    else if (Nc >= 8)
        Bits.WriteBits(TotalCoeff == 0 ? 3 : ((TotalCoeff - 1) << 2) | TrailingOnes, 6);
    else
        AvcWriteVlc(Bits, AvcCoeffTokenCodes[Nc < 2 ? 0 : (Nc < 4 ? 1 : 2)][TotalCoeff][TrailingOnes]);

    if (TotalCoeff == 0)
        return 0;

    for (Count = 0; Count < TrailingOnes; Count++)
        Bits.WriteBits(Values[Count] < 0 ? 1 : 0, 1);

    SuffixLength = (TotalCoeff > 10 && TrailingOnes < 3) ? 1 : 0;
    for (Count = TrailingOnes; Count < TotalCoeff; Count++)
    {
        Magnitude = Values[Count] < 0 ? -Values[Count] : Values[Count];
        LevelCode = (Values[Count] > 0) ? (UINT)(2 * Values[Count] - 2) : (UINT)(-2 * Values[Count] - 1);

        /* After fewer than three trailing ones the first level cannot be +1 or -1 */
        if (Count == TrailingOnes && TrailingOnes < 3)
            LevelCode -= 2;

        AvcWriteLevel(Bits, LevelCode, SuffixLength);

        if (SuffixLength == 0)
            SuffixLength = 1;
        if (Magnitude > (3 << (SuffixLength - 1)) && SuffixLength < 6)
            SuffixLength++;
    }

    if (TotalCoeff < MaxCoeff)
    {
        if (Nc == -1)
            AvcWriteVlc(Bits, AvcChromaDcTotalZerosCodes[TotalCoeff - 1][TotalZeros]);
        else
            AvcWriteVlc(Bits, AvcTotalZerosCodes[TotalCoeff - 1][TotalZeros]);
    }

    ZerosLeft = TotalZeros;
    for (Count = 0; Count + 1 < TotalCoeff && ZerosLeft > 0; Count++)
    {
        AvcWriteVlc(Bits, AvcRunBeforeCodes[(ZerosLeft > 7 ? 7 : ZerosLeft) - 1][Runs[Count]]);
        ZerosLeft -= Runs[Count];
    }

    return TotalCoeff;
}
