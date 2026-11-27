/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfreadwrite.dll entry points and class factory
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfreadwrite.hpp"

extern const WCHAR RxTraceModule[] = L"mfreadwrite";

static LONG RwLockCount;

VOID
RwModuleLock(VOID)
{
    InterlockedIncrement(&RwLockCount);
}

VOID
RwModuleUnlock(VOID)
{
    InterlockedDecrement(&RwLockCount);
}

/* IMFReadWriteClassFactory, which is also its own class factory */
class RwClassFactory final : public IMFReadWriteClassFactory, public IClassFactory
{
public:
    RwClassFactory()
    {
        RwModuleLock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFReadWriteClassFactory))
            *Object = static_cast<IMFReadWriteClassFactory*>(this);
        else if (Riid == __uuidof(IClassFactory))
            *Object = static_cast<IClassFactory*>(this);
        else
        {
            *Object = nullptr;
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
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    CreateInstanceFromURL(
        _In_ REFCLSID Clsid,
        _In_opt_ LPCWSTR Url,
        _In_opt_ IMFAttributes* Attributes,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (IsEqualCLSID(Clsid, CLSID_MFSourceReader))
            return RwCreateSourceReaderFromUrl(Url, Attributes, Riid, Object);
        if (IsEqualCLSID(Clsid, CLSID_MFSinkWriter))
            return RwCreateSinkWriterFromUrl(Url, nullptr, Attributes, Riid, Object);
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    STDMETHODIMP
    CreateInstanceFromObject(
        _In_ REFCLSID Clsid,
        _In_ IUnknown* Unknown,
        _In_opt_ IMFAttributes* Attributes,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override
    {
        RxComPtr<IMFMediaSink> Sink;
        RxComPtr<IMFByteStream> ByteStream;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;

        if (IsEqualCLSID(Clsid, CLSID_MFSourceReader))
            return RwCreateSourceReaderFromObject(Unknown, Attributes, Riid, Object);
        if (!IsEqualCLSID(Clsid, CLSID_MFSinkWriter))
            return CLASS_E_CLASSNOTAVAILABLE;

        if (Unknown == nullptr)
            return E_INVALIDARG;
        if (SUCCEEDED(Unknown->QueryInterface(IID_PPV_ARGS(Sink.Put()))))
            return RwCreateSinkWriterFromSink(Sink.Get(), Attributes, Riid, Object);
        if (SUCCEEDED(Unknown->QueryInterface(IID_PPV_ARGS(ByteStream.Put()))))
            return RwCreateSinkWriterFromUrl(nullptr, ByteStream.Get(), Attributes, Riid, Object);
        return E_INVALIDARG;
    }

    STDMETHODIMP
    CreateInstance(
        _In_opt_ IUnknown* Outer,
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        RwClassFactory* Factory;
        HRESULT hr;

        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        if (Outer != nullptr)
            return CLASS_E_NOAGGREGATION;

        Factory = new (std::nothrow) RwClassFactory();
        if (Factory == nullptr)
            return E_OUTOFMEMORY;
        hr = static_cast<IMFReadWriteClassFactory*>(Factory)->QueryInterface(Riid, Object);
        static_cast<IMFReadWriteClassFactory*>(Factory)->Release();
        return hr;
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            RwModuleLock();
        else
            RwModuleUnlock();
        return S_OK;
    }

private:
    ~RwClassFactory()
    {
        RwModuleUnlock();
    }

    LONG RefCount = 1;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RwClassFactory* Factory;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (!IsEqualCLSID(Clsid, CLSID_MFReadWriteClassFactory))
        return CLASS_E_CLASSNOTAVAILABLE;

    Factory = new (std::nothrow) RwClassFactory();
    if (Factory == nullptr)
        return E_OUTOFMEMORY;
    hr = static_cast<IClassFactory*>(Factory)->QueryInterface(Riid, Object);
    static_cast<IClassFactory*>(Factory)->Release();
    return hr;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return RwLockCount == 0 ? S_OK : S_FALSE;
}

STDAPI
MFCreateSourceReaderFromURL(
    _In_ LPCWSTR Url,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ IMFSourceReader** Reader)
{
    return RwCreateSourceReaderFromUrl(Url, Attributes, __uuidof(IMFSourceReader), reinterpret_cast<void**>(Reader));
}

STDAPI
MFCreateSourceReaderFromByteStream(
    _In_ IMFByteStream* ByteStream,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ IMFSourceReader** Reader)
{
    return RwCreateSourceReaderFromObject(ByteStream, Attributes, __uuidof(IMFSourceReader),
                                          reinterpret_cast<void**>(Reader));
}

STDAPI
MFCreateSourceReaderFromMediaSource(
    _In_ IMFMediaSource* MediaSource,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ IMFSourceReader** Reader)
{
    if (Reader == nullptr)
        return E_POINTER;
    *Reader = nullptr;
    if (MediaSource == nullptr)
        return E_INVALIDARG;
    return RwCreateSourceReader(MediaSource, FALSE, Attributes, __uuidof(IMFSourceReader),
                                reinterpret_cast<void**>(Reader));
}

STDAPI
MFCreateSinkWriterFromURL(
    _In_opt_ LPCWSTR Url,
    _In_opt_ IMFByteStream* ByteStream,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ IMFSinkWriter** Writer)
{
    return RwCreateSinkWriterFromUrl(Url, ByteStream, Attributes, __uuidof(IMFSinkWriter),
                                     reinterpret_cast<void**>(Writer));
}

STDAPI
MFCreateSinkWriterFromMediaSink(
    _In_ IMFMediaSink* MediaSink,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ IMFSinkWriter** Writer)
{
    if (Writer == nullptr)
        return E_POINTER;
    *Writer = nullptr;
    if (MediaSink == nullptr)
        return E_INVALIDARG;
    return RwCreateSinkWriterFromSink(MediaSink, Attributes, __uuidof(IMFSinkWriter), reinterpret_cast<void**>(Writer));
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
