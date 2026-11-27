/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media Foundation platform behavior, printed as comparable facts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * mfplatcheck [-runtime system|reactx|<dir>] [suite ...]
 *
 * Suites: attributes, mediatypes, buffers, bytestreams, workqueues, mft, misc. Run once per runtime and diff.
 */

#include "mfplatcheck.hpp"

#include <delayimp.h>

BOOLEAN PcReactX;

static PCSTR PcSuiteName = "";
static HMODULE PcMfplat;
static HMODULE PcRtworkq;

struct PcSuite
{
    PCSTR Name;
    PC_SUITE* Run;
};

static const PcSuite PcSuites[] =
{
    { "attributes", PcRunAttributes },
    { "mediatypes", PcRunMediaTypes },
    { "buffers", PcRunBuffers },
    { "bytestreams", PcRunByteStreams },
    { "workqueues", PcRunWorkQueues },
    { "mft", PcRunMft },
    { "misc", PcRunMisc },
};

VOID
PcReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    printf("%s.%s = ", PcSuiteName, Key);
    va_start(Arguments, Format);
    vprintf(Format, Arguments);
    va_end(Arguments);
    printf("\n");
}

std::string
PcHex(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size)
{
    static const char Digits[] = "0123456789ABCDEF";
    const BYTE* Bytes = static_cast<const BYTE*>(Data);
    std::string Text;
    SIZE_T Index;

    for (Index = 0; Index < Size; Index++)
    {
        Text += Digits[Bytes[Index] >> 4];
        Text += Digits[Bytes[Index] & 15];
    }
    return Text;
}

#define PC_NAME(Guid) { &Guid, #Guid }

struct PcNamedGuid
{
    const GUID* Guid;
    PCSTR Name;
};

static const PcNamedGuid PcGuidNames[] =
{
    PC_NAME(MF_MT_MAJOR_TYPE),
    PC_NAME(MF_MT_SUBTYPE),
    PC_NAME(MF_MT_ALL_SAMPLES_INDEPENDENT),
    PC_NAME(MF_MT_FIXED_SIZE_SAMPLES),
    PC_NAME(MF_MT_COMPRESSED),
    PC_NAME(MF_MT_SAMPLE_SIZE),
    PC_NAME(MF_MT_WRAPPED_TYPE),
    PC_NAME(MF_MT_AUDIO_NUM_CHANNELS),
    PC_NAME(MF_MT_AUDIO_SAMPLES_PER_SECOND),
    PC_NAME(MF_MT_AUDIO_FLOAT_SAMPLES_PER_SECOND),
    PC_NAME(MF_MT_AUDIO_AVG_BYTES_PER_SECOND),
    PC_NAME(MF_MT_AUDIO_BLOCK_ALIGNMENT),
    PC_NAME(MF_MT_AUDIO_BITS_PER_SAMPLE),
    PC_NAME(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE),
    PC_NAME(MF_MT_AUDIO_SAMPLES_PER_BLOCK),
    PC_NAME(MF_MT_AUDIO_CHANNEL_MASK),
    PC_NAME(MF_MT_AUDIO_PREFER_WAVEFORMATEX),
    PC_NAME(MF_MT_AAC_PAYLOAD_TYPE),
    PC_NAME(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION),
    PC_NAME(MF_MT_FRAME_SIZE),
    PC_NAME(MF_MT_FRAME_RATE),
    PC_NAME(MF_MT_PIXEL_ASPECT_RATIO),
    PC_NAME(MF_MT_DRM_FLAGS),
    PC_NAME(MF_MT_PAD_CONTROL_FLAGS),
    PC_NAME(MF_MT_SOURCE_CONTENT_HINT),
    PC_NAME(MF_MT_VIDEO_CHROMA_SITING),
    PC_NAME(MF_MT_INTERLACE_MODE),
    PC_NAME(MF_MT_TRANSFER_FUNCTION),
    PC_NAME(MF_MT_VIDEO_PRIMARIES),
    PC_NAME(MF_MT_YUV_MATRIX),
    PC_NAME(MF_MT_VIDEO_LIGHTING),
    PC_NAME(MF_MT_VIDEO_NOMINAL_RANGE),
    PC_NAME(MF_MT_GEOMETRIC_APERTURE),
    PC_NAME(MF_MT_MINIMUM_DISPLAY_APERTURE),
    PC_NAME(MF_MT_PAN_SCAN_APERTURE),
    PC_NAME(MF_MT_PAN_SCAN_ENABLED),
    PC_NAME(MF_MT_AVG_BITRATE),
    PC_NAME(MF_MT_AVG_BIT_ERROR_RATE),
    PC_NAME(MF_MT_MAX_KEYFRAME_SPACING),
    PC_NAME(MF_MT_DEFAULT_STRIDE),
    PC_NAME(MF_MT_PALETTE),
    PC_NAME(MF_MT_USER_DATA),
    PC_NAME(MF_MT_MPEG_START_TIME_CODE),
    PC_NAME(MF_MT_MPEG2_PROFILE),
    PC_NAME(MF_MT_MPEG2_LEVEL),
    PC_NAME(MF_MT_MPEG2_FLAGS),
    PC_NAME(MF_MT_MPEG_SEQUENCE_HEADER),
    PC_NAME(MF_MT_ORIGINAL_4CC),
    PC_NAME(MF_MT_ORIGINAL_WAVE_FORMAT_TAG),
    PC_NAME(MF_MT_AM_FORMAT_TYPE),
    PC_NAME(MF_MT_VIDEO_ROTATION),
    PC_NAME(MF_MT_FRAME_RATE_RANGE_MIN),
    PC_NAME(MF_MT_FRAME_RATE_RANGE_MAX),
    PC_NAME(MF_MT_VIDEO_3D),
    PC_NAME(MFMediaType_Audio),
    PC_NAME(MFMediaType_Video),
    PC_NAME(MFMediaType_Protected),
    PC_NAME(MFMediaType_SAMI),
    PC_NAME(MFMediaType_Script),
    PC_NAME(MFMediaType_Image),
    PC_NAME(MFMediaType_HTML),
    PC_NAME(MFMediaType_Binary),
    PC_NAME(MFMediaType_FileTransfer),
    PC_NAME(MFMediaType_Stream),
    PC_NAME(MFMediaType_Default),
    PC_NAME(MFAudioFormat_PCM),
    PC_NAME(MFAudioFormat_Float),
    PC_NAME(MFAudioFormat_AAC),
    PC_NAME(MFAudioFormat_MP3),
    PC_NAME(MFAudioFormat_WMAudioV8),
    PC_NAME(MFAudioFormat_Dolby_AC3),
    PC_NAME(MFVideoFormat_NV12),
    PC_NAME(MFVideoFormat_YUY2),
    PC_NAME(MFVideoFormat_YV12),
    PC_NAME(MFVideoFormat_I420),
    PC_NAME(MFVideoFormat_IYUV),
    PC_NAME(MFVideoFormat_UYVY),
    PC_NAME(MFVideoFormat_AYUV),
    PC_NAME(MFVideoFormat_P010),
    PC_NAME(MFVideoFormat_P016),
    PC_NAME(MFVideoFormat_RGB32),
    PC_NAME(MFVideoFormat_ARGB32),
    PC_NAME(MFVideoFormat_RGB24),
    PC_NAME(MFVideoFormat_RGB565),
    PC_NAME(MFVideoFormat_RGB555),
    PC_NAME(MFVideoFormat_RGB8),
    PC_NAME(MFVideoFormat_H264),
    PC_NAME(MFVideoFormat_HEVC),
    PC_NAME(MFVideoFormat_AV1),
    PC_NAME(MFVideoFormat_VP90),
    PC_NAME(MFVideoFormat_MPEG2),
    PC_NAME(MFVideoFormat_MP4V),
    PC_NAME(MFVideoFormat_WMV3),
    PC_NAME(MFVideoFormat_MJPG),
    PC_NAME(MFT_CATEGORY_VIDEO_DECODER),
    PC_NAME(MFT_CATEGORY_VIDEO_ENCODER),
    PC_NAME(MFT_CATEGORY_VIDEO_PROCESSOR),
    PC_NAME(MFT_CATEGORY_VIDEO_EFFECT),
    PC_NAME(MFT_CATEGORY_AUDIO_DECODER),
    PC_NAME(MFT_CATEGORY_AUDIO_ENCODER),
    PC_NAME(MFT_CATEGORY_AUDIO_EFFECT),
    PC_NAME(MFT_CATEGORY_MULTIPLEXER),
    PC_NAME(MFT_CATEGORY_DEMULTIPLEXER),
    PC_NAME(MFT_CATEGORY_OTHER),
    PC_NAME(MFT_FRIENDLY_NAME_Attribute),
    PC_NAME(MFT_TRANSFORM_CLSID_Attribute),
    PC_NAME(MFT_INPUT_TYPES_Attributes),
    PC_NAME(MFT_OUTPUT_TYPES_Attributes),
    PC_NAME(MFT_ENUM_HARDWARE_URL_Attribute),
    PC_NAME(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute),
    PC_NAME(MFT_CONNECTED_STREAM_ATTRIBUTE),
    PC_NAME(MFT_CONNECTED_TO_HW_STREAM),
    PC_NAME(MF_TRANSFORM_FLAGS_Attribute),
    PC_NAME(MF_TRANSFORM_CATEGORY_Attribute),
    PC_NAME(MFT_CODEC_MERIT_Attribute),
    PC_NAME(MFT_ENUM_TRANSCODE_ONLY_ATTRIBUTE),
    PC_NAME(MF_TRANSFORM_ASYNC),
    PC_NAME(MF_SA_D3D11_AWARE),
    PC_NAME(MF_SA_D3D_AWARE),
    PC_NAME(MFT_PREFERRED_OUTPUTTYPE_Attribute),
    PC_NAME(MFT_PROCESS_LOCAL_Attribute),
    PC_NAME(MFT_ENUM_ADAPTER_LUID),
    PC_NAME(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE),
    PC_NAME(MF_PD_DURATION),
    PC_NAME(MF_PD_TOTAL_FILE_SIZE),
    PC_NAME(MF_PD_MIME_TYPE),
    PC_NAME(MF_SD_LANGUAGE),
    PC_NAME(MF_SD_PROTECTED),
    PC_NAME(MF_BYTESTREAM_ORIGIN_NAME),
    PC_NAME(MF_BYTESTREAM_CONTENT_TYPE),
    PC_NAME(MF_BYTESTREAM_DURATION),
    PC_NAME(MF_BYTESTREAM_LAST_MODIFIED_TIME),
    PC_NAME(MF_BYTESTREAM_IFO_FILE_URI),
    PC_NAME(MF_BYTESTREAM_DLNA_PROFILE_ID),
    PC_NAME(MF_BYTESTREAM_EFFECTIVE_URL),
    PC_NAME(MFSampleExtension_CleanPoint),
    PC_NAME(MFSampleExtension_Discontinuity),
    PC_NAME(MFSampleExtension_Token),
    PC_NAME(MFSampleExtension_Interlaced),
    PC_NAME(MFSampleExtension_BottomFieldFirst),
    PC_NAME(MFSampleExtension_RepeatFirstField),
    PC_NAME(MFSampleExtension_SingleField),
    PC_NAME(MFSampleExtension_DecodeTimestamp),
    PC_NAME(MF_SA_BUFFERS_PER_SAMPLE),
    PC_NAME(MF_SA_D3D11_BINDFLAGS),
    PC_NAME(MF_SA_D3D11_USAGE),
    PC_NAME(MF_SA_D3D11_SHARED),
    PC_NAME(MF_SA_D3D11_SHARED_WITHOUT_MUTEX),
    PC_NAME(MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT),
    PC_NAME(MF_SA_REQUIRED_SAMPLE_COUNT),
    PC_NAME(MF_EVENT_SOURCE_ACTUAL_START),
    PC_NAME(MF_EVENT_PRESENTATION_TIME_OFFSET),
    PC_NAME(MF_EVENT_TOPOLOGY_STATUS),
};

std::string
PcGuidName(
    _In_ REFGUID Guid)
{
    WCHAR Text[64];
    char Narrow[64];

    for (const PcNamedGuid& Each : PcGuidNames)
    {
        if (IsEqualGUID(*Each.Guid, Guid))
            return Each.Name;
    }

    StringFromGUID2(Guid, Text, _countof(Text));
    WideCharToMultiByte(CP_UTF8, 0, Text, -1, Narrow, sizeof(Narrow), nullptr, nullptr);
    return Narrow;
}

std::string
PcValueText(
    _In_ const PROPVARIANT* Value)
{
    char Text[160];
    std::string Result;

    switch (Value->vt)
    {
        case VT_EMPTY:
            return "empty";
        case VT_UI4:
            sprintf_s(Text, "u32 %lu (0x%lX)", Value->ulVal, Value->ulVal);
            return Text;
        case VT_UI8:
            sprintf_s(Text, "u64 %llu (%lu:%lu)", Value->uhVal.QuadPart, Value->uhVal.HighPart, Value->uhVal.LowPart);
            return Text;
        case VT_R8:
            sprintf_s(Text, "double %.17g", Value->dblVal);
            return Text;
        case VT_CLSID:
            return "guid " + (Value->puuid != nullptr ? PcGuidName(*Value->puuid) : std::string("(null)"));
        case VT_LPWSTR:
            if (Value->pwszVal == nullptr)
                return "string (null)";
            WideCharToMultiByte(CP_UTF8, 0, Value->pwszVal, -1, Text, sizeof(Text), nullptr, nullptr);
            return std::string("string \"") + Text + "\"";
        case VT_VECTOR | VT_UI1:
            sprintf_s(Text, "blob %lu ", Value->caub.cElems);
            Result = Text;
            return Result + PcHex(Value->caub.pElems, Value->caub.cElems > 64 ? 64 : Value->caub.cElems);
        case VT_UNKNOWN:
            return Value->punkVal != nullptr ? "unknown" : "unknown (null)";
        default:
            sprintf_s(Text, "vt %u", Value->vt);
            return Text;
    }
}

VOID
PcReportAttributes(
    _In_z_ PCSTR Key,
    _In_opt_ IMFAttributes* Attributes)
{
    PROPVARIANT Value;
    UINT32 Count = 0;
    UINT32 Index;
    GUID Item;
    char Name[160];
    HRESULT hr;

    if (Attributes == nullptr)
    {
        PcReport(Key, "(null)");
        return;
    }

    hr = Attributes->GetCount(&Count);
    PcReport(Key, "0x%08lX count %u", hr, Count);
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        hr = Attributes->GetItemByIndex(Index, &Item, &Value);
        sprintf_s(Name, "%s[%u]", Key, Index);
        if (FAILED(hr))
            PcReport(Name, "0x%08lX", hr);
        else
            PcReport(Name, "%s %s", PcGuidName(Item).c_str(), PcValueText(&Value).c_str());
        PropVariantClear(&Value);
    }
}

/* Hands the delay load helper the copy picked on the command line */
static
FARPROC
WINAPI
PcDelayHook(
    _In_ unsigned Notify,
    _In_ PDelayLoadInfo Info)
{
    if (Notify != dliNotePreLoadLibrary)
        return nullptr;
    if (_stricmp(Info->szDll, "mfplat.dll") == 0)
        return reinterpret_cast<FARPROC>(PcMfplat);
    if (_stricmp(Info->szDll, "rtworkq.dll") == 0)
        return reinterpret_cast<FARPROC>(PcRtworkq);
    return nullptr;
}

EXTERN_C const PfnDliHook __pfnDliNotifyHook2 = PcDelayHook;

/* System32 for "system", the ReactX build next to this exe for "reactx", else a directory */
static
std::wstring
PcRuntimeDirectory(
    _In_z_ PCWSTR Runtime)
{
    WCHAR Module[MAX_PATH];
    PWSTR Slash;

    if (_wcsicmp(Runtime, L"system") == 0)
    {
        GetSystemDirectoryW(Module, _countof(Module));
        return std::wstring(Module) + L"\\";
    }

    if (_wcsicmp(Runtime, L"reactx") == 0)
    {
        GetModuleFileNameW(NULL, Module, _countof(Module));
        Slash = wcsrchr(Module, L'\\');
        if (Slash != nullptr)
            *(Slash + 1) = L'\0';
        return std::wstring(Module) + L"reactx\\";
    }

    return std::wstring(Runtime) + L"\\";
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    std::vector<std::string> Wanted;
    PCWSTR Runtime = L"system";
    std::wstring Directory;
    int Index;
    char Name[128];

    setvbuf(stdout, nullptr, _IONBF, 0);

    for (Index = 1; Index < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-runtime") == 0 && Index + 1 < argc)
        {
            Runtime = argv[++Index];
            continue;
        }

        WideCharToMultiByte(CP_UTF8, 0, argv[Index], -1, Name, sizeof(Name), nullptr, nullptr);
        Wanted.push_back(Name);
    }

    /* rtworkq goes first so the forwarders of mfplat land in the same copy */
    Directory = PcRuntimeDirectory(Runtime);
    PcReactX = _wcsicmp(Runtime, L"system") != 0;
    PcRtworkq = LoadLibraryExW((Directory + L"rtworkq.dll").c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    PcMfplat = LoadLibraryExW((Directory + L"mfplat.dll").c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (PcRtworkq == NULL || PcMfplat == NULL)
    {
        fprintf(stderr, "error: cannot load mfplat.dll or rtworkq.dll from %ls\n", Directory.c_str());
        return 1;
    }

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    for (const PcSuite& Suite : PcSuites)
    {
        BOOLEAN IsWanted = Wanted.empty();

        for (const std::string& Each : Wanted)
            IsWanted = IsWanted || Each == Suite.Name;
        if (!IsWanted)
            continue;

        PcSuiteName = Suite.Name;
        Suite.Run();
    }

    /* Which copies really ran, kept out of the compared output */
    for (PCWSTR Each : { L"mfplat.dll", L"rtworkq.dll" })
    {
        WCHAR Path[MAX_PATH] = L"(not loaded)";
        HMODULE Loaded = GetModuleHandleW(Each);

        if (Loaded != NULL)
            GetModuleFileNameW(Loaded, Path, _countof(Path));
        fwprintf(stderr, L"%s: %s\n", Each, Path);
    }

    CoUninitialize();
    return 0;
}
