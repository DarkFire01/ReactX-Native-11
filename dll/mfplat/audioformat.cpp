/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WAVEFORMATEX and its conversions to and from media types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mtpriv.hpp"

/* Bytes WAVEFORMATEXTENSIBLE adds to WAVEFORMATEX */
#define MP_EXTENSIBLE_EXTRA     (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))

/* The speaker layout a channel count gets when the type names none */
static
DWORD
MpDefaultChannelMask(
    _In_ UINT32 Channels)
{
    switch (Channels)
    {
        case 1:
            return KSAUDIO_SPEAKER_MONO;
        case 2:
            return KSAUDIO_SPEAKER_STEREO;
        case 3:
            return KSAUDIO_SPEAKER_STEREO | SPEAKER_FRONT_CENTER;
        case 4:
            return KSAUDIO_SPEAKER_QUAD;
        case 5:
            return KSAUDIO_SPEAKER_QUAD | SPEAKER_FRONT_CENTER;
        case 6:
            return KSAUDIO_SPEAKER_5POINT1;
        case 7:
            return KSAUDIO_SPEAKER_5POINT1 | SPEAKER_BACK_CENTER;
        case 8:
            return KSAUDIO_SPEAKER_7POINT1_SURROUND;
        default:
            return 0;
    }
}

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

/* The tag of a wave format, looking through WAVE_FORMAT_EXTENSIBLE for a tag based subformat */
static
WORD
MpGetFormatTag(
    _In_ const WAVEFORMATEX* Format)
{
    const WAVEFORMATEXTENSIBLE* Extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(Format);

    if (Format->wFormatTag != WAVE_FORMAT_EXTENSIBLE)
        return Format->wFormatTag;
    if (Format->cbSize < MP_EXTENSIBLE_EXTRA)
        return 0;
    if (Extensible->SubFormat.Data1 > 0xFFFF || !MpIsFourccSubtype(Extensible->SubFormat))
        return 0;
    return static_cast<WORD>(Extensible->SubFormat.Data1);
}

EXTERN_C
WORD
WINAPI
FormatTagFromWfx(
    _In_ const WAVEFORMATEX* Format)
{
    return MpGetFormatTag(Format);
}

/*
 * Checks a PCM or float format. Like Windows it repairs nBlockAlign and nAvgBytesPerSec in place when they
 * do not follow from the sample layout, so the caller's structure can change.
 */
static
BOOL
MpCheckLinearFormat(
    _Inout_ WAVEFORMATEX* Format)
{
    WORD BlockAlign;

    if (Format->nChannels == 0 || Format->nSamplesPerSec == 0)
        return FALSE;
    if (Format->wFormatTag == WAVE_FORMAT_PCM && Format->wBitsPerSample != 8 && Format->wBitsPerSample != 16 &&
        Format->wBitsPerSample != 24 && Format->wBitsPerSample != 32)
    {
        return FALSE;
    }
    if (Format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && Format->wBitsPerSample != 32 &&
        Format->wBitsPerSample != 64)
    {
        return FALSE;
    }

    BlockAlign = static_cast<WORD>((Format->wBitsPerSample / 8) * Format->nChannels);
    if (Format->nBlockAlign != BlockAlign)
        Format->nBlockAlign = BlockAlign;
    if (Format->nAvgBytesPerSec != static_cast<DWORD>(Format->nBlockAlign) * Format->nSamplesPerSec)
        Format->nAvgBytesPerSec = static_cast<DWORD>(Format->nBlockAlign) * Format->nSamplesPerSec;
    return TRUE;
}

EXTERN_C
BOOL
WINAPI
ValidateWaveFormat(
    _Inout_ WAVEFORMATEX* Format)
{
    const WAVEFORMATEXTENSIBLE* Extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(Format);
    WORD Tag = MpGetFormatTag(Format);

    if ((Tag == WAVE_FORMAT_PCM || Tag == WAVE_FORMAT_IEEE_FLOAT) && !MpCheckLinearFormat(Format))
        return FALSE;

    if (Format->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        return Format->cbSize >= MP_EXTENSIBLE_EXTRA &&
               Extensible->Samples.wValidBitsPerSample <= Format->wBitsPerSample;
    return TRUE;
}

HRESULT
MpInitFromWaveFormat(
    _In_ IMFMediaType* Type,
    _In_reads_bytes_(Size) const WAVEFORMATEX* Format,
    _In_ UINT32 Size)
{
    const WAVEFORMATEXTENSIBLE* Extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(Format);
    const UINT8* Extra;
    UINT32 ExtraSize;
    GUID Subtype;
    HRESULT hr;

    if (Format == nullptr || Size < sizeof(*Format) || Size < sizeof(*Format) + Format->cbSize)
        return E_INVALIDARG;

    hr = Type->DeleteAllItems();
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (FAILED(hr))
        return hr;

    Extra = reinterpret_cast<const UINT8*>(Format + 1);
    ExtraSize = Format->cbSize;
    if (Format->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        if (Format->cbSize < MP_EXTENSIBLE_EXTRA)
            return E_INVALIDARG;
        Subtype = Extensible->SubFormat;
        Extra = reinterpret_cast<const UINT8*>(Extensible + 1);
        ExtraSize = Format->cbSize - MP_EXTENSIBLE_EXTRA;
    }
    else
    {
        Subtype = MFAudioFormat_Base;
        Subtype.Data1 = Format->wFormatTag;
    }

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

    hr = Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    if (FAILED(hr))
        return hr;

    MP_SET_IF(MF_MT_AUDIO_NUM_CHANNELS, Format->nChannels);
    MP_SET_IF(MF_MT_AUDIO_SAMPLES_PER_SECOND, Format->nSamplesPerSec);
    MP_SET_IF(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Format->nAvgBytesPerSec);
    MP_SET_IF(MF_MT_AUDIO_BLOCK_ALIGNMENT, Format->nBlockAlign);
    MP_SET_IF(MF_MT_AUDIO_BITS_PER_SAMPLE, Format->wBitsPerSample);

    if (Format->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        MP_SET_IF(MF_MT_AUDIO_CHANNEL_MASK, Extensible->dwChannelMask);
        if (Extensible->Samples.wValidBitsPerSample != 0 &&
            Extensible->Samples.wValidBitsPerSample != Format->wBitsPerSample)
        {
            hr = Type->SetUINT32(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE, Extensible->Samples.wValidBitsPerSample);
            if (FAILED(hr))
                return hr;
        }
    }
    else
    {
        hr = Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
        if (FAILED(hr))
            return hr;
    }

    if (IsEqualGUID(Subtype, MFAudioFormat_PCM) || IsEqualGUID(Subtype, MFAudioFormat_Float))
    {
        hr = Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        if (FAILED(hr))
            return hr;
    }

    /* HEAACWAVEINFO keeps the payload type and profile right after the WAVEFORMATEX */
    if (IsEqualGUID(Subtype, MFAudioFormat_AAC) && ExtraSize >= 4)
    {
        const HEAACWAVEINFO* Aac = reinterpret_cast<const HEAACWAVEINFO*>(Format);

        hr = Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, Aac->wPayloadType);
        if (SUCCEEDED(hr))
            hr = Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, Aac->wAudioProfileLevelIndication);
        if (FAILED(hr))
            return hr;
    }

    if (ExtraSize != 0)
    {
        hr = Type->SetBlob(MF_MT_USER_DATA, Extra, ExtraSize);
        if (FAILED(hr))
            return hr;
    }
#undef MP_SET_IF
    return S_OK;
}

HRESULT
MpCreateWaveFormat(
    _In_ IMFMediaType* Type,
    _Outptr_ WAVEFORMATEX** Result,
    _Out_opt_ UINT32* ResultSize,
    _In_ UINT32 Flags)
{
    WAVEFORMATEXTENSIBLE* Extensible;
    WAVEFORMATEX* Format;
    BOOLEAN UseExtensible;
    BOOLEAN HasMask;
    UINT32 Channels;
    UINT32 Bits;
    UINT32 Valid;
    UINT32 Mask;
    UINT32 UserSize = 0;
    UINT32 Size;
    GUID Major;
    GUID Subtype;
    HRESULT hr;

    hr = Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    if (FAILED(hr))
        return hr;
    if (!IsEqualGUID(Major, MFMediaType_Audio))
        return E_INVALIDARG;
    hr = Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (FAILED(hr))
        return hr;

    Channels = MpGetUInt32(Type, MF_MT_AUDIO_NUM_CHANNELS, 0);
    Bits = MpGetUInt32(Type, MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
    Valid = MpGetUInt32(Type, MF_MT_AUDIO_VALID_BITS_PER_SAMPLE, Bits);
    HasMask = SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &Mask));
    if (!HasMask)
        Mask = MpDefaultChannelMask(Channels);
    Type->GetBlobSize(MF_MT_USER_DATA, &UserSize);

    /* Plain WAVEFORMATEX only holds tag based subtypes and the speaker layouts it implies */
    UseExtensible = (Flags & MFWaveFormatExConvertFlag_ForceExtensible) != 0 || !MpIsFourccSubtype(Subtype) ||
                    Valid != Bits || (HasMask && (Channels > 2 || Mask != MpDefaultChannelMask(Channels)));
    if (!UseExtensible && (IsEqualGUID(Subtype, MFAudioFormat_PCM) || IsEqualGUID(Subtype, MFAudioFormat_Float)) &&
        !MpGetUInt32(Type, MF_MT_AUDIO_PREFER_WAVEFORMATEX, FALSE))
    {
        UseExtensible = Channels > 2 || Bits > 16;
    }

    Size = (UseExtensible ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX)) + UserSize;
    Format = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(Size));
    if (Format == nullptr)
        return E_OUTOFMEMORY;
    ZeroMemory(Format, Size);

    Format->wFormatTag = static_cast<WORD>(Subtype.Data1);
    Format->nChannels = static_cast<WORD>(Channels);
    Format->nSamplesPerSec = MpGetUInt32(Type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    Format->nAvgBytesPerSec = MpGetUInt32(Type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0);
    Format->nBlockAlign = static_cast<WORD>(MpGetUInt32(Type, MF_MT_AUDIO_BLOCK_ALIGNMENT, 0));
    Format->wBitsPerSample = static_cast<WORD>(Bits);
    Format->cbSize = static_cast<WORD>(Size - sizeof(WAVEFORMATEX));

    if (UseExtensible)
    {
        Extensible = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(Format);
        Format->wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        Extensible->Samples.wValidBitsPerSample = static_cast<WORD>(Valid);
        Extensible->dwChannelMask = Mask;
        Extensible->SubFormat = Subtype;
    }

    if (UserSize != 0)
        Type->GetBlob(MF_MT_USER_DATA, reinterpret_cast<UINT8*>(Format) + Size - UserSize, UserSize, nullptr);

    *Result = Format;
    if (ResultSize != nullptr)
        *ResultSize = Size;
    return S_OK;
}

STDAPI
MFInitMediaTypeFromWaveFormatEx(
    _In_ IMFMediaType* pMFType,
    _In_reads_bytes_(cbBufSize) const WAVEFORMATEX* pWaveFormat,
    _In_ UINT32 cbBufSize)
{
    return MpInitFromWaveFormat(pMFType, pWaveFormat, cbBufSize);
}

STDAPI
MFCreateWaveFormatExFromMFMediaType(
    _In_ IMFMediaType* pMFType,
    _Out_ WAVEFORMATEX** ppWF,
    _Out_opt_ UINT32* pcbSize,
    _In_ UINT32 Flags)
{
    return MpCreateWaveFormat(pMFType, ppWF, pcbSize, Flags);
}

STDAPI
MFCreateAudioMediaType(
    _In_ const WAVEFORMATEX* pAudioFormat,
    _Out_ IMFAudioMediaType** ppIAudioMediaType)
{
    RxComPtr<IMFAudioMediaType> Type;
    HRESULT hr;

    hr = MpCreateMediaTypeOfKind(MpMediaTypeAudio, IID_IMFAudioMediaType, Type.PutVoid());
    if (FAILED(hr))
        return hr;

    hr = MpInitFromWaveFormat(Type.Get(), pAudioFormat, sizeof(*pAudioFormat) + pAudioFormat->cbSize);
    if (FAILED(hr))
        return hr;

    *ppIAudioMediaType = Type.Copy();
    return S_OK;
}
