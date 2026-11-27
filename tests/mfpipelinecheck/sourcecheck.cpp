/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media sources from mfsrcsnk: types, samples and seeking
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <initguid.h>

DEFINE_GUID(CheckClsidMpeg4Handler, 0x271c3902, 0x6095, 0x4c45, 0xa2, 0x2f, 0x20, 0x09, 0x18, 0x16, 0xee, 0x9e);
DEFINE_GUID(CheckClsidMp3Handler, 0xa82e50ba, 0x8e92, 0x41eb, 0x9d, 0xf2, 0x43, 0x3f, 0x50, 0xec, 0x29, 0x93);
DEFINE_GUID(CheckClsidWavHandler, 0x42c9b9f5, 0x16fc, 0x47ef, 0xaf, 0x22, 0xda, 0x05, 0xf7, 0xc8, 0x42, 0xe3);
DEFINE_GUID(CheckClsidAdtsHandler, 0x926f41f7, 0x003e, 0x4382, 0x9e, 0x84, 0x9e, 0x95, 0x3b, 0xe1, 0x05, 0x62);
DEFINE_GUID(CheckClsidMkvHandler, 0x1f9a2c18, 0xd89e, 0x463e, 0xb4, 0xf4, 0xbb, 0x90, 0x15, 0x2a, 0xcc, 0x64);

/* How many samples of each stream are printed in full */
#define CHECK_SAMPLES_SHOWN 3

HRESULT
CheckCreateSrcSnkClass(
    _In_ const CheckContext& Context,
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    ComPtr<IClassFactory> Factory;
    LPFNGETCLASSOBJECT GetClassObject;
    HRESULT hr;

    *Object = nullptr;
    if (Context.SrcSnk == nullptr)
        return CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, Riid, Object);

    GetClassObject = reinterpret_cast<LPFNGETCLASSOBJECT>(GetProcAddress(Context.SrcSnk, "DllGetClassObject"));
    if (GetClassObject == nullptr)
        return E_NOINTERFACE;
    hr = GetClassObject(Clsid, IID_PPV_ARGS(&Factory));
    if (FAILED(hr))
        return hr;
    return Factory->CreateInstance(nullptr, Riid, Object);
}

HRESULT
CheckWaitEvent(
    _In_ IMFMediaEventGenerator* Generator,
    _In_ DWORD TimeoutMs,
    _Out_ ComPtr<IMFMediaEvent>& Event)
{
    ULONGLONG Deadline = GetTickCount64() + TimeoutMs;
    HRESULT hr;

    for (;;)
    {
        hr = Generator->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event);
        if (hr != MF_E_NO_EVENTS_AVAILABLE)
            return hr;
        if (GetTickCount64() >= Deadline)
            return hr;
        Sleep(1);
    }
}

/* Waits for a BeginCreateObject to finish */
class CheckCreateWait final : public IMFAsyncCallback
{
public:
    CheckCreateWait()
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~CheckCreateWait()
    {
        CloseHandle(Done);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&References);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&References);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        Async = Result;
        SetEvent(Done);
        return S_OK;
    }

    HANDLE Done;
    ComPtr<IMFAsyncResult> Async;

private:
    LONG References = 1;
};

HRESULT
CheckCreateSource(
    _In_ const CheckContext& Context,
    _In_ REFCLSID Handler,
    _In_ const std::wstring& Path,
    _In_ BOOLEAN Verbose,
    _Out_ ComPtr<IMFMediaSource>& Source)
{
    ComPtr<IMFByteStreamHandler> StreamHandler;
    ComPtr<IMFByteStream> Stream;
    ComPtr<IUnknown> Cancel;
    ComPtr<IUnknown> Object;
    CheckCreateWait* Wait;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;
    QWORD MaxBytes = 0;
    HRESULT hr;

    hr = CheckCreateSrcSnkClass(Context, Handler, IID_PPV_ARGS(&StreamHandler));
    if (FAILED(hr))
        return hr;
    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, Path.c_str(), &Stream);
    if (FAILED(hr))
        return hr;

    if (Verbose)
    {
        hr = StreamHandler->GetMaxNumberOfBytesRequiredForResolution(&MaxBytes);
        CheckPrint("  max bytes for resolution: %s %llu", CheckHrName(hr).c_str(), MaxBytes);
    }

    Wait = new CheckCreateWait;
    hr = StreamHandler->BeginCreateObject(Stream.Get(), Path.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &Cancel,
                                          Wait, nullptr);
    if (SUCCEEDED(hr))
    {
        if (WaitForSingleObject(Wait->Done, 10000) != WAIT_OBJECT_0)
            hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        else
            hr = StreamHandler->EndCreateObject(Wait->Async.Get(), &Type, &Object);
    }
    Wait->Release();
    if (Verbose)
        CheckPrint("  create: %s type %d", CheckHrName(hr).c_str(), (int)Type);
    if (FAILED(hr))
        return hr;
    return Object.As(&Source);
}

static
VOID
CheckPrintSample(
    _In_z_ PCSTR Prefix,
    _In_ IMFSample* Sample)
{
    LONGLONG Time = -1;
    LONGLONG Duration = -1;
    DWORD Buffers = 0;
    DWORD Length = 0;
    DWORD Flags = 0;
    UINT32 Crc;
    HRESULT TimeHr;
    HRESULT DurationHr;

    TimeHr = Sample->GetSampleTime(&Time);
    DurationHr = Sample->GetSampleDuration(&Duration);
    Sample->GetBufferCount(&Buffers);
    Sample->GetSampleFlags(&Flags);
    Crc = CheckSampleCrc(Sample, &Length);
    CheckPrint("%s time %s %lld duration %s %lld flags %lu buffers %lu length %lu crc %08X", Prefix,
               CheckHrName(TimeHr).c_str(), Time, CheckHrName(DurationHr).c_str(), Duration, Flags, Buffers, Length,
               Crc);
    CheckDumpAttributes(Prefix, Sample);
}

struct CheckStream
{
    ComPtr<IMFMediaStream> Stream;
    DWORD Identifier;
    UINT32 Count;
    LONGLONG LastTime;
    LONGLONG LastEnd;
    BOOLEAN Ended;
};

static
VOID
CheckPrintSourceEvent(
    _In_z_ PCSTR Prefix,
    _In_ IMFMediaEvent* Event)
{
    MediaEventType Type = MEUnknown;
    PROPVARIANT Value;
    HRESULT Status = S_OK;
    CHAR Text[64] = "";

    Event->GetType(&Type);
    Event->GetStatus(&Status);
    PropVariantInit(&Value);
    Event->GetValue(&Value);
    if (Value.vt == VT_I8)
        sprintf_s(Text, " value %lld", Value.hVal.QuadPart);
    else if (Value.vt == VT_UNKNOWN)
        strcpy_s(Text, " value IUnknown");
    else if (Value.vt == VT_R4)
        sprintf_s(Text, " value %g", Value.fltVal);
    else if (Value.vt != VT_EMPTY)
        sprintf_s(Text, " value vt%u", Value.vt);
    PropVariantClear(&Value);
    CheckPrint("%s %s %s%s", Prefix, CheckEventName(Type).c_str(), CheckHrName(Status).c_str(), Text);
}

/* Reads source events until one of type Until, collecting new or updated streams */
static
VOID
CheckDrainSource(
    _In_ IMFMediaSource* Source,
    _In_ MediaEventType Until,
    _Inout_ std::vector<CheckStream>& Streams)
{
    ComPtr<IMFMediaEvent> Event;
    ComPtr<IMFStreamDescriptor> Descriptor;
    MediaEventType Type;
    PROPVARIANT Value;
    CheckStream Entry;

    for (;;)
    {
        if (FAILED(CheckWaitEvent(Source, 5000, Event)))
        {
            CheckPrint("  source: no event");
            return;
        }
        CheckPrintSourceEvent("  source:", Event.Get());
        Event->GetType(&Type);

        if (Type == MENewStream)
        {
            PropVariantInit(&Value);
            Event->GetValue(&Value);
            Entry = {};
            if (Value.vt == VT_UNKNOWN && SUCCEEDED(Value.punkVal->QueryInterface(IID_PPV_ARGS(&Entry.Stream))) &&
                SUCCEEDED(Entry.Stream->GetStreamDescriptor(&Descriptor)))
            {
                Descriptor->GetStreamIdentifier(&Entry.Identifier);
                Streams.push_back(Entry);
            }
            PropVariantClear(&Value);
        }

        if (Type == Until || Type == MEError)
            return;
    }
}

static
VOID
CheckDrainStream(
    _In_z_ PCSTR Prefix,
    _In_ CheckStream& Entry)
{
    ComPtr<IMFMediaEvent> Event;

    while (SUCCEEDED(Entry.Stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event)))
        CheckPrintSourceEvent(Prefix, Event.Get());
}

/* Asks for one sample and prints what arrives; FALSE once the stream has ended */
static
BOOLEAN
CheckPullSample(
    _Inout_ CheckStream& Entry,
    _In_ BOOLEAN Show)
{
    ComPtr<IMFMediaEvent> Event;
    ComPtr<IMFSample> Sample;
    MediaEventType Type;
    PROPVARIANT Value;
    CHAR Prefix[64];
    LONGLONG Time;
    LONGLONG Duration;
    HRESULT hr;

    if (Entry.Ended)
        return FALSE;

    sprintf_s(Prefix, "  stream %lu:", Entry.Identifier);
    hr = Entry.Stream->RequestSample(nullptr);
    if (FAILED(hr))
    {
        CheckPrint("%s RequestSample %s", Prefix, CheckHrName(hr).c_str());
        Entry.Ended = TRUE;
        return FALSE;
    }

    for (;;)
    {
        if (FAILED(CheckWaitEvent(Entry.Stream.Get(), 5000, Event)))
        {
            CheckPrint("%s no event", Prefix);
            Entry.Ended = TRUE;
            return FALSE;
        }

        Event->GetType(&Type);
        if (Type == MEEndOfStream)
        {
            CheckPrint("%s %u samples, last %lld end %lld", Prefix, Entry.Count, Entry.LastTime, Entry.LastEnd);
            CheckPrintSourceEvent(Prefix, Event.Get());
            Entry.Ended = TRUE;
            return FALSE;
        }
        if (Type != MEMediaSample)
        {
            CheckPrintSourceEvent(Prefix, Event.Get());
            continue;
        }

        PropVariantInit(&Value);
        Event->GetValue(&Value);
        if (Value.vt == VT_UNKNOWN)
            Value.punkVal->QueryInterface(IID_PPV_ARGS(&Sample));
        PropVariantClear(&Value);
        if (Sample == nullptr)
            return FALSE;

        Time = 0;
        Duration = 0;
        Sample->GetSampleTime(&Time);
        Sample->GetSampleDuration(&Duration);
        Entry.Count++;
        Entry.LastTime = Time;
        Entry.LastEnd = Time + Duration;
        if (Show)
            CheckPrintSample(Prefix, Sample.Get());
        return TRUE;
    }
}

static
VOID
CheckDescribe(
    _In_ IMFPresentationDescriptor* Presentation)
{
    ComPtr<IMFStreamDescriptor> Descriptor;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    CHAR Prefix[64];
    DWORD Count = 0;
    DWORD Types;
    DWORD Identifier;
    DWORD Index;
    DWORD TypeIndex;
    BOOL Selected;
    GUID Major;
    HRESULT hr;

    CheckDumpAttributes("  pd", Presentation);
    Presentation->GetStreamDescriptorCount(&Count);
    CheckPrint("  streams: %lu", Count);

    for (Index = 0; Index < Count; Index++)
    {
        if (FAILED(Presentation->GetStreamDescriptorByIndex(Index, &Selected, &Descriptor)))
            continue;
        Descriptor->GetStreamIdentifier(&Identifier);
        CheckPrint("  sd %lu: id %lu selected %d", Index, Identifier, Selected);
        sprintf_s(Prefix, "  sd %lu", Index);
        CheckDumpAttributes(Prefix, Descriptor.Get());

        Descriptor->GetMediaTypeHandler(&Handler);
        Types = 0;
        Handler->GetMediaTypeCount(&Types);
        hr = Handler->GetMajorType(&Major);
        CheckPrint("  sd %lu: major %s %s, %lu types", Index, CheckHrName(hr).c_str(), CheckGuidName(Major).c_str(),
                   Types);
        for (TypeIndex = 0; TypeIndex < Types; TypeIndex++)
        {
            if (FAILED(Handler->GetMediaTypeByIndex(TypeIndex, &Type)))
                continue;
            sprintf_s(Prefix, "  sd %lu type %lu", Index, TypeIndex);
            CheckDumpMediaType(Prefix, Type.Get());
        }

        hr = Handler->GetCurrentMediaType(&Type);
        CheckPrint("  sd %lu: current %s", Index, CheckHrName(hr).c_str());
        Type.Reset();
        hr = Handler->GetMediaTypeByIndex(Types, &Type);
        CheckPrint("  sd %lu: type past end %s", Index, CheckHrName(hr).c_str());
    }
}

static
VOID
CheckOneSource(
    _Inout_ CheckContext& Context,
    _In_z_ PCSTR Name,
    _In_ REFCLSID Handler,
    _In_ const std::wstring& Path)
{
    ComPtr<IMFPresentationDescriptor> Presentation;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFGetService> Services;
    ComPtr<IMFRateSupport> RateSupport;
    ComPtr<IMFRateControl> RateControl;
    std::vector<CheckStream> Streams;
    PROPVARIANT Start;
    DWORD Characteristics = 0;
    BOOLEAN Pulled;
    UINT Round;
    float Rate;
    BOOL Thin;
    HRESULT hr;

    CheckPrint("[source %s]", Name);
    if (GetFileAttributesW(Path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        CheckPrint("  clip missing");
        return;
    }

    hr = CheckCreateSource(Context, Handler, Path, TRUE, Source);
    if (FAILED(hr))
        return;

    hr = Source->GetCharacteristics(&Characteristics);
    CheckPrint("  characteristics: %s 0x%lX", CheckHrName(hr).c_str(), Characteristics);

    hr = Source.As(&Services);
    CheckPrint("  IMFGetService: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        hr = Services->GetService(MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateSupport));
        CheckPrint("  rate support: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            Rate = 0;
            hr = RateSupport->GetFastestRate(MFRATE_FORWARD, FALSE, &Rate);
            CheckPrint("  fastest forward: %s %g", CheckHrName(hr).c_str(), Rate);
            Rate = 0;
            hr = RateSupport->GetFastestRate(MFRATE_FORWARD, TRUE, &Rate);
            CheckPrint("  fastest forward thinned: %s %g", CheckHrName(hr).c_str(), Rate);
            Rate = 0;
            hr = RateSupport->GetSlowestRate(MFRATE_REVERSE, FALSE, &Rate);
            CheckPrint("  slowest reverse: %s %g", CheckHrName(hr).c_str(), Rate);
            Rate = 0;
            hr = RateSupport->IsRateSupported(FALSE, 2.0f, &Rate);
            CheckPrint("  rate 2 supported: %s %g", CheckHrName(hr).c_str(), Rate);
        }
        hr = Services->GetService(MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&RateControl));
        CheckPrint("  rate control: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            Rate = 0;
            Thin = TRUE;
            hr = RateControl->GetRate(&Thin, &Rate);
            CheckPrint("  rate: %s %g thin %d", CheckHrName(hr).c_str(), Rate, Thin);
        }
    }

    hr = Source->CreatePresentationDescriptor(&Presentation);
    CheckPrint("  presentation: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        Source->Shutdown();
        return;
    }
    CheckDescribe(Presentation.Get());

    PropVariantInit(&Start);
    Start.vt = VT_I8;
    Start.hVal.QuadPart = 0;
    hr = Source->Start(Presentation.Get(), &GUID_NULL, &Start);
    CheckPrint("  start: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        CheckDrainSource(Source.Get(), MESourceStarted, Streams);
        for (CheckStream& Entry : Streams)
        {
            CHAR Prefix[64];

            sprintf_s(Prefix, "  stream %lu:", Entry.Identifier);
            CheckDrainStream(Prefix, Entry);
        }

        for (Round = 0; Round < CHECK_SAMPLES_SHOWN; Round++)
        {
            for (CheckStream& Entry : Streams)
                CheckPullSample(Entry, TRUE);
        }

        /* Seek to one second; the source answers with updated streams then seeked events */
        Start.hVal.QuadPart = 10000000;
        hr = Source->Start(Presentation.Get(), &GUID_NULL, &Start);
        CheckPrint("  seek: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            std::vector<CheckStream> Updated;

            CheckDrainSource(Source.Get(), MESourceSeeked, Updated);
            for (CheckStream& Entry : Streams)
            {
                CHAR Prefix[64];

                sprintf_s(Prefix, "  stream %lu:", Entry.Identifier);
                CheckDrainStream(Prefix, Entry);
                Entry.Count = 0;
                CheckPullSample(Entry, TRUE);
            }
        }

        do
        {
            Pulled = FALSE;
            for (CheckStream& Entry : Streams)
                Pulled = CheckPullSample(Entry, FALSE) || Pulled;
        } while (Pulled);
        CheckDrainSource(Source.Get(), MEEndOfPresentation, Streams);

        hr = Source->Stop();
        CheckPrint("  stop: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            CheckDrainSource(Source.Get(), MESourceStopped, Streams);
            for (CheckStream& Entry : Streams)
            {
                CHAR Prefix[64];

                sprintf_s(Prefix, "  stream %lu:", Entry.Identifier);
                CheckDrainStream(Prefix, Entry);
            }
        }
    }

    hr = Source->Shutdown();
    CheckPrint("  shutdown: %s", CheckHrName(hr).c_str());
    hr = Source->GetCharacteristics(&Characteristics);
    CheckPrint("  after shutdown: %s", CheckHrName(hr).c_str());
}

VOID
CheckSources(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFMediaSource> Source;
    HRESULT hr;

    CheckOneSource(Context, "avc_aac.mp4", CheckClsidMpeg4Handler, Context.Clips.AvcAac);
    CheckOneSource(Context, "avc_frag.mp4", CheckClsidMpeg4Handler, Context.Clips.AvcFragmented);
    CheckOneSource(Context, "aac.m4a", CheckClsidMpeg4Handler, Context.Clips.AacOnly);
    CheckOneSource(Context, "hevc.mp4", CheckClsidMpeg4Handler, Context.Clips.Hevc);
    CheckOneSource(Context, "tone.mp3", CheckClsidMp3Handler, Context.Clips.Mp3);
    CheckOneSource(Context, "tone.wav", CheckClsidWavHandler, Context.Clips.Wave);
    CheckOneSource(Context, "tone.aac", CheckClsidAdtsHandler, Context.Clips.Adts);

    /* AV1 clips from maketestclips, when they were copied in */
    CheckOneSource(Context, "av1.mp4", CheckClsidMpeg4Handler, Context.Clips.Directory + L"\\av1.mp4");
    CheckOneSource(Context, "av1.webm", CheckClsidMkvHandler, Context.Clips.Directory + L"\\av1.webm");

    /* Each handler given a file of another format */
    CheckPrint("[source mismatched]");
    hr = CheckCreateSource(Context, CheckClsidMpeg4Handler, Context.Clips.Wave, FALSE, Source);
    CheckPrint("  mp4 handler on wav: %s", CheckHrName(hr).c_str());
    hr = CheckCreateSource(Context, CheckClsidWavHandler, Context.Clips.AvcAac, FALSE, Source);
    CheckPrint("  wav handler on mp4: %s", CheckHrName(hr).c_str());
    hr = CheckCreateSource(Context, CheckClsidMp3Handler, Context.Clips.Wave, FALSE, Source);
    CheckPrint("  mp3 handler on wav: %s", CheckHrName(hr).c_str());
    hr = CheckCreateSource(Context, CheckClsidAdtsHandler, Context.Clips.AvcAac, FALSE, Source);
    CheckPrint("  adts handler on mp4: %s", CheckHrName(hr).c_str());
}
