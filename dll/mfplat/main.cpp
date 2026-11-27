/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module entry point and platform startup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

extern const WCHAR RxTraceModule[] = L"mfplat";

/* The highest major version MFStartup accepts */
#define MP_HIGHEST_MAJOR_VERSION    0x00020000

/* The platform flags before any startup, which the platform stopping restores */
#define MP_DEFAULT_PLATFORM_FLAGS   0xFFFFFFFF

/* Platform flag that a startup without MFSTARTUP_NOSOCKET clears for good */
#define MP_PLATFORM_FLAG_NOSOCKET   0x00000001

HINSTANCE MpInstance;

/* What the last successful MFStartup asked for, as MFGetPlatformVersion and MFGetPlatformFlags report it */
static CRITICAL_SECTION MpPlatformSection;
static ULONG MpPlatformVersion;
static ULONG MpPlatformFlags = MP_DEFAULT_PLATFORM_FLAGS;

/* The platform count lives in rtworkq, which answers for its own queues only while started */
BOOLEAN
MpIsStarted(VOID)
{
    return SUCCEEDED(RtwqLockWorkQueue(MFASYNC_CALLBACK_QUEUE_STANDARD));
}

STDAPI
MFStartup(
    ULONG Version,
    DWORD dwFlags)
{
    HRESULT hr;

    if ((Version & 0xFFFF0000) > MP_HIGHEST_MAJOR_VERSION)
        return MF_E_BAD_STARTUP_VERSION;

    EnterCriticalSection(&MpPlatformSection);
    MpPlatformVersion = Version;
    if (!MpIsStarted())
        MpPlatformFlags = MP_DEFAULT_PLATFORM_FLAGS;
    if ((dwFlags & MFSTARTUP_NOSOCKET) == 0)
        MpPlatformFlags &= ~MP_PLATFORM_FLAG_NOSOCKET;
    LeaveCriticalSection(&MpPlatformSection);

    hr = RtwqStartup();
    RX_TRACE(L"MFStartup 0x%08lX 0x%lX: 0x%08lX", Version, dwFlags, hr);
    return hr;
}

STDAPI
MFShutdown(VOID)
{
    return RtwqShutdown();
}

EXTERN_C
ULONG
WINAPI
MFGetPlatformVersion(VOID)
{
    MpLock Lock(&MpPlatformSection);

    return MpPlatformVersion;
}

EXTERN_C
ULONG
WINAPI
MFGetPlatformFlags(VOID)
{
    MpLock Lock(&MpPlatformSection);

    /* The platform may have stopped through rtworkq directly, which restores the flags as well */
    if (!MpIsStarted())
        MpPlatformFlags = MP_DEFAULT_PLATFORM_FLAGS;
    return MpPlatformFlags;
}

/* Feature 0 needs a version 2 startup, every other feature is on */
EXTERN_C
BOOL
WINAPI
MFIsFeatureEnabled(
    _In_ ULONG Feature)
{
    if (Feature != 0)
        return TRUE;
    return (MFGetPlatformVersion() >> 16) >= 2;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        MpInstance = Instance;
        InitializeCriticalSection(&MpPlatformSection);
        DisableThreadLibraryCalls(Instance);
    }
    else if (Reason == DLL_PROCESS_DETACH && Reserved == nullptr)
    {
        DeleteCriticalSection(&MpPlatformSection);
    }
    return TRUE;
}
