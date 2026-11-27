/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Frame server copies and window, visual and windowless swapchain presentation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

#include <math.h>

/* Where the cropped picture lands inside Destination with its aspect ratio kept */
static
VOID
MeFitRects(
    _In_ const MeVideoFormat& VideoFormat,
    _In_opt_ const MFVideoNormalizedRect* Normalized,
    _In_ const RECT& Destination,
    _Out_ RECT* Source,
    _Out_ RECT* Video)
{
    MFVideoNormalizedRect Crop = { 0.0f, 0.0f, 1.0f, 1.0f };
    LONG ApertureWidth = VideoFormat.Aperture.right - VideoFormat.Aperture.left;
    LONG ApertureHeight = VideoFormat.Aperture.bottom - VideoFormat.Aperture.top;
    LONGLONG PictureWidth;
    LONGLONG PictureHeight;
    LONGLONG Width = Destination.right - Destination.left;
    LONGLONG Height = Destination.bottom - Destination.top;

    if (Normalized != nullptr)
        Crop = *Normalized;
    Source->left = VideoFormat.Aperture.left + static_cast<LONG>(lroundf(Crop.left * ApertureWidth));
    Source->top = VideoFormat.Aperture.top + static_cast<LONG>(lroundf(Crop.top * ApertureHeight));
    Source->right = VideoFormat.Aperture.left + static_cast<LONG>(lroundf(Crop.right * ApertureWidth));
    Source->bottom = VideoFormat.Aperture.top + static_cast<LONG>(lroundf(Crop.bottom * ApertureHeight));

    PictureWidth = static_cast<LONGLONG>(Source->right - Source->left) * VideoFormat.ParX;
    PictureHeight = static_cast<LONGLONG>(Source->bottom - Source->top) * VideoFormat.ParY;
    *Video = Destination;
    if (PictureWidth <= 0 || PictureHeight <= 0)
        return;
    if (PictureWidth * Height > Width * PictureHeight)
    {
        LONG Fitted = static_cast<LONG>(Width * PictureHeight / PictureWidth);

        Video->top = Destination.top + static_cast<LONG>((Height - Fitted) / 2);
        Video->bottom = Video->top + Fitted;
    }
    else
    {
        LONG Fitted = static_cast<LONG>(Height * PictureWidth / PictureHeight);

        Video->left = Destination.left + static_cast<LONG>((Width - Fitted) / 2);
        Video->right = Video->left + Fitted;
    }
}

/* Trims the picture to the surface, moving the source edges by the same proportion */
static
BOOLEAN
MeClipRects(
    _Inout_ RECT* Source,
    _Inout_ RECT* Video,
    _In_ const RECT& Bounds)
{
    double ScaleX;
    double ScaleY;
    RECT Visible;

    if (!IntersectRect(&Visible, Video, &Bounds))
        return FALSE;
    ScaleX = static_cast<double>(Source->right - Source->left) / (Video->right - Video->left);
    ScaleY = static_cast<double>(Source->bottom - Source->top) / (Video->bottom - Video->top);
    Source->left += static_cast<LONG>((Visible.left - Video->left) * ScaleX);
    Source->top += static_cast<LONG>((Visible.top - Video->top) * ScaleY);
    Source->right -= static_cast<LONG>((Video->right - Visible.right) * ScaleX);
    Source->bottom -= static_cast<LONG>((Video->bottom - Visible.bottom) * ScaleY);
    *Video = Visible;
    return Source->right > Source->left && Source->bottom > Source->top;
}

VOID
MeBlitter::Reset(VOID)
{
    Processor.Reset();
    Enumerator.Reset();
    VideoContext.Reset();
    VideoDevice.Reset();
    Device.Reset();
    InputWidth = InputHeight = OutputWidth = OutputHeight = 0;
}

HRESULT
MeBlitter::Blit(
    _In_ ID3D11Device* NewDevice,
    _In_ ID3D11Texture2D* Input,
    _In_ UINT InputSlice,
    _In_ const MeVideoFormat& VideoFormat,
    _In_ ID3D11Texture2D* Output,
    _In_ const RECT& Source,
    _In_ const RECT& Destination,
    _In_ const RECT& Target,
    _In_opt_ const MFARGB* Border)
{
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC InputDesc = {};
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC OutputDesc = {};
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE StreamSpace = {};
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE OutputSpace = {};
    D3D11_VIDEO_PROCESSOR_STREAM Stream = {};
    D3D11_VIDEO_COLOR Background = {};
    D3D11_TEXTURE2D_DESC In;
    D3D11_TEXTURE2D_DESC Out;
    RxComPtr<ID3D11VideoProcessorInputView> InputView;
    RxComPtr<ID3D11VideoProcessorOutputView> OutputView;
    HRESULT hr;

    Input->GetDesc(&In);
    Output->GetDesc(&Out);
    if (Device.Get() != NewDevice)
    {
        RxComPtr<ID3D11DeviceContext> Context;

        Reset();
        Device = NewDevice;
        hr = NewDevice->QueryInterface(IID_PPV_ARGS(VideoDevice.Put()));
        if (FAILED(hr))
            return hr;
        NewDevice->GetImmediateContext(Context.Put());
        hr = Context->QueryInterface(IID_PPV_ARGS(VideoContext.Put()));
        if (FAILED(hr))
            return hr;
    }

    if (Processor.Get() == nullptr || InputWidth != In.Width || InputHeight != In.Height || OutputWidth != Out.Width ||
        OutputHeight != Out.Height)
    {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = {};

        Processor.Reset();
        Enumerator.Reset();
        Content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        Content.InputWidth = In.Width;
        Content.InputHeight = In.Height;
        Content.OutputWidth = Out.Width;
        Content.OutputHeight = Out.Height;
        Content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        hr = VideoDevice->CreateVideoProcessorEnumerator(&Content, Enumerator.Put());
        if (SUCCEEDED(hr))
            hr = VideoDevice->CreateVideoProcessor(Enumerator.Get(), 0, Processor.Put());
        if (FAILED(hr))
            return hr;
        InputWidth = In.Width;
        InputHeight = In.Height;
        OutputWidth = Out.Width;
        OutputHeight = Out.Height;
    }

    InputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    InputDesc.Texture2D.ArraySlice = InputSlice;
    hr = VideoDevice->CreateVideoProcessorInputView(Input, Enumerator.Get(), &InputDesc, InputView.Put());
    if (FAILED(hr))
        return hr;
    OutputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    hr = VideoDevice->CreateVideoProcessorOutputView(Output, Enumerator.Get(), &OutputDesc, OutputView.Put());
    if (FAILED(hr))
        return hr;

    StreamSpace.YCbCr_Matrix = VideoFormat.Bt709 ? 1 : 0;
    StreamSpace.Nominal_Range = VideoFormat.FullRange ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255
                                                      : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    OutputSpace.RGB_Range = 0;
    VideoContext->VideoProcessorSetStreamColorSpace(Processor.Get(), 0, &StreamSpace);
    VideoContext->VideoProcessorSetOutputColorSpace(Processor.Get(), &OutputSpace);
    if (Border != nullptr)
    {
        Background.RGBA.R = Border->rgbRed / 255.0f;
        Background.RGBA.G = Border->rgbGreen / 255.0f;
        Background.RGBA.B = Border->rgbBlue / 255.0f;
        Background.RGBA.A = Border->rgbAlpha / 255.0f;
    }
    else
    {
        Background.RGBA.A = 1.0f;
    }
    VideoContext->VideoProcessorSetOutputBackgroundColor(Processor.Get(), FALSE, &Background);
    VideoContext->VideoProcessorSetOutputTargetRect(Processor.Get(), TRUE, &Target);
    VideoContext->VideoProcessorSetStreamFrameFormat(Processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    VideoContext->VideoProcessorSetStreamAutoProcessingMode(Processor.Get(), 0, FALSE);
    VideoContext->VideoProcessorSetStreamSourceRect(Processor.Get(), 0, TRUE, &Source);
    VideoContext->VideoProcessorSetStreamDestRect(Processor.Get(), 0, TRUE, &Destination);

    Stream.Enable = TRUE;
    Stream.pInputSurface = InputView.Get();
    return VideoContext->VideoProcessorBlt(Processor.Get(), OutputView.Get(), 0, 1, &Stream);
}

/* The device the decoder shares with the application through the DXGI device manager */
static
HRESULT
MeManagerDevice(
    _In_ IMFDXGIDeviceManager* Manager,
    _Outptr_ ID3D11Device** Device)
{
    HANDLE Handle = nullptr;
    HRESULT hr;

    *Device = nullptr;
    hr = Manager->OpenDeviceHandle(&Handle);
    if (FAILED(hr))
        return hr;
    hr = Manager->GetVideoService(Handle, IID_PPV_ARGS(Device));
    Manager->CloseDeviceHandle(Handle);
    return hr;
}

/* The texture behind a decoded sample, uploading pictures that the decoder left in system memory */
HRESULT
MeEngine::FrameTexture(
    _In_ const MeFrame& Frame,
    _In_ const MeVideoFormat& VideoFormat,
    _Outptr_ ID3D11Texture2D** Texture,
    _Out_ UINT* Slice)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFDXGIBuffer> Dxgi;
    RxComPtr<IMF2DBuffer> Planar;
    RxComPtr<ID3D11DeviceContext> Context;
    RxComPtr<ID3D11Texture2D> Staging;
    D3D11_TEXTURE2D_DESC Desc = {};
    D3D11_MAPPED_SUBRESOURCE Mapped;
    BOOLEAN Nv12 = VideoFormat.Subtype == MFVideoFormat_NV12;
    BYTE* Data = nullptr;
    LONG Pitch = 0;
    DWORD Length = 0;
    UINT Rows;
    UINT Row;
    HRESULT hr;

    *Texture = nullptr;
    *Slice = 0;
    hr = Frame.Sample->GetBufferByIndex(0, Buffer.Put());
    if (FAILED(hr))
        return hr;
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(Dxgi.Put()))) &&
        SUCCEEDED(Dxgi->GetResource(IID_PPV_ARGS(Texture))))
    {
        Dxgi->GetSubresourceIndex(Slice);
        return S_OK;
    }

    if (OutputDevice.Get() == nullptr)
    {
        if (Manager.Get() == nullptr)
            return E_NOINTERFACE;
        hr = MeManagerDevice(Manager.Get(), OutputDevice.Put());
        if (FAILED(hr))
            return hr;
    }

    Desc.Width = VideoFormat.Width;
    Desc.Height = VideoFormat.Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = Nv12 ? DXGI_FORMAT_NV12 : DXGI_FORMAT_B8G8R8X8_UNORM;
    Desc.SampleDesc.Count = 1;
    if (Upload.Get() != nullptr)
    {
        D3D11_TEXTURE2D_DESC Existing;

        Upload->GetDesc(&Existing);
        if (Existing.Width != Desc.Width || Existing.Height != Desc.Height || Existing.Format != Desc.Format)
            Upload.Reset();
    }
    if (Upload.Get() == nullptr)
    {
        hr = OutputDevice->CreateTexture2D(&Desc, nullptr, Upload.Put());
        if (FAILED(hr))
            return hr;
    }
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = OutputDevice->CreateTexture2D(&Desc, nullptr, Staging.Put());
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(Planar.Put()))))
        hr = Planar->Lock2D(&Data, &Pitch);
    else
    {
        hr = Buffer->Lock(&Data, nullptr, &Length);
        Pitch = VideoFormat.Stride != 0 ? VideoFormat.Stride : static_cast<LONG>(VideoFormat.Width * (Nv12 ? 1 : 4));
    }
    if (FAILED(hr))
        return hr;

    OutputDevice->GetImmediateContext(Context.Put());
    hr = Context->Map(Staging.Get(), 0, D3D11_MAP_WRITE, 0, &Mapped);
    if (SUCCEEDED(hr))
    {
        UINT RowBytes = Nv12 ? VideoFormat.Width : VideoFormat.Width * 4;

        Rows = Nv12 ? VideoFormat.Height + VideoFormat.Height / 2 : VideoFormat.Height;
        for (Row = 0; Row < Rows; Row++)
        {
            memcpy(static_cast<BYTE*>(Mapped.pData) + static_cast<SIZE_T>(Row) * Mapped.RowPitch,
                   Data + static_cast<LONG_PTR>(Row) * Pitch, RowBytes);
        }
        Context->Unmap(Staging.Get(), 0);
        Context->CopyResource(Upload.Get(), Staging.Get());
    }
    if (Planar.Get() != nullptr)
        Planar->Unlock2D();
    else
        Buffer->Unlock();
    if (FAILED(hr))
        return hr;
    *Texture = Upload.Copy();
    return S_OK;
}

HRESULT
MeEngine::TransferToTexture(
    _In_ ID3D11Texture2D* Target,
    _In_ const MeFrame& Frame,
    _In_ const MeVideoFormat& VideoFormat,
    _In_opt_ const MFVideoNormalizedRect* Normalized,
    _In_ const RECT& Destination,
    _In_opt_ const MFARGB* Border)
{
    RxComPtr<ID3D11Texture2D> Input;
    RxComPtr<ID3D11Device> FrameDevice;
    RxComPtr<ID3D11Device> TargetDevice;
    D3D11_TEXTURE2D_DESC Desc;
    RECT Bounds;
    RECT Crop;
    RECT Video;
    RECT Fill;
    UINT Slice = 0;
    HRESULT hr;

    Target->GetDesc(&Desc);
    if (!(Desc.BindFlags & D3D11_BIND_RENDER_TARGET))
        return E_INVALIDARG;
    SetRect(&Bounds, 0, 0, Desc.Width, Desc.Height);
    MeFitRects(VideoFormat, Normalized, Destination, &Crop, &Video);
    if (!IntersectRect(&Fill, &Destination, &Bounds))
        return S_OK;
    if (!MeClipRects(&Crop, &Video, Bounds))
        SetRectEmpty(&Video);

    EnterCriticalSection(&OutputLock);
    hr = FrameTexture(Frame, VideoFormat, Input.Put(), &Slice);
    if (SUCCEEDED(hr))
    {
        Input->GetDevice(FrameDevice.Put());
        Target->GetDevice(TargetDevice.Put());
        if (FrameDevice.Get() == TargetDevice.Get())
        {
            hr = Blitter.Blit(FrameDevice.Get(), Input.Get(), Slice, VideoFormat, Target, Crop, Video, Fill, Border);
        }
        else
        {
            /* A target on another device gets the picture through a shared copy */
            RxComPtr<ID3D11Texture2D> Shared;
            RxComPtr<ID3D11Texture2D> Opened;
            RxComPtr<IDXGIResource> Resource;
            RxComPtr<ID3D11DeviceContext> Context;
            D3D11_TEXTURE2D_DESC SharedDesc = Desc;
            D3D11_BOX Box;
            HANDLE Handle = nullptr;

            SharedDesc.MipLevels = 1;
            SharedDesc.ArraySize = 1;
            SharedDesc.Usage = D3D11_USAGE_DEFAULT;
            SharedDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            SharedDesc.CPUAccessFlags = 0;
            SharedDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
            hr = FrameDevice->CreateTexture2D(&SharedDesc, nullptr, Shared.Put());
            if (SUCCEEDED(hr))
                hr = Blitter.Blit(FrameDevice.Get(), Input.Get(), Slice, VideoFormat, Shared.Get(), Crop, Video, Fill, Border);
            if (SUCCEEDED(hr))
            {
                FrameDevice->GetImmediateContext(Context.Put());
                Context->Flush();
                Context.Reset();
                hr = Shared->QueryInterface(IID_PPV_ARGS(Resource.Put()));
            }
            if (SUCCEEDED(hr))
                hr = Resource->GetSharedHandle(&Handle);
            if (SUCCEEDED(hr))
                hr = TargetDevice->OpenSharedResource(Handle, IID_PPV_ARGS(Opened.Put()));
            if (SUCCEEDED(hr))
            {
                Box.left = Fill.left;
                Box.top = Fill.top;
                Box.right = Fill.right;
                Box.bottom = Fill.bottom;
                Box.front = 0;
                Box.back = 1;
                TargetDevice->GetImmediateContext(Context.Put());
                Context->CopySubresourceRegion(Target, 0, Fill.left, Fill.top, 0, Opened.Get(), 0, &Box);
            }
        }
    }
    LeaveCriticalSection(&OutputLock);
    return hr;
}

/* Converts one picture on the CPU for WIC bitmap targets, sampling bilinearly with MPEG-2 chroma siting */
struct MePlanes
{
    const BYTE* Luma;
    const BYTE* Chroma;
    LONG Pitch;
    UINT Width;
    UINT Height;
    BOOLEAN Nv12;
};

static
float
MeSample(
    _In_ const BYTE* Plane,
    _In_ LONG Pitch,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Step,
    _In_ UINT Offset,
    _In_ float X,
    _In_ float Y)
{
    int X0;
    int Y0;
    int X1;
    int Y1;
    float Fx;
    float Fy;
    float Top;
    float Bottom;

    X = std::min(std::max(X, 0.0f), static_cast<float>(Width - 1));
    Y = std::min(std::max(Y, 0.0f), static_cast<float>(Height - 1));
    X0 = static_cast<int>(X);
    Y0 = static_cast<int>(Y);
    X1 = std::min(X0 + 1, static_cast<int>(Width - 1));
    Y1 = std::min(Y0 + 1, static_cast<int>(Height - 1));
    Fx = X - X0;
    Fy = Y - Y0;
    Top = Plane[Y0 * Pitch + X0 * Step + Offset] * (1 - Fx) + Plane[Y0 * Pitch + X1 * Step + Offset] * Fx;
    Bottom = Plane[Y1 * Pitch + X0 * Step + Offset] * (1 - Fx) + Plane[Y1 * Pitch + X1 * Step + Offset] * Fx;
    return Top * (1 - Fy) + Bottom * Fy;
}

static
BYTE
MeClampByte(
    _In_ float Value)
{
    if (Value <= 0.0f)
        return 0;
    if (Value >= 255.0f)
        return 255;
    return static_cast<BYTE>(Value + 0.5f);
}

static
VOID
MeConvertPicture(
    _In_ const MePlanes& Planes,
    _In_ const MeVideoFormat& VideoFormat,
    _In_ const RECT& Source,
    _In_ const RECT& Video,
    _Out_writes_bytes_(_Inexpressible_(Stride * Height)) BYTE* Pixels,
    _In_ UINT Stride,
    _In_ BOOLEAN RedFirst)
{
    float ScaleX = static_cast<float>(Source.right - Source.left) / (Video.right - Video.left);
    float ScaleY = static_cast<float>(Source.bottom - Source.top) / (Video.bottom - Video.top);
    float Cr;
    float CgU;
    float CgV;
    float Cb;
    LONG X;
    LONG Y;

    if (VideoFormat.Bt709)
    {
        Cr = 1.5748f;
        CgU = 0.187324f;
        CgV = 0.468124f;
        Cb = 1.8556f;
    }
    else
    {
        Cr = 1.402f;
        CgU = 0.344136f;
        CgV = 0.714136f;
        Cb = 1.772f;
    }

    for (Y = Video.top; Y < Video.bottom; Y++)
    {
        BYTE* Out = Pixels + static_cast<SIZE_T>(Y) * Stride + static_cast<SIZE_T>(Video.left) * 4;
        float Sy = Source.top + (Y - Video.top + 0.5f) * ScaleY - 0.5f;

        for (X = Video.left; X < Video.right; X++, Out += 4)
        {
            float Sx = Source.left + (X - Video.left + 0.5f) * ScaleX - 0.5f;
            float Red;
            float Green;
            float Blue;

            if (Planes.Nv12)
            {
                float Luma = MeSample(Planes.Luma, Planes.Pitch, Planes.Width, Planes.Height, 1, 0, Sx, Sy);
                float U = MeSample(Planes.Chroma, Planes.Pitch, Planes.Width / 2, Planes.Height / 2, 2, 0, Sx / 2,
                                   (Sy - 0.5f) / 2) - 128.0f;
                float V = MeSample(Planes.Chroma, Planes.Pitch, Planes.Width / 2, Planes.Height / 2, 2, 1, Sx / 2,
                                   (Sy - 0.5f) / 2) - 128.0f;

                if (!VideoFormat.FullRange)
                {
                    Luma = (Luma - 16.0f) * (255.0f / 219.0f);
                    U *= 255.0f / 224.0f;
                    V *= 255.0f / 224.0f;
                }
                Red = Luma + Cr * V;
                Green = Luma - CgU * U - CgV * V;
                Blue = Luma + Cb * U;
            }
            else
            {
                Blue = MeSample(Planes.Luma, Planes.Pitch, Planes.Width, Planes.Height, 4, 0, Sx, Sy);
                Green = MeSample(Planes.Luma, Planes.Pitch, Planes.Width, Planes.Height, 4, 1, Sx, Sy);
                Red = MeSample(Planes.Luma, Planes.Pitch, Planes.Width, Planes.Height, 4, 2, Sx, Sy);
            }
            Out[0] = MeClampByte(RedFirst ? Red : Blue);
            Out[1] = MeClampByte(Green);
            Out[2] = MeClampByte(RedFirst ? Blue : Red);
            Out[3] = 255;
        }
    }
}

HRESULT
MeEngine::TransferToBitmap(
    _In_ IWICBitmap* Target,
    _In_ const MeFrame& Frame,
    _In_ const MeVideoFormat& VideoFormat,
    _In_opt_ const MFVideoNormalizedRect* Normalized,
    _In_ const RECT& Destination,
    _In_opt_ const MFARGB* Border)
{
    RxComPtr<IWICBitmapLock> BitmapLock;
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMF2DBuffer> Planar;
    WICPixelFormatGUID PixelFormat;
    WICRect Whole;
    MePlanes Planes = {};
    BOOLEAN RedFirst;
    BYTE* Pixels = nullptr;
    BYTE* Data = nullptr;
    UINT Width = 0;
    UINT Height = 0;
    UINT Stride = 0;
    UINT Size = 0;
    RECT Bounds;
    RECT Crop;
    RECT Video;
    RECT Fill;
    LONG Pitch = 0;
    LONG X;
    LONG Y;
    HRESULT hr;

    hr = Target->GetPixelFormat(&PixelFormat);
    if (FAILED(hr))
        return hr;
    if (PixelFormat == GUID_WICPixelFormat32bppBGRA || PixelFormat == GUID_WICPixelFormat32bppPBGRA ||
        PixelFormat == GUID_WICPixelFormat32bppBGR)
    {
        RedFirst = FALSE;
    }
    else if (PixelFormat == GUID_WICPixelFormat32bppRGBA || PixelFormat == GUID_WICPixelFormat32bppPRGBA)
    {
        RedFirst = TRUE;
    }
    else
    {
        return E_INVALIDARG;
    }

    hr = Target->GetSize(&Width, &Height);
    if (FAILED(hr))
        return hr;
    SetRect(&Bounds, 0, 0, Width, Height);
    MeFitRects(VideoFormat, Normalized, Destination, &Crop, &Video);
    if (!IntersectRect(&Fill, &Destination, &Bounds))
        return S_OK;
    if (!MeClipRects(&Crop, &Video, Bounds))
        SetRectEmpty(&Video);

    Whole.X = 0;
    Whole.Y = 0;
    Whole.Width = static_cast<INT>(Width);
    Whole.Height = static_cast<INT>(Height);
    hr = Target->Lock(&Whole, WICBitmapLockWrite, BitmapLock.Put());
    if (SUCCEEDED(hr))
        hr = BitmapLock->GetStride(&Stride);
    if (SUCCEEDED(hr))
        hr = BitmapLock->GetDataPointer(&Size, &Pixels);
    if (FAILED(hr))
        return hr;

    if (Border != nullptr)
    {
        BYTE First = RedFirst ? Border->rgbRed : Border->rgbBlue;
        BYTE Third = RedFirst ? Border->rgbBlue : Border->rgbRed;

        for (Y = Fill.top; Y < Fill.bottom; Y++)
        {
            BYTE* Out = Pixels + static_cast<SIZE_T>(Y) * Stride + static_cast<SIZE_T>(Fill.left) * 4;

            for (X = Fill.left; X < Fill.right; X++, Out += 4)
            {
                Out[0] = First;
                Out[1] = Border->rgbGreen;
                Out[2] = Third;
                Out[3] = Border->rgbAlpha;
            }
        }
    }
    if (IsRectEmpty(&Video))
        return S_OK;

    hr = Frame.Sample->ConvertToContiguousBuffer(Buffer.Put());
    if (FAILED(hr))
        return hr;
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(Planar.Put()))))
    {
        hr = Planar->Lock2D(&Data, &Pitch);
    }
    else
    {
        DWORD Length = 0;

        hr = Buffer->Lock(&Data, nullptr, &Length);
        Pitch = VideoFormat.Stride != 0 ? VideoFormat.Stride
                                        : static_cast<LONG>(VideoFormat.Subtype == MFVideoFormat_NV12 ? VideoFormat.Width
                                                                                                     : VideoFormat.Width * 4);
    }
    if (FAILED(hr))
        return hr;

    Planes.Nv12 = VideoFormat.Subtype == MFVideoFormat_NV12;
    Planes.Luma = Data;
    Planes.Chroma = Data + static_cast<LONG_PTR>(Pitch) * VideoFormat.Height;
    Planes.Pitch = Pitch;
    Planes.Width = VideoFormat.Width;
    Planes.Height = VideoFormat.Height;
    MeConvertPicture(Planes, VideoFormat, Crop, Video, Pixels, Stride, RedFirst);

    if (Planar.Get() != nullptr)
        Planar->Unlock2D();
    else
        Buffer->Unlock();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::TransferVideoFrame(
    _In_ IUnknown* Surface,
    _In_opt_ const MFVideoNormalizedRect* Normalized,
    _In_ const RECT* Destination,
    _In_opt_ const MFARGB* Border)
{
    RxComPtr<ID3D11Texture2D> Texture;
    RxComPtr<IWICBitmap> Bitmap;
    MeVideoFormat VideoFormat;
    MeFrame Frame;
    MFARGB Sticky;
    RECT Target;
    BOOLEAN Hardware;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }
    Frame = Current;
    VideoFormat = Format;
    Hardware = Manager.Get() != nullptr;
    LeaveCriticalSection(&Lock);

    /* The letterbox color sticks: a call without one reuses the last color given */
    EnterCriticalSection(&OutputLock);
    if (Border != nullptr && Surface != nullptr)
        TransferBorder = *Border;
    Sticky = TransferBorder;
    LeaveCriticalSection(&OutputLock);
    Border = &Sticky;

    if (Surface == nullptr)
        return E_INVALIDARG;
    if (Destination != nullptr && (Destination->right <= Destination->left || Destination->bottom <= Destination->top))
        return E_INVALIDARG;
    if (Normalized != nullptr && (Normalized->left < 0 || Normalized->top < 0 || Normalized->right > 1 ||
                                  Normalized->bottom > 1 || Normalized->right <= Normalized->left ||
                                  Normalized->bottom <= Normalized->top))
    {
        return E_INVALIDARG;
    }

    if (SUCCEEDED(Surface->QueryInterface(IID_PPV_ARGS(Texture.Put()))))
    {
        D3D11_TEXTURE2D_DESC Desc;

        if (!Hardware)
            return E_NOINTERFACE;
        Texture->GetDesc(&Desc);
        if (!(Desc.BindFlags & D3D11_BIND_RENDER_TARGET))
            return E_INVALIDARG;
        if (Frame.Sample.Get() == nullptr)
            return E_FAIL;
        if (Destination != nullptr)
            Target = *Destination;
        else
            SetRect(&Target, 0, 0, Desc.Width, Desc.Height);
        return TransferToTexture(Texture.Get(), Frame, VideoFormat, Normalized, Target, Border);
    }

    if (SUCCEEDED(Surface->QueryInterface(IID_PPV_ARGS(Bitmap.Put()))))
    {
        UINT Width = 0;
        UINT Height = 0;

        if (Hardware)
            return E_NOINTERFACE;
        if (Frame.Sample.Get() == nullptr)
            return E_FAIL;
        if (Destination != nullptr)
        {
            Target = *Destination;
        }
        else
        {
            Bitmap->GetSize(&Width, &Height);
            SetRect(&Target, 0, 0, Width, Height);
        }
        return TransferToBitmap(Bitmap.Get(), Frame, VideoFormat, Normalized, Target, Border);
    }
    return E_NOINTERFACE;
}

typedef HRESULT (WINAPI* PME_CREATE_SURFACE_HANDLE)(DWORD, SECURITY_ATTRIBUTES*, HANDLE*);

/* DirectComposition is only needed for windowless mode, so it is not a load time dependency */
static
HRESULT
MeCreateSurfaceHandle(
    _Out_ HANDLE* Handle)
{
    PME_CREATE_SURFACE_HANDLE Create;
    HMODULE Module;

    *Handle = nullptr;
    Module = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (Module == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());
    Create = reinterpret_cast<PME_CREATE_SURFACE_HANDLE>(GetProcAddress(Module, "DCompositionCreateSurfaceHandle"));
    if (Create == nullptr)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    return Create(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, Handle);
}

/* Creates the swapchain for the window, the visual or the windowless surface handle */
HRESULT
MeEngine::CreateOutput(VOID)
{
    RxComPtr<IDXGIDevice> DxgiDevice;
    RxComPtr<IDXGIAdapter> Adapter;
    RxComPtr<IDXGIFactory2> Factory;
    DXGI_SWAP_CHAIN_DESC1 Desc = {};
    MeVideoFormat VideoFormat;
    RECT Client;
    HRESULT hr;

    if (SwapChain.Get() != nullptr)
        return S_OK;
    if (OutputDevice.Get() == nullptr)
    {
        if (Manager.Get() == nullptr)
            return E_UNEXPECTED;
        hr = MeManagerDevice(Manager.Get(), OutputDevice.Put());
        if (FAILED(hr))
            return hr;
    }

    EnterCriticalSection(&Lock);
    VideoFormat = Format;
    LeaveCriticalSection(&Lock);
    Desc.Width = VideoFormat.Aperture.right - VideoFormat.Aperture.left;
    Desc.Height = VideoFormat.Aperture.bottom - VideoFormat.Aperture.top;
    if (Window != nullptr && GetClientRect(Window, &Client) && Client.right > 0 && Client.bottom > 0)
    {
        Desc.Width = Client.right;
        Desc.Height = Client.bottom;
    }
    switch (OutputFormat)
    {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            Desc.Format = OutputFormat;
            break;
        default:
            Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            break;
    }
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = 2;
    Desc.Scaling = DXGI_SCALING_STRETCH;
    Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    Desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = OutputDevice->QueryInterface(IID_PPV_ARGS(DxgiDevice.Put()));
    if (SUCCEEDED(hr))
        hr = DxgiDevice->GetAdapter(Adapter.Put());
    if (SUCCEEDED(hr))
        hr = Adapter->GetParent(IID_PPV_ARGS(Factory.Put()));
    if (FAILED(hr))
        return hr;

    if (Window != nullptr)
    {
        hr = Factory->CreateSwapChainForHwnd(OutputDevice.Get(), Window, &Desc, nullptr, nullptr, SwapChain.Put());
    }
    else if (Visual.Get() != nullptr)
    {
        RxComPtr<IDCompositionVisual> Target;

        hr = Factory->CreateSwapChainForComposition(OutputDevice.Get(), &Desc, nullptr, SwapChain.Put());
        if (SUCCEEDED(hr))
            hr = Visual->QueryInterface(IID_PPV_ARGS(Target.Put()));
        if (SUCCEEDED(hr))
            hr = Target->SetContent(SwapChain.Get());
    }
    else
    {
        RxComPtr<IDXGIFactoryMedia> Media;

        hr = MeCreateSurfaceHandle(&SurfaceHandle);
        if (SUCCEEDED(hr))
            hr = Factory->QueryInterface(IID_PPV_ARGS(Media.Put()));
        if (SUCCEEDED(hr))
            hr = Media->CreateSwapChainForCompositionSurfaceHandle(OutputDevice.Get(), SurfaceHandle, &Desc, nullptr,
                                                                    SwapChain.Put());
    }
    if (FAILED(hr))
    {
        RX_TRACE(L"video swapchain failed 0x%08lX", hr);
        SwapChain.Reset();
        return hr;
    }
    SwapWidth = Desc.Width;
    SwapHeight = Desc.Height;
    return S_OK;
}

VOID
MeEngine::PresentFrame(VOID)
{
    RxComPtr<ID3D11Texture2D> BackBuffer;
    RxComPtr<ID3D11Texture2D> Input;
    RxComPtr<ID3D11Device> Device;
    MFVideoNormalizedRect Normalized;
    MeVideoFormat VideoFormat;
    MFARGB Border;
    MeFrame Frame;
    RECT Destination;
    RECT Bounds;
    RECT Crop;
    RECT Video;
    RECT Client;
    BOOLEAN HasDestination;
    UINT Slice = 0;

    EnterCriticalSection(&Lock);
    NeedsPresent = FALSE;
    Frame = Current;
    VideoFormat = Format;
    Normalized = StreamSource;
    HasDestination = HasStreamDestination;
    Destination = StreamDestination;
    Border = StreamBorder;
    LeaveCriticalSection(&Lock);
    if (Frame.Sample.Get() == nullptr)
        return;

    EnterCriticalSection(&OutputLock);
    if (SwapChain.Get() == nullptr)
    {
        LeaveCriticalSection(&OutputLock);
        return;
    }
    if (Window != nullptr && GetClientRect(Window, &Client) && Client.right > 0 && Client.bottom > 0 &&
        (static_cast<UINT>(Client.right) != SwapWidth || static_cast<UINT>(Client.bottom) != SwapHeight))
    {
        Blitter.Reset();
        if (SUCCEEDED(SwapChain->ResizeBuffers(0, Client.right, Client.bottom, DXGI_FORMAT_UNKNOWN, 0)))
        {
            SwapWidth = Client.right;
            SwapHeight = Client.bottom;
        }
    }

    SetRect(&Bounds, 0, 0, SwapWidth, SwapHeight);
    if (!HasDestination)
        Destination = Bounds;
    MeFitRects(VideoFormat, &Normalized, Destination, &Crop, &Video);
    Border.rgbAlpha = 255;
    if (MeClipRects(&Crop, &Video, Bounds) && SUCCEEDED(SwapChain->GetBuffer(0, IID_PPV_ARGS(BackBuffer.Put()))) &&
        SUCCEEDED(FrameTexture(Frame, VideoFormat, Input.Put(), &Slice)))
    {
        Input->GetDevice(Device.Put());
        if (SUCCEEDED(Blitter.Blit(Device.Get(), Input.Get(), Slice, VideoFormat, BackBuffer.Get(), Crop, Video, Bounds,
                                   &Border)))
        {
            BackBuffer.Reset();
            SwapChain->Present(0, 0);
        }
    }
    LeaveCriticalSection(&OutputLock);
}

VOID
MeEngine::ReleaseOutput(VOID)
{
    SwapChain.Reset();
    if (SurfaceHandle != nullptr)
    {
        CloseHandle(SurfaceHandle);
        SurfaceHandle = nullptr;
    }
    Upload.Reset();
    Blitter.Reset();
    OutputDevice.Reset();
    SwapWidth = 0;
    SwapHeight = 0;
}
