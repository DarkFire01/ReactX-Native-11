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
    /* Tokens the compiler skips: <...> strings and numbers run into letters inside macro bodies */
    HcTokenOther,
};

/* Literal classes the lexer tells apart; the compiler drops HcLiteralInt64 and HcLiteralUint64 */
enum HC_LITERAL
{
    HcLiteralNone,
    HcLiteralIntPlain,
    HcLiteralInt,
    HcLiteralUint,
    HcLiteralInt64,
    HcLiteralUint64,
    HcLiteralFloat,
    HcLiteralHalf,
    HcLiteralFloatF,
    HcLiteralDouble,
};

enum HC_PRAGMA_KIND
{
    HcPragmaNone,
    HcPragmaPackMatrix,
    HcPragmaWarning,
    HcPragmaDef,
    HcPragmaRuleDisable,
    HcPragmaMessage,
    HcPragmaFeature,
    HcPragmaUnknown,
};

struct HC_TOKEN
{
    HC_TOKEN_KIND Kind = HcTokenEnd;
    /* Spelling as written; for strings the quotes are kept */
    std::string Text;
    HC_LOCATION Location;
    HC_LITERAL Literal = HcLiteralNone;
    UINT64 IntValue = 0;
    double FloatValue = 0;
    /* Strings with escapes resolved */
    std::string StringValue;
    HC_PRAGMA_KIND Pragma = HcPragmaNone;
    /* For pack_matrix pragmas the mode that is in effect afterwards */
    UINT PragmaValue = 0;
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

/* Source name D3DCompile passes down, a NULL name becomes Shader@0x<source pointer> */
std::string
HcCompileSourceName(
    _In_opt_ LPCVOID Source,
    _In_opt_z_ PCSTR SourceName);

/* How messages show the top level source: the full path of the name, "<memory>" when there is none */
std::string
HcSourceDisplayName(
    _In_opt_z_ PCSTR SourceName);

/* Reads a file the way D3DCompileFromFile does and returns the UTF-8 name it compiles it under */
HRESULT
HcReadSourceFile(
    _In_z_ LPCWSTR FileName,
    _Out_ std::string& SourceName,
    _Outptr_ ID3DBlob** Contents);
