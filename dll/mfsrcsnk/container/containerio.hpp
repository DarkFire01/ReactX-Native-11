/*
 * PROJECT:     ReactX container library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Random access input the container parsers read from
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

class RxContainerInput
{
public:
    virtual ~RxContainerInput() = default;

    /* Reads exactly Size bytes at Offset; FALSE on a short read or an error */
    virtual
    BOOLEAN
    ReadAt(
        _In_ UINT64 Offset,
        _Out_writes_bytes_(Size) VOID* Buffer,
        _In_ UINT32 Size) = 0;

    virtual
    UINT64
    GetSize(VOID) = 0;
};

/* Input over a file opened for reading */
class RxFileInput final : public RxContainerInput
{
public:
    ~RxFileInput() override
    {
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
    }

    BOOLEAN
    Open(
        _In_z_ PCWSTR Path)
    {
        LARGE_INTEGER Length;

        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (File == INVALID_HANDLE_VALUE)
            return FALSE;
        if (!GetFileSizeEx(File, &Length))
            return FALSE;
        Size = (UINT64)Length.QuadPart;
        return TRUE;
    }

    BOOLEAN
    ReadAt(
        _In_ UINT64 Offset,
        _Out_writes_bytes_(Length) VOID* Buffer,
        _In_ UINT32 Length) override
    {
        OVERLAPPED Position = {};
        DWORD Read = 0;

        Position.Offset = (DWORD)Offset;
        Position.OffsetHigh = (DWORD)(Offset >> 32);
        return ReadFile(File, Buffer, Length, &Read, &Position) && Read == Length;
    }

    UINT64
    GetSize(VOID) override
    {
        return Size;
    }

private:
    HANDLE File = INVALID_HANDLE_VALUE;
    UINT64 Size = 0;
};
