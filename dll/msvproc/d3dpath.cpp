/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Processing DXGI surface samples on the Direct3D 11 video processor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* Output samples kept in flight by the allocator */
constexpr DWORD VpInitialSamples = 4;
constexpr DWORD VpMaximumSamples = 10;

VpDevicePath::~VpDevicePath()
{
    SetManager(nullptr);
}

HRESULT
VpDevicePath::SetManager(
    _In_opt_ IMFDXGIDeviceManager* NewManager)
{
    ResetStreaming();
    Device.Reset();
    Context.Reset();
    VideoDevice.Reset();
    VideoContext.Reset();
    VideoContext1.Reset();

    if (Manager != nullptr && DeviceHandle != nullptr)
        Manager->CloseDeviceHandle(DeviceHandle);
    DeviceHandle = nullptr;
    Manager = NewManager;
    return S_OK;
}

VOID
VpDevicePath::ResetStreaming()
{
    /* Samples still out return to the allocator, which goes once they are all back */
    Allocator.Reset();
    AllocatorFailed = FALSE;
    OutputViews.clear();
    Processor.Reset();
    Enumerator.Reset();
    Content = {};
    ProcessorInput = DXGI_FORMAT_UNKNOWN;
    ProcessorOutput = DXGI_FORMAT_UNKNOWN;
    UseCpu = FALSE;
    PastView.Reset();
    PastFrames = 0;
}

HRESULT
VpDevicePath::LockDevice(VOID)
{
    ComPtr<ID3D11Device> Locked;
    HRESULT hr;

    if (Manager == nullptr)
        return MF_E_DXGI_DEVICE_NOT_INITIALIZED;

    if (DeviceHandle == nullptr)
    {
        hr = Manager->OpenDeviceHandle(&DeviceHandle);
        if (FAILED(hr))
            return hr;
    }

    hr = Manager->LockDevice(DeviceHandle, IID_PPV_ARGS(&Locked), TRUE);
    if (hr == MF_E_DXGI_NEW_VIDEO_DEVICE)
    {
        /* The application replaced the device; everything built on the old one goes */
        Manager->CloseDeviceHandle(DeviceHandle);
        DeviceHandle = nullptr;
        ResetStreaming();
        Device.Reset();
        hr = Manager->OpenDeviceHandle(&DeviceHandle);
        if (SUCCEEDED(hr))
            hr = Manager->LockDevice(DeviceHandle, IID_PPV_ARGS(&Locked), TRUE);
    }
    if (FAILED(hr))
        return hr;

    if (Device != Locked)
    {
        ResetStreaming();
        Device = Locked;
        Context.Reset();
        VideoDevice.Reset();
        VideoContext.Reset();
        VideoContext1.Reset();
        Device->GetImmediateContext(&Context);
        hr = Device.As(&VideoDevice);
        if (SUCCEEDED(hr))
            hr = Context.As(&VideoContext);
        if (SUCCEEDED(hr))
            VideoContext.As(&VideoContext1);
        if (FAILED(hr))
        {
            Device.Reset();
            UnlockDevice();
            return hr;
        }
    }

    return S_OK;
}

VOID
VpDevicePath::UnlockDevice(VOID)
{
    Manager->UnlockDevice(DeviceHandle, FALSE);
}

static
D3D11_VIDEO_FRAME_FORMAT
VpFrameFormat(
    _In_ const VP_DEVICE_JOB* Job)
{
    if (!Job->IsInterlaced)
        return D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;

    return Job->IsTopFirst ? D3D11_VIDEO_FRAME_FORMAT_INTERLACED_TOP_FIELD_FIRST : D3D11_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST;
}

HRESULT
VpDevicePath::PrepareProcessor(
    _In_ const VP_DEVICE_JOB* Job)
{
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Desired = {};
    D3D11_VIDEO_PROCESSOR_CAPS Caps = {};
    D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS Rates = {};
    UINT InputSupport = 0;
    UINT OutputSupport = 0;
    UINT RateIndex = 0;
    UINT Index;
    HRESULT hr;

    Desired.InputFrameFormat = VpFrameFormat(Job);
    Desired.InputFrameRate.Numerator = Job->FrameRate.Numerator;
    Desired.InputFrameRate.Denominator = Job->FrameRate.Denominator;
    Desired.InputWidth = Job->InputWidth;
    Desired.InputHeight = Job->InputHeight;
    Desired.OutputFrameRate = Desired.InputFrameRate;
    if (Job->IsInterlaced)
        Desired.OutputFrameRate.Numerator *= 2;
    Desired.OutputWidth = Job->OutputWidth;
    Desired.OutputHeight = Job->OutputHeight;
    Desired.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (Enumerator != nullptr && memcmp(&Desired, &Content, sizeof(Desired)) == 0 &&
        ProcessorInput == Job->InputFormat->Dxgi && ProcessorOutput == Job->OutputFormat->Dxgi)
    {
        return S_OK;
    }

    Processor.Reset();
    Enumerator.Reset();
    OutputViews.clear();
    Content = Desired;
    ProcessorInput = Job->InputFormat->Dxgi;
    ProcessorOutput = Job->OutputFormat->Dxgi;

    hr = VideoDevice->CreateVideoProcessorEnumerator(&Content, &Enumerator);
    if (FAILED(hr))
        return hr;

    /* Formats the processor cannot read or write are converted on the CPU through staging copies */
    Enumerator->CheckVideoProcessorFormat(ProcessorInput, &InputSupport);
    Enumerator->CheckVideoProcessorFormat(ProcessorOutput, &OutputSupport);
    UseCpu = !(InputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) ||
             !(OutputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT);
    if (UseCpu)
        return S_OK;

    /* Interlaced content takes the best deinterlacer offered, which at least bobs */
    PastFrames = 0;
    hr = Enumerator->GetVideoProcessorCaps(&Caps);
    if (SUCCEEDED(hr) && Job->IsInterlaced)
    {
        BOOLEAN HasBob = FALSE;

        for (Index = 0; Index < Caps.RateConversionCapsCount; Index++)
        {
            if (FAILED(Enumerator->GetVideoProcessorRateConversionCaps(Index, &Rates)))
                continue;

            if (Rates.ProcessorCaps & (D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_ADAPTIVE |
                                       D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_MOTION_COMPENSATION))
            {
                RateIndex = Index;
                PastFrames = std::min<UINT>(Rates.PastFrames, 1);
                break;
            }

            if (!HasBob && (Rates.ProcessorCaps & D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_BOB))
            {
                RateIndex = Index;
                HasBob = TRUE;
            }
        }
    }

    return VideoDevice->CreateVideoProcessor(Enumerator.Get(), RateIndex, &Processor);
}

HRESULT
VpDevicePath::AllocateOutput(
    _In_ const VP_DEVICE_JOB* Job,
    _COM_Outptr_ IMFSample** Sample,
    _Outptr_ ID3D11Texture2D** Texture)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Dxgi;
    D3D11_TEXTURE2D_DESC Desc = {};
    HRESULT hr;

    *Sample = nullptr;
    *Texture = nullptr;

    if (Allocator == nullptr && !AllocatorFailed)
    {
        hr = MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&Allocator));
        if (SUCCEEDED(hr))
            hr = Allocator->SetDirectXManager(Manager.Get());
        if (SUCCEEDED(hr))
            hr = MFCreateAttributes(&Attributes, 2);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT);
        if (SUCCEEDED(hr))
            hr = Allocator->InitializeSampleAllocatorEx(VpInitialSamples, VpMaximumSamples, Attributes.Get(), Job->OutputType);
        if (FAILED(hr))
        {
            RX_TRACE(L"sample allocator unavailable (0x%08lX), allocating textures directly", hr);
            Allocator.Reset();
            AllocatorFailed = TRUE;
        }
    }

    if (Allocator != nullptr)
    {
        hr = Allocator->AllocateSample(Sample);
        if (FAILED(hr))
            return hr;
    }
    else
    {
        ComPtr<ID3D11Texture2D> Created;

        Desc.Width = Job->OutputWidth;
        Desc.Height = Job->OutputHeight;
        Desc.MipLevels = 1;
        Desc.ArraySize = 1;
        Desc.Format = Job->OutputFormat->Dxgi;
        Desc.SampleDesc.Count = 1;
        Desc.Usage = D3D11_USAGE_DEFAULT;
        Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = Device->CreateTexture2D(&Desc, nullptr, &Created);
        if (FAILED(hr))
        {
            Desc.BindFlags = 0;
            hr = Device->CreateTexture2D(&Desc, nullptr, &Created);
        }
        if (SUCCEEDED(hr))
            hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Created.Get(), 0, FALSE, &Buffer);
        if (SUCCEEDED(hr))
            hr = MFCreateSample(Sample);
        if (SUCCEEDED(hr))
            hr = (*Sample)->AddBuffer(Buffer.Get());
        if (FAILED(hr))
        {
            if (*Sample != nullptr)
            {
                (*Sample)->Release();
                *Sample = nullptr;
            }
            return hr;
        }
    }

    Buffer.Reset();
    hr = (*Sample)->GetBufferByIndex(0, &Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer.As(&Dxgi);
    if (SUCCEEDED(hr))
        hr = Dxgi->GetResource(IID_PPV_ARGS(Texture));
    if (FAILED(hr))
    {
        (*Sample)->Release();
        *Sample = nullptr;
    }

    return hr;
}

HRESULT
VpDevicePath::GetOutputView(
    _In_ ID3D11Texture2D* Texture,
    _Outptr_ ID3D11VideoProcessorOutputView** View)
{
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC Desc = {};
    ComPtr<ID3D11VideoProcessorOutputView> Created;
    HRESULT hr;

    for (const auto& Entry : OutputViews)
    {
        if (Entry.first.Get() == Texture)
        {
            *View = Entry.second.Get();
            (*View)->AddRef();
            return S_OK;
        }
    }

    Desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    hr = VideoDevice->CreateVideoProcessorOutputView(Texture, Enumerator.Get(), &Desc, &Created);
    if (FAILED(hr))
        return hr;

    /* Allocator textures come back around, so their views are kept */
    if (OutputViews.size() >= VpMaximumSamples * 2)
        OutputViews.erase(OutputViews.begin());
    OutputViews.emplace_back(Texture, Created);
    *View = Created.Detach();
    return S_OK;
}

static
DXGI_COLOR_SPACE_TYPE
VpYuvColorSpace(
    _In_ const VP_COLOR* Color)
{
    BOOLEAN Is709 = (Color->Matrix == MFVideoTransferMatrix_BT709);
    BOOLEAN Is2020 = (Color->Matrix == MFVideoTransferMatrix_BT2020_10 || Color->Matrix == MFVideoTransferMatrix_BT2020_12);

    if (Is2020)
        return Color->IsFullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020;
    if (Is709)
        return Color->IsFullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
    return Color->IsFullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
}

/* RGB keeps the primaries of the YUV it comes from */
static
DXGI_COLOR_SPACE_TYPE
VpRgbColorSpace(
    _In_ const VP_COLOR* Source)
{
    if (Source->Matrix == MFVideoTransferMatrix_BT2020_10 || Source->Matrix == MFVideoTransferMatrix_BT2020_12)
        return DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020;

    return DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
}

/* The color description older drivers take; RGB is full range and YUV says its own range */
static
VOID
VpLegacyColorSpace(
    _In_ const VP_FORMAT* Format,
    _In_ const VP_COLOR* Color,
    _Out_ D3D11_VIDEO_PROCESSOR_COLOR_SPACE* Legacy)
{
    ZeroMemory(Legacy, sizeof(*Legacy));
    if (Format->IsRgb)
    {
        Legacy->Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        return;
    }

    Legacy->Nominal_Range = Color->IsFullRange ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    Legacy->YCbCr_Matrix = (Color->Matrix == MFVideoTransferMatrix_BT709) ? 1 : 0;
}

/* Mirroring and BT.2020 need ID3D11VideoContext1; without it the frame is converted on the CPU */
static
BOOLEAN
VpNeedsVideoContext1(
    _In_ const VP_DEVICE_JOB* Job)
{
    BOOLEAN Uses2020 = (Job->InputColor.Matrix == MFVideoTransferMatrix_BT2020_10 ||
                        Job->InputColor.Matrix == MFVideoTransferMatrix_BT2020_12 ||
                        Job->OutputColor.Matrix == MFVideoTransferMatrix_BT2020_10 ||
                        Job->OutputColor.Matrix == MFVideoTransferMatrix_BT2020_12);

    return Job->Blit.MirrorX || Job->Blit.MirrorY || Uses2020;
}

static
D3D11_VIDEO_PROCESSOR_ROTATION
VpDeviceRotation(
    _In_ UINT Degrees)
{
    switch (Degrees)
    {
        case 90:
            return D3D11_VIDEO_PROCESSOR_ROTATION_90;
        case 180:
            return D3D11_VIDEO_PROCESSOR_ROTATION_180;
        case 270:
            return D3D11_VIDEO_PROCESSOR_ROTATION_270;
        default:
            return D3D11_VIDEO_PROCESSOR_ROTATION_IDENTITY;
    }
}

HRESULT
VpDevicePath::Blit(
    _In_ const VP_DEVICE_JOB* Job,
    _In_ ID3D11Texture2D* Source,
    _In_ UINT SourceIndex,
    _In_ ID3D11Texture2D* Target)
{
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC InputDesc = {};
    ComPtr<ID3D11VideoProcessorInputView> InputView;
    ComPtr<ID3D11VideoProcessorOutputView> OutputView;
    ComPtr<ID3D11VideoProcessorEnumerator1> Enumerator1;
    DXGI_COLOR_SPACE_TYPE InputSpace;
    DXGI_COLOR_SPACE_TYPE OutputSpace;
    BOOL IsSupported = FALSE;
    BOOLEAN UseColorSpace1;
    D3D11_VIDEO_PROCESSOR_STREAM Stream = {};
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE Legacy = {};
    D3D11_VIDEO_COLOR Background = {};
    RECT TargetRect = { 0, 0, (LONG)Job->OutputWidth, (LONG)Job->OutputHeight };
    RECT SourceRect = Job->Blit.Source;
    RECT DestRect = Job->Blit.Dest;
    HRESULT hr;

    /* With an explicit destination only that rectangle of the target is written */
    if (!Job->Blit.FillBorder)
        TargetRect = Job->Blit.Dest;

    InputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    InputDesc.Texture2D.ArraySlice = SourceIndex;
    hr = VideoDevice->CreateVideoProcessorInputView(Source, Enumerator.Get(), &InputDesc, &InputView);
    if (FAILED(hr))
        return hr;

    hr = GetOutputView(Target, &OutputView);
    if (FAILED(hr))
        return hr;

    InputSpace = Job->InputFormat->IsRgb ? DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 : VpYuvColorSpace(&Job->InputColor);
    OutputSpace = Job->OutputFormat->IsRgb ? VpRgbColorSpace(&Job->InputColor) : VpYuvColorSpace(&Job->OutputColor);

    /* The DXGI color spaces are used when the driver can convert between them, the older description otherwise */
    Enumerator.As(&Enumerator1);
    UseColorSpace1 = (VideoContext1 != nullptr);
    if (UseColorSpace1 && Enumerator1 != nullptr &&
        (FAILED(Enumerator1->CheckVideoProcessorFormatConversion(ProcessorInput, InputSpace, ProcessorOutput, OutputSpace, &IsSupported)) ||
         !IsSupported))
    {
        UseColorSpace1 = FALSE;
    }

    if (VideoContext1 != nullptr)
    {
        VideoContext1->VideoProcessorSetStreamMirror(Processor.Get(), 0, Job->Blit.MirrorX || Job->Blit.MirrorY,
                                                     Job->Blit.MirrorX, Job->Blit.MirrorY);
    }

    if (UseColorSpace1)
    {
        VideoContext1->VideoProcessorSetStreamColorSpace1(Processor.Get(), 0, InputSpace);
        VideoContext1->VideoProcessorSetOutputColorSpace1(Processor.Get(), OutputSpace);
    }
    else
    {
        VpLegacyColorSpace(Job->InputFormat, &Job->InputColor, &Legacy);
        VideoContext->VideoProcessorSetStreamColorSpace(Processor.Get(), 0, &Legacy);
        VpLegacyColorSpace(Job->OutputFormat, &Job->OutputColor, &Legacy);
        VideoContext->VideoProcessorSetOutputColorSpace(Processor.Get(), &Legacy);
    }

    VideoContext->VideoProcessorSetStreamFrameFormat(Processor.Get(), 0, VpFrameFormat(Job));
    VideoContext->VideoProcessorSetStreamOutputRate(Processor.Get(), 0, D3D11_VIDEO_PROCESSOR_OUTPUT_RATE_NORMAL, FALSE, nullptr);
    VideoContext->VideoProcessorSetStreamSourceRect(Processor.Get(), 0, TRUE, &SourceRect);
    VideoContext->VideoProcessorSetStreamDestRect(Processor.Get(), 0, TRUE, &DestRect);
    VideoContext->VideoProcessorSetStreamRotation(Processor.Get(), 0, Job->Blit.Rotation != 0, VpDeviceRotation(Job->Blit.Rotation));
    VideoContext->VideoProcessorSetOutputTargetRect(Processor.Get(), TRUE, &TargetRect);
    if (Job->Blit.Constriction.cx > 0 && Job->Blit.Constriction.cy > 0)
        VideoContext->VideoProcessorSetOutputConstriction(Processor.Get(), TRUE, Job->Blit.Constriction);
    else
        VideoContext->VideoProcessorSetOutputConstriction(Processor.Get(), FALSE, SIZE{});

    Background.RGBA.R = Job->Blit.Border.rgbRed / 255.0f;
    Background.RGBA.G = Job->Blit.Border.rgbGreen / 255.0f;
    Background.RGBA.B = Job->Blit.Border.rgbBlue / 255.0f;
    Background.RGBA.A = Job->Blit.Border.rgbAlpha / 255.0f;
    VideoContext->VideoProcessorSetOutputBackgroundColor(Processor.Get(), FALSE, &Background);

    /* Both fields of a frame name the same input frame */
    if (Job->Field == 0)
        InputFrame++;

    Stream.Enable = TRUE;
    Stream.OutputIndex = Job->IsInterlaced ? Job->Field : 0;
    Stream.InputFrameOrField = (UINT)InputFrame;
    Stream.pInputSurface = InputView.Get();
    if (PastFrames != 0 && PastView != nullptr)
    {
        Stream.PastFrames = 1;
        Stream.ppPastSurfaces = PastView.GetAddressOf();
    }

    hr = VideoContext->VideoProcessorBlt(Processor.Get(), OutputView.Get(), (UINT)OutputFrame, 1, &Stream);
    OutputFrame++;

    /* The adaptive deinterlacer looks back at the previous frame */
    if (PastFrames != 0 && (!Job->IsInterlaced || Job->Field == 1))
        PastView = InputView;
    return hr;
}

/* Planes of a mapped texture, which keep the second plane right below the first */
static
VOID
VpLocateMapped(
    _In_ const VP_FORMAT* Format,
    _In_ const D3D11_MAPPED_SUBRESOURCE* Mapped,
    _In_ UINT Height,
    _Out_ VP_PLANES* Planes)
{
    VpLocatePlanes(Format, static_cast<BYTE*>(Mapped->pData), (LONG)Mapped->RowPitch, Height, Planes);
}

HRESULT
VpDevicePath::BlitOnCpu(
    _In_ const VP_DEVICE_JOB* Job,
    _In_ ID3D11Texture2D* Source,
    _In_ UINT SourceIndex,
    _In_ ID3D11Texture2D* Target)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    ComPtr<ID3D11Texture2D> InputStaging;
    ComPtr<ID3D11Texture2D> OutputStaging;
    D3D11_MAPPED_SUBRESOURCE InputMap = {};
    D3D11_MAPPED_SUBRESOURCE OutputMap = {};
    VP_FRAME Input = {};
    VP_FRAME Output = {};
    HRESULT hr;

    Source->GetDesc(&Desc);
    Desc.Width = Job->InputWidth;
    Desc.Height = Job->InputHeight;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.SampleDesc.Count = 1;
    Desc.SampleDesc.Quality = 0;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    hr = Device->CreateTexture2D(&Desc, nullptr, &InputStaging);
    if (FAILED(hr))
        return hr;

    Target->GetDesc(&Desc);
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    Desc.MiscFlags = 0;
    hr = Device->CreateTexture2D(&Desc, nullptr, &OutputStaging);
    if (FAILED(hr))
        return hr;

    Context->CopySubresourceRegion(InputStaging.Get(), 0, 0, 0, 0, Source, SourceIndex, nullptr);
    hr = Context->Map(InputStaging.Get(), 0, D3D11_MAP_READ, 0, &InputMap);
    if (FAILED(hr))
        return hr;

    hr = Context->Map(OutputStaging.Get(), 0, D3D11_MAP_WRITE, 0, &OutputMap);
    if (FAILED(hr))
    {
        Context->Unmap(InputStaging.Get(), 0);
        return hr;
    }

    Input.Format = Job->InputFormat;
    Input.Width = Job->InputWidth;
    Input.Height = Job->InputHeight;
    Input.Color = Job->InputColor;
    VpLocateMapped(Job->InputFormat, &InputMap, Job->InputHeight, &Input.Planes);

    Output.Format = Job->OutputFormat;
    Output.Width = Job->OutputWidth;
    Output.Height = Job->OutputHeight;
    Output.Color = Job->OutputColor;
    VpLocateMapped(Job->OutputFormat, &OutputMap, Job->OutputHeight, &Output.Planes);

    hr = VpProcessFrame(&Input, &Output, &Job->Blit);

    Context->Unmap(OutputStaging.Get(), 0);
    Context->Unmap(InputStaging.Get(), 0);
    if (SUCCEEDED(hr))
        Context->CopyResource(Target, OutputStaging.Get());
    return hr;
}

HRESULT
VpDevicePath::Process(
    _In_ const VP_DEVICE_JOB* Job,
    _COM_Outptr_ IMFSample** Output)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Dxgi;
    ComPtr<ID3D11Texture2D> Source;
    ComPtr<ID3D11Texture2D> Target;
    ComPtr<IMFSample> Sample;
    ComPtr<IMFMediaBuffer> OutputBuffer;
    UINT SourceIndex = 0;
    HRESULT hr;

    *Output = nullptr;
    hr = Job->Input->GetBufferByIndex(0, &Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer.As(&Dxgi);
    if (FAILED(hr))
        return hr;

    hr = Dxgi->GetResource(IID_PPV_ARGS(&Source));
    if (SUCCEEDED(hr))
        hr = Dxgi->GetSubresourceIndex(&SourceIndex);
    if (FAILED(hr))
        return hr;

    hr = LockDevice();
    if (FAILED(hr))
        return hr;

    hr = PrepareProcessor(Job);
    if (SUCCEEDED(hr))
        hr = AllocateOutput(Job, &Sample, &Target);
    if (SUCCEEDED(hr))
    {
        BOOLEAN UseCpuOnce = (VideoContext1 == nullptr && VpNeedsVideoContext1(Job));

        if (!UseCpu && !UseCpuOnce)
        {
            hr = Blit(Job, Source.Get(), SourceIndex, Target.Get());

            /* Some conversions the processor lists are refused at blit time, those go through the CPU from then on */
            if (FAILED(hr))
            {
                RX_TRACE(L"processor blit failed 0x%08lX, converting on the CPU", hr);
                UseCpu = TRUE;
            }
        }

        if (UseCpu || UseCpuOnce)
            hr = BlitOnCpu(Job, Source.Get(), SourceIndex, Target.Get());
    }

    UnlockDevice();
    if (FAILED(hr))
    {
        RX_TRACE(L"device blit %S -> %S failed 0x%08lX", (PCSTR)&Job->InputFormat->Code, (PCSTR)&Job->OutputFormat->Code, hr);
        return hr;
    }

    /* The buffer reports the size the frame would take in system memory */
    if (SUCCEEDED(Sample->GetBufferByIndex(0, &OutputBuffer)))
        OutputBuffer->SetCurrentLength(VpGetImageSize(Job->OutputFormat, Job->OutputWidth, Job->OutputHeight));

    *Output = Sample.Detach();
    return S_OK;
}
