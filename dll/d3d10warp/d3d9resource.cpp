/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 resources: creation, locks, copies and fills
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"

#define RX_WARP9_FOURCC(A, B, C, D) ((D3DDDIFORMAT)((UINT)(A) | ((UINT)(B) << 8) | ((UINT)(C) << 16) | ((UINT)(D) << 24)))

static const UINT16 RxWarp9Identity = 0x1688;

static const RX_WARP9_FORMAT RxWarp9Formats[] =
{
    { D3DDDIFMT_X8R8G8B8, DXGI_FORMAT_B8G8R8X8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_A8R8G8B8, DXGI_FORMAT_B8G8R8A8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_R5G6B5, DXGI_FORMAT_B5G6R5_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_A8B8G8R8, DXGI_FORMAT_R8G8B8A8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_X8B8G8R8, DXGI_FORMAT_R8G8B8A8_UNORM, 0x1A88, FALSE },
    { D3DDDIFMT_A1R5G5B5, DXGI_FORMAT_B5G5R5A1_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_X1R5G5B5, DXGI_FORMAT_B5G5R5A1_UNORM, 0x1A88, FALSE },
    { D3DDDIFMT_A4R4G4B4, DXGI_FORMAT_B4G4R4A4_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_X4R4G4B4, DXGI_FORMAT_B4G4R4A4_UNORM, 0x1A88, FALSE },
    { D3DDDIFMT_A16B16G16R16, DXGI_FORMAT_R16G16B16A16_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_G16R16, DXGI_FORMAT_R16G16_UNORM, 0x1B48, FALSE },
    { D3DDDIFMT_A2B10G10R10, DXGI_FORMAT_R10G10B10A2_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_A2R10G10B10, DXGI_FORMAT_R10G10B10A2_UNORM, 0x160A, TRUE },
    { D3DDDIFMT_A16B16G16R16F, DXGI_FORMAT_R16G16B16A16_FLOAT, RxWarp9Identity, FALSE },
    { D3DDDIFMT_R16F, DXGI_FORMAT_R16_FLOAT, 0x1B68, FALSE },
    { D3DDDIFMT_G16R16F, DXGI_FORMAT_R16G16_FLOAT, 0x1B48, FALSE },
    { D3DDDIFMT_R32F, DXGI_FORMAT_R32_FLOAT, 0x1B68, FALSE },
    { D3DDDIFMT_G32R32F, DXGI_FORMAT_R32G32_FLOAT, 0x1B48, FALSE },
    { D3DDDIFMT_A32B32G32R32F, DXGI_FORMAT_R32G32B32A32_FLOAT, RxWarp9Identity, FALSE },
    { D3DDDIFMT_V8U8, DXGI_FORMAT_R8G8_SNORM, 0x1B48, FALSE },
    { D3DDDIFMT_Q8W8V8U8, DXGI_FORMAT_R8G8B8A8_SNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_V16U16, DXGI_FORMAT_R16G16_SNORM, 0x1B48, FALSE },
    { D3DDDIFMT_Q16W16V16U16, DXGI_FORMAT_R16G16B16A16_SNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_L8, DXGI_FORMAT_R8_UNORM, 0x1A00, FALSE },
    { D3DDDIFMT_L16, DXGI_FORMAT_R16_UNORM, 0x1A00, FALSE },
    { D3DDDIFMT_A8, DXGI_FORMAT_A8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_A8L8, DXGI_FORMAT_R8G8_UNORM, 0x1200, FALSE },
    { D3DDDIFMT_DXT1, DXGI_FORMAT_BC1_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_DXT2, DXGI_FORMAT_BC2_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_DXT3, DXGI_FORMAT_BC2_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_DXT4, DXGI_FORMAT_BC3_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_DXT5, DXGI_FORMAT_BC3_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_P8, DXGI_FORMAT_R8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_A8P8, DXGI_FORMAT_R8G8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_D24S8, DXGI_FORMAT_D24_UNORM_S8_UINT, RxWarp9Identity, FALSE },
    { D3DDDIFMT_D24X8, DXGI_FORMAT_D24_UNORM_S8_UINT, RxWarp9Identity, FALSE },
    { D3DDDIFMT_D16, DXGI_FORMAT_D16_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_D16_LOCKABLE, DXGI_FORMAT_D16_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_D32F_LOCKABLE, DXGI_FORMAT_D32_FLOAT, RxWarp9Identity, FALSE },
    { RX_WARP9_FOURCC('A', 'Y', 'U', 'V'), DXGI_FORMAT_AYUV, RxWarp9Identity, FALSE },
    { RX_WARP9_FOURCC('Y', 'U', 'Y', '2'), DXGI_FORMAT_YUY2, RxWarp9Identity, FALSE },
    { D3DDDIFMT_R8, DXGI_FORMAT_R8_UNORM, RxWarp9Identity, FALSE },
    { D3DDDIFMT_G8R8, DXGI_FORMAT_R8G8_UNORM, RxWarp9Identity, FALSE },
};

const RX_WARP9_FORMAT *
RxWarp9LookupFormat(
    _In_ D3DDDIFORMAT Format)
{
    for (UINT Index = 0; Index < _countof(RxWarp9Formats); Index++)
    {
        if (RxWarp9Formats[Index].Format == Format)
            return &RxWarp9Formats[Index];
    }
    return nullptr;
}

RxWarp9Resource::~RxWarp9Resource()
{
    for (RxWarpResource *Part : Parts)
        delete Part;
}

RxWarpResource *
RxWarp9Resource::Locate(
    _In_ UINT Index,
    _Out_ UINT *Subresource)
{
    *Subresource = 0;
    if (Parts.empty())
        return nullptr;
    if (Parts.size() == 1)
    {
        if (Index >= Parts[0]->SubresourceCount)
            return nullptr;
        *Subresource = Index;
        return Parts[0];
    }
    return (Index < Parts.size()) ? Parts[Index] : nullptr;
}

static
RxWarp9Device *
RxWarp9DeviceFrom(
    _In_ HANDLE Device)
{
    return static_cast<RxWarp9Device *>(Device);
}

static
RxWarp9Resource *
RxWarp9ResourceFrom(
    _In_ HANDLE Resource)
{
    return static_cast<RxWarp9Resource *>(Resource);
}

/* The four logical components of one texel, after the format's channel mapping */
static
BOOLEAN
RxWarp9ReadTexel(
    _In_ const RxWarp9Resource *Owner,
    _In_ RxWarpResource *Part,
    _In_ UINT Subresource,
    _In_ UINT X,
    _In_ UINT Y,
    _In_ UINT Z,
    _Out_writes_(4) FLOAT *Color)
{
    const RX_WARP_FORMAT_INFO *Info = RxWarpFormatInfo(Part->Format);
    RX_WARP_SUBRESOURCE *Sub = Part->Subresource(Subresource);
    const BYTE *Base;
    UINT Raw[4] = {};
    FLOAT Value[4];

    if (Info == nullptr || Sub == nullptr || Part->Memory == nullptr)
        return FALSE;
    Base = Part->Data(Subresource) + (SIZE_T)Z * Sub->DepthPitch;
    if (Info->Kind == RxKindBlock)
    {
        if (!RxWarpDecodeBlockTexel(Part->Format, Base + (SIZE_T)(Y / 4) * Sub->RowPitch + (SIZE_T)(X / 4) * Info->Bytes,
                                    X, Y, Raw))
        {
            return FALSE;
        }
    }
    else if (Info->Kind == RxKindPlain)
    {
        if (!RxWarpDecodeTexel(Part->Format, Base + (SIZE_T)Y * Sub->RowPitch + (SIZE_T)X * Info->Bytes, Raw))
            return FALSE;
    }
    else
    {
        return FALSE;
    }
    memcpy(Value, Raw, sizeof(Value));
    for (UINT Component = 0; Component < 4; Component++)
    {
        UINT Pick = (Owner->Mapping >> (Component * 3)) & 7;

        Color[Component] = (Pick < 4) ? Value[Pick] : (Pick == 5) ? 1.0f : 0.0f;
    }
    return TRUE;
}

static
BOOLEAN
RxWarp9WriteTexel(
    _In_ const RxWarp9Resource *Owner,
    _In_ RxWarpResource *Part,
    _In_ UINT Subresource,
    _In_ UINT X,
    _In_ UINT Y,
    _In_ UINT Z,
    _In_reads_(4) const FLOAT *Color)
{
    const RX_WARP_FORMAT_INFO *Info = RxWarpFormatInfo(Part->Format);
    RX_WARP_SUBRESOURCE *Sub = Part->Subresource(Subresource);
    FLOAT Stored[4] = { Color[0], Color[1], Color[2], Color[3] };
    BYTE Element[16];

    if (Info == nullptr || Info->Kind != RxKindPlain || Sub == nullptr || Part->Memory == nullptr)
        return FALSE;
    if (Owner->SwapRedBlue)
    {
        Stored[0] = Color[2];
        Stored[2] = Color[0];
    }
    if (((Owner->Mapping >> 9) & 7) == 5)
        Stored[3] = 1.0f;
    if (!RxWarpEncodeColor(Part->Format, Stored, Element))
        return FALSE;
    memcpy(Part->Data(Subresource) + (SIZE_T)Z * Sub->DepthPitch + (SIZE_T)Y * Sub->RowPitch + (SIZE_T)X * Info->Bytes,
           Element, Info->Bytes);
    return TRUE;
}

/* Copies the rows of a region between two subresources of one format */
static
VOID
RxWarp9CopyRegion(
    _In_ RxWarpResource *To,
    _In_ UINT ToIndex,
    _In_ UINT ToX,
    _In_ UINT ToY,
    _In_ UINT ToZ,
    _In_ RxWarpResource *From,
    _In_ UINT FromIndex,
    _In_ UINT Left,
    _In_ UINT Top,
    _In_ UINT Front,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Depth)
{
    RX_WARP_SUBRESOURCE *Target = To->Subresource(ToIndex);
    RX_WARP_SUBRESOURCE *Source = From->Subresource(FromIndex);
    UINT Block = RxWarpFormatBlockWidth(From->Format);
    UINT Rows;
    UINT Bytes;

    if (Target == nullptr || Source == nullptr || To->Memory == nullptr || From->Memory == nullptr)
        return;
    if (Left >= Source->Width || Top >= Source->Height || ToX >= Target->Width || ToY >= Target->Height)
        return;
    Width = (Width < Source->Width - Left) ? Width : Source->Width - Left;
    Width = (Width < Target->Width - ToX) ? Width : Target->Width - ToX;
    Height = (Height < Source->Height - Top) ? Height : Source->Height - Top;
    Height = (Height < Target->Height - ToY) ? Height : Target->Height - ToY;
    Depth = (Depth < Source->Depth - Front) ? Depth : Source->Depth - Front;
    Depth = (Depth < Target->Depth - ToZ) ? Depth : Target->Depth - ToZ;
    Rows = RxWarpFormatRows(From->Format, Height);
    Bytes = RxWarpFormatRowBytes(From->Format, Width) * From->SampleCount;

    for (UINT Z = 0; Z < Depth; Z++)
    {
        for (UINT Row = 0; Row < Rows; Row++)
        {
            memcpy(To->Data(ToIndex) + (SIZE_T)(ToZ + Z) * Target->DepthPitch + (SIZE_T)(ToY / Block + Row) * Target->RowPitch +
                       RxWarpFormatRowBytes(To->Format, ToX) * To->SampleCount,
                   From->Data(FromIndex) + (SIZE_T)(Front + Z) * Source->DepthPitch + (SIZE_T)(Top / Block + Row) * Source->RowPitch +
                       RxWarpFormatRowBytes(From->Format, Left) * From->SampleCount,
                   Bytes);
        }
    }
}

/* The runtime keeps system memory surfaces itself; ours follow them where the driver reads or writes */
static
VOID
RxWarp9MoveSystem(
    _In_ RxWarp9Resource *Resource,
    _In_ BOOLEAN Inward)
{
    if (Resource->Pool != D3DDDIPOOL_SYSTEMMEM || Resource->IsBuffer())
        return;

    for (UINT Index = 0; Index < (UINT)Resource->System.size(); Index++)
    {
        const D3DDDI_SURFACEINFO &Surface = Resource->System[Index];
        UINT Subresource;
        RxWarpResource *Part = Resource->Locate(Index, &Subresource);
        RX_WARP_SUBRESOURCE *Sub;
        UINT Rows;
        UINT Bytes;

        if (Part == nullptr || Surface.pSysMem == nullptr || (Sub = Part->Subresource(Subresource)) == nullptr)
            continue;
        Rows = RxWarpFormatRows(Part->Format, Sub->Height);
        Bytes = RxWarpFormatRowBytes(Part->Format, Sub->Width);
        for (UINT Z = 0; Z < Sub->Depth; Z++)
        {
            for (UINT Row = 0; Row < Rows; Row++)
            {
                BYTE *Ours = Part->Data(Subresource) + (SIZE_T)Z * Sub->DepthPitch + (SIZE_T)Row * Sub->RowPitch;
                BYTE *Theirs = (BYTE *)Surface.pSysMem + (SIZE_T)Z * Surface.SysMemSlicePitch + (SIZE_T)Row * Surface.SysMemPitch;

                if (Inward)
                    memcpy(Ours, Theirs, Bytes);
                else
                    memcpy(Theirs, Ours, Bytes);
            }
        }
    }
}

VOID
RxWarp9Device::PullSystem(
    _In_ RxWarp9Resource *Resource)
{
    if (Resource != nullptr)
        RxWarp9MoveSystem(Resource, TRUE);
}

VOID
RxWarp9Device::PushSystem(
    _In_ RxWarp9Resource *Resource)
{
    if (Resource != nullptr)
        RxWarp9MoveSystem(Resource, FALSE);
}

/* A single sample copy of one multisampled subresource, averaged */
static
RxWarpResource *
RxWarp9Resolve(
    _In_ RxWarpResource *From,
    _In_ UINT FromIndex)
{
    RX_WARP_SUBRESOURCE *Sub = From->Subresource(FromIndex);
    D3D10DDI_MIPINFO Mip = {};
    D3D11DDIARG_CREATERESOURCE Create = {};
    RxWarpResource *Resolved;

    if (Sub == nullptr)
        return nullptr;
    Mip.TexelWidth = Mip.PhysicalWidth = Sub->Width;
    Mip.TexelHeight = Mip.PhysicalHeight = Sub->Height;
    Mip.TexelDepth = Mip.PhysicalDepth = 1;
    Create.pMipInfoList = &Mip;
    Create.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    Create.Format = From->Format;
    Create.SampleDesc.Count = 1;
    Create.MipLevels = 1;
    Create.ArraySize = 1;
    Resolved = new (std::nothrow) RxWarpResource();
    if (Resolved == nullptr)
        return nullptr;
    if (FAILED(Resolved->Initialize(&Create)))
    {
        delete Resolved;
        return nullptr;
    }
    RxWarpResolveRegion(Resolved, 0, 0, 0, From, FromIndex, 0, 0, UINT_MAX, UINT_MAX, From->Format, RxWarpResolveAverage);
    return Resolved;
}

/* The allocation a present reads: the surface's own, or a B8G8R8X8 copy for other formats and multisampled surfaces */
D3DKMT_HANDLE
RxWarp9PresentAllocation(
    _In_ RxWarp9Device *Device,
    _In_ RxWarp9Resource *Resource,
    _In_ UINT Subresource)
{
    RxWarpResource *Part;
    RxWarpResource *From;
    RxWarpResource *Resolved = nullptr;
    RxWarpResource *Shadow;
    RX_WARP_SUBRESOURCE *Sub;
    UINT Index;

    Part = Resource->Locate(Subresource, &Index);
    if (Part == nullptr || (Sub = Part->Subresource(Index)) == nullptr)
        return 0;
    if (Part->Allocation != 0 && Part->SampleCount == 1 && Index == 0 && !Resource->SwapRedBlue &&
        (Part->Format == DXGI_FORMAT_B8G8R8A8_UNORM || Part->Format == DXGI_FORMAT_B8G8R8X8_UNORM))
    {
        return Part->Allocation;
    }

    Shadow = Part->Shadow;
    if (Shadow != nullptr && (Shadow->Subresources[0].Width != Sub->Width || Shadow->Subresources[0].Height != Sub->Height))
    {
        RxWarpReleaseForPresent(&Device->Backend, Shadow);
        delete Shadow;
        Part->Shadow = Shadow = nullptr;
    }
    if (Shadow == nullptr)
    {
        D3D10DDI_MIPINFO Mip = {};
        D3D11DDIARG_CREATERESOURCE Create = {};

        Mip.TexelWidth = Mip.PhysicalWidth = Sub->Width;
        Mip.TexelHeight = Mip.PhysicalHeight = Sub->Height;
        Mip.TexelDepth = Mip.PhysicalDepth = 1;
        Create.pMipInfoList = &Mip;
        Create.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
        Create.Usage = D3D10_DDI_USAGE_STAGING;
        Create.BindFlags = D3D10_DDI_BIND_RENDER_TARGET;
        Create.Format = DXGI_FORMAT_B8G8R8X8_UNORM;
        Create.SampleDesc.Count = 1;
        Create.MipLevels = 1;
        Create.ArraySize = 1;
        Shadow = new (std::nothrow) RxWarpResource();
        if (Shadow == nullptr)
            return 0;
        if (FAILED(Shadow->Initialize(&Create)) || FAILED(RxWarpAllocateForPresent(&Device->Backend, Shadow, &Create, nullptr)) ||
            Shadow->Allocation == 0)
        {
            RxWarpReleaseForPresent(&Device->Backend, Shadow);
            delete Shadow;
            return 0;
        }
        Part->Shadow = Shadow;
    }

    From = Part;
    if (Part->SampleCount > 1)
    {
        Resolved = RxWarp9Resolve(Part, Index);
        if (Resolved == nullptr)
            return 0;
        From = Resolved;
        Index = 0;
    }
    for (UINT Y = 0; Y < Sub->Height; Y++)
    {
        BYTE *Row = Shadow->Data(0) + (SIZE_T)Y * Shadow->Subresources[0].RowPitch;

        for (UINT X = 0; X < Sub->Width; X++)
        {
            FLOAT Color[4] = {};
            BYTE Element[16];

            RxWarp9ReadTexel(Resource, From, Index, X, Y, 0, Color);
            Color[3] = 1.0f;
            if (RxWarpEncodeColor(DXGI_FORMAT_B8G8R8X8_UNORM, Color, Element))
                memcpy(Row + (SIZE_T)X * 4, Element, 4);
        }
    }
    delete Resolved;
    return Shadow->Allocation;
}

/* Lets go of kernel allocations: unlocked one by one, then freed with the runtime resource that owns them */
static
VOID
RxWarp9ReleaseKernel(
    _In_ RxWarp9Device *Device,
    _In_ RxWarp9Resource *Resource)
{
    D3DDDICB_DEALLOCATE Deallocate = {};
    std::vector<D3DKMT_HANDLE> Handles;

    for (RxWarpResource *Part : Resource->Parts)
    {
        if (Part->Shadow != nullptr)
        {
            RxWarpReleaseForPresent(&Device->Backend, Part->Shadow);
            delete Part->Shadow;
            Part->Shadow = nullptr;
        }
        if (Part->Allocation == 0)
            continue;
        if (Part->Locked && Part->Memory != nullptr && Device->Callbacks->pfnUnlockCb != nullptr)
        {
            D3DDDICB_UNLOCK Unlock = {};

            Unlock.NumAllocations = 1;
            Unlock.phAllocations = &Part->Allocation;
            Device->Callbacks->pfnUnlockCb(Device->RuntimeDevice, &Unlock);
        }
        Handles.push_back(Part->Allocation);
        Part->Allocation = 0;
        Part->Memory = nullptr;
        Part->Locked = FALSE;
    }
    if (Handles.empty() || Device->Callbacks->pfnDeallocateCb == nullptr)
        return;
    Deallocate.hResource = Resource->RuntimeResource;
    if (Deallocate.hResource == nullptr)
    {
        Deallocate.NumAllocations = (UINT)Handles.size();
        Deallocate.HandleList = Handles.data();
    }
    Device->Callbacks->pfnDeallocateCb(Device->RuntimeDevice, &Deallocate);
}

/* One WARP resource for a run of surfaces: all levels and faces of a texture, or one surface */
static
HRESULT
RxWarp9MakePart(
    _In_ RxWarp9Device *Device,
    _In_ RxWarp9Resource *Resource,
    _In_ const D3DDDIARG_CREATERESOURCE2 *Args,
    _In_ UINT First,
    _In_ UINT Levels,
    _In_ UINT Slices,
    _In_ BOOLEAN Kernel)
{
    std::vector<D3D10DDI_MIPINFO> Mips(Levels);
    D3D11DDIARG_CREATERESOURCE Create = {};
    DXGI_DDI_PRIMARY_DESC Primary = {};
    RxWarpResource *Part;
    HRESULT hr;

    for (UINT Level = 0; Level < Levels; Level++)
    {
        const D3DDDI_SURFACEINFO &Surface = Args->pSurfList[First + Level];

        Mips[Level].TexelWidth = Resource->IsBuffer() ? Surface.Width : (Surface.Width ? Surface.Width : 1);
        Mips[Level].TexelHeight = Surface.Height ? Surface.Height : 1;
        Mips[Level].TexelDepth = Surface.Depth ? Surface.Depth : 1;
        Mips[Level].PhysicalWidth = Mips[Level].TexelWidth;
        Mips[Level].PhysicalHeight = Mips[Level].TexelHeight;
        Mips[Level].PhysicalDepth = Mips[Level].TexelDepth;
    }

    Create.pMipInfoList = Mips.data();
    Create.ResourceDimension = Args->Flags.CubeMap ? D3D10DDIRESOURCE_TEXTURECUBE : Resource->Dimension;
    Create.Usage = D3D10_DDI_USAGE_DEFAULT;
    Create.Format = Resource->Dxgi;
    Create.SampleDesc.Count = Resource->SampleCount;
    Create.MipLevels = Levels;
    Create.ArraySize = Slices;
    if (Resource->IsBuffer())
    {
        Create.BindFlags = D3D10_DDI_BIND_VERTEX_BUFFER | D3D10_DDI_BIND_INDEX_BUFFER;
    }
    else
    {
        Create.BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE;
        if (Args->Flags.RenderTarget)
            Create.BindFlags |= D3D10_DDI_BIND_RENDER_TARGET;
        if (Args->Flags.ZBuffer)
            Create.BindFlags = D3D10_DDI_BIND_DEPTH_STENCIL;
    }
    if (Args->Flags.SharedResource)
        Create.MiscFlags |= D3D10_DDI_RESOURCE_MISC_SHARED;
    if (Args->Flags.Primary)
    {
        Primary.VidPnSourceId = Args->VidPnSourceId;
        Primary.ModeDesc.Width = Args->pSurfList[First].Width;
        Primary.ModeDesc.Height = Args->pSurfList[First].Height;
        Primary.ModeDesc.Format = Resource->Dxgi;
        Primary.ModeDesc.RefreshRate.Numerator = Args->RefreshRate.Numerator;
        Primary.ModeDesc.RefreshRate.Denominator = Args->RefreshRate.Denominator;
        Primary.ModeDesc.Rotation = (DXGI_DDI_MODE_ROTATION)Args->Rotation;
        Create.pPrimaryDesc = &Primary;
    }

    Part = new (std::nothrow) RxWarpResource();
    if (Part == nullptr)
        return E_OUTOFMEMORY;
    Resource->Parts.push_back(Part);
    hr = Part->Initialize(&Create);
    if (FAILED(hr))
        return hr;

    /* A system memory buffer is the runtime's memory itself */
    if (Resource->IsBuffer() && Resource->Pool == D3DDDIPOOL_SYSTEMMEM && Args->pSurfList[First].pSysMem != nullptr)
    {
        VirtualFree(Part->Memory, 0, MEM_RELEASE);
        Part->Memory = (BYTE *)Args->pSurfList[First].pSysMem;
        Part->MemorySize = Args->pSurfList[First].Width;
        Part->Locked = TRUE;
        return S_OK;
    }
    if (Kernel)
        return RxWarpAllocateForPresent(&Device->Backend, Part, &Create, Args->hResource);
    return S_OK;
}

static
VOID
RxWarp9DescribeViews(
    _Inout_ RxWarp9Resource *Resource)
{
    RxWarpView *Views[2] = { &Resource->Sampled, &Resource->SampledSrgb };

    for (RxWarpView *View : Views)
    {
        View->Resource = Resource->Parts.empty() ? nullptr : Resource->Parts[0];
        View->Format = Resource->Dxgi;
        View->Dimension = Resource->Flags.CubeMap ? D3D10DDIRESOURCE_TEXTURECUBE : Resource->Dimension;
        View->MipSlice = 0;
        View->MipCount = Resource->Levels;
        View->FirstSlice = 0;
        View->SliceCount = Resource->Faces;
        View->Mapping = Resource->Mapping;
    }
    switch (Resource->Dxgi)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            break;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
            break;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            break;
        case DXGI_FORMAT_BC1_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_BC1_UNORM_SRGB;
            break;
        case DXGI_FORMAT_BC2_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_BC2_UNORM_SRGB;
            break;
        case DXGI_FORMAT_BC3_UNORM:
            Resource->SampledSrgb.Format = DXGI_FORMAT_BC3_UNORM_SRGB;
            break;
        default:
            break;
    }
}

static
HRESULT
RxWarp9Create(
    _In_ RxWarp9Device *Device,
    _Inout_ D3DDDIARG_CREATERESOURCE2 *Args)
{
    RxWarp9Resource *Resource;
    const RX_WARP9_FORMAT *Format;
    BOOLEAN Buffer;
    BOOLEAN Kernel;
    HRESULT hr = S_OK;

    if (Args->pSurfList == nullptr || Args->SurfCount == 0)
        return E_INVALIDARG;

    Buffer = Args->Flags.VertexBuffer || Args->Flags.IndexBuffer || Args->Format == D3DDDIFMT_VERTEXDATA ||
             Args->Format == D3DDDIFMT_INDEX16 || Args->Format == D3DDDIFMT_INDEX32;
    Format = RxWarp9LookupFormat(Args->Format);
    if (!Buffer && Format == nullptr)
        return E_INVALIDARG;

    Resource = new (std::nothrow) RxWarp9Resource();
    if (Resource == nullptr)
        return E_OUTOFMEMORY;
    Resource->Format = Args->Format;
    Resource->Pool = Args->Pool;
    Resource->Flags = Args->Flags;
    Resource->RuntimeResource = Args->hResource;
    Resource->Width = Args->pSurfList[0].Width;
    Resource->Height = Args->pSurfList[0].Height;
    Resource->Depth = Args->pSurfList[0].Depth ? Args->pSurfList[0].Depth : 1;
    if (Format != nullptr && !Buffer)
    {
        Resource->Dxgi = Format->Dxgi;
        Resource->Mapping = Format->Mapping;
        Resource->SwapRedBlue = Format->SwapRedBlue;
    }
    if (Args->MultisampleType >= D3DDDIMULTISAMPLE_2_SAMPLES)
        Resource->SampleCount = (UINT)Args->MultisampleType;
    else if (Args->MultisampleType == D3DDDIMULTISAMPLE_NONMASKABLE)
        Resource->SampleCount = 4;
    if (Args->Pool == D3DDDIPOOL_SYSTEMMEM)
        Resource->System.assign(Args->pSurfList, Args->pSurfList + Args->SurfCount);

    /* Window presents read kernel allocations, so surfaces that can be presented live in one */
    Kernel = (!Resource->IsTexture() && (Args->Flags.RenderTarget || Args->Flags.Primary)) || Args->Flags.SharedResource;
    if (Args->Pool == D3DDDIPOOL_SYSTEMMEM)
        Kernel = FALSE;

    if (Buffer)
    {
        Resource->Dimension = D3D10DDIRESOURCE_BUFFER;
        hr = RxWarp9MakePart(Device, Resource, Args, 0, 1, 1, FALSE);
    }
    else if (Args->Flags.Volume)
    {
        Resource->Dimension = D3D10DDIRESOURCE_TEXTURE3D;
        Resource->Levels = Args->SurfCount;
        hr = RxWarp9MakePart(Device, Resource, Args, 0, Resource->Levels, 1, Kernel);
    }
    else if (Args->Flags.CubeMap)
    {
        Resource->Faces = 6;
        Resource->Levels = Args->SurfCount / 6;
        if (Resource->Levels == 0)
            hr = E_INVALIDARG;
        else
            hr = RxWarp9MakePart(Device, Resource, Args, 0, Resource->Levels, 6, Kernel);
    }
    else if (Args->Flags.Texture)
    {
        Resource->Levels = Args->SurfCount;
        hr = RxWarp9MakePart(Device, Resource, Args, 0, Resource->Levels, 1, Kernel);
    }
    else
    {
        /* Swap chains and other surface lists: every surface is a resource of its own */
        for (UINT Index = 0; Index < Args->SurfCount && SUCCEEDED(hr); Index++)
            hr = RxWarp9MakePart(Device, Resource, Args, Index, 1, 1, Kernel);
    }
    if (FAILED(hr))
    {
        RxWarp9ReleaseKernel(Device, Resource);
        delete Resource;
        return hr;
    }

    RxWarp9DescribeViews(Resource);
    Device->PullSystem(Resource);
    Args->hResource = Resource;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::CreateResource2(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATERESOURCE2 *Args)
{
    RxWarpLock Lock;

    return RxWarp9Create(RxWarp9DeviceFrom(Device), Args);
}

HRESULT
APIENTRY
RxWarp9Ddi::CreateResource(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CREATERESOURCE *Args)
{
    RxWarpLock Lock;
    D3DDDIARG_CREATERESOURCE2 Wide = {};
    HRESULT hr;

    memcpy(&Wide, Args, sizeof(*Args));
    hr = RxWarp9Create(RxWarp9DeviceFrom(Device), &Wide);
    Args->hResource = Wide.hResource;
    return hr;
}

/* A resource another process made: what its allocation's private data describes, presented into by handle */
HRESULT
APIENTRY
RxWarp9Ddi::OpenResource(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_OPENRESOURCE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Resource *Resource;
    RX_WARP_ALLOCATION_DATA Data = {};
    D3D10DDI_MIPINFO Mip = {};
    D3D11DDIARG_CREATERESOURCE Create = {};
    RxWarpResource *Part;
    HRESULT hr;

    if (Args->NumAllocations == 0 || Args->pOpenAllocationInfo == nullptr)
        return E_INVALIDARG;
    if (Args->pOpenAllocationInfo[0].PrivateDriverDataSize >= sizeof(Data) && Args->pOpenAllocationInfo[0].pPrivateDriverData != nullptr)
        memcpy(&Data, Args->pOpenAllocationInfo[0].pPrivateDriverData, sizeof(Data));
    if (Data.Width == 0 || Data.Height == 0)
    {
        Data.Width = 1;
        Data.Height = 1;
        Data.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    }

    Resource = new (std::nothrow) RxWarp9Resource();
    if (Resource == nullptr)
        return E_OUTOFMEMORY;
    Resource->Format = D3DDDIFMT_A8R8G8B8;
    Resource->Dxgi = (Data.Format == DXGI_FORMAT_B8G8R8X8_UNORM) ? DXGI_FORMAT_B8G8R8X8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    Resource->Flags.RenderTarget = 1;
    Resource->Flags.SharedResource = 1;
    Resource->Width = Data.Width;
    Resource->Height = Data.Height;
    Resource->RuntimeResource = Args->hResource;
    Resource->OpenedAllocation = Args->pOpenAllocationInfo[0].hAllocation;

    Mip.TexelWidth = Mip.PhysicalWidth = Data.Width;
    Mip.TexelHeight = Mip.PhysicalHeight = Data.Height;
    Mip.TexelDepth = Mip.PhysicalDepth = 1;
    Create.pMipInfoList = &Mip;
    Create.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    Create.Format = Resource->Dxgi;
    Create.BindFlags = D3D10_DDI_BIND_RENDER_TARGET | D3D10_DDI_BIND_SHADER_RESOURCE;
    Create.SampleDesc.Count = 1;
    Create.MipLevels = 1;
    Create.ArraySize = 1;
    Part = new (std::nothrow) RxWarpResource();
    if (Part == nullptr)
    {
        delete Resource;
        return E_OUTOFMEMORY;
    }
    Resource->Parts.push_back(Part);
    hr = Part->Initialize(&Create);
    if (FAILED(hr))
    {
        delete Resource;
        return hr;
    }
    UNREFERENCED_PARAMETER(This);
    RxWarp9DescribeViews(Resource);
    Args->hResource = Resource;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::DestroyResource(
    _In_ HANDLE Device,
    _In_ HANDLE Resource)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Resource *Object = RxWarp9ResourceFrom(Resource);

    if (Object == nullptr)
        return S_OK;
    This->ForgetResource(Object);
    RxWarp9ReleaseKernel(This, Object);
    for (RxWarpResource *Part : Object->Parts)
    {
        /* Memory the runtime owns is not ours to free */
        if (Part->Locked)
            Part->Memory = nullptr;
    }
    delete Object;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::Lock(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_LOCK *Args)
{
    RxWarpLock Lock;
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);
    RxWarpResource *Part;
    RX_WARP_SUBRESOURCE *Sub;
    UINT Index;
    BYTE *Data;

    UNREFERENCED_PARAMETER(Device);
    if (Resource == nullptr)
        return E_INVALIDARG;
    if (Args->Flags.NotifyOnly)
        return S_OK;
    Part = Resource->Locate(Args->SubResourceIndex, &Index);
    if (Part == nullptr || (Sub = Part->Subresource(Index)) == nullptr || Part->Memory == nullptr)
        return E_INVALIDARG;

    Data = Part->Data(Index);
    if (Resource->IsBuffer())
    {
        if (Args->Flags.RangeValid)
            Data += Args->Range.Offset;
        Args->pSurfData = Data;
        Args->Pitch = Sub->RowPitch;
        Args->SlicePitch = Sub->DepthPitch;
        return S_OK;
    }
    if (Args->Flags.AreaValid)
    {
        Data += (SIZE_T)RxWarpFormatRows(Part->Format, (UINT)Args->Area.top) * Sub->RowPitch +
                RxWarpFormatRowBytes(Part->Format, (UINT)Args->Area.left);
    }
    else if (Args->Flags.BoxValid)
    {
        Data += (SIZE_T)Args->Box.Front * Sub->DepthPitch + (SIZE_T)RxWarpFormatRows(Part->Format, Args->Box.Top) * Sub->RowPitch +
                RxWarpFormatRowBytes(Part->Format, Args->Box.Left);
    }
    Args->pSurfData = Data;
    Args->Pitch = Sub->RowPitch;
    Args->SlicePitch = Sub->DepthPitch;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::Unlock(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_UNLOCK *Args)
{
    /* Work finishes inside each call, so the memory handed out is always current */
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}

/* Stretches and converts a rectangle between surfaces; equal sizes and formats are plain copies */
HRESULT
APIENTRY
RxWarp9Ddi::Blt(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_BLT *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Resource *Source = RxWarp9ResourceFrom(Args->hSrcResource);
    RxWarp9Resource *Target = RxWarp9ResourceFrom(Args->hDstResource);
    RxWarpResource *From;
    RxWarpResource *To;
    UINT FromIndex;
    UINT ToIndex;
    LONG SourceWidth;
    LONG SourceHeight;
    LONG TargetWidth;
    LONG TargetHeight;
    RxWarpResource *Resolved = nullptr;

    if (Source == nullptr || Target == nullptr)
        return E_INVALIDARG;
    From = Source->Locate(Args->SrcSubResourceIndex, &FromIndex);
    To = Target->Locate(Args->DstSubResourceIndex, &ToIndex);
    if (From == nullptr || To == nullptr)
        return E_INVALIDARG;
    This->PullSystem(Source);

    SourceWidth = Args->SrcRect.right - Args->SrcRect.left;
    SourceHeight = Args->SrcRect.bottom - Args->SrcRect.top;
    TargetWidth = Args->DstRect.right - Args->DstRect.left;
    TargetHeight = Args->DstRect.bottom - Args->DstRect.top;
    if (SourceWidth <= 0 || SourceHeight <= 0 || TargetWidth <= 0 || TargetHeight <= 0)
        return S_OK;

    /* A multisampled source resolves first, into a single sample copy */
    if (From->SampleCount > 1)
    {
        Resolved = RxWarp9Resolve(From, FromIndex);
        if (Resolved == nullptr)
            return E_OUTOFMEMORY;
        From = Resolved;
        FromIndex = 0;
    }

    if (From->Format == To->Format && SourceWidth == TargetWidth && SourceHeight == TargetHeight &&
        Source->Mapping == Target->Mapping && Source->SwapRedBlue == Target->SwapRedBlue &&
        !Args->Flags.MirrorLeftRight && !Args->Flags.MirrorUpDown && To->SampleCount == 1)
    {
        RxWarp9CopyRegion(To, ToIndex, Args->DstRect.left, Args->DstRect.top, 0, From, FromIndex, Args->SrcRect.left,
                          Args->SrcRect.top, 0, SourceWidth, SourceHeight, 1);
    }
    else
    {
        RX_WARP_SUBRESOURCE *Out = To->Subresource(ToIndex);
        RX_WARP_SUBRESOURCE *In = From->Subresource(FromIndex);
        BOOLEAN Linear = Args->Flags.Linear && (SourceWidth != TargetWidth || SourceHeight != TargetHeight);

        for (LONG Y = 0; Y < TargetHeight; Y++)
        {
            LONG Ty = Args->DstRect.top + Y;

            if (Ty < 0 || (UINT)Ty >= Out->Height)
                continue;
            for (LONG X = 0; X < TargetWidth; X++)
            {
                LONG Tx = Args->DstRect.left + X;
                LONG Mx = Args->Flags.MirrorLeftRight ? TargetWidth - 1 - X : X;
                LONG My = Args->Flags.MirrorUpDown ? TargetHeight - 1 - Y : Y;
                FLOAT Color[4] = {};

                if (Tx < 0 || (UINT)Tx >= Out->Width)
                    continue;
                if (Linear)
                {
                    FLOAT Fx = ((FLOAT)Mx + 0.5f) * SourceWidth / TargetWidth - 0.5f + Args->SrcRect.left;
                    FLOAT Fy = ((FLOAT)My + 0.5f) * SourceHeight / TargetHeight - 0.5f + Args->SrcRect.top;
                    LONG X0 = (LONG)floorf(Fx);
                    LONG Y0 = (LONG)floorf(Fy);
                    FLOAT Wx = Fx - X0;
                    FLOAT Wy = Fy - Y0;

                    for (UINT Corner = 0; Corner < 4; Corner++)
                    {
                        LONG Sx = X0 + (LONG)(Corner & 1);
                        LONG Sy = Y0 + (LONG)(Corner >> 1);
                        FLOAT Weight = ((Corner & 1) ? Wx : 1.0f - Wx) * ((Corner >> 1) ? Wy : 1.0f - Wy);
                        FLOAT Texel[4];

                        Sx = (Sx < Args->SrcRect.left) ? Args->SrcRect.left : (Sx >= Args->SrcRect.right) ? Args->SrcRect.right - 1 : Sx;
                        Sy = (Sy < Args->SrcRect.top) ? Args->SrcRect.top : (Sy >= Args->SrcRect.bottom) ? Args->SrcRect.bottom - 1 : Sy;
                        if (!RxWarp9ReadTexel(Source, From, FromIndex, (UINT)Sx, (UINT)Sy, 0, Texel))
                            continue;
                        for (UINT Component = 0; Component < 4; Component++)
                            Color[Component] += Texel[Component] * Weight;
                    }
                }
                else
                {
                    LONG Sx = Args->SrcRect.left + (LONG)(((LONGLONG)Mx * SourceWidth) / TargetWidth);
                    LONG Sy = Args->SrcRect.top + (LONG)(((LONGLONG)My * SourceHeight) / TargetHeight);

                    if (Sx < 0 || Sy < 0 || (UINT)Sx >= In->Width || (UINT)Sy >= In->Height)
                        continue;
                    RxWarp9ReadTexel(Source, From, FromIndex, (UINT)Sx, (UINT)Sy, 0, Color);
                }
                RxWarp9WriteTexel(Target, To, ToIndex, (UINT)Tx, (UINT)Ty, 0, Color);
            }
        }
    }
    delete Resolved;
    This->PushSystem(Target);
    return S_OK;
}

static
VOID
RxWarp9ColorFromArgb(
    _In_ UINT Argb,
    _Out_writes_(4) FLOAT *Color)
{
    Color[0] = (FLOAT)((Argb >> 16) & 0xFF) / 255.0f;
    Color[1] = (FLOAT)((Argb >> 8) & 0xFF) / 255.0f;
    Color[2] = (FLOAT)(Argb & 0xFF) / 255.0f;
    Color[3] = (FLOAT)(Argb >> 24) / 255.0f;
}

/* Fills rectangles of one subresource with a color given in the resource's own channel order */
static
VOID
RxWarp9FillColor(
    _In_ RxWarp9Resource *Resource,
    _In_ RxWarpResource *Part,
    _In_ UINT Subresource,
    _In_reads_(4) const FLOAT *Color,
    _In_reads_(Count) const RECT *Rects,
    _In_ UINT Count)
{
    RxWarpView View;
    FLOAT Stored[4] = { Color[0], Color[1], Color[2], Color[3] };
    BYTE Element[16] = {};
    UINT Slices = Part->ArraySize;

    if (Resource->SwapRedBlue)
    {
        Stored[0] = Color[2];
        Stored[2] = Color[0];
    }
    if (!RxWarpEncodeColor(Part->Format, Stored, Element))
        return;
    View.Resource = Part;
    View.Format = Part->Format;
    View.Dimension = (Part->Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? D3D10DDIRESOURCE_TEXTURE3D : D3D10DDIRESOURCE_TEXTURE2D;
    View.MipSlice = Subresource % Part->MipLevels;
    View.FirstSlice = (Slices > 1) ? Subresource / Part->MipLevels : 0;
    View.SliceCount = 1;
    RxWarpFillView(&View, Element, RxWarpAllBitsMask(), reinterpret_cast<const D3D10_DDI_RECT *>(Rects), Count);
}

HRESULT
APIENTRY
RxWarp9Ddi::ColorFill(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_COLORFILL *Args)
{
    RxWarpLock Lock;
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);
    RxWarpResource *Part;
    FLOAT Color[4];
    UINT Index;

    UNREFERENCED_PARAMETER(Device);
    if (Resource == nullptr || (Part = Resource->Locate(Args->SubResourceIndex, &Index)) == nullptr)
        return E_INVALIDARG;
    RxWarp9ColorFromArgb(Args->Color, Color);
    RxWarp9FillColor(Resource, Part, Index, Color, &Args->DstRect, 1);
    return S_OK;
}

static
VOID
RxWarp9FillDepth(
    _In_ RxWarpResource *Part,
    _In_ UINT Subresource,
    _In_ UINT Flags,
    _In_ FLOAT Depth,
    _In_ UINT8 Stencil,
    _In_reads_(Count) const RECT *Rects,
    _In_ UINT Count)
{
    RxWarpView View;

    View.Resource = Part;
    View.Format = Part->Format;
    View.Dimension = D3D10DDIRESOURCE_TEXTURE2D;
    View.MipSlice = Subresource % Part->MipLevels;
    View.FirstSlice = Subresource / Part->MipLevels;
    View.SliceCount = 1;
    RxWarpClearDepthStencil(&View, Flags, Depth, Stencil, reinterpret_cast<const D3D10_DDI_RECT *>(Rects), Count);
}

/* The value is in the Direct3D 9 layout of the format: depth above the stencil bits */
HRESULT
APIENTRY
RxWarp9Ddi::DepthFill(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DEPTHFILL *Args)
{
    RxWarpLock Lock;
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);
    RxWarpResource *Part;
    FLOAT Depth;
    UINT8 Stencil = 0;
    UINT Index;
    UINT Flags = 1;

    UNREFERENCED_PARAMETER(Device);
    if (Resource == nullptr || (Part = Resource->Locate(Args->SubResourceIndex, &Index)) == nullptr)
        return E_INVALIDARG;
    switch (Part->Format)
    {
        case DXGI_FORMAT_D16_UNORM:
            Depth = (FLOAT)(Args->Depth & 0xFFFF) / 65535.0f;
            break;
        case DXGI_FORMAT_D32_FLOAT:
            memcpy(&Depth, &Args->Depth, sizeof(Depth));
            break;
        default:
            Depth = (FLOAT)(Args->Depth >> 8) / 16777215.0f;
            Stencil = (UINT8)(Args->Depth & 0xFF);
            Flags |= 2;
            break;
    }
    RxWarp9FillDepth(Part, Index, Flags, Depth, Stencil, &Args->DstRect, 1);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::Clear(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_CLEAR *Args,
    _In_ UINT Count,
    _In_ const RECT *Rects)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    std::vector<RECT> Areas;
    RECT Whole;

    if (Count == 0 || Rects == nullptr)
    {
        Whole.left = (LONG)This->Viewport.X;
        Whole.top = (LONG)This->Viewport.Y;
        Whole.right = (LONG)(This->Viewport.X + This->Viewport.Width);
        Whole.bottom = (LONG)(This->Viewport.Y + This->Viewport.Height);
        Rects = &Whole;
        Count = 1;
    }
    for (UINT Index = 0; Index < Count; Index++)
    {
        RECT Area = Rects[Index];

        if (This->RenderStates[D3DRS_SCISSORTESTENABLE] && !IntersectRect(&Area, &Area, &This->Scissor))
            continue;
        Areas.push_back(Area);
    }
    if (Areas.empty())
        return S_OK;

    if (Args->Flags & D3DCLEAR_TARGET)
    {
        FLOAT Color[4];

        RxWarp9ColorFromArgb(Args->FillColor, Color);
        for (UINT Target = 0; Target < RxWarp9Targets; Target++)
        {
            RX_WARP9_TARGET &Bound = This->Targets[Target];
            RxWarpResource *Part;
            UINT Index;

            if (Bound.Resource == nullptr || (Part = Bound.Resource->Locate(Bound.Subresource, &Index)) == nullptr)
                continue;
            RxWarp9FillColor(Bound.Resource, Part, Index, Color, Areas.data(), (UINT)Areas.size());
        }
    }
    if ((Args->Flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && This->DepthBuffer != nullptr && !This->DepthBuffer->Parts.empty())
    {
        UINT Flags = 0;

        if (Args->Flags & D3DCLEAR_ZBUFFER)
            Flags |= 1;
        if (Args->Flags & D3DCLEAR_STENCIL)
            Flags |= 2;
        RxWarp9FillDepth(This->DepthBuffer->Parts[0], 0, Flags, Args->FillDepth, (UINT8)Args->FillStencil, Areas.data(),
                         (UINT)Areas.size());
    }
    return S_OK;
}

/* Texture updates name a region of the source level matching the target's top; every lower level follows */
static
HRESULT
RxWarp9UpdateLevels(
    _In_ RxWarp9Device *Device,
    _In_ RxWarp9Resource *Target,
    _In_ RxWarp9Resource *Source,
    _In_ UINT Face,
    _In_ UINT ToX,
    _In_ UINT ToY,
    _In_ UINT ToZ,
    _In_ const D3DDDIBOX *Box)
{
    RxWarpResource *To;
    RxWarpResource *From;
    UINT Skip = 0;

    if (Target == nullptr || Source == nullptr || Target->Parts.empty() || Source->Parts.empty())
        return E_INVALIDARG;
    To = Target->Parts[0];
    From = Source->Parts[0];
    Device->PullSystem(Source);

    /* The source may have more levels on top; the copy starts where the sizes meet */
    while (Skip < From->MipLevels && From->Subresource(Skip)->Width > To->Subresources[0].Width)
        Skip++;

    for (UINT Level = 0; Level < To->MipLevels && Level + Skip < From->MipLevels; Level++)
    {
        UINT Left = Box->Left >> Level;
        UINT Top = Box->Top >> Level;
        UINT Front = Box->Front >> Level;
        UINT Right = (Box->Right + (1u << Level) - 1) >> Level;
        UINT Bottom = (Box->Bottom + (1u << Level) - 1) >> Level;
        UINT Back = (Box->Back + (1u << Level) - 1) >> Level;
        UINT Block = RxWarpFormatBlockWidth(From->Format);

        if (Block > 1)
        {
            Left &= ~(Block - 1);
            Top &= ~(Block - 1);
        }
        if (Right <= Left)
            Right = Left + 1;
        if (Bottom <= Top)
            Bottom = Top + 1;
        if (Back <= Front)
            Back = Front + 1;
        RxWarp9CopyRegion(To, Face * To->MipLevels + Level, ToX >> Level, ToY >> Level, ToZ >> Level, From,
                          Face * From->MipLevels + Level + Skip, Left, Top, Front, Right - Left, Bottom - Top, Back - Front);
    }
    Device->PushSystem(Target);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::TexBlt1(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_TEXBLT1 *Args)
{
    RxWarpLock Lock;
    D3DDDIBOX Box;

    Box.Left = (UINT)Args->SrcRect.left;
    Box.Top = (UINT)Args->SrcRect.top;
    Box.Right = (UINT)Args->SrcRect.right;
    Box.Bottom = (UINT)Args->SrcRect.bottom;
    Box.Front = 0;
    Box.Back = 1;
    return RxWarp9UpdateLevels(RxWarp9DeviceFrom(Device), RxWarp9ResourceFrom(Args->hDstResource),
                               RxWarp9ResourceFrom(Args->hSrcResource), Args->CubeMapFace, (UINT)Args->DstPoint.x,
                               (UINT)Args->DstPoint.y, 0, &Box);
}

HRESULT
APIENTRY
RxWarp9Ddi::TexBlt(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_TEXBLT *Args)
{
    D3DDDIARG_TEXBLT1 Wide = {};

    memcpy(&Wide, Args, sizeof(*Args));
    return TexBlt1(Device, &Wide);
}

HRESULT
APIENTRY
RxWarp9Ddi::VolBlt1(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_VOLUMEBLT1 *Args)
{
    RxWarpLock Lock;

    return RxWarp9UpdateLevels(RxWarp9DeviceFrom(Device), RxWarp9ResourceFrom(Args->hDstResource),
                               RxWarp9ResourceFrom(Args->hSrcResource), 0, Args->DstX, Args->DstY, Args->DstZ, &Args->SrcBox);
}

HRESULT
APIENTRY
RxWarp9Ddi::VolBlt(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_VOLUMEBLT *Args)
{
    D3DDDIARG_VOLUMEBLT1 Wide = {};

    memcpy(&Wide, Args, sizeof(*Args));
    return VolBlt1(Device, &Wide);
}

HRESULT
APIENTRY
RxWarp9Ddi::BufBlt1(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_BUFFERBLT1 *Args)
{
    RxWarpLock Lock;
    RxWarp9Resource *Target = RxWarp9ResourceFrom(Args->hDstResource);
    RxWarp9Resource *Source = RxWarp9ResourceFrom(Args->hSrcResource);
    RxWarpResource *To;
    RxWarpResource *From;
    SIZE_T Size = Args->SrcRange.Size;

    UNREFERENCED_PARAMETER(Device);
    if (Target == nullptr || Source == nullptr || Target->Parts.empty() || Source->Parts.empty())
        return E_INVALIDARG;
    To = Target->Parts[0];
    From = Source->Parts[0];
    if (To->Memory == nullptr || From->Memory == nullptr || Args->SrcRange.Offset >= From->MemorySize || Args->Offset >= To->MemorySize)
        return S_OK;
    if (Size > From->MemorySize - Args->SrcRange.Offset)
        Size = From->MemorySize - Args->SrcRange.Offset;
    if (Size > To->MemorySize - Args->Offset)
        Size = To->MemorySize - Args->Offset;
    memmove(To->Memory + Args->Offset, From->Memory + Args->SrcRange.Offset, Size);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::BufBlt(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_BUFFERBLT *Args)
{
    D3DDDIARG_BUFFERBLT1 Wide = {};

    memcpy(&Wide, Args, sizeof(*Args));
    return BufBlt1(Device, &Wide);
}

HRESULT
APIENTRY
RxWarp9Ddi::UpdateSubresourceUP(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_UPDATESUBRESOURCEUP *Args)
{
    RxWarpLock Lock;
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);
    RxWarpResource *Part;
    RX_WARP_SUBRESOURCE *Sub;
    UINT Index;
    UINT Left = 0;
    UINT Top = 0;
    UINT Front = 0;
    UINT Right;
    UINT Bottom;
    UINT Back;
    UINT Rows;
    UINT Bytes;

    UNREFERENCED_PARAMETER(Device);
    if (Resource == nullptr || Args->pSysMemUP == nullptr || (Part = Resource->Locate(Args->SubResourceIndex, &Index)) == nullptr ||
        (Sub = Part->Subresource(Index)) == nullptr)
    {
        return E_INVALIDARG;
    }
    Right = Sub->Width;
    Bottom = Sub->Height;
    Back = Sub->Depth;
    if (Args->Flags.BoxValid)
    {
        Left = Args->DstBox.Left;
        Top = Args->DstBox.Top;
        Front = Args->DstBox.Front;
        Right = (Args->DstBox.Right < Right) ? Args->DstBox.Right : Right;
        Bottom = (Args->DstBox.Bottom < Bottom) ? Args->DstBox.Bottom : Bottom;
        Back = (Args->DstBox.Back < Back) ? Args->DstBox.Back : Back;
    }
    if (Right <= Left || Bottom <= Top || Back <= Front)
        return S_OK;

    if (Resource->IsBuffer())
    {
        memcpy(Part->Memory + Left, Args->pSysMemUP, Right - Left);
        return S_OK;
    }
    Rows = RxWarpFormatRows(Part->Format, Bottom - Top);
    Bytes = RxWarpFormatRowBytes(Part->Format, Right - Left);
    for (UINT Z = 0; Z < Back - Front; Z++)
    {
        for (UINT Row = 0; Row < Rows; Row++)
        {
            memcpy(Part->Data(Index) + (SIZE_T)(Front + Z) * Sub->DepthPitch +
                       (SIZE_T)(RxWarpFormatRows(Part->Format, Top) + Row) * Sub->RowPitch + RxWarpFormatRowBytes(Part->Format, Left),
                   static_cast<const BYTE *>(Args->pSysMemUP) + (SIZE_T)Z * Args->DepthPitch + (SIZE_T)Row * Args->RowPitch, Bytes);
        }
    }
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::GenerateMipSubLevels(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_GENERATEMIPSUBLEVELS *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);
    RxWarpDevice *Backend = &This->Backend;
    RxWarpView *View;
    D3D10DDI_HDEVICE DeviceHandle;
    D3D10DDI_HSHADERRESOURCEVIEW ViewHandle;

    if (Resource == nullptr || Resource->Parts.empty())
        return E_INVALIDARG;
    View = &Resource->Sampled;
    DeviceHandle.pDrvPrivate = &Backend;
    ViewHandle.pDrvPrivate = &View;
    RxWarpDdi::GenMips(DeviceHandle, ViewHandle);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPriority(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETPRIORITY *Args)
{
    RxWarp9Resource *Resource = RxWarp9ResourceFrom(Args->hResource);

    UNREFERENCED_PARAMETER(Device);
    if (Resource != nullptr)
        Resource->Priority = Args->Priority;
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::QueryResourceResidency(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_QUERYRESOURCERESIDENCY *Args)
{
    /* Everything lives in system memory, which is always resident */
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::Discard(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_DISCARD *Args)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::OfferResources(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_OFFERRESOURCES *Args)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::ReclaimResources(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_RECLAIMRESOURCES *Args)
{
    /* Offered resources keep their memory, so nothing comes back discarded */
    UNREFERENCED_PARAMETER(Device);
    if (Args->pDiscarded != nullptr)
    {
        for (UINT Index = 0; Index < Args->Resources; Index++)
            Args->pDiscarded[Index] = FALSE;
    }
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::UpdatePalette(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_UPDATEPALETTE *Args,
    _In_ const PALETTEENTRY *Entries)
{
    /* Palettized formats are stored but never sampled through their palette */
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    UNREFERENCED_PARAMETER(Entries);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetPalette(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETPALETTE *Args)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}
