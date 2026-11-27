/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Asynchronous reads and writes shared by the byte streams
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* One queued read or write, run on the I/O work queue */
class MpStreamIo final : public IMFAsyncCallback
{
public:
    MpStreamIo(
        _In_ IUnknown* Owner,
        _In_ MpStreamIoTarget* Target,
        _In_ BOOLEAN Write,
        _In_ QWORD Offset,
        _In_ BYTE* Buffer,
        _In_ ULONG Length,
        _In_ IMFAsyncResult* Result) :
        RefCount(1), Owner(Owner), Target(Target), Write(Write), Offset(Offset), Buffer(Buffer), Length(Length),
        Result(Result)
    {
    }

    RX_DECLARE_IUNKNOWN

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
        _In_ IMFAsyncResult* WorkResult) override;

private:
    ~MpStreamIo() = default;

    LONG RefCount;
    RxComPtr<IUnknown> Owner;
    MpStreamIoTarget* Target;
    BOOLEAN Write;
    QWORD Offset;
    BYTE* Buffer;
    ULONG Length;
    RxComPtr<IMFAsyncResult> Result;
};

RX_IMPLEMENT_REFCOUNT(MpStreamIo)

HRESULT
STDMETHODCALLTYPE
MpStreamIo::QueryInterface(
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

HRESULT
STDMETHODCALLTYPE
MpStreamIo::Invoke(
    _In_ IMFAsyncResult* WorkResult)
{
    RTWQASYNCRESULT* Completion;
    ULONG Done = 0;
    HRESULT hr;

    UNREFERENCED_PARAMETER(WorkResult);

    if (Write)
        hr = Target->WriteAt(Offset, Buffer, Length, &Done);
    else
        hr = Target->ReadAt(Offset, Buffer, Length, &Done);

    /* The byte count rides in the public part of the result rtworkq hands out */
    Completion = reinterpret_cast<RTWQASYNCRESULT*>(Result.Get());
    Completion->dwBytesTransferred = Done;
    Result->SetStatus(hr);
    RtwqInvokeCallback(reinterpret_cast<IRtwqAsyncResult*>(Result.Get()));
    return S_OK;
}

HRESULT
MpQueueStreamIo(
    _In_ IUnknown* Owner,
    _In_ MpStreamIoTarget* Target,
    _In_ BOOLEAN Write,
    _In_ QWORD Offset,
    _In_ BYTE* Buffer,
    _In_ ULONG Length,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    IRtwqAsyncResult* Result;
    MpStreamIo* Io;
    HRESULT hr;

    hr = RtwqCreateAsyncResult(nullptr, reinterpret_cast<IRtwqAsyncCallback*>(Callback), State, &Result);
    if (FAILED(hr))
        return hr;

    Io = new (std::nothrow) MpStreamIo(Owner, Target, Write, Offset, Buffer, Length,
                                       reinterpret_cast<IMFAsyncResult*>(Result));
    Result->Release();
    if (Io == nullptr)
        return E_OUTOFMEMORY;

    hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_IO, 0, Io, nullptr);
    Io->Release();
    return hr;
}

HRESULT
MpEndStreamIo(
    _In_opt_ IMFAsyncResult* Result,
    _Out_opt_ ULONG* Done)
{
    if (Result == nullptr || Done == nullptr)
        return E_INVALIDARG;

    *Done = reinterpret_cast<RTWQASYNCRESULT*>(Result)->dwBytesTransferred;
    return Result->GetStatus();
}
