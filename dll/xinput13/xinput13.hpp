/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The DirectX redistributable XInput libraries, 1.1 through 1.3
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "../xinput/xinput.hpp"
#include "../xinput/protocol.hpp"

/* 11, 12 or 13 for XInput 1.1, 1.2 or 1.3 */
#ifndef XI_REVISION
#error XI_REVISION must name the library being built
#endif

#define XI_LED_OFF          0
#define XI_LED_ALTERNATE    13

/* The DirectSound endpoints of a controller's headset */
typedef struct _XI_SOUND_REQUEST
{
    GUID* Render;
    GUID* Capture;
} XI_SOUND_REQUEST;

/* answers.cpp */

HRESULT
XiLegacyGetCapabilities(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context);

HRESULT
XiLegacyQueryBattery(
    _Inout_ PXI_DEVICE Device,
    _In_ BYTE DeviceType,
    _Out_ XINPUT_BATTERY_INFORMATION* Battery);

HRESULT
XiLegacyGetBattery(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context);

HRESULT
XiGetSoundGuids(
    _Inout_ PXI_DEVICE Device,
    _Inout_opt_ PVOID Context);
