/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Macroblock analysis, transform, quantization, reconstruction and coding
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

#include <emmintrin.h>

/* Raster position of each coefficient in frame zigzag order */
static const UINT8 AvcZigzag[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };

/* Position of each 4x4 luma block, in 4x4 units, by luma4x4BlkIdx */
static const UINT8 AvcBlockX[16] = { 0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3 };
static const UINT8 AvcBlockY[16] = { 0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3 };

/* Forward quantizer and dequantizer scales by QP % 6 and coefficient class */
static const INT AvcQuantScale[6][3] =
{
    { 13107, 5243, 8066 }, { 11916, 4660, 7490 }, { 10082, 4194, 6554 },
    { 9362, 3647, 5825 }, { 8192, 3355, 5243 }, { 7282, 2893, 4559 },
};

static const INT AvcDequantScale[6][3] =
{
    { 10, 16, 13 }, { 11, 18, 14 }, { 13, 20, 16 }, { 14, 23, 18 }, { 16, 25, 20 }, { 18, 29, 23 },
};

/* Table 9-4 read backwards: the codeNum of each inter coded_block_pattern */
static const UINT8 AvcInterCbpCodes[48] =
{
    0, 2, 3, 7, 4, 8, 17, 13, 5, 18, 9, 14, 10, 15, 16, 11,
    1, 32, 33, 36, 34, 37, 44, 40, 35, 45, 38, 41, 39, 42, 43, 19,
    6, 24, 25, 20, 26, 21, 46, 28, 27, 47, 22, 29, 23, 30, 31, 12,
};

/* Largest level every CAVLC escape can carry */
constexpr INT AvcMaxLevel = 2047;

enum
{
    AvcIntraVertical = 0,
    AvcIntraHorizontal = 1,
    AvcIntraDc = 2,
    AvcIntraPlane = 3,
};

enum
{
    AvcChromaDc = 0,
    AvcChromaHorizontal = 1,
    AvcChromaVertical = 2,
    AvcChromaPlane = 3,
};

static
INT
AvcCoefficientClass(
    _In_ UINT Raster)
{
    UINT Row = Raster / 4;
    UINT Column = Raster % 4;

    if ((Row & 1) == 0 && (Column & 1) == 0)
        return 0;
    if ((Row & 1) != 0 && (Column & 1) != 0)
        return 1;
    return 2;
}

static
UINT8
AvcClip(
    _In_ INT Value)
{
    return (UINT8)(Value < 0 ? 0 : (Value > 255 ? 255 : Value));
}

/* Integer core transform of a 4x4 residual, rows then columns */
static
VOID
AvcForward4x4(
    _In_reads_(16) const INT* Residual,
    _Out_writes_(16) INT* Out)
{
    INT Temp[16];
    UINT Index;

    for (Index = 0; Index < 4; Index++)
    {
        const INT* Row = Residual + Index * 4;
        INT Sum03 = Row[0] + Row[3];
        INT Sum12 = Row[1] + Row[2];
        INT Diff03 = Row[0] - Row[3];
        INT Diff12 = Row[1] - Row[2];

        Temp[Index * 4 + 0] = Sum03 + Sum12;
        Temp[Index * 4 + 1] = 2 * Diff03 + Diff12;
        Temp[Index * 4 + 2] = Sum03 - Sum12;
        Temp[Index * 4 + 3] = Diff03 - 2 * Diff12;
    }

    for (Index = 0; Index < 4; Index++)
    {
        INT Sum03 = Temp[Index] + Temp[12 + Index];
        INT Sum12 = Temp[4 + Index] + Temp[8 + Index];
        INT Diff03 = Temp[Index] - Temp[12 + Index];
        INT Diff12 = Temp[4 + Index] - Temp[8 + Index];

        Out[Index] = Sum03 + Sum12;
        Out[4 + Index] = 2 * Diff03 + Diff12;
        Out[8 + Index] = Sum03 - Sum12;
        Out[12 + Index] = Diff03 - 2 * Diff12;
    }
}

/* The decoder's inverse transform (8.5.12.2), producing the residual */
static
VOID
AvcInverse4x4(
    _In_reads_(16) const INT* Scaled,
    _Out_writes_(16) INT* Residual)
{
    INT Temp[16];
    UINT Index;

    for (Index = 0; Index < 4; Index++)
    {
        const INT* Row = Scaled + Index * 4;
        INT E0 = Row[0] + Row[2];
        INT E1 = Row[0] - Row[2];
        INT E2 = (Row[1] >> 1) - Row[3];
        INT E3 = Row[1] + (Row[3] >> 1);

        Temp[Index * 4 + 0] = E0 + E3;
        Temp[Index * 4 + 1] = E1 + E2;
        Temp[Index * 4 + 2] = E1 - E2;
        Temp[Index * 4 + 3] = E0 - E3;
    }

    for (Index = 0; Index < 4; Index++)
    {
        INT G0 = Temp[Index] + Temp[8 + Index];
        INT G1 = Temp[Index] - Temp[8 + Index];
        INT G2 = (Temp[4 + Index] >> 1) - Temp[12 + Index];
        INT G3 = Temp[4 + Index] + (Temp[12 + Index] >> 1);

        Residual[Index] = (G0 + G3 + 32) >> 6;
        Residual[4 + Index] = (G1 + G2 + 32) >> 6;
        Residual[8 + Index] = (G1 - G2 + 32) >> 6;
        Residual[12 + Index] = (G0 - G3 + 32) >> 6;
    }
}

static
INT
AvcQuantize(
    _In_ INT Value,
    _In_ INT Scale,
    _In_ INT Rounding,
    _In_ UINT Shift)
{
    INT Magnitude = (INT)(((INT64)(Value < 0 ? -Value : Value) * Scale + Rounding) >> Shift);

    if (Magnitude > AvcMaxLevel)
        Magnitude = AvcMaxLevel;
    return Value < 0 ? -Magnitude : Magnitude;
}

/* Quantizes the coefficients of one block into zigzag order; FirstIndex 1 leaves the DC out */
static
UINT
AvcQuantizeBlock(
    _In_reads_(16) const INT* Coefficients,
    _In_ UINT Qp,
    _In_ BOOLEAN IsIntra,
    _In_ UINT FirstIndex,
    _Out_writes_(16) INT16* Levels)
{
    UINT Shift = 15 + Qp / 6;
    INT Rounding = IsIntra ? (1 << Shift) / 3 : (1 << Shift) / 6;
    UINT NonZero = 0;
    UINT Index;

    Levels[0] = 0;
    for (Index = FirstIndex; Index < 16; Index++)
    {
        UINT Raster = AvcZigzag[Index];

        Levels[Index] = (INT16)AvcQuantize(Coefficients[Raster], AvcQuantScale[Qp % 6][AvcCoefficientClass(Raster)],
                                           Rounding, Shift);
        if (Levels[Index] != 0)
            NonZero++;
    }

    return NonZero;
}

/* Scaled coefficients in raster order from zigzag levels */
static
VOID
AvcDequantizeBlock(
    _In_reads_(16) const INT16* Levels,
    _In_ UINT Qp,
    _Out_writes_(16) INT* Scaled)
{
    UINT Index;

    for (Index = 0; Index < 16; Index++)
    {
        UINT Raster = AvcZigzag[Index];

        Scaled[Raster] = (Levels[Index] * AvcDequantScale[Qp % 6][AvcCoefficientClass(Raster)]) << (Qp / 6);
    }
}

static
UINT
AvcSad16x16(
    _In_ const UINT8* First,
    _In_ INT FirstStride,
    _In_ const UINT8* Second,
    _In_ INT SecondStride)
{
    __m128i Sum = _mm_setzero_si128();
    UINT Row;

    for (Row = 0; Row < 16; Row++)
    {
        __m128i A = _mm_loadu_si128(reinterpret_cast<const __m128i*>(First + (SIZE_T)Row * FirstStride));
        __m128i B = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Second + (SSIZE_T)Row * SecondStride));

        Sum = _mm_add_epi64(Sum, _mm_sad_epu8(A, B));
    }

    return (UINT)(_mm_cvtsi128_si32(Sum) + _mm_cvtsi128_si32(_mm_srli_si128(Sum, 8)));
}

static
UINT
AvcSadBlock(
    _In_ const UINT8* First,
    _In_ INT FirstStride,
    _In_ const UINT8* Second,
    _In_ INT SecondStride,
    _In_ UINT Size)
{
    UINT Total = 0;
    UINT Row;
    UINT Column;

    for (Row = 0; Row < Size; Row++)
    {
        for (Column = 0; Column < Size; Column++)
        {
            INT Delta = (INT)First[(SIZE_T)Row * FirstStride + Column] - (INT)Second[(SIZE_T)Row * SecondStride + Column];

            Total += (UINT)(Delta < 0 ? -Delta : Delta);
        }
    }

    return Total;
}

/* Intra 16x16 prediction (8.3.3) from the reconstructed neighbors */
static
VOID
AvcPredictLuma16x16(
    _In_ UINT Mode,
    _In_ const UINT8* Recon,
    _In_ INT Stride,
    _In_ BOOLEAN HasLeft,
    _In_ BOOLEAN HasTop,
    _Out_writes_(256) UINT8* Pred)
{
    const UINT8* Top = Recon - Stride;
    INT Sum = 0;
    INT H = 0;
    INT V = 0;
    INT A;
    INT B;
    INT C;
    UINT X;
    UINT Y;

    switch (Mode)
    {
        case AvcIntraVertical:
            for (Y = 0; Y < 16; Y++)
                memcpy(Pred + Y * 16, Top, 16);
            break;

        case AvcIntraHorizontal:
            for (Y = 0; Y < 16; Y++)
                memset(Pred + Y * 16, Recon[(SSIZE_T)Y * Stride - 1], 16);
            break;

        case AvcIntraDc:
            for (X = 0; X < 16; X++)
            {
                if (HasTop)
                    Sum += Top[X];
                if (HasLeft)
                    Sum += Recon[(SSIZE_T)X * Stride - 1];
            }
            if (HasTop && HasLeft)
                Sum = (Sum + 16) >> 5;
            else if (HasTop || HasLeft)
                Sum = (Sum + 8) >> 4;
            else
                Sum = 128;
            memset(Pred, Sum, 256);
            break;

        default:
            for (X = 0; X < 8; X++)
            {
                H += (INT)(X + 1) * (Top[8 + X] - Top[6 - (INT)X]);
                V += (INT)(X + 1) * (Recon[(SSIZE_T)(8 + X) * Stride - 1] - Recon[(SSIZE_T)(6 - (INT)X) * Stride - 1]);
            }
            A = 16 * (Recon[(SSIZE_T)15 * Stride - 1] + Top[15]);
            B = (5 * H + 32) >> 6;
            C = (5 * V + 32) >> 6;
            for (Y = 0; Y < 16; Y++)
            {
                for (X = 0; X < 16; X++)
                    Pred[Y * 16 + X] = AvcClip((A + B * ((INT)X - 7) + C * ((INT)Y - 7) + 16) >> 5);
            }
            break;
    }
}

/* Intra chroma prediction (8.3.4) for one 8x8 component */
static
VOID
AvcPredictChroma8x8(
    _In_ UINT Mode,
    _In_ const UINT8* Recon,
    _In_ INT Stride,
    _In_ BOOLEAN HasLeft,
    _In_ BOOLEAN HasTop,
    _Out_writes_(64) UINT8* Pred)
{
    const UINT8* Top = Recon - Stride;
    UINT Block;
    INT H = 0;
    INT V = 0;
    INT A;
    INT B;
    INT C;
    UINT X;
    UINT Y;

    switch (Mode)
    {
        case AvcChromaDc:
            for (Block = 0; Block < 4; Block++)
            {
                UINT OffsetX = (Block & 1) * 4;
                UINT OffsetY = (Block >> 1) * 4;
                INT SumTop = 0;
                INT SumLeft = 0;
                INT Value;

                for (X = 0; X < 4; X++)
                {
                    SumTop += Top[OffsetX + X];
                    SumLeft += Recon[(SSIZE_T)(OffsetY + X) * Stride - 1];
                }

                /* The top right block prefers the top row, the bottom left one the left column */
                if (Block == 1)
                {
                    if (HasTop)
                        Value = (SumTop + 2) >> 2;
                    else if (HasLeft)
                        Value = (SumLeft + 2) >> 2;
                    else
                        Value = 128;
                }
                else if (Block == 2)
                {
                    if (HasLeft)
                        Value = (SumLeft + 2) >> 2;
                    else if (HasTop)
                        Value = (SumTop + 2) >> 2;
                    else
                        Value = 128;
                }
                else
                {
                    if (HasTop && HasLeft)
                        Value = (SumTop + SumLeft + 4) >> 3;
                    else if (HasLeft)
                        Value = (SumLeft + 2) >> 2;
                    else if (HasTop)
                        Value = (SumTop + 2) >> 2;
                    else
                        Value = 128;
                }

                for (Y = 0; Y < 4; Y++)
                    memset(Pred + (OffsetY + Y) * 8 + OffsetX, Value, 4);
            }
            break;

        case AvcChromaHorizontal:
            for (Y = 0; Y < 8; Y++)
                memset(Pred + Y * 8, Recon[(SSIZE_T)Y * Stride - 1], 8);
            break;

        case AvcChromaVertical:
            for (Y = 0; Y < 8; Y++)
                memcpy(Pred + Y * 8, Top, 8);
            break;

        default:
            for (X = 0; X < 4; X++)
            {
                H += (INT)(X + 1) * (Top[4 + X] - Top[2 - (INT)X]);
                V += (INT)(X + 1) * (Recon[(SSIZE_T)(4 + X) * Stride - 1] - Recon[(SSIZE_T)(2 - (INT)X) * Stride - 1]);
            }
            A = 16 * (Recon[(SSIZE_T)7 * Stride - 1] + Top[7]);
            B = (34 * H + 32) >> 6;
            C = (34 * V + 32) >> 6;
            for (Y = 0; Y < 8; Y++)
            {
                for (X = 0; X < 8; X++)
                    Pred[Y * 8 + X] = AvcClip((A + B * ((INT)X - 3) + C * ((INT)Y - 3) + 16) >> 5);
            }
            break;
    }
}

/* Chroma sample interpolation (8.4.2.2.2) at eighth sample precision */
static
VOID
AvcCompensateChroma(
    _In_ AvcPicture* Reference,
    _In_ UINT Component,
    _In_ INT X,
    _In_ INT Y,
    _In_reads_(2) const INT* Mv,
    _Out_writes_(64) UINT8* Pred)
{
    INT Stride = Reference->Stride(Component);
    INT FracX = Mv[0] & 7;
    INT FracY = Mv[1] & 7;
    const UINT8* Source = Reference->Plane(Component) + (SSIZE_T)(Y + (Mv[1] >> 3)) * Stride + X + (Mv[0] >> 3);
    UINT Row;
    UINT Column;

    for (Row = 0; Row < 8; Row++)
    {
        const UINT8* Line = Source + (SSIZE_T)Row * Stride;

        for (Column = 0; Column < 8; Column++)
        {
            Pred[Row * 8 + Column] = (UINT8)(((8 - FracX) * (8 - FracY) * Line[Column] +
                                              FracX * (8 - FracY) * Line[Column + 1] +
                                              (8 - FracX) * FracY * Line[Column + Stride] +
                                              FracX * FracY * Line[Column + Stride + 1] + 32) >> 6);
        }
    }
}

const AVC_MB_INFO*
AvcEncoder::Neighbor(
    _In_ INT MbX,
    _In_ INT MbY,
    _In_ UINT Slice) const
{
    const AVC_MB_INFO* Info;

    if (MbX < 0 || MbY < 0 || MbX >= (INT)WidthInMbs || MbY >= (INT)HeightInMbs)
        return nullptr;

    Info = &MbInfo[(SIZE_T)MbY * WidthInMbs + MbX];
    return Info->Slice == Slice ? Info : nullptr;
}

static
INT
AvcCombineNc(
    _In_ BOOLEAN HasA,
    _In_ INT A,
    _In_ BOOLEAN HasB,
    _In_ INT B)
{
    if (HasA && HasB)
        return (A + B + 1) >> 1;
    if (HasA)
        return A;
    if (HasB)
        return B;
    return 0;
}

INT
AvcEncoder::LumaNc(
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_ UINT BlockX,
    _In_ UINT BlockY,
    _In_ const AVC_MB_INFO& Current,
    _In_ UINT Slice) const
{
    const AVC_MB_INFO* Left = Neighbor((INT)MbX - 1, MbY, Slice);
    const AVC_MB_INFO* Top = Neighbor(MbX, (INT)MbY - 1, Slice);
    BOOLEAN HasA = TRUE;
    BOOLEAN HasB = TRUE;
    INT A = 0;
    INT B = 0;

    if (BlockX > 0)
        A = Current.LumaCoeffs[BlockY * 4 + BlockX - 1];
    else if (Left != nullptr)
        A = Left->LumaCoeffs[BlockY * 4 + 3];
    else
        HasA = FALSE;

    if (BlockY > 0)
        B = Current.LumaCoeffs[(BlockY - 1) * 4 + BlockX];
    else if (Top != nullptr)
        B = Top->LumaCoeffs[12 + BlockX];
    else
        HasB = FALSE;

    return AvcCombineNc(HasA, A, HasB, B);
}

INT
AvcEncoder::ChromaNc(
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_ UINT Component,
    _In_ UINT BlockX,
    _In_ UINT BlockY,
    _In_ const AVC_MB_INFO& Current,
    _In_ UINT Slice) const
{
    const AVC_MB_INFO* Left = Neighbor((INT)MbX - 1, MbY, Slice);
    const AVC_MB_INFO* Top = Neighbor(MbX, (INT)MbY - 1, Slice);
    BOOLEAN HasA = TRUE;
    BOOLEAN HasB = TRUE;
    INT A = 0;
    INT B = 0;

    if (BlockX > 0)
        A = Current.ChromaCoeffs[Component][BlockY * 2];
    else if (Left != nullptr)
        A = Left->ChromaCoeffs[Component][BlockY * 2 + 1];
    else
        HasA = FALSE;

    if (BlockY > 0)
        B = Current.ChromaCoeffs[Component][BlockX];
    else if (Top != nullptr)
        B = Top->ChromaCoeffs[Component][2 + BlockX];
    else
        HasB = FALSE;

    return AvcCombineNc(HasA, A, HasB, B);
}

/* A neighbor partition as motion vector prediction (8.4.1.3.2) sees it */
struct AVC_MV_NEIGHBOR
{
    BOOLEAN IsAvailable;
    INT RefIdx;
    INT Mv[2];
};

static
AVC_MV_NEIGHBOR
AvcMvNeighbor(
    _In_opt_ const AVC_MB_INFO* Info,
    _In_ UINT List)
{
    AVC_MV_NEIGHBOR Result = { FALSE, -1, { 0, 0 } };

    if (Info == nullptr)
        return Result;

    Result.IsAvailable = TRUE;
    if (Info->IsIntra || Info->RefIdx[List] < 0)
        return Result;

    Result.RefIdx = Info->RefIdx[List];
    Result.Mv[0] = Info->Mv[List][0];
    Result.Mv[1] = Info->Mv[List][1];
    return Result;
}

static
INT
AvcMedian(
    _In_ INT A,
    _In_ INT B,
    _In_ INT C)
{
    INT Low = A < B ? A : B;
    INT High = A < B ? B : A;

    return C < Low ? Low : (C > High ? High : C);
}

VOID
AvcEncoder::PredictMv(
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_ UINT List,
    _In_ UINT Slice,
    _Out_writes_(2) INT* Mv) const
{
    AVC_MV_NEIGHBOR A = AvcMvNeighbor(Neighbor((INT)MbX - 1, MbY, Slice), List);
    AVC_MV_NEIGHBOR B = AvcMvNeighbor(Neighbor(MbX, (INT)MbY - 1, Slice), List);
    AVC_MV_NEIGHBOR C = AvcMvNeighbor(Neighbor(MbX + 1, (INT)MbY - 1, Slice), List);
    UINT Matches;

    if (!C.IsAvailable)
        C = AvcMvNeighbor(Neighbor((INT)MbX - 1, (INT)MbY - 1, Slice), List);

    if (!B.IsAvailable && !C.IsAvailable && A.IsAvailable)
    {
        B = A;
        C = A;
    }

    /* Every partition here refers to index 0 */
    Matches = (A.RefIdx == 0) + (B.RefIdx == 0) + (C.RefIdx == 0);
    if (Matches == 1)
    {
        const AVC_MV_NEIGHBOR& Only = (A.RefIdx == 0) ? A : ((B.RefIdx == 0) ? B : C);

        Mv[0] = Only.Mv[0];
        Mv[1] = Only.Mv[1];
        return;
    }

    Mv[0] = AvcMedian(A.Mv[0], B.Mv[0], C.Mv[0]);
    Mv[1] = AvcMedian(A.Mv[1], B.Mv[1], C.Mv[1]);
}

static
INT
AvcMinPositive(
    _In_ INT First,
    _In_ INT Second)
{
    if (First >= 0 && Second >= 0)
        return First < Second ? First : Second;
    return First > Second ? First : Second;
}

VOID
AvcEncoder::PredictDirect(
    _In_ const PICTURE_CONTEXT& Picture,
    _In_ UINT MbX,
    _In_ UINT MbY,
    _Out_writes_(2) INT* RefIdx,
    _Out_writes_(2) INT (*Mv)[2]) const
{
    const AVC_MB_INFO& Colocated = (*Picture.Colocated)[(SIZE_T)MbY * WidthInMbs + MbX];
    BOOLEAN IsColocatedStill;
    BOOLEAN IsZeroPrediction;
    UINT List;

    for (List = 0; List < 2; List++)
    {
        AVC_MV_NEIGHBOR A = AvcMvNeighbor(Neighbor((INT)MbX - 1, MbY, Picture.Slice), List);
        AVC_MV_NEIGHBOR B = AvcMvNeighbor(Neighbor(MbX, (INT)MbY - 1, Picture.Slice), List);
        AVC_MV_NEIGHBOR C = AvcMvNeighbor(Neighbor(MbX + 1, (INT)MbY - 1, Picture.Slice), List);

        if (!C.IsAvailable)
            C = AvcMvNeighbor(Neighbor((INT)MbX - 1, (INT)MbY - 1, Picture.Slice), List);
        RefIdx[List] = AvcMinPositive(A.RefIdx, AvcMinPositive(B.RefIdx, C.RefIdx));
    }

    IsZeroPrediction = (RefIdx[0] < 0 && RefIdx[1] < 0);
    if (IsZeroPrediction)
    {
        RefIdx[0] = 0;
        RefIdx[1] = 0;
    }

    /* colZeroFlag: the co-located block barely moves against its own first reference */
    IsColocatedStill = !Colocated.IsIntra && Colocated.RefIdx[0] == 0 && Colocated.Mv[0][0] >= -1 &&
                       Colocated.Mv[0][0] <= 1 && Colocated.Mv[0][1] >= -1 && Colocated.Mv[0][1] <= 1;

    for (List = 0; List < 2; List++)
    {
        if (IsZeroPrediction || RefIdx[List] < 0 || (RefIdx[List] == 0 && IsColocatedStill))
        {
            Mv[List][0] = 0;
            Mv[List][1] = 0;
        }
        else
        {
            PredictMv(MbX, MbY, List, Picture.Slice, Mv[List]);
        }
    }
}

VOID
AvcEncoder::PredictSkipMv(
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_ UINT Slice,
    _Out_writes_(2) INT* Mv) const
{
    const AVC_MB_INFO* LeftInfo = Neighbor((INT)MbX - 1, MbY, Slice);
    const AVC_MB_INFO* TopInfo = Neighbor(MbX, (INT)MbY - 1, Slice);
    AVC_MV_NEIGHBOR A = AvcMvNeighbor(LeftInfo, 0);
    AVC_MV_NEIGHBOR B = AvcMvNeighbor(TopInfo, 0);

    Mv[0] = 0;
    Mv[1] = 0;
    if (LeftInfo == nullptr || TopInfo == nullptr)
        return;
    if ((A.RefIdx == 0 && A.Mv[0] == 0 && A.Mv[1] == 0) || (B.RefIdx == 0 && B.Mv[0] == 0 && B.Mv[1] == 0))
        return;

    PredictMv(MbX, MbY, 0, Slice, Mv);
}

UINT
AvcEncoder::SearchMotion(
    _In_ const PICTURE_CONTEXT& Picture,
    _In_ AvcPicture* Reference,
    _In_ UINT MbX,
    _In_ UINT MbY,
    _In_reads_(2) const INT* Predicted,
    _In_reads_(2) const INT* Extra,
    _Out_writes_(2) INT* Best)
{
    static const INT Diamond[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    static const INT Square[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
    INT Stride = Reference->Stride(0);
    INT SourceStride = Picture.Source->Stride(0);
    INT BaseX = (INT)MbX * 16;
    INT BaseY = (INT)MbY * 16;
    const UINT8* Source = Picture.Source->Plane(0) + (SSIZE_T)BaseY * SourceStride + BaseX;
    INT MinX = -AvcLumaPad + 8 - BaseX;
    INT MaxX = (INT)Reference->Width - 16 + AvcLumaPad - 8 - BaseX;
    INT MinY = -AvcLumaPad + 8 - BaseY;
    INT MaxY = (INT)Reference->Height - 16 + AvcLumaPad - 8 - BaseY;
    INT Candidates[4][2];
    UINT BestCost = MAXUINT;
    INT BestX = 0;
    INT BestY = 0;
    UINT Index;
    UINT Step;
    BOOLEAN Moved;

    /* Vertical vectors stay well inside the limits of every level */
    if (MinY < -96)
        MinY = -96;
    if (MaxY > 96)
        MaxY = 96;
    if (MinX < -480)
        MinX = -480;
    if (MaxX > 480)
        MaxX = 480;

    auto Cost = [&](INT X, INT Y) -> UINT
    {
        const UINT8* Candidate = Reference->Plane(0) + (SSIZE_T)(BaseY + Y) * Stride + BaseX + X;

        return AvcSad16x16(Source, SourceStride, Candidate, Stride) +
               (UINT)Picture.Lambda * (AvcSeBits(X * 4 - Predicted[0]) + AvcSeBits(Y * 4 - Predicted[1]));
    };

    auto Try = [&](INT X, INT Y) -> BOOLEAN
    {
        UINT Value;

        if (X < MinX || X > MaxX || Y < MinY || Y > MaxY)
            return FALSE;

        Value = Cost(X, Y);
        if (Value >= BestCost)
            return FALSE;

        BestCost = Value;
        BestX = X;
        BestY = Y;
        return TRUE;
    };

    Candidates[0][0] = (Predicted[0] + 2) >> 2;
    Candidates[0][1] = (Predicted[1] + 2) >> 2;
    Candidates[1][0] = 0;
    Candidates[1][1] = 0;
    Candidates[2][0] = (Extra[0] + 2) >> 2;
    Candidates[2][1] = (Extra[1] + 2) >> 2;
    Candidates[3][0] = Candidates[0][0] * 2 - Candidates[2][0];
    Candidates[3][1] = Candidates[0][1] * 2 - Candidates[2][1];
    for (Index = 0; Index < 4; Index++)
        Try(Candidates[Index][0], Candidates[Index][1]);

    for (Step = 0; Step < 64; Step++)
    {
        INT CenterX = BestX;
        INT CenterY = BestY;

        Moved = FALSE;
        for (Index = 0; Index < 4; Index++)
            Moved |= Try(CenterX + Diamond[Index][0], CenterY + Diamond[Index][1]);
        if (!Moved)
            break;
    }

    {
        INT CenterX = BestX;
        INT CenterY = BestY;

        for (Index = 0; Index < 8; Index++)
            Try(CenterX + Square[Index][0], CenterY + Square[Index][1]);
    }

    /* Half, then quarter sample refinement around the best whole sample vector */
    {
        alignas(16) UINT8 Candidate[256];
        INT BestMv[2] = { BestX * 4, BestY * 4 };
        INT Distance;

        for (Distance = 2; Distance >= 1; Distance--)
        {
            INT CenterMv[2] = { BestMv[0], BestMv[1] };

            for (Index = 0; Index < 8; Index++)
            {
                INT TryMv[2] = { CenterMv[0] + Square[Index][0] * Distance, CenterMv[1] + Square[Index][1] * Distance };
                UINT Value;

                if (TryMv[0] < MinX * 4 || TryMv[0] > MaxX * 4 || TryMv[1] < MinY * 4 || TryMv[1] > MaxY * 4)
                    continue;

                AvcCompensateLuma(Reference, BaseX, BaseY, TryMv, Candidate);
                Value = AvcSad16x16(Source, SourceStride, Candidate, 16) +
                        (UINT)Picture.Lambda * (AvcSeBits(TryMv[0] - Predicted[0]) + AvcSeBits(TryMv[1] - Predicted[1]));
                if (Value < BestCost)
                {
                    BestCost = Value;
                    BestMv[0] = TryMv[0];
                    BestMv[1] = TryMv[1];
                }
            }
        }

        Best[0] = BestMv[0];
        Best[1] = BestMv[1];
    }

    return BestCost;
}

/* Quantized residual of one macroblock, ready to code and reconstruct */
struct AVC_RESIDUAL
{
    INT16 LumaDc[16];
    INT16 Luma[16][16];
    INT16 ChromaDc[2][4];
    INT16 ChromaAc[2][4][16];
    UINT LumaCbp;
    UINT ChromaCbp;
    BOOLEAN HasLumaAc;
};

/* Transforms and quantizes the chroma residual of both components */
static
VOID
AvcCodeChromaResidual(
    _In_reads_(2) UINT8* const* Source,
    _In_reads_(2) const INT* SourceStride,
    _In_reads_(128) const UINT8* Pred,
    _In_ UINT Qp,
    _In_ BOOLEAN IsIntra,
    _Inout_ AVC_RESIDUAL& Residual)
{
    UINT Shift = 15 + Qp / 6;
    INT Rounding = IsIntra ? (1 << Shift) / 3 : (1 << Shift) / 6;
    BOOLEAN HasDc = FALSE;
    BOOLEAN HasAc = FALSE;
    UINT Component;

    for (Component = 0; Component < 2; Component++)
    {
        INT Dc[4];
        UINT Block;

        for (Block = 0; Block < 4; Block++)
        {
            UINT OffsetX = (Block & 1) * 4;
            UINT OffsetY = (Block >> 1) * 4;
            INT Difference[16];
            INT Coefficients[16];
            UINT Index;

            for (Index = 0; Index < 16; Index++)
            {
                UINT X = OffsetX + Index % 4;
                UINT Y = OffsetY + Index / 4;

                Difference[Index] = (INT)Source[Component][(SIZE_T)Y * SourceStride[Component] + X] -
                                    (INT)Pred[Component * 64 + Y * 8 + X];
            }

            AvcForward4x4(Difference, Coefficients);
            Dc[Block] = Coefficients[0];
            if (AvcQuantizeBlock(Coefficients, Qp, IsIntra, 1, Residual.ChromaAc[Component][Block]) != 0)
                HasAc = TRUE;
        }

        /* 2x2 Hadamard of the four DC terms */
        {
            INT Transformed[4];
            UINT Index;

            Transformed[0] = Dc[0] + Dc[1] + Dc[2] + Dc[3];
            Transformed[1] = Dc[0] - Dc[1] + Dc[2] - Dc[3];
            Transformed[2] = Dc[0] + Dc[1] - Dc[2] - Dc[3];
            Transformed[3] = Dc[0] - Dc[1] - Dc[2] + Dc[3];
            for (Index = 0; Index < 4; Index++)
            {
                Residual.ChromaDc[Component][Index] =
                    (INT16)AvcQuantize(Transformed[Index], AvcQuantScale[Qp % 6][0], 2 * Rounding, Shift + 1);
                if (Residual.ChromaDc[Component][Index] != 0)
                    HasDc = TRUE;
            }
        }
    }

    /* A lone small AC level is not worth its bits in an inter macroblock */
    if (HasAc && !IsIntra)
    {
        UINT Ones = 0;
        BOOLEAN IsLarge = FALSE;

        for (Component = 0; Component < 2; Component++)
        {
            for (UINT Block = 0; Block < 4; Block++)
            {
                for (UINT Index = 1; Index < 16; Index++)
                {
                    INT Level = Residual.ChromaAc[Component][Block][Index];

                    if (Level > 1 || Level < -1)
                        IsLarge = TRUE;
                    else if (Level != 0)
                        Ones++;
                }
            }
        }

        if (!IsLarge && Ones <= 2)
        {
            memset(Residual.ChromaAc, 0, sizeof(Residual.ChromaAc));
            HasAc = FALSE;
        }
    }

    Residual.ChromaCbp = HasAc ? 2 : (HasDc ? 1 : 0);
}

/* Rebuilds both chroma components exactly as a decoder does */
static
VOID
AvcReconstructChroma(
    _In_ const AVC_RESIDUAL& Residual,
    _In_reads_(128) const UINT8* Pred,
    _In_ UINT Qp,
    _In_reads_(2) UINT8* const* Recon,
    _In_reads_(2) const INT* ReconStride)
{
    UINT Component;

    for (Component = 0; Component < 2; Component++)
    {
        const INT16* Levels = Residual.ChromaDc[Component];
        INT Dc[4];
        INT Scale = 16 * AvcDequantScale[Qp % 6][0];
        UINT Block;

        Dc[0] = Levels[0] + Levels[1] + Levels[2] + Levels[3];
        Dc[1] = Levels[0] - Levels[1] + Levels[2] - Levels[3];
        Dc[2] = Levels[0] + Levels[1] - Levels[2] - Levels[3];
        Dc[3] = Levels[0] - Levels[1] - Levels[2] + Levels[3];

        for (Block = 0; Block < 4; Block++)
        {
            UINT OffsetX = (Block & 1) * 4;
            UINT OffsetY = (Block >> 1) * 4;
            INT Scaled[16];
            INT Difference[16];
            UINT Index;

            AvcDequantizeBlock(Residual.ChromaAc[Component][Block], Qp, Scaled);
            Scaled[0] = ((Dc[Block] * Scale) << (Qp / 6)) >> 5;
            AvcInverse4x4(Scaled, Difference);

            for (Index = 0; Index < 16; Index++)
            {
                UINT X = OffsetX + Index % 4;
                UINT Y = OffsetY + Index / 4;

                Recon[Component][(SIZE_T)Y * ReconStride[Component] + X] =
                    AvcClip(Pred[Component * 64 + Y * 8 + X] + Difference[Index]);
            }
        }
    }
}

/* Table 8-15 for QPc above 29 */
static const UINT8 AvcChromaQpTable[22] = { 29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39 };

UINT
AvcChromaQp(
    _In_ UINT Qp)
{
    return Qp < 30 ? Qp : AvcChromaQpTable[Qp - 30];
}

VOID
AvcEncoder::CodeMacroblock(
    _Inout_ AvcBitWriter& Bits,
    _In_ const PICTURE_CONTEXT& Picture,
    _In_ UINT MbX,
    _In_ UINT MbY,
    _Inout_ UINT* SkipRun)
{
    AVC_MB_INFO& Info = MbInfo[(SIZE_T)MbY * WidthInMbs + MbX];
    const AVC_MB_INFO* Left = Neighbor((INT)MbX - 1, MbY, Picture.Slice);
    const AVC_MB_INFO* Top = Neighbor(MbX, (INT)MbY - 1, Picture.Slice);
    const AVC_MB_INFO* TopLeft = Neighbor((INT)MbX - 1, (INT)MbY - 1, Picture.Slice);
    BOOLEAN HasLeft = (Left != nullptr);
    BOOLEAN HasTop = (Top != nullptr);
    BOOLEAN HasPlane = HasLeft && HasTop && TopLeft != nullptr;
    INT LumaStride = Picture.Source->Stride(0);
    INT ChromaStride = Picture.Source->Stride(1);
    INT ReconLumaStride = Picture.Recon->Stride(0);
    INT ReconChromaStride = Picture.Recon->Stride(1);
    UINT8* SourceLuma = Picture.Source->Plane(0) + (SIZE_T)MbY * 16 * LumaStride + MbX * 16;
    UINT8* SourceChroma[2];
    UINT8* ReconLuma = Picture.Recon->Plane(0) + (SIZE_T)MbY * 16 * ReconLumaStride + MbX * 16;
    UINT8* ReconChroma[2];
    INT SourceChromaStride[2] = { ChromaStride, ChromaStride };
    INT ReconChromaStrides[2] = { ReconChromaStride, ReconChromaStride };
    alignas(16) UINT8 LumaPred[256];
    alignas(16) UINT8 IntraPred[256];
    alignas(16) UINT8 ChromaPred[128];
    alignas(16) UINT8 OtherPred[256];
    alignas(16) UINT8 OtherChroma[128];
    AVC_RESIDUAL Residual;
    UINT IntraMode = AvcIntraDc;
    UINT ChromaMode = AvcChromaDc;
    UINT IntraCost = MAXUINT;
    UINT InterCost = MAXUINT;
    UINT Mode;
    UINT Component;
    UINT Block;
    INT Mv[2][2] = {};
    INT Mvp[2][2] = {};
    INT SkipMv[2] = {};
    UINT InterList = 0;
    BOOLEAN IsIntra;
    BOOLEAN UsesList[2] = { FALSE, FALSE };
    UINT MbType;
    UINT Qp = Picture.Qp;
    UINT ChromaQp = Picture.ChromaQp;

    SourceChroma[0] = Picture.Source->Plane(1) + (SIZE_T)MbY * 8 * ChromaStride + MbX * 8;
    SourceChroma[1] = Picture.Source->Plane(2) + (SIZE_T)MbY * 8 * ChromaStride + MbX * 8;
    ReconChroma[0] = Picture.Recon->Plane(1) + (SIZE_T)MbY * 8 * ReconChromaStride + MbX * 8;
    ReconChroma[1] = Picture.Recon->Plane(2) + (SIZE_T)MbY * 8 * ReconChromaStride + MbX * 8;
    memset(&Residual, 0, sizeof(Residual));

    /* Best intra 16x16 mode by SAD */
    for (Mode = 0; Mode < 4; Mode++)
    {
        UINT Cost;

        if ((Mode == AvcIntraVertical && !HasTop) || (Mode == AvcIntraHorizontal && !HasLeft) ||
            (Mode == AvcIntraPlane && !HasPlane))
        {
            continue;
        }

        AvcPredictLuma16x16(Mode, ReconLuma, ReconLumaStride, HasLeft, HasTop, OtherPred);
        Cost = AvcSad16x16(SourceLuma, LumaStride, OtherPred, 16);
        if (Cost < IntraCost)
        {
            IntraCost = Cost;
            IntraMode = Mode;
            memcpy(IntraPred, OtherPred, sizeof(IntraPred));
        }
    }

    if (Picture.Type != AvcPictureIdr)
    {
        /* Intra macroblocks cost more to signal than their SAD shows */
        IntraCost += (UINT)Picture.Lambda * 12;

        if (Picture.Type == AvcPictureP)
        {
            PredictSkipMv(MbX, MbY, Picture.Slice, SkipMv);
            PredictMv(MbX, MbY, 0, Picture.Slice, Mvp[0]);
            InterCost = SearchMotion(Picture, Picture.RefL0, MbX, MbY, Mvp[0], SkipMv, Mv[0]);
            UsesList[0] = TRUE;
        }
        else
        {
            UINT Costs[4];
            INT Zero[2] = { 0, 0 };
            INT DirectRef[2];
            INT DirectMv[2][2];

            PredictMv(MbX, MbY, 0, Picture.Slice, Mvp[0]);
            PredictMv(MbX, MbY, 1, Picture.Slice, Mvp[1]);
            Costs[0] = SearchMotion(Picture, Picture.RefL0, MbX, MbY, Mvp[0], Zero, Mv[0]);
            Costs[1] = SearchMotion(Picture, Picture.RefL1, MbX, MbY, Mvp[1], Zero, Mv[1]);

            AvcCompensateLuma(Picture.RefL0, MbX * 16, MbY * 16, Mv[0], LumaPred);
            AvcCompensateLuma(Picture.RefL1, MbX * 16, MbY * 16, Mv[1], OtherPred);
            for (UINT Index = 0; Index < 256; Index++)
                OtherPred[Index] = (UINT8)((LumaPred[Index] + OtherPred[Index] + 1) >> 1);
            Costs[2] = AvcSad16x16(SourceLuma, LumaStride, OtherPred, 16) +
                       (UINT)Picture.Lambda * (AvcSeBits(Mv[0][0] - Mvp[0][0]) + AvcSeBits(Mv[0][1] - Mvp[0][1]) +
                                               AvcSeBits(Mv[1][0] - Mvp[1][0]) + AvcSeBits(Mv[1][1] - Mvp[1][1]));

            /* Direct prediction needs no motion vectors, and becomes B_Skip without residual */
            PredictDirect(Picture, MbX, MbY, DirectRef, DirectMv);
            if (DirectRef[0] >= 0)
                AvcCompensateLuma(Picture.RefL0, MbX * 16, MbY * 16, DirectMv[0], LumaPred);
            if (DirectRef[1] >= 0)
                AvcCompensateLuma(Picture.RefL1, MbX * 16, MbY * 16, DirectMv[1], DirectRef[0] >= 0 ? OtherPred : LumaPred);
            if (DirectRef[0] >= 0 && DirectRef[1] >= 0)
            {
                for (UINT Index = 0; Index < 256; Index++)
                    LumaPred[Index] = (UINT8)((LumaPred[Index] + OtherPred[Index] + 1) >> 1);
            }
            Costs[3] = AvcSad16x16(SourceLuma, LumaStride, LumaPred, 16);

            InterList = 0;
            for (UINT Index = 1; Index < 4; Index++)
            {
                if (Costs[Index] < Costs[InterList])
                    InterList = Index;
            }
            InterCost = Costs[InterList];

            if (InterList == 3)
            {
                for (UINT List = 0; List < 2; List++)
                {
                    UsesList[List] = (DirectRef[List] >= 0);
                    Mv[List][0] = DirectMv[List][0];
                    Mv[List][1] = DirectMv[List][1];
                }
            }
            else
            {
                UsesList[0] = (InterList != 1);
                UsesList[1] = (InterList != 0);
            }
        }
    }

    IsIntra = (IntraCost <= InterCost);

    if (IsIntra)
    {
        memcpy(LumaPred, IntraPred, sizeof(LumaPred));

        /* Chroma mode by the combined SAD of both components */
        {
            UINT BestChroma = MAXUINT;

            for (Mode = 0; Mode < 4; Mode++)
            {
                UINT Cost = 0;

                if ((Mode == AvcChromaHorizontal && !HasLeft) || (Mode == AvcChromaVertical && !HasTop) ||
                    (Mode == AvcChromaPlane && !HasPlane))
                {
                    continue;
                }

                for (Component = 0; Component < 2; Component++)
                {
                    AvcPredictChroma8x8(Mode, ReconChroma[Component], ReconChromaStride, HasLeft, HasTop,
                                        OtherChroma + Component * 64);
                    Cost += AvcSadBlock(SourceChroma[Component], ChromaStride, OtherChroma + Component * 64, 8, 8);
                }

                if (Cost < BestChroma)
                {
                    BestChroma = Cost;
                    ChromaMode = Mode;
                    memcpy(ChromaPred, OtherChroma, sizeof(ChromaPred));
                }
            }
        }

        /* Luma: AC per block, then the Hadamard transformed DC terms */
        {
            UINT Shift = 15 + Qp / 6;
            INT Rounding = (1 << Shift) / 3;
            INT Dc[16];
            INT Transformed[16];
            INT Temp[16];
            UINT Index;

            for (Block = 0; Block < 16; Block++)
            {
                UINT OffsetX = AvcBlockX[Block] * 4;
                UINT OffsetY = AvcBlockY[Block] * 4;
                INT Difference[16];
                INT Coefficients[16];

                for (Index = 0; Index < 16; Index++)
                {
                    UINT X = OffsetX + Index % 4;
                    UINT Y = OffsetY + Index / 4;

                    Difference[Index] = (INT)SourceLuma[(SIZE_T)Y * LumaStride + X] - (INT)LumaPred[Y * 16 + X];
                }

                AvcForward4x4(Difference, Coefficients);
                Dc[AvcBlockY[Block] * 4 + AvcBlockX[Block]] = Coefficients[0];
                if (AvcQuantizeBlock(Coefficients, Qp, TRUE, 1, Residual.Luma[Block]) != 0)
                    Residual.HasLumaAc = TRUE;
            }

            for (Index = 0; Index < 4; Index++)
            {
                INT* Row = Dc + Index * 4;

                Temp[Index * 4 + 0] = Row[0] + Row[1] + Row[2] + Row[3];
                Temp[Index * 4 + 1] = Row[0] + Row[1] - Row[2] - Row[3];
                Temp[Index * 4 + 2] = Row[0] - Row[1] - Row[2] + Row[3];
                Temp[Index * 4 + 3] = Row[0] - Row[1] + Row[2] - Row[3];
            }
            for (Index = 0; Index < 4; Index++)
            {
                Transformed[Index] = (Temp[Index] + Temp[4 + Index] + Temp[8 + Index] + Temp[12 + Index]) >> 1;
                Transformed[4 + Index] = (Temp[Index] + Temp[4 + Index] - Temp[8 + Index] - Temp[12 + Index]) >> 1;
                Transformed[8 + Index] = (Temp[Index] - Temp[4 + Index] - Temp[8 + Index] + Temp[12 + Index]) >> 1;
                Transformed[12 + Index] = (Temp[Index] - Temp[4 + Index] + Temp[8 + Index] - Temp[12 + Index]) >> 1;
            }
            for (Index = 0; Index < 16; Index++)
            {
                Residual.LumaDc[Index] = (INT16)AvcQuantize(Transformed[AvcZigzag[Index]], AvcQuantScale[Qp % 6][0],
                                                            2 * Rounding, Shift + 1);
            }
        }

        AvcCodeChromaResidual(SourceChroma, SourceChromaStride, ChromaPred, ChromaQp, TRUE, Residual);
        Residual.LumaCbp = Residual.HasLumaAc ? 15 : 0;
    }
    else
    {
        if (UsesList[0])
            AvcCompensateLuma(Picture.RefL0, MbX * 16, MbY * 16, Mv[0], LumaPred);
        if (UsesList[1])
            AvcCompensateLuma(Picture.RefL1, MbX * 16, MbY * 16, Mv[1], UsesList[0] ? OtherPred : LumaPred);
        if (UsesList[0] && UsesList[1])
        {
            for (UINT Index = 0; Index < 256; Index++)
                LumaPred[Index] = (UINT8)((LumaPred[Index] + OtherPred[Index] + 1) >> 1);
        }

        for (Component = 0; Component < 2; Component++)
        {
            if (UsesList[0])
                AvcCompensateChroma(Picture.RefL0, Component + 1, MbX * 8, MbY * 8, Mv[0], ChromaPred + Component * 64);
            if (UsesList[1])
            {
                AvcCompensateChroma(Picture.RefL1, Component + 1, MbX * 8, MbY * 8, Mv[1],
                                    UsesList[0] ? OtherChroma + Component * 64 : ChromaPred + Component * 64);
            }
        }
        if (UsesList[0] && UsesList[1])
        {
            for (UINT Index = 0; Index < 128; Index++)
                ChromaPred[Index] = (UINT8)((ChromaPred[Index] + OtherChroma[Index] + 1) >> 1);
        }

        for (Block = 0; Block < 16; Block++)
        {
            UINT OffsetX = AvcBlockX[Block] * 4;
            UINT OffsetY = AvcBlockY[Block] * 4;
            INT Difference[16];
            INT Coefficients[16];
            UINT Index;

            for (Index = 0; Index < 16; Index++)
            {
                UINT X = OffsetX + Index % 4;
                UINT Y = OffsetY + Index / 4;

                Difference[Index] = (INT)SourceLuma[(SIZE_T)Y * LumaStride + X] - (INT)LumaPred[Y * 16 + X];
            }

            AvcForward4x4(Difference, Coefficients);
            AvcQuantizeBlock(Coefficients, Qp, FALSE, 0, Residual.Luma[Block]);
        }

        /* An 8x8 holding only a couple of ones is cheaper left out */
        for (Block = 0; Block < 4; Block++)
        {
            UINT Ones = 0;
            BOOLEAN IsLarge = FALSE;
            UINT Sub;

            for (Sub = 0; Sub < 4; Sub++)
            {
                for (UINT Index = 0; Index < 16; Index++)
                {
                    INT Level = Residual.Luma[Block * 4 + Sub][Index];

                    if (Level > 1 || Level < -1)
                        IsLarge = TRUE;
                    else if (Level != 0)
                        Ones++;
                }
            }

            if (!IsLarge && Ones <= 2)
            {
                for (Sub = 0; Sub < 4; Sub++)
                    memset(Residual.Luma[Block * 4 + Sub], 0, sizeof(Residual.Luma[0]));
            }
            else if (Ones != 0 || IsLarge)
            {
                Residual.LumaCbp |= 1u << Block;
            }
        }

        AvcCodeChromaResidual(SourceChroma, SourceChromaStride, ChromaPred, ChromaQp, FALSE, Residual);
    }

    /* Coefficient counts first, since later blocks take their nC from earlier ones */
    memset(Info.LumaCoeffs, 0, sizeof(Info.LumaCoeffs));
    memset(Info.ChromaCoeffs, 0, sizeof(Info.ChromaCoeffs));
    for (Block = 0; Block < 16; Block++)
    {
        UINT Count = 0;

        if ((IsIntra && Residual.HasLumaAc) || (!IsIntra && (Residual.LumaCbp & (1u << (Block / 4))) != 0))
        {
            for (UINT Index = 0; Index < 16; Index++)
                Count += (Residual.Luma[Block][Index] != 0);
        }
        Info.LumaCoeffs[AvcBlockY[Block] * 4 + AvcBlockX[Block]] = (UINT8)Count;
    }
    if (Residual.ChromaCbp == 2)
    {
        for (Component = 0; Component < 2; Component++)
        {
            for (Block = 0; Block < 4; Block++)
            {
                UINT Count = 0;

                for (UINT Index = 1; Index < 16; Index++)
                    Count += (Residual.ChromaAc[Component][Block][Index] != 0);
                Info.ChromaCoeffs[Component][Block] = (UINT8)Count;
            }
        }
    }

    Info.Slice = (UINT16)Picture.Slice;
    Info.IsIntra = IsIntra;
    Info.IsSkip = FALSE;
    Info.Qp = (UINT8)Qp;
    Info.RefIdx[0] = (!IsIntra && UsesList[0]) ? 0 : -1;
    Info.RefIdx[1] = (!IsIntra && UsesList[1]) ? 0 : -1;
    for (UINT List = 0; List < 2; List++)
    {
        Info.Mv[List][0] = (INT16)(Info.RefIdx[List] == 0 ? Mv[List][0] : 0);
        Info.Mv[List][1] = (INT16)(Info.RefIdx[List] == 0 ? Mv[List][1] : 0);
    }

    if (!IsIntra && Residual.LumaCbp == 0 && Residual.ChromaCbp == 0 &&
        ((Picture.Type == AvcPictureP && Mv[0][0] == SkipMv[0] && Mv[0][1] == SkipMv[1]) ||
         (Picture.Type == AvcPictureB && InterList == 3)))
    {
        Info.IsSkip = TRUE;
        (*SkipRun)++;
    }
    else
    {
        if (Picture.Type != AvcPictureIdr)
        {
            Bits.WriteUe(*SkipRun);
            *SkipRun = 0;
        }

        if (IsIntra)
        {
            MbType = 1 + IntraMode + 4 * Residual.ChromaCbp + (Residual.HasLumaAc ? 12 : 0);
            if (Picture.Type == AvcPictureP)
                MbType += 5;
            else if (Picture.Type == AvcPictureB)
                MbType += 23;

            Bits.WriteUe(MbType);
            Bits.WriteUe(ChromaMode);
            Bits.WriteSe(0);
            AvcWriteResidual(Bits, Residual.LumaDc, 16, LumaNc(MbX, MbY, 0, 0, Info, Picture.Slice));
            if (Residual.HasLumaAc)
            {
                for (Block = 0; Block < 16; Block++)
                {
                    AvcWriteResidual(Bits, Residual.Luma[Block] + 1, 15,
                                     LumaNc(MbX, MbY, AvcBlockX[Block], AvcBlockY[Block], Info, Picture.Slice));
                }
            }
        }
        else
        {
            /* B_Direct_16x16 is mb_type 0 and carries no motion vector differences */
            if (Picture.Type == AvcPictureP)
                Bits.WriteUe(0);
            else
                Bits.WriteUe(InterList == 3 ? 0 : InterList + 1);

            for (UINT List = 0; List < 2 && InterList != 3; List++)
            {
                if (!UsesList[List])
                    continue;
                Bits.WriteSe(Mv[List][0] - Mvp[List][0]);
                Bits.WriteSe(Mv[List][1] - Mvp[List][1]);
            }

            Bits.WriteUe(AvcInterCbpCodes[Residual.LumaCbp | (Residual.ChromaCbp << 4)]);
            if (Residual.LumaCbp != 0 || Residual.ChromaCbp != 0)
            {
                Bits.WriteSe(0);
                for (Block = 0; Block < 16; Block++)
                {
                    if ((Residual.LumaCbp & (1u << (Block / 4))) == 0)
                        continue;
                    AvcWriteResidual(Bits, Residual.Luma[Block], 16,
                                     LumaNc(MbX, MbY, AvcBlockX[Block], AvcBlockY[Block], Info, Picture.Slice));
                }
            }
        }

        if (Residual.ChromaCbp != 0)
        {
            for (Component = 0; Component < 2; Component++)
                AvcWriteResidual(Bits, Residual.ChromaDc[Component], 4, -1);
        }
        if (Residual.ChromaCbp == 2)
        {
            for (Component = 0; Component < 2; Component++)
            {
                for (Block = 0; Block < 4; Block++)
                {
                    AvcWriteResidual(Bits, Residual.ChromaAc[Component][Block] + 1, 15,
                                     ChromaNc(MbX, MbY, Component, Block & 1, Block >> 1, Info, Picture.Slice));
                }
            }
        }
    }

    /* Reconstruction, the way the decoder sees this macroblock */
    {
        INT DcScaled[16] = {};
        UINT Index;

        if (IsIntra)
        {
            INT Levels[16];
            INT Temp[16];
            INT Combined[16];
            INT Scale = 16 * AvcDequantScale[Qp % 6][0];

            for (Index = 0; Index < 16; Index++)
                Levels[AvcZigzag[Index]] = Residual.LumaDc[Index];

            for (Index = 0; Index < 4; Index++)
            {
                INT* Row = Levels + Index * 4;

                Temp[Index * 4 + 0] = Row[0] + Row[1] + Row[2] + Row[3];
                Temp[Index * 4 + 1] = Row[0] + Row[1] - Row[2] - Row[3];
                Temp[Index * 4 + 2] = Row[0] - Row[1] - Row[2] + Row[3];
                Temp[Index * 4 + 3] = Row[0] - Row[1] + Row[2] - Row[3];
            }
            for (Index = 0; Index < 4; Index++)
            {
                Combined[Index] = Temp[Index] + Temp[4 + Index] + Temp[8 + Index] + Temp[12 + Index];
                Combined[4 + Index] = Temp[Index] + Temp[4 + Index] - Temp[8 + Index] - Temp[12 + Index];
                Combined[8 + Index] = Temp[Index] - Temp[4 + Index] - Temp[8 + Index] + Temp[12 + Index];
                Combined[12 + Index] = Temp[Index] - Temp[4 + Index] + Temp[8 + Index] - Temp[12 + Index];
            }
            for (Index = 0; Index < 16; Index++)
            {
                if (Qp >= 36)
                    DcScaled[Index] = (Combined[Index] * Scale) << (Qp / 6 - 6);
                else
                    DcScaled[Index] = (Combined[Index] * Scale + (1 << (5 - Qp / 6))) >> (6 - Qp / 6);
            }
        }

        for (Block = 0; Block < 16; Block++)
        {
            UINT OffsetX = AvcBlockX[Block] * 4;
            UINT OffsetY = AvcBlockY[Block] * 4;
            BOOLEAN IsCoded = IsIntra ? TRUE : ((Residual.LumaCbp & (1u << (Block / 4))) != 0);
            INT Scaled[16];
            INT Difference[16];

            if (!IsCoded)
            {
                for (Index = 0; Index < 4; Index++)
                    memcpy(ReconLuma + (SIZE_T)(OffsetY + Index) * ReconLumaStride + OffsetX, LumaPred + (OffsetY + Index) * 16 + OffsetX, 4);
                continue;
            }

            if (IsIntra && !Residual.HasLumaAc)
                memset(Residual.Luma[Block], 0, sizeof(Residual.Luma[Block]));
            AvcDequantizeBlock(Residual.Luma[Block], Qp, Scaled);
            if (IsIntra)
                Scaled[0] = DcScaled[AvcBlockY[Block] * 4 + AvcBlockX[Block]];
            AvcInverse4x4(Scaled, Difference);

            for (Index = 0; Index < 16; Index++)
            {
                UINT X = OffsetX + Index % 4;
                UINT Y = OffsetY + Index / 4;

                ReconLuma[(SIZE_T)Y * ReconLumaStride + X] = AvcClip(LumaPred[Y * 16 + X] + Difference[Index]);
            }
        }

        if (Residual.ChromaCbp == 0)
        {
            for (Component = 0; Component < 2; Component++)
            {
                for (Index = 0; Index < 8; Index++)
                    memcpy(ReconChroma[Component] + (SIZE_T)Index * ReconChromaStride, ChromaPred + Component * 64 + Index * 8, 8);
            }
        }
        else
        {
            if (Residual.ChromaCbp == 1)
                memset(Residual.ChromaAc, 0, sizeof(Residual.ChromaAc));
            AvcReconstructChroma(Residual, ChromaPred, ChromaQp, ReconChroma, ReconChromaStrides);
        }
    }
}
