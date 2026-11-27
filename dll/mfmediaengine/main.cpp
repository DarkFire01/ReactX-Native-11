/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MFMediaEngine.dll entry points and class object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

#include <activation.h>

extern const WCHAR RxTraceModule[] = L"mfmediaengine";

static LONG MeLockCount;

VOID
MeModuleLock(VOID)
{
    InterlockedIncrement(&MeLockCount);
}

VOID
MeModuleUnlock(VOID)
{
    InterlockedDecrement(&MeLockCount);
}

class MeClassObject final : public IClassFactory
{
public:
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
        MeModuleLock();
        return 2;
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        MeModuleUnlock();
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
        return MeCreateClassFactory(Riid, Object);
    }

    HRESULT
    STDMETHODCALLTYPE
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            MeModuleLock();
        else
            MeModuleUnlock();
        return S_OK;
    }
};

static MeClassObject MeFactoryObject;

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
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return MeLockCount == 0 ? S_OK : S_FALSE;
}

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
    if (Clsid != CLSID_MFMediaEngineClassFactory)
        return CLASS_E_CLASSNOTAVAILABLE;
    return MeFactoryObject.QueryInterface(Riid, Object);
}

/* The Windows.Media playback runtime classes this module serves on Windows are not provided */
extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _COM_Outptr_ IActivationFactory** Factory)
{
    UNREFERENCED_PARAMETER(ClassId);

    if (Factory == nullptr)
        return E_POINTER;
    *Factory = nullptr;
    RX_UNIMPLEMENTED();
    return CLASS_E_CLASSNOTAVAILABLE;
}
