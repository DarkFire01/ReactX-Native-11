/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The source resolver, handler registration and URL conversion
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <shlwapi.h>
#include <wininet.h>
#include <string>
#include <vector>

#define MP_SCHEME_HANDLERS      L"SOFTWARE\\Microsoft\\Windows Media Foundation\\SchemeHandlers"
#define MP_BYTESTREAM_HANDLERS  L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers"

EXTERN_C
HRESULT
WINAPI
MFCreateURLFromPath(
    _In_ LPCWSTR Path,
    _Outptr_ LPWSTR* Url);

/* A handler registered for this process with MFRegisterLocal*Handler */
struct MpLocalHandler
{
    std::wstring Scheme;
    std::wstring Extension;
    std::wstring MimeType;
    RxComPtr<IMFActivate> Activate;
};

static SRWLOCK MpLocalHandlerLock = SRWLOCK_INIT;
static std::vector<MpLocalHandler>* MpLocalSchemes;
static std::vector<MpLocalHandler>* MpLocalByteStreams;

static
BOOLEAN
MpSameText(
    _In_ const std::wstring& Left,
    _In_opt_ PCWSTR Right)
{
    return Right != nullptr && !Left.empty() && _wcsicmp(Left.c_str(), Right) == 0;
}

static
HRESULT
MpAddLocalHandler(
    _Inout_ std::vector<MpLocalHandler>** List,
    _In_ const MpLocalHandler& Handler)
{
    AcquireSRWLockExclusive(&MpLocalHandlerLock);
    if (*List == nullptr)
        *List = new (std::nothrow) std::vector<MpLocalHandler>;
    if (*List != nullptr)
        (*List)->push_back(Handler);
    ReleaseSRWLockExclusive(&MpLocalHandlerLock);
    return *List != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDAPI
MFRegisterLocalSchemeHandler(
    _In_ PCWSTR szScheme,
    _In_ IMFActivate* pActivate)
{
    MpLocalHandler Handler;

    if (szScheme == nullptr || pActivate == nullptr)
        return E_INVALIDARG;

    Handler.Scheme = szScheme;
    Handler.Activate = pActivate;
    return MpAddLocalHandler(&MpLocalSchemes, Handler);
}

STDAPI
MFRegisterLocalByteStreamHandler(
    _In_ PCWSTR szFileExtension,
    _In_ PCWSTR szMimeType,
    _In_ IMFActivate* pActivate)
{
    MpLocalHandler Handler;

    if ((szFileExtension == nullptr && szMimeType == nullptr) || pActivate == nullptr)
        return E_INVALIDARG;

    if (szFileExtension != nullptr)
        Handler.Extension = szFileExtension;
    if (szMimeType != nullptr)
        Handler.MimeType = szMimeType;
    Handler.Activate = pActivate;
    return MpAddLocalHandler(&MpLocalByteStreams, Handler);
}

/* Activates of the local handlers that match one name, in registration order */
static
VOID
MpFindLocalHandlers(
    _In_opt_ std::vector<MpLocalHandler>* List,
    _In_opt_ PCWSTR Scheme,
    _In_opt_ PCWSTR Extension,
    _In_opt_ PCWSTR MimeType,
    _Inout_ std::vector<RxComPtr<IMFActivate>>& Found)
{
    AcquireSRWLockShared(&MpLocalHandlerLock);
    if (List != nullptr)
    {
        for (const MpLocalHandler& Each : *List)
        {
            if (MpSameText(Each.Scheme, Scheme) || MpSameText(Each.Extension, Extension) ||
                MpSameText(Each.MimeType, MimeType))
            {
                Found.push_back(Each.Activate);
            }
        }
    }
    ReleaseSRWLockShared(&MpLocalHandlerLock);
}

EXTERN_C
HRESULT
WINAPI
MFHasLocallyRegisteredSchemeHandlers(
    _Out_ BOOL* Result)
{
    if (Result == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&MpLocalHandlerLock);
    *Result = MpLocalSchemes != nullptr && !MpLocalSchemes->empty();
    ReleaseSRWLockShared(&MpLocalHandlerLock);
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFHasLocallyRegisteredByteStreamHandlers(
    _Out_ BOOL* Result)
{
    if (Result == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&MpLocalHandlerLock);
    *Result = MpLocalByteStreams != nullptr && !MpLocalByteStreams->empty();
    ReleaseSRWLockShared(&MpLocalHandlerLock);
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFIsLocallyRegisteredSchemeHandler(
    _In_ PCWSTR Scheme,
    _Out_ BOOL* Result)
{
    std::vector<RxComPtr<IMFActivate>> Found;

    if (Scheme == nullptr || Result == nullptr)
        return E_POINTER;

    MpFindLocalHandlers(MpLocalSchemes, Scheme, nullptr, nullptr, Found);
    *Result = !Found.empty();
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFIsLocallyRegisteredMimeType(
    _In_ PCWSTR MimeType,
    _Out_ BOOL* Result)
{
    std::vector<RxComPtr<IMFActivate>> Found;

    if (MimeType == nullptr || Result == nullptr)
        return E_POINTER;

    MpFindLocalHandlers(MpLocalByteStreams, nullptr, nullptr, MimeType, Found);
    *Result = !Found.empty();
    return S_OK;
}

/* Names of the subkeys of a handler key, current user first */
static
VOID
MpRegistrySubkeys(
    _In_ PCWSTR Path,
    _In_ BOOLEAN MimeOnly,
    _Inout_ std::vector<std::wstring>& Names)
{
    static const HKEY Roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    WCHAR Name[256];
    DWORD Length;
    DWORD Index;
    HKEY Key;

    for (HKEY Root : Roots)
    {
        if (RegOpenKeyExW(Root, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;

        for (Index = 0;; Index++)
        {
            Length = _countof(Name);
            if (RegEnumKeyExW(Key, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            if (MimeOnly && Name[0] == L'.')
                continue;
            Names.push_back(Name);
        }
        RegCloseKey(Key);
    }
}

/* Handler classes listed as value names under one subkey of a handler key */
static
VOID
MpRegistryHandlers(
    _In_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Inout_ std::vector<CLSID>& Classes)
{
    static const HKEY Roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    std::wstring Full = std::wstring(Path) + L"\\" + Name;
    WCHAR Value[64];
    DWORD Length;
    DWORD Index;
    CLSID Class;
    HKEY Key;

    for (HKEY Root : Roots)
    {
        if (RegOpenKeyExW(Root, Full.c_str(), 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;

        for (Index = 0;; Index++)
        {
            Length = _countof(Value);
            if (RegEnumValueW(Key, Index, Value, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            if (SUCCEEDED(CLSIDFromString(Value, &Class)))
                Classes.push_back(Class);
        }
        RegCloseKey(Key);
    }
}

/* A PROPVARIANT string vector out of a list of names */
static
HRESULT
MpMakeStringVector(
    _In_ const std::vector<std::wstring>& Names,
    _Out_ PROPVARIANT* Value)
{
    SIZE_T Index;
    SIZE_T Size;

    PropVariantInit(Value);
    Value->calpwstr.pElems = static_cast<LPWSTR*>(CoTaskMemAlloc((Names.size() + 1) * sizeof(LPWSTR)));
    if (Value->calpwstr.pElems == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < Names.size(); Index++)
    {
        Size = (Names[Index].size() + 1) * sizeof(WCHAR);
        Value->calpwstr.pElems[Index] = static_cast<LPWSTR>(CoTaskMemAlloc(Size));
        if (Value->calpwstr.pElems[Index] == nullptr)
        {
            while (Index-- != 0)
                CoTaskMemFree(Value->calpwstr.pElems[Index]);
            CoTaskMemFree(Value->calpwstr.pElems);
            Value->calpwstr.pElems = nullptr;
            return E_OUTOFMEMORY;
        }
        memcpy(Value->calpwstr.pElems[Index], Names[Index].c_str(), Size);
    }

    Value->vt = VT_VECTOR | VT_LPWSTR;
    Value->calpwstr.cElems = static_cast<ULONG>(Names.size());
    return S_OK;
}

STDAPI
MFGetSupportedSchemes(
    _Out_ PROPVARIANT* pPropVarSchemeArray)
{
    std::vector<std::wstring> Names;

    if (pPropVarSchemeArray == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&MpLocalHandlerLock);
    if (MpLocalSchemes != nullptr)
    {
        for (const MpLocalHandler& Each : *MpLocalSchemes)
            Names.push_back(Each.Scheme);
    }
    ReleaseSRWLockShared(&MpLocalHandlerLock);

    MpRegistrySubkeys(MP_SCHEME_HANDLERS, FALSE, Names);
    return MpMakeStringVector(Names, pPropVarSchemeArray);
}

STDAPI
MFGetSupportedMimeTypes(
    _Out_ PROPVARIANT* pPropVarMimeTypeArray)
{
    std::vector<std::wstring> Names;

    if (pPropVarMimeTypeArray == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&MpLocalHandlerLock);
    if (MpLocalByteStreams != nullptr)
    {
        for (const MpLocalHandler& Each : *MpLocalByteStreams)
        {
            if (!Each.MimeType.empty())
                Names.push_back(Each.MimeType);
        }
    }
    ReleaseSRWLockShared(&MpLocalHandlerLock);

    MpRegistrySubkeys(MP_BYTESTREAM_HANDLERS, TRUE, Names);
    return MpMakeStringVector(Names, pPropVarMimeTypeArray);
}

/* Waits for one Begin call of a handler to finish */
class MpWaitCallback final : public IMFAsyncCallback
{
public:
    MpWaitCallback() : RefCount(1)
    {
        Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    RX_DECLARE_IUNKNOWN

    /* Off the standard queue, so a resolve made on it cannot wait on itself */
    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        *Flags = 0;
        *Queue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
        return S_OK;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        Completed = Result;
        SetEvent(Done);
        return S_OK;
    }

    HANDLE Done;
    RxComPtr<IMFAsyncResult> Completed;

private:
    ~MpWaitCallback()
    {
        if (Done != nullptr)
            CloseHandle(Done);
    }

    LONG RefCount;
};

RX_IMPLEMENT_REFCOUNT(MpWaitCallback)

HRESULT
STDMETHODCALLTYPE
MpWaitCallback::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback))
    {
        *ppvObject = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

static
HRESULT
MpRunSchemeHandler(
    _In_ IMFSchemeHandler* Handler,
    _In_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IUnknown> Cookie;
    MpWaitCallback* Wait;
    HRESULT hr;

    Wait = new (std::nothrow) MpWaitCallback;
    if (Wait == nullptr || Wait->Done == nullptr)
    {
        if (Wait != nullptr)
            Wait->Release();
        return E_OUTOFMEMORY;
    }

    hr = Handler->BeginCreateObject(Url, Flags, Properties, Cookie.Put(), Wait, nullptr);
    if (SUCCEEDED(hr))
    {
        WaitForSingleObject(Wait->Done, INFINITE);
        hr = Handler->EndCreateObject(Wait->Completed.Get(), ObjectType, Object);
    }
    Wait->Release();
    return hr;
}

static
HRESULT
MpRunByteStreamHandler(
    _In_ IMFByteStreamHandler* Handler,
    _In_ IMFByteStream* Stream,
    _In_opt_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IUnknown> Cookie;
    MpWaitCallback* Wait;
    HRESULT hr;

    Wait = new (std::nothrow) MpWaitCallback;
    if (Wait == nullptr || Wait->Done == nullptr)
    {
        if (Wait != nullptr)
            Wait->Release();
        return E_OUTOFMEMORY;
    }

    hr = Handler->BeginCreateObject(Stream, Url, Flags, Properties, Cookie.Put(), Wait, nullptr);
    if (SUCCEEDED(hr))
    {
        WaitForSingleObject(Wait->Done, INFINITE);
        hr = Handler->EndCreateObject(Wait->Completed.Get(), ObjectType, Object);
    }
    Wait->Release();
    return hr;
}

/* The scheme of a URL with its colon, or nothing for a plain path */
static
std::wstring
MpUrlScheme(
    _In_ LPCWSTR Url)
{
    SIZE_T Index;

    for (Index = 0; Url[Index] != UNICODE_NULL; Index++)
    {
        WCHAR Each = Url[Index];

        if (Each == L':')
            return Index >= 2 ? std::wstring(Url, Index + 1) : std::wstring();
        if (!iswalnum(Each) && Each != L'+' && Each != L'-' && Each != L'.')
            break;
    }
    return std::wstring();
}

static
HRESULT
MpRunSchemes(
    _In_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    std::vector<RxComPtr<IMFActivate>> Local;
    std::vector<CLSID> Classes;
    RxComPtr<IMFSchemeHandler> Handler;
    std::wstring Scheme;
    LPWSTR Converted = nullptr;
    HRESULT hr = MF_E_UNSUPPORTED_SCHEME;

    /* Handlers only ever see URLs, so a plain path goes to the file scheme as a file URL */
    Scheme = MpUrlScheme(Url);
    if (Scheme.empty())
    {
        hr = MFCreateURLFromPath(Url, &Converted);
        if (FAILED(hr))
            return hr;
        hr = MpRunSchemes(Converted, Flags, Properties, ObjectType, Object);
        CoTaskMemFree(Converted);
        return hr;
    }

    MpFindLocalHandlers(MpLocalSchemes, Scheme.c_str(), nullptr, nullptr, Local);
    for (const RxComPtr<IMFActivate>& Each : Local)
    {
        hr = Each->ActivateObject(IID_IMFSchemeHandler, Handler.PutVoid());
        if (SUCCEEDED(hr))
            hr = MpRunSchemeHandler(Handler.Get(), Url, Flags, Properties, ObjectType, Object);
        if (SUCCEEDED(hr))
            return hr;
    }

    MpRegistryHandlers(MP_SCHEME_HANDLERS, Scheme.c_str(), Classes);
    for (const CLSID& Each : Classes)
    {
        hr = CoCreateInstance(Each, nullptr, CLSCTX_INPROC_SERVER, IID_IMFSchemeHandler, Handler.PutVoid());
        if (SUCCEEDED(hr))
            hr = MpRunSchemeHandler(Handler.Get(), Url, Flags, Properties, ObjectType, Object);
        if (SUCCEEDED(hr))
            return hr;
    }
    return hr;
}

/* The extension of a URL or path, with its dot */
static
std::wstring
MpUrlExtension(
    _In_opt_ LPCWSTR Url)
{
    LPCWSTR Dot;
    LPCWSTR Each;

    if (Url == nullptr)
        return std::wstring();

    Dot = nullptr;
    for (Each = Url; *Each != UNICODE_NULL; Each++)
    {
        if (*Each == L'.')
            Dot = Each;
        else if (*Each == L'\\' || *Each == L'/')
            Dot = nullptr;
    }
    return Dot != nullptr ? std::wstring(Dot) : std::wstring();
}

/* A handler only turns a byte stream into a source, so a request for a byte stream alone is refused */
static
BOOLEAN
MpWantsByteStreamOnly(
    _In_ DWORD Flags)
{
    return (Flags & (MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM)) == MF_RESOLUTION_BYTESTREAM;
}

static
HRESULT
MpTryByteStreamClasses(
    _In_ const std::vector<CLSID>& Classes,
    _In_ IMFByteStream* Stream,
    _In_opt_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _In_ QWORD Start,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IMFByteStreamHandler> Handler;
    HRESULT hr;

    if (!Classes.empty() && MpWantsByteStreamOnly(Flags))
        return MF_E_INVALIDREQUEST;

    for (const CLSID& Each : Classes)
    {
        hr = CoCreateInstance(Each, nullptr, CLSCTX_INPROC_SERVER, IID_IMFByteStreamHandler, Handler.PutVoid());
        if (FAILED(hr))
            continue;

        Stream->SetCurrentPosition(Start);
        hr = MpRunByteStreamHandler(Handler.Get(), Stream, Url, Flags, Properties, ObjectType, Object);
        if (SUCCEEDED(hr))
            return hr;
    }
    return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
}

/* Tries the handlers that the extension, the MIME type or, when allowed, any registration names */
static
HRESULT
MpFindByteStreamHandler(
    _In_ IMFByteStream* Stream,
    _In_opt_ LPCWSTR Url,
    _In_ const std::wstring& Extension,
    _In_opt_ PCWSTR MimeType,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _In_ QWORD Start,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    std::vector<RxComPtr<IMFActivate>> Local;
    std::vector<std::wstring> Keys;
    std::vector<CLSID> Classes;
    RxComPtr<IMFByteStreamHandler> Handler;
    HRESULT hr;

    MpFindLocalHandlers(MpLocalByteStreams, nullptr, Extension.empty() ? nullptr : Extension.c_str(), MimeType,
                        Local);
    if (!Local.empty() && MpWantsByteStreamOnly(Flags))
        return MF_E_INVALIDREQUEST;
    for (const RxComPtr<IMFActivate>& Each : Local)
    {
        if (FAILED(Each->ActivateObject(IID_IMFByteStreamHandler, Handler.PutVoid())))
            continue;
        Stream->SetCurrentPosition(Start);
        hr = MpRunByteStreamHandler(Handler.Get(), Stream, Url, Flags, Properties, ObjectType, Object);
        if (SUCCEEDED(hr))
            return hr;
    }

    if (!Extension.empty())
        MpRegistryHandlers(MP_BYTESTREAM_HANDLERS, Extension.c_str(), Classes);
    if (MimeType != nullptr)
        MpRegistryHandlers(MP_BYTESTREAM_HANDLERS, MimeType, Classes);

    /* A named handler needs to seek, which a closed stream cannot */
    if (!Classes.empty())
    {
        DWORD Capabilities = 0;

        if (FAILED(Stream->GetCapabilities(&Capabilities)) || (Capabilities & MFBYTESTREAM_IS_SEEKABLE) == 0)
            return MF_E_BYTESTREAM_NOT_SEEKABLE;
    }
    hr = MpTryByteStreamClasses(Classes, Stream, Url, Flags, Properties, Start, ObjectType, Object);
    if (SUCCEEDED(hr) || (Flags & MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE) == 0)
        return hr;

    /* The content can still pick its handler when the caller allows any of them */
    Classes.clear();
    MpRegistrySubkeys(MP_BYTESTREAM_HANDLERS, FALSE, Keys);
    for (const std::wstring& Key : Keys)
        MpRegistryHandlers(MP_BYTESTREAM_HANDLERS, Key.c_str(), Classes);
    return MpTryByteStreamClasses(Classes, Stream, Url, Flags, Properties, Start, ObjectType, Object);
}

static
HRESULT
MpResolveByteStream(
    _In_ IMFByteStream* Stream,
    _In_opt_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IMFAttributes> Attributes;
    LPWSTR Origin = nullptr;
    LPWSTR MimeType = nullptr;
    UINT32 Length;
    QWORD Start = 0;
    HRESULT hr;

    Stream->GetCurrentPosition(&Start);

    /* Without a URL the stream's own name and content type pick the handler */
    if (SUCCEEDED(Stream->QueryInterface(IID_IMFAttributes, Attributes.PutVoid())))
    {
        if (Url == nullptr)
            Attributes->GetAllocatedString(MF_BYTESTREAM_ORIGIN_NAME, &Origin, &Length);
        Attributes->GetAllocatedString(MF_BYTESTREAM_CONTENT_TYPE, &MimeType, &Length);
    }

    hr = MpFindByteStreamHandler(Stream, Url, MpUrlExtension(Url != nullptr ? Url : Origin), MimeType, Flags,
                                 Properties, Start, ObjectType, Object);
    if (FAILED(hr))
        Stream->SetCurrentPosition(Start);
    CoTaskMemFree(Origin);
    CoTaskMemFree(MimeType);
    return hr;
}

/* A scheme handler may stop at a byte stream, which the byte stream handlers then turn into a source */
static
HRESULT
MpResolveUrl(
    _In_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IMFByteStream> Stream;
    IUnknown* Created = nullptr;
    HRESULT hr;

    hr = MpRunSchemes(Url, Flags, Properties, ObjectType, &Created);
    if (FAILED(hr) || *ObjectType != MF_OBJECT_BYTESTREAM || (Flags & MF_RESOLUTION_BYTESTREAM) != 0)
    {
        *Object = Created;
        return hr;
    }

    hr = Created->QueryInterface(IID_IMFByteStream, Stream.PutVoid());
    Created->Release();
    if (FAILED(hr))
        return hr;
    return MpResolveByteStream(Stream.Get(), Url, Flags | MF_RESOLUTION_MEDIASOURCE, Properties, ObjectType, Object);
}

/* Private identity of a resolve in flight, which is also its cancel cookie */
static const GUID MpResolveIdentity =
    { 0x7e41c2b9, 0x2d6a, 0x4f0b, { 0x8a, 0x31, 0x66, 0x0c, 0x95, 0xde, 0x14, 0x52 } };

class MpResolveOperation final : public IMFAsyncCallback
{
public:
    MpResolveOperation() : RefCount(1), Flags(0), ObjectType(MF_OBJECT_INVALID), Cancelled(FALSE) {}

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* CallbackFlags,
        _Out_ DWORD* Queue) override
    {
        UNREFERENCED_PARAMETER(CallbackFlags);
        UNREFERENCED_PARAMETER(Queue);
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* WorkResult) override
    {
        HRESULT hr;

        UNREFERENCED_PARAMETER(WorkResult);

        if (Stream.Get() != nullptr)
        {
            hr = MpResolveByteStream(Stream.Get(), Url.empty() ? nullptr : Url.c_str(), Flags, Properties.Get(),
                                     &ObjectType, Object.Put());
        }
        else
        {
            hr = MpResolveUrl(Url.c_str(), Flags, Properties.Get(), &ObjectType, Object.Put());
        }

        Result->SetStatus(hr);
        RtwqInvokeCallback(reinterpret_cast<IRtwqAsyncResult*>(Result.Get()));
        Result.Reset();
        return S_OK;
    }

    std::wstring Url;
    DWORD Flags;
    RxComPtr<IMFByteStream> Stream;
    RxComPtr<IPropertyStore> Properties;
    RxComPtr<IMFAsyncResult> Result;
    MF_OBJECT_TYPE ObjectType;
    RxComPtr<IUnknown> Object;
    LONG Cancelled;

private:
    ~MpResolveOperation() = default;

    LONG RefCount;
};

RX_IMPLEMENT_REFCOUNT(MpResolveOperation)

HRESULT
STDMETHODCALLTYPE
MpResolveOperation::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback) ||
        IsEqualIID(riid, MpResolveIdentity))
    {
        *ppvObject = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

/* Queues a resolve; the result carries the operation as its object so End can read it back */
static
HRESULT
MpBeginResolve(
    _In_ MpResolveOperation* Operation,
    _Out_opt_ IUnknown** CancelCookie,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    IRtwqAsyncResult* Result;
    HRESULT hr;

    if (CancelCookie != nullptr)
        *CancelCookie = nullptr;

    hr = RtwqCreateAsyncResult(static_cast<IMFAsyncCallback*>(Operation),
                               reinterpret_cast<IRtwqAsyncCallback*>(Callback), State, &Result);
    if (FAILED(hr))
        return hr;
    Operation->Result.Attach(reinterpret_cast<IMFAsyncResult*>(Result));

    /* Resolving blocks on the handlers, so it runs where blocking is allowed */
    hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION, 0, Operation, nullptr);
    if (FAILED(hr))
    {
        Operation->Result.Reset();
        return hr;
    }

    if (CancelCookie != nullptr)
    {
        Operation->AddRef();
        *CancelCookie = static_cast<IMFAsyncCallback*>(Operation);
    }
    return S_OK;
}

static
HRESULT
MpEndResolve(
    _In_ IMFAsyncResult* Result,
    _Out_ MF_OBJECT_TYPE* ObjectType,
    _Outptr_ IUnknown** Object)
{
    RxComPtr<IUnknown> Holder;
    MpResolveOperation* Operation;
    HRESULT hr;

    if (Result == nullptr || ObjectType == nullptr || Object == nullptr)
        return E_POINTER;

    /* Windows leaves both outputs alone when the resolve failed */
    hr = Result->GetObject(Holder.Put());
    if (FAILED(hr))
        return E_INVALIDARG;
    if (FAILED(Holder->QueryInterface(MpResolveIdentity, reinterpret_cast<void**>(&Operation))))
        return E_INVALIDARG;

    /* The object goes to the first End; a later one succeeds with nothing to hand out */
    hr = ReadAcquire(&Operation->Cancelled) ? E_ABORT : Result->GetStatus();
    if (SUCCEEDED(hr))
    {
        *ObjectType = Operation->ObjectType;
        *Object = Operation->Object.Copy();
        Operation->ObjectType = MF_OBJECT_INVALID;
        Operation->Object.Reset();
    }
    Operation->Release();
    return hr;
}

class MpSourceResolver final : public IMFSourceResolver
{
public:
    MpSourceResolver() : RefCount(1) {}

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    CreateObjectFromURL(
        _In_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Out_ MF_OBJECT_TYPE* ObjectType,
        _Outptr_ IUnknown** Object) override
    {
        if (Url == nullptr || ObjectType == nullptr || Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        return MpResolveUrl(Url, Flags, Properties, ObjectType, Object);
    }

    STDMETHODIMP
    CreateObjectFromByteStream(
        _In_ IMFByteStream* Stream,
        _In_opt_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Out_ MF_OBJECT_TYPE* ObjectType,
        _Outptr_ IUnknown** Object) override
    {
        if (Stream == nullptr || ObjectType == nullptr || Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        return MpResolveByteStream(Stream, Url, Flags, Properties, ObjectType, Object);
    }

    STDMETHODIMP
    BeginCreateObjectFromURL(
        _In_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Out_opt_ IUnknown** CancelCookie,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndCreateObjectFromURL(
        _In_ IMFAsyncResult* Result,
        _Out_ MF_OBJECT_TYPE* ObjectType,
        _Outptr_ IUnknown** Object) override
    {
        return MpEndResolve(Result, ObjectType, Object);
    }

    STDMETHODIMP
    BeginCreateObjectFromByteStream(
        _In_ IMFByteStream* Stream,
        _In_opt_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Out_opt_ IUnknown** CancelCookie,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndCreateObjectFromByteStream(
        _In_ IMFAsyncResult* Result,
        _Out_ MF_OBJECT_TYPE* ObjectType,
        _Outptr_ IUnknown** Object) override
    {
        return MpEndResolve(Result, ObjectType, Object);
    }

    /* A started resolve runs to its end, but its End then reports E_ABORT */
    STDMETHODIMP
    CancelObjectCreation(
        _In_ IUnknown* CancelCookie) override
    {
        MpResolveOperation* Operation;

        if (CancelCookie == nullptr)
            return E_POINTER;
        if (SUCCEEDED(CancelCookie->QueryInterface(MpResolveIdentity, reinterpret_cast<void**>(&Operation))))
        {
            InterlockedExchange(&Operation->Cancelled, TRUE);
            Operation->Release();
        }
        return S_OK;
    }

private:
    ~MpSourceResolver() = default;

    LONG RefCount;
};

RX_IMPLEMENT_REFCOUNT(MpSourceResolver)

HRESULT
STDMETHODCALLTYPE
MpSourceResolver::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFSourceResolver))
    {
        *ppvObject = static_cast<IMFSourceResolver*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
STDMETHODCALLTYPE
MpSourceResolver::BeginCreateObjectFromURL(
    _In_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_opt_ IUnknown** CancelCookie,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    MpResolveOperation* Operation;
    HRESULT hr;

    if (Url == nullptr || Callback == nullptr)
        return E_POINTER;

    Operation = new (std::nothrow) MpResolveOperation;
    if (Operation == nullptr)
        return E_OUTOFMEMORY;

    Operation->Url = Url;
    Operation->Flags = Flags;
    Operation->Properties = Properties;
    hr = MpBeginResolve(Operation, CancelCookie, Callback, State);
    Operation->Release();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpSourceResolver::BeginCreateObjectFromByteStream(
    _In_ IMFByteStream* Stream,
    _In_opt_ LPCWSTR Url,
    _In_ DWORD Flags,
    _In_opt_ IPropertyStore* Properties,
    _Out_opt_ IUnknown** CancelCookie,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    MpResolveOperation* Operation;
    HRESULT hr;

    if (Stream == nullptr || Callback == nullptr)
        return E_POINTER;

    Operation = new (std::nothrow) MpResolveOperation;
    if (Operation == nullptr)
        return E_OUTOFMEMORY;

    if (Url != nullptr)
        Operation->Url = Url;
    Operation->Flags = Flags;
    Operation->Stream = Stream;
    Operation->Properties = Properties;

    /* Only a URL resolve can be canceled, a byte stream one hands out no cookie */
    hr = MpBeginResolve(Operation, nullptr, Callback, State);
    if (CancelCookie != nullptr)
        *CancelCookie = nullptr;
    Operation->Release();
    return hr;
}

STDAPI
MFCreateSourceResolver(
    _Out_ IMFSourceResolver** ppISourceResolver)
{
    if (ppISourceResolver == nullptr)
        return E_POINTER;

    *ppISourceResolver = new (std::nothrow) MpSourceResolver;
    return *ppISourceResolver != nullptr ? S_OK : E_OUTOFMEMORY;
}

/* The resolver mf.dll and the other in-box modules use, the same as the public one */
EXTERN_C
HRESULT
WINAPI
MFCreateSourceResolverInternal(
    _Out_ IMFSourceResolver** Resolver)
{
    return MFCreateSourceResolver(Resolver);
}

/* Copies a converted URL or path into memory the caller frees with CoTaskMemFree */
static
HRESULT
MpDuplicateString(
    _In_ PCWSTR Text,
    _Outptr_ LPWSTR* Result)
{
    SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);

    *Result = static_cast<LPWSTR>(CoTaskMemAlloc(Size));
    if (*Result == nullptr)
        return E_OUTOFMEMORY;
    memcpy(*Result, Text, Size);
    return S_OK;
}

EXTERN_C
HRESULT
WINAPI
MFCreateURLFromPath(
    _In_ LPCWSTR Path,
    _Outptr_ LPWSTR* Url)
{
    WCHAR Converted[INTERNET_MAX_URL_LENGTH];
    DWORD Length = _countof(Converted);
    HRESULT hr;
    HRESULT Copied;

    if (Path == nullptr || Url == nullptr)
        return E_POINTER;
    *Url = nullptr;

    /* S_FALSE means the path already was a URL, which comes back as it is */
    hr = UrlCreateFromPathW(Path, Converted, &Length, 0);
    if (FAILED(hr))
        return hr;

    Copied = MpDuplicateString(Converted, Url);
    return FAILED(Copied) ? Copied : hr;
}

EXTERN_C
HRESULT
WINAPI
MFCreatePathFromURL(
    _In_ LPCWSTR Url,
    _Outptr_ LPWSTR* Path)
{
    WCHAR Converted[INTERNET_MAX_URL_LENGTH];
    DWORD Length = _countof(Converted);
    HRESULT hr;

    if (Url == nullptr || Path == nullptr)
        return E_POINTER;
    *Path = nullptr;

    hr = PathCreateFromUrlW(Url, Converted, &Length, 0);
    if (FAILED(hr))
        return hr;
    return MpDuplicateString(Converted, Path);
}
