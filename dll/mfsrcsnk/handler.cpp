/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Byte stream handlers that open the container readers as media sources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

/* One BeginCreateObject in flight; it doubles as the cancel cookie */
class SsCreateRequest final : public IUnknown
{
public:
    SsCreateRequest(
        _In_ IMFByteStream* Stream,
        _In_ SsOpenFunction Open) : Stream(Stream), Open(Open)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown))
        {
            *Object = static_cast<IUnknown*>(this);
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

    RxComPtr<IMFByteStream> Stream;
    SsOpenFunction Open;
    RxComPtr<IMFMediaSource> Source;
    volatile LONG Cancelled = 0;

private:
    LONG RefCount = 1;
};

class SsByteStreamHandler final : public IMFByteStreamHandler, public IMFAsyncCallback
{
public:
    SsByteStreamHandler(
        _In_ SsOpenFunction Open,
        _In_ QWORD MaxBytes) : Open(Open), MaxBytes(MaxBytes)
    {
        SsModuleLock();
    }

    ~SsByteStreamHandler()
    {
        SsModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFByteStreamHandler))
            *Object = static_cast<IMFByteStreamHandler*>(this);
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
    BeginCreateObject(
        _In_ IMFByteStream* ByteStream,
        _In_opt_ LPCWSTR Url,
        _In_ DWORD Flags,
        _In_opt_ IPropertyStore* Properties,
        _Outptr_opt_ IUnknown** CancelCookie,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        RxComPtr<IMFAsyncResult> Caller;
        SsCreateRequest* Request;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Url);
        UNREFERENCED_PARAMETER(Properties);

        if (CancelCookie != nullptr)
            *CancelCookie = nullptr;
        if (ByteStream == nullptr || Callback == nullptr)
            return E_INVALIDARG;
        if ((Flags & MF_RESOLUTION_MEDIASOURCE) == 0)
            return E_INVALIDARG;

        Request = new (std::nothrow) SsCreateRequest(ByteStream, Open);
        if (Request == nullptr)
            return E_OUTOFMEMORY;

        hr = MFCreateAsyncResult(Request, Callback, State, Caller.Put());
        if (SUCCEEDED(hr))
            hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, this, Caller.Get());
        if (SUCCEEDED(hr) && CancelCookie != nullptr)
            *CancelCookie = Request;
        else
            Request->Release();
        return hr;
    }

    STDMETHODIMP
    EndCreateObject(
        _In_ IMFAsyncResult* Result,
        _Out_ MF_OBJECT_TYPE* ObjectType,
        _Outptr_ IUnknown** Object) override
    {
        RxComPtr<IUnknown> Holder;
        SsCreateRequest* Request;
        HRESULT hr;

        if (ObjectType == nullptr || Object == nullptr)
            return E_POINTER;
        *ObjectType = MF_OBJECT_INVALID;
        *Object = nullptr;
        if (Result == nullptr)
            return E_INVALIDARG;

        hr = Result->GetStatus();
        if (FAILED(hr))
            return hr;
        hr = Result->GetObject(Holder.Put());
        if (FAILED(hr))
            return hr;

        Request = static_cast<SsCreateRequest*>(Holder.Get());
        if (Request->Source.Get() == nullptr)
            return E_UNEXPECTED;
        *Object = Request->Source.Copy();
        *ObjectType = MF_OBJECT_MEDIASOURCE;
        return S_OK;
    }

    STDMETHODIMP
    CancelObjectCreation(
        _In_ IUnknown* CancelCookie) override
    {
        if (CancelCookie == nullptr)
            return E_INVALIDARG;
        InterlockedExchange(&static_cast<SsCreateRequest*>(CancelCookie)->Cancelled, 1);
        return S_OK;
    }

    STDMETHODIMP
    GetMaxNumberOfBytesRequiredForResolution(
        _Out_ QWORD* Bytes) override
    {
        if (Bytes == nullptr)
            return E_POINTER;
        *Bytes = MaxBytes;
        return S_OK;
    }

    /* IMFAsyncCallback: opens the container on a work queue thread */
    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        UNREFERENCED_PARAMETER(Flags);
        UNREFERENCED_PARAMETER(Queue);
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        std::unique_ptr<SsDemuxer> Demuxer;
        RxComPtr<IMFAsyncResult> Caller;
        RxComPtr<IUnknown> Holder;
        SsCreateRequest* Request;
        HRESULT hr;

        hr = Result->GetState(reinterpret_cast<IUnknown**>(Caller.Put()));
        if (FAILED(hr))
            return hr;
        Caller->GetObject(Holder.Put());
        Request = static_cast<SsCreateRequest*>(Holder.Get());

        if (Request->Cancelled)
            hr = MF_E_OPERATION_CANCELLED;
        else
            hr = Request->Open(Request->Stream.Get(), Demuxer);
        if (SUCCEEDED(hr))
            hr = SsCreateMediaSource(Demuxer, Request->Source.Put());
        if (FAILED(hr))
            RX_TRACE(L"media source creation failed 0x%08lX", hr);

        Request->Stream.Reset();
        Caller->SetStatus(hr);
        return MFInvokeCallback(Caller.Get());
    }

private:
    LONG RefCount = 1;
    SsOpenFunction Open;
    QWORD MaxBytes;
};

HRESULT
SsCreateByteStreamHandler(
    _In_ SsOpenFunction Open,
    _In_ QWORD MaxBytesForResolution,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    SsByteStreamHandler* Handler;
    HRESULT hr;

    *Object = nullptr;
    Handler = new (std::nothrow) SsByteStreamHandler(Open, MaxBytesForResolution);
    if (Handler == nullptr)
        return E_OUTOFMEMORY;
    hr = Handler->QueryInterface(Riid, Object);
    Handler->Release();
    return hr;
}
