/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IMFMediaEngine and IMFMediaEngineEx: the HTML5 media element state machine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

#include <math.h>

/* Takes the engine lock for the rest of the scope */
class MeLockGuard
{
public:
    explicit
    MeLockGuard(
        _In_ CRITICAL_SECTION* Section) : Section(Section)
    {
        EnterCriticalSection(Section);
    }

    ~MeLockGuard()
    {
        LeaveCriticalSection(Section);
    }

private:
    CRITICAL_SECTION* Section;
};

MeEngine::MeEngine()
{
    InitializeCriticalSection(&Lock);
    InitializeCriticalSection(&OutputLock);
    Duration = NAN;
    MarkerTime = NAN;
    MeModuleLock();
}

MeEngine::~MeEngine()
{
    Shutdown();
    if (Worker != nullptr)
        CloseHandle(Worker);
    if (Wake != nullptr)
        CloseHandle(Wake);
    SysFreeString(SourceUrl);
    CoTaskMemFree(EndpointId);
    DeleteCriticalSection(&OutputLock);
    DeleteCriticalSection(&Lock);
    MeModuleUnlock();
}

HRESULT
MeEngine::Initialize(
    _In_ DWORD Flags,
    _In_ IMFAttributes* Attributes)
{
    UINT64 WindowValue = 0;
    UINT32 Value = 0;
    HRESULT hr;

    CreateFlags = Flags;
    hr = Attributes->GetUnknown(MF_MEDIA_ENGINE_CALLBACK, IID_PPV_ARGS(Callback.Put()));
    if (FAILED(hr))
        return hr;

    Attributes->GetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, IID_PPV_ARGS(Manager.Put()));
    Attributes->GetUnknown(MF_MEDIA_ENGINE_EXTENSION, IID_PPV_ARGS(Extension.Put()));
    Attributes->GetUnknown(MF_MEDIA_ENGINE_PLAYBACK_VISUAL, IID_PPV_ARGS(Visual.Put()));
    if (SUCCEEDED(Attributes->GetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, &WindowValue)))
        Window = reinterpret_cast<HWND>(WindowValue);
    if (SUCCEEDED(Attributes->GetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, &Value)))
        OutputFormat = static_cast<DXGI_FORMAT>(Value);
    if (SUCCEEDED(Attributes->GetUINT32(MF_MEDIA_ENGINE_AUDIO_CATEGORY, &Value)))
        AudioCategory = Value;
    if (SUCCEEDED(Attributes->GetUINT32(MF_MEDIA_ENGINE_AUDIO_ENDPOINT_ROLE, &Value)))
        AudioRole = Value;
    if (Flags & MF_MEDIA_ENGINE_FORCEMUTE)
        Muted = TRUE;
    if (Flags & MF_MEDIA_ENGINE_REAL_TIME_MODE)
        RealTime = TRUE;

    Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (Wake == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    Worker = CreateThread(nullptr, 0, WorkerThread, this, 0, &WorkerId);
    if (Worker == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == __uuidof(IMFMediaEngine) || Riid == __uuidof(IMFMediaEngineEx))
        *Object = static_cast<IMFMediaEngineEx*>(this);
    else if (Riid == __uuidof(IMFMediaEngineAudioEndpointId))
        *Object = static_cast<IMFMediaEngineAudioEndpointId*>(this);
    else if (Riid == __uuidof(IMFMediaEngineProtectedContent))
        *Object = static_cast<IMFMediaEngineProtectedContent*>(this);
    else if (Riid == __uuidof(IMFMediaEngineSupportsSourceTransfer))
        *Object = static_cast<IMFMediaEngineSupportsSourceTransfer*>(this);
    else if (Riid == __uuidof(IMFMediaEngineTransferSource))
        *Object = static_cast<IMFMediaEngineTransferSource*>(this);
    else if (Riid == __uuidof(IMFMediaEngineOPMInfo))
        *Object = static_cast<IMFMediaEngineOPMInfo*>(this);
    else if (Riid == __uuidof(IMFMediaEngineWebSupport))
        *Object = static_cast<IMFMediaEngineWebSupport*>(this);
    else if (Riid == __uuidof(IMFMediaEngineEME))
        *Object = static_cast<IMFMediaEngineEME*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
MeEngine::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
MeEngine::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

/* Calls the application on this thread, with the lock held so the state it reads stays put */
VOID
MeEngine::Notify(
    _In_ DWORD Event,
    _In_ DWORD_PTR Param1,
    _In_ DWORD Param2)
{
    if (Callback.Get() != nullptr && !IsShutdown)
        Callback->EventNotify(Event, Param1, Param2);
}

/* Calls the application from the worker unless a later load has purged the events of this one */
BOOLEAN
MeEngine::NotifyAsync(
    _In_ ULONG EventGeneration,
    _In_ DWORD Event,
    _In_ DWORD_PTR Param1,
    _In_ DWORD Param2)
{
    RxComPtr<IMFMediaEngineNotify> Target;

    EnterCriticalSection(&Lock);
    if (EventGeneration == Generation && !IsShutdown)
        Target = Callback;
    LeaveCriticalSection(&Lock);
    if (Target.Get() == nullptr)
        return FALSE;
    Target->EventNotify(Event, Param1, Param2);
    return TRUE;
}

VOID
MeEngine::Queue(
    _In_ MeCommandKind Kind,
    _In_ double Time,
    _In_ BOOLEAN Flag)
{
    MeCommand Command = { Kind, Generation, Time, Flag };

    Commands.push_back(Command);
    SetEvent(Wake);
}

double
MeEngine::CurrentPositionLocked(VOID)
{
    LONGLONG Time;
    double Seconds;

    if (Seeking)
        return SeekTarget;
    if (ClockState != MeClockRunning || Clock.Get() == nullptr || FAILED(Clock->GetTime(&Time)))
        return Position;
    Seconds = Time / ME_HNS_PER_SECOND;
    if (!isnan(Duration) && Seconds > Duration)
        Seconds = Duration;
    return Seconds < 0 ? 0 : Seconds;
}

VOID
MeEngine::ApplyVolumeLocked(VOID)
{
    float Levels[8];
    UINT32 Channels = 0;
    float Level = Muted ? 0.0f : static_cast<float>(Volume);
    UINT32 Index;

    if (StreamVolume.Get() == nullptr || FAILED(StreamVolume->GetChannelCount(&Channels)) || Channels == 0)
        return;
    Channels = std::min<UINT32>(Channels, _countof(Levels));
    for (Index = 0; Index < Channels; Index++)
        Levels[Index] = Level;
    if (Channels >= 2)
    {
        if (Balance > 0)
            Levels[0] = Level * static_cast<float>(1.0 - Balance);
        else if (Balance < 0)
            Levels[1] = Level * static_cast<float>(1.0 + Balance);
    }
    StreamVolume->SetAllVolumes(Channels, Levels);
}

/* The part of resource selection that runs before the caller returns */
VOID
MeEngine::SelectResource(
    _In_ BOOLEAN Purge)
{
    if (Purge)
        Notify(MF_MEDIA_ENGINE_EVENT_PURGEQUEUEDEVENTS);
    NetworkState = MF_MEDIA_ENGINE_NETWORK_NO_SOURCE;
    SelectionPending = TRUE;
}

/* What the HTML5 algorithms defer to the next stable state, run as the API call finishes */
VOID
MeEngine::AwaitStableState(VOID)
{
    if (!SelectionPending)
        return;
    SelectionPending = FALSE;
    if (SourceUrl == nullptr && SourceStream.Get() == nullptr)
    {
        NetworkState = MF_MEDIA_ENGINE_NETWORK_EMPTY;
        return;
    }
    Queue(MeCommandLoad);
}

VOID
MeEngine::RunLoadAlgorithm(VOID)
{
    Generation++;
    Commands.clear();
    Queue(MeCommandUnload);
    Notify(MF_MEDIA_ENGINE_EVENT_PURGEQUEUEDEVENTS);

    if (NetworkState == MF_MEDIA_ENGINE_NETWORK_LOADING || NetworkState == MF_MEDIA_ENGINE_NETWORK_IDLE)
        Notify(MF_MEDIA_ENGINE_EVENT_ABORT);

    if (NetworkState != MF_MEDIA_ENGINE_NETWORK_EMPTY)
    {
        BOOLEAN Moved = !Paused || CurrentPositionLocked() != 0;

        ReadyState = MF_MEDIA_ENGINE_READY_HAVE_NOTHING;
        Paused = TRUE;
        Seeking = FALSE;
        Ended = FALSE;
        HasPendingSeek = FALSE;
        PlayingOwed = FALSE;
        PlayingWaitsForTick = FALSE;
        RateSeek = FALSE;
        Position = 0;
        Duration = NAN;
        Loaded = FALSE;
        VideoPresent = FALSE;
        AudioPresent = FALSE;
        Characteristics = 0;
        Current = MeFrame();
        NewFrame = FALSE;
        NeedsPresent = FALSE;
        Descriptor.Reset();
        SourceRates.Reset();
        AudioRates.Reset();
        StreamVolume.Reset();
        Played.clear();
        Selection.clear();
        StreamOrder.clear();
        if (Moved)
            Notify(MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
        NetworkState = MF_MEDIA_ENGINE_NETWORK_EMPTY;
        Notify(MF_MEDIA_ENGINE_EVENT_EMPTIED);
    }

    Rate = DefaultRate;
    Error.Reset();
    SelectResource(FALSE);
}

HRESULT
MeEngine::SetSourceCommon(
    _In_opt_ PCWSTR Url,
    _In_opt_ IMFByteStream* Stream)
{
    BSTR Copy = nullptr;
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Url != nullptr)
    {
        Copy = SysAllocString(Url);
        if (Copy == nullptr)
            return E_OUTOFMEMORY;
    }
    SysFreeString(SourceUrl);
    SourceUrl = Copy;
    SourceStream = Stream;
    RunLoadAlgorithm();
    AwaitStableState();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetError(
    _Outptr_ IMFMediaError** ErrorOut)
{
    MeLockGuard Guard(&Lock);

    if (ErrorOut == nullptr)
        return E_POINTER;
    *ErrorOut = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *ErrorOut = Error.Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetErrorCode(
    _In_ MF_MEDIA_ENGINE_ERR Code)
{
    MeLockGuard Guard(&Lock);
    HRESULT hr;

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (static_cast<UINT>(Code) > MF_MEDIA_ENGINE_ERR_ENCRYPTED)
        return E_INVALIDARG;
    if (Code == MF_MEDIA_ENGINE_ERR_NOERROR)
    {
        Error.Reset();
        return S_OK;
    }
    hr = MeCreateError(static_cast<USHORT>(Code), S_OK, Error.Put());
    if (SUCCEEDED(hr))
        Notify(MF_MEDIA_ENGINE_EVENT_ERROR, Code, S_OK);
    return hr;
}

/* Picks the first source element whose type the engine can play, the way a video element walks its children */
HRESULT
STDMETHODCALLTYPE
MeEngine::SetSourceElements(
    _In_ IMFMediaEngineSrcElements* Elements)
{
    DWORD Count;
    DWORD Index;

    if (Elements == nullptr)
        return E_POINTER;
    Count = Elements->GetLength();
    for (Index = 0; Index < Count; Index++)
    {
        BSTR Url = nullptr;
        BSTR Type = nullptr;
        BOOLEAN Usable;
        HRESULT hr;

        if (FAILED(Elements->GetURL(Index, &Url)) || Url == nullptr)
            continue;
        Elements->GetType(Index, &Type);
        Usable = Type == nullptr || SysStringLen(Type) == 0 || MeCanPlayType(Type) != MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
        SysFreeString(Type);
        if (Usable)
        {
            hr = SetSourceCommon(Url, nullptr);
            SysFreeString(Url);
            return hr;
        }
        SysFreeString(Url);
    }
    return SetSourceCommon(nullptr, nullptr);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetSource(
    _In_ BSTR Url)
{
    return SetSourceCommon(Url, nullptr);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetSourceFromByteStream(
    _In_ IMFByteStream* Stream,
    _In_ BSTR Url)
{
    if (Stream == nullptr)
        return E_POINTER;
    return SetSourceCommon(Url != nullptr ? Url : L"", Stream);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetCurrentSource(
    _Out_ BSTR* Url)
{
    MeLockGuard Guard(&Lock);

    if (Url == nullptr)
        return E_POINTER;
    *Url = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (SourceUrl == nullptr)
        return S_OK;
    *Url = SysAllocString(SourceUrl);
    return *Url != nullptr ? S_OK : E_OUTOFMEMORY;
}

USHORT
STDMETHODCALLTYPE
MeEngine::GetNetworkState(VOID)
{
    MeLockGuard Guard(&Lock);

    return NetworkState;
}

MF_MEDIA_ENGINE_PRELOAD
STDMETHODCALLTYPE
MeEngine::GetPreload(VOID)
{
    MeLockGuard Guard(&Lock);

    return Preload;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetPreload(
    _In_ MF_MEDIA_ENGINE_PRELOAD NewPreload)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Preload = NewPreload;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetBuffered(
    _Outptr_ IMFMediaTimeRange** Buffered)
{
    std::vector<MeInterval> Ranges;
    MeLockGuard Guard(&Lock);

    if (Buffered == nullptr)
        return E_POINTER;
    *Buffered = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Loaded && !isnan(Duration))
        MeAddInterval(Ranges, 0, Duration);
    return MeRangesToObject(Ranges, Buffered);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::Load(VOID)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    RunLoadAlgorithm();
    AwaitStableState();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::CanPlayType(
    _In_ BSTR Type,
    _Out_ MF_MEDIA_ENGINE_CANPLAY* Answer)
{
    if (Answer == nullptr)
        return E_POINTER;
    *Answer = MeCanPlayType(Type);
    return S_OK;
}

USHORT
STDMETHODCALLTYPE
MeEngine::GetReadyState(VOID)
{
    MeLockGuard Guard(&Lock);

    return ReadyState;
}

BOOL
STDMETHODCALLTYPE
MeEngine::IsSeeking(VOID)
{
    MeLockGuard Guard(&Lock);

    return Seeking;
}

double
STDMETHODCALLTYPE
MeEngine::GetCurrentTime(VOID)
{
    MeLockGuard Guard(&Lock);

    return CurrentPositionLocked();
}

VOID
MeEngine::BeginSeek(
    _In_ double Time,
    _In_ BOOLEAN Approximate,
    _In_ BOOLEAN Synchronous)
{
    Seeking = TRUE;
    Ended = FALSE;
    SeekTarget = Time;
    Queue(MeCommandSeek, Time, Approximate);
    if (Synchronous)
    {
        Notify(MF_MEDIA_ENGINE_EVENT_SEEKING);
        Notify(MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
    }
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetCurrentTime(
    _In_ double Time)
{
    return SetCurrentTimeEx(Time, MF_MEDIA_ENGINE_SEEK_MODE_NORMAL);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetCurrentTimeEx(
    _In_ double Time,
    _In_ MF_MEDIA_ENGINE_SEEK_MODE Mode)
{
    BOOLEAN Approximate = (Mode & MF_MEDIA_ENGINE_SEEK_MODE_APPROXIMATE) != 0;
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (isnan(Time))
        return E_INVALIDARG;

    /* Before metadata the time only becomes the position playback starts from */
    if (ReadyState == MF_MEDIA_ENGINE_READY_HAVE_NOTHING)
    {
        Position = Time;
        return S_OK;
    }

    /* A seek that arrives while one runs waits for it, and only the newest one is kept */
    if (Seeking)
    {
        HasPendingSeek = TRUE;
        PendingSeekTime = Time;
        PendingApproximate = Approximate;
        return S_OK;
    }
    if (Time < 0)
        Time = 0;
    BeginSeek(Time, Approximate, TRUE);
    return S_OK;
}

double
STDMETHODCALLTYPE
MeEngine::GetStartTime(VOID)
{
    return 0.0;
}

double
STDMETHODCALLTYPE
MeEngine::GetDuration(VOID)
{
    MeLockGuard Guard(&Lock);

    return Duration;
}

BOOL
STDMETHODCALLTYPE
MeEngine::IsPaused(VOID)
{
    MeLockGuard Guard(&Lock);

    return Paused;
}

double
STDMETHODCALLTYPE
MeEngine::GetDefaultPlaybackRate(VOID)
{
    MeLockGuard Guard(&Lock);

    return DefaultRate;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetDefaultPlaybackRate(
    _In_ double NewRate)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (NewRate != DefaultRate)
    {
        DefaultRate = NewRate;
        Notify(MF_MEDIA_ENGINE_EVENT_RATECHANGE);
    }
    return S_OK;
}

double
STDMETHODCALLTYPE
MeEngine::GetPlaybackRate(VOID)
{
    MeLockGuard Guard(&Lock);

    return Rate;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetPlaybackRate(
    _In_ double NewRate)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (NewRate != Rate)
    {
        Rate = NewRate;
        Queue(MeCommandRate);
        Notify(MF_MEDIA_ENGINE_EVENT_RATECHANGE);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetPlayed(
    _Outptr_ IMFMediaTimeRange** PlayedOut)
{
    std::vector<MeInterval> Ranges;
    MeLockGuard Guard(&Lock);

    if (PlayedOut == nullptr)
        return E_POINTER;
    *PlayedOut = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Ranges = Played;
    if (ClockState == MeClockRunning && PlayedFrom >= 0)
        MeAddInterval(Ranges, PlayedFrom / ME_HNS_PER_SECOND, CurrentPositionLocked());
    return MeRangesToObject(Ranges, PlayedOut);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetSeekable(
    _Outptr_ IMFMediaTimeRange** Seekable)
{
    std::vector<MeInterval> Ranges;
    MeLockGuard Guard(&Lock);

    if (Seekable == nullptr)
        return E_POINTER;
    *Seekable = nullptr;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Loaded && !isnan(Duration) && (Characteristics & MFMEDIASOURCE_CAN_SEEK))
        MeAddInterval(Ranges, 0, Duration);
    return MeRangesToObject(Ranges, Seekable);
}

BOOL
STDMETHODCALLTYPE
MeEngine::IsEnded(VOID)
{
    MeLockGuard Guard(&Lock);

    return Ended;
}

BOOL
STDMETHODCALLTYPE
MeEngine::GetAutoPlay(VOID)
{
    MeLockGuard Guard(&Lock);

    return AutoPlay;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetAutoPlay(
    _In_ BOOL NewAutoPlay)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    AutoPlay = NewAutoPlay != FALSE;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::GetLoop(VOID)
{
    MeLockGuard Guard(&Lock);

    return Loop;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetLoop(
    _In_ BOOL NewLoop)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Loop = NewLoop != FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::Play(VOID)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (NetworkState == MF_MEDIA_ENGINE_NETWORK_EMPTY)
        SelectResource(TRUE);

    /* Playing again after the end starts over from the beginning */
    if (Ended && Rate >= 0 && !Seeking)
    {
        BeginSeek(0, FALSE, TRUE);
        PlayingOwed = TRUE;
    }

    if (Rate != DefaultRate)
    {
        Rate = DefaultRate;
        Queue(MeCommandRate);
        Notify(MF_MEDIA_ENGINE_EVENT_RATECHANGE);
    }

    if (Paused)
    {
        Paused = FALSE;
        if (ReadyState >= MF_MEDIA_ENGINE_READY_HAVE_METADATA)
            Notify(MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
        Notify(MF_MEDIA_ENGINE_EVENT_PLAY);
        if (ReadyState <= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA)
            Notify(MF_MEDIA_ENGINE_EVENT_WAITING);
        PlayingOwed = TRUE;
        Queue(MeCommandPlay);
    }
    AwaitStableState();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::Pause(VOID)
{
    BOOLEAN Empty;
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Empty = NetworkState == MF_MEDIA_ENGINE_NETWORK_EMPTY;
    if (!Paused)
    {
        Paused = TRUE;
        PlayingOwed = FALSE;
        PlayingWaitsForTick = FALSE;
        Queue(MeCommandPause);
        Notify(MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
        Notify(MF_MEDIA_ENGINE_EVENT_PAUSE);
    }
    if (Empty)
        SelectResource(TRUE);
    AwaitStableState();
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::GetMuted(VOID)
{
    MeLockGuard Guard(&Lock);

    return Muted;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetMuted(
    _In_ BOOL NewMuted)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if ((NewMuted != FALSE) != Muted)
    {
        Muted = NewMuted != FALSE;
        ApplyVolumeLocked();
        Notify(MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE);
    }
    return S_OK;
}

double
STDMETHODCALLTYPE
MeEngine::GetVolume(VOID)
{
    MeLockGuard Guard(&Lock);

    return Volume;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetVolume(
    _In_ double NewVolume)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!(NewVolume >= 0.0 && NewVolume <= 1.0))
        return MF_INDEX_SIZE_ERR;
    if (NewVolume != Volume)
    {
        Volume = NewVolume;
        ApplyVolumeLocked();
        Notify(MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE);
    }
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::HasVideo(VOID)
{
    MeLockGuard Guard(&Lock);

    return VideoPresent;
}

BOOL
STDMETHODCALLTYPE
MeEngine::HasAudio(VOID)
{
    MeLockGuard Guard(&Lock);

    return AudioPresent;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetNativeVideoSize(
    _Out_opt_ DWORD* Width,
    _Out_opt_ DWORD* Height)
{
    MeLockGuard Guard(&Lock);

    if (Width != nullptr)
        *Width = 0;
    if (Height != nullptr)
        *Height = 0;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!VideoPresent)
        return E_FAIL;
    if (Width != nullptr)
        *Width = Format.Aperture.right - Format.Aperture.left;
    if (Height != nullptr)
        *Height = Format.Aperture.bottom - Format.Aperture.top;
    return S_OK;
}

static
ULONGLONG
MeGcd(
    _In_ ULONGLONG First,
    _In_ ULONGLONG Second)
{
    while (Second != 0)
    {
        ULONGLONG Rest = First % Second;

        First = Second;
        Second = Rest;
    }
    return First;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetVideoAspectRatio(
    _Out_opt_ DWORD* X,
    _Out_opt_ DWORD* Y)
{
    ULONGLONG Wide;
    ULONGLONG High;
    ULONGLONG Divisor;
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!VideoPresent)
        return E_FAIL;
    Wide = static_cast<ULONGLONG>(Format.Aperture.right - Format.Aperture.left) * Format.ParX;
    High = static_cast<ULONGLONG>(Format.Aperture.bottom - Format.Aperture.top) * Format.ParY;
    Divisor = MeGcd(Wide, High);
    if (Divisor == 0)
        return E_FAIL;
    if (X != nullptr)
        *X = static_cast<DWORD>(Wide / Divisor);
    if (Y != nullptr)
        *Y = static_cast<DWORD>(High / Divisor);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::Shutdown(VOID)
{
    BOOLEAN Join;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }
    IsShutdown = TRUE;
    Generation++;
    Commands.clear();
    Quit = TRUE;
    Join = Worker != nullptr && GetCurrentThreadId() != WorkerId;
    LeaveCriticalSection(&Lock);

    if (Wake != nullptr)
        SetEvent(Wake);
    if (Join)
        WaitForSingleObject(Worker, INFINITE);

    EnterCriticalSection(&OutputLock);
    ReleaseOutput();
    LeaveCriticalSection(&OutputLock);

    EnterCriticalSection(&Lock);
    Current = MeFrame();
    Descriptor.Reset();
    SourceRates.Reset();
    AudioRates.Reset();
    StreamVolume.Reset();
    Callback.Reset();
    Extension.Reset();
    Visual.Reset();
    Keys.Reset();
    SourceStream.Reset();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::OnVideoStreamTick(
    _Out_ LONGLONG* Pts)
{
    MeLockGuard Guard(&Lock);

    if (Pts == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!NewFrame || Current.Sample.Get() == nullptr)
        return S_FALSE;
    NewFrame = FALSE;
    *Pts = Current.Time;
    if (PlayingWaitsForTick)
    {
        TickSeen = TRUE;
        SetEvent(Wake);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetStatistics(
    _In_ MF_MEDIA_ENGINE_STATISTIC Id,
    _Out_ PROPVARIANT* Value)
{
    MeLockGuard Guard(&Lock);

    if (Value == nullptr)
        return E_POINTER;
    PropVariantInit(Value);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded)
        return E_FAIL;

    switch (Id)
    {
        case MF_MEDIA_ENGINE_STATISTIC_FRAMES_RENDERED:
            Value->vt = VT_UI4;
            Value->ulVal = FramesRendered;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_FRAMES_DROPPED:
            Value->vt = VT_UI4;
            Value->ulVal = FramesDropped;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_BYTES_DOWNLOADED:
        {
            PROPVARIANT Size;

            Value->vt = VT_UI8;
            Value->uhVal.QuadPart = 0;
            PropVariantInit(&Size);
            if (Descriptor.Get() != nullptr && SUCCEEDED(Descriptor->GetItem(MF_PD_TOTAL_FILE_SIZE, &Size)) &&
                Size.vt == VT_UI8)
            {
                Value->uhVal = Size.uhVal;
            }
            PropVariantClear(&Size);
            break;
        }
        case MF_MEDIA_ENGINE_STATISTIC_BUFFER_PROGRESS:
            Value->vt = VT_I4;
            Value->lVal = 100;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_FRAMES_PER_SECOND:
            Value->vt = VT_R4;
            Value->fltVal = ClockState == MeClockRunning && FrameDuration > 0 ? static_cast<float>(ME_HNS_PER_SECOND / FrameDuration) : 0.0f;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_PLAYBACK_JITTER:
            Value->vt = VT_R8;
            Value->dblVal = 0;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_FRAMES_CORRUPTED:
            Value->vt = VT_UI4;
            Value->ulVal = 0;
            break;
        case MF_MEDIA_ENGINE_STATISTIC_TOTAL_FRAME_DELAY:
            Value->vt = VT_R8;
            Value->dblVal = 0;
            break;
        default:
            break;
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::UpdateVideoStream(
    _In_opt_ const MFVideoNormalizedRect* SourceRect,
    _In_opt_ const RECT* Destination,
    _In_opt_ const MFARGB* Border)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (SourceRect != nullptr)
        StreamSource = *SourceRect;
    if (Destination != nullptr)
    {
        StreamDestination = *Destination;
        HasStreamDestination = TRUE;
    }
    if (Border != nullptr)
        StreamBorder = *Border;
    NeedsPresent = TRUE;
    SetEvent(Wake);
    return S_OK;
}

double
STDMETHODCALLTYPE
MeEngine::GetBalance(VOID)
{
    MeLockGuard Guard(&Lock);

    return Balance;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetBalance(
    _In_ double NewBalance)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!(NewBalance >= -1.0 && NewBalance <= 1.0))
        return MF_INDEX_SIZE_ERR;
    if (NewBalance != Balance)
    {
        Balance = NewBalance;
        ApplyVolumeLocked();
        Notify(MF_MEDIA_ENGINE_EVENT_BALANCECHANGE);
    }
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::IsPlaybackRateSupported(
    _In_ double Query)
{
    float Nearest;
    MeLockGuard Guard(&Lock);

    if (IsShutdown || !Loaded || SourceRates.Get() == nullptr)
        return FALSE;
    if (FAILED(SourceRates->IsRateSupported(FALSE, static_cast<float>(Query), &Nearest)) &&
        FAILED(SourceRates->IsRateSupported(TRUE, static_cast<float>(Query), &Nearest)))
    {
        return FALSE;
    }
    if (AudioRates.Get() != nullptr && FAILED(AudioRates->IsRateSupported(FALSE, static_cast<float>(Query), &Nearest)))
        return FALSE;
    return TRUE;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::FrameStep(
    _In_ BOOL Forward)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded || !VideoPresent)
        return E_FAIL;
    Queue(MeCommandStep, 0, Forward != FALSE);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetResourceCharacteristics(
    _Out_ DWORD* CharacteristicsOut)
{
    MeLockGuard Guard(&Lock);

    if (CharacteristicsOut == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded)
        return E_FAIL;
    *CharacteristicsOut = Characteristics & (MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_CAN_SEEK | MFMEDIASOURCE_CAN_PAUSE |
                                             MFMEDIASOURCE_HAS_SLOW_SEEK);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetPresentationAttribute(
    _In_ REFGUID Key,
    _Out_ PROPVARIANT* Value)
{
    MeLockGuard Guard(&Lock);

    if (Value == nullptr)
        return E_POINTER;
    PropVariantInit(Value);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    return Descriptor->GetItem(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetNumberOfStreams(
    _Out_ DWORD* Count)
{
    MeLockGuard Guard(&Lock);

    if (Count == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    return Descriptor->GetStreamDescriptorCount(Count);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetStreamAttribute(
    _In_ DWORD Index,
    _In_ REFGUID Key,
    _Out_ PROPVARIANT* Value)
{
    RxComPtr<IMFStreamDescriptor> Stream;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Type;
    BOOL Selected;
    HRESULT hr;
    MeLockGuard Guard(&Lock);

    if (Value == nullptr)
        return E_POINTER;
    PropVariantInit(Value);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    if (Index >= StreamOrder.size() ||
        FAILED(Descriptor->GetStreamDescriptorByIndex(StreamOrder[Index], &Selected, Stream.Put())))
    {
        return MF_INDEX_SIZE_ERR;
    }

    /* Stream descriptor attributes first, then the stream's media type */
    hr = Stream->GetItem(Key, Value);
    if (hr != MF_E_ATTRIBUTENOTFOUND)
        return hr;
    if (SUCCEEDED(Stream->GetMediaTypeHandler(Handler.Put())) && SUCCEEDED(Handler->GetCurrentMediaType(Type.Put())))
        hr = Type->GetItem(Key, Value);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetStreamSelection(
    _In_ DWORD Index,
    _Out_ BOOL* Enabled)
{
    MeLockGuard Guard(&Lock);

    if (Enabled == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    if (Index >= Selection.size())
        return MF_INDEX_SIZE_ERR;
    *Enabled = Selection[Index];
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetStreamSelection(
    _In_ DWORD Index,
    _In_ BOOL Enabled)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    if (Index >= Selection.size())
        return MF_INDEX_SIZE_ERR;
    Selection[Index] = Enabled != FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::ApplyStreamSelections(VOID)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (Descriptor.Get() == nullptr)
        return E_FAIL;
    Queue(MeCommandSelect);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::IsProtected(
    _Out_ BOOL* Protected)
{
    MeLockGuard Guard(&Lock);

    if (Protected == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded)
        return E_FAIL;
    *Protected = FALSE;
    return S_OK;
}

/* Effects would need a transform inserted between the reader and the output, which is not done yet */
HRESULT
STDMETHODCALLTYPE
MeEngine::InsertVideoEffect(
    _In_ IUnknown* Effect,
    _In_ BOOL Optional)
{
    if (Effect == nullptr)
        return E_POINTER;
    RX_UNIMPLEMENTED();
    return Optional ? S_OK : E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::InsertAudioEffect(
    _In_ IUnknown* Effect,
    _In_ BOOL Optional)
{
    if (Effect == nullptr)
        return E_POINTER;
    RX_UNIMPLEMENTED();
    return Optional ? S_OK : E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::RemoveAllEffects(VOID)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetTimelineMarkerTimer(
    _In_ double Time)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded)
        return E_FAIL;
    MarkerTime = Time;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetTimelineMarkerTimer(
    _Out_ double* Time)
{
    MeLockGuard Guard(&Lock);

    if (Time == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (!Loaded)
        return E_FAIL;
    *Time = MarkerTime;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::CancelTimelineMarkerTimer(VOID)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    MarkerTime = NAN;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::IsStereo3D(VOID)
{
    return FALSE;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetStereo3DFramePackingMode(
    _Out_ MF_MEDIA_ENGINE_S3D_PACKING_MODE* Mode)
{
    MeLockGuard Guard(&Lock);

    if (Mode == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *Mode = PackingMode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetStereo3DFramePackingMode(
    _In_ MF_MEDIA_ENGINE_S3D_PACKING_MODE Mode)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    PackingMode = Mode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetStereo3DRenderMode(
    _Out_ MF3DVideoOutputType* Type)
{
    MeLockGuard Guard(&Lock);

    if (Type == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *Type = RenderMode3D;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetStereo3DRenderMode(
    _In_ MF3DVideoOutputType Type)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    RenderMode3D = Type;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::EnableWindowlessSwapchainMode(
    _In_ BOOL Enable)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Windowless = Enable != FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetVideoSwapchainHandle(
    _Out_ HANDLE* Handle)
{
    HANDLE Surface;
    BOOLEAN Enabled;

    if (Handle == nullptr)
        return E_POINTER;
    *Handle = nullptr;

    EnterCriticalSection(&Lock);
    Enabled = Windowless;
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }
    LeaveCriticalSection(&Lock);
    if (!Enabled)
        return E_UNEXPECTED;

    EnterCriticalSection(&OutputLock);
    Surface = SurfaceHandle;
    LeaveCriticalSection(&OutputLock);
    *Handle = Surface;
    return Surface != nullptr ? S_OK : S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::EnableHorizontalMirrorMode(
    _In_ BOOL Enable)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    Mirror = Enable != FALSE;
    NeedsPresent = TRUE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetAudioStreamCategory(
    _Out_ UINT32* Category)
{
    MeLockGuard Guard(&Lock);

    if (Category == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *Category = AudioCategory;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetAudioStreamCategory(
    _In_ UINT32 Category)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    AudioCategory = Category;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetAudioEndpointRole(
    _Out_ UINT32* Role)
{
    MeLockGuard Guard(&Lock);

    if (Role == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *Role = AudioRole;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetAudioEndpointRole(
    _In_ UINT32 Role)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    AudioRole = Role;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetRealTimeMode(
    _Out_ BOOL* Enabled)
{
    MeLockGuard Guard(&Lock);

    if (Enabled == nullptr)
        return E_POINTER;
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    *Enabled = RealTime;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetRealTimeMode(
    _In_ BOOL Enable)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    RealTime = Enable != FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::EnableTimeUpdateTimer(
    _In_ BOOL Enable)
{
    MeLockGuard Guard(&Lock);

    if (IsShutdown)
        return MF_E_SHUTDOWN;
    TimeUpdateTimer = Enable != FALSE;
    if (TimeUpdateTimer)
        Notify(MF_MEDIA_ENGINE_EVENT_TIMEUPDATE);
    return S_OK;
}
