/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     System memory color conversion, scaling, rotation and composition
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* A frame at 4:4:4 with 16 bit components: Y Cb Cr or R G B, then alpha */
struct VP_PICTURE
{
    UINT Width = 0;
    UINT Height = 0;
    BOOLEAN IsRgb = FALSE;
    std::vector<UINT16> Planes[4];

    BOOLEAN
    Allocate(
        _In_ UINT NewWidth,
        _In_ UINT NewHeight,
        _In_ BOOLEAN NewIsRgb);
};

/* How the YUV side of a conversion is coded */
struct VP_COLOR
{
    MFVideoTransferMatrix Matrix;
    BOOLEAN IsFullRange;
};

/* Geometry of one blit from the input picture to the output frame */
struct VP_BLIT
{
    /* In input picture coordinates, before rotation */
    RECT Source;

    /* In output frame coordinates */
    RECT Dest;

    /* Clockwise degrees: 0, 90, 180 or 270 */
    UINT Rotation;
    BOOLEAN MirrorX;
    BOOLEAN MirrorY;

    /* The picture passes through this size first when it is not zero */
    SIZE Constriction;

    /* Outside Dest the frame gets the border color, or is left as it was */
    BOOLEAN FillBorder;
    MFARGB Border;
};

/* One frame in memory */
struct VP_FRAME
{
    const VP_FORMAT* Format;
    VP_PLANES Planes;
    UINT Width;
    UINT Height;
    VP_COLOR Color;
    const MFPaletteEntry* Palette;
    UINT PaletteCount;
};

HRESULT
VpUnpackFrame(
    _In_ const VP_FRAME* Frame,
    _Out_ VP_PICTURE* Picture);

/* Writes the picture, or only the part inside Region when there is one */
HRESULT
VpPackFrame(
    _In_ const VP_PICTURE* Picture,
    _In_ const VP_FRAME* Frame,
    _In_opt_ const RECT* Region);

/* Moves a picture between YUV and RGB */
VOID
VpConvertPicture(
    _Inout_ VP_PICTURE* Picture,
    _In_ BOOLEAN ToRgb,
    _In_ const VP_COLOR* Yuv);

/* Crops, constricts, rotates, mirrors and scales Source into Output, filling the rest with the border */
VOID
VpComposePicture(
    _In_ const VP_PICTURE* Source,
    _In_ const VP_BLIT* Blit,
    _In_ const VP_COLOR* OutputYuv,
    _Inout_ VP_PICTURE* Output);

/* The whole system memory path for one frame */
HRESULT
VpProcessFrame(
    _In_ const VP_FRAME* Input,
    _In_ const VP_FRAME* Output,
    _In_ const VP_BLIT* Blit);
