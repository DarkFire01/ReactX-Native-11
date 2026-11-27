/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mf.dll entry points and class objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mf.hpp"

#include <activation.h>

extern const WCHAR RxTraceModule[] = L"mf";

static LONG MfLockCount;

VOID
MfModuleLock(VOID)
{
    InterlockedIncrement(&MfLockCount);
}

VOID
MfModuleUnlock(VOID)
{
    InterlockedDecrement(&MfLockCount);
}

using MfCreateFunction = HRESULT (*)(_In_ REFIID Riid, _COM_Outptr_ void** Object);

static
HRESULT
MfCreateRendererActivateClass(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return MfCreateVideoRendererActivateObject(NULL, Riid, Object);
}

class MfClassFactory final : public IClassFactory
{
public:
    explicit
    MfClassFactory(
        _In_ MfCreateFunction Create) : Create(Create)
    {
        MfModuleLock();
    }

    ~MfClassFactory()
    {
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IClassFactory))
        {
            *Object = static_cast<IClassFactory*>(this);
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

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            MfModuleLock();
        else
            MfModuleUnlock();
        return S_OK;
    }

private:
    LONG RefCount = 1;
    MfCreateFunction Create;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    MfClassFactory* Factory;
    MfCreateFunction Create;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    if (IsEqualCLSID(Clsid, CLSID_RxMfFileSchemeHandler))
        Create = MfCreateFileSchemeHandler;
    else if (IsEqualCLSID(Clsid, CLSID_RxMfVideoRendererActivate))
        Create = MfCreateRendererActivateClass;
    else
        return CLASS_E_CLASSNOTAVAILABLE;

    Factory = new (std::nothrow) MfClassFactory(Create);
    if (Factory == nullptr)
        return E_OUTOFMEMORY;
    hr = Factory->QueryInterface(Riid, Object);
    Factory->Release();
    return hr;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return MfLockCount == 0 ? S_OK : S_FALSE;
}

/* mf.dll serves no Windows Runtime classes */
STDAPI
DllGetActivationFactory(
    _In_ HSTRING ActivatableClassId,
    _COM_Outptr_ IActivationFactory** Factory)
{
    UNREFERENCED_PARAMETER(ActivatableClassId);

    if (Factory == nullptr)
        return E_POINTER;
    *Factory = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
