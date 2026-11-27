/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Streaming audio renderer on WASAPI shared mode
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <deque>

/* Shared mode buffer the renderer asks the audio engine for */
#define MF_SAR_BUFFER_DURATION      1000000

/* Requests kept outstanding while the renderer runs */
#define MF_SAR_REQUEST_DEPTH        3

/* Silence inserted to line the first sample up with the clock is capped at this */
#define MF_SAR_MAX_LEAD             50000000

/* Playback rates the renderer takes, either way; zero is allowed as well */
#define MF_SAR_SLOWEST_RATE         0.125f
#define MF_SAR_FASTEST_RATE         8.0f

/* Extended type of the event the renderer posts before its first start */
static const GUID MfSarFirstStartEvent = { 0x02e7187d, 0x0087, 0x437e, { 0xa2, 0x7f, 0xcf, 0x5a, 0xdc, 0xcd, 0x31, 0x12 } };

class MfAudioRenderer;

/* The one stream sink; its references go to the renderer */
class MfAudioStream final : public IMFStreamSink, public IMFMediaTypeHandler
{
public:
    explicit
    MfAudioStream(
        _In_ MfAudioRenderer* Owner) : Parent(Owner)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFMediaEventGenerator */
    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    /* IMFStreamSink */
    STDMETHODIMP
    GetMediaSink(
        _Outptr_ IMFMediaSink** Sink) override;

    STDMETHODIMP
    GetIdentifier(
        _Out_ DWORD* Identifier) override;

    STDMETHODIMP
    GetMediaTypeHandler(
        _Outptr_ IMFMediaTypeHandler** Handler) override;

    STDMETHODIMP
    ProcessSample(
        _In_opt_ IMFSample* Sample) override;

    STDMETHODIMP
    PlaceMarker(
        _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
        _In_opt_ const PROPVARIANT* MarkerValue,
        _In_opt_ const PROPVARIANT* ContextValue) override;

    STDMETHODIMP
    Flush(VOID) override;

    /* IMFMediaTypeHandler */
    STDMETHODIMP
    IsMediaTypeSupported(
        _In_ IMFMediaType* Type,
        _Outptr_opt_result_maybenull_ IMFMediaType** Closest) override;

    STDMETHODIMP
    GetMediaTypeCount(
        _Out_ DWORD* Count) override;

    STDMETHODIMP
    GetMediaTypeByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    GetCurrentMediaType(
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* Major) override;

private:
    MfAudioRenderer* Parent;
};

/* The renderer's clock, offered to the presentation clock as a time source */
class MfAudioTimeSource final : public IMFPresentationTimeSource, public IMFClockStateSink
{
public:
    explicit
    MfAudioTimeSource(
        _In_ MfAudioRenderer* Owner) : Parent(Owner)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFClock */
    STDMETHODIMP
    GetClockCharacteristics(
        _Out_ DWORD* Characteristics) override;

    STDMETHODIMP
    GetCorrelatedTime(
        _In_ DWORD Reserved,
        _Out_ LONGLONG* ClockTime,
        _Out_ MFTIME* SystemTime) override;

    STDMETHODIMP
    GetContinuityKey(
        _Out_ DWORD* Key) override;

    STDMETHODIMP
    GetState(
        _In_ DWORD Reserved,
        _Out_ MFCLOCK_STATE* State) override;

    STDMETHODIMP
    GetProperties(
        _Out_ MFCLOCK_PROPERTIES* Properties) override;

    /* IMFPresentationTimeSource */
    STDMETHODIMP
    GetUnderlyingClock(
        _Outptr_ IMFClock** Clock) override;

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG StartOffset) override;

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float Rate) override;

private:
    MfAudioRenderer* Parent;
};

/* Session policy over the audio session control */
class MfAudioPolicy final : public IMFAudioPolicy
{
public:
    explicit
    MfAudioPolicy(
        _In_ IAudioSessionControl* SessionControl) : Control(SessionControl)
    {
        MfModuleLock();
    }

    ~MfAudioPolicy()
    {
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAudioPolicy))
        {
            *Object = static_cast<IMFAudioPolicy*>(this);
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
    SetGroupingParam(
        _In_ REFGUID Class) override
    {
        return Control->SetGroupingParam(&Class, nullptr);
    }

    STDMETHODIMP
    GetGroupingParam(
        _Out_ GUID* Class) override
    {
        return Control->GetGroupingParam(Class);
    }

    STDMETHODIMP
    SetDisplayName(
        _In_ LPCWSTR Name) override
    {
        return Control->SetDisplayName(Name, nullptr);
    }

    STDMETHODIMP
    GetDisplayName(
        _Outptr_ LPWSTR* Name) override
    {
        return Control->GetDisplayName(Name);
    }

    STDMETHODIMP
    SetIconPath(
        _In_ LPCWSTR Path) override
    {
        return Control->SetIconPath(Path, nullptr);
    }

    STDMETHODIMP
    GetIconPath(
        _Outptr_ LPWSTR* Path) override
    {
        return Control->GetIconPath(Path);
    }

private:
    LONG RefCount = 1;
    RxComPtr<IAudioSessionControl> Control;
};

/* What the render thread plays: samples and the markers between them */
struct MfAudioItem
{
    RxComPtr<IMFSample> Sample;
    BOOLEAN IsMarker = FALSE;
    PROPVARIANT Context = {};
};

enum class MfAudioState
{
    Stopped,
    Running,
    Paused,
};

class MfAudioRenderer final :
    public IMFMediaSink,
    public IMFMediaSinkPreroll,
    public IMFClockStateSink,
    public IMFGetService,
    public IMFSimpleAudioVolume,
    public IMFAudioStreamVolume,
    public IMFRateSupport
{
    friend class MfAudioStream;
    friend class MfAudioTimeSource;

public:
    MfAudioRenderer() : Stream(this), TimeSource(this)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfAudioRenderer()
    {
        ReleaseEngine();
        for (MfAudioItem& Item : Queue)
            PropVariantClear(&Item.Context);
        if (MixFormat != nullptr)
            CoTaskMemFree(MixFormat);
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(
        _In_opt_ IMFAttributes* Attributes);

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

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

    /* IMFMediaSink */
    STDMETHODIMP
    GetCharacteristics(
        _Out_ DWORD* Characteristics) override
    {
        if (Characteristics == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Characteristics = MEDIASINK_FIXED_STREAMS | MEDIASINK_CAN_PREROLL;
        return S_OK;
    }

    STDMETHODIMP
    AddStreamSink(
        _In_ DWORD Identifier,
        _In_opt_ IMFMediaType* Type,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        UNREFERENCED_PARAMETER(Identifier);
        UNREFERENCED_PARAMETER(Type);

        if (StreamSink != nullptr)
            *StreamSink = nullptr;
        return IsShutdown ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }

    STDMETHODIMP
    RemoveStreamSink(
        _In_ DWORD Identifier) override
    {
        UNREFERENCED_PARAMETER(Identifier);

        return IsShutdown ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }

    STDMETHODIMP
    GetStreamSinkCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Count = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetStreamSinkByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        if (StreamSink == nullptr)
            return E_POINTER;
        *StreamSink = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Index != 0)
            return MF_E_INVALIDINDEX;
        *StreamSink = &Stream;
        Stream.AddRef();
        return S_OK;
    }

    STDMETHODIMP
    GetStreamSinkById(
        _In_ DWORD Identifier,
        _Outptr_ IMFStreamSink** StreamSink) override
    {
        if (StreamSink == nullptr)
            return E_POINTER;
        *StreamSink = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Identifier != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        *StreamSink = &Stream;
        Stream.AddRef();
        return S_OK;
    }

    STDMETHODIMP
    SetPresentationClock(
        _In_opt_ IMFPresentationClock* NewClock) override;

    STDMETHODIMP
    GetPresentationClock(
        _Outptr_ IMFPresentationClock** CurrentClock) override
    {
        RxMfLock Guard(&Lock);

        if (CurrentClock == nullptr)
            return E_POINTER;
        *CurrentClock = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Clock.Get() == nullptr)
            return MF_E_NO_CLOCK;
        *CurrentClock = Clock.Copy();
        return S_OK;
    }

    STDMETHODIMP
    Shutdown(VOID) override;

    /* IMFMediaSinkPreroll */
    STDMETHODIMP
    NotifyPreroll(
        _In_ MFTIME UpcomingStartTime) override;

    /* IMFClockStateSink */
    STDMETHODIMP
    OnClockStart(
        _In_ MFTIME SystemTime,
        _In_ LONGLONG StartOffset) override;

    STDMETHODIMP
    OnClockStop(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockPause(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockRestart(
        _In_ MFTIME SystemTime) override;

    STDMETHODIMP
    OnClockSetRate(
        _In_ MFTIME SystemTime,
        _In_ float Rate) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    /* IMFRateSupport */
    STDMETHODIMP
    GetSlowestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Speed) override
    {
        UNREFERENCED_PARAMETER(Thin);

        if (Speed == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Speed = Direction == MFRATE_REVERSE ? -MF_SAR_SLOWEST_RATE : MF_SAR_SLOWEST_RATE;
        return S_OK;
    }

    STDMETHODIMP
    GetFastestRate(
        _In_ MFRATE_DIRECTION Direction,
        _In_ BOOL Thin,
        _Out_ float* Speed) override
    {
        UNREFERENCED_PARAMETER(Thin);

        if (Speed == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        *Speed = Direction == MFRATE_REVERSE ? -MF_SAR_FASTEST_RATE : MF_SAR_FASTEST_RATE;
        return S_OK;
    }

    STDMETHODIMP
    IsRateSupported(
        _In_ BOOL Thin,
        _In_ float Speed,
        _Inout_opt_ float* Nearest) override
    {
        float Magnitude = Speed < 0.0f ? -Speed : Speed;
        float Clamped = Magnitude;

        UNREFERENCED_PARAMETER(Thin);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (Magnitude != 0.0f && Magnitude < MF_SAR_SLOWEST_RATE)
            Clamped = MF_SAR_SLOWEST_RATE;
        else if (Magnitude > MF_SAR_FASTEST_RATE)
            Clamped = MF_SAR_FASTEST_RATE;
        if (Nearest != nullptr)
            *Nearest = Speed < 0.0f ? -Clamped : Clamped;
        return Clamped == Magnitude ? S_OK : MF_E_UNSUPPORTED_RATE;
    }

    /* IMFSimpleAudioVolume */
    STDMETHODIMP
    SetMasterVolume(
        _In_ float Level) override;

    STDMETHODIMP
    GetMasterVolume(
        _Out_ float* Level) override;

    STDMETHODIMP
    SetMute(
        _In_ BOOL Mute) override;

    STDMETHODIMP
    GetMute(
        _Out_ BOOL* Mute) override;

    /* IMFAudioStreamVolume */
    STDMETHODIMP
    GetChannelCount(
        _Out_ UINT32* Count) override;

    STDMETHODIMP
    SetChannelVolume(
        _In_ UINT32 Index,
        _In_ const float Level) override;

    STDMETHODIMP
    GetChannelVolume(
        _In_ UINT32 Index,
        _Out_ float* Level) override;

    STDMETHODIMP
    SetAllVolumes(
        _In_ UINT32 Count,
        _In_reads_(Count) const float* Levels) override;

    STDMETHODIMP
    GetAllVolumes(
        _In_ UINT32 Count,
        _Out_writes_(Count) float* Levels) override;

private:
    HRESULT
    CheckType(
        _In_ IMFMediaType* Type);

    HRESULT
    BuildTypes(VOID);

    HRESULT
    StartEngine(
        _In_ IMFMediaType* Type);

    VOID
    ReleaseEngine(VOID);

    static
    DWORD
    WINAPI
    RenderThread(
        _In_ LPVOID Context);

    VOID
    RenderLoop(VOID);

    VOID
    Fill(VOID);

    VOID
    RequestSamples(VOID);

    VOID
    DropQueue(
        _In_ HRESULT MarkerStatus);

    VOID
    QueueStreamEvent(
        _In_ MediaEventType Type,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value)
    {
        if (Events.Get() != nullptr)
            Events->QueueEventParamVar(Type, GUID_NULL, Status, Value);
    }

    /* Presentation time the device has played up to */
    MFTIME
    PlayedTime(
        _Out_opt_ MFTIME* SystemTime);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    BOOLEAN IsShutdown = FALSE;
    MfAudioStream Stream;
    MfAudioTimeSource TimeSource;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFPresentationClock> Clock;

    /* Endpoint and session settings */
    RxComPtr<IMMDevice> Device;
    GUID SessionId = GUID_NULL;
    UINT32 SessionFlags = 0;
    UINT32 Category = AudioCategory_Other;
    BOOLEAN HasCategory = FALSE;
    WAVEFORMATEX* MixFormat = nullptr;
    std::vector<RxComPtr<IMFMediaType>> Types;

    /* The engine, present once a type is set */
    RxComPtr<IMFMediaType> CurrentType;
    RxComPtr<IAudioClient> Client;
    RxComPtr<IAudioRenderClient> RenderClient;
    RxComPtr<IAudioClock> AudioClock;
    RxComPtr<ISimpleAudioVolume> SessionVolume;
    RxComPtr<IAudioStreamVolume> ChannelVolume;
    RxComPtr<IAudioSessionControl> SessionControl;
    UINT32 BufferFrames = 0;
    UINT32 FrameSize = 0;
    UINT32 Rate = 0;
    UINT32 Channels = 0;
    UINT64 DeviceFrequency = 0;
    HANDLE AudioEvent = NULL;
    HANDLE WakeEvent = NULL;
    HANDLE Thread = NULL;
    volatile LONG ExitThread = 0;

    /* Playback */
    MfAudioState State = MfAudioState::Stopped;
    std::deque<MfAudioItem> Queue;
    RxComPtr<IMFMediaBuffer> HeadBuffer;
    DWORD HeadOffset = 0;
    UINT32 Outstanding = 0;
    BOOLEAN Prerolling = FALSE;
    BOOLEAN EndOfSegment = FALSE;
    BOOLEAN FormatInvalid = FALSE;
    BOOLEAN StartedOnce = FALSE;
    BOOLEAN AlignStart = FALSE;
    UINT64 LeadFrames = 0;
    LONGLONG BaseTime = 0;
    UINT64 BasePosition = 0;
    float Volume = 1.0f;
    BOOL Muted = FALSE;
    DWORD ContinuityKey = 0;
};

STDMETHODIMP
MfAudioRenderer::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaSink))
        *Object = static_cast<IMFMediaSink*>(this);
    else if (Riid == __uuidof(IMFMediaSinkPreroll))
        *Object = static_cast<IMFMediaSinkPreroll*>(this);
    else if (Riid == __uuidof(IMFClockStateSink))
        *Object = static_cast<IMFClockStateSink*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFRateSupport))
        *Object = static_cast<IMFRateSupport*>(this);
    else if (Riid == __uuidof(IMFPresentationTimeSource) || Riid == __uuidof(IMFClock))
        return TimeSource.QueryInterface(Riid, Object);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

HRESULT
MfAudioRenderer::Initialize(
    _In_opt_ IMFAttributes* Attributes)
{
    RxComPtr<IMMDeviceEnumerator> Enumerator;
    RxComPtr<IAudioClient> Probe;
    PWSTR EndpointId = nullptr;
    UINT32 Length;
    UINT32 Role = eConsole;
    BOOLEAN HasId = FALSE;
    BOOLEAN HasRole = FALSE;
    HRESULT hr;

    if (Attributes != nullptr)
    {
        HasId = SUCCEEDED(Attributes->GetAllocatedString(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, &EndpointId, &Length));
        HasRole = SUCCEEDED(Attributes->GetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ROLE, &Role));
        Attributes->GetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_FLAGS, &SessionFlags);
        Attributes->GetGUID(MF_AUDIO_RENDERER_ATTRIBUTE_SESSION_ID, &SessionId);
        HasCategory = SUCCEEDED(Attributes->GetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_STREAM_CATEGORY, &Category));
    }

    /* An endpoint is named either by id or by role, not both */
    if (HasId && HasRole)
    {
        CoTaskMemFree(EndpointId);
        return E_INVALIDARG;
    }

    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Enumerator.Put()));
    if (SUCCEEDED(hr) && HasId)
    {
        hr = Enumerator->GetDevice(EndpointId, Device.Put());
        if (FAILED(hr))
            RX_TRACE(L"endpoint %s not found (0x%08lX), using the default", EndpointId, hr);
    }
    CoTaskMemFree(EndpointId);
    if (Enumerator.Get() != nullptr && Device.Get() == nullptr)
        hr = Enumerator->GetDefaultAudioEndpoint(eRender, static_cast<ERole>(Role), Device.Put());
    if (FAILED(hr))
        return hr;

    hr = Device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, Probe.PutVoid());
    if (SUCCEEDED(hr))
        hr = Probe->GetMixFormat(&MixFormat);
    if (SUCCEEDED(hr))
        hr = BuildTypes();
    if (SUCCEEDED(hr))
        hr = MFCreateEventQueue(Events.Put());
    return hr;
}

/* The types Windows' renderer lists for a mix format, partial ones first */
HRESULT
MfAudioRenderer::BuildTypes(VOID)
{
    static const GUID DtsSubtype = { WAVE_FORMAT_DTS, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
    RxComPtr<IMFMediaType> Type;
    UINT32 Mask = 0;
    HRESULT hr;
    int Index;

    if (MixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        Mask = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(MixFormat)->dwChannelMask;

    for (Index = 0; Index < 6; Index++)
    {
        Type.Reset();
        hr = MFCreateMediaType(Type.Put());
        if (FAILED(hr))
            return hr;
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);

        switch (Index)
        {
        case 0:
            Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Dolby_AC3_SPDIF);
            break;
        case 1:
            Type->SetGUID(MF_MT_SUBTYPE, DtsSubtype);
            break;
        case 2:
            Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MixFormat->nSamplesPerSec);
            break;
        case 3:
            Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MixFormat->nSamplesPerSec);
            Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, MixFormat->nChannels);
            Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, Mask);
            break;
        case 4:
            /* One mono float object stream for spatial audio */
            Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float_SpatialObjects);
            Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, FALSE);
            Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, MixFormat->nSamplesPerSec * sizeof(float));
            Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
            Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, sizeof(float));
            Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
            Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
            Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MixFormat->nSamplesPerSec);
            break;
        default:
            Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
            Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                            MixFormat->nSamplesPerSec * MixFormat->nChannels * sizeof(float));
            Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
            Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, MixFormat->nChannels * sizeof(float));
            Type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, Mask);
            Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, MixFormat->nChannels);
            Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MixFormat->nSamplesPerSec);
            break;
        }
        Types.push_back(Type);
    }
    return S_OK;
}

/* Integer and float PCM at the engine's rate and channel count; the engine converts the sample size */
HRESULT
MfAudioRenderer::CheckType(
    _In_ IMFMediaType* Type)
{
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 Bits;

    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio ||
        FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
    {
        return MF_E_INVALIDMEDIATYPE;
    }

    Bits = MFGetAttributeUINT32(Type, MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
    if (Subtype == MFAudioFormat_Float)
    {
        if (Bits != 32)
            return MF_E_INVALIDMEDIATYPE;
    }
    else if (Subtype == MFAudioFormat_PCM)
    {
        if (Bits != 8 && Bits != 16 && Bits != 24 && Bits != 32)
            return MF_E_INVALIDMEDIATYPE;
    }
    else
    {
        return MF_E_INVALIDMEDIATYPE;
    }

    if (MFGetAttributeUINT32(Type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0) != MixFormat->nSamplesPerSec ||
        MFGetAttributeUINT32(Type, MF_MT_AUDIO_NUM_CHANNELS, 0) != MixFormat->nChannels)
    {
        return MF_E_INVALIDMEDIATYPE;
    }
    return S_OK;
}

HRESULT
MfAudioRenderer::StartEngine(
    _In_ IMFMediaType* Type)
{
    RxComPtr<IAudioClient2> Client2;
    WAVEFORMATEX* Format = nullptr;
    AudioClientProperties Properties = {};
    UINT32 FormatSize = 0;
    DWORD StreamFlags;
    HRESULT hr;

    ReleaseEngine();

    hr = MFCreateWaveFormatExFromMFMediaType(Type, &Format, &FormatSize, MFWaveFormatExConvertFlag_Normal);
    if (FAILED(hr))
        return hr;

    hr = Device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, Client.PutVoid());
    if (SUCCEEDED(hr) && HasCategory && SUCCEEDED(Client->QueryInterface(IID_PPV_ARGS(Client2.Put()))))
    {
        Properties.cbSize = sizeof(Properties);
        Properties.eCategory = static_cast<AUDIO_STREAM_CATEGORY>(Category);
        Client2->SetClientProperties(&Properties);
    }

    StreamFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (SessionFlags & MF_AUDIO_RENDERER_ATTRIBUTE_FLAGS_CROSSPROCESS)
        StreamFlags |= AUDCLNT_STREAMFLAGS_CROSSPROCESS;
    if (SessionFlags & MF_AUDIO_RENDERER_ATTRIBUTE_FLAGS_NOPERSIST)
        StreamFlags |= AUDCLNT_STREAMFLAGS_NOPERSIST;

    if (SUCCEEDED(hr))
        hr = Client->Initialize(AUDCLNT_SHAREMODE_SHARED, StreamFlags, MF_SAR_BUFFER_DURATION, 0, Format,
                                SessionId == GUID_NULL ? nullptr : &SessionId);
    if (SUCCEEDED(hr))
        hr = Client->GetBufferSize(&BufferFrames);
    if (SUCCEEDED(hr))
        hr = Client->GetService(IID_PPV_ARGS(RenderClient.Put()));
    if (SUCCEEDED(hr))
        hr = Client->GetService(IID_PPV_ARGS(AudioClock.Put()));
    if (SUCCEEDED(hr))
        hr = AudioClock->GetFrequency(&DeviceFrequency);
    if (SUCCEEDED(hr))
    {
        Client->GetService(IID_PPV_ARGS(SessionVolume.Put()));
        Client->GetService(IID_PPV_ARGS(ChannelVolume.Put()));
        Client->GetService(IID_PPV_ARGS(SessionControl.Put()));
        if (SessionVolume.Get() != nullptr)
        {
            SessionVolume->SetMasterVolume(Volume, nullptr);
            SessionVolume->SetMute(Muted, nullptr);
        }

        FrameSize = Format->nBlockAlign;
        Rate = Format->nSamplesPerSec;
        Channels = Format->nChannels;
        AudioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        WakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (AudioEvent == NULL || WakeEvent == NULL)
            hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (SUCCEEDED(hr))
        hr = Client->SetEventHandle(AudioEvent);
    if (SUCCEEDED(hr))
    {
        ExitThread = 0;
        Thread = CreateThread(nullptr, 0, RenderThread, this, 0, nullptr);
        if (Thread == NULL)
            hr = HRESULT_FROM_WIN32(GetLastError());
    }

    CoTaskMemFree(Format);
    if (FAILED(hr))
    {
        RX_TRACE(L"audio engine did not start (0x%08lX)", hr);
        ReleaseEngine();
    }
    return hr;
}

VOID
MfAudioRenderer::ReleaseEngine(VOID)
{
    if (Thread != NULL)
    {
        InterlockedExchange(&ExitThread, 1);
        SetEvent(WakeEvent);
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
        Thread = NULL;
    }
    if (Client.Get() != nullptr)
        Client->Stop();

    HeadBuffer.Reset();
    HeadOffset = 0;
    SessionControl.Reset();
    ChannelVolume.Reset();
    SessionVolume.Reset();
    AudioClock.Reset();
    RenderClient.Reset();
    Client.Reset();
    if (AudioEvent != NULL)
        CloseHandle(AudioEvent);
    if (WakeEvent != NULL)
        CloseHandle(WakeEvent);
    AudioEvent = NULL;
    WakeEvent = NULL;
    Channels = 0;
}

DWORD
WINAPI
MfAudioRenderer::RenderThread(
    _In_ LPVOID Context)
{
    MfAudioRenderer* Renderer = static_cast<MfAudioRenderer*>(Context);
    DWORD TaskIndex = 0;
    HANDLE Task;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Task = AvSetMmThreadCharacteristicsW(L"Audio", &TaskIndex);
    Renderer->RenderLoop();
    if (Task != NULL)
        AvRevertMmThreadCharacteristics(Task);
    CoUninitialize();
    return 0;
}

VOID
MfAudioRenderer::RenderLoop(VOID)
{
    HANDLE Waits[2] = { AudioEvent, WakeEvent };

    while (InterlockedCompareExchange(&ExitThread, 0, 0) == 0)
    {
        WaitForMultipleObjects(_countof(Waits), Waits, FALSE, 100);

        RxMfLock Guard(&Lock);

        if (State == MfAudioState::Running && RenderClient.Get() != nullptr)
            Fill();
    }
}

/* Writes queued audio into the free part of the device buffer, silence where there is none */
VOID
MfAudioRenderer::Fill(VOID)
{
    UINT32 Padding = 0;
    UINT32 Free;
    UINT32 Written = 0;
    UINT32 Frames;
    BYTE* Target = nullptr;
    BYTE* Source;
    DWORD Length;
    LONGLONG SampleTime;

    if (FAILED(Client->GetCurrentPadding(&Padding)) || Padding >= BufferFrames)
        return;
    Free = BufferFrames - Padding;
    if (FAILED(RenderClient->GetBuffer(Free, &Target)))
        return;

    while (Written < Free)
    {
        if (LeadFrames != 0)
        {
            Frames = (UINT32)std::min<UINT64>(Free - Written, LeadFrames);
            ZeroMemory(Target + (SIZE_T)Written * FrameSize, (SIZE_T)Frames * FrameSize);
            Written += Frames;
            LeadFrames -= Frames;
            continue;
        }

        if (Queue.empty())
            break;

        MfAudioItem& Head = Queue.front();
        if (Head.IsMarker)
        {
            QueueStreamEvent(MEStreamSinkMarker, S_OK, &Head.Context);
            PropVariantClear(&Head.Context);
            Queue.pop_front();
            continue;
        }

        if (HeadBuffer.Get() == nullptr)
        {
            /* The first sample after a start is lined up with the clock */
            if (AlignStart)
            {
                AlignStart = FALSE;
                if (SUCCEEDED(Head.Sample->GetSampleTime(&SampleTime)) && SampleTime > BaseTime)
                {
                    LeadFrames = (UINT64)std::min<LONGLONG>(SampleTime - BaseTime, MF_SAR_MAX_LEAD) * Rate / 10000000;
                    if (LeadFrames != 0)
                        continue;
                }
            }
            if (FAILED(Head.Sample->ConvertToContiguousBuffer(HeadBuffer.Put())))
            {
                Queue.pop_front();
                continue;
            }
            HeadOffset = 0;
        }

        if (FAILED(HeadBuffer->Lock(&Source, nullptr, &Length)))
        {
            HeadBuffer.Reset();
            Queue.pop_front();
            continue;
        }
        Frames = std::min<UINT32>(Free - Written, (Length - std::min<DWORD>(Length, HeadOffset)) / FrameSize);
        memcpy(Target + (SIZE_T)Written * FrameSize, Source + HeadOffset, (SIZE_T)Frames * FrameSize);
        HeadBuffer->Unlock();
        Written += Frames;
        HeadOffset += Frames * FrameSize;

        if (HeadOffset + FrameSize > Length)
        {
            HeadBuffer.Reset();
            HeadOffset = 0;
            Queue.pop_front();
            RequestSamples();
        }
    }

    /* Starved: the rest is silence so the device keeps time */
    if (Written < Free)
        ZeroMemory(Target + (SIZE_T)Written * FrameSize, (SIZE_T)(Free - Written) * FrameSize);
    RenderClient->ReleaseBuffer(Free, 0);
}

/* Tops the outstanding requests up while the stream wants data */
VOID
MfAudioRenderer::RequestSamples(VOID)
{
    SIZE_T Queued = 0;

    if ((State != MfAudioState::Running && !Prerolling) || EndOfSegment)
        return;
    for (const MfAudioItem& Item : Queue)
    {
        if (!Item.IsMarker)
            Queued++;
    }
    while (Outstanding + Queued < MF_SAR_REQUEST_DEPTH)
    {
        Outstanding++;
        QueueStreamEvent(MEStreamSinkRequestSample, S_OK, nullptr);
    }
}

VOID
MfAudioRenderer::DropQueue(
    _In_ HRESULT MarkerStatus)
{
    while (!Queue.empty())
    {
        MfAudioItem& Head = Queue.front();

        if (Head.IsMarker)
        {
            QueueStreamEvent(MEStreamSinkMarker, MarkerStatus, &Head.Context);
            PropVariantClear(&Head.Context);
        }
        Queue.pop_front();
    }
    HeadBuffer.Reset();
    HeadOffset = 0;
    LeadFrames = 0;
}

MFTIME
MfAudioRenderer::PlayedTime(
    _Out_opt_ MFTIME* SystemTime)
{
    UINT64 Position = 0;
    UINT64 Counter = 0;
    LARGE_INTEGER Now;
    LARGE_INTEGER Frequency;

    if (SystemTime != nullptr)
    {
        QueryPerformanceCounter(&Now);
        QueryPerformanceFrequency(&Frequency);
        *SystemTime = (MFTIME)(Now.QuadPart * 10000000.0 / Frequency.QuadPart);
    }

    if (State != MfAudioState::Running || AudioClock.Get() == nullptr || DeviceFrequency == 0 ||
        FAILED(AudioClock->GetPosition(&Position, &Counter)))
    {
        return BaseTime;
    }

    if (SystemTime != nullptr && Counter != 0)
        *SystemTime = (MFTIME)Counter;
    return BaseTime + (LONGLONG)((Position - std::min<UINT64>(Position, BasePosition)) * 10000000.0 / DeviceFrequency);
}

STDMETHODIMP
MfAudioRenderer::SetPresentationClock(
    _In_opt_ IMFPresentationClock* NewClock)
{
    RxMfLock Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (Clock.Get() != nullptr)
        Clock->RemoveClockStateSink(this);
    Clock = RxComPtr<IMFPresentationClock>(NewClock);
    if (Clock.Get() != nullptr)
        Clock->AddClockStateSink(this);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::Shutdown(VOID)
{
    RxComPtr<IMFPresentationClock> OldClock;

    {
        RxMfLock Guard(&Lock);

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        IsShutdown = TRUE;
        OldClock = Clock;
        Clock.Reset();
        State = MfAudioState::Stopped;
        DropQueue(E_ABORT);
        CurrentType.Reset();
        if (Events.Get() != nullptr)
            Events->Shutdown();
    }

    /* The render thread takes the lock, so it is stopped outside it */
    ReleaseEngine();
    if (OldClock.Get() != nullptr)
        OldClock->RemoveClockStateSink(this);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::NotifyPreroll(
    _In_ MFTIME UpcomingStartTime)
{
    RxMfLock Guard(&Lock);

    UNREFERENCED_PARAMETER(UpcomingStartTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Prerolling = TRUE;
    RequestSamples();
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::OnClockStart(
    _In_ MFTIME SystemTime,
    _In_ LONGLONG StartOffset)
{
    RxMfLock Guard(&Lock);

    UNREFERENCED_PARAMETER(SystemTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (StartOffset != PRESENTATION_CURRENT_POSITION)
    {
        /* A start at a new position plays what comes after it; the clock restarts there */
        if (State != MfAudioState::Stopped && Client.Get() != nullptr)
        {
            Client->Stop();
            Client->Reset();
        }
        BaseTime = StartOffset;
        BasePosition = 0;
        AlignStart = TRUE;
        ContinuityKey++;
    }
    else if (State == MfAudioState::Paused)
    {
        BasePosition = 0;
        if (AudioClock.Get() != nullptr)
            AudioClock->GetPosition(&BasePosition, nullptr);
    }

    if (Client.Get() != nullptr && State != MfAudioState::Running)
    {
        if (StartOffset != PRESENTATION_CURRENT_POSITION || State == MfAudioState::Stopped)
            BasePosition = 0;
        Client->Start();
    }

    State = MfAudioState::Running;
    Prerolling = FALSE;
    EndOfSegment = FALSE;

    /* Windows posts an extended event of its own before the first start */
    if (!StartedOnce && Events.Get() != nullptr)
        Events->QueueEventParamVar(MEExtendedType, MfSarFirstStartEvent, S_OK, nullptr);
    StartedOnce = TRUE;
    QueueStreamEvent(MEStreamSinkStarted, S_OK, nullptr);
    RequestSamples();
    if (WakeEvent != NULL)
        SetEvent(WakeEvent);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::OnClockStop(
    _In_ MFTIME SystemTime)
{
    RxMfLock Guard(&Lock);

    UNREFERENCED_PARAMETER(SystemTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (Client.Get() != nullptr)
    {
        Client->Stop();
        Client->Reset();
    }
    State = MfAudioState::Stopped;
    Prerolling = FALSE;
    Outstanding = 0;
    BaseTime = 0;
    BasePosition = 0;
    DropQueue(E_ABORT);
    QueueStreamEvent(MEStreamSinkStopped, S_OK, nullptr);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::OnClockPause(
    _In_ MFTIME SystemTime)
{
    RxMfLock Guard(&Lock);

    UNREFERENCED_PARAMETER(SystemTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (State == MfAudioState::Running)
    {
        BaseTime = PlayedTime(nullptr);
        if (Client.Get() != nullptr)
            Client->Stop();
    }
    State = MfAudioState::Paused;
    QueueStreamEvent(MEStreamSinkPaused, S_OK, nullptr);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::OnClockRestart(
    _In_ MFTIME SystemTime)
{
    return OnClockStart(SystemTime, PRESENTATION_CURRENT_POSITION);
}

STDMETHODIMP
MfAudioRenderer::OnClockSetRate(
    _In_ MFTIME SystemTime,
    _In_ float NewRate)
{
    PROPVARIANT Value;

    UNREFERENCED_PARAMETER(SystemTime);

    if (IsShutdown)
        return MF_E_SHUTDOWN;

    RxMfLock Guard(&Lock);

    PropVariantInit(&Value);
    Value.vt = VT_R4;
    Value.fltVal = NewRate;
    QueueStreamEvent(MEStreamSinkRateChanged, S_OK, &Value);

    /* Off normal speed the type is asked for again and what is queued goes */
    if (NewRate != 1.0f && CurrentType.Get() != nullptr)
    {
        if (Events.Get() != nullptr)
            Events->QueueEventParamVar(MEExtendedType, MfSarFirstStartEvent, S_OK, nullptr);
        QueueStreamEvent(MEStreamSinkFormatInvalidated, S_OK, nullptr);
        FormatInvalid = TRUE;
        DropQueue(S_OK);
        Outstanding = 0;
        RequestSamples();
    }
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxMfLock Guard(&Lock);
    MfAudioPolicy* Policy;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (Service == MR_POLICY_VOLUME_SERVICE)
    {
        if (Riid != __uuidof(IMFSimpleAudioVolume) && Riid != __uuidof(IUnknown))
            return E_NOINTERFACE;
        *Object = static_cast<IMFSimpleAudioVolume*>(this);
        AddRef();
        return S_OK;
    }
    if (Service == MR_STREAM_VOLUME_SERVICE)
    {
        if (Riid != __uuidof(IMFAudioStreamVolume) && Riid != __uuidof(IUnknown))
            return E_NOINTERFACE;
        *Object = static_cast<IMFAudioStreamVolume*>(this);
        AddRef();
        return S_OK;
    }
    if (Service == MR_AUDIO_POLICY_SERVICE)
    {
        if (SessionControl.Get() == nullptr)
            return MF_E_NOT_INITIALIZED;
        Policy = new (std::nothrow) MfAudioPolicy(SessionControl.Get());
        if (Policy == nullptr)
            return E_OUTOFMEMORY;
        hr = Policy->QueryInterface(Riid, Object);
        Policy->Release();
        return hr;
    }
    return MF_E_UNSUPPORTED_SERVICE;
}

STDMETHODIMP
MfAudioRenderer::SetMasterVolume(
    _In_ float Level)
{
    RxMfLock Guard(&Lock);

    if (Level < 0.0f || Level > 1.0f)
        return E_INVALIDARG;
    Volume = Level;
    if (SessionVolume.Get() != nullptr)
        return SessionVolume->SetMasterVolume(Level, nullptr);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::GetMasterVolume(
    _Out_ float* Level)
{
    RxMfLock Guard(&Lock);

    if (Level == nullptr)
        return E_POINTER;
    if (SessionVolume.Get() != nullptr)
        return SessionVolume->GetMasterVolume(Level);
    *Level = Volume;
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::SetMute(
    _In_ BOOL Mute)
{
    RxMfLock Guard(&Lock);

    Muted = Mute;
    if (SessionVolume.Get() != nullptr)
        return SessionVolume->SetMute(Mute, nullptr);
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::GetMute(
    _Out_ BOOL* Mute)
{
    RxMfLock Guard(&Lock);

    if (Mute == nullptr)
        return E_POINTER;
    if (SessionVolume.Get() != nullptr)
        return SessionVolume->GetMute(Mute);
    *Mute = Muted;
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::GetChannelCount(
    _Out_ UINT32* Count)
{
    RxMfLock Guard(&Lock);

    if (Count == nullptr)
        return E_POINTER;
    *Count = ChannelVolume.Get() != nullptr ? Channels : 0;
    return S_OK;
}

STDMETHODIMP
MfAudioRenderer::SetChannelVolume(
    _In_ UINT32 Index,
    _In_ const float Level)
{
    RxMfLock Guard(&Lock);

    if (ChannelVolume.Get() == nullptr || Index >= Channels || Level < 0.0f || Level > 1.0f)
        return E_INVALIDARG;
    return ChannelVolume->SetChannelVolume(Index, Level);
}

STDMETHODIMP
MfAudioRenderer::GetChannelVolume(
    _In_ UINT32 Index,
    _Out_ float* Level)
{
    RxMfLock Guard(&Lock);

    if (Level == nullptr)
        return E_POINTER;
    *Level = 0.0f;
    if (ChannelVolume.Get() == nullptr || Index >= Channels)
        return E_INVALIDARG;
    return ChannelVolume->GetChannelVolume(Index, Level);
}

STDMETHODIMP
MfAudioRenderer::SetAllVolumes(
    _In_ UINT32 Count,
    _In_reads_(Count) const float* Levels)
{
    RxMfLock Guard(&Lock);
    UINT32 Index;

    if (Levels == nullptr)
        return E_POINTER;
    if (ChannelVolume.Get() == nullptr || Count != Channels)
        return E_INVALIDARG;
    for (Index = 0; Index < Count; Index++)
    {
        if (Levels[Index] < 0.0f || Levels[Index] > 1.0f)
            return E_INVALIDARG;
    }
    return ChannelVolume->SetAllVolumes(Count, Levels);
}

STDMETHODIMP
MfAudioRenderer::GetAllVolumes(
    _In_ UINT32 Count,
    _Out_writes_(Count) float* Levels)
{
    RxMfLock Guard(&Lock);

    if (Levels == nullptr)
        return E_POINTER;
    if (ChannelVolume.Get() == nullptr || Count != Channels)
        return E_INVALIDARG;
    return ChannelVolume->GetAllVolumes(Count, Levels);
}

/* Stream sink */

STDMETHODIMP
MfAudioStream::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFStreamSink) || Riid == __uuidof(IMFMediaEventGenerator))
        *Object = static_cast<IMFStreamSink*>(this);
    else if (Riid == __uuidof(IMFMediaTypeHandler))
        *Object = static_cast<IMFMediaTypeHandler*>(this);
    else if (Riid == __uuidof(IMFGetService))
        return Parent->QueryInterface(Riid, Object);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
MfAudioStream::AddRef(VOID)
{
    return Parent->AddRef();
}

STDMETHODIMP_(ULONG)
MfAudioStream::Release(VOID)
{
    return Parent->Release();
}

STDMETHODIMP
MfAudioStream::GetEvent(
    _In_ DWORD Flags,
    _Outptr_ IMFMediaEvent** Event)
{
    RxComPtr<IMFMediaEventQueue> Events;

    {
        RxMfLock Guard(&Parent->Lock);

        if (Parent->IsShutdown)
            return MF_E_SHUTDOWN;
        Events = Parent->Events;
    }
    return Events->GetEvent(Flags, Event);
}

STDMETHODIMP
MfAudioStream::BeginGetEvent(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    RxMfLock Guard(&Parent->Lock);

    if (Parent->IsShutdown)
        return MF_E_SHUTDOWN;
    return Parent->Events->BeginGetEvent(Callback, State);
}

STDMETHODIMP
MfAudioStream::EndGetEvent(
    _In_ IMFAsyncResult* Result,
    _Outptr_ IMFMediaEvent** Event)
{
    RxMfLock Guard(&Parent->Lock);

    if (Parent->IsShutdown)
        return MF_E_SHUTDOWN;
    return Parent->Events->EndGetEvent(Result, Event);
}

STDMETHODIMP
MfAudioStream::QueueEvent(
    _In_ MediaEventType Type,
    _In_ REFGUID ExtendedType,
    _In_ HRESULT Status,
    _In_opt_ const PROPVARIANT* Value)
{
    RxMfLock Guard(&Parent->Lock);

    if (Parent->IsShutdown)
        return MF_E_SHUTDOWN;
    return Parent->Events->QueueEventParamVar(Type, ExtendedType, Status, Value);
}

STDMETHODIMP
MfAudioStream::GetMediaSink(
    _Outptr_ IMFMediaSink** Sink)
{
    if (Sink == nullptr)
        return E_POINTER;
    *Sink = nullptr;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Sink = static_cast<IMFMediaSink*>(Parent);
    Parent->AddRef();
    return S_OK;
}

STDMETHODIMP
MfAudioStream::GetIdentifier(
    _Out_ DWORD* Identifier)
{
    if (Identifier == nullptr)
        return E_POINTER;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Identifier = 0;
    return S_OK;
}

STDMETHODIMP
MfAudioStream::GetMediaTypeHandler(
    _Outptr_ IMFMediaTypeHandler** Handler)
{
    if (Handler == nullptr)
        return E_POINTER;
    *Handler = nullptr;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Handler = static_cast<IMFMediaTypeHandler*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP
MfAudioStream::ProcessSample(
    _In_opt_ IMFSample* Sample)
{
    RxMfLock Guard(&Parent->Lock);
    MfAudioItem Item;

    if (Sample == nullptr)
        return E_POINTER;

    /* Windows takes samples after shutdown and drops them */
    if (Parent->IsShutdown)
        return S_OK;

    if (Parent->Outstanding != 0)
        Parent->Outstanding--;
    if (Parent->FormatInvalid)
    {
        Parent->RequestSamples();
        return S_OK;
    }

    Item.Sample = RxComPtr<IMFSample>(Sample);
    Parent->Queue.push_back(Item);

    /* A preroll is done once the request depth is covered */
    if (Parent->Prerolling && Parent->Outstanding == 0)
    {
        Parent->Prerolling = FALSE;
        Parent->QueueStreamEvent(MEStreamSinkPrerolled, S_OK, nullptr);
    }
    if (Parent->WakeEvent != NULL)
        SetEvent(Parent->WakeEvent);
    return S_OK;
}

STDMETHODIMP
MfAudioStream::PlaceMarker(
    _In_ MFSTREAMSINK_MARKER_TYPE MarkerType,
    _In_opt_ const PROPVARIANT* MarkerValue,
    _In_opt_ const PROPVARIANT* ContextValue)
{
    RxMfLock Guard(&Parent->Lock);
    MfAudioItem Item;

    UNREFERENCED_PARAMETER(MarkerValue);

    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;

    Item.IsMarker = TRUE;
    if (ContextValue != nullptr)
        PropVariantCopy(&Item.Context, ContextValue);

    /* With nothing ahead of it, or nothing playing, a marker is reached right away */
    if (Parent->Queue.empty() &&
        (Parent->State != MfAudioState::Running || Parent->Client.Get() == nullptr || Parent->FormatInvalid))
    {
        Parent->QueueStreamEvent(MEStreamSinkMarker, S_OK, &Item.Context);
        PropVariantClear(&Item.Context);
        return S_OK;
    }

    /* The end of a segment means no more requests until the next start */
    if (MarkerType == MFSTREAMSINK_MARKER_ENDOFSEGMENT)
    {
        Parent->Prerolling = FALSE;
        Parent->EndOfSegment = TRUE;
    }
    Parent->Queue.push_back(Item);
    if (Parent->WakeEvent != NULL)
        SetEvent(Parent->WakeEvent);
    return S_OK;
}

STDMETHODIMP
MfAudioStream::Flush(VOID)
{
    RxMfLock Guard(&Parent->Lock);

    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    if (Parent->FormatInvalid)
        return MF_E_UNEXPECTED;

    /* Flushed markers still report success */
    Parent->DropQueue(S_OK);
    Parent->Outstanding = 0;
    return S_OK;
}

STDMETHODIMP
MfAudioStream::IsMediaTypeSupported(
    _In_ IMFMediaType* Type,
    _Outptr_opt_result_maybenull_ IMFMediaType** Closest)
{
    RxMfLock Guard(&Parent->Lock);

    if (Closest != nullptr)
        *Closest = nullptr;
    if (Type == nullptr)
        return E_POINTER;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;

    /* Once the engine runs on a type the client is initialized and takes no other */
    if (Parent->CurrentType.Get() != nullptr && !Parent->FormatInvalid)
        return AUDCLNT_E_ALREADY_INITIALIZED;
    return Parent->CheckType(Type);
}

STDMETHODIMP
MfAudioStream::GetMediaTypeCount(
    _Out_ DWORD* Count)
{
    if (Count == nullptr)
        return E_POINTER;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Count = (DWORD)Parent->Types.size();
    return S_OK;
}

STDMETHODIMP
MfAudioStream::GetMediaTypeByIndex(
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    if (Index >= Parent->Types.size())
        return MF_E_NO_MORE_TYPES;
    *Type = Parent->Types[Index].Copy();
    return S_OK;
}

STDMETHODIMP
MfAudioStream::SetCurrentMediaType(
    _In_ IMFMediaType* Type)
{
    RxComPtr<IMFMediaType> Copy;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    {
        RxMfLock Guard(&Parent->Lock);

        if (Parent->IsShutdown)
            return MF_E_STREAMSINK_REMOVED;
        hr = Parent->CheckType(Type);
        if (FAILED(hr))
            return hr;
        hr = MFCreateMediaType(Copy.Put());
        if (SUCCEEDED(hr))
            hr = Type->CopyAllItems(Copy.Get());
        if (FAILED(hr))
            return hr;
        Parent->CurrentType.Reset();
    }

    /* Building the engine stops the old render thread, which takes the lock */
    hr = Parent->StartEngine(Copy.Get());

    RxMfLock Guard(&Parent->Lock);

    if (SUCCEEDED(hr))
    {
        Parent->CurrentType = Copy;
        Parent->FormatInvalid = FALSE;
        if (Parent->State == MfAudioState::Running)
            Parent->Client->Start();
    }
    return hr;
}

STDMETHODIMP
MfAudioStream::GetCurrentMediaType(
    _Outptr_ IMFMediaType** Type)
{
    RxMfLock Guard(&Parent->Lock);

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    if (Parent->CurrentType.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    return MFCreateMediaType(Type) == S_OK ? Parent->CurrentType->CopyAllItems(*Type) : E_OUTOFMEMORY;
}

STDMETHODIMP
MfAudioStream::GetMajorType(
    _Out_ GUID* Major)
{
    if (Major == nullptr)
        return E_POINTER;
    if (Parent->IsShutdown)
        return MF_E_STREAMSINK_REMOVED;
    *Major = MFMediaType_Audio;
    return S_OK;
}

/* Time source */

STDMETHODIMP
MfAudioTimeSource::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFPresentationTimeSource) || Riid == __uuidof(IMFClock))
        *Object = static_cast<IMFPresentationTimeSource*>(this);
    else if (Riid == __uuidof(IMFClockStateSink))
        *Object = static_cast<IMFClockStateSink*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
MfAudioTimeSource::AddRef(VOID)
{
    return Parent->AddRef();
}

STDMETHODIMP_(ULONG)
MfAudioTimeSource::Release(VOID)
{
    return Parent->Release();
}

STDMETHODIMP
MfAudioTimeSource::GetClockCharacteristics(
    _Out_ DWORD* Characteristics)
{
    if (Characteristics == nullptr)
        return E_POINTER;
    *Characteristics = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ;
    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::GetCorrelatedTime(
    _In_ DWORD Reserved,
    _Out_ LONGLONG* ClockTime,
    _Out_ MFTIME* SystemTime)
{
    RxMfLock Guard(&Parent->Lock);

    UNREFERENCED_PARAMETER(Reserved);

    if (ClockTime == nullptr || SystemTime == nullptr)
        return E_POINTER;
    if (Parent->IsShutdown)
        return MF_E_SHUTDOWN;
    *ClockTime = Parent->PlayedTime(SystemTime);
    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::GetContinuityKey(
    _Out_ DWORD* Key)
{
    if (Key == nullptr)
        return E_POINTER;
    *Key = Parent->ContinuityKey;
    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::GetState(
    _In_ DWORD Reserved,
    _Out_ MFCLOCK_STATE* State)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (State == nullptr)
        return E_POINTER;
    switch (Parent->State)
    {
    case MfAudioState::Running:
        *State = MFCLOCK_STATE_RUNNING;
        break;
    case MfAudioState::Paused:
        *State = MFCLOCK_STATE_PAUSED;
        break;
    default:
        *State = MFCLOCK_STATE_STOPPED;
        break;
    }
    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::GetProperties(
    _Out_ MFCLOCK_PROPERTIES* Properties)
{
    if (Properties == nullptr)
        return E_POINTER;
    ZeroMemory(Properties, sizeof(*Properties));
    Properties->qwClockFrequency = MFCLOCK_FREQUENCY_HNS;
    Properties->dwClockTolerance = MFCLOCK_TOLERANCE_UNKNOWN;
    Properties->dwClockJitter = 1;
    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::GetUnderlyingClock(
    _Outptr_ IMFClock** Clock)
{
    if (Clock == nullptr)
        return E_POINTER;
    *Clock = nullptr;
    return MF_E_NO_CLOCK;
}

/* The renderer starts and stops through its state sink; the time source only follows */
STDMETHODIMP
MfAudioTimeSource::OnClockStart(
    _In_ MFTIME SystemTime,
    _In_ LONGLONG StartOffset)
{
    UNREFERENCED_PARAMETER(SystemTime);
    UNREFERENCED_PARAMETER(StartOffset);

    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::OnClockStop(
    _In_ MFTIME SystemTime)
{
    UNREFERENCED_PARAMETER(SystemTime);

    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::OnClockPause(
    _In_ MFTIME SystemTime)
{
    UNREFERENCED_PARAMETER(SystemTime);

    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::OnClockRestart(
    _In_ MFTIME SystemTime)
{
    UNREFERENCED_PARAMETER(SystemTime);

    return S_OK;
}

STDMETHODIMP
MfAudioTimeSource::OnClockSetRate(
    _In_ MFTIME SystemTime,
    _In_ float Rate)
{
    UNREFERENCED_PARAMETER(SystemTime);
    UNREFERENCED_PARAMETER(Rate);

    return S_OK;
}

HRESULT
MfCreateAudioRendererSink(
    _In_opt_ IMFAttributes* Attributes,
    _COM_Outptr_ IMFMediaSink** Sink)
{
    MfAudioRenderer* Renderer;
    HRESULT hr;

    *Sink = nullptr;

    Renderer = new (std::nothrow) MfAudioRenderer;
    if (Renderer == nullptr)
        return E_OUTOFMEMORY;
    hr = Renderer->Initialize(Attributes);
    if (FAILED(hr))
    {
        Renderer->Shutdown();
        Renderer->Release();
        return hr;
    }
    *Sink = Renderer;
    return S_OK;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAudioRenderer(
    _In_opt_ IMFAttributes* Attributes,
    _Outptr_ IMFMediaSink** Sink)
{
    if (Sink == nullptr)
        return E_POINTER;
    return MfCreateAudioRendererSink(Attributes, Sink);
}

/* Creates the renderer from its own attributes the first time it is activated */
class MfAudioRendererActivate final : public RxMfAttributes<IMFActivate>
{
public:
    MfAudioRendererActivate()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfAudioRendererActivate()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return InitializeAttributes(1);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAttributes) || Riid == __uuidof(IMFActivate))
        {
            *Object = static_cast<IMFActivate*>(this);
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
    ActivateObject(
        _In_ REFIID Riid,
        _Outptr_ void** Object) override
    {
        RxMfLock Guard(&Lock);
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (Sink.Get() == nullptr)
        {
            hr = MfCreateAudioRendererSink(Attributes.Get(), Sink.Put());
            if (FAILED(hr))
                return hr;
        }
        return Sink->QueryInterface(Riid, Object);
    }

    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        if (Sink.Get() != nullptr)
            Sink->Shutdown();
        Sink.Reset();
        return S_OK;
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        Sink.Reset();
        return S_OK;
    }

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFMediaSink> Sink;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAudioRendererActivate(
    _Outptr_ IMFActivate** Activate)
{
    MfAudioRendererActivate* Created;
    HRESULT hr;

    if (Activate == nullptr)
        return E_POINTER;
    *Activate = nullptr;

    Created = new (std::nothrow) MfAudioRendererActivate;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Activate = Created;
    return S_OK;
}
