/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     H.264 video decoder transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mftcheck.hpp"

#include <wmcodecdsp.h>

#include <algorithm>
#include <map>

struct McDecodeSetup
{
    BOOLEAN UseD3D = FALSE;
    BOOLEAN LowLatency = FALSE;
    BOOLEAN SetFrameSize = TRUE;
    BOOLEAN LengthPrefixed = FALSE;
    BOOLEAN ElementaryStream = FALSE;
    BOOLEAN Timestamps = TRUE;
    BOOLEAN FlushMidway = FALSE;
    BOOLEAN DrainWithoutEos = FALSE;
    BOOLEAN Software = FALSE;
    GUID Output = MFVideoFormat_NV12;
    UINT ChunkSize = 0;
};

struct McDecodeClip
{
    PCSTR Name;
    UINT Width;
    UINT Height;
    UINT Frames;
    UINT32 Profile;
    UINT32 BFrames;
};

static
std::vector<UINT8>
McToLengthPrefixed(
    _In_ const std::vector<UINT8>& AnnexB)
{
    std::vector<UINT8> Out;
    SIZE_T Index = 0;
    SIZE_T Start = SIZE_MAX;

    /* Rewrites every start code delimited NAL unit with a four byte big endian length */
    auto Flush = [&](SIZE_T End)
    {
        SIZE_T Size;

        if (Start == SIZE_MAX)
            return;
        while (End > Start && AnnexB[End - 1] == 0)
            End--;
        Size = End - Start;
        Out.push_back((UINT8)(Size >> 24));
        Out.push_back((UINT8)(Size >> 16));
        Out.push_back((UINT8)(Size >> 8));
        Out.push_back((UINT8)Size);
        Out.insert(Out.end(), AnnexB.begin() + Start, AnnexB.begin() + End);
    };

    while (Index + 3 <= AnnexB.size())
    {
        if (AnnexB[Index] == 0 && AnnexB[Index + 1] == 0 && AnnexB[Index + 2] == 1)
        {
            Flush(Index);
            Index += 3;
            Start = Index;
            continue;
        }
        Index++;
    }
    Flush(AnnexB.size());
    return Out;
}

/* Builds an avcC record from the SPS and PPS of the first access unit */
static
std::vector<UINT8>
McMakeAvcConfig(
    _In_ const std::vector<UINT8>& AnnexB)
{
    std::vector<std::vector<UINT8>> Sps;
    std::vector<std::vector<UINT8>> Pps;
    std::vector<UINT8> Prefixed = McToLengthPrefixed(AnnexB);
    std::vector<UINT8> Config;
    SIZE_T Index = 0;

    while (Index + 4 <= Prefixed.size())
    {
        SIZE_T Size = ((SIZE_T)Prefixed[Index] << 24) | (Prefixed[Index + 1] << 16) | (Prefixed[Index + 2] << 8) | Prefixed[Index + 3];
        std::vector<UINT8> Nal(Prefixed.begin() + Index + 4, Prefixed.begin() + Index + 4 + Size);

        if (!Nal.empty() && (Nal[0] & 0x1F) == 7)
            Sps.push_back(Nal);
        else if (!Nal.empty() && (Nal[0] & 0x1F) == 8)
            Pps.push_back(Nal);
        Index += 4 + Size;
    }

    if (Sps.empty() || Pps.empty())
        return Config;

    Config.push_back(1);
    Config.push_back(Sps[0][1]);
    Config.push_back(Sps[0][2]);
    Config.push_back(Sps[0][3]);
    Config.push_back(0xFF);
    Config.push_back((UINT8)(0xE0 | Sps.size()));
    for (const auto& Each : Sps)
    {
        Config.push_back((UINT8)(Each.size() >> 8));
        Config.push_back((UINT8)Each.size());
        Config.insert(Config.end(), Each.begin(), Each.end());
    }
    Config.push_back((UINT8)Pps.size());
    for (const auto& Each : Pps)
    {
        Config.push_back((UINT8)(Each.size() >> 8));
        Config.push_back((UINT8)Each.size());
        Config.insert(Config.end(), Each.begin(), Each.end());
    }
    return Config;
}

/* Visible NV12 bytes of an output sample, whatever buffer kind it carries */
static
HRESULT
McReadVideoFrame(
    _In_ IMFSample* Sample,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ BOOLEAN Is10Bit,
    _Out_ std::vector<UINT8>& Frame,
    _Out_ std::string& Kind)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    ComPtr<IMFDXGIBuffer> Dxgi;
    UINT BytesPerSample = Is10Bit ? 2 : 1;
    BYTE* Scanline = nullptr;
    LONG Pitch = 0;
    DWORD Count = 0;
    UINT Row;
    HRESULT hr;

    Frame.clear();
    Kind.clear();
    Sample->GetBufferCount(&Count);
    hr = Sample->GetBufferByIndex(0, &Buffer);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(Buffer.As(&Dxgi)))
    {
        ComPtr<ID3D11Texture2D> Texture;
        D3D11_TEXTURE2D_DESC Desc = {};
        UINT Subresource = 0;
        CHAR Text[160];

        Dxgi->GetResource(IID_PPV_ARGS(&Texture));
        Dxgi->GetSubresourceIndex(&Subresource);
        if (Texture != nullptr)
            Texture->GetDesc(&Desc);
        sprintf_s(Text, "dxgi fmt=%u size=%ux%u array=%u bind=0x%x misc=0x%x usage=%u cpu=0x%x", Desc.Format, Desc.Width, Desc.Height,
                  Desc.ArraySize, Desc.BindFlags, Desc.MiscFlags, Desc.Usage, Desc.CPUAccessFlags);
        Kind = Text;
        UNREFERENCED_PARAMETER(Subresource);
    }
    else
    {
        Kind = SUCCEEDED(Buffer.As(&Buffer2D)) ? "memory2d" : "memory";
        Buffer2D.Reset();
    }

    if (Count != 1)
        Kind += " buffers=" + std::to_string(Count);

    if (SUCCEEDED(Buffer.As(&Buffer2D)))
    {
        hr = Buffer2D->Lock2D(&Scanline, &Pitch);
        if (FAILED(hr))
            return hr;

        for (Row = 0; Row < Height; Row++)
            Frame.insert(Frame.end(), Scanline + (SSIZE_T)Row * Pitch, Scanline + (SSIZE_T)Row * Pitch + Width * BytesPerSample);

        /* The chroma plane follows the padded luma plane */
        {
            DWORD Length = 0;
            UINT PlaneHeight = Height;

            Buffer2D->GetContiguousLength(&Length);
            if (Pitch > 0)
                PlaneHeight = (UINT)(Length / ((SIZE_T)Pitch * 3 / 2));
            for (Row = 0; Row < Height / 2; Row++)
            {
                BYTE* Line = Scanline + ((SSIZE_T)PlaneHeight + Row) * Pitch;

                Frame.insert(Frame.end(), Line, Line + Width * BytesPerSample);
            }
        }

        Buffer2D->Unlock2D();
        return S_OK;
    }

    {
        std::vector<UINT8> Raw;

        hr = McReadSample(Sample, Raw);
        if (FAILED(hr))
            return hr;

        /* Without a 2D buffer the planes are packed at the frame width */
        Frame.assign(Raw.begin(), Raw.begin() + std::min(Raw.size(), (SIZE_T)Width * Height * 3 / 2 * BytesPerSample));
    }

    return S_OK;
}

static
VOID
McReportSampleAttributes(
    _In_z_ PCSTR Key,
    _In_ IMFSample* Sample)
{
    ComPtr<IMFAttributes> Attributes;

    if (SUCCEEDED(Sample->QueryInterface(IID_PPV_ARGS(&Attributes))))
        McReport(Key, "%s", McDescribeType(Attributes.Get()).c_str());
}

static
HRESULT
McPickOutputType(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Decoder,
    _In_ REFGUID Subtype,
    _In_ BOOLEAN List)
{
    CHAR Name[128];
    DWORD Index;
    HRESULT hr;

    if (List)
    {
        sprintf_s(Name, "%s.output_types", Key);
        McListOutputTypes(Name, Decoder);
    }

    for (Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Type;
        GUID Found;

        hr = Decoder->GetOutputAvailableType(0, Index, &Type);
        if (FAILED(hr))
            break;

        if (SUCCEEDED(Type->GetGUID(MF_MT_SUBTYPE, &Found)) && Found == Subtype)
        {
            hr = Decoder->SetOutputType(0, Type.Get(), MFT_SET_TYPE_TEST_ONLY);
            sprintf_s(Name, "%s.set_output_test", Key);
            McReport(Name, "%s", McHr(hr).c_str());
            hr = Decoder->SetOutputType(0, Type.Get(), 0);
            sprintf_s(Name, "%s.set_output", Key);
            McReport(Name, "%s index=%lu", McHr(hr).c_str(), Index);
            return hr;
        }
    }

    sprintf_s(Name, "%s.set_output", Key);
    McReport(Name, "no %s type %s", McGuidName(Subtype).c_str(), McHr(hr).c_str());
    return hr;
}

/* Collects all the output the decoder has right now */
static
HRESULT
McDrainOutput(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Decoder,
    _In_ const McDecodeSetup& Setup,
    _In_ UINT Width,
    _In_ UINT Height,
    _Inout_ UINT* FrameIndex,
    _Inout_ std::vector<UINT32>& Crcs,
    _Inout_ std::vector<std::vector<UINT8>>* Frames)
{
    CHAR Name[160];
    HRESULT hr;

    for (;;)
    {
        MFT_OUTPUT_STREAM_INFO Info = {};
        MFT_OUTPUT_DATA_BUFFER Output = {};
        ComPtr<IMFSample> Allocated;
        ComPtr<IMFMediaBuffer> Memory;
        std::vector<UINT8> Frame;
        std::string Kind;
        LONGLONG Time = -1;
        LONGLONG Duration = -1;
        DWORD Status = 0;

        Decoder->GetOutputStreamInfo(0, &Info);
        if ((Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) == 0)
        {
            MFCreateSample(&Allocated);
            MFCreateMemoryBuffer(Info.cbSize, &Memory);
            Allocated->AddBuffer(Memory.Get());
            Output.pSample = Allocated.Get();
        }

        hr = Decoder->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
        {
            sprintf_s(Name, "%s.output_events", Key);
            McReport(Name, "present");
            Output.pEvents->Release();
        }

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_OK;

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            ComPtr<IMFMediaType> Current;

            sprintf_s(Name, "%s.stream_change", Key);
            McReport(Name, "frame=%u status=0x%lx stream_status=0x%lx sample=%s", *FrameIndex, Status, Output.dwStatus,
                     Output.pSample != nullptr ? "set" : "null");
            sprintf_s(Name, "%s.after_change.current_output", Key);
            McReport(Name, "%s", McHr(Decoder->GetOutputCurrentType(0, &Current)).c_str());
            sprintf_s(Name, "%s.after_change", Key);
            hr = McPickOutputType(Name, Decoder, Setup.Output, TRUE);
            if (FAILED(hr))
                return hr;
            McReportStreamInfo(Name, Decoder);
            continue;
        }

        if (FAILED(hr))
        {
            sprintf_s(Name, "%s.process_output", Key);
            McReport(Name, "%s frame=%u", McHr(hr).c_str(), *FrameIndex);
            return hr;
        }

        if (Output.pSample == nullptr)
        {
            sprintf_s(Name, "%s.process_output", Key);
            McReport(Name, "%s with no sample", McHr(hr).c_str());
            return E_FAIL;
        }

        Output.pSample->GetSampleTime(&Time);
        Output.pSample->GetSampleDuration(&Duration);

        hr = McReadVideoFrame(Output.pSample, Width, Height, Setup.Output == MFVideoFormat_P010, Frame, Kind);
        Crcs.push_back(McCrc32(Frame.data(), Frame.size()));

        if (McConfig.DumpFrames && *FrameIndex == 0)
        {
            std::vector<UINT8> Raw;
            std::wstring Path;
            WCHAR File[160];
            FILE* Dump = nullptr;

            swprintf_s(File, L"dump_%S_%s.bin", Key, McConfig.Mft == McRuntime::System ? L"system" : L"reactx");
            Path = McConfig.ExeFolder + File;
            if (SUCCEEDED(McReadSample(Output.pSample, Raw)) && _wfopen_s(&Dump, Path.c_str(), L"wb") == 0)
            {
                fwrite(Raw.data(), 1, Raw.size(), Dump);
                fclose(Dump);
            }
        }

        if (*FrameIndex < 3 || McConfig.Verbose)
        {
            sprintf_s(Name, "%s.frame.%u", Key, *FrameIndex);
            McReport(Name, "hr=%s status=0x%lx stream_status=0x%lx time=%lld duration=%lld bytes=%zu crc=%08X kind=%s",
                     McHr(hr).c_str(), Status, Output.dwStatus, Time, Duration, Frame.size(), Crcs.back(), Kind.c_str());
            sprintf_s(Name, "%s.frame.%u.attributes", Key, *FrameIndex);
            McReportSampleAttributes(Name, Output.pSample);
        }
        else
        {
            sprintf_s(Name, "%s.frame.%u", Key, *FrameIndex);
            McReport(Name, "time=%lld duration=%lld crc=%08X", Time, Duration, Crcs.back());
        }

        if (Frames != nullptr)
            Frames->push_back(std::move(Frame));

        (*FrameIndex)++;
        if (Output.pSample != Allocated.Get())
            Output.pSample->Release();
        else
            Allocated.Reset();
    }
}

static
ULONG
McRunDecode(
    _In_z_ PCSTR Key,
    _In_ const McDecodeClip& Clip,
    _In_ const std::vector<McUnit>& Units,
    _In_ const McDecodeSetup& Setup,
    _In_opt_ IMFDXGIDeviceManager* Manager)
{
    ComPtr<IMFTransform> Decoder;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFAttributes> Attributes;
    std::vector<std::vector<UINT8>> Frames;
    std::vector<UINT32> Crcs;
    std::vector<UINT8> Stream;
    std::vector<UINT8> Pattern;
    UINT FrameIndex = 0;
    CHAR Name[160];
    UINT Index;
    HRESULT hr;

    hr = McCreateObject(L"msmpeg2vdec.dll", CLSID_MSH264DecoderMFT, IID_PPV_ARGS(&Decoder));
    sprintf_s(Name, "%s.create", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    Decoder->GetAttributes(&Attributes);

    /* Turning acceleration off asks for the software decoder, on Windows and in ReactX */
    if (Setup.Software)
    {
        ComPtr<ICodecAPI> Codec;
        VARIANT Value;

        VariantInit(&Value);
        Value.vt = VT_UI4;
        Value.ulVal = 0;
        hr = Decoder.As(&Codec);
        if (SUCCEEDED(hr))
            hr = Codec->SetValue(&CODECAPI_AVDecVideoAcceleration_H264, &Value);
        sprintf_s(Name, "%s.acceleration_off", Key);
        McReport(Name, "%s", McHr(hr).c_str());
    }
    if (Setup.LowLatency && Attributes != nullptr)
    {
        sprintf_s(Name, "%s.low_latency", Key);
        McReport(Name, "%s", McHr(Attributes->SetUINT32(MF_LOW_LATENCY, TRUE)).c_str());
    }

    if (Setup.UseD3D)
    {
        hr = Decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(Manager));
        sprintf_s(Name, "%s.set_d3d_manager", Key);
        McReport(Name, "%s", McHr(hr).c_str());
        sprintf_s(Name, "%s.d3d_attributes", Key);
        McDumpAttributes(Name, Attributes.Get());
    }

    MFCreateMediaType(&Input);
    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, Setup.ElementaryStream ? MFVideoFormat_H264_ES : MFVideoFormat_H264);
    if (Setup.SetFrameSize)
    {
        MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, Clip.Width, Clip.Height);
        MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, 30, 1);
    }
    if (Setup.LengthPrefixed)
    {
        std::vector<UINT8> Config = McMakeAvcConfig(Units[0].Data);

        Input->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Config.data(), (UINT32)Config.size());
    }

    hr = Decoder->SetInputType(0, Input.Get(), MFT_SET_TYPE_TEST_ONLY);
    sprintf_s(Name, "%s.set_input_test", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    hr = Decoder->SetInputType(0, Input.Get(), 0);
    sprintf_s(Name, "%s.set_input", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    {
        ComPtr<IMFMediaType> Current;

        hr = Decoder->GetInputCurrentType(0, &Current);
        sprintf_s(Name, "%s.input_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    }

    sprintf_s(Name, "%s.typed", Key);
    McReportStreamInfo(Name, Decoder.Get());

    hr = McPickOutputType(Key, Decoder.Get(), Setup.Output, TRUE);
    if (FAILED(hr))
        return 1;

    {
        ComPtr<IMFMediaType> Current;
        DWORD Flags = 0;

        hr = Decoder->GetOutputCurrentType(0, &Current);
        sprintf_s(Name, "%s.output_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
        sprintf_s(Name, "%s.ready", Key);
        McReportStreamInfo(Name, Decoder.Get());
        hr = Decoder->GetInputStatus(0, &Flags);
        sprintf_s(Name, "%s.input_status", Key);
        McReport(Name, "%s 0x%lx", McHr(hr).c_str(), Flags);
        Flags = 0;
        hr = Decoder->GetOutputStatus(&Flags);
        sprintf_s(Name, "%s.output_status", Key);
        McReport(Name, "%s 0x%lx", McHr(hr).c_str(), Flags);
        sprintf_s(Name, "%s.output_attributes", Key);
        {
            ComPtr<IMFAttributes> OutputAttributes;

            if (SUCCEEDED(Decoder->GetOutputStreamAttributes(0, &OutputAttributes)))
                McDumpAttributes(Name, OutputAttributes.Get());
        }
    }

    sprintf_s(Name, "%s.begin_streaming", Key);
    McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)).c_str());
    sprintf_s(Name, "%s.start_of_stream", Key);
    McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)).c_str());

    /* Annex B access units, or the same bytes cut into fixed size pieces */
    std::vector<McUnit> Feed;

    if (Setup.ChunkSize != 0)
    {
        for (const McUnit& Unit : Units)
            Stream.insert(Stream.end(), Unit.Data.begin(), Unit.Data.end());
        for (SIZE_T Offset = 0; Offset < Stream.size(); Offset += Setup.ChunkSize)
        {
            McUnit Piece;

            Piece.Data.assign(Stream.begin() + Offset, Stream.begin() + std::min(Stream.size(), Offset + Setup.ChunkSize));
            Piece.Time = -1;
            Piece.Duration = 0;
            Piece.IsKey = Offset == 0;
            Feed.push_back(std::move(Piece));
        }
    }
    else
    {
        Feed = Units;
        if (Setup.LengthPrefixed)
        {
            for (McUnit& Unit : Feed)
                Unit.Data = McToLengthPrefixed(Unit.Data);
        }
    }

    for (Index = 0; Index < Feed.size(); Index++)
    {
        ComPtr<IMFSample> Sample;
        LONGLONG Time = Setup.Timestamps ? Feed[Index].Time : -1;

        hr = McMakeMemorySample(Feed[Index].Data.data(), (DWORD)Feed[Index].Data.size(), Time,
                                Setup.Timestamps ? Feed[Index].Duration : 0, &Sample);
        if (Feed[Index].IsKey)
            Sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);

        if (Setup.FlushMidway && Index == Feed.size() / 2)
        {
            sprintf_s(Name, "%s.flush", Key);
            McReport(Name, "%s at=%u", McHr(Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)).c_str(), Index);
            /* Resume at the next key frame, with a discontinuity as a seek would */
            while (Index < Feed.size() && !Feed[Index].IsKey)
                Index++;
            if (Index == Feed.size())
                break;
            Sample.Reset();
            McMakeMemorySample(Feed[Index].Data.data(), (DWORD)Feed[Index].Data.size(), Feed[Index].Time, Feed[Index].Duration, &Sample);
            Sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
            Sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
        }

        hr = Decoder->ProcessInput(0, Sample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            sprintf_s(Name, "%s.not_accepting", Key);
            McReport(Name, "at=%u", Index);
            McDrainOutput(Key, Decoder.Get(), Setup, Clip.Width, Clip.Height, &FrameIndex, Crcs, &Frames);
            hr = Decoder->ProcessInput(0, Sample.Get(), 0);
        }

        if (FAILED(hr) || Index < 2 || McConfig.Verbose)
        {
            sprintf_s(Name, "%s.process_input.%u", Key, Index);
            McReport(Name, "%s", McHr(hr).c_str());
        }

        if (FAILED(hr))
            return 1;

        {
            DWORD Flags = 0;

            if (Index < 2)
            {
                Decoder->GetOutputStatus(&Flags);
                sprintf_s(Name, "%s.output_status.%u", Key, Index);
                McReport(Name, "0x%lx", Flags);
            }
        }

        hr = McDrainOutput(Key, Decoder.Get(), Setup, Clip.Width, Clip.Height, &FrameIndex, Crcs, &Frames);
        if (FAILED(hr))
            return 1;
    }

    sprintf_s(Name, "%s.frames_before_drain", Key);
    McReport(Name, "%u", FrameIndex);

    if (!Setup.DrainWithoutEos)
    {
        sprintf_s(Name, "%s.end_of_stream", Key);
        McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)).c_str());
    }
    sprintf_s(Name, "%s.drain", Key);
    McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
    hr = McDrainOutput(Key, Decoder.Get(), Setup, Clip.Width, Clip.Height, &FrameIndex, Crcs, &Frames);

    sprintf_s(Name, "%s.frames", Key);
    McReport(Name, "%u", FrameIndex);

    /* Compares against the encoder input, which does not depend on the decoder under test */
    if (Setup.Output == MFVideoFormat_NV12 && !Frames.empty())
    {
        double Lowest = 99.0;
        double Total = 0;
        UINT32 Combined = 0;

        for (Index = 0; Index < Frames.size(); Index++)
        {
            double Psnr;

            McMakePattern(Pattern, Clip.Width, Clip.Height, Setup.FlushMidway ? 0 : Index);
            Psnr = (Frames[Index].size() == Pattern.size()) ? McPsnr(Frames[Index].data(), Pattern.data(), Pattern.size()) : 0;
            Lowest = std::min(Lowest, Psnr);
            Total += Psnr;
        }

        for (UINT32 Crc : Crcs)
            Combined = McCrc32(&Crc, sizeof(Crc)) ^ (Combined * 31);

        sprintf_s(Name, "%s.stream_crc", Key);
        McReport(Name, "%08X", Combined);
        if (!Setup.FlushMidway)
        {
            sprintf_s(Name, "%s.psnr", Key);
            McReport(Name, "min=%.2f avg=%.2f", Lowest, Total / Frames.size());
        }
    }

    sprintf_s(Name, "%s.end_streaming", Key);
    McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0)).c_str());

    if (Setup.UseD3D)
    {
        sprintf_s(Name, "%s.clear_d3d_manager", Key);
        McReport(Name, "%s", McHr(Decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0)).c_str());
    }

    return 0;
}

/* SetInputType and SetOutputType edge cases on a fresh decoder */
static
ULONG
McCheckTypes(VOID)
{
    ComPtr<IMFTransform> Decoder;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFMediaType> Output;
    HRESULT hr;

    hr = McCreateObject(L"msmpeg2vdec.dll", CLSID_MSH264DecoderMFT, IID_PPV_ARGS(&Decoder));
    if (FAILED(hr))
        return 1;

    MFCreateMediaType(&Input);
    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    McReport("types.input_nv12", "%s", McHr(Decoder->SetInputType(0, Input.Get(), 0)).c_str());

    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    McReport("types.input_audio_major", "%s", McHr(Decoder->SetInputType(0, Input.Get(), 0)).c_str());

    McReport("types.input_bad_stream", "%s", McHr(Decoder->SetInputType(1, Input.Get(), 0)).c_str());

    Output.Reset();
    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 640, 480);
    McReport("types.output_before_input", "%s", McHr(Decoder->SetOutputType(0, Output.Get(), 0)).c_str());

    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    McReport("types.input_h264_bare", "%s", McHr(Decoder->SetInputType(0, Input.Get(), 0)).c_str());
    McListOutputTypes("types.bare.output_types", Decoder.Get());
    McReportStreamInfo("types.bare", Decoder.Get());

    McReport("types.null_input", "%s", McHr(Decoder->SetInputType(0, nullptr, 0)).c_str());
    {
        ComPtr<IMFMediaType> Current;

        McReport("types.null_input.current", "%s", McHr(Decoder->GetInputCurrentType(0, &Current)).c_str());
    }

    MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, 1920, 1080);
    MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, 24000, 1001);
    MFSetAttributeRatio(Input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 4, 3);
    Input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    McReport("types.input_h264_1080", "%s", McHr(Decoder->SetInputType(0, Input.Get(), 0)).c_str());
    McListOutputTypes("types.1080.output_types", Decoder.Get());
    McReportStreamInfo("types.1080", Decoder.Get());

    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 1920, 1080);
    McReport("types.output_partial", "%s", McHr(Decoder->SetOutputType(0, Output.Get(), 0)).c_str());
    {
        ComPtr<IMFMediaType> Current;

        hr = Decoder->GetOutputCurrentType(0, &Current);
        McReport("types.output_partial.current", "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    }

    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    McReport("types.output_rgb32", "%s", McHr(Decoder->SetOutputType(0, Output.Get(), 0)).c_str());

    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_YUY2);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 1280, 720);
    McReport("types.output_wrong_size", "%s", McHr(Decoder->SetOutputType(0, Output.Get(), 0)).c_str());

    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, 1920, 1080);
    McReport("types.output_p010", "%s", McHr(Decoder->SetOutputType(0, Output.Get(), 0)).c_str());

    /* Changing the input type with an output set */
    MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, 1280, 720);
    McReport("types.input_change", "%s", McHr(Decoder->SetInputType(0, Input.Get(), 0)).c_str());
    {
        ComPtr<IMFMediaType> Current;

        hr = Decoder->GetOutputCurrentType(0, &Current);
        McReport("types.input_change.output_current", "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    }

    {
        ComPtr<ICodecAPI> Codec;
        VARIANT Value;

        if (SUCCEEDED(Decoder.As(&Codec)))
        {
            static const struct
            {
                PCSTR Name;
                const GUID* Api;
            } Apis[] =
            {
                { "AVDecVideoAcceleration_H264", &CODECAPI_AVDecVideoAcceleration_H264 },
                { "AVLowLatencyMode", &CODECAPI_AVLowLatencyMode },
                { "AVDecNumWorkerThreads", &CODECAPI_AVDecNumWorkerThreads },
                { "AVDecVideoMaxCodedWidth", &CODECAPI_AVDecVideoMaxCodedWidth },
                { "AVDecVideoMaxCodedHeight", &CODECAPI_AVDecVideoMaxCodedHeight },
                { "AVDecVideoThumbnailGenerationMode", &CODECAPI_AVDecVideoThumbnailGenerationMode },
                { "AVDecVideoDropPicWithMissingRef", &CODECAPI_AVDecVideoDropPicWithMissingRef },
                { "AVDecVideoSoftwareDeinterlaceMode", &CODECAPI_AVDecVideoSoftwareDeinterlaceMode },
                { "AVDecVideoFastDecodeMode", &CODECAPI_AVDecVideoFastDecodeMode },
                { "AVDecSoftwareDynamicFormatChange", &CODECAPI_AVDecSoftwareDynamicFormatChange },
                { "AVDecDisableVideoPostProcessing", &CODECAPI_AVDecDisableVideoPostProcessing },
                { "AVDecVideoH264ErrorConcealment", &CODECAPI_AVDecVideoH264ErrorConcealment },
                { "AVPriorityControl", &CODECAPI_AVPriorityControl },
                { "AVRealtimeControl", &CODECAPI_AVRealtimeControl },
                { "AVDecVideoCodecType", &CODECAPI_AVDecVideoCodecType },
                { "AVDecVideoDXVAMode", &CODECAPI_AVDecVideoDXVAMode },
                { "AVDecVideoDXVABusEncryption", &CODECAPI_AVDecVideoDXVABusEncryption },
                { "AVDecVideoSWPowerLevel", &CODECAPI_AVDecVideoSWPowerLevel },
                { "AVDecVideoInputScanType", &CODECAPI_AVDecVideoInputScanType },
                { "AVDecVideoProcDeinterlaceCSC", &CODECAPI_AVDecVideoProcDeinterlaceCSC },
                { "AVDecVideoMPEG2ErrorConcealment", &CODECAPI_AVDecVideoMPEG2ErrorConcealment },
                { "AVEncCommonRateControlMode", &CODECAPI_AVEncCommonRateControlMode },
            };
            CHAR Name[128];

            for (const auto& Each : Apis)
            {
                VariantInit(&Value);
                sprintf_s(Name, "codecapi.%s.supported", Each.Name);
                McReport(Name, "%s", McHr(Codec->IsSupported(Each.Api)).c_str());
                sprintf_s(Name, "codecapi.%s.modifiable", Each.Name);
                McReport(Name, "%s", McHr(Codec->IsModifiable(Each.Api)).c_str());
                hr = Codec->GetValue(Each.Api, &Value);
                sprintf_s(Name, "codecapi.%s.value", Each.Name);
                McReport(Name, "%s vt=%u %lu", McHr(hr).c_str(), Value.vt, Value.vt == VT_UI4 ? Value.ulVal : (ULONG)Value.ullVal);
                VariantClear(&Value);
            }

            VariantInit(&Value);
            Value.vt = VT_UI4;
            Value.ulVal = 1;
            McReport("codecapi.set_low_latency", "%s", McHr(Codec->SetValue(&CODECAPI_AVLowLatencyMode, &Value)).c_str());
            {
                ComPtr<IMFAttributes> Attributes;
                UINT32 LowLatency = 7;

                Decoder->GetAttributes(&Attributes);
                Attributes->GetUINT32(MF_LOW_LATENCY, &LowLatency);
                McReport("codecapi.set_low_latency.attribute", "%u", LowLatency);
            }
            Value.vt = VT_BOOL;
            Value.boolVal = VARIANT_TRUE;
            McReport("codecapi.set_low_latency_bool", "%s", McHr(Codec->SetValue(&CODECAPI_AVLowLatencyMode, &Value)).c_str());
            Value.vt = VT_UI4;
            Value.ulVal = 0;
            McReport("codecapi.set_acceleration_off", "%s", McHr(Codec->SetValue(&CODECAPI_AVDecVideoAcceleration_H264, &Value)).c_str());
            Value.ulVal = 2;
            McReport("codecapi.set_threads", "%s", McHr(Codec->SetValue(&CODECAPI_AVDecNumWorkerThreads, &Value)).c_str());
            {
                VARIANT* Values = nullptr;
                ULONG Count = 0;

                hr = Codec->GetParameterValues(&CODECAPI_AVDecVideoAcceleration_H264, &Values, &Count);
                McReport("codecapi.parameter_values", "%s %lu", McHr(hr).c_str(), Count);
                if (SUCCEEDED(hr))
                    CoTaskMemFree(Values);
            }
        }
    }

    return 0;
}

ULONG
McRunH264DecoderSuite(VOID)
{
    static const McDecodeClip Clips[] =
    {
        { "main_b", 640, 360, 24, eAVEncH264VProfile_Main, 2 },
        { "base", 352, 288, 12, eAVEncH264VProfile_Base, 0 },
        { "high_b", 1280, 720, 12, eAVEncH264VProfile_High, 1 },
        { "high_b3", 640, 360, 30, eAVEncH264VProfile_High, 3 },
        { "base_long", 320, 240, 45, eAVEncH264VProfile_Base, 0 },
    };
    ComPtr<IMFDXGIDeviceManager> Manager;
    ComPtr<ID3D11Device> Device;
    ULONG Failures = 0;
    CHAR Key[96];
    HRESULT hr;

    Failures += McCheckTypes();

    hr = McCreateD3DDevice(&Device);
    if (SUCCEEDED(hr))
        hr = McCreateDeviceManager(Device.Get(), &Manager);
    McReport("h264dec.d3d", "%s", McHr(hr).c_str());

    for (const McDecodeClip& Clip : Clips)
    {
        std::vector<McUnit> Units;

        hr = McEncodeReferenceH264(Clip.Width, Clip.Height, Clip.Frames, Clip.Profile, Clip.BFrames, Units);
        sprintf_s(Key, "clip.%s", Clip.Name);
        McReport(Key, "%s units=%zu", McHr(hr).c_str(), Units.size());
        if (FAILED(hr) || Units.empty())
        {
            Failures++;
            continue;
        }

        {
            McDecodeSetup Setup;

            sprintf_s(Key, "%s.sw", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        if (Manager != nullptr)
        {
            McDecodeSetup Setup;

            Setup.UseD3D = TRUE;
            sprintf_s(Key, "%s.d3d", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, Manager.Get());
        }

        {
            McDecodeSetup Setup;

            Setup.Software = TRUE;
            sprintf_s(Key, "%s.swaccel", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        if (Manager != nullptr)
        {
            McDecodeSetup Setup;

            Setup.Software = TRUE;
            Setup.UseD3D = TRUE;
            sprintf_s(Key, "%s.swaccel_d3d", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, Manager.Get());
        }

        if (Clip.BFrames == 0)
            continue;

        {
            McDecodeSetup Setup;

            Setup.LowLatency = TRUE;
            sprintf_s(Key, "%s.lowlatency", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.SetFrameSize = FALSE;
            sprintf_s(Key, "%s.nosize", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.LengthPrefixed = TRUE;
            sprintf_s(Key, "%s.avcc", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.ElementaryStream = TRUE;
            Setup.ChunkSize = 3000;
            sprintf_s(Key, "%s.es_chunks", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.Timestamps = FALSE;
            sprintf_s(Key, "%s.notime", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.FlushMidway = TRUE;
            sprintf_s(Key, "%s.flush", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.DrainWithoutEos = TRUE;
            Setup.Output = MFVideoFormat_YV12;
            sprintf_s(Key, "%s.yv12", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, nullptr);
        }

        if (Manager != nullptr)
        {
            McDecodeSetup Setup;

            Setup.UseD3D = TRUE;
            Setup.LowLatency = TRUE;
            Setup.FlushMidway = TRUE;
            sprintf_s(Key, "%s.d3d_flush", Clip.Name);
            Failures += McRunDecode(Key, Clip, Units, Setup, Manager.Get());
        }
    }

    /* A picture size change mid stream; frames are read at the smaller size so both halves fit */
    {
        static const McDecodeClip Resize = { "resize", 320, 240, 16, eAVEncH264VProfile_Main, 0 };
        std::vector<McUnit> First;
        std::vector<McUnit> Second;

        hr = McEncodeReferenceH264(320, 240, 8, eAVEncH264VProfile_Main, 0, First);
        if (SUCCEEDED(hr))
            hr = McEncodeReferenceH264(640, 360, 8, eAVEncH264VProfile_Main, 0, Second);
        McReport("clip.resize", "%s units=%zu+%zu", McHr(hr).c_str(), First.size(), Second.size());
        if (FAILED(hr) || First.empty() || Second.empty())
            return Failures + 1;

        for (McUnit& Unit : Second)
        {
            Unit.Time += First.back().Time + First.back().Duration;
            First.push_back(std::move(Unit));
        }

        {
            McDecodeSetup Setup;

            Failures += McRunDecode("resize.sw", Resize, First, Setup, nullptr);
        }

        {
            McDecodeSetup Setup;

            Setup.Software = TRUE;
            Failures += McRunDecode("resize.swaccel", Resize, First, Setup, nullptr);
        }

        if (Manager != nullptr)
        {
            McDecodeSetup Setup;

            Setup.UseD3D = TRUE;
            Failures += McRunDecode("resize.d3d", Resize, First, Setup, Manager.Get());
        }

        {
            McDecodeSetup Setup;

            Setup.ElementaryStream = TRUE;
            Setup.ChunkSize = 1500;
            Failures += McRunDecode("resize.es_chunks", Resize, First, Setup, nullptr);
        }
    }

    return Failures;
}
