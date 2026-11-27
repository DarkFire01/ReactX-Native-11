/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the media type part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* What the image size code knows about one uncompressed format */
typedef struct _MP_IMAGE_FORMAT
{
    DWORD Fourcc;
    const GUID* AmSubtype;
    DWORD Compression;
    DWORD GroupBits;
    DWORD BitCount;
    DWORD GroupPixels;
    DWORD Masks[3];
} MP_IMAGE_FORMAT;

/* The compression a format has no BITMAPINFOHEADER form for */
#define MP_NO_BITMAP_COMPRESSION    0xFFFFFFFF

const MP_IMAGE_FORMAT*
MpFindImageFormat(
    _In_ DWORD Fourcc);

/* The first image format whose compression and bit count a bitmap header names */
const MP_IMAGE_FORMAT*
MpFindBitmapFormat(
    _In_ const BITMAPINFOHEADER* Header,
    _In_ UINT32 HeaderSize);

/* Bytes of an image of the format, zero when the format has no fixed size */
HRESULT
MpGetImageSize(
    _In_ DWORD Fourcc,
    _In_ UINT32 Width,
    _In_ UINT32 Height,
    _Out_ UINT32* Size);

/* The first plane's stride, negative for bottom up formats, and the size of the whole image */
LONG
MpGetBitmapStride(
    _In_ DWORD Fourcc,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _Out_opt_ DWORD* PlaneSize);

/* How a format appears in a BITMAPINFOHEADER, FALSE for formats the stride code does not know */
BOOLEAN
MpGetBitmapLayout(
    _In_ DWORD Fourcc,
    _Out_ DWORD* Compression,
    _Out_ DWORD* BitCount);

/* TRUE for the RGB formats stored bottom up by default */
BOOLEAN
MpIsBottomUpFourcc(
    _In_ DWORD Fourcc);

/* Bytes in a row of the first plane, DWORD aligned for the formats a BITMAPINFOHEADER can name */
DWORD
MpGetFormatStride(
    _In_opt_ const MP_IMAGE_FORMAT* Format,
    _In_ UINT32 Width);

/* The D3D format or FOURCC behind a subtype, zero when there is none */
DWORD
MpGetFourccFromSubtype(
    _In_ REFGUID Subtype);

/* The subtype for a D3D format or FOURCC, using the DirectShow GUID for the RGB formats */
GUID
MpGetAmSubtypeFromFourcc(
    _In_ DWORD Fourcc);

/* TRUE when the subtype is MFVideoFormat_Base with a FOURCC or D3D format in place */
BOOLEAN
MpIsFourccSubtype(
    _In_ REFGUID Subtype);

/* Rate and time per frame conversions that MFFrameRateToAverageTimePerFrame and its inverse use */
UINT64
MpFrameRateToDuration(
    _In_ UINT32 Numerator,
    _In_ UINT32 Denominator);

VOID
MpDurationToFrameRate(
    _In_ UINT64 Duration,
    _Out_ UINT32* Numerator,
    _Out_ UINT32* Denominator);

/* Media type objects */
typedef enum _MP_MEDIA_TYPE_KIND
{
    MpMediaTypePlain,
    MpMediaTypeAudio,
    MpMediaTypeVideo,
} MP_MEDIA_TYPE_KIND;

HRESULT
MpCreateMediaTypeOfKind(
    _In_ MP_MEDIA_TYPE_KIND Kind,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* MFInitAMMediaTypeFromMFMediaType with a stride that replaces MF_MT_DEFAULT_STRIDE when UseStride is set */
HRESULT
MpInitAmMediaType(
    _In_ IMFMediaType* Type,
    _In_ GUID FormatType,
    _In_ LONG Stride,
    _In_ BOOLEAN UseStride,
    _Inout_ AM_MEDIA_TYPE* AmType);

/* Frees an AM_MEDIA_TYPE this module allocated, structure included */
VOID
MpFreeAmMediaType(
    _In_opt_ AM_MEDIA_TYPE* Type);

/* MFVIDEOFORMAT conversions, shared with the video media type object */
HRESULT
MpCreateVideoFormat(
    _In_ IMFMediaType* Type,
    _Outptr_ MFVIDEOFORMAT** Format,
    _Out_ UINT32* Size);

HRESULT
MpInitFromVideoFormat(
    _In_ IMFMediaType* Type,
    _In_reads_bytes_(Size) const MFVIDEOFORMAT* Format,
    _In_ UINT32 Size);

/* WAVEFORMATEX conversions, shared with the audio media type object */
HRESULT
MpCreateWaveFormat(
    _In_ IMFMediaType* Type,
    _Outptr_ WAVEFORMATEX** Format,
    _Out_opt_ UINT32* Size,
    _In_ UINT32 Flags);

HRESULT
MpInitFromWaveFormat(
    _In_ IMFMediaType* Type,
    _In_reads_bytes_(Size) const WAVEFORMATEX* Format,
    _In_ UINT32 Size);
