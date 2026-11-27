/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Microsoft AAC Audio Decoder MFT and the ADTS to raw AAC remuxer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "transform.hpp"
#include "aacdecoder.hpp"

#include <deque>
#include <math.h>

/* Bytes of the HEAACWAVEINFO fields that precede the AudioSpecificConfig in MF_MT_USER_DATA */
constexpr UINT32 AacWaveInfoBytes = 12;

/* Output buffers are sized for 2048 samples of six float channels */
constexpr DWORD AacOutputBufferSize = 2048 * 6 * sizeof(float);

/* ADTS frames are decoded once this many frames follow them; the system waits one frame more after a flush */
constexpr SIZE_T AacAdtsLookahead = 3;
constexpr SIZE_T AacAdtsFlushedLookahead = 4;

enum AacPayload : UINT32
{
    AacPayloadRaw = 0,
    AacPayloadAdts = 1,
    AacPayloadAdif = 2,
    AacPayloadLoas = 3,
};

static
UINT32
AacMaskForChannels(
    _In_ UINT32 Channels)
{
    switch (Channels)
    {
        case 3:
            return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_BACK_CENTER;
        case 4:
            return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
        case 5:
            return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
        case 6:
            return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
                   SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
        default:
            return 0;
    }
}

static
UINT32
AacCountBits(
    _In_ UINT32 Value)
{
    UINT32 Count = 0;

    while (Value != 0)
    {
        Count += Value & 1;
        Value >>= 1;
    }

    return Count;
}

/* The audio fields every offered input type carries */
static
HRESULT
AacMakeInputType(
    _In_ REFGUID Subtype,
    _In_ INT32 Payload,
    _COM_Outptr_ IMFMediaType** Type)
{
    ComPtr<IMFMediaType> Created;
    UINT8 WaveInfo[AacWaveInfoBytes] = {};
    HRESULT hr;

    *Type = nullptr;
    hr = MFCreateMediaType(&Created);
    if (FAILED(hr))
        return hr;

    Created->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Created->SetGUID(MF_MT_SUBTYPE, Subtype);
    Created->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    Created->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 6);
    Created->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
    Created->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 24);
    Created->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 1152000);
    Created->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);

    if (Payload >= 0)
    {
        WaveInfo[0] = (UINT8)Payload;
        Created->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, (UINT32)Payload);
        Created->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0);
        Created->SetBlob(MF_MT_USER_DATA, WaveInfo, sizeof(WaveInfo));
    }

    *Type = Created.Detach();
    return S_OK;
}

/* What an accepted input type means for decoding */
struct AacInputFormat
{
    UINT32 Payload;
    BOOLEAN HasConfig;
    AacStreamConfig Config;
    UINT32 Rate;
    UINT32 Channels;
    UINT32 ConfigSize;
    UINT8 ConfigBytes[16];
};

static
HRESULT
AacReadInputType(
    _In_ IMFMediaType* Type,
    _Out_ AacInputFormat* Format)
{
    std::vector<UINT8> UserData;
    UINT32 UserDataSize = 0;
    UINT32 RateIndex;
    UINT32 Value;
    GUID Major = {};
    GUID Subtype = {};

    ZeroMemory(Format, sizeof(*Format));
    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
        return MF_E_INVALIDMEDIATYPE;
    if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        return MF_E_INVALIDMEDIATYPE;
    if (Subtype != MFAudioFormat_AAC && Subtype != AudFormatRawAac && Subtype != MFAudioFormat_ADTS)
        return MF_E_INVALIDMEDIATYPE;

    if (SUCCEEDED(Type->GetBlobSize(MF_MT_USER_DATA, &UserDataSize)) && UserDataSize != 0)
    {
        UserData.resize(UserDataSize);
        if (FAILED(Type->GetBlob(MF_MT_USER_DATA, UserData.data(), UserDataSize, nullptr)))
            return MF_E_INVALIDMEDIATYPE;
    }

    if (Subtype == AudFormatRawAac)
    {
        Format->Payload = AacPayloadRaw;
        if (!AacParseStreamConfig(UserData.data(), UserData.size(), &Format->Config))
            return MF_E_INVALIDMEDIATYPE;
        Format->HasConfig = TRUE;
    }
    else if (Subtype == MFAudioFormat_AAC)
    {
        if (UserData.size() < AacWaveInfoBytes + 2)
            return MF_E_INVALIDMEDIATYPE;
        if (!AacParseStreamConfig(&UserData[AacWaveInfoBytes], UserData.size() - AacWaveInfoBytes, &Format->Config))
            return MF_E_INVALIDMEDIATYPE;

        Format->HasConfig = TRUE;
        Format->ConfigSize = (UINT32)(UserData.size() - AacWaveInfoBytes);
        if (Format->ConfigSize > sizeof(Format->ConfigBytes))
            Format->ConfigSize = sizeof(Format->ConfigBytes);
        memcpy(Format->ConfigBytes, &UserData[AacWaveInfoBytes], Format->ConfigSize);

        /* The payload type in the HEAACWAVEINFO decides; MF_MT_AAC_PAYLOAD_TYPE is not consulted */
        Format->Payload = UserData[0];
        if (Format->Payload > AacPayloadLoas)
            return MF_E_INVALIDMEDIATYPE;
    }
    else
    {
        Format->Payload = AacPayloadAdts;
        if (UserData.size() >= AacWaveInfoBytes + 2)
            Format->HasConfig = AacParseStreamConfig(&UserData[AacWaveInfoBytes], UserData.size() - AacWaveInfoBytes, &Format->Config);
    }

    /* The rate comes from the configuration when the type has none; the channel count defaults to stereo */
    if (Format->HasConfig)
        Format->Rate = Format->Config.OutputRate;
    Format->Channels = 2;

    if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Value)))
    {
        if (!AacIndexFromRate(Value, &RateIndex))
            return MF_E_INVALIDMEDIATYPE;
        Format->Rate = Value;
    }

    if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Value)))
    {
        if (Value == 0 || Value > 6)
            return MF_E_INVALIDMEDIATYPE;
        Format->Channels = Value;
    }

    if (Format->Rate == 0 || Format->Channels == 0)
        return MF_E_INVALIDMEDIATYPE;

    return S_OK;
}

/* One ADTS frame waiting in the byte queue */
struct AacQueuedFrame
{
    UINT64 Number;
    SIZE_T Offset;
    SIZE_T Size;
    UINT32 HeaderLength;
    LONGLONG Time;
    BOOLEAN HasTime;
    BOOLEAN IsDiscontinuity;
};

/* Splits an ADTS byte stream into frames and keeps each frame's timing */
class AacAdtsQueue
{
public:
    VOID
    Clear()
    {
        Bytes.clear();
        Frames.clear();
        Scanned = 0;
        PendingTime = 0;
        HasPendingTime = FALSE;
        PendingDiscontinuity = FALSE;
        NextNumber = 0;
        HasAnchor = FALSE;
    }

    /* The newest timestamp and the number of the frame that starts where it applies */
    BOOLEAN
    GetAnchor(
        _Out_ LONGLONG* Time,
        _Out_ UINT64* Number) const
    {
        *Time = AnchorTime;
        *Number = AnchorNumber;
        return HasAnchor;
    }

    /* LOAS frames start with an 11 bit sync word and a 13 bit length instead of an ADTS header */
    VOID
    SetLoas(
        _In_ BOOLEAN NewIsLoas)
    {
        IsLoas = NewIsLoas;
    }

    VOID
    Append(
        _In_reads_bytes_(Size) const BYTE* Data,
        _In_ DWORD Size,
        _In_ BOOLEAN HasTime,
        _In_ LONGLONG Time,
        _In_ BOOLEAN IsDiscontinuity)
    {
        /* The time belongs to the first frame that starts inside this data */
        Bytes.insert(Bytes.end(), Data, Data + Size);
        if (HasTime)
        {
            PendingTime = Time;
            HasPendingTime = TRUE;
            PendingStart = Bytes.size() - Size;
        }
        if (IsDiscontinuity)
            PendingDiscontinuity = TRUE;
        Split();
    }

    SIZE_T
    GetFrameCount() const
    {
        return Frames.size();
    }

    const AacQueuedFrame&
    GetFrame(
        _In_ SIZE_T Index) const
    {
        return Frames[Index];
    }

    const BYTE*
    GetData(
        _In_ const AacQueuedFrame& Frame) const
    {
        return &Bytes[Frame.Offset];
    }

    VOID
    PopFrame()
    {
        SIZE_T End;
        SIZE_T Index;

        Frames.pop_front();
        End = Frames.empty() ? Scanned : Frames.front().Offset;

        /* Drop the bytes in front of the next frame once nothing refers to them */
        Bytes.erase(Bytes.begin(), Bytes.begin() + End);
        Scanned -= End;
        PendingStart = (PendingStart > End) ? PendingStart - End : 0;
        for (Index = 0; Index < Frames.size(); Index++)
            Frames[Index].Offset -= End;
    }

private:
    VOID
    Split()
    {
        AacAdtsHeader Header;

        while (Bytes.size() - Scanned >= (IsLoas ? 3u : 7u))
        {
            AacQueuedFrame Frame = {};
            const BYTE* Start = &Bytes[Scanned];

            if (IsLoas)
            {
                if (((Start[0] << 3) | (Start[1] >> 5)) != 0x2b7)
                {
                    Scanned++;
                    continue;
                }

                Header.FrameLength = 3 + (((Start[1] & 0x1f) << 8) | Start[2]);
                Header.HeaderLength = 3;
            }
            else if (!AacParseAdtsHeader(Start, Bytes.size() - Scanned, &Header))
            {
                Scanned++;
                continue;
            }

            if (Bytes.size() - Scanned < Header.FrameLength)
                break;

            Frame.Offset = Scanned;
            Frame.Size = Header.FrameLength;
            Frame.HeaderLength = Header.HeaderLength;
            Frame.Number = NextNumber++;
            if (HasPendingTime && Scanned >= PendingStart)
            {
                Frame.HasTime = TRUE;
                Frame.Time = PendingTime;
                HasPendingTime = FALSE;
                AnchorTime = PendingTime;
                AnchorNumber = Frame.Number;
                HasAnchor = TRUE;
            }
            Frame.IsDiscontinuity = PendingDiscontinuity;
            PendingDiscontinuity = FALSE;

            Frames.push_back(Frame);
            Scanned += Header.FrameLength;
        }
    }

    std::vector<BYTE> Bytes;
    std::deque<AacQueuedFrame> Frames;
    SIZE_T Scanned = 0;
    SIZE_T PendingStart = 0;
    LONGLONG PendingTime = 0;
    LONGLONG AnchorTime = 0;
    UINT64 NextNumber = 0;
    UINT64 AnchorNumber = 0;
    BOOLEAN HasPendingTime = FALSE;
    BOOLEAN PendingDiscontinuity = FALSE;
    BOOLEAN HasAnchor = FALSE;
    BOOLEAN IsLoas = FALSE;
};

/* Seven byte ADTS header without CRC for one raw block of PayloadSize bytes */
static
VOID
AacWriteAdtsHeader(
    _In_ const AacStreamConfig& Config,
    _In_ UINT32 PayloadSize,
    _Out_writes_bytes_(7) BYTE* Header)
{
    UINT32 Length = 7 + PayloadSize;

    Header[0] = 0xff;
    Header[1] = 0xf1;
    Header[2] = (BYTE)(((Config.ObjectType - 1) << 6) | (Config.SampleRateIndex << 2) | ((Config.ChannelConfig >> 2) & 1));
    Header[3] = (BYTE)(((Config.ChannelConfig & 3) << 6) | ((Length >> 11) & 3));
    Header[4] = (BYTE)(Length >> 3);
    Header[5] = (BYTE)(((Length & 7) << 5) | 0x1f);
    Header[6] = 0xfc;
}

/* Left and right gains of each channel, in WAVE order, for a stereo downmix by channel configuration */
static const float AacDownmixGains[8][8][2] =
{
    {}, {}, {},
    { { 1, 0 }, { 0, 1 }, { 0.707f, 0.707f } },
    { { 1, 0 }, { 0, 1 }, { 0.707f, 0.707f }, { 0.707f, 0.707f } },
    { { 1, 0 }, { 0, 1 }, { 0.707f, 0.707f }, { 0.707f, 0 }, { 0, 0.707f } },
    { { 1, 0 }, { 0, 1 }, { 0.707f, 0.707f }, { 0, 0 }, { 0.707f, 0 }, { 0, 0.707f } },
    {},
};

/* Without SBR the core samples are interpolated up to the doubled output rate */
static
float
AacSampleAt(
    _In_reads_(AacFrameLength) const float* Source,
    _In_ UINT32 Index,
    _In_ BOOLEAN IsStretched)
{
    UINT32 Core;

    if (!IsStretched)
        return Source[Index];

    Core = Index / 2;
    if ((Index & 1) == 0 || Core + 1 >= AacFrameLength)
        return Source[Core];

    return 0.5f * (Source[Core] + Source[Core + 1]);
}

/* A decoded frame waiting to be handed out */
struct AacReadyFrame
{
    std::vector<float> Samples;
    std::vector<BYTE> Coded;
    UINT32 Frames;
    LONGLONG Time;
    BOOLEAN HasTime;
    BOOLEAN IsDiscontinuity;
};

class AacDecoderTransform final : public AudTransform
{
public:
    HRESULT
    Initialize()
    {
        HRESULT hr = InitializeBase(3);

        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMono, 0);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMonoReproMode, 1);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, 0);
        return hr;
    }

protected:
    HRESULT
    GetInputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        switch (Index)
        {
            case 0:
                return AacMakeInputType(MFAudioFormat_AAC, AacPayloadRaw, Type);
            case 1:
                return AacMakeInputType(AudFormatRawAac, -1, Type);
            case 2:
                return AacMakeInputType(MFAudioFormat_AAC, AacPayloadAdts, Type);
            case 3:
                return AacMakeInputType(MFAudioFormat_AAC, AacPayloadLoas, Type);
            case 4:
                return AacMakeInputType(MFAudioFormat_ADTS, -1, Type);
            default:
                return MF_E_NO_MORE_TYPES;
        }
    }

    HRESULT
    GetOutputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        UINT32 Channels = Format.Channels;
        DWORD PcmTypes = (Channels <= 2) ? 2 : 4;
        BOOLEAN IsStereo;

        /* LOAS input can also come out as ADTS */
        if (Index == PcmTypes && Format.Payload == AacPayloadLoas)
            return MakeAdtsOutputType(Type);

        /* Above stereo the native layout comes first, then a stereo downmix */
        if (Index >= PcmTypes)
            return MF_E_NO_MORE_TYPES;

        if (Index >= 2)
            Channels = 2;

        IsStereo = (Channels <= 2);
        return AudMakePcmType((Index % 2) == 0, Format.Rate, Channels, IsStereo ? 0 : AacMaskForChannels(Channels),
                              IsStereo, Type);
    }

    HRESULT
    CheckInputType(
        _In_ IMFMediaType* Type) override
    {
        AacInputFormat Candidate;

        return AacReadInputType(Type, &Candidate);
    }

    HRESULT
    MakeAdtsOutputType(
        _COM_Outptr_ IMFMediaType** Type)
    {
        ComPtr<IMFMediaType> Created;
        UINT8 UserData[AacWaveInfoBytes + sizeof(Format.ConfigBytes)] = {};
        HRESULT hr;

        hr = MFCreateMediaType(&Created);
        if (FAILED(hr))
            return hr;

        UserData[0] = AacPayloadAdts;
        memcpy(&UserData[AacWaveInfoBytes], Format.ConfigBytes, Format.ConfigSize);
        Created->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Created->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        Created->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Format.Rate);
        Created->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Format.Channels);
        Created->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
        Created->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, AacPayloadAdts);
        Created->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0);
        Created->SetBlob(MF_MT_USER_DATA, UserData, AacWaveInfoBytes + Format.ConfigSize);

        *Type = Created.Detach();
        return S_OK;
    }

    HRESULT
    CheckOutputType(
        _In_ IMFMediaType* Type) override
    {
        UINT32 Bits = 0;
        UINT32 Rate = 0;
        UINT32 Channels = 0;
        UINT32 Value;
        GUID Major = {};
        GUID Subtype = {};

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
            return MF_E_INVALIDMEDIATYPE;
        if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
            return MF_E_INVALIDMEDIATYPE;

        if (Subtype == MFAudioFormat_AAC)
        {
            if (Format.Payload != AacPayloadLoas)
                return MF_E_INVALIDMEDIATYPE;
            if (SUCCEEDED(Type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &Value)) && Value != AacPayloadAdts)
                return MF_E_INVALIDMEDIATYPE;
            return S_OK;
        }

        if (FAILED(Type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &Bits)) ||
            FAILED(Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate)) ||
            FAILED(Type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels)))
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        if (Subtype == MFAudioFormat_Float)
        {
            if (Bits != 32)
                return MF_E_INVALIDMEDIATYPE;
        }
        else if (Subtype != MFAudioFormat_PCM || Bits != 16)
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        if (Rate != Format.Rate)
            return MF_E_INVALIDMEDIATYPE;
        if (Channels != Format.Channels && !(Format.Channels > 2 && Channels == 2))
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &Value)) && Value != Channels * Bits / 8)
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &Value)) && AacCountBits(Value) != Channels)
            return MF_E_INVALIDMEDIATYPE;

        return S_OK;
    }

    VOID
    OnTypesChanged(
        _In_ BOOLEAN IsInputChange) override
    {
        GUID Subtype = {};

        ZeroMemory(&Format, sizeof(Format));
        if (InputType != nullptr)
            AacReadInputType(InputType.Get(), &Format);

        OutputChannels = 0;
        IsFloat = FALSE;
        IsPassthrough = FALSE;
        if (OutputType != nullptr)
        {
            OutputType->GetGUID(MF_MT_SUBTYPE, &Subtype);
            OutputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &OutputChannels);
            IsFloat = (Subtype == MFAudioFormat_Float);
            IsPassthrough = (Subtype == MFAudioFormat_AAC);
        }

        if (IsInputChange)
        {
            ResetStream();
            Lookahead = AacAdtsLookahead;
        }
    }

    VOID
    FillInputInfo(
        _Out_ MFT_INPUT_STREAM_INFO* Info) override
    {
        Info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE | MFT_INPUT_STREAM_HOLDS_BUFFERS;
    }

    VOID
    FillOutputInfo(
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override
    {
        Info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES;
        Info->cbSize = AacOutputBufferSize;
    }

    HRESULT
    Produce(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer) override
    {
        HRESULT hr;

        if (Pending != nullptr)
        {
            hr = Consume(Pending.Get());
            Pending.Reset();
            if (FAILED(hr))
                return hr;
        }

        if (IsFramed())
            DecodeQueuedFrames();

        /* Raw access units come out one frame behind, the way the system decoder hands them out */
        if (Ready.empty() || (Ready.size() < 2 && !IsDraining && Format.Payload != AacPayloadAdts))
        {
            IsDraining = FALSE;
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }

        hr = Deliver(Buffer);
        if (SUCCEEDED(hr) && IsFramed() && (!Ready.empty() || Queue.GetFrameCount() != 0))
            Buffer->dwStatus |= MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;

        return hr;
    }

    VOID
    OnFlush() override
    {
        ResetStream();
        Lookahead = AacAdtsFlushedLookahead;
    }

    VOID
    OnDrain() override
    {
        IsDraining = TRUE;
    }

private:
    /* ADTS and LOAS carry their own framing in the byte stream */
    BOOLEAN
    IsFramed() const
    {
        return Format.Payload == AacPayloadAdts || Format.Payload == AacPayloadLoas;
    }

    VOID
    ResetStream()
    {
        Ready.clear();
        Queue.Clear();
        Queue.SetLoas(Format.Payload == AacPayloadLoas);
        HasLoasConfig = FALSE;
        IsDraining = FALSE;
        NextTime = 0;
        HasNextTime = FALSE;
        if (Format.HasConfig)
            Decoder.Configure(Format.Config.SampleRateIndex);
        else
            Decoder.Reset();
        ConfiguredIndex = Format.HasConfig ? Format.Config.SampleRateIndex : 0xff;
    }

    UINT32
    FrameLength() const
    {
        UINT32 CoreRate = Format.HasConfig ? Format.Config.SampleRate : Format.Rate;

        return (CoreRate != 0 && Format.Rate == 2 * CoreRate) ? 2 * AacFrameLength : AacFrameLength;
    }

    /* Puts the decoded channels in WAVE order, downmixes or pads them, and queues the frame */
    VOID
    QueueDecoded(
        _In_ UINT32 ChannelConfig,
        _In_ BOOLEAN HasTime,
        _In_ LONGLONG Time,
        _In_ BOOLEAN IsDiscontinuity)
    {
        static const UINT8 Orders[8][8] =
        {
            { 0 }, { 0 }, { 0, 1 }, { 1, 2, 0 }, { 1, 2, 0, 3 }, { 1, 2, 0, 3, 4 }, { 1, 2, 0, 5, 3, 4 },
            { 1, 2, 0, 7, 3, 4, 5, 6 },
        };
        const float* Sources[AacMaxChannels] = {};
        UINT32 Decoded = Decoder.GetDecodedChannels();
        UINT32 Length = FrameLength();
        UINT32 Channels = OutputChannels;
        AacReadyFrame Frame;
        UINT32 Channel;
        UINT32 Index;

        for (Channel = 0; Channel < Decoded && Channel < AacMaxChannels; Channel++)
        {
            UINT32 Source = (ChannelConfig < 8 && Decoded == AacChannelsFromConfig(ChannelConfig)) ? Orders[ChannelConfig][Channel]
                                                                                                    : Channel;

            Sources[Channel] = Decoder.GetChannel(Source);
        }

        Frame.Frames = Length;
        Frame.Time = Time;
        Frame.HasTime = HasTime;
        Frame.IsDiscontinuity = IsDiscontinuity;
        Frame.Samples.assign((SIZE_T)Length * Channels, 0.0f);

        for (Index = 0; Index < Length; Index++)
        {
            float* Out = &Frame.Samples[(SIZE_T)Index * Channels];
            BOOLEAN IsStretched = (Length != AacFrameLength);

            /* Stereo from more channels: centers and surrounds at -3 dB, LFE dropped */
            if (Channels == 2 && Decoded > 2 && ChannelConfig < 8)
            {
                for (Channel = 0; Channel < Decoded; Channel++)
                {
                    float Value;

                    if (Sources[Channel] == nullptr)
                        continue;

                    Value = AacSampleAt(Sources[Channel], Index, IsStretched);
                    Out[0] += Value * AacDownmixGains[ChannelConfig][Channel][0];
                    Out[1] += Value * AacDownmixGains[ChannelConfig][Channel][1];
                }
                continue;
            }

            for (Channel = 0; Channel < Channels; Channel++)
            {
                UINT32 From = (Decoded == 1) ? 0 : Channel;

                if (From < Decoded && Sources[From] != nullptr)
                    Out[Channel] = AacSampleAt(Sources[From], Index, IsStretched);
            }
        }

        Ready.push_back(std::move(Frame));
    }

    BOOLEAN
    DecodeRawBlock(
        _In_reads_bytes_(Size) const BYTE* Data,
        _In_ SIZE_T Size,
        _In_ UINT32 RawBlocks,
        _In_ UINT32 ChannelConfig,
        _In_ BOOLEAN HasTime,
        _In_ LONGLONG Time,
        _In_ BOOLEAN IsDiscontinuity)
    {
        AudBitReader Reader(Data, Size);
        UINT32 Block;

        for (Block = 0; Block <= RawBlocks; Block++)
        {
            if (!Decoder.DecodeBlock(Reader) || Decoder.GetDecodedChannels() == 0)
                return FALSE;

            Reader.AlignToByte();
            QueueDecoded(ChannelConfig, HasTime && Block == 0, Time, IsDiscontinuity && Block == 0);
        }

        /* A raw access unit has to hold exactly one block */
        return RawBlocks != 0 || Reader.GetRemaining() < 8;
    }

    HRESULT
    Consume(
        _In_ IMFSample* Sample)
    {
        ComPtr<IMFMediaBuffer> Contiguous;
        UINT32 Discontinuity = 0;
        LONGLONG Time = 0;
        BOOLEAN HasTime;
        BYTE* Data = nullptr;
        DWORD Size = 0;
        HRESULT hr;

        hr = Sample->ConvertToContiguousBuffer(&Contiguous);
        if (FAILED(hr))
            return hr;

        HasTime = SUCCEEDED(Sample->GetSampleTime(&Time));
        Sample->GetUINT32(MFSampleExtension_Discontinuity, &Discontinuity);

        hr = Contiguous->Lock(&Data, nullptr, &Size);
        if (FAILED(hr))
            return hr;

        if (IsFramed())
        {
            Queue.Append(Data, Size, HasTime, Time, Discontinuity != 0);
        }
        else if (Format.HasConfig)
        {
            SIZE_T Before = Ready.size();

            /* Frames that do not parse are dropped; the stream goes on with the next one */
            if (!DecodeRawBlock(Data, Size, 0, Format.Config.ChannelConfig, HasTime, Time, Discontinuity != 0))
                Ready.resize(Before);
        }

        Contiguous->Unlock();
        return S_OK;
    }

    /* One AudioMuxElement with a single program, layer and subframe */
    BOOLEAN
    DecodeLoasElement(
        _In_reads_bytes_(Size) const BYTE* Data,
        _In_ SIZE_T Size,
        _In_ BOOLEAN HasTime,
        _In_ LONGLONG Time,
        _In_ BOOLEAN IsDiscontinuity)
    {
        AudBitReader Reader(Data, Size);
        UINT32 Length = 0;
        UINT32 Part;
        SIZE_T Start;

        if (Reader.Read(1) == 0)
        {
            /* StreamMuxConfig, version 0 with all streams on the same time framing */
            if (Reader.Read(1) != 0 || Reader.Read(1) != 1)
                return FALSE;
            if (Reader.Read(6) != 0 || Reader.Read(4) != 0 || Reader.Read(3) != 0)
                return FALSE;
            if (!AacReadStreamConfig(Reader, FALSE, &LoasConfig) || Reader.Read(3) != 0)
                return FALSE;

            Reader.Skip(8);
            if (Reader.Read(1) != 0)
            {
                BOOLEAN IsEscaped;

                do
                {
                    IsEscaped = Reader.Read(1) != 0;
                    Reader.Skip(8);
                } while (IsEscaped && !Reader.HasFailed());
            }
            if (Reader.Read(1) != 0)
                Reader.Skip(8);

            HasLoasConfig = TRUE;
        }

        if (!HasLoasConfig || Reader.HasFailed())
            return FALSE;

        do
        {
            Part = Reader.Read(8);
            Length += Part;
        } while (Part == 255 && !Reader.HasFailed());

        if (LoasConfig.SampleRateIndex != ConfiguredIndex)
        {
            Decoder.Configure(LoasConfig.SampleRateIndex);
            ConfiguredIndex = LoasConfig.SampleRateIndex;
        }

        /* For ADTS output the payload is only copied out behind a new header */
        if (IsPassthrough)
        {
            AacReadyFrame Frame;
            UINT32 Index;

            Frame.Frames = FrameLength();
            Frame.Time = Time;
            Frame.HasTime = HasTime;
            Frame.IsDiscontinuity = IsDiscontinuity;
            Frame.Coded.resize(7 + (SIZE_T)Length);
            for (Index = 0; Index < Length; Index++)
                Frame.Coded[7 + Index] = (BYTE)Reader.Read(8);
            if (Reader.HasFailed())
                return FALSE;

            AacWriteAdtsHeader(LoasConfig, Length, Frame.Coded.data());
            Ready.push_back(std::move(Frame));
            return TRUE;
        }

        Start = Reader.GetPosition();
        if (!Decoder.DecodeBlock(Reader) || Decoder.GetDecodedChannels() == 0)
            return FALSE;
        if (Reader.GetPosition() > Start + 8 * (SIZE_T)Length)
            return FALSE;

        QueueDecoded(LoasConfig.ChannelConfig, HasTime, Time, IsDiscontinuity);
        return TRUE;
    }

    VOID
    DecodeQueuedFrames()
    {
        while (Queue.GetFrameCount() > ((IsDraining || Format.Payload == AacPayloadLoas) ? 0 : Lookahead))
        {
            const AacQueuedFrame& Frame = Queue.GetFrame(0);
            const BYTE* Data = Queue.GetData(Frame);
            AacAdtsHeader Header;
            LONGLONG AnchorTime = 0;
            UINT64 AnchorNumber = 0;
            LONGLONG Time = 0;
            BOOLEAN HasTime = FALSE;

            /*
             * The system decoder stamps a frame with the time of the frame before the last one it waits for,
             * counted from the newest timestamp while that frame is not past it; otherwise times run on.
             */
            if (Format.Payload == AacPayloadLoas)
            {
                HasTime = Frame.HasTime;
                Time = Frame.Time;
            }
            else if (Queue.GetAnchor(&AnchorTime, &AnchorNumber) && AnchorNumber + 1 >= Frame.Number + Lookahead)
            {
                INT64 Frames = (INT64)(Frame.Number + Lookahead - 1) - (INT64)AnchorNumber;
                double Offset = (double)Frames * FrameLength() * 10000000.0 / Format.Rate;

                HasTime = TRUE;
                Time = (LONGLONG)floor((double)AnchorTime + Offset + 0.5);
            }
            else if (!HasNextTime && Frame.HasTime)
            {
                HasTime = TRUE;
                Time = Frame.Time;
            }

            if (Format.Payload == AacPayloadLoas)
            {
                SIZE_T Before = Ready.size();

                if (!DecodeLoasElement(Data + Frame.HeaderLength, Frame.Size - Frame.HeaderLength, HasTime, Time,
                                       Frame.IsDiscontinuity))
                {
                    Ready.resize(Before);
                }
            }
            else if (AacParseAdtsHeader(Data, Frame.Size, &Header))
            {
                SIZE_T Before = Ready.size();

                if (Header.SampleRateIndex != ConfiguredIndex)
                {
                    Decoder.Configure(Header.SampleRateIndex);
                    ConfiguredIndex = Header.SampleRateIndex;
                }

                if (!DecodeRawBlock(Data + Frame.HeaderLength, Frame.Size - Frame.HeaderLength, Header.RawBlocks,
                                    Header.ChannelConfig, HasTime, Time, Frame.IsDiscontinuity))
                {
                    Ready.resize(Before);
                }
            }

            Queue.PopFrame();
            if (!Ready.empty() && !IsDraining)
                break;
        }
    }

    HRESULT
    Deliver(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer)
    {
        AacReadyFrame& Frame = Ready.front();
        LONGLONG Duration = AudFramesToTime(Frame.Frames, Format.Rate);
        LONGLONG Time = Frame.HasTime ? Frame.Time : 0;
        HRESULT hr;

        /* Raw frames handed out by a drain carry on from the previous time */
        if (HasNextTime && (!Frame.HasTime || (IsDraining && Format.Payload != AacPayloadAdts)))
            Time = NextTime;

        if (IsPassthrough)
            hr = WriteCoded(Buffer->pSample, Frame.Coded);
        else
            hr = AudWritePcm(Buffer->pSample, Frame.Samples.data(), Frame.Frames, OutputChannels, IsFloat);
        if (FAILED(hr))
            return hr;

        Buffer->pSample->SetSampleTime(Time);
        Buffer->pSample->SetSampleDuration(Duration);
        Buffer->pSample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        if (MarkNext)
            Buffer->pSample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);

        /* The discontinuity shows up on the frame after the one that carried it */
        MarkNext = Frame.IsDiscontinuity;
        NextTime = Time + Duration;
        HasNextTime = TRUE;
        Ready.pop_front();
        return S_OK;
    }

    static
    HRESULT
    WriteCoded(
        _In_ IMFSample* Sample,
        _In_ const std::vector<BYTE>& Coded)
    {
        ComPtr<IMFMediaBuffer> Buffer;
        BYTE* Data = nullptr;
        DWORD Capacity = 0;
        HRESULT hr;

        hr = Sample->GetBufferByIndex(0, &Buffer);
        if (SUCCEEDED(hr))
            hr = Buffer->Lock(&Data, &Capacity, nullptr);
        if (FAILED(hr))
            return hr;

        if (Capacity < Coded.size())
        {
            Buffer->Unlock();
            return MF_E_BUFFERTOOSMALL;
        }

        memcpy(Data, Coded.data(), Coded.size());
        Buffer->Unlock();
        return Buffer->SetCurrentLength((DWORD)Coded.size());
    }

    AacInputFormat Format = {};
    BOOLEAN IsPassthrough = FALSE;
    UINT32 OutputChannels = 0;
    UINT32 ConfiguredIndex = 0xff;
    SIZE_T Lookahead = AacAdtsLookahead;
    BOOLEAN IsFloat = FALSE;
    BOOLEAN IsDraining = FALSE;
    BOOLEAN MarkNext = FALSE;
    BOOLEAN HasNextTime = FALSE;
    LONGLONG NextTime = 0;
    AacDecoder Decoder;
    AacAdtsQueue Queue;
    AacStreamConfig LoasConfig = {};
    BOOLEAN HasLoasConfig = FALSE;
    std::deque<AacReadyFrame> Ready;
};

/* Strips the ADTS headers and hands out each raw access unit */
class AacRemuxTransform final : public AudTransform
{
public:
    HRESULT
    Initialize()
    {
        HRESULT hr = InitializeBase(3);

        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMono, 0);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMonoReproMode, 1);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, 0);
        return hr;
    }

protected:
    HRESULT
    GetInputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        if (Index != 0)
            return MF_E_NO_MORE_TYPES;

        return AacMakeInputType(MFAudioFormat_AAC, AacPayloadAdts, Type);
    }

    HRESULT
    GetOutputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        ComPtr<IMFMediaType> Created;
        UINT8 WaveInfo[AacWaveInfoBytes] = {};
        UINT32 Value = 0;
        HRESULT hr;

        if (Index != 0)
            return MF_E_NO_MORE_TYPES;

        hr = MFCreateMediaType(&Created);
        if (FAILED(hr))
            return hr;

        Created->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Created->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        Created->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Format.Rate);
        Created->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Format.Channels);
        Created->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        Created->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Format.Channels * 2);
        if (SUCCEEDED(InputType->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &Value)))
            Created->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Value);
        Created->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
        Created->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, AacPayloadRaw);
        Created->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0);
        Created->SetBlob(MF_MT_USER_DATA, WaveInfo, sizeof(WaveInfo));

        *Type = Created.Detach();
        return S_OK;
    }

    HRESULT
    CheckInputType(
        _In_ IMFMediaType* Type) override
    {
        AacInputFormat Candidate;
        HRESULT hr;

        hr = AacReadInputType(Type, &Candidate);
        if (SUCCEEDED(hr) && Candidate.Payload != AacPayloadAdts)
            hr = MF_E_INVALIDMEDIATYPE;
        return hr;
    }

    HRESULT
    CheckOutputType(
        _In_ IMFMediaType* Type) override
    {
        GUID Major = {};
        GUID Subtype = {};

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
            return MF_E_INVALIDMEDIATYPE;
        if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) || Subtype != MFAudioFormat_AAC)
            return MF_E_INVALIDMEDIATYPE;

        return S_OK;
    }

    VOID
    OnTypesChanged(
        _In_ BOOLEAN IsInputChange) override
    {
        ZeroMemory(&Format, sizeof(Format));
        if (InputType != nullptr)
            AacReadInputType(InputType.Get(), &Format);
        if (IsInputChange)
            OnFlush();
    }

    VOID
    FillInputInfo(
        _Out_ MFT_INPUT_STREAM_INFO* Info) override
    {
        Info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE | MFT_INPUT_STREAM_HOLDS_BUFFERS;
    }

    VOID
    FillOutputInfo(
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override
    {
        Info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES;
        Info->cbSize = AacOutputBufferSize;
    }

    HRESULT
    Produce(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer) override
    {
        ComPtr<IMFMediaBuffer> Output;
        LONGLONG Duration = AudFramesToTime(AacFrameLength, Format.Rate);
        BYTE* Target = nullptr;
        DWORD Capacity = 0;
        HRESULT hr;

        if (Pending != nullptr)
        {
            ComPtr<IMFMediaBuffer> Contiguous;
            LONGLONG Time = 0;
            BOOLEAN HasTime = SUCCEEDED(Pending->GetSampleTime(&Time));
            BYTE* Data = nullptr;
            DWORD Size = 0;

            hr = Pending->ConvertToContiguousBuffer(&Contiguous);
            if (SUCCEEDED(hr))
                hr = Contiguous->Lock(&Data, nullptr, &Size);
            if (FAILED(hr))
                return hr;

            Queue.Append(Data, Size, HasTime, Time, FALSE);
            Contiguous->Unlock();
            Pending.Reset();
        }

        if (Queue.GetFrameCount() == 0)
            return MF_E_TRANSFORM_NEED_MORE_INPUT;

        {
            const AacQueuedFrame& Frame = Queue.GetFrame(0);
            DWORD Payload = (DWORD)(Frame.Size - Frame.HeaderLength);

            if (!HasClock)
            {
                Clock = Frame.HasTime ? Frame.Time : 0;
                HasClock = TRUE;
            }

            hr = Buffer->pSample->GetBufferByIndex(0, &Output);
            if (SUCCEEDED(hr))
                hr = Output->Lock(&Target, &Capacity, nullptr);
            if (FAILED(hr))
                return hr;

            if (Capacity < Payload)
            {
                Output->Unlock();
                return MF_E_BUFFERTOOSMALL;
            }

            memcpy(Target, Queue.GetData(Frame) + Frame.HeaderLength, Payload);
            Output->Unlock();
            Output->SetCurrentLength(Payload);
        }

        Queue.PopFrame();
        Buffer->pSample->SetSampleTime(Clock);
        Buffer->pSample->SetSampleDuration(Duration);
        Buffer->pSample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        Clock += Duration;
        Buffer->dwStatus |= MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;
        return S_OK;
    }

    VOID
    OnFlush() override
    {
        Queue.Clear();
        HasClock = FALSE;
        Clock = 0;
    }

    VOID
    OnDrain() override
    {
    }

private:
    AacInputFormat Format = {};
    AacAdtsQueue Queue;
    LONGLONG Clock = 0;
    BOOLEAN HasClock = FALSE;
};

HRESULT
AudCreateAacDecoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return AudCreateTransform<AacDecoderTransform>(Riid, Object);
}

HRESULT
AudCreateAacRemux(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return AudCreateTransform<AacRemuxTransform>(Riid, Object);
}
