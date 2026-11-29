/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Which color spaces swapchains and overlay planes take for a format
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "colorspace.hpp"

/* Video formats go to the YUV planes; everything else to the RGB ones */
BOOLEAN
RxIsVideoFormat(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_AYUV:
        case DXGI_FORMAT_Y410:
        case DXGI_FORMAT_Y416:
        case DXGI_FORMAT_NV12:
        case DXGI_FORMAT_P010:
        case DXGI_FORMAT_P016:
        case DXGI_FORMAT_420_OPAQUE:
        case DXGI_FORMAT_YUY2:
        case DXGI_FORMAT_Y210:
        case DXGI_FORMAT_Y216:
        case DXGI_FORMAT_NV11:
        case DXGI_FORMAT_AI44:
        case DXGI_FORMAT_IA44:
        case DXGI_FORMAT_P208:
        case DXGI_FORMAT_V208:
        case DXGI_FORMAT_V408:
            return TRUE;

        default:
            return FALSE;
    }
}

static
BOOLEAN
RxIsRgbColorSpace(
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace)
{
    switch (ColorSpace)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020:
            return TRUE;

        default:
            return FALSE;
    }
}

/* Color spaces a swapchain may be given at all */
static
BOOLEAN
RxIsSwapChainColorSpace(
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace)
{
    switch (ColorSpace)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020:
            return TRUE;

        default:
            return FALSE;
    }
}

/* Bits in the widest color channel of a format a swapchain may have */
static
UINT
RxDeepestChannel(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_P016:
        case DXGI_FORMAT_Y216:
        case DXGI_FORMAT_Y416:
            return 16;

        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_P010:
        case DXGI_FORMAT_Y210:
        case DXGI_FORMAT_Y410:
            return 10;

        default:
            return 8;
    }
}

/* A format and color space pair a swapchain may present: RGB with RGB, video with YCbCr, linear only for half floats */
BOOLEAN
RxIsSwapChainColorSpaceFor(
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace)
{
    if (RxIsVideoFormat(Format) == RxIsRgbColorSpace(ColorSpace))
        return FALSE;

    if (RxDeepestChannel(Format) < 16)
        return ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 && RxIsSwapChainColorSpace(ColorSpace);

    return ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
}

/* The format and color space the compositor converts an overlay in a color space to when it cannot show it */
VOID
RxPickBltTarget(
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _Out_ DXGI_FORMAT* Format,
    _Out_ DXGI_COLOR_SPACE_TYPE* Target)
{
    switch (ColorSpace)
    {
        /* Linear, wide gamut and high dynamic range sources keep their range in half floats */
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_FULL_GHLG_TOPLEFT_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G24_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G24_TOPLEFT_P2020:
            *Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            *Target = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
            break;

        default:
            *Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            *Target = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            break;
    }
}

/* Whether the compositor could convert the plane's content to what it blends in, if the plane were dropped */
BOOLEAN
RxCompositorTakesColorSpace(
    _In_ ID3D11Device* Device,
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _In_ DXGI_FORMAT TargetFormat,
    _In_ DXGI_COLOR_SPACE_TYPE TargetColorSpace)
{
    if (RxIsVideoFormat(Format))
    {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = {};
        ID3D11VideoProcessorEnumerator1* Enumerator1 = nullptr;
        ID3D11VideoProcessorEnumerator* Enumerator = nullptr;
        ID3D11VideoDevice* Video = nullptr;
        BOOL Supported = FALSE;

        /* Any 1080p progressive stream stands in for the content */
        Content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        Content.InputFrameRate = { 24, 1 };
        Content.InputWidth = 1920;
        Content.InputHeight = 1080;
        Content.OutputFrameRate = { 24, 1 };
        Content.OutputWidth = 1920;
        Content.OutputHeight = 1080;
        Content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (SUCCEEDED(Device->QueryInterface(IID_PPV_ARGS(&Video))))
        {
            if (SUCCEEDED(Video->CreateVideoProcessorEnumerator(&Content, &Enumerator)))
            {
                if (SUCCEEDED(Enumerator->QueryInterface(IID_PPV_ARGS(&Enumerator1))))
                {
                    if (FAILED(Enumerator1->CheckVideoProcessorFormatConversion(Format, ColorSpace, TargetFormat,
                                                                               TargetColorSpace, &Supported)))
                    {
                        Supported = FALSE;
                    }
                    Enumerator1->Release();
                }
                Enumerator->Release();
            }
            Video->Release();
        }

        return Supported != FALSE;
    }

    /* RGB content the compositor can sample directly */
    switch (Format)
    {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R8G8_UNORM:
        case DXGI_FORMAT_R8_UNORM:
        case DXGI_FORMAT_A8_UNORM:
        case DXGI_FORMAT_BC1_UNORM:
        case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC3_UNORM_SRGB:
            break;

        default:
            return FALSE;
    }

    switch (ColorSpace)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
            break;

        default:
            return FALSE;
    }

    D3D_FEATURE_LEVEL Level = Device->GetFeatureLevel();
    return Level >= D3D_FEATURE_LEVEL_10_0;
}

