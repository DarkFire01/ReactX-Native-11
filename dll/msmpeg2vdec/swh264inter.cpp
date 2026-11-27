/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Motion vector prediction, direct modes and inter prediction samples (8.4)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"

struct SW_NEIGHBOR_MOTION
{
    BOOLEAN IsAvailable;
    INT RefIdx;
    INT Mv[2];
};

/* 8.4.1.3.2 for one neighboring 4x4 block, inside or outside the current macroblock */
static
SW_NEIGHBOR_MOTION
SwNeighborMotion(
    _In_ const SwPicture& Current,
    _In_ const std::vector<SwMacroblock>& Mbs,
    _In_ INT Addr,
    _In_ UINT BlkIdx,
    _In_ UINT WidthInMbs,
    _In_ UINT WidthIn4x4,
    _In_ UINT List)
{
    SW_NEIGHBOR_MOTION Result = {};
    const SwMotion* Motion;

    Result.RefIdx = -1;
    if (Addr < 0)
        return Result;

    Result.IsAvailable = TRUE;
    if (SwIsIntra(Mbs[Addr].Kind))
        return Result;

    Motion = &Current.Motion[((Addr / WidthInMbs) * 4 + SwBlockY[BlkIdx]) * WidthIn4x4 + (Addr % WidthInMbs) * 4 + SwBlockX[BlkIdx]];
    Result.RefIdx = Motion->RefIdx[List];
    if (Result.RefIdx >= 0)
    {
        Result.Mv[0] = Motion->Mv[List][0];
        Result.Mv[1] = Motion->Mv[List][1];
    }

    return Result;
}

static
INT
SwMedian(
    _In_ INT First,
    _In_ INT Second,
    _In_ INT Third)
{
    return std::max(std::min(First, Second), std::min(std::max(First, Second), Third));
}

VOID
SwH264Decoder::PredictMotion(
    _In_ UINT List,
    _In_ INT RefIdx,
    _In_ UINT X4,
    _In_ UINT Y4,
    _In_ UINT Width4,
    _In_ UINT Height4,
    _Out_writes_(2) INT16* Mvp)
{
    SW_NEIGHBOR_MOTION Neighbors[3];
    INT Offsets[3][2] = { { -1, 0 }, { 0, -1 }, { (INT)Width4, -1 } };
    UINT Blk;
    UINT Index;
    UINT Matches;
    INT Addr;
    INT X;
    INT Y;

    for (Index = 0; Index < 3; Index++)
    {
        X = (INT)X4 + Offsets[Index][0];
        Y = (INT)Y4 + Offsets[Index][1];
        Addr = NeighborMb(X, Y, &Blk);

        /* Blocks of the current macroblock count once their partition is done */
        if (Addr == (INT)MbAddr && !(DecodedMask & (1u << (Y * 4 + X))))
            Addr = -1;

        /* C falls back to D */
        if (Index == 2 && Addr < 0)
        {
            X = (INT)X4 - 1;
            Y = (INT)Y4 - 1;
            Addr = NeighborMb(X, Y, &Blk);
            if (Addr == (INT)MbAddr && !(DecodedMask & (1u << (Y * 4 + X))))
                Addr = -1;
        }

        Neighbors[Index] = SwNeighborMotion(*Current, Mbs, Addr, Blk, WidthInMbs, WidthIn4x4, List);
    }

    /* Directional predictions of the 16x8 and 8x16 partitions */
    if (Width4 == 4 && Height4 == 2)
    {
        Index = (Y4 == 0) ? 1 : 0;
        if (Neighbors[Index].RefIdx == RefIdx)
        {
            Mvp[0] = (INT16)Neighbors[Index].Mv[0];
            Mvp[1] = (INT16)Neighbors[Index].Mv[1];
            return;
        }
    }
    else if (Width4 == 2 && Height4 == 4)
    {
        Index = (X4 == 0) ? 0 : 2;
        if (Neighbors[Index].RefIdx == RefIdx)
        {
            Mvp[0] = (INT16)Neighbors[Index].Mv[0];
            Mvp[1] = (INT16)Neighbors[Index].Mv[1];
            return;
        }
    }

    /* 8.4.1.3.1 */
    if (!Neighbors[1].IsAvailable && !Neighbors[2].IsAvailable && Neighbors[0].IsAvailable)
    {
        Neighbors[1] = Neighbors[0];
        Neighbors[2] = Neighbors[0];
    }

    Matches = 0;
    for (Index = 0; Index < 3; Index++)
    {
        if (Neighbors[Index].RefIdx == RefIdx)
            Matches++;
    }

    if (Matches == 1)
    {
        for (Index = 0; Index < 3; Index++)
        {
            if (Neighbors[Index].RefIdx == RefIdx)
            {
                Mvp[0] = (INT16)Neighbors[Index].Mv[0];
                Mvp[1] = (INT16)Neighbors[Index].Mv[1];
                return;
            }
        }
    }

    Mvp[0] = (INT16)SwMedian(Neighbors[0].Mv[0], Neighbors[1].Mv[0], Neighbors[2].Mv[0]);
    Mvp[1] = (INT16)SwMedian(Neighbors[0].Mv[1], Neighbors[1].Mv[1], Neighbors[2].Mv[1]);
}

/* 8.4.1.1 */
VOID
SwH264Decoder::PredictSkipMotion(
    _Out_writes_(2) INT16* Mv)
{
    SW_NEIGHBOR_MOTION Left;
    SW_NEIGHBOR_MOTION Top;
    UINT BlkA;
    UINT BlkB;
    INT AddrA = NeighborMb(-1, 0, &BlkA);
    INT AddrB = NeighborMb(0, -1, &BlkB);

    Mv[0] = 0;
    Mv[1] = 0;
    if (AddrA < 0 || AddrB < 0)
        return;

    Left = SwNeighborMotion(*Current, Mbs, AddrA, BlkA, WidthInMbs, WidthIn4x4, 0);
    Top = SwNeighborMotion(*Current, Mbs, AddrB, BlkB, WidthInMbs, WidthIn4x4, 0);
    if ((Left.RefIdx == 0 && Left.Mv[0] == 0 && Left.Mv[1] == 0) || (Top.RefIdx == 0 && Top.Mv[0] == 0 && Top.Mv[1] == 0))
        return;

    PredictMotion(0, 0, 0, 0, 4, 4, Mv);
}

/* 8.4.1.2.1: the co-located block of RefPicList1[0] for one 4x4 block */
struct SW_COLOCATED
{
    INT RefIdx;
    INT32 RefPicId;
    INT Mv[2];
};

static
SW_COLOCATED
SwColocated(
    _In_ const SwPicture& Colocated,
    _In_ UINT MbAddr,
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_ UINT WidthIn4x4,
    _In_ UINT X4,
    _In_ UINT Y4,
    _In_ BOOLEAN Inference8x8)
{
    SW_COLOCATED Result = {};
    const SwMotion* Motion;
    UINT List;

    Result.RefIdx = -1;
    Result.RefPicId = -1;
    if (Colocated.MbIntra.empty() || Colocated.MbIntra[MbAddr])
        return Result;

    /* With direct_8x8_inference the corner block of each 8x8 stands for all four */
    if (Inference8x8)
    {
        X4 = (X4 >> 1) * 3;
        Y4 = (Y4 >> 1) * 3;
    }

    Motion = &Colocated.Motion[(MbY * 4 + Y4) * WidthIn4x4 + MbX * 4 + X4];
    List = (Motion->RefIdx[0] >= 0) ? 0 : 1;
    Result.RefIdx = Motion->RefIdx[List];
    Result.RefPicId = Motion->RefPicId[List];
    Result.Mv[0] = Motion->Mv[List][0];
    Result.Mv[1] = Motion->Mv[List][1];
    return Result;
}

VOID
SwH264Decoder::DeriveDirect(
    _In_ UINT Mask)
{
    if (RefList[1][0] == nullptr)
    {
        /* No usable list 1 picture; predict from the first list 0 picture with zero motion */
        UINT Sub;

        for (Sub = 0; Sub < 4; Sub++)
        {
            if (!(Mask & (1u << Sub)))
                continue;
            StoreMotion((Sub & 1) * 2, (Sub >> 1) * 2, 2, 2, 0, 0, 0, 0);
            StoreMotion((Sub & 1) * 2, (Sub >> 1) * 2, 2, 2, 1, -1, 0, 0);
        }
        return;
    }

    if (Header.DirectSpatialMvPred)
        DeriveDirectSpatial(Mask);
    else
        DeriveDirectTemporal(Mask);
}

static
INT
SwMinPositive(
    _In_ INT First,
    _In_ INT Second)
{
    return (First >= 0 && Second >= 0) ? std::min(First, Second) : std::max(First, Second);
}

/* 8.4.1.2.2 */
VOID
SwH264Decoder::DeriveDirectSpatial(
    _In_ UINT Mask)
{
    const SwPicture& Colocated = *RefList[1][0];
    SW_NEIGHBOR_MOTION Neighbors[3];
    SW_COLOCATED Col;
    INT Refs[2];
    INT16 Mvp[2][2] = {};
    UINT16 SavedMask = DecodedMask;
    BOOLEAN IsZero;
    BOOLEAN ColZero;
    UINT List;
    UINT Index;
    UINT Blk;
    UINT X;
    UINT Y;
    INT Addr;

    /* The whole macroblock's neighbors, as for a 16x16 partition */
    DecodedMask = 0;
    for (List = 0; List < 2; List++)
    {
        Addr = NeighborMb(-1, 0, &Blk);
        Neighbors[0] = SwNeighborMotion(*Current, Mbs, Addr, Blk, WidthInMbs, WidthIn4x4, List);
        Addr = NeighborMb(0, -1, &Blk);
        Neighbors[1] = SwNeighborMotion(*Current, Mbs, Addr, Blk, WidthInMbs, WidthIn4x4, List);
        Addr = NeighborMb(4, -1, &Blk);
        if (Addr < 0)
            Addr = NeighborMb(-1, -1, &Blk);
        Neighbors[2] = SwNeighborMotion(*Current, Mbs, Addr, Blk, WidthInMbs, WidthIn4x4, List);

        Refs[List] = SwMinPositive(Neighbors[0].RefIdx, SwMinPositive(Neighbors[1].RefIdx, Neighbors[2].RefIdx));
    }

    IsZero = Refs[0] < 0 && Refs[1] < 0;
    if (IsZero)
    {
        Refs[0] = 0;
        Refs[1] = 0;
    }
    else
    {
        for (List = 0; List < 2; List++)
        {
            if (Refs[List] >= 0)
                PredictMotion(List, Refs[List], 0, 0, 4, 4, Mvp[List]);
        }
    }
    DecodedMask = SavedMask;

    for (Index = 0; Index < 16; Index++)
    {
        X = Index & 3;
        Y = Index >> 2;
        if (!(Mask & (1u << ((Y >> 1) * 2 + (X >> 1)))))
            continue;

        Col = SwColocated(Colocated, MbAddr, MbX, MbY, WidthIn4x4, X, Y, ActiveSps.Direct8x8Inference);
        ColZero = !Colocated.IsLongTerm && Col.RefIdx == 0 && abs(Col.Mv[0]) <= 1 && abs(Col.Mv[1]) <= 1;

        for (List = 0; List < 2; List++)
        {
            if (Refs[List] < 0)
            {
                StoreMotion(X, Y, 1, 1, List, -1, 0, 0);
                continue;
            }

            if (IsZero || (Refs[List] == 0 && ColZero))
                StoreMotion(X, Y, 1, 1, List, Refs[List], 0, 0);
            else
                StoreMotion(X, Y, 1, 1, List, Refs[List], Mvp[List][0], Mvp[List][1]);
        }
    }
}

/* 8.4.1.2.3 */
VOID
SwH264Decoder::DeriveDirectTemporal(
    _In_ UINT Mask)
{
    const SwPicture& Colocated = *RefList[1][0];
    SW_COLOCATED Col;
    const SwPicture* Picture0;
    INT RefIdx0;
    INT Mv0[2];
    INT Tb;
    INT Td;
    INT Tx;
    INT Scale;
    UINT Index;
    UINT Ref;
    UINT X;
    UINT Y;

    for (Index = 0; Index < 16; Index++)
    {
        X = Index & 3;
        Y = Index >> 2;
        if (!(Mask & (1u << ((Y >> 1) * 2 + (X >> 1)))))
            continue;

        Col = SwColocated(Colocated, MbAddr, MbX, MbY, WidthIn4x4, X, Y, ActiveSps.Direct8x8Inference);

        /* The lowest list 0 index that holds the picture the co-located block used */
        RefIdx0 = 0;
        if (Col.RefIdx >= 0)
        {
            for (Ref = 0; Ref < RefCount[0]; Ref++)
            {
                if (RefList[0][Ref] != nullptr && RefList[0][Ref]->Id == Col.RefPicId)
                {
                    RefIdx0 = (INT)Ref;
                    break;
                }
            }
        }

        Picture0 = RefList[0][RefIdx0].get();
        Mv0[0] = Col.Mv[0];
        Mv0[1] = Col.Mv[1];
        if (Picture0 != nullptr && !Picture0->IsLongTerm)
        {
            Td = SwClip3(-128, 127, Colocated.Poc - Picture0->Poc);
            if (Td != 0)
            {
                Tb = SwClip3(-128, 127, Current->Poc - Picture0->Poc);
                Tx = (16384 + abs(Td / 2)) / Td;
                Scale = SwClip3(-1024, 1023, (Tb * Tx + 32) >> 6);
                Mv0[0] = (Scale * Col.Mv[0] + 128) >> 8;
                Mv0[1] = (Scale * Col.Mv[1] + 128) >> 8;
            }
        }

        StoreMotion(X, Y, 1, 1, 0, RefIdx0, Mv0[0], Mv0[1]);
        if (Picture0 != nullptr && !Picture0->IsLongTerm && Colocated.Poc != Picture0->Poc)
            StoreMotion(X, Y, 1, 1, 1, 0, Mv0[0] - Col.Mv[0], Mv0[1] - Col.Mv[1]);
        else
            StoreMotion(X, Y, 1, 1, 1, 0, 0, 0);
    }
}

/* Gives a pointer to the samples around (X, Y), copying with clamped coordinates when they leave the padding */
static
const UINT8*
SwFetch(
    _In_ const SwPicture& Picture,
    _In_ UINT Plane,
    _In_ INT X,
    _In_ INT Y,
    _In_ INT Width,
    _In_ INT Height,
    _Out_writes_(Width * Height) UINT8* Scratch,
    _Out_ INT* Stride)
{
    INT Padding = (Plane == 0) ? SwLumaPadding : SwChromaPadding;
    INT PlaneWidth = (INT)((Plane == 0) ? Picture.Width : Picture.Width / 2);
    INT PlaneHeight = (INT)((Plane == 0) ? Picture.Height : Picture.Height / 2);
    const UINT8* Source = Picture.Plane[Plane];
    INT Row;
    INT Column;

    if (X >= -Padding && Y >= -Padding && X + Width <= PlaneWidth + Padding && Y + Height <= PlaneHeight + Padding)
    {
        *Stride = Picture.Stride[Plane];
        return Source + (SSIZE_T)Y * Picture.Stride[Plane] + X;
    }

    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column < Width; Column++)
        {
            Scratch[Row * Width + Column] = Source[(SSIZE_T)SwClip3(0, PlaneHeight - 1, Y + Row) * Picture.Stride[Plane] +
                                                   SwClip3(0, PlaneWidth - 1, X + Column)];
        }
    }

    *Stride = Width;
    return Scratch;
}

static
INT
SwTap6(
    _In_ INT E,
    _In_ INT F,
    _In_ INT G,
    _In_ INT H,
    _In_ INT I,
    _In_ INT J)
{
    return E - 5 * F + 20 * G + 20 * H - 5 * I + J;
}

/* 8.4.2.2.1: quarter sample luma prediction of a Width x Height block */
static
VOID
SwPredictLuma(
    _In_ const SwPicture& Reference,
    _In_ INT X,
    _In_ INT Y,
    _In_ INT Mvx,
    _In_ INT Mvy,
    _In_ INT Width,
    _In_ INT Height,
    _Out_writes_(16 * 16) UINT8* Output)
{
    UINT8 Scratch[21 * 21];
    INT16 Vertical[21 * 16];
    UINT8 HalfH[17 * 16];
    UINT8 HalfV[16 * 17];
    UINT8 Center[16 * 16];
    INT XFrac = Mvx & 3;
    INT YFrac = Mvy & 3;
    const UINT8* Source;
    const UINT8* S;
    INT Stride;
    INT Row;
    INT Column;
    INT Value;

    Source = SwFetch(Reference, 0, X + (Mvx >> 2) - 2, Y + (Mvy >> 2) - 2, Width + 5, Height + 5, Scratch, &Stride);
    S = Source + 2 * Stride + 2;

    if (XFrac == 0 && YFrac == 0)
    {
        for (Row = 0; Row < Height; Row++)
            memcpy(Output + Row * 16, S + (SSIZE_T)Row * Stride, Width);
        return;
    }

    /* b: horizontal half samples, one extra row below for s */
    for (Row = 0; Row <= Height; Row++)
    {
        const UINT8* Line = S + (SSIZE_T)Row * Stride;

        for (Column = 0; Column < Width; Column++)
        {
            Value = SwTap6(Line[Column - 2], Line[Column - 1], Line[Column], Line[Column + 1], Line[Column + 2], Line[Column + 3]);
            HalfH[Row * 16 + Column] = SwClip1((Value + 16) >> 5);
        }
    }

    /* h: vertical half samples, one extra column right for m */
    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column <= Width; Column++)
        {
            const UINT8* Point = S + (SSIZE_T)Row * Stride + Column;

            Value = SwTap6(Point[-2 * Stride], Point[-Stride], Point[0], Point[Stride], Point[2 * Stride], Point[3 * Stride]);
            HalfV[Row * 17 + Column] = SwClip1((Value + 16) >> 5);
        }
    }

    /* j: the center from unrounded vertical intermediates */
    if (XFrac == 2 || YFrac == 2)
    {
        for (Row = 0; Row < Height; Row++)
        {
            for (Column = -2; Column < Width + 3; Column++)
            {
                const UINT8* Point = S + (SSIZE_T)Row * Stride + Column;

                Vertical[Row * 21 + Column + 2] = (INT16)SwTap6(Point[-2 * Stride], Point[-Stride], Point[0], Point[Stride],
                                                               Point[2 * Stride], Point[3 * Stride]);
            }

            for (Column = 0; Column < Width; Column++)
            {
                const INT16* V = &Vertical[Row * 21 + Column + 2];

                Value = SwTap6(V[-2], V[-1], V[0], V[1], V[2], V[3]);
                Center[Row * 16 + Column] = SwClip1((Value + 512) >> 10);
            }
        }
    }

    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column < Width; Column++)
        {
            INT G = S[(SSIZE_T)Row * Stride + Column];
            INT B = HalfH[Row * 16 + Column];
            INT Hv = HalfV[Row * 17 + Column];
            INT M = HalfV[Row * 17 + Column + 1];
            INT Sv = HalfH[(Row + 1) * 16 + Column];
            INT J = (XFrac == 2 || YFrac == 2) ? Center[Row * 16 + Column] : 0;

            switch (YFrac * 4 + XFrac)
            {
                case 1: Value = (G + B + 1) >> 1; break;
                case 2: Value = B; break;
                case 3: Value = (S[(SSIZE_T)Row * Stride + Column + 1] + B + 1) >> 1; break;
                case 4: Value = (G + Hv + 1) >> 1; break;
                case 5: Value = (B + Hv + 1) >> 1; break;
                case 6: Value = (B + J + 1) >> 1; break;
                case 7: Value = (B + M + 1) >> 1; break;
                case 8: Value = Hv; break;
                case 9: Value = (Hv + J + 1) >> 1; break;
                case 10: Value = J; break;
                case 11: Value = (J + M + 1) >> 1; break;
                case 12: Value = (S[(SSIZE_T)(Row + 1) * Stride + Column] + Hv + 1) >> 1; break;
                case 13: Value = (Hv + Sv + 1) >> 1; break;
                case 14: Value = (J + Sv + 1) >> 1; break;
                default: Value = (M + Sv + 1) >> 1; break;
            }

            Output[Row * 16 + Column] = (UINT8)Value;
        }
    }
}

/* 8.4.2.2.2: eighth sample chroma prediction */
static
VOID
SwPredictChroma(
    _In_ const SwPicture& Reference,
    _In_ UINT Plane,
    _In_ INT X,
    _In_ INT Y,
    _In_ INT Mvx,
    _In_ INT Mvy,
    _In_ INT Width,
    _In_ INT Height,
    _Out_writes_(8 * 8) UINT8* Output)
{
    UINT8 Scratch[9 * 9];
    INT XFrac = Mvx & 7;
    INT YFrac = Mvy & 7;
    const UINT8* Source;
    INT Stride;
    INT Row;
    INT Column;

    INT WeightA = (8 - XFrac) * (8 - YFrac);
    INT WeightB = XFrac * (8 - YFrac);
    INT WeightC = (8 - XFrac) * YFrac;
    INT WeightD = XFrac * YFrac;

    Source = SwFetch(Reference, Plane, X + (Mvx >> 3), Y + (Mvy >> 3), Width + 1, Height + 1, Scratch, &Stride);
    for (Row = 0; Row < Height; Row++)
    {
        const UINT8* Line = Source + (SSIZE_T)Row * Stride;

        for (Column = 0; Column < Width; Column++)
        {
            Output[Row * 8 + Column] = (UINT8)((WeightA * Line[Column] + WeightB * Line[Column + 1] + WeightC * Line[Column + Stride] +
                                                WeightD * Line[Column + Stride + 1] + 32) >> 6);
        }
    }
}

/* 8.4.2.3: default, explicit or implicit weighting of the list predictions */
static
VOID
SwWeight(
    _In_reads_(Height * InputStride) const UINT8* First,
    _In_reads_opt_(Height * InputStride) const UINT8* Second,
    _In_ INT InputStride,
    _In_ INT Width,
    _In_ INT Height,
    _In_ INT LogWd,
    _In_ INT Weight0,
    _In_ INT Weight1,
    _In_ INT Offset0,
    _In_ INT Offset1,
    _In_ BOOLEAN IsWeighted,
    _Out_ UINT8* Target,
    _In_ INT TargetStride)
{
    INT Row;
    INT Column;
    INT P0;
    INT P1;

    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column < Width; Column++)
        {
            P0 = First[Row * InputStride + Column];
            if (Second != nullptr)
            {
                P1 = Second[Row * InputStride + Column];
                if (IsWeighted)
                    P0 = SwClip1(((P0 * Weight0 + P1 * Weight1 + (1 << LogWd)) >> (LogWd + 1)) + ((Offset0 + Offset1 + 1) >> 1));
                else
                    P0 = (P0 + P1 + 1) >> 1;
            }
            else if (IsWeighted)
            {
                if (LogWd >= 1)
                    P0 = SwClip1(((P0 * Weight0 + (1 << (LogWd - 1))) >> LogWd) + Offset0);
                else
                    P0 = SwClip1(P0 * Weight0 + Offset0);
            }

            Target[(SSIZE_T)Row * TargetStride + Column] = (UINT8)P0;
        }
    }
}

VOID
SwH264Decoder::PredictBlock(
    _In_ UINT X4,
    _In_ UINT Y4,
    _In_ UINT Width4,
    _In_ UINT Height4)
{
    const SwMotion& Motion = MotionAt(X4, Y4);
    UINT8 Luma[2][16 * 16];
    UINT8 Chroma[2][2][8 * 8];
    BOOLEAN Uses[2];
    BOOLEAN IsExplicit;
    BOOLEAN IsImplicit;
    BOOLEAN IsWeighted;
    INT Weights[2][3];
    INT Offsets[2][3];
    INT X = (INT)(MbX * 16 + X4 * 4);
    INT Y = (INT)(MbY * 16 + Y4 * 4);
    INT Width = (INT)Width4 * 4;
    INT Height = (INT)Height4 * 4;
    UINT List;
    UINT Plane;
    INT Ref;

    for (List = 0; List < 2; List++)
    {
        Ref = Motion.RefIdx[List];
        Uses[List] = Ref >= 0 && RefList[List][Ref] != nullptr;
        if (!Uses[List])
            continue;

        SwPredictLuma(*RefList[List][Ref], X, Y, Motion.Mv[List][0], Motion.Mv[List][1], Width, Height, Luma[List]);
        for (Plane = 0; Plane < 2; Plane++)
        {
            SwPredictChroma(*RefList[List][Ref], Plane + 1, X / 2, Y / 2, Motion.Mv[List][0], Motion.Mv[List][1], Width / 2,
                            Height / 2, Chroma[List][Plane]);
        }
    }

    /* A block whose reference is missing keeps whatever the other list gives, or stays as it is */
    if (!Uses[0] && !Uses[1])
        return;
    if (!Uses[0])
    {
        memcpy(Luma[0], Luma[1], sizeof(Luma[0]));
        memcpy(Chroma[0], Chroma[1], sizeof(Chroma[0]));
        Uses[0] = TRUE;
        Uses[1] = FALSE;
        List = 1;
    }
    else
    {
        List = 0;
    }

    IsExplicit = Header.HasWeightTable;
    IsImplicit = SliceType == H264SliceB && ActivePps.WeightedBipredIdc == 2 && Uses[1];
    IsWeighted = IsExplicit || IsImplicit;

    memset(Weights, 0, sizeof(Weights));
    memset(Offsets, 0, sizeof(Offsets));
    if (IsExplicit)
    {
        /* Index 0 is luma, 1 and 2 the chroma planes; a lone list 1 prediction uses its own weights */
        for (Ref = 0; Ref < 2; Ref++)
        {
            UINT Source = (Ref == 0) ? List : 1;
            INT Index = Motion.RefIdx[Source];

            if (Ref == 1 && !Uses[1])
                break;

            const H264WeightEntry& Entry = Header.Weights[Source][Index];

            Weights[Ref][0] = Entry.LumaWeight;
            Offsets[Ref][0] = Entry.LumaOffset;
            Weights[Ref][1] = Entry.ChromaWeight[0];
            Offsets[Ref][1] = Entry.ChromaOffset[0];
            Weights[Ref][2] = Entry.ChromaWeight[1];
            Offsets[Ref][2] = Entry.ChromaOffset[1];
        }
    }
    else if (IsImplicit)
    {
        Weights[1][0] = Weights[1][1] = Weights[1][2] = ImplicitWeight[Motion.RefIdx[0]][Motion.RefIdx[1]];
        Weights[0][0] = Weights[0][1] = Weights[0][2] = 64 - Weights[1][0];
    }

    SwWeight(Luma[0], Uses[1] ? Luma[1] : nullptr, 16, Width, Height, IsImplicit ? 5 : Header.LumaLog2WeightDenom, Weights[0][0],
             Weights[1][0], Offsets[0][0], Offsets[1][0], IsWeighted,
             Current->Plane[0] + (SSIZE_T)Y * Current->Stride[0] + X, Current->Stride[0]);
    for (Plane = 0; Plane < 2; Plane++)
    {
        SwWeight(Chroma[0][Plane], Uses[1] ? Chroma[1][Plane] : nullptr, 8, Width / 2, Height / 2,
                 IsImplicit ? 5 : Header.ChromaLog2WeightDenom, Weights[0][Plane + 1], Weights[1][Plane + 1], Offsets[0][Plane + 1],
                 Offsets[1][Plane + 1], IsWeighted,
                 Current->Plane[Plane + 1] + (SSIZE_T)(Y / 2) * Current->Stride[Plane + 1] + X / 2, Current->Stride[Plane + 1]);
    }
}

static
BOOLEAN
SwSameMotion(
    _In_ const SwMotion& First,
    _In_ const SwMotion& Second)
{
    return First.RefIdx[0] == Second.RefIdx[0] && First.RefIdx[1] == Second.RefIdx[1] &&
           (First.RefIdx[0] < 0 || (First.Mv[0][0] == Second.Mv[0][0] && First.Mv[0][1] == Second.Mv[0][1])) &&
           (First.RefIdx[1] < 0 || (First.Mv[1][0] == Second.Mv[1][0] && First.Mv[1][1] == Second.Mv[1][1]));
}

/* Predicts the whole macroblock in the largest blocks that share their motion; the samples do not depend on the split */
VOID
SwH264Decoder::PredictInter(VOID)
{
    BOOLEAN IsUniform = TRUE;
    BOOLEAN IsQuadrantUniform;
    UINT Quadrant;
    UINT Index;
    UINT X;
    UINT Y;

    for (Index = 1; Index < 16 && IsUniform; Index++)
        IsUniform = SwSameMotion(MotionAt(0, 0), MotionAt(Index & 3, Index >> 2));

    if (IsUniform)
    {
        PredictBlock(0, 0, 4, 4);
        return;
    }

    for (Quadrant = 0; Quadrant < 4; Quadrant++)
    {
        X = (Quadrant & 1) * 2;
        Y = (Quadrant >> 1) * 2;
        IsQuadrantUniform = SwSameMotion(MotionAt(X, Y), MotionAt(X + 1, Y)) && SwSameMotion(MotionAt(X, Y), MotionAt(X, Y + 1)) &&
                            SwSameMotion(MotionAt(X, Y), MotionAt(X + 1, Y + 1));
        if (IsQuadrantUniform)
        {
            PredictBlock(X, Y, 2, 2);
            continue;
        }

        PredictBlock(X, Y, 1, 1);
        PredictBlock(X + 1, Y, 1, 1);
        PredictBlock(X, Y + 1, 1, 1);
        PredictBlock(X + 1, Y + 1, 1, 1);
    }
}
