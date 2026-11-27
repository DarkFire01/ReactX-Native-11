/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Service lookup, shutdown, the simple type handler and small helper exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <wmcodecdsp.h>

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetService(
    _In_ IUnknown* Object,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Interface)
{
    RxComPtr<IMFGetService> Services;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;

    hr = Object->QueryInterface(IID_PPV_ARGS(Services.Put()));
    if (FAILED(hr))
        return hr;
    return Services->GetService(Service, Riid, Interface);
}

/* Shuts down whichever of the shutdown-capable interfaces the object has; never fails */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFShutdownObject(
    _In_opt_ IUnknown* Object)
{
    RxComPtr<IMFShutdown> Shutdown;
    RxComPtr<IMFMediaSession> Session;
    RxComPtr<IMFMediaSink> Sink;
    RxComPtr<IMFMediaSource> Source;

    if (Object == nullptr)
        return S_OK;

    if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Shutdown.Put()))))
        Shutdown->Shutdown();
    else if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Session.Put()))))
        Session->Shutdown();
    else if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
        Sink->Shutdown();
    else if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Source.Put()))))
        Source->Shutdown();
    return S_OK;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetMultipleServiceProviders(
    _In_ IUnknown* Object,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ IMFCollection** Providers)
{
    UNREFERENCED_PARAMETER(Object);
    UNREFERENCED_PARAMETER(Service);
    UNREFERENCED_PARAMETER(Riid);

    RX_UNIMPLEMENTED();
    if (Providers != nullptr)
        *Providers = nullptr;
    return E_NOTIMPL;
}

/* Holds the one type it was given; it offers that type and accepts types that agree on major and subtype */
class MfSimpleTypeHandler final : public IMFMediaTypeHandler
{
public:
    MfSimpleTypeHandler()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfSimpleTypeHandler()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFMediaTypeHandler))
        {
            *Object = static_cast<IMFMediaTypeHandler*>(this);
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
    IsMediaTypeSupported(
        _In_ IMFMediaType* Type,
        _Outptr_opt_result_maybenull_ IMFMediaType** Closest) override
    {
        RxMfLock Guard(&Lock);
        DWORD Flags = 0;
        HRESULT hr;

        if (Closest != nullptr)
            *Closest = nullptr;
        if (Type == nullptr)
            return E_POINTER;
        if (Current.Get() == nullptr)
            return MF_E_UNEXPECTED;

        hr = Current->IsEqual(Type, &Flags);
        if (FAILED(hr))
            return hr;
        if ((Flags & (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES)) ==
            (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES))
        {
            return S_OK;
        }
        return E_FAIL;
    }

    STDMETHODIMP
    GetMediaTypeCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;
        *Count = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaTypeByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override
    {
        RxMfLock Guard(&Lock);

        if (Type == nullptr)
            return E_POINTER;
        *Type = nullptr;
        if (Index > 0)
            return MF_E_NO_MORE_TYPES;
        *Type = Current.Copy();
        return S_OK;
    }

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* Type) override
    {
        RxMfLock Guard(&Lock);

        Current = RxComPtr<IMFMediaType>(Type);
        return S_OK;
    }

    STDMETHODIMP
    GetCurrentMediaType(
        _Outptr_ IMFMediaType** Type) override
    {
        RxMfLock Guard(&Lock);

        if (Type == nullptr)
            return E_POINTER;
        *Type = Current.Copy();
        return S_OK;
    }

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* Major) override
    {
        RxMfLock Guard(&Lock);

        if (Major == nullptr)
            return E_POINTER;
        if (Current.Get() == nullptr)
            return MF_E_NOT_INITIALIZED;
        return Current->GetGUID(MF_MT_MAJOR_TYPE, Major);
    }

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFMediaType> Current;
};

HRESULT
MfCreateSimpleTypeHandler(
    _COM_Outptr_ IMFMediaTypeHandler** Handler)
{
    if (Handler == nullptr)
        return E_POINTER;
    *Handler = new (std::nothrow) MfSimpleTypeHandler;
    return *Handler != nullptr ? S_OK : E_OUTOFMEMORY;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateSimpleTypeHandler(
    _Outptr_ IMFMediaTypeHandler** Handler)
{
    return MfCreateSimpleTypeHandler(Handler);
}

/* S_OK when any stream asks for protection, S_FALSE otherwise */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFRequireProtectedEnvironment(
    _In_ IMFPresentationDescriptor* Descriptor)
{
    RxComPtr<IMFStreamDescriptor> Stream;
    DWORD Count = 0;
    DWORD Index;
    BOOL Selected;
    HRESULT hr;

    if (Descriptor == nullptr)
        return E_POINTER;

    hr = Descriptor->GetStreamDescriptorCount(&Count);
    if (FAILED(hr))
        return hr;
    for (Index = 0; Index < Count; Index++)
    {
        Stream.Reset();
        hr = Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Stream.Put());
        if (FAILED(hr))
            return hr;
        if (Selected && MFGetAttributeUINT32(Stream.Get(), MF_SD_PROTECTED, FALSE))
            return S_OK;
    }
    return S_FALSE;
}

/* A library loaded without the signature checks protected media paths add */
class MfSignedLibrary final : public IMFSignedLibrary
{
public:
    explicit
    MfSignedLibrary(
        _In_ HMODULE Loaded) : Module(Loaded)
    {
        MfModuleLock();
    }

    ~MfSignedLibrary()
    {
        FreeLibrary(Module);
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSignedLibrary))
        {
            *Object = static_cast<IMFSignedLibrary*>(this);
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
    GetProcedureAddress(
        _In_ LPCSTR Name,
        _Outptr_ PVOID* Address) override
    {
        if (Name == nullptr || Address == nullptr)
            return E_POINTER;
        *Address = reinterpret_cast<PVOID>(GetProcAddress(Module, Name));
        if (*Address == nullptr)
            return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }

private:
    LONG RefCount = 1;
    HMODULE Module;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFLoadSignedLibrary(
    _In_ LPCWSTR Name,
    _Outptr_ IMFSignedLibrary** Library)
{
    HMODULE Module;

    if (Name == nullptr || Library == nullptr)
        return E_POINTER;
    *Library = nullptr;

    Module = LoadLibraryExW(Name, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (Module == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    *Library = new (std::nothrow) MfSignedLibrary(Module);
    if (*Library == nullptr)
    {
        FreeLibrary(Module);
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* Activates an encoder MFT by CLSID and gives it its output type and settings */
class MfEncoderActivate final : public RxMfAttributes<IMFActivate>
{
public:
    MfEncoderActivate(
        _In_ REFCLSID Encoder,
        _In_ IMFMediaType* Type,
        _In_opt_ IPropertyStore* Settings) : Clsid(Encoder), OutputType(Type), Properties(Settings)
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~MfEncoderActivate()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return InitializeAttributes(2);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAttributes) || Riid == __uuidof(IMFActivate))
        {
            *Object = static_cast<IMFActivate*>(this);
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
    ActivateObject(
        _In_ REFIID Riid,
        _Outptr_ void** Object) override
    {
        RxComPtr<IMFTransform> Transform;
        RxComPtr<IPropertyStore> Target;
        RxMfLock Guard(&Lock);
        PROPERTYKEY Key;
        PROPVARIANT Value;
        DWORD Count = 0;
        DWORD Index;
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (Active.Get() == nullptr)
        {
            hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Transform.Put()));
            if (FAILED(hr))
                return hr;

            /* Settings go in before the type so the encoder sizes its output by them */
            if (Properties.Get() != nullptr && SUCCEEDED(Transform->QueryInterface(IID_PPV_ARGS(Target.Put()))) &&
                SUCCEEDED(Properties->GetCount(&Count)))
            {
                for (Index = 0; Index < Count; Index++)
                {
                    if (FAILED(Properties->GetAt(Index, &Key)))
                        continue;
                    PropVariantInit(&Value);
                    if (SUCCEEDED(Properties->GetValue(Key, &Value)))
                        Target->SetValue(Key, Value);
                    PropVariantClear(&Value);
                }
            }

            hr = Transform->SetOutputType(0, OutputType.Get(), 0);
            if (FAILED(hr))
                return hr;
            Active = Transform;
        }
        return Active->QueryInterface(Riid, Object);
    }

    STDMETHODIMP
    ShutdownObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        MFShutdownObject(Active.Get());
        Active.Reset();
        return S_OK;
    }

    STDMETHODIMP
    DetachObject(VOID) override
    {
        RxMfLock Guard(&Lock);

        Active.Reset();
        return S_OK;
    }

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    CLSID Clsid;
    RxComPtr<IMFMediaType> OutputType;
    RxComPtr<IPropertyStore> Properties;
    RxComPtr<IMFTransform> Active;
};

static
HRESULT
MfCreateEncoderActivate(
    _In_ REFCLSID Encoder,
    _In_ REFGUID Major,
    _In_ IMFMediaType* Type,
    _In_opt_ IPropertyStore* Settings,
    _Outptr_ IMFActivate** Activate)
{
    MfEncoderActivate* Created;
    GUID TypeMajor = GUID_NULL;
    HRESULT hr;

    if (Type == nullptr || Activate == nullptr)
        return E_POINTER;
    *Activate = nullptr;
    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &TypeMajor)) || TypeMajor != Major)
        return MF_E_INVALIDMEDIATYPE;

    Created = new (std::nothrow) MfEncoderActivate(Encoder, Type, Settings);
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Activate = Created;
    return S_OK;
}

EXTERN_C
HRESULT
STDMETHODCALLTYPE
MFCreateWMAEncoderActivate(
    IMFMediaType* Type,
    IPropertyStore* Settings,
    IMFActivate** Activate)
{
    return MfCreateEncoderActivate(CLSID_CWMAEncMediaObject, MFMediaType_Audio, Type, Settings, Activate);
}

EXTERN_C
HRESULT
STDMETHODCALLTYPE
MFCreateWMVEncoderActivate(
    IMFMediaType* Type,
    IPropertyStore* Settings,
    IMFActivate** Activate)
{
    return MfCreateEncoderActivate(CLSID_CWMV9EncMediaObject, MFMediaType_Video, Type, Settings, Activate);
}

/* Capture devices are not provided; the enumeration finds none */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFEnumDeviceSources(
    _In_ IMFAttributes* Attributes,
    _Outptr_result_buffer_(*Count) IMFActivate*** Sources,
    _Out_ UINT32* Count)
{
    GUID SourceType;

    if (Attributes == nullptr || Sources == nullptr || Count == nullptr)
        return E_POINTER;
    *Sources = nullptr;
    *Count = 0;

    if (FAILED(Attributes->GetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &SourceType)))
        return E_INVALIDARG;
    if (SourceType != MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID &&
        SourceType != MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)
    {
        return E_INVALIDARG;
    }

    RX_UNIMPLEMENTED();
    return S_OK;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateDeviceSource(
    _In_ IMFAttributes* Attributes,
    _Outptr_ IMFMediaSource** Source)
{
    if (Attributes == nullptr || Source == nullptr)
        return E_POINTER;
    *Source = nullptr;

    RX_UNIMPLEMENTED();
    return MF_E_NOT_FOUND;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateDeviceSourceActivate(
    _In_ IMFAttributes* Attributes,
    _Outptr_ IMFActivate** Activate)
{
    if (Attributes == nullptr || Activate == nullptr)
        return E_POINTER;
    *Activate = nullptr;

    RX_UNIMPLEMENTED();
    return MF_E_NOT_FOUND;
}
