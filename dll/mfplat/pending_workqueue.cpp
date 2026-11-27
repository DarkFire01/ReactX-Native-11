/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports of this area that are not written yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Only windows.h, so the placeholders do not clash with the SDK prototypes */
#include <windows.h>

#define MP_PLACEHOLDER(Name)     EXTERN_C     HRESULT     WINAPI     Name(VOID)     {         return E_NOTIMPL;     }

MP_PLACEHOLDER(MFAllocateWorkQueue)
MP_PLACEHOLDER(MFBeginRegisterWorkQueueWithMMCSS)
MP_PLACEHOLDER(MFCreateEventQueue)
MP_PLACEHOLDER(MFCreateMediaEvent)
MP_PLACEHOLDER(MFCreateMediaEventResult)
MP_PLACEHOLDER(MFDeserializeEvent)
MP_PLACEHOLDER(MFGetTimerPeriodicity)
MP_PLACEHOLDER(MFPutWorkItem)
MP_PLACEHOLDER(MFPutWorkItem2)
MP_PLACEHOLDER(MFPutWorkItemEx)
MP_PLACEHOLDER(MFPutWorkItemEx2)
MP_PLACEHOLDER(MFScheduleWorkItem)
MP_PLACEHOLDER(MFSerializeEvent)
