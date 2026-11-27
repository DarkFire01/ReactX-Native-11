/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared pieces of the media engine and EVR comparison
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <mferror.h>
#include <wrl/client.h>

#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

/* What a child run is told about its clips and output */
struct McConfig
{
    std::wstring Runtime;
    std::wstring OutDir;
    std::wstring VideoClip;
    std::wstring AvClip;
    std::wstring AudioClip;
    PCWSTR Section;
};

extern McConfig McRun;

BOOLEAN
McWant(
    _In_z_ PCSTR Name);

/* Starts a section; every line logged after it is tagged with the name */
VOID
McSection(
    _In_z_ PCSTR Name);

/* A line both runtimes must print the same */
VOID
McLog(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

/* A line printed for reference only, such as timings */
VOID
McNote(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

/* Saves 32 bit BGRA pixels for the parent to score against the other runtime */
VOID
McDumpFrame(
    _In_z_ PCSTR Name,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_reads_bytes_(Pitch * Height) const BYTE* Pixels,
    _In_ UINT Pitch);

/* Full path of the module a runtime name stands for */
std::wstring
McRuntimeModule(
    _In_z_ PCWSTR Dll);

HRESULT
McWriteClips(
    _In_z_ PCWSTR Directory,
    _Out_ std::wstring& AvClip,
    _Out_ std::wstring& AudioClip);

VOID
McRunEngine(VOID);

VOID
McRunEvr(VOID);

PCSTR
McHr(
    _In_ HRESULT hr);
