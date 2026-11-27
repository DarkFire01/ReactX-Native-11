/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Luma sample interpolation (8.4.2.2.1) at quarter sample precision
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

/* Samples a 6-tap filter reaches past a half sample position on each side */
constexpr INT AvcTapReach = 3;

static
UINT8
AvcClipSample(
    _In_ INT Value)
{
    return (UINT8)(Value < 0 ? 0 : (Value > 255 ? 255 : Value));
}

static
INT
AvcSixTap(
    _In_ INT E,
    _In_ INT F,
    _In_ INT G,
    _In_ INT H,
    _In_ INT I,
    _In_ INT J)
{
    return E - 5 * F + 20 * G + 20 * H - 5 * I + J;
}

VOID
AvcPicture::BuildHalfSamples()
{
    INT Stride = LumaStride;
    INT Left = -AvcLumaPad + AvcTapReach;
    INT Right = (INT)Width + AvcLumaPad - AvcTapReach;
    INT Top = -AvcLumaPad + AvcTapReach;
    INT Bottom = (INT)Height + AvcLumaPad - AvcTapReach;
    SIZE_T PlaneSize = (SIZE_T)LumaStride * (Height + 2 * AvcLumaPad);
    std::vector<INT> Horizontal((SIZE_T)LumaStride * (Height + 2 * AvcLumaPad), 0);
    INT* HorizontalOrigin = Horizontal.data() + (SIZE_T)AvcLumaPad * LumaStride + AvcLumaPad;
    const UINT8* Full = Origin[0];
    UINT Index;
    INT X;
    INT Y;

    if (HalfStorage.size() != 3 * PlaneSize)
        HalfStorage.assign(3 * PlaneSize, 0);
    for (Index = 0; Index < 3; Index++)
        HalfOrigin[Index] = HalfStorage.data() + Index * PlaneSize + (SIZE_T)AvcLumaPad * LumaStride + AvcLumaPad;

    /* b: between (x, y) and (x + 1, y); the unrounded sums feed j */
    for (Y = -AvcLumaPad; Y < (INT)Height + AvcLumaPad; Y++)
    {
        const UINT8* Line = Full + (SSIZE_T)Y * Stride;

        for (X = Left; X < Right; X++)
        {
            INT Sum = AvcSixTap(Line[X - 2], Line[X - 1], Line[X], Line[X + 1], Line[X + 2], Line[X + 3]);

            HorizontalOrigin[(SSIZE_T)Y * Stride + X] = Sum;
            HalfOrigin[0][(SSIZE_T)Y * Stride + X] = AvcClipSample((Sum + 16) >> 5);
        }
    }

    /* h: between (x, y) and (x, y + 1); j: the center, filtered vertically over the b sums */
    for (Y = Top; Y < Bottom; Y++)
    {
        for (X = -AvcLumaPad; X < (INT)Width + AvcLumaPad; X++)
        {
            const UINT8* Column = Full + (SSIZE_T)Y * Stride + X;

            HalfOrigin[1][(SSIZE_T)Y * Stride + X] =
                AvcClipSample((AvcSixTap(Column[-2 * Stride], Column[-Stride], Column[0], Column[Stride], Column[2 * Stride],
                                         Column[3 * Stride]) + 16) >> 5);
        }

        for (X = Left; X < Right; X++)
        {
            const INT* Column = HorizontalOrigin + (SSIZE_T)Y * Stride + X;

            HalfOrigin[2][(SSIZE_T)Y * Stride + X] =
                AvcClipSample((AvcSixTap(Column[-2 * Stride], Column[-Stride], Column[0], Column[Stride], Column[2 * Stride],
                                         Column[3 * Stride]) + 512) >> 10);
        }
    }
}

/* Sample planes of Table 8-12: full, then the b, h and j half samples */
enum
{
    AvcFullPlane,
    AvcHalfB,
    AvcHalfH,
    AvcHalfJ,
    AvcNoPlane,
};

/* A quarter sample position is one plane sample, or the rounded average of two (offsets in samples) */
struct AVC_QUARTER_SOURCE
{
    UINT8 First;
    UINT8 FirstX;
    UINT8 FirstY;
    UINT8 Second;
    UINT8 SecondX;
    UINT8 SecondY;
};

/* Indexed by xFrac * 4 + yFrac */
static const AVC_QUARTER_SOURCE AvcQuarterSources[16] =
{
    { AvcFullPlane, 0, 0, AvcNoPlane, 0, 0 },
    { AvcFullPlane, 0, 0, AvcHalfH, 0, 0 },
    { AvcHalfH, 0, 0, AvcNoPlane, 0, 0 },
    { AvcFullPlane, 0, 1, AvcHalfH, 0, 0 },
    { AvcFullPlane, 0, 0, AvcHalfB, 0, 0 },
    { AvcHalfB, 0, 0, AvcHalfH, 0, 0 },
    { AvcHalfH, 0, 0, AvcHalfJ, 0, 0 },
    { AvcHalfH, 0, 0, AvcHalfB, 0, 1 },
    { AvcHalfB, 0, 0, AvcNoPlane, 0, 0 },
    { AvcHalfB, 0, 0, AvcHalfJ, 0, 0 },
    { AvcHalfJ, 0, 0, AvcNoPlane, 0, 0 },
    { AvcHalfJ, 0, 0, AvcHalfB, 0, 1 },
    { AvcFullPlane, 1, 0, AvcHalfB, 0, 0 },
    { AvcHalfB, 0, 0, AvcHalfH, 1, 0 },
    { AvcHalfJ, 0, 0, AvcHalfH, 1, 0 },
    { AvcHalfH, 1, 0, AvcHalfB, 0, 1 },
};

static
const UINT8*
AvcQuarterPlane(
    _In_ AvcPicture* Reference,
    _In_ UINT Plane,
    _In_ SSIZE_T Offset)
{
    return (Plane == AvcFullPlane) ? Reference->Plane(0) + Offset : Reference->HalfPlane(Plane - 1) + Offset;
}

VOID
AvcCompensateLuma(
    _In_ AvcPicture* Reference,
    _In_ INT X,
    _In_ INT Y,
    _In_reads_(2) const INT* Mv,
    _Out_writes_(256) UINT8* Pred)
{
    const AVC_QUARTER_SOURCE& Source = AvcQuarterSources[((Mv[0] & 3) << 2) | (Mv[1] & 3)];
    INT Stride = Reference->Stride(0);
    SSIZE_T Offset = (SSIZE_T)(Y + (Mv[1] >> 2)) * Stride + X + (Mv[0] >> 2);
    const UINT8* First = AvcQuarterPlane(Reference, Source.First, Offset + (SSIZE_T)Source.FirstY * Stride + Source.FirstX);
    const UINT8* Second = nullptr;
    UINT Row;
    UINT Column;

    if (Source.Second != AvcNoPlane)
        Second = AvcQuarterPlane(Reference, Source.Second, Offset + (SSIZE_T)Source.SecondY * Stride + Source.SecondX);

    for (Row = 0; Row < 16; Row++)
    {
        const UINT8* Line = First + (SSIZE_T)Row * Stride;

        if (Second == nullptr)
        {
            memcpy(Pred + Row * 16, Line, 16);
            continue;
        }

        for (Column = 0; Column < 16; Column++)
            Pred[Row * 16 + Column] = (UINT8)((Line[Column] + Second[(SSIZE_T)Row * Stride + Column] + 1) >> 1);
    }
}
