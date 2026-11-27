/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Uncompressed image formats: sizes, strides, format maps and pixel helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mtpriv.hpp"

#define MP_FOURCC(a, b, c, d) \
    ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))

/* An empty AmSubtype means the subtype is MFVideoFormat_Base with the FOURCC in Data1 */
static const MP_IMAGE_FORMAT MpImageFormats[] =
{
    { D3DFMT_A1, &MEDIASUBTYPE_RGB1, BI_RGB, 8, 8, 8, { 0 } },
    { MP_FOURCC('4', 'P', 'x', 'x'), &MEDIASUBTYPE_RGB4, BI_RGB, 8, 8, 2, { 0 } },
    { D3DFMT_P8, &MEDIASUBTYPE_RGB8, BI_RGB, 8, 8, 1, { 0 } },
    { D3DFMT_X1R5G5B5, &MEDIASUBTYPE_RGB555, BI_RGB, 16, 16, 1, { 0 } },
    { D3DFMT_A1R5G5B5, &MEDIASUBTYPE_ARGB1555, BI_RGB, 16, 16, 1, { 0 } },
    { D3DFMT_X1R5G5B5, &MEDIASUBTYPE_RGB555, BI_BITFIELDS, 16, 16, 1, { 0x7C00, 0x03E0, 0x001F } },
    { D3DFMT_X8R8G8B8, &MEDIASUBTYPE_RGB32, BI_RGB, 32, 32, 1, { 0 } },
    { D3DFMT_A8R8G8B8, &MEDIASUBTYPE_ARGB32, BI_RGB, 32, 32, 1, { 0 } },
    { D3DFMT_A8R8G8B8, &MEDIASUBTYPE_ARGB32, BI_BITFIELDS, 32, 32, 1, { 0xFF0000, 0x00FF00, 0x0000FF } },
    { D3DFMT_R5G6B5, &MEDIASUBTYPE_RGB565, BI_BITFIELDS, 16, 16, 1, { 0xF800, 0x07E0, 0x001F } },
    { D3DFMT_R8G8B8, &MEDIASUBTYPE_RGB24, BI_RGB, 24, 24, 1, { 0 } },
    { D3DFMT_A4R4G4B4, &MEDIASUBTYPE_ARGB4444, MP_NO_BITMAP_COMPRESSION, 16, 16, 1, { 0 } },
    { D3DFMT_X4R4G4B4, &MEDIASUBTYPE_ARGB4444, MP_NO_BITMAP_COMPRESSION, 16, 16, 1, { 0 } },
    { D3DFMT_A2R10G10B10, &MEDIASUBTYPE_A2R10G10B10, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { D3DFMT_A2B10G10R10, &MEDIASUBTYPE_A2B10G10R10, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { D3DFMT_A16B16G16R16, nullptr, MP_NO_BITMAP_COMPRESSION, 64, 64, 1, { 0 } },
    { D3DFMT_A16B16G16R16F, nullptr, MP_NO_BITMAP_COMPRESSION, 64, 64, 1, { 0 } },
    { D3DFMT_A32B32G32R32F, nullptr, MP_NO_BITMAP_COMPRESSION, 128, 128, 1, { 0 } },
    { D3DFMT_L8, nullptr, MP_NO_BITMAP_COMPRESSION, 8, 8, 1, { 0 } },
    { D3DFMT_L16, nullptr, MP_NO_BITMAP_COMPRESSION, 16, 16, 1, { 0 } },
    { D3DFMT_D16, nullptr, MP_NO_BITMAP_COMPRESSION, 16, 16, 1, { 0 } },
    { D3DFMT_A8B8G8R8, nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { D3DFMT_INDEX32, nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { MP_FOURCC('C', 'R', 'A', 'M'), nullptr, MP_FOURCC('C', 'R', 'A', 'M'), 8, 8, 1, { 0 } },
    { MP_FOURCC('C', 'R', 'A', 'N'), nullptr, MP_FOURCC('C', 'R', 'A', 'M'), 16, 16, 1, { 0 } },
    { MP_FOURCC('M', 'J', 'P', 'G'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 24, 1, { 0 } },
    { MP_FOURCC('I', '4', '2', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('I', 'Y', 'U', 'V'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('N', 'V', '1', '2'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('N', 'V', '2', '4'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('Y', 'V', '1', '2'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('Y', '4', '1', 'P'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('I', 'M', 'C', '2'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('I', 'M', 'C', '4'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('I', 'M', 'C', '1'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 16, 2, { 0 } },
    { MP_FOURCC('I', 'M', 'C', '3'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 16, 2, { 0 } },
    { MP_FOURCC('4', '2', '0', 'O'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 16, 2, { 0 } },
    { MP_FOURCC('S', '3', '4', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 2, { 0 } },
    { MP_FOURCC('P', '0', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 48, 32, 2, { 0 } },
    { MP_FOURCC('P', '0', '1', '6'), nullptr, MP_NO_BITMAP_COMPRESSION, 48, 32, 2, { 0 } },
    { MP_FOURCC('N', 'V', '1', '1'), nullptr, MP_NO_BITMAP_COMPRESSION, 48, 32, 4, { 0 } },
    { MP_FOURCC('Y', '4', '1', '1'), nullptr, MP_NO_BITMAP_COMPRESSION, 48, 48, 4, { 0 } },
    { MP_FOURCC('P', '2', '0', '8'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 16, 2, { 0 } },
    { MP_FOURCC('Y', 'U', 'Y', '2'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 2, { 0 } },
    { MP_FOURCC('U', 'Y', 'V', 'Y'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 2, { 0 } },
    { MP_FOURCC('Y', 'V', 'Y', 'U'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 2, { 0 } },
    { MP_FOURCC('v', '2', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 1024, 1024, 48, { 0 } },
    { MP_FOURCC('H', 'D', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 320, 320, 16, { 0 } },
    { MP_FOURCC('Y', '2', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 64, 64, 2, { 0 } },
    { MP_FOURCC('Y', '2', '1', '6'), nullptr, MP_NO_BITMAP_COMPRESSION, 64, 64, 2, { 0 } },
    { MP_FOURCC('P', '2', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 64, 32, 2, { 0 } },
    { MP_FOURCC('P', '2', '1', '6'), nullptr, MP_NO_BITMAP_COMPRESSION, 64, 32, 2, { 0 } },
    { MP_FOURCC('A', 'Y', 'U', 'V'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { MP_FOURCC('Y', '4', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { MP_FOURCC('Y', '4', '1', '6'), nullptr, MP_NO_BITMAP_COMPRESSION, 64, 64, 1, { 0 } },
    { MP_FOURCC('v', '4', '1', '0'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 1, { 0 } },
    { MP_FOURCC('Y', 'V', 'U', '9'), nullptr, MP_NO_BITMAP_COMPRESSION, 36, 32, 4, { 0 } },
    { MP_FOURCC('Y', '2', '1', '1'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 32, 4, { 0 } },
    { MP_FOURCC('I', 'A', '4', '4'), nullptr, MP_NO_BITMAP_COMPRESSION, 8, 8, 1, { 0 } },
    { MP_FOURCC('A', 'I', '4', '4'), nullptr, MP_NO_BITMAP_COMPRESSION, 8, 8, 1, { 0 } },
    { MP_FOURCC('I', '4', '2', '2'), nullptr, MP_NO_BITMAP_COMPRESSION, 32, 16, 2, { 0 } },
    { MP_FOURCC('I', '4', '4', '4'), nullptr, MP_NO_BITMAP_COMPRESSION, 24, 8, 1, { 0 } },
};

/* Formats with an image table entry that still have no fixed image size */
static const DWORD MpVariableSizeFormats[] =
{
    MP_FOURCC('C', 'R', 'A', 'M'),
    MP_FOURCC('C', 'R', 'A', 'N'),
    MP_FOURCC('M', 'J', 'P', 'G'),
};

/* Bitmap layout of the formats the stride code knows */
#define MP_LAYOUT_ALIGNED       0x01
#define MP_LAYOUT_BOTTOM_UP     0x02
#define MP_LAYOUT_BITFIELDS     0x04

/* RGB formats are DWORD aligned rows stored bottom up */
#define MP_LAYOUT_RGB           (MP_LAYOUT_ALIGNED | MP_LAYOUT_BOTTOM_UP)

typedef struct _MP_BITMAP_LAYOUT
{
    DWORD Fourcc;
    WORD BitCount;
    WORD Flags;
} MP_BITMAP_LAYOUT;

static const MP_BITMAP_LAYOUT MpBitmapLayouts[] =
{
    { D3DFMT_R8G8B8, 24, MP_LAYOUT_RGB },
    { D3DFMT_A8R8G8B8, 32, MP_LAYOUT_RGB },
    { D3DFMT_X8R8G8B8, 32, MP_LAYOUT_RGB },
    { D3DFMT_R5G6B5, 16, MP_LAYOUT_RGB | MP_LAYOUT_BITFIELDS },
    { D3DFMT_X1R5G5B5, 16, MP_LAYOUT_RGB },
    { D3DFMT_A1R5G5B5, 16, MP_LAYOUT_RGB },
    { D3DFMT_A4R4G4B4, 16, MP_LAYOUT_RGB | MP_LAYOUT_BITFIELDS },
    { D3DFMT_R3G3B2, 8, MP_LAYOUT_RGB },
    { D3DFMT_A8, 8, MP_LAYOUT_RGB },
    { D3DFMT_A8R3G3B2, 16, MP_LAYOUT_RGB },
    { D3DFMT_X4R4G4B4, 16, MP_LAYOUT_RGB | MP_LAYOUT_BITFIELDS },
    { D3DFMT_A2B10G10R10, 32, MP_LAYOUT_RGB },
    { D3DFMT_A8B8G8R8, 32, MP_LAYOUT_RGB },
    { D3DFMT_X8B8G8R8, 32, MP_LAYOUT_RGB },
    { D3DFMT_G16R16, 32, MP_LAYOUT_RGB },
    { D3DFMT_A2R10G10B10, 32, MP_LAYOUT_RGB },
    { D3DFMT_A16B16G16R16, 64, MP_LAYOUT_RGB },
    { D3DFMT_A8P8, 16, MP_LAYOUT_RGB },
    { D3DFMT_P8, 8, MP_LAYOUT_RGB },
    { D3DFMT_L8, 8, MP_LAYOUT_RGB },
    { D3DFMT_A8L8, 16, MP_LAYOUT_RGB },
    { D3DFMT_A4L4, 8, MP_LAYOUT_RGB },
    { D3DFMT_D16, 16, MP_LAYOUT_ALIGNED },
    { D3DFMT_L16, 16, MP_LAYOUT_ALIGNED },
    { D3DFMT_INDEX32, 32, MP_LAYOUT_RGB },
    { D3DFMT_R16F, 16, MP_LAYOUT_ALIGNED },
    { D3DFMT_G16R16F, 32, MP_LAYOUT_RGB },
    { D3DFMT_A16B16G16R16F, 64, MP_LAYOUT_RGB },
    { D3DFMT_R32F, 32, MP_LAYOUT_RGB },
    { D3DFMT_G32R32F, 64, MP_LAYOUT_RGB },
    { D3DFMT_A32B32G32R32F, 128, MP_LAYOUT_RGB },
    { MP_FOURCC('Y', 'U', 'Y', '2'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('U', 'Y', 'V', 'Y'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', 'V', 'Y', 'U'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('S', '3', '4', '0'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '4', '1', '1'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('I', 'M', 'C', '1'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('I', 'M', 'C', '3'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('G', 'R', 'G', 'B'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('R', 'G', 'B', 'G'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('C', 'R', 'A', 'N'), 16, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('C', 'R', 'A', 'M'), 8, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '2', '1', '1'), 8, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('I', 'A', '4', '4'), 8, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('A', 'I', '4', '4'), 8, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('A', 'Y', 'U', 'V'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('v', '4', '1', '0'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '4', '1', '0'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '2', '1', '0'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '2', '1', '6'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('P', '2', '1', '0'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('P', '2', '1', '6'), 32, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('Y', '4', '1', '6'), 64, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('v', '2', '1', '0'), 21, MP_LAYOUT_ALIGNED },
    { MP_FOURCC('N', 'V', '1', '2'), 12, 0 },
    { MP_FOURCC('N', 'V', '2', '1'), 12, 0 },
    { MP_FOURCC('N', 'V', '1', '1'), 12, 0 },
    { MP_FOURCC('N', 'V', '2', '4'), 12, 0 },
    { MP_FOURCC('I', '4', '2', '0'), 12, 0 },
    { MP_FOURCC('I', 'Y', 'U', 'V'), 12, 0 },
    { MP_FOURCC('Y', 'V', '1', '2'), 12, 0 },
    { MP_FOURCC('I', 'M', 'C', '2'), 12, 0 },
    { MP_FOURCC('I', 'M', 'C', '4'), 12, 0 },
    { MP_FOURCC('Y', '4', '1', 'P'), 12, 0 },
    { MP_FOURCC('4', '2', '0', 'O'), 12, 0 },
    { MP_FOURCC('I', '4', '2', '2'), 16, 0 },
    { MP_FOURCC('Y', 'V', 'U', '9'), 9, 0 },
    { MP_FOURCC('P', '0', '1', '0'), 24, 0 },
    { MP_FOURCC('P', '0', '1', '6'), 24, 0 },
    { MP_FOURCC('I', '4', '4', '4'), 24, 0 },
    { MP_FOURCC('M', 'J', 'P', 'G'), 24, 0 },
};

/* Formats whose first plane holds 16 bit or 8 bit samples whatever the bit count says */
static const DWORD MpWideLumaFormats[] =
{
    MP_FOURCC('P', '0', '1', '0'),
    MP_FOURCC('P', '0', '1', '6'),
    MP_FOURCC('P', '2', '1', '0'),
    MP_FOURCC('P', '2', '1', '6'),
};

static const DWORD MpByteLumaFormats[] =
{
    MP_FOURCC('I', '4', '2', '2'),
    MP_FOURCC('I', '4', '4', '4'),
};

static
BOOLEAN
MpIsInList(
    _In_ DWORD Fourcc,
    _In_reads_(Count) const DWORD* List,
    _In_ SIZE_T Count)
{
    SIZE_T Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (List[Index] == Fourcc)
            return TRUE;
    }
    return FALSE;
}

const MP_IMAGE_FORMAT*
MpFindImageFormat(
    _In_ DWORD Fourcc)
{
    for (const MP_IMAGE_FORMAT& Each : MpImageFormats)
    {
        if (Each.Fourcc == Fourcc)
            return &Each;
    }
    return nullptr;
}

const MP_IMAGE_FORMAT*
MpFindBitmapFormat(
    _In_ const BITMAPINFOHEADER* Header,
    _In_ UINT32 HeaderSize)
{
    const DWORD* Masks = reinterpret_cast<const DWORD*>(Header + 1);

    for (const MP_IMAGE_FORMAT& Each : MpImageFormats)
    {
        if (Each.Compression == MP_NO_BITMAP_COMPRESSION || Each.Compression != Header->biCompression ||
            Each.GroupBits / Each.GroupPixels != Header->biBitCount)
        {
            continue;
        }

        if (Header->biCompression == BI_BITFIELDS)
        {
            if (HeaderSize < sizeof(*Header) + 3 * sizeof(DWORD))
                return nullptr;
            if (Masks[0] != Each.Masks[0] || Masks[1] != Each.Masks[1] || Masks[2] != Each.Masks[2])
                continue;
        }
        return &Each;
    }
    return nullptr;
}

HRESULT
MpGetImageSize(
    _In_ DWORD Fourcc,
    _In_ UINT32 Width,
    _In_ UINT32 Height,
    _Out_ UINT32* Size)
{
    const MP_IMAGE_FORMAT* Format;
    UINT64 RowBits;
    UINT64 Total;
    UINT32 RowBytes;
    UINT32 Remainder;

    *Size = 0;
    if (MpIsInList(Fourcc, MpVariableSizeFormats, _countof(MpVariableSizeFormats)))
        return S_OK;

    Format = MpFindImageFormat(Fourcc);
    if (Format == nullptr)
        return S_OK;

    /* Widths round up to whole pixel groups, so a 4:2:0 row of 641 pixels is sized as 642 */
    Remainder = Width % Format->GroupPixels;
    if (Remainder != 0)
    {
        if (Width + (Format->GroupPixels - Remainder) < Width)
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        Width += Format->GroupPixels - Remainder;
    }

    RowBits = static_cast<UINT64>(Format->GroupBits) * Width;
    if (RowBits > MAXUINT32)
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);

    RowBytes = static_cast<UINT32>(RowBits) / (Format->GroupPixels * 8);
    if (Format->Compression == BI_RGB || Format->Compression == BI_BITFIELDS)
    {
        if (RowBytes + 3 < RowBytes)
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        RowBytes = (RowBytes + 3) & ~3U;
    }

    Total = static_cast<UINT64>(RowBytes) * Height;
    if (Total > MAXUINT32)
    {
        *Size = MAXUINT32;
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    }

    *Size = static_cast<UINT32>(Total);
    return S_OK;
}

static
const MP_BITMAP_LAYOUT*
MpFindBitmapLayout(
    _In_ DWORD Fourcc)
{
    for (const MP_BITMAP_LAYOUT& Each : MpBitmapLayouts)
    {
        if (Each.Fourcc == Fourcc)
            return &Each;
    }
    return nullptr;
}

BOOLEAN
MpGetBitmapLayout(
    _In_ DWORD Fourcc,
    _Out_ DWORD* Compression,
    _Out_ DWORD* BitCount)
{
    const MP_BITMAP_LAYOUT* Layout = MpFindBitmapLayout(Fourcc);

    *Compression = Fourcc;
    *BitCount = 0;
    if (Layout == nullptr)
        return FALSE;

    *BitCount = Layout->BitCount;
    if ((Layout->Flags & MP_LAYOUT_BITFIELDS) != 0)
        *Compression = BI_BITFIELDS;
    else if ((Layout->Flags & MP_LAYOUT_BOTTOM_UP) != 0)
        *Compression = BI_RGB;
    else if (Fourcc == MP_FOURCC('C', 'R', 'A', 'N'))
        *Compression = MP_FOURCC('C', 'R', 'A', 'M');
    return TRUE;
}

LONG
MpGetBitmapStride(
    _In_ DWORD Fourcc,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _Out_opt_ DWORD* PlaneSize)
{
    const MP_BITMAP_LAYOUT* Layout = MpFindBitmapLayout(Fourcc);
    DWORD BitCount = Layout != nullptr ? Layout->BitCount : 0;
    DWORD Flags = Layout != nullptr ? Layout->Flags : 0;
    DWORD Stride;
    DWORD Plane;

    if ((BitCount % 8) == 0 && !MpIsInList(Fourcc, MpWideLumaFormats, _countof(MpWideLumaFormats)) &&
        !MpIsInList(Fourcc, MpByteLumaFormats, _countof(MpByteLumaFormats)))
    {
        /* Packed formats: every row holds whole pixels */
        if ((Flags & MP_LAYOUT_ALIGNED) != 0)
            Stride = ((BitCount / 8) * Width + 3) & ~3U;
        else
            Stride = BitCount * Width / 8;
        Plane = Stride * Height;
    }
    else
    {
        /* Planar formats: the stride is that of the first plane, the size covers all of them */
        if (MpIsInList(Fourcc, MpWideLumaFormats, _countof(MpWideLumaFormats)))
            Stride = Width * 2;
        else if (MpIsInList(Fourcc, MpByteLumaFormats, _countof(MpByteLumaFormats)))
            Stride = Width;
        else if (Fourcc == MP_FOURCC('Y', '4', '1', 'P'))
            Stride = Width * 3 / 2;
        else
            Stride = (BitCount & ~7U) * Width / 8;
        Plane = BitCount * Width * Height / 8;
    }

    if (PlaneSize != nullptr)
        *PlaneSize = Plane;
    if ((Flags & MP_LAYOUT_BOTTOM_UP) != 0)
        return -static_cast<LONG>(Stride);
    return static_cast<LONG>(Stride);
}

BOOLEAN
MpIsFourccSubtype(
    _In_ REFGUID Subtype)
{
    return memcmp(&Subtype.Data2, &MFVideoFormat_Base.Data2, sizeof(GUID) - sizeof(Subtype.Data1)) == 0;
}

/* Maps the DirectShow RGB subtypes to the D3D format based ones, leaving others alone */
static
GUID
MpGetMfSubtypeFromAmSubtype(
    _In_ REFGUID Subtype)
{
    GUID Result;

    for (const MP_IMAGE_FORMAT& Each : MpImageFormats)
    {
        if (Each.AmSubtype == nullptr)
            break;
        if (IsEqualGUID(*Each.AmSubtype, Subtype))
        {
            Result = MFVideoFormat_Base;
            Result.Data1 = Each.Fourcc;
            return Result;
        }
    }
    return Subtype;
}

DWORD
MpGetFourccFromSubtype(
    _In_ REFGUID Subtype)
{
    GUID Mapped;

    if (MpIsFourccSubtype(Subtype))
        return Subtype.Data1;

    Mapped = MpGetMfSubtypeFromAmSubtype(Subtype);
    return MpIsFourccSubtype(Mapped) ? Mapped.Data1 : 0;
}

GUID
MpGetAmSubtypeFromFourcc(
    _In_ DWORD Fourcc)
{
    const MP_IMAGE_FORMAT* Format;
    GUID Result = MFVideoFormat_Base;

    if (Fourcc == 0)
        return GUID_NULL;

    Format = MpFindImageFormat(Fourcc);
    if (Format != nullptr && Format->AmSubtype != nullptr)
        return *Format->AmSubtype;

    Result.Data1 = Fourcc;
    return Result;
}

EXTERN_C
GUID
WINAPI
GetAMSubtypeFromD3DFormat(
    _In_ DWORD Format)
{
    return MpGetAmSubtypeFromFourcc(Format);
}

EXTERN_C
DWORD
WINAPI
GetD3DFormatFromMFSubtype(
    _In_ REFGUID Subtype)
{
    return MpGetFourccFromSubtype(Subtype);
}

STDAPI
MFCalculateImageSize(
    _In_ REFGUID guidSubtype,
    _In_ UINT32 unWidth,
    _In_ UINT32 unHeight,
    _Out_ UINT32* pcbImageSize)
{
    DWORD Fourcc = MpGetFourccFromSubtype(guidSubtype);
    HRESULT hr;

    *pcbImageSize = 0;
    if (Fourcc != 0)
    {
        hr = MpGetImageSize(Fourcc, unWidth, unHeight, pcbImageSize);
        if (FAILED(hr))
            return hr;
    }
    return *pcbImageSize != 0 ? S_OK : E_INVALIDARG;
}

STDAPI
MFCalculateBitmapImageSize(
    _In_reads_bytes_(cbBufSize) const BITMAPINFOHEADER* pBMIH,
    _In_ UINT32 cbBufSize,
    _Out_ UINT32* pcbImageSize,
    _Out_opt_ BOOL* pbKnown)
{
    const MP_IMAGE_FORMAT* Format;
    DWORD Fourcc;
    BOOL Known;

    if (cbBufSize < sizeof(*pBMIH))
        return E_INVALIDARG;

    if (pBMIH->biCompression == BI_RGB || pBMIH->biCompression == BI_BITFIELDS ||
        pBMIH->biCompression == MP_FOURCC('C', 'R', 'A', 'M'))
    {
        Format = MpFindBitmapFormat(pBMIH, cbBufSize);
        if (Format == nullptr)
            return E_INVALIDARG;
        Fourcc = Format->Fourcc;
        Known = TRUE;
    }
    else
    {
        Fourcc = pBMIH->biCompression;
        Known = MpFindImageFormat(Fourcc) != nullptr;
    }

    if (pbKnown != nullptr)
        *pbKnown = Known;
    if (!Known)
    {
        *pcbImageSize = pBMIH->biSizeImage;
        return S_OK;
    }

    return MpGetImageSize(Fourcc, pBMIH->biWidth < 0 ? -pBMIH->biWidth : pBMIH->biWidth,
                          pBMIH->biHeight < 0 ? -pBMIH->biHeight : pBMIH->biHeight, pcbImageSize);
}

STDAPI
MFGetStrideForBitmapInfoHeader(
    _In_ DWORD format,
    _In_ DWORD dwWidth,
    _Out_ LONG* pStride)
{
    if (pStride == nullptr)
        return E_POINTER;

    *pStride = MpGetBitmapStride(format, dwWidth, 0, nullptr);
    return *pStride != 0 ? S_OK : MF_E_INVALIDMEDIATYPE;
}

STDAPI
MFGetPlaneSize(
    _In_ DWORD format,
    _In_ DWORD dwWidth,
    _In_ DWORD dwHeight,
    _Out_ DWORD* pdwPlaneSize)
{
    if (pdwPlaneSize == nullptr)
        return E_POINTER;

    MpGetBitmapStride(format, dwWidth, dwHeight, pdwPlaneSize);
    return S_OK;
}

/* The D3D9 and DXGI formats that stand for each other, the first match winning either way */
static const struct
{
    DXGI_FORMAT Dxgi;
    DWORD Dx9;
} MpDxgiFormats[] =
{
    { DXGI_FORMAT_420_OPAQUE, MP_FOURCC('4', '2', '0', 'O') },
    { DXGI_FORMAT_NV12, MP_FOURCC('N', 'V', '1', '2') },
    { DXGI_FORMAT_B8G8R8A8_UNORM, D3DFMT_A8R8G8B8 },
    { DXGI_FORMAT_B8G8R8X8_UNORM, D3DFMT_X8R8G8B8 },
    { DXGI_FORMAT_R8G8B8A8_UNORM, D3DFMT_A8B8G8R8 },
    { DXGI_FORMAT_AYUV, MP_FOURCC('A', 'Y', 'U', 'V') },
    { DXGI_FORMAT_YUY2, MP_FOURCC('Y', 'U', 'Y', '2') },
    { DXGI_FORMAT_NV11, MP_FOURCC('N', 'V', '1', '1') },
    { DXGI_FORMAT_AI44, MP_FOURCC('A', 'I', '4', '4') },
    { DXGI_FORMAT_IA44, MP_FOURCC('I', 'A', '4', '4') },
    { DXGI_FORMAT_P8, D3DFMT_P8 },
    { DXGI_FORMAT_A8P8, D3DFMT_A8P8 },
    { DXGI_FORMAT_Y410, MP_FOURCC('Y', '4', '1', '0') },
    { DXGI_FORMAT_Y416, MP_FOURCC('Y', '4', '1', '6') },
    { DXGI_FORMAT_P010, MP_FOURCC('P', '0', '1', '0') },
    { DXGI_FORMAT_P016, MP_FOURCC('P', '0', '1', '6') },
    { DXGI_FORMAT_Y210, MP_FOURCC('Y', '2', '1', '0') },
    { DXGI_FORMAT_Y216, MP_FOURCC('Y', '2', '1', '6') },
    { DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, D3DFMT_A8R8G8B8 },
    { DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, D3DFMT_X8R8G8B8 },
    { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3DFMT_A8R8G8B8 },
    { DXGI_FORMAT_R8G8B8A8_SNORM, D3DFMT_Q8W8V8U8 },
    { DXGI_FORMAT_R16G16_FLOAT, D3DFMT_G16R16F },
    { DXGI_FORMAT_R16G16_UNORM, D3DFMT_G16R16 },
    { DXGI_FORMAT_R16G16_SNORM, D3DFMT_V16U16 },
    { DXGI_FORMAT_R32_FLOAT, D3DFMT_R32F },
    { DXGI_FORMAT_R32_UINT, D3DFMT_INDEX32 },
    { DXGI_FORMAT_R32G32B32A32_FLOAT, D3DFMT_A32B32G32R32F },
    { DXGI_FORMAT_R16G16B16A16_FLOAT, D3DFMT_A16B16G16R16F },
    { DXGI_FORMAT_R16G16B16A16_SNORM, D3DFMT_Q16W16V16U16 },
    { DXGI_FORMAT_R16G16B16A16_UNORM, D3DFMT_A16B16G16R16 },
    { DXGI_FORMAT_R32G32_FLOAT, D3DFMT_G32R32F },
    { DXGI_FORMAT_R10G10B10A2_UNORM, D3DFMT_A2B10G10R10 },
    { DXGI_FORMAT_R16_FLOAT, D3DFMT_R16F },
    { DXGI_FORMAT_R16_UNORM, D3DFMT_L16 },
    { DXGI_FORMAT_R16_UNORM, D3DFMT_D16 },
    { DXGI_FORMAT_D16_UNORM, D3DFMT_D16_LOCKABLE },
    { DXGI_FORMAT_D32_FLOAT, D3DFMT_D32F_LOCKABLE },
    { DXGI_FORMAT_R8G8_SNORM, D3DFMT_V8U8 },
    { DXGI_FORMAT_R8_UNORM, D3DFMT_L8 },
    { DXGI_FORMAT_A8_UNORM, D3DFMT_A8 },
    { DXGI_FORMAT_BC1_UNORM, D3DFMT_DXT1 },
    { DXGI_FORMAT_BC1_UNORM_SRGB, D3DFMT_DXT1 },
    { DXGI_FORMAT_BC2_UNORM, D3DFMT_DXT2 },
    { DXGI_FORMAT_BC2_UNORM_SRGB, D3DFMT_DXT2 },
    { DXGI_FORMAT_BC3_UNORM, D3DFMT_DXT4 },
    { DXGI_FORMAT_BC3_UNORM_SRGB, D3DFMT_DXT4 },
    { DXGI_FORMAT_D24_UNORM_S8_UINT, D3DFMT_D24S8 },
};

STDAPI_(DXGI_FORMAT)
MFMapDX9FormatToDXGIFormat(
    _In_ DWORD dx9)
{
    for (const auto& Each : MpDxgiFormats)
    {
        if (Each.Dx9 == dx9)
            return Each.Dxgi;
    }
    return DXGI_FORMAT_UNKNOWN;
}

STDAPI_(DWORD)
MFMapDXGIFormatToDX9Format(
    _In_ DXGI_FORMAT dx11)
{
    for (const auto& Each : MpDxgiFormats)
    {
        if (Each.Dxgi == dx11)
            return Each.Dx9;
    }
    return 0;
}

STDAPI
MFCopyImage(
    _Out_writes_bytes_(_Inexpressible_(abs(lDestStride) * dwLines)) BYTE* pDest,
    _In_ LONG lDestStride,
    _In_reads_bytes_(_Inexpressible_(abs(lSrcStride) * dwLines)) const BYTE* pSrc,
    _In_ LONG lSrcStride,
    _Out_range_(<=, _Inexpressible_(abs(lDestStride))) DWORD dwWidthInBytes,
    _In_ DWORD dwLines)
{
    DWORD Line;

    if (dwWidthInBytes == 0)
        return S_OK;

    for (Line = 0; Line < dwLines; Line++)
    {
        memcpy(pDest, pSrc, dwWidthInBytes);
        pDest += lDestStride;
        pSrc += lSrcStride;
    }
    return S_OK;
}

/* Half floats follow the old XNA math rules: no infinities, and too large values become 0x7FFF */
static
WORD
MpFloatToHalf(
    _In_ float Value)
{
    UINT32 Bits;
    UINT32 Sign;
    UINT32 Magnitude;
    UINT32 Shift;
    WORD Result;

    memcpy(&Bits, &Value, sizeof(Bits));
    Sign = (Bits >> 16) & 0x8000;
    Magnitude = Bits & 0x7FFFFFFF;

    if (Magnitude > 0x47FFEFFF)
        return static_cast<WORD>(0x7FFF | Sign);

    if (Magnitude < 0x38800000)
    {
        /* Becomes a denormal half, the shift wraps the way an x86 shift count does */
        Shift = (113 - (Magnitude >> 23)) & 31;
        Magnitude = (0x800000 | (Magnitude & 0x7FFFFF)) >> Shift;
    }
    else
    {
        Magnitude += 0xC8000000;
    }

    Result = static_cast<WORD>(((Magnitude + 0x0FFF + ((Magnitude >> 13) & 1)) >> 13) & 0x7FFF);
    return static_cast<WORD>(Result | Sign);
}

static
float
MpHalfToFloat(
    _In_ WORD Value)
{
    UINT32 Mantissa = Value & 0x3FF;
    UINT32 Exponent;
    UINT32 Bits;
    float Result;

    if ((Value & 0x7C00) != 0)
    {
        Exponent = (Value >> 10) & 0x1F;
    }
    else if (Mantissa != 0)
    {
        /* Denormal halves are normal floats */
        Exponent = 1;
        do
        {
            Exponent--;
            Mantissa <<= 1;
        } while ((Mantissa & 0x400) == 0);
        Mantissa &= 0x3FF;
    }
    else
    {
        Exponent = static_cast<UINT32>(-112);
    }

    Bits = (static_cast<UINT32>(Value & 0x8000) << 16) | ((Exponent + 112) << 23) | (Mantissa << 13);
    memcpy(&Result, &Bits, sizeof(Result));
    return Result;
}

STDAPI
MFConvertFromFP16Array(
    _Out_writes_(dwCount) float* pDest,
    _In_reads_(dwCount) const WORD* pSrc,
    DWORD dwCount)
{
    DWORD Index;

    for (Index = 0; Index < dwCount; Index++)
        pDest[Index] = MpHalfToFloat(pSrc[Index]);
    return S_OK;
}

STDAPI
MFConvertToFP16Array(
    _Out_writes_(dwCount) WORD* pDest,
    _In_reads_(dwCount) const float* pSrc,
    DWORD dwCount)
{
    DWORD Index;

    for (Index = 0; Index < dwCount; Index++)
        pDest[Index] = MpFloatToHalf(pSrc[Index]);
    return S_OK;
}

/* The rates Windows snaps to, with the time per frame it gives each */
static const struct
{
    UINT64 Duration;
    UINT32 Numerator;
    UINT32 Denominator;
    double FramesPerSecond;
} MpStandardRates[] =
{
    { 166833, 60000, 1001, 59.94 },
    { 333667, 30000, 1001, 29.97 },
    { 417188, 24000, 1001, 23.976 },
    { 166667, 60, 1, 60.0 },
    { 333333, 30, 1, 30.0 },
    { 200000, 50, 1, 50.0 },
    { 400000, 25, 1, 25.0 },
    { 416667, 24, 1, 24.0 },
    { 666667, 15, 1, 15.0 },
};

/* How far a rate or a time per frame may be from a standard one and still snap to it */
#define MP_RATE_TOLERANCE       0.01
#define MP_DURATION_TOLERANCE   30

UINT64
MpFrameRateToDuration(
    _In_ UINT32 Numerator,
    _In_ UINT32 Denominator)
{
    double Rate;

    if (Numerator == 0 || Denominator == 0)
        return 0;

    Rate = static_cast<double>(Numerator) / static_cast<double>(Denominator);
    for (const auto& Each : MpStandardRates)
    {
        if (Rate >= Each.FramesPerSecond - MP_RATE_TOLERANCE && Each.FramesPerSecond + MP_RATE_TOLERANCE >= Rate)
            return Each.Duration;
    }
    return static_cast<UINT64>(10000000.0 / Rate + 0.5);
}

VOID
MpDurationToFrameRate(
    _In_ UINT64 Duration,
    _Out_ UINT32* Numerator,
    _Out_ UINT32* Denominator)
{
    UINT32 Larger;
    UINT32 Smaller;
    UINT32 Remainder;

    if (Duration == 0)
    {
        *Numerator = 0;
        *Denominator = 0;
        return;
    }

    for (const auto& Each : MpStandardRates)
    {
        if (Duration >= Each.Duration - MP_DURATION_TOLERANCE && Duration <= Each.Duration + MP_DURATION_TOLERANCE)
        {
            *Numerator = Each.Numerator;
            *Denominator = Each.Denominator;
            return;
        }
    }

    /* A frame of ten seconds or more is reported as a tenth of a frame per second */
    if (Duration >= 100000000)
    {
        *Numerator = 1;
        *Denominator = 10;
        return;
    }

    /* Otherwise the exact ratio of 10000000 to the time per frame, reduced */
    Larger = 10000000;
    Smaller = static_cast<UINT32>(Duration);
    if (Smaller > Larger)
    {
        Larger = Smaller;
        Smaller = 10000000;
    }
    while (Smaller != 0)
    {
        Remainder = Larger % Smaller;
        Larger = Smaller;
        Smaller = Remainder;
    }

    *Numerator = 10000000 / Larger;
    *Denominator = static_cast<UINT32>(Duration) / Larger;
}

STDAPI
MFFrameRateToAverageTimePerFrame(
    _In_ UINT32 unNumerator,
    _In_ UINT32 unDenominator,
    _Out_ UINT64* punAverageTimePerFrame)
{
    *punAverageTimePerFrame = MpFrameRateToDuration(unNumerator, unDenominator);
    return S_OK;
}

STDAPI
MFAverageTimePerFrameToFrameRate(
    _In_ UINT64 unAverageTimePerFrame,
    _Out_ UINT32* punNumerator,
    _Out_ UINT32* punDenominator)
{
    MpDurationToFrameRate(unAverageTimePerFrame, punNumerator, punDenominator);
    return S_OK;
}

/* The RGB formats MFIsBottomUpFormat reports, by D3D format; every other format is top down */
static const DWORD MpBottomUpFormats[] =
{
    D3DFMT_A1,
    MP_FOURCC('4', 'P', 'x', 'x'),
    D3DFMT_P8,
    D3DFMT_X1R5G5B5,
    D3DFMT_R5G6B5,
    D3DFMT_R8G8B8,
    D3DFMT_X8R8G8B8,
    D3DFMT_A8R8G8B8,
};

BOOLEAN
MpIsBottomUpFourcc(
    _In_ DWORD Fourcc)
{
    return MpIsInList(Fourcc, MpBottomUpFormats, _countof(MpBottomUpFormats));
}

DWORD
MpGetFormatStride(
    _In_opt_ const MP_IMAGE_FORMAT* Format,
    _In_ UINT32 Width)
{
    UINT32 Rounded;
    DWORD Stride;

    if (Format == nullptr || Width == 0 || MpIsInList(Format->Fourcc, MpVariableSizeFormats,
                                                      _countof(MpVariableSizeFormats)))
    {
        return 0;
    }

    /* Y41P packs eight pixels in twelve bytes, which its table entry does not say */
    Rounded = (Width + Format->GroupPixels - 1) / Format->GroupPixels * Format->GroupPixels;
    if (Format->Fourcc == MP_FOURCC('Y', '4', '1', 'P'))
        Stride = Rounded * 3 / 2;
    else
        Stride = Rounded * Format->BitCount / (Format->GroupPixels * 8);

    if (Format->Compression == BI_RGB || Format->Compression == BI_BITFIELDS)
        Stride = (Stride + 3) & ~3U;
    return Stride;
}

EXTERN_C
HRESULT
WINAPI
MFIsBottomUpFormat(
    _In_ IMFMediaType* MediaType,
    _Out_ BOOL* BottomUp)
{
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    HRESULT hr;

    if (MediaType == nullptr || BottomUp == nullptr)
        return E_POINTER;

    *BottomUp = FALSE;
    hr = MediaType->GetMajorType(&Major);
    if (FAILED(hr))
        return hr;
    if (!IsEqualGUID(Major, MFMediaType_Video))
        return E_INVALIDARG;

    hr = MediaType->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (FAILED(hr))
        return hr;

    if (MpIsFourccSubtype(Subtype) && MpIsInList(Subtype.Data1, MpBottomUpFormats, _countof(MpBottomUpFormats)))
        *BottomUp = TRUE;
    return S_OK;
}

/* Checks the header size, palette and masks a BITMAPINFOHEADER claims against the bytes there are */
static
HRESULT
MpValidateBitmapHeader(
    _In_reads_bytes_(Size) const BITMAPINFOHEADER* Header,
    _In_ UINT32 Size)
{
    UINT32 Needed = sizeof(*Header);
    UINT32 Colors = 0;

    if (Size < sizeof(*Header) || Header->biSize < sizeof(*Header) || Header->biSize - sizeof(*Header) > 0x3FD8)
        return MF_E_INVALIDMEDIATYPE;

    if (Header->biBitCount >= 1 && Header->biBitCount <= 8 && Header->biCompression == BI_RGB)
        Colors = Header->biClrUsed != 0 ? Header->biClrUsed : 1U << Header->biBitCount;
    else
        Colors = Header->biClrUsed;

    if (Colors != 0)
    {
        if (Colors > 256)
            return MF_E_INVALIDMEDIATYPE;
        Needed += Colors * sizeof(RGBQUAD);
    }
    if (Header->biCompression == BI_BITFIELDS)
        Needed += 3 * sizeof(DWORD);
    Needed += Header->biSize - sizeof(*Header);

    return Size >= Needed ? S_OK : MF_E_INVALIDMEDIATYPE;
}

/* The largest format block extra Windows accepts, for sequence headers and cbSize */
#define MP_MAX_FORMAT_EXTRA     0x4000

STDAPI
MFValidateMediaTypeSize(
    _In_ GUID FormatType,
    _In_reads_bytes_opt_(cbSize) UINT8* pBlock,
    _In_ UINT32 cbSize)
{
    if (IsEqualGUID(FormatType, FORMAT_None) || IsEqualGUID(FormatType, GUID_NULL))
        return S_OK;

    if (IsEqualGUID(FormatType, FORMAT_VideoInfo))
    {
        if (pBlock == nullptr || cbSize < sizeof(VIDEOINFOHEADER))
            return MF_E_INVALIDMEDIATYPE;
        return MpValidateBitmapHeader(&reinterpret_cast<VIDEOINFOHEADER*>(pBlock)->bmiHeader,
                                      cbSize - FIELD_OFFSET(VIDEOINFOHEADER, bmiHeader));
    }

    if (IsEqualGUID(FormatType, FORMAT_VideoInfo2))
    {
        if (pBlock == nullptr || cbSize < sizeof(VIDEOINFOHEADER2))
            return MF_E_INVALIDMEDIATYPE;
        return MpValidateBitmapHeader(&reinterpret_cast<VIDEOINFOHEADER2*>(pBlock)->bmiHeader,
                                      cbSize - FIELD_OFFSET(VIDEOINFOHEADER2, bmiHeader));
    }

    if (IsEqualGUID(FormatType, FORMAT_MPEGVideo))
    {
        const MPEG1VIDEOINFO* Info = reinterpret_cast<const MPEG1VIDEOINFO*>(pBlock);

        if (pBlock == nullptr || cbSize < FIELD_OFFSET(MPEG1VIDEOINFO, bSequenceHeader) ||
            Info->cbSequenceHeader > MP_MAX_FORMAT_EXTRA ||
            cbSize < FIELD_OFFSET(MPEG1VIDEOINFO, bSequenceHeader) + Info->cbSequenceHeader)
        {
            return MF_E_INVALIDMEDIATYPE;
        }
        return MpValidateBitmapHeader(&Info->hdr.bmiHeader, sizeof(BITMAPINFOHEADER));
    }

    if (IsEqualGUID(FormatType, FORMAT_MPEG2Video))
    {
        const MPEG2VIDEOINFO* Info = reinterpret_cast<const MPEG2VIDEOINFO*>(pBlock);

        if (pBlock == nullptr || cbSize < FIELD_OFFSET(MPEG2VIDEOINFO, dwSequenceHeader) ||
            Info->cbSequenceHeader > MP_MAX_FORMAT_EXTRA ||
            cbSize < FIELD_OFFSET(MPEG2VIDEOINFO, dwSequenceHeader) + Info->cbSequenceHeader)
        {
            return MF_E_INVALIDMEDIATYPE;
        }
        return MpValidateBitmapHeader(&Info->hdr.bmiHeader, sizeof(BITMAPINFOHEADER));
    }

    if (IsEqualGUID(FormatType, FORMAT_WaveFormatEx))
    {
        const WAVEFORMATEX* Wave = reinterpret_cast<const WAVEFORMATEX*>(pBlock);

        if (pBlock == nullptr || cbSize < sizeof(*Wave) || Wave->cbSize > MP_MAX_FORMAT_EXTRA ||
            cbSize < sizeof(*Wave) + Wave->cbSize)
        {
            return MF_E_INVALIDMEDIATYPE;
        }
        return S_OK;
    }

    if (IsEqualGUID(FormatType, FORMAT_MFVideoFormat))
    {
        const MFVIDEOFORMAT* Video = reinterpret_cast<const MFVIDEOFORMAT*>(pBlock);
        UINT32 Needed;

        if (pBlock == nullptr || cbSize < FIELD_OFFSET(MFVIDEOFORMAT, surfaceInfo.PaletteEntries) ||
            Video->dwSize < FIELD_OFFSET(MFVIDEOFORMAT, surfaceInfo.PaletteEntries) ||
            Video->dwSize > MP_MAX_FORMAT_EXTRA || Video->surfaceInfo.PaletteEntries > 256)
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        Needed = FIELD_OFFSET(MFVIDEOFORMAT, surfaceInfo.PaletteEntries) +
                 Video->surfaceInfo.PaletteEntries * sizeof(MFPaletteEntry);
        if (cbSize < Needed || Video->dwSize < Needed || cbSize < Video->dwSize)
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }

    if (IsEqualGUID(FormatType, FORMAT_DvInfo))
    {
        if (pBlock == nullptr || cbSize < sizeof(DVINFO))
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }

    if (IsEqualGUID(FormatType, FORMAT_MPEGStreams))
    {
        const AM_MPEGSYSTEMTYPE* System = reinterpret_cast<const AM_MPEGSYSTEMTYPE*>(pBlock);
        const BYTE* Stream;
        UINT32 Offset = FIELD_OFFSET(AM_MPEGSYSTEMTYPE, Streams);
        UINT32 Length;
        DWORD Index;

        if (pBlock == nullptr || cbSize < Offset || System->cStreams > 0x400)
            return MF_E_INVALIDMEDIATYPE;

        /* Each stream type carries its own format block, padded to 8 bytes */
        Stream = pBlock + Offset;
        for (Index = 0; Index < System->cStreams; Index++)
        {
            const AM_MPEGSTREAMTYPE* Each = reinterpret_cast<const AM_MPEGSTREAMTYPE*>(Stream);

            if (cbSize < Offset + FIELD_OFFSET(AM_MPEGSTREAMTYPE, bFormat) || Each->mt.cbFormat > MP_MAX_FORMAT_EXTRA)
                return MF_E_INVALIDMEDIATYPE;
            Length = FIELD_OFFSET(AM_MPEGSTREAMTYPE, bFormat) + Each->mt.cbFormat;
            if (cbSize < Offset + Length)
                return MF_E_INVALIDMEDIATYPE;
            Length = (Length + 7) & ~7U;
            Offset += Length;
            Stream += Length;
        }
        return S_OK;
    }

    return MF_E_UNSUPPORTED_FORMAT;
}
