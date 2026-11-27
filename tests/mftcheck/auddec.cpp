/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Audio decoder transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mftcheck.hpp"

#include <wmcodecdsp.h>
#include <mmreg.h>

#include <algorithm>
#include <math.h>

static const CLSID AdClsidMpegAudioDecoder = { 0x70707b39, 0xb2ca, 0x4015, { 0xab, 0xea, 0xf8, 0x44, 0x7d, 0x22, 0xd8, 0x8b } };
static const GUID AdRawAac1 = { 0x000000ff, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const CLSID AdClsidMp3Encoder = { 0x11103421, 0x354c, 0x4cca, { 0xa7, 0xa3, 0x1a, 0xff, 0x9a, 0x5b, 0x67, 0x01 } };
static const CLSID AdClsidAacRemux = { 0xbba922ed, 0x0ab7, 0x40a7, { 0x9e, 0x69, 0x49, 0x59, 0x84, 0x86, 0x6a, 0x23 } };
static const CLSID AdClsidMpeg2AudioEncoder = { 0x46a4dd5c, 0x73f8, 0x4304, { 0x94, 0xdf, 0x30, 0x8f, 0x76, 0x09, 0x74, 0xf4 } };

/* An encoded stream and the type that describes it */
struct AdStream
{
    std::string Name;
    ComPtr<IMFMediaType> Type;
    std::vector<McUnit> Units;
    UINT32 Rate = 0;
    UINT32 Channels = 0;
};

struct AdDecoded
{
    std::vector<float> Samples;
    UINT32 Channels = 0;
    UINT32 Rate = 0;
};

static
VOID
AdMakePcm(
    _Out_ std::vector<INT16>& Pcm,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 Frames)
{
    UINT32 Index;
    UINT32 Channel;

    Pcm.resize((SIZE_T)Frames * Channels);
    for (Index = 0; Index < Frames; Index++)
    {
        double Time = (double)Index / Rate;
        double Envelope = 0.5 + 0.4 * sin(2.0 * 3.14159265358979 * 1.5 * Time);

        for (Channel = 0; Channel < Channels; Channel++)
        {
            double Frequency = 220.0 * (Channel + 2) + 80.0 * Time;
            double Value = Envelope * (0.6 * sin(2.0 * 3.14159265358979 * Frequency * Time) +
                                       0.2 * sin(2.0 * 3.14159265358979 * Frequency * 2.7 * Time));

            Pcm[(SIZE_T)Index * Channels + Channel] = (INT16)(Value * 20000.0);
        }
    }
}

static
HRESULT
AdMakePcmType(
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    hr = MFCreateMediaType(Type);
    if (FAILED(hr))
        return hr;

    (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    (*Type)->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    (*Type)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    (*Type)->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    (*Type)->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
    (*Type)->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Channels * 2);
    (*Type)->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * Channels * 2);
    return S_OK;
}

/* Pumps a synchronous transform with caller allocated output */
static
HRESULT
AdPump(
    _In_ IMFTransform* Transform,
    _In_ const std::vector<McUnit>& Input,
    _Out_ std::vector<McUnit>& Output)
{
    SIZE_T Index;
    HRESULT hr;

    Output.clear();
    Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    for (Index = 0; Index <= Input.size(); Index++)
    {
        if (Index < Input.size())
        {
            ComPtr<IMFSample> Sample;

            hr = McMakeMemorySample(Input[Index].Data.data(), (DWORD)Input[Index].Data.size(), Input[Index].Time,
                                    Input[Index].Duration, &Sample);
            if (SUCCEEDED(hr))
                hr = Transform->ProcessInput(0, Sample.Get(), 0);
            if (FAILED(hr))
                return hr;
        }
        else
        {
            Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            Transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        }

        for (;;)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Buffer = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            DWORD Status = 0;
            McUnit Unit = {};

            Transform->GetOutputStreamInfo(0, &Info);
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, 65536), &Memory);
            Sample->AddBuffer(Memory.Get());
            Buffer.pSample = Sample.Get();

            hr = Transform->ProcessOutput(0, 1, &Buffer, &Status);
            if (Buffer.pEvents != nullptr)
                Buffer.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                break;
            if (FAILED(hr))
                return hr;

            McReadSample(Sample.Get(), Unit.Data);
            Unit.Time = -1;
            Unit.Duration = -1;
            Sample->GetSampleTime(&Unit.Time);
            Sample->GetSampleDuration(&Unit.Duration);
            if (!Unit.Data.empty())
                Output.push_back(std::move(Unit));
        }
    }

    Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    return S_OK;
}

static
VOID
AdSplitPcm(
    _In_ const std::vector<INT16>& Pcm,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 FramesPerUnit,
    _Out_ std::vector<McUnit>& Units)
{
    SIZE_T Offset;

    Units.clear();
    for (Offset = 0; Offset < Pcm.size(); Offset += (SIZE_T)FramesPerUnit * Channels)
    {
        McUnit Unit = {};
        SIZE_T Count = std::min<SIZE_T>((SIZE_T)FramesPerUnit * Channels, Pcm.size() - Offset);

        Unit.Data.assign((const UINT8*)(Pcm.data() + Offset), (const UINT8*)(Pcm.data() + Offset + Count));
        Unit.Time = (LONGLONG)(Offset / Channels) * 10000000 / Rate;
        Unit.Duration = (LONGLONG)(Count / Channels) * 10000000 / Rate;
        Units.push_back(std::move(Unit));
    }
}

static
HRESULT
AdEncodeAac(
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 Payload,
    _In_ UINT32 Bitrate,
    _Out_ AdStream& Stream)
{
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    std::vector<McUnit> Pcm;
    std::vector<INT16> Samples;
    HRESULT hr;

    hr = McCreateSystemObject(L"mfaacenc.dll", CLSID_AACMFTEncoder, IID_PPV_ARGS(&Encoder));
    if (FAILED(hr))
        return hr;

    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Output->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    Output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
    Output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Bitrate / 8);
    Output->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, Payload);
    hr = Encoder->SetOutputType(0, Output.Get(), 0);
    if (FAILED(hr))
        return hr;

    AdMakePcmType(Rate, Channels, &Input);
    hr = Encoder->SetInputType(0, Input.Get(), 0);
    if (FAILED(hr))
        return hr;

    Output.Reset();
    hr = Encoder->GetOutputCurrentType(0, &Output);
    if (FAILED(hr))
        return hr;

    AdMakePcm(Samples, Rate, Channels, Rate * 2);
    AdSplitPcm(Samples, Rate, Channels, 1024, Pcm);
    hr = AdPump(Encoder.Get(), Pcm, Stream.Units);
    Stream.Type = Output;
    Stream.Rate = Rate;
    Stream.Channels = Channels;
    return hr;
}

static
HRESULT
AdEncodeMpeg(
    _In_ REFCLSID Clsid,
    _In_z_ PCWSTR Dll,
    _In_ REFGUID Subtype,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 Bitrate,
    _Out_ AdStream& Stream)
{
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    std::vector<McUnit> Pcm;
    std::vector<INT16> Samples;
    BOOLEAN IsInputSet;
    DWORD Index;
    HRESULT hr;

    hr = McCreateSystemObject(Dll, Clsid, IID_PPV_ARGS(&Encoder));
    if (FAILED(hr))
        return hr;

    /* The coded types are offered once the PCM type is set; an offered one is taken when there is a list */
    AdMakePcmType(Rate, Channels, &Input);
    IsInputSet = SUCCEEDED(Encoder->SetInputType(0, Input.Get(), 0));
    for (Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Offered;
        UINT32 Bytes = 0;
        UINT32 OfferedRate = 0;
        UINT32 OfferedChannels = 0;

        if (FAILED(Encoder->GetOutputAvailableType(0, Index, &Offered)))
            break;

        Offered->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &Bytes);
        Offered->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &OfferedRate);
        Offered->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &OfferedChannels);
        if (OfferedRate == Rate && OfferedChannels == Channels && (Output == nullptr || Bytes == Bitrate / 8))
            Output = Offered;
    }

    if (Output == nullptr)
    {
        MFCreateMediaType(&Output);
        Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Output->SetGUID(MF_MT_SUBTYPE, Subtype);
        Output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
        Output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
        Output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Bitrate / 8);
        Output->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
    }

    hr = Encoder->SetOutputType(0, Output.Get(), 0);
    if (FAILED(hr))
        return hr;

    if (!IsInputSet)
    {
        hr = Encoder->SetInputType(0, Input.Get(), 0);
        if (FAILED(hr))
            return hr;
    }

    AdMakePcm(Samples, Rate, Channels, Rate * 2);
    AdSplitPcm(Samples, Rate, Channels, 1152, Pcm);
    hr = AdPump(Encoder.Get(), Pcm, Stream.Units);
    Output.Reset();
    Encoder->GetOutputCurrentType(0, &Output);
    Stream.Type = Output;
    Stream.Rate = Rate;
    Stream.Channels = Channels;
    return hr;
}

static
VOID
AdReportValue(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Api;
    } Apis[] =
    {
        { "AVDecAudioDualMono", &CODECAPI_AVDecAudioDualMono },
        { "AVDecAudioDualMonoReproMode", &CODECAPI_AVDecAudioDualMonoReproMode },
        { "AVDecCommonMeanBitRate", &CODECAPI_AVDecCommonMeanBitRate },
        { "AVDecCommonInputFormat", &CODECAPI_AVDecCommonInputFormat },
        { "AVDecCommonOutputFormat", &CODECAPI_AVDecCommonOutputFormat },
        { "AVDecAACDownmixMode", &CODECAPI_AVDecAACDownmixMode },
        { "AVDecHEAACDynamicRangeControl", &CODECAPI_AVDecHEAACDynamicRangeControl },
        { "AVAudioChannelCount", &CODECAPI_AVAudioChannelCount },
        { "AVAudioChannelConfig", &CODECAPI_AVAudioChannelConfig },
        { "AVAudioSampleRate", &CODECAPI_AVAudioSampleRate },
        { "AVLowLatencyMode", &CODECAPI_AVLowLatencyMode },
    };
    ComPtr<ICodecAPI> Codec;
    CHAR Name[160];
    HRESULT hr;

    hr = Transform->QueryInterface(IID_PPV_ARGS(&Codec));
    sprintf_s(Name, "%s.codecapi", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return;

    for (const auto& Each : Apis)
    {
        VARIANT Value;

        VariantInit(&Value);
        hr = Codec->GetValue(Each.Api, &Value);
        sprintf_s(Name, "%s.codecapi.%s", Key, Each.Name);
        McReport(Name, "supported=%s modifiable=%s get=%s vt=%u %llu", McHr(Codec->IsSupported(Each.Api)).c_str(),
                 McHr(Codec->IsModifiable(Each.Api)).c_str(), McHr(hr).c_str(), Value.vt,
                 Value.vt == VT_UI4 ? (ULONGLONG)Value.ulVal : Value.ullVal);
        VariantClear(&Value);
    }
}

static
HRESULT
AdCreateDecoder(
    _In_ BOOLEAN UseSystem,
    _In_ REFCLSID Clsid,
    _COM_Outptr_ IMFTransform** Decoder)
{
    if (UseSystem)
        return McCreateSystemObject(L"msauddecmft.dll", Clsid, IID_PPV_ARGS(Decoder));

    return McCreateObject(L"msauddecmft.dll", Clsid, IID_PPV_ARGS(Decoder));
}

/* Converts any decoded output to floats for comparison */
static
VOID
AdAppendPcm(
    _In_ const std::vector<UINT8>& Data,
    _In_ BOOLEAN IsFloat,
    _In_ UINT32 Bits,
    _Inout_ std::vector<float>& Samples)
{
    SIZE_T Index;

    if (IsFloat)
    {
        for (Index = 0; Index + 4 <= Data.size(); Index += 4)
        {
            float Value;

            memcpy(&Value, Data.data() + Index, sizeof(Value));
            Samples.push_back(Value);
        }
        return;
    }

    if (Bits == 16)
    {
        for (Index = 0; Index + 2 <= Data.size(); Index += 2)
            Samples.push_back((INT16)(Data[Index] | (Data[Index + 1] << 8)) / 32768.0f);
        return;
    }

    if (Bits == 24)
    {
        for (Index = 0; Index + 3 <= Data.size(); Index += 3)
        {
            INT32 Value = (INT32)((Data[Index] << 8) | (Data[Index + 1] << 16) | ((UINT32)Data[Index + 2] << 24)) >> 8;

            Samples.push_back(Value / 8388608.0f);
        }
        return;
    }

    for (Index = 0; Index + 4 <= Data.size(); Index += 4)
    {
        INT32 Value;

        memcpy(&Value, Data.data() + Index, sizeof(Value));
        Samples.push_back(Value / 2147483648.0f);
    }
}

struct AdDecodeOptions
{
    BOOLEAN Report = TRUE;
    BOOLEAN UseSystem = FALSE;
    BOOLEAN OutputPcm = FALSE;
    BOOLEAN Flush = FALSE;
    BOOLEAN Discontinuity = FALSE;
    BOOLEAN NoTimestamps = FALSE;
    BOOLEAN DoubleInput = FALSE;
    BOOLEAN Merge = FALSE;
    INT SplitBytes = 0;
};

static
ULONG
AdDecode(
    _In_z_ PCSTR Key,
    _In_ REFCLSID Clsid,
    _In_ const AdStream& Stream,
    _In_ const AdDecodeOptions& Options,
    _Out_ AdDecoded& Result)
{
    ComPtr<IMFTransform> Decoder;
    ComPtr<IMFMediaType> Output;
    CHAR Name[160];
    std::vector<McUnit> Feed;
    BOOLEAN IsFloat = TRUE;
    UINT32 Bits = 32;
    ULONG Outputs = 0;
    LONGLONG LastEnd = -1;
    LONGLONG Gaps = 0;
    SIZE_T Index;
    HRESULT hr;

    Result.Samples.clear();
    hr = AdCreateDecoder(Options.UseSystem, Clsid, &Decoder);
    if (FAILED(hr))
    {
        if (Options.Report)
        {
            sprintf_s(Name, "%s.create", Key);
            McReport(Name, "%s", McHr(hr).c_str());
        }
        return 1;
    }

    hr = Decoder->SetInputType(0, Stream.Type.Get(), 0);
    if (Options.Report)
    {
        sprintf_s(Name, "%s.set_input", Key);
        McReport(Name, "%s", McHr(hr).c_str());
    }
    if (FAILED(hr))
        return 1;

    if (Options.Report)
    {
        ComPtr<IMFMediaType> Current;

        hr = Decoder->GetInputCurrentType(0, &Current);
        sprintf_s(Name, "%s.input_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
        sprintf_s(Name, "%s.output_types", Key);
        McListOutputTypes(Name, Decoder.Get());
        sprintf_s(Name, "%s.typed", Key);
        McReportStreamInfo(Name, Decoder.Get());
    }

    for (DWORD TypeIndex = 0;; TypeIndex++)
    {
        ComPtr<IMFMediaType> Offered;
        GUID Subtype = {};

        hr = Decoder->GetOutputAvailableType(0, TypeIndex, &Offered);
        if (FAILED(hr))
            break;
        Offered->GetGUID(MF_MT_SUBTYPE, &Subtype);
        if ((Subtype == MFAudioFormat_PCM) == (Options.OutputPcm != FALSE))
        {
            Output = Offered;
            break;
        }
    }

    if (Output == nullptr)
        return 1;

    hr = Decoder->SetOutputType(0, Output.Get(), 0);
    if (Options.Report)
    {
        ComPtr<IMFMediaType> Current;

        sprintf_s(Name, "%s.set_output", Key);
        McReport(Name, "%s", McHr(hr).c_str());
        hr = Decoder->GetOutputCurrentType(0, &Current);
        sprintf_s(Name, "%s.output_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
        sprintf_s(Name, "%s.ready", Key);
        McReportStreamInfo(Name, Decoder.Get());
    }

    {
        GUID Subtype = {};

        Output->GetGUID(MF_MT_SUBTYPE, &Subtype);
        IsFloat = Subtype == MFAudioFormat_Float;
        Output->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &Bits);
        Output->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Result.Channels);
        Output->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Result.Rate);
    }

    /* Optionally merges pairs of units or splits them at a fixed size */
    if (Options.Merge)
    {
        for (Index = 0; Index < Stream.Units.size(); Index += 2)
        {
            McUnit Unit = Stream.Units[Index];

            if (Index + 1 < Stream.Units.size())
            {
                Unit.Data.insert(Unit.Data.end(), Stream.Units[Index + 1].Data.begin(), Stream.Units[Index + 1].Data.end());
                Unit.Duration += Stream.Units[Index + 1].Duration;
            }
            Feed.push_back(std::move(Unit));
        }
    }
    else if (Options.SplitBytes > 0)
    {
        std::vector<UINT8> All;
        SIZE_T Offset;

        for (const McUnit& Unit : Stream.Units)
            All.insert(All.end(), Unit.Data.begin(), Unit.Data.end());
        for (Offset = 0; Offset < All.size(); Offset += Options.SplitBytes)
        {
            McUnit Unit = {};

            Unit.Data.assign(All.begin() + Offset, All.begin() + std::min(All.size(), Offset + Options.SplitBytes));
            Unit.Time = Offset == 0 ? 0 : -1;
            Unit.Duration = 0;
            Feed.push_back(std::move(Unit));
        }
    }
    else
    {
        Feed = Stream.Units;
    }

    if (Options.Report)
    {
        sprintf_s(Name, "%s.begin", Key);
        McReport(Name, "%s %s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)).c_str(),
                 McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)).c_str());
    }

    for (Index = 0; Index <= Feed.size(); Index++)
    {
        if (Index < Feed.size())
        {
            ComPtr<IMFSample> Sample;
            LONGLONG Time = Options.NoTimestamps ? -1 : Feed[Index].Time;

            if (Options.Flush && Index == Feed.size() / 2)
            {
                hr = Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
                if (Options.Report)
                {
                    sprintf_s(Name, "%s.flush", Key);
                    McReport(Name, "%s at=%zu", McHr(hr).c_str(), Index);
                }
            }

            McMakeMemorySample(Feed[Index].Data.data(), (DWORD)Feed[Index].Data.size(), Time,
                               Options.NoTimestamps ? 0 : Feed[Index].Duration, &Sample);
            if (Options.Discontinuity && Index == Feed.size() / 2)
                Sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);

            hr = Decoder->ProcessInput(0, Sample.Get(), 0);
            if (Options.Report && (FAILED(hr) || Index < 2 || McConfig.Verbose))
            {
                sprintf_s(Name, "%s.process_input.%zu", Key, Index);
                McReport(Name, "%s", McHr(hr).c_str());
            }

            if (Options.DoubleInput && Index == 0)
            {
                DWORD Flags = 0;

                Decoder->GetInputStatus(0, &Flags);
                sprintf_s(Name, "%s.input_status_pending", Key);
                McReport(Name, "0x%lx", Flags);
                Flags = 0;
                Decoder->GetOutputStatus(&Flags);
                sprintf_s(Name, "%s.output_status_pending", Key);
                McReport(Name, "0x%lx", Flags);
                hr = Decoder->ProcessInput(0, Sample.Get(), 0);
                sprintf_s(Name, "%s.process_input_again", Key);
                McReport(Name, "%s", McHr(hr).c_str());
            }

            if (FAILED(hr) && hr != MF_E_NOTACCEPTING)
                return 1;
        }
        else
        {
            hr = Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            if (Options.Report)
            {
                sprintf_s(Name, "%s.drain", Key);
                McReport(Name, "%s %s", McHr(hr).c_str(), McHr(Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
            }
            else
            {
                Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
            }
        }

        for (;;)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Buffer = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            std::vector<UINT8> Data;
            LONGLONG Time = -1;
            LONGLONG Duration = -1;
            DWORD Status = 0;

            Decoder->GetOutputStreamInfo(0, &Info);
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, 4096), &Memory);
            Sample->AddBuffer(Memory.Get());
            Buffer.pSample = Sample.Get();

            hr = Decoder->ProcessOutput(0, 1, &Buffer, &Status);
            if (Buffer.pEvents != nullptr)
                Buffer.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                break;

            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                ComPtr<IMFMediaType> Changed;

                if (Options.Report)
                {
                    sprintf_s(Name, "%s.stream_change", Key);
                    McReport(Name, "at=%zu status=0x%lx", Index, Buffer.dwStatus);
                }
                if (FAILED(Decoder->GetOutputAvailableType(0, 0, &Changed)) || FAILED(Decoder->SetOutputType(0, Changed.Get(), 0)))
                    return 1;
                continue;
            }

            if (FAILED(hr))
            {
                if (Options.Report)
                {
                    sprintf_s(Name, "%s.process_output", Key);
                    McReport(Name, "%s at=%zu", McHr(hr).c_str(), Index);
                }
                return 1;
            }

            McReadSample(Sample.Get(), Data);
            Sample->GetSampleTime(&Time);
            Sample->GetSampleDuration(&Duration);

            if (Options.Report && (Outputs < 3 || McConfig.Verbose))
            {
                ComPtr<IMFAttributes> Attributes;
                DWORD Count = 0;

                Sample->GetBufferCount(&Count);
                Sample.As(&Attributes);
                sprintf_s(Name, "%s.output.%lu", Key, Outputs);
                McReport(Name, "status=0x%lx stream_status=0x%lx time=%lld duration=%lld bytes=%zu buffers=%lu %s", Status,
                         Buffer.dwStatus, Time, Duration, Data.size(), Count, McDescribeType(Attributes.Get()).c_str());
            }

            if (LastEnd >= 0 && Time >= 0 && llabs(Time - LastEnd) > 1)
                Gaps++;
            if (Time >= 0 && Duration >= 0)
                LastEnd = Time + Duration;

            AdAppendPcm(Data, IsFloat, Bits, Result.Samples);
            Outputs++;
        }
    }

    if (Options.Report)
    {
        sprintf_s(Name, "%s.outputs", Key);
        McReport(Name, "count=%lu samples=%zu last_end=%lld time_gaps=%lld", Outputs, Result.Samples.size(), LastEnd, Gaps);
        sprintf_s(Name, "%s.end_streaming", Key);
        McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0)).c_str());
    }

    return 0;
}

/* Signal to noise ratio of Test against Reference, at the best alignment of up to a frame */
static
double
AdSnr(
    _In_ const std::vector<float>& Reference,
    _In_ const std::vector<float>& Test,
    _In_ UINT32 Channels,
    _Out_ INT* Shift)
{
    double Best = -100;
    INT Offset;

    *Shift = 0;
    for (Offset = -2048; Offset <= 2048; Offset++)
    {
        double Signal = 0;
        double Noise = 0;
        SIZE_T Index;
        SIZE_T Start = (SIZE_T)std::max(0, Offset) * Channels;
        SIZE_T Other = (SIZE_T)std::max(0, -Offset) * Channels;
        SIZE_T Count;
        double Snr;

        if (Start >= Reference.size() || Other >= Test.size())
            continue;
        Count = std::min(Reference.size() - Start, Test.size() - Other);
        if (Count < Channels * 1024)
            continue;

        for (Index = 0; Index < Count; Index += 7)
        {
            double Delta = (double)Reference[Start + Index] - (double)Test[Other + Index];

            Signal += (double)Reference[Start + Index] * Reference[Start + Index];
            Noise += Delta * Delta;
        }

        Snr = Noise == 0 ? 200.0 : 10.0 * log10(Signal / Noise);
        if (Snr > Best)
        {
            Best = Snr;
            *Shift = Offset;
        }

        /* Exact alignment is the usual case and is found first when nothing is shifted */
        if (Offset == 0 && Snr > 60)
            break;
        if (Offset == -2048)
            Offset = -1;
    }

    return Best;
}

/* SetInputType and SetOutputType acceptance with partial and odd types */
static
VOID
AdCheckTypes(
    _In_z_ PCSTR Key,
    _In_ REFCLSID Clsid,
    _In_ const AdStream& Stream)
{
    struct
    {
        PCSTR Name;
        INT Change;
    } Cases[] =
    {
        { "full", 0 },
        { "major_subtype", 1 },
        { "no_user_data", 2 },
        { "no_rate", 3 },
        { "no_channels", 4 },
        { "rate_12345", 5 },
        { "channels_7", 6 },
        { "channels_8", 7 },
        { "mp3_subtype", 8 },
        { "mpeg_subtype", 9 },
        { "bits_0", 10 },
        { "payload_2", 11 },
        { "short_user_data", 12 },
        { "adts_subtype", 13 },
        { "raw_subtype", 14 },
        { "profile_0x29", 15 },
        { "profile_0x2c", 16 },
        { "profile_0x50", 17 },
        { "video_major", 18 },
        { "channels_3", 19 },
        { "channels_1", 20 },
        { "channels_4", 21 },
        { "channels_5", 22 },
        { "channels_6", 23 },
    };
    CHAR Name[160];
    HRESULT hr;

    for (const auto& Case : Cases)
    {
        ComPtr<IMFTransform> Decoder;
        ComPtr<IMFMediaType> Type;
        ComPtr<IMFMediaType> Current;

        if (FAILED(AdCreateDecoder(FALSE, Clsid, &Decoder)))
            return;

        MFCreateMediaType(&Type);
        if (Case.Change == 1)
        {
            GUID Subtype = {};

            Stream.Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
            Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            Type->SetGUID(MF_MT_SUBTYPE, Subtype);
        }
        else
        {
            Stream.Type->CopyAllItems(Type.Get());
        }

        switch (Case.Change)
        {
            case 2: Type->DeleteItem(MF_MT_USER_DATA); break;
            case 3: Type->DeleteItem(MF_MT_AUDIO_SAMPLES_PER_SECOND); break;
            case 4: Type->DeleteItem(MF_MT_AUDIO_NUM_CHANNELS); break;
            case 5: Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 12345); break;
            case 6: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 7); break;
            case 7: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 8); break;
            case 8: Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3); break;
            case 9: Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MPEG); break;
            case 10: Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 0); break;
            case 11: Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 2); break;
            case 12:
            {
                UINT8 Short[2] = { 0, 0 };

                Type->SetBlob(MF_MT_USER_DATA, Short, sizeof(Short));
                break;
            }
            case 13: Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_ADTS); break;
            case 14: Type->SetGUID(MF_MT_SUBTYPE, AdRawAac1); break;
            case 15: Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29); break;
            case 16: Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x2C); break;
            case 17: Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x50); break;
            case 18: Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); break;
            case 19: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 3); break;
            case 20: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1); break;
            case 21: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 4); break;
            case 22: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 5); break;
            case 23: Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 6); break;
        }

        hr = Decoder->SetInputType(0, Type.Get(), 0);
        sprintf_s(Name, "%s.types.%s", Key, Case.Name);
        McReport(Name, "%s", McHr(hr).c_str());
        if (SUCCEEDED(hr) && Case.Change != 0)
        {
            sprintf_s(Name, "%s.types.%s.outputs", Key, Case.Name);
            McListOutputTypes(Name, Decoder.Get());
        }
    }

    /* Output type acceptance once the input is set */
    {
        static const struct
        {
            PCSTR Name;
            INT Change;
        } Outputs[] =
        {
            { "offered0", 0 },
            { "offered1", 1 },
            { "pcm24", 2 },
            { "pcm32", 3 },
            { "float_rate_half", 4 },
            { "float_mono", 5 },
            { "pcm8", 6 },
            { "float_no_block", 7 },
            { "float_bare", 8 },
            { "float_6ch", 9 },
            { "pcm16_mask", 10 },
        };
        ComPtr<IMFTransform> Decoder;
        ComPtr<IMFMediaType> Offered;
        UINT32 Rate = 0;
        UINT32 Channels = 0;

        if (FAILED(AdCreateDecoder(FALSE, Clsid, &Decoder)) || FAILED(Decoder->SetInputType(0, Stream.Type.Get(), 0)))
            return;
        if (FAILED(Decoder->GetOutputAvailableType(0, 0, &Offered)))
            return;
        Offered->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate);
        Offered->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels);

        for (const auto& Case : Outputs)
        {
            ComPtr<IMFMediaType> Type;
            ComPtr<IMFMediaType> Current;

            if (Case.Change == 1)
            {
                if (FAILED(Decoder->GetOutputAvailableType(0, 1, &Type)))
                    continue;
            }
            else if (Case.Change == 8)
            {
                MFCreateMediaType(&Type);
                Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            }
            else
            {
                MFCreateMediaType(&Type);
                Offered->CopyAllItems(Type.Get());
            }

            switch (Case.Change)
            {
                case 2:
                case 3:
                case 6:
                {
                    UINT32 Bits = Case.Change == 2 ? 24 : (Case.Change == 3 ? 32 : 8);

                    Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                    Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Bits);
                    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Channels * Bits / 8);
                    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * Channels * Bits / 8);
                    break;
                }
                case 4: Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate / 2); break;
                case 5:
                    Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
                    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
                    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * 4);
                    break;
                case 7: Type->DeleteItem(MF_MT_AUDIO_BLOCK_ALIGNMENT); break;
                case 9:
                    Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 6);
                    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 24);
                    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * 24);
                    break;
                case 10:
                    Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                    Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                    Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Channels * 2);
                    Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * Channels * 2);
                    Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, 3);
                    break;
            }

            hr = Decoder->SetOutputType(0, Type.Get(), MFT_SET_TYPE_TEST_ONLY);
            sprintf_s(Name, "%s.output_types.%s", Key, Case.Name);
            McReport(Name, "%s", McHr(hr).c_str());
        }

        {
            ComPtr<IMFMediaType> Current;

            Decoder->SetOutputType(0, Offered.Get(), 0);
            hr = Decoder->GetOutputCurrentType(0, &Current);
            sprintf_s(Name, "%s.output_types.current", Key);
            McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
            hr = Decoder->SetInputType(0, Stream.Type.Get(), 0);
            sprintf_s(Name, "%s.output_types.reset_input", Key);
            Current.Reset();
            McReport(Name, "%s current_output=%s", McHr(hr).c_str(), McHr(Decoder->GetOutputCurrentType(0, &Current)).c_str());
            hr = Decoder->SetOutputType(0, nullptr, 0);
            Current.Reset();
            sprintf_s(Name, "%s.output_types.clear", Key);
            McReport(Name, "%s current_output=%s", McHr(hr).c_str(), McHr(Decoder->GetOutputCurrentType(0, &Current)).c_str());
            hr = Decoder->SetInputType(0, nullptr, 0);
            Current.Reset();
            sprintf_s(Name, "%s.output_types.clear_input", Key);
            McReport(Name, "%s current_input=%s", McHr(hr).c_str(), McHr(Decoder->GetInputCurrentType(0, &Current)).c_str());
        }
    }
}

static
ULONG
AdRunStream(
    _In_ REFCLSID Clsid,
    _In_ const AdStream& Stream)
{
    AdDecodeOptions Options;
    AdDecoded Reference;
    AdDecoded Decoded;
    CHAR Key[160];
    ULONG Failures = 0;
    UINT32 Bytes = 0;
    INT Shift = 0;

    for (const McUnit& Unit : Stream.Units)
        Bytes += (UINT32)Unit.Data.size();

    sprintf_s(Key, "%s.stream", Stream.Name.c_str());
    McReport(Key, "units=%zu bytes=%u first=%lld/%lld %s", Stream.Units.size(), Bytes, Stream.Units.empty() ? -1 : Stream.Units[0].Time,
             Stream.Units.empty() ? -1 : Stream.Units[0].Duration, McDescribeType(Stream.Type.Get()).c_str());

    if (McConfig.Verbose)
    {
        SIZE_T Index;

        for (Index = 0; Index < Stream.Units.size(); Index++)
        {
            sprintf_s(Key, "%s.unit.%zu", Stream.Name.c_str(), Index);
            McReport(Key, "bytes=%zu time=%lld", Stream.Units[Index].Data.size(), Stream.Units[Index].Time);
        }
    }

    sprintf_s(Key, "%s", Stream.Name.c_str());
    AdCheckTypes(Key, Clsid, Stream);

    {
        ComPtr<IMFTransform> Decoder;

        if (SUCCEEDED(AdCreateDecoder(FALSE, Clsid, &Decoder)))
        {
            Decoder->SetInputType(0, Stream.Type.Get(), 0);
            AdReportValue(Key, Decoder.Get());
        }
    }

    sprintf_s(Key, "%s.float", Stream.Name.c_str());
    Failures += AdDecode(Key, Clsid, Stream, Options, Decoded);

    /* The system decoder is the reference whichever copy is under test */
    Options.Report = FALSE;
    Options.UseSystem = TRUE;
    if (AdDecode(Key, Clsid, Stream, Options, Reference) == 0 && !Decoded.Samples.empty())
    {
        double Snr = AdSnr(Reference.Samples, Decoded.Samples, std::max<UINT32>(Decoded.Channels, 1), &Shift);

        SIZE_T Whole = 0;

        /* Counts the reference samples that sit exactly on the 16 bit grid */
        for (float Value : Reference.Samples)
        {
            if (Value * 32768.0f == floorf(Value * 32768.0f))
                Whole++;
        }
        sprintf_s(Key, "%s.float.system_on_16bit_grid", Stream.Name.c_str());
        McReport(Key, "%zu/%zu", Whole, Reference.Samples.size());

        sprintf_s(Key, "%s.float.vs_system", Stream.Name.c_str());
        McReport(Key, "samples=%zu/%zu snr=%s shift=%d", Decoded.Samples.size(), Reference.Samples.size(),
                 Snr > 90 ? ">90" : std::to_string((int)Snr).c_str(), Shift);
    }

    Options = AdDecodeOptions();
    Options.OutputPcm = TRUE;
    sprintf_s(Key, "%s.pcm", Stream.Name.c_str());
    Failures += AdDecode(Key, Clsid, Stream, Options, Decoded);
    {
        UINT32 Hash = 0;
        std::vector<INT16> Quantized;

        for (float Value : Decoded.Samples)
            Quantized.push_back((INT16)std::clamp(Value * 32768.0f, -32768.0f, 32767.0f));
        Hash = McCrc32(Quantized.data(), Quantized.size() * sizeof(INT16));
        sprintf_s(Key, "%s.pcm.crc", Stream.Name.c_str());
        McReport(Key, "%08X", Hash);
    }

    Options = AdDecodeOptions();
    Options.Flush = TRUE;
    Options.Discontinuity = TRUE;
    sprintf_s(Key, "%s.flush", Stream.Name.c_str());
    Failures += AdDecode(Key, Clsid, Stream, Options, Decoded);

    Options = AdDecodeOptions();
    Options.NoTimestamps = TRUE;
    Options.DoubleInput = TRUE;
    sprintf_s(Key, "%s.notime", Stream.Name.c_str());
    Failures += AdDecode(Key, Clsid, Stream, Options, Decoded);

    Options = AdDecodeOptions();
    Options.Merge = TRUE;
    sprintf_s(Key, "%s.merged", Stream.Name.c_str());
    Failures += AdDecode(Key, Clsid, Stream, Options, Decoded);

    Options = AdDecodeOptions();
    Options.SplitBytes = 100;
    sprintf_s(Key, "%s.split", Stream.Name.c_str());
    AdDecode(Key, Clsid, Stream, Options, Decoded);

    return Failures;
}

/* The AAC remuxer turns ADTS into raw access units */
static
VOID
AdRunRemux(
    _In_ const AdStream& Stream)
{
    ComPtr<IMFTransform> Remux;
    ComPtr<IMFMediaType> Output;
    std::vector<UINT8> All;
    std::string Key = Stream.Name + ".remux";
    CHAR Name[160];
    ULONG Outputs = 0;
    SIZE_T Index;
    HRESULT hr;

    hr = McCreateObject(L"msauddecmft.dll", AdClsidAacRemux, IID_PPV_ARGS(&Remux));
    McReport((Key + ".create").c_str(), "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return;

    hr = Remux->SetInputType(0, Stream.Type.Get(), 0);
    McReport((Key + ".set_input").c_str(), "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return;

    McListOutputTypes((Key + ".output_types").c_str(), Remux.Get());
    if (FAILED(Remux->GetOutputAvailableType(0, 0, &Output)))
        return;

    hr = Remux->SetOutputType(0, Output.Get(), 0);
    McReport((Key + ".set_output").c_str(), "%s", McHr(hr).c_str());
    Output.Reset();
    hr = Remux->GetOutputCurrentType(0, &Output);
    McReport((Key + ".output_current").c_str(), "%s %s", McHr(hr).c_str(), McDescribeType(Output.Get()).c_str());
    McReportStreamInfo(Key.c_str(), Remux.Get());

    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    for (Index = 0; Index <= Stream.Units.size(); Index++)
    {
        if (Index < Stream.Units.size())
        {
            ComPtr<IMFSample> Sample;

            McMakeMemorySample(Stream.Units[Index].Data.data(), (DWORD)Stream.Units[Index].Data.size(), Stream.Units[Index].Time,
                               Stream.Units[Index].Duration, &Sample);
            hr = Remux->ProcessInput(0, Sample.Get(), 0);
            if (FAILED(hr))
            {
                sprintf_s(Name, "%s.process_input.%zu", Key.c_str(), Index);
                McReport(Name, "%s", McHr(hr).c_str());
                return;
            }
        }
        else
        {
            Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            Remux->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        }

        for (;;)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Buffer = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            ComPtr<IMFAttributes> Attributes;
            std::vector<UINT8> Data;
            LONGLONG Time = -1;
            LONGLONG Duration = -1;
            DWORD Status = 0;

            Remux->GetOutputStreamInfo(0, &Info);
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, 65536), &Memory);
            Sample->AddBuffer(Memory.Get());
            Buffer.pSample = Sample.Get();
            hr = Remux->ProcessOutput(0, 1, &Buffer, &Status);
            if (Buffer.pEvents != nullptr)
                Buffer.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                break;
            if (FAILED(hr))
            {
                sprintf_s(Name, "%s.process_output", Key.c_str());
                McReport(Name, "%s at=%zu", McHr(hr).c_str(), Index);
                return;
            }

            McReadSample(Sample.Get(), Data);
            Sample->GetSampleTime(&Time);
            Sample->GetSampleDuration(&Duration);
            if (Outputs < 3)
            {
                Sample.As(&Attributes);
                sprintf_s(Name, "%s.output.%lu", Key.c_str(), Outputs);
                McReport(Name, "at=%zu stream_status=0x%lx time=%lld duration=%lld bytes=%zu %s", Index, Buffer.dwStatus, Time, Duration,
                         Data.size(), McDescribeType(Attributes.Get()).c_str());
            }
            All.insert(All.end(), Data.begin(), Data.end());
            Outputs++;
        }
    }

    sprintf_s(Name, "%s.outputs", Key.c_str());
    McReport(Name, "count=%lu bytes=%zu crc=%08X", Outputs, All.size(), McCrc32(All.data(), All.size()));
    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
}

/* Appends Count bits of Value, most significant first */
static
VOID
AdPutBits(
    _Inout_ std::vector<UINT8>& Data,
    _Inout_ SIZE_T* Position,
    _In_ UINT32 Value,
    _In_ UINT32 Count)
{
    while (Count-- > 0)
    {
        if ((*Position >> 3) >= Data.size())
            Data.push_back(0);
        if ((Value >> Count) & 1)
            Data[*Position >> 3] |= (UINT8)(0x80 >> (*Position & 7));
        (*Position)++;
    }
}

/* Wraps each raw access unit in a LOAS frame that repeats the StreamMuxConfig */
static
HRESULT
AdMakeLoas(
    _In_ const AdStream& Raw,
    _Out_ AdStream& Loas)
{
    std::vector<UINT8> UserData;
    UINT32 Size = 0;
    SIZE_T Bit;
    HRESULT hr;

    if (FAILED(Raw.Type->GetBlobSize(MF_MT_USER_DATA, &Size)) || Size < 14)
        return E_FAIL;

    UserData.resize(Size);
    Raw.Type->GetBlob(MF_MT_USER_DATA, UserData.data(), Size, nullptr);

    Loas.Name = "aac_loas_44k_2ch";
    Loas.Rate = Raw.Rate;
    Loas.Channels = Raw.Channels;
    hr = MFCreateMediaType(&Loas.Type);
    if (FAILED(hr))
        return hr;

    Raw.Type->CopyAllItems(Loas.Type.Get());
    Loas.Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 3);
    UserData[0] = 3;
    Loas.Type->SetBlob(MF_MT_USER_DATA, UserData.data(), Size);

    for (const McUnit& Unit : Raw.Units)
    {
        std::vector<UINT8> Element;
        McUnit Frame = Unit;
        SIZE_T Index;
        SIZE_T Left;

        /* AudioMuxElement with its StreamMuxConfig, one program, one layer, frame length type 0 */
        Bit = 0;
        AdPutBits(Element, &Bit, 0, 1);
        AdPutBits(Element, &Bit, 0, 1);
        AdPutBits(Element, &Bit, 1, 1);
        AdPutBits(Element, &Bit, 0, 6);
        AdPutBits(Element, &Bit, 0, 4);
        AdPutBits(Element, &Bit, 0, 3);
        for (Index = 12; Index < Size; Index++)
            AdPutBits(Element, &Bit, UserData[Index], 8);
        AdPutBits(Element, &Bit, 0, 3);
        AdPutBits(Element, &Bit, 0xff, 8);
        AdPutBits(Element, &Bit, 0, 1);
        AdPutBits(Element, &Bit, 0, 1);

        for (Left = Unit.Data.size(); Left >= 255; Left -= 255)
            AdPutBits(Element, &Bit, 255, 8);
        AdPutBits(Element, &Bit, (UINT32)Left, 8);
        for (UINT8 Byte : Unit.Data)
            AdPutBits(Element, &Bit, Byte, 8);

        Frame.Data.clear();
        Bit = 0;
        AdPutBits(Frame.Data, &Bit, 0x2b7, 11);
        AdPutBits(Frame.Data, &Bit, (UINT32)Element.size(), 13);
        Frame.Data.insert(Frame.Data.end(), Element.begin(), Element.end());
        Loas.Units.push_back(std::move(Frame));
    }

    return S_OK;
}

ULONG
McRunAudioDecoderSuite(VOID)
{
    ULONG Failures = 0;
    HRESULT hr;

    {
        static const struct
        {
            PCSTR Name;
            UINT32 Rate;
            UINT32 Channels;
            UINT32 Payload;
            UINT32 Bitrate;
        } Aac[] =
        {
            { "aac_raw_44k_2ch", 44100, 2, 0, 128000 },
            { "aac_adts_48k_2ch", 48000, 2, 1, 160000 },
            { "aac_raw_44k_1ch", 44100, 1, 0, 96000 },
            { "aac_raw_48k_6ch", 48000, 6, 0, 192000 },
        };

        for (const auto& Each : Aac)
        {
            AdStream Stream;

            hr = AdEncodeAac(Each.Rate, Each.Channels, Each.Payload, Each.Bitrate, Stream);
            Stream.Name = Each.Name;
            McReport((Stream.Name + ".encode").c_str(), "%s", McHr(hr).c_str());
            if (FAILED(hr))
                continue;
            Failures += AdRunStream(CLSID_MSAACDecMFT, Stream);
            if (Each.Payload == 1)
                AdRunRemux(Stream);

            /* The raw stereo stream also goes through LOAS framing */
            if (Each.Payload == 0 && Each.Channels == 2)
            {
                AdStream Loas;

                if (SUCCEEDED(AdMakeLoas(Stream, Loas)))
                    Failures += AdRunStream(CLSID_MSAACDecMFT, Loas);
            }
        }
    }

    {
        static const struct
        {
            PCSTR Name;
            const CLSID* Clsid;
            PCWSTR Dll;
            const GUID* Subtype;
            UINT32 Rate;
            UINT32 Channels;
            UINT32 Bitrate;
        } Mpeg[] =
        {
            { "mp3_44k_2ch", &AdClsidMp3Encoder, L"mfcore.dll", &MFAudioFormat_MP3, 44100, 2, 128000 },
            { "mp3_22k_1ch", &AdClsidMp3Encoder, L"mfcore.dll", &MFAudioFormat_MP3, 22050, 1, 64000 },
            { "mp2_48k_2ch", &AdClsidMpeg2AudioEncoder, L"msmpeg2enc.dll", &MFAudioFormat_MPEG, 48000, 2, 192000 },
            { "mp2_44k_2ch", &AdClsidMpeg2AudioEncoder, L"msmpeg2enc.dll", &MFAudioFormat_MPEG, 44100, 2, 256000 },
            { "mp2_48k_1ch", &AdClsidMpeg2AudioEncoder, L"msmpeg2enc.dll", &MFAudioFormat_MPEG, 48000, 1, 48000 },
            { "mp2_32k_2ch", &AdClsidMpeg2AudioEncoder, L"msmpeg2enc.dll", &MFAudioFormat_MPEG, 32000, 2, 64000 },
            { "mp2_24k_2ch", &AdClsidMpeg2AudioEncoder, L"msmpeg2enc.dll", &MFAudioFormat_MPEG, 24000, 2, 96000 },
        };

        for (const auto& Each : Mpeg)
        {
            AdStream Stream;

            hr = AdEncodeMpeg(*Each.Clsid, Each.Dll, *Each.Subtype, Each.Rate, Each.Channels, Each.Bitrate, Stream);
            Stream.Name = Each.Name;
            McReport((Stream.Name + ".encode").c_str(), "%s", McHr(hr).c_str());
            if (FAILED(hr))
                continue;

            /* The MPEG decoder only takes the MPEG subtype, so MP3 is also tried under it */
            Failures += AdRunStream(AdClsidMpegAudioDecoder, Stream);
            if (*Each.Subtype == MFAudioFormat_MP3)
            {
                Stream.Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MPEG);
                Stream.Name += "_as_mpeg";
                Failures += AdRunStream(AdClsidMpegAudioDecoder, Stream);
            }
        }
    }

    return Failures;
}
