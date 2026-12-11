/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 presents, the kernel context they go to, flushes and device teardown
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"

static
RxWarp9Device *
RxWarp9DeviceFrom(
    _In_ HANDLE Device)
{
    return static_cast<RxWarp9Device *>(Device);
}

HRESULT
RxWarp9Device::Escape(
    _Inout_updates_bytes_(Size) VOID *Data,
    _In_ UINT Size,
    _In_opt_ HANDLE Context)
{
    D3DDDICB_ESCAPE Call = {};

    if (Callbacks == nullptr || Callbacks->pfnEscapeCb == nullptr)
        return E_NOTIMPL;
    Call.hDevice = RuntimeDevice;
    Call.pPrivateDriverData = Data;
    Call.PrivateDriverDataSize = Size;
    Call.hContext = Context;
    return Callbacks->pfnEscapeCb(Adapter->Core.RuntimeAdapter.handle, &Call);
}

/*
 * The Basic Render kernel driver first takes the protocol revision, then names the node and
 * engine presents run on. The context then registers a page the driver sizes a buffer from.
 */
HANDLE
RxWarp9Device::KernelContext(VOID)
{
    UINT Revision[2] = { 3, 2 };
    UINT Engine[4] = { 1, 0, 0, 0 };
    UINT64 Values[2] = { 0, 8 };
    UINT64 *Private[2] = { &Values[0], &Values[1] };
    HANDLE Context = nullptr;

    if (Backend.KernelContext != nullptr || ContextTried)
        return Backend.KernelContext;
    ContextTried = TRUE;
    if (FAILED(Escape(Revision, sizeof(Revision), nullptr)) || FAILED(Escape(Engine, sizeof(Engine), nullptr)))
        return nullptr;

    if (Callbacks->pfnCreateContextVirtualCb != nullptr)
    {
        D3DDDICB_CREATECONTEXTVIRTUAL Create = {};

        Create.NodeOrdinal = Engine[2];
        Create.EngineAffinity = Engine[3];
        Create.pPrivateDriverData = Private;
        Create.PrivateDriverDataSize = sizeof(Private);
        if (SUCCEEDED(Callbacks->pfnCreateContextVirtualCb(RuntimeDevice, &Create)))
            Context = Create.hContext;
    }
    if (Context == nullptr && Callbacks->pfnCreateContextCb != nullptr)
    {
        D3DDDICB_CREATECONTEXT Create = {};

        Create.NodeOrdinal = Engine[2];
        Create.EngineAffinity = Engine[3];
        Create.pPrivateDriverData = Private;
        Create.PrivateDriverDataSize = sizeof(Private);
        if (SUCCEEDED(Callbacks->pfnCreateContextCb(RuntimeDevice, &Create)))
            Context = Create.hContext;
    }
    if (Context == nullptr)
        return nullptr;
    Backend.KernelContext = Context;

    Backend.ContextPage = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (Backend.ContextPage != nullptr)
    {
        UINT64 ContextData[6] = { 7, (UINT64)(ULONG_PTR)this, (UINT64)(ULONG_PTR)Backend.ContextPage, 4096, 0, 0 };
        UINT64 DeviceData[7] = { 0, (UINT64)(ULONG_PTR)this, (UINT64)(ULONG_PTR)Backend.ContextPage, 4096, 0, 0, 0 };

        /* The buffer size comes back in the last field */
        if (SUCCEEDED(Escape(ContextData, sizeof(ContextData), Context)) &&
            SUCCEEDED(RxWarpAllocateRaw(&Backend, (UINT)ContextData[5], &Backend.ContextAllocation, &Backend.ContextBuffer)))
        {
            Escape(DeviceData, sizeof(DeviceData), nullptr);
        }
    }
    return Context;
}

/* The allocation a present writes into: a window surface opened by handle, or one of our surfaces */
static
D3DKMT_HANDLE
RxWarp9DestinationAllocation(
    _In_opt_ HANDLE Resource,
    _In_ UINT Subresource)
{
    RxWarp9Resource *Target = static_cast<RxWarp9Resource *>(Resource);
    RxWarpResource *Part;
    UINT Index;

    if (Target == nullptr)
        return 0;
    if (Target->OpenedAllocation != 0)
        return Target->OpenedAllocation;
    Part = Target->Locate(Subresource, &Index);
    return (Part != nullptr) ? Part->Allocation : 0;
}

static
HRESULT
RxWarp9PresentSurfaces(
    _In_ RxWarp9Device *Device,
    _In_reads_(Count) const D3DDDIARG_PRESENTSURFACE *Sources,
    _In_ UINT Count,
    _In_opt_ HANDLE Destination,
    _In_ UINT DestinationIndex)
{
    D3DKMT_HANDLE Target = RxWarp9DestinationAllocation(Destination, DestinationIndex);
    HRESULT hr = S_OK;

    if (Device->Callbacks->pfnPresentCb == nullptr)
        return E_NOTIMPL;
    for (UINT Index = 0; Index < Count && SUCCEEDED(hr); Index++)
    {
        RxWarp9Resource *Source = static_cast<RxWarp9Resource *>(Sources[Index].hResource);
        D3DDDICB_PRESENT Present = {};

        if (Source == nullptr)
            return E_INVALIDARG;
        Present.hSrcAllocation = RxWarp9PresentAllocation(Device, Source, Sources[Index].SubResourceIndex);
        if (Present.hSrcAllocation == 0)
            return E_INVALIDARG;
        Present.hDstAllocation = Target;
        Present.hContext = Device->KernelContext();
        hr = Device->Callbacks->pfnPresentCb(Device->RuntimeDevice, &Present);
    }
    return hr;
}

HRESULT
APIENTRY
RxWarp9Ddi::Present1(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_PRESENT1 *Args)
{
    RxWarpLock Lock;

    if (Args->SrcResources == 0)
        return S_OK;
    if (Args->phSrcResources == nullptr)
        return E_INVALIDARG;
    return RxWarp9PresentSurfaces(RxWarp9DeviceFrom(Device), Args->phSrcResources, Args->SrcResources, Args->hDstResource,
                                  Args->DstSubResourceIndex);
}

HRESULT
APIENTRY
RxWarp9Ddi::Present(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_PRESENT *Args)
{
    RxWarpLock Lock;
    D3DDDIARG_PRESENTSURFACE Source;

    Source.hResource = Args->hSrcResource;
    Source.SubResourceIndex = Args->SrcSubResourceIndex;
    return RxWarp9PresentSurfaces(RxWarp9DeviceFrom(Device), &Source, 1, Args->hDstResource, Args->DstSubResourceIndex);
}

/* Work finishes inside each call, so there is never anything queued */
HRESULT
APIENTRY
RxWarp9Ddi::Flush(
    _In_ HANDLE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::Flush1(
    _In_ HANDLE Device,
    _In_ UINT Flags)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Flags);
    return S_OK;
}

HRESULT
APIENTRY
RxWarp9Ddi::SetDisplayMode(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SETDISPLAYMODE *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    RxWarp9Resource *Resource = static_cast<RxWarp9Resource *>(Args->hResource);
    D3DDDICB_SETDISPLAYMODE Mode = {};
    RxWarpResource *Part;
    UINT Index;

    if (Resource == nullptr)
        return E_INVALIDARG;
    Part = Resource->Locate(Args->SubResourceIndex, &Index);
    if (Part == nullptr)
        return E_INVALIDARG;
    if (This->Callbacks->pfnSetDisplayModeCb == nullptr)
        return E_NOTIMPL;
    Mode.hPrimaryAllocation = (Part->Shadow != nullptr) ? Part->Shadow->Allocation : Part->Allocation;
    return This->Callbacks->pfnSetDisplayModeCb(This->RuntimeDevice, &Mode);
}

/* Every surface WARP can flip is one it could also hand the compositor */
HRESULT
APIENTRY
RxWarp9Ddi::CheckDirectFlipSupport(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_CHECKDIRECTFLIPSUPPORT *Args)
{
    UNREFERENCED_PARAMETER(Device);
    Args->Supported = TRUE;
    return S_OK;
}

/* Allocations are system memory the kernel driver never pages, so there is nothing to trim */
HRESULT
APIENTRY
RxWarp9Ddi::TrimResidencySet(
    _In_ HANDLE Device,
    _Inout_ D3DDDIARG_TRIMRESIDENCYSET *Args)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return S_OK;
}

/* Sync tokens hand a shared surface between devices; work is done by now, so the runtime just passes it on */
VOID
APIENTRY
RxWarp9Ddi::AcquireResource(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SYNCTOKEN *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    D3DDDICB_SYNCTOKEN Token = {};

    if (This->Callbacks->pfnAcquireResourceCb == nullptr)
        return;
    Token.hSyncToken = Args->hSyncToken;
    This->Callbacks->pfnAcquireResourceCb(This->RuntimeDevice, &Token);
}

VOID
APIENTRY
RxWarp9Ddi::ReleaseResource(
    _In_ HANDLE Device,
    _In_ const D3DDDIARG_SYNCTOKEN *Args)
{
    RxWarpLock Lock;
    RxWarp9Device *This = RxWarp9DeviceFrom(Device);
    D3DDDICB_SYNCTOKEN Token = {};

    if (This->Callbacks->pfnReleaseResourceCb == nullptr)
        return;
    Token.hSyncToken = Args->hSyncToken;
    This->Callbacks->pfnReleaseResourceCb(This->RuntimeDevice, &Token);
}

HRESULT
APIENTRY
RxWarp9Ddi::DestroyDevice(
    _In_ HANDLE Device)
{
    RxWarpLock Lock;

    delete RxWarp9DeviceFrom(Device);
    return S_OK;
}

RxWarp9Device::~RxWarp9Device()
{
    for (RxWarpResource *&Copy : Scratch)
    {
        delete Copy;
        Copy = nullptr;
    }
    for (RxWarpShader *&Shader : PointShaders)
    {
        delete Shader;
        Shader = nullptr;
    }
    delete DefaultPixel;
    DefaultPixel = nullptr;
    if (Backend.ContextAllocation != 0 && Callbacks != nullptr)
    {
        D3DDDICB_UNLOCK Unlock = {};
        D3DDDICB_DEALLOCATE Deallocate = {};

        Unlock.NumAllocations = 1;
        Unlock.phAllocations = &Backend.ContextAllocation;
        if (Callbacks->pfnUnlockCb != nullptr)
            Callbacks->pfnUnlockCb(RuntimeDevice, &Unlock);
        Deallocate.NumAllocations = 1;
        Deallocate.HandleList = &Backend.ContextAllocation;
        if (Callbacks->pfnDeallocateCb != nullptr)
            Callbacks->pfnDeallocateCb(RuntimeDevice, &Deallocate);
        Backend.ContextAllocation = 0;
    }
    if (Backend.KernelContext != nullptr && Callbacks != nullptr && Callbacks->pfnDestroyContextCb != nullptr)
    {
        D3DDDICB_DESTROYCONTEXT Destroy = {};

        Destroy.hContext = Backend.KernelContext;
        Callbacks->pfnDestroyContextCb(RuntimeDevice, &Destroy);
        Backend.KernelContext = nullptr;
    }
    if (Backend.ContextPage != nullptr)
    {
        VirtualFree(Backend.ContextPage, 0, MEM_RELEASE);
        Backend.ContextPage = nullptr;
    }
}
