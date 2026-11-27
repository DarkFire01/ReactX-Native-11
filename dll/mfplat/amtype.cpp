/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DirectShow media types and video info headers, to and from media types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mtpriv.hpp"

/* Attribute set by MFCreateVideoMediaTypeFromBitMapInfoHeaderEx with the header's bit count */
static const GUID MpBitmapBitCountKey =
    { 0xc496f370, 0x2f8b, 0x4f51, { 0xae, 0x46, 0x9c, 0xfc, 0x1b, 0xc8, 0x2a, 0x47 } };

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
UINT32
MpGcd(
    _In_ UINT32 Left,
    _In_ UINT32 Right)
{
    UINT32 Remainder;

    while (Right != 0)
    {
        Remainder = Left % Right;
        Left = Right;
        Right = Remainder;
    }
    return Left;
}

VOID
MpFreeAmMediaType(
    _In_opt_ AM_MEDIA_TYPE* Type)
{
    if (Type == nullptr)
        return;
    CoTaskMemFree(Type->pbFormat);
    if (Type->pUnk != nullptr)
        Type->pUnk->Release();
    CoTaskMemFree(Type);
}

/* The interlace flags of a VIDEOINFOHEADER2 for an MFVideoInterlaceMode */
static
DWORD
MpInterlaceToFlags(
    _In_ UINT32 Mode)
{
    switch (Mode)
    {
        case MFVideoInterlace_Unknown:
        case MFVideoInterlace_Progressive:
            return 0;
        case MFVideoInterlace_FieldInterleavedUpperFirst:
            return AMINTERLACE_IsInterlaced | AMINTERLACE_Field1First;
        case MFVideoInterlace_FieldSingleUpper:
            return AMINTERLACE_IsInterlaced | AMINTERLACE_1FieldPerSample | AMINTERLACE_Field1First;
        case MFVideoInterlace_FieldSingleLower:
            return AMINTERLACE_IsInterlaced | AMINTERLACE_1FieldPerSample;
        default:
            return AMINTERLACE_IsInterlaced;
    }
}

static
UINT32
MpFlagsToInterlace(
    _In_ DWORD Flags)
{
    if ((Flags & AMINTERLACE_IsInterlaced) == 0)
        return MFVideoInterlace_Progressive;
    if ((Flags & AMINTERLACE_1FieldPerSample) != 0)
        return (Flags & AMINTERLACE_Field1First) != 0 ? MFVideoInterlace_FieldSingleUpper :
                                                         MFVideoInterlace_FieldSingleLower;
    if ((Flags & AMINTERLACE_DisplayModeMask) == AMINTERLACE_DisplayModeBobOrWeave)
        return MFVideoInterlace_MixedInterlaceOrProgressive;
    return (Flags & AMINTERLACE_Field1First) != 0 ? MFVideoInterlace_FieldInterleavedUpperFirst :
                                                     MFVideoInterlace_FieldInterleavedLowerFirst;
}

/* What the video info header builders take from a media type */
typedef struct _MP_VIDEO_LAYOUT
{
    UINT32 Width;
    UINT32 Height;
    BOOL FixedSize;
    BOOL Temporal;
    ULONG SampleSize;
    GUID AmSubtype;
    BOOLEAN HasMasks;
    DWORD Masks[3];
    BITMAPINFOHEADER Header;
    RECT Source;
} MP_VIDEO_LAYOUT;

static
BOOLEAN
MpIsVariableSizeFourcc(
    _In_ DWORD Fourcc)
{
    return Fourcc == MAKEFOURCC('C', 'R', 'A', 'M') || Fourcc == MAKEFOURCC('C', 'R', 'A', 'N') ||
           Fourcc == MAKEFOURCC('M', 'J', 'P', 'G');
}

/*
 * Lays out the bitmap of an uncompressed format, a stride from the caller or MF_MT_DEFAULT_STRIDE
 * widening it past the frame. The image size is taken with width and height swapped, as Windows does.
 */
static
VOID
MpGetVideoLayout(
    _In_ IMFMediaType* Type,
    _In_ REFGUID Subtype,
    _In_ LONG Stride,
    _Out_ MP_VIDEO_LAYOUT* Layout)
{
    const MP_IMAGE_FORMAT* Format;
    UINT32 Groups;
    UINT32 Width;
    DWORD Fourcc;

    ZeroMemory(Layout, sizeof(*Layout));
    MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Layout->Width, &Layout->Height);
    Fourcc = MpGetFourccFromSubtype(Subtype);
    Layout->AmSubtype = Subtype;

    Layout->Header.biSize = sizeof(Layout->Header);
    Layout->Header.biWidth = static_cast<LONG>(Layout->Width);
    Layout->Header.biHeight = static_cast<LONG>(Layout->Height);
    Layout->Header.biPlanes = 1;

    Format = MpFindImageFormat(Fourcc);
    if (Format == nullptr)
    {
        /* Compressed formats carry only their FOURCC and the size the type gives */
        Layout->Header.biCompression = Fourcc;
        Layout->Temporal = TRUE;
        Layout->SampleSize = MpGetUInt32(Type, MF_MT_SAMPLE_SIZE, 0);
        Layout->Header.biSizeImage = Layout->SampleSize;
        if (Fourcc != 0)
        {
            Layout->AmSubtype = MFVideoFormat_Base;
            Layout->AmSubtype.Data1 = Fourcc;
        }
        return;
    }

    if (Stride != 0)
    {
        Width = (static_cast<UINT32>(Stride < 0 ? -Stride : Stride) * 8 / Format->BitCount) * Format->GroupPixels;
    }
    else
    {
        Groups = (Layout->Width + Format->GroupPixels - 1) / Format->GroupPixels;
        Width = Groups * Format->GroupPixels;
        Stride = static_cast<LONG>(Groups * Format->BitCount / 8);
        if (MpIsBottomUpFourcc(Fourcc))
            Stride = -Stride;
    }

    if (Width > Layout->Width)
    {
        SetRect(&Layout->Source, 0, 0, static_cast<int>(Layout->Width), static_cast<int>(Layout->Height));
        Layout->Header.biWidth = static_cast<LONG>(Width);
    }
    if (MpIsBottomUpFourcc(Fourcc) && Stride > 0)
        Layout->Header.biHeight = -Layout->Header.biHeight;

    Layout->Header.biCompression = Format->Compression == MP_NO_BITMAP_COMPRESSION ? Fourcc : Format->Compression;
    if (Format->AmSubtype != nullptr)
    {
        Layout->AmSubtype = *Format->AmSubtype;
    }
    else
    {
        Layout->AmSubtype = MFVideoFormat_Base;
        Layout->AmSubtype.Data1 = Fourcc;
    }

    MpGetImageSize(Fourcc, Layout->Height, static_cast<UINT32>(Layout->Header.biWidth),
                   reinterpret_cast<UINT32*>(&Layout->Header.biSizeImage));
    Layout->SampleSize = Layout->Header.biSizeImage;
    Layout->Header.biBitCount = static_cast<WORD>(Format->GroupBits / Format->GroupPixels);
    Layout->FixedSize = !MpIsVariableSizeFourcc(Fourcc);
    if (Format->Compression == BI_BITFIELDS)
    {
        Layout->HasMasks = TRUE;
        memcpy(Layout->Masks, Format->Masks, sizeof(Layout->Masks));
    }
}

/* Packs the color attributes the way VIDEOINFOHEADER2 carries them */
static
DWORD
MpGetControlFlags(
    _In_ IMFMediaType* Type)
{
    MFVIDEOFORMAT Format = {};
    DWORD Flags = 0;
    DWORD Color = 0;
    UINT32 Pad;

    Format.videoInfo.SourceChromaSubsampling =
        static_cast<MFVideoChromaSubsampling>(MpGetUInt32(Type, MF_MT_VIDEO_CHROMA_SITING, 0));
    Format.videoInfo.NominalRange = static_cast<MFNominalRange>(MpGetUInt32(Type, MF_MT_VIDEO_NOMINAL_RANGE, 0));
    Format.videoInfo.TransferMatrix = static_cast<MFVideoTransferMatrix>(MpGetUInt32(Type, MF_MT_YUV_MATRIX, 0));
    Format.videoInfo.SourceLighting = static_cast<MFVideoLighting>(MpGetUInt32(Type, MF_MT_VIDEO_LIGHTING, 0));
    Format.videoInfo.ColorPrimaries = static_cast<MFVideoPrimaries>(MpGetUInt32(Type, MF_MT_VIDEO_PRIMARIES, 0));
    Format.videoInfo.TransferFunction =
        static_cast<MFVideoTransferFunction>(MpGetUInt32(Type, MF_MT_TRANSFER_FUNCTION, 0));
    MFConvertColorInfoToDXVA(&Color, &Format);
    if ((Color & ~0xFFU) != 0)
        Flags |= Color;

    Pad = MpGetUInt32(Type, MF_MT_PAD_CONTROL_FLAGS, 0);
    if (Pad == MFVideoPadFlag_PAD_TO_4x3)
        Flags |= AMCONTROL_PAD_TO_4x3;
    else if (Pad == MFVideoPadFlag_PAD_TO_16x9)
        Flags |= AMCONTROL_PAD_TO_16x9;
    return Flags;
}

static
VOID
MpFillVideoInfo(
    _In_ IMFMediaType* Type,
    _In_ const MP_VIDEO_LAYOUT* Layout,
    _Out_ VIDEOINFOHEADER* Info)
{
    UINT32 Numerator;
    UINT32 Denominator;

    Info->rcSource = Layout->Source;
    Info->rcTarget = Layout->Source;
    Info->dwBitRate = MpGetUInt32(Type, MF_MT_AVG_BITRATE, 0);
    Info->dwBitErrorRate = MpGetUInt32(Type, MF_MT_AVG_BIT_ERROR_RATE, 0);
    if (SUCCEEDED(MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Numerator, &Denominator)))
        Info->AvgTimePerFrame = static_cast<REFERENCE_TIME>(MpFrameRateToDuration(Numerator, Denominator));
    Info->bmiHeader = Layout->Header;
}

static
VOID
MpFillVideoInfo2(
    _In_ IMFMediaType* Type,
    _In_ const MP_VIDEO_LAYOUT* Layout,
    _Out_ VIDEOINFOHEADER2* Info)
{
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    UINT64 PictureX;
    UINT64 PictureY;
    UINT32 Divisor;

    Info->rcSource = Layout->Source;
    Info->rcTarget = Layout->Source;
    Info->dwBitRate = MpGetUInt32(Type, MF_MT_AVG_BITRATE, 0);
    Info->dwBitErrorRate = MpGetUInt32(Type, MF_MT_AVG_BIT_ERROR_RATE, 0);
    if (SUCCEEDED(MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Numerator, &Denominator)))
        Info->AvgTimePerFrame = static_cast<REFERENCE_TIME>(MpFrameRateToDuration(Numerator, Denominator));
    Info->dwInterlaceFlags = MpInterlaceToFlags(MpGetUInt32(Type, MF_MT_INTERLACE_MODE, 0));

    /* The picture aspect ratio is the frame size scaled by the pixel aspect ratio, reduced */
    Numerator = 0;
    Denominator = 0;
    MFGetAttributeRatio(Type, MF_MT_PIXEL_ASPECT_RATIO, &Numerator, &Denominator);
    PictureX = static_cast<UINT64>(Layout->Width) * Numerator;
    PictureY = static_cast<UINT64>(Layout->Height) * Denominator;
    Divisor = MpGcd(static_cast<UINT32>(PictureX), static_cast<UINT32>(PictureY));
    if (Divisor != 0)
    {
        Info->dwPictAspectRatioX = static_cast<DWORD>(PictureX / Divisor);
        Info->dwPictAspectRatioY = static_cast<DWORD>(PictureY / Divisor);
    }
    Info->dwControlFlags = MpGetControlFlags(Type);
    Info->bmiHeader = Layout->Header;
}

/* Fills an AM_MEDIA_TYPE with one of the video info header format blocks */
static
HRESULT
MpBuildVideoFormat(
    _In_ IMFMediaType* Type,
    _In_ REFGUID Subtype,
    _In_ REFGUID FormatType,
    _In_ LONG Stride,
    _Inout_ AM_MEDIA_TYPE* AmType)
{
    MP_VIDEO_LAYOUT Layout;
    UINT32 HeaderSize = 0;
    ULONG MaskBytes;
    BYTE* Block;
    ULONG BlockSize;
    ULONG HeaderOffset;

    MpGetVideoLayout(Type, Subtype, Stride, &Layout);
    Type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &HeaderSize);
    MaskBytes = Layout.HasMasks ? sizeof(Layout.Masks) : 0;

    if (IsEqualGUID(FormatType, FORMAT_VideoInfo))
    {
        BlockSize = sizeof(VIDEOINFOHEADER) + MaskBytes;
        HeaderOffset = FIELD_OFFSET(VIDEOINFOHEADER, bmiHeader);
    }
    else if (IsEqualGUID(FormatType, FORMAT_VideoInfo2))
    {
        BlockSize = sizeof(VIDEOINFOHEADER2) + MaskBytes;
        HeaderOffset = FIELD_OFFSET(VIDEOINFOHEADER2, bmiHeader);
    }
    else if (IsEqualGUID(FormatType, FORMAT_MPEGVideo))
    {
        BlockSize = sizeof(MPEG1VIDEOINFO) + HeaderSize;
        HeaderOffset = FIELD_OFFSET(MPEG1VIDEOINFO, hdr.bmiHeader);
    }
    else
    {
        BlockSize = sizeof(MPEG2VIDEOINFO) + HeaderSize;
        HeaderOffset = FIELD_OFFSET(MPEG2VIDEOINFO, hdr.bmiHeader);
    }

    Block = static_cast<BYTE*>(CoTaskMemAlloc(BlockSize));
    if (Block == nullptr)
        return E_OUTOFMEMORY;
    ZeroMemory(Block, BlockSize);

    if (IsEqualGUID(FormatType, FORMAT_VideoInfo))
    {
        MpFillVideoInfo(Type, &Layout, reinterpret_cast<VIDEOINFOHEADER*>(Block));
    }
    else if (IsEqualGUID(FormatType, FORMAT_VideoInfo2))
    {
        MpFillVideoInfo2(Type, &Layout, reinterpret_cast<VIDEOINFOHEADER2*>(Block));
    }
    else if (IsEqualGUID(FormatType, FORMAT_MPEGVideo))
    {
        MPEG1VIDEOINFO* Info = reinterpret_cast<MPEG1VIDEOINFO*>(Block);

        /* Windows leaves the rates and the header size of an MPEG1VIDEOINFO empty */
        Info->hdr.rcSource = Layout.Source;
        Info->hdr.rcTarget = Layout.Source;
        Info->hdr.bmiHeader = Layout.Header;
        Info->hdr.bmiHeader.biSize = 0;
        Info->dwStartTimeCode = MpGetUInt32(Type, MF_MT_MPEG_START_TIME_CODE, 0);
        Info->cbSequenceHeader = HeaderSize;
        if (HeaderSize != 0)
            Type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Info->bSequenceHeader, HeaderSize, nullptr);
    }
    else
    {
        MPEG2VIDEOINFO* Info = reinterpret_cast<MPEG2VIDEOINFO*>(Block);

        MpFillVideoInfo2(Type, &Layout, &Info->hdr);
        Info->dwStartTimeCode = MpGetUInt32(Type, MF_MT_MPEG_START_TIME_CODE, 0);
        Info->cbSequenceHeader = HeaderSize;
        Info->dwProfile = MpGetUInt32(Type, MF_MT_MPEG2_PROFILE, 0);
        Info->dwLevel = MpGetUInt32(Type, MF_MT_MPEG2_LEVEL, 0);
        Info->dwFlags = MpGetUInt32(Type, MF_MT_MPEG2_FLAGS, 0);
        if (HeaderSize != 0)
        {
            Type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(Info->dwSequenceHeader), HeaderSize,
                          nullptr);
        }
    }

    /* The masks of a BI_BITFIELDS format follow the bitmap header */
    if (MaskBytes != 0 && BlockSize >= HeaderOffset + sizeof(BITMAPINFOHEADER) + MaskBytes)
        memcpy(Block + HeaderOffset + sizeof(BITMAPINFOHEADER), Layout.Masks, MaskBytes);

    AmType->subtype = Layout.AmSubtype;
    AmType->bFixedSizeSamples = Layout.FixedSize;
    AmType->bTemporalCompression = Layout.Temporal;
    AmType->lSampleSize = Layout.SampleSize;
    AmType->formattype = FormatType;
    AmType->cbFormat = BlockSize;
    AmType->pbFormat = Block;
    return S_OK;
}

/* The format block a type gets when the caller leaves the choice to Media Foundation */
static
GUID
MpDefaultFormatType(
    _In_ REFGUID Major,
    _In_ REFGUID Subtype)
{
    if (IsEqualGUID(Major, MFMediaType_Video))
    {
        if (IsEqualGUID(Subtype, MFVideoFormat_MPEG2) || IsEqualGUID(Subtype, MFVideoFormat_H264))
            return FORMAT_MPEG2Video;
        if (IsEqualGUID(Subtype, MEDIASUBTYPE_MPEG1Payload))
            return FORMAT_MPEGVideo;
        return FORMAT_VideoInfo2;
    }
    if (IsEqualGUID(Major, MFMediaType_Audio))
        return FORMAT_WaveFormatEx;
    return GUID_NULL;
}

HRESULT
MpInitAmMediaType(
    _In_ IMFMediaType* Type,
    _In_ GUID FormatType,
    _In_ LONG Stride,
    _In_ BOOLEAN UseStride,
    _Inout_ AM_MEDIA_TYPE* AmType)
{
    MFVIDEOFORMAT* VideoFormat;
    WAVEFORMATEX* Wave;
    UINT32 Size;
    GUID Major;
    GUID Subtype;
    HRESULT hr;

    hr = Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    if (FAILED(hr))
        return hr;
    hr = Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (FAILED(hr))
        return hr;

    ZeroMemory(AmType, sizeof(*AmType));
    AmType->majortype = Major;
    AmType->subtype = Subtype;

    if (IsEqualGUID(FormatType, GUID_NULL))
        FormatType = MpDefaultFormatType(Major, Subtype);

    if (IsEqualGUID(FormatType, FORMAT_MFVideoFormat))
    {
        hr = MpCreateVideoFormat(Type, &VideoFormat, &Size);
        if (FAILED(hr))
            return hr;

        /* A stride from the caller says which way up the image is */
        if (UseStride && Stride < 0)
            VideoFormat->videoInfo.VideoFlags |= MFVideoFlag_BottomUpLinearRep;
        else if (UseStride)
            VideoFormat->videoInfo.VideoFlags &= ~static_cast<UINT64>(MFVideoFlag_BottomUpLinearRep);
        AmType->majortype = MFMediaType_Video;
        AmType->bTemporalCompression = TRUE;
        AmType->formattype = FORMAT_MFVideoFormat;
        AmType->cbFormat = Size;
        AmType->pbFormat = reinterpret_cast<BYTE*>(VideoFormat);
        return S_OK;
    }

    if (IsEqualGUID(FormatType, FORMAT_WaveFormatEx))
    {
        if (!IsEqualGUID(Major, MFMediaType_Audio))
            return E_INVALIDARG;
        hr = MpCreateWaveFormat(Type, &Wave, &Size, MFWaveFormatExConvertFlag_Normal);
        if (FAILED(hr))
            return hr;
        AmType->bFixedSizeSamples = MpGetUInt32(Type, MF_MT_FIXED_SIZE_SAMPLES, FALSE);
        AmType->bTemporalCompression = !MpGetUInt32(Type, MF_MT_ALL_SAMPLES_INDEPENDENT, FALSE);
        AmType->lSampleSize = MpGetUInt32(Type, MF_MT_SAMPLE_SIZE, 0);
        AmType->formattype = FORMAT_WaveFormatEx;
        AmType->cbFormat = Size;
        AmType->pbFormat = reinterpret_cast<BYTE*>(Wave);
        return S_OK;
    }

    if (IsEqualGUID(FormatType, FORMAT_VideoInfo) || IsEqualGUID(FormatType, FORMAT_VideoInfo2) ||
        IsEqualGUID(FormatType, FORMAT_MPEGVideo) || IsEqualGUID(FormatType, FORMAT_MPEG2Video))
    {
        if (!IsEqualGUID(Major, MFMediaType_Video))
            return E_INVALIDARG;
        if (!UseStride)
            Stride = static_cast<LONG>(MpGetUInt32(Type, MF_MT_DEFAULT_STRIDE, 0));
        return MpBuildVideoFormat(Type, Subtype, FormatType, Stride, AmType);
    }

    /* Any other format type gives a type with no format block */
    return S_OK;
}

STDAPI
MFInitAMMediaTypeFromMFMediaType(
    _In_ IMFMediaType* pMFType,
    _In_ GUID guidFormatBlockType,
    _Inout_ AM_MEDIA_TYPE* pAMType)
{
    return MpInitAmMediaType(pMFType, guidFormatBlockType, 0, FALSE, pAMType);
}

STDAPI
MFCreateAMMediaTypeFromMFMediaType(
    _In_ IMFMediaType* pMFType,
    _In_ GUID guidFormatBlockType,
    _Inout_ AM_MEDIA_TYPE** ppAMType)
{
    AM_MEDIA_TYPE* Type;
    HRESULT hr;

    Type = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(*Type)));
    if (Type == nullptr)
        return E_OUTOFMEMORY;

    hr = MpInitAmMediaType(pMFType, guidFormatBlockType, 0, FALSE, Type);
    if (FAILED(hr))
    {
        CoTaskMemFree(Type);
        return hr;
    }

    *ppAMType = Type;
    return S_OK;
}

/* Sets an aperture from a source rectangle, as the video info header readers do */
static
HRESULT
MpSetAperture(
    _In_ IMFMediaType* Type,
    _In_ REFGUID Key,
    _In_ const RECT* Rect)
{
    MFVideoArea Area = {};

    Area.OffsetX.value = static_cast<short>(Rect->left);
    Area.OffsetY.value = static_cast<short>(Rect->top);
    Area.Area.cx = Rect->right - Rect->left;
    Area.Area.cy = Rect->bottom - Rect->top;
    return Type->SetBlob(Key, reinterpret_cast<const UINT8*>(&Area), sizeof(Area));
}

/*
 * Reads a BITMAPINFOHEADER and the source rectangle beside it into a media type. The subtype, when
 * given, wins over what the header says.
 */
static
HRESULT
MpAddBitmapFields(
    _In_ IMFMediaType* Type,
    _In_ const RECT* Source,
    _In_reads_bytes_(HeaderBytes) const BITMAPINFOHEADER* Header,
    _In_ UINT32 HeaderBytes,
    _In_opt_ const GUID* Subtype)
{
    const MP_IMAGE_FORMAT* Format;
    const BYTE* Palette = nullptr;
    const BYTE* UserData = nullptr;
    UINT32 PaletteBytes = 0;
    UINT32 UserBytes = 0;
    UINT32 FixedHeader = sizeof(BITMAPINFOHEADER);
    UINT32 Colors;
    UINT32 Width;
    UINT32 Height;
    UINT32 Size;
    LONG RectWidth;
    LONG RectHeight;
    LONG Stride;
    DWORD Fourcc = 0;
    GUID Resolved;
    HRESULT hr;

    if (Header->biSize > HeaderBytes)
        return E_INVALIDARG;

    if (Subtype != nullptr)
    {
        Fourcc = MpGetFourccFromSubtype(*Subtype);
    }
    else if (Header->biCompression == BI_RGB || Header->biCompression == BI_BITFIELDS ||
             Header->biCompression == MAKEFOURCC('C', 'R', 'A', 'M'))
    {
        Format = MpFindBitmapFormat(Header, HeaderBytes);
        if (Format == nullptr)
            return E_INVALIDARG;
        Fourcc = Format->Fourcc;
    }
    else
    {
        Fourcc = Header->biCompression;
    }

    if (Fourcc != 0)
    {
        Resolved = MFVideoFormat_Base;
        Resolved.Data1 = Fourcc;
        if (Header->biCompression == BI_BITFIELDS)
        {
            if (Header->biBitCount != 16 && Header->biBitCount != 32)
                return MF_E_INVALIDMEDIATYPE;
            FixedHeader = sizeof(BITMAPINFOHEADER) + 3 * sizeof(DWORD);
        }
    }
    else
    {
        Resolved = *Subtype;
    }
    hr = Type->SetGUID(MF_MT_SUBTYPE, Resolved);
    if (FAILED(hr))
        return hr;

    /* Palettized formats keep their color table after the header */
    if (Header->biBitCount >= 1 && Header->biBitCount <= 8)
    {
        Colors = Header->biClrUsed;
        if (Header->biCompression == BI_RGB && Colors == 0)
            Colors = 1U << Header->biBitCount;
        if (Colors > 256)
            return MF_E_INVALIDMEDIATYPE;
        if (Colors != 0)
        {
            PaletteBytes = Colors * sizeof(RGBQUAD);
            Palette = reinterpret_cast<const BYTE*>(Header) + Header->biSize;
            if (Header->biSize + PaletteBytes > HeaderBytes)
            {
                if (Header->biClrUsed != 0)
                    return MF_E_INVALIDMEDIATYPE;
                PaletteBytes = 0;
                Palette = nullptr;
            }
        }
    }

    /* Bytes past a plain header are the format's own data */
    if (FixedHeader == sizeof(BITMAPINFOHEADER))
    {
        if (Header->biSize > sizeof(BITMAPINFOHEADER))
            UserBytes = Header->biSize - sizeof(BITMAPINFOHEADER);
        else if (HeaderBytes > sizeof(BITMAPINFOHEADER))
            UserBytes = HeaderBytes - sizeof(BITMAPINFOHEADER);
        UserData = reinterpret_cast<const BYTE*>(Header + 1);
    }

    Width = static_cast<UINT32>(Header->biWidth);
    Height = static_cast<UINT32>(Header->biHeight < 0 ? -Header->biHeight : Header->biHeight);
    if (Header->biWidth != 0)
    {
        RectWidth = Source->right - Source->left;
        RectHeight = Source->bottom - Source->top;

        /* A source rectangle smaller than the bitmap becomes the pan and scan and display apertures */
        if (RectWidth != 0 && RectHeight != 0 &&
            (Source->left != 0 || Source->top != 0 || RectWidth != Header->biWidth || RectHeight != Header->biHeight))
        {
            hr = Type->SetUINT32(MF_MT_PAN_SCAN_ENABLED, TRUE);
            if (SUCCEEDED(hr))
                hr = MpSetAperture(Type, MF_MT_PAN_SCAN_APERTURE, Source);
            if (SUCCEEDED(hr))
                hr = MpSetAperture(Type, MF_MT_MINIMUM_DISPLAY_APERTURE, Source);
            if (FAILED(hr))
                return hr;

            /* DV keeps its 720 pixel frame in a 768 pixel wide square pixel bitmap */
            if (Header->biWidth == 768 && RectWidth == 540)
                Width = 720;
        }

        hr = MFSetAttributeSize(Type, MF_MT_FRAME_SIZE, Width, Height);
        if (FAILED(hr))
            return hr;
    }

    if (Fourcc != 0)
    {
        Format = MpFindImageFormat(Fourcc);
        Stride = 0;
        if (Format != nullptr && Header->biWidth != 0 && Height != 0)
        {
            Stride = static_cast<LONG>(MpGetFormatStride(Format, static_cast<UINT32>(Header->biWidth)));
            if (MpIsBottomUpFourcc(Fourcc) && Header->biHeight >= 0)
                Stride = -Stride;
        }
        if (Stride != 0)
        {
            hr = Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(Stride));
            if (FAILED(hr))
                return hr;
        }
    }

    Format = Fourcc != 0 ? MpFindImageFormat(Fourcc) : nullptr;
    Size = Header->biSizeImage;
    if (Format != nullptr)
    {
        hr = Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        if (SUCCEEDED(hr) && !MpIsVariableSizeFourcc(Fourcc))
        {
            hr = Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
            if (Size == 0)
                hr = MpGetImageSize(Fourcc, Width, Height, &Size);
        }
        if (FAILED(hr))
            return hr;
    }
    if (Size != 0)
    {
        hr = Type->SetUINT32(MF_MT_SAMPLE_SIZE, Size);
        if (FAILED(hr))
            return hr;
    }

    if (PaletteBytes != 0)
    {
        hr = Type->SetBlob(MF_MT_PALETTE, Palette, PaletteBytes);
        if (FAILED(hr))
            return hr;
    }
    if (UserBytes != 0)
        hr = Type->SetBlob(MF_MT_USER_DATA, UserData, UserBytes);
    return hr;
}

/* The fields VIDEOINFOHEADER and VIDEOINFOHEADER2 share, read into an emptied media type */
static
HRESULT
MpInitFromVideoHeader(
    _In_ IMFMediaType* Type,
    _In_ const RECT* Source,
    _In_ DWORD BitRate,
    _In_ DWORD BitErrorRate,
    _In_ REFERENCE_TIME TimePerFrame,
    _In_ const BITMAPINFOHEADER* Header,
    _In_ UINT32 HeaderBytes,
    _In_opt_ const GUID* Subtype)
{
    UINT32 Numerator;
    UINT32 Denominator;
    HRESULT hr;

    hr = Type->DeleteAllItems();
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr) && BitRate != 0)
        hr = Type->SetUINT32(MF_MT_AVG_BITRATE, BitRate);
    if (SUCCEEDED(hr) && BitErrorRate != 0)
        hr = Type->SetUINT32(MF_MT_AVG_BIT_ERROR_RATE, BitErrorRate);
    if (FAILED(hr))
        return hr;

    /* Frames of ten seconds or more do not give a rate */
    if (TimePerFrame > 0 && TimePerFrame < 100000000)
    {
        MpDurationToFrameRate(static_cast<UINT64>(TimePerFrame), &Numerator, &Denominator);
        hr = MFSetAttributeRatio(Type, MF_MT_FRAME_RATE, Numerator, Denominator);
        if (FAILED(hr))
            return hr;
    }

    return MpAddBitmapFields(Type, Source, Header, HeaderBytes, Subtype);
}

STDAPI
MFInitMediaTypeFromVideoInfoHeader(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const VIDEOINFOHEADER* pVIH,
    _In_ UINT32 cbBufSize,
    _In_opt_ const GUID* pSubtype)
{
    HRESULT hr;

    if (pVIH == nullptr || cbBufSize < sizeof(*pVIH))
        return E_INVALIDARG;

    hr = MpInitFromVideoHeader(pMFType, &pVIH->rcSource, pVIH->dwBitRate, pVIH->dwBitErrorRate,
                               pVIH->AvgTimePerFrame, &pVIH->bmiHeader,
                               cbBufSize - FIELD_OFFSET(VIDEOINFOHEADER, bmiHeader), pSubtype);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(pMFType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr))
        hr = pMFType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    return hr;
}

/* Reads the parts only VIDEOINFOHEADER2 has: interlacing, picture aspect ratio and control flags */
static
HRESULT
MpInitFromVideoHeader2Extras(
    _In_ IMFMediaType* Type,
    _In_ const VIDEOINFOHEADER2* Info)
{
    MFVIDEOFORMAT Colors = {};
    UINT64 PixelX;
    UINT64 PixelY;
    UINT32 Width;
    UINT32 Height;
    UINT32 Divisor;
    HRESULT hr;

    /* The pixel aspect ratio is what makes the shown area fill the picture aspect ratio */
    Width = static_cast<UINT32>(Info->rcSource.right - Info->rcSource.left);
    Height = static_cast<UINT32>(Info->rcSource.bottom - Info->rcSource.top);
    if (Width == 0 || Height == 0)
    {
        Width = static_cast<UINT32>(Info->bmiHeader.biWidth);
        Height = static_cast<UINT32>(Info->bmiHeader.biHeight < 0 ? -Info->bmiHeader.biHeight :
                                                                    Info->bmiHeader.biHeight);
    }

    hr = Type->SetUINT32(MF_MT_INTERLACE_MODE, MpFlagsToInterlace(Info->dwInterlaceFlags));
    if (FAILED(hr))
        return hr;

    PixelX = static_cast<UINT64>(Info->dwPictAspectRatioX) * Height;
    PixelY = static_cast<UINT64>(Info->dwPictAspectRatioY) * Width;
    if (PixelX != 0 && PixelY != 0)
    {
        Divisor = MpGcd(static_cast<UINT32>(PixelX), static_cast<UINT32>(PixelY));
        hr = MFSetAttributeRatio(Type, MF_MT_PIXEL_ASPECT_RATIO, static_cast<UINT32>(PixelX / Divisor),
                                 static_cast<UINT32>(PixelY / Divisor));
        if (FAILED(hr))
            return hr;
    }

    if ((Info->dwControlFlags & AMCONTROL_PAD_TO_16x9) != 0)
        hr = Type->SetUINT32(MF_MT_PAD_CONTROL_FLAGS, MFVideoPadFlag_PAD_TO_16x9);
    else if ((Info->dwControlFlags & AMCONTROL_PAD_TO_4x3) != 0)
        hr = Type->SetUINT32(MF_MT_PAD_CONTROL_FLAGS, MFVideoPadFlag_PAD_TO_4x3);
    if (FAILED(hr))
        return hr;

    if ((Info->dwControlFlags & AMCONTROL_COLORINFO_PRESENT) != 0)
    {
        MFConvertColorInfoFromDXVA(&Colors, Info->dwControlFlags);

#define MP_SET_IF(Key, Value) \
    do \
    { \
        if ((Value) != 0) \
        { \
            hr = Type->SetUINT32((Key), static_cast<UINT32>(Value)); \
            if (FAILED(hr)) \
                return hr; \
        } \
    } while (0)

        MP_SET_IF(MF_MT_VIDEO_CHROMA_SITING, Colors.videoInfo.SourceChromaSubsampling);
        MP_SET_IF(MF_MT_VIDEO_NOMINAL_RANGE, Colors.videoInfo.NominalRange);
        MP_SET_IF(MF_MT_YUV_MATRIX, Colors.videoInfo.TransferMatrix);
        MP_SET_IF(MF_MT_VIDEO_LIGHTING, Colors.videoInfo.SourceLighting);
        MP_SET_IF(MF_MT_VIDEO_PRIMARIES, Colors.videoInfo.ColorPrimaries);
        MP_SET_IF(MF_MT_TRANSFER_FUNCTION, Colors.videoInfo.TransferFunction);
#undef MP_SET_IF
    }
    return S_OK;
}

STDAPI
MFInitMediaTypeFromVideoInfoHeader2(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const VIDEOINFOHEADER2* pVIH2,
    _In_ UINT32 cbBufSize,
    _In_opt_ const GUID* pSubtype)
{
    HRESULT hr;

    if (pVIH2 == nullptr || cbBufSize < sizeof(*pVIH2))
        return E_INVALIDARG;

    hr = MpInitFromVideoHeader(pMFType, &pVIH2->rcSource, pVIH2->dwBitRate, pVIH2->dwBitErrorRate,
                               pVIH2->AvgTimePerFrame, &pVIH2->bmiHeader,
                               cbBufSize - FIELD_OFFSET(VIDEOINFOHEADER2, bmiHeader), pSubtype);
    if (SUCCEEDED(hr))
        hr = MpInitFromVideoHeader2Extras(pMFType, pVIH2);
    return hr;
}

STDAPI
MFInitMediaTypeFromMPEG1VideoInfo(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const MPEG1VIDEOINFO* pMP1VI,
    _In_ UINT32 cbBufSize,
    _In_opt_ const GUID* pSubtype)
{
    HRESULT hr;

    if (pMP1VI == nullptr || cbBufSize < FIELD_OFFSET(MPEG1VIDEOINFO, bSequenceHeader) ||
        cbBufSize < FIELD_OFFSET(MPEG1VIDEOINFO, bSequenceHeader) + pMP1VI->cbSequenceHeader)
    {
        return E_INVALIDARG;
    }

    hr = MpInitFromVideoHeader(pMFType, &pMP1VI->hdr.rcSource, pMP1VI->hdr.dwBitRate, pMP1VI->hdr.dwBitErrorRate,
                               pMP1VI->hdr.AvgTimePerFrame, &pMP1VI->hdr.bmiHeader, sizeof(BITMAPINFOHEADER),
                               pSubtype);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(pMFType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr))
        hr = pMFType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr) && pMP1VI->dwStartTimeCode != 0)
        hr = pMFType->SetUINT32(MF_MT_MPEG_START_TIME_CODE, pMP1VI->dwStartTimeCode);
    if (SUCCEEDED(hr) && pMP1VI->cbSequenceHeader != 0)
        hr = pMFType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, pMP1VI->bSequenceHeader, pMP1VI->cbSequenceHeader);
    return hr;
}

STDAPI
MFInitMediaTypeFromMPEG2VideoInfo(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const MPEG2VIDEOINFO* pMP2VI,
    _In_ UINT32 cbBufSize,
    _In_opt_ const GUID* pSubtype)
{
    HRESULT hr;

    if (pMP2VI == nullptr || cbBufSize < FIELD_OFFSET(MPEG2VIDEOINFO, dwSequenceHeader) ||
        cbBufSize < FIELD_OFFSET(MPEG2VIDEOINFO, dwSequenceHeader) + pMP2VI->cbSequenceHeader)
    {
        return E_INVALIDARG;
    }

    hr = MpInitFromVideoHeader(pMFType, &pMP2VI->hdr.rcSource, pMP2VI->hdr.dwBitRate, pMP2VI->hdr.dwBitErrorRate,
                               pMP2VI->hdr.AvgTimePerFrame, &pMP2VI->hdr.bmiHeader, sizeof(BITMAPINFOHEADER),
                               pSubtype);
    if (SUCCEEDED(hr))
        hr = MpInitFromVideoHeader2Extras(pMFType, &pMP2VI->hdr);
    if (SUCCEEDED(hr) && pMP2VI->dwStartTimeCode != 0)
        hr = pMFType->SetUINT32(MF_MT_MPEG_START_TIME_CODE, pMP2VI->dwStartTimeCode);
    if (SUCCEEDED(hr) && pMP2VI->dwProfile != 0)
        hr = pMFType->SetUINT32(MF_MT_MPEG2_PROFILE, pMP2VI->dwProfile);
    if (SUCCEEDED(hr) && pMP2VI->dwLevel != 0)
        hr = pMFType->SetUINT32(MF_MT_MPEG2_LEVEL, pMP2VI->dwLevel);
    if (SUCCEEDED(hr) && pMP2VI->dwFlags != 0)
        hr = pMFType->SetUINT32(MF_MT_MPEG2_FLAGS, pMP2VI->dwFlags);
    if (SUCCEEDED(hr) && pMP2VI->cbSequenceHeader != 0)
    {
        hr = pMFType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<const UINT8*>(pMP2VI->dwSequenceHeader),
                              pMP2VI->cbSequenceHeader);
    }
    return hr;
}

/* The DirectShow subtype in its Media Foundation form, which only differs for the RGB formats */
static
GUID
MpGetMfSubtype(
    _In_ REFGUID Subtype)
{
    GUID Mapped;
    DWORD Fourcc;

    if (MpIsFourccSubtype(Subtype))
        return Subtype;
    Fourcc = MpGetFourccFromSubtype(Subtype);
    if (Fourcc == 0)
        return Subtype;
    Mapped = MFVideoFormat_Base;
    Mapped.Data1 = Fourcc;
    return Mapped;
}

/* Sets a UINT32 the format block did not already decide */
static
HRESULT
MpSetMissingUInt32(
    _In_ IMFMediaType* Type,
    _In_ REFGUID Key,
    _In_ UINT32 Value)
{
    if (SUCCEEDED(Type->GetItem(Key, nullptr)))
        return S_OK;
    return Type->SetUINT32(Key, Value);
}

static
HRESULT
MpInitFromAmType(
    _In_ IMFMediaType* Type,
    _In_ const AM_MEDIA_TYPE* AmType,
    _In_ BOOLEAN KeepFormatType)
{
    GUID Subtype = MpGetMfSubtype(AmType->subtype);
    HRESULT hr;

    if (IsEqualGUID(AmType->formattype, FORMAT_VideoInfo))
    {
        hr = MFInitMediaTypeFromVideoInfoHeader(Type, reinterpret_cast<VIDEOINFOHEADER*>(AmType->pbFormat),
                                                AmType->cbFormat, &Subtype);
    }
    else if (IsEqualGUID(AmType->formattype, FORMAT_VideoInfo2))
    {
        hr = MFInitMediaTypeFromVideoInfoHeader2(Type, reinterpret_cast<VIDEOINFOHEADER2*>(AmType->pbFormat),
                                                 AmType->cbFormat, &Subtype);
    }
    else if (IsEqualGUID(AmType->formattype, FORMAT_MPEG2Video))
    {
        hr = MFInitMediaTypeFromMPEG2VideoInfo(Type, reinterpret_cast<MPEG2VIDEOINFO*>(AmType->pbFormat),
                                               AmType->cbFormat, &Subtype);
    }
    else if (IsEqualGUID(AmType->formattype, FORMAT_MPEGVideo))
    {
        hr = MFInitMediaTypeFromMPEG1VideoInfo(Type, reinterpret_cast<MPEG1VIDEOINFO*>(AmType->pbFormat),
                                               AmType->cbFormat, &Subtype);
    }
    else if (IsEqualGUID(AmType->formattype, FORMAT_MFVideoFormat))
    {
        hr = MpInitFromVideoFormat(Type, reinterpret_cast<MFVIDEOFORMAT*>(AmType->pbFormat), AmType->cbFormat);
    }
    else
    {
        if (IsEqualGUID(AmType->formattype, FORMAT_WaveFormatEx))
        {
            hr = MpInitFromWaveFormat(Type, reinterpret_cast<WAVEFORMATEX*>(AmType->pbFormat), AmType->cbFormat);
        }
        else
        {
            /* A format block Media Foundation does not read is kept whole as user data */
            hr = Type->DeleteAllItems();
            if (SUCCEEDED(hr))
                hr = Type->SetGUID(MF_MT_MAJOR_TYPE, AmType->majortype);
            if (SUCCEEDED(hr))
                hr = Type->SetGUID(MF_MT_SUBTYPE, AmType->subtype);
            if (SUCCEEDED(hr) && AmType->pbFormat != nullptr && AmType->cbFormat != 0)
                hr = Type->SetBlob(MF_MT_USER_DATA, AmType->pbFormat, AmType->cbFormat);
        }
    }

    if (SUCCEEDED(hr) && KeepFormatType)
        hr = Type->SetGUID(MF_MT_AM_FORMAT_TYPE, AmType->formattype);

    /* The sample properties of the DirectShow type fill in what the format block left open */
    if (SUCCEEDED(hr) && !AmType->bTemporalCompression)
        hr = MpSetMissingUInt32(Type, MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (SUCCEEDED(hr) && AmType->bFixedSizeSamples)
        hr = MpSetMissingUInt32(Type, MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    if (SUCCEEDED(hr) && AmType->lSampleSize != 0)
        hr = MpSetMissingUInt32(Type, MF_MT_SAMPLE_SIZE, AmType->lSampleSize);
    return hr;
}

STDAPI
MFInitMediaTypeFromAMMediaType(
    _In_ IMFMediaType* pMFType,
    _In_ const AM_MEDIA_TYPE* pAMType)
{
    return MpInitFromAmType(pMFType, pAMType, TRUE);
}

STDAPI
MFCreateMediaTypeFromRepresentation(
    _In_ GUID guidRepresentation,
    _In_ LPVOID pvRepresentation,
    _Out_ IMFMediaType** ppIMediaType)
{
    const AM_MEDIA_TYPE* AmType = static_cast<AM_MEDIA_TYPE*>(pvRepresentation);
    RxComPtr<IMFMediaType> Type;
    HRESULT hr;

    if (!IsEqualGUID(guidRepresentation, AM_MEDIA_TYPE_REPRESENTATION))
        return MF_E_UNSUPPORTED_REPRESENTATION;
    if (pvRepresentation == nullptr || ppIMediaType == nullptr)
        return E_POINTER;

    hr = MpCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = MpInitFromAmType(Type.Get(), AmType, FALSE);
    if (FAILED(hr))
        return hr;

    /* The format types Media Foundation reads itself are not worth remembering */
    if (!IsEqualGUID(AmType->formattype, FORMAT_VideoInfo) && !IsEqualGUID(AmType->formattype, FORMAT_VideoInfo2) &&
        !IsEqualGUID(AmType->formattype, FORMAT_WaveFormatEx) &&
        !IsEqualGUID(AmType->formattype, FORMAT_MFVideoFormat))
    {
        hr = Type->SetGUID(MF_MT_AM_FORMAT_TYPE, AmType->formattype);
        if (FAILED(hr))
            return hr;
    }

    *ppIMediaType = Type.Copy();
    return S_OK;
}

STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader(
    _In_ const KS_VIDEOINFOHEADER* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    DWORD dwPixelAspectRatioX,
    DWORD dwPixelAspectRatioY,
    MFVideoInterlaceMode InterlaceMode,
    QWORD VideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    RxComPtr<IMFVideoMediaType> Type;
    HRESULT hr;

    UNREFERENCED_PARAMETER(VideoFlags);

    hr = MpCreateMediaTypeOfKind(MpMediaTypeVideo, IID_IMFVideoMediaType, Type.PutVoid());
    if (SUCCEEDED(hr))
        hr = MFInitMediaTypeFromVideoInfoHeader(Type.Get(), reinterpret_cast<const VIDEOINFOHEADER*>(pVideoInfoHeader),
                                                cbVideoInfoHeader, pSubtype);
    if (SUCCEEDED(hr) && dwPixelAspectRatioX != 0 && dwPixelAspectRatioY != 0)
        hr = MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, dwPixelAspectRatioX, dwPixelAspectRatioY);
    if (SUCCEEDED(hr))
        hr = Type->SetUINT32(MF_MT_INTERLACE_MODE, InterlaceMode);
    if (FAILED(hr))
        return hr;

    *ppIVideoMediaType = Type.Copy();
    return S_OK;
}

STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader2(
    _In_ const KS_VIDEOINFOHEADER2* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    QWORD AdditionalVideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    RxComPtr<IMFVideoMediaType> Type;
    HRESULT hr;

    UNREFERENCED_PARAMETER(AdditionalVideoFlags);

    hr = MpCreateMediaTypeOfKind(MpMediaTypeVideo, IID_IMFVideoMediaType, Type.PutVoid());
    if (SUCCEEDED(hr))
        hr = MFInitMediaTypeFromVideoInfoHeader2(Type.Get(),
                                                 reinterpret_cast<const VIDEOINFOHEADER2*>(pVideoInfoHeader),
                                                 cbVideoInfoHeader, pSubtype);
    if (FAILED(hr))
        return hr;

    *ppIVideoMediaType = Type.Copy();
    return S_OK;
}

STDAPI
MFCreateVideoMediaTypeFromBitMapInfoHeader(
    _In_ const BITMAPINFOHEADER* pbmihBitMapInfoHeader,
    DWORD dwPixelAspectRatioX,
    DWORD dwPixelAspectRatioY,
    MFVideoInterlaceMode InterlaceMode,
    QWORD VideoFlags,
    QWORD qwFramesPerSecondNumerator,
    QWORD qwFramesPerSecondDenominator,
    DWORD dwMaxBitRate,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    UNREFERENCED_PARAMETER(pbmihBitMapInfoHeader);
    UNREFERENCED_PARAMETER(dwPixelAspectRatioX);
    UNREFERENCED_PARAMETER(dwPixelAspectRatioY);
    UNREFERENCED_PARAMETER(InterlaceMode);
    UNREFERENCED_PARAMETER(VideoFlags);
    UNREFERENCED_PARAMETER(qwFramesPerSecondNumerator);
    UNREFERENCED_PARAMETER(qwFramesPerSecondDenominator);
    UNREFERENCED_PARAMETER(dwMaxBitRate);

    /* Windows retired this entry point in favor of the Ex form and fails every call */
    *ppIVideoMediaType = nullptr;
    return E_FAIL;
}

STDAPI
MFCreateVideoMediaTypeFromBitMapInfoHeaderEx(
    _In_reads_bytes_(cbBitMapInfoHeader) const BITMAPINFOHEADER* pbmihBitMapInfoHeader,
    _In_ UINT32 cbBitMapInfoHeader,
    DWORD dwPixelAspectRatioX,
    DWORD dwPixelAspectRatioY,
    MFVideoInterlaceMode InterlaceMode,
    QWORD VideoFlags,
    DWORD dwFramesPerSecondNumerator,
    DWORD dwFramesPerSecondDenominator,
    DWORD dwMaxBitRate,
    _Out_ IMFVideoMediaType** ppIVideoMediaType)
{
    RxComPtr<IMFVideoMediaType> Type;
    RECT Empty = {};
    HRESULT hr;

    UNREFERENCED_PARAMETER(VideoFlags);

    if (pbmihBitMapInfoHeader == nullptr || cbBitMapInfoHeader < sizeof(*pbmihBitMapInfoHeader))
        return E_INVALIDARG;

    hr = MpCreateMediaTypeOfKind(MpMediaTypeVideo, IID_IMFVideoMediaType, Type.PutVoid());
    if (SUCCEEDED(hr))
        hr = MpInitFromVideoHeader(Type.Get(), &Empty, dwMaxBitRate, 0, 0, pbmihBitMapInfoHeader,
                                   cbBitMapInfoHeader, nullptr);
    if (SUCCEEDED(hr) && dwPixelAspectRatioX != 0 && dwPixelAspectRatioY != 0)
        hr = MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, dwPixelAspectRatioX, dwPixelAspectRatioY);
    if (SUCCEEDED(hr))
        hr = Type->SetUINT32(MF_MT_INTERLACE_MODE, InterlaceMode);
    if (SUCCEEDED(hr) && dwFramesPerSecondNumerator != 0 && dwFramesPerSecondDenominator != 0)
    {
        hr = MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, dwFramesPerSecondNumerator,
                                 dwFramesPerSecondDenominator);
    }
    if (SUCCEEDED(hr))
        hr = Type->SetUINT32(MpBitmapBitCountKey, pbmihBitMapInfoHeader->biBitCount);
    if (FAILED(hr))
        return hr;

    *ppIVideoMediaType = Type.Copy();
    return S_OK;
}
