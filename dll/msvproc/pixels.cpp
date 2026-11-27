/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     System memory color conversion, scaling, rotation and composition
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

#include <math.h>

/*
 * Components are kept with their most significant bit at bit 15, so an 8 bit value v is v << 8
 * and 10 bit studio levels land on the same numbers as 8 bit ones. VpUnit is 1.0 in that scale.
 */
constexpr UINT16 VpOpaque = 0xFF00;
constexpr UINT16 VpChromaZero = 0x8000;
constexpr float VpUnit = 65280.0f;

BOOLEAN
VP_PICTURE::Allocate(
    _In_ UINT NewWidth,
    _In_ UINT NewHeight,
    _In_ BOOLEAN NewIsRgb)
{
    SIZE_T Count = (SIZE_T)NewWidth * NewHeight;

    Width = NewWidth;
    Height = NewHeight;
    IsRgb = NewIsRgb;
    for (std::vector<UINT16>& Plane : Planes)
    {
        Plane.resize(Count);
        if (Plane.size() != Count)
            return FALSE;
    }

    return TRUE;
}

static
UINT16
VpFrom8(
    _In_ UINT Value)
{
    return (UINT16)(Value << 8);
}

static
UINT16
VpFrom10(
    _In_ UINT Value)
{
    return (UINT16)(Value << 6);
}

/* 5 and 6 bit values are widened to 8 bits by repeating their top bits */
static
UINT16
VpFrom5(
    _In_ UINT Value)
{
    return VpFrom8((Value << 3) | (Value >> 2));
}

static
UINT16
VpFrom6(
    _In_ UINT Value)
{
    return VpFrom8((Value << 2) | (Value >> 4));
}

static
UINT
VpToBits(
    _In_ UINT16 Value,
    _In_ UINT Bits)
{
    UINT Max = (1u << Bits) - 1;
    UINT Rounded = ((UINT)Value + (1u << (15 - Bits))) >> (16 - Bits);

    return std::min(Rounded, Max);
}

static
UINT
VpTo8(
    _In_ UINT16 Value)
{
    return VpToBits(Value, 8);
}

/* Windows drops the low bits when packing 5 and 6 bit RGB */
static
UINT
VpTruncate(
    _In_ UINT16 Value,
    _In_ UINT Bits)
{
    return (UINT)Value >> (16 - Bits);
}

static
float
VpHalfToFloat(
    _In_ UINT16 Half)
{
    UINT32 Sign = (UINT32)(Half & 0x8000) << 16;
    UINT32 Exponent = (Half >> 10) & 0x1F;
    UINT32 Mantissa = Half & 0x3FF;
    UINT32 Bits;
    float Value;

    if (Exponent == 0)
    {
        Value = ldexpf((float)Mantissa, -24);
        return Sign ? -Value : Value;
    }

    if (Exponent == 31)
        Bits = Sign | 0x7F800000 | (Mantissa << 13);
    else
        Bits = Sign | ((Exponent + 112) << 23) | (Mantissa << 13);

    memcpy(&Value, &Bits, sizeof(Value));
    return Value;
}

static
UINT16
VpFloatToHalf(
    _In_ float Value)
{
    UINT32 Bits;
    UINT32 Sign;
    INT32 Exponent;
    UINT32 Mantissa;

    memcpy(&Bits, &Value, sizeof(Bits));
    Sign = (Bits >> 16) & 0x8000;
    Exponent = (INT32)((Bits >> 23) & 0xFF) - 112;
    Mantissa = Bits & 0x7FFFFF;

    if (Exponent <= 0)
    {
        if (Exponent < -10)
            return (UINT16)Sign;
        Mantissa |= 0x800000;
        return (UINT16)(Sign | ((Mantissa >> (1 - Exponent + 13)) + ((Mantissa >> (13 - Exponent)) & 1)));
    }

    if (Exponent >= 31)
        return (UINT16)(Sign | 0x7C00);

    /* Round to nearest, letting a carry move into the exponent */
    return (UINT16)(Sign | (((UINT32)Exponent << 10) + (Mantissa >> 13) + ((Mantissa >> 12) & 1)));
}

static
UINT16
VpUnitTo16(
    _In_ float Value)
{
    float Scaled = Value * VpUnit + 0.5f;

    if (!(Scaled > 0.0f))
        return 0;
    if (Scaled >= 65535.0f)
        return 0xFFFF;
    return (UINT16)Scaled;
}

static
UINT16
VpRead16(
    _In_ const BYTE* Data)
{
    UINT16 Value;

    memcpy(&Value, Data, sizeof(Value));
    return Value;
}

static
UINT32
VpRead32(
    _In_ const BYTE* Data)
{
    UINT32 Value;

    memcpy(&Value, Data, sizeof(Value));
    return Value;
}

static
VOID
VpWrite16(
    _Out_writes_bytes_(2) BYTE* Data,
    _In_ UINT16 Value)
{
    memcpy(Data, &Value, sizeof(Value));
}

static
VOID
VpWrite32(
    _Out_writes_bytes_(4) BYTE* Data,
    _In_ UINT32 Value)
{
    memcpy(Data, &Value, sizeof(Value));
}

/* 16 bit values of a 10 bit sample stored in the high bits of a word */
static
UINT16
VpFromHigh10(
    _In_ UINT16 Value)
{
    return (UINT16)(Value & 0xFFC0);
}

/* Reads one pixel of a format that stores every component of every pixel */
static
VOID
VpReadPixel(
    _In_ const VP_FRAME* Frame,
    _In_ const BYTE* Row,
    _In_ UINT X,
    _Out_writes_(4) UINT16* Out)
{
    UINT32 Word;

    Out[1] = VpChromaZero;
    Out[2] = VpChromaZero;
    Out[3] = VpOpaque;

    switch (Frame->Format->Pixel)
    {
        case VpPixelL8:
            Out[0] = VpFrom8(Row[X]);
            break;

        case VpPixelL16:
        case VpPixelD16:
            Out[0] = VpRead16(Row + X * 2);
            break;

        case VpPixelAYUV:
            Out[2] = VpFrom8(Row[X * 4 + 0]);
            Out[1] = VpFrom8(Row[X * 4 + 1]);
            Out[0] = VpFrom8(Row[X * 4 + 2]);
            Out[3] = VpFrom8(Row[X * 4 + 3]);
            break;

        case VpPixelY410:
            Word = VpRead32(Row + X * 4);
            Out[1] = VpFrom10(Word & 0x3FF);
            Out[0] = VpFrom10((Word >> 10) & 0x3FF);
            Out[2] = VpFrom10((Word >> 20) & 0x3FF);
            Out[3] = (UINT16)((Word >> 30) * 0x5500);
            break;

        case VpPixelY416:
            Out[1] = VpRead16(Row + X * 8 + 0);
            Out[0] = VpRead16(Row + X * 8 + 2);
            Out[2] = VpRead16(Row + X * 8 + 4);
            Out[3] = VpRead16(Row + X * 8 + 6);
            break;

        case VpPixelV410:
            Word = VpRead32(Row + X * 4);
            Out[1] = VpFrom10((Word >> 2) & 0x3FF);
            Out[0] = VpFrom10((Word >> 12) & 0x3FF);
            Out[2] = VpFrom10((Word >> 22) & 0x3FF);
            break;

        case VpPixelRGB8:
            if (Frame->Palette != nullptr && Row[X] < Frame->PaletteCount)
            {
                const MFARGB& Entry = Frame->Palette[Row[X]].ARGB;

                Out[0] = VpFrom8(Entry.rgbRed);
                Out[1] = VpFrom8(Entry.rgbGreen);
                Out[2] = VpFrom8(Entry.rgbBlue);
            }
            else
            {
                Out[0] = VpFrom8(Row[X]);
                Out[1] = Out[0];
                Out[2] = Out[0];
            }
            break;

        case VpPixelRGB555:
            Word = VpRead16(Row + X * 2);
            Out[0] = VpFrom5((Word >> 10) & 0x1F);
            Out[1] = VpFrom5((Word >> 5) & 0x1F);
            Out[2] = VpFrom5(Word & 0x1F);
            break;

        case VpPixelRGB565:
            Word = VpRead16(Row + X * 2);
            Out[0] = VpFrom5((Word >> 11) & 0x1F);
            Out[1] = VpFrom6((Word >> 5) & 0x3F);
            Out[2] = VpFrom5(Word & 0x1F);
            break;

        case VpPixelRGB24:
            Out[2] = VpFrom8(Row[X * 3 + 0]);
            Out[1] = VpFrom8(Row[X * 3 + 1]);
            Out[0] = VpFrom8(Row[X * 3 + 2]);
            break;

        case VpPixelRGB32:
        case VpPixelARGB32:
            Out[2] = VpFrom8(Row[X * 4 + 0]);
            Out[1] = VpFrom8(Row[X * 4 + 1]);
            Out[0] = VpFrom8(Row[X * 4 + 2]);
            if (Frame->Format->Pixel == VpPixelARGB32)
                Out[3] = VpFrom8(Row[X * 4 + 3]);
            break;

        case VpPixelABGR32:
            Out[0] = VpFrom8(Row[X * 4 + 0]);
            Out[1] = VpFrom8(Row[X * 4 + 1]);
            Out[2] = VpFrom8(Row[X * 4 + 2]);
            Out[3] = VpFrom8(Row[X * 4 + 3]);
            break;

        case VpPixelA2R10G10B10:
            Word = VpRead32(Row + X * 4);
            Out[0] = VpFrom10(Word & 0x3FF);
            Out[1] = VpFrom10((Word >> 10) & 0x3FF);
            Out[2] = VpFrom10((Word >> 20) & 0x3FF);
            Out[3] = (UINT16)((Word >> 30) * 0x5500);
            break;

        case VpPixelARGB64F:
            Out[0] = VpUnitTo16(VpHalfToFloat(VpRead16(Row + X * 8 + 0)));
            Out[1] = VpUnitTo16(VpHalfToFloat(VpRead16(Row + X * 8 + 2)));
            Out[2] = VpUnitTo16(VpHalfToFloat(VpRead16(Row + X * 8 + 4)));
            Out[3] = VpUnitTo16(VpHalfToFloat(VpRead16(Row + X * 8 + 6)));
            break;

        default:
            Out[0] = 0;
            break;
    }
}

static
BYTE
VpNearestPaletteIndex(
    _In_ const VP_FRAME* Frame,
    _In_reads_(3) const UINT* Rgb)
{
    UINT Best = 0;
    UINT BestDistance = MAXUINT;
    UINT Index;

    for (Index = 0; Index < Frame->PaletteCount && Index < 256; Index++)
    {
        const MFARGB& Entry = Frame->Palette[Index].ARGB;
        INT Red = (INT)Entry.rgbRed - (INT)Rgb[0];
        INT Green = (INT)Entry.rgbGreen - (INT)Rgb[1];
        INT Blue = (INT)Entry.rgbBlue - (INT)Rgb[2];
        UINT Distance = (UINT)(Red * Red + Green * Green + Blue * Blue);

        if (Distance < BestDistance)
        {
            BestDistance = Distance;
            Best = Index;
        }
    }

    return (BYTE)Best;
}

/* Writes one pixel of a format that stores every component of every pixel */
static
VOID
VpWritePixel(
    _In_ const VP_FRAME* Frame,
    _Inout_ BYTE* Row,
    _In_ UINT X,
    _In_reads_(4) const UINT16* In)
{
    UINT Rgb[3];

    switch (Frame->Format->Pixel)
    {
        case VpPixelL8:
            Row[X] = (BYTE)VpTo8(In[0]);
            break;

        case VpPixelL16:
        case VpPixelD16:
            VpWrite16(Row + X * 2, In[0]);
            break;

        case VpPixelAYUV:
            Row[X * 4 + 0] = (BYTE)VpTo8(In[2]);
            Row[X * 4 + 1] = (BYTE)VpTo8(In[1]);
            Row[X * 4 + 2] = (BYTE)VpTo8(In[0]);
            Row[X * 4 + 3] = (BYTE)VpTo8(In[3]);
            break;

        case VpPixelY410:
            VpWrite32(Row + X * 4, VpToBits(In[1], 10) | (VpToBits(In[0], 10) << 10) | (VpToBits(In[2], 10) << 20) |
                                   (VpToBits(In[3], 2) << 30));
            break;

        case VpPixelY416:
            VpWrite16(Row + X * 8 + 0, In[1]);
            VpWrite16(Row + X * 8 + 2, In[0]);
            VpWrite16(Row + X * 8 + 4, In[2]);
            VpWrite16(Row + X * 8 + 6, In[3]);
            break;

        case VpPixelV410:
            VpWrite32(Row + X * 4, (VpToBits(In[1], 10) << 2) | (VpToBits(In[0], 10) << 12) | (VpToBits(In[2], 10) << 22));
            break;

        case VpPixelRGB8:
            Rgb[0] = VpTo8(In[0]);
            Rgb[1] = VpTo8(In[1]);
            Rgb[2] = VpTo8(In[2]);
            if (Frame->Palette != nullptr && Frame->PaletteCount != 0)
                Row[X] = VpNearestPaletteIndex(Frame, Rgb);
            else
                Row[X] = (BYTE)((Rgb[0] * 77 + Rgb[1] * 150 + Rgb[2] * 29) >> 8);
            break;

        case VpPixelRGB555:
            VpWrite16(Row + X * 2, (UINT16)((VpTruncate(In[0], 5) << 10) | (VpTruncate(In[1], 5) << 5) | VpTruncate(In[2], 5)));
            break;

        case VpPixelRGB565:
            VpWrite16(Row + X * 2, (UINT16)((VpTruncate(In[0], 5) << 11) | (VpTruncate(In[1], 5) << 6) | VpTruncate(In[2], 5)));
            break;

        case VpPixelRGB24:
            Row[X * 3 + 0] = (BYTE)VpTo8(In[2]);
            Row[X * 3 + 1] = (BYTE)VpTo8(In[1]);
            Row[X * 3 + 2] = (BYTE)VpTo8(In[0]);
            break;

        case VpPixelRGB32:
        case VpPixelARGB32:
            Row[X * 4 + 0] = (BYTE)VpTo8(In[2]);
            Row[X * 4 + 1] = (BYTE)VpTo8(In[1]);
            Row[X * 4 + 2] = (BYTE)VpTo8(In[0]);
            Row[X * 4 + 3] = (BYTE)VpTo8(In[3]);
            break;

        case VpPixelABGR32:
            Row[X * 4 + 0] = (BYTE)VpTo8(In[0]);
            Row[X * 4 + 1] = (BYTE)VpTo8(In[1]);
            Row[X * 4 + 2] = (BYTE)VpTo8(In[2]);
            Row[X * 4 + 3] = (BYTE)VpTo8(In[3]);
            break;

        case VpPixelA2R10G10B10:
            VpWrite32(Row + X * 4, VpToBits(In[0], 10) | (VpToBits(In[1], 10) << 10) | (VpToBits(In[2], 10) << 20) |
                                   (VpToBits(In[3], 2) << 30));
            break;

        case VpPixelARGB64F:
            VpWrite16(Row + X * 8 + 0, VpFloatToHalf(In[0] / VpUnit));
            VpWrite16(Row + X * 8 + 2, VpFloatToHalf(In[1] / VpUnit));
            VpWrite16(Row + X * 8 + 4, VpFloatToHalf(In[2] / VpUnit));
            VpWrite16(Row + X * 8 + 6, VpFloatToHalf(In[3] / VpUnit));
            break;

        default:
            break;
    }
}

/* Filter taps that map one axis of Source samples onto Dest samples */
struct VP_TAPS
{
    std::vector<UINT> First;
    std::vector<UINT> Count;
    std::vector<float> Weights;
    UINT Stride = 0;
};

/*
 * Tent filter taps from SourceStart..SourceStart+SourceLength onto Length outputs. The tent
 * widens with the downscale factor so shrinking averages instead of skipping samples.
 */
static
VOID
VpBuildTaps(
    _In_ double SourceStart,
    _In_ double SourceLength,
    _In_ UINT SourceLimit,
    _In_ UINT Length,
    _Out_ VP_TAPS* Taps)
{
    double Scale = SourceLength / Length;
    double Radius = std::max(1.0, Scale);
    UINT Index;

    Taps->Stride = (UINT)ceil(Radius * 2) + 2;
    Taps->First.assign(Length, 0);
    Taps->Count.assign(Length, 0);
    Taps->Weights.assign((SIZE_T)Length * Taps->Stride, 0.0f);

    for (Index = 0; Index < Length; Index++)
    {
        double Center = SourceStart + (Index + 0.5) * Scale - 0.5;
        INT Low = (INT)floor(Center - Radius) + 1;
        INT High = (INT)ceil(Center + Radius) - 1;
        double Total = 0;
        float* Weights = &Taps->Weights[(SIZE_T)Index * Taps->Stride];
        INT First;
        INT Last;
        INT Tap;

        First = std::max(Low, 0);
        Last = std::min(High, (INT)SourceLimit - 1);
        if (Last < First)
        {
            First = std::min(std::max((INT)floor(Center + 0.5), 0), (INT)SourceLimit - 1);
            Last = First;
        }
        if ((UINT)(Last - First + 1) > Taps->Stride)
            Last = First + (INT)Taps->Stride - 1;

        for (Tap = First; Tap <= Last; Tap++)
        {
            double Weight = 1.0 - fabs(Tap - Center) / Radius;

            if (Weight < 0)
                Weight = 0;
            Weights[Tap - First] = (float)Weight;
            Total += Weight;
        }

        /* Samples clamped at the edges keep the weight that fell outside */
        if (Total <= 0)
        {
            Weights[0] = 1.0f;
            Total = 1.0;
        }
        for (Tap = First; Tap <= Last; Tap++)
            Weights[Tap - First] = (float)(Weights[Tap - First] / Total);

        Taps->First[Index] = (UINT)First;
        Taps->Count[Index] = (UINT)(Last - First + 1);
    }
}

/* Scales a SourceWidth x SourceHeight region of Source into a DestWidth x DestHeight region of Dest */
static
VOID
VpResamplePlane(
    _In_ const UINT16* Source,
    _In_ UINT SourcePitch,
    _In_ UINT SourceWidth,
    _In_ UINT SourceHeight,
    _In_ const VP_TAPS* Horizontal,
    _In_ const VP_TAPS* Vertical,
    _Out_ UINT16* Dest,
    _In_ UINT DestPitch,
    _In_ UINT DestWidth,
    _In_ UINT DestHeight,
    _Inout_ std::vector<float>& Scratch)
{
    UINT Row;
    UINT Column;
    UINT Tap;

    Scratch.resize((SIZE_T)DestWidth * SourceHeight);

    for (Row = 0; Row < SourceHeight; Row++)
    {
        const UINT16* Line = Source + (SIZE_T)Row * SourcePitch;
        float* Out = &Scratch[(SIZE_T)Row * DestWidth];

        for (Column = 0; Column < DestWidth; Column++)
        {
            const float* Weights = &Horizontal->Weights[(SIZE_T)Column * Horizontal->Stride];
            const UINT16* Samples = Line + Horizontal->First[Column];
            float Sum = 0;

            for (Tap = 0; Tap < Horizontal->Count[Column]; Tap++)
                Sum += Weights[Tap] * Samples[Tap];
            Out[Column] = Sum;
        }
    }

    for (Row = 0; Row < DestHeight; Row++)
    {
        const float* Weights = &Vertical->Weights[(SIZE_T)Row * Vertical->Stride];
        UINT16* Out = Dest + (SIZE_T)Row * DestPitch;
        UINT First = Vertical->First[Row];
        UINT Count = Vertical->Count[Row];

        for (Column = 0; Column < DestWidth; Column++)
        {
            float Sum = 0;

            for (Tap = 0; Tap < Count; Tap++)
                Sum += Weights[Tap] * Scratch[(SIZE_T)(First + Tap) * DestWidth + Column];

            Sum += 0.5f;
            Out[Column] = (Sum <= 0) ? 0 : (Sum >= 65535.0f) ? 0xFFFF : (UINT16)Sum;
        }
    }

    UNREFERENCED_PARAMETER(SourceWidth);
}

/* Brings a subsampled chroma plane up to the full picture size */
static
VOID
VpUpsampleChroma(
    _In_ const std::vector<UINT16>& Chroma,
    _In_ UINT ChromaWidth,
    _In_ UINT ChromaHeight,
    _Inout_ VP_PICTURE* Picture,
    _In_ UINT Plane,
    _Inout_ std::vector<float>& Scratch)
{
    VP_TAPS Horizontal;
    VP_TAPS Vertical;

    if (ChromaWidth == Picture->Width && ChromaHeight == Picture->Height)
    {
        Picture->Planes[Plane] = Chroma;
        return;
    }

    VpBuildTaps(0, ChromaWidth, ChromaWidth, Picture->Width, &Horizontal);
    VpBuildTaps(0, ChromaHeight, ChromaHeight, Picture->Height, &Vertical);
    VpResamplePlane(Chroma.data(), ChromaWidth, ChromaWidth, ChromaHeight, &Horizontal, &Vertical,
                    Picture->Planes[Plane].data(), Picture->Width, Picture->Width, Picture->Height, Scratch);
}

HRESULT
VpUnpackFrame(
    _In_ const VP_FRAME* Frame,
    _Out_ VP_PICTURE* Picture)
{
    const VP_FORMAT* Format = Frame->Format;
    UINT Width = Frame->Width;
    UINT Height = Frame->Height;
    UINT ChromaWidth = Width >> Format->ShiftX;
    UINT ChromaHeight = Height >> Format->ShiftY;
    std::vector<UINT16> Cb;
    std::vector<UINT16> Cr;
    std::vector<float> Scratch;
    BOOLEAN IsSubsampled = FALSE;
    UINT Row;
    UINT Column;

    if (!Picture->Allocate(Width, Height, Format->IsRgb))
        return E_OUTOFMEMORY;

    std::fill(Picture->Planes[3].begin(), Picture->Planes[3].end(), VpOpaque);

    switch (Format->Pixel)
    {
        case VpPixelI420:
        case VpPixelYV12:
        case VpPixelI422:
        case VpPixelI444:
        case VpPixelNV12:
        case VpPixelNV21:
        case VpPixelNV11:
        case VpPixelP208:
        case VpPixelP010:
        case VpPixelP016:
        case VpPixelYUY2:
        case VpPixelUYVY:
        case VpPixelYVYU:
        case VpPixelY210:
        case VpPixelY216:
        case VpPixelY41P:
            IsSubsampled = TRUE;
            Cb.resize((SIZE_T)ChromaWidth * ChromaHeight);
            Cr.resize(Cb.size());
            break;

        default:
            break;
    }

    for (Row = 0; Row < Height; Row++)
    {
        const BYTE* Line = Frame->Planes.Data[0] + (LONG_PTR)Row * Frame->Planes.Pitch[0];
        UINT16* Y = &Picture->Planes[0][(SIZE_T)Row * Width];
        UINT ChromaRow = Row >> Format->ShiftY;
        BOOLEAN HasChroma = ((Row & ((1u << Format->ShiftY) - 1)) == 0);
        UINT16* OutCb = IsSubsampled ? &Cb[(SIZE_T)ChromaRow * ChromaWidth] : nullptr;
        UINT16* OutCr = IsSubsampled ? &Cr[(SIZE_T)ChromaRow * ChromaWidth] : nullptr;

        switch (Format->Pixel)
        {
            case VpPixelI420:
            case VpPixelYV12:
            case VpPixelI422:
            case VpPixelI444:
            {
                const BYTE* LineCb = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                const BYTE* LineCr = Frame->Planes.Data[2] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[2];

                for (Column = 0; Column < Width; Column++)
                    Y[Column] = VpFrom8(Line[Column]);
                if (HasChroma)
                {
                    for (Column = 0; Column < ChromaWidth; Column++)
                    {
                        OutCb[Column] = VpFrom8(LineCb[Column]);
                        OutCr[Column] = VpFrom8(LineCr[Column]);
                    }
                }
                break;
            }

            case VpPixelNV12:
            case VpPixelNV21:
            case VpPixelNV11:
            case VpPixelP208:
            {
                const BYTE* LineC = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                UINT First = (Format->Pixel == VpPixelNV21) ? 1 : 0;

                for (Column = 0; Column < Width; Column++)
                    Y[Column] = VpFrom8(Line[Column]);
                if (HasChroma)
                {
                    for (Column = 0; Column < ChromaWidth; Column++)
                    {
                        OutCb[Column] = VpFrom8(LineC[Column * 2 + First]);
                        OutCr[Column] = VpFrom8(LineC[Column * 2 + (First ^ 1)]);
                    }
                }
                break;
            }

            case VpPixelP010:
            case VpPixelP016:
            {
                const BYTE* LineC = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                BOOLEAN Is10 = (Format->Pixel == VpPixelP010);

                for (Column = 0; Column < Width; Column++)
                {
                    UINT16 Value = VpRead16(Line + Column * 2);

                    Y[Column] = Is10 ? VpFromHigh10(Value) : Value;
                }
                if (HasChroma)
                {
                    for (Column = 0; Column < ChromaWidth; Column++)
                    {
                        UINT16 ValueCb = VpRead16(LineC + Column * 4);
                        UINT16 ValueCr = VpRead16(LineC + Column * 4 + 2);

                        OutCb[Column] = Is10 ? VpFromHigh10(ValueCb) : ValueCb;
                        OutCr[Column] = Is10 ? VpFromHigh10(ValueCr) : ValueCr;
                    }
                }
                break;
            }

            case VpPixelYUY2:
            case VpPixelUYVY:
            case VpPixelYVYU:
            {
                /* Byte positions of Y0, Cb, Y1 and Cr in each four byte pair of pixels */
                static const UINT8 Yuy2[4] = { 0, 1, 2, 3 };
                static const UINT8 Uyvy[4] = { 1, 0, 3, 2 };
                static const UINT8 Yvyu[4] = { 0, 3, 2, 1 };
                const UINT8* Order = (Format->Pixel == VpPixelYUY2) ? Yuy2 : (Format->Pixel == VpPixelUYVY) ? Uyvy : Yvyu;

                for (Column = 0; Column < ChromaWidth; Column++)
                {
                    const BYTE* Pair = Line + Column * 4;

                    Y[Column * 2] = VpFrom8(Pair[Order[0]]);
                    Y[Column * 2 + 1] = VpFrom8(Pair[Order[2]]);
                    OutCb[Column] = VpFrom8(Pair[Order[1]]);
                    OutCr[Column] = VpFrom8(Pair[Order[3]]);
                }
                break;
            }

            case VpPixelY210:
            case VpPixelY216:
            {
                BOOLEAN Is10 = (Format->Pixel == VpPixelY210);

                for (Column = 0; Column < ChromaWidth; Column++)
                {
                    const BYTE* Pair = Line + Column * 8;
                    UINT16 Values[4];
                    UINT Index;

                    for (Index = 0; Index < 4; Index++)
                    {
                        Values[Index] = VpRead16(Pair + Index * 2);
                        if (Is10)
                            Values[Index] = VpFromHigh10(Values[Index]);
                    }

                    Y[Column * 2] = Values[0];
                    OutCb[Column] = Values[1];
                    Y[Column * 2 + 1] = Values[2];
                    OutCr[Column] = Values[3];
                }
                break;
            }

            case VpPixelY41P:
            {
                /* Eight pixels in twelve bytes: U0 Y0 V0 Y1 U4 Y2 V4 Y3 Y4 Y5 Y6 Y7 */
                static const UINT8 LumaBytes[8] = { 1, 3, 5, 7, 8, 9, 10, 11 };

                for (Column = 0; Column < Width / 8; Column++)
                {
                    const BYTE* Block = Line + Column * 12;
                    UINT Index;

                    for (Index = 0; Index < 8; Index++)
                        Y[Column * 8 + Index] = VpFrom8(Block[LumaBytes[Index]]);
                    OutCb[Column * 2] = VpFrom8(Block[0]);
                    OutCr[Column * 2] = VpFrom8(Block[2]);
                    OutCb[Column * 2 + 1] = VpFrom8(Block[4]);
                    OutCr[Column * 2 + 1] = VpFrom8(Block[6]);
                }
                break;
            }

            default:
            {
                UINT16 Pixel[4];
                SIZE_T Offset = (SIZE_T)Row * Width;

                for (Column = 0; Column < Width; Column++)
                {
                    VpReadPixel(Frame, Line, Column, Pixel);
                    Picture->Planes[0][Offset + Column] = Pixel[0];
                    Picture->Planes[1][Offset + Column] = Pixel[1];
                    Picture->Planes[2][Offset + Column] = Pixel[2];
                    Picture->Planes[3][Offset + Column] = Pixel[3];
                }
                break;
            }
        }
    }

    if (IsSubsampled)
    {
        VpUpsampleChroma(Cb, ChromaWidth, ChromaHeight, Picture, 1, Scratch);
        VpUpsampleChroma(Cr, ChromaWidth, ChromaHeight, Picture, 2, Scratch);
    }

    return S_OK;
}

/* Averages a full size chroma plane down to the subsampled size */
static
VOID
VpDownsampleChroma(
    _In_ const VP_PICTURE* Picture,
    _In_ UINT Plane,
    _In_ UINT ShiftX,
    _In_ UINT ShiftY,
    _Out_ std::vector<UINT16>& Chroma)
{
    UINT ChromaWidth = Picture->Width >> ShiftX;
    UINT ChromaHeight = Picture->Height >> ShiftY;
    UINT BlockWidth = 1u << ShiftX;
    UINT BlockHeight = 1u << ShiftY;
    UINT Row;
    UINT Column;

    Chroma.resize((SIZE_T)ChromaWidth * ChromaHeight);
    for (Row = 0; Row < ChromaHeight; Row++)
    {
        for (Column = 0; Column < ChromaWidth; Column++)
        {
            UINT Sum = 0;
            UINT InnerRow;
            UINT InnerColumn;

            for (InnerRow = 0; InnerRow < BlockHeight; InnerRow++)
            {
                const UINT16* Line = &Picture->Planes[Plane][(SIZE_T)(Row * BlockHeight + InnerRow) * Picture->Width];

                for (InnerColumn = 0; InnerColumn < BlockWidth; InnerColumn++)
                    Sum += Line[Column * BlockWidth + InnerColumn];
            }

            Chroma[(SIZE_T)Row * ChromaWidth + Column] = (UINT16)((Sum + BlockWidth * BlockHeight / 2) / (BlockWidth * BlockHeight));
        }
    }
}

HRESULT
VpPackFrame(
    _In_ const VP_PICTURE* Picture,
    _In_ const VP_FRAME* Frame,
    _In_opt_ const RECT* Region)
{
    const VP_FORMAT* Format = Frame->Format;
    UINT Width = Frame->Width;
    UINT Height = Frame->Height;
    UINT ChromaWidth = Width >> Format->ShiftX;
    std::vector<UINT16> Cb;
    std::vector<UINT16> Cr;
    UINT Row;
    UINT Column;

    UINT BlockWidth = (Format->Pixel == VpPixelY41P) ? 8 : (1u << Format->ShiftX);
    UINT BlockHeight = 1u << Format->ShiftY;
    UINT Left = 0;
    UINT Top = 0;
    UINT Right = Width;
    UINT Bottom = Height;
    UINT ChromaLeft;
    UINT ChromaRight;

    if (Picture->Width != Width || Picture->Height != Height)
        return E_UNEXPECTED;

    /* Only the region is written, widened to whole chroma blocks */
    if (Region != nullptr)
    {
        Left = (UINT)std::max<LONG>(Region->left, 0) / BlockWidth * BlockWidth;
        Top = (UINT)std::max<LONG>(Region->top, 0) / BlockHeight * BlockHeight;
        Right = std::min<UINT>((UINT)std::max<LONG>(Region->right, 0) + BlockWidth - 1, Width) / BlockWidth * BlockWidth;
        Bottom = std::min<UINT>((UINT)std::max<LONG>(Region->bottom, 0) + BlockHeight - 1, Height) / BlockHeight * BlockHeight;
    }

    ChromaLeft = Left >> Format->ShiftX;
    ChromaRight = Right >> Format->ShiftX;

    if (Format->ShiftX != 0 || Format->ShiftY != 0)
    {
        VpDownsampleChroma(Picture, 1, Format->ShiftX, Format->ShiftY, Cb);
        VpDownsampleChroma(Picture, 2, Format->ShiftX, Format->ShiftY, Cr);
    }

    for (Row = Top; Row < Bottom; Row++)
    {
        BYTE* Line = Frame->Planes.Data[0] + (LONG_PTR)Row * Frame->Planes.Pitch[0];
        const UINT16* Y = &Picture->Planes[0][(SIZE_T)Row * Width];
        UINT ChromaRow = Row >> Format->ShiftY;
        BOOLEAN HasChroma = ((Row & ((1u << Format->ShiftY) - 1)) == 0);
        const UINT16* InCb = Cb.empty() ? nullptr : &Cb[(SIZE_T)ChromaRow * ChromaWidth];
        const UINT16* InCr = Cr.empty() ? nullptr : &Cr[(SIZE_T)ChromaRow * ChromaWidth];

        switch (Format->Pixel)
        {
            case VpPixelI420:
            case VpPixelYV12:
            case VpPixelI422:
            case VpPixelI444:
            {
                BYTE* LineCb = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                BYTE* LineCr = Frame->Planes.Data[2] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[2];
                const UINT16* FullCb = &Picture->Planes[1][(SIZE_T)Row * Width];
                const UINT16* FullCr = &Picture->Planes[2][(SIZE_T)Row * Width];

                for (Column = Left; Column < Right; Column++)
                    Line[Column] = (BYTE)VpTo8(Y[Column]);
                if (HasChroma)
                {
                    for (Column = ChromaLeft; Column < ChromaRight; Column++)
                    {
                        LineCb[Column] = (BYTE)VpTo8(InCb != nullptr ? InCb[Column] : FullCb[Column]);
                        LineCr[Column] = (BYTE)VpTo8(InCr != nullptr ? InCr[Column] : FullCr[Column]);
                    }
                }
                break;
            }

            case VpPixelNV12:
            case VpPixelNV21:
            case VpPixelNV11:
            case VpPixelP208:
            {
                BYTE* LineC = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                UINT First = (Format->Pixel == VpPixelNV21) ? 1 : 0;

                for (Column = Left; Column < Right; Column++)
                    Line[Column] = (BYTE)VpTo8(Y[Column]);
                if (HasChroma)
                {
                    for (Column = ChromaLeft; Column < ChromaRight; Column++)
                    {
                        LineC[Column * 2 + First] = (BYTE)VpTo8(InCb[Column]);
                        LineC[Column * 2 + (First ^ 1)] = (BYTE)VpTo8(InCr[Column]);
                    }
                }
                break;
            }

            case VpPixelP010:
            case VpPixelP016:
            {
                BYTE* LineC = Frame->Planes.Data[1] + (LONG_PTR)ChromaRow * Frame->Planes.Pitch[1];
                UINT16 Mask = (Format->Pixel == VpPixelP010) ? 0xFFC0 : 0xFFFF;

                for (Column = Left; Column < Right; Column++)
                {
                    UINT16 Value = (Mask == 0xFFFF) ? Y[Column] : (UINT16)(VpToBits(Y[Column], 10) << 6);

                    VpWrite16(Line + Column * 2, Value);
                }
                if (HasChroma)
                {
                    for (Column = ChromaLeft; Column < ChromaRight; Column++)
                    {
                        UINT16 ValueCb = (Mask == 0xFFFF) ? InCb[Column] : (UINT16)(VpToBits(InCb[Column], 10) << 6);
                        UINT16 ValueCr = (Mask == 0xFFFF) ? InCr[Column] : (UINT16)(VpToBits(InCr[Column], 10) << 6);

                        VpWrite16(LineC + Column * 4, ValueCb);
                        VpWrite16(LineC + Column * 4 + 2, ValueCr);
                    }
                }
                break;
            }

            case VpPixelYUY2:
            case VpPixelUYVY:
            case VpPixelYVYU:
            {
                static const UINT8 Yuy2[4] = { 0, 1, 2, 3 };
                static const UINT8 Uyvy[4] = { 1, 0, 3, 2 };
                static const UINT8 Yvyu[4] = { 0, 3, 2, 1 };
                const UINT8* Order = (Format->Pixel == VpPixelYUY2) ? Yuy2 : (Format->Pixel == VpPixelUYVY) ? Uyvy : Yvyu;

                for (Column = ChromaLeft; Column < ChromaRight; Column++)
                {
                    BYTE* Pair = Line + Column * 4;

                    Pair[Order[0]] = (BYTE)VpTo8(Y[Column * 2]);
                    Pair[Order[2]] = (BYTE)VpTo8(Y[Column * 2 + 1]);
                    Pair[Order[1]] = (BYTE)VpTo8(InCb[Column]);
                    Pair[Order[3]] = (BYTE)VpTo8(InCr[Column]);
                }
                break;
            }

            case VpPixelY210:
            case VpPixelY216:
            {
                BOOLEAN Is10 = (Format->Pixel == VpPixelY210);

                for (Column = ChromaLeft; Column < ChromaRight; Column++)
                {
                    BYTE* Pair = Line + Column * 8;
                    UINT16 Values[4] = { Y[Column * 2], InCb[Column], Y[Column * 2 + 1], InCr[Column] };
                    UINT Index;

                    for (Index = 0; Index < 4; Index++)
                        VpWrite16(Pair + Index * 2, Is10 ? (UINT16)(VpToBits(Values[Index], 10) << 6) : Values[Index]);
                }
                break;
            }

            case VpPixelY41P:
            {
                static const UINT8 LumaBytes[8] = { 1, 3, 5, 7, 8, 9, 10, 11 };

                for (Column = Left / 8; Column < Right / 8; Column++)
                {
                    BYTE* Block = Line + Column * 12;
                    UINT Index;

                    for (Index = 0; Index < 8; Index++)
                        Block[LumaBytes[Index]] = (BYTE)VpTo8(Y[Column * 8 + Index]);
                    Block[0] = (BYTE)VpTo8(InCb[Column * 2]);
                    Block[2] = (BYTE)VpTo8(InCr[Column * 2]);
                    Block[4] = (BYTE)VpTo8(InCb[Column * 2 + 1]);
                    Block[6] = (BYTE)VpTo8(InCr[Column * 2 + 1]);
                }
                break;
            }

            default:
            {
                SIZE_T Offset = (SIZE_T)Row * Width;
                UINT16 Pixel[4];

                for (Column = Left; Column < Right; Column++)
                {
                    Pixel[0] = Picture->Planes[0][Offset + Column];
                    Pixel[1] = Picture->Planes[1][Offset + Column];
                    Pixel[2] = Picture->Planes[2][Offset + Column];
                    Pixel[3] = Picture->Planes[3][Offset + Column];
                    VpWritePixel(Frame, Line, Column, Pixel);
                }
                break;
            }
        }
    }

    return S_OK;
}

/* Luma weights of the YUV matrices */
static
VOID
VpGetMatrixWeights(
    _In_ MFVideoTransferMatrix Matrix,
    _Out_ float* Kr,
    _Out_ float* Kb)
{
    switch (Matrix)
    {
        case MFVideoTransferMatrix_BT709:
            *Kr = 0.2126f;
            *Kb = 0.0722f;
            break;

        case MFVideoTransferMatrix_SMPTE240M:
            *Kr = 0.212f;
            *Kb = 0.087f;
            break;

        case MFVideoTransferMatrix_BT2020_10:
        case MFVideoTransferMatrix_BT2020_12:
            *Kr = 0.2627f;
            *Kb = 0.0593f;
            break;

        default:
            *Kr = 0.299f;
            *Kb = 0.114f;
            break;
    }
}

VOID
VpConvertPicture(
    _Inout_ VP_PICTURE* Picture,
    _In_ BOOLEAN ToRgb,
    _In_ const VP_COLOR* Yuv)
{
    SIZE_T Count = (SIZE_T)Picture->Width * Picture->Height;
    float LumaOffset = Yuv->IsFullRange ? 0.0f : 16.0f / 255.0f;
    float LumaRange = Yuv->IsFullRange ? 1.0f : 219.0f / 255.0f;
    float ChromaRange = Yuv->IsFullRange ? 1.0f : 224.0f / 255.0f;
    float Kr;
    float Kb;
    float Kg;
    SIZE_T Index;

    if (Picture->IsRgb == ToRgb)
        return;

    VpGetMatrixWeights(Yuv->Matrix, &Kr, &Kb);
    Kg = 1.0f - Kr - Kb;

    for (Index = 0; Index < Count; Index++)
    {
        float First = Picture->Planes[0][Index] / VpUnit;
        float Second = Picture->Planes[1][Index] / VpUnit;
        float Third = Picture->Planes[2][Index] / VpUnit;

        if (ToRgb)
        {
            float Luma = (First - LumaOffset) / LumaRange;
            float Pb = (Second - 128.0f / 255.0f) / ChromaRange;
            float Pr = (Third - 128.0f / 255.0f) / ChromaRange;
            float Red = Luma + 2.0f * (1.0f - Kr) * Pr;
            float Blue = Luma + 2.0f * (1.0f - Kb) * Pb;
            float Green = (Luma - Kr * Red - Kb * Blue) / Kg;

            Picture->Planes[0][Index] = VpUnitTo16(Red);
            Picture->Planes[1][Index] = VpUnitTo16(Green);
            Picture->Planes[2][Index] = VpUnitTo16(Blue);
        }
        else
        {
            float Luma = Kr * First + Kg * Second + Kb * Third;
            float Pb = (Third - Luma) / (2.0f * (1.0f - Kb));
            float Pr = (First - Luma) / (2.0f * (1.0f - Kr));

            Picture->Planes[0][Index] = VpUnitTo16(Luma * LumaRange + LumaOffset);
            Picture->Planes[1][Index] = VpUnitTo16(Pb * ChromaRange + 128.0f / 255.0f);
            Picture->Planes[2][Index] = VpUnitTo16(Pr * ChromaRange + 128.0f / 255.0f);
        }
    }

    Picture->IsRgb = ToRgb;
}

/* The border color in the components of the output picture */
static
VOID
VpBorderComponents(
    _In_ const MFARGB* Border,
    _In_ BOOLEAN IsRgb,
    _In_ const VP_COLOR* Yuv,
    _Out_writes_(4) UINT16* Components)
{
    VP_PICTURE Pixel;

    Pixel.Allocate(1, 1, TRUE);
    Pixel.Planes[0][0] = VpFrom8(Border->rgbRed);
    Pixel.Planes[1][0] = VpFrom8(Border->rgbGreen);
    Pixel.Planes[2][0] = VpFrom8(Border->rgbBlue);
    Pixel.Planes[3][0] = VpFrom8(Border->rgbAlpha);
    VpConvertPicture(&Pixel, IsRgb, Yuv);

    Components[0] = Pixel.Planes[0][0];
    Components[1] = Pixel.Planes[1][0];
    Components[2] = Pixel.Planes[2][0];
    Components[3] = Pixel.Planes[3][0];
}

/* Copies a region of Source into a new picture, rotated clockwise and mirrored */
static
VOID
VpOrientRegion(
    _In_ const VP_PICTURE* Source,
    _In_ const RECT* Region,
    _In_ UINT Rotation,
    _In_ BOOLEAN MirrorX,
    _In_ BOOLEAN MirrorY,
    _Out_ VP_PICTURE* Oriented)
{
    UINT RegionWidth = (UINT)(Region->right - Region->left);
    UINT RegionHeight = (UINT)(Region->bottom - Region->top);
    BOOLEAN IsSideways = (Rotation == 90 || Rotation == 270);
    UINT Width = IsSideways ? RegionHeight : RegionWidth;
    UINT Height = IsSideways ? RegionWidth : RegionHeight;
    UINT Row;
    UINT Column;
    UINT Plane;

    Oriented->Allocate(Width, Height, Source->IsRgb);
    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column < Width; Column++)
        {
            UINT X;
            UINT Y;

            /* Undo the rotation to find the region pixel that lands here */
            switch (Rotation)
            {
                case 90:
                    X = Row;
                    Y = RegionHeight - 1 - Column;
                    break;

                case 180:
                    X = RegionWidth - 1 - Column;
                    Y = RegionHeight - 1 - Row;
                    break;

                case 270:
                    X = RegionWidth - 1 - Row;
                    Y = Column;
                    break;

                default:
                    X = Column;
                    Y = Row;
                    break;
            }

            if (MirrorX)
                X = RegionWidth - 1 - X;
            if (MirrorY)
                Y = RegionHeight - 1 - Y;

            for (Plane = 0; Plane < 4; Plane++)
            {
                Oriented->Planes[Plane][(SIZE_T)Row * Width + Column] =
                    Source->Planes[Plane][(SIZE_T)(Region->top + Y) * Source->Width + Region->left + X];
            }
        }
    }
}

/* Scales a whole picture to a new size */
static
VOID
VpScalePicture(
    _In_ const VP_PICTURE* Source,
    _In_ UINT Width,
    _In_ UINT Height,
    _Out_ VP_PICTURE* Scaled)
{
    std::vector<float> Scratch;
    VP_TAPS Horizontal;
    VP_TAPS Vertical;
    UINT Plane;

    Scaled->Allocate(Width, Height, Source->IsRgb);
    VpBuildTaps(0, Source->Width, Source->Width, Width, &Horizontal);
    VpBuildTaps(0, Source->Height, Source->Height, Height, &Vertical);
    for (Plane = 0; Plane < 4; Plane++)
    {
        VpResamplePlane(Source->Planes[Plane].data(), Source->Width, Source->Width, Source->Height, &Horizontal, &Vertical,
                        Scaled->Planes[Plane].data(), Width, Width, Height, Scratch);
    }
}

VOID
VpComposePicture(
    _In_ const VP_PICTURE* Source,
    _In_ const VP_BLIT* Blit,
    _In_ const VP_COLOR* OutputYuv,
    _Inout_ VP_PICTURE* Output)
{
    RECT Region = Blit->Source;
    RECT Dest = Blit->Dest;
    RECT Visible;
    VP_PICTURE Constricted;
    VP_PICTURE Oriented;
    std::vector<float> Scratch;
    VP_TAPS Horizontal;
    VP_TAPS Vertical;
    UINT16 Border[4];
    const VP_PICTURE* Current = Source;
    double ScaleX;
    double ScaleY;
    UINT Plane;

    if (Blit->FillBorder)
    {
        VpBorderComponents(&Blit->Border, Output->IsRgb, OutputYuv, Border);
        for (Plane = 0; Plane < 4; Plane++)
            std::fill(Output->Planes[Plane].begin(), Output->Planes[Plane].end(), Border[Plane]);
    }

    Region.left = std::max<LONG>(Region.left, 0);
    Region.top = std::max<LONG>(Region.top, 0);
    Region.right = std::min<LONG>(Region.right, (LONG)Source->Width);
    Region.bottom = std::min<LONG>(Region.bottom, (LONG)Source->Height);
    if (Region.right <= Region.left || Region.bottom <= Region.top || Dest.right <= Dest.left || Dest.bottom <= Dest.top)
        return;

    if (Blit->Constriction.cx > 0 && Blit->Constriction.cy > 0 &&
        (Blit->Constriction.cx < Region.right - Region.left || Blit->Constriction.cy < Region.bottom - Region.top))
    {
        VP_PICTURE Cropped;

        VpOrientRegion(Source, &Region, 0, FALSE, FALSE, &Cropped);
        VpScalePicture(&Cropped, (UINT)Blit->Constriction.cx, (UINT)Blit->Constriction.cy, &Constricted);
        Current = &Constricted;
        Region = { 0, 0, Blit->Constriction.cx, Blit->Constriction.cy };
    }

    VpOrientRegion(Current, &Region, Blit->Rotation, Blit->MirrorX, Blit->MirrorY, &Oriented);

    /* Only the part of the destination inside the frame is drawn */
    Visible.left = std::max<LONG>(Dest.left, 0);
    Visible.top = std::max<LONG>(Dest.top, 0);
    Visible.right = std::min<LONG>(Dest.right, (LONG)Output->Width);
    Visible.bottom = std::min<LONG>(Dest.bottom, (LONG)Output->Height);
    if (Visible.right <= Visible.left || Visible.bottom <= Visible.top)
        return;

    ScaleX = (double)Oriented.Width / (Dest.right - Dest.left);
    ScaleY = (double)Oriented.Height / (Dest.bottom - Dest.top);
    VpBuildTaps((Visible.left - Dest.left) * ScaleX, (Visible.right - Visible.left) * ScaleX, Oriented.Width,
                (UINT)(Visible.right - Visible.left), &Horizontal);
    VpBuildTaps((Visible.top - Dest.top) * ScaleY, (Visible.bottom - Visible.top) * ScaleY, Oriented.Height,
                (UINT)(Visible.bottom - Visible.top), &Vertical);

    for (Plane = 0; Plane < 4; Plane++)
    {
        UINT16* Target = &Output->Planes[Plane][(SIZE_T)Visible.top * Output->Width + Visible.left];

        VpResamplePlane(Oriented.Planes[Plane].data(), Oriented.Width, Oriented.Width, Oriented.Height, &Horizontal, &Vertical,
                        Target, Output->Width, (UINT)(Visible.right - Visible.left), (UINT)(Visible.bottom - Visible.top),
                        Scratch);
    }
}

HRESULT
VpProcessFrame(
    _In_ const VP_FRAME* Input,
    _In_ const VP_FRAME* Output,
    _In_ const VP_BLIT* Blit)
{

    VP_PICTURE Source;
    VP_PICTURE Target;
    HRESULT hr;

    hr = VpUnpackFrame(Input, &Source);
    if (FAILED(hr))
        return hr;

    /* YUV to YUV with another matrix passes through RGB, like the device does without gamut mapping */
    if (!Input->Format->IsRgb && !Output->Format->IsRgb && Input->Color.Matrix != Output->Color.Matrix)
    {
        VpConvertPicture(&Source, TRUE, &Input->Color);
        VpConvertPicture(&Source, FALSE, &Output->Color);
    }
    else
    {
        VpConvertPicture(&Source, Output->Format->IsRgb, Input->Format->IsRgb ? &Output->Color : &Input->Color);
    }

    if (!Target.Allocate(Output->Width, Output->Height, Output->Format->IsRgb))
        return E_OUTOFMEMORY;

    /* Whatever lies outside an explicit destination rectangle is left alone */
    VpComposePicture(&Source, Blit, &Output->Color, &Target);
    return VpPackFrame(&Target, Output, Blit->FillBorder ? nullptr : &Blit->Dest);
}
