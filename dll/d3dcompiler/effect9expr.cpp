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
#define HC_FX9_OP_NEG 0x10100000u
#define HC_FX9_OP_RCP 0x10300000u
#define HC_FX9_OP_FRC 0x10400000u
#define HC_FX9_OP_EXP 0x10500000u
#define HC_FX9_OP_LOG 0x10600000u
#define HC_FX9_OP_RSQ 0x10700000u
#define HC_FX9_OP_SIN 0x10800000u
#define HC_FX9_OP_COS 0x10900000u
#define HC_FX9_OP_ASIN 0x10A00000u
#define HC_FX9_OP_ACOS 0x10B00000u
#define HC_FX9_OP_ATAN 0x10C00000u
#define HC_FX9_OP_MIN 0x20000000u
#define HC_FX9_OP_MAX 0x20100000u
#define HC_FX9_OP_LT 0x20200000u
#define HC_FX9_OP_GE 0x20300000u
#define HC_FX9_OP_ADD 0x20400000u
#define HC_FX9_OP_MUL 0x20500000u
#define HC_FX9_OP_ATAN2 0x20600000u
#define HC_FX9_OP_DOT 0x50000000u

/* Set on two operand instructions whose first operand is one scalar for every component */
#define HC_FX9_OP_SCALAR_FIRST 0x80000000u

/* Operand files; literals not placed in the literal table yet use HC_FX9_FILE_VALUE */
#define HC_FX9_FILE_VALUE 0
#define HC_FX9_FILE_LITERAL 1
#define HC_FX9_FILE_CONSTANT 2
#define HC_FX9_FILE_OUTPUT 4
#define HC_FX9_FILE_TEMP 7

/* Constant table register set of float4 registers */
#define HC_FX9_REGISTER_FLOAT4 2

/* End marker of the instruction list */
#define HC_FX9_FXLC_END0 0xF0F0F0F0u
#define HC_FX9_FXLC_END1 0x0F0F0F0Fu

/*
 * One scalar of a value: a component of a register file, or a literal. Parameter components keep their
 * offset inside the parameter and get a register when an instruction first reads them.
 */
struct HC_FX9_OPERAND
{
    UINT File;
    UINT Offset;
    double Literal;
    UINT Input = MAXUINT;
    /* Elements picked at run time: the scalar holding the element index */
    BOOL Indexed = FALSE;
    UINT IndexFile = 0;
    UINT IndexOffset = 0;
    UINT IndexInput = MAXUINT;
};

/* An evaluated value, its scalars in component order and its HLSL component type */
struct HC_FX9_RESULT
{
    std::vector<HC_FX9_OPERAND> Parts;
    HC_BASE Base = HcBaseFloat;
    /* A whole parameter that needs no instruction of its own */
    BOOL Leaf = FALSE;
};

static BOOL
HcFx9AllLiteral(
    _In_ const HC_FX9_RESULT& Value)
{
    for (const HC_FX9_OPERAND& Part : Value.Parts)
    {
        if (Part.File != HC_FX9_FILE_VALUE)
            return FALSE;
    }
    return TRUE;
}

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
    BOOL Evaluate(_In_ const HC_FX_VALUE* Value, _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out);
    VOID Emit(_In_ const std::vector<HC_FX9_OPERAND>& Result, _In_opt_ const std::vector<UINT>* Dest = nullptr);
    VOID Build(_In_ UINT TableFlags, _Out_ std::vector<BYTE>& Blob);

private:
    const HC_FX9_USE* Use(_In_ const HC_FX9_EXPR_INPUT* Input);
    VOID Flatten(_In_ const HC_TYPE* Type, _In_ UINT Input, _In_ UINT Register, _Inout_ std::vector<HC_FX9_OPERAND>& Out);
    std::vector<BYTE> Table(_In_ UINT TableFlags);
    BOOL Unsupported(_In_ const HC_FX_VALUE* Value);
    VOID Place(_Inout_ HC_FX9_RESULT& Value);
    UINT Temporaries(_In_ UINT Count, _In_ const HC_FX9_RESULT* ReadA, _In_opt_ const HC_FX9_RESULT* ReadB);
    VOID Release(_In_ const HC_FX9_RESULT& Value);
    VOID Instruction(_In_ UINT Op, _In_ UINT Count, _In_ const std::vector<const HC_FX9_OPERAND*>& Sources,
                     _In_ UINT DestFile, _In_ UINT DestOffset);
    VOID Unary(_In_ UINT Op, _In_ HC_FX9_RESULT& Source, _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out, _In_ BOOL Keep = FALSE);
    VOID Binary(_In_ UINT Op, _In_ BOOL Commutative, _In_ HC_FX9_RESULT& Left, _In_ HC_FX9_RESULT& Right,
                _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out);
    BOOL Call(_In_ const HC_FX_VALUE* Value, _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out);
    BOOL Reassociate(_In_ const HC_FX_VALUE* Value, _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out);
    BOOL Inverse(_In_ const HC_FX_VALUE* Value, _In_ BOOL Root, _Out_ HC_FX9_RESULT& Out);

    const std::vector<HC_FX9_EXPR_INPUT>& Inputs;
    HcDiagnostics& Diag;
    std::vector<HC_FX9_USE> Uses;
    UINT NextRegister = 0;
    std::vector<BOOL> Live;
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

/* Parameters get registers in declaration order, see Prepare */
const HC_FX9_USE*
HcFx9Expression::Use(
    _In_ const HC_FX9_EXPR_INPUT* Input)
{
    HC_FX9_USE Entry;

    for (const HC_FX9_USE& Known : Uses)
    {
        if (Known.Input == Input)
            return &Known;
    }

    Entry.Input = Input;
    Entry.Register = NextRegister;
    Entry.Registers = HcFx9Registers(Input->Type);
    NextRegister += Entry.Registers;
    Uses.push_back(Entry);
    return &Uses.back();
}

/* The parameters a value names take registers in the order they were declared */
VOID
HcFx9Expression::Prepare(
    _In_ const HC_FX_VALUE* Value)
{
    std::vector<const HC_FX_VALUE*> Pending = { Value };
    std::vector<UINT> Needed(Inputs.size(), 0);

    while (!Pending.empty())
    {
        const HC_FX_VALUE* Next = Pending.back();

        Pending.pop_back();
        Pending.insert(Pending.end(), Next->Args.begin(), Next->Args.end());
        if (Next->Kind != HcFxValueName && Next->Kind != HcFxValueIndex)
            continue;
        for (size_t Index = 0; Index < Inputs.size(); Index++)
        {
            const HC_TYPE* Type = Inputs[Index].Type;
            UINT Count = HcFx9Registers(Type);

            if (Inputs[Index].Name != Next->Name)
                continue;

            /* A constant element of an array needs the registers up to its end only */
            if (Next->Kind == HcFxValueIndex && Type->Shape == HcShapeArray && Next->Args[0]->Kind == HcFxValueNumber &&
                !HcIsFloatBase(Next->Args[0]->Base) && Next->Args[0]->Number.Uint < Type->Count)
            {
                Count = (Next->Args[0]->Number.Uint + 1) * HcFx9Registers(Type->Element);
            }
            Needed[Index] = std::max(Needed[Index], Count);
        }
    }

    for (size_t Index = 0; Index < Inputs.size(); Index++)
    {
        HC_FX9_USE Entry;

        if (Needed[Index] == 0)
            continue;
        Entry.Input = &Inputs[Index];
        Entry.Register = NextRegister;
        Entry.Registers = Needed[Index];
        NextRegister += Entry.Registers;
        Uses.push_back(Entry);
    }
}

/* Components of a parameter in register order, each row, column or element starting a register */
VOID
HcFx9Expression::Flatten(
    _In_ const HC_TYPE* Type,
    _In_ UINT Input,
    _In_ UINT Register,
    _Inout_ std::vector<HC_FX9_OPERAND>& Out)
{
    if (Type->Shape == HcShapeArray)
    {
        for (UINT Element = 0; Element < Type->Count; Element++)
            Flatten(Type->Element, Input, Register + Element * HcFx9Registers(Type->Element), Out);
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
                Out.push_back({ HC_FX9_FILE_CONSTANT, (Register + Line) * 4 + Component, 0.0, Input });
        }
        return;
    }

    for (UINT Component = 0; Component < HcComponentCount(Type); Component++)
        Out.push_back({ HC_FX9_FILE_CONSTANT, Register * 4 + Component, 0.0, Input });
}

BOOL
HcFx9Expression::Unsupported(
    _In_ const HC_FX_VALUE* Value)
{
    Diag.Error(&Value->Location, 0, "ID3DXEffectCompiler: Unsupported expression in state assignment");
    return FALSE;
}

/* Puts the literals of a value in the literal table, the first register of which stays zero */
VOID
HcFx9Expression::Place(
    _Inout_ HC_FX9_RESULT& Value)
{
    BOOL Single = Value.Parts.size() == 1;
    BOOL Any = FALSE;

    for (const HC_FX9_OPERAND& Part : Value.Parts)
        Any |= Part.File == HC_FX9_FILE_VALUE;
    if (!Any)
        return;
    if (Literals.empty())
        Literals.resize(4, 0.0);
    if (!Single && HcFx9AllLiteral(Value))
    {
        while (Literals.size() & 3)
            Literals.push_back(0.0);
    }

    for (HC_FX9_OPERAND& Part : Value.Parts)
    {
        if (Part.File != HC_FX9_FILE_VALUE)
            continue;

        Part.File = HC_FX9_FILE_LITERAL;
        Part.Offset = MAXUINT;
        if (Single)
        {
            for (size_t At = 4; At < Literals.size(); At++)
            {
                if (Literals[At] == Part.Literal)
                    Part.Offset = (UINT)At;
            }
        }
        if (Part.Offset == MAXUINT)
        {
            Part.Offset = (UINT)Literals.size();
            Literals.push_back(Part.Literal);
        }
    }
}

/*
 * Temporaries for a result: the lowest free component of the first register the instruction does not read,
 * or a whole free register for a vector.
 */
UINT
HcFx9Expression::Temporaries(
    _In_ UINT Count,
    _In_ const HC_FX9_RESULT* ReadA,
    _In_opt_ const HC_FX9_RESULT* ReadB)
{
    for (UINT Register = 0;; Register++)
    {
        BOOL Read = FALSE;
        UINT Free = 0;

        for (const HC_FX9_RESULT* Source : { ReadA, ReadB })
        {
            if (Source == nullptr)
                continue;
            for (const HC_FX9_OPERAND& Part : Source->Parts)
                Read |= Part.File == HC_FX9_FILE_TEMP && Part.Offset / 4 == Register;
        }
        if (Read)
            continue;

        if (Live.size() < (Register + 1) * 4)
            Live.resize((Register + 1) * 4, FALSE);
        while (Free < 4 && Live[Register * 4 + Free])
            Free++;
        if (Count > 1 ? Free != 0 || Live[Register * 4 + 1] || Live[Register * 4 + 2] || Live[Register * 4 + 3] : Free == 4)
            continue;

        for (UINT Slot = 0; Slot < Count; Slot++)
            Live[Register * 4 + Free + Slot] = TRUE;
        return Register * 4 + Free;
    }
}

/* Frees the temporaries of a value once an instruction read it */
VOID
HcFx9Expression::Release(
    _In_ const HC_FX9_RESULT& Value)
{
    for (const HC_FX9_OPERAND& Part : Value.Parts)
    {
        if (Part.File == HC_FX9_FILE_TEMP && Part.Offset < Live.size())
            Live[Part.Offset] = FALSE;
    }
}

VOID
HcFx9Expression::Instruction(
    _In_ UINT Op,
    _In_ UINT Count,
    _In_ const std::vector<const HC_FX9_OPERAND*>& Sources,
    _In_ UINT DestFile,
    _In_ UINT DestOffset)
{
    Code.push_back(Op | Count);
    Code.push_back((UINT)Sources.size());
    for (const HC_FX9_OPERAND* Source : Sources)
    {
        UINT Offset = Source->Offset;

        if (Source->Input != MAXUINT)
            Offset += Use(&Inputs[Source->Input])->Register * 4;
        Code.push_back(Source->Indexed ? 1 : 0);
        if (Source->Indexed)
        {
            Code.push_back(Source->IndexFile);
            Code.push_back(Source->IndexOffset +
                           (Source->IndexInput != MAXUINT ? Use(&Inputs[Source->IndexInput])->Register * 4 : 0));
        }
        Code.push_back(Source->File);
        Code.push_back(Offset);
    }
    Code.push_back(0);
    Code.push_back(DestFile);
    Code.push_back(DestOffset);
    Instructions++;
}

/* Whether the scalars sit one after another in one file, so one instruction reads them all */
static BOOL
HcFx9Contiguous(
    _In_ const std::vector<HC_FX9_OPERAND>& Parts)
{
    for (size_t Index = 1; Index < Parts.size(); Index++)
    {
        if (Parts[Index].File != Parts[0].File || Parts[Index].Input != Parts[0].Input ||
            Parts[Index].Offset != Parts[0].Offset + Index || Parts[Index].Indexed != Parts[0].Indexed ||
            Parts[Index].IndexOffset != Parts[0].IndexOffset || Parts[Index].IndexInput != Parts[0].IndexInput)
            return FALSE;
    }
    return TRUE;
}

VOID
HcFx9Expression::Unary(
    _In_ UINT Op,
    _In_ HC_FX9_RESULT& Source,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out,
    _In_ BOOL Keep)
{
    UINT Count = (UINT)Source.Parts.size();
    UINT File = Root ? HC_FX9_FILE_OUTPUT : HC_FX9_FILE_TEMP;
    UINT Dest = Root ? 0 : Temporaries(Count, &Source, nullptr);

    Place(Source);
    Out = HC_FX9_RESULT();
    Out.Base = Source.Base;
    if (HcFx9Contiguous(Source.Parts))
        Instruction(Op, Count, { &Source.Parts[0] }, File, Dest);
    else
    {
        for (UINT Index = 0; Index < Count; Index++)
            Instruction(Op, 1, { &Source.Parts[Index] }, File, Dest + Index);
    }
    if (!Keep)
        Release(Source);
    for (UINT Index = 0; Index < Count; Index++)
        Out.Parts.push_back({ File, Dest + Index, 0.0 });
}

/* Order of operands of commutative operations: temporaries, then constants by declaration, then literals */
static UINT
HcFx9Rank(
    _In_ const HC_FX9_OPERAND& Part)
{
    switch (Part.File)
    {
        case HC_FX9_FILE_TEMP:
            return 0;
        case HC_FX9_FILE_CONSTANT:
            return 1;
        default:
            return 2;
    }
}

VOID
HcFx9Expression::Binary(
    _In_ UINT Op,
    _In_ BOOL Commutative,
    _In_ HC_FX9_RESULT& Left,
    _In_ HC_FX9_RESULT& Right,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out)
{
    HC_FX9_RESULT* First = &Left;
    HC_FX9_RESULT* Second = &Right;
    UINT Count = (UINT)std::max(Left.Parts.size(), Right.Parts.size());
    UINT File = Root ? HC_FX9_FILE_OUTPUT : HC_FX9_FILE_TEMP;
    UINT Dest;

    Out = HC_FX9_RESULT();
    Out.Base = Left.Base == HcBaseFloat || Right.Base == HcBaseFloat ? HcBaseFloat : HcBaseInt;

    Place(Left);
    Place(Right);
    if (Commutative)
    {
        BOOL LeftScalar = Left.Parts.size() == 1;
        BOOL RightScalar = Right.Parts.size() == 1;
        const HC_FX9_OPERAND& A = Left.Parts[0];
        const HC_FX9_OPERAND& B = Right.Parts[0];

        if (RightScalar != LeftScalar)
        {
            if (RightScalar)
                std::swap(First, Second);
        }
        else if (HcFx9Rank(B) < HcFx9Rank(A) ||
                 (HcFx9Rank(B) == HcFx9Rank(A) && (B.Input < A.Input || (B.Input == A.Input && B.Offset < A.Offset))))
            std::swap(First, Second);
    }

    Dest = Root ? 0 : Temporaries(Count, &Left, &Right);
    if ((First->Parts.size() == 1 || HcFx9Contiguous(First->Parts)) &&
        (Second->Parts.size() == 1 || HcFx9Contiguous(Second->Parts)))
    {
        Instruction(Op | (First->Parts.size() == 1 ? HC_FX9_OP_SCALAR_FIRST : 0), Count,
                    { &First->Parts[0], &Second->Parts[0] }, File, Dest);
    }
    else
    {
        for (UINT Index = 0; Index < Count; Index++)
        {
            const HC_FX9_OPERAND* A = &First->Parts[First->Parts.size() == 1 ? 0 : Index];
            const HC_FX9_OPERAND* B = &Second->Parts[Second->Parts.size() == 1 ? 0 : Index];

            Instruction(Op | (First->Parts.size() == 1 ? HC_FX9_OP_SCALAR_FIRST : 0), 1, { A, B }, File, Dest + Index);
        }
    }
    Release(Left);
    Release(Right);
    for (UINT Index = 0; Index < Count; Index++)
        Out.Parts.push_back({ File, Dest + Index, 0.0 });
}

/* Scalars of one component of a vector by swizzle letter */
static INT
HcFx9SwizzleIndex(
    _In_ CHAR Letter)
{
    switch (Letter)
    {
        case 'x':
        case 'r':
            return 0;
        case 'y':
        case 'g':
            return 1;
        case 'z':
        case 'b':
            return 2;
        case 'w':
        case 'a':
            return 3;
        default:
            return -1;
    }
}

/* Constructors and intrinsics */
BOOL
HcFx9Expression::Call(
    _In_ const HC_FX_VALUE* Value,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out)
{
    static const struct
    {
        PCSTR Name;
        UINT Op;
    } Unaries[] = {
        { "sin", HC_FX9_OP_SIN }, { "cos", HC_FX9_OP_COS }, { "rsqrt", HC_FX9_OP_RSQ }, { "frac", HC_FX9_OP_FRC },
        { "exp2", HC_FX9_OP_EXP }, { "log2", HC_FX9_OP_LOG }, { "asin", HC_FX9_OP_ASIN }, { "acos", HC_FX9_OP_ACOS },
        { "atan", HC_FX9_OP_ATAN }, { "rcp", HC_FX9_OP_RCP },
    };
    static const struct
    {
        PCSTR Name;
        UINT Op;
        BOOL Commutative;
    } Binaries[] = {
        { "max", HC_FX9_OP_MAX, TRUE }, { "min", HC_FX9_OP_MIN, TRUE }, { "atan2", HC_FX9_OP_ATAN2, FALSE },
    };
    std::vector<HC_FX9_RESULT> Args(Value->Args.size());
    const std::string& Name = Value->Name;

    Out = HC_FX9_RESULT();
    for (size_t Index = 0; Index < Value->Args.size(); Index++)
    {
        if (!Evaluate(Value->Args[Index], FALSE, Args[Index]))
            return FALSE;
    }

    /* floatN, intN, boolN and half constructors gather their arguments */
    if (Name.compare(0, 5, "float") == 0 || Name.compare(0, 3, "int") == 0 || Name.compare(0, 4, "bool") == 0 ||
        Name.compare(0, 4, "half") == 0)
    {
        Out.Base = Name[0] == 'i' ? HcBaseInt : Name[0] == 'b' ? HcBaseBool : HcBaseFloat;
        for (HC_FX9_RESULT& Arg : Args)
            Out.Parts.insert(Out.Parts.end(), Arg.Parts.begin(), Arg.Parts.end());
        if (Root && !HcFx9AllLiteral(Out))
        {
            Emit(Out.Parts);
            Out.Leaf = TRUE;
        }
        return TRUE;
    }

    for (const auto& Entry : Unaries)
    {
        if (Name == Entry.Name && Args.size() == 1)
        {
            Unary(Entry.Op, Args[0], Root, Out);
            return TRUE;
        }
    }
    for (const auto& Entry : Binaries)
    {
        if (Name == Entry.Name && Args.size() == 2)
        {
            Binary(Entry.Op, Entry.Commutative, Args[0], Args[1], Root, Out);
            return TRUE;
        }
    }

    /* abs(x) is max(-x, x) */
    if (Name == "abs" && Args.size() == 1)
    {
        HC_FX9_RESULT Negated;

        Unary(HC_FX9_OP_NEG, Args[0], FALSE, Negated, TRUE);
        Binary(HC_FX9_OP_MAX, TRUE, Negated, Args[0], Root, Out);
        Out.Base = Args[0].Base;
        return TRUE;
    }

    if (Name == "dot" && Args.size() == 2 && Args[0].Parts.size() == Args[1].Parts.size())
    {
        UINT Dest = Root ? 0 : Temporaries(1, &Args[0], &Args[1]);

        Place(Args[0]);
        Place(Args[1]);
        if (!HcFx9Contiguous(Args[0].Parts) || !HcFx9Contiguous(Args[1].Parts))
            return Unsupported(Value);
        Instruction(HC_FX9_OP_DOT, (UINT)Args[0].Parts.size(), { &Args[0].Parts[0], &Args[1].Parts[0] },
                    Root ? HC_FX9_FILE_OUTPUT : HC_FX9_FILE_TEMP, Dest);
        Release(Args[0]);
        Release(Args[1]);
        Out.Base = HcBaseFloat;
        Out.Parts.push_back({ Root ? (UINT)HC_FX9_FILE_OUTPUT : (UINT)HC_FX9_FILE_TEMP, Dest, 0.0 });
        return TRUE;
    }

    return Unsupported(Value);
}

/*
 * A sum with several literals adds its other terms in order and the folded literals last. The literals it
 * folded keep a zeroed register of the literal table, and their sum starts the next one.
 */
BOOL
HcFx9Expression::Reassociate(
    _In_ const HC_FX_VALUE* Value,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out)
{
    std::vector<const HC_FX_VALUE*> Terms;
    std::vector<const HC_FX_VALUE*> Pending = { Value };
    std::vector<HC_FX9_RESULT> Values;
    HC_FX9_RESULT Sum;
    HC_FX9_RESULT Folded;
    UINT Literal = 0;
    double Total = 0.0;
    BOOL Float = FALSE;

    while (!Pending.empty())
    {
        const HC_FX_VALUE* Next = Pending.back();

        Pending.pop_back();
        if (Next->Kind == HcFxValueBinary && Next->Op == "+")
        {
            Pending.push_back(Next->Args[1]);
            Pending.push_back(Next->Args[0]);
            continue;
        }
        Terms.push_back(Next);
    }

    for (const HC_FX_VALUE* Term : Terms)
    {
        const HC_FX_VALUE* Inner = Term->Kind == HcFxValueUnary ? Term->Args[0] : Term;

        Literal += Inner->Kind == HcFxValueNumber;
    }
    if (Literal < 2 || Literal == Terms.size())
        return FALSE;
    Literal = 0;

    for (const HC_FX_VALUE* Term : Terms)
    {
        HC_FX9_RESULT Result;

        if (!Evaluate(Term, FALSE, Result))
            return FALSE;
        if (HcFx9AllLiteral(Result) && Result.Parts.size() == 1)
        {
            Literal++;
            Total += Result.Parts[0].Literal;
            Float |= Result.Base == HcBaseFloat;
            continue;
        }
        Values.push_back(Result);
    }
    Sum = Values[0];
    for (size_t Index = 1; Index < Values.size(); Index++)
    {
        HC_FX9_RESULT Next;

        Binary(HC_FX9_OP_ADD, TRUE, Sum, Values[Index], FALSE, Next);
        Sum = Next;
    }

    if (Literals.empty())
        Literals.resize(4, 0.0);
    Literals.resize(Literals.size() + Literal, 0.0);
    while (Literals.size() & 3)
        Literals.push_back(0.0);

    Folded.Base = Float ? HcBaseFloat : HcBaseInt;
    Folded.Parts.push_back({ HC_FX9_FILE_VALUE, 0, Total });
    Binary(HC_FX9_OP_ADD, TRUE, Sum, Folded, Root, Out);
    return TRUE;
}

/*
 * a - b and a / b: b is computed first and negated or inverted, then a, then the sum or product. Literal
 * right operands fold into the literal, 1 / b is the inverse alone and 2 / b the inverse added to itself.
 */
BOOL
HcFx9Expression::Inverse(
    _In_ const HC_FX_VALUE* Value,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out)
{
    BOOL Divide = Value->Op == "/";
    const HC_FX_VALUE* Numerator = Value->Args[0];
    HC_FX9_RESULT Left;
    HC_FX9_RESULT Right;
    HC_FX9_RESULT Converted;

    if (!Evaluate(Value->Args[1], FALSE, Right))
        return FALSE;

    if (HcFx9AllLiteral(Right))
    {
        if (!Evaluate(Numerator, FALSE, Left))
            return FALSE;
        for (HC_FX9_OPERAND& Part : Right.Parts)
        {
            if (Divide && Part.Literal == 0.0)
                return Unsupported(Value);
        }
        if (HcFx9AllLiteral(Left))
        {
            size_t Count = std::max(Left.Parts.size(), Right.Parts.size());

            Out.Base = Left.Base == HcBaseFloat || Right.Base == HcBaseFloat ? HcBaseFloat : HcBaseInt;
            for (size_t Index = 0; Index < Count; Index++)
            {
                double A = Left.Parts[Left.Parts.size() == 1 ? 0 : Index].Literal;
                double B = Right.Parts[Right.Parts.size() == 1 ? 0 : Index].Literal;
                double R = !Divide ? A - B : Out.Base == HcBaseFloat ? A / B : (double)((INT)A / (INT)B);

                Out.Parts.push_back({ HC_FX9_FILE_VALUE, 0, R });
            }
            return TRUE;
        }
        for (HC_FX9_OPERAND& Part : Right.Parts)
            Part.Literal = Divide ? 1.0 / Part.Literal : -Part.Literal;
        Binary(Divide ? HC_FX9_OP_MUL : HC_FX9_OP_ADD, TRUE, Left, Right, Root, Out);
        return TRUE;
    }

    if (Divide && Numerator->Kind == HcFxValueNumber &&
        (HcIsFloatBase(Numerator->Base) ? Numerator->Number.Float == 1.0f : Numerator->Number.Int == 1))
    {
        Unary(HC_FX9_OP_RCP, Right, Root, Out);
        return TRUE;
    }

    Unary(Divide ? HC_FX9_OP_RCP : HC_FX9_OP_NEG, Right, FALSE, Converted);
    if (!Evaluate(Numerator, FALSE, Left))
        return FALSE;
    if (Divide && Left.Parts.size() == 1 && Left.Parts[0].File == HC_FX9_FILE_VALUE && Left.Parts[0].Literal == 2.0)
        Binary(HC_FX9_OP_ADD, TRUE, Converted, Converted, Root, Out);
    else
        Binary(Divide ? HC_FX9_OP_MUL : HC_FX9_OP_ADD, TRUE, Converted, Left, Root, Out);
    return TRUE;
}

/* Evaluates a value; Root values write the output registers */
BOOL
HcFx9Expression::Evaluate(
    _In_ const HC_FX_VALUE* Value,
    _In_ BOOL Root,
    _Out_ HC_FX9_RESULT& Out)
{
    Out = HC_FX9_RESULT();

    switch (Value->Kind)
    {
        case HcFxValueNumber:
            Out.Base = Value->Base == HcBaseFloat ? HcBaseFloat : HcBaseInt;
            Out.Parts.push_back({ HC_FX9_FILE_VALUE, 0, Value->Base == HcBaseFloat ? (double)Value->Number.Float
                                                       : Value->Base == HcBaseUint ? (double)Value->Number.Uint
                                                                                   : (double)Value->Number.Int });
            return TRUE;

        /* A constant element of a numeric array */
        case HcFxValueIndex:
        {
            const HC_FX_VALUE* At = Value->Args[0];

            for (UINT Index = 0; Index < Inputs.size(); Index++)
            {
                const HC_TYPE* Type = Inputs[Index].Type;
                std::vector<UINT> Dest;
                UINT First;

                if (Inputs[Index].Name != Value->Name || Type->Shape != HcShapeArray)
                    continue;
                if (!Value->Swizzle.empty() || HcFxElementType(Type)->Shape < HcShapeScalar ||
                    HcFxElementType(Type)->Shape > HcShapeMatrix)
                {
                    break;
                }

                /* An index computed at run time reads elements of one register through the index scalar */
                if (At->Kind != HcFxValueNumber || HcIsFloatBase(At->Base))
                {
                    HC_FX9_RESULT Where;
                    UINT Skip = 0;
                    const HC_FX_VALUE* Base = At;

                    if (HcFx9Registers(Type->Element) != 1)
                        break;
                    if (At->Kind == HcFxValueBinary && At->Op == "+" && At->Args[1]->Kind == HcFxValueNumber &&
                        !HcIsFloatBase(At->Args[1]->Base))
                    {
                        Base = At->Args[0];
                        Skip = At->Args[1]->Number.Uint;
                    }
                    if (!Evaluate(Base, FALSE, Where) || Where.Parts.size() != 1 || Where.Parts[0].File == HC_FX9_FILE_VALUE)
                        break;
                    Flatten(Type->Element, Index, Skip, Out.Parts);
                    for (HC_FX9_OPERAND& Part : Out.Parts)
                    {
                        Part.Indexed = TRUE;
                        Part.IndexFile = Where.Parts[0].File;
                        Part.IndexOffset = Where.Parts[0].Offset;
                        Part.IndexInput = Where.Parts[0].Input;
                    }
                    Out.Base = HcIsFloatBase(HcFxElementType(Type)->Base) ? HcBaseFloat : HcBaseInt;
                    if (Root)
                    {
                        Emit(Out.Parts);
                        Out.Leaf = TRUE;
                    }
                    return TRUE;
                }
                if (At->Number.Uint >= Type->Count)
                    break;
                First = At->Number.Uint * HcFx9Registers(Type->Element);
                Flatten(Type->Element, Index, First, Out.Parts);
                Out.Base = HcFxElementType(Type)->Base == HcBaseBool ? HcBaseBool
                         : HcIsFloatBase(HcFxElementType(Type)->Base) ? HcBaseFloat : HcBaseInt;
                if (Root)
                {
                    for (const HC_FX9_OPERAND& Part : Out.Parts)
                        Dest.push_back(Part.Offset - First * 4);
                    Emit(Out.Parts, &Dest);
                    Out.Leaf = TRUE;
                }
                return TRUE;
            }
            return Unsupported(Value);
        }

        case HcFxValueName:
        {
            const HC_FX9_EXPR_INPUT* Found = nullptr;
            UINT Index = 0;
            const HC_TYPE* Leaf;
            std::vector<HC_FX9_OPERAND> All;

            for (UINT At = 0; At < Inputs.size(); At++)
            {
                if (Inputs[At].Name == Value->Name)
                {
                    Found = &Inputs[At];
                    Index = At;
                }
            }
            if (Found == nullptr)
                return Unsupported(Value);
            Leaf = HcFxElementType(Found->Type);
            if (Leaf->Shape < HcShapeScalar || Leaf->Shape > HcShapeMatrix)
                return Unsupported(Value);

            Flatten(Found->Type, Index, 0, All);
            Out.Base = Leaf->Base == HcBaseBool ? HcBaseBool : (Leaf->Base == HcBaseInt || Leaf->Base == HcBaseUint) ? HcBaseInt
                                                                                                                  : HcBaseFloat;
            if (Value->Swizzle.empty())
            {
                Out.Parts = All;
                if (Root)
                {
                    std::vector<UINT> Dest;

                    for (const HC_FX9_OPERAND& Part : All)
                        Dest.push_back(Part.Offset);
                    Emit(Out.Parts, &Dest);
                    Out.Leaf = TRUE;
                    return TRUE;
                }
            }
            else
            {
                if (Leaf != Found->Type || Leaf->Shape == HcShapeMatrix || Value->Swizzle.size() < 2 || Value->Swizzle.size() > 5)
                    return Unsupported(Value);
                for (size_t Letter = 1; Letter < Value->Swizzle.size(); Letter++)
                {
                    INT Component = HcFx9SwizzleIndex(Value->Swizzle[Letter]);

                    if (Component < 0 || (UINT)Component >= All.size())
                        return Unsupported(Value);
                    Out.Parts.push_back(All[Component]);
                }
            }
            if (Root)
            {
                Emit(Out.Parts);
                Out.Leaf = TRUE;
            }
            return TRUE;
        }

        case HcFxValueUnary:
        {
            HC_FX9_RESULT Inner;

            if (!Evaluate(Value->Args[0], FALSE, Inner))
                return FALSE;
            if (Value->Op == "+")
            {
                Out = Inner;
                if (Root && !HcFx9AllLiteral(Out))
                {
                    Emit(Out.Parts);
                    Out.Leaf = TRUE;
                }
                return TRUE;
            }
            if (Value->Op != "-")
                return Unsupported(Value);
            if (HcFx9AllLiteral(Inner))
            {
                Out = Inner;
                for (HC_FX9_OPERAND& Part : Out.Parts)
                    Part.Literal = -Part.Literal;
                return TRUE;
            }
            Unary(HC_FX9_OP_NEG, Inner, Root, Out);
            return TRUE;
        }

        case HcFxValueBinary:
        {
            HC_FX9_RESULT Left;
            HC_FX9_RESULT Right;
            const std::string& Op = Value->Op;

            if (Op == "+" && Reassociate(Value, Root, Out))
                return TRUE;
            if (Op == "-" || Op == "/")
                return Inverse(Value, Root, Out);
            if (!Evaluate(Value->Args[0], FALSE, Left) || !Evaluate(Value->Args[1], FALSE, Right))
                return FALSE;
            if (Left.Parts.size() != Right.Parts.size() && Left.Parts.size() != 1 && Right.Parts.size() != 1)
                return Unsupported(Value);

            /* Literal operands fold */
            if (HcFx9AllLiteral(Left) && HcFx9AllLiteral(Right))
            {
                size_t Count = std::max(Left.Parts.size(), Right.Parts.size());

                Out.Base = Left.Base == HcBaseFloat || Right.Base == HcBaseFloat ? HcBaseFloat : HcBaseInt;
                for (size_t Index = 0; Index < Count; Index++)
                {
                    double A = Left.Parts[Left.Parts.size() == 1 ? 0 : Index].Literal;
                    double B = Right.Parts[Right.Parts.size() == 1 ? 0 : Index].Literal;
                    double R;

                    if (Op == "+")
                        R = A + B;
                    else if (Op == "*")
                        R = A * B;
                    else
                        return Unsupported(Value);
                    Out.Parts.push_back({ HC_FX9_FILE_VALUE, 0, R });
                }
                return TRUE;
            }

            if (Op == "+")
                Binary(HC_FX9_OP_ADD, TRUE, Left, Right, Root, Out);
            else if (Op == "*")
            {
                /* Twice a value is the value added to itself */
                if (Left.Parts.size() == 1 && Left.Parts[0].File == HC_FX9_FILE_VALUE && Left.Parts[0].Literal == 2.0)
                    Binary(HC_FX9_OP_ADD, TRUE, Right, Right, Root, Out);
                else if (Right.Parts.size() == 1 && Right.Parts[0].File == HC_FX9_FILE_VALUE && Right.Parts[0].Literal == 2.0)
                    Binary(HC_FX9_OP_ADD, TRUE, Left, Left, Root, Out);
                else
                    Binary(HC_FX9_OP_MUL, TRUE, Left, Right, Root, Out);
            }
            else if (Op == "<" || Op == ">" || Op == "<=" || Op == ">=")
            {
                BOOL Swap = Op == ">" || Op == "<=";

                Binary(Op == "<" || Op == ">" ? HC_FX9_OP_LT : HC_FX9_OP_GE, FALSE, Swap ? Right : Left, Swap ? Left : Right,
                       Root, Out);
                Out.Base = HcBaseBool;
            }
            else
                return Unsupported(Value);
            return TRUE;
        }

        case HcFxValueConstruct:
            return Call(Value, Root, Out);

        default:
            return Unsupported(Value);
    }
}

/* Moves the result to the output registers: the scalars one register gives move together when they are in order */
VOID
HcFx9Expression::Emit(
    _In_ const std::vector<HC_FX9_OPERAND>& Result,
    _In_opt_ const std::vector<UINT>* Dest)
{
    HC_FX9_RESULT Holder;
    size_t At = 0;

    Holder.Parts = Result;
    Place(Holder);

    while (At < Holder.Parts.size())
    {
        const std::vector<HC_FX9_OPERAND>& Parts = Holder.Parts;
        size_t Length = 1;
        BOOL Ordered = TRUE;

        while (At + Length < Parts.size() && Parts[At + Length].File == Parts[At].File &&
               Parts[At + Length].Input == Parts[At].Input && Parts[At + Length].Offset / 4 == Parts[At].Offset / 4)
        {
            Ordered &= Parts[At + Length].Offset == Parts[At].Offset + Length;
            Length++;
        }

        for (size_t Index = 0; Index < (Ordered ? 1 : Length); Index++)
        {
            UINT Target = Dest != nullptr ? (*Dest)[At + Index] : (UINT)(At + Index);

            Instruction(HC_FX9_OP_MOV, Ordered ? (UINT)Length : 1, { &Parts[At + Index] }, HC_FX9_FILE_OUTPUT, Target);
        }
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
        /* Defaults cover the whole parameter even when the expression reads only its first registers */
        Out.resize(Out.size() + 16 * HcFx9Registers(Entry->Input->Type), 0);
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

    while (Literals.size() & 3)
        Literals.push_back(0.0);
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
    _Out_ UINT* Components,
    _Out_ HC_BASE* Base)
{
    HcFx9Expression Expression(Inputs, Diag);
    HC_FX9_RESULT Result;

    Blob.clear();
    *Components = 0;
    *Base = HcBaseFloat;
    Expression.Prepare(Value);
    if (!Expression.Evaluate(Value, TRUE, Result))
        return FALSE;

    /* A value made of literals alone still needs its moves */
    if (HcFx9AllLiteral(Result))
        Expression.Emit(Result.Parts);
    Expression.Build(TableFlags, Blob);
    *Components = (UINT)Result.Parts.size();
    *Base = Result.Base;
    return TRUE;
}
