/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports of this area that are not written yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Only windows.h, so the placeholders do not clash with the SDK prototypes */
#include <windows.h>

#define MP_PLACEHOLDER(Name)     EXTERN_C     HRESULT     WINAPI     Name(VOID)     {         return E_NOTIMPL;     }

MP_PLACEHOLDER(MFClearLocalMFTs)
MP_PLACEHOLDER(MFCreateTransformActivate)
MP_PLACEHOLDER(MFEnumLocalMFTRegistrations)
MP_PLACEHOLDER(MFGetMFTMerit)
MP_PLACEHOLDER(MFInvalidateMFTEnumCache)
MP_PLACEHOLDER(MFTEnum)
MP_PLACEHOLDER(MFTEnum2)
MP_PLACEHOLDER(MFTEnumEx)
MP_PLACEHOLDER(MFTGetInfo)
MP_PLACEHOLDER(MFTRegister)
MP_PLACEHOLDER(MFTRegisterLocal)
MP_PLACEHOLDER(MFTRegisterLocalByCLSID)
MP_PLACEHOLDER(MFTUnregister)
MP_PLACEHOLDER(MFTUnregisterLocal)
MP_PLACEHOLDER(MFTUnregisterLocalByCLSID)
