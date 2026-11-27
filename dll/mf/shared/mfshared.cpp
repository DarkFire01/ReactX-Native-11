/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Class creation across the ReactX Media Foundation modules
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfshared.hpp"

#include <initguid.h>

DEFINE_GUID(CLSID_RxMfFileSchemeHandler, 0x477ec299, 0x1421, 0x4bdd, 0x97, 0x1f, 0x7c, 0xcb, 0x93, 0x3f, 0x21, 0xad);
DEFINE_GUID(CLSID_RxMfVideoRendererActivate, 0xd23e6477, 0xb104, 0x4707, 0x81, 0xcb, 0xe1, 0xca, 0x19, 0xa0, 0x70, 0x16);
DEFINE_GUID(CLSID_RxMfMpeg4ByteStreamHandler, 0x271c3902, 0x6095, 0x4c45, 0xa2, 0x2f, 0x20, 0x09, 0x18, 0x16, 0xee, 0x9e);
DEFINE_GUID(CLSID_RxMfMpeg4SinkFactory, 0xa22c4fc7, 0x6e91, 0x4e1d, 0x89, 0xe9, 0x53, 0xb2, 0x66, 0x7b, 0x72, 0xba);
DEFINE_GUID(CLSID_RxMfFragmentedMpeg4SinkFactory, 0x60f9f51e, 0x4613, 0x4b35, 0xae, 0x88, 0x33, 0x25, 0x42, 0xb5, 0x67, 0xb8);
DEFINE_GUID(CLSID_RxMf3gpSinkFactory, 0x11275a82, 0x5e5a, 0x47fd, 0xa0, 0x1c, 0x36, 0x83, 0xc1, 0x2f, 0xb1, 0x96);
DEFINE_GUID(CLSID_RxMfMp3ByteStreamHandler, 0xa82e50ba, 0x8e92, 0x41eb, 0x9d, 0xf2, 0x43, 0x3f, 0x50, 0xec, 0x29, 0x93);
DEFINE_GUID(CLSID_RxMfMp3SinkFactory, 0xe54cdfaf, 0x2381, 0x4cad, 0xab, 0x99, 0xf3, 0x85, 0x17, 0x12, 0x7d, 0x5c);
DEFINE_GUID(CLSID_RxMfWavByteStreamHandler, 0x42c9b9f5, 0x16fc, 0x47ef, 0xaf, 0x22, 0xda, 0x05, 0xf7, 0xc8, 0x42, 0xe3);
DEFINE_GUID(CLSID_RxMfWaveSinkFactory, 0x36f99745, 0x23c9, 0x4c9c, 0x8d, 0xd5, 0xcc, 0x31, 0xce, 0x96, 0x43, 0x90);
DEFINE_GUID(CLSID_RxMfAdtsByteStreamHandler, 0x926f41f7, 0x003e, 0x4382, 0x9e, 0x84, 0x9e, 0x95, 0x3b, 0xe1, 0x05, 0x62);
DEFINE_GUID(CLSID_RxMfAdtsSinkFactory, 0xd7ca55ab, 0x5022, 0x4db3, 0xa5, 0x99, 0xab, 0xaf, 0xa3, 0x58, 0xe6, 0xf3);
DEFINE_GUID(CLSID_RxMfAviSinkFactory, 0xaf4b1274, 0xb78a, 0x4979, 0xae, 0xf5, 0x20, 0xe7, 0x8f, 0xee, 0x10, 0x2e);
DEFINE_GUID(CLSID_RxMfMkvByteStreamHandler, 0x1f9a2c18, 0xd89e, 0x463e, 0xb4, 0xf4, 0xbb, 0x90, 0x15, 0x2a, 0xcc, 0x64);

struct RxMfClassHome
{
    const CLSID* Clsid;
    PCWSTR Module;
};

static const RxMfClassHome RxMfClassHomes[] =
{
    { &CLSID_RxMfFileSchemeHandler, L"mf.dll" },
    { &CLSID_RxMfVideoRendererActivate, L"mf.dll" },
    { &CLSID_MFReadWriteClassFactory, L"mfreadwrite.dll" },
    { &CLSID_RxMfMpeg4ByteStreamHandler, L"mfsrcsnk.dll" },
    { &CLSID_RxMfMpeg4SinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfFragmentedMpeg4SinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMf3gpSinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfMp3ByteStreamHandler, L"mfsrcsnk.dll" },
    { &CLSID_RxMfMp3SinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfWavByteStreamHandler, L"mfsrcsnk.dll" },
    { &CLSID_RxMfWaveSinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfAdtsByteStreamHandler, L"mfsrcsnk.dll" },
    { &CLSID_RxMfAdtsSinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfAviSinkFactory, L"mfsrcsnk.dll" },
    { &CLSID_RxMfMkvByteStreamHandler, L"mfsrcsnk.dll" },
};

_Ret_maybenull_
HMODULE
RxMfLoadSibling(
    _In_z_ PCWSTR ModuleName)
{
    WCHAR Path[MAX_PATH];
    HMODULE Self = NULL;
    HMODULE Module;
    PWSTR Slash;

    Module = GetModuleHandleW(ModuleName);
    if (Module != NULL)
        return Module;

    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&RxMfLoadSibling), &Self) ||
        GetModuleFileNameW(Self, Path, _countof(Path)) == 0 || (Slash = wcsrchr(Path, L'\\')) == nullptr ||
        wcscpy_s(Slash + 1, _countof(Path) - (Slash + 1 - Path), ModuleName) != 0)
    {
        return NULL;
    }

    if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
        return NULL;

    Module = LoadLibraryExW(Path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (Module == NULL)
        RX_TRACE(L"%s did not load (%lu)", ModuleName, GetLastError());
    return Module;
}

HRESULT
RxMfCreateInstance(
    _In_ REFCLSID Clsid,
    _In_opt_ IUnknown* Outer,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RxComPtr<IClassFactory> Factory;
    LPFNGETCLASSOBJECT GetClassObject;
    HMODULE Module;
    HRESULT hr;
    SIZE_T Index;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    for (Index = 0; Index < _countof(RxMfClassHomes); Index++)
    {
        if (!IsEqualCLSID(*RxMfClassHomes[Index].Clsid, Clsid))
            continue;

        Module = RxMfLoadSibling(RxMfClassHomes[Index].Module);
        if (Module == NULL)
            break;
        GetClassObject = reinterpret_cast<LPFNGETCLASSOBJECT>(GetProcAddress(Module, "DllGetClassObject"));
        if (GetClassObject == nullptr)
            break;

        /* A Windows copy of the module may not serve the class; COM finds its real home then */
        hr = GetClassObject(Clsid, __uuidof(IClassFactory), Factory.PutVoid());
        if (FAILED(hr))
            break;
        return Factory->CreateInstance(Outer, Riid, Object);
    }

    return CoCreateInstance(Clsid, Outer, CLSCTX_INPROC_SERVER, Riid, Object);
}

struct RxMfNamedGuid
{
    const GUID* Guid;
    PCWSTR Name;
};

static const RxMfNamedGuid RxMfGuidNames[] =
{
    { &MFMediaType_Video, L"Video" },
    { &MFMediaType_Audio, L"Audio" },
    { &MFMediaType_Stream, L"Stream" },
    { &MFMediaType_SAMI, L"SAMI" },
    { &MFMediaType_Script, L"Script" },
    { &MFVideoFormat_H264, L"H264" },
    { &MFVideoFormat_H264_ES, L"H264_ES" },
    { &MFVideoFormat_HEVC, L"HEVC" },
    { &MFVideoFormat_HEVC_ES, L"HEVC_ES" },
    { &MFVideoFormat_AV1, L"AV1" },
    { &MFVideoFormat_VP90, L"VP90" },
    { &MFVideoFormat_VP80, L"VP80" },
    { &MFVideoFormat_MP4V, L"MP4V" },
    { &MFVideoFormat_MJPG, L"MJPG" },
    { &MFVideoFormat_NV12, L"NV12" },
    { &MFVideoFormat_YUY2, L"YUY2" },
    { &MFVideoFormat_IYUV, L"IYUV" },
    { &MFVideoFormat_I420, L"I420" },
    { &MFVideoFormat_YV12, L"YV12" },
    { &MFVideoFormat_P010, L"P010" },
    { &MFVideoFormat_RGB32, L"RGB32" },
    { &MFVideoFormat_ARGB32, L"ARGB32" },
    { &MFVideoFormat_RGB24, L"RGB24" },
    { &MFVideoFormat_RGB565, L"RGB565" },
    { &MFAudioFormat_PCM, L"PCM" },
    { &MFAudioFormat_Float, L"Float" },
    { &MFAudioFormat_AAC, L"AAC" },
    { &MFAudioFormat_MP3, L"MP3" },
    { &MFAudioFormat_MPEG, L"MPEG" },
    { &MFAudioFormat_Dolby_AC3, L"AC3" },
    { &MFAudioFormat_Dolby_DDPlus, L"EAC3" },
    { &MFAudioFormat_ALAC, L"ALAC" },
    { &MFAudioFormat_FLAC, L"FLAC" },
    { &MFAudioFormat_Opus, L"Opus" },
    { &MFAudioFormat_WMAudioV8, L"WMAudioV8" },
};

_Ret_maybenull_z_
PCWSTR
RxMfGuidName(
    _In_ REFGUID Guid)
{
    SIZE_T Index;

    for (Index = 0; Index < _countof(RxMfGuidNames); Index++)
    {
        if (IsEqualGUID(*RxMfGuidNames[Index].Guid, Guid))
            return RxMfGuidNames[Index].Name;
    }

    return nullptr;
}
