/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The video processor transform, CLSID_VideoProcessorMFT
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* The runtime class the processor reports, also the name DllGetActivationFactory serves */
extern const WCHAR VpRuntimeClassName[];

class VpVideoProcessor final : public IMFTransform,
                               public IMFVideoProcessorControl3,
                               public IMFGetService,
                               public IMFRealTimeClientEx,
                               public ABI::Windows::Media::IMediaExtension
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

    /* IInspectable */
    STDMETHODIMP
    GetIids(
        _Out_ ULONG* Count,
        _Outptr_result_buffer_maybenull_(*Count) IID** Iids) override;

    STDMETHODIMP
    GetRuntimeClassName(
        _Outptr_result_maybenull_ HSTRING* Name) override;

    STDMETHODIMP
    GetTrustLevel(
        _Out_ TrustLevel* Level) override;

    /* IMediaExtension */
    STDMETHODIMP
    SetProperties(
        _In_opt_ ABI::Windows::Foundation::Collections::IPropertySet* Configuration) override;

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
        _In_ DWORD InputIdCount,
        _Out_writes_(InputIdCount) DWORD* InputIds,
        _In_ DWORD OutputIdCount,
        _Out_writes_(OutputIdCount) DWORD* OutputIds) override;

    STDMETHODIMP
    GetInputStreamInfo(
        _In_ DWORD InputStream,
        _Out_ MFT_INPUT_STREAM_INFO* Info) override;

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD OutputStream,
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override;

    STDMETHODIMP
    GetAttributes(
        _COM_Outptr_ IMFAttributes** Attributes) override;

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD InputStream,
        _COM_Outptr_ IMFAttributes** Attributes) override;

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD OutputStream,
        _COM_Outptr_ IMFAttributes** Attributes) override;

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD StreamId) override;

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Count,
        _In_reads_(Count) DWORD* StreamIds) override;

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD InputStream,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD OutputStream,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetInputType(
        _In_ DWORD InputStream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD OutputStream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD InputStream,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD OutputStream,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD InputStream,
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
        _In_ DWORD InputStream,
        _In_ IMFMediaEvent* Event) override;

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Param) override;

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD InputStream,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD OutputBufferCount,
        _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
        _Out_ DWORD* Status) override;

    /* IMFVideoProcessorControl */
    STDMETHODIMP
    SetBorderColor(
        _In_opt_ MFARGB* BorderColor) override;

    STDMETHODIMP
    SetSourceRectangle(
        _In_opt_ RECT* SourceRect) override;

    STDMETHODIMP
    SetDestinationRectangle(
        _In_opt_ RECT* DestRect) override;

    STDMETHODIMP
    SetMirror(
        _In_ MF_VIDEO_PROCESSOR_MIRROR Mirror) override;

    STDMETHODIMP
    SetRotation(
        _In_ MF_VIDEO_PROCESSOR_ROTATION Rotation) override;

    STDMETHODIMP
    SetConstrictionSize(
        _In_opt_ SIZE* ConstrictionSize) override;

    /* IMFVideoProcessorControl2 */
    STDMETHODIMP
    SetRotationOverride(
        _In_ UINT Rotation) override;

    STDMETHODIMP
    EnableHardwareEffects(
        _In_ BOOL Enabled) override;

    STDMETHODIMP
    GetSupportedHardwareEffects(
        _Out_ UINT* Support) override;

    /* IMFVideoProcessorControl3 */
    STDMETHODIMP
    GetNaturalOutputType(
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    EnableSphericalVideoProcessing(
        _In_ BOOL Enable,
        _In_ MFVideoSphericalFormat Format,
        _In_ MFVideoSphericalProjectionMode ProjectionMode) override;

    STDMETHODIMP
    SetSphericalVideoProperties(
        _In_ float X,
        _In_ float Y,
        _In_ float Z,
        _In_ float W,
        _In_ float FieldOfView) override;

    STDMETHODIMP
    SetOutputDevice(
        _In_ IUnknown* OutputDevice) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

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

private:
    VpVideoProcessor();
    ~VpVideoProcessor();

    HRESULT
    Initialize(VOID);

    BOOLEAN
    UsesDevice() const
    {
        return Device.HasManager();
    }

    HRESULT
    ValidateType(
        _In_ IMFMediaType* Type,
        _In_ BOOLEAN IsOutput,
        _Outptr_ const VP_FORMAT** Format);

    /* How the input and output YUV are coded, as the device and CPU paths both see them */
    VOID
    GetColors(
        _Out_ VP_COLOR* Input,
        _Out_ VP_COLOR* Output) const;

    VOID
    BuildBlit(
        _Out_ VP_BLIT* Blit) const;

    HRESULT
    ProcessOnCpu(
        _In_ IMFSample* Input,
        _In_ IMFSample* Output);

    HRESULT
    ProcessOnDevice(
        _In_ IMFSample* Input,
        _COM_Outptr_ IMFSample** Output);

    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;

    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFAttributes> OutputAttributes;
    ComPtr<IMFMediaType> InputType;
    ComPtr<IMFMediaType> OutputType;
    const VP_FORMAT* InputFormat = nullptr;
    const VP_FORMAT* OutputFormat = nullptr;
    UINT InputWidth = 0;
    UINT InputHeight = 0;
    UINT OutputWidth = 0;
    UINT OutputHeight = 0;

    VpDevicePath Device;

    /* The sample waiting for ProcessOutput and how many of its fields are still to come */
    ComPtr<IMFSample> Pending;
    UINT PendingFields = 0;
    UINT NextField = 0;

    MFARGB Border = {};
    BOOLEAN HasSourceRect = FALSE;
    RECT SourceRect = {};
    BOOLEAN HasDestRect = FALSE;
    RECT DestRect = {};
    MF_VIDEO_PROCESSOR_MIRROR Mirror = MIRROR_NONE;
    MF_VIDEO_PROCESSOR_ROTATION RotationMode = ROTATION_NORMAL;
    BOOLEAN HasRotationOverride = FALSE;
    UINT RotationOverride = 0;
    SIZE Constriction = {};
};
