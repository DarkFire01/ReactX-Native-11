/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activates for media extensions, which are Windows Runtime classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <roapi.h>
#include <winstring.h>
#include <windows.media.h>

/* Where the activate keeps the runtime class name it creates */
static const GUID MpExtensionClassIdAttribute =
    { 0xde106d30, 0x42fb, 0x4767, { 0x80, 0x8d, 0x0f, 0xcc, 0x68, 0x11, 0xb0, 0xb9 } };

/* Creates one runtime class, handing it the configuration as its properties */
class MpExtensionActivate final : public MpAttributes<IMFActivate>, public IClassFactory, public IPersistStream
{
public:
    MpExtensionActivate() : RefCount(1), Object(nullptr), Configuration(nullptr) {}

    HRESULT
    Initialize(
        _In_z_ PCWSTR ClassId,
        _In_opt_ IUnknown* Settings)
    {
        HRESULT hr;

        hr = Attributes.SetUINT32(MFT_PROCESS_LOCAL_Attribute, TRUE);
        if (SUCCEEDED(hr))
            hr = Attributes.SetString(MpExtensionClassIdAttribute, ClassId);
        if (SUCCEEDED(hr) && Settings != nullptr)
        {
            Configuration = Settings;
            Configuration->AddRef();
        }
        return hr;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) ||
            IsEqualIID(riid, IID_IMFActivate))
        {
            *ppvObject = static_cast<IMFActivate*>(this);
        }
        else if (IsEqualIID(riid, IID_IClassFactory))
        {
            *ppvObject = static_cast<IClassFactory*>(this);
        }
        else if (IsEqualIID(riid, IID_IPersistStream))
        {
            *ppvObject = static_cast<IPersistStream*>(this);
        }
        else
        {
            *ppvObject = nullptr;
            return E_NOINTERFACE;
        }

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
        ULONG Remaining = InterlockedDecrement(&RefCount);

        if (Remaining == 0)
            delete this;
        return Remaining;
    }

    /* The object is made once and handed out until it is shut down or detached */
    STDMETHODIMP
    ActivateObject(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppv) override
    {
        MpLock Lock(&Attributes.Section);
        HRESULT hr;

        if (ppv == nullptr)
            return E_POINTER;

        *ppv = nullptr;
        if (Object == nullptr)
        {
            hr = CreateObject(&Object);
            if (FAILED(hr))
                return hr;
        }
        return Object->QueryInterface(riid, ppv);
    }

    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        return DetachObject();
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        MpLock Lock(&Attributes.Section);

        if (Object != nullptr)
        {
            Object->Release();
            Object = nullptr;
        }
        return S_OK;
    }

    STDMETHODIMP
    CreateInstance(
        _In_opt_ IUnknown* pUnkOuter,
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        IInspectable* Created;
        HRESULT hr;

        if (ppvObject == nullptr)
            return E_POINTER;

        *ppvObject = nullptr;
        if (pUnkOuter != nullptr)
            return CLASS_E_NOAGGREGATION;

        hr = CreateObject(&Created);
        if (FAILED(hr))
            return hr;
        hr = Created->QueryInterface(riid, ppvObject);
        Created->Release();
        return hr;
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL fLock) override
    {
        UNREFERENCED_PARAMETER(fLock);
        return S_OK;
    }

    STDMETHODIMP
    GetClassID(
        _Out_ CLSID* pClassID) override
    {
        UNREFERENCED_PARAMETER(pClassID);
        return E_NOTIMPL;
    }

    STDMETHODIMP
    IsDirty(VOID) override
    {
        return S_FALSE;
    }

    STDMETHODIMP
    Load(
        _In_ IStream* pStm) override
    {
        UNREFERENCED_PARAMETER(pStm);

        RX_UNIMPLEMENTED();
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Save(
        _In_ IStream* pStm,
        _In_ BOOL fClearDirty) override
    {
        UNREFERENCED_PARAMETER(pStm);
        UNREFERENCED_PARAMETER(fClearDirty);

        RX_UNIMPLEMENTED();
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetSizeMax(
        _Out_ ULARGE_INTEGER* pcbSize) override
    {
        UNREFERENCED_PARAMETER(pcbSize);
        return E_NOTIMPL;
    }

private:
    ~MpExtensionActivate()
    {
        if (Object != nullptr)
            Object->Release();
        if (Configuration != nullptr)
            Configuration->Release();
    }

    HRESULT
    CreateObject(
        _Outptr_ IInspectable** Created)
    {
        ABI::Windows::Foundation::Collections::IPropertySet* Properties;
        ABI::Windows::Media::IMediaExtension* Extension;
        HSTRING ClassName;
        PWSTR ClassId;
        UINT32 Length;
        HRESULT hr;

        *Created = nullptr;
        hr = Attributes.GetAllocatedString(MpExtensionClassIdAttribute, &ClassId, &Length);
        if (FAILED(hr))
            return hr;

        hr = WindowsCreateString(ClassId, Length, &ClassName);
        CoTaskMemFree(ClassId);
        if (FAILED(hr))
            return hr;
        hr = RoActivateInstance(ClassName, Created);
        WindowsDeleteString(ClassName);
        if (FAILED(hr))
            return hr;

        if (Configuration != nullptr &&
            SUCCEEDED(Configuration->QueryInterface(IID_PPV_ARGS(&Properties))))
        {
            if (SUCCEEDED((*Created)->QueryInterface(IID_PPV_ARGS(&Extension))))
            {
                hr = Extension->SetProperties(Properties);
                Extension->Release();
            }
            Properties->Release();
        }

        if (FAILED(hr))
        {
            (*Created)->Release();
            *Created = nullptr;
        }
        return hr;
    }

    LONG RefCount;
    IInspectable* Object;
    IUnknown* Configuration;
};

STDAPI
MFCreateMediaExtensionActivate(
    _In_ PCWSTR szActivatableClassId,
    _In_opt_ IUnknown* pConfiguration,
    _In_ REFIID riid,
    _Outptr_ LPVOID* ppvObject)
{
    MpExtensionActivate* Activate;
    HRESULT hr;

    if (szActivatableClassId == nullptr || ppvObject == nullptr)
        return E_INVALIDARG;

    *ppvObject = nullptr;
    Activate = new (std::nothrow) MpExtensionActivate;
    if (Activate == nullptr)
        return E_OUTOFMEMORY;

    hr = Activate->Initialize(szActivatableClassId, pConfiguration);
    if (SUCCEEDED(hr))
        hr = Activate->QueryInterface(riid, ppvObject);
    Activate->Release();
    return hr;
}

/* The variants below come from the app service and packaging paths of Windows */
EXTERN_C
HRESULT
WINAPI
MFCreateMediaExtensionActivateNoInit(
    _In_opt_ PCWSTR ClassId,
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateMediaExtensionInprocActivate(
    _In_opt_ PCWSTR ClassId,
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateMediaExtensionAppServiceActivate(
    _In_opt_ IUnknown* Service,
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Service);
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateByteStreamHandlerAppServiceActivate(
    _In_opt_ IUnknown* Service,
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(Service);
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFCreateByteStreamHandlerInprocActivate(
    _In_opt_ PCWSTR ClassId,
    _In_opt_ IUnknown* Configuration,
    _In_ REFIID Riid,
    _Outptr_opt_ PVOID* Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Configuration);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Object != nullptr)
        *Object = nullptr;
    return E_NOTIMPL;
}
