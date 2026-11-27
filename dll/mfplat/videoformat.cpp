/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MFVIDEOFORMAT and its conversions to and from media types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mtpriv.hpp"

/* Bytes of the fixed part of an MFVIDEOFORMAT, which holds one palette entry */
#define MP_VIDEO_FORMAT_SIZE    sizeof(MFVIDEOFORMAT)

/* The VideoFlags bits the media type attributes map to */
#define MP_FLAGS_PAD_SHIFT      0
#define MP_FLAGS_HINT_SHIFT     2
#define MP_FLAGS_DRM_SHIFT      5

static
UINT32
MpGetUInt32(
    _In_ IMFAttributes* Attributes,
    _In_ REFGUID Key,
    _In_ UINT32 Default)
{
    UINT32 Value;

    return SUCCEEDED(Attributes->GetUINT32(Key, &Value)) ? Value : Default;
}

static
VOID
MpGetArea(
    _In_ IMFAttributes* Attributes,
    _In_ REFGUID Key,
    _Out_ MFVideoArea* Area)
{
    UINT32 Size = 0;

    if (FAILED(Attributes->GetBlob(Key, reinterpret_cast<UINT8*>(Area), sizeof(*Area), &Size)) ||
        Size != sizeof(*Area))
    {
        ZeroMemory(Area, sizeof(*Area));
    }
}

/* The FOURCC an MFVIDEOFORMAT describes when it is an uncompressed format, else zero */
static
DWORD
MpGetUncompressedFourcc(
    _In_ REFGUID Subtype)
{
    DWORD Fourcc = MpGetFourccFromSubtype(Subtype);
    UINT32 Size = 0;

    if (Fourcc == 0 || MpFindImageFormat(Fourcc) == nullptr)
        return 0;

    /* Formats like MJPG have a table entry but no fixed image size */
    if (FAILED(MpGetImageSize(Fourcc, 2, 2, &Size)) || Size == 0)
        return 0;
    return Fourcc;
}

HRESULT
MpCreateVideoFormat(
    _In_ IMFMediaType* Type,
    _Outptr_ MFVIDEOFORMAT** Result,
    _Out_ UINT32* ResultSize)
{
    MFVIDEOFORMAT* Format;
    UINT32 PaletteSize = 0;
    UINT32 UserSize = 0;
    UINT32 Entries;
    UINT32 Size;
    UINT32 Drm;
    INT32 Stride;
    UINT64 Packed;
    GUID Subtype = GUID_NULL;

    Type->GetBlobSize(MF_MT_PALETTE, &PaletteSize);
    Type->GetBlobSize(MF_MT_USER_DATA, &UserSize);
    Entries = PaletteSize / sizeof(MFPaletteEntry);

    Size = MP_VIDEO_FORMAT_SIZE + UserSize;
    if (Entries > 1)
        Size += (Entries - 1) * sizeof(MFPaletteEntry);

    Format = static_cast<MFVIDEOFORMAT*>(CoTaskMemAlloc(Size));
    if (Format == nullptr)
        return E_OUTOFMEMORY;
    ZeroMemory(Format, Size);
    Format->dwSize = Size;

    if (SUCCEEDED(Type->GetUINT64(MF_MT_FRAME_SIZE, &Packed)))
    {
        Format->videoInfo.dwWidth = static_cast<DWORD>(Packed >> 32);
        Format->videoInfo.dwHeight = static_cast<DWORD>(Packed);
    }

    Format->videoInfo.PixelAspectRatio.Numerator = 1;
    Format->videoInfo.PixelAspectRatio.Denominator = 1;
    if (SUCCEEDED(Type->GetUINT64(MF_MT_PIXEL_ASPECT_RATIO, &Packed)))
    {
        Format->videoInfo.PixelAspectRatio.Numerator = static_cast<DWORD>(Packed >> 32);
        Format->videoInfo.PixelAspectRatio.Denominator = static_cast<DWORD>(Packed);
    }

    Format->videoInfo.SourceChromaSubsampling =
        static_cast<MFVideoChromaSubsampling>(MpGetUInt32(Type, MF_MT_VIDEO_CHROMA_SITING, 0));
    Format->videoInfo.InterlaceMode = static_cast<MFVideoInterlaceMode>(MpGetUInt32(Type, MF_MT_INTERLACE_MODE, 0));
    Format->videoInfo.TransferFunction =
        static_cast<MFVideoTransferFunction>(MpGetUInt32(Type, MF_MT_TRANSFER_FUNCTION, 0));
    Format->videoInfo.ColorPrimaries = static_cast<MFVideoPrimaries>(MpGetUInt32(Type, MF_MT_VIDEO_PRIMARIES, 0));
    Format->videoInfo.TransferMatrix = static_cast<MFVideoTransferMatrix>(MpGetUInt32(Type, MF_MT_YUV_MATRIX, 0));
    Format->videoInfo.SourceLighting = static_cast<MFVideoLighting>(MpGetUInt32(Type, MF_MT_VIDEO_LIGHTING, 0));
    Format->videoInfo.NominalRange = static_cast<MFNominalRange>(MpGetUInt32(Type, MF_MT_VIDEO_NOMINAL_RANGE, 0));

    if (SUCCEEDED(Type->GetUINT64(MF_MT_FRAME_RATE, &Packed)))
    {
        Format->videoInfo.FramesPerSecond.Numerator = static_cast<DWORD>(Packed >> 32);
        Format->videoInfo.FramesPerSecond.Denominator = static_cast<DWORD>(Packed);
    }

    MpGetArea(Type, MF_MT_GEOMETRIC_APERTURE, &Format->videoInfo.GeometricAperture);
    MpGetArea(Type, MF_MT_MINIMUM_DISPLAY_APERTURE, &Format->videoInfo.MinimumDisplayAperture);
    MpGetArea(Type, MF_MT_PAN_SCAN_APERTURE, &Format->videoInfo.PanScanAperture);

    Format->videoInfo.VideoFlags |= (MpGetUInt32(Type, MF_MT_PAD_CONTROL_FLAGS, 0) & MFVideoFlag_PAD_TO_Mask)
                                    << MP_FLAGS_PAD_SHIFT;
    Format->videoInfo.VideoFlags |= static_cast<UINT64>(MpGetUInt32(Type, MF_MT_SOURCE_CONTENT_HINT, 0) & 7)
                                    << MP_FLAGS_HINT_SHIFT;
    Drm = MpGetUInt32(Type, MF_MT_DRM_FLAGS, 0);
    Format->videoInfo.VideoFlags |= static_cast<UINT64>(Drm & 3) << MP_FLAGS_DRM_SHIFT;
    if (MpGetUInt32(Type, MF_MT_PAN_SCAN_ENABLED, 0) != 0)
        Format->videoInfo.VideoFlags |= MFVideoFlag_PanScanEnabled;
    Stride = static_cast<INT32>(MpGetUInt32(Type, MF_MT_DEFAULT_STRIDE, 0));
    if (Stride < 0)
        Format->videoInfo.VideoFlags |= MFVideoFlag_BottomUpLinearRep;

    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    Format->guidFormat = Subtype;
    Format->compressedInfo.AvgBitrate = MpGetUInt32(Type, MF_MT_AVG_BITRATE, 0);
    Format->compressedInfo.AvgBitErrorRate = MpGetUInt32(Type, MF_MT_AVG_BIT_ERROR_RATE, 0);
    Format->compressedInfo.MaxKeyFrameSpacing = MpGetUInt32(Type, MF_MT_MAX_KEYFRAME_SPACING, 0);
    Format->surfaceInfo.Format = Subtype.Data1;

    if (Entries != 0)
    {
        Format->surfaceInfo.PaletteEntries = Entries;
        Type->GetBlob(MF_MT_PALETTE, reinterpret_cast<UINT8*>(Format->surfaceInfo.Palette),
                      Entries * sizeof(MFPaletteEntry), nullptr);
    }
    if (UserSize != 0)
        Type->GetBlob(MF_MT_USER_DATA, reinterpret_cast<UINT8*>(Format) + Size - UserSize, UserSize, nullptr);

    *Result = Format;
    *ResultSize = Size;
    return S_OK;
}

static
BOOLEAN
MpIsAreaSet(
    _In_ const MFVideoArea* Area)
{
    return Area->Area.cx != 0 || Area->Area.cy != 0 || Area->OffsetX.value != 0 || Area->OffsetX.fract != 0 ||
           Area->OffsetY.value != 0 || Area->OffsetY.fract != 0;
}

HRESULT
MpInitFromVideoFormat(
    _In_ IMFMediaType* Type,
    _In_reads_bytes_(Size) const MFVIDEOFORMAT* Format,
    _In_ UINT32 Size)
{
    const MFVideoInfo* Info;
    UINT32 Extra;
    UINT32 Fixed;
    UINT32 ImageSize;
    DWORD Fourcc;
    LONG Stride;
    HRESULT hr;

    if (Format == nullptr || Size < MP_VIDEO_FORMAT_SIZE || Size < Format->dwSize)
        return E_INVALIDARG;
    Info = &Format->videoInfo;

#define MP_SET_IF(Key, Value) \
    do \
    { \
        if ((Value) != 0) \
        { \
            hr = Type->SetUINT32((Key), (Value)); \
            if (FAILED(hr)) \
                return hr; \
        } \
    } while (0)

    hr = Type->DeleteAllItems();
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_SUBTYPE, Format->guidFormat);
    if (SUCCEEDED(hr) && (Info->dwWidth != 0 || Info->dwHeight != 0))
        hr = MFSetAttributeSize(Type, MF_MT_FRAME_SIZE, Info->dwWidth, Info->dwHeight);
    if (SUCCEEDED(hr) && Info->PixelAspectRatio.Numerator != 0 && Info->PixelAspectRatio.Denominator != 0)
    {
        hr = MFSetAttributeRatio(Type, MF_MT_PIXEL_ASPECT_RATIO, Info->PixelAspectRatio.Numerator,
                                 Info->PixelAspectRatio.Denominator);
    }
    if (SUCCEEDED(hr) && Info->FramesPerSecond.Numerator != 0 && Info->FramesPerSecond.Denominator != 0)
    {
        hr = MFSetAttributeRatio(Type, MF_MT_FRAME_RATE, Info->FramesPerSecond.Numerator,
                                 Info->FramesPerSecond.Denominator);
    }
    if (FAILED(hr))
        return hr;

    MP_SET_IF(MF_MT_VIDEO_CHROMA_SITING, static_cast<UINT32>(Info->SourceChromaSubsampling));
    MP_SET_IF(MF_MT_INTERLACE_MODE, static_cast<UINT32>(Info->InterlaceMode));
    MP_SET_IF(MF_MT_TRANSFER_FUNCTION, static_cast<UINT32>(Info->TransferFunction));
    MP_SET_IF(MF_MT_VIDEO_PRIMARIES, static_cast<UINT32>(Info->ColorPrimaries));
    MP_SET_IF(MF_MT_YUV_MATRIX, static_cast<UINT32>(Info->TransferMatrix));
    MP_SET_IF(MF_MT_VIDEO_LIGHTING, static_cast<UINT32>(Info->SourceLighting));
    MP_SET_IF(MF_MT_VIDEO_NOMINAL_RANGE, static_cast<UINT32>(Info->NominalRange));

    if (MpIsAreaSet(&Info->GeometricAperture))
    {
        hr = Type->SetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<const UINT8*>(&Info->GeometricAperture),
                           sizeof(Info->GeometricAperture));
    }
    if (SUCCEEDED(hr) && MpIsAreaSet(&Info->MinimumDisplayAperture))
    {
        hr = Type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                           reinterpret_cast<const UINT8*>(&Info->MinimumDisplayAperture),
                           sizeof(Info->MinimumDisplayAperture));
    }
    if (SUCCEEDED(hr) && MpIsAreaSet(&Info->PanScanAperture))
    {
        hr = Type->SetBlob(MF_MT_PAN_SCAN_APERTURE, reinterpret_cast<const UINT8*>(&Info->PanScanAperture),
                           sizeof(Info->PanScanAperture));
    }
    if (FAILED(hr))
        return hr;

    MP_SET_IF(MF_MT_PAD_CONTROL_FLAGS, static_cast<UINT32>(Info->VideoFlags >> MP_FLAGS_PAD_SHIFT) & 3);
    MP_SET_IF(MF_MT_SOURCE_CONTENT_HINT, static_cast<UINT32>(Info->VideoFlags >> MP_FLAGS_HINT_SHIFT) & 7);
    MP_SET_IF(MF_MT_DRM_FLAGS, static_cast<UINT32>(Info->VideoFlags >> MP_FLAGS_DRM_SHIFT) & 3);
    MP_SET_IF(MF_MT_PAN_SCAN_ENABLED, static_cast<UINT32>((Info->VideoFlags & MFVideoFlag_PanScanEnabled) != 0));

    MP_SET_IF(MF_MT_AVG_BITRATE, static_cast<UINT32>(Format->compressedInfo.AvgBitrate));
    MP_SET_IF(MF_MT_AVG_BIT_ERROR_RATE, static_cast<UINT32>(Format->compressedInfo.AvgBitErrorRate));
    MP_SET_IF(MF_MT_MAX_KEYFRAME_SPACING, Format->compressedInfo.MaxKeyFrameSpacing);

    /* Uncompressed formats get the layout attributes a renderer needs */
    Fourcc = MpGetUncompressedFourcc(Format->guidFormat);
    if (Fourcc != 0)
    {
        Fixed = 1;
        hr = Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, Fixed);
        if (SUCCEEDED(hr))
            hr = Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, Fixed);
        if (SUCCEEDED(hr) && Info->dwWidth != 0)
        {
            Stride = static_cast<LONG>(MpGetFormatStride(MpFindImageFormat(Fourcc), Info->dwWidth));
            if ((Info->VideoFlags & MFVideoFlag_BottomUpLinearRep) != 0)
                Stride = -Stride;
            if (Stride != 0)
                hr = Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(Stride));
        }
        if (SUCCEEDED(hr) && SUCCEEDED(MpGetImageSize(Fourcc, Info->dwWidth, Info->dwHeight, &ImageSize)) &&
            ImageSize != 0)
        {
            hr = Type->SetUINT32(MF_MT_SAMPLE_SIZE, ImageSize);
        }
        if (FAILED(hr))
            return hr;
    }

    if (Format->surfaceInfo.PaletteEntries != 0)
    {
        hr = Type->SetBlob(MF_MT_PALETTE, reinterpret_cast<const UINT8*>(Format->surfaceInfo.Palette),
                           Format->surfaceInfo.PaletteEntries * sizeof(MFPaletteEntry));
        if (FAILED(hr))
            return hr;
    }

    /* Whatever follows the palette is user data */
    Extra = MP_VIDEO_FORMAT_SIZE;
    if (Format->surfaceInfo.PaletteEntries > 1)
        Extra += (Format->surfaceInfo.PaletteEntries - 1) * sizeof(MFPaletteEntry);
    if (Format->dwSize > Extra)
    {
        hr = Type->SetBlob(MF_MT_USER_DATA, reinterpret_cast<const UINT8*>(Format) + Extra, Format->dwSize - Extra);
        if (FAILED(hr))
            return hr;
    }
#undef MP_SET_IF
    return S_OK;
}

STDAPI
MFCreateMFVideoFormatFromMFMediaType(
    _In_ IMFMediaType* pMFType,
    _Out_ MFVIDEOFORMAT** ppMFVF,
    _Out_opt_ UINT32* pcbSize)
{
    UINT32 Size = 0;
    HRESULT hr;

    if (pMFType == nullptr || ppMFVF == nullptr)
        return E_POINTER;

    hr = MpCreateVideoFormat(pMFType, ppMFVF, &Size);
    if (SUCCEEDED(hr) && pcbSize != nullptr)
        *pcbSize = Size;
    return hr;
}

STDAPI
MFInitMediaTypeFromMFVideoFormat(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const MFVIDEOFORMAT* pMFVF,
    _In_ UINT32 cbBufSize)
{
    return MpInitFromVideoFormat(pMFType, pMFVF, cbBufSize);
}

STDAPI
MFCreateVideoMediaType(
    _In_ const MFVIDEOFORMAT* pVideoFormat,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    RxComPtr<IMFVideoMediaType> Type;
    HRESULT hr;

    hr = MpCreateMediaTypeOfKind(MpMediaTypeVideo, IID_IMFVideoMediaType, Type.PutVoid());
    if (FAILED(hr))
        return hr;

    hr = MpInitFromVideoFormat(Type.Get(), pVideoFormat, pVideoFormat->dwSize);
    if (FAILED(hr))
        return hr;

    *ppIVideoMediaType = Type.Copy();
    return S_OK;
}

STDAPI
MFCreateVideoMediaTypeFromSubtype(
    _In_ const GUID* pAMSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    RxComPtr<IMFVideoMediaType> Type;
    HRESULT hr;

    hr = MpCreateMediaTypeOfKind(MpMediaTypeVideo, IID_IMFVideoMediaType, Type.PutVoid());
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_SUBTYPE, *pAMSubtype);
    if (FAILED(hr))
        return hr;

    *ppIVideoMediaType = Type.Copy();
    return S_OK;
}

STDAPI_(DWORD)
MFGetUncompressedVideoFormat(
    _In_ const MFVIDEOFORMAT* pVideoFormat)
{
    return MpGetUncompressedFourcc(pVideoFormat->guidFormat);
}

/* The color info fields of an MFVIDEOFORMAT as they sit in a DXVA extended format */
#define MP_DXVA_PRESENT         0x80
#define MP_DXVA_CHROMA_SHIFT    8
#define MP_DXVA_RANGE_SHIFT     12
#define MP_DXVA_MATRIX_SHIFT    15
#define MP_DXVA_LIGHTING_SHIFT  18
#define MP_DXVA_PRIMARIES_SHIFT 22
#define MP_DXVA_TRANSFER_SHIFT  27

STDAPI
MFConvertColorInfoToDXVA(
    _Out_ DWORD* pdwToDXVA,
    _In_ const MFVIDEOFORMAT* pFromFormat)
{
    const MFVideoInfo* Info = &pFromFormat->videoInfo;
    DWORD Packed;

    /* The low byte keeps the bits the caller had there, with the color info flag set */
    Packed = (*pdwToDXVA & (MP_DXVA_PRESENT - 1)) | MP_DXVA_PRESENT;

    if (static_cast<UINT32>(Info->SourceChromaSubsampling) < MFVideoChromaSubsampling_Last)
        Packed |= static_cast<DWORD>(Info->SourceChromaSubsampling) << MP_DXVA_CHROMA_SHIFT;
    if (static_cast<UINT32>(Info->NominalRange) < MFNominalRange_Last)
        Packed |= static_cast<DWORD>(Info->NominalRange) << MP_DXVA_RANGE_SHIFT;
    if (static_cast<UINT32>(Info->TransferMatrix) < 8)
        Packed |= static_cast<DWORD>(Info->TransferMatrix) << MP_DXVA_MATRIX_SHIFT;
    if (static_cast<UINT32>(Info->SourceLighting) < MFVideoLighting_Last)
        Packed |= static_cast<DWORD>(Info->SourceLighting) << MP_DXVA_LIGHTING_SHIFT;
    if (static_cast<UINT32>(Info->ColorPrimaries) < MFVideoPrimaries_Last)
        Packed |= static_cast<DWORD>(Info->ColorPrimaries) << MP_DXVA_PRIMARIES_SHIFT;
    if (static_cast<UINT32>(Info->TransferFunction) < MFVideoTransFunc_Last)
        Packed |= static_cast<DWORD>(Info->TransferFunction) << MP_DXVA_TRANSFER_SHIFT;

    *pdwToDXVA = Packed;
    return S_OK;
}

STDAPI
MFConvertColorInfoFromDXVA(
    _Inout_ MFVIDEOFORMAT* pToFormat,
    _In_ DWORD dwFromDXVA)
{
    MFVideoInfo* Info = &pToFormat->videoInfo;
    UINT32 Value;

    Value = (dwFromDXVA >> MP_DXVA_CHROMA_SHIFT) & 15;
    Info->SourceChromaSubsampling = static_cast<MFVideoChromaSubsampling>(
        Value < MFVideoChromaSubsampling_Last ? Value : 0);
    Value = (dwFromDXVA >> MP_DXVA_RANGE_SHIFT) & 7;
    Info->NominalRange = static_cast<MFNominalRange>(Value < MFNominalRange_Last ? Value : 0);
    Info->TransferMatrix = static_cast<MFVideoTransferMatrix>((dwFromDXVA >> MP_DXVA_MATRIX_SHIFT) & 7);
    Value = (dwFromDXVA >> MP_DXVA_LIGHTING_SHIFT) & 15;
    Info->SourceLighting = static_cast<MFVideoLighting>(Value < MFVideoLighting_Last ? Value : 0);
    Value = (dwFromDXVA >> MP_DXVA_PRIMARIES_SHIFT) & 31;
    Info->ColorPrimaries = static_cast<MFVideoPrimaries>(Value < MFVideoPrimaries_Last ? Value : 0);
    Value = (dwFromDXVA >> MP_DXVA_TRANSFER_SHIFT) & 31;
    Info->TransferFunction = static_cast<MFVideoTransferFunction>(Value < MFVideoTransFunc_Last ? Value : 0);
    return S_OK;
}

/* The fields of the broadcast formats MFInitVideoFormat knows, in MFStandardVideoFormat order */
static const struct
{
    DWORD Width;
    DWORD Height;
    DWORD PixelNumerator;
    DWORD PixelDenominator;
    MFVideoChromaSubsampling Chroma;
    MFVideoInterlaceMode Interlace;
    MFVideoPrimaries Primaries;
    MFVideoTransferMatrix Matrix;
    DWORD RateNumerator;
    DWORD RateDenominator;
    MFVideoArea Geometric;
    MFVideoArea MinimumDisplay;
    DWORD Fourcc;
} MpStandardFormats[] =
{
    /* NTSC */
    { 720, 480, 10, 11, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedLowerFirst,
      MFVideoPrimaries_SMPTE170M, MFVideoTransferMatrix_BT601, 30000, 1001, { { 0, 8 }, { 0, 0 }, { 704, 480 } },
      { { 0, 8 }, { 0, 0 }, { 704, 480 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* PAL */
    { 720, 576, 12, 11, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedUpperFirst,
      MFVideoPrimaries_EBU3213, MFVideoTransferMatrix_BT601, 25, 1, { { 0, 8 }, { 0, 0 }, { 704, 576 } },
      { { 0, 0 }, { 0, 0 }, { 720, 576 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* DVD NTSC */
    { 720, 480, 10, 11, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedLowerFirst,
      MFVideoPrimaries_SMPTE170M, MFVideoTransferMatrix_BT601, 30000, 1001, { { 0, 8 }, { 0, 0 }, { 704, 480 } },
      { { 0, 8 }, { 0, 0 }, { 704, 480 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* DVD PAL */
    { 720, 576, 12, 11, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedUpperFirst,
      MFVideoPrimaries_EBU3213, MFVideoTransferMatrix_BT601, 25, 1, { { 0, 8 }, { 0, 0 }, { 704, 576 } },
      { { 0, 0 }, { 0, 0 }, { 720, 576 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* DV PAL */
    { 720, 576, 12, 11, MFVideoChromaSubsampling_DV_PAL, MFVideoInterlace_FieldInterleavedUpperFirst,
      MFVideoPrimaries_EBU3213, MFVideoTransferMatrix_BT601, 25, 1, { { 0, 8 }, { 0, 0 }, { 704, 576 } },
      { { 0, 0 }, { 0, 0 }, { 720, 576 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* DV NTSC */
    { 720, 480, 10, 11, MFVideoChromaSubsampling_Cosited, MFVideoInterlace_FieldInterleavedLowerFirst,
      MFVideoPrimaries_SMPTE170M, MFVideoTransferMatrix_BT601, 30000, 1001, { { 0, 8 }, { 0, 0 }, { 704, 480 } },
      { { 0, 8 }, { 0, 0 }, { 704, 480 } }, MAKEFOURCC('Y', '4', '1', '1') },
    /* ATSC SD 480i */
    { 720, 480, 10, 11, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedLowerFirst,
      MFVideoPrimaries_SMPTE170M, MFVideoTransferMatrix_BT601, 30000, 1001, { { 0, 8 }, { 0, 0 }, { 704, 480 } },
      { { 0, 8 }, { 0, 0 }, { 704, 480 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* ATSC HD 1080i */
    { 1920, 1080, 1, 1, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_FieldInterleavedLowerFirst,
      MFVideoPrimaries_BT709, MFVideoTransferMatrix_BT709, 30000, 1001, { { 0, 16 }, { 0, 9 }, { 1888, 1062 } },
      { { 0, 0 }, { 0, 0 }, { 1920, 1080 } }, MAKEFOURCC('N', 'V', '1', '2') },
    /* ATSC HD 720p */
    { 1280, 720, 1, 1, MFVideoChromaSubsampling_MPEG2, MFVideoInterlace_Progressive, MFVideoPrimaries_BT709,
      MFVideoTransferMatrix_BT709, 60000, 1001, { { 0, 16 }, { 0, 9 }, { 1248, 702 } },
      { { 0, 0 }, { 0, 0 }, { 1280, 720 } }, MAKEFOURCC('N', 'V', '1', '2') },
};

STDAPI
MFInitVideoFormat(
    _In_ MFVIDEOFORMAT* pVideoFormat,
    _In_ MFStandardVideoFormat type)
{
    MFVideoInfo* Info = &pVideoFormat->videoInfo;
    UINT32 Index = static_cast<UINT32>(type) - 1;

    if (Index >= _countof(MpStandardFormats))
        return E_INVALIDARG;

    ZeroMemory(pVideoFormat, sizeof(*pVideoFormat));
    pVideoFormat->dwSize = sizeof(*pVideoFormat);
    Info->dwWidth = MpStandardFormats[Index].Width;
    Info->dwHeight = MpStandardFormats[Index].Height;
    Info->PixelAspectRatio.Numerator = MpStandardFormats[Index].PixelNumerator;
    Info->PixelAspectRatio.Denominator = MpStandardFormats[Index].PixelDenominator;
    Info->SourceChromaSubsampling = MpStandardFormats[Index].Chroma;
    Info->InterlaceMode = MpStandardFormats[Index].Interlace;
    Info->TransferFunction = MFVideoTransFunc_709;
    Info->ColorPrimaries = MpStandardFormats[Index].Primaries;
    Info->TransferMatrix = MpStandardFormats[Index].Matrix;
    Info->SourceLighting = MFVideoLighting_dim;
    Info->FramesPerSecond.Numerator = MpStandardFormats[Index].RateNumerator;
    Info->FramesPerSecond.Denominator = MpStandardFormats[Index].RateDenominator;
    Info->NominalRange = MFNominalRange_16_235;
    Info->GeometricAperture = MpStandardFormats[Index].Geometric;
    Info->MinimumDisplayAperture = MpStandardFormats[Index].MinimumDisplay;
    pVideoFormat->guidFormat = MFVideoFormat_Base;
    pVideoFormat->guidFormat.Data1 = MpStandardFormats[Index].Fourcc;
    pVideoFormat->surfaceInfo.Format = MpStandardFormats[Index].Fourcc;
    return S_OK;
}

STDAPI
MFInitVideoFormat_RGB(
    _In_ MFVIDEOFORMAT* pVideoFormat,
    _In_ DWORD dwWidth,
    _In_ DWORD dwHeight,
    _In_ DWORD D3Dfmt)
{
    MFVideoInfo* Info = &pVideoFormat->videoInfo;
    DWORD Compression;
    DWORD BitCount;

    if (D3Dfmt == 0)
        D3Dfmt = D3DFMT_X8R8G8B8;

    ZeroMemory(pVideoFormat, sizeof(*pVideoFormat));
    pVideoFormat->dwSize = sizeof(*pVideoFormat);
    Info->dwWidth = dwWidth;
    Info->dwHeight = dwHeight;
    Info->PixelAspectRatio.Numerator = 1;
    Info->PixelAspectRatio.Denominator = 1;
    Info->InterlaceMode = MFVideoInterlace_Progressive;

    /* The RGB formats get sRGB, anything else a linear transfer */
    Info->TransferFunction = MFVideoTransFunc_10;
    if (MpGetBitmapLayout(D3Dfmt, &Compression, &BitCount) && (Compression == BI_RGB || Compression == BI_BITFIELDS))
        Info->TransferFunction = MFVideoTransFunc_sRGB;
    Info->ColorPrimaries = MFVideoPrimaries_BT709;
    Info->SourceLighting = MFVideoLighting_office;
    Info->FramesPerSecond.Numerator = 60;
    Info->FramesPerSecond.Denominator = 1;
    Info->NominalRange = MFNominalRange_0_255;
    Info->GeometricAperture.Area.cx = static_cast<LONG>(dwWidth);
    Info->GeometricAperture.Area.cy = static_cast<LONG>(dwHeight);
    Info->MinimumDisplayAperture = Info->GeometricAperture;
    pVideoFormat->guidFormat = MFVideoFormat_Base;
    pVideoFormat->guidFormat.Data1 = D3Dfmt;
    pVideoFormat->surfaceInfo.Format = D3Dfmt;
    return S_OK;
}
