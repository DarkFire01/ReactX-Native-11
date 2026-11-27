/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sends the console output of the shared NativeVideoDecode code to the ReactX trace
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

#include "trace.hpp"

inline
int
MvdTracePrint(
    _In_z_ _Printf_format_string_ const wchar_t* Format,
    ...)
{
    WCHAR Line[512];
    va_list Arguments;
    size_t Length;

    if (!RxIsTraceEnabled())
        return 0;

    va_start(Arguments, Format);
    _vsnwprintf_s(Line, _TRUNCATE, Format, Arguments);
    va_end(Arguments);

    /* The trace adds its own line end */
    Length = wcslen(Line);
    if (Length != 0 && Line[Length - 1] == L'\n')
        Line[Length - 1] = 0;

    RxTrace(L"%s", Line);
    return 0;
}

#define wprintf MvdTracePrint
