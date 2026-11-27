/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     msmpeg2vdec.dll class objects, registration and exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

const WCHAR RxTraceModule[] = L"msmpeg2vdec";

static HMODULE MvdModule;
static LONG MvdServerLocks;

/* Every live object and LockServer call keeps the module loaded */
LONG MvdObjectCount;

typedef
HRESULT
MVD_CREATE_INSTANCE(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

struct MVD_CLASS
{
    const CLSID* Clsid;
    PCWSTR Name;
    MVD_CREATE_INSTANCE* Create;
};

/* The MPEG-2 decoder is unlicensed on this edition of Windows, and ReactX has none either */
static
HRESULT
MvdCreateMpegVideoDecoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    *Object = nullptr;
    return MvdMpeg2NotLicensed;
}

static const MVD_CLASS MvdClasses[] =
{
    { &CLSID_MSH264DecoderMFT, L"Microsoft H264 Video Decoder MFT", MvdCreateH264Decoder },
    { &MvdClsidMpegVideoDecoder, L"Microsoft MPEG Video Decoder MFT", MvdCreateMpegVideoDecoder },
    { &MvdClsidH264Remux, L"Microsoft H264 Video Remux (MPEG2TSToMP4) MFT", MvdCreateH264Remux },
};

class MvdClassFactory final : public IClassFactory
{
public:
    explicit MvdClassFactory(
        _In_ const MVD_CLASS* Class)
        : Class(Class)
    {
        InterlockedIncrement(&MvdObjectCount);
    }

    ~MvdClassFactory()
    {
        InterlockedDecrement(&MvdObjectCount);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        if (Riid != __uuidof(IUnknown) && Riid != __uuidof(IClassFactory))
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        *Object = static_cast<IClassFactory*>(this);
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
    CreateInstance(
        _In_opt_ IUnknown* Outer,
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        *Object = nullptr;
        if (Outer != nullptr)
            return CLASS_E_NOAGGREGATION;

        return Class->Create(Riid, Object);
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            InterlockedIncrement(&MvdServerLocks);
        else
            InterlockedDecrement(&MvdServerLocks);
        return S_OK;
    }

private:
    const MVD_CLASS* Class;
    LONG RefCount = 1;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    MvdClassFactory* Factory;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    for (const MVD_CLASS& Class : MvdClasses)
    {
        if (*Class.Clsid != Clsid)
            continue;

        Factory = new (std::nothrow) MvdClassFactory(&Class);
        if (Factory == nullptr)
            return E_OUTOFMEMORY;

        hr = Factory->QueryInterface(Riid, Object);
        Factory->Release();
        return hr;
    }

    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return (MvdObjectCount == 0 && MvdServerLocks == 0) ? S_OK : S_FALSE;
}

/* The types and categories Windows registers the decoders with */
static const MFT_REGISTER_TYPE_INFO MvdH264Inputs[] =
{
    { MFMediaType_Video, MFVideoFormat_H264 },
    { MFMediaType_Video, MFVideoFormat_H264_ES },
};

static const MFT_REGISTER_TYPE_INFO MvdH264Outputs[] =
{
    { MFMediaType_Video, MFVideoFormat_NV12 },
    { MFMediaType_Video, MFVideoFormat_YV12 },
    { MFMediaType_Video, MFVideoFormat_IYUV },
    { MFMediaType_Video, MFVideoFormat_I420 },
    { MFMediaType_Video, MFVideoFormat_YUY2 },
};

static const MFT_REGISTER_TYPE_INFO MvdRemuxInputs[] =
{
    { MFMediaType_Video, MFVideoFormat_H264_ES },
};

static const MFT_REGISTER_TYPE_INFO MvdRemuxOutputs[] =
{
    { MFMediaType_Video, MFVideoFormat_H264 },
};

static
HRESULT
MvdRegisterClass(
    _In_ REFCLSID Clsid,
    _In_z_ PCWSTR Name,
    _In_z_ PCWSTR Path)
{
    WCHAR Key[96];
    WCHAR Text[40];
    LSTATUS Status;

    StringFromGUID2(Clsid, Text, _countof(Text));
    swprintf_s(Key, L"CLSID\\%s", Text);
    Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, Name, (DWORD)((wcslen(Name) + 1) * sizeof(WCHAR)));
    if (Status == ERROR_SUCCESS)
    {
        wcscat_s(Key, L"\\InprocServer32");
        Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, Path, (DWORD)((wcslen(Path) + 1) * sizeof(WCHAR)));
    }
    if (Status == ERROR_SUCCESS)
        Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, L"ThreadingModel", REG_SZ, L"Both", sizeof(L"Both"));

    return HRESULT_FROM_WIN32(Status);
}

static
VOID
MvdUnregisterClass(
    _In_ REFCLSID Clsid)
{
    WCHAR Key[96];
    WCHAR Text[40];

    StringFromGUID2(Clsid, Text, _countof(Text));
    swprintf_s(Key, L"CLSID\\%s", Text);
    RegDeleteTreeW(HKEY_CLASSES_ROOT, Key);
}

STDAPI
DllRegisterServer(VOID)
{
    WCHAR Path[MAX_PATH];
    HRESULT hr;

    if (GetModuleFileNameW(MvdModule, Path, _countof(Path)) == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    hr = MvdRegisterClass(CLSID_MSH264DecoderMFT, L"Microsoft H264 Video Decoder MFT", Path);
    if (SUCCEEDED(hr))
    {
        hr = MFTRegister(CLSID_MSH264DecoderMFT, MFT_CATEGORY_VIDEO_DECODER, const_cast<LPWSTR>(L"Microsoft H264 Video Decoder MFT"),
                         0, _countof(MvdH264Inputs), const_cast<MFT_REGISTER_TYPE_INFO*>(MvdH264Inputs),
                         _countof(MvdH264Outputs), const_cast<MFT_REGISTER_TYPE_INFO*>(MvdH264Outputs), nullptr);
    }

    if (SUCCEEDED(hr))
        hr = MvdRegisterClass(MvdClsidH264Remux, L"Microsoft H264 Video Remux (MPEG2TSToMP4) MFT", Path);
    if (SUCCEEDED(hr))
    {
        hr = MFTRegister(MvdClsidH264Remux, MFT_CATEGORY_OTHER, const_cast<LPWSTR>(L"Microsoft H264 Video Remux (MPEG2TSToMP4) MFT"),
                         0, _countof(MvdRemuxInputs), const_cast<MFT_REGISTER_TYPE_INFO*>(MvdRemuxInputs),
                         _countof(MvdRemuxOutputs), const_cast<MFT_REGISTER_TYPE_INFO*>(MvdRemuxOutputs), nullptr);
    }

    return hr;
}

STDAPI
DllUnregisterServer(VOID)
{
    MFTUnregister(CLSID_MSH264DecoderMFT);
    MvdUnregisterClass(CLSID_MSH264DecoderMFT);
    MFTUnregister(MvdClsidH264Remux);
    MvdUnregisterClass(MvdClsidH264Remux);
    return S_OK;
}

/* Entry points of the DirectShow DTV-DVD decoder the module also carries; ReactX has no such filter */
EXTERN_C
HRESULT
WINAPI
MvdGetH264DecoderFunctionTable(
    _Out_opt_ PVOID* Table)
{
    if (Table != nullptr)
        *Table = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
MvdFilterGetSurface(
    _In_ PVOID Filter,
    _In_ INT Index,
    _Out_opt_ PBYTE Data,
    _In_ LONG Size)
{
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
MvdFilterGetSurfaceSize(
    _In_ PVOID Filter,
    _In_ INT Index,
    _Out_opt_ PLONG Size)
{
    if (Size != nullptr)
        *Size = 0;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
MvdFilterLoadSurface(
    _In_ PVOID Filter,
    _In_ INT Index,
    _In_opt_ PBYTE Data,
    _In_ ULONG Size)
{
    return E_NOTIMPL;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        MvdModule = Instance;
        DisableThreadLibraryCalls(Instance);
    }

    return TRUE;
}
