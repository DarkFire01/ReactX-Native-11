/*
 * PROJECT:     ReactX NativeVideoDecode
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Picks the container reader for a file
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "source.hpp"

std::unique_ptr<VideoSource>
NvdOpenSource(
    _In_z_ PCWSTR Path,
    _Out_ std::string& Error)
{
    UINT8 Header[12] = {};
    DWORD Read = 0;
    HANDLE File;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Error = "cannot open file";
        return nullptr;
    }
    ReadFile(File, Header, sizeof(Header), &Read, NULL);
    CloseHandle(File);

    /* EBML magic for Matroska and WebM, ftyp for ISO BMFF; anything else is treated as Annex B */
    if (Read >= 4 && Header[0] == 0x1A && Header[1] == 0x45 && Header[2] == 0xDF && Header[3] == 0xA3)
        return NvdOpenMatroskaSource(Path, Error);
    if (Read >= 8 && memcmp(Header + 4, "ftyp", 4) == 0)
        return NvdOpenMp4Source(Path, Error);

    return NvdOpenAnnexBSource(Path, Error);
}
