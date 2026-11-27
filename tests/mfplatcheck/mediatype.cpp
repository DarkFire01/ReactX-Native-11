/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media types, their DirectShow and wave format forms and the image format helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

#include <strmif.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <mmreg.h>
#include <uuids.h>
#include <d3d9types.h>
#include <ks.h>
#include <ksmedia.h>

/* mfapi.h only declares these when ksmedia.h came first */
STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader(
    _In_ const KS_VIDEOINFOHEADER* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    DWORD dwPixelAspectRatioX,
    DWORD dwPixelAspectRatioY,
    MFVideoInterlaceMode InterlaceMode,
    QWORD VideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType);

STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader2(
    _In_ const KS_VIDEOINFOHEADER2* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    QWORD AdditionalVideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType);

/* Exports the SDK import library leaves out, found in whichever copy the run loaded */
typedef WORD (WINAPI PC_FORMAT_TAG)(const WAVEFORMATEX*);
typedef HRESULT (WINAPI PC_VALIDATE_WAVE)(const WAVEFORMATEX*);
typedef GUID (WINAPI PC_AM_SUBTYPE)(DWORD);
typedef DWORD (WINAPI PC_D3D_FORMAT)(REFGUID);
typedef HRESULT (WINAPI PC_BOTTOM_UP)(IMFMediaType*, BOOL*);
typedef HRESULT (WINAPI PC_SERIALIZE_TYPE)(IMFMediaType*, IStream*);
typedef HRESULT (WINAPI PC_DESERIALIZE_TYPE)(IMFMediaType**, IStream*);

template <typename T>
static
T*
PcExport(
    _In_z_ PCSTR Name)
{
    return reinterpret_cast<T*>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"), Name));
}

#define FormatTagFromWfx PcExport<PC_FORMAT_TAG>("FormatTagFromWfx")
#define ValidateWaveFormat PcExport<PC_VALIDATE_WAVE>("ValidateWaveFormat")
#define GetAMSubtypeFromD3DFormat PcExport<PC_AM_SUBTYPE>("GetAMSubtypeFromD3DFormat")
#define GetD3DFormatFromMFSubtype PcExport<PC_D3D_FORMAT>("GetD3DFormatFromMFSubtype")
#define MFIsBottomUpFormat PcExport<PC_BOTTOM_UP>("MFIsBottomUpFormat")
#define MFSerializeMediaTypeToStream PcExport<PC_SERIALIZE_TYPE>("MFSerializeMediaTypeToStream")
#define MFDeserializeMediaTypeFromStream PcExport<PC_DESERIALIZE_TYPE>("MFDeserializeMediaTypeFromStream")

static
ComPtr<IMFMediaType>
PcVideoType(
    _In_ REFGUID Subtype,
    _In_ UINT32 Width,
    _In_ UINT32 Height)
{
    ComPtr<IMFMediaType> Type;

    if (FAILED(MFCreateMediaType(&Type)))
        return nullptr;
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Width, Height);
    MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, 30000, 1001);
    MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    return Type;
}

static
ComPtr<IMFMediaType>
PcAudioType(
    _In_ REFGUID Subtype,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 Bits)
{
    ComPtr<IMFMediaType> Type;

    if (FAILED(MFCreateMediaType(&Type)))
        return nullptr;
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
    if (Bits != 0)
    {
        Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Bits);
        Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Channels * Bits / 8);
        Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * Channels * Bits / 8);
    }
    return Type;
}

static
VOID
PcReportAmType(
    _In_z_ PCSTR Key,
    _In_ const AM_MEDIA_TYPE* Type)
{
    PcReport(Key, "%s %s fixed %d temporal %d sample %lu format %s size %lu %s", PcGuidName(Type->majortype).c_str(),
             PcGuidName(Type->subtype).c_str(), Type->bFixedSizeSamples, Type->bTemporalCompression, Type->lSampleSize,
             PcGuidName(Type->formattype).c_str(), Type->cbFormat,
             Type->pbFormat != nullptr ? PcHex(Type->pbFormat, Type->cbFormat).c_str() : "(null)");
}

static
VOID
PcCheckObject(VOID)
{
    static const struct
    {
        PCSTR Name;
        const IID* Iid;
    } Interfaces[] =
    {
        { "qi_unknown", &IID_IUnknown },
        { "qi_attributes", &IID_IMFAttributes },
        { "qi_mediatype", &IID_IMFMediaType },
        { "qi_audio", &IID_IMFAudioMediaType },
        { "qi_video", &IID_IMFVideoMediaType },
        { "qi_marshal", &IID_IMarshal },
        { "qi_agile", &IID_IAgileObject },
        { "qi_persist", &IID_IPersistStream },
    };
    ComPtr<IMFMediaType> Type;
    ComPtr<IUnknown> Unknown;
    GUID Major;
    BOOL Compressed;
    HRESULT hr;
    char Name[64];

    hr = MFCreateMediaType(&Type);
    PcReport("create", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    for (const auto& Each : Interfaces)
    {
        hr = Type->QueryInterface(*Each.Iid, &Unknown);
        PcReport(Each.Name, "0x%08lX", hr);
        Unknown.Reset();
    }

    Major = GUID_NULL;
    hr = Type->GetMajorType(&Major);
    PcReport("major_empty", "0x%08lX %s", hr, PcGuidName(Major).c_str());
    Compressed = 7;
    hr = Type->IsCompressedFormat(&Compressed);
    PcReport("compressed_empty", "0x%08lX %d", hr, Compressed);

    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    hr = Type->GetMajorType(&Major);
    PcReport("major_video", "0x%08lX %s", hr, PcGuidName(Major).c_str());
    Compressed = 7;
    hr = Type->IsCompressedFormat(&Compressed);
    PcReport("compressed_major_only", "0x%08lX %d", hr, Compressed);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
    Compressed = 7;
    hr = Type->IsCompressedFormat(&Compressed);
    PcReport("compressed_independent", "0x%08lX %d", hr, Compressed);
    Type->SetUINT32(MF_MT_COMPRESSED, 1);
    Compressed = 7;
    hr = Type->IsCompressedFormat(&Compressed);
    PcReport("compressed_flag", "0x%08lX %d", hr, Compressed);
    Type->SetUINT32(MF_MT_COMPRESSED, 0);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 0);
    Compressed = 7;
    hr = Type->IsCompressedFormat(&Compressed);
    PcReport("compressed_flag_off", "0x%08lX %d", hr, Compressed);

    Type->SetUINT32(MF_MT_MAJOR_TYPE, 5);
    hr = Type->GetMajorType(&Major);
    PcReport("major_wrong_type", "0x%08lX", hr);

    for (int Index = 0; Index < 4; Index++)
    {
        ComPtr<IMFMediaType> Other;
        static const GUID* Subtypes[] = { &MFVideoFormat_NV12, &MFVideoFormat_H264, &MFAudioFormat_PCM,
                                          &MFAudioFormat_AAC };

        MFCreateMediaType(&Other);
        Other->SetGUID(MF_MT_MAJOR_TYPE, Index < 2 ? MFMediaType_Video : MFMediaType_Audio);
        Other->SetGUID(MF_MT_SUBTYPE, *Subtypes[Index]);
        Compressed = 7;
        hr = Other->IsCompressedFormat(&Compressed);
        sprintf_s(Name, "compressed_%s", PcGuidName(*Subtypes[Index]).c_str());
        PcReport(Name, "0x%08lX %d", hr, Compressed);
    }
}

static
VOID
PcCheckIsEqual(VOID)
{
    ComPtr<IMFMediaType> Left = PcVideoType(MFVideoFormat_NV12, 640, 480);
    ComPtr<IMFMediaType> Right = PcVideoType(MFVideoFormat_NV12, 640, 480);
    ComPtr<IMFMediaType> Empty;
    ComPtr<IMFMediaType> EmptyToo;
    DWORD Flags;
    HRESULT hr;

    if (Left == nullptr || Right == nullptr)
        return;

#define PC_EQUAL(Name, A, B) \
    do \
    { \
        Flags = 0xFFFF; \
        hr = (A)->IsEqual((B), &Flags); \
        PcReport(Name, "0x%08lX 0x%lX", hr, Flags); \
    } while (0)

    PC_EQUAL("equal_same", Left, Right.Get());
    PC_EQUAL("equal_self", Left, Left.Get());

    Right->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    PC_EQUAL("equal_data", Left, Right.Get());
    Right->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    Right->SetUINT32(MF_MT_DEFAULT_STRIDE, 640);
    PC_EQUAL("equal_right_extra", Left, Right.Get());
    PC_EQUAL("equal_left_extra", Right, Left.Get());
    Right->DeleteItem(MF_MT_DEFAULT_STRIDE);
    Right->SetBlob(MF_MT_USER_DATA, reinterpret_cast<const UINT8*>("ud"), 2);
    PC_EQUAL("equal_user_data_right", Left, Right.Get());
    Left->SetBlob(MF_MT_USER_DATA, reinterpret_cast<const UINT8*>("UD"), 2);
    PC_EQUAL("equal_user_data_differs", Left, Right.Get());
    Left->DeleteItem(MF_MT_USER_DATA);
    Right->DeleteItem(MF_MT_USER_DATA);
    Right->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<const UINT8*>("sq"), 2);
    PC_EQUAL("equal_sequence_header", Left, Right.Get());
    Right->DeleteItem(MF_MT_MPEG_SEQUENCE_HEADER);
    Right->SetBlob(MF_MT_PALETTE, reinterpret_cast<const UINT8*>("pa"), 2);
    PC_EQUAL("equal_palette", Left, Right.Get());
    Right->DeleteItem(MF_MT_PALETTE);
    Right->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_YUY2);
    PC_EQUAL("equal_subtype", Left, Right.Get());
    Right->DeleteItem(MF_MT_SUBTYPE);
    PC_EQUAL("equal_subtype_missing", Left, Right.Get());
    PC_EQUAL("equal_subtype_missing_back", Right, Left.Get());
    Right->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    Right->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    PC_EQUAL("equal_major", Left, Right.Get());
    Right->DeleteItem(MF_MT_MAJOR_TYPE);
    PC_EQUAL("equal_major_missing", Left, Right.Get());

    MFCreateMediaType(&Empty);
    MFCreateMediaType(&EmptyToo);
    PC_EQUAL("equal_empty", Empty, EmptyToo.Get());
    PC_EQUAL("equal_empty_full", Empty, Left.Get());
    PC_EQUAL("equal_full_empty", Left, Empty.Get());
    Empty->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 1);
    PC_EQUAL("equal_majorless_data", Empty, EmptyToo.Get());
#undef PC_EQUAL
}

/* The representations each kind of type can give */
static
VOID
PcCheckRepresentations(
    _In_z_ PCSTR Prefix,
    _In_ IMFMediaType* Type)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Format;
    } Formats[] =
    {
        { "am", &AM_MEDIA_TYPE_REPRESENTATION },
        { "vih", &FORMAT_VideoInfo },
        { "vih2", &FORMAT_VideoInfo2 },
        { "mfvf", &FORMAT_MFVideoFormat },
        { "wfx", &FORMAT_WaveFormatEx },
        { "mpeg2", &FORMAT_MPEG2Video },
        { "mpeg1", &FORMAT_MPEGVideo },
        { "null", &GUID_NULL },
    };
    AM_MEDIA_TYPE* AmType;
    AM_MEDIA_TYPE Initialized;
    ComPtr<IMFMediaType> Back;
    char Name[96];
    HRESULT hr;

    PcReportAttributes(Prefix, Type);
    for (const auto& Each : Formats)
    {
        AmType = nullptr;
        hr = Type->GetRepresentation(*Each.Format, reinterpret_cast<void**>(&AmType));
        sprintf_s(Name, "%s_rep_%s", Prefix, Each.Name);
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr) && AmType != nullptr)
        {
            PcReportAmType(Name, AmType);
            hr = MFCreateMediaTypeFromRepresentation(AM_MEDIA_TYPE_REPRESENTATION, AmType, &Back);
            sprintf_s(Name, "%s_back_%s", Prefix, Each.Name);
            PcReport(Name, "0x%08lX", hr);
            if (SUCCEEDED(hr))
                PcReportAttributes(Name, Back.Get());
            Back.Reset();
            sprintf_s(Name, "%s_free_%s", Prefix, Each.Name);
            PcReport(Name, "0x%08lX", Type->FreeRepresentation(*Each.Format, AmType));
        }

        ZeroMemory(&Initialized, sizeof(Initialized));
        hr = MFInitAMMediaTypeFromMFMediaType(Type, *Each.Format, &Initialized);
        sprintf_s(Name, "%s_initam_%s", Prefix, Each.Name);
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            PcReportAmType(Name, &Initialized);
            CoTaskMemFree(Initialized.pbFormat);
        }

        AmType = nullptr;
        hr = MFCreateAMMediaTypeFromMFMediaType(Type, *Each.Format, &AmType);
        sprintf_s(Name, "%s_createam_%s", Prefix, Each.Name);
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr) && AmType != nullptr)
        {
            PcReportAmType(Name, AmType);
            CoTaskMemFree(AmType->pbFormat);
            CoTaskMemFree(AmType);
        }
    }
}

static
VOID
PcCheckAllRepresentations(VOID)
{
    static const UINT8 SequenceHeader[] = { 0, 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0, 0, 0, 1, 0x68, 0xCE };
    static const UINT8 AacUserData[] = { 1, 0, 0xFE, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x10 };
    ComPtr<IMFMediaType> Type;

    Type = PcVideoType(MFVideoFormat_NV12, 640, 480);
    if (Type != nullptr)
        PcCheckRepresentations("nv12", Type.Get());

    Type = PcVideoType(MFVideoFormat_RGB32, 320, 240);
    if (Type != nullptr)
    {
        Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(-1280));
        Type->SetUINT32(MF_MT_AVG_BITRATE, 1000000);
        PcCheckRepresentations("rgb32", Type.Get());
    }

    Type = PcVideoType(MFVideoFormat_YUY2, 721, 577);
    if (Type != nullptr)
    {
        Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_FieldInterleavedUpperFirst);
        MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 16, 15);
        Type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        Type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
        Type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        Type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        Type->SetUINT32(MF_MT_VIDEO_CHROMA_SITING, MFVideoChromaSubsampling_MPEG2);
        PcCheckRepresentations("yuy2", Type.Get());
    }

    Type = PcVideoType(MFVideoFormat_H264, 1920, 1080);
    if (Type != nullptr)
    {
        Type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, SequenceHeader, sizeof(SequenceHeader));
        Type->SetUINT32(MF_MT_MPEG2_PROFILE, 100);
        Type->SetUINT32(MF_MT_MPEG2_LEVEL, 41);
        Type->SetUINT32(MF_MT_AVG_BITRATE, 8000000);
        PcCheckRepresentations("h264", Type.Get());
    }

    Type = PcVideoType(MFVideoFormat_MPEG2, 720, 480);
    if (Type != nullptr)
        PcCheckRepresentations("mpeg2", Type.Get());

    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    if (Type != nullptr)
        PcCheckRepresentations("pcm", Type.Get());

    Type = PcAudioType(MFAudioFormat_Float, 48000, 6, 32);
    if (Type != nullptr)
    {
        Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, KSAUDIO_SPEAKER_5POINT1);
        PcCheckRepresentations("float", Type.Get());
    }

    Type = PcAudioType(MFAudioFormat_AAC, 48000, 2, 16);
    if (Type != nullptr)
    {
        Type->SetBlob(MF_MT_USER_DATA, AacUserData, sizeof(AacUserData));
        Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1);
        PcCheckRepresentations("aac", Type.Get());
    }

    Type = PcAudioType(MFAudioFormat_PCM, 8000, 1, 0);
    if (Type != nullptr)
        PcCheckRepresentations("pcm_partial", Type.Get());

    if (SUCCEEDED(MFCreateMediaType(&Type)))
    {
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Stream);
        Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        PcCheckRepresentations("stream", Type.Get());
    }
}

static
VOID
PcCheckWaveFormat(
    _In_z_ PCSTR Prefix,
    _In_reads_bytes_(Size) const WAVEFORMATEX* Format,
    _In_ UINT32 Size)
{
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFAudioMediaType> Audio;
    const WAVEFORMATEX* Cached;
    WAVEFORMATEX* Converted;
    UINT32 ConvertedSize;
    char Name[96];
    HRESULT hr;

    sprintf_s(Name, "%s_tag", Prefix);
    PcReport(Name, "%u", FormatTagFromWfx(Format));
    sprintf_s(Name, "%s_valid", Prefix);
    PcReport(Name, "0x%08lX", ValidateWaveFormat(Format));

    MFCreateMediaType(&Type);
    hr = MFInitMediaTypeFromWaveFormatEx(Type.Get(), Format, Size);
    sprintf_s(Name, "%s_init", Prefix);
    PcReport(Name, "0x%08lX", hr);
    PcReportAttributes(Name, Type.Get());
    if (FAILED(hr))
        return;

    for (UINT32 Flag = 0; Flag <= 1; Flag++)
    {
        Converted = nullptr;
        ConvertedSize = 0;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &ConvertedSize, Flag);
        sprintf_s(Name, "%s_wfx%u", Prefix, Flag);
        PcReport(Name, "0x%08lX %u %s", hr, ConvertedSize,
                 Converted != nullptr ? PcHex(Converted, ConvertedSize).c_str() : "");
        CoTaskMemFree(Converted);
    }

    hr = MFCreateAudioMediaType(Format, &Audio);
    sprintf_s(Name, "%s_audiotype", Prefix);
    PcReport(Name, "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportAttributes(Name, Audio.Get());
        Cached = Audio->GetAudioFormat();
        sprintf_s(Name, "%s_audioformat", Prefix);
        PcReport(Name, "%s", Cached != nullptr ? PcHex(Cached, sizeof(*Cached) + Cached->cbSize).c_str() : "(null)");
    }
}

static
VOID
PcCheckWaveFormats(VOID)
{
    WAVEFORMATEX Pcm = { WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0 };
    WAVEFORMATEX Float = { WAVE_FORMAT_IEEE_FLOAT, 1, 48000, 192000, 4, 32, 0 };
    WAVEFORMATEX Odd = { WAVE_FORMAT_PCM, 3, 22050, 1, 9, 24, 0 };
    WAVEFORMATEX Zero = { WAVE_FORMAT_PCM, 0, 0, 0, 0, 0, 0 };
    WAVEFORMATEX Unknown = { 0x1234, 2, 32000, 8000, 1, 0, 0 };
    WAVEFORMATEXTENSIBLE Extensible = {};
    HEAACWAVEINFO Aac = {};
    MPEGLAYER3WAVEFORMAT Mp3 = {};
    struct
    {
        WAVEFORMATEX Format;
        UINT8 Extra[6];
    } WithExtra = { { 0x161, 2, 44100, 16000, 2973, 16, 6 }, { 1, 2, 3, 4, 5, 6 } };

    PcCheckWaveFormat("pcm", &Pcm, sizeof(Pcm));
    PcCheckWaveFormat("pcm_short", &Pcm, 16);
    PcCheckWaveFormat("pcm_tiny", &Pcm, 8);
    PcCheckWaveFormat("float", &Float, sizeof(Float));
    PcCheckWaveFormat("odd", &Odd, sizeof(Odd));
    PcCheckWaveFormat("zero", &Zero, sizeof(Zero));
    PcCheckWaveFormat("unknown", &Unknown, sizeof(Unknown));
    PcCheckWaveFormat("extra", &WithExtra.Format, sizeof(WithExtra));
    PcCheckWaveFormat("extra_short", &WithExtra.Format, sizeof(WithExtra.Format) + 2);

    Extensible.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    Extensible.Format.nChannels = 6;
    Extensible.Format.nSamplesPerSec = 48000;
    Extensible.Format.wBitsPerSample = 32;
    Extensible.Format.nBlockAlign = 24;
    Extensible.Format.nAvgBytesPerSec = 48000 * 24;
    Extensible.Format.cbSize = 22;
    Extensible.Samples.wValidBitsPerSample = 24;
    Extensible.dwChannelMask = KSAUDIO_SPEAKER_5POINT1;
    Extensible.SubFormat = MFAudioFormat_PCM;
    PcCheckWaveFormat("ext_pcm", &Extensible.Format, sizeof(Extensible));
    Extensible.SubFormat = MFAudioFormat_Float;
    Extensible.Samples.wValidBitsPerSample = 32;
    PcCheckWaveFormat("ext_float", &Extensible.Format, sizeof(Extensible));
    Extensible.Format.nChannels = 2;
    Extensible.Format.nBlockAlign = 8;
    Extensible.Format.nAvgBytesPerSec = 48000 * 8;
    Extensible.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
    PcCheckWaveFormat("ext_float_stereo", &Extensible.Format, sizeof(Extensible));
    Extensible.SubFormat = MFAudioFormat_Dolby_AC3;
    PcCheckWaveFormat("ext_ac3", &Extensible.Format, sizeof(Extensible));
    Extensible.SubFormat = MFVideoFormat_H264;
    PcCheckWaveFormat("ext_nonbase", &Extensible.Format, sizeof(Extensible));
    Extensible.SubFormat = MFAudioFormat_PCM;
    Extensible.Format.cbSize = 10;
    PcCheckWaveFormat("ext_short_cb", &Extensible.Format, sizeof(Extensible));

    Aac.wfx.wFormatTag = WAVE_FORMAT_MPEG_HEAAC;
    Aac.wfx.nChannels = 2;
    Aac.wfx.nSamplesPerSec = 44100;
    Aac.wfx.nAvgBytesPerSec = 16000;
    Aac.wfx.nBlockAlign = 1;
    Aac.wfx.wBitsPerSample = 16;
    Aac.wfx.cbSize = sizeof(Aac) - sizeof(Aac.wfx);
    Aac.wPayloadType = 1;
    Aac.wAudioProfileLevelIndication = 0x29;
    PcCheckWaveFormat("heaac", &Aac.wfx, sizeof(Aac));

    Mp3.wfx.wFormatTag = WAVE_FORMAT_MPEGLAYER3;
    Mp3.wfx.nChannels = 2;
    Mp3.wfx.nSamplesPerSec = 44100;
    Mp3.wfx.nAvgBytesPerSec = 16000;
    Mp3.wfx.nBlockAlign = 1;
    Mp3.wfx.cbSize = MPEGLAYER3_WFX_EXTRA_BYTES;
    Mp3.wID = MPEGLAYER3_ID_MPEG;
    Mp3.fdwFlags = MPEGLAYER3_FLAG_PADDING_OFF;
    Mp3.nBlockSize = 417;
    Mp3.nFramesPerBlock = 1;
    PcCheckWaveFormat("mp3", &Mp3.wfx, sizeof(Mp3));

    /* Types built by hand that the wave format conversion has to fill in */
    {
        ComPtr<IMFMediaType> Type;
        WAVEFORMATEX* Converted;
        UINT32 Size;
        HRESULT hr;
        static const struct
        {
            PCSTR Name;
            const GUID* Subtype;
            UINT32 Rate;
            UINT32 Channels;
            UINT32 Bits;
        } Built[] =
        {
            { "built_pcm", &MFAudioFormat_PCM, 44100, 2, 16 },
            { "built_pcm_bare", &MFAudioFormat_PCM, 44100, 2, 0 },
            { "built_float_8ch", &MFAudioFormat_Float, 48000, 8, 32 },
            { "built_pcm24", &MFAudioFormat_PCM, 96000, 2, 24 },
            { "built_aac", &MFAudioFormat_AAC, 48000, 2, 16 },
            { "built_mp3", &MFAudioFormat_MP3, 44100, 2, 0 },
            { "built_ac3", &MFAudioFormat_Dolby_AC3, 48000, 6, 0 },
            { "built_video", &MFVideoFormat_NV12, 0, 0, 0 },
        };

        for (const auto& Each : Built)
        {
            Type = PcAudioType(*Each.Subtype, Each.Rate, Each.Channels, Each.Bits);
            if (Type == nullptr)
                continue;
            if (Each.Rate == 0)
                Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            for (UINT32 Flag = 0; Flag <= 1; Flag++)
            {
                char Name[64];

                Converted = nullptr;
                Size = 0;
                hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, Flag);
                sprintf_s(Name, "%s_%u", Each.Name, Flag);
                PcReport(Name, "0x%08lX %u %s", hr, Size, Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
                CoTaskMemFree(Converted);
            }
        }

        Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
        if (Type != nullptr)
        {
            Converted = nullptr;
            hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, nullptr, 0);
            PcReport("built_no_size", "0x%08lX %d", hr, Converted != nullptr);
            CoTaskMemFree(Converted);
            Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, 1);
            Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, KSAUDIO_SPEAKER_STEREO);
            Converted = nullptr;
            hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 1);
            PcReport("built_prefer_wfx", "0x%08lX %u %s", hr, Size,
                     Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
            CoTaskMemFree(Converted);
            Type->SetUINT32(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE, 12);
            Converted = nullptr;
            hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
            PcReport("built_valid_bits", "0x%08lX %u %s", hr, Size,
                     Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
            CoTaskMemFree(Converted);
        }
    }
}

static
VOID
PcCheckVideoInfo(VOID)
{
    static const UINT8 Mpeg2Header[] = { 0, 0, 1, 0xB3, 0x2D, 0x01, 0xE0, 0x24 };
    VIDEOINFOHEADER Vih = {};
    VIDEOINFOHEADER2 Vih2 = {};
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFVideoMediaType> Video;
    HRESULT hr;
    struct
    {
        MPEG2VIDEOINFO Info;
        UINT8 More[16];
    } Mpeg2 = {};
    struct
    {
        MPEG1VIDEOINFO Info;
        UINT8 More[16];
    } Mpeg1 = {};

    SetRect(&Vih.rcSource, 0, 0, 640, 480);
    Vih.rcTarget = Vih.rcSource;
    Vih.dwBitRate = 12345;
    Vih.AvgTimePerFrame = 333667;
    Vih.bmiHeader.biSize = sizeof(Vih.bmiHeader);
    Vih.bmiHeader.biWidth = 640;
    Vih.bmiHeader.biHeight = 480;
    Vih.bmiHeader.biPlanes = 1;
    Vih.bmiHeader.biBitCount = 24;
    Vih.bmiHeader.biCompression = BI_RGB;

#define PC_INIT(Name, Call, Subtype) \
    do \
    { \
        MFCreateMediaType(&Type); \
        hr = (Call); \
        PcReport(Name, "0x%08lX", hr); \
        PcReportAttributes(Name, Type.Get()); \
    } while (0)

    PC_INIT("vih_rgb24", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    PC_INIT("vih_rgb24_subtype", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih),
                                                                    &MFVideoFormat_RGB24), 0);
    PC_INIT("vih_short", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih) - 1, nullptr), 0);
    Vih.bmiHeader.biHeight = -480;
    PC_INIT("vih_topdown", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    Vih.bmiHeader.biHeight = 480;
    Vih.bmiHeader.biBitCount = 32;
    PC_INIT("vih_rgb32", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    Vih.bmiHeader.biBitCount = 16;
    PC_INIT("vih_rgb16", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    Vih.bmiHeader.biBitCount = 8;
    PC_INIT("vih_rgb8", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    Vih.bmiHeader.biCompression = MAKEFOURCC('Y', 'U', 'Y', '2');
    Vih.bmiHeader.biBitCount = 16;
    PC_INIT("vih_yuy2", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    Vih.bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
    Vih.bmiHeader.biBitCount = 12;
    SetRect(&Vih.rcSource, 8, 8, 600, 400);
    PC_INIT("vih_nv12_source", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);
    SetRectEmpty(&Vih.rcSource);
    Vih.AvgTimePerFrame = 0;
    Vih.dwBitRate = 0;
    Vih.bmiHeader.biCompression = MAKEFOURCC('H', '2', '6', '4');
    PC_INIT("vih_h264", MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr), 0);

    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(reinterpret_cast<const KS_VIDEOINFOHEADER*>(&Vih), sizeof(Vih), 4,
                                                   3, MFVideoInterlace_Progressive, 0, nullptr, &Video);
    PcReport("create_vih", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAttributes("create_vih", Video.Get());

    Vih2.rcSource = Vih.rcSource;
    Vih2.dwBitRate = 2000000;
    Vih2.AvgTimePerFrame = 400000;
    Vih2.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_Field1First;
    Vih2.dwPictAspectRatioX = 16;
    Vih2.dwPictAspectRatioY = 9;
    Vih2.dwControlFlags = AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT | (1 << 8) | (2 << 12) | (3 << 15) |
                          (4 << 19) | (5 << 24);
    Vih2.bmiHeader = Vih.bmiHeader;
    Vih2.bmiHeader.biWidth = 720;
    Vih2.bmiHeader.biHeight = 576;
    Vih2.bmiHeader.biCompression = MAKEFOURCC('Y', 'V', '1', '2');
    PC_INIT("vih2_yv12", MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2), nullptr), 0);
    Vih2.dwInterlaceFlags = 0;
    Vih2.dwControlFlags = AMCONTROL_USED | AMCONTROL_PAD_TO_16x9;
    PC_INIT("vih2_progressive", MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2), nullptr), 0);
    Vih2.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_1FieldPerSample;
    PC_INIT("vih2_one_field", MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2), nullptr), 0);
    Vih2.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_DisplayModeBobOrWeave;
    PC_INIT("vih2_mixed", MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2), nullptr), 0);
    PC_INIT("vih2_short", MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2) - 4, nullptr), 0);

    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(reinterpret_cast<const KS_VIDEOINFOHEADER2*>(&Vih2), sizeof(Vih2),
                                                    0, nullptr, &Video);
    PcReport("create_vih2", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAttributes("create_vih2", Video.Get());

    Mpeg2.Info.hdr = Vih2;
    Mpeg2.Info.hdr.bmiHeader.biCompression = MAKEFOURCC('a', 'v', 'c', '1');
    Mpeg2.Info.dwStartTimeCode = 77;
    Mpeg2.Info.dwProfile = 100;
    Mpeg2.Info.dwLevel = 40;
    Mpeg2.Info.dwFlags = 4;
    Mpeg2.Info.cbSequenceHeader = sizeof(Mpeg2Header);
    memcpy(Mpeg2.Info.dwSequenceHeader, Mpeg2Header, sizeof(Mpeg2Header));
    PC_INIT("mpeg2_avc1", MFInitMediaTypeFromMPEG2VideoInfo(Type.Get(), &Mpeg2.Info, sizeof(Mpeg2), nullptr), 0);
    PC_INIT("mpeg2_avc1_subtype", MFInitMediaTypeFromMPEG2VideoInfo(Type.Get(), &Mpeg2.Info, sizeof(Mpeg2),
                                                                    &MFVideoFormat_H264), 0);
    Mpeg2.Info.hdr.bmiHeader.biCompression = 0;
    PC_INIT("mpeg2_plain", MFInitMediaTypeFromMPEG2VideoInfo(Type.Get(), &Mpeg2.Info, sizeof(Mpeg2),
                                                             &MFVideoFormat_MPEG2), 0);
    PC_INIT("mpeg2_short", MFInitMediaTypeFromMPEG2VideoInfo(Type.Get(), &Mpeg2.Info,
                                                             FIELD_OFFSET(MPEG2VIDEOINFO, dwSequenceHeader) + 2,
                                                             &MFVideoFormat_MPEG2), 0);

    Mpeg1.Info.hdr = Vih;
    Mpeg1.Info.hdr.bmiHeader.biCompression = 0;
    Mpeg1.Info.dwStartTimeCode = 5;
    Mpeg1.Info.cbSequenceHeader = sizeof(Mpeg2Header);
    memcpy(Mpeg1.Info.bSequenceHeader, Mpeg2Header, sizeof(Mpeg2Header));
    PC_INIT("mpeg1", MFInitMediaTypeFromMPEG1VideoInfo(Type.Get(), &Mpeg1.Info, sizeof(Mpeg1), nullptr), 0);
    PC_INIT("mpeg1_subtype", MFInitMediaTypeFromMPEG1VideoInfo(Type.Get(), &Mpeg1.Info, sizeof(Mpeg1),
                                                               &MEDIASUBTYPE_MPEG1Payload), 0);
#undef PC_INIT
}

static
VOID
PcReportVideoFormat(
    _In_z_ PCSTR Key,
    _In_opt_ const MFVIDEOFORMAT* Format,
    _In_ UINT32 Size)
{
    if (Format == nullptr)
    {
        PcReport(Key, "(null)");
        return;
    }
    PcReport(Key, "%u %s", Size, PcHex(Format, Size).c_str());
}

static
VOID
PcCheckVideoFormats(VOID)
{
    static const UINT8 Palette[] = { 1, 2, 3, 0, 4, 5, 6, 0 };
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFVideoMediaType> Video;
    MFVIDEOFORMAT* Format;
    MFVIDEOFORMAT Initialized;
    BITMAPINFOHEADER Header = {};
    UINT32 Size;
    char Name[64];
    HRESULT hr;

    static const struct
    {
        PCSTR Name;
        const GUID* Subtype;
        UINT32 Width;
        UINT32 Height;
    } Types[] =
    {
        { "mfvf_nv12", &MFVideoFormat_NV12, 640, 480 },
        { "mfvf_rgb32", &MFVideoFormat_RGB32, 33, 17 },
        { "mfvf_rgb8", &MFVideoFormat_RGB8, 16, 16 },
        { "mfvf_h264", &MFVideoFormat_H264, 1920, 1080 },
    };

    for (const auto& Each : Types)
    {
        Type = PcVideoType(*Each.Subtype, Each.Width, Each.Height);
        if (Type == nullptr)
            continue;
        if (Each.Subtype == &MFVideoFormat_RGB8)
            Type->SetBlob(MF_MT_PALETTE, Palette, sizeof(Palette));
        if (Each.Subtype == &MFVideoFormat_H264)
        {
            Type->SetBlob(MF_MT_USER_DATA, Palette, 3);
            Type->SetUINT32(MF_MT_VIDEO_ROTATION, 90);
        }
        if (Each.Subtype == &MFVideoFormat_NV12)
        {
            MFVideoArea Area = { { 0, 4 }, { 0, 2 }, 600, 400 };

            Type->SetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<const UINT8*>(&Area), sizeof(Area));
            Type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
            Type->SetUINT32(MF_MT_PAD_CONTROL_FLAGS, MFVideoPadFlag_PAD_TO_16x9);
            Type->SetUINT32(MF_MT_DRM_FLAGS, MFVideoDRMFlag_AnalogProtected);
            Type->SetUINT32(MF_MT_PAN_SCAN_ENABLED, 1);
            Type->SetUINT32(MF_MT_AVG_BITRATE, 99);
            Type->SetUINT32(MF_MT_AVG_BIT_ERROR_RATE, 3);
            Type->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, 30);
            Type->SetUINT32(MF_MT_SOURCE_CONTENT_HINT, MFVideoSrcContentHintFlag_16x9);
        }

        Format = nullptr;
        Size = 0;
        hr = MFCreateMFVideoFormatFromMFMediaType(Type.Get(), &Format, &Size);
        PcReport(Each.Name, "0x%08lX", hr);
        PcReportVideoFormat(Each.Name, Format, Size);
        if (Format != nullptr)
        {
            hr = MFCreateVideoMediaType(Format, &Video);
            sprintf_s(Name, "%s_create", Each.Name);
            PcReport(Name, "0x%08lX", hr);
            if (SUCCEEDED(hr))
            {
                PcReportAttributes(Name, Video.Get());
                sprintf_s(Name, "%s_get", Each.Name);
                PcReportVideoFormat(Name, Video->GetVideoFormat(), Video->GetVideoFormat() != nullptr ?
                                    Video->GetVideoFormat()->dwSize : 0);
            }
            MFCreateMediaType(&Type);
            hr = MFInitMediaTypeFromMFVideoFormat(Type.Get(), Format, Size);
            sprintf_s(Name, "%s_init", Each.Name);
            PcReport(Name, "0x%08lX", hr);
            PcReportAttributes(Name, Type.Get());
            MFCreateMediaType(&Type);
            hr = MFInitMediaTypeFromMFVideoFormat(Type.Get(), Format, Size - 1);
            sprintf_s(Name, "%s_init_short", Each.Name);
            PcReport(Name, "0x%08lX", hr);
            PcReport("uncompressed", "%s %lu", Each.Name, MFGetUncompressedVideoFormat(Format));
            CoTaskMemFree(Format);
        }
    }

    MFCreateMediaType(&Type);
    Format = nullptr;
    hr = MFCreateMFVideoFormatFromMFMediaType(Type.Get(), &Format, &Size);
    PcReport("mfvf_empty", "0x%08lX", hr);
    PcReportVideoFormat("mfvf_empty", Format, Format != nullptr ? Size : 0);
    CoTaskMemFree(Format);
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    Format = nullptr;
    hr = MFCreateMFVideoFormatFromMFMediaType(Type.Get(), &Format, &Size);
    PcReport("mfvf_audio", "0x%08lX", hr);
    CoTaskMemFree(Format);

    for (int Standard = 0; Standard <= 10; Standard++)
    {
        memset(&Initialized, 0xCC, sizeof(Initialized));
        hr = MFInitVideoFormat(&Initialized, static_cast<MFStandardVideoFormat>(Standard));
        sprintf_s(Name, "standard_%d", Standard);
        PcReport(Name, "0x%08lX %s", hr, SUCCEEDED(hr) ? PcHex(&Initialized, sizeof(Initialized)).c_str() : "");
    }

    for (DWORD Rgb : { 0UL, 20UL, 21UL, 22UL, 23UL, 24UL, 41UL, 77UL,
                       static_cast<DWORD>(MAKEFOURCC('N', 'V', '1', '2')) })
    {
        memset(&Initialized, 0xCC, sizeof(Initialized));
        hr = MFInitVideoFormat_RGB(&Initialized, 64, 48, Rgb);
        sprintf_s(Name, "rgb_%lu", Rgb);
        PcReport(Name, "0x%08lX %s", hr, SUCCEEDED(hr) ? PcHex(&Initialized, sizeof(Initialized)).c_str() : "");
        if (SUCCEEDED(hr))
            PcReport("uncompressed", "%s %lu", Name, MFGetUncompressedVideoFormat(&Initialized));
    }

    /* Color info packs into the DXVA extended format bits */
    {
        DWORD Dxva;

        memset(&Initialized, 0, sizeof(Initialized));
        Initialized.dwSize = sizeof(Initialized);
        Initialized.videoInfo.SourceChromaSubsampling = MFVideoChromaSubsampling_MPEG2;
        Initialized.videoInfo.InterlaceMode = MFVideoInterlace_FieldInterleavedUpperFirst;
        Initialized.videoInfo.TransferFunction = MFVideoTransFunc_709;
        Initialized.videoInfo.ColorPrimaries = MFVideoPrimaries_BT709;
        Initialized.videoInfo.TransferMatrix = MFVideoTransferMatrix_BT709;
        Initialized.videoInfo.SourceLighting = MFVideoLighting_dim;
        Initialized.videoInfo.NominalRange = MFNominalRange_16_235;
        Dxva = 0;
        hr = MFConvertColorInfoToDXVA(&Dxva, &Initialized);
        PcReport("to_dxva", "0x%08lX 0x%08lX", hr, Dxva);
        Initialized.videoInfo.TransferFunction = static_cast<MFVideoTransferFunction>(30);
        hr = MFConvertColorInfoToDXVA(&Dxva, &Initialized);
        PcReport("to_dxva_big", "0x%08lX 0x%08lX", hr, Dxva);
        for (DWORD Value : { 0x00000000UL, 0x12345678UL, 0xFFFFFFFFUL, 0x0000A8C2UL })
        {
            memset(&Initialized, 0xAB, sizeof(Initialized));
            hr = MFConvertColorInfoFromDXVA(&Initialized, Value);
            sprintf_s(Name, "from_dxva_%08lX", Value);
            PcReport(Name, "0x%08lX %s", hr, PcHex(&Initialized.videoInfo, sizeof(Initialized.videoInfo)).c_str());
        }
    }

    /* Bitmap headers */
    Header.biSize = sizeof(Header);
    Header.biWidth = 100;
    Header.biHeight = 50;
    Header.biPlanes = 1;
    Header.biBitCount = 24;
    hr = MFCreateVideoMediaTypeFromBitMapInfoHeader(&Header, 1, 1, MFVideoInterlace_Progressive, 0, 30, 1, 1000,
                                                    &Video);
    PcReport("bmih", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAttributes("bmih", Video.Get());
    Header.biHeight = -50;
    Header.biCompression = MAKEFOURCC('Y', 'U', 'Y', '2');
    Header.biBitCount = 16;
    hr = MFCreateVideoMediaTypeFromBitMapInfoHeaderEx(&Header, sizeof(Header), 4, 3,
                                                      MFVideoInterlace_FieldInterleavedLowerFirst, 0, 25, 1, 77,
                                                      &Video);
    PcReport("bmih_ex", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAttributes("bmih_ex", Video.Get());
    hr = MFCreateVideoMediaTypeFromBitMapInfoHeaderEx(&Header, sizeof(Header) - 1, 1, 1, MFVideoInterlace_Progressive,
                                                      0, 25, 1, 77, &Video);
    PcReport("bmih_ex_short", "0x%08lX", hr);

    for (const GUID* Subtype : { &MFVideoFormat_NV12, &MFVideoFormat_RGB24, &MEDIASUBTYPE_RGB24, &MFVideoFormat_H264,
                                 &MFAudioFormat_PCM })
    {
        hr = MFCreateVideoMediaTypeFromSubtype(Subtype, &Video);
        sprintf_s(Name, "from_subtype_%s", PcGuidName(*Subtype).c_str());
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            PcReportAttributes(Name, Video.Get());
            PcReportVideoFormat(Name, Video->GetVideoFormat(), Video->GetVideoFormat() != nullptr ?
                                Video->GetVideoFormat()->dwSize : 0);
        }
    }
}

static
VOID
PcCheckImageSizes(VOID)
{
    static const DWORD Fourccs[] =
    {
        118, MAKEFOURCC('4', 'P', 'x', 'x'), 41, 24, 25, 22, 21, 23, 20, 26, 30, 35, 31, 36, 113, 116, 50, 81, 80, 32,
        102, MAKEFOURCC('C', 'R', 'A', 'M'), MAKEFOURCC('C', 'R', 'A', 'N'), MAKEFOURCC('M', 'J', 'P', 'G'),
        MAKEFOURCC('I', '4', '2', '0'), MAKEFOURCC('I', 'Y', 'U', 'V'), MAKEFOURCC('N', 'V', '1', '2'),
        MAKEFOURCC('N', 'V', '2', '4'), MAKEFOURCC('Y', 'V', '1', '2'), MAKEFOURCC('Y', '4', '1', 'P'),
        MAKEFOURCC('I', 'M', 'C', '2'), MAKEFOURCC('I', 'M', 'C', '4'), MAKEFOURCC('I', 'M', 'C', '1'),
        MAKEFOURCC('I', 'M', 'C', '3'), MAKEFOURCC('4', '2', '0', 'O'), MAKEFOURCC('S', '3', '4', '0'),
        MAKEFOURCC('P', '0', '1', '0'), MAKEFOURCC('P', '0', '1', '6'), MAKEFOURCC('N', 'V', '1', '1'),
        MAKEFOURCC('Y', '4', '1', '1'), MAKEFOURCC('P', '2', '0', '8'), MAKEFOURCC('Y', 'U', 'Y', '2'),
        MAKEFOURCC('U', 'Y', 'V', 'Y'), MAKEFOURCC('Y', 'V', 'Y', 'U'), MAKEFOURCC('v', '2', '1', '0'),
        MAKEFOURCC('H', 'D', '1', '0'), MAKEFOURCC('Y', '2', '1', '0'), MAKEFOURCC('Y', '2', '1', '6'),
        MAKEFOURCC('P', '2', '1', '0'), MAKEFOURCC('P', '2', '1', '6'), MAKEFOURCC('A', 'Y', 'U', 'V'),
        MAKEFOURCC('Y', '4', '1', '0'), MAKEFOURCC('Y', '4', '1', '6'), MAKEFOURCC('v', '4', '1', '0'),
        MAKEFOURCC('Y', 'V', 'U', '9'), MAKEFOURCC('Y', '2', '1', '1'), MAKEFOURCC('I', 'A', '4', '4'),
        MAKEFOURCC('A', 'I', '4', '4'), MAKEFOURCC('I', '4', '2', '2'), MAKEFOURCC('I', '4', '4', '4'),
        MAKEFOURCC('H', '2', '6', '4'), MAKEFOURCC('N', 'V', '2', '1'), MAKEFOURCC('Y', '4', '2', '2'), 28, 0,
        MAKEFOURCC('Q', 'Q', 'Q', 'Q'),
    };
    static const SIZE Sizes[] = { { 640, 480 }, { 641, 481 }, { 1, 1 }, { 3, 3 }, { 0, 0 }, { 1920, 1080 },
                                  { 47, 1 }, { 2, 0 } };
    static const struct
    {
        PCSTR Name;
        const GUID* Subtype;
    } AmSubtypes[] =
    {
        { "am_rgb1", &MEDIASUBTYPE_RGB1 },
        { "am_rgb4", &MEDIASUBTYPE_RGB4 },
        { "am_rgb8", &MEDIASUBTYPE_RGB8 },
        { "am_rgb555", &MEDIASUBTYPE_RGB555 },
        { "am_rgb565", &MEDIASUBTYPE_RGB565 },
        { "am_rgb24", &MEDIASUBTYPE_RGB24 },
        { "am_rgb32", &MEDIASUBTYPE_RGB32 },
        { "am_argb32", &MEDIASUBTYPE_ARGB32 },
        { "am_argb1555", &MEDIASUBTYPE_ARGB1555 },
        { "am_argb4444", &MEDIASUBTYPE_ARGB4444 },
        { "am_a2r10g10b10", &MEDIASUBTYPE_A2R10G10B10 },
        { "am_a2b10g10r10", &MEDIASUBTYPE_A2B10G10R10 },
        { "am_ayuv", &MEDIASUBTYPE_AYUV },
        { "audio_pcm", &MFAudioFormat_PCM },
        { "null", &GUID_NULL },
    };
    GUID Subtype;
    UINT32 ImageSize;
    LONG Stride;
    DWORD PlaneSize;
    char Name[64];
    std::string Line;
    HRESULT hr;

    for (DWORD Fourcc : Fourccs)
    {
        Subtype = MFVideoFormat_Base;
        Subtype.Data1 = Fourcc;
        if (Fourcc > 0xFFFF)
            sprintf_s(Name, "%c%c%c%c", Fourcc & 0xFF, (Fourcc >> 8) & 0xFF, (Fourcc >> 16) & 0xFF, Fourcc >> 24);
        else
            sprintf_s(Name, "%lu", Fourcc);

        Line.clear();
        for (const SIZE& Each : Sizes)
        {
            char Part[96];

            ImageSize = 0xDEAD;
            hr = MFCalculateImageSize(Subtype, Each.cx, Each.cy, &ImageSize);
            PlaneSize = 0xDEAD;
            HRESULT PlaneHr = MFGetPlaneSize(Fourcc, Each.cx, Each.cy, &PlaneSize);
            sprintf_s(Part, " [%ldx%ld %lX:%u %lX:%lu]", Each.cx, Each.cy, hr, ImageSize, PlaneHr, PlaneSize);
            Line += Part;
        }
        PcReport(Name, "size%s", Line.c_str());

        Line.clear();
        for (DWORD Width : { 0UL, 1UL, 2UL, 3UL, 5UL, 7UL, 640UL, 641UL, 1919UL })
        {
            char Part[48];

            Stride = 0xDEAD;
            hr = MFGetStrideForBitmapInfoHeader(Fourcc, Width, &Stride);
            sprintf_s(Part, " [%lu %lX:%ld]", Width, hr, Stride);
            Line += Part;
        }
        PcReport(Name, "stride%s", Line.c_str());

        Subtype = GetAMSubtypeFromD3DFormat(Fourcc);
        PcReport(Name, "am %s d3d %lu", PcGuidName(Subtype).c_str(), GetD3DFormatFromMFSubtype(Subtype));
    }

    for (const auto& Each : AmSubtypes)
    {
        ImageSize = 0xDEAD;
        hr = MFCalculateImageSize(*Each.Subtype, 33, 7, &ImageSize);
        PcReport(Each.Name, "size 0x%08lX %u d3d %lu", hr, ImageSize, GetD3DFormatFromMFSubtype(*Each.Subtype));
    }
}

static
VOID
PcCheckBitmapSizes(VOID)
{
    struct
    {
        PCSTR Name;
        LONG Width;
        LONG Height;
        WORD BitCount;
        DWORD Compression;
        DWORD SizeImage;
        UINT32 Size;
    } Headers[] =
    {
        { "rgb24", 33, 7, 24, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb24_topdown", 33, -7, 24, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb32", 33, 7, 32, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb16", 33, 7, 16, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb16_bitfields", 33, 7, 16, BI_BITFIELDS, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb8", 33, 7, 8, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb4", 33, 7, 4, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb1", 33, 7, 1, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "rgb12", 33, 7, 12, BI_RGB, 0, sizeof(BITMAPINFOHEADER) },
        { "yuy2", 33, 7, 16, MAKEFOURCC('Y', 'U', 'Y', '2'), 0, sizeof(BITMAPINFOHEADER) },
        { "nv12", 34, 8, 12, MAKEFOURCC('N', 'V', '1', '2'), 0, sizeof(BITMAPINFOHEADER) },
        { "h264", 34, 8, 24, MAKEFOURCC('H', '2', '6', '4'), 5000, sizeof(BITMAPINFOHEADER) },
        { "h264_nosize", 34, 8, 24, MAKEFOURCC('H', '2', '6', '4'), 0, sizeof(BITMAPINFOHEADER) },
        { "short", 33, 7, 24, BI_RGB, 0, sizeof(BITMAPINFOHEADER) - 1 },
        { "rgb24_sizeimage", 33, 7, 24, BI_RGB, 9, sizeof(BITMAPINFOHEADER) },
    };
    BITMAPINFOHEADER Header;
    UINT32 Size;
    BOOL Known;
    HRESULT hr;

    for (const auto& Each : Headers)
    {
        ZeroMemory(&Header, sizeof(Header));
        Header.biSize = sizeof(Header);
        Header.biWidth = Each.Width;
        Header.biHeight = Each.Height;
        Header.biPlanes = 1;
        Header.biBitCount = Each.BitCount;
        Header.biCompression = Each.Compression;
        Header.biSizeImage = Each.SizeImage;
        Size = 0xDEAD;
        Known = 7;
        hr = MFCalculateBitmapImageSize(&Header, Each.Size, &Size, &Known);
        PcReport(Each.Name, "0x%08lX %u %d", hr, Size, Known);
    }
}

static
VOID
PcCheckBottomUp(VOID)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Subtype;
        INT32 Stride;
    } Types[] =
    {
        { "rgb32", &MFVideoFormat_RGB32, 0 },
        { "rgb32_negative", &MFVideoFormat_RGB32, -256 },
        { "rgb32_positive", &MFVideoFormat_RGB32, 256 },
        { "rgb24", &MFVideoFormat_RGB24, 0 },
        { "rgb8", &MFVideoFormat_RGB8, 0 },
        { "argb32", &MFVideoFormat_ARGB32, 0 },
        { "rgb565", &MFVideoFormat_RGB565, 0 },
        { "rgb555", &MFVideoFormat_RGB555, 0 },
        { "a2r10", &MFVideoFormat_A2R10G10B10, 0 },
        { "a16f", &MFVideoFormat_A16B16G16R16F, 0 },
        { "nv12", &MFVideoFormat_NV12, 0 },
        { "nv12_negative", &MFVideoFormat_NV12, -64 },
        { "yuy2", &MFVideoFormat_YUY2, 0 },
        { "audio", &MFAudioFormat_PCM, 0 },
    };
    ComPtr<IMFMediaType> Type;
    BOOL BottomUp;
    HRESULT hr;

    for (const auto& Each : Types)
    {
        Type = PcVideoType(*Each.Subtype, 64, 64);
        if (Type == nullptr)
            continue;
        if (Each.Subtype == &MFAudioFormat_PCM)
            Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        if (Each.Stride != 0)
            Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(Each.Stride));
        BottomUp = 7;
        hr = MFIsBottomUpFormat(Type.Get(), &BottomUp);
        PcReport(Each.Name, "0x%08lX %d", hr, BottomUp);
    }

    MFCreateMediaType(&Type);
    BottomUp = 7;
    hr = MFIsBottomUpFormat(Type.Get(), &BottomUp);
    PcReport("empty", "0x%08lX %d", hr, BottomUp);
    PcReport("null", "0x%08lX", MFIsBottomUpFormat(nullptr, &BottomUp));
}

static
VOID
PcCheckFormatMaps(VOID)
{
    std::string Line;
    char Part[32];

    for (DWORD Format = 0; Format < 130; Format++)
    {
        DXGI_FORMAT Dxgi = MFMapDX9FormatToDXGIFormat(Format);

        if (Dxgi != DXGI_FORMAT_UNKNOWN)
        {
            sprintf_s(Part, " %lu:%u", Format, Dxgi);
            Line += Part;
        }
    }
    static const DWORD Fourccs[] =
    {
        MAKEFOURCC('N', 'V', '1', '2'), MAKEFOURCC('Y', 'U', 'Y', '2'), MAKEFOURCC('A', 'Y', 'U', 'V'),
        MAKEFOURCC('P', '0', '1', '0'), MAKEFOURCC('P', '0', '1', '6'), MAKEFOURCC('Y', '2', '1', '0'),
        MAKEFOURCC('Y', '2', '1', '6'), MAKEFOURCC('Y', '4', '1', '0'), MAKEFOURCC('Y', '4', '1', '6'),
        MAKEFOURCC('N', 'V', '1', '1'), MAKEFOURCC('I', '4', '2', '0'), MAKEFOURCC('A', 'I', '4', '4'),
        MAKEFOURCC('I', 'A', '4', '4'), MAKEFOURCC('P', '2', '0', '8'), MAKEFOURCC('V', '2', '0', '8'),
        MAKEFOURCC('V', '4', '0', '8'), MAKEFOURCC('Y', 'V', '1', '2'), MAKEFOURCC('U', 'Y', 'V', 'Y'),
        MAKEFOURCC('4', '2', '0', 'O'), MAKEFOURCC('Y', '4', '2', '2'), MAKEFOURCC('P', '2', '1', '0'),
        MAKEFOURCC('P', '2', '1', '6'), MAKEFOURCC('I', '4', '2', '2'), MAKEFOURCC('I', '4', '4', '4'),
        MAKEFOURCC('N', 'V', '2', '1'), MAKEFOURCC('Y', 'V', 'Y', 'U'), MAKEFOURCC('D', 'X', 'T', '1'),
        MAKEFOURCC('D', 'X', 'T', '2'), MAKEFOURCC('D', 'X', 'T', '3'), MAKEFOURCC('D', 'X', 'T', '4'),
        MAKEFOURCC('D', 'X', 'T', '5'),
    };

    for (DWORD Fourcc : Fourccs)
    {
        sprintf_s(Part, " %c%c%c%c:%u", Fourcc & 0xFF, (Fourcc >> 8) & 0xFF, (Fourcc >> 16) & 0xFF, Fourcc >> 24,
                  MFMapDX9FormatToDXGIFormat(Fourcc));
        Line += Part;
    }
    PcReport("dx9_to_dxgi", "%s", Line.c_str());

    Line.clear();
    for (UINT Format = 0; Format <= 191; Format++)
    {
        DWORD Dx9 = MFMapDXGIFormatToDX9Format(static_cast<DXGI_FORMAT>(Format));

        if (Dx9 != 0)
        {
            sprintf_s(Part, " %u:%08lX", Format, Dx9);
            Line += Part;
        }
    }
    PcReport("dxgi_to_dx9", "%s", Line.c_str());
}

static
VOID
PcCheckFrameRates(VOID)
{
    static const UINT64 Durations[] = { 0, 1, 166666, 166667, 166833, 200000, 333333, 333334, 333366, 333667, 400000,
                                        416666, 416667, 417083, 417084, 500000, 1000000, 10000000, 10000001, 333000,
                                        100000000ULL, 0xFFFFFFFFULL, 0x100000000ULL };
    static const UINT32 Rates[][2] = { { 30, 1 }, { 30000, 1001 }, { 24000, 1001 }, { 25, 1 }, { 60000, 1001 },
                                       { 60, 1 }, { 24, 1 }, { 50, 1 }, { 0, 1 }, { 1, 0 }, { 0, 0 }, { 7, 3 },
                                       { 120, 1 }, { 1000000, 1 }, { 1, 1000000 }, { 0xFFFFFFFF, 1 } };
    UINT32 Numerator;
    UINT32 Denominator;
    UINT64 Duration;
    std::string Line;
    char Part[64];
    HRESULT hr;

    for (UINT64 Each : Durations)
    {
        Numerator = Denominator = 0xDEAD;
        hr = MFAverageTimePerFrameToFrameRate(Each, &Numerator, &Denominator);
        sprintf_s(Part, " [%llu %lX %u/%u]", Each, hr, Numerator, Denominator);
        Line += Part;
    }
    PcReport("to_rate", "%s", Line.c_str());

    Line.clear();
    for (const auto& Each : Rates)
    {
        Duration = 0xDEAD;
        hr = MFFrameRateToAverageTimePerFrame(Each[0], Each[1], &Duration);
        sprintf_s(Part, " [%u/%u %lX %llu]", Each[0], Each[1], hr, Duration);
        Line += Part;
    }
    PcReport("to_duration", "%s", Line.c_str());
}

static
VOID
PcCheckHelpers(VOID)
{
    static const float Floats[] = { 0.0f, -0.0f, 1.0f, -2.5f, 65504.0f, 65520.0f, 1e-5f, 6e-8f, 1e-10f, 1e10f,
                                    0.333333f };
    WORD Halves[_countof(Floats)];
    float Back[_countof(Floats)];
    BYTE Source[8 * 5];
    BYTE Destination[12 * 5];
    HRESULT hr;

    hr = MFConvertToFP16Array(Halves, Floats, _countof(Floats));
    PcReport("to_fp16", "0x%08lX %s", hr, PcHex(Halves, sizeof(Halves)).c_str());
    hr = MFConvertFromFP16Array(Back, Halves, _countof(Halves));
    PcReport("from_fp16", "0x%08lX %s", hr, PcHex(Back, sizeof(Back)).c_str());
    {
        WORD Special[] = { 0x7C00, 0xFC00, 0x7E00, 0x0001, 0x03FF, 0x8001 };
        float Out[_countof(Special)];

        hr = MFConvertFromFP16Array(Out, Special, _countof(Special));
        PcReport("from_fp16_special", "0x%08lX %s", hr, PcHex(Out, sizeof(Out)).c_str());
    }

    for (int Index = 0; Index < static_cast<int>(sizeof(Source)); Index++)
        Source[Index] = static_cast<BYTE>(Index);
    memset(Destination, 0xEE, sizeof(Destination));
    hr = MFCopyImage(Destination, 12, Source, 8, 6, 5);
    PcReport("copy", "0x%08lX %s", hr, PcHex(Destination, sizeof(Destination)).c_str());
    memset(Destination, 0xEE, sizeof(Destination));
    hr = MFCopyImage(Destination + 12 * 4, -12, Source, 8, 6, 5);
    PcReport("copy_flip", "0x%08lX %s", hr, PcHex(Destination, sizeof(Destination)).c_str());
    hr = MFCopyImage(Destination, 12, Source, 8, 0, 5);
    PcReport("copy_zero", "0x%08lX", hr);
}

static
VOID
PcCheckWrapAndCompare(VOID)
{
    ComPtr<IMFMediaType> Inner = PcVideoType(MFVideoFormat_NV12, 320, 240);
    ComPtr<IMFMediaType> Wrapped;
    ComPtr<IMFMediaType> Unwrapped;
    ComPtr<IMFMediaType> Partial;
    ComPtr<IMFMediaType> Stored;
    ComPtr<IStream> Stream;
    std::vector<UINT8> Bytes;
    LARGE_INTEGER Zero = {};
    STATSTG Stat;
    ULONG Done;
    HRESULT hr;

    if (Inner == nullptr)
        return;

    hr = MFWrapMediaType(Inner.Get(), MFMediaType_Protected, MFVideoFormat_H264, &Wrapped);
    PcReport("wrap", "0x%08lX", hr);
    PcReportAttributes("wrap", Wrapped.Get());
    if (Wrapped != nullptr)
    {
        hr = MFUnwrapMediaType(Wrapped.Get(), &Unwrapped);
        PcReport("unwrap", "0x%08lX", hr);
        PcReportAttributes("unwrap", Unwrapped.Get());
    }
    hr = MFUnwrapMediaType(Inner.Get(), &Unwrapped);
    PcReport("unwrap_plain", "0x%08lX", hr);

    MFCreateMediaType(&Partial);
    PcReport("compare_empty", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    PcReport("compare_major", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    PcReport("compare_subtype", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->SetUINT32(MF_MT_DEFAULT_STRIDE, 320);
    PcReport("compare_extra", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->DeleteItem(MF_MT_DEFAULT_STRIDE);
    Partial->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    PcReport("compare_differs", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->DeleteItem(MF_MT_INTERLACE_MODE);
    Partial->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    PcReport("compare_major_differs", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));
    Partial->DeleteItem(MF_MT_MAJOR_TYPE);
    PcReport("compare_no_major", "%d", MFCompareFullToPartialMediaType(Inner.Get(), Partial.Get()));

    {
        VIDEOINFOHEADER Vih = {};
        WAVEFORMATEX Wave = {};
        UINT8 Raw[256] = {};
        static const struct
        {
            PCSTR Name;
            const GUID* Format;
            UINT32 Size;
        } Sizes[] =
        {
            { "vih_ok", &FORMAT_VideoInfo, sizeof(VIDEOINFOHEADER) },
            { "vih_short", &FORMAT_VideoInfo, sizeof(VIDEOINFOHEADER) - 1 },
            { "vih2_ok", &FORMAT_VideoInfo2, sizeof(VIDEOINFOHEADER2) },
            { "vih2_short", &FORMAT_VideoInfo2, sizeof(VIDEOINFOHEADER2) - 1 },
            { "wfx_ok", &FORMAT_WaveFormatEx, sizeof(WAVEFORMATEX) },
            { "wfx_16", &FORMAT_WaveFormatEx, 16 },
            { "wfx_short", &FORMAT_WaveFormatEx, 15 },
            { "mpeg2_ok", &FORMAT_MPEG2Video, sizeof(MPEG2VIDEOINFO) },
            { "mpeg2_short", &FORMAT_MPEG2Video, sizeof(MPEG2VIDEOINFO) - 5 },
            { "mpeg1_ok", &FORMAT_MPEGVideo, sizeof(MPEG1VIDEOINFO) },
            { "mpeg1_short", &FORMAT_MPEGVideo, sizeof(MPEG1VIDEOINFO) - 5 },
            { "mfvf_ok", &FORMAT_MFVideoFormat, sizeof(MFVIDEOFORMAT) },
            { "mfvf_short", &FORMAT_MFVideoFormat, sizeof(MFVIDEOFORMAT) - 1 },
            { "other", &GUID_NULL, 0 },
            { "other_some", &FORMAT_DvInfo, 3 },
        };

        UNREFERENCED_PARAMETER(Vih);
        UNREFERENCED_PARAMETER(Wave);
        for (const auto& Each : Sizes)
            PcReport(Each.Name, "0x%08lX", MFValidateMediaTypeSize(*Each.Format, Raw, Each.Size));
        PcReport("vih_null", "0x%08lX", MFValidateMediaTypeSize(FORMAT_VideoInfo, nullptr, 0));
        reinterpret_cast<WAVEFORMATEX*>(Raw)->cbSize = 30;
        PcReport("wfx_cb", "0x%08lX", MFValidateMediaTypeSize(FORMAT_WaveFormatEx, Raw, sizeof(WAVEFORMATEX)));
        PcReport("wfx_cb_ok", "0x%08lX", MFValidateMediaTypeSize(FORMAT_WaveFormatEx, Raw, sizeof(WAVEFORMATEX) + 30));
        reinterpret_cast<WAVEFORMATEX*>(Raw)->cbSize = 0;
        reinterpret_cast<VIDEOINFOHEADER*>(Raw)->bmiHeader.biSize = 60;
        PcReport("vih_bisize", "0x%08lX", MFValidateMediaTypeSize(FORMAT_VideoInfo, Raw, sizeof(VIDEOINFOHEADER)));
        reinterpret_cast<VIDEOINFOHEADER*>(Raw)->bmiHeader.biSize = 0;
        reinterpret_cast<MPEG2VIDEOINFO*>(Raw)->cbSequenceHeader = 40;
        PcReport("mpeg2_seq", "0x%08lX", MFValidateMediaTypeSize(FORMAT_MPEG2Video, Raw, sizeof(MPEG2VIDEOINFO)));
    }

    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = MFSerializeMediaTypeToStream(Inner.Get(), Stream.Get());
    Stream->Stat(&Stat, STATFLAG_NONAME);
    Bytes.resize(static_cast<SIZE_T>(Stat.cbSize.QuadPart));
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    Stream->Read(Bytes.data(), static_cast<ULONG>(Bytes.size()), &Done);
    PcReport("serialize", "0x%08lX %s", hr, PcHex(Bytes.data(), Done).c_str());
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    hr = MFDeserializeMediaTypeFromStream(&Stored, Stream.Get());
    PcReport("deserialize", "0x%08lX", hr);
    PcReportAttributes("deserialize", Stored.Get());

    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = MFSerializeMediaTypeToStream(nullptr, Stream.Get());
    Stream->Stat(&Stat, STATFLAG_NONAME);
    Bytes.resize(static_cast<SIZE_T>(Stat.cbSize.QuadPart));
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    Stream->Read(Bytes.data(), static_cast<ULONG>(Bytes.size()), &Done);
    PcReport("serialize_null", "0x%08lX %s", hr, PcHex(Bytes.data(), Done).c_str());
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    hr = MFDeserializeMediaTypeFromStream(&Stored, Stream.Get());
    PcReport("deserialize_null", "0x%08lX %d", hr, Stored.Get() != nullptr);
}

static
VOID
PcCheckProperties(VOID)
{
    ComPtr<IMFMediaType> Type = PcVideoType(MFVideoFormat_NV12, 160, 120);
    ComPtr<IMFMediaType> Back;
    ComPtr<IPropertyStore> Store;
    ComPtr<IUnknown> Unknown;
    PROPERTYKEY Key;
    PROPVARIANT Value;
    DWORD Count;
    HRESULT hr;

    if (Type == nullptr)
        return;

    Type->SetString(MF_MT_USER_DATA, L"text");
    hr = MFCreatePropertiesFromMediaType(Type.Get(), IID_PPV_ARGS(&Store));
    PcReport("properties", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Count = 0;
        Store->GetCount(&Count);
        PcReport("properties_count", "%lu", Count);
        for (DWORD Index = 0; Index < Count; Index++)
        {
            char Name[64];

            PropVariantInit(&Value);
            Store->GetAt(Index, &Key);
            Store->GetValue(Key, &Value);
            sprintf_s(Name, "properties[%lu]", Index);
            PcReport(Name, "%s %lu %s", PcGuidName(Key.fmtid).c_str(), Key.pid, PcValueText(&Value).c_str());
            PropVariantClear(&Value);
        }
        hr = MFCreateMediaTypeFromProperties(Store.Get(), &Back);
        PcReport("from_properties", "0x%08lX", hr);
        PcReportAttributes("from_properties", Back.Get());
    }
    hr = MFCreatePropertiesFromMediaType(Type.Get(), IID_IMFAttributes, &Unknown);
    PcReport("properties_attributes", "0x%08lX", hr);
}

static
VOID
PcCheckMux(VOID)
{
    ComPtr<IMFCollection> Collection;
    ComPtr<IMFMediaType> Mux;
    HRESULT hr;

    if (FAILED(MFCreateCollection(&Collection)))
        return;
    Collection->AddElement(PcVideoType(MFVideoFormat_H264, 640, 480).Get());
    Collection->AddElement(PcAudioType(MFAudioFormat_AAC, 48000, 2, 16).Get());
    hr = MFCreateMuxStreamMediaType(Collection.Get(), &Mux);
    PcReport("mux", "0x%08lX", hr);
    if (FAILED(hr))
        return;
    PcReportAttributes("mux", Mux.Get());

    {
        ComPtr<IMFMuxStreamMediaTypeManager> Manager;
        ComPtr<IMFMediaType> Stream;
        ComPtr<IMFCollection> Empty;
        ULONGLONG Mask;
        DWORD Count;
        DWORD Flags;

        hr = Mux->GetUnknown(MF_MEDIATYPE_MULTIPLEXED_MANAGER, IID_PPV_ARGS(&Manager));
        PcReport("mux_manager", "0x%08lX", hr);
        if (FAILED(hr))
            return;
        Count = 77;
        hr = Manager->GetStreamCount(&Count);
        PcReport("mux_count", "0x%08lX %lu", hr, Count);
        hr = Manager->GetMediaType(1, &Stream);
        PcReport("mux_type1", "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            Flags = 0;
            Stream->IsEqual(PcAudioType(MFAudioFormat_AAC, 48000, 2, 16).Get(), &Flags);
            PcReport("mux_type1_equal", "0x%lX", Flags);
        }
        hr = Manager->GetMediaType(2, &Stream);
        PcReport("mux_type2", "0x%08lX", hr);
        Count = 77;
        hr = Manager->GetStreamConfigurationCount(&Count);
        PcReport("mux_configs", "0x%08lX %lu", hr, Count);
        PcReport("mux_add3", "0x%08lX", Manager->AddStreamConfiguration(3));
        PcReport("mux_add3_again", "0x%08lX", Manager->AddStreamConfiguration(3));
        PcReport("mux_add1", "0x%08lX", Manager->AddStreamConfiguration(1));
        PcReport("mux_add4", "0x%08lX", Manager->AddStreamConfiguration(4));
        PcReport("mux_add0", "0x%08lX", Manager->AddStreamConfiguration(0));
        Count = 77;
        Manager->GetStreamConfigurationCount(&Count);
        PcReport("mux_configs_after", "%lu", Count);
        for (DWORD Index = 0; Index < Count + 1; Index++)
        {
            char Name[48];

            Mask = 77;
            hr = Manager->GetStreamConfiguration(Index, &Mask);
            sprintf_s(Name, "mux_config_%lu", Index);
            PcReport(Name, "0x%08lX %llu", hr, Mask);
        }
        PcReport("mux_remove3", "0x%08lX", Manager->RemoveStreamConfiguration(3));
        PcReport("mux_remove3_again", "0x%08lX", Manager->RemoveStreamConfiguration(3));
        Count = 77;
        Manager->GetStreamConfigurationCount(&Count);
        PcReport("mux_configs_removed", "%lu", Count);

        MFCreateCollection(&Empty);
        hr = MFCreateMuxStreamMediaType(Empty.Get(), &Mux);
        PcReport("mux_empty", "0x%08lX", hr);
        Empty->AddElement(PcVideoType(MFVideoFormat_H264, 64, 64).Get());
        hr = MFCreateMuxStreamMediaType(Empty.Get(), &Mux);
        PcReport("mux_one", "0x%08lX", hr);
    }
}

static
VOID
PcReportAmFor(
    _In_z_ PCSTR Name,
    _In_ IMFMediaType* Type,
    _In_ REFGUID Format)
{
    AM_MEDIA_TYPE* AmType = nullptr;
    ComPtr<IMFMediaType> Back;
    char Key[96];
    HRESULT hr;

    hr = MFCreateAMMediaTypeFromMFMediaType(Type, Format, &AmType);
    PcReport(Name, "0x%08lX", hr);
    if (FAILED(hr) || AmType == nullptr)
        return;
    PcReportAmType(Name, AmType);
    hr = MFCreateMediaTypeFromRepresentation(AM_MEDIA_TYPE_REPRESENTATION, AmType, &Back);
    sprintf_s(Key, "%s_back", Name);
    PcReport(Key, "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAttributes(Key, Back.Get());
    CoTaskMemFree(AmType->pbFormat);
    CoTaskMemFree(AmType);
}

static
VOID
PcCheckDetails(VOID)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Subtype;
        UINT32 Width;
        UINT32 Height;
    } Layouts[] =
    {
        { "lay_p010", &MFVideoFormat_P010, 641, 481 },
        { "lay_i420", &MFVideoFormat_I420, 641, 481 },
        { "lay_rgb24", &MFVideoFormat_RGB24, 33, 7 },
        { "lay_rgb8", &MFVideoFormat_RGB8, 33, 7 },
        { "lay_rgb565", &MFVideoFormat_RGB565, 33, 7 },
        { "lay_rgb555", &MFVideoFormat_RGB555, 33, 7 },
        { "lay_argb32", &MFVideoFormat_ARGB32, 33, 7 },
        { "lay_a2r10", &MFVideoFormat_A2R10G10B10, 33, 7 },
        { "lay_ayuv", &MFVideoFormat_AYUV, 33, 7 },
        { "lay_uyvy", &MFVideoFormat_UYVY, 33, 7 },
        { "lay_v210", &MFVideoFormat_v210, 33, 7 },
        { "lay_y41p", &MFVideoFormat_Y41P, 33, 7 },
        { "lay_i444", &MFVideoFormat_I444, 33, 7 },
        { "lay_l8", &MFVideoFormat_L8, 33, 7 },
        { "lay_hevc", &MFVideoFormat_HEVC, 33, 7 },
    };
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Other;
    AM_MEDIA_TYPE AmType;
    char Name[64];
    DWORD Flags;
    HRESULT hr;

    for (const auto& Each : Layouts)
    {
        Type = PcVideoType(*Each.Subtype, Each.Width, Each.Height);
        if (Type == nullptr)
            continue;
        PcReportAmFor(Each.Name, Type.Get(), FORMAT_VideoInfo);
        sprintf_s(Name, "%s_mfvf", Each.Name);
        PcReportAmFor(Name, Type.Get(), FORMAT_MFVideoFormat);
    }

    Type = PcVideoType(MFVideoFormat_NV12, 640, 480);
    Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 1024);
    PcReportAmFor("nv12_padded", Type.Get(), FORMAT_VideoInfo2);
    Type = PcVideoType(MFVideoFormat_RGB32, 64, 32);
    Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 256);
    PcReportAmFor("rgb32_topdown", Type.Get(), FORMAT_VideoInfo2);
    Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 512);
    PcReportAmFor("rgb32_wide", Type.Get(), FORMAT_VideoInfo);
    Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(-512));
    PcReportAmFor("rgb32_wide_up", Type.Get(), FORMAT_VideoInfo);

    {
        MFVideoArea Area = { { 0, 4 }, { 0, 2 }, 600, 400 };
        MFVideoArea Pan = { { 0, 8 }, { 0, 6 }, 500, 300 };

        Type = PcVideoType(MFVideoFormat_YUY2, 640, 480);
        Type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<const UINT8*>(&Area), sizeof(Area));
        PcReportAmFor("yuy2_min_display", Type.Get(), FORMAT_VideoInfo2);
        Type = PcVideoType(MFVideoFormat_YUY2, 640, 480);
        Type->SetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<const UINT8*>(&Area), sizeof(Area));
        PcReportAmFor("yuy2_geometric", Type.Get(), FORMAT_VideoInfo2);
        Type->SetBlob(MF_MT_PAN_SCAN_APERTURE, reinterpret_cast<const UINT8*>(&Pan), sizeof(Pan));
        Type->SetUINT32(MF_MT_PAN_SCAN_ENABLED, 1);
        PcReportAmFor("yuy2_pan_scan", Type.Get(), FORMAT_VideoInfo2);
    }

    for (UINT32 Mode = 0; Mode <= 8; Mode++)
    {
        Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
        Type->SetUINT32(MF_MT_INTERLACE_MODE, Mode);
        sprintf_s(Name, "interlace_%u", Mode);
        PcReportAmFor(Name, Type.Get(), FORMAT_VideoInfo2);
    }
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->DeleteItem(MF_MT_INTERLACE_MODE);
    PcReportAmFor("interlace_missing", Type.Get(), FORMAT_VideoInfo2);

    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->SetUINT32(MF_MT_DRM_FLAGS, MFVideoDRMFlag_DigitallyProtected);
    Type->SetUINT32(MF_MT_PAD_CONTROL_FLAGS, MFVideoPadFlag_PAD_TO_4x3);
    Type->SetUINT32(MF_MT_SOURCE_CONTENT_HINT, MFVideoSrcContentHintFlag_235_1);
    Type->SetUINT32(MF_MT_VIDEO_LIGHTING, MFVideoLighting_office);
    PcReportAmFor("flags", Type.Get(), FORMAT_VideoInfo2);
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10);
    Type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_2084);
    Type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT2020);
    PcReportAmFor("hdr_colors", Type.Get(), FORMAT_VideoInfo2);
    Type->SetUINT32(MF_MT_YUV_MATRIX, 7);
    Type->SetUINT32(MF_MT_VIDEO_CHROMA_SITING, 9);
    Type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, 6);
    PcReportAmFor("bad_colors", Type.Get(), FORMAT_VideoInfo2);

    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 0);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 0);
    Type->SetUINT32(MF_MT_SAMPLE_SIZE, 5);
    PcReportAmFor("nv12_flags_off", Type.Get(), FORMAT_VideoInfo);
    Type = PcVideoType(MFVideoFormat_H264, 64, 64);
    Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 1);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
    Type->SetUINT32(MF_MT_SAMPLE_SIZE, 1234);
    PcReportAmFor("h264_flags_on", Type.Get(), FORMAT_VideoInfo);
    PcReportAmFor("h264_flags_on_mpeg2", Type.Get(), FORMAT_MPEG2Video);
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 1);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
    Type->SetUINT32(MF_MT_SAMPLE_SIZE, 4);
    PcReportAmFor("pcm_flags_on", Type.Get(), FORMAT_WaveFormatEx);
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->DeleteItem(MF_MT_FRAME_SIZE);
    PcReportAmFor("nv12_no_size", Type.Get(), FORMAT_VideoInfo);
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->DeleteItem(MF_MT_SUBTYPE);
    PcReportAmFor("video_no_subtype", Type.Get(), FORMAT_VideoInfo);
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->DeleteItem(MF_MT_MAJOR_TYPE);
    PcReportAmFor("no_major", Type.Get(), GUID_NULL);
    PcReportAmFor("no_major_vih", Type.Get(), FORMAT_VideoInfo);
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->DeleteItem(MF_MT_FRAME_RATE);
    Type->DeleteItem(MF_MT_PIXEL_ASPECT_RATIO);
    PcReportAmFor("nv12_no_rate", Type.Get(), FORMAT_VideoInfo2);
    for (const GUID* Subtype : { &MFVideoFormat_MPEG2, &MFVideoFormat_H264, &MFVideoFormat_HEVC, &MFVideoFormat_MP4V,
                                 &MFVideoFormat_WMV3, &MFVideoFormat_MJPG, &MEDIASUBTYPE_MPEG1Payload,
                                 &MFVideoFormat_H264_ES, &MFVideoFormat_AV1 })
    {
        Type = PcVideoType(*Subtype, 64, 64);
        sprintf_s(Name, "default_%s", PcGuidName(*Subtype).c_str());
        PcReportAmFor(Name, Type.Get(), GUID_NULL);
    }
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    Type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<const UINT8*>("seq"), 3);
    PcReportAmFor("nv12_seq_default", Type.Get(), GUID_NULL);
    for (const GUID* Major : { &MFMediaType_Image, &MFMediaType_SAMI, &MFMediaType_Binary })
    {
        if (FAILED(MFCreateMediaType(&Type)))
            continue;
        Type->SetGUID(MF_MT_MAJOR_TYPE, *Major);
        sprintf_s(Name, "major_%s", PcGuidName(*Major).c_str());
        PcReportAmFor(Name, Type.Get(), GUID_NULL);
    }

    /* AM types whose flags disagree with the format block */
    {
        VIDEOINFOHEADER Vih = {};

        Vih.bmiHeader.biSize = sizeof(Vih.bmiHeader);
        Vih.bmiHeader.biWidth = 64;
        Vih.bmiHeader.biHeight = 64;
        Vih.bmiHeader.biPlanes = 1;
        Vih.bmiHeader.biBitCount = 12;
        Vih.bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
        ZeroMemory(&AmType, sizeof(AmType));
        AmType.majortype = MEDIATYPE_Video;
        AmType.subtype = MEDIASUBTYPE_NV12;
        AmType.bFixedSizeSamples = FALSE;
        AmType.bTemporalCompression = TRUE;
        AmType.lSampleSize = 5;
        AmType.formattype = FORMAT_VideoInfo;
        AmType.cbFormat = sizeof(Vih);
        AmType.pbFormat = reinterpret_cast<BYTE*>(&Vih);
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_contradict", "0x%08lX", hr);
        PcReportAttributes("from_am_contradict", Type.Get());
        AmType.subtype = MEDIASUBTYPE_YUY2;
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_subtype_wins", "0x%08lX", hr);
        PcReportAttributes("from_am_subtype_wins", Type.Get());
        AmType.subtype = MEDIASUBTYPE_RGB24;
        Vih.bmiHeader.biCompression = BI_RGB;
        Vih.bmiHeader.biBitCount = 24;
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_rgb24", "0x%08lX", hr);
        PcReportAttributes("from_am_rgb24", Type.Get());
        AmType.cbFormat = sizeof(Vih) - 1;
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_short", "0x%08lX", hr);
        PcReportAttributes("from_am_short", Type.Get());
        AmType.formattype = FORMAT_DvInfo;
        AmType.cbFormat = 0;
        AmType.pbFormat = nullptr;
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_dvinfo", "0x%08lX", hr);
        PcReportAttributes("from_am_dvinfo", Type.Get());
        AmType.majortype = MEDIATYPE_Stream;
        AmType.formattype = GUID_NULL;
        AmType.bFixedSizeSamples = TRUE;
        AmType.bTemporalCompression = FALSE;
        MFCreateMediaType(&Type);
        Type->SetUINT32(MF_MT_AVG_BITRATE, 7);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        PcReport("from_am_stream", "0x%08lX", hr);
        PcReportAttributes("from_am_stream", Type.Get());
    }

    /* Wave formats built by hand around the extensible choice */
    {
        static const struct
        {
            PCSTR Name;
            UINT32 Channels;
            UINT32 Bits;
            UINT32 Prefer;
            UINT32 Mask;
            UINT32 Valid;
        } Waves[] =
        {
            { "wave_1ch", 1, 16, 0, 0, 0 },
            { "wave_3ch", 3, 16, 0, 0, 0 },
            { "wave_4ch", 4, 16, 0, 0, 0 },
            { "wave_5ch", 5, 16, 0, 0, 0 },
            { "wave_6ch", 6, 16, 0, 0, 0 },
            { "wave_7ch", 7, 16, 0, 0, 0 },
            { "wave_9ch", 9, 16, 0, 0, 0 },
            { "wave_6ch_prefer", 6, 16, 1, 0, 0 },
            { "wave_2ch_mask", 2, 16, 0, 3, 0 },
            { "wave_2ch_oddmask", 2, 16, 0, 0x30, 0 },
            { "wave_2ch_24_prefer", 2, 24, 1, 0, 0 },
            { "wave_2ch_8", 2, 8, 0, 0, 0 },
            { "wave_2ch_32", 2, 32, 0, 0, 0 },
            { "wave_2ch_valid_same", 2, 16, 0, 0, 16 },
            { "wave_6ch_prefer_mask", 6, 16, 1, 0x3F, 0 },
        };
        WAVEFORMATEX* Converted;
        UINT32 Size;

        for (const auto& Each : Waves)
        {
            Type = PcAudioType(MFAudioFormat_PCM, 48000, Each.Channels, Each.Bits);
            if (Each.Prefer != 0)
                Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, 1);
            if (Each.Mask != 0)
                Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, Each.Mask);
            if (Each.Valid != 0)
                Type->SetUINT32(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE, Each.Valid);
            Converted = nullptr;
            Size = 0;
            hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
            PcReport(Each.Name, "0x%08lX %u %s", hr, Size, Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
            CoTaskMemFree(Converted);
        }

        Type = PcAudioType(MFAudioFormat_PCM, 48000, 2, 16);
        Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_BLOCK, 64);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 1);
        PcReport("wave_samples_per_block", "0x%08lX %u %s", hr, Size,
                 Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
        CoTaskMemFree(Converted);
        Type = PcAudioType(MFAudioFormat_PCM, 48000, 2, 16);
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
        PcReport("wave_video_major", "0x%08lX", hr);
        CoTaskMemFree(Converted);
        Type = PcAudioType(MFAudioFormat_PCM, 48000, 2, 16);
        Type->DeleteItem(MF_MT_SUBTYPE);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
        PcReport("wave_no_subtype", "0x%08lX", hr);
        CoTaskMemFree(Converted);
        Type = PcAudioType(MFAudioFormat_PCM, 48000, 2, 16);
        Type->SetBlob(MF_MT_USER_DATA, reinterpret_cast<const UINT8*>("abcd"), 4);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
        PcReport("wave_pcm_user_data", "0x%08lX %u %s", hr, Size,
                 Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
        CoTaskMemFree(Converted);
        Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 3);
        Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
        PcReport("wave_aac_user_data", "0x%08lX %u %s", hr, Size,
                 Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
        CoTaskMemFree(Converted);
        Type->DeleteItem(MF_MT_USER_DATA);
        Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
        Converted = nullptr;
        hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
        PcReport("wave_aac_no_user_data", "0x%08lX %u %s", hr, Size,
                 Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
        CoTaskMemFree(Converted);
    }

    /* Wave format init on a type that already has items */
    {
        WAVEFORMATEX Pcm = { WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0 };

        Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
        hr = MFInitMediaTypeFromWaveFormatEx(Type.Get(), &Pcm, sizeof(Pcm));
        PcReport("wave_over_video", "0x%08lX", hr);
        PcReportAttributes("wave_over_video", Type.Get());
        Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
        hr = MFInitMediaTypeFromVideoInfoHeader(Type.Get(), nullptr, 0, nullptr);
        PcReport("vih_null", "0x%08lX", hr);
    }

    /* Color info packing at the edges */
    {
        MFVIDEOFORMAT Format = {};
        DWORD Dxva;
        static const UINT32 Values[][6] =
        {
            { 7, 0, 0, 0, 0, 0 },
            { 0, 8, 0, 0, 0, 0 },
            { 0, 7, 0, 0, 0, 0 },
            { 0, 0, 5, 0, 0, 0 },
            { 0, 0, 4, 0, 0, 0 },
            { 0, 0, 0, 5, 0, 0 },
            { 0, 0, 0, 4, 0, 0 },
            { 0, 0, 0, 0, 13, 0 },
            { 0, 0, 0, 0, 12, 0 },
            { 0, 0, 0, 0, 31, 0 },
            { 0, 0, 0, 0, 0, 18 },
            { 0, 0, 0, 0, 0, 17 },
            { 0, 0, 0, 0, 0, 31 },
        };

        for (const auto& Each : Values)
        {
            Format.dwSize = sizeof(Format);
            Format.videoInfo.TransferMatrix = static_cast<MFVideoTransferMatrix>(Each[0]);
            Format.videoInfo.SourceChromaSubsampling = static_cast<MFVideoChromaSubsampling>(Each[1]);
            Format.videoInfo.NominalRange = static_cast<MFNominalRange>(Each[2]);
            Format.videoInfo.SourceLighting = static_cast<MFVideoLighting>(Each[3]);
            Format.videoInfo.ColorPrimaries = static_cast<MFVideoPrimaries>(Each[4]);
            Format.videoInfo.TransferFunction = static_cast<MFVideoTransferFunction>(Each[5]);
            Dxva = 0xDEAD;
            hr = MFConvertColorInfoToDXVA(&Dxva, &Format);
            sprintf_s(Name, "to_dxva_%u_%u_%u_%u_%u_%u", Each[0], Each[1], Each[2], Each[3], Each[4], Each[5]);
            PcReport(Name, "0x%08lX 0x%08lX", hr, Dxva);
        }
        for (DWORD Value : { 0x00000700UL, 0x00004000UL, 0x00050000UL, 0x00140000UL, 0x03000000UL, 0x02C00000UL,
                             0x88000000UL, 0x90000000UL, 0x00038000UL, 0x0000007FUL })
        {
            memset(&Format, 0xAB, sizeof(Format));
            hr = MFConvertColorInfoFromDXVA(&Format, Value);
            sprintf_s(Name, "from_dxva_%08lX", Value);
            PcReport(Name, "0x%08lX %s", hr, PcHex(&Format.videoInfo, sizeof(Format.videoInfo)).c_str());
        }
    }

    /* Half floats at the edges */
    {
        static const float Edges[] = { 1e-30f, -1e-30f, 5.96e-8f, 2.98e-8f, 3e-8f, 65504.0f, 65519.0f, 1e38f,
                                       -65520.0f, 6.1e-5f, 6.103e-5f };
        WORD Halves[_countof(Edges)];
        UINT32 SpecialBits[2] = { 0x7F800000, 0x7FC00000 };
        float Specials[2];
        WORD SpecialHalves[2];

        hr = MFConvertToFP16Array(Halves, Edges, _countof(Edges));
        PcReport("to_fp16_edges", "0x%08lX %s", hr, PcHex(Halves, sizeof(Halves)).c_str());
        memcpy(Specials, SpecialBits, sizeof(Specials));
        hr = MFConvertToFP16Array(SpecialHalves, Specials, 2);
        PcReport("to_fp16_inf_nan", "0x%08lX %s", hr, PcHex(SpecialHalves, sizeof(SpecialHalves)).c_str());
    }

    /* IsEqual when neither side has a subtype */
    MFCreateMediaType(&Type);
    MFCreateMediaType(&Other);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Other->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Flags = 0xFFFF;
    hr = Type->IsEqual(Other.Get(), &Flags);
    PcReport("equal_no_subtypes", "0x%08lX 0x%lX", hr, Flags);
    Other->SetUINT32(MF_MT_USER_DATA, 1);
    Type->SetUINT32(MF_MT_USER_DATA, 2);
    Flags = 0xFFFF;
    hr = Type->IsEqual(Other.Get(), &Flags);
    PcReport("equal_user_data_u32", "0x%08lX 0x%lX", hr, Flags);

    /* Properties of other kinds */
    {
        ComPtr<IUnknown> Unknown;

        Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
        hr = MFCreatePropertiesFromMediaType(Type.Get(), IID_IUnknown, &Unknown);
        PcReport("properties_unknown", "0x%08lX", hr);
        hr = MFCreatePropertiesFromMediaType(Type.Get(), IID_IInspectable, &Unknown);
        PcReport("properties_inspectable", "0x%08lX", hr);
        hr = MFCreateMediaTypeFromProperties(Type.Get(), &Other);
        PcReport("from_properties_type", "0x%08lX", hr);
    }

    /* The video type's own representation with a stride */
    {
        ComPtr<IMFVideoMediaType> Video;
        AM_MEDIA_TYPE* Rep = nullptr;

        if (SUCCEEDED(MFCreateVideoMediaTypeFromSubtype(&MFVideoFormat_RGB32, &Video)))
        {
            MFSetAttributeSize(Video.Get(), MF_MT_FRAME_SIZE, 64, 32);
            for (LONG Stride : { 0L, 256L, -256L, 512L, -512L, 100L })
            {
                Rep = nullptr;
                hr = Video->GetVideoRepresentation(FORMAT_VideoInfo, reinterpret_cast<void**>(&Rep), Stride);
                sprintf_s(Name, "video_rep_%ld", Stride);
                PcReport(Name, "0x%08lX", hr);
                if (SUCCEEDED(hr))
                {
                    PcReportAmType(Name, Rep);
                    Video->FreeRepresentation(FORMAT_VideoInfo, Rep);
                }
            }
            Rep = nullptr;
            hr = Video->GetVideoRepresentation(FORMAT_MFVideoFormat, reinterpret_cast<void**>(&Rep), -256);
            PcReport("video_rep_mfvf", "0x%08lX", hr);
            if (SUCCEEDED(hr))
            {
                PcReportAmType("video_rep_mfvf", Rep);
                Video->FreeRepresentation(FORMAT_MFVideoFormat, Rep);
            }
        }
    }
}

/* Which AM fields make MFInitMediaTypeFromAMMediaType keep the format type, and what init clears */
static
VOID
PcCheckAmFlags(VOID)
{
    static const LONG Flags[][3] =
    {
        { 1, 0, 6144 },
        { 0, 0, 6144 },
        { 1, 1, 6144 },
        { 1, 0, 0 },
        { 1, 0, 5 },
        { 0, 1, 0 },
    };
    VIDEOINFOHEADER Vih = {};
    VIDEOINFOHEADER2 Vih2 = {};
    AM_MEDIA_TYPE AmType;
    ComPtr<IMFMediaType> Type;
    MFVIDEOFORMAT* Format = nullptr;
    UINT32 Size = 0;
    char Name[64];
    HRESULT hr;

    Vih.bmiHeader.biSize = sizeof(Vih.bmiHeader);
    Vih.bmiHeader.biWidth = 64;
    Vih.bmiHeader.biHeight = 64;
    Vih.bmiHeader.biPlanes = 1;
    Vih.bmiHeader.biBitCount = 12;
    Vih.bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
    for (const auto& Each : Flags)
    {
        ZeroMemory(&AmType, sizeof(AmType));
        AmType.majortype = MEDIATYPE_Video;
        AmType.subtype = MEDIASUBTYPE_NV12;
        AmType.bFixedSizeSamples = Each[0];
        AmType.bTemporalCompression = Each[1];
        AmType.lSampleSize = static_cast<ULONG>(Each[2]);
        AmType.formattype = FORMAT_VideoInfo;
        AmType.cbFormat = sizeof(Vih);
        AmType.pbFormat = reinterpret_cast<BYTE*>(&Vih);
        MFCreateMediaType(&Type);
        hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
        sprintf_s(Name, "amflags_%ld_%ld_%ld", Each[0], Each[1], Each[2]);
        PcReport(Name, "0x%08lX", hr);
        PcReportAttributes(Name, Type.Get());
    }

    ZeroMemory(&AmType, sizeof(AmType));
    AmType.majortype = MEDIATYPE_Video;
    AmType.subtype = MEDIASUBTYPE_H264;
    AmType.bTemporalCompression = TRUE;
    AmType.lSampleSize = 77;
    AmType.formattype = FORMAT_VideoInfo;
    AmType.cbFormat = sizeof(Vih);
    AmType.pbFormat = reinterpret_cast<BYTE*>(&Vih);
    Vih.bmiHeader.biCompression = MAKEFOURCC('H', '2', '6', '4');
    Vih.bmiHeader.biSizeImage = 99;
    MFCreateMediaType(&Type);
    hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
    PcReport("amflags_h264_sample", "0x%08lX", hr);
    PcReportAttributes("amflags_h264_sample", Type.Get());
    Vih.bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
    Vih.bmiHeader.biSizeImage = 0;

    /* Init over a type that already has items */
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    hr = MFInitMediaTypeFromVideoInfoHeader(Type.Get(), &Vih, sizeof(Vih), nullptr);
    PcReport("over_vih", "0x%08lX", hr);
    PcReportAttributes("over_vih", Type.Get());
    Vih2.bmiHeader = Vih.bmiHeader;
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    hr = MFInitMediaTypeFromVideoInfoHeader2(Type.Get(), &Vih2, sizeof(Vih2), nullptr);
    PcReport("over_vih2", "0x%08lX", hr);
    PcReportAttributes("over_vih2", Type.Get());
    Type = PcVideoType(MFVideoFormat_NV12, 64, 64);
    MFCreateMFVideoFormatFromMFMediaType(Type.Get(), &Format, &Size);
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    if (Format != nullptr)
    {
        hr = MFInitMediaTypeFromMFVideoFormat(Type.Get(), Format, Size);
        PcReport("over_mfvf", "0x%08lX", hr);
        PcReportAttributes("over_mfvf", Type.Get());
        CoTaskMemFree(Format);
    }
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    ZeroMemory(&AmType, sizeof(AmType));
    AmType.majortype = MEDIATYPE_Video;
    AmType.subtype = MEDIASUBTYPE_NV12;
    AmType.formattype = FORMAT_VideoInfo;
    AmType.cbFormat = sizeof(Vih);
    AmType.pbFormat = reinterpret_cast<BYTE*>(&Vih);
    hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
    PcReport("over_am_vih", "0x%08lX", hr);
    PcReportAttributes("over_am_vih", Type.Get());
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    AmType.cbFormat = sizeof(Vih) - 1;
    hr = MFInitMediaTypeFromAMMediaType(Type.Get(), &AmType);
    PcReport("over_am_short", "0x%08lX", hr);
    PcReportAttributes("over_am_short", Type.Get());
    Type = PcAudioType(MFAudioFormat_PCM, 44100, 2, 16);
    {
        WAVEFORMATEX Short = { WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0 };

        hr = MFInitMediaTypeFromWaveFormatEx(Type.Get(), &Short, 16);
        PcReport("over_wave_short", "0x%08lX", hr);
        PcReportAttributes("over_wave_short", Type.Get());
    }

    /* The wave format choice for other subtypes and channel masks */
    {
        static const struct
        {
            PCSTR Name;
            const GUID* Subtype;
            UINT32 Channels;
            UINT32 Bits;
            UINT32 Mask;
        } Waves[] =
        {
            { "wave_mp3_6ch", &MFAudioFormat_MP3, 6, 0, 0 },
            { "wave_aac_6ch_24", &MFAudioFormat_AAC, 6, 24, 0 },
            { "wave_float_2ch_32", &MFAudioFormat_Float, 2, 32, 0 },
            { "wave_float_1ch_64", &MFAudioFormat_Float, 1, 64, 0 },
            { "wave_wma_2ch_mask", &MFAudioFormat_WMAudioV8, 2, 16, 0x30 },
            { "wave_1ch_mask", &MFAudioFormat_PCM, 1, 16, 4 },
            { "wave_1ch_mask_odd", &MFAudioFormat_PCM, 1, 16, 1 },
            { "wave_0ch", &MFAudioFormat_PCM, 0, 16, 0 },
        };
        WAVEFORMATEX* Converted;

        for (const auto& Each : Waves)
        {
            Type = PcAudioType(*Each.Subtype, 48000, Each.Channels, Each.Bits);
            if (Each.Mask != 0)
                Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, Each.Mask);
            Converted = nullptr;
            Size = 0;
            hr = MFCreateWaveFormatExFromMFMediaType(Type.Get(), &Converted, &Size, 0);
            PcReport(Each.Name, "0x%08lX %u %s", hr, Size, Converted != nullptr ? PcHex(Converted, Size).c_str() : "");
            CoTaskMemFree(Converted);
        }
    }
}

VOID
PcRunMediaTypes(VOID)
{
    PcCheckObject();
    PcCheckIsEqual();
    PcCheckAllRepresentations();
    PcCheckWaveFormats();
    PcCheckVideoInfo();
    PcCheckVideoFormats();
    PcCheckImageSizes();
    PcCheckBitmapSizes();
    PcCheckBottomUp();
    PcCheckFormatMaps();
    PcCheckFrameRates();
    PcCheckHelpers();
    PcCheckWrapAndCompare();
    PcCheckProperties();
    PcCheckMux();
    PcCheckDetails();
    PcCheckAmFlags();
}
