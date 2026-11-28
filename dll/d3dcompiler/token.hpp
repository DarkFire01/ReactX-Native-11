/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tokens the preprocessor hands to the HLSL parser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "diag.hpp"

enum HC_TOKEN_KIND
{
    HcTokenEnd,
    HcTokenIdentifier,
    HcTokenInteger,
    HcTokenFloat,
    HcTokenString,
    HcTokenPunctuator,
    /* Body of a #pragma the parser acts on, in source order (pack_matrix, warning, def and others) */
    HcTokenPragma,
};

struct HC_TOKEN
{
    HC_TOKEN_KIND Kind = HcTokenEnd;
    /* Spelling as written; for strings the quotes are kept */
    std::string Text;
    HC_LOCATION Location;
};

/* What a compile or preprocess call hands the preprocessor */
struct HC_PREPROCESS_INPUT
{
    const void* Source = nullptr;
    SIZE_T SourceSize = 0;
    PCSTR SourceName = nullptr;
    const D3D_SHADER_MACRO* Defines = nullptr;
    ID3DInclude* Include = nullptr;
    UINT Flags1 = 0;
};

/* Expands the source into tokens; errors and warnings go to Diag */
HRESULT
HcPreprocessToTokens(
    _In_ const HC_PREPROCESS_INPUT& Input,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<HC_TOKEN>& Tokens);
