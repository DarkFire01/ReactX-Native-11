/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfh264enc.dll class object, registration and exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

#include <stdio.h>

static HMODULE MheModule;
static LONG MheServerLocks;

static const WCHAR MheFriendlyName[] = L"H264 Encoder MFT";

class MheClassFactory final : public IClassFactory
{
public:
    MheClassFactory()
    {
        InterlockedIncrement(&MheObjectCount);
    }

    ~MheClassFactory()
    {
        InterlockedDecrement(&MheObjectCount);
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

        return MheEncoderTransform::CreateInstance(Riid, Object);
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            InterlockedIncrement(&MheServerLocks);
        else
            InterlockedDecrement(&MheServerLocks);
        return S_OK;
    }

private:
    LONG RefCount = 1;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    MheClassFactory* Factory;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    if (Clsid != CLSID_CMSH264EncoderMFT)
        return CLASS_E_CLASSNOTAVAILABLE;

    Factory = new (std::nothrow) MheClassFactory();
    if (Factory == nullptr)
        return E_OUTOFMEMORY;

    hr = Factory->QueryInterface(Riid, Object);
    Factory->Release();
    return hr;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return (MheObjectCount == 0 && MheServerLocks == 0) ? S_OK : S_FALSE;
}

/* The types Windows registers the encoder with */
static const MFT_REGISTER_TYPE_INFO MheInputTypes[] =
{
    { MFMediaType_Video, MFVideoFormat_IYUV },
    { MFMediaType_Video, MFVideoFormat_YV12 },
    { MFMediaType_Video, MFVideoFormat_NV12 },
    { MFMediaType_Video, MFVideoFormat_YUY2 },
};

static const MFT_REGISTER_TYPE_INFO MheOutputTypes[] =
{
    { MFMediaType_Video, MFVideoFormat_H264 },
};

static
VOID
MheClassKey(
    _Out_writes_(Size) PWSTR Key,
    _In_ SIZE_T Size)
{
    WCHAR Text[40];

    StringFromGUID2(CLSID_CMSH264EncoderMFT, Text, _countof(Text));
    swprintf_s(Key, Size, L"CLSID\\%s", Text);
}

/* Windows ships the registration in its image; ReactOS needs the module to write it */
STDAPI
DllRegisterServer(VOID)
{
    WCHAR Path[MAX_PATH];
    WCHAR Key[96];
    LSTATUS Status;
    HRESULT hr;

    if (GetModuleFileNameW(MheModule, Path, _countof(Path)) == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    MheClassKey(Key, _countof(Key));
    Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, L"", sizeof(L""));
    if (Status == ERROR_SUCCESS)
    {
        wcscat_s(Key, L"\\InprocServer32");
        Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, Path, (DWORD)((wcslen(Path) + 1) * sizeof(WCHAR)));
    }
    if (Status == ERROR_SUCCESS)
        Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, L"ThreadingModel", REG_SZ, L"Both", sizeof(L"Both"));
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    hr = MFTRegister(CLSID_CMSH264EncoderMFT, MFT_CATEGORY_VIDEO_ENCODER, const_cast<LPWSTR>(MheFriendlyName), 0,
                     _countof(MheInputTypes), const_cast<MFT_REGISTER_TYPE_INFO*>(MheInputTypes),
                     _countof(MheOutputTypes), const_cast<MFT_REGISTER_TYPE_INFO*>(MheOutputTypes), nullptr);
    return hr;
}

STDAPI
DllUnregisterServer(VOID)
{
    WCHAR Key[96];

    MFTUnregister(CLSID_CMSH264EncoderMFT);
    MheClassKey(Key, _countof(Key));
    RegDeleteTreeW(HKEY_CLASSES_ROOT, Key);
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
        MheModule = Instance;
        DisableThreadLibraryCalls(Instance);
    }

    return TRUE;
}
