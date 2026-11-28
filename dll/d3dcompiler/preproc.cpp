/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL preprocessor: sources, macros and the token pump
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "preproc.hpp"

#include <cstdarg>

#define HC_ERROR_UNEXPECTED_EOF 1502
#define HC_ERROR_TRAILING_TOKENS 1501
#define HC_ERROR_DUPLICATE_PARAMETER 1511
#define HC_ERROR_MACRO_EOF 1515
#define HC_ERROR_MACRO_ARGUMENTS 1516
#define HC_ERROR_MALFORMED_FULL_PATH 1521
#define HC_ERROR_SYNTAX 1500
#define HC_WARNING_REDEFINITION 1519

#define HC_FULL_PATH_DIRECTIVE "#hlsl_full_path"

static BOOL
HcIsPunctuator(
    _In_ const HC_PP_TOKEN& Token,
    _In_z_ PCSTR Spelling)
{
    UINT64 Expected = 0;

    memcpy(&Expected, Spelling, strlen(Spelling));
    return Token.Kind == HcPpPunctuator && (Token.Value & 0xFFFFFFFF) == Expected;
}

static VOID
HcMoveTo(
    _Inout_ HC_PP_TOKEN& Token,
    _In_ const HC_PP_TOKEN& Where)
{
    Token.File = Where.File;
    Token.FileIndex = Where.FileIndex;
    Token.Line = Where.Line;
    Token.Column = Where.Column;
    Token.EndLine = Where.EndLine;
    Token.EndColumn = Where.EndColumn;
}

/*
 * Quotes a file name; backslashes are doubled unless the name already looks escaped.
 * Room is always made for doubling, so undoubled backslashes leave NUL bytes at the end.
 */
static std::string
HcQuoteFileName(
    _In_z_ PCSTR Name,
    _In_ BOOL KeepPadding)
{
    std::string Quoted(1, '"');
    BOOL Double = FALSE;
    UINT Padding = 0;
    PCSTR Slash;

    if (Name[0] == '\\')
    {
        Double = Name[1] == '\\' && Name[2] != 0 && Name[2] != '\\';
    }
    else
    {
        Slash = strchr(Name, '\\');
        if (Slash != nullptr)
            Double = Slash[1] != '\\';
    }

    for (PCSTR Scan = Name; *Scan != 0; Scan++)
    {
        if (*Scan == '\t' || *Scan == '\n' || *Scan == '\r' || (*Scan == '\\' && Double))
            Quoted += '\\';
        else if (*Scan == '\\')
            Padding++;
        Quoted += *Scan;
    }

    Quoted += '"';
    if (KeepPadding)
        Quoted.append(Padding, '\0');
    return Quoted;
}

std::string
HcQuotedFileName(
    _In_z_ PCSTR Name)
{
    return HcQuoteFileName(Name, FALSE);
}

HcPreprocessor::HcPreprocessor(
    _Inout_ HcDiagnostics& Diagnostics)
    : Diag(Diagnostics)
{
}

HcPreprocessor::~HcPreprocessor(VOID)
{
    for (auto& Source : Sources)
        ReleaseSource(*Source);

    delete OwnedInclude;
}

const std::string*
HcPreprocessor::Intern(
    _In_reads_(Length) const CHAR* Text,
    _In_ UINT Length)
{
    return &*Names.emplace(Text, Length).first;
}

const std::string*
HcPreprocessor::Keep(
    _In_ std::string Text)
{
    Texts.push_back(std::move(Text));
    return &Texts.back();
}

HC_LOCATION
HcPreprocessor::LocationOf(
    _In_ const HC_PP_TOKEN& Token) const
{
    HC_LOCATION Where;

    Where.File = Token.File;
    Where.Line = Token.Line;
    Where.Column = Token.Column;
    Where.EndLine = Token.EndLine;
    Where.EndColumn = Token.EndColumn;
    return Where;
}

VOID
HcPreprocessor::LexError(
    _In_ const HcLexer& Source,
    _In_ UINT Number,
    _In_z_ PCSTR Message)
{
    HC_LOCATION Where = Source.ErrorLocation();

    Diag.Error(&Where, Number, "%s", Message);
}

VOID
HcPreprocessor::ErrorAt(
    _In_ const HC_PP_TOKEN& Token,
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    HC_LOCATION Where = LocationOf(Token);
    va_list Arguments;

    va_start(Arguments, Format);
    Diag.ErrorV(&Where, Number, Format, Arguments);
    va_end(Arguments);
}

VOID
HcPreprocessor::WarningAt(
    _In_ const HC_PP_TOKEN& Token,
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    HC_LOCATION Where = LocationOf(Token);
    va_list Arguments;

    va_start(Arguments, Format);
    Diag.WarningV(&Where, Number, Format, Arguments);
    va_end(Arguments);
}

VOID
HcPreprocessor::ReleaseSource(
    _Inout_ HC_PP_SOURCE& Source)
{
    if (Source.Handler != nullptr && Source.HandlerData != nullptr)
    {
        Source.Handler->Close(Source.HandlerData);
        Source.HandlerData = nullptr;
    }
}

/* Copies the text, sets up the lexer and honors a #hlsl_full_path header */
HRESULT
HcPreprocessor::LoadSource(
    _Inout_ HC_PP_SOURCE& Source,
    _In_ const std::string& Name,
    _In_ const std::string& Path,
    _In_reads_bytes_opt_(Size) const void* Data,
    _In_ UINT Size)
{
    HcLexer& Reader = Source.Lexer;
    HC_PP_TOKEN Token;
    const CHAR* Text;
    BOOL Good = FALSE;

    Source.Name = Name;
    Source.Path = Path;
    Source.Index = (UINT)Sources.size();
    if (Size == 0 || Data == nullptr)
    {
        /* Nothing to read: the lexer is left without a file, so its end has no name */
        Reader.Reset(nullptr, 0, nullptr, -1, 1);
        return S_OK;
    }

    Source.Data.assign(static_cast<const CHAR*>(Data), Size);
    Source.HasData = TRUE;
    Text = Source.Data.c_str();
    Reader.Reset(Text, Size, &Source.Path, (INT)Source.Index, 1);

    if (Size <= strlen(HC_FULL_PATH_DIRECTIVE) || memcmp(Text, HC_FULL_PATH_DIRECTIVE, strlen(HC_FULL_PATH_DIRECTIVE)) != 0)
        return S_OK;
    if (Text[strlen(HC_FULL_PATH_DIRECTIVE)] != ' ' && Text[strlen(HC_FULL_PATH_DIRECTIVE)] != '\t')
        return S_OK;

    /* #hlsl_full_path "name as given" "path to show"; the line after it stays line 1 */
    Reader.Next(*this, HC_LEX_HLSL | HC_LEX_DIRECTIVE, Token);
    if (HcIsPunctuator(Token, "#"))
    {
        Reader.Next(*this, HC_LEX_HLSL | HC_LEX_DIRECTIVE, Token);
        if (Token.Kind == HcPpIdentifier && *Token.Name == "hlsl_full_path")
        {
            Reader.Next(*this, HC_LEX_HLSL | HC_LEX_DIRECTIVE, Token);
            if (Token.Kind == HcPpString && strcmp(Token.String->c_str(), Name.c_str()) == 0)
            {
                Reader.Next(*this, HC_LEX_HLSL | HC_LEX_DIRECTIVE, Token);
                Good = Token.Kind == HcPpString && Reader.Cursor < Reader.Limit && *Reader.Cursor == '\n';
            }
        }
    }

    if (!Good)
    {
        Token.Line = 1;
        Token.Column = 0;
        Token.EndLine = 1;
        Token.EndColumn = 0;
        ErrorAt(Token, HC_ERROR_MALFORMED_FULL_PATH, "malformed #hlsl_full_path");
        return E_FAIL;
    }

    Source.Path = Token.String->c_str();
    Reader.File = &Source.Path;
    Reader.Cursor++;
    Reader.LineStart = Reader.Cursor;
    return S_OK;
}

HRESULT
HcPreprocessor::AddPredefinedMacros(VOID)
{
    static const PCSTR EmptyNames[] = { "DIRECT3D", "D3DX", "D3D10_COMPILER" };
    static const struct
    {
        PCSTR Name;
        UINT Value;
    } Versions[] =
    {
        { "HLSL_VERSION", 2 },
        { "D3DX_VERSION", 2607 },
    };

    for (PCSTR Name : EmptyNames)
    {
        HC_PP_MACRO& Macro = Macros[Name];

        Macro.Name = Name;
    }

    /* The version numbers have no spelling, D3DPreprocess prints them in hex */
    for (const auto& Version : Versions)
    {
        HC_PP_MACRO& Macro = Macros[Version.Name];
        HC_PP_TOKEN Token;

        Token.Kind = HcPpIntLiteral;
        Token.Value = Version.Value;
        Macro.Name = Version.Name;
        Macro.Body.push_back(Token);
    }

    return S_OK;
}

HRESULT
HcPreprocessor::AddApiMacros(
    _In_opt_ const D3D_SHADER_MACRO* Defines)
{
    HcLexer Definition;
    HcLexer* Saved = Lexer;
    HRESULT hr = S_OK;

    if (Defines == nullptr)
        return S_OK;

    /* Each definition is read like the rest of a #define line, from a lexer with no file */
    Lexer = &Definition;
    for (const D3D_SHADER_MACRO* Define = Defines; Define->Name != nullptr; Define++)
    {
        UINT Length = Define->Definition != nullptr ? (UINT)strlen(Define->Definition) : 0;

        Definition.Reset(Define->Definition, Length, nullptr, -1, 1);
        hr = DefineMacro(Define->Name, FALSE, TRUE);
        if (FAILED(hr))
            break;
    }

    Lexer = Saved;
    return hr;
}

HRESULT
HcPreprocessor::Initialize(
    _In_ const HC_PREPROCESS_INPUT& Input)
{
    PCSTR Name = Input.SourceName != nullptr ? Input.SourceName : "<memory>";
    UINT Size = (UINT)Input.SourceSize;
    std::unique_ptr<HC_PP_SOURCE> Top;
    HRESULT hr;

    if (Input.Include == D3D_COMPILE_STANDARD_FILE_INCLUDE)
    {
        OwnedInclude = new (std::nothrow) HcFileInclude();
        if (OwnedInclude == nullptr)
            return E_OUTOFMEMORY;

        if (Input.SourceName != nullptr)
        {
            hr = OwnedInclude->Initialize(Input.SourceName);
            if (FAILED(hr))
                return hr;
        }

        Include = OwnedInclude;
    }
    else
    {
        Include = Input.Include;
    }

    if (Size != 0 && Input.Source == nullptr)
        return HC_E_INVALIDCALL;

    Top = std::make_unique<HC_PP_SOURCE>();
    hr = LoadSource(*Top, Name, HcFullSourcePath(Name), Input.Source, Size);
    if (FAILED(hr))
        return hr;

    hr = AddPredefinedMacros();
    if (SUCCEEDED(hr))
        hr = AddApiMacros(Input.Defines);
    if (FAILED(hr))
        return hr;

    Sources.push_back(std::move(Top));
    Current = Sources.back().get();
    Lexer = &Current->Lexer;
    return S_OK;
}

HC_PP_MACRO*
HcPreprocessor::FindMacro(
    _In_ const std::string& Name)
{
    auto Found = Macros.find(Name);

    if (Found == Macros.end())
        return nullptr;

    /* A macro whose body can lead back into a loop is never expanded or reported as defined */
    VisitMark++;
    if (ReachesCycle(Found->second))
        return nullptr;

    return &Found->second;
}

BOOL
HcPreprocessor::ReachesCycle(
    _Inout_ HC_PP_MACRO& Macro)
{
    BOOL Cycle = FALSE;

    if (Macro.Visit == VisitMark)
        return TRUE;
    if (Macro.Clean == VisitMark)
        return FALSE;

    Macro.Visit = VisitMark;
    for (const HC_PP_TOKEN& Token : Macro.Body)
    {
        if (Token.Kind != HcPpIdentifier)
            continue;

        auto Found = Macros.find(*Token.Name);
        if (Found != Macros.end() && ReachesCycle(Found->second))
        {
            Cycle = TRUE;
            break;
        }
    }

    Macro.Visit = 0;
    if (!Cycle)
        Macro.Clean = VisitMark;
    return Cycle;
}

BOOL
HcPreprocessor::SameDefinition(
    _In_ const HC_PP_MACRO& Left,
    _In_ const HC_PP_MACRO& Right) const
{
    if (Left.Params.size() != Right.Params.size() || Left.FunctionLike != Right.FunctionLike)
        return FALSE;
    if (Left.Body.size() != Right.Body.size())
        return FALSE;

    for (size_t Index = 0; Index < Left.Body.size(); Index++)
    {
        const HC_PP_TOKEN& A = Left.Body[Index];
        const HC_PP_TOKEN& B = Right.Body[Index];
        double First;
        double Second;

        if (A.Kind != B.Kind)
            return FALSE;

        switch (A.Kind)
        {
            case HcPpVersion:
            case HcPpPunctuator:
            case HcPpIntLiteral:
            case HcPpInt:
            case HcPpUint:
                if ((UINT)A.Value != (UINT)B.Value)
                    return FALSE;
                break;
            case HcPpInt64:
            case HcPpUint64:
                if (A.Value != B.Value)
                    return FALSE;
                break;
            case HcPpFloat:
            case HcPpHalf:
            case HcPpFloatF:
            case HcPpDouble:
                memcpy(&First, &A.Value, sizeof(First));
                memcpy(&Second, &B.Value, sizeof(Second));
                if (First != Second)
                    return FALSE;
                break;
            case HcPpIdentifier:
            {
                /* Parameters match by position, other names by spelling */
                size_t LeftSlot = std::find(Left.Params.begin(), Left.Params.end(), A.Name) - Left.Params.begin();
                size_t RightSlot = std::find(Right.Params.begin(), Right.Params.end(), B.Name) - Right.Params.begin();

                if (LeftSlot < Left.Params.size() || RightSlot < Right.Params.size())
                {
                    if (LeftSlot != RightSlot)
                        return FALSE;
                }
                else if (strcmp(A.Name->c_str(), B.Name->c_str()) != 0)
                {
                    return FALSE;
                }
                break;
            }
            case HcPpString:
            case HcPpAngleString:
                if (strcmp(A.String->c_str(), B.String->c_str()) != 0)
                    return FALSE;
                break;
            default:
                break;
        }
    }

    return TRUE;
}

/* Reads the rest of a #define line, or the text of a D3D_SHADER_MACRO, into a macro */
HRESULT
HcPreprocessor::DefineMacro(
    _In_ const std::string& Name,
    _In_ BOOL FromDirective,
    _In_ BOOL FromApi)
{
    HC_PP_MACRO Macro;
    HRESULT hr;

    Macro.Name = Name;
    if (FromDirective && Lexer->Cursor < Lexer->Limit && *Lexer->Cursor == '(')
    {
        Macro.FunctionLike = TRUE;
        Lexer->Next(*this, LexFlags, Scratch);
        for (;;)
        {
            BOOL Bad;

            Lexer->Next(*this, LexFlags, Scratch);
            Bad = Scratch.Kind != HcPpIdentifier;
            if (!Bad)
            {
                if (std::find(Macro.Params.begin(), Macro.Params.end(), Scratch.Name) != Macro.Params.end())
                {
                    ErrorAt(Scratch, HC_ERROR_DUPLICATE_PARAMETER, "duplicate macro parameter '%s'",
                            Scratch.Name->c_str());
                }

                Macro.Params.push_back(Scratch.Name);
                Lexer->Next(*this, LexFlags, Scratch);
                if (HcIsPunctuator(Scratch, ","))
                    continue;
                if (HcIsPunctuator(Scratch, ")"))
                    break;
            }

            if (Scratch.Kind == HcPpNewLine || Scratch.Kind == HcPpEnd)
                AtLineStart = TRUE;
            ReportUnexpected(Scratch);
            DirectiveFailed = TRUE;
            return E_FAIL;
        }
    }

    for (;;)
    {
        if (!Pending.empty())
        {
            /* Tokens left over from an expansion take the place the lexer is at */
            Scratch = Pending.front();
            Pending.pop_front();
            Scratch.File = Lexer->File;
            Scratch.Line = Lexer->Line;
            Scratch.Column = Lexer->TokenColumn;
            Scratch.FileIndex = Lexer->FileIndex;
            Scratch.EndLine = 1;
            Scratch.EndColumn = 0;
        }
        else
        {
            hr = Lexer->Next(*this, LexFlags | HC_LEX_MACRO_BODY, Scratch);
            if (FAILED(hr))
                return hr;
        }

        if (Scratch.Kind == HcPpNewLine || Scratch.Kind == HcPpEnd)
            break;

        /* Every body token gets its own copy of the spelling, so none of them touch */
        HC_PP_TOKEN Copy = Scratch;
        Copy.Text = Keep(std::string(Scratch.Text != nullptr ? Scratch.Text : "", Scratch.Length))->c_str();
        Macro.Body.push_back(Copy);
    }

    AtLineStart = TRUE;
    Macro.FromApi = FromApi;

    auto Found = Macros.find(Name);
    if (Found != Macros.end())
    {
        if (!SameDefinition(Found->second, Macro))
            WarningAt(Scratch, HC_WARNING_REDEFINITION, "'%s' : macro redefinition", Name.c_str());
        Found->second = std::move(Macro);
    }
    else
    {
        Macros.emplace(Name, std::move(Macro));
    }

    return S_OK;
}

/* Finds the parenthesis and gathers macro arguments; Spot grows to cover the call */
BOOL
HcPreprocessor::CollectArguments(
    _In_ const HC_PP_TOKEN& NameToken,
    _Inout_ HC_PP_TOKEN& Spot,
    _Out_ std::vector<std::vector<HC_PP_TOKEN>>& Arguments)
{
    BOOL Open = FALSE;
    UINT Depth = 1;

    Arguments.clear();
    if (!Pending.empty())
    {
        Scratch = Pending.front();
        if (!HcIsPunctuator(Scratch, "("))
            return FALSE;
        Pending.pop_front();
    }
    else
    {
        const CHAR* Peek = Lexer->Cursor;

        /* Only blanks and line breaks may sit between the name and the parenthesis */
        while (Peek < Lexer->Limit && (*Peek == ' ' || (*Peek >= '\t' && *Peek <= '\r')))
            Peek++;
        if (Peek < Lexer->Limit && *Peek != '(')
            return FALSE;

        if (FAILED(Lexer->Next(*this, LexFlags, Scratch)) || !HcIsPunctuator(Scratch, "("))
            return FALSE;
    }

    while (Depth != 0)
    {
        Fetch(Scratch);

        Spot.EndLine = Scratch.EndLine;
        Spot.EndColumn = Scratch.EndColumn;
        if (Scratch.File != Spot.File || Scratch.EndLine < Spot.Line ||
            (Scratch.EndLine == Spot.Line && Scratch.EndColumn < Spot.Column))
        {
            Spot.File = Scratch.File;
            Spot.FileIndex = Scratch.FileIndex;
            Spot.Line = Scratch.Line;
            Spot.Column = Scratch.Column;
        }

        if (Scratch.Kind == HcPpEnd)
        {
            ErrorAt(NameToken, HC_ERROR_MACRO_EOF, "unexpected end of file in macro expansion");
            return FALSE;
        }

        if (Scratch.Kind == HcPpNewLine)
            continue;

        if (!Open)
        {
            Arguments.emplace_back();
            Open = TRUE;
        }

        if (Depth == 1 && (HcIsPunctuator(Scratch, ")") || HcIsPunctuator(Scratch, ",")))
            Open = FALSE;
        else
            Arguments.back().push_back(Scratch);

        if (HcIsPunctuator(Scratch, "(") || HcIsPunctuator(Scratch, "[") || HcIsPunctuator(Scratch, "{"))
            Depth++;
        else if (HcIsPunctuator(Scratch, ")") || HcIsPunctuator(Scratch, "]") || HcIsPunctuator(Scratch, "}"))
            Depth--;
    }

    return TRUE;
}

/* Builds the text of #x or #@x from the tokens an argument became and reads it back as one token */
HC_PP_TOKEN
HcPreprocessor::Quote(
    _In_ const std::vector<HC_PP_TOKEN>& Pieces,
    _In_ const HC_PP_TOKEN& Hash,
    _In_ BOOL Character)
{
    CHAR Mark = Character ? '\'' : '"';
    std::string Text(1, Mark);
    const CHAR* PreviousEnd = nullptr;
    const std::string* Buffer;
    HcLexer Reader;
    HC_PP_TOKEN Token;

    for (const HC_PP_TOKEN& Piece : Pieces)
    {
        BOOL InString = FALSE;
        BOOL Escaped = FALSE;

        /* Tokens that were not next to each other in memory get one blank between them */
        if (PreviousEnd != nullptr && PreviousEnd != Piece.Text)
            Text += ' ';

        for (UINT Index = 0; Index < Piece.Length; Index++)
        {
            CHAR Char = Piece.Text[Index];

            if (Char == '"')
            {
                Text += '\\';
                if (Escaped)
                    Escaped = FALSE;
                else
                    InString = !InString;
            }
            else
            {
                Escaped = FALSE;
                if (InString && Char == '\\')
                {
                    Text += '\\';
                    Escaped = TRUE;
                }
            }

            Text += Char;
        }

        PreviousEnd = Piece.Text != nullptr ? Piece.Text + Piece.Length : nullptr;
    }

    Text += Mark;
    Buffer = Keep(std::move(Text));
    Reader.Reset(Buffer->c_str(), (UINT)Buffer->size(), Hash.File, Hash.FileIndex, Hash.Line);
    Reader.Next(*this, LexFlags, Token);
    return Token;
}

/* Glues the tokens around each ## and lexes what comes out, which may be any number of tokens */
VOID
HcPreprocessor::Paste(
    _Inout_ std::vector<HC_PP_TOKEN>& List,
    _In_ const HC_PP_TOKEN& Spot)
{
    size_t At = 0;

    while (At < List.size())
    {
        std::vector<HC_PP_TOKEN> Made;
        const std::string* Buffer;
        std::string Joined;
        HcLexer Reader;

        if (At + 2 >= List.size() || !HcIsPunctuator(List[At + 1], "##"))
        {
            At++;
            continue;
        }

        if (List[At].Text != nullptr)
            Joined.append(List[At].Text, List[At].Length);
        if (List[At + 2].Text != nullptr)
            Joined.append(List[At + 2].Text, List[At + 2].Length);

        Buffer = Keep(std::move(Joined));
        Reader.Reset(Buffer->c_str(), (UINT)Buffer->size(), List[At].File, List[At].FileIndex, List[At].Line);
        for (;;)
        {
            HC_PP_TOKEN Token;

            Reader.Next(*this, LexFlags, Token);
            if (Token.Kind == HcPpEnd)
                break;

            HcMoveTo(Token, Spot);
            Made.push_back(Token);
        }

        /* Stay on the same spot so a##b##c keeps gluing onto the result */
        List.erase(List.begin() + At, List.begin() + At + 3);
        List.insert(List.begin() + At, Made.begin(), Made.end());
    }
}

BOOL
HcPreprocessor::ExpandMacro(
    _In_ const HC_PP_TOKEN& NameToken,
    _In_ const HC_PP_MACRO& Found)
{
    /* Arguments may run directives that change the table, so work on a copy */
    HC_PP_MACRO Macro = Found;
    std::vector<std::vector<HC_PP_TOKEN>> Arguments;
    std::vector<HC_PP_TOKEN> Output;
    HC_PP_TOKEN Spot = NameToken;
    HC_PP_TOKEN Hash;
    BOOL Stringize = FALSE;
    BOOL Charize = FALSE;
    BOOL Short;

    if (!Macro.FunctionLike)
    {
        for (HC_PP_TOKEN Token : Macro.Body)
        {
            HcMoveTo(Token, NameToken);
            Output.push_back(Token);
        }

        Pending.insert(Pending.begin(), Output.begin(), Output.end());
        return TRUE;
    }

    if (!CollectArguments(NameToken, Spot, Arguments))
        return FALSE;

    Short = Arguments.size() != Macro.Params.size();
    for (const auto& Argument : Arguments)
    {
        if (Argument.empty())
            Short = TRUE;
    }
    if (Short)
    {
        ErrorAt(NameToken, HC_ERROR_MACRO_ARGUMENTS, "not enough actual parameters for macro '%s'", NameToken.Name->c_str());
        return FALSE;
    }

    for (const HC_PP_TOKEN& Piece : Macro.Body)
    {
        size_t ItemStart = Output.size();

        if (!Stringize && !Charize && Piece.Kind == HcPpPunctuator && HcIsPunctuator(Piece, "#"))
        {
            Stringize = TRUE;
            Hash = Piece;
            continue;
        }

        if (!Stringize && !Charize && Piece.Kind == HcPpPunctuator && HcIsPunctuator(Piece, "#@"))
        {
            Charize = TRUE;
            Hash = Piece;
            continue;
        }

        auto Param = Macro.Params.end();
        if (Piece.Kind == HcPpIdentifier)
        {
            Param = std::find_if(Macro.Params.begin(), Macro.Params.end(), [&](const std::string* Candidate)
            {
                return strcmp(Candidate->c_str(), Piece.Name->c_str()) == 0;
            });
        }

        if (Param != Macro.Params.end())
        {
            for (HC_PP_TOKEN Token : Arguments[Param - Macro.Params.begin()])
            {
                HcMoveTo(Token, Spot);
                Output.push_back(Token);
            }
        }
        else
        {
            HC_PP_TOKEN Token = Piece;

            HcMoveTo(Token, Spot);
            Output.push_back(Token);
        }

        if (Stringize || Charize)
        {
            std::vector<HC_PP_TOKEN> Pieces(Output.begin() + ItemStart, Output.end());
            HC_PP_TOKEN Quoted = Quote(Pieces, Hash, Charize);

            HcMoveTo(Quoted, Spot);
            Output.resize(ItemStart);
            Output.push_back(Quoted);
            Stringize = FALSE;
            Charize = FALSE;
        }
    }

    Paste(Output, Spot);
    Pending.insert(Pending.begin(), Output.begin(), Output.end());
    return TRUE;
}

VOID
HcPreprocessor::QuoteName(
    _Inout_ HC_PP_TOKEN& Token,
    _In_ const std::string& Name)
{
    const std::string* Quoted = Keep(HcQuoteFileName(Name.c_str(), TRUE));

    Token.Text = Quoted->c_str();
    Token.Length = (UINT)Quoted->size();
}

HRESULT
HcPreprocessor::Fetch(
    _Inout_ HC_PP_TOKEN& Token)
{
    HRESULT hr;

    for (;;)
    {
        if (Fatal)
        {
            Token.Kind = HcPpEnd;
            Token.File = Lexer->File;
            Token.FileIndex = Lexer->FileIndex;
            Token.Line = Lexer->Line;
            Token.Column = Lexer->TokenColumn;
            Token.EndLine = Lexer->Line;
            Token.EndColumn = Lexer->TokenColumn;
            return E_FAIL;
        }

        if (!Pending.empty())
        {
            Token = Pending.front();
            Pending.pop_front();
            AtLineStart = FALSE;
        }
        else
        {
            hr = Lexer->Next(*this, LexFlags, Token);
            if (FAILED(hr))
                return hr;
        }

        if (AtLineStart && HcIsPunctuator(Token, "#"))
        {
            RunDirective();

            if (!AtLineStart)
            {
                if (!DirectiveFailed)
                {
                    Lexer->Next(*this, LexFlags, Scratch);
                    if (Scratch.Kind == HcPpNewLine || Scratch.Kind == HcPpEnd)
                    {
                        AtLineStart = TRUE;
                    }
                    else
                    {
                        if (Active)
                            ErrorAt(Token, HC_ERROR_TRAILING_TOKENS, "unexpected tokens following preprocessor directive");
                        DirectiveFailed = TRUE;
                    }
                }

                if (!AtLineStart)
                {
                    Lexer->SkipLine();
                    Pending.clear();
                    Lexer->Next(*this, LexFlags, Scratch);
                    AtLineStart = TRUE;
                }
            }

            /* An #include switches sources only once its own line is done */
            Lexer = &Current->Lexer;
            Active = NextActive;
            if (!Active)
                continue;

            Token = Scratch;
            if (Current->Parent != nullptr)
                Token.Kind = HcPpNewLine;
            return Fatal ? E_FAIL : S_OK;
        }

        if (Token.Kind == HcPpEnd)
        {
            if (!Current->Conditions.empty())
                ErrorAt(Token, HC_ERROR_UNEXPECTED_EOF, "unexpected end of file");

            if (Current->Parent != nullptr)
            {
                ReleaseSource(*Current);
                Current = Current->Parent;
                Lexer = &Current->Lexer;
                Token.Kind = HcPpNewLine;
                AtLineStart = TRUE;
            }

            return S_OK;
        }

        if (Active && Token.Kind == HcPpIdentifier)
        {
            HC_PP_MACRO* Macro = FindMacro(*Token.Name);

            if (Macro != nullptr && ExpandMacro(Token, *Macro))
                continue;
        }

        if (Token.Kind == HcPpIdentifier)
        {
            if (*Token.Name == "__FILE__")
            {
                const std::string* Name = Lexer->File != nullptr ? Lexer->File : Keep(std::string());

                Token.Kind = HcPpString;
                Token.Value = HC_POINTER_VALUE;
                Token.String = Name;
                QuoteName(Token, *Name);
            }
            else if (*Token.Name == "__LINE__")
            {
                const std::string* Text = Keep(HcFormat("%u", Lexer->Line));

                Token.Kind = HcPpIntLiteral;
                Token.Value = Lexer->Line;
                Token.Text = Text->c_str();
                Token.Length = (UINT)Text->size();
            }
        }

        AtLineStart = Token.Kind == HcPpNewLine;
        if (Active)
            return S_OK;
    }
}

HRESULT
HcPreprocessor::NextRaw(
    _Out_ HC_PP_TOKEN& Token)
{
    HRESULT hr;

    Token = HC_PP_TOKEN();
    hr = Fetch(Token);
    PragmaQueue.clear();
    return hr;
}

HRESULT
HcPreprocessor::Finish(VOID)
{
    HC_PP_TOKEN Token;
    HRESULT hr;

    do
    {
        hr = Fetch(Token);
        if (FAILED(hr))
            return hr;
    }
    while (Token.Kind != HcPpEnd);

    return S_OK;
}

BOOL
HcPreprocessor::TakePragmaSeen(VOID)
{
    BOOL Seen = PragmaSeen;

    PragmaSeen = FALSE;
    return Seen;
}

VOID
HcPreprocessor::ConvertToken(
    _In_ const HC_PP_TOKEN& Source,
    _Out_ HC_TOKEN& Token)
{
    Token = HC_TOKEN();
    Token.Location = LocationOf(Source);
    if (Source.File != nullptr)
    {
        auto Known = DiagFiles.find(Source.File);

        if (Known == DiagFiles.end())
            Known = DiagFiles.emplace(Source.File, Diag.InternFile(*Source.File)).first;
        Token.Location.File = Known->second;
    }

    if (Source.Text != nullptr)
        Token.Text.assign(Source.Text, Source.Length);

    switch (Source.Kind)
    {
        case HcPpPunctuator:
            Token.Kind = HcTokenPunctuator;
            break;
        case HcPpIdentifier:
            Token.Kind = HcTokenIdentifier;
            break;
        case HcPpString:
            Token.Kind = HcTokenString;
            Token.StringValue = *Source.String;
            break;
        case HcPpIntLiteral:
        case HcPpInt:
        case HcPpUint:
        case HcPpInt64:
        case HcPpUint64:
            Token.Kind = HcTokenInteger;
            Token.IntValue = Source.Value;
            Token.Literal = (HC_LITERAL)(HcLiteralIntPlain + (Source.Kind - HcPpIntLiteral));
            if (Source.Length == 0)
                Token.Text = HcFormat("0x%x", (UINT)Source.Value);
            break;
        case HcPpFloat:
        case HcPpHalf:
        case HcPpFloatF:
        case HcPpDouble:
            Token.Kind = HcTokenFloat;
            memcpy(&Token.FloatValue, &Source.Value, sizeof(Token.FloatValue));
            Token.Literal = (HC_LITERAL)(HcLiteralFloat + (Source.Kind - HcPpFloat));
            break;
        case HcPpEnd:
            Token.Kind = HcTokenEnd;
            break;
        default:
            Token.Kind = HcTokenOther;
            break;
    }
}

HRESULT
HcPreprocessor::Next(
    _Out_ HC_TOKEN& Token)
{
    HRESULT hr;

    for (;;)
    {
        if (!PragmaQueue.empty())
        {
            Token = std::move(PragmaQueue.front());
            PragmaQueue.erase(PragmaQueue.begin());
            return S_OK;
        }

        HC_PP_TOKEN Raw;

        hr = Fetch(Raw);
        if (FAILED(hr))
        {
            ConvertToken(Raw, Token);
            Token.Kind = HcTokenEnd;
            return hr;
        }

        if (Raw.Kind == HcPpNewLine)
            continue;

        HC_TOKEN Converted;
        ConvertToken(Raw, Converted);
        PragmaQueue.push_back(std::move(Converted));
    }
}

HRESULT
HcPreprocessToTokens(
    _In_ const HC_PREPROCESS_INPUT& Input,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<HC_TOKEN>& Tokens)
{
    HcPreprocessor Preprocessor(Diag);
    HRESULT hr;

    Tokens.clear();
    hr = Preprocessor.Initialize(Input);
    if (FAILED(hr))
        return hr;
    if (Diag.GetErrorCount() != 0)
        return HC_E_COMPILE_FAILED;

    for (;;)
    {
        HC_TOKEN Token;

        hr = Preprocessor.Next(Token);
        if (FAILED(hr))
            return hr;

        Tokens.push_back(std::move(Token));
        if (Tokens.back().Kind == HcTokenEnd)
            break;
    }

    return Preprocessor.Finish();
}
