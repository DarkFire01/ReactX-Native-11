/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL preprocessor and lexer internals
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "token.hpp"

#include <deque>
#include <unordered_set>

/* Returned when a shader had errors, D3DCompile uses the same code */
#define HC_E_COMPILE_FAILED ((HRESULT)0x88760B59L)

/* Lexer modes */
#define HC_LEX_HLSL 0x01
#define HC_LEX_DIRECTIVE 0x04
#define HC_LEX_ANGLE_STRING 0x08
#define HC_LEX_MACRO_BODY 0x10

/* #pragma pack_matrix modes */
#define HC_PACK_MATRIX_DEFAULT 0
#define HC_PACK_MATRIX_ROW 1024
#define HC_PACK_MATRIX_COLUMN 2048

/* Identifiers and strings carry a pointer there, so its low bytes are never zero */
#define HC_POINTER_VALUE 0xFFFFFFFFFFFFFFFFull

/* Deepest #include chain, the top level source counts */
#define HC_INCLUDE_DEPTH_LIMIT 32

enum HC_PP_KIND
{
    HcPpVersion,
    HcPpPunctuator,
    HcPpIntLiteral,
    HcPpInt,
    HcPpUint,
    HcPpInt64,
    HcPpUint64,
    HcPpFloat,
    HcPpHalf,
    HcPpFloatF,
    HcPpDouble,
    HcPpIdentifier,
    HcPpString,
    HcPpAngleString,
    HcPpBodyNumber,
    HcPpNewLine,
    HcPpEnd,
};

/* Token as the preprocessor moves it around; Text may be null for tokens that were never spelled */
struct HC_PP_TOKEN
{
    HC_PP_KIND Kind = HcPpEnd;
    /* Integer value, float bits or punctuator characters; line ends keep what was there before */
    UINT64 Value = 0;
    const std::string* Name = nullptr;
    const std::string* String = nullptr;
    const std::string* File = nullptr;
    INT FileIndex = 0;
    UINT Line = 0;
    UINT Column = 0;
    UINT EndLine = 0;
    UINT EndColumn = 0;
    const CHAR* Text = nullptr;
    UINT Length = 0;
};

class HcPreprocessor;

class HcLexer
{
public:
    VOID Reset(_In_reads_bytes_opt_(Size) const CHAR* Data, _In_ UINT Size, _In_opt_ const std::string* FileName,
               _In_ INT Index, _In_ UINT FirstLine);
    HRESULT Next(_In_ HcPreprocessor& Owner, _In_ UINT Flags, _Inout_ HC_PP_TOKEN& Token);
    BOOL SkipLine(VOID);
    HC_LOCATION ErrorLocation(VOID) const;

    const CHAR* Cursor = nullptr;
    const CHAR* LineStart = nullptr;
    const CHAR* Limit = nullptr;
    const std::string* File = nullptr;
    INT FileIndex = 0;
    UINT Line = 1;
    UINT TokenColumn = 0;

private:
    BOOL SkipBlank(_In_ HcPreprocessor& Owner);
    UINT ScanNumber(_In_ HcPreprocessor& Owner, _In_ UINT Flags, _Inout_ HC_PP_TOKEN& Token);
    UINT ScanFloat(_In_ const CHAR* Start, _Out_ double* Value);
    UINT ScanCharacter(_In_ HcPreprocessor& Owner, _In_ UINT Flags, _In_ const CHAR* Start, _Out_ UINT* Value);
    UINT ScanString(_In_ HcPreprocessor& Owner, _In_ UINT Flags, _In_ const CHAR* Start,
                    _Outptr_result_maybenull_ const std::string** Value);
    UINT ScanIdentifier(_In_ const CHAR* Start) const;
    UINT ScanPunctuator(_In_ const CHAR* Start, _Out_ UINT64* Value) const;
};

struct HC_PP_MACRO
{
    std::string Name;
    BOOL FunctionLike = FALSE;
    BOOL FromApi = FALSE;
    std::vector<const std::string*> Params;
    std::vector<HC_PP_TOKEN> Body;
    UINT Visit = 0;
    UINT Clean = 0;
};

struct HC_PP_CONDITION
{
    BOOL Taken;
    BOOL ParentActive;
    BOOL SeenElse;
};

/* One #include level, the top level source, or a name that #line switched to */
struct HC_PP_SOURCE
{
    std::string Name;
    std::string Path;
    std::string Data;
    BOOL HasData = FALSE;
    UINT Index = 0;
    HcLexer Lexer;
    std::vector<HC_PP_CONDITION> Conditions;
    HC_PP_SOURCE* Parent = nullptr;
    ID3DInclude* Handler = nullptr;
    LPCVOID HandlerData = nullptr;
    UINT HandlerSize = 0;
};

struct HC_PRAGMA_DEF
{
    const std::string* Target;
    const std::string* Register;
    double Values[4];
};

struct HC_PRAGMA_RULE
{
    INT Number;
    const std::string* Text;
};

class HcFileInclude;

class HcPreprocessor
{
public:
    explicit HcPreprocessor(_Inout_ HcDiagnostics& Diagnostics);
    ~HcPreprocessor(VOID);
    HcPreprocessor(const HcPreprocessor&) = delete;
    HcPreprocessor& operator=(const HcPreprocessor&) = delete;

    HRESULT Initialize(_In_ const HC_PREPROCESS_INPUT& Input);

    /* Next token for the parser; line ends are dropped and pragmas show up where they were */
    HRESULT Next(_Out_ HC_TOKEN& Token);

    /* Next token including line ends, the way D3DPreprocess walks the source */
    HRESULT NextRaw(_Out_ HC_PP_TOKEN& Token);

    /* Reads on to the end like the compiler does once parsing stops */
    HRESULT Finish(VOID);

    UINT GetPackMatrix(VOID) const { return PackMatrix; }
    BOOL TakePragmaSeen(VOID);
    const std::vector<HC_PRAGMA_DEF>& GetPragmaDefs(VOID) const { return PragmaDefs; }
    const HC_PRAGMA_RULE* GetNewestRule(VOID) const { return Rules.empty() ? nullptr : &Rules.back(); }
    BOOL GetLegacyLocalResourceArrays(VOID) const { return LegacyResourceArrays; }
    VOID SetLocalDeclarationSeen(VOID) { LocalDeclarationSeen = TRUE; }
    HcDiagnostics& GetDiagnostics(VOID) { return Diag; }

    /* Every source in the order it was opened, #line names included; Index is the file number */
    const std::vector<std::unique_ptr<HC_PP_SOURCE>>& GetSources(VOID) const { return Sources; }
    const std::map<std::string, HC_PP_MACRO>& GetMacros(VOID) const { return Macros; }

    /* Helpers the lexer and directives share */
    const std::string* Intern(_In_reads_(Length) const CHAR* Text, _In_ UINT Length);
    const std::string* Keep(_In_ std::string Text);
    VOID LexError(_In_ const HcLexer& Lexer, _In_ UINT Number, _In_z_ PCSTR Message);
    VOID ErrorAt(_In_ const HC_PP_TOKEN& Token, _In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    VOID WarningAt(_In_ const HC_PP_TOKEN& Token, _In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format,
                   ...);

private:
    friend class HcDirective;

    HRESULT LoadSource(_Inout_ HC_PP_SOURCE& Source, _In_ const std::string& Name, _In_ const std::string& Path,
                       _In_reads_bytes_opt_(Size) const void* Data, _In_ UINT Size);
    HRESULT AddPredefinedMacros(VOID);
    HRESULT AddApiMacros(_In_opt_ const D3D_SHADER_MACRO* Defines);
    VOID ReleaseSource(_Inout_ HC_PP_SOURCE& Source);

    HRESULT Fetch(_Inout_ HC_PP_TOKEN& Token);
    VOID RunDirective(VOID);
    VOID ReportSyntax(VOID);
    VOID ReportUnexpected(_In_ const HC_PP_TOKEN& Token);
    HC_PP_MACRO* FindMacro(_In_ const std::string& Name);
    BOOL ReachesCycle(_Inout_ HC_PP_MACRO& Macro);
    BOOL ExpandMacro(_In_ const HC_PP_TOKEN& NameToken, _In_ const HC_PP_MACRO& Macro);
    BOOL CollectArguments(_In_ const HC_PP_TOKEN& NameToken, _Inout_ HC_PP_TOKEN& Spot,
                          _Out_ std::vector<std::vector<HC_PP_TOKEN>>& Arguments);
    HC_PP_TOKEN Quote(_In_ const std::vector<HC_PP_TOKEN>& Pieces, _In_ const HC_PP_TOKEN& Hash, _In_ BOOL Character);
    VOID Paste(_Inout_ std::vector<HC_PP_TOKEN>& List, _In_ const HC_PP_TOKEN& Spot);
    HRESULT DefineMacro(_In_ const std::string& Name, _In_ BOOL FromDirective, _In_ BOOL FromApi);
    BOOL SameDefinition(_In_ const HC_PP_MACRO& Left, _In_ const HC_PP_MACRO& Right) const;
    VOID QuoteName(_Inout_ HC_PP_TOKEN& Token, _In_ const std::string& Name);
    VOID ConvertToken(_In_ const HC_PP_TOKEN& Source, _Out_ HC_TOKEN& Token);
    HC_LOCATION LocationOf(_In_ const HC_PP_TOKEN& Token) const;

    HcDiagnostics& Diag;
    std::unordered_set<std::string> Names;
    std::deque<std::string> Texts;
    std::vector<std::unique_ptr<HC_PP_SOURCE>> Sources;
    std::map<std::string, HC_PP_MACRO> Macros;
    std::deque<HC_PP_TOKEN> Pending;
    HC_PP_SOURCE* Current = nullptr;
    HcLexer* Lexer = nullptr;
    HC_PP_TOKEN Scratch;
    ID3DInclude* Include = nullptr;
    HcFileInclude* OwnedInclude = nullptr;
    UINT LexFlags = HC_LEX_HLSL;
    UINT VisitMark = 0;

    BOOL AtLineStart = TRUE;
    BOOL DirectiveFailed = FALSE;
    BOOL Fatal = FALSE;
    BOOL FirstWord = TRUE;
    BOOL Active = TRUE;
    BOOL NextActive = FALSE;
    BOOL ExpandNames = FALSE;

    UINT PackMatrix = HC_PACK_MATRIX_DEFAULT;
    BOOL PragmaSeen = FALSE;
    std::vector<HC_PRAGMA_DEF> PragmaDefs;
    std::vector<HC_PRAGMA_RULE> Rules;
    BOOL LegacyResourceArrays = FALSE;
    BOOL LocalDeclarationSeen = FALSE;

    /* Tokens Next has not handed out yet; pragmas land here while their directive runs */
    std::vector<HC_TOKEN> PragmaQueue;
    std::map<const std::string*, const std::string*> DiagFiles;
};

/* GetFullPathNameA of a name the way the top level source is shown in messages */
std::string
HcFullSourcePath(
    _In_z_ PCSTR Name);

/* A file name in quotes the way __FILE__ and #line spell it */
std::string
HcQuotedFileName(
    _In_z_ PCSTR Name);

/* The standard include handler D3D_COMPILE_STANDARD_FILE_INCLUDE stands for */
class HcFileInclude final : public ID3DInclude
{
public:
    HRESULT Initialize(_In_opt_z_ PCSTR SourceName);

    STDMETHOD(Open)(_In_ D3D_INCLUDE_TYPE IncludeType, _In_z_ LPCSTR pFileName, _In_opt_ LPCVOID pParentData,
                    _Outptr_result_bytebuffer_(*pBytes) LPCVOID* ppData, _Out_ UINT* pBytes) override;
    STDMETHOD(Close)(_In_ LPCVOID pData) override;

private:
    WCHAR Directory[MAX_PATH] = {};
};
