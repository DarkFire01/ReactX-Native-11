/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Macroblock layer syntax of the software H.264 decoder (7.3.5)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"

/* Prediction lists of a partition: bit 0 for list 0, bit 1 for list 1 */
struct SW_PARTITION_SHAPE
{
    UINT8 Count;
    UINT8 Width4;
    UINT8 Height4;
};

static const SW_PARTITION_SHAPE SwShape16x16 = { 1, 4, 4 };
static const SW_PARTITION_SHAPE SwShape16x8 = { 2, 4, 2 };
static const SW_PARTITION_SHAPE SwShape8x16 = { 2, 2, 4 };

/* B_L0_L0_16x8 to B_Bi_Bi_8x16, the lists of both partitions */
static const UINT8 SwBPartitionLists[18][2] =
{
    { 1, 1 }, { 1, 1 }, { 2, 2 }, { 2, 2 }, { 1, 2 }, { 1, 2 }, { 2, 1 }, { 2, 1 }, { 1, 3 },
    { 1, 3 }, { 2, 3 }, { 2, 3 }, { 3, 1 }, { 3, 1 }, { 3, 2 }, { 3, 2 }, { 3, 3 }, { 3, 3 },
};

/* Sub-macroblock types: lists, part count, part width and height in 4x4 units */
struct SW_SUB_SHAPE
{
    UINT8 Lists;
    UINT8 Count;
    UINT8 Width4;
    UINT8 Height4;
};

static const SW_SUB_SHAPE SwPSubShapes[4] =
{
    { 1, 1, 2, 2 }, { 1, 2, 2, 1 }, { 1, 2, 1, 2 }, { 1, 4, 1, 1 },
};

static const SW_SUB_SHAPE SwBSubShapes[13] =
{
    { 0, 4, 1, 1 }, { 1, 1, 2, 2 }, { 2, 1, 2, 2 }, { 3, 1, 2, 2 }, { 1, 2, 2, 1 }, { 1, 2, 1, 2 }, { 2, 2, 2, 1 },
    { 2, 2, 1, 2 }, { 3, 2, 2, 1 }, { 3, 2, 1, 2 }, { 1, 4, 1, 1 }, { 2, 4, 1, 1 }, { 3, 4, 1, 1 },
};

INT
SwH264Decoder::NeighborMb(
    _In_ INT X4,
    _In_ INT Y4,
    _Out_ UINT* BlkIdx) const
{
    INT Addr;
    INT Mx = (INT)MbX;
    INT My = (INT)MbY;

    /* Inside the current macroblock the caller decides about decoding order */
    if (X4 >= 0 && X4 < 4 && Y4 >= 0 && Y4 < 4)
    {
        *BlkIdx = SwBlockIndex[Y4][X4];
        return (INT)MbAddr;
    }

    if (X4 < 0)
        Mx--;
    else if (X4 > 3)
        Mx++;
    if (Y4 < 0)
        My--;
    else if (Y4 > 3)
        return -1;

    if (Mx < 0 || Mx >= (INT)WidthInMbs || My < 0)
        return -1;

    Addr = My * (INT)WidthInMbs + Mx;
    if (!IsMbAvailable(Addr))
        return -1;

    *BlkIdx = SwBlockIndex[(Y4 + 4) & 3][(X4 + 4) & 3];
    return Addr;
}

/* CABAC context increment from the left and the top macroblocks: A + Weight * B */
static
UINT
SwContextFromNeighbors(
    _In_ BOOLEAN ConditionA,
    _In_ BOOLEAN ConditionB,
    _In_ UINT WeightB)
{
    return (ConditionA ? 1 : 0) + (ConditionB ? WeightB : 0);
}

/* The bins after the I_NxN one: I_PCM, then the I_16x16 prediction mode and coded block pattern */
static
UINT
SwReadIntra16x16Type(
    _Inout_ SwCabac& Cabac,
    _In_ UINT Base,
    _In_ BOOLEAN IsIntraSlice)
{
    UINT Type;

    if (Cabac.Terminate())
        return 25;

    /* I slices give the chroma and mode bins contexts of their own; P and B slices share them */
    Type = 1 + 12 * Cabac.Decision(Base + 1);
    if (Cabac.Decision(Base + 2))
        Type += 4 + 4 * Cabac.Decision(Base + (IsIntraSlice ? 3 : 2));
    Type += 2 * Cabac.Decision(Base + (IsIntraSlice ? 4 : 3));
    Type += Cabac.Decision(Base + (IsIntraSlice ? 5 : 3));
    return Type;
}

UINT
SwH264Decoder::ReadMbType(VOID)
{
    UINT Blk;
    INT Left = NeighborMb(-1, 0, &Blk);
    INT Top = NeighborMb(0, -1, &Blk);
    UINT Increment;
    UINT Bits;

    if (!IsCabac)
        return Reader.ReadUe();

    if (SliceType == H264SliceI)
    {
        Increment = SwContextFromNeighbors(Left >= 0 && Mbs[Left].Kind != SwMbIntra4x4 && Mbs[Left].Kind != SwMbIntra8x8,
                                           Top >= 0 && Mbs[Top].Kind != SwMbIntra4x4 && Mbs[Top].Kind != SwMbIntra8x8, 1);
        if (!Cabac.Decision(3 + Increment))
            return 0;
        return SwReadIntra16x16Type(Cabac, 3 + 2, TRUE);
    }

    if (SliceType == H264SliceP)
    {
        if (!Cabac.Decision(14))
        {
            if (!Cabac.Decision(15))
                return 3 * Cabac.Decision(16);
            return 2 - Cabac.Decision(17);
        }

        /* Intra types in P slices follow the five P types */
        if (!Cabac.Decision(17))
            return 5;
        return 5 + SwReadIntra16x16Type(Cabac, 17, FALSE);
    }

    Increment = SwContextFromNeighbors(Left >= 0 && Mbs[Left].Kind != SwMbBSkip && Mbs[Left].Kind != SwMbBDirect16x16,
                                       Top >= 0 && Mbs[Top].Kind != SwMbBSkip && Mbs[Top].Kind != SwMbBDirect16x16, 1);
    if (!Cabac.Decision(27 + Increment))
        return 0;
    if (!Cabac.Decision(27 + 3))
        return 1 + Cabac.Decision(27 + 5);

    Bits = Cabac.Decision(27 + 4) << 3;
    Bits |= Cabac.Decision(27 + 5) << 2;
    Bits |= Cabac.Decision(27 + 5) << 1;
    Bits |= Cabac.Decision(27 + 5);
    if (Bits < 8)
        return Bits + 3;
    if (Bits == 14)
        return 11;
    if (Bits == 15)
        return 22;
    if (Bits != 13)
        return ((Bits << 1) | Cabac.Decision(27 + 5)) - 4;

    /* Intra types in B slices follow the 23 B types */
    if (!Cabac.Decision(32))
        return 23;
    return 23 + SwReadIntra16x16Type(Cabac, 32, FALSE);
}

BOOLEAN
SwH264Decoder::ReadTransform8x8Flag(VOID)
{
    UINT Blk;
    INT Left;
    INT Top;

    if (!IsCabac)
        return Reader.ReadBit() != 0;

    Left = NeighborMb(-1, 0, &Blk);
    Top = NeighborMb(0, -1, &Blk);
    return Cabac.Decision(399 + SwContextFromNeighbors(Left >= 0 && Mbs[Left].Transform8x8,
                                                       Top >= 0 && Mbs[Top].Transform8x8, 1)) != 0;
}

UINT
SwH264Decoder::ReadCodedBlockPattern(VOID)
{
    BOOLEAN IsIntra = SwIsIntra(Mb->Kind);
    UINT Blk;
    INT Left = NeighborMb(-1, 0, &Blk);
    INT Top = NeighborMb(0, -1, &Blk);
    UINT LeftCbp;
    UINT TopCbp;
    UINT LeftChroma;
    UINT TopChroma;
    UINT Luma = 0;
    UINT Chroma;
    UINT Code;

    if (!IsCabac)
    {
        Code = Reader.ReadUe();
        if (Code > 47)
            return 0xFFFFFFFF;
        return IsIntra ? SwIntraCbp[Code] : SwInterCbp[Code];
    }

    /* Unavailable neighbors count as having every luma block coded */
    LeftCbp = (Left >= 0) ? Mbs[Left].CbpLuma : 0x0F;
    TopCbp = (Top >= 0) ? Mbs[Top].CbpLuma : 0x0F;
    Luma |= Cabac.Decision(73 + SwContextFromNeighbors(!(LeftCbp & 2), !(TopCbp & 4), 2));
    Luma |= Cabac.Decision(73 + SwContextFromNeighbors(!(Luma & 1), !(TopCbp & 8), 2)) << 1;
    Luma |= Cabac.Decision(73 + SwContextFromNeighbors(!(LeftCbp & 8), !(Luma & 1), 2)) << 2;
    Luma |= Cabac.Decision(73 + SwContextFromNeighbors(!(Luma & 4), !(Luma & 2), 2)) << 3;

    LeftChroma = (Left >= 0) ? Mbs[Left].CbpChroma : 0;
    TopChroma = (Top >= 0) ? Mbs[Top].CbpChroma : 0;
    Chroma = 0;
    if (Cabac.Decision(77 + SwContextFromNeighbors(LeftChroma != 0, TopChroma != 0, 2)))
        Chroma = 1 + Cabac.Decision(77 + 4 + SwContextFromNeighbors(LeftChroma == 2, TopChroma == 2, 2));

    return Luma | (Chroma << 4);
}

INT
SwH264Decoder::ReadQpDelta(VOID)
{
    UINT Count;

    if (!IsCabac)
        return Reader.ReadSe();

    if (!Cabac.Decision(60 + ((LastQpDelta != 0) ? 1 : 0)))
        return 0;

    Count = 1;
    if (Cabac.Decision(60 + 2))
    {
        Count = 2;
        while (Cabac.Decision(60 + 3))
        {
            if (++Count > 104)
                return 1000;
        }
    }

    return (Count & 1) ? (INT)((Count + 1) / 2) : -(INT)(Count / 2);
}

BOOLEAN
SwH264Decoder::ReadIntraModes(
    _In_ BOOLEAN Is8x8)
{
    UINT Step = Is8x8 ? 4 : 1;
    INT ModeA;
    INT ModeB;
    INT Predicted;
    INT Mode;
    UINT BlkA;
    UINT BlkB;
    UINT Index;
    INT AddrA;
    INT AddrB;
    UINT Flag;
    UINT Remaining;
    UINT Blk;
    BOOLEAN IsDcOnly;

    for (Blk = 0; Blk < 16; Blk += Step)
    {
        if (IsCabac)
        {
            Flag = Cabac.Decision(68);
            Remaining = 0;
            if (!Flag)
            {
                Remaining = Cabac.Decision(69);
                Remaining |= Cabac.Decision(69) << 1;
                Remaining |= Cabac.Decision(69) << 2;
            }
        }
        else
        {
            Flag = Reader.ReadBit();
            Remaining = Flag ? 0 : Reader.Read(3);
        }

        /* 8.3.1.1: the neighbors' modes, DC where they cannot be used */
        AddrA = NeighborMb((INT)SwBlockX[Blk] - 1, SwBlockY[Blk], &BlkA);
        AddrB = NeighborMb(SwBlockX[Blk], (INT)SwBlockY[Blk] - 1, &BlkB);
        IsDcOnly = AddrA < 0 || AddrB < 0;
        if (ActivePps.ConstrainedIntraPred)
        {
            IsDcOnly |= (AddrA >= 0 && !SwIsIntra(Mbs[AddrA].Kind));
            IsDcOnly |= (AddrB >= 0 && !SwIsIntra(Mbs[AddrB].Kind));
        }

        Predicted = 2;
        if (!IsDcOnly)
        {
            ModeA = Mbs[AddrA].IntraModes[BlkA];
            ModeB = Mbs[AddrB].IntraModes[BlkB];
            Predicted = std::min((ModeA < 0) ? 2 : ModeA, (ModeB < 0) ? 2 : ModeB);
        }

        Mode = Flag ? Predicted : (((INT)Remaining < Predicted) ? (INT)Remaining : (INT)Remaining + 1);
        for (Index = 0; Index < Step; Index++)
            Mb->IntraModes[Blk + Index] = (INT8)Mode;
    }

    return TRUE;
}

/* intra_chroma_pred_mode */
static
UINT
SwReadChromaMode(
    _Inout_ SwCabac& Cabac,
    _In_ UINT Increment)
{
    if (!Cabac.Decision(64 + Increment))
        return 0;
    if (!Cabac.Decision(64 + 3))
        return 1;
    return 2 + Cabac.Decision(64 + 3);
}

/* condTermFlagN of ref_idx: a list LX reference index above zero that was not direct predicted */
static
BOOLEAN
SwRefCondition(
    _In_ const std::vector<SwMacroblock>& Mbs,
    _In_ const SwPicture& Picture,
    _In_ INT Addr,
    _In_ UINT Blk,
    _In_ UINT WidthInMbs,
    _In_ UINT List)
{
    const SwMotion* Motion;

    if (Addr < 0 || SwIsIntra(Mbs[Addr].Kind) || (Mbs[Addr].DirectMask & (1u << (Blk >> 2))))
        return FALSE;

    Motion = &Picture.Motion[((Addr / WidthInMbs) * 4 + SwBlockY[Blk]) * WidthInMbs * 4 + (Addr % WidthInMbs) * 4 + SwBlockX[Blk]];
    return Motion->RefIdx[List] > 0;
}

INT
SwH264Decoder::ReadRefIdx(
    _In_ UINT List,
    _In_ UINT X4,
    _In_ UINT Y4)
{
    UINT Count = Header.NumRefIdxActive[List];
    UINT Increment;
    UINT BlkA;
    UINT BlkB;
    INT AddrA;
    INT AddrB;
    INT Ref = 0;

    if (Count <= 1)
        return 0;

    if (!IsCabac)
    {
        Ref = (Count == 2) ? !Reader.ReadBit() : (INT)Reader.ReadUe();
        return (Ref < (INT)Count) ? Ref : -2;
    }

    AddrA = NeighborMb((INT)X4 - 1, (INT)Y4, &BlkA);
    AddrB = NeighborMb((INT)X4, (INT)Y4 - 1, &BlkB);
    Increment = (SwRefCondition(Mbs, *Current, AddrA, BlkA, WidthInMbs, List) ? 1 : 0) +
                (SwRefCondition(Mbs, *Current, AddrB, BlkB, WidthInMbs, List) ? 2 : 0);

    while (Cabac.Decision(54 + Increment))
    {
        Ref++;
        Increment = (Increment >> 2) + 4;
        if (Ref >= (INT)Count)
            return -2;
    }

    return Ref;
}

INT
SwH264Decoder::ReadMvd(
    _In_ UINT List,
    _In_ UINT Component,
    _In_ UINT X4,
    _In_ UINT Y4)
{
    UINT Base = (Component == 0) ? 40 : 47;
    UINT Sum = 0;
    UINT BlkA;
    UINT BlkB;
    INT AddrA;
    INT AddrB;
    UINT Value;
    UINT Exponent;

    if (!IsCabac)
        return Reader.ReadSe();

    AddrA = NeighborMb((INT)X4 - 1, (INT)Y4, &BlkA);
    AddrB = NeighborMb((INT)X4, (INT)Y4 - 1, &BlkB);
    if (AddrA >= 0)
        Sum += Mbs[AddrA].MvdAbs[List][BlkA][Component];
    if (AddrB >= 0)
        Sum += Mbs[AddrB].MvdAbs[List][BlkB][Component];

    if (!Cabac.Decision(Base + ((Sum < 3) ? 0 : ((Sum > 32) ? 2 : 1))))
        return 0;

    Value = 1;
    Base += 3;
    while (Value < 9 && Cabac.Decision(Base))
    {
        if (Value < 4)
            Base++;
        Value++;
    }

    if (Value >= 9)
    {
        Exponent = 3;
        while (Cabac.Bypass())
        {
            Value += 1u << Exponent;
            if (++Exponent > 24)
                return 0;
        }
        while (Exponent-- > 0)
            Value += Cabac.Bypass() << Exponent;
    }

    return Cabac.Bypass() ? -(INT)Value : (INT)Value;
}

/* Stores what CABAC needs about a partition's mvd for the partitions after it */
static
VOID
SwStoreMvdAbs(
    _Inout_ SwMacroblock* Mb,
    _In_ UINT List,
    _In_ UINT X4,
    _In_ UINT Y4,
    _In_ UINT Width4,
    _In_ UINT Height4,
    _In_ INT Mvdx,
    _In_ INT Mvdy)
{
    UINT8 AbsX = (UINT8)std::min(abs(Mvdx), 64);
    UINT8 AbsY = (UINT8)std::min(abs(Mvdy), 64);
    UINT X;
    UINT Y;

    for (Y = Y4; Y < Y4 + Height4; Y++)
    {
        for (X = X4; X < X4 + Width4; X++)
        {
            Mb->MvdAbs[List][SwBlockIndex[Y][X]][0] = AbsX;
            Mb->MvdAbs[List][SwBlockIndex[Y][X]][1] = AbsY;
        }
    }
}

VOID
SwH264Decoder::StoreMotion(
    _In_ UINT X4,
    _In_ UINT Y4,
    _In_ UINT Width4,
    _In_ UINT Height4,
    _In_ UINT List,
    _In_ INT RefIdx,
    _In_ INT Mvx,
    _In_ INT Mvy)
{
    INT32 PictureId = (RefIdx >= 0 && RefList[List][RefIdx] != nullptr) ? RefList[List][RefIdx]->Id : -1;
    UINT X;
    UINT Y;

    for (Y = Y4; Y < Y4 + Height4; Y++)
    {
        for (X = X4; X < X4 + Width4; X++)
        {
            SwMotion& Entry = MotionAt(X, Y);

            Entry.RefIdx[List] = (INT8)RefIdx;
            Entry.RefPicId[List] = (RefIdx >= 0) ? PictureId : -1;
            Entry.Mv[List][0] = (INT16)((RefIdx >= 0) ? Mvx : 0);
            Entry.Mv[List][1] = (INT16)((RefIdx >= 0) ? Mvy : 0);
        }
    }
}

BOOLEAN
SwH264Decoder::ReadInterPrediction(
    _In_ UINT MbType)
{
    const SW_PARTITION_SHAPE* Shape;
    UINT8 Lists[2];
    INT Refs[2][2];
    INT Mvds[2][2][2];
    INT16 Mvp[2];
    UINT X4;
    UINT Y4;
    UINT Part;
    UINT List;

    if (SliceType == H264SliceP)
    {
        Shape = (MbType == 0) ? &SwShape16x16 : ((MbType == 1) ? &SwShape16x8 : &SwShape8x16);
        Lists[0] = Lists[1] = 1;
    }
    else if (MbType <= 3)
    {
        Shape = &SwShape16x16;
        Lists[0] = (UINT8)MbType;
        Lists[1] = 0;
    }
    else
    {
        Shape = (MbType % 2 == 0) ? &SwShape16x8 : &SwShape8x16;
        Lists[0] = SwBPartitionLists[MbType - 4][0];
        Lists[1] = SwBPartitionLists[MbType - 4][1];
    }

    /* All ref_idx of list 0, then of list 1, then the mvds in the same order */
    for (List = 0; List < 2; List++)
    {
        for (Part = 0; Part < Shape->Count; Part++)
        {
            X4 = (Shape->Width4 == 2) ? Part * 2 : 0;
            Y4 = (Shape->Height4 == 2) ? Part * 2 : 0;
            Refs[Part][List] = -1;
            if (Lists[Part] & (1u << List))
            {
                Refs[Part][List] = ReadRefIdx(List, X4, Y4);
                if (Refs[Part][List] < 0)
                    return FALSE;
            }

            StoreMotion(X4, Y4, Shape->Width4, Shape->Height4, List, Refs[Part][List], 0, 0);
        }
    }

    for (List = 0; List < 2; List++)
    {
        for (Part = 0; Part < Shape->Count; Part++)
        {
            X4 = (Shape->Width4 == 2) ? Part * 2 : 0;
            Y4 = (Shape->Height4 == 2) ? Part * 2 : 0;
            Mvds[Part][List][0] = 0;
            Mvds[Part][List][1] = 0;
            if (!(Lists[Part] & (1u << List)))
                continue;

            Mvds[Part][List][0] = ReadMvd(List, 0, X4, Y4);
            Mvds[Part][List][1] = ReadMvd(List, 1, X4, Y4);
            SwStoreMvdAbs(Mb, List, X4, Y4, Shape->Width4, Shape->Height4, Mvds[Part][List][0], Mvds[Part][List][1]);
        }
    }

    for (Part = 0; Part < Shape->Count; Part++)
    {
        X4 = (Shape->Width4 == 2) ? Part * 2 : 0;
        Y4 = (Shape->Height4 == 2) ? Part * 2 : 0;
        for (List = 0; List < 2; List++)
        {
            if (Refs[Part][List] < 0)
                continue;

            PredictMotion(List, Refs[Part][List], X4, Y4, Shape->Width4, Shape->Height4, Mvp);
            StoreMotion(X4, Y4, Shape->Width4, Shape->Height4, List, Refs[Part][List],
                        Mvp[0] + Mvds[Part][List][0], Mvp[1] + Mvds[Part][List][1]);
        }

        for (Y4 = (Shape->Height4 == 2) ? Part * 2 : 0; Y4 < ((Shape->Height4 == 2) ? Part * 2 + 2 : 4u); Y4++)
        {
            for (X4 = (Shape->Width4 == 2) ? Part * 2 : 0; X4 < ((Shape->Width4 == 2) ? Part * 2 + 2 : 4u); X4++)
                DecodedMask |= 1u << (Y4 * 4 + X4);
        }
    }

    return TRUE;
}

BOOLEAN
SwH264Decoder::ReadSubMbPrediction(
    _In_ UINT MbType)
{
    const SW_SUB_SHAPE* Shapes = (SliceType == H264SliceP) ? SwPSubShapes : SwBSubShapes;
    BOOLEAN IsRef0 = (SliceType == H264SliceP && MbType == 4);
    INT Refs[4][2];
    INT Mvds[4][4][2][2];
    INT16 Mvp[2];
    UINT DirectMask = 0;
    UINT Sub;
    UINT Part;
    UINT List;
    UINT X4;
    UINT Y4;
    UINT X;
    UINT Y;

    for (Sub = 0; Sub < 4; Sub++)
    {
        if (IsCabac)
        {
            if (SliceType == H264SliceP)
            {
                if (Cabac.Decision(21))
                    SubMbType[Sub] = 0;
                else if (!Cabac.Decision(22))
                    SubMbType[Sub] = 1;
                else
                    SubMbType[Sub] = Cabac.Decision(23) ? 2 : 3;
            }
            else if (!Cabac.Decision(36))
            {
                SubMbType[Sub] = 0;
            }
            else if (!Cabac.Decision(37))
            {
                SubMbType[Sub] = (UINT8)(1 + Cabac.Decision(39));
            }
            else
            {
                UINT Type = 3;

                if (Cabac.Decision(38))
                {
                    if (Cabac.Decision(39))
                    {
                        Type = 11 + Cabac.Decision(39);
                        SubMbType[Sub] = (UINT8)Type;
                        continue;
                    }
                    Type += 4;
                }
                Type += 2 * Cabac.Decision(39);
                Type += Cabac.Decision(39);
                SubMbType[Sub] = (UINT8)Type;
            }
        }
        else
        {
            UINT Type = Reader.ReadUe();

            if (Type > ((SliceType == H264SliceP) ? 3u : 12u))
                return FALSE;
            SubMbType[Sub] = (UINT8)Type;
        }
    }

    for (Sub = 0; Sub < 4; Sub++)
    {
        if (SliceType == H264SliceB && SubMbType[Sub] == 0)
            DirectMask |= 1u << Sub;
    }
    Mb->DirectMask = (UINT8)DirectMask;

    for (List = 0; List < 2; List++)
    {
        for (Sub = 0; Sub < 4; Sub++)
        {
            X4 = (Sub & 1) * 2;
            Y4 = (Sub >> 1) * 2;
            Refs[Sub][List] = -1;
            if ((DirectMask & (1u << Sub)) || !(Shapes[SubMbType[Sub]].Lists & (1u << List)))
            {
                if (!(DirectMask & (1u << Sub)))
                    StoreMotion(X4, Y4, 2, 2, List, -1, 0, 0);
                continue;
            }

            Refs[Sub][List] = IsRef0 ? 0 : ReadRefIdx(List, X4, Y4);
            if (Refs[Sub][List] < 0)
                return FALSE;
            StoreMotion(X4, Y4, 2, 2, List, Refs[Sub][List], 0, 0);
        }
    }

    for (List = 0; List < 2; List++)
    {
        for (Sub = 0; Sub < 4; Sub++)
        {
            const SW_SUB_SHAPE& Shape = Shapes[SubMbType[Sub]];

            if (Refs[Sub][List] < 0)
                continue;

            for (Part = 0; Part < Shape.Count; Part++)
            {
                X4 = (Sub & 1) * 2 + ((Shape.Width4 == 1) ? (Part & 1) : 0);
                Y4 = (Sub >> 1) * 2 + ((Shape.Width4 == 1) ? ((Shape.Height4 == 1) ? (Part >> 1) : 0) : Part);
                Mvds[Sub][Part][List][0] = ReadMvd(List, 0, X4, Y4);
                Mvds[Sub][Part][List][1] = ReadMvd(List, 1, X4, Y4);
                SwStoreMvdAbs(Mb, List, X4, Y4, Shape.Width4, Shape.Height4, Mvds[Sub][Part][List][0],
                              Mvds[Sub][Part][List][1]);
            }
        }
    }

    /* Direct sub-macroblocks take their motion before anything is predicted from them */
    if (DirectMask != 0)
        DeriveDirect(DirectMask);

    for (Sub = 0; Sub < 4; Sub++)
    {
        const SW_SUB_SHAPE& Shape = Shapes[SubMbType[Sub]];

        if (DirectMask & (1u << Sub))
        {
            for (Y = 0; Y < 2; Y++)
            {
                for (X = 0; X < 2; X++)
                    DecodedMask |= 1u << (((Sub >> 1) * 2 + Y) * 4 + (Sub & 1) * 2 + X);
            }
            continue;
        }

        for (Part = 0; Part < Shape.Count; Part++)
        {
            X4 = (Sub & 1) * 2 + ((Shape.Width4 == 1) ? (Part & 1) : 0);
            Y4 = (Sub >> 1) * 2 + ((Shape.Width4 == 1) ? ((Shape.Height4 == 1) ? (Part >> 1) : 0) : Part);
            for (List = 0; List < 2; List++)
            {
                if (Refs[Sub][List] < 0)
                    continue;

                PredictMotion(List, Refs[Sub][List], X4, Y4, Shape.Width4, Shape.Height4, Mvp);
                StoreMotion(X4, Y4, Shape.Width4, Shape.Height4, List, Refs[Sub][List],
                            Mvp[0] + Mvds[Sub][Part][List][0], Mvp[1] + Mvds[Sub][Part][List][1]);
            }

            for (Y = Y4; Y < Y4 + Shape.Height4; Y++)
            {
                for (X = X4; X < X4 + Shape.Width4; X++)
                    DecodedMask |= 1u << (Y * 4 + X);
            }
        }
    }

    return TRUE;
}

BOOLEAN
SwH264Decoder::DecodeSkip(VOID)
{
    INT16 Mv[2];

    Mb->SkipFlag = 1;
    Mb->QpY = (INT8)QpY;
    Mb->QpDeblock = (INT8)QpY;
    LastQpDelta = 0;

    if (SliceType == H264SliceP)
    {
        Mb->Kind = SwMbPSkip;
        PredictSkipMotion(Mv);
        StoreMotion(0, 0, 4, 4, 0, 0, Mv[0], Mv[1]);
        StoreMotion(0, 0, 4, 4, 1, -1, 0, 0);
    }
    else
    {
        Mb->Kind = SwMbBSkip;
        Mb->DirectMask = 0x0F;
        DeriveDirect(0x0F);
    }

    DecodedMask = 0xFFFF;
    PredictInter();
    return TRUE;
}

BOOLEAN
SwH264Decoder::ReadPcm(VOID)
{
    UINT8* Target;
    UINT Plane;
    UINT X;
    UINT Y;
    UINT Size;

    Mb->Kind = SwMbIntraPcm;
    Mb->CbpLuma = 0x0F;
    Mb->CbpChroma = 2;
    Mb->QpY = (INT8)QpY;
    Mb->QpDeblock = 0;
    Mb->CodedFlags = 0xFFFFFFFF;
    Mb->NonZero = 0xFFFF;
    memset(Mb->TotalCoeff, 16, sizeof(Mb->TotalCoeff));
    LastQpDelta = 0;

    Reader.AlignToByte();
    for (Plane = 0; Plane < 3; Plane++)
    {
        Size = (Plane == 0) ? 16 : 8;
        Target = Current->Plane[Plane] + (SSIZE_T)(MbY * Size) * Current->Stride[Plane] + MbX * Size;
        for (Y = 0; Y < Size; Y++)
        {
            for (X = 0; X < Size; X++)
                Target[(SSIZE_T)Y * Current->Stride[Plane] + X] = (UINT8)Reader.Read(8);
        }
    }

    if (IsCabac)
        Cabac.Restart();

    StoreMotion(0, 0, 4, 4, 0, -1, 0, 0);
    StoreMotion(0, 0, 4, 4, 1, -1, 0, 0);
    return !Reader.IsOverrun();
}

BOOLEAN
SwH264Decoder::ReadResidual(VOID)
{
    INT16 Levels[64];
    BOOLEAN IsIntra16x16 = (Mb->Kind == SwMbIntra16x16);
    UINT Block8x8;
    UINT Block4x4;
    UINT Blk;
    UINT Plane;
    UINT Index;
    INT Count;
    INT Delta;

    Delta = ReadQpDelta();
    if (Delta < -26 || Delta > 25)
        return FALSE;
    LastQpDelta = Delta;
    QpY = (QpY + Delta + 52) % 52;
    Mb->QpY = (INT8)QpY;
    Mb->QpDeblock = (INT8)QpY;

    memset(&Residual, 0, sizeof(Residual));

    if (IsIntra16x16)
    {
        Count = ReadBlock(Levels, 16, 0, 0);
        if (Count < 0)
            return FALSE;
        if (Count > 0)
            Mb->CodedFlags |= SwCodedLumaDc;
        for (Index = 0; Index < 16; Index++)
            Residual.LumaDc[SwZigzag4x4[Index]] = Levels[Index];
    }

    for (Block8x8 = 0; Block8x8 < 4; Block8x8++)
    {
        if (!(Mb->CbpLuma & (1u << Block8x8)))
            continue;

        if (Mb->Transform8x8 && IsCabac)
        {
            Count = ReadBlock(Levels, 64, 5, Block8x8 * 4);
            if (Count < 0)
                return FALSE;
            for (Index = 0; Index < 64; Index++)
                Residual.Luma8x8[Block8x8][SwZigzag8x8[Index]] = Levels[Index];
            if (Count > 0)
            {
                Mb->CodedFlags |= 0x0Fu << (Block8x8 * 4);
                Mb->NonZero |= (UINT16)(0x0F << (Block8x8 * 4));
            }
            continue;
        }

        for (Block4x4 = 0; Block4x4 < 4; Block4x4++)
        {
            Blk = Block8x8 * 4 + Block4x4;
            if (IsIntra16x16)
            {
                Count = ReadBlock(Levels, 15, 1, Blk);
                if (Count < 0)
                    return FALSE;
                for (Index = 0; Index < 15; Index++)
                    Residual.Luma[Blk][SwZigzag4x4[Index + 1]] = Levels[Index];
            }
            else
            {
                Count = ReadBlock(Levels, 16, 2, Blk);
                if (Count < 0)
                    return FALSE;
                for (Index = 0; Index < 16; Index++)
                {
                    if (Mb->Transform8x8)
                        Residual.Luma8x8[Block8x8][SwZigzag8x8[4 * Index + Block4x4]] = Levels[Index];
                    else
                        Residual.Luma[Blk][SwZigzag4x4[Index]] = Levels[Index];
                }
            }

            Mb->TotalCoeff[Blk] = (UINT8)Count;
            if (Count > 0)
            {
                Mb->CodedFlags |= 1u << Blk;
                Mb->NonZero |= (UINT16)(1u << Blk);
            }
        }

        /* One coded 4x4 makes the whole 8x8 transform block coded for deblocking */
        if (Mb->Transform8x8 && (Mb->NonZero & (0x0F << (Block8x8 * 4))))
            Mb->NonZero |= (UINT16)(0x0F << (Block8x8 * 4));
    }

    if (Mb->CbpChroma != 0)
    {
        for (Plane = 0; Plane < 2; Plane++)
        {
            Count = ReadBlock(Levels, 4, 3, Plane);
            if (Count < 0)
                return FALSE;
            if (Count > 0)
                Mb->CodedFlags |= SwCodedChromaDc << Plane;
            for (Index = 0; Index < 4; Index++)
                Residual.ChromaDc[Plane][Index] = Levels[Index];
        }
    }

    if (Mb->CbpChroma == 2)
    {
        for (Plane = 0; Plane < 2; Plane++)
        {
            for (Blk = 0; Blk < 4; Blk++)
            {
                Count = ReadBlock(Levels, 15, 4, Plane * 4 + Blk);
                if (Count < 0)
                    return FALSE;
                for (Index = 0; Index < 15; Index++)
                    Residual.Chroma[Plane][Blk][SwZigzag4x4[Index + 1]] = Levels[Index];
                Mb->TotalCoeff[16 + Plane * 4 + Blk] = (UINT8)Count;
                if (Count > 0)
                    Mb->CodedFlags |= 1u << (SwCodedChromaAc + Plane * 4 + Blk);
            }
        }
    }

    return !Reader.IsOverrun();
}

INT
SwH264Decoder::CavlcLumaNc(
    _In_ UINT BlkIdx) const
{
    UINT BlkA;
    UINT BlkB;
    INT AddrA = NeighborMb((INT)SwBlockX[BlkIdx] - 1, SwBlockY[BlkIdx], &BlkA);
    INT AddrB = NeighborMb(SwBlockX[BlkIdx], (INT)SwBlockY[BlkIdx] - 1, &BlkB);

    if (AddrA >= 0 && AddrB >= 0)
        return (Mbs[AddrA].TotalCoeff[BlkA] + Mbs[AddrB].TotalCoeff[BlkB] + 1) >> 1;
    if (AddrA >= 0)
        return Mbs[AddrA].TotalCoeff[BlkA];
    if (AddrB >= 0)
        return Mbs[AddrB].TotalCoeff[BlkB];
    return 0;
}

INT
SwH264Decoder::CavlcChromaNc(
    _In_ UINT Plane,
    _In_ UINT BlkIdx) const
{
    UINT X = BlkIdx & 1;
    UINT Y = BlkIdx >> 1;
    UINT Blk;
    INT CountA = -1;
    INT CountB = -1;
    INT Addr;

    if (X == 1)
    {
        CountA = Mb->TotalCoeff[16 + Plane * 4 + BlkIdx - 1];
    }
    else
    {
        Addr = NeighborMb(-1, 0, &Blk);
        if (Addr >= 0)
            CountA = Mbs[Addr].TotalCoeff[16 + Plane * 4 + Y * 2 + 1];
    }

    if (Y == 1)
    {
        CountB = Mb->TotalCoeff[16 + Plane * 4 + BlkIdx - 2];
    }
    else
    {
        Addr = NeighborMb(0, -1, &Blk);
        if (Addr >= 0)
            CountB = Mbs[Addr].TotalCoeff[16 + Plane * 4 + 2 + X];
    }

    if (CountA >= 0 && CountB >= 0)
        return (CountA + CountB + 1) >> 1;
    if (CountA >= 0)
        return CountA;
    if (CountB >= 0)
        return CountB;
    return 0;
}

/* 9.3.3.1.1.9: transBlockN of both neighbors decides the coded_block_flag context */
UINT
SwH264Decoder::CabacCodedFlagContext(
    _In_ UINT Category,
    _In_ UINT Index) const
{
    BOOLEAN IsIntra = SwIsIntra(Mb->Kind);
    UINT Conditions[2];
    UINT Plane = (Category == 4) ? Index / 4 : Index;
    UINT Blk = (Category == 4) ? Index % 4 : Index;
    INT Dx[2] = { -1, 0 };
    INT Dy[2] = { 0, -1 };
    UINT Side;
    UINT NeighborBlk;
    INT Addr;
    INT X;
    INT Y;

    for (Side = 0; Side < 2; Side++)
    {
        if (Category == 0 || Category == 3)
        {
            X = Dx[Side];
            Y = Dy[Side];
        }
        else if (Category == 4)
        {
            X = (INT)(Blk & 1) + Dx[Side];
            Y = (INT)(Blk >> 1) + Dy[Side];
            if (X >= 0 && Y >= 0)
            {
                Conditions[Side] = (Mb->CodedFlags >> (SwCodedChromaAc + Plane * 4 + Y * 2 + X)) & 1;
                continue;
            }
        }
        else
        {
            X = (INT)SwBlockX[Blk] + Dx[Side];
            Y = (INT)SwBlockY[Blk] + Dy[Side];
            if (X >= 0 && Y >= 0)
            {
                Conditions[Side] = (Mb->CodedFlags >> SwBlockIndex[Y][X]) & 1;
                continue;
            }
        }

        /* Outside the macroblock: chroma positions map to the same edge of the neighbor */
        Addr = NeighborMb((Category == 4) ? ((X < 0) ? -1 : X * 2) : ((Category == 0 || Category == 3) ? Dx[Side] : X),
                          (Category == 4) ? ((Y < 0) ? -1 : Y * 2) : ((Category == 0 || Category == 3) ? Dy[Side] : Y),
                          &NeighborBlk);
        if (Addr < 0)
        {
            Conditions[Side] = IsIntra ? 1 : 0;
            continue;
        }

        const SwMacroblock& Neighbor = Mbs[Addr];

        if (Neighbor.Kind == SwMbIntraPcm)
        {
            Conditions[Side] = 1;
            continue;
        }

        if (Neighbor.SkipFlag)
        {
            Conditions[Side] = 0;
            continue;
        }

        switch (Category)
        {
            case 0:
                Conditions[Side] = (Neighbor.Kind == SwMbIntra16x16 && (Neighbor.CodedFlags & SwCodedLumaDc)) ? 1 : 0;
                break;

            case 3:
                Conditions[Side] = (Neighbor.CbpChroma != 0 && (Neighbor.CodedFlags & (SwCodedChromaDc << Plane))) ? 1 : 0;
                break;

            case 4:
                /* The block of the same component on the facing edge of the neighbor */
                NeighborBlk = SwCodedChromaAc + Plane * 4 + ((Side == 0) ? (Y * 2 + 1) : (2 + X));
                Conditions[Side] = (Neighbor.CbpChroma == 2 && ((Neighbor.CodedFlags >> NeighborBlk) & 1)) ? 1 : 0;
                break;

            default:
                Conditions[Side] = ((Neighbor.CbpLuma >> (NeighborBlk >> 2)) & 1) ? ((Neighbor.CodedFlags >> NeighborBlk) & 1) : 0;
                break;
        }
    }

    return Conditions[0] + 2 * Conditions[1];
}

INT
SwH264Decoder::ReadBlock(
    _Out_writes_(MaxCoeff) INT16* Levels,
    _In_ UINT MaxCoeff,
    _In_ UINT Category,
    _In_ UINT Index)
{
    INT Nc;

    if (IsCabac)
        return ReadCabacBlock(Levels, MaxCoeff, Category, (Category == 5) ? 0 : CabacCodedFlagContext(Category, Index));

    if (Category == 3)
        Nc = -1;
    else if (Category == 4)
        Nc = CavlcChromaNc(Index / 4, Index % 4);
    else
        Nc = CavlcLumaNc(Index);

    return ReadCavlcBlock(Levels, MaxCoeff, Nc);
}

BOOLEAN
SwH264Decoder::DecodeMacroblock(VOID)
{
    UINT Type = ReadMbType();
    UINT IntraType;
    UINT Cbp;
    UINT Sub;
    UINT Blk;
    UINT Increment;
    INT Left;
    INT Top;
    BOOLEAN NoSmallParts = TRUE;
    BOOLEAN IsInter;

    if (SliceType == H264SliceP)
    {
        IsInter = Type < 5;
        IntraType = Type - 5;
        if (Type > 30)
            return FALSE;
    }
    else if (SliceType == H264SliceB)
    {
        IsInter = Type < 23;
        IntraType = Type - 23;
        if (Type > 48)
            return FALSE;
    }
    else
    {
        IsInter = FALSE;
        IntraType = Type;
        if (Type > 25)
            return FALSE;
    }

    Mb->QpY = (INT8)QpY;
    Mb->QpDeblock = (INT8)QpY;

    if (!IsInter)
    {
        Current->MbIntra[MbAddr] = 1;
        StoreMotion(0, 0, 4, 4, 0, -1, 0, 0);
        StoreMotion(0, 0, 4, 4, 1, -1, 0, 0);

        if (IntraType == 25)
            return ReadPcm();

        if (IntraType == 0)
        {
            Mb->Transform8x8 = (ActivePps.Transform8x8Mode && ReadTransform8x8Flag()) ? 1 : 0;
            Mb->Kind = Mb->Transform8x8 ? SwMbIntra8x8 : SwMbIntra4x4;
            if (!ReadIntraModes(Mb->Transform8x8))
                return FALSE;
        }
        else
        {
            Mb->Kind = SwMbIntra16x16;
            Intra16x16Mode = (UINT8)((IntraType - 1) % 4);
            Mb->CbpChroma = (UINT8)(((IntraType - 1) / 4) % 3);
            Mb->CbpLuma = (IntraType >= 13) ? 0x0F : 0;
        }

        if (IsCabac)
        {
            Left = NeighborMb(-1, 0, &Blk);
            Top = NeighborMb(0, -1, &Blk);
            Increment = SwContextFromNeighbors(Left >= 0 && SwIsIntra(Mbs[Left].Kind) && Mbs[Left].Kind != SwMbIntraPcm &&
                                                   Mbs[Left].ChromaPredMode != 0,
                                               Top >= 0 && SwIsIntra(Mbs[Top].Kind) && Mbs[Top].Kind != SwMbIntraPcm &&
                                                   Mbs[Top].ChromaPredMode != 0,
                                               1);
            Mb->ChromaPredMode = (UINT8)SwReadChromaMode(Cabac, Increment);
        }
        else
        {
            Mb->ChromaPredMode = (UINT8)Reader.ReadUe();
            if (Mb->ChromaPredMode > 3)
                return FALSE;
        }
    }
    else
    {
        Current->MbIntra[MbAddr] = 0;
        Mb->Kind = SwMbInter;
        if (SliceType == H264SliceB && Type == 0)
        {
            Mb->Kind = SwMbBDirect16x16;
            Mb->DirectMask = 0x0F;
            DeriveDirect(0x0F);
            DecodedMask = 0xFFFF;
            NoSmallParts = ActiveSps.Direct8x8Inference;
        }
        else if ((SliceType == H264SliceP && Type >= 3) || (SliceType == H264SliceB && Type == 22))
        {
            if (!ReadSubMbPrediction(Type))
                return FALSE;

            for (Sub = 0; Sub < 4; Sub++)
            {
                if (SliceType == H264SliceB && SubMbType[Sub] == 0)
                    NoSmallParts &= ActiveSps.Direct8x8Inference;
                else if (((SliceType == H264SliceP) ? SwPSubShapes : SwBSubShapes)[SubMbType[Sub]].Count > 1)
                    NoSmallParts = FALSE;
            }
        }
        else if (!ReadInterPrediction(Type))
        {
            return FALSE;
        }
    }

    if (Mb->Kind != SwMbIntra16x16)
    {
        Cbp = ReadCodedBlockPattern();
        if (Cbp == 0xFFFFFFFF)
            return FALSE;
        Mb->CbpLuma = (UINT8)(Cbp & 0x0F);
        Mb->CbpChroma = (UINT8)(Cbp >> 4);

        if (IsInter && Mb->CbpLuma != 0 && ActivePps.Transform8x8Mode && NoSmallParts)
            Mb->Transform8x8 = ReadTransform8x8Flag() ? 1 : 0;
    }

    if (Mb->CbpLuma != 0 || Mb->CbpChroma != 0 || Mb->Kind == SwMbIntra16x16)
    {
        if (!ReadResidual())
            return FALSE;
    }
    else
    {
        LastQpDelta = 0;
        memset(&Residual, 0, sizeof(Residual));
    }

    if (IsInter)
        PredictInter();
    Reconstruct();
    return !Reader.IsOverrun();
}
