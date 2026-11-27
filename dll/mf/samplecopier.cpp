/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sample copier transform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

/* Passes samples through unchanged, copying them into the caller's sample when it brings one */
class RxSampleCopier final : public IMFTransform
{
public:
    RxSampleCopier()
    {
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~RxSampleCopier()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return MFCreateAttributes(Attributes.Put(), 1);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
        {
            *Object = static_cast<IMFTransform*>(this);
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
    GetStreamLimits(
        _Out_ DWORD* InputMinimum,
        _Out_ DWORD* InputMaximum,
        _Out_ DWORD* OutputMinimum,
        _Out_ DWORD* OutputMaximum) override
    {
        if (InputMinimum == nullptr || InputMaximum == nullptr || OutputMinimum == nullptr || OutputMaximum == nullptr)
            return E_POINTER;
        *InputMinimum = *InputMaximum = *OutputMinimum = *OutputMaximum = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* Inputs,
        _Out_ DWORD* Outputs) override
    {
        if (Inputs == nullptr || Outputs == nullptr)
            return E_POINTER;
        *Inputs = *Outputs = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetStreamIDs(
        _In_ DWORD InputSize,
        _Out_writes_(InputSize) DWORD* InputIds,
        _In_ DWORD OutputSize,
        _Out_writes_(OutputSize) DWORD* OutputIds) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputStreamInfo(
        _In_ DWORD Stream,
        _Out_ MFT_INPUT_STREAM_INFO* Info) override
    {
        RxMfLock Guard(&Lock);

        if (Info == nullptr)
            return E_POINTER;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        *Info = {};
        Info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        Info->cbSize = SampleSize();
        return S_OK;
    }

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD Stream,
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override
    {
        RxMfLock Guard(&Lock);

        if (Info == nullptr)
            return E_POINTER;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        *Info = {};
        Info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES;
        Info->cbSize = SampleSize();
        return S_OK;
    }

    STDMETHODIMP
    GetAttributes(
        _Outptr_ IMFAttributes** Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Attributes.Copy();
        return S_OK;
    }

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD Stream,
        _Outptr_ IMFAttributes** Result) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD Stream,
        _Outptr_ IMFAttributes** Result) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD Stream) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Count,
        _In_ DWORD* Ids) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD Stream,
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override
    {
        return AvailableType(Stream, Index, Type);
    }

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD Stream,
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override
    {
        return AvailableType(Stream, Index, Type);
    }

    STDMETHODIMP
    SetInputType(
        _In_ DWORD Stream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override
    {
        return SetType(Stream, Type, Flags);
    }

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD Stream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override
    {
        return SetType(Stream, Type, Flags);
    }

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD Stream,
        _Outptr_ IMFMediaType** Type) override
    {
        return CurrentType(Stream, Type);
    }

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD Stream,
        _Outptr_ IMFMediaType** Type) override
    {
        return CurrentType(Stream, Type);
    }

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD Stream,
        _Out_ DWORD* Flags) override
    {
        RxMfLock Guard(&Lock);

        if (Flags == nullptr)
            return E_POINTER;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        *Flags = Held.Get() == nullptr ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
        return S_OK;
    }

    STDMETHODIMP
    GetOutputStatus(
        _Out_ DWORD* Flags) override
    {
        RxMfLock Guard(&Lock);

        if (Flags == nullptr)
            return E_POINTER;
        *Flags = Held.Get() != nullptr ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
        return S_OK;
    }

    STDMETHODIMP
    SetOutputBounds(
        _In_ LONGLONG Lower,
        _In_ LONGLONG Upper) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessEvent(
        _In_ DWORD Stream,
        _In_ IMFMediaEvent* Event) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Parameter) override
    {
        RxMfLock Guard(&Lock);

        if (Message == MFT_MESSAGE_COMMAND_FLUSH)
            Held.Reset();
        return S_OK;
    }

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD Stream,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override
    {
        RxMfLock Guard(&Lock);

        if (Sample == nullptr)
            return E_POINTER;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (StreamType.Get() == nullptr)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (Held.Get() != nullptr)
            return MF_E_NOTACCEPTING;
        Held = RxComPtr<IMFSample>(Sample);
        return S_OK;
    }

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD Count,
        _Inout_updates_(Count) MFT_OUTPUT_DATA_BUFFER* Samples,
        _Out_ DWORD* Status) override;

private:
    DWORD
    SampleSize(VOID)
    {
        UINT32 Size = 0;

        if (StreamType.Get() != nullptr)
            StreamType->GetUINT32(MF_MT_SAMPLE_SIZE, &Size);
        return Size;
    }

    HRESULT
    AvailableType(
        _In_ DWORD Stream,
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Result)
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = nullptr;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (StreamType.Get() == nullptr || Index != 0)
            return MF_E_NO_MORE_TYPES;
        *Result = StreamType.Copy();
        return S_OK;
    }

    /* One type serves both sides */
    HRESULT
    SetType(
        _In_ DWORD Stream,
        _In_opt_ IMFMediaType* NewType,
        _In_ DWORD Flags)
    {
        RxMfLock Guard(&Lock);
        DWORD Match = 0;

        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (Held.Get() != nullptr)
            return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        if (NewType != nullptr && StreamType.Get() != nullptr && StreamType->IsEqual(NewType, &Match) != S_OK &&
            !(Match & MF_MEDIATYPE_EQUAL_FORMAT_TYPES))
        {
            return MF_E_INVALIDMEDIATYPE;
        }
        if (Flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;
        StreamType = RxComPtr<IMFMediaType>(NewType);
        return S_OK;
    }

    HRESULT
    CurrentType(
        _In_ DWORD Stream,
        _Outptr_ IMFMediaType** Result)
    {
        RxMfLock Guard(&Lock);

        if (Result == nullptr)
            return E_POINTER;
        *Result = nullptr;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (StreamType.Get() == nullptr)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        *Result = StreamType.Copy();
        return S_OK;
    }

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFAttributes> Attributes;
    RxComPtr<IMFMediaType> StreamType;
    RxComPtr<IMFSample> Held;
};

STDMETHODIMP
RxSampleCopier::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD Count,
    _Inout_updates_(Count) MFT_OUTPUT_DATA_BUFFER* Samples,
    _Out_ DWORD* Status)
{
    RxComPtr<IMFMediaBuffer> Source;
    RxComPtr<IMFMediaBuffer> Target;
    RxComPtr<IMFSample> Sample;
    BYTE* From = nullptr;
    BYTE* To = nullptr;
    DWORD Length = 0;
    DWORD Capacity = 0;
    LONGLONG Time;
    HRESULT hr;

    if (Samples == nullptr || Status == nullptr)
        return E_POINTER;
    if (Count != 1)
        return E_INVALIDARG;
    *Status = 0;

    {
        RxMfLock Guard(&Lock);

        Sample = Held;
        Held.Reset();
    }
    if (Sample.Get() == nullptr)
        return MF_E_TRANSFORM_NEED_MORE_INPUT;

    if (Samples[0].pSample == nullptr)
    {
        Samples[0].pSample = Sample.Copy();
        Samples[0].dwStatus = 0;
        return S_OK;
    }

    hr = Sample->ConvertToContiguousBuffer(Source.Put());
    if (SUCCEEDED(hr))
        hr = Samples[0].pSample->ConvertToContiguousBuffer(Target.Put());
    if (SUCCEEDED(hr))
        hr = Source->Lock(&From, nullptr, &Length);
    if (FAILED(hr))
        return hr;
    hr = Target->Lock(&To, &Capacity, nullptr);
    if (SUCCEEDED(hr))
    {
        if (Capacity < Length)
            hr = MF_E_BUFFERTOOSMALL;
        else
            memcpy(To, From, Length);
        Target->Unlock();
    }
    Source->Unlock();
    if (FAILED(hr))
        return hr;

    Target->SetCurrentLength(Length);
    Sample->CopyAllItems(Samples[0].pSample);
    if (SUCCEEDED(Sample->GetSampleTime(&Time)))
        Samples[0].pSample->SetSampleTime(Time);
    if (SUCCEEDED(Sample->GetSampleDuration(&Time)))
        Samples[0].pSample->SetSampleDuration(Time);
    Samples[0].dwStatus = 0;
    return S_OK;
}

HRESULT
WINAPI
MFCreateSampleCopierMFT(
    _Outptr_ IMFTransform** Transform)
{
    RxSampleCopier* Created;
    HRESULT hr;

    if (Transform == nullptr)
        return E_POINTER;
    *Transform = nullptr;

    Created = new (std::nothrow) RxSampleCopier();
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Transform = Created;
    return S_OK;
}
