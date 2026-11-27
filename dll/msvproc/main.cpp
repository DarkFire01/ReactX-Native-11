/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     msvproc.dll class objects, activation factory and exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

const WCHAR RxTraceModule[] = L"msvproc";

static LONG VpServerLocks;
LONG VpObjectCount;

typedef
HRESULT
VP_CREATE_INSTANCE(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

struct VP_CLASS
{
    const CLSID* Clsid;
    VP_CREATE_INSTANCE* Create;
};

/* Classes msvproc serves that the SDK headers do not name */
static const CLSID VpClsidFrameStitcher = { 0x7b82d688, 0x3b9e, 0x4090, { 0x8e, 0xcd, 0xfc, 0x84, 0xe4, 0x54, 0xc9, 0x23 } };
static const CLSID VpClsidHistogram = { 0xbecab11e, 0x6629, 0x4237, { 0xa9, 0xa4, 0x56, 0x84, 0x57, 0x93, 0x92, 0xa2 } };

static const VP_CLASS VpClasses[] =
{
    { &CLSID_VideoProcessorMFT, VpVideoProcessor::CreateInstance },
    { &VpClsidFrameStitcher, VpCreateFrameStitcher },
    { &VpClsidHistogram, VpCreateHistogram },
};

class VpClassFactory final : public IClassFactory
{
public:
    explicit VpClassFactory(
        _In_ const VP_CLASS* Class)
        : Class(Class)
    {
        InterlockedIncrement(&VpObjectCount);
    }

    ~VpClassFactory()
    {
        InterlockedDecrement(&VpObjectCount);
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
            InterlockedIncrement(&VpServerLocks);
        else
            InterlockedDecrement(&VpServerLocks);
        return S_OK;
    }

private:
    const VP_CLASS* Class;
    LONG RefCount = 1;
};

/* Activates the processor for Windows.Media.Effects.VideoTransformEffect */
class VpActivationFactory final : public IActivationFactory
{
public:
    VpActivationFactory()
    {
        InterlockedIncrement(&VpObjectCount);
    }

    ~VpActivationFactory()
    {
        InterlockedDecrement(&VpObjectCount);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        if (Riid != __uuidof(IUnknown) && Riid != __uuidof(IInspectable) && Riid != __uuidof(IActivationFactory))
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        *Object = static_cast<IActivationFactory*>(this);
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
    GetIids(
        _Out_ ULONG* Count,
        _Outptr_result_buffer_maybenull_(*Count) IID** Iids) override
    {
        if (Count == nullptr || Iids == nullptr)
            return E_POINTER;

        *Iids = static_cast<IID*>(CoTaskMemAlloc(sizeof(IID)));
        if (*Iids == nullptr)
            return E_OUTOFMEMORY;

        (*Iids)[0] = __uuidof(IActivationFactory);
        *Count = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetRuntimeClassName(
        _Outptr_result_maybenull_ HSTRING* Name) override
    {
        if (Name == nullptr)
            return E_POINTER;

        *Name = nullptr;
        return E_ILLEGAL_METHOD_CALL;
    }

    STDMETHODIMP
    GetTrustLevel(
        _Out_ TrustLevel* Level) override
    {
        if (Level == nullptr)
            return E_POINTER;

        *Level = BaseTrust;
        return S_OK;
    }

    STDMETHODIMP
    ActivateInstance(
        _COM_Outptr_ IInspectable** Instance) override
    {
        if (Instance == nullptr)
            return E_POINTER;

        return VpVideoProcessor::CreateInstance(__uuidof(IInspectable), reinterpret_cast<void**>(Instance));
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
    VpClassFactory* Factory;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    for (const VP_CLASS& Class : VpClasses)
    {
        if (*Class.Clsid != Clsid)
            continue;

        Factory = new (std::nothrow) VpClassFactory(&Class);
        if (Factory == nullptr)
            return E_OUTOFMEMORY;

        hr = Factory->QueryInterface(Riid, Object);
        Factory->Release();
        return hr;
    }

    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _COM_Outptr_ IActivationFactory** Factory)
{
    if (Factory == nullptr)
        return E_POINTER;

    *Factory = nullptr;
    if (wcscmp(WindowsGetStringRawBuffer(ClassId, nullptr), VpRuntimeClassName) != 0)
        return CLASS_E_CLASSNOTAVAILABLE;

    *Factory = new (std::nothrow) VpActivationFactory();
    return (*Factory != nullptr) ? S_OK : E_OUTOFMEMORY;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return (VpObjectCount == 0 && VpServerLocks == 0) ? S_OK : S_FALSE;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);

    return TRUE;
}
