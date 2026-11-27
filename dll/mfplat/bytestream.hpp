/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the bytestream part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* What a byte stream does for BeginRead and BeginWrite on a work queue */
class MpStreamIoTarget
{
public:
    virtual
    HRESULT
    ReadAt(
        _In_ QWORD Offset,
        _Out_writes_bytes_to_(Length, *Done) BYTE* Buffer,
        _In_ ULONG Length,
        _Out_ ULONG* Done) = 0;

    virtual
    HRESULT
    WriteAt(
        _In_ QWORD Offset,
        _In_reads_bytes_(Length) const BYTE* Buffer,
        _In_ ULONG Length,
        _Out_ ULONG* Done) = 0;
};

/*
 * Runs one read or write on the I/O work queue and completes the caller's result.
 * Owner keeps the target alive until the callback has been invoked.
 */
HRESULT
MpQueueStreamIo(
    _In_ IUnknown* Owner,
    _In_ MpStreamIoTarget* Target,
    _In_ BOOLEAN Write,
    _In_ QWORD Offset,
    _In_ BYTE* Buffer,
    _In_ ULONG Length,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State);

/* EndRead and EndWrite of every byte stream in the module */
HRESULT
MpEndStreamIo(
    _In_opt_ IMFAsyncResult* Result,
    _Out_opt_ ULONG* Done);

/* filestream.cpp */
HRESULT
MpCreateFileStream(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS Flags,
    _In_opt_ LPCWSTR Path,
    _In_opt_ HANDLE File,
    _Outptr_ IMFByteStream** Stream);

/* streamwrap.cpp */
HRESULT
MpCreateByteStreamOnStream(
    _In_ IStream* Stream,
    _Outptr_ IMFByteStream** ByteStream);

HRESULT
MpCreateByteStreamWrapper(
    _In_ IMFByteStream* Inner,
    _Outptr_ IMFByteStream** Wrapper);
