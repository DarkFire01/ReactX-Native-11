/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     OpenAdapter for the Direct3D 9 runtime: capabilities and device creation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"
#include <d3d9caps.h>
#include <float.h>

/* Kernel interface versions, and the user mode interface each one lets the adapter report */
typedef struct _RX_WARP9_VERSION_STEP
{
    UINT Kernel;
    UINT Driver;
} RX_WARP9_VERSION_STEP;

static const RX_WARP9_VERSION_STEP RxWarp9VersionSteps[] =
{
    { 0x1000, 0x2003 }, { 0x1200, 0x3004 }, { 0x1300, 0x4002 }, { 0x2000, 0x5002 },
    { 0x2100, 0x6003 }, { 0x2200, 0x7001 }, { 0x2300, 0x8001 }, { 0x2400, 0x9001 },
    { 0x2500, 0xA002 }, { 0x2600, 0xB003 }, { 0x2700, 0xC001 }, { 0x2800, 0xD000 },
    { 0x2900, 0xE000 }, { 0x3000, 0xF000 }, { 0x3100, 0x10000 }, { 0x3200, 0x11000 },
};

/* The kernel adapter flag set by drivers that scan out */
static constexpr UINT RxWarp9KernelDisplay = 0x8;

/* Multisample types every render format takes: nonmaskable, 2, 4 and 8 samples */
static constexpr UINT RxWarp9SampleTypes = (1u << D3DDDIMULTISAMPLE_NONMASKABLE) | (1u << D3DDDIMULTISAMPLE_2_SAMPLES) |
                                           (1u << D3DDDIMULTISAMPLE_4_SAMPLES) | (1u << D3DDDIMULTISAMPLE_8_SAMPLES);

typedef struct _RX_WARP9_FORMAT_CAP
{
    D3DDDIFORMAT Format;
    UINT Operations;
    UINT16 Samples;
    UINT16 Bits;
} RX_WARP9_FORMAT_CAP;

#define RX_WARP9_FOURCC(A, B, C, D) ((D3DDDIFORMAT)((UINT)(A) | ((UINT)(B) << 8) | ((UINT)(C) << 16) | ((UINT)(D) << 24)))

/* What each format can be used for, in the order the adapter reports them */
static const RX_WARP9_FORMAT_CAP RxWarp9FormatCaps[] =
{
    { D3DDDIFMT_X8R8G8B8, 0x009AEC1F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_R5G6B5, 0x008A6C1F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A8R8G8B8, 0x00DAE01F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A8B8G8R8, 0x00DAE01F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A1R5G5B5, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_X1R5G5B5, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A4R4G4B4, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_X4R4G4B4, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A16B16G16R16, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_G16R16, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A2B10G10R10, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A16B16G16R16F, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_R16F, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_G16R16F, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_R32F, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_G32R32F, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A32B32G32R32F, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_V8U8, 0x0083401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_Q8W8V8U8, 0x0083401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_V16U16, 0x0083401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_Q16W16V16U16, 0x0083401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_L8, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_L16, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A8, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A8L8, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_A2R10G10B10, 0x00CA601F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_DXT1, 0x00828007, 0, 0 },
    { D3DDDIFMT_DXT2, 0x00828007, 0, 0 },
    { D3DDDIFMT_DXT3, 0x00828007, 0, 0 },
    { D3DDDIFMT_DXT4, 0x00828007, 0, 0 },
    { D3DDDIFMT_DXT5, 0x00828007, 0, 0 },
    { D3DDDIFMT_P8, 0x00824007, 0, 0 },
    { D3DDDIFMT_A8P8, 0x00820007, 0, 0 },
    { D3DDDIFMT_D24S8, 0x000000C0, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_D24X8, 0x000000C0, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_D16, 0x000000C0, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_D16_LOCKABLE, 0x000000C0, 0, 0 },
    { D3DDDIFMT_D32F_LOCKABLE, 0x000000C0, 0, 0 },
    { RX_WARP9_FOURCC('A', 'Y', 'U', 'V'), 0x00005000, 0, 32 },
    { RX_WARP9_FOURCC('Y', 'U', 'Y', '2'), 0x00005000, 0, 16 },
    { D3DDDIFMT_R8, 0x00C2401F, RxWarp9SampleTypes, 0 },
    { D3DDDIFMT_G8R8, 0x00C2401F, RxWarp9SampleTypes, 0 },
};

/* Query types the device creates */
static const D3DDDIQUERYTYPE RxWarp9QueryTypes[] =
{
    D3DDDIQUERYTYPE_EVENT, D3DDDIQUERYTYPE_OCCLUSION, D3DDDIQUERYTYPE_TIMESTAMP,
    D3DDDIQUERYTYPE_TIMESTAMPDISJOINT, D3DDDIQUERYTYPE_TIMESTAMPFREQ,
};

/* The DirectDraw driver caps, and the Direct3D 3 and 7 device descriptions older runtimes read */
static const UINT RxWarp9DdrawCaps[5] = { 7, 16, 3, 3, 0 };

static const UINT RxWarp9D3d3Caps[50] =
{
    200, 172, 483, 2, 770033, 0, 0, 1, 0, 0, 0, 0, 56, 2, 3373488, 255, 8191, 8191, 255, 807562,
    3293, 50530111, 207, 31, 0, 0, 56, 114, 3373488, 255, 8191, 8191, 255, 807562, 3293, 117638975,
    207, 31, 0, 0, 1280, 1792, 0, 0, 0, 0, 0, 0, 0, 0,
};

static const UINT RxWarp9D3d7Caps[29] =
{
    116, 1, 0x4000, 1, 0x4000, 0, 0, 0, 0, 0x2000, 0x2000, 16, 0xCCBEBC20, 0xCCBEBC20, 0x4CBEBC20,
    0x4CBEBC20, 0, 255, 8, 0xFFFFFF, 0x00080008, 8, 0x501502F9, 0x00040008, 59, 0, 0, 0, 0,
};

/* Content protection: the key exchange type and alignments a display adapter reports */
static const UINT RxWarp9ProtectionCaps[10] =
{
    3, 0xC1949895, 0x4A1DD72A, 0x85ED5D8E, 0x2015177D, 16, 16, 0, 0x4000000, 0,
};

static
VOID
RxWarp9FillD3d9Caps(
    _Out_ D3DCAPS9 *Caps)
{
    ZeroMemory(Caps, sizeof(*Caps));
    Caps->DeviceType = D3DDEVTYPE_HAL;
    Caps->Caps = D3DCAPS_READ_SCANLINE;
    Caps->Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_CANSHARERESOURCE | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA;
    Caps->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_LINEAR_TO_SRGB_PRESENTATION |
                  D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM;
    Caps->PresentationIntervals = D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_TWO | D3DPRESENT_INTERVAL_THREE |
                                  D3DPRESENT_INTERVAL_FOUR | D3DPRESENT_INTERVAL_IMMEDIATE;
    Caps->CursorCaps = D3DCURSORCAPS_COLOR;
    Caps->DevCaps = 0x061BBFF0;
    Caps->PrimitiveMiscCaps = 0x002EEFF2;
    Caps->RasterCaps = 0x0F732190;
    Caps->ZCmpCaps = 0xFF;
    Caps->SrcBlendCaps = 0xFFFF;
    Caps->DestBlendCaps = 0xFFFF;
    Caps->AlphaCmpCaps = 0xFF;
    Caps->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                      D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    Caps->TextureCaps = 0x0001ECDD;
    Caps->TextureFilterCaps = 0x07030700;
    Caps->CubeTextureFilterCaps = 0x07030700;
    Caps->VolumeTextureFilterCaps = 0x07030700;
    Caps->TextureAddressCaps = 0x3F;
    Caps->VolumeTextureAddressCaps = 0x3F;
    Caps->LineCaps = 0x3F;
    Caps->MaxTextureWidth = 16384;
    Caps->MaxTextureHeight = 16384;
    Caps->MaxVolumeExtent = 16384;
    Caps->MaxTextureRepeat = 8192;
    Caps->MaxTextureAspectRatio = 8192;
    Caps->MaxAnisotropy = 16;
    Caps->MaxVertexW = 1e10f;
    Caps->GuardBandLeft = -1e8f;
    Caps->GuardBandTop = -1e8f;
    Caps->GuardBandRight = 1e8f;
    Caps->GuardBandBottom = 1e8f;
    Caps->StencilCaps = 0x1FF;
    Caps->FVFCaps = D3DFVFCAPS_PSIZE | 8;
    Caps->TextureOpCaps = 0x03FFFFFF;
    Caps->MaxTextureBlendStages = 8;
    Caps->MaxSimultaneousTextures = 8;
    Caps->VertexProcessingCaps = 0x17B;
    Caps->MaxActiveLights = 8;
    Caps->MaxUserClipPlanes = RxWarp9ClipPlanes;
    Caps->MaxVertexBlendMatrices = 4;
    Caps->MaxPointSize = 8192.0f;
    Caps->MaxPrimitiveCount = 0x7FFFFF;
    Caps->MaxVertexIndex = 0xFFFFFF;
    Caps->MaxStreams = RxWarp9Streams;
    Caps->MaxStreamStride = 255;
    Caps->VertexShaderVersion = D3DVS_VERSION(3, 0);
    Caps->MaxVertexShaderConst = RxWarp9VertexFloats;
    Caps->PixelShaderVersion = D3DPS_VERSION(3, 0);
    Caps->PixelShader1xMaxValue = FLT_MAX;
    Caps->DevCaps2 = 0x6F;
    Caps->MaxNpatchTessellationLevel = 1.0f;
    Caps->DeclTypes = 0x3FF;
    Caps->NumSimultaneousRTs = RxWarp9Targets;
    Caps->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                                  D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    Caps->VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
    Caps->VS20Caps.DynamicFlowControlDepth = 24;
    Caps->VS20Caps.NumTemps = 32;
    Caps->VS20Caps.StaticFlowControlDepth = 4;
    Caps->PS20Caps.Caps = 0x1F;
    Caps->PS20Caps.DynamicFlowControlDepth = 24;
    Caps->PS20Caps.NumTemps = 32;
    Caps->PS20Caps.StaticFlowControlDepth = 4;
    Caps->PS20Caps.NumInstructionSlots = 512;
    Caps->VertexTextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                                    D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MIPFPOINT |
                                    D3DPTFILTERCAPS_MIPFLINEAR;
    Caps->MaxVShaderInstructionsExecuted = 0xFFFFFFFF;
    Caps->MaxPShaderInstructionsExecuted = 0xFFFFFFFF;
    Caps->MaxVertexShader30InstructionSlots = 32768;
    Caps->MaxPixelShader30InstructionSlots = 32768;
}

/* The Direct3D 8 description is the Direct3D 9 one cut down to the bits that version knew */
static
VOID
RxWarp9FillD3d8Caps(
    _Out_writes_bytes_(FIELD_OFFSET(D3DCAPS9, DevCaps2)) BYTE *Data)
{
    D3DCAPS9 Caps;

    RxWarp9FillD3d9Caps(&Caps);
    Caps.SrcBlendCaps &= 0x1FFF;
    Caps.DestBlendCaps &= 0x1FFF;
    Caps.TextureFilterCaps &= 0x1F030700;
    Caps.CubeTextureFilterCaps &= 0x1F030700;
    Caps.VolumeTextureFilterCaps &= 0x1F030700;
    Caps.PresentationIntervals &= 0x8000000F;
    Caps.CursorCaps &= 3;
    Caps.DevCaps &= 0x0FFBFFF0;
    Caps.PrimitiveMiscCaps &= 0x3FF6;
    Caps.RasterCaps &= 0x00F7F19F;
    Caps.ZCmpCaps &= 0xFF;
    Caps.AlphaCmpCaps &= 0xFF;
    Caps.ShadeCaps &= 0x84208;
    Caps.TextureCaps &= 0x7EDE7;
    Caps.TextureAddressCaps &= 0x3F;
    Caps.VolumeTextureAddressCaps &= 0x3F;
    Caps.LineCaps &= 0x1F;
    Caps.StencilCaps &= 0xFF;
    Caps.FVFCaps &= 0x18FFFF;
    Caps.TextureOpCaps &= 0x3FFFFFF;
    Caps.VertexProcessingCaps &= 0xFB;
    Caps.Caps = 0x94C203C1;
    Caps.Caps2 = 0x606A9E01;
    Caps.Caps3 = 0xA0;
    Caps.VertexShaderVersion = D3DVS_VERSION(1, 1);
    Caps.PixelShaderVersion = D3DPS_VERSION(1, 4);
    memcpy(Data, &Caps, FIELD_OFFSET(D3DCAPS9, DevCaps2));
}

static
VOID
RxWarp9FillFormats(
    _Out_writes_bytes_(Size) VOID *Data,
    _In_ UINT Size)
{
    FORMATOP *Operations = static_cast<FORMATOP *>(Data);
    UINT Count = Size / sizeof(*Operations);

    if (Count > _countof(RxWarp9FormatCaps))
        Count = _countof(RxWarp9FormatCaps);
    for (UINT Index = 0; Index < Count; Index++)
    {
        Operations[Index].Format = RxWarp9FormatCaps[Index].Format;
        Operations[Index].Operations = RxWarp9FormatCaps[Index].Operations;
        Operations[Index].FlipMsTypes = RxWarp9FormatCaps[Index].Samples;
        Operations[Index].BltMsTypes = RxWarp9FormatCaps[Index].Samples;
        Operations[Index].PrivateFormatBitCount = RxWarp9FormatCaps[Index].Bits;
    }
}

HRESULT
APIENTRY
RxWarp9Adapter::GetCaps(
    _In_ HANDLE Adapter,
    _In_ const D3DDDIARG_GETCAPS *Args)
{
    RxWarpLock Lock;
    RxWarp9Adapter *This = static_cast<RxWarp9Adapter *>(Adapter);
    UINT *Words = static_cast<UINT *>(Args->pData);

    switch ((UINT)Args->Type)
    {
        case D3DDDICAPS_DDRAW:
            memcpy(Args->pData, RxWarp9DdrawCaps, sizeof(RxWarp9DdrawCaps));
            return S_OK;
        case D3DDDICAPS_DDRAW_MODE_SPECIFIC:
            ZeroMemory(Args->pData, 28);
            return S_OK;
        case D3DDDICAPS_GETFORMATCOUNT:
            Words[0] = _countof(RxWarp9FormatCaps);
            return S_OK;
        case D3DDDICAPS_GETFORMATDATA:
            RxWarp9FillFormats(Args->pData, Args->DataSize);
            return S_OK;
        case D3DDDICAPS_GETMULTISAMPLEQUALITYLEVELS:
        {
            DDIMULTISAMPLEQUALITYLEVELSDATA *Levels = static_cast<DDIMULTISAMPLEQUALITYLEVELSDATA *>(Args->pData);

            Levels->QualityLevels = (Levels->MsType != D3DDDIMULTISAMPLE_NONE) ? 1 : 0;
            return S_OK;
        }
        case D3DDDICAPS_GETD3DQUERYCOUNT:
            Words[0] = _countof(RxWarp9QueryTypes);
            return S_OK;
        case D3DDDICAPS_GETD3DQUERYDATA:
        {
            UINT Count = Args->DataSize / sizeof(RxWarp9QueryTypes[0]);

            if (Count > _countof(RxWarp9QueryTypes))
                Count = _countof(RxWarp9QueryTypes);
            memcpy(Args->pData, RxWarp9QueryTypes, Count * sizeof(RxWarp9QueryTypes[0]));
            return S_OK;
        }
        case D3DDDICAPS_GETD3D3CAPS:
            memcpy(Args->pData, RxWarp9D3d3Caps, sizeof(RxWarp9D3d3Caps));
            return S_OK;
        case D3DDDICAPS_GETD3D7CAPS:
            memcpy(Args->pData, RxWarp9D3d7Caps, sizeof(RxWarp9D3d7Caps));
            return S_OK;
        case D3DDDICAPS_GETD3D8CAPS:
            RxWarp9FillD3d8Caps(static_cast<BYTE *>(Args->pData));
            return S_OK;
        case D3DDDICAPS_GETD3D9CAPS:
            RxWarp9FillD3d9Caps(static_cast<D3DCAPS9 *>(Args->pData));
            return S_OK;
        case D3DDDICAPS_GETGAMMARAMPCAPS:
            Words[0] = 1;
            return S_OK;
        case D3DDDICAPS_GETCONTENTPROTECTIONCAPS:
            if (!This->Display)
                return E_FAIL;
            memcpy(Args->pData, RxWarp9ProtectionCaps, sizeof(RxWarp9ProtectionCaps));
            return S_OK;

        /* Video and extension counts: none */
        case D3DDDICAPS_GETDECODEGUIDCOUNT:
        case D3DDDICAPS_GETDECODERTFORMATCOUNT:
        case D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDCOUNT:
        case D3DDDICAPS_GETVIDEOPROCESSORRTFORMATCOUNT:
        case D3DDDICAPS_GETEXTENSIONGUIDCOUNT:
        case D3DDDICAPS_GET_ARCHITECTURE_INFO:
            Words[0] = 0;
            return S_OK;

        /* Lists and descriptions of those come back empty */
        case D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDS:
        case D3DDDICAPS_GETVIDEOPROCESSORRTFORMATS:
        case D3DDDICAPS_GETVIDEOPROCESSORRTSUBSTREAMFORMATCOUNT:
        case D3DDDICAPS_GETVIDEOPROCESSORCAPS:
        case D3DDDICAPS_GETPROCAMPRANGE:
        case D3DDDICAPS_FILTERPROPERTYRANGE:
        case D3DDDICAPS_GETEXTENSIONGUIDS:
        case D3DDDICAPS_GETEXTENSIONCAPS:
        case D3DDDICAPS_DXVAHD_GETVPDEVCAPS:
        case D3DDDICAPS_DXVAHD_GETVPOUTPUTFORMATS:
        case D3DDDICAPS_DXVAHD_GETVPINPUTFORMATS:
        case D3DDDICAPS_DXVAHD_GETVPCAPS:
        case D3DDDICAPS_DXVAHD_GETVPCUSTOMRATES:
        case D3DDDICAPS_DXVAHD_GETVPFILTERRANGE:
        case D3DDDICAPS_GET_SHADER_MIN_PRECISION_SUPPORT:
        case D3DDDICAPS_GET_SIMPLE_INSTANCING_SUPPORT:
        case D3DDDICAPS_GET_MARKER_CAPS:
            ZeroMemory(Args->pData, Args->DataSize);
            return S_OK;
        default:
            return E_FAIL;
    }
}

HRESULT
APIENTRY
RxWarp9Adapter::CreateDevice(
    _In_ HANDLE Adapter,
    _Inout_ D3DDDIARG_CREATEDEVICE *Args)
{
    RxWarpLock Lock;
    RxWarp9Adapter *This = static_cast<RxWarp9Adapter *>(Adapter);
    RxWarp9Device *Device;
    HRESULT hr;

    if (This == nullptr)
        return E_INVALIDARG;

    Device = new (std::nothrow) RxWarp9Device();
    if (Device == nullptr)
        return E_OUTOFMEMORY;
    hr = Device->Initialize(This, Args);
    if (FAILED(hr))
    {
        delete Device;
        return hr;
    }
    Device->FillFunctions(Args->pDeviceFuncs);
    Args->hDevice = Device;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Adapter::CloseAdapter(
    _In_ HANDLE Adapter)
{
    RxWarpLock Lock;

    delete static_cast<RxWarp9Adapter *>(Adapter);
    return S_OK;
}

HRESULT
RxWarp9Adapter::Open(
    _Inout_ D3DDDIARG_OPENADAPTER *Args)
{
    RX_WARP_KERNEL_INFO Kernel = {};
    D3DDDICB_QUERYADAPTERINFO Query = {};
    RxWarp9Adapter *Adapter;
    UINT Limit;

    if (Args == nullptr || Args->pAdapterCallbacks == nullptr || Args->pAdapterFuncs == nullptr)
        return E_INVALIDARG;

    Adapter = new (std::nothrow) RxWarp9Adapter();
    if (Adapter == nullptr)
        return E_OUTOFMEMORY;
    Adapter->Interface = Args->Interface;
    Adapter->Version = Args->Version;
    Adapter->Core.RuntimeAdapter.handle = Args->hAdapter;
    Adapter->Core.Callbacks = *Args->pAdapterCallbacks;
    Adapter->Core.Interface = Args->Interface;
    Adapter->Core.Version = Args->Version;

    /* The runtime's version, cut to what this driver knows and then to what the kernel driver takes */
    Limit = (Args->Version < RxWarp9NewestDriverVersion) ? Args->Version : RxWarp9NewestDriverVersion;
    Query.pPrivateDriverData = &Kernel;
    Query.PrivateDriverDataSize = sizeof(Kernel);
    if (Args->pAdapterCallbacks->pfnQueryAdapterInfoCb != nullptr &&
        SUCCEEDED(Args->pAdapterCallbacks->pfnQueryAdapterInfoCb(Args->hAdapter, &Query)) &&
        (Kernel.Flags & RxWarp9KernelDisplay) != 0)
    {
        UINT Kernelled = RxWarp9DefaultDriverVersion;

        Adapter->Display = TRUE;
        Adapter->Core.Kernel = Kernel;
        for (UINT Index = 0; Index < _countof(RxWarp9VersionSteps); Index++)
        {
            if (RxWarp9VersionSteps[Index].Kernel == Kernel.DdiVersion)
                Kernelled = RxWarp9VersionSteps[Index].Driver;
        }
        if (Kernelled < Limit)
            Limit = Kernelled;
    }
    if (Limit == RxWarp9VersionSyncToken + 1)
        Limit = RxWarp9VersionSyncToken;
    Adapter->DriverVersion = Limit;

    Args->pAdapterFuncs->pfnGetCaps = GetCaps;
    Args->pAdapterFuncs->pfnCreateDevice = CreateDevice;
    Args->pAdapterFuncs->pfnCloseAdapter = CloseAdapter;
    Args->hAdapter = Adapter;
    Args->DriverVersion = Limit;
    return S_OK;
}
