/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source reader declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfreadwrite.hpp"

/* What a read hands back to the application */
struct RwReadResult
{
    HRESULT Status = S_OK;
    DWORD Flags = 0;
    LONGLONG Time = 0;
    RxComPtr<IMFSample> Sample;
};

enum class RwSourceItemKind
{
    Sample,
    EndOfStream,
    Tick,
    FormatChange,
    Error,
};

/* Something a source stream delivered that the stream has not looked at yet */
struct RwSourceItem
{
    RwSourceItemKind Kind = RwSourceItemKind::Sample;
    RxComPtr<IMFSample> Sample;
    RxComPtr<IMFMediaType> Type;
    LONGLONG Time = 0;
    HRESULT Status = S_OK;
};

struct RwReaderStream
{
    DWORD Identifier = 0;
    GUID Major = GUID_NULL;
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaStream> Stream;

    /* The type the application reads; the native type when there are no transforms */
    RxComPtr<IMFMediaType> Current;
    RwTransformChain Chain;

    std::deque<RwSourceItem> Inputs;
    std::deque<RwReadResult> Outputs;

    LONGLONG NextTime = 0;
    LONG Requests = 0;
    BOOLEAN Selected = FALSE;
    BOOLEAN Active = FALSE;
    BOOLEAN AwaitingStart = FALSE;
    BOOLEAN SourceEnded = FALSE;
    BOOLEAN Ended = FALSE;
    BOOLEAN TypeInvalid = FALSE;
    BOOLEAN NativeChanged = FALSE;

    /* The decoders are giving up what they hold, one sample per read; end of stream follows when DrainEnds */
    BOOLEAN Draining = FALSE;
    BOOLEAN DrainEnds = FALSE;

    BOOLEAN
    HasWork(VOID) const
    {
        return Draining || !Inputs.empty();
    }
};

struct RwAsyncRequest
{
    DWORD Stream;
    DWORD Flags;
    BOOLEAN Flush;
};

class RwSourceReader final : public IMFSourceReaderEx
{
public:
    RwSourceReader();

    HRESULT
    Initialize(
        _In_ IMFMediaSource* MediaSource,
        _In_ BOOLEAN Owns,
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

    /* IMFSourceReader */
    STDMETHODIMP
    GetStreamSelection(
        _In_ DWORD StreamIndex,
        _Out_ BOOL* Selected) override;

    STDMETHODIMP
    SetStreamSelection(
        _In_ DWORD StreamIndex,
        _In_ BOOL Selected) override;

    STDMETHODIMP
    GetNativeMediaType(
        _In_ DWORD StreamIndex,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetCurrentMediaType(
        _In_ DWORD StreamIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ DWORD StreamIndex,
        _Reserved_ DWORD* Reserved,
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    SetCurrentPosition(
        _In_ REFGUID TimeFormat,
        _In_ REFPROPVARIANT Position) override;

    STDMETHODIMP
    ReadSample(
        _In_ DWORD StreamIndex,
        _In_ DWORD ControlFlags,
        _Out_opt_ DWORD* ActualStreamIndex,
        _Out_opt_ DWORD* StreamFlags,
        _Out_opt_ LONGLONG* Timestamp,
        _COM_Outptr_opt_ IMFSample** Sample) override;

    STDMETHODIMP
    Flush(
        _In_ DWORD StreamIndex) override;

    STDMETHODIMP
    GetServiceForStream(
        _In_ DWORD StreamIndex,
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

    STDMETHODIMP
    GetPresentationAttribute(
        _In_ DWORD StreamIndex,
        _In_ REFGUID Key,
        _Out_ PROPVARIANT* Value) override;

    /* IMFSourceReaderEx */
    STDMETHODIMP
    SetNativeMediaType(
        _In_ DWORD StreamIndex,
        _In_ IMFMediaType* Type,
        _Out_ DWORD* StreamFlags) override;

    STDMETHODIMP
    AddTransformForStream(
        _In_ DWORD StreamIndex,
        _In_ IUnknown* TransformOrActivate) override;

    STDMETHODIMP
    RemoveAllTransformsForStream(
        _In_ DWORD StreamIndex) override;

    STDMETHODIMP
    GetTransformForStream(
        _In_ DWORD StreamIndex,
        _In_ DWORD TransformIndex,
        _Out_opt_ GUID* Category,
        _COM_Outptr_ IMFTransform** Transform) override;

private:
    ~RwSourceReader();

    /* Maps the pseudo indices to a stream; MF_E_INVALIDSTREAMNUMBER when there is no such stream */
    HRESULT
    ResolveStream(
        _In_ DWORD StreamIndex,
        _Out_ DWORD* Resolved);

    VOID
    Shutdown(VOID);

    HRESULT
    StartSource(
        _In_ const PROPVARIANT* Position);

    VOID
    RequestSample(
        _Inout_ RwReaderStream& Stream);

    VOID
    ProcessInput(
        _In_ DWORD Index);

    HRESULT
    PushOutput(
        _In_ DWORD Index,
        _In_ IMFSample* Sample);

    /* Completes a read from what is queued, or starts the source work it needs */
    BOOLEAN
    Service(
        _In_ DWORD StreamIndex,
        _Out_ DWORD* Actual,
        _Out_ RwReadResult* Result);

    VOID
    FlushStream(
        _In_ DWORD Index);

    VOID
    ScheduleWork(VOID);

    HRESULT
    OnSourceEvent(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnStreamEvent(
        _In_ IMFAsyncResult* Result);

    HRESULT
    OnWork(
        _In_ IMFAsyncResult* Result);

    VOID
    HandleSourceEvent(
        _In_ IMFMediaEvent* Event);

    VOID
    HandleStreamEvent(
        _In_ IMFMediaStream* MediaStream,
        _In_ IMFMediaEvent* Event);

    /* readerstream.cpp */
    HRESULT
    ConfigureStream(
        _In_ DWORD Index,
        _In_ IMFMediaType* Wanted);

    HRESULT
    BuildDecoder(
        _In_ RwReaderStream& Stream,
        _In_ IMFMediaType* Native,
        _In_ IMFMediaType* Wanted,
        _Inout_ RwTransformChain& Chain,
        _COM_Outptr_ IMFMediaType** Output);

    HRESULT
    AddVideoConverter(
        _In_ IMFMediaType* Input,
        _In_ IMFMediaType* Wanted,
        _Inout_ RwTransformChain& Chain,
        _COM_Outptr_ IMFMediaType** Output);

    HRESULT
    AddAudioConverter(
        _In_ IMFMediaType* Input,
        _In_ IMFMediaType* Wanted,
        _Inout_ RwTransformChain& Chain,
        _COM_Outptr_ IMFMediaType** Output);

    LONG RefCount = 1;
    LONG InternalRefs = 1;
    CRITICAL_SECTION Lock;
    CONDITION_VARIABLE Changed;

    RxComPtr<IMFMediaSource> Source;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    RxComPtr<IMFAttributes> Settings;
    RxComPtr<IMFSourceReaderCallback> Callback;
    RxComPtr<IUnknown> D3DManager;
    std::vector<RwReaderStream> Streams;
    std::deque<RwAsyncRequest> Requests;

    RwCallback<RwSourceReader> SourceCallback;
    RwCallback<RwSourceReader> StreamCallback;
    RwCallback<RwSourceReader> WorkCallback;

    PROPVARIANT PendingPosition;
    HRESULT Error = S_OK;
    BOOLEAN OwnsSource = FALSE;
    BOOLEAN Disconnect = FALSE;
    BOOLEAN Started = FALSE;
    BOOLEAN NeedRestart = FALSE;
    BOOLEAN IsShutdown = FALSE;
    BOOLEAN WorkQueued = FALSE;
    BOOLEAN Working = FALSE;
    BOOLEAN VideoProcessing = FALSE;
    BOOLEAN AdvancedProcessing = FALSE;
    BOOLEAN DisableConverters = FALSE;
    BOOLEAN HardwareTransforms = FALSE;
};
