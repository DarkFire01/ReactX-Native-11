/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller interfaces: finding them, opening them and the memory their records use
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinput.hpp"

const GUID XiInterfaceClass = { 0xEC87F1E3, 0xC13B, 0x4100, { 0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB } };

PVOID
XiAllocate(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
XiFree(
    _In_opt_ PVOID Memory)
{
    if (Memory != nullptr)
        HeapFree(GetProcessHeap(), 0, Memory);
}

/* Fetches an interface's path into the shared detail buffer, growing it once if it is short */
BOOLEAN
XiFetchDetail(
    _In_ HDEVINFO List,
    _In_ PSP_DEVICE_INTERFACE_DATA Interface,
    _Inout_ PSP_DEVICE_INTERFACE_DETAIL_DATA_W* Detail,
    _Inout_ DWORD* DetailSize)
{
    DWORD Required = *DetailSize;

    if (*Detail != nullptr)
    {
        ZeroMemory(*Detail, *DetailSize);
        (*Detail)->cbSize = sizeof(**Detail);
    }
    if (SetupDiGetDeviceInterfaceDetailW(List, Interface, *Detail, *DetailSize, &Required, nullptr))
        return TRUE;
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return FALSE;

    XiFree(*Detail);
    *Detail = nullptr;
    *DetailSize = 0;
    *Detail = static_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(XiAllocate(Required ? Required : 1));
    if (*Detail == nullptr)
        return FALSE;
    (*Detail)->cbSize = sizeof(**Detail);
    *DetailSize = Required;
    return SetupDiGetDeviceInterfaceDetailW(List, Interface, *Detail, *DetailSize, nullptr, nullptr) != FALSE;
}

VOID
XiDestroyDevice(
    _In_opt_ PXI_DEVICE Device)
{
    if (Device == nullptr)
        return;
    if (Device->GuideWait != INVALID_HANDLE_VALUE)
        CloseHandle(Device->GuideWait);
    if (Device->Device != INVALID_HANDLE_VALUE)
        CloseHandle(Device->Device);
    XiFree(Device->Path);
    XiFree(Device);
}

/* Just enough of a controller to address the interface it was opened on directly */
BOOLEAN
XiFillFromInterface(
    _In_ HANDLE Handle,
    _Out_ PXI_DEVICE Device)
{
    XI_INTERFACE_INFORMATION Information = {};

    ZeroMemory(Device, sizeof(*Device));
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    if (FAILED(XiQueryInformation(Handle, &Information)) || (Information.Flags & 0x80))
        return FALSE;

    Device->Flags = XI_DEVICE_CONNECTED;
    Device->Device = Handle;
    Device->GuideWait = INVALID_HANDLE_VALUE;
    Device->Version = Information.Version;
    Device->VendorId = Information.VendorId;
    Device->ProductId = Information.ProductId;
    return TRUE;
}

HANDLE
XiOpenDevice(
    _In_z_ PCWSTR Path,
    _In_ DWORD Attributes)
{
    return CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                       Attributes, nullptr);
}

XiInterfaceWalk::~XiInterfaceWalk()
{
    if (List != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(List);
    XiFree(Detail);
}

BOOLEAN
XiInterfaceWalk::Restart(VOID)
{
    if (List != INVALID_HANDLE_VALUE)
    {
        SetupDiDestroyDeviceInfoList(List);
        List = INVALID_HANDLE_VALUE;
    }
    Index = 0;
    if (Detail == nullptr)
    {
        DetailSize = 264;
        Detail = static_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(XiAllocate(DetailSize));
        if (Detail == nullptr)
        {
            DetailSize = 0;
            return FALSE;
        }
    }

    List = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (List == INVALID_HANDLE_VALUE || List == nullptr)
    {
        List = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    return SetupDiGetClassDevsExW(&XiInterfaceClass, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE, List,
                                  nullptr, nullptr) != INVALID_HANDLE_VALUE;
}

BOOLEAN
XiInterfaceWalk::Next(
    _Out_ PHANDLE Handle)
{
    SP_DEVICE_INTERFACE_DATA Interface = {};

    *Handle = INVALID_HANDLE_VALUE;
    if (List == INVALID_HANDLE_VALUE || Detail == nullptr)
        return FALSE;

    Interface.cbSize = sizeof(Interface);
    if (!SetupDiEnumDeviceInterfaces(List, nullptr, &XiInterfaceClass, Index, &Interface))
        return FALSE;
    Index++;
    if (!XiFetchDetail(List, &Interface, &Detail, &DetailSize))
        return FALSE;

    *Handle = XiOpenDevice(Detail->DevicePath, FILE_ATTRIBUTE_NORMAL);
    return TRUE;
}
