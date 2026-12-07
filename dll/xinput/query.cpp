/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Capabilities, batteries and interface details in the layouts XInput 1.4 asks for
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinput.hpp"
#include "protocol.hpp"

#pragma pack(push, 1)

typedef struct _XI_CAPS_V2
{
    USHORT Version;
    UCHAR Type;
    UCHAR SubType;
    WORD Flags;
    WORD VendorId;
    WORD ProductId;
    WORD Revision;
    DWORD SerialNumber;
    WORD Buttons;
    UCHAR LeftTrigger;
    UCHAR RightTrigger;
    SHORT ThumbLX;
    SHORT ThumbLY;
    SHORT ThumbRX;
    SHORT ThumbRY;
    UCHAR Reserved[6];
    UCHAR LeftMotor;
    UCHAR RightMotor;
} XI_CAPS_V2;

typedef struct _XI_BASE_BUS_REQUEST
{
    USHORT Version;
    UCHAR Type;
    UCHAR Reserved[33];
} XI_BASE_BUS_REQUEST;

typedef struct _XI_BASE_BUS_ANSWER
{
    UCHAR Reserved[2];
    UCHAR Error;
    UCHAR Reserved2[20];
    WORD VendorId;
    WORD ProductId;
    WORD InputReportType;
    UCHAR HasSerial;
    UCHAR Serial[4];
    UCHAR Interface[3];
    UCHAR Reserved3[912];
} XI_BASE_BUS_ANSWER;

#pragma pack(pop)

static_assert(sizeof(XI_CAPS_V2) == 36, "later capabilities are 36 bytes");
static_assert(sizeof(XI_BASE_BUS_ANSWER) == 949, "base bus answer is 949 bytes");

/* The driver answers zero when the controller has a share button */
HRESULT
XiQueryShareButton(
    _In_ HANDLE Handle,
    _Out_ BOOL* Supported)
{
    DWORD Answer = 0;
    HRESULT hr;

    hr = XiIoctl(Handle, XI_IOCTL_GET_SHARE_BUTTON, nullptr, 0, &Answer, sizeof(Answer), nullptr);
    if (FAILED(hr))
    {
        *Supported = FALSE;
        return hr;
    }
    *Supported = (Answer == 0);
    return S_OK;
}

HRESULT
XiQueryCapabilities(
    _In_ PXI_DEVICE Device,
    _Out_ XI_CAPABILITIES_EX* Capabilities)
{
    HRESULT hr;

    if (Device->Version == 0x100)
    {
        Capabilities->Capabilities = XiFirstVersionCapabilities;
        Capabilities->VendorId = Device->VendorId;
        Capabilities->ProductId = Device->ProductId;
        Capabilities->Revision = 0;
        Capabilities->SerialNumber = 0;
        return S_OK;
    }

    if (Device->Version == 0x101 || Device->Version == 0x102)
    {
        XI_CAPS_V1 Answer = {};
        XI_REQUEST Request = { 0x101, Device->Index };
        XINPUT_CAPABILITIES* Out = &Capabilities->Capabilities;

        hr = XiIoctl(Device->Device, XI_IOCTL_GET_CAPABILITIES, &Request, sizeof(Request), &Answer, sizeof(Answer), nullptr);
        if (FAILED(hr))
            return hr;

        Out->Type = Answer.Type ? Answer.Type : XINPUT_DEVTYPE_GAMEPAD;
        Out->SubType = Answer.SubType;
        Out->Flags = XINPUT_CAPS_VOICE_SUPPORTED | XINPUT_CAPS_PMD_SUPPORTED;
        Out->Gamepad.wButtons = Answer.Buttons & 0xF7FF;
        Out->Gamepad.bLeftTrigger = Answer.LeftTrigger;
        Out->Gamepad.bRightTrigger = Answer.RightTrigger;
        Out->Gamepad.sThumbLX = Answer.ThumbLX;
        Out->Gamepad.sThumbLY = Answer.ThumbLY;
        Out->Gamepad.sThumbRX = Answer.ThumbRX;
        Out->Gamepad.sThumbRY = Answer.ThumbRY;
        Out->Vibration.wLeftMotorSpeed = Answer.LeftMotor;
        Out->Vibration.wRightMotorSpeed = Answer.RightMotor;

        /* The wireless receiver itself hides its IDs and says it has no navigation */
        if (Device->VendorId == 0x045E && Device->ProductId == 0x0719)
        {
            Capabilities->VendorId = 0;
            Capabilities->ProductId = 0;
            Out->Flags = XINPUT_CAPS_VOICE_SUPPORTED | XINPUT_CAPS_PMD_SUPPORTED | XINPUT_CAPS_WIRELESS;
        }
        else
        {
            Capabilities->VendorId = Device->VendorId;
            Capabilities->ProductId = Device->ProductId;
        }
        Capabilities->Revision = 0;
        Capabilities->SerialNumber = 0;
        return S_OK;
    }
    else
    {
        XI_CAPS_V2 Answer = {};
        XI_REQUEST Request = { 0x102, Device->Index };
        XINPUT_CAPABILITIES* Out = &Capabilities->Capabilities;

        hr = XiIoctl(Device->Device, XI_IOCTL_GET_CAPABILITIES, &Request, sizeof(Request), &Answer, sizeof(Answer), nullptr);
        if (FAILED(hr))
            return hr;

        Out->Type = Answer.Type;
        Out->SubType = Answer.SubType;
        Out->Flags = Answer.Flags & 0x1F;
        Out->Gamepad.wButtons = Answer.Buttons & 0xF7FF;
        Out->Gamepad.bLeftTrigger = Answer.LeftTrigger;
        Out->Gamepad.bRightTrigger = Answer.RightTrigger;
        Out->Gamepad.sThumbLX = Answer.ThumbLX;
        Out->Gamepad.sThumbLY = Answer.ThumbLY;
        Out->Gamepad.sThumbRX = Answer.ThumbRX;
        Out->Gamepad.sThumbRY = Answer.ThumbRY;
        Out->Vibration.wLeftMotorSpeed = Answer.LeftMotor;
        Out->Vibration.wRightMotorSpeed = Answer.RightMotor;
        Capabilities->VendorId = Answer.VendorId;
        Capabilities->ProductId = Answer.ProductId;
        Capabilities->Revision = Answer.Revision;
        Capabilities->SerialNumber = Answer.SerialNumber;
        return S_OK;
    }
}

/* Older protocols cannot report batteries: a wired controller, full, and a headset only if it has audio */
HRESULT
XiQueryBattery(
    _In_ PXI_DEVICE Device,
    _In_ BYTE DeviceType,
    _Out_ XINPUT_BATTERY_INFORMATION* Battery)
{
    XINPUT_BATTERY_INFORMATION Result;

    if (Device->Version >= 0x102)
    {
#pragma pack(push, 1)
        struct
        {
            USHORT Version;
            UCHAR Index;
            UCHAR DeviceType;
        } Request = { 0x102, Device->Index, DeviceType };
#pragma pack(pop)
        BYTE Answer[4] = {};
        HRESULT hr;

        hr = XiIoctl(Device->Device, XI_IOCTL_GET_BATTERY, &Request, sizeof(Request), Answer, sizeof(Answer), nullptr);
        if (FAILED(hr))
            return hr;
        Result.BatteryType = Answer[2];
        Result.BatteryLevel = Answer[3];
    }
    else
    {
        Result.BatteryType = BATTERY_TYPE_WIRED;
        Result.BatteryLevel = BATTERY_LEVEL_FULL;
        if (DeviceType == BATTERY_DEVTYPE_HEADSET)
        {
            UINT RenderCount = 0;
            XI_AUDIO_REQUEST Audio = { nullptr, &RenderCount, nullptr, nullptr };

            if (FAILED(XiGetAudioDevice(Device, &Audio)) || RenderCount == 0)
            {
                Result.BatteryType = BATTERY_TYPE_DISCONNECTED;
                Result.BatteryLevel = BATTERY_LEVEL_EMPTY;
            }
        }
    }

    *Battery = Result;
    return S_OK;
}

HRESULT
XiQueryBaseBus(
    _In_ PXI_DEVICE Device,
    _Out_ XI_BASE_BUS_INFORMATION* Information)
{
    XI_BASE_BUS_REQUEST Request = {};
    XI_BASE_BUS_ANSWER* Answer;
    HRESULT hr;

    ZeroMemory(Information, sizeof(*Information));
    Information->VendorId = Device->VendorId;
    Information->ProductId = Device->ProductId;
    if (Device->Version < 0x103)
        return S_OK;

    Answer = static_cast<XI_BASE_BUS_ANSWER*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Answer)));
    if (Answer == nullptr)
        return E_OUTOFMEMORY;

    Request.Version = 0x104;
    Request.Type = 2;
    hr = XiIoctl(Device->Device, XI_IOCTL_GET_BASE_BUS, &Request, sizeof(Request), Answer, sizeof(*Answer), nullptr);
    if (SUCCEEDED(hr))
    {
        if (Answer->Error != 0)
        {
            hr = E_NOTIMPL;
        }
        else
        {
            Information->VendorId = Answer->VendorId;
            Information->ProductId = Answer->ProductId;
            Information->InputReportType = Answer->InputReportType;
            if (Answer->HasSerial)
            {
                Information->SerialNumber = ((DWORD)Answer->Serial[0] << 24) | ((DWORD)Answer->Serial[1] << 16) |
                                            ((DWORD)Answer->Serial[2] << 8) | Answer->Serial[3];
                memcpy(Information->Interface, Answer->Interface, sizeof(Information->Interface));
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Answer);
    return hr;
}

HRESULT
XiGetCapabilities(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    if (!(Device->Flags & XI_DEVICE_CONNECTED))
        return E_FAIL;
    return XiQueryCapabilities(Device, static_cast<XI_CAPABILITIES_EX*>(Context));
}

HRESULT
XiGetBattery(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    XI_BATTERY_REQUEST* Request = static_cast<XI_BATTERY_REQUEST*>(Context);

    if (!(Device->Flags & XI_DEVICE_CONNECTED))
        return E_FAIL;
    return XiQueryBattery(Device, Request->DeviceType, Request->Battery);
}

/* Only interfaces answer this one */
HRESULT
XiGetBaseBus(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    if (!(Device->Flags & XI_DEVICE_CONNECTED) || !(Device->Flags & XI_DEVICE_BUS))
        return E_FAIL;
    return XiQueryBaseBus(Device, static_cast<XI_BASE_BUS_INFORMATION*>(Context));
}
