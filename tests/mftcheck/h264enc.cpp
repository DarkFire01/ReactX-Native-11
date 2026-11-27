/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     H.264 encoder transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Adapter scoped MFT enumeration needs Windows 10 RS1 */
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000002

#include "mftcheck.hpp"

#include <wmcodecdsp.h>

#include <algorithm>
#include <map>

struct McCodecApiName
{
    PCSTR Name;
    GUID Api;
};

/* Every property codecapi.h names; the encoder reports which it supports */
static const McCodecApiName McEncApis[] =
{
#include "codecapinames.inc"
};

struct McEncodeSetup
{
    UINT Width = 640;
    UINT Height = 480;
    UINT FrameRateNum = 30;
    UINT FrameRateDen = 1;
    UINT Frames = 30;
    GUID Input = MFVideoFormat_NV12;
    UINT32 Profile = eAVEncH264VProfile_Base;
    UINT32 Level = 0;
    UINT32 Bitrate = 1000000;
    INT RateControl = -1;
    INT Quality = -1;
    INT Qp = -1;
    INT GopSize = -1;
    INT BFrames = -1;
    BOOLEAN LowLatency = FALSE;
    BOOLEAN LowLatencyBool = FALSE;
    INT ForceKeyAt = -1;
    INT FlushAt = -1;
    INT BitrateChangeAt = -1;
    BOOLEAN Decode = TRUE;
    BOOLEAN DumpTypes = FALSE;
};

struct McEncodedSample
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    LONGLONG Duration;
};

static
VOID
McPrintVariant(
    _Out_writes_(Size) PSTR Text,
    _In_ SIZE_T Size,
    _In_ const VARIANT& Value)
{
    switch (Value.vt)
    {
        case VT_EMPTY:
            sprintf_s(Text, Size, "empty");
            break;
        case VT_UI4:
            sprintf_s(Text, Size, "ui4:%lu", Value.ulVal);
            break;
        case VT_I4:
            sprintf_s(Text, Size, "i4:%ld", Value.lVal);
            break;
        case VT_UI8:
            sprintf_s(Text, Size, "ui8:%llu", Value.ullVal);
            break;
        case VT_I8:
            sprintf_s(Text, Size, "i8:%lld", Value.llVal);
            break;
        case VT_BOOL:
            sprintf_s(Text, Size, "bool:%d", Value.boolVal ? 1 : 0);
            break;
        case VT_R8:
            sprintf_s(Text, Size, "r8:%g", Value.dblVal);
            break;
        case VT_UI1:
            sprintf_s(Text, Size, "ui1:%u", Value.bVal);
            break;
        default:
            sprintf_s(Text, Size, "vt%u", Value.vt);
            break;
    }
}

/* Supported properties with their state; Stage separates the fresh and typed dumps */
static
VOID
McDumpCodecApi(
    _In_z_ PCSTR Stage,
    _In_ ICodecAPI* Codec)
{
    CHAR Name[160];
    CHAR Text[3][64];
    ULONG Supported = 0;

    for (const McCodecApiName& Each : McEncApis)
    {
        VARIANT Value;
        VARIANT Default;
        VARIANT Minimum;
        VARIANT Maximum;
        VARIANT Step;
        VARIANT* Values = nullptr;
        ULONG Count = 0;
        HRESULT Modifiable;
        HRESULT hr;

        if (Codec->IsSupported(&Each.Api) != S_OK)
            continue;

        Supported++;
        Modifiable = Codec->IsModifiable(&Each.Api);

        VariantInit(&Value);
        hr = Codec->GetValue(&Each.Api, &Value);
        McPrintVariant(Text[0], sizeof(Text[0]), Value);
        sprintf_s(Name, "%s.codecapi.%s", Stage, Each.Name);
        McReport(Name, "modifiable=%s get=%s %s", McHr(Modifiable).c_str(), McHr(hr).c_str(), Text[0]);
        VariantClear(&Value);

        VariantInit(&Default);
        hr = Codec->GetDefaultValue(&Each.Api, &Default);
        McPrintVariant(Text[0], sizeof(Text[0]), Default);
        sprintf_s(Name, "%s.codecapi.%s.default", Stage, Each.Name);
        McReport(Name, "%s %s", McHr(hr).c_str(), Text[0]);
        VariantClear(&Default);

        VariantInit(&Minimum);
        VariantInit(&Maximum);
        VariantInit(&Step);
        hr = Codec->GetParameterRange(&Each.Api, &Minimum, &Maximum, &Step);
        if (hr != E_NOTIMPL)
        {
            McPrintVariant(Text[0], sizeof(Text[0]), Minimum);
            McPrintVariant(Text[1], sizeof(Text[1]), Maximum);
            McPrintVariant(Text[2], sizeof(Text[2]), Step);
            sprintf_s(Name, "%s.codecapi.%s.range", Stage, Each.Name);
            McReport(Name, "%s %s %s %s", McHr(hr).c_str(), Text[0], Text[1], Text[2]);
        }
        VariantClear(&Minimum);
        VariantClear(&Maximum);
        VariantClear(&Step);

        hr = Codec->GetParameterValues(&Each.Api, &Values, &Count);
        if (hr != E_NOTIMPL)
        {
            std::string List;
            ULONG Index;

            for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
            {
                McPrintVariant(Text[0], sizeof(Text[0]), Values[Index]);
                List += " ";
                List += Text[0];
                VariantClear(&Values[Index]);
            }
            sprintf_s(Name, "%s.codecapi.%s.values", Stage, Each.Name);
            McReport(Name, "%s %lu%s", McHr(hr).c_str(), Count, List.c_str());
        }
        if (Values != nullptr)
            CoTaskMemFree(Values);
    }

    sprintf_s(Name, "%s.codecapi.supported", Stage);
    McReport(Name, "%lu", Supported);
}

static
HRESULT
McSetCodecValue(
    _In_ ICodecAPI* Codec,
    _In_ REFGUID Api,
    _In_ UINT32 Number)
{
    VARIANT Value;

    VariantInit(&Value);
    Value.vt = VT_UI4;
    Value.ulVal = Number;
    return Codec->SetValue(&Api, &Value);
}

static
HRESULT
McCreateEncoder(
    _COM_Outptr_ IMFTransform** Encoder)
{
    return McCreateObject(L"mfh264enc.dll", CLSID_CMSH264EncoderMFT, IID_PPV_ARGS(Encoder));
}

static
VOID
McMakeOutputType(
    _In_ const McEncodeSetup& Setup,
    _COM_Outptr_ IMFMediaType** Type)
{
    MFCreateMediaType(Type);
    (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    (*Type)->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    (*Type)->SetUINT32(MF_MT_AVG_BITRATE, Setup.Bitrate);
    MFSetAttributeSize(*Type, MF_MT_FRAME_SIZE, Setup.Width, Setup.Height);
    MFSetAttributeRatio(*Type, MF_MT_FRAME_RATE, Setup.FrameRateNum, Setup.FrameRateDen);
    MFSetAttributeRatio(*Type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    (*Type)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    (*Type)->SetUINT32(MF_MT_MPEG2_PROFILE, Setup.Profile);
    if (Setup.Level != 0)
        (*Type)->SetUINT32(MF_MT_MPEG2_LEVEL, Setup.Level);
}

static
VOID
McMakeInputType(
    _In_ const McEncodeSetup& Setup,
    _COM_Outptr_ IMFMediaType** Type)
{
    MFCreateMediaType(Type);
    (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    (*Type)->SetGUID(MF_MT_SUBTYPE, Setup.Input);
    MFSetAttributeSize(*Type, MF_MT_FRAME_SIZE, Setup.Width, Setup.Height);
    MFSetAttributeRatio(*Type, MF_MT_FRAME_RATE, Setup.FrameRateNum, Setup.FrameRateDen);
    (*Type)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
}

/* Converts the NV12 pattern into the input format under test */
static
VOID
McConvertPattern(
    _In_ const std::vector<UINT8>& Nv12,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ REFGUID Format,
    _Out_ std::vector<UINT8>& Out)
{
    const UINT8* Chroma = Nv12.data() + (SIZE_T)Width * Height;
    UINT Row;
    UINT Column;

    if (Format == MFVideoFormat_NV12)
    {
        Out = Nv12;
        return;
    }

    if (Format == MFVideoFormat_YUY2)
    {
        Out.resize((SIZE_T)Width * Height * 2);
        for (Row = 0; Row < Height; Row++)
        {
            for (Column = 0; Column < Width; Column += 2)
            {
                UINT8* Pixel = &Out[((SIZE_T)Row * Width + Column) * 2];
                const UINT8* Uv = Chroma + (SIZE_T)(Row / 2) * Width + Column;

                Pixel[0] = Nv12[(SIZE_T)Row * Width + Column];
                Pixel[1] = Uv[0];
                Pixel[2] = Nv12[(SIZE_T)Row * Width + Column + 1];
                Pixel[3] = Uv[1];
            }
        }
        return;
    }

    /* IYUV and YV12 differ only in the order of the chroma planes */
    Out.assign(Nv12.begin(), Nv12.begin() + (SIZE_T)Width * Height);
    Out.resize((SIZE_T)Width * Height * 3 / 2);
    {
        UINT8* First = Out.data() + (SIZE_T)Width * Height;
        UINT8* Second = First + (SIZE_T)(Width / 2) * (Height / 2);
        UINT8* U = (Format == MFVideoFormat_YV12) ? Second : First;
        UINT8* V = (Format == MFVideoFormat_YV12) ? First : Second;

        for (Row = 0; Row < Height / 2; Row++)
        {
            for (Column = 0; Column < Width / 2; Column++)
            {
                U[Row * (Width / 2) + Column] = Chroma[(SIZE_T)Row * Width + Column * 2];
                V[Row * (Width / 2) + Column] = Chroma[(SIZE_T)Row * Width + Column * 2 + 1];
            }
        }
    }
}

/* Reads ue(v) from an escaped NAL payload; enough for the first slice header fields */
static
UINT32
McReadUe(
    _In_ const std::vector<UINT8>& Bits,
    _Inout_ SIZE_T* Position)
{
    UINT Zeros = 0;
    UINT Count;
    UINT32 Value = 0;

    while (*Position < Bits.size() * 8 && ((Bits[*Position / 8] >> (7 - *Position % 8)) & 1) == 0)
    {
        Zeros++;
        (*Position)++;
    }

    (*Position)++;
    for (Count = 0; Count < Zeros && *Position < Bits.size() * 8; Count++)
    {
        Value = (Value << 1) | ((Bits[*Position / 8] >> (7 - *Position % 8)) & 1);
        (*Position)++;
    }

    return ((1u << Zeros) - 1) + Value;
}

/* NAL unit types, and the slice type of the first slice, of an Annex B sample */
static
std::string
McDescribeNals(
    _In_ const std::vector<UINT8>& Data)
{
    static const CHAR SliceLetters[] = "PBIpi";
    std::string Text;
    SIZE_T Index = 0;
    BOOLEAN SawSlice = FALSE;

    while (Index + 3 < Data.size())
    {
        if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
        {
            UINT8 Type = Data[Index + 3] & 0x1F;
            CHAR Number[24];

            sprintf_s(Number, "%s%u", Text.empty() ? "" : ",", Type);
            Text += Number;

            if ((Type == 1 || Type == 5) && !SawSlice)
            {
                std::vector<UINT8> Rbsp;
                SIZE_T Position = 0;
                SIZE_T Scan;
                UINT32 SliceType;

                for (Scan = Index + 4; Scan < Data.size() && Rbsp.size() < 16; Scan++)
                {
                    if (Rbsp.size() >= 2 && Rbsp[Rbsp.size() - 1] == 0 && Rbsp[Rbsp.size() - 2] == 0 && Data[Scan] == 3)
                        continue;
                    Rbsp.push_back(Data[Scan]);
                }

                McReadUe(Rbsp, &Position);
                SliceType = McReadUe(Rbsp, &Position) % 5;
                sprintf_s(Number, "(%c)", SliceLetters[SliceType]);
                Text += Number;
                SawSlice = TRUE;
            }
            Index += 3;
            continue;
        }
        Index++;
    }

    return Text;
}

static
VOID
McReportCurrentTypes(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Encoder)
{
    ComPtr<IMFMediaType> Type;
    CHAR Name[128];
    HRESULT hr;

    hr = Encoder->GetOutputCurrentType(0, &Type);
    sprintf_s(Name, "%s.output_current", Key);
    McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Type.Get()).c_str());
    Type.Reset();
    hr = Encoder->GetInputCurrentType(0, &Type);
    sprintf_s(Name, "%s.input_current", Key);
    McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Type.Get()).c_str());
}

/* Pulls everything the encoder has; returns S_OK once it asks for input */
static
HRESULT
McCollectEncoded(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Encoder,
    _In_ const McEncodeSetup& Setup,
    _Inout_ std::vector<McEncodedSample>& Samples)
{
    CHAR Name[128];
    HRESULT hr;

    for (;;)
    {
        MFT_OUTPUT_STREAM_INFO Info = {};
        MFT_OUTPUT_DATA_BUFFER Output = {};
        ComPtr<IMFMediaBuffer> Memory;
        ComPtr<IMFSample> Sample;
        McEncodedSample Encoded;
        ComPtr<IMFAttributes> Attributes;
        DWORD Status = 0;
        UINT Index = (UINT)Samples.size();

        Encoder->GetOutputStreamInfo(0, &Info);
        if ((Info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0)
        {
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, Setup.Width * Setup.Height * 3), &Memory);
            Sample->AddBuffer(Memory.Get());
            Output.pSample = Sample.Get();
        }

        hr = Encoder->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
        {
            sprintf_s(Name, "%s.output_events", Key);
            McReport(Name, "present at=%u", Index);
            Output.pEvents->Release();
        }

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_OK;

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            sprintf_s(Name, "%s.stream_change", Key);
            McReport(Name, "at=%u", Index);
            McReportCurrentTypes(Name, Encoder);
            continue;
        }

        if (FAILED(hr))
        {
            sprintf_s(Name, "%s.process_output", Key);
            McReport(Name, "%s at=%u", McHr(hr).c_str(), Index);
            return hr;
        }

        if (Output.pSample != Sample.Get())
            Sample.Attach(Output.pSample);

        McReadSample(Sample.Get(), Encoded.Data);
        Encoded.Time = -1;
        Encoded.Duration = -1;
        Sample->GetSampleTime(&Encoded.Time);
        Sample->GetSampleDuration(&Encoded.Duration);

        if (Index == 0)
        {
            sprintf_s(Name, "%s.first_output", Key);
            McReportCurrentTypes(Name, Encoder);
        }

        sprintf_s(Name, "%s.sample.%u", Key, Index);
        if (Index < 4 || McConfig.Verbose)
        {
            Sample->QueryInterface(IID_PPV_ARGS(&Attributes));
            McReport(Name, "status=0x%lx time=%lld duration=%lld nals=%s attributes=%s", Output.dwStatus, Encoded.Time,
                     Encoded.Duration, McDescribeNals(Encoded.Data).c_str(), McDescribeType(Attributes.Get()).c_str());
        }
        else
        {
            UINT32 PictureType = 99;
            UINT32 Clean = 0;

            Sample->GetUINT32(MFSampleExtension_VideoEncodePictureType, &PictureType);
            Sample->GetUINT32(MFSampleExtension_CleanPoint, &Clean);
            McReport(Name, "time=%lld duration=%lld clean=%u pictype=%u nals=%s", Encoded.Time, Encoded.Duration, Clean,
                     PictureType, McDescribeNals(Encoded.Data).c_str());
        }

        Samples.push_back(std::move(Encoded));
    }
}

/* Decodes with the system decoder and scores every frame against the pattern it came from */
static
VOID
McScoreEncoded(
    _In_z_ PCSTR Key,
    _In_ const McEncodeSetup& Setup,
    _In_ const std::vector<McEncodedSample>& Samples)
{
    ComPtr<IMFTransform> Decoder;
    ComPtr<IMFMediaType> Type;
    std::vector<UINT8> Pattern;
    LONGLONG FrameDuration = 10000000ll * Setup.FrameRateDen / Setup.FrameRateNum;
    LONGLONG BaseTime = -1;
    double Lowest = 99.0;
    double Total = 0;
    UINT Decoded = 0;
    UINT Stride = Setup.Width;
    UINT PlaneHeight = Setup.Height;
    SIZE_T Index;
    CHAR Name[128];
    HRESULT hr;

    hr = McCreateSystemObject(L"msmpeg2vdec.dll", CLSID_MSH264DecoderMFT, IID_PPV_ARGS(&Decoder));
    if (FAILED(hr))
        return;

    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Setup.Width, Setup.Height);
    MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, Setup.FrameRateNum, Setup.FrameRateDen);
    Decoder->SetInputType(0, Type.Get(), 0);

    auto SetNv12 = [&]()
    {
        DWORD TypeIndex;

        for (TypeIndex = 0;; TypeIndex++)
        {
            ComPtr<IMFMediaType> Candidate;
            GUID Subtype;
            UINT32 Width = 0;
            UINT32 Height = 0;

            if (FAILED(Decoder->GetOutputAvailableType(0, TypeIndex, &Candidate)))
                return;
            Candidate->GetGUID(MF_MT_SUBTYPE, &Subtype);
            if (Subtype != MFVideoFormat_NV12)
                continue;
            Decoder->SetOutputType(0, Candidate.Get(), 0);
            MFGetAttributeSize(Candidate.Get(), MF_MT_FRAME_SIZE, &Width, &Height);
            Stride = Width;
            PlaneHeight = Height;
            return;
        }
    };

    SetNv12();
    Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);

    auto Pull = [&]()
    {
        for (;;)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Output = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            std::vector<UINT8> Raw;
            std::vector<UINT8> Visible;
            LONGLONG Time = 0;
            DWORD Status = 0;
            UINT Row;

            Decoder->GetOutputStreamInfo(0, &Info);
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(Info.cbSize, &Memory);
            Sample->AddBuffer(Memory.Get());
            Output.pSample = Sample.Get();

            hr = Decoder->ProcessOutput(0, 1, &Output, &Status);
            if (Output.pEvents != nullptr)
                Output.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                SetNv12();
                continue;
            }
            if (FAILED(hr))
                return;

            McReadSample(Sample.Get(), Raw);
            Sample->GetSampleTime(&Time);
            if (Raw.size() < (SIZE_T)Stride * PlaneHeight * 3 / 2)
                continue;

            for (Row = 0; Row < Setup.Height; Row++)
                Visible.insert(Visible.end(), Raw.begin() + (SIZE_T)Row * Stride, Raw.begin() + (SIZE_T)Row * Stride + Setup.Width);
            for (Row = 0; Row < Setup.Height / 2; Row++)
            {
                SIZE_T Offset = (SIZE_T)Stride * PlaneHeight + (SIZE_T)Row * Stride;

                Visible.insert(Visible.end(), Raw.begin() + Offset, Raw.begin() + Offset + Setup.Width);
            }

            /* Encoders with B pictures delay every timestamp, so frames count from the first one shown */
            if (BaseTime < 0)
                BaseTime = Time;
            McMakePattern(Pattern, Setup.Width, Setup.Height, (UINT)((Time - BaseTime + FrameDuration / 2) / FrameDuration));
            {
                double Psnr = McPsnr(Visible.data(), Pattern.data(), Pattern.size());

                Lowest = std::min(Lowest, Psnr);
                Total += Psnr;
            }
            Decoded++;
        }
    };

    for (Index = 0; Index < Samples.size(); Index++)
    {
        ComPtr<IMFSample> Sample;

        McMakeMemorySample(Samples[Index].Data.data(), (DWORD)Samples[Index].Data.size(), Samples[Index].Time,
                           Samples[Index].Duration, &Sample);
        if (FAILED(Decoder->ProcessInput(0, Sample.Get(), 0)))
        {
            Pull();
            Decoder->ProcessInput(0, Sample.Get(), 0);
        }
        Pull();
    }

    Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    Pull();

    sprintf_s(Name, "%s.decoded", Key);
    McReport(Name, "%u", Decoded);
    if (Decoded != 0)
    {
        /* Rounded so that hardware and software encoders only differ when quality really differs */
        sprintf_s(Name, "%s.psnr", Key);
        McReport(Name, "min=%.0f avg=%.0f", Lowest, Total / Decoded);
    }
}

static
ULONG
McRunEncode(
    _In_z_ PCSTR Key,
    _In_ const McEncodeSetup& Setup)
{
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<ICodecAPI> Codec;
    std::vector<McEncodedSample> Samples;
    std::vector<UINT8> Pattern;
    std::vector<UINT8> Frame;
    LONGLONG Duration = 10000000ll * Setup.FrameRateDen / Setup.FrameRateNum;
    SIZE_T TotalBytes = 0;
    CHAR Name[128];
    UINT Index;
    HRESULT hr;

    hr = McCreateEncoder(&Encoder);
    if (FAILED(hr))
    {
        sprintf_s(Name, "%s.create", Key);
        McReport(Name, "%s", McHr(hr).c_str());
        return 1;
    }

    Encoder.As(&Codec);
    if (Codec != nullptr)
    {
        if (Setup.RateControl >= 0)
        {
            sprintf_s(Name, "%s.set_rate_control", Key);
            McReport(Name, "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, Setup.RateControl)).c_str());
        }
        if (Setup.Quality >= 0)
        {
            sprintf_s(Name, "%s.set_quality", Key);
            McReport(Name, "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, Setup.Quality)).c_str());
        }
        if (Setup.GopSize >= 0)
        {
            sprintf_s(Name, "%s.set_gop", Key);
            McReport(Name, "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, Setup.GopSize)).c_str());
        }
        if (Setup.BFrames >= 0)
        {
            sprintf_s(Name, "%s.set_bframes", Key);
            McReport(Name, "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, Setup.BFrames)).c_str());
        }
        if (Setup.LowLatency)
        {
            sprintf_s(Name, "%s.set_low_latency", Key);
            McReport(Name, "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVLowLatencyMode, 1)).c_str());
        }
        if (Setup.LowLatencyBool)
        {
            VARIANT Value;

            VariantInit(&Value);
            Value.vt = VT_BOOL;
            Value.boolVal = VARIANT_TRUE;
            sprintf_s(Name, "%s.set_low_latency_bool", Key);
            McReport(Name, "%s", McHr(Codec->SetValue(&CODECAPI_AVLowLatencyMode, &Value)).c_str());
        }
        if (Setup.Qp >= 0)
        {
            VARIANT Value;

            VariantInit(&Value);
            Value.vt = VT_UI8;
            Value.ullVal = (UINT64)Setup.Qp;
            sprintf_s(Name, "%s.set_qp", Key);
            McReport(Name, "%s", McHr(Codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &Value)).c_str());
        }
    }

    McMakeOutputType(Setup, &Output);
    hr = Encoder->SetOutputType(0, Output.Get(), 0);
    sprintf_s(Name, "%s.set_output", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    if (Setup.DumpTypes)
    {
        sprintf_s(Name, "%s.input_types", Key);
        McListInputTypes(Name, Encoder.Get());
    }

    McMakeInputType(Setup, &Input);
    hr = Encoder->SetInputType(0, Input.Get(), 0);
    sprintf_s(Name, "%s.set_input", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    sprintf_s(Name, "%s.typed", Key);
    McReportCurrentTypes(Name, Encoder.Get());
    McReportStreamInfo(Name, Encoder.Get());

    sprintf_s(Name, "%s.begin_streaming", Key);
    McReport(Name, "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)).c_str());
    sprintf_s(Name, "%s.start_of_stream", Key);
    McReport(Name, "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)).c_str());
    if (Setup.DumpTypes)
    {
        sprintf_s(Name, "%s.streaming", Key);
        McReportCurrentTypes(Name, Encoder.Get());
        McReportStreamInfo(Name, Encoder.Get());
    }

    for (Index = 0; Index < Setup.Frames; Index++)
    {
        ComPtr<IMFSample> Sample;

        if ((INT)Index == Setup.ForceKeyAt && Codec != nullptr)
        {
            sprintf_s(Name, "%s.force_key", Key);
            McReport(Name, "%s at=%u", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1)).c_str(), Index);
        }

        if ((INT)Index == Setup.BitrateChangeAt && Codec != nullptr)
        {
            sprintf_s(Name, "%s.bitrate_change", Key);
            McReport(Name, "%s at=%u", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonMeanBitRate, Setup.Bitrate / 4)).c_str(), Index);
        }

        if ((INT)Index == Setup.FlushAt)
        {
            sprintf_s(Name, "%s.flush", Key);
            McReport(Name, "%s at=%u samples=%zu", McHr(Encoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)).c_str(), Index,
                     Samples.size());
        }

        McMakePattern(Pattern, Setup.Width, Setup.Height, Index);
        McConvertPattern(Pattern, Setup.Width, Setup.Height, Setup.Input, Frame);
        McMakeMemorySample(Frame.data(), (DWORD)Frame.size(), Index * Duration, Duration, &Sample);

        hr = Encoder->ProcessInput(0, Sample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            sprintf_s(Name, "%s.not_accepting", Key);
            McReport(Name, "at=%u", Index);
            McCollectEncoded(Key, Encoder.Get(), Setup, Samples);
            hr = Encoder->ProcessInput(0, Sample.Get(), 0);
        }

        if (FAILED(hr) || Index < 2)
        {
            DWORD Flags = 0;

            Encoder->GetOutputStatus(&Flags);
            sprintf_s(Name, "%s.process_input.%u", Key, Index);
            McReport(Name, "%s output_status=0x%lx", McHr(hr).c_str(), Flags);
        }
        if (FAILED(hr))
            return 1;

        if (FAILED(McCollectEncoded(Key, Encoder.Get(), Setup, Samples)))
            return 1;
    }

    sprintf_s(Name, "%s.before_drain", Key);
    McReport(Name, "%zu", Samples.size());
    sprintf_s(Name, "%s.end_of_stream", Key);
    McReport(Name, "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)).c_str());
    sprintf_s(Name, "%s.drain", Key);
    McReport(Name, "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
    McCollectEncoded(Key, Encoder.Get(), Setup, Samples);

    for (const McEncodedSample& Each : Samples)
        TotalBytes += Each.Data.size();

    sprintf_s(Name, "%s.samples", Key);
    McReport(Name, "%zu", Samples.size());

    /* Sizes vary between encoders, so only the rough rate is printed */
    sprintf_s(Name, "%s.kbps_class", Key);
    McReport(Name, "%s", TotalBytes * 8 * Setup.FrameRateNum / (Setup.Frames * Setup.FrameRateDen) > Setup.Bitrate * 3 ? "over" : "within");
    if (McConfig.Verbose)
    {
        sprintf_s(Name, "%s.bytes", Key);
        McReport(Name, "%zu", TotalBytes);
    }

    sprintf_s(Name, "%s.end_streaming", Key);
    McReport(Name, "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0)).c_str());
    sprintf_s(Name, "%s.ended", Key);
    McReportCurrentTypes(Name, Encoder.Get());

    if (Setup.Decode && !Samples.empty())
        McScoreEncoded(Key, Setup, Samples);

    return 0;
}

/* Output first negotiation and the acceptance rules of both types */
static
ULONG
McCheckEncoderTypes(VOID)
{
    static const struct
    {
        PCSTR Name;
        UINT Width;
        UINT Height;
        UINT Num;
        UINT Den;
        UINT32 Profile;
        UINT32 Level;
        UINT32 Bitrate;
        UINT32 Interlace;
    } Outputs[] =
    {
        { "vga", 640, 480, 30, 1, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "odd_size", 642, 482, 30, 1, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "odd_width", 641, 480, 30, 1, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "tiny", 16, 16, 30, 1, eAVEncH264VProfile_Base, 0, 100000, MFVideoInterlace_Progressive },
        { "small", 8, 8, 30, 1, eAVEncH264VProfile_Base, 0, 100000, MFVideoInterlace_Progressive },
        { "uhd", 3840, 2160, 30, 1, eAVEncH264VProfile_High, 0, 20000000, MFVideoInterlace_Progressive },
        { "huge", 4096, 2304, 30, 1, eAVEncH264VProfile_High, 0, 20000000, MFVideoInterlace_Progressive },
        { "too_big", 8192, 4320, 30, 1, eAVEncH264VProfile_High, 0, 20000000, MFVideoInterlace_Progressive },
        { "main", 1280, 720, 60, 1, eAVEncH264VProfile_Main, 0, 4000000, MFVideoInterlace_Progressive },
        { "high", 1920, 1080, 30000, 1001, eAVEncH264VProfile_High, 0, 8000000, MFVideoInterlace_Progressive },
        { "constrained_base", 640, 480, 30, 1, eAVEncH264VProfile_ConstrainedBase, 0, 1000000, MFVideoInterlace_Progressive },
        { "extended", 640, 480, 30, 1, eAVEncH264VProfile_Extended, 0, 1000000, MFVideoInterlace_Progressive },
        { "high10", 640, 480, 30, 1, eAVEncH264VProfile_High10, 0, 1000000, MFVideoInterlace_Progressive },
        { "high422", 640, 480, 30, 1, eAVEncH264VProfile_422, 0, 1000000, MFVideoInterlace_Progressive },
        { "level31", 1280, 720, 30, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel3_1, 4000000, MFVideoInterlace_Progressive },
        { "level1", 1280, 720, 30, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel1, 4000000, MFVideoInterlace_Progressive },
        { "level52", 640, 480, 30, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel5_2, 1000000, MFVideoInterlace_Progressive },
        { "level_bad", 640, 480, 30, 1, eAVEncH264VProfile_Main, 7, 1000000, MFVideoInterlace_Progressive },
        { "no_profile", 640, 480, 30, 1, 0, 0, 1000000, MFVideoInterlace_Progressive },
        { "no_bitrate", 640, 480, 30, 1, eAVEncH264VProfile_Base, 0, 0, MFVideoInterlace_Progressive },
        { "fps_zero", 640, 480, 0, 1, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "fps_high", 640, 480, 240, 1, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "fps_odd", 640, 480, 24000, 1001, eAVEncH264VProfile_Base, 0, 1000000, MFVideoInterlace_Progressive },
        { "interlaced", 720, 480, 30000, 1001, eAVEncH264VProfile_Main, 0, 4000000, MFVideoInterlace_FieldInterleavedUpperFirst },
        { "mixed", 720, 480, 30000, 1001, eAVEncH264VProfile_Main, 0, 4000000, MFVideoInterlace_MixedInterlaceOrProgressive },
        { "no_interlace", 640, 480, 30, 1, eAVEncH264VProfile_Base, 0, 1000000, 0 },
    };
    ULONG Failures = 0;
    CHAR Name[128];
    HRESULT hr;

    {
        ComPtr<IMFTransform> Encoder;
        ComPtr<IMFMediaType> Input;
        McEncodeSetup Setup;

        if (FAILED(McCreateEncoder(&Encoder)))
            return 1;

        McMakeInputType(Setup, &Input);
        McReport("enctypes.input_first", "%s", McHr(Encoder->SetInputType(0, Input.Get(), 0)).c_str());

        {
            ComPtr<IMFMediaType> Bare;

            MFCreateMediaType(&Bare);
            Bare->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            Bare->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
            McReport("enctypes.output_bare", "%s", McHr(Encoder->SetOutputType(0, Bare.Get(), 0)).c_str());
            MFSetAttributeSize(Bare.Get(), MF_MT_FRAME_SIZE, 640, 480);
            McReport("enctypes.output_size_only", "%s", McHr(Encoder->SetOutputType(0, Bare.Get(), 0)).c_str());
            MFSetAttributeRatio(Bare.Get(), MF_MT_FRAME_RATE, 30, 1);
            McReport("enctypes.output_size_rate", "%s", McHr(Encoder->SetOutputType(0, Bare.Get(), 0)).c_str());
            Bare->SetUINT32(MF_MT_AVG_BITRATE, 1000000);
            McReport("enctypes.output_size_rate_bitrate", "%s", McHr(Encoder->SetOutputType(0, Bare.Get(), 0)).c_str());
            McReportCurrentTypes("enctypes.minimal", Encoder.Get());
            McListInputTypes("enctypes.minimal.input_types", Encoder.Get());
            McReportStreamInfo("enctypes.minimal", Encoder.Get());
            Bare->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC);
            McReport("enctypes.output_hevc", "%s", McHr(Encoder->SetOutputType(0, Bare.Get(), 0)).c_str());
            McReport("enctypes.output_null", "%s", McHr(Encoder->SetOutputType(0, nullptr, 0)).c_str());
            McReportCurrentTypes("enctypes.after_null", Encoder.Get());
            McListInputTypes("enctypes.after_null.input_types", Encoder.Get());
        }
    }

    for (const auto& Each : Outputs)
    {
        ComPtr<IMFTransform> Encoder;
        ComPtr<IMFMediaType> Output;
        McEncodeSetup Setup;

        if (FAILED(McCreateEncoder(&Encoder)))
            return Failures + 1;

        Setup.Width = Each.Width;
        Setup.Height = Each.Height;
        Setup.FrameRateNum = Each.Num;
        Setup.FrameRateDen = Each.Den;
        Setup.Profile = Each.Profile;
        Setup.Level = Each.Level;
        Setup.Bitrate = Each.Bitrate;
        McMakeOutputType(Setup, &Output);
        Output->SetUINT32(MF_MT_INTERLACE_MODE, Each.Interlace);
        if (Each.Profile == 0)
            Output->DeleteItem(MF_MT_MPEG2_PROFILE);
        if (Each.Bitrate == 0)
            Output->DeleteItem(MF_MT_AVG_BITRATE);
        if (Each.Interlace == 0)
            Output->DeleteItem(MF_MT_INTERLACE_MODE);

        hr = Encoder->SetOutputType(0, Output.Get(), MFT_SET_TYPE_TEST_ONLY);
        sprintf_s(Name, "enctypes.%s.test", Each.Name);
        McReport(Name, "%s", McHr(hr).c_str());
        hr = Encoder->SetOutputType(0, Output.Get(), 0);
        sprintf_s(Name, "enctypes.%s.output", Each.Name);
        McReport(Name, "%s", McHr(hr).c_str());
        if (FAILED(hr))
            continue;

        sprintf_s(Name, "enctypes.%s", Each.Name);
        McReportCurrentTypes(Name, Encoder.Get());
        sprintf_s(Name, "enctypes.%s.input_types", Each.Name);
        McListInputTypes(Name, Encoder.Get());
    }

    /* Input acceptance against a fixed output */
    {
        static const struct
        {
            PCSTR Name;
            GUID Subtype;
            UINT Width;
            UINT Height;
            UINT Num;
            UINT Den;
        } Inputs[] =
        {
            { "nv12", MFVideoFormat_NV12, 640, 480, 30, 1 },
            { "iyuv", MFVideoFormat_IYUV, 640, 480, 30, 1 },
            { "yv12", MFVideoFormat_YV12, 640, 480, 30, 1 },
            { "yuy2", MFVideoFormat_YUY2, 640, 480, 30, 1 },
            { "i420", MFVideoFormat_I420, 640, 480, 30, 1 },
            { "rgb32", MFVideoFormat_RGB32, 640, 480, 30, 1 },
            { "argb32", MFVideoFormat_ARGB32, 640, 480, 30, 1 },
            { "p010", MFVideoFormat_P010, 640, 480, 30, 1 },
            { "size_mismatch", MFVideoFormat_NV12, 320, 240, 30, 1 },
            { "rate_mismatch", MFVideoFormat_NV12, 640, 480, 25, 1 },
        };
        ComPtr<IMFTransform> Encoder;
        ComPtr<IMFMediaType> Output;
        McEncodeSetup Setup;

        if (FAILED(McCreateEncoder(&Encoder)))
            return Failures + 1;

        McMakeOutputType(Setup, &Output);
        Encoder->SetOutputType(0, Output.Get(), 0);

        for (const auto& Each : Inputs)
        {
            ComPtr<IMFMediaType> Input;

            MFCreateMediaType(&Input);
            Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            Input->SetGUID(MF_MT_SUBTYPE, Each.Subtype);
            MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, Each.Width, Each.Height);
            MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, Each.Num, Each.Den);
            sprintf_s(Name, "encinput.%s", Each.Name);
            McReport(Name, "%s", McHr(Encoder->SetInputType(0, Input.Get(), MFT_SET_TYPE_TEST_ONLY)).c_str());
        }

        {
            ComPtr<IMFMediaType> Input;

            MFCreateMediaType(&Input);
            Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            McReport("encinput.subtype_only", "%s", McHr(Encoder->SetInputType(0, Input.Get(), 0)).c_str());
            MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, 640, 480);
            McReport("encinput.no_rate", "%s", McHr(Encoder->SetInputType(0, Input.Get(), 0)).c_str());
            McReportCurrentTypes("encinput.no_rate", Encoder.Get());
            McReportStreamInfo("encinput.no_rate", Encoder.Get());

            /* Changing the output while an input is set */
            Output->SetUINT32(MF_MT_AVG_BITRATE, 2000000);
            McReport("encinput.output_bitrate_change", "%s", McHr(Encoder->SetOutputType(0, Output.Get(), 0)).c_str());
            McReportCurrentTypes("encinput.output_bitrate_change", Encoder.Get());
            MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 320, 240);
            McReport("encinput.output_size_change", "%s", McHr(Encoder->SetOutputType(0, Output.Get(), 0)).c_str());
            McReportCurrentTypes("encinput.output_size_change", Encoder.Get());
        }
    }

    /* Property state before and after the types are set */
    {
        ComPtr<IMFTransform> Encoder;
        ComPtr<IMFMediaType> Output;
        ComPtr<IMFMediaType> Input;
        ComPtr<ICodecAPI> Codec;
        McEncodeSetup Setup;

        if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
            return Failures + 1;

        McDumpCodecApi("fresh", Codec.Get());

        McReport("codecset.rate_control_quality", "%s",
                 McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality)).c_str());
        McReport("codecset.rate_control_bad", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, 9)).c_str());
        McReport("codecset.quality_101", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, 101)).c_str());
        McReport("codecset.bframes_3", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 3)).c_str());
        McReport("codecset.bframes_1", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 1)).c_str());
        McReport("codecset.gop_0", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, 0)).c_str());
        McReport("codecset.cabac", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncH264CABACEnable, 1)).c_str());
        McReport("codecset.threads", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncNumWorkerThreads, 2)).c_str());
        McReport("codecset.max_bitrate", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonMaxBitRate, 3000000)).c_str());
        McReport("codecset.buffer_size", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonBufferSize, 2000000)).c_str());
        McReport("codecset.force_key_untyped", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1)).c_str());
        McReport("codecset.temporal_layers_3", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoTemporalLayerCount, 3)).c_str());
        McReport("codecset.ltr", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoLTRBufferControl, 0x10002)).c_str());
        McReport("codecset.min_qp", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoMinQP, 10)).c_str());
        McReport("codecset.max_qp", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoMaxQP, 45)).c_str());
        McReport("codecset.slice_mode", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncSliceControlMode, 2)).c_str());
        McReport("codecset.content_type", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoContentType, 1)).c_str());
        {
            VARIANT Value;

            VariantInit(&Value);
            Value.vt = VT_BOOL;
            Value.boolVal = VARIANT_TRUE;
            McReport("codecset.low_latency_bool", "%s", McHr(Codec->SetValue(&CODECAPI_AVLowLatencyMode, &Value)).c_str());
            Value.vt = VT_I4;
            Value.lVal = 4;
            McReport("codecset.gop_i4", "%s", McHr(Codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &Value)).c_str());
            Value.vt = VT_UI8;
            Value.ullVal = 26;
            McReport("codecset.qp_ui8", "%s", McHr(Codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &Value)).c_str());
            Value.vt = VT_UI4;
            Value.ulVal = 26;
            McReport("codecset.qp_ui4", "%s", McHr(Codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &Value)).c_str());
            Value.vt = VT_UI4;
            Value.ulVal = eAVEncH264VProfile_High;
            McReport("codecset.profile", "%s", McHr(Codec->SetValue(&CODECAPI_AVEncMPVProfile, &Value)).c_str());
        }

        McMakeOutputType(Setup, &Output);
        Encoder->SetOutputType(0, Output.Get(), 0);
        McMakeInputType(Setup, &Input);
        Encoder->SetInputType(0, Input.Get(), 0);
        McReportCurrentTypes("codecset.typed", Encoder.Get());
        McDumpCodecApi("typed", Codec.Get());

        McReport("codecset.streaming.begin", "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)).c_str());
        McReport("codecset.streaming.bframes", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0)).c_str());
        McReport("codecset.streaming.gop", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, 30)).c_str());
        McReport("codecset.streaming.bitrate", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonMeanBitRate, 500000)).c_str());
        McReport("codecset.streaming.rate_control", "%s",
                 McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR)).c_str());
        McReport("codecset.streaming.quality", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, 50)).c_str());
        McReport("codecset.streaming.force_key", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1)).c_str());
        McReport("codecset.streaming.cabac", "%s", McHr(McSetCodecValue(Codec.Get(), CODECAPI_AVEncH264CABACEnable, 0)).c_str());
        McDumpCodecApi("streaming", Codec.Get());
        McReport("codecset.streaming.end", "%s", McHr(Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0)).c_str());
    }

    return Failures;
}

/* The vendor encoder Media Foundation lists for the adapter, driven with textures from the runtime under test */
static
ULONG
McRunHardwareEncoder(VOID)
{
    MFT_REGISTER_TYPE_INFO InputInfo = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO OutputInfo = { MFMediaType_Video, MFVideoFormat_H264 };
    ComPtr<IMFDXGIDeviceManager> Manager;
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFMediaEventGenerator> Events;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT Submitted = 0;
    UINT Produced = 0;
    SIZE_T Bytes = 0;
    BOOLEAN Draining = FALSE;
    McEncodeSetup Setup;
    WCHAR* Friendly = nullptr;
    UINT32 Length = 0;
    HRESULT hr;

    hr = McCreateD3DDevice(&Device);
    if (SUCCEEDED(hr))
        hr = McCreateDeviceManager(Device.Get(), &Manager);
    McReport("hwenc.device", "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;
    Device->GetImmediateContext(&Context);

    {
        ComPtr<IDXGIDevice> Dxgi;
        ComPtr<IDXGIAdapter> Adapter;
        ComPtr<IMFAttributes> Filter;
        DXGI_ADAPTER_DESC Desc = {};

        Device.As(&Dxgi);
        Dxgi->GetAdapter(&Adapter);
        Adapter->GetDesc(&Desc);
        MFCreateAttributes(&Filter, 1);
        Filter->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&Desc.AdapterLuid), sizeof(Desc.AdapterLuid));
        hr = MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &InputInfo, &OutputInfo,
                      Filter.Get(), &Activates, &Count);
    }
    McReport("hwenc.enum", "%s count=%u", McHr(hr).c_str(), Count);
    if (FAILED(hr) || Count == 0)
        return 0;

    Activates[0]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &Friendly, &Length);
    McReport("hwenc.name", "%ls", Friendly != nullptr ? Friendly : L"?");
    CoTaskMemFree(Friendly);
    hr = Activates[0]->ActivateObject(IID_PPV_ARGS(&Encoder));
    for (UINT32 Index = 0; Index < Count; Index++)
        Activates[Index]->Release();
    CoTaskMemFree(Activates);
    McReport("hwenc.activate", "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    Encoder->GetAttributes(&Attributes);
    if (Attributes != nullptr)
        Attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
    McReport("hwenc.set_d3d_manager", "%s",
             McHr(Encoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(Manager.Get()))).c_str());

    McMakeOutputType(Setup, &Output);
    McReport("hwenc.set_output", "%s", McHr(Encoder->SetOutputType(0, Output.Get(), 0)).c_str());
    McMakeInputType(Setup, &Input);
    hr = Encoder->SetInputType(0, Input.Get(), 0);
    McReport("hwenc.set_input", "%s", McHr(hr).c_str());
    if (FAILED(hr) || FAILED(Encoder.As(&Events)))
        return 1;

    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    for (;;)
    {
        ComPtr<IMFMediaEvent> Event;
        MediaEventType Type = MEUnknown;

        hr = Events->GetEvent(0, &Event);
        if (FAILED(hr))
            break;
        Event->GetType(&Type);

        if (Type == METransformNeedInput)
        {
            if (Submitted == Setup.Frames)
            {
                if (!Draining)
                {
                    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
                    Encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
                    Draining = TRUE;
                }
                continue;
            }

            D3D11_TEXTURE2D_DESC Desc = {};
            ComPtr<ID3D11Texture2D> Texture;
            ComPtr<IMFMediaBuffer> Buffer;
            ComPtr<IMF2DBuffer> Buffer2D;
            ComPtr<IMFSample> Sample;
            std::vector<UINT8> Pattern;
            DWORD Contiguous = 0;
            LONGLONG Duration = 333333;

            Desc.Width = Setup.Width;
            Desc.Height = Setup.Height;
            Desc.MipLevels = 1;
            Desc.ArraySize = 1;
            Desc.Format = DXGI_FORMAT_NV12;
            Desc.SampleDesc.Count = 1;
            Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            McMakePattern(Pattern, Setup.Width, Setup.Height, Submitted);
            hr = Device->CreateTexture2D(&Desc, nullptr, &Texture);
            if (FAILED(hr))
                break;
            Context->UpdateSubresource(Texture.Get(), 0, nullptr, Pattern.data(), Setup.Width, 0);
            MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Texture.Get(), 0, FALSE, &Buffer);
            if (SUCCEEDED(Buffer.As(&Buffer2D)) && SUCCEEDED(Buffer2D->GetContiguousLength(&Contiguous)))
                Buffer->SetCurrentLength(Contiguous);
            MFCreateSample(&Sample);
            Sample->AddBuffer(Buffer.Get());
            Sample->SetSampleTime(Submitted * Duration);
            Sample->SetSampleDuration(Duration);
            hr = Encoder->ProcessInput(0, Sample.Get(), 0);
            if (FAILED(hr))
            {
                McReport("hwenc.process_input", "%s at=%u", McHr(hr).c_str(), Submitted);
                break;
            }
            Submitted++;
        }
        else if (Type == METransformHaveOutput)
        {
            MFT_OUTPUT_DATA_BUFFER Data = {};
            std::vector<UINT8> Encoded;
            DWORD Status = 0;

            hr = Encoder->ProcessOutput(0, 1, &Data, &Status);
            if (Data.pEvents != nullptr)
                Data.pEvents->Release();
            if (SUCCEEDED(hr) && Data.pSample != nullptr)
            {
                McReadSample(Data.pSample, Encoded);
                Bytes += Encoded.size();
                if (Produced == 0)
                    McReport("hwenc.first_nals", "%s", McDescribeNals(Encoded).c_str());
                Produced++;
                Data.pSample->Release();
            }
            else if (hr != MF_E_TRANSFORM_STREAM_CHANGE)
            {
                McReport("hwenc.process_output", "%s", McHr(hr).c_str());
                break;
            }
        }
        else if (Type == METransformDrainComplete)
        {
            break;
        }
    }

    McReport("hwenc.frames", "submitted=%u produced=%u nonempty=%s", Submitted, Produced, Bytes > 0 ? "yes" : "no");
    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    Encoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
    {
        ComPtr<IMFShutdown> Shutdown;

        if (SUCCEEDED(Encoder.As(&Shutdown)))
            Shutdown->Shutdown();
    }

    return Produced == Submitted ? 0 : 1;
}

/* What a quiet encode keeps of each sample */
struct McQuietSample
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    UINT32 PictureType;
    UINT64 Qp;
};

static
HRESULT
McCreateTypedEncoder(
    _In_ const McEncodeSetup& Setup,
    _COM_Outptr_ IMFTransform** Encoder)
{
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    HRESULT hr;

    *Encoder = nullptr;
    hr = McCreateEncoder(Encoder);
    if (FAILED(hr))
        return hr;

    McMakeOutputType(Setup, &Output);
    hr = (*Encoder)->SetOutputType(0, Output.Get(), 0);
    if (SUCCEEDED(hr))
    {
        McMakeInputType(Setup, &Input);
        hr = (*Encoder)->SetInputType(0, Input.Get(), 0);
    }

    if (FAILED(hr))
    {
        (*Encoder)->Release();
        *Encoder = nullptr;
    }
    return hr;
}

static
VOID
McPullQuiet(
    _In_ IMFTransform* Encoder,
    _In_ const McEncodeSetup& Setup,
    _Inout_ std::vector<McQuietSample>& Samples)
{
    for (;;)
    {
        MFT_OUTPUT_DATA_BUFFER Output = {};
        ComPtr<IMFMediaBuffer> Memory;
        ComPtr<IMFSample> Sample;
        McQuietSample Quiet;
        DWORD Status = 0;
        HRESULT hr;

        MFCreateSample(&Sample);
        MFCreateMemoryBuffer(Setup.Width * Setup.Height * 3, &Memory);
        Sample->AddBuffer(Memory.Get());
        Output.pSample = Sample.Get();
        hr = Encoder->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
            Output.pEvents->Release();
        if (FAILED(hr))
            return;

        McReadSample(Sample.Get(), Quiet.Data);
        Quiet.Time = -1;
        Quiet.PictureType = 99;
        Quiet.Qp = 99;
        Sample->GetSampleTime(&Quiet.Time);
        Sample->GetUINT32(MFSampleExtension_VideoEncodePictureType, &Quiet.PictureType);
        Sample->GetUINT64(MFSampleExtension_VideoEncodeQP, &Quiet.Qp);
        Samples.push_back(std::move(Quiet));
    }
}

/* Feeds Count pattern frames starting at First, pulling after each one */
static
VOID
McFeedQuiet(
    _In_ IMFTransform* Encoder,
    _In_ const McEncodeSetup& Setup,
    _In_ UINT First,
    _In_ UINT Count,
    _Inout_ std::vector<McQuietSample>& Samples)
{
    LONGLONG Duration = 10000000ll * Setup.FrameRateDen / Setup.FrameRateNum;
    std::vector<UINT8> Pattern;
    UINT Index;

    for (Index = First; Index < First + Count; Index++)
    {
        ComPtr<IMFSample> Sample;

        McMakePattern(Pattern, Setup.Width, Setup.Height, Index);
        McMakeMemorySample(Pattern.data(), (DWORD)Pattern.size(), Index * Duration, Duration, &Sample);
        Encoder->ProcessInput(0, Sample.Get(), 0);
        McPullQuiet(Encoder, Setup, Samples);
    }
}

static
VOID
McDrainQuiet(
    _In_ IMFTransform* Encoder,
    _In_ const McEncodeSetup& Setup,
    _Inout_ std::vector<McQuietSample>& Samples)
{
    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    Encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    McPullQuiet(Encoder, Setup, Samples);
}

/* Picture types and QPs of a run, in output order */
static
std::string
McSummarizeQuiet(
    _In_ const std::vector<McQuietSample>& Samples)
{
    std::string Text;
    CHAR Item[48];

    for (const McQuietSample& Each : Samples)
    {
        sprintf_s(Item, "%s%u/%llu", Text.empty() ? "" : " ", Each.PictureType, Each.Qp);
        Text += Item;
    }

    return Text.empty() ? "none" : Text;
}

/* The bytes of every NAL unit before the first slice */
static
std::string
McDescribeHeaderBytes(
    _In_ const std::vector<UINT8>& Data)
{
    std::string Text;
    SIZE_T Index = 0;
    CHAR Byte[4];

    while (Index + 3 < Data.size())
    {
        UINT8 Type;

        if (Data[Index] != 0 || Data[Index + 1] != 0 || Data[Index + 2] != 1)
        {
            Index++;
            continue;
        }

        Type = Data[Index + 3] & 0x1F;
        if (Type == 1 || Type == 5)
            break;

        Text += Text.empty() ? "" : " ";
        for (Index += 3; Index < Data.size(); Index++)
        {
            if (Index + 2 < Data.size() && Data[Index] == 0 && Data[Index + 1] == 0 && (Data[Index + 2] == 1 || Data[Index + 2] == 0))
                break;
            sprintf_s(Byte, "%02x", Data[Index]);
            Text += Byte;
        }
    }

    return Text;
}

/* Exp-Golomb reader over an escaped NAL payload */
struct McBitReader
{
    std::vector<UINT8> Bits;
    SIZE_T Position = 0;

    McBitReader(
        _In_reads_(Size) const UINT8* Data,
        _In_ SIZE_T Size)
    {
        SIZE_T Index;

        for (Index = 0; Index < Size; Index++)
        {
            if (Bits.size() >= 2 && Bits[Bits.size() - 1] == 0 && Bits[Bits.size() - 2] == 0 && Data[Index] == 3)
                continue;
            Bits.push_back(Data[Index]);
        }
    }

    UINT32
    Read(
        _In_ UINT Count)
    {
        UINT32 Value = 0;

        while (Count-- > 0)
        {
            UINT32 Bit = 0;

            if (Position < Bits.size() * 8)
                Bit = (Bits[Position / 8] >> (7 - Position % 8)) & 1;
            Position++;
            Value = (Value << 1) | Bit;
        }
        return Value;
    }

    UINT32
    ReadUe()
    {
        UINT Zeros = 0;

        while (Read(1) == 0 && Zeros < 32)
            Zeros++;
        return ((1u << Zeros) - 1) + Read(Zeros);
    }

    INT32
    ReadSe()
    {
        UINT32 Code = ReadUe();

        return (Code & 1) ? (INT32)((Code + 1) / 2) : -(INT32)(Code / 2);
    }
};

/* What the slice header parser needs from the parameter sets */
struct McStreamState
{
    UINT PocType = 0;
    UINT FrameNumBits = 4;
    UINT PocLsbBits = 4;
    BOOLEAN HasDeblockingControl = TRUE;
};

/* Header fields of every slice in a sample */
static
std::string
McDescribeSlices(
    _In_ const std::vector<UINT8>& Data,
    _Inout_ McStreamState& State)
{
    std::string Text;
    SIZE_T Index = 0;
    CHAR Item[160];

    while (Index + 3 < Data.size())
    {
        SIZE_T Start;
        SIZE_T End;
        UINT8 Header;
        UINT Type;

        if (Data[Index] != 0 || Data[Index + 1] != 0 || Data[Index + 2] != 1)
        {
            Index++;
            continue;
        }

        Start = Index + 3;
        for (End = Start + 1; End + 2 < Data.size(); End++)
        {
            if (Data[End] == 0 && Data[End + 1] == 0 && (Data[End + 2] == 1 || Data[End + 2] == 0))
                break;
        }
        if (End + 2 >= Data.size())
            End = Data.size();

        Header = Data[Start];
        Type = Header & 0x1F;
        {
            McBitReader Reader(Data.data() + Start + 1, End - Start - 1);

            if (Type == 7)
            {
                UINT Profile = Reader.Read(8);

                Reader.Read(16);
                Reader.ReadUe();
                if (Profile == 100)
                {
                    Reader.ReadUe();
                    Reader.ReadUe();
                    Reader.ReadUe();
                    Reader.Read(2);
                }
                State.FrameNumBits = Reader.ReadUe() + 4;
                State.PocType = Reader.ReadUe();
                if (State.PocType == 0)
                    State.PocLsbBits = Reader.ReadUe() + 4;
            }
            else if (Type == 8)
            {
                Reader.ReadUe();
                Reader.ReadUe();
                Reader.Read(2);
                Reader.ReadUe();
                Reader.ReadUe();
                Reader.ReadUe();
                Reader.Read(3);
                Reader.ReadSe();
                Reader.ReadSe();
                Reader.ReadSe();
                State.HasDeblockingControl = Reader.Read(1) != 0;
            }
            else if (Type == 1 || Type == 5)
            {
                UINT RefIdc = (Header >> 5) & 3;
                UINT FirstMb = Reader.ReadUe();
                UINT SliceType = Reader.ReadUe();
                UINT Base = SliceType % 5;
                INT IdrId = -1;
                INT Poc = -1;
                INT Override = -1;
                INT Direct = -1;
                INT Idc = -1;
                INT Alpha = 0;
                INT Beta = 0;
                INT QpDelta;
                UINT FrameNum;

                Reader.ReadUe();
                FrameNum = Reader.Read(State.FrameNumBits);
                if (Type == 5)
                    IdrId = (INT)Reader.ReadUe();
                if (State.PocType == 0)
                    Poc = (INT)Reader.Read(State.PocLsbBits);
                if (Base == 1)
                    Direct = (INT)Reader.Read(1);
                if (Base == 0 || Base == 1)
                {
                    Override = (INT)Reader.Read(1);
                    if (Override != 0)
                    {
                        Override = 10 * (INT)(Reader.ReadUe() + 1);
                        if (Base == 1)
                            Override += (INT)Reader.ReadUe() + 1;
                    }
                    Reader.Read(1);
                    if (Base == 1)
                        Reader.Read(1);
                }
                if (RefIdc != 0)
                    Reader.Read(Type == 5 ? 2 : 1);
                QpDelta = Reader.ReadSe();
                if (State.HasDeblockingControl)
                {
                    Idc = (INT)Reader.ReadUe();
                    if (Idc != 1)
                    {
                        Alpha = Reader.ReadSe();
                        Beta = Reader.ReadSe();
                    }
                }

                sprintf_s(Item, "%s[ref=%u mb=%u type=%u fn=%u idr=%d poc=%d direct=%d override=%d qpd=%d dbk=%d,%d,%d]",
                          Text.empty() ? "" : " ", RefIdc, FirstMb, SliceType, FrameNum, IdrId, Poc, Direct, Override, QpDelta,
                          Idc, Alpha, Beta);
                Text += Item;
            }
        }

        Index = End;
    }

    return Text;
}

/* Acceptance rules and runtime behavior the main checks do not pin down */
static
ULONG
McProbeEncoderRules(VOID)
{
    CHAR Name[128];
    HRESULT hr;

    /* Frame sizes, frame rates, profiles and levels of the output type */
    {
        static const struct
        {
            PCSTR Name;
            UINT Width;
            UINT Height;
            UINT Num;
            UINT Den;
            UINT32 Profile;
            UINT32 Level;
            UINT32 Bitrate;
        } Cases[] =
        {
            { "size_32", 32, 32, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_34", 34, 34, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_40", 40, 40, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_46", 46, 46, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_640x32", 640, 32, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_32x480", 32, 480, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_8192x8192", 8192, 8192, 30, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "size_8192x8194", 8192, 8194, 30, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "size_48", 48, 48, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_64", 64, 64, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_96x64", 96, 64, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_64x96", 64, 96, 30, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "size_odd_height", 640, 481, 30, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "size_8448x4320", 8448, 4320, 30, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "size_8192x4608", 8192, 4608, 30, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "fps_1_2", 640, 480, 1, 2, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_1", 640, 480, 1, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_60", 640, 480, 60, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_120", 640, 480, 120, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_121", 640, 480, 121, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_144", 640, 480, 144, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_150", 640, 480, 150, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_160", 640, 480, 160, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_170", 640, 480, 170, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_172", 640, 480, 172, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_173", 640, 480, 173, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_174", 640, 480, 174, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_175", 640, 480, 175, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_176", 640, 480, 176, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_qcif_175", 176, 144, 175, 1, eAVEncH264VProfile_Base, 0, 100000 },
            { "fps_uhd_172", 3840, 2160, 172, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "fps_180", 640, 480, 180, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_239", 640, 480, 239, 1, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_120000_1001", 640, 480, 120000, 1001, eAVEncH264VProfile_Base, 0, 1000000 },
            { "fps_uhd60", 3840, 2160, 60, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "fps_uhd120", 3840, 2160, 120, 1, eAVEncH264VProfile_High, 0, 20000000 },
            { "profile_257", 640, 480, 30, 1, 257, 0, 1000000 },
            { "profile_244", 640, 480, 30, 1, 244, 0, 1000000 },
            { "profile_118", 640, 480, 30, 1, 118, 0, 1000000 },
            { "profile_3", 640, 480, 30, 1, 3, 0, 1000000 },
            { "level_mbps", 640, 480, 60, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel3, 1000000 },
            { "level_fs", 1920, 1080, 30, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel3, 1000000 },
            { "level_bitrate", 640, 480, 30, 1, eAVEncH264VProfile_Main, eAVEncH264VLevel3, 20000000 },
            { "level_11", 176, 144, 15, 1, eAVEncH264VProfile_Main, 11, 100000 },
            { "level_9", 176, 144, 15, 1, eAVEncH264VProfile_Main, 9, 100000 },
            { "level_13", 176, 144, 15, 1, eAVEncH264VProfile_Main, 13, 100000 },
            { "level_42", 1920, 1080, 60, 1, eAVEncH264VProfile_High, eAVEncH264VLevel4_2, 8000000 },
            { "level_62", 640, 480, 30, 1, eAVEncH264VProfile_High, 62, 1000000 },
            { "level_63", 640, 480, 30, 1, eAVEncH264VProfile_High, 63, 1000000 },
            { "auto_high_bitrate", 640, 480, 30, 1, eAVEncH264VProfile_Main, 0, 15000000 },
            { "auto_huge_bitrate", 640, 480, 30, 1, eAVEncH264VProfile_Main, 0, 60000000 },
            { "auto_qcif", 176, 144, 15, 1, eAVEncH264VProfile_Base, 0, 64000 },
            { "auto_qcif_30", 176, 144, 30, 1, eAVEncH264VProfile_Base, 0, 64000 },
        };

        for (const auto& Each : Cases)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<IMFMediaType> Output;
            ComPtr<IMFMediaType> Current;
            McEncodeSetup Setup;
            HRESULT Test;
            UINT8 Header[64];
            UINT32 Size = 0;

            if (FAILED(McCreateEncoder(&Encoder)))
                return 1;

            Setup.Width = Each.Width;
            Setup.Height = Each.Height;
            Setup.FrameRateNum = Each.Num;
            Setup.FrameRateDen = Each.Den;
            Setup.Profile = Each.Profile;
            Setup.Level = Each.Level;
            Setup.Bitrate = Each.Bitrate;
            McMakeOutputType(Setup, &Output);
            Test = Encoder->SetOutputType(0, Output.Get(), MFT_SET_TYPE_TEST_ONLY);
            hr = Encoder->SetOutputType(0, Output.Get(), 0);
            if (SUCCEEDED(Encoder->GetOutputCurrentType(0, &Current)))
                Current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Header, sizeof(Header), &Size);

            sprintf_s(Name, "rules.%s", Each.Name);
            McReport(Name, "test=%s set=%s sps=%02x%02x%02x%02x", McHr(Test).c_str(), McHr(hr).c_str(), Size > 8 ? Header[5] : 0,
                     Size > 8 ? Header[6] : 0, Size > 8 ? Header[7] : 0, Size > 8 ? Header[8] : 0);
        }
    }

    /* The output types offered once the output is set, and what a later output change does to the input */
    {
        ComPtr<IMFTransform> Encoder;
        ComPtr<IMFMediaType> Output;
        ComPtr<IMFMediaType> Input;
        McEncodeSetup Setup;

        if (FAILED(McCreateTypedEncoder(Setup, &Encoder)))
            return 1;

        McListOutputTypes("rules.typed.output_types", Encoder.Get());
        McMakeOutputType(Setup, &Output);
        Output->SetUINT32(MF_MT_AVG_BITRATE, 2000000);
        McReport("rules.retype.bitrate", "%s", McHr(Encoder->SetOutputType(0, Output.Get(), 0)).c_str());
        McReportCurrentTypes("rules.retype.bitrate", Encoder.Get());
        McMakeInputType(Setup, &Input);
        Encoder->SetInputType(0, Input.Get(), 0);
        MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 320, 240);
        McReport("rules.retype.size", "%s", McHr(Encoder->SetOutputType(0, Output.Get(), 0)).c_str());
        McReportCurrentTypes("rules.retype.size", Encoder.Get());
        McReport("rules.retype.input_null", "%s", McHr(Encoder->SetInputType(0, nullptr, 0)).c_str());
        McReportCurrentTypes("rules.retype.input_null", Encoder.Get());
    }

    /* Input queueing without pulling, the status flags, and bad output buffers */
    {
        ComPtr<IMFTransform> Encoder;
        std::vector<UINT8> Pattern;
        McEncodeSetup Setup;
        UINT Index;

        if (FAILED(McCreateTypedEncoder(Setup, &Encoder)))
            return 1;

        McMakePattern(Pattern, Setup.Width, Setup.Height, 0);
        for (Index = 0; Index < 40; Index++)
        {
            ComPtr<IMFSample> Sample;
            DWORD Flags = 0;
            DWORD Input = 0;

            McMakeMemorySample(Pattern.data(), (DWORD)Pattern.size(), Index * 333333ll, 333333, &Sample);
            hr = Encoder->ProcessInput(0, Sample.Get(), 0);
            Encoder->GetOutputStatus(&Flags);
            Encoder->GetInputStatus(0, &Input);
            if (FAILED(hr) || Index == 0 || (Index >= 15 && Index <= 18) || Index == 39)
            {
                sprintf_s(Name, "rules.queue.%u", Index);
                McReport(Name, "%s output_status=0x%lx input_status=0x%lx", McHr(hr).c_str(), Flags, Input);
            }
            if (FAILED(hr))
                break;
        }

        {
            MFT_OUTPUT_DATA_BUFFER Output = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            DWORD Status = 0;

            hr = Encoder->ProcessOutput(0, 1, &Output, &Status);
            McReport("rules.output.null_sample", "%s", McHr(hr).c_str());
            if (Output.pSample != nullptr)
                Output.pSample->Release();

            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(16, &Memory);
            Sample->AddBuffer(Memory.Get());
            Output.pSample = Sample.Get();
            hr = Encoder->ProcessOutput(0, 1, &Output, &Status);
            McReport("rules.output.tiny_buffer", "%s", McHr(hr).c_str());

            Sample.Reset();
            MFCreateSample(&Sample);
            Output.pSample = Sample.Get();
            hr = Encoder->ProcessOutput(0, 1, &Output, &Status);
            McReport("rules.output.no_buffer", "%s", McHr(hr).c_str());
        }
    }

    /* Which property, set before the output type, keeps the sequence header out of the type */
    {
        static const struct
        {
            PCSTR Name;
            const GUID* Api;
            VARTYPE Type;
            UINT64 Value;
        } Properties[] =
        {
            { "none", nullptr, VT_EMPTY, 0 },
            { "rate_control_quality", &CODECAPI_AVEncCommonRateControlMode, VT_UI4, eAVEncCommonRateControlMode_Quality },
            { "quality", &CODECAPI_AVEncCommonQuality, VT_UI4, 90 },
            { "bframes_1", &CODECAPI_AVEncMPVDefaultBPictureCount, VT_UI4, 1 },
            { "gop_0", &CODECAPI_AVEncMPVGOPSize, VT_UI4, 0 },
            { "threads", &CODECAPI_AVEncNumWorkerThreads, VT_UI4, 2 },
            { "max_bitrate", &CODECAPI_AVEncCommonMaxBitRate, VT_UI4, 3000000 },
            { "buffer_size", &CODECAPI_AVEncCommonBufferSize, VT_UI4, 2000000 },
            { "force_key", &CODECAPI_AVEncVideoForceKeyFrame, VT_UI4, 1 },
            { "temporal_layers_2", &CODECAPI_AVEncVideoTemporalLayerCount, VT_UI4, 2 },
            { "temporal_layers_3", &CODECAPI_AVEncVideoTemporalLayerCount, VT_UI4, 3 },
            { "ltr", &CODECAPI_AVEncVideoLTRBufferControl, VT_UI4, 0x10002 },
            { "min_qp", &CODECAPI_AVEncVideoMinQP, VT_UI4, 10 },
            { "max_qp", &CODECAPI_AVEncVideoMaxQP, VT_UI4, 45 },
            { "slice_mode_1", &CODECAPI_AVEncSliceControlMode, VT_UI4, 1 },
            { "slice_mode_2", &CODECAPI_AVEncSliceControlMode, VT_UI4, 2 },
            { "content_type", &CODECAPI_AVEncVideoContentType, VT_UI4, 1 },
            { "low_latency", &CODECAPI_AVLowLatencyMode, VT_BOOL, 1 },
            { "qp", &CODECAPI_AVEncVideoEncodeQP, VT_UI8, 26 },
            { "max_ref_1", &CODECAPI_AVEncVideoMaxNumRefFrame, VT_UI4, 1 },
            { "max_ref_4", &CODECAPI_AVEncVideoMaxNumRefFrame, VT_UI4, 4 },
            { "mean_bitrate", &CODECAPI_AVEncCommonMeanBitRate, VT_UI4, 3000000 },
            { "intra_refresh", &CODECAPI_AVEncVideoGradualIntraRefresh, VT_UI4, 1 },
            { "sps_id", &CODECAPI_AVEncH264SPSID, VT_UI4, 1 },
            { "pps_id", &CODECAPI_AVEncH264PPSID, VT_UI4, 1 },
        };

        for (const auto& Each : Properties)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<IMFMediaType> Output;
            ComPtr<IMFMediaType> Current;
            ComPtr<ICodecAPI> Codec;
            McEncodeSetup Setup;
            HRESULT Set = S_OK;
            UINT8 Header[128];
            UINT32 Size = 0;
            std::string Hex;

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            if (Each.Api != nullptr)
            {
                VARIANT Value;

                VariantInit(&Value);
                Value.vt = Each.Type;
                if (Each.Type == VT_BOOL)
                    Value.boolVal = Each.Value ? VARIANT_TRUE : VARIANT_FALSE;
                else if (Each.Type == VT_UI8)
                    Value.ullVal = Each.Value;
                else
                    Value.ulVal = (ULONG)Each.Value;
                Set = Codec->SetValue(Each.Api, &Value);
            }

            Setup.Profile = eAVEncH264VProfile_Main;
            McMakeOutputType(Setup, &Output);
            hr = Encoder->SetOutputType(0, Output.Get(), 0);
            if (SUCCEEDED(Encoder->GetOutputCurrentType(0, &Current)) &&
                SUCCEEDED(Current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Header, sizeof(Header), &Size)))
            {
                for (UINT32 Index = 0; Index < Size; Index++)
                {
                    CHAR Byte[4];

                    sprintf_s(Byte, "%02x", Header[Index]);
                    Hex += Byte;
                }
            }

            sprintf_s(Name, "rules.header.%s", Each.Name);
            McReport(Name, "set=%s output=%s header=%s", McHr(Set).c_str(), McHr(hr).c_str(), Hex.empty() ? "none" : Hex.c_str());
        }
    }

    /* Slice size ranges per slice mode, and the GOP size read back */
    {
        UINT32 Mode;

        for (Mode = 0; Mode <= 2; Mode++)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            McEncodeSetup Setup;
            VARIANT Minimum;
            VARIANT Maximum;
            VARIANT Step;
            CHAR Text[3][64];

            if (FAILED(McCreateTypedEncoder(Setup, &Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            hr = McSetCodecValue(Codec.Get(), CODECAPI_AVEncSliceControlMode, Mode);
            VariantInit(&Minimum);
            VariantInit(&Maximum);
            VariantInit(&Step);
            Codec->GetParameterRange(&CODECAPI_AVEncSliceControlSize, &Minimum, &Maximum, &Step);
            McPrintVariant(Text[0], sizeof(Text[0]), Minimum);
            McPrintVariant(Text[1], sizeof(Text[1]), Maximum);
            McPrintVariant(Text[2], sizeof(Text[2]), Step);
            sprintf_s(Name, "rules.slice_range.%u", Mode);
            McReport(Name, "set=%s %s %s %s", McHr(hr).c_str(), Text[0], Text[1], Text[2]);
        }

        for (UINT32 Gop : { 1u, 2u, 3u, 5u, 12u, 15u, 16u, 17u, 31u, 33u, 60u, 100u, 1000u })
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            VARIANT Value;

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            hr = McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, Gop);
            VariantInit(&Value);
            Codec->GetValue(&CODECAPI_AVEncMPVGOPSize, &Value);
            sprintf_s(Name, "rules.gop_readback.%u", Gop);
            McReport(Name, "set=%s get=%lu", McHr(hr).c_str(), Value.ulVal);
        }

        for (UINT32 Layers = 1; Layers <= 3; Layers++)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            McEncodeSetup Setup;
            VARIANT Value;

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoTemporalLayerCount, Layers);
            hr = McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, 30);
            VariantInit(&Value);
            Codec->GetValue(&CODECAPI_AVEncMPVGOPSize, &Value);
            sprintf_s(Name, "rules.gop_30.layers_%u", Layers);
            McReport(Name, "set=%s get=%lu", McHr(hr).c_str(), Value.ulVal);
        }
    }

    /* QPs the rate control modes and quality levels start from */
    {
        static const struct
        {
            PCSTR Name;
            INT RateControl;
            INT Quality;
            INT Qp;
        } Modes[] =
        {
            { "cbr_qp30", eAVEncCommonRateControlMode_CBR, -1, 30 },
            { "peak_vbr", eAVEncCommonRateControlMode_PeakConstrainedVBR, -1, -1 },
            { "unconstrained_vbr", eAVEncCommonRateControlMode_UnconstrainedVBR, -1, -1 },
            { "unconstrained_vbr_qp30", eAVEncCommonRateControlMode_UnconstrainedVBR, -1, 30 },
            { "quality_qp30", eAVEncCommonRateControlMode_Quality, -1, 30 },
            { "quality_0", eAVEncCommonRateControlMode_Quality, 0, -1 },
            { "quality_25", eAVEncCommonRateControlMode_Quality, 25, -1 },
            { "quality_50", eAVEncCommonRateControlMode_Quality, 50, -1 },
            { "quality_65", eAVEncCommonRateControlMode_Quality, 65, -1 },
            { "quality_75", eAVEncCommonRateControlMode_Quality, 75, -1 },
            { "quality_100", eAVEncCommonRateControlMode_Quality, 100, -1 },
            { "low_delay_vbr", eAVEncCommonRateControlMode_LowDelayVBR, -1, -1 },
            { "global_vbr", eAVEncCommonRateControlMode_GlobalVBR, -1, -1 },
        };

        for (const auto& Each : Modes)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            std::vector<McQuietSample> Samples;
            McEncodeSetup Setup;
            HRESULT Set[3] = { S_OK, S_OK, S_OK };

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            Set[0] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, Each.RateControl);
            if (Each.Quality >= 0)
                Set[1] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, Each.Quality);
            if (Each.Qp >= 0)
            {
                VARIANT Value;

                VariantInit(&Value);
                Value.vt = VT_UI8;
                Value.ullVal = (UINT64)Each.Qp;
                Set[2] = Codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &Value);
            }

            {
                ComPtr<IMFMediaType> Output;
                ComPtr<IMFMediaType> Input;

                McMakeOutputType(Setup, &Output);
                Encoder->SetOutputType(0, Output.Get(), 0);
                McMakeInputType(Setup, &Input);
                Encoder->SetInputType(0, Input.Get(), 0);
            }
            McFeedQuiet(Encoder.Get(), Setup, 0, 3, Samples);
            McDrainQuiet(Encoder.Get(), Setup, Samples);
            sprintf_s(Name, "rules.rc.%s", Each.Name);
            McReport(Name, "set=%s,%s,%s %s", McHr(Set[0]).c_str(), McHr(Set[1]).c_str(), McHr(Set[2]).c_str(),
                     McSummarizeQuiet(Samples).c_str());
        }
    }

    /* Streams after a drain, the header bytes, and B pictures where the profile has none */
    {
        static const struct
        {
            PCSTR Name;
            UINT32 Profile;
            INT BFrames;
            BOOLEAN LowLatency;
            UINT32 Interlace;
        } Runs[] =
        {
            { "base", eAVEncH264VProfile_Base, -1, FALSE, MFVideoInterlace_Progressive },
            { "base_b2", eAVEncH264VProfile_Base, 2, FALSE, MFVideoInterlace_Progressive },
            { "main", eAVEncH264VProfile_Main, -1, FALSE, MFVideoInterlace_Progressive },
            { "main_b0", eAVEncH264VProfile_Main, 0, FALSE, MFVideoInterlace_Progressive },
            { "main_b2", eAVEncH264VProfile_Main, 2, FALSE, MFVideoInterlace_Progressive },
            { "high_low_latency", eAVEncH264VProfile_High, -1, TRUE, MFVideoInterlace_Progressive },
            { "main_top_first", eAVEncH264VProfile_Main, -1, FALSE, MFVideoInterlace_FieldInterleavedUpperFirst },
            { "base_bottom_first", eAVEncH264VProfile_Base, -1, FALSE, MFVideoInterlace_FieldInterleavedLowerFirst },
        };

        for (const auto& Each : Runs)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            std::vector<McQuietSample> Samples;
            McEncodeSetup Setup;
            SIZE_T First;
            SIZE_T Index;

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            if (Each.BFrames >= 0)
                McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, Each.BFrames);
            if (Each.LowLatency)
            {
                VARIANT Value;

                VariantInit(&Value);
                Value.vt = VT_BOOL;
                Value.boolVal = VARIANT_TRUE;
                Codec->SetValue(&CODECAPI_AVLowLatencyMode, &Value);
            }

            Setup.Profile = Each.Profile;
            {
                ComPtr<IMFMediaType> Output;
                ComPtr<IMFMediaType> Input;

                McMakeOutputType(Setup, &Output);
                Output->SetUINT32(MF_MT_INTERLACE_MODE, Each.Interlace);
                Encoder->SetOutputType(0, Output.Get(), 0);
                McMakeInputType(Setup, &Input);
                Input->SetUINT32(MF_MT_INTERLACE_MODE, Each.Interlace);
                Encoder->SetInputType(0, Input.Get(), 0);
            }

            Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
            McFeedQuiet(Encoder.Get(), Setup, 0, 20, Samples);
            sprintf_s(Name, "rules.run.%s.before_drain", Each.Name);
            McReport(Name, "%zu", Samples.size());
            McDrainQuiet(Encoder.Get(), Setup, Samples);
            First = Samples.size();
            McFeedQuiet(Encoder.Get(), Setup, 20, 4, Samples);
            McDrainQuiet(Encoder.Get(), Setup, Samples);

            sprintf_s(Name, "rules.run.%s.types", Each.Name);
            McReport(Name, "%s", McSummarizeQuiet(Samples).c_str());
            {
                McStreamState State;

                for (Index = 0; Index < Samples.size(); Index++)
                {
                    std::string Slices = McDescribeSlices(Samples[Index].Data, State);

                    if (Index > 3 && Index != First && Index != First + 1)
                        continue;

                    sprintf_s(Name, "rules.run.%s.sample.%zu", Each.Name, Index);
                    McReport(Name, "time=%lld nals=%s head=%s", Samples[Index].Time, McDescribeNals(Samples[Index].Data).c_str(),
                             McDescribeHeaderBytes(Samples[Index].Data).c_str());
                    sprintf_s(Name, "rules.run.%s.slices.%zu", Each.Name, Index);
                    McReport(Name, "%s", Slices.c_str());
                }
            }
        }
    }

    /* Where the default GOP puts IDR pictures, and what a short GOP does with B pictures */
    {
        static const struct
        {
            PCSTR Name;
            UINT32 Profile;
            UINT Num;
            UINT Frames;
            INT GopSize;
            INT MaxRef;
            INT Quality;
        } Runs[] =
        {
            { "default_30", eAVEncH264VProfile_Base, 30, 70, -1, -1, -1 },
            { "default_25", eAVEncH264VProfile_Main, 25, 60, -1, -1, -1 },
            { "gop_1", eAVEncH264VProfile_Main, 30, 6, 1, -1, -1 },
            { "gop_2", eAVEncH264VProfile_Main, 30, 8, 2, -1, -1 },
            { "gop_5", eAVEncH264VProfile_Main, 30, 12, 5, -1, -1 },
            { "gop_30", eAVEncH264VProfile_Base, 30, 70, 30, -1, -1 },
            { "base_ref_1", eAVEncH264VProfile_Base, 30, 4, -1, 1, -1 },
            { "main_ref_3", eAVEncH264VProfile_Main, 30, 4, -1, 3, -1 },
            { "main_quality_90", eAVEncH264VProfile_Main, 30, 6, -1, -1, 90 },
        };

        for (const auto& Each : Runs)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            std::vector<McQuietSample> Samples;
            McEncodeSetup Setup;
            std::string Keys;
            HRESULT Output;
            CHAR Item[24];

            if (FAILED(McCreateEncoder(&Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;

            if (Each.GopSize >= 0)
                McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVGOPSize, Each.GopSize);
            if (Each.MaxRef >= 0)
                McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoMaxNumRefFrame, Each.MaxRef);
            if (Each.Quality >= 0)
            {
                McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
                McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, Each.Quality);
            }

            Setup.Profile = Each.Profile;
            Setup.FrameRateNum = Each.Num;
            {
                ComPtr<IMFMediaType> Type;
                ComPtr<IMFMediaType> Current;
                UINT8 Header[64] = {};
                UINT32 Size = 0;

                McMakeOutputType(Setup, &Type);
                Output = Encoder->SetOutputType(0, Type.Get(), 0);
                Type.Reset();
                McMakeInputType(Setup, &Type);
                Encoder->SetInputType(0, Type.Get(), 0);
                if (SUCCEEDED(Encoder->GetOutputCurrentType(0, &Current)))
                    Current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Header, sizeof(Header), &Size);
                sprintf_s(Name, "rules.gop.%s.output", Each.Name);
                McReport(Name, "%s size=%u", McHr(Output).c_str(), Size);
            }
            if (FAILED(Output))
                continue;

            McFeedQuiet(Encoder.Get(), Setup, 0, Each.Frames, Samples);
            McDrainQuiet(Encoder.Get(), Setup, Samples);
            for (SIZE_T Index = 0; Index < Samples.size(); Index++)
            {
                if (Samples[Index].PictureType != 0)
                    continue;
                sprintf_s(Item, "%s%zu", Keys.empty() ? "" : ",", Index);
                Keys += Item;
            }
            sprintf_s(Name, "rules.gop.%s", Each.Name);
            McReport(Name, "samples=%zu idr_at=%s types=%s", Samples.size(), Keys.c_str(),
                     Each.Frames <= 12 ? McSummarizeQuiet(Samples).c_str() : "-");
        }
    }

    /* Properties that depend on the profile once the output is set */
    {
        static const struct
        {
            PCSTR Name;
            UINT32 Profile;
            BOOLEAN Streaming;
        } Cases[] =
        {
            { "base", eAVEncH264VProfile_Base, FALSE },
            { "main", eAVEncH264VProfile_Main, FALSE },
            { "high", eAVEncH264VProfile_High, FALSE },
            { "high_streaming", eAVEncH264VProfile_High, TRUE },
        };

        for (const auto& Each : Cases)
        {
            ComPtr<IMFTransform> Encoder;
            ComPtr<ICodecAPI> Codec;
            McEncodeSetup Setup;
            VARIANT Value;
            HRESULT Set[6];

            Setup.Profile = Each.Profile;
            if (FAILED(McCreateTypedEncoder(Setup, &Encoder)) || FAILED(Encoder.As(&Codec)))
                return 1;
            if (Each.Streaming)
                Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);

            VariantInit(&Value);
            Value.vt = VT_BOOL;
            Value.boolVal = VARIANT_TRUE;
            Set[0] = Codec->SetValue(&CODECAPI_AVEncH264CABACEnable, &Value);
            Value.boolVal = VARIANT_FALSE;
            Set[1] = Codec->SetValue(&CODECAPI_AVEncH264CABACEnable, &Value);
            Set[2] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoMaxNumRefFrame, 8);
            Set[3] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncVideoMaxNumRefFrame, 3);
            Set[4] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 2);
            Set[5] = McSetCodecValue(Codec.Get(), CODECAPI_AVEncCommonQuality, 70);
            VariantInit(&Value);
            Codec->GetValue(&CODECAPI_AVEncH264CABACEnable, &Value);
            sprintf_s(Name, "rules.typed_set.%s", Each.Name);
            McReport(Name, "cabac_on=%s cabac_off=%s ref8=%s ref3=%s b2=%s quality=%s cabac=%d", McHr(Set[0]).c_str(),
                     McHr(Set[1]).c_str(), McHr(Set[2]).c_str(), McHr(Set[3]).c_str(), McHr(Set[4]).c_str(),
                     McHr(Set[5]).c_str(), Value.boolVal ? 1 : 0);
        }
    }

    /* Input without the streaming messages */
    {
        ComPtr<IMFTransform> Encoder;
        std::vector<McQuietSample> Samples;
        std::vector<UINT8> Pattern;
        ComPtr<IMFSample> Sample;
        McEncodeSetup Setup;

        if (FAILED(McCreateTypedEncoder(Setup, &Encoder)))
            return 1;

        McMakePattern(Pattern, Setup.Width, Setup.Height, 0);
        McMakeMemorySample(Pattern.data(), (DWORD)Pattern.size(), 0, 333333, &Sample);
        McReport("rules.unstarted.input", "%s", McHr(Encoder->ProcessInput(0, Sample.Get(), 0)).c_str());
        McDrainQuiet(Encoder.Get(), Setup, Samples);
        McReport("rules.unstarted.samples", "%zu", Samples.size());

        Sample.Reset();
        MFCreateSample(&Sample);
        McReport("rules.empty_sample.input", "%s", McHr(Encoder->ProcessInput(0, Sample.Get(), 0)).c_str());
    }

    return 0;
}

ULONG
McRunH264EncoderSuite(VOID)
{
    ULONG Failures = 0;

    Failures += McCheckEncoderTypes();
    Failures += McProbeEncoderRules();

    {
        McEncodeSetup Setup;

        Setup.DumpTypes = TRUE;
        Failures += McRunEncode("enc.base", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Width = 1280;
        Setup.Height = 720;
        Setup.Profile = eAVEncH264VProfile_Main;
        Setup.Bitrate = 3000000;
        Setup.BFrames = 2;
        Setup.GopSize = 12;
        Failures += McRunEncode("enc.main_b", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Width = 352;
        Setup.Height = 290;
        Setup.Profile = eAVEncH264VProfile_High;
        Setup.Input = MFVideoFormat_IYUV;
        Setup.Frames = 10;
        Failures += McRunEncode("enc.high_iyuv_crop", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Input = MFVideoFormat_YUY2;
        Setup.Frames = 6;
        Failures += McRunEncode("enc.yuy2", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Input = MFVideoFormat_YV12;
        Setup.Frames = 6;
        Setup.LowLatency = TRUE;
        Failures += McRunEncode("enc.yv12_lowlatency", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Profile = eAVEncH264VProfile_Main;
        Setup.Frames = 20;
        Setup.LowLatencyBool = TRUE;
        Failures += McRunEncode("enc.main_lowlatency", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.RateControl = eAVEncCommonRateControlMode_Quality;
        Setup.Quality = 90;
        Setup.Frames = 10;
        Failures += McRunEncode("enc.quality", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.RateControl = eAVEncCommonRateControlMode_CBR;
        Setup.Bitrate = 300000;
        Setup.BitrateChangeAt = 15;
        Failures += McRunEncode("enc.cbr", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.Qp = 30;
        Setup.Frames = 8;
        Failures += McRunEncode("enc.qp", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.GopSize = 0;
        Setup.ForceKeyAt = 7;
        Setup.Frames = 12;
        Failures += McRunEncode("enc.force_key", Setup);
    }

    {
        McEncodeSetup Setup;

        Setup.FlushAt = 8;
        Setup.Frames = 14;
        Setup.Decode = FALSE;
        Failures += McRunEncode("enc.flush", Setup);
    }

    Failures += McRunHardwareEncoder();
    return Failures;
}
