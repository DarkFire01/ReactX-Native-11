/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Deblocking filter of the software H.264 decoder (8.7)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"

/* Table 8-16 */
static const UINT8 SwAlpha[52] =
{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 5, 6, 7, 8, 9, 10, 12, 13,
    15, 17, 20, 22, 25, 28, 32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255
};

static const UINT8 SwBeta[52] =
{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4,
    6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18
};

/* Table 8-17, tC0 for bS 1 to 3 */
static const UINT8 SwTc0[52][3] =
{
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 0, 0, 0 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 1 }, { 1, 1, 1 },
    { 1, 1, 1 }, { 1, 1, 1 }, { 1, 1, 1 }, { 1, 1, 2 }, { 1, 1, 2 }, { 1, 1, 2 }, { 1, 1, 2 }, { 1, 2, 3 },
    { 1, 2, 3 }, { 2, 2, 3 }, { 2, 2, 4 }, { 2, 3, 4 }, { 2, 3, 4 }, { 3, 3, 5 }, { 3, 4, 6 }, { 3, 4, 6 },
    { 4, 5, 7 }, { 4, 5, 8 }, { 4, 6, 9 }, { 5, 7, 10 }, { 6, 8, 11 }, { 6, 8, 13 }, { 7, 10, 14 }, { 8, 11, 16 },
    { 9, 12, 18 }, { 10, 13, 20 }, { 11, 15, 23 }, { 13, 17, 25 },
};

static
BOOLEAN
SwMvDiffers(
    _In_reads_(2) const INT16* First,
    _In_reads_(2) const INT16* Second)
{
    return abs(First[0] - Second[0]) >= 4 || abs(First[1] - Second[1]) >= 4;
}

/* 8.7.2.1 for the inter cases: different pictures, counts, or motion of a quarter sample or more */
static
UINT
SwMotionStrength(
    _In_ const SwMotion& P,
    _In_ const SwMotion& Q)
{
    INT32 RefP[2];
    INT32 RefQ[2];
    const INT16* MvP[2];
    const INT16* MvQ[2];
    UINT CountP = 0;
    UINT CountQ = 0;
    UINT List;

    for (List = 0; List < 2; List++)
    {
        if (P.RefIdx[List] >= 0)
        {
            RefP[CountP] = P.RefPicId[List];
            MvP[CountP++] = P.Mv[List];
        }
        if (Q.RefIdx[List] >= 0)
        {
            RefQ[CountQ] = Q.RefPicId[List];
            MvQ[CountQ++] = Q.Mv[List];
        }
    }

    if (CountP != CountQ)
        return 1;

    if (CountP == 1)
        return (RefP[0] != RefQ[0] || SwMvDiffers(MvP[0], MvQ[0])) ? 1 : 0;

    if (CountP == 0)
        return 0;

    if (!((RefP[0] == RefQ[0] && RefP[1] == RefQ[1]) || (RefP[0] == RefQ[1] && RefP[1] == RefQ[0])))
        return 1;

    if (RefP[0] != RefP[1])
    {
        if (RefP[0] == RefQ[0])
            return (SwMvDiffers(MvP[0], MvQ[0]) || SwMvDiffers(MvP[1], MvQ[1])) ? 1 : 0;
        return (SwMvDiffers(MvP[0], MvQ[1]) || SwMvDiffers(MvP[1], MvQ[0])) ? 1 : 0;
    }

    /* Both predictions use one picture: either pairing may match */
    return ((SwMvDiffers(MvP[0], MvQ[0]) || SwMvDiffers(MvP[1], MvQ[1])) &&
            (SwMvDiffers(MvP[0], MvQ[1]) || SwMvDiffers(MvP[1], MvQ[0])))
               ? 1
               : 0;
}

/* 8.7.2.3 and 8.7.2.4 on one line of samples across the edge; Step walks across, P[-Step] is p0 */
static
VOID
SwFilterLine(
    _Inout_ UINT8* Q,
    _In_ INT Step,
    _In_ UINT Strength,
    _In_ INT Alpha,
    _In_ INT Beta,
    _In_ INT Tc0,
    _In_ BOOLEAN IsChroma)
{
    INT P0 = Q[-Step];
    INT P1 = Q[-2 * Step];
    INT Q0 = Q[0];
    INT Q1 = Q[Step];
    INT P2;
    INT P3;
    INT Q2;
    INT Q3;
    INT Ap;
    INT Aq;
    INT Tc;
    INT Delta;

    if (abs(P0 - Q0) >= Alpha || abs(P1 - P0) >= Beta || abs(Q1 - Q0) >= Beta)
        return;

    if (IsChroma)
    {
        if (Strength < 4)
        {
            Tc = Tc0 + 1;
            Delta = SwClip3(-Tc, Tc, (((Q0 - P0) << 2) + (P1 - Q1) + 4) >> 3);
            Q[-Step] = SwClip1(P0 + Delta);
            Q[0] = SwClip1(Q0 - Delta);
        }
        else
        {
            Q[-Step] = (UINT8)((2 * P1 + P0 + Q1 + 2) >> 2);
            Q[0] = (UINT8)((2 * Q1 + Q0 + P1 + 2) >> 2);
        }
        return;
    }

    P2 = Q[-3 * Step];
    Q2 = Q[2 * Step];
    Ap = abs(P2 - P0);
    Aq = abs(Q2 - Q0);

    if (Strength < 4)
    {
        Tc = Tc0 + ((Ap < Beta) ? 1 : 0) + ((Aq < Beta) ? 1 : 0);
        Delta = SwClip3(-Tc, Tc, (((Q0 - P0) << 2) + (P1 - Q1) + 4) >> 3);
        Q[-Step] = SwClip1(P0 + Delta);
        Q[0] = SwClip1(Q0 - Delta);
        if (Ap < Beta)
            Q[-2 * Step] = (UINT8)(P1 + SwClip3(-Tc0, Tc0, (P2 + ((P0 + Q0 + 1) >> 1) - (P1 << 1)) >> 1));
        if (Aq < Beta)
            Q[Step] = (UINT8)(Q1 + SwClip3(-Tc0, Tc0, (Q2 + ((P0 + Q0 + 1) >> 1) - (Q1 << 1)) >> 1));
        return;
    }

    P3 = Q[-4 * Step];
    Q3 = Q[3 * Step];
    if (Ap < Beta && abs(P0 - Q0) < ((Alpha >> 2) + 2))
    {
        Q[-Step] = (UINT8)((P2 + 2 * P1 + 2 * P0 + 2 * Q0 + Q1 + 4) >> 3);
        Q[-2 * Step] = (UINT8)((P2 + P1 + P0 + Q0 + 2) >> 2);
        Q[-3 * Step] = (UINT8)((2 * P3 + 3 * P2 + P1 + P0 + Q0 + 4) >> 3);
    }
    else
    {
        Q[-Step] = (UINT8)((2 * P1 + P0 + Q1 + 2) >> 2);
    }

    if (Aq < Beta && abs(P0 - Q0) < ((Alpha >> 2) + 2))
    {
        Q[0] = (UINT8)((P1 + 2 * P0 + 2 * Q0 + 2 * Q1 + Q2 + 4) >> 3);
        Q[Step] = (UINT8)((P0 + Q0 + Q1 + Q2 + 2) >> 2);
        Q[2 * Step] = (UINT8)((2 * Q3 + 3 * Q2 + Q1 + Q0 + P0 + 4) >> 3);
    }
    else
    {
        Q[0] = (UINT8)((2 * Q1 + Q0 + P1 + 2) >> 2);
    }
}

VOID
SwH264Decoder::DeblockMacroblock(
    _In_ UINT Addr)
{
    const SwMacroblock& Mbq = Mbs[Addr];
    const SwSliceFilter& Filter = SliceFilters[Mbq.SliceNum];
    UINT X = Addr % WidthInMbs;
    UINT Y = Addr / WidthInMbs;
    BOOLEAN IsIntraQ = SwIsIntra(Mbq.Kind);
    UINT Strength[4];
    UINT Direction;
    UINT Edge;
    UINT Segment;
    UINT Line;
    UINT Plane;
    UINT PAddr;
    UINT PBlk;
    UINT QBlk;
    BOOLEAN IsMbEdge;
    INT QpP;
    INT QpQ;
    INT Average;
    INT IndexA;
    INT IndexB;
    INT Offset;
    INT Stride;
    UINT8* Base;

    if (Filter.DisableIdc == 1)
        return;

    for (Direction = 0; Direction < 2; Direction++)
    {
        for (Edge = 0; Edge < 4; Edge++)
        {
            IsMbEdge = (Edge == 0);
            if (Mbq.Transform8x8 && (Edge & 1))
                continue;

            if (IsMbEdge)
            {
                if ((Direction == 0) ? (X == 0) : (Y == 0))
                    continue;
                PAddr = (Direction == 0) ? Addr - 1 : Addr - WidthInMbs;
                if (Filter.DisableIdc == 2 && Mbs[PAddr].SliceNum != Mbq.SliceNum)
                    continue;
            }
            else
            {
                PAddr = Addr;
            }

            const SwMacroblock& Mbp = Mbs[PAddr];

            for (Segment = 0; Segment < 4; Segment++)
            {
                UINT Qx = (Direction == 0) ? Edge : Segment;
                UINT Qy = (Direction == 0) ? Segment : Edge;
                UINT Px = (Direction == 0) ? ((Edge == 0) ? 3 : Edge - 1) : Segment;
                UINT Py = (Direction == 0) ? Segment : ((Edge == 0) ? 3 : Edge - 1);
                UINT PMbX = (PAddr % WidthInMbs);
                UINT PMbY = (PAddr / WidthInMbs);

                QBlk = SwBlockIndex[Qy][Qx];
                PBlk = SwBlockIndex[Py][Px];
                if (IsIntraQ || SwIsIntra(Mbp.Kind))
                    Strength[Segment] = IsMbEdge ? 4 : 3;
                else if ((Mbq.NonZero & (1u << QBlk)) || (Mbp.NonZero & (1u << PBlk)))
                    Strength[Segment] = 2;
                else
                    Strength[Segment] = SwMotionStrength(Current->Motion[(PMbY * 4 + Py) * WidthIn4x4 + PMbX * 4 + Px],
                                                         Current->Motion[(Y * 4 + Qy) * WidthIn4x4 + X * 4 + Qx]);
            }

            if (Strength[0] == 0 && Strength[1] == 0 && Strength[2] == 0 && Strength[3] == 0)
                continue;

            for (Plane = 0; Plane < 3; Plane++)
            {
                UINT Size = (Plane == 0) ? 16 : 8;

                /* Chroma edges sit on the luma edges 0 and 2 */
                if (Plane > 0 && (Edge & 1))
                    continue;

                if (Plane == 0)
                {
                    QpP = Mbp.QpDeblock;
                    QpQ = Mbq.QpDeblock;
                }
                else
                {
                    Offset = (Plane == 1) ? ActivePps.ChromaQpIndexOffset : ActivePps.SecondChromaQpIndexOffset;
                    QpP = SwChromaQp[SwClip3(0, 51, Mbp.QpDeblock + Offset)];
                    QpQ = SwChromaQp[SwClip3(0, 51, Mbq.QpDeblock + Offset)];
                }

                Average = (QpP + QpQ + 1) >> 1;
                IndexA = SwClip3(0, 51, Average + Filter.AlphaOffset * 2);
                IndexB = SwClip3(0, 51, Average + Filter.BetaOffset * 2);
                if (SwAlpha[IndexA] == 0 || SwBeta[IndexB] == 0)
                    continue;

                Stride = Current->Stride[Plane];
                Base = Current->Plane[Plane] + (SSIZE_T)(Y * Size) * Stride + X * Size;
                if (Direction == 0)
                    Base += (Plane == 0) ? Edge * 4 : Edge * 2;
                else
                    Base += (SSIZE_T)((Plane == 0) ? Edge * 4 : Edge * 2) * Stride;

                for (Line = 0; Line < Size; Line++)
                {
                    UINT Bs = Strength[(Plane == 0) ? Line / 4 : Line / 2];
                    UINT8* Q;

                    if (Bs == 0)
                        continue;

                    Q = (Direction == 0) ? Base + (SSIZE_T)Line * Stride : Base + Line;
                    SwFilterLine(Q, (Direction == 0) ? 1 : Stride, Bs, SwAlpha[IndexA], SwBeta[IndexB],
                                 (Bs < 4) ? SwTc0[IndexA][Bs - 1] : 0, Plane > 0);
                }
            }
        }
    }
}

VOID
SwH264Decoder::DeblockPicture(VOID)
{
    UINT Addr;

    for (Addr = 0; Addr < WidthInMbs * HeightInMbs; Addr++)
    {
        if (Mbs[Addr].SliceNum >= 0)
            DeblockMacroblock(Addr);
    }
}
