/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The Direct3D 9 driver interface: adapter, device and the objects it creates
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "adapter.hpp"
#include "device.hpp"
#include <vector>

/* Sixteen pixel samplers, the displacement map sampler and four vertex samplers */
static constexpr UINT RxWarp9SamplerSlots = 21;
static constexpr UINT RxWarp9PixelSamplers = 16;
static constexpr UINT RxWarp9VertexSamplerFirst = 17;
static constexpr UINT RxWarp9VertexSamplers = 4;
static constexpr UINT RxWarp9Streams = 16;
static constexpr UINT RxWarp9Targets = 4;
static constexpr UINT RxWarp9ClipPlanes = 8;

/* Float, integer and boolean constant counts the device keeps per stage */
static constexpr UINT RxWarp9VertexFloats = 256;
static constexpr UINT RxWarp9PixelFloats = 224;
static constexpr UINT RxWarp9Integers = 16;
static constexpr UINT RxWarp9Booleans = 16;

/* Driver constants each stage reads from its fourth constant buffer */
static constexpr UINT RxWarp9VsHalfPixel = 0;
static constexpr UINT RxWarp9VsTransformed = 1;
static constexpr UINT RxWarp9VsPoint = 2;
static constexpr UINT RxWarp9VsClipPlane = 3;
static constexpr UINT RxWarp9VsViewport = 11;
static constexpr UINT RxWarp9VsExtraCount = 12;

static constexpr UINT RxWarp9PsFogColor = 0;
static constexpr UINT RxWarp9PsFog = 1;
static constexpr UINT RxWarp9PsAlphaRef = 2;
static constexpr UINT RxWarp9PsBumpMatrix = 3;
static constexpr UINT RxWarp9PsBumpLuminance = 11;
static constexpr UINT RxWarp9PsTextureFactor = 19;
static constexpr UINT RxWarp9PsExtraCount = 20;

/* Interface versions the adapter reports and gates its entry points on */
static constexpr UINT RxWarp9NewestDriverVersion = 0x11000;
static constexpr UINT RxWarp9DefaultDriverVersion = 0x6003;
static constexpr UINT RxWarp9VersionWin7 = 0x2003;
static constexpr UINT RxWarp9VersionWin8 = 0x3004;
static constexpr UINT RxWarp9VersionWddm13 = 0x4002;
static constexpr UINT RxWarp9VersionWddm20 = 0x5002;
static constexpr UINT RxWarp9VersionSyncToken = 0x6000;

class RxWarp9Device;

class RxWarp9Adapter
{
public:
    static
    HRESULT
    Open(
        _Inout_ D3DDDIARG_OPENADAPTER *Args);

    RxWarpAdapter Core;         /* the shape the shared device code reads its runtime adapter from */
    UINT Interface = 0;
    UINT Version = 0;
    UINT DriverVersion = 0;
    BOOLEAN Display = FALSE;    /* the kernel adapter scans out */

private:
    static
    HRESULT
    APIENTRY
    GetCaps(
        _In_ HANDLE Adapter,
        _In_ const D3DDDIARG_GETCAPS *Args);

    static
    HRESULT
    APIENTRY
    CreateDevice(
        _In_ HANDLE Adapter,
        _Inout_ D3DDDIARG_CREATEDEVICE *Args);

    static
    HRESULT
    APIENTRY
    CloseAdapter(
        _In_ HANDLE Adapter);
};

/* Where a Direct3D 9 format lives in WARP: the DXGI layout and how sampling sees it */
typedef struct _RX_WARP9_FORMAT
{
    D3DDDIFORMAT Format;
    DXGI_FORMAT Dxgi;
    UINT16 Mapping;
    BOOLEAN SwapRedBlue;        /* stored with red and blue the other way round from Dxgi */
} RX_WARP9_FORMAT;

const RX_WARP9_FORMAT *
RxWarp9LookupFormat(
    _In_ D3DDDIFORMAT Format);

/* Encodes a view mapping: each argument picks a channel 0 to 3, or 4 for zero and 5 for one */
inline
UINT16
RxWarp9Mapping(
    _In_ UINT Red,
    _In_ UINT Green,
    _In_ UINT Blue,
    _In_ UINT Alpha)
{
    return (UINT16)(0x1000 | Red | (Green << 3) | (Blue << 6) | (Alpha << 9));
}

class RxWarp9Resource
{
public:
    ~RxWarp9Resource();

    BOOLEAN
    IsTexture() const
    {
        return Flags.Texture || Flags.CubeMap || Flags.Volume;
    }

    BOOLEAN
    IsBuffer() const
    {
        return Dimension == D3D10DDIRESOURCE_BUFFER;
    }

    /* The part holding a Direct3D 9 subresource and its index inside that part */
    RxWarpResource *
    Locate(
        _In_ UINT Index,
        _Out_ UINT *Subresource);

    D3DDDIFORMAT Format = D3DDDIFMT_UNKNOWN;
    DXGI_FORMAT Dxgi = DXGI_FORMAT_UNKNOWN;
    UINT16 Mapping = 0x1688;
    BOOLEAN SwapRedBlue = FALSE;
    D3DDDI_POOL Pool = D3DDDIPOOL_VIDEOMEMORY;
    D3DDDI_RESOURCEFLAGS Flags = {};
    D3D10DDIRESOURCE_TYPE Dimension = D3D10DDIRESOURCE_TEXTURE2D;
    UINT Width = 0;
    UINT Height = 0;
    UINT Depth = 1;
    UINT Levels = 1;
    UINT Faces = 1;
    UINT SampleCount = 1;
    HANDLE RuntimeResource = nullptr;
    std::vector<RxWarpResource *> Parts;
    std::vector<D3DDDI_SURFACEINFO> System;     /* runtime owned storage of system memory surfaces */
    RxWarpView Sampled;                         /* every level and face, for shaders */
    RxWarpView SampledSrgb;
    D3DKMT_HANDLE OpenedAllocation = 0;         /* an allocation opened from another process, presented into */
    UINT Priority = 0;
};

/* The kernel allocation a present reads for one subresource; zero when there is none */
D3DKMT_HANDLE
RxWarp9PresentAllocation(
    _In_ class RxWarp9Device *Device,
    _In_ RxWarp9Resource *Resource,
    _In_ UINT Subresource);

/* One vertex element, and what the vertex shader prologue still has to do to it */
typedef enum _RX_WARP9_CONVERT
{
    RxWarp9ConvertNone,
    RxWarp9ConvertMissing,      /* no element feeds the input: it reads (0, 0, 0, 1) */
    RxWarp9ConvertUnsigned,     /* fetched as integers, turned into floats */
    RxWarp9ConvertSigned,
    RxWarp9ConvertUdec3,        /* unsigned 10:10:10, w forced to one */
    RxWarp9ConvertDec3n         /* signed normalized 10:10:10, w forced to one */
} RX_WARP9_CONVERT;

class RxWarp9Declaration
{
public:
    ~RxWarp9Declaration();

    std::vector<D3DDDIVERTEXELEMENT> Elements;
    BOOLEAN Transformed = FALSE;    /* holds a POSITIONT element */
    UINT Serial = 0;
    RxWarpShader *Passthrough = nullptr;    /* the vertex shader for pretransformed vertices */
};

/* What the translator learned about a Direct3D 9 program */
typedef struct _RX_WARP9_DECLARED
{
    UINT8 Type;             /* D3DSPR_* register file */
    UINT8 Register;
    UINT8 Mask;
    UINT8 Usage;            /* D3DDECLUSAGE_*, for vertex inputs and 3.0 inputs and outputs */
    UINT8 Index;
    UINT8 Centroid;
} RX_WARP9_DECLARED;

typedef struct _RX_WARP9_DEFINE
{
    UINT Register;
    UINT Value[4];
} RX_WARP9_DEFINE;

class RxWarp9Variant
{
public:
    UINT64 Key[2] = {};
    RxWarpShader *Program = nullptr;
};

class RxWarp9Shader
{
public:
    ~RxWarp9Shader();

    HRESULT
    Initialize(
        _In_reads_(Count) const UINT *Code,
        _In_ UINT Count);

    std::vector<UINT> Tokens;
    BOOLEAN Pixel = FALSE;
    UINT Major = 0;
    UINT Minor = 0;
    std::vector<RX_WARP9_DECLARED> Inputs;
    std::vector<RX_WARP9_DECLARED> Outputs;     /* vs 3.0 */
    UINT SamplerType[16] = {};                  /* D3DSAMPLER_TEXTURE_TYPE of each declared sampler */
    UINT16 SamplerMask = 0;
    std::vector<RX_WARP9_DEFINE> Floats;
    std::vector<RX_WARP9_DEFINE> Integers;
    std::vector<RX_WARP9_DEFINE> Booleans;
    BOOLEAN WritesDepth = FALSE;
    BOOLEAN WritesPointSize = FALSE;
    BOOLEAN WritesFog = FALSE;
    BOOLEAN UsesFace = FALSE;
    BOOLEAN UsesPosition = FALSE;
    UINT8 TargetMask = 0;                       /* color outputs it writes */
    UINT TextureStages = 0;                     /* ps 1.x: the stages its texture instructions read */
    std::vector<RxWarp9Variant> Variants;
};

/* Everything a pixel shader variant depends on besides its own code */
typedef struct _RX_WARP9_PIXEL_KEY
{
    UINT8 FogMode;          /* 0 none, 1 vertex, then D3DFOG_EXP, EXP2 and LINEAR plus one */
    UINT8 FogFromW;
    UINT8 AlphaFunc;        /* zero when alpha testing is off */
    UINT8 Flat;
    UINT8 SwapTargets;      /* targets that store red and blue the other way round */
    UINT8 Projected;        /* ps 1.x: stages whose lookups divide by the last coordinate */
    UINT8 ProjectZ;         /* of those, the ones whose last coordinate is z */
    UINT8 Reserved;
    UINT32 StageTypes;      /* ps 1.x: two bits per stage, 0 2D, 1 cube, 2 volume */
    UINT32 Reserved2;
} RX_WARP9_PIXEL_KEY;

typedef struct _RX_WARP9_VERTEX_KEY
{
    UINT32 Convert[2];      /* four bits per input register */
    UINT8 ClipPlanes;
    UINT8 Reserved[7];
} RX_WARP9_VERTEX_KEY;

static_assert(sizeof(RX_WARP9_PIXEL_KEY) == 16 && sizeof(RX_WARP9_VERTEX_KEY) == 16, "keys fill two 64 bit words");

/* Translates a Direct3D 9 program into a WARP program for one variant */
RxWarpShader *
RxWarp9TranslateVertex(
    _In_ const RxWarp9Shader *Shader,
    _In_ const RX_WARP9_VERTEX_KEY *Key);

RxWarpShader *
RxWarp9TranslatePixel(
    _In_ const RxWarp9Shader *Shader,
    _In_ const RX_WARP9_PIXEL_KEY *Key);

/* The vertex shader that turns pretransformed vertices back into clip space */
RxWarpShader *
RxWarp9BuildPassthrough(
    _In_ const RxWarp9Declaration *Declaration);

/* The geometry shader that grows points into squares */
RxWarpShader *
RxWarp9BuildPointExpander(
    _In_ BOOLEAN Sprite,
    _In_ BOOLEAN ShaderSize);

/* The pixel shader drawn with when none is set: the diffuse color */
const UINT *
RxWarp9DefaultPixelCode(
    _Out_ UINT *Count);

/* The register a vertex output with this semantic travels in, the same for every shader */
UINT
RxWarp9LinkRegister(
    _In_ UINT Usage,
    _In_ UINT Index);

static constexpr UINT RxWarp9LinkPosition = 0;
static constexpr UINT RxWarp9LinkColor = 1;
static constexpr UINT RxWarp9LinkTexture = 3;
static constexpr UINT RxWarp9LinkFog = 19;
static constexpr UINT RxWarp9LinkPointSize = 20;
static constexpr UINT RxWarp9LinkClip = 21;     /* two registers of four distances */
static constexpr UINT RxWarp9LinkFace = 21;     /* the pixel shader reads the face where clip distances were */

class RxWarp9Query
{
public:
    D3DDDIQUERYTYPE Type = D3DDDIQUERYTYPE_EVENT;
    UINT64 Start = 0;
    UINT64 Result = 0;
    BOOLEAN Issued = FALSE;
};

typedef struct _RX_WARP9_STREAM
{
    RxWarp9Resource *Buffer;
    const BYTE *Memory;         /* application memory, valid for the draw that follows */
    UINT Offset;
    UINT Stride;
    UINT Divider;
} RX_WARP9_STREAM;

typedef struct _RX_WARP9_TARGET
{
    RxWarp9Resource *Resource;
    UINT Subresource;
} RX_WARP9_TARGET;

class RxWarp9Device
{
public:
    ~RxWarp9Device();

    HRESULT
    Initialize(
        _In_ RxWarp9Adapter *Adapter,
        _In_ const D3DDDIARG_CREATEDEVICE *Args);

    VOID
    FillFunctions(
        _Out_ D3DDDI_DEVICEFUNCS *Funcs);

    /* Brings a system memory resource's runtime storage into ours, or ours back out */
    VOID
    PullSystem(
        _In_ RxWarp9Resource *Resource);

    VOID
    PushSystem(
        _In_ RxWarp9Resource *Resource);

    /* Presents and kernel work need a context; it is made on first use */
    HANDLE
    KernelContext(VOID);

    HRESULT
    Escape(
        _Inout_updates_bytes_(Size) VOID *Data,
        _In_ UINT Size,
        _In_opt_ HANDLE Context);

    VOID
    SetDefaults(VOID);

    HRESULT
    Draw(
        _In_ D3DPRIMITIVETYPE Type,
        _In_ UINT PrimitiveCount,
        _In_ UINT StartVertex,
        _In_ BOOLEAN Indexed,
        _In_ UINT StartIndex,
        _In_ INT BaseVertex,
        _In_ UINT MinIndex,
        _In_ UINT VertexRange);

    VOID
    ForgetResource(
        _In_ RxWarp9Resource *Resource);

    RxWarp9Adapter *Adapter = nullptr;
    RxWarpDevice Backend;
    HANDLE RuntimeDevice = nullptr;
    const D3DDDI_DEVICECALLBACKS *Callbacks = nullptr;
    UINT DriverVersion = 0;
    BOOLEAN ContextTried = FALSE;

    /* Render, texture stage and sampler states, by their DDI numbers */
    UINT RenderStates[256] = {};
    UINT StageStates[RxWarp9SamplerSlots][36] = {};
    RxWarp9Resource *Textures[RxWarp9SamplerSlots] = {};

    RX_WARP9_STREAM Streams[RxWarp9Streams] = {};
    RxWarp9Resource *IndexBuffer = nullptr;
    const BYTE *IndexMemory = nullptr;
    UINT IndexStride = 2;

    RxWarp9Declaration *Declaration = nullptr;
    RxWarp9Shader *VertexShader = nullptr;
    RxWarp9Shader *PixelShader = nullptr;

    FLOAT VsFloats[RxWarp9VertexFloats][4] = {};
    INT VsIntegers[RxWarp9Integers][4] = {};
    UINT VsBooleans[RxWarp9Booleans][4] = {};
    FLOAT PsFloats[RxWarp9PixelFloats][4] = {};
    INT PsIntegers[RxWarp9Integers][4] = {};
    UINT PsBooleans[RxWarp9Booleans][4] = {};

    D3DDDIARG_VIEWPORTINFO Viewport = {};
    D3DDDIARG_ZRANGE DepthRange = { 0.0f, 1.0f };
    FLOAT WNear = 0.0f;
    FLOAT WFar = 1.0f;
    RECT Scissor = {};
    FLOAT ClipPlanes[RxWarp9ClipPlanes][4] = {};
    RX_WARP9_TARGET Targets[RxWarp9Targets] = {};
    RxWarp9Resource *DepthBuffer = nullptr;
    RxWarp9Query *Occlusion = nullptr;

    /* Objects the draws hand the shared pipeline */
    RxWarpBlendState Blend;
    RxWarpDepthStencilState DepthState;
    RxWarpRasterizerState Raster;
    RxWarpSampler Samplers[RxWarp9SamplerSlots];
    RxWarpElementLayout Layout;
    RxWarpView TargetViews[RxWarp9Targets];
    RxWarpView DepthView;
    RX_WARP_STAGE_BINDINGS Bindings[3] = {};    /* vertex, pixel and geometry */
    FLOAT VsExtra[RxWarp9VsExtraCount][4] = {};
    FLOAT PsExtra[RxWarp9PsExtraCount][4] = {};
    std::vector<BYTE> PatchedConstants[2];      /* constants with the shader's own definitions written over them */
    RxWarpResource *Scratch[RxWarp9Streams + 1] = {};  /* copies of application memory, and generated indices */
    RxWarpShader *PointShaders[4] = {};
    RxWarp9Shader *DefaultPixel = nullptr;      /* drawn with when no pixel shader is set */

    BOOLEAN StateDirty = TRUE;
};

/* Device entry points, grouped by the file that implements them */
namespace RxWarp9Ddi
{
    /* d3d9resource.cpp */
    HRESULT APIENTRY CreateResource(HANDLE, D3DDDIARG_CREATERESOURCE *);
    HRESULT APIENTRY CreateResource2(HANDLE, D3DDDIARG_CREATERESOURCE2 *);
    HRESULT APIENTRY OpenResource(HANDLE, D3DDDIARG_OPENRESOURCE *);
    HRESULT APIENTRY DestroyResource(HANDLE, HANDLE);
    HRESULT APIENTRY Lock(HANDLE, D3DDDIARG_LOCK *);
    HRESULT APIENTRY Unlock(HANDLE, const D3DDDIARG_UNLOCK *);
    HRESULT APIENTRY Blt(HANDLE, const D3DDDIARG_BLT *);
    HRESULT APIENTRY ColorFill(HANDLE, const D3DDDIARG_COLORFILL *);
    HRESULT APIENTRY DepthFill(HANDLE, const D3DDDIARG_DEPTHFILL *);
    HRESULT APIENTRY Clear(HANDLE, const D3DDDIARG_CLEAR *, UINT, const RECT *);
    HRESULT APIENTRY TexBlt(HANDLE, const D3DDDIARG_TEXBLT *);
    HRESULT APIENTRY TexBlt1(HANDLE, const D3DDDIARG_TEXBLT1 *);
    HRESULT APIENTRY VolBlt(HANDLE, const D3DDDIARG_VOLUMEBLT *);
    HRESULT APIENTRY VolBlt1(HANDLE, const D3DDDIARG_VOLUMEBLT1 *);
    HRESULT APIENTRY BufBlt(HANDLE, const D3DDDIARG_BUFFERBLT *);
    HRESULT APIENTRY BufBlt1(HANDLE, const D3DDDIARG_BUFFERBLT1 *);
    HRESULT APIENTRY UpdateSubresourceUP(HANDLE, const D3DDDIARG_UPDATESUBRESOURCEUP *);
    HRESULT APIENTRY GenerateMipSubLevels(HANDLE, const D3DDDIARG_GENERATEMIPSUBLEVELS *);
    HRESULT APIENTRY SetPriority(HANDLE, const D3DDDIARG_SETPRIORITY *);
    HRESULT APIENTRY QueryResourceResidency(HANDLE, const D3DDDIARG_QUERYRESOURCERESIDENCY *);
    HRESULT APIENTRY Discard(HANDLE, const D3DDDIARG_DISCARD *);
    HRESULT APIENTRY OfferResources(HANDLE, const D3DDDIARG_OFFERRESOURCES *);
    HRESULT APIENTRY ReclaimResources(HANDLE, const D3DDDIARG_RECLAIMRESOURCES *);
    HRESULT APIENTRY UpdatePalette(HANDLE, const D3DDDIARG_UPDATEPALETTE *, const PALETTEENTRY *);
    HRESULT APIENTRY SetPalette(HANDLE, const D3DDDIARG_SETPALETTE *);

    /* d3d9present.cpp */
    HRESULT APIENTRY Present(HANDLE, const D3DDDIARG_PRESENT *);
    HRESULT APIENTRY Present1(HANDLE, D3DDDIARG_PRESENT1 *);
    HRESULT APIENTRY Flush(HANDLE);
    HRESULT APIENTRY Flush1(HANDLE, UINT);
    HRESULT APIENTRY SetDisplayMode(HANDLE, const D3DDDIARG_SETDISPLAYMODE *);
    HRESULT APIENTRY CheckDirectFlipSupport(HANDLE, D3DDDIARG_CHECKDIRECTFLIPSUPPORT *);
    HRESULT APIENTRY TrimResidencySet(HANDLE, D3DDDIARG_TRIMRESIDENCYSET *);
    VOID APIENTRY AcquireResource(HANDLE, const D3DDDIARG_SYNCTOKEN *);
    VOID APIENTRY ReleaseResource(HANDLE, const D3DDDIARG_SYNCTOKEN *);
    HRESULT APIENTRY DestroyDevice(HANDLE);

    /* d3d9device.cpp */
    HRESULT APIENTRY SetRenderState(HANDLE, const D3DDDIARG_RENDERSTATE *);
    HRESULT APIENTRY UpdateWInfo(HANDLE, const D3DDDIARG_WINFO *);
    HRESULT APIENTRY ValidateDevice(HANDLE, D3DDDIARG_VALIDATETEXTURESTAGESTATE *);
    HRESULT APIENTRY SetTextureStageState(HANDLE, const D3DDDIARG_TEXTURESTAGESTATE *);
    HRESULT APIENTRY SetTexture(HANDLE, UINT, HANDLE);
    HRESULT APIENTRY SetPixelShader(HANDLE, HANDLE);
    HRESULT APIENTRY SetPixelShaderConst(HANDLE, const D3DDDIARG_SETPIXELSHADERCONST *, const FLOAT *);
    HRESULT APIENTRY SetPixelShaderConstI(HANDLE, const D3DDDIARG_SETPIXELSHADERCONSTI *, const INT *);
    HRESULT APIENTRY SetPixelShaderConstB(HANDLE, const D3DDDIARG_SETPIXELSHADERCONSTB *, const BOOL *);
    HRESULT APIENTRY SetVertexShaderConst(HANDLE, const D3DDDIARG_SETVERTEXSHADERCONST *, const VOID *);
    HRESULT APIENTRY SetVertexShaderConstI(HANDLE, const D3DDDIARG_SETVERTEXSHADERCONSTI *, const INT *);
    HRESULT APIENTRY SetVertexShaderConstB(HANDLE, const D3DDDIARG_SETVERTEXSHADERCONSTB *, const BOOL *);
    HRESULT APIENTRY SetStreamSource(HANDLE, const D3DDDIARG_SETSTREAMSOURCE *);
    HRESULT APIENTRY SetStreamSourceUm(HANDLE, const D3DDDIARG_SETSTREAMSOURCEUM *, const VOID *);
    HRESULT APIENTRY SetStreamSourceFreq(HANDLE, const D3DDDIARG_SETSTREAMSOURCEFREQ *);
    HRESULT APIENTRY SetIndices(HANDLE, const D3DDDIARG_SETINDICES *);
    HRESULT APIENTRY SetIndicesUm(HANDLE, UINT, const VOID *);
    HRESULT APIENTRY SetViewport(HANDLE, const D3DDDIARG_VIEWPORTINFO *);
    HRESULT APIENTRY SetZRange(HANDLE, const D3DDDIARG_ZRANGE *);
    HRESULT APIENTRY SetClipPlane(HANDLE, const D3DDDIARG_SETCLIPPLANE *);
    HRESULT APIENTRY SetScissorRect(HANDLE, const RECT *);
    HRESULT APIENTRY SetRenderTarget(HANDLE, const D3DDDIARG_SETRENDERTARGET *);
    HRESULT APIENTRY SetDepthStencil(HANDLE, const D3DDDIARG_SETDEPTHSTENCIL *);
    HRESULT APIENTRY CreateQuery(HANDLE, D3DDDIARG_CREATEQUERY *);
    HRESULT APIENTRY DestroyQuery(HANDLE, const HANDLE);
    HRESULT APIENTRY IssueQuery(HANDLE, const D3DDDIARG_ISSUEQUERY *);
    HRESULT APIENTRY GetQueryData(HANDLE, const D3DDDIARG_GETQUERYDATA *);
    VOID APIENTRY CheckCounterInfo(HANDLE, D3DDDIARG_COUNTER_INFO *);
    HRESULT APIENTRY CheckCounter(HANDLE, D3DDDIQUERYTYPE, D3DDDI_COUNTER_TYPE *, UINT *, LPSTR, UINT *, LPSTR, UINT *, LPSTR, UINT *);
    HRESULT APIENTRY SetMarker(HANDLE);
    HRESULT APIENTRY SetMarkerMode(HANDLE, D3DDDI_MARKERTYPE, UINT);

    /* d3d9draw.cpp */
    HRESULT APIENTRY CreateVertexShaderDecl(HANDLE, D3DDDIARG_CREATEVERTEXSHADERDECL *, const D3DDDIVERTEXELEMENT *);
    HRESULT APIENTRY SetVertexShaderDecl(HANDLE, HANDLE);
    HRESULT APIENTRY DeleteVertexShaderDecl(HANDLE, HANDLE);
    HRESULT APIENTRY CreateVertexShaderFunc(HANDLE, D3DDDIARG_CREATEVERTEXSHADERFUNC *, const UINT *);
    HRESULT APIENTRY SetVertexShaderFunc(HANDLE, HANDLE);
    HRESULT APIENTRY DeleteVertexShaderFunc(HANDLE, HANDLE);
    HRESULT APIENTRY CreatePixelShader(HANDLE, D3DDDIARG_CREATEPIXELSHADER *, const UINT *);
    HRESULT APIENTRY DeletePixelShader(HANDLE, HANDLE);
    HRESULT APIENTRY DrawPrimitive(HANDLE, const D3DDDIARG_DRAWPRIMITIVE *, const UINT *);
    HRESULT APIENTRY DrawPrimitive2(HANDLE, const D3DDDIARG_DRAWPRIMITIVE2 *);
    HRESULT APIENTRY DrawIndexedPrimitive(HANDLE, const D3DDDIARG_DRAWINDEXEDPRIMITIVE *);
    HRESULT APIENTRY DrawIndexedPrimitive2(HANDLE, const D3DDDIARG_DRAWINDEXEDPRIMITIVE2 *, UINT, const VOID *, const UINT *);
}
