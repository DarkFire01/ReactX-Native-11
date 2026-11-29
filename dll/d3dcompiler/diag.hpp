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
    /* The token versions before d3dcompiler_47 point at: an operator, a member name, an index or a cast type */
    BOOL HasPoint = FALSE;
    UINT PointLine = 0;
    UINT PointColumn = 0;
};

/* How a #pragma warning directive changed one warning number */
enum HC_WARNING_STATE
{
    HcWarningDefault,
    HcWarningDisabled,
    HcWarningOnce,
    HcWarningError,
};

/* Per number warning flags: a level in the low bits, then once and already reported */
#define HC_WARNING_LEVEL_MASK 0x0F
#define HC_WARNING_LEVEL_ERROR 0x0F
#define HC_WARNING_ONCE 0x10
#define HC_WARNING_REPORTED 0x20

/* What #pragma warning can ask for besides a level from 1 to 4 */
#define HC_WARNING_SPEC_DISABLE 0
#define HC_WARNING_SPEC_ERROR 15
#define HC_WARNING_SPEC_ONCE 16
#define HC_WARNING_SPEC_DEFAULT 255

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
    VOID AddRaw(_In_ const std::string& Text);

    VOID SetWarningState(_In_ UINT Number, _In_ HC_WARNING_STATE State);
    VOID PushWarningStates(VOID);
    VOID PopWarningStates(VOID);

    /* Applies one number of a #pragma warning, Spec is a level or one of HC_WARNING_SPEC_* */
    VOID ApplyWarningSpec(_In_ UINT Number, _In_ UINT Spec);

    /* Flags for every number a pragma or a warning touched, ordered by number */
    const std::map<UINT, UINT>& GetWarningTable(VOID) const { return WarningStates; }

    UINT GetErrorCount(VOID) const { return ErrorCount; }
    /* Errors that did not come from warnings turned into errors */
    UINT GetRealErrorCount(VOID) const { return ErrorCount - PromotedCount; }
    UINT GetWarningCount(VOID) const { return WarningCount; }
    BOOL HasMessages(VOID) const { return !Messages.empty(); }

    /* Joins every message into a NUL terminated blob, or stores NULL when there are none */
    HRESULT ToBlob(_Outptr_result_maybenull_ ID3DBlob** Blob) const;
    std::string GetText(VOID) const;

private:
    VOID Emit(_In_opt_ const HC_LOCATION* Where, _In_ UINT Number, _In_z_ PCSTR Kind, _In_z_ PCSTR Format,
              _In_ va_list Arguments);
    UINT& WarningFlags(_In_ UINT Number);

    std::vector<std::string> Messages;
    std::vector<std::unique_ptr<std::string>> Files;
    std::map<UINT, UINT> WarningStates;
    std::vector<std::map<UINT, UINT>> SavedStates;
    UINT ErrorCount = 0;
    UINT WarningCount = 0;
    UINT PromotedCount = 0;
    BOOL WarningsAreErrors = FALSE;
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

/* %g the way the system C runtime prints it: three digit exponents and 1.#INF style specials */
std::string
HcFormatFloat(
    _In_ double Value);
