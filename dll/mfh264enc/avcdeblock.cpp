/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The in-loop deblocking filter (8.7) for the macroblock types this encoder writes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

/* Table 8-16, indexed by indexA and indexB */
static const UINT8 AvcAlphaTable[52] =
{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 5, 6, 7, 8, 9, 10, 12, 13,
    15, 17, 20, 22, 25, 28, 32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255,
};

static const UINT8 AvcBetaTable[52] =
{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4,
    6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18,
};

/* Table 8-17, tC0 by indexA for bS 1, 2 and 3 */
static const UINT8 AvcClipTable[52][3] =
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
INT
AvcClip3(
    _In_ INT Low,
    _In_ INT High,
    _In_ INT Value)
{
    return Value < Low ? Low : (Value > High ? High : Value);
}

static
INT
AvcAbs(
    _In_ INT Value)
{
    return Value < 0 ? -Value : Value;
}

/* Filters one line of samples across an edge; Step walks away from the edge on each side */
static
VOID
AvcFilterLine(
    _Inout_ UINT8* Q0,
    _In_ SSIZE_T Step,
    _In_ UINT Strength,
    _In_ UINT IndexA,
    _In_ INT Alpha,
    _In_ INT Beta,
    _In_ BOOLEAN IsChroma)
{
    INT P0 = Q0[-Step];
    INT P1 = Q0[-2 * Step];
    INT Q0Value = Q0[0];
    INT Q1 = Q0[Step];
    INT P2;
    INT Q2;
    INT Ap;
    INT Aq;

    if (AvcAbs(P0 - Q0Value) >= Alpha || AvcAbs(P1 - P0) >= Beta || AvcAbs(Q1 - Q0Value) >= Beta)
        return;

    if (IsChroma)
    {
        if (Strength < 4)
        {
            INT Tc = AvcClipTable[IndexA][Strength - 1] + 1;
            INT Delta = AvcClip3(-Tc, Tc, (((Q0Value - P0) << 2) + (P1 - Q1) + 4) >> 3);

            Q0[-Step] = (UINT8)AvcClip3(0, 255, P0 + Delta);
            Q0[0] = (UINT8)AvcClip3(0, 255, Q0Value - Delta);
        }
        else
        {
            Q0[-Step] = (UINT8)((2 * P1 + P0 + Q1 + 2) >> 2);
            Q0[0] = (UINT8)((2 * Q1 + Q0Value + P1 + 2) >> 2);
        }
        return;
    }

    P2 = Q0[-3 * Step];
    Q2 = Q0[2 * Step];
    Ap = AvcAbs(P2 - P0);
    Aq = AvcAbs(Q2 - Q0Value);

    if (Strength < 4)
    {
        INT Tc0 = AvcClipTable[IndexA][Strength - 1];
        INT Tc = Tc0 + (Ap < Beta ? 1 : 0) + (Aq < Beta ? 1 : 0);
        INT Delta = AvcClip3(-Tc, Tc, (((Q0Value - P0) << 2) + (P1 - Q1) + 4) >> 3);

        Q0[-Step] = (UINT8)AvcClip3(0, 255, P0 + Delta);
        Q0[0] = (UINT8)AvcClip3(0, 255, Q0Value - Delta);
        if (Ap < Beta)
            Q0[-2 * Step] = (UINT8)(P1 + AvcClip3(-Tc0, Tc0, (P2 + ((P0 + Q0Value + 1) >> 1) - (P1 << 1)) >> 1));
        if (Aq < Beta)
            Q0[Step] = (UINT8)(Q1 + AvcClip3(-Tc0, Tc0, (Q2 + ((P0 + Q0Value + 1) >> 1) - (Q1 << 1)) >> 1));
        return;
    }

    {
        INT P3 = Q0[-4 * Step];
        INT Q3 = Q0[3 * Step];
        BOOLEAN IsSmooth = AvcAbs(P0 - Q0Value) < ((Alpha >> 2) + 2);

        if (Ap < Beta && IsSmooth)
        {
            Q0[-Step] = (UINT8)((P2 + 2 * P1 + 2 * P0 + 2 * Q0Value + Q1 + 4) >> 3);
            Q0[-2 * Step] = (UINT8)((P2 + P1 + P0 + Q0Value + 2) >> 2);
            Q0[-3 * Step] = (UINT8)((2 * P3 + 3 * P2 + P1 + P0 + Q0Value + 4) >> 3);
        }
        else
        {
            Q0[-Step] = (UINT8)((2 * P1 + P0 + Q1 + 2) >> 2);
        }

        if (Aq < Beta && IsSmooth)
        {
            Q0[0] = (UINT8)((P1 + 2 * P0 + 2 * Q0Value + 2 * Q1 + Q2 + 4) >> 3);
            Q0[Step] = (UINT8)((P0 + Q0Value + Q1 + Q2 + 2) >> 2);
            Q0[2 * Step] = (UINT8)((2 * Q3 + 3 * Q2 + Q1 + Q0Value + P0 + 4) >> 3);
        }
        else
        {
            Q0[0] = (UINT8)((2 * Q1 + Q0Value + P1 + 2) >> 2);
        }
    }
}

/* Whether two inter macroblocks predict from different pictures or motion (8.7.2.1) */
static
BOOLEAN
AvcMotionDiffers(
    _In_ const AVC_MB_INFO& First,
    _In_ const AVC_MB_INFO& Second)
{
    UINT List;

    for (List = 0; List < 2; List++)
    {
        if (First.RefIdx[List] != Second.RefIdx[List])
            return TRUE;
        if (First.RefIdx[List] < 0)
            continue;
        if (AvcAbs(First.Mv[List][0] - Second.Mv[List][0]) >= 4 || AvcAbs(First.Mv[List][1] - Second.Mv[List][1]) >= 4)
            return TRUE;
    }

    return FALSE;
}

static
UINT
AvcEdgeStrength(
    _In_ const AVC_MB_INFO& P,
    _In_ UINT PBlock,
    _In_ const AVC_MB_INFO& Q,
    _In_ UINT QBlock,
    _In_ BOOLEAN IsMbEdge)
{
    if (P.IsIntra || Q.IsIntra)
        return IsMbEdge ? 4 : 3;
    if (P.LumaCoeffs[PBlock] != 0 || Q.LumaCoeffs[QBlock] != 0)
        return 2;
    if (IsMbEdge && AvcMotionDiffers(P, Q))
        return 1;
    return 0;
}

VOID
AvcDeblockPicture(
    _Inout_ AvcPicture* Picture,
    _In_ const std::vector<AVC_MB_INFO>& Info,
    _In_ UINT WidthInMbs,
    _In_ UINT HeightInMbs,
    _In_ BOOLEAN FilterSliceEdges)
{
    INT LumaStride = Picture->Stride(0);
    INT ChromaStride = Picture->Stride(1);
    UINT MbX;
    UINT MbY;

    for (MbY = 0; MbY < HeightInMbs; MbY++)
    {
        for (MbX = 0; MbX < WidthInMbs; MbX++)
        {
            const AVC_MB_INFO& Q = Info[(SIZE_T)MbY * WidthInMbs + MbX];
            UINT8* Luma = Picture->Plane(0) + (SIZE_T)MbY * 16 * LumaStride + MbX * 16;
            UINT8* Chroma[2];
            UINT Direction;

            Chroma[0] = Picture->Plane(1) + (SIZE_T)MbY * 8 * ChromaStride + MbX * 8;
            Chroma[1] = Picture->Plane(2) + (SIZE_T)MbY * 8 * ChromaStride + MbX * 8;

            /* Vertical edges first, then horizontal ones */
            for (Direction = 0; Direction < 2; Direction++)
            {
                const AVC_MB_INFO* Neighbor = nullptr;
                UINT Edge;

                if (Direction == 0 && MbX > 0)
                    Neighbor = &Info[(SIZE_T)MbY * WidthInMbs + MbX - 1];
                else if (Direction == 1 && MbY > 0)
                    Neighbor = &Info[(SIZE_T)(MbY - 1) * WidthInMbs + MbX];
                if (Neighbor != nullptr && !FilterSliceEdges && Neighbor->Slice != Q.Slice)
                    Neighbor = nullptr;

                for (Edge = 0; Edge < 4; Edge++)
                {
                    const AVC_MB_INFO& P = (Edge == 0) ? *Neighbor : Q;
                    UINT Strength[4];
                    UINT LumaIndexA;
                    UINT LumaIndexB;
                    UINT Segment;
                    UINT Line;

                    if (Edge == 0 && Neighbor == nullptr)
                        continue;

                    for (Segment = 0; Segment < 4; Segment++)
                    {
                        UINT QBlock = (Direction == 0) ? Segment * 4 + Edge : Edge * 4 + Segment;
                        UINT PBlock;

                        if (Direction == 0)
                            PBlock = (Edge == 0) ? Segment * 4 + 3 : QBlock - 1;
                        else
                            PBlock = (Edge == 0) ? 12 + Segment : QBlock - 4;
                        Strength[Segment] = AvcEdgeStrength(P, PBlock, Q, QBlock, Edge == 0);
                    }

                    LumaIndexA = (UINT)AvcClip3(0, 51, (P.Qp + Q.Qp + 1) >> 1);
                    LumaIndexB = LumaIndexA;
                    for (Line = 0; Line < 16; Line++)
                    {
                        UINT8* Sample;
                        SSIZE_T Step;

                        if (Strength[Line / 4] == 0)
                            continue;

                        if (Direction == 0)
                        {
                            Sample = Luma + (SIZE_T)Line * LumaStride + Edge * 4;
                            Step = 1;
                        }
                        else
                        {
                            Sample = Luma + (SIZE_T)(Edge * 4) * LumaStride + Line;
                            Step = LumaStride;
                        }

                        AvcFilterLine(Sample, Step, Strength[Line / 4], LumaIndexA, AvcAlphaTable[LumaIndexA],
                                      AvcBetaTable[LumaIndexB], FALSE);
                    }

                    /* Chroma edges sit on luma edges 0 and 8 and reuse their strengths */
                    if (Edge == 0 || Edge == 2)
                    {
                        UINT ChromaIndex = (UINT)AvcClip3(0, 51, ((INT)AvcChromaQp(P.Qp) + (INT)AvcChromaQp(Q.Qp) + 1) >> 1);
                        UINT Component;

                        for (Component = 0; Component < 2; Component++)
                        {
                            for (Line = 0; Line < 8; Line++)
                            {
                                UINT8* Sample;
                                SSIZE_T Step;

                                if (Strength[Line / 2] == 0)
                                    continue;

                                if (Direction == 0)
                                {
                                    Sample = Chroma[Component] + (SIZE_T)Line * ChromaStride + Edge * 2;
                                    Step = 1;
                                }
                                else
                                {
                                    Sample = Chroma[Component] + (SIZE_T)(Edge * 2) * ChromaStride + Line;
                                    Step = ChromaStride;
                                }

                                AvcFilterLine(Sample, Step, Strength[Line / 2], ChromaIndex, AvcAlphaTable[ChromaIndex],
                                              AvcBetaTable[ChromaIndex], TRUE);
                            }
                        }
                    }
                }
            }
        }
    }
}
