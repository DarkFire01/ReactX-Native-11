/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media engine internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mfmediaengine.h>
#include <mmdeviceapi.h>
#include <audiosessiontypes.h>

#include <new>
#include <algorithm>
#include <deque>
#include <vector>

#include "rxcomptr.hpp"
#include "trace.hpp"

#define ME_HNS_PER_SECOND 10000000.0

/* main.cpp */
VOID
MeModuleLock(VOID);

VOID
MeModuleUnlock(VOID);

HRESULT
MeCreateClassFactory(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* objects.cpp */
HRESULT
MeCreateTimeRange(
    _COM_Outptr_ IMFMediaTimeRange** Range);

HRESULT
MeCreateError(
    _In_ USHORT Code,
    _In_ HRESULT Extended,
    _COM_Outptr_ IMFMediaError** Error);

/* Played intervals, merged the way IMFMediaTimeRange merges them */
struct MeInterval
{
    double Start;
    double End;
};

VOID
MeAddInterval(
    _Inout_ std::vector<MeInterval>& Ranges,
    _In_ double Start,
    _In_ double End);

HRESULT
MeRangesToObject(
    _In_ const std::vector<MeInterval>& Ranges,
    _COM_Outptr_ IMFMediaTimeRange** Range);

/* canplay.cpp */
MF_MEDIA_ENGINE_CANPLAY
MeCanPlayType(
    _In_opt_z_ PCWSTR Type);

/* factory.cpp */
HRESULT
MeCreateEngine(
    _In_ DWORD Flags,
    _In_ IMFAttributes* Attributes,
    _Outptr_ IMFMediaEngine** Engine);

/* One decoded picture waiting for its presentation time */
struct MeFrame
{
    RxComPtr<IMFSample> Sample;
    LONGLONG Time;
    LONGLONG Duration;
};

/* What the frame copies need to know about the decoded pictures */
struct MeVideoFormat
{
    GUID Subtype;
    UINT32 Width;
    UINT32 Height;
    RECT Aperture;
    UINT32 ParX;
    UINT32 ParY;
    LONG Stride;
    BOOLEAN Bt709;
    BOOLEAN FullRange;
};

enum MeCommandKind
{
    MeCommandLoad,
    MeCommandUnload,
    MeCommandSeek,
    MeCommandPlay,
    MeCommandPause,
    MeCommandRate,
    MeCommandStep,
    MeCommandSelect,
};

struct MeCommand
{
    MeCommandKind Kind;
    ULONG Generation;
    double Time;
    BOOLEAN Flag;
};

enum MeClockState
{
    MeClockStopped,
    MeClockRunning,
    MeClockPaused,
};

/* Video processor and target views shared by frame transfers and window presentation */
class MeBlitter
{
public:
    HRESULT
    Blit(
        _In_ ID3D11Device* Device,
        _In_ ID3D11Texture2D* Input,
        _In_ UINT InputSlice,
        _In_ const MeVideoFormat& Format,
        _In_ ID3D11Texture2D* Output,
        _In_ const RECT& Source,
        _In_ const RECT& Destination,
        _In_ const RECT& Target,
        _In_opt_ const MFARGB* Border);

    VOID
    Reset(VOID);

private:
    RxComPtr<ID3D11Device> Device;
    RxComPtr<ID3D11VideoDevice> VideoDevice;
    RxComPtr<ID3D11VideoContext> VideoContext;
    RxComPtr<ID3D11VideoProcessorEnumerator> Enumerator;
    RxComPtr<ID3D11VideoProcessor> Processor;
    UINT InputWidth = 0;
    UINT InputHeight = 0;
    UINT OutputWidth = 0;
    UINT OutputHeight = 0;
};

class MeEngine final : public IMFMediaEngineEx,
                       public IMFMediaEngineAudioEndpointId,
                       public IMFMediaEngineProtectedContent,
                       public IMFMediaEngineSupportsSourceTransfer,
                       public IMFMediaEngineTransferSource,
                       public IMFMediaEngineOPMInfo,
                       public IMFMediaEngineWebSupport,
                       public IMFMediaEngineEME,
                       public IMFGetService
{
public:
    MeEngine();
    ~MeEngine();

    HRESULT
    Initialize(
        _In_ DWORD Flags,
        _In_ IMFAttributes* Attributes);

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IMFMediaEngine */
    HRESULT STDMETHODCALLTYPE GetError(_Outptr_ IMFMediaError** Error) override;
    HRESULT STDMETHODCALLTYPE SetErrorCode(_In_ MF_MEDIA_ENGINE_ERR Code) override;
    HRESULT STDMETHODCALLTYPE SetSourceElements(_In_ IMFMediaEngineSrcElements* Elements) override;
    HRESULT STDMETHODCALLTYPE SetSource(_In_ BSTR Url) override;
    HRESULT STDMETHODCALLTYPE GetCurrentSource(_Out_ BSTR* Url) override;
    USHORT STDMETHODCALLTYPE GetNetworkState(VOID) override;
    MF_MEDIA_ENGINE_PRELOAD STDMETHODCALLTYPE GetPreload(VOID) override;
    HRESULT STDMETHODCALLTYPE SetPreload(_In_ MF_MEDIA_ENGINE_PRELOAD Preload) override;
    HRESULT STDMETHODCALLTYPE GetBuffered(_Outptr_ IMFMediaTimeRange** Buffered) override;
    HRESULT STDMETHODCALLTYPE Load(VOID) override;
    HRESULT STDMETHODCALLTYPE CanPlayType(_In_ BSTR Type, _Out_ MF_MEDIA_ENGINE_CANPLAY* Answer) override;
    USHORT STDMETHODCALLTYPE GetReadyState(VOID) override;
    BOOL STDMETHODCALLTYPE IsSeeking(VOID) override;
    double STDMETHODCALLTYPE GetCurrentTime(VOID) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTime(_In_ double Time) override;
    double STDMETHODCALLTYPE GetStartTime(VOID) override;
    double STDMETHODCALLTYPE GetDuration(VOID) override;
    BOOL STDMETHODCALLTYPE IsPaused(VOID) override;
    double STDMETHODCALLTYPE GetDefaultPlaybackRate(VOID) override;
    HRESULT STDMETHODCALLTYPE SetDefaultPlaybackRate(_In_ double Rate) override;
    double STDMETHODCALLTYPE GetPlaybackRate(VOID) override;
    HRESULT STDMETHODCALLTYPE SetPlaybackRate(_In_ double Rate) override;
    HRESULT STDMETHODCALLTYPE GetPlayed(_Outptr_ IMFMediaTimeRange** Played) override;
    HRESULT STDMETHODCALLTYPE GetSeekable(_Outptr_ IMFMediaTimeRange** Seekable) override;
    BOOL STDMETHODCALLTYPE IsEnded(VOID) override;
    BOOL STDMETHODCALLTYPE GetAutoPlay(VOID) override;
    HRESULT STDMETHODCALLTYPE SetAutoPlay(_In_ BOOL AutoPlay) override;
    BOOL STDMETHODCALLTYPE GetLoop(VOID) override;
    HRESULT STDMETHODCALLTYPE SetLoop(_In_ BOOL Loop) override;
    HRESULT STDMETHODCALLTYPE Play(VOID) override;
    HRESULT STDMETHODCALLTYPE Pause(VOID) override;
    BOOL STDMETHODCALLTYPE GetMuted(VOID) override;
    HRESULT STDMETHODCALLTYPE SetMuted(_In_ BOOL Muted) override;
    double STDMETHODCALLTYPE GetVolume(VOID) override;
    HRESULT STDMETHODCALLTYPE SetVolume(_In_ double Volume) override;
    BOOL STDMETHODCALLTYPE HasVideo(VOID) override;
    BOOL STDMETHODCALLTYPE HasAudio(VOID) override;
    HRESULT STDMETHODCALLTYPE GetNativeVideoSize(_Out_opt_ DWORD* Width, _Out_opt_ DWORD* Height) override;
    HRESULT STDMETHODCALLTYPE GetVideoAspectRatio(_Out_opt_ DWORD* X, _Out_opt_ DWORD* Y) override;
    HRESULT STDMETHODCALLTYPE Shutdown(VOID) override;
    HRESULT STDMETHODCALLTYPE TransferVideoFrame(_In_ IUnknown* Surface, _In_opt_ const MFVideoNormalizedRect* Source,
                                                 _In_ const RECT* Destination, _In_opt_ const MFARGB* Border) override;
    HRESULT STDMETHODCALLTYPE OnVideoStreamTick(_Out_ LONGLONG* Pts) override;

    /* IMFMediaEngineEx */
    HRESULT STDMETHODCALLTYPE SetSourceFromByteStream(_In_ IMFByteStream* Stream, _In_ BSTR Url) override;
    HRESULT STDMETHODCALLTYPE GetStatistics(_In_ MF_MEDIA_ENGINE_STATISTIC Id, _Out_ PROPVARIANT* Value) override;
    HRESULT STDMETHODCALLTYPE UpdateVideoStream(_In_opt_ const MFVideoNormalizedRect* Source, _In_opt_ const RECT* Destination,
                                                _In_opt_ const MFARGB* Border) override;
    double STDMETHODCALLTYPE GetBalance(VOID) override;
    HRESULT STDMETHODCALLTYPE SetBalance(_In_ double Balance) override;
    BOOL STDMETHODCALLTYPE IsPlaybackRateSupported(_In_ double Rate) override;
    HRESULT STDMETHODCALLTYPE FrameStep(_In_ BOOL Forward) override;
    HRESULT STDMETHODCALLTYPE GetResourceCharacteristics(_Out_ DWORD* Characteristics) override;
    HRESULT STDMETHODCALLTYPE GetPresentationAttribute(_In_ REFGUID Key, _Out_ PROPVARIANT* Value) override;
    HRESULT STDMETHODCALLTYPE GetNumberOfStreams(_Out_ DWORD* Count) override;
    HRESULT STDMETHODCALLTYPE GetStreamAttribute(_In_ DWORD Index, _In_ REFGUID Key, _Out_ PROPVARIANT* Value) override;
    HRESULT STDMETHODCALLTYPE GetStreamSelection(_In_ DWORD Index, _Out_ BOOL* Enabled) override;
    HRESULT STDMETHODCALLTYPE SetStreamSelection(_In_ DWORD Index, _In_ BOOL Enabled) override;
    HRESULT STDMETHODCALLTYPE ApplyStreamSelections(VOID) override;
    HRESULT STDMETHODCALLTYPE IsProtected(_Out_ BOOL* Protected) override;
    HRESULT STDMETHODCALLTYPE InsertVideoEffect(_In_ IUnknown* Effect, _In_ BOOL Optional) override;
    HRESULT STDMETHODCALLTYPE InsertAudioEffect(_In_ IUnknown* Effect, _In_ BOOL Optional) override;
    HRESULT STDMETHODCALLTYPE RemoveAllEffects(VOID) override;
    HRESULT STDMETHODCALLTYPE SetTimelineMarkerTimer(_In_ double Time) override;
    HRESULT STDMETHODCALLTYPE GetTimelineMarkerTimer(_Out_ double* Time) override;
    HRESULT STDMETHODCALLTYPE CancelTimelineMarkerTimer(VOID) override;
    BOOL STDMETHODCALLTYPE IsStereo3D(VOID) override;
    HRESULT STDMETHODCALLTYPE GetStereo3DFramePackingMode(_Out_ MF_MEDIA_ENGINE_S3D_PACKING_MODE* Mode) override;
    HRESULT STDMETHODCALLTYPE SetStereo3DFramePackingMode(_In_ MF_MEDIA_ENGINE_S3D_PACKING_MODE Mode) override;
    HRESULT STDMETHODCALLTYPE GetStereo3DRenderMode(_Out_ MF3DVideoOutputType* Type) override;
    HRESULT STDMETHODCALLTYPE SetStereo3DRenderMode(_In_ MF3DVideoOutputType Type) override;
    HRESULT STDMETHODCALLTYPE EnableWindowlessSwapchainMode(_In_ BOOL Enable) override;
    HRESULT STDMETHODCALLTYPE GetVideoSwapchainHandle(_Out_ HANDLE* Handle) override;
    HRESULT STDMETHODCALLTYPE EnableHorizontalMirrorMode(_In_ BOOL Enable) override;
    HRESULT STDMETHODCALLTYPE GetAudioStreamCategory(_Out_ UINT32* Category) override;
    HRESULT STDMETHODCALLTYPE SetAudioStreamCategory(_In_ UINT32 Category) override;
    HRESULT STDMETHODCALLTYPE GetAudioEndpointRole(_Out_ UINT32* Role) override;
    HRESULT STDMETHODCALLTYPE SetAudioEndpointRole(_In_ UINT32 Role) override;
    HRESULT STDMETHODCALLTYPE GetRealTimeMode(_Out_ BOOL* Enabled) override;
    HRESULT STDMETHODCALLTYPE SetRealTimeMode(_In_ BOOL Enable) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTimeEx(_In_ double Time, _In_ MF_MEDIA_ENGINE_SEEK_MODE Mode) override;
    HRESULT STDMETHODCALLTYPE EnableTimeUpdateTimer(_In_ BOOL Enable) override;

    /* IMFMediaEngineAudioEndpointId */
    HRESULT STDMETHODCALLTYPE SetAudioEndpointId(_In_opt_ LPCWSTR Id) override;
    HRESULT STDMETHODCALLTYPE GetAudioEndpointId(_Outptr_ LPWSTR* Id) override;

    /* IMFMediaEngineProtectedContent */
    HRESULT STDMETHODCALLTYPE ShareResources(_In_ IUnknown* DeviceContext) override;
    HRESULT STDMETHODCALLTYPE GetRequiredProtections(_Out_ DWORD* Flags) override;
    HRESULT STDMETHODCALLTYPE SetOPMWindow(_In_ HWND Window) override;
    HRESULT STDMETHODCALLTYPE TransferVideoFrame(_In_ IUnknown* Surface, _In_opt_ const MFVideoNormalizedRect* Source,
                                                 _In_ const RECT* Destination, _In_opt_ const MFARGB* Border,
                                                 _Out_ DWORD* Flags) override;
    HRESULT STDMETHODCALLTYPE SetContentProtectionManager(_In_opt_ IMFContentProtectionManager* Manager) override;
    HRESULT STDMETHODCALLTYPE SetApplicationCertificate(_In_reads_bytes_(Size) const BYTE* Blob, _In_ DWORD Size) override;

    /* IMFMediaEngineSupportsSourceTransfer */
    HRESULT STDMETHODCALLTYPE ShouldTransferSource(_Out_ BOOL* Transfer) override;
    HRESULT STDMETHODCALLTYPE DetachMediaSource(_COM_Outptr_ IMFByteStream** Stream, _COM_Outptr_ IMFMediaSource** Source,
                                                _COM_Outptr_ IMFMediaSourceExtension** Extension) override;
    HRESULT STDMETHODCALLTYPE AttachMediaSource(_In_opt_ IMFByteStream* Stream, _In_ IMFMediaSource* Source,
                                                _In_opt_ IMFMediaSourceExtension* Extension) override;

    /* IMFMediaEngineTransferSource */
    HRESULT STDMETHODCALLTYPE TransferSourceToMediaEngine(_In_ IMFMediaEngine* Destination) override;

    /* IMFMediaEngineOPMInfo */
    HRESULT STDMETHODCALLTYPE GetOPMInfo(_Out_ MF_MEDIA_ENGINE_OPM_STATUS* Status, _Out_ BOOL* Constricted) override;

    /* IMFMediaEngineWebSupport */
    BOOL STDMETHODCALLTYPE ShouldDelayTheLoadEvent(VOID) override;
    HRESULT STDMETHODCALLTYPE ConnectWebAudio(_In_ DWORD SampleRate, _COM_Outptr_ IAudioSourceProvider** Provider) override;
    HRESULT STDMETHODCALLTYPE DisconnectWebAudio(VOID) override;

    /* IMFMediaEngineEME */
    HRESULT STDMETHODCALLTYPE get_Keys(_COM_Outptr_result_maybenull_ IMFMediaKeys** Keys) override;
    HRESULT STDMETHODCALLTYPE SetMediaKeys(_In_opt_ IMFMediaKeys* Keys) override;

    /* IMFGetService */
    HRESULT STDMETHODCALLTYPE GetService(_In_ REFGUID Service, _In_ REFIID Riid, _COM_Outptr_ LPVOID* Object) override;

private:
    /* engine.cpp: the HTML5 state machine, run on the calling thread */
    VOID Notify(_In_ DWORD Event, _In_ DWORD_PTR Param1 = 0, _In_ DWORD Param2 = 0);
    BOOLEAN NotifyAsync(_In_ ULONG Generation, _In_ DWORD Event, _In_ DWORD_PTR Param1 = 0, _In_ DWORD Param2 = 0);
    VOID RunLoadAlgorithm(VOID);
    VOID SelectResource(_In_ BOOLEAN Purge);
    VOID AwaitStableState(VOID);
    VOID BeginSeek(_In_ double Time, _In_ BOOLEAN Approximate, _In_ BOOLEAN Synchronous);
    HRESULT SetSourceCommon(_In_opt_ PCWSTR Url, _In_opt_ IMFByteStream* Stream);
    VOID Queue(_In_ MeCommandKind Kind, _In_ double Time = 0, _In_ BOOLEAN Flag = FALSE);
    double CurrentPositionLocked(VOID);
    VOID ApplyVolumeLocked(VOID);

    /* pipeline.cpp: everything that runs on the worker thread */
    static DWORD WINAPI WorkerThread(_In_ LPVOID Context);
    VOID WorkerLoop(VOID);
    VOID Execute(_In_ const MeCommand& Command);
    VOID LoadResource(_In_ ULONG Generation);
    HRESULT OpenSource(_In_ ULONG Generation, _Outptr_ IMFMediaSource** Source);
    HRESULT OpenReader(VOID);
    HRESULT ConfigureVideo(VOID);
    HRESULT ConfigureAudio(VOID);
    HRESULT CreateAudioOutput(VOID);
    VOID ReleasePipeline(VOID);
    HRESULT ReadVideoFrame(_Out_ MeFrame* Frame);
    VOID DrainAudioEvents(_In_ BOOLEAN CountRequests);
    VOID ResyncAudio(VOID);
    VOID PumpAudio(VOID);
    VOID FillVideo(VOID);
    VOID AdvanceVideo(VOID);
    VOID CheckEnded(VOID);
    VOID StartClock(VOID);
    VOID StopClock(VOID);
    VOID PauseClock(VOID);
    VOID ApplyRate(VOID);
    LONGLONG ClockTime(VOID);
    double SeekPipeline(_In_ double Time, _In_ BOOLEAN Approximate);
    VOID FinishSeek(_In_ ULONG Generation, _In_ double Position);
    VOID StepFrame(_In_ BOOLEAN Forward);
    VOID ClosePlayedRange(VOID);
    VOID NotifyPlaying(_In_ ULONG Generation);
    VOID DeliverTickedPlaying(VOID);

    /* output.cpp: frame copies and presentation */
    HRESULT TransferToTexture(_In_ ID3D11Texture2D* Target, _In_ const MeFrame& Frame, _In_ const MeVideoFormat& Format,
                              _In_opt_ const MFVideoNormalizedRect* Source, _In_ const RECT& Destination,
                              _In_opt_ const MFARGB* Border);
    HRESULT TransferToBitmap(_In_ IWICBitmap* Target, _In_ const MeFrame& Frame, _In_ const MeVideoFormat& Format,
                             _In_opt_ const MFVideoNormalizedRect* Source, _In_ const RECT& Destination,
                             _In_opt_ const MFARGB* Border);
    HRESULT FrameTexture(_In_ const MeFrame& Frame, _In_ const MeVideoFormat& Format, _Outptr_ ID3D11Texture2D** Texture,
                         _Out_ UINT* Slice);
    HRESULT CreateOutput(VOID);
    VOID PresentFrame(VOID);
    VOID ReleaseOutput(VOID);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    CRITICAL_SECTION OutputLock;
    HANDLE Worker = nullptr;
    DWORD WorkerId = 0;
    HANDLE Wake = nullptr;
    BOOLEAN Quit = FALSE;
    BOOLEAN IsShutdown = FALSE;
    std::deque<MeCommand> Commands;

    /* Creation attributes */
    DWORD CreateFlags = 0;
    RxComPtr<IMFMediaEngineNotify> Callback;
    RxComPtr<IMFDXGIDeviceManager> Manager;
    RxComPtr<IMFMediaEngineExtension> Extension;
    RxComPtr<IUnknown> Visual;
    HWND Window = nullptr;
    DXGI_FORMAT OutputFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    BOOLEAN OwnManager = FALSE;

    /* HTML5 media element state, guarded by Lock */
    ULONG Generation = 0;
    USHORT NetworkState = MF_MEDIA_ENGINE_NETWORK_EMPTY;
    USHORT ReadyState = MF_MEDIA_ENGINE_READY_HAVE_NOTHING;
    BOOLEAN Paused = TRUE;
    BOOLEAN Seeking = FALSE;
    BOOLEAN Ended = FALSE;
    BOOLEAN AutoPlay = FALSE;
    BOOLEAN Loop = FALSE;
    BOOLEAN Muted = FALSE;
    BOOLEAN RealTime = FALSE;
    BOOLEAN TimeUpdateTimer = TRUE;
    BOOLEAN Windowless = FALSE;
    BOOLEAN Mirror = FALSE;
    BOOLEAN PlayingOwed = FALSE;
    BOOLEAN SelectionPending = FALSE;
    BOOLEAN PlayingWaitsForTick = FALSE;
    BOOLEAN TickSeen = FALSE;
    BOOLEAN RateSeek = FALSE;
    BOOLEAN HasPendingSeek = FALSE;
    BOOLEAN PendingApproximate = FALSE;
    double PendingSeekTime = 0;
    double SeekTarget = 0;
    double Volume = 1.0;
    double Balance = 0.0;
    double DefaultRate = 1.0;
    double Rate = 1.0;
    double Position = 0.0;
    double Duration;
    double MarkerTime;
    MF_MEDIA_ENGINE_PRELOAD Preload = MF_MEDIA_ENGINE_PRELOAD_MISSING;
    MF_MEDIA_ENGINE_S3D_PACKING_MODE PackingMode = MF_MEDIA_ENGINE_S3D_PACKING_MODE_NONE;
    MF3DVideoOutputType RenderMode3D = MF3DVideoOutputType_BaseView;
    UINT32 AudioCategory = 0;
    UINT32 AudioRole = eMultimedia;
    PWSTR EndpointId = nullptr;
    BSTR SourceUrl = nullptr;
    RxComPtr<IMFByteStream> SourceStream;
    RxComPtr<IMFMediaError> Error;
    RxComPtr<IMFMediaKeys> Keys;
    std::vector<MeInterval> Played;
    std::vector<BOOL> Selection;
    std::vector<DWORD> StreamOrder;
    MFVideoNormalizedRect StreamSource = { 0.0f, 0.0f, 1.0f, 1.0f };
    RECT StreamDestination = {};
    BOOLEAN HasStreamDestination = FALSE;
    MFARGB StreamBorder = { 0, 0, 0, 0 };

    /* Loaded resource, written by the worker under Lock */
    BOOLEAN Loaded = FALSE;
    BOOLEAN VideoPresent = FALSE;
    BOOLEAN AudioPresent = FALSE;
    DWORD Characteristics = 0;
    MeVideoFormat Format = {};
    MeFrame Current;
    BOOLEAN NewFrame = FALSE;
    BOOLEAN NeedsPresent = FALSE;
    ULONG FramesRendered = 0;
    ULONG FramesDropped = 0;
    RxComPtr<IMFPresentationDescriptor> Descriptor;
    RxComPtr<IMFRateSupport> SourceRates;
    RxComPtr<IMFRateSupport> AudioRates;
    RxComPtr<IMFAudioStreamVolume> StreamVolume;

    /* Worker only */
    RxComPtr<IMFMediaSource> Source;
    RxComPtr<IMFSourceReader> Reader;
    RxComPtr<IMFMediaSink> AudioSink;
    RxComPtr<IMFStreamSink> AudioStream;
    RxComPtr<IMFPresentationClock> Clock;
    RxComPtr<IMFRateControl> ClockRate;
    RxComPtr<IMFMediaType> AudioType;
    std::deque<MeFrame> Frames;
    DWORD VideoIndex = MAXDWORD;
    DWORD AudioIndex = MAXDWORD;
    MeClockState ClockState = MeClockStopped;
    ULONG AudioRequests = 0;
    BOOLEAN VideoEnd = FALSE;
    BOOLEAN AudioEnd = FALSE;
    BOOLEAN AudioDrained = FALSE;
    LONGLONG AudioSkipUntil = 0;
    LONGLONG VideoSkipUntil = -1;
    LONGLONG FrameDuration = 333333;
    LONGLONG PlayedFrom = -1;
    ULONGLONG LastTimeUpdate = 0;
    float AppliedRate = 1.0f;

    /* Presentation, guarded by OutputLock */
    MeBlitter Blitter;
    MFARGB TransferBorder = { 0, 0, 0, 255 };
    RxComPtr<ID3D11Device> OutputDevice;
    RxComPtr<ID3D11Texture2D> Upload;
    RxComPtr<IDXGISwapChain1> SwapChain;
    HANDLE SurfaceHandle = nullptr;
    UINT SwapWidth = 0;
    UINT SwapHeight = 0;
};
