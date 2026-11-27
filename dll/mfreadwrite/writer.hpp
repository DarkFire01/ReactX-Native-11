/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sink writer declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfreadwrite.hpp"

#include <memory>
#include <string>

enum class RwWriterItemKind
{
    Sample,
    Marker,
    Tick,
    Segment,
};

/* A sample or marker waiting for its turn at the stream sink */
struct RwWriterItem
{
    RwWriterItemKind Kind = RwWriterItemKind::Sample;
    RxComPtr<IMFSample> Sample;
    LONGLONG Time = 0;
    PVOID Context = nullptr;
};

struct RwWriterStream
{
    /* What the application asked to write, what it feeds in, and what the sink gets */
    RxComPtr<IMFMediaType> Target;
    RxComPtr<IMFMediaType> Input;
    RxComPtr<IMFMediaType> SinkType;
    RxComPtr<IMFStreamSink> StreamSink;
    RwTransformChain Chain;
    std::deque<RwWriterItem> Pending;
    MF_SINK_WRITER_STATISTICS Statistics = {};
    GUID Major = GUID_NULL;
    LONG Requests = 0;
    LONG Fences = 0;
    SIZE_T PendingSamples = 0;
    BOOLEAN Discontinuity = FALSE;
};

enum class RwWriterState
{
    Created,
    Writing,
    Finalizing,
    Finalized,
};

class RwSinkWriter final : public IMFSinkWriterEx
{
public:
    RwSinkWriter();

    HRESULT
    InitializeFromUrl(
        _In_opt_z_ LPCWSTR Url,
        _In_opt_ IMFByteStream* Stream,
        _In_opt_ IMFAttributes* Attributes);

    HRESULT
    InitializeFromSink(
        _In_ IMFMediaSink* MediaSink,
        _In_opt_ IMFAttributes* Attributes);

    ULONG
    InternalAddRef(VOID)
    {
        return InterlockedIncrement(&InternalRefs);
    }

    ULONG
    InternalRelease(VOID);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    /* IMFSinkWriter */
    STDMETHODIMP
    AddStream(
        _In_ IMFMediaType* TargetType,
        _Out_ DWORD* StreamIndex) override;

    STDMETHODIMP
    SetInputMediaType(
        _In_ DWORD StreamIndex,
        _In_ IMFMediaType* InputType,
        _In_opt_ IMFAttributes* EncodingParameters) override;

    STDMETHODIMP
    BeginWriting(VOID) override;

    STDMETHODIMP
    WriteSample(
        _In_ DWORD StreamIndex,
        _In_ IMFSample* Sample) override;

    STDMETHODIMP
    SendStreamTick(
        _In_ DWORD StreamIndex,
        _In_ LONGLONG Timestamp) override;

    STDMETHODIMP
    PlaceMarker(
        _In_ DWORD StreamIndex,
        _In_ LPVOID Context) override;

    STDMETHODIMP
    NotifyEndOfSegment(
        _In_ DWORD StreamIndex) override;

    STDMETHODIMP
    Flush(
        _In_ DWORD StreamIndex) override;

    STDMETHODIMP
    Finalize(VOID) override;

    STDMETHODIMP
    GetServiceForStream(
        _In_ DWORD StreamIndex,
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

    STDMETHODIMP
    GetStatistics(
        _In_ DWORD StreamIndex,
        _Out_ MF_SINK_WRITER_STATISTICS* Statistics) override;

    /* IMFSinkWriterEx */
    STDMETHODIMP
    GetTransformForStream(
        _In_ DWORD StreamIndex,
        _In_ DWORD TransformIndex,
        _Out_opt_ GUID* Category,
        _COM_Outptr_ IMFTransform** Transform) override;

private:
    ~RwSinkWriter();

    HRESULT
    ReadSettings(
        _In_opt_ IMFAttributes* Attributes);

    HRESULT
    CreateSink(VOID);

    HRESULT
    StartStreams(VOID);

    VOID
    Dispatch(
        _Inout_ RwWriterStream& Stream);

    VOID
    QueueOutputs(
        _Inout_ RwWriterStream& Stream,
        _Inout_ RwSampleQueue& Outputs);

    HRESULT
    RunFinalize(VOID);

    VOID
    Shutdown(VOID);

    HRESULT
    OnStreamSinkEvent(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnFinalizeDone(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnFinalizeWork(
        _In_ IMFAsyncResult* Result);

    /* writerstream.cpp */
    HRESULT
    ConfigureInput(
        _Inout_ RwWriterStream& Stream,
        _In_ IMFMediaType* Input,
        _In_opt_ IMFAttributes* Parameters);

    HRESULT
    SetupEncoder(
        _Inout_ RwWriterStream& Stream,
        _In_ IMFActivate* Activate,
        _In_ IMFMediaType* Input,
        _In_opt_ IMFAttributes* Parameters,
        _In_ BOOLEAN Convert,
        _Inout_ RwTransformChain& Chain);

    HRESULT
    AddConverter(
        _In_ IMFMediaType* Input,
        _In_ IMFMediaType* Output,
        _Inout_ RwTransformChain& Chain);

    LONG RefCount = 1;
    LONG InternalRefs = 1;
    CRITICAL_SECTION Lock;
    CONDITION_VARIABLE Changed;

    RxComPtr<IMFMediaSink> Sink;
    RxComPtr<IMFByteStream> ByteStream;
    RxComPtr<IMFAttributes> Settings;
    RxComPtr<IMFSinkWriterCallback> Callback;
    RxComPtr<IUnknown> D3DManager;
    RxComPtr<IMFPresentationClock> Clock;
    std::vector<std::unique_ptr<RwWriterStream>> Streams;
    GUID Container = GUID_NULL;

    RwCallback<RwSinkWriter> StreamSinkCallback;
    RwCallback<RwSinkWriter> FinalizeCallback;
    RwCallback<RwSinkWriter> FinalizeWorkCallback;

    RwWriterState State = RwWriterState::Created;
    HRESULT Error = S_OK;
    HRESULT FinalizeStatus = S_OK;
    BOOLEAN FinalizeDone = FALSE;
    BOOLEAN SinkFromApp = FALSE;
    BOOLEAN FixedStreams = FALSE;
    BOOLEAN HardwareTransforms = FALSE;
    BOOLEAN DisableThrottling = FALSE;
    BOOLEAN DisableConverters = FALSE;
    BOOLEAN IsShutdown = FALSE;
};
