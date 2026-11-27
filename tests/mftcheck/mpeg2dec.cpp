/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The other msmpeg2vdec transforms: the MPEG-2 decoder and the H.264 remux
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mftcheck.hpp"

#include <algorithm>

static const CLSID McClsidMpegVideoDecoder = { 0x2d709e52, 0x123f, 0x49b5, { 0x9c, 0xbc, 0x9a, 0xf5, 0xcd, 0xe2, 0x8f, 0xb9 } };
static const CLSID McClsidH264Remux = { 0x05a47ebb, 0x8bf0, 0x4cbf, { 0xad, 0x2f, 0x3b, 0x71, 0xd7, 0x58, 0x66, 0xf5 } };

struct McRemuxSetup
{
    PCSTR Name;
    UINT ChunkSize;
    BOOLEAN Timestamps;
    BOOLEAN SetFrameSize;
    BOOLEAN MarkIPictures;
    BOOLEAN FlushMidway;
};

/* Every output the remux has right now, reported one line per sample */
static
HRESULT
McCollectRemuxOutput(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Remux,
    _Inout_ UINT* OutputIndex,
    _Inout_ UINT32* StreamCrc)
{
    CHAR Name[160];
    HRESULT hr;

    for (;;)
    {
        MFT_OUTPUT_STREAM_INFO Info = {};
        MFT_OUTPUT_DATA_BUFFER Output = {};
        ComPtr<IMFSample> Allocated;
        ComPtr<IMFMediaBuffer> Memory;
        std::vector<UINT8> Data;
        LONGLONG Time = -1;
        LONGLONG Duration = -1;
        DWORD Status = 0;
        UINT32 Crc;

        Remux->GetOutputStreamInfo(0, &Info);
        if ((Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) == 0)
        {
            MFCreateSample(&Allocated);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, 1 << 20), &Memory);
            Allocated->AddBuffer(Memory.Get());
            Output.pSample = Allocated.Get();
        }

        hr = Remux->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
            Output.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_OK;

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            sprintf_s(Name, "%s.stream_change", Key);
            McReport(Name, "output=%u status=0x%lx stream_status=0x%lx", *OutputIndex, Status, Output.dwStatus);
            sprintf_s(Name, "%s.after_change.output_types", Key);
            McListOutputTypes(Name, Remux);
            {
                ComPtr<IMFMediaType> Type;

                hr = Remux->GetOutputAvailableType(0, 0, &Type);
                if (SUCCEEDED(hr))
                    hr = Remux->SetOutputType(0, Type.Get(), 0);
                sprintf_s(Name, "%s.after_change.set_output", Key);
                McReport(Name, "%s", McHr(hr).c_str());
                if (FAILED(hr))
                    return hr;
            }
            continue;
        }

        if (FAILED(hr) || Output.pSample == nullptr)
        {
            sprintf_s(Name, "%s.process_output", Key);
            McReport(Name, "%s output=%u", McHr(hr).c_str(), *OutputIndex);
            return FAILED(hr) ? hr : E_FAIL;
        }

        McReadSample(Output.pSample, Data);
        Output.pSample->GetSampleTime(&Time);
        Output.pSample->GetSampleDuration(&Duration);
        Crc = McCrc32(Data.data(), Data.size());
        *StreamCrc = McCrc32(&Crc, sizeof(Crc)) ^ (*StreamCrc * 31);

        sprintf_s(Name, "%s.output.%u", Key, *OutputIndex);
        McReport(Name, "status=0x%lx stream_status=0x%lx time=%lld duration=%lld bytes=%zu crc=%08X", Status, Output.dwStatus, Time,
                 Duration, Data.size(), Crc);
        if (*OutputIndex < 3 || McConfig.Verbose)
        {
            ComPtr<IMFAttributes> Attributes;

            sprintf_s(Name, "%s.output.%u.attributes", Key, *OutputIndex);
            if (SUCCEEDED(Output.pSample->QueryInterface(IID_PPV_ARGS(&Attributes))))
                McReport(Name, "%s", McDescribeType(Attributes.Get()).c_str());
        }

        (*OutputIndex)++;
        if (Output.pSample != Allocated.Get())
            Output.pSample->Release();
    }
}

static
ULONG
McRunRemux(
    _In_ const McRemuxSetup& Setup,
    _In_ const std::vector<McUnit>& Units)
{
    ComPtr<IMFTransform> Remux;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFAttributes> Attributes;
    std::vector<UINT8> Stream;
    std::vector<McUnit> Feed;
    UINT32 StreamCrc = 0;
    UINT OutputIndex = 0;
    CHAR Key[64];
    CHAR Name[160];
    UINT Index;
    HRESULT hr;

    sprintf_s(Key, "remux.%s", Setup.Name);
    hr = McCreateObject(L"msmpeg2vdec.dll", McClsidH264Remux, IID_PPV_ARGS(&Remux));
    sprintf_s(Name, "%s.create", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    if (Setup.MarkIPictures && SUCCEEDED(Remux->GetAttributes(&Attributes)))
    {
        sprintf_s(Name, "%s.mark_i_pictures", Key);
        McReport(Name, "%s", McHr(Attributes->SetUINT32(MFT_REMUX_MARK_I_PICTURE_AS_CLEAN_POINT, TRUE)).c_str());
    }

    MFCreateMediaType(&Input);
    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264_ES);
    if (Setup.SetFrameSize)
    {
        MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, 640, 360);
        MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, 30, 1);
    }

    sprintf_s(Name, "%s.output_before_input", Key);
    McListOutputTypes(Name, Remux.Get());
    hr = Remux->SetInputType(0, Input.Get(), 0);
    sprintf_s(Name, "%s.set_input", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return 1;

    {
        ComPtr<IMFMediaType> Current;

        hr = Remux->GetInputCurrentType(0, &Current);
        sprintf_s(Name, "%s.input_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    }

    sprintf_s(Name, "%s.output_types", Key);
    McListOutputTypes(Name, Remux.Get());
    sprintf_s(Name, "%s.typed", Key);
    McReportStreamInfo(Name, Remux.Get());

    {
        ComPtr<IMFMediaType> Output;
        ComPtr<IMFMediaType> Current;

        hr = Remux->GetOutputAvailableType(0, 0, &Output);
        if (SUCCEEDED(hr))
            hr = Remux->SetOutputType(0, Output.Get(), 0);
        sprintf_s(Name, "%s.set_output", Key);
        McReport(Name, "%s", McHr(hr).c_str());
        if (FAILED(hr))
            return 1;

        hr = Remux->GetOutputCurrentType(0, &Current);
        sprintf_s(Name, "%s.output_current", Key);
        McReport(Name, "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    }

    sprintf_s(Name, "%s.ready", Key);
    McReportStreamInfo(Name, Remux.Get());
    {
        DWORD Flags = 0;

        hr = Remux->GetInputStatus(0, &Flags);
        sprintf_s(Name, "%s.input_status", Key);
        McReport(Name, "%s 0x%lx", McHr(hr).c_str(), Flags);
    }

    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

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
            Piece.IsKey = FALSE;
            Feed.push_back(std::move(Piece));
        }
    }
    else
    {
        Feed = Units;
    }

    for (Index = 0; Index < Feed.size(); Index++)
    {
        ComPtr<IMFSample> Sample;

        if (Setup.FlushMidway && Index == Feed.size() / 2)
        {
            sprintf_s(Name, "%s.flush", Key);
            McReport(Name, "%s at=%u", McHr(Remux->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)).c_str(), Index);
        }

        McMakeMemorySample(Feed[Index].Data.data(), (DWORD)Feed[Index].Data.size(), Setup.Timestamps ? Feed[Index].Time : -1,
                           Setup.Timestamps ? Feed[Index].Duration : 0, &Sample);
        hr = Remux->ProcessInput(0, Sample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            sprintf_s(Name, "%s.not_accepting", Key);
            McReport(Name, "at=%u", Index);
            McCollectRemuxOutput(Key, Remux.Get(), &OutputIndex, &StreamCrc);
            hr = Remux->ProcessInput(0, Sample.Get(), 0);
        }

        if (FAILED(hr) || Index < 2 || McConfig.Verbose)
        {
            sprintf_s(Name, "%s.process_input.%u", Key, Index);
            McReport(Name, "%s", McHr(hr).c_str());
        }
        if (FAILED(hr))
            return 1;

        if (FAILED(McCollectRemuxOutput(Key, Remux.Get(), &OutputIndex, &StreamCrc)))
            return 1;
    }

    sprintf_s(Name, "%s.outputs_before_drain", Key);
    McReport(Name, "%u", OutputIndex);
    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    sprintf_s(Name, "%s.drain", Key);
    McReport(Name, "%s", McHr(Remux->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
    McCollectRemuxOutput(Key, Remux.Get(), &OutputIndex, &StreamCrc);

    sprintf_s(Name, "%s.outputs", Key);
    McReport(Name, "%u", OutputIndex);
    sprintf_s(Name, "%s.stream_crc", Key);
    McReport(Name, "%08X", StreamCrc);
    Remux->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    return 0;
}

ULONG
McRunMpeg2DecoderSuite(VOID)
{
    static const McRemuxSetup Setups[] =
    {
        { "units", 0, TRUE, TRUE, FALSE, FALSE },
        { "chunks", 3000, FALSE, TRUE, FALSE, FALSE },
        { "nosize", 0, TRUE, FALSE, FALSE, FALSE },
        { "mark_i", 0, TRUE, TRUE, TRUE, FALSE },
        { "flush", 0, TRUE, TRUE, FALSE, TRUE },
    };
    ComPtr<IUnknown> Unknown;
    std::vector<McUnit> Units;
    ULONG Failures = 0;
    HRESULT hr;

    /* Windows editions without the MPEG-2 license refuse to create the decoder */
    hr = McCreateObject(L"msmpeg2vdec.dll", McClsidMpegVideoDecoder, IID_PPV_ARGS(&Unknown));
    McReport("mpegvdec.create", "%s", McHr(hr).c_str());

    hr = McEncodeReferenceH264(640, 360, 24, eAVEncH264VProfile_Main, 2, Units);
    McReport("remux.clip", "%s units=%zu", McHr(hr).c_str(), Units.size());
    if (FAILED(hr) || Units.empty())
        return 1;

    for (const McRemuxSetup& Setup : Setups)
        Failures += McRunRemux(Setup, Units);

    return Failures;
}
