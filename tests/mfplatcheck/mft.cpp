/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Transform registration, enumeration and activation objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

/* Made up for the checks, never a real transform */
static const CLSID PcFakeMft = { 0x7a3c1e52, 0x9d04, 0x4b6f, { 0x8e, 0x21, 0x5c, 0x90, 0x1d, 0x44, 0xa7, 0x13 } };
static const CLSID PcFakeMft2 = { 0x7a3c1e52, 0x9d04, 0x4b6f, { 0x8e, 0x21, 0x5c, 0x90, 0x1d, 0x44, 0xa7, 0x14 } };

/* The Microsoft H.264 decoder, CLSID_CMSH264DecoderMFT */
static const CLSID PcH264Decoder = { 0x62ce7e72, 0x4c71, 0x4d20, { 0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d } };

static
VOID
PcReportActivates(
    _In_z_ PCSTR Key,
    _In_ HRESULT Result,
    _In_reads_opt_(Count) IMFActivate** Activates,
    _In_ UINT32 Count)
{
    char Name[128];
    UINT32 Index;

    PcReport(Key, "0x%08lX count %u", Result, Count);
    for (Index = 0; Index < Count; Index++)
    {
        sprintf_s(Name, "%s.%u", Key, Index);
        PcReportAttributes(Name, Activates[Index]);
        Activates[Index]->Release();
    }
    CoTaskMemFree(Activates);
}

static
VOID
PcEnumEx(
    _In_z_ PCSTR Key,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output)
{
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    HRESULT hr;

    hr = MFTEnumEx(Category, Flags, Input, Output, &Activates, &Count);
    PcReportActivates(Key, hr, Activates, Count);
}

static
VOID
PcEnum2(
    _In_z_ PCSTR Key,
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _In_opt_ IMFAttributes* Attributes)
{
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    HRESULT hr;

    hr = MFTEnum2(Category, Flags, Input, Output, Attributes, &Activates, &Count);
    PcReportActivates(Key, hr, Activates, Count);
}

static
VOID
PcMftEnumerate(VOID)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Category;
    } Categories[] =
    {
        { "video_decoder", &MFT_CATEGORY_VIDEO_DECODER },
        { "video_encoder", &MFT_CATEGORY_VIDEO_ENCODER },
        { "video_processor", &MFT_CATEGORY_VIDEO_PROCESSOR },
        { "video_effect", &MFT_CATEGORY_VIDEO_EFFECT },
        { "audio_decoder", &MFT_CATEGORY_AUDIO_DECODER },
        { "audio_encoder", &MFT_CATEGORY_AUDIO_ENCODER },
        { "audio_effect", &MFT_CATEGORY_AUDIO_EFFECT },
        { "multiplexer", &MFT_CATEGORY_MULTIPLEXER },
        { "demultiplexer", &MFT_CATEGORY_DEMULTIPLEXER },
        { "other", &MFT_CATEGORY_OTHER },
        { "video_renderer_effect", &MFT_CATEGORY_VIDEO_RENDERER_EFFECT },
        { "encryptor", &MFT_CATEGORY_ENCRYPTOR },
        { "null", &GUID_NULL },
    };
    MFT_REGISTER_TYPE_INFO H264 = { MFMediaType_Video, MFVideoFormat_H264 };
    MFT_REGISTER_TYPE_INFO Hevc = { MFMediaType_Video, MFVideoFormat_HEVC };
    MFT_REGISTER_TYPE_INFO Av1 = { MFMediaType_Video, MFVideoFormat_AV1 };
    MFT_REGISTER_TYPE_INFO Nv12 = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO AnyVideo = { MFMediaType_Video, GUID_NULL };
    MFT_REGISTER_TYPE_INFO NullType = { GUID_NULL, GUID_NULL };
    MFT_REGISTER_TYPE_INFO Aac = { MFMediaType_Audio, MFAudioFormat_AAC };
    MFT_REGISTER_TYPE_INFO Pcm = { MFMediaType_Audio, MFAudioFormat_PCM };
    MFT_REGISTER_TYPE_INFO Float = { MFMediaType_Audio, MFAudioFormat_Float };
    IMFActivate** Activates;
    UINT32 Count;
    char Name[96];

    for (const auto& Each : Categories)
    {
        sprintf_s(Name, "all_%s", Each.Name);
        PcEnumEx(Name, *Each.Category, MFT_ENUM_FLAG_ALL, nullptr, nullptr);
        sprintf_s(Name, "default_%s", Each.Name);
        PcEnumEx(Name, *Each.Category, 0, nullptr, nullptr);
    }

    PcEnumEx("h264_decoders", MFT_CATEGORY_VIDEO_DECODER, 0, &H264, nullptr);
    PcEnumEx("h264_decoders_hw", MFT_CATEGORY_VIDEO_DECODER,
             MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &H264, nullptr);
    PcEnumEx("h264_decoders_hw_only", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_HARDWARE, &H264, nullptr);
    PcEnumEx("hevc_decoders", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &Hevc, nullptr);
    PcEnumEx("av1_decoders", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &Av1, nullptr);
    PcEnumEx("h264_decoders_to_nv12", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &H264, &Nv12);
    PcEnumEx("any_video_decoder", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &AnyVideo, nullptr);
    PcEnumEx("null_type_decoder", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &NullType, nullptr);
    PcEnumEx("h264_encoders", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264);
    PcEnumEx("h264_encoders_sorted", MFT_CATEGORY_VIDEO_ENCODER,
             MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
             nullptr, &H264);
    PcEnumEx("h264_encoders_hw_async", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_ASYNCMFT,
             nullptr, &H264);
    PcEnumEx("hevc_encoders", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &Hevc);
    PcEnumEx("av1_encoders", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &Av1);
    PcEnumEx("nv12_to_h264", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, &Nv12, &H264);
    PcEnumEx("nv12_processors", MFT_CATEGORY_VIDEO_PROCESSOR, MFT_ENUM_FLAG_ALL, &Nv12, &Nv12);
    PcEnumEx("aac_decoders", MFT_CATEGORY_AUDIO_DECODER, 0, &Aac, nullptr);
    PcEnumEx("aac_to_float", MFT_CATEGORY_AUDIO_DECODER, 0, &Aac, &Float);
    PcEnumEx("pcm_to_aac", MFT_CATEGORY_AUDIO_ENCODER, 0, &Pcm, &Aac);
    PcEnumEx("transcode_only", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL | MFT_ENUM_FLAG_TRANSCODE_ONLY,
             nullptr, &H264);
    PcEnumEx("field_of_use", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_FIELDOFUSE, nullptr, nullptr);
    PcEnumEx("bogus_flags", MFT_CATEGORY_VIDEO_DECODER, 0x80000000, &H264, nullptr);

    Activates = nullptr;
    Count = 77;
    PcReport("enumex_null_out", "0x%08lX", MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, 0, nullptr, nullptr, nullptr,
                                                     &Count));
    PcReport("enumex_null_count", "0x%08lX", MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, 0, nullptr, nullptr,
                                                       &Activates, nullptr));
    CoTaskMemFree(Activates);
}

/* The LUID of the first hardware adapter, as MFTEnum2 matches it */
static
BOOLEAN
PcFirstAdapterLuid(
    _Out_ LUID* Luid)
{
    ComPtr<IDXGIFactory1> Factory;
    ComPtr<IDXGIAdapter1> Adapter;
    DXGI_ADAPTER_DESC1 Desc;
    UINT Index;

    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory))))
        return FALSE;

    for (Index = 0; Factory->EnumAdapters1(Index, &Adapter) == S_OK; Index++)
    {
        Adapter->GetDesc1(&Desc);
        if ((Desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
        {
            *Luid = Desc.AdapterLuid;
            return TRUE;
        }
    }
    return FALSE;
}

static
VOID
PcMftEnum2(VOID)
{
    MFT_REGISTER_TYPE_INFO H264 = { MFMediaType_Video, MFVideoFormat_H264 };
    ComPtr<IMFAttributes> Attributes;
    IMFActivate** Activates;
    UINT32 Count;
    LUID Luid;
    UINT64 Packed;

    PcEnum2("enum2_no_attributes", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264, nullptr);

    MFCreateAttributes(&Attributes, 1);
    if (Attributes == nullptr)
        return;
    PcEnum2("enum2_empty_attributes", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264,
            Attributes.Get());

    /* The adapter is given as the LUID's bytes */
    if (PcFirstAdapterLuid(&Luid))
    {
        Attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&Luid), sizeof(Luid));
        PcEnum2("enum2_adapter_encoders", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264,
                Attributes.Get());
        PcEnum2("enum2_adapter_all_encoders", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, nullptr,
                Attributes.Get());
        PcEnum2("enum2_adapter_all_decoders", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, nullptr, nullptr,
                Attributes.Get());
        PcEnum2("enum2_adapter_processors", MFT_CATEGORY_VIDEO_PROCESSOR, MFT_ENUM_FLAG_ALL, nullptr, nullptr,
                Attributes.Get());
        PcEnum2("enum2_adapter_sorted", MFT_CATEGORY_VIDEO_ENCODER,
                MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &H264, Attributes.Get());
        PcEnum2("enum2_adapter_no_hardware_flag", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_SYNCMFT, nullptr,
                &H264, Attributes.Get());
        PcEnum2("enum2_adapter_no_match", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, &H264, &H264,
                Attributes.Get());
        Attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&Luid), 4);
        PcEnum2("enum2_adapter_short", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264,
                Attributes.Get());
    }

    Packed = 0x123456789ULL;
    Attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&Packed), sizeof(Packed));
    PcEnum2("enum2_bogus_adapter", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264, Attributes.Get());
    Attributes->SetUINT64(MFT_ENUM_ADAPTER_LUID, Packed);
    PcEnum2("enum2_adapter_wrong_type", MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_ALL, nullptr, &H264,
            Attributes.Get());

    Activates = nullptr;
    Count = 0;
    PcReport("enum2_null_out", "0x%08lX", MFTEnum2(MFT_CATEGORY_VIDEO_DECODER, 0, nullptr, nullptr, nullptr,
                                                   nullptr, &Count));
}

static
VOID
PcMftEnumClsids(VOID)
{
    MFT_REGISTER_TYPE_INFO H264 = { MFMediaType_Video, MFVideoFormat_H264 };
    MFT_REGISTER_TYPE_INFO Pcm = { MFMediaType_Audio, MFAudioFormat_PCM };
    CLSID* Clsids;
    UINT32 Count;
    UINT32 Index;
    char Name[64];
    HRESULT hr;

    struct
    {
        PCSTR Name;
        const GUID* Category;
        MFT_REGISTER_TYPE_INFO* Input;
        MFT_REGISTER_TYPE_INFO* Output;
    } Queries[] =
    {
        { "enum_video_decoders", &MFT_CATEGORY_VIDEO_DECODER, nullptr, nullptr },
        { "enum_h264_decoders", &MFT_CATEGORY_VIDEO_DECODER, &H264, nullptr },
        { "enum_h264_encoders", &MFT_CATEGORY_VIDEO_ENCODER, nullptr, &H264 },
        { "enum_audio_effects", &MFT_CATEGORY_AUDIO_EFFECT, &Pcm, nullptr },
        { "enum_null_category", &GUID_NULL, nullptr, nullptr },
    };

    for (const auto& Query : Queries)
    {
        Clsids = nullptr;
        Count = 0;
        hr = MFTEnum(*Query.Category, 0, Query.Input, Query.Output, nullptr, &Clsids, &Count);
        PcReport(Query.Name, "0x%08lX count %u", hr, Count);
        for (Index = 0; Index < Count; Index++)
        {
            sprintf_s(Name, "%s.%u", Query.Name, Index);
            PcReport(Name, "%s", PcGuidName(Clsids[Index]).c_str());
        }
        CoTaskMemFree(Clsids);
    }
}

static
VOID
PcMftInfo(VOID)
{
    static const CLSID AmdH264Encoder = { 0xadc9bc80, 0x0f41, 0x46c6,
                                          { 0xab, 0x75, 0xd6, 0x93, 0xd7, 0x93, 0x59, 0x7d } };
    static const CLSID Multiplexer = { 0xab300f71, 0x01ab, 0x46d2, { 0xab, 0x6c, 0x64, 0x90, 0x6c, 0xb0, 0x32, 0x58 } };
    const CLSID* Clsids[] = { &PcH264Decoder, &AmdH264Encoder, &Multiplexer, &PcFakeMft };
    MFT_REGISTER_TYPE_INFO* Inputs;
    MFT_REGISTER_TYPE_INFO* Outputs;
    IMFAttributes* Attributes;
    UINT32 InputCount;
    UINT32 OutputCount;
    UINT32 Index;
    PWSTR Name;
    char Key[64];
    HRESULT hr;

    for (const CLSID* Clsid : Clsids)
    {
        Name = nullptr;
        Inputs = nullptr;
        Outputs = nullptr;
        Attributes = nullptr;
        InputCount = OutputCount = 77;
        hr = MFTGetInfo(*Clsid, &Name, &Inputs, &InputCount, &Outputs, &OutputCount, &Attributes);
        PcReport("info", "%s 0x%08lX \"%ls\" in %u out %u", PcGuidName(*Clsid).c_str(), hr,
                 Name != nullptr ? Name : L"(null)", InputCount, OutputCount);
        if (SUCCEEDED(hr))
        {
            for (Index = 0; Index < InputCount; Index++)
            {
                sprintf_s(Key, "info.in.%u", Index);
                PcReport(Key, "%s %s", PcGuidName(Inputs[Index].guidMajorType).c_str(),
                         PcGuidName(Inputs[Index].guidSubtype).c_str());
            }
            for (Index = 0; Index < OutputCount; Index++)
            {
                sprintf_s(Key, "info.out.%u", Index);
                PcReport(Key, "%s %s", PcGuidName(Outputs[Index].guidMajorType).c_str(),
                         PcGuidName(Outputs[Index].guidSubtype).c_str());
            }
            PcReportAttributes("info.attributes", Attributes);
        }
        CoTaskMemFree(Name);
        CoTaskMemFree(Inputs);
        CoTaskMemFree(Outputs);
        if (Attributes != nullptr)
            Attributes->Release();
    }

    hr = MFTGetInfo(PcH264Decoder, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    PcReport("info_all_null", "0x%08lX", hr);
    Name = nullptr;
    hr = MFTGetInfo(PcH264Decoder, &Name, nullptr, nullptr, nullptr, nullptr, nullptr);
    PcReport("info_name_only", "0x%08lX \"%ls\"", hr, Name != nullptr ? Name : L"(null)");
    CoTaskMemFree(Name);
}

static
VOID
PcMftActivate(VOID)
{
    MFT_REGISTER_TYPE_INFO H264 = { MFMediaType_Video, MFVideoFormat_H264 };
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFTransform> Transform;
    ComPtr<IMFTransform> Again;
    ComPtr<IUnknown> Unknown;
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    HRESULT hr;

    hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, 0, &H264, nullptr, &Activates, &Count);
    if (FAILED(hr) || Count == 0)
    {
        PcReport("activate_enum", "0x%08lX %u", hr, Count);
        return;
    }
    Activate = Activates[0];
    for (Index = 0; Index < Count; Index++)
        Activates[Index]->Release();
    CoTaskMemFree(Activates);

    PcReport("qi_marshal", "0x%08lX", Activate->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("qi_agile", "0x%08lX", Activate->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();
    PcReport("qi_persist_stream", "0x%08lX", Activate->QueryInterface(IID_IPersistStream, &Unknown));
    Unknown.Reset();
    PcReport("qi_attributes", "0x%08lX", Activate->QueryInterface(IID_IMFAttributes, &Unknown));
    Unknown.Reset();

    hr = Activate->ActivateObject(IID_PPV_ARGS(&Transform));
    PcReport("activate", "0x%08lX %d", hr, Transform.Get() != nullptr);
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    PcReport("activate_again_same", "0x%08lX %d", hr, Again.Get() == Transform.Get());
    Again.Reset();
    hr = Activate->ActivateObject(IID_IMFMediaType, &Unknown);
    PcReport("activate_wrong_iid", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    PcReportAttributes("after_activate", Activate.Get());

    PcReport("detach", "0x%08lX", Activate->DetachObject());
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    PcReport("activate_after_detach_same", "0x%08lX %d", hr, Again.Get() == Transform.Get());
    Again.Reset();
    PcReport("shutdown", "0x%08lX", Activate->ShutdownObject());
    hr = Activate->ActivateObject(IID_PPV_ARGS(&Again));
    PcReport("activate_after_shutdown", "0x%08lX %d", hr, Again.Get() != nullptr);
    Again.Reset();
    PcReport("shutdown_twice", "0x%08lX", Activate->ShutdownObject());
    PcReport("detach_after_shutdown", "0x%08lX", Activate->DetachObject());
    Transform.Reset();

    /* MFCreateTransformActivate makes an empty activate */
    Activate.Reset();
    hr = MFCreateTransformActivate(&Activate);
    PcReport("create_activate", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportAttributes("create_activate_items", Activate.Get());
        hr = Activate->ActivateObject(IID_PPV_ARGS(&Transform));
        PcReport("create_activate_empty", "0x%08lX", hr);
        Activate->SetGUID(MFT_TRANSFORM_CLSID_Attribute, PcH264Decoder);
        hr = Activate->ActivateObject(IID_PPV_ARGS(&Transform));
        PcReport("create_activate_clsid", "0x%08lX %d", hr, Transform.Get() != nullptr);
        PcReportAttributes("create_activate_after", Activate.Get());
        PcReport("create_activate_marshal", "0x%08lX", Activate->QueryInterface(IID_IMarshal, &Unknown));
        Unknown.Reset();
        Activate->ShutdownObject();
    }
    PcReport("create_activate_null", "0x%08lX", MFCreateTransformActivate(nullptr));
}

/* A class factory standing in for a local transform; it never gets to create one */
class PcFakeFactory : public IClassFactory
{
public:
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppvObject = this;
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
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
        return InterlockedDecrement(&RefCount);
    }

    STDMETHODIMP
    CreateInstance(
        _In_opt_ IUnknown* Outer,
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        *ppvObject = nullptr;
        Created++;
        return E_ABORT;
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        return S_OK;
    }

    LONG RefCount = 1;
    LONG Created = 0;
};

/* The private iterator MFEnumLocalMFTRegistrations returns */
DECLARE_INTERFACE_IID_(IPcLocalMftIterator, IUnknown, "776d0037-0867-4147-accc-386129bddffc")
{
    STDMETHOD(MoveFirst)(THIS) PURE;
    STDMETHOD(MoveNext)(THIS) PURE;
    STDMETHOD(GetCurrentItem)(THIS_ MFT_REGISTRATION_INFO* Info, IClassFactory** Factory) PURE;
};

/* Undocumented exports, looked up in whichever copy is loaded */
static
FARPROC
PcMfplatExport(
    _In_z_ PCSTR Name)
{
    return GetProcAddress(GetModuleHandleW(L"mfplat.dll"), Name);
}

static
VOID
PcReportLocalRegistrations(
    _In_z_ PCSTR Key)
{
    typedef HRESULT (WINAPI *PFN_ENUM_LOCAL)(IUnknown**);
    PFN_ENUM_LOCAL EnumLocal = reinterpret_cast<PFN_ENUM_LOCAL>(PcMfplatExport("MFEnumLocalMFTRegistrations"));
    ComPtr<IUnknown> Unknown;
    ComPtr<IPcLocalMftIterator> Iterator;
    MFT_REGISTRATION_INFO Info;
    IClassFactory* Factory;
    char Name[96];
    UINT32 Index;
    HRESULT hr;

    if (EnumLocal == nullptr)
        return;
    hr = EnumLocal(&Unknown);
    PcReport(Key, "0x%08lX", hr);
    if (FAILED(hr) || FAILED(Unknown.As(&Iterator)))
        return;

    sprintf_s(Name, "%s.move_first", Key);
    hr = Iterator->MoveFirst();
    PcReport(Name, "0x%08lX", hr);
    for (Index = 0; SUCCEEDED(hr); Index++)
    {
        Factory = nullptr;
        hr = Iterator->GetCurrentItem(&Info, &Factory);
        sprintf_s(Name, "%s.%u", Key, Index);
        PcReport(Name, "0x%08lX %s %s flags %u \"%ls\" in %lu out %lu factory %d", hr, PcGuidName(Info.clsid).c_str(),
                 PcGuidName(Info.guidCategory).c_str(), Info.uiFlags, Info.pszName != nullptr ? Info.pszName : L"(null)",
                 Info.cInTypes, Info.cOutTypes, Factory != nullptr);
        CoTaskMemFree(const_cast<PWSTR>(Info.pszName));
        CoTaskMemFree(Info.pInTypes);
        CoTaskMemFree(Info.pOutTypes);
        if (Factory != nullptr)
            Factory->Release();
        hr = Iterator->MoveNext();
    }
    sprintf_s(Name, "%s.end", Key);
    PcReport(Name, "0x%08lX", hr);
    Factory = reinterpret_cast<IClassFactory*>(1);
    hr = Iterator->GetCurrentItem(&Info, &Factory);
    sprintf_s(Name, "%s.past_end", Key);
    PcReport(Name, "0x%08lX %d", hr, Factory == nullptr);
}

static
VOID
PcMftLocal(VOID)
{
    typedef VOID (WINAPI *PFN_CLEAR)(VOID);
    MFT_REGISTER_TYPE_INFO H264 = { MFMediaType_Video, MFVideoFormat_H264 };
    MFT_REGISTER_TYPE_INFO Nv12 = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO Any = { MFMediaType_Video, GUID_NULL };
    PFN_CLEAR ClearLocal = reinterpret_cast<PFN_CLEAR>(PcMfplatExport("MFClearLocalMFTs"));
    ComPtr<IMFTransform> Transform;
    PcFakeFactory Factory;
    PcFakeFactory Second;
    IMFActivate** Activates;
    UINT32 Count;
    UINT32 Index;
    UINT32 Local;
    CLSID Clsid;
    HRESULT hr;

    hr = MFTRegisterLocalByCLSID(PcFakeMft, MFT_CATEGORY_VIDEO_DECODER, L"Fake Local Decoder", MFT_ENUM_FLAG_SYNCMFT,
                                 1, &H264, 1, &Nv12);
    PcReport("register_local_clsid", "0x%08lX", hr);
    hr = MFTRegisterLocal(&Factory, MFT_CATEGORY_VIDEO_DECODER, L"Fake Factory Decoder", MFT_ENUM_FLAG_ASYNCMFT, 1,
                          &Any, 0, nullptr);
    PcReport("register_local_factory", "0x%08lX refs %ld", hr, Factory.RefCount);
    hr = MFTRegisterLocalByCLSID(PcFakeMft, MFT_CATEGORY_VIDEO_DECODER, L"Fake Local Decoder Again", 0, 1, &H264,
                                 1, &Nv12);
    PcReport("register_local_clsid_again", "0x%08lX", hr);
    hr = MFTRegisterLocalByCLSID(PcFakeMft2, MFT_CATEGORY_VIDEO_DECODER, L"No Types", MFT_ENUM_FLAG_FIELDOFUSE |
                                 MFT_ENUM_FLAG_SYNCMFT, 0, nullptr, 0, nullptr);
    PcReport("register_local_no_types", "0x%08lX", hr);
    hr = MFTRegisterLocal(&Second, MFT_CATEGORY_VIDEO_ENCODER, L"Fake Encoder", 0, 0, nullptr, 1, &H264);
    PcReport("register_local_encoder", "0x%08lX", hr);
    PcReport("register_local_no_name", "0x%08lX", MFTRegisterLocalByCLSID(PcFakeMft2, MFT_CATEGORY_VIDEO_DECODER,
                                                                           nullptr, 0, 0, nullptr, 0, nullptr));
    PcReport("register_local_null_clsid", "0x%08lX", MFTRegisterLocalByCLSID(GUID_NULL, MFT_CATEGORY_VIDEO_DECODER,
                                                                              L"x", 0, 0, nullptr, 0, nullptr));
    PcReport("register_local_factory_no_name", "0x%08lX", MFTRegisterLocal(&Second, MFT_CATEGORY_VIDEO_DECODER,
                                                                            nullptr, 0, 0, nullptr, 0, nullptr));
    PcReportLocalRegistrations("local_list");

    PcEnumEx("local_h264_default", MFT_CATEGORY_VIDEO_DECODER, 0, &H264, nullptr);
    PcEnumEx("local_h264_all", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &H264, nullptr);
    PcEnumEx("local_only", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SYNCMFT |
             MFT_ENUM_FLAG_ASYNCMFT, nullptr, nullptr);
    PcEnumEx("local_field_of_use", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SYNCMFT |
             MFT_ENUM_FLAG_FIELDOFUSE, &H264, nullptr);
    PcEnumEx("local_any_category", GUID_NULL, MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT,
             nullptr, &H264);
    PcEnumEx("local_sorted", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
             MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER | MFT_ENUM_FLAG_FIELDOFUSE, &H264, nullptr);
    PcEnumEx("local_encoder_sorted", MFT_CATEGORY_VIDEO_ENCODER, 0, nullptr, &H264);

    /* The factory's activate creates through the factory */
    Activates = nullptr;
    Count = 0;
    hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_ASYNCMFT, nullptr, nullptr,
                   &Activates, &Count);
    for (Index = 0; Index < Count; Index++)
    {
        Local = 0;
        Clsid = GUID_NULL;
        Activates[Index]->GetUINT32(MFT_PROCESS_LOCAL_Attribute, &Local);
        Activates[Index]->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid);
        if (Local != 0 && IsEqualGUID(Clsid, GUID_NULL))
        {
            hr = Activates[Index]->ActivateObject(IID_PPV_ARGS(&Transform));
            PcReport("local_factory_activate", "0x%08lX created %ld", hr, Factory.Created);
            hr = Activates[Index]->ActivateObject(IID_PPV_ARGS(&Transform));
            PcReport("local_factory_activate_again", "0x%08lX created %ld", hr, Factory.Created);
            PcReport("local_factory_shutdown", "0x%08lX", Activates[Index]->ShutdownObject());
            hr = Activates[Index]->ActivateObject(IID_PPV_ARGS(&Transform));
            PcReport("local_factory_activate_after_shutdown", "0x%08lX created %ld", hr, Factory.Created);
        }
        Activates[Index]->Release();
    }
    CoTaskMemFree(Activates);

    PcReport("unregister_local_clsid", "0x%08lX", MFTUnregisterLocalByCLSID(PcFakeMft));
    PcReport("unregister_local_clsid_again", "0x%08lX", MFTUnregisterLocalByCLSID(PcFakeMft));
    PcReport("unregister_local_null_clsid", "0x%08lX", MFTUnregisterLocalByCLSID(GUID_NULL));
    hr = MFTUnregisterLocal(&Factory);
    PcReport("unregister_local_factory", "0x%08lX refs %ld", hr, Factory.RefCount);
    PcReport("unregister_local_factory_again", "0x%08lX", MFTUnregisterLocal(&Factory));
    PcReportLocalRegistrations("local_list_after");

    /* A NULL factory first drops every registration */
    hr = MFTRegisterLocal(nullptr, MFT_CATEGORY_VIDEO_DECODER, L"Null", 0, 0, nullptr, 0, nullptr);
    PcReport("register_local_null", "0x%08lX refs %ld", hr, Second.RefCount);
    PcReportLocalRegistrations("local_list_null");
    PcEnumEx("local_null", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SYNCMFT, nullptr,
             nullptr);
    PcReport("unregister_local_null", "0x%08lX", MFTUnregisterLocal(nullptr));
    PcReportLocalRegistrations("local_list_empty");

    MFTRegisterLocalByCLSID(PcFakeMft, MFT_CATEGORY_VIDEO_DECODER, L"Fake", 0, 1, &H264, 0, nullptr);
    if (ClearLocal != nullptr)
        ClearLocal();
    PcReportLocalRegistrations("local_list_cleared");
    PcReport("local_factory_refs", "%ld %ld", Factory.RefCount, Second.RefCount);
}

/* An activate saved through IPersistStream and loaded into a new one */
static
VOID
PcMftPersist(VOID)
{
    ComPtr<IMFActivate> Activate;
    ComPtr<IMFActivate> Loaded;
    ComPtr<IPersistStream> Persist;
    ComPtr<IPersistStream> LoadedPersist;
    ComPtr<IStream> Stream;
    std::vector<BYTE> Bytes;
    LARGE_INTEGER Zero = {};
    ULARGE_INTEGER Size;
    STATSTG Stat;
    ULONG Done;
    CLSID Clsid;
    HRESULT hr;

    if (FAILED(MFCreateTransformActivate(&Activate)) || FAILED(Activate.As(&Persist)))
        return;

    Activate->SetGUID(MFT_TRANSFORM_CLSID_Attribute, PcH264Decoder);
    Activate->SetString(MFT_FRIENDLY_NAME_Attribute, L"Saved");
    Activate->SetUINT32(MF_TRANSFORM_FLAGS_Attribute, 1);
    hr = Persist->GetClassID(&Clsid);
    PcReport("persist_class", "0x%08lX %s", hr, PcGuidName(Clsid).c_str());
    PcReport("persist_dirty", "0x%08lX", Persist->IsDirty());
    PcReport("persist_size_max", "0x%08lX", Persist->GetSizeMax(&Size));
    PcReport("persist_save_null", "0x%08lX", Persist->Save(nullptr, TRUE));

    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = Persist->Save(Stream.Get(), TRUE);
    Stream->Stat(&Stat, STATFLAG_NONAME);
    Bytes.resize(static_cast<SIZE_T>(Stat.cbSize.QuadPart));
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    Stream->Read(Bytes.data(), static_cast<ULONG>(Bytes.size()), &Done);
    PcReport("persist_save", "0x%08lX %s", hr, PcHex(Bytes.data(), Done).c_str());

    if (FAILED(MFCreateTransformActivate(&Loaded)) || FAILED(Loaded.As(&LoadedPersist)))
        return;
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    PcReport("persist_load", "0x%08lX", LoadedPersist->Load(Stream.Get()));
    PcReport("persist_load_null", "0x%08lX", LoadedPersist->Load(nullptr));
    PcReportAttributes("persist_loaded", Loaded.Get());
}

static
VOID
PcMftMerit(VOID)
{
    ComPtr<IMFTransform> Transform;
    DWORD Merit;
    HRESULT hr;

    if (FAILED(CoCreateInstance(PcH264Decoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Transform))))
        return;

    Merit = 77;
    hr = MFGetMFTMerit(Transform.Get(), 0, nullptr, &Merit);
    PcReport("merit_no_verifier", "0x%08lX %u", hr, Merit);
    Merit = 77;
    hr = MFGetMFTMerit(Transform.Get(), 4, reinterpret_cast<const BYTE*>("abcd"), &Merit);
    PcReport("merit_verifier", "0x%08lX %u", hr, Merit);
}

/* Every value of a key under HKEY_CLASSES_ROOT, or why it did not open */
static
VOID
PcReportKey(
    _In_z_ PCSTR Name,
    _In_z_ PCWSTR Path)
{
    WCHAR Value[64];
    BYTE Data[1024];
    DWORD Index;
    DWORD NameLength;
    DWORD Size;
    DWORD Type;
    HKEY Key;
    LSTATUS Status;

    Status = RegOpenKeyExW(HKEY_CLASSES_ROOT, Path, 0, KEY_READ, &Key);
    PcReport(Name, "open %ld", Status);
    if (Status != ERROR_SUCCESS)
        return;

    for (Index = 0;; Index++)
    {
        NameLength = _countof(Value);
        Size = sizeof(Data);
        if (RegEnumValueW(Key, Index, Value, &NameLength, nullptr, &Type, Data, &Size) != ERROR_SUCCESS)
            break;
        PcReport(Name, "\"%ls\" type %lu %s", Value, Type, PcHex(Data, Size).c_str());
    }
    RegCloseKey(Key);
}

/* Registers machine wide, which takes elevation; what lands is dumped and removed again */
static
VOID
PcMftRegister(VOID)
{
    static const WCHAR Key[] = L"MediaFoundation\\Transforms\\7a3c1e52-9d04-4b6f-8e21-5c901d44a713";
    static const WCHAR CategoryKey[] = L"MediaFoundation\\Transforms\\Categories\\"
                                       L"d6c02d4b-6833-45b4-971a-05a4b04bab91\\7a3c1e52-9d04-4b6f-8e21-5c901d44a713";
    MFT_REGISTER_TYPE_INFO Inputs[] = { { MFMediaType_Video, MFVideoFormat_H264 },
                                        { MFMediaType_Video, MFVideoFormat_HEVC } };
    MFT_REGISTER_TYPE_INFO Output = { MFMediaType_Video, MFVideoFormat_NV12 };
    ComPtr<IMFAttributes> Attributes;
    HRESULT hr;

    MFCreateAttributes(&Attributes, 1);
    if (Attributes == nullptr)
        return;
    Attributes->SetUINT32(MFT_CODEC_MERIT_Attribute, 8);

    hr = MFTRegister(PcFakeMft, MFT_CATEGORY_VIDEO_DECODER, const_cast<LPWSTR>(L"Fake Registered Decoder"),
                     MFT_ENUM_FLAG_HARDWARE, 2, Inputs, 1, &Output, Attributes.Get());
    PcReport("register", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportKey("register.key", Key);
        PcReportKey("register.category", CategoryKey);
        PcEnumEx("registered", MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &Inputs[1], nullptr);
        PcReport("register_long_name", "0x%08lX", MFTRegister(PcFakeMft2, MFT_CATEGORY_VIDEO_EFFECT,
                 const_cast<LPWSTR>(L"A name longer than the eighty characters that MFTRegister takes for one name"),
                 0, 0, nullptr, 0, nullptr, nullptr));
        PcReportKey("register_long_name.key", L"MediaFoundation\\Transforms\\7a3c1e52-9d04-4b6f-8e21-5c901d44a714");
    }
    PcReport("unregister", "0x%08lX", MFTUnregister(PcFakeMft));
    if (SUCCEEDED(hr))
    {
        PcReportKey("unregister.key", Key);
        PcReportKey("unregister.category", CategoryKey);
    }
    PcReport("unregister_again", "0x%08lX", MFTUnregister(PcFakeMft));
}

VOID
PcRunMft(VOID)
{
    PcMftEnumerate();
    PcMftEnum2();
    PcMftEnumClsids();
    PcMftInfo();
    PcMftActivate();
    PcMftLocal();
    PcMftPersist();
    PcMftMerit();
    PcMftRegister();
}
