/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module entry point and platform startup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

extern const WCHAR RxTraceModule[] = L"mfplat";

HINSTANCE MpInstance;

/* Outstanding MFStartup calls */
static LONG MpStartupCount;

BOOLEAN
MpIsStarted(VOID)
{
    return ReadAcquire(&MpStartupCount) > 0;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        MpInstance = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}
