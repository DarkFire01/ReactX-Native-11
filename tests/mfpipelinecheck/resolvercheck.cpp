/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source resolver, renderers, sink exports and the other mf.dll helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <d3d9.h>
#include <dxva2api.h>
#include <evr.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <propvarutil.h>
#include <algorithm>

/* Waits for a resolver or activate callback */
class ResolverWait final : public IMFAsyncCallback
{
public:
    ResolverWait()
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~ResolverWait()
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
        InterlockedIncrement(&Calls);
        SetEvent(Done);
        return S_OK;
    }

    HANDLE Done;
    ComPtr<IMFAsyncResult> Async;
    LONG Calls = 0;

private:
    LONG References = 1;
};

static
PCSTR
ResolverTypeName(
    _In_ MF_OBJECT_TYPE Type)
{
    switch (Type)
    {
    case MF_OBJECT_MEDIASOURCE:
        return "mediasource";
    case MF_OBJECT_BYTESTREAM:
        return "bytestream";
    case MF_OBJECT_INVALID:
        return "invalid";
    default:
        return "other";
    }
}

static
std::string
ResolverFileName(
    _In_ const std::wstring& Path)
{
    size_t Slash = Path.find_last_of(L'\\');
    std::wstring Name = (Slash == std::wstring::npos) ? Path : Path.substr(Slash + 1);
    std::string Narrow;

    for (WCHAR Char : Name)
        Narrow.push_back((CHAR)(Char < 0x80 ? Char : '?'));
    return Narrow;
}

/* What a created object is, printed the same way for every path */
static
VOID
ResolverDescribe(
    _In_z_ PCSTR Prefix,
    _In_ MF_OBJECT_TYPE Type,
    _In_opt_ IUnknown* Object)
{
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFByteStream> Stream;
    ComPtr<IMFPresentationDescriptor> Descriptor;
    ComPtr<IMFAttributes> Attributes;
    DWORD Characteristics = 0;
    DWORD Streams = 0;
    DWORD Capabilities = 0;
    QWORD Length = 0;
    WCHAR Mime[64] = {};
    HRESULT hr;

    CheckPrint("%s type %s", Prefix, ResolverTypeName(Type));
    if (Object == nullptr)
        return;

    if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(&Source))))
    {
        hr = Source->GetCharacteristics(&Characteristics);
        CheckPrint("%s characteristics %s 0x%lX", Prefix, CheckHrName(hr).c_str(), Characteristics);
        hr = Source->CreatePresentationDescriptor(&Descriptor);
        if (SUCCEEDED(hr))
        {
            Descriptor->GetStreamDescriptorCount(&Streams);
            Descriptor->GetString(MF_PD_MIME_TYPE, Mime, _countof(Mime), nullptr);
        }
        CheckPrint("%s pd %s streams %lu mime \"%ls\"", Prefix, CheckHrName(hr).c_str(), Streams, Mime);
        Source->Shutdown();
    }

    if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(&Stream))))
    {
        Stream->GetCapabilities(&Capabilities);
        Stream->GetLength(&Length);
        CheckPrint("%s stream caps 0x%lX length %llu", Prefix, Capabilities, Length);
        if (SUCCEEDED(Stream.As(&Attributes)))
        {
            UINT32 Count = 0;
            UINT32 Index;
            GUID Key;

            /* Names only; the values hold paths and times */
            Attributes->GetCount(&Count);
            for (Index = 0; Index < Count; Index++)
            {
                if (SUCCEEDED(Attributes->GetItemByIndex(Index, &Key, nullptr)))
                    CheckPrint("%s stream attribute %s", Prefix, CheckGuidName(Key).c_str());
            }
        }
        Stream->Close();
    }
}

static
VOID
ResolverFromUrl(
    _In_ IMFSourceResolver* Resolver,
    _In_z_ PCSTR Label,
    _In_opt_z_ PCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties = nullptr)
{
    ComPtr<IUnknown> Object;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;
    CHAR Prefix[128];
    HRESULT hr;

    hr = Resolver->CreateObjectFromURL(Url, Flags, Properties, &Type, &Object);
    sprintf_s(Prefix, "[resolver] url %s flags 0x%lX", Label, Flags);
    CheckPrint("%s: %s", Prefix, CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
        ResolverDescribe(Prefix, Type, Object.Get());
}

static
VOID
ResolverFromStream(
    _In_ IMFSourceResolver* Resolver,
    _In_z_ PCSTR Label,
    _In_ const std::wstring& Path,
    _In_opt_z_ PCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_z_ PCWSTR ContentType)
{
    ComPtr<IMFByteStream> Stream;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IUnknown> Object;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;
    CHAR Prefix[128];
    HRESULT hr;

    sprintf_s(Prefix, "[resolver] stream %s flags 0x%lX", Label, Flags);
    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, Path.c_str(), &Stream);
    if (FAILED(hr))
    {
        CheckPrint("%s: open %s", Prefix, CheckHrName(hr).c_str());
        return;
    }
    if (ContentType != nullptr && SUCCEEDED(Stream.As(&Attributes)))
        Attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, ContentType);

    hr = Resolver->CreateObjectFromByteStream(Stream.Get(), Url, Flags, nullptr, &Type, &Object);
    CheckPrint("%s: %s", Prefix, CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
        ResolverDescribe(Prefix, Type, Object.Get());
}

static
VOID
ResolverAsync(
    _In_ IMFSourceResolver* Resolver,
    _In_ const CheckContext& Context)
{
    ComPtr<IMFByteStream> Stream;
    ComPtr<IUnknown> Cancel;
    ComPtr<IUnknown> Object;
    ResolverWait* Wait;
    MF_OBJECT_TYPE Type;
    HRESULT hr;

    Wait = new ResolverWait;
    hr = Resolver->BeginCreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &Cancel,
                                            Wait, nullptr);
    CheckPrint("[resolver] async url begin: %s cancel %d", CheckHrName(hr).c_str(), Cancel != nullptr);
    if (SUCCEEDED(hr))
    {
        WaitForSingleObject(Wait->Done, 10000);
        Type = MF_OBJECT_INVALID;
        hr = Resolver->EndCreateObjectFromURL(Wait->Async.Get(), &Type, &Object);
        CheckPrint("[resolver] async url end: %s status %s", CheckHrName(hr).c_str(),
                   CheckHrName(Wait->Async->GetStatus()).c_str());
        ResolverDescribe("[resolver] async url", Type, Object.Get());
        Object.Reset();
        Type = MF_OBJECT_INVALID;
        hr = Resolver->EndCreateObjectFromURL(Wait->Async.Get(), &Type, &Object);
        CheckPrint("[resolver] async url end again: %s type %s", CheckHrName(hr).c_str(), ResolverTypeName(Type));
        Object.Reset();
        hr = Resolver->EndCreateObjectFromByteStream(Wait->Async.Get(), &Type, &Object);
        CheckPrint("[resolver] async url end as stream: %s", CheckHrName(hr).c_str());
        Object.Reset();
    }
    Wait->Release();

    /* Cancel right away; the callback still runs */
    Cancel.Reset();
    Wait = new ResolverWait;
    hr = Resolver->BeginCreateObjectFromURL(Context.Clips.Mp3.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &Cancel,
                                            Wait, nullptr);
    if (SUCCEEDED(hr))
    {
        hr = Resolver->CancelObjectCreation(Cancel.Get());
        CheckPrint("[resolver] cancel: %s", CheckHrName(hr).c_str());
        if (WaitForSingleObject(Wait->Done, 10000) == WAIT_OBJECT_0)
        {
            hr = Resolver->EndCreateObjectFromURL(Wait->Async.Get(), &Type, &Object);
            CheckNote("[resolver] cancelled end: %s", CheckHrName(hr).c_str());
            Object.Reset();
        }
        else
        {
            CheckNote("[resolver] cancelled request never called back");
        }
        hr = Resolver->CancelObjectCreation(Cancel.Get());
        CheckPrint("[resolver] cancel again: %s", CheckHrName(hr).c_str());
    }
    Wait->Release();
    hr = Resolver->CancelObjectCreation(nullptr);
    CheckPrint("[resolver] cancel null: %s", CheckHrName(hr).c_str());

    Cancel.Reset();
    Wait = new ResolverWait;
    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                      Context.Clips.Wave.c_str(), &Stream);
    if (SUCCEEDED(hr))
        hr = Resolver->BeginCreateObjectFromByteStream(Stream.Get(), Context.Clips.Wave.c_str(),
                                                       MF_RESOLUTION_MEDIASOURCE, nullptr, &Cancel, Wait, nullptr);
    CheckPrint("[resolver] async stream begin: %s cancel %d", CheckHrName(hr).c_str(), Cancel != nullptr);
    if (SUCCEEDED(hr))
    {
        WaitForSingleObject(Wait->Done, 10000);
        Type = MF_OBJECT_INVALID;
        hr = Resolver->EndCreateObjectFromByteStream(Wait->Async.Get(), &Type, &Object);
        CheckPrint("[resolver] async stream end: %s", CheckHrName(hr).c_str());
        ResolverDescribe("[resolver] async stream", Type, Object.Get());
        Object.Reset();
    }
    Wait->Release();

    /* A failure reaches the callback, not Begin */
    Wait = new ResolverWait;
    hr = Resolver->BeginCreateObjectFromURL(L"C:\\nonexistent\\nothing.mp4", MF_RESOLUTION_MEDIASOURCE, nullptr,
                                            nullptr, Wait, nullptr);
    CheckPrint("[resolver] async missing begin: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        WaitForSingleObject(Wait->Done, 10000);
        hr = Resolver->EndCreateObjectFromURL(Wait->Async.Get(), &Type, &Object);
        CheckPrint("[resolver] async missing end: %s type %s", CheckHrName(hr).c_str(), ResolverTypeName(Type));
        Object.Reset();
    }
    Wait->Release();
}

static
VOID
ResolverPrintList(
    _In_z_ PCSTR Label,
    _In_ HRESULT (STDAPICALLTYPE *Get)(PROPVARIANT*))
{
    std::vector<std::wstring> Names;
    PROPVARIANT Value;
    std::wstring Line;
    HRESULT hr;
    ULONG Index;

    PropVariantInit(&Value);
    hr = Get(&Value);
    CheckPrint("[resolver] %s: %s vt %u", Label, CheckHrName(hr).c_str(), Value.vt);
    if (SUCCEEDED(hr) && Value.vt == (VT_VECTOR | VT_LPWSTR))
    {
        for (Index = 0; Index < Value.calpwstr.cElems; Index++)
            Names.push_back(Value.calpwstr.pElems[Index]);
        std::sort(Names.begin(), Names.end(), [](const std::wstring& A, const std::wstring& B)
        {
            return _wcsicmp(A.c_str(), B.c_str()) < 0;
        });
        for (const std::wstring& Name : Names)
            Line += Name + L" ";
        CheckPrint("[resolver] %s count %lu: %ls", Label, Value.calpwstr.cElems, Line.c_str());
    }
    PropVariantClear(&Value);
}

static
VOID
CheckResolverPart(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IUnknown> Object;
    ComPtr<IPropertyStore> Store;
    MF_OBJECT_TYPE Type;
    std::wstring Renamed;
    std::wstring NoExtension;
    std::wstring FileUrl;
    HRESULT hr;

    hr = MFCreateSourceResolver(&Resolver);
    CheckPrint("[resolver] create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;
    hr = MFCreateSourceResolver(nullptr);
    CheckPrint("[resolver] create null: %s", CheckHrName(hr).c_str());

    const std::wstring* Clips[] =
    {
        &Context.Clips.AvcAac, &Context.Clips.AvcFragmented, &Context.Clips.AacOnly, &Context.Clips.Hevc,
        &Context.Clips.Wave, &Context.Clips.Mp3, &Context.Clips.Adts,
    };

    for (const std::wstring* Clip : Clips)
    {
        std::string Name = ResolverFileName(*Clip);

        if (GetFileAttributesW(Clip->c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;
        ResolverFromUrl(Resolver.Get(), Name.c_str(), Clip->c_str(), MF_RESOLUTION_MEDIASOURCE);
        ResolverFromStream(Resolver.Get(), Name.c_str(), *Clip, Clip->c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr);
    }

    ResolverFromUrl(Resolver.Get(), "mp4 bytestream", Context.Clips.AvcAac.c_str(), MF_RESOLUTION_BYTESTREAM);
    ResolverFromUrl(Resolver.Get(), "mp4 bytestream read", Context.Clips.AvcAac.c_str(),
                    MF_RESOLUTION_BYTESTREAM | MF_RESOLUTION_READ);
    ResolverFromUrl(Resolver.Get(), "mp4 bytestream write", (Context.OutDirectory + L"\\resolver_write.bin").c_str(),
                    MF_RESOLUTION_BYTESTREAM | MF_RESOLUTION_WRITE);
    ResolverFromUrl(Resolver.Get(), "mp4 both", Context.Clips.AvcAac.c_str(),
                    MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM);
    ResolverFromUrl(Resolver.Get(), "mp4 none", Context.Clips.AvcAac.c_str(), 0);
    ResolverFromUrl(Resolver.Get(), "null", nullptr, MF_RESOLUTION_MEDIASOURCE);
    ResolverFromUrl(Resolver.Get(), "missing", L"C:\\nonexistent\\nothing.mp4", MF_RESOLUTION_MEDIASOURCE);
    ResolverFromUrl(Resolver.Get(), "missing bytestream", L"C:\\nonexistent\\nothing.mp4", MF_RESOLUTION_BYTESTREAM);
    ResolverFromUrl(Resolver.Get(), "unknown scheme", L"foo://bar/baz.mp4", MF_RESOLUTION_MEDIASOURCE);

    FileUrl = L"file:///" + Context.Clips.AvcAac;
    std::replace(FileUrl.begin(), FileUrl.end(), L'\\', L'/');
    ResolverFromUrl(Resolver.Get(), "file url", FileUrl.c_str(), MF_RESOLUTION_MEDIASOURCE);
    FileUrl = L"FILE://" + Context.Clips.Wave;
    ResolverFromUrl(Resolver.Get(), "file url upper", FileUrl.c_str(), MF_RESOLUTION_MEDIASOURCE);

    /* The same MP4 under an extension that belongs to another handler, and under none */
    Renamed = Context.OutDirectory + L"\\resolver_mp4.mp3";
    NoExtension = Context.OutDirectory + L"\\resolver_mp4.xyz";
    CopyFileW(Context.Clips.AvcAac.c_str(), Renamed.c_str(), FALSE);
    CopyFileW(Context.Clips.AvcAac.c_str(), NoExtension.c_str(), FALSE);
    ResolverFromUrl(Resolver.Get(), "mp4 as mp3", Renamed.c_str(), MF_RESOLUTION_MEDIASOURCE);
    ResolverFromUrl(Resolver.Get(), "mp4 as mp3 any", Renamed.c_str(),
                    MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE);
    ResolverFromUrl(Resolver.Get(), "mp4 as xyz", NoExtension.c_str(), MF_RESOLUTION_MEDIASOURCE);
    ResolverFromUrl(Resolver.Get(), "mp4 as xyz any", NoExtension.c_str(),
                    MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE);
    ResolverFromUrl(Resolver.Get(), "mp4 as xyz bytestream", NoExtension.c_str(), MF_RESOLUTION_BYTESTREAM);

    ResolverFromStream(Resolver.Get(), "mp4 null url", Context.Clips.AvcAac, nullptr, MF_RESOLUTION_MEDIASOURCE,
                       nullptr);
    ResolverFromStream(Resolver.Get(), "mp4 null url any", Context.Clips.AvcAac, nullptr,
                       MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                       nullptr);
    ResolverFromStream(Resolver.Get(), "mp4 mime", Context.Clips.AvcAac, nullptr, MF_RESOLUTION_MEDIASOURCE,
                       L"video/mp4");
    ResolverFromStream(Resolver.Get(), "mp4 wrong mime", Context.Clips.AvcAac, nullptr, MF_RESOLUTION_MEDIASOURCE,
                       L"audio/mpeg");
    ResolverFromStream(Resolver.Get(), "mp4 wrong mime any", Context.Clips.AvcAac, nullptr,
                       MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                       L"audio/mpeg");
    ResolverFromStream(Resolver.Get(), "mp4 url wins over mime", Context.Clips.AvcAac, L"clip.mp4",
                       MF_RESOLUTION_MEDIASOURCE, L"audio/mpeg");
    ResolverFromStream(Resolver.Get(), "wav as mp4", Context.Clips.Wave, L"clip.mp4", MF_RESOLUTION_MEDIASOURCE,
                       nullptr);
    ResolverFromStream(Resolver.Get(), "wav as mp4 any", Context.Clips.Wave, L"clip.mp4",
                       MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                       nullptr);
    ResolverFromStream(Resolver.Get(), "mp4 bytestream flag", Context.Clips.AvcAac, L"clip.mp4",
                       MF_RESOLUTION_BYTESTREAM, nullptr);
    ResolverFromStream(Resolver.Get(), "mp4 no flags", Context.Clips.AvcAac, L"clip.mp4", 0, nullptr);

    hr = Resolver->CreateObjectFromByteStream(nullptr, L"clip.mp4", MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                              &Object);
    CheckPrint("[resolver] stream null: %s", CheckHrName(hr).c_str());
    hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, nullptr,
                                       &Object);
    CheckPrint("[resolver] url null type: %s", CheckHrName(hr).c_str());
    Object.Reset();
    hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                       nullptr);
    CheckPrint("[resolver] url null object: %s", CheckHrName(hr).c_str());

    hr = PSCreateMemoryPropertyStore(IID_PPV_ARGS(&Store));
    if (SUCCEEDED(hr))
        ResolverFromUrl(Resolver.Get(), "mp4 props", Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE,
                        Store.Get());

    ResolverAsync(Resolver.Get(), Context);
    ResolverPrintList("schemes", MFGetSupportedSchemes);
    ResolverPrintList("mime types", MFGetSupportedMimeTypes);
}

static
VOID
SinkTypes(
    _Outptr_ IMFMediaType** Video,
    _Outptr_ IMFMediaType** Audio)
{
    MFCreateMediaType(Video);
    (*Video)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    (*Video)->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    MFSetAttributeSize(*Video, MF_MT_FRAME_SIZE, 640, 360);
    MFSetAttributeRatio(*Video, MF_MT_FRAME_RATE, 30, 1);
    (*Video)->SetUINT32(MF_MT_AVG_BITRATE, 1000000);
    (*Video)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

    MFCreateMediaType(Audio);
    (*Audio)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    (*Audio)->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    (*Audio)->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    (*Audio)->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    (*Audio)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    (*Audio)->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
}

static
VOID
SinkDescribe(
    _In_z_ PCSTR Label,
    _In_ HRESULT Result,
    _In_opt_ IMFMediaSink* Sink)
{
    ComPtr<IMFStreamSink> Stream;
    DWORD Characteristics = 0;
    DWORD Count = 0;
    DWORD Index;
    DWORD Id;

    CheckPrint("[sinkexports] %s: %s", Label, CheckHrName(Result).c_str());
    if (FAILED(Result) || Sink == nullptr)
        return;
    Sink->GetCharacteristics(&Characteristics);
    Sink->GetStreamSinkCount(&Count);
    CheckPrint("[sinkexports] %s characteristics 0x%lX streams %lu", Label, Characteristics, Count);
    for (Index = 0; Index < Count; Index++)
    {
        Stream.Reset();
        Id = 0;
        if (SUCCEEDED(Sink->GetStreamSinkByIndex(Index, &Stream)))
            Stream->GetIdentifier(&Id);
        CheckPrint("[sinkexports] %s stream %lu id %lu", Label, Index, Id);
    }
    Sink->Shutdown();
}

static
HRESULT
SinkStream(
    _In_ const CheckContext& Context,
    _In_z_ PCWSTR Name,
    _Outptr_ IMFByteStream** Stream)
{
    std::wstring Path = Context.OutDirectory + L"\\" + Name;

    return MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, Path.c_str(),
                        Stream);
}

static
VOID
CheckSinkExports(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFMediaType> Video;
    ComPtr<IMFMediaType> Audio;
    ComPtr<IMFByteStream> Stream;
    ComPtr<IMFMediaSink> Sink;
    HRESULT hr;

    SinkTypes(&Video, &Audio);

    hr = MFCreateMPEG4MediaSink(nullptr, Video.Get(), Audio.Get(), &Sink);
    SinkDescribe("mp4 null stream", hr, Sink.Get());
    SinkStream(Context, L"sinkexp.mp4", &Stream);
    hr = MFCreateMPEG4MediaSink(Stream.Get(), Video.Get(), Audio.Get(), nullptr);
    SinkDescribe("mp4 null out", hr, nullptr);
    Sink.Reset();
    hr = MFCreateMPEG4MediaSink(Stream.Get(), nullptr, nullptr, &Sink);
    SinkDescribe("mp4 no types", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp.mp4", &Stream);
    hr = MFCreateMPEG4MediaSink(Stream.Get(), Video.Get(), Audio.Get(), &Sink);
    SinkDescribe("mp4", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp_a.mp4", &Stream);
    hr = MFCreateMPEG4MediaSink(Stream.Get(), nullptr, Audio.Get(), &Sink);
    SinkDescribe("mp4 audio only", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp_f.mp4", &Stream);
    hr = MFCreateFMPEG4MediaSink(Stream.Get(), Video.Get(), Audio.Get(), &Sink);
    SinkDescribe("fmp4", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp.3gp", &Stream);
    hr = MFCreate3GPMediaSink(Stream.Get(), Video.Get(), Audio.Get(), &Sink);
    SinkDescribe("3gp", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp.mp3", &Stream);
    hr = MFCreateMP3MediaSink(Stream.Get(), &Sink);
    SinkDescribe("mp3", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
    SinkStream(Context, L"sinkexp.aac", &Stream);
    hr = MFCreateADTSMediaSink(Stream.Get(), Audio.Get(), &Sink);
    SinkDescribe("adts", hr, Sink.Get());
    Sink.Reset();
    hr = MFCreateADTSMediaSink(Stream.Get(), nullptr, &Sink);
    SinkDescribe("adts no type", hr, Sink.Get());
    Sink.Reset();
    hr = MFCreateADTSMediaSink(Stream.Get(), Video.Get(), &Sink);
    SinkDescribe("adts video type", hr, Sink.Get());
    Stream.Reset();
    Sink.Reset();
}

static
VOID
RendererDumpHandler(
    _In_z_ PCSTR Prefix,
    _In_ IMFMediaSink* Sink)
{
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    DWORD Characteristics = 0;
    DWORD Count = 0;
    DWORD Id = 0;
    GUID Major = GUID_NULL;
    CHAR Line[160];
    HRESULT hr;

    Sink->GetCharacteristics(&Characteristics);
    Sink->GetStreamSinkCount(&Count);
    CheckPrint("%s characteristics 0x%lX streams %lu", Prefix, Characteristics, Count);
    hr = Sink->GetStreamSinkByIndex(0, &Stream);
    if (FAILED(hr))
        return;
    Stream->GetIdentifier(&Id);
    hr = Stream->GetMediaTypeHandler(&Handler);
    CheckPrint("%s stream id %lu handler %s", Prefix, Id, CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;
    hr = Handler->GetMajorType(&Major);
    Count = 0;
    Handler->GetMediaTypeCount(&Count);
    CheckPrint("%s major %s %s types %lu", Prefix, CheckHrName(hr).c_str(), CheckGuidName(Major).c_str(), Count);
    hr = Handler->GetCurrentMediaType(&Type);
    CheckPrint("%s current %s", Prefix, CheckHrName(hr).c_str());
    Type.Reset();
    hr = Handler->GetMediaTypeByIndex(0, &Type);
    sprintf_s(Line, "%s type 0", Prefix);
    CheckPrint("%s: %s", Line, CheckHrName(hr).c_str());
}

/* Prints the events a stream sink queued, folding repeated sample requests into one line */
static
VOID
RendererDrainEvents(
    _In_z_ PCSTR Prefix,
    _In_ IMFMediaEventGenerator* Generator,
    _In_ DWORD WaitMs)
{
    ComPtr<IMFMediaEvent> Event;
    MediaEventType Type;
    HRESULT Status;
    ULONGLONG Deadline = GetTickCount64() + WaitMs;
    ULONG Requests = 0;

    while (GetTickCount64() < Deadline)
    {
        Event.Reset();
        if (FAILED(Generator->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event)))
        {
            Sleep(5);
            continue;
        }
        Event->GetType(&Type);
        Event->GetStatus(&Status);
        if (Type == MEExtendedType)
        {
            GUID Extended = GUID_NULL;

            Event->GetExtendedType(&Extended);
            CheckPrint("%s extended %s", Prefix, CheckGuidName(Extended).c_str());
        }
        if (Type == MEStreamSinkRequestSample)
        {
            Requests++;
            continue;
        }
        if (Requests != 0)
            CheckPrint("%s event MEStreamSinkRequestSample (some)", Prefix);
        CheckNote("%s requests %lu", Prefix, Requests);
        Requests = 0;
        CheckPrint("%s event %s %s", Prefix, CheckEventName(Type).c_str(), CheckHrName(Status).c_str());
    }
    if (Requests != 0)
        CheckPrint("%s event MEStreamSinkRequestSample (some)", Prefix);
    CheckNote("%s trailing requests %lu", Prefix, Requests);
}

static
HRESULT
RendererSilence(
    _In_ IMFMediaType* Type,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _Outptr_ IMFSample** Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    UINT32 Rate = MFGetAttributeUINT32(Type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    UINT32 Align = MFGetAttributeUINT32(Type, MF_MT_AUDIO_BLOCK_ALIGNMENT, 8);
    DWORD Size = (DWORD)(Rate * Duration / 10000000) * Align;
    BYTE* Data;
    HRESULT hr;

    hr = MFCreateMemoryBuffer(Size, &Buffer);
    if (FAILED(hr))
        return hr;
    Buffer->Lock(&Data, nullptr, nullptr);
    ZeroMemory(Data, Size);
    Buffer->Unlock();
    Buffer->SetCurrentLength(Size);
    hr = MFCreateSample(Sample);
    if (FAILED(hr))
        return hr;
    (*Sample)->AddBuffer(Buffer.Get());
    (*Sample)->SetSampleTime(Time);
    (*Sample)->SetSampleDuration(Duration);
    return S_OK;
}

/* Rate support and quality advise of a renderer, where it has them */
static
VOID
RendererDumpRates(
    _In_z_ PCSTR Prefix,
    _In_ IUnknown* Object)
{
    ComPtr<IMFRateSupport> Rates;
    ComPtr<IMFQualityAdvise> Quality;
    ComPtr<IMFAttributes> Attributes;
    MF_QUALITY_DROP_MODE Drop = MF_DROP_MODE_NONE;
    MF_QUALITY_LEVEL Level = MF_QUALITY_NORMAL;
    float Rate;
    float Nearest;
    HRESULT hr;

    hr = Object->QueryInterface(IID_PPV_ARGS(&Rates));
    CheckPrint("%s rate support: %s", Prefix, CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        const struct
        {
            BOOL Thin;
            float Rate;
        } Probes[] = { { FALSE, 0.0f }, { FALSE, 0.5f }, { FALSE, 2.0f }, { FALSE, 8.0f }, { FALSE, -1.0f }, { TRUE, 4.0f } };

        for (BOOL Thin = FALSE; Thin <= TRUE; Thin++)
        {
            Rate = -7;
            hr = Rates->GetSlowestRate(MFRATE_FORWARD, Thin, &Rate);
            CheckPrint("%s slowest forward thin %d: %s %g", Prefix, Thin, CheckHrName(hr).c_str(), Rate);
            Rate = -7;
            hr = Rates->GetFastestRate(MFRATE_FORWARD, Thin, &Rate);
            CheckPrint("%s fastest forward thin %d: %s %g", Prefix, Thin, CheckHrName(hr).c_str(), Rate);
            Rate = -7;
            hr = Rates->GetFastestRate(MFRATE_REVERSE, Thin, &Rate);
            CheckPrint("%s fastest reverse thin %d: %s %g", Prefix, Thin, CheckHrName(hr).c_str(), Rate);
        }
        for (const auto& Probe : Probes)
        {
            Nearest = -7;
            hr = Rates->IsRateSupported(Probe.Thin, Probe.Rate, &Nearest);
            CheckPrint("%s rate %g thin %d: %s nearest %g", Prefix, Probe.Rate, Probe.Thin, CheckHrName(hr).c_str(),
                       Nearest);
        }
    }

    hr = Object->QueryInterface(IID_PPV_ARGS(&Quality));
    CheckPrint("%s quality advise: %s", Prefix, CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        hr = Quality->GetDropMode(&Drop);
        CheckPrint("%s drop mode: %s %d", Prefix, CheckHrName(hr).c_str(), (int)Drop);
        hr = Quality->GetQualityLevel(&Level);
        CheckPrint("%s quality level: %s %d", Prefix, CheckHrName(hr).c_str(), (int)Level);
        hr = Quality->SetDropMode(MF_DROP_MODE_2);
        CheckPrint("%s set drop mode 2: %s", Prefix, CheckHrName(hr).c_str());
        hr = Quality->SetDropMode(MF_DROP_MODE_5);
        CheckPrint("%s set drop mode 5: %s", Prefix, CheckHrName(hr).c_str());
        hr = Quality->SetQualityLevel(MF_QUALITY_NORMAL_MINUS_1);
        CheckPrint("%s set quality level: %s", Prefix, CheckHrName(hr).c_str());
        hr = Quality->DropTime(1000000);
        CheckPrint("%s drop time: %s", Prefix, CheckHrName(hr).c_str());
        Quality->SetDropMode(MF_DROP_MODE_NONE);
        Quality->SetQualityLevel(MF_QUALITY_NORMAL);
    }

    hr = Object->QueryInterface(IID_PPV_ARGS(&Attributes));
    CheckPrint("%s attributes: %s", Prefix, CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
        CheckDumpAttributes(Prefix, Attributes.Get());
}

/* Plays a little silence through the SAR on a presentation clock */
static
VOID
CheckAudioRendererRun(VOID)
{
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFPresentationClock> Clock;
    ComPtr<IMFPresentationTimeSource> TimeSource;
    ComPtr<IMFSample> Sample;
    PROPVARIANT Context;
    MFTIME Now = 0;
    DWORD TypeCount = 0;
    HRESULT hr;
    int Index;

    hr = MFCreateAudioRenderer(nullptr, &Sink);
    if (FAILED(hr))
        return;
    hr = Sink->GetStreamSinkByIndex(0, &Stream);
    if (SUCCEEDED(hr))
        hr = Stream->GetMediaTypeHandler(&Handler);
    if (SUCCEEDED(hr))
        hr = Handler->GetMediaTypeCount(&TypeCount);
    if (SUCCEEDED(hr))
        hr = Handler->GetMediaTypeByIndex(TypeCount - 1, &Type);
    if (SUCCEEDED(hr))
        hr = Handler->SetCurrentMediaType(Type.Get());
    if (SUCCEEDED(hr))
        hr = MFCreatePresentationClock(&Clock);
    if (SUCCEEDED(hr))
        hr = MFCreateSystemTimeSource(&TimeSource);
    if (SUCCEEDED(hr))
        hr = Clock->SetTimeSource(TimeSource.Get());
    CheckPrint("[sar run] setup: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        Sink->Shutdown();
        return;
    }
    RendererDumpRates("[sar run] sink", Sink.Get());

    Sample.Reset();
    RendererSilence(Type.Get(), 0, 100000, &Sample);
    hr = Stream->ProcessSample(Sample.Get());
    CheckPrint("[sar run] sample without clock: %s", CheckHrName(hr).c_str());
    hr = Sink->SetPresentationClock(Clock.Get());
    CheckPrint("[sar run] set clock: %s", CheckHrName(hr).c_str());
    hr = Stream->ProcessSample(Sample.Get());
    CheckPrint("[sar run] sample while stopped: %s", CheckHrName(hr).c_str());

    hr = Clock->Start(0);
    CheckPrint("[sar run] start: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] started", Stream.Get(), 300);

    for (Index = 0; Index < 20; Index++)
    {
        Sample.Reset();
        RendererSilence(Type.Get(), Index * 100000LL, 100000, &Sample);
        hr = Stream->ProcessSample(Sample.Get());
        if (FAILED(hr))
            break;
    }
    CheckPrint("[sar run] samples: %s", CheckHrName(hr).c_str());
    PropVariantInit(&Context);
    Context.vt = VT_UI4;
    Context.ulVal = 7;
    hr = Stream->PlaceMarker(MFSTREAMSINK_MARKER_DEFAULT, nullptr, &Context);
    CheckPrint("[sar run] marker: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] playing", Stream.Get(), 1000);

    hr = Clock->Pause();
    CheckPrint("[sar run] pause: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] paused", Stream.Get(), 200);
    hr = Clock->Start(PRESENTATION_CURRENT_POSITION);
    CheckPrint("[sar run] resume: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] resumed", Stream.Get(), 200);

    {
        ComPtr<IMFRateControl> ClockRate;

        for (Index = 0; Index < 5; Index++)
        {
            Sample.Reset();
            RendererSilence(Type.Get(), 2000000 + Index * 100000LL, 100000, &Sample);
            Stream->ProcessSample(Sample.Get());
        }
        hr = Clock.As(&ClockRate);
        if (SUCCEEDED(hr))
            hr = ClockRate->SetRate(FALSE, 2.0f);
        CheckPrint("[sar run] rate 2: %s", CheckHrName(hr).c_str());
        RendererDrainEvents("[sar run] rate 2", Stream.Get(), 300);
        if (ClockRate != nullptr)
            hr = ClockRate->SetRate(FALSE, 1.0f);
        CheckPrint("[sar run] rate 1: %s", CheckHrName(hr).c_str());
        RendererDrainEvents("[sar run] rate 1", Stream.Get(), 300);
    }

    Sample.Reset();
    RendererSilence(Type.Get(), 3000000, 100000, &Sample);
    Stream->ProcessSample(Sample.Get());
    hr = Stream->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, nullptr);
    CheckPrint("[sar run] end of segment: %s", CheckHrName(hr).c_str());
    hr = Stream->Flush();
    CheckPrint("[sar run] flush: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] flushed", Stream.Get(), 200);

    Clock->GetTime(&Now);
    CheckNote("[sar run] clock %lld", Now);
    hr = Clock->Stop();
    CheckPrint("[sar run] stop: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[sar run] stopped", Stream.Get(), 200);

    hr = Sink->SetPresentationClock(nullptr);
    CheckPrint("[sar run] clear clock: %s", CheckHrName(hr).c_str());
    hr = Sink->Shutdown();
    CheckPrint("[sar run] shutdown: %s", CheckHrName(hr).c_str());
    hr = Stream->ProcessSample(Sample.Get());
    CheckPrint("[sar run] sample after shutdown: %s", CheckHrName(hr).c_str());
}

static
VOID
CheckAudioRenderer(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFGetService> Services;
    ComPtr<IMFSimpleAudioVolume> Volume;
    ComPtr<IMFAudioStreamVolume> StreamVolume;
    ComPtr<IMFAudioPolicy> Policy;
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Closest;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFPresentationTimeSource> TimeSource;
    UINT32 Channels = 0;
    float Level = 0;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Context);

    hr = MFCreateAudioRenderer(nullptr, &Sink);
    CheckPrint("[sar] create: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        CheckNote("[sar] no audio endpoint");
        return;
    }
    RendererDumpHandler("[sar]", Sink.Get());

    hr = Sink->GetStreamSinkByIndex(0, &Stream);
    if (SUCCEEDED(hr))
        hr = Stream->GetMediaTypeHandler(&Handler);
    if (SUCCEEDED(hr))
    {
        struct
        {
            PCSTR Name;
            const GUID* Subtype;
            UINT32 Rate;
            UINT32 Channels;
            UINT32 Bits;
        } Formats[] =
        {
            { "pcm 48k 2ch 16", &MFAudioFormat_PCM, 48000, 2, 16 },
            { "pcm 44.1k 2ch 16", &MFAudioFormat_PCM, 44100, 2, 16 },
            { "float 48k 2ch", &MFAudioFormat_Float, 48000, 2, 32 },
            { "pcm 48k 2ch 24", &MFAudioFormat_PCM, 48000, 2, 24 },
            { "pcm 48k 2ch 32", &MFAudioFormat_PCM, 48000, 2, 32 },
            { "pcm 48k 1ch 16", &MFAudioFormat_PCM, 48000, 1, 16 },
            { "float 48k 1ch", &MFAudioFormat_Float, 48000, 1, 32 },
            { "pcm 48k 6ch 16", &MFAudioFormat_PCM, 48000, 6, 16 },
            { "pcm 48k 2ch 8", &MFAudioFormat_PCM, 48000, 2, 8 },
            { "float 44.1k 2ch", &MFAudioFormat_Float, 44100, 2, 32 },
            { "pcm 8k 2ch 8", &MFAudioFormat_PCM, 8000, 2, 8 },
            { "aac 48k 2ch", &MFAudioFormat_AAC, 48000, 2, 16 },
        };
        DWORD TypeCount = 0;
        DWORD TypeIndex;
        CHAR TypePrefix[64];

        Handler->GetMediaTypeCount(&TypeCount);
        for (TypeIndex = 0; TypeIndex < TypeCount; TypeIndex++)
        {
            Type.Reset();
            sprintf_s(TypePrefix, "[sar] type %lu", TypeIndex);
            if (SUCCEEDED(Handler->GetMediaTypeByIndex(TypeIndex, &Type)))
                CheckDumpMediaType(TypePrefix, Type.Get());
        }

        for (int Pass = 0; Pass < 2; Pass++)
        {
            for (const auto& Format : Formats)
            {
                Type.Reset();
                Closest.Reset();
                MFCreateMediaType(&Type);
                Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                Type->SetGUID(MF_MT_SUBTYPE, *Format.Subtype);
                Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Format.Rate);
                Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Format.Channels);
                Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Format.Bits);
                Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Format.Channels * Format.Bits / 8);
                Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Format.Rate * Format.Channels * Format.Bits / 8);
                hr = Handler->IsMediaTypeSupported(Type.Get(), &Closest);
                CheckPrint("[sar] pass %d supported %s: %s closest %d", Pass, Format.Name, CheckHrName(hr).c_str(),
                           Closest != nullptr);
            }
            if (Pass == 0)
            {
                Type.Reset();
                hr = Handler->GetMediaTypeByIndex(TypeCount - 1, &Type);
                if (SUCCEEDED(hr))
                    hr = Handler->SetCurrentMediaType(Type.Get());
                CheckPrint("[sar] set last type: %s", CheckHrName(hr).c_str());
            }
        }
        Type.Reset();
        hr = Handler->GetCurrentMediaType(&Type);
        CheckPrint("[sar] current after set: %s", CheckHrName(hr).c_str());
        hr = Handler->IsMediaTypeSupported(nullptr, nullptr);
        CheckPrint("[sar] supported null: %s", CheckHrName(hr).c_str());
    }

    hr = Sink.As(&Services);
    CheckPrint("[sar] IMFGetService: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        hr = Services->GetService(MR_POLICY_VOLUME_SERVICE, IID_PPV_ARGS(&Volume));
        CheckPrint("[sar] simple volume: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = Volume->GetMasterVolume(&Level);
            CheckNote("[sar] master volume: %s %g", CheckHrName(hr).c_str(), Level);
            hr = Volume->SetMasterVolume(2.0f);
            CheckPrint("[sar] master volume 2: %s", CheckHrName(hr).c_str());
        }
        hr = Services->GetService(MR_STREAM_VOLUME_SERVICE, IID_PPV_ARGS(&StreamVolume));
        CheckPrint("[sar] stream volume: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = StreamVolume->GetChannelCount(&Channels);
            CheckPrint("[sar] channels: %s %u", CheckHrName(hr).c_str(), Channels);
            hr = StreamVolume->SetChannelVolume(0, 0.5f);
            CheckPrint("[sar] channel 0 to 0.5: %s", CheckHrName(hr).c_str());
            hr = StreamVolume->GetChannelVolume(0, &Level);
            CheckPrint("[sar] channel 0: %s %g", CheckHrName(hr).c_str(), Level);
            hr = StreamVolume->SetChannelVolume(99, 0.5f);
            CheckPrint("[sar] channel 99: %s", CheckHrName(hr).c_str());
            hr = StreamVolume->SetChannelVolume(0, 1.5f);
            CheckPrint("[sar] channel 0 to 1.5: %s", CheckHrName(hr).c_str());
        }
        hr = Services->GetService(MR_AUDIO_POLICY_SERVICE, IID_PPV_ARGS(&Policy));
        CheckPrint("[sar] policy: %s", CheckHrName(hr).c_str());
        hr = Services->GetService(MR_POLICY_VOLUME_SERVICE, IID_PPV_ARGS(&TimeSource));
        CheckPrint("[sar] volume service as time source: %s", CheckHrName(hr).c_str());
        hr = Services->GetService(GUID_NULL, IID_PPV_ARGS(&Volume));
        CheckPrint("[sar] null service: %s", CheckHrName(hr).c_str());
    }
    hr = Sink.As(&TimeSource);
    CheckPrint("[sar] time source: %s", CheckHrName(hr).c_str());

    hr = Sink->Shutdown();
    CheckPrint("[sar] shutdown: %s", CheckHrName(hr).c_str());
    hr = Sink->Shutdown();
    CheckPrint("[sar] shutdown again: %s", CheckHrName(hr).c_str());
    hr = Stream != nullptr ? Stream->GetMediaTypeHandler(&Handler) : E_FAIL;
    CheckPrint("[sar] handler after shutdown: %s", CheckHrName(hr).c_str());
    Sink.Reset();
    Stream.Reset();
    Handler.Reset();

    hr = MFCreateAudioRendererActivate(&Activate);
    CheckPrint("[sar] activate: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        CheckDumpAttributes("[sar] activate", Activate.Get());
        hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
        CheckPrint("[sar] activate object: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            ComPtr<IMFMediaSink> Again;

            hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
            CheckPrint("[sar] activate again: %s same %d", CheckHrName(hr).c_str(), Again.Get() == Sink.Get());
            hr = Activate->ShutdownObject();
            CheckPrint("[sar] activate shutdown: %s", CheckHrName(hr).c_str());
            DWORD Streams = 0;

            hr = Sink->GetStreamSinkCount(&Streams);
            CheckPrint("[sar] sink after activate shutdown: %s", CheckHrName(hr).c_str());
        }
        Sink.Reset();
        Activate->SetString(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, L"{bogus endpoint}");
        hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
        CheckPrint("[sar] bogus endpoint: %s", CheckHrName(hr).c_str());
        Sink.Reset();
    }

    hr = MFCreateAttributes(&Attributes, 1);
    if (SUCCEEDED(hr))
    {
        Attributes->SetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ROLE, eCommunications);
        hr = MFCreateAudioRenderer(Attributes.Get(), &Sink);
        CheckPrint("[sar] communications role: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
            Sink->Shutdown();
        Sink.Reset();
        Attributes->SetString(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, L"x");
        hr = MFCreateAudioRenderer(Attributes.Get(), &Sink);
        CheckPrint("[sar] id and role: %s", CheckHrName(hr).c_str());
        Sink.Reset();
    }
}

static
VOID
CheckVideoRenderer(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFGetService> Services;
    ComPtr<IMFVideoDisplayControl> Display;
    ComPtr<IMFVideoRenderer> Renderer;
    ComPtr<IMFVideoMixerControl> Mixer;
    ComPtr<IDirect3DDeviceManager9> Manager;
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IUnknown> Object;
    HWND Window;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Context);

    hr = MFCreateVideoRendererActivate(nullptr, nullptr);
    CheckPrint("[evr] activate null: %s", CheckHrName(hr).c_str());
    Window = CreateWindowExW(0, L"STATIC", L"evr", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, nullptr,
                             nullptr);
    hr = MFCreateVideoRendererActivate(Window, &Activate);
    CheckPrint("[evr] activate: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;
    CheckPrint("[evr] activate window attribute same %d",
               MFGetAttributeUINT64(Activate.Get(), MF_ACTIVATE_VIDEO_WINDOW, 0) == (UINT64)(ULONG_PTR)Window);
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
    CheckPrint("[evr] activate object: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        RendererDumpHandler("[evr]", Sink.Get());
        if (SUCCEEDED(Sink->GetStreamSinkByIndex(0, &Stream)) && SUCCEEDED(Stream->GetMediaTypeHandler(&Handler)))
        {
            MFCreateMediaType(&Type);
            Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, 320, 240);
            MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            hr = Handler->IsMediaTypeSupported(Type.Get(), nullptr);
            CheckPrint("[evr] rgb32 supported: %s", CheckHrName(hr).c_str());
            {
                const GUID* Keys[] = { &MF_MT_ALL_SAMPLES_INDEPENDENT, &MF_MT_FIXED_SIZE_SAMPLES, &MF_MT_DEFAULT_STRIDE,
                                       &MF_MT_SAMPLE_SIZE };
                const UINT32 Values[] = { TRUE, TRUE, 320 * 4, 320 * 240 * 4 };
                ComPtr<IMFMediaType> Variant;

                for (int Key = 0; Key < 4; Key++)
                {
                    Variant.Reset();
                    MFCreateMediaType(&Variant);
                    Type->CopyAllItems(Variant.Get());
                    Variant->SetUINT32(*Keys[Key], Values[Key]);
                    hr = Handler->IsMediaTypeSupported(Variant.Get(), nullptr);
                    CheckPrint("[evr] rgb32 with %s supported: %s", CheckGuidName(*Keys[Key]).c_str(),
                               CheckHrName(hr).c_str());
                }
            }
            Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
            Type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
            Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 320 * 4);
            Type->SetUINT32(MF_MT_SAMPLE_SIZE, 320 * 240 * 4);
            hr = Handler->IsMediaTypeSupported(Type.Get(), nullptr);
            CheckPrint("[evr] full rgb32 supported: %s", CheckHrName(hr).c_str());
            Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 320);
            Type->SetUINT32(MF_MT_SAMPLE_SIZE, 320 * 240 * 3 / 2);
            hr = Handler->IsMediaTypeSupported(Type.Get(), nullptr);
            CheckPrint("[evr] nv12 supported: %s", CheckHrName(hr).c_str());
            Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            Type->SetUINT32(MF_MT_DEFAULT_STRIDE, 320 * 4);
            Type->SetUINT32(MF_MT_SAMPLE_SIZE, 320 * 240 * 4);
            hr = Handler->SetCurrentMediaType(Type.Get());
            CheckPrint("[evr] rgb32 set: %s", CheckHrName(hr).c_str());
            Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
            hr = Handler->IsMediaTypeSupported(Type.Get(), nullptr);
            CheckPrint("[evr] h264 supported: %s", CheckHrName(hr).c_str());
        }

        hr = Sink.As(&Services);
        CheckPrint("[evr] IMFGetService: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = Services->GetService(MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(&Display));
            CheckPrint("[evr] display control: %s", CheckHrName(hr).c_str());
            if (SUCCEEDED(hr))
            {
                HWND Current = nullptr;

                hr = Display->GetVideoWindow(&Current);
                CheckPrint("[evr] video window: %s same %d", CheckHrName(hr).c_str(), Current == Window);
            }
            hr = Services->GetService(MR_VIDEO_MIXER_SERVICE, IID_PPV_ARGS(&Mixer));
            CheckPrint("[evr] mixer control: %s", CheckHrName(hr).c_str());
            hr = Services->GetService(MR_VIDEO_ACCELERATION_SERVICE, IID_PPV_ARGS(&Manager));
            CheckPrint("[evr] d3d9 manager: %s", CheckHrName(hr).c_str());
            hr = Services->GetService(MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(&Object));
            CheckPrint("[evr] render service unknown: %s", CheckHrName(hr).c_str());
        }
        hr = Sink.As(&Renderer);
        CheckPrint("[evr] IMFVideoRenderer: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = Renderer->InitializeRenderer(nullptr, nullptr);
            CheckPrint("[evr] initialize default: %s", CheckHrName(hr).c_str());
        }
        hr = Activate->ShutdownObject();
        CheckPrint("[evr] shutdown: %s", CheckHrName(hr).c_str());
        hr = Sink->Shutdown();
        CheckPrint("[evr] sink shutdown after activate shutdown: %s", CheckHrName(hr).c_str());
    }
    Display.Reset();
    Mixer.Reset();
    Manager.Reset();
    Handler.Reset();
    Stream.Reset();
    Services.Reset();
    Renderer.Reset();
    Sink.Reset();
    Activate.Reset();

    hr = MFCreateVideoRenderer(IID_PPV_ARGS(&Sink));
    CheckPrint("[evr] create: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        DWORD Streams = 0;

        hr = Sink->GetStreamSinkCount(&Streams);
        CheckPrint("[evr] uninitialized streams: %s %lu", CheckHrName(hr).c_str(), Streams);
        hr = Sink.As(&Renderer);
        if (SUCCEEDED(hr))
        {
            hr = Renderer->InitializeRenderer(nullptr, nullptr);
            CheckPrint("[evr] create initialize: %s", CheckHrName(hr).c_str());
        }
        RendererDumpHandler("[evr] create", Sink.Get());
        Sink->Shutdown();
    }
    Renderer.Reset();
    Sink.Reset();
    DestroyWindow(Window);
}

/* Shows a few frames on the EVR on a presentation clock */
static
VOID
CheckVideoRendererRun(VOID)
{
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFMediaSink> Sink;
    ComPtr<IMFStreamSink> Stream;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFPresentationClock> Clock;
    ComPtr<IMFPresentationTimeSource> TimeSource;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFSample> Sample;
    PROPVARIANT Context;
    BYTE* Data;
    HWND Window;
    HRESULT hr;
    int Index;

    Window = CreateWindowExW(0, L"STATIC", L"evr run", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 320, 240, nullptr,
                             nullptr, nullptr, nullptr);
    hr = MFCreateVideoRendererActivate(Window, &Activate);
    if (SUCCEEDED(hr))
        hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
    if (SUCCEEDED(hr))
        hr = Sink->GetStreamSinkByIndex(0, &Stream);
    if (SUCCEEDED(hr))
        hr = Stream->GetMediaTypeHandler(&Handler);
    if (SUCCEEDED(hr))
        hr = MFCreateMediaType(&Type);
    if (SUCCEEDED(hr))
    {
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, 320, 240);
        MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, 30, 1);
        Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        hr = Handler->SetCurrentMediaType(Type.Get());
    }
    if (SUCCEEDED(hr))
        hr = MFCreatePresentationClock(&Clock);
    if (SUCCEEDED(hr))
        hr = MFCreateSystemTimeSource(&TimeSource);
    if (SUCCEEDED(hr))
        hr = Clock->SetTimeSource(TimeSource.Get());
    if (SUCCEEDED(hr))
        hr = Sink->SetPresentationClock(Clock.Get());
    CheckPrint("[evr run] setup: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
    {
        if (Sink != nullptr)
            Sink->Shutdown();
        DestroyWindow(Window);
        return;
    }
    RendererDumpRates("[evr run] sink", Sink.Get());
    {
        ComPtr<IMFAttributes> StreamAttributes;

        hr = Stream.As(&StreamAttributes);
        CheckPrint("[evr run] stream attributes: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
            CheckDumpAttributes("[evr run] stream", StreamAttributes.Get());
    }
    {
        ComPtr<IMFGetService> SinkServices;
        ComPtr<IMFVideoDisplayControl> Display;
        MFVideoNormalizedRect SourceRect = {};
        RECT Destination = {};

        if (SUCCEEDED(Sink.As(&SinkServices)) &&
            SUCCEEDED(SinkServices->GetService(MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(&Display))))
        {
            hr = Display->GetVideoPosition(&SourceRect, &Destination);
            CheckPrint("[evr run] position: %s %ld %ld %ld %ld", CheckHrName(hr).c_str(), Destination.left,
                       Destination.top, Destination.right, Destination.bottom);
        }
    }

    hr = Clock->Start(0);
    CheckPrint("[evr run] start: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[evr run] started", Stream.Get(), 300);

    for (Index = 0; Index < 5; Index++)
    {
        Buffer.Reset();
        Sample.Reset();
        MFCreateMemoryBuffer(320 * 240 * 4, &Buffer);
        Buffer->Lock(&Data, nullptr, nullptr);
        memset(Data, 0x40 * Index, 320 * 240 * 4);
        Buffer->Unlock();
        Buffer->SetCurrentLength(320 * 240 * 4);
        MFCreateSample(&Sample);
        Sample->AddBuffer(Buffer.Get());
        Sample->SetSampleTime(Index * 333333LL);
        Sample->SetSampleDuration(333333);
        hr = Stream->ProcessSample(Sample.Get());
        if (FAILED(hr))
            break;
    }
    CheckPrint("[evr run] samples: %s", CheckHrName(hr).c_str());
    {
        ComPtr<IMFGetService> StreamServices;
        ComPtr<IMFVideoSampleAllocator> Allocator;

        hr = Stream.As(&StreamServices);
        if (SUCCEEDED(hr))
            hr = StreamServices->GetService(MR_VIDEO_ACCELERATION_SERVICE, IID_PPV_ARGS(&Allocator));
        CheckPrint("[evr run] stream allocator: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            hr = Allocator->InitializeSampleAllocator(4, Type.Get());
            CheckPrint("[evr run] allocator init: %s", CheckHrName(hr).c_str());
            for (Index = 0; SUCCEEDED(hr) && Index < 3; Index++)
            {
                Sample.Reset();
                hr = Allocator->AllocateSample(&Sample);
                if (SUCCEEDED(hr))
                {
                    Sample->SetSampleTime(Index * 333333LL);
                    Sample->SetSampleDuration(333333);
                    hr = Stream->ProcessSample(Sample.Get());
                }
            }
            CheckPrint("[evr run] surface samples: %s", CheckHrName(hr).c_str());
            RendererDrainEvents("[evr run] surfaces", Stream.Get(), 500);
        }
    }
    PropVariantInit(&Context);
    Context.vt = VT_UI4;
    Context.ulVal = 3;
    hr = Stream->PlaceMarker(MFSTREAMSINK_MARKER_DEFAULT, nullptr, &Context);
    CheckPrint("[evr run] marker: %s", CheckHrName(hr).c_str());
    hr = Stream->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, &Context);
    CheckPrint("[evr run] end of segment: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[evr run] playing", Stream.Get(), 2500);

    hr = Clock->Stop();
    CheckPrint("[evr run] stop: %s", CheckHrName(hr).c_str());
    RendererDrainEvents("[evr run] stopped", Stream.Get(), 300);
    hr = Sink->Shutdown();
    CheckPrint("[evr run] shutdown: %s", CheckHrName(hr).c_str());
    Activate->ShutdownObject();
    DestroyWindow(Window);
}

/* MFGetService, MFShutdownObject, the type handler, segment offsets and property helpers */
static
VOID
CheckServiceHelpers(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IUnknown> Object;
    ComPtr<IMFRateSupport> Rate;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Current;
    ComPtr<IPropertyStore> Store;
    ComPtr<IMFSequencerSource> Sequencer;
    ComPtr<IMFMediaSource> SequencerSource;
    ComPtr<IMFMediaSource> Aggregate;
    ComPtr<IMFCollection> Collection;
    MF_OBJECT_TYPE ObjectType;
    PROPVARIANT Value;
    MFSequencerElementId Id = 0;
    DWORD Count = 0;
    GUID Major = GUID_NULL;
    HRESULT hr;

    hr = MFCreateSourceResolver(&Resolver);
    if (SUCCEEDED(hr))
        hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr,
                                           &ObjectType, &Object);
    if (SUCCEEDED(hr))
    {
        hr = MFGetService(Object.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&Rate));
        CheckPrint("[services] get rate: %s", CheckHrName(hr).c_str());
        hr = MFGetService(Object.Get(), MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(&Rate));
        CheckPrint("[services] get render: %s", CheckHrName(hr).c_str());
        hr = MFShutdownObject(Object.Get());
        CheckPrint("[services] shutdown source: %s", CheckHrName(hr).c_str());
    }
    hr = MFGetService(nullptr, MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&Rate));
    CheckPrint("[services] get null: %s", CheckHrName(hr).c_str());
    hr = MFShutdownObject(nullptr);
    CheckPrint("[services] shutdown null: %s", CheckHrName(hr).c_str());
    MFCreateMediaType(&Type);
    hr = MFGetService(Type.Get(), MF_RATE_CONTROL_SERVICE, IID_PPV_ARGS(&Rate));
    CheckPrint("[services] get on type: %s", CheckHrName(hr).c_str());
    hr = MFShutdownObject(Type.Get());
    CheckPrint("[services] shutdown type: %s", CheckHrName(hr).c_str());

    hr = MFCreateSimpleTypeHandler(&Handler);
    CheckPrint("[services] simple handler: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        hr = Handler->GetMajorType(&Major);
        CheckPrint("[services] simple major: %s", CheckHrName(hr).c_str());
        hr = Handler->GetMediaTypeCount(&Count);
        CheckPrint("[services] simple count: %s %lu", CheckHrName(hr).c_str(), Count);
        hr = Handler->GetCurrentMediaType(&Current);
        CheckPrint("[services] simple current: %s", CheckHrName(hr).c_str());
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        hr = Handler->IsMediaTypeSupported(Type.Get(), nullptr);
        CheckPrint("[services] simple supported unset: %s", CheckHrName(hr).c_str());
        hr = Handler->SetCurrentMediaType(Type.Get());
        CheckPrint("[services] simple set: %s", CheckHrName(hr).c_str());
        hr = Handler->GetMajorType(&Major);
        CheckPrint("[services] simple major after set: %s %s", CheckHrName(hr).c_str(), CheckGuidName(Major).c_str());
        hr = Handler->GetMediaTypeCount(&Count);
        CheckPrint("[services] simple count after set: %s %lu", CheckHrName(hr).c_str(), Count);
        Current.Reset();
        hr = Handler->GetMediaTypeByIndex(0, &Current);
        CheckPrint("[services] simple index 0: %s same %d", CheckHrName(hr).c_str(), Current.Get() == Type.Get());
        Current.Reset();
        hr = Handler->GetMediaTypeByIndex(1, &Current);
        CheckPrint("[services] simple index 1: %s", CheckHrName(hr).c_str());
        Current.Reset();
        MFCreateMediaType(&Current);
        Current->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Current->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        {
            ComPtr<IMFMediaType> Closest;

            hr = Handler->IsMediaTypeSupported(Current.Get(), &Closest);
            CheckPrint("[services] simple supported other: %s closest %d", CheckHrName(hr).c_str(),
                       Closest != nullptr);
        }
        Current->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        hr = Handler->IsMediaTypeSupported(Current.Get(), nullptr);
        CheckPrint("[services] simple supported equal: %s", CheckHrName(hr).c_str());
        Current->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        hr = Handler->IsMediaTypeSupported(Current.Get(), nullptr);
        CheckPrint("[services] simple supported superset: %s", CheckHrName(hr).c_str());
        hr = Handler->SetCurrentMediaType(nullptr);
        CheckPrint("[services] simple set null: %s", CheckHrName(hr).c_str());
        hr = Handler->GetMajorType(&Major);
        CheckPrint("[services] simple major after null: %s", CheckHrName(hr).c_str());
    }

    PropVariantInit(&Value);
    hr = MFCreateSequencerSegmentOffset(7, 12345, &Value);
    CheckPrint("[services] segment offset: %s vt %u", CheckHrName(hr).c_str(), Value.vt);
    PropVariantClear(&Value);
    hr = MFCreateSequencerSegmentOffset(7, 12345, nullptr);
    CheckPrint("[services] segment offset null: %s", CheckHrName(hr).c_str());

    hr = MFCreateSequencerSource(nullptr, &Sequencer);
    CheckPrint("[sequencer] create: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        ComPtr<IMFPresentationDescriptor> Descriptor;
        ComPtr<IMFTopology> Topology;
        ComPtr<IMFMediaSourceTopologyProvider> Provider;
        DWORD Characteristics = 0;

        hr = Sequencer.As(&SequencerSource);
        CheckPrint("[sequencer] media source: %s", CheckHrName(hr).c_str());
        hr = Sequencer.As(&Provider);
        CheckPrint("[sequencer] topology provider: %s", CheckHrName(hr).c_str());
        hr = SequencerSource->GetCharacteristics(&Characteristics);
        CheckPrint("[sequencer] characteristics: %s 0x%lX", CheckHrName(hr).c_str(), Characteristics);
        hr = SequencerSource->CreatePresentationDescriptor(&Descriptor);
        CheckPrint("[sequencer] empty pd: %s", CheckHrName(hr).c_str());
        hr = Sequencer->DeleteTopology(1);
        CheckPrint("[sequencer] delete missing: %s", CheckHrName(hr).c_str());
        hr = Sequencer->AppendTopology(nullptr, 0, &Id);
        CheckPrint("[sequencer] append null: %s", CheckHrName(hr).c_str());
        hr = MFCreateTopology(&Topology);
        if (SUCCEEDED(hr))
        {
            hr = Sequencer->AppendTopology(Topology.Get(), SequencerTopologyFlags_Last, &Id);
            CheckPrint("[sequencer] append empty: %s", CheckHrName(hr).c_str());
        }
        hr = SequencerSource->Shutdown();
        CheckPrint("[sequencer] shutdown: %s", CheckHrName(hr).c_str());
        hr = SequencerSource->GetCharacteristics(&Characteristics);
        CheckPrint("[sequencer] after shutdown: %s", CheckHrName(hr).c_str());
    }

    hr = MFCreateCollection(&Collection);
    if (SUCCEEDED(hr))
    {
        hr = MFCreateAggregateSource(Collection.Get(), &Aggregate);
        CheckPrint("[aggregate] empty: %s", CheckHrName(hr).c_str());
        Aggregate.Reset();
        for (const std::wstring* Clip : { &Context.Clips.AvcAac, &Context.Clips.Wave })
        {
            Object.Reset();
            if (SUCCEEDED(Resolver->CreateObjectFromURL(Clip->c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr,
                                                        &ObjectType, &Object)))
            {
                Collection->AddElement(Object.Get());
            }
        }
        hr = MFCreateAggregateSource(Collection.Get(), &Aggregate);
        CheckPrint("[aggregate] two: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
        {
            ComPtr<IMFPresentationDescriptor> Descriptor;
            DWORD Characteristics = 0;
            DWORD Streams = 0;
            UINT64 Duration = 0;

            Aggregate->GetCharacteristics(&Characteristics);
            hr = Aggregate->CreatePresentationDescriptor(&Descriptor);
            if (SUCCEEDED(hr))
            {
                Descriptor->GetStreamDescriptorCount(&Streams);
                Descriptor->GetUINT64(MF_PD_DURATION, &Duration);
                for (DWORD Index = 0; Index < Streams; Index++)
                {
                    ComPtr<IMFStreamDescriptor> StreamDescriptor;
                    BOOL Selected = FALSE;
                    DWORD Identifier = 0;

                    Descriptor->GetStreamDescriptorByIndex(Index, &Selected, &StreamDescriptor);
                    StreamDescriptor->GetStreamIdentifier(&Identifier);
                    CheckPrint("[aggregate] stream %lu id 0x%lX selected %d", Index, Identifier, Selected);
                }
            }
            CheckPrint("[aggregate] characteristics 0x%lX pd %s streams %lu duration %llu", Characteristics,
                       CheckHrName(hr).c_str(), Streams, Duration);
            Aggregate->Shutdown();
        }
    }

    hr = CreateNamedPropertyStore(reinterpret_cast<INamedPropertyStore**>(Store.GetAddressOf()));
    CheckPrint("[services] named store: %s", CheckHrName(hr).c_str());
}

static
VOID
CheckTranscode(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFTranscodeProfile> Profile;
    ComPtr<IMFAttributes> Container;
    ComPtr<IMFAttributes> Video;
    ComPtr<IMFAttributes> Audio;
    ComPtr<IMFAttributes> Read;
    ComPtr<IMFCollection> Types;
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IUnknown> Object;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFActivate> SinkActivate;
    MF_OBJECT_TYPE ObjectType;
    DWORD Count = 0;
    WORD Nodes = 0;
    HRESULT hr;

    hr = MFCreateTranscodeProfile(&Profile);
    CheckPrint("[transcode] profile: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;
    hr = Profile->GetContainerAttributes(&Read);
    CheckPrint("[transcode] empty container: %s null %d", CheckHrName(hr).c_str(), Read == nullptr);
    Read.Reset();
    hr = Profile->GetVideoAttributes(&Read);
    CheckPrint("[transcode] empty video: %s null %d", CheckHrName(hr).c_str(), Read == nullptr);
    Read.Reset();

    hr = MFTranscodeGetAudioOutputAvailableTypes(MFAudioFormat_AAC, MFT_ENUM_FLAG_ALL, nullptr, &Types);
    if (SUCCEEDED(hr))
        Types->GetElementCount(&Count);
    CheckPrint("[transcode] aac types: %s count>0 %d", CheckHrName(hr).c_str(), Count > 0);
    CheckNote("[transcode] aac types: %lu", Count);
    if (SUCCEEDED(hr) && Count > 0)
    {
        ComPtr<IUnknown> First;
        ComPtr<IMFMediaType> Type;

        Types->GetElement(0, &First);
        if (SUCCEEDED(First.As(&Type)))
            CheckDumpMediaType("[transcode] aac type 0", Type.Get());
    }
    Types.Reset();
    hr = MFTranscodeGetAudioOutputAvailableTypes(GUID_NULL, MFT_ENUM_FLAG_ALL, nullptr, &Types);
    CheckPrint("[transcode] null subtype types: %s", CheckHrName(hr).c_str());
    Types.Reset();

    MFCreateAttributes(&Container, 1);
    Container->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    MFCreateAttributes(&Video, 4);
    Video->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    MFSetAttributeSize(Video.Get(), MF_MT_FRAME_SIZE, 640, 360);
    MFSetAttributeRatio(Video.Get(), MF_MT_FRAME_RATE, 30, 1);
    Video->SetUINT32(MF_MT_AVG_BITRATE, 1000000);
    MFCreateAttributes(&Audio, 4);
    Audio->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    Audio->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    Audio->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    Audio->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
    Audio->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    Profile->SetContainerAttributes(Container.Get());
    Profile->SetVideoAttributes(Video.Get());
    Profile->SetAudioAttributes(Audio.Get());
    hr = Profile->GetContainerAttributes(&Read);
    CheckPrint("[transcode] container: %s copy %d", CheckHrName(hr).c_str(), Read.Get() != Container.Get());
    if (SUCCEEDED(hr))
        CheckDumpAttributes("[transcode] container", Read.Get());

    hr = MFCreateSourceResolver(&Resolver);
    if (SUCCEEDED(hr))
        hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr,
                                           &ObjectType, &Object);
    if (SUCCEEDED(hr))
        hr = Object.As(&Source);
    if (FAILED(hr))
        return;

    hr = MFCreateTranscodeTopology(Source.Get(), (Context.OutDirectory + L"\\transcode.mp4").c_str(), Profile.Get(),
                                   &Topology);
    CheckPrint("[transcode] topology: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        Topology->GetNodeCount(&Nodes);
        CheckPrint("[transcode] nodes %u", Nodes);
        for (WORD Index = 0; Index < Nodes; Index++)
        {
            ComPtr<IMFTopologyNode> Node;
            MF_TOPOLOGY_TYPE NodeType = MF_TOPOLOGY_MAX;
            DWORD Inputs = 0;
            DWORD Outputs = 0;

            ComPtr<IUnknown> NodeObject;
            ComPtr<IMFActivate> NodeActivate;
            ComPtr<IMFTransform> NodeTransform;
            ComPtr<IMFStreamSink> NodeStream;
            ComPtr<IMFTopologyNode> Downstream;
            MF_TOPOLOGY_TYPE DownType = MF_TOPOLOGY_MAX;
            DWORD DownInput = 0;
            CHAR NodePrefix[64];

            Topology->GetNode(Index, &Node);
            Node->GetNodeType(&NodeType);
            Node->GetInputCount(&Inputs);
            Node->GetOutputCount(&Outputs);
            CheckPrint("[transcode] node type %d inputs %lu outputs %lu", (int)NodeType, Inputs, Outputs);
            sprintf_s(NodePrefix, "[transcode] node %u", Index);
            if (SUCCEEDED(Node->GetObject(&NodeObject)))
            {
                CheckPrint("%s object activate %d transform %d stream sink %d", NodePrefix,
                           SUCCEEDED(NodeObject.As(&NodeActivate)), SUCCEEDED(NodeObject.As(&NodeTransform)),
                           SUCCEEDED(NodeObject.As(&NodeStream)));
                if (NodeActivate != nullptr && NodeType == MF_TOPOLOGY_TRANSFORM_NODE)
                {
                    CHAR ActivatePrefix[80];

                    sprintf_s(ActivatePrefix, "%s activate", NodePrefix);
                    CheckDumpAttributes(ActivatePrefix, NodeActivate.Get());
                }
            }
            CheckDumpAttributes(NodePrefix, Node.Get());
            if (Outputs > 0 && SUCCEEDED(Node->GetOutput(0, &Downstream, &DownInput)))
            {
                Downstream->GetNodeType(&DownType);
                CheckPrint("%s output 0 to type %d input %lu", NodePrefix, (int)DownType, DownInput);
            }
            {
                ComPtr<IMFMediaType> Preferred;

                if (Outputs > 0 && SUCCEEDED(Node->GetOutputPrefType(0, &Preferred)))
                {
                    CHAR TypePrefix[80];

                    sprintf_s(TypePrefix, "%s output pref", NodePrefix);
                    CheckDumpMediaType(TypePrefix, Preferred.Get());
                }
            }
        }
        CheckDumpAttributes("[transcode] topology", Topology.Get());
    }
    Topology.Reset();

    hr = MFCreateTranscodeTopology(Source.Get(), nullptr, Profile.Get(), &Topology);
    CheckPrint("[transcode] topology null url: %s", CheckHrName(hr).c_str());
    hr = MFCreateTranscodeTopology(nullptr, L"x.mp4", Profile.Get(), &Topology);
    CheckPrint("[transcode] topology null source: %s", CheckHrName(hr).c_str());
    Container->SetGUID(MF_TRANSCODE_CONTAINERTYPE, GUID_NULL);
    Profile->SetContainerAttributes(Container.Get());
    hr = MFCreateTranscodeTopology(Source.Get(), (Context.OutDirectory + L"\\transcode2.mp4").c_str(), Profile.Get(),
                                   &Topology);
    CheckPrint("[transcode] topology unknown container: %s", CheckHrName(hr).c_str());
    Topology.Reset();

    hr = MFCreateTranscodeSinkActivate(&SinkActivate);
    CheckPrint("[transcode] sink activate: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        ComPtr<IMFMediaSink> TranscodeSink;
        ComPtr<IMFTranscodeSinkInfoProvider> Info;

        CheckDumpAttributes("[transcode] sink activate", SinkActivate.Get());
        hr = SinkActivate.As(&Info);
        CheckPrint("[transcode] sink info provider: %s", CheckHrName(hr).c_str());
        hr = SinkActivate->ActivateObject(IID_PPV_ARGS(&TranscodeSink));
        CheckPrint("[transcode] sink activate bare: %s", CheckHrName(hr).c_str());
        if (Info != nullptr)
        {
            MF_TRANSCODE_SINK_INFO SinkInfo = {};

            hr = Info->SetOutputFile((Context.OutDirectory + L"\\transcode_sink.mp4").c_str());
            CheckPrint("[transcode] sink set file: %s", CheckHrName(hr).c_str());
            Profile->SetContainerAttributes(Container.Get());
            Container->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
            Profile->SetContainerAttributes(Container.Get());
            hr = Info->SetProfile(Profile.Get());
            CheckPrint("[transcode] sink set profile: %s", CheckHrName(hr).c_str());
            hr = Info->GetSinkInfo(&SinkInfo);
            CheckPrint("[transcode] sink info: %s video %lu audio %lu", CheckHrName(hr).c_str(),
                       SinkInfo.dwVideoStreamID, SinkInfo.dwAudioStreamID);
            if (SinkInfo.pVideoMediaType != nullptr)
                SinkInfo.pVideoMediaType->Release();
            if (SinkInfo.pAudioMediaType != nullptr)
                SinkInfo.pAudioMediaType->Release();
            hr = SinkActivate->ActivateObject(IID_PPV_ARGS(&TranscodeSink));
            CheckPrint("[transcode] sink activate configured: %s", CheckHrName(hr).c_str());
            if (SUCCEEDED(hr))
            {
                DWORD Streams = 0;

                TranscodeSink->GetStreamSinkCount(&Streams);
                CheckPrint("[transcode] sink streams %lu", Streams);
                SinkActivate->ShutdownObject();
            }
        }
    }
    Source->Shutdown();
}

VOID
CheckResolver(
    _Inout_ CheckContext& Context)
{
    CheckResolverPart(Context);
    CheckSinkExports(Context);
    CheckAudioRenderer(Context);
    CheckAudioRendererRun();
    CheckVideoRenderer(Context);
    CheckVideoRendererRun();
    CheckServiceHelpers(Context);
    CheckTranscode(Context);
}
