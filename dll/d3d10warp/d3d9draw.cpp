/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 shaders, declarations and draws, run on the WARP pipeline
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"
#include <float.h>

/* Scratch buffer that holds generated or copied indices */
static constexpr UINT RxWarp9IndexScratch = RxWarp9Streams;

static
RxWarp9Device *
RxWarp9DeviceFrom(
    _In_ HANDLE Device)
{
    return static_cast<RxWarp9Device *>(Device);
}

static
FLOAT
RxWarp9Float(
    _In_ UINT Bits)
{
    FLOAT Value;

    memcpy(&Value, &Bits, sizeof(Value));
    return Value;
}

/* A D3DCOLOR as red, green, blue and alpha */
static
VOID
RxWarp9UnpackColor(
    _In_ UINT Color,
    _Out_writes_(4) FLOAT *Rgba)
{
    Rgba[0] = (FLOAT)((Color >> 16) & 0xFF) / 255.0f;
    Rgba[1] = (FLOAT)((Color >> 8) & 0xFF) / 255.0f;
    Rgba[2] = (FLOAT)(Color & 0xFF) / 255.0f;
    Rgba[3] = (FLOAT)((Color >> 24) & 0xFF) / 255.0f;
}

RxWarp9Declaration::~RxWarp9Declaration()
{
    delete Passthrough;
}

HRESULT
APIENTRY
RxWarp9Ddi::CreateVertexShaderDecl(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATEVERTEXSHADERDECL *Args,
    _In_reads_(Args->NumVertexElements) const D3DDDIVERTEXELEMENT *Elements)
{
    static UINT NextSerial;
    RxWarpLock Lock;
    RxWarp9Declaration *Declaration;

    UNREFERENCED_PARAMETER(Device);
    if (Args->NumVertexElements != 0 && Elements == nullptr)
        return E_INVALIDARG;
    Declaration = new (std::nothrow) RxWarp9Declaration();
    if (Declaration == nullptr)
        return E_OUTOFMEMORY;
    for (UINT Index = 0; Index < Args->NumVertexElements; Index++)
    {
        const D3DDDIVERTEXELEMENT &Element = Elements[Index];

        if (Element.Stream == 0xFF || Element.Type == D3DDECLTYPE_UNUSED)
            break;
        Declaration->Elements.push_back(Element);
        if (Element.Usage == D3DDECLUSAGE_POSITIONT)
            Declaration->Transformed = TRUE;
    }
    NextSerial += 1;
    Declaration->Serial = NextSerial;
    Args->ShaderHandle = Declaration;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetVertexShaderDecl(
    _In_ HANDLE Device,
    _In_ HANDLE Declaration)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->Declaration = static_cast<RxWarp9Declaration *>(Declaration);
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::DeleteVertexShaderDecl(
    _In_ HANDLE Device,
    _In_ HANDLE Declaration)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Declaration *Object = static_cast<RxWarp9Declaration *>(Declaration);

    if (Object == nullptr)
        return E_INVALIDARG;
    if (This->Declaration == Object)
        This->Declaration = nullptr;
    delete Object;
    return S_OK;
}

static
HRESULT
RxWarp9CreateShader(
    _In_reads_bytes_(Size) const UINT *Code,
    _In_ UINT Size,
    _In_ BOOLEAN Pixel,
    _Out_ HANDLE *Handle)
{
    RxWarp9Shader *Shader;
    HRESULT hr;

    *Handle = nullptr;
    if (Code == nullptr || Size < 2 * sizeof(UINT))
        return E_INVALIDARG;
    Shader = new (std::nothrow) RxWarp9Shader();
    if (Shader == nullptr)
        return E_OUTOFMEMORY;
    hr = Shader->Initialize(Code, Size / sizeof(UINT));
    if (SUCCEEDED(hr) && Shader->Pixel != Pixel)
        hr = E_INVALIDARG;
    if (FAILED(hr))
    {
        delete Shader;
        return hr;
    }
    *Handle = Shader;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::CreateVertexShaderFunc(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATEVERTEXSHADERFUNC *Args,
    _In_reads_bytes_(Args->Size) const UINT *Code)
{
    RxWarpLock Lock;

    UNREFERENCED_PARAMETER(Device);
    return RxWarp9CreateShader(Code, Args->Size, FALSE, &Args->ShaderHandle);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetVertexShaderFunc(
    _In_ HANDLE Device,
    _In_ HANDLE Shader)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->VertexShader = static_cast<RxWarp9Shader *>(Shader);
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::DeleteVertexShaderFunc(
    _In_ HANDLE Device,
    _In_ HANDLE Shader)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Shader *Object = static_cast<RxWarp9Shader *>(Shader);

    if (Object == nullptr)
        return E_INVALIDARG;
    if (This->VertexShader == Object)
        This->VertexShader = nullptr;
    delete Object;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::CreatePixelShader(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATEPIXELSHADER *Args,
    _In_reads_bytes_(Args->CodeSize) const UINT *Code)
{
    RxWarpLock Lock;

    UNREFERENCED_PARAMETER(Device);
    return RxWarp9CreateShader(Code, Args->CodeSize, TRUE, &Args->ShaderHandle);
}

HRESULT
APIENTRY
RxWarp9Ddi::DeletePixelShader(
    _In_ HANDLE Device,
    _In_ HANDLE Shader)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Shader *Object = static_cast<RxWarp9Shader *>(Shader);

    if (Object == nullptr)
        return E_INVALIDARG;
    if (This->PixelShader == Object)
        This->PixelShader = nullptr;
    delete Object;
    return S_OK;
}

/* The WARP format a declaration type is fetched as, and the conversion the shader still owes it */
static
DXGI_FORMAT
RxWarp9ElementFormat(
    _In_ UINT Type,
    _Out_ UINT *Convert,
    _Out_ UINT *Bytes)
{
    *Convert = RxWarp9ConvertNone;
    *Bytes = 4;
    switch (Type)
    {
        case D3DDECLTYPE_FLOAT1:
            return DXGI_FORMAT_R32_FLOAT;
        case D3DDECLTYPE_FLOAT2:
            *Bytes = 8;
            return DXGI_FORMAT_R32G32_FLOAT;
        case D3DDECLTYPE_FLOAT3:
            *Bytes = 12;
            return DXGI_FORMAT_R32G32B32_FLOAT;
        case D3DDECLTYPE_FLOAT4:
            *Bytes = 16;
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case D3DDECLTYPE_D3DCOLOR:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case D3DDECLTYPE_UBYTE4:
            *Convert = RxWarp9ConvertUnsigned;
            return DXGI_FORMAT_R8G8B8A8_UINT;
        case D3DDECLTYPE_SHORT2:
            *Convert = RxWarp9ConvertSigned;
            return DXGI_FORMAT_R16G16_SINT;
        case D3DDECLTYPE_SHORT4:
            *Convert = RxWarp9ConvertSigned;
            *Bytes = 8;
            return DXGI_FORMAT_R16G16B16A16_SINT;
        case D3DDECLTYPE_UBYTE4N:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case D3DDECLTYPE_SHORT2N:
            return DXGI_FORMAT_R16G16_SNORM;
        case D3DDECLTYPE_SHORT4N:
            *Bytes = 8;
            return DXGI_FORMAT_R16G16B16A16_SNORM;
        case D3DDECLTYPE_USHORT2N:
            return DXGI_FORMAT_R16G16_UNORM;
        case D3DDECLTYPE_USHORT4N:
            *Bytes = 8;
            return DXGI_FORMAT_R16G16B16A16_UNORM;
        case D3DDECLTYPE_UDEC3:
            *Convert = RxWarp9ConvertUdec3;
            return DXGI_FORMAT_R10G10B10A2_UINT;
        case D3DDECLTYPE_DEC3N:
            *Convert = RxWarp9ConvertDec3n;
            return DXGI_FORMAT_R10G10B10A2_UINT;
        case D3DDECLTYPE_FLOAT16_2:
            return DXGI_FORMAT_R16G16_FLOAT;
        case D3DDECLTYPE_FLOAT16_4:
            *Bytes = 8;
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            *Bytes = 0;
            return DXGI_FORMAT_UNKNOWN;
    }
}

/* A buffer the device owns, grown as draws need it */
static
RxWarpResource *
RxWarp9ScratchBuffer(
    _In_ RxWarp9Device *Device,
    _In_ UINT Slot,
    _In_ SIZE_T Bytes)
{
    RxWarpResource *&Buffer = Device->Scratch[Slot];
    D3D10DDI_MIPINFO Mip = {};
    D3D11DDIARG_CREATERESOURCE Create = {};
    RxWarpResource *Grown;
    SIZE_T Size;

    if (Buffer != nullptr && Buffer->MemorySize >= Bytes)
        return Buffer;
    if (Bytes > 0x7FFF0000)
        return nullptr;
    Size = (Bytes + 0xFFFF) & ~(SIZE_T)0xFFFF;
    Mip.TexelWidth = (UINT)Size;
    Mip.TexelHeight = 1;
    Mip.TexelDepth = 1;
    Mip.PhysicalWidth = (UINT)Size;
    Mip.PhysicalHeight = 1;
    Mip.PhysicalDepth = 1;
    Create.pMipInfoList = &Mip;
    Create.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
    Create.Usage = D3D10_DDI_USAGE_DEFAULT;
    Create.BindFlags = D3D10_DDI_BIND_VERTEX_BUFFER | D3D10_DDI_BIND_INDEX_BUFFER;
    Create.Format = DXGI_FORMAT_UNKNOWN;
    Create.SampleDesc.Count = 1;
    Create.MipLevels = 1;
    Create.ArraySize = 1;

    Grown = new (std::nothrow) RxWarpResource();
    if (Grown == nullptr)
        return nullptr;
    if (FAILED(Grown->Initialize(&Create)))
    {
        delete Grown;
        return nullptr;
    }
    delete Buffer;
    Buffer = Grown;
    return Buffer;
}

/* Where the indices of a draw come from */
typedef struct _RX_WARP9_INDICES
{
    const BYTE *Base;
    SIZE_T Size;
    UINT Stride;
} RX_WARP9_INDICES;

static
UINT
RxWarp9ReadIndex(
    _In_ const RX_WARP9_INDICES *Source,
    _In_ UINT Position)
{
    SIZE_T Offset = (SIZE_T)Position * Source->Stride;
    UINT Value = 0;

    if (Source->Base == nullptr || Offset + Source->Stride > Source->Size)
        return 0;
    memcpy(&Value, Source->Base + Offset, Source->Stride);
    return Value;
}

static
RxWarpShader *
RxWarp9FindVariant(
    _In_ RxWarp9Shader *Shader,
    _In_reads_bytes_(16) const VOID *Key)
{
    RxWarp9Variant Made;

    memcpy(Made.Key, Key, sizeof(Made.Key));
    for (const RxWarp9Variant &Variant : Shader->Variants)
    {
        if (Variant.Key[0] == Made.Key[0] && Variant.Key[1] == Made.Key[1])
            return Variant.Program;
    }

    /* Failed translations are kept too, so a bad shader is not translated again on every draw */
    if (Shader->Pixel)
        Made.Program = RxWarp9TranslatePixel(Shader, static_cast<const RX_WARP9_PIXEL_KEY *>(Key));
    else
        Made.Program = RxWarp9TranslateVertex(Shader, static_cast<const RX_WARP9_VERTEX_KEY *>(Key));
    Shader->Variants.push_back(Made);
    return Made.Program;
}

static
D3D10_DDI_BLEND
RxWarp9BlendOf(
    _In_ UINT Blend,
    _In_ BOOLEAN Alpha)
{
    UINT Result = (Blend >= D3DBLEND_ZERO && Blend <= D3DBLEND_SRCALPHASAT) ? Blend : D3D10_DDI_BLEND_ONE;

    if (Blend == D3DBLEND_BLENDFACTOR)
        Result = D3D10_DDI_BLEND_BLEND_FACTOR;
    else if (Blend == D3DBLEND_INVBLENDFACTOR)
        Result = D3D10_DDI_BLEND_INVBLEND_FACTOR;
    else if (Blend == D3DBLEND_SRCCOLOR2)
        Result = D3D10_DDI_BLEND_SRC1_COLOR;
    else if (Blend == D3DBLEND_INVSRCCOLOR2)
        Result = D3D10_DDI_BLEND_INV_SRC1_COLOR;
    if (!Alpha)
        return (D3D10_DDI_BLEND)Result;

    /* Alpha factors take the alpha of whatever color they name */
    switch (Result)
    {
        case D3D10_DDI_BLEND_SRC_COLOR:
            return D3D10_DDI_BLEND_SRC_ALPHA;
        case D3D10_DDI_BLEND_INV_SRC_COLOR:
            return D3D10_DDI_BLEND_INV_SRC_ALPHA;
        case D3D10_DDI_BLEND_DEST_COLOR:
            return D3D10_DDI_BLEND_DEST_ALPHA;
        case D3D10_DDI_BLEND_INV_DEST_COLOR:
            return D3D10_DDI_BLEND_INV_DEST_ALPHA;
        case D3D10_DDI_BLEND_SRC1_COLOR:
            return D3D10_DDI_BLEND_SRC1_ALPHA;
        case D3D10_DDI_BLEND_INV_SRC1_COLOR:
            return D3D10_DDI_BLEND_INV_SRC1_ALPHA;
        default:
            return (D3D10_DDI_BLEND)Result;
    }
}

/* Source and destination factors; the both alpha modes set the two together */
static
VOID
RxWarp9BlendPair(
    _In_ UINT Source,
    _In_ UINT Dest,
    _In_ BOOLEAN Alpha,
    _Out_ D3D10_DDI_BLEND *SourceOut,
    _Out_ D3D10_DDI_BLEND *DestOut)
{
    if (Source == D3DBLEND_BOTHSRCALPHA)
    {
        *SourceOut = D3D10_DDI_BLEND_SRC_ALPHA;
        *DestOut = D3D10_DDI_BLEND_INV_SRC_ALPHA;
        return;
    }
    if (Source == D3DBLEND_BOTHINVSRCALPHA)
    {
        *SourceOut = D3D10_DDI_BLEND_INV_SRC_ALPHA;
        *DestOut = D3D10_DDI_BLEND_SRC_ALPHA;
        return;
    }
    *SourceOut = RxWarp9BlendOf(Source, Alpha);
    *DestOut = RxWarp9BlendOf(Dest, Alpha);
}

static
D3D10_DDI_BLEND_OP
RxWarp9BlendOpOf(
    _In_ UINT Operation)
{
    if (Operation >= D3DBLENDOP_ADD && Operation <= D3DBLENDOP_MAX)
        return (D3D10_DDI_BLEND_OP)Operation;
    return D3D10_DDI_BLEND_OP_ADD;
}

static
D3D10_DDI_COMPARISON_FUNC
RxWarp9CompareOf(
    _In_ UINT Function,
    _In_ D3D10_DDI_COMPARISON_FUNC Fallback)
{
    if (Function >= D3DCMP_NEVER && Function <= D3DCMP_ALWAYS)
        return (D3D10_DDI_COMPARISON_FUNC)Function;
    return Fallback;
}

static
D3D10_DDI_STENCIL_OP
RxWarp9StencilOf(
    _In_ UINT Operation)
{
    if (Operation >= D3DSTENCILOP_KEEP && Operation <= D3DSTENCILOP_DECR)
        return (D3D10_DDI_STENCIL_OP)Operation;
    return D3D10_DDI_STENCIL_OP_KEEP;
}

static
D3D10_DDI_TEXTURE_ADDRESS_MODE
RxWarp9AddressOf(
    _In_ UINT Mode)
{
    if (Mode >= D3DTADDRESS_WRAP && Mode <= D3DTADDRESS_MIRRORONCE)
        return (D3D10_DDI_TEXTURE_ADDRESS_MODE)Mode;
    return D3D10_DDI_TEXTURE_ADDRESS_WRAP;
}

static
VOID
RxWarp9DescribeSampler(
    _In_reads_(36) const UINT *State,
    _Out_ D3D10_DDI_SAMPLER_DESC *Desc)
{
    UINT Mag = State[D3DDDITSS_MAGFILTER];
    UINT Min = State[D3DDDITSS_MINFILTER];
    UINT Mip = State[D3DDDITSS_MIPFILTER];
    UINT Filter = 0;

    ZeroMemory(Desc, sizeof(*Desc));
    if (Mag == D3DTEXF_ANISOTROPIC || Min == D3DTEXF_ANISOTROPIC)
    {
        Filter = D3D10_DDI_FILTER_ANISOTROPIC;
    }
    else
    {
        if (Min >= D3DTEXF_LINEAR)
            Filter |= 0x10;
        if (Mag >= D3DTEXF_LINEAR)
            Filter |= 0x04;
        if (Mip >= D3DTEXF_LINEAR)
            Filter |= 0x01;
    }
    Desc->Filter = (D3D10_DDI_FILTER)Filter;
    Desc->AddressU = RxWarp9AddressOf(State[D3DDDITSS_ADDRESSU]);
    Desc->AddressV = RxWarp9AddressOf(State[D3DDDITSS_ADDRESSV]);
    Desc->AddressW = RxWarp9AddressOf(State[D3DDDITSS_ADDRESSW]);
    Desc->MipLODBias = RxWarp9Float(State[D3DDDITSS_MIPMAPLODBIAS]);
    Desc->MaxAnisotropy = State[D3DDDITSS_MAXANISOTROPY];
    if (Desc->MaxAnisotropy < 1)
        Desc->MaxAnisotropy = 1;
    if (Desc->MaxAnisotropy > 16)
        Desc->MaxAnisotropy = 16;
    Desc->ComparisonFunc = D3D10_DDI_COMPARISON_NEVER;
    RxWarp9UnpackColor(State[D3DDDITSS_BORDERCOLOR], Desc->BorderColor);

    /* The largest level used is the most detailed one; without mip filtering it is the only one */
    Desc->MinLOD = (FLOAT)State[D3DDDITSS_MAXMIPLEVEL];
    Desc->MaxLOD = (Mip == D3DTEXF_NONE) ? Desc->MinLOD : FLT_MAX;
}

/* Views are only handed to programs that declared the same kind of texture */
static
BOOLEAN
RxWarp9ViewFits(
    _In_ const RxWarpView *View,
    _In_ UINT Declared)
{
    switch (Declared)
    {
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE:
            return View->Dimension == D3D10DDIRESOURCE_TEXTURECUBE;
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D:
            return View->Dimension == D3D10DDIRESOURCE_TEXTURE3D;
        default:
            return View->Dimension == D3D10DDIRESOURCE_TEXTURE2D;
    }
}

/* Fills a stage's views and samplers from the device slots starting at First */
static
VOID
RxWarp9BindTextures(
    _In_ RxWarp9Device *Device,
    _In_ const RxWarpShader *Program,
    _In_ UINT First,
    _In_ UINT Count,
    _Inout_ RX_WARP_STAGE_BINDINGS *Bindings)
{
    for (UINT Slot = 0; Slot < Count && Slot < 16; Slot++)
    {
        UINT Device9Slot = First + Slot;
        RxWarp9Resource *Texture;
        RxWarpView *View;

        if (!(Program->SamplerMask & (1u << Slot)) || Device9Slot >= RxWarp9SamplerSlots)
            continue;
        RxWarp9DescribeSampler(Device->StageStates[Device9Slot], &Device->Samplers[Device9Slot].State.Desc);
        Bindings->Samplers[Slot] = &Device->Samplers[Device9Slot].State;
        Texture = Device->Textures[Device9Slot];
        if (Texture == nullptr || Texture->Parts.empty() || !Texture->IsTexture())
            continue;
        View = Device->StageStates[Device9Slot][D3DDDITSS_SRGBTEXTURE] ? &Texture->SampledSrgb : &Texture->Sampled;
        if (!RxWarp9ViewFits(View, Program->ResourceDimension[Slot]))
            continue;
        Device->PullSystem(Texture);
        Bindings->Views[Slot] = View;
    }
}

static
DXGI_FORMAT
RxWarp9SrgbTarget(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
            return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        default:
            return Format;
    }
}

/* Render targets and the depth buffer; FALSE when nothing would be written */
static
BOOLEAN
RxWarp9BindTargets(
    _In_ RxWarp9Device *Device,
    _Out_ UINT *Width,
    _Out_ UINT *Height,
    _Out_ UINT *Samples)
{
    RX_WARP_PIPELINE *Pipeline = &Device->Backend.Pipeline;
    const UINT *States = Device->RenderStates;

    *Width = 0;
    *Height = 0;
    *Samples = 1;
    Pipeline->RenderTargetCount = 0;
    for (UINT Index = 0; Index < 8; Index++)
        Pipeline->RenderTargets[Index] = nullptr;
    for (UINT Index = 0; Index < RxWarp9Targets; Index++)
    {
        RX_WARP9_TARGET &Bound = Device->Targets[Index];
        RxWarpView *View = &Device->TargetViews[Index];
        RxWarpResource *Part;
        RX_WARP_SUBRESOURCE *Sub;
        UINT Subresource;

        if (Bound.Resource == nullptr || (Part = Bound.Resource->Locate(Bound.Subresource, &Subresource)) == nullptr)
            continue;
        Sub = Part->Subresource(Subresource);
        View->Resource = Part;
        View->Format = States[D3DRS_SRGBWRITEENABLE] ? RxWarp9SrgbTarget(Part->Format) : Part->Format;
        View->Dimension = D3D10DDIRESOURCE_TEXTURE2D;
        View->MipSlice = Subresource % Part->MipLevels;
        View->MipCount = 1;
        View->FirstSlice = Subresource / Part->MipLevels;
        View->SliceCount = 1;
        Pipeline->RenderTargets[Index] = View;
        Pipeline->RenderTargetCount = Index + 1;
        if (*Width == 0 && Sub != nullptr)
        {
            *Width = Sub->Width;
            *Height = Sub->Height;
            *Samples = Part->SampleCount;
        }
    }

    Pipeline->DepthStencilView = nullptr;
    if (Device->DepthBuffer != nullptr && !Device->DepthBuffer->Parts.empty() &&
        (States[D3DRS_ZENABLE] != D3DZB_FALSE || States[D3DRS_STENCILENABLE]))
    {
        RxWarpResource *Part = Device->DepthBuffer->Parts[0];

        Device->DepthView.Resource = Part;
        Device->DepthView.Format = Part->Format;
        Device->DepthView.Dimension = D3D10DDIRESOURCE_TEXTURE2D;
        Device->DepthView.MipSlice = 0;
        Device->DepthView.MipCount = 1;
        Device->DepthView.FirstSlice = 0;
        Device->DepthView.SliceCount = 1;
        Pipeline->DepthStencilView = &Device->DepthView;
        if (*Width == 0 && Part->Subresource(0) != nullptr)
        {
            *Width = Part->Subresource(0)->Width;
            *Height = Part->Subresource(0)->Height;
            *Samples = Part->SampleCount;
        }
    }
    return Pipeline->RenderTargetCount != 0 || Pipeline->DepthStencilView != nullptr;
}

/* Blend, depth stencil and rasterizer state from the render states */
static
VOID
RxWarp9TranslateStates(
    _In_ RxWarp9Device *Device,
    _In_ BOOLEAN Faces,
    _In_ UINT Samples)
{
    RX_WARP_PIPELINE *Pipeline = &Device->Backend.Pipeline;
    const UINT *States = Device->RenderStates;
    D3D11_1_DDI_BLEND_DESC *Blend = &Device->Blend.Desc;
    D3D10_DDI_DEPTH_STENCIL_DESC *Depth = &Device->DepthState.Desc;
    D3DWDDM2_0DDI_RASTERIZER_DESC *Raster = &Device->Raster.Desc;
    static const UINT WriteStates[RxWarp9Targets] =
    {
        D3DRS_COLORWRITEENABLE, D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3
    };
    BOOLEAN Separate = States[D3DRS_SEPARATEALPHABLENDENABLE] != FALSE;
    FLOAT Bias = RxWarp9Float(States[D3DRS_DEPTHBIAS]);
    FLOAT Units = 16777216.0f;

    ZeroMemory(Blend, sizeof(*Blend));
    Blend->IndependentBlendEnable = TRUE;
    for (UINT Index = 0; Index < RxWarp9Targets; Index++)
    {
        D3D11_1_DDI_RENDER_TARGET_BLEND_DESC *Target = &Blend->RenderTarget[Index];
        UINT Mask = States[WriteStates[Index]] & 0xF;
        RxWarp9Resource *Resource = Device->Targets[Index].Resource;

        Target->BlendEnable = States[D3DRS_ALPHABLENDENABLE] != FALSE;
        RxWarp9BlendPair(States[D3DRS_SRCBLEND], States[D3DRS_DESTBLEND], FALSE, &Target->SrcBlend, &Target->DestBlend);
        Target->BlendOp = RxWarp9BlendOpOf(States[D3DRS_BLENDOP]);
        if (Separate)
        {
            RxWarp9BlendPair(States[D3DRS_SRCBLENDALPHA], States[D3DRS_DESTBLENDALPHA], TRUE, &Target->SrcBlendAlpha,
                             &Target->DestBlendAlpha);
            Target->BlendOpAlpha = RxWarp9BlendOpOf(States[D3DRS_BLENDOPALPHA]);
        }
        else
        {
            RxWarp9BlendPair(States[D3DRS_SRCBLEND], States[D3DRS_DESTBLEND], TRUE, &Target->SrcBlendAlpha, &Target->DestBlendAlpha);
            Target->BlendOpAlpha = Target->BlendOp;
        }

        /* Targets kept with red and blue exchanged get the shader's color exchanged too, and so the mask */
        if (Resource != nullptr && Resource->SwapRedBlue)
            Mask = (Mask & 0xA) | ((Mask & 1) << 2) | ((Mask & 4) >> 2);
        Target->RenderTargetWriteMask = (UINT8)Mask;
    }
    RxWarp9UnpackColor(States[D3DRS_BLENDFACTOR], Pipeline->BlendFactor);
    Pipeline->SampleMask = States[D3DRS_MULTISAMPLEMASK];

    ZeroMemory(Depth, sizeof(*Depth));
    Depth->DepthEnable = Pipeline->DepthStencilView != nullptr && States[D3DRS_ZENABLE] != D3DZB_FALSE;
    Depth->DepthWriteMask = States[D3DRS_ZWRITEENABLE] ? D3D10_DDI_DEPTH_WRITE_MASK_ALL : D3D10_DDI_DEPTH_WRITE_MASK_ZERO;
    Depth->DepthFunc = RxWarp9CompareOf(States[D3DRS_ZFUNC], D3D10_DDI_COMPARISON_LESS_EQUAL);
    Depth->StencilEnable = Pipeline->DepthStencilView != nullptr && States[D3DRS_STENCILENABLE] != FALSE;
    Depth->FrontEnable = TRUE;
    Depth->BackEnable = TRUE;
    Depth->StencilReadMask = (UINT8)States[D3DRS_STENCILMASK];
    Depth->StencilWriteMask = (UINT8)States[D3DRS_STENCILWRITEMASK];
    Depth->FrontFace.StencilFailOp = RxWarp9StencilOf(States[D3DRS_STENCILFAIL]);
    Depth->FrontFace.StencilDepthFailOp = RxWarp9StencilOf(States[D3DRS_STENCILZFAIL]);
    Depth->FrontFace.StencilPassOp = RxWarp9StencilOf(States[D3DRS_STENCILPASS]);
    Depth->FrontFace.StencilFunc = RxWarp9CompareOf(States[D3DRS_STENCILFUNC], D3D10_DDI_COMPARISON_ALWAYS);
    if (States[D3DRS_TWOSIDEDSTENCILMODE])
    {
        Depth->BackFace.StencilFailOp = RxWarp9StencilOf(States[D3DRS_CCW_STENCILFAIL]);
        Depth->BackFace.StencilDepthFailOp = RxWarp9StencilOf(States[D3DRS_CCW_STENCILZFAIL]);
        Depth->BackFace.StencilPassOp = RxWarp9StencilOf(States[D3DRS_CCW_STENCILPASS]);
        Depth->BackFace.StencilFunc = RxWarp9CompareOf(States[D3DRS_CCW_STENCILFUNC], D3D10_DDI_COMPARISON_ALWAYS);
    }
    else
    {
        Depth->BackFace = Depth->FrontFace;
    }
    Pipeline->StencilRef = States[D3DRS_STENCILREF] & 0xFF;

    /* Direct3D 9 depth bias is in depth units; one WARP unit is the format's smallest step */
    if (Pipeline->DepthStencilView != nullptr && Pipeline->DepthStencilView->Format == DXGI_FORMAT_D16_UNORM)
        Units = 65536.0f;
    else if (Pipeline->DepthStencilView != nullptr && Pipeline->DepthStencilView->Format == DXGI_FORMAT_D32_FLOAT)
        Units = 8388608.0f;

    ZeroMemory(Raster, sizeof(*Raster));
    Raster->FillMode = (States[D3DRS_FILLMODE] == D3DFILL_SOLID) ? D3D10_DDI_FILL_SOLID : D3D10_DDI_FILL_WIREFRAME;
    Raster->CullMode = D3D10_DDI_CULL_NONE;
    if (Faces && States[D3DRS_CULLMODE] == D3DCULL_CW)
        Raster->CullMode = D3D10_DDI_CULL_FRONT;
    else if (Faces && States[D3DRS_CULLMODE] == D3DCULL_CCW)
        Raster->CullMode = D3D10_DDI_CULL_BACK;
    Raster->FrontCounterClockwise = FALSE;
    Raster->DepthBias = (INT)(Bias * Units + ((Bias < 0.0f) ? -0.5f : 0.5f));
    Raster->SlopeScaledDepthBias = RxWarp9Float(States[D3DRS_SLOPESCALEDEPTHBIAS]);
    Raster->DepthClipEnable = TRUE;
    Raster->ScissorEnable = States[D3DRS_SCISSORTESTENABLE] != FALSE;
    Raster->MultisampleEnable = States[D3DRS_MULTISAMPLEANTIALIAS] && Samples > 1;
    Raster->AntialiasedLineEnable = States[D3DRS_ANTIALIASEDLINEENABLE] != FALSE;
}

/* The vertex layout, from the declaration; Key gets what each shader input still needs converted */
static
VOID
RxWarp9BuildLayout(
    _In_ RxWarp9Device *Device,
    _In_opt_ const RxWarp9Shader *Shader,
    _Out_ RX_WARP9_VERTEX_KEY *Key,
    _Out_writes_(RxWarp9Streams) UINT *Ends)
{
    const RxWarp9Declaration *Declaration = Device->Declaration;
    std::vector<D3D10DDIARG_INPUT_ELEMENT_DESC> &Elements = Device->Layout.Elements;

    ZeroMemory(Key, sizeof(*Key));
    Elements.clear();
    for (UINT Stream = 0; Stream < RxWarp9Streams; Stream++)
        Ends[Stream] = 0;

    for (UINT Index = 0; Index < (UINT)Declaration->Elements.size(); Index++)
    {
        const D3DDDIVERTEXELEMENT &Element = Declaration->Elements[Index];
        UINT Convert;
        UINT Bytes;

        RxWarp9ElementFormat(Element.Type, &Convert, &Bytes);
        if (Element.Stream < RxWarp9Streams && Element.Offset + Bytes > Ends[Element.Stream])
            Ends[Element.Stream] = Element.Offset + Bytes;
    }

    /* Each element feeds the shader input declared with its semantic, or its position for pretransformed vertices */
    for (UINT Index = 0; Index < (UINT)Declaration->Elements.size(); Index++)
    {
        const D3DDDIVERTEXELEMENT &Element = Declaration->Elements[Index];
        D3D10DDIARG_INPUT_ELEMENT_DESC Desc = {};
        UINT Divider;
        UINT Convert;
        UINT Bytes;
        UINT Register = UINT_MAX;

        if (Element.Stream >= RxWarp9Streams)
            continue;
        if (Shader == nullptr)
        {
            Register = Index;
        }
        else
        {
            for (const RX_WARP9_DECLARED &Input : Shader->Inputs)
            {
                if (Input.Type == D3DSPR_INPUT && Input.Usage == Element.Usage && Input.Index == Element.UsageIndex)
                {
                    Register = Input.Register;
                    break;
                }
            }
        }
        if (Register >= 16)
            continue;
        Desc.Format = RxWarp9ElementFormat(Element.Type, &Convert, &Bytes);
        if (Desc.Format == DXGI_FORMAT_UNKNOWN)
            continue;
        Desc.InputSlot = Element.Stream;
        Desc.AlignedByteOffset = Element.Offset;
        Desc.InputRegister = Register;
        Divider = Device->Streams[Element.Stream].Divider;
        if (Divider & D3DSTREAMSOURCE_INSTANCEDATA)
        {
            Desc.InputSlotClass = D3D10_DDI_INPUT_PER_INSTANCE_DATA;
            Desc.InstanceDataStepRate = (Divider & 0x3FFFFFFF) ? (Divider & 0x3FFFFFFF) : 1;
        }
        Elements.push_back(Desc);
        Key->Convert[Register / 8] |= Convert << ((Register % 8) * 4);
    }

    if (Shader == nullptr)
        return;
    for (const RX_WARP9_DECLARED &Input : Shader->Inputs)
    {
        BOOLEAN Fed = FALSE;

        if (Input.Type != D3DSPR_INPUT || Input.Register >= 16)
            continue;
        for (const D3D10DDIARG_INPUT_ELEMENT_DESC &Desc : Elements)
            Fed = Fed || Desc.InputRegister == Input.Register;
        if (!Fed)
            Key->Convert[Input.Register / 8] |= (UINT)RxWarp9ConvertMissing << ((Input.Register % 8) * 4);
    }
}

/* Float constants with the shader's own definitions on top; ps 1.x reads them clamped */
static
const BYTE *
RxWarp9Constants(
    _In_ RxWarp9Device *Device,
    _In_ const RxWarp9Shader *Shader,
    _In_ UINT Which,
    _In_reads_(Count) const FLOAT (*Floats)[4],
    _In_ UINT Count)
{
    std::vector<BYTE> &Patched = Device->PatchedConstants[Which];
    BOOLEAN Clamp = Shader->Pixel && Shader->Major < 2;
    FLOAT (*Values)[4];

    if (Shader->Floats.empty() && !Clamp)
        return reinterpret_cast<const BYTE *>(Floats);
    Patched.resize((SIZE_T)Count * 16);
    memcpy(Patched.data(), Floats, Patched.size());
    Values = reinterpret_cast<FLOAT (*)[4]>(Patched.data());
    for (const RX_WARP9_DEFINE &Define : Shader->Floats)
    {
        if (Define.Register < Count)
            memcpy(Values[Define.Register], Define.Value, sizeof(Values[0]));
    }
    if (Clamp)
    {
        for (UINT Register = 0; Register < Count; Register++)
        {
            for (UINT Component = 0; Component < 4; Component++)
            {
                FLOAT Value = Values[Register][Component];

                Values[Register][Component] = (Value < -1.0f) ? -1.0f : (Value > 1.0f) ? 1.0f : Value;
            }
        }
    }
    return Patched.data();
}

static
VOID
RxWarp9SetBuffer(
    _Inout_ RX_WARP_STAGE_BINDINGS *Bindings,
    _In_ UINT Slot,
    _In_ const VOID *Data,
    _In_ UINT Count)
{
    Bindings->ConstantBuffer[Slot] = static_cast<const BYTE *>(Data);
    Bindings->ConstantCount[Slot] = Count;
}

/* The driver constants both stages read from their fourth buffer */
static
VOID
RxWarp9FillExtras(
    _In_ RxWarp9Device *Device,
    _In_ UINT Width,
    _In_ UINT Height)
{
    const UINT *States = Device->RenderStates;
    FLOAT (*Vs)[4] = Device->VsExtra;
    FLOAT (*Ps)[4] = Device->PsExtra;
    FLOAT ViewWidth = (FLOAT)(Device->Viewport.Width ? Device->Viewport.Width : Width);
    FLOAT ViewHeight = (FLOAT)(Device->Viewport.Height ? Device->Viewport.Height : Height);
    FLOAT ViewX = (FLOAT)Device->Viewport.X;
    FLOAT ViewY = (FLOAT)Device->Viewport.Y;
    FLOAT FogStart = RxWarp9Float(States[D3DRS_FOGSTART]);
    FLOAT FogEnd = RxWarp9Float(States[D3DRS_FOGEND]);

    if (ViewWidth < 1.0f)
        ViewWidth = 1.0f;
    if (ViewHeight < 1.0f)
        ViewHeight = 1.0f;

    Vs[RxWarp9VsHalfPixel][0] = 1.0f / ViewWidth;
    Vs[RxWarp9VsHalfPixel][1] = -1.0f / ViewHeight;
    Vs[RxWarp9VsHalfPixel][2] = 0.0f;
    Vs[RxWarp9VsHalfPixel][3] = 0.0f;
    Vs[RxWarp9VsTransformed][0] = 2.0f / ViewWidth;
    Vs[RxWarp9VsTransformed][1] = -2.0f / ViewHeight;
    Vs[RxWarp9VsTransformed][2] = (0.5f - ViewX) * 2.0f / ViewWidth - 1.0f;
    Vs[RxWarp9VsTransformed][3] = 1.0f - (0.5f - ViewY) * 2.0f / ViewHeight;
    Vs[RxWarp9VsPoint][0] = RxWarp9Float(States[D3DRS_POINTSIZE]);
    Vs[RxWarp9VsPoint][1] = RxWarp9Float(States[D3DRS_POINTSIZE_MIN]);
    Vs[RxWarp9VsPoint][2] = RxWarp9Float(States[D3DRS_POINTSIZE_MAX]);
    Vs[RxWarp9VsPoint][3] = 0.0f;
    memcpy(Vs[RxWarp9VsClipPlane], Device->ClipPlanes, sizeof(Device->ClipPlanes));
    Vs[RxWarp9VsViewport][0] = ViewWidth;
    Vs[RxWarp9VsViewport][1] = ViewHeight;
    Vs[RxWarp9VsViewport][2] = 1.0f / ViewWidth;
    Vs[RxWarp9VsViewport][3] = 1.0f / ViewHeight;

    RxWarp9UnpackColor(States[D3DRS_FOGCOLOR], Ps[RxWarp9PsFogColor]);
    Ps[RxWarp9PsFog][0] = FogStart;
    Ps[RxWarp9PsFog][1] = FogEnd;
    Ps[RxWarp9PsFog][2] = RxWarp9Float(States[D3DRS_FOGDENSITY]);
    Ps[RxWarp9PsFog][3] = (FogEnd != FogStart) ? 1.0f / (FogEnd - FogStart) : 0.0f;
    Ps[RxWarp9PsAlphaRef][0] = (FLOAT)(States[D3DRS_ALPHAREF] & 0xFF);
    for (UINT Stage = 0; Stage < 8; Stage++)
    {
        const UINT *Stages = Device->StageStates[Stage];

        Ps[RxWarp9PsBumpMatrix + Stage][0] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVMAT00]);
        Ps[RxWarp9PsBumpMatrix + Stage][1] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVMAT01]);
        Ps[RxWarp9PsBumpMatrix + Stage][2] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVMAT10]);
        Ps[RxWarp9PsBumpMatrix + Stage][3] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVMAT11]);
        Ps[RxWarp9PsBumpLuminance + Stage][0] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVLSCALE]);
        Ps[RxWarp9PsBumpLuminance + Stage][1] = RxWarp9Float(Stages[D3DDDITSS_BUMPENVLOFFSET]);
    }
    RxWarp9UnpackColor(States[D3DRS_TEXTUREFACTOR], Ps[RxWarp9PsTextureFactor]);
}

/* What the pixel shader variant depends on in the current state */
static
VOID
RxWarp9PixelKey(
    _In_ RxWarp9Device *Device,
    _In_ const RxWarp9Shader *Shader,
    _Out_ RX_WARP9_PIXEL_KEY *Key)
{
    const UINT *States = Device->RenderStates;

    ZeroMemory(Key, sizeof(*Key));
    if (States[D3DRS_FOGENABLE] && Shader->Major < 3)
    {
        UINT Table = States[D3DRS_FOGTABLEMODE];

        if (Table >= D3DFOG_EXP && Table <= D3DFOG_LINEAR)
        {
            Key->FogMode = (UINT8)(Table + 1);

            /* A perspective projection reports its w range; fog is then measured in w */
            Key->FogFromW = (Device->WNear != 0.0f || Device->WFar != 1.0f) ? 1 : 0;
        }
        else
        {
            Key->FogMode = 1;
        }
    }
    if (States[D3DRS_ALPHATESTENABLE])
        Key->AlphaFunc = (UINT8)States[D3DRS_ALPHAFUNC];
    Key->Flat = (States[D3DRS_SHADEMODE] == D3DSHADE_FLAT) ? 1 : 0;
    for (UINT Index = 0; Index < RxWarp9Targets; Index++)
    {
        RxWarp9Resource *Resource = Device->Targets[Index].Resource;

        if (Resource != nullptr && Resource->SwapRedBlue)
            Key->SwapTargets |= (UINT8)(1u << Index);
    }
    if (Shader->Major != 1)
        return;
    for (UINT Stage = 0; Stage < 8; Stage++)
    {
        RxWarp9Resource *Texture = Device->Textures[Stage];
        UINT Transform = Device->StageStates[Stage][D3DDDITSS_TEXTURETRANSFORMFLAGS];

        if (Texture != nullptr && Texture->Flags.CubeMap)
            Key->StageTypes |= 1u << (Stage * 2);
        else if (Texture != nullptr && Texture->Flags.Volume)
            Key->StageTypes |= 2u << (Stage * 2);
        if (Shader->Minor < 4 && (Transform & D3DTTFF_PROJECTED))
        {
            Key->Projected |= (UINT8)(1u << Stage);
            if ((Transform & 0xFF) == D3DTTFF_COUNT3)
                Key->ProjectZ |= (UINT8)(1u << Stage);
        }
    }
}

/* Vertices a primitive count spans, and the WARP topology; fans become lists */
static
BOOLEAN
RxWarp9Topology(
    _In_ D3DPRIMITIVETYPE Type,
    _In_ UINT Primitives,
    _Out_ UINT *Vertices,
    _Out_ D3D10_DDI_PRIMITIVE_TOPOLOGY *Topology)
{
    switch (Type)
    {
        case D3DPT_POINTLIST:
            *Vertices = Primitives;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_POINTLIST;
            return TRUE;
        case D3DPT_LINELIST:
            *Vertices = Primitives * 2;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST;
            return TRUE;
        case D3DPT_LINESTRIP:
            *Vertices = Primitives + 1;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP;
            return TRUE;
        case D3DPT_TRIANGLELIST:
            *Vertices = Primitives * 3;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            return TRUE;
        case D3DPT_TRIANGLESTRIP:
            *Vertices = Primitives + 2;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
            return TRUE;
        case D3DPT_TRIANGLEFAN:
            *Vertices = Primitives + 2;
            *Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            return TRUE;
        default:
            return FALSE;
    }
}

HRESULT
RxWarp9Device::Draw(
    _In_ D3DPRIMITIVETYPE Type,
    _In_ UINT PrimitiveCount,
    _In_ UINT StartVertex,
    _In_ BOOLEAN Indexed,
    _In_ UINT StartIndex,
    _In_ INT BaseVertex,
    _In_ UINT MinIndex,
    _In_ UINT VertexRange)
{
    RX_WARP_PIPELINE *Pipeline = &Backend.Pipeline;
    D3D10_DDI_PRIMITIVE_TOPOLOGY Topology;
    RX_WARP9_VERTEX_KEY VertexKey;
    RX_WARP9_PIXEL_KEY PixelKey;
    RX_WARP9_INDICES Indices = {};
    RxWarp9Shader *Pixel;
    RxWarpShader *VertexProgram;
    RxWarpShader *PixelProgram;
    RxWarpShader *GeometryProgram = nullptr;
    UINT Ends[RxWarp9Streams];
    UINT Vertices;
    UINT Count;
    UINT Start;
    UINT Instances = 1;
    UINT Width;
    UINT Height;
    UINT Samples;
    UINT Last = 0;
    BOOLEAN Transformed;
    BOOLEAN Fan = (Type == D3DPT_TRIANGLEFAN);

    UNREFERENCED_PARAMETER(MinIndex);
    UNREFERENCED_PARAMETER(VertexRange);
    if (PrimitiveCount == 0 || Declaration == nullptr)
        return S_OK;
    if (!RxWarp9Topology(Type, PrimitiveCount, &Vertices, &Topology))
        return E_INVALIDARG;
    if (!RxWarp9BindTargets(this, &Width, &Height, &Samples))
        return S_OK;

    /* Programs: pretransformed vertices bypass the vertex shader, as the runtime expects */
    Transformed = Declaration->Transformed;
    RxWarp9BuildLayout(this, Transformed ? nullptr : VertexShader, &VertexKey, Ends);
    if (Transformed)
    {
        if (Declaration->Passthrough == nullptr)
            Declaration->Passthrough = RxWarp9BuildPassthrough(Declaration);
        VertexProgram = Declaration->Passthrough;
    }
    else
    {
        if (VertexShader == nullptr)
            return S_OK;
        if (RenderStates[D3DRS_CLIPPING])
            VertexKey.ClipPlanes = (UINT8)RenderStates[D3DRS_CLIPPLANEENABLE];
        VertexProgram = RxWarp9FindVariant(VertexShader, &VertexKey);
    }
    Pixel = PixelShader;
    if (Pixel == nullptr)
    {
        if (DefaultPixel == nullptr)
        {
            const UINT *Code;
            UINT Length;

            Code = RxWarp9DefaultPixelCode(&Length);
            DefaultPixel = new (std::nothrow) RxWarp9Shader();
            if (DefaultPixel != nullptr && FAILED(DefaultPixel->Initialize(Code, Length)))
            {
                delete DefaultPixel;
                DefaultPixel = nullptr;
            }
        }
        Pixel = DefaultPixel;
    }
    if (VertexProgram == nullptr || Pixel == nullptr)
        return S_OK;
    RxWarp9PixelKey(this, Pixel, &PixelKey);
    PixelProgram = RxWarp9FindVariant(Pixel, &PixelKey);
    if (PixelProgram == nullptr)
        return S_OK;

    /* Points bigger than a pixel, and sprites, grow into squares in a geometry shader */
    if (Type == D3DPT_POINTLIST)
    {
        BOOLEAN Sprite = RenderStates[D3DRS_POINTSPRITEENABLE] != FALSE;
        BOOLEAN ShaderSize = FALSE;
        FLOAT Size = RxWarp9Float(RenderStates[D3DRS_POINTSIZE]);
        UINT Which;

        if (!Transformed)
        {
            ShaderSize = VertexShader->WritesPointSize;
        }
        else
        {
            for (const D3DDDIVERTEXELEMENT &Element : Declaration->Elements)
                ShaderSize = ShaderSize || Element.Usage == D3DDECLUSAGE_PSIZE;
        }
        Which = (Sprite ? 2 : 0) | (ShaderSize ? 1 : 0);

        if (Sprite || ShaderSize || Size != 1.0f)
        {
            if (PointShaders[Which] == nullptr)
                PointShaders[Which] = RxWarp9BuildPointExpander(Sprite, ShaderSize);
            GeometryProgram = PointShaders[Which];
        }
    }

    RxWarp9TranslateStates(this, Type >= D3DPT_TRIANGLELIST, Samples);
    RxWarp9FillExtras(this, Width, Height);

    /* Indices: bound buffers are read in place; application memory and fans go through scratch */
    if (Indexed)
    {
        if (IndexMemory != nullptr)
        {
            Indices.Base = IndexMemory + (SIZE_T)StartIndex * IndexStride;
            Indices.Size = (SIZE_T)Vertices * IndexStride;
        }
        else if (IndexBuffer != nullptr && !IndexBuffer->Parts.empty() && IndexBuffer->Parts[0]->Memory != nullptr)
        {
            RxWarpResource *Part = IndexBuffer->Parts[0];
            SIZE_T Skip = (SIZE_T)StartIndex * IndexStride;

            Indices.Base = (Skip < Part->MemorySize) ? Part->Memory + Skip : nullptr;
            Indices.Size = (Skip < Part->MemorySize) ? Part->MemorySize - Skip : 0;
        }
        else
        {
            return S_OK;
        }
        Indices.Stride = IndexStride;
        if (Streams[0].Divider & D3DSTREAMSOURCE_INDEXEDDATA)
            Instances = (Streams[0].Divider & 0x3FFFFFFF) ? (Streams[0].Divider & 0x3FFFFFFF) : 1;
        for (UINT Position = 0; Position < Vertices; Position++)
        {
            UINT Value = RxWarp9ReadIndex(&Indices, Position);

            Last = (Value > Last) ? Value : Last;
        }
        Last = ((INT)Last + BaseVertex > 0) ? (UINT)((INT)Last + BaseVertex) : 0;
    }
    else
    {
        Last = StartVertex + Vertices - 1;
    }

    Count = Fan ? PrimitiveCount * 3 : Vertices;
    Start = Indexed ? StartIndex : StartVertex;
    Pipeline->IndexBuffer = nullptr;
    Pipeline->IndexFormat = (IndexStride == 4) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
    Pipeline->IndexOffset = 0;
    Pipeline->NoStripCut = TRUE;
    if (Fan || (Indexed && IndexMemory != nullptr))
    {
        RxWarpResource *List = RxWarp9ScratchBuffer(this, RxWarp9IndexScratch, (SIZE_T)Count * sizeof(UINT));
        UINT *Out;

        if (List == nullptr)
            return E_OUTOFMEMORY;
        Out = reinterpret_cast<UINT *>(List->Memory);
        for (UINT Position = 0; Position < Count; Position++)
        {
            UINT From = Position;

            /* Triangle n of a fan is vertices n + 1, n + 2 and 0, which keeps its winding and its first vertex */
            if (Fan)
            {
                UINT Corner = Position % 3;

                From = (Corner == 2) ? 0 : Position / 3 + 1 + Corner;
            }
            Out[Position] = Indexed ? RxWarp9ReadIndex(&Indices, From) : StartVertex + From;
        }
        Pipeline->IndexBuffer = List;
        Pipeline->IndexFormat = DXGI_FORMAT_R32_UINT;
        Start = 0;
        if (!Indexed)
        {
            Indexed = TRUE;
            BaseVertex = 0;
        }
    }
    else if (Indexed)
    {
        Pipeline->IndexBuffer = IndexBuffer->Parts[0];
        Pipeline->IndexOffset = 0;
    }

    /* Streams: application memory is copied up to the last vertex the draw reads */
    for (UINT Stream = 0; Stream < RxWarp9Streams; Stream++)
    {
        RX_WARP9_STREAM &From = Streams[Stream];
        RX_WARP_BUFFER_BINDING &To = Pipeline->VertexBuffers[Stream];

        To.Resource = nullptr;
        To.Stride = From.Stride;
        To.Offset = From.Offset;
        if (From.Memory != nullptr && Ends[Stream] != 0)
        {
            UINT Reach = (From.Divider & D3DSTREAMSOURCE_INSTANCEDATA) ? Instances - 1 : Last;
            SIZE_T Bytes = (SIZE_T)Reach * From.Stride + Ends[Stream];
            RxWarpResource *Copy = RxWarp9ScratchBuffer(this, Stream, Bytes);

            if (Copy == nullptr)
                return E_OUTOFMEMORY;
            memcpy(Copy->Memory, From.Memory + From.Offset, Bytes);
            To.Resource = Copy;
            To.Offset = 0;
        }
        else if (From.Buffer != nullptr && !From.Buffer->Parts.empty())
        {
            To.Resource = From.Buffer->Parts[0];
        }
    }

    /* Programs and what they read */
    for (RX_WARP_STAGE_BINDINGS &Stage : Bindings)
        ZeroMemory(&Stage, sizeof(Stage));
    Pipeline->Topology = Topology;
    Pipeline->Stages[RxWarpStageVertex].Shader = VertexProgram;
    Pipeline->Stages[RxWarpStagePixel].Shader = PixelProgram;
    Pipeline->Stages[RxWarpStageGeometry].Shader = GeometryProgram;
    Pipeline->Stages[RxWarpStageHull].Shader = nullptr;
    Pipeline->Stages[RxWarpStageDomain].Shader = nullptr;
    if (!Transformed)
    {
        RxWarp9SetBuffer(&Bindings[0], 0, RxWarp9Constants(this, VertexShader, 0, VsFloats, RxWarp9VertexFloats), RxWarp9VertexFloats);
        RxWarp9SetBuffer(&Bindings[0], 1, VsIntegers, RxWarp9Integers);
        RxWarp9SetBuffer(&Bindings[0], 2, VsBooleans, RxWarp9Booleans);
        RxWarp9BindTextures(this, VertexProgram, RxWarp9VertexSamplerFirst, RxWarp9VertexSamplers, &Bindings[0]);
    }
    RxWarp9SetBuffer(&Bindings[0], 3, VsExtra, RxWarp9VsExtraCount);
    RxWarp9SetBuffer(&Bindings[2], 3, VsExtra, RxWarp9VsExtraCount);
    RxWarp9SetBuffer(&Bindings[1], 0, RxWarp9Constants(this, Pixel, 1, PsFloats, RxWarp9PixelFloats), RxWarp9PixelFloats);
    RxWarp9SetBuffer(&Bindings[1], 1, PsIntegers, RxWarp9Integers);
    RxWarp9SetBuffer(&Bindings[1], 2, PsBooleans, RxWarp9Booleans);
    RxWarp9SetBuffer(&Bindings[1], 3, PsExtra, RxWarp9PsExtraCount);
    RxWarp9BindTextures(this, PixelProgram, 0, RxWarp9PixelSamplers, &Bindings[1]);

    /* Viewport and scissor; pretransformed depth is already final */
    Pipeline->Viewports[0].TopLeftX = (FLOAT)Viewport.X;
    Pipeline->Viewports[0].TopLeftY = (FLOAT)Viewport.Y;
    Pipeline->Viewports[0].Width = (FLOAT)(Viewport.Width ? Viewport.Width : Width);
    Pipeline->Viewports[0].Height = (FLOAT)(Viewport.Height ? Viewport.Height : Height);
    Pipeline->Viewports[0].MinDepth = Transformed ? 0.0f : DepthRange.MinZ;
    Pipeline->Viewports[0].MaxDepth = Transformed ? 1.0f : DepthRange.MaxZ;
    Pipeline->ViewportCount = 1;
    Pipeline->Scissors[0] = Scissor;
    Pipeline->ScissorCount = 1;

    RxWarpRunDraw(&Backend, Count, Start, Indexed, BaseVertex, Instances, 0);

    for (UINT Index = 0; Index < RxWarp9Targets; Index++)
        PushSystem(Targets[Index].Resource);
    StateDirty = FALSE;
    return S_OK;
}

/* Application memory set for one draw is let go of once it is drawn */
static
VOID
RxWarp9ForgetMemory(
    _In_ RxWarp9Device *Device)
{
    for (RX_WARP9_STREAM &Stream : Device->Streams)
        Stream.Memory = nullptr;
    Device->IndexMemory = nullptr;
}

HRESULT
APIENTRY
RxWarp9Ddi::DrawPrimitive(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DRAWPRIMITIVE *Args,
    _In_opt_ const UINT *Flags)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    HRESULT hr;

    UNREFERENCED_PARAMETER(Flags);
    hr = This->Draw(Args->PrimitiveType, Args->PrimitiveCount, Args->VStart, FALSE, 0, 0, 0, 0);
    RxWarp9ForgetMemory(This);
    return hr;
}

/* The first vertex is a byte offset into stream zero */
HRESULT
APIENTRY
RxWarp9Ddi::DrawPrimitive2(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DRAWPRIMITIVE2 *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    UINT Saved = This->Streams[0].Offset;
    HRESULT hr;

    This->Streams[0].Offset += Args->FirstVertexOffset;
    hr = This->Draw(Args->PrimitiveType, Args->PrimitiveCount, 0, FALSE, 0, 0, 0, 0);
    This->Streams[0].Offset = Saved;
    RxWarp9ForgetMemory(This);
    return hr;
}

HRESULT
APIENTRY
RxWarp9Ddi::DrawIndexedPrimitive(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DRAWINDEXEDPRIMITIVE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    HRESULT hr;

    hr = This->Draw(Args->PrimitiveType, Args->PrimitiveCount, 0, TRUE, Args->StartIndex, Args->BaseVertexIndex, Args->MinIndex,
                    Args->NumVertices);
    RxWarp9ForgetMemory(This);
    return hr;
}

/* Indices may come inline; the base vertex is a byte offset into stream zero */
HRESULT
APIENTRY
RxWarp9Ddi::DrawIndexedPrimitive2(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DRAWINDEXEDPRIMITIVE2 *Args,
    _In_ UINT IndexSize,
    _In_opt_ const VOID *IndexData,
    _In_opt_ const UINT *Flags)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RX_WARP9_STREAM *Stream = &This->Streams[0];
    UINT SavedOffset = Stream->Offset;
    const BYTE *SavedMemory = This->IndexMemory;
    UINT SavedStride = This->IndexStride;
    INT Base = 0;
    UINT Start = 0;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Flags);
    if (IndexData != nullptr)
    {
        This->IndexMemory = static_cast<const BYTE *>(IndexData) + Args->StartIndexOffset;
        This->IndexStride = (IndexSize == 4) ? 4 : 2;
    }
    else
    {
        Start = Args->StartIndexOffset / This->IndexStride;
    }

    /* A whole number of vertices is a base vertex; anything else moves the stream */
    if (Stream->Stride != 0 && Args->BaseVertexOffset % (INT)Stream->Stride == 0)
    {
        Base = Args->BaseVertexOffset / (INT)Stream->Stride;
    }
    else if (Args->BaseVertexOffset >= 0 || (UINT)(-Args->BaseVertexOffset) <= Stream->Offset)
    {
        Stream->Offset = (UINT)((INT)Stream->Offset + Args->BaseVertexOffset);
    }
    else
    {
        This->IndexMemory = SavedMemory;
        This->IndexStride = SavedStride;
        return E_INVALIDARG;
    }

    hr = This->Draw(Args->PrimitiveType, Args->PrimitiveCount, 0, TRUE, Start, Base, Args->MinIndex, Args->NumVertices);
    Stream->Offset = SavedOffset;
    This->IndexStride = SavedStride;
    RxWarp9ForgetMemory(This);
    return hr;
}
