/*
 * PROJECT:     ReactX XInput
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Request codes and the layouts every XInput revision shares with the driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <xinput.h>

#define XI_IOCTL_GET_INFORMATION    0x80006000
#define XI_IOCTL_GET_SHARE_BUTTON   0x80006380
#define XI_IOCTL_SET_STATE          0x8000A010
#define XI_IOCTL_POWER_OFF          0x8000A01C
#define XI_IOCTL_GET_CAPABILITIES   0x8000E004
#define XI_IOCTL_GET_LED_STATE      0x8000E008
#define XI_IOCTL_GET_STATE          0x8000E00C
#define XI_IOCTL_WAIT_FOR_GUIDE     0x8000E014
#define XI_IOCTL_GET_BATTERY        0x8000E018
#define XI_IOCTL_GET_AUDIO          0x8000E020
#define XI_IOCTL_GET_BASE_BUS       0x8000E3FC

/* Capabilities the first protocol cannot report, so every such controller claims them */
static const XINPUT_CAPABILITIES XiFirstVersionCapabilities =
{
    XINPUT_DEVTYPE_GAMEPAD, XINPUT_DEVSUBTYPE_GAMEPAD, XINPUT_CAPS_VOICE_SUPPORTED,
    { 0xF3FF, 1, 1, 1, 1, 1, 1 },
    { 1, 1 },
};

#pragma pack(push, 1)

/* Most requests name the protocol revision and the controller on the interface */
typedef struct _XI_REQUEST
{
    USHORT Version;
    UCHAR Index;
} XI_REQUEST;

typedef struct _XI_CAPS_V1
{
    USHORT Version;
    UCHAR Type;
    UCHAR SubType;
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
} XI_CAPS_V1;

#pragma pack(pop)

static_assert(sizeof(XI_CAPS_V1) == 24, "early capabilities are 24 bytes");
