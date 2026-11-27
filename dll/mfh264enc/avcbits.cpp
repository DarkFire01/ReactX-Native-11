/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Bit writing, NAL packaging and the parameter sets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

VOID
AvcPicture::Allocate(
    _In_ UINT WidthInMbs,
    _In_ UINT HeightInMbs)
{
    SIZE_T LumaSize;
    SIZE_T ChromaSize;

    Width = WidthInMbs * 16;
    Height = HeightInMbs * 16;
    LumaStride = (INT)Width + 2 * AvcLumaPad;
    ChromaStride = (INT)Width / 2 + 2 * AvcChromaPad;
    LumaSize = (SIZE_T)LumaStride * (Height + 2 * AvcLumaPad);
    ChromaSize = (SIZE_T)ChromaStride * (Height / 2 + 2 * AvcChromaPad);

    Storage.assign(LumaSize + 2 * ChromaSize, 128);
    Origin[0] = Storage.data() + (SIZE_T)AvcLumaPad * LumaStride + AvcLumaPad;
    Origin[1] = Storage.data() + LumaSize + (SIZE_T)AvcChromaPad * ChromaStride + AvcChromaPad;
    Origin[2] = Origin[1] + ChromaSize;
}

VOID
AvcPicture::ExtendBorders()
{
    UINT Index;

    for (Index = 0; Index < 3; Index++)
    {
        INT Pad = (Index == 0) ? AvcLumaPad : AvcChromaPad;
        INT PlaneWidth = (Index == 0) ? (INT)Width : (INT)Width / 2;
        INT PlaneHeight = (Index == 0) ? (INT)Height : (INT)Height / 2;
        INT PlaneStride = Stride(Index);
        UINT8* Base = Origin[Index];
        INT Row;

        for (Row = 0; Row < PlaneHeight; Row++)
        {
            UINT8* Line = Base + (SIZE_T)Row * PlaneStride;

            memset(Line - Pad, Line[0], Pad);
            memset(Line + PlaneWidth, Line[PlaneWidth - 1], Pad);
        }

        for (Row = 1; Row <= Pad; Row++)
        {
            memcpy(Base - (SIZE_T)Row * PlaneStride - Pad, Base - Pad, PlaneStride);
            memcpy(Base + (SIZE_T)(PlaneHeight - 1 + Row) * PlaneStride - Pad,
                   Base + (SIZE_T)(PlaneHeight - 1) * PlaneStride - Pad,
                   PlaneStride);
        }
    }
}

VOID
AvcBitWriter::WriteBits(
    _In_ UINT32 Value,
    _In_ UINT Count)
{
    if (Count == 0)
        return;

    Pending = (Pending << Count) | (Value & (UINT32)((1ull << Count) - 1));
    PendingBits += Count;
    while (PendingBits >= 8)
    {
        PendingBits -= 8;
        Bytes.push_back((UINT8)(Pending >> PendingBits));
    }
}

VOID
AvcBitWriter::WriteUe(
    _In_ UINT32 Value)
{
    UINT64 Code = (UINT64)Value + 1;
    UINT Length = 0;

    while ((Code >> Length) > 1)
        Length++;

    /* Length leading zeros, then the Length + 1 bit code */
    WriteBits(0, Length);
    if (Length >= 32)
    {
        WriteBits((UINT32)(Code >> 32), Length - 31);
        WriteBits((UINT32)Code, 32);
    }
    else
    {
        WriteBits((UINT32)Code, Length + 1);
    }
}

VOID
AvcBitWriter::WriteSe(
    _In_ INT32 Value)
{
    WriteUe(Value > 0 ? (UINT32)(2 * Value - 1) : (UINT32)(-2 * (INT64)Value));
}

VOID
AvcBitWriter::WriteTrailingBits()
{
    WriteBits(1, 1);
    if (PendingBits != 0)
        WriteBits(0, 8 - PendingBits);
}

UINT
AvcUeBits(
    _In_ UINT32 Value)
{
    UINT64 Code = (UINT64)Value + 1;
    UINT Length = 0;

    while ((Code >> Length) > 1)
        Length++;

    return 2 * Length + 1;
}

UINT
AvcSeBits(
    _In_ INT32 Value)
{
    return AvcUeBits(Value > 0 ? (UINT32)(2 * Value - 1) : (UINT32)(-2 * (INT64)Value));
}

VOID
AvcAppendNal(
    _Inout_ std::vector<UINT8>& Out,
    _In_ UINT RefIdc,
    _In_ UINT Type,
    _In_ const std::vector<UINT8>& Rbsp)
{
    UINT Zeros = 0;

    Out.reserve(Out.size() + Rbsp.size() + Rbsp.size() / 64 + 8);
    Out.push_back(0);
    Out.push_back(0);
    Out.push_back(0);
    Out.push_back(1);
    Out.push_back((UINT8)((RefIdc << 5) | Type));

    for (UINT8 Byte : Rbsp)
    {
        /* Two zeros followed by 0 to 3 would read as a start code */
        if (Zeros == 2 && Byte <= 3)
        {
            Out.push_back(3);
            Zeros = 0;
        }

        Out.push_back(Byte);
        Zeros = (Byte == 0) ? Zeros + 1 : 0;
    }
}

/* Table E-1; index is aspect_ratio_idc */
static const UINT8 AvcSampleAspectRatios[17][2] =
{
    { 0, 0 }, { 1, 1 }, { 12, 11 }, { 10, 11 }, { 16, 11 }, { 40, 33 }, { 24, 11 }, { 20, 11 }, { 32, 11 },
    { 80, 33 }, { 18, 11 }, { 15, 11 }, { 64, 33 }, { 160, 99 }, { 4, 3 }, { 3, 2 }, { 2, 1 },
};

static
VOID
AvcWriteVui(
    _Inout_ AvcBitWriter& Bits,
    _In_ const AVC_SETTINGS& Settings)
{
    UINT Index;

    Bits.WriteBits(Settings.HasAspectRatio ? 1 : 0, 1);
    if (Settings.HasAspectRatio)
    {
        for (Index = 1; Index < 17; Index++)
        {
            if ((UINT64)AvcSampleAspectRatios[Index][0] * Settings.SarHeight ==
                (UINT64)AvcSampleAspectRatios[Index][1] * Settings.SarWidth)
            {
                break;
            }
        }

        if (Index < 17)
        {
            Bits.WriteBits(Index, 8);
        }
        else
        {
            Bits.WriteBits(255, 8);
            Bits.WriteBits(Settings.SarWidth & 0xFFFF, 16);
            Bits.WriteBits(Settings.SarHeight & 0xFFFF, 16);
        }
    }

    /* No overscan, video signal or chroma location information */
    Bits.WriteBits(0, 3);

    Bits.WriteBits(1, 1);
    Bits.WriteBits(Settings.FrameRateDen, 32);
    Bits.WriteBits(Settings.FrameRateNum * 2, 32);
    Bits.WriteBits(0, 1);

    /* No HRD parameters */
    Bits.WriteBits(0, 2);
    Bits.WriteBits(Settings.IsInterlaced ? 1 : 0, 1);

    /* bitstream_restriction */
    Bits.WriteBits(1, 1);
    Bits.WriteBits(1, 1);
    Bits.WriteUe(2);
    Bits.WriteUe(1);
    Bits.WriteUe(16);
    Bits.WriteUe(16);
    Bits.WriteUe(Settings.HasReordering ? 1 : 0);
    Bits.WriteUe(Settings.NumRefFrames);
}

VOID
AvcWriteParameterSets(
    _In_ const AVC_SETTINGS& Settings,
    _Inout_ std::vector<UINT8>& Out)
{
    UINT WidthInMbs = (Settings.Width + 15) / 16;
    UINT HeightInMbs = (Settings.Height + 15) / 16;
    UINT CropRight = (WidthInMbs * 16 - Settings.Width) / 2;
    UINT CropBottom = (HeightInMbs * 16 - Settings.Height) / 2;
    BOOLEAN IsHigh = (Settings.ProfileIdc == 100);
    AvcBitWriter Bits;

    Bits.WriteBits(Settings.ProfileIdc, 8);
    Bits.WriteBits(Settings.ConstraintFlags, 8);
    Bits.WriteBits(Settings.LevelIdc, 8);
    Bits.WriteUe(Settings.SpsId);
    if (IsHigh)
    {
        /* 4:2:0, 8 bit, no lossless coding and flat scaling */
        Bits.WriteUe(1);
        Bits.WriteUe(0);
        Bits.WriteUe(0);
        Bits.WriteBits(0, 2);
    }

    /* MaxFrameNum and MaxPicOrderCntLsb are both 256 */
    Bits.WriteUe(4);
    if (Settings.HasReordering)
    {
        Bits.WriteUe(0);
        Bits.WriteUe(4);
    }
    else
    {
        Bits.WriteUe(2);
    }

    Bits.WriteUe(Settings.NumRefFrames);
    Bits.WriteBits(Settings.AllowFrameNumGaps ? 1 : 0, 1);
    Bits.WriteUe(WidthInMbs - 1);
    Bits.WriteUe(HeightInMbs - 1);

    /* frame_mbs_only_flag and direct_8x8_inference_flag */
    Bits.WriteBits(1, 1);
    Bits.WriteBits(1, 1);

    if (CropRight != 0 || CropBottom != 0)
    {
        Bits.WriteBits(1, 1);
        Bits.WriteUe(0);
        Bits.WriteUe(CropRight);
        Bits.WriteUe(0);
        Bits.WriteUe(CropBottom);
    }
    else
    {
        Bits.WriteBits(0, 1);
    }

    Bits.WriteBits(1, 1);
    AvcWriteVui(Bits, Settings);
    Bits.WriteTrailingBits();
    AvcAppendNal(Out, 3, 7, Bits.GetBytes());

    Bits.Reset();
    Bits.WriteUe(Settings.PpsId);
    Bits.WriteUe(Settings.SpsId);

    /* CAVLC, no field order or slice groups */
    Bits.WriteBits(0, 2);
    Bits.WriteUe(0);
    Bits.WriteUe(Settings.DefaultRefsL0 - 1);
    Bits.WriteUe(0);

    /* No weighted prediction, QP 26 and no chroma offset */
    Bits.WriteBits(0, 3);
    Bits.WriteSe(0);
    Bits.WriteSe(0);
    Bits.WriteSe(0);
    Bits.WriteBits(Settings.HasDeblockingControl ? 1 : 0, 1);
    Bits.WriteBits(0, 2);
    if (IsHigh)
    {
        /* No 8x8 transform or scaling matrices */
        Bits.WriteBits(0, 2);
        Bits.WriteSe(0);
    }

    Bits.WriteTrailingBits();
    AvcAppendNal(Out, 3, 8, Bits.GetBytes());
}
