/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The Direct3D 9 device: its function table, state setters and queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"

/* Entry points WARP has nothing behind: patches, video, content protection and the like */
template <typename... Arguments>
static
HRESULT
APIENTRY
RxWarp9NotImplemented(
    _In_ HANDLE Device,
    _In_ Arguments...)
{
    UNREFERENCED_PARAMETER(Device);
    return E_NOTIMPL;
}

/* Entry points the runtime may call that need no work here: fixed function lighting reaches us as shaders */
template <typename... Arguments>
static
HRESULT
APIENTRY
RxWarp9Ignored(
    _In_ HANDLE Device,
    _In_ Arguments...)
{
    UNREFERENCED_PARAMETER(Device);
    return S_OK;
}

static
RxWarp9Device *
RxWarp9DeviceFrom(
    _In_ HANDLE Device)
{
    return static_cast<RxWarp9Device *>(Device);
}

/* Stage numbers to sampler slots: pixel stages, the displacement map, then the vertex stages */
static
UINT
RxWarp9SamplerSlot(
    _In_ UINT Stage)
{
    if (Stage < RxWarp9PixelSamplers)
        return Stage;
    if (Stage == D3DDMAPSAMPLER)
        return RxWarp9PixelSamplers;
    if (Stage >= D3DVERTEXTEXTURESAMPLER0 && Stage <= D3DVERTEXTEXTURESAMPLER3)
        return RxWarp9VertexSamplerFirst + (Stage - D3DVERTEXTEXTURESAMPLER0);
    return UINT_MAX;
}

HRESULT
RxWarp9Device::Initialize(
    _In_ RxWarp9Adapter *Owner,
    _In_ const D3DDDIARG_CREATEDEVICE *Args)
{
    Adapter = Owner;
    RuntimeDevice = Args->hDevice;
    Callbacks = Args->pCallbacks;
    DriverVersion = Owner->DriverVersion;
    if (Callbacks == nullptr)
        return E_INVALIDARG;

    Backend.Adapter = &Owner->Core;
    Backend.KernelCallbacks = Callbacks;
    Backend.RuntimeDevice.handle = Args->hDevice;
    Backend.Interface = Args->Interface;
    Backend.Version = Args->Version;
    Backend.Bound[RxWarpStageVertex] = &Bindings[0];
    Backend.Bound[RxWarpStagePixel] = &Bindings[1];
    Backend.Bound[RxWarpStageGeometry] = &Bindings[2];
    Backend.Pipeline.Layout = &Layout;
    Backend.Pipeline.Blend = &Blend;
    Backend.Pipeline.DepthStencil = &DepthState;
    Backend.Pipeline.Rasterizer = &Raster;
    Backend.Pipeline.SampleMask = 0xFFFFFFFF;
    Backend.Pipeline.ViewportCount = 1;
    Backend.Pipeline.ScissorCount = 1;
    SetDefaults();
    return S_OK;
}

/* Render state defaults, as pairs of state and value */
static const UINT RxWarp9DefaultRenderStates[][2] =
{
    { D3DRS_ZENABLE, D3DZB_FALSE },
    { D3DRS_FILLMODE, D3DFILL_SOLID },
    { D3DRS_SHADEMODE, D3DSHADE_GOURAUD },
    { D3DRS_ZWRITEENABLE, TRUE },
    { D3DRS_ALPHATESTENABLE, FALSE },
    { D3DRS_LASTPIXEL, TRUE },
    { D3DRS_SRCBLEND, D3DBLEND_ONE },
    { D3DRS_DESTBLEND, D3DBLEND_ZERO },
    { D3DRS_CULLMODE, D3DCULL_CCW },
    { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
    { D3DRS_ALPHAREF, 0 },
    { D3DRS_ALPHAFUNC, D3DCMP_ALWAYS },
    { D3DRS_DITHERENABLE, FALSE },
    { D3DRS_ALPHABLENDENABLE, FALSE },
    { D3DRS_FOGENABLE, FALSE },
    { D3DRS_SPECULARENABLE, FALSE },
    { D3DRS_FOGCOLOR, 0 },
    { D3DRS_FOGTABLEMODE, D3DFOG_NONE },
    { D3DRS_FOGSTART, 0x00000000 },
    { D3DRS_FOGEND, 0x3F800000 },
    { D3DRS_FOGDENSITY, 0x3F800000 },
    { D3DRS_RANGEFOGENABLE, FALSE },
    { D3DRS_STENCILENABLE, FALSE },
    { D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP },
    { D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP },
    { D3DRS_STENCILPASS, D3DSTENCILOP_KEEP },
    { D3DRS_STENCILFUNC, D3DCMP_ALWAYS },
    { D3DRS_STENCILREF, 0 },
    { D3DRS_STENCILMASK, 0xFFFFFFFF },
    { D3DRS_STENCILWRITEMASK, 0xFFFFFFFF },
    { D3DRS_TEXTUREFACTOR, 0xFFFFFFFF },
    { D3DRS_WRAP0, 0 },
    { D3DRS_WRAP1, 0 },
    { D3DRS_WRAP2, 0 },
    { D3DRS_WRAP3, 0 },
    { D3DRS_WRAP4, 0 },
    { D3DRS_WRAP5, 0 },
    { D3DRS_WRAP6, 0 },
    { D3DRS_WRAP7, 0 },
    { D3DRS_CLIPPING, TRUE },
    { D3DRS_LIGHTING, TRUE },
    { D3DRS_AMBIENT, 0 },
    { D3DRS_FOGVERTEXMODE, D3DFOG_NONE },
    { D3DRS_COLORVERTEX, TRUE },
    { D3DRS_LOCALVIEWER, TRUE },
    { D3DRS_NORMALIZENORMALS, FALSE },
    { D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1 },
    { D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2 },
    { D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL },
    { D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL },
    { D3DRS_VERTEXBLEND, D3DVBF_DISABLE },
    { D3DRS_CLIPPLANEENABLE, 0 },
    { D3DRS_POINTSIZE, 0x3F800000 },
    { D3DRS_POINTSIZE_MIN, 0x3F800000 },
    { D3DRS_POINTSPRITEENABLE, FALSE },
    { D3DRS_POINTSCALEENABLE, FALSE },
    { D3DRS_POINTSCALE_A, 0x3F800000 },
    { D3DRS_POINTSCALE_B, 0x00000000 },
    { D3DRS_POINTSCALE_C, 0x00000000 },
    { D3DRS_MULTISAMPLEANTIALIAS, TRUE },
    { D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF },
    { D3DRS_PATCHEDGESTYLE, D3DPATCHEDGE_DISCRETE },
    { D3DRS_DEBUGMONITORTOKEN, D3DDMT_ENABLE },
    { D3DRS_POINTSIZE_MAX, 0x46000000 },
    { D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE },
    { D3DRS_COLORWRITEENABLE, 0x0000000F },
    { D3DRS_TWEENFACTOR, 0x00000000 },
    { D3DRS_BLENDOP, D3DBLENDOP_ADD },
    { D3DRS_POSITIONDEGREE, D3DDEGREE_CUBIC },
    { D3DRS_NORMALDEGREE, D3DDEGREE_LINEAR },
    { D3DRS_SCISSORTESTENABLE, FALSE },
    { D3DRS_SLOPESCALEDEPTHBIAS, 0x00000000 },
    { D3DRS_ANTIALIASEDLINEENABLE, FALSE },
    { D3DRS_MINTESSELLATIONLEVEL, 0x3F800000 },
    { D3DRS_MAXTESSELLATIONLEVEL, 0x3F800000 },
    { D3DRS_ADAPTIVETESS_X, 0x00000000 },
    { D3DRS_ADAPTIVETESS_Y, 0x00000000 },
    { D3DRS_ADAPTIVETESS_Z, 0x3F800000 },
    { D3DRS_ADAPTIVETESS_W, 0x00000000 },
    { D3DRS_ENABLEADAPTIVETESSELLATION, FALSE },
    { D3DRS_TWOSIDEDSTENCILMODE, FALSE },
    { D3DRS_CCW_STENCILFAIL, D3DSTENCILOP_KEEP },
    { D3DRS_CCW_STENCILZFAIL, D3DSTENCILOP_KEEP },
    { D3DRS_CCW_STENCILPASS, D3DSTENCILOP_KEEP },
    { D3DRS_CCW_STENCILFUNC, D3DCMP_ALWAYS },
    { D3DRS_COLORWRITEENABLE1, 0x0000000F },
    { D3DRS_COLORWRITEENABLE2, 0x0000000F },
    { D3DRS_COLORWRITEENABLE3, 0x0000000F },
    { D3DRS_BLENDFACTOR, 0xFFFFFFFF },
    { D3DRS_SRGBWRITEENABLE, 0 },
    { D3DRS_DEPTHBIAS, 0x00000000 },
    { D3DRS_WRAP8, 0 },
    { D3DRS_WRAP9, 0 },
    { D3DRS_WRAP10, 0 },
    { D3DRS_WRAP11, 0 },
    { D3DRS_WRAP12, 0 },
    { D3DRS_WRAP13, 0 },
    { D3DRS_WRAP14, 0 },
    { D3DRS_WRAP15, 0 },
    { D3DRS_SEPARATEALPHABLENDENABLE, FALSE },
    { D3DRS_SRCBLENDALPHA, D3DBLEND_ONE },
    { D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO },
    { D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD },
};

VOID
RxWarp9Device::SetDefaults(VOID)
{
    for (UINT Index = 0; Index < _countof(RxWarp9DefaultRenderStates); Index++)
        RenderStates[RxWarp9DefaultRenderStates[Index][0]] = RxWarp9DefaultRenderStates[Index][1];

    for (UINT Stage = 0; Stage < 8; Stage++)
    {
        UINT *State = StageStates[Stage];

        State[D3DDDITSS_COLOROP] = (Stage == 0) ? D3DTOP_MODULATE : D3DTOP_DISABLE;
        State[D3DDDITSS_COLORARG1] = D3DTA_TEXTURE;
        State[D3DDDITSS_COLORARG2] = D3DTA_CURRENT;
        State[D3DDDITSS_ALPHAOP] = (Stage == 0) ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
        State[D3DDDITSS_ALPHAARG1] = D3DTA_TEXTURE;
        State[D3DDDITSS_ALPHAARG2] = D3DTA_CURRENT;
        State[D3DDDITSS_TEXCOORDINDEX] = Stage;
        State[D3DDDITSS_COLORARG0] = D3DTA_CURRENT;
        State[D3DDDITSS_ALPHAARG0] = D3DTA_CURRENT;
        State[D3DDDITSS_RESULTARG] = D3DTA_CURRENT;
    }
    for (UINT Slot = 0; Slot < RxWarp9SamplerSlots; Slot++)
    {
        UINT *State = StageStates[Slot];

        State[D3DDDITSS_ADDRESSU] = D3DTADDRESS_WRAP;
        State[D3DDDITSS_ADDRESSV] = D3DTADDRESS_WRAP;
        State[D3DDDITSS_ADDRESSW] = D3DTADDRESS_WRAP;
        State[D3DDDITSS_BORDERCOLOR] = 0;
        State[D3DDDITSS_MAGFILTER] = D3DTEXF_POINT;
        State[D3DDDITSS_MINFILTER] = D3DTEXF_POINT;
        State[D3DDDITSS_MIPFILTER] = D3DTEXF_NONE;
        State[D3DDDITSS_MIPMAPLODBIAS] = 0;
        State[D3DDDITSS_MAXMIPLEVEL] = 0;
        State[D3DDDITSS_MAXANISOTROPY] = 1;
        State[D3DDDITSS_SRGBTEXTURE] = 0;
        State[D3DDDITSS_ELEMENTINDEX] = 0;
        State[D3DDDITSS_DMAPOFFSET] = 0;
    }
    DepthRange.MinZ = 0.0f;
    DepthRange.MaxZ = 1.0f;
    WNear = 0.0f;
    WFar = 1.0f;
    StateDirty = TRUE;
}

VOID
RxWarp9Device::ForgetResource(
    _In_ RxWarp9Resource *Resource)
{
    for (RxWarp9Resource *&Texture : Textures)
    {
        if (Texture == Resource)
            Texture = nullptr;
    }
    for (RX_WARP9_STREAM &Stream : Streams)
    {
        if (Stream.Buffer == Resource)
            Stream.Buffer = nullptr;
    }
    for (RX_WARP9_TARGET &Target : Targets)
    {
        if (Target.Resource == Resource)
            Target.Resource = nullptr;
    }
    if (IndexBuffer == Resource)
        IndexBuffer = nullptr;
    if (DepthBuffer == Resource)
        DepthBuffer = nullptr;
}

VOID
RxWarp9Device::FillFunctions(
    _Out_ D3DDDI_DEVICEFUNCS *Funcs)
{
    memset(Funcs, 0, sizeof(*Funcs));

    Funcs->pfnSetRenderState = RxWarp9Ddi::SetRenderState;
    Funcs->pfnUpdateWInfo = RxWarp9Ddi::UpdateWInfo;
    Funcs->pfnValidateDevice = RxWarp9Ddi::ValidateDevice;
    Funcs->pfnSetTextureStageState = RxWarp9Ddi::SetTextureStageState;
    Funcs->pfnSetTexture = RxWarp9Ddi::SetTexture;
    Funcs->pfnSetPixelShader = RxWarp9Ddi::SetPixelShader;
    Funcs->pfnSetPixelShaderConst = RxWarp9Ddi::SetPixelShaderConst;
    Funcs->pfnSetStreamSourceUm = RxWarp9Ddi::SetStreamSourceUm;
    Funcs->pfnSetIndices = RxWarp9Ddi::SetIndices;
    Funcs->pfnSetIndicesUm = RxWarp9Ddi::SetIndicesUm;
    Funcs->pfnDrawPrimitive = RxWarp9Ddi::DrawPrimitive;
    Funcs->pfnDrawIndexedPrimitive = RxWarp9Ddi::DrawIndexedPrimitive;
    Funcs->pfnDrawRectPatch = RxWarp9NotImplemented;
    Funcs->pfnDrawTriPatch = RxWarp9NotImplemented;
    Funcs->pfnDrawPrimitive2 = RxWarp9Ddi::DrawPrimitive2;
    Funcs->pfnDrawIndexedPrimitive2 = RxWarp9Ddi::DrawIndexedPrimitive2;
    Funcs->pfnVolBlt = RxWarp9Ddi::VolBlt;
    Funcs->pfnBufBlt = RxWarp9Ddi::BufBlt;
    Funcs->pfnTexBlt = RxWarp9Ddi::TexBlt;
    Funcs->pfnStateSet = RxWarp9Ignored;
    Funcs->pfnSetPriority = RxWarp9Ddi::SetPriority;
    Funcs->pfnClear = RxWarp9Ddi::Clear;
    Funcs->pfnUpdatePalette = RxWarp9Ddi::UpdatePalette;
    Funcs->pfnSetPalette = RxWarp9Ddi::SetPalette;
    Funcs->pfnSetVertexShaderConst = RxWarp9Ddi::SetVertexShaderConst;
    Funcs->pfnMultiplyTransform = RxWarp9Ignored;
    Funcs->pfnSetTransform = RxWarp9Ignored;
    Funcs->pfnSetViewport = RxWarp9Ddi::SetViewport;
    Funcs->pfnSetZRange = RxWarp9Ddi::SetZRange;
    Funcs->pfnSetMaterial = RxWarp9Ignored;
    Funcs->pfnSetLight = RxWarp9Ignored;
    Funcs->pfnCreateLight = RxWarp9Ignored;
    Funcs->pfnDestroyLight = RxWarp9Ignored;
    Funcs->pfnSetClipPlane = RxWarp9Ddi::SetClipPlane;
    Funcs->pfnGetInfo = RxWarp9NotImplemented;
    Funcs->pfnLock = RxWarp9Ddi::Lock;
    Funcs->pfnUnlock = RxWarp9Ddi::Unlock;
    Funcs->pfnCreateResource = RxWarp9Ddi::CreateResource;
    Funcs->pfnDestroyResource = RxWarp9Ddi::DestroyResource;
    Funcs->pfnSetDisplayMode = RxWarp9Ddi::SetDisplayMode;
    Funcs->pfnPresent = RxWarp9Ddi::Present;
    Funcs->pfnFlush = RxWarp9Ddi::Flush;
    Funcs->pfnCreateVertexShaderFunc = RxWarp9Ddi::CreateVertexShaderFunc;
    Funcs->pfnDeleteVertexShaderFunc = RxWarp9Ddi::DeleteVertexShaderFunc;
    Funcs->pfnSetVertexShaderFunc = RxWarp9Ddi::SetVertexShaderFunc;
    Funcs->pfnCreateVertexShaderDecl = RxWarp9Ddi::CreateVertexShaderDecl;
    Funcs->pfnDeleteVertexShaderDecl = RxWarp9Ddi::DeleteVertexShaderDecl;
    Funcs->pfnSetVertexShaderDecl = RxWarp9Ddi::SetVertexShaderDecl;
    Funcs->pfnSetVertexShaderConstI = RxWarp9Ddi::SetVertexShaderConstI;
    Funcs->pfnSetVertexShaderConstB = RxWarp9Ddi::SetVertexShaderConstB;
    Funcs->pfnSetScissorRect = RxWarp9Ddi::SetScissorRect;
    Funcs->pfnSetStreamSource = RxWarp9Ddi::SetStreamSource;
    Funcs->pfnSetStreamSourceFreq = RxWarp9Ddi::SetStreamSourceFreq;
    Funcs->pfnSetConvolutionKernelMono = RxWarp9NotImplemented;
    Funcs->pfnComposeRects = RxWarp9NotImplemented;
    Funcs->pfnBlt = RxWarp9Ddi::Blt;
    Funcs->pfnColorFill = RxWarp9Ddi::ColorFill;
    Funcs->pfnDepthFill = RxWarp9Ddi::DepthFill;
    Funcs->pfnCreateQuery = RxWarp9Ddi::CreateQuery;
    Funcs->pfnDestroyQuery = RxWarp9Ddi::DestroyQuery;
    Funcs->pfnIssueQuery = RxWarp9Ddi::IssueQuery;
    Funcs->pfnGetQueryData = RxWarp9Ddi::GetQueryData;
    Funcs->pfnSetRenderTarget = RxWarp9Ddi::SetRenderTarget;
    Funcs->pfnSetDepthStencil = RxWarp9Ddi::SetDepthStencil;
    Funcs->pfnGenerateMipSubLevels = RxWarp9Ddi::GenerateMipSubLevels;
    Funcs->pfnSetPixelShaderConstI = RxWarp9Ddi::SetPixelShaderConstI;
    Funcs->pfnSetPixelShaderConstB = RxWarp9Ddi::SetPixelShaderConstB;
    Funcs->pfnCreatePixelShader = RxWarp9Ddi::CreatePixelShader;
    Funcs->pfnDeletePixelShader = RxWarp9Ddi::DeletePixelShader;
    Funcs->pfnCreateVideoProcessDevice = RxWarp9NotImplemented;
    Funcs->pfnDestroyVideoProcessDevice = RxWarp9NotImplemented;
    Funcs->pfnVideoProcessBeginFrame = RxWarp9NotImplemented;
    Funcs->pfnVideoProcessEndFrame = RxWarp9NotImplemented;
    Funcs->pfnSetVideoProcessRenderTarget = RxWarp9NotImplemented;
    Funcs->pfnVideoProcessBlt = RxWarp9NotImplemented;
    Funcs->pfnDestroyDevice = RxWarp9Ddi::DestroyDevice;
    Funcs->pfnQueryResourceResidency = RxWarp9Ddi::QueryResourceResidency;
    Funcs->pfnOpenResource = RxWarp9Ddi::OpenResource;
    Funcs->pfnCreateVideoProcessor = RxWarp9NotImplemented;
    Funcs->pfnSetVideoProcessBltState = RxWarp9NotImplemented;
    Funcs->pfnGetVideoProcessBltStatePrivate = RxWarp9NotImplemented;
    Funcs->pfnSetVideoProcessStreamState = RxWarp9NotImplemented;
    Funcs->pfnGetVideoProcessStreamStatePrivate = RxWarp9NotImplemented;
    Funcs->pfnVideoProcessBltHD = RxWarp9NotImplemented;
    Funcs->pfnDestroyVideoProcessor = RxWarp9NotImplemented;
    Funcs->pfnResolveSharedResource = RxWarp9NotImplemented;

    if (DriverVersion >= RxWarp9VersionWin7 && Adapter->Display)
    {
        Funcs->pfnCreateAuthenticatedChannel = RxWarp9NotImplemented;
        Funcs->pfnAuthenticatedChannelKeyExchange = RxWarp9NotImplemented;
        Funcs->pfnQueryAuthenticatedChannel = RxWarp9NotImplemented;
        Funcs->pfnConfigureAuthenticatedChannel = RxWarp9NotImplemented;
        Funcs->pfnDestroyAuthenticatedChannel = RxWarp9NotImplemented;
        Funcs->pfnCreateCryptoSession = RxWarp9NotImplemented;
        Funcs->pfnCryptoSessionKeyExchange = RxWarp9NotImplemented;
        Funcs->pfnDestroyCryptoSession = RxWarp9NotImplemented;
    }
    if (DriverVersion >= RxWarp9VersionWin8)
    {
        Funcs->pfnVolBlt1 = RxWarp9Ddi::VolBlt1;
        Funcs->pfnBufBlt1 = RxWarp9Ddi::BufBlt1;
        Funcs->pfnTexBlt1 = RxWarp9Ddi::TexBlt1;
        Funcs->pfnCreateResource2 = RxWarp9Ddi::CreateResource2;
        Funcs->pfnDiscard = RxWarp9Ddi::Discard;
        Funcs->pfnOfferResources = RxWarp9Ddi::OfferResources;
        Funcs->pfnReclaimResources = RxWarp9Ddi::ReclaimResources;
        Funcs->pfnCheckDirectFlipSupport = RxWarp9Ddi::CheckDirectFlipSupport;
    }

    /* From WDDM 1.3 the older copy and create forms go away; a display adapter also moves to the newer flush and present */
    if (DriverVersion >= RxWarp9VersionWddm13)
    {
        Funcs->pfnVolBlt = nullptr;
        Funcs->pfnBufBlt = nullptr;
        Funcs->pfnTexBlt = nullptr;
        Funcs->pfnCreateResource = nullptr;
        if (Adapter->Display)
        {
            Funcs->pfnFlush1 = RxWarp9Ddi::Flush1;
            Funcs->pfnUpdateSubresourceUP = RxWarp9Ddi::UpdateSubresourceUP;
            Funcs->pfnPresent1 = RxWarp9Ddi::Present1;
            Funcs->pfnCheckCounterInfo = RxWarp9Ddi::CheckCounterInfo;
            Funcs->pfnCheckCounter = RxWarp9Ddi::CheckCounter;
            Funcs->pfnSetMarker = RxWarp9Ddi::SetMarker;
            Funcs->pfnSetMarkerMode = RxWarp9Ddi::SetMarkerMode;
            Funcs->pfnFlush = nullptr;
            Funcs->pfnPresent = nullptr;
        }
    }
    if (DriverVersion >= RxWarp9VersionWddm20)
        Funcs->pfnTrimResidencySet = RxWarp9Ddi::TrimResidencySet;
    if (DriverVersion >= RxWarp9VersionSyncToken)
    {
        Funcs->pfnAcquireResource = RxWarp9Ddi::AcquireResource;
        Funcs->pfnReleaseResource = RxWarp9Ddi::ReleaseResource;
    }
}

HRESULT
APIENTRY
RxWarp9Ddi::SetRenderState(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_RENDERSTATE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    if ((UINT)Args->State < _countof(This->RenderStates))
    {
        This->RenderStates[Args->State] = Args->Value;
        This->StateDirty = TRUE;
    }
    return S_OK;
}

/* The w range of the projection, which w based fog is measured against */
HRESULT
APIENTRY
RxWarp9Ddi::UpdateWInfo(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_WINFO *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->WNear = Args->WNear;
    This->WFar = Args->WFar;
    return S_OK;
}

/* Any state combination renders in one pass */
HRESULT
APIENTRY
RxWarp9Ddi::ValidateDevice(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_VALIDATETEXTURESTAGESTATE *Args)
{
    UNREFERENCED_PARAMETER(Device);
    Args->NumPasses = 1;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetTextureStageState(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_TEXTURESTAGESTATE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    UINT Slot = RxWarp9SamplerSlot(Args->Stage);

    if (Slot >= RxWarp9SamplerSlots || (UINT)Args->State >= _countof(This->StageStates[0]))
        return S_OK;
    This->StageStates[Slot][Args->State] = Args->Value;
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetTexture(
    _In_ HANDLE Device,
    _In_ UINT Stage,
    _In_ HANDLE Texture)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    UINT Slot = RxWarp9SamplerSlot(Stage);

    if (Slot >= RxWarp9SamplerSlots)
        return E_INVALIDARG;
    This->Textures[Slot] = static_cast<RxWarp9Resource *>(Texture);
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPixelShader(
    _In_ HANDLE Device,
    _In_ HANDLE Shader)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->PixelShader = static_cast<RxWarp9Shader *>(Shader);
    This->StateDirty = TRUE;
    return S_OK;
}

/* Copies constants into a register file, clipped to its size */
template <typename Element>
static
HRESULT
RxWarp9StoreConstants(
    _Inout_updates_(Size) Element (*File)[4],
    _In_ UINT Size,
    _In_ UINT Register,
    _In_ UINT Count,
    _In_reads_(Count * 4) const VOID *Values)
{
    if (Values == nullptr || Register >= Size)
        return E_INVALIDARG;
    if (Count > Size - Register)
        Count = Size - Register;
    memcpy(File[Register], Values, (SIZE_T)Count * sizeof(File[0]));
    return S_OK;
}

/* Booleans arrive one per register; shaders read them from the x of a four component register */
static
HRESULT
RxWarp9StoreBooleans(
    _Inout_updates_(RxWarp9Booleans) UINT (*File)[4],
    _In_ UINT Register,
    _In_ UINT Count,
    _In_reads_(Count) const BOOL *Values)
{
    if (Values == nullptr || Register >= RxWarp9Booleans)
        return E_INVALIDARG;
    if (Count > RxWarp9Booleans - Register)
        Count = RxWarp9Booleans - Register;
    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT Value = Values[Index] ? 0xFFFFFFFF : 0;

        File[Register + Index][0] = Value;
        File[Register + Index][1] = Value;
        File[Register + Index][2] = Value;
        File[Register + Index][3] = Value;
    }
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPixelShaderConst(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETPIXELSHADERCONST *Args,
    _In_ const FLOAT *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreConstants(This->PsFloats, RxWarp9PixelFloats, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPixelShaderConstI(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETPIXELSHADERCONSTI *Args,
    _In_ const INT *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreConstants(This->PsIntegers, RxWarp9Integers, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPixelShaderConstB(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETPIXELSHADERCONSTB *Args,
    _In_ const BOOL *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreBooleans(This->PsBooleans, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetVertexShaderConst(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETVERTEXSHADERCONST *Args,
    _In_ const VOID *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreConstants(This->VsFloats, RxWarp9VertexFloats, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetVertexShaderConstI(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETVERTEXSHADERCONSTI *Args,
    _In_ const INT *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreConstants(This->VsIntegers, RxWarp9Integers, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetVertexShaderConstB(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETVERTEXSHADERCONSTB *Args,
    _In_ const BOOL *Values)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    return RxWarp9StoreBooleans(This->VsBooleans, Args->Register, Args->Count, Values);
}

HRESULT
APIENTRY
RxWarp9Ddi::SetStreamSource(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETSTREAMSOURCE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RX_WARP9_STREAM *Stream;

    if (Args->Stream >= RxWarp9Streams)
        return E_INVALIDARG;
    Stream = &This->Streams[Args->Stream];
    Stream->Buffer = static_cast<RxWarp9Resource *>(Args->hVertexBuffer);
    Stream->Memory = nullptr;
    Stream->Offset = Args->Offset;
    Stream->Stride = Args->Stride;
    return S_OK;
}

/* Application memory for the next draw; the draw copies what it reads and lets go of the pointer */
HRESULT
APIENTRY
RxWarp9Ddi::SetStreamSourceUm(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETSTREAMSOURCEUM *Args,
    _In_ const VOID *Memory)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RX_WARP9_STREAM *Stream;

    if (Args->Stream >= RxWarp9Streams)
        return E_INVALIDARG;
    Stream = &This->Streams[Args->Stream];
    Stream->Buffer = nullptr;
    Stream->Memory = static_cast<const BYTE *>(Memory);
    Stream->Offset = 0;
    Stream->Stride = Args->Stride;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetStreamSourceFreq(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETSTREAMSOURCEFREQ *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    if (Args->Stream >= RxWarp9Streams)
        return E_INVALIDARG;
    This->Streams[Args->Stream].Divider = Args->Divider;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetIndices(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETINDICES *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->IndexBuffer = static_cast<RxWarp9Resource *>(Args->hIndexBuffer);
    This->IndexMemory = nullptr;
    This->IndexStride = (Args->Stride == 4) ? 4 : 2;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetIndicesUm(
    _In_ HANDLE Device,
    _In_ UINT Stride,
    _In_ const VOID *Memory)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->IndexMemory = static_cast<const BYTE *>(Memory);
    This->IndexStride = (Stride == 4) ? 4 : 2;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetViewport(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_VIEWPORTINFO *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->Viewport = *Args;
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetZRange(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_ZRANGE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->DepthRange = *Args;
    This->StateDirty = TRUE;
    return S_OK;
}

/* Planes arrive in clip space, ready for the vertex shader epilogue */
HRESULT
APIENTRY
RxWarp9Ddi::SetClipPlane(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETCLIPPLANE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    if (Args->Index >= RxWarp9ClipPlanes)
        return E_INVALIDARG;
    memcpy(This->ClipPlanes[Args->Index], Args->Plane, sizeof(This->ClipPlanes[0]));
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetScissorRect(
    _In_ HANDLE Device,
    _In_ const RECT *Rect)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->Scissor = *Rect;
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetRenderTarget(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETRENDERTARGET *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    if (Args->RenderTargetIndex >= RxWarp9Targets)
        return E_INVALIDARG;
    This->Targets[Args->RenderTargetIndex].Resource = static_cast<RxWarp9Resource *>(Args->hRenderTarget);
    This->Targets[Args->RenderTargetIndex].Subresource = Args->SubResourceIndex;
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetDepthStencil(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETDEPTHSTENCIL *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);

    This->DepthBuffer = static_cast<RxWarp9Resource *>(Args->hZBuffer);
    This->StateDirty = TRUE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::CreateQuery(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATEQUERY *Args)
{
    RxWarp9Query *Query;

    UNREFERENCED_PARAMETER(Device);
    switch (Args->QueryType)
    {
        case D3DDDIQUERYTYPE_EVENT:
        case D3DDDIQUERYTYPE_OCCLUSION:
        case D3DDDIQUERYTYPE_TIMESTAMP:
        case D3DDDIQUERYTYPE_TIMESTAMPDISJOINT:
        case D3DDDIQUERYTYPE_TIMESTAMPFREQ:
            break;
        default:
            return E_INVALIDARG;
    }
    Query = new (std::nothrow) RxWarp9Query();
    if (Query == nullptr)
        return E_OUTOFMEMORY;
    Query->Type = Args->QueryType;
    Args->hQuery = Query;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::DestroyQuery(
    _In_ HANDLE Device,
    _In_ const HANDLE Query)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Query *Object = static_cast<RxWarp9Query *>(Query);

    if (Object == nullptr)
        return E_INVALIDARG;
    if (This->Occlusion == Object)
        This->Occlusion = nullptr;
    delete Object;
    return S_OK;
}

/* Draws finish inside the call, so an ended query already holds its answer */
HRESULT
APIENTRY
RxWarp9Ddi::IssueQuery(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_ISSUEQUERY *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Query *Query = static_cast<RxWarp9Query *>(Args->hQuery);
    UINT64 Samples = This->Backend.Counters[RxWarpCountSamplesPassed];
    LARGE_INTEGER Now;

    if (Query == nullptr)
        return E_INVALIDARG;
    if (Args->Flags.Begin || (Args->Flags.End && !Query->Issued))
    {
        Query->Start = Samples;
        Query->Issued = TRUE;
        if (Query->Type == D3DDDIQUERYTYPE_OCCLUSION)
            This->Occlusion = Query;
    }
    if (!Args->Flags.End)
        return S_OK;
    switch (Query->Type)
    {
        case D3DDDIQUERYTYPE_OCCLUSION:
            Query->Result = Samples - Query->Start;
            if (This->Occlusion == Query)
                This->Occlusion = nullptr;
            break;
        case D3DDDIQUERYTYPE_TIMESTAMP:
            QueryPerformanceCounter(&Now);
            Query->Result = (UINT64)Now.QuadPart;
            break;
        case D3DDDIQUERYTYPE_TIMESTAMPFREQ:
            QueryPerformanceFrequency(&Now);
            Query->Result = (UINT64)Now.QuadPart;
            break;
        default:
            break;
    }
    Query->Issued = FALSE;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::GetQueryData(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_GETQUERYDATA *Args)
{
    RxWarpLock Lock;
    RxWarp9Query *Query = static_cast<RxWarp9Query *>(Args->hQuery);

    UNREFERENCED_PARAMETER(Device);
    if (Query == nullptr)
        return E_INVALIDARG;
    if (Args->pData == nullptr)
        return S_OK;
    switch (Query->Type)
    {
        case D3DDDIQUERYTYPE_EVENT:
            *static_cast<BOOL *>(Args->pData) = TRUE;
            break;
        case D3DDDIQUERYTYPE_OCCLUSION:
            *static_cast<UINT *>(Args->pData) = (UINT)Query->Result;
            break;
        case D3DDDIQUERYTYPE_TIMESTAMPDISJOINT:
            *static_cast<BOOL *>(Args->pData) = FALSE;
            break;
        default:
            *static_cast<UINT64 *>(Args->pData) = Query->Result;
            break;
    }
    return S_OK;
}

VOID
APIENTRY
RxWarp9Ddi::CheckCounterInfo(
    _In_ HANDLE Device,
    _Out_ D3DDDIARG_COUNTER_INFO *Info)
{
    UNREFERENCED_PARAMETER(Device);
    Info->LastDeviceDependentCounter = (D3DDDIQUERYTYPE)0;
    Info->NumSimultaneousCounters = 0;
}

/* No device dependent counters exist, so every one asked about is out of range */
HRESULT
APIENTRY
RxWarp9Ddi::CheckCounter(
    _In_ HANDLE Device,
    _In_ D3DDDIQUERYTYPE Query,
    _Out_ D3DDDI_COUNTER_TYPE *Type,
    _Out_ UINT *ActiveCounters,
    _Out_writes_opt_(*NameLength) LPSTR Name,
    _Inout_opt_ UINT *NameLength,
    _Out_writes_opt_(*UnitsLength) LPSTR Units,
    _Inout_opt_ UINT *UnitsLength,
    _Out_writes_opt_(*DescriptionLength) LPSTR Description,
    _Inout_opt_ UINT *DescriptionLength)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Query);
    UNREFERENCED_PARAMETER(Type);
    UNREFERENCED_PARAMETER(ActiveCounters);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(NameLength);
    UNREFERENCED_PARAMETER(Units);
    UNREFERENCED_PARAMETER(UnitsLength);
    UNREFERENCED_PARAMETER(Description);
    UNREFERENCED_PARAMETER(DescriptionLength);
    return E_INVALIDARG;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetMarker(
    _In_ HANDLE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return E_NOTIMPL;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetMarkerMode(
    _In_ HANDLE Device,
    _In_ D3DDDI_MARKERTYPE Type,
    _In_ UINT Flags)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Type);
    UNREFERENCED_PARAMETER(Flags);
    return E_NOTIMPL;
}
