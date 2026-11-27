/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Uncompressed video formats the processor handles and their memory layouts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* How the pixels of a format are stored, one entry per memory layout the CPU path reads and writes */
enum VP_PIXEL
{
    VpPixelNone,
    VpPixelL8,
    VpPixelL16,
    VpPixelD16,
    VpPixelI420,
    VpPixelYV12,
    VpPixelI422,
    VpPixelI444,
    VpPixelNV12,
    VpPixelNV21,
    VpPixelNV11,
    VpPixelP208,
    VpPixelP010,
    VpPixelP016,
    VpPixelYUY2,
    VpPixelUYVY,
    VpPixelYVYU,
    VpPixelY210,
    VpPixelY216,
    VpPixelY41P,
    VpPixelAYUV,
    VpPixelY410,
    VpPixelY416,
    VpPixelV410,
    VpPixelRGB8,
    VpPixelRGB555,
    VpPixelRGB565,
    VpPixelRGB24,
    VpPixelRGB32,
    VpPixelARGB32,
    VpPixelABGR32,
    VpPixelA2R10G10B10,
    VpPixelARGB64F,
};

struct VP_FORMAT
{
    /* Data1 of the subtype; every video subtype here shares the FOURCC base GUID */
    DWORD Code;
    VP_PIXEL Pixel;
    DXGI_FORMAT Dxgi;

    /* log2 of the chroma subsampling, which also sets the frame size alignment */
    UINT8 ShiftX;
    UINT8 ShiftY;
    BOOLEAN IsRgb;
    BOOLEAN HasAlpha;
};

/* The planes of one frame in memory */
struct VP_PLANES
{
    BYTE* Data[3];
    LONG Pitch[3];
};

constexpr UINT VpMaxFrameDimension = 16384;

const VP_FORMAT*
VpFindFormat(
    _In_ REFGUID Subtype);

const VP_FORMAT*
VpFindFormatByCode(
    _In_ DWORD Code);

GUID
VpSubtypeFromCode(
    _In_ DWORD Code);

/* The input subtypes in the order GetInputAvailableType lists them */
UINT
VpGetInputCount(
    _In_ BOOLEAN UseDevice);

DWORD
VpGetInputCode(
    _In_ BOOLEAN UseDevice,
    _In_ UINT Index);

/* The output subtypes listed for an input subtype, nullptr when the input is not usable */
UINT
VpGetOutputCodes(
    _In_ BOOLEAN UseDevice,
    _In_ DWORD InputCode,
    _Outptr_result_buffer_maybenull_(return) const DWORD** Codes);

BOOLEAN
VpIsOutputListed(
    _In_ BOOLEAN UseDevice,
    _In_ DWORD InputCode,
    _In_ DWORD OutputCode);

/* Bytes between lines of the first plane in a tightly packed buffer */
LONG
VpGetDefaultPitch(
    _In_ const VP_FORMAT* Format,
    _In_ UINT Width);

/* Bytes the planes of a tightly packed frame take with the given first plane pitch */
SIZE_T
VpGetFrameBytes(
    _In_ const VP_FORMAT* Format,
    _In_ LONG Pitch,
    _In_ UINT Height);

/* Fills Planes for a frame whose first line starts at Data */
VOID
VpLocatePlanes(
    _In_ const VP_FORMAT* Format,
    _In_ BYTE* Data,
    _In_ LONG Pitch,
    _In_ UINT Height,
    _Out_ VP_PLANES* Planes);

/* The deep 4:2:0 formats, which are taken as BT.2020 when the type names no matrix */
BOOLEAN
VpIsDeepFormat(
    _In_ const VP_FORMAT* Format);

/* The DIB style RGB formats and L8 are bottom up in memory unless the media type says otherwise */
BOOLEAN
VpIsBottomUpByDefault(
    _In_ const VP_FORMAT* Format);

/* The frame size the stream info reports, which is zero for some subtypes */
UINT32
VpGetImageSize(
    _In_ const VP_FORMAT* Format,
    _In_ UINT Width,
    _In_ UINT Height);
