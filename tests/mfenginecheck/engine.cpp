/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media engine scenarios: events, states, durations and transferred frames
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfenginecheck.hpp"

#include <wincodec.h>
#include <audiosessiontypes.h>
#include <mmdeviceapi.h>
#include <math.h>
#include <stdio.h>
#include <mutex>

typedef HRESULT (WINAPI* PMC_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);

static
PCSTR
McEventName(
    _In_ DWORD Event)
{
    static const PCSTR Names[] = { "0", "LOADSTART", "PROGRESS", "SUSPEND", "ABORT", "ERROR", "EMPTIED", "STALLED",
                                   "PLAY", "PAUSE", "LOADEDMETADATA", "LOADEDDATA", "WAITING", "PLAYING", "CANPLAY",
                                   "CANPLAYTHROUGH", "SEEKING", "SEEKED", "TIMEUPDATE", "ENDED", "RATECHANGE",
                                   "DURATIONCHANGE", "VOLUMECHANGE" };
    static const PCSTR Extended[] = { "FORMATCHANGE", "PURGEQUEUEDEVENTS", "TIMELINE_MARKER", "BALANCECHANGE",
                                      "DOWNLOADCOMPLETE", "BUFFERINGSTARTED", "BUFFERINGENDED", "FRAMESTEPCOMPLETED",
                                      "NOTIFYSTABLESTATE", "FIRSTFRAMEREADY", "TRACKSCHANGE", "OPMINFO",
                                      "RESOURCELOST", "DELAYLOADEVENT_CHANGED", "STREAMRENDERINGERROR",
                                      "SUPPORTEDRATES_CHANGED", "AUDIOENDPOINTCHANGE" };
    static __declspec(thread) CHAR Number[16];

    if (Event < _countof(Names))
        return Names[Event];
    if (Event >= 1000 && Event - 1000 < _countof(Extended))
        return Extended[Event - 1000];
    sprintf_s(Number, "%lu", Event);
    return Number;
}

/* An event as the callback saw it, with the engine state at that moment */
struct McEvent
{
    DWORD Event;
    DWORD_PTR Param1;
    DWORD Param2;
    BOOLEAN Sync;
    USHORT ReadyState;
    USHORT NetworkState;
    BOOLEAN Paused;
    BOOLEAN Seeking;
    BOOLEAN Ended;
};

static DWORD McMainThread;
static volatile BOOLEAN McInCall;

class McNotify final : public IMFMediaEngineNotify
{
public:
    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void** Object) override
    {
        if (Iid == IID_IUnknown || Iid == __uuidof(IMFMediaEngineNotify))
        {
            *Object = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef() override
    {
        return InterlockedIncrement(&References);
    }

    ULONG
    STDMETHODCALLTYPE
    Release() override
    {
        ULONG Count = InterlockedDecrement(&References);

        if (Count == 0)
            delete this;
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    EventNotify(
        _In_ DWORD Event,
        _In_ DWORD_PTR Param1,
        _In_ DWORD Param2) override
    {
        McEvent Entry = {};
        IMFMediaEngine* Engine = Watched;

        Entry.Event = Event;
        Entry.Param1 = Param1;
        Entry.Param2 = Param2;
        Entry.Sync = GetCurrentThreadId() == McMainThread && McInCall;
        if (Engine != nullptr && Event != MF_MEDIA_ENGINE_EVENT_TIMEUPDATE)
        {
            Entry.ReadyState = Engine->GetReadyState();
            Entry.NetworkState = Engine->GetNetworkState();
            Entry.Paused = Engine->IsPaused() != FALSE;
            Entry.Seeking = Engine->IsSeeking() != FALSE;
            Entry.Ended = Engine->IsEnded() != FALSE;
        }

        std::lock_guard<std::mutex> Guard(Lock);
        Events.push_back(Entry);
        Seen.push_back(Event);
        return S_OK;
    }

    IMFMediaEngine* Watched = nullptr;
    std::mutex Lock;
    std::vector<McEvent> Events;
    std::vector<DWORD> Seen;

private:
    LONG References = 1;
};

/* One engine under test and the device it transfers frames with */
struct McEngine
{
    ComPtr<IMFMediaEngineClassFactory> Factory;
    ComPtr<IMFMediaEngine> Engine;
    ComPtr<IMFMediaEngineEx> Ex;
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<IMFDXGIDeviceManager> Manager;
    ComPtr<ID3D11Texture2D> Target;
    McNotify* Notify = nullptr;
    UINT Frames = 0;
    BOOLEAN Transfer = TRUE;
    BOOLEAN Tick = TRUE;

    ~McEngine()
    {
        if (Notify != nullptr)
        {
            Notify->Watched = nullptr;
            Notify->Release();
        }
    }
};

static HMODULE McEngineModule;

static
HRESULT
McGetFactory(
    _Out_ ComPtr<IMFMediaEngineClassFactory>& Factory)
{
    ComPtr<IClassFactory> ClassFactory;
    PMC_GET_CLASS_OBJECT GetClassObject;
    HRESULT hr;

    if (McEngineModule == nullptr)
        McEngineModule = LoadLibraryW(McRuntimeModule(L"mfmediaengine.dll").c_str());
    if (McEngineModule == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    GetClassObject = reinterpret_cast<PMC_GET_CLASS_OBJECT>(GetProcAddress(McEngineModule, "DllGetClassObject"));
    if (GetClassObject == nullptr)
        return E_NOINTERFACE;
    hr = GetClassObject(CLSID_MFMediaEngineClassFactory, IID_PPV_ARGS(&ClassFactory));
    if (SUCCEEDED(hr))
        hr = ClassFactory->CreateInstance(nullptr, IID_PPV_ARGS(&Factory));
    return hr;
}

static
VOID
McDrain(
    _In_ McEngine& Test)
{
    std::vector<McEvent> Events;

    {
        std::lock_guard<std::mutex> Guard(Test.Notify->Lock);
        Events.swap(Test.Notify->Events);
    }
    for (const McEvent& Entry : Events)
    {
        if (Entry.Event == MF_MEDIA_ENGINE_EVENT_TIMEUPDATE)
        {
            if (Entry.Sync)
                McLog("  event TIMEUPDATE sync");
            continue;
        }
        if (Entry.Event == MF_MEDIA_ENGINE_EVENT_ERROR)
        {
            McLog("  event ERROR %s code=%Iu hr=%s", Entry.Sync ? "sync" : "async", Entry.Param1, McHr(Entry.Param2));
            continue;
        }
        McLog("  event %s %s rs=%u ns=%u paused=%d seeking=%d ended=%d", McEventName(Entry.Event),
              Entry.Sync ? "sync" : "async", Entry.ReadyState, Entry.NetworkState, Entry.Paused, Entry.Seeking,
              Entry.Ended);
    }
}

static
BOOLEAN
McHasSeen(
    _In_ McEngine& Test,
    _In_ DWORD Event)
{
    std::lock_guard<std::mutex> Guard(Test.Notify->Lock);

    for (DWORD Entry : Test.Notify->Seen)
    {
        if (Entry == Event)
            return TRUE;
    }
    return FALSE;
}

static
VOID
McForget(
    _In_ McEngine& Test)
{
    std::lock_guard<std::mutex> Guard(Test.Notify->Lock);

    Test.Notify->Seen.clear();
}

static
VOID
McTransferTarget(
    _In_ McEngine& Test)
{
    D3D11_TEXTURE2D_DESC Desc;
    RECT Rect;
    MFARGB Border = { 0, 0, 0, 255 };

    if (Test.Target == nullptr)
        return;
    Test.Target->GetDesc(&Desc);
    SetRect(&Rect, 0, 0, Desc.Width, Desc.Height);
    Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, &Border);
}

/* Runs the frame loop an application would until the time passes or the event shows up */
static
BOOLEAN
McPump(
    _In_ McEngine& Test,
    _In_ DWORD Milliseconds,
    _In_ DWORD Until = 0)
{
    ULONGLONG Start = GetTickCount64();
    BOOLEAN Found = FALSE;

    for (;;)
    {
        LONGLONG Time;

        if (Until != 0 && McHasSeen(Test, Until))
        {
            Found = TRUE;
            break;
        }
        if (GetTickCount64() - Start >= Milliseconds)
            break;
        if (Test.Tick && Test.Engine->OnVideoStreamTick(&Time) == S_OK)
        {
            Test.Frames++;
            if (Test.Transfer)
                McTransferTarget(Test);
        }
        Sleep(8);
    }
    McDrain(Test);
    return Found;
}

/* Waits for an event, then lets the events that trail it arrive */
static
VOID
McWait(
    _In_ McEngine& Test,
    _In_ DWORD Event,
    _In_ DWORD Milliseconds = 5000)
{
    if (!McPump(Test, Milliseconds, Event))
        McLog("timed out waiting for %s", McEventName(Event));
    McPump(Test, 250);
}

#define MC_CALL(Test, Call) \
    do \
    { \
        HRESULT _McHr; \
        McInCall = TRUE; \
        _McHr = (Call); \
        McInCall = FALSE; \
        McLog("%s = %s", #Call, McHr(_McHr)); \
        McDrain(Test); \
    } while (0)

static
VOID
McState(
    _In_ McEngine& Test,
    _In_ BOOLEAN WithTime)
{
    IMFMediaEngine* Engine = Test.Engine.Get();

    McLog("state rs=%u ns=%u paused=%d seeking=%d ended=%d rate=%.2f default=%.2f", Engine->GetReadyState(),
          Engine->GetNetworkState(), Engine->IsPaused(), Engine->IsSeeking(), Engine->IsEnded(),
          Engine->GetPlaybackRate(), Engine->GetDefaultPlaybackRate());
    if (WithTime)
        McLog("time %.2f", Engine->GetCurrentTime());
    else
        McNote("time %.3f", Engine->GetCurrentTime());
}

static
HRESULT
McCreate(
    _Out_ McEngine& Test,
    _In_ BOOLEAN WithManager,
    _In_opt_ HWND Window,
    _In_ DWORD Flags)
{
    ComPtr<ID3D10Multithread> Multithread;
    ComPtr<IMFAttributes> Attributes;
    UINT Token = 0;
    HRESULT hr;

    McMainThread = GetCurrentThreadId();
    hr = McGetFactory(Test.Factory);
    if (FAILED(hr))
        return hr;

    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                           D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, &Test.Device, nullptr, &Test.Context);
    if (SUCCEEDED(hr) && SUCCEEDED(Test.Device.As(&Multithread)))
        Multithread->SetMultithreadProtected(TRUE);
    if (SUCCEEDED(hr) && WithManager)
        hr = MFCreateDXGIDeviceManager(&Token, &Test.Manager);
    if (SUCCEEDED(hr) && WithManager)
        hr = Test.Manager->ResetDevice(Test.Device.Get(), Token);
    if (FAILED(hr))
        return hr;

    Test.Notify = new McNotify();
    hr = MFCreateAttributes(&Attributes, 4);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, Test.Notify);
    if (SUCCEEDED(hr) && WithManager)
        hr = Attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, Test.Manager.Get());
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
    if (SUCCEEDED(hr) && Window != nullptr)
        hr = Attributes->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, reinterpret_cast<UINT64>(Window));
    if (SUCCEEDED(hr))
        hr = Test.Factory->CreateInstance(Flags, Attributes.Get(), &Test.Engine);
    if (SUCCEEDED(hr))
    {
        Test.Engine.As(&Test.Ex);
        Test.Notify->Watched = Test.Engine.Get();
    }
    return hr;
}

static
HRESULT
McSetSource(
    _In_ McEngine& Test,
    _In_ const std::wstring& Path)
{
    BSTR Url = SysAllocString(Path.c_str());
    HRESULT hr;

    McInCall = TRUE;
    hr = Test.Engine->SetSource(Url);
    McInCall = FALSE;
    SysFreeString(Url);
    McLog("SetSource = %s", McHr(hr));
    McDrain(Test);
    return hr;
}

static
VOID
McMakeTarget(
    _In_ McEngine& Test,
    _In_ UINT Width,
    _In_ UINT Height)
{
    D3D11_TEXTURE2D_DESC Desc = {};

    Test.Target.Reset();
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    Test.Device->CreateTexture2D(&Desc, nullptr, &Test.Target);
}

static
VOID
McDumpTexture(
    _In_ McEngine& Test,
    _In_ ID3D11Texture2D* Texture,
    _In_z_ PCSTR Name)
{
    ComPtr<ID3D11Texture2D> Staging;
    D3D11_TEXTURE2D_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped;

    Texture->GetDesc(&Desc);
    Desc.BindFlags = 0;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    if (FAILED(Test.Device->CreateTexture2D(&Desc, nullptr, &Staging)))
        return;
    Test.Context->CopyResource(Staging.Get(), Texture);
    if (FAILED(Test.Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
        return;
    McDumpFrame(Name, Desc.Width, Desc.Height, static_cast<const BYTE*>(Mapped.pData), Mapped.RowPitch);
    Test.Context->Unmap(Staging.Get(), 0);
}

/* Transfers the current frame into a fresh native size texture and saves it */
static
VOID
McTransferAndDump(
    _In_ McEngine& Test,
    _In_z_ PCSTR Name)
{
    ComPtr<ID3D11Texture2D> Texture;
    D3D11_TEXTURE2D_DESC Desc = {};
    DWORD Width = 0;
    DWORD Height = 0;
    RECT Rect;
    MFARGB Border = { 0, 0, 0, 255 };
    HRESULT hr;

    if (FAILED(Test.Engine->GetNativeVideoSize(&Width, &Height)) || Width == 0 || Height == 0)
    {
        McLog("transfer %s: no video size", Name);
        return;
    }
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    Test.Device->CreateTexture2D(&Desc, nullptr, &Texture);
    SetRect(&Rect, 0, 0, Width, Height);
    hr = Test.Engine->TransferVideoFrame(Texture.Get(), nullptr, &Rect, &Border);
    McLog("transfer %s = %s", Name, McHr(hr));
    if (SUCCEEDED(hr))
        McDumpTexture(Test, Texture.Get(), Name);
}

static
VOID
McLogRanges(
    _In_z_ PCSTR Name,
    _In_ HRESULT hr,
    _In_opt_ IMFMediaTimeRange* Ranges)
{
    CHAR Line[512];
    DWORD Count;
    DWORD Index;
    INT Used;

    if (FAILED(hr) || Ranges == nullptr)
    {
        McLog("%s = %s", Name, McHr(hr));
        return;
    }
    Count = Ranges->GetLength();
    Used = sprintf_s(Line, "%s = %s count=%lu", Name, McHr(hr), Count);
    for (Index = 0; Index < Count && Used > 0 && Used < 400; Index++)
    {
        double Start = -1;
        double End = -1;

        Ranges->GetStart(Index, &Start);
        Ranges->GetEnd(Index, &End);
        Used += sprintf_s(Line + Used, sizeof(Line) - Used, " [%.2f %.2f]", Start, End);
    }
    McLog("%s", Line);
}

static
VOID
McLogQi(
    _In_z_ PCSTR Owner,
    _In_ IUnknown* Object,
    _In_ REFIID Iid,
    _In_z_ PCSTR Name)
{
    ComPtr<IUnknown> Face;
    HRESULT hr = Object->QueryInterface(Iid, reinterpret_cast<void**>(Face.GetAddressOf()));

    McLog("%s QI %s = %s", Owner, Name, McHr(hr));
}

#define MC_QI(Owner, Object, Iface) McLogQi(Owner, Object, __uuidof(Iface), #Iface)

static
VOID
McTestTimeRange(
    _In_ IMFMediaEngineClassFactory* Factory)
{
    ComPtr<IMFMediaTimeRange> Range;
    ComPtr<IMFMediaError> Error;
    double Value;
    HRESULT hr;

    hr = Factory->CreateTimeRange(&Range);
    McLog("CreateTimeRange = %s", McHr(hr));
    if (FAILED(hr))
        return;
    McLogRanges("empty", S_OK, Range.Get());
    McLog("AddRange(2,3) = %s", McHr(Range->AddRange(2, 3)));
    McLog("AddRange(5,6) = %s", McHr(Range->AddRange(5, 6)));
    McLogRanges("disjoint", S_OK, Range.Get());
    McLog("AddRange(2.5,5.5) = %s", McHr(Range->AddRange(2.5, 5.5)));
    McLogRanges("bridged", S_OK, Range.Get());
    McLog("AddRange(10,9) = %s", McHr(Range->AddRange(10, 9)));
    McLog("AddRange(7,7) = %s", McHr(Range->AddRange(7, 7)));
    McLog("AddRange(8,9) = %s", McHr(Range->AddRange(8, 9)));
    McLog("AddRange(9,10) = %s", McHr(Range->AddRange(9, 10)));
    McLog("AddRange(0,1) = %s", McHr(Range->AddRange(0, 1)));
    McLogRanges("more", S_OK, Range.Get());
    McLog("ContainsTime 2=%d 6=%d 6.5=%d 7=%d 10=%d 10.1=%d", Range->ContainsTime(2), Range->ContainsTime(6),
          Range->ContainsTime(6.5), Range->ContainsTime(7), Range->ContainsTime(10), Range->ContainsTime(10.1));
    Value = 77;
    hr = Range->GetStart(9, &Value);
    McLog("GetStart(9) = %s %.2f", McHr(hr), Value);
    Value = 77;
    hr = Range->GetEnd(9, &Value);
    McLog("GetEnd(9) = %s %.2f", McHr(hr), Value);
    McLog("Clear = %s", McHr(Range->Clear()));
    McLogRanges("cleared", S_OK, Range.Get());
    McLog("AddRange(-1,1) = %s", McHr(Range->AddRange(-1, 1)));
    McLogRanges("negative", S_OK, Range.Get());

    hr = Factory->CreateError(&Error);
    McLog("CreateError = %s", McHr(hr));
    if (FAILED(hr))
        return;
    McLog("error code=%u extended=%s", Error->GetErrorCode(), McHr(Error->GetExtendedErrorCode()));
    McLog("SetErrorCode(DECODE) = %s", McHr(Error->SetErrorCode(MF_MEDIA_ENGINE_ERR_DECODE)));
    McLog("SetErrorCode(9) = %s", McHr(Error->SetErrorCode(static_cast<MF_MEDIA_ENGINE_ERR>(9))));
    McLog("SetExtendedErrorCode(E_FAIL) = %s", McHr(Error->SetExtendedErrorCode(E_FAIL)));
    McLog("error code=%u extended=%s", Error->GetErrorCode(), McHr(Error->GetExtendedErrorCode()));
}

static const PCWSTR McMimeTypes[] = {
    L"video/mp4", L"video/mp4; codecs=\"avc1.42E01E\"", L"video/mp4; codecs=\"avc1.42E01E, mp4a.40.2\"",
    L"video/mp4; codecs=avc1.4d401f", L"audio/mp4", L"audio/mp4; codecs=\"mp4a.40.2\"", L"video/webm",
    L"video/webm; codecs=\"vp9\"", L"audio/webm; codecs=\"opus\"", L"video/mp4; codecs=\"av01.0.05M.08\"",
    L"video/mp4; codecs=\"hvc1.1.6.L93.B0\"", L"audio/mpeg", L"audio/mp3", L"audio/aac", L"audio/wav",
    L"audio/x-wav", L"video/x-ms-wmv", L"video/x-ms-asf", L"audio/x-ms-wma", L"video/mp2t", L"video/3gpp",
    L"video/quicktime", L"application/x-foo", L"", L"video/mp4; codecs=\"bogus\"", L"VIDEO/MP4",
    L"video/x-m4v", L"audio/x-m4a", L"audio/flac", L"audio/ac3", L"audio/vnd.dolby.dd-raw", L"video/avi",
};

static
VOID
McTestApi(VOID)
{
    ComPtr<IMFMediaEngineClassFactory> Factory;
    ComPtr<IMFMediaEngineClassFactoryEx> FactoryEx;
    ComPtr<IMFMediaEngine> Bare;
    ComPtr<IMFAttributes> Attributes;
    McEngine Test;
    HRESULT hr;
    UINT Index;

    McSection("api");
    hr = McGetFactory(Factory);
    McLog("factory = %s", McHr(hr));
    if (FAILED(hr))
        return;
    MC_QI("factory", Factory.Get(), IMFMediaEngineClassFactoryEx);
    MC_QI("factory", Factory.Get(), IMFMediaEngineClassFactory2);
    MC_QI("factory", Factory.Get(), IMFMediaEngineClassFactory3);
    MC_QI("factory", Factory.Get(), IMFMediaEngineClassFactory4);
    MC_QI("factory", Factory.Get(), IClassFactory);
    MC_QI("factory", Factory.Get(), IMarshal);

    MFCreateAttributes(&Attributes, 2);
    hr = Factory->CreateInstance(0, Attributes.Get(), &Bare);
    McLog("CreateInstance(no callback) = %s", McHr(hr));
    Bare.Reset();
    hr = Factory->CreateInstance(0, nullptr, &Bare);
    McLog("CreateInstance(null attributes) = %s", McHr(hr));
    Bare.Reset();

    McTestTimeRange(Factory.Get());

    if (SUCCEEDED(Factory.As(&FactoryEx)))
    {
        BSTR PlayReady = SysAllocString(L"com.microsoft.playready");
        BSTR ClearKey = SysAllocString(L"org.w3.clearkey");
        ComPtr<IMFMediaKeys> Keys;
        BOOL Supported;

        for (Index = 0; Index < _countof(McMimeTypes); Index++)
        {
            BSTR Type = SysAllocString(McMimeTypes[Index]);
            HRESULT hrPlain;

            Supported = 7;
            hrPlain = FactoryEx->IsTypeSupported(Type, nullptr, &Supported);
            McLog("IsTypeSupported(%S) = %s %d", McMimeTypes[Index], McHr(hrPlain), Supported);
            /* ReactX has no PlayReady module, so only the call shape is compared */
            Supported = 7;
            hr = FactoryEx->IsTypeSupported(Type, PlayReady, &Supported);
            McLog("IsTypeSupported(%S, playready) = %s", McMimeTypes[Index], McHr(hr));
            McNote("IsTypeSupported(%S, playready) supported %d", McMimeTypes[Index], Supported);
            SysFreeString(Type);
        }
        Supported = 7;
        hr = FactoryEx->IsTypeSupported(nullptr, PlayReady, &Supported);
        McLog("IsTypeSupported(null, playready) = %s", McHr(hr));
        McNote("IsTypeSupported(null, playready) supported %d", Supported);
        hr = FactoryEx->CreateMediaKeys(ClearKey, nullptr, &Keys);
        McLog("CreateMediaKeys(clearkey) = %s", McHr(hr));
        Keys.Reset();
        SysFreeString(PlayReady);
        SysFreeString(ClearKey);
    }

    hr = McCreate(Test, TRUE, nullptr, 0);
    McLog("create = %s", McHr(hr));
    if (FAILED(hr))
        return;
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineEx);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineAudioEndpointId);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineExtension);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineProtectedContent);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineSupportsSourceTransfer);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineTransferSource);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineOPMInfo);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineWebSupport);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineEME);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineEMENotify);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineSrcElementsEx);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEngineNeedKeyNotify);
    MC_QI("engine", Test.Engine.Get(), IMFGetService);
    MC_QI("engine", Test.Engine.Get(), IMFAttributes);
    MC_QI("engine", Test.Engine.Get(), IMFMediaEventGenerator);
    MC_QI("engine", Test.Engine.Get(), IMFTimedText);
    MC_QI("engine", Test.Engine.Get(), IMarshal);
    MC_QI("engine", Test.Engine.Get(), IAgileObject);

    for (Index = 0; Index < _countof(McMimeTypes); Index++)
    {
        BSTR Type = SysAllocString(McMimeTypes[Index]);
        MF_MEDIA_ENGINE_CANPLAY Answer = static_cast<MF_MEDIA_ENGINE_CANPLAY>(7);

        hr = Test.Engine->CanPlayType(Type, &Answer);
        McLog("CanPlayType(%S) = %s %d", McMimeTypes[Index], McHr(hr), Answer);
        SysFreeString(Type);
    }
}

/* Getters and setters before any source is set */
static
VOID
McTestIdle(VOID)
{
    McEngine Test;
    ComPtr<IMFMediaTimeRange> Range;
    ComPtr<IMFMediaError> Error;
    BSTR Source = nullptr;
    DWORD Width = 7;
    DWORD Height = 7;
    LONGLONG Time = 7;
    HRESULT hr;

    McSection("idle");
    hr = McCreate(Test, TRUE, nullptr, 0);
    McLog("create = %s", McHr(hr));
    if (FAILED(hr))
        return;

    McState(Test, TRUE);
    McLog("autoplay=%d loop=%d muted=%d volume=%.2f preload=%u duration=%s start=%.2f", Test.Engine->GetAutoPlay(),
          Test.Engine->GetLoop(), Test.Engine->GetMuted(), Test.Engine->GetVolume(), Test.Engine->GetPreload(),
          _isnan(Test.Engine->GetDuration()) ? "nan" : "number", Test.Engine->GetStartTime());
    hr = Test.Engine->GetNativeVideoSize(&Width, &Height);
    McLog("GetNativeVideoSize = %s %lu %lu", McHr(hr), Width, Height);
    Width = Height = 7;
    hr = Test.Engine->GetVideoAspectRatio(&Width, &Height);
    McLog("GetVideoAspectRatio = %s %lu %lu", McHr(hr), Width, Height);
    hr = Test.Engine->GetError(&Error);
    McLog("GetError = %s %s", McHr(hr), Error != nullptr ? "object" : "null");
    hr = Test.Engine->GetCurrentSource(&Source);
    McLog("GetCurrentSource = %s %s", McHr(hr), Source != nullptr ? "string" : "null");
    hr = Test.Engine->OnVideoStreamTick(&Time);
    McLog("OnVideoStreamTick = %s", McHr(hr));
    McLog("HasVideo=%d HasAudio=%d", Test.Engine->HasVideo(), Test.Engine->HasAudio());
    hr = Test.Engine->GetBuffered(&Range);
    McLogRanges("GetBuffered", hr, Range.Get());
    Range.Reset();
    hr = Test.Engine->GetSeekable(&Range);
    McLogRanges("GetSeekable", hr, Range.Get());
    Range.Reset();
    hr = Test.Engine->GetPlayed(&Range);
    McLogRanges("GetPlayed", hr, Range.Get());
    Range.Reset();

    MC_CALL(Test, Test.Engine->SetVolume(0.5));
    MC_CALL(Test, Test.Engine->SetVolume(0.5));
    MC_CALL(Test, Test.Engine->SetVolume(2.0));
    MC_CALL(Test, Test.Engine->SetVolume(-1.0));
    McLog("volume=%.2f", Test.Engine->GetVolume());
    MC_CALL(Test, Test.Engine->SetMuted(TRUE));
    MC_CALL(Test, Test.Engine->SetMuted(TRUE));
    MC_CALL(Test, Test.Engine->SetMuted(FALSE));
    MC_CALL(Test, Test.Engine->SetDefaultPlaybackRate(0.5));
    MC_CALL(Test, Test.Engine->SetDefaultPlaybackRate(0.5));
    MC_CALL(Test, Test.Engine->SetDefaultPlaybackRate(1.0));
    MC_CALL(Test, Test.Engine->SetPlaybackRate(0.0));
    MC_CALL(Test, Test.Engine->SetPlaybackRate(-1.0));
    MC_CALL(Test, Test.Engine->SetPlaybackRate(1.0));
    MC_CALL(Test, Test.Engine->SetPreload(MF_MEDIA_ENGINE_PRELOAD_AUTOMATIC));
    MC_CALL(Test, Test.Engine->SetPreload(static_cast<MF_MEDIA_ENGINE_PRELOAD>(9)));
    McLog("preload=%u", Test.Engine->GetPreload());
    MC_CALL(Test, Test.Engine->SetLoop(TRUE));
    MC_CALL(Test, Test.Engine->SetAutoPlay(TRUE));
    MC_CALL(Test, Test.Engine->SetCurrentTime(3.0));
    McState(Test, TRUE);
    MC_CALL(Test, Test.Engine->SetCurrentTime(0.0));

    if (Test.Ex != nullptr)
    {
        IMFMediaEngineEx* Ex = Test.Ex.Get();
        PROPVARIANT Value;
        HANDLE Handle = reinterpret_cast<HANDLE>(1);
        DWORD Number = 7;
        UINT32 Small = 77;
        BOOL Flag = 7;
        double Marker = 7;

        MC_CALL(Test, Ex->SetBalance(0.5));
        MC_CALL(Test, Ex->SetBalance(2.0));
        McLog("balance=%.2f", Ex->GetBalance());
        MC_CALL(Test, Ex->SetBalance(0.0));
        hr = Ex->GetRealTimeMode(&Flag);
        McLog("GetRealTimeMode = %s %d", McHr(hr), Flag);
        MC_CALL(Test, Ex->SetRealTimeMode(TRUE));
        hr = Ex->GetRealTimeMode(&Flag);
        McLog("GetRealTimeMode = %s %d", McHr(hr), Flag);
        hr = Ex->GetAudioStreamCategory(&Small);
        McLog("GetAudioStreamCategory = %s %u", McHr(hr), Small);
        Small = 77;
        hr = Ex->GetAudioEndpointRole(&Small);
        McLog("GetAudioEndpointRole = %s %u", McHr(hr), Small);
        hr = Ex->GetVideoSwapchainHandle(&Handle);
        McLog("GetVideoSwapchainHandle = %s", McHr(hr));
        hr = Ex->GetResourceCharacteristics(&Number);
        McLog("GetResourceCharacteristics = %s %lu", McHr(hr), Number);
        PropVariantInit(&Value);
        hr = Ex->GetPresentationAttribute(MF_PD_DURATION, &Value);
        McLog("GetPresentationAttribute = %s", McHr(hr));
        PropVariantClear(&Value);
        Number = 7;
        hr = Ex->GetNumberOfStreams(&Number);
        McLog("GetNumberOfStreams = %s %lu", McHr(hr), Number);
        McLog("IsStereo3D=%d", Ex->IsStereo3D());
        McLog("IsPlaybackRateSupported 2=%d 0=%d -1=%d", Ex->IsPlaybackRateSupported(2), Ex->IsPlaybackRateSupported(0),
              Ex->IsPlaybackRateSupported(-1));
        hr = Ex->GetTimelineMarkerTimer(&Marker);
        McLog("GetTimelineMarkerTimer = %s %s", McHr(hr), _isnan(Marker) ? "nan" : "number");
        MC_CALL(Test, Ex->FrameStep(TRUE));
        hr = Ex->IsProtected(&Flag);
        McLog("IsProtected = %s", McHr(hr));
        MC_CALL(Test, Ex->UpdateVideoStream(nullptr, nullptr, nullptr));
        PropVariantInit(&Value);
        hr = Ex->GetStatistics(MF_MEDIA_ENGINE_STATISTIC_FRAMES_RENDERED, &Value);
        McLog("GetStatistics = %s vt=%u", McHr(hr), Value.vt);
        PropVariantClear(&Value);
        MC_CALL(Test, Ex->EnableWindowlessSwapchainMode(FALSE));
        MC_CALL(Test, Ex->EnableHorizontalMirrorMode(FALSE));
        MC_CALL(Test, Ex->SetAudioStreamCategory(AudioCategory_Media));
        MC_CALL(Test, Ex->SetAudioEndpointRole(eConsole));
        MC_CALL(Test, Ex->EnableTimeUpdateTimer(TRUE));
    }

    MC_CALL(Test, Test.Engine->Play());
    McState(Test, TRUE);
    McPump(Test, 300);
    MC_CALL(Test, Test.Engine->Pause());
    McState(Test, TRUE);
    McPump(Test, 300);
    MC_CALL(Test, Test.Engine->Load());
    McPump(Test, 300);
    McState(Test, TRUE);
    MC_CALL(Test, Test.Engine->Shutdown());
}

static
VOID
McLogLoaded(
    _In_ McEngine& Test)
{
    ComPtr<IMFMediaTimeRange> Range;
    DWORD Width = 0;
    DWORD Height = 0;
    double Duration = Test.Engine->GetDuration();
    HRESULT hr;

    McState(Test, TRUE);
    McLog("duration=%.3f HasVideo=%d HasAudio=%d start=%.2f", Duration, Test.Engine->HasVideo(),
          Test.Engine->HasAudio(), Test.Engine->GetStartTime());
    hr = Test.Engine->GetNativeVideoSize(&Width, &Height);
    McLog("GetNativeVideoSize = %s %lu %lu", McHr(hr), Width, Height);
    Width = Height = 0;
    hr = Test.Engine->GetVideoAspectRatio(&Width, &Height);
    McLog("GetVideoAspectRatio = %s %lu %lu", McHr(hr), Width, Height);
    hr = Test.Engine->GetBuffered(&Range);
    McLogRanges("GetBuffered", hr, Range.Get());
    Range.Reset();
    hr = Test.Engine->GetSeekable(&Range);
    McLogRanges("GetSeekable", hr, Range.Get());
    Range.Reset();
    hr = Test.Engine->GetPlayed(&Range);
    McLogRanges("GetPlayed", hr, Range.Get());
    Range.Reset();

    if (Test.Ex != nullptr)
    {
        IMFMediaEngineEx* Ex = Test.Ex.Get();
        PROPVARIANT Value;
        DWORD Streams = 0;
        DWORD Number = 0;
        DWORD Index;

        hr = Ex->GetResourceCharacteristics(&Number);
        McLog("GetResourceCharacteristics = %s 0x%lX", McHr(hr), Number);
        PropVariantInit(&Value);
        hr = Ex->GetPresentationAttribute(MF_PD_DURATION, &Value);
        McLog("MF_PD_DURATION = %s vt=%u %llu", McHr(hr), Value.vt, Value.uhVal.QuadPart);
        PropVariantClear(&Value);
        hr = Ex->GetPresentationAttribute(MF_PD_MIME_TYPE, &Value);
        McLog("MF_PD_MIME_TYPE = %s vt=%u %S", McHr(hr), Value.vt, Value.vt == VT_LPWSTR ? Value.pwszVal : L"");
        PropVariantClear(&Value);
        hr = Ex->GetPresentationAttribute(MF_PD_TOTAL_FILE_SIZE, &Value);
        McLog("MF_PD_TOTAL_FILE_SIZE = %s vt=%u", McHr(hr), Value.vt);
        PropVariantClear(&Value);
        hr = Ex->GetNumberOfStreams(&Streams);
        McLog("GetNumberOfStreams = %s %lu", McHr(hr), Streams);
        for (Index = 0; Index < Streams; Index++)
        {
            BOOL Selected = 7;
            GUID Major = GUID_NULL;

            hr = Ex->GetStreamSelection(Index, &Selected);
            McLog("GetStreamSelection(%lu) = %s %d", Index, McHr(hr), Selected);
            hr = Ex->GetStreamAttribute(Index, MF_MT_MAJOR_TYPE, &Value);
            if (SUCCEEDED(hr) && Value.vt == VT_CLSID)
                Major = *Value.puuid;
            McLog("stream %lu major = %s %s", Index, McHr(hr), Major == MFMediaType_Video ? "video" :
                  Major == MFMediaType_Audio ? "audio" : "other");
            PropVariantClear(&Value);
            hr = Ex->GetStreamAttribute(Index, MF_SD_LANGUAGE, &Value);
            McLog("stream %lu language = %s", Index, McHr(hr));
            PropVariantClear(&Value);
            hr = Ex->GetStreamAttribute(Index, MF_MT_FRAME_SIZE, &Value);
            McLog("stream %lu frame size = %s vt=%u", Index, McHr(hr), Value.vt);
            PropVariantClear(&Value);
        }
        BOOL Outside = 7;

        hr = Ex->GetStreamSelection(Streams + 3, &Outside);
        McLog("GetStreamSelection(out of range) = %s", McHr(hr));
        McLog("IsPlaybackRateSupported 2=%d 0.5=%d 0=%d -1=%d 16=%d", Ex->IsPlaybackRateSupported(2),
              Ex->IsPlaybackRateSupported(0.5), Ex->IsPlaybackRateSupported(0), Ex->IsPlaybackRateSupported(-1),
              Ex->IsPlaybackRateSupported(16));
    }
}

static
VOID
McTestTransfers(
    _In_ McEngine& Test)
{
    static const DXGI_FORMAT Formats[] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM,
                                           DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT };
    ComPtr<ID3D11RenderTargetView> View;
    ComPtr<IWICImagingFactory> Wic;
    MFARGB Border = { 0x10, 0x20, 0x30, 0xFF };
    MFVideoNormalizedRect Source = { 0.25f, 0.25f, 0.75f, 0.75f };
    FLOAT Green[4] = { 0, 1, 0, 1 };
    RECT Rect;
    HRESULT hr;
    UINT Index;

    McMakeTarget(Test, 640, 640);
    Test.Device->CreateRenderTargetView(Test.Target.Get(), nullptr, &View);

    Test.Context->ClearRenderTargetView(View.Get(), Green);
    SetRect(&Rect, 0, 0, 640, 640);
    hr = Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, &Border);
    McLog("transfer letterbox = %s", McHr(hr));
    McDumpTexture(Test, Test.Target.Get(), "letterbox");

    Test.Context->ClearRenderTargetView(View.Get(), Green);
    SetRect(&Rect, 100, 100, 300, 300);
    hr = Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, &Border);
    McLog("transfer subrect = %s", McHr(hr));
    McDumpTexture(Test, Test.Target.Get(), "subrect");

    Test.Context->ClearRenderTargetView(View.Get(), Green);
    hr = Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, nullptr);
    McLog("transfer no border = %s", McHr(hr));
    McDumpTexture(Test, Test.Target.Get(), "noborder");

    Test.Context->ClearRenderTargetView(View.Get(), Green);
    SetRect(&Rect, 0, 0, 640, 640);
    hr = Test.Engine->TransferVideoFrame(Test.Target.Get(), &Source, &Rect, &Border);
    McLog("transfer source rect = %s", McHr(hr));
    McDumpTexture(Test, Test.Target.Get(), "sourcerect");

    Test.Context->ClearRenderTargetView(View.Get(), Green);
    hr = Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, nullptr, nullptr);
    McLog("transfer null rects = %s", McHr(hr));
    McDumpTexture(Test, Test.Target.Get(), "nullrects");

    SetRect(&Rect, 0, 0, 2000, 2000);
    McLog("transfer oversize = %s", McHr(Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, nullptr)));
    SetRect(&Rect, 300, 300, 100, 100);
    McLog("transfer inverted = %s", McHr(Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, nullptr)));
    SetRect(&Rect, 0, 0, 64, 64);
    McLog("transfer null surface = %s", McHr(Test.Engine->TransferVideoFrame(nullptr, nullptr, &Rect, nullptr)));

    for (Index = 0; Index < _countof(Formats); Index++)
    {
        ComPtr<ID3D11Texture2D> Texture;
        D3D11_TEXTURE2D_DESC Desc = {};

        Desc.Width = 64;
        Desc.Height = 64;
        Desc.MipLevels = 1;
        Desc.ArraySize = 1;
        Desc.Format = Formats[Index];
        Desc.SampleDesc.Count = 1;
        Desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        hr = Test.Device->CreateTexture2D(&Desc, nullptr, &Texture);
        if (SUCCEEDED(hr))
            hr = Test.Engine->TransferVideoFrame(Texture.Get(), nullptr, &Rect, nullptr);
        McLog("transfer format %d = %s", Formats[Index], McHr(hr));
    }

    {
        ComPtr<ID3D11Texture2D> Texture;
        D3D11_TEXTURE2D_DESC Desc = {};

        Desc.Width = 64;
        Desc.Height = 64;
        Desc.MipLevels = 1;
        Desc.ArraySize = 1;
        Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        Desc.SampleDesc.Count = 1;
        Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        Test.Device->CreateTexture2D(&Desc, nullptr, &Texture);
        McLog("transfer shader resource only = %s",
              McHr(Test.Engine->TransferVideoFrame(Texture.Get(), nullptr, &Rect, nullptr)));
    }

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Wic))))
    {
        ComPtr<IWICBitmap> Bitmap;

        Wic->CreateBitmap(320, 180, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad, &Bitmap);
        SetRect(&Rect, 0, 0, 320, 180);
        McLog("transfer wic = %s", McHr(Test.Engine->TransferVideoFrame(Bitmap.Get(), nullptr, &Rect, &Border)));
    }
    Test.Target.Reset();
}

/* Load, transfer, play, pause, seek and step through the video clip */
static
VOID
McTestPlayback(VOID)
{
    McEngine Test;
    DWORD Width = 0;
    DWORD Height = 0;
    double Before;
    double After;
    HRESULT hr;

    McSection("load");
    hr = McCreate(Test, TRUE, nullptr, 0);
    McLog("create = %s", McHr(hr));
    if (FAILED(hr))
        return;
    McSetSource(Test, McRun.VideoClip);
    McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
    McLogLoaded(Test);
    McTransferAndDump(Test, "first");
    McTestTransfers(Test);

    McSection("play");
    Test.Engine->GetNativeVideoSize(&Width, &Height);
    McMakeTarget(Test, Width, Height);
    Test.Frames = 0;
    MC_CALL(Test, Test.Engine->Play());
    McState(Test, FALSE);
    McPump(Test, 1200);
    McNote("frames %u", Test.Frames);
    MC_CALL(Test, Test.Engine->Pause());
    McState(Test, FALSE);
    McPump(Test, 300);
    McLog("played a second: %s", Test.Engine->GetCurrentTime() > 0.9 && Test.Engine->GetCurrentTime() < 1.6 ? "yes" : "no");

    McSection("seek");
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(2.0));
    McState(Test, TRUE);
    McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McState(Test, TRUE);
    McTransferAndDump(Test, "seek2");
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(1.0));
    MC_CALL(Test, Test.Engine->SetCurrentTime(3.0));
    McState(Test, TRUE);
    McPump(Test, 3000, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McPump(Test, 300);
    McForget(Test);
    McPump(Test, 1500, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McPump(Test, 300);
    McState(Test, TRUE);
    McTransferAndDump(Test, "seek3");

    if (Test.Ex != nullptr)
    {
        McSection("framestep");
        McForget(Test);
        MC_CALL(Test, Test.Ex->FrameStep(TRUE));
        McWait(Test, MF_MEDIA_ENGINE_EVENT_FRAMESTEPCOMPLETED);
        McState(Test, TRUE);
        McTransferAndDump(Test, "step");
        McForget(Test);
        MC_CALL(Test, Test.Ex->SetCurrentTimeEx(1.5, MF_MEDIA_ENGINE_SEEK_MODE_APPROXIMATE));
        McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
        McState(Test, FALSE);
    }

    McSection("rate");
    MC_CALL(Test, Test.Engine->SetPlaybackRate(2.0));
    McState(Test, TRUE);
    MC_CALL(Test, Test.Engine->Play());
    McState(Test, FALSE);
    McPump(Test, 300);
    MC_CALL(Test, Test.Engine->SetPlaybackRate(2.0));
    McState(Test, FALSE);
    Before = Test.Engine->GetCurrentTime();
    McPump(Test, 1000);
    After = Test.Engine->GetCurrentTime();
    McNote("advance %.3f in a second", After - Before);
    McLog("double speed: %s", After - Before > 1.2 && After - Before < 2.4 ? "yes" : "no");
    MC_CALL(Test, Test.Engine->SetPlaybackRate(0.5));
    Before = Test.Engine->GetCurrentTime();
    McPump(Test, 1000);
    After = Test.Engine->GetCurrentTime();
    McNote("advance %.3f in a second", After - Before);
    McLog("half speed: %s", After - Before > 0.3 && After - Before < 0.65 ? "yes" : "no");
    MC_CALL(Test, Test.Engine->Pause());
    McPump(Test, 300);

    McSection("ended");
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(Test.Engine->GetDuration() - 0.5));
    McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McForget(Test);
    MC_CALL(Test, Test.Engine->Play());
    McWait(Test, MF_MEDIA_ENGINE_EVENT_ENDED, 4000);
    McState(Test, FALSE);
    McLog("time at end %.2f", Test.Engine->GetCurrentTime());
    McTransferAndDump(Test, "last");
    McForget(Test);
    MC_CALL(Test, Test.Engine->Play());
    McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
    McState(Test, FALSE);
    MC_CALL(Test, Test.Engine->Pause());
    McPump(Test, 300);

    McSection("loop");
    MC_CALL(Test, Test.Engine->SetLoop(TRUE));
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(Test.Engine->GetDuration() - 0.5));
    McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McForget(Test);
    MC_CALL(Test, Test.Engine->Play());
    McPump(Test, 3000, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McPump(Test, 500);
    McState(Test, FALSE);
    McLog("wrapped: %s", Test.Engine->GetCurrentTime() < 1.0 ? "yes" : "no");
    McLog("saw ended: %s", McHasSeen(Test, MF_MEDIA_ENGINE_EVENT_ENDED) ? "yes" : "no");
    MC_CALL(Test, Test.Engine->Pause());
    McPump(Test, 300);

    McSection("shutdown");
    MC_CALL(Test, Test.Engine->Shutdown());
    MC_CALL(Test, Test.Engine->Shutdown());
    {
        BSTR Url = SysAllocString(McRun.VideoClip.c_str());
        ComPtr<IMFMediaError> Error;
        BSTR Source = nullptr;
        LONGLONG Time;
        RECT Rect = { 0, 0, 64, 64 };

        McMakeTarget(Test, 64, 64);
        MC_CALL(Test, Test.Engine->SetSource(Url));
        MC_CALL(Test, Test.Engine->GetCurrentSource(&Source));
        MC_CALL(Test, Test.Engine->GetError(&Error));
        MC_CALL(Test, Test.Engine->OnVideoStreamTick(&Time));
        MC_CALL(Test, Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, nullptr));
        MC_CALL(Test, Test.Engine->Play());
        MC_CALL(Test, Test.Engine->Pause());
        MC_CALL(Test, Test.Engine->Load());
        MC_CALL(Test, Test.Engine->SetCurrentTime(1.0));
        MC_CALL(Test, Test.Engine->SetVolume(0.5));
        SysFreeString(Url);
        SysFreeString(Source);
    }
}

static
VOID
McTestSources(VOID)
{
    McSection("autoplay");
    {
        McEngine Test;

        if (SUCCEEDED(McCreate(Test, TRUE, nullptr, 0)))
        {
            MC_CALL(Test, Test.Engine->SetAutoPlay(TRUE));
            McSetSource(Test, McRun.VideoClip);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
            McState(Test, FALSE);
            MC_CALL(Test, Test.Engine->Shutdown());
        }
    }

    McSection("playfirst");
    {
        McEngine Test;

        if (SUCCEEDED(McCreate(Test, TRUE, nullptr, 0)))
        {
            MC_CALL(Test, Test.Engine->Play());
            McState(Test, TRUE);
            McSetSource(Test, McRun.VideoClip);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
            McPump(Test, 500);
            McState(Test, FALSE);
            MC_CALL(Test, Test.Engine->Shutdown());
        }
    }

    McSection("error");
    {
        McEngine Test;
        ComPtr<IMFMediaError> Error;

        if (SUCCEEDED(McCreate(Test, TRUE, nullptr, 0)))
        {
            WCHAR Missing[MAX_PATH];

            swprintf_s(Missing, L"%s\\missing.mp4", McRun.OutDir.c_str());
            McSetSource(Test, Missing);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_ERROR);
            McState(Test, TRUE);
            if (SUCCEEDED(Test.Engine->GetError(&Error)) && Error != nullptr)
                McLog("error code=%u extended=%s", Error->GetErrorCode(), McHr(Error->GetExtendedErrorCode()));
            else
                McLog("no error object");
            MC_CALL(Test, Test.Engine->Play());
            McPump(Test, 300);
            McState(Test, TRUE);
            Error.Reset();

            /* A file that exists but holds no media */
            McForget(Test);
            swprintf_s(Missing, L"%s\\%s-notmedia.bin", McRun.OutDir.c_str(), McRun.Runtime.c_str());
            {
                static const CHAR Junk[] = "this is not a media file, only text for the resolver to reject";
                FILE* File;

                if (_wfopen_s(&File, Missing, L"wb") == 0)
                {
                    fwrite(Junk, 1, sizeof(Junk), File);
                    fclose(File);
                }
            }
            McSetSource(Test, Missing);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_ERROR);
            if (SUCCEEDED(Test.Engine->GetError(&Error)) && Error != nullptr)
                McLog("error code=%u", Error->GetErrorCode());
            McState(Test, TRUE);
            MC_CALL(Test, Test.Engine->Shutdown());
        }
    }

    McSection("resource");
    {
        McEngine Test;

        if (SUCCEEDED(McCreate(Test, TRUE, nullptr, 0)))
        {
            McSetSource(Test, McRun.VideoClip);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
            McForget(Test);
            MC_CALL(Test, Test.Engine->Play());
            McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
            McForget(Test);
            McSetSource(Test, McRun.VideoClip);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
            McState(Test, TRUE);
            McForget(Test);
            MC_CALL(Test, Test.Engine->Load());
            McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
            McState(Test, TRUE);
            MC_CALL(Test, Test.Engine->SetSource(nullptr));
            McPump(Test, 500);
            McState(Test, TRUE);
            MC_CALL(Test, Test.Engine->Shutdown());
        }
    }

    McSection("notick");
    {
        McEngine Test;

        if (SUCCEEDED(McCreate(Test, TRUE, nullptr, 0)))
        {
            Test.Tick = FALSE;
            McSetSource(Test, McRun.VideoClip);
            McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
            MC_CALL(Test, Test.Engine->Play());
            McPump(Test, 1000);
            McState(Test, FALSE);
            Test.Tick = TRUE;
            McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
            MC_CALL(Test, Test.Engine->Shutdown());
        }
    }
}

/* Software mode, with no DXGI manager: WIC bitmaps and textures */
static
VOID
McTestSoftware(VOID)
{
    ComPtr<IWICImagingFactory> Wic;
    McEngine Test;
    HRESULT hr;

    McSection("software");
    hr = McCreate(Test, FALSE, nullptr, 0);
    McLog("create = %s", McHr(hr));
    if (FAILED(hr))
        return;
    McSetSource(Test, McRun.VideoClip);
    McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
    McState(Test, TRUE);
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(2.0));
    McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Wic))))
    {
        static const GUID* Formats[] = { &GUID_WICPixelFormat32bppBGRA, &GUID_WICPixelFormat32bppPBGRA,
                                         &GUID_WICPixelFormat32bppBGR, &GUID_WICPixelFormat32bppRGBA,
                                         &GUID_WICPixelFormat24bppBGR };
        DWORD Width = 0;
        DWORD Height = 0;
        UINT Index;

        Test.Engine->GetNativeVideoSize(&Width, &Height);
        for (Index = 0; Index < _countof(Formats); Index++)
        {
            ComPtr<IWICBitmap> Bitmap;
            ComPtr<IWICBitmapLock> Lock;
            MFARGB Border = { 0, 0, 0, 255 };
            WICRect Area = { 0, 0, (INT)Width, (INT)Height };
            RECT Rect = { 0, 0, (LONG)Width, (LONG)Height };
            UINT Size = 0;
            UINT Stride = 0;
            BYTE* Data = nullptr;

            Wic->CreateBitmap(Width, Height, *Formats[Index], WICBitmapCacheOnLoad, &Bitmap);
            hr = Test.Engine->TransferVideoFrame(Bitmap.Get(), nullptr, &Rect, &Border);
            McLog("transfer wic %u = %s", Index, McHr(hr));
            if (Index == 0 && SUCCEEDED(hr) && SUCCEEDED(Bitmap->Lock(&Area, WICBitmapLockRead, &Lock)) &&
                SUCCEEDED(Lock->GetStride(&Stride)) && SUCCEEDED(Lock->GetDataPointer(&Size, &Data)))
            {
                McDumpFrame("wic", Width, Height, Data, Stride);
            }
        }
    }
    McTransferAndDump(Test, "texture");
    MC_CALL(Test, Test.Engine->Shutdown());
}

static
VOID
McTestAudio(VOID)
{
    McSection("audio");
    {
        McEngine Test;

        if (FAILED(McCreate(Test, TRUE, nullptr, 0)))
            return;
        McSetSource(Test, McRun.AudioClip);
        McWait(Test, MF_MEDIA_ENGINE_EVENT_CANPLAYTHROUGH);
        McPump(Test, 500);
        McLogLoaded(Test);
        McForget(Test);
        MC_CALL(Test, Test.Engine->Play());
        McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
        McPump(Test, 500);
        MC_CALL(Test, Test.Engine->SetVolume(0.25));
        MC_CALL(Test, Test.Engine->SetMuted(TRUE));
        MC_CALL(Test, Test.Engine->SetMuted(FALSE));
        if (Test.Ex != nullptr)
            MC_CALL(Test, Test.Ex->SetBalance(-1.0));
        MC_CALL(Test, Test.Engine->Pause());
        McState(Test, FALSE);
        McForget(Test);
        MC_CALL(Test, Test.Engine->SetCurrentTime(Test.Engine->GetDuration() - 0.4));
        McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
        McForget(Test);
        MC_CALL(Test, Test.Engine->Play());
        McWait(Test, MF_MEDIA_ENGINE_EVENT_ENDED);
        McState(Test, FALSE);
        MC_CALL(Test, Test.Engine->Shutdown());
    }

    McSection("av");
    {
        McEngine Test;

        if (FAILED(McCreate(Test, TRUE, nullptr, 0)))
            return;
        McSetSource(Test, McRun.AvClip);
        McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
        McLogLoaded(Test);
        McTransferAndDump(Test, "avfirst");
        McForget(Test);
        MC_CALL(Test, Test.Engine->Play());
        McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
        McPump(Test, 700);
        McForget(Test);
        MC_CALL(Test, Test.Engine->SetCurrentTime(3.0));
        McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
        McWait(Test, MF_MEDIA_ENGINE_EVENT_ENDED);
        McState(Test, FALSE);
        MC_CALL(Test, Test.Engine->Shutdown());
    }
}

static
LRESULT
CALLBACK
McWindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    return DefWindowProcW(Window, Message, WParam, LParam);
}

static
HWND
McCreateWindow(VOID)
{
    WNDCLASSW Class = {};

    Class.lpfnWndProc = McWindowProc;
    Class.hInstance = GetModuleHandleW(nullptr);
    Class.lpszClassName = L"McEngineWindow";
    RegisterClassW(&Class);
    return CreateWindowExW(0, Class.lpszClassName, L"mfenginecheck", WS_OVERLAPPEDWINDOW, 0, 0, 656, 399, nullptr,
                           nullptr, Class.hInstance, nullptr);
}

static
VOID
McPumpMessages(VOID)
{
    MSG Message;

    while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
}

/* Rendering mode into a window that is never shown */
static
VOID
McTestWindow(VOID)
{
    McEngine Test;
    HWND Window = McCreateWindow();
    RECT Rect = { 0, 0, 64, 64 };
    LONGLONG Time;
    HRESULT hr;

    McSection("hwnd");
    hr = McCreate(Test, TRUE, Window, 0);
    McLog("create = %s", McHr(hr));
    if (FAILED(hr))
    {
        DestroyWindow(Window);
        return;
    }
    Test.Tick = FALSE;
    McSetSource(Test, McRun.VideoClip);
    McWait(Test, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
    McPumpMessages();
    McState(Test, TRUE);
    MC_CALL(Test, Test.Engine->OnVideoStreamTick(&Time));
    McMakeTarget(Test, 64, 64);
    MC_CALL(Test, Test.Engine->TransferVideoFrame(Test.Target.Get(), nullptr, &Rect, nullptr));
    McForget(Test);
    MC_CALL(Test, Test.Engine->Play());
    McWait(Test, MF_MEDIA_ENGINE_EVENT_PLAYING);
    McPump(Test, 700);
    McPumpMessages();
    if (Test.Ex != nullptr)
    {
        MFVideoNormalizedRect Source = { 0, 0, 1, 1 };
        RECT Destination = { 0, 0, 320, 180 };
        MFARGB Border = { 0, 0, 0, 255 };

        MC_CALL(Test, Test.Ex->UpdateVideoStream(&Source, &Destination, &Border));
        MC_CALL(Test, Test.Ex->UpdateVideoStream(nullptr, nullptr, nullptr));
    }
    MC_CALL(Test, Test.Engine->Pause());
    McState(Test, FALSE);
    McForget(Test);
    MC_CALL(Test, Test.Engine->SetCurrentTime(2.0));
    McWait(Test, MF_MEDIA_ENGINE_EVENT_SEEKED);
    McState(Test, TRUE);
    MC_CALL(Test, Test.Engine->Shutdown());
    DestroyWindow(Window);
    McPumpMessages();

    McSection("windowless");
    {
        McEngine Windowless;
        HANDLE Handle = nullptr;

        hr = McCreate(Windowless, TRUE, nullptr, 0);
        if (FAILED(hr) || Windowless.Ex == nullptr)
            return;
        MC_CALL(Windowless, Windowless.Ex->EnableWindowlessSwapchainMode(TRUE));
        hr = Windowless.Ex->GetVideoSwapchainHandle(&Handle);
        McLog("GetVideoSwapchainHandle before source = %s", McHr(hr));
        Windowless.Tick = FALSE;
        McSetSource(Windowless, McRun.VideoClip);
        McWait(Windowless, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY);
        Handle = nullptr;
        hr = Windowless.Ex->GetVideoSwapchainHandle(&Handle);
        McLog("GetVideoSwapchainHandle = %s %s", McHr(hr), Handle != nullptr ? "handle" : "null");
        McForget(Windowless);
        MC_CALL(Windowless, Windowless.Engine->Play());
        McWait(Windowless, MF_MEDIA_ENGINE_EVENT_PLAYING);
        McPump(Windowless, 500);
        MC_CALL(Windowless, Windowless.Engine->Pause());
        MC_CALL(Windowless, Windowless.Engine->Shutdown());
    }
}

VOID
McRunEngine(VOID)
{
    if (McWant("api"))
        McTestApi();
    if (McWant("idle"))
        McTestIdle();
    if (McWant("load") || McWant("play"))
        McTestPlayback();
    if (McWant("sources"))
        McTestSources();
    if (McWant("software"))
        McTestSoftware();
    if (McWant("audio"))
        McTestAudio();
    if (McWant("hwnd"))
        McTestWindow();
}
