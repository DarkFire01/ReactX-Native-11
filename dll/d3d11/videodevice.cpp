/*
 * PROJECT:     ReactX Direct3D 11 runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hand written ID3D11VideoDevice methods
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "videoobjects.hpp"
#include "videoprocessor.hpp"

/* The DDI decoder description and configuration mirror the API structures */
static_assert(sizeof(D3D11_1DDI_VIDEO_DECODER_DESC) == sizeof(D3D11_VIDEO_DECODER_DESC));
static_assert(sizeof(D3D11_1DDI_VIDEO_DECODER_CONFIG) == sizeof(D3D11_VIDEO_DECODER_CONFIG));

static
D3D11_1DDI_VIDEO_DECODER_DESC
RxToDdiDecoderDesc(
    _In_ const D3D11_VIDEO_DECODER_DESC& Desc)
{
    D3D11_1DDI_VIDEO_DECODER_DESC DdiDesc;

    DdiDesc.Guid = Desc.Guid;
    DdiDesc.SampleWidth = Desc.SampleWidth;
    DdiDesc.SampleHeight = Desc.SampleHeight;
    DdiDesc.OutputFormat = Desc.OutputFormat;
    return DdiDesc;
}

/* Decoder downsampling takes the color spaces up to full range BT.2020 YCbCr, none of the HDR ones */
static
BOOLEAN
RxIsVideoColorSpace(
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace)
{
    return (UINT)ColorSpace <= DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    return Device.QueryInterface(riid, ppvObject);
}

ULONG
STDMETHODCALLTYPE
RxVideoDevice::AddRef(VOID)
{
    return Device.AddRef();
}

ULONG
STDMETHODCALLTYPE
RxVideoDevice::Release(VOID)
{
    return Device.Release();
}

UINT
STDMETHODCALLTYPE
RxVideoDevice::GetVideoDecoderProfileCount(VOID)
{
    UINT Count = 0;

    Device.GetVideoFuncs().pfnGetVideoDecoderProfileCount(Device.GetDriverDevice(), &Count);
    if (FAILED(Device.TakeDriverError()))
        return 0;

    return Count;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::GetVideoDecoderProfile(
    _In_ UINT Index,
    _Out_ GUID* pDecoderProfile)
{
    if (pDecoderProfile == nullptr)
        return E_INVALIDARG;
    if (Index >= GetVideoDecoderProfileCount())
        return E_INVALIDARG;

    Device.GetVideoFuncs().pfnGetVideoDecoderProfile(Device.GetDriverDevice(), Index, pDecoderProfile);
    return Device.TakeDriverError();
}

BOOLEAN
RxVideoDevice::IsKnownProfile(
    _In_ const GUID& Profile)
{
    BOOLEAN IsKnown = FALSE;
    UINT Count = 0;
    UINT Index;
    GUID Each;

    AcquireSRWLockExclusive(&ProfileLock);

    /* An empty list is asked for again next time */
    if (Profiles.empty() && !Device.IsKernelDeviceRemoved())
    {
        Device.GetVideoFuncs().pfnGetVideoDecoderProfileCount(Device.GetDriverDevice(), &Count);
        for (Index = 0; Index < Count; Index++)
        {
            Each = {};
            Device.GetVideoFuncs().pfnGetVideoDecoderProfile(Device.GetDriverDevice(), Index, &Each);
            Profiles.push_back(Each);
        }
        Device.TakeDriverError();
    }

    for (const GUID& Listed : Profiles)
    {
        if (Listed == Profile)
        {
            IsKnown = TRUE;
            break;
        }
    }

    ReleaseSRWLockExclusive(&ProfileLock);
    return IsKnown;
}

HRESULT
RxVideoDevice::ValidateDecoderDesc(
    _In_ const D3D11_VIDEO_DECODER_DESC& Desc)
{
    BOOL IsSupported = FALSE;

    if (FAILED(CheckVideoDecoderFormat(&Desc.Guid, Desc.OutputFormat, &IsSupported)) || !IsSupported)
        return E_INVALIDARG;
    if (Desc.SampleWidth == 0 || Desc.SampleHeight == 0)
        return E_INVALIDARG;

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CheckVideoDecoderFormat(
    _In_ const GUID* pDecoderProfile,
    _In_ DXGI_FORMAT Format,
    _Out_ BOOL* pSupported)
{
    if (pSupported == nullptr || pDecoderProfile == nullptr || !IsKnownProfile(*pDecoderProfile))
        return E_INVALIDARG;

    /* The driver's answer is the result; an error it reports is not */
    *pSupported = FALSE;
    if (!Device.IsKernelDeviceRemoved())
    {
        Device.GetVideoFuncs().pfnCheckVideoDecoderFormat(Device.GetDriverDevice(),
                                                          pDecoderProfile,
                                                          Format,
                                                          pSupported);
        Device.TakeDriverError();
    }

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::GetVideoDecoderConfigCount(
    _In_ const D3D11_VIDEO_DECODER_DESC* pDesc,
    _Out_ UINT* pCount)
{
    D3D11_1DDI_VIDEO_DECODER_DESC DdiDesc;

    if (pDesc == nullptr || pCount == nullptr)
        return E_INVALIDARG;

    *pCount = 0;
    DdiDesc = RxToDdiDecoderDesc(*pDesc);
    Device.GetVideoFuncs().pfnGetVideoDecoderConfigCount(Device.GetDriverDevice(), &DdiDesc, pCount);
    return Device.TakeDriverError();
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::GetVideoDecoderConfig(
    _In_ const D3D11_VIDEO_DECODER_DESC* pDesc,
    _In_ UINT Index,
    _Out_ D3D11_VIDEO_DECODER_CONFIG* pConfig)
{
    D3D11_1DDI_VIDEO_DECODER_CONFIG DdiConfig = {};
    D3D11_1DDI_VIDEO_DECODER_DESC DdiDesc;
    HRESULT hr;

    if (pDesc == nullptr || pConfig == nullptr)
        return E_INVALIDARG;

    DdiDesc = RxToDdiDecoderDesc(*pDesc);
    Device.GetVideoFuncs().pfnGetVideoDecoderConfig(Device.GetDriverDevice(), &DdiDesc, Index, &DdiConfig);
    hr = Device.TakeDriverError();
    if (FAILED(hr))
        return hr;

    memcpy(pConfig, &DdiConfig, sizeof(*pConfig));
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoDecoder(
    _In_ const D3D11_VIDEO_DECODER_DESC* pVideoDesc,
    _In_ const D3D11_VIDEO_DECODER_CONFIG* pConfig,
    _COM_Outptr_ ID3D11VideoDecoder** ppDecoder)
{
    RxVideoDecoder* Decoder;
    HRESULT hr;

    if (ppDecoder == nullptr)
        return E_POINTER;
    *ppDecoder = nullptr;
    if (pVideoDesc == nullptr || pConfig == nullptr)
        return E_INVALIDARG;

    hr = RxVideoDecoder::Create(Device, *pVideoDesc, *pConfig, &Decoder);
    if (SUCCEEDED(hr))
        *ppDecoder = Decoder;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoDecoderOutputView(
    _In_ ID3D11Resource* pResource,
    _In_ const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC* pDesc,
    _COM_Outptr_opt_ ID3D11VideoDecoderOutputView** ppVDOVView)
{
    RxVideoDecoderOutputView* View;
    HRESULT hr;

    if (ppVDOVView != nullptr)
        *ppVDOVView = nullptr;
    if (pResource == nullptr || pDesc == nullptr)
        return E_INVALIDARG;

    hr = RxVideoDecoderOutputView::Create(Device, pResource, *pDesc, &View);
    if (FAILED(hr))
        return hr;

    /* A null output pointer only validates the arguments */
    if (ppVDOVView == nullptr)
    {
        View->Release();
        return S_FALSE;
    }

    *ppVDOVView = View;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoProcessorEnumerator(
    _In_ const D3D11_VIDEO_PROCESSOR_CONTENT_DESC* pDesc,
    _COM_Outptr_ ID3D11VideoProcessorEnumerator** ppEnum)
{
    RxVideoProcessorEnumerator* Enumerator;
    HRESULT hr;

    if (ppEnum == nullptr)
        return E_INVALIDARG;
    *ppEnum = nullptr;
    if (pDesc == nullptr)
        return E_INVALIDARG;

    hr = RxVideoProcessorEnumerator::Create(Device, *pDesc, &Enumerator);
    if (SUCCEEDED(hr))
        *ppEnum = Enumerator;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoProcessor(
    _In_ ID3D11VideoProcessorEnumerator* pEnum,
    _In_ UINT RateConversionIndex,
    _COM_Outptr_ ID3D11VideoProcessor** ppVideoProcessor)
{
    RxVideoProcessorEnumerator* Enumerator = RxUnwrap<RxVideoProcessorEnumerator>(pEnum);
    RxVideoProcessor* Processor;
    HRESULT hr;

    if (ppVideoProcessor == nullptr)
        return E_INVALIDARG;
    *ppVideoProcessor = nullptr;
    if (Enumerator == nullptr)
        return E_INVALIDARG;

    hr = RxVideoProcessor::Create(Device, *Enumerator, RateConversionIndex, &Processor);
    if (SUCCEEDED(hr))
        *ppVideoProcessor = Processor;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoProcessorInputView(
    _In_ ID3D11Resource* pResource,
    _In_ ID3D11VideoProcessorEnumerator* pEnum,
    _In_ const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC* pDesc,
    _COM_Outptr_opt_ ID3D11VideoProcessorInputView** ppVPIView)
{
    RxVideoProcessorEnumerator* Enumerator = RxUnwrap<RxVideoProcessorEnumerator>(pEnum);
    RxVideoProcessorInputView* View;
    HRESULT hr;

    if (ppVPIView != nullptr)
        *ppVPIView = nullptr;
    if (pResource == nullptr || Enumerator == nullptr || pDesc == nullptr)
        return E_INVALIDARG;

    hr = RxVideoProcessorInputView::Create(Device, pResource, *Enumerator, *pDesc, &View);
    if (FAILED(hr))
        return hr;

    /* A null output pointer only validates the arguments */
    if (ppVPIView == nullptr)
    {
        View->Release();
        return S_FALSE;
    }

    *ppVPIView = View;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CreateVideoProcessorOutputView(
    _In_ ID3D11Resource* pResource,
    _In_ ID3D11VideoProcessorEnumerator* pEnum,
    _In_ const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC* pDesc,
    _COM_Outptr_opt_ ID3D11VideoProcessorOutputView** ppVPOView)
{
    RxVideoProcessorEnumerator* Enumerator = RxUnwrap<RxVideoProcessorEnumerator>(pEnum);
    RxVideoProcessorOutputView* View;
    HRESULT hr;

    if (ppVPOView != nullptr)
        *ppVPOView = nullptr;
    if (pResource == nullptr || Enumerator == nullptr || pDesc == nullptr)
        return E_INVALIDARG;

    hr = RxVideoProcessorOutputView::Create(Device, pResource, *Enumerator, *pDesc, &View);
    if (FAILED(hr))
        return hr;

    if (ppVPOView == nullptr)
    {
        View->Release();
        return S_FALSE;
    }

    *ppVPOView = View;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::GetCryptoSessionPrivateDataSize(
    _In_ const GUID* pCryptoType,
    _In_opt_ const GUID* pDecoderProfile,
    _In_ const GUID* pKeyExchangeType,
    _Out_ UINT* pPrivateInputSize,
    _Out_ UINT* pPrivateOutputSize)
{
    const auto GetSize = Device.GetVideoFuncs2().pfnGetCryptoSessionPrivateDataSize;

    if (pCryptoType == nullptr || pKeyExchangeType == nullptr || pPrivateInputSize == nullptr ||
        pPrivateOutputSize == nullptr)
    {
        return E_INVALIDARG;
    }

    /* Only hardware protection key exchange carries private data */
    if (*pKeyExchangeType != D3D11_KEY_EXCHANGE_HW_PROTECTION)
        return E_INVALIDARG;

    *pPrivateInputSize = 0;
    *pPrivateOutputSize = 0;
    if (!Device.IsKernelDeviceRemoved() && GetSize != nullptr)
    {
        GetSize(Device.GetDriverDevice(), pCryptoType, pDecoderProfile, pKeyExchangeType, pPrivateInputSize,
                pPrivateOutputSize);
        Device.TakeDriverError();
    }

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::GetVideoDecoderCaps(
    _In_ const GUID* pDecoderProfile,
    _In_ UINT SampleWidth,
    _In_ UINT SampleHeight,
    _In_ const DXGI_RATIONAL* pFrameRate,
    _In_ UINT BitRate,
    _In_opt_ const GUID* pCryptoType,
    _Out_ UINT* pDecoderCaps)
{
    static constexpr GUID PlayReadyProtection =
        { 0xf4637010, 0x03c3, 0x42cd, { 0xb9, 0x32, 0xb4, 0x8a, 0xdf, 0x3a, 0x6a, 0x54 } };
    const auto Query = Device.GetVideoFuncs2().pfnQueryVideoCapabilities;
    D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_CAPS Data = {};
    D3D11_VIDEO_CONTENT_PROTECTION_CAPS Protection = {};
    UINT Caps;

    if (pDecoderCaps != nullptr)
        *pDecoderCaps = 0;
    if (pDecoderProfile == nullptr || pDecoderCaps == nullptr || pFrameRate == nullptr)
        return E_INVALIDARG;
    if (!IsKnownProfile(*pDecoderProfile) || SampleWidth == 0 || SampleHeight == 0)
        return E_INVALIDARG;

    /* A driver without the 2.0 capability query leaves every cap clear */
    if (Device.IsKernelDeviceRemoved() || Query == nullptr)
        return S_OK;

    Data.DecodeProfile = *pDecoderProfile;
    Data.SampleWidth = SampleWidth;
    Data.SampleHeight = SampleHeight;
    Data.FrameRate = *pFrameRate;
    Data.BitRate = BitRate;
    Data.pCryptoType = pCryptoType;
    Query(Device.GetDriverDevice(), D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_DECODER_CAPS, sizeof(Data), &Data);
    Device.TakeDriverError();
    Caps = Data.Caps;

    /* PlayReady decoding also needs protected uncompressed output from the hardware */
    if (!(Caps & D3DWDDM2_0DDI_VIDEO_DECODER_CAP_UNSUPPORTED) && pCryptoType != nullptr &&
        *pCryptoType == PlayReadyProtection)
    {
        if (FAILED(GetContentProtectionCaps(nullptr, nullptr, &Protection)) ||
            !(Protection.Caps & D3D11_CONTENT_PROTECTION_CAPS_HARDWARE_PROTECT_UNCOMPRESSED))
        {
            Caps = D3DWDDM2_0DDI_VIDEO_DECODER_CAP_UNSUPPORTED;
        }
    }

    if (Caps & D3DWDDM2_0DDI_VIDEO_DECODER_CAP_UNSUPPORTED)
    {
        *pDecoderCaps = D3D11_VIDEO_DECODER_CAPS_UNSUPPORTED;
        return S_OK;
    }

    if (Caps & D3DWDDM2_0DDI_VIDEO_DECODER_CAP_DOWNSAMPLE)
        *pDecoderCaps |= D3D11_VIDEO_DECODER_CAPS_DOWNSAMPLE;
    if (Caps & D3DWDDM2_0DDI_VIDEO_DECODER_CAP_NON_REAL_TIME)
        *pDecoderCaps |= D3D11_VIDEO_DECODER_CAPS_NON_REAL_TIME;
    if (Caps & D3DWDDM2_0DDI_VIDEO_DECODER_CAP_DOWNSAMPLE_REQUIRED)
        *pDecoderCaps |= D3D11_VIDEO_DECODER_CAPS_DOWNSAMPLE_REQUIRED;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CheckVideoDecoderDownsampling(
    _In_ const D3D11_VIDEO_DECODER_DESC* pInputDesc,
    _In_ DXGI_COLOR_SPACE_TYPE InputColorSpace,
    _In_ const D3D11_VIDEO_DECODER_CONFIG* pInputConfig,
    _In_ const DXGI_RATIONAL* pFrameRate,
    _In_ const D3D11_VIDEO_SAMPLE_DESC* pOutputDesc,
    _Out_ BOOL* pSupported,
    _Out_ BOOL* pRealTimeHint)
{
    D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_DOWNSAMPLING Data = {};
    D3D11_1DDI_VIDEO_DECODER_DESC InputDesc;
    D3D11_1DDI_VIDEO_DECODER_DESC OutputDesc = {};
    D3D11_1DDI_VIDEO_DECODER_CONFIG Config;
    UINT Caps = 0;
    HRESULT hr;

    if (pInputDesc == nullptr || pInputConfig == nullptr || pOutputDesc == nullptr || pFrameRate == nullptr ||
        pSupported == nullptr || pRealTimeHint == nullptr)
    {
        return E_INVALIDARG;
    }

    *pSupported = FALSE;
    *pRealTimeHint = FALSE;
    hr = ValidateDecoderDesc(*pInputDesc);
    if (FAILED(hr))
        return hr;
    if (!RxIsVideoColorSpace(InputColorSpace) || !RxIsVideoColorSpace(pOutputDesc->ColorSpace))
        return E_INVALIDARG;
    if (pOutputDesc->Width == 0 || pOutputDesc->Height == 0)
        return E_INVALIDARG;

    /* Only a profile the driver can downsample is worth asking about */
    hr = GetVideoDecoderCaps(&pInputDesc->Guid, pInputDesc->SampleWidth, pInputDesc->SampleHeight, pFrameRate, 0,
                             nullptr, &Caps);
    if (FAILED(hr))
        return hr;
    if (!(Caps & D3D11_VIDEO_DECODER_CAPS_DOWNSAMPLE))
        return E_INVALIDARG;

    if (Device.IsKernelDeviceRemoved())
        return S_OK;

    InputDesc = RxToDdiDecoderDesc(*pInputDesc);
    memcpy(&Config, pInputConfig, sizeof(Config));
    OutputDesc.Guid = pInputDesc->Guid;
    OutputDesc.SampleWidth = pOutputDesc->Width;
    OutputDesc.SampleHeight = pOutputDesc->Height;
    OutputDesc.OutputFormat = pOutputDesc->Format;

    Data.pInputDesc = &InputDesc;
    Data.InputColorSpace = (D3DDDI_COLOR_SPACE_TYPE)InputColorSpace;
    Data.pInputConfig = &Config;
    Data.pFrameRate = pFrameRate;
    Data.pOutputDesc = &OutputDesc;
    Data.OutputColorSpace = (D3DDDI_COLOR_SPACE_TYPE)pOutputDesc->ColorSpace;
    Device.GetVideoFuncs2().pfnQueryVideoCapabilities(Device.GetDriverDevice(),
                                                      D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_DECODER_DOWNSAMPLING,
                                                      sizeof(Data), &Data);
    Device.TakeDriverError();
    *pSupported = Data.Supported;
    *pRealTimeHint = Data.RealTime;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::RecommendVideoDecoderDownsampleParameters(
    _In_ const D3D11_VIDEO_DECODER_DESC* pInputDesc,
    _In_ DXGI_COLOR_SPACE_TYPE InputColorSpace,
    _In_ const D3D11_VIDEO_DECODER_CONFIG* pInputConfig,
    _In_ const DXGI_RATIONAL* pFrameRate,
    _Out_ D3D11_VIDEO_SAMPLE_DESC* pRecommendedOutputDesc)
{
    D3DWDDM2_0DDI_VIDEO_CAPABILITY_RECOMMEND_DECODER_DOWNSAMPLING Data = {};
    D3D11_1DDI_VIDEO_DECODER_DESC InputDesc;
    D3D11_1DDI_VIDEO_DECODER_DESC OutputDesc = {};
    D3D11_1DDI_VIDEO_DECODER_CONFIG Config;
    UINT Caps = 0;
    HRESULT hr;

    if (pInputDesc == nullptr || pInputConfig == nullptr || pFrameRate == nullptr || pRecommendedOutputDesc == nullptr)
        return E_INVALIDARG;

    hr = ValidateDecoderDesc(*pInputDesc);
    if (FAILED(hr))
        return hr;
    if (!RxIsVideoColorSpace(InputColorSpace))
        return E_INVALIDARG;

    hr = GetVideoDecoderCaps(&pInputDesc->Guid, pInputDesc->SampleWidth, pInputDesc->SampleHeight, pFrameRate, 0,
                             nullptr, &Caps);
    if (FAILED(hr))
        return hr;
    if (!(Caps & D3D11_VIDEO_DECODER_CAPS_DOWNSAMPLE))
        return E_INVALIDARG;

    /* A removed device recommends the input as it is */
    if (Device.IsKernelDeviceRemoved())
    {
        pRecommendedOutputDesc->Width = pInputDesc->SampleWidth;
        pRecommendedOutputDesc->Height = pInputDesc->SampleHeight;
        pRecommendedOutputDesc->Format = pInputDesc->OutputFormat;
        pRecommendedOutputDesc->ColorSpace = InputColorSpace;
        return S_OK;
    }

    InputDesc = RxToDdiDecoderDesc(*pInputDesc);
    memcpy(&Config, pInputConfig, sizeof(Config));
    Data.pInputDesc = &InputDesc;
    Data.InputColorSpace = (D3DDDI_COLOR_SPACE_TYPE)InputColorSpace;
    Data.pInputConfig = &Config;
    Data.pFrameRate = pFrameRate;
    Data.pOutputDesc = &OutputDesc;
    Device.GetVideoFuncs2().pfnQueryVideoCapabilities(Device.GetDriverDevice(),
                                                      D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_RECOMMEND_DECODER_DOWNSAMPLING,
                                                      sizeof(Data), &Data);
    Device.TakeDriverError();
    pRecommendedOutputDesc->Width = OutputDesc.SampleWidth;
    pRecommendedOutputDesc->Height = OutputDesc.SampleHeight;
    pRecommendedOutputDesc->Format = OutputDesc.OutputFormat;
    pRecommendedOutputDesc->ColorSpace = (DXGI_COLOR_SPACE_TYPE)Data.OutputColorSpace;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxVideoDevice::CheckFeatureSupport(
    D3D11_FEATURE_VIDEO Feature,
    _Out_writes_bytes_(FeatureSupportDataSize) void* pFeatureSupportData,
    UINT FeatureSupportDataSize)
{
    D3D11_FEATURE_DATA_VIDEO_DECODER_HISTOGRAM* Histogram;
    D3DWDDM2_4DDI_VIDEO_CAPABILITY_DECODER_HISTOGRAM Data = {};
    const auto Query = Device.GetVideoFuncs2().pfnQueryVideoCapabilities;
    DXGI_FORMAT Format;
    BOOLEAN IsValid;
    UINT Table = Device.GetVideoTableId();

    if (Feature != D3D11_FEATURE_VIDEO_DECODER_HISTOGRAM || FeatureSupportDataSize != sizeof(*Histogram) ||
        pFeatureSupportData == nullptr)
    {
        return E_INVALIDARG;
    }

    Histogram = static_cast<D3D11_FEATURE_DATA_VIDEO_DECODER_HISTOGRAM*>(pFeatureSupportData);
    Format = Histogram->DecoderDesc.OutputFormat;

    /* Histograms came with the 2.4 DDI and only for the uncompressed video output formats */
    if ((Table != D3DWDDM2_4DDI_VIDEO_FUNCTIONS_RS4_0 && Table != D3DWDDM2_4DDI_VIDEO_FUNCTIONS) || Query == nullptr ||
        Format < DXGI_FORMAT_AYUV || Format >= DXGI_FORMAT_NV11 || Format == DXGI_FORMAT_420_OPAQUE)
    {
        Histogram->Components = D3D11_VIDEO_DECODER_HISTOGRAM_COMPONENT_FLAG_NONE;
        Histogram->BinCount = 0;
        Histogram->CounterBitDepth = 0;
        return S_OK;
    }

    Data.DecoderDesc = RxToDdiDecoderDesc(Histogram->DecoderDesc);
    Query(Device.GetDriverDevice(), D3DWDDM2_4DDI_VIDEO_CAPABILITY_QUERY_DECODER_HISTOGRAM, sizeof(Data), &Data);
    Device.TakeDriverError();

    /* Four components at most; any reported come with at least 64 bins, a power of two, of 16, 24 or 32 bits */
    IsValid = (Data.Components & ~0xFu) == 0;
    if (Data.Components != 0)
    {
        if (Data.BinCount < 64 || (Data.BinCount & (Data.BinCount - 1)) != 0)
            IsValid = FALSE;
        if (Data.CounterBitDepth != 16 && Data.CounterBitDepth != 24 && Data.CounterBitDepth != 32)
            IsValid = FALSE;
    }

    if (!IsValid)
    {
        RX_TRACE(L"driver histogram caps out of range: components 0x%X bins %u depth %u",
                 Data.Components, Data.BinCount, Data.CounterBitDepth);
        Histogram->Components = D3D11_VIDEO_DECODER_HISTOGRAM_COMPONENT_FLAG_NONE;
        Histogram->BinCount = 0;
        Histogram->CounterBitDepth = 0;
        return DXGI_ERROR_DRIVER_INTERNAL_ERROR;
    }

    Histogram->Components = (D3D11_VIDEO_DECODER_HISTOGRAM_COMPONENT_FLAGS)Data.Components;
    Histogram->BinCount = Data.BinCount;
    Histogram->CounterBitDepth = Data.CounterBitDepth;
    return S_OK;
}
