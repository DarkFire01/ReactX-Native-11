/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IMFMediaEngineClassFactory and the key system queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

class MeFactory final : public IMFMediaEngineClassFactoryEx,
                        public IMFMediaEngineClassFactory2,
                        public IMFMediaEngineClassFactory3,
                        public IMFMediaEngineClassFactory4
{
public:
    MeFactory()
    {
        MeModuleLock();
    }

    ~MeFactory()
    {
        MeModuleUnlock();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    HRESULT STDMETHODCALLTYPE CreateInstance(_In_ DWORD Flags, _In_ IMFAttributes* Attributes,
                                             _Outptr_ IMFMediaEngine** Engine) override;
    HRESULT STDMETHODCALLTYPE CreateTimeRange(_Outptr_ IMFMediaTimeRange** Range) override;
    HRESULT STDMETHODCALLTYPE CreateError(_Outptr_ IMFMediaError** Error) override;

    HRESULT STDMETHODCALLTYPE CreateMediaSourceExtension(_In_ DWORD Flags, _In_ IMFAttributes* Attributes,
                                                         _COM_Outptr_ IMFMediaSourceExtension** Extension) override;
    HRESULT STDMETHODCALLTYPE CreateMediaKeys(_In_ BSTR KeySystem, _In_opt_ BSTR StorePath,
                                              _COM_Outptr_ IMFMediaKeys** Keys) override;
    HRESULT STDMETHODCALLTYPE IsTypeSupported(_In_opt_ BSTR Type, _In_ BSTR KeySystem, _Out_ BOOL* Supported) override;

    HRESULT STDMETHODCALLTYPE CreateMediaKeys2(_In_ BSTR KeySystem, _In_ BSTR StorePath, _In_opt_ BSTR PrivateStorePath,
                                               _COM_Outptr_ IMFMediaKeys** Keys) override;

    HRESULT STDMETHODCALLTYPE CreateMediaKeySystemAccess(_In_ BSTR KeySystem, _In_count_(Count) IPropertyStore** Configurations,
                                                         _In_ UINT Count, _COM_Outptr_ IMFMediaKeySystemAccess** Access) override;

    HRESULT STDMETHODCALLTYPE CreateContentDecryptionModuleFactory(_In_ LPCWSTR KeySystem, _In_ REFIID Riid,
                                                                   _Outptr_ LPVOID* Object) override;

private:
    LONG RefCount = 1;
};

RX_IMPLEMENT_REFCOUNT(MeFactory)

HRESULT
STDMETHODCALLTYPE
MeFactory::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == __uuidof(IMFMediaEngineClassFactory) ||
        Riid == __uuidof(IMFMediaEngineClassFactoryEx))
    {
        *Object = static_cast<IMFMediaEngineClassFactoryEx*>(this);
    }
    else if (Riid == __uuidof(IMFMediaEngineClassFactory2))
    {
        *Object = static_cast<IMFMediaEngineClassFactory2*>(this);
    }
    else if (Riid == __uuidof(IMFMediaEngineClassFactory3))
    {
        *Object = static_cast<IMFMediaEngineClassFactory3*>(this);
    }
    else if (Riid == __uuidof(IMFMediaEngineClassFactory4))
    {
        *Object = static_cast<IMFMediaEngineClassFactory4*>(this);
    }
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateInstance(
    _In_ DWORD Flags,
    _In_ IMFAttributes* Attributes,
    _Outptr_ IMFMediaEngine** Engine)
{
    if (Engine == nullptr || Attributes == nullptr)
        return E_POINTER;
    *Engine = nullptr;
    return MeCreateEngine(Flags, Attributes, Engine);
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateTimeRange(
    _Outptr_ IMFMediaTimeRange** Range)
{
    return MeCreateTimeRange(Range);
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateError(
    _Outptr_ IMFMediaError** Error)
{
    return MeCreateError(MF_MEDIA_ENGINE_ERR_NOERROR, S_OK, Error);
}

/* Media source extensions need a demultiplexer that takes appended segments, which ReactX does not have yet */
HRESULT
STDMETHODCALLTYPE
MeFactory::CreateMediaSourceExtension(
    _In_ DWORD Flags,
    _In_ IMFAttributes* Attributes,
    _COM_Outptr_ IMFMediaSourceExtension** Extension)
{
    if (Extension == nullptr)
        return E_POINTER;
    *Extension = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

/* No content decryption module is installed, so every key system is unsupported */
HRESULT
STDMETHODCALLTYPE
MeFactory::CreateMediaKeys(
    _In_ BSTR KeySystem,
    _In_opt_ BSTR StorePath,
    _COM_Outptr_ IMFMediaKeys** Keys)
{
    if (Keys == nullptr)
        return E_POINTER;
    *Keys = nullptr;
    return MF_NOT_SUPPORTED_ERR;
}

HRESULT
STDMETHODCALLTYPE
MeFactory::IsTypeSupported(
    _In_opt_ BSTR Type,
    _In_ BSTR KeySystem,
    _Out_ BOOL* Supported)
{
    if (Supported == nullptr)
        return E_POINTER;
    *Supported = FALSE;
    if (KeySystem == nullptr || SysStringLen(KeySystem) == 0)
        return MF_NOT_SUPPORTED_ERR;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateMediaKeys2(
    _In_ BSTR KeySystem,
    _In_ BSTR StorePath,
    _In_opt_ BSTR PrivateStorePath,
    _COM_Outptr_ IMFMediaKeys** Keys)
{
    return CreateMediaKeys(KeySystem, StorePath, Keys);
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateMediaKeySystemAccess(
    _In_ BSTR KeySystem,
    _In_count_(Count) IPropertyStore** Configurations,
    _In_ UINT Count,
    _COM_Outptr_ IMFMediaKeySystemAccess** Access)
{
    if (Access == nullptr)
        return E_POINTER;
    *Access = nullptr;
    return MF_NOT_SUPPORTED_ERR;
}

HRESULT
STDMETHODCALLTYPE
MeFactory::CreateContentDecryptionModuleFactory(
    _In_ LPCWSTR KeySystem,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    return MF_NOT_SUPPORTED_ERR;
}

HRESULT
MeCreateClassFactory(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MeFactory* Factory = new (std::nothrow) MeFactory();
    HRESULT hr;

    if (Factory == nullptr)
        return E_OUTOFMEMORY;
    hr = Factory->QueryInterface(Riid, Object);
    Factory->Release();
    return hr;
}

HRESULT
MeCreateEngine(
    _In_ DWORD Flags,
    _In_ IMFAttributes* Attributes,
    _Outptr_ IMFMediaEngine** Engine)
{
    MeEngine* Created = new (std::nothrow) MeEngine();
    HRESULT hr;

    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize(Flags, Attributes);
    if (SUCCEEDED(hr))
        hr = Created->QueryInterface(IID_PPV_ARGS(Engine));
    if (FAILED(hr))
        Created->Shutdown();
    Created->Release();
    return hr;
}
