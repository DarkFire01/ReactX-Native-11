/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Requests to the controller driver and the layouts each protocol version answers with
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinput.hpp"
#include "protocol.hpp"

#pragma pack(push, 1)

typedef struct _XI_STATE_V0
{
    UCHAR Status;
    UCHAR Reserved;
    UCHAR AudioInterface;
    DWORD PacketNumber;
    UCHAR Reserved2;
    WORD Buttons;
    UCHAR LeftTrigger;
    UCHAR RightTrigger;
    SHORT ThumbLX;
    SHORT ThumbLY;
    SHORT ThumbRX;
    SHORT ThumbRY;
} XI_STATE_V0;

typedef struct _XI_STATE_V1
{
    USHORT Version;
    UCHAR Status;
    UCHAR Reserved;
    UCHAR AudioInterface;
    DWORD PacketNumber;
    UCHAR Reserved2[2];
    UCHAR Buttons[2];
    UCHAR LeftTrigger;
    UCHAR RightTrigger;
    UCHAR Thumbs[8];
    UCHAR Reserved3[5];
    UCHAR Extra;
} XI_STATE_V1;

typedef struct _XI_SET_STATE
{
    UCHAR Index;
    UCHAR Led;
    UCHAR LeftMotor;
    UCHAR RightMotor;
    UCHAR Which;        /* 1 the LEDs, 2 the motors */
} XI_SET_STATE;

#pragma pack(pop)

static_assert(sizeof(XI_STATE_V0) == 20, "first protocol state is 20 bytes");
static_assert(sizeof(XI_STATE_V1) == 29, "later protocol state is 29 bytes");

HRESULT
XiIoctl(
    _In_ HANDLE Handle,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize,
    _Inout_opt_ LPOVERLAPPED Overlapped)
{
    DWORD Returned = 0;
    DWORD Error;

    if (DeviceIoControl(Handle, Code, Input, InputSize, Output, OutputSize, &Returned, Overlapped))
        return S_OK;

    Error = GetLastError();
    if (Error != ERROR_IO_PENDING || Overlapped == nullptr)
    {
        XI_TRACE(L"driver request %08lX failed (%lu)", Code, Error);
        SetLastError(Error);
    }
    switch (Error)
    {
        case ERROR_IO_PENDING:
            return (Overlapped != nullptr) ? E_PENDING : E_FAIL;
        case ERROR_BAD_COMMAND:
            return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        default:
            return E_FAIL;
    }
}

HRESULT
XiQueryInformation(
    _In_ HANDLE Handle,
    _Out_ XI_INTERFACE_INFORMATION* Information)
{
    ZeroMemory(Information, sizeof(*Information));
    return XiIoctl(Handle, XI_IOCTL_GET_INFORMATION, nullptr, 0, Information, sizeof(*Information), nullptr);
}

static
WORD
XiWord(
    _In_reads_(2) const UCHAR* Bytes)
{
    return (WORD)((Bytes[1] << 8) | Bytes[0]);
}

HRESULT
XiReadState(
    _Inout_ PXI_DEVICE Device)
{
    HRESULT hr;

    if (Device->Version == 0x100)
    {
        XI_STATE_V0 State = {};
        UCHAR Index = Device->Index;

        hr = XiIoctl(Device->Device, XI_IOCTL_GET_STATE, &Index, sizeof(Index), &State, sizeof(State), nullptr);
        if (FAILED(hr))
            return hr;

        Device->State.dwPacketNumber = State.PacketNumber;
        Device->State.Gamepad.wButtons = State.Buttons;
        Device->State.Gamepad.bLeftTrigger = State.LeftTrigger;
        Device->State.Gamepad.bRightTrigger = State.RightTrigger;
        Device->State.Gamepad.sThumbLX = State.ThumbLX;
        Device->State.Gamepad.sThumbLY = State.ThumbLY;
        Device->State.Gamepad.sThumbRX = State.ThumbRX;
        Device->State.Gamepad.sThumbRY = State.ThumbRY;
        if (State.Status == 1)
            Device->Flags |= XI_DEVICE_CONNECTED;
        else
            Device->Flags &= ~XI_DEVICE_CONNECTED;
        Device->AudioInterface = State.AudioInterface;
        return S_OK;
    }
    else
    {
        XI_STATE_V1 State = {};
        XI_REQUEST Request = { 0x101, Device->Index };

        hr = XiIoctl(Device->Device, XI_IOCTL_GET_STATE, &Request, sizeof(Request), &State, sizeof(State), nullptr);
        if (FAILED(hr))
            return hr;

        /* Bit 11 is not a button anyone may see */
        Device->State.dwPacketNumber = State.PacketNumber;
        Device->State.Gamepad.wButtons = XiWord(State.Buttons) & 0xF7FF;
        Device->State.Gamepad.bLeftTrigger = State.LeftTrigger;
        Device->State.Gamepad.bRightTrigger = State.RightTrigger;
        Device->State.Gamepad.sThumbLX = (SHORT)XiWord(&State.Thumbs[0]);
        Device->State.Gamepad.sThumbLY = (SHORT)XiWord(&State.Thumbs[2]);
        Device->State.Gamepad.sThumbRX = (SHORT)XiWord(&State.Thumbs[4]);
        Device->State.Gamepad.sThumbRY = (SHORT)XiWord(&State.Thumbs[6]);
        Device->SystemButtons.Guide = Device->State.Gamepad.wButtons & XI_GAMEPAD_GUIDE;
        if (Device->ShareButton)
            Device->SystemButtons.Share = State.Extra & 1;
        if (State.Status == 1)
            Device->Flags |= XI_DEVICE_CONNECTED;
        else
            Device->Flags &= ~XI_DEVICE_CONNECTED;
        Device->AudioInterface = State.AudioInterface;
        return S_OK;
    }
}

HRESULT
XiQueryAudioInformation(
    _In_ PXI_DEVICE Device,
    _Out_ PUSHORT VendorId,
    _Out_ PUSHORT ProductId,
    _Out_ PUCHAR Interface)
{
    XI_REQUEST Request = { 0x102, Device->Index };
    BYTE Answer[7] = {};
    HRESULT hr;

    if (Device->Version < 0x102)
        return E_FAIL;

    hr = XiIoctl(Device->Device, XI_IOCTL_GET_AUDIO, &Request, sizeof(Request), Answer, sizeof(Answer), nullptr);
    if (FAILED(hr))
        return hr;
    *VendorId = XiWord(&Answer[2]);
    *ProductId = XiWord(&Answer[4]);
    *Interface = Answer[6];
    return S_OK;
}

HRESULT
XiQueryLedState(
    _In_ PXI_DEVICE Device,
    _Out_ PUCHAR State)
{
    XI_REQUEST Request = { 0x101, Device->Index };
    BYTE Answer[3] = {};
    HRESULT hr;

    hr = XiIoctl(Device->Device, XI_IOCTL_GET_LED_STATE, &Request, sizeof(Request), Answer, sizeof(Answer), nullptr);
    if (SUCCEEDED(hr))
        *State = Answer[2];
    return hr;
}

/* The motors take the high byte of each speed */
HRESULT
XiSendVibration(
    _In_ PXI_DEVICE Device)
{
    XI_SET_STATE Request = {};

    Request.Index = Device->Index;
    Request.LeftMotor = HIBYTE(Device->Vibration.wLeftMotorSpeed);
    Request.RightMotor = HIBYTE(Device->Vibration.wRightMotorSpeed);
    Request.Which = 2;
    return XiIoctl(Device->Device, XI_IOCTL_SET_STATE, &Request, sizeof(Request), nullptr, 0, nullptr);
}

HRESULT
XiSendLedState(
    _In_ PXI_DEVICE Device,
    _In_ UCHAR State)
{
    XI_SET_STATE Request = {};

    Request.Index = Device->Index;
    Request.Led = State;
    Request.Which = 1;
    return XiIoctl(Device->Device, XI_IOCTL_SET_STATE, &Request, sizeof(Request), nullptr, 0, nullptr);
}

HRESULT
XiSendPowerOff(
    _In_ PXI_DEVICE Device)
{
    XI_REQUEST Request = { 0x102, Device->Index };

    return XiIoctl(Device->Device, XI_IOCTL_POWER_OFF, &Request, sizeof(Request), nullptr, 0, nullptr);
}

/* Blocks until the guide button is pressed; Result carries the error and the state at that moment */
HRESULT
XiWaitForGuide(
    _In_ HANDLE Handle,
    _In_ UCHAR Index,
    _Out_ XI_GUIDE_RESULT* Result)
{
    XI_REQUEST Request = { 0x102, Index };
    XI_STATE_V1 State = {};
    OVERLAPPED Overlapped = {};
    DWORD Returned = 0;
    HRESULT hr;

    Overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (Overlapped.hEvent == nullptr)
    {
        XI_TRACE(L"guide wait: no event (%lu)", GetLastError());
        return E_OUTOFMEMORY;
    }

    State.Status = 5;
    hr = XiIoctl(Handle, XI_IOCTL_WAIT_FOR_GUIDE, &Request, sizeof(Request), &State, sizeof(State), &Overlapped);
    if (hr != E_PENDING && FAILED(hr))
    {
        CloseHandle(Overlapped.hEvent);
        Result->Status = GetLastError();
        return hr;
    }

    Result->Status = ERROR_IO_PENDING;
    XI_TRACE(L"guide wait started for controller %u", Index);
    if (!GetOverlappedResult(Handle, &Overlapped, &Returned, TRUE))
    {
        DWORD Error = GetLastError();

        Result->Status = (Error == ERROR_OPERATION_ABORTED) ? ERROR_CANCELLED : GetLastError();
    }
    else if (Returned != sizeof(State))
    {
        Result->Status = ERROR_CANCELLED;
    }
    else if (State.Status != 1)
    {
        Result->Status = ERROR_DEVICE_NOT_CONNECTED;
    }
    else
    {
        Result->Status = ERROR_SUCCESS;
        Result->State.dwPacketNumber = State.PacketNumber;
        Result->State.Gamepad.bLeftTrigger = State.LeftTrigger;
        Result->State.Gamepad.bRightTrigger = State.RightTrigger;
        Result->State.Gamepad.sThumbLX = (SHORT)XiWord(&State.Thumbs[0]);
        Result->State.Gamepad.sThumbLY = (SHORT)XiWord(&State.Thumbs[2]);
        Result->State.Gamepad.sThumbRX = (SHORT)XiWord(&State.Thumbs[4]);
        Result->State.Gamepad.sThumbRY = (SHORT)XiWord(&State.Thumbs[6]);
        Result->State.Gamepad.wButtons = XiWord(State.Buttons);
    }
    XI_TRACE(L"guide wait for controller %u ended (%lu)", Index, Result->Status);
    CloseHandle(Overlapped.hEvent);
    return S_OK;
}
