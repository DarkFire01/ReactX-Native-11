/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The H.264 encoder transform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "avcencoder.hpp"

/* Every ICodecAPI property the transform supports, in the order IsSupported reports them */
enum MHE_PROPERTY
{
    MheRateControlMode,
    MheQuality,
    MheQualityVsSpeed,
    MheMeanBitRate,
    MheMaxBitRate,
    MheBufferSize,
    MheLowLatency,
    MheCabac,
    MheContentType,
    MheWorkerThreads,
    MheEncodeQp,
    MheMinQp,
    MheForceKeyFrame,
    MheSpsId,
    MhePpsId,
    MheAdaptiveMode,
    MheScenarioInfo,
    MheIntraRefresh,
    MheLowPower,
    MheSelectLayer,
    MheTemporalLayers,
    MheFrameTypeQp,
    MheSliceMode,
    MheSliceSize,
    MheSliceGeneration,
    MheMaxRefFrames,
    MheMeanAbsoluteDifference,
    MheMaxQp,
    MheLtrBufferControl,
    MheMarkLtrFrame,
    MheUseLtrFrame,
    MheRoiEnabled,
    MheDirtyRectEnabled,
    MheGopSize,
    MheBFrames,
    MheFeatureMapFlags,
    MheNoInputCopy,
    MheChromaEncodeMode,
    MhePropertyCount,
};

extern LONG MheObjectCount;

class MheEncoderTransform final : public IMFTransform,
                                  public ICodecAPI,
                                  public IMFRealTimeClientEx,
                                  public IMFAttributes
{
public:
    static
    HRESULT
    CreateInstance(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object);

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
        _In_ DWORD StreamId,
        _Out_ MFT_INPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD StreamId,
        _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetAttributes(
        _COM_Outptr_ IMFAttributes** Result) override;

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD StreamId,
        _COM_Outptr_ IMFAttributes** Result) override;

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD StreamId,
        _COM_Outptr_ IMFAttributes** Result) override;

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD StreamId) override;

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Streams,
        _In_ DWORD* StreamIds) override;

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD StreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD StreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetInputType(
        _In_ DWORD StreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD StreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD StreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD StreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD StreamId,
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
        _In_ DWORD StreamId,
        _In_ IMFMediaEvent* Event) override;

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Parameter) override;

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD StreamId,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD OutputBufferCount,
        _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
        _Out_ DWORD* Status) override;

    /* ICodecAPI */
    STDMETHODIMP
    IsSupported(
        _In_ const GUID* Api) override;

    STDMETHODIMP
    IsModifiable(
        _In_ const GUID* Api) override;

    STDMETHODIMP
    GetParameterRange(
        _In_ const GUID* Api,
        _Out_ VARIANT* ValueMin,
        _Out_ VARIANT* ValueMax,
        _Out_ VARIANT* SteppingDelta) override;

    STDMETHODIMP
    GetParameterValues(
        _In_ const GUID* Api,
        _Outptr_result_buffer_all_(*ValuesCount) VARIANT** ValueList,
        _Out_ ULONG* ValuesCount) override;

    STDMETHODIMP
    GetDefaultValue(
        _In_ const GUID* Api,
        _Out_ VARIANT* Value) override;

    STDMETHODIMP
    GetValue(
        _In_ const GUID* Api,
        _Out_ VARIANT* Value) override;

    STDMETHODIMP
    SetValue(
        _In_ const GUID* Api,
        _In_ VARIANT* Value) override;

    STDMETHODIMP
    RegisterForEvent(
        _In_ const GUID* Api,
        _In_ LONG_PTR UserData) override;

    STDMETHODIMP
    UnregisterForEvent(
        _In_ const GUID* Api) override;

    STDMETHODIMP
    SetAllDefaults(VOID) override;

    STDMETHODIMP
    SetValueWithNotify(
        _In_ const GUID* Api,
        _In_ VARIANT* Value,
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
        _Out_ ULONG* ChangedParamCount) override;

    STDMETHODIMP
    SetAllDefaultsWithNotify(
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
        _Out_ ULONG* ChangedParamCount) override;

    STDMETHODIMP
    GetAllSettings(
        _In_ IStream* Stream) override;

    STDMETHODIMP
    SetAllSettings(
        _In_ IStream* Stream) override;

    STDMETHODIMP
    SetAllSettingsWithNotify(
        _In_ IStream* Stream,
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
        _Out_ ULONG* ChangedParamCount) override;

    /* IMFRealTimeClientEx */
    STDMETHODIMP
    UnregisterThreads(VOID) override;

    STDMETHODIMP
    RegisterThreadsEx(
        _Inout_ DWORD* TaskIndex,
        _In_ LPCWSTR ClassName,
        _In_ LONG BasePriority) override;

    STDMETHODIMP
    SetWorkQueueEx(
        _In_ DWORD WorkQueueId,
        _In_ LONG WorkItemBasePriority) override;

    /* IMFAttributes, the same store GetAttributes hands out */
    STDMETHODIMP
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes->GetItem(Key, Value);
    }

    STDMETHODIMP
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type) override
    {
        return Attributes->GetItemType(Key, Type);
    }

    STDMETHODIMP
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result) override
    {
        return Attributes->CompareItem(Key, Value, Result);
    }

    STDMETHODIMP
    Compare(
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result) override
    {
        return Attributes->Compare(Theirs, MatchType, Result);
    }

    STDMETHODIMP
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value) override
    {
        return Attributes->GetUINT32(Key, Value);
    }

    STDMETHODIMP
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value) override
    {
        return Attributes->GetUINT64(Key, Value);
    }

    STDMETHODIMP
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value) override
    {
        return Attributes->GetDouble(Key, Value);
    }

    STDMETHODIMP
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value) override
    {
        return Attributes->GetGUID(Key, Value);
    }

    STDMETHODIMP
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length) override
    {
        return Attributes->GetStringLength(Key, Length);
    }

    STDMETHODIMP
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(BufferSize) LPWSTR Value,
        _In_ UINT32 BufferSize,
        _Inout_opt_ UINT32* Length) override
    {
        return Attributes->GetString(Key, Value, BufferSize, Length);
    }

    STDMETHODIMP
    GetAllocatedString(
        _In_ REFGUID Key,
        _Outptr_ LPWSTR* Value,
        _Out_ UINT32* Length) override
    {
        return Attributes->GetAllocatedString(Key, Value, Length);
    }

    STDMETHODIMP
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size) override
    {
        return Attributes->GetBlobSize(Key, Size);
    }

    STDMETHODIMP
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(BufferSize) UINT8* Buffer,
        _In_ UINT32 BufferSize,
        _Inout_opt_ UINT32* Size) override
    {
        return Attributes->GetBlob(Key, Buffer, BufferSize, Size);
    }

    STDMETHODIMP
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Outptr_ UINT8** Buffer,
        _Out_ UINT32* Size) override
    {
        return Attributes->GetAllocatedBlob(Key, Buffer, Size);
    }

    STDMETHODIMP
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override
    {
        return Attributes->GetUnknown(Key, Riid, Object);
    }

    STDMETHODIMP
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value) override
    {
        return Attributes->SetItem(Key, Value);
    }

    STDMETHODIMP
    DeleteItem(
        _In_ REFGUID Key) override
    {
        return Attributes->DeleteItem(Key);
    }

    STDMETHODIMP
    DeleteAllItems(VOID) override
    {
        return Attributes->DeleteAllItems();
    }

    STDMETHODIMP
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value) override
    {
        return Attributes->SetUINT32(Key, Value);
    }

    STDMETHODIMP
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value) override
    {
        return Attributes->SetUINT64(Key, Value);
    }

    STDMETHODIMP
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value) override
    {
        return Attributes->SetDouble(Key, Value);
    }

    STDMETHODIMP
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value) override
    {
        return Attributes->SetGUID(Key, Value);
    }

    STDMETHODIMP
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value) override
    {
        return Attributes->SetString(Key, Value);
    }

    STDMETHODIMP
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(BufferSize) const UINT8* Buffer,
        _In_ UINT32 BufferSize) override
    {
        return Attributes->SetBlob(Key, Buffer, BufferSize);
    }

    STDMETHODIMP
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Unknown) override
    {
        return Attributes->SetUnknown(Key, Unknown);
    }

    STDMETHODIMP
    LockStore(VOID) override
    {
        return Attributes->LockStore();
    }

    STDMETHODIMP
    UnlockStore(VOID) override
    {
        return Attributes->UnlockStore();
    }

    STDMETHODIMP
    GetCount(
        _Out_ UINT32* Items) override
    {
        return Attributes->GetCount(Items);
    }

    STDMETHODIMP
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value) override
    {
        return Attributes->GetItemByIndex(Index, Key, Value);
    }

    STDMETHODIMP
    CopyAllItems(
        _In_ IMFAttributes* Destination) override
    {
        return Attributes->CopyAllItems(Destination);
    }

private:
    MheEncoderTransform();
    ~MheEncoderTransform();

    HRESULT
    Initialize();

    INT
    FindProperty(
        _In_ const GUID* Api) const;

    /* Builds the stream settings from the output type and the properties */
    HRESULT
    BuildSettings(
        _In_ IMFMediaType* Type,
        _Out_ AVC_SETTINGS* Result) const;

    /* Pushes the properties that may change while streaming into the encoder */
    VOID
    ApplyRuntimeProperties();

    HRESULT
    CopyInputFrame(
        _In_ IMFSample* Sample,
        _Out_ std::unique_ptr<AvcPicture>& Picture);

    UINT
    DefaultQp() const;

    UINT
    GetEffectiveBFrames() const;

    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;
    IMFAttributes* Attributes = nullptr;
    IMFMediaType* InputType = nullptr;
    IMFMediaType* OutputType = nullptr;
    BOOLEAN IsConfigured = FALSE;
    BOOLEAN IsStreaming = FALSE;
    BOOLEAN IsEncoderStarted = FALSE;
    BOOLEAN IsForceKeyPending = FALSE;

    UINT64 Values[MhePropertyCount] = {};
    BOOLEAN HasValue[MhePropertyCount] = {};
    BOOLEAN WasSet[MhePropertyCount] = {};

    AVC_SETTINGS Settings = {};
    GUID InputSubtype = {};
    UINT InputStride = 0;
    AvcEncoder Encoder;
    std::deque<AVC_SAMPLE> Pending;
};
