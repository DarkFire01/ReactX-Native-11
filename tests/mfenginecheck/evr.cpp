/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     EVR scenarios: the media sink in a media session, the mixer, the presenter and the exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfenginecheck.hpp"

#include <d3d9.h>
#include <dxva2api.h>
#include <evr.h>
#include <evr9.h>
#include <strmif.h>
#include <amvideo.h>
#include <uuids.h>
#include <stdio.h>

typedef HRESULT (WINAPI* PMC_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);
typedef HRESULT (STDAPICALLTYPE* PMC_RENDERER_ACTIVATE)(HWND, IMFActivate**);
typedef HRESULT (STDAPICALLTYPE* PMC_CREATE_RENDERER)(REFIID, void**);
typedef HRESULT (STDAPICALLTYPE* PMC_CREATE_MIXER)(IUnknown*, REFIID, REFIID, void**);
typedef HRESULT (STDAPICALLTYPE* PMC_CREATE_PRESENTER)(IUnknown*, REFIID, REFIID, void**);
typedef HRESULT (STDAPICALLTYPE* PMC_SAMPLE_FROM_SURFACE)(IUnknown*, IMFSample**);
typedef HRESULT (STDAPICALLTYPE* PMC_MIXER_AND_PRESENTER)(IUnknown*, IUnknown*, REFIID, void**, REFIID, void**);

static HMODULE McEvrModule;
static HMODULE McMfModule;

static
FARPROC
McEvrExport(
    _In_z_ PCSTR Name)
{
    if (McEvrModule == nullptr)
        McEvrModule = LoadLibraryW(McRuntimeModule(L"evr.dll").c_str());
    return McEvrModule != nullptr ? GetProcAddress(McEvrModule, Name) : nullptr;
}

/*
 * The EVR media sink lives in mf.dll and builds its mixer and presenter through evr.dll. The runtime's
 * evr.dll is loaded first, so the sink's delay load of EVR.dll binds to it.
 */
static
FARPROC
McRendererExport(
    _In_z_ PCSTR Name)
{
    McEvrExport("DllGetClassObject");
    if (McMfModule == nullptr)
        McMfModule = LoadLibraryW(L"mf.dll");
    return McMfModule != nullptr ? GetProcAddress(McMfModule, Name) : nullptr;
}

/* Names the module an interface's code lives in, to show which presenter the sink picked */
static
VOID
McNoteOwner(
    _In_z_ PCSTR What,
    _In_ IUnknown* Object)
{
    WCHAR Path[MAX_PATH] = L"?";
    HMODULE Module = nullptr;
    void** Table = *reinterpret_cast<void***>(Object);

    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(Table[0]), &Module))
    {
        GetModuleFileNameW(Module, Path, _countof(Path));
    }
    McNote("%s from %S", What, Path);
}

static
HRESULT
McEvrClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object)
{
    ComPtr<IClassFactory> Factory;
    PMC_GET_CLASS_OBJECT GetClassObject = reinterpret_cast<PMC_GET_CLASS_OBJECT>(McEvrExport("DllGetClassObject"));
    HRESULT hr;

    *Object = nullptr;
    if (GetClassObject == nullptr)
        return E_NOINTERFACE;
    hr = GetClassObject(Clsid, IID_PPV_ARGS(&Factory));
    if (SUCCEEDED(hr))
        hr = Factory->CreateInstance(nullptr, Iid, Object);
    return hr;
}

static
VOID
McEvrQi(
    _In_z_ PCSTR Owner,
    _In_ IUnknown* Object,
    _In_ REFIID Iid,
    _In_z_ PCSTR Name)
{
    ComPtr<IUnknown> Face;
    HRESULT hr = Object->QueryInterface(Iid, reinterpret_cast<void**>(Face.GetAddressOf()));

    McLog("%s QI %s = %s", Owner, Name, McHr(hr));
}

#define MC_EVR_QI(Owner, Object, Iface) McEvrQi(Owner, Object, __uuidof(Iface), #Iface)

static
VOID
McTestExports(VOID)
{
    static const PCSTR Names[] = {
        "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer",
        "MFConvertColorInfoFromDXVA", "MFConvertColorInfoToDXVA", "MFConvertFromFP16Array", "MFConvertToFP16Array",
        "MFCopyImage", "MFCreateDXSurfaceBuffer", "MFCreateVideoMediaType", "MFCreateVideoMediaTypeFromBitMapInfoHeader",
        "MFCreateVideoMediaTypeFromSubtype", "MFCreateVideoMediaTypeFromVideoInfoHeader",
        "MFCreateVideoMediaTypeFromVideoInfoHeader2", "MFCreateVideoMixer", "MFCreateVideoMixerAndPresenter",
        "MFCreateVideoOTA", "MFCreateVideoPresenter", "MFCreateVideoPresenter2", "MFCreateVideoSampleAllocator",
        "MFCreateVideoSampleFromSurface", "MFGetPlaneSize", "MFGetStrideForBitmapInfoHeader",
        "MFGetUncompressedVideoFormat", "MFInitVideoFormat", "MFInitVideoFormat_RGB", "MFIsFormatYUV" };
    UINT Index;

    McSection("evrexports");
    for (Index = 0; Index < _countof(Names); Index++)
        McLog("%s %s", Names[Index], McEvrExport(Names[Index]) != nullptr ? "present" : "missing");
}

static
VOID
McTestObjects(VOID)
{
    PMC_CREATE_MIXER CreateMixer = reinterpret_cast<PMC_CREATE_MIXER>(McEvrExport("MFCreateVideoMixer"));
    PMC_CREATE_PRESENTER CreatePresenter = reinterpret_cast<PMC_CREATE_PRESENTER>(McEvrExport("MFCreateVideoPresenter"));
    PMC_SAMPLE_FROM_SURFACE SampleFromSurface =
        reinterpret_cast<PMC_SAMPLE_FROM_SURFACE>(McEvrExport("MFCreateVideoSampleFromSurface"));
    PMC_MIXER_AND_PRESENTER MixerAndPresenter =
        reinterpret_cast<PMC_MIXER_AND_PRESENTER>(McEvrExport("MFCreateVideoMixerAndPresenter"));
    ComPtr<IMFTransform> Mixer;
    ComPtr<IMFVideoPresenter> Presenter;
    ComPtr<IMFSample> Sample;
    ComPtr<IUnknown> Object;
    HRESULT hr;

    McSection("evrobjects");
    hr = McEvrClassObject(CLSID_MFVideoMixer9, IID_PPV_ARGS(&Mixer));
    McLog("CLSID_MFVideoMixer9 = %s", McHr(hr));
    if (SUCCEEDED(hr))
    {
        DWORD InputMinimum = 7;
        DWORD InputMaximum = 7;
        DWORD OutputMinimum = 7;
        DWORD OutputMaximum = 7;
        DWORD Inputs = 7;
        DWORD Outputs = 7;
        DWORD InputIds[4] = {};
        DWORD OutputIds[4] = {};
        MFT_INPUT_STREAM_INFO InputInfo = {};
        MFT_OUTPUT_STREAM_INFO OutputInfo = {};
        ComPtr<IMFAttributes> Attributes;
        ComPtr<IMFMediaType> Type;
        IID DeviceId = GUID_NULL;
        ComPtr<IMFVideoDeviceID> Device;

        MC_EVR_QI("mixer", Mixer.Get(), IMFTransform);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoDeviceID);
        MC_EVR_QI("mixer", Mixer.Get(), IMFTopologyServiceLookupClient);
        MC_EVR_QI("mixer", Mixer.Get(), IMFGetService);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoMixerControl);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoMixerControl2);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoProcessor);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoMixerBitmap);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoPositionMapper);
        MC_EVR_QI("mixer", Mixer.Get(), IMFAttributes);
        MC_EVR_QI("mixer", Mixer.Get(), IMFQualityAdvise);
        MC_EVR_QI("mixer", Mixer.Get(), IMFVideoPresenter);
        MC_EVR_QI("mixer", Mixer.Get(), IMFMediaEventGenerator);

        hr = Mixer->GetStreamLimits(&InputMinimum, &InputMaximum, &OutputMinimum, &OutputMaximum);
        McLog("GetStreamLimits = %s %lu %lu %lu %lu", McHr(hr), InputMinimum, InputMaximum, OutputMinimum, OutputMaximum);
        hr = Mixer->GetStreamCount(&Inputs, &Outputs);
        McLog("GetStreamCount = %s %lu %lu", McHr(hr), Inputs, Outputs);
        hr = Mixer->GetStreamIDs(4, InputIds, 4, OutputIds);
        McLog("GetStreamIDs = %s %lu %lu", McHr(hr), InputIds[0], OutputIds[0]);
        hr = Mixer->GetInputStreamInfo(0, &InputInfo);
        McLog("GetInputStreamInfo = %s flags=0x%lX", McHr(hr), InputInfo.dwFlags);
        hr = Mixer->GetOutputStreamInfo(0, &OutputInfo);
        McLog("GetOutputStreamInfo = %s flags=0x%lX", McHr(hr), OutputInfo.dwFlags);
        hr = Mixer->GetAttributes(&Attributes);
        McLog("GetAttributes = %s", McHr(hr));
        if (Attributes != nullptr)
        {
            UINT32 Value = 7;

            McLog("MF_SA_D3D_AWARE = %s %u", McHr(Attributes->GetUINT32(MF_SA_D3D_AWARE, &Value)), Value);
        }
        hr = Mixer->GetInputAvailableType(0, 0, &Type);
        McLog("GetInputAvailableType = %s", McHr(hr));
        Type.Reset();
        hr = Mixer->GetOutputAvailableType(0, 0, &Type);
        McLog("GetOutputAvailableType = %s", McHr(hr));
        Type.Reset();
        hr = Mixer->GetInputCurrentType(0, &Type);
        McLog("GetInputCurrentType = %s", McHr(hr));
        Type.Reset();
        hr = Mixer->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        McLog("ProcessMessage(flush) = %s", McHr(hr));
        hr = Mixer->AddInputStreams(1, InputIds);
        McLog("AddInputStreams(0) = %s", McHr(hr));
        InputIds[0] = 5;
        hr = Mixer->AddInputStreams(1, InputIds);
        McLog("AddInputStreams(5) = %s", McHr(hr));
        hr = Mixer->GetStreamCount(&Inputs, &Outputs);
        McLog("GetStreamCount = %s %lu %lu", McHr(hr), Inputs, Outputs);
        hr = Mixer->DeleteInputStream(5);
        McLog("DeleteInputStream(5) = %s", McHr(hr));
        hr = Mixer->DeleteInputStream(0);
        McLog("DeleteInputStream(0) = %s", McHr(hr));
        if (SUCCEEDED(Mixer.As(&Device)))
        {
            hr = Device->GetDeviceID(&DeviceId);
            McLog("GetDeviceID = %s %s", McHr(hr), DeviceId == __uuidof(IDirect3DDevice9) ? "IDirect3DDevice9" : "other");
        }
    }

    hr = McEvrClassObject(CLSID_MFVideoPresenter9, IID_PPV_ARGS(&Presenter));
    McLog("CLSID_MFVideoPresenter9 = %s", McHr(hr));
    if (SUCCEEDED(hr))
    {
        ComPtr<IMFVideoDisplayControl> Display;
        ComPtr<IMFMediaType> Type;
        SIZE Native = { 7, 7 };
        SIZE Aspect = { 7, 7 };
        DWORD Mode = 7;
        HWND Window = reinterpret_cast<HWND>(1);
        COLORREF Color = 7;
        DWORD Preferences = 7;
        BOOL Fullscreen = 7;

        MC_EVR_QI("presenter", Presenter.Get(), IMFVideoPresenter);
        MC_EVR_QI("presenter", Presenter.Get(), IMFClockStateSink);
        MC_EVR_QI("presenter", Presenter.Get(), IMFVideoDeviceID);
        MC_EVR_QI("presenter", Presenter.Get(), IMFTopologyServiceLookupClient);
        MC_EVR_QI("presenter", Presenter.Get(), IMFVideoDisplayControl);
        MC_EVR_QI("presenter", Presenter.Get(), IMFGetService);
        MC_EVR_QI("presenter", Presenter.Get(), IMFRateSupport);
        MC_EVR_QI("presenter", Presenter.Get(), IMFVideoPositionMapper);
        McEvrQi("presenter", Presenter.Get(), IID_IQualProp, "IQualProp");
        MC_EVR_QI("presenter", Presenter.Get(), IMFQualityAdvise);
        MC_EVR_QI("presenter", Presenter.Get(), IMFAttributes);
        MC_EVR_QI("presenter", Presenter.Get(), IMFTransform);

        hr = Presenter->GetCurrentMediaType(reinterpret_cast<IMFVideoMediaType**>(Type.GetAddressOf()));
        McLog("GetCurrentMediaType = %s", McHr(hr));
        hr = Presenter->ProcessMessage(MFVP_MESSAGE_FLUSH, 0);
        McLog("ProcessMessage(flush) = %s", McHr(hr));
        hr = Presenter->ProcessMessage(MFVP_MESSAGE_INVALIDATEMEDIATYPE, 0);
        McLog("ProcessMessage(invalidate) = %s", McHr(hr));
        if (SUCCEEDED(Presenter.As(&Display)))
        {
            hr = Display->GetNativeVideoSize(&Native, &Aspect);
            McLog("GetNativeVideoSize = %s %ld %ld %ld %ld", McHr(hr), Native.cx, Native.cy, Aspect.cx, Aspect.cy);
            hr = Display->GetAspectRatioMode(&Mode);
            McLog("GetAspectRatioMode = %s %lu", McHr(hr), Mode);
            hr = Display->GetVideoWindow(&Window);
            McLog("GetVideoWindow = %s %p", McHr(hr), Window);
            hr = Display->GetBorderColor(&Color);
            McLog("GetBorderColor = %s 0x%08lX", McHr(hr), Color);
            hr = Display->GetRenderingPrefs(&Preferences);
            McLog("GetRenderingPrefs = %s 0x%lX", McHr(hr), Preferences);
            hr = Display->GetFullscreen(&Fullscreen);
            McLog("GetFullscreen = %s %d", McHr(hr), Fullscreen);
            hr = Display->SetAspectRatioMode(0x10);
            McLog("SetAspectRatioMode(0x10) = %s", McHr(hr));
            hr = Display->SetVideoWindow(reinterpret_cast<HWND>(0x1234));
            McLog("SetVideoWindow(bad) = %s", McHr(hr));
            hr = Display->RepaintVideo();
            McLog("RepaintVideo = %s", McHr(hr));
        }
    }

    if (CreateMixer != nullptr)
    {
        Object.Reset();
        hr = CreateMixer(nullptr, __uuidof(IDirect3DDevice9), IID_PPV_ARGS(&Object));
        McLog("MFCreateVideoMixer = %s", McHr(hr));
        Object.Reset();
        hr = CreateMixer(nullptr, IID_IUnknown, IID_PPV_ARGS(&Object));
        McLog("MFCreateVideoMixer(IUnknown device) = %s", McHr(hr));
        Object.Reset();
    }
    if (CreatePresenter != nullptr)
    {
        hr = CreatePresenter(nullptr, __uuidof(IDirect3DDevice9), IID_PPV_ARGS(&Object));
        McLog("MFCreateVideoPresenter = %s", McHr(hr));
        Object.Reset();
    }
    if (MixerAndPresenter != nullptr)
    {
        ComPtr<IUnknown> Second;

        hr = MixerAndPresenter(nullptr, nullptr, IID_IMFTransform, reinterpret_cast<void**>(Object.GetAddressOf()),
                               __uuidof(IMFVideoPresenter), reinterpret_cast<void**>(Second.GetAddressOf()));
        McLog("MFCreateVideoMixerAndPresenter = %s", McHr(hr));
        Object.Reset();
    }
    if (SampleFromSurface != nullptr)
    {
        ComPtr<IMFDesiredSample> Desired;
        ComPtr<IMFTrackedSample> Tracked;
        LONGLONG Time = 7;
        LONGLONG Duration = 7;
        DWORD Buffers = 7;

        hr = SampleFromSurface(nullptr, &Sample);
        McLog("MFCreateVideoSampleFromSurface(null) = %s", McHr(hr));
        if (Sample != nullptr)
        {
            MC_EVR_QI("sample", Sample.Get(), IMFDesiredSample);
            MC_EVR_QI("sample", Sample.Get(), IMFTrackedSample);
            MC_EVR_QI("sample", Sample.Get(), IMFAttributes);
            hr = Sample->GetBufferCount(&Buffers);
            McLog("GetBufferCount = %s %lu", McHr(hr), Buffers);
            if (SUCCEEDED(Sample.As(&Desired)))
            {
                hr = Desired->GetDesiredSampleTimeAndDuration(&Time, &Duration);
                McLog("GetDesiredSampleTimeAndDuration = %s", McHr(hr));
                Desired->SetDesiredSampleTimeAndDuration(10, 20);
                hr = Desired->GetDesiredSampleTimeAndDuration(&Time, &Duration);
                McLog("GetDesiredSampleTimeAndDuration = %s %lld %lld", McHr(hr), Time, Duration);
                Desired->Clear();
                hr = Desired->GetDesiredSampleTimeAndDuration(&Time, &Duration);
                McLog("after Clear = %s", McHr(hr));
            }
            if (SUCCEEDED(Sample.As(&Tracked)))
            {
                hr = Tracked->SetAllocator(nullptr, nullptr);
                McLog("SetAllocator(null) = %s", McHr(hr));
            }
        }
    }

    Object.Reset();
    hr = McEvrClassObject(CLSID_EnhancedVideoRenderer, IID_PPV_ARGS(&Object));
    McLog("CLSID_EnhancedVideoRenderer = %s", McHr(hr));
    if (SUCCEEDED(hr))
    {
        MC_EVR_QI("filter", Object.Get(), IBaseFilter);
        MC_EVR_QI("filter", Object.Get(), IMFGetService);
        MC_EVR_QI("filter", Object.Get(), IEVRFilterConfig);
        MC_EVR_QI("filter", Object.Get(), IMFVideoRenderer);
        MC_EVR_QI("filter", Object.Get(), IAMFilterMiscFlags);
        McEvrQi("filter", Object.Get(), IID_IQualProp, "IQualProp");
        MC_EVR_QI("filter", Object.Get(), IPersistStream);
        MC_EVR_QI("filter", Object.Get(), IMediaSeeking);
        MC_EVR_QI("filter", Object.Get(), IKsPropertySet);
    }
}

static
PCSTR
McSessionEventName(
    _In_ MediaEventType Type)
{
    static __declspec(thread) CHAR Number[24];

    switch (Type)
    {
        case MESessionTopologySet: return "MESessionTopologySet";
        case MESessionTopologiesCleared: return "MESessionTopologiesCleared";
        case MESessionStarted: return "MESessionStarted";
        case MESessionPaused: return "MESessionPaused";
        case MESessionStopped: return "MESessionStopped";
        case MESessionClosed: return "MESessionClosed";
        case MESessionEnded: return "MESessionEnded";
        case MESessionRateChanged: return "MESessionRateChanged";
        case MESessionScrubSampleComplete: return "MESessionScrubSampleComplete";
        case MESessionCapabilitiesChanged: return "MESessionCapabilitiesChanged";
        case MESessionTopologyStatus: return "MESessionTopologyStatus";
        case MESessionNotifyPresentationTime: return "MESessionNotifyPresentationTime";
        case MENewPresentation: return "MENewPresentation";
        case MEEndOfPresentation: return "MEEndOfPresentation";
        case MESessionStreamSinkFormatChanged: return "MESessionStreamSinkFormatChanged";
        case MEVideoCaptureDeviceRemoved: return "MEVideoCaptureDeviceRemoved";
        case MEError: return "MEError";
        case MEQualityNotify: return "MEQualityNotify";
        default:
            sprintf_s(Number, "event%lu", static_cast<ULONG>(Type));
            return Number;
    }
}

static
LRESULT
CALLBACK
McEvrWindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    return DefWindowProcW(Window, Message, WParam, LParam);
}

/* Pulls session events until one of the given type, logging each */
static
BOOLEAN
McSessionWait(
    _In_ IMFMediaSession* Session,
    _In_ MediaEventType Until,
    _In_ DWORD Milliseconds)
{
    ULONGLONG Start = GetTickCount64();

    for (;;)
    {
        ComPtr<IMFMediaEvent> Event;
        MediaEventType Type = MEUnknown;
        HRESULT Status = S_OK;
        MSG Message;
        HRESULT hr;

        while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        hr = Session->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event);
        if (hr == MF_E_NO_EVENTS_AVAILABLE)
        {
            if (GetTickCount64() - Start >= Milliseconds)
            {
                if (Until != MEUnknown)
                    McLog("timed out waiting for %s", McSessionEventName(Until));
                return FALSE;
            }
            Sleep(5);
            continue;
        }
        if (FAILED(hr))
        {
            McLog("GetEvent = %s", McHr(hr));
            return FALSE;
        }
        Event->GetType(&Type);
        Event->GetStatus(&Status);
        if (Type == MESessionTopologyStatus)
        {
            UINT32 TopologyStatus = 0;

            Event->GetUINT32(MF_EVENT_TOPOLOGY_STATUS, &TopologyStatus);
            McLog("  %s %s status=%u", McSessionEventName(Type), McHr(Status), TopologyStatus);
        }
        else if (Type == MESessionCapabilitiesChanged || Type == MESessionNotifyPresentationTime ||
                 Type == MEQualityNotify)
        {
            McNote("  %s %s", McSessionEventName(Type), McHr(Status));
        }
        else
        {
            McLog("  %s %s", McSessionEventName(Type), McHr(Status));
        }
        if (Type == Until)
            return TRUE;
        if (Type == MEError)
            return FALSE;
    }
}

static
HRESULT
McBuildTopology(
    _In_ IMFMediaSource* Source,
    _In_ IMFPresentationDescriptor* Descriptor,
    _In_ IMFActivate* Renderer,
    _Out_ ComPtr<IMFTopology>& Topology)
{
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    hr = MFCreateTopology(&Topology);
    if (SUCCEEDED(hr))
        hr = Descriptor->GetStreamDescriptorCount(&Count);
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        ComPtr<IMFStreamDescriptor> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFTopologyNode> SourceNode;
        ComPtr<IMFTopologyNode> OutputNode;
        GUID Major = GUID_NULL;
        BOOL Selected = FALSE;

        hr = Descriptor->GetStreamDescriptorByIndex(Index, &Selected, &Stream);
        if (SUCCEEDED(hr))
            hr = Stream->GetMediaTypeHandler(&Handler);
        if (SUCCEEDED(hr))
            hr = Handler->GetMajorType(&Major);
        if (FAILED(hr))
            break;
        if (Major != MFMediaType_Video)
        {
            Descriptor->DeselectStream(Index);
            continue;
        }
        Descriptor->SelectStream(Index);

        hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &SourceNode);
        if (SUCCEEDED(hr))
            hr = SourceNode->SetUnknown(MF_TOPONODE_SOURCE, Source);
        if (SUCCEEDED(hr))
            hr = SourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, Descriptor);
        if (SUCCEEDED(hr))
            hr = SourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, Stream.Get());
        if (SUCCEEDED(hr))
            hr = Topology->AddNode(SourceNode.Get());
        if (SUCCEEDED(hr))
            hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &OutputNode);
        if (SUCCEEDED(hr))
            hr = OutputNode->SetObject(Renderer);
        if (SUCCEEDED(hr))
            hr = Topology->AddNode(OutputNode.Get());
        if (SUCCEEDED(hr))
            hr = SourceNode->ConnectOutput(0, OutputNode.Get(), 0);
    }
    return hr;
}

/* Windows sometimes returns a later frame than the scrubbed one, so a scrub image only has its shape compared */
static
VOID
McDumpCurrentImage(
    _In_ IMFVideoDisplayControl* Display,
    _In_z_ PCSTR Name,
    _In_ BOOLEAN ComparePixels)
{
    BITMAPINFOHEADER Header = {};
    BYTE* Dib = nullptr;
    DWORD Size = 0;
    LONGLONG Time = 0;
    HRESULT hr;

    Header.biSize = sizeof(Header);
    hr = Display->GetCurrentImage(&Header, &Dib, &Size, &Time);
    McLog("GetCurrentImage = %s %ldx%ld bpp=%u size=%lu", McHr(hr), Header.biWidth, Header.biHeight, Header.biBitCount,
          Size);
    McNote("image time %lld", Time);
    if (ComparePixels && SUCCEEDED(hr) && Dib != nullptr && Header.biBitCount == 32 && Header.biWidth > 0)
    {
        UINT Width = static_cast<UINT>(Header.biWidth);
        UINT Height = static_cast<UINT>(Header.biHeight < 0 ? -Header.biHeight : Header.biHeight);
        std::vector<BYTE> Pixels((SIZE_T)Width * Height * 4);
        UINT Row;

        /* Positive heights are bottom up; flip so both runtimes compare the same way */
        for (Row = 0; Row < Height; Row++)
        {
            UINT SourceRow = Header.biHeight > 0 ? Height - 1 - Row : Row;

            memcpy(&Pixels[(SIZE_T)Row * Width * 4], Dib + (SIZE_T)SourceRow * Width * 4, (SIZE_T)Width * 4);
        }
        for (SIZE_T Index = 3; Index < Pixels.size(); Index += 4)
            Pixels[Index] = 0xFF;
        McDumpFrame(Name, Width, Height, Pixels.data(), Width * 4);
    }
    CoTaskMemFree(Dib);
}

static
VOID
McTestSession(VOID)
{
    PMC_RENDERER_ACTIVATE CreateActivate =
        reinterpret_cast<PMC_RENDERER_ACTIVATE>(McRendererExport("MFCreateVideoRendererActivate"));
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IUnknown> SourceObject;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFPresentationDescriptor> Descriptor;
    ComPtr<IMFActivate> Renderer;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFMediaSession> Session;
    ComPtr<IMFVideoDisplayControl> Display;
    ComPtr<IMFRateControl> RateControl;
    ComPtr<IMFMediaSink> Sink;
    MF_OBJECT_TYPE ObjectType = MF_OBJECT_INVALID;
    WNDCLASSW Class = {};
    PROPVARIANT Start;
    HWND Window;
    HRESULT hr;

    McSection("evrsession");
    if (CreateActivate == nullptr)
    {
        McLog("MFCreateVideoRendererActivate missing");
        return;
    }

    Class.lpfnWndProc = McEvrWindowProc;
    Class.hInstance = GetModuleHandleW(nullptr);
    Class.lpszClassName = L"McEvrWindow";
    RegisterClassW(&Class);
    Window = CreateWindowExW(0, Class.lpszClassName, L"mfenginecheck evr", WS_OVERLAPPEDWINDOW, 0, 0, 656, 399,
                             nullptr, nullptr, Class.hInstance, nullptr);

    hr = MFCreateSourceResolver(&Resolver);
    if (SUCCEEDED(hr))
        hr = Resolver->CreateObjectFromURL(McRun.AvClip.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &ObjectType,
                                           &SourceObject);
    if (SUCCEEDED(hr))
        hr = SourceObject.As(&Source);
    if (SUCCEEDED(hr))
        hr = Source->CreatePresentationDescriptor(&Descriptor);
    if (SUCCEEDED(hr))
        hr = CreateActivate(Window, &Renderer);
    McLog("MFCreateVideoRendererActivate = %s", McHr(hr));
    if (SUCCEEDED(hr))
    {
        UINT32 Value = 7;
        GUID Clsid = GUID_NULL;

        McLog("activate MF_ACTIVATE_VIDEO_WINDOW = %s",
              McHr(Renderer->GetUINT64(MF_ACTIVATE_VIDEO_WINDOW, reinterpret_cast<UINT64*>(&Value))));
        McLog("activate MF_ACTIVATE_CUSTOM_VIDEO_MIXER_CLSID = %s",
              McHr(Renderer->GetGUID(MF_ACTIVATE_CUSTOM_VIDEO_MIXER_CLSID, &Clsid)));
        McLog("activate MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_FLAGS = %s",
              McHr(Renderer->GetUINT32(MF_ACTIVATE_CUSTOM_VIDEO_PRESENTER_FLAGS, &Value)));
        hr = Renderer->ActivateObject(IID_PPV_ARGS(&Sink));
        McLog("ActivateObject = %s", McHr(hr));
    }
    if (Sink != nullptr)
    {
        ComPtr<IMFStreamSink> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFMediaType> Type;
        DWORD Characteristics = 0;
        DWORD Count = 0;
        DWORD Identifier = 7;
        DWORD Types = 7;

        MC_EVR_QI("sink", Sink.Get(), IMFMediaSink);
        MC_EVR_QI("sink", Sink.Get(), IMFVideoRenderer);
        MC_EVR_QI("sink", Sink.Get(), IMFGetService);
        MC_EVR_QI("sink", Sink.Get(), IMFClockStateSink);
        MC_EVR_QI("sink", Sink.Get(), IMFMediaSinkPreroll);
        MC_EVR_QI("sink", Sink.Get(), IMFMediaEventGenerator);
        MC_EVR_QI("sink", Sink.Get(), IMFAttributes);
        MC_EVR_QI("sink", Sink.Get(), IMFRateSupport);
        MC_EVR_QI("sink", Sink.Get(), IMFTopologyServiceLookup);
        MC_EVR_QI("sink", Sink.Get(), IMFVideoDisplayControl);
        MC_EVR_QI("sink", Sink.Get(), IMFQualityAdvise);
        hr = Sink->GetCharacteristics(&Characteristics);
        McLog("GetCharacteristics = %s 0x%lX", McHr(hr), Characteristics);
        hr = Sink->GetStreamSinkCount(&Count);
        McLog("GetStreamSinkCount = %s %lu", McHr(hr), Count);
        hr = Sink->GetStreamSinkByIndex(0, &Stream);
        McLog("GetStreamSinkByIndex(0) = %s", McHr(hr));
        if (Stream != nullptr)
        {
            MC_EVR_QI("stream", Stream.Get(), IMFStreamSink);
            MC_EVR_QI("stream", Stream.Get(), IMFMediaTypeHandler);
            MC_EVR_QI("stream", Stream.Get(), IMFGetService);
            MC_EVR_QI("stream", Stream.Get(), IMFAttributes);
            hr = Stream->GetIdentifier(&Identifier);
            McLog("GetIdentifier = %s %lu", McHr(hr), Identifier);
            hr = Stream->GetMediaTypeHandler(&Handler);
            if (SUCCEEDED(hr))
            {
                GUID Major = GUID_NULL;

                hr = Handler->GetMediaTypeCount(&Types);
                McLog("GetMediaTypeCount = %s %lu", McHr(hr), Types);
                hr = Handler->GetMajorType(&Major);
                McLog("GetMajorType = %s %s", McHr(hr), Major == MFMediaType_Video ? "video" : "other");
                hr = Handler->GetCurrentMediaType(&Type);
                McLog("GetCurrentMediaType = %s", McHr(hr));
            }
        }
        hr = Sink->AddStreamSink(1, nullptr, &Stream);
        McLog("AddStreamSink(1) = %s", McHr(hr));
        hr = Sink->GetStreamSinkCount(&Count);
        McLog("GetStreamSinkCount = %s %lu", McHr(hr), Count);
        hr = Sink->RemoveStreamSink(1);
        McLog("RemoveStreamSink(1) = %s", McHr(hr));
        hr = Sink->RemoveStreamSink(0);
        McLog("RemoveStreamSink(0) = %s", McHr(hr));
        Stream.Reset();
        Renderer->ShutdownObject();
        Sink.Reset();
        Renderer.Reset();
        hr = CreateActivate(Window, &Renderer);
    }

    if (SUCCEEDED(hr))
        hr = McBuildTopology(Source.Get(), Descriptor.Get(), Renderer.Get(), Topology);
    if (SUCCEEDED(hr))
        hr = MFCreateMediaSession(nullptr, &Session);
    if (SUCCEEDED(hr))
        hr = Session->SetTopology(0, Topology.Get());
    McLog("SetTopology = %s", McHr(hr));
    if (FAILED(hr))
    {
        DestroyWindow(Window);
        return;
    }
    McSessionWait(Session.Get(), MESessionTopologyStatus, 5000);
    McSessionWait(Session.Get(), MESessionTopologyStatus, 5000);

    hr = MFGetService(Session.Get(), MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(&Display));
    McLog("MR_VIDEO_RENDER_SERVICE = %s", McHr(hr));
    if (Display != nullptr)
    {
        McNoteOwner("presenter", Display.Get());
        SIZE Native = {};
        SIZE Aspect = {};
        DWORD Mode = 7;
        HWND Video = nullptr;
        MFVideoNormalizedRect SourceRect = {};
        RECT Destination = {};
        DWORD Preferences = 7;
        COLORREF Color = 7;

        hr = Display->GetNativeVideoSize(&Native, &Aspect);
        McLog("GetNativeVideoSize = %s %ldx%ld %ld:%ld", McHr(hr), Native.cx, Native.cy, Aspect.cx, Aspect.cy);
        hr = Display->GetAspectRatioMode(&Mode);
        McLog("GetAspectRatioMode = %s %lu", McHr(hr), Mode);
        hr = Display->GetVideoWindow(&Video);
        McLog("GetVideoWindow = %s %s", McHr(hr), Video == Window ? "ours" : "other");
        hr = Display->GetVideoPosition(&SourceRect, &Destination);
        McLog("GetVideoPosition = %s %.2f %.2f %.2f %.2f %ld %ld %ld %ld", McHr(hr), SourceRect.left, SourceRect.top,
              SourceRect.right, SourceRect.bottom, Destination.left, Destination.top, Destination.right, Destination.bottom);
        SetRect(&Destination, 0, 0, 640, 360);
        hr = Display->SetVideoPosition(nullptr, &Destination);
        McLog("SetVideoPosition = %s", McHr(hr));
        hr = Display->SetVideoPosition(nullptr, nullptr);
        McLog("SetVideoPosition(null) = %s", McHr(hr));
        SetRect(&Destination, 10, 10, 5, 5);
        hr = Display->SetVideoPosition(nullptr, &Destination);
        McLog("SetVideoPosition(inverted) = %s", McHr(hr));
        SetRect(&Destination, 0, 0, 640, 360);
        Display->SetVideoPosition(nullptr, &Destination);
        hr = Display->GetVideoPosition(&SourceRect, &Destination);
        McLog("GetVideoPosition = %s %.2f %.2f %.2f %.2f %ld %ld %ld %ld", McHr(hr), SourceRect.left, SourceRect.top,
              SourceRect.right, SourceRect.bottom, Destination.left, Destination.top, Destination.right, Destination.bottom);
        hr = Display->GetRenderingPrefs(&Preferences);
        McLog("GetRenderingPrefs = %s 0x%lX", McHr(hr), Preferences);
        hr = Display->GetBorderColor(&Color);
        McLog("GetBorderColor = %s 0x%08lX", McHr(hr), Color);
    }

    PropVariantInit(&Start);
    hr = Session->Start(&GUID_NULL, &Start);
    McLog("Start = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionStarted, 5000);
    McSessionWait(Session.Get(), MEUnknown, 800);
    hr = Session->Pause();
    McLog("Pause = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionPaused, 5000);

    hr = MFGetService(Session.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateControl));
    if (SUCCEEDED(hr))
        hr = RateControl->SetRate(FALSE, 0.0f);
    McLog("SetRate(0) = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionRateChanged, 5000);
    Start.vt = VT_I8;
    Start.hVal.QuadPart = 20000000;
    hr = Session->Start(&GUID_NULL, &Start);
    McLog("Start(2s) = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionStarted, 5000);
    McSessionWait(Session.Get(), MESessionScrubSampleComplete, 3000);
    if (Display != nullptr)
        McDumpCurrentImage(Display.Get(), "evrscrub", FALSE);

    if (RateControl != nullptr)
    {
        hr = RateControl->SetRate(FALSE, 1.0f);
        McLog("SetRate(1) = %s", McHr(hr));
        McSessionWait(Session.Get(), MESessionRateChanged, 5000);
    }
    Start.hVal.QuadPart = 35000000;
    hr = Session->Start(&GUID_NULL, &Start);
    McLog("Start(3.5s) = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionStarted, 5000);
    McSessionWait(Session.Get(), MESessionEnded, 5000);
    if (Display != nullptr)
        McDumpCurrentImage(Display.Get(), "evrlast", TRUE);

    hr = Session->Stop();
    McLog("Stop = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionStopped, 5000);
    hr = Session->Close();
    McLog("Close = %s", McHr(hr));
    McSessionWait(Session.Get(), MESessionClosed, 5000);
    Display.Reset();
    RateControl.Reset();
    Source->Shutdown();
    Session->Shutdown();
    Renderer->ShutdownObject();
    DestroyWindow(Window);
}

VOID
McRunEvr(VOID)
{
    if (McWant("evrexports"))
        McTestExports();
    if (McWant("evrobjects"))
        McTestObjects();
    if (McWant("evrsession"))
        McTestSession();
}
