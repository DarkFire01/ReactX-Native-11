/*
 * PROJECT:     ReactX Direct3D 11 runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The device interface DirectComposition asks a Direct3D 11 device for
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

#include <array>

class RxDevice;

/*
 * dcomp.dll queries the device for this by IID and calls it by slot, so the IIDs and
 * the method order follow what it expects. The two older IIDs reach the same table.
 */
DEFINE_GUID(IID_RxCompositionPartner, 0x26c5dc23, 0xe49c, 0x4b0a, 0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32);
DEFINE_GUID(IID_RxCompositionPartner1, 0x9ea90e78, 0x15ac, 0x48b4, 0x83, 0xc9, 0x66, 0x4c, 0xab, 0x2f, 0x71, 0xcd);
DEFINE_GUID(IID_RxCompositionPartner0, 0x7334140e, 0xd155, 0x4c70, 0x96, 0xf5, 0xb6, 0xdb, 0xcc, 0x27, 0x3f, 0x88);

/* What a sync channel answers QueryInterface for, besides ID3D11DeviceChild */
DEFINE_GUID(IID_RxSyncChannel, 0xbd62e59f, 0x6081, 0x4a21, 0xb1, 0x84, 0x66, 0xad, 0x7c, 0x0f, 0xa4, 0x52);

/* Names the one kind of data a sync channel takes: the flip manager token a present belongs to */
DEFINE_GUID(RxSyncChannelTokenData, 0x50c8fad0, 0x1317, 0x4931, 0xbb, 0x75, 0x1e, 0x89, 0x58, 0xfa, 0x48, 0x5c);

/* One piece of data handed to a sync channel */
struct RxSyncChannelData
{
    GUID Kind;
    SIZE_T Size;
    const VOID* Data;
};

/* A channel the compositor sends finished frames through, each released when a fence reaches a value */
struct IRxSyncChannel : public ID3D11DeviceChild
{
    virtual
    HRESULT
    STDMETHODCALLTYPE
    SubmitData(
        _In_ ID3D11Fence* Fence,
        _In_ UINT64 Value,
        _In_ UINT Count,
        _In_reads_(Count) const RxSyncChannelData* Data) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    CreateSharedHandle(
        _In_opt_ const SECURITY_ATTRIBUTES* Attributes,
        _In_ DWORD Access,
        _In_opt_ LPCWSTR Name,
        _Out_ HANDLE* Handle) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    PopReceivedData(
        _COM_Outptr_ IUnknown** Data) = 0;
};

struct IRxCompositionPartner : public IUnknown
{
    /* Guarded textures: rendering to one stays inside its guard rect while support is on */
    virtual
    HRESULT
    STDMETHODCALLTYPE
    GuardOn(VOID) = 0;

    virtual
    VOID
    STDMETHODCALLTYPE
    GuardOff(VOID) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    MakeGuardedTexture(
        _In_ const D3D11_TEXTURE2D_DESC* Desc,
        _In_opt_ const D3D11_SUBRESOURCE_DATA* InitialData,
        _COM_Outptr_ ID3D11Texture2D** Texture) = 0;

    virtual
    VOID
    STDMETHODCALLTYPE
    PutGuardRect(
        _In_ ID3D11Texture2D* Texture,
        _In_ RECT Rect) = 0;

    virtual
    VOID
    STDMETHODCALLTYPE
    ClearGuardRect(
        _In_ ID3D11Texture2D* Texture) = 0;

    virtual
    VOID
    STDMETHODCALLTYPE
    DropGuard(
        _In_ ID3D11Texture2D* Texture) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    OfferForPartner(
        _In_ UINT NumResources,
        _In_reads_(NumResources) IDXGIResource* const* Resources,
        _In_ DXGI_OFFER_RESOURCE_PRIORITY Priority,
        _In_ UINT Flags) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    ReclaimResourcesInternal(
        _In_ UINT NumResources,
        _In_reads_(NumResources) IDXGIResource* const* Resources,
        _Out_writes_opt_(NumResources) DXGI_RECLAIM_RESOURCE_RESULTS* Results) = 0;

    virtual
    UINT
    STDMETHODCALLTYPE
    GetPartnerCaps(VOID) = 0;

    /*
     * A texture the compositor reads in place: shared with the kernel and bound by itself to a
     * composition surface of its own. Usage takes DXGI_USAGE bits; bit 0 of Flags makes it GDI compatible.
     */
    virtual
    HRESULT
    STDMETHODCALLTYPE
    MakeCompositionBuffer(
        _In_ UINT Width,
        _In_ UINT Height,
        _In_ DXGI_FORMAT Format,
        _In_ BOOL Stereo,
        _In_ UINT Usage,
        _In_ UINT Flags,
        _In_ REFIID Riid,
        _Out_ HANDLE* Surface,
        _COM_Outptr_ VOID** Buffer) = 0;

    /* Presents composition buffers under a token the compositor made for this frame */
    virtual
    HRESULT
    STDMETHODCALLTYPE
    ShowCompositionBuffers(
        _In_ HANDLE Token,
        _In_reads_(Count) IUnknown* const* Buffers,
        _In_ UINT Count) = 0;

    virtual
    VOID
    STDMETHODCALLTYPE
    QueryGuardRect(
        _In_ ID3D11Texture2D* Texture,
        _Out_opt_ BOOL* IsGuarded,
        _Out_opt_ RECT* Rect) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    OpenSyncChannel(
        _COM_Outptr_ IRxSyncChannel** Channel) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    OpenSynchronizedChannel(
        _In_ HANDLE Shared,
        _COM_Outptr_ IRxSyncChannel** Channel) = 0;

    /* Presents buffers as one frame of a flip manager binding */
    virtual
    HRESULT
    STDMETHODCALLTYPE
    SubmitFlipToken(
        _In_ HANDLE Token,
        _In_ UINT64 BindingId,
        _In_ UINT64 PresentId,
        _In_ UINT Flags,
        _In_ UINT SyncInterval,
        _In_reads_(Count) IUnknown* const* Buffers,
        _In_ UINT Count) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    CancelFlipManagerPresent(
        _In_ LUID SurfaceLuid,
        _In_ UINT64 BindingId,
        _In_ UINT64 FirstPresentId) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    AllowVariableRefresh(VOID) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    RetireFinishedPresents(
        _In_ LUID SurfaceLuid,
        _In_opt_ HANDLE Event) = 0;
};

/* A tear-off of RxDevice: same lifetime, QueryInterface goes back to the device */
class RxCompositionPartner final : public IRxCompositionPartner
{
public:
    explicit RxCompositionPartner(
        _In_ RxDevice& Owner)
        : Device(Owner)
    {
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override;

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override;

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    GuardOn(VOID) override;

    VOID
    STDMETHODCALLTYPE
    GuardOff(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    MakeGuardedTexture(
        _In_ const D3D11_TEXTURE2D_DESC* Desc,
        _In_opt_ const D3D11_SUBRESOURCE_DATA* InitialData,
        _COM_Outptr_ ID3D11Texture2D** Texture) override;

    VOID
    STDMETHODCALLTYPE
    PutGuardRect(
        _In_ ID3D11Texture2D* Texture,
        _In_ RECT Rect) override;

    VOID
    STDMETHODCALLTYPE
    ClearGuardRect(
        _In_ ID3D11Texture2D* Texture) override;

    VOID
    STDMETHODCALLTYPE
    DropGuard(
        _In_ ID3D11Texture2D* Texture) override;

    HRESULT
    STDMETHODCALLTYPE
    OfferForPartner(
        _In_ UINT NumResources,
        _In_reads_(NumResources) IDXGIResource* const* Resources,
        _In_ DXGI_OFFER_RESOURCE_PRIORITY Priority,
        _In_ UINT Flags) override;

    HRESULT
    STDMETHODCALLTYPE
    ReclaimResourcesInternal(
        _In_ UINT NumResources,
        _In_reads_(NumResources) IDXGIResource* const* Resources,
        _Out_writes_opt_(NumResources) DXGI_RECLAIM_RESOURCE_RESULTS* Results) override;

    UINT
    STDMETHODCALLTYPE
    GetPartnerCaps(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    MakeCompositionBuffer(
        _In_ UINT Width,
        _In_ UINT Height,
        _In_ DXGI_FORMAT Format,
        _In_ BOOL Stereo,
        _In_ UINT Usage,
        _In_ UINT Flags,
        _In_ REFIID Riid,
        _Out_ HANDLE* Surface,
        _COM_Outptr_ VOID** Buffer) override;

    HRESULT
    STDMETHODCALLTYPE
    ShowCompositionBuffers(
        _In_ HANDLE Token,
        _In_reads_(Count) IUnknown* const* Buffers,
        _In_ UINT Count) override;

    VOID
    STDMETHODCALLTYPE
    QueryGuardRect(
        _In_ ID3D11Texture2D* Texture,
        _Out_opt_ BOOL* IsGuarded,
        _Out_opt_ RECT* Rect) override;

    HRESULT
    STDMETHODCALLTYPE
    OpenSyncChannel(
        _COM_Outptr_ IRxSyncChannel** Channel) override;

    HRESULT
    STDMETHODCALLTYPE
    OpenSynchronizedChannel(
        _In_ HANDLE Shared,
        _COM_Outptr_ IRxSyncChannel** Channel) override;

    HRESULT
    STDMETHODCALLTYPE
    SubmitFlipToken(
        _In_ HANDLE Token,
        _In_ UINT64 BindingId,
        _In_ UINT64 PresentId,
        _In_ UINT Flags,
        _In_ UINT SyncInterval,
        _In_reads_(Count) IUnknown* const* Buffers,
        _In_ UINT Count) override;

    HRESULT
    STDMETHODCALLTYPE
    CancelFlipManagerPresent(
        _In_ LUID SurfaceLuid,
        _In_ UINT64 BindingId,
        _In_ UINT64 FirstPresentId) override;

    HRESULT
    STDMETHODCALLTYPE
    AllowVariableRefresh(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    RetireFinishedPresents(
        _In_ LUID SurfaceLuid,
        _In_opt_ HANDLE Event) override;

private:
    /* Presents Buffers with Template filled in by the caller; only buffers made here are accepted */
    HRESULT
    PresentBuffers(
        _In_ const D3DKMT_PRESENT& Template,
        _In_reads_(Count) IUnknown* const* Buffers,
        _In_ UINT Count,
        _In_ BOOLEAN NeedsCompositionBuffers,
        _In_ UINT Flags,
        _In_ UINT SyncInterval);

    RxDevice& Device;
    LONG GuardSupportCount = 0;

    /* The UMD may call back after a present returns, so each one gets its own slot */
    SRWLOCK PresentLock = SRWLOCK_INIT;
    std::array<RxPresentContext, 4> Contexts = {};
    UINT NextContext = 0;
};
