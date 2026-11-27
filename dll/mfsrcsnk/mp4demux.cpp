/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-4 (MP4, MOV, 3GP and fragmented MP4) reader for the media source
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"
#include "isobmff.hpp"
#include "codecconfig.hpp"
#include "av1syntax.hpp"

#include <algorithm>

/* DirectShow format blocks the media types name in MF_MT_AM_FORMAT_TYPE */
static const GUID SsFormatMpeg2Video = { 0xe06d80e3, 0xdb46, 0x11cf, { 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea } };
static const GUID SsFormatWaveFormatEx = { 0x05589f81, 0xc356, 0x11ce, { 0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a } };

static const UINT8 SsStartCode[4] = { 0, 0, 0, 1 };

/* Presentation attribute the Windows source names the container type with */
static const GUID SsAttributeContainerType =
    { 0x8910e321, 0x4bbf, 0x4c25, { 0xa7, 0x60, 0x61, 0x91, 0xb6, 0xf0, 0x87, 0xc4 } };

enum class SsNalCodec
{
    None,
    Avc,
    Hevc,
};

struct SsMp4Stream
{
    const RxIsoTrack* Track;
    BOOLEAN IsVideo;
    SsNalCodec Nal;
    UINT32 LengthSize;

    /* Parameter sets as the sequence header carries them, and their split for the NALU lengths */
    std::vector<UINT8> SequenceHeader;
    std::vector<UINT32> SequenceLengths;
    RxHevcPps Pps;

    /* 100 ns presentation times and durations, in decode order */
    std::vector<LONGLONG> Times;
    std::vector<LONGLONG> Durations;
    SIZE_T Next;
    BOOLEAN Discontinuity;
};

class SsMp4Demuxer final : public SsDemuxer
{
public:
    explicit
    SsMp4Demuxer(
        _In_ IMFByteStream* Stream) : Input(Stream)
    {
    }

    HRESULT
    Open(VOID);

    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Descriptor) override;

    HRESULT
    Seek(
        _In_ LONGLONG Time) override;

    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Sample) override;

    SsRateTraits
    GetRateTraits(VOID) override
    {
        /* Fragmented files have no sync sample table to thin with */
        return { (BOOLEAN)!Movie.IsFragmented, TRUE };
    }

private:
    HRESULT
    CreateVideoType(
        _Inout_ SsMp4Stream& Stream,
        _COM_Outptr_ IMFMediaType** Type);

    HRESULT
    CreateAudioType(
        _In_ SsMp4Stream& Stream,
        _COM_Outptr_ IMFMediaType** Type);

    VOID
    BuildTimes(
        _Inout_ SsMp4Stream& Stream);

    HRESULT
    BuildNalSample(
        _In_ SsMp4Stream& Stream,
        _In_ IMFMediaBuffer* Payload,
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ DWORD Size,
        _In_ BOOLEAN IsSync,
        _In_ IMFSample* Sample);

    SsByteStreamInput Input;
    RxIsoMovie Movie;
    std::vector<SsMp4Stream> Streams;
    std::vector<RxComPtr<IMFMediaType>> Types;
};

/* Average bit rate over the track, from its sample sizes and the track header's duration */
static
UINT32
SsTrackBitrate(
    _In_ const RxIsoMovie& Movie,
    _In_ const RxIsoTrack& Track)
{
    UINT64 Bytes = 0;
    UINT64 Duration = Track.PresentationDuration;
    UINT32 Timescale = Movie.MovieTimescale;

    for (const RxIsoSample& Sample : Track.Samples)
        Bytes += Sample.Size;

    if (Duration == 0 || Timescale == 0)
    {
        Duration = Track.MediaDuration;
        Timescale = Track.Timescale;
    }
    if (Duration == 0)
    {
        for (const RxIsoSample& Sample : Track.Samples)
            Duration += Sample.Duration;
    }
    if (Duration == 0 || Timescale == 0)
        return 0;
    return (UINT32)(Bytes * 8 * Timescale / Duration);
}

static
UINT32
SsGcd(
    _In_ UINT32 A,
    _In_ UINT32 B)
{
    UINT32 Rest;

    while (B != 0)
    {
        Rest = A % B;
        A = B;
        B = Rest;
    }

    return A;
}

static
UINT32
SsVideoPrimaries(
    _In_ UINT8 Code)
{
    switch (Code)
    {
        case 1: return MFVideoPrimaries_BT709;
        case 4: return MFVideoPrimaries_BT470_2_SysM;
        case 5: return MFVideoPrimaries_BT470_2_SysBG;
        case 6: return MFVideoPrimaries_SMPTE170M;
        case 7: return MFVideoPrimaries_SMPTE240M;
        case 9: return MFVideoPrimaries_BT2020;
        case 10: return MFVideoPrimaries_XYZ;
        case 11: return MFVideoPrimaries_DCI_P3;
        case 22: return MFVideoPrimaries_EBU3213;
    }

    return MFVideoPrimaries_Unknown;
}

static
UINT32
SsTransferFunction(
    _In_ UINT8 Code)
{
    switch (Code)
    {
        case 1:
        case 6:
        case 14:
        case 15: return MFVideoTransFunc_709;
        case 4: return MFVideoTransFunc_22;
        case 5: return MFVideoTransFunc_28;
        case 7: return MFVideoTransFunc_240M;
        case 8: return MFVideoTransFunc_10;
        case 9: return MFVideoTransFunc_Log_100;
        case 10: return MFVideoTransFunc_Log_316;
        case 13: return MFVideoTransFunc_sRGB;
        case 16: return MFVideoTransFunc_2084;
        case 18: return MFVideoTransFunc_HLG;
    }

    return MFVideoTransFunc_Unknown;
}

static
UINT32
SsTransferMatrix(
    _In_ UINT8 Code)
{
    switch (Code)
    {
        case 1: return MFVideoTransferMatrix_BT709;
        case 5:
        case 6: return MFVideoTransferMatrix_BT601;
        case 7: return MFVideoTransferMatrix_SMPTE240M;
        case 9:
        case 10: return MFVideoTransferMatrix_BT2020_10;
    }

    return MFVideoTransferMatrix_Unknown;
}

HRESULT
SsMp4Demuxer::CreateVideoType(
    _Inout_ SsMp4Stream& Stream,
    _COM_Outptr_ IMFMediaType** Result)
{
    const RxIsoTrack& Track = *Stream.Track;
    const std::vector<UINT8>* Config = nullptr;
    const std::vector<UINT8>* Aspect;
    RxComPtr<IMFMediaType> Type;
    RxNalConfig Record;
    GUID Subtype;
    UINT32 Width = Track.Width;
    UINT32 Height = Track.Height;
    UINT32 RateNumerator = 0;
    UINT32 RateDenominator = 0;
    UINT32 Divisor;
    UINT32 Interlace = MFVideoInterlace_Progressive;
    BOOLEAN FullDescription = TRUE;
    HRESULT hr;

    *Result = nullptr;
    switch (Track.EntryType)
    {
        case RxFourCc('a', 'v', 'c', '1'):
        case RxFourCc('a', 'v', 'c', '3'):
            Subtype = MFVideoFormat_H264;
            Stream.Nal = SsNalCodec::Avc;
            Config = Track.FindEntryBox(RxFourCc('a', 'v', 'c', 'C'));
            if (Config == nullptr || !RxReadAvcRecord(Config->data(), Config->size(), &Record))
                return MF_E_INVALID_FILE_FORMAT;
            Interlace = MFVideoInterlace_MixedInterlaceOrProgressive;
            break;

        case RxFourCc('h', 'v', 'c', '1'):
        case RxFourCc('h', 'e', 'v', '1'):
            Subtype = MFVideoFormat_HEVC;
            Stream.Nal = SsNalCodec::Hevc;
            Config = Track.FindEntryBox(RxFourCc('h', 'v', 'c', 'C'));
            if (Config == nullptr || !RxReadHevcRecord(Config->data(), Config->size(), &Record))
                return MF_E_INVALID_FILE_FORMAT;
            FullDescription = FALSE;
            break;

        case RxFourCc('a', 'v', '0', '1'):
            Subtype = MFVideoFormat_AV1;
            Config = Track.FindEntryBox(RxFourCc('a', 'v', '1', 'C'));
            break;

        case RxFourCc('v', 'p', '0', '9'):
            Subtype = MFVideoFormat_VP90;
            break;

        case RxFourCc('m', 'p', '4', 'v'):
            Subtype = MFVideoFormat_MP4V;
            break;

        case RxFourCc('m', 'j', 'p', 'a'):
        case RxFourCc('j', 'p', 'e', 'g'):
            Subtype = MFVideoFormat_MJPG;
            break;

        default:
            return MF_E_INVALIDMEDIATYPE;
    }

    hr = MFCreateMediaType(Type.Put());
    if (FAILED(hr))
        return hr;

    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    Type->SetGUID(MF_MT_AM_FORMAT_TYPE, SsFormatMpeg2Video);
    Type->SetUINT32(MF_MT_AVG_BITRATE, SsTrackBitrate(Movie, Track));
    Type->SetUINT32(MF_MT_MPEG4_CURRENT_SAMPLE_ENTRY, 0);
    if (FullDescription)
        Type->SetBlob(MF_MT_MPEG4_SAMPLE_DESCRIPTION, Track.SampleDescription.data(),
                      (UINT32)Track.SampleDescription.size());
    else
        Type->SetBlob(MF_MT_MPEG4_SAMPLE_DESCRIPTION, Track.SampleEntry.data(), (UINT32)Track.SampleEntry.size());
    Type->SetUINT32(MF_MT_SAMPLE_SIZE, 1);
    Type->SetUINT32(MF_MT_VIDEO_ROTATION, 0);

    if (Stream.Nal == SsNalCodec::Avc)
    {
        /* H.264 parameter sets take three byte start codes */
        Stream.LengthSize = Record.LengthSize;
        for (const std::vector<UINT8>& Unit : Record.Units)
        {
            Stream.SequenceHeader.insert(Stream.SequenceHeader.end(), SsStartCode + 1, SsStartCode + 4);
            Stream.SequenceHeader.insert(Stream.SequenceHeader.end(), Unit.begin(), Unit.end());
            Stream.SequenceLengths.push_back(3 + (UINT32)Unit.size());
        }
        Type->SetUINT32(MF_MT_MPEG2_PROFILE, Record.ProfileIdc);
        Type->SetUINT32(MF_MT_MPEG2_LEVEL, Record.LevelIdc);
        Type->SetUINT32(MF_NALU_LENGTH_SET, 1);
        Type->SetUINT32(MF_PROGRESSIVE_CODING_CONTENT, 1);
    }
    else if (Stream.Nal == SsNalCodec::Hevc)
    {
        Stream.LengthSize = Record.LengthSize;
        for (const std::vector<UINT8>& Unit : Record.Units)
        {
            UINT32 NalType = Unit.empty() ? 0 : (Unit[0] >> 1) & 0x3F;
            RxHevcSps Sps;

            Stream.SequenceHeader.insert(Stream.SequenceHeader.end(), SsStartCode, SsStartCode + 4);
            Stream.SequenceHeader.insert(Stream.SequenceHeader.end(), Unit.begin(), Unit.end());
            Stream.SequenceLengths.push_back(4 + (UINT32)Unit.size());

            if (NalType == 33 && RxReadHevcSps(Unit.data(), Unit.size(), &Sps))
            {
                MFVideoArea Aperture = {};

                Width = Sps.Width;
                Height = Sps.Height;
                if (Sps.CropLeft + Sps.CropRight + Sps.CropTop + Sps.CropBottom != 0)
                {
                    Aperture.OffsetX.value = (SHORT)Sps.CropLeft;
                    Aperture.OffsetY.value = (SHORT)Sps.CropTop;
                    Aperture.Area.cx = (LONG)(Sps.Width - Sps.CropLeft - Sps.CropRight);
                    Aperture.Area.cy = (LONG)(Sps.Height - Sps.CropTop - Sps.CropBottom);
                    Type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&Aperture),
                                  sizeof(Aperture));
                }
                if (Sps.HasSignalType)
                    Type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,
                                    Sps.FullRange ? MFNominalRange_0_255 : MFNominalRange_16_235);
                if (Sps.HasColour)
                {
                    Type->SetUINT32(MF_MT_VIDEO_PRIMARIES, SsVideoPrimaries(Sps.ColourPrimaries));
                    Type->SetUINT32(MF_MT_TRANSFER_FUNCTION, SsTransferFunction(Sps.TransferCharacteristics));
                    Type->SetUINT32(MF_MT_YUV_MATRIX, SsTransferMatrix(Sps.MatrixCoefficients));
                }
            }
            else if (NalType == 34)
            {
                RxReadHevcPps(Unit.data(), Unit.size(), &Stream.Pps);
            }
        }
        Type->SetUINT32(MF_MT_MPEG2_PROFILE, Record.ProfileIdc);
        Type->SetUINT32(MF_MT_MPEG2_LEVEL, Record.LevelIdc);
        Type->SetUINT32(MF_NALU_LENGTH_SET, 1);
        if (Record.AverageFrameRate != 0)
        {
            RateNumerator = Record.AverageFrameRate;
            RateDenominator = 256;
        }
    }
    else if (Config != nullptr && Config->size() > 4)
    {
        /* av1C: level in the second byte, then the config OBUs with the sequence header */
        Stream.SequenceHeader.assign(Config->begin() + 4, Config->end());
        if (IsEqualGUID(Subtype, MFVideoFormat_AV1))
        {
            Av1SequenceHeader Sequence;
            SIZE_T Offset = 0;
            Av1Obu Obu;

            Type->SetUINT32(MF_MT_MPEG2_LEVEL, (*Config)[1] & 0x1F);
            while (Av1ReadObu(Stream.SequenceHeader.data(), Stream.SequenceHeader.size(), &Offset, &Obu))
            {
                if (Obu.Type != Av1ObuSequenceHeader || !Av1ParseSequenceHeader(Obu.Payload, Obu.Size, &Sequence))
                    continue;
                Type->SetUINT32(MF_MT_VIDEO_PRIMARIES, SsVideoPrimaries(Sequence.ColorPrimaries));
                Type->SetUINT32(MF_MT_TRANSFER_FUNCTION, SsTransferFunction(Sequence.TransferCharacteristics));
                Type->SetUINT32(MF_MT_YUV_MATRIX, SsTransferMatrix(Sequence.MatrixCoefficients));
                Type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,
                                Sequence.ColorRange ? MFNominalRange_0_255 : MFNominalRange_16_235);
                break;
            }
        }
    }

    if (!Stream.SequenceHeader.empty())
        Type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Stream.SequenceHeader.data(), (UINT32)Stream.SequenceHeader.size());

    /* Frame rate from the first sample duration unless the codec record names one */
    if (RateNumerator == 0 && !Track.Samples.empty() && Track.Samples[0].Duration != 0)
    {
        Divisor = SsGcd(Track.Timescale, Track.Samples[0].Duration);
        RateNumerator = Track.Timescale / Divisor;
        RateDenominator = Track.Samples[0].Duration / Divisor;
    }
    if (RateNumerator != 0)
        MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, RateNumerator, RateDenominator);

    MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Width, Height);
    Type->SetUINT32(MF_MT_INTERLACE_MODE, Interlace);

    /* Only the NAL codecs report square pixels without a pasp box */
    Aspect = Track.FindEntryBox(RxFourCc('p', 'a', 's', 'p'));
    if (Aspect != nullptr && Aspect->size() >= 8 && RxBe32(Aspect->data()) != 0 && RxBe32(Aspect->data() + 4) != 0)
        MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, RxBe32(Aspect->data()), RxBe32(Aspect->data() + 4));
    else if (Stream.Nal != SsNalCodec::None)
        MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    *Result = Type.Copy();
    return S_OK;
}

HRESULT
SsMp4Demuxer::CreateAudioType(
    _In_ SsMp4Stream& Stream,
    _COM_Outptr_ IMFMediaType** Result)
{
    const RxIsoTrack& Track = *Stream.Track;
    const std::vector<UINT8>* Esds;
    const std::vector<UINT8>* Config = nullptr;
    RxComPtr<IMFMediaType> Type;
    RxEsDescriptor Descriptor;
    RxAacConfig Aac;
    std::vector<UINT8> UserData;
    UINT32 Channels = Track.Channels;
    UINT32 Rate = Track.SampleRate;
    UINT32 Bitrate = 0;
    BOOLEAN IsAac = FALSE;
    GUID Subtype;
    HRESULT hr;

    *Result = nullptr;
    switch (Track.EntryType)
    {
        case RxFourCc('m', 'p', '4', 'a'):
            Esds = Track.FindEntryBox(RxFourCc('e', 's', 'd', 's'));
            if (Esds == nullptr || !RxReadEsDescriptor(Esds->data(), Esds->size(), &Descriptor))
                return MF_E_INVALIDMEDIATYPE;
            Bitrate = Descriptor.AverageBitrate;
            if (Descriptor.ObjectType == 0x40 || (Descriptor.ObjectType >= 0x66 && Descriptor.ObjectType <= 0x68))
            {
                Subtype = MFAudioFormat_AAC;
                IsAac = TRUE;
                if (RxReadAacConfig(Descriptor.DecoderSpecific.data(), Descriptor.DecoderSpecific.size(), &Aac))
                {
                    if (Channels == 0)
                        Channels = Aac.Channels;
                    if (Rate == 0)
                        Rate = Aac.SampleRate;
                }
            }
            else if (Descriptor.ObjectType == 0x69 || Descriptor.ObjectType == 0x6B)
            {
                Subtype = MFAudioFormat_MP3;
            }
            else
            {
                return MF_E_INVALIDMEDIATYPE;
            }
            break;

        case RxFourCc('.', 'm', 'p', '3'):
            Subtype = MFAudioFormat_MP3;
            break;

        case RxFourCc('a', 'c', '-', '3'):
            Subtype = MFAudioFormat_Dolby_AC3;
            break;

        case RxFourCc('e', 'c', '-', '3'):
            Subtype = MFAudioFormat_Dolby_DDPlus;
            break;

        case RxFourCc('O', 'p', 'u', 's'):
            Subtype = MFAudioFormat_Opus;
            Config = Track.FindEntryBox(RxFourCc('d', 'O', 'p', 's'));
            break;

        case RxFourCc('f', 'L', 'a', 'C'):
            Subtype = MFAudioFormat_FLAC;
            Config = Track.FindEntryBox(RxFourCc('d', 'f', 'L', 'a'));
            break;

        case RxFourCc('a', 'l', 'a', 'c'):
            Subtype = MFAudioFormat_ALAC;
            Config = Track.FindEntryBox(RxFourCc('a', 'l', 'a', 'c'));
            break;

        default:
            return MF_E_INVALIDMEDIATYPE;
    }

    if (Bitrate == 0)
        Bitrate = SsTrackBitrate(Movie, Track);

    hr = MFCreateMediaType(Type.Put());
    if (FAILED(hr))
        return hr;

    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    Type->SetGUID(MF_MT_AM_FORMAT_TYPE, SsFormatWaveFormatEx);
    Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
    Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 1);
    Type->SetUINT32(MF_MT_SAMPLE_SIZE, 1);
    Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
    Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Bitrate / 8);
    Type->SetUINT32(MF_MT_AVG_BITRATE, Bitrate);
    Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, 1);
    if (Track.SampleSize != 0)
        Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Track.SampleSize);
    Type->SetUINT32(MF_MT_MPEG4_CURRENT_SAMPLE_ENTRY, 0);
    Type->SetBlob(MF_MT_MPEG4_SAMPLE_DESCRIPTION, Track.SampleDescription.data(),
                  (UINT32)Track.SampleDescription.size());

    if (IsAac)
    {
        /* HEAACWAVEINFO past its WAVEFORMATEX, then the AudioSpecificConfig */
        Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0);
        UserData.assign(12, 0);
        UserData.insert(UserData.end(), Descriptor.DecoderSpecific.begin(), Descriptor.DecoderSpecific.end());
        Type->SetBlob(MF_MT_USER_DATA, UserData.data(), (UINT32)UserData.size());
    }
    else if (Config != nullptr && !Config->empty())
    {
        Type->SetBlob(MF_MT_USER_DATA, Config->data(), (UINT32)Config->size());
    }

    *Result = Type.Copy();
    return S_OK;
}

VOID
SsMp4Demuxer::BuildTimes(
    _Inout_ SsMp4Stream& Stream)
{
    const RxIsoTrack& Track = *Stream.Track;
    INT64 Shift = (Track.EditMediaTime > 0) ? Track.EditMediaTime : 0;
    SIZE_T Count = Track.Samples.size();
    SIZE_T Index;

    Stream.Times.resize(Count);
    Stream.Durations.resize(Count);
    for (Index = 0; Index < Count; Index++)
    {
        const RxIsoSample& Sample = Track.Samples[Index];
        INT64 Presentation = (INT64)Sample.DecodeTime + Sample.CompositionOffset - Shift;

        Stream.Times[Index] = (Presentation < 0) ? -SsScaleTime((UINT64)-Presentation, Track.Timescale)
                                                 : SsScaleTime((UINT64)Presentation, Track.Timescale);

        /* With a composition table durations are the gaps between decode times; the last stands alone */
        if (Index + 1 < Count && Track.HasCompositionTable)
        {
            Stream.Durations[Index] = SsScaleTime(Track.Samples[Index + 1].DecodeTime, Track.Timescale) -
                                      SsScaleTime(Sample.DecodeTime, Track.Timescale);
        }
        else
        {
            Stream.Durations[Index] = SsScaleTime(Sample.Duration, Track.Timescale);
        }
    }
}

HRESULT
SsMp4Demuxer::Open(VOID)
{
    std::string Error;
    HRESULT hr;
    int Pass;

    if (!Movie.Open(&Input, Error))
        return MF_E_INVALID_FILE_FORMAT;

    /* Audio streams come first, then video, as the Windows source lists them */
    for (Pass = 0; Pass < 2; Pass++)
    {
        UINT32 Wanted = (Pass == 0) ? RxFourCc('s', 'o', 'u', 'n') : RxFourCc('v', 'i', 'd', 'e');

        for (const RxIsoTrack& Track : Movie.Tracks)
        {
            RxComPtr<IMFMediaType> Type;
            SsMp4Stream Stream = {};

            if (Track.Handler != Wanted || Track.Samples.empty() || Track.Timescale == 0)
                continue;

            Stream.Track = &Track;
            Stream.IsVideo = (Pass == 1);
            Stream.LengthSize = 4;
            hr = Stream.IsVideo ? CreateVideoType(Stream, Type.Put()) : CreateAudioType(Stream, Type.Put());
            if (FAILED(hr))
            {
                RX_TRACE(L"MP4 track %u skipped (0x%08lX)", Track.Id, hr);
                continue;
            }

            BuildTimes(Stream);
            Streams.push_back(std::move(Stream));
            Types.push_back(Type);
        }
    }

    if (Streams.empty())
        return MF_E_INVALID_FILE_FORMAT;
    return S_OK;
}

HRESULT
SsMp4Demuxer::CreatePresentationDescriptor(
    _COM_Outptr_ IMFPresentationDescriptor** Result)
{
    std::vector<RxComPtr<IMFStreamDescriptor>> Descriptors;
    std::vector<IMFStreamDescriptor*> Pointers;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    BOOLEAN HasAudio = FALSE;
    BOOLEAN HasVideo = FALSE;
    LONGLONG Duration;
    PCWSTR Mime;
    SIZE_T Index;
    HRESULT hr;

    *Result = nullptr;
    for (Index = 0; Index < Streams.size(); Index++)
    {
        RxComPtr<IMFStreamDescriptor> Descriptor;
        UINT16 Language = Streams[Index].Track->Language;

        hr = SsCreateStreamDescriptor((DWORD)Index + 1, Types[Index].Get(), TRUE, Descriptor.Put());
        if (FAILED(hr))
            return hr;

        /* ISO 639-2 packed as three five bit letters; "und" is left out */
        if (Language != 0 && Language != 0x55C4)
        {
            WCHAR Code[4];

            Code[0] = (WCHAR)(((Language >> 10) & 0x1F) + 0x60);
            Code[1] = (WCHAR)(((Language >> 5) & 0x1F) + 0x60);
            Code[2] = (WCHAR)((Language & 0x1F) + 0x60);
            Code[3] = UNICODE_NULL;
            Descriptor->SetString(MF_SD_LANGUAGE, Code);
        }

        Descriptors.push_back(Descriptor);
        Pointers.push_back(Descriptor.Get());
    }

    hr = MFCreatePresentationDescriptor((DWORD)Pointers.size(), Pointers.data(), Presentation.Put());
    if (FAILED(hr))
        return hr;

    /* The first audio and the first video stream play by default */
    for (Index = 0; Index < Streams.size(); Index++)
    {
        BOOLEAN* Seen = Streams[Index].IsVideo ? &HasVideo : &HasAudio;

        if (*Seen)
            Presentation->DeselectStream((DWORD)Index);
        else
            Presentation->SelectStream((DWORD)Index);
        *Seen = TRUE;
    }

    if (Movie.IsFragmented)
    {
        const RxIsoTrack* Last = nullptr;

        for (const RxIsoTrack& Track : Movie.Tracks)
        {
            if (Track.Id == Movie.LastFragmentTrack)
                Last = &Track;
        }
        Duration = (Last != nullptr) ? SsScaleTime(Movie.LastFragmentTime, Last->Timescale) : 0;
        Presentation->SetGUID(SsAttributeContainerType, MFTranscodeContainerType_FMPEG4);
    }
    else
    {
        Duration = SsScaleTime(Movie.MovieDuration, Movie.MovieTimescale);
    }

    if (Movie.MajorBrand == RxFourCc('q', 't', ' ', ' '))
        Mime = HasVideo ? L"video/quicktime" : L"audio/quicktime";
    else if (Movie.MajorBrand == RxFourCc('3', 'g', 'p', '4') || Movie.MajorBrand == RxFourCc('3', 'g', 'p', '5') ||
             Movie.MajorBrand == RxFourCc('3', 'g', 'p', '6'))
        Mime = HasVideo ? L"video/3gpp" : L"audio/3gpp";
    else
        Mime = HasVideo ? L"video/mp4" : L"audio/mp4";

    Presentation->SetUINT64(MF_PD_DURATION, (UINT64)Duration);
    Presentation->SetString(MF_PD_MIME_TYPE, Mime);
    Presentation->SetUINT64(MF_PD_TOTAL_FILE_SIZE, Input.GetSize());

    *Result = Presentation.Copy();
    return S_OK;
}

HRESULT
SsMp4Demuxer::Seek(
    _In_ LONGLONG Time)
{
    LONGLONG Target = Time;
    SIZE_T Index;

    /* Every stream starts from the video key frame at or before the time */
    for (const SsMp4Stream& Stream : Streams)
    {
        LONGLONG Best = LLONG_MIN;

        if (!Stream.IsVideo)
            continue;
        for (Index = 0; Index < Stream.Times.size(); Index++)
        {
            if (Stream.Track->Samples[Index].IsSync && Stream.Times[Index] <= Time && Stream.Times[Index] > Best)
                Best = Stream.Times[Index];
        }
        Target = (Best == LLONG_MIN) ? 0 : Best;
        break;
    }

    for (SsMp4Stream& Stream : Streams)
    {
        SIZE_T Found = 0;

        if (Stream.IsVideo)
        {
            for (Index = 0; Index < Stream.Times.size(); Index++)
            {
                if (Stream.Track->Samples[Index].IsSync && Stream.Times[Index] <= Target)
                    Found = Index;
            }
        }
        else
        {
            for (Index = 0; Index < Stream.Times.size(); Index++)
            {
                if (Stream.Times[Index] <= Target)
                    Found = Index;
                else
                    break;
            }
        }

        Stream.Next = Found;
        Stream.Discontinuity = TRUE;
    }

    return S_OK;
}

HRESULT
SsMp4Demuxer::BuildNalSample(
    _In_ SsMp4Stream& Stream,
    _In_ IMFMediaBuffer* Payload,
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ DWORD Size,
    _In_ BOOLEAN IsSync,
    _In_ IMFSample* Sample)
{
    std::vector<std::pair<DWORD, DWORD>> Units;
    std::vector<UINT32> Lengths;
    const UINT8* FirstSlice = nullptr;
    DWORD FirstSliceSize = 0;
    BOOLEAN HasDelimiter = FALSE;
    UINT8 Delimiter[3];
    DWORD DelimiterSize;
    INT32 SliceType;
    UINT32 PictureType;
    DWORD Offset = 0;
    DWORD Length;
    DWORD Byte;
    HRESULT hr;

    /* Locate each unit behind its length field */
    while (Offset + Stream.LengthSize <= Size)
    {
        Length = 0;
        for (Byte = 0; Byte < Stream.LengthSize; Byte++)
            Length = (Length << 8) | Data[Offset + Byte];
        Offset += Stream.LengthSize;
        if (Length == 0 || Length > Size - Offset)
            break;
        Units.emplace_back(Offset, Length);

        if (Stream.Nal == SsNalCodec::Avc)
        {
            UINT8 Type = Data[Offset] & 0x1F;

            if (Units.size() == 1 && Type == 9)
                HasDelimiter = TRUE;
            if (FirstSlice == nullptr && (Type == 1 || Type == 5))
            {
                FirstSlice = Data + Offset;
                FirstSliceSize = Length;
            }
        }
        else
        {
            UINT8 Type = (Data[Offset] >> 1) & 0x3F;

            if (Units.size() == 1 && Type == 35)
                HasDelimiter = TRUE;
            if (FirstSlice == nullptr && Type < 32)
            {
                FirstSlice = Data + Offset;
                FirstSliceSize = Length;
            }
        }
        Offset += Length;
    }

    /* Access unit delimiter with the picture's coding type */
    if (Stream.Nal == SsNalCodec::Avc)
    {
        static const UINT32 AvcPictureTypes[5] = { 1, 2, 0, 4, 3 };

        SliceType = (FirstSlice != nullptr) ? RxReadAvcSliceType(FirstSlice, FirstSliceSize) : -1;
        PictureType = (SliceType < 0) ? (IsSync ? 0 : 1) : AvcPictureTypes[SliceType];
        Delimiter[0] = 0x09;
        Delimiter[1] = (UINT8)((PictureType << 5) | 0x10);
        DelimiterSize = 2;
    }
    else
    {
        SliceType = (FirstSlice != nullptr) ? RxReadHevcSliceType(FirstSlice, FirstSliceSize, &Stream.Pps) : -1;
        PictureType = (SliceType < 0 || SliceType > 2) ? (IsSync ? 0 : 1) : 2 - (UINT32)SliceType;
        Delimiter[0] = 0x46;
        Delimiter[1] = 0x01;
        Delimiter[2] = (UINT8)((PictureType << 5) | 0x10);
        DelimiterSize = 3;
    }

    auto AddBytes = [&](const UINT8* Bytes, DWORD Count) -> HRESULT
    {
        RxComPtr<IMFMediaBuffer> Buffer;
        BYTE* Target;
        HRESULT Status;

        Status = MFCreateMemoryBuffer(Count, Buffer.Put());
        if (FAILED(Status))
            return Status;
        Status = Buffer->Lock(&Target, nullptr, nullptr);
        if (FAILED(Status))
            return Status;
        memcpy(Target, Bytes, Count);
        Buffer->Unlock();
        Buffer->SetCurrentLength(Count);
        return Sample->AddBuffer(Buffer.Get());
    };

    auto AddDelimiter = [&]() -> HRESULT
    {
        HRESULT Status;

        if (HasDelimiter)
            return S_OK;
        Status = AddBytes(SsStartCode, 4);
        if (SUCCEEDED(Status))
            Status = AddBytes(Delimiter, DelimiterSize);
        Lengths.push_back(4 + DelimiterSize);
        return Status;
    };

    auto AddSequenceHeader = [&]() -> HRESULT
    {
        if (!IsSync || Stream.SequenceHeader.empty())
            return S_OK;
        Lengths.insert(Lengths.end(), Stream.SequenceLengths.begin(), Stream.SequenceLengths.end());
        return AddBytes(Stream.SequenceHeader.data(), (DWORD)Stream.SequenceHeader.size());
    };

    auto AddUnit = [&](const std::pair<DWORD, DWORD>& Unit) -> HRESULT
    {
        RxComPtr<IMFMediaBuffer> Wrapper;
        HRESULT Status;

        Status = AddBytes(SsStartCode, 4);
        if (SUCCEEDED(Status))
            Status = MFCreateMediaBufferWrapper(Payload, Unit.first, Unit.second, Wrapper.Put());
        if (SUCCEEDED(Status))
            Status = Sample->AddBuffer(Wrapper.Get());
        Lengths.push_back(4 + Unit.second);
        return Status;
    };

    /* H.264 leads with the delimiter, the sample's own if it has one; HEVC with its parameter sets */
    if (Stream.Nal == SsNalCodec::Avc)
    {
        hr = HasDelimiter ? AddUnit(Units.front()) : AddDelimiter();
        if (SUCCEEDED(hr))
            hr = AddSequenceHeader();
        if (SUCCEEDED(hr) && HasDelimiter)
            Units.erase(Units.begin());
    }
    else
    {
        hr = AddSequenceHeader();
        if (SUCCEEDED(hr))
            hr = AddDelimiter();
    }
    if (FAILED(hr))
        return hr;

    for (const auto& Unit : Units)
    {
        hr = AddUnit(Unit);
        if (FAILED(hr))
            return hr;
    }

    return Sample->SetBlob(MF_NALU_LENGTH_INFORMATION, reinterpret_cast<UINT8*>(Lengths.data()),
                           (UINT32)(Lengths.size() * sizeof(UINT32)));
}

HRESULT
SsMp4Demuxer::ReadSample(
    _In_ DWORD Index,
    _COM_Outptr_ IMFSample** Result)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFSample> Sample;
    SsMp4Stream* Stream;
    const RxIsoSample* Entry;
    BYTE* Data;
    HRESULT hr;

    *Result = nullptr;
    if (Index >= Streams.size())
        return E_INVALIDARG;
    Stream = &Streams[Index];
    if (Stream->Next >= Stream->Track->Samples.size())
        return MF_E_END_OF_STREAM;

    Entry = &Stream->Track->Samples[Stream->Next];
    hr = MFCreateMemoryBuffer(Entry->Size, Buffer.Put());
    if (FAILED(hr))
        return hr;
    hr = Buffer->Lock(&Data, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    if (!Input.ReadAt(Entry->Offset, Data, Entry->Size))
    {
        Buffer->Unlock();
        return MF_E_INVALID_FILE_FORMAT;
    }
    Buffer->SetCurrentLength(Entry->Size);

    hr = MFCreateSample(Sample.Put());
    if (SUCCEEDED(hr))
    {
        if (Stream->Nal != SsNalCodec::None)
            hr = BuildNalSample(*Stream, Buffer.Get(), Data, Entry->Size, Entry->IsSync, Sample.Get());
        else
            hr = Sample->AddBuffer(Buffer.Get());
    }
    Buffer->Unlock();
    if (FAILED(hr))
        return hr;

    Sample->SetSampleTime(Stream->Times[Stream->Next]);
    Sample->SetSampleDuration(Stream->Durations[Stream->Next]);
    if (Entry->IsSync)
        Sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
    if (Stream->Discontinuity)
        Sample->SetUINT32(MFSampleExtension_Discontinuity, 1);
    Stream->Discontinuity = FALSE;
    Stream->Next++;

    *Result = Sample.Copy();
    return S_OK;
}

HRESULT
SsOpenMpeg4Demuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    std::unique_ptr<SsMp4Demuxer> Reader(new (std::nothrow) SsMp4Demuxer(Stream));
    HRESULT hr;

    if (!Reader)
        return E_OUTOFMEMORY;
    hr = Reader->Open();
    if (FAILED(hr))
        return hr;

    Demuxer = std::move(Reader);
    return S_OK;
}
