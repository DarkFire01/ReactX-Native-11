/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media buffers, samples, allocators and the DXGI device manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

#include <d3d9.h>
#include <wincodec.h>
#include <mediaobj.h>
#include <evr.h>
#include <d3d11_1.h>
#include <d3d12.h>

/* The power of two a pointer is aligned to, capped at 4096 */
static
ULONG
PcAlignmentOf(
    _In_opt_ const VOID* Pointer)
{
    ULONG_PTR Value = reinterpret_cast<ULONG_PTR>(Pointer);
    ULONG Alignment = 1;

    if (Value == 0)
        return 0;
    while (Alignment < 4096 && (Value & Alignment) == 0)
        Alignment <<= 1;
    return Alignment;
}

/* Which of the threading interfaces an object answers */
static
VOID
PcReportThreading(
    _In_z_ PCSTR Key,
    _In_ IUnknown* Object)
{
    ComPtr<IUnknown> Marshal;
    ComPtr<IUnknown> Agile;
    char Name[96];

    sprintf_s(Name, "%s.threading", Key);
    PcReport(Name, "marshal 0x%08lX agile 0x%08lX", Object->QueryInterface(IID_IMarshal, &Marshal),
             Object->QueryInterface(IID_IAgileObject, &Agile));
}

static
VOID
PcReportInterfaces(
    _In_z_ PCSTR Key,
    _In_ IUnknown* Object)
{
    static const struct
    {
        const IID* Iid;
        PCSTR Name;
    } Interfaces[] =
    {
        { &IID_IMFMediaBuffer, "mediabuffer" },
        { &IID_IMF2DBuffer, "2d" },
        { &IID_IMF2DBuffer2, "2d2" },
        { &IID_IMFDXGIBuffer, "dxgi" },
        { &IID_IMFGetService, "getservice" },
        { &IID_IMFAttributes, "attributes" },
        { &IID_IMFSample, "sample" },
        { &IID_IMFTrackedSample, "tracked" },
        { &IID_IMFDesiredSample, "desired" },
        { &__uuidof(IMediaBuffer), "legacy" },
        { &IID_IMarshal, "marshal" },
        { &IID_IAgileObject, "agile" },
    };
    std::string Text;
    char Name[96];

    for (const auto& Each : Interfaces)
    {
        ComPtr<IUnknown> Unknown;

        if (SUCCEEDED(Object->QueryInterface(*Each.Iid, &Unknown)))
        {
            Text += Text.empty() ? "" : " ";
            Text += Each.Name;
        }
    }
    sprintf_s(Name, "%s.interfaces", Key);
    PcReport(Name, "%s", Text.c_str());
}

static
VOID
PcReportLengths(
    _In_z_ PCSTR Key,
    _In_ IMFMediaBuffer* Buffer)
{
    DWORD Max = 0xDEAD;
    DWORD Current = 0xDEAD;
    HRESULT MaxHr;
    HRESULT CurrentHr;
    char Name[96];

    MaxHr = Buffer->GetMaxLength(&Max);
    CurrentHr = Buffer->GetCurrentLength(&Current);
    sprintf_s(Name, "%s.lengths", Key);
    PcReport(Name, "max 0x%08lX %lu current 0x%08lX %lu", MaxHr, Max, CurrentHr, Current);
}

static
VOID
PcMemoryBuffers(VOID)
{
    static const DWORD Alignments[] = { 0, 1, 3, 7, 15, 31, 63, 127, 255, 511, 1023, 4095, 8191, 16383 };
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFMediaBuffer> Wrapper;
    BYTE* Data;
    BYTE* Again;
    DWORD Max;
    DWORD Current;
    char Name[64];
    HRESULT hr;

    hr = MFCreateMemoryBuffer(0, &Buffer);
    PcReport("memory0", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportLengths("memory0", Buffer.Get());
        Data = nullptr;
        hr = Buffer->Lock(&Data, &Max, &Current);
        PcReport("memory0.lock", "0x%08lX data %d", hr, Data != nullptr);
        if (SUCCEEDED(hr))
            Buffer->Unlock();
    }

    hr = MFCreateMemoryBuffer(100, &Buffer);
    PcReport("memory", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportInterfaces("memory", Buffer.Get());
    PcReportLengths("memory", Buffer.Get());
    PcReport("memory.set101", "0x%08lX", Buffer->SetCurrentLength(101));
    PcReport("memory.set100", "0x%08lX", Buffer->SetCurrentLength(100));
    PcReport("memory.set5", "0x%08lX", Buffer->SetCurrentLength(5));
    PcReportLengths("memory", Buffer.Get());
    PcReport("memory.unlock_unlocked", "0x%08lX", Buffer->Unlock());

    Data = nullptr;
    Max = Current = 0xDEAD;
    hr = Buffer->Lock(&Data, &Max, &Current);
    PcReport("memory.lock", "0x%08lX max %lu current %lu aligned16 %d", hr, Max, Current, PcAlignmentOf(Data) >= 16);
    Again = nullptr;
    hr = Buffer->Lock(&Again, nullptr, nullptr);
    PcReport("memory.lock_again", "0x%08lX same %d", hr, Again == Data);
    PcReport("memory.unlock1", "0x%08lX", Buffer->Unlock());
    PcReport("memory.unlock2", "0x%08lX", Buffer->Unlock());
    PcReport("memory.unlock3", "0x%08lX", Buffer->Unlock());

    for (DWORD Alignment : Alignments)
    {
        sprintf_s(Name, "aligned_%lu", Alignment);
        hr = MFCreateAlignedMemoryBuffer(33, Alignment, &Buffer);
        if (FAILED(hr))
        {
            PcReport(Name, "0x%08lX", hr);
            continue;
        }
        Data = nullptr;
        Buffer->Lock(&Data, &Max, &Current);
        PcReport(Name, "0x%08lX max %lu current %lu aligned_to_mask %d", hr, Max, Current,
                 (reinterpret_cast<ULONG_PTR>(Data) & Alignment) == 0);
        Buffer->Unlock();
    }

    /* Wrappers see a window of another buffer */
    hr = MFCreateMemoryBuffer(64, &Buffer);
    if (FAILED(hr))
        return;
    Buffer->SetCurrentLength(40);
    Buffer->Lock(&Data, nullptr, nullptr);
    for (Max = 0; Max < 64; Max++)
        Data[Max] = static_cast<BYTE>(Max);
    Buffer->Unlock();

    struct
    {
        PCSTR Name;
        DWORD Offset;
        DWORD Length;
    } Windows[] =
    {
        { "wrap_8_16", 8, 16 },
        { "wrap_0_64", 0, 64 },
        { "wrap_0_65", 0, 65 },
        { "wrap_60_8", 60, 8 },
        { "wrap_64_0", 64, 0 },
        { "wrap_65_0", 65, 0 },
        { "wrap_40_10", 40, 10 },
        { "wrap_0_0", 0, 0 },
        { "wrap_0_40", 0, 40 },
        { "wrap_0_41", 0, 41 },
        { "wrap_10_30", 10, 30 },
        { "wrap_10_31", 10, 31 },
        { "wrap_39_1", 39, 1 },
        { "wrap_40_0", 40, 0 },
        { "wrap_41_0", 41, 0 },
        { "wrap_63_1", 63, 1 },
    };
    /* Every wrapper stays alive, as Windows recycles freed ones without checking the window again */
    std::vector<ComPtr<IMFMediaBuffer>> Kept;

    for (const auto& Window : Windows)
    {
        if (Wrapper != nullptr)
            Kept.push_back(Wrapper);
        Wrapper.Reset();
        hr = MFCreateMediaBufferWrapper(Buffer.Get(), Window.Offset, Window.Length, &Wrapper);
        PcReport(Window.Name, "0x%08lX", hr);
        if (FAILED(hr))
            continue;
        PcReportLengths(Window.Name, Wrapper.Get());
        Data = nullptr;
        hr = Wrapper->Lock(&Data, &Max, &Current);
        sprintf_s(Name, "%s.lock", Window.Name);
        PcReport(Name, "0x%08lX max %lu current %lu first %d", hr, Max, Current,
                 Data != nullptr && Max != 0 ? Data[0] : -1);
        if (SUCCEEDED(hr))
            Wrapper->Unlock();
        sprintf_s(Name, "%s.set_max", Window.Name);
        PcReport(Name, "0x%08lX", Wrapper->SetCurrentLength(Window.Length));
        sprintf_s(Name, "%s.set_over", Window.Name);
        PcReport(Name, "0x%08lX", Wrapper->SetCurrentLength(Window.Length + 1));
        PcReportLengths(Window.Name, Wrapper.Get());
    }
    PcReportLengths("wrapped_after", Buffer.Get());
    if (SUCCEEDED(MFCreateMediaBufferWrapper(Buffer.Get(), 4, 8, &Wrapper)))
    {
        PcReportInterfaces("wrapper", Wrapper.Get());
        Wrapper->Lock(&Data, nullptr, nullptr);
        PcReport("wrapper.unlock_parent_while_locked", "0x%08lX", Buffer->Unlock());
        PcReport("wrapper.unlock", "0x%08lX", Wrapper->Unlock());
        PcReport("wrapper.unlock_again", "0x%08lX", Wrapper->Unlock());
        Buffer->SetCurrentLength(2);
        PcReportLengths("wrapper_parent_shrunk", Wrapper.Get());
        hr = Wrapper->Lock(&Data, &Max, &Current);
        PcReport("wrapper.lock_parent_shrunk", "0x%08lX max %lu current %lu", hr, Max, Current);
        if (SUCCEEDED(hr))
            Wrapper->Unlock();
    }
}

struct PcFormat
{
    PCSTR Name;
    DWORD FourCC;
};

static const PcFormat PcFormats[] =
{
    { "rgb32", D3DFMT_X8R8G8B8 },
    { "argb32", D3DFMT_A8R8G8B8 },
    { "rgb24", D3DFMT_R8G8B8 },
    { "rgb565", D3DFMT_R5G6B5 },
    { "rgb555", D3DFMT_X1R5G5B5 },
    { "rgb8", D3DFMT_P8 },
    { "a2r10", D3DFMT_A2R10G10B10 },
    { "a16b16", D3DFMT_A16B16G16R16F },
    { "l8", D3DFMT_L8 },
    { "l16", D3DFMT_L16 },
    { "d16", D3DFMT_D16 },
    { "nv12", MAKEFOURCC('N', 'V', '1', '2') },
    { "yv12", MAKEFOURCC('Y', 'V', '1', '2') },
    { "i420", MAKEFOURCC('I', '4', '2', '0') },
    { "iyuv", MAKEFOURCC('I', 'Y', 'U', 'V') },
    { "nv11", MAKEFOURCC('N', 'V', '1', '1') },
    { "nv21", MAKEFOURCC('N', 'V', '2', '1') },
    { "imc1", MAKEFOURCC('I', 'M', 'C', '1') },
    { "imc2", MAKEFOURCC('I', 'M', 'C', '2') },
    { "imc3", MAKEFOURCC('I', 'M', 'C', '3') },
    { "imc4", MAKEFOURCC('I', 'M', 'C', '4') },
    { "yuy2", MAKEFOURCC('Y', 'U', 'Y', '2') },
    { "uyvy", MAKEFOURCC('U', 'Y', 'V', 'Y') },
    { "yvyu", MAKEFOURCC('Y', 'V', 'Y', 'U') },
    { "ayuv", MAKEFOURCC('A', 'Y', 'U', 'V') },
    { "p010", MAKEFOURCC('P', '0', '1', '0') },
    { "p016", MAKEFOURCC('P', '0', '1', '6') },
    { "p210", MAKEFOURCC('P', '2', '1', '0') },
    { "p216", MAKEFOURCC('P', '2', '1', '6') },
    { "y210", MAKEFOURCC('Y', '2', '1', '0') },
    { "y216", MAKEFOURCC('Y', '2', '1', '6') },
    { "y410", MAKEFOURCC('Y', '4', '1', '0') },
    { "y416", MAKEFOURCC('Y', '4', '1', '6') },
    { "v210", MAKEFOURCC('v', '2', '1', '0') },
    { "v410", MAKEFOURCC('v', '4', '1', '0') },
    { "y41p", MAKEFOURCC('Y', '4', '1', 'P') },
    { "y41t", MAKEFOURCC('Y', '4', '1', 'T') },
    { "y42t", MAKEFOURCC('Y', '4', '2', 'T') },
    { "yvu9", MAKEFOURCC('Y', 'V', 'U', '9') },
    { "nv24", MAKEFOURCC('N', 'V', '2', '4') },
    { "y42b", MAKEFOURCC('Y', '4', '2', 'B') },
    { "i422", MAKEFOURCC('I', '4', '2', '2') },
    { "i444", MAKEFOURCC('I', '4', '4', '4') },
    { "yv16", MAKEFOURCC('Y', 'V', '1', '6') },
    { "y8", MAKEFOURCC('Y', '8', ' ', ' ') },
    { "y800", MAKEFOURCC('Y', '8', '0', '0') },
    { "h264", MAKEFOURCC('H', '2', '6', '4') },
    { "mjpg", MAKEFOURCC('M', 'J', 'P', 'G') },
    { "zero", 0 },
};

/* Pitch, lengths and layout of a 2D buffer of one format and size */
static
VOID
PcReport2D(
    _In_z_ PCSTR Key,
    _In_ DWORD FourCC,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ BOOL BottomUp,
    _In_ BOOLEAN Detail)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    ComPtr<IMF2DBuffer2> Buffer2D2;
    BYTE* Scanline0 = nullptr;
    BYTE* Start = nullptr;
    BYTE* Linear = nullptr;
    DWORD Contiguous = 0xDEAD;
    DWORD Max = 0xDEAD;
    DWORD Current = 0xDEAD;
    DWORD Length = 0xDEAD;
    LONG Pitch = 0;
    BOOL IsContiguous = 7;
    char Name[128];
    HRESULT hr;

    hr = MFCreate2DMediaBuffer(Width, Height, FourCC, BottomUp, &Buffer);
    if (FAILED(hr))
    {
        PcReport(Key, "0x%08lX", hr);
        return;
    }
    Buffer.As(&Buffer2D);
    Buffer.As(&Buffer2D2);
    Buffer->GetMaxLength(&Max);
    Buffer->GetCurrentLength(&Current);
    Buffer2D->GetContiguousLength(&Contiguous);
    Buffer2D->IsContiguousFormat(&IsContiguous);
    hr = Buffer2D2->Lock2DSize(MF2DBuffer_LockFlags_ReadWrite, &Scanline0, &Pitch, &Start, &Length);
    PcReport(Key, "max %lu current %lu contiguous %lu iscontiguous %d lock2dsize 0x%08lX pitch %ld start_offset %lld "
             "length %lu", Max, Current, Contiguous, IsContiguous, hr, Pitch,
             static_cast<LONGLONG>(Scanline0 - Start), Length);
    if (SUCCEEDED(hr))
        Buffer2D->Unlock2D();
    if (!Detail)
        return;

    PcReportInterfaces(Key, Buffer.Get());
    PcReportThreading(Key, Buffer.Get());

    hr = Buffer->Lock(&Linear, &Max, &Current);
    sprintf_s(Name, "%s.lock", Key);
    PcReport(Name, "0x%08lX max %lu current %lu same_as_start %d", hr, Max, Current, Linear == Start);
    if (SUCCEEDED(hr))
    {
        sprintf_s(Name, "%s.lock2d_while_locked", Key);
        PcReport(Name, "0x%08lX", Buffer2D->Lock2D(&Scanline0, &Pitch));
        sprintf_s(Name, "%s.getscanline_while_locked", Key);
        PcReport(Name, "0x%08lX", Buffer2D->GetScanline0AndPitch(&Scanline0, &Pitch));
        Buffer->Unlock();
    }
    Buffer->GetCurrentLength(&Current);
    sprintf_s(Name, "%s.current_after_lock", Key);
    PcReport(Name, "%lu", Current);

    sprintf_s(Name, "%s.getscanline_unlocked", Key);
    PcReport(Name, "0x%08lX", Buffer2D->GetScanline0AndPitch(&Scanline0, &Pitch));
    sprintf_s(Name, "%s.unlock2d_unlocked", Key);
    PcReport(Name, "0x%08lX", Buffer2D->Unlock2D());
    hr = Buffer2D->Lock2D(&Scanline0, &Pitch);
    sprintf_s(Name, "%s.lock2d", Key);
    PcReport(Name, "0x%08lX pitch %ld", hr, Pitch);
    if (SUCCEEDED(hr))
    {
        BYTE* Second = nullptr;
        LONG SecondPitch = 0;

        sprintf_s(Name, "%s.lock_while_2d", Key);
        hr = Buffer->Lock(&Linear, &Max, &Current);
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr))
            Buffer->Unlock();
        sprintf_s(Name, "%s.lock2d_again", Key);
        hr = Buffer2D->Lock2D(&Second, &SecondPitch);
        PcReport(Name, "0x%08lX same %d", hr, Second == Scanline0);
        if (SUCCEEDED(hr))
            Buffer2D->Unlock2D();
        sprintf_s(Name, "%s.getscanline_locked", Key);
        hr = Buffer2D->GetScanline0AndPitch(&Second, &SecondPitch);
        PcReport(Name, "0x%08lX same %d pitch %ld", hr, Second == Scanline0, SecondPitch);
        sprintf_s(Name, "%s.lock2dsize_while_2d", Key);
        hr = Buffer2D2->Lock2DSize(MF2DBuffer_LockFlags_Read, &Second, &SecondPitch, &Start, &Length);
        PcReport(Name, "0x%08lX", hr);
        if (SUCCEEDED(hr))
            Buffer2D->Unlock2D();
        Buffer2D->Unlock2D();
    }
    sprintf_s(Name, "%s.lock2dsize_bad_flags", Key);
    hr = Buffer2D2->Lock2DSize(static_cast<MF2DBuffer_LockFlags>(0), &Scanline0, &Pitch, &Start, &Length);
    PcReport(Name, "0x%08lX", hr);
    if (SUCCEEDED(hr))
        Buffer2D->Unlock2D();
    sprintf_s(Name, "%s.lock2dsize_flags_8", Key);
    hr = Buffer2D2->Lock2DSize(static_cast<MF2DBuffer_LockFlags>(8), &Scanline0, &Pitch, &Start, &Length);
    PcReport(Name, "0x%08lX", hr);
    if (SUCCEEDED(hr))
        Buffer2D->Unlock2D();
    Buffer->GetMaxLength(&Max);
    sprintf_s(Name, "%s.set_current", Key);
    PcReport(Name, "1 0x%08lX max 0x%08lX max+1 0x%08lX", Buffer->SetCurrentLength(1), Buffer->SetCurrentLength(Max),
             Buffer->SetCurrentLength(Max + 1));
    PcReportLengths(Name, Buffer.Get());
    Buffer->SetCurrentLength(7);
    hr = Buffer2D->Lock2D(&Scanline0, &Pitch);
    if (SUCCEEDED(hr))
        Buffer2D->Unlock2D();
    sprintf_s(Name, "%s.after_lock2d", Key);
    PcReportLengths(Name, Buffer.Get());
    hr = Buffer->Lock(&Linear, &Max, &Current);
    sprintf_s(Name, "%s.lock_after_7", Key);
    PcReport(Name, "0x%08lX max %lu current %lu", hr, Max, Current);
    if (SUCCEEDED(hr))
        Buffer->Unlock();
    PcReportLengths(Name, Buffer.Get());
    Buffer->SetCurrentLength(0);
    hr = Buffer->Lock(&Linear, &Max, &Current);
    sprintf_s(Name, "%s.lock_after_0", Key);
    PcReport(Name, "0x%08lX max %lu current %lu", hr, Max, Current);
    if (SUCCEEDED(hr))
    {
        BYTE* Inner = nullptr;
        DWORD InnerMax = 0;

        sprintf_s(Name, "%s.lock_nested", Key);
        hr = Buffer->Lock(&Inner, &InnerMax, nullptr);
        PcReport(Name, "0x%08lX same %d", hr, Inner == Linear);
        if (SUCCEEDED(hr))
            Buffer->Unlock();
        Buffer->Unlock();
    }
    sprintf_s(Name, "%s.after_lock_0", Key);
    PcReportLengths(Name, Buffer.Get());
    Buffer->SetCurrentLength(0);
    hr = Buffer2D->Lock2D(&Scanline0, &Pitch);
    if (SUCCEEDED(hr))
        Buffer2D->Unlock2D();
    sprintf_s(Name, "%s.lock2d_after_0", Key);
    PcReportLengths(Name, Buffer.Get());
    sprintf_s(Name, "%s.unlock_extra", Key);
    PcReport(Name, "0x%08lX", Buffer->Unlock());
}

/* Writes a pattern through Lock2D, reads it back through Lock and the contiguous copies */
static
VOID
PcRoundTrip2D(
    _In_z_ PCSTR Key,
    _In_ DWORD FourCC,
    _In_ DWORD Width,
    _In_ DWORD Height,
    _In_ BOOL BottomUp)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    std::vector<BYTE> Copy;
    BYTE* Scanline0;
    BYTE* Linear;
    DWORD Contiguous = 0;
    DWORD Max;
    DWORD Current;
    LONG Pitch;
    DWORD Index;
    DWORD Sum;
    char Name[128];
    HRESULT hr;

    if (FAILED(MFCreate2DMediaBuffer(Width, Height, FourCC, BottomUp, &Buffer)) || FAILED(Buffer.As(&Buffer2D)))
        return;
    Buffer2D->GetContiguousLength(&Contiguous);

    /* Fill the whole pitch so the contiguous form shows which bytes it keeps */
    hr = Buffer2D->Lock2D(&Scanline0, &Pitch);
    if (FAILED(hr))
        return;
    Buffer->GetMaxLength(&Max);
    {
        BYTE* Base = Pitch < 0 ? Scanline0 + static_cast<LONGLONG>(Pitch) * (Max / -Pitch - 1) : Scanline0;

        for (Index = 0; Index < Max; Index++)
            Base[Index] = static_cast<BYTE>(Index * 7 + Index / 251);
    }
    Buffer2D->Unlock2D();

    /* IMC1 and IMC3 leave gaps in the contiguous copy that Windows does not clear */
    hr = Buffer->Lock(&Linear, &Max, &Current);
    if (SUCCEEDED(hr) && FourCC != MAKEFOURCC('I', 'M', 'C', '1') && FourCC != MAKEFOURCC('I', 'M', 'C', '3'))
    {
        Sum = 0;
        for (Index = 0; Index < Current; Index++)
            Sum = Sum * 31 + Linear[Index];
        sprintf_s(Name, "%s.linear", Key);
        PcReport(Name, "current %lu sum %08lX head %s", Current, Sum,
                 PcHex(Linear, Current < 16 ? Current : 16).c_str());
    }
    if (SUCCEEDED(hr))
        Buffer->Unlock();

    Copy.assign(Contiguous + 8, 0xCD);
    hr = Buffer2D->ContiguousCopyTo(Copy.data(), Contiguous);
    Sum = 0;
    for (Index = 0; Index < Contiguous; Index++)
        Sum = Sum * 31 + Copy[Index];
    sprintf_s(Name, "%s.copyto", Key);
    PcReport(Name, "0x%08lX sum %08lX", hr, Sum);
    sprintf_s(Name, "%s.copyto_small", Key);
    PcReport(Name, "0x%08lX", Buffer2D->ContiguousCopyTo(Copy.data(), Contiguous - 1));
    sprintf_s(Name, "%s.copyto_big", Key);
    PcReport(Name, "0x%08lX", Buffer2D->ContiguousCopyTo(Copy.data(), Contiguous + 8));

    for (Index = 0; Index < Contiguous; Index++)
        Copy[Index] = static_cast<BYTE>(Index ^ 0x5A);
    hr = Buffer2D->ContiguousCopyFrom(Copy.data(), Contiguous);
    sprintf_s(Name, "%s.copyfrom", Key);
    PcReport(Name, "0x%08lX", hr);
    sprintf_s(Name, "%s.copyfrom_small", Key);
    PcReport(Name, "0x%08lX", Buffer2D->ContiguousCopyFrom(Copy.data(), Contiguous - 1));
    if (SUCCEEDED(Buffer2D->Lock2D(&Scanline0, &Pitch)))
    {
        LONG AbsPitch = Pitch < 0 ? -Pitch : Pitch;

        sprintf_s(Name, "%s.after_copyfrom", Key);
        PcReport(Name, "row0 %s row1 %s", PcHex(Scanline0, AbsPitch < 12 ? AbsPitch : 12).c_str(),
                 PcHex(Scanline0 + Pitch, AbsPitch < 12 ? AbsPitch : 12).c_str());
        Buffer2D->Unlock2D();
    }
    Buffer->GetCurrentLength(&Current);
    sprintf_s(Name, "%s.current_after_copyfrom", Key);
    PcReport(Name, "%lu", Current);
}

static
VOID
PcBuffers2D(VOID)
{
    static const struct
    {
        DWORD Width;
        DWORD Height;
    } Sizes[] = { { 64, 32 }, { 33, 17 }, { 1, 1 }, { 640, 480 }, { 0, 0 }, { 0, 16 }, { 16, 0 } };
    char Name[128];

    for (const PcFormat& Format : PcFormats)
    {
        for (const auto& Size : Sizes)
        {
            sprintf_s(Name, "2d.%s.%lux%lu", Format.Name, Size.Width, Size.Height);
            PcReport2D(Name, Format.FourCC, Size.Width, Size.Height, FALSE, FALSE);
        }
        sprintf_s(Name, "2d.%s.33x17.bottomup", Format.Name);
        PcReport2D(Name, Format.FourCC, 33, 17, TRUE, FALSE);
    }

    PcReport2D("2d.rgb32.detail", D3DFMT_X8R8G8B8, 33, 17, FALSE, TRUE);
    PcReport2D("2d.rgb32.detail_bottomup", D3DFMT_X8R8G8B8, 33, 17, TRUE, TRUE);
    PcReport2D("2d.nv12.detail", MAKEFOURCC('N', 'V', '1', '2'), 33, 17, FALSE, TRUE);
    PcReport2D("2d.yuy2.detail", MAKEFOURCC('Y', 'U', 'Y', '2'), 64, 16, FALSE, TRUE);
    PcReport2D("2d.rgb24.detail_bottomup", D3DFMT_R8G8B8, 64, 16, TRUE, TRUE);
    PcReport2D("2d.rgb32.detail_exact", D3DFMT_X8R8G8B8, 64, 8, FALSE, TRUE);
    PcReport2D("2d.nv12.detail_exact", MAKEFOURCC('N', 'V', '1', '2'), 128, 8, FALSE, TRUE);

    PcRoundTrip2D("rt.rgb32", D3DFMT_X8R8G8B8, 33, 5, FALSE);
    PcRoundTrip2D("rt.rgb32.bottomup", D3DFMT_X8R8G8B8, 33, 5, TRUE);
    PcRoundTrip2D("rt.rgb24.bottomup", D3DFMT_R8G8B8, 7, 3, TRUE);
    PcRoundTrip2D("rt.nv12", MAKEFOURCC('N', 'V', '1', '2'), 33, 6, FALSE);
    PcRoundTrip2D("rt.nv12.bottomup", MAKEFOURCC('N', 'V', '1', '2'), 33, 6, TRUE);
    PcRoundTrip2D("rt.yv12", MAKEFOURCC('Y', 'V', '1', '2'), 34, 6, FALSE);
    PcRoundTrip2D("rt.i420", MAKEFOURCC('I', '4', '2', '0'), 33, 7, FALSE);
    PcRoundTrip2D("rt.yuy2", MAKEFOURCC('Y', 'U', 'Y', '2'), 33, 5, FALSE);
    PcRoundTrip2D("rt.p010", MAKEFOURCC('P', '0', '1', '0'), 33, 6, FALSE);
    PcRoundTrip2D("rt.imc1", MAKEFOURCC('I', 'M', 'C', '1'), 33, 6, FALSE);
    PcRoundTrip2D("rt.imc2", MAKEFOURCC('I', 'M', 'C', '2'), 33, 6, FALSE);
    PcRoundTrip2D("rt.nv11", MAKEFOURCC('N', 'V', '1', '1'), 33, 6, FALSE);
    PcRoundTrip2D("rt.ayuv", MAKEFOURCC('A', 'Y', 'U', 'V'), 9, 3, FALSE);
    PcRoundTrip2D("rt.rgb8", D3DFMT_P8, 9, 3, FALSE);
}

/* Counts the tracked sample notifications */
class PcTrackedCallback final : public IMFAsyncCallback
{
public:
    LONG RefCount = 1;
    LONG Invoked = 0;
    HANDLE Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HRESULT LastStatus = 0;
    BOOLEAN HadObject = FALSE;
    BOOLEAN HadState = FALSE;
    BOOLEAN ObjectIsSample = FALSE;

    ~PcTrackedCallback()
    {
        CloseHandle(Event);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback))
        {
            *ppvObject = this;
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* pdwFlags,
        _Out_ DWORD* pdwQueue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* pAsyncResult) override
    {
        ComPtr<IUnknown> Object;
        ComPtr<IUnknown> State;
        ComPtr<IMFSample> Sample;

        LastStatus = pAsyncResult->GetStatus();
        HadObject = SUCCEEDED(pAsyncResult->GetObject(&Object)) && Object != nullptr;
        HadState = SUCCEEDED(pAsyncResult->GetState(&State)) && State != nullptr;
        ObjectIsSample = Object != nullptr && SUCCEEDED(Object.As(&Sample));
        InterlockedIncrement(&Invoked);
        SetEvent(Event);
        return S_OK;
    }
};

static
VOID
PcReportSampleBuffers(
    _In_z_ PCSTR Key,
    _In_ IMFSample* Sample)
{
    DWORD Count = 0xDEAD;
    DWORD Total = 0xDEAD;
    HRESULT CountHr;
    HRESULT TotalHr;
    char Name[96];

    CountHr = Sample->GetBufferCount(&Count);
    TotalHr = Sample->GetTotalLength(&Total);
    sprintf_s(Name, "%s.buffers", Key);
    PcReport(Name, "count 0x%08lX %lu total 0x%08lX %lu", CountHr, Count, TotalHr, Total);
}

static
VOID
PcSamples(VOID)
{
    ComPtr<IMFSample> Sample;
    ComPtr<IMFMediaBuffer> First;
    ComPtr<IMFMediaBuffer> Second;
    ComPtr<IMFMediaBuffer> Got;
    ComPtr<IMFMediaBuffer> Target;
    ComPtr<IMFTrackedSample> Tracked;
    LONGLONG Time;
    DWORD Flags;
    BYTE* Data;
    DWORD Max;
    DWORD Current;
    HRESULT hr;

    PcReport("sample.create_null", "0x%08lX", MFCreateSample(nullptr));
    hr = MFCreateSample(&Sample);
    PcReport("sample.create", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportInterfaces("sample", Sample.Get());
    Time = 77;
    hr = Sample->GetSampleTime(&Time);
    PcReport("sample.time_unset", "0x%08lX %lld", hr, Time);
    Time = 77;
    hr = Sample->GetSampleDuration(&Time);
    PcReport("sample.duration_unset", "0x%08lX %lld", hr, Time);
    Flags = 77;
    hr = Sample->GetSampleFlags(&Flags);
    PcReport("sample.flags", "0x%08lX %lu", hr, Flags);
    PcReport("sample.set_flags", "0x%08lX", Sample->SetSampleFlags(0xFFFFFFFF));
    Flags = 77;
    hr = Sample->GetSampleFlags(&Flags);
    PcReport("sample.flags_after", "0x%08lX %lu", hr, Flags);
    PcReport("sample.set_time", "0x%08lX", Sample->SetSampleTime(-5));
    Time = 77;
    hr = Sample->GetSampleTime(&Time);
    PcReport("sample.time", "0x%08lX %lld", hr, Time);
    PcReport("sample.set_duration", "0x%08lX", Sample->SetSampleDuration(-7));
    Time = 77;
    hr = Sample->GetSampleDuration(&Time);
    PcReport("sample.duration", "0x%08lX %lld", hr, Time);
    PcReportAttributes("sample.attributes", Sample.Get());
    PcReportSampleBuffers("sample.empty", Sample.Get());
    PcReport("sample.byindex_empty", "0x%08lX", Sample->GetBufferByIndex(0, &Got));
    PcReport("sample.remove_empty", "0x%08lX", Sample->RemoveBufferByIndex(0));
    PcReport("sample.removeall_empty", "0x%08lX", Sample->RemoveAllBuffers());
    PcReport("sample.contiguous_empty", "0x%08lX", Sample->ConvertToContiguousBuffer(&Got));
    PcReport("sample.add_null", "0x%08lX", Sample->AddBuffer(nullptr));

    MFCreateMemoryBuffer(16, &First);
    MFCreateMemoryBuffer(32, &Second);
    First->Lock(&Data, nullptr, nullptr);
    memset(Data, 0x11, 16);
    First->Unlock();
    First->SetCurrentLength(10);
    Second->Lock(&Data, nullptr, nullptr);
    memset(Data, 0x22, 32);
    Second->Unlock();
    Second->SetCurrentLength(20);

    PcReport("sample.add1", "0x%08lX", Sample->AddBuffer(First.Get()));
    PcReportSampleBuffers("sample.one", Sample.Get());
    hr = Sample->ConvertToContiguousBuffer(&Got);
    PcReport("sample.contiguous_one", "0x%08lX same %d", hr, Got.Get() == First.Get());
    Got.Reset();
    PcReport("sample.add_same", "0x%08lX", Sample->AddBuffer(First.Get()));
    PcReportSampleBuffers("sample.same_twice", Sample.Get());
    Sample->RemoveBufferByIndex(1);
    PcReport("sample.add2", "0x%08lX", Sample->AddBuffer(Second.Get()));
    PcReportSampleBuffers("sample.two", Sample.Get());
    hr = Sample->GetBufferByIndex(1, &Got);
    PcReport("sample.byindex1", "0x%08lX same %d", hr, Got.Get() == Second.Get());
    Got.Reset();
    PcReport("sample.byindex2", "0x%08lX", Sample->GetBufferByIndex(2, &Got));

    MFCreateMemoryBuffer(29, &Target);
    PcReport("sample.copyto_small", "0x%08lX", Sample->CopyToBuffer(Target.Get()));
    MFCreateMemoryBuffer(40, &Target);
    Target->SetCurrentLength(3);
    hr = Sample->CopyToBuffer(Target.Get());
    Target->Lock(&Data, &Max, &Current);
    PcReport("sample.copyto", "0x%08lX current %lu %s", hr, Current, PcHex(Data, Current < 40 ? Current : 40).c_str());
    Target->Unlock();

    hr = Sample->ConvertToContiguousBuffer(&Got);
    PcReport("sample.contiguous_two", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Got->Lock(&Data, &Max, &Current);
        PcReport("sample.contiguous_two.buffer", "max %lu current %lu %s", Max, Current, PcHex(Data, Current).c_str());
        Got->Unlock();
        PcReportInterfaces("sample.contiguous_two", Got.Get());
    }
    PcReportSampleBuffers("sample.after_contiguous", Sample.Get());
    Got.Reset();
    Sample->GetBufferByIndex(0, &Got);
    PcReport("sample.after_contiguous_is_new", "%d", Got.Get() != First.Get() && Got.Get() != Second.Get());
    Got.Reset();

    PcReport("sample.remove_out", "0x%08lX", Sample->RemoveBufferByIndex(5));
    PcReport("sample.removeall", "0x%08lX", Sample->RemoveAllBuffers());
    PcReportSampleBuffers("sample.cleared", Sample.Get());

    Sample->AddBuffer(First.Get());
    First->SetCurrentLength(0);
    PcReportSampleBuffers("sample.zero_length", Sample.Get());
    hr = Sample->ConvertToContiguousBuffer(&Got);
    PcReport("sample.contiguous_zero", "0x%08lX same %d", hr, Got.Get() == First.Get());
    Got.Reset();

    hr = Sample->QueryInterface(IID_PPV_ARGS(&Tracked));
    PcReport("sample.tracked_qi", "0x%08lX", hr);
    Tracked.Reset();

    /* Tracked samples report through the allocator callback when the last reference goes */
    hr = MFCreateTrackedSample(&Tracked);
    PcReport("tracked.create", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcTrackedCallback* Callback = new PcTrackedCallback;
        ComPtr<IMFAttributes> State;
        ComPtr<IMFSample> AsSample;
        ULONG Refs;

        PcReportInterfaces("tracked", Tracked.Get());
        Tracked.As(&AsSample);
        Time = 77;
        PcReport("tracked.time_unset", "0x%08lX", AsSample->GetSampleTime(&Time));
        MFCreateAttributes(&State, 0);
        PcReport("tracked.set_allocator", "0x%08lX", Tracked->SetAllocator(Callback, State.Get()));
        PcReport("tracked.set_allocator_again", "0x%08lX", Tracked->SetAllocator(Callback, nullptr));
        PcReport("tracked.set_allocator_null", "0x%08lX", Tracked->SetAllocator(nullptr, nullptr));
        AsSample->AddBuffer(First.Get());
        AsSample.Reset();
        Refs = Tracked.Get()->AddRef();
        Tracked.Get()->Release();
        PcReport("tracked.refs", "%lu", Refs);
        Tracked.Reset();
        WaitForSingleObject(Callback->Event, 2000);
        PcReport("tracked.invoked", "%ld status 0x%08lX object %d state %d is_sample %d", Callback->Invoked,
                 Callback->LastStatus, Callback->HadObject, Callback->HadState, Callback->ObjectIsSample);
        WaitForSingleObject(Callback->Event, 300);
        PcReport("tracked.invoked_later", "%ld", Callback->Invoked);
        Callback->Release();
    }
}

/* A hardware device with video support from the system's Direct3D 11 */
static
HRESULT
PcCreateDevice(
    _In_ UINT Flags,
    _Outptr_ ID3D11Device** Device)
{
    static const D3D_FEATURE_LEVEL Levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };

    return D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, Flags, Levels, _countof(Levels),
                             D3D11_SDK_VERSION, Device, nullptr, nullptr);
}

/* Which interfaces GetVideoService and LockDevice hand out for a handle */
static
VOID
PcReportServices(
    _In_z_ PCSTR Key,
    _In_ IMFDXGIDeviceManager* Manager,
    _In_ HANDLE Device)
{
    static const struct
    {
        const IID* Iid;
        PCSTR Name;
    } Services[] =
    {
        { &__uuidof(ID3D11Device), "d3d11device" },
        { &__uuidof(ID3D11Device1), "d3d11device1" },
        { &__uuidof(ID3D11VideoDevice), "videodevice" },
        { &__uuidof(ID3D11VideoContext), "videocontext" },
        { &__uuidof(ID3D11DeviceContext), "context" },
        { &__uuidof(IDXGIDevice), "dxgidevice" },
        { &__uuidof(ID3D10Multithread), "multithread" },
        { &IID_IUnknown, "unknown" },
        { &IID_IMFDXGIDeviceManager, "manager" },
    };
    char Name[96];

    for (const auto& Each : Services)
    {
        ComPtr<IUnknown> Service;
        HRESULT hr;

        hr = Manager->GetVideoService(Device, *Each.Iid, reinterpret_cast<void**>(Service.GetAddressOf()));
        sprintf_s(Name, "%s.service.%s", Key, Each.Name);
        PcReport(Name, "0x%08lX %d", hr, Service.Get() != nullptr);
    }
}

static
VOID
PcDeviceManager(VOID)
{
    ComPtr<IMFDXGIDeviceManager> Manager;
    ComPtr<IMFDXGIDeviceManager> Locked;
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11Device> Other;
    ComPtr<ID3D11Device> NoVideo;
    ComPtr<ID3D11Device> Got;
    ComPtr<ID3D10Multithread> Multithread;
    ComPtr<IUnknown> Unknown;
    HANDLE First = nullptr;
    HANDLE Second = nullptr;
    HANDLE Third = nullptr;
    UINT Token = 0;
    UINT LockedToken = 0;
    MF_DXGI_DEVICE_MANAGER_MODE Mode;
    HRESULT hr;

    Manager.Reset();
    PcReport("manager.create_null", "0x%08lX", MFCreateDXGIDeviceManager(&Token, nullptr));
    hr = MFCreateDXGIDeviceManager(&Token, &Manager);
    PcReport("manager.create", "0x%08lX token_nonzero %d", hr, Token != 0);
    if (FAILED(hr))
        return;
    PcReportInterfaces("manager", Manager.Get());
    PcReportThreading("manager", Manager.Get());
    Mode = static_cast<MF_DXGI_DEVICE_MANAGER_MODE>(77);
    hr = MFGetDXGIDeviceManageMode(Manager.Get(), &Mode);
    PcReport("manager.mode_empty", "0x%08lX %d", hr, Mode);

    hr = Manager->OpenDeviceHandle(&First);
    PcReport("manager.open_empty", "0x%08lX %d", hr, First != nullptr);
    if (SUCCEEDED(hr))
        Manager->CloseDeviceHandle(First);
    First = nullptr;
    PcReport("manager.test_bogus", "0x%08lX", Manager->TestDevice(reinterpret_cast<HANDLE>(0x1234)));
    PcReport("manager.close_bogus", "0x%08lX", Manager->CloseDeviceHandle(reinterpret_cast<HANDLE>(0x1234)));

    if (FAILED(PcCreateDevice(D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &Device)) ||
        FAILED(PcCreateDevice(D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &Other)) || FAILED(PcCreateDevice(0, &NoVideo)))
    {
        PcReport("manager.device", "none");
        return;
    }

    PcReport("manager.reset_null", "0x%08lX", Manager->ResetDevice(nullptr, Token));
    PcReport("manager.reset_bad_token", "0x%08lX", Manager->ResetDevice(Device.Get(), Token + 1));
    hr = Manager->ResetDevice(NoVideo.Get(), Token);
    PcReport("manager.reset_no_video", "0x%08lX", hr);
    Manager->QueryInterface(IID_PPV_ARGS(&Unknown));
    PcReport("manager.reset_context", "0x%08lX", Manager->ResetDevice(Unknown.Get(), Token));
    Unknown.Reset();
    hr = Manager->ResetDevice(Device.Get(), Token);
    PcReport("manager.reset", "0x%08lX", hr);
    Device.As(&Multithread);
    PcReport("manager.multithread_protected", "%d",
             Multithread != nullptr ? Multithread->GetMultithreadProtected() : -1);
    Mode = static_cast<MF_DXGI_DEVICE_MANAGER_MODE>(77);
    hr = MFGetDXGIDeviceManageMode(Manager.Get(), &Mode);
    PcReport("manager.mode", "0x%08lX %d", hr, Mode);

    hr = Manager->OpenDeviceHandle(&First);
    PcReport("manager.open", "0x%08lX %d", hr, First != nullptr);
    hr = Manager->OpenDeviceHandle(&Second);
    PcReport("manager.open2", "0x%08lX differs %d", hr, Second != First);
    PcReport("manager.test", "0x%08lX", Manager->TestDevice(First));
    PcReportServices("manager", Manager.Get(), First);
    PcReport("manager.service_bogus", "0x%08lX", Manager->GetVideoService(reinterpret_cast<HANDLE>(0x1234),
                                                                         IID_PPV_ARGS(&Got)));

    hr = Manager->LockDevice(First, IID_PPV_ARGS(&Got), FALSE);
    PcReport("manager.lock", "0x%08lX same %d", hr, Got.Get() == Device.Get());
    Got.Reset();
    hr = Manager->LockDevice(First, IID_PPV_ARGS(&Got), FALSE);
    PcReport("manager.lock_again", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        Manager->UnlockDevice(First, FALSE);
    Got.Reset();
    hr = Manager->LockDevice(Second, IID_PPV_ARGS(&Got), FALSE);
    PcReport("manager.lock_other_handle", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        Manager->UnlockDevice(Second, FALSE);
    Got.Reset();
    PcReport("manager.service_while_locked", "0x%08lX", Manager->GetVideoService(Second, IID_PPV_ARGS(&Got)));
    Got.Reset();
    PcReport("manager.unlock_other", "0x%08lX", Manager->UnlockDevice(Second, FALSE));
    PcReport("manager.unlock", "0x%08lX", Manager->UnlockDevice(First, FALSE));
    PcReport("manager.unlock_again", "0x%08lX", Manager->UnlockDevice(First, FALSE));
    hr = Manager->LockDevice(Second, __uuidof(ID3D11VideoDevice), &Unknown, TRUE);
    PcReport("manager.lock_video", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        Manager->UnlockDevice(Second, TRUE);
    Unknown.Reset();
    hr = Manager->LockDevice(Second, IID_IMFDXGIDeviceManager, &Unknown, TRUE);
    PcReport("manager.lock_bad_iid", "0x%08lX", hr);
    PcReport("manager.unlock_after_bad_iid", "0x%08lX", Manager->UnlockDevice(Second, TRUE));
    Unknown.Reset();
    PcReport("manager.lock_bogus", "0x%08lX", Manager->LockDevice(reinterpret_cast<HANDLE>(0x1234),
                                                                  IID_PPV_ARGS(&Got), FALSE));

    /* A new device makes the old handles stale */
    hr = Manager->LockDevice(First, IID_PPV_ARGS(&Got), FALSE);
    Got.Reset();
    PcReport("manager.reset_while_locked", "0x%08lX", Manager->ResetDevice(Other.Get(), Token));
    if (SUCCEEDED(hr))
        PcReport("manager.unlock_after_reset", "0x%08lX", Manager->UnlockDevice(First, FALSE));
    PcReport("manager.reset_same", "0x%08lX", Manager->ResetDevice(Other.Get(), Token));
    PcReport("manager.test_stale", "0x%08lX", Manager->TestDevice(First));
    PcReport("manager.lock_stale", "0x%08lX", Manager->LockDevice(First, IID_PPV_ARGS(&Got), FALSE));
    Got.Reset();
    PcReport("manager.service_stale", "0x%08lX", Manager->GetVideoService(First, IID_PPV_ARGS(&Got)));
    Got.Reset();
    PcReport("manager.close_stale", "0x%08lX", Manager->CloseDeviceHandle(First));
    PcReport("manager.close_twice", "0x%08lX", Manager->CloseDeviceHandle(First));
    hr = Manager->OpenDeviceHandle(&Third);
    PcReport("manager.open_new", "0x%08lX", hr);
    hr = Manager->LockDevice(Third, IID_PPV_ARGS(&Got), FALSE);
    PcReport("manager.lock_new", "0x%08lX same %d", hr, Got.Get() == Other.Get());
    Got.Reset();
    if (SUCCEEDED(hr))
        Manager->UnlockDevice(Third, FALSE);
    hr = Manager->ResetDevice(Other.Get(), Token);
    PcReport("manager.reset_same_again", "0x%08lX test_after 0x%08lX", hr, Manager->TestDevice(Third));

    /* Another thread holding the lock makes this one wait or fail */
    {
        struct PcLockHolder
        {
            IMFDXGIDeviceManager* Manager;
            HANDLE Handle;
            HANDLE Locked;
            HRESULT Result;
        } Holder = { Manager.Get(), nullptr, CreateEventW(nullptr, TRUE, FALSE, nullptr), E_FAIL };
        HANDLE Thread;

        Manager->OpenDeviceHandle(&Holder.Handle);
        Manager->OpenDeviceHandle(&First);
        Thread = CreateThread(nullptr, 0, [](LPVOID Context) -> DWORD
        {
            PcLockHolder* Self = static_cast<PcLockHolder*>(Context);
            ComPtr<ID3D11Device> Held;

            Self->Result = Self->Manager->LockDevice(Self->Handle, IID_PPV_ARGS(&Held), TRUE);
            SetEvent(Self->Locked);
            Sleep(200);
            if (SUCCEEDED(Self->Result))
                Self->Manager->UnlockDevice(Self->Handle, FALSE);
            return 0;
        }, &Holder, 0, nullptr);
        hr = WaitForSingleObject(Holder.Locked, 5000);
        PcReport("manager.thread_lock", "wait %lu 0x%08lX", hr, Holder.Result);
        hr = Manager->LockDevice(First, IID_PPV_ARGS(&Got), FALSE);
        PcReport("manager.lock_held_elsewhere", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            Manager->UnlockDevice(First, FALSE);
        Got.Reset();
        hr = Manager->LockDevice(First, IID_PPV_ARGS(&Got), TRUE);
        PcReport("manager.lock_blocking", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            Manager->UnlockDevice(First, FALSE);
        Got.Reset();
        WaitForSingleObject(Thread, 5000);
        CloseHandle(Thread);
        CloseHandle(Holder.Locked);
        Manager->CloseDeviceHandle(Holder.Handle);
        Manager->CloseDeviceHandle(First);
    }
    Manager->CloseDeviceHandle(Second);
    Manager->CloseDeviceHandle(Third);

    /* A Direct3D 12 device switches the mode */
    {
        PFN_D3D12_CREATE_DEVICE Create12;
        ComPtr<IUnknown> Device12;
        ComPtr<IUnknown> Service;
        HANDLE Handle = nullptr;

        Create12 = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(LoadLibraryW(L"d3d12.dll"),
                                                                           "D3D12CreateDevice"));
        if (Create12 != nullptr && SUCCEEDED(Create12(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&Device12))))
        {
            PcReport("manager.reset12", "0x%08lX", Manager->ResetDevice(Device12.Get(), Token));
            Mode = static_cast<MF_DXGI_DEVICE_MANAGER_MODE>(77);
            hr = MFGetDXGIDeviceManageMode(Manager.Get(), &Mode);
            PcReport("manager.mode12", "0x%08lX %d", hr, Mode);
            Manager->OpenDeviceHandle(&Handle);
            hr = Manager->GetVideoService(Handle, __uuidof(ID3D12Device),
                                          reinterpret_cast<void**>(Service.GetAddressOf()));
            PcReport("manager.service12", "0x%08lX %d", hr, Service.Get() != nullptr);
            Service.Reset();
            hr = Manager->GetVideoService(Handle, __uuidof(ID3D11Device),
                                          reinterpret_cast<void**>(Service.GetAddressOf()));
            PcReport("manager.service12_as11", "0x%08lX", hr);
            Manager->CloseDeviceHandle(Handle);
        }
    }
    PcReport("manager.mode_null", "0x%08lX", MFGetDXGIDeviceManageMode(nullptr, &Mode));
    PcReport("manager.mode_not_manager", "0x%08lX", MFGetDXGIDeviceManageMode(Device.Get(), &Mode));

    /* The process wide manager */
    hr = MFLockDXGIDeviceManager(&LockedToken, &Locked);
    PcReport("manager.process_lock", "0x%08lX %d", hr, Locked != nullptr);
    if (SUCCEEDED(hr))
    {
        HANDLE Handle = nullptr;
        ComPtr<IMFDXGIDeviceManager> Again;

        hr = Locked->OpenDeviceHandle(&Handle);
        PcReport("manager.process_open", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            Locked->CloseDeviceHandle(Handle);
        hr = MFLockDXGIDeviceManager(nullptr, &Again);
        PcReport("manager.process_lock_again", "0x%08lX same %d", hr, Again.Get() == Locked.Get());
        Again.Reset();
        if (SUCCEEDED(hr))
            MFUnlockDXGIDeviceManager();
        Locked.Reset();
        PcReport("manager.process_unlock", "0x%08lX", MFUnlockDXGIDeviceManager());
    }
    PcReport("manager.process_unlock_extra", "0x%08lX", MFUnlockDXGIDeviceManager());
}

static
HRESULT
PcCreateTexture(
    _In_ ID3D11Device* Device,
    _In_ DXGI_FORMAT Format,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT ArraySize,
    _In_ D3D11_USAGE Usage,
    _In_ UINT Bind,
    _In_ UINT CpuAccess,
    _Outptr_ ID3D11Texture2D** Texture)
{
    D3D11_TEXTURE2D_DESC Desc = {};

    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = ArraySize;
    Desc.Format = Format;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = Usage;
    Desc.BindFlags = Bind;
    Desc.CPUAccessFlags = CpuAccess;
    return Device->CreateTexture2D(&Desc, nullptr, Texture);
}

/* Lengths, pitch and the DXGI view of one surface buffer */
static
VOID
PcReportSurfaceBuffer(
    _In_z_ PCSTR Key,
    _In_ IMFMediaBuffer* Buffer)
{
    ComPtr<IMF2DBuffer2> Buffer2D;
    ComPtr<IMFDXGIBuffer> Dxgi;
    ComPtr<ID3D11Texture2D> Resource;
    ComPtr<IUnknown> Unknown;
    BYTE* Scanline0 = nullptr;
    BYTE* Start = nullptr;
    DWORD Length = 0;
    DWORD Contiguous = 0;
    LONG Pitch = 0;
    BOOL IsContiguous = 7;
    UINT Index = 77;
    char Name[128];
    HRESULT hr;

    PcReportInterfaces(Key, Buffer);
    PcReportThreading(Key, Buffer);
    PcReportLengths(Key, Buffer);
    Buffer->QueryInterface(IID_PPV_ARGS(&Buffer2D));
    Buffer->QueryInterface(IID_PPV_ARGS(&Dxgi));
    if (Buffer2D != nullptr)
    {
        hr = Buffer2D->GetContiguousLength(&Contiguous);
        Buffer2D->IsContiguousFormat(&IsContiguous);
        sprintf_s(Name, "%s.contiguous", Key);
        PcReport(Name, "0x%08lX %lu iscontiguous %d", hr, Contiguous, IsContiguous);
        hr = Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &Start, &Length);
        sprintf_s(Name, "%s.lock2dsize_read", Key);
        PcReport(Name, "0x%08lX pitch %ld offset %lld length %lu", hr, Pitch, static_cast<LONGLONG>(Scanline0 - Start),
                 Length);
        if (SUCCEEDED(hr))
        {
            sprintf_s(Name, "%s.lock2dsize_write_while_read", Key);
            hr = Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_Write, &Scanline0, &Pitch, &Start, &Length);
            PcReport(Name, "0x%08lX", hr);
            if (SUCCEEDED(hr))
                Buffer2D->Unlock2D();
            Buffer2D->Unlock2D();
        }
    }
    if (Dxgi != nullptr)
    {
        hr = Dxgi->GetResource(IID_PPV_ARGS(&Resource));
        sprintf_s(Name, "%s.resource", Key);
        PcReport(Name, "0x%08lX", hr);
        hr = Dxgi->GetSubresourceIndex(&Index);
        sprintf_s(Name, "%s.subresource", Key);
        PcReport(Name, "0x%08lX %u", hr, Index);
        hr = Dxgi->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&Unknown));
        sprintf_s(Name, "%s.getunknown_missing", Key);
        PcReport(Name, "0x%08lX", hr);
        hr = Dxgi->SetUnknown(MFSampleExtension_Token, Buffer);
        sprintf_s(Name, "%s.setunknown", Key);
        PcReport(Name, "0x%08lX", hr);
        hr = Dxgi->SetUnknown(MFSampleExtension_Token, Buffer);
        sprintf_s(Name, "%s.setunknown_again", Key);
        PcReport(Name, "0x%08lX", hr);
        hr = Dxgi->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&Unknown));
        sprintf_s(Name, "%s.getunknown", Key);
        PcReport(Name, "0x%08lX", hr);
        Unknown.Reset();
        hr = Dxgi->SetUnknown(MFSampleExtension_Token, nullptr);
        sprintf_s(Name, "%s.setunknown_null", Key);
        PcReport(Name, "0x%08lX", hr);
        hr = Dxgi->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&Unknown));
        sprintf_s(Name, "%s.getunknown_cleared", Key);
        PcReport(Name, "0x%08lX", hr);
        Unknown.Reset();
        hr = Dxgi->GetResource(IID_PPV_ARGS(&Unknown));
        sprintf_s(Name, "%s.resource_unknown", Key);
        PcReport(Name, "0x%08lX", hr);
    }
    Unknown.Reset();
    {
        ComPtr<IMFGetService> Service;

        hr = Buffer->QueryInterface(IID_PPV_ARGS(&Service));
        if (SUCCEEDED(hr))
            hr = Service->GetService(MR_BUFFER_SERVICE, __uuidof(ID3D11Texture2D), &Unknown);
        sprintf_s(Name, "%s.service", Key);
        PcReport(Name, "0x%08lX", hr);
        Unknown.Reset();
        if (Service != nullptr)
        {
            hr = Service->GetService(MR_BUFFER_SERVICE, IID_IUnknown, &Unknown);
            sprintf_s(Name, "%s.service_unknown", Key);
            PcReport(Name, "0x%08lX", hr);
        }
    }
}

/* Fills the subresource through Lock2D, then reads it back through Direct3D and through Lock */
static
VOID
PcSurfaceRoundTrip(
    _In_z_ PCSTR Key,
    _In_ ID3D11Device* Device,
    _In_ ID3D11Texture2D* Texture,
    _In_ UINT Subresource,
    _In_ BOOL BottomUp)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    ComPtr<ID3D11Texture2D> Staging;
    ComPtr<ID3D11DeviceContext> Context;
    D3D11_TEXTURE2D_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    BYTE* Scanline0;
    BYTE* Linear;
    DWORD Max;
    DWORD Current;
    LONG Pitch;
    UINT Row;
    UINT Rows;
    UINT RowBytes;
    DWORD Sum;
    DWORD Index;
    char Name[128];
    HRESULT hr;

    hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Texture, Subresource, BottomUp, &Buffer);
    sprintf_s(Name, "%s.create", Key);
    PcReport(Name, "0x%08lX", hr);
    if (FAILED(hr))
        return;
    Buffer.As(&Buffer2D);
    Texture->GetDesc(&Desc);
    Rows = Desc.Format == DXGI_FORMAT_NV12 ? Desc.Height * 3 / 2 : Desc.Height;
    RowBytes = Desc.Format == DXGI_FORMAT_NV12 ? Desc.Width : Desc.Width * 4;

    hr = Buffer2D->Lock2D(&Scanline0, &Pitch);
    sprintf_s(Name, "%s.lock2d", Key);
    PcReport(Name, "0x%08lX pitch_sign %d", hr, Pitch < 0 ? -1 : 1);
    if (FAILED(hr))
        return;
    for (Row = 0; Row < Rows; Row++)
    {
        for (Index = 0; Index < RowBytes; Index++)
            Scanline0[static_cast<LONGLONG>(Pitch) * Row + Index] =
                static_cast<BYTE>(Row * 13 + Index * 3 + Subresource);
    }
    Buffer2D->Unlock2D();

    /* What Direct3D sees in the subresource, row by row from the top */
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    Desc.ArraySize = 1;
    Device->GetImmediateContext(&Context);
    if (SUCCEEDED(Device->CreateTexture2D(&Desc, nullptr, &Staging)))
    {
        Context->CopySubresourceRegion(Staging.Get(), 0, 0, 0, 0, Texture, Subresource, nullptr);
        if (SUCCEEDED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
        {
            Sum = 0;
            for (Row = 0; Row < Rows; Row++)
            {
                for (Index = 0; Index < RowBytes; Index++)
                    Sum = Sum * 31 + static_cast<BYTE*>(Mapped.pData)[Mapped.RowPitch * Row + Index];
            }
            sprintf_s(Name, "%s.gpu", Key);
            PcReport(Name, "sum %08lX row0 %s", Sum, PcHex(Mapped.pData, 8).c_str());
            Context->Unmap(Staging.Get(), 0);
        }
    }

    hr = Buffer->Lock(&Linear, &Max, &Current);
    sprintf_s(Name, "%s.lock", Key);
    if (SUCCEEDED(hr))
    {
        Sum = 0;
        for (Index = 0; Index < Current; Index++)
            Sum = Sum * 31 + Linear[Index];
        PcReport(Name, "0x%08lX max %lu current %lu sum %08lX head %s", hr, Max, Current, Sum,
                 PcHex(Linear, 8).c_str());
        memset(Linear, 0x5A, RowBytes);
        Buffer->Unlock();
    }
    else
    {
        PcReport(Name, "0x%08lX", hr);
    }

    /* A write through Lock lands in the texture on Unlock */
    if (Staging != nullptr)
    {
        Context->CopySubresourceRegion(Staging.Get(), 0, 0, 0, 0, Texture, Subresource, nullptr);
        if (SUCCEEDED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
        {
            sprintf_s(Name, "%s.gpu_after_lock", Key);
            PcReport(Name, "row0 %s last %s", PcHex(Mapped.pData, 8).c_str(),
                     PcHex(static_cast<BYTE*>(Mapped.pData) + Mapped.RowPitch * (Desc.Height - 1), 8).c_str());
            Context->Unmap(Staging.Get(), 0);
        }
    }
    PcReportLengths(Key, Buffer.Get());
}

static
VOID
PcSurfaceBuffers(VOID)
{
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11Texture2D> Nv12;
    ComPtr<ID3D11Texture2D> Bgra;
    ComPtr<ID3D11Texture2D> Array;
    ComPtr<ID3D11Texture2D> Staging;
    ComPtr<ID3D11Texture2D> Dynamic;
    ComPtr<ID3D11Texture2D> Odd;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<ID3D11Buffer> Plain;
    D3D11_BUFFER_DESC BufferDesc = {};
    HRESULT hr;

    if (FAILED(PcCreateDevice(D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &Device)))
    {
        PcReport("dxgi.device", "none");
        return;
    }
    PcCreateTexture(Device.Get(), DXGI_FORMAT_NV12, 64, 32, 1, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                    &Nv12);
    PcCreateTexture(Device.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, 33, 17, 1, D3D11_USAGE_DEFAULT,
                    D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, &Bgra);
    PcCreateTexture(Device.Get(), DXGI_FORMAT_NV12, 64, 32, 4, D3D11_USAGE_DEFAULT, D3D11_BIND_DECODER, 0, &Array);
    PcCreateTexture(Device.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, 16, 8, 1, D3D11_USAGE_STAGING, 0,
                    D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, &Staging);
    PcCreateTexture(Device.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, 16, 8, 1, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE,
                    D3D11_CPU_ACCESS_WRITE, &Dynamic);
    PcCreateTexture(Device.Get(), DXGI_FORMAT_R8G8_UNORM, 7, 3, 1, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                    &Odd);
    if (Nv12 == nullptr || Bgra == nullptr || Array == nullptr || Staging == nullptr || Dynamic == nullptr)
    {
        PcReport("dxgi.textures", "none");
        return;
    }

    PcReport("dxgi.null_surface", "0x%08lX", MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nullptr, 0, FALSE,
                                                                       &Buffer));
    PcReport("dxgi.bad_iid", "0x%08lX", MFCreateDXGISurfaceBuffer(__uuidof(IDXGISurface), Nv12.Get(), 0, FALSE,
                                                                  &Buffer));
    PcReport("dxgi.bad_subresource", "0x%08lX", MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Nv12.Get(), 1,
                                                                          FALSE, &Buffer));
    PcReport("dxgi.array_bad_subresource", "0x%08lX", MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Array.Get(),
                                                                                4, FALSE, &Buffer));
    BufferDesc.ByteWidth = 256;
    BufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    BufferDesc.Usage = D3D11_USAGE_DEFAULT;
    if (SUCCEEDED(Device->CreateBuffer(&BufferDesc, nullptr, &Plain)))
        PcReport("dxgi.not_texture", "0x%08lX", MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Plain.Get(), 0,
                                                                          FALSE, &Buffer));
    Buffer.Reset();

    struct
    {
        PCSTR Name;
        ID3D11Texture2D* Texture;
        UINT Subresource;
        BOOL BottomUp;
    } Cases[] =
    {
        { "dxgi.nv12", Nv12.Get(), 0, FALSE },
        { "dxgi.nv12_bottomup", Nv12.Get(), 0, TRUE },
        { "dxgi.bgra", Bgra.Get(), 0, FALSE },
        { "dxgi.bgra_bottomup", Bgra.Get(), 0, TRUE },
        { "dxgi.array2", Array.Get(), 2, FALSE },
        { "dxgi.staging", Staging.Get(), 0, FALSE },
        { "dxgi.dynamic", Dynamic.Get(), 0, FALSE },
        { "dxgi.r8g8", Odd.Get(), 0, FALSE },
    };
    for (const auto& Case : Cases)
    {
        if (Case.Texture == nullptr)
            continue;
        hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Case.Texture, Case.Subresource, Case.BottomUp,
                                       &Buffer);
        PcReport(Case.Name, "0x%08lX", hr);
        if (SUCCEEDED(hr))
            PcReportSurfaceBuffer(Case.Name, Buffer.Get());
        Buffer.Reset();
    }

    PcSurfaceRoundTrip("dxgi.rt_bgra", Device.Get(), Bgra.Get(), 0, FALSE);
    PcSurfaceRoundTrip("dxgi.rt_bgra_bottomup", Device.Get(), Bgra.Get(), 0, TRUE);
    PcSurfaceRoundTrip("dxgi.rt_nv12", Device.Get(), Nv12.Get(), 0, FALSE);
    PcSurfaceRoundTrip("dxgi.rt_array1", Device.Get(), Array.Get(), 1, FALSE);
    PcSurfaceRoundTrip("dxgi.rt_staging", Device.Get(), Staging.Get(), 0, FALSE);
}

/* Counts NotifyRelease calls of a sample allocator */
class PcAllocatorNotify final : public IMFVideoSampleAllocatorNotify
{
public:
    LONG RefCount = 1;
    LONG Released = 0;

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IMFVideoSampleAllocatorNotify)))
        {
            *ppvObject = this;
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return InterlockedDecrement(&RefCount);
    }

    STDMETHODIMP
    NotifyRelease(VOID) override
    {
        InterlockedIncrement(&Released);
        return S_OK;
    }
};

/* What a sample from an allocator carries */
static
VOID
PcReportAllocated(
    _In_z_ PCSTR Key,
    _In_ IMFSample* Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Dxgi;
    ComPtr<ID3D11Texture2D> Texture;
    D3D11_TEXTURE2D_DESC Desc;
    DWORD Count = 0;
    UINT Subresource = 0;
    LONGLONG Time;
    char Name[128];
    HRESULT hr;

    PcReportInterfaces(Key, Sample);
    Sample->GetBufferCount(&Count);
    hr = Sample->GetSampleTime(&Time);
    sprintf_s(Name, "%s.sample", Key);
    PcReport(Name, "buffers %lu time 0x%08lX", Count, hr);
    sprintf_s(Name, "%s.attributes", Key);
    PcReportAttributes(Name, Sample);
    if (FAILED(Sample->GetBufferByIndex(0, &Buffer)))
        return;
    sprintf_s(Name, "%s.buffer", Key);
    PcReportInterfaces(Name, Buffer.Get());
    PcReportLengths(Name, Buffer.Get());
    if (SUCCEEDED(Buffer.As(&Dxgi)) && SUCCEEDED(Dxgi->GetResource(IID_PPV_ARGS(&Texture))))
    {
        Dxgi->GetSubresourceIndex(&Subresource);
        Texture->GetDesc(&Desc);
        sprintf_s(Name, "%s.texture", Key);
        PcReport(Name, "%ux%u format %u mips %u array %u usage %u bind 0x%X cpu 0x%X misc 0x%X subresource %u",
                 Desc.Width, Desc.Height, Desc.Format, Desc.MipLevels, Desc.ArraySize, Desc.Usage, Desc.BindFlags,
                 Desc.CPUAccessFlags, Desc.MiscFlags, Subresource);
    }
}

static
VOID
PcAllocators(VOID)
{
    ComPtr<IMFVideoSampleAllocatorEx> Allocator;
    ComPtr<IMFVideoSampleAllocatorCallback> Callback;
    ComPtr<IMFVideoSampleAllocator> Plain;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Bad;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSample> Samples[4];
    ComPtr<IMFDXGIDeviceManager> Manager;
    ComPtr<ID3D11Device> Device;
    PcAllocatorNotify Notify;
    LONG Free;
    UINT Token;
    HRESULT hr;

    PcReport("alloc.create_bad_iid", "0x%08lX", MFCreateVideoSampleAllocatorEx(IID_IMFSample, &Plain));
    hr = MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&Allocator));
    PcReport("alloc.create", "0x%08lX", hr);
    if (FAILED(hr))
        return;
    PcReportInterfaces("alloc", Allocator.Get());
    PcReportThreading("alloc", Allocator.Get());
    Allocator.As(&Callback);
    Allocator.As(&Plain);
    PcReport("alloc.has_callback_and_plain", "%d %d", Callback != nullptr, Plain != nullptr);

    PcReport("alloc.allocate_uninit", "0x%08lX", Allocator->AllocateSample(&Samples[0]));
    Free = 77;
    hr = Callback->GetFreeSampleCount(&Free);
    PcReport("alloc.free_uninit", "0x%08lX %ld", hr, Free);
    PcReport("alloc.uninit_uninit", "0x%08lX", Allocator->UninitializeSampleAllocator());

    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFCreateMediaType(&Bad);
    Bad->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Bad->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    PcReport("alloc.init_no_size", "0x%08lX", Allocator->InitializeSampleAllocatorEx(1, 2, nullptr, Bad.Get()));
    MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, 64, 32);
    PcReport("alloc.init_null_type", "0x%08lX", Allocator->InitializeSampleAllocatorEx(1, 2, nullptr, nullptr));
    PcReport("alloc.init_zero_max", "0x%08lX", Allocator->InitializeSampleAllocatorEx(0, 0, nullptr, Type.Get()));
    PcReport("alloc.init_initial_over_max", "0x%08lX",
             Allocator->InitializeSampleAllocatorEx(3, 2, nullptr, Type.Get()));
    PcReport("alloc.set_callback", "0x%08lX", Callback->SetCallback(&Notify));

    hr = Allocator->InitializeSampleAllocatorEx(1, 2, nullptr, Type.Get());
    PcReport("alloc.init_memory", "0x%08lX", hr);
    Free = 77;
    hr = Callback->GetFreeSampleCount(&Free);
    PcReport("alloc.free_after_init", "0x%08lX %ld", hr, Free);
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.allocate1", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAllocated("alloc.memory", Samples[0].Get());
    hr = Allocator->AllocateSample(&Samples[1]);
    PcReport("alloc.allocate2", "0x%08lX", hr);
    hr = Allocator->AllocateSample(&Samples[2]);
    PcReport("alloc.allocate3", "0x%08lX", hr);
    Free = 77;
    Callback->GetFreeSampleCount(&Free);
    PcReport("alloc.free_all_out", "%ld", Free);
    Samples[0].Reset();
    Sleep(100);
    Free = 77;
    Callback->GetFreeSampleCount(&Free);
    PcReport("alloc.free_after_return", "%ld notify %ld", Free, Notify.Released);
    hr = Allocator->AllocateSample(&Samples[2]);
    PcReport("alloc.allocate_again", "0x%08lX", hr);
    Samples[2].Reset();
    Samples[1].Reset();
    Sleep(100);
    PcReport("alloc.notify_total", "%ld", Notify.Released);
    PcReport("alloc.reinit_while_free", "0x%08lX", Allocator->InitializeSampleAllocatorEx(2, 4, nullptr, Type.Get()));
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.allocate_before_uninit", "0x%08lX", hr);
    PcReport("alloc.uninit", "0x%08lX", Allocator->UninitializeSampleAllocator());
    Free = 77;
    hr = Callback->GetFreeSampleCount(&Free);
    PcReport("alloc.free_after_uninit", "0x%08lX %ld", hr, Free);
    Samples[0].Reset();
    Sleep(100);
    PcReport("alloc.notify_after_uninit", "%ld", Notify.Released);
    PcReport("alloc.plain_init", "0x%08lX", Plain->InitializeSampleAllocator(2, Type.Get()));
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.plain_allocate", "0x%08lX", hr);
    Samples[0].Reset();
    Allocator->UninitializeSampleAllocator();
    Callback->SetCallback(nullptr);

    /* With a Direct3D 11 device the samples hold textures */
    if (FAILED(PcCreateDevice(D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &Device)) ||
        FAILED(MFCreateDXGIDeviceManager(&Token, &Manager)) || FAILED(Manager->ResetDevice(Device.Get(), Token)))
    {
        PcReport("alloc.device", "none");
        return;
    }
    PcReport("alloc.set_manager_bad", "0x%08lX", Allocator->SetDirectXManager(Type.Get()));
    PcReport("alloc.set_manager", "0x%08lX", Allocator->SetDirectXManager(Manager.Get()));
    hr = Allocator->InitializeSampleAllocatorEx(2, 3, nullptr, Type.Get());
    PcReport("alloc.init_d3d", "0x%08lX", hr);
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.d3d_allocate", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAllocated("alloc.d3d", Samples[0].Get());
    Samples[0].Reset();
    Sleep(100);

    MFCreateAttributes(&Attributes, 4);
    Attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    Attributes->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT);
    Attributes->SetUINT32(MF_SA_D3D11_SHARED_WITHOUT_MUTEX, TRUE);
    Attributes->SetUINT32(MF_SA_BUFFERS_PER_SAMPLE, 1);
    Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_ARGB32);
    hr = Allocator->InitializeSampleAllocatorEx(1, 2, Attributes.Get(), Type.Get());
    PcReport("alloc.init_d3d_attributes", "0x%08lX", hr);
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.d3d_attributes_allocate", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportAllocated("alloc.d3d_attributes", Samples[0].Get());
    Samples[0].Reset();
    Sleep(100);

    Attributes->DeleteAllItems();
    Attributes->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_STAGING);
    hr = Allocator->InitializeSampleAllocatorEx(1, 1, Attributes.Get(), Type.Get());
    PcReport("alloc.init_d3d_staging", "0x%08lX", hr);
    hr = Allocator->AllocateSample(&Samples[0]);
    if (SUCCEEDED(hr))
        PcReportAllocated("alloc.d3d_staging", Samples[0].Get());
    Samples[0].Reset();
    Sleep(100);

    Attributes->DeleteAllItems();
    Attributes->SetUINT32(MF_SA_BUFFERS_PER_SAMPLE, 2);
    hr = Allocator->InitializeSampleAllocatorEx(1, 1, Attributes.Get(), Type.Get());
    PcReport("alloc.init_d3d_two_buffers", "0x%08lX", hr);
    hr = Allocator->AllocateSample(&Samples[0]);
    if (SUCCEEDED(hr))
        PcReportAllocated("alloc.d3d_two_buffers", Samples[0].Get());
    Samples[0].Reset();
    Sleep(100);

    PcReport("alloc.set_manager_null", "0x%08lX", Allocator->SetDirectXManager(nullptr));
    hr = Allocator->AllocateSample(&Samples[0]);
    PcReport("alloc.allocate_after_null_manager", "0x%08lX", hr);
    Samples[0].Reset();
    Allocator->UninitializeSampleAllocator();
}

static
VOID
PcBuffersFromTypes(VOID)
{
    static const struct
    {
        PCSTR Name;
        const GUID* Major;
        const GUID* Subtype;
        UINT32 Width;
        UINT32 Height;
        UINT32 SampleSize;
        UINT32 AvgBytes;
        UINT32 BlockAlign;
        INT32 Stride;
        LONGLONG Duration;
        DWORD MinLength;
        DWORD MinAlignment;
    } Cases[] =
    {
        { "nv12", &MFMediaType_Video, &MFVideoFormat_NV12, 64, 32, 0, 0, 0, 0, 0, 0, 0 },
        { "nv12_odd", &MFMediaType_Video, &MFVideoFormat_NV12, 33, 17, 0, 0, 0, 0, 0, 0, 0 },
        { "rgb32", &MFMediaType_Video, &MFVideoFormat_RGB32, 33, 17, 0, 0, 0, 0, 0, 0, 0 },
        { "rgb32_bottomup", &MFMediaType_Video, &MFVideoFormat_RGB32, 33, 17, 0, 0, 0, -132, 0, 0, 0 },
        { "rgb32_minlength", &MFMediaType_Video, &MFVideoFormat_RGB32, 33, 17, 0, 0, 0, 0, 0, 100000, 0 },
        { "rgb32_align", &MFMediaType_Video, &MFVideoFormat_RGB32, 33, 17, 0, 0, 0, 0, 0, 0, 1023 },
        { "h264", &MFMediaType_Video, &MFVideoFormat_H264, 64, 32, 0, 0, 0, 0, 0, 0, 0 },
        { "h264_samplesize", &MFMediaType_Video, &MFVideoFormat_H264, 64, 32, 5000, 0, 0, 0, 0, 0, 0 },
        { "video_nosize", &MFMediaType_Video, &MFVideoFormat_NV12, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { "pcm", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 0, 176400, 4, 0, 10000000, 0, 0 },
        { "pcm_short", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 0, 176400, 4, 0, 333, 0, 0 },
        { "pcm_noduration", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 0, 176400, 4, 0, 0, 0, 0 },
        { "pcm_minlength", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 0, 176400, 4, 0, 10000, 9999, 0 },
        { "aac", &MFMediaType_Audio, &MFAudioFormat_AAC, 0, 0, 0, 16000, 1, 0, 10000000, 0, 0 },
        { "audio_noavg", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 0, 0, 4, 0, 10000000, 0, 0 },
        { "audio_samplesize", &MFMediaType_Audio, &MFAudioFormat_PCM, 0, 0, 4096, 176400, 4, 0, 10000000, 0, 0 },
        { "binary", &MFMediaType_Binary, &GUID_NULL, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { "binary_minlength", &MFMediaType_Binary, &GUID_NULL, 0, 0, 0, 0, 0, 0, 0, 777, 0 },
    };
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFMediaType> Type;
    char Name[128];
    HRESULT hr;

    PcReport("fromtype.null", "0x%08lX", MFCreateMediaBufferFromMediaType(nullptr, 0, 0, 0, &Buffer));
    for (const auto& Case : Cases)
    {
        Type.Reset();
        MFCreateMediaType(&Type);
        Type->SetGUID(MF_MT_MAJOR_TYPE, *Case.Major);
        if (!IsEqualGUID(*Case.Subtype, GUID_NULL))
            Type->SetGUID(MF_MT_SUBTYPE, *Case.Subtype);
        if (Case.Width != 0)
            MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Case.Width, Case.Height);
        if (Case.SampleSize != 0)
            Type->SetUINT32(MF_MT_SAMPLE_SIZE, Case.SampleSize);
        if (Case.AvgBytes != 0)
            Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Case.AvgBytes);
        if (Case.BlockAlign != 0)
            Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Case.BlockAlign);
        if (Case.Stride != 0)
            Type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(Case.Stride));

        Buffer.Reset();
        hr = MFCreateMediaBufferFromMediaType(Type.Get(), Case.Duration, Case.MinLength, Case.MinAlignment, &Buffer);
        sprintf_s(Name, "fromtype.%s", Case.Name);
        PcReport(Name, "0x%08lX", hr);
        if (FAILED(hr))
            continue;
        PcReportInterfaces(Name, Buffer.Get());
        PcReportLengths(Name, Buffer.Get());
        {
            ComPtr<IMF2DBuffer2> Buffer2D;
            BYTE* Scanline0;
            BYTE* Start;
            DWORD Length;
            LONG Pitch;

            if (SUCCEEDED(Buffer.As(&Buffer2D)) &&
                SUCCEEDED(Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &Start, &Length)))
            {
                sprintf_s(Name, "fromtype.%s.pitch", Case.Name);
                PcReport(Name, "%ld length %lu", Pitch, Length);
                Buffer2D->Unlock2D();
            }
        }
    }
}

static
VOID
PcCombineSplit(VOID)
{
    ComPtr<IMFSample> Base;
    ComPtr<IMFSample> Add;
    ComPtr<IMFSample> Third;
    ComPtr<IMFMediaBuffer> Buffer;
    IMFSample* Parts[4] = {};
    DWORD Count = 77;
    BOOL Merged = 7;
    LONGLONG Time;
    DWORD Index;
    char Name[64];
    HRESULT hr;

    MFCreateSample(&Base);
    MFCreateSample(&Add);
    MFCreateSample(&Third);
    MFCreateMemoryBuffer(8, &Buffer);
    Buffer->SetCurrentLength(8);
    Base->AddBuffer(Buffer.Get());
    Buffer.Reset();
    MFCreateMemoryBuffer(4, &Buffer);
    Buffer->SetCurrentLength(4);
    Add->AddBuffer(Buffer.Get());
    Third->AddBuffer(Buffer.Get());
    Buffer.Reset();

    hr = MFCombineSamples(Base.Get(), Add.Get(), 100, &Merged);
    PcReport("combine.no_times", "0x%08lX %d", hr, Merged);
    Base->SetSampleTime(0);
    Base->SetSampleDuration(200000);
    Add->SetSampleTime(200000);
    Add->SetSampleDuration(300000);
    Third->SetSampleTime(500000);
    Third->SetSampleDuration(900000);
    Merged = 7;
    hr = MFCombineSamples(Base.Get(), Add.Get(), 100, &Merged);
    PcReport("combine", "0x%08lX %d", hr, Merged);
    PcReportSampleBuffers("combine.base", Base.Get());
    hr = Base->GetSampleDuration(&Time);
    PcReport("combine.duration", "0x%08lX %lld", hr, Time);
    PcReportAttributes("combine.attributes", Base.Get());
    Merged = 7;
    hr = MFCombineSamples(Base.Get(), Third.Get(), 100, &Merged);
    PcReport("combine.too_long", "0x%08lX %d", hr, Merged);
    PcReportSampleBuffers("combine.base_after", Base.Get());

    hr = MFSplitSample(Base.Get(), Parts, 4, &Count);
    PcReport("split", "0x%08lX %lu", hr, Count);
    for (Index = 0; Index < 4 && SUCCEEDED(hr) && Index < Count; Index++)
    {
        LONGLONG PartTime = -1;
        LONGLONG PartDuration = -1;

        Parts[Index]->GetSampleTime(&PartTime);
        Parts[Index]->GetSampleDuration(&PartDuration);
        sprintf_s(Name, "split.%lu", Index);
        PcReport(Name, "same_as_base %d time %lld duration %lld", Parts[Index] == Base.Get(), PartTime, PartDuration);
        PcReportSampleBuffers(Name, Parts[Index]);
        Parts[Index]->Release();
        Parts[Index] = nullptr;
    }
    Count = 77;
    hr = MFSplitSample(Add.Get(), Parts, 4, &Count);
    PcReport("split.plain", "0x%08lX %lu same %d", hr, Count, Parts[0] == Add.Get());
    for (Index = 0; Index < 4; Index++)
    {
        if (Parts[Index] != nullptr)
            Parts[Index]->Release();
        Parts[Index] = nullptr;
    }
    Count = 77;
    hr = MFSplitSample(Base.Get(), Parts, 1, &Count);
    PcReport("split.small", "0x%08lX %lu", hr, Count);
    for (Index = 0; Index < 4; Index++)
    {
        if (Parts[Index] != nullptr)
            Parts[Index]->Release();
    }
}

/* One buffer on a Direct3D 9 surface or a WIC bitmap, reported like the other 2D buffers */
static
VOID
PcReportOther2D(
    _In_z_ PCSTR Key,
    _In_ IMFMediaBuffer* Buffer)
{
    ComPtr<IMF2DBuffer2> Buffer2D;
    ComPtr<IMFGetService> Service;
    ComPtr<IUnknown> Unknown;
    BYTE* Scanline0 = nullptr;
    BYTE* Start = nullptr;
    BYTE* Linear = nullptr;
    DWORD Length = 0;
    DWORD Contiguous = 0;
    DWORD Max = 0;
    DWORD Current = 0;
    LONG Pitch = 0;
    char Name[128];
    HRESULT hr;

    PcReportInterfaces(Key, Buffer);
    PcReportLengths(Key, Buffer);
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(&Buffer2D))))
    {
        Buffer2D->GetContiguousLength(&Contiguous);
        hr = Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_ReadWrite, &Scanline0, &Pitch, &Start, &Length);
        sprintf_s(Name, "%s.lock2dsize", Key);
        PcReport(Name, "0x%08lX contiguous %lu pitch %ld offset %lld length %lu", hr, Contiguous, Pitch,
                 static_cast<LONGLONG>(Scanline0 - Start), Length);
        if (SUCCEEDED(hr))
        {
            memset(Start, 0x3C, Length);
            Buffer2D->Unlock2D();
        }
    }
    hr = Buffer->Lock(&Linear, &Max, &Current);
    sprintf_s(Name, "%s.lock", Key);
    PcReport(Name, "0x%08lX max %lu current %lu first %d", hr, Max, Current, Linear != nullptr ? Linear[0] : -1);
    if (SUCCEEDED(hr))
        Buffer->Unlock();
    PcReportLengths(Key, Buffer);
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(&Service))))
    {
        hr = Service->GetService(MR_BUFFER_SERVICE, IID_IUnknown, &Unknown);
        sprintf_s(Name, "%s.service", Key);
        PcReport(Name, "0x%08lX", hr);
    }
}

/* Local copies, so the checks need no WIC import library */
static const GUID PcWicFactory = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID PcWic32bppBGRA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f } };
static const GUID PcWic24bppBGR = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0c } };
static const GUID PcWic8bppGray = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x08 } };
static const GUID PcWic64bppRGBA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x16 } };

static
VOID
PcSurface9AndWic(VOID)
{
    decltype(&Direct3DCreate9Ex) Create9;
    ComPtr<IDirect3D9Ex> D3D9;
    ComPtr<IDirect3DDevice9Ex> Device9;
    ComPtr<IDirect3DSurface9> Surface;
    ComPtr<IDirect3DSurface9> Yuv;
    ComPtr<IWICImagingFactory> Factory;
    ComPtr<IWICBitmap> Bitmap;
    ComPtr<IMFMediaBuffer> Buffer;
    D3DPRESENT_PARAMETERS Present = {};
    HRESULT hr;

    Create9 = reinterpret_cast<decltype(&Direct3DCreate9Ex)>(GetProcAddress(LoadLibraryW(L"d3d9.dll"),
                                                                            "Direct3DCreate9Ex"));
    if (Create9 != nullptr && GetDesktopWindow() != nullptr && SUCCEEDED(Create9(D3D_SDK_VERSION, &D3D9)))
    {
        Present.Windowed = TRUE;
        Present.SwapEffect = D3DSWAPEFFECT_DISCARD;
        Present.BackBufferFormat = D3DFMT_UNKNOWN;
        Present.hDeviceWindow = GetDesktopWindow();
        hr = D3D9->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Present.hDeviceWindow,
                                  D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &Present, nullptr,
                                  &Device9);
        if (SUCCEEDED(hr))
        {
            Device9->CreateOffscreenPlainSurface(33, 17, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &Surface, nullptr);
            Device9->CreateOffscreenPlainSurface(64, 32, static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2')),
                                                 D3DPOOL_DEFAULT, &Yuv, nullptr);
        }
    }
    PcReport("dx9.device", "%d", Surface != nullptr);
    if (Surface != nullptr)
    {
        PcReport("dx9.bad_iid", "0x%08lX", MFCreateDXSurfaceBuffer(__uuidof(ID3D11Texture2D), Surface.Get(), FALSE,
                                                                   &Buffer));
        hr = MFCreateDXSurfaceBuffer(__uuidof(IDirect3DSurface9), Surface.Get(), FALSE, &Buffer);
        PcReport("dx9.rgb", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            PcReportOther2D("dx9.rgb", Buffer.Get());
        Buffer.Reset();
        hr = MFCreateDXSurfaceBuffer(__uuidof(IDirect3DSurface9), Surface.Get(), TRUE, &Buffer);
        PcReport("dx9.rgb_bottomup", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            PcReportOther2D("dx9.rgb_bottomup", Buffer.Get());
        Buffer.Reset();
    }
    if (Yuv != nullptr)
    {
        hr = MFCreateDXSurfaceBuffer(__uuidof(IDirect3DSurface9), Yuv.Get(), FALSE, &Buffer);
        PcReport("dx9.nv12", "0x%08lX", hr);
        if (SUCCEEDED(hr))
            PcReportOther2D("dx9.nv12", Buffer.Get());
        Buffer.Reset();
    }

    if (SUCCEEDED(CoCreateInstance(PcWicFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Factory))))
    {
        static const struct
        {
            PCSTR Name;
            const GUID* Format;
        } Formats[] =
        {
            { "wic.bgra", &PcWic32bppBGRA },
            { "wic.bgr", &PcWic24bppBGR },
            { "wic.gray", &PcWic8bppGray },
            { "wic.rgba64", &PcWic64bppRGBA },
        };

        for (const auto& Format : Formats)
        {
            Bitmap.Reset();
            if (FAILED(Factory->CreateBitmap(33, 17, *Format.Format, WICBitmapCacheOnDemand, &Bitmap)))
                continue;
            PcReport(Format.Name, "0x%08lX", MFCreateWICBitmapBuffer(__uuidof(ID3D11Texture2D), Bitmap.Get(), &Buffer));
            Buffer.Reset();
            hr = MFCreateWICBitmapBuffer(__uuidof(IWICBitmap), Bitmap.Get(), &Buffer);
            PcReport(Format.Name, "0x%08lX", hr);
            if (SUCCEEDED(hr))
                PcReportOther2D(Format.Name, Buffer.Get());
            Buffer.Reset();
        }
    }
}

static
VOID
PcLegacyAndCopies(VOID)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFMediaBuffer> Inner;
    ComPtr<IMediaBuffer> Legacy;
    ComPtr<IMFSample> Sample;
    ComPtr<IUnknown> Unknown;
    ComPtr<IMFMediaBuffer> Source;
    ComPtr<IMFMediaBuffer> Target;
    ComPtr<IMF2DBuffer2> Source2D;
    ComPtr<IMF2DBuffer2> Target2D;
    ComPtr<IMF2DBuffer> Plain2D;
    BYTE* Data;
    BYTE* Scanline0;
    DWORD Length;
    DWORD Max;
    DWORD Current;
    LONG Pitch;
    HRESULT hr;

    MFCreateMemoryBuffer(32, &Buffer);
    Buffer->Lock(&Data, nullptr, nullptr);
    for (Max = 0; Max < 32; Max++)
        Data[Max] = static_cast<BYTE>(Max);
    Buffer->Unlock();
    Buffer->SetCurrentLength(10);
    MFCreateSample(&Sample);
    Sample->AddBuffer(Buffer.Get());

    PcReport("legacy.offset_over", "0x%08lX", MFCreateLegacyMediaBufferOnMFMediaBuffer(nullptr, Buffer.Get(), 33,
                                                                                       &Legacy));
    Legacy.Reset();
    PcReport("legacy.offset_max", "0x%08lX", MFCreateLegacyMediaBufferOnMFMediaBuffer(nullptr, Buffer.Get(), 32,
                                                                                      &Legacy));
    Legacy.Reset();
    PcReport("legacy.offset_past_current", "0x%08lX", MFCreateLegacyMediaBufferOnMFMediaBuffer(nullptr, Buffer.Get(),
                                                                                               12, &Legacy));
    Legacy.Reset();
    hr = MFCreateLegacyMediaBufferOnMFMediaBuffer(nullptr, Buffer.Get(), 4, &Legacy);
    PcReport("legacy.create", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportInterfaces("legacy", Legacy.Get());
        Max = 0;
        hr = Legacy->GetMaxLength(&Max);
        PcReport("legacy.max", "0x%08lX %lu", hr, Max);
        Data = nullptr;
        Length = 0;
        hr = Legacy->GetBufferAndLength(&Data, &Length);
        PcReport("legacy.get", "0x%08lX length %lu first %d", hr, Length, Data != nullptr ? Data[0] : -1);
        PcReport("legacy.get_length_only", "0x%08lX", Legacy->GetBufferAndLength(nullptr, &Length));
        PcReport("legacy.get_none", "0x%08lX", Legacy->GetBufferAndLength(nullptr, nullptr));
        PcReport("legacy.set5", "0x%08lX", Legacy->SetLength(5));
        PcReportLengths("legacy.parent", Buffer.Get());
        PcReport("legacy.set_over", "0x%08lX", Legacy->SetLength(29));
        PcReportLengths("legacy.parent_over", Buffer.Get());
    }
    Legacy.Reset();
    hr = MFCreateLegacyMediaBufferOnMFMediaBuffer(Sample.Get(), Buffer.Get(), 0, &Legacy);
    PcReport("legacy.with_sample", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportInterfaces("legacy.with_sample", Legacy.Get());
        hr = Legacy->QueryInterface(IID_PPV_ARGS(&Unknown));
        PcReport("legacy.with_sample.unknown", "0x%08lX", hr);
    }

    /* Copies between two 2D buffers */
    MFCreate2DMediaBuffer(33, 6, MAKEFOURCC('N', 'V', '1', '2'), FALSE, &Source);
    MFCreate2DMediaBuffer(33, 6, MAKEFOURCC('N', 'V', '1', '2'), FALSE, &Target);
    Source.As(&Source2D);
    Target.As(&Target2D);
    if (Source2D != nullptr && SUCCEEDED(Source2D->Lock2D(&Scanline0, &Pitch)))
    {
        for (Max = 0; Max < static_cast<DWORD>(Pitch) * 9; Max++)
            Scanline0[Max] = static_cast<BYTE>(Max * 5);
        Source2D->Unlock2D();
    }
    if (Source2D != nullptr && Target2D != nullptr)
    {
        hr = Source2D->Copy2DTo(Target2D.Get());
        PcReport("copy2d.same", "0x%08lX", hr);
        hr = Target->Lock(&Data, &Max, &Current);
        if (SUCCEEDED(hr))
        {
            DWORD Sum = 0;

            for (Length = 0; Length < Current; Length++)
                Sum = Sum * 31 + Data[Length];
            PcReport("copy2d.same.target", "current %lu sum %08lX", Current, Sum);
            Target->Unlock();
        }
        PcReportLengths("copy2d.same.target", Target.Get());
        Target2D.Reset();
        Target.Reset();
        MFCreate2DMediaBuffer(32, 6, MAKEFOURCC('N', 'V', '1', '2'), FALSE, &Target);
        Target.As(&Target2D);
        PcReport("copy2d.smaller", "0x%08lX", Source2D->Copy2DTo(Target2D.Get()));
        Target2D.Reset();
        Target.Reset();
        MFCreate2DMediaBuffer(64, 16, D3DFMT_X8R8G8B8, FALSE, &Target);
        Target.As(&Target2D);
        PcReport("copy2d.other_format", "0x%08lX", Source2D->Copy2DTo(Target2D.Get()));
        if (SUCCEEDED(Source2D->Lock2D(&Scanline0, &Pitch)))
        {
            PcReport("copy2d.while_locked", "0x%08lX", Source2D->Copy2DTo(Target2D.Get()));
            Source2D->Unlock2D();
        }
    }

    /* ContiguousCopyFrom and the current length */
    Source.Reset();
    MFCreate2DMediaBuffer(33, 5, MAKEFOURCC('N', 'V', '1', '2'), FALSE, &Source);
    if (SUCCEEDED(Source.As(&Plain2D)))
    {
        std::vector<BYTE> Bytes;
        DWORD Sum = 0;

        Plain2D->GetContiguousLength(&Length);
        Bytes.resize(Length + 4);
        for (Max = 0; Max < Bytes.size(); Max++)
            Bytes[Max] = static_cast<BYTE>(Max * 3 + 1);
        Source->SetCurrentLength(3);
        PcReport("copyfrom.odd_height", "0x%08lX", Plain2D->ContiguousCopyFrom(Bytes.data(), Length));
        PcReportLengths("copyfrom.odd_height", Source.Get());
        Bytes.assign(Length + 4, 0xEE);
        PcReport("copyto.odd_height", "0x%08lX", Plain2D->ContiguousCopyTo(Bytes.data(), Length));
        for (Max = 0; Max < Length; Max++)
            Sum = Sum * 31 + Bytes[Max];
        PcReport("copyto.odd_height.sum", "%08lX tail %s", Sum, PcHex(Bytes.data() + Length - 20, 24).c_str());
        if (SUCCEEDED(Plain2D->Lock2D(&Scanline0, &Pitch)))
        {
            PcReport("copyfrom.odd_height.rows", "uv0 %s uv1 %s", PcHex(Scanline0 + Pitch * 5, 8).c_str(),
                     PcHex(Scanline0 + Pitch * 6, 8).c_str());
            Plain2D->Unlock2D();
        }
    }
}

/* MFCreate2DMediaBufferOn1DMediaBuffer, which the SDK does not declare */
typedef HRESULT (WINAPI PC_CREATE_2D_ON_1D)(IMFMediaBuffer*, DWORD, DWORD, LONG, DWORD, BOOL, IMFMediaBuffer**);

static
VOID
PcBuffers2DOn1D(VOID)
{
    static const struct
    {
        PCSTR Name;
        DWORD Width;
        DWORD Height;
        LONG Pitch;
        DWORD FourCC;
        BOOL BottomUp;
        DWORD Length;
    } Cases[] =
    {
        { "nv12", 64, 32, 64, MAKEFOURCC('N', 'V', '1', '2'), FALSE, 4096 },
        { "nv12_pitch0", 64, 32, 0, MAKEFOURCC('N', 'V', '1', '2'), FALSE, 4096 },
        { "nv12_too_small", 64, 32, 128, MAKEFOURCC('N', 'V', '1', '2'), FALSE, 4096 },
        { "nv12_wide", 64, 32, 128, MAKEFOURCC('N', 'V', '1', '2'), FALSE, 6144 },
        { "nv12_exact_short", 64, 32, 64, MAKEFOURCC('N', 'V', '1', '2'), FALSE, 3071 },
        { "nv12_bottomup", 64, 32, 64, MAKEFOURCC('N', 'V', '1', '2'), TRUE, 4096 },
        { "rgb32_up_positive", 33, 17, 132, D3DFMT_X8R8G8B8, TRUE, 4096 },
        { "rgb32_down_negative", 33, 17, -132, D3DFMT_X8R8G8B8, FALSE, 4096 },
        { "rgb32_up", 33, 17, -132, D3DFMT_X8R8G8B8, TRUE, 4096 },
        { "rgb32_down", 33, 17, 132, D3DFMT_X8R8G8B8, FALSE, 4096 },
        { "rgb32_pitch0", 33, 17, 0, D3DFMT_X8R8G8B8, FALSE, 4096 },
        { "rgb32_pitch0_up", 33, 17, 0, D3DFMT_X8R8G8B8, TRUE, 4096 },
        { "rgb32_narrow", 33, 17, 100, D3DFMT_X8R8G8B8, FALSE, 4096 },
    };
    PC_CREATE_2D_ON_1D* Create;
    char Name[96];
    HRESULT hr;

    Create = reinterpret_cast<PC_CREATE_2D_ON_1D*>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"),
                                                                 "MFCreate2DMediaBufferOn1DMediaBuffer"));
    if (Create == nullptr)
        return;

    for (const auto& Case : Cases)
    {
        ComPtr<IMFMediaBuffer> Inner;
        ComPtr<IMFMediaBuffer> Buffer;
        ComPtr<IMF2DBuffer2> Buffer2D;
        BYTE* Scanline0;
        BYTE* Start;
        BYTE* Raw;
        DWORD Contiguous = 0;
        DWORD Length = 0;
        LONG Pitch = 0;

        MFCreateMemoryBuffer(Case.Length, &Inner);
        Inner->SetCurrentLength(10);
        hr = Create(Inner.Get(), Case.Width, Case.Height, Case.Pitch, Case.FourCC, Case.BottomUp, &Buffer);
        sprintf_s(Name, "on1d.%s", Case.Name);
        PcReport(Name, "0x%08lX", hr);
        if (FAILED(hr))
            continue;
        PcReportInterfaces(Name, Buffer.Get());
        PcReportLengths(Name, Buffer.Get());
        Buffer.As(&Buffer2D);
        Buffer2D->GetContiguousLength(&Contiguous);
        Inner->Lock(&Raw, nullptr, nullptr);
        Inner->Unlock();
        hr = Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &Start, &Length);
        sprintf_s(Name, "on1d.%s.lock", Case.Name);
        PcReport(Name, "0x%08lX contiguous %lu pitch %ld start_is_inner %d offset %lld length %lu", hr, Contiguous, Pitch,
                 Start == Raw, static_cast<LONGLONG>(Scanline0 - Start), Length);
        if (SUCCEEDED(hr))
            Buffer2D->Unlock2D();
    }
}

VOID
PcRunBuffers(VOID)
{
    /* Tracked samples call back through the work queues, which need the platform */
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    PcMemoryBuffers();
    PcBuffers2D();
    PcSamples();
    PcDeviceManager();
    PcSurfaceBuffers();
    PcAllocators();
    PcBuffersFromTypes();
    PcCombineSplit();
    PcSurface9AndWic();
    PcLegacyAndCopies();
    PcBuffers2DOn1D();
    MFShutdown();
}
