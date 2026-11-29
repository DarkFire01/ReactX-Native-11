/*
 * PROJECT:     ReactX Direct3D 11 runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What the ReactX dxgi.dll needs from a device to back a swapchain
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "textures.hpp"

#include <memory>

/* A shared surface opened as a present destination; the swapchain holds it by IUnknown */
class RxPresentTarget final : public IUnknown
{
public:
    static constexpr GUID PrivateId = { 0x8e1f4b62, 0x37ad, 0x4c19, { 0xa5, 0x70, 0xd2, 0x6b, 0x08, 0xe9, 0x41, 0x3c } };

    explicit RxPresentTarget(
        _In_ RxDevice& Owner)
        : Device(Owner),
          Resource(new (std::nothrow) DdiResource(Owner))
    {
        Device.AddRef();
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (riid == PrivateId)
        {
            *ppvObject = this;
            return S_OK;
        }

        if (riid == __uuidof(IUnknown))
        {
            *ppvObject = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    _Ret_maybenull_
    DdiResource*
    GetResource()
    {
        return Resource.get();
    }

    /* What the opener of the surface described it as */
    RxSharedTextureRecord Record = {};

private:
    ~RxPresentTarget()
    {
        /* The resource goes before the device it was opened on */
        Resource.reset();
        Device.Release();
    }

    LONG RefCount = 1;
    RxDevice& Device;
    std::unique_ptr<DdiResource> Resource;
};

/* Initial and largest count of the device's present limit semaphore */
constexpr UINT RxPresentLimitMaximum = 16;

/* What a flip fence is created with: shared by NT handle, never touched by the GPU */
constexpr UINT RxFlipFenceFlags = 0x80000083;

static
UINT
RxBindFlagsForUsage(
    _In_ DXGI_USAGE Usage)
{
    UINT BindFlags = 0;

    if (Usage & DXGI_USAGE_RENDER_TARGET_OUTPUT)
        BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (Usage & DXGI_USAGE_SHADER_INPUT)
        BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (Usage & DXGI_USAGE_UNORDERED_ACCESS)
        BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

    return BindFlags;
}

/* Drivers on the DXGI 1.2 DDI or later may fill only Present1, which takes the same present as a surface list */
static
HRESULT
RxDriverPresent(
    _In_ RxDevice& Device,
    _In_ DXGI_DDI_ARG_PRESENT* Args)
{
    DXGI1_6_1_DDI_ARG_PRESENT Present1 = {};
    DXGI_DDI_ARG_PRESENTSURFACE Surface = {};

    if (Device.GetDxgiFuncs().pfnPresent != nullptr)
        return Device.GetDxgiFuncs().pfnPresent(Args);
    if (Device.GetDxgiFuncs().pfnPresent1 == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    Surface.hSurface = Args->hSurfaceToPresent;
    Surface.SubResourceIndex = Args->SrcSubResourceIndex;
    Present1.hDevice = Args->hDevice;
    Present1.phSurfacesToPresent = &Surface;
    Present1.SurfacesToPresent = 1;
    Present1.hDstResource = Args->hDstResource;
    Present1.DstSubResourceIndex = Args->DstSubResourceIndex;
    Present1.pDXGIContext = Args->pDXGIContext;
    Present1.Flags = Args->Flags;
    Present1.FlipInterval = Args->FlipInterval;
    Present1.RotationHint = DXGI_DDI_MODE_ROTATION_IDENTITY;
    return Device.GetDxgiFuncs().pfnPresent1(&Present1);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    return Device.QueryInterface(riid, ppvObject);
}

ULONG
STDMETHODCALLTYPE
RxPresentBridge::AddRef(VOID)
{
    return Device.AddRef();
}

ULONG
STDMETHODCALLTYPE
RxPresentBridge::Release(VOID)
{
    return Device.Release();
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::GetAdapterLuid(
    _Out_ LUID* Luid)
{
    *Luid = Device.GetAdapter().GetLuid();
    return S_OK;
}

RxSharedTextureRecord
RxMakeCompositorRecord(
    _In_ const D3D11_TEXTURE2D_DESC& Desc)
{
    RxSharedTextureRecord Record = {};

    Record.Size = sizeof(Record);
    Record.Version = RxSharedRecordVersion;
    Record.Width = Desc.Width;
    Record.Height = Desc.Height;
    Record.Format = Desc.Format;
    memcpy(Record.Constants, RxSharedRecordConstants, sizeof(Record.Constants));
    Record.Constants[RxSharedRecordArraySizeIndex] = Desc.ArraySize;
    Record.Dimension = D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    Record.Desc = Desc;
    Record.Desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    Record.Desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    return Record;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::CreatePresentBuffer(
    _In_ const DXGI_SWAP_CHAIN_DESC1* Desc,
    _In_ IUnknown* Parent,
    _COM_Outptr_ IUnknown** Buffer)
{
    D3D11_TEXTURE2D_DESC TextureDesc = {};
    const RxSharedTextureRecord* SharedRecord = nullptr;
    RxSharedTextureRecord Record = {};
    UINT BindFlags = D3D10_DDI_BIND_PRESENT;
    RxTexture2D* Texture;
    UINT MiscFlags = 0;
    HRESULT hr;

    *Buffer = nullptr;

    TextureDesc.Width = Desc->Width;
    TextureDesc.Height = Desc->Height;
    /* A stereo buffer holds one slice per eye */
    TextureDesc.MipLevels = 1;
    TextureDesc.ArraySize = Desc->Stereo ? 2 : 1;
    TextureDesc.Format = Desc->Format;
    TextureDesc.SampleDesc = Desc->SampleDesc;
    TextureDesc.Usage = D3D11_USAGE_DEFAULT;
    TextureDesc.BindFlags = RxBindFlagsForUsage(Desc->BufferUsage);

    /* Discard effects promise the contents are gone after a present; the driver can use that */
    if (Desc->SwapEffect == DXGI_SWAP_EFFECT_DISCARD || Desc->SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD)
        MiscFlags |= D3D10_DDI_RESOURCE_MISC_DISCARD_ON_PRESENT;

    /* Flip model buffers are read by the compositor straight from the swapchain */
    if (Desc->SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL || Desc->SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD)
    {
        Record = RxMakeCompositorRecord(TextureDesc);
        SharedRecord = &Record;
        MiscFlags |= D3D10_DDI_RESOURCE_MISC_SHARED;
        BindFlags |= D3D10_DDI_BIND_SHADER_RESOURCE;
    }

    hr = RxTexture2D::Create(Device, TextureDesc, nullptr, &Texture, BindFlags, MiscFlags, SharedRecord);
    if (FAILED(hr))
        return hr;

    Texture->GetDxgiSurface().SetUsage(Desc->BufferUsage | DXGI_USAGE_BACK_BUFFER);
    Texture->GetDxgiSurface().SetParent(Parent);
    *Buffer = static_cast<ID3D11Texture2D*>(Texture);
    return S_OK;
}

VOID
STDMETHODCALLTYPE
RxPresentBridge::DetachPresentBuffer(
    _In_ IUnknown* Buffer)
{
    RxTexture2D* Texture = RxUnwrap<RxTexture2D>(Buffer);

    if (Texture != nullptr)
        Texture->GetDxgiSurface().SetParent(nullptr);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::OpenPresentTarget(
    _In_ HANDLE SharedHandle,
    _COM_Outptr_ IUnknown** Target)
{
    RxPresentTarget* Opened;
    HRESULT hr;

    *Target = nullptr;

    Opened = new (std::nothrow) RxPresentTarget(Device);
    if (Opened == nullptr)
        return E_OUTOFMEMORY;

    hr = Opened->GetResource() ? Opened->GetResource()->OpenShared((D3DKMT_HANDLE)(ULONG_PTR)SharedHandle, &Opened->Record)
                               : E_OUTOFMEMORY;
    if (FAILED(hr))
    {
        Opened->Release();
        return hr;
    }

    *Target = Opened;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::SubmitPresent(
    _In_ IUnknown* Buffer,
    _In_opt_ IUnknown* Target,
    _In_ RxPresentContext* Context)
{
    RxTexture2D* Source = RxUnwrap<RxTexture2D>(Buffer);
    RxPresentTarget* Destination = RxUnwrap<RxPresentTarget>(Target);
    DXGI_DDI_ARG_PRESENT Args = {};
    HRESULT hr;

    if (Source == nullptr || (Target != nullptr && Destination == nullptr))
        return DXGI_ERROR_INVALID_CALL;

    /* Not every KMD's present blt writes a destination that is not a primary, so a copy the
       shape allows is done first and the present only tells the kernel about the frame */
    if (Destination != nullptr && Destination->GetResource() != nullptr)
    {
        D3D11_TEXTURE2D_DESC SourceDesc;

        Source->GetDesc(&SourceDesc);
        if (SourceDesc.Width == Destination->Record.Width && SourceDesc.Height == Destination->Record.Height &&
            SourceDesc.Format == Destination->Record.Format && SourceDesc.SampleDesc.Count == 1)
        {
            Device.GetDeviceFuncs().pfnResourceCopy(Device.GetDriverDevice(), Destination->GetResource()->GetHandle(),
                                                    Source->GetDdiResource().GetHandle());
            Device.FlushDriver(0);
        }
    }

    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.hSurfaceToPresent = (DXGI_DDI_HRESOURCE)Source->GetDdiResource().GetHandle().pDrvPrivate;
    Args.SrcSubResourceIndex = 0;
    Args.hDstResource = Destination ? (DXGI_DDI_HRESOURCE)Destination->GetResource()->GetHandle().pDrvPrivate : 0;
    Args.DstSubResourceIndex = 0;
    Args.pDXGIContext = Context;
    Args.Flags.Blt = 1;
    Args.FlipInterval = DXGI_DDI_FLIP_INTERVAL_IMMEDIATE;

    hr = RxDriverPresent(Device, &Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"UMD Present failed 0x%08lX", hr);

    return RxApiResult(hr);
}

D3DKMT_HANDLE
STDMETHODCALLTYPE
RxPresentBridge::GetKernelDevice()
{
    return Device.GetKmDevice();
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::CreatePrimaryBuffer(
    _In_ const DXGI_SWAP_CHAIN_DESC1* Desc,
    _In_ const DXGI_DDI_PRIMARY_DESC* PrimaryDesc,
    _In_ IUnknown* Parent,
    _COM_Outptr_ IUnknown** Buffer)
{
    D3D11_TEXTURE2D_DESC TextureDesc = {};
    RxTexture2D* Texture;
    HRESULT hr;

    *Buffer = nullptr;

    TextureDesc.Width = Desc->Width;
    TextureDesc.Height = Desc->Height;
    TextureDesc.MipLevels = 1;
    TextureDesc.ArraySize = Desc->Stereo ? 2 : 1;
    TextureDesc.Format = Desc->Format;
    TextureDesc.SampleDesc = Desc->SampleDesc;
    TextureDesc.Usage = D3D11_USAGE_DEFAULT;
    TextureDesc.BindFlags = RxBindFlagsForUsage(Desc->BufferUsage);

    hr = RxTexture2D::Create(Device, TextureDesc, nullptr, &Texture, D3D10_DDI_BIND_PRESENT, 0, nullptr, PrimaryDesc);
    if (FAILED(hr))
        return hr;

    Texture->GetDxgiSurface().SetUsage(Desc->BufferUsage | DXGI_USAGE_BACK_BUFFER);
    Texture->GetDxgiSurface().SetParent(Parent);
    *Buffer = static_cast<ID3D11Texture2D*>(Texture);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::SetDisplaySurface(
    _In_ IUnknown* Buffer)
{
    RxTexture2D* Primary = RxUnwrap<RxTexture2D>(Buffer);
    DXGI_DDI_ARG_SETDISPLAYMODE Args = {};
    HRESULT hr;

    if (Primary == nullptr || !Primary->GetDdiResource().GetIsPrimary())
        return DXGI_ERROR_INVALID_CALL;

    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.hResource = (DXGI_DDI_HRESOURCE)Primary->GetDdiResource().GetHandle().pDrvPrivate;
    Args.SubResourceIndex = 0;

    hr = Device.GetDxgiFuncs().pfnSetDisplayMode(&Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"UMD SetDisplayMode failed 0x%08lX", hr);

    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::PresentPrimary(
    _In_ IUnknown* Buffer,
    _In_ UINT FlipInterval,
    _In_ RxPresentContext* Context)
{
    RxTexture2D* Source = RxUnwrap<RxTexture2D>(Buffer);
    DXGI_DDI_ARG_PRESENT Args = {};
    HRESULT hr;

    if (Source == nullptr || !Source->GetDdiResource().GetIsPrimary() || FlipInterval > DXGI_DDI_FLIP_INTERVAL_FOUR)
        return DXGI_ERROR_INVALID_CALL;

    /* The source itself is scanned out, so there is no destination */
    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.hSurfaceToPresent = (DXGI_DDI_HRESOURCE)Source->GetDdiResource().GetHandle().pDrvPrivate;
    Args.SrcSubResourceIndex = 0;
    Args.pDXGIContext = Context;
    Args.Flags.Flip = 1;
    Args.FlipInterval = (DXGI_DDI_FLIP_INTERVAL_TYPE)FlipInterval;

    hr = RxDriverPresent(Device, &Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"UMD flip Present failed 0x%08lX", hr);

    return RxApiResult(hr);
}

RxPresentBridge::~RxPresentBridge()
{
    if (LimitSemaphore != NULL)
        CloseHandle(LimitSemaphore);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::ShareBuffer(
    _In_ IUnknown* Buffer,
    _Out_ HANDLE* SharedHandle)
{
    RxTexture2D* Texture = RxUnwrap<RxTexture2D>(Buffer);
    const KmtThunks* Kmt = RxGetKmtThunks();
    OBJECT_ATTRIBUTES Attributes;
    D3DKMT_HANDLE Resource;

    *SharedHandle = NULL;
    if (Texture == nullptr || Texture->GetDdiResource().GetKmResource() == 0)
        return DXGI_ERROR_INVALID_CALL;
    if (Kmt->ShareObjects == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    InitializeObjectAttributes(&Attributes, nullptr, 0, nullptr, nullptr);
    Resource = Texture->GetDdiResource().GetKmResource();
    return RxHresultFromStatus(Kmt->ShareObjects(1, &Resource, &Attributes, GENERIC_ALL, SharedHandle));
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::CreateFlipFence(
    _Out_ UINT* Fence,
    _Out_ HANDLE* SharedHandle)
{
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 Create = {};
    D3DKMT_DESTROYSYNCHRONIZATIONOBJECT Destroy = {};
    const KmtThunks* Kmt = RxGetKmtThunks();
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    *Fence = 0;
    *SharedHandle = NULL;
    if (Kmt->CreateSynchronizationObject2 == nullptr || Kmt->ShareObjects == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    Create.hDevice = Device.GetKmDevice();
    Create.Info.Type = D3DDDI_MONITORED_FENCE;
    Create.Info.Flags.Value = RxFlipFenceFlags;
    Status = Kmt->CreateSynchronizationObject2(&Create);
    if (!NT_SUCCESS(Status))
        return RxHresultFromStatus(Status);

    InitializeObjectAttributes(&Attributes, nullptr, 0, nullptr, nullptr);
    Status = Kmt->ShareObjects(1, &Create.hSyncObject, &Attributes, GENERIC_ALL, SharedHandle);
    if (!NT_SUCCESS(Status))
    {
        Destroy.hSyncObject = Create.hSyncObject;
        Kmt->DestroySynchronizationObject(&Destroy);
        return RxHresultFromStatus(Status);
    }

    *Fence = Create.hSyncObject;
    return S_OK;
}

VOID
STDMETHODCALLTYPE
RxPresentBridge::DestroyFlipFence(
    _In_ UINT Fence)
{
    D3DKMT_DESTROYSYNCHRONIZATIONOBJECT Destroy = {};

    if (Fence == 0)
        return;

    Destroy.hSyncObject = Fence;
    RxGetKmtThunks()->DestroySynchronizationObject(&Destroy);
}

HANDLE
STDMETHODCALLTYPE
RxPresentBridge::GetPresentLimitSemaphore()
{
    /* Made on first use with one count per frame the device may queue */
    AcquireSRWLockExclusive(&SemaphoreLock);
    if (LimitSemaphore == NULL)
    {
        LimitSemaphore = CreateSemaphoreExW(nullptr, (LONG)Device.GetDxgiDevice().GetFrameLatency(),
                                            RxPresentLimitMaximum, nullptr, 0, SEMAPHORE_MODIFY_STATE | SYNCHRONIZE);
    }
    ReleaseSRWLockExclusive(&SemaphoreLock);

    return LimitSemaphore;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::PresentFlip(
    _In_ IUnknown* Buffer,
    _In_ RxPresentContext* Context)
{
    return PresentSlice(Buffer, 0, Context);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::PresentSlice(
    _In_ IUnknown* Buffer,
    _In_ UINT Slice,
    _In_ RxPresentContext* Context)
{
    RxTexture2D* Source = RxUnwrap<RxTexture2D>(Buffer);
    DXGI1_6_1_DDI_ARG_PRESENT Args = {};
    DXGI_DDI_ARG_PRESENTSURFACE Surface = {};
    HRESULT hr;

    if (Source == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    /* Drivers before the DXGI 1.2 DDI only have Present, which can also present with no destination */
    if (Device.GetDxgiFuncs().pfnPresent1 == nullptr)
    {
        DXGI_DDI_ARG_PRESENT Legacy = {};

        Legacy.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
        Legacy.hSurfaceToPresent = (DXGI_DDI_HRESOURCE)Source->GetDdiResource().GetHandle().pDrvPrivate;
        Legacy.SrcSubResourceIndex = Slice;
        Legacy.pDXGIContext = Context;
        Legacy.Flags.Blt = 1;
        Legacy.FlipInterval = DXGI_DDI_FLIP_INTERVAL_IMMEDIATE;
        hr = Device.GetDxgiFuncs().pfnPresent(&Legacy);
        if (SUCCEEDED(hr))
            hr = Device.TakeDriverError();
        if (FAILED(hr))
            RX_TRACE(L"UMD Present failed 0x%08lX", hr);
        return RxApiResult(hr);
    }

    /* No destination: the kernel flip takes the buffer itself to the compositor */
    Surface.hSurface = (DXGI_DDI_HRESOURCE)Source->GetDdiResource().GetHandle().pDrvPrivate;
    Surface.SubResourceIndex = Slice;
    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.phSurfacesToPresent = &Surface;
    Args.SurfacesToPresent = 1;
    Args.pDXGIContext = Context;
    Args.Flags.Blt = 1;
    Args.Flags.AllowFlexibleRefresh = 1;
    Args.FlipInterval = DXGI_DDI_FLIP_INTERVAL_IMMEDIATE;
    Args.RotationHint = DXGI_DDI_MODE_ROTATION_IDENTITY;

    hr = Device.GetDxgiFuncs().pfnPresent1(&Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"UMD Present1 failed 0x%08lX", hr);

    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::CheckOverlayColorSpace(
    _In_ UINT VidPnSourceId,
    _In_ DXGI_FORMAT Format,
    _In_ DXGI_COLOR_SPACE_TYPE ColorSpace,
    _Out_ BOOL* Supported)
{
    DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYCOLORSPACESUPPORT Args = {};
    HRESULT hr;

    *Supported = FALSE;
    if (Device.GetDxgiFuncs().pfnCheckMultiplaneOverlayColorSpaceSupport == nullptr)
        return S_FALSE;

    RxContextGuard Guard(Device);

    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.VidPnSourceId = VidPnSourceId;
    Args.Format = Format;
    Args.ColorSpace = (D3DDDI_COLOR_SPACE_TYPE)ColorSpace;
    hr = Device.GetDxgiFuncs().pfnCheckMultiplaneOverlayColorSpaceSupport(&Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        return RxApiResult(hr);

    *Supported = Args.Supported;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::RotateBuffers(
    _In_reads_(Count) IUnknown* const* Buffers,
    _In_ UINT Count)
{
    DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES Args = {};
    DXGI_DDI_HRESOURCE Handles[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    DdiResource* Resources[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    RxTexture2D* Texture;
    D3DKMT_HANDLE First;
    UINT Index;
    HRESULT hr;

    if (Count < 2 || Count > DXGI_MAX_SWAP_CHAIN_BUFFERS)
        return S_OK;

    for (Index = 0; Index < Count; Index++)
    {
        Texture = RxUnwrap<RxTexture2D>(Buffers[Index]);
        if (Texture == nullptr)
            return DXGI_ERROR_INVALID_CALL;

        Resources[Index] = &Texture->GetDdiResource();
        Handles[Index] = (DXGI_DDI_HRESOURCE)Resources[Index]->GetHandle().pDrvPrivate;
    }

    Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Args.pResources = Handles;
    Args.Resources = Count;
    hr = Device.GetDxgiFuncs().pfnRotateResourceIdentities(&Args);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        return RxApiResult(hr);

    /* The kernel resources move with the driver's storage, so deallocation still finds them */
    First = Resources[0]->GetRuntimeResource()->KmResource;
    for (Index = 0; Index + 1 < Count; Index++)
        Resources[Index]->GetRuntimeResource()->KmResource = Resources[Index + 1]->GetRuntimeResource()->KmResource;
    Resources[Count - 1]->GetRuntimeResource()->KmResource = First;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::CopyBufferRegions(
    _In_ IUnknown* Destination,
    _In_ IUnknown* Source,
    _In_reads_(Count) const RECT* Rects,
    _In_ UINT Count,
    _In_ POINT Offset)
{
    ID3D11Resource* To;
    ID3D11Resource* From;
    D3D11_BOX Box;
    UINT Index;

    if (FAILED(Destination->QueryInterface(IID_PPV_ARGS(&To))))
        return DXGI_ERROR_INVALID_CALL;
    if (FAILED(Source->QueryInterface(IID_PPV_ARGS(&From))))
    {
        To->Release();
        return DXGI_ERROR_INVALID_CALL;
    }

    for (Index = 0; Index < Count; Index++)
    {
        Box.left = (UINT)Rects[Index].left;
        Box.top = (UINT)Rects[Index].top;
        Box.right = (UINT)Rects[Index].right;
        Box.bottom = (UINT)Rects[Index].bottom;
        Box.front = 0;
        Box.back = 1;
        Device.GetContext().CopySubresourceRegion(To, 0, (UINT)(Rects[Index].left + Offset.x),
                                                  (UINT)(Rects[Index].top + Offset.y), 0, From, 0, &Box);
    }

    From->Release();
    To->Release();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::GetRemovedReason()
{
    return Device.GetDeviceRemovedReason();
}

/* The typeless family of a back buffer format; formats outside these families stand for themselves */
static
DXGI_FORMAT
RxFormatFamily(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return DXGI_FORMAT_B8G8R8A8_TYPELESS;

        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return DXGI_FORMAT_R8G8B8A8_TYPELESS;

        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            return DXGI_FORMAT_R10G10B10A2_TYPELESS;

        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return DXGI_FORMAT_R16G16B16A16_TYPELESS;

        default:
            return Format;
    }
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::BltToTarget(
    _In_ IUnknown* Buffer,
    _In_ IUnknown* Target,
    _In_ const RECT* DestRect)
{
    static LONG Reports;
    static LONG Described;
    RxTexture2D* Source = RxUnwrap<RxTexture2D>(Buffer);
    RxPresentTarget* Destination = RxUnwrap<RxPresentTarget>(Target);
    D3D11_TEXTURE2D_DESC SourceDesc;
    DXGI_DDI_ARG_BLT Blt = {};
    LONG Count;
    HRESULT hr;

    if (Source == nullptr || Destination == nullptr || Destination->GetResource() == nullptr ||
        Device.GetDxgiFuncs().pfnBlt == nullptr || IsRectEmpty(DestRect))
    {
        return DXGI_ERROR_INVALID_CALL;
    }

    Source->GetDesc(&SourceDesc);

    Blt.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
    Blt.hDstResource = (DXGI_DDI_HRESOURCE)Destination->GetResource()->GetHandle().pDrvPrivate;
    Blt.DstSubresource = 0;
    Blt.DstLeft = (UINT)DestRect->left;
    Blt.DstTop = (UINT)DestRect->top;
    Blt.DstRight = (UINT)DestRect->right;
    Blt.DstBottom = (UINT)DestRect->bottom;
    Blt.hSrcResource = (DXGI_DDI_HRESOURCE)Source->GetDdiResource().GetHandle().pDrvPrivate;
    Blt.SrcSubresource = 0;
    Blt.Flags.Resolve = SourceDesc.SampleDesc.Count > 1;
    Blt.Flags.Convert = RxFormatFamily(SourceDesc.Format) != RxFormatFamily(Destination->Record.Format);
    Blt.Flags.Stretch = Blt.DstRight - Blt.DstLeft != SourceDesc.Width || Blt.DstBottom - Blt.DstTop != SourceDesc.Height;
    Blt.Flags.Present = 1;
    Blt.Rotate = DXGI_DDI_MODE_ROTATION_IDENTITY;

    hr = Device.GetDxgiFuncs().pfnBlt(&Blt);
    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    Device.FlushDriver(0);

    if (SUCCEEDED(hr) && RxIsTraceEnabled() && InterlockedExchange(&Described, 1) == 0)
    {
        RxTrace(L"first UMD Blt to the DWM surface: %ux%u format %u to (%ld,%ld)-(%ld,%ld) format %u, flags %X",
                SourceDesc.Width, SourceDesc.Height, SourceDesc.Format, DestRect->left, DestRect->top, DestRect->right,
                DestRect->bottom, Destination->Record.Format, Blt.Flags.Value);
    }

    if (FAILED(hr) && RxIsTraceEnabled())
    {
        Count = InterlockedIncrement(&Reports);
        if (Count <= 8 || (Count % 256) == 0)
        {
            RxTrace(L"UMD Blt to the DWM surface failed 0x%08lX (flags %X, format %u to %u, %ld so far)", hr,
                    Blt.Flags.Value, SourceDesc.Format, Destination->Record.Format, Count);
        }
    }

    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxPresentBridge::GetTargetSize(
    _In_ IUnknown* Target,
    _Out_ UINT* Width,
    _Out_ UINT* Height)
{
    RxPresentTarget* Opened = RxUnwrap<RxPresentTarget>(Target);

    *Width = 0;
    *Height = 0;
    if (Opened == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *Width = Opened->Record.Width;
    *Height = Opened->Record.Height;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
RxPresentBridge::IsBufferDcHeld(
    _In_ IUnknown* Buffer)
{
    RxTexture2D* Texture = RxUnwrap<RxTexture2D>(Buffer);

    return Texture != nullptr && Texture->GetDxgiSurface().IsDcHeld();
}
