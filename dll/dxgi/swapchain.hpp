/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windowed swapchain presenting through the DWM redirection surface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "dxgiobjects.hpp"

#include <array>

struct ID3D11Texture2D;
class RxSwapChain;

/* Window property naming who owns a CoreWindow's root: 1 for a composition target, 2 for a swapchain */
inline constexpr WCHAR RxCoreWindowRootProperty[] = L"DCompCoreWindowRoot";
inline const HANDLE RxCoreWindowRootSwapChain = (HANDLE)2;

/*
 * DirectComposition asks a swapchain handed to SetContent for this and reads the composition
 * surface its buffers are bound to from slot 11. The slots before it follow the same table.
 */
inline constexpr GUID IID_RxSwapChainComposition = { 0x7652c85a, 0x0df5, 0x4567, { 0xbc, 0xdd, 0x81, 0x76, 0xa3, 0x32, 0xb9, 0x9b } };

struct IRxSwapChainComposition : public IDXGIDeviceSubObject
{
    virtual
    HRESULT
    STDMETHODCALLTYPE
    QuerySurface(
        _Out_ HANDLE* Surface) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    SetAlpha(
        _In_ DXGI_ALPHA_MODE Mode) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    QueryPartnerStats(
        _Out_ VOID* Statistics) = 0;

    virtual
    HRESULT
    STDMETHODCALLTYPE
    QuerySurfaceId(
        _Out_ UINT64* Handle) = 0;
};

/* A tear-off of RxSwapChain: lifetime, private data and QueryInterface stay with the swapchain */
class RxSwapChainComposition final : public IRxSwapChainComposition
{
public:
    explicit RxSwapChainComposition(
        _In_ RxSwapChain& Owner)
        : SwapChain(Owner)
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
    SetPrivateData(
        _In_ REFGUID Name,
        _In_ UINT DataSize,
        _In_reads_bytes_(DataSize) const void* pData) override;

    HRESULT
    STDMETHODCALLTYPE
    SetPrivateDataInterface(
        _In_ REFGUID Name,
        _In_opt_ const IUnknown* pUnknown) override;

    HRESULT
    STDMETHODCALLTYPE
    GetPrivateData(
        _In_ REFGUID Name,
        _Inout_ UINT* pDataSize,
        _Out_writes_bytes_(*pDataSize) void* pData) override;

    HRESULT
    STDMETHODCALLTYPE
    GetParent(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppParent) override;

    HRESULT
    STDMETHODCALLTYPE
    GetDevice(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppDevice) override;

    HRESULT
    STDMETHODCALLTYPE
    QuerySurface(
        _Out_ HANDLE* Surface) override;

    HRESULT
    STDMETHODCALLTYPE
    SetAlpha(
        _In_ DXGI_ALPHA_MODE Mode) override;

    HRESULT
    STDMETHODCALLTYPE
    QueryPartnerStats(
        _Out_ VOID* Statistics) override;

    HRESULT
    STDMETHODCALLTYPE
    QuerySurfaceId(
        _Out_ UINT64* Handle) override;

private:
    RxSwapChain& SwapChain;
};

class RxSwapChain final : public IDXGISwapChain4, public IDXGIDecodeSwapChain, public IDXGISwapChainMedia
{
public:
    /*
     * Surface is a composition surface handle the buffers are bound to instead of one of the
     * swapchain's own. DecodeBuffers makes a decode swapchain whose buffers are the slices of
     * that decoder output texture.
     */
    static
    HRESULT
    Create(
        _In_ RxDxgiFactory& Factory,
        _In_ IRxPresentDevice* Device,
        _In_ HWND Window,
        _In_ const DXGI_SWAP_CHAIN_DESC1& Desc,
        _In_opt_ const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* FullscreenDesc,
        _Outptr_ RxSwapChain** SwapChain,
        _In_opt_ HANDLE Surface = NULL,
        _In_opt_ IUnknown* DecodeBuffers = nullptr);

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

#include "swapchain.inl"

    /* IDXGIDecodeSwapChain */
    HRESULT
    STDMETHODCALLTYPE
    PresentBuffer(
        _In_ UINT BufferToPresent,
        _In_ UINT SyncInterval,
        _In_ UINT Flags) override;

    HRESULT
    STDMETHODCALLTYPE
    SetSourceRect(
        _In_ const RECT* pRect) override;

    HRESULT
    STDMETHODCALLTYPE
    SetTargetRect(
        _In_ const RECT* pRect) override;

    HRESULT
    STDMETHODCALLTYPE
    SetDestSize(
        _In_ UINT Width,
        _In_ UINT Height) override;

    HRESULT
    STDMETHODCALLTYPE
    GetSourceRect(
        _Out_ RECT* pRect) override;

    HRESULT
    STDMETHODCALLTYPE
    GetTargetRect(
        _Out_ RECT* pRect) override;

    HRESULT
    STDMETHODCALLTYPE
    GetDestSize(
        _Out_ UINT* pWidth,
        _Out_ UINT* pHeight) override;

    HRESULT
    STDMETHODCALLTYPE
    SetColorSpace(
        _In_ DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS ColorSpace) override;

    DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS
    STDMETHODCALLTYPE
    GetColorSpace(VOID) override;

    /* IDXGISwapChainMedia */
    HRESULT
    STDMETHODCALLTYPE
    GetFrameStatisticsMedia(
        _Out_ DXGI_FRAME_STATISTICS_MEDIA* pStats) override;

    HRESULT
    STDMETHODCALLTYPE
    SetPresentDuration(
        _In_ UINT Duration) override;

    HRESULT
    STDMETHODCALLTYPE
    CheckPresentDurationSupport(
        _In_ UINT DesiredPresentDuration,
        _Out_ UINT* pClosestSmallerPresentDuration,
        _Out_ UINT* pClosestLargerPresentDuration) override;

    HWND
    GetWindow() const
    {
        return Window;
    }

    /* A CoreWindow swapchain renders to the window's HWND but answers for the CoreWindow */
    VOID
    AttachCoreWindow(
        _In_ IUnknown* Owner);

    IUnknown*
    GetCoreWindowIdentity() const
    {
        return CoreWindow;
    }

    /* DXGI_MWA flags from the factory; without NO_WINDOW_CHANGES the window's messages are watched */
    VOID
    SetWindowAssociation(
        _In_ UINT Flags);

    /* Alt+Enter reached the window */
    VOID
    OnAltEnter();

private:
    /* How DWM wants this window's frames: the order matches what the shared surface call reports */
    enum class Redirection
    {
        Surface,
        GdiSurface,
        GdiBlt,
        NotComposed
    };

    friend class RxSwapChainComposition;

    RxSwapChain(
        _In_ RxDxgiFactory& Factory,
        _In_ IRxPresentDevice* Device,
        _In_ HWND Window);

    ~RxSwapChain();

    HRESULT
    AllocateBuffers();

    VOID
    ReleaseBuffers();

    VOID
    LeaveFullscreen();

    /* Takes the window fullscreen on Target, or on the output holding it when Target is NULL */
    HRESULT
    EnterFullscreen(
        _In_opt_ IDXGIOutput* Target);

    /* Switches the output to the mode closest to Wanted when that is not the mode it shows */
    HRESULT
    ApplyTargetMode(
        _In_ IDXGIOutput* Output,
        _In_ const DXGI_MODE_DESC& Wanted);

    /* Stretches the window over the whole output, above other windows */
    VOID
    CoverOutput(
        _In_ IDXGIOutput* Output);

    VOID
    KeepPreviousFrame(
        _In_ const DXGI_PRESENT_PARAMETERS& Parameters);

    VOID
    CopyRegion(
        _In_ IUnknown* Source,
        _In_ HRGN Region,
        _In_ POINT Offset);

    BOOLEAN
    AreBuffersReleased();

    /* Direct3D 12: buffers keep their identities and the back buffer index moves on each present */
    BOOLEAN
    IsDirect3D12() const
    {
        return Queue != nullptr;
    }

    /* The buffer the application draws the next frame into */
    UINT
    BackBufferIndex() const
    {
        return IsDirect3D12() ? CurrentIndex : 0;
    }

    /* The device or queue a buffer is presented through */
    IRxPresentDevice*
    PresenterOf(
        _In_ UINT Index) const
    {
        return Index < BufferQueues.size() ? BufferQueues[Index] : Device;
    }

    /* A Direct3D 12 present moves the back buffer index the way flip model rotation would */
    VOID
    AdvanceBackBuffer();

    /* Waits for the GPU to be done with the buffers on every queue they were presented on */
    VOID
    WaitForPresentQueues();

    VOID
    ReleaseBufferQueues();

    /* ResizeBuffers, and ResizeBuffers1 when IsPerQueue names a queue and node for each buffer */
    HRESULT
    Resize(
        _In_ UINT BufferCount,
        _In_ UINT Width,
        _In_ UINT Height,
        _In_ DXGI_FORMAT NewFormat,
        _In_ UINT SwapChainFlags,
        _In_ BOOLEAN IsPerQueue,
        _In_reads_opt_(BufferCount) const UINT* NodeMasks,
        _In_reads_opt_(BufferCount) IUnknown* const* Queues);

    /* Asks DWM for the window's surface and opens it when it changed */
    Redirection
    PrepareRedirection(
        _In_ UINT SyncInterval,
        _Out_ UINT64* UpdateId);

    HRESULT
    PresentByCopy(
        _In_ UINT SyncInterval);

    /* Flip model through a composition surface; see swapchainflip.cpp */
    BOOLEAN
    UsesFlipPresent() const;

    HRESULT
    OpenCompositionSurface();

    HRESULT
    BindBuffers();

    VOID
    UnbindBuffers();

    /* Slice names the decoder output slice a decode swapchain shows; others pass RxNoSlice */
    HRESULT
    PresentFlip(
        _In_ UINT SyncInterval,
        _In_ UINT Flags,
        _In_ UINT Slice);

    BOOLEAN
    IsDecode() const
    {
        return DecodeTexture != nullptr;
    }

    BOOLEAN
    IsColorSpaceSupported(
        _In_ DXGI_COLOR_SPACE_TYPE ColorSpace);

    /* Video buffers: a decode swapchain, or a composition swapchain of a video format */
    BOOLEAN
    IsVideo() const;

    /* With no compositor, the kernel copies the frame straight into the window's visible part of the screen */
    HRESULT
    PresentToWindow(
        _In_ UINT SyncInterval);

    /* Last resort when the kernel will not take a window present: read back and draw with GDI */
    HRESULT
    PresentGdi(
        _In_ UINT SyncInterval);

    VOID
    ReleaseGdiCopies();

    /* The D3D11 back buffer as BGRA rows, through copies kept until the buffers change */
    HRESULT
    ReadBackBuffer11(
        _Out_ std::vector<UINT>* Pixels,
        _Out_ UINT* Width,
        _Out_ UINT* Height);

    LONG RefCount = 1;
    RxDxgiFactory& Factory;
    IRxPresentDevice* Device;
    LUID AdapterLuid = {};

    /* The Direct3D 12 queue the swapchain was made with, held through Device; NULL for D3D11 */
    IRxPresentQueue* Queue = nullptr;

    /* The queue each Direct3D 12 buffer presents on after ResizeBuffers1, referenced; empty means Device */
    std::vector<IRxPresentDevice*> BufferQueues;

    /* Blt presents are marked cross adapter when the adapter can share resources that way */
    BOOLEAN IsCrossAdapter = FALSE;
    /* NULL for a swapchain made for composition: DirectComposition shows its surface instead */
    HWND Window;
    /* IUnknown identity of the CoreWindow this swapchain was made for, if any */
    IUnknown* CoreWindow = nullptr;
    DXGI_SWAP_CHAIN_DESC1 Desc = {};
    RxSwapChainComposition Composition;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC FullscreenDesc = {};
    std::vector<IUnknown*> Buffers;

    /* Fullscreen covers the target output with the window; its windowed look is kept to put back */
    IDXGIOutput* FullscreenTarget = nullptr;
    LONG_PTR WindowedStyle = 0;
    LONG_PTR WindowedExStyle = 0;
    RECT WindowedRect = {};

    /* The display whose mode fullscreen changed, put back to its registry mode on leaving */
    BOOLEAN IsModeChanged = FALSE;
    WCHAR ModeDevice[CCHDEVICENAME] = {};

    /* Watches the window's thread for Alt+Enter */
    HHOOK WindowHook = NULL;

    HANDLE SharedSurface = NULL;
    IUnknown* RedirectionSurface = nullptr;

    /* Flip model: the surface DWM shows and this swapchain's binding of its buffers to it */
    HANDLE CompositionSurface = NULL;
    UINT64 BindingId = 0;
    BOOLEAN IsBound = FALSE;
    UINT FlipFence = 0;
    HANDLE FlipFenceHandle = NULL;
    UINT64 FenceValue = 0;
    std::vector<HANDLE> SharedBuffers;

    /* GDI presents: the CPU readable copy of the back buffer, and a resolve target when it is multisampled */
    ID3D11Texture2D* GdiStaging = nullptr;
    ID3D11Texture2D* GdiResolved = nullptr;
    UINT CurrentIndex = 0;
    UINT PresentedIndex = 0;

    std::array<RxPresentContext, 4> Contexts;
    UINT NextContext = 0;
    UINT PresentCount = 0;

    UINT AssociationFlags = 0;

    /* Frame latency semaphore, only for swapchains made with the waitable flag */
    HANDLE LatencySemaphore = NULL;
    UINT MaximumLatency = 1;
    DXGI_RGBA Background = { 0.0f, 0.0f, 0.0f, 1.0f };
    UINT SourceWidth = 0;
    UINT SourceHeight = 0;
    DXGI_COLOR_SPACE_TYPE CurrentColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;

    /* Decode swapchains: the decoder's texture, and where its picture lands in the visual */
    IUnknown* DecodeTexture = nullptr;
    IRxVideoPresentDevice* VideoPresenter = nullptr;
    RECT DecodeSource = {};
    RECT DecodeTarget = {};
    UINT DecodeWidth = 0;
    UINT DecodeHeight = 0;
    DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS DecodeColorFlags = (DXGI_MULTIPLANE_OVERLAY_YCbCr_FLAGS)0;

    /* What SetPresentDuration asked for, in 100 ns units; zero is the display's own timing */
    UINT PresentDuration = 0;
    DXGI_HDR_METADATA_TYPE MetadataType = DXGI_HDR_METADATA_TYPE_NONE;
    BOOLEAN IsMetadataChanged = FALSE;

    /* The last presented buffer still holds a whole frame, so partial presents can build on it */
    BOOLEAN IsPreviousFrameValid = FALSE;
    BYTE Metadata[sizeof(DXGI_HDR_METADATA_HDR10PLUS)] = {};
    DXGI_MODE_ROTATION Rotation = DXGI_MODE_ROTATION_IDENTITY;
    RxPrivateDataStore PrivateData;
};

/* Formats a YUV video swapchain may have */
BOOLEAN
RxIsVideoBufferFormat(
    _In_ DXGI_FORMAT Format);

/* What PresentFlip is given for swapchains that are not decode swapchains */
constexpr UINT RxNoSlice = ~0u;

/* Writes the back buffer to reactx-frame-<n>.bmp when dumpframes= in reactx.ini lists that present */
VOID
RxDumpFrame(
    _In_ IUnknown* Buffer,
    _In_ UINT PresentNumber);

/* The same for a Direct3D 12 buffer, read back on the queue it is presented on */
VOID
RxDumpFrame12(
    _In_ IUnknown* Queue,
    _In_ IUnknown* Buffer,
    _In_ UINT PresentNumber);

/*
 * Copies a Direct3D 12 buffer to memory as 32 bit BGRA rows, after the work already on the queue.
 * Pixels gets Width * Height values.
 */
HRESULT
RxReadBuffer12(
    _In_ IUnknown* Queue,
    _In_ IUnknown* Buffer,
    _Out_ std::vector<UINT>* Pixels,
    _Out_ UINT* Width,
    _Out_ UINT* Height);

/* How present=window or present=gdi in reactx.ini overrides the normal choice */
enum class RxPresentOverride
{
    None,
    Window,
    Gdi
};

RxPresentOverride
RxGetPresentOverride(VOID);

/* Waits out a sync interval on the output's vertical blank, or roughly when that is not available */
VOID
RxWaitForInterval(
    _In_ IDXGISwapChain* SwapChain,
    _In_ UINT SyncInterval);

/* One row of a back buffer format as 32 bit BGRA; FALSE for formats a swapchain can not have */
BOOLEAN
RxConvertRowToBgra(
    _In_ DXGI_FORMAT Format,
    _In_reads_bytes_(Width * 8) const BYTE* Source,
    _Out_writes_(Width) UINT* Destination,
    _In_ UINT Width);
