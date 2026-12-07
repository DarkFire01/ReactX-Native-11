/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The exported API of the redistributable libraries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinput13.hpp"

#if XI_REVISION == 11
extern const WCHAR XiTraceModule[] = L"xinput1_1";
#elif XI_REVISION == 12
extern const WCHAR XiTraceModule[] = L"xinput1_2";
#else
extern const WCHAR XiTraceModule[] = L"xinput1_3";
#endif

/* XInputEnable is marked deprecated by the header that declares it */
#pragma warning(disable: 4995)

/* DllMain reasons a host uses to change what this library does to controllers */
#define XI_REASON_SETTINGS_BASE     0xBEEF0000

/* DllMain reasons the original takes to swap in test doubles for the driver and SetupAPI */
#define XI_REASON_HOOK_FIRST        0xBAAD0000
#define XI_REASON_HOOK_LAST         0xBAAD000A

static
BOOL
XiApplySetting(
    _In_ DWORD Reason,
    _In_ DWORD Value)
{
    UINT Bit;

    if (Reason >= XI_REASON_HOOK_FIRST && Reason <= XI_REASON_HOOK_LAST)
    {
        XI_TRACE(L"test hook %lX accepted but not supported", Reason);
        return TRUE;
    }

    switch (Reason)
    {
        case XI_REASON_SETTINGS_BASE:
            return TRUE;
        case XI_REASON_SETTINGS_BASE + 1:
            Bit = XI_SETTING_ASSIGN_LEDS;
            break;
        case XI_REASON_SETTINGS_BASE + 2:
            Bit = XI_SETTING_CLEAR_LEDS;
            break;
        case XI_REASON_SETTINGS_BASE + 3:
            Bit = XI_SETTING_STOP_VIBRATION;
            break;
        default:
            return FALSE;
    }
    if (Value != 0)
        XiSettings |= Bit;
    else
        XiSettings &= ~Bit;
    XI_TRACE(L"setting %lX %s by the host", Bit, (Value != 0) ? L"on" : L"off");
    return TRUE;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);

    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            return XiInitialize();
        case DLL_PROCESS_DETACH:
            XiClose(Reserved != nullptr);
            return TRUE;
        case DLL_THREAD_ATTACH:
        case DLL_THREAD_DETACH:
            return TRUE;
        default:
            /* Only the low 32 bits of the value count */
            return XiApplySetting(Reason, (DWORD)(ULONG_PTR)Reserved);
    }
}

extern "C"
DWORD
WINAPI
XInputGetState(
    _In_ DWORD dwUserIndex,
    _Out_ XINPUT_STATE* pState) WIN_NOEXCEPT
{
    DWORD Result;

    if (dwUserIndex >= XI_USER_COUNT || pState == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetState: user %lu, state %p rejected", dwUserIndex, pState);
        return ERROR_BAD_ARGUMENTS;
    }

    Result = XiReturnCode(XiProcessRequest(dwUserIndex, XiGetStateRoutine, pState, FALSE));
#if XI_REVISION >= 13
    if (Result == ERROR_SUCCESS)
        pState->Gamepad.wButtons &= ~XI_GAMEPAD_GUIDE;
#endif
    return Result;
}

extern "C"
DWORD
WINAPI
XInputSetState(
    _In_ DWORD dwUserIndex,
    _In_ XINPUT_VIBRATION* pVibration) WIN_NOEXCEPT
{
    if (dwUserIndex >= XI_USER_COUNT || pVibration == nullptr)
    {
        XI_TRACE_ONCE(L"XInputSetState: user %lu, vibration %p rejected", dwUserIndex, pVibration);
        return ERROR_BAD_ARGUMENTS;
    }
    return XiReturnCode(XiProcessRequest(dwUserIndex, XiSetVibrationRoutine, pVibration, FALSE));
}

extern "C"
DWORD
WINAPI
XInputGetCapabilities(
    _In_ DWORD dwUserIndex,
    _In_ DWORD dwFlags,
    _Out_ XINPUT_CAPABILITIES* pCapabilities) WIN_NOEXCEPT
{
    DWORD Result;

    if (dwUserIndex >= XI_USER_COUNT || dwFlags > XINPUT_FLAG_GAMEPAD || pCapabilities == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetCapabilities: user %lu, flags %lX, caps %p rejected", dwUserIndex, dwFlags,
                      pCapabilities);
        return ERROR_BAD_ARGUMENTS;
    }

    Result = XiReturnCode(XiProcessRequest(dwUserIndex, XiLegacyGetCapabilities, pCapabilities, FALSE));
#if XI_REVISION >= 13
    if (Result == ERROR_SUCCESS)
        pCapabilities->Gamepad.wButtons &= ~XI_GAMEPAD_GUIDE;
#endif
    return Result;
}

extern "C"
void
WINAPI
XInputEnable(
    _In_ BOOL enable) WIN_NOEXCEPT
{
    XiEnableCommunications(enable != FALSE);
}

/* Not declared by headers aimed at Windows 8 and later */
extern "C"
DWORD
WINAPI
XInputGetDSoundAudioDeviceGuids(
    _In_ DWORD dwUserIndex,
    _Out_ GUID* pDSoundRenderGuid,
    _Out_ GUID* pDSoundCaptureGuid)
{
    XI_SOUND_REQUEST Request = { pDSoundRenderGuid, pDSoundCaptureGuid };

    if (dwUserIndex >= XI_USER_COUNT || pDSoundRenderGuid == nullptr || pDSoundCaptureGuid == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetDSoundAudioDeviceGuids: user %lu, render %p, capture %p rejected", dwUserIndex,
                      pDSoundRenderGuid, pDSoundCaptureGuid);
        return ERROR_BAD_ARGUMENTS;
    }

    /* 1.3 first asks every interface that can name its headset directly */
#if XI_REVISION >= 13
    XiInterfaceWalk Walk;

    if (Walk.Restart())
    {
        HANDLE Handle;

        while (Walk.Next(&Handle))
        {
            XI_DEVICE Device;
            BOOLEAN Done = FALSE;

            if (Handle == INVALID_HANDLE_VALUE)
                continue;
            if (XiFillFromInterface(Handle, &Device) && Device.Version >= 0x102)
            {
                Device.Index = (UCHAR)dwUserIndex;
                Done = SUCCEEDED(XiGetSoundGuids(&Device, &Request));
            }
            CloseHandle(Handle);
            if (Done)
                return ERROR_SUCCESS;
        }
    }
#endif

    return XiReturnCode(XiProcessRequest(dwUserIndex, XiGetSoundGuids, &Request, FALSE));
}

#if XI_REVISION >= 13

extern "C"
DWORD
WINAPI
XInputGetStateEx(
    _In_ DWORD dwUserIndex,
    _Out_ XINPUT_STATE* pState)
{
    if (dwUserIndex >= XI_USER_COUNT || pState == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetStateEx: user %lu, state %p rejected", dwUserIndex, pState);
        return ERROR_BAD_ARGUMENTS;
    }
    return XiReturnCode(XiProcessRequest(dwUserIndex, XiGetStateRoutine, pState, FALSE));
}

/*
 * A headset battery is read straight from whichever interface answers for the user index,
 * before the controller on the port is asked.
 */
extern "C"
DWORD
WINAPI
XInputGetBatteryInformation(
    _In_ DWORD dwUserIndex,
    _In_ BYTE devType,
    _Out_ XINPUT_BATTERY_INFORMATION* pBatteryInformation) WIN_NOEXCEPT
{
    XI_BATTERY_REQUEST Request = { devType, pBatteryInformation };

    if (dwUserIndex >= XI_USER_COUNT || pBatteryInformation == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetBatteryInformation: user %lu, battery %p rejected", dwUserIndex, pBatteryInformation);
        return ERROR_BAD_ARGUMENTS;
    }

    pBatteryInformation->BatteryType = BATTERY_TYPE_DISCONNECTED;
    pBatteryInformation->BatteryLevel = BATTERY_LEVEL_EMPTY;
    if (devType == BATTERY_DEVTYPE_HEADSET)
    {
        XiInterfaceWalk Walk;

        if (Walk.Restart())
        {
            HANDLE Handle;

            while (Walk.Next(&Handle))
            {
                XI_DEVICE Device;
                BOOLEAN Done = FALSE;

                if (Handle == INVALID_HANDLE_VALUE)
                    continue;
                if (XiFillFromInterface(Handle, &Device) && Device.Version >= 0x102)
                {
                    Device.Index = (UCHAR)dwUserIndex;
                    Done = SUCCEEDED(XiLegacyQueryBattery(&Device, BATTERY_DEVTYPE_HEADSET, pBatteryInformation));
                }
                CloseHandle(Handle);
                if (Done)
                    return ERROR_SUCCESS;
            }
        }
    }

    return XiReturnCode(XiProcessRequest(dwUserIndex, XiLegacyGetBattery, &Request, FALSE));
}

/*
 * Any user asks each port in turn and stops at the first one with a keystroke waiting. A single
 * user that is not connected still reports success with nothing filled in, as the original does.
 */
extern "C"
DWORD
WINAPI
XInputGetKeystroke(
    _In_ DWORD dwUserIndex,
    _Reserved_ DWORD dwReserved,
    _Out_ PXINPUT_KEYSTROKE pKeystroke) WIN_NOEXCEPT
{
    XI_KEYSTROKE_REQUEST Request = { dwReserved, pKeystroke, ERROR_SUCCESS };
    HRESULT hr;

    if ((dwUserIndex != XUSER_INDEX_ANY && dwUserIndex >= XI_USER_COUNT) || pKeystroke == nullptr)
    {
        XI_TRACE_ONCE(L"XInputGetKeystroke: user %lu, keystroke %p rejected", dwUserIndex, pKeystroke);
        return ERROR_BAD_ARGUMENTS;
    }

    if (dwUserIndex == XUSER_INDEX_ANY)
    {
        Request.Result = ERROR_EMPTY;
        for (UINT Port = 0; Port < XI_USER_COUNT; Port++)
        {
            XiProcessRequest(Port, XiGetKeystroke, &Request, FALSE);
            if (Request.Result == ERROR_SUCCESS)
            {
                pKeystroke->UserIndex = (BYTE)Port;
                return ERROR_SUCCESS;
            }
        }
        return ERROR_EMPTY;
    }

    hr = XiProcessRequest(dwUserIndex, XiGetKeystroke, &Request, FALSE);
    if (FAILED(hr))
        return XiReturnCode(hr);
    pKeystroke->UserIndex = (BYTE)dwUserIndex;
    return Request.Result;
}

extern "C"
DWORD
WINAPI
XInputPowerOffController(
    _In_ DWORD dwUserIndex)
{
    if (dwUserIndex >= XI_USER_COUNT)
        return ERROR_BAD_ARGUMENTS;
    return XiReturnCode(XiProcessRequest(dwUserIndex, XiPowerOff, nullptr, FALSE));
}

extern "C"
DWORD
WINAPI
XInputWaitForGuideButton(
    _In_ DWORD dwUserIndex,
    _In_opt_ HANDLE hEvent,
    _Out_ XI_GUIDE_RESULT* pResult)
{
    XI_GUIDE_REQUEST Request = { hEvent, pResult };

    if (dwUserIndex >= XI_USER_COUNT || pResult == nullptr)
    {
        XI_TRACE_ONCE(L"XInputWaitForGuideButton: user %lu, result %p rejected", dwUserIndex, pResult);
        return ERROR_BAD_ARGUMENTS;
    }
    if (hEvent == INVALID_HANDLE_VALUE)
        Request.Event = nullptr;
    return XiReturnCode(XiProcessRequest(dwUserIndex, XiStartGuideWait, &Request, FALSE));
}

extern "C"
DWORD
WINAPI
XInputCancelGuideButtonWait(
    _In_ DWORD dwUserIndex)
{
    if (dwUserIndex >= XI_USER_COUNT)
        return ERROR_BAD_ARGUMENTS;
    return XiReturnCode(XiProcessRequest(dwUserIndex, XiCancelGuideWait, nullptr, FALSE));
}

#endif
