/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Intra prediction, scaling and inverse transforms of the software H.264 decoder (8.3, 8.5)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"

/* A neighboring macroblock may feed intra prediction unless constrained intra prediction rules out an inter one */
static
BOOLEAN
SwIntraNeighbor(
    _In_ INT Addr,
    _In_ BOOLEAN IsConstrained,
    _In_ const std::vector<SwMacroblock>& Mbs)
{
    if (Addr < 0)
        return FALSE;

    return !IsConstrained || SwIsIntra(Mbs[Addr].Kind);
}

/* Fills the edge of an N x N block at sample (X, Y) of the macroblock; TopRightInside comes from the decoding order */
VOID
SwH264Decoder::GatherEdge(
    _In_ UINT Plane,
    _In_ UINT X,
    _In_ UINT Y,
    _In_ UINT Size,
    _In_ BOOLEAN TopRightInside,
    _Out_ SW_INTRA_EDGE* Out)
{
    UINT MbSize = (Plane == 0) ? 16 : 8;
    BOOLEAN IsConstrained = ActivePps.ConstrainedIntraPred;
    INT Stride = Current->Stride[Plane];
    const UINT8* Origin = Current->Plane[Plane] + (SSIZE_T)(MbY * MbSize + Y) * Stride + MbX * MbSize + X;
    UINT Blk;
    UINT Index;
    INT Addr;

    Out->HasLeft = (X > 0) || SwIntraNeighbor(NeighborMb(-1, 0, &Blk), IsConstrained, Mbs);
    Out->HasTop = (Y > 0) || SwIntraNeighbor(NeighborMb(0, -1, &Blk), IsConstrained, Mbs);
    if (X > 0 && Y > 0)
        Out->HasCorner = TRUE;
    else if (X > 0)
        Out->HasCorner = SwIntraNeighbor(NeighborMb(0, -1, &Blk), IsConstrained, Mbs);
    else if (Y > 0)
        Out->HasCorner = SwIntraNeighbor(NeighborMb(-1, 0, &Blk), IsConstrained, Mbs);
    else
        Out->HasCorner = SwIntraNeighbor(NeighborMb(-1, -1, &Blk), IsConstrained, Mbs);

    if (Y > 0)
    {
        Out->HasTopRight = TopRightInside;
    }
    else if (X + Size < MbSize)
    {
        Out->HasTopRight = Out->HasTop;
    }
    else
    {
        Addr = NeighborMb(4, -1, &Blk);
        Out->HasTopRight = SwIntraNeighbor(Addr, IsConstrained, Mbs);
    }

    if (Out->HasLeft)
    {
        for (Index = 0; Index < Size; Index++)
            Out->Left[Index] = Origin[(SSIZE_T)Index * Stride - 1];
    }

    if (Out->HasTop)
    {
        memcpy(&Out->Top[1], Origin - Stride, Size);
        if (Out->HasTopRight)
            memcpy(&Out->Top[1 + Size], Origin - Stride + Size, Size);
        else
            memset(&Out->Top[1 + Size], Out->Top[Size], Size);
    }

    if (Out->HasCorner)
        Out->Top[0] = Origin[-Stride - 1];
}

#define SW_P(Xp) (Edge.Top[1 + (Xp)])
#define SW_L(Yp) (((Yp) < 0) ? Edge.Top[0] : Edge.Left[(Yp)])

/* 8.3.1.2: one 4x4 luma prediction */
static
VOID
SwPredict4x4(
    _In_ const SW_INTRA_EDGE& Edge,
    _In_ UINT Mode,
    _Out_ UINT8* Target,
    _In_ INT Stride)
{
    INT X;
    INT Y;
    INT Value;
    INT Sum;
    INT Z;

    for (Y = 0; Y < 4; Y++)
    {
        for (X = 0; X < 4; X++)
        {
            switch (Mode)
            {
                case 0:
                    Value = SW_P(X);
                    break;

                case 1:
                    Value = Edge.Left[Y];
                    break;

                case 2:
                    Sum = 0;
                    if (Edge.HasTop && Edge.HasLeft)
                    {
                        for (Z = 0; Z < 4; Z++)
                            Sum += SW_P(Z) + Edge.Left[Z];
                        Value = (Sum + 4) >> 3;
                    }
                    else if (Edge.HasLeft)
                    {
                        for (Z = 0; Z < 4; Z++)
                            Sum += Edge.Left[Z];
                        Value = (Sum + 2) >> 2;
                    }
                    else if (Edge.HasTop)
                    {
                        for (Z = 0; Z < 4; Z++)
                            Sum += SW_P(Z);
                        Value = (Sum + 2) >> 2;
                    }
                    else
                    {
                        Value = 128;
                    }
                    break;

                case 3:
                    if (X == 3 && Y == 3)
                        Value = (SW_P(6) + 3 * SW_P(7) + 2) >> 2;
                    else
                        Value = (SW_P(X + Y) + 2 * SW_P(X + Y + 1) + SW_P(X + Y + 2) + 2) >> 2;
                    break;

                case 4:
                    if (X > Y)
                        Value = (SW_P(X - Y - 2) + 2 * SW_P(X - Y - 1) + SW_P(X - Y) + 2) >> 2;
                    else if (X < Y)
                        Value = (SW_L(Y - X - 2) + 2 * SW_L(Y - X - 1) + SW_L(Y - X) + 2) >> 2;
                    else
                        Value = (SW_P(0) + 2 * Edge.Top[0] + Edge.Left[0] + 2) >> 2;
                    break;

                case 5:
                    Z = 2 * X - Y;
                    if (Z >= 0 && (Z & 1) == 0)
                        Value = (SW_P(X - (Y >> 1) - 1) + SW_P(X - (Y >> 1)) + 1) >> 1;
                    else if (Z >= 0)
                        Value = (SW_P(X - (Y >> 1) - 2) + 2 * SW_P(X - (Y >> 1) - 1) + SW_P(X - (Y >> 1)) + 2) >> 2;
                    else if (Z == -1)
                        Value = (Edge.Left[0] + 2 * Edge.Top[0] + SW_P(0) + 2) >> 2;
                    else
                        Value = (SW_L(Y - 1) + 2 * SW_L(Y - 2) + SW_L(Y - 3) + 2) >> 2;
                    break;

                case 6:
                    Z = 2 * Y - X;
                    if (Z >= 0 && (Z & 1) == 0)
                        Value = (SW_L(Y - (X >> 1) - 1) + SW_L(Y - (X >> 1)) + 1) >> 1;
                    else if (Z >= 0)
                        Value = (SW_L(Y - (X >> 1) - 2) + 2 * SW_L(Y - (X >> 1) - 1) + SW_L(Y - (X >> 1)) + 2) >> 2;
                    else if (Z == -1)
                        Value = (Edge.Left[0] + 2 * Edge.Top[0] + SW_P(0) + 2) >> 2;
                    else
                        Value = (SW_P(X - 1) + 2 * SW_P(X - 2) + SW_P(X - 3) + 2) >> 2;
                    break;

                case 7:
                    if ((Y & 1) == 0)
                        Value = (SW_P(X + (Y >> 1)) + SW_P(X + (Y >> 1) + 1) + 1) >> 1;
                    else
                        Value = (SW_P(X + (Y >> 1)) + 2 * SW_P(X + (Y >> 1) + 1) + SW_P(X + (Y >> 1) + 2) + 2) >> 2;
                    break;

                default:
                    Z = X + 2 * Y;
                    if (Z < 5 && (Z & 1) == 0)
                        Value = (Edge.Left[Y + (X >> 1)] + Edge.Left[Y + (X >> 1) + 1] + 1) >> 1;
                    else if (Z < 5)
                        Value = (Edge.Left[Y + (X >> 1)] + 2 * Edge.Left[Y + (X >> 1) + 1] + Edge.Left[Y + (X >> 1) + 2] + 2) >> 2;
                    else if (Z == 5)
                        Value = (Edge.Left[2] + 3 * Edge.Left[3] + 2) >> 2;
                    else
                        Value = Edge.Left[3];
                    break;
            }

            Target[(SSIZE_T)Y * Stride + X] = (UINT8)Value;
        }
    }
}

/* 8.3.2.2.1: the reference sample filter of intra 8x8 */
static
VOID
SwFilterEdge8x8(
    _Inout_ SW_INTRA_EDGE& Edge)
{
    SW_INTRA_EDGE Source = Edge;
    INT Index;

    if (Source.HasTop)
    {
        if (Source.HasCorner)
            Edge.Top[1] = (UINT8)((Source.Top[0] + 2 * Source.Top[1] + Source.Top[2] + 2) >> 2);
        else
            Edge.Top[1] = (UINT8)((3 * Source.Top[1] + Source.Top[2] + 2) >> 2);
        for (Index = 1; Index < 15; Index++)
            Edge.Top[1 + Index] = (UINT8)((Source.Top[Index] + 2 * Source.Top[1 + Index] + Source.Top[2 + Index] + 2) >> 2);
        Edge.Top[16] = (UINT8)((Source.Top[15] + 3 * Source.Top[16] + 2) >> 2);
    }

    if (Source.HasCorner)
    {
        if (Source.HasTop && Source.HasLeft)
            Edge.Top[0] = (UINT8)((Source.Top[1] + 2 * Source.Top[0] + Source.Left[0] + 2) >> 2);
        else if (Source.HasTop)
            Edge.Top[0] = (UINT8)((3 * Source.Top[0] + Source.Top[1] + 2) >> 2);
        else if (Source.HasLeft)
            Edge.Top[0] = (UINT8)((3 * Source.Top[0] + Source.Left[0] + 2) >> 2);
    }

    if (Source.HasLeft)
    {
        if (Source.HasCorner)
            Edge.Left[0] = (UINT8)((Source.Top[0] + 2 * Source.Left[0] + Source.Left[1] + 2) >> 2);
        else
            Edge.Left[0] = (UINT8)((3 * Source.Left[0] + Source.Left[1] + 2) >> 2);
        for (Index = 1; Index < 7; Index++)
            Edge.Left[Index] = (UINT8)((Source.Left[Index - 1] + 2 * Source.Left[Index] + Source.Left[Index + 1] + 2) >> 2);
        Edge.Left[7] = (UINT8)((Source.Left[6] + 3 * Source.Left[7] + 2) >> 2);
    }
}

/* 8.3.2.2.2 to 8.3.2.2.10 on the filtered samples */
static
VOID
SwPredict8x8(
    _In_ const SW_INTRA_EDGE& Edge,
    _In_ UINT Mode,
    _Out_ UINT8* Target,
    _In_ INT Stride)
{
    INT X;
    INT Y;
    INT Value;
    INT Sum;
    INT Z;

    for (Y = 0; Y < 8; Y++)
    {
        for (X = 0; X < 8; X++)
        {
            switch (Mode)
            {
                case 0:
                    Value = SW_P(X);
                    break;

                case 1:
                    Value = Edge.Left[Y];
                    break;

                case 2:
                    Sum = 0;
                    if (Edge.HasTop && Edge.HasLeft)
                    {
                        for (Z = 0; Z < 8; Z++)
                            Sum += SW_P(Z) + Edge.Left[Z];
                        Value = (Sum + 8) >> 4;
                    }
                    else if (Edge.HasLeft)
                    {
                        for (Z = 0; Z < 8; Z++)
                            Sum += Edge.Left[Z];
                        Value = (Sum + 4) >> 3;
                    }
                    else if (Edge.HasTop)
                    {
                        for (Z = 0; Z < 8; Z++)
                            Sum += SW_P(Z);
                        Value = (Sum + 4) >> 3;
                    }
                    else
                    {
                        Value = 128;
                    }
                    break;

                case 3:
                    if (X == 7 && Y == 7)
                        Value = (SW_P(14) + 3 * SW_P(15) + 2) >> 2;
                    else
                        Value = (SW_P(X + Y) + 2 * SW_P(X + Y + 1) + SW_P(X + Y + 2) + 2) >> 2;
                    break;

                case 4:
                    if (X > Y)
                        Value = (SW_P(X - Y - 2) + 2 * SW_P(X - Y - 1) + SW_P(X - Y) + 2) >> 2;
                    else if (X < Y)
                        Value = (SW_L(Y - X - 2) + 2 * SW_L(Y - X - 1) + SW_L(Y - X) + 2) >> 2;
                    else
                        Value = (SW_P(0) + 2 * Edge.Top[0] + Edge.Left[0] + 2) >> 2;
                    break;

                case 5:
                    Z = 2 * X - Y;
                    if (Z >= 0 && (Z & 1) == 0)
                        Value = (SW_P(X - (Y >> 1) - 1) + SW_P(X - (Y >> 1)) + 1) >> 1;
                    else if (Z >= 0)
                        Value = (SW_P(X - (Y >> 1) - 2) + 2 * SW_P(X - (Y >> 1) - 1) + SW_P(X - (Y >> 1)) + 2) >> 2;
                    else if (Z == -1)
                        Value = (Edge.Left[0] + 2 * Edge.Top[0] + SW_P(0) + 2) >> 2;
                    else
                        Value = (SW_L(Y - 2 * X - 1) + 2 * SW_L(Y - 2 * X - 2) + SW_L(Y - 2 * X - 3) + 2) >> 2;
                    break;

                case 6:
                    Z = 2 * Y - X;
                    if (Z >= 0 && (Z & 1) == 0)
                        Value = (SW_L(Y - (X >> 1) - 1) + SW_L(Y - (X >> 1)) + 1) >> 1;
                    else if (Z >= 0)
                        Value = (SW_L(Y - (X >> 1) - 2) + 2 * SW_L(Y - (X >> 1) - 1) + SW_L(Y - (X >> 1)) + 2) >> 2;
                    else if (Z == -1)
                        Value = (Edge.Left[0] + 2 * Edge.Top[0] + SW_P(0) + 2) >> 2;
                    else
                        Value = (SW_P(X - 2 * Y - 1) + 2 * SW_P(X - 2 * Y - 2) + SW_P(X - 2 * Y - 3) + 2) >> 2;
                    break;

                case 7:
                    if ((Y & 1) == 0)
                        Value = (SW_P(X + (Y >> 1)) + SW_P(X + (Y >> 1) + 1) + 1) >> 1;
                    else
                        Value = (SW_P(X + (Y >> 1)) + 2 * SW_P(X + (Y >> 1) + 1) + SW_P(X + (Y >> 1) + 2) + 2) >> 2;
                    break;

                default:
                    Z = X + 2 * Y;
                    if (Z < 13 && (Z & 1) == 0)
                        Value = (Edge.Left[Y + (X >> 1)] + Edge.Left[Y + (X >> 1) + 1] + 1) >> 1;
                    else if (Z < 13)
                        Value = (Edge.Left[Y + (X >> 1)] + 2 * Edge.Left[Y + (X >> 1) + 1] + Edge.Left[Y + (X >> 1) + 2] + 2) >> 2;
                    else if (Z == 13)
                        Value = (Edge.Left[6] + 3 * Edge.Left[7] + 2) >> 2;
                    else
                        Value = Edge.Left[7];
                    break;
            }

            Target[(SSIZE_T)Y * Stride + X] = (UINT8)Value;
        }
    }
}

/* 8.3.3 and 8.3.4: 16x16 luma or 8x8 chroma prediction */
static
VOID
SwPredictLarge(
    _In_ const SW_INTRA_EDGE& Edge,
    _In_ UINT Mode,
    _In_ BOOLEAN IsChroma,
    _Out_ UINT8* Target,
    _In_ INT Stride)
{
    INT Size = IsChroma ? 8 : 16;
    INT Half = Size / 2;
    INT X;
    INT Y;
    INT Index;
    INT H = 0;
    INT V = 0;
    INT A;
    INT B;
    INT C;
    INT SumTop;
    INT SumLeft;
    INT Value;
    INT Block;

    /* Chroma numbers its modes DC, horizontal, vertical, plane */
    if (IsChroma)
        Mode = (Mode == 0) ? 2 : ((Mode == 1) ? 1 : ((Mode == 2) ? 0 : 3));

    switch (Mode)
    {
        case 0:
            for (Y = 0; Y < Size; Y++)
                memcpy(Target + (SSIZE_T)Y * Stride, &Edge.Top[1], Size);
            break;

        case 1:
            for (Y = 0; Y < Size; Y++)
                memset(Target + (SSIZE_T)Y * Stride, Edge.Left[Y], Size);
            break;

        case 2:
            if (!IsChroma)
            {
                SumTop = 0;
                SumLeft = 0;
                for (Index = 0; Index < 16; Index++)
                {
                    SumTop += SW_P(Index);
                    SumLeft += Edge.Left[Index];
                }

                if (Edge.HasTop && Edge.HasLeft)
                    Value = (SumTop + SumLeft + 16) >> 5;
                else if (Edge.HasLeft)
                    Value = (SumLeft + 8) >> 4;
                else if (Edge.HasTop)
                    Value = (SumTop + 8) >> 4;
                else
                    Value = 128;

                for (Y = 0; Y < 16; Y++)
                    memset(Target + (SSIZE_T)Y * Stride, Value, 16);
                break;
            }

            /* 8.3.4.1: each 4x4 chroma block has its own preference between the two edges */
            for (Block = 0; Block < 4; Block++)
            {
                INT Bx = (Block & 1) * 4;
                INT By = (Block >> 1) * 4;
                BOOLEAN PreferTop = (Bx > 0 && By == 0);
                BOOLEAN PreferLeft = (Bx == 0 && By > 0);

                SumTop = 0;
                SumLeft = 0;
                for (Index = 0; Index < 4; Index++)
                {
                    SumTop += SW_P(Bx + Index);
                    SumLeft += Edge.Left[By + Index];
                }

                if (PreferTop)
                    Value = Edge.HasTop ? (SumTop + 2) >> 2 : (Edge.HasLeft ? (SumLeft + 2) >> 2 : 128);
                else if (PreferLeft)
                    Value = Edge.HasLeft ? (SumLeft + 2) >> 2 : (Edge.HasTop ? (SumTop + 2) >> 2 : 128);
                else if (Edge.HasTop && Edge.HasLeft)
                    Value = (SumTop + SumLeft + 4) >> 3;
                else if (Edge.HasLeft)
                    Value = (SumLeft + 2) >> 2;
                else if (Edge.HasTop)
                    Value = (SumTop + 2) >> 2;
                else
                    Value = 128;

                for (Y = 0; Y < 4; Y++)
                    memset(Target + (SSIZE_T)(By + Y) * Stride + Bx, Value, 4);
            }
            break;

        default:
            for (Index = 0; Index < Half; Index++)
            {
                H += (Index + 1) * (SW_P(Half + Index) - SW_P(Half - 2 - Index));
                V += (Index + 1) * (SW_L(Half + Index) - SW_L(Half - 2 - Index));
            }

            A = 16 * (Edge.Left[Size - 1] + SW_P(Size - 1));
            B = IsChroma ? (34 * H + 32) >> 6 : (5 * H + 32) >> 6;
            C = IsChroma ? (34 * V + 32) >> 6 : (5 * V + 32) >> 6;
            for (Y = 0; Y < Size; Y++)
            {
                for (X = 0; X < Size; X++)
                    Target[(SSIZE_T)Y * Stride + X] = SwClip1((A + B * (X - Half + 1) + C * (Y - Half + 1) + 16) >> 5);
            }
            break;
    }
}

#undef SW_P
#undef SW_L

/* 8.5.12: 4x4 inverse transform, added to the prediction in place */
static
VOID
SwAddInverse4x4(
    _In_reads_(16) const INT32* Coefficients,
    _Inout_ UINT8* Target,
    _In_ INT Stride)
{
    INT32 Rows[16];
    INT32 E;
    INT32 F;
    INT32 G;
    INT32 H;
    INT Index;

    for (Index = 0; Index < 4; Index++)
    {
        const INT32* D = &Coefficients[Index * 4];

        E = D[0] + D[2];
        F = D[0] - D[2];
        G = (D[1] >> 1) - D[3];
        H = D[1] + (D[3] >> 1);
        Rows[Index * 4 + 0] = E + H;
        Rows[Index * 4 + 1] = F + G;
        Rows[Index * 4 + 2] = F - G;
        Rows[Index * 4 + 3] = E - H;
    }

    for (Index = 0; Index < 4; Index++)
    {
        E = Rows[Index] + Rows[8 + Index];
        F = Rows[Index] - Rows[8 + Index];
        G = (Rows[4 + Index] >> 1) - Rows[12 + Index];
        H = Rows[4 + Index] + (Rows[12 + Index] >> 1);
        Target[Index] = SwClip1(Target[Index] + ((E + H + 32) >> 6));
        Target[Stride + Index] = SwClip1(Target[Stride + Index] + ((F + G + 32) >> 6));
        Target[2 * Stride + Index] = SwClip1(Target[2 * Stride + Index] + ((F - G + 32) >> 6));
        Target[3 * Stride + Index] = SwClip1(Target[3 * Stride + Index] + ((E - H + 32) >> 6));
    }
}

/* 8.5.13: one dimension of the 8x8 inverse transform */
static
VOID
SwInverse8(
    _In_reads_(8) const INT32* D,
    _Out_writes_(8) INT32* Out)
{
    INT32 A0 = D[0] + D[4];
    INT32 A4 = D[0] - D[4];
    INT32 A2 = (D[2] >> 1) - D[6];
    INT32 A6 = D[2] + (D[6] >> 1);
    INT32 B0 = A0 + A6;
    INT32 B2 = A4 + A2;
    INT32 B4 = A4 - A2;
    INT32 B6 = A0 - A6;
    INT32 A1 = -D[3] + D[5] - D[7] - (D[7] >> 1);
    INT32 A3 = D[1] + D[7] - D[3] - (D[3] >> 1);
    INT32 A5 = -D[1] + D[7] + D[5] + (D[5] >> 1);
    INT32 A7 = D[3] + D[5] + D[1] + (D[1] >> 1);
    INT32 B1 = A1 + (A7 >> 2);
    INT32 B7 = A7 - (A1 >> 2);
    INT32 B3 = A3 + (A5 >> 2);
    INT32 B5 = (A3 >> 2) - A5;

    Out[0] = B0 + B7;
    Out[1] = B2 + B5;
    Out[2] = B4 + B3;
    Out[3] = B6 + B1;
    Out[4] = B6 - B1;
    Out[5] = B4 - B3;
    Out[6] = B2 - B5;
    Out[7] = B0 - B7;
}

static
VOID
SwAddInverse8x8(
    _In_reads_(64) const INT32* Coefficients,
    _Inout_ UINT8* Target,
    _In_ INT Stride)
{
    INT32 Rows[64];
    INT32 Column[8];
    INT32 Result[8];
    INT Index;
    INT Inner;

    for (Index = 0; Index < 8; Index++)
        SwInverse8(&Coefficients[Index * 8], &Rows[Index * 8]);

    for (Index = 0; Index < 8; Index++)
    {
        for (Inner = 0; Inner < 8; Inner++)
            Column[Inner] = Rows[Inner * 8 + Index];
        SwInverse8(Column, Result);
        for (Inner = 0; Inner < 8; Inner++)
            Target[(SSIZE_T)Inner * Stride + Index] = SwClip1(Target[(SSIZE_T)Inner * Stride + Index] + ((Result[Inner] + 32) >> 6));
    }
}

/* 8.5.12.1: scales one 4x4 block; the DC stays as it is when it came from a separate transform */
static
BOOLEAN
SwScale4x4(
    _In_reads_(16) const INT16* Levels,
    _In_reads_(16) const INT32* Scale,
    _In_ INT Qp,
    _In_ BOOLEAN HasDc,
    _In_ INT32 Dc,
    _Out_writes_(16) INT32* Out)
{
    BOOLEAN IsCoded = HasDc && Dc != 0;
    INT Shift;
    INT Index;

    Out[0] = HasDc ? Dc : 0;
    for (Index = HasDc ? 1 : 0; Index < 16; Index++)
    {
        if (Levels[Index] == 0)
        {
            Out[Index] = 0;
            continue;
        }

        IsCoded = TRUE;
        if (Qp >= 24)
        {
            Out[Index] = (Levels[Index] * Scale[Index]) << (Qp / 6 - 4);
        }
        else
        {
            Shift = 4 - Qp / 6;
            Out[Index] = (Levels[Index] * Scale[Index] + (1 << (Shift - 1))) >> Shift;
        }
    }

    return IsCoded;
}

static
BOOLEAN
SwScale8x8(
    _In_reads_(64) const INT16* Levels,
    _In_reads_(64) const INT32* Scale,
    _In_ INT Qp,
    _Out_writes_(64) INT32* Out)
{
    BOOLEAN IsCoded = FALSE;
    INT Shift;
    INT Index;

    for (Index = 0; Index < 64; Index++)
    {
        if (Levels[Index] == 0)
        {
            Out[Index] = 0;
            continue;
        }

        IsCoded = TRUE;
        if (Qp >= 36)
        {
            Out[Index] = (Levels[Index] * Scale[Index]) << (Qp / 6 - 6);
        }
        else
        {
            Shift = 6 - Qp / 6;
            Out[Index] = (Levels[Index] * Scale[Index] + (1 << (Shift - 1))) >> Shift;
        }
    }

    return IsCoded;
}

UINT8*
SwH264Decoder::LumaAt(
    _In_ UINT X,
    _In_ UINT Y)
{
    return Current->Plane[0] + (SSIZE_T)(MbY * 16 + Y) * Current->Stride[0] + MbX * 16 + X;
}

VOID
SwH264Decoder::AddLuma4x4(
    _In_ UINT Blk,
    _In_ UINT ListIndex)
{
    INT32 Coefficients[16];

    if (SwScale4x4(Residual.Luma[Blk], LevelScale4x4[ListIndex][QpY % 6], QpY, FALSE, 0, Coefficients))
        SwAddInverse4x4(Coefficients, LumaAt(SwBlockX[Blk] * 4, SwBlockY[Blk] * 4), Current->Stride[0]);
}

VOID
SwH264Decoder::AddLuma8x8(
    _In_ UINT Block8x8,
    _In_ UINT ListIndex)
{
    INT32 Coefficients[64];

    if (SwScale8x8(Residual.Luma8x8[Block8x8], LevelScale8x8[ListIndex][QpY % 6], QpY, Coefficients))
        SwAddInverse8x8(Coefficients, LumaAt((Block8x8 & 1) * 8, (Block8x8 >> 1) * 8), Current->Stride[0]);
}

VOID
SwH264Decoder::AddLumaResidual(VOID)
{
    UINT Blk;

    if (Mb->CbpLuma == 0)
        return;

    for (Blk = 0; Blk < (Mb->Transform8x8 ? 4u : 16u); Blk++)
    {
        if (!(Mb->CbpLuma & (1u << (Mb->Transform8x8 ? Blk : Blk >> 2))))
            continue;

        if (Mb->Transform8x8)
            AddLuma8x8(Blk, 1);
        else
            AddLuma4x4(Blk, 3);
    }
}

VOID
SwH264Decoder::ReconstructIntra4x4(VOID)
{
    SW_INTRA_EDGE Edge;
    UINT Blk;
    UINT X;
    UINT Y;
    BOOLEAN TopRight;

    for (Blk = 0; Blk < 16; Blk++)
    {
        X = SwBlockX[Blk];
        Y = SwBlockY[Blk];
        TopRight = (Y > 0 && X < 3 && SwBlockIndex[Y - 1][X + 1] < Blk);
        GatherEdge(0, X * 4, Y * 4, 4, TopRight, &Edge);
        SwPredict4x4(Edge, (UINT)Mb->IntraModes[Blk], LumaAt(X * 4, Y * 4), Current->Stride[0]);
        AddLuma4x4(Blk, 0);
    }
}

VOID
SwH264Decoder::ReconstructIntra8x8(VOID)
{
    SW_INTRA_EDGE Edge;
    UINT Block8x8;

    for (Block8x8 = 0; Block8x8 < 4; Block8x8++)
    {
        GatherEdge(0, (Block8x8 & 1) * 8, (Block8x8 >> 1) * 8, 8, Block8x8 == 2, &Edge);
        SwFilterEdge8x8(Edge);
        SwPredict8x8(Edge, (UINT)Mb->IntraModes[Block8x8 * 4], LumaAt((Block8x8 & 1) * 8, (Block8x8 >> 1) * 8),
                     Current->Stride[0]);
        AddLuma8x8(Block8x8, 0);
    }
}

VOID
SwH264Decoder::ReconstructIntra16x16(VOID)
{
    const INT32* Scale = LevelScale4x4[0][QpY % 6];
    SW_INTRA_EDGE Edge;
    INT32 Rows[16];
    INT32 Dc[16];
    INT32 Coefficients[16];
    INT32 Value;
    UINT Blk;
    INT Index;

    GatherEdge(0, 0, 0, 16, FALSE, &Edge);
    SwPredictLarge(Edge, Intra16x16Mode, FALSE, LumaAt(0, 0), Current->Stride[0]);

    /* 8.5.10: Hadamard of the DC levels, then their scaling */
    for (Index = 0; Index < 4; Index++)
    {
        const INT16* C = &Residual.LumaDc[Index * 4];

        Rows[Index * 4 + 0] = C[0] + C[1] + C[2] + C[3];
        Rows[Index * 4 + 1] = C[0] + C[1] - C[2] - C[3];
        Rows[Index * 4 + 2] = C[0] - C[1] - C[2] + C[3];
        Rows[Index * 4 + 3] = C[0] - C[1] + C[2] - C[3];
    }

    for (Index = 0; Index < 4; Index++)
    {
        INT32 F[4];

        F[0] = Rows[Index] + Rows[4 + Index] + Rows[8 + Index] + Rows[12 + Index];
        F[1] = Rows[Index] + Rows[4 + Index] - Rows[8 + Index] - Rows[12 + Index];
        F[2] = Rows[Index] - Rows[4 + Index] - Rows[8 + Index] + Rows[12 + Index];
        F[3] = Rows[Index] - Rows[4 + Index] + Rows[8 + Index] - Rows[12 + Index];
        for (INT Row = 0; Row < 4; Row++)
        {
            Value = F[Row];
            if (QpY >= 36)
                Dc[Row * 4 + Index] = (Value * Scale[0]) << (QpY / 6 - 6);
            else
                Dc[Row * 4 + Index] = (Value * Scale[0] + (1 << (5 - QpY / 6))) >> (6 - QpY / 6);
        }
    }

    for (Blk = 0; Blk < 16; Blk++)
    {
        if (SwScale4x4(Residual.Luma[Blk], Scale, QpY, TRUE, Dc[SwBlockY[Blk] * 4 + SwBlockX[Blk]], Coefficients))
            SwAddInverse4x4(Coefficients, LumaAt(SwBlockX[Blk] * 4, SwBlockY[Blk] * 4), Current->Stride[0]);
    }
}

VOID
SwH264Decoder::ReconstructChroma(
    _In_ BOOLEAN IsIntra)
{
    SW_INTRA_EDGE Edge;
    INT32 Coefficients[16];
    INT32 Dc[4];
    INT16 C[4];
    UINT8* Origin;
    UINT Plane;
    UINT Blk;
    INT Offset;
    INT Qp;
    UINT ListIndex;

    for (Plane = 0; Plane < 2; Plane++)
    {
        Origin = Current->Plane[Plane + 1] + (SSIZE_T)(MbY * 8) * Current->Stride[Plane + 1] + MbX * 8;
        if (IsIntra)
        {
            GatherEdge(Plane + 1, 0, 0, 8, FALSE, &Edge);
            SwPredictLarge(Edge, Mb->ChromaPredMode, TRUE, Origin, Current->Stride[Plane + 1]);
        }

        if (Mb->CbpChroma == 0)
            continue;

        Offset = (Plane == 0) ? ActivePps.ChromaQpIndexOffset : ActivePps.SecondChromaQpIndexOffset;
        Qp = SwChromaQp[SwClip3(0, 51, QpY + Offset)];
        ListIndex = (IsIntra ? 1 : 4) + Plane;

        /* 8.5.11: 2x2 Hadamard and scaling of the DC levels */
        memcpy(C, Residual.ChromaDc[Plane], sizeof(C));
        Dc[0] = C[0] + C[1] + C[2] + C[3];
        Dc[1] = C[0] - C[1] + C[2] - C[3];
        Dc[2] = C[0] + C[1] - C[2] - C[3];
        Dc[3] = C[0] - C[1] - C[2] + C[3];
        for (Blk = 0; Blk < 4; Blk++)
            Dc[Blk] = ((Dc[Blk] * LevelScale4x4[ListIndex][Qp % 6][0]) << (Qp / 6)) >> 5;

        for (Blk = 0; Blk < 4; Blk++)
        {
            if (SwScale4x4(Residual.Chroma[Plane][Blk], LevelScale4x4[ListIndex][Qp % 6], Qp, TRUE, Dc[Blk], Coefficients))
            {
                SwAddInverse4x4(Coefficients, Origin + (SSIZE_T)((Blk >> 1) * 4) * Current->Stride[Plane + 1] + (Blk & 1) * 4,
                                Current->Stride[Plane + 1]);
            }
        }
    }
}

VOID
SwH264Decoder::Reconstruct(VOID)
{
    BOOLEAN IsIntra = SwIsIntra(Mb->Kind);

    QpY = Mb->QpY;
    switch (Mb->Kind)
    {
        case SwMbIntraPcm:
            return;

        case SwMbIntra4x4:
            ReconstructIntra4x4();
            break;

        case SwMbIntra8x8:
            ReconstructIntra8x8();
            break;

        case SwMbIntra16x16:
            ReconstructIntra16x16();
            break;

        default:
            AddLumaResidual();
            break;
    }

    ReconstructChroma(IsIntra);
}

/* 8.5.9: LevelScale for every list and qP % 6 of the active parameter sets */
VOID
SwH264Decoder::PrepareScaling(VOID)
{
    static const UINT8 Normal4x4[6][3] =
    {
        { 10, 16, 13 }, { 11, 18, 14 }, { 13, 20, 16 }, { 14, 23, 18 }, { 16, 25, 20 }, { 18, 29, 23 },
    };
    static const UINT8 Normal8x8[6][6] =
    {
        { 20, 18, 32, 19, 25, 24 }, { 22, 19, 35, 21, 28, 26 }, { 26, 23, 42, 24, 33, 31 },
        { 28, 25, 45, 26, 35, 33 }, { 32, 28, 51, 30, 40, 38 }, { 36, 32, 58, 34, 46, 43 },
    };
    UINT8 Lists4x4[6][16];
    UINT8 Lists8x8[2][64];
    UINT List;
    UINT M;
    UINT Index;
    UINT Position;
    UINT X;
    UINT Y;
    UINT Class;

    H264ResolveScalingLists(ActiveSps, ActivePps, Lists4x4, Lists8x8);

    for (List = 0; List < 6; List++)
    {
        for (M = 0; M < 6; M++)
        {
            for (Index = 0; Index < 16; Index++)
            {
                Position = SwZigzag4x4[Index];
                X = Position & 3;
                Y = Position >> 2;
                Class = ((X & 1) == 0 && (Y & 1) == 0) ? 0 : (((X & 1) == 1 && (Y & 1) == 1) ? 1 : 2);
                LevelScale4x4[List][M][Position] = Lists4x4[List][Index] * Normal4x4[M][Class];
            }
        }
    }

    for (List = 0; List < 2; List++)
    {
        for (M = 0; M < 6; M++)
        {
            for (Index = 0; Index < 64; Index++)
            {
                Position = SwZigzag8x8[Index];
                X = Position & 7;
                Y = Position >> 3;
                if ((X & 3) == 0 && (Y & 3) == 0)
                    Class = 0;
                else if ((X & 1) == 1 && (Y & 1) == 1)
                    Class = 1;
                else if ((X & 3) == 2 && (Y & 3) == 2)
                    Class = 2;
                else if (((X & 3) == 0 && (Y & 1) == 1) || ((X & 1) == 1 && (Y & 3) == 0))
                    Class = 3;
                else if (((X & 3) == 0 && (Y & 3) == 2) || ((X & 3) == 2 && (Y & 3) == 0))
                    Class = 4;
                else
                    Class = 5;
                LevelScale8x8[List][M][Position] = Lists8x8[List][Index] * Normal8x8[M][Class];
            }
        }
    }
}
