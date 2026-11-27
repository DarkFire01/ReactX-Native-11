/*
 * PROJECT:     ReactX DXGI runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The output interface the desktop window manager composes to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "dxgiobjects.hpp"

/* Windows reports this when there is no target, and always composes in BGRA */
constexpr UINT RxNoVidPnTarget = 0xFFFFFFFF;

const LUID&
RxDxgiOutput::GetAdapterLuid() const
{
    return Adapter->GetLuid();
}

/* True while any process duplicates this output; the kernel counts them per source */
BOOL
STDMETHODCALLTYPE
RxDxgiOutput::HasDDAClient()
{
    D3DKMT_OUTPUTDUPLCONTEXTSCOUNT Count = {};
    D3DKMT_QUERYADAPTERINFO Query = {};

    Count.VidPnSourceId = Info.VidPnSourceId;
    Query.hAdapter = KmtAdapter;
    Query.Type = KMTQAITYPE_OUTPUTDUPLCONTEXTSCOUNT;
    Query.pPrivateDriverData = &Count;
    Query.PrivateDriverDataSize = sizeof(Count);
    if (!NT_SUCCESS(RxGetKmtThunks()->QueryAdapterInfo(&Query)))
        return FALSE;

    return Count.OutputDuplicationCount != 0;
}

/* What dxgkrnl committed for a source. A DWM primary is checked against exactly this, not GDI's copy */
struct RxActiveSourceMode
{
    UINT Width;
    UINT Height;
    DISPLAYCONFIG_RATIONAL RefreshRate;
    DISPLAYCONFIG_SCANLINE_ORDERING ScanlineOrdering;
    DISPLAYCONFIG_ROTATION Rotation;
};

static
BOOLEAN
RxQueryActiveSourceMode(
    _In_ const LUID& AdapterLuid,
    _In_ UINT VidPnSourceId,
    _Out_ RxActiveSourceMode* Mode)
{
    const RxDisplayConfigRoutines* Config = RxGetDisplayConfig();
    std::vector<DISPLAYCONFIG_PATH_INFO> Paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> Modes;
    UINT32 PathCount;
    UINT32 ModeCount;
    LONG Error;

    if (Config == nullptr)
        return FALSE;

    /* The configuration can change between the two calls, then the sizes are asked for again */
    do
    {
        if (Config->GetBufferSizes(QDC_ONLY_ACTIVE_PATHS, &PathCount, &ModeCount) != ERROR_SUCCESS)
            return FALSE;

        Paths.resize(PathCount);
        Modes.resize(ModeCount);
        Error = Config->Query(QDC_ONLY_ACTIVE_PATHS, &PathCount, Paths.data(), &ModeCount, Modes.data(), nullptr);
    } while (Error == ERROR_INSUFFICIENT_BUFFER);

    if (Error != ERROR_SUCCESS)
        return FALSE;

    for (UINT32 Index = 0; Index < PathCount; Index++)
    {
        const DISPLAYCONFIG_PATH_INFO& Path = Paths[Index];
        const DISPLAYCONFIG_MODE_INFO* Source;

        /* A clone shows up once per target, each with the mode of the one source */
        if (!(Path.flags & DISPLAYCONFIG_PATH_ACTIVE) ||
            Path.sourceInfo.adapterId.LowPart != AdapterLuid.LowPart ||
            Path.sourceInfo.adapterId.HighPart != AdapterLuid.HighPart ||
            Path.sourceInfo.id != VidPnSourceId ||
            Path.sourceInfo.modeInfoIdx >= ModeCount)
        {
            continue;
        }

        Source = &Modes[Path.sourceInfo.modeInfoIdx];
        if (Source->infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE ||
            Source->sourceMode.width == 0 || Source->sourceMode.height == 0)
        {
            continue;
        }

        *Mode = {};
        Mode->Width = Source->sourceMode.width;
        Mode->Height = Source->sourceMode.height;
        Mode->RefreshRate = Path.targetInfo.refreshRate;
        Mode->ScanlineOrdering = Path.targetInfo.scanLineOrdering;
        Mode->Rotation = Path.targetInfo.rotation;
        return TRUE;
    }

    return FALSE;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::GetDesc(
    _Out_ DXGI_OUTPUT_DWM_DESC* pDesc)
{
    RxActiveSourceMode Active;
    DEVMODEW Current = {};

    if (pDesc == nullptr)
        return E_INVALIDARG;

    *pDesc = {};
    Current.dmSize = sizeof(Current);
    if (!EnumDisplaySettingsW(Info.DeviceName, ENUM_CURRENT_SETTINGS, &Current))
        return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;

    pDesc->AdapterLuid = GetAdapterLuid();
    pDesc->VidPnSourceId = Info.VidPnSourceId;
    pDesc->VidPnTargetId = RxNoVidPnTarget;
    pDesc->Width = Current.dmPelsWidth;
    pDesc->Height = Current.dmPelsHeight;
    pDesc->Format = DXGI_FORMAT_B8G8R8A8_UNORM;

    /* A fixed rate display reports the same rate as its range */
    pDesc->RefreshRate.Numerator = Current.dmDisplayFrequency > 1 ? Current.dmDisplayFrequency : 60;
    pDesc->RefreshRate.Denominator = 1;
    pDesc->MinimumRefreshRate = pDesc->RefreshRate;
    pDesc->MaximumRefreshRate = pDesc->RefreshRate;
    pDesc->RefreshMultiplier = 1;
    pDesc->Rotation = (DXGI_MODE_ROTATION)(Current.dmDisplayOrientation + DXGI_MODE_ROTATION_IDENTITY);
    pDesc->ScanlineOrdering = (Current.dmDisplayFlags & DM_INTERLACED) ? DXGI_MODE_SCANLINE_ORDER_UPPER_FIELD_FIRST
                                                                         : DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;
    pDesc->SdrWhiteLevel = 1.0f;

    /*
     * GDI's copy of the mode is only the fallback. The kernel holds the DWM's primary to the committed
     * size and rotation, and to the exact rational refresh rate, which GDI only has rounded.
     */
    if (RxQueryActiveSourceMode(pDesc->AdapterLuid, Info.VidPnSourceId, &Active))
    {
        if (Active.Width != pDesc->Width || Active.Height != pDesc->Height ||
            (UINT)Active.Rotation != (UINT)pDesc->Rotation)
        {
            RX_TRACE(L"source %u is %ux%u rotation %u to the kernel but %ux%u rotation %u to GDI", Info.VidPnSourceId,
                     Active.Width, Active.Height, (UINT)Active.Rotation, pDesc->Width, pDesc->Height,
                     (UINT)pDesc->Rotation);
        }

        RX_TRACE(L"source %u runs %ux%u at %u/%u Hz, GDI says %u Hz", Info.VidPnSourceId, Active.Width, Active.Height,
                 Active.RefreshRate.Numerator, Active.RefreshRate.Denominator, Current.dmDisplayFrequency);

        pDesc->Width = Active.Width;
        pDesc->Height = Active.Height;

        if (Active.RefreshRate.Numerator != 0 && Active.RefreshRate.Denominator != 0)
        {
            pDesc->RefreshRate.Numerator = Active.RefreshRate.Numerator;
            pDesc->RefreshRate.Denominator = Active.RefreshRate.Denominator;
            pDesc->MinimumRefreshRate = pDesc->RefreshRate;
            pDesc->MaximumRefreshRate = pDesc->RefreshRate;
        }

        if (Active.Rotation >= DISPLAYCONFIG_ROTATION_IDENTITY && Active.Rotation <= DISPLAYCONFIG_ROTATION_ROTATE270)
            pDesc->Rotation = (DXGI_MODE_ROTATION)Active.Rotation;

        if (Active.ScanlineOrdering == DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE)
            pDesc->ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;
        else if (Active.ScanlineOrdering == DISPLAYCONFIG_SCANLINE_ORDERING_INTERLACED_UPPERFIELDFIRST)
            pDesc->ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UPPER_FIELD_FIRST;
        else if (Active.ScanlineOrdering == DISPLAYCONFIG_SCANLINE_ORDERING_INTERLACED_LOWERFIELDFIRST)
            pDesc->ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_LOWER_FIELD_FIRST;
    }

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::FindClosestMatchingModeFromDesktop(
    _In_ const DXGI_MODE_DESC1* pModeToMatch,
    _Out_ DXGI_MODE_DESC1* pClosestMatch,
    _In_opt_ IUnknown* pConcernedDevice)
{
    return FindClosestMatchingMode1(pModeToMatch, pClosestMatch, pConcernedDevice);
}

/* Returns at the next vertical blank, or sooner when one of the objects is already signaled */
HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::WaitForVBlankOrObjects(
    _In_ UINT Count,
    _In_reads_(Count) const HANDLE* pHandles)
{
    if (Count > MAXIMUM_WAIT_OBJECTS || (Count != 0 && pHandles == nullptr))
        return DXGI_ERROR_INVALID_CALL;

    if (Count != 0 && WaitForMultipleObjects(Count, pHandles, FALSE, 0) < WAIT_OBJECT_0 + Count)
        return S_OK;

    return WaitForVBlank();
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::SetSyncRefreshCountWaitTarget(
    _In_ UINT Target)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::GetFrameStatisticsDWM(
    _Out_ DXGI_FRAME_STATISTICS_DWM* pStats)
{
    if (pStats == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pStats = {};
    return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::GetVBlankEvent(
    _Out_ HANDLE* pEvent)
{
    if (pEvent == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pEvent = NULL;
    return DXGI_ERROR_UNSUPPORTED;
}

BOOL
STDMETHODCALLTYPE
RxDxgiOutput::IsIndependentFlipSupported()
{
    return FALSE;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::GetMultiplaneOverlayCaps(
    _In_ IUnknown* pDevice,
    _Out_ DXGI_MULTIPLANE_OVERLAY_CAPS* pCaps)
{
    return DXGI_ERROR_UNSUPPORTED;
}

HRESULT
STDMETHODCALLTYPE
RxDxgiOutput::GetStereoCaps(
    _Out_ UINT* pCaps)
{
    if (pCaps == nullptr)
        return DXGI_ERROR_INVALID_CALL;

    *pCaps = 0;
    return S_OK;
}
