/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL parser: declarations, statements and expressions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect.hpp"

HcParser::HcParser(
    _Inout_ HcPreprocessor& Preprocessor,
    _Inout_ HcDiagnostics& Diagnostics,
    _Inout_ HcProgram& Prog)
    : Pp(Preprocessor), Diag(Diagnostics), Program(Prog)
{
    Scopes.emplace_back();
}

/* Tokens */

const HC_TOKEN&
HcParser::Peek(
    _In_ UINT AheadCount)
{
    UINT Real = 0;

    for (const HC_TOKEN& Token : Ahead)
    {
        if (Token.Kind != HcTokenPragma)
            Real++;
    }

    while (Real <= AheadCount && !EndSeen)
    {
        HC_TOKEN Token;
        HRESULT hr;

        hr = Pp.Next(Token);
        if (FAILED(hr) || Token.Kind == HcTokenEnd)
        {
            EndSeen = TRUE;
            EndToken = Token;
            EndToken.Kind = HcTokenEnd;
            if (FAILED(hr))
                Fatal = TRUE;
            break;
        }

        if (Token.Kind == HcTokenOther)
            continue;
        if (Token.Kind == HcTokenInteger && (Token.Literal == HcLiteralInt64 || Token.Literal == HcLiteralUint64))
            continue;
        if (Token.Kind == HcTokenPragma)
        {
            if (Token.Pragma == HcPragmaPackMatrix)
            {
                /* Applied to the next real token so lookahead does not move it early */
                Token.Kind = HcTokenPragma;
                Ahead.push_back(std::move(Token));
            }
            continue;
        }

        Ahead.push_back(std::move(Token));
        Real++;
    }

    if (Fatal)
        return EndToken;

    UINT Seen = 0;
    for (HC_TOKEN& Token : Ahead)
    {
        if (Token.Kind == HcTokenPragma)
            continue;
        if (Seen == AheadCount)
            return Token;
        Seen++;
    }

    return EndToken;
}

VOID
HcParser::Advance(VOID)
{
    Peek(0);
    while (!Ahead.empty() && Ahead.front().Kind == HcTokenPragma)
    {
        PackMatrix = Ahead.front().PragmaValue;
        Ahead.pop_front();
    }

    if (Ahead.empty())
        return;

    LastEnd = Ahead.front().Location;
    Ahead.pop_front();

    /* Pragmas right after the token take effect before the next one is looked at */
    while (!Ahead.empty() && Ahead.front().Kind == HcTokenPragma)
    {
        PackMatrix = Ahead.front().PragmaValue;
        Ahead.pop_front();
    }
}

BOOL
HcParser::IsPunct(
    _In_z_ PCSTR Text,
    _In_ UINT AheadCount)
{
    const HC_TOKEN& Token = Peek(AheadCount);

    return Token.Kind == HcTokenPunctuator && Token.Text == Text;
}

BOOL
HcParser::IsWord(
    _In_z_ PCSTR Text,
    _In_ UINT AheadCount)
{
    const HC_TOKEN& Token = Peek(AheadCount);

    return Token.Kind == HcTokenIdentifier && Token.Text == Text;
}

BOOL
HcParser::AcceptPunct(
    _In_z_ PCSTR Text)
{
    if (!IsPunct(Text))
        return FALSE;

    Advance();
    return TRUE;
}

BOOL
HcParser::AcceptWord(
    _In_z_ PCSTR Text)
{
    if (!IsWord(Text))
        return FALSE;

    Advance();
    return TRUE;
}

BOOL
HcParser::ExpectPunct(
    _In_z_ PCSTR Text)
{
    if (AcceptPunct(Text))
        return TRUE;

    SyntaxError();
    return FALSE;
}

VOID
HcParser::SyntaxError(VOID)
{
    const HC_TOKEN& Token = Peek();
    HC_LOCATION Where;

    if (Fatal)
        return;

    Where = Token.Location;
    Where.EndLine = Where.Line;
    Where.EndColumn = Where.Column;

    switch (Token.Kind)
    {
        case HcTokenEnd:
            Diag.Error(&Where, 3000, "syntax error: unexpected end of file");
            break;
        case HcTokenInteger:
            Diag.Error(&Where, 3000, "syntax error: unexpected integer constant");
            break;
        case HcTokenFloat:
            Diag.Error(&Where, 3000, "syntax error: unexpected float constant");
            break;
        case HcTokenString:
            Diag.Error(&Where, 3000, "syntax error: unexpected string constant");
            break;
        default:
            Diag.Error(&Where, 3000, "syntax error: unexpected token '%s'", Token.Text.c_str());
            break;
    }

    Fatal = TRUE;
}

/*
 * A declaration that starts with a name that is no type. From d3dcompiler_42 on the name is reported, locals
 * report the declared name as well; earlier versions fail on the token after it.
 */
VOID
HcParser::UnknownTypeError(
    _In_ BOOL Local)
{
    const HC_TOKEN& Token = Peek();
    const HC_TOKEN& Next = Peek(1);
    HC_LOCATION Where;

    if (HcVersion.Number >= 42)
    {
        Where = Token.Location;
        Diag.Error(&Where, 3000, "unrecognized identifier '%s'", Token.Text.c_str());
        if (Local && Next.Kind == HcTokenIdentifier)
        {
            Where = Next.Location;
            Diag.Error(&Where, 3000, "unrecognized identifier '%s'", Next.Text.c_str());
        }
        Fatal = TRUE;
        return;
    }

    Advance();
    if (HcVersion.Number >= 37 && Next.Kind == HcTokenIdentifier)
    {
        Where = Next.Location;
        Where.EndLine = Where.Line;
        Where.EndColumn = Where.Column;
        Diag.Error(&Where, 3000, "invalid target or usage string");
        Fatal = TRUE;
        return;
    }
    SyntaxError();
}

HC_LOCATION
HcParser::Here(VOID)
{
    return Peek().Location;
}

HC_LOCATION
HcParser::SpanFrom(
    _In_ const HC_LOCATION& Start) const
{
    HC_LOCATION Where = Start;

    Where.EndLine = LastEnd.EndLine;
    Where.EndColumn = LastEnd.EndColumn;
    return Where;
}

/* A span that older versions report at Point */
HC_LOCATION
HcParser::SpanAt(
    _In_ const HC_LOCATION& Start,
    _In_ const HC_LOCATION& Point) const
{
    HC_LOCATION Where = SpanFrom(Start);

    Where.HasPoint = TRUE;
    Where.PointLine = Point.Line;
    Where.PointColumn = Point.Column;
    return Where;
}

/* Scopes */

VOID
HcParser::PushScope(VOID)
{
    Scopes.emplace_back();
}

VOID
HcParser::PopScope(VOID)
{
    if (Scopes.size() > 1)
        Scopes.pop_back();
}

HC_SYMBOL*
HcParser::Lookup(
    _In_ const std::string& Name)
{
    for (size_t Index = Scopes.size(); Index-- > 0;)
    {
        auto Found = Scopes[Index].find(Name);

        if (Found != Scopes[Index].end())
            return &Found->second;
    }

    return nullptr;
}

HC_SYMBOL*
HcParser::LookupLocal(
    _In_ const std::string& Name)
{
    auto Found = Scopes.back().find(Name);

    if (Found == Scopes.back().end())
        return nullptr;
    return &Found->second;
}

HC_SYMBOL&
HcParser::Declare(
    _In_ const std::string& Name)
{
    return Scopes.back()[Name];
}

static BOOL
HcParseBaseName(
    _In_ const std::string& Name,
    _Out_ HC_BASE* Base,
    _Out_ size_t* Length)
{
    static const struct
    {
        PCSTR Name;
        HC_BASE Base;
    } Bases[] = {
        { "min16float", HcBaseMin16Float },
        { "min10float", HcBaseMin10Float },
        { "min16int", HcBaseMin16Int },
        { "min12int", HcBaseMin12Int },
        { "min16uint", HcBaseMin16Uint },
        { "double", HcBaseDouble },
        { "float", HcBaseFloat },
        { "dword", HcBaseUint },
        { "bool", HcBaseBool },
        { "half", HcBaseHalf },
        { "uint", HcBaseUint },
        { "int", HcBaseInt },
    };

    for (const auto& Entry : Bases)
    {
        size_t Size = strlen(Entry.Name);

        /* Minimum precision types came with d3dcompiler_47 */
        if (Entry.Base >= HcBaseMin16Float && Entry.Base <= HcBaseMin16Uint && HcVersion.Number < 46)
            continue;
        if (Name.compare(0, Size, Entry.Name) == 0)
        {
            *Base = Entry.Base;
            *Length = Size;
            return TRUE;
        }
    }

    *Base = HcBaseVoid;
    *Length = 0;
    return FALSE;
}

static HC_OBJECT
HcObjectFromName(
    _In_ const std::string& Name)
{
    static const struct
    {
        PCSTR Name;
        HC_OBJECT Object;
    } Objects[] = {
        { "SamplerState", HcObjectSampler },
        { "sampler_state", HcObjectSampler },
        { "sampler", HcObjectSampler },
        { "SamplerComparisonState", HcObjectSamplerComparison },
        { "sampler1D", HcObjectSampler1D },
        { "sampler2D", HcObjectSampler2D },
        { "sampler3D", HcObjectSampler3D },
        { "samplerCUBE", HcObjectSamplerCube },
        { "texture", HcObjectTexture },
        { "Texture", HcObjectTexture },
        { "texture1D", HcObjectTexture1D },
        { "Texture1D", HcObjectTexture1D },
        { "Texture1DArray", HcObjectTexture1DArray },
        { "texture2D", HcObjectTexture2D },
        { "Texture2D", HcObjectTexture2D },
        { "Texture2DArray", HcObjectTexture2DArray },
        { "Texture2DMS", HcObjectTexture2DMS },
        { "Texture2DMSArray", HcObjectTexture2DMSArray },
        { "texture3D", HcObjectTexture3D },
        { "Texture3D", HcObjectTexture3D },
        { "textureCUBE", HcObjectTextureCube },
        { "TextureCube", HcObjectTextureCube },
        { "TextureCubeArray", HcObjectTextureCubeArray },
        { "Buffer", HcObjectBuffer },
        { "StructuredBuffer", HcObjectStructuredBuffer },
        { "ByteAddressBuffer", HcObjectByteAddressBuffer },
        { "RWTexture1D", HcObjectRWTexture1D },
        { "RWTexture1DArray", HcObjectRWTexture1DArray },
        { "RWTexture2D", HcObjectRWTexture2D },
        { "RWTexture2DArray", HcObjectRWTexture2DArray },
        { "RWTexture3D", HcObjectRWTexture3D },
        { "RWBuffer", HcObjectRWBuffer },
        { "RWStructuredBuffer", HcObjectRWStructuredBuffer },
        { "RWByteAddressBuffer", HcObjectRWByteAddressBuffer },
        { "AppendStructuredBuffer", HcObjectAppendStructuredBuffer },
        { "ConsumeStructuredBuffer", HcObjectConsumeStructuredBuffer },
        { "InputPatch", HcObjectInputPatch },
        { "OutputPatch", HcObjectOutputPatch },
        { "PointStream", HcObjectPointStream },
        { "LineStream", HcObjectLineStream },
        { "TriangleStream", HcObjectTriangleStream },
    };

    for (const auto& Entry : Objects)
    {
        if (Name != Entry.Name)
            continue;

        /* Structured, raw and unordered access objects are names d3dcompiler_40 introduced */
        if (Entry.Object >= HcObjectStructuredBuffer && Entry.Object <= HcObjectConsumeStructuredBuffer && HcVersion.Number < 40)
            return HcObjectNone;
        return Entry.Object;
    }

    return HcObjectNone;
}

/* Scalar, vector and matrix names like float, float3 and int2x2 */
const HC_TYPE*
HcParser::BuiltinType(
    _In_ const std::string& Name)
{
    HC_BASE Base;
    size_t Length;
    UINT Rows;
    UINT Columns;

    if (Name == "void")
        return Program.VoidType();
    if (Name == "string")
        return Program.StringType();
    if (Name == "vector")
        return Program.Vector(HcBaseFloat, 4);
    if (Name == "matrix")
        return Program.Matrix(HcBaseFloat, 4, 4, 0);

    if (!HcParseBaseName(Name, &Base, &Length))
        return nullptr;

    if (Length == Name.size())
    {
        /* dword keeps its own name in reflection */
        if (Name == "dword")
            return Program.WithAlias(Program.Scalar(Base), Name);
        return Program.Scalar(Base);
    }

    /* d3dcompiler_41 and 42 know double, double1 and double2 only */
    if (Base == HcBaseDouble && (HcVersion.Number == 41 || HcVersion.Number == 42) && !(Name.size() == Length + 1 && Name[Length] >= '1' && Name[Length] <= '2'))
        return nullptr;

    if (Name.size() == Length + 1 && Name[Length] >= '1' && Name[Length] <= '4')
        return Program.Vector(Base, Name[Length] - '0');

    if (Name.size() == Length + 3 && Name[Length] >= '1' && Name[Length] <= '4' && Name[Length + 1] == 'x' &&
        Name[Length + 2] >= '1' && Name[Length + 2] <= '4')
    {
        Rows = Name[Length] - '0';
        Columns = Name[Length + 2] - '0';
        return Program.Matrix(Base, Rows, Columns, 0);
    }

    return nullptr;
}

BOOL
HcParser::IsTypeStart(
    _In_ UINT AheadCount)
{
    const HC_TOKEN& Token = Peek(AheadCount);
    HC_SYMBOL* Symbol;

    if (Token.Kind != HcTokenIdentifier)
        return FALSE;

    if (Token.Text == "struct" || Token.Text == "class" || Token.Text == "interface" || Token.Text == "unsigned" ||
        Token.Text == "const" || Token.Text == "row_major" || Token.Text == "column_major" || Token.Text == "snorm" ||
        Token.Text == "unorm")
    {
        return TRUE;
    }

    if (BuiltinType(Token.Text) != nullptr || HcObjectFromName(Token.Text) != HcObjectNone)
        return TRUE;

    Symbol = Lookup(Token.Text);
    return Symbol != nullptr && Symbol->Type != nullptr && Symbol->Variable == nullptr;
}

/* Declarations */

static BOOL
HcStorageWord(
    _In_ const std::string& Word,
    _Out_ UINT* Storage,
    _Out_ UINT* Modifier)
{
    static const struct
    {
        PCSTR Name;
        UINT Storage;
        UINT Modifier;
    } Words[] = {
        { "static", HC_STORE_STATIC, 0 },
        { "uniform", HC_STORE_UNIFORM, 0 },
        { "extern", HC_STORE_EXTERN, 0 },
        { "shared", HC_STORE_SHARED, 0 },
        { "groupshared", HC_STORE_GROUPSHARED, 0 },
        { "volatile", HC_STORE_VOLATILE, 0 },
        { "precise", HC_STORE_PRECISE, 0 },
        { "const", HC_STORE_CONST, HC_TYPE_CONST },
        { "in", HC_STORE_IN, 0 },
        { "out", HC_STORE_OUT, 0 },
        { "inout", HC_STORE_INOUT, 0 },
        { "linear", HC_STORE_LINEAR, 0 },
        { "centroid", HC_STORE_CENTROID, 0 },
        { "nointerpolation", HC_STORE_NOINTERPOLATION, 0 },
        { "noperspective", HC_STORE_NOPERSPECTIVE, 0 },
        { "row_major", 0, HC_TYPE_ROW_MAJOR },
        { "column_major", 0, HC_TYPE_COLUMN_MAJOR },
        { "snorm", 0, HC_TYPE_SNORM },
        { "unorm", 0, HC_TYPE_UNORM },
    };

    for (const auto& Entry : Words)
    {
        if (Word == Entry.Name)
        {
            *Storage = Entry.Storage;
            *Modifier = Entry.Modifier;
            return TRUE;
        }
    }

    *Storage = 0;
    *Modifier = 0;
    return FALSE;
}

BOOL
HcParser::ParseDeclSpec(
    _Out_ HC_DECL_SPEC& Spec,
    _In_ BOOL Required)
{
    Spec = HC_DECL_SPEC();
    Spec.Location = Here();

    for (;;)
    {
        const HC_TOKEN& Token = Peek();
        UINT Storage;
        UINT Modifier;

        if (Fatal || Token.Kind != HcTokenIdentifier)
            break;

        if (HcStorageWord(Token.Text, &Storage, &Modifier))
        {
            Spec.Storage |= Storage;
            Spec.TypeModifiers |= Modifier;
            Advance();
            continue;
        }

        if (Token.Text == "inline")
        {
            Spec.Inline = TRUE;
            Advance();
            continue;
        }

        /* Words that are modifiers only in front of a type */
        if ((Token.Text == "sample" || Token.Text == "point" || Token.Text == "line" || Token.Text == "triangle" ||
             Token.Text == "lineadj" || Token.Text == "triangleadj") &&
            IsTypeStart(1))
        {
            if (Token.Text == "sample")
                Spec.Storage |= HC_STORE_SAMPLE;
            else if (Token.Text == "point")
                Spec.Storage |= HC_STORE_POINT;
            else if (Token.Text == "line")
                Spec.Storage |= HC_STORE_LINE;
            else if (Token.Text == "triangle")
                Spec.Storage |= HC_STORE_TRIANGLE;
            else if (Token.Text == "lineadj")
                Spec.Storage |= HC_STORE_LINEADJ;
            else
                Spec.Storage |= HC_STORE_TRIANGLEADJ;
            Advance();
            continue;
        }

        break;
    }

    if (Fatal)
        return FALSE;

    if (!IsTypeStart(0))
    {
        if (Required && Peek().Kind == HcTokenIdentifier && Lookup(Peek().Text) == nullptr &&
            (Peek(1).Kind == HcTokenIdentifier || IsPunct("<", 1)))
        {
            UnknownTypeError(FALSE);
        }
        else if (Required)
        {
            SyntaxError();
        }
        return FALSE;
    }

    Spec.Type = ParseType();
    if (Spec.Type == nullptr)
        return FALSE;

    /* Trailing const, as in float const x */
    while (IsWord("const"))
    {
        Spec.Storage |= HC_STORE_CONST;
        Advance();
    }

    if (Spec.Type->Shape == HcShapeMatrix || (Spec.Type->Shape == HcShapeArray && Spec.Type->Base != HcBaseVoid))
    {
        UINT Major = Spec.TypeModifiers & (HC_TYPE_ROW_MAJOR | HC_TYPE_COLUMN_MAJOR);

        if (Major == 0 && (Spec.Type->Modifiers & (HC_TYPE_ROW_MAJOR | HC_TYPE_COLUMN_MAJOR)) == 0)
        {
            if (PackMatrix == HC_PACK_MATRIX_ROW || (Program.Options.Flags1 & D3DCOMPILE_PACK_MATRIX_ROW_MAJOR))
                Major = HC_TYPE_ROW_MAJOR;
            else
                Major = HC_TYPE_COLUMN_MAJOR;
            if (PackMatrix == HC_PACK_MATRIX_COLUMN)
                Major = HC_TYPE_COLUMN_MAJOR;
        }

        if (Major != 0)
            Spec.Type = Program.WithModifiers(Spec.Type, Major);
    }

    return TRUE;
}

const HC_TYPE*
HcParser::ParseType(VOID)
{
    HC_TOKEN Token = Peek();
    const HC_TYPE* Type;
    HC_OBJECT Object;
    HC_SYMBOL* Symbol;

    if (Token.Kind != HcTokenIdentifier)
    {
        SyntaxError();
        return nullptr;
    }

    if (Token.Text == "struct" || Token.Text == "class" || Token.Text == "interface")
    {
        std::string Name;
        HC_LOCATION Where = Token.Location;
        UINT Kind = Token.Text == "class" ? 1 : Token.Text == "interface" ? 2 : 0;

        Advance();
        if (Peek().Kind == HcTokenIdentifier)
        {
            Name = Peek().Text;
            Where = Peek().Location;
            Advance();
        }

        if (IsPunct("{") || (Kind == 1 && IsPunct(":")))
            return ParseStructBody(Name, Where, Kind);

        Symbol = Lookup(Name);
        if (Symbol == nullptr || Symbol->Type == nullptr || Symbol->Type->Shape != HcShapeStruct)
        {
            Diag.Error(&Where, 3000, "unrecognized identifier '%s'", Name.c_str());
            Fatal = TRUE;
            return nullptr;
        }

        return Symbol->Type;
    }

    if (Token.Text == "unsigned")
    {
        Advance();
        if (AcceptWord("int"))
            return Program.Scalar(HcBaseUint);
        return Program.Scalar(HcBaseUint);
    }

    if (Token.Text == "vector" && IsPunct("<", 1))
    {
        const HC_TYPE* Element;
        INT Size = 4;

        Advance();
        Advance();
        Element = ParseType();
        if (Element == nullptr || !ExpectPunct(","))
            return nullptr;
        if (Peek().Kind != HcTokenInteger)
        {
            SyntaxError();
            return nullptr;
        }
        Size = (INT)Peek().IntValue;
        Advance();
        if (!ExpectPunct(">"))
            return nullptr;
        if (Size < 1 || Size > 4)
            Size = 4;
        return Program.Vector(Element->Base, Size);
    }

    if (Token.Text == "matrix" && IsPunct("<", 1))
    {
        const HC_TYPE* Element;
        INT Rows;
        INT Columns;

        Advance();
        Advance();
        Element = ParseType();
        if (Element == nullptr || !ExpectPunct(","))
            return nullptr;
        if (Peek().Kind != HcTokenInteger)
        {
            SyntaxError();
            return nullptr;
        }
        Rows = (INT)Peek().IntValue;
        Advance();
        if (!ExpectPunct(","))
            return nullptr;
        if (Peek().Kind != HcTokenInteger)
        {
            SyntaxError();
            return nullptr;
        }
        Columns = (INT)Peek().IntValue;
        Advance();
        if (!ExpectPunct(">"))
            return nullptr;
        return Program.Matrix(Element->Base, Rows, Columns, 0);
    }

    Type = BuiltinType(Token.Text);
    if (Type != nullptr)
    {
        Advance();
        return Type;
    }

    Object = HcObjectFromName(Token.Text);
    if (Object != HcObjectNone)
    {
        const HC_TYPE* Inner = nullptr;
        UINT Samples = 0;

        Advance();
        if (IsPunct("<"))
        {
            Advance();
            if (Peek().Kind == HcTokenIdentifier)
            {
                HC_DECL_SPEC InnerSpec;

                if (!ParseDeclSpec(InnerSpec, TRUE))
                    return nullptr;
                Inner = InnerSpec.Type;
                if (InnerSpec.TypeModifiers & (HC_TYPE_UNORM | HC_TYPE_SNORM))
                {
                    HC_TYPE Copy = *Inner;

                    Inner = Program.WithAlias(Inner, (InnerSpec.TypeModifiers & HC_TYPE_UNORM ? "unorm " : "snorm ") +
                                                         HcTypeName(Inner));
                    (VOID)Copy;
                }
            }

            if (AcceptPunct(","))
            {
                if (Peek().Kind != HcTokenInteger)
                {
                    SyntaxError();
                    return nullptr;
                }
                Samples = (UINT)Peek().IntValue;
                Advance();
            }

            if (IsPunct(">>"))
            {
                /* Nested template closers: keep one '>' for the outer level */
                Ahead.front().Text = ">";
            }
            else if (!ExpectPunct(">"))
            {
                return nullptr;
            }
        }

        if (Inner == nullptr)
        {
            if (HcIsTextureObject(Object) || Object == HcObjectBuffer || Object == HcObjectRWBuffer ||
                (Object >= HcObjectRWTexture1D && Object <= HcObjectRWTexture3D))
            {
                Inner = Program.Vector(HcBaseFloat, 4);
            }
        }

        return Program.ObjectType(Object, Inner, Samples);
    }

    Symbol = Lookup(Token.Text);
    if (Symbol != nullptr && Symbol->Type != nullptr)
    {
        Advance();
        return Symbol->Type;
    }

    SyntaxError();
    return nullptr;
}

const HC_TYPE*
HcParser::ParseStructBody(
    _In_ const std::string& Name,
    _In_ const HC_LOCATION& Location,
    _In_ UINT Kind)
{
    HC_STRUCT* Struct = Program.NewStruct();
    const HC_TYPE* Type;

    Struct->Name = Name;
    Struct->Location = Location;
    Struct->Class = Kind == 1;
    Struct->Interface = Kind == 2;
    Type = Program.StructType(Struct);
    if (Kind != 0)
        Program.Classes.push_back(Struct);

    /* The name is usable inside its own body, for error messages at least */
    if (!Name.empty())
        Declare(Name).Type = Type;

    /* A class lists the interfaces it implements */
    if (Kind == 1 && AcceptPunct(":"))
    {
        do
        {
            HC_SYMBOL* Base = Peek().Kind == HcTokenIdentifier ? Lookup(Peek().Text) : nullptr;

            if (Base == nullptr || Base->Type == nullptr || Base->Type->Shape != HcShapeStruct ||
                !(Base->Type->Struct->Interface || Base->Type->Struct->Class))
            {
                SyntaxError();
                return nullptr;
            }
            Struct->Bases.push_back(Base->Type->Struct);
            Advance();
        } while (AcceptPunct(","));
    }

    if (!ExpectPunct("{"))
        return nullptr;

    while (!Fatal && !IsPunct("}"))
    {
        HC_DECL_SPEC Spec;

        if (!ParseDeclSpec(Spec, TRUE))
            return nullptr;

        /* Methods of classes and interfaces */
        if (Kind != 0 && Peek().Kind == HcTokenIdentifier && IsPunct("(", 1))
        {
            std::vector<HC_ATTRIBUTE> None;
            HC_STRUCT* Outer = CurrentClass;
            std::string Method = Peek().Text;
            HC_LOCATION Where = Peek().Location;

            Advance();
            CurrentClass = Struct;
            ParseFunction(Spec, Method, Where, None);
            CurrentClass = Outer;
            continue;
        }

        for (;;)
        {
            HC_FIELD Field;

            if (Peek().Kind != HcTokenIdentifier)
            {
                SyntaxError();
                return nullptr;
            }

            Field.Name = Peek().Text;
            Field.Location = Peek().Location;
            Field.Storage = Spec.Storage;
            Advance();
            Field.Type = ParseArraySuffix(Spec.Type);
            if (Field.Type == nullptr)
                return nullptr;

            ParseSemanticsAndRegisters(&Field.Semantic, nullptr);
            for (const HC_FIELD& Existing : Struct->Fields)
            {
                if (Existing.Name == Field.Name)
                {
                    Diag.Error(&Field.Location, 3003, "redefinition of '%s'", Field.Name.c_str());
                    break;
                }
            }

            Struct->Fields.push_back(Field);
            if (!AcceptPunct(","))
                break;
        }

        if (!ExpectPunct(";"))
            return nullptr;
    }

    if (!ExpectPunct("}"))
        return nullptr;

    return Type;
}

const HC_TYPE*
HcParser::ParseArraySuffix(
    _In_ const HC_TYPE* Type)
{
    std::vector<UINT> Sizes;

    while (!Fatal && IsPunct("["))
    {
        HC_EXPR* Size;
        INT Count = 0;
        HC_LOCATION Where;

        Advance();
        if (IsPunct("]"))
        {
            /* Unsized arrays take their size from the initializer */
            Advance();
            Sizes.push_back(0);
            continue;
        }

        Where = Here();
        Size = ParseExpression();
        if (Size == nullptr || !ExpectPunct("]"))
            return nullptr;

        if (!EvaluateInt(Size, &Count))
        {
            Diag.Error(&Size->Location, 3058, "array dimensions must be literal scalar expressions");
            Count = 1;
        }
        else if (Count <= 0)
        {
            Diag.Error(&Size->Location, 3059, "array dimension must be between 1 and 65536");
            Count = 1;
        }

        Sizes.push_back((UINT)Count);
    }

    for (size_t Index = Sizes.size(); Index-- > 0;)
        Type = Program.Array(Type, Sizes[Index]);

    return Type;
}

static VOID
HcSplitSemantic(
    _Inout_ HC_SEMANTIC& Semantic)
{
    size_t End = Semantic.Text.size();

    while (End > 0 && Semantic.Text[End - 1] >= '0' && Semantic.Text[End - 1] <= '9')
        End--;

    Semantic.Name = Semantic.Text.substr(0, End);
    Semantic.Index = End < Semantic.Text.size() ? (UINT)strtoul(Semantic.Text.c_str() + End, nullptr, 10) : 0;
}

VOID
HcParser::ParseSemanticsAndRegisters(
    _Inout_ HC_SEMANTIC* Semantic,
    _Inout_opt_ HC_BINDING* Binding)
{
    while (!Fatal && IsPunct(":"))
    {
        HC_LOCATION Colon = Here();

        Advance();

        if (IsWord("register"))
        {
            HC_LOCATION Where = Here();
            std::string Name;

            Advance();
            if (!ExpectPunct("("))
                return;

            if (Peek().Kind != HcTokenIdentifier)
            {
                SyntaxError();
                return;
            }

            HC_LOCATION Arguments = Peek().Location;

            Name = Peek().Text;
            Advance();

            /* An optional shader profile comes first; a register followed by a space is not one */
            if (Name.find('_') != std::string::npos && AcceptPunct(","))
            {
                if (Peek().Kind != HcTokenIdentifier)
                {
                    SyntaxError();
                    return;
                }
                Name = Peek().Text;
                Advance();
            }

            if (Binding != nullptr && Name.size() >= 1)
            {
                CHAR Kind = (CHAR)tolower((UCHAR)Name[0]);

                Binding->Kind = Kind;
                Binding->Index = Name.size() > 1 ? (UINT)strtoul(Name.c_str() + 1, nullptr, 10) : 0;
                Binding->HasRegister = TRUE;
                Binding->Location = SpanFrom(Where);
            }

            if (AcceptPunct("["))
            {
                if (Peek().Kind == HcTokenInteger && Binding != nullptr)
                    Binding->Index += (UINT)Peek().IntValue;
                Advance();
                if (!ExpectPunct("]"))
                    return;
            }

            if (AcceptPunct(","))
            {
                BOOL Space = Peek().Kind == HcTokenIdentifier && Peek().Text.compare(0, 5, "space") == 0;

                if (Space && Binding != nullptr)
                    Binding->Space = (UINT)strtoul(Peek().Text.c_str() + 5, nullptr, 10);
                Advance();
                if (Space && !SpaceReported && (Program.Options.Major != 5 || Program.Options.Minor < 1) && Program.Options.Stage != 'e')
                {
                    HC_LOCATION Span = SpanFrom(Arguments);

                    Diag.Error(&Span, 3721, "space is only supported for shader targets 5.1 and higher");
                    SpaceReported = TRUE;
                }
            }

            if (!ExpectPunct(")"))
                return;
            continue;
        }

        if (IsWord("packoffset"))
        {
            std::string Name;

            Advance();
            if (!ExpectPunct("("))
                return;
            if (Peek().Kind != HcTokenIdentifier)
            {
                SyntaxError();
                return;
            }

            Name = Peek().Text;
            Advance();
            if (Binding != nullptr)
            {
                Binding->HasPackOffset = TRUE;
                Binding->PackRegister = Name.size() > 1 ? (UINT)strtoul(Name.c_str() + 1, nullptr, 10) : 0;
                Binding->PackComponent = 0;
            }

            if (AcceptPunct("."))
            {
                if (Peek().Kind == HcTokenIdentifier && Binding != nullptr && !Peek().Text.empty())
                {
                    CHAR Component = Peek().Text[0];

                    Binding->PackComponent = Component == 'y' || Component == 'g'   ? 1
                                             : Component == 'z' || Component == 'b' ? 2
                                             : Component == 'w' || Component == 'a' ? 3
                                                                                    : 0;
                }
                Advance();
            }

            if (!ExpectPunct(")"))
                return;
            continue;
        }

        if (Peek().Kind != HcTokenIdentifier)
        {
            SyntaxError();
            return;
        }

        if (Semantic != nullptr)
        {
            Semantic->Text = Peek().Text;
            /* Messages about the semantic cover it from the colon on */
            Semantic->Location = Peek().Location;
            Semantic->Location.Line = Colon.Line;
            Semantic->Location.Column = Colon.Column;
            HcSplitSemantic(*Semantic);
        }
        Advance();
    }
}

VOID
HcParser::ParseAnnotations(
    _In_opt_ const VOID* Owner)
{
    HcFxParseAnnotations(*this, Owner, nullptr);
}

VOID
HcParser::ParseAttributes(
    _Inout_ std::vector<HC_ATTRIBUTE>& Attributes)
{
    while (!Fatal && IsPunct("["))
    {
        HC_ATTRIBUTE Attribute;

        Advance();
        if (Peek().Kind != HcTokenIdentifier)
        {
            SyntaxError();
            return;
        }

        Attribute.Name = Peek().Text;
        Attribute.Location = Peek().Location;
        Advance();

        if (AcceptPunct("("))
        {
            while (!Fatal && !IsPunct(")"))
            {
                if (Peek().Kind == HcTokenString)
                {
                    Attribute.Strings.push_back(Peek().StringValue);
                    Attribute.Args.push_back(nullptr);
                    Advance();
                }
                else
                {
                    HC_EXPR* Arg = ParseAssignment();

                    if (Arg == nullptr)
                        return;
                    Attribute.Args.push_back(Arg);
                    Attribute.Strings.emplace_back();
                }

                if (!AcceptPunct(","))
                    break;
            }

            if (!ExpectPunct(")"))
                return;
        }

        if (!ExpectPunct("]"))
            return;

        Attributes.push_back(Attribute);
    }
}

VOID
HcParser::ParseTypedef(VOID)
{
    HC_DECL_SPEC Spec;

    Advance();
    if (!ParseDeclSpec(Spec, TRUE))
        return;

    for (;;)
    {
        std::string Name;
        const HC_TYPE* Type;

        if (Peek().Kind != HcTokenIdentifier)
        {
            SyntaxError();
            return;
        }

        Name = Peek().Text;
        Advance();
        Type = ParseArraySuffix(Spec.Type);
        if (Type == nullptr)
            return;
        if (Type->Shape != HcShapeStruct)
            Type = Program.WithAlias(Type, Name);
        Declare(Name).Type = Type;

        if (!AcceptPunct(","))
            break;
    }

    ExpectPunct(";");
}

VOID
HcParser::ParseBuffer(
    _In_ BOOL Texture)
{
    HC_BUFFER* Buffer = Program.NewBuffer();
    HC_SEMANTIC Ignored;

    Advance();
    Buffer->Texture = Texture;
    Buffer->Location = Here();
    if (Peek().Kind != HcTokenIdentifier)
    {
        SyntaxError();
        return;
    }

    Buffer->Name = Peek().Text;
    Advance();
    ParseSemanticsAndRegisters(&Ignored, &Buffer->Binding);
    HcFxParseBufferStart(*this, Buffer);
    if (!ExpectPunct("{"))
        return;

    while (!Fatal && !IsPunct("}"))
    {
        HC_DECL_SPEC Spec;

        if (AcceptPunct(";"))
            continue;
        if (!ParseDeclSpec(Spec, TRUE))
            return;
        ParseDeclarators(Spec, HcVarGlobal, nullptr, Buffer);
    }

    if (!ExpectPunct("}"))
        return;
    AcceptPunct(";");

    Buffer->Order = (UINT)Program.Buffers.size();
    Program.Buffers.push_back(Buffer);
}

HC_EXPR*
HcParser::ParseInitializer(VOID)
{
    HC_LOCATION Start = Here();
    HC_EXPR* List;

    if (!IsPunct("{"))
        return ParseAssignment();

    Advance();
    List = Program.NewExpr(HcExprInitList, Start);
    while (!Fatal && !IsPunct("}"))
    {
        HC_EXPR* Item = ParseInitializer();

        if (Item == nullptr)
            return nullptr;
        List->Args.push_back(Item);
        if (!AcceptPunct(","))
            break;
    }

    if (!ExpectPunct("}"))
        return nullptr;

    List->Location = SpanFrom(Start);
    List->Type = Program.VoidType();
    return List;
}

VOID
HcParser::ParseDeclarators(
    _In_ const HC_DECL_SPEC& Spec,
    _In_ HC_VAR_KIND Kind,
    _Inout_opt_ HC_STMT* Into,
    _In_opt_ HC_BUFFER* Buffer)
{
    if (IsPunct(";"))
    {
        Advance();
        return;
    }

    for (;;)
    {
        HC_VARIABLE* Variable;
        HC_SYMBOL* Existing;
        HC_LOCATION NameLocation;

        if (Peek().Kind != HcTokenIdentifier)
        {
            SyntaxError();
            return;
        }

        Variable = Program.NewVariable();
        Variable->Name = Peek().Text;
        NameLocation = Peek().Location;
        Variable->Location = NameLocation;
        Variable->Kind = Kind;
        Variable->Storage = Spec.Storage;
        Advance();

        Variable->Type = ParseArraySuffix(Spec.Type);
        if (Variable->Type == nullptr)
            return;

        ParseSemanticsAndRegisters(&Variable->Semantic, &Variable->Binding);
        ParseAnnotations(Variable);

        if (AcceptPunct("="))
        {
            if (IsWord("sampler_state") || IsWord("SamplerState") || IsWord("SamplerComparisonState"))
            {
                Advance();
                HcFxParseStateBlocks(*this, Variable);
            }
            else if (IsPunct("{") && IsWord("sampler_state", 1))
                HcFxParseStateBlocks(*this, Variable);
            else if (!HcFxParseStrings(*this, Variable))
            {
                Variable->Init = ParseInitializer();
                if (Variable->Init == nullptr)
                    return;
            }
        }
        else if (IsPunct("{") && HcFxElementType(Variable->Type)->Shape == HcShapeObject)
        {
            HcFxParseStateBlocks(*this, Variable);
        }

        /*
         * Shader model 5.1 resource arrays may leave their size open; other unsized arrays need an initializer
         * and stay unsized after the error, so their indices are not checked again.
         */
        BOOL Open = Variable->Type->Shape == HcShapeArray && Variable->Type->Count == 0 && Variable->Init == nullptr &&
                    Program.Options.Stage != 'e';
        if (Open)
        {
            const HC_TYPE* Leaf = Variable->Type;

            while (Leaf->Shape == HcShapeArray)
                Leaf = Leaf->Element;
            if (Kind != HcVarGlobal || Leaf->Shape != HcShapeObject || Program.Options.Major != 5 || Program.Options.Minor < 1)
            {
                HC_LOCATION Span = SpanFrom(NameLocation);

                Diag.Error(&Span, 3074, "'%s': implicit array missing initial value", Variable->Name.c_str());
            }
        }

        /* Unsized arrays take the initializer length */
        if (Variable->Type->Shape == HcShapeArray && Variable->Type->Count == 0 && !Open)
        {
            UINT Elements = 1;

            if (Variable->Init != nullptr && Variable->Init->Kind == HcExprInitList)
            {
                UINT Total = 0;
                UINT Each = HcComponentCount(Variable->Type->Element);

                for (HC_EXPR* Item : Variable->Init->Args)
                    Total += Item->Type != nullptr && Item->Kind != HcExprInitList ? HcComponentCount(Item->Type)
                                                                                   : HcComponentCount(Variable->Type->Element);
                Elements = Each != 0 ? (Total + Each - 1) / Each : 1;
                if (Elements == 0)
                    Elements = 1;
            }
            Variable->Type = Program.Array(Variable->Type->Element, Elements);
        }

        if (Variable->Init != nullptr)
        {
            Variable->Init = ConvertInitializer(Variable->Init, Variable->Type, SpanFrom(NameLocation));

            /* A global const without static is still a uniform the application sets */
            if (Kind == HcVarGlobal && (Spec.Storage & HC_STORE_CONST) && !(Spec.Storage & HC_STORE_STATIC))
            {
                HC_LOCATION Where = SpanFrom(NameLocation);

                Diag.Warning(&Where, 3207,
                             "Initializer used on a global 'const' variable. This requires setting an external constant. "
                             "If a literal is desired, use 'static const' instead.");
            }
        }

        Existing = LookupLocal(Variable->Name);
        if (Existing != nullptr && (Existing->Variable != nullptr || !Existing->Functions.empty()))
            Diag.Error(&NameLocation, 3003, "redefinition of '%s'", Variable->Name.c_str());

        if ((Spec.Storage & HC_STORE_CONST) && Variable->Init == nullptr && Kind == HcVarLocal)
        {
            Diag.Error(&NameLocation, 3012, "'%s': missing initial value for const variable", Variable->Name.c_str());
        }

        /* Constant scalars and vectors fold for array sizes and case labels */
        if ((Spec.Storage & HC_STORE_CONST) && Variable->Init != nullptr &&
            (Kind == HcVarLocal || (Spec.Storage & HC_STORE_STATIC)))
        {
            std::vector<HC_SCALAR> Value;

            if (Evaluate(Variable->Init, Value))
            {
                Variable->HasConstant = TRUE;
                Variable->Constant = Value;
            }
        }

        Declare(Variable->Name).Variable = Variable;

        if (Kind == HcVarGlobal)
        {
            FinishGlobal(Variable, Buffer);
        }
        else if (Into != nullptr)
        {
            Into->Variables.push_back(Variable);
        }

        if (!AcceptPunct(","))
            break;
    }

    ExpectPunct(";");
}

VOID
HcParser::FinishGlobal(
    _Inout_ HC_VARIABLE* Variable,
    _In_opt_ HC_BUFFER* Buffer)
{
    const HC_TYPE* Type = Variable->Type;
    const HC_TYPE* Leaf = Type;

    Variable->Order = GlobalOrder++;
    Program.Globals.push_back(Variable);

    while (Leaf->Shape == HcShapeArray)
        Leaf = Leaf->Element;

    if (Variable->Storage & (HC_STORE_STATIC | HC_STORE_GROUPSHARED))
        return;
    if (Leaf->Shape == HcShapeObject || Leaf->Shape == HcShapeString)
        return;
    if (Leaf->Shape == HcShapeVoid)
        return;

    if (Leaf->Shape == HcShapeStruct && Leaf->Struct->Interface)
    {
        Variable->Offset = Program.InterfaceSlots;
        Variable->Size = Type->Shape == HcShapeArray ? Type->Count : 1;
        Program.InterfaceSlots += Variable->Size;
        Program.InterfaceVariables.push_back(Variable);
        return;
    }
    if (Leaf->Shape == HcShapeStruct && Leaf->Struct->Class && HcBufferSize(Leaf) == 0)
        return;

    /* Everything else is a uniform in a constant buffer */
    if (Buffer == nullptr)
    {
        if (Program.GlobalBuffer == nullptr)
        {
            Program.GlobalBuffer = Program.NewBuffer();
            Program.GlobalBuffer->Name = "$Globals";
        }
        Buffer = Program.GlobalBuffer;
    }

    Variable->Buffer = Buffer;
    Variable->Storage |= HC_STORE_UNIFORM;
    Buffer->Variables.push_back(Variable);

    if (Variable->Init != nullptr)
    {
        std::vector<HC_SCALAR> Value;

        if (Evaluate(Variable->Init, Value))
        {
            Variable->HasConstant = (Variable->Storage & HC_STORE_CONST) != 0 && FALSE;
            Variable->Constant = Value;
            Variable->HasDefault = TRUE;
        }
    }
}

BOOL
HcParser::ParseParameter(
    _Out_ HC_VARIABLE*& Parameter)
{
    HC_DECL_SPEC Spec;
    std::vector<HC_ATTRIBUTE> Attributes;

    Parameter = nullptr;
    ParseAttributes(Attributes);
    if (!ParseDeclSpec(Spec, TRUE))
        return FALSE;

    Parameter = Program.NewVariable();
    Parameter->Kind = HcVarParameter;
    Parameter->Storage = Spec.Storage;
    Parameter->Type = Spec.Type;
    Parameter->Location = Here();

    if (Peek().Kind == HcTokenIdentifier)
    {
        Parameter->Name = Peek().Text;
        Parameter->Location = Peek().Location;
        Advance();
    }

    Parameter->Type = ParseArraySuffix(Parameter->Type);
    if (Parameter->Type == nullptr)
        return FALSE;

    ParseSemanticsAndRegisters(&Parameter->Semantic, &Parameter->Binding);
    if (AcceptPunct("="))
    {
        Parameter->Init = ParseAssignment();
        if (Parameter->Init == nullptr)
            return FALSE;
        Parameter->Init = Convert(Parameter->Init, Parameter->Type, HcConvertImplicit, Parameter->Init->Location, nullptr);
    }

    if ((Parameter->Storage & HC_STORE_INOUT) == 0)
        Parameter->Storage |= HC_STORE_IN;
    return TRUE;
}

static BOOL
HcSameSignature(
    _In_ const HC_FUNCTION* Left,
    _In_ const HC_FUNCTION* Right)
{
    if (Left->Parameters.size() != Right->Parameters.size())
        return FALSE;

    for (size_t Index = 0; Index < Left->Parameters.size(); Index++)
    {
        if (!HcSameType(Left->Parameters[Index]->Type, Right->Parameters[Index]->Type))
            return FALSE;
    }

    return TRUE;
}

VOID
HcParser::ParseFunction(
    _In_ const HC_DECL_SPEC& Spec,
    _In_ const std::string& Name,
    _In_ const HC_LOCATION& NameLocation,
    _In_ std::vector<HC_ATTRIBUTE>& Attributes)
{
    HC_FUNCTION* Function = Program.NewFunction();
    HC_FUNCTION* Previous = nullptr;
    HC_SYMBOL* Symbol;
    HC_BINDING Ignored;

    Function->Name = Name;
    Function->ReturnType = Spec.Type;
    Function->NameLocation = NameLocation;
    Function->Location = Spec.Location;
    if (CurrentClass != nullptr)
    {
        Function->Owner = CurrentClass;
        Function->This = Program.NewVariable();
        Function->This->Name = "this";
        Function->This->Kind = HcVarParameter;
        Function->This->Type = Program.StructType(CurrentClass);
        Function->This->Location = NameLocation;
    }

    Advance();
    PushScope();

    if (IsWord("void") && IsPunct(")", 1))
        Advance();

    while (!Fatal && !IsPunct(")"))
    {
        HC_VARIABLE* Parameter;

        if (!ParseParameter(Parameter))
        {
            PopScope();
            return;
        }

        Function->Parameters.push_back(Parameter);
        if (!Parameter->Name.empty())
            Declare(Parameter->Name).Variable = Parameter;

        if (!AcceptPunct(","))
            break;
    }

    if (!ExpectPunct(")"))
    {
        PopScope();
        return;
    }

    Function->CloseLocation = LastEnd;
    ParseSemanticsAndRegisters(&Function->Semantic, &Ignored);

    for (const HC_ATTRIBUTE& Attribute : Attributes)
    {
        INT Value;

        if (Attribute.Name == "numthreads" && Attribute.Args.size() == 3)
        {
            for (UINT Index = 0; Index < 3; Index++)
            {
                if (Attribute.Args[Index] != nullptr && EvaluateInt(Attribute.Args[Index], &Value))
                    Function->Attributes.NumThreads[Index] = (UINT)Value;
            }
            Function->Attributes.HasNumThreads = TRUE;
        }
        else if (Attribute.Name == "maxvertexcount" && Attribute.Args.size() == 1 && Attribute.Args[0] != nullptr &&
                 EvaluateInt(Attribute.Args[0], &Value))
        {
            Function->Attributes.MaxVertexCount = (UINT)Value;
        }
        else if (Attribute.Name == "earlydepthstencil")
        {
            Function->Attributes.EarlyDepthStencil = TRUE;
        }
        else if (Attribute.Name == "domain" && !Attribute.Strings.empty())
        {
            Function->Attributes.Domain = Attribute.Strings[0];
        }
        else if (Attribute.Name == "partitioning" && !Attribute.Strings.empty())
        {
            Function->Attributes.Partitioning = Attribute.Strings[0];
        }
        else if (Attribute.Name == "outputtopology" && !Attribute.Strings.empty())
        {
            Function->Attributes.OutputTopology = Attribute.Strings[0];
        }
        else if (Attribute.Name == "outputcontrolpoints" && Attribute.Args.size() == 1 && Attribute.Args[0] != nullptr &&
                 EvaluateInt(Attribute.Args[0], &Value))
        {
            Function->Attributes.OutputControlPoints = (UINT)Value;
        }
        else if (Attribute.Name == "patchconstantfunc" && !Attribute.Strings.empty())
        {
            Function->Attributes.PatchConstantFunction = Attribute.Strings[0];
        }
        else if (Attribute.Name == "instance" && Attribute.Args.size() == 1 && Attribute.Args[0] != nullptr &&
                 EvaluateInt(Attribute.Args[0], &Value))
        {
            Function->Attributes.Instance = (UINT)Value;
        }
        else if (Attribute.Name == "maxtessfactor" && Attribute.Args.size() == 1 && Attribute.Args[0] != nullptr)
        {
            std::vector<HC_SCALAR> Factor;

            if (Evaluate(Attribute.Args[0], Factor) && !Factor.empty())
            {
                Function->Attributes.MaxTessFactor = HcIsFloatBase(Attribute.Args[0]->Type->Base)
                                                         ? Factor[0].Float
                                                         : (float)Factor[0].Int;
                Function->Attributes.HasMaxTessFactor = TRUE;
            }
        }
    }

    /* Link to an earlier prototype with the same parameters; methods belong to their class */
    Symbol = Scopes.size() >= 2 && CurrentClass == nullptr ? &Scopes[0][Name] : nullptr;
    if (CurrentClass != nullptr)
        CurrentClass->Methods.push_back(Function);
    if (Symbol != nullptr)
    {
        for (HC_FUNCTION* Known : Symbol->Functions)
        {
            if (HcSameSignature(Known, Function))
            {
                Previous = Known;
                break;
            }
        }
    }

    if (Previous == nullptr && Symbol != nullptr)
    {
        if (Symbol->Variable != nullptr)
            Diag.Error(&NameLocation, 3003, "redefinition of '%s'", Name.c_str());
        Symbol->Functions.push_back(Function);
        Program.Functions.push_back(Function);
    }

    if (IsPunct("{"))
    {
        HC_FUNCTION* Target = Previous != nullptr ? Previous : Function;

        if (Previous != nullptr && Previous->Defined)
        {
            Diag.Error(&NameLocation, 3003, "redefinition of '%s'", Name.c_str());
        }

        if (Previous != nullptr)
        {
            /* The definition's parameter names and semantics win */
            Previous->Parameters = Function->Parameters;
            if (!Function->Semantic.Text.empty())
                Previous->Semantic = Function->Semantic;
            if (Function->Attributes.HasNumThreads || !Function->Attributes.Domain.empty() ||
                Function->Attributes.MaxVertexCount != 0)
            {
                Previous->Attributes = Function->Attributes;
            }
            Previous->NameLocation = NameLocation;
            Previous->Location = Function->Location;
            Previous->CloseLocation = Function->CloseLocation;
        }

        CurrentFunction = Target;
        Target->Defined = TRUE;
        Target->Body = ParseBlock();
        CurrentFunction = nullptr;
    }
    else
    {
        ExpectPunct(";");
    }

    PopScope();
}

VOID
HcParser::ParseTopLevel(VOID)
{
    while (!Fatal && Peek().Kind != HcTokenEnd)
    {
        std::vector<HC_ATTRIBUTE> Attributes;
        HC_DECL_SPEC Spec;
        std::string Name;
        HC_LOCATION NameLocation;

        if (AcceptPunct(";"))
            continue;

        ParseAttributes(Attributes);
        if (Fatal)
            break;

        if (IsWord("typedef"))
        {
            ParseTypedef();
            continue;
        }

        if (IsWord("cbuffer") || IsWord("tbuffer"))
        {
            ParseBuffer(IsWord("tbuffer"));
            continue;
        }

        /* ConstantBuffer<T> Name is a constant buffer holding one variable of type T, both named Name; TextureBuffer<T> a tbuffer */
        if ((IsWord("ConstantBuffer") || IsWord("TextureBuffer")) && IsPunct("<", 1))
        {
            HC_BUFFER* Buffer = Program.NewBuffer();
            HC_VARIABLE* Variable = Program.NewVariable();
            const HC_TYPE* Inner;
            HC_SEMANTIC Ignored;

            /* Only shader model 5.1 knows the templates */
            if (Program.Options.Major != 5 || Program.Options.Minor < 1)
            {
                Diag.Error(&Peek().Location, 3000, "unrecognized identifier '%s'", Peek().Text.c_str());
                Fatal = TRUE;
                break;
            }
            Buffer->Texture = IsWord("TextureBuffer");
            Advance();
            Advance();
            Inner = ParseType();
            if (Inner == nullptr || !ExpectPunct(">") || Peek().Kind != HcTokenIdentifier)
            {
                SyntaxError();
                break;
            }
            /* Reflection describes a TextureBuffer<T> as $$Name and binds it as Name */
            Buffer->Name = Buffer->Texture ? "$$" + Peek().Text : Peek().Text;
            Buffer->Location = Peek().Location;
            Buffer->Template = TRUE;
            Variable->Name = Peek().Text;
            Variable->Location = Peek().Location;
            Variable->Kind = HcVarGlobal;
            if (Inner->Shape != HcShapeStruct)
                Diag.Error(&Peek().Location, 3594, "D3D12 constant/texture buffer template element can only be a struct");
            Advance();

            /* An array of them is one binding of several buffers, each holding one T */
            Variable->Type = ParseArraySuffix(Inner);
            if (Variable->Type == nullptr)
                break;
            for (const HC_TYPE* Level = Variable->Type; Level->Shape == HcShapeArray; Level = Level->Element)
                Buffer->Count *= Level->Count;
            ParseSemanticsAndRegisters(&Ignored, &Buffer->Binding);
            ExpectPunct(";");
            Declare(Variable->Name).Variable = Variable;
            FinishGlobal(Variable, Buffer);
            Buffer->Order = (UINT)Program.Buffers.size();
            Program.Buffers.push_back(Buffer);
            continue;
        }

        if (HcFxParseTopLevel(*this))
            continue;

        if (!ParseDeclSpec(Spec, TRUE))
            break;

        if (AcceptPunct(";"))
            continue;

        if (Peek().Kind != HcTokenIdentifier)
        {
            SyntaxError();
            break;
        }

        if (IsPunct("(", 1))
        {
            Name = Peek().Text;
            NameLocation = Peek().Location;
            Advance();
            ParseFunction(Spec, Name, NameLocation, Attributes);
            continue;
        }

        ParseDeclarators(Spec, HcVarGlobal, nullptr, nullptr);
    }
}

/* Statements */

HC_STMT*
HcParser::ParseBlock(VOID)
{
    HC_STMT* Block = Program.NewStmt(HcStmtBlock, Here());

    if (!ExpectPunct("{"))
        return nullptr;

    PushScope();
    while (!Fatal && !IsPunct("}"))
    {
        HC_STMT* Statement;

        if (Peek().Kind == HcTokenEnd)
        {
            SyntaxError();
            break;
        }

        Statement = ParseStatement();
        if (Statement == nullptr)
            break;
        Block->List.push_back(Statement);
        if (Undeclared != 0)
        {
            Fatal = TRUE;
            break;
        }
    }
    PopScope();

    if (Fatal)
        return nullptr;

    if (!ExpectPunct("}"))
        return nullptr;

    Block->Location = SpanFrom(Block->Location);
    return Block;
}

HC_STMT*
HcParser::ParseLocalDeclaration(VOID)
{
    HC_STMT* Statement = Program.NewStmt(HcStmtDecl, Here());
    HC_DECL_SPEC Spec;

    if (!LocalSeen)
    {
        LocalSeen = TRUE;
        Pp.SetLocalDeclarationSeen();
    }

    if (!ParseDeclSpec(Spec, TRUE))
        return nullptr;

    ParseDeclarators(Spec, HcVarLocal, Statement, nullptr);
    if (Fatal)
        return nullptr;

    Statement->Location = SpanFrom(Statement->Location);
    return Statement;
}

static BOOL
HcIsStorageStart(
    _In_ const HC_TOKEN& Token)
{
    UINT Storage;
    UINT Modifier;

    return Token.Kind == HcTokenIdentifier && HcStorageWord(Token.Text, &Storage, &Modifier);
}

/* Words that start statements or are reserved, never a type name */
static BOOL
HcIsPlainName(
    _In_ const std::string& Word)
{
    static const PCSTR Reserved[] = {
        "else", "case", "default", "typedef", "register", "packoffset", "in", "out", "inout", "true", "false",
        "asm", "asm_fragment", "technique", "technique10", "technique11", "pass", "inline", "extern", "return",
        "break", "continue", "discard", "do", "for", "if", "switch", "while", "sizeof",
    };

    for (PCSTR Name : Reserved)
    {
        if (Word == Name)
            return FALSE;
    }
    return TRUE;
}

HC_STMT*
HcParser::ParseStatement(VOID)
{
    std::vector<HC_ATTRIBUTE> Attributes;
    HC_LOCATION Start;
    HC_STMT* Statement;
    UINT Flags = 0;
    UINT Unroll = 0;

    ParseAttributes(Attributes);
    if (Fatal)
        return nullptr;

    for (const HC_ATTRIBUTE& Attribute : Attributes)
    {
        INT Value;

        if (Attribute.Name == "unroll")
        {
            Flags |= HC_ATTR_UNROLL;
            if (!Attribute.Args.empty() && Attribute.Args[0] != nullptr && EvaluateInt(Attribute.Args[0], &Value))
                Unroll = (UINT)Value;
        }
        else if (Attribute.Name == "loop")
        {
            Flags |= HC_ATTR_LOOP;
        }
        else if (Attribute.Name == "fastopt")
        {
            Flags |= HC_ATTR_FASTOPT;
        }
        else if (Attribute.Name == "allow_uav_condition")
        {
            Flags |= HC_ATTR_ALLOW_UAV_CONDITION;
        }
        else if (Attribute.Name == "branch")
        {
            Flags |= HC_ATTR_BRANCH;
        }
        else if (Attribute.Name == "flatten")
        {
            Flags |= HC_ATTR_FLATTEN;
        }
        else if (Attribute.Name == "forcecase")
        {
            Flags |= HC_ATTR_FORCECASE;
        }
        else if (Attribute.Name == "call")
        {
            Flags |= HC_ATTR_CALL;
        }
    }

    Start = Here();

    if (IsPunct("{"))
    {
        Statement = ParseBlock();
        if (Statement != nullptr)
            Statement->Attributes = Flags;
        return Statement;
    }

    if (AcceptPunct(";"))
        return Program.NewStmt(HcStmtEmpty, Start);

    if (IsWord("if"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtIf, Start);
        Statement->Attributes = Flags;
        if (!ExpectPunct("("))
            return nullptr;
        Statement->Condition = ParseExpression();
        if (Statement->Condition == nullptr || !ExpectPunct(")"))
            return nullptr;
        Statement->HeaderLocation = SpanFrom(Start);
        Statement->Condition = ToCondition(Statement->Condition);
        Statement->Body = ParseStatement();
        if (Statement->Body == nullptr)
            return nullptr;
        if (AcceptWord("else"))
        {
            Statement->Else = ParseStatement();
            if (Statement->Else == nullptr)
                return nullptr;
        }
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("for"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtFor, Start);
        Statement->Attributes = Flags;
        Statement->UnrollCount = Unroll;
        if (!ExpectPunct("("))
            return nullptr;

        if (IsTypeStart(0) || HcIsStorageStart(Peek()))
        {
            Statement->Init = ParseLocalDeclaration();
            if (Statement->Init == nullptr)
                return nullptr;
        }
        else if (!AcceptPunct(";"))
        {
            HC_STMT* Init = Program.NewStmt(HcStmtExpr, Here());

            Init->Expr = ParseExpression();
            if (Init->Expr == nullptr || !ExpectPunct(";"))
                return nullptr;
            Statement->Init = Init;
        }

        if (!IsPunct(";"))
        {
            Statement->Condition = ParseExpression();
            if (Statement->Condition == nullptr)
                return nullptr;
            Statement->Condition = ToCondition(Statement->Condition);
        }
        if (!ExpectPunct(";"))
            return nullptr;

        if (!IsPunct(")"))
        {
            Statement->Step = ParseExpression();
            if (Statement->Step == nullptr)
                return nullptr;
        }
        if (!ExpectPunct(")"))
            return nullptr;
        Statement->HeaderLocation = SpanFrom(Start);

        LoopDepth++;
        Statement->Body = ParseStatement();
        LoopDepth--;
        if (Statement->Body == nullptr)
            return nullptr;
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("while"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtWhile, Start);
        Statement->Attributes = Flags;
        Statement->UnrollCount = Unroll;
        if (!ExpectPunct("("))
            return nullptr;
        Statement->Condition = ParseExpression();
        if (Statement->Condition == nullptr || !ExpectPunct(")"))
            return nullptr;
        Statement->Condition = ToCondition(Statement->Condition);
        Statement->HeaderLocation = SpanFrom(Start);
        LoopDepth++;
        Statement->Body = ParseStatement();
        LoopDepth--;
        if (Statement->Body == nullptr)
            return nullptr;
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("do"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtDo, Start);
        Statement->Attributes = Flags;
        Statement->UnrollCount = Unroll;
        LoopDepth++;
        Statement->Body = ParseStatement();
        LoopDepth--;
        if (Statement->Body == nullptr)
            return nullptr;
        if (!AcceptWord("while"))
        {
            SyntaxError();
            return nullptr;
        }
        if (!ExpectPunct("("))
            return nullptr;
        Statement->Condition = ParseExpression();
        if (Statement->Condition == nullptr || !ExpectPunct(")"))
            return nullptr;
        Statement->Condition = ToCondition(Statement->Condition);
        if (!ExpectPunct(";"))
            return nullptr;
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("switch"))
    {
        HC_STMT* Body;

        Advance();
        Statement = Program.NewStmt(HcStmtSwitch, Start);
        Statement->Attributes = Flags;
        if (!ExpectPunct("("))
            return nullptr;
        Statement->Condition = ParseExpression();
        if (Statement->Condition == nullptr || !ExpectPunct(")"))
            return nullptr;
        if (!ExpectPunct("{"))
            return nullptr;

        Body = Program.NewStmt(HcStmtBlock, Start);
        PushScope();
        SwitchDepth++;
        while (!Fatal && !IsPunct("}"))
        {
            if (IsWord("case") || IsWord("default"))
            {
                HC_CASE Case;

                Case.Location = Here();
                if (AcceptWord("default"))
                {
                    Case.Default = TRUE;
                }
                else
                {
                    HC_EXPR* Label;

                    Advance();
                    Label = ParseConditional();
                    if (Label == nullptr)
                        break;
                    if (!EvaluateInt(Label, &Case.Value))
                        Diag.Error(&Label->Location, 3020, "case labels must be literal integer expressions");
                }

                if (!ExpectPunct(":"))
                    break;
                Case.First = (UINT)Body->List.size();
                Statement->Cases.push_back(Case);
                continue;
            }

            HC_STMT* Inner = ParseStatement();

            if (Inner == nullptr)
                break;
            Body->List.push_back(Inner);
        }
        SwitchDepth--;
        PopScope();
        if (!ExpectPunct("}"))
            return nullptr;

        Statement->Body = Body;
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("break"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtBreak, Start);
        if (!ExpectPunct(";"))
            return nullptr;
        Statement->Location = SpanFrom(Start);
        if (LoopDepth == 0 && SwitchDepth == 0)
            Diag.Error(&Statement->Location, 3518, "break must be inside loop");
        return Statement;
    }

    if (IsWord("continue"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtContinue, Start);
        if (!ExpectPunct(";"))
            return nullptr;
        Statement->Location = SpanFrom(Start);
        if (LoopDepth == 0)
            Diag.Error(&Statement->Location, 3519, "continue must be inside loop");
        return Statement;
    }

    if (IsWord("discard"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtDiscard, Start);
        if (!ExpectPunct(";"))
            return nullptr;
        Statement->Location = SpanFrom(Start);
        return Statement;
    }

    if (IsWord("return"))
    {
        Advance();
        Statement = Program.NewStmt(HcStmtReturn, Start);
        if (!IsPunct(";"))
        {
            Statement->Expr = ParseExpression();
            if (Statement->Expr == nullptr)
                return nullptr;
        }
        if (!ExpectPunct(";"))
            return nullptr;
        Statement->Location = SpanFrom(Start);

        if (CurrentFunction != nullptr)
        {
            const HC_TYPE* Return = CurrentFunction->ReturnType;

            /* A value that failed to type check leaves the function without one; up to d3dcompiler_36 silently */
            if (Statement->Expr != nullptr && Statement->Expr->Undeclared && Return->Shape != HcShapeVoid)
            {
                if (HcVersion.Number > 36)
                    Diag.Error(&Statement->Location, 3080, "'%s': function must return a value", CurrentFunction->Name.c_str());
            }
            else if (Statement->Expr != nullptr && Return->Shape == HcShapeVoid)
            {
                if (Statement->Expr->Type->Shape != HcShapeVoid)
                    Diag.Error(&Statement->Location, 3079, "'%s': void functions cannot return a value",
                               CurrentFunction->Name.c_str());
            }
            else if (Statement->Expr == nullptr && Return->Shape != HcShapeVoid)
            {
                Diag.Error(&Statement->Location, 3080, "'%s': function must return a value",
                           CurrentFunction->Name.c_str());
            }
            else if (Statement->Expr != nullptr)
            {
                Statement->Expr = Convert(Statement->Expr, Return, HcConvertReturn, Statement->Location, nullptr);
            }
        }
        return Statement;
    }

    /* An unknown name followed by another name is a declaration of an unknown type */
    if (Peek().Kind == HcTokenIdentifier && Peek(1).Kind == HcTokenIdentifier && !IsTypeStart(0) && !HcIsStorageStart(Peek()) &&
        Lookup(Peek().Text) == nullptr && HcIsPlainName(Peek().Text))
    {
        UnknownTypeError(TRUE);
        return nullptr;
    }

    if (IsTypeStart(0) || HcIsStorageStart(Peek()))
    {
        /* A type followed by '(' starts a constructor expression, not a declaration */
        if (!(BuiltinType(Peek().Text) != nullptr && IsPunct("(", 1)))
        {
            Statement = ParseLocalDeclaration();
            if (Statement != nullptr)
                Statement->Attributes = Flags;
            return Statement;
        }
    }

    if (IsWord("typedef"))
    {
        ParseTypedef();
        return Program.NewStmt(HcStmtEmpty, Start);
    }

    if (IsWord("struct"))
    {
        HC_DECL_SPEC Spec;

        if (!ParseDeclSpec(Spec, TRUE))
            return nullptr;
        if (AcceptPunct(";"))
            return Program.NewStmt(HcStmtEmpty, Start);
        Statement = Program.NewStmt(HcStmtDecl, Start);
        ParseDeclarators(Spec, HcVarLocal, Statement, nullptr);
        return Fatal ? nullptr : Statement;
    }

    Statement = Program.NewStmt(HcStmtExpr, Start);
    Statement->Expr = ParseExpression();
    if (Statement->Expr == nullptr || !ExpectPunct(";"))
        return nullptr;
    Statement->Location = SpanFrom(Start);
    return Statement;
}

/* Expressions */

HC_EXPR*
HcParser::ParseExpression(VOID)
{
    HC_LOCATION Start = Here();
    HC_EXPR* Left = ParseAssignment();

    while (Left != nullptr && IsPunct(","))
    {
        HC_EXPR* Right;

        Advance();
        Right = ParseAssignment();
        if (Right == nullptr)
            return nullptr;
        Left = MakeComma(Left, Right, SpanFrom(Start));
    }

    return Left;
}

static HC_OP
HcAssignmentOp(
    _In_ const HC_TOKEN& Token)
{
    static const struct
    {
        PCSTR Text;
        HC_OP Op;
    } Ops[] = {
        { "=", HcOpNone },     { "+=", HcOpAdd },     { "-=", HcOpSub },     { "*=", HcOpMul },
        { "/=", HcOpDiv },     { "%=", HcOpMod },     { "<<=", HcOpShl },    { ">>=", HcOpShr },
        { "&=", HcOpBitAnd },  { "|=", HcOpBitOr },   { "^=", HcOpBitXor },
    };

    if (Token.Kind != HcTokenPunctuator)
        return (HC_OP)-1;

    for (const auto& Entry : Ops)
    {
        if (Token.Text == Entry.Text)
            return Entry.Op;
    }

    return (HC_OP)-1;
}

HC_EXPR*
HcParser::ParseAssignment(VOID)
{
    HC_LOCATION Start = Here();
    HC_EXPR* Left = ParseConditional();
    HC_OP Op;

    if (Left == nullptr)
        return nullptr;

    Op = HcAssignmentOp(Peek());
    if (Op == (HC_OP)-1)
        return Left;

    HC_LOCATION OpWhere = Here();

    Advance();
    HC_EXPR* Right = ParseAssignment();
    if (Right == nullptr)
        return nullptr;

    /* Up to d3dcompiler_36 the value assigned is pointed at */
    return MakeAssign(Op, Left, Right, SpanAt(Start, HcVersion.Number <= 36 ? Right->Location : OpWhere));
}

HC_EXPR*
HcParser::ParseConditional(VOID)
{
    HC_LOCATION Start = Here();
    HC_EXPR* Condition = ParseBinary(0);
    HC_EXPR* Left;
    HC_EXPR* Right;

    if (Condition == nullptr || !IsPunct("?"))
        return Condition;

    Advance();
    Left = ParseAssignment();
    if (Left == nullptr || !ExpectPunct(":"))
        return nullptr;
    Right = ParseAssignment();
    if (Right == nullptr)
        return nullptr;

    return MakeConditional(Condition, Left, Right, SpanFrom(Start));
}

static BOOL
HcBinaryOp(
    _In_ const HC_TOKEN& Token,
    _In_ UINT Level,
    _Out_ HC_OP* Op)
{
    static const struct
    {
        PCSTR Text;
        UINT Level;
        HC_OP Op;
    } Ops[] = {
        { "||", 0, HcOpLogicalOr },    { "&&", 1, HcOpLogicalAnd },  { "|", 2, HcOpBitOr },
        { "^", 3, HcOpBitXor },        { "&", 4, HcOpBitAnd },       { "==", 5, HcOpEqual },
        { "!=", 5, HcOpNotEqual },     { "<", 6, HcOpLess },         { ">", 6, HcOpGreater },
        { "<=", 6, HcOpLessEqual },    { ">=", 6, HcOpGreaterEqual }, { "<<", 7, HcOpShl },
        { ">>", 7, HcOpShr },          { "+", 8, HcOpAdd },          { "-", 8, HcOpSub },
        { "*", 9, HcOpMul },           { "/", 9, HcOpDiv },          { "%", 9, HcOpMod },
    };

    *Op = HcOpNone;
    if (Token.Kind != HcTokenPunctuator)
        return FALSE;

    for (const auto& Entry : Ops)
    {
        if (Entry.Level == Level && Token.Text == Entry.Text)
        {
            *Op = Entry.Op;
            return TRUE;
        }
    }

    return FALSE;
}

HC_EXPR*
HcParser::ParseBinary(
    _In_ UINT Level)
{
    HC_LOCATION Start = Here();
    HC_EXPR* Left;
    HC_OP Op;

    if (Level > 9)
        return ParseUnary();

    Left = ParseBinary(Level + 1);
    while (Left != nullptr && HcBinaryOp(Peek(), Level, &Op))
    {
        HC_EXPR* Right;
        HC_LOCATION OpWhere = Here();

        Advance();
        Right = ParseBinary(Level + 1);
        if (Right == nullptr)
            return nullptr;
        Left = MakeBinary(Op, Left, Right, SpanAt(Start, HcVersion.Number <= 36 ? Right->Location : OpWhere));
    }

    return Left;
}

HC_EXPR*
HcParser::ParseUnary(VOID)
{
    HC_LOCATION Start = Here();
    HC_EXPR* Operand;
    HC_OP Op = HcOpNone;

    if (IsPunct("-"))
        Op = HcOpNegate;
    else if (IsPunct("+"))
        Op = HcOpPlus;
    else if (IsPunct("!"))
        Op = HcOpNot;
    else if (IsPunct("~"))
        Op = HcOpBitNot;
    else if (IsPunct("++"))
        Op = HcOpPreIncrement;
    else if (IsPunct("--"))
        Op = HcOpPreDecrement;

    if (Op != HcOpNone)
    {
        Advance();
        Operand = ParseUnary();
        if (Operand == nullptr)
            return nullptr;
        return MakeUnary(Op, Operand, SpanFrom(Start));
    }

    /* C style casts: '(' type ')' */
    if (IsPunct("(") && IsTypeStart(1))
    {
        UINT Probe = 2;
        BOOL Cast = FALSE;

        if (IsPunct("<", Probe))
        {
            UINT Depth = 0;

            for (;; Probe++)
            {
                if (Peek(Probe).Kind == HcTokenEnd)
                    break;
                if (IsPunct("<", Probe))
                    Depth++;
                else if (IsPunct(">", Probe) && --Depth == 0)
                {
                    Probe++;
                    break;
                }
            }
        }
        else
        {
            /* Modifier words and two word types like unsigned int */
            while (Peek(Probe).Kind == HcTokenIdentifier && IsTypeStart(Probe))
                Probe++;
        }

        while (IsPunct("[", Probe))
            Probe += 3;
        Cast = IsPunct(")", Probe);

        if (Cast)
        {
            HC_DECL_SPEC Spec;
            const HC_TYPE* Type;

            Advance();
            HC_LOCATION TypeWhere = Here();

            if (!ParseDeclSpec(Spec, TRUE))
                return nullptr;
            Type = ParseArraySuffix(Spec.Type);
            if (Type == nullptr || !ExpectPunct(")"))
                return nullptr;
            Operand = ParseUnary();
            if (Operand == nullptr)
                return nullptr;
            return MakeCast(Type, Operand, SpanAt(Start, HcVersion.Number <= 36 ? Operand->Location : TypeWhere));
        }
    }

    Operand = ParsePrimary();
    if (Operand == nullptr)
        return nullptr;
    return ParsePostfix(Operand, Start);
}

BOOL
HcParser::ParseArguments(
    _Out_ std::vector<HC_EXPR*>& Args)
{
    Args.clear();
    if (!ExpectPunct("("))
        return FALSE;

    while (!Fatal && !IsPunct(")"))
    {
        HC_EXPR* Arg = ParseAssignment();

        if (Arg == nullptr)
            return FALSE;
        Args.push_back(Arg);
        if (!AcceptPunct(","))
            break;
    }

    return ExpectPunct(")");
}

HC_EXPR*
HcParser::ParsePostfix(
    _In_ HC_EXPR* Base,
    _In_ const HC_LOCATION& Start)
{
    while (Base != nullptr && !Fatal)
    {
        if (IsPunct("["))
        {
            HC_EXPR* Index;
            HC_LOCATION IndexWhere;

            Advance();
            IndexWhere = Here();
            Index = ParseExpression();
            if (Index == nullptr || !ExpectPunct("]"))
                return nullptr;
            Base = MakeIndex(Base, Index, SpanAt(Start, IndexWhere));
            continue;
        }

        if (IsPunct("."))
        {
            std::string Name;
            HC_LOCATION NameWhere;

            Advance();
            if (Peek().Kind != HcTokenIdentifier)
            {
                SyntaxError();
                return nullptr;
            }

            Name = Peek().Text;
            NameWhere = Here();
            Advance();

            if (IsPunct("("))
            {
                std::vector<HC_EXPR*> Args;

                if (!ParseArguments(Args))
                    return nullptr;
                Base = MakeMethod(Base, Name, Args, SpanAt(Start, NameWhere));
                continue;
            }

            Base = MakeMember(Base, Name, SpanAt(Start, NameWhere));
            continue;
        }

        if (IsPunct("++") || IsPunct("--"))
        {
            HC_OP Op = IsPunct("++") ? HcOpPostIncrement : HcOpPostDecrement;

            Advance();
            Base = MakeUnary(Op, Base, SpanFrom(Start));
            continue;
        }

        break;
    }

    return Base;
}

HC_EXPR*
HcParser::ParsePrimary(VOID)
{
    HC_TOKEN Token = Peek();
    HC_LOCATION Start = Token.Location;
    std::vector<HC_SCALAR> Value(1);
    HC_SYMBOL* Symbol;

    switch (Token.Kind)
    {
        case HcTokenInteger:
            Advance();
            if (Token.Literal == HcLiteralUint)
            {
                Value[0].Uint = (UINT)Token.IntValue;
                return MakeConstant(Program.Scalar(HcBaseUint), Value, Start);
            }
            Value[0].Int = (INT)Token.IntValue;
            return MakeConstant(Program.Scalar(HcBaseInt), Value, Start);

        case HcTokenFloat:
            Advance();
            Value[0].Float = (float)Token.FloatValue;
            if (Token.Literal == HcLiteralHalf)
                return MakeConstant(Program.Scalar(HcBaseHalf), Value, Start);
            if (Token.Literal == HcLiteralDouble)
            {
                Value[0].Double = Token.FloatValue;
                return MakeConstant(Program.Scalar(HcBaseDouble), Value, Start);
            }
            return MakeConstant(Program.Scalar(HcBaseFloat), Value, Start);

        case HcTokenString:
        {
            HC_EXPR* Text = Program.NewExpr(HcExprConstant, Start);

            Advance();
            Text->Type = Program.StringType();
            return Text;
        }

        case HcTokenPunctuator:
            if (Token.Text == "(")
            {
                HC_EXPR* Inner;

                Advance();
                Inner = ParseExpression();
                if (Inner == nullptr || !ExpectPunct(")"))
                    return nullptr;
                return Inner;
            }
            SyntaxError();
            return nullptr;

        case HcTokenIdentifier:
            break;

        default:
            SyntaxError();
            return nullptr;
    }

    if (Token.Text == "true" || Token.Text == "false")
    {
        Advance();
        Value[0].Uint = Token.Text == "true" ? 1 : 0;
        return MakeConstant(Program.Scalar(HcBaseBool), Value, Start);
    }

    /* Constructors: a type name followed by an argument list */
    if (IsTypeStart(0) && Token.Text != "const" && Token.Text != "row_major" && Token.Text != "column_major")
    {
        Symbol = Lookup(Token.Text);
        if (Symbol == nullptr || Symbol->Variable == nullptr)
        {
            const HC_TYPE* Type = ParseType();
            std::vector<HC_EXPR*> Args;

            if (Type == nullptr)
                return nullptr;
            if (!IsPunct("("))
            {
                SyntaxError();
                return nullptr;
            }
            if (!ParseArguments(Args))
                return nullptr;
            return MakeConstruct(Type, Args, HcVersion.Number <= 36 ? SpanAt(Start, LastEnd) : SpanFrom(Start));
        }
    }

    Advance();

    if (IsPunct("("))
    {
        std::vector<HC_EXPR*> Args;
        HC_LOCATION NameLocation = Token.Location;
        std::vector<HC_FUNCTION*> Methods;

        if (!ParseArguments(Args))
            return nullptr;
        if (CurrentFunction != nullptr && CurrentFunction->This != nullptr &&
            FindMethods(CurrentFunction->Owner, Token.Text, Methods) != nullptr)
        {
            return ResolveCall(Methods, Token.Text, Args, SpanFrom(Start), MakeVariable(CurrentFunction->This, Token.Location));
        }
        return MakeCall(Token.Text, Args, SpanFrom(Start), NameLocation);
    }

    /* Inside a method, members of the class come before globals */
    if (CurrentFunction != nullptr && CurrentFunction->This != nullptr && HasField(CurrentFunction->Owner, Token.Text))
    {
        HC_SYMBOL* Inner = nullptr;

        for (size_t Index = Scopes.size(); Index-- > 1 && Inner == nullptr;)
        {
            auto Found = Scopes[Index].find(Token.Text);

            if (Found != Scopes[Index].end() && Found->second.Variable != nullptr)
                Inner = &Found->second;
        }
        if (Inner == nullptr)
            return MakeMember(MakeVariable(CurrentFunction->This, Token.Location), Token.Text, Token.Location);
    }

    Symbol = Lookup(Token.Text);
    if (Symbol == nullptr || Symbol->Variable == nullptr)
    {
        HC_EXPR* Missing;

        if (Undeclared++ == 0)
            Diag.Error(&Token.Location, 3004, "undeclared identifier '%s'", Token.Text.c_str());
        Missing = MakeError(Token.Location);
        Missing->Undeclared = TRUE;
        return Missing;
    }

    return MakeVariable(Symbol->Variable, Token.Location);
}

/* Lays out constant buffers once every declaration is known */
static VOID
HcLayoutBuffer(
    _Inout_ HC_BUFFER* Buffer)
{
    UINT Offset = 0;

    for (HC_VARIABLE* Variable : Buffer->Variables)
    {
        const HC_TYPE* Laid = Variable->Type;

        /* Each buffer of a ConstantBuffer<T> array holds one T */
        while (Buffer->Template && Laid->Shape == HcShapeArray)
            Laid = Laid->Element;

        UINT Size = HcBufferSize(Laid);

        if (Variable->Binding.HasPackOffset)
            Variable->Offset = Variable->Binding.PackRegister * 16 + Variable->Binding.PackComponent * 4;
        else
            Variable->Offset = HcBufferPlace(Variable->Type, Offset);

        Variable->Size = Size;
        Offset = Variable->Offset + Size;
        if (Offset > Buffer->Size)
            Buffer->Size = Offset;
    }

    Buffer->Size = (Buffer->Size + 15) & ~15u;
}

BOOL
HcParser::Run(VOID)
{
    ParseTopLevel();

    if (Program.GlobalBuffer != nullptr)
    {
        Program.GlobalBuffer->Order = 0;
        Program.Buffers.insert(Program.Buffers.begin(), Program.GlobalBuffer);
    }

    for (HC_BUFFER* Buffer : Program.Buffers)
        HcLayoutBuffer(Buffer);

    return !Fatal && Diag.GetRealErrorCount() == 0;
}

BOOL
HcParseProgram(
    _Inout_ HcPreprocessor& Pp,
    _Inout_ HcDiagnostics& Diag,
    _Inout_ HcProgram& Program)
{
    HcParser Parser(Pp, Diag, Program);

    return Parser.Run();
}
