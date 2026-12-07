/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Capabilities, batteries and headset endpoints as the redistributable libraries report them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* The DirectSound property set and its class get their storage here */
#include <initguid.h>
#include "xinput13.hpp"

#include <mmsystem.h>
#include <dsound.h>
#include <dsconf.h>
#include <strsafe.h>

typedef HRESULT (WINAPI* PXI_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);

static const GUID XiNoGuid = {};

/* Endpoints match when their interface path starts with the headset's USB interface */
typedef struct _XI_SOUND_MATCH
{
    PCWSTR Prefix;
    GUID* Render;
    GUID* Capture;
} XI_SOUND_MATCH;

/* The earlier libraries report no voice support from the driver's answer */
#if XI_REVISION >= 13
#define XI_ANSWER_FLAGS     XINPUT_CAPS_VOICE_SUPPORTED
#define XI_BUTTON_MASK      0xF7FF
#else
#define XI_ANSWER_FLAGS     0
#define XI_BUTTON_MASK      0xF3FF
#endif

HRESULT
XiLegacyGetCapabilities(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    XINPUT_CAPABILITIES* Capabilities = static_cast<XINPUT_CAPABILITIES*>(Context);
    XI_REQUEST Request = { 0x101, Device->Index };
    XI_CAPS_V1 Answer = {};
    HRESULT hr;

    if (!(Device->Flags & XI_DEVICE_CONNECTED))
        return E_FAIL;
    if (Device->Version == 0x100)
    {
        /* 1.1 fills in only the part ahead of the thumbsticks */
#if XI_REVISION == 11
        memcpy(Capabilities, &XiFirstVersionCapabilities, 8);
#else
        *Capabilities = XiFirstVersionCapabilities;
#endif
        return S_OK;
    }

    /* Every later protocol is asked in the first layout, which carries no flags or IDs */
    hr = XiIoctl(Device->Device, XI_IOCTL_GET_CAPABILITIES, &Request, sizeof(Request), &Answer, sizeof(Answer), nullptr);
    if (FAILED(hr))
        return hr;
    Capabilities->Type = Answer.Type;
    Capabilities->SubType = Answer.SubType;
    Capabilities->Flags = XI_ANSWER_FLAGS;
    Capabilities->Gamepad.wButtons = Answer.Buttons & XI_BUTTON_MASK;
    Capabilities->Gamepad.bLeftTrigger = Answer.LeftTrigger;
    Capabilities->Gamepad.bRightTrigger = Answer.RightTrigger;
    Capabilities->Gamepad.sThumbLX = Answer.ThumbLX;
    Capabilities->Gamepad.sThumbLY = Answer.ThumbLY;
    Capabilities->Gamepad.sThumbRX = Answer.ThumbRX;
    Capabilities->Gamepad.sThumbRY = Answer.ThumbRY;
    Capabilities->Vibration.wLeftMotorSpeed = Answer.LeftMotor;
    Capabilities->Vibration.wRightMotorSpeed = Answer.RightMotor;
    return S_OK;
}

static
BOOL
CALLBACK
XiSoundCallback(
    _In_opt_ PDSPROPERTY_DIRECTSOUNDDEVICE_DESCRIPTION_W_DATA Description,
    _In_opt_ LPVOID Context)
{
    XI_SOUND_MATCH* Match = static_cast<XI_SOUND_MATCH*>(Context);
    SIZE_T Length;

    if (Match == nullptr || Description == nullptr)
        return FALSE;
    if (Description->Type != DIRECTSOUNDDEVICE_TYPE_WDM || Description->Interface == nullptr)
        return TRUE;

    Length = wcslen(Match->Prefix);
    if (wcslen(Description->Interface) < Length || memcmp(Description->Interface, Match->Prefix, Length * sizeof(WCHAR)) != 0)
        return TRUE;

    if (Description->DataFlow == DIRECTSOUNDDEVICE_DATAFLOW_RENDER)
        *Match->Render = Description->DeviceId;
    else if (Description->DataFlow == DIRECTSOUNDDEVICE_DATAFLOW_CAPTURE)
        *Match->Capture = Description->DeviceId;
    return TRUE;
}

/* Asks DirectSound's private property set for every WDM endpoint and keeps the headset's */
static
HRESULT
XiFindSoundDevices(
    _In_ USHORT VendorId,
    _In_ USHORT ProductId,
    _In_ UCHAR Interface,
    _Inout_ XI_SOUND_REQUEST* Request)
{
    DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W_DATA Enumerate = {};
    PXI_GET_CLASS_OBJECT GetClassObject;
    IClassFactory* Factory = nullptr;
    IKsPropertySet* Property = nullptr;
    XI_SOUND_MATCH Match;
    WCHAR Prefix[64];
    HMODULE Module;
    HRESULT hr;

    Module = LoadLibraryW(L"dsound.dll");
    if (Module == nullptr)
    {
        XI_TRACE(L"dsound.dll did not load (%lu)", GetLastError());
        return E_FAIL;
    }
    GetClassObject = reinterpret_cast<PXI_GET_CLASS_OBJECT>(GetProcAddress(Module, "DllGetClassObject"));
    if (GetClassObject == nullptr)
    {
        FreeLibrary(Module);
        return E_FAIL;
    }
    if (FAILED(StringCchPrintfW(Prefix, ARRAYSIZE(Prefix), L"\\\\?\\USB#VID_%04X&PID_%04X&IA_%02X", VendorId, ProductId,
                                Interface)))
    {
        FreeLibrary(Module);
        return E_FAIL;
    }

    hr = GetClassObject(CLSID_DirectSoundPrivate, __uuidof(IClassFactory), reinterpret_cast<LPVOID*>(&Factory));
    if (FAILED(hr))
    {
        XI_TRACE(L"DirectSound private class unavailable (0x%08lX)", hr);
        FreeLibrary(Module);
        return hr;
    }
    hr = Factory->CreateInstance(nullptr, IID_IKsPropertySet, reinterpret_cast<LPVOID*>(&Property));
    Factory->Release();
    if (FAILED(hr))
    {
        FreeLibrary(Module);
        return hr;
    }

    Match.Prefix = Prefix;
    Match.Render = Request->Render;
    Match.Capture = Request->Capture;
    Enumerate.Callback = XiSoundCallback;
    Enumerate.Context = &Match;
    hr = Property->Get(DSPROPSETID_DirectSoundDevice, DSPROPERTY_DIRECTSOUNDDEVICE_ENUMERATE_W, nullptr, 0, &Enumerate,
                       sizeof(Enumerate), nullptr);
    Property->Release();
    FreeLibrary(Module);
    return hr;
}

/*
 * Newer drivers name the headset interface themselves and a controller without one fails; older
 * ones carry it in the state, where 255 means no headset and both GUIDs stay empty.
 */
HRESULT
XiGetSoundGuids(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    XI_SOUND_REQUEST* Request = static_cast<XI_SOUND_REQUEST*>(Context);
    USHORT VendorId = Device->VendorId;
    USHORT ProductId = Device->ProductId;
    UCHAR Interface = Device->AudioInterface;
    HRESULT hr;

    ZeroMemory(Request->Render, sizeof(*Request->Render));
    ZeroMemory(Request->Capture, sizeof(*Request->Capture));
    if (!(Device->Flags & XI_DEVICE_CONNECTED))
        return E_FAIL;

#if XI_REVISION >= 13
    if (Device->Version >= 0x102)
    {
        if (FAILED(XiQueryAudioInformation(Device, &VendorId, &ProductId, &Interface)))
            return E_FAIL;
        if (Device->AudioInterface == XI_NONE)
            return E_FAIL;
    }
    else
#endif
    {
        hr = XiReadState(Device);
        if (FAILED(hr))
            return hr;
        if (!(Device->Flags & XI_DEVICE_CONNECTED))
            return E_FAIL;
        Interface = Device->AudioInterface;
        if (Interface == XI_NONE)
            return S_OK;
    }

    return XiFindSoundDevices(VendorId, ProductId, Interface, Request);
}

/* Older protocols cannot report batteries: a wired controller, full, and a headset only if DirectSound has one */
HRESULT
XiLegacyQueryBattery(
    _Inout_ PXI_DEVICE Device,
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
        Battery->BatteryType = Answer[2];
        Battery->BatteryLevel = Answer[3];
        return S_OK;
    }

    Result.BatteryType = BATTERY_TYPE_WIRED;
    Result.BatteryLevel = BATTERY_LEVEL_FULL;
    if (DeviceType == BATTERY_DEVTYPE_HEADSET)
    {
        GUID Render;
        GUID Capture;
        XI_SOUND_REQUEST Sound = { &Render, &Capture };

        if (FAILED(XiGetSoundGuids(Device, &Sound)) || IsEqualGUID(Render, XiNoGuid))
        {
            Result.BatteryType = BATTERY_TYPE_DISCONNECTED;
            Result.BatteryLevel = BATTERY_LEVEL_EMPTY;
        }
    }
    *Battery = Result;
    return S_OK;
}

HRESULT
XiLegacyGetBattery(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context)
{
    XI_BATTERY_REQUEST* Request = static_cast<XI_BATTERY_REQUEST*>(Context);

    if (!(Device->Flags & XI_DEVICE_CONNECTED))
        return E_FAIL;
    return XiLegacyQueryBattery(Device, Request->DeviceType, Request->Battery);
}
