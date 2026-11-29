/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Compiler diagnostics and the error message blob
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "diag.hpp"

#include <cstdarg>
#include <cstdio>

#define HC_MESSAGE_LIMIT 4096
#define HC_ERROR_WARNING_PROMOTED 3129

std::string
HcFormatV(
    _In_z_ PCSTR Format,
    _In_ va_list Arguments)
{
    CHAR Buffer[HC_MESSAGE_LIMIT];
    int Length;

    Length = _vsnprintf_s(Buffer, sizeof(Buffer), _TRUNCATE, Format, Arguments);
    if (Length < 0)
        Length = (int)strlen(Buffer);

    return std::string(Buffer, (size_t)Length);
}

std::string
HcFormat(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;
    std::string Text;

    va_start(Arguments, Format);
    Text = HcFormatV(Format, Arguments);
    va_end(Arguments);
    return Text;
}

std::string
HcFormatFloat(
    _In_ double Value)
{
    UINT64 Bits;
    UINT64 Mantissa;
    PCSTR Sign;
    std::string Text;
    size_t Exponent;

    memcpy(&Bits, &Value, sizeof(Bits));
    Sign = (Bits >> 63) ? "-" : "";
    Mantissa = Bits & 0x000FFFFFFFFFFFFFull;
    if (((Bits >> 52) & 0x7FF) == 0x7FF)
    {
        if (Mantissa == 0)
            return std::string(Sign) + "1.#INF";
        if ((Bits >> 63) && Mantissa == 0x0008000000000000ull)
            return "-1.#IND";
        return std::string(Sign) + ((Mantissa & 0x0008000000000000ull) ? "1.#QNAN" : "1.#SNAN");
    }

    Text = HcFormat("%g", Value);
    Exponent = Text.find_first_of("eE");
    if (Exponent != std::string::npos && Exponent + 2 <= Text.size())
    {
        size_t Digits = Text.size() - (Exponent + 2);

        if (Digits < 3)
            Text.insert(Exponent + 2, 3 - Digits, '0');
    }

    return Text;
}

/* File names are kept as UTF-8 and shown in the ANSI code page */
static std::string
HcFileForDisplay(
    _In_ const std::string& Name)
{
    WCHAR Wide[260];
    CHAR Narrow[HC_MESSAGE_LIMIT];

    memset(Wide, 0, sizeof(Wide));
    MultiByteToWideChar(CP_UTF8, 0, Name.c_str(), -1, Wide, ARRAYSIZE(Wide));
    Wide[ARRAYSIZE(Wide) - 1] = 0;
    Narrow[0] = 0;
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, Wide, -1, Narrow, sizeof(Narrow), nullptr, nullptr);
    Narrow[sizeof(Narrow) - 1] = 0;
    return Narrow;
}

std::string
HcFormatLocation(
    _In_opt_ const HC_LOCATION* Where)
{
    std::string Text;
    UINT Line;

    if (Where == nullptr)
        return Text;

    if (Where->File != nullptr)
        Text = HcFileForDisplay(*Where->File);

    Line = Where->Line ? Where->Line : 1;
    if (!HcVersionColumnRanges() && Where->HasPoint)
        Text += HcFormat("(%u,%u): ", Where->PointLine ? Where->PointLine : 1, Where->PointColumn + 1);
    else if (HcVersionColumnRanges() && Where->Line == Where->EndLine && Where->Column != Where->EndColumn)
        Text += HcFormat("(%u,%u-%u): ", Line, Where->Column + 1, Where->EndColumn + 1);
    else
        Text += HcFormat("(%u,%u): ", Line, Where->Column + 1);

    return Text;
}

const std::string*
HcDiagnostics::InternFile(
    _In_ const std::string& Name)
{
    for (const auto& Known : Files)
    {
        if (*Known == Name)
            return Known.get();
    }

    Files.push_back(std::make_unique<std::string>(Name));
    return Files.back().get();
}

VOID
HcDiagnostics::Emit(
    _In_opt_ const HC_LOCATION* Where,
    _In_ UINT Number,
    _In_z_ PCSTR Kind,
    _In_z_ PCSTR Format,
    _In_ va_list Arguments)
{
    std::string Text = HcFormatLocation(Where);
    std::string Pattern = Format;
    size_t Help;

    if (Number != 0)
        Text += HcFormat("%s X%u: ", Kind, Number);

    /* Message texts may carry an extended help part after "<|" that is never shown */
    Help = Pattern.find("<|");
    if (Help != std::string::npos)
    {
        if (Help == 0)
            return;
        if (Pattern[Help - 1] == ' ')
            Help--;
        Pattern.resize(Help);
    }

    Text += HcFormatV(Pattern.c_str(), Arguments);
    Text += "\n";
    Messages.push_back(Text);
}

VOID
HcDiagnostics::ErrorV(
    _In_opt_ const HC_LOCATION* Where,
    _In_ UINT Number,
    _In_z_ PCSTR Format,
    _In_ va_list Arguments)
{
    ErrorCount++;
    Emit(Where, Number, "error", Format, Arguments);
}

VOID
HcDiagnostics::Error(
    _In_opt_ const HC_LOCATION* Where,
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    ErrorV(Where, Number, Format, Arguments);
    va_end(Arguments);
}

VOID
HcDiagnostics::WarningV(
    _In_opt_ const HC_LOCATION* Where,
    _In_ UINT Number,
    _In_z_ PCSTR Format,
    _In_ va_list Arguments)
{
    UINT& Flags = WarningFlags(Number);
    UINT Level = Flags & HC_WARNING_LEVEL_MASK;

    /* Any number with flags left, even a disabled one that already fired, turns into an error */
    if (WarningsAreErrors && Flags != 0)
    {
        if (ErrorCount == 0)
        {
            Error(Where, HC_ERROR_WARNING_PROMOTED, "warning treated as error");
            PromotedCount++;
        }

        ErrorCount++;
        PromotedCount++;
        Emit(Where, Number, "error", Format, Arguments);
        return;
    }

    if (Level == HC_WARNING_LEVEL_ERROR)
    {
        ErrorCount++;
        PromotedCount++;
        Emit(Where, Number, "error", Format, Arguments);
        return;
    }

    /* Only level 1 warnings are shown */
    if (Level == 0 || Level > 1)
        return;
    if ((Flags & (HC_WARNING_ONCE | HC_WARNING_REPORTED)) == (HC_WARNING_ONCE | HC_WARNING_REPORTED))
        return;

    Flags |= HC_WARNING_REPORTED;
    WarningCount++;
    Emit(Where, Number, "warning", Format, Arguments);
}

VOID
HcDiagnostics::Warning(
    _In_opt_ const HC_LOCATION* Where,
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    WarningV(Where, Number, Format, Arguments);
    va_end(Arguments);
}

VOID
HcDiagnostics::SetWarningState(
    _In_ UINT Number,
    _In_ HC_WARNING_STATE State)
{
    switch (State)
    {
        case HcWarningDisabled:
            ApplyWarningSpec(Number, HC_WARNING_SPEC_DISABLE);
            break;
        case HcWarningOnce:
            ApplyWarningSpec(Number, HC_WARNING_SPEC_ONCE);
            break;
        case HcWarningError:
            ApplyWarningSpec(Number, HC_WARNING_SPEC_ERROR);
            break;
        default:
            ApplyWarningSpec(Number, HC_WARNING_SPEC_DEFAULT);
            break;
    }
}

UINT&
HcDiagnostics::WarningFlags(
    _In_ UINT Number)
{
    /* Numbers start out at level 1 the first time anything looks at them */
    return WarningStates.try_emplace(Number, 1u).first->second;
}

VOID
HcDiagnostics::ApplyWarningSpec(
    _In_ UINT Number,
    _In_ UINT Spec)
{
    UINT& Flags = WarningFlags(Number);

    if (Spec == HC_WARNING_SPEC_DEFAULT)
        Flags = (Flags & HC_WARNING_REPORTED) | 1;
    else if (Spec == HC_WARNING_SPEC_ONCE)
        Flags |= HC_WARNING_ONCE;
    else
        Flags = (Flags & ~HC_WARNING_LEVEL_MASK) | (Spec & HC_WARNING_LEVEL_MASK);
}

VOID
HcDiagnostics::AddRaw(
    _In_ const std::string& Text)
{
    /* Empty text adds nothing, so a blob is only made when there is something in it */
    if (!Text.empty())
        Messages.push_back(Text);
}

VOID
HcDiagnostics::PushWarningStates(VOID)
{
    SavedStates.push_back(WarningStates);
}

VOID
HcDiagnostics::PopWarningStates(VOID)
{
    if (SavedStates.empty())
        return;

    WarningStates = SavedStates.back();
    SavedStates.pop_back();
}

std::string
HcDiagnostics::GetText(VOID) const
{
    std::string Text;

    for (const std::string& Message : Messages)
        Text += Message;

    return Text;
}

HRESULT
HcDiagnostics::ToBlob(
    _Outptr_result_maybenull_ ID3DBlob** Blob) const
{
    std::string Text;

    *Blob = nullptr;
    if (Messages.empty())
        return S_OK;

    Text = GetText();
    return HcCreateBlobFrom(Text.c_str(), Text.size() + 1, Blob);
}
