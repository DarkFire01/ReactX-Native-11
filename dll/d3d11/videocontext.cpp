/*
 * PROJECT:     ReactX Direct3D 11 runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hand written ID3D11VideoContext methods
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "videoobjects.hpp"

#include <vector>

/* Every decoder and view reaching this context was created by this runtime */
static
RxVideoDecoder*
RxDecoderFrom(
    _In_ ID3D11VideoDecoder* Decoder)
{
    return static_cast<RxVideoDecoder*>(Decoder);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (riid == __uuidof(ID3D11VideoContext) || riid == __uuidof(ID3D11VideoContext1) ||
        riid == __uuidof(ID3D11VideoContext2) || riid == __uuidof(ID3D11VideoContext3))
    {
        *ppvObject = static_cast<ID3D11VideoContext3*>(this);
        AddRef();
        return S_OK;
    }

    return Device.GetContext().QueryInterface(riid, ppvObject);
}

ULONG
STDMETHODCALLTYPE
RxVideoContext::AddRef(VOID)
{
    return Device.AddRef();
}

ULONG
STDMETHODCALLTYPE
RxVideoContext::Release(VOID)
{
    return Device.Release();
}

VOID
STDMETHODCALLTYPE
RxVideoContext::GetDevice(
    _Outptr_ ID3D11Device** ppDevice)
{
    Device.AddRef();
    *ppDevice = &Device;
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::GetPrivateData(
    _In_ REFGUID guid,
    _Inout_ UINT* pDataSize,
    _Out_writes_bytes_opt_(*pDataSize) void* pData)
{
    return PrivateData.Get(guid, pDataSize, pData);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::SetPrivateData(
    _In_ REFGUID guid,
    _In_ UINT DataSize,
    _In_reads_bytes_opt_(DataSize) const void* pData)
{
    return PrivateData.Set(guid, DataSize, pData, nullptr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::SetPrivateDataInterface(
    _In_ REFGUID guid,
    _In_opt_ const IUnknown* pData)
{
    return PrivateData.Set(guid, 0, nullptr, pData);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::GetDecoderBuffer(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ D3D11_VIDEO_DECODER_BUFFER_TYPE Type,
    _Out_ UINT* pBufferSize,
    _Outptr_result_bytebuffer_(*pBufferSize) void** ppBuffer)
{
    if (pDecoder == nullptr || pBufferSize == nullptr || ppBuffer == nullptr)
        return E_INVALIDARG;

    return RxDecoderFrom(pDecoder)->MapBuffer(Type, pBufferSize, ppBuffer);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::ReleaseDecoderBuffer(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ D3D11_VIDEO_DECODER_BUFFER_TYPE Type)
{
    if (pDecoder == nullptr)
        return E_INVALIDARG;

    return RxDecoderFrom(pDecoder)->UnmapBuffer(Type);
}

/* Up to four histogram buffers: each needs a component the decoder reports and room at a 256 byte offset */
static
HRESULT
RxCheckHistograms(
    _In_ RxDevice& Device,
    _In_ RxVideoDecoder* Decoder,
    _In_ UINT Count,
    _In_reads_opt_(Count) const UINT* Offsets,
    _In_reads_opt_(Count) ID3D11Buffer* const* Buffers)
{
    constexpr UINT AllowedMiscFlags =
        D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS |
        D3D11_RESOURCE_MISC_BUFFER_STRUCTURED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX |
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_RESTRICT_SHARED_RESOURCE |
        D3D11_RESOURCE_MISC_RESTRICT_SHARED_RESOURCE_DRIVER;
    D3D11_FEATURE_DATA_VIDEO_DECODER_HISTOGRAM Support = {};
    D3D11_BUFFER_DESC Desc;
    UINT64 End;
    UINT Index;
    HRESULT hr;

    if (Count > D3D11_4_VIDEO_DECODER_MAX_HISTOGRAM_COMPONENTS)
        return E_INVALIDARG;
    if (Count == 0)
        return S_OK;

    Support.DecoderDesc = Decoder->GetDesc();
    hr = Device.GetVideoDevice().CheckFeatureSupport(D3D11_FEATURE_VIDEO_DECODER_HISTOGRAM, &Support, sizeof(Support));
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count; Index++)
    {
        if (Buffers[Index] == nullptr)
            continue;

        Buffers[Index]->GetDesc(&Desc);
        End = (UINT64)Offsets[Index] + 4ull * Support.BinCount;
        if (!(Support.Components & (1u << Index)) || (Offsets[Index] & 0xFF) != 0 || End > Desc.ByteWidth ||
            (Desc.MiscFlags & ~AllowedMiscFlags) != 0)
        {
            return E_INVALIDARG;
        }
    }

    return S_OK;
}

/* The begin frame struct grew histograms with the 2.4 DDI; the first 2.4 build had wider offsets */
static
HRESULT
RxBeginDecoderFrame(
    _In_ RxDevice& Device,
    _In_ RxVideoDecoder* Decoder,
    _In_ RxVideoDecoderOutputView* View,
    _In_ UINT ContentKeySize,
    _In_reads_bytes_opt_(ContentKeySize) const void* pContentKey,
    _In_ UINT HistogramCount,
    _In_reads_opt_(HistogramCount) const UINT* Offsets,
    _In_reads_opt_(HistogramCount) ID3D11Buffer* const* Buffers)
{
    const auto BeginFrame = Device.GetVideoFuncs2().pfnVideoDecoderBeginFrame;
    D3DWDDM2_4DDIARG_VIDEODECODERBEGINFRAME_RS4_0 FirstBuild = {};
    D3DWDDM2_4DDIARG_VIDEODECODERBEGINFRAME Args = {};
    D3D11_1DDIARG_VIDEODECODERBEGINFRAME Legacy = {};
    const VOID* Sent;
    DdiResource* Backing;
    UINT Index;
    HRESULT hr;

    hr = RxCheckHistograms(Device, Decoder, HistogramCount, Offsets, Buffers);
    if (FAILED(hr))
        return hr;

    Args.hOutputView = View->GetHandle();
    Args.pContentKey = pContentKey;
    Args.ContentKeySize = ContentKeySize;
    for (Index = 0; Index < HistogramCount; Index++)
    {
        Backing = (Buffers[Index] != nullptr) ? RxGetDdiResource(Buffers[Index]) : nullptr;
        if (Backing == nullptr)
            continue;

        Args.Histograms[Index].Offset = Offsets[Index];
        Args.Histograms[Index].hBuffer = Backing->GetHandle();
    }

    switch (Device.GetVideoTableId())
    {
        case D3DWDDM2_4DDI_VIDEO_FUNCTIONS:
            Sent = &Args;
            break;

        case D3DWDDM2_4DDI_VIDEO_FUNCTIONS_RS4_0:
            FirstBuild.hOutputView = Args.hOutputView;
            FirstBuild.pContentKey = Args.pContentKey;
            FirstBuild.ContentKeySize = Args.ContentKeySize;
            for (Index = 0; Index < D3DWDDM2_4DDI_VIDEO_DECODER_MAX_HISTOGRAM_COMPONENTS; Index++)
            {
                FirstBuild.Histograms[Index].Offset = Args.Histograms[Index].Offset;
                FirstBuild.Histograms[Index].hBuffer = Args.Histograms[Index].hBuffer;
            }
            Sent = &FirstBuild;
            break;

        default:
            Legacy.hOutputView = Args.hOutputView;
            Legacy.pContentKey = Args.pContentKey;
            Legacy.ContentKeySize = Args.ContentKeySize;
            Sent = &Legacy;
            break;
    }

    hr = BeginFrame(Device.GetDriverDevice(), Decoder->GetHandle(),
                    static_cast<const D3DWDDM2_4DDIARG_VIDEODECODERBEGINFRAME*>(Sent));
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();

    /* The frame is a write to the output texture; video processor reads check for it */
    if (SUCCEEDED(hr))
    {
        View->NoteWrite();
        Decoder->HasBegunFrame = TRUE;
    }

    /* A busy decoder is reported as still drawing; the API calls that E_PENDING */
    if (hr == DXGI_DDI_ERR_WASSTILLDRAWING)
        return E_PENDING;
    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderBeginFrame(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ ID3D11VideoDecoderOutputView* pView,
    _In_ UINT ContentKeySize,
    _In_reads_bytes_opt_(ContentKeySize) const void* pContentKey)
{
    if (pDecoder == nullptr || pView == nullptr)
        return E_INVALIDARG;

    return RxBeginDecoderFrame(Device, RxDecoderFrom(pDecoder), static_cast<RxVideoDecoderOutputView*>(pView),
                               ContentKeySize, pContentKey, 0, nullptr, nullptr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderBeginFrame1(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ ID3D11VideoDecoderOutputView* pView,
    _In_ UINT ContentKeySize,
    _In_reads_bytes_opt_(ContentKeySize) const void* pContentKey,
    _In_range_(0, D3D11_4_VIDEO_DECODER_MAX_HISTOGRAM_COMPONENTS) UINT NumComponentHistograms,
    _In_reads_opt_(NumComponentHistograms) const UINT* pHistogramOffsets,
    _In_reads_opt_(NumComponentHistograms) ID3D11Buffer* const* ppHistogramBuffers)
{
    if (pDecoder == nullptr || pView == nullptr)
        return E_INVALIDARG;
    if (NumComponentHistograms != 0 && (pHistogramOffsets == nullptr || ppHistogramBuffers == nullptr))
        return E_INVALIDARG;

    return RxBeginDecoderFrame(Device, RxDecoderFrom(pDecoder), static_cast<RxVideoDecoderOutputView*>(pView),
                               ContentKeySize, pContentKey, NumComponentHistograms, pHistogramOffsets,
                               ppHistogramBuffers);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderEndFrame(
    _In_ ID3D11VideoDecoder* pDecoder)
{
    if (pDecoder == nullptr)
        return E_INVALIDARG;

    Device.GetVideoFuncs().pfnVideoDecoderEndFrame(Device.GetDriverDevice(), RxDecoderFrom(pDecoder)->GetHandle());
    return RxApiResult(Device.TakeDriverError());
}

/* Hands the driver a private call on a decoder; drivers also use it as their own escape */
APP_DEPRECATED_HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderExtension(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ const D3D11_VIDEO_DECODER_EXTENSION* pExtensionData)
{
    D3D11_1DDIARG_VIDEODECODEREXTENSION Args = {};
    std::vector<D3D10DDI_HRESOURCE> Resources;
    DdiResource* Backing;
    UINT Index;
    HRESULT hr;

    if (pDecoder == nullptr || pExtensionData == nullptr)
        return E_INVALIDARG;

    /* A count goes with a list and no count with none */
    if ((pExtensionData->ResourceCount != 0) != (pExtensionData->ppResourceList != nullptr))
        return E_INVALIDARG;

    Resources.resize(pExtensionData->ResourceCount);
    for (Index = 0; Index < pExtensionData->ResourceCount; Index++)
    {
        Backing = RxGetDdiResource(pExtensionData->ppResourceList[Index]);
        if (Backing == nullptr)
            return E_INVALIDARG;
        Resources[Index] = Backing->GetHandle();
    }

    Args.Function = pExtensionData->Function;
    Args.pPrivateInputData = pExtensionData->pPrivateInputData;
    Args.PrivateInputDataSize = pExtensionData->PrivateInputDataSize;
    Args.pPrivateOutputData = pExtensionData->pPrivateOutputData;
    Args.PrivateOutputDataSize = pExtensionData->PrivateOutputDataSize;
    Args.ResourceCount = pExtensionData->ResourceCount;
    Args.pResourceList = Resources.empty() ? nullptr : Resources.data();

    hr = Device.GetVideoFuncs().pfnVideoDecoderExtension(Device.GetDriverDevice(),
                                                         RxDecoderFrom(pDecoder)->GetHandle(),
                                                         &Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"DecoderExtension function 0x%X failed 0x%08lX", pExtensionData->Function, hr);
    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::SubmitDecoderBuffers(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ UINT NumBuffers,
    _In_reads_(NumBuffers) const D3D11_VIDEO_DECODER_BUFFER_DESC* pBufferDesc)
{
    std::vector<D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC> Descs;
    RxVideoDecoder* Decoder;
    DdiResource* Buffer;
    UINT Index;
    HRESULT hr;

    if (pDecoder == nullptr || NumBuffers == 0 || pBufferDesc == nullptr)
        return E_INVALIDARG;

    Decoder = RxDecoderFrom(pDecoder);
    Descs.resize(NumBuffers);
    for (Index = 0; Index < NumBuffers; Index++)
    {
        const D3D11_VIDEO_DECODER_BUFFER_DESC& Source = pBufferDesc[Index];
        D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC& Target = Descs[Index];

        Buffer = Decoder->GetBuffer(Source.BufferType);
        if (Buffer == nullptr)
            return E_INVALIDARG;

        Target = {};
        Target.hResource = Buffer->GetHandle();
        Target.BufferType = (D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE)(Source.BufferType + 1);
        Target.BufferIndex = Source.BufferIndex;
        Target.DataOffset = Source.DataOffset;
        Target.DataSize = Source.DataSize;
        Target.FirstMBaddress = Source.FirstMBaddress;
        Target.NumMBsInBuffer = Source.NumMBsInBuffer;
        Target.Width = Source.Width;
        Target.Height = Source.Height;
        Target.Stride = Source.Stride;
        Target.ReservedBits = Source.ReservedBits;
        Target.pIV = Source.pIV;
        Target.IVSize = (Source.pIV != nullptr) ? Source.IVSize : 0;
        Target.PartialEncryption = Source.PartialEncryption;
        Target.EncryptedBlockInfo.NumEncryptedBytesAtBeginning = Source.EncryptedBlockInfo.NumEncryptedBytesAtBeginning;
        Target.EncryptedBlockInfo.NumBytesInSkipPattern = Source.EncryptedBlockInfo.NumBytesInSkipPattern;
        Target.EncryptedBlockInfo.NumBytesInEncryptPattern = Source.EncryptedBlockInfo.NumBytesInEncryptPattern;
    }

    hr = Device.GetVideoFuncs().pfnVideoDecoderSubmitBuffers(Device.GetDriverDevice(), Decoder->GetHandle(),
                                                             NumBuffers, Descs.data());
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    return RxApiResult(hr);
}

/* One buffer of a 1 or 2 submission in the 2.4 layout; stripe counts stay zero for the first kind */
static
BOOLEAN
RxToDdiBufferDesc(
    _In_ RxVideoDecoder* Decoder,
    _In_ D3D11_VIDEO_DECODER_BUFFER_TYPE Type,
    _In_ UINT DataOffset,
    _In_ UINT DataSize,
    _In_opt_ void* pIV,
    _In_ UINT IVSize,
    _In_opt_ D3D11_VIDEO_DECODER_SUB_SAMPLE_MAPPING_BLOCK* pSubSamples,
    _In_ UINT SubSampleCount,
    _Out_ D3DWDDM2_4DDI_VIDEO_DECODER_BUFFER_DESC* Target)
{
    DdiResource* Buffer = Decoder->GetBuffer(Type);

    static_assert(sizeof(D3D11_VIDEO_DECODER_SUB_SAMPLE_MAPPING_BLOCK) ==
                  sizeof(D3DWDDM2_0DDI_VIDEO_DECODER_SUB_SAMPLE_MAPPING_BLOCK));

    *Target = {};
    if (Buffer == nullptr)
        return FALSE;

    Target->hResource = Buffer->GetHandle();
    Target->BufferType = (D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE)(Type + 1);
    Target->DataOffset = DataOffset;
    Target->DataSize = DataSize;
    Target->pIV = pIV;
    Target->IVSize = (pIV != nullptr) ? IVSize : 0;
    Target->pSubSampleMappingBlock = reinterpret_cast<D3DWDDM2_0DDI_VIDEO_DECODER_SUB_SAMPLE_MAPPING_BLOCK*>(pSubSamples);
    Target->SubSampleMappingCount = SubSampleCount;
    return TRUE;
}

/* Drivers before the 2.4 DDI take the shorter desc, without the stripe counts */
static
HRESULT
RxSubmitDdiBuffers(
    _In_ RxDevice& Device,
    _In_ RxVideoDecoder* Decoder,
    _In_ std::vector<D3DWDDM2_4DDI_VIDEO_DECODER_BUFFER_DESC>& Descs)
{
    const auto Submit = Device.GetVideoFuncs2().pfnVideoDecoderSubmitBuffers2;
    std::vector<D3DWDDM2_0DDI_VIDEO_DECODER_BUFFER_DESC1> Short;
    UINT Table = Device.GetVideoTableId();
    HRESULT hr;

    if (Submit == nullptr)
        return E_INVALIDARG;

    if (Table == D3DWDDM2_4DDI_VIDEO_FUNCTIONS || Table == D3DWDDM2_4DDI_VIDEO_FUNCTIONS_RS4_0)
    {
        hr = Submit(Device.GetDriverDevice(), Decoder->GetHandle(), (UINT)Descs.size(), Descs.data());
    }
    else
    {
        Short.resize(Descs.size());
        for (SIZE_T Index = 0; Index < Descs.size(); Index++)
            memcpy(&Short[Index], &Descs[Index], sizeof(Short[Index]));

        hr = reinterpret_cast<PFND3DWDDM2_0DDI_VIDEODECODERSUBMITBUFFERS1>(Submit)(
            Device.GetDriverDevice(), Decoder->GetHandle(), (UINT)Short.size(), Short.data());
    }

    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::SubmitDecoderBuffers1(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ UINT NumBuffers,
    _In_reads_(NumBuffers) const D3D11_VIDEO_DECODER_BUFFER_DESC1* pBufferDesc)
{
    std::vector<D3DWDDM2_4DDI_VIDEO_DECODER_BUFFER_DESC> Descs;
    RxVideoDecoder* Decoder;
    UINT Index;

    if (pDecoder == nullptr || NumBuffers == 0 || pBufferDesc == nullptr)
        return E_INVALIDARG;

    Decoder = RxDecoderFrom(pDecoder);
    Descs.resize(NumBuffers);
    for (Index = 0; Index < NumBuffers; Index++)
    {
        const D3D11_VIDEO_DECODER_BUFFER_DESC1& Source = pBufferDesc[Index];

        if (!RxToDdiBufferDesc(Decoder, Source.BufferType, Source.DataOffset, Source.DataSize, Source.pIV,
                               Source.IVSize, Source.pSubSampleMappingBlock, Source.SubSampleMappingCount,
                               &Descs[Index]))
        {
            return E_INVALIDARG;
        }
    }

    return RxSubmitDdiBuffers(Device, Decoder, Descs);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::SubmitDecoderBuffers2(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ UINT NumBuffers,
    _In_reads_(NumBuffers) const D3D11_VIDEO_DECODER_BUFFER_DESC2* pBufferDesc)
{
    std::vector<D3DWDDM2_4DDI_VIDEO_DECODER_BUFFER_DESC> Descs;
    RxVideoDecoder* Decoder;
    UINT Index;

    if (pDecoder == nullptr || NumBuffers == 0 || pBufferDesc == nullptr)
        return E_INVALIDARG;

    Decoder = RxDecoderFrom(pDecoder);
    Descs.resize(NumBuffers);
    for (Index = 0; Index < NumBuffers; Index++)
    {
        const D3D11_VIDEO_DECODER_BUFFER_DESC2& Source = pBufferDesc[Index];

        if (!RxToDdiBufferDesc(Decoder, Source.BufferType, Source.DataOffset, Source.DataSize, Source.pIV,
                               Source.IVSize, Source.pSubSampleMappingBlock, Source.SubSampleMappingCount,
                               &Descs[Index]))
        {
            return E_INVALIDARG;
        }

        Descs[Index].cBlocksStripeEncrypted = Source.cBlocksStripeEncrypted;
        Descs[Index].cBlocksStripeClear = Source.cBlocksStripeClear;
    }

    return RxSubmitDdiBuffers(Device, Decoder, Descs);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderEnableDownsampling(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ DXGI_COLOR_SPACE_TYPE InputColorSpace,
    _In_ const D3D11_VIDEO_SAMPLE_DESC* pOutputDesc,
    _In_ UINT ReferenceFrameCount)
{
    const DXGI_RATIONAL FrameRate = { 30, 1 };
    D3D11_1DDI_VIDEO_DECODER_DESC OutputDesc = {};
    RxVideoDecoder* Decoder;
    BOOL IsSupported = FALSE;
    BOOL IsRealTime = FALSE;
    HRESULT hr;

    if (pDecoder == nullptr || pOutputDesc == nullptr)
        return E_INVALIDARG;

    /* Only before the first frame, and only for an output the driver says it can make */
    Decoder = RxDecoderFrom(pDecoder);
    if (Decoder->HasBegunFrame)
        return E_INVALIDARG;

    Device.GetVideoDevice().CheckVideoDecoderDownsampling(&Decoder->GetDesc(), InputColorSpace, &Decoder->GetConfig(),
                                                          &FrameRate, pOutputDesc, &IsSupported, &IsRealTime);
    if (!IsSupported)
        return E_INVALIDARG;

    /* The output desc names no profile of its own */
    OutputDesc.SampleWidth = pOutputDesc->Width;
    OutputDesc.SampleHeight = pOutputDesc->Height;
    OutputDesc.OutputFormat = pOutputDesc->Format;
    hr = Device.GetVideoFuncs2().pfnVideoDecoderEnableDownsampling(Device.GetDriverDevice(), Decoder->GetHandle(),
                                                                    (D3DDDI_COLOR_SPACE_TYPE)InputColorSpace,
                                                                    &OutputDesc,
                                                                    (D3DDDI_COLOR_SPACE_TYPE)pOutputDesc->ColorSpace,
                                                                    ReferenceFrameCount);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxVideoContext::DecoderUpdateDownsampling(
    _In_ ID3D11VideoDecoder* pDecoder,
    _In_ const D3D11_VIDEO_SAMPLE_DESC* pOutputDesc)
{
    UNREFERENCED_PARAMETER(pDecoder);
    UNREFERENCED_PARAMETER(pOutputDesc);

    /* Downsampling is never left on for an update to change, so every update is refused */
    return E_INVALIDARG;
}
