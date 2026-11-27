/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Helpers shared by the mfsrcsnk sources and sinks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

SsByteStreamInput::SsByteStreamInput(
    _In_ IMFByteStream* Stream) : Stream(Stream)
{
    QWORD Size = 0;

    InitializeCriticalSection(&Lock);
    if (SUCCEEDED(Stream->GetLength(&Size)))
        Length = Size;
}

SsByteStreamInput::~SsByteStreamInput()
{
    DeleteCriticalSection(&Lock);
}

BOOLEAN
SsByteStreamInput::ReadAt(
    _In_ UINT64 Offset,
    _Out_writes_bytes_(Size) VOID* Buffer,
    _In_ UINT32 Size)
{
    RxMfLock Guard(&Lock);
    ULONG Total = 0;
    ULONG Read;

    if (FAILED(Stream->SetCurrentPosition(Offset)))
        return FALSE;

    while (Total < Size)
    {
        Read = 0;
        if (FAILED(Stream->Read(static_cast<BYTE*>(Buffer) + Total, Size - Total, &Read)) || Read == 0)
            return FALSE;
        Total += Read;
    }

    return TRUE;
}

HRESULT
SsCreateSampleFromBytes(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size,
    _COM_Outptr_ IMFSample** Sample)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFSample> Result;
    BYTE* Bytes;
    HRESULT hr;

    *Sample = nullptr;
    hr = MFCreateMemoryBuffer(Size, Buffer.Put());
    if (FAILED(hr))
        return hr;
    hr = Buffer->Lock(&Bytes, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    memcpy(Bytes, Data, Size);
    Buffer->Unlock();
    Buffer->SetCurrentLength(Size);

    hr = MFCreateSample(Result.Put());
    if (SUCCEEDED(hr))
        hr = Result->AddBuffer(Buffer.Get());
    if (FAILED(hr))
        return hr;

    *Sample = Result.Copy();
    return S_OK;
}

HRESULT
SsCreateStreamDescriptor(
    _In_ DWORD Identifier,
    _In_ IMFMediaType* Type,
    _In_ BOOLEAN SetCurrent,
    _COM_Outptr_ IMFStreamDescriptor** Descriptor)
{
    RxComPtr<IMFStreamDescriptor> Result;
    RxComPtr<IMFMediaTypeHandler> Handler;
    HRESULT hr;

    *Descriptor = nullptr;
    hr = MFCreateStreamDescriptor(Identifier, 1, &Type, Result.Put());
    if (FAILED(hr))
        return hr;

    if (SetCurrent)
    {
        hr = Result->GetMediaTypeHandler(Handler.Put());
        if (SUCCEEDED(hr))
            hr = Handler->SetCurrentMediaType(Type);
        if (FAILED(hr))
            return hr;
    }

    *Descriptor = Result.Copy();
    return S_OK;
}

LONGLONG
SsScaleTime(
    _In_ UINT64 Value,
    _In_ UINT32 Timescale)
{
    if (Timescale == 0)
        return 0;
    return (LONGLONG)((Value / Timescale) * 10000000 + (Value % Timescale) * 10000000 / Timescale);
}
