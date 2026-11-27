/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sink writer encoding to MP4 and the other containers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <strmif.h>
#include <codecapi.h>
#include <math.h>
#include <stdio.h>

#define WRITER_WIDTH        640
#define WRITER_HEIGHT       360
#define WRITER_FPS          30
#define WRITER_FRAMES       30
#define WRITER_FRAME_TIME   (10000000LL / WRITER_FPS)
#define WRITER_AUDIO_RATE   48000

static
HRESULT
WriterMakeSample(
    _In_ DWORD Size,
    _In_ BYTE Fill,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _Out_ ComPtr<IMFSample>& Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Data;
    DWORD Index;
    HRESULT hr;

    hr = MFCreateMemoryBuffer(Size, &Buffer);
    if (FAILED(hr))
        return hr;
    Buffer->Lock(&Data, nullptr, nullptr);
    for (Index = 0; Index < Size; Index++)
        Data[Index] = (BYTE)(Fill + (Index >> 9));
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

/* PCM tone so the encoders get something that is not silence */
static
HRESULT
WriterMakeAudio(
    _In_ UINT64 First,
    _In_ UINT32 Frames,
    _Out_ ComPtr<IMFSample>& Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    INT16* Data;
    UINT32 Index;
    HRESULT hr;

    hr = MFCreateMemoryBuffer(Frames * 4, &Buffer);
    if (FAILED(hr))
        return hr;
    Buffer->Lock(reinterpret_cast<BYTE**>(&Data), nullptr, nullptr);
    for (Index = 0; Index < Frames; Index++)
    {
        Data[Index * 2] = (INT16)(6000.0 * sin(2.0 * 3.14159265 * 440.0 * (double)(First + Index) / WRITER_AUDIO_RATE));
        Data[Index * 2 + 1] = Data[Index * 2];
    }
    Buffer->Unlock();
    Buffer->SetCurrentLength(Frames * 4);

    hr = MFCreateSample(&Sample);
    if (FAILED(hr))
        return hr;
    Sample->AddBuffer(Buffer.Get());
    Sample->SetSampleTime((LONGLONG)(First * 10000000ull / WRITER_AUDIO_RATE));
    Sample->SetSampleDuration((LONGLONG)(Frames * 10000000ull / WRITER_AUDIO_RATE));
    return S_OK;
}

static
VOID
WriterVideoTypes(
    _In_ REFGUID Encoded,
    _In_ REFGUID Input,
    _Out_ ComPtr<IMFMediaType>& Output,
    _Out_ ComPtr<IMFMediaType>& Uncompressed)
{
    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Output->SetGUID(MF_MT_SUBTYPE, Encoded);
    Output->SetUINT32(MF_MT_AVG_BITRATE, 2000000);
    Output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, WRITER_WIDTH, WRITER_HEIGHT);
    MFSetAttributeRatio(Output.Get(), MF_MT_FRAME_RATE, WRITER_FPS, 1);
    MFSetAttributeRatio(Output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    MFCreateMediaType(&Uncompressed);
    Uncompressed->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Uncompressed->SetGUID(MF_MT_SUBTYPE, Input);
    Uncompressed->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(Uncompressed.Get(), MF_MT_FRAME_SIZE, WRITER_WIDTH, WRITER_HEIGHT);
    MFSetAttributeRatio(Uncompressed.Get(), MF_MT_FRAME_RATE, WRITER_FPS, 1);
    MFSetAttributeRatio(Uncompressed.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
}

static
VOID
WriterAudioTypes(
    _In_ REFGUID Encoded,
    _In_ UINT32 Rate,
    _In_ UINT32 BytesPerSecond,
    _Out_ ComPtr<IMFMediaType>& Output,
    _Out_ ComPtr<IMFMediaType>& Pcm)
{
    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Output->SetGUID(MF_MT_SUBTYPE, Encoded);
    Output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    if (!IsEqualGUID(Encoded, MFAudioFormat_MP3))
        Output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (BytesPerSecond != 0)
        Output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, BytesPerSecond);
    if (IsEqualGUID(Encoded, MFAudioFormat_PCM))
        Output->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);

    MFCreateMediaType(&Pcm);
    Pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    Pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    Pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    Pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * 4);
}

/* Lists the transforms the writer put on a stream, and whether each one is hardware */
static
VOID
WriterDumpTransforms(
    _In_z_ PCSTR Prefix,
    _In_ IMFSinkWriter* Writer,
    _In_ DWORD Stream)
{
    ComPtr<IMFSinkWriterEx> Extended;
    ComPtr<IMFTransform> Transform;
    ComPtr<IMFAttributes> Attributes;
    UINT32 Length;
    GUID Category;
    DWORD Index;
    HRESULT hr;

    if (FAILED(Writer->QueryInterface(IID_PPV_ARGS(&Extended))))
    {
        CheckPrint("%s no IMFSinkWriterEx", Prefix);
        return;
    }

    for (Index = 0;; Index++)
    {
        Transform.Reset();
        hr = Extended->GetTransformForStream(Stream, Index, &Category, &Transform);
        if (FAILED(hr))
        {
            CheckPrint("%s transform %lu: %s", Prefix, Index, CheckHrName(hr).c_str());
            break;
        }

        Attributes.Reset();
        Transform->GetAttributes(&Attributes);
        CheckPrint("%s transform %lu: %s%s", Prefix, Index, CheckGuidName(Category).c_str(),
                   Attributes != nullptr && SUCCEEDED(Attributes->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute,
                                                                                  &Length)) ? " hardware" : "");
    }
}

static
GUID
WriterSubtype(
    _In_ IMFMediaType* Type)
{
    GUID Subtype = GUID_NULL;

    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    return Subtype;
}

/* Reads the file back, one fresh reader per stream, and prints each stream and how many samples it holds */
static
VOID
WriterVerify(
    _In_z_ PCSTR Prefix,
    _In_ const std::wstring& Path)
{
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFSample> Sample;
    UINT32 Width;
    UINT32 Height;
    DWORD Stream;
    DWORD Actual;
    DWORD Flags;
    LONGLONG Time;
    LONGLONG First;
    UINT Count;
    HRESULT hr;

    for (Stream = 0;; Stream++)
    {
        Reader.Reset();
        hr = MFCreateSourceReaderFromURL(Path.c_str(), nullptr, &Reader);
        if (FAILED(hr))
        {
            CheckPrint("%s verify: %s", Prefix, CheckHrName(hr).c_str());
            return;
        }

        Type.Reset();
        if (FAILED(Reader->GetNativeMediaType(Stream, 0, &Type)))
            break;

        Width = Height = 0;
        MFGetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, &Width, &Height);
        Reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        Reader->SetStreamSelection(Stream, TRUE);

        Count = 0;
        First = -1;
        for (;;)
        {
            Sample.Reset();
            hr = Reader->ReadSample(Stream, 0, &Actual, &Flags, &Time, &Sample);
            if (FAILED(hr) || (Flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)))
                break;
            if (Sample != nullptr)
            {
                if (First < 0)
                    First = Time;
                Count++;
            }
        }

        CheckPrint("%s verify stream %lu %s %lux%lu rate %u channels %u samples %u first %lld", Prefix, Stream,
                   CheckGuidName(WriterSubtype(Type.Get())).c_str(), Width, Height,
                   MFGetAttributeUINT32(Type.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0),
                   MFGetAttributeUINT32(Type.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0), Count, First);
    }
}

/* The encoder settings the writer leaves behind */
static
VOID
WriterDumpCodec(
    _In_z_ PCSTR Name,
    _In_ ICodecAPI* Codec)
{
    static const struct
    {
        const GUID* Key;
        PCSTR Name;
    } Keys[] =
    {
        { &CODECAPI_AVEncMPVDefaultBPictureCount, "b frames" },
        { &CODECAPI_AVLowLatencyMode, "low latency" },
        { &CODECAPI_AVEncCommonRateControlMode, "rate control" },
        { &CODECAPI_AVEncMPVGOPSize, "gop" },
        { &CODECAPI_AVEncCommonMeanBitRate, "bitrate" },
    };
    ComPtr<IMFTransform> Transform;
    ComPtr<IMFMediaType> Type;
    CHAR Line[96];
    VARIANT Value;
    HRESULT hr;

    if (SUCCEEDED(Codec->QueryInterface(IID_PPV_ARGS(&Transform))))
    {
        if (SUCCEEDED(Transform->GetOutputCurrentType(0, &Type)))
        {
            sprintf_s(Line, "[writer] %s encoder output", Name);
            CheckDumpMediaType(Line, Type.Get());
        }
        Type.Reset();
        if (SUCCEEDED(Transform->GetInputCurrentType(0, &Type)))
        {
            sprintf_s(Line, "[writer] %s encoder input", Name);
            CheckDumpMediaType(Line, Type.Get());
        }
    }

    for (const auto& Entry : Keys)
    {
        VariantInit(&Value);
        hr = Codec->GetValue(Entry.Key, &Value);
        if (SUCCEEDED(hr) && (Value.vt == VT_UI4 || Value.vt == VT_BOOL))
            CheckPrint("[writer] %s codec %s = %lu", Name, Entry.Name,
                       Value.vt == VT_UI4 ? Value.ulVal : (ULONG)(Value.boolVal != 0));
        else
            CheckPrint("[writer] %s codec %s: %s vt %u", Name, Entry.Name, CheckHrName(hr).c_str(), Value.vt);
        VariantClear(&Value);
    }
}

struct WriterRecipe
{
    PCSTR Name;
    PCWSTR File;
    const GUID* Container;
    BOOLEAN Video;
    GUID VideoSubtype;
    GUID VideoInput;
    BOOLEAN Hardware;
    BOOLEAN Audio;
    GUID AudioSubtype;
    UINT32 AudioRate;
    UINT32 AudioBytesPerSecond;
};

static
VOID
WriterEncode(
    _Inout_ CheckContext& Context,
    _In_ const WriterRecipe& Recipe)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFSample> Sample;
    ComPtr<ICodecAPI> Codec;
    MF_SINK_WRITER_STATISTICS Statistics;
    std::wstring Path = Context.OutDirectory + L"\\" + Recipe.File;
    CHAR Line[128];
    DWORD VideoStream = 0;
    DWORD AudioStream = 0;
    DWORD FrameSize;
    UINT64 AudioDone = 0;
    UINT Index;
    HRESULT hr;

    if (Recipe.Hardware && Context.Manager == nullptr)
    {
        CheckPrint("[writer] %s skipped, no device manager", Recipe.Name);
        return;
    }

    DeleteFileW(Path.c_str());
    MFCreateAttributes(&Attributes, 4);
    if (Recipe.Hardware)
    {
        Attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        Attributes->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, Context.Manager.Get());
    }
    if (Recipe.Container != nullptr)
        Attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, *Recipe.Container);

    hr = MFCreateSinkWriterFromURL(Path.c_str(), nullptr, Attributes.Get(), &Writer);
    CheckPrint("[writer] %s create: %s", Recipe.Name, CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    if (Recipe.Video)
    {
        WriterVideoTypes(Recipe.VideoSubtype, Recipe.VideoInput, Output, Input);
        hr = Writer->AddStream(Output.Get(), &VideoStream);
        CheckPrint("[writer] %s add video: %s index %lu", Recipe.Name, CheckHrName(hr).c_str(), VideoStream);
        if (FAILED(hr))
            return;
        hr = Writer->SetInputMediaType(VideoStream, Input.Get(), nullptr);
        CheckPrint("[writer] %s video input %s: %s", Recipe.Name, CheckGuidName(Recipe.VideoInput).c_str(),
                   CheckHrName(hr).c_str());
        if (FAILED(hr))
            return;
        sprintf_s(Line, "[writer] %s video", Recipe.Name);
        WriterDumpTransforms(Line, Writer.Get(), VideoStream);

        hr = Writer->GetServiceForStream(VideoStream, GUID_NULL, IID_PPV_ARGS(&Codec));
        CheckPrint("[writer] %s video codec api: %s", Recipe.Name, CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
            WriterDumpCodec(Recipe.Name, Codec.Get());
        Codec.Reset();
    }

    if (Recipe.Audio)
    {
        WriterAudioTypes(Recipe.AudioSubtype, Recipe.AudioRate, Recipe.AudioBytesPerSecond, Output, Input);
        hr = Writer->AddStream(Output.Get(), &AudioStream);
        CheckPrint("[writer] %s add audio: %s index %lu", Recipe.Name, CheckHrName(hr).c_str(), AudioStream);
        if (FAILED(hr))
            return;
        hr = Writer->SetInputMediaType(AudioStream, Input.Get(), nullptr);
        CheckPrint("[writer] %s audio input: %s", Recipe.Name, CheckHrName(hr).c_str());
        if (FAILED(hr))
            return;
        sprintf_s(Line, "[writer] %s audio", Recipe.Name);
        WriterDumpTransforms(Line, Writer.Get(), AudioStream);
    }

    hr = Writer->BeginWriting();
    CheckPrint("[writer] %s begin: %s", Recipe.Name, CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    FrameSize = IsEqualGUID(Recipe.VideoInput, MFVideoFormat_RGB32) ? WRITER_WIDTH * WRITER_HEIGHT * 4
                                                                     : WRITER_WIDTH * WRITER_HEIGHT * 3 / 2;
    for (Index = 0; Index < WRITER_FRAMES; Index++)
    {
        if (Recipe.Video)
        {
            hr = WriterMakeSample(FrameSize, (BYTE)(Index * 4), Index * WRITER_FRAME_TIME, WRITER_FRAME_TIME, Sample);
            if (SUCCEEDED(hr))
                hr = Writer->WriteSample(VideoStream, Sample.Get());
            if (FAILED(hr))
            {
                CheckPrint("[writer] %s video write %u: %s", Recipe.Name, Index, CheckHrName(hr).c_str());
                return;
            }
        }

        while (Recipe.Audio && AudioDone < (UINT64)Recipe.AudioRate * (Index + 1) / WRITER_FPS)
        {
            hr = WriterMakeAudio(AudioDone, 1024, Sample);
            Sample->SetSampleTime((LONGLONG)(AudioDone * 10000000ull / Recipe.AudioRate));
            Sample->SetSampleDuration((LONGLONG)(1024 * 10000000ull / Recipe.AudioRate));
            if (SUCCEEDED(hr))
                hr = Writer->WriteSample(AudioStream, Sample.Get());
            if (FAILED(hr))
            {
                CheckPrint("[writer] %s audio write: %s", Recipe.Name, CheckHrName(hr).c_str());
                return;
            }
            AudioDone += 1024;
        }
    }

    ZeroMemory(&Statistics, sizeof(Statistics));
    Statistics.cb = sizeof(Statistics);
    hr = Writer->GetStatistics(Recipe.Video ? VideoStream : AudioStream, &Statistics);
    CheckPrint("[writer] %s statistics: %s received %llu", Recipe.Name, CheckHrName(hr).c_str(),
               Statistics.qwNumSamplesReceived);

    hr = Writer->Finalize();
    CheckPrint("[writer] %s finalize: %s", Recipe.Name, CheckHrName(hr).c_str());
    hr = Writer->Finalize();
    CheckPrint("[writer] %s finalize again: %s", Recipe.Name, CheckHrName(hr).c_str());
    hr = Writer->WriteSample(0, Sample.Get());
    CheckPrint("[writer] %s write after finalize: %s", Recipe.Name, CheckHrName(hr).c_str());
    Writer.Reset();

    WriterVerify(Recipe.Name, Path);
}

/* The calls that fail, and the order they have to come in */
static
VOID
WriterErrors(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFMediaType> AudioOut;
    ComPtr<IMFMediaType> AudioIn;
    ComPtr<IMFSample> Sample;
    ComPtr<IMFMediaSink> Sink;
    MF_SINK_WRITER_STATISTICS Statistics;
    std::wstring Path = Context.OutDirectory + L"\\errors.mp4";
    DWORD Stream = 0;
    HRESULT hr;

    hr = MFCreateSinkWriterFromURL(nullptr, nullptr, nullptr, &Writer);
    CheckPrint("[writer] null url and stream: %s", CheckHrName(hr).c_str());
    Writer.Reset();
    hr = MFCreateSinkWriterFromURL((Context.OutDirectory + L"\\file.xyz").c_str(), nullptr, nullptr, &Writer);
    CheckPrint("[writer] unknown extension: %s", CheckHrName(hr).c_str());
    Writer.Reset();
    hr = MFCreateSinkWriterFromURL(L"C:\\nonexistent\\dir\\out.mp4", nullptr, nullptr, &Writer);
    CheckPrint("[writer] missing directory: %s", CheckHrName(hr).c_str());
    Writer.Reset();

    DeleteFileW(Path.c_str());
    hr = MFCreateSinkWriterFromURL(Path.c_str(), nullptr, nullptr, &Writer);
    CheckPrint("[writer] errors create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;
    CheckPrint("[writer] errors file exists after create: %d",
               GetFileAttributesW(Path.c_str()) != INVALID_FILE_ATTRIBUTES);

    hr = Writer->BeginWriting();
    CheckPrint("[writer] begin without streams: %s", CheckHrName(hr).c_str());
    hr = Writer->AddStream(nullptr, &Stream);
    CheckPrint("[writer] add null type: %s", CheckHrName(hr).c_str());

    WriterVideoTypes(MFVideoFormat_H264, MFVideoFormat_NV12, Output, Input);
    WriterAudioTypes(MFAudioFormat_AAC, WRITER_AUDIO_RATE, 16000, AudioOut, AudioIn);
    hr = Writer->AddStream(Output.Get(), nullptr);
    CheckPrint("[writer] add null index: %s", CheckHrName(hr).c_str());
    hr = Writer->AddStream(Output.Get(), &Stream);
    CheckPrint("[writer] add video: %s index %lu", CheckHrName(hr).c_str(), Stream);

    hr = Writer->SetInputMediaType(5, Input.Get(), nullptr);
    CheckPrint("[writer] input bad stream: %s", CheckHrName(hr).c_str());
    hr = Writer->SetInputMediaType(0, AudioIn.Get(), nullptr);
    CheckPrint("[writer] input audio on video: %s", CheckHrName(hr).c_str());
    hr = Writer->SetInputMediaType(0, nullptr, nullptr);
    CheckPrint("[writer] input null: %s", CheckHrName(hr).c_str());

    WriterMakeSample(WRITER_WIDTH * WRITER_HEIGHT * 3 / 2, 0, 0, WRITER_FRAME_TIME, Sample);
    hr = Writer->WriteSample(0, Sample.Get());
    CheckPrint("[writer] write before begin: %s", CheckHrName(hr).c_str());
    hr = Writer->Finalize();
    CheckPrint("[writer] finalize before begin: %s", CheckHrName(hr).c_str());

    hr = Writer->SetInputMediaType(0, Input.Get(), nullptr);
    CheckPrint("[writer] input nv12: %s", CheckHrName(hr).c_str());
    hr = Writer->PlaceMarker(0, nullptr);
    CheckPrint("[writer] marker without callback: %s", CheckHrName(hr).c_str());

    ZeroMemory(&Statistics, sizeof(Statistics));
    hr = Writer->GetStatistics(0, &Statistics);
    CheckPrint("[writer] statistics bad size: %s", CheckHrName(hr).c_str());
    Statistics.cb = sizeof(Statistics);
    hr = Writer->GetStatistics(7, &Statistics);
    CheckPrint("[writer] statistics bad stream: %s", CheckHrName(hr).c_str());
    hr = Writer->GetStatistics((DWORD)MF_SINK_WRITER_ALL_STREAMS, &Statistics);
    CheckPrint("[writer] statistics all: %s", CheckHrName(hr).c_str());

    hr = Writer->GetServiceForStream((DWORD)MF_SINK_WRITER_MEDIASINK, GUID_NULL, IID_PPV_ARGS(&Sink));
    CheckPrint("[writer] sink before begin: %s", CheckHrName(hr).c_str());
    Sink.Reset();

    hr = Writer->BeginWriting();
    CheckPrint("[writer] begin: %s", CheckHrName(hr).c_str());
    hr = Writer->BeginWriting();
    CheckPrint("[writer] begin again: %s", CheckHrName(hr).c_str());
    hr = Writer->GetStatistics(7, &Statistics);
    CheckPrint("[writer] statistics bad stream after begin: %s", CheckHrName(hr).c_str());
    hr = Writer->GetStatistics((DWORD)MF_SINK_WRITER_ALL_STREAMS, &Statistics);
    CheckPrint("[writer] statistics all after begin: %s", CheckHrName(hr).c_str());
    hr = Writer->GetStatistics((DWORD)MF_SINK_WRITER_MEDIASINK, &Statistics);
    CheckPrint("[writer] statistics sink after begin: %s", CheckHrName(hr).c_str());
    hr = Writer->AddStream(AudioOut.Get(), &Stream);
    CheckPrint("[writer] add after begin: %s", CheckHrName(hr).c_str());
    hr = Writer->GetServiceForStream((DWORD)MF_SINK_WRITER_MEDIASINK, GUID_NULL, IID_PPV_ARGS(&Sink));
    CheckPrint("[writer] sink after begin: %s", CheckHrName(hr).c_str());
    Sink.Reset();

    hr = Writer->WriteSample(3, Sample.Get());
    CheckPrint("[writer] write bad stream: %s", CheckHrName(hr).c_str());
    hr = Writer->WriteSample(0, nullptr);
    CheckPrint("[writer] write null: %s", CheckHrName(hr).c_str());
    hr = Writer->WriteSample(0, Sample.Get());
    CheckPrint("[writer] write: %s", CheckHrName(hr).c_str());
    hr = Writer->SendStreamTick(0, WRITER_FRAME_TIME * 2);
    CheckPrint("[writer] tick: %s", CheckHrName(hr).c_str());
    Sample->SetSampleTime(WRITER_FRAME_TIME * 3);
    hr = Writer->WriteSample(0, Sample.Get());
    CheckPrint("[writer] write after tick: %s", CheckHrName(hr).c_str());
    hr = Writer->Flush(0);
    CheckPrint("[writer] flush: %s", CheckHrName(hr).c_str());
    hr = Writer->Flush(4);
    CheckPrint("[writer] flush bad: %s", CheckHrName(hr).c_str());
    hr = Writer->NotifyEndOfSegment(0);
    CheckPrint("[writer] end of segment: %s", CheckHrName(hr).c_str());
    Sample->SetSampleTime(WRITER_FRAME_TIME * 4);
    hr = Writer->WriteSample(0, Sample.Get());
    CheckPrint("[writer] write after segment: %s", CheckHrName(hr).c_str());
    hr = Writer->Finalize();
    CheckPrint("[writer] errors finalize: %s", CheckHrName(hr).c_str());
}

class WriterCallback final : public IMFSinkWriterCallback
{
public:
    WriterCallback()
    {
        Finalized = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Marked = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    ~WriterCallback()
    {
        CloseHandle(Finalized);
        CloseHandle(Marked);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSinkWriterCallback))
        {
            *Object = static_cast<IMFSinkWriterCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    OnFinalize(
        _In_ HRESULT Status) override
    {
        CheckPrint("[writer] async finalized: %s", CheckHrName(Status).c_str());
        SetEvent(Finalized);
        return S_OK;
    }

    STDMETHODIMP
    OnMarker(
        _In_ DWORD Stream,
        _In_ LPVOID Context) override
    {
        CheckPrint("[writer] async marker stream %lu context %p", Stream, Context);
        SetEvent(Marked);
        return S_OK;
    }

    HANDLE Finalized;
    HANDLE Marked;

private:
    LONG RefCount = 1;
};

static
VOID
WriterAsync(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFSample> Sample;
    WriterCallback* Callback = new WriterCallback();
    std::wstring Path = Context.OutDirectory + L"\\async.m4a";
    DWORD Stream = 0;
    UINT Index;
    HRESULT hr;

    DeleteFileW(Path.c_str());
    MFCreateAttributes(&Attributes, 1);
    Attributes->SetUnknown(MF_SINK_WRITER_ASYNC_CALLBACK, Callback);
    hr = MFCreateSinkWriterFromURL(Path.c_str(), nullptr, Attributes.Get(), &Writer);
    CheckPrint("[writer] async create: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        WriterAudioTypes(MFAudioFormat_AAC, WRITER_AUDIO_RATE, 16000, Output, Input);
        Writer->AddStream(Output.Get(), &Stream);
        Writer->SetInputMediaType(Stream, Input.Get(), nullptr);
        CheckResult("[writer] async begin", Writer->BeginWriting());
        for (Index = 0; Index < 20; Index++)
        {
            WriterMakeAudio(Index * 1024, 1024, Sample);
            Writer->WriteSample(Stream, Sample.Get());
            if (Index == 9)
            {
                CheckResult("[writer] async place marker", Writer->PlaceMarker(Stream, (LPVOID)(ULONG_PTR)0x1234));
                CheckPrint("[writer] async marker wait %lu", WaitForSingleObject(Callback->Marked, 20000));
            }
        }
        CheckResult("[writer] async finalize", Writer->Finalize());
        CheckPrint("[writer] async finalize wait %lu", WaitForSingleObject(Callback->Finalized, 20000));
        Writer.Reset();
        WriterVerify("async", Path);
    }
    Callback->Release();
}

static
VOID
WriterFromSink(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFByteStream> ByteStream;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFMediaType> AudioOut;
    ComPtr<IMFMediaType> AudioIn;
    ComPtr<IMFMediaType> Encoded;
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFSample> Sample;
    std::wstring Path = Context.OutDirectory + L"\\fromsink.mp4";
    DWORD Stream = 9;
    UINT Index;
    HRESULT hr;

    /* The MPEG-4 sink wants the encoded types up front; take them from an encoder */
    WriterVideoTypes(MFVideoFormat_H264, MFVideoFormat_NV12, Output, Input);
    WriterAudioTypes(MFAudioFormat_AAC, WRITER_AUDIO_RATE, 16000, AudioOut, AudioIn);

    hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, Path.c_str(),
                      &ByteStream);
    if (SUCCEEDED(hr))
        hr = MFCreateMPEG4MediaSink(ByteStream.Get(), Output.Get(), AudioOut.Get(), &Sink);
    CheckPrint("[writer] from sink mp4 sink: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    hr = MFCreateSinkWriterFromMediaSink(Sink.Get(), nullptr, &Writer);
    CheckPrint("[writer] from sink create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        Sink->Shutdown();
        return;
    }

    hr = Writer->SetInputMediaType(0, Input.Get(), nullptr);
    CheckPrint("[writer] from sink video input: %s", CheckHrName(hr).c_str());
    hr = Writer->SetInputMediaType(1, AudioIn.Get(), nullptr);
    CheckPrint("[writer] from sink audio input: %s", CheckHrName(hr).c_str());
    hr = Writer->SetInputMediaType(2, AudioIn.Get(), nullptr);
    CheckPrint("[writer] from sink stream 2: %s", CheckHrName(hr).c_str());
    hr = Writer->GetStatistics(0, nullptr);
    CheckPrint("[writer] from sink null statistics: %s", CheckHrName(hr).c_str());
    hr = Writer->BeginWriting();
    CheckPrint("[writer] from sink begin: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    for (Index = 0; Index < WRITER_FRAMES; Index++)
    {
        WriterMakeSample(WRITER_WIDTH * WRITER_HEIGHT * 3 / 2, (BYTE)Index, Index * WRITER_FRAME_TIME,
                         WRITER_FRAME_TIME, Sample);
        hr = Writer->WriteSample(0, Sample.Get());
        if (FAILED(hr))
        {
            CheckPrint("[writer] from sink write %u: %s", Index, CheckHrName(hr).c_str());
            break;
        }
    }
    for (Index = 0; Index < 47; Index++)
    {
        WriterMakeAudio(Index * 1024, 1024, Sample);
        Writer->WriteSample(1, Sample.Get());
    }

    hr = Writer->Finalize();
    CheckPrint("[writer] from sink finalize: %s", CheckHrName(hr).c_str());
    Writer.Reset();
    hr = Sink->GetCharacteristics(&Stream);
    CheckPrint("[writer] from sink after writer: %s", CheckHrName(hr).c_str());
    Sink.Reset();
    ByteStream.Reset();
    WriterVerify("fromsink", Path);
}

/* Adding a stream to a sink that already has the MPEG-4 streams */
static
VOID
WriterSinkAddStream(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFByteStream> ByteStream;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFSinkWriter> Writer;
    ComPtr<IMFMediaType> Output;
    ComPtr<IMFMediaType> Input;
    std::wstring Path = Context.OutDirectory + L"\\addstream.mp4";
    DWORD Count = 0;
    DWORD Stream = 9;
    HRESULT hr;

    WriterVideoTypes(MFVideoFormat_H264, MFVideoFormat_NV12, Output, Input);
    hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, Path.c_str(),
                      &ByteStream);
    if (SUCCEEDED(hr))
        hr = MFCreateMPEG4MediaSink(ByteStream.Get(), Output.Get(), nullptr, &Sink);
    if (SUCCEEDED(hr))
        hr = MFCreateSinkWriterFromMediaSink(Sink.Get(), nullptr, &Writer);
    CheckPrint("[writer] add stream sink: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    hr = Writer->AddStream(Output.Get(), &Stream);
    Sink->GetStreamSinkCount(&Count);
    CheckPrint("[writer] add stream to sink: %s index %lu sink streams %lu", CheckHrName(hr).c_str(), Stream, Count);
    Writer.Reset();
    hr = Sink->GetStreamSinkCount(&Count);
    CheckPrint("[writer] sink after unfinished writer: %s", CheckHrName(hr).c_str());
    Sink->Shutdown();
}

VOID
CheckWriter(
    _Inout_ CheckContext& Context)
{
    static const WriterRecipe Recipes[] =
    {
        { "mp4 hw", L"hw.mp4", nullptr, TRUE, MFVideoFormat_H264, MFVideoFormat_NV12, TRUE, TRUE, MFAudioFormat_AAC,
          48000, 16000 },
        { "mp4 sw", L"sw.mp4", nullptr, TRUE, MFVideoFormat_H264, MFVideoFormat_NV12, FALSE, TRUE, MFAudioFormat_AAC,
          48000, 16000 },
        { "mp4 rgb32", L"rgb.mp4", nullptr, TRUE, MFVideoFormat_H264, MFVideoFormat_RGB32, FALSE, FALSE, GUID_NULL,
          0, 0 },
        { "hevc hw", L"hevc.mp4", nullptr, TRUE, MFVideoFormat_HEVC, MFVideoFormat_NV12, TRUE, FALSE, GUID_NULL,
          0, 0 },
        { "fmp4", L"frag.mp4", &MFTranscodeContainerType_FMPEG4, TRUE, MFVideoFormat_H264, MFVideoFormat_NV12, FALSE,
          TRUE, MFAudioFormat_AAC, 48000, 16000 },
        { "wav", L"out.wav", nullptr, FALSE, GUID_NULL, GUID_NULL, FALSE, TRUE, MFAudioFormat_PCM, 48000, 192000 },
        { "mp3", L"out.mp3", nullptr, FALSE, GUID_NULL, GUID_NULL, FALSE, TRUE, MFAudioFormat_MP3, 48000, 16000 },
        { "adts", L"out.aac", &MFTranscodeContainerType_ADTS, FALSE, GUID_NULL, GUID_NULL, FALSE, TRUE,
          MFAudioFormat_AAC, 48000, 16000 },
    };

    for (const WriterRecipe& Recipe : Recipes)
        WriterEncode(Context, Recipe);
    WriterErrors(Context);
    WriterAsync(Context);
    WriterFromSink(Context);
    WriterSinkAddStream(Context);
}
