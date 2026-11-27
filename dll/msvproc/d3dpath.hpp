/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Processing DXGI surface samples on the Direct3D 11 video processor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* Everything one blit through the device needs to know */
struct VP_DEVICE_JOB
{
    IMFSample* Input;
    const VP_FORMAT* InputFormat;
    UINT InputWidth;
    UINT InputHeight;
    VP_COLOR InputColor;
    MFRatio FrameRate;

    /* Interlaced input is shown one field at a time, Field picks which */
    BOOLEAN IsInterlaced;
    BOOLEAN IsTopFirst;
    UINT Field;

    IMFMediaType* OutputType;
    const VP_FORMAT* OutputFormat;
    UINT OutputWidth;
    UINT OutputHeight;
    VP_COLOR OutputColor;

    VP_BLIT Blit;
};

class VpDevicePath
{
public:
    ~VpDevicePath();

    HRESULT
    SetManager(
        _In_opt_ IMFDXGIDeviceManager* NewManager);

    BOOLEAN
    HasManager() const
    {
        return Manager != nullptr;
    }

    /* Drops the processor and samples tied to the current types */
    VOID
    ResetStreaming();

    /* Forgets the frames a deinterlacer looks back at, after a flush */
    VOID
    ResetHistory()
    {
        PastView.Reset();
    }

    HRESULT
    Process(
        _In_ const VP_DEVICE_JOB* Job,
        _COM_Outptr_ IMFSample** Output);

private:
    HRESULT
    LockDevice(VOID);

    VOID
    UnlockDevice(VOID);

    HRESULT
    PrepareProcessor(
        _In_ const VP_DEVICE_JOB* Job);

    HRESULT
    AllocateOutput(
        _In_ const VP_DEVICE_JOB* Job,
        _COM_Outptr_ IMFSample** Sample,
        _Outptr_ ID3D11Texture2D** Texture);

    HRESULT
    GetOutputView(
        _In_ ID3D11Texture2D* Texture,
        _Outptr_ ID3D11VideoProcessorOutputView** View);

    HRESULT
    Blit(
        _In_ const VP_DEVICE_JOB* Job,
        _In_ ID3D11Texture2D* Source,
        _In_ UINT SourceIndex,
        _In_ ID3D11Texture2D* Target);

    HRESULT
    BlitOnCpu(
        _In_ const VP_DEVICE_JOB* Job,
        _In_ ID3D11Texture2D* Source,
        _In_ UINT SourceIndex,
        _In_ ID3D11Texture2D* Target);

    ComPtr<IMFDXGIDeviceManager> Manager;
    HANDLE DeviceHandle = nullptr;
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<ID3D11VideoDevice> VideoDevice;
    ComPtr<ID3D11VideoContext> VideoContext;

    /* Missing on runtimes without the 11.1 video interfaces */
    ComPtr<ID3D11VideoContext1> VideoContext1;

    /* The processor is rebuilt when any of these change */
    ComPtr<ID3D11VideoProcessorEnumerator> Enumerator;
    ComPtr<ID3D11VideoProcessor> Processor;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = {};
    DXGI_FORMAT ProcessorInput = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT ProcessorOutput = DXGI_FORMAT_UNKNOWN;
    BOOLEAN UseCpu = FALSE;
    UINT64 OutputFrame = 0;
    UINT64 InputFrame = 0;

    /* The frame before the current one, for deinterlacers that look back */
    ComPtr<ID3D11VideoProcessorInputView> PastView;
    UINT PastFrames = 0;

    ComPtr<IMFVideoSampleAllocatorEx> Allocator;
    BOOLEAN AllocatorFailed = FALSE;
    std::vector<std::pair<ComPtr<ID3D11Texture2D>, ComPtr<ID3D11VideoProcessorOutputView>>> OutputViews;
};
