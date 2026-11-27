/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Transcode profiles, the transcode sink activate and transcode topologies
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

/* Stream ids the container sinks give their video and audio streams */
#define MF_TRANSCODE_VIDEO_STREAM   1
#define MF_TRANSCODE_AUDIO_STREAM   2

class MfTranscodeProfile final : public IMFTranscodeProfile
{
public:
    MfTranscodeProfile()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfTranscodeProfile()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTranscodeProfile))
        {
            *Object = static_cast<IMFTranscodeProfile*>(this);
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
    SetAudioAttributes(
        _In_opt_ IMFAttributes* Attributes) override
    {
        return Set(Audio, Attributes);
    }

    STDMETHODIMP
    GetAudioAttributes(
        _Outptr_result_maybenull_ IMFAttributes** Attributes) override
    {
        return Get(Audio, Attributes);
    }

    STDMETHODIMP
    SetVideoAttributes(
        _In_opt_ IMFAttributes* Attributes) override
    {
        return Set(Video, Attributes);
    }

    STDMETHODIMP
    GetVideoAttributes(
        _Outptr_result_maybenull_ IMFAttributes** Attributes) override
    {
        return Get(Video, Attributes);
    }

    STDMETHODIMP
    SetContainerAttributes(
        _In_opt_ IMFAttributes* Attributes) override
    {
        return Set(Container, Attributes);
    }

    STDMETHODIMP
    GetContainerAttributes(
        _Outptr_result_maybenull_ IMFAttributes** Attributes) override
    {
        return Get(Container, Attributes);
    }

private:
    /* The profile keeps the caller's stores, as Windows does */
    HRESULT
    Set(
        _Inout_ RxComPtr<IMFAttributes>& Slot,
        _In_opt_ IMFAttributes* Attributes)
    {
        RxMfLock Guard(&Lock);

        Slot = RxComPtr<IMFAttributes>(Attributes);
        return S_OK;
    }

    HRESULT
    Get(
        _In_ const RxComPtr<IMFAttributes>& Slot,
        _Outptr_result_maybenull_ IMFAttributes** Attributes)
    {
        RxMfLock Guard(&Lock);

        if (Attributes == nullptr)
            return E_POINTER;
        *Attributes = Slot.Copy();
        return S_OK;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFAttributes> Audio;
    RxComPtr<IMFAttributes> Video;
    RxComPtr<IMFAttributes> Container;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateTranscodeProfile(
    _Outptr_ IMFTranscodeProfile** Profile)
{
    if (Profile == nullptr)
        return E_POINTER;
    *Profile = new (std::nothrow) MfTranscodeProfile;
    return *Profile != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* The container a profile asks for, or the one the file name implies */
static
GUID
MfTranscodeContainer(
    _In_opt_ IMFTranscodeProfile* Profile,
    _In_opt_z_ PCWSTR Path)
{
    static const struct
    {
        PCWSTR Extension;
        const GUID* Container;
    } Extensions[] =
    {
        { L".mp4", &MFTranscodeContainerType_MPEG4 },
        { L".m4v", &MFTranscodeContainerType_MPEG4 },
        { L".m4a", &MFTranscodeContainerType_MPEG4 },
        { L".mov", &MFTranscodeContainerType_MPEG4 },
        { L".3gp", &MFTranscodeContainerType_3GP },
        { L".3g2", &MFTranscodeContainerType_3GP },
        { L".mp3", &MFTranscodeContainerType_MP3 },
        { L".aac", &MFTranscodeContainerType_ADTS },
        { L".adts", &MFTranscodeContainerType_ADTS },
        { L".ac3", &MFTranscodeContainerType_AC3 },
        { L".wav", &MFTranscodeContainerType_WAVE },
        { L".avi", &MFTranscodeContainerType_AVI },
        { L".wmv", &MFTranscodeContainerType_ASF },
        { L".wma", &MFTranscodeContainerType_ASF },
        { L".asf", &MFTranscodeContainerType_ASF },
    };
    RxComPtr<IMFAttributes> Attributes;
    GUID Container = GUID_NULL;
    PCWSTR Dot;

    if (Profile != nullptr && SUCCEEDED(Profile->GetContainerAttributes(Attributes.Put())) &&
        Attributes.Get() != nullptr && SUCCEEDED(Attributes->GetGUID(MF_TRANSCODE_CONTAINERTYPE, &Container)) &&
        Container != GUID_NULL)
    {
        return Container;
    }

    Dot = Path != nullptr ? wcsrchr(Path, L'.') : nullptr;
    if (Dot == nullptr)
        return GUID_NULL;
    for (const auto& Entry : Extensions)
    {
        if (_wcsicmp(Dot, Entry.Extension) == 0)
            return *Entry.Container;
    }
    return GUID_NULL;
}

/* A container sink for an optional video and audio type */
static
HRESULT
MfCreateContainerSink(
    _In_ REFGUID Container,
    _In_ IMFByteStream* Stream,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    using WaveSinkFunction = HRESULT (STDAPICALLTYPE *)(IMFByteStream*, IMFMediaType*, IMFMediaSink**);
    WaveSinkFunction CreateWave;
    HMODULE Module;

    if (Container == MFTranscodeContainerType_MPEG4)
        return MFCreateMPEG4MediaSink(Stream, Video, Audio, Sink);
    if (Container == MFTranscodeContainerType_FMPEG4)
        return MFCreateFMPEG4MediaSink(Stream, Video, Audio, Sink);
    if (Container == MFTranscodeContainerType_3GP)
        return MFCreate3GPMediaSink(Stream, Video, Audio, Sink);
    if (Container == MFTranscodeContainerType_MP3)
        return MFCreateMP3MediaSink(Stream, Sink);
    if (Container == MFTranscodeContainerType_ADTS)
        return MFCreateADTSMediaSink(Stream, Audio, Sink);
    if (Container == MFTranscodeContainerType_AC3)
        return MFCreateAC3MediaSink(Stream, Audio, Sink);
    if (Container == MFTranscodeContainerType_WAVE)
    {
        Module = RxMfLoadSibling(L"mfsrcsnk.dll");
        if (Module == NULL)
            Module = LoadLibraryExW(L"mfsrcsnk.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        CreateWave = Module != NULL ? reinterpret_cast<WaveSinkFunction>(GetProcAddress(Module, "MFCreateWAVEMediaSink"))
                                    : nullptr;
        if (CreateWave == nullptr)
            return E_NOTIMPL;
        return CreateWave(Stream, Audio, Sink);
    }
    return MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED;
}

/* Builds the container sink once it knows where to write and what the streams carry */
class MfTranscodeSinkActivate final : public RxMfAttributes<IMFActivate>, public IMFTranscodeSinkInfoProvider
{
public:
    MfTranscodeSinkActivate()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfTranscodeSinkActivate()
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
            *Object = static_cast<IMFActivate*>(this);
        else if (Riid == __uuidof(IMFTranscodeSinkInfoProvider))
            *Object = static_cast<IMFTranscodeSinkInfoProvider*>(this);
        else
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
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
        RxComPtr<IMFByteStream> Stream;
        RxMfLock Guard(&Lock);
        GUID Container;
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (Sink.Get() == nullptr)
        {
            if ((Path.empty() && StreamActivate.Get() == nullptr) || Profile.Get() == nullptr)
                return E_UNEXPECTED;

            Container = MfTranscodeContainer(Profile.Get(), Path.empty() ? nullptr : Path.c_str());

            /* Without a topology to say otherwise, the profile alone describes the streams */
            if (VideoType.Get() == nullptr && AudioType.Get() == nullptr)
            {
                ProfileType(MFMediaType_Video, VideoType);
                ProfileType(MFMediaType_Audio, AudioType);
            }
            if (StreamActivate.Get() != nullptr)
                hr = StreamActivate->ActivateObject(IID_PPV_ARGS(Stream.Put()));
            else
                hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE,
                                  Path.c_str(), Stream.Put());
            if (SUCCEEDED(hr))
                hr = MfCreateContainerSink(Container, Stream.Get(), VideoType.Get(), AudioType.Get(), Sink.Put());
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

    STDMETHODIMP
    SetOutputFile(
        _In_ LPCWSTR FileName) override
    {
        RxMfLock Guard(&Lock);

        if (FileName == nullptr)
            return E_POINTER;
        Path = FileName;
        StreamActivate.Reset();
        return S_OK;
    }

    STDMETHODIMP
    SetOutputByteStream(
        _In_ IMFActivate* ByteStreamActivate) override
    {
        RxMfLock Guard(&Lock);

        if (ByteStreamActivate == nullptr)
            return E_POINTER;
        StreamActivate = RxComPtr<IMFActivate>(ByteStreamActivate);
        Path.clear();
        return S_OK;
    }

    STDMETHODIMP
    SetProfile(
        _In_ IMFTranscodeProfile* NewProfile) override
    {
        RxMfLock Guard(&Lock);

        if (NewProfile == nullptr)
            return E_POINTER;
        Profile = RxComPtr<IMFTranscodeProfile>(NewProfile);
        return S_OK;
    }

    STDMETHODIMP
    GetSinkInfo(
        _Out_ MF_TRANSCODE_SINK_INFO* Info) override
    {
        RxMfLock Guard(&Lock);

        if (Info == nullptr)
            return E_POINTER;
        Info->dwVideoStreamID = VideoType.Get() != nullptr ? MF_TRANSCODE_VIDEO_STREAM : 0;
        Info->pVideoMediaType = VideoType.Copy();
        Info->dwAudioStreamID = AudioType.Get() != nullptr ? MF_TRANSCODE_AUDIO_STREAM : 0;
        Info->pAudioMediaType = AudioType.Copy();
        return S_OK;
    }

    /* The topology builder fills in the encoded type of each stream */
    VOID
    SetStreamTypes(
        _In_opt_ IMFMediaType* Video,
        _In_opt_ IMFMediaType* Audio)
    {
        RxMfLock Guard(&Lock);

        VideoType = RxComPtr<IMFMediaType>(Video);
        AudioType = RxComPtr<IMFMediaType>(Audio);
    }

private:
    VOID
    ProfileType(
        _In_ REFGUID Major,
        _Inout_ RxComPtr<IMFMediaType>& Type)
    {
        RxComPtr<IMFAttributes> Settings;
        HRESULT hr;

        hr = (Major == MFMediaType_Video) ? Profile->GetVideoAttributes(Settings.Put())
                                          : Profile->GetAudioAttributes(Settings.Put());
        if (FAILED(hr) || Settings.Get() == nullptr || FAILED(MFCreateMediaType(Type.Put())))
            return;
        Settings->CopyAllItems(Type.Get());
        Type->SetGUID(MF_MT_MAJOR_TYPE, Major);
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    std::wstring Path;
    RxComPtr<IMFActivate> StreamActivate;
    RxComPtr<IMFTranscodeProfile> Profile;
    RxComPtr<IMFMediaType> VideoType;
    RxComPtr<IMFMediaType> AudioType;
    RxComPtr<IMFMediaSink> Sink;
};

static
HRESULT
MfCreateTranscodeSink(
    _Outptr_ MfTranscodeSinkActivate** Activate)
{
    MfTranscodeSinkActivate* Created;
    HRESULT hr;

    *Activate = nullptr;
    Created = new (std::nothrow) MfTranscodeSinkActivate;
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

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateTranscodeSinkActivate(
    _Outptr_ IMFActivate** Activate)
{
    MfTranscodeSinkActivate* Created;
    HRESULT hr;

    if (Activate == nullptr)
        return E_POINTER;
    hr = MfCreateTranscodeSink(&Created);
    *Activate = Created;
    return hr;
}

/* The first encoder MFTEnumEx offers for an output subtype */
static
HRESULT
MfFindEncoder(
    _In_ REFGUID Major,
    _In_ REFGUID Subtype,
    _In_ UINT32 Flags,
    _Outptr_ IMFActivate** Encoder)
{
    MFT_REGISTER_TYPE_INFO Output = { Major, Subtype };
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    HRESULT hr;

    *Encoder = nullptr;
    hr = MFTEnumEx(Major == MFMediaType_Video ? MFT_CATEGORY_VIDEO_ENCODER : MFT_CATEGORY_AUDIO_ENCODER, Flags,
                   nullptr, &Output, &Activates, &Count);
    if (FAILED(hr))
        return hr;
    if (Count == 0)
        hr = MF_E_TOPO_CODEC_NOT_FOUND;
    else
        *Encoder = Activates[0];
    for (Index = (Count == 0) ? 0 : 1; Index < Count; Index++)
        Activates[Index]->Release();
    CoTaskMemFree(Activates);
    return hr;
}

/* The encoded type of one stream: what the profile says, filled in from the source where it says nothing */
static
HRESULT
MfBuildTargetType(
    _In_ IMFAttributes* Settings,
    _In_ REFGUID Major,
    _In_ IMFMediaType* SourceType,
    _Outptr_ IMFMediaType** Target)
{
    static const GUID* VideoKeys[] =
    {
        &MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO, &MF_MT_INTERLACE_MODE,
    };
    static const GUID* AudioKeys[] =
    {
        &MF_MT_AUDIO_NUM_CHANNELS, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &MF_MT_AUDIO_BITS_PER_SAMPLE,
    };
    RxComPtr<IMFMediaType> Type;
    PROPVARIANT Value;
    UINT32 Count;
    UINT32 Index;
    HRESULT hr;

    *Target = nullptr;
    hr = MFCreateMediaType(Type.Put());
    if (FAILED(hr))
        return hr;
    hr = Settings->CopyAllItems(Type.Get());
    if (FAILED(hr))
        return hr;
    Type->SetGUID(MF_MT_MAJOR_TYPE, Major);

    const GUID* const* Keys = (Major == MFMediaType_Video) ? VideoKeys : AudioKeys;
    Count = (Major == MFMediaType_Video) ? _countof(VideoKeys) : _countof(AudioKeys);
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        if (FAILED(Type->GetItem(*Keys[Index], nullptr)) && SUCCEEDED(SourceType->GetItem(*Keys[Index], &Value)))
            Type->SetItem(*Keys[Index], Value);
        PropVariantClear(&Value);
    }

    *Target = Type.Copy();
    return S_OK;
}

static
HRESULT
MfBuildTranscodeTopology(
    _In_ IMFMediaSource* Source,
    _In_opt_z_ PCWSTR Path,
    _In_opt_ IMFActivate* StreamActivate,
    _In_ IMFTranscodeProfile* Profile,
    _Outptr_ IMFTopology** Topology)
{
    RxComPtr<IMFPresentationDescriptor> Descriptor;
    RxComPtr<IMFTopology> Built;
    RxComPtr<IMFMediaType> VideoTarget;
    RxComPtr<IMFMediaType> AudioTarget;
    MfTranscodeSinkActivate* SinkActivate = nullptr;
    IMFTranscodeSinkInfoProvider* Provider = nullptr;
    GUID Container;
    DWORD Streams = 0;
    DWORD Index;
    WORD Branch = 0;
    UINT32 EnumFlags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;
    HRESULT hr;

    *Topology = nullptr;

    Container = MfTranscodeContainer(Profile, Path);
    hr = Source->CreatePresentationDescriptor(Descriptor.Put());
    if (SUCCEEDED(hr))
        hr = Descriptor->GetStreamDescriptorCount(&Streams);
    if (SUCCEEDED(hr))
        hr = MFCreateTopology(Built.Put());
    if (SUCCEEDED(hr))
        hr = MfCreateTranscodeSink(&SinkActivate);
    if (FAILED(hr))
        return hr;

    SinkActivate->QueryInterface(IID_PPV_ARGS(&Provider));
    if (Path != nullptr)
        Provider->SetOutputFile(Path);
    else
        Provider->SetOutputByteStream(StreamActivate);
    Provider->SetProfile(Profile);
    Provider->Release();

    for (Index = 0; SUCCEEDED(hr) && Index < Streams; Index++)
    {
        RxComPtr<IMFStreamDescriptor> Stream;
        RxComPtr<IMFMediaTypeHandler> Handler;
        RxComPtr<IMFMediaType> SourceType;
        RxComPtr<IMFAttributes> Settings;
        RxComPtr<IMFMediaType> Target;
        RxComPtr<IMFActivate> Encoder;
        RxComPtr<IMFTopologyNode> SourceNode;
        RxComPtr<IMFTopologyNode> EncoderNode;
        RxComPtr<IMFTopologyNode> OutputNode;
        GUID Major = GUID_NULL;
        GUID Subtype = GUID_NULL;
        BOOL Selected = FALSE;
        DWORD SinkStream;

        hr = Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Stream.Put());
        if (SUCCEEDED(hr))
            hr = Stream->GetMediaTypeHandler(Handler.Put());
        if (SUCCEEDED(hr))
            hr = Handler->GetMajorType(&Major);
        if (FAILED(hr))
            break;

        if (Major == MFMediaType_Video)
            hr = Profile->GetVideoAttributes(Settings.Put());
        else if (Major == MFMediaType_Audio)
            hr = Profile->GetAudioAttributes(Settings.Put());

        /* One stream of each kind is carried; the rest, and kinds the profile skips, are dropped */
        if (FAILED(hr) || Settings.Get() == nullptr || (Major == MFMediaType_Video && VideoTarget.Get() != nullptr) ||
            (Major == MFMediaType_Audio && AudioTarget.Get() != nullptr) || !Selected ||
            FAILED(Settings->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        {
            Descriptor->DeselectStream(Index);
            hr = S_OK;
            continue;
        }

        hr = Handler->GetMediaTypeByIndex(0, SourceType.Put());
        if (SUCCEEDED(hr))
            hr = MfBuildTargetType(Settings.Get(), Major, SourceType.Get(), Target.Put());
        if (FAILED(hr))
            break;

        if (!MFGetAttributeUINT32(Settings.Get(), MF_TRANSCODE_DONOT_INSERT_ENCODER, FALSE))
        {
            hr = MfFindEncoder(Major, Subtype, EnumFlags, Encoder.Put());
            if (FAILED(hr))
                break;
            Encoder->SetUnknown(MFT_PREFERRED_OUTPUTTYPE_Attribute, Target.Get());
            Encoder->SetUnknown(MFT_PREFERRED_ENCODER_PROFILE, Settings.Get());
        }

        SinkStream = (Major == MFMediaType_Video) ? MF_TRANSCODE_VIDEO_STREAM : MF_TRANSCODE_AUDIO_STREAM;
        if (Major == MFMediaType_Video)
            VideoTarget = Target;
        else
            AudioTarget = Target;

        hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, SourceNode.Put());
        if (SUCCEEDED(hr))
        {
            SourceNode->SetUnknown(MF_TOPONODE_SOURCE, Source);
            SourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, Descriptor.Get());
            SourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, Stream.Get());
            SourceNode->SetUINT32(MF_TOPONODE_CONNECT_METHOD,
                                  MF_CONNECT_ALLOW_DECODER | MF_CONNECT_RESOLVE_INDEPENDENT_OUTPUTTYPES);
            SourceNode->SetUINT32(MF_TOPONODE_WORKQUEUE_ID, Branch);
            hr = Built->AddNode(SourceNode.Get());
        }

        if (SUCCEEDED(hr) && Encoder.Get() != nullptr)
        {
            CLSID EncoderClsid = GUID_NULL;

            hr = MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, EncoderNode.Put());
            if (SUCCEEDED(hr))
            {
                EncoderNode->SetObject(Encoder.Get());
                if (SUCCEEDED(Encoder->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &EncoderClsid)))
                    EncoderNode->SetGUID(MF_TOPONODE_TRANSFORM_OBJECTID, EncoderClsid);
                EncoderNode->SetUINT32(MF_TOPONODE_WORKQUEUE_ID, Branch);
                hr = Built->AddNode(EncoderNode.Get());
            }
        }

        if (SUCCEEDED(hr))
            hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, OutputNode.Put());
        if (SUCCEEDED(hr))
        {
            OutputNode->SetObject(static_cast<IMFActivate*>(SinkActivate));
            OutputNode->SetUINT32(MF_TOPONODE_STREAMID, SinkStream);
            OutputNode->SetUINT32(MF_TOPONODE_NOSHUTDOWN_ON_REMOVE, FALSE);
            OutputNode->SetUINT32(MF_TOPONODE_WORKQUEUE_ID, Branch);
            hr = Built->AddNode(OutputNode.Get());
        }

        if (SUCCEEDED(hr) && EncoderNode.Get() != nullptr)
        {
            hr = SourceNode->ConnectOutput(0, EncoderNode.Get(), 0);
            if (SUCCEEDED(hr))
                hr = EncoderNode->ConnectOutput(0, OutputNode.Get(), 0);
        }
        else if (SUCCEEDED(hr))
        {
            hr = SourceNode->ConnectOutput(0, OutputNode.Get(), 0);
        }
        Branch++;
    }

    if (SUCCEEDED(hr) && Branch == 0)
        hr = MF_E_TOPO_CODEC_NOT_FOUND;
    if (SUCCEEDED(hr))
    {
        SinkActivate->SetStreamTypes(VideoTarget.Get(), AudioTarget.Get());
        Built->SetUINT32(MF_TOPOLOGY_ENUMERATE_SOURCE_TYPES, TRUE);
        *Topology = Built.Copy();
    }
    RX_TRACE(L"transcode topology to container %s: 0x%08lX", Container == GUID_NULL ? L"unknown" : L"known", hr);
    SinkActivate->Release();
    return hr;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateTranscodeTopology(
    _In_ IMFMediaSource* Source,
    _In_ LPCWSTR OutputPath,
    _In_ IMFTranscodeProfile* Profile,
    _Outptr_ IMFTopology** Topology)
{
    if (Source == nullptr || OutputPath == nullptr || Profile == nullptr || Topology == nullptr)
        return E_POINTER;
    return MfBuildTranscodeTopology(Source, OutputPath, nullptr, Profile, Topology);
}

/* Hands an existing byte stream to the transcode sink */
class MfByteStreamActivate final : public RxMfAttributes<IMFActivate>
{
public:
    explicit
    MfByteStreamActivate(
        _In_ IMFByteStream* Output) : Stream(Output)
    {
        MfModuleLock();
    }

    ~MfByteStreamActivate()
    {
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
        if (Object == nullptr)
            return E_POINTER;
        return Stream->QueryInterface(Riid, Object);
    }

    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        return S_OK;
    }

private:
    LONG RefCount = 1;
    RxComPtr<IMFByteStream> Stream;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateTranscodeTopologyFromByteStream(
    _In_ IMFMediaSource* Source,
    _In_ IMFByteStream* OutputStream,
    _In_ IMFTranscodeProfile* Profile,
    _Out_ IMFTopology** Topology)
{
    MfByteStreamActivate* Activate;
    HRESULT hr;

    if (Source == nullptr || OutputStream == nullptr || Profile == nullptr || Topology == nullptr)
        return E_POINTER;

    Activate = new (std::nothrow) MfByteStreamActivate(OutputStream);
    if (Activate == nullptr)
        return E_OUTOFMEMORY;
    hr = Activate->Initialize();
    if (SUCCEEDED(hr))
        hr = MfBuildTranscodeTopology(Source, nullptr, Activate, Profile, Topology);
    Activate->Release();
    return hr;
}

/* Every output type the matching audio encoders list, encoder by encoder */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFTranscodeGetAudioOutputAvailableTypes(
    _In_ REFGUID Subtype,
    _In_ DWORD Flags,
    _In_opt_ IMFAttributes* CodecConfig,
    _Outptr_ IMFCollection** AvailableTypes)
{
    MFT_REGISTER_TYPE_INFO Output = { MFMediaType_Audio, Subtype };
    RxComPtr<IMFCollection> Collection;
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    DWORD TypeIndex;
    HRESULT hr;

    if (AvailableTypes == nullptr)
        return E_POINTER;
    *AvailableTypes = nullptr;

    hr = MFTEnumEx(MFT_CATEGORY_AUDIO_ENCODER, Flags, nullptr, &Output, &Activates, &Count);
    if (FAILED(hr))
        return hr;
    if (Count == 0)
        hr = MF_E_TOPO_CODEC_NOT_FOUND;
    if (SUCCEEDED(hr))
        hr = MFCreateCollection(Collection.Put());

    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        RxComPtr<IMFTransform> Encoder;
        RxComPtr<IPropertyStore> Store;
        RxComPtr<IMFMediaType> Type;
        PROPERTYKEY Key;
        PROPVARIANT Value;
        UINT32 Items = 0;
        UINT32 Item;

        if (FAILED(Activates[Index]->ActivateObject(IID_PPV_ARGS(Encoder.Put()))))
            continue;

        /* Codec settings are handed to the encoder as properties keyed by their GUID */
        if (CodecConfig != nullptr && SUCCEEDED(Encoder->QueryInterface(IID_PPV_ARGS(Store.Put()))) &&
            SUCCEEDED(CodecConfig->GetCount(&Items)))
        {
            for (Item = 0; Item < Items; Item++)
            {
                PropVariantInit(&Value);
                if (SUCCEEDED(CodecConfig->GetItemByIndex(Item, &Key.fmtid, &Value)))
                {
                    Key.pid = 0;
                    Store->SetValue(Key, Value);
                }
                PropVariantClear(&Value);
            }
        }

        for (TypeIndex = 0; SUCCEEDED(Encoder->GetOutputAvailableType(0, TypeIndex, Type.Put())); TypeIndex++)
        {
            Collection->AddElement(Type.Get());
            Type.Reset();
        }
        Activates[Index]->ShutdownObject();
    }

    for (Index = 0; Index < Count; Index++)
        Activates[Index]->Release();
    CoTaskMemFree(Activates);
    if (SUCCEEDED(hr))
        *AvailableTypes = Collection.Copy();
    return hr;
}
