/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Default EVR presenter: owns the Direct3D 9 device, schedules mixed pictures and presents them to the window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "evr.hpp"

#include <float.h>
#include <uuids.h>

/* Surfaces the mixer can fill ahead of the clock, plus the one on screen */
#define EV_POOL_SIZE 4

/* Pictures due within this much of the clock are shown now */
#define EV_PRESENT_EARLY 50000

enum EvRenderState
{
    EvStopped,
    EvStarted,
    EvPaused,
};

class EvPresenter final : public IMFVideoPresenter,
                          public IMFVideoDeviceID,
                          public IMFTopologyServiceLookupClient,
                          public IMFVideoDisplayControl,
                          public IMFGetService,
                          public IMFRateSupport,
                          public IMFVideoPositionMapper,
                          public IQualProp,
                          public IMFQualityAdvise
{
public:
    EvPresenter();
    ~EvPresenter();

    HRESULT
    Initialize(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IMFClockStateSink */
    HRESULT STDMETHODCALLTYPE OnClockStart(_In_ MFTIME SystemTime, _In_ LONGLONG StartOffset) override;
    HRESULT STDMETHODCALLTYPE OnClockStop(_In_ MFTIME SystemTime) override;
    HRESULT STDMETHODCALLTYPE OnClockPause(_In_ MFTIME SystemTime) override;
    HRESULT STDMETHODCALLTYPE OnClockRestart(_In_ MFTIME SystemTime) override;
    HRESULT STDMETHODCALLTYPE OnClockSetRate(_In_ MFTIME SystemTime, _In_ float NewRate) override;

    /* IMFVideoPresenter */
    HRESULT STDMETHODCALLTYPE ProcessMessage(_In_ MFVP_MESSAGE_TYPE Message, _In_ ULONG_PTR Param) override;
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(_Outptr_ IMFVideoMediaType** Type) override;

    /* IMFVideoDeviceID */
    HRESULT STDMETHODCALLTYPE GetDeviceID(_Out_ IID* DeviceId) override;

    /* IMFTopologyServiceLookupClient */
    HRESULT STDMETHODCALLTYPE InitServicePointers(_In_ IMFTopologyServiceLookup* Lookup) override;
    HRESULT STDMETHODCALLTYPE ReleaseServicePointers(VOID) override;

    /* IMFVideoDisplayControl */
    HRESULT STDMETHODCALLTYPE GetNativeVideoSize(_Inout_opt_ SIZE* Native, _Inout_opt_ SIZE* Aspect) override;
    HRESULT STDMETHODCALLTYPE GetIdealVideoSize(_Inout_opt_ SIZE* Minimum, _Inout_opt_ SIZE* Maximum) override;
    HRESULT STDMETHODCALLTYPE SetVideoPosition(_In_opt_ const MFVideoNormalizedRect* Source, _In_opt_ const LPRECT Destination) override;
    HRESULT STDMETHODCALLTYPE GetVideoPosition(_Out_ MFVideoNormalizedRect* Source, _Out_ LPRECT Destination) override;
    HRESULT STDMETHODCALLTYPE SetAspectRatioMode(_In_ DWORD Mode) override;
    HRESULT STDMETHODCALLTYPE GetAspectRatioMode(_Out_ DWORD* Mode) override;
    HRESULT STDMETHODCALLTYPE SetVideoWindow(_In_ HWND Window) override;
    HRESULT STDMETHODCALLTYPE GetVideoWindow(_Out_ HWND* Window) override;
    HRESULT STDMETHODCALLTYPE RepaintVideo(VOID) override;
    HRESULT STDMETHODCALLTYPE GetCurrentImage(_Inout_ BITMAPINFOHEADER* Header, _Outptr_result_bytebuffer_(*Size) BYTE** Dib,
                                              _Out_ DWORD* Size, _Inout_opt_ LONGLONG* Time) override;
    HRESULT STDMETHODCALLTYPE SetBorderColor(_In_ COLORREF Color) override;
    HRESULT STDMETHODCALLTYPE GetBorderColor(_Out_ COLORREF* Color) override;
    HRESULT STDMETHODCALLTYPE SetRenderingPrefs(_In_ DWORD Prefs) override;
    HRESULT STDMETHODCALLTYPE GetRenderingPrefs(_Out_ DWORD* Prefs) override;
    HRESULT STDMETHODCALLTYPE SetFullscreen(_In_ BOOL Fullscreen) override;
    HRESULT STDMETHODCALLTYPE GetFullscreen(_Out_ BOOL* Fullscreen) override;

    /* IMFGetService */
    HRESULT STDMETHODCALLTYPE GetService(_In_ REFGUID Service, _In_ REFIID Riid, _Outptr_ LPVOID* Object) override;

    /* IMFRateSupport */
    HRESULT STDMETHODCALLTYPE GetSlowestRate(_In_ MFRATE_DIRECTION Direction, _In_ BOOL Thin, _Out_ float* Rate) override;
    HRESULT STDMETHODCALLTYPE GetFastestRate(_In_ MFRATE_DIRECTION Direction, _In_ BOOL Thin, _Out_ float* Rate) override;
    HRESULT STDMETHODCALLTYPE IsRateSupported(_In_ BOOL Thin, _In_ float Rate, _Inout_opt_ float* Nearest) override;

    /* IMFVideoPositionMapper */
    HRESULT STDMETHODCALLTYPE MapOutputCoordinateToInputStream(_In_ float OutputX, _In_ float OutputY, _In_ DWORD OutputId,
                                                               _In_ DWORD InputId, _Out_ float* InputX,
                                                               _Out_ float* InputY) override;

    /* IQualProp */
    HRESULT STDMETHODCALLTYPE get_FramesDroppedInRenderer(_Out_ int* Frames) override;
    HRESULT STDMETHODCALLTYPE get_FramesDrawn(_Out_ int* Frames) override;
    HRESULT STDMETHODCALLTYPE get_AvgFrameRate(_Out_ int* Rate) override;
    HRESULT STDMETHODCALLTYPE get_Jitter(_Out_ int* Jitter) override;
    HRESULT STDMETHODCALLTYPE get_AvgSyncOffset(_Out_ int* Offset) override;
    HRESULT STDMETHODCALLTYPE get_DevSyncOffset(_Out_ int* Offset) override;

    /* IMFQualityAdvise */
    HRESULT STDMETHODCALLTYPE SetDropMode(_In_ MF_QUALITY_DROP_MODE Mode) override;
    HRESULT STDMETHODCALLTYPE SetQualityLevel(_In_ MF_QUALITY_LEVEL Level) override;
    HRESULT STDMETHODCALLTYPE GetDropMode(_Out_ MF_QUALITY_DROP_MODE* Mode) override;
    HRESULT STDMETHODCALLTYPE GetQualityLevel(_Out_ MF_QUALITY_LEVEL* Level) override;
    HRESULT STDMETHODCALLTYPE DropTime(_In_ LONGLONG Amount) override;

private:
    static DWORD WINAPI SchedulerThread(_In_ LPVOID Context);
    VOID SchedulerLoop(VOID);
    DWORD PresentDue(VOID);
    VOID PullFromMixer(VOID);
    VOID Deliver(_In_ IMFSample* Sample);
    VOID PresentSample(_In_ IMFSample* Sample);
    VOID ShowSample(_In_ IMFSample* Sample);
    VOID Flush(VOID);
    VOID CheckEndOfStream(VOID);
    VOID Notify(_In_ long Code, _In_ LONG_PTR Param1, _In_ LONG_PTR Param2);
    HRESULT NegotiateType(VOID);
    HRESULT CreatePool(_In_ UINT32 Width, _In_ UINT32 Height);
    VOID DefaultDestination(VOID);
    VOID BeginScrub(VOID);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    HANDLE Scheduler = nullptr;
    HANDLE Wake = nullptr;
    BOOLEAN Quit = FALSE;

    RxComPtr<IDirect3D9Ex> Direct3D;
    RxComPtr<IDirect3DDevice9Ex> Device;
    RxComPtr<IDirect3DDeviceManager9> Manager;
    RxComPtr<IDirect3DSwapChain9> SwapChain;
    UINT SwapWidth = 0;
    UINT SwapHeight = 0;

    RxComPtr<IMFClock> Clock;
    RxComPtr<IMFTransform> Mixer;
    RxComPtr<IMediaEventSink> EventSink;
    RxComPtr<IMFMediaType> MediaType;
    std::vector<RxComPtr<IMFSample>> Free;
    std::deque<RxComPtr<IMFSample>> Scheduled;
    RxComPtr<IMFSample> Shown;

    EvRenderState State = EvStopped;
    float Rate = 1.0f;
    BOOLEAN MixerHasOutput = FALSE;
    BOOLEAN EndOfStream = FALSE;
    BOOLEAN ScrubPending = FALSE;
    BOOLEAN FreshShown = FALSE;
    DWORD StepCount = 0;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 ParX = 1;
    UINT32 ParY = 1;
    UINT32 FrameRateNumerator = 0;
    UINT32 FrameRateDenominator = 0;

    HWND Window = nullptr;
    MFVideoNormalizedRect SourceRect = { 0.0f, 0.0f, 1.0f, 1.0f };
    RECT DestinationRect = {};
    BOOLEAN HasDestination = FALSE;
    DWORD AspectMode = MFVideoARMode_PreservePicture | MFVideoARMode_PreservePixel;
    COLORREF Border = RGB(0, 0, 0);
    DWORD RenderingPrefs = 0;
    BOOL Fullscreen = FALSE;
    MF_QUALITY_DROP_MODE DropMode = MF_DROP_MODE_NONE;
    MF_QUALITY_LEVEL QualityLevel = MF_QUALITY_NORMAL;
    LONG FramesDrawn = 0;
    LONG FramesDropped = 0;
};

EvPresenter::EvPresenter()
{
    InitializeCriticalSection(&Lock);
    EvModuleLock();
}

EvPresenter::~EvPresenter()
{
    if (Scheduler != nullptr)
    {
        EnterCriticalSection(&Lock);
        Quit = TRUE;
        LeaveCriticalSection(&Lock);
        SetEvent(Wake);
        WaitForSingleObject(Scheduler, INFINITE);
        CloseHandle(Scheduler);
    }
    if (Wake != nullptr)
        CloseHandle(Wake);
    Scheduled.clear();
    Free.clear();
    Shown.Reset();
    SwapChain.Reset();
    DeleteCriticalSection(&Lock);
    EvModuleUnlock();
}

/* The presenter owns the device; the mixer and decoder reach it through the device manager it hands out */
HRESULT
EvPresenter::Initialize(VOID)
{
    D3DPRESENT_PARAMETERS Parameters = {};
    UINT Token = 0;
    HRESULT hr;

    hr = Direct3DCreate9Ex(D3D_SDK_VERSION, Direct3D.Put());
    if (FAILED(hr))
        return hr;
    Parameters.Windowed = TRUE;
    Parameters.SwapEffect = D3DSWAPEFFECT_COPY;
    Parameters.BackBufferWidth = 1;
    Parameters.BackBufferHeight = 1;
    Parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    Parameters.hDeviceWindow = GetDesktopWindow();
    Parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = Direct3D->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, GetDesktopWindow(),
                                  D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED | D3DCREATE_FPU_PRESERVE,
                                  &Parameters, nullptr, Device.Put());
    if (FAILED(hr))
        return hr;
    hr = EvCreateDeviceManager(&Token, Manager.Put());
    if (SUCCEEDED(hr))
        hr = Manager->ResetDevice(Device.Get(), Token);
    if (FAILED(hr))
        return hr;

    Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (Wake == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    Scheduler = CreateThread(nullptr, 0, SchedulerThread, this, 0, nullptr);
    if (Scheduler == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == __uuidof(IMFVideoPresenter) || Riid == __uuidof(IMFClockStateSink))
        *Object = static_cast<IMFVideoPresenter*>(this);
    else if (Riid == __uuidof(IMFVideoDeviceID))
        *Object = static_cast<IMFVideoDeviceID*>(this);
    else if (Riid == __uuidof(IMFTopologyServiceLookupClient))
        *Object = static_cast<IMFTopologyServiceLookupClient*>(this);
    else if (Riid == __uuidof(IMFVideoDisplayControl))
        *Object = static_cast<IMFVideoDisplayControl*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFRateSupport))
        *Object = static_cast<IMFRateSupport*>(this);
    else if (Riid == __uuidof(IMFVideoPositionMapper))
        *Object = static_cast<IMFVideoPositionMapper*>(this);
    else if (Riid == IID_IQualProp)
        *Object = static_cast<IQualProp*>(this);
    else if (Riid == __uuidof(IMFQualityAdvise))
        *Object = static_cast<IMFQualityAdvise*>(this);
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
EvPresenter::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
EvPresenter::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

DWORD
WINAPI
EvPresenter::SchedulerThread(
    _In_ LPVOID Context)
{
    static_cast<EvPresenter*>(Context)->SchedulerLoop();
    return 0;
}

VOID
EvPresenter::SchedulerLoop(VOID)
{
    DWORD Delay = INFINITE;

    for (;;)
    {
        WaitForSingleObject(Wake, Delay);
        EnterCriticalSection(&Lock);
        if (Quit)
        {
            LeaveCriticalSection(&Lock);
            return;
        }
        if (MixerHasOutput)
            PullFromMixer();
        Delay = PresentDue();
        CheckEndOfStream();
        LeaveCriticalSection(&Lock);
    }
}

VOID
EvPresenter::Notify(
    _In_ long Code,
    _In_ LONG_PTR Param1,
    _In_ LONG_PTR Param2)
{
    if (EventSink.Get() != nullptr)
        EventSink->Notify(Code, Param1, Param2);
}

/* Shows the picture and keeps it for repaints and GetCurrentImage, returning the one it replaces to the pool */
VOID
EvPresenter::PresentSample(
    _In_ IMFSample* Sample)
{
    ShowSample(Sample);
    if (Shown.Get() != nullptr && Shown.Get() != Sample)
        Free.push_back(Shown);
    Shown = Sample;
    FreshShown = TRUE;
    FramesDrawn++;
}

/* Letterboxes the picture into the destination rectangle of the video window */
VOID
EvPresenter::ShowSample(
    _In_ IMFSample* Sample)
{
    RxComPtr<IDirect3DSurface9> Surface;
    RxComPtr<IDirect3DSurface9> BackBuffer;
    D3DSURFACE_DESC Desc;
    RECT Client;
    RECT Source;
    RECT Target;
    HRESULT hr;

    if (Window == nullptr || !GetClientRect(Window, &Client) || Client.right <= 0 || Client.bottom <= 0)
        return;
    if (FAILED(EvSampleSurface(Sample, Surface.Put())))
        return;

    EvDeviceLock Locked(Manager.Get());
    if (FAILED(Locked.Status()))
        return;

    if (SwapChain.Get() == nullptr || SwapWidth != static_cast<UINT>(Client.right) || SwapHeight != static_cast<UINT>(Client.bottom))
    {
        D3DPRESENT_PARAMETERS Parameters = {};

        SwapChain.Reset();
        Parameters.Windowed = TRUE;
        Parameters.SwapEffect = D3DSWAPEFFECT_COPY;
        Parameters.hDeviceWindow = Window;
        Parameters.BackBufferWidth = Client.right;
        Parameters.BackBufferHeight = Client.bottom;
        Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
        Parameters.BackBufferCount = 1;
        Parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        hr = Locked.Device->CreateAdditionalSwapChain(&Parameters, SwapChain.Put());
        if (FAILED(hr))
        {
            RX_TRACE(L"video swapchain failed 0x%08lX", hr);
            return;
        }
        SwapWidth = Client.right;
        SwapHeight = Client.bottom;
    }
    if (FAILED(SwapChain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, BackBuffer.Put())))
        return;

    Surface->GetDesc(&Desc);
    Source.left = static_cast<LONG>(SourceRect.left * Desc.Width);
    Source.top = static_cast<LONG>(SourceRect.top * Desc.Height);
    Source.right = static_cast<LONG>(SourceRect.right * Desc.Width);
    Source.bottom = static_cast<LONG>(SourceRect.bottom * Desc.Height);
    Target = HasDestination ? DestinationRect : Client;

    if (AspectMode & MFVideoARMode_PreservePicture)
    {
        LONGLONG PictureWidth = static_cast<LONGLONG>(Source.right - Source.left) * ParX;
        LONGLONG PictureHeight = static_cast<LONGLONG>(Source.bottom - Source.top) * ParY;
        LONGLONG BoxWidth = Target.right - Target.left;
        LONGLONG BoxHeight = Target.bottom - Target.top;

        if (PictureWidth > 0 && PictureHeight > 0 && BoxWidth > 0 && BoxHeight > 0)
        {
            if (PictureWidth * BoxHeight > BoxWidth * PictureHeight)
            {
                LONG Fitted = static_cast<LONG>(BoxWidth * PictureHeight / PictureWidth);

                Target.top += static_cast<LONG>((BoxHeight - Fitted) / 2);
                Target.bottom = Target.top + Fitted;
            }
            else
            {
                LONG Fitted = static_cast<LONG>(BoxHeight * PictureWidth / PictureHeight);

                Target.left += static_cast<LONG>((BoxWidth - Fitted) / 2);
                Target.right = Target.left + Fitted;
            }
        }
    }

    Locked.Device->ColorFill(BackBuffer.Get(), nullptr, D3DCOLOR_XRGB(GetRValue(Border), GetGValue(Border), GetBValue(Border)));
    IntersectRect(&Target, &Target, &Client);
    if (!IsRectEmpty(&Target) && !IsRectEmpty(&Source))
        Locked.Device->StretchRect(Surface.Get(), &Source, BackBuffer.Get(), &Target, D3DTEXF_LINEAR);
    BackBuffer.Reset();
    SwapChain->Present(nullptr, nullptr, nullptr, nullptr, 0);
}

/* A picture from the mixer: stepping and scrubbing show it right away, the clock schedules the rest */
VOID
EvPresenter::Deliver(
    _In_ IMFSample* Sample)
{
    LONGLONG Time = 0;

    if (StepCount != 0)
    {
        StepCount--;
        if (StepCount != 0)
        {
            Free.push_back(Sample);
            FramesDropped++;
            return;
        }
        PresentSample(Sample);

        /* A step taken while scrubbing completes the scrub */
        if (Rate == 0.0f)
        {
            ScrubPending = FALSE;
            Sample->GetSampleTime(&Time);
            Notify(EC_SCRUB_TIME, static_cast<LONG_PTR>(static_cast<DWORD>(Time)), static_cast<LONG_PTR>(Time >> 32));
        }
        else
        {
            Notify(EC_STEP_COMPLETE, FALSE, 0);
        }
        return;
    }
    /* Scrubbing shows the first picture after the start and holds it */
    if (State == EvStarted && Rate == 0.0f)
    {
        if (!ScrubPending)
        {
            Free.push_back(Sample);
            return;
        }
        ScrubPending = FALSE;
        PresentSample(Sample);
        Sample->GetSampleTime(&Time);
        Notify(EC_SCRUB_TIME, static_cast<LONG_PTR>(static_cast<DWORD>(Time)), static_cast<LONG_PTR>(Time >> 32));
        return;
    }
    /* Before the clock runs only the first picture after a flush is shown; the rest wait for their time */
    if (State != EvStarted && !FreshShown)
    {
        PresentSample(Sample);
        return;
    }
    Scheduled.push_back(Sample);
}

/* A scrub completes with the picture prerolled since the last flush, or with the next one to arrive */
VOID
EvPresenter::BeginScrub(VOID)
{
    LONGLONG Time = 0;

    if (!FreshShown || Shown.Get() == nullptr)
    {
        ScrubPending = TRUE;
        return;
    }
    ScrubPending = FALSE;
    Shown->GetSampleTime(&Time);
    Notify(EC_SCRUB_TIME, static_cast<LONG_PTR>(static_cast<DWORD>(Time)), static_cast<LONG_PTR>(Time >> 32));
}

/* Fills free surfaces from the mixer until it runs out of input */
VOID
EvPresenter::PullFromMixer(VOID)
{
    BOOLEAN Delivered = FALSE;

    while (Mixer.Get() != nullptr && MediaType.Get() != nullptr && !Free.empty())
    {
        RxComPtr<IMFSample> Sample = Free.back();
        MFT_OUTPUT_DATA_BUFFER Buffer = {};
        DWORD Status = 0;
        HRESULT hr;

        Buffer.pSample = Sample.Get();
        hr = Mixer->ProcessOutput(0, 1, &Buffer, &Status);
        if (Buffer.pEvents != nullptr)
            Buffer.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
        {
            MixerHasOutput = FALSE;
            break;
        }
        if (FAILED(hr))
        {
            RX_TRACE(L"mixer output failed 0x%08lX", hr);
            MixerHasOutput = FALSE;
            break;
        }
        Free.pop_back();
        Deliver(Sample.Get());
        Delivered = TRUE;
    }

    /* The scheduler only needs waking for new pictures, a full pool waits for the next one due */
    if (Delivered)
        SetEvent(Wake);
}

/* Presents what is due, drops what fell more than a frame behind, and says how long to sleep */
DWORD
EvPresenter::PresentDue(VOID)
{
    while (!Scheduled.empty())
    {
        RxComPtr<IMFSample> Head = Scheduled.front();
        LONGLONG Time = 0;
        LONGLONG Duration = 0;
        LONGLONG Now = 0;
        MFTIME System = 0;
        LONGLONG Ahead;

        if (State != EvStarted || Rate <= 0.0f || Clock.Get() == nullptr)
        {
            if (State == EvStarted)
            {
                Scheduled.pop_front();
                PresentSample(Head.Get());
                continue;
            }
            return INFINITE;
        }

        Head->GetSampleTime(&Time);
        Head->GetSampleDuration(&Duration);
        Clock->GetCorrelatedTime(0, &Now, &System);
        Ahead = static_cast<LONGLONG>((Time - Now) / Rate);
        if (Ahead > EV_PRESENT_EARLY)
            return static_cast<DWORD>(std::max<LONGLONG>((Ahead - EV_PRESENT_EARLY) / 10000, 1));

        Scheduled.pop_front();
        if (Ahead < -std::max<LONGLONG>(Duration, 333333) && !Scheduled.empty())
        {
            Free.push_back(Head);
            FramesDropped++;
            continue;
        }
        PresentSample(Head.Get());
    }
    if (MixerHasOutput && !Free.empty())
        return 0;
    return State == EvStarted ? 10 : INFINITE;
}

VOID
EvPresenter::Flush(VOID)
{
    while (!Scheduled.empty())
    {
        Free.push_back(Scheduled.front());
        Scheduled.pop_front();
    }
}

/* Once the stream has ended and every picture is out, the renderer is told the presentation is complete */
VOID
EvPresenter::CheckEndOfStream(VOID)
{
    if (!EndOfStream || MixerHasOutput || !Scheduled.empty())
        return;
    EndOfStream = FALSE;
    Notify(EC_COMPLETE, S_OK, 0);
}

HRESULT
EvPresenter::CreatePool(
    _In_ UINT32 PoolWidth,
    _In_ UINT32 PoolHeight)
{
    RxComPtr<IDirectXVideoProcessorService> Service;
    IDirect3DSurface9* Surfaces[EV_POOL_SIZE] = {};
    HANDLE Handle = nullptr;
    UINT Index;
    HRESULT hr;

    Free.clear();
    Scheduled.clear();
    Shown.Reset();
    hr = Manager->OpenDeviceHandle(&Handle);
    if (SUCCEEDED(hr))
    {
        hr = Manager->GetVideoService(Handle, IID_PPV_ARGS(Service.Put()));
        Manager->CloseDeviceHandle(Handle);
    }
    if (SUCCEEDED(hr))
    {
        hr = Service->CreateSurface(PoolWidth, PoolHeight, EV_POOL_SIZE - 1, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, 0,
                                    DXVA2_VideoProcessorRenderTarget, Surfaces, nullptr);
    }
    for (Index = 0; Index < EV_POOL_SIZE; Index++)
    {
        RxComPtr<IMFSample> Sample;

        if (SUCCEEDED(hr))
            hr = EvCreateVideoSample(Surfaces[Index], Sample.Put());
        if (SUCCEEDED(hr))
            Free.push_back(Sample);
        if (Surfaces[Index] != nullptr)
            Surfaces[Index]->Release();
    }
    if (FAILED(hr))
        Free.clear();
    return hr;
}

/* Picks the mixer's first RGB output type and allocates surfaces for it */
HRESULT
EvPresenter::NegotiateType(VOID)
{
    DWORD Index;
    HRESULT hr;

    if (Mixer.Get() == nullptr)
        return MF_E_INVALIDREQUEST;

    for (Index = 0;; Index++)
    {
        RxComPtr<IMFMediaType> Offer;
        GUID Subtype = GUID_NULL;
        UINT32 OfferWidth = 0;
        UINT32 OfferHeight = 0;

        hr = Mixer->GetOutputAvailableType(0, Index, Offer.Put());
        if (FAILED(hr))
            return hr;
        Offer->GetGUID(MF_MT_SUBTYPE, &Subtype);
        if (Subtype != MFVideoFormat_RGB32 && Subtype != MFVideoFormat_ARGB32)
            continue;
        if (FAILED(Mixer->SetOutputType(0, Offer.Get(), MFT_SET_TYPE_TEST_ONLY)))
            continue;
        MFGetAttributeSize(Offer.Get(), MF_MT_FRAME_SIZE, &OfferWidth, &OfferHeight);
        hr = CreatePool(OfferWidth, OfferHeight);
        if (SUCCEEDED(hr))
            hr = Mixer->SetOutputType(0, Offer.Get(), 0);
        if (FAILED(hr))
            return hr;

        MediaType = Offer;
        Width = OfferWidth;
        Height = OfferHeight;
        if (FAILED(MFGetAttributeRatio(Offer.Get(), MF_MT_PIXEL_ASPECT_RATIO, &ParX, &ParY)) || ParX == 0 || ParY == 0)
        {
            ParX = 1;
            ParY = 1;
        }
        FrameRateNumerator = 0;
        FrameRateDenominator = 0;
        MFGetAttributeRatio(Offer.Get(), MF_MT_FRAME_RATE, &FrameRateNumerator, &FrameRateDenominator);
        return S_OK;
    }
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::ProcessMessage(
    _In_ MFVP_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    HRESULT hr = S_OK;

    EnterCriticalSection(&Lock);
    switch (Message)
    {
        case MFVP_MESSAGE_FLUSH:
            Flush();
            FreshShown = FALSE;
            break;

        case MFVP_MESSAGE_INVALIDATEMEDIATYPE:
            hr = NegotiateType();
            break;

        case MFVP_MESSAGE_PROCESSINPUTNOTIFY:
            if (Mixer.Get() == nullptr || MediaType.Get() == nullptr)
            {
                hr = MF_E_INVALIDREQUEST;
                break;
            }
            MixerHasOutput = TRUE;
            PullFromMixer();
            break;

        case MFVP_MESSAGE_BEGINSTREAMING:
        case MFVP_MESSAGE_ENDSTREAMING:
            break;

        case MFVP_MESSAGE_ENDOFSTREAM:
            EndOfStream = TRUE;
            SetEvent(Wake);
            break;

        case MFVP_MESSAGE_STEP:
            if (LOWORD(Param) == 0)
            {
                hr = E_INVALIDARG;
                break;
            }
            StepCount = static_cast<DWORD>(Param);
            Flush();
            break;

        case MFVP_MESSAGE_CANCELSTEP:
            if (StepCount != 0)
            {
                StepCount = 0;
                Notify(EC_STEP_COMPLETE, TRUE, 0);
            }
            break;

        default:
            hr = E_INVALIDARG;
            break;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetCurrentMediaType(
    _Outptr_ IMFVideoMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    EnterCriticalSection(&Lock);
    if (MediaType.Get() == nullptr)
        hr = MF_E_NOT_INITIALIZED;
    else
        hr = MediaType->QueryInterface(IID_PPV_ARGS(Type));
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::OnClockStart(
    _In_ MFTIME SystemTime,
    _In_ LONGLONG StartOffset)
{
    EnterCriticalSection(&Lock);
    if (StartOffset != PRESENTATION_CURRENT_POSITION)
        Flush();
    State = EvStarted;
    if (Rate == 0.0f)
        BeginScrub();
    if (MixerHasOutput)
        PullFromMixer();
    SetEvent(Wake);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::OnClockStop(
    _In_ MFTIME SystemTime)
{
    EnterCriticalSection(&Lock);
    State = EvStopped;
    Flush();
    FreshShown = FALSE;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::OnClockPause(
    _In_ MFTIME SystemTime)
{
    EnterCriticalSection(&Lock);
    State = EvPaused;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::OnClockRestart(
    _In_ MFTIME SystemTime)
{
    EnterCriticalSection(&Lock);
    State = EvStarted;
    if (Rate == 0.0f)
        BeginScrub();
    SetEvent(Wake);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::OnClockSetRate(
    _In_ MFTIME SystemTime,
    _In_ float NewRate)
{
    EnterCriticalSection(&Lock);
    if (Rate == 0.0f && NewRate != 0.0f)
        Flush();
    Rate = NewRate;
    ScrubPending = FALSE;
    if (NewRate == 0.0f && State == EvStarted)
        BeginScrub();
    SetEvent(Wake);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetDeviceID(
    _Out_ IID* DeviceId)
{
    if (DeviceId == nullptr)
        return E_POINTER;
    *DeviceId = __uuidof(IDirect3DDevice9);
    return S_OK;
}

/* Takes the clock, the mixer and the renderer's event sink from the EVR */
HRESULT
STDMETHODCALLTYPE
EvPresenter::InitServicePointers(
    _In_ IMFTopologyServiceLookup* Lookup)
{
    RxComPtr<IMFClock> NewClock;
    RxComPtr<IMFTransform> NewMixer;
    RxComPtr<IMediaEventSink> NewSink;
    RxComPtr<IMFVideoDeviceID> MixerDevice;
    IID DeviceId = GUID_NULL;
    DWORD Objects;
    HRESULT hr;

    if (Lookup == nullptr)
        return E_POINTER;
    Objects = 1;
    Lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL, 0, MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(NewClock.Put()), &Objects);
    Objects = 1;
    hr = Lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL, 0, MR_VIDEO_MIXER_SERVICE, IID_PPV_ARGS(NewMixer.Put()), &Objects);
    if (SUCCEEDED(hr) && SUCCEEDED(NewMixer->QueryInterface(IID_PPV_ARGS(MixerDevice.Put()))) &&
        SUCCEEDED(MixerDevice->GetDeviceID(&DeviceId)) && DeviceId != __uuidof(IDirect3DDevice9))
    {
        hr = MF_E_INVALIDREQUEST;
    }
    if (SUCCEEDED(hr))
    {
        Objects = 1;
        hr = Lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL, 0, MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(NewSink.Put()), &Objects);
    }
    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&Lock);
    Clock = NewClock;
    Mixer = NewMixer;
    EventSink = NewSink;
    State = EvStopped;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::ReleaseServicePointers(VOID)
{
    RxComPtr<IMFClock> OldClock;
    RxComPtr<IMFTransform> OldMixer;
    RxComPtr<IMediaEventSink> OldSink;

    EnterCriticalSection(&Lock);
    State = EvStopped;
    Flush();
    MixerHasOutput = FALSE;
    EndOfStream = FALSE;
    OldClock = Clock;
    OldMixer = Mixer;
    OldSink = EventSink;
    Clock.Reset();
    Mixer.Reset();
    EventSink.Reset();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

static
LONG
EvGcd(
    _In_ LONG First,
    _In_ LONG Second)
{
    while (Second != 0)
    {
        LONG Rest = First % Second;

        First = Second;
        Second = Rest;
    }
    return First;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetNativeVideoSize(
    _Inout_opt_ SIZE* Native,
    _Inout_opt_ SIZE* Aspect)
{
    if (Native == nullptr && Aspect == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (Native != nullptr)
    {
        Native->cx = Width;
        Native->cy = Height;
    }
    if (Aspect != nullptr)
    {
        LONG Wide = static_cast<LONG>(Width * ParX);
        LONG High = static_cast<LONG>(Height * ParY);
        LONG Divisor = EvGcd(Wide, High);

        Aspect->cx = Divisor != 0 ? Wide / Divisor : 0;
        Aspect->cy = Divisor != 0 ? High / Divisor : 0;
    }
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetIdealVideoSize(
    _Inout_opt_ SIZE* Minimum,
    _Inout_opt_ SIZE* Maximum)
{
    if (Minimum == nullptr && Maximum == nullptr)
        return E_POINTER;
    if (Minimum != nullptr)
    {
        Minimum->cx = 1;
        Minimum->cy = 1;
    }
    if (Maximum != nullptr)
    {
        Maximum->cx = GetSystemMetrics(SM_CXSCREEN);
        Maximum->cy = GetSystemMetrics(SM_CYSCREEN);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetVideoPosition(
    _In_opt_ const MFVideoNormalizedRect* Source,
    _In_opt_ const LPRECT Destination)
{
    if (Source == nullptr && Destination == nullptr)
        return E_POINTER;
    if (Source != nullptr && (Source->left < 0 || Source->top < 0 || Source->right > 1 || Source->bottom > 1 ||
                              Source->left > Source->right || Source->top > Source->bottom))
    {
        return E_INVALIDARG;
    }
    if (Destination != nullptr && (Destination->left > Destination->right || Destination->top > Destination->bottom))
        return E_INVALIDARG;

    EnterCriticalSection(&Lock);
    if (Source != nullptr)
        SourceRect = *Source;
    if (Destination != nullptr)
    {
        DestinationRect = *Destination;
        HasDestination = TRUE;
    }
    if (Shown.Get() != nullptr)
        ShowSample(Shown.Get());
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetVideoPosition(
    _Out_ MFVideoNormalizedRect* Source,
    _Out_ LPRECT Destination)
{
    if (Source == nullptr || Destination == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Source = SourceRect;
    *Destination = DestinationRect;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetAspectRatioMode(
    _In_ DWORD Mode)
{
    if (Mode & ~MFVideoARMode_Mask)
        return E_INVALIDARG;
    EnterCriticalSection(&Lock);
    AspectMode = Mode;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetAspectRatioMode(
    _Out_ DWORD* Mode)
{
    if (Mode == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Mode = AspectMode;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

/* A new window starts out with the picture filling its client area */
VOID
EvPresenter::DefaultDestination(VOID)
{
    RECT Client;

    if (!HasDestination && Window != nullptr && GetClientRect(Window, &Client))
        DestinationRect = Client;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetVideoWindow(
    _In_ HWND NewWindow)
{
    if (!IsWindow(NewWindow))
        return E_INVALIDARG;
    EnterCriticalSection(&Lock);
    if (Window != NewWindow)
    {
        Window = NewWindow;
        SwapChain.Reset();
        SwapWidth = 0;
        SwapHeight = 0;
    }
    DefaultDestination();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetVideoWindow(
    _Out_ HWND* WindowOut)
{
    if (WindowOut == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *WindowOut = Window;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::RepaintVideo(VOID)
{
    EnterCriticalSection(&Lock);
    if (Shown.Get() != nullptr)
        ShowSample(Shown.Get());
    LeaveCriticalSection(&Lock);
    return S_OK;
}

/* Copies the picture on screen into a bottom up 32 bit DIB */
HRESULT
STDMETHODCALLTYPE
EvPresenter::GetCurrentImage(
    _Inout_ BITMAPINFOHEADER* Header,
    _Outptr_result_bytebuffer_(*Size) BYTE** Dib,
    _Out_ DWORD* Size,
    _Inout_opt_ LONGLONG* Time)
{
    RxComPtr<IDirect3DSurface9> Surface;
    RxComPtr<IDirect3DSurface9> Target;
    RxComPtr<IDirect3DSurface9> Readback;
    RxComPtr<IMFSample> Sample;
    D3DSURFACE_DESC Desc;
    D3DLOCKED_RECT Mapped;
    DWORD Bytes;
    UINT Row;
    HRESULT hr;

    if (Header == nullptr || Dib == nullptr || Size == nullptr)
        return E_POINTER;
    if (Header->biSize != sizeof(*Header))
        return E_INVALIDARG;
    *Dib = nullptr;
    *Size = 0;

    EnterCriticalSection(&Lock);
    Sample = Shown;
    LeaveCriticalSection(&Lock);
    if (Sample.Get() == nullptr)
        return E_FAIL;
    hr = EvSampleSurface(Sample.Get(), Surface.Put());
    if (FAILED(hr))
        return hr;
    Surface->GetDesc(&Desc);

    {
        EvDeviceLock Locked(Manager.Get());

        /* Video processor surfaces are copied into a plain render target before they can be read back */
        hr = Locked.Status();
        if (SUCCEEDED(hr))
            hr = Locked.Device->CreateRenderTarget(Desc.Width, Desc.Height, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                   Target.Put(), nullptr);
        if (SUCCEEDED(hr))
            hr = Locked.Device->StretchRect(Surface.Get(), nullptr, Target.Get(), nullptr, D3DTEXF_NONE);
        if (SUCCEEDED(hr))
            hr = Locked.Device->CreateOffscreenPlainSurface(Desc.Width, Desc.Height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM,
                                                            Readback.Put(), nullptr);
        if (SUCCEEDED(hr))
            hr = Locked.Device->GetRenderTargetData(Target.Get(), Readback.Get());
    }
    if (FAILED(hr))
        return hr;

    Bytes = Desc.Width * Desc.Height * 4;
    *Dib = static_cast<BYTE*>(CoTaskMemAlloc(Bytes));
    if (*Dib == nullptr)
        return E_OUTOFMEMORY;
    hr = Readback->LockRect(&Mapped, nullptr, D3DLOCK_READONLY);
    if (FAILED(hr))
    {
        CoTaskMemFree(*Dib);
        *Dib = nullptr;
        return hr;
    }
    for (Row = 0; Row < Desc.Height; Row++)
    {
        memcpy(*Dib + static_cast<SIZE_T>(Desc.Height - 1 - Row) * Desc.Width * 4,
               static_cast<const BYTE*>(Mapped.pBits) + static_cast<SIZE_T>(Row) * Mapped.Pitch, Desc.Width * 4);
    }
    Readback->UnlockRect();

    Header->biWidth = Desc.Width;
    Header->biHeight = Desc.Height;
    Header->biPlanes = 1;
    Header->biBitCount = 32;
    Header->biCompression = BI_RGB;
    Header->biSizeImage = Bytes;
    *Size = Bytes;
    if (Time != nullptr)
        Sample->GetSampleTime(Time);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetBorderColor(
    _In_ COLORREF Color)
{
    EnterCriticalSection(&Lock);
    Border = Color;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetBorderColor(
    _Out_ COLORREF* Color)
{
    if (Color == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Color = Border;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetRenderingPrefs(
    _In_ DWORD Prefs)
{
    if (Prefs & ~MFVideoRenderPrefs_Mask)
        return E_INVALIDARG;
    EnterCriticalSection(&Lock);
    RenderingPrefs = Prefs;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetRenderingPrefs(
    _Out_ DWORD* Prefs)
{
    if (Prefs == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Prefs = RenderingPrefs;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

/* Exclusive fullscreen is not offered; the setting is only remembered */
HRESULT
STDMETHODCALLTYPE
EvPresenter::SetFullscreen(
    _In_ BOOL NewFullscreen)
{
    EnterCriticalSection(&Lock);
    Fullscreen = NewFullscreen;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetFullscreen(
    _Out_ BOOL* FullscreenOut)
{
    if (FullscreenOut == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *FullscreenOut = Fullscreen;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Service == MR_VIDEO_RENDER_SERVICE)
    {
        if (Riid == __uuidof(IDirect3DDeviceManager9))
            return Manager->QueryInterface(Riid, Object);
        return QueryInterface(Riid, Object);
    }
    if (Service == MR_VIDEO_ACCELERATION_SERVICE)
        return Manager->QueryInterface(Riid, Object);
    return MF_E_UNSUPPORTED_SERVICE;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetSlowestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* SlowestRate)
{
    if (SlowestRate == nullptr)
        return E_POINTER;
    *SlowestRate = 0.0f;
    return S_OK;
}

/* Without thinning every picture has to fit in a refresh, so the display rate bounds playback speed */
HRESULT
STDMETHODCALLTYPE
EvPresenter::GetFastestRate(
    _In_ MFRATE_DIRECTION Direction,
    _In_ BOOL Thin,
    _Out_ float* FastestRate)
{
    D3DDISPLAYMODE Mode = {};
    float Fastest = FLT_MAX;

    if (FastestRate == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (!Thin && FrameRateNumerator != 0 && FrameRateDenominator != 0 &&
        SUCCEEDED(Direct3D->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &Mode)) && Mode.RefreshRate != 0)
    {
        Fastest = static_cast<float>(Mode.RefreshRate) * FrameRateDenominator / FrameRateNumerator;
    }
    LeaveCriticalSection(&Lock);
    *FastestRate = Direction == MFRATE_REVERSE ? -Fastest : Fastest;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::IsRateSupported(
    _In_ BOOL Thin,
    _In_ float Query,
    _Inout_opt_ float* Nearest)
{
    float Fastest = 0;
    HRESULT hr;

    hr = GetFastestRate(Query < 0 ? MFRATE_REVERSE : MFRATE_FORWARD, Thin, &Fastest);
    if (FAILED(hr))
        return hr;
    if (fabsf(Query) > fabsf(Fastest))
    {
        if (Nearest != nullptr)
            *Nearest = Fastest;
        return MF_E_UNSUPPORTED_RATE;
    }
    if (Nearest != nullptr)
        *Nearest = Query;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::MapOutputCoordinateToInputStream(
    _In_ float OutputX,
    _In_ float OutputY,
    _In_ DWORD OutputId,
    _In_ DWORD InputId,
    _Out_ float* InputX,
    _Out_ float* InputY)
{
    if (InputX == nullptr || InputY == nullptr)
        return E_POINTER;
    if (OutputId != 0 || InputId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    EnterCriticalSection(&Lock);
    *InputX = SourceRect.left + OutputX * (SourceRect.right - SourceRect.left);
    *InputY = SourceRect.top + OutputY * (SourceRect.bottom - SourceRect.top);
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_FramesDroppedInRenderer(
    _Out_ int* Frames)
{
    if (Frames == nullptr)
        return E_POINTER;
    *Frames = FramesDropped;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_FramesDrawn(
    _Out_ int* Frames)
{
    if (Frames == nullptr)
        return E_POINTER;
    *Frames = FramesDrawn;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_AvgFrameRate(
    _Out_ int* FrameRate)
{
    if (FrameRate == nullptr)
        return E_POINTER;
    *FrameRate = FrameRateDenominator != 0 ? static_cast<int>(100ULL * FrameRateNumerator / FrameRateDenominator) : 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_Jitter(
    _Out_ int* Jitter)
{
    if (Jitter == nullptr)
        return E_POINTER;
    *Jitter = 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_AvgSyncOffset(
    _Out_ int* Offset)
{
    if (Offset == nullptr)
        return E_POINTER;
    *Offset = 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::get_DevSyncOffset(
    _Out_ int* Offset)
{
    if (Offset == nullptr)
        return E_POINTER;
    *Offset = 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetDropMode(
    _In_ MF_QUALITY_DROP_MODE Mode)
{
    if (Mode > MF_DROP_MODE_5)
        return MF_E_NO_MORE_DROP_MODES;
    DropMode = Mode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::SetQualityLevel(
    _In_ MF_QUALITY_LEVEL Level)
{
    if (Level > MF_QUALITY_NORMAL_MINUS_5)
        return MF_E_NO_MORE_QUALITY_LEVELS;
    QualityLevel = Level;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetDropMode(
    _Out_ MF_QUALITY_DROP_MODE* Mode)
{
    if (Mode == nullptr)
        return E_POINTER;
    *Mode = DropMode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::GetQualityLevel(
    _Out_ MF_QUALITY_LEVEL* Level)
{
    if (Level == nullptr)
        return E_POINTER;
    *Level = QualityLevel;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvPresenter::DropTime(
    _In_ LONGLONG Amount)
{
    return MF_E_DROPTIME_NOT_SUPPORTED;
}

HRESULT
EvCreatePresenter(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    EvPresenter* Created = new (std::nothrow) EvPresenter();
    HRESULT hr;

    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (SUCCEEDED(hr))
        hr = Created->QueryInterface(Riid, Object);
    Created->Release();
    return hr;
}
