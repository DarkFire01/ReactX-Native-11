/*
 * PROJECT:     ReactX DirectWrite
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DWriteCore.dll entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "factory.hpp"

extern const WCHAR RxTraceModule[] = L"DWriteCore";
extern const BOOLEAN RxCoreModule = TRUE;

/* The shared factory lives until the process ends */
static RxWriteFactory* RxCoreSharedFactory;
static INIT_ONCE RxCoreSharedOnce = INIT_ONCE_STATIC_INIT;

/* Event sinks are held without a reference, as the caller owns them until it unregisters */
static std::vector<IUnknown*> RxEventSinks;
static SRWLOCK RxEventSinkLock = SRWLOCK_INIT;

static
BOOL
CALLBACK
RxCoreCreateShared(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID* Context)
{
    return SUCCEEDED(RxWriteFactory::Create(DWRITE_FACTORY_TYPE_SHARED, &RxCoreSharedFactory));
}

/* Same as DWriteCreateFactory, plus an isolated factory that offers no installed fonts */
extern "C"
HRESULT
WINAPI
DWriteCoreCreateFactory(
    _In_ DWRITE_FACTORY_TYPE factoryType,
    _In_ REFIID iid,
    _COM_Outptr_ IUnknown** factory)
{
    RxWriteFactory* Factory;
    HRESULT hr;

    if (factory == nullptr)
        return E_INVALIDARG;
    *factory = nullptr;

    if (factoryType == DWRITE_FACTORY_TYPE_SHARED)
    {
        if (!InitOnceExecuteOnce(&RxCoreSharedOnce, RxCoreCreateShared, nullptr, nullptr))
            return E_OUTOFMEMORY;
        return RxCoreSharedFactory->QueryInterface(iid, reinterpret_cast<void**>(factory));
    }

    if (factoryType != DWRITE_FACTORY_TYPE_ISOLATED && factoryType != RxFactoryIsolated2)
        return E_INVALIDARG;

    hr = RxWriteFactory::Create(factoryType, &Factory);
    if (FAILED(hr))
        return hr;

    hr = Factory->QueryInterface(iid, reinterpret_cast<void**>(factory));
    Factory->Release();
    return hr;
}

extern "C"
HRESULT
WINAPI
DWriteCoreRegisterEventSink(
    _In_opt_ IUnknown* eventSink)
{
    AcquireSRWLockExclusive(&RxEventSinkLock);
    RxEventSinks.push_back(eventSink);
    ReleaseSRWLockExclusive(&RxEventSinkLock);
    return S_OK;
}

/* Drops one registration of the sink; a sink never registered is ignored */
extern "C"
VOID
WINAPI
DWriteCoreUnregisterEventSink(
    _In_opt_ IUnknown* eventSink)
{
    AcquireSRWLockExclusive(&RxEventSinkLock);
    auto Found = std::find(RxEventSinks.begin(), RxEventSinks.end(), eventSink);
    if (Found != RxEventSinks.end())
        RxEventSinks.erase(Found);
    ReleaseSRWLockExclusive(&RxEventSinkLock);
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
