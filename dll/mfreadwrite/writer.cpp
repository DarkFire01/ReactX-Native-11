/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sink writer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "writer.hpp"

/* Encoded samples a stream may hold for the sink before WriteSample waits */
#define RW_WRITER_QUEUE_LIMIT   8

/* Context of the end of segment markers Finalize uses to know the sink took everything */
#define RW_WRITER_FENCE         ((PVOID)(ULONG_PTR)-1)

/* Context of the markers NotifyEndOfSegment places, which the application is not told about */
#define RW_WRITER_SEGMENT       ((PVOID)(ULONG_PTR)-2)

using RwWaveSinkFunction = HRESULT (STDAPICALLTYPE*)(IMFByteStream*, IMFMediaType*, IMFMediaSink**);
using RwAviSinkFunction = HRESULT (STDAPICALLTYPE*)(IMFByteStream*, IMFMediaType*, IMFMediaType*, IMFMediaSink**);

RwSinkWriter::RwSinkWriter() :
    StreamSinkCallback(this, &RwSinkWriter::OnStreamSinkEvent),
    FinalizeCallback(this, &RwSinkWriter::OnFinalizeDone),
    FinalizeWorkCallback(this, &RwSinkWriter::OnFinalizeWork)
{
    InitializeCriticalSection(&Lock);
    InitializeConditionVariable(&Changed);
    RwModuleLock();
}

RwSinkWriter::~RwSinkWriter()
{
    DeleteCriticalSection(&Lock);
    RwModuleUnlock();
}

ULONG
RwSinkWriter::InternalRelease(VOID)
{
    ULONG Count = InterlockedDecrement(&InternalRefs);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
RwSinkWriter::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSinkWriter) || Riid == __uuidof(IMFSinkWriterEx))
    {
        *Object = static_cast<IMFSinkWriterEx*>(this);
        AddRef();
        return S_OK;
    }

    *Object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
RwSinkWriter::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
RwSinkWriter::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
    {
        Shutdown();
        InternalRelease();
    }
    return Count;
}

HRESULT
RwSinkWriter::ReadSettings(
    _In_opt_ IMFAttributes* Attributes)
{
    HRESULT hr;

    hr = MFCreateAttributes(Settings.Put(), 4);
    if (FAILED(hr) || Attributes == nullptr)
        return hr;

    Attributes->CopyAllItems(Settings.Get());
    Attributes->GetUnknown(MF_SINK_WRITER_ASYNC_CALLBACK, IID_PPV_ARGS(Callback.Put()));
    Attributes->GetUnknown(MF_SINK_WRITER_D3D_MANAGER, IID_PPV_ARGS(D3DManager.Put()));
    Attributes->GetGUID(MF_TRANSCODE_CONTAINERTYPE, &Container);
    HardwareTransforms = MFGetAttributeUINT32(Attributes, MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE) != 0;
    DisableThrottling = MFGetAttributeUINT32(Attributes, MF_SINK_WRITER_DISABLE_THROTTLING, FALSE) != 0;
    DisableConverters = MFGetAttributeUINT32(Attributes, MF_READWRITE_DISABLE_CONVERTERS, FALSE) != 0;
    return S_OK;
}

struct RwContainerExtension
{
    PCWSTR Extension;
    const GUID* Container;
};

static const RwContainerExtension RwContainerExtensions[] =
{
    { L".mp4", &MFTranscodeContainerType_MPEG4 },
    { L".m4v", &MFTranscodeContainerType_MPEG4 },
    { L".m4a", &MFTranscodeContainerType_MPEG4 },
    { L".mov", &MFTranscodeContainerType_MPEG4 },
    { L".3gp", &MFTranscodeContainerType_3GP },
    { L".3g2", &MFTranscodeContainerType_3GP },
    { L".3gpp", &MFTranscodeContainerType_3GP },
    { L".mp3", &MFTranscodeContainerType_MP3 },
    { L".aac", &MFTranscodeContainerType_ADTS },
    { L".adts", &MFTranscodeContainerType_ADTS },
    { L".wav", &MFTranscodeContainerType_WAVE },
    { L".ac3", &MFTranscodeContainerType_AC3 },
    { L".avi", &MFTranscodeContainerType_AVI },
    { L".asf", &MFTranscodeContainerType_ASF },
    { L".wma", &MFTranscodeContainerType_ASF },
    { L".wmv", &MFTranscodeContainerType_ASF },
};

HRESULT
RwSinkWriter::InitializeFromUrl(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFByteStream* Stream,
    _In_opt_ IMFAttributes* Attributes)
{
    PCWSTR Extension;
    SIZE_T Index;
    HRESULT hr;

    hr = ReadSettings(Attributes);
    if (FAILED(hr))
        return hr;

    if (IsEqualGUID(Container, GUID_NULL))
    {
        Extension = Url != nullptr ? wcsrchr(Url, L'.') : nullptr;
        for (Index = 0; Extension != nullptr && Index < _countof(RwContainerExtensions); Index++)
        {
            if (_wcsicmp(Extension, RwContainerExtensions[Index].Extension) == 0)
            {
                Container = *RwContainerExtensions[Index].Container;
                break;
            }
        }
        if (IsEqualGUID(Container, GUID_NULL))
            return MF_E_NOT_FOUND;
    }

    if (Stream != nullptr)
    {
        ByteStream = Stream;
        return S_OK;
    }

    return MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, Url,
                        ByteStream.Put());
}

HRESULT
RwSinkWriter::InitializeFromSink(
    _In_ IMFMediaSink* MediaSink,
    _In_opt_ IMFAttributes* Attributes)
{
    RxComPtr<IMFStreamSink> StreamSink;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Type;
    DWORD Characteristics = 0;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    hr = ReadSettings(Attributes);
    if (FAILED(hr))
        return hr;

    Sink = MediaSink;
    SinkFromApp = TRUE;
    hr = Sink->GetCharacteristics(&Characteristics);
    if (FAILED(hr))
        return hr;
    FixedStreams = (Characteristics & MEDIASINK_FIXED_STREAMS) != 0;

    /* Streams the sink already has become the writer's first streams */
    hr = Sink->GetStreamSinkCount(&Count);
    if (FAILED(hr))
        return hr;
    for (Index = 0; Index < Count; Index++)
    {
        std::unique_ptr<RwWriterStream> Entry(new (std::nothrow) RwWriterStream());

        if (Entry == nullptr)
            return E_OUTOFMEMORY;
        hr = Sink->GetStreamSinkByIndex(Index, StreamSink.Put());
        if (SUCCEEDED(hr))
            hr = StreamSink->GetMediaTypeHandler(Handler.Put());
        if (SUCCEEDED(hr))
            hr = Handler->GetMajorType(&Entry->Major);
        if (FAILED(hr))
            return hr;

        if (SUCCEEDED(Handler->GetCurrentMediaType(Type.Put())))
        {
            RwCloneType(Type.Get(), Entry->Target.Put());
            Entry->SinkType = Entry->Target;
        }
        Entry->StreamSink = StreamSink;
        Entry->Statistics.cb = sizeof(Entry->Statistics);
        Streams.push_back(std::move(Entry));
    }

    return S_OK;
}

VOID
RwSinkWriter::Shutdown(VOID)
{
    RxComPtr<IMFMediaSink> Owned;
    RxComPtr<IMFPresentationClock> OwnedClock;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    IsShutdown = TRUE;
    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
    {
        Stream->Chain.Clear();
        Stream->Pending.clear();
    }
    Owned = Sink;
    OwnedClock = Clock;
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);

    /* A sink the application handed in stays its own unless Finalize completed it */
    if (OwnedClock.Get() != nullptr && State == RwWriterState::Writing)
        OwnedClock->Stop();
    if (Owned.Get() != nullptr && State != RwWriterState::Finalized && !SinkFromApp)
        Owned->Shutdown();
}

HRESULT
RwSinkWriter::CreateSink(VOID)
{
    IMFMediaType* Video = nullptr;
    IMFMediaType* Audio = nullptr;
    RwWaveSinkFunction CreateWave;
    RwAviSinkFunction CreateAvi;
    HMODULE Module;

    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
    {
        if (IsEqualGUID(Stream->Major, MFMediaType_Video) && Video == nullptr)
            Video = Stream->SinkType.Get();
        else if (IsEqualGUID(Stream->Major, MFMediaType_Audio) && Audio == nullptr)
            Audio = Stream->SinkType.Get();
        else
            return MF_E_INVALIDREQUEST;
    }

    if (IsEqualGUID(Container, MFTranscodeContainerType_MPEG4))
        return MFCreateMPEG4MediaSink(ByteStream.Get(), Video, Audio, Sink.Put());
    if (IsEqualGUID(Container, MFTranscodeContainerType_FMPEG4))
        return MFCreateFMPEG4MediaSink(ByteStream.Get(), Video, Audio, Sink.Put());
    if (IsEqualGUID(Container, MFTranscodeContainerType_3GP))
        return MFCreate3GPMediaSink(ByteStream.Get(), Video, Audio, Sink.Put());
    if (IsEqualGUID(Container, MFTranscodeContainerType_MP3))
        return Video != nullptr ? MF_E_INVALIDMEDIATYPE : MFCreateMP3MediaSink(ByteStream.Get(), Sink.Put());
    if (IsEqualGUID(Container, MFTranscodeContainerType_ADTS))
        return Video != nullptr ? MF_E_INVALIDMEDIATYPE : MFCreateADTSMediaSink(ByteStream.Get(), Audio, Sink.Put());
    if (IsEqualGUID(Container, MFTranscodeContainerType_AC3))
        return Video != nullptr ? MF_E_INVALIDMEDIATYPE : MFCreateAC3MediaSink(ByteStream.Get(), Audio, Sink.Put());

    /* The WAVE and AVI sinks live in mfsrcsnk.dll */
    if (IsEqualGUID(Container, MFTranscodeContainerType_WAVE) || IsEqualGUID(Container, MFTranscodeContainerType_AVI))
    {
        Module = RxMfLoadSibling(L"mfsrcsnk.dll");
        if (Module == NULL)
            Module = LoadLibraryExW(L"mfsrcsnk.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (Module == NULL)
            return HRESULT_FROM_WIN32(GetLastError());

        if (IsEqualGUID(Container, MFTranscodeContainerType_WAVE))
        {
            CreateWave = reinterpret_cast<RwWaveSinkFunction>(GetProcAddress(Module, "MFCreateWAVEMediaSink"));
            if (CreateWave == nullptr || Video != nullptr)
                return MF_E_INVALIDMEDIATYPE;
            return CreateWave(ByteStream.Get(), Audio, Sink.Put());
        }

        CreateAvi = reinterpret_cast<RwAviSinkFunction>(GetProcAddress(Module, "MFCreateAVIMediaSink"));
        if (CreateAvi == nullptr)
            return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
        return CreateAvi(ByteStream.Get(), Video, Audio, Sink.Put());
    }

    RX_TRACE(L"sink writer has no sink for this container");
    return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
}

HRESULT
RwSinkWriter::StartStreams(VOID)
{
    RxComPtr<IMFStreamSink> StreamSink;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFPresentationTimeSource> TimeSource;
    GUID Major;
    DWORD Count = 0;
    DWORD Index;
    DWORD SinkIndex;
    BOOLEAN Used[16] = {};
    HRESULT hr;

    /* A sink made for these streams has one stream sink per stream, matched up by major type */
    if (!SinkFromApp)
    {
        hr = Sink->GetStreamSinkCount(&Count);
        if (FAILED(hr))
            return hr;
        for (Index = 0; Index < Streams.size(); Index++)
        {
            for (SinkIndex = 0; SinkIndex < Count && SinkIndex < _countof(Used); SinkIndex++)
            {
                if (Used[SinkIndex] || FAILED(Sink->GetStreamSinkByIndex(SinkIndex, StreamSink.Put())) ||
                    FAILED(StreamSink->GetMediaTypeHandler(Handler.Put())) || FAILED(Handler->GetMajorType(&Major)))
                {
                    continue;
                }
                if (IsEqualGUID(Major, Streams[Index]->Major))
                    break;
            }
            if (SinkIndex == Count || SinkIndex == _countof(Used))
                return MF_E_INVALIDREQUEST;
            Used[SinkIndex] = TRUE;
            Streams[Index]->StreamSink = StreamSink;
        }
    }

    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
    {
        if (Stream->StreamSink.Get() == nullptr)
            return MF_E_INVALIDREQUEST;

        /* The encoder may have filled in more than the sink was created with */
        if (Stream->SinkType.Get() != nullptr && SUCCEEDED(Stream->StreamSink->GetMediaTypeHandler(Handler.Put())))
            Handler->SetCurrentMediaType(Stream->SinkType.Get());
    }

    hr = MFCreatePresentationClock(Clock.Put());
    if (SUCCEEDED(hr))
        hr = MFCreateSystemTimeSource(TimeSource.Put());
    if (SUCCEEDED(hr))
        hr = Clock->SetTimeSource(TimeSource.Get());
    if (SUCCEEDED(hr))
        hr = Sink->SetPresentationClock(Clock.Get());
    if (FAILED(hr))
        return hr;

    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
    {
        hr = Stream->StreamSink->BeginGetEvent(&StreamSinkCallback, Stream->StreamSink.Get());
        if (FAILED(hr))
            return hr;
        Stream->Chain.Begin();
    }

    return Clock->Start(0);
}

VOID
RwSinkWriter::Dispatch(
    _Inout_ RwWriterStream& Stream)
{
    PROPVARIANT Value;
    PROPVARIANT Context;
    HRESULT hr = S_OK;

    while (!Stream.Pending.empty() && SUCCEEDED(Error))
    {
        RwWriterItem& Item = Stream.Pending.front();

        PropVariantInit(&Value);
        PropVariantInit(&Context);
        switch (Item.Kind)
        {
            case RwWriterItemKind::Sample:
                if (Stream.Requests == 0)
                    return;
                if (Stream.Discontinuity)
                {
                    Item.Sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
                    Stream.Discontinuity = FALSE;
                }
                hr = Stream.StreamSink->ProcessSample(Item.Sample.Get());
                Stream.Requests--;
                Stream.PendingSamples--;
                if (SUCCEEDED(hr))
                {
                    DWORD Length = 0;

                    Stream.Statistics.qwNumSamplesProcessed++;
                    Item.Sample->GetSampleTime(&Stream.Statistics.llLastTimestampProcessed);
                    if (SUCCEEDED(Item.Sample->GetTotalLength(&Length)))
                        Stream.Statistics.qwByteCountProcessed += Length;
                }
                break;

            case RwWriterItemKind::Marker:
                Context.vt = VT_UI8;
                Context.uhVal.QuadPart = reinterpret_cast<ULONG_PTR>(Item.Context);
                hr = Stream.StreamSink->PlaceMarker(MFSTREAMSINK_MARKER_DEFAULT, nullptr, &Context);
                break;

            case RwWriterItemKind::Tick:
                /* Sinks that do not take ticks see the gap as a discontinuity on the next sample */
                Value.vt = VT_I8;
                Value.hVal.QuadPart = Item.Time;
                if (FAILED(Stream.StreamSink->PlaceMarker(MFSTREAMSINK_MARKER_TICK, &Value, nullptr)))
                    Stream.Discontinuity = TRUE;
                Stream.Statistics.qwNumStreamTicksReceived++;
                Stream.Statistics.llLastStreamTickReceived = Item.Time;
                break;

            case RwWriterItemKind::Segment:
                Context.vt = VT_UI8;
                Context.uhVal.QuadPart = reinterpret_cast<ULONG_PTR>(Item.Context);
                hr = Stream.StreamSink->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, &Context);
                if (SUCCEEDED(hr) && Item.Context == RW_WRITER_FENCE)
                    Stream.Fences++;
                break;
        }

        if (FAILED(hr))
        {
            RX_TRACE(L"stream sink refused an item (0x%08lX)", hr);
            Error = hr;
        }
        Stream.Pending.pop_front();
    }
}

VOID
RwSinkWriter::QueueOutputs(
    _Inout_ RwWriterStream& Stream,
    _Inout_ RwSampleQueue& Outputs)
{
    RwWriterItem Item;
    RxComPtr<IMFMediaType> Type;

    /* An encoder that changes its output passes the new type on to the sink */
    if (Stream.Chain.TakeTypeChange() && SUCCEEDED(Stream.Chain.GetOutputType(Type.Put())))
    {
        RxComPtr<IMFMediaTypeHandler> Handler;

        Stream.SinkType = Type;
        if (Stream.StreamSink.Get() != nullptr && SUCCEEDED(Stream.StreamSink->GetMediaTypeHandler(Handler.Put())))
            Handler->SetCurrentMediaType(Type.Get());
    }

    while (!Outputs.empty())
    {
        Item.Kind = RwWriterItemKind::Sample;
        Item.Sample = Outputs.front();
        Outputs.pop_front();
        if (Stream.Chain.Count() != 0)
            Stream.Statistics.qwNumSamplesEncoded++;
        Stream.PendingSamples++;
        Stream.Pending.push_back(std::move(Item));
    }
}

STDMETHODIMP
RwSinkWriter::AddStream(
    _In_ IMFMediaType* TargetType,
    _Out_ DWORD* StreamIndex)
{
    std::unique_ptr<RwWriterStream> Entry;
    RxComPtr<IMFStreamSink> StreamSink;
    DWORD Identifier;
    HRESULT hr;

    if (StreamIndex == nullptr)
        return E_POINTER;
    if (TargetType == nullptr)
        return E_INVALIDARG;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Created)
        return MF_E_INVALIDREQUEST;
    if (FixedStreams)
        return MF_E_STREAMSINKS_FIXED;

    Entry.reset(new (std::nothrow) RwWriterStream());
    if (Entry == nullptr)
        return E_OUTOFMEMORY;
    hr = RwCloneType(TargetType, Entry->Target.Put());
    if (FAILED(hr))
        return hr;
    Entry->Major = RwGetMajorType(TargetType);
    Entry->SinkType = Entry->Target;
    Entry->Statistics.cb = sizeof(Entry->Statistics);

    /* The sink may number its own streams differently; the first free identifier from the index up is used */
    if (SinkFromApp)
    {
        for (Identifier = (DWORD)Streams.size();; Identifier++)
        {
            hr = Sink->AddStreamSink(Identifier, TargetType, StreamSink.Put());
            if (hr != MF_E_STREAMSINK_EXISTS)
                break;
        }
        if (FAILED(hr))
            return hr;
        Entry->StreamSink = StreamSink;
    }

    *StreamIndex = (DWORD)Streams.size();
    Streams.push_back(std::move(Entry));
    return S_OK;
}

STDMETHODIMP
RwSinkWriter::SetInputMediaType(
    _In_ DWORD StreamIndex,
    _In_ IMFMediaType* InputType,
    _In_opt_ IMFAttributes* EncodingParameters)
{
    RxMfLock Guard(&Lock);

    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;
    if (InputType == nullptr)
        return E_INVALIDARG;
    if (State == RwWriterState::Finalized || State == RwWriterState::Finalizing)
        return MF_E_INVALIDREQUEST;
    if (!IsEqualGUID(RwGetMajorType(InputType), Streams[StreamIndex]->Major))
        return MF_E_TOPO_CODEC_NOT_FOUND;

    return ConfigureInput(*Streams[StreamIndex], InputType, EncodingParameters);
}

STDMETHODIMP
RwSinkWriter::BeginWriting(VOID)
{
    HRESULT hr;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Created || Streams.empty())
        return MF_E_INVALIDREQUEST;

    if (Sink.Get() == nullptr)
    {
        hr = CreateSink();
        if (FAILED(hr))
            return hr;
    }

    hr = StartStreams();
    if (FAILED(hr))
        return hr;

    State = RwWriterState::Writing;
    return S_OK;
}

STDMETHODIMP
RwSinkWriter::WriteSample(
    _In_ DWORD StreamIndex,
    _In_ IMFSample* Sample)
{
    RwSampleQueue Outputs;
    DWORD Length = 0;
    HRESULT hr;

    if (Sample == nullptr)
        return E_INVALIDARG;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Writing)
        return MF_E_INVALIDREQUEST;
    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;
    if (FAILED(Error))
        return Error;

    RwWriterStream& Stream = *Streams[StreamIndex];
    Stream.Statistics.qwNumSamplesReceived++;
    Sample->GetSampleTime(&Stream.Statistics.llLastTimestampReceived);
    if (SUCCEEDED(Sample->GetTotalLength(&Length)))
        Stream.Statistics.dwByteCountQueued += Length;

    hr = Stream.Chain.Process(Sample, Outputs);
    QueueOutputs(Stream, Outputs);
    if (FAILED(hr))
    {
        RX_TRACE(L"stream %lu failed to encode (0x%08lX)", StreamIndex, hr);
        return hr;
    }
    if (Stream.Chain.Count() != 0)
        Sample->GetSampleTime(&Stream.Statistics.llLastTimestampEncoded);

    Dispatch(Stream);

    /* Encoded data piles up only as far as the sink keeps up */
    while (!DisableThrottling && Stream.PendingSamples > RW_WRITER_QUEUE_LIMIT && !IsShutdown && SUCCEEDED(Error))
        SleepConditionVariableCS(&Changed, &Lock, INFINITE);

    return Error;
}

STDMETHODIMP
RwSinkWriter::SendStreamTick(
    _In_ DWORD StreamIndex,
    _In_ LONGLONG Timestamp)
{
    RwWriterItem Item;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Writing)
        return MF_E_INVALIDREQUEST;
    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;

    Item.Kind = RwWriterItemKind::Tick;
    Item.Time = Timestamp;
    Streams[StreamIndex]->Pending.push_back(std::move(Item));
    Dispatch(*Streams[StreamIndex]);
    return Error;
}

STDMETHODIMP
RwSinkWriter::PlaceMarker(
    _In_ DWORD StreamIndex,
    _In_ LPVOID Context)
{
    RwWriterItem Item;

    RxMfLock Guard(&Lock);
    if (Callback.Get() == nullptr)
        return MF_E_INVALIDREQUEST;
    if (State != RwWriterState::Writing)
        return MF_E_INVALIDREQUEST;
    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;

    Item.Kind = RwWriterItemKind::Marker;
    Item.Context = Context;
    Streams[StreamIndex]->Pending.push_back(std::move(Item));
    Dispatch(*Streams[StreamIndex]);
    return Error;
}

STDMETHODIMP
RwSinkWriter::NotifyEndOfSegment(
    _In_ DWORD StreamIndex)
{
    RwSampleQueue Outputs;
    SIZE_T First;
    SIZE_T Last;
    SIZE_T Index;
    HRESULT hr;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Writing)
        return MF_E_INVALIDREQUEST;

    if (StreamIndex == (DWORD)MF_SINK_WRITER_ALL_STREAMS)
    {
        First = 0;
        Last = Streams.size();
    }
    else
    {
        if (StreamIndex >= Streams.size())
            return MF_E_INVALIDSTREAMNUMBER;
        First = StreamIndex;
        Last = First + 1;
    }

    for (Index = First; Index < Last; Index++)
    {
        RwWriterStream& Stream = *Streams[Index];
        RwWriterItem Item;

        hr = Stream.Chain.Drain(Outputs);
        QueueOutputs(Stream, Outputs);
        if (FAILED(hr))
            return hr;
        Item.Kind = RwWriterItemKind::Segment;
        Item.Context = RW_WRITER_SEGMENT;
        Stream.Pending.push_back(std::move(Item));
        Dispatch(Stream);
    }
    return Error;
}

STDMETHODIMP
RwSinkWriter::Flush(
    _In_ DWORD StreamIndex)
{
    SIZE_T First;
    SIZE_T Last;
    SIZE_T Index;

    RxMfLock Guard(&Lock);
    if (State != RwWriterState::Writing)
        return MF_E_INVALIDREQUEST;

    if (StreamIndex == (DWORD)MF_SINK_WRITER_ALL_STREAMS)
    {
        First = 0;
        Last = Streams.size();
    }
    else
    {
        if (StreamIndex >= Streams.size())
            return MF_E_INVALIDSTREAMNUMBER;
        First = StreamIndex;
        Last = First + 1;
    }

    for (Index = First; Index < Last; Index++)
    {
        RwWriterStream& Stream = *Streams[Index];

        Stream.Pending.clear();
        Stream.PendingSamples = 0;
        Stream.Chain.Flush();
        Stream.StreamSink->Flush();
    }
    WakeAllConditionVariable(&Changed);
    return S_OK;
}

HRESULT
RwSinkWriter::RunFinalize(VOID)
{
    RxComPtr<IMFFinalizableMediaSink> Finalizable;
    RwSampleQueue Outputs;
    BOOLEAN Waiting;
    HRESULT hr = S_OK;

    EnterCriticalSection(&Lock);

    /* Whatever the encoders hold goes out, then a marker behind it tells when the sink has it all */
    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
    {
        RwWriterItem Item;

        hr = Stream->Chain.Drain(Outputs);
        QueueOutputs(*Stream, Outputs);
        if (FAILED(hr))
            break;
        Item.Kind = RwWriterItemKind::Segment;
        Item.Context = RW_WRITER_FENCE;
        Stream->Pending.push_back(std::move(Item));
        Dispatch(*Stream);
    }

    for (;;)
    {
        Waiting = FALSE;
        for (std::unique_ptr<RwWriterStream>& Stream : Streams)
            Waiting = Waiting || !Stream->Pending.empty() || Stream->Fences > 0;
        if (!Waiting || IsShutdown || FAILED(Error) || FAILED(hr))
            break;
        SleepConditionVariableCS(&Changed, &Lock, INFINITE);
    }
    if (SUCCEEDED(hr))
        hr = Error;
    LeaveCriticalSection(&Lock);

    Clock->Stop();

    if (SUCCEEDED(hr) && SUCCEEDED(Sink->QueryInterface(IID_PPV_ARGS(Finalizable.Put()))))
    {
        FinalizeDone = FALSE;
        hr = Finalizable->BeginFinalize(&FinalizeCallback, nullptr);
        if (SUCCEEDED(hr))
        {
            EnterCriticalSection(&Lock);
            while (!FinalizeDone)
                SleepConditionVariableCS(&Changed, &Lock, INFINITE);
            hr = FinalizeStatus;
            LeaveCriticalSection(&Lock);
        }
    }

    if (!SinkFromApp)
        Sink->Shutdown();

    EnterCriticalSection(&Lock);
    for (std::unique_ptr<RwWriterStream>& Stream : Streams)
        Stream->Chain.Clear();
    State = RwWriterState::Finalized;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
RwSinkWriter::OnFinalizeDone(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IMFFinalizableMediaSink> Finalizable;
    HRESULT hr = E_NOINTERFACE;

    if (SUCCEEDED(Sink->QueryInterface(IID_PPV_ARGS(Finalizable.Put()))))
        hr = Finalizable->EndFinalize(Result);

    EnterCriticalSection(&Lock);
    FinalizeStatus = hr;
    FinalizeDone = TRUE;
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
RwSinkWriter::OnFinalizeWork(
    _In_ IMFAsyncResult* Result)
{
    HRESULT hr;

    UNREFERENCED_PARAMETER(Result);

    hr = RunFinalize();
    Callback->OnFinalize(hr);
    return S_OK;
}

STDMETHODIMP
RwSinkWriter::Finalize(VOID)
{
    HRESULT hr;

    EnterCriticalSection(&Lock);
    if (State != RwWriterState::Writing)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_INVALIDREQUEST;
    }
    State = RwWriterState::Finalizing;
    LeaveCriticalSection(&Lock);

    if (Callback.Get() == nullptr)
        return RunFinalize();

    hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_MULTITHREADED, 0, &FinalizeWorkCallback, nullptr);
    if (FAILED(hr))
    {
        EnterCriticalSection(&Lock);
        State = RwWriterState::Writing;
        LeaveCriticalSection(&Lock);
    }
    return hr;
}

HRESULT
RwSinkWriter::OnStreamSinkEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IUnknown> Token;
    RxComPtr<IMFStreamSink> StreamSink;
    RxComPtr<IMFMediaEvent> Event;
    RxComPtr<IMFSinkWriterCallback> Notify;
    MediaEventType Type = MEUnknown;
    PROPVARIANT Value;
    HRESULT Status = S_OK;
    PVOID Marker = nullptr;
    DWORD Index;
    BOOLEAN Rearm;
    BOOLEAN Report = FALSE;
    HRESULT hr;

    if (FAILED(Result->GetState(Token.Put())) || Token.Get() == nullptr ||
        FAILED(Token->QueryInterface(IID_PPV_ARGS(StreamSink.Put()))))
    {
        return S_OK;
    }
    hr = StreamSink->EndGetEvent(Result, Event.Put());
    if (FAILED(hr))
        return S_OK;

    Event->GetType(&Type);
    Event->GetStatus(&Status);
    PropVariantInit(&Value);
    Event->GetValue(&Value);

    EnterCriticalSection(&Lock);
    for (Index = 0; Index < Streams.size(); Index++)
    {
        RwWriterStream& Stream = *Streams[Index];

        if (Stream.StreamSink.Get() != StreamSink.Get())
            continue;

        if (Type == MEStreamSinkRequestSample)
        {
            Stream.Requests++;
            Dispatch(Stream);
        }
        else if (Type == MEStreamSinkMarker)
        {
            Marker = Value.vt == VT_UI8 ? reinterpret_cast<PVOID>((ULONG_PTR)Value.uhVal.QuadPart) : nullptr;
            if (Marker == RW_WRITER_FENCE)
            {
                if (Stream.Fences > 0)
                    Stream.Fences--;
            }
            else if (Callback.Get() != nullptr && Value.vt == VT_UI8 && Marker != RW_WRITER_SEGMENT)
            {
                Report = TRUE;
                Notify = Callback;
            }
        }
        else if (Type == MEError && FAILED(Status))
        {
            Error = Status;
        }
        break;
    }
    Rearm = !IsShutdown;
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);
    PropVariantClear(&Value);

    if (Report)
        Notify->OnMarker(Index, Marker);
    if (Rearm)
        StreamSink->BeginGetEvent(&StreamSinkCallback, StreamSink.Get());
    return S_OK;
}

STDMETHODIMP
RwSinkWriter::GetServiceForStream(
    _In_ DWORD StreamIndex,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    std::vector<RxComPtr<IUnknown>> Candidates;
    RxComPtr<IUnknown> Unknown;
    SIZE_T Node;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    {
        RxMfLock Guard(&Lock);

        if (StreamIndex == (DWORD)MF_SINK_WRITER_MEDIASINK)
        {
            if (Sink.Get() == nullptr)
                return MF_E_UNSUPPORTED_SERVICE;
            Sink->QueryInterface(IID_PPV_ARGS(Unknown.Put()));
            Candidates.push_back(Unknown);
        }
        else
        {
            if (StreamIndex >= Streams.size())
                return MF_E_INVALIDSTREAMNUMBER;

            RwWriterStream& Stream = *Streams[StreamIndex];
            for (Node = Stream.Chain.Count(); Node > 0; Node--)
            {
                Stream.Chain.At(Node - 1).Mft->QueryInterface(IID_PPV_ARGS(Unknown.Put()));
                Candidates.push_back(Unknown);
            }
            if (Stream.StreamSink.Get() != nullptr)
            {
                Stream.StreamSink->QueryInterface(IID_PPV_ARGS(Unknown.Put()));
                Candidates.push_back(Unknown);
            }
        }
    }

    hr = MF_E_UNSUPPORTED_SERVICE;
    for (const RxComPtr<IUnknown>& Candidate : Candidates)
    {
        if (IsEqualGUID(Service, GUID_NULL))
            hr = Candidate->QueryInterface(Riid, Object);
        else
            hr = MFGetService(Candidate.Get(), Service, Riid, Object);
        if (SUCCEEDED(hr))
            return hr;
    }
    return hr;
}

STDMETHODIMP
RwSinkWriter::GetStatistics(
    _In_ DWORD StreamIndex,
    _Out_ MF_SINK_WRITER_STATISTICS* Statistics)
{
    if (Statistics == nullptr)
        return E_POINTER;
    if (Statistics->cb != sizeof(*Statistics))
        return E_INVALIDARG;

    RxMfLock Guard(&Lock);
    if (State == RwWriterState::Created)
        return MF_E_INVALIDREQUEST;
    if (StreamIndex == (DWORD)MF_SINK_WRITER_ALL_STREAMS)
    {
        ZeroMemory(Statistics, sizeof(*Statistics));
        Statistics->cb = sizeof(*Statistics);
        for (std::unique_ptr<RwWriterStream>& Stream : Streams)
        {
            Statistics->qwNumSamplesReceived += Stream->Statistics.qwNumSamplesReceived;
            Statistics->qwNumSamplesEncoded += Stream->Statistics.qwNumSamplesEncoded;
            Statistics->qwNumSamplesProcessed += Stream->Statistics.qwNumSamplesProcessed;
            Statistics->dwByteCountQueued += Stream->Statistics.dwByteCountQueued;
            Statistics->qwByteCountProcessed += Stream->Statistics.qwByteCountProcessed;
        }
        return S_OK;
    }
    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;

    *Statistics = Streams[StreamIndex]->Statistics;
    Statistics->dwNumOutstandingSinkSampleRequests = (DWORD)Streams[StreamIndex]->Requests;
    return S_OK;
}

STDMETHODIMP
RwSinkWriter::GetTransformForStream(
    _In_ DWORD StreamIndex,
    _In_ DWORD TransformIndex,
    _Out_opt_ GUID* Category,
    _COM_Outptr_ IMFTransform** Transform)
{
    DWORD Visible = 0;
    SIZE_T Node;

    if (Transform == nullptr)
        return E_POINTER;
    *Transform = nullptr;

    RxMfLock Guard(&Lock);
    if (StreamIndex >= Streams.size())
        return MF_E_INVALIDSTREAMNUMBER;

    RwTransformChain& Chain = Streams[StreamIndex]->Chain;
    for (Node = 0; Node < Chain.Count(); Node++)
    {
        if (Chain.At(Node).Hidden || Visible++ != TransformIndex)
            continue;
        if (Category != nullptr)
            *Category = Chain.At(Node).Category;
        *Transform = Chain.At(Node).Mft.Copy();
        return S_OK;
    }
    return MF_E_INVALIDINDEX;
}

HRESULT
RwCreateSinkWriterFromUrl(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFByteStream* ByteStream,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RwSinkWriter* Writer;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Url == nullptr && ByteStream == nullptr)
        return E_INVALIDARG;

    Writer = new (std::nothrow) RwSinkWriter();
    if (Writer == nullptr)
        return E_OUTOFMEMORY;
    hr = Writer->InitializeFromUrl(Url, ByteStream, Attributes);
    if (SUCCEEDED(hr))
        hr = Writer->QueryInterface(Riid, Object);
    Writer->Release();
    return hr;
}

HRESULT
RwCreateSinkWriterFromSink(
    _In_ IMFMediaSink* Sink,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RwSinkWriter* Writer;
    HRESULT hr;

    *Object = nullptr;
    Writer = new (std::nothrow) RwSinkWriter();
    if (Writer == nullptr)
        return E_OUTOFMEMORY;
    hr = Writer->InitializeFromSink(Sink, Attributes);
    if (SUCCEEDED(hr))
        hr = Writer->QueryInterface(Riid, Object);
    Writer->Release();
    return hr;
}
