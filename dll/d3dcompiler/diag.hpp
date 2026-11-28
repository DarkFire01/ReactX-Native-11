/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Compiler diagnostics and the error message blob
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "precomp.hpp"

#include <map>
#include <memory>

/* A source range; Line is 1 based, columns are 0 based like the compiler keeps them */
struct HC_LOCATION
{
    const std::string* File = nullptr;
    UINT Line = 0;
    UINT Column = 0;
    UINT EndLine = 0;
    UINT EndColumn = 0;
};

/* How a #pragma warning directive changed one warning number */
enum HC_WARNING_STATE
{
    HcWarningDefault,
    HcWarningDisabled,
    HcWarningOnce,
    HcWarningError,
};

class HcDiagnostics
{
public:
    VOID SetWarningsAreErrors(_In_ BOOL Enable) { WarningsAreErrors = Enable; }

    /* Keeps file name strings alive for as long as the diagnostics object */
    const std::string* InternFile(_In_ const std::string& Name);

    VOID Error(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    VOID ErrorV(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ PCSTR Format, _In_ va_list Arguments);
    VOID Warning(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    VOID WarningV(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ PCSTR Format, _In_ va_list Arguments);

    /* Appends text that is already formatted, newline included */
    VOID AddRaw(_In_ const std::string& Text) { Messages.push_back(Text); }

    VOID SetWarningState(_In_ UINT Number, _In_ HC_WARNING_STATE State);
    VOID PushWarningStates(VOID);
    VOID PopWarningStates(VOID);

    UINT GetErrorCount(VOID) const { return ErrorCount; }
    UINT GetWarningCount(VOID) const { return WarningCount; }
    BOOL HasMessages(VOID) const { return !Messages.empty(); }

    /* Joins every message into a NUL terminated blob, or stores NULL when there are none */
    HRESULT ToBlob(_Outptr_result_maybenull_ ID3DBlob** Blob) const;
    std::string GetText(VOID) const;

private:
    VOID Emit(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ PCSTR Kind, _In_z_ PCSTR Format,
              _In_ va_list Arguments);

    std::vector<std::string> Messages;
    std::vector<std::unique_ptr<std::string>> Files;
    std::map<UINT, HC_WARNING_STATE> WarningStates;
    std::vector<std::map<UINT, HC_WARNING_STATE>> SavedStates;
    std::map<UINT, BOOL> WarnedOnce;
    UINT ErrorCount = 0;
    UINT WarningCount = 0;
    BOOL WarningsAreErrors = FALSE;
    BOOL ReportedPromotion = FALSE;
};

std::string
HcFormatLocation(
    _In_opt_ const HC_LOCATION* Where);

std::string
HcFormatV(
    _In_z_ PCSTR Format,
    _In_ va_list Arguments);

std::string
HcFormat(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);
