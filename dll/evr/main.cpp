/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     evr.dll entry points, class objects and exported creation functions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "evr.hpp"

#include <initguid.h>
#include <uuids.h>

extern const WCHAR RxTraceModule[] = L"evr";

static LONG EvLockCount;
static HMODULE EvModule;

typedef HRESULT (WINAPI* PEV_CREATE_DEVICE_MANAGER)(UINT*, IDirect3DDeviceManager9**);

VOID
EvModuleLock(VOID)
{
    InterlockedIncrement(&EvLockCount);
}

VOID
EvModuleUnlock(VOID)
{
    InterlockedDecrement(&EvLockCount);
}

HRESULT
EvCreateDeviceManager(
    _Out_ UINT* Token,
    _Outptr_ IDirect3DDeviceManager9** Manager)
{
    static PEV_CREATE_DEVICE_MANAGER Create;
    HMODULE Dxva;

    *Token = 0;
    *Manager = nullptr;
    if (Create == nullptr)
    {
        Dxva = LoadLibraryExW(L"dxva2.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (Dxva == nullptr)
            return HRESULT_FROM_WIN32(GetLastError());
        Create = reinterpret_cast<PEV_CREATE_DEVICE_MANAGER>(GetProcAddress(Dxva, "DXVA2CreateDirect3DDeviceManager9"));
        if (Create == nullptr)
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    return Create(Token, Manager);
}

HRESULT
EvSampleSurface(
    _In_ IMFSample* Sample,
    _Outptr_ IDirect3DSurface9** Surface)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFGetService> Service;
    HRESULT hr;

    *Surface = nullptr;
    hr = Sample->GetBufferByIndex(0, Buffer.Put());
    if (SUCCEEDED(hr))
        hr = Buffer->QueryInterface(IID_PPV_ARGS(Service.Put()));
    if (SUCCEEDED(hr))
        hr = Service->GetService(MR_BUFFER_SERVICE, IID_PPV_ARGS(Surface));
    return hr;
}

EvDeviceLock::EvDeviceLock(
    _In_ IDirect3DDeviceManager9* Manager) : Owner(Manager)
{
    Result = Manager->OpenDeviceHandle(&Handle);
    if (SUCCEEDED(Result))
        Result = Manager->LockDevice(Handle, &Device, TRUE);
    if (FAILED(Result) && Handle != nullptr)
    {
        Manager->CloseDeviceHandle(Handle);
        Handle = nullptr;
    }
}

EvDeviceLock::~EvDeviceLock()
{
    if (Device != nullptr)
    {
        Device->Release();
        Owner->UnlockDevice(Handle, FALSE);
    }
    if (Handle != nullptr)
        Owner->CloseDeviceHandle(Handle);
}

/* The YUV layouts the EVR knows, D3DFORMAT and FOURCC codes alike */
static const DWORD EvYuvFormats[] =
{
    MAKEFOURCC('N', 'V', '1', '2'), MAKEFOURCC('Y', 'V', '1', '2'), MAKEFOURCC('Y', 'U', 'Y', '2'),
    MAKEFOURCC('U', 'Y', 'V', 'Y'), MAKEFOURCC('A', 'Y', 'U', 'V'), MAKEFOURCC('I', 'M', 'C', '1'),
    MAKEFOURCC('I', 'M', 'C', '2'), MAKEFOURCC('I', 'M', 'C', '3'), MAKEFOURCC('I', 'M', 'C', '4'),
    MAKEFOURCC('N', 'V', '1', '1'), MAKEFOURCC('Y', '2', '1', '0'), MAKEFOURCC('Y', '2', '1', '6'),
    MAKEFOURCC('P', '0', '1', '0'), MAKEFOURCC('P', '0', '1', '6'), MAKEFOURCC('P', '2', '1', '0'),
    MAKEFOURCC('P', '2', '1', '6'), MAKEFOURCC('A', 'I', '4', '4'), MAKEFOURCC('I', 'A', '4', '4'),
    MAKEFOURCC('P', '2', '0', '8'), MAKEFOURCC('N', 'V', '2', '4'), MAKEFOURCC('4', '2', '0', 'O'),
};

extern "C"
BOOL
WINAPI
MFIsFormatYUV(
    _In_ DWORD Format)
{
    UINT Index;

    for (Index = 0; Index < _countof(EvYuvFormats); Index++)
    {
        if (EvYuvFormats[Index] == Format)
            return TRUE;
    }
    return FALSE;
}

BOOLEAN
EvIsMixerInputFormat(
    _In_ DWORD Format)
{
    return MFIsFormatYUV(Format) || Format == D3DFMT_X8R8G8B8 || Format == D3DFMT_A8R8G8B8;
}

typedef HRESULT (*PEV_CREATE)(REFIID, void**);

class EvClassObject final : public IClassFactory
{
public:
    explicit
    EvClassObject(
        _In_ PEV_CREATE Creator) : Create(Creator)
    {
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == IID_IClassFactory)
        {
            *Object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        EvModuleLock();
        return 2;
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        EvModuleUnlock();
        return 1;
    }

    HRESULT
    STDMETHODCALLTYPE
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
        return Create(Riid, Object);
    }

    HRESULT
    STDMETHODCALLTYPE
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            EvModuleLock();
        else
            EvModuleUnlock();
        return S_OK;
    }

private:
    PEV_CREATE Create;
};

/* The presenter Windows registers as MF Video Presenter 2, its flip model Direct3D 9 presenter */
static const CLSID EvPresenterTwoClsid = { 0xf7afd75b, 0xbf8c, 0x4a11, { 0xbd, 0xb9, 0x04, 0xad, 0x66, 0x18, 0x2f, 0x84 } };

static EvClassObject EvMixerClass(EvCreateMixer);
static EvClassObject EvPresenterClass(EvCreatePresenter);
static EvClassObject EvFilterClass(EvCreateFilter);

/* Classes this module registers, with the names Windows gives them */
struct EvRegistration
{
    const CLSID* Clsid;
    PCWSTR Name;
};

static const EvRegistration EvClasses[] =
{
    { &CLSID_EnhancedVideoRenderer, L"Enhanced Video Renderer" },
    { &CLSID_MFVideoMixer9, L"MF Video Mixer" },
    { &CLSID_MFVideoPresenter9, L"MF Video Presenter" },
    { &CLSID_EVRTearlessWindowPresenter9, L"Tearless Window Presenter" },
    { &EvPresenterTwoClsid, L"MF Video Presenter 2" },
};

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        EvModule = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return EvLockCount == 0 ? S_OK : S_FALSE;
}

/* The playback pipeline optimizer is not provided */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Clsid == CLSID_EnhancedVideoRenderer)
        return EvFilterClass.QueryInterface(Riid, Object);
    if (Clsid == CLSID_MFVideoMixer9)
        return EvMixerClass.QueryInterface(Riid, Object);
    if (Clsid == CLSID_MFVideoPresenter9 || Clsid == CLSID_EVRTearlessWindowPresenter9 || Clsid == EvPresenterTwoClsid)
        return EvPresenterClass.QueryInterface(Riid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}

static
HRESULT
EvRegisterClasses(
    _In_ BOOLEAN Register)
{
    WCHAR Path[MAX_PATH];
    WCHAR Key[96];
    WCHAR Clsid[40];
    LSTATUS Status = ERROR_SUCCESS;
    UINT Index;

    if (GetModuleFileNameW(EvModule, Path, _countof(Path)) == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    for (Index = 0; Index < _countof(EvClasses) && Status == ERROR_SUCCESS; Index++)
    {
        StringFromGUID2(*EvClasses[Index].Clsid, Clsid, _countof(Clsid));
        swprintf_s(Key, L"CLSID\\%s", Clsid);
        if (!Register)
        {
            Status = RegDeleteTreeW(HKEY_CLASSES_ROOT, Key);
            if (Status == ERROR_FILE_NOT_FOUND)
                Status = ERROR_SUCCESS;
            continue;
        }

        Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, EvClasses[Index].Name,
                                 static_cast<DWORD>((wcslen(EvClasses[Index].Name) + 1) * sizeof(WCHAR)));
        wcscat_s(Key, L"\\InprocServer32");
        if (Status == ERROR_SUCCESS)
        {
            Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, nullptr, REG_SZ, Path,
                                     static_cast<DWORD>((wcslen(Path) + 1) * sizeof(WCHAR)));
        }
        if (Status == ERROR_SUCCESS)
            Status = RegSetKeyValueW(HKEY_CLASSES_ROOT, Key, L"ThreadingModel", REG_SZ, L"Both", sizeof(L"Both"));
    }
    return HRESULT_FROM_WIN32(Status);
}

extern "C"
HRESULT
WINAPI
DllRegisterServer(VOID)
{
    return EvRegisterClasses(TRUE);
}

extern "C"
HRESULT
WINAPI
DllUnregisterServer(VOID)
{
    return EvRegisterClasses(FALSE);
}

extern "C"
HRESULT
WINAPI
MFCreateVideoMixer(
    _In_opt_ IUnknown* Owner,
    _In_ REFIID DeviceId,
    _In_ REFIID Riid,
    _Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (DeviceId != __uuidof(IDirect3DDevice9))
        return E_INVALIDARG;
    return EvCreateMixer(Riid, Object);
}

extern "C"
HRESULT
WINAPI
MFCreateVideoPresenter(
    _In_opt_ IUnknown* Owner,
    _In_ REFIID DeviceId,
    _In_ REFIID Riid,
    _Outptr_result_maybenull_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (DeviceId != __uuidof(IDirect3DDevice9))
        return E_INVALIDARG;
    return EvCreatePresenter(Riid, Object);
}

extern "C"
HRESULT
WINAPI
MFCreateVideoMixerAndPresenter(
    _In_opt_ IUnknown* MixerOwner,
    _In_opt_ IUnknown* PresenterOwner,
    _In_ REFIID MixerId,
    _Outptr_ void** Mixer,
    _In_ REFIID PresenterId,
    _Outptr_ void** Presenter)
{
    HRESULT hr;

    if (Mixer == nullptr || Presenter == nullptr)
        return E_POINTER;
    *Mixer = nullptr;
    *Presenter = nullptr;
    hr = EvCreateMixer(MixerId, Mixer);
    if (SUCCEEDED(hr))
        hr = EvCreatePresenter(PresenterId, Presenter);
    if (FAILED(hr) && *Mixer != nullptr)
    {
        static_cast<IUnknown*>(*Mixer)->Release();
        *Mixer = nullptr;
    }
    return hr;
}

extern "C"
HRESULT
WINAPI
MFCreateVideoSampleFromSurface(
    _In_opt_ IUnknown* Surface,
    _Out_ IMFSample** Sample)
{
    if (Sample == nullptr)
        return E_POINTER;
    return EvCreateVideoSample(Surface, Sample);
}

extern "C"
HRESULT
WINAPI
MFCreateVideoSampleAllocator(
    _In_ REFIID Riid,
    _Outptr_ void** Allocator)
{
    if (Allocator == nullptr)
        return E_POINTER;
    *Allocator = nullptr;
    return EvCreateSampleAllocator(Riid, Allocator);
}

extern "C"
HRESULT
WINAPI
MFCreateVideoPresenter2(
    _In_opt_ IUnknown* Owner,
    _In_ REFIID DeviceId,
    _In_ REFIID Riid,
    _Outptr_result_maybenull_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (DeviceId != __uuidof(IDirect3DDevice9))
        return E_INVALIDARG;
    return EvCreatePresenter(Riid, Object);
}

/* What mf.dll's video renderer calls on the object from MFCreateVideoOTA, in vtable order */
struct EvVideoTrust : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateTrustedOutput(_Outptr_ IUnknown** Output, _In_opt_ IUnknown* Stream) = 0;
    virtual HRESULT STDMETHODCALLTYPE ProcessPolicyEvent(_In_opt_ IUnknown* Stream, _In_opt_ IMFMediaEvent* Event) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDevice(_In_opt_ const GUID* DeviceId, _In_opt_ IUnknown* Device) = 0;
    virtual HRESULT STDMETHODCALLTYPE Heartbeat(VOID) = 0;
};

/* A trusted output with no authorities: the renderer offers no output protection */
class EvTrustedOutput final : public IMFTrustedOutput
{
public:
    EvTrustedOutput()
    {
        EvModuleLock();
    }

    ~EvTrustedOutput()
    {
        EvModuleUnlock();
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == __uuidof(IMFTrustedOutput))
        {
            *Object = static_cast<IMFTrustedOutput*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetOutputTrustAuthorityCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;
        *Count = 0;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetOutputTrustAuthorityByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFOutputTrustAuthority** Authority) override
    {
        if (Authority == nullptr)
            return E_POINTER;
        *Authority = nullptr;
        return MF_E_INVALIDINDEX;
    }

    HRESULT
    STDMETHODCALLTYPE
    IsFinal(
        _Out_ BOOL* Final) override
    {
        if (Final == nullptr)
            return E_POINTER;
        *Final = TRUE;
        return S_OK;
    }

private:
    LONG RefCount = 1;
};

class EvVideoTrustObject final : public EvVideoTrust
{
public:
    EvVideoTrustObject()
    {
        EvModuleLock();
    }

    ~EvVideoTrustObject()
    {
        EvModuleUnlock();
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown)
        {
            *Object = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateTrustedOutput(
        _Outptr_ IUnknown** Output,
        _In_opt_ IUnknown* Stream) override
    {
        if (Output == nullptr)
            return E_POINTER;
        *Output = new (std::nothrow) EvTrustedOutput();
        return *Output != nullptr ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT
    STDMETHODCALLTYPE
    ProcessPolicyEvent(
        _In_opt_ IUnknown* Stream,
        _In_opt_ IMFMediaEvent* Event) override
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetDevice(
        _In_opt_ const GUID* DeviceId,
        _In_opt_ IUnknown* Device) override
    {
        return S_OK;
    }

    /* Nothing is being protected, so there is no output to keep alive */
    HRESULT
    STDMETHODCALLTYPE
    Heartbeat(VOID) override
    {
        return E_FAIL;
    }

private:
    LONG RefCount = 1;
};

extern "C"
HRESULT
WINAPI
MFCreateVideoOTA(
    _In_opt_ IUnknown* Owner,
    _Outptr_result_maybenull_ IUnknown** Authority)
{
    if (Authority == nullptr)
        return E_POINTER;
    *Authority = new (std::nothrow) EvVideoTrustObject();
    return S_OK;
}
