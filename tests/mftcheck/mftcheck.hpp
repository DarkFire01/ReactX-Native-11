/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of the Media Foundation transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <wrl/client.h>

#include <stdio.h>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

/* Which copy of a module a check runs against */
enum class McRuntime
{
    System,
    ReactX,
};

struct McOptions
{
    McRuntime Mft = McRuntime::System;
    McRuntime D3D = McRuntime::System;
    BOOLEAN Verbose = FALSE;
    BOOLEAN DumpFrames = FALSE;
    std::wstring ExeFolder;
};

extern McOptions McConfig;

VOID
McReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

std::string
McGuidName(
    _In_ REFGUID Guid);

std::string
McHr(
    _In_ HRESULT Result);

std::string
McDescribeType(
    _In_opt_ IMFAttributes* Type);

/* Prints every item, sorted by name, under Key */
VOID
McDumpAttributes(
    _In_z_ PCSTR Key,
    _In_opt_ IMFAttributes* Attributes);

/* Creates an object from Dll in System32 or the ReactX folder, as McConfig.Mft picks */
HRESULT
McCreateObject(
    _In_z_ PCWSTR Dll,
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object);

/* Always the System32 copy, for producing reference input */
HRESULT
McCreateSystemObject(
    _In_z_ PCWSTR Dll,
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object);

HRESULT
McCreateD3DDevice(
    _COM_Outptr_ ID3D11Device** Device);

HRESULT
McCreateDeviceManager(
    _In_ ID3D11Device* Device,
    _COM_Outptr_ IMFDXGIDeviceManager** Manager);

/* The interfaces, streams, attributes and type lists of a freshly created transform */
VOID
McProbeTransform(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform);

VOID
McListInputTypes(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform);

VOID
McListOutputTypes(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform);

VOID
McReportStreamInfo(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform);

HRESULT
McMakeMemorySample(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _COM_Outptr_ IMFSample** Sample);

/* Copies every buffer of Sample into Data */
HRESULT
McReadSample(
    _In_ IMFSample* Sample,
    _Out_ std::vector<UINT8>& Data);

UINT32
McCrc32(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size);

/* Deterministic NV12 frame with moving content */
VOID
McMakePattern(
    _Out_ std::vector<UINT8>& Frame,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Index);

double
McPsnr(
    _In_reads_(Count) const UINT8* First,
    _In_reads_(Count) const UINT8* Second,
    _In_ SIZE_T Count);

/* One encoded access unit of a generated reference stream */
struct McUnit
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    LONGLONG Duration;
    BOOLEAN IsKey;
};

/* H.264 Annex B access units encoded by the system encoder */
HRESULT
McEncodeReferenceH264(
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Frames,
    _In_ UINT32 Profile,
    _In_ UINT32 BFrames,
    _Out_ std::vector<McUnit>& Units);

/* Each suite returns the number of checks that failed outright */
typedef
ULONG
MC_SUITE(VOID);

MC_SUITE McRunH264DecoderSuite;
MC_SUITE McRunMpeg2DecoderSuite;
MC_SUITE McRunVideoProcessorSuite;
MC_SUITE McRunH264EncoderSuite;
MC_SUITE McRunAudioDecoderSuite;
MC_SUITE McRunProbeSuite;
