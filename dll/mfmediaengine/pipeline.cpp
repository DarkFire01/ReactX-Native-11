/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Engine worker: opens the resource, decodes through the source reader, plays audio through the SAR
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

#include <math.h>

/* Frames decoded ahead of the clock; decoders only have a few output surfaces to lend */
#define ME_VIDEO_QUEUE 3

/* Spacing of the timeupdate events sent while playing */
#define ME_TIMEUPDATE_MS 250

/* Waits for an asynchronous call to complete, for the IMFMediaEngineExtension open */
class MeWaitCallback final : public IMFAsyncCallback
{
public:
    MeWaitCallback()
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~MeWaitCallback()
    {
        if (Done != nullptr)
            CloseHandle(Done);
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    Invoke(
        _In_ IMFAsyncResult* AsyncResult) override
    {
        Result = AsyncResult;
        SetEvent(Done);
        return S_OK;
    }

    HANDLE Done;
    RxComPtr<IMFAsyncResult> Result;

private:
    LONG RefCount = 1;
};

DWORD
WINAPI
MeEngine::WorkerThread(
    _In_ LPVOID Context)
{
    MeEngine* Self = static_cast<MeEngine*>(Context);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Self->WorkerLoop();
    if (SUCCEEDED(hr))
        CoUninitialize();
    return 0;
}

VOID
MeEngine::WorkerLoop(VOID)
{
    for (;;)
    {
        DWORD Timeout = INFINITE;

        if (Reader.Get() != nullptr)
            Timeout = ClockState == MeClockRunning ? 4 : 20;
        WaitForSingleObject(Wake, Timeout);

        for (;;)
        {
            MeCommand Command;
            BOOLEAN Have = FALSE;

            EnterCriticalSection(&Lock);
            if (Quit)
            {
                LeaveCriticalSection(&Lock);
                ReleasePipeline();
                return;
            }
            if (!Commands.empty())
            {
                Command = Commands.front();
                Commands.pop_front();
                Have = TRUE;
            }
            LeaveCriticalSection(&Lock);
            if (!Have)
                break;
            Execute(Command);
        }

        if (Reader.Get() != nullptr)
        {
            PumpAudio();
            FillVideo();
            AdvanceVideo();
            DeliverTickedPlaying();
            CheckEnded();
        }
        if (NeedsPresent)
            PresentFrame();
    }
}

VOID
MeEngine::Execute(
    _In_ const MeCommand& Command)
{
    BOOLEAN Live;
    BOOLEAN Owed = FALSE;
    BOOLEAN Ready;

    EnterCriticalSection(&Lock);
    Live = Command.Generation == Generation;
    LeaveCriticalSection(&Lock);

    if (Command.Kind == MeCommandUnload)
    {
        ReleasePipeline();
        return;
    }
    if (!Live)
        return;

    switch (Command.Kind)
    {
        case MeCommandLoad:
            LoadResource(Command.Generation);
            break;

        case MeCommandSeek:
            FinishSeek(Command.Generation, SeekPipeline(Command.Time, Command.Flag));
            break;

        case MeCommandPlay:
            EnterCriticalSection(&Lock);
            Ready = Loaded && ReadyState >= MF_MEDIA_ENGINE_READY_HAVE_FUTURE_DATA && !Paused && !Seeking;
            if (Ready)
            {
                Owed = PlayingOwed;
                PlayingOwed = FALSE;
            }
            /* Starting at a rate the pipeline did not last run at repositions it, which reads as seeking */
            if (Ready && Owed && static_cast<float>(std::max(Rate, 0.0)) != AppliedRate)
            {
                RateSeek = TRUE;
                Seeking = TRUE;
                SeekTarget = Position;
            }
            LeaveCriticalSection(&Lock);
            if (!Ready)
                break;
            if (ClockState != MeClockRunning)
                StartClock();
            if (Owed)
                NotifyPlaying(Command.Generation);
            break;

        case MeCommandPause:
            if (ClockState == MeClockRunning)
                PauseClock();
            break;

        case MeCommandRate:
            if (ClockState == MeClockRunning)
                ApplyRate();
            break;

        case MeCommandStep:
            StepFrame(Command.Flag);
            break;

        case MeCommandSelect:
        {
            std::vector<BOOL> Wanted;
            std::vector<DWORD> Order;
            DWORD Index;

            EnterCriticalSection(&Lock);
            Wanted = Selection;
            Order = StreamOrder;
            LeaveCriticalSection(&Lock);
            if (Reader.Get() == nullptr)
                break;
            for (Index = 0; Index < Wanted.size() && Index < Order.size(); Index++)
            {
                DWORD Stream = Order[Index];

                if (Stream != VideoIndex && Stream != AudioIndex)
                    continue;
                Reader->SetStreamSelection(Stream, Wanted[Index]);
                if (Wanted[Index])
                    continue;
                if (Stream == VideoIndex)
                {
                    VideoEnd = TRUE;
                    Frames.clear();
                }
                else
                {
                    AudioEnd = TRUE;
                    AudioDrained = TRUE;
                }
            }
            break;
        }

        default:
            break;
    }
}

/* Resolves the URL or byte stream, asking the application's extension first when it gave one */
HRESULT
MeEngine::OpenSource(
    _In_ ULONG LoadGeneration,
    _Outptr_ IMFMediaSource** Opened)
{
    RxComPtr<IMFSourceResolver> Resolver;
    RxComPtr<IMFByteStream> Stream;
    RxComPtr<IMFMediaEngineExtension> Custom;
    RxComPtr<IUnknown> Object;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;
    BSTR Url = nullptr;
    HRESULT hr = E_FAIL;

    *Opened = nullptr;
    EnterCriticalSection(&Lock);
    Url = SysAllocString(SourceUrl != nullptr ? SourceUrl : L"");
    Stream = SourceStream;
    Custom = Extension;
    LeaveCriticalSection(&Lock);
    if (Url == nullptr)
        return E_OUTOFMEMORY;

    if (Custom.Get() != nullptr)
    {
        MeWaitCallback* Wait = new (std::nothrow) MeWaitCallback();
        RxComPtr<IUnknown> Cancel;

        if (Wait != nullptr && Wait->Done != nullptr &&
            SUCCEEDED(Custom->BeginCreateObject(Url, Stream.Get(), MF_OBJECT_MEDIASOURCE, Cancel.Put(), Wait, nullptr)))
        {
            WaitForSingleObject(Wait->Done, INFINITE);
            hr = Custom->EndCreateObject(Wait->Result.Get(), Object.Put());
        }
        if (Wait != nullptr)
            Wait->Release();
    }

    if (Object.Get() == nullptr)
    {
        hr = MFCreateSourceResolver(Resolver.Put());
        if (SUCCEEDED(hr) && Stream.Get() != nullptr)
        {
            hr = Resolver->CreateObjectFromByteStream(Stream.Get(), Url, MF_RESOLUTION_MEDIASOURCE |
                                                      MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                                                      nullptr, &Type, Object.Put());
        }
        else if (SUCCEEDED(hr))
        {
            hr = Resolver->CreateObjectFromURL(Url, MF_RESOLUTION_MEDIASOURCE, nullptr, &Type, Object.Put());
        }
    }
    SysFreeString(Url);
    if (FAILED(hr))
        return hr;
    return Object->QueryInterface(IID_PPV_ARGS(Opened));
}

/* Reads the decoded picture layout the frame copies work from */
static
VOID
MeReadVideoFormat(
    _In_ IMFMediaType* Type,
    _Out_ MeVideoFormat* VideoFormat,
    _Out_ LONGLONG* FrameDuration)
{
    MFVideoArea Area;
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    UINT32 Matrix = MFVideoTransferMatrix_Unknown;
    UINT32 Range = MFNominalRange_Unknown;
    UINT32 Stride = 0;
    UINT64 Average = 0;

    ZeroMemory(VideoFormat, sizeof(*VideoFormat));
    Type->GetGUID(MF_MT_SUBTYPE, &VideoFormat->Subtype);
    MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &VideoFormat->Width, &VideoFormat->Height);
    SetRect(&VideoFormat->Aperture, 0, 0, VideoFormat->Width, VideoFormat->Height);
    if (SUCCEEDED(Type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&Area), sizeof(Area), nullptr)) ||
        SUCCEEDED(Type->GetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&Area), sizeof(Area), nullptr)))
    {
        if (Area.Area.cx > 0 && Area.Area.cy > 0)
        {
            SetRect(&VideoFormat->Aperture, Area.OffsetX.value, Area.OffsetY.value, Area.OffsetX.value + Area.Area.cx,
                    Area.OffsetY.value + Area.Area.cy);
        }
    }
    if (FAILED(MFGetAttributeRatio(Type, MF_MT_PIXEL_ASPECT_RATIO, &VideoFormat->ParX, &VideoFormat->ParY)) ||
        VideoFormat->ParX == 0 || VideoFormat->ParY == 0)
    {
        VideoFormat->ParX = 1;
        VideoFormat->ParY = 1;
    }
    if (SUCCEEDED(Type->GetUINT32(MF_MT_DEFAULT_STRIDE, &Stride)))
        VideoFormat->Stride = static_cast<LONG>(Stride);

    /* Unlabeled video follows the usual rule: HD sizes are BT.709, the rest BT.601 */
    Type->GetUINT32(MF_MT_YUV_MATRIX, &Matrix);
    if (Matrix == MFVideoTransferMatrix_BT709)
        VideoFormat->Bt709 = TRUE;
    else if (Matrix != MFVideoTransferMatrix_BT601 && Matrix != MFVideoTransferMatrix_SMPTE240M)
        VideoFormat->Bt709 = VideoFormat->Width > 1024 || VideoFormat->Height > 576;
    Type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &Range);
    VideoFormat->FullRange = Range == MFNominalRange_0_255;

    if (SUCCEEDED(MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Numerator, &Denominator)) && Numerator != 0 &&
        SUCCEEDED(MFFrameRateToAverageTimePerFrame(Numerator, Denominator, &Average)) && Average != 0)
    {
        *FrameDuration = static_cast<LONGLONG>(Average);
    }
}

HRESULT
MeEngine::ConfigureVideo(VOID)
{
    static const GUID* Subtypes[] = { &MFVideoFormat_NV12, &MFVideoFormat_RGB32 };
    RxComPtr<IMFMediaType> Chosen;
    MeVideoFormat NewFormat;
    HRESULT hr = E_FAIL;
    UINT Index;

    for (Index = 0; Index < _countof(Subtypes); Index++)
    {
        RxComPtr<IMFMediaType> Type;

        hr = MFCreateMediaType(Type.Put());
        if (FAILED(hr))
            return hr;
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Type->SetGUID(MF_MT_SUBTYPE, *Subtypes[Index]);
        hr = Reader->SetCurrentMediaType(VideoIndex, nullptr, Type.Get());
        if (SUCCEEDED(hr))
            break;
    }
    if (FAILED(hr))
        return hr;

    hr = Reader->GetCurrentMediaType(VideoIndex, Chosen.Put());
    if (FAILED(hr))
        return hr;
    MeReadVideoFormat(Chosen.Get(), &NewFormat, &FrameDuration);
    if (NewFormat.Width == 0 || NewFormat.Height == 0)
        return MF_E_INVALIDMEDIATYPE;
    EnterCriticalSection(&Lock);
    Format = NewFormat;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
MeEngine::ConfigureAudio(VOID)
{
    static const GUID* Subtypes[] = { &MFAudioFormat_Float, &MFAudioFormat_PCM };
    HRESULT hr = E_FAIL;
    UINT Index;

    for (Index = 0; Index < _countof(Subtypes); Index++)
    {
        RxComPtr<IMFMediaType> Type;

        hr = MFCreateMediaType(Type.Put());
        if (FAILED(hr))
            return hr;
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetGUID(MF_MT_SUBTYPE, *Subtypes[Index]);
        hr = Reader->SetCurrentMediaType(AudioIndex, nullptr, Type.Get());
        if (SUCCEEDED(hr))
            break;
    }
    if (SUCCEEDED(hr))
        hr = Reader->GetCurrentMediaType(AudioIndex, AudioType.Put());
    return hr;
}

/* Rendering modes need a device even when the application only gave a window */
static
HRESULT
MeCreateDeviceManager(
    _Outptr_ IMFDXGIDeviceManager** Created)
{
    RxComPtr<ID3D11Device> Device;
    RxComPtr<ID3D10Multithread> Multithread;
    UINT Token = 0;
    HRESULT hr;

    *Created = nullptr;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                           D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, Device.Put(), nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    if (SUCCEEDED(Device->QueryInterface(IID_PPV_ARGS(Multithread.Put()))))
        Multithread->SetMultithreadProtected(TRUE);
    hr = MFCreateDXGIDeviceManager(&Token, Created);
    if (SUCCEEDED(hr))
        hr = (*Created)->ResetDevice(Device.Get(), Token);
    return hr;
}

HRESULT
MeEngine::OpenReader(VOID)
{
    RxComPtr<IMFAttributes> Attributes;
    DWORD Count = 0;
    DWORD Index;
    BOOLEAN AudioOnly = (CreateFlags & MF_MEDIA_ENGINE_AUDIOONLY) != 0;
    HRESULT hr;

    hr = Descriptor->GetStreamDescriptorCount(&Count);
    if (FAILED(hr))
        return hr;
    VideoIndex = MAXDWORD;
    AudioIndex = MAXDWORD;
    for (Index = 0; Index < Count; Index++)
    {
        RxComPtr<IMFStreamDescriptor> Stream;
        RxComPtr<IMFMediaTypeHandler> Handler;
        GUID Major = GUID_NULL;
        BOOL Selected;

        if (FAILED(Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Stream.Put())) ||
            FAILED(Stream->GetMediaTypeHandler(Handler.Put())) || FAILED(Handler->GetMajorType(&Major)))
        {
            continue;
        }
        if (Major == MFMediaType_Video && VideoIndex == MAXDWORD && !AudioOnly)
            VideoIndex = Index;
        else if (Major == MFMediaType_Audio && AudioIndex == MAXDWORD)
            AudioIndex = Index;
    }
    if (VideoIndex == MAXDWORD && AudioIndex == MAXDWORD)
        return MF_E_INVALIDSTREAMNUMBER;

    if (VideoIndex != MAXDWORD && Manager.Get() == nullptr && (Window != nullptr || Visual.Get() != nullptr || Windowless))
    {
        hr = MeCreateDeviceManager(Manager.Put());
        if (FAILED(hr))
            return hr;
        OwnManager = TRUE;
    }

    hr = MFCreateAttributes(Attributes.Put(), 4);
    if (FAILED(hr))
        return hr;
    Attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (Manager.Get() != nullptr && VideoIndex != MAXDWORD)
    {
        Attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, Manager.Get());
        Attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }
    hr = MFCreateSourceReaderFromMediaSource(Source.Get(), Attributes.Get(), Reader.Put());
    if (FAILED(hr))
        return hr;

    Reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (VideoIndex != MAXDWORD)
    {
        Reader->SetStreamSelection(VideoIndex, TRUE);
        if (FAILED(ConfigureVideo()))
        {
            Reader->SetStreamSelection(VideoIndex, FALSE);
            VideoIndex = MAXDWORD;
        }
    }
    if (AudioIndex != MAXDWORD)
    {
        Reader->SetStreamSelection(AudioIndex, TRUE);
        if (FAILED(ConfigureAudio()))
        {
            Reader->SetStreamSelection(AudioIndex, FALSE);
            AudioIndex = MAXDWORD;
        }
    }
    if (VideoIndex == MAXDWORD && AudioIndex == MAXDWORD)
        return MF_E_TOPO_CODEC_NOT_FOUND;
    return S_OK;
}

/* The SAR plays the audio and, when there is audio, drives the presentation clock */
HRESULT
MeEngine::CreateAudioOutput(VOID)
{
    RxComPtr<IMFPresentationTimeSource> TimeSource;
    RxComPtr<IMFPresentationClock> NewClock;
    RxComPtr<IMFRateControl> NewRate;
    RxComPtr<IMFAudioStreamVolume> NewVolume;
    RxComPtr<IMFRateSupport> NewRates;
    HRESULT hr;

    if (AudioIndex != MAXDWORD)
    {
        RxComPtr<IMFAttributes> Attributes;
        RxComPtr<IMFMediaTypeHandler> Handler;

        hr = MFCreateAttributes(Attributes.Put(), 3);
        if (SUCCEEDED(hr))
        {
            EnterCriticalSection(&Lock);
            Attributes->SetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_STREAM_CATEGORY, AudioCategory);
            Attributes->SetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ROLE, AudioRole);
            if (EndpointId != nullptr)
                Attributes->SetString(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, EndpointId);
            LeaveCriticalSection(&Lock);
            hr = MFCreateAudioRenderer(Attributes.Get(), AudioSink.Put());
        }
        if (SUCCEEDED(hr))
            hr = AudioSink->GetStreamSinkByIndex(0, AudioStream.Put());
        if (SUCCEEDED(hr))
            hr = AudioStream->GetMediaTypeHandler(Handler.Put());
        if (SUCCEEDED(hr))
            hr = Handler->SetCurrentMediaType(AudioType.Get());
        if (SUCCEEDED(hr))
            hr = AudioSink->QueryInterface(IID_PPV_ARGS(TimeSource.Put()));
        if (FAILED(hr))
        {
            /* Without an audio device the clip still plays, silently */
            RX_TRACE(L"audio renderer unavailable 0x%08lX", hr);
            if (AudioSink.Get() != nullptr)
                AudioSink->Shutdown();
            AudioSink.Reset();
            AudioStream.Reset();
            TimeSource.Reset();
            Reader->SetStreamSelection(AudioIndex, FALSE);
            AudioEnd = TRUE;
            AudioDrained = TRUE;
        }
    }

    if (TimeSource.Get() == nullptr)
    {
        hr = MFCreateSystemTimeSource(TimeSource.Put());
        if (FAILED(hr))
            return hr;
    }
    hr = MFCreatePresentationClock(NewClock.Put());
    if (SUCCEEDED(hr))
        hr = NewClock->SetTimeSource(TimeSource.Get());
    if (SUCCEEDED(hr) && AudioSink.Get() != nullptr)
        hr = AudioSink->SetPresentationClock(NewClock.Get());
    if (FAILED(hr))
        return hr;
    NewClock->QueryInterface(IID_PPV_ARGS(NewRate.Put()));
    if (AudioSink.Get() != nullptr)
    {
        MFGetService(AudioSink.Get(), MR_STREAM_VOLUME_SERVICE, IID_PPV_ARGS(NewVolume.Put()));
        if (FAILED(MFGetService(AudioSink.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(NewRates.Put()))))
            AudioSink->QueryInterface(IID_PPV_ARGS(NewRates.Put()));
    }

    AppliedRate = 1.0f;
    EnterCriticalSection(&Lock);
    Clock = NewClock;
    ClockRate = NewRate;
    StreamVolume = NewVolume;
    AudioRates = NewRates;
    ClockState = MeClockStopped;
    ApplyVolumeLocked();
    LeaveCriticalSection(&Lock);
    ApplyRate();
    return S_OK;
}

VOID
MeEngine::ReleasePipeline(VOID)
{
    RxComPtr<IMFPresentationClock> OldClock;

    EnterCriticalSection(&Lock);
    OldClock = Clock;
    Clock.Reset();
    ClockRate.Reset();
    StreamVolume.Reset();
    AudioRates.Reset();
    ClockState = MeClockStopped;
    PlayedFrom = -1;
    LeaveCriticalSection(&Lock);

    if (OldClock.Get() != nullptr)
        OldClock->Stop();
    if (AudioSink.Get() != nullptr)
        AudioSink->Shutdown();
    AudioStream.Reset();
    AudioSink.Reset();
    AudioType.Reset();
    Frames.clear();
    Reader.Reset();
    if (Source.Get() != nullptr)
        Source->Shutdown();
    Source.Reset();
    OldClock.Reset();

    EnterCriticalSection(&OutputLock);
    ReleaseOutput();
    LeaveCriticalSection(&OutputLock);

    VideoIndex = MAXDWORD;
    AudioIndex = MAXDWORD;
    VideoEnd = FALSE;
    AudioEnd = FALSE;
    AudioDrained = FALSE;
    AudioRequests = 0;
    AudioSkipUntil = 0;
    VideoSkipUntil = -1;
}

/* The engine numbers streams video first, then audio, then the rest, each kept in source order */
static
VOID
MeOrderStreams(
    _In_ IMFPresentationDescriptor* Presentation,
    _Out_ std::vector<DWORD>& Order)
{
    static const GUID* Majors[] = { &MFMediaType_Video, &MFMediaType_Audio, nullptr };
    DWORD Count = 0;
    UINT Pass;
    DWORD Index;

    Order.clear();
    Presentation->GetStreamDescriptorCount(&Count);
    for (Pass = 0; Pass < _countof(Majors); Pass++)
    {
        for (Index = 0; Index < Count; Index++)
        {
            RxComPtr<IMFStreamDescriptor> Stream;
            RxComPtr<IMFMediaTypeHandler> Handler;
            GUID Major = GUID_NULL;
            BOOL Selected;

            if (SUCCEEDED(Presentation->GetStreamDescriptorByIndex(Index, &Selected, Stream.Put())) &&
                SUCCEEDED(Stream->GetMediaTypeHandler(Handler.Put())))
            {
                Handler->GetMajorType(&Major);
            }
            if (Majors[Pass] != nullptr ? Major == *Majors[Pass]
                                        : Major != MFMediaType_Video && Major != MFMediaType_Audio)
            {
                Order.push_back(Index);
            }
        }
    }
}

VOID
MeEngine::LoadResource(
    _In_ ULONG LoadGeneration)
{
    RxComPtr<IMFMediaSource> Opened;
    RxComPtr<IMFPresentationDescriptor> NewDescriptor;
    RxComPtr<IMFRateSupport> NewRates;
    std::vector<BOOL> NewSelection;
    std::vector<DWORD> NewOrder;
    UINT64 DurationHns = 0;
    DWORD NewCharacteristics = 0;
    DWORD Index;
    double StartAt;
    BOOLEAN Play;
    BOOLEAN Owed;
    HRESULT hr;

    ReleasePipeline();
    EnterCriticalSection(&Lock);
    if (LoadGeneration != Generation)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    NetworkState = MF_MEDIA_ENGINE_NETWORK_LOADING;
    LeaveCriticalSection(&Lock);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_LOADSTART);

    hr = OpenSource(LoadGeneration, Opened.Put());
    if (SUCCEEDED(hr))
    {
        Source = Opened;
        hr = Source->CreatePresentationDescriptor(NewDescriptor.Put());
    }
    if (SUCCEEDED(hr))
    {
        Descriptor = NewDescriptor;
        hr = OpenReader();
    }
    if (FAILED(hr))
    {
        ULONG Failed = LoadGeneration;

        Descriptor.Reset();
        ReleasePipeline();
        EnterCriticalSection(&Lock);
        if (Failed == Generation)
        {
            MeCreateError(MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED, hr, Error.Put());
            NetworkState = MF_MEDIA_ENGINE_NETWORK_NO_SOURCE;
        }
        LeaveCriticalSection(&Lock);
        NotifyAsync(Failed, MF_MEDIA_ENGINE_EVENT_ERROR, MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED, hr);
        return;
    }

    NewDescriptor->GetUINT64(MF_PD_DURATION, &DurationHns);
    MeOrderStreams(NewDescriptor.Get(), NewOrder);
    for (Index = 0; Index < NewOrder.size(); Index++)
        NewSelection.push_back(NewOrder[Index] == VideoIndex || NewOrder[Index] == AudioIndex);
    Source->GetCharacteristics(&NewCharacteristics);
    if (FAILED(MFGetService(Source.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(NewRates.Put()))))
        Source->QueryInterface(IID_PPV_ARGS(NewRates.Put()));

    EnterCriticalSection(&Lock);
    if (LoadGeneration != Generation)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    Descriptor = NewDescriptor;
    SourceRates = NewRates;
    Selection = NewSelection;
    StreamOrder = NewOrder;
    Characteristics = NewCharacteristics;
    Duration = DurationHns / ME_HNS_PER_SECOND;
    VideoPresent = VideoIndex != MAXDWORD;
    AudioPresent = AudioIndex != MAXDWORD;
    FramesRendered = 0;
    FramesDropped = 0;
    Loaded = TRUE;
    ReadyState = MF_MEDIA_ENGINE_READY_HAVE_METADATA;
    StartAt = Position;
    LeaveCriticalSection(&Lock);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_DURATIONCHANGE);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA);

    hr = CreateAudioOutput();
    if (FAILED(hr))
    {
        RX_TRACE(L"no presentation clock 0x%08lX", hr);
        return;
    }

    /* The first picture, or the one at the start position set before the metadata arrived */
    if (StartAt > 0)
    {
        StartAt = SeekPipeline(StartAt, FALSE);
    }
    else if (VideoIndex != MAXDWORD)
    {
        MeFrame First;

        if (ReadVideoFrame(&First) == S_OK)
        {
            EnterCriticalSection(&Lock);
            Current = First;
            NewFrame = TRUE;
            FramesRendered++;
            LeaveCriticalSection(&Lock);
        }
    }

    EnterCriticalSection(&Lock);
    if (LoadGeneration != Generation)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    Position = StartAt;
    ReadyState = MF_MEDIA_ENGINE_READY_HAVE_ENOUGH_DATA;
    LeaveCriticalSection(&Lock);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_LOADEDDATA);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_CANPLAY);
    NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_CANPLAYTHROUGH);

    EnterCriticalSection(&Lock);
    Play = AutoPlay && Paused && LoadGeneration == Generation;
    if (Play)
    {
        Paused = FALSE;
        PlayingOwed = TRUE;
    }
    LeaveCriticalSection(&Lock);
    if (Play)
        NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_PLAY);

    EnterCriticalSection(&Lock);
    if (LoadGeneration == Generation)
        NetworkState = MF_MEDIA_ENGINE_NETWORK_IDLE;
    LeaveCriticalSection(&Lock);

    if (VideoIndex != MAXDWORD)
    {
        if (Window != nullptr || Visual.Get() != nullptr || Windowless)
        {
            EnterCriticalSection(&OutputLock);
            CreateOutput();
            LeaveCriticalSection(&OutputLock);
            PresentFrame();
        }
        NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_FORMATCHANGE);
        NotifyAsync(LoadGeneration, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
    }

    EnterCriticalSection(&Lock);
    Play = !Paused && !Seeking && LoadGeneration == Generation;
    Owed = Play && PlayingOwed;
    if (Owed)
        PlayingOwed = FALSE;
    LeaveCriticalSection(&Lock);
    if (Play)
        StartClock();
    if (Owed)
        NotifyPlaying(LoadGeneration);
}

HRESULT
MeEngine::ReadVideoFrame(
    _Out_ MeFrame* Frame)
{
    for (;;)
    {
        RxComPtr<IMFSample> Sample;
        DWORD Stream = 0;
        DWORD Flags = 0;
        LONGLONG Time = 0;
        LONGLONG Length = 0;
        HRESULT hr;

        hr = Reader->ReadSample(VideoIndex, 0, &Stream, &Flags, &Time, Sample.Put());
        if (FAILED(hr))
        {
            VideoEnd = TRUE;
            return hr;
        }
        if (Flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
        {
            RxComPtr<IMFMediaType> Type;
            MeVideoFormat NewFormat;

            if (SUCCEEDED(Reader->GetCurrentMediaType(VideoIndex, Type.Put())))
            {
                MeReadVideoFormat(Type.Get(), &NewFormat, &FrameDuration);
                EnterCriticalSection(&Lock);
                Format = NewFormat;
                LeaveCriticalSection(&Lock);
            }
        }
        if (Flags & MF_SOURCE_READERF_ENDOFSTREAM)
        {
            VideoEnd = TRUE;
            return S_FALSE;
        }
        if (Sample.Get() == nullptr)
            continue;
        if (FAILED(Sample->GetSampleDuration(&Length)) || Length <= 0)
            Length = FrameDuration;
        Frame->Sample = Sample;
        Frame->Time = Time;
        Frame->Duration = Length;
        return S_OK;
    }
}

/* Reads the SAR's events; a rate change makes it drop its format, which has to be set again */
VOID
MeEngine::DrainAudioEvents(
    _In_ BOOLEAN CountRequests)
{
    for (;;)
    {
        RxComPtr<IMFMediaEvent> Event;
        RxComPtr<IMFMediaTypeHandler> Handler;
        MediaEventType Type = MEUnknown;

        if (FAILED(AudioStream->GetEvent(MF_EVENT_FLAG_NO_WAIT, Event.Put())))
            break;
        Event->GetType(&Type);
        if (Type == MEStreamSinkRequestSample && CountRequests)
        {
            AudioRequests++;
        }
        else if (Type == MEStreamSinkMarker)
        {
            AudioDrained = TRUE;
        }
        else if (Type == MEStreamSinkFormatInvalidated && SUCCEEDED(AudioStream->GetMediaTypeHandler(Handler.Put())))
        {
            Handler->SetCurrentMediaType(AudioType.Get());
            if (CountRequests && ClockState != MeClockStopped)
                ResyncAudio();
        }
    }
}

/* Setting the format again empties the SAR, so the audio it dropped is read again from the clock's position */
VOID
MeEngine::ResyncAudio(VOID)
{
    PROPVARIANT Where;
    LONGLONG Now = ClockTime();

    if (!Frames.empty())
        VideoSkipUntil = Frames.back().Time;
    else if (VideoIndex != MAXDWORD && !VideoEnd)
        VideoSkipUntil = Now;
    PropVariantInit(&Where);
    Where.vt = VT_I8;
    Where.hVal.QuadPart = Now;
    Reader->SetCurrentPosition(GUID_NULL, Where);
    AudioSkipUntil = Now;
    AudioEnd = FALSE;
    AudioDrained = FALSE;
    if (VideoIndex != MAXDWORD && VideoSkipUntil >= 0)
        VideoEnd = FALSE;
}

VOID
MeEngine::PumpAudio(VOID)
{
    if (AudioStream.Get() == nullptr)
        return;
    DrainAudioEvents(TRUE);

    if (ClockState == MeClockStopped)
        return;
    while (AudioRequests != 0 && !AudioEnd)
    {
        RxComPtr<IMFSample> Sample;
        DWORD Stream = 0;
        DWORD Flags = 0;
        LONGLONG Time = 0;
        LONGLONG Length = 0;
        HRESULT hr;

        hr = Reader->ReadSample(AudioIndex, 0, &Stream, &Flags, &Time, Sample.Put());
        if (FAILED(hr) || (Flags & MF_SOURCE_READERF_ENDOFSTREAM))
        {
            AudioEnd = TRUE;
            AudioStream->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, nullptr);
            break;
        }
        if (Sample.Get() == nullptr)
            continue;
        Sample->GetSampleDuration(&Length);
        if (Time + Length <= AudioSkipUntil)
            continue;
        if (SUCCEEDED(AudioStream->ProcessSample(Sample.Get())))
            AudioRequests--;
    }
}

VOID
MeEngine::FillVideo(VOID)
{
    while (VideoIndex != MAXDWORD && !VideoEnd && Frames.size() < ME_VIDEO_QUEUE)
    {
        MeFrame Frame;

        if (ReadVideoFrame(&Frame) != S_OK)
            break;
        if (Frame.Time <= VideoSkipUntil)
            continue;
        VideoSkipUntil = -1;
        Frames.push_back(Frame);
    }
}

LONGLONG
MeEngine::ClockTime(VOID)
{
    LONGLONG Time = 0;

    if (Clock.Get() != nullptr)
        Clock->GetTime(&Time);
    return Time;
}

/* Moves the newest picture whose time has come onto the screen, dropping the ones it overtook */
VOID
MeEngine::AdvanceVideo(VOID)
{
    MeFrame Due;
    BOOLEAN Found = FALSE;
    LONGLONG Now;

    if (ClockState != MeClockRunning || Frames.empty())
        return;
    Now = ClockTime();
    while (!Frames.empty() && Frames.front().Time <= Now)
    {
        if (Found)
            FramesDropped++;
        Due = Frames.front();
        Frames.pop_front();
        Found = TRUE;
    }
    if (!Found)
        return;

    EnterCriticalSection(&Lock);
    Current = Due;
    NewFrame = TRUE;
    NeedsPresent = TRUE;
    FramesRendered++;
    LeaveCriticalSection(&Lock);
}

/* A frame server application only counts as playing once it has taken a frame from the running clock */
VOID
MeEngine::NotifyPlaying(
    _In_ ULONG PlayingGeneration)
{
    BOOLEAN Wait;

    EnterCriticalSection(&Lock);
    Wait = VideoIndex != MAXDWORD && Window == nullptr && Visual.Get() == nullptr && !Windowless &&
           PlayingGeneration == Generation;
    if (Wait)
    {
        PlayingWaitsForTick = TRUE;
        TickSeen = FALSE;
    }
    LeaveCriticalSection(&Lock);
    if (Wait)
        return;

    NotifyAsync(PlayingGeneration, MF_MEDIA_ENGINE_EVENT_PLAYING);
    EnterCriticalSection(&Lock);
    if (RateSeek)
    {
        RateSeek = FALSE;
        Seeking = FALSE;
    }
    LeaveCriticalSection(&Lock);
}

VOID
MeEngine::DeliverTickedPlaying(VOID)
{
    ULONG PlayingGeneration;
    BOOLEAN Deliver;

    EnterCriticalSection(&Lock);
    Deliver = PlayingWaitsForTick && TickSeen;
    if (Deliver)
    {
        PlayingWaitsForTick = FALSE;
        TickSeen = FALSE;
    }
    PlayingGeneration = Generation;
    LeaveCriticalSection(&Lock);
    if (!Deliver)
        return;

    NotifyAsync(PlayingGeneration, MF_MEDIA_ENGINE_EVENT_PLAYING);
    EnterCriticalSection(&Lock);
    if (RateSeek)
    {
        RateSeek = FALSE;
        Seeking = FALSE;
    }
    LeaveCriticalSection(&Lock);
}

VOID
MeEngine::ClosePlayedRange(VOID)
{
    EnterCriticalSection(&Lock);
    if (PlayedFrom >= 0)
    {
        MeAddInterval(Played, PlayedFrom / ME_HNS_PER_SECOND, CurrentPositionLocked());
        PlayedFrom = -1;
    }
    LeaveCriticalSection(&Lock);
}

VOID
MeEngine::ApplyRate(VOID)
{
    float Wanted;

    EnterCriticalSection(&Lock);
    Wanted = static_cast<float>(Rate);
    LeaveCriticalSection(&Lock);

    /* Reverse playback is not decoded; the clock holds still instead */
    if (Wanted < 0)
        Wanted = 0;
    if (ClockRate.Get() == nullptr || Wanted == AppliedRate)
        return;
    if (FAILED(ClockRate->SetRate(FALSE, Wanted)))
        ClockRate->SetRate(TRUE, Wanted);
    AppliedRate = Wanted;
}

VOID
MeEngine::StartClock(VOID)
{
    double From;
    HRESULT hr;

    if (Clock.Get() == nullptr)
        return;
    EnterCriticalSection(&Lock);
    From = Position;
    LeaveCriticalSection(&Lock);

    ApplyRate();
    if (ClockState == MeClockStopped)
    {
        AudioRequests = 0;
        hr = Clock->Start(static_cast<LONGLONG>(From * ME_HNS_PER_SECOND));
    }
    else
    {
        hr = Clock->Start(PRESENTATION_CURRENT_POSITION);
    }
    if (FAILED(hr))
    {
        RX_TRACE(L"clock start failed 0x%08lX", hr);
        return;
    }

    EnterCriticalSection(&Lock);
    ClockState = MeClockRunning;
    PlayedFrom = static_cast<LONGLONG>(From * ME_HNS_PER_SECOND);
    LeaveCriticalSection(&Lock);
    LastTimeUpdate = GetTickCount64();
}

VOID
MeEngine::PauseClock(VOID)
{
    LONGLONG Time;

    if (Clock.Get() == nullptr)
        return;
    Clock->Pause();
    Time = ClockTime();
    ClosePlayedRange();
    EnterCriticalSection(&Lock);
    Position = Time / ME_HNS_PER_SECOND;
    if (!isnan(Duration) && Position > Duration)
        Position = Duration;
    ClockState = MeClockPaused;
    LeaveCriticalSection(&Lock);
}

/* Stopping the clock makes the SAR drop what it holds, so the next start plays from the new position */
VOID
MeEngine::StopClock(VOID)
{
    if (ClockState == MeClockRunning)
        ClosePlayedRange();
    if (Clock.Get() != nullptr && ClockState != MeClockStopped)
        Clock->Stop();
    if (AudioStream.Get() != nullptr)
    {
        AudioStream->Flush();
        DrainAudioEvents(FALSE);
    }
    AudioRequests = 0;
    EnterCriticalSection(&Lock);
    ClockState = MeClockStopped;
    LeaveCriticalSection(&Lock);
}

/* Repositions the reader and decodes up to the frame shown at the new time; returns the new position */
double
MeEngine::SeekPipeline(
    _In_ double Time,
    _In_ BOOLEAN Approximate)
{
    PROPVARIANT Where;
    LONGLONG Target;
    double Reached = Time;
    MeFrame Frame;
    BOOLEAN Found = FALSE;

    if (Reader.Get() == nullptr)
        return Time;
    StopClock();

    Target = static_cast<LONGLONG>(std::max(Time, 0.0) * ME_HNS_PER_SECOND);
    PropVariantInit(&Where);
    Where.vt = VT_I8;
    Where.hVal.QuadPart = Target;
    Reader->SetCurrentPosition(GUID_NULL, Where);
    Frames.clear();
    VideoEnd = FALSE;
    VideoSkipUntil = -1;
    AudioEnd = AudioStream.Get() == nullptr;
    AudioDrained = AudioStream.Get() == nullptr;
    AudioSkipUntil = Target;

    if (VideoIndex != MAXDWORD)
    {
        MeFrame Previous;

        while (ReadVideoFrame(&Frame) == S_OK)
        {
            if (Frame.Time + Frame.Duration > Target)
            {
                Found = TRUE;
                break;
            }
            Previous = Frame;
        }

        /* An approximate seek settles on the picture before the target instead of decoding up to it */
        if (Approximate && Found && Frame.Time >= Target && Previous.Sample.Get() != nullptr)
        {
            Frames.push_front(Frame);
            Frame = Previous;
        }
        if (Found)
        {
            if (Approximate)
            {
                Reached = Frame.Time / ME_HNS_PER_SECOND;
                AudioSkipUntil = Frame.Time;
            }
            EnterCriticalSection(&Lock);
            Current = Frame;
            NewFrame = TRUE;
            NeedsPresent = TRUE;
            FramesRendered++;
            LeaveCriticalSection(&Lock);
        }
    }
    return Reached;
}

VOID
MeEngine::FinishSeek(
    _In_ ULONG SeekGeneration,
    _In_ double Reached)
{
    BOOLEAN Pending;
    BOOLEAN Approximate;
    BOOLEAN Play;
    BOOLEAN Owed;
    double Next;

    EnterCriticalSection(&Lock);
    if (SeekGeneration != Generation)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    Position = Reached;
    Seeking = FALSE;
    Pending = HasPendingSeek;
    Next = PendingSeekTime;
    Approximate = PendingApproximate;
    HasPendingSeek = FALSE;
    LeaveCriticalSection(&Lock);
    NotifyAsync(SeekGeneration, MF_MEDIA_ENGINE_EVENT_SEEKED);

    /* The seek that waited behind this one runs now */
    if (Pending)
    {
        EnterCriticalSection(&Lock);
        Seeking = TRUE;
        SeekTarget = std::max(Next, 0.0);
        LeaveCriticalSection(&Lock);
        NotifyAsync(SeekGeneration, MF_MEDIA_ENGINE_EVENT_SEEKING);
        NotifyAsync(SeekGeneration, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
        FinishSeek(SeekGeneration, SeekPipeline(std::max(Next, 0.0), Approximate));
        return;
    }

    EnterCriticalSection(&Lock);
    Play = !Paused && SeekGeneration == Generation;
    Owed = Play && PlayingOwed;
    if (Owed)
        PlayingOwed = FALSE;
    LeaveCriticalSection(&Lock);
    if (Play)
        StartClock();
    if (Owed)
        NotifyPlaying(SeekGeneration);
}

VOID
MeEngine::StepFrame(
    _In_ BOOLEAN Forward)
{
    ULONG StepGeneration;
    double From;

    EnterCriticalSection(&Lock);
    StepGeneration = Generation;
    From = CurrentPositionLocked();
    LeaveCriticalSection(&Lock);

    if (ClockState == MeClockRunning)
        PauseClock();
    if (!Forward)
    {
        double Back = From - FrameDuration / ME_HNS_PER_SECOND;
        double Reached = SeekPipeline(std::max(Back, 0.0), FALSE);

        EnterCriticalSection(&Lock);
        Position = Reached;
        LeaveCriticalSection(&Lock);
        NotifyAsync(StepGeneration, MF_MEDIA_ENGINE_EVENT_FRAMESTEPCOMPLETED);
        return;
    }

    StopClock();
    if (Frames.empty())
        FillVideo();
    if (!Frames.empty())
    {
        MeFrame Next = Frames.front();

        Frames.pop_front();
        AudioSkipUntil = Next.Time;
        EnterCriticalSection(&Lock);
        Current = Next;
        NewFrame = TRUE;
        NeedsPresent = TRUE;
        FramesRendered++;
        Position = Next.Time / ME_HNS_PER_SECOND;
        LeaveCriticalSection(&Lock);
    }
    NotifyAsync(StepGeneration, MF_MEDIA_ENGINE_EVENT_FRAMESTEPCOMPLETED);
}

/* Ends or loops once every selected stream has been played out */
VOID
MeEngine::CheckEnded(VOID)
{
    ULONG EndGeneration;
    BOOLEAN Looping;
    BOOLEAN Timer;
    BOOLEAN Marker = FALSE;
    LONGLONG Now;
    LONGLONG LastEnd = 0;
    double MarkerAt;

    if (ClockState != MeClockRunning)
        return;
    Now = ClockTime();

    EnterCriticalSection(&Lock);
    EndGeneration = Generation;
    Looping = Loop;
    Timer = TimeUpdateTimer;
    MarkerAt = MarkerTime;
    if (!isnan(MarkerAt) && Now >= static_cast<LONGLONG>(MarkerAt * ME_HNS_PER_SECOND))
    {
        MarkerTime = NAN;
        Marker = TRUE;
    }
    if (Current.Sample.Get() != nullptr)
        LastEnd = Current.Time + Current.Duration;
    LeaveCriticalSection(&Lock);

    if (Marker)
        NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_TIMELINE_MARKER);
    if (Timer && GetTickCount64() - LastTimeUpdate >= ME_TIMEUPDATE_MS)
    {
        LastTimeUpdate = GetTickCount64();
        NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
    }

    if (VideoIndex != MAXDWORD && (!VideoEnd || !Frames.empty() || Now < LastEnd - 10000))
        return;
    if (AudioIndex != MAXDWORD && AudioStream.Get() != nullptr && !AudioDrained)
        return;

    if (Looping)
    {
        EnterCriticalSection(&Lock);
        Seeking = TRUE;
        SeekTarget = 0;
        LeaveCriticalSection(&Lock);
        NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_SEEKING);
        NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
        FinishSeek(EndGeneration, SeekPipeline(0, FALSE));
        return;
    }

    StopClock();
    EnterCriticalSection(&Lock);
    if (EndGeneration == Generation)
    {
        Position = Duration;
        Ended = TRUE;
    }
    LeaveCriticalSection(&Lock);
    NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
    NotifyAsync(EndGeneration, MF_MEDIA_ENGINE_EVENT_ENDED);
}
