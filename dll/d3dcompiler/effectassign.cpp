/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     State assignments of effect passes and state objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effectgen.hpp"

/* Pass functions and the states their arguments go to, in the order they are stored */
static const struct
{
    PCSTR Name;
    UINT States[3];
    /* Argument that feeds each state */
    UINT Args[3];
    UINT Count;
} HcFxSetFunctions[] = {
    { "SetVertexShader", { 6 }, { 0 }, 1 },
    { "SetPixelShader", { 7 }, { 0 }, 1 },
    { "SetGeometryShader", { 8 }, { 0 }, 1 },
    { "SetHullShader", { 56 }, { 0 }, 1 },
    { "SetDomainShader", { 57 }, { 0 }, 1 },
    { "SetComputeShader", { 58 }, { 0 }, 1 },
    { "SetBlendState", { 10, 11, 2 }, { 1, 2, 0 }, 3 },
    { "SetDepthStencilState", { 9, 1 }, { 1, 0 }, 2 },
    { "SetRasterizerState", { 0 }, { 0 }, 1 },
};

BOOL
HcFxBuilder::Error(
    _In_ const HC_LOCATION& Location,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    Diag.ErrorV(&Location, 0, Format, Arguments);
    va_end(Arguments);
    Failed = TRUE;
    return FALSE;
}

/* Base and component count of a constructor name like float4 or uint2 */
static BOOL
HcFxConstructorType(
    _In_ const std::string& Name,
    _Out_ UINT* Base,
    _Out_ UINT* Count)
{
    static const struct
    {
        PCSTR Prefix;
        UINT Base;
    } Prefixes[] = {
        { "float", HC_FX_CONSTANT_FLOAT }, { "half", HC_FX_CONSTANT_FLOAT }, { "double", HC_FX_CONSTANT_FLOAT },
        { "uint", HC_FX_CONSTANT_UINT }, { "dword", HC_FX_CONSTANT_UINT }, { "int", HC_FX_CONSTANT_INT },
        { "bool", HC_FX_CONSTANT_BOOL },
    };

    for (const auto& Entry : Prefixes)
    {
        size_t Length = strlen(Entry.Prefix);

        if (Name.compare(0, Length, Entry.Prefix) != 0)
            continue;
        *Base = Entry.Base;
        if (Name.size() == Length)
        {
            *Count = 1;
            return TRUE;
        }
        if (Name.size() == Length + 1 && Name[Length] >= '1' && Name[Length] <= '4')
        {
            *Count = Name[Length] - '0';
            return TRUE;
        }
        if (Name.size() == Length + 3 && Name[Length + 1] == 'x' && Name[Length] >= '1' && Name[Length] <= '4' &&
            Name[Length + 2] >= '1' && Name[Length + 2] <= '4')
        {
            *Count = (Name[Length] - '0') * (Name[Length + 2] - '0');
            return TRUE;
        }
    }

    *Base = 0;
    *Count = 0;
    return FALSE;
}

/* Converts one constant component to another component type */
static std::pair<UINT, UINT>
HcFxConvertConstant(
    _In_ const std::pair<UINT, UINT>& Value,
    _In_ UINT Base)
{
    HC_SCALAR In;
    HC_SCALAR Out;
    BOOL IsFloat = Value.first == HC_FX_CONSTANT_FLOAT;

    In.Uint = Value.second;
    switch (Base)
    {
        case HC_FX_CONSTANT_FLOAT:
            Out.Float = IsFloat ? In.Float : Value.first == HC_FX_CONSTANT_UINT ? (float)In.Uint : (float)In.Int;
            break;
        case HC_FX_CONSTANT_INT:
            Out.Int = IsFloat ? (INT)In.Float : In.Int;
            break;
        case HC_FX_CONSTANT_UINT:
            Out.Uint = IsFloat ? (UINT)In.Float : In.Uint;
            break;
        default:
            Out.Uint = (IsFloat ? In.Float != 0.0f : In.Uint != 0) ? 1 : 0;
            break;
    }
    return { Base, Out.Uint };
}

static UINT
HcFxConstantBase(
    _In_ HC_BASE Base)
{
    switch (Base)
    {
        case HcBaseFloat:
            return HC_FX_CONSTANT_FLOAT;
        case HcBaseUint:
            return HC_FX_CONSTANT_UINT;
        case HcBaseBool:
            return HC_FX_CONSTANT_BOOL;
        default:
            return HC_FX_CONSTANT_INT;
    }
}

/* Folds the value into constants; FALSE after reporting what could not be folded */
BOOL
HcFxBuilder::Evaluate(
    _In_ const HC_FX_STATE* State,
    _In_ const HC_FX_VALUE* Value,
    _Out_ std::vector<std::pair<UINT, UINT>>& Constants)
{
    Constants.clear();

    switch (Value->Kind)
    {
        case HcFxValueNumber:
            Constants.push_back({ HcFxConstantBase(Value->Base), Value->Number.Uint });
            return TRUE;

        case HcFxValueName:
        {
            UINT Number;

            if (HcFxFindEnum(State, Value->Name, &Number) || Value->Name == "NULL")
            {
                Constants.push_back({ HC_FX_CONSTANT_INT, Number });
                return TRUE;
            }
            return Error(Value->Location, "Unrecognized RHS value in assignment: '%s'", Value->Name.c_str());
        }

        case HcFxValueConstruct:
        {
            UINT Base;
            UINT Count;

            if (!HcFxConstructorType(Value->Name, &Base, &Count))
                return Error(Value->Location, "Unrecognized RHS value in assignment: '%s'", Value->Name.c_str());

            for (const HC_FX_VALUE* Arg : Value->Args)
            {
                std::vector<std::pair<UINT, UINT>> Part;

                if (!Evaluate(State, Arg, Part))
                    return FALSE;
                for (const auto& Component : Part)
                    Constants.push_back(HcFxConvertConstant(Component, Base));
            }
            return TRUE;
        }

        case HcFxValueUnary:
        {
            if (!Evaluate(State, Value->Args[0], Constants))
                return FALSE;

            for (auto& Component : Constants)
            {
                HC_SCALAR Scalar;

                Scalar.Uint = Component.second;
                if (Value->Op == "-")
                {
                    if (Component.first == HC_FX_CONSTANT_FLOAT)
                        Scalar.Float = -Scalar.Float;
                    else
                        Scalar.Int = -Scalar.Int;
                }
                else if (Value->Op == "!")
                {
                    Scalar.Uint = Component.first == HC_FX_CONSTANT_FLOAT ? Scalar.Float == 0.0f : Scalar.Uint == 0;
                    Component.first = HC_FX_CONSTANT_BOOL;
                }
                else if (Value->Op == "~")
                {
                    Scalar.Uint = ~Scalar.Uint;
                }
                Component.second = Scalar.Uint;
            }
            return TRUE;
        }

        case HcFxValueBinary:
        {
            std::vector<std::pair<UINT, UINT>> Left;
            std::vector<std::pair<UINT, UINT>> Right;

            if (!Evaluate(State, Value->Args[0], Left) || !Evaluate(State, Value->Args[1], Right))
                return FALSE;
            if (Left.size() != Right.size() && Left.size() != 1 && Right.size() != 1)
                return Error(Value->Location, "There was an error compiling expression");

            for (size_t Index = 0; Index < std::max(Left.size(), Right.size()); Index++)
            {
                auto A = Left[Left.size() == 1 ? 0 : Index];
                auto B = Right[Right.size() == 1 ? 0 : Index];
                UINT Base = std::max(A.first == HC_FX_CONSTANT_BOOL ? HC_FX_CONSTANT_INT : A.first,
                                B.first == HC_FX_CONSTANT_BOOL ? HC_FX_CONSTANT_INT : B.first);
                HC_SCALAR X;
                HC_SCALAR Y;
                HC_SCALAR R;

                /* Float wins over the integers */
                if (A.first == HC_FX_CONSTANT_FLOAT || B.first == HC_FX_CONSTANT_FLOAT)
                    Base = HC_FX_CONSTANT_FLOAT;
                X.Uint = HcFxConvertConstant(A, Base).second;
                Y.Uint = HcFxConvertConstant(B, Base).second;
                R.Uint = 0;

                if (Base == HC_FX_CONSTANT_FLOAT)
                {
                    if (Value->Op == "+")
                        R.Float = X.Float + Y.Float;
                    else if (Value->Op == "-")
                        R.Float = X.Float - Y.Float;
                    else if (Value->Op == "*")
                        R.Float = X.Float * Y.Float;
                    else if (Value->Op == "/")
                        R.Float = X.Float / Y.Float;
                    else
                        return Error(Value->Location, "There was an error compiling expression");
                }
                else
                {
                    if (Value->Op == "+")
                        R.Uint = X.Uint + Y.Uint;
                    else if (Value->Op == "-")
                        R.Uint = X.Uint - Y.Uint;
                    else if (Value->Op == "*")
                        R.Uint = X.Uint * Y.Uint;
                    else if (Value->Op == "/" && Y.Uint != 0)
                        R.Uint = Base == HC_FX_CONSTANT_UINT ? X.Uint / Y.Uint : (UINT)(X.Int / Y.Int);
                    else if (Value->Op == "%" && Y.Uint != 0)
                        R.Uint = Base == HC_FX_CONSTANT_UINT ? X.Uint % Y.Uint : (UINT)(X.Int % Y.Int);
                    else if (Value->Op == "|")
                        R.Uint = X.Uint | Y.Uint;
                    else if (Value->Op == "&")
                        R.Uint = X.Uint & Y.Uint;
                    else if (Value->Op == "^")
                        R.Uint = X.Uint ^ Y.Uint;
                    else if (Value->Op == "<<")
                        R.Uint = X.Uint << (Y.Uint & 31);
                    else if (Value->Op == ">>")
                        R.Uint = Base == HC_FX_CONSTANT_UINT ? X.Uint >> (Y.Uint & 31) : (UINT)(X.Int >> (Y.Uint & 31));
                    else
                        return Error(Value->Location, "There was an error compiling expression");
                }
                Constants.push_back({ Base, R.Uint });
            }
            return TRUE;
        }

        default:
            return Error(Value->Location, "Illegal initializer");
    }
}

/* Is the state one that holds a shader */
static BOOL
HcFxIsShaderState(
    _In_ const HC_FX_STATE* State)
{
    return State->Lhs >= HcFxLhsVertexShader && State->Lhs <= HcFxLhsComputeShader;
}

/* Object kinds a state that holds an object accepts */
static BOOL
HcFxObjectFits(
    _In_ const HC_FX_STATE* State,
    _In_ UINT Kind)
{
    switch (State->Lhs)
    {
        case HcFxLhsRasterizer:
            return Kind == HC_FX_RASTERIZER;
        case HcFxLhsDepthStencil:
            return Kind == HC_FX_DEPTH_STENCIL;
        case HcFxLhsBlend:
            return Kind == HC_FX_BLEND;
        case HcFxLhsRenderTargetView:
            return Kind == HC_FX_RENDER_TARGET_VIEW;
        case HcFxLhsDepthStencilView:
            return Kind == HC_FX_DEPTH_STENCIL_VIEW;
        case HcFxLhsVertexShader:
            return Kind == HC_FX_VERTEX_SHADER || Kind == HC_FX_VERTEX_SHADER_5;
        case HcFxLhsPixelShader:
            return Kind == HC_FX_PIXEL_SHADER || Kind == HC_FX_PIXEL_SHADER_5;
        case HcFxLhsGeometryShader:
            return Kind == HC_FX_GEOMETRY_SHADER || Kind == HC_FX_GEOMETRY_SHADER_SO || Kind == HC_FX_GEOMETRY_SHADER_5;
        case HcFxLhsHullShader:
            return Kind == HC_FX_HULL_SHADER;
        case HcFxLhsDomainShader:
            return Kind == HC_FX_DOMAIN_SHADER;
        case HcFxLhsComputeShader:
            return Kind == HC_FX_COMPUTE_SHADER;
        case HcFxLhsResource:
            return (Kind >= HC_FX_TEXTURE && Kind <= HC_FX_TEXTURE_CUBE) || Kind == HC_FX_BUFFER ||
                   Kind == HC_FX_TEXTURE_CUBE_ARRAY || Kind >= HC_FX_RW_TEXTURE_1D;
        default:
            return FALSE;
    }
}

/* A variable declared before the technique or object being compiled */
const HC_FX_VAR*
HcFxBuilder::FindVariable(
    _In_ const std::string& Name)
{
    for (const HC_FX_CBUFFER& Buffer : Buffers)
    {
        for (const HC_FX_VAR& Var : Buffer.Variables)
        {
            if (Var.Name == Name && Var.Order < VisibleOrder)
                return &Var;
        }
    }
    for (const HC_FX_VAR& Var : Objects)
    {
        if (Var.Name == Name && Var.Order < VisibleOrder)
            return &Var;
    }
    for (const HC_FX_VAR& Var : SharedObjects)
    {
        if (Var.Name == Name && Var.Order < VisibleOrder)
            return &Var;
    }
    return nullptr;
}

/* Does the value name a variable anywhere inside it */
BOOL
HcFxBuilder::UsesVariable(
    _In_ const HC_FX_VALUE* Value)
{
    if ((Value->Kind == HcFxValueName || Value->Kind == HcFxValueIndex) && FindVariable(Value->Name) != nullptr)
        return TRUE;
    for (const HC_FX_VALUE* Arg : Value->Args)
    {
        if (UsesVariable(Arg))
            return TRUE;
    }
    return FALSE;
}

BOOL
HcFxBuilder::CompileObjectValue(
    _In_ const HC_FX_STATE* State,
    _In_ const HC_FX_VALUE* Value,
    _Out_ HC_FX_OUT_ASSIGN& Out)
{
    const HC_FX_VAR* Var;
    const HC_FX_VALUE* Inner;
    const HC_FX_VAR* IndexVar;
    std::vector<std::pair<UINT, UINT>> Index;

    if (HcFxIsShaderState(State) && (Value->Kind == HcFxValueCompile || Value->Kind == HcFxValueStreamOut))
    {
        if (!CompileShaderValue(Value, 0, Out.Shader))
            return FALSE;
        Out.Rhs = Out.Shader.Streams != 0 ? HC_FX_RHS_INLINE_SHADER_5 : HC_FX_RHS_INLINE_SHADER;
        return TRUE;
    }

    if ((Value->Kind != HcFxValueName && Value->Kind != HcFxValueIndex) || Value->Name == "NULL")
    {
        if (!Evaluate(State, Value, Out.Constants))
            return FALSE;
        if (Out.Constants.size() != 1 || Out.Constants[0].second != 0)
            return Error(Value->Location, "Assignment %s: Only 0 and NULL are valid constants for an object assignment",
                         State->Name);
        return TRUE;
    }

    Var = FindVariable(Value->Name);
    if (Var == nullptr)
    {
        HC_LOCATION Where = Value->Location;

        if (Value->Kind == HcFxValueIndex)
            Where.EndColumn = Where.Column + (UINT)Value->Name.size() - 1;
        return Error(Where, "Unrecognized token %s", Value->Name.c_str());
    }
    if (Var->Type->Class != HC_FX_CLASS_OBJECT || !HcFxObjectFits(State, Var->Type->Desc))
        return Error(Value->Location, "Assignment %s: Left-hand side type does not match right-hand side type", State->Name);

    Out.Name = Value->Name;
    if (Value->Kind == HcFxValueName)
    {
        if (Var->Type->Elements != 0)
            return Error(Value->Location, "Assignment %s: Non-array right-hand type expected", State->Name);
        Out.Rhs = HC_FX_RHS_VARIABLE;
        return TRUE;
    }

    /* A uint scalar names the index directly, anything else needs an expression */
    Inner = Value->Args[0];
    IndexVar = Inner->Kind == HcFxValueName ? FindVariable(Inner->Name) : nullptr;
    if (IndexVar != nullptr && IndexVar->Type->Class == HC_FX_CLASS_NUMERIC && IndexVar->Type->Desc == 0x919)
    {
        Out.Rhs = HC_FX_RHS_VARIABLE_INDEX;
        Out.IndexName = Inner->Name;
        return TRUE;
    }
    if (UsesVariable(Inner))
    {
        Out.Rhs = HC_FX_RHS_EXPRESSION_INDEX;
        return IndexExpression(Inner, Out.Expression);
    }

    if (!Evaluate(State, Inner, Index) || Index.size() != 1)
        return FALSE;
    Out.Rhs = HC_FX_RHS_CONSTANT_INDEX;
    Out.ConstantIndex = HcFxConvertConstant(Index[0], HC_FX_CONSTANT_UINT).second;
    if (Var->Type->Elements == 0 || Out.ConstantIndex >= Var->Type->Elements)
    {
        return Error(Value->Location, "Invalid assignment index (%u). Maximum allowed is %u.", Out.ConstantIndex,
                     Var->Type->Elements != 0 ? Var->Type->Elements - 1 : 0);
    }
    return TRUE;
}

BOOL
HcFxBuilder::CompileValue(
    _In_ const HC_FX_STATE* State,
    _In_ const HC_FX_VALUE* Value,
    _In_ HC_FX_BLOCK_KIND Kind,
    _Out_ HC_FX_OUT_ASSIGN& Out)
{
    static const CHAR PerformanceMode[] =
        "Assignment %s: Only literal right-hand side values are allowed in state blocks in Effects performance mode";

    Out.Rhs = HC_FX_RHS_CONSTANT;
    if (State->Lhs != HcFxLhsNumber)
        return CompileObjectValue(State, Value, Out);

    if (Value->Kind == HcFxValueName)
    {
        UINT Number;

        if (!HcFxFindEnum(State, Value->Name, &Number) && Value->Name != "NULL")
        {
            const HC_FX_VAR* Var = FindVariable(Value->Name);

            if (Var == nullptr)
            {
                if (Kind == HcFxBlockPass)
                    return Error(Value->Location, "Unrecognized token %s", Value->Name.c_str());
                return Error(Value->Location, "Unrecognized RHS value in assignment: '%s'", Value->Name.c_str());
            }
            if (Kind != HcFxBlockPass)
                return Error(Value->Location, PerformanceMode, State->Name);
            if (Var->Type->Class != HC_FX_CLASS_NUMERIC)
            {
                return Error(Value->Location, "Assignment %s: Left-hand side type does not match right-hand side type",
                             State->Name);
            }
            Out.Rhs = HC_FX_RHS_VARIABLE;
            Out.Name = Value->Name;
            return TRUE;
        }
    }

    if (UsesVariable(Value))
    {
        if (Kind != HcFxBlockPass)
            return Error(Value->Location, PerformanceMode, State->Name);
        return Error(Value->Location, "Effect expressions in state assignments are not supported yet");
    }

    if (!Evaluate(State, Value, Out.Constants))
        return FALSE;
    if (Out.Constants.size() != State->Dimension)
    {
        return Error(Value->Location, "Assignment %s: Dimensionality mismatch (LHS expects %u, RHS has %u)", State->Name,
                     State->Dimension, (UINT)Out.Constants.size());
    }
    return TRUE;
}

BOOL
HcFxBuilder::CompileAssign(
    _In_ const HC_FX_ASSIGN& Assign,
    _In_ HC_FX_BLOCK_KIND Kind,
    _Inout_ HC_FX_OUT_BLOCK& Out)
{
    const HC_FX_STATE* State;
    UINT Count;
    UINT First = 0;
    UINT Last = 0;

    if (!Assign.Function.empty())
    {
        for (const auto& Function : HcFxSetFunctions)
        {
            if (Assign.Function != Function.Name)
                continue;

            if (Assign.Args.size() != Function.Count)
            {
                Diag.Error(&Assign.Location, 3000, "parameter count mismatch (%s)", Assign.Function.c_str());
                Failed = TRUE;
                return FALSE;
            }

            /* Hull, domain and compute shaders came with fx_5_0 */
            if (!Fx5 && (Function.States[0] == 56 || Function.States[0] == 57 || Function.States[0] == 58))
                return Error(Assign.Location, "%s is not supported on %s", Assign.Function.c_str(), Fx41 ? "fx_4_1" : "fx_4_0");

            for (UINT Index = 0; Index < Function.Count; Index++)
            {
                HC_FX_OUT_ASSIGN Item;

                State = HcFxStateById(Function.States[Index]);
                Item.State = State->Id;
                if (!CompileValue(State, Assign.Args[Function.Args[Index]], Kind, Item))
                    return FALSE;
                Out.push_back(Item);
            }
            return TRUE;
        }
        return Error(Assign.Location, "%s is not supported yet", Assign.Function.c_str());
    }

    State = HcFxFindState(Assign.State);
    if (State == nullptr)
        return Error(Assign.Location, "Unrecognized state '%s'", Assign.State.c_str());
    if (State->Block != Kind)
    {
        return Error(Assign.Location, "State '%s' belongs in %s blocks, not %s blocks", State->Name,
                     HcFxBlockName(State->Block), HcFxBlockName(Kind));
    }
    if (State->Id == 5)
        return Error(Assign.Location, "GenerateMips is not supported in %s", Fx5 ? "fx_5_0" : Fx41 ? "fx_4_1" : "fx_4_0");

    /* Blend factors and operations are per render target from fx_4_1 on */
    Count = State->Count;
    if (Count == HC_FX_PER_TARGET)
        Count = (Fx5 || Fx41) ? 8 : 0;

    if (Assign.Index != nullptr)
    {
        std::vector<std::pair<UINT, UINT>> Index;

        if (!Evaluate(State, Assign.Index, Index) || Index.size() != 1)
            return FALSE;
        First = HcFxConvertConstant(Index[0], HC_FX_CONSTANT_UINT).second;
        if (Count == 0 || First >= Count)
            return Error(Assign.Location, "Max index for effect state '%s' is %u", State->Name, Count == 0 ? 0 : Count - 1);
        Last = First;
    }
    else if (State->Count == 8)
    {
        return Error(Assign.Location, "Index is required for state '%s'", State->Name);
    }
    else if (Count != 0)
    {
        Last = Count - 1;
    }

    for (UINT Index = First; Index <= Last; Index++)
    {
        HC_FX_OUT_ASSIGN Item;

        Item.State = State->Id;
        Item.Index = Index;
        if (!CompileValue(State, Assign.Value, Kind, Item))
            return FALSE;
        Out.push_back(Item);
    }
    return TRUE;
}

BOOL
HcFxBuilder::CompileBlock(
    _In_ const HC_FX_BLOCK& Block,
    _In_ HC_FX_BLOCK_KIND Kind,
    _Out_ HC_FX_OUT_BLOCK& Out)
{
    Out.clear();
    for (const HC_FX_ASSIGN& Assign : Block)
    {
        if (!CompileAssign(Assign, Kind, Out))
            return FALSE;
    }

    /* A later assignment of the same state and index replaces the earlier one */
    for (size_t Index = 0; Index < Out.size(); Index++)
    {
        for (size_t Earlier = 0; Earlier < Index; Earlier++)
        {
            if (Out[Earlier].State == Out[Index].State && Out[Earlier].Index == Out[Index].Index)
            {
                Out.erase(Out.begin() + Earlier);
                Index--;
                break;
            }
        }
    }
    return TRUE;
}
