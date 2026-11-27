/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     File scheme handler and the scheme and byte stream plugin exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

#include <shlwapi.h>

/* Turns a file: URL or a plain path into a path MFCreateFile takes */
static
std::wstring
MfFileUrlToPath(
    _In_z_ PCWSTR Url)
{
    WCHAR Path[MAX_PATH * 4];
    DWORD Length = _countof(Path);
    PCWSTR Rest;

    if (_wcsnicmp(Url, L"file:", 5) != 0)
        return Url;

    if (SUCCEEDED(PathCreateFromUrlW(Url, Path, &Length, 0)))
        return Path;

    /* Forms the shell does not take, such as file://C:\path */
    Rest = Url + 5;
    while (*Rest == L'/' || *Rest == L'\\')
        Rest++;
    return Rest;
}

/* Marks a cancel cookie from this module */
static const IID IID_MfCancelCookie = { 0x2b7e4c90, 0x13d6, 0x4f8a, { 0xb5, 0x02, 0x6c, 0x91, 0xe4, 0x3a, 0x58, 0x7f } };

STDMETHODIMP
MfCancelCookie::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == __uuidof(IUnknown) || Riid == IID_MfCancelCookie)
    {
        *Object = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
MfCancelCookie::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
MfCancelCookie::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

MfCancelCookie*
MfCancelCookie::FromUnknown(
    _In_opt_ IUnknown* Unknown)
{
    IUnknown* Found = nullptr;

    if (Unknown == nullptr || FAILED(Unknown->QueryInterface(IID_MfCancelCookie, reinterpret_cast<void**>(&Found))))
        return nullptr;
    Found->Release();
    return static_cast<MfCancelCookie*>(Found);
}

/* Hands an opened file to the platform resolver, which picks the byte stream handler */
static
HRESULT
MfResolveFileStream(
    _In_ IMFByteStream* Stream,
    _In_z_ PCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* Type,
    _COM_Outptr_ IUnknown** Object)
{
    RxComPtr<IMFSourceResolver> Resolver;
    HRESULT hr;

    *Object = nullptr;
    *Type = MF_OBJECT_INVALID;

    hr = MFCreateSourceResolver(Resolver.Put());
    if (FAILED(hr))
        return hr;
    Flags = (Flags & ~(DWORD)MF_RESOLUTION_BYTESTREAM) | MF_RESOLUTION_MEDIASOURCE;
    return Resolver->CreateObjectFromByteStream(Stream, Url, Flags, Properties, Type, Object);
}

/* One file scheme request, run on a work queue thread */
class MfFileSchemeJob final : public IMFAsyncCallback
{
public:
    MfFileSchemeJob()
    {
        MfModuleLock();
    }

    ~MfFileSchemeJob()
    {
        if (Cookie != nullptr)
            Cookie->Release();
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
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
    GetParameters(
        _Out_ DWORD* JobFlags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* WorkResult) override
    {
        RxComPtr<IMFByteStream> Stream;
        RxComPtr<IUnknown> Created;
        MF_OBJECT_TYPE CreatedType = MF_OBJECT_INVALID;
        std::wstring Path = MfFileUrlToPath(Url.c_str());
        MF_FILE_ACCESSMODE Access;
        HRESULT hr;

        UNREFERENCED_PARAMETER(WorkResult);

        /* Write access opens an existing file for reading and writing */
        Access = (Flags & MF_RESOLUTION_WRITE) ? MF_ACCESSMODE_READWRITE : MF_ACCESSMODE_READ;
        hr = MFCreateFile(Access, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, Path.c_str(), Stream.Put());
        if (SUCCEEDED(hr))
        {
            if (Flags & MF_RESOLUTION_BYTESTREAM)
            {
                CreatedType = MF_OBJECT_BYTESTREAM;
                Created = RxComPtr<IUnknown>(Stream.Get());
            }
            else
            {
                hr = MfResolveFileStream(Stream.Get(), Url.c_str(), Flags, Properties.Get(), &CreatedType,
                                         Created.Put());
                if (FAILED(hr) && !(Flags & MF_RESOLUTION_KEEP_BYTE_STREAM_ALIVE_ON_FAIL))
                    Stream->Close();
            }
        }

        if (SUCCEEDED(hr) && Cookie->IsCanceled())
        {
            MFShutdownObject(Created.Get());
            Created.Reset();
            hr = E_ABORT;
        }

        Result = Created;
        Type = CreatedType;
        Caller->SetStatus(hr);
        MFInvokeCallback(Caller.Get());
        Caller.Reset();
        return S_OK;
    }

    std::wstring Url;
    DWORD Flags = 0;
    RxComPtr<IPropertyStore> Properties;
    MfCancelCookie* Cookie = nullptr;
    RxComPtr<IMFAsyncResult> Caller;
    RxComPtr<IUnknown> Result;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;

private:
    LONG RefCount = 1;
};

class MfFileSchemeHandler final : public IMFSchemeHandler
{
public:
    MfFileSchemeHandler()
    {
        MfModuleLock();
    }

    ~MfFileSchemeHandler()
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
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSchemeHandler))
        {
            *Object = static_cast<IMFSchemeHandler*>(this);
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
    BeginCreateObject(
        _In_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Outptr_opt_ IUnknown** CancelCookie,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        MfFileSchemeJob* Job;
        HRESULT hr;

        if (CancelCookie != nullptr)
            *CancelCookie = nullptr;
        if (Url == nullptr || Callback == nullptr)
            return E_POINTER;
        if ((Flags & (MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM)) == 0)
            return E_INVALIDARG;

        Job = new (std::nothrow) MfFileSchemeJob;
        if (Job == nullptr)
            return E_OUTOFMEMORY;
        Job->Url = Url;
        Job->Flags = Flags;
        Job->Properties = RxComPtr<IPropertyStore>(Properties);
        Job->Cookie = new (std::nothrow) MfCancelCookie;
        if (Job->Cookie == nullptr)
        {
            Job->Release();
            return E_OUTOFMEMORY;
        }

        /* The job is the async result object, which End takes the created object from */
        hr = MFCreateAsyncResult(static_cast<IMFAsyncCallback*>(Job), Callback, State, Job->Caller.Put());
        if (SUCCEEDED(hr))
            hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, Job, nullptr);
        if (FAILED(hr))
            Job->Caller.Reset();
        if (SUCCEEDED(hr) && CancelCookie != nullptr)
        {
            Job->Cookie->AddRef();
            *CancelCookie = Job->Cookie;
        }
        Job->Release();
        return hr;
    }

    STDMETHODIMP
    EndCreateObject(
        _In_ IMFAsyncResult* Result,
        _Out_ MF_OBJECT_TYPE* Type,
        _Outptr_ IUnknown** Object) override
    {
        RxComPtr<IUnknown> Unknown;
        MfFileSchemeJob* Job;
        HRESULT hr;

        if (Result == nullptr || Type == nullptr || Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        *Type = MF_OBJECT_INVALID;

        hr = Result->GetObject(Unknown.Put());
        if (FAILED(hr))
            return E_INVALIDARG;
        Job = static_cast<MfFileSchemeJob*>(static_cast<IMFAsyncCallback*>(Unknown.Get()));

        hr = Result->GetStatus();
        if (FAILED(hr))
            return hr;
        *Type = Job->Type;
        *Object = Job->Result.Get();
        Job->Result.Attach(nullptr);
        if (*Object == nullptr)
            *Type = MF_OBJECT_INVALID;
        return S_OK;
    }

    STDMETHODIMP
    CancelObjectCreation(
        _In_ IUnknown* CancelCookie) override
    {
        MfCancelCookie* Cookie = MfCancelCookie::FromUnknown(CancelCookie);

        if (CancelCookie == nullptr)
            return E_POINTER;
        if (Cookie == nullptr)
            return E_INVALIDARG;
        Cookie->Cancel();
        return S_OK;
    }

private:
    LONG RefCount = 1;
};

HRESULT
MfCreateFileSchemeHandler(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MfFileSchemeHandler* Handler;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    Handler = new (std::nothrow) MfFileSchemeHandler;
    if (Handler == nullptr)
        return E_OUTOFMEMORY;
    hr = Handler->QueryInterface(Riid, Object);
    Handler->Release();
    return hr;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateFileSchemePlugin(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_INVALIDARG;
    return MfCreateFileSchemeHandler(Riid, Object);
}

/* Plugins that live in a module of their own on Windows come from there by CLSID */
static
HRESULT
MfCreatePluginByClsid(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    return RxMfCreateInstance(Clsid, nullptr, Riid, Object);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateMP3ByteStreamPlugin(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return MfCreatePluginByClsid(CLSID_RxMfMp3ByteStreamHandler, Riid, Object);
}

/* Schemes and formats ReactX has no handler for */
#define MF_PLUGIN_NOT_PROVIDED(Name) \
    EXTERN_C \
    HRESULT \
    STDAPICALLTYPE \
    Name( \
        _In_ REFIID Riid, \
        _COM_Outptr_ void** Object) \
    { \
        UNREFERENCED_PARAMETER(Riid); \
        RX_UNIMPLEMENTED(); \
        if (Object == nullptr) \
            return E_POINTER; \
        *Object = nullptr; \
        return E_NOTIMPL; \
    }

MF_PLUGIN_NOT_PROVIDED(MFCreateHttpSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateSecureHttpSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateUrlmonSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateNetSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateDrmNetNDSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateSoundEventSchemePlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateASFByteStreamPlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateLPCMByteStreamPlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateNSCByteStreamPlugin)
MF_PLUGIN_NOT_PROVIDED(MFCreateSAMIByteStreamPlugin)
