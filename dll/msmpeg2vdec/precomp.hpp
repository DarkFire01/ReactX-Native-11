/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of msmpeg2vdec.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11_4.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <new>
#include <vector>

#include "trace.hpp"

using Microsoft::WRL::ComPtr;

/* Every live object and LockServer call keeps the module loaded */
extern LONG MvdObjectCount;

static const CLSID MvdClsidMpegVideoDecoder = { 0x2d709e52, 0x123f, 0x49b5, { 0x9c, 0xbc, 0x9a, 0xf5, 0xcd, 0xe2, 0x8f, 0xb9 } };
static const CLSID MvdClsidH264Remux = { 0x05a47ebb, 0x8bf0, 0x4cbf, { 0xad, 0x2f, 0x3b, 0x71, 0xd7, 0x58, 0x66, 0xf5 } };

/* Transform attributes the system decoder carries that the SDK does not name; they all start at zero */
static const GUID MvdAttributeUnnamed1 = { 0x8ea2e44a, 0xdd86, 0x4bba, { 0xa0, 0x48, 0x2b, 0x20, 0x3f, 0x26, 0xf4, 0xa7 } };
static const GUID MvdAttributeUnnamed2 = { 0xac2c1838, 0x1eb9, 0x4933, { 0x85, 0xa3, 0xcd, 0x62, 0xd1, 0xb9, 0xec, 0x1b } };
static const GUID MvdAttributeUnnamed3 = { 0xc0bbf0ca, 0x86cb, 0x49b3, { 0xb3, 0x6c, 0xf2, 0xd0, 0x2b, 0xea, 0x31, 0xda } };

/* Output type item naming the DXVA profile the surfaces come from */
static const GUID MvdAttributeDecoderProfile = { 0x657c3e17, 0x3341, 0x41a7, { 0x9a, 0xe6, 0x37, 0xa9, 0xd6, 0x99, 0x85, 0x1f } };

/* What CreateInstance of the MPEG-2 decoder returns on Windows editions without the MPEG-2 license */
constexpr HRESULT MvdMpeg2NotLicensed = (HRESULT)0xC004F011;

HRESULT
MvdCreateH264Decoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
MvdCreateH264Remux(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* One access unit cut out of an Annex B byte stream, with the time of the sample it started in */
struct MvdUnit
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    LONGLONG Duration;
    BOOLEAN HasTime;
    BOOLEAN IsDiscontinuity;
};

/* Cuts an H.264 Annex B byte stream into access units at the 7.4.1.2.3 boundaries */
class MvdAccessUnitSplitter
{
public:
    VOID
    Append(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size,
        _In_ LONGLONG Time,
        _In_ LONGLONG Duration,
        _In_ BOOLEAN HasTime,
        _In_ BOOLEAN IsDiscontinuity);

    /* Moves out the next complete access unit; at end of stream the remainder counts as complete */
    BOOLEAN
    Next(
        _In_ BOOLEAN EndOfStream,
        _Out_ MvdUnit& Unit);

    VOID
    Clear();

private:
    struct Mark
    {
        SIZE_T Offset;
        LONGLONG Time;
        LONGLONG Duration;
        BOOLEAN HasTime;
        BOOLEAN IsDiscontinuity;
    };

    std::vector<UINT8> Buffer;
    std::vector<Mark> Marks;
    SIZE_T ScanOffset = 0;
    SIZE_T UnitStart = 0;
    BOOLEAN HasSlice = FALSE;
    BOOLEAN HasStart = FALSE;
};

/* Finds the next 00 00 01 at or after Offset; returns Size when there is none */
SIZE_T
MvdFindStartCode(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ SIZE_T Offset);

/* TRUE when the slice NAL at Payload starts a new picture, first_mb_in_slice being zero */
BOOLEAN
MvdIsFirstSliceOfPicture(
    _In_reads_bytes_(Size) const UINT8* Payload,
    _In_ SIZE_T Size);
