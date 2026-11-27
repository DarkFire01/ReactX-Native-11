/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Entropy coding tables of the software H.264 decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

extern const UINT8 SwCoeffTokenLength[4][17 * 4];
extern const UINT8 SwCoeffTokenCode[4][17 * 4];
extern const UINT8 SwTotalZerosLength[15][16];
extern const UINT8 SwTotalZerosCode[15][16];
extern const UINT8 SwChromaDcTotalZerosLength[3][4];
extern const UINT8 SwChromaDcTotalZerosCode[3][4];
extern const UINT8 SwRunBeforeLength[7][15];
extern const UINT8 SwRunBeforeCode[7][15];
extern const UINT8 SwSignificant8x8Inc[63];
extern const UINT8 SwLast8x8Inc[63];

/* Sets every frame coding context of 9.3.1.1 for a slice */
VOID
SwCabacInitialize(
    _Out_writes_(460) UINT8* State,
    _In_ BOOLEAN IsIntraSlice,
    _In_ UINT CabacInitIdc,
    _In_ INT SliceQp);
