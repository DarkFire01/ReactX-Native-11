/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Class objects and the freshly created state of every transform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mftcheck.hpp"

#include <wmcodecdsp.h>

/* Classes the system modules serve that the SDK headers do not name */
static const CLSID McClsidMpegVideoDecoder = { 0x2d709e52, 0x123f, 0x49b5, { 0x9c, 0xbc, 0x9a, 0xf5, 0xcd, 0xe2, 0x8f, 0xb9 } };
static const CLSID McClsidH264Remux = { 0x05a47ebb, 0x8bf0, 0x4cbf, { 0xad, 0x2f, 0x3b, 0x71, 0xd7, 0x58, 0x66, 0xf5 } };
static const CLSID McClsidMpegAudioDecoder = { 0x70707b39, 0xb2ca, 0x4015, { 0xab, 0xea, 0xf8, 0x44, 0x7d, 0x22, 0xd8, 0x8b } };
static const CLSID McClsidAacRemux = { 0xbba922ed, 0x0ab7, 0x40a7, { 0x9e, 0x69, 0x49, 0x59, 0x84, 0x86, 0x6a, 0x23 } };
static const CLSID McClsidFrameStitcher = { 0x7b82d688, 0x3b9e, 0x4090, { 0x8e, 0xcd, 0xfc, 0x84, 0xe4, 0x54, 0xc9, 0x23 } };
static const CLSID McClsidHistogram = { 0xbecab11e, 0x6629, 0x4237, { 0xa9, 0xa4, 0x56, 0x84, 0x57, 0x93, 0x92, 0xa2 } };
static const CLSID McClsidBogus = { 0x12345678, 0x1234, 0x1234, { 0x12, 0x34, 0x12, 0x34, 0x12, 0x34, 0x12, 0x34 } };

struct McClass
{
    PCSTR Name;
    PCWSTR Dll;
    const CLSID* Clsid;
};

static const McClass McClasses[] =
{
    { "h264dec", L"msmpeg2vdec.dll", &CLSID_MSH264DecoderMFT },
    { "mpegvdec", L"msmpeg2vdec.dll", &McClsidMpegVideoDecoder },
    { "h264remux", L"msmpeg2vdec.dll", &McClsidH264Remux },
    { "vproc", L"msvproc.dll", &CLSID_VideoProcessorMFT },
    { "framestitcher", L"msvproc.dll", &McClsidFrameStitcher },
    { "histogram", L"msvproc.dll", &McClsidHistogram },
    { "h264enc", L"mfh264enc.dll", &CLSID_CMSH264EncoderMFT },
    { "aacdec", L"msauddecmft.dll", &CLSID_MSAACDecMFT },
    { "mpadec", L"msauddecmft.dll", &McClsidMpegAudioDecoder },
    { "aacremux", L"msauddecmft.dll", &McClsidAacRemux },
};

static
VOID
McProbeModule(
    _In_z_ PCWSTR Dll)
{
    typedef HRESULT (STDAPICALLTYPE* PFN_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);
    typedef HRESULT (STDAPICALLTYPE* PFN_CAN_UNLOAD)(VOID);
    PFN_GET_CLASS_OBJECT GetClassObject;
    PFN_CAN_UNLOAD CanUnload;
    ComPtr<IClassFactory> Factory;
    ComPtr<IUnknown> Unknown;
    std::wstring Path;
    HMODULE Module;
    CHAR Name[96];
    CHAR Narrow[64];
    WCHAR System[MAX_PATH];
    HRESULT hr;

    WideCharToMultiByte(CP_UTF8, 0, Dll, -1, Narrow, sizeof(Narrow), nullptr, nullptr);
    if (McConfig.Mft == McRuntime::System)
    {
        GetSystemDirectoryW(System, MAX_PATH);
        Path = std::wstring(System) + L"\\" + Dll;
    }
    else
    {
        Path = McConfig.ExeFolder + L"reactx\\" + Dll;
    }

    Module = LoadLibraryExW(Path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    sprintf_s(Name, "module.%s", Narrow);
    McReport(Name, "%s", Module != nullptr ? "loaded" : "missing");
    if (Module == nullptr)
        return;

    for (PCSTR Export : { "DllGetClassObject", "DllCanUnloadNow", "DllRegisterServer", "DllUnregisterServer",
                          "DllGetActivationFactory", "GetH264DecoderFunctionTable" })
    {
        sprintf_s(Name, "module.%s.export.%s", Narrow, Export);
        McReport(Name, "%s", GetProcAddress(Module, Export) != nullptr ? "yes" : "no");
    }

    GetClassObject = reinterpret_cast<PFN_GET_CLASS_OBJECT>(GetProcAddress(Module, "DllGetClassObject"));
    CanUnload = reinterpret_cast<PFN_CAN_UNLOAD>(GetProcAddress(Module, "DllCanUnloadNow"));
    if (GetClassObject == nullptr)
        return;

    hr = GetClassObject(McClsidBogus, IID_PPV_ARGS(&Factory));
    sprintf_s(Name, "module.%s.bogus_class", Narrow);
    McReport(Name, "%s", McHr(hr).c_str());

    if (CanUnload != nullptr)
    {
        sprintf_s(Name, "module.%s.can_unload", Narrow);
        McReport(Name, "%s", McHr(CanUnload()).c_str());
    }
}

static
VOID
McProbeClass(
    _In_ const McClass& Class)
{
    typedef HRESULT (STDAPICALLTYPE* PFN_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);
    ComPtr<IClassFactory> Factory;
    ComPtr<IMFTransform> Transform;
    ComPtr<IUnknown> Unknown;
    ComPtr<IUnknown> Outer;
    CHAR Name[96];
    HRESULT hr;

    hr = McCreateObject(Class.Dll, *Class.Clsid, IID_PPV_ARGS(&Unknown));
    sprintf_s(Name, "%s.create", Class.Name);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return;

    hr = Unknown.As(&Transform);
    sprintf_s(Name, "%s.transform", Class.Name);
    McReport(Name, "%s", McHr(hr).c_str());
    if (FAILED(hr))
        return;

    McProbeTransform(Class.Name, Transform.Get());
}

ULONG
McRunProbeSuite(VOID)
{
    for (PCWSTR Dll : { L"msmpeg2vdec.dll", L"msvproc.dll", L"mfh264enc.dll", L"msauddecmft.dll" })
        McProbeModule(Dll);

    for (const McClass& Class : McClasses)
        McProbeClass(Class);

    return 0;
}
