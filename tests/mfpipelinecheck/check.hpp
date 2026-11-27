/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media Foundation pipeline checks shared declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

/* Where the generated clips live and what they hold */
struct CheckClips
{
    std::wstring Directory;
    std::wstring AvcAac;        /* H.264 640x360 30 fps 2 s, AAC 48 kHz stereo */
    std::wstring AvcFragmented; /* same content, fragmented MP4 */
    std::wstring AacOnly;       /* AAC in an MP4 (m4a) */
    std::wstring Hevc;          /* HEVC in MP4, when the host has an encoder */
    std::wstring Wave;          /* 16 bit PCM 44.1 kHz stereo */
    std::wstring Mp3;           /* MP3 44.1 kHz stereo */
    std::wstring Adts;          /* AAC in ADTS */
};

struct CheckContext
{
    CheckClips Clips;

    /* Scratch directory for files the checks write */
    std::wstring OutDirectory;

    /* Modules taken from the ReactX directory; the rest are the system ones */
    BOOLEAN ReactXMf;
    BOOLEAN ReactXReadWrite;
    BOOLEAN ReactXSrcSnk;
    BOOLEAN ReactXPlat;

    /* The ReactX decoders, encoder and processor stand in for the system classes */
    BOOLEAN ReactXTransforms;

    /* The ReactX mfsrcsnk.dll, loaded by path, for checks that drive its classes directly */
    HMODULE SrcSnk;

    /* A hardware D3D11 device for the D3D manager checks, null when there is none */
    ComPtr<ID3D11Device> Device;
    ComPtr<IMFDXGIDeviceManager> Manager;
    UINT ResetToken;
};

/* Comparable output goes to stdout; diagnostics that may differ go to stderr */
VOID
CheckPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

VOID
CheckNote(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

/* Prints "name: hr" and returns whether it succeeded */
BOOLEAN
CheckResult(
    _In_z_ PCSTR What,
    _In_ HRESULT Result);

/* Symbolic name of an HRESULT when known, hex otherwise */
std::string
CheckHrName(
    _In_ HRESULT Result);

/* Name of an attribute key or media type GUID when known, the braced GUID otherwise */
std::string
CheckGuidName(
    _In_ REFGUID Guid);

std::string
CheckEventName(
    _In_ MediaEventType Type);

/* One line per attribute, sorted by name so the order a store kept does not matter */
VOID
CheckDumpAttributes(
    _In_z_ PCSTR Prefix,
    _In_opt_ IMFAttributes* Attributes);

/* Like CheckDumpAttributes, skipping keys that legitimately differ between runs */
VOID
CheckDumpMediaType(
    _In_z_ PCSTR Prefix,
    _In_opt_ IMFMediaType* Type);

/* CRC32 of a sample's contiguous data; zero when it has none */
UINT32
CheckSampleCrc(
    _In_ IMFSample* Sample,
    _Out_opt_ DWORD* Length);

/* CRC32 of the first Limit bytes, for frames whose padding rows hold whatever the decoder left there */
UINT32
CheckSampleCrcPrefix(
    _In_ IMFSample* Sample,
    _In_ DWORD Limit,
    _Out_opt_ DWORD* Length);

/* Generates the clips with the system Media Foundation; skips ones that exist */
HRESULT
CheckMakeClips(
    _Inout_ CheckContext& Context);

VOID
CheckFindClips(
    _Inout_ CheckContext& Context);

/* Each area prints its own section */
VOID
CheckResolver(
    _Inout_ CheckContext& Context);

VOID
CheckSession(
    _Inout_ CheckContext& Context);

VOID
CheckTopology(
    _Inout_ CheckContext& Context);

VOID
CheckReader(
    _Inout_ CheckContext& Context);

VOID
CheckWriter(
    _Inout_ CheckContext& Context);

VOID
CheckSources(
    _Inout_ CheckContext& Context);

VOID
CheckSinks(
    _Inout_ CheckContext& Context);

/* sourcecheck.cpp: a class from the ReactX mfsrcsnk.dll when one is loaded, from COM otherwise */
HRESULT
CheckCreateSrcSnkClass(
    _In_ const CheckContext& Context,
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* Polls an event generator; MF_E_NO_EVENTS_AVAILABLE when nothing came in time */
HRESULT
CheckWaitEvent(
    _In_ IMFMediaEventGenerator* Generator,
    _In_ DWORD TimeoutMs,
    _Out_ ComPtr<IMFMediaEvent>& Event);

/* Opens Path with the byte stream handler Handler */
HRESULT
CheckCreateSource(
    _In_ const CheckContext& Context,
    _In_ REFCLSID Handler,
    _In_ const std::wstring& Path,
    _In_ BOOLEAN Verbose,
    _Out_ ComPtr<IMFMediaSource>& Source);
