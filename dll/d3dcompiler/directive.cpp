/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Preprocessor directives and #if expressions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "preproc.hpp"

#define HC_ERROR_SYNTAX 1500
#define HC_ERROR_DIVIDE_BY_ZERO 1503
#define HC_ERROR_UNKNOWN_DIRECTIVE 1504
#define HC_ERROR_NO_INCLUDE_HANDLER 1505
#define HC_ERROR_INCLUDE_DEPTH 1506
#define HC_ERROR_INCLUDE_OPEN 1507
#define HC_ERROR_STRAY_ELIF 1508
#define HC_ERROR_STRAY_ELSE 1509
#define HC_ERROR_STRAY_ENDIF 1510
#define HC_ERROR_ELIF_AFTER_ELSE 1513
#define HC_ERROR_ELSE_AFTER_ELSE 1514
#define HC_ERROR_FUNCTION_IN_IF 1517
#define HC_ERROR_BAD_CONSTANT 1518
#define HC_ERROR_FULL_PATH_PLACE 1520
#define HC_ERROR_FEATURE_LATE 1522
#define HC_ERROR_FEATURE_UNKNOWN 1523
#define HC_WARNING_UNKNOWN_PRAGMA 3568

/* What the directive grammar sees of a token */
enum HC_PP_WORD
{
    HcWordEnd,
    HcWordDefine,
    HcWordUndef,
    HcWordLine,
    HcWordInclude,
    HcWordError,
    HcWordIf,
    HcWordIfdef,
    HcWordIfndef,
    HcWordElif,
    HcWordElse,
    HcWordEndif,
    HcWordSkipIf,
    HcWordSkipElif,
    HcWordPragma,
    HcWordDefined,
    HcWordFullPath,
    HcWordLessEqual,
    HcWordGreaterEqual,
    HcWordEqual,
    HcWordNotEqual,
    HcWordAnd,
    HcWordOr,
    HcWordName,
    HcWordNumber,
    HcWordString,
    HcWordOther,
    HcWordChar,
};

static BOOL
HcIsSingle(
    _In_ const HC_PP_TOKEN& Token,
    _In_ CHAR Char)
{
    return Token.Kind == HcPpPunctuator && (Token.Value & 0xFFFF) == (UINT8)Char;
}

static BOOL
HcIsLineEnd(
    _In_ const HC_PP_TOKEN& Token)
{
    return Token.Kind == HcPpNewLine || Token.Kind == HcPpEnd;
}

static BOOL
HcIsSmallInteger(
    _In_ const HC_PP_TOKEN& Token)
{
    return Token.Kind == HcPpIntLiteral || Token.Kind == HcPpInt || Token.Kind == HcPpUint;
}

/* Second byte of the value field; pragma message stops on a token where it is zero */
static UINT
HcSecondValueByte(
    _In_ const HC_PP_TOKEN& Token)
{
    return (UINT)((Token.Value >> 8) & 0xFF);
}

static std::string
HcDescribeToken(
    _In_ const HC_PP_TOKEN& Token)
{
    CHAR Spelling[sizeof(Token.Value) + 1] = {};
    double Real;

    memcpy(&Real, &Token.Value, sizeof(Real));
    switch (Token.Kind)
    {
        case HcPpVersion:
            return "version token";
        case HcPpPunctuator:
            memcpy(Spelling, &Token.Value, sizeof(Token.Value));
            return HcFormat("token '%s'", Spelling);
        case HcPpIntLiteral:
            return HcFormat("integer '%u'", (UINT)Token.Value);
        case HcPpInt:
            return HcFormat("integer '%dl'", (UINT)Token.Value);
        case HcPpUint:
            return HcFormat("integer '%uul'", (UINT)Token.Value);
        case HcPpInt64:
            return HcFormat("integer '%I64d'", Token.Value);
        case HcPpUint64:
            return HcFormat("integer '%I64uu64'", Token.Value);
        case HcPpFloat:
            return HcFormat("float '%s'", HcFormatFloat(Real).c_str());
        case HcPpHalf:
            return HcFormat("float '%sh'", HcFormatFloat(Real).c_str());
        case HcPpFloatF:
            return HcFormat("float '%sf'", HcFormatFloat(Real).c_str());
        case HcPpDouble:
            return HcFormat("float '%sl'", HcFormatFloat(Real).c_str());
        case HcPpIdentifier:
            return HcFormat("token '%s'", Token.Name->c_str());
        case HcPpString:
            return "string constant";
        case HcPpNewLine:
            return "end of line";
        case HcPpEnd:
            return "end of file";
        default:
            return "token";
    }
}

VOID
HcPreprocessor::ReportUnexpected(
    _In_ const HC_PP_TOKEN& Token)
{
    std::string What = HcDescribeToken(Token);

    if (What.size() > 255)
        What.resize(255);
    ErrorAt(Token, HC_ERROR_SYNTAX, "syntax error : unexpected %s", What.c_str());
}

/* A grammar error; only reported while the text is live, the first word gets its own message */
VOID
HcPreprocessor::ReportSyntax(VOID)
{
    DirectiveFailed = TRUE;
    if (!Active)
        return;

    if (FirstWord && Scratch.Kind == HcPpIdentifier)
        ErrorAt(Scratch, HC_ERROR_UNKNOWN_DIRECTIVE, "invalid preprocessor command '%s'", Scratch.Name->c_str());
    else
        ReportUnexpected(Scratch);
}

/* Parses one directive line and runs it; reads tokens only when the grammar needs to look ahead */
class HcDirective
{
public:
    explicit HcDirective(_Inout_ HcPreprocessor& Owner) : P(Owner) {}

    BOOL Parse(VOID);

private:
    HC_PP_WORD Lex(VOID);
    HC_PP_WORD ClassifyName(VOID);
    HC_PP_WORD Peek(VOID);
    VOID Shift(VOID) { Ready = FALSE; }
    BOOL PeekChar(_In_ CHAR Char);
    BOOL Fail(VOID);

    BOOL ParseCondition(_Out_ UINT* Value);
    BOOL ParseOr(_Out_ UINT* Value);
    BOOL ParseAnd(_Out_ UINT* Value);
    BOOL ParseBitOr(_Out_ UINT* Value);
    BOOL ParseBitXor(_Out_ UINT* Value);
    BOOL ParseBitAnd(_Out_ UINT* Value);
    BOOL ParseEquality(_Out_ UINT* Value);
    BOOL ParseRelation(_Out_ UINT* Value);
    BOOL ParseSum(_Out_ UINT* Value);
    BOOL ParseProduct(_Out_ UINT* Value);
    BOOL ParseUnary(_Out_ UINT* Value);
    BOOL ParsePrimary(_Out_ UINT* Value);
    UINT NameValue(_In_ const std::string& Name);

    BOOL Live(VOID) const { return !P.DirectiveFailed; }
    VOID OpenCondition(_In_ BOOL Value);
    VOID NextBranch(_In_ BOOL Value);
    VOID ElseBranch(VOID);
    VOID CloseCondition(VOID);
    VOID SetLine(_In_ UINT Number, _In_opt_ const std::string* Name);
    VOID IncludeFile(VOID);
    VOID ReportError(VOID);
    VOID Pragma(VOID);
    VOID PackMatrixPragma(VOID);
    VOID WarningPragma(VOID);
    VOID DefPragma(VOID);
    VOID RuleDisablePragma(VOID);
    VOID MessagePragma(VOID);
    VOID FeaturePragma(VOID);
    VOID EndPragma(_In_ BOOL ClearLength);
    VOID LexRaw(VOID) { P.Lexer->Next(P, P.LexFlags, P.Scratch); }

    HcPreprocessor& P;
    BOOL Ready = FALSE;
    HC_PP_WORD Look = HcWordEnd;
    CHAR LookChar = 0;
};

HC_PP_WORD
HcDirective::ClassifyName(VOID)
{
    const std::string& Name = *P.Scratch.Name;

    if (P.FirstWord)
    {
        P.FirstWord = FALSE;
        P.ExpandNames = FALSE;

        if (P.Active)
        {
            if (Name == "define")
                return HcWordDefine;
            if (Name == "if")
            {
                P.ExpandNames = TRUE;
                return HcWordIf;
            }
            if (Name == "ifdef")
                return HcWordIfdef;
            if (Name == "ifndef")
                return HcWordIfndef;
            if (Name == "include")
                return HcWordInclude;
            if (Name == "elif")
            {
                P.ExpandNames = TRUE;
                return HcWordElif;
            }
            if (Name == "else")
                return HcWordElse;
            if (Name == "endif")
                return HcWordEndif;
            if (Name == "error")
                return HcWordError;
            if (Name == "hlsl_full_path")
                return HcWordFullPath;
            if (Name == "line")
                return HcWordLine;
            if (Name == "pragma")
                return HcWordPragma;
            if (Name == "undef")
                return HcWordUndef;
        }
        else
        {
            if (Name == "else")
                return HcWordElse;
            if (Name == "endif")
                return HcWordEndif;
            if (Name == "elif")
            {
                /* An #elif is only weighed when no earlier branch of a live #if was taken */
                if (!P.Current->Conditions.empty())
                {
                    const HC_PP_CONDITION& Top = P.Current->Conditions.back();

                    if (!Top.ParentActive || Top.Taken)
                        return HcWordSkipElif;
                    P.Active = Top.ParentActive;
                }
                else
                {
                    P.Active = TRUE;
                }

                P.ExpandNames = TRUE;
                return HcWordElif;
            }
            if (Name == "if" || Name == "ifdef" || Name == "ifndef")
                return HcWordSkipIf;
        }

        P.FirstWord = TRUE;
        return HcWordName;
    }

    if (Name == "defined")
    {
        P.ExpandNames = FALSE;
        return HcWordDefined;
    }

    if (P.ExpandNames)
    {
        HC_PP_MACRO* Macro = P.FindMacro(Name);

        if (Macro != nullptr)
        {
            HC_PP_TOKEN Saved = P.Scratch;

            if (!P.DirectiveFailed)
            {
                HC_PP_TOKEN Call = P.Scratch;

                if (P.ExpandMacro(Call, *Macro))
                {
                    HC_PP_WORD Word;

                    P.DirectiveFailed = FALSE;
                    Word = Lex();
                    if (Word != HcWordEnd)
                    {
                        P.DirectiveFailed = FALSE;
                        return Word;
                    }
                }
            }

            /* A macro that expands to nothing or cannot be called ends the whole run */
            P.Scratch = Saved;
            P.DirectiveFailed = TRUE;
            P.Fatal = TRUE;
            P.ErrorAt(P.Scratch, HC_ERROR_BAD_CONSTANT, "invalid or unsupported integer constant expression");
        }
    }

    return HcWordName;
}

HC_PP_WORD
HcDirective::Lex(VOID)
{
    HC_PP_TOKEN& Token = P.Scratch;
    UINT Second;

    if (P.AtLineStart || P.Fatal)
    {
        Token.Kind = HcPpNewLine;
        return HcWordEnd;
    }

    if (!P.Pending.empty())
    {
        Token = P.Pending.front();
        P.Pending.pop_front();
    }
    else if (FAILED(P.Lexer->Next(P, P.LexFlags | HC_LEX_DIRECTIVE, Token)))
    {
        return HcWordEnd;
    }

    switch (Token.Kind)
    {
        case HcPpIdentifier:
            return ClassifyName();
        case HcPpNewLine:
        case HcPpEnd:
            P.AtLineStart = TRUE;
            return HcWordEnd;
        case HcPpIntLiteral:
        case HcPpInt:
        case HcPpUint:
            return HcWordNumber;
        case HcPpString:
            return HcWordString;
        case HcPpPunctuator:
            break;
        default:
            return HcWordOther;
    }

    Second = (UINT)((Token.Value >> 8) & 0xFF);
    if (Second == 0)
    {
        /* A NUL byte reads as the end of the directive, though the line goes on */
        LookChar = (CHAR)(Token.Value & 0xFF);
        return LookChar != 0 ? HcWordChar : HcWordEnd;
    }

    if (((Token.Value >> 16) & 0xFF) != 0)
        return HcWordOther;

    switch (Token.Value & 0xFFFF)
    {
        case '!' | ('=' << 8): return HcWordNotEqual;
        case '<' | ('=' << 8): return HcWordLessEqual;
        case '=' | ('=' << 8): return HcWordEqual;
        case '>' | ('=' << 8): return HcWordGreaterEqual;
        case '&' | ('&' << 8): return HcWordAnd;
        case '|' | ('|' << 8): return HcWordOr;
        default: return HcWordOther;
    }
}

HC_PP_WORD
HcDirective::Peek(VOID)
{
    if (!Ready)
    {
        CHAR Char;

        LookChar = 0;
        Look = Lex();
        Char = LookChar;
        LookChar = Look == HcWordChar ? Char : 0;
        Ready = TRUE;
    }

    return Look;
}

BOOL
HcDirective::PeekChar(
    _In_ CHAR Char)
{
    return Peek() == HcWordChar && LookChar == Char;
}

BOOL
HcDirective::Fail(VOID)
{
    P.ReportSyntax();
    return FALSE;
}

UINT
HcDirective::NameValue(
    _In_ const std::string& Name)
{
    HC_PP_MACRO* Macro;

    if (Name == "__LINE__")
        return P.Scratch.Line;

    Macro = P.FindMacro(Name);
    if (Macro == nullptr)
        return 0;

    if (Macro->FunctionLike)
    {
        P.ErrorAt(P.Scratch, HC_ERROR_FUNCTION_IN_IF, "functional defines in preprocessor expressions not yet implemented");
        return 1;
    }

    if (Macro->Body.size() == 1 && HcIsSmallInteger(Macro->Body[0]))
        return (UINT)Macro->Body[0].Value;

    P.ErrorAt(P.Scratch, HC_ERROR_BAD_CONSTANT, "invalid or unsupported integer constant expression");
    return 0;
}

BOOL
HcDirective::ParsePrimary(
    _Out_ UINT* Value)
{
    *Value = 0;
    switch (Peek())
    {
        case HcWordNumber:
            Shift();
            *Value = (UINT)P.Scratch.Value;
            return TRUE;

        case HcWordName:
        {
            const std::string* Name = P.Scratch.Name;

            Shift();
            if (Live())
                *Value = NameValue(*Name);
            return TRUE;
        }

        case HcWordDefined:
        {
            const std::string* Name;

            Shift();
            if (Peek() == HcWordName)
            {
                Name = P.Scratch.Name;
                Shift();
            }
            else if (PeekChar('('))
            {
                Shift();
                if (Peek() != HcWordName)
                    return Fail();
                Name = P.Scratch.Name;
                Shift();
                if (!PeekChar(')'))
                    return Fail();
                Shift();
            }
            else
            {
                return Fail();
            }

            if (Live())
            {
                *Value = P.FindMacro(*Name) != nullptr;
                P.ExpandNames = TRUE;
            }
            return TRUE;
        }

        case HcWordChar:
            if (LookChar != '(')
                return Fail();
            Shift();
            if (!ParseCondition(Value))
                return FALSE;
            if (!PeekChar(')'))
                return Fail();
            Shift();
            return TRUE;

        default:
            return Fail();
    }
}

BOOL
HcDirective::ParseUnary(
    _Out_ UINT* Value)
{
    CHAR Op;

    if (Peek() != HcWordChar || (LookChar != '!' && LookChar != '-' && LookChar != '+'))
        return ParsePrimary(Value);

    Op = LookChar;
    Shift();
    if (!ParseUnary(Value))
        return FALSE;

    if (Op == '!')
        *Value = *Value == 0;
    else if (Op == '-')
        *Value = 0u - *Value;
    return TRUE;
}

BOOL
HcDirective::ParseProduct(
    _Out_ UINT* Value)
{
    if (!ParseUnary(Value))
        return FALSE;

    while (PeekChar('*') || PeekChar('/'))
    {
        CHAR Op = LookChar;
        UINT Right;

        Shift();
        if (!ParseUnary(&Right))
            return FALSE;

        /* Folded as soon as the right side is complete, before anything after it is read */
        if (!Live())
            continue;
        if (Op == '*')
        {
            *Value *= Right;
        }
        else if (Right != 0)
        {
            *Value /= Right;
        }
        else
        {
            P.ErrorAt(P.Scratch, HC_ERROR_DIVIDE_BY_ZERO, "division by zero in preprocessor expression");
            P.DirectiveFailed = TRUE;
        }
    }

    return TRUE;
}

BOOL
HcDirective::ParseSum(
    _Out_ UINT* Value)
{
    if (!ParseProduct(Value))
        return FALSE;

    while (PeekChar('+') || PeekChar('-'))
    {
        CHAR Op = LookChar;
        UINT Right;

        Shift();
        if (!ParseProduct(&Right))
            return FALSE;
        *Value = Op == '+' ? *Value + Right : *Value - Right;
    }

    return TRUE;
}

BOOL
HcDirective::ParseRelation(
    _Out_ UINT* Value)
{
    if (!ParseSum(Value))
        return FALSE;

    for (;;)
    {
        HC_PP_WORD Word = Peek();
        CHAR Op = LookChar;
        UINT Right;

        if (Word != HcWordLessEqual && Word != HcWordGreaterEqual && !(Word == HcWordChar && (Op == '<' || Op == '>')))
            return TRUE;

        Shift();
        if (!ParseSum(&Right))
            return FALSE;

        if (Word == HcWordLessEqual)
            *Value = *Value <= Right;
        else if (Word == HcWordGreaterEqual)
            *Value = *Value >= Right;
        else if (Op == '<')
            *Value = *Value < Right;
        else
            *Value = *Value > Right;
    }
}

BOOL
HcDirective::ParseEquality(
    _Out_ UINT* Value)
{
    if (!ParseRelation(Value))
        return FALSE;

    while (Peek() == HcWordEqual || Peek() == HcWordNotEqual)
    {
        BOOL Equal = Peek() == HcWordEqual;
        UINT Right;

        Shift();
        if (!ParseRelation(&Right))
            return FALSE;
        *Value = Equal ? *Value == Right : *Value != Right;
    }

    return TRUE;
}

BOOL
HcDirective::ParseBitAnd(
    _Out_ UINT* Value)
{
    if (!ParseEquality(Value))
        return FALSE;

    while (PeekChar('&'))
    {
        UINT Right;

        Shift();
        if (!ParseEquality(&Right))
            return FALSE;
        *Value &= Right;
    }

    return TRUE;
}

BOOL
HcDirective::ParseBitXor(
    _Out_ UINT* Value)
{
    if (!ParseBitAnd(Value))
        return FALSE;

    while (PeekChar('^'))
    {
        UINT Right;

        Shift();
        if (!ParseBitAnd(&Right))
            return FALSE;
        *Value ^= Right;
    }

    return TRUE;
}

BOOL
HcDirective::ParseBitOr(
    _Out_ UINT* Value)
{
    if (!ParseBitXor(Value))
        return FALSE;

    while (PeekChar('|'))
    {
        UINT Right;

        Shift();
        if (!ParseBitXor(&Right))
            return FALSE;
        *Value |= Right;
    }

    return TRUE;
}

/* && and || look at both sides, nothing is skipped */
BOOL
HcDirective::ParseAnd(
    _Out_ UINT* Value)
{
    if (!ParseBitOr(Value))
        return FALSE;

    while (Peek() == HcWordAnd)
    {
        UINT Right;

        Shift();
        if (!ParseBitOr(&Right))
            return FALSE;
        *Value = *Value != 0 && Right != 0;
    }

    return TRUE;
}

BOOL
HcDirective::ParseOr(
    _Out_ UINT* Value)
{
    if (!ParseAnd(Value))
        return FALSE;

    while (Peek() == HcWordOr)
    {
        UINT Right;

        Shift();
        if (!ParseAnd(&Right))
            return FALSE;
        *Value = *Value != 0 || Right != 0;
    }

    return TRUE;
}

/* The middle of ?: is an || expression, only the last part may hold another ?: */
BOOL
HcDirective::ParseCondition(
    _Out_ UINT* Value)
{
    UINT Then;
    UINT Otherwise;

    if (!ParseOr(Value))
        return FALSE;
    if (!PeekChar('?'))
        return TRUE;

    Shift();
    if (!ParseOr(&Then))
        return FALSE;
    if (!PeekChar(':'))
        return Fail();
    Shift();
    if (!ParseCondition(&Otherwise))
        return FALSE;

    *Value = *Value != 0 ? Then : Otherwise;
    return TRUE;
}

VOID
HcDirective::OpenCondition(
    _In_ BOOL Value)
{
    HC_PP_CONDITION Condition;

    Condition.Taken = Value;
    Condition.ParentActive = P.Active;
    Condition.SeenElse = FALSE;
    P.Current->Conditions.push_back(Condition);
    P.NextActive = P.Active && Value;
}

VOID
HcDirective::NextBranch(
    _In_ BOOL Value)
{
    HC_PP_CONDITION* Top;

    if (P.Current->Conditions.empty())
    {
        P.ErrorAt(P.Scratch, HC_ERROR_STRAY_ELIF, "unexpected #elif");
        P.DirectiveFailed = TRUE;
        return;
    }

    Top = &P.Current->Conditions.back();
    if (Top->SeenElse)
    {
        P.ErrorAt(P.Scratch, HC_ERROR_ELIF_AFTER_ELSE, "unexpected #elif following #else");
        P.DirectiveFailed = TRUE;
        return;
    }

    P.NextActive = Value && !Top->Taken && Top->ParentActive;
    if (Value)
        Top->Taken = TRUE;
}

VOID
HcDirective::ElseBranch(VOID)
{
    HC_PP_CONDITION* Top;

    if (P.Current->Conditions.empty())
    {
        P.ErrorAt(P.Scratch, HC_ERROR_STRAY_ELSE, "unexpected #else");
        P.DirectiveFailed = TRUE;
        return;
    }

    Top = &P.Current->Conditions.back();
    if (Top->SeenElse)
    {
        P.ErrorAt(P.Scratch, HC_ERROR_ELSE_AFTER_ELSE, "unexpected #else following #else");
        P.DirectiveFailed = TRUE;
        return;
    }

    P.NextActive = !Top->Taken && Top->ParentActive;
    Top->Taken = TRUE;
    Top->SeenElse = TRUE;
}

VOID
HcDirective::CloseCondition(VOID)
{
    if (P.Current->Conditions.empty())
    {
        P.ErrorAt(P.Scratch, HC_ERROR_STRAY_ENDIF, "unexpected #endif");
        P.DirectiveFailed = TRUE;
        return;
    }

    P.NextActive = P.Current->Conditions.back().ParentActive;
    P.Current->Conditions.pop_back();
}

/* Moves the line count so the line after the directive gets Number; a name switches files */
VOID
HcDirective::SetLine(
    _In_ UINT Number,
    _In_opt_ const std::string* Name)
{
    HC_PP_SOURCE* Target = nullptr;

    P.Lexer->Line += Number - (Name == nullptr ? 1 : 0) - P.Scratch.Line;
    if (P.Scratch.Kind != HcPpNewLine)
        P.Lexer->Line--;

    if (Name == nullptr)
        return;

    for (auto& Source : P.Sources)
    {
        if (!Source->HasData && strcmp(Source->Name.c_str(), Name->c_str()) == 0)
        {
            Target = Source.get();
            break;
        }
    }

    if (Target == nullptr)
    {
        auto Pseudo = std::make_unique<HC_PP_SOURCE>();

        Pseudo->Name = Name->c_str();
        Pseudo->Path = Name->c_str();
        Pseudo->Index = (UINT)P.Sources.size();
        Pseudo->Lexer.Reset(nullptr, 0, nullptr, -1, 1);
        Target = Pseudo.get();
        P.Sources.push_back(std::move(Pseudo));
    }

    P.Lexer->FileIndex = (INT)Target->Index;
    P.Lexer->File = &Target->Path;
}

VOID
HcDirective::IncludeFile(VOID)
{
    HC_PP_TOKEN& Token = P.Scratch;
    std::unique_ptr<HC_PP_SOURCE> Source;
    D3D_INCLUDE_TYPE Type;
    LPCVOID ParentData;
    LPCVOID Data = nullptr;
    UINT Size = 0;
    UINT Depth = 0;
    HRESULT hr;

    P.Lexer->Next(P, P.LexFlags | HC_LEX_DIRECTIVE | HC_LEX_ANGLE_STRING, Token);
    if (Token.Kind == HcPpString)
    {
        Type = D3D_INCLUDE_LOCAL;
    }
    else if (Token.Kind == HcPpAngleString)
    {
        Type = D3D_INCLUDE_SYSTEM;
    }
    else
    {
        P.ReportSyntax();
        return;
    }

    std::string Name = Token.String->c_str();

    if (P.Include == nullptr)
    {
        P.ErrorAt(Token, HC_ERROR_NO_INCLUDE_HANDLER,
                  "No include handler specified, can't perform a #include. Use D3DX APIs or provide your own include handler.");
        P.Fatal = TRUE;
        P.DirectiveFailed = TRUE;
        return;
    }

    for (HC_PP_SOURCE* Level = P.Current; Level != nullptr; Level = Level->Parent)
        Depth++;
    if (Depth >= HC_INCLUDE_DEPTH_LIMIT)
    {
        P.ErrorAt(Token, HC_ERROR_INCLUDE_DEPTH, "too many nested #includes");
        P.Fatal = TRUE;
        P.DirectiveFailed = TRUE;
        return;
    }

    ParentData = P.Current->Handler != nullptr ? P.Current->HandlerData : nullptr;
    Source = std::make_unique<HC_PP_SOURCE>();
    Source->Handler = P.Include;
    hr = P.Include->Open(Type, Name.c_str(), ParentData, &Data, &Size);
    Source->HandlerData = Data;
    Source->HandlerSize = Size;
    if (FAILED(hr))
        P.ErrorAt(Token, HC_ERROR_INCLUDE_OPEN, "failed to open source file: '%s'", Name.c_str());
    else
        hr = P.LoadSource(*Source, Name, Name, Data, Size);

    if (FAILED(hr))
    {
        P.Fatal = TRUE;
        P.DirectiveFailed = TRUE;
        P.ReleaseSource(*Source);
        return;
    }

    Source->Parent = P.Current;
    P.Current = Source.get();
    P.Sources.push_back(std::move(Source));
}

VOID
HcDirective::ReportError(VOID)
{
    const CHAR* Scan = P.Lexer->Cursor;
    const CHAR* Stop;
    std::string Message;

    P.Lexer->SkipLine();
    if (!P.Active)
        return;

    Stop = P.Lexer->Cursor;
    while (Scan < Stop && (*Scan == ' ' || *Scan == '\t'))
        Scan++;

    /* The rest of the line, without carriage returns and line splices, at most 255 characters */
    while (Scan < Stop)
    {
        if (*Scan == '\\' && Scan + 1 < Stop && Scan[1] == '\n')
            Scan += 2;
        else if (*Scan == '\\' && Scan + 2 < Stop && Scan[1] == '\r' && Scan[2] == '\n')
            Scan += 3;
        else if (*Scan++ != '\r')
            Message += Scan[-1];

        if (Message.size() >= 255)
            break;
    }

    P.ErrorAt(P.Scratch, 0, "error: %s", Message.c_str());
    P.Fatal = TRUE;
    P.DirectiveFailed = TRUE;
}

/* Every pragma handler ends here: skip what is left unless the line already ended */
VOID
HcDirective::EndPragma(
    _In_ BOOL ClearLength)
{
    if (!HcIsLineEnd(P.Scratch))
        P.Lexer->SkipLine();
    if (ClearLength)
        P.Scratch.Length = 0;
}

VOID
HcDirective::PackMatrixPragma(VOID)
{
    const std::string* Mode = nullptr;

    LexRaw();
    if (!HcIsSingle(P.Scratch, '('))
        return EndPragma(TRUE);

    LexRaw();
    if (P.Scratch.Kind == HcPpIdentifier)
    {
        Mode = P.Scratch.Name;
        LexRaw();
    }

    if (!HcIsSingle(P.Scratch, ')'))
        return EndPragma(TRUE);

    LexRaw();
    if (!HcIsLineEnd(P.Scratch))
        return EndPragma(TRUE);

    if (Mode == nullptr)
        P.PackMatrix = HC_PACK_MATRIX_DEFAULT;
    else if (*Mode == "row_major")
        P.PackMatrix = HC_PACK_MATRIX_ROW;
    else if (*Mode == "column_major")
        P.PackMatrix = HC_PACK_MATRIX_COLUMN;
    else
        P.Scratch.Length = 0;
}

/* warning( spec : n n ; spec : n ) where spec is once, error, disable, default or a level 1 to 4 */
VOID
HcDirective::WarningPragma(VOID)
{
    std::vector<std::pair<UINT, UINT>> Changes;
    UINT Spec = 0;

    LexRaw();
    if (!HcIsSingle(P.Scratch, '('))
        return EndPragma(TRUE);

    LexRaw();
    for (;;)
    {
        if (P.Scratch.Kind == HcPpPunctuator)
        {
            if (!HcIsSingle(P.Scratch, ')'))
                return EndPragma(TRUE);

            LexRaw();
            if (!HcIsLineEnd(P.Scratch))
                return EndPragma(TRUE);

            for (const auto& Change : Changes)
                P.Diag.ApplyWarningSpec(Change.first, Change.second);
            return;
        }

        if (P.Scratch.Kind == HcPpIdentifier)
        {
            const std::string& Word = *P.Scratch.Name;

            if (Word == "once")
                Spec = HC_WARNING_SPEC_ONCE;
            else if (Word == "error")
                Spec = HC_WARNING_SPEC_ERROR;
            else if (Word == "disable")
                Spec = HC_WARNING_SPEC_DISABLE;
            else if (Word == "default")
                Spec = HC_WARNING_SPEC_DEFAULT;
            else
                return EndPragma(TRUE);
        }
        else if (HcIsSmallInteger(P.Scratch) && (UINT)P.Scratch.Value >= 1 && (UINT)P.Scratch.Value <= 4)
        {
            Spec = (UINT)P.Scratch.Value;
        }
        else
        {
            return EndPragma(TRUE);
        }

        LexRaw();
        if (!HcIsSingle(P.Scratch, ':'))
            return EndPragma(TRUE);

        LexRaw();
        for (;;)
        {
            if (!HcIsSmallInteger(P.Scratch))
                return EndPragma(TRUE);

            Changes.emplace_back((UINT)P.Scratch.Value, Spec);
            LexRaw();
            if (P.Scratch.Kind != HcPpPunctuator)
                continue;
            if (HcIsSingle(P.Scratch, ')'))
                break;
            if (!HcIsSingle(P.Scratch, ';'))
                return EndPragma(TRUE);

            /* After ; comes the next spec; a ) right there throws the whole pragma away */
            LexRaw();
            if (HcIsSingle(P.Scratch, ')'))
                return EndPragma(TRUE);
            break;
        }
    }
}

VOID
HcDirective::DefPragma(VOID)
{
    HC_PRAGMA_DEF Def;
    size_t Slot;

    LexRaw();
    if (!HcIsSingle(P.Scratch, '('))
        return EndPragma(FALSE);

    LexRaw();
    if (P.Scratch.Kind != HcPpIdentifier)
        return EndPragma(FALSE);
    Def.Target = P.Scratch.Name;

    LexRaw();
    if (!HcIsSingle(P.Scratch, ','))
        return EndPragma(FALSE);

    LexRaw();
    if (P.Scratch.Kind != HcPpIdentifier)
        return EndPragma(FALSE);
    Def.Register = P.Scratch.Name;

    for (UINT Index = 0; Index < ARRAYSIZE(Def.Values); Index++)
    {
        BOOL Negative = FALSE;
        double Value;

        LexRaw();
        if (!HcIsSingle(P.Scratch, ','))
            return EndPragma(FALSE);

        LexRaw();
        if (HcIsSingle(P.Scratch, '-'))
        {
            Negative = TRUE;
            LexRaw();
        }

        switch (P.Scratch.Kind)
        {
            case HcPpIntLiteral:
            case HcPpInt:
            case HcPpUint:
                Value = (double)(INT)P.Scratch.Value;
                break;
            case HcPpInt64:
                Value = (double)(INT64)P.Scratch.Value;
                break;
            case HcPpUint64:
                Value = (double)P.Scratch.Value;
                break;
            case HcPpFloat:
            case HcPpHalf:
            case HcPpFloatF:
            case HcPpDouble:
                memcpy(&Value, &P.Scratch.Value, sizeof(Value));
                break;
            default:
                return EndPragma(FALSE);
        }

        Def.Values[Index] = Negative ? -Value : Value;
    }

    LexRaw();
    if (!HcIsSingle(P.Scratch, ')'))
        return EndPragma(FALSE);

    LexRaw();
    if (!HcIsLineEnd(P.Scratch))
        return EndPragma(FALSE);

    /* Kept in register order, ignoring case; a new entry goes ahead of equal ones */
    for (Slot = 0; Slot < P.PragmaDefs.size(); Slot++)
    {
        if (_stricmp(P.PragmaDefs[Slot].Register->c_str(), Def.Register->c_str()) >= 0)
            break;
    }

    P.PragmaDefs.insert(P.PragmaDefs.begin() + Slot, Def);
}

VOID
HcDirective::RuleDisablePragma(VOID)
{
    HC_PRAGMA_RULE Rule;

    LexRaw();
    if (P.Scratch.Kind == HcPpIntLiteral || P.Scratch.Kind == HcPpUint)
    {
        Rule.Number = (INT)P.Scratch.Value;
        Rule.Text = nullptr;
    }
    else if (P.Scratch.Kind == HcPpString)
    {
        Rule.Number = -1;
        Rule.Text = P.Scratch.String;
    }
    else
    {
        return EndPragma(FALSE);
    }

    P.Rules.push_back(Rule);
    LexRaw();
    EndPragma(FALSE);
}

VOID
HcDirective::MessagePragma(VOID)
{
    std::string Text;
    BOOL HaveText = FALSE;

    LexRaw();
    if (!HcIsSingle(P.Scratch, '('))
        return EndPragma(FALSE);

    /* The strings are read through macro expansion, the run ends at ) */
    for (;;)
    {
        if (FAILED(P.Fetch(P.Scratch)))
            return;

        if ((P.Scratch.Kind == HcPpPunctuator && (P.Scratch.Value & 0xFF) == ')') || HcSecondValueByte(P.Scratch) == 0)
        {
            if (HaveText)
            {
                P.Diag.AddRaw(Text);
                P.Diag.AddRaw("\n");
            }

            LexRaw();
            return EndPragma(FALSE);
        }

        if (P.Scratch.Kind != HcPpString)
            return EndPragma(FALSE);

        Text += P.Scratch.String->c_str();
        HaveText = TRUE;
    }
}

VOID
HcDirective::FeaturePragma(VOID)
{
    LexRaw();
    if (!HcIsSingle(P.Scratch, '('))
        return EndPragma(FALSE);

    LexRaw();
    if (P.Scratch.Kind != HcPpIdentifier)
        return EndPragma(FALSE);

    if (_stricmp(P.Scratch.Name->c_str(), "LegacyLocalResourceArrays") != 0)
    {
        P.ErrorAt(P.Scratch, HC_ERROR_FEATURE_UNKNOWN, "unrecognized feature '%s' requested in '#pragma feature(...)'",
                  P.Scratch.Name->c_str());
    }
    else if (!P.LegacyResourceArrays)
    {
        if (P.LocalDeclarationSeen)
        {
            P.ErrorAt(P.Scratch, HC_ERROR_FEATURE_LATE, "#pragma feature(%s) must appear before any local declaration",
                      "LegacyLocalResourceArrays");
        }
        else
        {
            P.LegacyResourceArrays = TRUE;
        }
    }

    LexRaw();
    if (!HcIsSingle(P.Scratch, ')'))
        return EndPragma(FALSE);

    LexRaw();
    EndPragma(FALSE);
}

VOID
HcDirective::Pragma(VOID)
{
    static const struct
    {
        PCSTR Name;
        HC_PRAGMA_KIND Kind;
    } Known[] =
    {
        { "pack_matrix", HcPragmaPackMatrix },
        { "warning", HcPragmaWarning },
        { "def", HcPragmaDef },
        { "ruledisable", HcPragmaRuleDisable },
        { "message", HcPragmaMessage },
        { "feature", HcPragmaFeature },
    };
    HC_PRAGMA_KIND Kind = HcPragmaUnknown;
    HC_PP_TOKEN NameToken;
    HC_TOKEN Token;
    const CHAR* Stop;

    LexRaw();
    NameToken = P.Scratch;
    if (P.Scratch.Kind != HcPpIdentifier)
    {
        EndPragma(TRUE);
        P.AtLineStart = TRUE;
        return;
    }

    P.PragmaSeen = TRUE;
    for (const auto& Entry : Known)
    {
        if (*P.Scratch.Name == Entry.Name)
            Kind = Entry.Kind;
    }

    switch (Kind)
    {
        case HcPragmaPackMatrix:
            PackMatrixPragma();
            break;
        case HcPragmaWarning:
            WarningPragma();
            break;
        case HcPragmaDef:
            DefPragma();
            break;
        case HcPragmaRuleDisable:
            RuleDisablePragma();
            break;
        case HcPragmaMessage:
            MessagePragma();
            break;
        case HcPragmaFeature:
            FeaturePragma();
            break;
        default:
            P.WarningAt(P.Scratch, HC_WARNING_UNKNOWN_PRAGMA, "'%s' : unknown pragma ignored", P.Scratch.Name->c_str());
            EndPragma(TRUE);
            break;
    }

    P.AtLineStart = TRUE;

    /* Hand the parser the pragma as written, up to the end of its line */
    P.ConvertToken(NameToken, Token);
    Stop = NameToken.Text;
    while (Stop < P.Lexer->Limit && *Stop != '\n')
        Stop++;
    while (Stop > NameToken.Text && (Stop[-1] == ' ' || Stop[-1] == '\t' || Stop[-1] == '\r'))
        Stop--;

    Token.Kind = HcTokenPragma;
    Token.Text.assign(NameToken.Text, Stop - NameToken.Text);
    Token.Pragma = Kind;
    Token.PragmaValue = P.PackMatrix;
    P.PragmaQueue.push_back(std::move(Token));
}

BOOL
HcDirective::Parse(VOID)
{
    HC_PP_WORD Word = Peek();
    UINT Value;

    Shift();
    switch (Word)
    {
        case HcWordDefine:
            if (Peek() != HcWordName)
                return Fail();
            Shift();
            if (Live())
                P.DefineMacro(*P.Scratch.Name, TRUE, FALSE);
            break;

        case HcWordUndef:
            if (Peek() != HcWordName)
                return Fail();
            Shift();
            if (Live())
                P.Macros.erase(*P.Scratch.Name);
            break;

        case HcWordLine:
        {
            UINT Number;

            if (Peek() != HcWordNumber)
                return Fail();
            Shift();
            Number = (UINT)P.Scratch.Value;
            if (Peek() == HcWordString)
            {
                Shift();
                if (Live())
                    SetLine(Number, P.Scratch.String);
            }
            else if (Live())
            {
                SetLine(Number, nullptr);
            }
            break;
        }

        case HcWordInclude:
            if (Live())
                IncludeFile();
            break;

        case HcWordError:
            if (Live())
                ReportError();
            break;

        case HcWordIf:
            if (!ParseCondition(&Value))
                return FALSE;
            if (Live())
                OpenCondition(Value != 0);
            break;

        case HcWordIfdef:
        case HcWordIfndef:
            if (Peek() != HcWordName)
                return Fail();
            Shift();
            if (Live())
            {
                BOOL Defined = P.FindMacro(*P.Scratch.Name) != nullptr;

                OpenCondition(Word == HcWordIfdef ? Defined : !Defined);
            }
            break;

        case HcWordElif:
            if (!ParseCondition(&Value))
                return FALSE;
            if (Live())
                NextBranch(Value != 0);
            break;

        case HcWordElse:
            if (Live())
                ElseBranch();
            break;

        case HcWordEndif:
            if (Live())
                CloseCondition();
            break;

        case HcWordSkipIf:
            if (Live())
            {
                OpenCondition(TRUE);
                P.Lexer->SkipLine();
            }
            break;

        case HcWordSkipElif:
            if (Live())
            {
                NextBranch(TRUE);
                P.Lexer->SkipLine();
            }
            break;

        case HcWordPragma:
            if (Live())
                Pragma();
            break;

        case HcWordFullPath:
            if (Peek() != HcWordString)
                return Fail();
            Shift();
            if (Peek() != HcWordString)
                return Fail();
            Shift();
            if (Live())
            {
                P.ErrorAt(P.Scratch, HC_ERROR_FULL_PATH_PLACE, "#hlsl_full_path must be the first content in a source file");
                P.Fatal = TRUE;
                P.DirectiveFailed = TRUE;
            }
            break;

        default:
            return Fail();
    }

    if (Peek() != HcWordEnd)
        return Fail();
    return TRUE;
}

VOID
HcPreprocessor::RunDirective(VOID)
{
    HcDirective Directive(*this);

    NextActive = Active;
    AtLineStart = FALSE;
    DirectiveFailed = FALSE;
    FirstWord = TRUE;
    if (!Directive.Parse())
        DirectiveFailed = TRUE;
}
