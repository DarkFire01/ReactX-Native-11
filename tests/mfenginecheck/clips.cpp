/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Short H.264 and AAC clips for the media engine comparison
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfenginecheck.hpp"
#include "clips.hpp"

#include <mfreadwrite.h>
#include <math.h>

#define MC_CLIP_WIDTH 640
#define MC_CLIP_HEIGHT 360
#define MC_CLIP_RATE 30
#define MC_CLIP_FRAMES 120
#define MC_AUDIO_RATE 48000
#define MC_AUDIO_CHANNELS 2

static
HRESULT
McAddVideoStream(
    _In_ IMFSinkWriter* Writer,
    _Out_ DWORD* Stream)
{
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    HRESULT hr;

    hr = MFCreateMediaType(&Output);
    if (SUCCEEDED(hr))
        hr = MFCreateMediaType(&Input);
    if (FAILED(hr))
        return hr;

    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    Output->SetUINT32(MF_MT_AVG_BITRATE, 4000000);
    Output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, MC_CLIP_WIDTH, MC_CLIP_HEIGHT);
    MFSetAttributeRatio(Output.Get(), MF_MT_FRAME_RATE, MC_CLIP_RATE, 1);
    MFSetAttributeRatio(Output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    Input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, MC_CLIP_WIDTH, MC_CLIP_HEIGHT);
    MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, MC_CLIP_RATE, 1);
    MFSetAttributeRatio(Input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = Writer->AddStream(Output.Get(), Stream);
    if (SUCCEEDED(hr))
        hr = Writer->SetInputMediaType(*Stream, Input.Get(), nullptr);
    return hr;
}

static
HRESULT
McAddAudioStream(
    _In_ IMFSinkWriter* Writer,
    _Out_ DWORD* Stream)
{
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    HRESULT hr;

    hr = MFCreateMediaType(&Output);
    if (SUCCEEDED(hr))
        hr = MFCreateMediaType(&Input);
    if (FAILED(hr))
        return hr;

    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Output->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    Output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MC_AUDIO_RATE);
    Output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, MC_AUDIO_CHANNELS);
    Output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);

    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Input->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    Input->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Input->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MC_AUDIO_RATE);
    Input->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, MC_AUDIO_CHANNELS);
    Input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, MC_AUDIO_CHANNELS * 2);
    Input->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, MC_AUDIO_RATE * MC_AUDIO_CHANNELS * 2);

    hr = Writer->AddStream(Output.Get(), Stream);
    if (SUCCEEDED(hr))
        hr = Writer->SetInputMediaType(*Stream, Input.Get(), nullptr);
    return hr;
}

static
HRESULT
McWriteSample(
    _In_ IMFSinkWriter* Writer,
    _In_ DWORD Stream,
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ DWORD Size,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFSample> Sample;
    BYTE* Target = nullptr;
    HRESULT hr;

    hr = MFCreateMemoryBuffer(Size, &Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Target, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    memcpy(Target, Data, Size);
    Buffer->Unlock();
    Buffer->SetCurrentLength(Size);

    hr = MFCreateSample(&Sample);
    if (SUCCEEDED(hr))
        hr = Sample->AddBuffer(Buffer.Get());
    if (SUCCEEDED(hr))
        hr = Sample->SetSampleTime(Time);
    if (SUCCEEDED(hr))
        hr = Sample->SetSampleDuration(Duration);
    if (SUCCEEDED(hr))
        hr = Writer->WriteSample(Stream, Sample.Get());
    return hr;
}

/* A 440 Hz tone that steps up each second, so seeks land on audibly different audio */
static
VOID
McToneBlock(
    _Out_ std::vector<INT16>& Block,
    _In_ UINT FirstFrame,
    _In_ UINT Frames)
{
    UINT Index;

    Block.resize((SIZE_T)Frames * MC_AUDIO_CHANNELS);
    for (Index = 0; Index < Frames; Index++)
    {
        UINT Frame = FirstFrame + Index;
        double Pitch = 440.0 + 110.0 * (Frame / MC_AUDIO_RATE);
        INT16 Value = (INT16)(sin(2.0 * 3.14159265358979 * Pitch * Frame / MC_AUDIO_RATE) * 8000.0);

        Block[(SIZE_T)Index * 2] = Value;
        Block[(SIZE_T)Index * 2 + 1] = Value;
    }
}

static
HRESULT
McWriteClip(
    _In_z_ PCWSTR Path,
    _In_ BOOLEAN WithVideo,
    _In_ BOOLEAN WithAudio)
{
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFAttributes> Attributes;
    std::vector<UINT8> Frame;
    std::vector<INT16> Tone;
    DWORD VideoStream = 0;
    DWORD AudioStream = 0;
    UINT AudioFrames = MC_AUDIO_RATE / MC_CLIP_RATE;
    UINT Index;
    HRESULT hr;

    hr = MFCreateAttributes(&Attributes, 1);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    if (SUCCEEDED(hr))
        hr = MFCreateSinkWriterFromURL(Path, nullptr, Attributes.Get(), &Writer);
    if (SUCCEEDED(hr) && WithVideo)
        hr = McAddVideoStream(Writer.Get(), &VideoStream);
    if (SUCCEEDED(hr) && WithAudio)
        hr = McAddAudioStream(Writer.Get(), &AudioStream);
    if (SUCCEEDED(hr))
        hr = Writer->BeginWriting();

    for (Index = 0; SUCCEEDED(hr) && Index < MC_CLIP_FRAMES; Index++)
    {
        LONGLONG Time = (LONGLONG)Index * 10000000 / MC_CLIP_RATE;
        LONGLONG Duration = (LONGLONG)(Index + 1) * 10000000 / MC_CLIP_RATE - Time;

        if (WithVideo)
        {
            GeneratePattern(Frame, MC_CLIP_WIDTH, MC_CLIP_HEIGHT, Index);
            hr = McWriteSample(Writer.Get(), VideoStream, Frame.data(), (DWORD)Frame.size(), Time, Duration);
        }
        if (SUCCEEDED(hr) && WithAudio)
        {
            McToneBlock(Tone, Index * AudioFrames, AudioFrames);
            hr = McWriteSample(Writer.Get(), AudioStream, reinterpret_cast<const BYTE*>(Tone.data()),
                               (DWORD)(Tone.size() * sizeof(Tone[0])), Time, Duration);
        }
    }
    if (SUCCEEDED(hr))
        hr = Writer->Finalize();
    return hr;
}

HRESULT
McWriteClips(
    _In_z_ PCWSTR Directory,
    _Out_ std::wstring& AvClip,
    _Out_ std::wstring& AudioClip)
{
    HRESULT hr;

    AvClip = std::wstring(Directory) + L"\\mfengine-av.mp4";
    AudioClip = std::wstring(Directory) + L"\\mfengine-audio.m4a";

    hr = McWriteClip(AvClip.c_str(), TRUE, TRUE);
    if (SUCCEEDED(hr))
        hr = McWriteClip(AudioClip.c_str(), FALSE, TRUE);
    return hr;
}
