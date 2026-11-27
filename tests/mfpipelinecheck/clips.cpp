/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test clips made with the sink writer the process has loaded
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <math.h>
#include <algorithm>

#define CLIP_WIDTH          640
#define CLIP_HEIGHT         360
#define CLIP_FPS            30
#define CLIP_FRAMES         60
#define CLIP_FRAME_TIME     (10000000LL / CLIP_FPS)
#define CLIP_VIDEO_BITRATE  1500000

/* The picture for frame Index: a gradient with a bar that moves one step a frame */
static
VOID
ClipVideoFrame(
    _Out_writes_bytes_(CLIP_WIDTH * CLIP_HEIGHT * 3 / 2) BYTE* Frame,
    _In_ UINT Index)
{
    BYTE* Chroma = Frame + CLIP_WIDTH * CLIP_HEIGHT;
    UINT Bar = (Index * 8) % CLIP_WIDTH;
    UINT X;
    UINT Y;

    for (Y = 0; Y < CLIP_HEIGHT; Y++)
    {
        for (X = 0; X < CLIP_WIDTH; X++)
        {
            BYTE Luma = (BYTE)(16 + (X + Y) * 200 / (CLIP_WIDTH + CLIP_HEIGHT));

            if (X >= Bar && X < Bar + 32)
                Luma = 235;
            Frame[Y * CLIP_WIDTH + X] = Luma;
        }
    }

    for (Y = 0; Y < CLIP_HEIGHT / 2; Y++)
    {
        for (X = 0; X < CLIP_WIDTH / 2; X++)
        {
            Chroma[Y * CLIP_WIDTH + X * 2] = (BYTE)(64 + (X * 128) / (CLIP_WIDTH / 2));
            Chroma[Y * CLIP_WIDTH + X * 2 + 1] = (BYTE)(64 + (Y * 128) / (CLIP_HEIGHT / 2));
        }
    }
}

static
HRESULT
ClipMakeSample(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ DWORD Size,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _Out_ ComPtr<IMFSample>& Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Target;
    HRESULT hr;

    hr = MFCreateMemoryBuffer(Size, &Buffer);
    if (FAILED(hr))
        return hr;
    Buffer->Lock(&Target, nullptr, nullptr);
    memcpy(Target, Data, Size);
    Buffer->Unlock();
    Buffer->SetCurrentLength(Size);

    hr = MFCreateSample(&Sample);
    if (FAILED(hr))
        return hr;
    Sample->AddBuffer(Buffer.Get());
    Sample->SetSampleTime(Time);
    Sample->SetSampleDuration(Duration);
    return S_OK;
}

static
HRESULT
ClipAudioTypes(
    _In_ REFGUID Subtype,
    _In_ UINT32 Rate,
    _In_ UINT32 OutputBytesPerSecond,
    _Out_ ComPtr<IMFMediaType>& Output,
    _Out_ ComPtr<IMFMediaType>& Input)
{
    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Output->SetGUID(MF_MT_SUBTYPE, Subtype);
    Output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    Output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, OutputBytesPerSecond);

    /* The MP3 encoder only takes types without a sample size */
    if (IsEqualGUID(Subtype, MFAudioFormat_MP3))
        Output->DeleteItem(MF_MT_AUDIO_BITS_PER_SAMPLE);

    MFCreateMediaType(&Input);
    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Input->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    Input->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Input->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    Input->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    Input->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * 4);
    return S_OK;
}

/* Stereo 16 bit tone, 440 Hz left and 660 Hz right, starting at frame First */
static
VOID
ClipAudioBlock(
    _Out_writes_(Frames * 2) INT16* Samples,
    _In_ UINT32 Rate,
    _In_ UINT64 First,
    _In_ UINT32 Frames)
{
    UINT32 Index;
    double Time;

    for (Index = 0; Index < Frames; Index++)
    {
        Time = (double)(First + Index) / Rate;
        Samples[Index * 2] = (INT16)(8000.0 * sin(2.0 * 3.14159265358979 * 440.0 * Time));
        Samples[Index * 2 + 1] = (INT16)(8000.0 * sin(2.0 * 3.14159265358979 * 660.0 * Time));
    }
}

struct ClipRecipe
{
    PCWSTR Path;
    BOOLEAN Video;
    GUID VideoSubtype;
    BOOLEAN Hardware;
    BOOLEAN Audio;
    GUID AudioSubtype;
    UINT32 AudioRate;
    UINT32 AudioBytesPerSecond;
    const GUID* Container;
};

static
HRESULT
ClipWrite(
    _Inout_ CheckContext& Context,
    _In_ const ClipRecipe& Recipe)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFSample> Sample;
    std::vector<BYTE> Frame(CLIP_WIDTH * CLIP_HEIGHT * 3 / 2);
    std::vector<INT16> Pcm;
    DWORD VideoStream = 0;
    DWORD AudioStream = 0;
    UINT64 AudioDone = 0;
    UINT64 AudioTotal;
    UINT32 Chunk;
    UINT Index;
    HRESULT hr;

    MFCreateAttributes(&Attributes, 4);
    Attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, Recipe.Hardware);
    if (Recipe.Hardware && Context.Manager != nullptr)
        Attributes->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, Context.Manager.Get());
    if (Recipe.Container != nullptr)
        Attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, *Recipe.Container);

    hr = MFCreateSinkWriterFromURL(Recipe.Path, nullptr, Attributes.Get(), &Writer);
    if (FAILED(hr))
        return hr;

    if (Recipe.Video)
    {
        MFCreateMediaType(&Output);
        Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Output->SetGUID(MF_MT_SUBTYPE, Recipe.VideoSubtype);
        Output->SetUINT32(MF_MT_AVG_BITRATE, CLIP_VIDEO_BITRATE);
        Output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, CLIP_WIDTH, CLIP_HEIGHT);
        MFSetAttributeRatio(Output.Get(), MF_MT_FRAME_RATE, CLIP_FPS, 1);
        MFSetAttributeRatio(Output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = Writer->AddStream(Output.Get(), &VideoStream);
        if (FAILED(hr))
            return hr;

        MFCreateMediaType(&Input);
        Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        Input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, CLIP_WIDTH, CLIP_HEIGHT);
        MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, CLIP_FPS, 1);
        MFSetAttributeRatio(Input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = Writer->SetInputMediaType(VideoStream, Input.Get(), nullptr);
        if (FAILED(hr))
            return hr;
    }

    if (Recipe.Audio)
    {
        ClipAudioTypes(Recipe.AudioSubtype, Recipe.AudioRate, Recipe.AudioBytesPerSecond, Output, Input);
        hr = Writer->AddStream(Output.Get(), &AudioStream);
        if (FAILED(hr))
            return hr;
        hr = Writer->SetInputMediaType(AudioStream, Input.Get(), nullptr);
        if (FAILED(hr))
            return hr;
    }

    hr = Writer->BeginWriting();
    if (FAILED(hr))
        return hr;

    /* Two seconds; audio goes in chunks that keep pace with the frames */
    AudioTotal = (UINT64)Recipe.AudioRate * CLIP_FRAMES / CLIP_FPS;
    for (Index = 0; Index < CLIP_FRAMES; Index++)
    {
        if (Recipe.Video)
        {
            ClipVideoFrame(Frame.data(), Index);
            hr = ClipMakeSample(Frame.data(), (DWORD)Frame.size(), Index * CLIP_FRAME_TIME, CLIP_FRAME_TIME, Sample);
            if (SUCCEEDED(hr))
                hr = Writer->WriteSample(VideoStream, Sample.Get());
            if (FAILED(hr))
                return hr;
        }

        while (Recipe.Audio && AudioDone < AudioTotal * (Index + 1) / CLIP_FRAMES)
        {
            Chunk = (UINT32)std::min<UINT64>(1024, AudioTotal * (Index + 1) / CLIP_FRAMES - AudioDone);
            Pcm.resize(Chunk * 2);
            ClipAudioBlock(Pcm.data(), Recipe.AudioRate, AudioDone, Chunk);
            hr = ClipMakeSample(reinterpret_cast<BYTE*>(Pcm.data()), Chunk * 4,
                                (LONGLONG)(AudioDone * 10000000ull / Recipe.AudioRate),
                                (LONGLONG)(Chunk * 10000000ull / Recipe.AudioRate), Sample);
            if (SUCCEEDED(hr))
                hr = Writer->WriteSample(AudioStream, Sample.Get());
            if (FAILED(hr))
                return hr;
            AudioDone += Chunk;
        }
    }

    return Writer->Finalize();
}

/* Writes the WAVE clip by hand, so it does not depend on the sink being tested */
static
HRESULT
ClipWriteWave(
    _In_z_ PCWSTR Path)
{
    const UINT32 Rate = 44100;
    const UINT32 Frames = Rate * 2;
    std::vector<INT16> Pcm(Frames * 2);
    WAVEFORMATEX Format = {};
    UINT32 Header[5];
    UINT32 DataHeader[2];
    DWORD Written;
    HANDLE File;

    ClipAudioBlock(Pcm.data(), Rate, 0, Frames);
    Format.wFormatTag = WAVE_FORMAT_PCM;
    Format.nChannels = 2;
    Format.nSamplesPerSec = Rate;
    Format.wBitsPerSample = 16;
    Format.nBlockAlign = 4;
    Format.nAvgBytesPerSec = Rate * 4;

    Header[0] = 'FFIR';
    Header[1] = 4 + 8 + 16 + 8 + Frames * 4;
    Header[2] = 'EVAW';
    Header[3] = ' tmf';
    Header[4] = 16;
    DataHeader[0] = 'atad';
    DataHeader[1] = Frames * 4;

    File = CreateFileW(Path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    WriteFile(File, Header, sizeof(Header), &Written, nullptr);
    WriteFile(File, &Format, 16, &Written, nullptr);
    WriteFile(File, DataHeader, sizeof(DataHeader), &Written, nullptr);
    WriteFile(File, Pcm.data(), Frames * 4, &Written, nullptr);
    CloseHandle(File);
    return S_OK;
}

VOID
CheckFindClips(
    _Inout_ CheckContext& Context)
{
    CheckClips& Clips = Context.Clips;

    Clips.AvcAac = Clips.Directory + L"\\avc_aac.mp4";
    Clips.AvcFragmented = Clips.Directory + L"\\avc_frag.mp4";
    Clips.AacOnly = Clips.Directory + L"\\aac.m4a";
    Clips.Hevc = Clips.Directory + L"\\hevc.mp4";
    Clips.Wave = Clips.Directory + L"\\tone.wav";
    Clips.Mp3 = Clips.Directory + L"\\tone.mp3";
    Clips.Adts = Clips.Directory + L"\\tone.aac";
}

static
BOOLEAN
ClipExists(
    _In_ const std::wstring& Path)
{
    return GetFileAttributesW(Path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

HRESULT
CheckMakeClips(
    _Inout_ CheckContext& Context)
{
    CheckClips& Clips = Context.Clips;
    HRESULT hr;

    CreateDirectoryW(Clips.Directory.c_str(), nullptr);
    CheckFindClips(Context);

    const ClipRecipe Recipes[] =
    {
        { Clips.AvcAac.c_str(), TRUE, MFVideoFormat_H264, FALSE, TRUE, MFAudioFormat_AAC, 48000, 16000, nullptr },
        { Clips.AvcFragmented.c_str(), TRUE, MFVideoFormat_H264, FALSE, TRUE, MFAudioFormat_AAC, 48000, 16000,
          &MFTranscodeContainerType_FMPEG4 },
        { Clips.AacOnly.c_str(), FALSE, GUID_NULL, FALSE, TRUE, MFAudioFormat_AAC, 44100, 16000, nullptr },
        { Clips.Hevc.c_str(), TRUE, MFVideoFormat_HEVC, TRUE, FALSE, GUID_NULL, 0, 0, nullptr },
        { Clips.Mp3.c_str(), FALSE, GUID_NULL, FALSE, TRUE, MFAudioFormat_MP3, 44100, 16000, nullptr },
        { Clips.Adts.c_str(), FALSE, GUID_NULL, FALSE, TRUE, MFAudioFormat_AAC, 48000, 16000,
          &MFTranscodeContainerType_ADTS },
    };

    for (const ClipRecipe& Recipe : Recipes)
    {
        if (ClipExists(Recipe.Path))
            continue;
        hr = ClipWrite(Context, Recipe);
        CheckNote("clip %ls: 0x%08lX", Recipe.Path, (ULONG)hr);
        if (FAILED(hr))
            DeleteFileW(Recipe.Path);
    }

    if (!ClipExists(Clips.Wave))
    {
        hr = ClipWriteWave(Clips.Wave.c_str());
        CheckNote("clip %ls: 0x%08lX", Clips.Wave.c_str(), (ULONG)hr);
    }

    return S_OK;
}
