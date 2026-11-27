/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of msauddecmft.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mmreg.h>
#include <codecapi.h>
#include <wrl/client.h>

#include <new>
#include <vector>

#include "trace.hpp"

using Microsoft::WRL::ComPtr;

/* Every live object and LockServer call keeps the module loaded */
extern LONG AudObjectCount;

/* The MPEG-4 raw AAC subtype, WAVE_FORMAT_RAW_AAC1 */
static const GUID AudFormatRawAac = { 0x000000ff, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

static const CLSID AudClsidAacDecoder = { 0x32d186a7, 0x218f, 0x4c75, { 0x88, 0x76, 0xdd, 0x77, 0x27, 0x3a, 0x89, 0x99 } };
static const CLSID AudClsidMpegAudioDecoder = { 0x70707b39, 0xb2ca, 0x4015, { 0xab, 0xea, 0xf8, 0x44, 0x7d, 0x22, 0xd8, 0x8b } };
static const CLSID AudClsidAacRemux = { 0xbba922ed, 0x0ab7, 0x40a7, { 0x9e, 0x69, 0x49, 0x59, 0x84, 0x86, 0x6a, 0x23 } };

/* Reads big endian bit fields; reads past the end return zeros and mark the reader as overrun */
class AudBitReader
{
public:
    AudBitReader(
        _In_reads_bytes_(Size) const UINT8* Data,
        _In_ SIZE_T Size)
        : Data(Data),
          SizeInBits(Size * 8)
    {
    }

    UINT32
    Read(
        _In_ UINT Count)
    {
        UINT32 Value = 0;

        while (Count-- > 0)
            Value = (Value << 1) | ReadBit();

        return Value;
    }

    UINT32
    ReadBit()
    {
        UINT32 Bit;

        if (Position >= SizeInBits)
        {
            IsOverrun = TRUE;
            return 0;
        }

        Bit = (Data[Position >> 3] >> (7 - (Position & 7))) & 1;
        Position++;
        return Bit;
    }

    VOID
    Skip(
        _In_ SIZE_T Count)
    {
        Position += Count;
        if (Position > SizeInBits)
        {
            Position = SizeInBits;
            IsOverrun = TRUE;
        }
    }

    VOID
    AlignToByte()
    {
        Skip((8 - (Position & 7)) & 7);
    }

    SIZE_T
    GetPosition() const
    {
        return Position;
    }

    SIZE_T
    GetRemaining() const
    {
        return SizeInBits - Position;
    }

    BOOLEAN
    HasFailed() const
    {
        return IsOverrun;
    }

private:
    const UINT8* Data;
    SIZE_T SizeInBits;
    SIZE_T Position = 0;
    BOOLEAN IsOverrun = FALSE;
};

HRESULT
AudCreateAacDecoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
AudCreateAacRemux(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
AudCreateMpegDecoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);
