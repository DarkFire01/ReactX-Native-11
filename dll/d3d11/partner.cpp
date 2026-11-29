/*
 * PROJECT:     ReactX Direct3D 11 runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The device interface DirectComposition asks a Direct3D 11 device for
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "partner.hpp"
#include "textures.hpp"
#include "fence.hpp"
#include "formats.hpp"

#include <vector>

/* dcomp.dll makes composition surfaces; win32u binds buffers to them */
typedef HRESULT (WINAPI* PFN_RX_CREATE_SURFACE_HANDLE)(
    _In_ DWORD DesiredAccess,
    _In_opt_ SECURITY_ATTRIBUTES* Attributes,
    _Out_ HANDLE* SurfaceHandle);

typedef NTSTATUS (APIENTRY* PFN_RX_BIND_SURFACE)(
    _In_ HANDLE Surface,
    _In_ ULONG_PTR Binding,
    _In_ ULONG_PTR Upgrade,
    _In_ BOOLEAN Option,
    _Inout_ UINT64* Version,
    _Inout_ VOID* BindInfo);

typedef NTSTATUS (APIENTRY* PFN_RX_UNBIND_SURFACE)(
    _In_ HANDLE Surface,
    _In_ ULONG_PTR Binding);

struct RxPartnerRoutines
{
    PFN_RX_CREATE_SURFACE_HANDLE CreateSurfaceHandle;
    PFN_RX_BIND_SURFACE Bind;
    PFN_RX_UNBIND_SURFACE Unbind;
};

/* Access a composition buffer asks for on its surface, and the binding kind it binds as */
constexpr DWORD RxBufferSurfaceAccess = 3;
constexpr ULONG_PTR RxBufferBinding = 1;
constexpr UINT64 RxBufferBindVersion = 2;

/* The bind info of one buffer: only these fields are set; the 32 bit layout has smaller pointers */
constexpr SIZE_T RxBufferBindSize = 0x518;
#ifdef _WIN64
constexpr SIZE_T RxBufferBindColorSpace = 0x038;
constexpr SIZE_T RxBufferBindEnabled = 0x04C;
constexpr SIZE_T RxBufferBindKind = 0x098;
constexpr SIZE_T RxBufferBindCount = 0x09C;
constexpr SIZE_T RxBufferBindHandle = 0x0A0;
constexpr SIZE_T RxBufferBindLuid = 0x0A8;
#else
constexpr SIZE_T RxBufferBindColorSpace = 0x034;
constexpr SIZE_T RxBufferBindEnabled = 0x048;
constexpr SIZE_T RxBufferBindKind = 0x090;
constexpr SIZE_T RxBufferBindCount = 0x094;
constexpr SIZE_T RxBufferBindHandle = 0x098;
constexpr SIZE_T RxBufferBindLuid = 0x09C;
#endif
constexpr UINT RxBufferKindMono = 2;
constexpr UINT RxBufferKindStereo = 3;

/* Usage bits a composition buffer may ask for, and the flag that makes it GDI compatible */
constexpr UINT RxBufferUsageMask = DXGI_USAGE_SHADER_INPUT | DXGI_USAGE_RENDER_TARGET_OUTPUT |
                                   DXGI_USAGE_UNORDERED_ACCESS;
constexpr UINT RxBufferGdiFlag = 1;

/* The kernel will not redirect presents right now; callers treat it as nothing shown */
constexpr NTSTATUS RxRedirectionDisabled = (NTSTATUS)0xC01E000E;

/* What the kernel says for a process property it does not have */
constexpr NTSTATUS RxPropertyUnknown = (NTSTATUS)0xC0000510;

/* Flip manager presents: redirected, counted and never waiting on the present queue */
constexpr UINT RxFlipTokenPresentFlags = 0x9010;

/* Present flags a flip manager token may carry beyond the blt or flip choice */
constexpr UINT RxFlipTokenFlip = 2;
constexpr UINT RxFlipTokenTearing = 0x80;
constexpr UINT RxFlipTokenFlexible = 0x100;

static
const RxPartnerRoutines*
RxGetPartnerRoutines(VOID)
{
    static const RxPartnerRoutines Routines = []()
    {
        RxPartnerRoutines Found = {};
        HMODULE Composition = LoadLibraryExW(L"dcomp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE Win32u = LoadLibraryExW(L"win32u.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);

        if (Composition != NULL)
        {
            Found.CreateSurfaceHandle = reinterpret_cast<PFN_RX_CREATE_SURFACE_HANDLE>(
                GetProcAddress(Composition, "DCompositionCreateSurfaceHandle"));
        }

        if (Win32u != NULL)
        {
            Found.Bind = reinterpret_cast<PFN_RX_BIND_SURFACE>(GetProcAddress(Win32u, "NtBindCompositionSurface"));
            Found.Unbind = reinterpret_cast<PFN_RX_UNBIND_SURFACE>(GetProcAddress(Win32u, "NtUnBindCompositionSurface"));
        }

        return Found;
    }();

    return &Routines;
}

VOID
RxCloseCompositionSurface(
    _In_ HANDLE Surface)
{
    const RxPartnerRoutines* Routines = RxGetPartnerRoutines();

    if (Routines->Unbind != nullptr)
        Routines->Unbind(Surface, RxBufferBinding);
    CloseHandle(Surface);
}

/* Formats any composition buffer may have */
static
BOOLEAN
RxIsBaseCompositionFormat(
    _In_ DXGI_FORMAT Format)
{
    return Format == DXGI_FORMAT_R8G8B8A8_UNORM || Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
           Format == DXGI_FORMAT_B8G8R8A8_UNORM;
}

/* Single and two channel formats and the first block formats, from WDDM 1.3 drivers on */
static
BOOLEAN
RxIsLaterCompositionFormat(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_R8G8_UNORM:
        case DXGI_FORMAT_R8_UNORM:
        case DXGI_FORMAT_A8_UNORM:
        case DXGI_FORMAT_BC1_UNORM:
        case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC3_UNORM_SRGB:
            return TRUE;

        default:
            return FALSE;
    }
}

template <typename Value>
static
VOID
RxPutBufferBindField(
    _Inout_updates_bytes_(RxBufferBindSize) BYTE* BindInfo,
    _In_ SIZE_T Offset,
    _In_ const Value& Field)
{
    memcpy(BindInfo + Offset, &Field, sizeof(Field));
}

/* Sync channels */

class RxSyncChannel final : public RxDeviceChild<IRxSyncChannel>
{
public:
    explicit RxSyncChannel(
        _In_ RxDevice& Owner)
        : RxDeviceChild<IRxSyncChannel>(Owner)
    {
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D11DeviceChild) || riid == IID_RxSyncChannel)
        {
            *ppvObject = static_cast<IRxSyncChannel*>(this);
            AddRef();
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT
    STDMETHODCALLTYPE
    SubmitData(
        _In_ ID3D11Fence* Fence,
        _In_ UINT64 Value,
        _In_ UINT Count,
        _In_reads_(Count) const RxSyncChannelData* Data) override;

    HRESULT
    STDMETHODCALLTYPE
    CreateSharedHandle(
        _In_opt_ const SECURITY_ATTRIBUTES* Attributes,
        _In_ DWORD Access,
        _In_opt_ LPCWSTR Name,
        _Out_ HANDLE* Handle) override
    {
        UNREFERENCED_PARAMETER(Attributes);
        UNREFERENCED_PARAMETER(Access);
        UNREFERENCED_PARAMETER(Name);

        *Handle = NULL;
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    PopReceivedData(
        _COM_Outptr_ IUnknown** Data) override
    {
        *Data = nullptr;
        return E_NOTIMPL;
    }
};

HRESULT
STDMETHODCALLTYPE
RxSyncChannel::SubmitData(
    _In_ ID3D11Fence* Fence,
    _In_ UINT64 Value,
    _In_ UINT Count,
    _In_reads_(Count) const RxSyncChannelData* Data)
{
    D3DKMT_PRESENT_REDIRECTED Present = {};
    const KmtThunks* Kmt = RxGetKmtThunks();
    RxFence* Kernel;
    NTSTATUS Status;

    Kernel = RxUnwrap<RxFence>(Fence);
    if (Kernel == nullptr)
        return E_NOINTERFACE;

    /* The only data a channel carries is the eight byte token of the frame */
    if (Count != 1 || Data == nullptr || Data->Kind != RxSyncChannelTokenData || Data->Size != sizeof(UINT64))
        return E_INVALIDARG;
    if (Kmt->PresentRedirected == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    /* The kernel shows the frame once the fence reaches Value */
    Present.hSyncObj = Kernel->GetSyncObject();
    Present.hDevice = Device.GetKmDevice();
    Present.WaitedFenceValue = Value;
    Present.PresentHistoryToken.Model = D3DKMT_PM_FLIPMANAGER;
    Present.PresentHistoryToken.Token.FlipManager.hPrivateData = *static_cast<const UINT64*>(Data->Data);

    Status = Kmt->PresentRedirected(&Present);
    if (Status == RxRedirectionDisabled)
        return DXGI_STATUS_NO_REDIRECTION;
    if (!NT_SUCCESS(Status))
        RX_TRACE(L"D3DKMTPresentRedirected failed 0x%08lX", Status);
    return RxApiResult(RxHresultFromStatus(Status));
}

/* The partner interface */

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    return Device.QueryInterface(riid, ppvObject);
}

ULONG
STDMETHODCALLTYPE
RxCompositionPartner::AddRef(VOID)
{
    return Device.AddRef();
}

ULONG
STDMETHODCALLTYPE
RxCompositionPartner::Release(VOID)
{
    return Device.Release();
}

/* Guard rects */

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::GuardOn(VOID)
{
    InterlockedIncrement(&GuardSupportCount);
    return S_OK;
}

VOID
STDMETHODCALLTYPE
RxCompositionPartner::GuardOff(VOID)
{
    InterlockedDecrement(&GuardSupportCount);
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::MakeGuardedTexture(
    _In_ const D3D11_TEXTURE2D_DESC* Desc,
    _In_opt_ const D3D11_SUBRESOURCE_DATA* InitialData,
    _COM_Outptr_ ID3D11Texture2D** Texture)
{
    RX_TRACE(L"partner MakeGuardedTexture %ux%u format %u bind %X misc %X", Desc ? Desc->Width : 0,
             Desc ? Desc->Height : 0, Desc ? Desc->Format : 0, Desc ? Desc->BindFlags : 0, Desc ? Desc->MiscFlags : 0);
    return Device.CreateTexture2D(Desc, InitialData, Texture);
}

VOID
STDMETHODCALLTYPE
RxCompositionPartner::PutGuardRect(
    _In_ ID3D11Texture2D* Texture,
    _In_ RECT Rect)
{
    DdiResource* Resource = RxGetDdiResource(Texture);
    D3D11_TEXTURE2D_DESC Desc;
    LONG Block;

    if (Resource == nullptr)
        return;

    /* The rect shrinks to whole blocks of the format */
    Texture->GetDesc(&Desc);
    Block = RxIsBlockCompressed(Desc.Format) ? 4 : 1;
    Rect.left = ((Rect.left + Block - 1) / Block) * Block;
    Rect.top = ((Rect.top + Block - 1) / Block) * Block;
    Rect.right -= Rect.right % Block;
    Rect.bottom -= Rect.bottom % Block;

    Resource->Guard = RxGuard::Rect;
    Resource->GuardRect = Rect;
}

VOID
STDMETHODCALLTYPE
RxCompositionPartner::ClearGuardRect(
    _In_ ID3D11Texture2D* Texture)
{
    DdiResource* Resource = RxGetDdiResource(Texture);

    if (Resource == nullptr)
        return;

    /* The first empty guard makes the texture guardable and turns guard support on for the device */
    if (!Resource->IsGuardable)
    {
        Resource->IsGuardable = TRUE;
        GuardOn();
    }

    Resource->Guard = RxGuard::Empty;
    Resource->GuardRect = {};
}

VOID
STDMETHODCALLTYPE
RxCompositionPartner::DropGuard(
    _In_ ID3D11Texture2D* Texture)
{
    DdiResource* Resource = RxGetDdiResource(Texture);

    if (Resource == nullptr)
        return;

    Resource->Guard = RxGuard::None;
    Resource->GuardRect = {};
}

VOID
STDMETHODCALLTYPE
RxCompositionPartner::QueryGuardRect(
    _In_ ID3D11Texture2D* Texture,
    _Out_opt_ BOOL* IsGuarded,
    _Out_opt_ RECT* Rect)
{
    DdiResource* Resource = RxGetDdiResource(Texture);

    if (Resource == nullptr)
        return;

    /* An empty guard reports as unguarded; the rect is whatever was set last */
    if (Rect != nullptr)
        *Rect = Resource->GuardRect;
    if (IsGuarded != nullptr)
        *IsGuarded = (Resource->Guard == RxGuard::Rect);
}

/* Memory offers made on behalf of the compositor */

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::OfferForPartner(
    _In_ UINT NumResources,
    _In_reads_(NumResources) IDXGIResource* const* Resources,
    _In_ DXGI_OFFER_RESOURCE_PRIORITY Priority,
    _In_ UINT Flags)
{
    IDXGIDevice2* Dxgi;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Flags);

    hr = Device.QueryInterface(IID_PPV_ARGS(&Dxgi));
    if (FAILED(hr))
        return hr;

    hr = Dxgi->OfferResources(NumResources, Resources, Priority);
    Dxgi->Release();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::ReclaimResourcesInternal(
    _In_ UINT NumResources,
    _In_reads_(NumResources) IDXGIResource* const* Resources,
    _Out_writes_opt_(NumResources) DXGI_RECLAIM_RESOURCE_RESULTS* Results)
{
    UINT Index;

    /* Offered memory is never taken away here, so everything comes back intact */
    for (Index = 0; Results != nullptr && Index < NumResources; Index++)
        Results[Index] = DXGI_RECLAIM_RESOURCE_RESULT_OK;

    return (NumResources != 0 && Resources != nullptr) ? S_OK : E_INVALIDARG;
}

UINT
STDMETHODCALLTYPE
RxCompositionPartner::GetPartnerCaps(VOID)
{
    /* What a Windows 11 device reports */
    return 1;
}

/* Composition buffers */

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::MakeCompositionBuffer(
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ DXGI_FORMAT Format,
    _In_ BOOL Stereo,
    _In_ UINT Usage,
    _In_ UINT Flags,
    _In_ REFIID Riid,
    _Out_ HANDLE* Surface,
    _COM_Outptr_ VOID** Buffer)
{
    const RxPartnerRoutines* Routines = RxGetPartnerRoutines();
    D3D11_TEXTURE2D_DESC Desc = {};
    RxSharedTextureRecord Record;
    struct
    {
        UINT64 Version;
        BYTE Info[RxBufferBindSize];
    } Bind = {};
    HANDLE Shared = NULL;
    HANDLE Bound = NULL;
    RxTexture2D* Texture;
    NTSTATUS Status;
    LUID Luid = {};
    HRESULT hr;

    if (Surface == nullptr || Buffer == nullptr)
        return DXGI_ERROR_INVALID_CALL;
    *Surface = NULL;
    *Buffer = nullptr;

    RX_TRACE(L"partner MakeCompositionBuffer %ux%u format %u stereo %d usage %X flags %X", Width, Height, Format,
             Stereo, Usage, Flags);

    if (!RxIsBaseCompositionFormat(Format) && !RxIsLaterCompositionFormat(Format))
        return DXGI_ERROR_INVALID_CALL;
    if (!RxIsBaseCompositionFormat(Format) &&
        Device.GetAdapter().GetRevision()->Interface < D3DWDDM1_3_DDI_INTERFACE_VERSION)
    {
        return DXGI_ERROR_UNSUPPORTED;
    }
    if ((Usage & ~RxBufferUsageMask) != 0 || (Flags & ~RxBufferGdiFlag) != 0)
        return DXGI_ERROR_INVALID_CALL;
    if (Routines->CreateSurfaceHandle == nullptr || Routines->Bind == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    /* A stereo buffer holds one slice per eye */
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = Stereo ? 2 : 1;
    Desc.Format = Format;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_DEFAULT;
    if (Usage & DXGI_USAGE_RENDER_TARGET_OUTPUT)
        Desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (Usage & DXGI_USAGE_SHADER_INPUT)
        Desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (Usage & DXGI_USAGE_UNORDERED_ACCESS)
        Desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    if (Flags & RxBufferGdiFlag)
        Desc.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;

    /* Shared through the kernel like a flip swapchain buffer, so the compositor can open it */
    Record = RxMakeCompositorRecord(Desc);
    hr = RxTexture2D::Create(Device, Desc, nullptr, &Texture, D3D10_DDI_BIND_PRESENT | D3D10_DDI_BIND_SHADER_RESOURCE,
                             D3D10_DDI_RESOURCE_MISC_SHARED, &Record);
    if (FAILED(hr))
        return hr;

    Texture->GetDxgiSurface().SetUsage(Usage | DXGI_USAGE_BACK_BUFFER);
    Texture->GetDdiResource().IsCompositionBuffer = TRUE;

    hr = Device.GetPresentBridge().ShareBuffer(static_cast<ID3D11Texture2D*>(Texture), &Shared);
    if (SUCCEEDED(hr))
        hr = Device.GetPresentBridge().GetAdapterLuid(&Luid);
    if (SUCCEEDED(hr))
        hr = Routines->CreateSurfaceHandle(RxBufferSurfaceAccess, nullptr, &Bound);

    /* The surface shows this one buffer; wide formats are taken as linear */
    if (SUCCEEDED(hr))
    {
        Bind.Version = RxBufferBindVersion;
        RxPutBufferBindField(Bind.Info, RxBufferBindColorSpace,
                             (UINT)(RxFormatBits(Format) > 32 ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709
                                                              : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709));
        RxPutBufferBindField(Bind.Info, RxBufferBindEnabled, (UINT)1);
        RxPutBufferBindField(Bind.Info, RxBufferBindKind, Stereo ? RxBufferKindStereo : RxBufferKindMono);
        RxPutBufferBindField(Bind.Info, RxBufferBindCount, (UINT)1);
        RxPutBufferBindField(Bind.Info, RxBufferBindHandle, Shared);
        RxPutBufferBindField(Bind.Info, RxBufferBindLuid, Luid);

        Status = Routines->Bind(Bound, RxBufferBinding, 0, FALSE, &Bind.Version, Bind.Info);
        if (!NT_SUCCESS(Status))
        {
            RX_TRACE(L"binding the composition buffer failed 0x%08lX", Status);
            hr = HRESULT_FROM_NT(Status);
            CloseHandle(Bound);
            Bound = NULL;
        }
    }

    /* The binding holds its own reference to the buffer */
    if (Shared != NULL)
        CloseHandle(Shared);

    if (SUCCEEDED(hr))
    {
        Texture->GetDdiResource().CompositionSurface = Bound;
        hr = Texture->QueryInterface(Riid, Buffer);
        if (SUCCEEDED(hr))
            *Surface = Bound;
    }

    Texture->Release();
    return hr;
}

HRESULT
RxCompositionPartner::PresentBuffers(
    _In_ const D3DKMT_PRESENT& Template,
    _In_reads_(Count) IUnknown* const* Buffers,
    _In_ UINT Count,
    _In_ BOOLEAN NeedsCompositionBuffers,
    _In_ UINT Flags,
    _In_ UINT SyncInterval)
{
    std::vector<DXGI_DDI_ARG_PRESENTSURFACE> Surfaces;
    DXGI1_6_1_DDI_ARG_PRESENT Args = {};
    RxPresentContext* Context;
    RxTexture2D* Texture;
    UINT Index;
    HRESULT hr;

    if (Buffers == nullptr && Count != 0)
        return DXGI_ERROR_INVALID_CALL;

    /* Empty slots are skipped; anything not made by this device is refused */
    for (Index = 0; Index < Count; Index++)
    {
        if (Buffers[Index] == nullptr)
            continue;

        Texture = RxUnwrap<RxTexture2D>(Buffers[Index]);
        if (Texture == nullptr || (NeedsCompositionBuffers && !Texture->GetDdiResource().IsCompositionBuffer))
            return DXGI_ERROR_INVALID_CALL;

        DXGI_DDI_ARG_PRESENTSURFACE Surface = {};
        Surface.hSurface = (DXGI_DDI_HRESOURCE)Texture->GetDdiResource().GetHandle().pDrvPrivate;
        Surfaces.push_back(Surface);
    }

    if (Surfaces.empty())
        return DXGI_ERROR_INVALID_CALL;

    RxContextGuard Guard(Device);

    AcquireSRWLockExclusive(&PresentLock);
    Context = &Contexts[NextContext];
    NextContext = (NextContext + 1) % Contexts.size();
    ReleaseSRWLockExclusive(&PresentLock);
    *Context = {};
    Context->Template = Template;

    /* Drivers before the DXGI 1.2 DDI present one surface; the token names the rest */
    if (Device.GetDxgiFuncs().pfnPresent1 == nullptr)
    {
        DXGI_DDI_ARG_PRESENT Legacy = {};

        Legacy.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
        Legacy.hSurfaceToPresent = Surfaces.back().hSurface;
        Legacy.pDXGIContext = Context;
        Legacy.Flags.Value = Flags;
        Legacy.FlipInterval = (DXGI_DDI_FLIP_INTERVAL_TYPE)SyncInterval;
        hr = Device.GetDxgiFuncs().pfnPresent(&Legacy);
    }
    else
    {
        Args.hDevice = (DXGI_DDI_HDEVICE)Device.GetDriverDevice().pDrvPrivate;
        Args.phSurfacesToPresent = Surfaces.data();
        Args.SurfacesToPresent = (UINT)Surfaces.size();
        Args.pDXGIContext = Context;
        Args.Flags.Value = Flags;
        Args.FlipInterval = (DXGI_DDI_FLIP_INTERVAL_TYPE)SyncInterval;
        Args.RotationHint = DXGI_DDI_MODE_ROTATION_IDENTITY;
        hr = Device.GetDxgiFuncs().pfnPresent1(&Args);
    }

    if (SUCCEEDED(hr))
        hr = Device.TakeDriverError();
    if (FAILED(hr))
        RX_TRACE(L"partner present of %u buffers failed 0x%08lX", (UINT)Surfaces.size(), hr);
    return RxApiResult(hr);
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::ShowCompositionBuffers(
    _In_ HANDLE Token,
    _In_reads_(Count) IUnknown* const* Buffers,
    _In_ UINT Count)
{
    DXGI_DDI_PRESENT_FLAGS Flags = {};
    D3DKMT_PRESENT Template = {};
    HRESULT hr;

    /* A redirected present whose token lists the buffers and the parts of them that changed */
    Template.Flags.RedirectedFlip = 1;
    Template.PresentHistoryToken.Model = D3DKMT_PM_REDIRECTED_COMPOSITION;
    Template.PresentHistoryToken.Token.Composition.hPrivateData = (ULONG64)(ULONG_PTR)Token;
    Flags.Blt = 1;

    hr = PresentBuffers(Template, Buffers, Count, TRUE, Flags.Value, DXGI_DDI_FLIP_INTERVAL_IMMEDIATE);

    /* Nothing being redirected right now is not the caller's failure */
    return (hr == DXGI_STATUS_NO_REDIRECTION) ? S_OK : hr;
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::SubmitFlipToken(
    _In_ HANDLE Token,
    _In_ UINT64 BindingId,
    _In_ UINT64 PresentId,
    _In_ UINT Flags,
    _In_ UINT SyncInterval,
    _In_reads_(Count) IUnknown* const* Buffers,
    _In_ UINT Count)
{
    DXGI_DDI_PRESENT_FLAGS DdiFlags = {};
    D3DKMT_PRESENT Template = {};

    Template.Flags.Value = RxFlipTokenPresentFlags;
    Template.PresentCount = (UINT)PresentId;
    Template.PresentHistoryToken.Model = D3DKMT_PM_FLIPMANAGER;
    Template.PresentHistoryToken.CompositionBindingId = BindingId;
    Template.PresentHistoryToken.Token.FlipManager.hPrivateData = (ULONG64)(ULONG_PTR)Token;

    if ((Flags & 7) == RxFlipTokenFlip)
        DdiFlags.Flip = 1;
    else
        DdiFlags.Blt = 1;
    if (Flags & RxFlipTokenTearing)
        DdiFlags.AllowTearing = 1;
    if (Flags & RxFlipTokenFlexible)
        DdiFlags.AllowFlexibleRefresh = 1;

    return PresentBuffers(Template, Buffers, Count, FALSE, DdiFlags.Value,
                          (SyncInterval < DXGI_DDI_FLIP_INTERVAL_FOUR) ? SyncInterval : DXGI_DDI_FLIP_INTERVAL_FOUR);
}

/* Sync channels and the flip manager */

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::OpenSyncChannel(
    _COM_Outptr_ IRxSyncChannel** Channel)
{
    RxSyncChannel* Created;

    if (Channel == nullptr)
        return E_INVALIDARG;

    Created = new (std::nothrow) RxSyncChannel(Device);
    *Channel = Created;
    return Created ? S_OK : E_OUTOFMEMORY;
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::OpenSynchronizedChannel(
    _In_ HANDLE Shared,
    _COM_Outptr_ IRxSyncChannel** Channel)
{
    UNREFERENCED_PARAMETER(Shared);

    /* Channels are never shared, so there is nothing to open */
    *Channel = nullptr;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::CancelFlipManagerPresent(
    _In_ LUID SurfaceLuid,
    _In_ UINT64 BindingId,
    _In_ UINT64 FirstPresentId)
{
    const KmtThunks* Kmt = RxGetKmtThunks();
    D3DKMT_CANCEL_PRESENTS Cancel = {};
    NTSTATUS Status;

    if (Kmt->CancelPresents == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    Cancel.cbSize = sizeof(Cancel);
    Cancel.hDevice = Device.GetKmDevice();
    Cancel.Operation = D3DKMT_CANCEL_PRESENTS_OPERATION_CANCEL_FROM;
    Cancel.CancelFromPresentId = FirstPresentId;
    Cancel.CompSurfaceLuid = SurfaceLuid;
    Cancel.BindId = BindingId;

    /* Nothing queued past that present is already the wanted outcome */
    Status = Kmt->CancelPresents(&Cancel);
    if (Status == STATUS_NOT_FOUND)
        return S_OK;
    return RxApiResult(RxHresultFromStatus(Status));
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::AllowVariableRefresh(VOID)
{
    /* The process property that lets presents run at a variable refresh rate */
    struct
    {
        UINT Type;
        UINT Size;
        UINT64 Reserved;
        VOID* Data;
        UINT64 Spare[2];
    } Property = {};
    BYTE Value[16] = { 1 };
    const KmtThunks* Kmt = RxGetKmtThunks();
    NTSTATUS Status;

    if (Kmt->SetProperties == nullptr)
        return S_OK;

    Property.Size = sizeof(Value);
    Property.Data = Value;
    Status = Kmt->SetProperties(&Property);

    /* A kernel that does not know the property leaves refresh as it is */
    if (NT_SUCCESS(Status) || Status == RxPropertyUnknown)
        return S_OK;
    return RxApiResult(RxHresultFromStatus(Status));
}

HRESULT
STDMETHODCALLTYPE
RxCompositionPartner::RetireFinishedPresents(
    _In_ LUID SurfaceLuid,
    _In_opt_ HANDLE Event)
{
    const KmtThunks* Kmt = RxGetKmtThunks();
    D3DKMT_CANCEL_PRESENTS Flush = {};

    if (Kmt->CancelPresents == nullptr)
        return DXGI_ERROR_UNSUPPORTED;

    Flush.cbSize = sizeof(Flush);
    Flush.hDevice = Device.GetKmDevice();
    Flush.Operation = D3DKMT_CANCEL_PRESENTS_OPERATION_FLUSH_COMPLETED_PRESENTS;
    Flush.CompSurfaceLuid = SurfaceLuid;
    Flush.hFlipManagerProcessedEvent = Event;
    return RxApiResult(RxHresultFromStatus(Kmt->CancelPresents(&Flush)));
}
