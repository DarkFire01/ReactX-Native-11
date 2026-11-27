/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Synchronous one in, one out transform shared by the decoders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

class AudTransform : public IMFTransform, public IMFAttributes
{
public:
    HRESULT
    InitializeBase(
        _In_ UINT32 AttributeCount);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFTransform */
    STDMETHODIMP
    GetStreamLimits(
        _Out_ DWORD* InputMinimum,
        _Out_ DWORD* InputMaximum,
        _Out_ DWORD* OutputMinimum,
        _Out_ DWORD* OutputMaximum) override;

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* InputStreams,
        _Out_ DWORD* OutputStreams) override;

    STDMETHODIMP
    GetStreamIDs(
        _In_ DWORD InputIdArraySize,
        _Out_writes_(InputIdArraySize) DWORD* InputIds,
        _In_ DWORD OutputIdArraySize,
        _Out_writes_(OutputIdArraySize) DWORD* OutputIds) override;

    STDMETHODIMP
    GetInputStreamInfo(
        _In_ DWORD InputStreamId,
        _Out_ MFT_INPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD OutputStreamId,
        _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetAttributes(
        _COM_Outptr_ IMFAttributes** Store) override;

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD InputStreamId,
        _COM_Outptr_ IMFAttributes** Store) override;

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD OutputStreamId,
        _COM_Outptr_ IMFAttributes** Store) override;

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD StreamId) override;

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Streams,
        _In_ DWORD* StreamIds) override;

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD InputStreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD OutputStreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetInputType(
        _In_ DWORD InputStreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD OutputStreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD InputStreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD OutputStreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD InputStreamId,
        _Out_ DWORD* Flags) override;

    STDMETHODIMP
    GetOutputStatus(
        _Out_ DWORD* Flags) override;

    STDMETHODIMP
    SetOutputBounds(
        _In_ LONGLONG LowerBound,
        _In_ LONGLONG UpperBound) override;

    STDMETHODIMP
    ProcessEvent(
        _In_ DWORD InputStreamId,
        _In_ IMFMediaEvent* Event) override;

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Param) override;

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD InputStreamId,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD OutputBufferCount,
        _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
        _Out_ DWORD* Status) override;

    /* IMFAttributes, forwarded to the transform's attribute store */
    STDMETHODIMP
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value) override;

    STDMETHODIMP
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type) override;

    STDMETHODIMP
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result) override;

    STDMETHODIMP
    Compare(
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result) override;

    STDMETHODIMP
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value) override;

    STDMETHODIMP
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value) override;

    STDMETHODIMP
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value) override;

    STDMETHODIMP
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value) override;

    STDMETHODIMP
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length) override;

    STDMETHODIMP
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(Size) LPWSTR Value,
        _In_ UINT32 Size,
        _Inout_opt_ UINT32* Length) override;

    STDMETHODIMP
    GetAllocatedString(
        _In_ REFGUID Key,
        _Out_ LPWSTR* Value,
        _Out_ UINT32* Length) override;

    STDMETHODIMP
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size) override;

    STDMETHODIMP
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(Size) UINT8* Buffer,
        _In_ UINT32 Size,
        _Inout_opt_ UINT32* BlobSize) override;

    STDMETHODIMP
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Out_ UINT8** Buffer,
        _Out_ UINT32* Size) override;

    STDMETHODIMP
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

    STDMETHODIMP
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value) override;

    STDMETHODIMP
    DeleteItem(
        _In_ REFGUID Key) override;

    STDMETHODIMP
    DeleteAllItems(VOID) override;

    STDMETHODIMP
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value) override;

    STDMETHODIMP
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value) override;

    STDMETHODIMP
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value) override;

    STDMETHODIMP
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value) override;

    STDMETHODIMP
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value) override;

    STDMETHODIMP
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(Size) const UINT8* Buffer,
        _In_ UINT32 Size) override;

    STDMETHODIMP
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Unknown) override;

    STDMETHODIMP
    LockStore(VOID) override;

    STDMETHODIMP
    UnlockStore(VOID) override;

    STDMETHODIMP
    GetCount(
        _Out_ UINT32* Items) override;

    STDMETHODIMP
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value) override;

    STDMETHODIMP
    CopyAllItems(
        _In_ IMFAttributes* Destination) override;

protected:
    AudTransform();

    virtual
    ~AudTransform();

    /* Every hook below runs with the transform lock held */
    virtual
    HRESULT
    GetInputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) = 0;

    /* Only called once an input type is set */
    virtual
    HRESULT
    GetOutputTypeAt(
        _In_ DWORD Index,
        _COM_Outptr_ IMFMediaType** Type) = 0;

    virtual
    HRESULT
    CheckInputType(
        _In_ IMFMediaType* Type) = 0;

    virtual
    HRESULT
    CheckOutputType(
        _In_ IMFMediaType* Type) = 0;

    /* The current types changed; either may now be null */
    virtual
    VOID
    OnTypesChanged(
        _In_ BOOLEAN IsInputChange) = 0;

    virtual
    VOID
    FillInputInfo(
        _Out_ MFT_INPUT_STREAM_INFO* Info) = 0;

    virtual
    VOID
    FillOutputInfo(
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) = 0;

    /* Consumes Pending as needed; MF_E_TRANSFORM_NEED_MORE_INPUT when nothing is ready */
    virtual
    HRESULT
    Produce(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Buffer) = 0;

    virtual
    VOID
    OnFlush() = 0;

    virtual
    VOID
    OnDrain() = 0;

    /* Called when streaming starts or ends, so the codec state is fresh */
    virtual
    VOID
    OnStreamBoundary()
    {
    }

    /* Copies the attributes of Type into a new type */
    static
    HRESULT
    CloneType(
        _In_ IMFMediaType* Type,
        _COM_Outptr_ IMFMediaType** Clone);

    SRWLOCK Lock = SRWLOCK_INIT;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFMediaType> InputType;
    ComPtr<IMFMediaType> OutputType;
    ComPtr<IMFSample> Pending;

private:
    LONG RefCount = 1;
};

/* Allocation helper for the decoders' class objects */
template <typename T>
HRESULT
AudCreateTransform(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    T* Transform;
    HRESULT hr;

    *Object = nullptr;
    Transform = new (std::nothrow) T();
    if (Transform == nullptr)
        return E_OUTOFMEMORY;

    hr = Transform->Initialize();
    if (SUCCEEDED(hr))
        hr = Transform->QueryInterface(Riid, Object);

    Transform->Release();
    return hr;
}

/* Writes interleaved samples into the first buffer of Sample as 32 bit float or 16 bit PCM */
HRESULT
AudWritePcm(
    _In_ IMFSample* Sample,
    _In_reads_(Frames * Channels) const float* Samples,
    _In_ UINT32 Frames,
    _In_ UINT32 Channels,
    _In_ BOOLEAN IsFloat);

/* Rounds Frames at Rate to 100 ns units */
LONGLONG
AudFramesToTime(
    _In_ UINT64 Frames,
    _In_ UINT32 Rate);

/* Fills a PCM or float audio type the way the decoders offer them */
HRESULT
AudMakePcmType(
    _In_ BOOLEAN IsFloat,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 ChannelMask,
    _In_ BOOLEAN PreferWaveFormatEx,
    _COM_Outptr_ IMFMediaType** Type);
