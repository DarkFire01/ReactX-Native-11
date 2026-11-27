/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     H.264 decoder transform on the D3D11 video decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

#include "h264decoder.hpp"
#include "swh264.hpp"

/* The picture formats the decoder can produce, in the order Windows offers them */
struct MVD_OUTPUT_FORMAT
{
    const GUID* Subtype;
    UINT BytesPerPixelTimes2;
};

/* What a decoded stream looks like, as far as the output type goes */
struct MvdStreamFormat
{
    UINT Width;
    UINT Height;
    RECT Visible;
    UINT32 SarWidth;
    UINT32 SarHeight;
    UINT32 RateNumerator;
    UINT32 RateDenominator;
    BOOLEAN IsFullRange;
    BOOLEAN HasPicture;
};

/*
 * One decoder: the hardware one with its surfaces, or the software one when there is
 * no hardware decoder; replaced when the device or the picture size changes.
 */
class MvdSession
{
public:
    MvdSession()
        : Decoder(Stats)
    {
    }

    BOOLEAN
    IsConfigured(VOID) const
    {
        return (Software != nullptr) ? Software->IsConfigured() : Decoder.IsConfigured();
    }

    const H264Sps&
    GetActiveSps(VOID) const
    {
        return (Software != nullptr) ? Software->GetActiveSps() : Decoder.GetActiveSps();
    }

    PlaybackStats Stats;
    H264Decoder Decoder;
    std::unique_ptr<SwH264Decoder> Software;
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<ID3D11Texture2D> Staging;
    UINT Generation = 0;
    BOOLEAN NeedsParameterSets = TRUE;

    /* Guards the surface counts, which tracked samples hand back from any thread */
    SRWLOCK SurfaceLock = SRWLOCK_INIT;
};

/* What the transform remembers about each access unit until its picture comes out */
struct MvdPictureInfo
{
    LONGLONG Time;
    LONGLONG Duration;
    BOOLEAN HasTime;
    BOOLEAN IsDiscontinuity;
    UINT32 NonReferencePercent;
};

/* A picture waiting for output: a hardware surface, or a software picture when Picture is set */
struct MvdReadyFrame
{
    std::shared_ptr<MvdSession> Session;
    DecodedFrame Frame;
    SwPictureRef Picture;
    MvdPictureInfo Info;
};

class MvdH264Decoder final : public IMFTransform,
                             public ICodecAPI,
                             public IMFGetService,
                             public IMFQualityAdvise2,
                             public IMFRealTimeClientEx,
                             public IMFRealTimeClient
{
public:
    MvdH264Decoder();
    ~MvdH264Decoder();

    HRESULT
    Initialize(VOID);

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
        _Outptr_result_buffer_all_(*ValuesCount) VARIANT** Values,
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
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
        _Out_ ULONG* ChangedParamCount) override;

    STDMETHODIMP
    SetAllDefaultsWithNotify(
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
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
        _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
        _Out_ ULONG* ChangedParamCount) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

    /* IMFQualityAdvise2 */
    STDMETHODIMP
    SetDropMode(
        _In_ MF_QUALITY_DROP_MODE Mode) override;

    STDMETHODIMP
    SetQualityLevel(
        _In_ MF_QUALITY_LEVEL Level) override;

    STDMETHODIMP
    GetDropMode(
        _Out_ MF_QUALITY_DROP_MODE* Mode) override;

    STDMETHODIMP
    GetQualityLevel(
        _Out_ MF_QUALITY_LEVEL* Level) override;

    STDMETHODIMP
    DropTime(
        _In_ LONGLONG Amount) override;

    STDMETHODIMP
    NotifyQualityEvent(
        _In_opt_ IMFMediaEvent* Event,
        _Out_ DWORD* Flags) override;

    /* IMFRealTimeClientEx */
    STDMETHODIMP
    RegisterThreadsEx(
        _Inout_ DWORD* TaskIndex,
        _In_ LPCWSTR ClassName,
        _In_ LONG BasePriority) override;

    STDMETHODIMP
    UnregisterThreads(VOID) override;

    STDMETHODIMP
    SetWorkQueueEx(
        _In_ DWORD WorkQueueId,
        _In_ LONG BasePriority) override;

    /* IMFRealTimeClient */
    STDMETHODIMP
    RegisterThreads(
        _In_ DWORD TaskIndex,
        _In_ LPCWSTR ClassName) override;

    STDMETHODIMP
    SetWorkQueue(
        _In_ DWORD WorkQueueId) override;

private:
    BOOLEAN
    UsesDeviceOutput() const;

    MvdStreamFormat
    GetCurrentFormat() const;

    HRESULT
    BuildOutputType(
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) const;

    HRESULT
    CheckOutputType(
        _In_ IMFMediaType* Type) const;

    VOID
    ResetStreaming(VOID);

    HRESULT
    SetDeviceManager(
        _In_opt_ IUnknown* Manager);

    HRESULT
    LockDevice(
        _COM_Outptr_ ID3D11Device** Device);

    VOID
    UnlockDevice(VOID);

    HRESULT
    CreateSession(
        _Out_ std::shared_ptr<MvdSession>& Session,
        _In_ BOOLEAN IsSoftware);

    HRESULT
    DecodeUnit(
        _In_ MvdUnit& Unit);

    VOID
    CollectFrames(
        _In_ const std::shared_ptr<MvdSession>& Session,
        _In_ std::vector<DecodedFrame>& Frames);

    VOID
    CollectSoftwareFrames(
        _In_ const std::shared_ptr<MvdSession>& Session,
        _In_ std::vector<SwOutputFrame>& Frames);

    HRESULT
    DecodeWithSession(
        _In_ const AccessUnit& Access);

    VOID
    RememberParameterSets(
        _In_ const MvdUnit& Unit);

    VOID
    DrainDecoder(VOID);

    BOOLEAN
    NeedsFormatChange(
        _In_ const MvdSession& Session) const;

    HRESULT
    DeliverToDevice(
        _In_ MvdReadyFrame& Ready,
        _COM_Outptr_ IMFSample** Sample);

    HRESULT
    DeliverToMemory(
        _In_ MvdReadyFrame& Ready,
        _Inout_ IMFSample** Output);

    HRESULT
    SetSampleItems(
        _In_ const MvdReadyFrame& Ready,
        _In_ IMFSample* Sample);

    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;
    ComPtr<IUnknown> FreeThreadedMarshaler;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFAttributes> OutputAttributes;
    ComPtr<IMFMediaType> InputType;
    ComPtr<IMFMediaType> OutputType;

    ComPtr<IMFDXGIDeviceManager> DeviceManager;
    HANDLE DeviceHandle = nullptr;
    ComPtr<ID3D11Device> OwnDevice;

    BOOLEAN IsElementaryStream = FALSE;
    std::vector<UINT8> SequenceHeader;

    /* The latest SPS and PPS NAL units, so a software decoder taking over can start mid stream */
    std::map<UINT, std::vector<UINT8>> ParameterSets;
    MvdAccessUnitSplitter Splitter;

    std::shared_ptr<MvdSession> Session;
    UINT NextGeneration = 1;
    UINT NegotiatedGeneration = 0;
    MvdStreamFormat NegotiatedFormat = {};
    BOOLEAN IsNegotiatedSoftware = FALSE;

    std::vector<MvdReadyFrame> ReadyFrames;
    std::map<INT64, MvdPictureInfo> Pictures;
    INT64 NextTag = 1;
    UINT64 DecodedPictures = 0;
    UINT64 NonReferencePictures = 0;
    LONGLONG NextOutputTime = 0;
    BOOLEAN IsDraining = FALSE;
    BOOLEAN IsDiscontinuityPending = FALSE;

    MF_QUALITY_DROP_MODE DropMode = MF_DROP_MODE_NONE;
    MF_QUALITY_LEVEL QualityLevel = MF_QUALITY_NORMAL;
};
