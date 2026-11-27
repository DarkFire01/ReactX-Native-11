/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Microsoft MPEG Audio Decoder MFT, MPEG-1 and MPEG-2 layers I and II
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "transform.hpp"
#include "mpadecoder.hpp"

/* Output types default to this rate when the input type gives none */
constexpr UINT32 MpaDefaultRate = 44100;

static
BOOLEAN
MpaIsKnownRate(
    _In_ UINT32 Rate)
{
    static const UINT32 Rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 };

    for (UINT32 Known : Rates)
    {
        if (Known == Rate)
            return TRUE;
    }

    return FALSE;
}

static
UINT32
MpaCountBits(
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

class MpaDecoderTransform final : public AudTransform
{
public:
    HRESULT
    Initialize()
    {
        HRESULT hr = InitializeBase(3);

        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMono, 2);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecAudioDualMonoReproMode, 1);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(CODECAPI_AVDecCommonMeanBitRate, 0);
        return hr;
    }

protected:
    HRESULT
    GetInputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        ComPtr<IMFMediaType> Created;
        HRESULT hr;

        if (Index != 0)
            return MF_E_NO_MORE_TYPES;

        hr = MFCreateMediaType(&Created);
        if (FAILED(hr))
            return hr;

        Created->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Created->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MPEG);
        Created->SetUINT32(MF_MT_COMPRESSED, TRUE);
        *Type = Created.Detach();
        return S_OK;
    }

    HRESULT
    GetOutputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        UINT32 Channels = 2;

        /* Stereo is always offered; a mono input also offers mono */
        if (Index >= 4 || (Index >= 2 && InputChannels != 1))
            return MF_E_NO_MORE_TYPES;

        if (Index >= 2)
            Channels = 1;

        return AudMakePcmType((Index % 2) == 0, InputRate, Channels,
                              Channels == 1 ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT), FALSE, Type);
    }

    HRESULT
    CheckInputType(
        _In_ IMFMediaType* Type) override
    {
        UINT32 Channels = 0;
        UINT32 Rate = 0;
        UINT32 Mask = 0;
        BOOLEAN HasChannels;
        GUID Major = {};
        GUID Subtype = {};

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
            return MF_E_INVALIDMEDIATYPE;
        if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) || Subtype != MFAudioFormat_MPEG)
            return MF_E_INVALIDMEDIATYPE;

        HasChannels = SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels));
        if (HasChannels && (Channels == 0 || Channels > 6))
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate)) && !MpaIsKnownRate(Rate))
            return MF_E_INVALIDMEDIATYPE;

        /* A channel mask has to agree with the channel count, as the WAVEFORMATEXTENSIBLE form needs */
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &Mask)) && (!HasChannels || MpaCountBits(Mask) != Channels))
            return MF_E_INVALIDTYPE;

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
        HRESULT hr;

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
            return MF_E_INVALIDMEDIATYPE;
        if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
            return MF_E_INVALIDMEDIATYPE;

        hr = Type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels);
        if (SUCCEEDED(hr))
            hr = Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate);
        if (SUCCEEDED(hr))
            hr = Type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &Bits);
        if (FAILED(hr))
            return hr;

        if (Subtype == MFAudioFormat_Float)
        {
            if (Bits != 32)
                return MF_E_INVALIDMEDIATYPE;
        }
        else if (Subtype != MFAudioFormat_PCM || Bits != 16)
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        if (Rate != InputRate || (Channels != 2 && !(Channels == 1 && InputChannels == 1)))
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &Value)) && Value != Channels * Bits / 8)
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(Type->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &Value)) && MpaCountBits(Value) != Channels)
            return MF_E_INVALIDTYPE;

        return S_OK;
    }

    VOID
    OnTypesChanged(
        _In_ BOOLEAN IsInputChange) override
    {
        GUID Subtype = {};

        /* A stream change moves the rate away from the input type until the next input type */
        if (IsInputChange)
        {
            InputRate = MpaDefaultRate;
            InputChannels = 0;
            if (InputType != nullptr)
            {
                InputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &InputRate);
                InputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &InputChannels);
            }
            OnFlush();
        }

        OutputChannels = 0;
        IsFloat = FALSE;
        if (OutputType != nullptr)
        {
            OutputType->GetGUID(MF_MT_SUBTYPE, &Subtype);
            OutputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &OutputChannels);
            IsFloat = (Subtype == MFAudioFormat_Float);
        }
    }

    VOID
    FillInputInfo(
        _Out_ MFT_INPUT_STREAM_INFO* Info) override
    {
    }

    VOID
    FillOutputInfo(
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override
    {
        Info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES;
        if (OutputType != nullptr)
            Info->cbSize = MpaMaxFrameSamples * OutputChannels * (IsFloat ? sizeof(float) : sizeof(INT16));
    }

    HRESULT
    Produce(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer) override
    {
        MpaFrameHeader Header = {};
        HRESULT hr;

        if (Pending != nullptr)
        {
            ComPtr<IMFMediaBuffer> Contiguous;
            UINT32 Discontinuity = 0;
            LONGLONG Time = 0;
            BYTE* Data = nullptr;
            DWORD Size = 0;

            hr = Pending->ConvertToContiguousBuffer(&Contiguous);
            if (SUCCEEDED(hr))
                hr = Contiguous->Lock(&Data, nullptr, &Size);
            if (FAILED(hr))
                return hr;

            /* The sample time belongs to the first frame that starts in this sample */
            if (SUCCEEDED(Pending->GetSampleTime(&Time)))
            {
                PendingTime = Time;
                HasPendingTime = TRUE;
                PendingStart = Bytes.size();
            }
            Pending->GetUINT32(MFSampleExtension_Discontinuity, &Discontinuity);
            if (Discontinuity != 0)
                IsDiscontinuity = TRUE;

            Bytes.insert(Bytes.end(), Data, Data + Size);
            Contiguous->Unlock();
            Pending.Reset();
        }

        for (;;)
        {
            SIZE_T Start = 0;

            /* Look for the next frame whose bytes are all here */
            while (Bytes.size() - Start >= 4 && !MpaParseHeader(&Bytes[Start], Bytes.size() - Start, &Header))
                Start++;

            if (Bytes.size() - Start < 4 || Bytes.size() - Start < Header.FrameBytes)
            {
                Discard(Start);
                return MF_E_TRANSFORM_NEED_MORE_INPUT;
            }

            /* A stream at another rate than the current output asks for a new output type */
            if (Header.Layer != 3 && Header.SampleRate != InputRate)
            {
                Discard(Start);
                InputRate = Header.SampleRate;
                InputChannels = Header.Channels;
                OutputType.Reset();
                Buffer->dwStatus |= MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
                return MF_E_TRANSFORM_STREAM_CHANGE;
            }

            if (HasPendingTime && Start >= PendingStart)
            {
                NextTime = PendingTime;
                HasPendingTime = FALSE;
            }

            if (Header.Layer != 3 && Decoder.DecodeFrame(&Bytes[Start], Header.FrameBytes, Header))
            {
                hr = Deliver(Buffer, Header);
                Discard(Start + Header.FrameBytes);
                return hr;
            }

            /* Layer III and broken frames are skipped */
            Discard(Start + Header.FrameBytes);
        }
    }

    VOID
    OnFlush() override
    {
        Bytes.clear();
        Decoder.Reset();
        HasPendingTime = FALSE;
        PendingStart = 0;
        NextTime = 0;
    }

    VOID
    OnDrain() override
    {
    }

private:
    VOID
    Discard(
        _In_ SIZE_T Count)
    {
        Bytes.erase(Bytes.begin(), Bytes.begin() + Count);
        PendingStart = (PendingStart > Count) ? PendingStart - Count : 0;
    }

    HRESULT
    Deliver(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer,
        _In_ const MpaFrameHeader& Header)
    {
        std::vector<float> Samples((SIZE_T)Header.Samples * OutputChannels);
        LONGLONG Duration = AudFramesToTime(Header.Samples, Header.SampleRate);
        UINT32 Index;
        UINT32 Channel;
        HRESULT hr;

        for (Index = 0; Index < Header.Samples; Index++)
        {
            for (Channel = 0; Channel < OutputChannels; Channel++)
            {
                UINT32 Source = (Header.Channels == 1) ? 0 : Channel;

                /* A stereo stream into a mono output takes the average */
                if (OutputChannels == 1 && Header.Channels == 2)
                    Samples[Index] = 0.5f * (Decoder.GetChannel(0)[Index] + Decoder.GetChannel(1)[Index]);
                else
                    Samples[(SIZE_T)Index * OutputChannels + Channel] = Decoder.GetChannel(Source)[Index];
            }
        }

        hr = AudWritePcm(Buffer->pSample, Samples.data(), Header.Samples, OutputChannels, IsFloat);
        if (FAILED(hr))
            return hr;

        Buffer->pSample->SetSampleTime(NextTime);
        Buffer->pSample->SetSampleDuration(Duration);
        Buffer->pSample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        Buffer->pSample->SetUINT32(MFSampleExtension_Discontinuity, IsDiscontinuity);
        IsDiscontinuity = FALSE;
        NextTime += Duration;
        return S_OK;
    }

    MpaDecoder Decoder;
    std::vector<BYTE> Bytes;
    UINT32 InputRate = MpaDefaultRate;
    UINT32 InputChannels = 0;
    UINT32 OutputChannels = 0;
    BOOLEAN IsFloat = FALSE;
    BOOLEAN IsDiscontinuity = FALSE;
    BOOLEAN HasPendingTime = FALSE;
    SIZE_T PendingStart = 0;
    LONGLONG PendingTime = 0;
    LONGLONG NextTime = 0;
};

HRESULT
AudCreateMpegDecoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return AudCreateTransform<MpaDecoderTransform>(Riid, Object);
}
