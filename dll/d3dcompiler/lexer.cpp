/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL lexer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "preproc.hpp"

#include <locale.h>

#define HC_ERROR_COMMENT_EOF 1001
#define HC_ERROR_HEX_TRUNCATED 1002
#define HC_ERROR_OCTAL_TRUNCATED 1003
#define HC_ERROR_DECIMAL_TRUNCATED 1004
#define HC_ERROR_STRING_EOL 1005
#define HC_ERROR_STRING_EOF 1006
#define HC_ERROR_CHARACTER_EOF 1007

/* Spellings of the special values the C runtime printed for infinities and NaNs */
static const struct
{
    PCSTR Spelling;
    UINT Bits;
} HcSpecialFloats[] =
{
    { "1.#IND", 0xFFC00000 },
    { "1.#INF", 0x7F800000 },
    { "1.#QNAN", 0x7FE00000 },
    { "1.#SNAN", 0x7FA00000 },
};

static BOOL
HcIsDigit(
    _In_ CHAR Char)
{
    return Char >= '0' && Char <= '9';
}

static BOOL
HcIsAlpha(
    _In_ CHAR Char)
{
    return (Char >= 'a' && Char <= 'z') || (Char >= 'A' && Char <= 'Z');
}

static BOOL
HcIsAlnum(
    _In_ CHAR Char)
{
    return HcIsAlpha(Char) || HcIsDigit(Char);
}

static BOOL
HcIsNameChar(
    _In_ CHAR Char)
{
    return HcIsAlnum(Char) || Char == '_';
}

static BOOL
HcIsHexDigit(
    _In_ CHAR Char)
{
    return HcIsDigit(Char) || (Char >= 'a' && Char <= 'f') || (Char >= 'A' && Char <= 'F');
}

static UINT
HcHexValue(
    _In_ CHAR Char)
{
    if (Char >= 'a')
        return Char - 'a' + 10;
    if (Char >= 'A')
        return Char - 'A' + 10;
    return Char - '0';
}

static CHAR
HcLower(
    _In_ CHAR Char)
{
    return (Char >= 'A' && Char <= 'Z') ? (CHAR)(Char - 'A' + 'a') : Char;
}

static UINT64
HcDoubleBits(
    _In_ double Value)
{
    UINT64 Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    return Bits;
}

VOID
HcLexer::Reset(
    _In_reads_bytes_opt_(Size) const CHAR* Data,
    _In_ UINT Size,
    _In_opt_ const std::string* FileName,
    _In_ INT Index,
    _In_ UINT FirstLine)
{
    Cursor = Data;
    LineStart = Data;
    Limit = Data != nullptr ? Data + Size : Data;
    File = FileName;
    FileIndex = Index;
    Line = FirstLine;
    TokenColumn = 0;
}

/* Lexer messages point at the current line and where the token began, never at a range */
HC_LOCATION
HcLexer::ErrorLocation(VOID) const
{
    HC_LOCATION Where;

    Where.File = File;
    Where.Line = Line;
    Where.Column = TokenColumn;
    Where.EndLine = 1;
    Where.EndColumn = 0;
    return Where;
}

BOOL
HcLexer::SkipLine(VOID)
{
    while (Cursor < Limit)
    {
        if (*Cursor == '\n')
            return TRUE;

        if (*Cursor == '\\' && Cursor + 1 < Limit && Cursor[1] == '\n')
        {
            Line++;
            Cursor += 2;
            LineStart = Cursor;
        }
        else if (*Cursor == '\\' && Cursor + 2 < Limit && Cursor[1] == '\r' && Cursor[2] == '\n')
        {
            Line++;
            Cursor += 3;
            LineStart = Cursor;
        }
        else
        {
            Cursor++;
        }
    }

    return FALSE;
}

/* Skips blanks, comments and line splices; TRUE when a line break went by */
BOOL
HcLexer::SkipBlank(
    _In_ HcPreprocessor& Owner,
    _In_ UINT Flags)
{
    BOOL SawLineBreak = FALSE;

    UNREFERENCED_PARAMETER(Flags);

    while (Cursor < Limit)
    {
        CHAR Char = *Cursor;

        if (Char == '\n')
        {
            Line++;
            Cursor++;
            LineStart = Cursor;
            SawLineBreak = TRUE;
            continue;
        }

        if (Char == ' ' || (Char >= '\t' && Char <= '\r'))
        {
            Cursor++;
            continue;
        }

        if (Char == '/' && Cursor + 1 < Limit && Cursor[1] == '/')
        {
            SkipLine();
            continue;
        }

        if (Char == '/' && Cursor + 1 < Limit && Cursor[1] == '*')
        {
            BOOL Closed = FALSE;

            Cursor += 2;
            while (Cursor < Limit)
            {
                if (*Cursor == '*' && Cursor + 1 < Limit && Cursor[1] == '/')
                {
                    Closed = TRUE;
                    break;
                }

                if (*Cursor == '\n')
                {
                    Line++;
                    LineStart = Cursor + 1;
                }

                Cursor++;
            }

            if (!Closed)
            {
                Owner.LexError(*this, HC_ERROR_COMMENT_EOF, "comment continues past end of file");
                continue;
            }

            Cursor += 2;
            continue;
        }

        if (Char != '\\')
            break;

        if (Cursor + 1 < Limit && Cursor[1] == '\n')
        {
            Line++;
            Cursor += 2;
            LineStart = Cursor;
        }
        else if (Cursor + 2 < Limit && Cursor[1] == '\r' && Cursor[2] == '\n')
        {
            Line++;
            Cursor += 3;
            LineStart = Cursor;
        }
        else
        {
            break;
        }
    }

    return SawLineBreak;
}

UINT
HcLexer::ScanFloat(
    _In_ const CHAR* Start,
    _Out_ double* Value)
{
    static _locale_t ClassicLocale = _create_locale(LC_NUMERIC, "C");
    const CHAR* Scan;
    BOOL WholeOnly = FALSE;
    std::string Copy;

    *Value = 0;
    if (Start < Limit && HcIsDigit(*Start))
    {
        Scan = Start + 1;
        while (Scan < Limit && HcIsDigit(*Scan))
            Scan++;

        if (Scan < Limit && *Scan == '.')
        {
            Scan++;
            while (Scan < Limit && HcIsDigit(*Scan))
                Scan++;
        }
        else
        {
            WholeOnly = TRUE;
        }
    }
    else
    {
        if (!(Start + 1 < Limit && *Start == '.' && HcIsDigit(Start[1])))
            return 0;

        Scan = Start + 2;
        while (Scan < Limit && HcIsDigit(*Scan))
            Scan++;
    }

    if (Scan + 1 < Limit && HcLower(*Scan) == 'e' && HcIsDigit(Scan[1]))
    {
        Scan += 2;
        while (Scan < Limit && HcIsDigit(*Scan))
            Scan++;
    }
    else if (Scan + 2 < Limit && HcLower(*Scan) == 'e' && (Scan[1] == '+' || Scan[1] == '-') && HcIsDigit(Scan[2]))
    {
        Scan += 3;
        while (Scan < Limit && HcIsDigit(*Scan))
            Scan++;
    }
    else if (*Scan == '#')
    {
        for (const auto& Special : HcSpecialFloats)
        {
            UINT Length = (UINT)strlen(Special.Spelling);
            float Narrow;

            if ((UINT64)(Limit - Start) >= Length && strncmp(Start, Special.Spelling, Length) == 0)
            {
                memcpy(&Narrow, &Special.Bits, sizeof(Narrow));
                *Value = Narrow;
                return Length;
            }
        }

        if (WholeOnly)
            return 0;
    }
    else if (WholeOnly)
    {
        return 0;
    }

    Copy.assign(Start, Scan - Start);
    *Value = _atof_l(Copy.c_str(), ClassicLocale);
    return (UINT)(Scan - Start);
}

UINT
HcLexer::ScanNumber(
    _In_ HcPreprocessor& Owner,
    _In_ UINT Flags,
    _Inout_ HC_PP_TOKEN& Token)
{
    const CHAR* Start = Cursor;
    const CHAR* Scan;
    double Real;
    UINT64 Whole = 0;
    UINT Length;
    BOOL Overflow = FALSE;
    BOOL Integer = TRUE;

    Length = ScanFloat(Start, &Real);
    if (Length != 0)
    {
        Integer = FALSE;
        Token.Kind = HcPpFloat;
        Token.Value = HcDoubleBits(Real);
        if (Start + Length < Limit)
        {
            switch (HcLower(Start[Length]))
            {
                case 'f':
                    Token.Kind = HcPpFloatF;
                    Length++;
                    break;
                case 'h':
                    Token.Kind = HcPpHalf;
                    Length++;
                    break;
                case 'l':
                    Token.Kind = HcPpDouble;
                    Length++;
                    break;
                default:
                    break;
            }
        }
    }
    else if (Start + 2 < Limit && Start[0] == '0' && Start[1] == 'x' && HcIsHexDigit(Start[2]))
    {
        for (Scan = Start + 2; Scan < Limit && HcIsHexDigit(*Scan); Scan++)
            Whole = Whole * 16 + HcHexValue(*Scan);

        Length = (UINT)(Scan - Start);
        Token.Value = Whole;
        if (Length > 18)
            Owner.LexError(*this, HC_ERROR_HEX_TRUNCATED, "hex value truncated to 64 bits");
        Token.Kind = Whole > MAXUINT ? HcPpUint64 : HcPpUint;
    }
    else if (*Start == '0')
    {
        for (Scan = Start + 1; Scan < Limit && *Scan >= '0' && *Scan <= '7'; Scan++)
        {
            if ((Whole & 0xE000000000000000ull) != 0)
                Overflow = TRUE;
            Whole = Whole * 8 + (*Scan - '0');
        }

        Length = (UINT)(Scan - Start);
        Token.Value = Whole;
        if (Overflow)
            Owner.LexError(*this, HC_ERROR_OCTAL_TRUNCATED, "octal value truncated to 64 bits");
        if (Whole > MAXUINT)
            Token.Kind = HcPpUint64;
        else
            Token.Kind = Whole != 0 ? HcPpUint : HcPpInt;
    }
    else if (HcIsDigit(*Start))
    {
        for (Scan = Start; Scan < Limit && HcIsDigit(*Scan); Scan++)
        {
            UINT64 Tens;

            if (Whole > 0x1999999999999999ull)
                Overflow = TRUE;
            Tens = Whole * 10;
            if (Tens + (*Scan - '0') < Tens)
                Overflow = TRUE;
            Whole = Tens + (*Scan - '0');
        }

        Length = (UINT)(Scan - Start);
        Token.Value = Whole;
        if (Overflow)
            Owner.LexError(*this, HC_ERROR_DECIMAL_TRUNCATED, "decimal value truncated to 64 bits");
        Token.Kind = Whole > MAXUINT ? HcPpInt64 : HcPpInt;
    }
    else
    {
        return 0;
    }

    if (Integer)
    {
        BOOL Unsigned = FALSE;
        BOOL Long = FALSE;
        BOOL Wide = FALSE;

        /* u, l and i64 may each appear once; l and i64 rule each other out */
        Scan = Start + Length;
        while (Scan < Limit)
        {
            CHAR Lower = HcLower(*Scan);

            if (!Unsigned && !Wide && Lower == 'u')
            {
                Unsigned = TRUE;
                Scan++;
            }
            else if (!Long && !Wide && Lower == 'l')
            {
                Long = TRUE;
                Scan++;
            }
            else if (!Long && !Wide && Lower == 'i' && Scan + 2 < Limit && Scan[1] == '6' && Scan[2] == '4')
            {
                Wide = TRUE;
                Scan += 3;
            }
            else
            {
                break;
            }
        }

        if (Wide)
            Token.Kind = Unsigned ? HcPpUint64 : HcPpInt64;
        else if (Unsigned)
            Token.Kind = HcPpUint;
        else if (Long)
            Token.Kind = HcPpInt;

        Length = (UINT)(Scan - Start);
    }

    /* Inside a macro body a number that runs into letters stays one token */
    if ((Flags & HC_LEX_MACRO_BODY) && Start + Length < Limit && HcIsNameChar(Start[Length]))
    {
        Token.Kind = HcPpBodyNumber;
        Token.Value = 0;
        Scan = Start + Length;
        while (Scan < Limit && (HcIsNameChar(*Scan) || *Scan == '.'))
            Scan++;
        Length = (UINT)(Scan - Start);
    }

    return Length;
}

UINT
HcLexer::ScanCharacter(
    _In_ HcPreprocessor& Owner,
    _In_ UINT Flags,
    _In_ const CHAR* Start,
    _Out_ UINT* Value)
{
    const CHAR* Scan;
    const CHAR* Stop;
    UINT Result = 0;

    *Value = 0;
    if (Start >= Limit)
        return 0;

    if (*Start != '\\' || (Flags & HC_LEX_DIRECTIVE))
    {
        *Value = (UINT)(INT)(signed char)*Start;
        return 1;
    }

    Scan = Start + 1;
    if (Scan >= Limit)
        Owner.LexError(*this, HC_ERROR_CHARACTER_EOF, "character continues past end of file");

    switch (*Scan)
    {
        case 'a': *Value = '\a'; return 2;
        case 'b': *Value = '\b'; return 2;
        case 'f': *Value = '\f'; return 2;
        case 'n': *Value = '\n'; return 2;
        case 'r': *Value = '\r'; return 2;
        case 't': *Value = '\t'; return 2;
        case 'v': *Value = '\v'; return 2;
        default:
            break;
    }

    if (*Scan >= '0' && *Scan <= '7')
    {
        Stop = Scan + 3 < Limit ? Scan + 3 : Limit;
        while (Scan < Stop && *Scan >= '0' && *Scan <= '7')
        {
            Result = Result * 8 + (*Scan - '0');
            Scan++;
        }

        *Value = Result;
        return (UINT)(Scan - Start);
    }

    if (*Scan == 'x' && Scan + 1 < Limit && HcIsHexDigit(Scan[1]))
    {
        for (Scan++; Scan < Limit && HcIsHexDigit(*Scan); Scan++)
            Result = Result * 16 + HcHexValue(*Scan);

        *Value = Result;
        return (UINT)(Scan - Start);
    }

    *Value = (UINT)(INT)(signed char)*Scan;
    return 2;
}

UINT
HcLexer::ScanString(
    _In_ HcPreprocessor& Owner,
    _In_ UINT Flags,
    _In_ const CHAR* Start,
    _Outptr_result_maybenull_ const std::string** Value)
{
    BOOL Raw = (Flags & HC_LEX_DIRECTIVE) != 0;
    const CHAR* Scan;
    const CHAR* End;
    std::string Text;
    CHAR Close;

    *Value = nullptr;
    if (Start >= Limit)
        return 0;

    if (*Start == '"')
        Close = '"';
    else if (*Start == '<' && (Flags & HC_LEX_ANGLE_STRING))
        Close = '>';
    else
        return 0;

    /* Find the end first, a backslash keeps the next character and splices move to the next line */
    Scan = Start + 1;
    while (Scan < Limit)
    {
        const CHAR* Last = Scan;

        if (*Scan == Close || *Scan == '\n')
            break;

        if (*Scan == '\\' && !Raw)
        {
            Last = Scan + 1;
            if (Scan + 1 < Limit)
            {
                if (Scan[1] == '\n')
                {
                    Line++;
                    LineStart = Scan + 2;
                }
                else if (Scan[1] == '\r' && Scan + 2 < Limit && Scan[2] == '\n')
                {
                    Line++;
                    LineStart = Scan + 3;
                    Last = Scan + 2;
                }
            }
        }

        Scan = Last + 1;
    }

    if (Scan < Limit)
    {
        if (*Scan == '\n')
            Owner.LexError(*this, HC_ERROR_STRING_EOL, "string continues past end of line");
    }
    else
    {
        Scan = Limit;
        Owner.LexError(*this, HC_ERROR_STRING_EOF, "string continues past end of file");
    }

    End = Scan;
    Scan = Start + 1;
    for (;;)
    {
        CHAR Code;
        const CHAR* Next;

        if (Scan + 1 < End)
        {
            while (*Scan == '\\' && !Raw)
            {
                if (Scan[1] == '\n')
                    Scan += 2;
                else if (Scan[1] == '\r' && Scan + 2 < End && Scan[2] == '\n')
                    Scan += 3;
                else
                    break;

                if (Scan + 1 >= End)
                    break;
            }
        }

        if (Scan >= End)
            break;

        if (*Scan != '\\' || Raw)
        {
            Text += *Scan++;
            continue;
        }

        Next = Scan + 1;
        if (Next >= Limit)
            Owner.LexError(*this, HC_ERROR_CHARACTER_EOF, "character continues past end of file");

        switch (*Next)
        {
            case 'a': Code = '\a'; Next++; break;
            case 'b': Code = '\b'; Next++; break;
            case 'f': Code = '\f'; Next++; break;
            case 'n': Code = '\n'; Next++; break;
            case 'r': Code = '\r'; Next++; break;
            case 't': Code = '\t'; Next++; break;
            case 'v': Code = '\v'; Next++; break;
            default:
                if (*Next >= '0' && *Next <= '7')
                {
                    const CHAR* Stop = Scan + 4 < Limit ? Scan + 4 : Limit;

                    Code = 0;
                    while (Next < Stop && *Next >= '0' && *Next <= '7')
                    {
                        Code = (CHAR)(Code * 8 + (*Next - '0'));
                        Next++;
                    }
                }
                else if (*Next == 'x' && Scan + 2 < Limit && HcIsHexDigit(Scan[2]))
                {
                    UINT Hex = 0;

                    for (Next = Scan + 2; Next < Limit && HcIsHexDigit(*Next); Next++)
                        Hex = Hex * 16 + HcHexValue(*Next);
                    Code = (CHAR)Hex;
                }
                else
                {
                    Code = *Next;
                    Next = Scan + 2;
                }
                break;
        }

        Text += Code;
        Scan = Next;
    }

    *Value = Owner.Keep(std::move(Text));
    return (UINT)(End - Start) + 1;
}

UINT
HcLexer::ScanIdentifier(
    _In_ const CHAR* Start) const
{
    const CHAR* Scan = Start;

    /* A leading :: and inner a::b scopes are part of the name */
    if (Start + 3 < Limit && Start[0] == ':' && Start[1] == ':')
        Scan = Start + 2;

    if (Scan >= Limit || !(HcIsAlpha(*Scan) || *Scan == '_'))
        return 0;

    for (;;)
    {
        const CHAR* After;

        Scan++;
        while (Scan < Limit && HcIsNameChar(*Scan))
            Scan++;

        After = Scan + 2;
        if (After > Limit || Scan[0] != ':' || Scan[1] != ':' || (After != Limit && !HcIsNameChar(*After)))
            break;

        Scan = After;
        if (After >= Limit)
            break;
    }

    return (UINT)(Scan - Start);
}

UINT
HcLexer::ScanPunctuator(
    _In_ const CHAR* Start,
    _Out_ UINT64* Value) const
{
    CHAR First = Start[0];
    CHAR Second;
    UINT Length = 1;

    if (Start + 1 < Limit)
    {
        Second = Start[1];
        if (First == '#' && (Second == '#' || Second == '@'))
        {
            Length = 2;
        }
        else if (First == Second)
        {
            switch (First)
            {
                case ':':
                case '&':
                case '+':
                case '-':
                case '=':
                case '|':
                    Length = 2;
                    break;
                case '.':
                    if (Start + 2 < Limit && Start[2] == '.')
                        Length = 3;
                    break;
                case '<':
                case '>':
                    Length = (Start + 2 < Limit && Start[2] == '=') ? 3 : 2;
                    break;
                default:
                    break;
            }
        }
        else if (Second == '=')
        {
            switch (First)
            {
                case '^':
                case '!':
                case '%':
                case '&':
                case '*':
                case '+':
                case '-':
                case '/':
                case '<':
                case '>':
                case '|':
                    Length = 2;
                    break;
                default:
                    break;
            }
        }
        else if (First == '-' && Second == '>')
        {
            Length = 2;
        }
    }

    *Value = 0;
    memcpy(Value, Start, Length);
    return Length;
}

HRESULT
HcLexer::Next(
    _In_ HcPreprocessor& Owner,
    _In_ UINT Flags,
    _Inout_ HC_PP_TOKEN& Token)
{
    UINT Length = 0;
    BOOL Spelled = FALSE;
    CHAR First;

    /* Line ends are placed where the blank run started; everything else after the blanks */
    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        Token.File = File;
        Token.FileIndex = FileIndex;
        Token.Line = Line;
        Token.EndLine = Line;
        TokenColumn = (UINT)(Cursor - LineStart);
        Token.Column = TokenColumn;
        Token.EndColumn = TokenColumn;

        if (Pass == 0 && SkipBlank(Owner, Flags))
        {
            Token.Kind = HcPpNewLine;
            Token.Text = Cursor;
            Token.Length = 0;
            return S_OK;
        }
    }

    if (Cursor >= Limit)
    {
        Token.Kind = HcPpEnd;
        Token.Text = Cursor;
        Token.Length = 0;
        return S_OK;
    }

    First = *Cursor;
    if (HcIsDigit(First) || First == '.')
    {
        Length = ScanNumber(Owner, Flags, Token);
        Spelled = Length != 0;
    }
    else if (First == '\'')
    {
        UINT Code;
        UINT Used;

        Token.Value = 0;
        Used = ScanCharacter(Owner, Flags, Cursor + 1, &Code);
        Token.Value = Code;
        if (Used != 0 && Cursor + 1 + Used < Limit && Cursor[1 + Used] == '\'')
        {
            Token.Kind = HcPpUint;
            Length = Used + 2;
            Spelled = TRUE;
        }
    }
    else if (First == '"')
    {
        Length = ScanString(Owner, Flags, Cursor, &Token.String);
        if (Length != 0)
        {
            Token.Kind = HcPpString;
            Token.Value = HC_POINTER_VALUE;
            Spelled = TRUE;
        }
    }
    else if ((Flags & HC_LEX_DIRECTIVE) && First == '<')
    {
        Length = ScanString(Owner, Flags, Cursor, &Token.String);
        if (Length != 0)
        {
            Token.Kind = HcPpAngleString;
            Token.Value = HC_POINTER_VALUE;
            Spelled = TRUE;
        }
    }
    else if (HcIsAlpha(First) || First == '_' ||
             (First == ':' && Cursor + 3 <= Limit && Cursor[1] == ':' && (HcIsAlpha(Cursor[2]) || Cursor[2] == '_')))
    {
        Length = ScanIdentifier(Cursor);
        if (Length != 0)
        {
            Token.Kind = HcPpIdentifier;
            Token.Name = Owner.Intern(Cursor, Length);
            Token.Value = HC_POINTER_VALUE;
            Spelled = TRUE;
        }
    }

    if (!Spelled)
    {
        Token.Kind = HcPpPunctuator;
        Length = ScanPunctuator(Cursor, &Token.Value);
    }

    Token.Text = Cursor;
    Token.Length = Length;
    Token.EndColumn = Token.Column + Length - 1;
    Cursor += Length;
    return S_OK;
}
