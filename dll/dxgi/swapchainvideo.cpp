/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IDXGIDecodeSwapChain and IDXGISwapChainMedia: video shown straight from decoder output
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swapchain.hpp"

constexpr UINT RxMaximumVideoSyncInterval = 4;

/* The color space a set of overlay YCbCr flags stands for */
static
DXGI_COLOR_SPACE_TYPE
RxColorSpaceFromYCbCrFlags(
    _In_ UINT Flags)
{
    BOOLEAN IsStudio = (Flags & DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAG_NOMINAL_RANGE) != 0;

    if (Flags & DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAG_BT709)
        return IsStudio ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709;

    return IsStudio ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::PresentBuffer(
    _In_ UINT BufferToPresent,
    _In_ UINT SyncInterval,
    _In_ UINT Flags)
{
    HRESULT hr;

    if (!IsDecode() || BufferToPresent >= Desc.BufferCount || SyncInterval > RxMaximumVideoSyncInterval)
        return DXGI_ERROR_INVALID_CALL;

    if (Flags & DXGI_PRESENT_TEST)
        return S_OK;

    hr = PresentFlip(SyncInterval, Flags, BufferToPresent);
    if (FAILED(Device->GetRemovedReason()))
        return DXGI_ERROR_DEVICE_REMOVED;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::SetSourceRect(
    _In_ const RECT* pRect)
{
    /* The source is a non empty part of the decoder's picture */
    if (pRect == nullptr || pRect->left < 0 || pRect->top < 0 || pRect->left >= pRect->right ||
        pRect->top >= pRect->bottom || (UINT)pRect->right > Desc.Width || (UINT)pRect->bottom > Desc.Height)
    {
        return DXGI_ERROR_INVALID_CALL;
    }

    DecodeSource = *pRect;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::SetTargetRect(
    _In_ const RECT* pRect)
{
    if (pRect == nullptr || pRect->left < 0 || pRect->top < 0 || pRect->left > pRect->right ||
        pRect->top > pRect->bottom)
    {
        return DXGI_ERROR_INVALID_CALL;
    }

    DecodeTarget = *pRect;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::SetDestSize(
    _In_ UINT Width,
    _In_ UINT Height)
{
    if (Width == 0 || Height == 0)
        return DXGI_ERROR_INVALID_CALL;

    DecodeWidth = Width;
    DecodeHeight = Height;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::GetSourceRect(
    _Out_ RECT* pRect)
{
    if (pRect == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pRect = DecodeSource;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::GetTargetRect(
    _Out_ RECT* pRect)
{
    if (pRect == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pRect = DecodeTarget;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::GetDestSize(
    _Out_ UINT* pWidth,
    _Out_ UINT* pHeight)
{
    if (pWidth == nullptr || pHeight == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pWidth = DecodeWidth;
    *pHeight = DecodeHeight;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::SetColorSpace(
    _In_ DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS ColorSpace)
{
    DecodeColorFlags = ColorSpace;
    CurrentColorSpace = RxColorSpaceFromYCbCrFlags(ColorSpace);
    return S_OK;
}

DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS
STDMETHODCALLTYPE
RxSwapChain::GetColorSpace(VOID)
{
    return DecodeColorFlags;
}

/* Media statistics and custom present durations */

HRESULT
STDMETHODCALLTYPE
RxSwapChain::GetFrameStatisticsMedia(
    _Out_ DXGI_FRAME_STATISTICS_MEDIA* pStats)
{
    if (pStats == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    /* Nothing tracks presents on a plane, so there are no statistics to report yet */
    *pStats = {};
    return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::SetPresentDuration(
    _In_ UINT Duration)
{
    /* Kept for the record; with no custom durations supported presents keep the display's timing */
    PresentDuration = Duration;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxSwapChain::CheckPresentDurationSupport(
    _In_ UINT DesiredPresentDuration,
    _Out_ UINT* pClosestSmallerPresentDuration,
    _Out_ UINT* pClosestLargerPresentDuration)
{
    UNREFERENCED_PARAMETER(DesiredPresentDuration);

    if (pClosestSmallerPresentDuration == nullptr || pClosestLargerPresentDuration == nullptr)
        return E_INVALIDARG;

    *pClosestSmallerPresentDuration = 0;
    *pClosestLargerPresentDuration = 0;
    return S_OK;
}
