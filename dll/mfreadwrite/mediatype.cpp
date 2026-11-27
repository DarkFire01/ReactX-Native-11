/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media type helpers for the source reader and sink writer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfreadwrite.hpp"

#include <ks.h>
#include <ksmedia.h>

static const GUID* const RwRawVideoSubtypes[] =
{
    &MFVideoFormat_NV12, &MFVideoFormat_YUY2, &MFVideoFormat_UYVY, &MFVideoFormat_YV12, &MFVideoFormat_I420,
    &MFVideoFormat_IYUV, &MFVideoFormat_AYUV, &MFVideoFormat_P010, &MFVideoFormat_P016, &MFVideoFormat_NV11,
    &MFVideoFormat_Y210, &MFVideoFormat_Y410, &MFVideoFormat_RGB32, &MFVideoFormat_ARGB32, &MFVideoFormat_RGB24,
    &MFVideoFormat_RGB555, &MFVideoFormat_RGB565, &MFVideoFormat_RGB8, &MFVideoFormat_A2R10G10B10,
    &MFVideoFormat_A16B16G16R16F, &MFVideoFormat_L8, &MFVideoFormat_L16, &MFVideoFormat_D16,
};

BOOLEAN
RwIsUncompressedSubtype(
    _In_ REFGUID Major,
    _In_ REFGUID Subtype)
{
    SIZE_T Index;

    if (IsEqualGUID(Major, MFMediaType_Audio))
        return IsEqualGUID(Subtype, MFAudioFormat_PCM) || IsEqualGUID(Subtype, MFAudioFormat_Float);
    if (!IsEqualGUID(Major, MFMediaType_Video))
        return FALSE;

    for (Index = 0; Index < _countof(RwRawVideoSubtypes); Index++)
    {
        if (IsEqualGUID(*RwRawVideoSubtypes[Index], Subtype))
            return TRUE;
    }
    return FALSE;
}

GUID
RwGetMajorType(
    _In_ IMFMediaType* Type)
{
    GUID Major = GUID_NULL;

    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    return Major;
}

GUID
RwGetSubtype(
    _In_ IMFMediaType* Type)
{
    GUID Subtype = GUID_NULL;

    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    return Subtype;
}

BOOLEAN
RwIsUncompressedType(
    _In_ IMFMediaType* Type)
{
    return RwIsUncompressedSubtype(RwGetMajorType(Type), RwGetSubtype(Type));
}

HRESULT
RwCloneType(
    _In_ IMFMediaType* Source,
    _COM_Outptr_ IMFMediaType** Clone)
{
    RxComPtr<IMFMediaType> Type;
    HRESULT hr;

    *Clone = nullptr;
    hr = MFCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = Source->CopyAllItems(Type.Get());
    if (FAILED(hr))
        return hr;

    *Clone = Type.Copy();
    return S_OK;
}

BOOLEAN
RwTypeSatisfies(
    _In_ IMFMediaType* Wanted,
    _In_ IMFMediaType* Candidate)
{
    BOOL Result = FALSE;

    if (!IsEqualGUID(RwGetMajorType(Wanted), RwGetMajorType(Candidate)) ||
        !IsEqualGUID(RwGetSubtype(Wanted), RwGetSubtype(Candidate)))
    {
        return FALSE;
    }

    if (FAILED(Wanted->Compare(Candidate, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &Result)))
        return FALSE;
    return Result != FALSE;
}

VOID
RwUpdateVideoLayout(
    _Inout_ IMFMediaType* Type)
{
    GUID Subtype = RwGetSubtype(Type);
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 Size = 0;
    LONG Stride = 0;

    if (FAILED(MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height)))
        return;

    if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(Subtype.Data1, Width, &Stride)))
    {
        /* Media Foundation types describe top-down images */
        Type->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)(Stride < 0 ? -Stride : Stride));
    }
    if (SUCCEEDED(MFCalculateImageSize(Subtype, Width, Height, &Size)))
        Type->SetUINT32(MF_MT_SAMPLE_SIZE, Size);
}

static
UINT32
RwChannelMask(
    _In_ UINT32 Channels)
{
    switch (Channels)
    {
        case 1:
            return SPEAKER_FRONT_CENTER;
        case 2:
            return KSAUDIO_SPEAKER_STEREO;
        case 4:
            return KSAUDIO_SPEAKER_QUAD;
        case 6:
            return KSAUDIO_SPEAKER_5POINT1;
        case 8:
            return KSAUDIO_SPEAKER_7POINT1_SURROUND;
        default:
            return 0;
    }
}

VOID
RwUpdateAudioLayout(
    _Inout_ IMFMediaType* Type,
    _In_ BOOLEAN AddChannelMask)
{
    UINT32 Rate = MFGetAttributeUINT32(Type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    UINT32 Channels = MFGetAttributeUINT32(Type, MF_MT_AUDIO_NUM_CHANNELS, 0);
    UINT32 Bits = MFGetAttributeUINT32(Type, MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
    UINT32 Block;

    if (Bits == 0)
    {
        Bits = IsEqualGUID(RwGetSubtype(Type), MFAudioFormat_Float) ? 32 : 16;
        Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Bits);
    }

    Block = Channels * ((Bits + 7) / 8);
    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Block);
    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Block * Rate);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (AddChannelMask && RwChannelMask(Channels) != 0)
        Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, RwChannelMask(Channels));
}
