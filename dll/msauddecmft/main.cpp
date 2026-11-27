/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     msauddecmft.dll class objects, registration and exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

#include <stdio.h>

const WCHAR RxTraceModule[] = L"msauddecmft";

static HMODULE AudModule;
static LONG AudServerLocks;

LONG AudObjectCount;

typedef
HRESULT
AUD_CREATE_INSTANCE(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

struct AUD_CLASS
{
    const CLSID* Clsid;
    PCWSTR Name;
    AUD_CREATE_INSTANCE* Create;
};

static const AUD_CLASS AudClasses[] =
{
    { &AudClsidAacDecoder, L"Microsoft AAC Audio Decoder MFT", AudCreateAacDecoder },
    { &AudClsidMpegAudioDecoder, L"Microsoft MPEG Audio Decoder MFT", AudCreateMpegDecoder },
    { &AudClsidAacRemux, L"", AudCreateAacRemux },
};

class AudClassFactory final : public IClassFactory
{
public:
    explicit AudClassFactory(
        _In_ const AUD_CLASS* Class)
        : Class(Class)
    {
        InterlockedIncrement(&AudObjectCount);
    }

    ~AudClassFactory()
    {
        InterlockedDecrement(&AudObjectCount);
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
            InterlockedIncrement(&AudServerLocks);
        else
            InterlockedDecrement(&AudServerLocks);
        return S_OK;
    }

private:
    const AUD_CLASS* Class;
    LONG RefCount = 1;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    AudClassFactory* Factory;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    for (const AUD_CLASS& Class : AudClasses)
    {
        if (*Class.Clsid != Clsid)
            continue;

        Factory = new (std::nothrow) AudClassFactory(&Class);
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
    return (AudObjectCount == 0 && AudServerLocks == 0) ? S_OK : S_FALSE;
}

/* The types and category Windows registers the decoders with */
static const MFT_REGISTER_TYPE_INFO AudAacInputs[] =
{
    { MFMediaType_Audio, MFAudioFormat_AAC },
    { MFMediaType_Audio, AudFormatRawAac },
    { MFMediaType_Audio, MFAudioFormat_ADTS },
};

static const MFT_REGISTER_TYPE_INFO AudMpegInputs[] =
{
    { MFMediaType_Audio, MFAudioFormat_MPEG },
};

static const MFT_REGISTER_TYPE_INFO AudPcmOutputs[] =
{
    { MFMediaType_Audio, MFAudioFormat_Float },
    { MFMediaType_Audio, MFAudioFormat_PCM },
};

static
HRESULT
AudRegisterClass(
    _In_ const AUD_CLASS& Class,
    _In_z_ PCWSTR Path)
{
    WCHAR Key[96];
    WCHAR Text[40];
    LSTATUS Status;

    StringFromGUID2(*Class.Clsid, Text, _countof(Text));
    swprintf_s(Key, L"CLSID\\%s", Text);
    Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, Class.Name,
                             (DWORD)((wcslen(Class.Name) + 1) * sizeof(WCHAR)));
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
AudUnregisterClass(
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
    HRESULT hr = S_OK;

    if (GetModuleFileNameW(AudModule, Path, _countof(Path)) == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    for (const AUD_CLASS& Class : AudClasses)
    {
        hr = AudRegisterClass(Class, Path);
        if (FAILED(hr))
            return hr;
    }

    hr = MFTRegister(AudClsidAacDecoder, MFT_CATEGORY_AUDIO_DECODER, const_cast<LPWSTR>(AudClasses[0].Name), 0,
                     _countof(AudAacInputs), const_cast<MFT_REGISTER_TYPE_INFO*>(AudAacInputs),
                     _countof(AudPcmOutputs), const_cast<MFT_REGISTER_TYPE_INFO*>(AudPcmOutputs), nullptr);
    if (SUCCEEDED(hr))
    {
        hr = MFTRegister(AudClsidMpegAudioDecoder, MFT_CATEGORY_AUDIO_DECODER, const_cast<LPWSTR>(AudClasses[1].Name), 0,
                         _countof(AudMpegInputs), const_cast<MFT_REGISTER_TYPE_INFO*>(AudMpegInputs),
                         _countof(AudPcmOutputs), const_cast<MFT_REGISTER_TYPE_INFO*>(AudPcmOutputs), nullptr);
    }

    return hr;
}

STDAPI
DllUnregisterServer(VOID)
{
    MFTUnregister(AudClsidAacDecoder);
    MFTUnregister(AudClsidMpegAudioDecoder);
    for (const AUD_CLASS& Class : AudClasses)
        AudUnregisterClass(*Class.Clsid);
    return S_OK;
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
        AudModule = Instance;
        DisableThreadLibraryCalls(Instance);
    }

    return TRUE;
}
