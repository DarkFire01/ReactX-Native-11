/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Uncompressed video formats the processor handles and their memory layouts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* Direct3D 9 format codes used as subtypes */
constexpr DWORD VpCodeRGB24 = 20;
constexpr DWORD VpCodeARGB32 = 21;
constexpr DWORD VpCodeRGB32 = 22;
constexpr DWORD VpCodeRGB565 = 23;
constexpr DWORD VpCodeRGB555 = 24;
constexpr DWORD VpCodeA2R10G10B10 = 31;
constexpr DWORD VpCodeABGR32 = 32;
constexpr DWORD VpCodeRGB8 = 41;
constexpr DWORD VpCodeL8 = 50;
constexpr DWORD VpCodeD16 = 80;
constexpr DWORD VpCodeL16 = 81;
constexpr DWORD VpCodeARGB64F = 113;

#define VP_FOURCC(Text) ((DWORD)(Text)[0] | ((DWORD)(Text)[1] << 8) | ((DWORD)(Text)[2] << 16) | ((DWORD)(Text)[3] << 24))

static const DWORD VpCodeIYUV = VP_FOURCC("IYUV");
static const DWORD VpCodeYV12 = VP_FOURCC("YV12");
static const DWORD VpCodeNV12 = VP_FOURCC("NV12");
static const DWORD VpCodeNV21 = VP_FOURCC("NV21");
static const DWORD VpCode420O = VP_FOURCC("420O");
static const DWORD VpCodeP010 = VP_FOURCC("P010");
static const DWORD VpCodeP016 = VP_FOURCC("P016");
static const DWORD VpCodeUYVY = VP_FOURCC("UYVY");
static const DWORD VpCodeYUY2 = VP_FOURCC("YUY2");
static const DWORD VpCodeP208 = VP_FOURCC("P208");
static const DWORD VpCodeY210 = VP_FOURCC("Y210");
static const DWORD VpCodeY216 = VP_FOURCC("Y216");
static const DWORD VpCodeNV11 = VP_FOURCC("NV11");
static const DWORD VpCodeAYUV = VP_FOURCC("AYUV");
static const DWORD VpCodeY410 = VP_FOURCC("Y410");
static const DWORD VpCodeY416 = VP_FOURCC("Y416");
static const DWORD VpCodeI420 = VP_FOURCC("I420");
static const DWORD VpCodeI422 = VP_FOURCC("I422");
static const DWORD VpCodeI444 = VP_FOURCC("I444");
static const DWORD VpCodeYVYU = VP_FOURCC("YVYU");
static const DWORD VpCodeV410 = VP_FOURCC("v410");
static const DWORD VpCodeY41P = VP_FOURCC("Y41P");
static const DWORD VpCodeY41T = VP_FOURCC("Y41T");
static const DWORD VpCodeY42T = VP_FOURCC("Y42T");

static const VP_FORMAT VpFormats[] =
{
    { VpCodeL8, VpPixelL8, DXGI_FORMAT_R8_UNORM, 0, 0, FALSE, FALSE },
    { VpCodeL16, VpPixelL16, DXGI_FORMAT_R16_UNORM, 0, 0, FALSE, FALSE },
    { VpCodeD16, VpPixelD16, DXGI_FORMAT_R16_UNORM, 0, 0, FALSE, FALSE },
    { VpCodeIYUV, VpPixelI420, DXGI_FORMAT_UNKNOWN, 1, 1, FALSE, FALSE },
    { VpCodeYV12, VpPixelYV12, DXGI_FORMAT_UNKNOWN, 1, 1, FALSE, FALSE },
    { VpCodeNV12, VpPixelNV12, DXGI_FORMAT_NV12, 1, 1, FALSE, FALSE },
    { VpCodeNV21, VpPixelNV21, DXGI_FORMAT_UNKNOWN, 1, 1, FALSE, FALSE },
    { VpCode420O, VpPixelNone, DXGI_FORMAT_420_OPAQUE, 1, 1, FALSE, FALSE },
    { VpCodeP010, VpPixelP010, DXGI_FORMAT_P010, 1, 1, FALSE, FALSE },
    { VpCodeP016, VpPixelP016, DXGI_FORMAT_P016, 1, 1, FALSE, FALSE },
    { VpCodeUYVY, VpPixelUYVY, DXGI_FORMAT_UNKNOWN, 1, 0, FALSE, FALSE },
    { VpCodeYUY2, VpPixelYUY2, DXGI_FORMAT_YUY2, 1, 0, FALSE, FALSE },
    { VpCodeP208, VpPixelP208, DXGI_FORMAT_P208, 1, 0, FALSE, FALSE },
    { VpCodeY210, VpPixelY210, DXGI_FORMAT_Y210, 1, 0, FALSE, FALSE },
    { VpCodeY216, VpPixelY216, DXGI_FORMAT_Y216, 1, 0, FALSE, FALSE },
    { VpCodeNV11, VpPixelNV11, DXGI_FORMAT_NV11, 2, 0, FALSE, FALSE },
    { VpCodeAYUV, VpPixelAYUV, DXGI_FORMAT_AYUV, 0, 0, FALSE, TRUE },
    { VpCodeY410, VpPixelY410, DXGI_FORMAT_Y410, 0, 0, FALSE, TRUE },
    { VpCodeARGB32, VpPixelARGB32, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 0, TRUE, TRUE },
    { VpCodeABGR32, VpPixelABGR32, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, TRUE, TRUE },
    { VpCodeRGB32, VpPixelRGB32, DXGI_FORMAT_B8G8R8X8_UNORM, 0, 0, TRUE, FALSE },
    { VpCodeA2R10G10B10, VpPixelA2R10G10B10, DXGI_FORMAT_R10G10B10A2_UNORM, 0, 0, TRUE, TRUE },
    { VpCodeY416, VpPixelY416, DXGI_FORMAT_Y416, 0, 0, FALSE, TRUE },
    { VpCodeARGB64F, VpPixelARGB64F, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, 0, TRUE, TRUE },
    { VpCodeRGB24, VpPixelRGB24, DXGI_FORMAT_UNKNOWN, 0, 0, TRUE, FALSE },
    { VpCodeI420, VpPixelI420, DXGI_FORMAT_UNKNOWN, 1, 1, FALSE, FALSE },
    { VpCodeI422, VpPixelI422, DXGI_FORMAT_UNKNOWN, 1, 0, FALSE, FALSE },
    { VpCodeI444, VpPixelI444, DXGI_FORMAT_UNKNOWN, 0, 0, FALSE, FALSE },
    { VpCodeYVYU, VpPixelYVYU, DXGI_FORMAT_UNKNOWN, 1, 0, FALSE, FALSE },
    { VpCodeRGB555, VpPixelRGB555, DXGI_FORMAT_B5G5R5A1_UNORM, 0, 0, TRUE, FALSE },
    { VpCodeRGB565, VpPixelRGB565, DXGI_FORMAT_B5G6R5_UNORM, 0, 0, TRUE, FALSE },
    { VpCodeRGB8, VpPixelRGB8, DXGI_FORMAT_P8, 0, 0, TRUE, FALSE },
    { VpCodeV410, VpPixelV410, DXGI_FORMAT_UNKNOWN, 0, 0, FALSE, FALSE },
    { VpCodeY41P, VpPixelY41P, DXGI_FORMAT_UNKNOWN, 2, 0, FALSE, FALSE },
    { VpCodeY41T, VpPixelY41P, DXGI_FORMAT_UNKNOWN, 2, 0, FALSE, FALSE },
    { VpCodeY42T, VpPixelUYVY, DXGI_FORMAT_UNKNOWN, 1, 0, FALSE, FALSE },
};

static const DWORD VpDeviceInputs[] =
{
    VpCodeL8, VpCodeL16, VpCodeD16, VpCodeNV12, VpCodeP010, VpCodeP016, VpCodeYUY2, VpCodeARGB32, VpCodeABGR32, VpCodeRGB32,
    VpCodeA2R10G10B10, VpCodeARGB64F,
};

/* With a device every input converts to the formats the processor can render to */
static const DWORD VpDeviceOutputs[] =
{
    VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016, VpCodeL8,
    VpCodeL16, VpCodeD16,
};

/*
 * Without a device the list starts with the input subtype, then the conversions of the
 * software converter, then the formats rendered through the shader path. Windows lists some
 * subtypes twice and the duplicates are kept so the indices match.
 */
static const DWORD VpOutL8[] = { VpCodeL8, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeL8 };
static const DWORD VpOutL16[] =
{
    VpCodeL16, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeL16, VpCodeD16,
};
static const DWORD VpOutD16[] =
{
    VpCodeD16, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeL16, VpCodeD16,
};
static const DWORD VpOutIYUV[] = { VpCodeIYUV, VpCodeYUY2, VpCodeNV12, VpCodeRGB24, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeAYUV };
static const DWORD VpOutYV12[] =
{
    VpCodeYV12, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeNV12, VpCodeRGB24, VpCodeARGB32, VpCodeRGB32, VpCodeAYUV,
};
static const DWORD VpOutNV12[] =
{
    VpCodeNV12, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeRGB24, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeAYUV, VpCodeNV21,
    VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016, VpCodeL8,
    VpCodeL16, VpCodeD16,
};
static const DWORD VpOutNV21[] = { VpCodeNV21 };
static const DWORD VpOutP010[] =
{
    VpCodeP010, VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016,
    VpCodeL16, VpCodeD16,
};
static const DWORD VpOutP016[] =
{
    VpCodeP016, VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016,
};
static const DWORD VpOutUYVY[] =
{
    VpCodeUYVY, VpCodeIYUV, VpCodeI420, VpCodeNV12, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeY216, VpCodeAYUV,
};
static const DWORD VpOutYUY2[] =
{
    VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeI422, VpCodeNV12, VpCodeRGB24, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeY216,
    VpCodeAYUV, VpCodeARGB32,
};
static const DWORD VpOutP208[] = { VpCodeP208 };
static const DWORD VpOutY210[] = { VpCodeY210, VpCodeARGB32, VpCodeARGB64F };
static const DWORD VpOutY216[] =
{
    VpCodeY216, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeYV12, VpCodeUYVY, VpCodeARGB32, VpCodeARGB64F,
};
static const DWORD VpOutNV11[] = { VpCodeNV11, VpCodeIYUV, VpCodeI420, VpCodeNV12, VpCodeARGB32, VpCodeRGB32, VpCodeYV12 };
static const DWORD VpOutAYUV[] =
{
    VpCodeAYUV, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeI444, VpCodeNV12, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeUYVY,
    VpCodeYVYU, VpCodeRGB32, VpCodeARGB32, VpCodeA2R10G10B10, VpCodeARGB64F,
};
static const DWORD VpOutY410[] = { VpCodeY410, VpCodeARGB32, VpCodeABGR32, VpCodeARGB64F };
static const DWORD VpOutARGB32[] =
{
    VpCodeARGB32, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeI422, VpCodeI444, VpCodeNV12, VpCodeRGB24, VpCodeRGB32, VpCodeYV12,
    VpCodeRGB555, VpCodeRGB565, VpCodeAYUV, VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12,
    VpCodeP010, VpCodeP016, VpCodeAYUV, VpCodeL8,
};
static const DWORD VpOutABGR32[] = { VpCodeABGR32, VpCodeABGR32 };
static const DWORD VpOutRGB32[] =
{
    VpCodeRGB32, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeI422, VpCodeI444, VpCodeNV12, VpCodeRGB24, VpCodeARGB32, VpCodeYV12,
    VpCodeRGB555, VpCodeRGB565, VpCodeAYUV, VpCodeRGB32, VpCodeARGB32, VpCodeABGR32, VpCodeAYUV,
};
static const DWORD VpOutA2R10G10B10[] =
{
    VpCodeA2R10G10B10, VpCodeRGB32, VpCodeARGB32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016, VpCodeAYUV,
};
static const DWORD VpOutY416[] = { VpCodeY416, VpCodeARGB32, VpCodeABGR32, VpCodeARGB64F };
static const DWORD VpOutARGB64F[] =
{
    VpCodeARGB64F, VpCodeRGB32, VpCodeARGB32, VpCodeA2R10G10B10, VpCodeARGB64F, VpCodeNV12, VpCodeP010, VpCodeP016, VpCodeAYUV,
    VpCodeL8, VpCodeL16, VpCodeD16,
};
static const DWORD VpOutRGB24[] =
{
    VpCodeRGB24, VpCodeYUY2, VpCodeIYUV, VpCodeI420, VpCodeI422, VpCodeI444, VpCodeNV12, VpCodeARGB32, VpCodeRGB32, VpCodeYV12,
    VpCodeRGB555, VpCodeRGB565,
};
static const DWORD VpOutI420[] = { VpCodeI420, VpCodeYUY2, VpCodeNV12, VpCodeRGB24, VpCodeARGB32, VpCodeRGB32, VpCodeYV12 };
static const DWORD VpOutI422[] = { VpCodeI422 };
static const DWORD VpOutI444[] = { VpCodeI444 };
static const DWORD VpOutYVYU[] = { VpCodeYVYU, VpCodeIYUV, VpCodeI420, VpCodeNV12, VpCodeARGB32, VpCodeRGB32, VpCodeYV12, VpCodeAYUV };
static const DWORD VpOutRGB555[] = { VpCodeRGB555, VpCodeIYUV, VpCodeI420, VpCodeARGB32, VpCodeRGB32, VpCodeYV12 };
static const DWORD VpOutRGB565[] = { VpCodeRGB565, VpCodeIYUV, VpCodeI420, VpCodeARGB32, VpCodeRGB32, VpCodeYV12 };
static const DWORD VpOutRGB8[] = { VpCodeRGB8, VpCodeIYUV, VpCodeI420, VpCodeARGB32, VpCodeRGB32, VpCodeYV12 };
static const DWORD VpOutV410[] = { VpCodeV410, VpCodeIYUV, VpCodeI420, VpCodeYV12, VpCodeAYUV };
static const DWORD VpOutY41P[] = { VpCodeY41P, VpCodeIYUV, VpCodeI420, VpCodeYV12 };
static const DWORD VpOutY41T[] = { VpCodeY41T, VpCodeIYUV, VpCodeI420, VpCodeYV12 };
static const DWORD VpOutY42T[] = { VpCodeY42T, VpCodeIYUV, VpCodeI420, VpCodeYV12 };

struct VP_OUTPUT_LIST
{
    DWORD Input;
    const DWORD* Codes;
    UINT Count;
};

#define VP_LIST(Code, Array) { Code, Array, _countof(Array) }

static const VP_OUTPUT_LIST VpSystemOutputs[] =
{
    VP_LIST(VpCodeL8, VpOutL8),
    VP_LIST(VpCodeL16, VpOutL16),
    VP_LIST(VpCodeD16, VpOutD16),
    VP_LIST(VpCodeIYUV, VpOutIYUV),
    VP_LIST(VpCodeYV12, VpOutYV12),
    VP_LIST(VpCodeNV12, VpOutNV12),
    VP_LIST(VpCodeNV21, VpOutNV21),
    VP_LIST(VpCodeP010, VpOutP010),
    VP_LIST(VpCodeP016, VpOutP016),
    VP_LIST(VpCodeUYVY, VpOutUYVY),
    VP_LIST(VpCodeYUY2, VpOutYUY2),
    VP_LIST(VpCodeP208, VpOutP208),
    VP_LIST(VpCodeY210, VpOutY210),
    VP_LIST(VpCodeY216, VpOutY216),
    VP_LIST(VpCodeNV11, VpOutNV11),
    VP_LIST(VpCodeAYUV, VpOutAYUV),
    VP_LIST(VpCodeY410, VpOutY410),
    VP_LIST(VpCodeARGB32, VpOutARGB32),
    VP_LIST(VpCodeABGR32, VpOutABGR32),
    VP_LIST(VpCodeRGB32, VpOutRGB32),
    VP_LIST(VpCodeA2R10G10B10, VpOutA2R10G10B10),
    VP_LIST(VpCodeY416, VpOutY416),
    VP_LIST(VpCodeARGB64F, VpOutARGB64F),
    VP_LIST(VpCodeRGB24, VpOutRGB24),
    VP_LIST(VpCodeI420, VpOutI420),
    VP_LIST(VpCodeI422, VpOutI422),
    VP_LIST(VpCodeI444, VpOutI444),
    VP_LIST(VpCodeYVYU, VpOutYVYU),
    VP_LIST(VpCodeRGB555, VpOutRGB555),
    VP_LIST(VpCodeRGB565, VpOutRGB565),
    VP_LIST(VpCodeRGB8, VpOutRGB8),
    VP_LIST(VpCodeV410, VpOutV410),
    VP_LIST(VpCodeY41P, VpOutY41P),
    VP_LIST(VpCodeY41T, VpOutY41T),
    VP_LIST(VpCodeY42T, VpOutY42T),
};

static const GUID VpSubtypeBase = { 0x00000000, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

GUID
VpSubtypeFromCode(
    _In_ DWORD Code)
{
    GUID Subtype = VpSubtypeBase;

    Subtype.Data1 = Code;
    return Subtype;
}

const VP_FORMAT*
VpFindFormatByCode(
    _In_ DWORD Code)
{
    for (const VP_FORMAT& Format : VpFormats)
    {
        if (Format.Code == Code)
            return &Format;
    }

    return nullptr;
}

const VP_FORMAT*
VpFindFormat(
    _In_ REFGUID Subtype)
{
    GUID Base = Subtype;

    Base.Data1 = 0;
    if (Base != VpSubtypeBase)
        return nullptr;

    return VpFindFormatByCode(Subtype.Data1);
}

UINT
VpGetInputCount(
    _In_ BOOLEAN UseDevice)
{
    return UseDevice ? _countof(VpDeviceInputs) : _countof(VpFormats);
}

/* Without a device every format is listed, in the order of the format table */
DWORD
VpGetInputCode(
    _In_ BOOLEAN UseDevice,
    _In_ UINT Index)
{
    if (UseDevice)
        return (Index < _countof(VpDeviceInputs)) ? VpDeviceInputs[Index] : 0;

    return (Index < _countof(VpFormats)) ? VpFormats[Index].Code : 0;
}

UINT
VpGetOutputCodes(
    _In_ BOOLEAN UseDevice,
    _In_ DWORD InputCode,
    _Outptr_result_buffer_maybenull_(return) const DWORD** Codes)
{
    UINT Index;

    *Codes = nullptr;
    if (UseDevice)
    {
        for (Index = 0; Index < _countof(VpDeviceInputs); Index++)
        {
            if (VpDeviceInputs[Index] == InputCode)
            {
                *Codes = VpDeviceOutputs;
                return _countof(VpDeviceOutputs);
            }
        }

        return 0;
    }

    for (const VP_OUTPUT_LIST& List : VpSystemOutputs)
    {
        if (List.Input == InputCode)
        {
            *Codes = List.Codes;
            return List.Count;
        }
    }

    return 0;
}

BOOLEAN
VpIsOutputListed(
    _In_ BOOLEAN UseDevice,
    _In_ DWORD InputCode,
    _In_ DWORD OutputCode)
{
    const DWORD* Codes;
    UINT Count;
    UINT Index;

    Count = VpGetOutputCodes(UseDevice, InputCode, &Codes);
    for (Index = 0; Index < Count; Index++)
    {
        if (Codes[Index] == OutputCode)
            return TRUE;
    }

    return FALSE;
}

LONG
VpGetDefaultPitch(
    _In_ const VP_FORMAT* Format,
    _In_ UINT Width)
{
    switch (Format->Pixel)
    {
        case VpPixelL8:
        case VpPixelRGB8:
            return (LONG)((Width + 3) & ~3u);

        case VpPixelRGB555:
        case VpPixelRGB565:
            return (LONG)((Width * 2 + 3) & ~3u);

        case VpPixelRGB24:
            return (LONG)((Width * 3 + 3) & ~3u);

        case VpPixelL16:
        case VpPixelD16:
        case VpPixelP010:
        case VpPixelP016:
        case VpPixelYUY2:
        case VpPixelUYVY:
        case VpPixelYVYU:
            return (LONG)(Width * 2);

        case VpPixelY210:
        case VpPixelY216:
        case VpPixelAYUV:
        case VpPixelY410:
        case VpPixelV410:
        case VpPixelRGB32:
        case VpPixelARGB32:
        case VpPixelABGR32:
        case VpPixelA2R10G10B10:
            return (LONG)(Width * 4);

        case VpPixelY416:
        case VpPixelARGB64F:
            return (LONG)(Width * 8);

        case VpPixelY41P:
            return (LONG)(Width * 12 / 8);

        default:
            return (LONG)Width;
    }
}

SIZE_T
VpGetFrameBytes(
    _In_ const VP_FORMAT* Format,
    _In_ LONG Pitch,
    _In_ UINT Height)
{
    SIZE_T Luma = (SIZE_T)std::abs(Pitch) * Height;

    switch (Format->Pixel)
    {
        case VpPixelI420:
        case VpPixelYV12:
        case VpPixelNV12:
        case VpPixelNV21:
        case VpPixelP010:
        case VpPixelP016:
            return Luma + Luma / 2;

        case VpPixelNV11:
            return Luma + Luma / 2;

        case VpPixelI422:
        case VpPixelP208:
            return Luma * 2;

        case VpPixelI444:
            return Luma * 3;

        default:
            return Luma;
    }
}

VOID
VpLocatePlanes(
    _In_ const VP_FORMAT* Format,
    _In_ BYTE* Data,
    _In_ LONG Pitch,
    _In_ UINT Height,
    _Out_ VP_PLANES* Planes)
{
    SIZE_T Luma = (SIZE_T)std::abs(Pitch) * Height;
    LONG ChromaPitch;
    SIZE_T ChromaBytes;

    ZeroMemory(Planes, sizeof(*Planes));
    Planes->Data[0] = Data;
    Planes->Pitch[0] = Pitch;

    switch (Format->Pixel)
    {
        case VpPixelI420:
        case VpPixelYV12:
        case VpPixelI422:
        case VpPixelI444:
            ChromaPitch = std::abs(Pitch) >> Format->ShiftX;
            ChromaBytes = (SIZE_T)ChromaPitch * (Height >> Format->ShiftY);
            Planes->Data[1] = Data + Luma;
            Planes->Data[2] = Data + Luma + ChromaBytes;
            Planes->Pitch[1] = ChromaPitch;
            Planes->Pitch[2] = ChromaPitch;
            if (Format->Pixel == VpPixelYV12)
                std::swap(Planes->Data[1], Planes->Data[2]);
            break;

        case VpPixelNV12:
        case VpPixelNV21:
        case VpPixelP208:
        case VpPixelP010:
        case VpPixelP016:
            Planes->Data[1] = Data + Luma;
            Planes->Pitch[1] = std::abs(Pitch);
            break;

        case VpPixelNV11:
            /* Half width chroma lines at full height */
            Planes->Data[1] = Data + Luma;
            Planes->Pitch[1] = std::abs(Pitch) / 2;
            break;

        default:
            break;
    }
}

BOOLEAN
VpIsDeepFormat(
    _In_ const VP_FORMAT* Format)
{
    switch (Format->Pixel)
    {
        case VpPixelP010:
        case VpPixelP016:
            return TRUE;

        default:
            return FALSE;
    }
}

BOOLEAN
VpIsBottomUpByDefault(
    _In_ const VP_FORMAT* Format)
{
    switch (Format->Pixel)
    {
        case VpPixelL8:
        case VpPixelABGR32:
        case VpPixelRGB8:
        case VpPixelRGB555:
        case VpPixelRGB565:
        case VpPixelRGB24:
        case VpPixelRGB32:
        case VpPixelARGB32:
            return TRUE;

        default:
            return FALSE;
    }
}

UINT32
VpGetImageSize(
    _In_ const VP_FORMAT* Format,
    _In_ UINT Width,
    _In_ UINT Height)
{
    SIZE_T Bytes;

    /* Windows reports no size for these, and twice the packed size for the 16 bit luma formats */
    if (Format->Code == VpCodeP208 || Format->Code == VpCodeY41T || Format->Code == VpCodeY42T)
        return 0;

    Bytes = VpGetFrameBytes(Format, VpGetDefaultPitch(Format, Width), Height);
    if (Format->Pixel == VpPixelL16 || Format->Pixel == VpPixelD16)
        Bytes *= 2;

    return (Bytes > MAXUINT32) ? 0 : (UINT32)Bytes;
}
