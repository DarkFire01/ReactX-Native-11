/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Which color spaces swapchains and overlay planes take for a format
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

#include <d3d11_4.h>

/* Video formats go to the YUV planes of a display; everything else to the RGB ones */
BOOLEAN
RxIsVideoFormat(
    _In_ DXGI_FORMAT Format);

/* A format and color space pair a swapchain may present at all */
BOOLEAN
RxIsSwapChainColorSpaceFor(
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace);

/* The format and color space the compositor converts content in a color space to */
VOID
RxPickBltTarget(
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _Out_ DXGI_FORMAT* Format,
    _Out_ DXGI_COLOR_SPACE_TYPE* Target);

/* Whether the compositor can convert content of a format and color space to the target pair */
BOOLEAN
RxCompositorTakesColorSpace(
    _In_ ID3D11Device* Device,
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _In_ DXGI_FORMAT TargetFormat,
    _In_ DXGI_COLOR_SPACE_TYPE TargetColorSpace);
