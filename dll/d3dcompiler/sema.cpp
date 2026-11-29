/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL expression typing, conversions and constant folding
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "parse.hpp"

#include <cmath>

#define HC_COST_INVALID 0xFFFFFFFF

/* Ordering used when two scalar kinds meet in arithmetic */
static UINT
HcBaseRank(
    _In_ HC_BASE Base)
{
    switch (Base)
    {
        case HcBaseBool:
            return 1;
        case HcBaseMin12Int:
        case HcBaseMin16Int:
            return 2;
        case HcBaseInt:
            return 3;
        case HcBaseMin16Uint:
            return 4;
        case HcBaseUint:
            return 5;
        case HcBaseMin10Float:
            return 6;
        case HcBaseMin16Float:
            return 7;
        case HcBaseHalf:
            return 8;
        case HcBaseFloat:
            return 9;
        case HcBaseDouble:
            return 10;
        default:
            return 0;
    }
}

static BOOL
HcIsErrorType(
    _In_opt_ const HC_TYPE* Type)
{
    return Type == nullptr || Type->Shape == HcShapeVoid;
}

HC_EXPR*
HcParser::MakeError(
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr = Program.NewExpr(HcExprConstant, Location);

    Expr->Type = Program.VoidType();
    return Expr;
}

/* Errors after which the expression has no value at all, like the reference reports them */
static HC_EXPR*
HcMissing(
    _In_ HC_EXPR* Expr)
{
    Expr->Undeclared = TRUE;
    return Expr;
}

HC_EXPR*
HcParser::MakeConstant(
    _In_ const HC_TYPE* Type,
    _In_ const std::vector<HC_SCALAR>& Value,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr = Program.NewExpr(HcExprConstant, Location);

    Expr->Type = Type;
    Expr->Value = Value;
    return Expr;
}

HC_EXPR*
HcParser::MakeInt(
    _In_ INT Value,
    _In_ const HC_LOCATION& Location)
{
    std::vector<HC_SCALAR> Scalar(1);

    Scalar[0].Int = Value;
    return MakeConstant(Program.Scalar(HcBaseInt), Scalar, Location);
}

HC_EXPR*
HcParser::MakeVariable(
    _In_ HC_VARIABLE* Variable,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr = Program.NewExpr(HcExprVariable, Location);

    Expr->Type = Variable->Type;
    Expr->Variable = Variable;
    Expr->LValue = TRUE;
    return Expr;
}

/* Conversions */

UINT
HcParser::ConversionCost(
    _In_ const HC_TYPE* From,
    _In_ const HC_TYPE* To)
{
    UINT Cost = 0;

    if (HcSameType(From, To))
        return 0;

    if (HcIsNumeric(From) && HcIsNumeric(To))
    {
        UINT FromCount = HcComponentCount(From);
        UINT ToCount = HcComponentCount(To);

        if (From->Base != To->Base)
        {
            Cost += 1;
            if (HcIsFloatBase(From->Base) != HcIsFloatBase(To->Base))
                Cost += 1;
            if (HcBaseRank(From->Base) > HcBaseRank(To->Base))
                Cost += 1;
        }

        if (From->Shape == To->Shape && FromCount == ToCount)
            return Cost;
        if (FromCount == 1)
            return Cost + 4;
        if (From->Shape == HcShapeVector && To->Shape == HcShapeVector && From->Columns > To->Columns)
            return Cost + 8;
        if (From->Shape == HcShapeMatrix && To->Shape == HcShapeMatrix && From->Rows >= To->Rows &&
            From->Columns >= To->Columns)
        {
            return Cost + 8;
        }
        if (ToCount == 1)
            return Cost + 8;
        if (FromCount == ToCount)
            return Cost + 6;
        return HC_COST_INVALID;
    }

    if (From->Shape == HcShapeObject && To->Shape == HcShapeObject)
    {
        if (From->Object == To->Object)
            return 0;
        if (HcIsSamplerObject(From->Object) && HcIsSamplerObject(To->Object))
            return 1;
        return HC_COST_INVALID;
    }

    return HC_COST_INVALID;
}

BOOL
HcParser::CanConvert(
    _In_ const HC_TYPE* From,
    _In_ const HC_TYPE* To,
    _In_ BOOL Explicit)
{
    if (HcSameType(From, To))
        return TRUE;

    if (HcIsNumeric(From) && HcIsNumeric(To))
        return ConversionCost(From, To) != HC_COST_INVALID;

    if (Explicit)
    {
        UINT FromCount = HcComponentCount(From);
        UINT ToCount = HcComponentCount(To);
        BOOL FromPlain = HcIsNumeric(From) || From->Shape == HcShapeStruct || From->Shape == HcShapeArray;
        BOOL ToPlain = HcIsNumeric(To) || To->Shape == HcShapeStruct || To->Shape == HcShapeArray;

        if (FromPlain && ToPlain && (FromCount == 1 || FromCount >= ToCount))
            return TRUE;
    }
    else if (From->Shape == HcShapeArray && To->Shape == HcShapeArray)
    {
        return From->Count == To->Count && CanConvert(From->Element, To->Element, FALSE);
    }

    if (From->Shape == HcShapeObject && To->Shape == HcShapeObject)
        return ConversionCost(From, To) != HC_COST_INVALID;

    return FALSE;
}

static std::string
HcConstName(
    _In_ HC_EXPR* Value)
{
    std::string Name = HcTypeName(Value->Type);

    if (Value->Kind == HcExprConstant)
        return "const " + Name;
    return Name;
}

HC_EXPR*
HcParser::Convert(
    _In_ HC_EXPR* Value,
    _In_ const HC_TYPE* Type,
    _In_ HC_CONVERT How,
    _In_ const HC_LOCATION& Location,
    _In_opt_z_ PCSTR Context)
{
    HC_EXPR* Cast;
    BOOL Explicit = How == HcConvertExplicit;

    if (Value == nullptr || HcIsErrorType(Value->Type) || HcIsErrorType(Type))
        return Value;
    if (Value->Type == Type)
        return Value;

    if (HcSameType(Value->Type, Type))
    {
        if (Value->Type->Shape == HcShapeObject || Value->Type->Shape == HcShapeStruct)
            return Value;
    }

    if (!CanConvert(Value->Type, Type, Explicit))
    {
        Diag.Error(&Location, 3017, "cannot %sconvert from '%s' to '%s'", Explicit ? "" : "implicitly ",
                   HcConstName(Value).c_str(), HcTypeName(Type).c_str());
        return MakeError(Location);
    }

    if (!Explicit && HcIsNumeric(Value->Type) && HcIsNumeric(Type))
    {
        UINT FromCount = HcComponentCount(Value->Type);
        UINT ToCount = HcComponentCount(Type);

        if (Value->Type->Base == HcBaseDouble && Type->Base != HcBaseDouble && Type->Base != HcBaseBool)
        {
            if (Context != nullptr)
                Diag.Warning(&Location, 3205, "'%s': conversion from larger type to smaller, possible loss of data", Context);
            else
                Diag.Warning(&Location, 3205, "conversion from larger type to smaller, possible loss of data");
        }

        if (FromCount > 1 && ToCount < FromCount)
        {
            if (Value->Type->Shape == HcShapeMatrix && Type->Shape == HcShapeMatrix)
            {
                if (Context != nullptr)
                    Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Context);
                else
                    Diag.Warning(&Location, 3206, "implicit truncation of vector type");
            }
            else if (Context != nullptr)
            {
                Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Context);
            }
            else
            {
                Diag.Warning(&Location, 3206, "implicit truncation of vector type");
            }
        }
    }

    if (HcSameType(Value->Type, Type) && Value->Type->Shape != HcShapeMatrix)
        return Value;

    Cast = Program.NewExpr(HcExprCast, Value->Location);
    Cast->Type = Type;
    Cast->Args.push_back(Value);
    Cast->Inserted = TRUE;
    return Cast;
}

/* Collects the leaves of nested initializer lists */
static VOID
HcFlattenInitializer(
    _In_ HC_EXPR* List,
    _Inout_ std::vector<HC_EXPR*>& Leaves)
{
    for (HC_EXPR* Item : List->Args)
    {
        if (Item->Kind == HcExprInitList)
            HcFlattenInitializer(Item, Leaves);
        else
            Leaves.push_back(Item);
    }
}

HC_EXPR*
HcParser::ConvertInitializer(
    _In_ HC_EXPR* Value,
    _In_ const HC_TYPE* Type,
    _In_ const HC_LOCATION& Location)
{
    std::vector<HC_EXPR*> Leaves;
    HC_EXPR* Construct;
    UINT Total = 0;

    if (Value->Kind != HcExprInitList)
    {
        if (!HcIsNumeric(Type) && Value->Type != nullptr && HcIsNumeric(Value->Type) &&
            HcComponentCount(Value->Type) == 1 && Type->Shape != HcShapeObject)
        {
            /* A scalar fills a whole struct or array */
            return Convert(Value, Type, HcConvertExplicit, Location, nullptr);
        }
        return Convert(Value, Type, HcConvertImplicit, Location, nullptr);
    }

    HcFlattenInitializer(Value, Leaves);
    for (HC_EXPR* Leaf : Leaves)
    {
        if (HcIsErrorType(Leaf->Type))
            return Leaf;
        Total += HcComponentCount(Leaf->Type);
    }

    if (Total != HcComponentCount(Type))
    {
        Diag.Error(&Location, 3017, "cannot implicitly convert from 'const %s' to '%s'",
                   HcTypeName(Total == 1 ? Program.Scalar(HcBaseFloat) : Program.Vector(HcBaseFloat, Total > 4 ? 4 : Total)).c_str(),
                   HcTypeName(Type).c_str());
        return MakeError(Location);
    }

    Construct = Program.NewExpr(HcExprConstruct, Value->Location);
    Construct->Type = Type;
    Construct->Args = Leaves;
    return Construct;
}

HC_EXPR*
HcParser::ToCondition(
    _In_ HC_EXPR* Value)
{
    const HC_TYPE* Type;

    if (Value == nullptr || HcIsErrorType(Value->Type))
        return Value;

    if (!HcIsNumeric(Value->Type))
    {
        Diag.Error(&Value->Location, 3019, "if statement conditional expressions must evaluate to a scalar");
        return Value;
    }

    if (HcComponentCount(Value->Type) != 1)
    {
        Diag.Error(&Value->Location, 3019, "if statement conditional expressions must evaluate to a scalar");
        return Value;
    }

    Type = Program.Scalar(HcBaseBool);
    return Convert(Value, Type, HcConvertImplicit, Value->Location, nullptr);
}

/* Operators */

const HC_TYPE*
HcParser::ArithmeticType(
    _In_ const HC_TYPE* Left,
    _In_ const HC_TYPE* Right,
    _In_ const HC_LOCATION& Location,
    _In_opt_z_ PCSTR Context,
    _In_ BOOL Warn)
{
    HC_BASE Base = HcBaseRank(Left->Base) >= HcBaseRank(Right->Base) ? Left->Base : Right->Base;
    UINT LeftCount = HcComponentCount(Left);
    UINT RightCount = HcComponentCount(Right);

    if (!HcIsNumeric(Left) || !HcIsNumeric(Right))
        return nullptr;

    if (LeftCount == 1 && RightCount == 1)
        return Program.Scalar(Base);
    if (LeftCount == 1)
        return Program.WithBase(Right, Base);
    if (RightCount == 1)
        return Program.WithBase(Left, Base);

    if (Left->Shape == HcShapeVector && Right->Shape == HcShapeVector)
    {
        if (Left->Columns != Right->Columns && Warn)
        {
            if (Context != nullptr)
                Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Context);
            else
                Diag.Warning(&Location, 3206, "implicit truncation of vector type");
        }
        return Program.Vector(Base, std::min(Left->Columns, Right->Columns));
    }

    if (Left->Shape == HcShapeMatrix && Right->Shape == HcShapeMatrix)
    {
        if ((Left->Rows != Right->Rows || Left->Columns != Right->Columns) && Warn)
        {
            if (Context != nullptr)
                Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Context);
            else
                Diag.Warning(&Location, 3206, "implicit truncation of vector type");
        }
        return Program.Matrix(Base, std::min(Left->Rows, Right->Rows), std::min(Left->Columns, Right->Columns), Left->Modifiers);
    }

    /* A vector meets a matrix: only when one of them collapses to the other */
    if (LeftCount == RightCount)
        return Program.WithBase(Left->Shape == HcShapeMatrix ? Right : Left, Base);

    if (Left->Shape == HcShapeMatrix && (Left->Rows == 1 || Left->Columns == 1))
        return Program.Vector(Base, std::min(LeftCount, RightCount));
    if (Right->Shape == HcShapeMatrix && (Right->Rows == 1 || Right->Columns == 1))
        return Program.Vector(Base, std::min(LeftCount, RightCount));

    return nullptr;
}

static BOOL
HcIsComparison(
    _In_ HC_OP Op)
{
    return Op == HcOpLess || Op == HcOpGreater || Op == HcOpLessEqual || Op == HcOpGreaterEqual || Op == HcOpEqual ||
           Op == HcOpNotEqual;
}

static BOOL
HcIsBitwise(
    _In_ HC_OP Op)
{
    return Op == HcOpBitAnd || Op == HcOpBitOr || Op == HcOpBitXor || Op == HcOpShl || Op == HcOpShr;
}

/* Indexing something that cannot be indexed; d3dcompiler_39 and earlier say it shorter */
static VOID
HcIndexTypeError(
    _Inout_ HcDiagnostics& Diag,
    _In_ const HC_LOCATION& Location)
{
    if (HcVersion.Number <= 39)
        Diag.Error(&Location, 3021, "array expected");
    else
        Diag.Error(&Location, 3121, "array, matrix, vector, or indexable object type expected in index expression");
}

HC_EXPR*
HcParser::MakeBinary(
    _In_ HC_OP Op,
    _In_ HC_EXPR* Left,
    _In_ HC_EXPR* Right,
    _In_ const HC_LOCATION& Location)
{
    const HC_TYPE* Common;
    const HC_TYPE* Operand;
    HC_EXPR* Expr;

    if (HcIsErrorType(Left->Type) || HcIsErrorType(Right->Type))
        return MakeError(Location);

    Common = ArithmeticType(Left->Type, Right->Type, Location, nullptr, TRUE);
    if (Common == nullptr)
    {
        Diag.Error(&Location, 3020, "type mismatch");
        return MakeError(Location);
    }

    Operand = Common;
    if (Op == HcOpLogicalAnd || Op == HcOpLogicalOr)
    {
        Operand = Program.WithBase(Common, HcBaseBool);
        Common = Operand;
    }
    else if (HcIsComparison(Op))
    {
        Common = Program.WithBase(Common, HcBaseBool);
    }
    else if (HcIsBitwise(Op))
    {
        if (HcIsFloatBase(Common->Base))
        {
            Diag.Error(&Location, 3082, HcVersion.Number <= 36 ? "int, or unsigned int type required for bitwise operators" : "int or unsigned int type required");
            return HcMissing(MakeError(Location));
        }
        if (Common->Base == HcBaseBool)
        {
            Operand = Program.WithBase(Common, HcBaseInt);
            Common = Operand;
        }
        if (Op == HcOpShl || Op == HcOpShr)
        {
            /* Shifts keep the left operand's kind */
            HC_BASE LeftBase = Left->Type->Base == HcBaseBool ? HcBaseInt : Left->Type->Base;

            Operand = Program.WithBase(Common, LeftBase);
            Common = Operand;
        }
    }
    else if (Common->Base == HcBaseBool)
    {
        Operand = Program.WithBase(Common, HcBaseInt);
        Common = Operand;
    }

    if (Op == HcOpMod && Common->Base == HcBaseDouble)
    {
        Diag.Error(&Location, 3684, "modulo cannot be used with doubles, cast to float first");
        return MakeError(Location);
    }

    /* Shader models 1 to 3 divide integers as floats and say nothing */
    if ((Op == HcOpDiv || Op == HcOpMod) && HcIsSignedBase(Common->Base) && Program.Options.LegacyMajor == 0)
    {
        Diag.Warning(&Location, 3556, Op == HcOpDiv ? "integer divides may be much slower, try using uints if possible."
                                                    : "integer modulus may be much slower, try using uints if possible.");
    }

    Expr = Program.NewExpr(HcExprBinary, Location);
    Expr->Op = Op;
    Expr->Type = Common;
    Expr->Args.push_back(Convert(Left, Operand, HcConvertExplicit, Location, nullptr));
    Expr->Args.push_back(Convert(Right, Operand, HcConvertExplicit, Location, nullptr));
    return Expr;
}

BOOL
HcParser::CheckLValue(
    _In_ HC_EXPR* Target,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Root = Target;

    if (HcIsErrorType(Target->Type))
        return FALSE;

    if (!Target->LValue)
    {
        Diag.Error(&Location, 3025, "l-value specifies const object");
        return FALSE;
    }

    while (Root->Kind == HcExprMember || Root->Kind == HcExprSwizzle || Root->Kind == HcExprIndex)
        Root = Root->Args[0];

    if (Root->Kind == HcExprVariable)
    {
        HC_VARIABLE* Variable = Root->Variable;

        if (Variable->Kind == HcVarGlobal && !(Variable->Storage & (HC_STORE_STATIC | HC_STORE_GROUPSHARED | HC_STORE_CONST)) &&
            Variable->Type->Shape != HcShapeObject)
        {
            Diag.Error(&Location, 3025, "global variables are implicitly constant, enable compatibility mode to allow modification");
            return FALSE;
        }

        if ((Variable->Storage & HC_STORE_CONST) || (Variable->Storage & HC_STORE_UNIFORM))
        {
            Diag.Error(&Location, 3025, "l-value specifies const object");
            return FALSE;
        }
    }

    return TRUE;
}

HC_EXPR*
HcParser::MakeAssign(
    _In_ HC_OP Op,
    _In_ HC_EXPR* Target,
    _In_ HC_EXPR* Value,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr;

    if (HcIsErrorType(Target->Type) || HcIsErrorType(Value->Type))
        return MakeError(Location);

    if (!CheckLValue(Target, Location))
        return MakeError(Location);

    if (Op != HcOpNone)
    {
        Value = MakeBinary(Op, Target, Value, Location);
        if (HcIsErrorType(Value->Type))
            return Value;
    }

    Expr = Program.NewExpr(HcExprAssign, Location);
    Expr->Op = Op;
    Expr->Type = Target->Type;
    Expr->Args.push_back(Target);
    Expr->Args.push_back(Convert(Value, Target->Type, HcConvertImplicit, Location, nullptr));
    return Expr;
}

HC_EXPR*
HcParser::MakeUnary(
    _In_ HC_OP Op,
    _In_ HC_EXPR* Operand,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr;
    const HC_TYPE* Type = Operand->Type;

    if (HcIsErrorType(Type))
        return MakeError(Location);

    if (!HcIsNumeric(Type))
    {
        Diag.Error(&Location, 3022, "scalar, vector, or matrix expected");
        return MakeError(Location);
    }

    switch (Op)
    {
        case HcOpNot:
            Type = Program.WithBase(Type, HcBaseBool);
            Operand = Convert(Operand, Type, HcConvertExplicit, Location, nullptr);
            break;
        case HcOpBitNot:
            if (HcIsFloatBase(Type->Base))
            {
                Diag.Error(&Location, 3082, HcVersion.Number <= 36 ? "int, or unsigned int type required for bitwise operators" : "int or unsigned int type required");
                return HcMissing(MakeError(Location));
            }
            if (Type->Base == HcBaseBool)
            {
                Type = Program.WithBase(Type, HcBaseInt);
                Operand = Convert(Operand, Type, HcConvertExplicit, Location, nullptr);
            }
            break;
        case HcOpNegate:
        case HcOpPlus:
            if (Type->Base == HcBaseBool)
            {
                Type = Program.WithBase(Type, HcBaseInt);
                Operand = Convert(Operand, Type, HcConvertExplicit, Location, nullptr);
            }
            break;
        default:
            if (!CheckLValue(Operand, Location))
                return MakeError(Location);
            break;
    }

    if (Op == HcOpPlus)
        return Operand;

    Expr = Program.NewExpr(HcExprUnary, Location);
    Expr->Op = Op;
    Expr->Type = Type;
    Expr->Args.push_back(Operand);
    return Expr;
}

HC_EXPR*
HcParser::MakeConditional(
    _In_ HC_EXPR* Condition,
    _In_ HC_EXPR* Left,
    _In_ HC_EXPR* Right,
    _In_ const HC_LOCATION& Location)
{
    const HC_TYPE* Type;
    HC_EXPR* Expr;

    if (HcIsErrorType(Condition->Type) || HcIsErrorType(Left->Type) || HcIsErrorType(Right->Type))
        return MakeError(Location);

    if (HcIsNumeric(Left->Type) && HcIsNumeric(Right->Type))
    {
        Type = ArithmeticType(Left->Type, Right->Type, Location, nullptr, TRUE);
        if (Type != nullptr && HcComponentCount(Condition->Type) > 1)
            Type = ArithmeticType(Type, Program.WithBase(Condition->Type, Type->Base), Location, nullptr, TRUE);
    }
    else if (HcSameType(Left->Type, Right->Type))
    {
        Type = Left->Type;
    }
    else
    {
        Type = nullptr;
    }

    if (Type == nullptr || !HcIsNumeric(Condition->Type))
    {
        Diag.Error(&Location, 3020, "type mismatch");
        return MakeError(Location);
    }

    Expr = Program.NewExpr(HcExprConditional, Location);
    Expr->Type = Type;
    if (HcComponentCount(Condition->Type) == 1)
        Expr->Args.push_back(Convert(Condition, Program.Scalar(HcBaseBool), HcConvertExplicit, Location, nullptr));
    else
        Expr->Args.push_back(Convert(Condition, Program.WithBase(Type, HcBaseBool), HcConvertExplicit, Location, nullptr));
    Expr->Args.push_back(Convert(Left, Type, HcConvertImplicit, Location, nullptr));
    Expr->Args.push_back(Convert(Right, Type, HcConvertImplicit, Location, nullptr));
    return Expr;
}

HC_EXPR*
HcParser::MakeCast(
    _In_ const HC_TYPE* Type,
    _In_ HC_EXPR* Value,
    _In_ const HC_LOCATION& Location)
{
    if (HcIsErrorType(Value->Type))
        return Value;

    if (HcSameType(Value->Type, Type) && Type->Shape != HcShapeMatrix)
        return Value;

    if (!CanConvert(Value->Type, Type, TRUE))
    {
        Diag.Error(&Location, 3017, "cannot convert from '%s' to '%s'", HcConstName(Value).c_str(),
                   HcTypeName(Type).c_str());
        return HcMissing(MakeError(Location));
    }

    HC_EXPR* Cast = Program.NewExpr(HcExprCast, Location);

    Cast->Type = Type;
    Cast->Args.push_back(Value);
    return Cast;
}

HC_EXPR*
HcParser::MakeConstruct(
    _In_ const HC_TYPE* Type,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr;
    UINT Total = 0;

    for (HC_EXPR* Arg : Args)
    {
        if (HcIsErrorType(Arg->Type))
            return MakeError(Location);
        if (!HcIsNumeric(Arg->Type) && Arg->Type->Shape != HcShapeStruct && Arg->Type->Shape != HcShapeArray)
        {
            Diag.Error(&Arg->Location, 3017, "cannot convert from '%s' to '%s'", HcTypeName(Arg->Type).c_str(),
                       HcTypeName(Type).c_str());
            return MakeError(Location);
        }
        Total += HcComponentCount(Arg->Type);
    }

    if (!HcIsNumeric(Type))
    {
        Diag.Error(&Location, 3037, "constructors only defined for numeric base types");
        return MakeError(Location);
    }

    /* A single scalar fills every component */
    if (Args.size() == 1 && Total == 1)
        return MakeCast(Type, Args[0], Location);

    if (Total != HcComponentCount(Type))
    {
        if (Total < HcComponentCount(Type))
            Diag.Error(&Location, 3014, "incorrect number of arguments to numeric-type constructor");
        else
            Diag.Error(&Location, 3014, "incorrect number of arguments to numeric-type constructor");
        return MakeError(Location);
    }

    Expr = Program.NewExpr(HcExprConstruct, Location);
    Expr->Type = Type;
    for (HC_EXPR* Arg : Args)
    {
        if (HcIsNumeric(Arg->Type))
            Expr->Args.push_back(Convert(Arg, Program.WithBase(Arg->Type, Type->Base), HcConvertExplicit, Location, nullptr));
        else
            Expr->Args.push_back(Arg);
    }

    return Expr;
}

HC_EXPR*
HcParser::MakeComma(
    _In_ HC_EXPR* Left,
    _In_ HC_EXPR* Right,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr = Program.NewExpr(HcExprComma, Location);

    Expr->Type = Right->Type;
    Expr->Args.push_back(Left);
    Expr->Args.push_back(Right);
    return Expr;
}

static INT
HcSwizzleComponent(
    _In_ CHAR Letter,
    _Out_ BOOL* Color)
{
    *Color = FALSE;
    switch (Letter)
    {
        case 'x':
            return 0;
        case 'y':
            return 1;
        case 'z':
            return 2;
        case 'w':
            return 3;
        case 'r':
            *Color = TRUE;
            return 0;
        case 'g':
            *Color = TRUE;
            return 1;
        case 'b':
            *Color = TRUE;
            return 2;
        case 'a':
            *Color = TRUE;
            return 3;
        default:
            return -1;
    }
}

HC_EXPR*
HcParser::MakeMember(
    _In_ HC_EXPR* Base,
    _In_ const std::string& Name,
    _In_ const HC_LOCATION& Location)
{
    const HC_TYPE* Type = Base->Type;
    HC_EXPR* Expr;

    if (HcIsErrorType(Type))
        return MakeError(Location);

    if (Type->Shape == HcShapeStruct)
    {
        for (UINT Index = 0; Index < Type->Struct->Fields.size(); Index++)
        {
            if (Type->Struct->Fields[Index].Name == Name)
            {
                Expr = Program.NewExpr(HcExprMember, Location);
                Expr->Type = Type->Struct->Fields[Index].Type;
                Expr->Member = Index;
                Expr->LValue = Base->LValue;
                Expr->Args.push_back(Base);
                return Expr;
            }
        }

        Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
        return HcMissing(MakeError(Location));
    }

    if (Type->Shape == HcShapeScalar || Type->Shape == HcShapeVector)
    {
        UINT Columns = Type->Shape == HcShapeScalar ? 1 : Type->Columns;
        BOOL Repeats = FALSE;
        BOOL Color = FALSE;

        Expr = Program.NewExpr(HcExprSwizzle, Location);
        if (Name.empty() || Name.size() > 4)
        {
            Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
            return HcMissing(MakeError(Location));
        }

        for (size_t Index = 0; Index < Name.size(); Index++)
        {
            BOOL ThisColor;
            INT Component = HcSwizzleComponent(Name[Index], &ThisColor);

            if (Component < 0 || (UINT)Component >= Columns || (Index > 0 && ThisColor != Color))
            {
                Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
                return HcMissing(MakeError(Location));
            }

            Color = ThisColor;
            for (size_t Seen = 0; Seen < Index; Seen++)
            {
                if (Expr->Components[Seen] == (UINT)Component)
                    Repeats = TRUE;
            }
            Expr->Components[Index] = (UINT)Component;
        }

        Expr->ComponentCount = (UINT)Name.size();
        Expr->Type = Name.size() == 1 ? Program.Scalar(Type->Base) : Program.Vector(Type->Base, (UINT)Name.size());
        Expr->LValue = Base->LValue && !Repeats;
        Expr->Args.push_back(Base);
        return Expr;
    }

    if (Type->Shape == HcShapeMatrix)
    {
        size_t Position = 0;
        BOOL Repeats = FALSE;

        Expr = Program.NewExpr(HcExprSwizzle, Location);
        while (Position < Name.size())
        {
            UINT Row;
            UINT Column;

            if (Name[Position] != '_' || Expr->ComponentCount >= 4)
                break;
            Position++;
            if (Position < Name.size() && Name[Position] == 'm')
            {
                if (Position + 2 >= Name.size() + 0 && Position + 2 > Name.size())
                    break;
                Row = Name[Position + 1] - '0';
                Column = Name[Position + 2] - '0';
                Position += 3;
            }
            else
            {
                if (Position + 1 >= Name.size())
                    break;
                Row = Name[Position] - '1';
                Column = Name[Position + 1] - '1';
                Position += 2;
            }

            if (Row >= Type->Rows || Column >= Type->Columns)
            {
                Position = (size_t)-1;
                break;
            }

            for (UINT Seen = 0; Seen < Expr->ComponentCount; Seen++)
            {
                if (Expr->Components[Seen] == Row * Type->Columns + Column)
                    Repeats = TRUE;
            }
            Expr->Components[Expr->ComponentCount++] = Row * Type->Columns + Column;
        }

        if (Position != Name.size() || Expr->ComponentCount == 0)
        {
            Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
            return HcMissing(MakeError(Location));
        }

        Expr->Type = Expr->ComponentCount == 1 ? Program.Scalar(Type->Base)
                                               : Program.Vector(Type->Base, Expr->ComponentCount);
        Expr->LValue = Base->LValue && !Repeats;
        Expr->Args.push_back(Base);
        return Expr;
    }

    Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
    return MakeError(Location);
}

HC_EXPR*
HcParser::MakeIndex(
    _In_ HC_EXPR* Base,
    _In_ HC_EXPR* Index,
    _In_ const HC_LOCATION& Location)
{
    const HC_TYPE* Type = Base->Type;
    HC_EXPR* Expr;

    if (HcIsErrorType(Type) || HcIsErrorType(Index->Type))
        return MakeError(Location);

    if (Type->Shape == HcShapeObject)
    {
        HC_OBJECT Object = Type->Object;
        UINT Coordinates = HcObjectCoordinates(Object);
        const HC_TYPE* Element = Type->Inner;

        if (Object == HcObjectStructuredBuffer || Object == HcObjectRWStructuredBuffer || Object == HcObjectBuffer ||
            Object == HcObjectRWBuffer)
        {
            Coordinates = 1;
        }
        else if (!HcIsTextureObject(Object) && !(Object >= HcObjectRWTexture1D && Object <= HcObjectRWTexture3D) &&
                 Object != HcObjectInputPatch && Object != HcObjectOutputPatch)
        {
            HcIndexTypeError(Diag, Location);
            return MakeError(Location);
        }

        if (Object == HcObjectInputPatch || Object == HcObjectOutputPatch)
            Coordinates = 1;

        Expr = Program.NewExpr(HcExprMethod, Location);
        Expr->Intrinsic = HcMethodIndex;
        Expr->Type = Element;
        Expr->LValue = HcIsWritableObject(Object);
        Expr->Args.push_back(Base);
        Expr->Args.push_back(Convert(Index, Coordinates == 1 ? Program.Scalar(HcBaseUint) : Program.Vector(HcBaseUint, Coordinates),
                                     HcConvertImplicit, Location, nullptr));
        return Expr;
    }

    if (!HcIsNumeric(Index->Type) || HcComponentCount(Index->Type) != 1)
    {
        Diag.Error(&Index->Location, 3120, "invalid type for index - index must be a scalar");
        return MakeError(Location);
    }

    Expr = Program.NewExpr(HcExprIndex, Location);
    switch (Type->Shape)
    {
        case HcShapeArray:
            Expr->Type = Type->Element;
            break;
        case HcShapeVector:
            Expr->Type = Program.Scalar(Type->Base);
            break;
        case HcShapeMatrix:
            Expr->Type = Program.Vector(Type->Base, Type->Columns);
            break;
        default:
            HcIndexTypeError(Diag, Location);
            return MakeError(Location);
    }

    {
        INT Constant;

        if (EvaluateInt(Index, &Constant))
        {
            UINT Limit = Type->Shape == HcShapeArray ? Type->Count : Type->Shape == HcShapeVector ? Type->Columns : Type->Rows;
            const HC_TYPE* Leaf = Type;

            while (Leaf->Shape == HcShapeArray)
                Leaf = Leaf->Element;

            /* Shader model 5.1 takes resource array indices past the end as they are */
            if (Leaf->Shape == HcShapeObject && Program.Options.Major == 5 && Program.Options.Minor >= 1 && Constant >= 0)
                Limit = UINT_MAX;
            if (Type->Shape == HcShapeArray && Type->Count == 0 && Constant >= 0)
                Limit = UINT_MAX;

            if (Constant < 0 || (UINT)Constant >= Limit)
            {
                Diag.Error(&Location, 3504, "array index out of bounds");
                return MakeError(Location);
            }
        }
    }

    Expr->LValue = Base->LValue;
    Expr->Args.push_back(Base);
    Expr->Args.push_back(Convert(Index, Program.Scalar(HcIsSignedBase(Index->Type->Base) ? HcBaseInt : HcBaseUint),
                                 HcConvertExplicit, Location, nullptr));
    return Expr;
}

HC_EXPR*
HcParser::MakeCall(
    _In_ const std::string& Name,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ const HC_LOCATION& Location,
    _In_ const HC_LOCATION& NameLocation)
{
    HC_SYMBOL* Symbol = Lookup(Name);
    HC_EXPR* Expr;
    BOOL Found;

    UNREFERENCED_PARAMETER(NameLocation);

    for (HC_EXPR* Arg : Args)
    {
        if (HcIsErrorType(Arg->Type) && Arg->Kind == HcExprConstant && Arg->Value.empty())
            return MakeError(Location);
    }

    if (Symbol == nullptr || Symbol->Functions.empty())
    {
        Expr = MakeIntrinsic(Name, Args, Location, &Found);
        if (Found)
            return Expr;

        if (Undeclared++ == 0)
            Diag.Error(&Location, 3004, "undeclared identifier '%s'", Name.c_str());
        return MakeError(Location);
    }

    return ResolveCall(Symbol->Functions, Name, Args, Location, nullptr);
}

/* Methods of a class or interface by name, base classes included; returns the first or NULL */
HC_FUNCTION*
HcParser::FindMethods(
    _In_ HC_STRUCT* Struct,
    _In_ const std::string& Name,
    _Out_ std::vector<HC_FUNCTION*>& Found)
{
    Found.clear();
    for (HC_FUNCTION* Method : Struct->Methods)
    {
        if (Method->Name == Name)
            Found.push_back(Method);
    }
    for (HC_STRUCT* Base : Struct->Bases)
    {
        std::vector<HC_FUNCTION*> Inherited;

        if (Found.empty() && FindMethods(Base, Name, Inherited) != nullptr)
            Found = Inherited;
    }
    return Found.empty() ? nullptr : Found[0];
}

BOOL
HcParser::HasField(
    _In_ HC_STRUCT* Struct,
    _In_ const std::string& Name)
{
    for (const HC_FIELD& Field : Struct->Fields)
    {
        if (Field.Name == Name)
            return TRUE;
    }
    return FALSE;
}

/* Picks the overload that fits the arguments best and builds the call; Object makes it a method call */
HC_EXPR*
HcParser::ResolveCall(
    _In_ const std::vector<HC_FUNCTION*>& Candidates,
    _In_ const std::string& Name,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ const HC_LOCATION& Location,
    _In_opt_ HC_EXPR* Object)
{
    HC_FUNCTION* Best = nullptr;
    UINT BestCost = HC_COST_INVALID;
    BOOL Ambiguous = FALSE;
    HC_EXPR* Expr;

    for (HC_FUNCTION* Candidate : Candidates)
    {
        UINT Cost = 0;
        UINT Required = 0;

        for (HC_VARIABLE* Parameter : Candidate->Parameters)
        {
            if (Parameter->Init == nullptr)
                Required++;
        }

        if (Args.size() < Required || Args.size() > Candidate->Parameters.size())
            continue;

        for (size_t Index = 0; Index < Args.size() && Cost != HC_COST_INVALID; Index++)
        {
            HC_VARIABLE* Parameter = Candidate->Parameters[Index];
            UINT ArgCost;

            if (Parameter->Storage & HC_STORE_OUT)
                ArgCost = ConversionCost(Parameter->Type, Args[Index]->Type);
            else
                ArgCost = ConversionCost(Args[Index]->Type, Parameter->Type);

            if (ArgCost == HC_COST_INVALID)
                Cost = HC_COST_INVALID;
            else
                Cost += ArgCost;
        }

        if (Cost == HC_COST_INVALID)
            continue;

        if (Cost < BestCost)
        {
            Best = Candidate;
            BestCost = Cost;
            Ambiguous = FALSE;
        }
        else if (Cost == BestCost)
        {
            Ambiguous = TRUE;
        }
    }

    if (Best == nullptr)
    {
        Diag.Error(&Location, 3013, "'%s': no matching %u parameter function", Name.c_str(), (UINT)Args.size());
        return MakeError(Location);
    }

    if (Ambiguous)
    {
        Diag.Error(&Location, 3067, "'%s': ambiguous function call", Name.c_str());
        return MakeError(Location);
    }

    Expr = Program.NewExpr(HcExprCall, Location);
    Expr->Function = Best;
    Expr->Type = Best->ReturnType;
    if (Object != nullptr)
    {
        Expr->ThisCall = TRUE;
        Expr->Args.push_back(Object);
    }
    for (size_t Index = 0; Index < Best->Parameters.size(); Index++)
    {
        HC_VARIABLE* Parameter = Best->Parameters[Index];
        HC_EXPR* Arg = Index < Args.size() ? Args[Index] : Parameter->Init;

        if (Parameter->Storage & HC_STORE_OUT)
        {
            if (!Arg->LValue || !CheckLValue(Arg, Arg->Location))
            {
                if (!Arg->LValue)
                    Diag.Error(&Arg->Location, 3025, "out parameters require l-value arguments");
                return MakeError(Location);
            }
            if (!(Parameter->Storage & HC_STORE_IN) || HcSameType(Arg->Type, Parameter->Type))
            {
                Expr->Args.push_back(Arg);
                continue;
            }
            /* inout arguments convert on the way in and on the way out */
            Convert(Arg, Parameter->Type, HcConvertArgument, Arg->Location, nullptr);
            Expr->Args.push_back(Arg);
            continue;
        }

        Expr->Args.push_back(Convert(Arg, Parameter->Type, HcConvertArgument, Arg->Location, nullptr));
    }

    return Expr;
}

/* Constant folding for array sizes, case labels and initializers */

/* A folded scalar of any kind as a double */
static double
HcScalarDouble(
    _In_ HC_SCALAR Value,
    _In_ HC_BASE Base)
{
    if (Base == HcBaseDouble)
        return Value.Double;
    if (HcIsFloatBase(Base))
        return Value.Float;
    if (HcIsSignedBase(Base))
        return Value.Int;
    if (Base == HcBaseBool)
        return Value.Uint != 0 ? 1.0 : 0.0;
    return Value.Uint;
}

static HC_SCALAR
HcConvertScalar(
    _In_ HC_SCALAR Value,
    _In_ HC_BASE From,
    _In_ HC_BASE To)
{
    HC_SCALAR Result;
    BOOL FromFloat = HcIsFloatBase(From);
    BOOL ToFloat = HcIsFloatBase(To);

    Result.Double = 0;
    if (From == HcBaseDouble || To == HcBaseDouble)
    {
        double Whole = HcScalarDouble(Value, From);

        if (To == HcBaseDouble)
            Result.Double = Whole;
        else if (To == HcBaseBool)
            Result.Uint = Whole != 0.0 ? 1 : 0;
        else if (ToFloat)
            Result.Float = (float)Whole;
        else if (HcIsSignedBase(To))
            Result.Int = (INT)Whole;
        else
            Result.Uint = Whole <= 0.0 ? 0 : (UINT)Whole;
        return Result;
    }

    if (To == HcBaseBool)
    {
        if (FromFloat)
            Result.Uint = Value.Float != 0.0f ? 1 : 0;
        else
            Result.Uint = Value.Uint != 0 ? 1 : 0;
        return Result;
    }

    if (ToFloat)
    {
        if (FromFloat)
            Result.Float = Value.Float;
        else if (HcIsSignedBase(From))
            Result.Float = (float)Value.Int;
        else
            Result.Float = (float)Value.Uint;
        return Result;
    }

    if (FromFloat)
    {
        if (HcIsSignedBase(To))
            Result.Int = (INT)Value.Float;
        else
            Result.Uint = Value.Float <= 0.0f ? 0 : (UINT)Value.Float;
        return Result;
    }

    Result.Uint = Value.Uint;
    return Result;
}

/* Folds a binary operator on two doubles */
static BOOL
HcFoldDouble(
    _In_ HC_OP Op,
    _In_ double Left,
    _In_ double Right,
    _Out_ HC_SCALAR* Result)
{
    Result->Double = 0;
    switch (Op)
    {
        case HcOpAdd:
            Result->Double = Left + Right;
            return TRUE;
        case HcOpSub:
            Result->Double = Left - Right;
            return TRUE;
        case HcOpMul:
            Result->Double = Left * Right;
            return TRUE;
        case HcOpDiv:
            Result->Double = Left / Right;
            return TRUE;
        case HcOpLess:
            Result->Uint = Left < Right;
            return TRUE;
        case HcOpGreater:
            Result->Uint = Left > Right;
            return TRUE;
        case HcOpLessEqual:
            Result->Uint = Left <= Right;
            return TRUE;
        case HcOpGreaterEqual:
            Result->Uint = Left >= Right;
            return TRUE;
        case HcOpEqual:
            Result->Uint = Left == Right;
            return TRUE;
        case HcOpNotEqual:
            Result->Uint = Left != Right;
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
HcFoldBinary(
    _In_ HC_OP Op,
    _In_ HC_BASE Base,
    _In_ HC_SCALAR Left,
    _In_ HC_SCALAR Right,
    _Out_ HC_SCALAR* Result)
{
    BOOL Float = HcIsFloatBase(Base);
    BOOL Signed = HcIsSignedBase(Base) || Base == HcBaseBool;

    if (Base == HcBaseDouble)
        return HcFoldDouble(Op, Left.Double, Right.Double, Result);

    Result->Uint = 0;
    switch (Op)
    {
        case HcOpAdd:
            if (Float)
                Result->Float = Left.Float + Right.Float;
            else
                Result->Uint = Left.Uint + Right.Uint;
            return TRUE;
        case HcOpSub:
            if (Float)
                Result->Float = Left.Float - Right.Float;
            else
                Result->Uint = Left.Uint - Right.Uint;
            return TRUE;
        case HcOpMul:
            if (Float)
                Result->Float = Left.Float * Right.Float;
            else
                Result->Uint = Left.Uint * Right.Uint;
            return TRUE;
        case HcOpDiv:
            if (Float)
            {
                Result->Float = Left.Float / Right.Float;
                return TRUE;
            }
            if (Right.Uint == 0)
                return FALSE;
            if (Signed)
                Result->Int = Left.Int / Right.Int;
            else
                Result->Uint = Left.Uint / Right.Uint;
            return TRUE;
        case HcOpMod:
            if (Float)
            {
                Result->Float = fmodf(Left.Float, Right.Float);
                return TRUE;
            }
            if (Right.Uint == 0)
                return FALSE;
            if (Signed)
                Result->Int = Left.Int % Right.Int;
            else
                Result->Uint = Left.Uint % Right.Uint;
            return TRUE;
        case HcOpShl:
            Result->Uint = Left.Uint << (Right.Uint & 31);
            return TRUE;
        case HcOpShr:
            if (Signed)
                Result->Int = Left.Int >> (Right.Uint & 31);
            else
                Result->Uint = Left.Uint >> (Right.Uint & 31);
            return TRUE;
        case HcOpBitAnd:
            Result->Uint = Left.Uint & Right.Uint;
            return TRUE;
        case HcOpBitOr:
            Result->Uint = Left.Uint | Right.Uint;
            return TRUE;
        case HcOpBitXor:
            Result->Uint = Left.Uint ^ Right.Uint;
            return TRUE;
        case HcOpLogicalAnd:
            Result->Uint = (Left.Uint != 0 && Right.Uint != 0) ? 1 : 0;
            return TRUE;
        case HcOpLogicalOr:
            Result->Uint = (Left.Uint != 0 || Right.Uint != 0) ? 1 : 0;
            return TRUE;
        case HcOpLess:
            Result->Uint = Float ? Left.Float < Right.Float : Signed ? Left.Int < Right.Int : Left.Uint < Right.Uint;
            return TRUE;
        case HcOpGreater:
            Result->Uint = Float ? Left.Float > Right.Float : Signed ? Left.Int > Right.Int : Left.Uint > Right.Uint;
            return TRUE;
        case HcOpLessEqual:
            Result->Uint = Float ? Left.Float <= Right.Float : Signed ? Left.Int <= Right.Int : Left.Uint <= Right.Uint;
            return TRUE;
        case HcOpGreaterEqual:
            Result->Uint = Float ? Left.Float >= Right.Float : Signed ? Left.Int >= Right.Int : Left.Uint >= Right.Uint;
            return TRUE;
        case HcOpEqual:
            Result->Uint = Float ? Left.Float == Right.Float : Left.Uint == Right.Uint;
            return TRUE;
        case HcOpNotEqual:
            Result->Uint = Float ? Left.Float != Right.Float : Left.Uint != Right.Uint;
            return TRUE;
        default:
            return FALSE;
    }
}

BOOL
HcParser::Evaluate(
    _In_ HC_EXPR* Expr,
    _Out_ std::vector<HC_SCALAR>& Value)
{
    std::vector<HC_SCALAR> Left;
    std::vector<HC_SCALAR> Right;
    std::vector<HC_SCALAR> Third;
    UINT Count;

    Value.clear();
    if (Expr == nullptr || HcIsErrorType(Expr->Type))
        return FALSE;

    Count = HcComponentCount(Expr->Type);
    switch (Expr->Kind)
    {
        case HcExprConstant:
            Value = Expr->Value;
            return !Value.empty();

        case HcExprVariable:
            if (!Expr->Variable->HasConstant)
                return FALSE;
            Value = Expr->Variable->Constant;
            return TRUE;

        case HcExprCast:
        {
            const HC_TYPE* From = Expr->Args[0]->Type;
            UINT FromCount;

            if (!Evaluate(Expr->Args[0], Left))
                return FALSE;
            FromCount = (UINT)Left.size();
            for (UINT Index = 0; Index < Count; Index++)
            {
                UINT Source = FromCount == 1 ? 0 : Index;

                if (From->Shape == HcShapeMatrix && Expr->Type->Shape == HcShapeMatrix && FromCount != 1)
                    Source = (Index / Expr->Type->Columns) * From->Columns + (Index % Expr->Type->Columns);

                if (Source >= FromCount)
                    return FALSE;
                Value.push_back(HcConvertScalar(Left[Source], HcComponentBase(From, Source),
                                                HcComponentBase(Expr->Type, Index)));
            }
            return TRUE;
        }

        case HcExprConstruct:
            for (HC_EXPR* Arg : Expr->Args)
            {
                UINT Start = (UINT)Value.size();

                if (!Evaluate(Arg, Left))
                    return FALSE;
                for (UINT Index = 0; Index < Left.size(); Index++)
                {
                    Value.push_back(HcConvertScalar(Left[Index], HcComponentBase(Arg->Type, Index),
                                                    HcComponentBase(Expr->Type, Start + Index)));
                }
            }
            return Value.size() == Count;

        case HcExprSwizzle:
            if (!Evaluate(Expr->Args[0], Left))
                return FALSE;
            for (UINT Index = 0; Index < Expr->ComponentCount; Index++)
            {
                if (Expr->Components[Index] >= Left.size())
                    return FALSE;
                Value.push_back(Left[Expr->Components[Index]]);
            }
            return TRUE;

        case HcExprIndex:
        {
            INT Position;
            UINT Each;

            if (!Evaluate(Expr->Args[0], Left) || !EvaluateInt(Expr->Args[1], &Position))
                return FALSE;
            Each = Count;
            if (Position < 0 || (Position + 1) * Each > Left.size())
                return FALSE;
            Value.assign(Left.begin() + Position * Each, Left.begin() + (Position + 1) * Each);
            return TRUE;
        }

        case HcExprMember:
        {
            const HC_STRUCT* Struct = Expr->Args[0]->Type->Struct;
            UINT Start = 0;

            if (!Evaluate(Expr->Args[0], Left))
                return FALSE;
            for (UINT Index = 0; Index < Expr->Member; Index++)
                Start += HcComponentCount(Struct->Fields[Index].Type);
            Value.assign(Left.begin() + Start, Left.begin() + Start + Count);
            return TRUE;
        }

        case HcExprUnary:
            if (!Evaluate(Expr->Args[0], Left))
                return FALSE;
            for (UINT Index = 0; Index < Left.size(); Index++)
            {
                HC_SCALAR Result;

                switch (Expr->Op)
                {
                    case HcOpNegate:
                        if (Expr->Type->Base == HcBaseDouble)
                            Result.Double = -Left[Index].Double;
                        else if (HcIsFloatBase(Expr->Type->Base))
                            Result.Float = -Left[Index].Float;
                        else
                            Result.Int = -Left[Index].Int;
                        break;
                    case HcOpNot:
                        Result.Uint = Left[Index].Uint == 0 ? 1 : 0;
                        break;
                    case HcOpBitNot:
                        Result.Uint = ~Left[Index].Uint;
                        break;
                    default:
                        return FALSE;
                }
                Value.push_back(Result);
            }
            return TRUE;

        case HcExprBinary:
        {
            HC_BASE Base = Expr->Args[0]->Type->Base;

            if (!Evaluate(Expr->Args[0], Left) || !Evaluate(Expr->Args[1], Right))
                return FALSE;
            for (UINT Index = 0; Index < Count; Index++)
            {
                HC_SCALAR Result;
                HC_SCALAR A = Left[Left.size() == 1 ? 0 : Index];
                HC_SCALAR B = Right[Right.size() == 1 ? 0 : Index];

                if (!HcFoldBinary(Expr->Op, Base, A, B, &Result))
                    return FALSE;
                Value.push_back(Result);
            }
            return TRUE;
        }

        case HcExprConditional:
            if (!Evaluate(Expr->Args[0], Left) || !Evaluate(Expr->Args[1], Right) || !Evaluate(Expr->Args[2], Third))
                return FALSE;
            for (UINT Index = 0; Index < Count; Index++)
            {
                BOOL Pick = Left[Left.size() == 1 ? 0 : Index].Uint != 0;

                Value.push_back(Pick ? Right[Index] : Third[Index]);
            }
            return TRUE;

        case HcExprComma:
            return Evaluate(Expr->Args[1], Value);

        default:
            return FALSE;
    }
}

BOOL
HcParser::EvaluateInt(
    _In_ HC_EXPR* Expr,
    _Out_ INT* Value)
{
    std::vector<HC_SCALAR> Result;

    *Value = 0;
    if (Expr == nullptr || HcIsErrorType(Expr->Type) || !HcIsNumeric(Expr->Type) || HcComponentCount(Expr->Type) != 1)
        return FALSE;
    if (!Evaluate(Expr, Result) || Result.empty())
        return FALSE;

    if (Expr->Type->Base == HcBaseDouble)
        *Value = (INT)Result[0].Double;
    else if (HcIsFloatBase(Expr->Type->Base))
        *Value = (INT)Result[0].Float;
    else
        *Value = Result[0].Int;
    return TRUE;
}
