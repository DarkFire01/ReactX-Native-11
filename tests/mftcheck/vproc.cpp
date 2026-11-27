/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Video processor transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mftcheck.hpp"

#include <wmcodecdsp.h>
#include <windows.media.h>
#include <winstring.h>

#include <algorithm>

/* HSTRING helpers for the runtime class name check */
#pragma comment(lib, "runtimeobject.lib")

static
HRESULT
VpCreate(
    _COM_Outptr_ IMFTransform** Transform)
{
    return McCreateObject(L"msvproc.dll", CLSID_VideoProcessorMFT, IID_PPV_ARGS(Transform));
}

static
ComPtr<IMFMediaType>
VpMakeType(
    _In_ REFGUID Subtype,
    _In_ UINT Width,
    _In_ UINT Height)
{
    ComPtr<IMFMediaType> Type;

    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    if (Width != 0)
        MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Width, Height);
    return Type;
}

static
VOID
VpExploreTypes(VOID)
{
    ComPtr<IMFTransform> Vp;
    ComPtr<IMFMediaType> Type;
    CHAR Key[128];

    if (FAILED(VpCreate(&Vp)))
        return;

    Type = VpMakeType(MFVideoFormat_NV12, 0, 0);
    McReport("x.input_nosize", "%s", McHr(Vp->SetInputType(0, Type.Get(), 0)).c_str());
    Type = VpMakeType(MFVideoFormat_NV12, 640, 480);
    McReport("x.input_size_only", "%s", McHr(Vp->SetInputType(0, Type.Get(), 0)).c_str());
    {
        ComPtr<IMFMediaType> Current;
        Vp->GetInputCurrentType(0, &Current);
        McReport("x.input_current", "%s", McDescribeType(Current.Get()).c_str());
    }
    McListOutputTypes("x.out_after_nv12", Vp.Get());
    McReportStreamInfo("x.nv12", Vp.Get());

    Type = VpMakeType(MFVideoFormat_RGB32, 1280, 720);
    McReport("x.output_rgb32_720", "%s", McHr(Vp->SetOutputType(0, Type.Get(), 0)).c_str());
    {
        ComPtr<IMFMediaType> Current;
        Vp->GetOutputCurrentType(0, &Current);
        McReport("x.output_current", "%s", McDescribeType(Current.Get()).c_str());
    }
    McReportStreamInfo("x.nv12_rgb32", Vp.Get());
    {
        DWORD Flags = 0;
        McReport("x.input_status", "%s 0x%lx", McHr(Vp->GetInputStatus(0, &Flags)).c_str(), Flags);
        Flags = 0;
        McReport("x.output_status", "%s 0x%lx", McHr(Vp->GetOutputStatus(&Flags)).c_str(), Flags);
    }
    McListOutputTypes("x.out_after_both", Vp.Get());

    /* Every input subtype it lists, then every output subtype against NV12 input */
    for (DWORD Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Listed;
        ComPtr<IMFTransform> Fresh;
        GUID Subtype;
        DWORD Count = 0;

        if (FAILED(Vp->GetInputAvailableType(0, Index, &Listed)))
            break;
        Listed->GetGUID(MF_MT_SUBTYPE, &Subtype);
        VpCreate(&Fresh);
        Type = VpMakeType(Subtype, 640, 480);
        sprintf_s(Key, "x.in.%s", McGuidName(Subtype).c_str());
        HRESULT hr = Fresh->SetInputType(0, Type.Get(), 0);
        for (;; Count++)
        {
            ComPtr<IMFMediaType> Out;
            if (FAILED(Fresh->GetOutputAvailableType(0, Count, &Out)))
                break;
        }
        McReport(Key, "%s outputs=%lu", McHr(hr).c_str(), Count);
        if (Index == 0)
            McListOutputTypes("x.in0.outputs", Fresh.Get());

        ComPtr<IMFTransform> Out;
        VpCreate(&Out);
        Out->SetInputType(0, VpMakeType(MFVideoFormat_NV12, 640, 480).Get(), 0);
        sprintf_s(Key, "x.out.%s", McGuidName(Subtype).c_str());
        McReport(Key, "%s", McHr(Out->SetOutputType(0, Type.Get(), 0)).c_str());
    }
}

static
std::string
VpShortName(
    _In_ REFGUID Subtype)
{
    std::string Name = McGuidName(Subtype);

    if (Name.rfind("fourcc:", 0) == 0)
        return Name.substr(7);
    if (Name.rfind("tag:", 0) == 0)
        return Name.substr(4);
    if (Subtype.Data1 == 0x50)
        return "0x0050";
    return Name;
}

static
std::string
VpListOutputs(
    _In_ IMFTransform* Vp)
{
    std::string Text;

    for (DWORD Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Out;
        GUID Subtype;

        if (FAILED(Vp->GetOutputAvailableType(0, Index, &Out)))
            break;
        Out->GetGUID(MF_MT_SUBTYPE, &Subtype);
        Text += VpShortName(Subtype) + " ";
    }
    return Text;
}

static
VOID
VpExploreMatrix(
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_z_ PCSTR Mode)
{
    ComPtr<IMFTransform> Lister;
    CHAR Key[128];

    VpCreate(&Lister);
    if (Manager != nullptr)
        McReport("m.set_manager", "%s", McHr(Lister->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager)).c_str());
    {
        std::string Inputs;
        for (DWORD Index = 0;; Index++)
        {
            ComPtr<IMFMediaType> Listed;
            GUID Subtype;
            if (FAILED(Lister->GetInputAvailableType(0, Index, &Listed)))
                break;
            Listed->GetGUID(MF_MT_SUBTYPE, &Subtype);
            Inputs += VpShortName(Subtype) + " ";
        }
        sprintf_s(Key, "m.%s.inputs", Mode);
        McReport(Key, "%s", Inputs.c_str());
    }

    for (DWORD Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Listed;
        ComPtr<IMFTransform> Fresh;
        GUID Subtype;
        HRESULT hr;

        if (FAILED(Lister->GetInputAvailableType(0, Index, &Listed)))
            break;
        Listed->GetGUID(MF_MT_SUBTYPE, &Subtype);
        VpCreate(&Fresh);
        if (Manager != nullptr)
            Fresh->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager);
        hr = Fresh->SetInputType(0, VpMakeType(Subtype, 640, 480).Get(), 0);
        sprintf_s(Key, "m.%s.%s", Mode, VpShortName(Subtype).c_str());
        McReport(Key, "%s %s", McHr(hr).c_str(), VpListOutputs(Fresh.Get()).c_str());
    }
}

static
VOID
VpExploreProcess(
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_z_ PCSTR Mode,
    _In_ REFGUID InSub,
    _In_ REFGUID OutSub,
    _In_ UINT OutWidth,
    _In_ UINT OutHeight)
{
    ComPtr<IMFTransform> Vp;
    CHAR Key[160];
    UINT32 InSize = 0;
    HRESULT hr;

    VpCreate(&Vp);
    if (Manager != nullptr)
        Vp->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager);

    ComPtr<IMFMediaType> In = VpMakeType(InSub, 640, 480);
    MFSetAttributeRatio(In.Get(), MF_MT_FRAME_RATE, 30, 1);
    hr = Vp->SetInputType(0, In.Get(), 0);
    sprintf_s(Key, "p.%s.set_input", Mode);
    McReport(Key, "%s", McHr(hr).c_str());
    hr = Vp->SetOutputType(0, VpMakeType(OutSub, OutWidth, OutHeight).Get(), 0);
    sprintf_s(Key, "p.%s.set_output", Mode);
    McReport(Key, "%s", McHr(hr).c_str());
    sprintf_s(Key, "p.%s", Mode);
    McReportStreamInfo(Key, Vp.Get());
    {
        ComPtr<IMFAttributes> Attributes;
        Vp->GetAttributes(&Attributes);
        sprintf_s(Key, "p.%s.attributes", Mode);
        McDumpAttributes(Key, Attributes.Get());
        Attributes.Reset();
        Vp->GetOutputStreamAttributes(0, &Attributes);
        sprintf_s(Key, "p.%s.output_attributes", Mode);
        McDumpAttributes(Key, Attributes.Get());
    }

    MFCalculateImageSize(InSub, 640, 480, &InSize);
    std::vector<UINT8> Frame(InSize, 0x80);

    for (UINT Index = 0; Index < 3; Index++)
    {
        ComPtr<IMFSample> Sample;
        McMakeMemorySample(Frame.data(), InSize, Index * 333333, 333333, &Sample);
        Sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
        Sample->SetUINT64(MFSampleExtension_DeviceTimestamp, 77);
        if (Index == 0)
        {
            MFT_OUTPUT_DATA_BUFFER Early = {};
            DWORD Status = 0;
            sprintf_s(Key, "p.%s.output_before_input", Mode);
            McReport(Key, "%s", McHr(Vp->ProcessOutput(0, 1, &Early, &Status)).c_str());
        }
        hr = Vp->ProcessInput(0, Sample.Get(), 0);
        sprintf_s(Key, "p.%s.input.%u", Mode, Index);
        McReport(Key, "%s", McHr(hr).c_str());
        if (Index == 0)
        {
            DWORD Flags = 0;
            hr = Vp->ProcessInput(0, Sample.Get(), 0);
            sprintf_s(Key, "p.%s.input_again", Mode);
            McReport(Key, "%s", McHr(hr).c_str());
            Vp->GetInputStatus(0, &Flags);
            sprintf_s(Key, "p.%s.input_status_full", Mode);
            McReport(Key, "0x%lx", Flags);
            Flags = 0;
            Vp->GetOutputStatus(&Flags);
            sprintf_s(Key, "p.%s.output_status_full", Mode);
            McReport(Key, "0x%lx", Flags);
        }

        for (UINT Pass = 0; Pass < 3; Pass++)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Output = {};
            ComPtr<IMFSample> Out;
            ComPtr<IMFMediaBuffer> Buffer;
            DWORD Status = 0;

            Vp->GetOutputStreamInfo(0, &Info);
            if (!(Info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES))
            {
                MFCreateSample(&Out);
                MFCreateMemoryBuffer(Info.cbSize, &Buffer);
                Out->AddBuffer(Buffer.Get());
                Output.pSample = Out.Get();
            }
            hr = Vp->ProcessOutput(0, 1, &Output, &Status);
            sprintf_s(Key, "p.%s.output.%u.%u", Mode, Index, Pass);
            if (SUCCEEDED(hr) && Output.pSample != nullptr)
            {
                LONGLONG Time = -1;
                LONGLONG Duration = -1;
                DWORD Length = 0;
                ComPtr<IMFMediaBuffer> First;
                ComPtr<IMFDXGIBuffer> Dxgi;
                std::string Kind = "memory";

                Output.pSample->GetSampleTime(&Time);
                Output.pSample->GetSampleDuration(&Duration);
                Output.pSample->GetBufferByIndex(0, &First);
                First->GetCurrentLength(&Length);
                if (SUCCEEDED(First.As(&Dxgi)))
                {
                    ComPtr<ID3D11Texture2D> Texture;
                    D3D11_TEXTURE2D_DESC Desc = {};
                    UINT Sub = 0;
                    CHAR Text[128];
                    Dxgi->GetResource(IID_PPV_ARGS(&Texture));
                    Dxgi->GetSubresourceIndex(&Sub);
                    if (Texture)
                        Texture->GetDesc(&Desc);
                    sprintf_s(Text, "dxgi fmt=%u %ux%u array=%u bind=0x%x misc=0x%x usage=%u sub=%u", Desc.Format, Desc.Width, Desc.Height,
                              Desc.ArraySize, Desc.BindFlags, Desc.MiscFlags, Desc.Usage, Sub);
                    Kind = Text;
                }
                McReport(Key, "%s status=0x%lx stream=0x%lx time=%lld dur=%lld len=%lu kind=%s", McHr(hr).c_str(), Status,
                         Output.dwStatus, Time, Duration, Length, Kind.c_str());
                {
                    ComPtr<IMFAttributes> Attributes;
                    Output.pSample->QueryInterface(IID_PPV_ARGS(&Attributes));
                    sprintf_s(Key, "p.%s.output.%u.%u.attributes", Mode, Index, Pass);
                    McReport(Key, "%s", McDescribeType(Attributes.Get()).c_str());
                }
                if (Output.pSample != Out.Get())
                    Output.pSample->Release();
            }
            else
            {
                McReport(Key, "%s status=0x%lx stream=0x%lx", McHr(hr).c_str(), Status, Output.dwStatus);
            }
            if (Output.pEvents != nullptr)
                Output.pEvents->Release();
            if (FAILED(hr))
                break;
        }
    }

    sprintf_s(Key, "p.%s.drain", Mode);
    McReport(Key, "%s", McHr(Vp->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
}

static
VOID
VpExploreFormats(
    _In_ ID3D11Device* Device)
{
    static const DXGI_FORMAT Formats[] =
    {
        DXGI_FORMAT_NV12, DXGI_FORMAT_P010, DXGI_FORMAT_P016, DXGI_FORMAT_YUY2, DXGI_FORMAT_AYUV, DXGI_FORMAT_Y410, DXGI_FORMAT_Y416,
        DXGI_FORMAT_Y210, DXGI_FORMAT_Y216, DXGI_FORMAT_NV11, DXGI_FORMAT_420_OPAQUE, DXGI_FORMAT_P208, DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT,
        DXGI_FORMAT_B5G6R5_UNORM, DXGI_FORMAT_B5G5R5A1_UNORM, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM,
        DXGI_FORMAT_A8P8, DXGI_FORMAT_P8,
    };
    ComPtr<ID3D11VideoDevice> Video;
    ComPtr<ID3D11VideoProcessorEnumerator> Enumerator;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = {};
    CHAR Key[96];

    Device->QueryInterface(IID_PPV_ARGS(&Video));
    Content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    Content.InputWidth = 640;
    Content.InputHeight = 480;
    Content.OutputWidth = 640;
    Content.OutputHeight = 480;
    Content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (Video == nullptr || FAILED(Video->CreateVideoProcessorEnumerator(&Content, &Enumerator)))
        return;

    for (DXGI_FORMAT Format : Formats)
    {
        UINT Flags = 0;
        UINT Support = 0;

        Enumerator->CheckVideoProcessorFormat(Format, &Flags);
        Device->CheckFormatSupport(Format, &Support);
        sprintf_s(Key, "f.%u", Format);
        McReport(Key, "vp=0x%x fmt=0x%x", Flags, Support);
    }
}

/* What the processor reports about itself through the WinRT and control interfaces */
static
VOID
VpExploreControl(VOID)
{
    ComPtr<IMFTransform> Vp;
    ComPtr<IInspectable> Inspectable;
    ComPtr<IMFVideoProcessorControl3> Control;
    ComPtr<IMFMediaType> Natural;
    ComPtr<IUnknown> Extension;
    MFARGB Border = { 0x10, 0x20, 0x30, 0xFF };
    RECT Rect = { 0, 0, 320, 240 };
    SIZE Size = { 320, 240 };
    HSTRING Name = nullptr;
    TrustLevel Trust = BaseTrust;
    ULONG IidCount = 0;
    IID* Iids = nullptr;
    UINT Support = 0;
    HRESULT hr;

    if (FAILED(VpCreate(&Vp)))
        return;

    hr = Vp->QueryInterface(__uuidof(ABI::Windows::Media::IMediaExtension), &Extension);
    McReport("c.qi.IMediaExtension", "%s", McHr(hr).c_str());
    if (SUCCEEDED(Vp.As(&Inspectable)))
    {
        hr = Inspectable->GetRuntimeClassName(&Name);
        McReport("c.runtime_class", "%s %ls", McHr(hr).c_str(), Name != nullptr ? WindowsGetStringRawBuffer(Name, nullptr) : L"");
        WindowsDeleteString(Name);
        hr = Inspectable->GetTrustLevel(&Trust);
        McReport("c.trust", "%s %d", McHr(hr).c_str(), (INT)Trust);
        hr = Inspectable->GetIids(&IidCount, &Iids);
        McReport("c.iids", "%s %lu", McHr(hr).c_str(), IidCount);
        for (ULONG Index = 0; Index < IidCount; Index++)
        {
            CHAR Key[64];

            sprintf_s(Key, "c.iids.%lu", Index);
            McReport(Key, "%s", McGuidName(Iids[Index]).c_str());
        }
        CoTaskMemFree(Iids);
    }

    if (FAILED(Vp.As(&Control)))
        return;

    McReport("c.border", "%s", McHr(Control->SetBorderColor(&Border)).c_str());
    McReport("c.border_null", "%s", McHr(Control->SetBorderColor(nullptr)).c_str());
    McReport("c.source", "%s", McHr(Control->SetSourceRectangle(&Rect)).c_str());
    McReport("c.source_null", "%s", McHr(Control->SetSourceRectangle(nullptr)).c_str());
    McReport("c.dest", "%s", McHr(Control->SetDestinationRectangle(&Rect)).c_str());
    McReport("c.dest_null", "%s", McHr(Control->SetDestinationRectangle(nullptr)).c_str());
    McReport("c.mirror", "%s", McHr(Control->SetMirror(MIRROR_HORIZONTAL)).c_str());
    McReport("c.mirror_bad", "%s", McHr(Control->SetMirror((MF_VIDEO_PROCESSOR_MIRROR)7)).c_str());
    McReport("c.mirror_none", "%s", McHr(Control->SetMirror(MIRROR_NONE)).c_str());
    McReport("c.rotation", "%s", McHr(Control->SetRotation(ROTATION_NORMAL)).c_str());
    McReport("c.rotation_bad", "%s", McHr(Control->SetRotation((MF_VIDEO_PROCESSOR_ROTATION)5)).c_str());
    McReport("c.rotation_none", "%s", McHr(Control->SetRotation(ROTATION_NONE)).c_str());
    McReport("c.constrict", "%s", McHr(Control->SetConstrictionSize(&Size)).c_str());
    McReport("c.constrict_null", "%s", McHr(Control->SetConstrictionSize(nullptr)).c_str());
    McReport("c.override_90", "%s", McHr(Control->SetRotationOverride(90)).c_str());
    McReport("c.override_45", "%s", McHr(Control->SetRotationOverride(45)).c_str());
    McReport("c.override_0", "%s", McHr(Control->SetRotationOverride(0)).c_str());
    McReport("c.hw_effects_on", "%s", McHr(Control->EnableHardwareEffects(TRUE)).c_str());
    McReport("c.hw_effects_off", "%s", McHr(Control->EnableHardwareEffects(FALSE)).c_str());
    hr = Control->GetSupportedHardwareEffects(&Support);
    McReport("c.hw_support", "%s 0x%x", McHr(hr).c_str(), Support);
    /* GetNaturalOutputType before an input type crashes the system processor */
    hr = Control->EnableSphericalVideoProcessing(TRUE, MFVideoSphericalFormat_Equirectangular, MFVideoSphericalProjectionMode_Spherical);
    McReport("c.spherical_on", "%s", McHr(hr).c_str());
    hr = Control->EnableSphericalVideoProcessing(FALSE, MFVideoSphericalFormat_Unsupported, MFVideoSphericalProjectionMode_Spherical);
    McReport("c.spherical_off", "%s", McHr(hr).c_str());
    McReport("c.spherical_props", "%s", McHr(Control->SetSphericalVideoProperties(0, 0, 0, 1, 90)).c_str());
    McReport("c.output_device_null", "%s", McHr(Control->SetOutputDevice(nullptr)).c_str());

    {
        ComPtr<IMFMediaType> In = VpMakeType(MFVideoFormat_YUY2, 640, 480);

        MFSetAttributeRatio(In.Get(), MF_MT_FRAME_RATE, 30000, 1001);
        MFSetAttributeRatio(In.Get(), MF_MT_PIXEL_ASPECT_RATIO, 4, 3);
        In->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
        In->SetUINT32(MF_MT_VIDEO_ROTATION, 90);
        In->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        Vp->SetInputType(0, In.Get(), 0);
        Natural.Reset();
        hr = Control->GetNaturalOutputType(&Natural);
        McReport("c.natural", "%s %s", McHr(hr).c_str(), McDescribeType(Natural.Get()).c_str());
        Control->SetRotation(ROTATION_NORMAL);
        Natural.Reset();
        hr = Control->GetNaturalOutputType(&Natural);
        McReport("c.natural_rotated", "%s %s", McHr(hr).c_str(), McDescribeType(Natural.Get()).c_str());
        Natural.Reset();
        hr = Vp->GetOutputAvailableType(0, 0, &Natural);
        McReport("c.output_0_full", "%s %s", McHr(hr).c_str(), McDescribeType(Natural.Get()).c_str());
    }
}

static
ComPtr<IMFMediaType>
VpMakeAudioType(VOID)
{
    ComPtr<IMFMediaType> Audio;

    MFCreateMediaType(&Audio);
    Audio->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Audio->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    return Audio;
}

/* SetInputType and SetOutputType rules beyond the plain subtype matrix */
static
VOID
VpExploreTypeRules(VOID)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Subtype;
        UINT Width;
        UINT Height;
    } Sizes[] =
    {
        { "nv12_odd_w", &MFVideoFormat_NV12, 641, 480 },
        { "nv12_odd_h", &MFVideoFormat_NV12, 640, 481 },
        { "nv12_tiny", &MFVideoFormat_NV12, 2, 2 },
        { "nv12_1x1", &MFVideoFormat_NV12, 1, 1 },
        { "nv12_huge", &MFVideoFormat_NV12, 16384, 16384 },
        { "nv12_wide", &MFVideoFormat_NV12, 32768, 16 },
        { "yuy2_odd_w", &MFVideoFormat_YUY2, 641, 480 },
        { "yuy2_odd_h", &MFVideoFormat_YUY2, 640, 481 },
        { "rgb32_odd", &MFVideoFormat_RGB32, 641, 481 },
        { "i420_odd_w", &MFVideoFormat_I420, 641, 480 },
        { "zero", &MFVideoFormat_NV12, 0, 0 },
    };
    ComPtr<IMFTransform> Vp;
    ComPtr<IMFMediaType> Current;
    CHAR Key[96];
    HRESULT hr;

    for (const auto& Each : Sizes)
    {
        ComPtr<IMFTransform> Fresh;
        ComPtr<IMFMediaType> Sized = VpMakeType(*Each.Subtype, 1, 1);

        VpCreate(&Fresh);
        MFSetAttributeSize(Sized.Get(), MF_MT_FRAME_SIZE, Each.Width, Each.Height);
        sprintf_s(Key, "t.in.%s", Each.Name);
        McReport(Key, "%s", McHr(Fresh->SetInputType(0, Sized.Get(), 0)).c_str());
        Fresh.Reset();
        VpCreate(&Fresh);
        sprintf_s(Key, "t.out.%s", Each.Name);
        McReport(Key, "%s", McHr(Fresh->SetOutputType(0, Sized.Get(), 0)).c_str());
    }

    VpCreate(&Vp);
    McReport("t.output_first", "%s", McHr(Vp->SetOutputType(0, VpMakeType(MFVideoFormat_RGB32, 320, 240).Get(), 0)).c_str());
    Vp->GetOutputCurrentType(0, &Current);
    McReport("t.output_first.current", "%s", McDescribeType(Current.Get()).c_str());
    McListInputTypes("t.output_first.inputs", Vp.Get());
    McReportStreamInfo("t.output_first", Vp.Get());
    hr = Vp->SetInputType(0, VpMakeType(MFVideoFormat_NV12, 640, 480).Get(), 0);
    McReport("t.output_first.input", "%s", McHr(hr).c_str());
    hr = Vp->SetInputType(0, VpMakeType(MFVideoFormat_YUY2, 640, 480).Get(), MFT_SET_TYPE_TEST_ONLY);
    McReport("t.output_first.input_test", "%s", McHr(hr).c_str());
    Current.Reset();
    Vp->GetInputCurrentType(0, &Current);
    McReport("t.output_first.input_current", "%s", McDescribeType(Current.Get()).c_str());
    McReport("t.input_change", "%s", McHr(Vp->SetInputType(0, VpMakeType(MFVideoFormat_YUY2, 1280, 720).Get(), 0)).c_str());
    Current.Reset();
    hr = Vp->GetOutputCurrentType(0, &Current);
    McReport("t.input_change.output", "%s %s", McHr(hr).c_str(), McDescribeType(Current.Get()).c_str());
    McReport("t.clear_input", "%s", McHr(Vp->SetInputType(0, nullptr, 0)).c_str());
    Current.Reset();
    hr = Vp->GetOutputCurrentType(0, &Current);
    McReport("t.clear_input.output", "%s", McHr(hr).c_str());
    McReport("t.clear_output", "%s", McHr(Vp->SetOutputType(0, nullptr, 0)).c_str());
    McReport("t.bad_stream", "%s", McHr(Vp->SetInputType(1, VpMakeType(MFVideoFormat_NV12, 640, 480).Get(), 0)).c_str());
    McReport("t.audio", "%s", McHr(Vp->SetInputType(0, VpMakeAudioType().Get(), 0)).c_str());

    {
        ComPtr<IMFMediaType> In = VpMakeType(MFVideoFormat_NV12, 640, 480);
        ComPtr<IMFMediaType> Out = VpMakeType(MFVideoFormat_RGB32, 640, 480);
        ComPtr<IMFTransform> Rates;

        VpCreate(&Rates);
        MFSetAttributeRatio(In.Get(), MF_MT_FRAME_RATE, 30, 1);
        In->SetUINT32(MF_MT_DEFAULT_STRIDE, 1024);
        In->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_FieldInterleavedUpperFirst);
        MFSetAttributeRatio(Out.Get(), MF_MT_FRAME_RATE, 60, 1);
        McReport("t.rate.input", "%s", McHr(Rates->SetInputType(0, In.Get(), 0)).c_str());
        McReport("t.rate.output", "%s", McHr(Rates->SetOutputType(0, Out.Get(), 0)).c_str());
        McReportStreamInfo("t.rate", Rates.Get());
        Out->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)-2560);
        McReport("t.stride.output", "%s", McHr(Rates->SetOutputType(0, Out.Get(), 0)).c_str());
        McReportStreamInfo("t.stride", Rates.Get());
        Current.Reset();
        Rates->GetInputCurrentType(0, &Current);
        McReport("t.rate.input_current", "%s", McDescribeType(Current.Get()).c_str());
        Current.Reset();
        Rates->GetOutputCurrentType(0, &Current);
        McReport("t.rate.output_current", "%s", McDescribeType(Current.Get()).c_str());
    }
}

static
BOOLEAN
VpIsTwoPlane(
    _In_ DXGI_FORMAT Format)
{
    return Format == DXGI_FORMAT_NV12 || Format == DXGI_FORMAT_P010 || Format == DXGI_FORMAT_P016;
}

/* A device texture holding Data, laid out the way MFCalculateImageSize lays out the subtype */
static
HRESULT
VpMakeTextureSample(
    _In_ ID3D11Device* Device,
    _In_ DXGI_FORMAT Format,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ const std::vector<UINT8>& Data,
    _COM_Outptr_ IMFSample** Sample)
{
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<ID3D11Texture2D> Staging;
    ComPtr<ID3D11Texture2D> Texture;
    ComPtr<IMFMediaBuffer> Buffer;
    D3D11_TEXTURE2D_DESC Desc = {};
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    UINT Lines = VpIsTwoPlane(Format) ? Height * 3 / 2 : Height;
    UINT Bytes = (UINT)(Data.size() / Lines);
    UINT Row;
    HRESULT hr;

    *Sample = nullptr;
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = Format;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Staging);
    if (FAILED(hr))
        return hr;

    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.CPUAccessFlags = 0;
    /* Decoder output is what feeds the processor in practice, so YUV input is a decoder surface */
    if (Format == DXGI_FORMAT_B8G8R8X8_UNORM || Format == DXGI_FORMAT_B8G8R8A8_UNORM)
        Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    else
        Desc.BindFlags = D3D11_BIND_DECODER;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Texture);
    if (FAILED(hr))
        return hr;

    Device->GetImmediateContext(&Context);
    hr = Context->Map(Staging.Get(), 0, D3D11_MAP_WRITE, 0, &Mapped);
    if (FAILED(hr))
        return hr;
    for (Row = 0; Row < Lines; Row++)
        memcpy(static_cast<UINT8*>(Mapped.pData) + (SIZE_T)Row * Mapped.RowPitch, Data.data() + (SIZE_T)Row * Bytes, Bytes);
    Context->Unmap(Staging.Get(), 0);
    Context->CopyResource(Texture.Get(), Staging.Get());

    hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Texture.Get(), 0, FALSE, &Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->SetCurrentLength((DWORD)Data.size());
    if (SUCCEEDED(hr))
        hr = MFCreateSample(Sample);
    if (SUCCEEDED(hr))
        hr = (*Sample)->AddBuffer(Buffer.Get());
    return hr;
}

static
DXGI_FORMAT
VpDxgiFormat(
    _In_ REFGUID Subtype)
{
    if (Subtype == MFVideoFormat_NV12)
        return DXGI_FORMAT_NV12;
    if (Subtype == MFVideoFormat_P010)
        return DXGI_FORMAT_P010;
    if (Subtype == MFVideoFormat_YUY2)
        return DXGI_FORMAT_YUY2;
    if (Subtype == MFVideoFormat_RGB32)
        return DXGI_FORMAT_B8G8R8X8_UNORM;
    if (Subtype == MFVideoFormat_ARGB32)
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    return DXGI_FORMAT_UNKNOWN;
}

static
std::string
VpDescribeOutput(
    _In_ IMFSample* Sample)
{
    ComPtr<IMFMediaBuffer> First;
    ComPtr<IMFDXGIBuffer> Dxgi;
    ComPtr<IMFAttributes> Attributes;
    LONGLONG Time = -1;
    LONGLONG Duration = -1;
    DWORD Count = 0;
    DWORD Length = 0;
    CHAR Text[256];
    std::string Kind = "memory";

    Sample->GetSampleTime(&Time);
    Sample->GetSampleDuration(&Duration);
    Sample->GetBufferCount(&Count);
    Sample->GetBufferByIndex(0, &First);
    if (First != nullptr)
        First->GetCurrentLength(&Length);
    if (First != nullptr && SUCCEEDED(First.As(&Dxgi)))
    {
        ComPtr<ID3D11Texture2D> Texture;
        D3D11_TEXTURE2D_DESC Desc = {};
        UINT Sub = 0;

        Dxgi->GetResource(IID_PPV_ARGS(&Texture));
        Dxgi->GetSubresourceIndex(&Sub);
        if (Texture != nullptr)
            Texture->GetDesc(&Desc);
        sprintf_s(Text, "dxgi fmt=%u %ux%u array=%u bind=0x%x misc=0x%x usage=%u cpu=0x%x sub=%u", Desc.Format, Desc.Width,
                  Desc.Height, Desc.ArraySize, Desc.BindFlags, Desc.MiscFlags, Desc.Usage, Desc.CPUAccessFlags, Sub);
        Kind = Text;
    }

    Sample->QueryInterface(IID_PPV_ARGS(&Attributes));
    sprintf_s(Text, "time=%lld dur=%lld buffers=%lu len=%lu kind=", Time, Duration, Count, Length);
    return Text + Kind + " " + McDescribeType(Attributes.Get());
}

/* Sample handling details: attributes, timestamps, fields, flush and drain */
static
VOID
VpExploreSamples(
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_opt_ ID3D11Device* Device,
    _In_z_ PCSTR Mode,
    _In_ UINT32 Interlace)
{
    ComPtr<IMFTransform> Vp;
    ComPtr<IMFMediaType> In;
    std::vector<UINT8> Frame;
    CHAR Key[128];
    HRESULT hr;

    if (Manager != nullptr && Device == nullptr)
        return;
    if (FAILED(VpCreate(&Vp)))
        return;
    if (Manager != nullptr)
        Vp->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager);

    In = VpMakeType(MFVideoFormat_NV12, 640, 480);
    MFSetAttributeRatio(In.Get(), MF_MT_FRAME_RATE, 30, 1);
    if (Interlace != 0)
        In->SetUINT32(MF_MT_INTERLACE_MODE, Interlace);
    Vp->SetInputType(0, In.Get(), 0);
    Vp->SetOutputType(0, VpMakeType(MFVideoFormat_RGB32, 640, 480).Get(), 0);
    sprintf_s(Key, "s.%s", Mode);
    McReportStreamInfo(Key, Vp.Get());
    McMakePattern(Frame, 640, 480, 0);

    for (UINT Index = 0; Index < 4; Index++)
    {
        ComPtr<IMFSample> Sample;

        if (Index == 2)
        {
            sprintf_s(Key, "s.%s.flush", Mode);
            McReport(Key, "%s", McHr(Vp->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)).c_str());
        }

        if (Manager != nullptr)
            hr = VpMakeTextureSample(Device, DXGI_FORMAT_NV12, 640, 480, Frame, &Sample);
        else
            hr = McMakeMemorySample(Frame.data(), (DWORD)Frame.size(), -1, 0, &Sample);
        if (FAILED(hr))
            return;

        if (Index != 3)
            Sample->SetSampleTime(1000000 + (LONGLONG)Index * 333333);
        if (Index == 0)
            Sample->SetSampleDuration(333333);
        Sample->SetUINT32(MFSampleExtension_CleanPoint, Index == 0);
        Sample->SetUINT32(MFSampleExtension_Discontinuity, Index == 2);
        Sample->SetUINT32(MFSampleExtension_Interlaced, Index != 1);
        Sample->SetUINT32(MFSampleExtension_BottomFieldFirst, Index == 1);
        Sample->SetUINT32(MFSampleExtension_RepeatFirstField, 0);
        Sample->SetUINT64(MFSampleExtension_DeviceTimestamp, 77);
        Sample->SetUINT32(MFSampleExtension_FrameCorruption, 1);

        hr = Vp->ProcessInput(0, Sample.Get(), 0);
        sprintf_s(Key, "s.%s.input.%u", Mode, Index);
        McReport(Key, "%s", McHr(hr).c_str());

        if (Index == 1)
        {
            sprintf_s(Key, "s.%s.flush_pending", Mode);
            McReport(Key, "%s", McHr(Vp->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)).c_str());
        }

        for (UINT Pass = 0; Pass < 3; Pass++)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Output = {};
            ComPtr<IMFSample> Mine;
            ComPtr<IMFMediaBuffer> Buffer;
            DWORD Status = 0;

            Vp->GetOutputStreamInfo(0, &Info);
            if (!(Info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES))
            {
                MFCreateSample(&Mine);
                MFCreateMemoryBuffer(Info.cbSize, &Buffer);
                Mine->AddBuffer(Buffer.Get());
                Output.pSample = Mine.Get();
            }

            hr = Vp->ProcessOutput(0, 1, &Output, &Status);
            sprintf_s(Key, "s.%s.output.%u.%u", Mode, Index, Pass);
            if (SUCCEEDED(hr))
                McReport(Key, "%s status=0x%lx stream=0x%lx %s", McHr(hr).c_str(), Status, Output.dwStatus,
                         VpDescribeOutput(Output.pSample).c_str());
            else
                McReport(Key, "%s", McHr(hr).c_str());
            if (Output.pEvents != nullptr)
                Output.pEvents->Release();
            if (Output.pSample != nullptr && Output.pSample != Mine.Get())
                Output.pSample->Release();
            if (FAILED(hr))
                break;
        }
    }

    sprintf_s(Key, "s.%s.drain", Mode);
    McReport(Key, "%s", McHr(Vp->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)).c_str());
    sprintf_s(Key, "s.%s.eos", Mode);
    McReport(Key, "%s", McHr(Vp->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)).c_str());
    {
        MFT_OUTPUT_DATA_BUFFER Output = {};
        DWORD Status = 0;

        sprintf_s(Key, "s.%s.after_drain", Mode);
        McReport(Key, "%s", McHr(Vp->ProcessOutput(0, 1, &Output, &Status)).c_str());
        if (Output.pSample != nullptr)
            Output.pSample->Release();
    }

    {
        ComPtr<IMFSample> Sample;
        MFT_OUTPUT_DATA_BUFFER Output = {};
        DWORD Status = 0;

        McMakeMemorySample(Frame.data(), (DWORD)Frame.size(), -1, 0, &Sample);
        sprintf_s(Key, "s.%s.memory_no_time", Mode);
        McReport(Key, "%s", McHr(Vp->ProcessInput(0, Sample.Get(), 0)).c_str());
        sprintf_s(Key, "s.%s.bad_stream_input", Mode);
        McReport(Key, "%s", McHr(Vp->ProcessInput(1, Sample.Get(), 0)).c_str());
        sprintf_s(Key, "s.%s.null_input", Mode);
        McReport(Key, "%s", McHr(Vp->ProcessInput(0, nullptr, 0)).c_str());
        sprintf_s(Key, "s.%s.bad_count_output", Mode);
        McReport(Key, "%s", McHr(Vp->ProcessOutput(0, 2, &Output, &Status)).c_str());
    }
}

/* D3DFMT_A8B8G8R8, which mfapi.h has no name for */
static const GUID VpFormatABGR32 = { 32, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

/* Changes made to the processor before streaming, applied the same way to both copies */
struct VpSetup
{
    UINT32 Rotation = 0;
    BOOLEAN UseRotation = FALSE;
    UINT RotationOverride = 0;
    BOOLEAN UseOverride = FALSE;
    MF_VIDEO_PROCESSOR_MIRROR Mirror = MIRROR_NONE;
    const RECT* Source = nullptr;
    const RECT* Dest = nullptr;
    const MFARGB* Border = nullptr;
    const SIZE* Constriction = nullptr;
    UINT32 Interlace = 0;
    BOOLEAN KeepRotationMode = FALSE;
};

static
VOID
VpApplySetup(
    _In_ IMFTransform* Vp,
    _In_ const VpSetup& Setup)
{
    ComPtr<IMFVideoProcessorControl2> Control;

    if (FAILED(Vp->QueryInterface(IID_PPV_ARGS(&Control))))
        return;

    if (Setup.UseRotation && !Setup.KeepRotationMode)
        Control->SetRotation(ROTATION_NORMAL);
    if (Setup.UseOverride)
        Control->SetRotationOverride(Setup.RotationOverride);
    if (Setup.Mirror != MIRROR_NONE)
        Control->SetMirror(Setup.Mirror);
    if (Setup.Source != nullptr)
        Control->SetSourceRectangle(const_cast<RECT*>(Setup.Source));
    if (Setup.Dest != nullptr)
        Control->SetDestinationRectangle(const_cast<RECT*>(Setup.Dest));
    if (Setup.Border != nullptr)
        Control->SetBorderColor(const_cast<MFARGB*>(Setup.Border));
    if (Setup.Constriction != nullptr)
        Control->SetConstrictionSize(const_cast<SIZE*>(Setup.Constriction));
}

/* Pulls every output the processor has ready */
static
HRESULT
VpDrainOutputs(
    _In_ IMFTransform* Vp,
    _Inout_ std::vector<std::vector<UINT8>>& Outputs,
    _Inout_ std::string& Notes)
{
    CHAR Text[64];
    HRESULT hr;

    for (;;)
    {
        MFT_OUTPUT_STREAM_INFO Info = {};
        MFT_OUTPUT_DATA_BUFFER Output = {};
        ComPtr<IMFSample> Mine;
        ComPtr<IMFMediaBuffer> Buffer;
        std::vector<UINT8> Data;
        LONGLONG Time = -1;
        DWORD Status = 0;

        Vp->GetOutputStreamInfo(0, &Info);
        if (!(Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)))
        {
            BYTE* Bytes = nullptr;

            /* Zeroed, so whatever the processor leaves alone compares the same */
            MFCreateSample(&Mine);
            MFCreateMemoryBuffer(Info.cbSize, &Buffer);
            if (SUCCEEDED(Buffer->Lock(&Bytes, nullptr, nullptr)))
            {
                memset(Bytes, 0, Info.cbSize);
                Buffer->Unlock();
            }
            Mine->AddBuffer(Buffer.Get());
            Output.pSample = Mine.Get();
        }

        hr = Vp->ProcessOutput(0, 1, &Output, &Status);
        if (Output.pEvents != nullptr)
            Output.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_OK;
        if (FAILED(hr))
        {
            Notes += "output " + McHr(hr);
            return hr;
        }

        McReadSample(Output.pSample, Data);
        Output.pSample->GetSampleTime(&Time);
        sprintf_s(Text, "%lld:%zu ", Time, Data.size());
        Notes += Text;
        Outputs.push_back(std::move(Data));
        if (Output.pSample != Mine.Get())
            Output.pSample->Release();
    }
}

/* Runs the input frames through one processor and collects the outputs */
static
HRESULT
VpRun(
    _In_ BOOLEAN UseSystem,
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_opt_ ID3D11Device* Device,
    _In_ REFGUID InSub,
    _In_ UINT InWidth,
    _In_ UINT InHeight,
    _In_ REFGUID OutSub,
    _In_ UINT OutWidth,
    _In_ UINT OutHeight,
    _In_ const VpSetup& Setup,
    _In_ const std::vector<std::vector<UINT8>>& Inputs,
    _Out_ std::vector<std::vector<UINT8>>& Outputs,
    _Out_ std::string& Notes)
{
    ComPtr<IMFTransform> Vp;
    ComPtr<IMFMediaType> In;
    HRESULT hr;

    Outputs.clear();
    Notes.clear();
    if (UseSystem)
        hr = McCreateSystemObject(L"msvproc.dll", CLSID_VideoProcessorMFT, IID_PPV_ARGS(&Vp));
    else
        hr = VpCreate(&Vp);
    if (FAILED(hr))
        return hr;

    if (Manager != nullptr)
    {
        hr = Vp->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager);
        if (FAILED(hr))
            return hr;
    }

    In = VpMakeType(InSub, InWidth, InHeight);
    MFSetAttributeRatio(In.Get(), MF_MT_FRAME_RATE, 30, 1);
    if (Setup.UseRotation)
        In->SetUINT32(MF_MT_VIDEO_ROTATION, Setup.Rotation);
    if (Setup.Interlace != 0)
        In->SetUINT32(MF_MT_INTERLACE_MODE, Setup.Interlace);
    hr = Vp->SetInputType(0, In.Get(), 0);
    if (FAILED(hr))
    {
        Notes = "set_input " + McHr(hr);
        return hr;
    }

    hr = Vp->SetOutputType(0, VpMakeType(OutSub, OutWidth, OutHeight).Get(), 0);
    if (FAILED(hr))
    {
        Notes = "set_output " + McHr(hr);
        return hr;
    }

    VpApplySetup(Vp.Get(), Setup);
    Vp->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    for (SIZE_T Index = 0; Index < Inputs.size(); Index++)
    {
        ComPtr<IMFSample> Sample;

        if (Manager != nullptr)
            hr = VpMakeTextureSample(Device, VpDxgiFormat(InSub), InWidth, InHeight, Inputs[Index], &Sample);
        else
            hr = McMakeMemorySample(Inputs[Index].data(), (DWORD)Inputs[Index].size(), -1, 0, &Sample);
        if (FAILED(hr))
        {
            Notes = "make_input " + McHr(hr);
            return hr;
        }

        Sample->SetSampleTime((LONGLONG)Index * 333333);
        Sample->SetSampleDuration(333333);
        hr = Vp->ProcessInput(0, Sample.Get(), 0);
        if (FAILED(hr))
        {
            Notes += "input " + McHr(hr);
            return hr;
        }

        hr = VpDrainOutputs(Vp.Get(), Outputs, Notes);
        if (FAILED(hr))
            return hr;
    }

    Vp->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    Vp->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    hr = VpDrainOutputs(Vp.Get(), Outputs, Notes);
    Vp->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    return hr;
}

/* Frames of Subtype made from the NV12 pattern by the system processor */
static
HRESULT
VpMakeInputs(
    _In_ REFGUID Subtype,
    _In_opt_ const GUID* Via,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Count,
    _Out_ std::vector<std::vector<UINT8>>& Frames)
{
    std::vector<std::vector<UINT8>> Patterns(Count);
    std::vector<std::vector<UINT8>> Between;
    std::string Notes;
    VpSetup Plain;
    HRESULT hr;

    for (UINT Index = 0; Index < Count; Index++)
        McMakePattern(Patterns[Index], Width, Height, Index * 5);

    if (Subtype == MFVideoFormat_NV12)
    {
        Frames = Patterns;
        return S_OK;
    }

    /* The system processor treats P010 as HDR in system memory, so P010 input is widened here */
    if (Subtype == MFVideoFormat_P010)
    {
        Frames.resize(Count);
        for (UINT Index = 0; Index < Count; Index++)
        {
            Frames[Index].resize(Patterns[Index].size() * 2);
            for (SIZE_T Byte = 0; Byte < Patterns[Index].size(); Byte++)
            {
                Frames[Index][Byte * 2] = 0;
                Frames[Index][Byte * 2 + 1] = Patterns[Index][Byte];
            }
        }
        return S_OK;
    }

    /* Some subtypes can only be reached from NV12 through another one */
    if (Via == nullptr)
        return VpRun(TRUE, nullptr, nullptr, MFVideoFormat_NV12, Width, Height, Subtype, Width, Height, Plain, Patterns, Frames, Notes);

    hr = VpRun(TRUE, nullptr, nullptr, MFVideoFormat_NV12, Width, Height, *Via, Width, Height, Plain, Patterns, Between, Notes);
    if (FAILED(hr))
        return hr;

    return VpRun(TRUE, nullptr, nullptr, *Via, Width, Height, Subtype, Width, Height, Plain, Between, Frames, Notes);
}

static
BOOLEAN
VpIsWordFormat(
    _In_ REFGUID Subtype)
{
    return Subtype == MFVideoFormat_P010 || Subtype == MFVideoFormat_P016 || Subtype == MFVideoFormat_Y210 ||
           Subtype == MFVideoFormat_Y216 || Subtype == MFVideoFormat_Y416 || Subtype == MFVideoFormat_L16 ||
           Subtype == MFVideoFormat_D16;
}

/* Converts the same frames with the system processor and the one under test, then compares them */
static
VOID
VpCompare(
    _In_z_ PCSTR Name,
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_opt_ ID3D11Device* Device,
    _In_ REFGUID InSub,
    _In_ UINT InWidth,
    _In_ UINT InHeight,
    _In_ REFGUID OutSub,
    _In_ UINT OutWidth,
    _In_ UINT OutHeight,
    _In_ const VpSetup& Setup,
    _In_opt_ const GUID* Via = nullptr)
{
    std::vector<std::vector<UINT8>> Inputs;
    std::vector<std::vector<UINT8>> Reference;
    std::vector<std::vector<UINT8>> Tested;
    std::string ReferenceNotes;
    std::string TestedNotes;
    CHAR Key[128];
    double Worst = 99.0;
    HRESULT ReferenceHr;
    HRESULT TestedHr;
    HRESULT hr;

    hr = VpMakeInputs(InSub, Via, InWidth, InHeight, 3, Inputs);
    sprintf_s(Key, "v.%s", Name);
    if (FAILED(hr))
    {
        McReport(Key, "no input %s", McHr(hr).c_str());
        return;
    }

    ReferenceHr = VpRun(TRUE, Manager, Device, InSub, InWidth, InHeight, OutSub, OutWidth, OutHeight, Setup, Inputs, Reference,
                        ReferenceNotes);
    TestedHr = VpRun(FALSE, Manager, Device, InSub, InWidth, InHeight, OutSub, OutWidth, OutHeight, Setup, Inputs, Tested,
                     TestedNotes);
    sprintf_s(Key, "v.%s.result", Name);
    McReport(Key, "%s %s", McHr(TestedHr).c_str(), TestedNotes.c_str());
    if (McConfig.Verbose)
    {
        sprintf_s(Key, "v.%s.system", Name);
        McReport(Key, "%s %s", McHr(ReferenceHr).c_str(), ReferenceNotes.c_str());
    }

    if (FAILED(ReferenceHr) || FAILED(TestedHr) || Reference.size() != Tested.size())
        return;

    for (SIZE_T Index = 0; Index < Tested.size(); Index++)
    {
        double Psnr;

        if (Tested[Index].size() != Reference[Index].size())
        {
            Worst = 0;
            break;
        }

        /* Words of the 16 bit formats are compared by their high byte, since the low byte is below 8 bit precision */
        if (VpIsWordFormat(OutSub))
        {
            std::vector<UINT8> High[2];

            for (SIZE_T Byte = 1; Byte < Tested[Index].size(); Byte += 2)
            {
                High[0].push_back(Tested[Index][Byte]);
                High[1].push_back(Reference[Index][Byte]);
            }
            Psnr = McPsnr(High[0].data(), High[1].data(), High[0].size());
        }
        else
        {
            Psnr = McPsnr(Tested[Index].data(), Reference[Index].data(), Tested[Index].size());
        }
        if (McConfig.Verbose && Psnr < 30.0)
        {
            sprintf_s(Key, "v.%s.frame.%zu", Name, Index);
            McReport(Key, "psnr=%.1f", Psnr);
        }
        Worst = std::min(Worst, Psnr);
    }

    /* A few bytes of both first frames help to tell layout problems from filtering differences */
    if (Worst < 30.0 && McConfig.Verbose && !Tested.empty())
    {
        const std::vector<UINT8>& Mine = Tested[0];
        const std::vector<UINT8>& Theirs = Reference[0];
        SIZE_T Middle = Mine.size() / 2;
        std::string Text;
        CHAR Byte[4];

        for (SIZE_T Offset : { (SIZE_T)0, (SIZE_T)OutWidth * 2, Middle })
        {
            Text += "@" + std::to_string(Offset) + " mine";
            for (SIZE_T Index = Offset; Index < Offset + 16 && Index < Mine.size(); Index++)
            {
                sprintf_s(Byte, " %02X", Mine[Index]);
                Text += Byte;
            }
            Text += " system";
            for (SIZE_T Index = Offset; Index < Offset + 16 && Index < Theirs.size(); Index++)
            {
                sprintf_s(Byte, " %02X", Theirs[Index]);
                Text += Byte;
            }
            Text += " ";
        }
        sprintf_s(Key, "v.%s.bytes", Name);
        McReport(Key, "%s", Text.c_str());

        /* Upside down output is a common layout difference, so compare against the flipped frame too */
        {
            std::vector<UINT8> Flipped(Theirs.size());
            BOOLEAN IsTwoPlane = (OutSub == MFVideoFormat_NV12 || OutSub == MFVideoFormat_P010 || OutSub == MFVideoFormat_P016);
            SIZE_T Lines = IsTwoPlane ? OutHeight * 3 / 2 : OutHeight;
            SIZE_T Pitch = Theirs.size() / Lines;
            SIZE_T Row;

            for (Row = 0; Row < OutHeight; Row++)
                memcpy(&Flipped[Row * Pitch], &Theirs[(OutHeight - 1 - Row) * Pitch], Pitch);
            for (Row = OutHeight; Row < Lines; Row++)
                memcpy(&Flipped[Row * Pitch], &Theirs[(Lines - 1 - (Row - OutHeight)) * Pitch], Pitch);
            sprintf_s(Key, "v.%s.flipped_psnr", Name);
            McReport(Key, "%.1f", McPsnr(Mine.data(), Flipped.data(), std::min(Mine.size(), Flipped.size())));

            if (IsTwoPlane && Mine.size() == Theirs.size())
            {
                SIZE_T Luma = Pitch * OutHeight;

                sprintf_s(Key, "v.%s.plane_psnr", Name);
                McReport(Key, "%.1f %.1f", McPsnr(Mine.data(), Theirs.data(), Luma),
                         McPsnr(Mine.data() + Luma, Theirs.data() + Luma, Mine.size() - Luma));
            }
        }
    }

    sprintf_s(Key, "v.%s.match", Name);
    if (Worst >= 30.0 && !McConfig.Verbose)
        McReport(Key, "yes");
    else
        McReport(Key, "%s psnr=%.1f", Worst >= 30.0 ? "yes" : "no", Worst);
}

static
VOID
VpComparePixels(
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_opt_ ID3D11Device* Device)
{
    static const struct
    {
        PCSTR Name;
        const GUID* In;
        const GUID* Out;
        UINT Width;
        UINT Height;
    } Conversions[] =
    {
        { "nv12_rgb32", &MFVideoFormat_NV12, &MFVideoFormat_RGB32, 640, 480 },
        { "nv12_argb32", &MFVideoFormat_NV12, &MFVideoFormat_ARGB32, 640, 480 },
        { "nv12_yuy2", &MFVideoFormat_NV12, &MFVideoFormat_YUY2, 640, 480 },
        { "nv12_i420", &MFVideoFormat_NV12, &MFVideoFormat_I420, 640, 480 },
        { "nv12_p010", &MFVideoFormat_NV12, &MFVideoFormat_P010, 640, 480 },
        { "nv12_nv12_up", &MFVideoFormat_NV12, &MFVideoFormat_NV12, 1280, 720 },
        { "nv12_rgb32_down", &MFVideoFormat_NV12, &MFVideoFormat_RGB32, 320, 240 },
        { "yuy2_nv12", &MFVideoFormat_YUY2, &MFVideoFormat_NV12, 640, 480 },
        { "yuy2_rgb32", &MFVideoFormat_YUY2, &MFVideoFormat_RGB32, 640, 480 },
        { "rgb32_nv12", &MFVideoFormat_RGB32, &MFVideoFormat_NV12, 640, 480 },
        { "rgb32_yuy2", &MFVideoFormat_RGB32, &MFVideoFormat_YUY2, 640, 480 },
        { "rgb32_rgb32_down", &MFVideoFormat_RGB32, &MFVideoFormat_RGB32, 320, 240 },
        { "p010_nv12", &MFVideoFormat_P010, &MFVideoFormat_NV12, 640, 480 },
        { "p010_rgb32", &MFVideoFormat_P010, &MFVideoFormat_RGB32, 640, 480 },
    };
    static const RECT Source = { 64, 48, 576, 432 };
    static const RECT Dest = { 40, 30, 600, 450 };
    static const MFARGB Border = { 0x00, 0x80, 0xFF, 0xFF };
    static const SIZE Constriction = { 160, 120 };
    PCSTR Prefix = Manager != nullptr ? "d3d" : "sys";
    VpSetup Plain;
    VpSetup Setup;
    CHAR Name[96];

    if (Manager != nullptr && Device == nullptr)
        return;

    for (const auto& Each : Conversions)
    {
        sprintf_s(Name, "%s.%s", Prefix, Each.Name);
        VpCompare(Name, Manager, Device, *Each.In, 640, 480, *Each.Out, Each.Width, Each.Height, Plain);
    }

    if (Manager == nullptr)
    {
        static const struct
        {
            PCSTR Name;
            const GUID* In;
            const GUID* Via;
            const GUID* Out;
        } More[] =
        {
            { "nv12_l8", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_L8 },
            { "nv12_l16", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_L16 },
            { "nv12_rgb24", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_RGB24 },
            { "nv12_ayuv", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_AYUV },
            { "nv12_abgr32", &MFVideoFormat_NV12, nullptr, &VpFormatABGR32 },
            { "nv12_a2r10", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_A2R10G10B10 },
            { "nv12_argb64f", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_A16B16G16R16F },
            { "nv12_nv21", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_NV21 },
            { "nv12_yv12", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_YV12 },
            { "nv12_p016", &MFVideoFormat_NV12, nullptr, &MFVideoFormat_P016 },
            { "rgb24_nv12", &MFVideoFormat_RGB24, nullptr, &MFVideoFormat_NV12 },
            { "ayuv_nv12", &MFVideoFormat_AYUV, nullptr, &MFVideoFormat_NV12 },
            { "ayuv_uyvy", &MFVideoFormat_AYUV, nullptr, &MFVideoFormat_UYVY },
            { "ayuv_yvyu", &MFVideoFormat_AYUV, nullptr, &MFVideoFormat_YVYU },
            { "uyvy_nv12", &MFVideoFormat_UYVY, &MFVideoFormat_AYUV, &MFVideoFormat_NV12 },
            { "yvyu_rgb32", &MFVideoFormat_YVYU, &MFVideoFormat_AYUV, &MFVideoFormat_RGB32 },
            { "yuy2_y216", &MFVideoFormat_YUY2, nullptr, &MFVideoFormat_Y216 },
            { "yuy2_i422", &MFVideoFormat_YUY2, nullptr, &MFVideoFormat_I422 },
            { "y216_yuy2", &MFVideoFormat_Y216, &MFVideoFormat_YUY2, &MFVideoFormat_YUY2 },
            { "rgb32_rgb565", &MFVideoFormat_RGB32, nullptr, &MFVideoFormat_RGB565 },
            { "rgb32_rgb555", &MFVideoFormat_RGB32, nullptr, &MFVideoFormat_RGB555 },
            { "rgb565_i420", &MFVideoFormat_RGB565, &MFVideoFormat_RGB32, &MFVideoFormat_I420 },
            { "i420_yuy2", &MFVideoFormat_I420, nullptr, &MFVideoFormat_YUY2 },
            { "a2r10_nv12", &MFVideoFormat_A2R10G10B10, nullptr, &MFVideoFormat_NV12 },
            { "argb64f_nv12", &MFVideoFormat_A16B16G16R16F, nullptr, &MFVideoFormat_NV12 },
            { "l8_argb32", &MFVideoFormat_L8, nullptr, &MFVideoFormat_ARGB32 },
            { "argb32_rgb32", &MFVideoFormat_ARGB32, nullptr, &MFVideoFormat_RGB32 },
        };

        for (const auto& Each : More)
        {
            sprintf_s(Name, "%s.%s", Prefix, Each.Name);
            VpCompare(Name, Manager, Device, *Each.In, 640, 480, *Each.Out, 640, 480, Plain, Each.Via);
        }
    }

    Setup = Plain;
    Setup.UseRotation = TRUE;
    Setup.Rotation = 90;
    Setup.KeepRotationMode = TRUE;
    sprintf_s(Name, "%s.rotate90_default_mode", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 480, 640, Setup);

    Setup = Plain;
    Setup.UseRotation = TRUE;
    Setup.Rotation = 90;
    sprintf_s(Name, "%s.rotate90", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 480, 640, Setup);

    Setup.Rotation = 180;
    sprintf_s(Name, "%s.rotate180", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    Setup.Rotation = 270;
    sprintf_s(Name, "%s.rotate270", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_NV12, 480, 640, Setup);

    Setup = Plain;
    Setup.UseOverride = TRUE;
    Setup.RotationOverride = 90;
    sprintf_s(Name, "%s.override90", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 480, 640, Setup);

    Setup = Plain;
    Setup.UseRotation = TRUE;
    Setup.Rotation = 90;
    Setup.UseOverride = TRUE;
    Setup.RotationOverride = 90;
    sprintf_s(Name, "%s.rotate90_override90", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 480, 640, Setup);

    Setup.RotationOverride = 180;
    sprintf_s(Name, "%s.rotate90_override180", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 480, 640, Setup);

    Setup = Plain;
    Setup.Border = &Border;
    sprintf_s(Name, "%s.letterbox_border", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 1280, 720, Setup);

    Setup = Plain;
    Setup.Mirror = MIRROR_HORIZONTAL;
    sprintf_s(Name, "%s.mirror_h", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    Setup.Mirror = MIRROR_VERTICAL;
    sprintf_s(Name, "%s.mirror_v", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_NV12, 640, 480, Setup);

    Setup = Plain;
    Setup.Source = &Source;
    sprintf_s(Name, "%s.source_rect", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    Setup = Plain;
    Setup.Dest = &Dest;
    Setup.Border = &Border;
    sprintf_s(Name, "%s.dest_rect_border", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    sprintf_s(Name, "%s.dest_rect_border_nv12", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_NV12, 640, 480, Setup);

    Setup = Plain;
    Setup.Constriction = &Constriction;
    sprintf_s(Name, "%s.constriction", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    Setup = Plain;
    Setup.Interlace = MFVideoInterlace_FieldInterleavedUpperFirst;
    sprintf_s(Name, "%s.interlaced", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 640, 480, Setup);

    /* A 4:3 picture into a 16:9 output */
    sprintf_s(Name, "%s.letterbox", Prefix);
    VpCompare(Name, Manager, Device, MFVideoFormat_NV12, 640, 480, MFVideoFormat_RGB32, 1280, 720, Plain);
}

/* Buffer sizes and size rules of every input subtype at a width that is not a multiple of four */
static
VOID
VpExploreSizes(VOID)
{
    static const SIZE Sizes[] = { { 638, 480 }, { 636, 482 }, { 640, 478 }, { 6, 6 }, { 8, 2 } };
    ComPtr<IMFTransform> Lister;
    CHAR Key[96];

    VpCreate(&Lister);
    for (DWORD Index = 0;; Index++)
    {
        ComPtr<IMFMediaType> Listed;
        GUID Subtype;

        if (FAILED(Lister->GetInputAvailableType(0, Index, &Listed)))
            break;
        Listed->GetGUID(MF_MT_SUBTYPE, &Subtype);
        for (const SIZE& Size : Sizes)
        {
            ComPtr<IMFTransform> Fresh;
            MFT_INPUT_STREAM_INFO Info = {};
            HRESULT hr;

            VpCreate(&Fresh);
            hr = Fresh->SetInputType(0, VpMakeType(Subtype, Size.cx, Size.cy).Get(), 0);
            Fresh->GetInputStreamInfo(0, &Info);
            sprintf_s(Key, "z.%s.%ldx%ld", VpShortName(Subtype).c_str(), Size.cx, Size.cy);
            McReport(Key, "%s %lu", McHr(hr).c_str(), Info.cbSize);
        }
    }
}

/* Type negotiation and streaming of the two helper transforms msvproc also serves */
static
VOID
VpExploreHelper(
    _In_z_ PCSTR Name,
    _In_ REFCLSID Clsid,
    _In_ REFGUID Subtype,
    _In_opt_ IMFDXGIDeviceManager* Manager,
    _In_ BOOLEAN InputFirst)
{
    ComPtr<IMFTransform> Mft;
    ComPtr<IMFMediaType> Current;
    ComPtr<IMFSample> Sample;
    std::vector<UINT8> Frame;
    MFT_OUTPUT_DATA_BUFFER Output = {};
    UINT32 Size = 0;
    DWORD Status = 0;
    CHAR Key[96];
    HRESULT hr;

    if (FAILED(McCreateObject(L"msvproc.dll", Clsid, IID_PPV_ARGS(&Mft))))
        return;

    if (Manager != nullptr)
    {
        sprintf_s(Key, "%s.set_manager", Name);
        McReport(Key, "%s", McHr(Mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)Manager)).c_str());
    }

    /* The system frame stitcher crashes on a type set before its input type */
    if (!InputFirst)
    {
        sprintf_s(Key, "%s.output_first", Name);
        McReport(Key, "%s", McHr(Mft->SetOutputType(0, VpMakeType(Subtype, 640, 480).Get(), MFT_SET_TYPE_TEST_ONLY)).c_str());
        sprintf_s(Key, "%s.input_nosize", Name);
        McReport(Key, "%s", McHr(Mft->SetInputType(0, VpMakeType(Subtype, 0, 0).Get(), 0)).c_str());
    }
    sprintf_s(Key, "%s.input", Name);
    McReport(Key, "%s", McHr(Mft->SetInputType(0, VpMakeType(Subtype, 640, 480).Get(), 0)).c_str());
    sprintf_s(Key, "%s.outputs", Name);
    McListOutputTypes(Key, Mft.Get());
    sprintf_s(Key, "%s.output_other_size", Name);
    McReport(Key, "%s", McHr(Mft->SetOutputType(0, VpMakeType(Subtype, 320, 240).Get(), MFT_SET_TYPE_TEST_ONLY)).c_str());
    sprintf_s(Key, "%s.output", Name);
    McReport(Key, "%s", McHr(Mft->SetOutputType(0, VpMakeType(Subtype, 640, 480).Get(), 0)).c_str());
    Mft->GetOutputCurrentType(0, &Current);
    sprintf_s(Key, "%s.output_current", Name);
    McReport(Key, "%s", McDescribeType(Current.Get()).c_str());
    McReportStreamInfo(Name, Mft.Get());

    /* The system frame stitcher crashes on memory samples */
    if (InputFirst)
        return;

    MFCalculateImageSize(Subtype, 640, 480, &Size);
    Frame.assign(Size, 0x40);
    McMakeMemorySample(Frame.data(), Size, 0, 333333, &Sample);
    hr = Mft->ProcessInput(0, Sample.Get(), 0);
    sprintf_s(Key, "%s.process_input", Name);
    McReport(Key, "%s", McHr(hr).c_str());
    hr = Mft->ProcessOutput(0, 1, &Output, &Status);
    sprintf_s(Key, "%s.process_output", Name);
    McReport(Key, "%s %s", McHr(hr).c_str(), Output.pSample != nullptr ? VpDescribeOutput(Output.pSample).c_str() : "");
    if (Output.pSample != nullptr)
        Output.pSample->Release();
    if (Output.pEvents != nullptr)
        Output.pEvents->Release();
}

ULONG
McRunVideoProcessorSuite(VOID)
{
    ComPtr<ID3D11Device> Device;
    ComPtr<IMFDXGIDeviceManager> Manager;

    VpExploreTypes();
    VpExploreMatrix(nullptr, "sys");
    if (SUCCEEDED(McCreateD3DDevice(&Device)) && SUCCEEDED(McCreateDeviceManager(Device.Get(), &Manager)))
        VpExploreMatrix(Manager.Get(), "d3d");
    VpExploreFormats(Device.Get());
    VpExploreProcess(nullptr, "sys_nv12_rgb32", MFVideoFormat_NV12, MFVideoFormat_RGB32, 640, 480);
    VpExploreProcess(nullptr, "sys_nv12_nv12_s", MFVideoFormat_NV12, MFVideoFormat_NV12, 320, 240);
    VpExploreProcess(Manager.Get(), "d3d_nv12_rgb32", MFVideoFormat_NV12, MFVideoFormat_RGB32, 640, 480);
    VpExploreProcess(Manager.Get(), "d3d_nv12_nv12", MFVideoFormat_NV12, MFVideoFormat_NV12, 640, 480);
    VpExploreSizes();
    VpExploreControl();
    VpExploreTypeRules();
    VpExploreSamples(nullptr, nullptr, "sys", 0);
    VpExploreSamples(nullptr, nullptr, "sys_int", MFVideoInterlace_FieldInterleavedUpperFirst);
    VpExploreSamples(Manager.Get(), Device.Get(), "d3d", 0);
    VpExploreSamples(Manager.Get(), Device.Get(), "d3d_int", MFVideoInterlace_FieldInterleavedUpperFirst);
    VpExploreSamples(Manager.Get(), Device.Get(), "d3d_mixed", MFVideoInterlace_MixedInterlaceOrProgressive);
    VpComparePixels(nullptr, nullptr);
    VpComparePixels(Manager.Get(), Device.Get());
    VpExploreHelper("hist", { 0xbecab11e, 0x6629, 0x4237, { 0xa9, 0xa4, 0x56, 0x84, 0x57, 0x93, 0x92, 0xa2 } }, MFVideoFormat_RGB32, nullptr,
                    FALSE);
    VpExploreHelper("hist_d3d", { 0xbecab11e, 0x6629, 0x4237, { 0xa9, 0xa4, 0x56, 0x84, 0x57, 0x93, 0x92, 0xa2 } }, MFVideoFormat_RGB32,
                    Manager.Get(), FALSE);
    VpExploreHelper("stitch_d3d", { 0x7b82d688, 0x3b9e, 0x4090, { 0x8e, 0xcd, 0xfc, 0x84, 0xe4, 0x54, 0xc9, 0x23 } }, MFVideoFormat_NV12,
                    Manager.Get(), TRUE);
    VpExploreHelper("stitch", { 0x7b82d688, 0x3b9e, 0x4090, { 0x8e, 0xcd, 0xfc, 0x84, 0xe4, 0x54, 0xc9, 0x23 } }, MFVideoFormat_NV12, nullptr,
                    TRUE);
    return 0;
}
