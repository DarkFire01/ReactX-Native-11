/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Text buffer used to build disassembly listings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"

#include <locale.h>

/* Formatted pieces longer than this are dropped */
#define HC_TEXT_PIECE_LIMIT 511

static const char* const HcFontColors[] =
{
    "a0a0a0",
    "ffff40",
    "e0e0e0",
    "00ffff",
};

/* Numbers are always formatted with the C locale, whatever the host process selected */
static _locale_t
HcNumericLocale(VOID)
{
    static _locale_t Locale = _create_locale(LC_NUMERIC, "C");

    return Locale;
}

VOID
HcDisasmText::Append(
    _In_z_ const char* Piece)
{
    Text.append(Piece);
}

VOID
HcDisasmText::Printf(
    _In_z_ _Printf_format_string_ const char* Format,
    ...)
{
    /* Legacy msvcrt style output: infinities print as 1.#INF00 and so on */
    static const UINT64 Options = _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION |
                                  _CRT_INTERNAL_PRINTF_LEGACY_WIDE_SPECIFIERS |
                                  _CRT_INTERNAL_PRINTF_LEGACY_MSVCRT_COMPATIBILITY |
                                  _CRT_INTERNAL_PRINTF_LEGACY_THREE_DIGIT_EXPONENTS |
                                  _CRT_INTERNAL_PRINTF_STANDARD_ROUNDING;
    char Buffer[HC_TEXT_PIECE_LIMIT + 1];
    va_list Args;
    int Length;

    va_start(Args, Format);
    Length = __stdio_common_vsprintf(Options, Buffer, HC_TEXT_PIECE_LIMIT, Format, HcNumericLocale(), Args);
    va_end(Args);

    if (Length < 0 || Length > HC_TEXT_PIECE_LIMIT)
        return;

    Buffer[Length] = 0;
    Text.append(Buffer);
}

VOID
HcDisasmText::Align(
    _In_ UINT Column)
{
    UINT Length = (UINT)Text.size();
    UINT Position = 0;
    UINT Width = 0;

    if (Length != 0)
    {
        /* Count back to the start of the line; the very first character is never counted */
        Position = Length - 1;
        while (Position != 0 && Text[Position] != '\n')
        {
            Width++;
            Position--;
        }

        /* Markup does not take up columns */
        for (; Position < Length; Position++)
        {
            UINT Remaining = Length - Position;
            const char* Here = Text.c_str() + Position;
            UINT TagStart;

            if (!((Remaining >= 16 && strncmp(Here, "<font color = \"#", 16) == 0) ||
                  (Remaining >= 7 && strncmp(Here, "</font>", 7) == 0) ||
                  (Remaining >= 4 && strncmp(Here, "<!--", 4) == 0)))
            {
                continue;
            }

            TagStart = Position;
            while (Position < Length && Text[Position] != '>')
                Position++;

            Width -= Position - TagStart + 1;
        }
    }

    while (Width < Column)
    {
        Text.push_back(' ');
        Width++;
    }
}

VOID
HcDisasmText::SetColor(
    _In_ HC_TEXT_COLOR Color)
{
    if (Html)
        Printf("<font color = \"#%s\">", HcFontColors[Color]);
}

VOID
HcDisasmText::UnsetColor(VOID)
{
    if (Html)
        Printf("</font>");
}

VOID
HcErrorComment(
    _Inout_ HcDisasmText* Out,
    _In_z_ const char* Message)
{
    Out->Printf("\n");
    Out->SetColor(HcColorComment);
    Out->Printf(Message);
    Out->UnsetColor();
}
