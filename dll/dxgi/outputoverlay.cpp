/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IDXGIOutput overlay queries: which formats and color spaces an overlay plane takes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "dxgiobjects.hpp"
#include "colorspace.hpp"

#include <d3d11_4.h>
#include <d3d12.h>

/* Asks the kernel one adapter question whose answer is a single 32 bit value */
static
BOOLEAN
RxQueryAdapterFlag(
    _In_ D3DKMT_HANDLE Adapter,
    _In_ KMTQUERYADAPTERINFOTYPE Type)
{
    D3DKMT_QUERYADAPTERINFO Query = {};
    UINT Value = 0;

    Query.hAdapter = Adapter;
    Query.Type = Type;
    Query.pPrivateDriverData = &Value;
    Query.PrivateDriverDataSize = sizeof(Value);
    return NT_SUCCESS(RxGetKmtThunks()->QueryAdapterInfo(&Query)) && Value != 0;
}

BOOLEAN
RxDxgiOutput::IsOverlayAllowed()
{
    if (OverlayAllowed < 0)
    {
        OverlayAllowed = Adapter->IsFirstOutput(Info.VidPnSourceId) ||
                         RxQueryAdapterFlag(KmtAdapter, KMTQAITYPE_MULTIPLANEOVERLAY_SECONDARY_SUPPORT);
    }

    return OverlayAllowed != 0;
}

BOOLEAN
RxDxgiOutput::HasKernelOverlayCaps()
{
    if (KernelOverlayCaps < 0)
    {
        KernelOverlayCaps = RxGetKmtThunks()->GetMultiPlaneOverlayCaps != nullptr &&
                            RxQueryAdapterFlag(KmtAdapter, KMTQAITYPE_MPOKERNELCAPS_SUPPORT);
    }

    return KernelOverlayCaps != 0;
}

HRESULT
RxDxgiOutput::QueryOverlayCaps(
    _Out_ OverlayCaps* Caps)
{
    const KmtThunks* Kmt = RxGetKmtThunks();
    D3DKMT_GET_MULTIPLANE_OVERLAY_CAPS Planes = {};
    D3DKMT_GET_POST_COMPOSITION_CAPS Post = {};
    NTSTATUS Status;

    /* One plane with no scaling is what every output can do */
    *Caps = {};
    Caps->MaxPlanes = 1;
    Caps->MaxStretch = 1.0f;
    Caps->MaxShrink = 1.0f;

    if (!IsOverlayAllowed())
        return S_OK;

    /* Drivers that leave overlay caps to the UMD report none here */
    if (!HasKernelOverlayCaps())
        return S_OK;

    Planes.hAdapter = KmtAdapter;
    Planes.VidPnSourceId = Info.VidPnSourceId;
    Status = Kmt->GetMultiPlaneOverlayCaps(&Planes);
    if (!NT_SUCCESS(Status))
        return RxHresultFromStatus(Status);

    Post.hAdapter = KmtAdapter;
    Post.VidPnSourceId = Info.VidPnSourceId;
    if (Kmt->GetPostCompositionCaps != nullptr)
    {
        Status = Kmt->GetPostCompositionCaps(&Post);
        if (!NT_SUCCESS(Status))
            return RxHresultFromStatus(Status);
    }

    Caps->MaxPlanes = Planes.MaxPlanes;
    Caps->MaxRgbPlanes = Planes.MaxRGBPlanes;
    Caps->MaxYuvPlanes = Planes.MaxYUVPlanes;
    Caps->MaxStretch = Planes.MaxStretchFactor;
    Caps->MaxShrink = Planes.MaxShrinkFactor;

    /* Stretching RGB counts only with a second RGB plane, stretching YUV only with a YUV plane */
    Caps->CanStretchRgb = Planes.MaxRGBPlanes > 1 && Planes.OverlayCaps.StretchRGB;
    Caps->CanStretchYuv = Planes.MaxYUVPlanes != 0 && Planes.OverlayCaps.StretchYUV;
    if (Post.MaxStretchFactor > 1.0f)
        Caps->PostCompositionStretch = Post.MaxStretchFactor;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
RxDxgiOutput::SupportsOverlays(VOID)
{
    D3DKMT_QUERYADAPTERINFO Query = {};
    D3DKMT_MULTIPLANEOVERLAY_HUD_SUPPORT Hud = {};

    /* Only the primary output, and only when the driver has an overlay plane for heads up displays */
    if (!Adapter->IsFirstOutput(Info.VidPnSourceId))
        return FALSE;

    Hud.VidPnSourceId = Info.VidPnSourceId;
    Query.hAdapter = KmtAdapter;
    Query.Type = KMTQAITYPE_MULTIPLANEOVERLAY_HUD_SUPPORT;
    Query.pPrivateDriverData = &Hud;
    Query.PrivateDriverDataSize = sizeof(Hud);
    if (!NT_SUCCESS(RxGetKmtThunks()->QueryAdapterInfo(&Query)))
        return FALSE;

    return Hud.HudSupported != 0;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::CheckOverlaySupport(
    _In_ DXGI_FORMAT EnumFormat,
    _In_ IUnknown* pConcernedDevice,
    _Out_ UINT* pFlags)
{
    BOOLEAN IsVideo = RxIsVideoFormat(EnumFormat);
    ID3D11Device* Device11 = nullptr;
    ID3D12Device* Device12 = nullptr;
    OverlayCaps Caps;
    BOOLEAN CanStretch;
    BOOLEAN IsTaken = FALSE;
    HRESULT hr;

    if (pFlags == nullptr)
        return E_INVALIDARG;
    *pFlags = 0;
    if (pConcernedDevice == nullptr)
        return E_INVALIDARG;

    if (!IsOverlayAllowed())
        return S_OK;

    /* A failed caps query just means no overlay */
    if (FAILED(QueryOverlayCaps(&Caps)))
        return S_OK;
    if ((IsVideo ? Caps.MaxYuvPlanes : Caps.MaxRgbPlanes) == 0)
        return S_OK;

    /* The device's driver has the last word on whether the format can go on a plane */
    hr = pConcernedDevice->QueryInterface(IID_PPV_ARGS(&Device11));
    if (SUCCEEDED(hr))
    {
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 Support = { EnumFormat, 0 };

        IsTaken = SUCCEEDED(Device11->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &Support, sizeof(Support))) &&
                  (Support.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_MULTIPLANE_OVERLAY) != 0;
        CanStretch = IsVideo ? Caps.CanStretchYuv : Caps.CanStretchRgb;
        Device11->Release();
    }
    else
    {
        hr = pConcernedDevice->QueryInterface(IID_PPV_ARGS(&Device12));
        if (FAILED(hr))
            return hr;

        D3D12_FEATURE_DATA_FORMAT_SUPPORT Support = { EnumFormat };

        IsTaken = SUCCEEDED(Device12->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &Support, sizeof(Support))) &&
                  (Support.Support2 & D3D12_FORMAT_SUPPORT2_MULTIPLANE_OVERLAY) != 0;
        CanStretch = Caps.CanStretchYuv;
        Device12->Release();
    }

    if (IsTaken)
        *pFlags |= CanStretch ? DXGI_OVERLAY_SUPPORT_FLAG_SCALING : DXGI_OVERLAY_SUPPORT_FLAG_DIRECT;
    return S_OK;
}

/* What the driver says about a color space on a plane when it has no entry to ask */
static
BOOLEAN
RxPlaneTakesColorSpace(
    _In_ ID3D11Device* Device,
    _In_ const RxDxgiOutput::OverlayCaps& Caps,
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace)
{
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 Support = { Format, 0 };

    /* A second plane, or a display that scales the composed frame, is needed at all */
    if (Caps.MaxPlanes <= 1 && Caps.PostCompositionStretch <= 1.0f)
        return FALSE;
    if (FAILED(Device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &Support, sizeof(Support))) ||
        !(Support.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_MULTIPLANE_OVERLAY))
    {
        return FALSE;
    }

    /* Standard range and full range BT.601 and BT.709 video, and sRGB */
    if (RxIsVideoFormat(Format))
    {
        return ColorSpace == DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601 ||
               ColorSpace == DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 ||
               ColorSpace == DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709 ||
               ColorSpace == DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709;
    }

    return ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::CheckOverlayColorSpaceSupport(
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _In_ IUnknown* pConcernedDevice,
    _Out_ UINT* pFlags)
{
    IRxVideoPresentDevice* Video = nullptr;
    ID3D11Device* Device = nullptr;
    DXGI_COLOR_SPACE_TYPE TargetColorSpace;
    DXGI_FORMAT TargetFormat;
    BOOL Supported = FALSE;
    OverlayCaps Caps;
    HRESULT hr;

    if (pFlags == nullptr)
        return E_INVALIDARG;
    *pFlags = 0;
    if (pConcernedDevice == nullptr)
        return E_INVALIDARG;

    if (!RxIsSwapChainColorSpaceFor(Format, ColorSpace) || !IsOverlayAllowed())
        return S_OK;

    /* Only a Direct3D 11 device of this runtime can answer for its driver */
    hr = pConcernedDevice->QueryInterface(IID_PPV_ARGS(&Device));
    if (FAILED(hr))
        return hr;
    hr = pConcernedDevice->QueryInterface(IID_PPV_ARGS(&Video));
    if (FAILED(hr))
    {
        Device->Release();
        return hr;
    }

    if (Video->CheckOverlayColorSpace(Info.VidPnSourceId, Format, ColorSpace, &Supported) == S_FALSE &&
        SUCCEEDED(QueryOverlayCaps(&Caps)))
    {
        Supported = RxPlaneTakesColorSpace(Device, Caps, Format, ColorSpace);
    }

    /* A plane is only used for content the compositor could also take over */
    if (Supported)
    {
        RxPickBltTarget(ColorSpace, &TargetFormat, &TargetColorSpace);
        if (RxCompositorTakesColorSpace(Device, Format, ColorSpace, TargetFormat, TargetColorSpace))
            *pFlags = DXGI_OVERLAY_COLOR_SPACE_SUPPORT_FLAG_PRESENT;
    }

    Video->Release();
    Device->Release();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::CheckHardwareCompositionSupport(
    _Out_ UINT* pFlags)
{
    OverlayCaps Caps;

    if (pFlags == nullptr)
        return E_INVALIDARG;
    *pFlags = 0;

    /* Without kernel overlay caps the driver says directly whether planes stretch */
    if (!HasKernelOverlayCaps())
    {
        D3DKMT_QUERYADAPTERINFO Query = {};
        D3DKMT_MULTIPLANEOVERLAY_STRETCH_SUPPORT Stretch = {};

        Stretch.VidPnSourceId = Info.VidPnSourceId;
        Query.hAdapter = KmtAdapter;
        Query.Type = KMTQAITYPE_MULTIPLANEOVERLAY_STRETCH_SUPPORT;
        Query.pPrivateDriverData = &Stretch;
        Query.PrivateDriverDataSize = sizeof(Stretch);
        if (NT_SUCCESS(RxGetKmtThunks()->QueryAdapterInfo(&Query)) && Stretch.Supported)
            *pFlags = DXGI_HARDWARE_COMPOSITION_SUPPORT_FLAG_FULLSCREEN | DXGI_HARDWARE_COMPOSITION_SUPPORT_FLAG_WINDOWED;
        return S_OK;
    }

    if (FAILED(QueryOverlayCaps(&Caps)))
        return S_OK;

    /* Composing windows in hardware takes a second, stretching RGB plane */
    if (Caps.MaxRgbPlanes > 1 && Caps.MaxStretch > 1.0f && Caps.CanStretchRgb)
        *pFlags = DXGI_HARDWARE_COMPOSITION_SUPPORT_FLAG_FULLSCREEN | DXGI_HARDWARE_COMPOSITION_SUPPORT_FLAG_WINDOWED;
    return S_OK;
}
