/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The request lock, the port table and device enumeration of the redistributable libraries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinput13.hpp"

#include <strsafe.h>

/* Which LED pattern each port shows, and which port each pattern means */
static const UCHAR XiPortLed[4] = { 6, 7, 8, 9 };
#if XI_REVISION >= 13
static const UCHAR XiLedPort[16] = { 255, 255, 0, 1, 2, 3, 0, 1, 2, 3, 255, 255, 255, 255, 255, 0 };
#endif

PXI_REQUEST_ROUTINE XiGetStateRoutine;
PXI_REQUEST_ROUTINE XiSetVibrationRoutine;
UINT XiSettings;

static CRITICAL_SECTION XiLock;
static BOOLEAN XiReady;
static BOOLEAN XiEnabled;

/* Controllers by port; only the first four are ever handed out */
static PXI_DEVICE* XiPorts;
static UINT XiPortCount;

/* Interface detail shared by enumeration passes */
static PSP_DEVICE_INTERFACE_DETAIL_DATA_W XiDetail;
static DWORD XiDetailSize;

#if XI_REVISION < 13
/* The first libraries hide bit 10 as well as bit 11 of the later protocol's buttons */
static
HRESULT
XiMaskedGetState(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    HRESULT hr = XiEnabledGetState(Device, Context);

    if (SUCCEEDED(hr) && Device->Version != 0x100)
        static_cast<XINPUT_STATE*>(Context)->Gamepad.wButtons &= 0xF3FF;
    return hr;
}
#endif

BOOLEAN
XiInitialize(VOID)
{
    InitializeCriticalSection(&XiLock);

    /* 1.1 and 1.2 also turn the LEDs off when they unload */
#if XI_REVISION >= 13
    XiSettings = XI_SETTING_ASSIGN_LEDS | XI_SETTING_STOP_VIBRATION;
#else
    XiSettings = XI_SETTING_ASSIGN_LEDS | XI_SETTING_CLEAR_LEDS | XI_SETTING_STOP_VIBRATION;
#endif

    XiPortCount = 0;
    XiPorts = static_cast<PXI_DEVICE*>(XiAllocate(8 * sizeof(PXI_DEVICE)));
    if (XiPorts == nullptr)
    {
        XI_TRACE(L"no memory for the port table");
        return FALSE;
    }
    XiPortCount = 8;
    XiDetail = nullptr;
    XiDetailSize = 0;

    XiEnableCommunications(TRUE);
    XiReady = TRUE;
    return TRUE;
}

/* Every controller goes, after its LEDs and motors are put back as settings ask */
static
VOID
XiCloseDevices(VOID)
{
    if (XiPortCount == 0 || XiPorts == nullptr)
        return;

    for (UINT Index = 0; Index < XiPortCount; Index++)
    {
        PXI_DEVICE Device = XiPorts[Index];

        if (Device == nullptr)
            continue;
        if (XiSettings & XI_SETTING_CLEAR_LEDS)
            XiSendLedState(Device, XI_LED_OFF);
        if (XiSettings & XI_SETTING_STOP_VIBRATION)
        {
            Device->Vibration.wLeftMotorSpeed = 0;
            Device->Vibration.wRightMotorSpeed = 0;
            XiSendVibration(Device);
        }
        XiDestroyDevice(Device);
        XiPorts[Index] = nullptr;
    }

    XiFree(XiPorts);
    XiPorts = nullptr;
    XiPortCount = 0;
}

VOID
XiClose(
    _In_ BOOLEAN ProcessExit)
{
    UNREFERENCED_PARAMETER(ProcessExit);

    XiReady = FALSE;
    XiEnableCommunications(FALSE);
    XiCloseDevices();
    XiFree(XiDetail);
    XiDetail = nullptr;
    XiDetailSize = 0;
    DeleteCriticalSection(&XiLock);
}

/* Disabling silences the motors and freezes the state reported; enabling brings the motors back */
VOID
XiEnableCommunications(
    _In_ BOOLEAN Enable)
{
    if (XiEnabled == Enable)
        return;
    XiEnabled = Enable;

#if XI_REVISION >= 13
    XiGetStateRoutine = Enable ? XiEnabledGetState : XiDisabledGetState;
#else
    XiGetStateRoutine = Enable ? XiMaskedGetState : XiDisabledGetState;
#endif
    XiSetVibrationRoutine = Enable ? XiEnabledSetVibration : XiDisabledSetVibration;

    for (UINT Port = 0; Port < XI_USER_COUNT; Port++)
    {
        PXI_DEVICE Device = nullptr;

        if (SUCCEEDED(XiGetDeviceOnPort(Port, &Device, 0)) && Device != nullptr)
            XiSetVibrationRoutine(Device, nullptr);
    }
}

HRESULT
XiLeave(VOID)
{
    if (!XiReady)
        return E_FAIL;
    LeaveCriticalSection(&XiLock);
    return S_OK;
}

DWORD
XiReturnCode(
    _In_ HRESULT Result)
{
    if (SUCCEEDED(Result))
        return (Result == S_FALSE) ? ERROR_DEVICE_NOT_CONNECTED : ERROR_SUCCESS;
    if (Result == E_OUTOFMEMORY)
        return ERROR_OUTOFMEMORY;
    if (Result == E_INVALIDARG)
        return ERROR_BAD_ARGUMENTS;
    return (DWORD)Result;
}

static
BOOLEAN
XiIsPortFree(
    _In_ UINT Port)
{
    return Port >= XiPortCount || XiPorts[Port] == nullptr;
}

static
HRESULT
XiSetDeviceOnPort(
    _In_ UINT Port,
    _In_ PXI_DEVICE Device)
{
    if (Port >= XiPortCount)
    {
        PXI_DEVICE* Grown = static_cast<PXI_DEVICE*>(XiAllocate((Port + 1) * sizeof(PXI_DEVICE)));

        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        memcpy(Grown, XiPorts, XiPortCount * sizeof(PXI_DEVICE));
        XiFree(XiPorts);
        XiPorts = Grown;
        XiPortCount = Port + 1;
    }
    if (XiPorts[Port] != nullptr)
        return E_FAIL;
    XiPorts[Port] = Device;
    return S_OK;
}

static
VOID
XiRemovePort(
    _In_ UINT Port)
{
    if (Port >= XiPortCount || XiPorts[Port] == nullptr)
        return;
    XI_TRACE(L"port %u: controller %u of %s gone", Port, XiPorts[Port]->Index, XiPorts[Port]->Path);
    XiDestroyDevice(XiPorts[Port]);
    XiPorts[Port] = nullptr;
}

/* 1.1 knows one controller per interface path; later libraries also tell them apart by index */
static
BOOLEAN
XiIsKnown(
    _In_ PXI_DEVICE Device)
{
    for (UINT Index = 0; Index < XiPortCount; Index++)
    {
        PXI_DEVICE Other = XiPorts[Index];

        if (Other == nullptr || Other->Path == nullptr || Device->Path == nullptr)
            continue;
#if XI_REVISION >= 12
        if (Other->Index != Device->Index)
            continue;
#endif
        if (wcscmp(Other->Path, Device->Path) == 0)
            return TRUE;
    }
    return FALSE;
}

/* 1.3 keeps the port a controller's LEDs already show; the earlier ones take the first free port */
static
HRESULT
XiPlaceDevice(
    _Inout_ PXI_DEVICE Device)
{
    UINT Port = XI_NONE;
    HRESULT hr;

    if (!(Device->Flags & XI_DEVICE_CONNECTED) || XiIsKnown(Device))
        return S_FALSE;

#if XI_REVISION >= 13
    UCHAR Led = XI_LED_OFF;

    /* The first protocol cannot report its LEDs, which reads as off */
    if (Device->Version >= 0x101 && SUCCEEDED(XiQueryLedState(Device, &Led)) && Led < 15)
    {
        Port = XiLedPort[Led];
        if (Port != XI_NONE && !XiIsPortFree(Port))
        {
            XI_TRACE(L"controller %u LEDs (%u) point at port %u, which is taken", Device->Index, Led, Port);
            Port = XI_NONE;
            XiSendLedState(Device, XI_LED_ALTERNATE);
        }
    }
#endif

    for (UINT Index = 0; Index < XI_USER_COUNT && Port == XI_NONE; Index++)
    {
        if (XiIsPortFree(Index))
            Port = Index;
    }
    if (Port >= XI_USER_COUNT)
    {
        XI_TRACE(L"controller %u of %s found no free port", Device->Index, Device->Path);
        return S_FALSE;
    }

    hr = XiSetDeviceOnPort(Port, Device);
    if (FAILED(hr))
        return hr;
    XI_TRACE(L"port %u: controller %u of %s, VID %04X PID %04X, protocol %X", Port, Device->Index, Device->Path,
             Device->VendorId, Device->ProductId, Device->Version);
    if (XiSettings & XI_SETTING_ASSIGN_LEDS)
        XiSendLedState(Device, XiPortLed[Port % ARRAYSIZE(XiPortLed)]);
    return S_OK;
}

static
PXI_DEVICE
XiMakeDevice(
    _In_ HANDLE Handle,
    _In_z_ PCWSTR Path)
{
    PXI_DEVICE Device = static_cast<PXI_DEVICE>(XiAllocate(sizeof(*Device)));
    HANDLE Process = GetCurrentProcess();

    if (Device == nullptr)
        return nullptr;
    Device->Device = INVALID_HANDLE_VALUE;
    Device->GuideWait = INVALID_HANDLE_VALUE;
    Device->Bus = XI_NONE;
    if (!DuplicateHandle(Process, Handle, Process, &Device->Device, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        XI_TRACE(L"cannot duplicate the handle of %s (%lu)", Path, GetLastError());
        XiDestroyDevice(Device);
        return nullptr;
    }

    Device->PathLength = wcslen(Path) + 1;
    Device->Path = static_cast<PWSTR>(XiAllocate(Device->PathLength * sizeof(WCHAR)));
    if (Device->Path == nullptr || FAILED(StringCchCopyW(Device->Path, Device->PathLength, Path)))
    {
        XiDestroyDevice(Device);
        return nullptr;
    }
    return Device;
}

/* Each controller the interface carries gets a port, if it is connected and not known yet */
static
HRESULT
XiEnumerateInterface(
    _In_ HANDLE Handle,
    _In_z_ PCWSTR Path)
{
    XI_INTERFACE_INFORMATION Information = {};
    PXI_DEVICE Device = nullptr;
    HRESULT hr;

    hr = XiQueryInformation(Handle, &Information);
    if (FAILED(hr) || (Information.Flags & 0x80))
        return hr;

    for (UCHAR Index = 0; Index < Information.DeviceCount; Index++)
    {
        /* A controller that found no port is reused for the next index */
        if (Device != nullptr)
        {
            HANDLE Kept = Device->Device;
            PWSTR KeptPath = Device->Path;
            SIZE_T KeptLength = Device->PathLength;

            ZeroMemory(Device, sizeof(*Device));
            Device->Device = Kept;
            Device->GuideWait = INVALID_HANDLE_VALUE;
            Device->Path = KeptPath;
            Device->PathLength = KeptLength;
            Device->Bus = XI_NONE;
        }
        else
        {
            Device = XiMakeDevice(Handle, Path);
            if (Device == nullptr)
                return E_OUTOFMEMORY;
        }

        Device->Index = Index;
        Device->VendorId = Information.VendorId;
        Device->ProductId = Information.ProductId;
        Device->Version = Information.Version;
        hr = XiReadState(Device);
        if (SUCCEEDED(hr))
        {
            hr = XiPlaceDevice(Device);
            if (hr == S_OK)
                Device = nullptr;
        }
    }
    XiDestroyDevice(Device);
    return hr;
}

static
HRESULT
XiEnumerateDevices(VOID)
{
    HDEVINFO List;

    List = SetupDiGetClassDevsW(&XiInterfaceClass, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (List == INVALID_HANDLE_VALUE)
    {
        XI_TRACE(L"no controller interfaces could be listed (%lu)", GetLastError());
        return E_FAIL;
    }

    for (DWORD Index = 0;; Index++)
    {
        SP_DEVICE_INTERFACE_DATA Interface = {};
        HANDLE Handle;

        Interface.cbSize = sizeof(Interface);
        if (!SetupDiEnumDeviceInterfaces(List, nullptr, &XiInterfaceClass, Index, &Interface))
            break;
        if (!XiFetchDetail(List, &Interface, &XiDetail, &XiDetailSize))
        {
            XI_TRACE(L"no path for controller interface %lu (%lu)", Index, GetLastError());
            continue;
        }

        Handle = XiOpenDevice(XiDetail->DevicePath, FILE_ATTRIBUTE_NORMAL);
        if (Handle == INVALID_HANDLE_VALUE)
        {
            XI_TRACE(L"cannot open %s (%lu)", XiDetail->DevicePath, GetLastError());
            continue;
        }
        XiEnumerateInterface(Handle, XiDetail->DevicePath);
        CloseHandle(Handle);
    }

    SetupDiDestroyDeviceInfoList(List);
    return S_OK;
}

HRESULT
XiGetDeviceOnPort(
    _In_ UINT Port,
    _Out_ PXI_DEVICE* Device,
    _In_ UCHAR Retries)
{
    *Device = (Port < XiPortCount) ? XiPorts[Port] : nullptr;

    /* An empty port is looked for again as many times as asked */
    while (*Device == nullptr && Retries != 0)
    {
        HRESULT hr = XiEnumerateDevices();

        if (FAILED(hr))
            return hr;
        *Device = (Port < XiPortCount) ? XiPorts[Port] : nullptr;
        Retries -= 1;
    }
    return S_OK;
}

/*
 * Runs one request under the lock. A controller that fails or goes missing is dropped and
 * looked for once more; S_FALSE means none answered. A routine returning S_FALSE has left the lock.
 */
HRESULT
XiProcessRequest(
    _In_ UINT Port,
    _In_ PXI_REQUEST_ROUTINE Routine,
    _Inout_opt_ PVOID Context,
    _In_ BOOLEAN ByBus)
{
    BOOLEAN Retried = FALSE;
    HRESULT hr;

    UNREFERENCED_PARAMETER(ByBus);

    if (!XiReady)
        return E_FAIL;

    EnterCriticalSection(&XiLock);
    for (;;)
    {
        PXI_DEVICE Device = nullptr;

        hr = XiGetDeviceOnPort(Port, &Device, XiEnabled ? 1 : 0);
        if (FAILED(hr))
            break;
        if (Device == nullptr)
        {
            hr = S_FALSE;
            break;
        }

        hr = Routine(Device, Context);
        if (FAILED(hr))
        {
            XI_TRACE(L"port %u failed a request (0x%08lX), dropping it", Port, hr);
            Device->Flags &= ~XI_DEVICE_CONNECTED;
        }
        if (hr == S_FALSE)
            return S_OK;
        if (Device->Flags & XI_DEVICE_CONNECTED)
            break;

        XiRemovePort(Port);
        hr = S_OK;
        if (Retried)
        {
            hr = S_FALSE;
            break;
        }
        Retried = TRUE;
    }

    XiLeave();
    return hr;
}
