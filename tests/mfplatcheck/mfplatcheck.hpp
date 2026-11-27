/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of the Media Foundation platform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <objbase.h>
#include <propvarutil.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <rtworkq.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

/* Prints "<suite>.<key> = <value>" so two runs can be compared line by line */
VOID
PcReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

/* A GUID as text, by its SDK name where the checks know one */
std::string
PcGuidName(
    _In_ REFGUID Guid);

/* A PROPVARIANT as text */
std::string
PcValueText(
    _In_ const PROPVARIANT* Value);

/* Every item of a store in index order */
VOID
PcReportAttributes(
    _In_z_ PCSTR Key,
    _In_opt_ IMFAttributes* Attributes);

/* Bytes as hex */
std::string
PcHex(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size);

/* Whether the run is against the ReactX copies, for the rare check that has to know */
extern BOOLEAN PcReactX;

/* Each suite reports what it saw and never stops on a mismatch */
typedef VOID PC_SUITE(VOID);

PC_SUITE PcRunAttributes;
PC_SUITE PcRunMediaTypes;
PC_SUITE PcRunBuffers;
PC_SUITE PcRunByteStreams;
PC_SUITE PcRunWorkQueues;
PC_SUITE PcRunMft;
PC_SUITE PcRunMisc;
