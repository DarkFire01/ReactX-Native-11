/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 effect expressions: state values and shader array indices computed from parameters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect9.hpp"

/* Version token of an expression, "FX" and 2.0 */
#define HC_FX9_EXPR_VERSION 0x46580200u

#define HC_FX9_TAG_CTAB HC_FOURCC('C', 'T', 'A', 'B')
#define HC_FX9_TAG_CLIT HC_FOURCC('C', 'L', 'I', 'T')
#define HC_FX9_TAG_FXLC HC_FOURCC('F', 'X', 'L', 'C')

/* Comment and end tokens of the shader model 1 to 3 stream */
#define HC_FX9_COMMENT 0x0000FFFEu
#define HC_FX9_END 0x0000FFFFu

/* Operations of the expression machine, high bits of an instruction token */
#define HC_FX9_OP_MOV 0x10000000u

/* Operand files */
#define HC_FX9_FILE_LITERAL 1
#define HC_FX9_FILE_CONSTANT 2
#define HC_FX9_FILE_OUTPUT 4

/* Constant table register set of float4 registers */
#define HC_FX9_REGISTER_FLOAT4 2

/* End marker of the instruction list */
#define HC_FX9_FXLC_END0 0xF0F0F0F0u
#define HC_FX9_FXLC_END1 0x0F0F0F0Fu

/* One scalar the expression reads, a component of a constant or literal register */
struct HC_FX9_OPERAND
{
    UINT File;
    UINT Offset;
};

/* A parameter the expression reads, placed in float4 registers */
struct HC_FX9_USE
{
    const HC_FX9_EXPR_INPUT* Input;
    UINT Register;
    UINT Registers;
};

class HcFx9Expression
{
public:
    HcFx9Expression(_In_ const std::vector<HC_FX9_EXPR_INPUT>& InputList, _Inout_ HcDiagnostics& Diagnostics)
        : Inputs(InputList), Diag(Diagnostics)
    {
    }

    VOID Prepare(_In_ const HC_FX_VALUE* Value);
    BOOL Evaluate(_In_ const HC_FX_VALUE* Value, _Out_ std::vector<HC_FX9_OPERAND>& Out);
    VOID Emit(_In_ const std::vector<HC_FX9_OPERAND>& Result);
    VOID Build(_In_ UINT TableFlags, _Out_ std::vector<BYTE>& Blob);

private:
    const HC_FX9_USE* Use(_In_ const HC_FX9_EXPR_INPUT* Input);
    VOID Flatten(_In_ const HC_TYPE* Type, _In_ UINT Register, _Inout_ std::vector<HC_FX9_OPERAND>& Out);
    std::vector<BYTE> Table(_In_ UINT TableFlags);

    const std::vector<HC_FX9_EXPR_INPUT>& Inputs;
    HcDiagnostics& Diag;
    std::vector<HC_FX9_USE> Uses;
    UINT NextRegister = 0;
    std::vector<double> Literals;
    std::vector<UINT> Code;
    UINT Instructions = 0;
};

/* Registers a type takes when every column or element starts a register */
static UINT
HcFx9Registers(
    _In_ const HC_TYPE* Type)
{
    switch (Type->Shape)
    {
        case HcShapeArray:
            return Type->Count * HcFx9Registers(Type->Element);
        case HcShapeMatrix:
            return Type->Columns;
        case HcShapeStruct:
        {
            UINT Count = 0;

            for (const HC_FIELD& Field : Type->Struct->Fields)
                Count += HcFx9Registers(Field.Type);
            return Count;
        }
        default:
            return 1;
    }
}

const HC_FX9_USE*
HcFx9Expression::Use(
    _In_ const HC_FX9_EXPR_INPUT* Input)
{
    for (const HC_FX9_USE& Known : Uses)
    {
        if (Known.Input == Input)
            return &Known;
    }
    return nullptr;
}

/* Parameters the value reads get registers in the order of their names */
VOID
HcFx9Expression::Prepare(
    _In_ const HC_FX_VALUE* Value)
{
    std::vector<const HC_FX_VALUE*> Pending = { Value };

    while (!Pending.empty())
    {
        const HC_FX_VALUE* Next = Pending.back();

        Pending.pop_back();
        for (const HC_FX_VALUE* Arg : Next->Args)
            Pending.push_back(Arg);
        if (Next->Kind != HcFxValueName && Next->Kind != HcFxValueIndex)
            continue;
        for (const HC_FX9_EXPR_INPUT& Input : Inputs)
        {
            if (Input.Name == Next->Name && Use(&Input) == nullptr)
            {
                HC_FX9_USE Entry;

                Entry.Input = &Input;
                Entry.Register = 0;
                Entry.Registers = HcFx9Registers(Input.Type);
                Uses.push_back(Entry);
            }
        }
    }

    std::sort(Uses.begin(), Uses.end(), [](const HC_FX9_USE& A, const HC_FX9_USE& B) {
        return A.Input->Name < B.Input->Name;
    });
    for (HC_FX9_USE& Entry : Uses)
    {
        Entry.Register = NextRegister;
        NextRegister += Entry.Registers;
    }
}

/* Components of a parameter in register order, each row, column or element starting a register */
VOID
HcFx9Expression::Flatten(
    _In_ const HC_TYPE* Type,
    _In_ UINT Register,
    _Inout_ std::vector<HC_FX9_OPERAND>& Out)
{
    if (Type->Shape == HcShapeArray)
    {
        for (UINT Element = 0; Element < Type->Count; Element++)
            Flatten(Type->Element, Register + Element * HcFx9Registers(Type->Element), Out);
        return;
    }

    if (Type->Shape == HcShapeMatrix)
    {
        /* Expressions read every matrix by columns, row_major or not */
        UINT Lines = Type->Columns;
        UINT Width = Type->Rows;

        for (UINT Line = 0; Line < Lines; Line++)
        {
            for (UINT Component = 0; Component < Width; Component++)
                Out.push_back({ HC_FX9_FILE_CONSTANT, (Register + Line) * 4 + Component });
        }
        return;
    }

    for (UINT Component = 0; Component < HcComponentCount(Type); Component++)
        Out.push_back({ HC_FX9_FILE_CONSTANT, Register * 4 + Component });
}

/* Scalars of a value, in the order the state receives them */
BOOL
HcFx9Expression::Evaluate(
    _In_ const HC_FX_VALUE* Value,
    _Out_ std::vector<HC_FX9_OPERAND>& Out)
{
    Out.clear();

    if (Value->Kind == HcFxValueName && Value->Swizzle.empty())
    {
        for (const HC_FX9_EXPR_INPUT& Input : Inputs)
        {
            const HC_FX9_USE* Entry;
            const HC_TYPE* Type = Input.Type;

            if (Input.Name != Value->Name)
                continue;
            if (HcFxElementType(Type)->Shape < HcShapeScalar || HcFxElementType(Type)->Shape > HcShapeMatrix)
                break;

            Entry = Use(&Input);
            Flatten(Type, Entry->Register, Out);
            return TRUE;
        }
    }

    Diag.Error(&Value->Location, 0, "ID3DXEffectCompiler: Unsupported expression in state assignment");
    return FALSE;
}

/* Moves the result to the output registers, one move per run of whole source registers */
VOID
HcFx9Expression::Emit(
    _In_ const std::vector<HC_FX9_OPERAND>& Result)
{
    size_t At = 0;

    while (At < Result.size())
    {
        size_t Length = 1;

        while (At + Length < Result.size() && Length < 4 && Result[At + Length].File == Result[At].File &&
               Result[At + Length].Offset == Result[At].Offset + Length && (Result[At + Length].Offset & 3) != 0)
        {
            Length++;
        }

        Code.push_back(HC_FX9_OP_MOV | (UINT)Length);
        Code.push_back(1);
        Code.push_back(0);
        Code.push_back(Result[At].File);
        Code.push_back(Result[At].Offset);
        Code.push_back(0);
        Code.push_back(HC_FX9_FILE_OUTPUT);
        Code.push_back((UINT)At);
        Instructions++;
        At += Length;
    }
}

static VOID
HcFx9PutWord(
    _Inout_ std::vector<BYTE>& Out,
    _In_ UINT Value)
{
    Out.insert(Out.end(), (const BYTE*)&Value, (const BYTE*)&Value + sizeof(Value));
}

static VOID
HcFx9PutPadded(
    _Inout_ std::vector<BYTE>& Out,
    _In_z_ PCSTR Text)
{
    Out.insert(Out.end(), Text, Text + strlen(Text) + 1);
    while (Out.size() & 3)
        Out.push_back(0xAB);
}

/* Constant table type class of a parameter type */
static UINT
HcFx9TableClass(
    _In_ const HC_TYPE* Leaf)
{
    switch (Leaf->Shape)
    {
        case HcShapeVector:
            return 1;
        case HcShapeMatrix:
            return 3;
        default:
            return 0;
    }
}

std::vector<BYTE>
HcFx9Expression::Table(
    _In_ UINT TableFlags)
{
    static const CHAR Creator[] = "Microsoft (R) HLSL Shader Compiler 10.1";
    std::vector<BYTE> Out;
    std::vector<const HC_FX9_USE*> Sorted;
    std::vector<size_t> EntryAt;
    size_t TargetAt;
    size_t CreatorAt;

    for (const HC_FX9_USE& Entry : Uses)
        Sorted.push_back(&Entry);
    std::sort(Sorted.begin(), Sorted.end(), [](const HC_FX9_USE* A, const HC_FX9_USE* B) {
        return A->Input->Name < B->Input->Name;
    });

    Out.resize(28 + 20 * Sorted.size(), 0);
    for (size_t Index = 0; Index < Sorted.size(); Index++)
    {
        const HC_FX9_USE* Entry = Sorted[Index];
        const HC_TYPE* Leaf = Entry->Input->Type;
        UINT Elements = 1;
        UINT Words[5];
        UINT Base;
        size_t Default;

        while (Leaf->Shape == HcShapeArray)
        {
            Elements *= Leaf->Count;
            Leaf = Leaf->Element;
        }
        Base = Leaf->Base == HcBaseBool ? 1 : (Leaf->Base == HcBaseInt || Leaf->Base == HcBaseUint) ? 2 : 3;

        Words[0] = (UINT)Out.size();
        HcFx9PutPadded(Out, Entry->Input->Name.c_str());
        Words[3] = (UINT)Out.size();
        HcFx9PutWord(Out, HcFx9TableClass(Leaf) | (Base << 16));
        HcFx9PutWord(Out, (Leaf->Shape == HcShapeMatrix ? Leaf->Rows : 1) | (Leaf->Columns << 16));
        HcFx9PutWord(Out, Elements);
        HcFx9PutWord(Out, 0);

        /* Defaults per register, as floats */
        Words[4] = (UINT)Out.size();
        Default = Out.size();
        Out.resize(Out.size() + 16 * Entry->Registers, 0);
        if (!Entry->Input->Default.empty())
        {
            UINT Lines = 1;
            UINT Width = HcComponentCount(Leaf);
            BOOL Transpose = FALSE;
            UINT Count = HcComponentCount(Leaf);

            /* A matrix register holds one column */
            if (Leaf->Shape == HcShapeMatrix)
            {
                Transpose = TRUE;
                Lines = Leaf->Columns;
                Width = Leaf->Rows;
            }
            for (UINT Element = 0; Element < Elements; Element++)
            {
                for (UINT Line = 0; Line < Lines; Line++)
                {
                    for (UINT Component = 0; Component < Width; Component++)
                    {
                        UINT Source = Element * Count + (Transpose ? Component * Leaf->Columns + Line : Line * Width + Component);
                        HC_SCALAR Value = {};
                        float Float;

                        if (Source >= Entry->Input->Default.size())
                            continue;
                        Value = Entry->Input->Default[Source];
                        Float = HcIsFloatBase(Leaf->Base) ? Value.Float : Leaf->Base == HcBaseBool ? (float)(Value.Uint != 0)
                              : Leaf->Base == HcBaseUint ? (float)Value.Uint : (float)Value.Int;
                        memcpy(&Out[Default + ((Element * Lines + Line) * 4 + Component) * 4], &Float, sizeof(Float));
                    }
                }
            }
        }

        Words[1] = HC_FX9_REGISTER_FLOAT4 | (Entry->Register << 16);
        Words[2] = Entry->Registers;
        memcpy(&Out[28 + 20 * Index], Words, sizeof(Words));
    }

    TargetAt = Out.size();
    Out.insert(Out.end(), { 't', 'x', 0 });
    CreatorAt = Out.size();
    HcFx9PutPadded(Out, Creator);

    {
        UINT Header[7] = { 28, (UINT)CreatorAt, HC_FX9_EXPR_VERSION, (UINT)Sorted.size(), Sorted.empty() ? 0u : 28u,
                           TableFlags, (UINT)TargetAt };

        memcpy(Out.data(), Header, sizeof(Header));
    }
    return Out;
}

static VOID
HcFx9PutComment(
    _Inout_ std::vector<BYTE>& Out,
    _In_ UINT Tag,
    _In_ const std::vector<BYTE>& Body)
{
    HcFx9PutWord(Out, HC_FX9_COMMENT | ((UINT)(Body.size() / 4 + 1) << 16));
    HcFx9PutWord(Out, Tag);
    Out.insert(Out.end(), Body.begin(), Body.end());
}

VOID
HcFx9Expression::Build(
    _In_ UINT TableFlags,
    _Out_ std::vector<BYTE>& Blob)
{
    std::vector<BYTE> Literal;
    std::vector<BYTE> Program;

    Blob.clear();
    HcFx9PutWord(Blob, HC_FX9_EXPR_VERSION);
    HcFx9PutComment(Blob, HC_FX9_TAG_CTAB, Table(TableFlags));

    HcFx9PutWord(Literal, (UINT)Literals.size());
    for (double Value : Literals)
        Literal.insert(Literal.end(), (const BYTE*)&Value, (const BYTE*)&Value + sizeof(Value));
    HcFx9PutComment(Blob, HC_FX9_TAG_CLIT, Literal);

    HcFx9PutWord(Program, Instructions);
    for (UINT Word : Code)
        HcFx9PutWord(Program, Word);
    HcFx9PutWord(Program, HC_FX9_FXLC_END0);
    HcFx9PutWord(Program, HC_FX9_FXLC_END1);
    HcFx9PutComment(Blob, HC_FX9_TAG_FXLC, Program);

    HcFx9PutWord(Blob, HC_FX9_END);
}

BOOL
HcFx9CompileExpression(
    _In_ const HC_FX_VALUE* Value,
    _In_ const std::vector<HC_FX9_EXPR_INPUT>& Inputs,
    _In_ UINT TableFlags,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<BYTE>& Blob,
    _Out_ UINT* Components)
{
    HcFx9Expression Expression(Inputs, Diag);
    std::vector<HC_FX9_OPERAND> Result;

    Blob.clear();
    *Components = 0;
    Expression.Prepare(Value);
    if (!Expression.Evaluate(Value, Result))
        return FALSE;

    Expression.Emit(Result);
    Expression.Build(TableFlags, Blob);
    *Components = (UINT)Result.size();
    return TRUE;
}
