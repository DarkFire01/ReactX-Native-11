/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect syntax: techniques, passes, state blocks, annotations and effect objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect.hpp"

/* Words naming effect only object types, and the object each declares */
static const struct
{
    PCSTR Name;
    HC_FX_OBJECT Object;
    /* Type words the grammar treats as keywords inside passes too */
    BOOL PassKeyword;
} HcFxObjectWords[] = {
    { "BlendState", HcFxObjectBlend, TRUE },
    { "DepthStencilState", HcFxObjectDepthStencil, TRUE },
    { "RasterizerState", HcFxObjectRasterizer, TRUE },
    { "VertexShader", HcFxObjectVertexShader, FALSE },
    { "PixelShader", HcFxObjectPixelShader, FALSE },
    { "GeometryShader", HcFxObjectGeometryShader, FALSE },
    { "ComputeShader", HcFxObjectComputeShader, FALSE },
    { "HullShader", HcFxObjectHullShader, FALSE },
    { "DomainShader", HcFxObjectDomainShader, FALSE },
    { "RenderTargetView", HcFxObjectRenderTargetView, TRUE },
    { "DepthStencilView", HcFxObjectDepthStencilView, TRUE },
};

/* Set...() calls a pass accepts */
static const PCSTR HcFxPassFunctions[] = {
    "SetVertexShader", "SetPixelShader", "SetGeometryShader", "SetHullShader", "SetDomainShader", "SetComputeShader",
    "SetBlendState", "SetDepthStencilState", "SetRasterizerState", "SetRenderTargets",
};

/* Binary operators from the loosest binding level to the tightest */
static const PCSTR HcFxBinaryLevels[][6] = {
    { "||" },
    { "&&" },
    { "|" },
    { "^" },
    { "&" },
    { "==", "!=" },
    { "<", ">", "<=", ">=" },
    { "<<", ">>" },
    { "+", "-" },
    { "*", "/", "%" },
};

HC_FX_VALUE*
HC_FX_SOURCE::NewValue(
    _In_ HC_FX_VALUE_KIND Kind,
    _In_ const HC_LOCATION& Location)
{
    Values.emplace_back();
    Values.back().Kind = Kind;
    Values.back().Location = Location;
    return &Values.back();
}

static HC_FX_SOURCE&
HcFxSource(
    _Inout_ HcParser& P)
{
    if (P.Program.Effect == nullptr)
        P.Program.Effect = std::make_shared<HC_FX_SOURCE>();
    return *P.Program.Effect;
}

static HC_FX_OBJECT
HcFxObjectWord(
    _In_ const HC_TOKEN& Token,
    _Out_opt_ BOOL* PassKeyword)
{
    if (PassKeyword != nullptr)
        *PassKeyword = FALSE;
    if (Token.Kind != HcTokenIdentifier)
        return HcFxObjectNone;

    for (const auto& Entry : HcFxObjectWords)
    {
        if (Token.Text == Entry.Name)
        {
            if (PassKeyword != nullptr)
                *PassKeyword = Entry.PassKeyword;
            return Entry.Object;
        }
    }

    return HcFxObjectNone;
}

static HC_FX_VALUE* HcFxParseValue(_Inout_ HcParser& P);

/* Comma separated values up to the closing parenthesis, which is consumed */
static BOOL
HcFxParseArgs(
    _Inout_ HcParser& P,
    _Inout_ std::vector<HC_FX_VALUE*>& Args)
{
    if (P.AcceptPunct(")"))
        return TRUE;

    for (;;)
    {
        HC_FX_VALUE* Arg = HcFxParseValue(P);

        if (Arg == nullptr)
            return FALSE;
        Args.push_back(Arg);
        if (!P.AcceptPunct(","))
            break;
    }

    return P.ExpectPunct(")");
}

/* compile profile entry(args) and CompileShader(profile, entry(args)) */
static HC_FX_VALUE*
HcFxParseCompile(
    _Inout_ HcParser& P,
    _In_ const HC_LOCATION& Start,
    _In_ BOOL Function)
{
    HC_FX_VALUE* Value;

    Value = HcFxSource(P).NewValue(HcFxValueCompile, Start);
    if (Function && !P.ExpectPunct("("))
        return nullptr;

    if (P.Peek().Kind != HcTokenIdentifier)
    {
        P.SyntaxError();
        return nullptr;
    }

    Value->Name = P.Peek().Text;
    Value->Args.push_back(HcFxSource(P).NewValue(HcFxValueName, P.Peek().Location));
    Value->Args.back()->Name = Value->Name;
    P.Advance();

    if (Function && !P.ExpectPunct(","))
        return nullptr;

    /* Varying parameters are left out of the call, so it is resolved when the shader is compiled */
    if (P.Peek().Kind != HcTokenIdentifier)
    {
        P.SyntaxError();
        return nullptr;
    }
    Value->Entry = P.Peek().Text;
    P.Advance();
    if (!P.ExpectPunct("("))
        return nullptr;
    while (!P.Failed() && !P.IsPunct(")"))
    {
        HC_EXPR* Arg = P.ParseAssignment();

        if (Arg == nullptr)
            return nullptr;
        Value->CallArgs.push_back(Arg);
        Value->ArgValues.emplace_back();
        Value->ArgConstant.push_back(P.Evaluate(Arg, Value->ArgValues.back()));
        if (!P.AcceptPunct(","))
            break;
    }
    if (!P.ExpectPunct(")"))
        return nullptr;

    if (Function && !P.ExpectPunct(")"))
        return nullptr;

    Value->Location = P.SpanFrom(Start);

    {
        HC_SYMBOL* Symbol = P.Lookup(Value->Entry);
        HC_TARGET Target;
        BOOL Matched = FALSE;

        if (Symbol == nullptr || Symbol->Functions.empty())
        {
            P.Diag.Error(&Value->Location, 3004, "undeclared identifier '%s'", Value->Entry.c_str());
            P.Fatal = TRUE;
            return nullptr;
        }

        /* Direct3D 9 effects check the profile and the uniform arguments as they parse */
        if (P.Program.Options.LegacyMajor != 0)
        {
            if (!HcParseShaderTarget(Value->Name.c_str(), &Target))
            {
                P.Diag.Error(&Value->Location, 3041, "unsupported compiler target '%s'", Value->Name.c_str());
                P.Fatal = TRUE;
                return nullptr;
            }
            for (const HC_FUNCTION* Function : Symbol->Functions)
            {
                size_t Uniform = 0;

                for (const HC_VARIABLE* Parameter : Function->Parameters)
                    Uniform += (Parameter->Storage & HC_STORE_UNIFORM) != 0;
                Matched |= Uniform == Value->CallArgs.size();
            }
            if (!Matched)
            {
                P.Diag.Error(&Value->Location, 3013, "'%s': no matching %u parameter function", Value->Entry.c_str(),
                             (UINT)Value->CallArgs.size());
                P.Fatal = TRUE;
                return nullptr;
            }
        }
    }

    return Value;
}

static HC_FX_VALUE*
HcFxParsePrimary(
    _Inout_ HcParser& P)
{
    HC_FX_SOURCE& Source = HcFxSource(P);
    HC_LOCATION Start = P.Here();
    const HC_TOKEN& Token = P.Peek();
    HC_FX_VALUE* Value;

    switch (Token.Kind)
    {
        case HcTokenInteger:
            /* Names like 2WEIGHTS lex as a number and a word that touch */
            if (P.Program.Options.LegacyMajor != 0 && P.Peek(1).Kind == HcTokenIdentifier &&
                P.Peek(1).Location.Line == Token.Location.Line &&
                P.Peek(1).Location.Column == Token.Location.Column + Token.Text.size())
            {
                Value = Source.NewValue(HcFxValueName, Start);
                Value->Name = Token.Text + P.Peek(1).Text;
                P.Advance();
                P.Advance();
                Value->Location = P.SpanFrom(Start);
                return Value;
            }
            Value = Source.NewValue(HcFxValueNumber, Start);
            Value->Number.Uint = (UINT)Token.IntValue;
            /* Hexadecimal and suffixed literals are unsigned */
            Value->Base = (Token.Literal == HcLiteralUint || Token.Text.size() > 1 && Token.Text[0] == '0' &&
                           (Token.Text[1] == 'x' || Token.Text[1] == 'X')) ? HcBaseUint : HcBaseInt;
            P.Advance();
            Value->Location = P.SpanFrom(Start);
            return Value;

        case HcTokenFloat:
            Value = Source.NewValue(HcFxValueNumber, Start);
            Value->Number.Float = (float)Token.FloatValue;
            Value->Base = HcBaseFloat;
            P.Advance();
            Value->Location = P.SpanFrom(Start);
            return Value;

        case HcTokenString:
            Value = Source.NewValue(HcFxValueString, Start);
            Value->Text = Token.StringValue;
            P.Advance();
            Value->Location = P.SpanFrom(Start);
            return Value;

        case HcTokenIdentifier:
            break;

        default:
            if (P.AcceptPunct("("))
            {
                Value = HcFxParseValue(P);
                if (Value == nullptr || !P.ExpectPunct(")"))
                    return nullptr;
                return Value;
            }
            /* { a, b, ... } gives a Direct3D 9 state several values */
            if (P.Program.Options.LegacyMajor != 0 && P.AcceptPunct("{"))
            {
                Value = Source.NewValue(HcFxValueList, Start);
                while (!P.Failed() && !P.IsPunct("}"))
                {
                    HC_FX_VALUE* Item = HcFxParseValue(P);

                    if (Item == nullptr)
                        return nullptr;
                    Value->Args.push_back(Item);
                    if (!P.AcceptPunct(","))
                        break;
                }
                if (!P.ExpectPunct("}"))
                    return nullptr;
                Value->Location = P.SpanFrom(Start);
                return Value;
            }
            /* <Name> names an object the way Direct3D 9 effects write it */
            if (P.AcceptPunct("<"))
            {
                Value = HcFxParsePrimary(P);
                if (Value == nullptr || !P.ExpectPunct(">"))
                    return nullptr;
                return Value;
            }
            P.SyntaxError();
            return nullptr;
    }

    if (Token.Text == "true" || Token.Text == "false")
    {
        Value = Source.NewValue(HcFxValueNumber, Start);
        Value->Base = HcBaseBool;
        Value->Number.Uint = Token.Text == "true" ? 1 : 0;
        P.Advance();
        Value->Location = P.SpanFrom(Start);
        return Value;
    }

    if (Token.Text == "compile")
    {
        P.Advance();
        return HcFxParseCompile(P, Start, FALSE);
    }

    if (Token.Text == "CompileShader")
    {
        P.Advance();
        return HcFxParseCompile(P, Start, TRUE);
    }

    Value = Source.NewValue(HcFxValueName, Start);
    Value->Name = Token.Text;
    P.Advance();

    if (P.AcceptPunct("("))
    {
        Value->Kind = Value->Name == "ConstructGSWithSO" ? HcFxValueStreamOut : HcFxValueConstruct;
        if (!HcFxParseArgs(P, Value->Args))
            return nullptr;
    }
    else if (P.AcceptPunct("["))
    {
        HC_FX_VALUE* Index = HcFxParseValue(P);

        if (Index == nullptr || !P.ExpectPunct("]"))
            return nullptr;
        Value->Kind = HcFxValueIndex;
        Value->Args.push_back(Index);
    }

    /* Member or swizzle of a variable, kept as written */
    while (P.IsPunct(".") && P.Peek(1).Kind == HcTokenIdentifier)
    {
        P.Advance();
        Value->Swizzle += "." + P.Peek().Text;
        P.Advance();
    }

    Value->Location = P.SpanFrom(Start);
    return Value;
}

static HC_FX_VALUE*
HcFxParseUnary(
    _Inout_ HcParser& P)
{
    HC_LOCATION Start = P.Here();
    HC_FX_VALUE* Value;
    HC_FX_VALUE* Operand;

    if (P.IsPunct("-") || P.IsPunct("+") || P.IsPunct("!") || P.IsPunct("~"))
    {
        std::string Op = P.Peek().Text;

        P.Advance();
        Operand = HcFxParseUnary(P);
        if (Operand == nullptr)
            return nullptr;
        Value = HcFxSource(P).NewValue(HcFxValueUnary, Start);
        Value->Op = Op;
        Value->Args.push_back(Operand);
        Value->Location = P.SpanFrom(Start);
        return Value;
    }

    return HcFxParsePrimary(P);
}

static HC_FX_VALUE*
HcFxParseBinary(
    _Inout_ HcParser& P,
    _In_ UINT Level)
{
    HC_LOCATION Start = P.Here();
    HC_FX_VALUE* Left;

    if (Level == ARRAYSIZE(HcFxBinaryLevels))
        return HcFxParseUnary(P);

    Left = HcFxParseBinary(P, Level + 1);
    while (Left != nullptr && !P.Failed())
    {
        PCSTR Found = nullptr;
        HC_FX_VALUE* Right;
        HC_FX_VALUE* Value;

        for (PCSTR Op : HcFxBinaryLevels[Level])
        {
            if (Op != nullptr && P.IsPunct(Op))
                Found = Op;
        }
        if (Found == nullptr)
            break;

        P.Advance();
        Right = HcFxParseBinary(P, Level + 1);
        if (Right == nullptr)
            return nullptr;

        Value = HcFxSource(P).NewValue(HcFxValueBinary, Start);
        Value->Op = Found;
        Value->Args.push_back(Left);
        Value->Args.push_back(Right);
        Value->Location = P.SpanFrom(Start);
        Left = Value;
    }

    return Left;
}

static HC_FX_VALUE*
HcFxParseValue(
    _Inout_ HcParser& P)
{
    return HcFxParseBinary(P, 0);
}

/* name [index] = value; or SetX(args); inside a pass or state block */
static BOOL
HcFxParseAssign(
    _Inout_ HcParser& P,
    _In_ BOOL Pass,
    _Inout_ HC_FX_BLOCK& Block)
{
    HC_FX_ASSIGN Assign;
    HC_LOCATION Start = P.Here();
    BOOL PassKeyword;

    if (P.Peek().Kind != HcTokenIdentifier)
    {
        P.SyntaxError();
        return FALSE;
    }

    /* The grammar knows these words as types, so they cannot name a state; the message spans the whole word */
    if (HcFxObjectWord(P.Peek(), &PassKeyword) != HcFxObjectNone && (!Pass || PassKeyword))
    {
        P.Diag.Error(&P.Peek().Location, 3000, "syntax error: unexpected token '%s'", P.Peek().Text.c_str());
        P.Fatal = TRUE;
        return FALSE;
    }

    Assign.State = P.Peek().Text;
    Assign.StateLocation = Start;
    P.Advance();

    if (Pass && P.AcceptPunct("("))
    {
        Assign.Function = Assign.State;
        if (!HcFxParseArgs(P, Assign.Args))
            return FALSE;
        if (!P.ExpectPunct(";"))
            return FALSE;
        Assign.Location = P.SpanFrom(Start);

        if (std::find_if(std::begin(HcFxPassFunctions), std::end(HcFxPassFunctions),
                         [&](PCSTR Name) { return Assign.Function == Name; }) == std::end(HcFxPassFunctions))
        {
            P.Diag.Error(&Assign.Location, 3000, "Unrecognized FX function call (%s)", Assign.Function.c_str());
            P.Fatal = TRUE;
            return FALSE;
        }

        Block.push_back(Assign);
        return TRUE;
    }

    if (P.AcceptPunct("["))
    {
        Assign.Index = HcFxParseValue(P);
        if (Assign.Index == nullptr || !P.ExpectPunct("]"))
            return FALSE;
    }
    Assign.StateLocation = P.SpanFrom(Start);

    if (!P.ExpectPunct("="))
        return FALSE;

    Assign.Value = HcFxParseValue(P);
    if (Assign.Value == nullptr || !P.ExpectPunct(";"))
        return FALSE;

    Assign.Location = P.SpanFrom(Start);
    Block.push_back(Assign);
    return TRUE;
}

/* { assignments } */
static BOOL
HcFxParseBlock(
    _Inout_ HcParser& P,
    _In_ BOOL Pass,
    _Out_ HC_FX_BLOCK& Block)
{
    Block.clear();
    if (!P.ExpectPunct("{"))
        return FALSE;

    while (!P.Failed() && !P.IsPunct("}"))
    {
        if (P.Peek().Kind == HcTokenEnd)
        {
            P.SyntaxError();
            return FALSE;
        }
        if (!HcFxParseAssign(P, Pass, Block))
            return FALSE;
    }

    return P.ExpectPunct("}");
}

/* { block } for a single object, { { block }, { block } } for an array */
static BOOL
HcFxParseBlocks(
    _Inout_ HcParser& P,
    _In_ BOOL Array,
    _Out_ std::vector<HC_FX_BLOCK>& Blocks)
{
    Blocks.clear();
    if (Array && P.IsPunct("{") && (P.IsPunct("{", 1) || P.IsWord("sampler_state", 1)))
    {
        P.Advance();
        while (!P.Failed() && (P.IsPunct("{") || P.IsWord("sampler_state")))
        {
            if (P.IsWord("sampler_state"))
                P.Advance();
            Blocks.emplace_back();
            if (!HcFxParseBlock(P, FALSE, Blocks.back()))
                return FALSE;
            if (!P.AcceptPunct(","))
                break;
        }
        return P.ExpectPunct("}");
    }

    Blocks.emplace_back();
    return HcFxParseBlock(P, FALSE, Blocks.back());
}

VOID
HcFxParseAnnotations(
    _Inout_ HcParser& P,
    _In_opt_ const VOID* Owner,
    _Out_opt_ HC_FX_ANNOTATIONS* Into)
{
    HC_FX_ANNOTATIONS List;
    HC_FX_SOURCE& Source = HcFxSource(P);

    /* Objects cannot live in a buffer; the effect compiler reports them */
    if (Source.OpenBuffer != nullptr && Owner != nullptr && Owner != Source.OpenBuffer &&
        HcFxElementType(((const HC_VARIABLE*)Owner)->Type)->Shape >= HcShapeObject)
    {
        Source.BufferObjects.push_back((const HC_VARIABLE*)Owner);
    }

    if (!P.AcceptPunct("<"))
        return;

    P.PushScope();
    while (!P.Failed() && !P.IsPunct(">"))
    {
        HC_FX_ANNOTATION Annotation;
        HC_DECL_SPEC Spec;
        const HC_TYPE* Leaf;

        if (P.AcceptPunct(";"))
            continue;
        if (!P.ParseDeclSpec(Spec, TRUE))
            break;
        if (P.Peek().Kind != HcTokenIdentifier)
        {
            P.SyntaxError();
            break;
        }

        Annotation.Name = P.Peek().Text;
        Annotation.Location = P.Peek().Location;
        P.Advance();
        Annotation.Type = P.ParseArraySuffix(Spec.Type);
        if (Annotation.Type == nullptr)
            break;

        Leaf = HcFxElementType(Annotation.Type);

        if (P.IsPunct(";"))
        {
            P.Diag.Error(&Annotation.Location, 3012, "'%s': missing value", Annotation.Name.c_str());
            P.Fatal = TRUE;
            break;
        }
        if (!P.ExpectPunct("="))
            break;

        if (Leaf->Shape == HcShapeString)
        {
            BOOL Braced = P.AcceptPunct("{");

            do
            {
                if (P.Peek().Kind != HcTokenString)
                {
                    P.SyntaxError();
                    break;
                }
                Annotation.Strings.push_back(P.Peek().StringValue);
                P.Advance();
            } while (Braced && P.AcceptPunct(",") && !P.IsPunct("}"));

            if (Braced && !P.ExpectPunct("}"))
                break;
        }
        else
        {
            HC_EXPR* Init = P.ParseInitializer();

            if (Init == nullptr)
                break;
            Init = P.ConvertInitializer(Init, Annotation.Type, P.SpanFrom(Annotation.Location));
            Annotation.Constant = P.Evaluate(Init, Annotation.Values);
        }

        if (!P.ExpectPunct(";"))
            break;
        List.push_back(Annotation);
    }
    P.PopScope();

    if (!P.Failed())
        P.ExpectPunct(">");

    if (Into != nullptr)
        *Into = List;
    else if (Owner != nullptr)
        HcFxSource(P).Annotations[Owner] = List;
}

/* Annotations after a cbuffer name; the declarations that follow belong to the buffer */
VOID
HcFxParseBufferStart(
    _Inout_ HcParser& P,
    _In_ const HC_BUFFER* Buffer)
{
    HcFxSource(P).OpenBuffer = nullptr;
    HcFxParseAnnotations(P, Buffer, nullptr);
    HcFxSource(P).OpenBuffer = Buffer;
}

/* State blocks after a sampler declaration, { ... } or = sampler_state { ... } */
VOID
HcFxParseStateBlocks(
    _Inout_ HcParser& P,
    _In_ HC_VARIABLE* Variable)
{
    std::vector<HC_FX_BLOCK> Blocks;

    if (HcFxParseBlocks(P, Variable->Type->Shape == HcShapeArray, Blocks))
        HcFxSource(P).Blocks[Variable] = Blocks;
}

/* "text" or { "a", "b" } for a string variable */
BOOL
HcFxParseStrings(
    _Inout_ HcParser& P,
    _In_ HC_VARIABLE* Variable)
{
    std::vector<std::string> Strings;
    BOOL List = P.IsPunct("{");

    if (HcFxElementType(Variable->Type)->Shape != HcShapeString)
        return FALSE;
    if (!List && P.Peek().Kind != HcTokenString)
        return FALSE;

    if (List)
        P.Advance();

    do
    {
        if (P.Peek().Kind != HcTokenString)
        {
            P.SyntaxError();
            return TRUE;
        }
        Strings.push_back(P.Peek().StringValue);
        P.Advance();
    } while (List && P.AcceptPunct(",") && !P.IsPunct("}"));

    if (List && !P.ExpectPunct("}"))
        return TRUE;

    HcFxSource(P).Strings[Variable] = Strings;
    return TRUE;
}

static VOID
HcFxParsePass(
    _Inout_ HcParser& P,
    _Inout_ HC_FX_TECHNIQUE& Technique)
{
    HC_FX_PASS Pass;

    Pass.Location = P.Here();
    P.Advance();
    if (P.Peek().Kind == HcTokenIdentifier)
    {
        Pass.Name = P.Peek().Text;
        Pass.Location = P.Peek().Location;
        P.Advance();
    }

    HcFxParseAnnotations(P, nullptr, &Pass.Annotations);
    if (P.Failed())
        return;
    if (HcFxParseBlock(P, TRUE, Pass.Assigns))
        Technique.Passes.push_back(Pass);
}

static VOID
HcFxParseTechnique(
    _Inout_ HcParser& P,
    _Inout_ HC_FX_GROUP& Group)
{
    HC_FX_TECHNIQUE Technique;
    const std::string& Word = P.Peek().Text;

    Technique.Version = Word == "technique11" ? 11 : Word == "technique10" ? 10 : 9;
    Technique.Location = P.Here();
    Technique.Order = P.GlobalOrder;
    P.Advance();

    if (P.Peek().Kind == HcTokenIdentifier)
    {
        HC_SYMBOL* Existing = P.Lookup(P.Peek().Text);

        Technique.Name = P.Peek().Text;
        Technique.Location = P.Peek().Location;
        if (P.Program.Options.LegacyMajor != 0 && Existing != nullptr &&
            (Existing->Variable != nullptr || !Existing->Functions.empty()))
        {
            P.Diag.Error(&Technique.Location, 3003, "redefinition of '%s'", Technique.Name.c_str());
        }
        P.Advance();
    }

    HcFxParseAnnotations(P, nullptr, &Technique.Annotations);
    if (P.Failed() || !P.ExpectPunct("{"))
        return;

    while (!P.Failed() && P.IsWord("pass"))
        HcFxParsePass(P, Technique);

    if (P.Failed() || !P.ExpectPunct("}"))
        return;
    P.AcceptPunct(";");

    Group.Techniques.push_back(Technique);
}

static VOID
HcFxParseGroup(
    _Inout_ HcParser& P)
{
    HC_FX_SOURCE& Source = HcFxSource(P);
    HC_FX_GROUP Group;

    Group.Explicit = TRUE;
    Group.Location = P.Here();
    Group.Order = P.GlobalOrder;
    P.Advance();

    if (P.Peek().Kind == HcTokenIdentifier)
    {
        Group.Name = P.Peek().Text;
        Group.Location = P.Peek().Location;
        P.Advance();
    }

    HcFxParseAnnotations(P, nullptr, &Group.Annotations);
    if (P.Failed() || !P.ExpectPunct("{"))
        return;

    while (!P.Failed() && (P.IsWord("technique") || P.IsWord("technique10") || P.IsWord("technique11")))
        HcFxParseTechnique(P, Group);

    if (P.Failed() || !P.ExpectPunct("}"))
        return;
    P.AcceptPunct(";");

    Source.Groups.push_back(Group);
}

/* BlendState Name[Count] : register <annotations> { ... } and shader variables with their initializers */
static VOID
HcFxParseObject(
    _Inout_ HcParser& P,
    _In_ UINT Storage)
{
    HC_FX_SOURCE& Source = HcFxSource(P);
    HC_FX_OBJECT Object = HcFxObjectWord(P.Peek(), nullptr);

    P.Advance();
    for (;;)
    {
        HC_FX_OBJECT_DECL Decl;

        if (P.Peek().Kind != HcTokenIdentifier)
        {
            P.SyntaxError();
            return;
        }

        Decl.Object = Object;
        Decl.Storage = Storage;
        Decl.Name = P.Peek().Text;
        Decl.Location = P.Peek().Location;
        P.Advance();

        if (P.AcceptPunct("["))
        {
            INT Count = 0;
            HC_EXPR* Size = P.ParseExpression();

            if (Size == nullptr || !P.ExpectPunct("]"))
                return;
            if (!P.EvaluateInt(Size, &Count) || Count <= 0)
            {
                P.Diag.Error(&Size->Location, 3058, "array dimensions must be literal scalar expressions");
                P.Fatal = TRUE;
                return;
            }
            Decl.Array = TRUE;
            Decl.Count = (UINT)Count;
        }

        P.ParseSemanticsAndRegisters(&Decl.Semantic, &Decl.Binding);
        HcFxParseAnnotations(P, nullptr, &Decl.Annotations);
        if (P.Failed())
            return;

        if (Object == HcFxObjectBlend || Object == HcFxObjectDepthStencil || Object == HcFxObjectRasterizer)
        {
            if (P.IsPunct("{") && !HcFxParseBlocks(P, Decl.Array, Decl.Blocks))
                return;
        }
        else if (P.AcceptPunct("="))
        {
            Decl.HasInit = TRUE;
            if (Decl.Array && P.AcceptPunct("{"))
            {
                while (!P.Failed() && !P.IsPunct("}"))
                {
                    HC_FX_VALUE* Value = HcFxParseValue(P);

                    if (Value == nullptr)
                        return;
                    Decl.Shaders.push_back(Value);
                    if (!P.AcceptPunct(","))
                        break;
                }
                if (!P.ExpectPunct("}"))
                    return;
            }
            else
            {
                HC_FX_VALUE* Value = HcFxParseValue(P);

                if (Value == nullptr)
                    return;
                Decl.Shaders.push_back(Value);
            }

            for (const HC_FX_VALUE* Value : Decl.Shaders)
            {
                CHAR Stage = Object == HcFxObjectVertexShader ? 'v' : 'p';

                if (P.Program.Options.LegacyMajor == 0 || Value->Kind != HcFxValueCompile || Value->Name.empty() ||
                    (Object != HcFxObjectVertexShader && Object != HcFxObjectPixelShader) || Value->Name[0] == Stage)
                {
                    continue;
                }
                {
                    HC_LOCATION Where = Decl.Location;

                    Where.EndLine = Value->Location.EndLine;
                    Where.EndColumn = Value->Location.EndColumn;
                    P.Diag.Error(&Where, 3017, "cannot implicitly convert from 'const %s' to 'const %s'",
                                 Stage == 'v' ? "PixelShader" : "VertexShader", Stage == 'v' ? "VertexShader" : "PixelShader");
                    P.Fatal = TRUE;
                    return;
                }
            }
        }

        Decl.Order = P.GlobalOrder++;
        Source.Objects.push_back(Decl);

        if (!P.AcceptPunct(","))
            break;
    }

    P.ExpectPunct(";");
}

BOOL
HcFxParseTopLevel(
    _Inout_ HcParser& P)
{
    HC_FX_SOURCE& Source = HcFxSource(P);

    Source.OpenBuffer = nullptr;
    if (P.IsWord("technique") || P.IsWord("technique10") || P.IsWord("technique11"))
    {
        if (Source.LooseGroup == MAXUINT)
        {
            Source.LooseGroup = (UINT)Source.Groups.size();
            Source.Groups.emplace_back();
            Source.Groups.back().Order = P.GlobalOrder;
        }
        HcFxParseTechnique(P, Source.Groups[Source.LooseGroup]);
        return TRUE;
    }

    if (P.IsWord("fxgroup"))
    {
        HcFxParseGroup(P);
        return TRUE;
    }

    if (P.IsWord("shared") && (P.IsWord("cbuffer", 1) || P.IsWord("tbuffer", 1)))
    {
        P.Advance();
        P.ParseBuffer(P.IsWord("tbuffer"));
        if (!P.Program.Buffers.empty())
            Source.SharedBuffers.push_back(P.Program.Buffers.back());
        return TRUE;
    }

    if (HcFxObjectWord(P.Peek(), nullptr) != HcFxObjectNone)
    {
        HcFxParseObject(P, 0);
        return TRUE;
    }

    if (P.IsWord("shared") && HcFxObjectWord(P.Peek(1), nullptr) != HcFxObjectNone)
    {
        P.Advance();
        HcFxParseObject(P, HC_STORE_SHARED);
        return TRUE;
    }

    return FALSE;
}
