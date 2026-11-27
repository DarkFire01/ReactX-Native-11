/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media sinks from mfsrcsnk: MP4, fragmented MP4, WAVE and MP3 output
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <algorithm>
#include <map>

/* The interface the ReactX sink factories serve; the public functions live in mf.dll */
MIDL_INTERFACE("5c0e8b2e-7d31-4a4f-9b8e-2f6c1d4a7e10")
ICheckSinkFactory : public IUnknown
{
public:
    virtual
    HRESULT
    STDMETHODCALLTYPE
    CreateMediaSink(
        _In_ IMFByteStream* ByteStream,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_opt_ IMFAttributes* Configuration,
        _COM_Outptr_ IMFMediaSink** Sink) = 0;
};

static const CLSID CheckClsidMpeg4Sink = { 0xa22c4fc7, 0x6e91, 0x4e1d, { 0x89, 0xe9, 0x53, 0xb2, 0x66, 0x7b, 0x72, 0xba } };
static const CLSID CheckClsidFragmentedSink = { 0x60f9f51e, 0x4613, 0x4b35, { 0xae, 0x88, 0x33, 0x25, 0x42, 0xb5, 0x67, 0xb8 } };
static const CLSID CheckClsidMp3Sink = { 0xe54cdfaf, 0x2381, 0x4cad, { 0xab, 0x99, 0xf3, 0x85, 0x17, 0x12, 0x7d, 0x5c } };
static const CLSID CheckClsidAdtsSink = { 0xd7ca55ab, 0x5022, 0x4db3, { 0xa5, 0x99, 0xab, 0xaf, 0xa3, 0x58, 0xe6, 0xf3 } };
static const CLSID CheckClsidMpeg4Handler = { 0x271c3902, 0x6095, 0x4c45, { 0xa2, 0x2f, 0x20, 0x09, 0x18, 0x16, 0xee, 0x9e } };
static const CLSID CheckClsidMp3Handler = { 0xa82e50ba, 0x8e92, 0x41eb, { 0x9d, 0xf2, 0x43, 0x3f, 0x50, 0xec, 0x29, 0x93 } };
static const CLSID CheckClsidWavHandler = { 0x42c9b9f5, 0x16fc, 0x47ef, { 0xaf, 0x22, 0xda, 0x05, 0xf7, 0xc8, 0x42, 0xe3 } };
static const CLSID CheckClsidAdtsHandler = { 0x926f41f7, 0x003e, 0x4382, { 0x9e, 0x84, 0x9e, 0x95, 0x3b, 0xe1, 0x05, 0x62 } };

enum class CheckSinkKind
{
    Mpeg4,
    Fragmented,
    Wave,
    Mp3,
    Adts,
};

/* One source stream feeding one stream sink */
struct CheckFeed
{
    ComPtr<IMFMediaStream> Source;
    ComPtr<IMFStreamSink> Sink;
    ComPtr<IMFMediaType> Type;
    std::vector<std::string> Events;
    UINT32 Requests;
    UINT32 Written;
    BOOLEAN SourceEnded;
    BOOLEAN MarkerPlaced;
    BOOLEAN MarkerSeen;
};

static
HRESULT
CheckCreateSink(
    _In_ const CheckContext& Context,
    _In_ CheckSinkKind Kind,
    _In_ IMFByteStream* Output,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Out_ ComPtr<IMFMediaSink>& Sink)
{
    ComPtr<ICheckSinkFactory> Factory;
    IMFMediaType* Types[2] = { Video, Audio };
    const CLSID* Clsid = nullptr;
    HRESULT hr;

    if (Kind == CheckSinkKind::Wave)
    {
        using WaveCreate = HRESULT(STDAPICALLTYPE*)(IMFByteStream*, IMFMediaType*, IMFMediaSink**);
        HMODULE Module = (Context.SrcSnk != nullptr) ? Context.SrcSnk : GetModuleHandleW(L"mfsrcsnk.dll");
        WaveCreate Create = Module ? reinterpret_cast<WaveCreate>(GetProcAddress(Module, "MFCreateWAVEMediaSink"))
                                   : nullptr;

        if (Create == nullptr)
            return E_NOINTERFACE;
        return Create(Output, Audio, &Sink);
    }

    if (Context.SrcSnk == nullptr)
    {
        switch (Kind)
        {
            case CheckSinkKind::Mpeg4:
                return MFCreateMPEG4MediaSink(Output, Video, Audio, &Sink);
            case CheckSinkKind::Fragmented:
                return MFCreateFMPEG4MediaSink(Output, Video, Audio, &Sink);
            case CheckSinkKind::Mp3:
                return MFCreateMP3MediaSink(Output, &Sink);
            case CheckSinkKind::Adts:
                return MFCreateADTSMediaSink(Output, Audio, &Sink);
            default:
                return E_INVALIDARG;
        }
    }

    switch (Kind)
    {
        case CheckSinkKind::Mpeg4:
            Clsid = &CheckClsidMpeg4Sink;
            break;
        case CheckSinkKind::Fragmented:
            Clsid = &CheckClsidFragmentedSink;
            break;
        case CheckSinkKind::Mp3:
            Clsid = &CheckClsidMp3Sink;
            Types[0] = nullptr;
            Types[1] = nullptr;
            break;
        case CheckSinkKind::Adts:
            Clsid = &CheckClsidAdtsSink;
            Types[0] = nullptr;
            break;
        default:
            return E_INVALIDARG;
    }

    hr = CheckCreateSrcSnkClass(Context, *Clsid, IID_PPV_ARGS(&Factory));
    if (FAILED(hr))
        return hr;

    /* Absent streams are left out the way the public functions leave them out */
    if (Kind == CheckSinkKind::Mp3)
        return Factory->CreateMediaSink(Output, 1, Types, nullptr, &Sink);
    if (Kind == CheckSinkKind::Adts)
        return Factory->CreateMediaSink(Output, 1, Types + 1, nullptr, &Sink);
    return Factory->CreateMediaSink(Output, 2, Types, nullptr, &Sink);
}

/* Reads one sample from a started source stream; null at the end */
static
ComPtr<IMFSample>
CheckNextSourceSample(
    _Inout_ CheckFeed& Feed)
{
    ComPtr<IMFMediaEvent> Event;
    ComPtr<IMFSample> Sample;
    MediaEventType Type;
    PROPVARIANT Value;

    if (Feed.SourceEnded || FAILED(Feed.Source->RequestSample(nullptr)))
    {
        Feed.SourceEnded = TRUE;
        return nullptr;
    }

    for (;;)
    {
        if (FAILED(CheckWaitEvent(Feed.Source.Get(), 5000, Event)))
        {
            Feed.SourceEnded = TRUE;
            return nullptr;
        }
        Event->GetType(&Type);
        if (Type == MEEndOfStream)
        {
            Feed.SourceEnded = TRUE;
            return nullptr;
        }
        if (Type != MEMediaSample)
            continue;

        PropVariantInit(&Value);
        Event->GetValue(&Value);
        if (Value.vt == VT_UNKNOWN)
            Value.punkVal->QueryInterface(IID_PPV_ARGS(&Sample));
        PropVariantClear(&Value);
        return Sample;
    }
}

/* Records what a stream sink reported; requests are counted rather than listed */
static
VOID
CheckDrainSinkEvents(
    _Inout_ CheckFeed& Feed)
{
    ComPtr<IMFMediaEvent> Event;
    MediaEventType Type;
    HRESULT Status;

    while (SUCCEEDED(Feed.Sink->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event)))
    {
        Event->GetType(&Type);
        Event->GetStatus(&Status);
        if (Type == MEStreamSinkRequestSample)
        {
            Feed.Requests++;
            if (Feed.Events.empty() || Feed.Events.back() != "MEStreamSinkRequestSample")
                Feed.Events.push_back("MEStreamSinkRequestSample");
            continue;
        }
        if (Type == MEStreamSinkMarker)
            Feed.MarkerSeen = TRUE;
        Feed.Events.push_back(CheckEventName(Type) + (SUCCEEDED(Status) ? "" : " " + CheckHrName(Status)));
    }
}

/* Waits for a BeginFinalize to finish */
class CheckFinalizeWait final : public IMFAsyncCallback
{
public:
    CheckFinalizeWait()
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~CheckFinalizeWait()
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

static
UINT32
CheckBe32(
    _In_reads_bytes_(4) const UINT8* Data)
{
    return ((UINT32)Data[0] << 24) | ((UINT32)Data[1] << 16) | ((UINT32)Data[2] << 8) | Data[3];
}

/* Prints the box tree of an ISO file, with the header fields that describe the timing */
static
VOID
CheckDumpBoxes(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ UINT32 Depth,
    _Inout_ std::map<std::string, UINT32>& Repeats)
{
    static const char* Containers[] = { "moov", "trak", "mdia", "minf", "stbl", "edts", "mvex", "moof", "traf",
                                        "dinf", "udta", "mfra" };
    SIZE_T Offset = 0;

    while (Offset + 8 <= Size)
    {
        UINT64 BoxSize = CheckBe32(Data + Offset);
        SIZE_T Header = 8;
        const UINT8* Body;
        SIZE_T BodySize;
        char Type[5] = {};
        char Line[256];
        std::string Indent(Depth * 2, ' ');
        BOOLEAN IsContainer = FALSE;

        memcpy(Type, Data + Offset + 4, 4);
        if (BoxSize == 1 && Offset + 16 <= Size)
        {
            BoxSize = ((UINT64)CheckBe32(Data + Offset + 8) << 32) | CheckBe32(Data + Offset + 12);
            Header = 16;
        }
        else if (BoxSize == 0)
        {
            BoxSize = Size - Offset;
        }
        if (BoxSize < Header || BoxSize > Size - Offset)
        {
            CheckPrint("  %sbad box at %zu", Indent.c_str(), Offset);
            return;
        }

        Body = Data + Offset + Header;
        BodySize = (SIZE_T)BoxSize - Header;

        /* Fragments repeat; only the first two of each kind at the top are shown */
        if (Depth == 0 && (strcmp(Type, "moof") == 0 || strcmp(Type, "mdat") == 0))
        {
            if (++Repeats[Type] > 2)
            {
                Offset += (SIZE_T)BoxSize;
                continue;
            }
        }

        sprintf_s(Line, "  %s%s", Indent.c_str(), Type);
        if (strcmp(Type, "ftyp") == 0 && BodySize >= 8)
        {
            std::string Brands;
            SIZE_T Brand;

            for (Brand = 8; Brand + 4 <= BodySize; Brand += 4)
                Brands += " " + std::string((const char*)Body + Brand, 4);
            sprintf_s(Line, "  %sftyp %.4s minor %u compatible%s", Indent.c_str(), (const char*)Body,
                      CheckBe32(Body + 4), Brands.c_str());
        }
        else if ((strcmp(Type, "mvhd") == 0 || strcmp(Type, "mdhd") == 0) && BodySize >= 24)
        {
            if (Body[0] == 1 && BodySize >= 32)
                sprintf_s(Line, "  %s%s v1 timescale %u duration %llu", Indent.c_str(), Type, CheckBe32(Body + 20),
                          ((UINT64)CheckBe32(Body + 24) << 32) | CheckBe32(Body + 28));
            else
                sprintf_s(Line, "  %s%s v0 timescale %u duration %u", Indent.c_str(), Type, CheckBe32(Body + 12),
                          CheckBe32(Body + 16));
        }
        else if (strcmp(Type, "tkhd") == 0 && BodySize >= 84)
        {
            SIZE_T Field = (Body[0] == 1) ? 20 : 12;

            sprintf_s(Line, "  %stkhd v%u flags %u id %u size %ux%u", Indent.c_str(), Body[0], CheckBe32(Body) & 0xFFFFFF,
                      CheckBe32(Body + Field), CheckBe32(Body + BodySize - 8) >> 16, CheckBe32(Body + BodySize - 4) >> 16);
        }
        else if (strcmp(Type, "hdlr") == 0 && BodySize >= 12)
        {
            sprintf_s(Line, "  %shdlr %.4s", Indent.c_str(), (const char*)Body + 8);
        }
        else if (strcmp(Type, "stsd") == 0 && BodySize >= 16)
        {
            sprintf_s(Line, "  %sstsd %u entry %.4s size %u", Indent.c_str(), CheckBe32(Body + 4),
                      (const char*)Body + 12, CheckBe32(Body + 8));
        }
        else if ((strcmp(Type, "stts") == 0 || strcmp(Type, "ctts") == 0 || strcmp(Type, "stss") == 0 ||
                  strcmp(Type, "stsc") == 0 || strcmp(Type, "stco") == 0 || strcmp(Type, "co64") == 0 ||
                  strcmp(Type, "elst") == 0) && BodySize >= 8)
        {
            sprintf_s(Line, "  %s%s %u entries", Indent.c_str(), Type, CheckBe32(Body + 4));
        }
        else if (strcmp(Type, "stsz") == 0 && BodySize >= 12)
        {
            sprintf_s(Line, "  %sstsz size %u count %u", Indent.c_str(), CheckBe32(Body + 4), CheckBe32(Body + 8));
        }
        else if (strcmp(Type, "trex") == 0 && BodySize >= 24)
        {
            sprintf_s(Line, "  %strex track %u duration %u size %u flags %08X", Indent.c_str(), CheckBe32(Body + 4),
                      CheckBe32(Body + 12), CheckBe32(Body + 16), CheckBe32(Body + 20));
        }
        else if (strcmp(Type, "tfhd") == 0 && BodySize >= 8)
        {
            sprintf_s(Line, "  %stfhd flags %06X track %u", Indent.c_str(), CheckBe32(Body) & 0xFFFFFF,
                      CheckBe32(Body + 4));
        }
        else if (strcmp(Type, "trun") == 0 && BodySize >= 8)
        {
            sprintf_s(Line, "  %strun flags %06X count %u", Indent.c_str(), CheckBe32(Body) & 0xFFFFFF,
                      CheckBe32(Body + 4));
        }
        else if (strcmp(Type, "tfdt") == 0 && BodySize >= 8)
        {
            sprintf_s(Line, "  %stfdt v%u", Indent.c_str(), Body[0]);
        }
        else if (strcmp(Type, "mdat") == 0)
        {
            sprintf_s(Line, "  %smdat", Indent.c_str());
        }
        CheckPrint("%s", Line);

        for (const char* Container : Containers)
        {
            if (strcmp(Type, Container) == 0)
                IsContainer = TRUE;
        }
        if (IsContainer)
            CheckDumpBoxes(Body, BodySize, Depth + 1, Repeats);

        Offset += (SIZE_T)BoxSize;
    }

    if (Depth == 0)
    {
        for (const auto& Entry : Repeats)
            CheckPrint("  %s boxes: %u", Entry.first.c_str(), Entry.second);
    }
}

/* Plays the written file back and prints its streams and sample counts */
static
VOID
CheckReadBack(
    _In_ const CheckContext& Context,
    _In_ REFCLSID Handler,
    _In_ const std::wstring& Path)
{
    ComPtr<IMFPresentationDescriptor> Presentation;
    ComPtr<IMFStreamDescriptor> Descriptor;
    ComPtr<IMFMediaTypeHandler> TypeHandler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaSource> Source;
    UINT64 Duration = 0;
    DWORD Count = 0;
    DWORD Index;
    BOOL Selected;
    CHAR Prefix[64];
    HRESULT hr;

    hr = CheckCreateSource(Context, Handler, Path, FALSE, Source);
    CheckPrint("  read back: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    if (SUCCEEDED(Source->CreatePresentationDescriptor(&Presentation)))
    {
        Presentation->GetUINT64(MF_PD_DURATION, &Duration);
        Presentation->GetStreamDescriptorCount(&Count);
        CheckPrint("  read back duration %llu streams %lu", Duration, Count);
        for (Index = 0; Index < Count; Index++)
        {
            if (FAILED(Presentation->GetStreamDescriptorByIndex(Index, &Selected, &Descriptor)) ||
                FAILED(Descriptor->GetMediaTypeHandler(&TypeHandler)) ||
                FAILED(TypeHandler->GetMediaTypeByIndex(0, &Type)))
            {
                continue;
            }
            sprintf_s(Prefix, "  read back %lu", Index);
            CheckDumpMediaType(Prefix, Type.Get());
        }
    }

    Source->Shutdown();
}

static
VOID
CheckOneSink(
    _Inout_ CheckContext& Context,
    _In_z_ PCSTR Name,
    _In_ CheckSinkKind Kind,
    _In_ REFCLSID InputHandler,
    _In_ const std::wstring& InputPath,
    _In_z_ PCWSTR OutputName,
    _In_ REFCLSID OutputHandler)
{
    ComPtr<IMFPresentationDescriptor> Presentation;
    ComPtr<IMFFinalizableMediaSink> Finalizable;
    ComPtr<IMFPresentationTimeSource> TimeSource;
    ComPtr<IMFPresentationClock> Clock;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFByteStream> Output;
    ComPtr<IMFMediaType> Video;
    ComPtr<IMFMediaType> Audio;
    ComPtr<IMFMediaEvent> Event;
    std::vector<CheckFeed> Feeds;
    std::wstring OutputPath = Context.OutDirectory + L"\\" + OutputName;
    std::vector<UINT8> Written;
    ULONGLONG Deadline;
    PROPVARIANT Start;
    MediaEventType Type;
    DWORD Characteristics = 0;
    DWORD Count = 0;
    DWORD Index;
    BOOLEAN Busy;
    BOOL Selected;
    HRESULT hr;

    CheckPrint("[sink %s]", Name);
    if (GetFileAttributesW(InputPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        CheckPrint("  clip missing");
        return;
    }

    /* The input source decides which streams the sink gets */
    hr = CheckCreateSource(Context, InputHandler, InputPath, FALSE, Source);
    if (FAILED(hr) || FAILED(Source->CreatePresentationDescriptor(&Presentation)))
    {
        CheckPrint("  input: %s", CheckHrName(hr).c_str());
        return;
    }
    Presentation->GetStreamDescriptorCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        ComPtr<IMFStreamDescriptor> Descriptor;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFMediaType> Native;
        GUID Major = GUID_NULL;

        Presentation->GetStreamDescriptorByIndex(Index, &Selected, &Descriptor);
        Descriptor->GetMediaTypeHandler(&Handler);
        Handler->GetMediaTypeByIndex(0, &Native);
        Native->GetGUID(MF_MT_MAJOR_TYPE, &Major);
        if (Major == MFMediaType_Video && Video == nullptr && Kind != CheckSinkKind::Wave &&
            Kind != CheckSinkKind::Mp3 && Kind != CheckSinkKind::Adts)
            Video = Native;
        else if (Major == MFMediaType_Audio && Audio == nullptr)
            Audio = Native;
        else
            Presentation->DeselectStream(Index);
    }

    DeleteFileW(OutputPath.c_str());
    hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, OutputPath.c_str(),
                      &Output);
    if (SUCCEEDED(hr))
        hr = CheckCreateSink(Context, Kind, Output.Get(), Video.Get(), Audio.Get(), Sink);
    CheckPrint("  create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        Source->Shutdown();
        return;
    }

    hr = Sink->GetCharacteristics(&Characteristics);
    CheckPrint("  characteristics: %s 0x%lX", CheckHrName(hr).c_str(), Characteristics);
    hr = Sink.As(&Finalizable);
    CheckPrint("  finalizable: %s", CheckHrName(hr).c_str());

    Count = 0;
    hr = Sink->GetStreamSinkCount(&Count);
    CheckPrint("  stream sinks: %s %lu", CheckHrName(hr).c_str(), Count);
    for (Index = 0; Index < Count; Index++)
    {
        ComPtr<IMFStreamSink> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFMediaType> Current;
        ComPtr<IMFMediaSink> Owner;
        DWORD Identifier = 0;
        DWORD Types = 0;
        CHAR Prefix[64];

        if (FAILED(Sink->GetStreamSinkByIndex(Index, &Stream)))
            continue;
        Stream->GetIdentifier(&Identifier);
        hr = Stream->GetMediaSink(&Owner);
        CheckPrint("  stream sink %lu: id %lu owner %s", Index, Identifier,
                   SUCCEEDED(hr) && Owner.Get() == Sink.Get() ? "same" : CheckHrName(hr).c_str());
        if (SUCCEEDED(Stream->GetMediaTypeHandler(&Handler)))
        {
            hr = Handler->GetMediaTypeCount(&Types);
            CheckPrint("  stream sink %lu: types %s %lu", Index, CheckHrName(hr).c_str(), Types);
            hr = Handler->GetCurrentMediaType(&Current);
            CheckPrint("  stream sink %lu: current %s", Index, CheckHrName(hr).c_str());
            sprintf_s(Prefix, "  stream sink %lu current", Index);
            if (SUCCEEDED(hr))
                CheckDumpMediaType(Prefix, Current.Get());
        }
    }
    /* The MP3 sink takes its type on the stream sink */
    if (Kind == CheckSinkKind::Mp3 && Count > 0)
    {
        ComPtr<IMFStreamSink> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;

        Sink->GetStreamSinkByIndex(0, &Stream);
        Stream->GetMediaTypeHandler(&Handler);
        hr = Handler->IsMediaTypeSupported(Audio.Get(), nullptr);
        CheckPrint("  stream sink 0: supported %s", CheckHrName(hr).c_str());
        hr = Handler->SetCurrentMediaType(Audio.Get());
        CheckPrint("  stream sink 0: set type %s", CheckHrName(hr).c_str());
    }

    {
        ComPtr<IMFStreamSink> Added;

        hr = Sink->AddStreamSink(9, Audio.Get(), &Added);
        CheckPrint("  add stream sink: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = Sink->RemoveStreamSink(9);
            CheckPrint("  remove stream sink: %s", CheckHrName(hr).c_str());
        }
        hr = Sink->RemoveStreamSink(7);
        CheckPrint("  remove missing stream sink: %s", CheckHrName(hr).c_str());
    }

    /* Start the source, then pair its streams with the sink's in order */
    PropVariantInit(&Start);
    Start.vt = VT_I8;
    Start.hVal.QuadPart = 0;
    hr = Source->Start(Presentation.Get(), &GUID_NULL, &Start);
    while (SUCCEEDED(hr) && SUCCEEDED(CheckWaitEvent(Source.Get(), 5000, Event)))
    {
        PROPVARIANT Value;
        CheckFeed Feed = {};

        Event->GetType(&Type);
        if (Type == MESourceStarted)
            break;
        if (Type != MENewStream)
            continue;

        PropVariantInit(&Value);
        Event->GetValue(&Value);
        if (Value.vt == VT_UNKNOWN)
            Value.punkVal->QueryInterface(IID_PPV_ARGS(&Feed.Source));
        PropVariantClear(&Value);
        Feeds.push_back(Feed);
    }

    /* The sink lists video first; the sources list audio first */
    std::sort(Feeds.begin(), Feeds.end(), [](const CheckFeed& Left, const CheckFeed& Right)
    {
        ComPtr<IMFStreamDescriptor> Descriptor;
        ComPtr<IMFMediaTypeHandler> Handler;
        GUID LeftMajor = GUID_NULL;
        GUID RightMajor = GUID_NULL;

        Left.Source->GetStreamDescriptor(&Descriptor);
        Descriptor->GetMediaTypeHandler(&Handler);
        Handler->GetMajorType(&LeftMajor);
        Right.Source->GetStreamDescriptor(&Descriptor);
        Descriptor->GetMediaTypeHandler(&Handler);
        Handler->GetMajorType(&RightMajor);
        return LeftMajor == MFMediaType_Video && RightMajor != MFMediaType_Video;
    });
    for (Index = 0; Index < Feeds.size() && Index < Count; Index++)
        Sink->GetStreamSinkByIndex(Index, &Feeds[Index].Sink);
    Feeds.resize(std::min<SIZE_T>(Feeds.size(), Count));

    hr = MFCreatePresentationClock(&Clock);
    if (SUCCEEDED(hr))
        hr = MFCreateSystemTimeSource(&TimeSource);
    if (SUCCEEDED(hr))
        hr = Clock->SetTimeSource(TimeSource.Get());
    if (SUCCEEDED(hr))
        hr = Sink->SetPresentationClock(Clock.Get());
    CheckPrint("  set clock: %s", CheckHrName(hr).c_str());
    for (CheckFeed& Feed : Feeds)
    {
        CheckDrainSinkEvents(Feed);
        Feed.Events.push_back("(start)");
    }
    if (SUCCEEDED(hr))
        hr = Clock->Start(0);
    CheckPrint("  clock start: %s", CheckHrName(hr).c_str());

    /* Feed every request until the sources run dry, then mark the end of each stream */
    Deadline = GetTickCount64() + 60000;
    do
    {
        Busy = FALSE;
        for (CheckFeed& Feed : Feeds)
        {
            CheckDrainSinkEvents(Feed);
            while (Feed.Requests > 0 && !Feed.SourceEnded)
            {
                ComPtr<IMFSample> Sample = CheckNextSourceSample(Feed);

                if (Sample == nullptr)
                    break;
                Feed.Requests--;
                hr = Feed.Sink->ProcessSample(Sample.Get());
                if (FAILED(hr))
                    CheckPrint("  process sample: %s", CheckHrName(hr).c_str());
                Feed.Written++;
            }
            if (Feed.SourceEnded && !Feed.MarkerPlaced)
            {
                PROPVARIANT Context;

                PropVariantInit(&Context);
                Context.vt = VT_UI4;
                Context.ulVal = 7;
                hr = Feed.Sink->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, &Context);
                if (FAILED(hr))
                {
                    CheckPrint("  end of segment marker: %s", CheckHrName(hr).c_str());
                    hr = Feed.Sink->PlaceMarker(MFSTREAMSINK_MARKER_DEFAULT, nullptr, &Context);
                    CheckPrint("  default marker: %s", CheckHrName(hr).c_str());
                    if (FAILED(hr))
                        Feed.MarkerSeen = TRUE;
                }
                Feed.MarkerPlaced = TRUE;
            }
            if (!Feed.MarkerSeen)
                Busy = TRUE;
        }
        if (Busy)
            Sleep(1);
    } while (Busy && GetTickCount64() < Deadline);

    hr = Clock->Stop();
    CheckPrint("  clock stop: %s", CheckHrName(hr).c_str());
    Sleep(50);
    for (CheckFeed& Feed : Feeds)
        CheckDrainSinkEvents(Feed);

    if (Finalizable != nullptr)
    {
        CheckFinalizeWait* Wait = new CheckFinalizeWait;

        hr = Finalizable->BeginFinalize(Wait, nullptr);
        if (SUCCEEDED(hr))
        {
            if (WaitForSingleObject(Wait->Done, 20000) != WAIT_OBJECT_0)
                hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            else
                hr = Finalizable->EndFinalize(Wait->Async.Get());
        }
        Wait->Release();
        CheckPrint("  finalize: %s", CheckHrName(hr).c_str());
    }

    for (Index = 0; Index < Feeds.size(); Index++)
    {
        std::string Line;

        for (const std::string& Entry : Feeds[Index].Events)
            Line += " " + Entry;
        CheckPrint("  stream sink %lu: wrote %u, events%s", Index, Feeds[Index].Written, Line.c_str());
    }

    hr = Sink->Shutdown();
    CheckPrint("  shutdown: %s", CheckHrName(hr).c_str());
    hr = Sink->GetCharacteristics(&Characteristics);
    CheckPrint("  after shutdown: %s", CheckHrName(hr).c_str());
    Source->Shutdown();
    Output->Close();
    Output.Reset();

    {
        HANDLE File = CreateFileW(OutputPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD Read = 0;

        if (File != INVALID_HANDLE_VALUE)
        {
            Written.resize(GetFileSize(File, nullptr));
            if (!Written.empty())
                ReadFile(File, Written.data(), (DWORD)Written.size(), &Read, nullptr);
            CloseHandle(File);
        }
        CheckNote("%s output %zu bytes", Name, Written.size());
    }

    if (Kind == CheckSinkKind::Mpeg4 || Kind == CheckSinkKind::Fragmented)
    {
        std::map<std::string, UINT32> Repeats;

        CheckDumpBoxes(Written.data(), Written.size(), 0, Repeats);
    }
    else if (Written.size() >= 16)
    {
        CHAR Head[64] = "";

        for (Index = 0; Index < 16; Index++)
            sprintf_s(Head + Index * 2, sizeof(Head) - Index * 2, "%02X", Written[Index]);
        CheckPrint("  head %s", Head);
    }

    CheckReadBack(Context, OutputHandler, OutputPath);
}

VOID
CheckSinks(
    _Inout_ CheckContext& Context)
{
    CheckOneSink(Context, "mp4", CheckSinkKind::Mpeg4, CheckClsidMpeg4Handler, Context.Clips.AvcAac, L"sink.mp4",
                 CheckClsidMpeg4Handler);
    CheckOneSink(Context, "fmp4", CheckSinkKind::Fragmented, CheckClsidMpeg4Handler, Context.Clips.AvcAac,
                 L"sink_frag.mp4", CheckClsidMpeg4Handler);
    CheckOneSink(Context, "wave", CheckSinkKind::Wave, CheckClsidWavHandler, Context.Clips.Wave, L"sink.wav",
                 CheckClsidWavHandler);
    CheckOneSink(Context, "mp3", CheckSinkKind::Mp3, CheckClsidMp3Handler, Context.Clips.Mp3, L"sink.mp3",
                 CheckClsidMp3Handler);
    CheckOneSink(Context, "adts", CheckSinkKind::Adts, CheckClsidMpeg4Handler, Context.Clips.AacOnly, L"sink.aac",
                 CheckClsidAdtsHandler);
}
