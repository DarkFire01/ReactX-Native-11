/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Lowers the checked syntax tree of the entry point to SSA form
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

#include <d3d11TokenizedProgramFormat.hpp>

#include <cmath>
#include <functional>
#include <list>
#include <map>
#include <set>

#define HC_TRUE 0xFFFFFFFFu
#define HC_FLOAT_ONE 0x3F800000u
#define HC_UNROLL_LIMIT 1024
#define HC_UNROLL_INSTRUCTIONS 16384

typedef std::vector<UINT> HC_VALUES;

/* Up to d3dcompiler_36 missing semantics are reported without a location */
static const HC_LOCATION*
HcSignatureWhere(
    _In_ const HC_LOCATION* Where)
{
    return HcVersion.Number > 36 ? Where : nullptr;
}

/* Values of each variable, walked in the order the variables were first bound */
class HC_ENV
{
public:
    typedef std::pair<const void*, HC_VALUES> ENTRY;
    typedef std::list<ENTRY>::iterator iterator;

    HC_ENV() = default;

    HC_ENV(
        _In_ const HC_ENV& Other)
        : Items(Other.Items)
    {
        Reindex();
    }

    HC_ENV(HC_ENV&& Other) = default;

    HC_ENV&
    operator=(
        _In_ const HC_ENV& Other)
    {
        if (this != &Other)
        {
            Items = Other.Items;
            Reindex();
        }
        return *this;
    }

    HC_ENV& operator=(HC_ENV&& Other) = default;

    iterator begin() { return Items.begin(); }
    iterator end() { return Items.end(); }

    iterator
    find(
        _In_ const void* Key)
    {
        auto Found = Index.find(Key);

        return Found != Index.end() ? Found->second : Items.end();
    }

    size_t
    count(
        _In_ const void* Key) const
    {
        return Index.count(Key);
    }

    HC_VALUES&
    operator[](
        _In_ const void* Key)
    {
        auto Found = Index.find(Key);

        if (Found != Index.end())
            return Found->second->second;
        Items.emplace_back(Key, HC_VALUES());
        Index[Key] = std::prev(Items.end());
        return Items.back().second;
    }

    VOID
    erase(
        _In_ const void* Key)
    {
        auto Found = Index.find(Key);

        if (Found == Index.end())
            return;
        Items.erase(Found->second);
        Index.erase(Found);
    }

private:
    VOID
    Reindex(VOID)
    {
        Index.clear();
        for (auto Item = Items.begin(); Item != Items.end(); ++Item)
            Index[Item->first] = Item;
    }

    std::list<ENTRY> Items;
    std::unordered_map<const void*, iterator> Index;
};

struct HC_STATE
{
    HC_ENV Env;
    BOOL Reachable = TRUE;
};

/* An assignable place: one or more alternatives picked by a dynamic index */
struct HC_PLACE
{
    const void* Root = nullptr;
    std::vector<std::pair<UINT, std::vector<UINT>>> Choices;
    /* Writes to a resource element instead of a variable */
    BOOL Resource = FALSE;
    HC_EXPR* Object = nullptr;
    HC_VALUES Address;
    UINT ByteOffset = 0;
    const HC_TYPE* Type = nullptr;
    std::vector<UINT> Swizzle;
    /* Group shared memory: the g# table entry, element index and dwords within the element */
    BOOL Memory = FALSE;
    UINT Shared = HC_NONE;
    UINT Index = HC_NONE;
    std::vector<UINT> Dwords;
    /* Local arrays kept in an indexable temp: the x# number; Index and Dwords pick the lanes */
    UINT Indexable = HC_NONE;
    /* The element access a load from it is reported at */
    HC_EXPR* Element = nullptr;
};

struct HC_FRAME
{
    HC_FUNCTION* Function = nullptr;
    /* Keys of the returned flag and the return value in the environment */
    const void* ReturnedKey = nullptr;
    const void* ValueKey = nullptr;
    UINT LoopBase = 0;
};

struct HC_LOOP
{
    UINT Node = HC_NONE;
    std::vector<std::pair<const void*, UINT>> Carried;
    std::vector<HC_VALUES> BackEdges;
    std::vector<HC_VALUES> Exits;
    BOOL Unrolling = FALSE;
    BOOL Broke = FALSE;
    BOOL Failed = FALSE;
    HC_STMT* Statement = nullptr;
};

class HcLowerer
{
public:
    HcLowerer(_Inout_ HcProgram& Prog, _In_ const HC_TARGET& Tgt, _Inout_ HcDiagnostics& Diagnostics, _Out_ HcIr& Out)
        : Program(Prog), Model(Tgt), Diag(Diagnostics), Ir(Out)
    {
    }

    BOOL Run(_In_ HC_FUNCTION* Entry);

    /* Arrays the lowering keeps in x# registers, and the ones it saw indexed with a computed value */
    std::set<HC_VARIABLE*> Indexable;
    std::set<HC_VARIABLE*> WantIndexable;

private:
    /* Emission */
    UINT Emit(_In_ HC_IR_INST& Inst);
    HC_VALUES Lanes(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A);
    HC_VALUES Lanes(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A, _In_ const HC_VALUES& B);
    HC_VALUES Lanes(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A, _In_ const HC_VALUES& B, _In_ const HC_VALUES& C);
    HC_VALUES LaneOp(_In_ HC_IR_OP Op, _In_ const std::vector<const HC_VALUES*>& Operands);
    HC_VALUES OrderedLaneOp(_In_ HC_IR_OP Op, _In_ const std::vector<const HC_VALUES*>& Operands, _In_ UINT Width);
    BOOL Simplify(_In_ HC_IR_OP Op, _In_reads_(Count) const UINT* Args, _In_ UINT Count, _Out_ UINT* Result);
    UINT Op1(_In_ HC_IR_OP Op, _In_ UINT A) { return Lanes(Op, HC_VALUES{ A })[0]; }
    UINT Op2(_In_ HC_IR_OP Op, _In_ UINT A, _In_ UINT B) { return Lanes(Op, HC_VALUES{ A }, HC_VALUES{ B })[0]; }
    UINT Op3(_In_ HC_IR_OP Op, _In_ UINT A, _In_ UINT B, _In_ UINT C)
    {
        return Lanes(Op, HC_VALUES{ A }, HC_VALUES{ B }, HC_VALUES{ C })[0];
    }
    UINT Dot(_In_ const HC_VALUES& A, _In_ const HC_VALUES& B);
    /* Double precision ops, two doubles per instruction at most */
    HC_VALUES DoubleOp(_In_ HC_IR_OP Op, _In_ const std::vector<const HC_VALUES*>& Operands);
    HC_VALUES Doubles(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A) { return DoubleOp(Op, { &A }); }
    HC_VALUES Doubles(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A, _In_ const HC_VALUES& B) { return DoubleOp(Op, { &A, &B }); }
    HC_VALUES Doubles(_In_ HC_IR_OP Op, _In_ const HC_VALUES& A, _In_ const HC_VALUES& B, _In_ const HC_VALUES& C)
    {
        return DoubleOp(Op, { &A, &B, &C });
    }
    BOOL FoldDouble(_In_ HC_IR_OP Op, _In_reads_(Count) const UINT* Args, _In_ UINT Count, _Out_ UINT* Result);
    UINT DoubleDot(_In_ const HC_VALUES& A, _In_ const HC_VALUES& B);
    HC_VALUES ConvertDouble(_In_ const HC_VALUES& Values, _In_ HC_BASE From, _In_ HC_BASE To);
    HC_VALUES DoubleIntrinsic(_In_ HC_EXPR* Node, _In_ std::vector<HC_VALUES>& Args);
    UINT Float(_In_ float Value) { return Ir.Float(Value); }
    UINT Splat(_In_ UINT Value, _In_ UINT Count, _Out_ HC_VALUES& Out);
    VOID AppendInst(_In_ UINT Inst);
    VOID PushCse(VOID) { Cse.emplace_back(); }
    VOID PopCse(VOID) { Cse.pop_back(); }

    /* Environment */
    HC_VALUES& Storage(_In_ HC_VARIABLE* Variable);
    HC_VALUES Zeroes(_In_ const HC_TYPE* Type);
    HC_VALUES Undefined(_In_ const HC_TYPE* Type);
    VOID Merge(_In_ UINT Node, _In_ UINT Condition, _In_ HC_STATE& Then, _In_ HC_STATE& Else, _In_ BOOL Flat);

    /* Expressions */
    HC_VALUES Expr(_In_ HC_EXPR* Expr);
    HC_VALUES ExprNode(_In_ HC_EXPR* Expr);
    HC_VALUES Convert(_In_ const HC_VALUES& Values, _In_ const HC_TYPE* From, _In_ const HC_TYPE* To);
    UINT ConvertScalar(_In_ UINT Value, _In_ HC_BASE From, _In_ HC_BASE To);
    HC_VALUES Binary(_In_ HC_EXPR* Expr);
    HC_VALUES BinaryValues(_In_ HC_OP Op, _In_ HC_BASE Base, _In_ const HC_VALUES& Left, _In_ const HC_VALUES& Right);
    HC_VALUES Unary(_In_ HC_EXPR* Expr);
    HC_VALUES Assign(_In_ HC_EXPR* Expr);
    HC_VALUES Call(_In_ HC_EXPR* Expr);
    HC_VALUES Intrinsic(_In_ HC_EXPR* Expr);
    HC_VALUES Method(_In_ HC_EXPR* Expr);
    HC_VALUES TextureIntrinsic(_In_ HC_EXPR* Expr);
    BOOL StaticFlowOnly(VOID) const;
    BOOL NoLoops(VOID) const { return StaticFlowOnly() && (Model.Stage == 'p' || Model.LegacyMajor == 1); }
    VOID CannotMap(_In_ const HC_LOCATION& Location);
    HC_VALUES Select(_In_ const HC_VALUES& Condition, _In_ const HC_VALUES& Left, _In_ const HC_VALUES& Right);
    BOOL UniformAccess(_In_ HC_EXPR* Expr, _Out_ HC_VALUES& Values);
    BOOL Place(_In_ HC_EXPR* Expr, _Out_ HC_PLACE& Out);
    HC_VALUES ReadPlace(_In_ const HC_PLACE& Where);
    VOID WritePlace(_In_ const HC_PLACE& Where, _In_ const HC_VALUES& Values);
    VOID Store(_In_ HC_EXPR* Target, _In_ const HC_VALUES& Values);
    UINT ResourceIndex(_In_ HC_EXPR* Object, _Out_opt_ UINT* Element);
    BOOL IsNonUniform(_In_ UINT Value);
    UINT ResourceOf(_In_ HC_VARIABLE* Variable);
    HC_VALUES Pow(_In_ const HC_VALUES& Base, _In_ const HC_VALUES& Exponent, _In_ const HC_LOCATION& Location);
    BOOL NonNegative(_In_ UINT Value, _In_ UINT Depth);
    HC_VALUES IntAbs(_In_ const HC_VALUES& Values);
    HC_VALUES MulIntrinsic(_In_ HC_EXPR* Expr);
    HC_VALUES Arc(_In_ HC_INTRINSIC Id, _In_ const HC_VALUES& Values);
    HC_VALUES Atan2(_In_ const HC_VALUES& Y, _In_ const HC_VALUES& X);
    HC_VALUES Fmod(_In_ const HC_VALUES& Left, _In_ const HC_VALUES& Right);
    UINT ResourceInst(_In_ HC_IR_OP Op, _In_ UINT Width, _In_ UINT Resource, _In_ UINT Sampler,
                      _In_ const std::vector<HC_VALUES>& Operands, _Out_ HC_VALUES& Results);

    /* Statements */
    VOID Statement(_In_ HC_STMT* Stmt);
    VOID Statements(_In_ const std::vector<HC_STMT*>& List, _In_ size_t First);
    VOID IfStatement(_In_ HC_STMT* Stmt);
    VOID Conditional(_In_ UINT Condition, _In_ BOOL Flat, _In_ const std::function<VOID()>& Then,
                     _In_ const std::function<VOID()>& Else);
    VOID Loop(_In_ HC_STMT* Stmt);
    BOOL TryUnroll(_In_ HC_STMT* Stmt);
    VOID LoopBody(_In_ HC_STMT* Stmt, _Inout_ HC_LOOP& Context);
    VOID Break(VOID);
    VOID Continue(VOID);
    VOID Return(_In_ HC_STMT* Stmt);
    VOID Switch(_In_ HC_STMT* Stmt);
    UINT ReturnedValue(VOID);
    HC_VALUES Inline(_In_ HC_FUNCTION* Function, _In_ std::vector<HC_EXPR*>& Args, _In_opt_ const HC_VALUES* This = nullptr,
                     _In_opt_ const std::vector<HC_VALUES>* Evaluated = nullptr);
    HC_VALUES MethodCall(_In_ HC_EXPR* Node);
    HC_VALUES InterfaceCall(_In_ HC_EXPR* Node, _In_ std::vector<HC_EXPR*>& Args);
    HC_VALUES ThisValues(_In_ HC_STRUCT* Class, _In_ UINT Slot, _In_ UINT Index);
    BOOL IsUniform(_In_ UINT Value, _In_ UINT Depth);
    VOID AssignClassTypes(VOID);
    VOID FindForkOnly(_In_ HC_FUNCTION* Entry, _In_ HC_FUNCTION* Patch);

    /* Analysis of syntax trees */
    BOOL HasHeavyWork(_In_opt_ HC_STMT* Stmt);
    BOOL ExprHeavy(_In_opt_ HC_EXPR* Expr);
    BOOL HasLoopExit(_In_opt_ HC_STMT* Stmt, _In_ BOOL Nested);
    VOID CollectAssigned(_In_opt_ HC_STMT* Stmt, _Inout_ std::set<const void*>& Keys);
    VOID CollectAssignedExpr(_In_opt_ HC_EXPR* Expr, _Inout_ std::set<const void*>& Keys);
    BOOL HasReturn(_In_opt_ HC_STMT* Stmt);

    /* Signatures */
    BOOL AddElements(_In_ const HC_TYPE* Type, _In_ const HC_SEMANTIC& Semantic, _In_ UINT Storage, _In_ BOOL Output,
                     _In_ const HC_LOCATION& Location, _Inout_ HC_VALUES& Values, _Inout_ UINT& NextIndex,
                     _In_ BOOL Inherit);
    UINT PerVertex(_In_ UINT Value, _In_ UINT Vertex);
    UINT RelativePoint(_In_ UINT Value, _In_ UINT Index);
    UINT BufferValue(_In_ UINT Buffer, _In_ UINT Offset, _In_ BOOL Wide, _In_ UINT Item = 0);
    BOOL SharedPath(_In_ HC_EXPR* Access, _Out_ HC_PLACE& Out);
    BOOL IndexableCandidate(_In_opt_ const void* Root);
    UINT IndexableId(_In_ HC_VARIABLE* Variable);
    BOOL IndexablePath(_In_ HC_EXPR* Access, _Out_ HC_PLACE& Out);
    HC_VALUES IndexRead(_In_ const HC_PLACE& Where);
    VOID IndexWrite(_In_ const HC_PLACE& Where, _In_ const HC_VALUES& Values);
    HC_VALUES IcbRead(_In_ const void* Root, _In_ const HC_VALUES& Whole, _In_ UINT Index, _In_ UINT Count, _In_ UINT Limit);
    HC_VALUES SharedRead(_In_ const HC_PLACE& Where);
    VOID SharedWrite(_In_ const HC_PLACE& Where, _In_ const HC_VALUES& Values);
    HC_VALUES Atomic(_In_ UINT Op, _In_ HC_EXPR* Destination, _In_ const HC_VALUES& Address, _In_ const std::vector<HC_VALUES>& Operands,
                     _In_ BOOL WantResult);
    BOOL MakeElement(_In_ const HC_TYPE* Type, _In_ const std::string& Name, _In_ UINT Index, _In_ UINT Storage,
                     _In_ BOOL Output, _In_ const HC_LOCATION& Location, _Inout_ HC_VALUES& Values);

    HcProgram& Program;
    const HC_TARGET& Model;
    HcDiagnostics& Diag;
    HcIr& Ir;

    HC_STATE State;
    UINT Block = HC_NONE;
    std::vector<HC_FRAME> Frames;
    std::vector<HC_LOOP*> Loops;
    std::deque<UINT> Keys;
    std::vector<std::unordered_map<std::string, UINT>> Cse;
    /* The patch function keeps every computation it spells out, and float x + 0 and x * 1, as phases are
       split before those merge or fold */
    BOOL NoCse = FALSE;
    /* The local the patch function returns; reading it back reads what the patch constants hold */
    HC_VARIABLE* PatchReturn = nullptr;
    std::unordered_map<HC_VARIABLE*, UINT> ResourceMap;
    BOOL Failed = FALSE;
    std::vector<std::pair<UINT, UINT>> OutputSlots;
    std::vector<HC_FUNCTION*> CallStack;
    std::set<std::pair<UINT, UINT>> PowWarnings;
    std::map<std::tuple<UINT, UINT, UINT>, UINT> BufferValues;
    std::map<std::pair<UINT, UINT>, UINT> RelativePoints;
    std::map<std::pair<UINT, UINT>, UINT> ElementResources;
    /* Expressions and loops already reported, so unroll attempts that are rolled back do not report twice */
    std::set<const HC_EXPR*> Reported;
    std::set<const HC_STMT*> Warned;
    std::map<HC_VARIABLE*, UINT> IndexableIds;
    std::map<const void*, UINT> IcbRows;
    HC_LOCATION CallLocation;
    /* Where the semantic of the element being added was written */
    HC_LOCATION SemanticWhere;
    std::string SemanticText;
    BOOL Mismatched = FALSE;
    UINT UndefinedValue = HC_NONE;
    UINT WideUndefinedValue = HC_NONE;
    /* The outermost expression being lowered, where errors about doubles point */
    HC_LOCATION ExprLocation;
    UINT ExprDepth = 0;
    BOOL DoublesReported = FALSE;
    BOOL Dx9Reported = FALSE;
    /* The legacy code generator gives up at the first expression it cannot map */
    BOOL MapReported = FALSE;
    /* Conditions of the flattened ifs around the statement being lowered, a discard only runs under all of them */
    std::vector<UINT> FlatGuards;
    /* Passes the last unroll attempt got through */
    UINT UnrollTrips = 0;
    /* Texture halves of samplers that tex* intrinsics read, by sampler and dimension */
    std::map<std::pair<UINT, UINT>, UINT> SamplerTextures;
    BOOL Uninitialized = FALSE;
    /* Elements go to the patch constant signature and inputs come from this space */
    BOOL ToPatch = FALSE;
    UINT ValueSpace = HC_SPACE_INPUT;
    HC_VALUES PatchTemplate;
    std::vector<std::pair<UINT, UINT>> ControlSlots;
    BOOL PatchParameters(_In_ HC_FUNCTION* Function, _In_ BOOL PatchFunction);
    VOID LowerPatchFunction(_In_ HC_FUNCTION* Entry);
};

/* Ir helpers */

UINT
HcIr::Constant(
    _In_ UINT Bits)
{
    auto Found = ConstantMap.find(Bits);
    UINT Id;

    if (Found != ConstantMap.end())
        return Found->second;

    Id = NewValue(HcValueConst);
    Values[Id].Bits = Bits;
    ConstantMap[Bits] = Id;
    return Id;
}

UINT
HcIr::Float(
    _In_ float Value)
{
    UINT Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    return Constant(Bits);
}

UINT
HcIr::Constant64(
    _In_ UINT64 Bits)
{
    auto Found = WideConstantMap.find(Bits);
    UINT Id;

    if (Found != WideConstantMap.end())
        return Found->second;

    Id = NewValue(HcValueConst);
    Values[Id].Bits = (UINT)Bits;
    Values[Id].High = (UINT)(Bits >> 32);
    Values[Id].Wide = TRUE;
    WideConstantMap[Bits] = Id;
    return Id;
}

UINT
HcIr::Double(
    _In_ double Value)
{
    UINT64 Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    return Constant64(Bits);
}

UINT
HcIr::NewValue(
    _In_ HC_VALUE_KIND Kind)
{
    Values.emplace_back();
    Values.back().Kind = Kind;
    Replaced.push_back(HC_NONE);
    return (UINT)Values.size() - 1;
}

UINT
HcIr::NewInst(
    _In_ HC_IR_OP Op,
    _In_ UINT Width)
{
    Insts.emplace_back();
    Insts.back().Op = Op;
    Insts.back().Width = Width;
    return (UINT)Insts.size() - 1;
}

UINT
HcIr::NewBlock(VOID)
{
    Blocks.emplace_back();
    return (UINT)Blocks.size() - 1;
}

UINT
HcIr::NewNode(
    _In_ HC_NODE_KIND Kind)
{
    Nodes.emplace_back();
    Nodes.back().Kind = Kind;
    Nodes.back().Site = Site;
    return (UINT)Nodes.size() - 1;
}

UINT
HcIr::Resolve(
    _In_ UINT Value) const
{
    while (Value != HC_NONE && Value < Replaced.size() && Replaced[Value] != HC_NONE)
        Value = Replaced[Value];
    return Value;
}

UINT
HcIr::ArgStart(
    _In_ const HC_IR_INST& Inst,
    _In_ UINT Operand) const
{
    UINT Start = 0;

    for (UINT Index = 0; Index < Operand; Index++)
        Start += Inst.ArgWidth[Index];
    return Start;
}

BOOL
HcIsLaneOp(
    _In_ HC_IR_OP Op)
{
    return Op <= HcIrLaneOpLast;
}

/* Ops whose first two operands can trade places */
static BOOL
HcIsCommutative(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrAdd:
        case HcIrMul:
        case HcIrMad:
        case HcIrMin:
        case HcIrMax:
        case HcIrEq:
        case HcIrNe:
        case HcIrIAdd:
        case HcIrIMul:
        case HcIrIMad:
        case HcIrIMin:
        case HcIrIMax:
        case HcIrUMin:
        case HcIrUMax:
        case HcIrAnd:
        case HcIrOr:
        case HcIrXor:
        case HcIrIEq:
        case HcIrINe:
            return TRUE;
        default:
            return FALSE;
    }
}

static float
HcBitsFloat(
    _In_ UINT Bits)
{
    float Value;

    memcpy(&Value, &Bits, sizeof(Value));
    return Value;
}

static UINT
HcFloatBits(
    _In_ float Value)
{
    UINT Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    return Bits;
}

BOOL
HcFoldLane(
    _In_ HC_IR_OP Op,
    _In_reads_(Count) const UINT* Args,
    _In_ UINT Count,
    _Out_ UINT* Result)
{
    float A = Count > 0 ? HcBitsFloat(Args[0]) : 0.0f;
    float B = Count > 1 ? HcBitsFloat(Args[1]) : 0.0f;
    float C = Count > 2 ? HcBitsFloat(Args[2]) : 0.0f;
    UINT U = Count > 0 ? Args[0] : 0;
    UINT V = Count > 1 ? Args[1] : 0;
    UINT W = Count > 2 ? Args[2] : 0;

    *Result = 0;
    switch (Op)
    {
        case HcIrMov:
            *Result = U;
            return TRUE;
        case HcIrAdd:
            *Result = HcFloatBits(A + B);
            return TRUE;
        case HcIrMul:
            *Result = HcFloatBits(A * B);
            return TRUE;
        case HcIrMad:
            *Result = HcFloatBits(A * B + C);
            return TRUE;
        case HcIrDiv:
            *Result = HcFloatBits(A / B);
            return TRUE;
        case HcIrMin:
            *Result = HcFloatBits(A < B ? A : (B != B ? A : B));
            return TRUE;
        case HcIrMax:
            *Result = HcFloatBits(A > B ? A : (B != B ? A : B));
            return TRUE;
        case HcIrNeg:
            *Result = U ^ 0x80000000u;
            return TRUE;
        case HcIrAbs:
            *Result = U & 0x7FFFFFFFu;
            return TRUE;
        case HcIrSat:
            *Result = HcFloatBits(A != A ? 0.0f : A < 0.0f ? 0.0f : A > 1.0f ? 1.0f : A);
            return TRUE;
        case HcIrFrc:
            *Result = HcFloatBits(A - floorf(A));
            return TRUE;
        case HcIrRoundNi:
            *Result = HcFloatBits(floorf(A));
            return TRUE;
        case HcIrRoundPi:
            *Result = HcFloatBits(ceilf(A));
            return TRUE;
        case HcIrRoundNe:
            *Result = HcFloatBits(nearbyintf(A));
            return TRUE;
        case HcIrRoundZ:
            *Result = HcFloatBits(truncf(A));
            return TRUE;
        case HcIrSqrt:
            *Result = HcFloatBits(sqrtf(A));
            return TRUE;
        case HcIrRsq:
            *Result = HcFloatBits(1.0f / sqrtf(A));
            return TRUE;
        case HcIrRcp:
            *Result = HcFloatBits(1.0f / A);
            return TRUE;
        case HcIrExp:
            *Result = HcFloatBits(exp2f(A));
            return TRUE;
        case HcIrLog:
            *Result = HcFloatBits(log2f(A));
            return TRUE;
        case HcIrSin:
            *Result = HcFloatBits(sinf(A));
            return TRUE;
        case HcIrCos:
            *Result = HcFloatBits(cosf(A));
            return TRUE;
        case HcIrEq:
            *Result = A == B ? HC_TRUE : 0;
            return TRUE;
        case HcIrNe:
            *Result = A != B ? HC_TRUE : 0;
            return TRUE;
        case HcIrLt:
            *Result = A < B ? HC_TRUE : 0;
            return TRUE;
        case HcIrGe:
            *Result = A >= B ? HC_TRUE : 0;
            return TRUE;
        case HcIrIAdd:
            *Result = U + V;
            return TRUE;
        case HcIrIMul:
            *Result = U * V;
            return TRUE;
        case HcIrIMad:
            *Result = U * V + W;
            return TRUE;
        case HcIrINeg:
            *Result = 0u - U;
            return TRUE;
        case HcIrIMin:
            *Result = (INT)U < (INT)V ? U : V;
            return TRUE;
        case HcIrIMax:
            *Result = (INT)U > (INT)V ? U : V;
            return TRUE;
        case HcIrUMin:
            *Result = U < V ? U : V;
            return TRUE;
        case HcIrUMax:
            *Result = U > V ? U : V;
            return TRUE;
        case HcIrUDiv:
            *Result = V == 0 ? 0xFFFFFFFFu : U / V;
            return TRUE;
        case HcIrURem:
            *Result = V == 0 ? 0xFFFFFFFFu : U % V;
            return TRUE;
        case HcIrIShl:
            *Result = U << (V & 31);
            return TRUE;
        case HcIrIShr:
            *Result = (UINT)((INT)U >> (V & 31));
            return TRUE;
        case HcIrUShr:
            *Result = U >> (V & 31);
            return TRUE;
        case HcIrAnd:
            *Result = U & V;
            return TRUE;
        case HcIrOr:
            *Result = U | V;
            return TRUE;
        case HcIrXor:
            *Result = U ^ V;
            return TRUE;
        case HcIrNot:
            *Result = ~U;
            return TRUE;
        case HcIrIEq:
            *Result = U == V ? HC_TRUE : 0;
            return TRUE;
        case HcIrINe:
            *Result = U != V ? HC_TRUE : 0;
            return TRUE;
        case HcIrILt:
            *Result = (INT)U < (INT)V ? HC_TRUE : 0;
            return TRUE;
        case HcIrIGe:
            *Result = (INT)U >= (INT)V ? HC_TRUE : 0;
            return TRUE;
        case HcIrULt:
            *Result = U < V ? HC_TRUE : 0;
            return TRUE;
        case HcIrUGe:
            *Result = U >= V ? HC_TRUE : 0;
            return TRUE;
        case HcIrFtoI:
            if (A != A)
                *Result = 0;
            else if (A >= 2147483648.0f)
                *Result = 0x7FFFFFFFu;
            else if (A <= -2147483648.0f)
                *Result = 0x80000000u;
            else
                *Result = (UINT)(INT)A;
            return TRUE;
        case HcIrFtoU:
            if (A != A || A <= 0.0f)
                *Result = 0;
            else if (A >= 4294967296.0f)
                *Result = 0xFFFFFFFFu;
            else
                *Result = (UINT)A;
            return TRUE;
        case HcIrItoF:
            *Result = HcFloatBits((float)(INT)U);
            return TRUE;
        case HcIrUtoF:
            *Result = HcFloatBits((float)U);
            return TRUE;
        case HcIrMovc:
            *Result = U != 0 ? V : W;
            return TRUE;
        default:
            return FALSE;
    }
}

/* Emission */

static VOID
HcAppendKey(
    _Inout_ std::string& Key,
    _In_ UINT Value)
{
    Key.append((const CHAR*)&Value, sizeof(Value));
}

static BOOL
HcIsPure(
    _In_ HC_IR_OP Op)
{
    return Op < HcIrStoreIndexable && Op != HcIrLoadIndexable;
}

UINT
HcLowerer::Emit(
    _In_ HC_IR_INST& Inst)
{
    std::string Key;
    UINT Id;

    /* Run time array indices become the last operands, the resource's before the sampler's */
    for (UINT Bit : { HC_INDEX_RESOURCE, HC_INDEX_SAMPLER })
    {
        UINT Binding = Bit == HC_INDEX_RESOURCE ? Inst.Resource : Inst.Sampler;

        if (Binding == HC_NONE || Binding >= Ir.Resources.size() || Ir.Resources[Binding].DynamicIndex == HC_NONE ||
            (Inst.Indexed & Bit))
        {
            continue;
        }
        Inst.Args.push_back(Ir.Resources[Binding].DynamicIndex);
        Inst.ArgWidth[Inst.ArgCount++] = 1;
        Inst.Indexed |= Bit;
        if (Ir.Resources[Binding].NonUniform)
            Inst.NonUniform |= Bit;
    }

    for (UINT& Arg : Inst.Args)
        Arg = Ir.Resolve(Arg);

    if (!NoCse && HcIsPure(Inst.Op) && !(Inst.Flags & (HC_INST_SIDE_EFFECT | HC_INST_VOLATILE)))
    {
        HcAppendKey(Key, Inst.Op);
        HcAppendKey(Key, Inst.Width);
        for (UINT Arg : Inst.Args)
            HcAppendKey(Key, Arg);
        for (UINT Index = 0; Index < Inst.ArgCount; Index++)
            HcAppendKey(Key, Inst.ArgWidth[Index]);
        HcAppendKey(Key, Inst.Resource);
        HcAppendKey(Key, Inst.Sampler);
        HcAppendKey(Key, (UINT)Inst.Offsets[0]);
        HcAppendKey(Key, (UINT)Inst.Offsets[1]);
        HcAppendKey(Key, (UINT)Inst.Offsets[2]);
        HcAppendKey(Key, Inst.Aux);
        HcAppendKey(Key, Inst.Aux2);
        HcAppendKey(Key, *(const UINT*)Inst.Swizzle);

        for (size_t Level = Cse.size(); Level-- > 0;)
        {
            auto Found = Cse[Level].find(Key);

            if (Found != Cse[Level].end() && Found->second < Ir.Insts.size() && !Ir.Insts[Found->second].Dead)
                return Found->second;
        }
    }

    Id = (UINT)Ir.Insts.size();
    Ir.Insts.push_back(Inst);
    Ir.Insts[Id].Site = Ir.Site;
    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
    {
        UINT Value = Ir.NewValue(HcValueInst);

        Ir.Values[Value].Inst = Id;
        Ir.Values[Value].Lane = Lane;
        Ir.Insts[Id].Result[Lane] = Value;
    }

    if (!Key.empty() && !Cse.empty())
        Cse.back()[Key] = Id;

    AppendInst(Id);
    return Id;
}

VOID
HcLowerer::AppendInst(
    _In_ UINT Inst)
{
    UINT Node = Ir.NewNode(HcNodeInst);

    Ir.Nodes[Node].Inst = Inst;
    Ir.Append(Block, Node);
}

/* Identities that need no instruction, like x * 1 or x + 0 */
BOOL
HcLowerer::Simplify(
    _In_ HC_IR_OP Op,
    _In_reads_(Count) const UINT* Args,
    _In_ UINT Count,
    _Out_ UINT* Result)
{
    auto Is = [&](UINT Index, UINT Bits) -> BOOL {
        return Index < Count && Ir.IsConst(Args[Index]) && Ir.ConstBits(Args[Index]) == Bits;
    };

    *Result = HC_NONE;
    switch (Op)
    {
        case HcIrMov:
            *Result = Args[0];
            return TRUE;
        case HcIrAdd:
            if (NoCse)
                break;
            if (Is(1, 0) || Is(1, 0x80000000u))
                *Result = Args[0];
            else if (Is(0, 0) || Is(0, 0x80000000u))
                *Result = Args[1];
            break;
        case HcIrMul:
            if (Is(1, HC_FLOAT_ONE) && !NoCse)
                *Result = Args[0];
            else if (Is(0, HC_FLOAT_ONE) && !NoCse)
                *Result = Args[1];
            else if (Is(0, 0) || Is(1, 0))
                *Result = Ir.Constant(0);
            break;
        case HcIrDiv:
            if (Is(1, HC_FLOAT_ONE))
                *Result = Args[0];
            break;
        case HcIrIAdd:
        case HcIrOr:
        case HcIrXor:
            if (NoCse)
                break;
            if (Is(1, 0))
                *Result = Args[0];
            else if (Is(0, 0))
                *Result = Args[1];
            break;
        case HcIrIMul:
            if (NoCse)
                break;
            if (Is(1, 1))
                *Result = Args[0];
            else if (Is(0, 1))
                *Result = Args[1];
            break;
        case HcIrAnd:
            if (Is(1, HC_TRUE))
                *Result = Args[0];
            else if (Is(0, HC_TRUE))
                *Result = Args[1];
            else if (Is(0, 0) || Is(1, 0))
                *Result = Ir.Constant(0);
            break;
        case HcIrIShl:
        case HcIrIShr:
        case HcIrUShr:
            if (Is(1, 0))
                *Result = Args[0];
            break;
        case HcIrMovc:
            if (Ir.IsConst(Args[0]))
                *Result = Ir.ConstBits(Args[0]) != 0 ? Args[1] : Args[2];
            else if (Ir.Resolve(Args[1]) == Ir.Resolve(Args[2]))
                *Result = Args[1];
            break;
        case HcIrNeg:
        case HcIrINeg:
        case HcIrNot:
        {
            UINT Source = Ir.Resolve(Args[0]);
            const HC_IR_VALUE& Value = Ir.Values[Source];

            if (Value.Kind == HcValueInst && Ir.Insts[Value.Inst].Op == Op)
                *Result = Ir.Insts[Value.Inst].Args[Value.Lane];
            break;
        }
        case HcIrSat:
        {
            UINT Source = Ir.Resolve(Args[0]);
            const HC_IR_VALUE& Value = Ir.Values[Source];

            if (Value.Kind == HcValueInst && Ir.Insts[Value.Inst].Op == HcIrSat)
                *Result = Source;
            break;
        }
        default:
            break;
    }

    return *Result != HC_NONE;
}

HC_VALUES
HcLowerer::LaneOp(
    _In_ HC_IR_OP Op,
    _In_ const std::vector<const HC_VALUES*>& Operands)
{
    HC_VALUES Results;
    UINT Width = 0;

    for (const HC_VALUES* Operand : Operands)
        Width = std::max<UINT>(Width, (UINT)Operand->size());

    /* Unsigned division and remainder by a power of two become a shift and a mask */
    if ((Op == HcIrUDiv || Op == HcIrURem) && Operands.size() == 2 && !Operands[1]->empty())
    {
        UINT Divisor = Ir.Resolve((*Operands[1])[0]);
        BOOL Same = Ir.IsConst(Divisor) && Ir.ConstBits(Divisor) != 0 && (Ir.ConstBits(Divisor) & (Ir.ConstBits(Divisor) - 1)) == 0;

        for (UINT Lane : *Operands[1])
            Same = Same && Ir.Resolve(Lane) == Divisor;
        if (Same)
        {
            UINT Bits = Ir.ConstBits(Divisor);
            UINT Shift = 0;

            while ((1u << Shift) != Bits)
                Shift++;
            HC_VALUES Mask{ Ir.Constant(Op == HcIrURem ? Bits - 1 : Shift) };

            return LaneOp(Op == HcIrURem ? HcIrAnd : HcIrUShr, { Operands[0], &Mask });
        }
    }

    /* Selects and copies of doubles */
    if ((Op == HcIrMovc && Operands.size() == 3) || (Op == HcIrMov && Operands.size() == 1))
    {
        for (size_t Side = Operands.size() == 3 ? 1 : 0; Side < Operands.size(); Side++)
        {
            for (UINT Value : *Operands[Side])
            {
                if (Ir.Values[Ir.Resolve(Value)].Wide)
                    return Op == HcIrMov ? *Operands[0] : DoubleOp(HcIrDMovc, Operands);
            }
        }
    }

    /* x * -1 is a negation */
    if (Op == HcIrMul && Operands.size() == 2)
    {
        for (UINT Side = 0; Side < 2; Side++)
        {
            BOOL Minus = !Operands[Side]->empty();

            for (UINT Value : *Operands[Side])
            {
                if (!Ir.IsConst(Value) || Ir.ConstBits(Value) != 0xBF800000u)
                    Minus = FALSE;
            }
            if (Minus)
                return Lanes(HcIrNeg, *Operands[1 - Side]);
        }
    }

    /* c ? x : 0 with a mask condition is an and */
    if (Op == HcIrMovc && Operands.size() == 3)
    {
        BOOL Zero = !Operands[2]->empty();

        for (UINT Value : *Operands[2])
        {
            if (!Ir.IsConst(Value) || Ir.ConstBits(Value) != 0)
                Zero = FALSE;
        }
        if (Zero)
            return Lanes(HcIrAnd, *Operands[0], *Operands[1]);
    }

    /* Constants go last in commutative ops; code generation orders the rest the way the reference does */
    std::vector<const HC_VALUES*> Ordered = Operands;
    if (Ordered.size() >= 2 && HcIsCommutative(Op))
    {
        auto AllConstant = [&](const HC_VALUES* Operand) -> BOOL {
            for (UINT Value : *Operand)
            {
                if (!Ir.IsConst(Value))
                    return FALSE;
            }
            return TRUE;
        };

        if (AllConstant(Ordered[0]) && !AllConstant(Ordered[1]))
            std::swap(Ordered[0], Ordered[1]);
    }

    return OrderedLaneOp(Op, Ordered, Width);
}

HC_VALUES
HcLowerer::OrderedLaneOp(
    _In_ HC_IR_OP Op,
    _In_ const std::vector<const HC_VALUES*>& Operands,
    _In_ UINT Width)
{
    HC_VALUES Results;

    Results.assign(Width, HC_NONE);
    for (UINT Start = 0; Start < Width; Start += 4)
    {
        UINT Count = std::min<UINT>(4, Width - Start);
        std::vector<UINT> Pending;

        for (UINT Lane = 0; Lane < Count; Lane++)
        {
            UINT Args[4];
            UINT Bits[4];
            BOOL Constant = TRUE;
            UINT Folded;

            for (size_t Index = 0; Index < Operands.size(); Index++)
            {
                const HC_VALUES& Operand = *Operands[Index];

                Args[Index] = Ir.Resolve(Operand.size() == 1 ? Operand[0] : Operand[Start + Lane]);
                if (Ir.IsConst(Args[Index]))
                    Bits[Index] = Ir.ConstBits(Args[Index]);
                else
                    Constant = FALSE;
            }

            if (Constant && HcFoldLane(Op, Bits, (UINT)Operands.size(), &Folded))
            {
                Results[Start + Lane] = Ir.Constant(Folded);
                continue;
            }

            if (Simplify(Op, Args, (UINT)Operands.size(), &Folded))
            {
                Results[Start + Lane] = Folded;
                continue;
            }

            Pending.push_back(Lane);
        }

        if (Pending.empty())
            continue;

        HC_IR_INST Inst;
        UINT Id;

        Inst.Op = Op;
        Inst.Width = (UINT)Pending.size();
        Inst.ArgCount = (UCHAR)Operands.size();
        for (size_t Index = 0; Index < Operands.size(); Index++)
        {
            const HC_VALUES& Operand = *Operands[Index];

            Inst.ArgWidth[Index] = (UCHAR)Pending.size();
            for (UINT Lane : Pending)
                Inst.Args.push_back(Operand.size() == 1 ? Operand[0] : Operand[Start + Lane]);
        }

        Id = Emit(Inst);
        for (size_t Index = 0; Index < Pending.size(); Index++)
            Results[Start + Pending[Index]] = Ir.Insts[Id].Result[Index];
    }

    return Results;
}

HC_VALUES
HcLowerer::Lanes(
    _In_ HC_IR_OP Op,
    _In_ const HC_VALUES& A)
{
    return LaneOp(Op, { &A });
}

HC_VALUES
HcLowerer::Lanes(
    _In_ HC_IR_OP Op,
    _In_ const HC_VALUES& A,
    _In_ const HC_VALUES& B)
{
    return LaneOp(Op, { &A, &B });
}

HC_VALUES
HcLowerer::Lanes(
    _In_ HC_IR_OP Op,
    _In_ const HC_VALUES& A,
    _In_ const HC_VALUES& B,
    _In_ const HC_VALUES& C)
{
    return LaneOp(Op, { &A, &B, &C });
}

UINT
HcLowerer::Dot(
    _In_ const HC_VALUES& A,
    _In_ const HC_VALUES& B)
{
    HC_IR_INST Inst;
    UINT Count = (UINT)std::max(A.size(), B.size());
    BOOL Constant = TRUE;
    float Sum = 0.0f;

    if (Count == 1)
        return Op2(HcIrMul, A[0], B[0]);

    for (UINT Lane = 0; Lane < Count; Lane++)
    {
        UINT Left = A[A.size() == 1 ? 0 : Lane];
        UINT Right = B[B.size() == 1 ? 0 : Lane];

        if (!Ir.IsConst(Left) || !Ir.IsConst(Right))
        {
            Constant = FALSE;
            break;
        }
        Sum = Lane == 0 ? HcBitsFloat(Ir.ConstBits(Left)) * HcBitsFloat(Ir.ConstBits(Right))
                        : HcBitsFloat(Ir.ConstBits(Left)) * HcBitsFloat(Ir.ConstBits(Right)) + Sum;
    }

    if (Constant)
        return Float(Sum);

    Inst.Op = Count == 2 ? HcIrDp2 : Count == 3 ? HcIrDp3 : HcIrDp4;
    Inst.Width = 1;
    Inst.ArgCount = 2;
    Inst.ArgWidth[0] = (UCHAR)Count;
    Inst.ArgWidth[1] = (UCHAR)Count;
    for (UINT Lane = 0; Lane < Count; Lane++)
        Inst.Args.push_back(A[A.size() == 1 ? 0 : Lane]);
    for (UINT Lane = 0; Lane < Count; Lane++)
        Inst.Args.push_back(B[B.size() == 1 ? 0 : Lane]);
    return Ir.Insts[Emit(Inst)].Result[0];
}

/* Folds a double op whose operands are constants, or picks the operand an identity leaves */
BOOL
HcLowerer::FoldDouble(
    _In_ HC_IR_OP Op,
    _In_reads_(Count) const UINT* Args,
    _In_ UINT Count,
    _Out_ UINT* Result)
{
    double Value[3] = {};
    UINT Low[3] = {};
    UINT High[3] = {};
    BOOL Constant = TRUE;

    *Result = HC_NONE;
    for (UINT Index = 0; Index < Count; Index++)
    {
        const HC_IR_VALUE& Info = Ir.Values[Args[Index]];

        if (Info.Kind != HcValueConst)
        {
            Constant = FALSE;
            continue;
        }
        Low[Index] = Info.Bits;
        High[Index] = Info.High;
        if (Info.Wide)
        {
            UINT64 Whole = ((UINT64)Info.High << 32) | Info.Bits;

            memcpy(&Value[Index], &Whole, sizeof(Value[Index]));
        }
    }

    auto Producer = [&](UINT Index, HC_IR_OP Wanted) -> const HC_IR_INST* {
        const HC_IR_VALUE& Info = Ir.Values[Args[Index]];

        if (Info.Kind != HcValueInst || Ir.Insts[Info.Inst].Op != Wanted)
            return nullptr;
        return &Ir.Insts[Info.Inst];
    };
    auto Is = [&](UINT Index, double Wanted) -> BOOL {
        const HC_IR_VALUE& Info = Ir.Values[Args[Index]];

        return Info.Kind == HcValueConst && Info.Wide && Value[Index] == Wanted && !std::signbit(Value[Index]);
    };

    /* Without optimization the reference converts integer constants at run time */
    if (Constant && (Model.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION) &&
        (Op == HcIrItoD || Op == HcIrUtoD || Op == HcIrDtoI || Op == HcIrDtoU))
    {
        return FALSE;
    }

    if (!Constant)
    {
        const HC_IR_INST* Source;

        switch (Op)
        {
            case HcIrDMovc:
                if (Ir.IsConst(Args[0]))
                    *Result = Ir.ConstBits(Args[0]) != 0 ? Args[1] : Args[2];
                else if (Args[1] == Args[2])
                    *Result = Args[1];
                break;
            case HcIrDtoF:
                if ((Source = Producer(0, HcIrFtoD)) != nullptr)
                    *Result = Ir.Resolve(Source->Args[Ir.Values[Args[0]].Lane]);
                break;
            case HcIrDNeg:
                if ((Source = Producer(0, HcIrDNeg)) != nullptr)
                    *Result = Ir.Resolve(Source->Args[Ir.Values[Args[0]].Lane]);
                break;
            case HcIrDLo:
            case HcIrDHi:
                if ((Source = Producer(0, HcIrDMake)) != nullptr)
                    *Result = Ir.Resolve(Source->Args[(Op == HcIrDHi ? Source->Width : 0) + Ir.Values[Args[0]].Lane]);
                break;
            case HcIrDMul:
                if (Is(1, 1.0))
                    *Result = Args[0];
                else if (Is(0, 1.0))
                    *Result = Args[1];
                break;
            case HcIrDAdd:
                if (Is(1, 0.0))
                    *Result = Args[0];
                else if (Is(0, 0.0))
                    *Result = Args[1];
                break;
            default:
                break;
        }
        return *Result != HC_NONE;
    }

    switch (Op)
    {
        case HcIrDAdd:
            *Result = Ir.Double(Value[0] + Value[1]);
            break;
        case HcIrDMul:
            *Result = Ir.Double(Value[0] * Value[1]);
            break;
        case HcIrDMin:
            *Result = Ir.Double(Value[1] < Value[0] ? Value[1] : Value[0]);
            break;
        case HcIrDMax:
            *Result = Ir.Double(Value[1] > Value[0] ? Value[1] : Value[0]);
            break;
        case HcIrDDiv:
            *Result = Ir.Double(Value[0] / Value[1]);
            break;
        case HcIrDFma:
            *Result = Ir.Double(std::fma(Value[0], Value[1], Value[2]));
            break;
        case HcIrDRcp:
            *Result = Ir.Double(1.0 / Value[0]);
            break;
        case HcIrDNeg:
            *Result = Ir.Double(-Value[0]);
            break;
        case HcIrDAbs:
            *Result = Ir.Double(std::fabs(Value[0]));
            break;
        case HcIrDSat:
            *Result = Ir.Double(Value[0] > 0.0 ? (Value[0] < 1.0 ? Value[0] : 1.0) : 0.0);
            break;
        case HcIrDEq:
            *Result = Ir.Constant(Value[0] == Value[1] ? HC_TRUE : 0);
            break;
        case HcIrDNe:
            *Result = Ir.Constant(Value[0] != Value[1] ? HC_TRUE : 0);
            break;
        case HcIrDLt:
            *Result = Ir.Constant(Value[0] < Value[1] ? HC_TRUE : 0);
            break;
        case HcIrDGe:
            *Result = Ir.Constant(Value[0] >= Value[1] ? HC_TRUE : 0);
            break;
        case HcIrDMovc:
            *Result = Low[0] != 0 ? Args[1] : Args[2];
            break;
        case HcIrDtoF:
            *Result = Ir.Float((float)Value[0]);
            break;
        case HcIrDtoI:
            if (!(Value[0] > -2147483649.0 && Value[0] < 2147483648.0))
                return FALSE;
            *Result = Ir.Constant((UINT)(INT)Value[0]);
            break;
        case HcIrDtoU:
            if (!(Value[0] > -1.0 && Value[0] < 4294967296.0))
                return FALSE;
            *Result = Ir.Constant((UINT)Value[0]);
            break;
        case HcIrFtoD:
            *Result = Ir.Double(HcBitsFloat(Low[0]));
            break;
        case HcIrItoD:
            *Result = Ir.Double((double)(INT)Low[0]);
            break;
        case HcIrUtoD:
            *Result = Ir.Double((double)Low[0]);
            break;
        case HcIrDMake:
            *Result = Ir.Constant64(((UINT64)Low[1] << 32) | Low[0]);
            break;
        case HcIrDLo:
            *Result = Ir.Constant(Low[0]);
            break;
        case HcIrDHi:
            *Result = Ir.Constant(High[0]);
            break;
        default:
            return FALSE;
    }
    return TRUE;
}

/* Profile name of the target for messages */
static std::string
HcProfileName(
    _In_ const HC_TARGET& Model)
{
    if (Model.Level9)
        return HcFormat("%cs_4_0_level_9_%u", Model.Stage, Model.LegacyMinor);
    if (Model.LegacyMajor != 0)
        return HcLegacyProfileName(Model);
    return HcFormat("%cs_%u_%u", Model.Stage, Model.Major, Model.Minor);
}

HC_VALUES
HcLowerer::DoubleOp(
    _In_ HC_IR_OP Op,
    _In_ const std::vector<const HC_VALUES*>& Operands)
{
    std::vector<const HC_VALUES*> Ordered = Operands;
    HC_VALUES Results;
    UINT Width = 0;

    /* Doubles start with shader model 5, and with d3dcompiler_41 */
    if (Model.Major < 5 || Model.Level9 || Model.LegacyMajor != 0 || HcVersion.Number <= 40)
    {
        if (!DoublesReported)
        {
            if (Model.Major >= 4 && !Model.Level9 && Model.LegacyMajor == 0)
                Diag.Error(&ExprLocation, 3651, "%s does not support doubles", HcProfileName(Model).c_str());
            else
                Diag.Error(&ExprLocation, 3684, "%s does not support double-precision floating-point",
                           HcProfileName(Model).c_str());
        }
        DoublesReported = TRUE;
        Failed = TRUE;
    }

    for (const HC_VALUES* Operand : Operands)
        Width = std::max<UINT>(Width, (UINT)Operand->size());

    /* Constants go last in commutative ops */
    if (Ordered.size() == 2 &&
        (Op == HcIrDAdd || Op == HcIrDMul || Op == HcIrDMin || Op == HcIrDMax || Op == HcIrDEq || Op == HcIrDNe))
    {
        auto AllConstant = [&](const HC_VALUES* Operand) -> BOOL {
            for (UINT Value : *Operand)
            {
                if (!Ir.IsConst(Value))
                    return FALSE;
            }
            return TRUE;
        };

        if (AllConstant(Ordered[0]) && !AllConstant(Ordered[1]))
            std::swap(Ordered[0], Ordered[1]);
    }

    Results.assign(Width, HC_NONE);
    for (UINT Start = 0; Start < Width; Start += 2)
    {
        UINT Count = std::min<UINT>(2, Width - Start);
        std::vector<UINT> Pending;
        HC_IR_INST Inst;
        UINT Id;

        for (UINT Lane = 0; Lane < Count; Lane++)
        {
            UINT Args[3] = {};
            UINT Folded;

            for (size_t Index = 0; Index < Ordered.size(); Index++)
            {
                const HC_VALUES& Operand = *Ordered[Index];

                Args[Index] = Ir.Resolve(Operand.size() == 1 ? Operand[0] : Operand[Start + Lane]);
            }

            if (FoldDouble(Op, Args, (UINT)Ordered.size(), &Folded))
            {
                Results[Start + Lane] = Folded;
                continue;
            }
            Pending.push_back(Lane);
        }

        if (Pending.empty())
            continue;

        Inst.Op = Op;
        Inst.Width = (UINT)Pending.size();
        Inst.ArgCount = (UCHAR)Ordered.size();
        for (size_t Index = 0; Index < Ordered.size(); Index++)
        {
            const HC_VALUES& Operand = *Ordered[Index];

            Inst.ArgWidth[Index] = (UCHAR)Pending.size();
            for (UINT Lane : Pending)
                Inst.Args.push_back(Operand.size() == 1 ? Operand[0] : Operand[Start + Lane]);
        }

        Id = Emit(Inst);
        for (size_t Index = 0; Index < Pending.size(); Index++)
        {
            UINT Value = Ir.Insts[Id].Result[Index];

            Ir.Values[Value].Wide = HcMakesDouble(Op);
            Results[Start + Pending[Index]] = Value;
        }
    }

    return Results;
}

/* Dot products of doubles are products summed one by one */
UINT
HcLowerer::DoubleDot(
    _In_ const HC_VALUES& A,
    _In_ const HC_VALUES& B)
{
    HC_VALUES Products = Doubles(HcIrDMul, A, B);
    UINT Sum = Products[0];

    for (size_t Index = 1; Index < Products.size(); Index++)
        Sum = Doubles(HcIrDAdd, HC_VALUES{ Sum }, HC_VALUES{ Products[Index] })[0];
    return Sum;
}

/* Conversions to and from double; bools go through float like the reference */
HC_VALUES
HcLowerer::ConvertDouble(
    _In_ const HC_VALUES& Values,
    _In_ HC_BASE From,
    _In_ HC_BASE To)
{
    if (From == To)
        return Values;

    if (From == HcBaseDouble)
    {
        if (To == HcBaseBool)
            return Lanes(HcIrNe, Doubles(HcIrDtoF, Values), HC_VALUES{ Float(0.0f) });
        if (HcIsFloatBase(To))
            return Doubles(HcIrDtoF, Values);
        return Doubles(HcIsSignedBase(To) ? HcIrDtoI : HcIrDtoU, Values);
    }

    if (From == HcBaseBool)
        return Doubles(HcIrFtoD, Lanes(HcIrAnd, Values, HC_VALUES{ Ir.Constant(HC_FLOAT_ONE) }));
    if (HcIsFloatBase(From))
        return Doubles(HcIrFtoD, Values);
    return Doubles(HcIsSignedBase(From) ? HcIrItoD : HcIrUtoD, Values);
}

/* Intrinsics that have a double form; empty when the float path applies */
HC_VALUES
HcLowerer::DoubleIntrinsic(
    _In_ HC_EXPR* Node,
    _In_ std::vector<HC_VALUES>& Args)
{
    HC_VALUES Zero{ Ir.Double(0.0) };

    switch (Node->Intrinsic)
    {
        case HcIntrinsicAbs:
            return Doubles(HcIrDAbs, Args[0]);
        case HcIntrinsicSaturate:
            return Doubles(HcIrDSat, Args[0]);
        case HcIntrinsicMin:
            return Doubles(HcIrDMin, Args[0], Args[1]);
        case HcIntrinsicMax:
            return Doubles(HcIrDMax, Args[0], Args[1]);
        case HcIntrinsicClamp:
            return Doubles(HcIrDMin, Doubles(HcIrDMax, Args[0], Args[1]), Args[2]);
        case HcIntrinsicMad:
            return Doubles(HcIrDAdd, Doubles(HcIrDMul, Args[0], Args[1]), Args[2]);
        case HcIntrinsicFma:
            return Doubles(HcIrDFma, Args[0], Args[1], Args[2]);
        case HcIntrinsicRcp:
            return Doubles(HcIrDRcp, Args[0]);
        case HcIntrinsicSign:
        {
            HC_VALUES Above = Doubles(HcIrDLt, Zero, Args[0]);
            HC_VALUES Below = Doubles(HcIrDLt, Args[0], Zero);

            return Lanes(HcIrIAdd, Lanes(HcIrINeg, Above), Below);
        }
        case HcIntrinsicDot:
            return HC_VALUES{ DoubleDot(Args[0], Args[1]) };
        case HcIntrinsicAny:
            return Doubles(HcIrDNe, HC_VALUES{ DoubleDot(Args[0], Args[0]) }, Zero);
        case HcIntrinsicAll:
        {
            UINT Product = Args[0][0];

            for (size_t Index = 1; Index < Args[0].size(); Index++)
                Product = Doubles(HcIrDMul, HC_VALUES{ Product }, HC_VALUES{ Args[0][Index] })[0];
            return Doubles(HcIrDNe, HC_VALUES{ Product }, Zero);
        }
        case HcIntrinsicAsUint:
            if (Node->Args.size() == 3)
            {
                Store(Node->Args[1], Doubles(HcIrDLo, Args[0]));
                Store(Node->Args[2], Doubles(HcIrDHi, Args[0]));
            }
            return HC_VALUES();
        case HcIntrinsicAsDouble:
            return Doubles(HcIrDMake, Args[0], Args[1]);
        default:
            return HC_VALUES();
    }
}

UINT
HcLowerer::ResourceInst(
    _In_ HC_IR_OP Op,
    _In_ UINT Width,
    _In_ UINT Resource,
    _In_ UINT Sampler,
    _In_ const std::vector<HC_VALUES>& Operands,
    _Out_ HC_VALUES& Results)
{
    HC_IR_INST Inst;
    UINT Id;

    Inst.Op = Op;
    Inst.Width = Width;
    Inst.Resource = Resource;
    Inst.Sampler = Sampler;
    Inst.ArgCount = (UCHAR)Operands.size();
    for (size_t Index = 0; Index < Operands.size(); Index++)
    {
        Inst.ArgWidth[Index] = (UCHAR)Operands[Index].size();
        Inst.Args.insert(Inst.Args.end(), Operands[Index].begin(), Operands[Index].end());
    }

    if (Op >= HcIrStoreIndexable)
        Inst.Flags |= HC_INST_SIDE_EFFECT;

    Id = Emit(Inst);
    Results.clear();
    for (UINT Lane = 0; Lane < Width; Lane++)
        Results.push_back(Ir.Insts[Id].Result[Lane]);
    return Id;
}

/* Environment */

HC_VALUES
HcLowerer::Zeroes(
    _In_ const HC_TYPE* Type)
{
    HC_VALUES Values(HcComponentCount(Type), Ir.Constant(0));

    for (UINT Index = 0; Index < Values.size(); Index++)
    {
        if (HcComponentBase(Type, Index) == HcBaseDouble)
            Values[Index] = Ir.Double(0.0);
    }
    return Values;
}

/* Components nothing wrote; they read as zero but outputs left like this are not written */
HC_VALUES
HcLowerer::Undefined(
    _In_ const HC_TYPE* Type)
{
    HC_VALUES Values;

    if (UndefinedValue == HC_NONE)
        UndefinedValue = Ir.NewValue(HcValueUndef);
    Values.assign(HcComponentCount(Type), UndefinedValue);
    for (UINT Index = 0; Index < Values.size(); Index++)
    {
        if (HcComponentBase(Type, Index) != HcBaseDouble)
            continue;
        if (WideUndefinedValue == HC_NONE)
        {
            WideUndefinedValue = Ir.NewValue(HcValueUndef);
            Ir.Values[WideUndefinedValue].Wide = TRUE;
        }
        Values[Index] = WideUndefinedValue;
    }
    return Values;
}

HC_VALUES&
HcLowerer::Storage(
    _In_ HC_VARIABLE* Variable)
{
    auto Found = State.Env.find(Variable);

    if (Found != State.Env.end())
        return Found->second;

    /* Statics start out with their initializer the first time they are touched */
    HC_VALUES Initial = Zeroes(Variable->Type);

    if (Variable->Init != nullptr && (Variable->Storage & HC_STORE_STATIC))
        Initial = Expr(Variable->Init);

    return State.Env[Variable] = Initial;
}

/* Joins the two states after a branch, making phis or selects for what differs */
VOID
HcLowerer::Merge(
    _In_ UINT Node,
    _In_ UINT Condition,
    _In_ HC_STATE& Then,
    _In_ HC_STATE& Else,
    _In_ BOOL Flat)
{
    HC_ENV Joined;

    if (!Then.Reachable && !Else.Reachable)
    {
        State = Then;
        State.Reachable = FALSE;
        return;
    }

    if (!Then.Reachable)
    {
        State = Else;
        return;
    }

    if (!Else.Reachable)
    {
        State = Then;
        return;
    }

    for (auto& Entry : Then.Env)
    {
        auto Other = Else.Env.find(Entry.first);
        HC_VALUES Values;

        if (Other == Else.Env.end())
            continue;

        Values = Entry.second;
        for (size_t Index = 0; Index < Values.size() && Index < Other->second.size(); Index++)
        {
            UINT Left = Ir.Resolve(Entry.second[Index]);
            UINT Right = Ir.Resolve(Other->second[Index]);

            if (Left == Right)
                continue;

            if (Flat)
            {
                UINT Merged = Op3(HcIrMovc, Condition, Left, Right);
                const HC_IR_VALUE& Info = Ir.Values[Merged];

                if (NoCse && Info.Kind == HcValueInst && Ir.Insts[Info.Inst].Op == HcIrMovc)
                    Ir.Insts[Info.Inst].Flags |= HC_INST_BRANCH_MERGE;
                Values[Index] = Merged;
            }
            else
            {
                HC_IR_PHI Phi;

                Phi.Result = Ir.NewValue(HcValuePhi);
                Ir.Values[Phi.Result].Node = Node;
                Ir.Values[Phi.Result].Wide = Ir.Values[Left].Wide;
                Phi.Inputs.push_back(Left);
                Phi.Inputs.push_back(Right);
                Ir.Nodes[Node].Phis.push_back(Phi);
                Values[Index] = Phi.Result;
            }
        }

        Joined[Entry.first] = Values;
    }

    State.Env = Joined;
    State.Reachable = TRUE;
}

/* Conversions */

UINT
HcLowerer::ConvertScalar(
    _In_ UINT Value,
    _In_ HC_BASE From,
    _In_ HC_BASE To)
{
    BOOL FromFloat = HcIsFloatBase(From);
    BOOL ToFloat = HcIsFloatBase(To);

    if (From == To)
        return Value;

    if (From == HcBaseDouble || To == HcBaseDouble)
        return ConvertDouble(HC_VALUES{ Value }, From, To)[0];

    if (To == HcBaseBool)
    {
        if (FromFloat)
            return Op2(HcIrNe, Value, Float(0.0f));
        return Op2(HcIrINe, Value, Ir.Constant(0));
    }

    if (From == HcBaseBool)
    {
        if (ToFloat)
            return Op2(HcIrAnd, Value, Ir.Constant(HC_FLOAT_ONE));
        return Op2(HcIrAnd, Value, Ir.Constant(1));
    }

    if (FromFloat && ToFloat)
        return Value;

    if (FromFloat)
        return Op1(HcIsSignedBase(To) ? HcIrFtoI : HcIrFtoU, Value);

    if (ToFloat)
    {
        const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Value)];

        if (!HcIsSignedBase(From) && Info.Kind == HcValueInst && Ir.Insts[Info.Inst].Op == HcIrSampleInfo &&
            Ir.Insts[Info.Inst].Aux2 == 0)
        {
            HC_IR_INST Inst = Ir.Insts[Info.Inst];

            Inst.Aux2 = 1;
            return Ir.Insts[Emit(Inst)].Result[0];
        }
        return Op1(HcIsSignedBase(From) ? HcIrItoF : HcIrUtoF, Value);
    }

    return Value;
}

HC_VALUES
HcLowerer::Convert(
    _In_ const HC_VALUES& Values,
    _In_ const HC_TYPE* From,
    _In_ const HC_TYPE* To)
{
    UINT Count = HcComponentCount(To);
    HC_VALUES Result;
    std::vector<std::pair<HC_BASE, HC_BASE>> Kinds;
    BOOL Uniform = TRUE;

    if (To->Shape == HcShapeObject || To->Shape == HcShapeVoid)
        return Values;

    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT Source = Values.size() == 1 ? 0 : Index;

        /* A smaller matrix takes the top left corner of a bigger one */
        if (From->Shape == HcShapeMatrix && To->Shape == HcShapeMatrix && Values.size() != 1)
            Source = (Index / To->Columns) * From->Columns + (Index % To->Columns);
        HC_BASE FromBase = HcComponentBase(From, Source);
        HC_BASE ToBase = HcComponentBase(To, Index);

        if (Source >= Values.size())
            break;
        Result.push_back(Values[Source]);
        Kinds.emplace_back(FromBase, ToBase);
        if (Kinds[0] != Kinds.back())
            Uniform = FALSE;
    }

    /* Convert whole vectors at once so they stay one instruction */
    if (Uniform && !Kinds.empty() && Kinds[0].first != Kinds[0].second)
    {
        HC_BASE FromBase = Kinds[0].first;
        HC_BASE ToBase = Kinds[0].second;
        BOOL FromFloat = HcIsFloatBase(FromBase);
        BOOL ToFloat = HcIsFloatBase(ToBase);

        if (FromBase == HcBaseDouble || ToBase == HcBaseDouble)
            return ConvertDouble(Result, FromBase, ToBase);
        if (ToBase == HcBaseBool)
            return Lanes(FromFloat ? HcIrNe : HcIrINe, Result, HC_VALUES{ FromFloat ? Float(0.0f) : Ir.Constant(0) });
        if (FromBase == HcBaseBool)
            return Lanes(HcIrAnd, Result, HC_VALUES{ Ir.Constant(ToFloat ? HC_FLOAT_ONE : 1) });
        if (FromFloat && !ToFloat)
            return Lanes(HcIsSignedBase(ToBase) ? HcIrFtoI : HcIrFtoU, Result);
        if (!FromFloat && ToFloat && Result.size() == 1)
            return HC_VALUES{ ConvertScalar(Result[0], FromBase, ToBase) };
        if (!FromFloat && ToFloat)
            return Lanes(HcIsSignedBase(FromBase) ? HcIrItoF : HcIrUtoF, Result);
        return Result;
    }

    for (UINT Index = 0; Index < Result.size(); Index++)
        Result[Index] = ConvertScalar(Result[Index], Kinds[Index].first, Kinds[Index].second);
    return Result;
}

/* Resources */

UINT
HcLowerer::ResourceOf(
    _In_ HC_VARIABLE* Variable)
{
    auto Found = ResourceMap.find(Variable);
    HC_IR_RESOURCE Resource;
    const HC_TYPE* Type = Variable->Type;
    UINT Count = 1;

    if (Found != ResourceMap.end())
        return Found->second;

    while (Type->Shape == HcShapeArray)
    {
        Count *= Type->Count;
        Type = Type->Element;
    }

    Resource.Variable = Variable;
    Resource.Name = Variable->Name;
    Resource.Unbounded = Count == 0;
    Resource.Object = Type->Object;
    if (Variable->Storage & HC_STORE_GROUPSHARED)
    {
        Resource.Shared = TRUE;
        Resource.Count = Count;
        Resource.Type = D3D_SIT_UAV_RWSTRUCTURED;
        Resource.Stride = HcComponentCount(Type) * 4;
        Ir.Resources.push_back(Resource);
        ResourceMap[Variable] = (UINT)Ir.Resources.size() - 1;
        return (UINT)Ir.Resources.size() - 1;
    }
    Resource.Inner = Type->Inner;
    Resource.Count = Count;
    Resource.Samples = Type->Samples;
    Resource.Comparison = Type->Object == HcObjectSamplerComparison;

    if (HcIsSamplerObject(Type->Object))
    {
        Resource.Type = D3D_SIT_SAMPLER;
    }
    else
    {
        static const struct
        {
            HC_OBJECT Object;
            D3D_SHADER_INPUT_TYPE Type;
            D3D_SRV_DIMENSION Dimension;
        } Kinds[] = {
            { HcObjectTexture, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2D },
            { HcObjectTexture1D, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE1D },
            { HcObjectTexture1DArray, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE1DARRAY },
            { HcObjectTexture2D, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2D },
            { HcObjectTexture2DArray, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2DARRAY },
            { HcObjectTexture2DMS, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2DMS },
            { HcObjectTexture2DMSArray, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE2DMSARRAY },
            { HcObjectTexture3D, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURE3D },
            { HcObjectTextureCube, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURECUBE },
            { HcObjectTextureCubeArray, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_TEXTURECUBEARRAY },
            { HcObjectBuffer, D3D_SIT_TEXTURE, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectStructuredBuffer, D3D_SIT_STRUCTURED, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectByteAddressBuffer, D3D_SIT_BYTEADDRESS, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectRWTexture1D, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_TEXTURE1D },
            { HcObjectRWTexture1DArray, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_TEXTURE1DARRAY },
            { HcObjectRWTexture2D, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_TEXTURE2D },
            { HcObjectRWTexture2DArray, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_TEXTURE2DARRAY },
            { HcObjectRWTexture3D, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_TEXTURE3D },
            { HcObjectRWBuffer, D3D_SIT_UAV_RWTYPED, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectRWStructuredBuffer, D3D_SIT_UAV_RWSTRUCTURED, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectRWByteAddressBuffer, D3D_SIT_UAV_RWBYTEADDRESS, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectAppendStructuredBuffer, D3D_SIT_UAV_APPEND_STRUCTURED, D3D_SRV_DIMENSION_BUFFER },
            { HcObjectConsumeStructuredBuffer, D3D_SIT_UAV_CONSUME_STRUCTURED, D3D_SRV_DIMENSION_BUFFER },
        };

        for (const auto& Kind : Kinds)
        {
            if (Kind.Object == Type->Object)
            {
                Resource.Type = Kind.Type;
                Resource.Dimension = Kind.Dimension;
                break;
            }
        }

        if (Type->Inner != nullptr && HcIsNumeric(Type->Inner))
        {
            HC_BASE Base = Type->Inner->Base;

            Resource.Components = HcComponentCount(Type->Inner);
            Resource.ReturnType = HcIsSignedBase(Base)      ? D3D_RETURN_TYPE_SINT
                                  : HcIsIntBase(Base)       ? D3D_RETURN_TYPE_UINT
                                  : Base == HcBaseBool      ? D3D_RETURN_TYPE_UINT
                                  : Base == HcBaseDouble    ? D3D_RETURN_TYPE_DOUBLE
                                                            : D3D_RETURN_TYPE_FLOAT;
            if (Type->Inner->Alias != nullptr && Type->Inner->Alias->compare(0, 6, "unorm ") == 0)
                Resource.ReturnType = D3D_RETURN_TYPE_UNORM;
            else if (Type->Inner->Alias != nullptr && Type->Inner->Alias->compare(0, 6, "snorm ") == 0)
                Resource.ReturnType = D3D_RETURN_TYPE_SNORM;
        }

        if (Type->Inner != nullptr && (Resource.Type == D3D_SIT_STRUCTURED || Resource.Type == D3D_SIT_UAV_RWSTRUCTURED ||
                                       Resource.Type == D3D_SIT_UAV_APPEND_STRUCTURED ||
                                       Resource.Type == D3D_SIT_UAV_CONSUME_STRUCTURED))
        {
            Resource.Stride = HcComponentCount(Type->Inner) * 4;
            Resource.ReturnType = D3D_RETURN_TYPE_MIXED;
        }
    }

    Ir.Resources.push_back(Resource);
    ResourceMap[Variable] = (UINT)Ir.Resources.size() - 1;
    return (UINT)Ir.Resources.size() - 1;
}

/* Does a value come from NonUniformResourceIndex, directly or through arithmetic */
BOOL
HcLowerer::IsNonUniform(
    _In_ UINT Value)
{
    std::vector<UINT> Pending{ Value };
    std::set<UINT> Seen;

    while (!Pending.empty())
    {
        UINT Next = Ir.Resolve(Pending.back());

        Pending.pop_back();
        if (!Seen.insert(Next).second || Ir.Values[Next].Kind != HcValueInst)
            continue;

        const HC_IR_INST& Inst = Ir.Insts[Ir.Values[Next].Inst];
        if (Inst.Flags & HC_INST_NONUNIFORM)
            return TRUE;
        Pending.insert(Pending.end(), Inst.Args.begin(), Inst.Args.end());
    }
    return FALSE;
}

std::string
HcArrayElementName(
    _In_ const HC_IR_RESOURCE& Resource,
    _In_ UINT Item)
{
    std::vector<UINT> Sizes;
    std::string Name;
    UINT Rest = Item;

    for (const HC_TYPE* Type = Resource.Variable->Type; Type->Shape == HcShapeArray; Type = Type->Element)
        Sizes.push_back(Type->Count);
    for (size_t Level = Sizes.size(); Level-- > 0;)
    {
        /* An unbounded dimension takes whatever is left */
        UINT Size = Sizes[Level] != 0 ? Sizes[Level] : MAXUINT;

        Name = HcFormat("[%u]", Rest % Size) + Name;
        Rest /= Size;
    }
    return Resource.Name + Name;
}

UINT
HcLowerer::ResourceIndex(
    _In_ HC_EXPR* Object,
    _Out_opt_ UINT* Element)
{
    HC_VALUES Values = Expr(Object);
    UINT Value;

    if (Element != nullptr)
        *Element = 0;
    if (Values.empty())
        return HC_NONE;

    Value = Ir.Resolve(Values[0]);
    if (Ir.Values[Value].Kind != HcValueResource && Ir.Values[Value].Kind != HcValueSampler)
        return HC_NONE;

    if (Element != nullptr)
        *Element = Ir.Values[Value].Offset;

    /* Elements picked at run time share one stand in per index, which instructions turn into an operand */
    if (Ir.Values[Value].Element == 2 && Ir.Values[Value].ArrayIndex != HC_NONE)
    {
        UINT Whole = Ir.Values[Value].Bits;
        UINT Key = 0x80000000u | (Ir.Values[Value].ArrayIndex << 1) | (Ir.Values[Value].NonUniform ? 1u : 0u);
        auto Found = ElementResources.find(std::make_pair(Whole, Key));
        HC_IR_RESOURCE View;

        if (Found != ElementResources.end())
            return Found->second;

        View = Ir.Resources[Whole];
        View.Parent = Whole;
        View.DynamicIndex = Ir.Values[Value].ArrayIndex;
        View.NonUniform = Ir.Values[Value].NonUniform;
        View.Used = FALSE;
        Ir.Resources.push_back(View);
        ElementResources[std::make_pair(Whole, Key)] = (UINT)Ir.Resources.size() - 1;
        return (UINT)Ir.Resources.size() - 1;
    }

    /* Elements picked with a constant index are bindings of their own */
    if (Ir.Values[Value].Element != 0 && Ir.Values[Value].Bits < Ir.Resources.size() &&
        Ir.Resources[Ir.Values[Value].Bits].Count != 1)
    {
        UINT Whole = Ir.Values[Value].Bits;
        UINT Item = Ir.Values[Value].Offset;
        auto Found = ElementResources.find(std::make_pair(Whole, Item));
        HC_IR_RESOURCE Copy;

        if (Found != ElementResources.end())
            return Found->second;

        Copy = Ir.Resources[Whole];
        Copy.Count = 1;
        Copy.ArrayElement = Item;
        Copy.Parent = Whole;
        Copy.Used = FALSE;
        Copy.Name = HcArrayElementName(Ir.Resources[Whole], Item);
        Ir.Resources.push_back(Copy);
        ElementResources[std::make_pair(Whole, Item)] = (UINT)Ir.Resources.size() - 1;
        return (UINT)Ir.Resources.size() - 1;
    }
    return Ir.Values[Value].Bits;
}

/* Expressions */

/* An index the front end can fold by itself, without unrolling or inlining */
static BOOL
HcIsLiteral(
    _In_ const HC_EXPR* Expr)
{
    switch (Expr->Kind)
    {
        case HcExprConstant:
            return TRUE;
        case HcExprVariable:
            return Expr->Variable->HasConstant && (Expr->Variable->Storage & HC_STORE_CONST);
        case HcExprUnary:
        case HcExprBinary:
        case HcExprCast:
        case HcExprConditional:
            for (const HC_EXPR* Arg : Expr->Args)
            {
                if (!HcIsLiteral(Arg))
                    return FALSE;
            }
            return TRUE;
        default:
            return FALSE;
    }
}

static const void*
HcRootOf(
    _In_ HC_EXPR* Expr)
{
    while (Expr->Kind == HcExprMember || Expr->Kind == HcExprSwizzle || Expr->Kind == HcExprIndex)
        Expr = Expr->Args[0];

    if (Expr->Kind == HcExprVariable)
        return Expr->Variable;
    return nullptr;
}

static UINT
HcFieldStart(
    _In_ const HC_STRUCT* Struct,
    _In_ UINT Member)
{
    UINT Start = 0;

    for (UINT Index = 0; Index < Member; Index++)
        Start += HcComponentCount(Struct->Fields[Index].Type);
    return Start;
}

/* Reads of constant buffer variables become buffer values or dynamic loads */
BOOL
HcLowerer::UniformAccess(
    _In_ HC_EXPR* Access,
    _Out_ HC_VALUES& Values)
{
    std::vector<HC_EXPR*> Path;
    HC_EXPR* Walk = Access;
    HC_VARIABLE* Variable;
    const HC_TYPE* Type;
    UINT BufferIndex = HC_NONE;
    UINT Offset;
    UINT Dynamic = HC_NONE;
    UINT Stride = 0;
    std::vector<UINT> Components;

    Values.clear();
    while (Walk->Kind == HcExprMember || Walk->Kind == HcExprSwizzle || Walk->Kind == HcExprIndex)
    {
        Path.push_back(Walk);
        Walk = Walk->Args[0];
    }

    if (Walk->Kind != HcExprVariable || Walk->Variable->Buffer == nullptr)
        return FALSE;

    Variable = Walk->Variable;
    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
    {
        if (Program.Buffers[Index] == Variable->Buffer)
            BufferIndex = Index;
    }

    /* Walk down the path keeping a byte offset and the components still selected */
    Type = Variable->Type;
    Offset = Variable->Offset;
    for (UINT Index = 0; Index < HcComponentCount(Type); Index++)
        Components.push_back(Index);

    /* ConstantBuffer<T> arrays: the leading indices pick the buffer, as a constant or at run time */
    UINT Item = 0;
    UINT ItemValue = HC_NONE;
    size_t Steps = Path.size();
    BOOL Arrayed = Variable->Buffer->Template && Type->Shape == HcShapeArray;

    while (Arrayed && Type->Shape == HcShapeArray)
    {
        if (Steps == 0 || Path[Steps - 1]->Kind != HcExprIndex)
            return FALSE;

        HC_VALUES IndexValue = Expr(Path[--Steps]->Args[1]);
        UINT Size = Type->Count;

        if (ItemValue == HC_NONE && Ir.IsConst(IndexValue[0]))
            Item = Item * Size + Ir.ConstBits(IndexValue[0]);
        else if (ItemValue != HC_NONE)
            ItemValue = Op2(HcIrIAdd, Op2(HcIrIMul, ItemValue, Ir.Constant(Size)), IndexValue[0]);
        else if (Item * Size != 0)
            ItemValue = Op2(HcIrIAdd, Ir.Constant(Item * Size), IndexValue[0]);
        else
            ItemValue = IndexValue[0];
        Type = Type->Element;
    }
    if (Arrayed)
    {
        Components.clear();
        for (UINT Index = 0; Index < HcComponentCount(Type); Index++)
            Components.push_back(Index);
        if (ItemValue != HC_NONE)
            Dynamic = Ir.Constant(0);
    }

    for (size_t Step = Steps; Step-- > 0;)
    {
        HC_EXPR* Node = Path[Step];

        if (Node->Kind == HcExprMember)
        {
            UINT Start = HcFieldStart(Type->Struct, Node->Member);
            UINT Count = HcComponentCount(Node->Type);
            std::vector<UINT> Picked(Components.begin() + Start, Components.begin() + Start + Count);
            UINT Base = HcBufferComponentOffset(Type, Start);

            /* Keep offsets relative to the field so its own layout applies */
            Offset += Base - HcBufferComponentOffset(Node->Type, 0);
            Components.clear();
            for (UINT Index = 0; Index < Count; Index++)
                Components.push_back(Index);
            (VOID)Picked;
            Type = Node->Type;
            continue;
        }

        if (Node->Kind == HcExprSwizzle)
        {
            std::vector<UINT> Picked;

            for (UINT Index = 0; Index < Node->ComponentCount; Index++)
                Picked.push_back(Components[Node->Components[Index]]);
            Components = Picked;
            continue;
        }

        /* Index */
        {
            HC_VALUES IndexValue = Expr(Node->Args[1]);
            UINT Element = HC_NONE;

            if (Ir.IsConst(IndexValue[0]))
                Element = Ir.ConstBits(IndexValue[0]);

            if (Type->Shape == HcShapeArray)
            {
                UINT ElementSize = (HcBufferSize(Type->Element) + 15) & ~15u;
                UINT Count = HcComponentCount(Type->Element);

                if (Element != HC_NONE)
                {
                    Offset += Element * ElementSize;
                }
                else
                {
                    if (Dynamic != HC_NONE)
                    {
                        UINT Scaled = Op2(HcIrIMul, IndexValue[0], Ir.Constant(ElementSize / 16));

                        Dynamic = Op2(HcIrIAdd, Dynamic, Scaled);
                    }
                    else
                    {
                        Dynamic = IndexValue[0];
                        Stride = ElementSize / 16;
                        if (Stride != 1)
                        {
                            Dynamic = Op2(HcIrIMul, Dynamic, Ir.Constant(Stride));
                            Stride = 1;
                        }
                    }
                }

                Components.clear();
                for (UINT Index = 0; Index < Count; Index++)
                    Components.push_back(Index);
                Type = Type->Element;
                continue;
            }

            if (Type->Shape == HcShapeMatrix)
            {
                std::vector<UINT> Picked;

                if (Element == HC_NONE)
                {
                    /* Dynamic row of a matrix: rows are registers only when row major */
                    if (!HcIsRowMajor(Type))
                        return FALSE;
                    Dynamic = Dynamic == HC_NONE ? IndexValue[0] : Op2(HcIrIAdd, Dynamic, IndexValue[0]);
                    for (UINT Column = 0; Column < Type->Columns; Column++)
                        Picked.push_back(Column);
                    Components = Picked;
                    Type = Program.Vector(Type->Base, Type->Columns);
                    continue;
                }

                for (UINT Column = 0; Column < Type->Columns; Column++)
                    Picked.push_back(Element * Type->Columns + Column);
                {
                    const HC_TYPE* Matrix = Type;
                    std::vector<UINT> Offsets;

                    for (UINT Pick : Picked)
                        Offsets.push_back(HcBufferComponentOffset(Matrix, Pick));

                    /* Materialize the row now since the matrix layout does not carry over */
                    for (UINT Pick : Offsets)
                    {
                        Values.push_back(BufferValue(BufferIndex, Offset + Pick, Matrix->Base == HcBaseDouble, Item));
                    }

                    if (Step == 0 && Dynamic == HC_NONE)
                    {
                        HC_VALUES Row = Values;

                        Values.clear();
                        for (UINT Index = 0; Index < Node->Type->Columns; Index++)
                            Values.push_back(Row[Index]);
                        goto Finish;
                    }

                    if (Dynamic != HC_NONE)
                        return FALSE;

                    /* Continue with a swizzle on the row we just produced */
                    HC_VALUES Row = Values;

                    Values.clear();
                    for (size_t Rest = Step; Rest-- > 0;)
                    {
                        HC_EXPR* After = Path[Rest];
                        HC_VALUES Next;

                        if (After->Kind == HcExprSwizzle)
                        {
                            for (UINT Index = 0; Index < After->ComponentCount; Index++)
                                Next.push_back(Row[After->Components[Index]]);
                        }
                        else if (After->Kind == HcExprIndex)
                        {
                            HC_VALUES Inner = Expr(After->Args[1]);

                            if (!Ir.IsConst(Inner[0]))
                            {
                                HC_VALUES Picked2;

                                Picked2.push_back(Row[0]);
                                for (UINT Index = 1; Index < Row.size(); Index++)
                                {
                                    UINT Match = Op2(HcIrIEq, Inner[0], Ir.Constant(Index));

                                    Picked2[0] = Op3(HcIrMovc, Match, Row[Index], Picked2[0]);
                                }
                                Next = Picked2;
                            }
                            else
                            {
                                Next.push_back(Row[Ir.ConstBits(Inner[0])]);
                            }
                        }
                        else
                        {
                            return FALSE;
                        }
                        Row = Next;
                    }
                    Values = Row;
                    goto Finish;
                }
            }

            /* Vector element */
            if (Element != HC_NONE)
            {
                /* The scalar keeps no layout of its own, so its place goes into the offset */
                Offset += HcBufferComponentOffset(Type, Components[std::min<UINT>(Element, (UINT)Components.size() - 1)]);
                Components = std::vector<UINT>{ 0 };
                Type = Program.Scalar(Type->Base);
                continue;
            }

            {
                HC_VALUES Whole;

                for (UINT Component : Components)
                {
                    Whole.push_back(BufferValue(BufferIndex, Offset + HcBufferComponentOffset(Type, Component),
                                                HcComponentBase(Type, Component) == HcBaseDouble, Item));
                }

                if (Dynamic != HC_NONE)
                    return FALSE;

                UINT Picked = Whole[0];
                for (UINT Index = 1; Index < Whole.size(); Index++)
                    Picked = Op3(HcIrMovc, Op2(HcIrIEq, IndexValue[0], Ir.Constant(Index)), Whole[Index], Picked);
                Values.push_back(Picked);
                goto Finish;
            }
        }
    }

    for (UINT Component : Components)
    {
        UINT ByteOffset = Offset + HcBufferComponentOffset(Type, Component);

        if (Dynamic == HC_NONE)
        {
            Values.push_back(BufferValue(BufferIndex, ByteOffset, HcComponentBase(Type, Component) == HcBaseDouble, Item));
        }
        else if (Model.LegacyMajor != 0 && Model.Stage == 'p')
        {
            /* Pixel shaders before shader model 4 cannot index constants; pick among every register the index reaches */
            UINT Registers = (Variable->Offset + Variable->Size + 15) / 16 - ByteOffset / 16;
            UINT Picked = BufferValue(BufferIndex, ByteOffset, FALSE);

            for (UINT Register = 1; Register < Registers; Register++)
            {
                UINT Match = Op2(HcIrIEq, Dynamic, Ir.Constant(Register));

                Picked = Op3(HcIrMovc, Match, BufferValue(BufferIndex, ByteOffset + Register * 16, FALSE), Picked);
            }
            Values.push_back(Picked);
        }
        else
        {
            HC_VALUES Halves;

            /* A double is read as its two halves */
            for (UINT Half = 0; Half < (HcComponentBase(Type, Component) == HcBaseDouble ? 2u : 1u); Half++)
            {
                HC_IR_INST Inst;
                UINT Id;

                Inst.Op = HcIrLoadCb;
                Inst.Width = 1;
                Inst.ArgCount = 1;
                Inst.ArgWidth[0] = 1;
                Inst.Args.push_back(Dynamic);
                if (Arrayed)
                {
                    Inst.ArgCount = 2;
                    Inst.ArgWidth[1] = 1;
                    Inst.Args.push_back(ItemValue != HC_NONE ? ItemValue : Ir.Constant(Item));
                    if (ItemValue != HC_NONE && IsNonUniform(ItemValue))
                        Inst.NonUniform |= HC_INDEX_RESOURCE;
                }
                Inst.Aux = BufferIndex;
                Inst.Aux2 = ByteOffset / 16;
                Inst.Swizzle[0] = (UCHAR)(((ByteOffset + Half * 4) / 4) & 3);
                Id = Emit(Inst);
                Halves.push_back(Ir.Insts[Id].Result[0]);
            }
            if (Halves.size() == 2)
                Values.push_back(Doubles(HcIrDMake, HC_VALUES{ Halves[0] }, HC_VALUES{ Halves[1] })[0]);
            else
                Values.push_back(Halves[0]);
        }
    }

Finish:
    /* Bools live as 0 or 1 in memory and become masks here */
    if (HcComponentBase(Access->Type, 0) == HcBaseBool && HcIsNumeric(Access->Type))
        Values = Lanes(HcIrINe, Values, HC_VALUES{ Ir.Constant(0) });
    else if (!HcIsNumeric(Access->Type))
    {
        for (UINT Index = 0; Index < Values.size(); Index++)
        {
            if (HcComponentBase(Access->Type, Index) == HcBaseBool)
                Values[Index] = Op2(HcIrINe, Values[Index], Ir.Constant(0));
        }
    }

    return TRUE;
}

BOOL
HcLowerer::Place(
    _In_ HC_EXPR* Target,
    _Out_ HC_PLACE& Out)
{
    Out = HC_PLACE();
    Out.Type = Target->Type;

    if (SharedPath(Target, Out))
        return TRUE;
    if (IndexablePath(Target, Out))
        return TRUE;
    Out = HC_PLACE();
    Out.Type = Target->Type;

    switch (Target->Kind)
    {
        case HcExprVariable:
        {
            UINT Count = HcComponentCount(Target->Type);
            std::vector<UINT> All;

            Storage(Target->Variable);
            Out.Root = Target->Variable;
            for (UINT Index = 0; Index < Count; Index++)
                All.push_back(Index);
            Out.Choices.emplace_back(HC_NONE, All);
            return TRUE;
        }

        case HcExprMember:
        {
            HC_PLACE Base;
            UINT Start;
            UINT Count = HcComponentCount(Target->Type);

            if (!Place(Target->Args[0], Base))
                return FALSE;

            if (Base.Resource)
            {
                Out = Base;
                Out.Type = Target->Type;
                Out.ByteOffset += HcFieldStart(Target->Args[0]->Type->Struct, Target->Member) * 4;
                return TRUE;
            }

            Start = HcFieldStart(Target->Args[0]->Type->Struct, Target->Member);
            Out.Root = Base.Root;
            for (auto& Choice : Base.Choices)
                Out.Choices.emplace_back(Choice.first,
                                         std::vector<UINT>(Choice.second.begin() + Start, Choice.second.begin() + Start + Count));
            return TRUE;
        }

        case HcExprSwizzle:
        {
            HC_PLACE Base;

            if (!Place(Target->Args[0], Base))
                return FALSE;

            if (Base.Resource)
            {
                Out = Base;
                Out.Type = Target->Type;
                for (UINT Index = 0; Index < Target->ComponentCount; Index++)
                    Out.Swizzle.push_back(Target->Components[Index]);
                return TRUE;
            }

            Out.Root = Base.Root;
            for (auto& Choice : Base.Choices)
            {
                std::vector<UINT> Picked;

                for (UINT Index = 0; Index < Target->ComponentCount; Index++)
                    Picked.push_back(Choice.second[Target->Components[Index]]);
                Out.Choices.emplace_back(Choice.first, Picked);
            }
            return TRUE;
        }

        case HcExprIndex:
        {
            HC_PLACE Base;
            HC_VALUES Index;
            const HC_TYPE* Container = Target->Args[0]->Type;
            UINT Count = HcComponentCount(Target->Type);
            UINT Limit;
            UINT Step;

            if (!Place(Target->Args[0], Base))
                return FALSE;
            Index = Expr(Target->Args[1]);

            if (Container->Shape == HcShapeArray)
            {
                Limit = Container->Count;
                Step = Count;
            }
            else if (Container->Shape == HcShapeMatrix)
            {
                Limit = Container->Rows;
                Step = Container->Columns;
            }
            else
            {
                Limit = Container->Columns;
                Step = 1;
            }

            Out.Root = Base.Root;
            if (Ir.IsConst(Index[0]))
            {
                UINT Element = Ir.ConstBits(Index[0]);

                if (Element >= Limit)
                    Element = Limit - 1;
                for (auto& Choice : Base.Choices)
                    Out.Choices.emplace_back(Choice.first, std::vector<UINT>(Choice.second.begin() + Element * Step,
                                                                             Choice.second.begin() + Element * Step + Count));
                return TRUE;
            }

            if (Container->Shape == HcShapeArray && Target->Args[0]->Kind == HcExprVariable &&
                IndexableCandidate(Target->Args[0]->Variable))
            {
                WantIndexable.insert(Target->Args[0]->Variable);
            }

            for (auto& Choice : Base.Choices)
            {
                for (UINT Element = 0; Element < Limit; Element++)
                {
                    UINT Match = Op2(HcIrIEq, Index[0], Ir.Constant(Element));

                    if (Choice.first != HC_NONE)
                        Match = Op2(HcIrAnd, Match, Choice.first);
                    Out.Choices.emplace_back(Match, std::vector<UINT>(Choice.second.begin() + Element * Step,
                                                                      Choice.second.begin() + Element * Step + Count));
                }
            }
            return TRUE;
        }

        case HcExprMethod:
            if (Target->Intrinsic != HcMethodIndex)
                return FALSE;
            Out.Resource = TRUE;
            Out.Object = Target->Args[0];
            Out.Address = Expr(Target->Args[1]);
            return TRUE;

        default:
            return FALSE;
    }
}

HC_VALUES
HcLowerer::ReadPlace(
    _In_ const HC_PLACE& Where)
{
    if (Where.Indexable != HC_NONE)
        return IndexRead(Where);

    HC_VALUES& Values = State.Env[Where.Root];
    HC_VALUES Result;

    if (Where.Choices.empty())
        return Result;

    for (UINT Component : Where.Choices.back().second)
        Result.push_back(Values[Component]);

    for (size_t Index = Where.Choices.size() - 1; Index-- > 0;)
    {
        const auto& Choice = Where.Choices[Index];

        for (size_t Lane = 0; Lane < Result.size(); Lane++)
        {
            if (Choice.first == HC_NONE)
                Result[Lane] = Values[Choice.second[Lane]];
            else
                Result[Lane] = Op3(HcIrMovc, Choice.first, Values[Choice.second[Lane]], Result[Lane]);
        }
    }

    return Result;
}

VOID
HcLowerer::WritePlace(
    _In_ const HC_PLACE& Where,
    _In_ const HC_VALUES& Values)
{
    if (Where.Indexable != HC_NONE)
    {
        IndexWrite(Where, Values);
        return;
    }

    if (Where.Memory)
    {
        SharedWrite(Where, Values);
        return;
    }

    if (Where.Resource)
    {
        UINT Element;
        UINT Resource = ResourceIndex(Where.Object, &Element);
        const HC_IR_RESOURCE* Info;
        HC_VALUES Results;
        HC_VALUES Data = Values;

        if (Resource == HC_NONE)
            return;

        Info = &Ir.Resources[Resource];
        if (Info->Type == D3D_SIT_UAV_RWSTRUCTURED)
        {
            HC_VALUES Index{ Where.Address[0] };

            /* Stores write at most four dwords */
            for (UINT Start = 0; Start < Data.size(); Start += 4)
            {
                HC_VALUES Offset{ Ir.Constant(Where.ByteOffset + Start * 4) };
                HC_VALUES Part(Data.begin() + Start, Data.begin() + std::min<size_t>(Data.size(), Start + 4));

                ResourceInst(HcIrStoreStructured, 0, Resource, HC_NONE, { Index, Offset, Part }, Results);
            }
            return;
        }

        if (!Where.Swizzle.empty())
        {
            /* Partial typed stores keep the other components as written by a full store of the element */
            HC_VALUES Full(Info->Components, Ir.Constant(0));

            for (size_t Index = 0; Index < Where.Swizzle.size() && Index < Data.size(); Index++)
                Full[Where.Swizzle[Index]] = Data[Index];
            Data = Full;
        }

        while (Data.size() < 4)
            Data.push_back(Data.empty() ? Ir.Constant(0) : Data.back());
        ResourceInst(HcIrStoreUavTyped, 0, Resource, HC_NONE, { Where.Address, Data }, Results);
        return;
    }

    HC_VALUES& Storage = State.Env[Where.Root];

    for (const auto& Choice : Where.Choices)
    {
        for (size_t Lane = 0; Lane < Choice.second.size() && Lane < Values.size(); Lane++)
        {
            UINT Component = Choice.second[Lane];

            if (Choice.first == HC_NONE)
                Storage[Component] = Values[Lane];
            else
                Storage[Component] = Op3(HcIrMovc, Choice.first, Values[Lane], Storage[Component]);
        }
    }

    HcBindDebugValues(Ir, static_cast<const HC_VARIABLE*>(Where.Root), nullptr, Storage);
}

VOID
HcLowerer::Store(
    _In_ HC_EXPR* Target,
    _In_ const HC_VALUES& Values)
{
    HC_PLACE Where;

    if (Place(Target, Where))
        WritePlace(Where, Values);
}

HC_VALUES
HcLowerer::Select(
    _In_ const HC_VALUES& Condition,
    _In_ const HC_VALUES& Left,
    _In_ const HC_VALUES& Right)
{
    return Lanes(HcIrMovc, Condition, Left, Right);
}

HC_VALUES
HcLowerer::Expr(
    _In_ HC_EXPR* Node)
{
    HC_VALUES Values;
    HcExprScope Scope(Ir, Node);

    if (ExprDepth == 0)
        ExprLocation = Node->Location;
    ExprDepth++;
    Values = ExprNode(Node);
    ExprDepth--;
    return Values;
}

HC_VALUES
HcLowerer::ExprNode(
    _In_ HC_EXPR* Node)
{
    HC_VALUES Values;

    switch (Node->Kind)
    {
        case HcExprConstant:
            for (UINT Index = 0; Index < Node->Value.size(); Index++)
            {
                UINT Bits = Node->Value[Index].Uint;

                if (HcComponentBase(Node->Type, Index) == HcBaseDouble)
                {
                    Values.push_back(Ir.Double(Node->Value[Index].Double));
                    continue;
                }
                if (HcComponentBase(Node->Type, Index) == HcBaseBool)
                    Bits = Bits != 0 ? HC_TRUE : 0;
                Values.push_back(Ir.Constant(Bits));
            }
            if (Values.empty())
                Values.push_back(Ir.Constant(0));
            return Values;

        case HcExprVariable:
        {
            HC_VARIABLE* Variable = Node->Variable;
            const HC_TYPE* Leaf = Variable->Type;
            HC_PLACE Shared;

            while (Leaf->Shape == HcShapeArray)
                Leaf = Leaf->Element;

            if (SharedPath(Node, Shared))
                return SharedRead(Shared);
            if (IndexablePath(Node, Shared))
            {
                HcExprScope Access(Ir, Shared.Element != nullptr ? Shared.Element : Node);

                return IndexRead(Shared);
            }

            if (Leaf->Shape == HcShapeObject && Variable->Kind == HcVarGlobal)
            {
                UINT Value = Ir.NewValue(HcIsSamplerObject(Leaf->Object) ? HcValueSampler : HcValueResource);

                Ir.Values[Value].Bits = ResourceOf(Variable);
                return HC_VALUES{ Value };
            }

            if (Variable->HasConstant && (Variable->Storage & HC_STORE_CONST))
            {
                for (UINT Index = 0; Index < Variable->Constant.size(); Index++)
                {
                    UINT Bits = Variable->Constant[Index].Uint;

                    if (HcComponentBase(Variable->Type, Index) == HcBaseDouble)
                    {
                        Values.push_back(Ir.Double(Variable->Constant[Index].Double));
                        continue;
                    }
                    if (HcComponentBase(Variable->Type, Index) == HcBaseBool)
                        Bits = Bits != 0 ? HC_TRUE : 0;
                    Values.push_back(Ir.Constant(Bits));
                }
                return Values;
            }

            if (Variable->Buffer != nullptr)
            {
                UniformAccess(Node, Values);
                return Values;
            }

            if (Variable == PatchReturn)
            {
                for (UINT Value : Storage(Variable))
                {
                    HC_VALUE_KIND Kind = Ir.Values[Ir.Resolve(Value)].Kind;
                    HC_IR_INST Read;

                    if (Kind != HcValueInst && Kind != HcValuePhi)
                    {
                        Values.push_back(Value);
                        continue;
                    }
                    Read.Op = HcIrMov;
                    Read.ArgCount = 1;
                    Read.ArgWidth[0] = 1;
                    Read.Args.push_back(Value);
                    Read.Flags = HC_INST_OUTPUT_READ;
                    Values.push_back(Ir.Insts[Emit(Read)].Result[0]);
                }
                return Values;
            }

            return Storage(Variable);
        }

        case HcExprMember:
        case HcExprSwizzle:
        case HcExprIndex:
        {
            const void* Root = HcRootOf(Node);
            HC_VALUES Base;
            HC_PLACE Shared;

            if (SharedPath(Node, Shared))
                return SharedRead(Shared);
            if (IndexablePath(Node, Shared))
            {
                HcExprScope Access(Ir, Shared.Element != nullptr ? Shared.Element : Node);

                return IndexRead(Shared);
            }

            if (Root != nullptr && ((HC_VARIABLE*)Root)->Buffer != nullptr && !((HC_VARIABLE*)Root)->HasConstant)
            {
                if (UniformAccess(Node, Values))
                    return Values;
            }

            /* Arrays of resources, indexed over every dimension at once */
            if (Node->Kind == HcExprIndex && Node->Args[0]->Type->Shape == HcShapeArray &&
                HcComponentCount(Node->Type) == 1 && Node->Type->Shape == HcShapeObject)
            {
                std::vector<HC_EXPR*> Steps;
                HC_EXPR* Walk = Node;
                UINT Flat = 0;
                UINT Dynamic = HC_NONE;
                BOOL Constant = TRUE;

                while (Walk->Kind == HcExprIndex && Walk->Args[0]->Type->Shape == HcShapeArray)
                {
                    Steps.push_back(Walk);
                    Walk = Walk->Args[0];
                }

                BOOL Literal = TRUE;
                HC_VALUES Handle = Expr(Walk);
                for (size_t Step = Steps.size(); Step-- > 0;)
                {
                    HC_VALUES Index = Expr(Steps[Step]->Args[1]);

                    UINT Size = Steps[Step]->Args[0]->Type->Count;

                    Literal = Literal && HcIsLiteral(Steps[Step]->Args[1]);
                    if (Dynamic == HC_NONE && Ir.IsConst(Index[0]))
                    {
                        Flat = Flat * Size + Ir.ConstBits(Index[0]);
                        continue;
                    }
                    Constant = FALSE;
                    if (Dynamic != HC_NONE)
                        Dynamic = Op2(HcIrIAdd, Op2(HcIrIMul, Dynamic, Ir.Constant(Size)), Index[0]);
                    else if (Flat != 0)
                        Dynamic = Op2(HcIrIAdd, Ir.Constant(Flat * Size), Index[0]);
                    else
                        Dynamic = Index[0];
                }

                /* Before shader model 5.1 every element is a binding of its own, so loops indexing one unroll */
                if (!(Model.Major == 5 && Model.Minor >= 1))
                {
                    HC_LOOP* Inner = Loops.empty() ? nullptr : Loops.back();
                    HC_STMT* Owner = Inner != nullptr ? Inner->Statement : nullptr;
                    BOOL Forced = Owner != nullptr && Owner->Kind != HcStmtSwitch && !(Owner->Attributes & HC_ATTR_UNROLL) &&
                                  (Inner->Unrolling || (Owner->Attributes & HC_ATTR_LOOP));

                    if (!Literal && Forced && Warned.insert(Owner).second)
                    {
                        Diag.Warning(&Node->Location, 3550, "sampler array index must be a literal expression, forcing loop to unroll");
                        if (!Inner->Unrolling)
                            Diag.Error(&Owner->HeaderLocation, 3531, "can't unroll loops marked with loop attribute");
                    }
                    else if (!Constant && !Forced && Reported.insert(Node).second)
                    {
                        Diag.Error(&Node->Location, 3512, "sampler array index must be a literal expression");
                    }
                }

                UINT Value = Ir.NewValue(Ir.Values[Ir.Resolve(Handle[0])].Kind);

                Ir.Values[Value].Bits = Ir.Values[Ir.Resolve(Handle[0])].Bits;
                Ir.Values[Value].Offset = Constant ? Flat : 0;
                Ir.Values[Value].Element = Constant ? 1 : 0;
                if (!Constant && Model.Major == 5 && Model.Minor >= 1)
                {
                    Ir.Values[Value].Element = 2;
                    Ir.Values[Value].ArrayIndex = Dynamic;
                    Ir.Values[Value].NonUniform = IsNonUniform(Dynamic);
                }
                return HC_VALUES{ Value };
            }

            Base = Expr(Node->Args[0]);
            if (Node->Kind == HcExprMember)
            {
                UINT Start = HcFieldStart(Node->Args[0]->Type->Struct, Node->Member);

                return HC_VALUES(Base.begin() + Start, Base.begin() + Start + HcComponentCount(Node->Type));
            }

            if (Node->Kind == HcExprSwizzle)
            {
                for (UINT Index = 0; Index < Node->ComponentCount; Index++)
                    Values.push_back(Base[Node->Components[Index]]);
                return Values;
            }

            {
                const HC_TYPE* Container = Node->Args[0]->Type;
                HC_VALUES Index = Expr(Node->Args[1]);
                UINT Count = HcComponentCount(Node->Type);
                UINT Limit = Container->Shape == HcShapeArray    ? Container->Count
                             : Container->Shape == HcShapeMatrix ? Container->Rows
                                                                 : Container->Columns;

                if (Ir.IsConst(Index[0]))
                {
                    UINT Element = std::min(Ir.ConstBits(Index[0]), Limit - 1);

                    return HC_VALUES(Base.begin() + Element * Count, Base.begin() + (Element + 1) * Count);
                }

                /* Constant arrays read out of range give zero, like the immediate constant buffer */
                BOOL Constant = Root != nullptr && ((HC_VARIABLE*)Root)->HasConstant;
                UINT First = Constant ? 0 : 1;
                BOOL Direct = Container->Shape == HcShapeArray && Node->Args[0]->Kind == HcExprVariable && Count <= 4;

                if (Constant && Direct)
                {
                    BOOL Folded = TRUE;

                    for (UINT Value : Base)
                    {
                        if (!Ir.IsConst(Value))
                            Folded = FALSE;
                    }
                    if (Folded)
                        return IcbRead(Root, Base, Index[0], Count, Limit);
                }
                if (!Constant && Direct && IndexableCandidate(Root))
                    WantIndexable.insert((HC_VARIABLE*)Root);

                if (Constant)
                    Values.assign(Count, Ir.Constant(0));
                else
                    Values.assign(Base.begin(), Base.begin() + Count);
                for (UINT Element = First; Element < Limit; Element++)
                {
                    UINT Match = Op2(HcIrIEq, Index[0], Ir.Constant(Element));
                    HC_VALUES Candidate(Base.begin() + Element * Count, Base.begin() + (Element + 1) * Count);

                    Values = Select(HC_VALUES{ Match }, Candidate, Values);
                }
                return Values;
            }
        }

        case HcExprCast:
            return Convert(Expr(Node->Args[0]), Node->Args[0]->Type, Node->Type);

        case HcExprConstruct:
            for (HC_EXPR* Arg : Node->Args)
            {
                HC_VALUES Part = Expr(Arg);
                UINT Start = (UINT)Values.size();

                for (UINT Index = 0; Index < Part.size(); Index++)
                {
                    HC_BASE From = HcComponentBase(Arg->Type, Index);
                    HC_BASE To = HcComponentBase(Node->Type, Start + Index);

                    Values.push_back(ConvertScalar(Part[Index], From, To));
                }
            }
            return Values;

        case HcExprUnary:
            return Unary(Node);

        case HcExprBinary:
            return Binary(Node);

        case HcExprAssign:
            return Assign(Node);

        case HcExprConditional:
        {
            HC_VALUES Condition = Expr(Node->Args[0]);
            HC_VALUES Left = Expr(Node->Args[1]);
            HC_VALUES Right = Expr(Node->Args[2]);

            return Select(Condition, Left, Right);
        }

        case HcExprComma:
            Expr(Node->Args[0]);
            return Expr(Node->Args[1]);

        case HcExprCall:
            return Call(Node);

        case HcExprIntrinsic:
            return Intrinsic(Node);

        case HcExprMethod:
            return Method(Node);

        default:
            return Zeroes(Node->Type);
    }
}

HC_VALUES
HcLowerer::BinaryValues(
    _In_ HC_OP Op,
    _In_ HC_BASE Base,
    _In_ const HC_VALUES& Left,
    _In_ const HC_VALUES& Right)
{
    BOOL IsFloat = HcIsFloatBase(Base);
    BOOL Signed = HcIsSignedBase(Base);

    if (Base == HcBaseDouble)
    {
        switch (Op)
        {
            case HcOpAdd:
                return Doubles(HcIrDAdd, Left, Right);
            case HcOpSub:
                return Doubles(HcIrDAdd, Left, Doubles(HcIrDNeg, Right));
            case HcOpMul:
                return Doubles(HcIrDMul, Left, Right);
            case HcOpDiv:
                /* Double division at run time came with d3dcompiler_46; constants still fold */
                if (HcVersion.Number < 46 &&
                    !(std::all_of(Left.begin(), Left.end(), [&](UINT Value) { return Ir.IsConst(Value); }) &&
                      std::all_of(Right.begin(), Right.end(), [&](UINT Value) { return Ir.IsConst(Value); })))
                {
                    Diag.Error(&ExprLocation, 3684, "divide cannot be used with doubles, cast to float first");
                    Failed = TRUE;
                }
                return Doubles(HcIrDDiv, Left, Right);
            case HcOpLess:
                return Doubles(HcIrDLt, Left, Right);
            case HcOpGreater:
                return Doubles(HcIrDLt, Right, Left);
            case HcOpLessEqual:
                return Doubles(HcIrDGe, Right, Left);
            case HcOpGreaterEqual:
                return Doubles(HcIrDGe, Left, Right);
            case HcOpEqual:
                return Doubles(HcIrDEq, Left, Right);
            case HcOpNotEqual:
                return Doubles(HcIrDNe, Left, Right);
            default:
                break;
        }
    }

    switch (Op)
    {
        case HcOpAdd:
            return Lanes(IsFloat ? HcIrAdd : HcIrIAdd, Left, Right);
        case HcOpSub:
            if (IsFloat)
                return Lanes(HcIrAdd, Left, Lanes(HcIrNeg, Right));
            return Lanes(HcIrIAdd, Left, Lanes(HcIrINeg, Right));
        case HcOpMul:
            return Lanes(IsFloat ? HcIrMul : HcIrIMul, Left, Right);
        case HcOpDiv:
            if (IsFloat)
            {
                BOOL Constant = TRUE;
                HC_VALUES Reciprocal;

                /* Division by a constant multiplies by its reciprocal */
                for (UINT Value : Right)
                {
                    if (!Ir.IsConst(Value) || (Ir.ConstBits(Value) & 0x7FFFFFFFu) == 0)
                        Constant = FALSE;
                    else
                        Reciprocal.push_back(Ir.Float(1.0f / HcBitsFloat(Ir.ConstBits(Value))));
                }
                if (Constant && !Right.empty())
                    return Lanes(HcIrMul, Left, Reciprocal);
                return Lanes(HcIrDiv, Left, Right);
            }
            if (!Signed)
                return Lanes(HcIrUDiv, Left, Right);
            {
                HC_VALUES Quotient = Lanes(HcIrUDiv, IntAbs(Left), IntAbs(Right));
                HC_VALUES Sign = Lanes(HcIrILt, Lanes(HcIrXor, Left, Right), HC_VALUES{ Ir.Constant(0) });

                return Select(Sign, Lanes(HcIrINeg, Quotient), Quotient);
            }
        case HcOpMod:
            if (IsFloat)
                return Fmod(Left, Right);
            if (!Signed)
                return Lanes(HcIrURem, Left, Right);
            {
                HC_VALUES Rest = Lanes(HcIrURem, IntAbs(Left), IntAbs(Right));
                HC_VALUES Negative = Lanes(HcIrILt, Left, HC_VALUES{ Ir.Constant(0) });

                return Select(Negative, Lanes(HcIrINeg, Rest), Rest);
            }
        case HcOpShl:
            return Lanes(HcIrIShl, Left, Right);
        case HcOpShr:
            return Lanes(Signed ? HcIrIShr : HcIrUShr, Left, Right);
        case HcOpBitAnd:
        case HcOpLogicalAnd:
            return Lanes(HcIrAnd, Left, Right);
        case HcOpBitOr:
        case HcOpLogicalOr:
            return Lanes(HcIrOr, Left, Right);
        case HcOpBitXor:
            return Lanes(HcIrXor, Left, Right);
        case HcOpLess:
            return Lanes(IsFloat ? HcIrLt : Signed || Base == HcBaseBool ? HcIrILt : HcIrULt, Left, Right);
        case HcOpGreater:
            return Lanes(IsFloat ? HcIrLt : Signed || Base == HcBaseBool ? HcIrILt : HcIrULt, Right, Left);
        case HcOpLessEqual:
            return Lanes(IsFloat ? HcIrGe : Signed || Base == HcBaseBool ? HcIrIGe : HcIrUGe, Right, Left);
        case HcOpGreaterEqual:
            return Lanes(IsFloat ? HcIrGe : Signed || Base == HcBaseBool ? HcIrIGe : HcIrUGe, Left, Right);
        case HcOpEqual:
            return Lanes(IsFloat ? HcIrEq : HcIrIEq, Left, Right);
        case HcOpNotEqual:
            return Lanes(IsFloat ? HcIrNe : HcIrINe, Left, Right);
        default:
            return Left;
    }
}

HC_VALUES
HcLowerer::Binary(
    _In_ HC_EXPR* Node)
{
    HC_VALUES Left = Expr(Node->Args[0]);
    HC_VALUES Right = Expr(Node->Args[1]);
    HC_BASE Base = Node->Args[0]->Type->Base;

    return BinaryValues(Node->Op, Base, Left, Right);
}

HC_VALUES
HcLowerer::IntAbs(
    _In_ const HC_VALUES& Values)
{
    return Lanes(HcIrIMax, Values, Lanes(HcIrINeg, Values));
}

HC_VALUES
HcLowerer::Fmod(
    _In_ const HC_VALUES& Left,
    _In_ const HC_VALUES& Right)
{
    HC_VALUES Quotient = Lanes(HcIrDiv, Left, Right);
    HC_VALUES Positive = Lanes(HcIrGe, Quotient, Lanes(HcIrNeg, Quotient));
    HC_VALUES Fraction = Lanes(HcIrFrc, Lanes(HcIrAbs, Quotient));

    Fraction = Select(Positive, Fraction, Lanes(HcIrNeg, Fraction));
    return Lanes(HcIrMul, Fraction, Right);
}

HC_VALUES
HcLowerer::Unary(
    _In_ HC_EXPR* Node)
{
    HC_VALUES Operand;
    HC_VALUES Result;
    HC_PLACE Where;
    BOOL IsFloat = HcIsFloatBase(Node->Type->Base);

    switch (Node->Op)
    {
        case HcOpNegate:
            Operand = Expr(Node->Args[0]);
            if (Node->Type->Base == HcBaseDouble)
                return Doubles(HcIrDNeg, Operand);
            return Lanes(IsFloat ? HcIrNeg : HcIrINeg, Operand);
        case HcOpNot:
        case HcOpBitNot:
            Operand = Expr(Node->Args[0]);
            return Lanes(HcIrNot, Operand);
        default:
            break;
    }

    if (!Place(Node->Args[0], Where))
        return Zeroes(Node->Type);

    Operand = Where.Resource ? Expr(Node->Args[0]) : ReadPlace(Where);
    if (Node->Type->Base == HcBaseDouble)
    {
        Result = Doubles(HcIrDAdd, Operand,
                         HC_VALUES{ Ir.Double(Node->Op == HcOpPreIncrement || Node->Op == HcOpPostIncrement ? 1.0 : -1.0) });
    }
    else if (IsFloat)
    {
        UINT Step = IsFloat ? Ir.Float(Node->Op == HcOpPreIncrement || Node->Op == HcOpPostIncrement ? 1.0f : -1.0f) : 0;

        Result = Lanes(HcIrAdd, Operand, HC_VALUES{ Step });
    }
    else
    {
        UINT Step = Ir.Constant(Node->Op == HcOpPreIncrement || Node->Op == HcOpPostIncrement ? 1u : 0xFFFFFFFFu);

        Result = Lanes(HcIrIAdd, Operand, HC_VALUES{ Step });
    }

    WritePlace(Where, Result);
    if (Node->Op == HcOpPostIncrement || Node->Op == HcOpPostDecrement)
        return Operand;
    return Result;
}

HC_VALUES
HcLowerer::Assign(
    _In_ HC_EXPR* Node)
{
    HC_VALUES Value = Expr(Node->Args[1]);

    Store(Node->Args[0], Value);
    return Value;
}

HC_VALUES
HcLowerer::Call(
    _In_ HC_EXPR* Node)
{
    CallLocation = Node->Location;
    if (Node->ThisCall)
        return MethodCall(Node);
    return Inline(Node->Function, Node->Args);
}

/* Constant buffer variables that only loops writing tess factors element by element read */
VOID
HcLowerer::FindForkOnly(
    _In_ HC_FUNCTION* Entry,
    _In_ HC_FUNCTION* Patch)
{
    std::set<const HC_VARIABLE*> Inside;
    std::set<const HC_VARIABLE*> Outside;
    std::set<const HC_FUNCTION*> Seen;
    std::function<VOID(HC_STMT*, BOOL)> Walk;
    std::function<VOID(HC_EXPR*, BOOL)> Look;

    /* A loop whose body stores to an output array element picked by its counter */
    auto ForkLoop = [&](HC_STMT* Loop) -> BOOL {
        HC_VARIABLE* Counter;
        BOOL Found = FALSE;
        std::function<VOID(HC_STMT*)> Scan;
        std::function<VOID(HC_EXPR*)> ScanExpr;

        if (Loop->Kind != HcStmtFor || Loop->Init == nullptr || Loop->Init->Kind != HcStmtDecl || Loop->Init->Variables.size() != 1)
            return FALSE;
        Counter = Loop->Init->Variables[0];
        ScanExpr = [&](HC_EXPR* Expr) {
            if (Expr == nullptr)
                return;
            if (Expr->Kind == HcExprAssign && Expr->Args[0]->Kind == HcExprIndex &&
                Expr->Args[0]->Args[1]->Kind == HcExprVariable && Expr->Args[0]->Args[1]->Variable == Counter &&
                Expr->Args[0]->Args[0]->Kind == HcExprMember)
            {
                const HC_EXPR* Base = Expr->Args[0]->Args[0];
                const HC_FIELD& Field = Base->Args[0]->Type->Struct->Fields[Base->Member];
                std::string Name = Field.Semantic.Name;

                for (CHAR& Letter : Name)
                    Letter = (CHAR)toupper((UCHAR)Letter);
                if (Name == "SV_TESSFACTOR" || Name == "SV_INSIDETESSFACTOR")
                    Found = TRUE;
            }
            for (HC_EXPR* Arg : Expr->Args)
                ScanExpr(Arg);
        };
        Scan = [&](HC_STMT* Stmt) {
            if (Stmt == nullptr)
                return;
            ScanExpr(Stmt->Expr);
            ScanExpr(Stmt->Condition);
            ScanExpr(Stmt->Step);
            Scan(Stmt->Init);
            Scan(Stmt->Body);
            Scan(Stmt->Else);
            for (HC_STMT* Child : Stmt->List)
                Scan(Child);
        };
        Scan(Loop->Body);
        return Found;
    };

    Look = [&](HC_EXPR* Expr, BOOL InFork) {
        if (Expr == nullptr)
            return;
        if (Expr->Kind == HcExprVariable && Expr->Variable->Buffer != nullptr)
            (InFork ? Inside : Outside).insert(Expr->Variable);
        if (Expr->Kind == HcExprCall && Expr->Function != nullptr && Seen.insert(Expr->Function).second)
            Walk(Expr->Function->Body, InFork);
        for (HC_EXPR* Arg : Expr->Args)
            Look(Arg, InFork);
    };
    Walk = [&](HC_STMT* Stmt, BOOL InFork) {
        if (Stmt == nullptr)
            return;
        if (!InFork && ForkLoop(Stmt))
            InFork = TRUE;
        Look(Stmt->Expr, InFork);
        Look(Stmt->Condition, InFork);
        Look(Stmt->Step, InFork);
        for (HC_VARIABLE* Variable : Stmt->Variables)
            Look(Variable->Init, InFork);
        Walk(Stmt->Init, InFork);
        Walk(Stmt->Body, InFork);
        Walk(Stmt->Else, InFork);
        for (HC_STMT* Child : Stmt->List)
            Walk(Child, InFork);
    };

    Walk(Entry->Body, FALSE);
    Seen.clear();
    Walk(Patch->Body, FALSE);
    for (const HC_VARIABLE* Variable : Inside)
    {
        if (!Outside.count(Variable))
            Ir.ForkOnly.insert(Variable);
    }
}

/* Type ids: the classes behind each interface variable in slot order, later declarations first */
VOID
HcLowerer::AssignClassTypes(VOID)
{
    std::function<BOOL(HC_STRUCT*, HC_STRUCT*)> Implements = [&](HC_STRUCT* Class, HC_STRUCT* Interface) -> BOOL {
        for (HC_STRUCT* Base : Class->Bases)
        {
            if (Base == Interface || Implements(Base, Interface))
                return TRUE;
        }
        return FALSE;
    };
    UINT Tables = 0;

    for (HC_VARIABLE* Variable : Program.InterfaceVariables)
    {
        const HC_TYPE* Leaf = Variable->Type;
        HC_IR_INTERFACE Info;

        while (Leaf->Shape == HcShapeArray)
            Leaf = Leaf->Element;
        Info.Variable = Variable;
        for (size_t Index = Program.Classes.size(); Index-- > 0;)
        {
            HC_STRUCT* Class = Program.Classes[Index];

            if (!Class->Class || !Implements(Class, Leaf->Struct))
                continue;
            auto Found = std::find(Ir.ClassTypes.begin(), Ir.ClassTypes.end(), Class);

            if (Found == Ir.ClassTypes.end())
            {
                Ir.ClassTypes.push_back(Class);
                Found = Ir.ClassTypes.end() - 1;
            }
            Info.Classes.push_back((UINT)(Found - Ir.ClassTypes.begin()));
        }
        std::sort(Info.Classes.begin(), Info.Classes.end());
        Info.FirstTable = Tables;
        Tables += (UINT)Info.Classes.size();
        Ir.Interfaces.push_back(Info);
    }
}

/* Values that are the same for every invocation: constants and constant buffer data */
BOOL
HcLowerer::IsUniform(
    _In_ UINT Value,
    _In_ UINT Depth)
{
    const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Value)];

    if (Info.Kind == HcValueConst || Info.Kind == HcValueBuffer)
        return TRUE;
    if (Info.Kind != HcValueInst || Depth > 16 || !HcIsLaneOp(Ir.Insts[Info.Inst].Op))
        return FALSE;
    for (UINT Arg : Ir.Insts[Info.Inst].Args)
    {
        if (!IsUniform(Arg, Depth + 1))
            return FALSE;
    }
    return TRUE;
}

/* The members of a class instance reached through this[Slot], read from whichever buffer it points at */
HC_VALUES
HcLowerer::ThisValues(
    _In_ HC_STRUCT* Class,
    _In_ UINT Slot,
    _In_ UINT Index)
{
    const HC_TYPE* Type = Program.StructType(Class);
    UINT Pointer[2];
    HC_VALUES Values;

    for (UINT Component = 0; Component < 2; Component++)
    {
        HC_IR_INST Load;

        Load.Op = HcIrLoadThis;
        Load.Width = 1;
        Load.Aux = Slot;
        Load.Aux2 = Component;
        if (Index != HC_NONE)
        {
            Load.ArgCount = 1;
            Load.ArgWidth[0] = 1;
            Load.Args.push_back(Index);
        }
        Pointer[Component] = Ir.Insts[Emit(Load)].Result[0];
    }

    /* One load per register of the instance */
    Values.assign(HcComponentCount(Type), Ir.Constant(0));
    for (UINT Component = 0; Component < HcComponentCount(Type);)
    {
        UINT Register = HcBufferComponentOffset(Type, Component) / 16;
        std::vector<UINT> Members;
        HC_IR_INST Load;
        UINT Id;

        while (Component < HcComponentCount(Type) && HcBufferComponentOffset(Type, Component) / 16 == Register)
        {
            HC_BASE Base = HcComponentBase(Type, Component);

            if (Base != HcBaseVoid && Base != HcBaseDouble && Members.size() < 4)
                Members.push_back(Component);
            Component++;
        }
        if (Members.empty())
            continue;

        Load.Op = HcIrLoadCbThis;
        Load.Width = (UINT)Members.size();
        Load.ArgCount = 2;
        Load.ArgWidth[0] = 1;
        Load.ArgWidth[1] = 1;
        Load.Args.push_back(Pointer[1]);
        Load.Args.push_back(Pointer[0]);
        Load.Aux2 = Register;
        for (size_t Lane = 0; Lane < Members.size(); Lane++)
            Load.Swizzle[Lane] = (UCHAR)((HcBufferComponentOffset(Type, Members[Lane]) / 4) & 3);
        Id = Emit(Load);
        for (size_t Lane = 0; Lane < Members.size(); Lane++)
        {
            UINT Value = Ir.Insts[Id].Result[Lane];

            if (HcComponentBase(Type, Members[Lane]) == HcBaseBool)
                Value = Op2(HcIrINe, Value, Ir.Constant(0));
            Values[Members[Lane]] = Value;
        }
    }
    return Values;
}

/* Methods of classes inline with this bound to the object; interface methods dispatch on the slot */
HC_VALUES
HcLowerer::MethodCall(
    _In_ HC_EXPR* Node)
{
    HC_EXPR* Object = Node->Args[0];
    std::vector<HC_EXPR*> Args(Node->Args.begin() + 1, Node->Args.end());
    const HC_TYPE* Type = Object->Type;

    if (Type->Shape == HcShapeStruct && Type->Struct->Interface)
        return InterfaceCall(Node, Args);

    HC_VALUES This = Expr(Object);

    return Inline(Node->Function, Args, &This);
}

HC_VALUES
HcLowerer::InterfaceCall(
    _In_ HC_EXPR* Node,
    _In_ std::vector<HC_EXPR*>& Args)
{
    HC_EXPR* Root = Node->Args[0];
    HC_EXPR* IndexExpr = nullptr;
    UINT Interface = HC_NONE;
    UINT Element = 0;
    UINT Dynamic = HC_NONE;
    std::vector<HC_FUNCTION*> Methods;
    std::vector<HC_VALUES> Inputs;
    std::vector<HC_STATE> States;
    std::vector<HC_VALUES> Results;
    HC_STATE Saved;
    UINT Outer = Block;
    UINT NodeId;
    UINT Site;

    if (Root->Kind == HcExprIndex)
    {
        IndexExpr = Root->Args[1];
        Root = Root->Args[0];
    }
    for (UINT Index = 0; Index < Ir.Interfaces.size(); Index++)
    {
        if (Root->Kind == HcExprVariable && Ir.Interfaces[Index].Variable == Root->Variable)
            Interface = Index;
    }
    if (Interface == HC_NONE)
    {
        Diag.Error(&Node->Location, 4532, "interface method calls must name an interface variable");
        Failed = TRUE;
        return Zeroes(Node->Type);
    }

    if (IndexExpr != nullptr)
    {
        HC_VALUES Index = Expr(IndexExpr);

        if (Ir.IsConst(Index[0]))
        {
            Element = std::min(Ir.ConstBits(Index[0]), Ir.Interfaces[Interface].Variable->Size - 1);
        }
        else if (!IsUniform(Index[0], 0))
        {
            /* Before d3dcompiler_47 this message has no number */
            Diag.Error(&Node->Location, HcVersion.Number < 47 ? 0 : 4603, "interface calls cannot be indexed with varying values");
            Failed = TRUE;
            return Zeroes(Node->Type);
        }
        else
        {
            Dynamic = Index[0];
            Ir.Interfaces[Interface].Dynamic = TRUE;
        }
    }
    Ir.Interfaces[Interface].Used = TRUE;

    /* The implementation of each class, in table order */
    for (UINT Class : Ir.Interfaces[Interface].Classes)
    {
        HC_FUNCTION* Match = nullptr;

        for (HC_FUNCTION* Method : Ir.ClassTypes[Class]->Methods)
        {
            BOOL Same = Method->Name == Node->Function->Name && Method->Parameters.size() == Node->Function->Parameters.size();

            for (size_t Index = 0; Same && Index < Method->Parameters.size(); Index++)
            {
                if (!HcSameType(Method->Parameters[Index]->Type, Node->Function->Parameters[Index]->Type))
                    Same = FALSE;
            }
            if (Same && Match == nullptr)
                Match = Method;
        }
        if (Match == nullptr)
        {
            Diag.Error(&Node->Location, 3510, "function '%s' missing implementation", Node->Function->Name.c_str());
            Failed = TRUE;
            return Zeroes(Node->Type);
        }
        Methods.push_back(Match);
    }

    /* Arguments are evaluated once, before the call */
    for (size_t Index = 0; Index < Node->Function->Parameters.size(); Index++)
    {
        HC_VARIABLE* Parameter = Node->Function->Parameters[Index];

        if ((Parameter->Storage & HC_STORE_IN) || !(Parameter->Storage & HC_STORE_OUT))
            Inputs.push_back(Expr(Args[Index]));
        else
            Inputs.push_back(Undefined(Parameter->Type));
    }

    UINT Slot = Ir.Interfaces[Interface].Variable->Offset + Element;

    /* A single class needs no function table */
    if (Methods.size() == 1)
    {
        HC_VALUES This = ThisValues(Ir.ClassTypes[Ir.Interfaces[Interface].Classes[0]], Slot, Dynamic);

        return Inline(Methods[0], Args, &This, &Inputs);
    }

    Site = (UINT)Ir.Interfaces[Interface].Sites.size();
    Ir.Interfaces[Interface].Sites.push_back(Ir.FunctionBodies);
    Ir.FunctionBodies += (UINT)Methods.size();

    NodeId = Ir.NewNode(HcNodeCall);
    Ir.Nodes[NodeId].Inst = Interface;
    Ir.Nodes[NodeId].Edge = Site;
    Ir.Nodes[NodeId].CaseValue = Element;
    Ir.Nodes[NodeId].Condition = Dynamic;
    Ir.Append(Block, NodeId);

    Saved = State;
    for (size_t Index = 0; Index < Methods.size(); Index++)
    {
        UINT Body = Ir.NewBlock();
        HC_VALUES This;

        Ir.Nodes[NodeId].Bodies.push_back(Body);
        Block = Body;
        State = Saved;
        PushCse();
        This = ThisValues(Ir.ClassTypes[Ir.Interfaces[Interface].Classes[Index]], Slot, Dynamic);
        Results.push_back(Inline(Methods[Index], Args, &This, &Inputs));
        PopCse();
        States.push_back(State);
    }
    Block = Outer;

    /* Whatever the bodies leave different meets in phis on the call node */
    auto Join = [&](const std::vector<HC_VALUES*>& Lists) -> HC_VALUES {
        HC_VALUES Joined = *Lists[0];

        for (size_t Lane = 0; Lane < Joined.size(); Lane++)
        {
            BOOL Same = TRUE;

            for (HC_VALUES* List : Lists)
            {
                if (Lane >= List->size() || Ir.Resolve((*List)[Lane]) != Ir.Resolve(Joined[Lane]))
                    Same = FALSE;
            }
            if (Same)
                continue;

            HC_IR_PHI Phi;

            Phi.Result = Ir.NewValue(HcValuePhi);
            Ir.Values[Phi.Result].Node = NodeId;
            Ir.Values[Phi.Result].Wide = Ir.Values[Ir.Resolve(Joined[Lane])].Wide;
            for (HC_VALUES* List : Lists)
                Phi.Inputs.push_back(Lane < List->size() ? Ir.Resolve((*List)[Lane]) : Ir.Resolve(Joined[Lane]));
            Ir.Nodes[NodeId].Phis.push_back(Phi);
            Joined[Lane] = Phi.Result;
        }
        return Joined;
    };

    HC_ENV Joined;

    for (auto& Entry : States[0].Env)
    {
        std::vector<HC_VALUES*> Lists;

        for (HC_STATE& Each : States)
        {
            auto Found = Each.Env.find(Entry.first);

            if (Found != Each.Env.end())
                Lists.push_back(&Found->second);
        }
        if (Lists.size() == States.size())
            Joined[Entry.first] = Join(Lists);
    }

    State.Env = Joined;
    State.Reachable = TRUE;

    std::vector<HC_VALUES*> Returned;

    for (HC_VALUES& Result : Results)
        Returned.push_back(&Result);
    return Join(Returned);
}

HC_VALUES
HcLowerer::Inline(
    _In_ HC_FUNCTION* Function,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_opt_ const HC_VALUES* This,
    _In_opt_ const std::vector<HC_VALUES>* Evaluated)
{
    HC_FRAME Frame;
    HC_VALUES Result;
    std::vector<HC_VALUES> Inputs;
    const void* ReturnedKey;
    const void* ValueKey;

    if (Function->Body == nullptr)
    {
        Diag.Error(&CallLocation, 3510, "function '%s' missing implementation", Function->Name.c_str());
        Failed = TRUE;
        return Zeroes(Function->ReturnType);
    }

    for (HC_FUNCTION* Active : CallStack)
    {
        if (Active == Function)
        {
            HC_LOCATION Where = Function->NameLocation;

            Where.EndLine = Function->CloseLocation.EndLine;
            Where.EndColumn = Function->CloseLocation.EndColumn;
            if (HcVersion.Number <= 42)
                Diag.Error(HcVersion.Number > 36 ? &Where : nullptr, 3500, "'%s': recursive functions not yet implemented",
                           Function->Name.c_str());
            else
                Diag.Error(&Where, 3500, "'%s': recursive functions not allowed in %cs_%u_%u", Function->Name.c_str(), Model.Stage,
                           Model.Major, Model.Minor);
            Ir.Failure = E_NOTIMPL;
            Failed = TRUE;
            return Zeroes(Function->ReturnType);
        }
    }

    /* Arguments are evaluated before the call */
    for (size_t Index = 0; Index < Function->Parameters.size(); Index++)
    {
        HC_VARIABLE* Parameter = Function->Parameters[Index];

        if (Evaluated != nullptr)
        {
            Inputs.push_back((*Evaluated)[Index]);
            continue;
        }
        if ((Parameter->Storage & HC_STORE_IN) || !(Parameter->Storage & HC_STORE_OUT))
        {
            HC_VALUES Value = Expr(Args[Index]);

            if ((Parameter->Storage & HC_STORE_OUT) && !HcSameType(Args[Index]->Type, Parameter->Type))
                Value = Convert(Value, Args[Index]->Type, Parameter->Type);
            Inputs.push_back(Value);
        }
        else
        {
            Inputs.push_back(Undefined(Parameter->Type));
        }
    }

    Keys.push_back(0);
    ReturnedKey = &Keys.back();
    Keys.push_back(0);
    ValueKey = &Keys.back();

    for (size_t Index = 0; Index < Function->Parameters.size(); Index++)
        State.Env[Function->Parameters[Index]] = Inputs[Index];
    if (Function->This != nullptr)
        State.Env[Function->This] = This != nullptr ? *This : Zeroes(Function->This->Type);
    State.Env[ReturnedKey] = HC_VALUES{ Ir.Constant(0) };
    State.Env[ValueKey] = Zeroes(Function->ReturnType);

    Frame.Function = Function;
    Frame.ReturnedKey = ReturnedKey;
    Frame.ValueKey = ValueKey;
    Frame.LoopBase = (UINT)Loops.size();
    Frames.push_back(Frame);
    CallStack.push_back(Function);

    {
        HcCallScope Call(Ir, Function);

        for (HC_VARIABLE* Parameter : Function->Parameters)
            HcBindDebugValues(Ir, Parameter, nullptr, State.Env[Parameter]);
        Statement(Function->Body);
        HcBindDebugValues(Ir, nullptr, Function, State.Env[ValueKey]);
    }

    CallStack.pop_back();
    Frames.pop_back();
    State.Reachable = TRUE;

    Result = State.Env[ValueKey];

    /* Copy out parameters back to the caller's places */
    for (size_t Index = 0; Index < Function->Parameters.size(); Index++)
    {
        HC_VARIABLE* Parameter = Function->Parameters[Index];

        if (Parameter->Storage & HC_STORE_OUT)
        {
            HC_VALUES Value = State.Env[Parameter];

            if (!HcSameType(Args[Index]->Type, Parameter->Type))
                Value = Convert(Value, Parameter->Type, Args[Index]->Type);
            Store(Args[Index], Value);
        }
    }

    for (HC_VARIABLE* Parameter : Function->Parameters)
        State.Env.erase(Parameter);
    if (Function->This != nullptr)
        State.Env.erase(Function->This);
    State.Env.erase(ReturnedKey);
    State.Env.erase(ValueKey);
    return Result;
}

/* Values that cannot be negative, the way pow checks its base */
BOOL
HcLowerer::NonNegative(
    _In_ UINT Value,
    _In_ UINT Depth)
{
    const HC_IR_VALUE* Info;
    const HC_IR_INST* Inst;
    UINT Lane;

    Value = Ir.Resolve(Value);
    Info = &Ir.Values[Value];
    if (Info->Kind == HcValueConst)
        return (Info->Bits & 0x80000000u) == 0 && (Info->Bits & 0x7FFFFFFFu) <= 0x7F800000u;
    if (Info->Kind != HcValueInst || Depth > 32)
        return FALSE;

    Inst = &Ir.Insts[Info->Inst];
    Lane = Info->Lane;
    if (Inst->Saturate)
        return TRUE;

    auto Arg = [&](UINT Operand) -> UINT { return Inst->Args[Ir.ArgStart(*Inst, Operand) + (HcIsLaneOp(Inst->Op) ? Lane : 0)]; };

    switch (Inst->Op)
    {
        case HcIrAbs:
        case HcIrSat:
        case HcIrExp:
        case HcIrSqrt:
        case HcIrRsq:
        case HcIrFrc:
        case HcIrUtoF:
            return TRUE;
        case HcIrMax:
            return NonNegative(Arg(0), Depth + 1) || NonNegative(Arg(1), Depth + 1);
        case HcIrMin:
        case HcIrAdd:
        case HcIrDiv:
            return NonNegative(Arg(0), Depth + 1) && NonNegative(Arg(1), Depth + 1);
        case HcIrMul:
            if (Ir.Resolve(Arg(0)) == Ir.Resolve(Arg(1)))
                return TRUE;
            return NonNegative(Arg(0), Depth + 1) && NonNegative(Arg(1), Depth + 1);
        case HcIrMad:
            if (!NonNegative(Arg(2), Depth + 1))
                return FALSE;
            if (Ir.Resolve(Arg(0)) == Ir.Resolve(Arg(1)))
                return TRUE;
            return NonNegative(Arg(0), Depth + 1) && NonNegative(Arg(1), Depth + 1);
        case HcIrMovc:
            return NonNegative(Arg(1), Depth + 1) && NonNegative(Arg(2), Depth + 1);
        case HcIrDp2:
        case HcIrDp3:
        case HcIrDp4:
            for (UINT Index = 0; Index < Inst->ArgWidth[0]; Index++)
            {
                UINT Left = Inst->Args[Index];
                UINT Right = Inst->Args[Inst->ArgWidth[0] + Index];

                if (Ir.Resolve(Left) == Ir.Resolve(Right))
                    continue;
                if (!NonNegative(Left, Depth + 1) || !NonNegative(Right, Depth + 1))
                    return FALSE;
            }
            return TRUE;
        case HcIrMov:
            return NonNegative(Arg(0), Depth + 1);
        default:
            return FALSE;
    }
}

HC_VALUES
HcLowerer::Pow(
    _In_ const HC_VALUES& Base,
    _In_ const HC_VALUES& Exponent,
    _In_ const HC_LOCATION& Location)
{
    BOOL Constant = TRUE;

    for (UINT Value : Exponent)
    {
        if (!Ir.IsConst(Value))
            Constant = FALSE;
    }

    /* Small whole exponents become multiplies */
    if (Constant)
    {
        float First = HcBitsFloat(Ir.ConstBits(Exponent[0]));
        BOOL Same = TRUE;

        for (UINT Value : Exponent)
        {
            if (Ir.ConstBits(Value) != Ir.ConstBits(Exponent[0]))
                Same = FALSE;
        }

        if (Same && First == 1.0f)
            return Base;
        if (Same && First == 2.0f)
            return Lanes(HcIrMul, Base, Base);
        if (Same && First == 3.0f)
            return Lanes(HcIrMul, Lanes(HcIrMul, Base, Base), Base);
        if (Same && First == 4.0f)
        {
            HC_VALUES Square = Lanes(HcIrMul, Base, Base);

            return Lanes(HcIrMul, Square, Square);
        }
        if (Same && First == 0.5f)
            return Lanes(HcIrSqrt, Base);
    }

    /* The log based expansion only works for bases that are never negative; the optimizer is what checks */
    for (UINT Value : Base)
    {
        /* The warning came with d3dcompiler_40, which gave it at every call and only looked at the base's own op */
        if ((Model.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION) || HcVersion.Number < 40)
            break;
        if (HcVersion.Number == 40 && !NonNegative(Value, 32))
        {
            Diag.Warning(&Location, 3571,
                         "pow(f, e) will not work for negative f, use abs(f) or conditionally handle negative values if you "
                         "expect them");
            break;
        }
        if (!NonNegative(Value, 0))
        {
            if (PowWarnings.insert(std::make_pair(Location.Line, Location.Column)).second)
            {
                Diag.Warning(&Location, 3571,
                             "pow(f, e) will not work for negative f, use abs(f) or conditionally handle negative values if you "
                             "expect them");
            }
            break;
        }
    }

    return Lanes(HcIrExp, Lanes(HcIrMul, Lanes(HcIrLog, Base), Exponent));
}

HC_VALUES
HcLowerer::Arc(
    _In_ HC_INTRINSIC Id,
    _In_ const HC_VALUES& Values)
{
    HC_VALUES One{ Float(1.0f) };
    HC_VALUES Magnitude = Lanes(HcIrAbs, Values);
    HC_VALUES Root = Lanes(HcIrSqrt, Lanes(HcIrAdd, One, Lanes(HcIrNeg, Magnitude)));
    HC_VALUES Poly;
    HC_VALUES Negative;
    HC_VALUES Result;

    /* Polynomial approximation of acos on [0, 1], mirrored for negative inputs */
    Poly = Lanes(HcIrMad, Magnitude, HC_VALUES{ Float(-0.0187292993f) }, HC_VALUES{ Float(0.0742610022f) });
    Poly = Lanes(HcIrMad, Poly, Magnitude, HC_VALUES{ Float(-0.212114394f) });
    Poly = Lanes(HcIrMad, Poly, Magnitude, HC_VALUES{ Float(1.57072878f) });
    Result = Lanes(HcIrMul, Root, Poly);

    Negative = Lanes(HcIrLt, Values, Lanes(HcIrNeg, Values));
    if (Id == HcIntrinsicAcos)
    {
        HC_VALUES Mirror = Lanes(HcIrMad, Result, HC_VALUES{ Float(-2.0f) }, HC_VALUES{ Float(3.14159274f) });

        Mirror = Lanes(HcIrAnd, Negative, Mirror);
        return Lanes(HcIrAdd, Result, Mirror);
    }

    /* asin(x) = pi/2 - acos(|x|) with the sign of x */
    Result = Lanes(HcIrAdd, HC_VALUES{ Float(1.57079637f) }, Lanes(HcIrNeg, Result));
    return Select(Negative, Lanes(HcIrNeg, Result), Result);
}

HC_VALUES
HcLowerer::Atan2(
    _In_ const HC_VALUES& Y,
    _In_ const HC_VALUES& X)
{
    HC_VALUES AbsX = Lanes(HcIrAbs, X);
    HC_VALUES AbsY = Lanes(HcIrAbs, Y);
    HC_VALUES Low = Lanes(HcIrMin, AbsX, AbsY);
    HC_VALUES High = Lanes(HcIrMax, AbsX, AbsY);
    HC_VALUES Ratio = Lanes(HcIrMul, Low, Lanes(HcIrDiv, HC_VALUES{ Float(1.0f) }, High));
    HC_VALUES Square = Lanes(HcIrMul, Ratio, Ratio);
    HC_VALUES Poly;
    HC_VALUES Swap;
    HC_VALUES Result;

    Poly = Lanes(HcIrMad, Square, HC_VALUES{ Float(0.0208350997f) }, HC_VALUES{ Float(-0.0851330012f) });
    Poly = Lanes(HcIrMad, Square, Poly, HC_VALUES{ Float(0.180141002f) });
    Poly = Lanes(HcIrMad, Square, Poly, HC_VALUES{ Float(-0.330299497f) });
    Poly = Lanes(HcIrMad, Square, Poly, HC_VALUES{ Float(0.999866009f) });
    Result = Lanes(HcIrMul, Poly, Ratio);

    Swap = Lanes(HcIrLt, AbsX, AbsY);
    Result = Select(Swap, Lanes(HcIrMad, Result, HC_VALUES{ Float(-2.0f) }, HC_VALUES{ Float(1.57079637f) }),
                    HC_VALUES{ Float(0.0f) });
    Result = Lanes(HcIrAdd, Lanes(HcIrMul, Poly, Ratio), Result);

    Swap = Lanes(HcIrLt, X, Lanes(HcIrNeg, X));
    Result = Lanes(HcIrAdd, Result, Lanes(HcIrAnd, Swap, HC_VALUES{ Float(-3.14159274f) }));
    Result = Lanes(HcIrAbs, Result);
    {
        HC_VALUES Flip = Lanes(HcIrLt, Y, Lanes(HcIrNeg, Y));

        return Select(Flip, Lanes(HcIrNeg, Result), Result);
    }
}

HC_VALUES
HcLowerer::MulIntrinsic(
    _In_ HC_EXPR* Node)
{
    const HC_TYPE* LeftType = Node->Args[0]->Type;
    const HC_TYPE* RightType = Node->Args[1]->Type;
    HC_VALUES Left = Expr(Node->Args[0]);
    HC_VALUES Right = Expr(Node->Args[1]);
    BOOL IsFloat = HcIsFloatBase(Node->Type->Base);
    UINT Rows;
    UINT Inner;
    UINT Columns;
    HC_VALUES Result;

    if (Node->Type->Base == HcBaseDouble && (HcComponentCount(LeftType) == 1 || HcComponentCount(RightType) == 1))
        return Doubles(HcIrDMul, Left, Right);
    if (HcComponentCount(LeftType) == 1 || HcComponentCount(RightType) == 1)
        return Lanes(IsFloat ? HcIrMul : HcIrIMul, Left, Right);

    Rows = LeftType->Shape == HcShapeVector ? 1 : LeftType->Rows;
    Inner = LeftType->Columns;
    Columns = RightType->Shape == HcShapeVector ? 1 : RightType->Columns;

    auto LeftAt = [&](UINT Row, UINT K) -> UINT { return Left[Row * Inner + K]; };
    auto RightAt = [&](UINT K, UINT Column) -> UINT { return Right[K * Columns + Column]; };

    Result.assign(Rows * Columns, HC_NONE);

    if (Node->Type->Base == HcBaseDouble)
    {
        for (UINT Row = 0; Row < Rows; Row++)
        {
            for (UINT Column = 0; Column < Columns; Column++)
            {
                HC_VALUES A;
                HC_VALUES B;

                for (UINT K = 0; K < Inner; K++)
                {
                    A.push_back(LeftAt(Row, K));
                    B.push_back(RightAt(K, Column));
                }
                Result[Row * Columns + Column] = DoubleDot(A, B);
            }
        }
        return Result;
    }

    /* Columns of the right operand that sit in one register become dot products */
    auto Contiguous = [&](const HC_VALUES& Lane) -> BOOL {
        const HC_IR_VALUE& First = Ir.Values[Ir.Resolve(Lane[0])];

        if (First.Kind != HcValueBuffer)
            return FALSE;
        for (UINT Index = 0; Index < Lane.size(); Index++)
        {
            const HC_IR_VALUE& Value = Ir.Values[Ir.Resolve(Lane[Index])];

            if (Value.Kind != HcValueBuffer || Value.Element != First.Element ||
                Value.Offset != First.Offset + Index * 4 || (First.Offset & 15) != 0)
            {
                return FALSE;
            }
        }
        return TRUE;
    };

    if (IsFloat)
    {
        BOOL RightColumns = TRUE;
        BOOL LeftRows = TRUE;

        for (UINT Column = 0; Column < Columns && RightColumns; Column++)
        {
            HC_VALUES Lane;

            for (UINT K = 0; K < Inner; K++)
                Lane.push_back(RightAt(K, Column));
            if (Inner < 2 || !Contiguous(Lane))
                RightColumns = FALSE;
        }

        for (UINT Row = 0; Row < Rows && LeftRows; Row++)
        {
            HC_VALUES Lane;

            for (UINT K = 0; K < Inner; K++)
                Lane.push_back(LeftAt(Row, K));
            if (Inner < 2 || !Contiguous(Lane))
                LeftRows = FALSE;
        }

        if (RightColumns || (LeftRows && Columns == 1))
        {
            for (UINT Row = 0; Row < Rows; Row++)
            {
                for (UINT Column = 0; Column < Columns; Column++)
                {
                    HC_VALUES A;
                    HC_VALUES B;

                    for (UINT K = 0; K < Inner; K++)
                    {
                        A.push_back(LeftAt(Row, K));
                        B.push_back(RightAt(K, Column));
                    }
                    Result[Row * Columns + Column] = Dot(A, B);
                }
            }
            return Result;
        }
    }

    /* Otherwise sum scaled rows of the right operand */
    for (UINT Row = 0; Row < Rows; Row++)
    {
        HC_VALUES Sum;

        for (UINT K = 0; K < Inner; K++)
        {
            HC_VALUES RowValues;
            HC_VALUES Scale{ LeftAt(Row, K) };

            for (UINT Column = 0; Column < Columns; Column++)
                RowValues.push_back(RightAt(K, Column));

            if (K == 0)
                Sum = Lanes(IsFloat ? HcIrMul : HcIrIMul, Scale, RowValues);
            else
                Sum = Lanes(IsFloat ? HcIrMad : HcIrIMad, Scale, RowValues, Sum);
        }

        for (UINT Column = 0; Column < Columns; Column++)
            Result[Row * Columns + Column] = Sum[Column];
    }

    return Result;
}

HC_VALUES
HcLowerer::Intrinsic(
    _In_ HC_EXPR* Node)
{
    std::vector<HC_VALUES> Args;
    HC_BASE Base = Node->Args.empty() ? HcBaseFloat : Node->Args[0]->Type->Base;
    BOOL IsFloat = HcIsFloatBase(Base);
    BOOL Signed = HcIsSignedBase(Base);
    HC_VALUES Result;

    if (Node->Intrinsic == HcIntrinsicMul)
        return MulIntrinsic(Node);
    if (Node->Intrinsic >= HcIntrinsicTex1D && Node->Intrinsic <= HcIntrinsicTexCubeProj)
        return TextureIntrinsic(Node);

    for (size_t Index = 0; Index < Node->Args.size(); Index++)
    {
        BOOL Output = (Node->Intrinsic == HcIntrinsicSinCos && Index > 0) ||
                      ((Node->Intrinsic == HcIntrinsicModf || Node->Intrinsic == HcIntrinsicFrexp) && Index == 1) ||
                      (Node->Intrinsic == HcIntrinsicAsUint && Index > 0);

        if (Node->Intrinsic >= HcIntrinsicInterlockedAdd && Node->Intrinsic <= HcIntrinsicInterlockedXor)
        {
            size_t Values = Node->Intrinsic == HcIntrinsicInterlockedCompareExchange ||
                                    Node->Intrinsic == HcIntrinsicInterlockedCompareStore
                                ? 2
                                : 1;

            Output = Index == 0 || Index > Values;
        }
        Args.push_back(Output ? HC_VALUES() : Expr(Node->Args[Index]));
    }

    if (Base == HcBaseDouble || Node->Intrinsic == HcIntrinsicAsDouble)
    {
        Result = DoubleIntrinsic(Node, Args);
        if (!Result.empty() || Node->Type->Shape == HcShapeVoid)
            return Result;
    }

    /* ps_2_0 and ps_2_b have no derivative instructions, vertex shaders none at all */
    if (Model.LegacyMajor != 0 &&
        (Node->Intrinsic == HcIntrinsicDdx || Node->Intrinsic == HcIntrinsicDdy || Node->Intrinsic == HcIntrinsicFwidth ||
         Node->Intrinsic == HcIntrinsicDdxCoarse || Node->Intrinsic == HcIntrinsicDdyCoarse ||
         Node->Intrinsic == HcIntrinsicDdxFine || Node->Intrinsic == HcIntrinsicDdyFine) &&
        (Model.Stage != 'p' || (Model.LegacyMajor < 3 && Model.LegacyVariant != 'a' && Model.LegacyVariant != 'w')))
    {
        CannotMap(Node->Location);
        return Zeroes(Node->Type);
    }

    switch (Node->Intrinsic)
    {
        case HcIntrinsicAbs:
            return IsFloat ? Lanes(HcIrAbs, Args[0]) : Signed ? IntAbs(Args[0]) : Args[0];
        case HcIntrinsicSaturate:
            return Lanes(HcIrSat, Args[0]);
        case HcIntrinsicMin:
            return Lanes(IsFloat ? HcIrMin : Signed ? HcIrIMin : HcIrUMin, Args[0], Args[1]);
        case HcIntrinsicMax:
            return Lanes(IsFloat ? HcIrMax : Signed ? HcIrIMax : HcIrUMax, Args[0], Args[1]);
        case HcIntrinsicClamp:
            if (IsFloat)
                return Lanes(HcIrMin, Lanes(HcIrMax, Args[0], Args[1]), Args[2]);
            return Lanes(Signed ? HcIrIMin : HcIrUMin, Lanes(Signed ? HcIrIMax : HcIrUMax, Args[0], Args[1]), Args[2]);
        case HcIntrinsicMad:
            return Lanes(IsFloat ? HcIrMad : HcIrIMad, Args[0], Args[1], Args[2]);
        case HcIntrinsicFma:
            return Lanes(HcIrMad, Args[0], Args[1], Args[2]);
        case HcIntrinsicFloor:
            return Lanes(HcIrRoundNi, Args[0]);
        case HcIntrinsicCeil:
            return Lanes(HcIrRoundPi, Args[0]);
        case HcIntrinsicRound:
            return Lanes(HcIrRoundNe, Args[0]);
        case HcIntrinsicTrunc:
            return Lanes(HcIrRoundZ, Args[0]);
        case HcIntrinsicFrac:
            return Lanes(HcIrFrc, Args[0]);
        case HcIntrinsicSqrt:
            return Lanes(HcIrSqrt, Args[0]);
        case HcIntrinsicRsqrt:
            return Lanes(HcIrRsq, Args[0]);
        case HcIntrinsicRcp:
            if (Model.Major >= 5)
                return Lanes(HcIrRcp, Args[0]);
            return Lanes(HcIrDiv, HC_VALUES{ Ir.Float(1.0f) }, Args[0]);
        case HcIntrinsicExp2:
            return Lanes(HcIrExp, Args[0]);
        case HcIntrinsicLog2:
            return Lanes(HcIrLog, Args[0]);
        case HcIntrinsicExp:
            return Lanes(HcIrExp, Lanes(HcIrMul, Args[0], HC_VALUES{ Ir.Float(1.44269502f) }));
        case HcIntrinsicLog:
            return Lanes(HcIrMul, Lanes(HcIrLog, Args[0]), HC_VALUES{ Ir.Float(0.693147182f) });
        case HcIntrinsicLog10:
            return Lanes(HcIrMul, Lanes(HcIrLog, Args[0]), HC_VALUES{ Ir.Float(0.30103001f) });
        case HcIntrinsicPow:
            return Pow(Args[0], Args[1], Node->Location);
        case HcIntrinsicSin:
            return Lanes(HcIrSin, Args[0]);
        case HcIntrinsicCos:
            return Lanes(HcIrCos, Args[0]);
        case HcIntrinsicTan:
            return Lanes(HcIrDiv, Lanes(HcIrSin, Args[0]), Lanes(HcIrCos, Args[0]));
        case HcIntrinsicSinh:
        case HcIntrinsicCosh:
        case HcIntrinsicTanh:
        {
            HC_VALUES Up = Lanes(HcIrExp, Lanes(HcIrMul, Args[0], HC_VALUES{ Ir.Float(1.44269502f) }));
            HC_VALUES Down = Lanes(HcIrExp, Lanes(HcIrMul, Args[0], HC_VALUES{ Ir.Float(-1.44269502f) }));

            if (Node->Intrinsic == HcIntrinsicSinh)
                return Lanes(HcIrMul, Lanes(HcIrAdd, Up, Lanes(HcIrNeg, Down)), HC_VALUES{ Ir.Float(0.5f) });
            if (Node->Intrinsic == HcIntrinsicCosh)
                return Lanes(HcIrMul, Lanes(HcIrAdd, Up, Down), HC_VALUES{ Ir.Float(0.5f) });
            return Lanes(HcIrDiv, Lanes(HcIrAdd, Up, Lanes(HcIrNeg, Down)), Lanes(HcIrAdd, Up, Down));
        }
        case HcIntrinsicAsin:
        case HcIntrinsicAcos:
            return Arc((HC_INTRINSIC)Node->Intrinsic, Args[0]);
        case HcIntrinsicAtan:
            return Atan2(Args[0], HC_VALUES(Args[0].size(), Ir.Float(1.0f)));
        case HcIntrinsicAtan2:
            return Atan2(Args[0], Args[1]);
        case HcIntrinsicDdx:
            return Lanes(HcIrDerivRtx, Args[0]);
        case HcIntrinsicDdy:
            return Lanes(HcIrDerivRty, Args[0]);
        case HcIntrinsicDdxCoarse:
            return Lanes(HcIrDerivRtxCoarse, Args[0]);
        case HcIntrinsicDdyCoarse:
            return Lanes(HcIrDerivRtyCoarse, Args[0]);
        case HcIntrinsicDdxFine:
            return Lanes(HcIrDerivRtxFine, Args[0]);
        case HcIntrinsicDdyFine:
            return Lanes(HcIrDerivRtyFine, Args[0]);
        case HcIntrinsicFwidth:
            return Lanes(HcIrAdd, Lanes(HcIrAbs, Lanes(HcIrDerivRtx, Args[0])), Lanes(HcIrAbs, Lanes(HcIrDerivRty, Args[0])));
        case HcIntrinsicRadians:
            return Lanes(HcIrMul, Args[0], HC_VALUES{ Ir.Float(0.0174532924f) });
        case HcIntrinsicDegrees:
            return Lanes(HcIrMul, Args[0], HC_VALUES{ Ir.Float(57.2957802f) });
        case HcIntrinsicLerp:
            return Lanes(HcIrMad, Args[2], Lanes(HcIrAdd, Args[1], Lanes(HcIrNeg, Args[0])), Args[0]);
        case HcIntrinsicStep:
            return Lanes(HcIrAnd, Lanes(HcIrGe, Args[1], Args[0]), HC_VALUES{ Ir.Constant(HC_FLOAT_ONE) });
        case HcIntrinsicSmoothStep:
        {
            HC_VALUES Range = Lanes(HcIrAdd, Args[1], Lanes(HcIrNeg, Args[0]));
            HC_VALUES T = Lanes(HcIrSat, Lanes(HcIrMul, Lanes(HcIrAdd, Args[2], Lanes(HcIrNeg, Args[0])),
                                               Lanes(HcIrDiv, HC_VALUES{ Ir.Float(1.0f) }, Range)));
            HC_VALUES Shape = Lanes(HcIrMad, T, HC_VALUES{ Ir.Float(-2.0f) }, HC_VALUES{ Ir.Float(3.0f) });

            return Lanes(HcIrMul, Lanes(HcIrMul, T, T), Shape);
        }
        case HcIntrinsicFmod:
            return Fmod(Args[0], Args[1]);
        case HcIntrinsicLdexp:
            return Lanes(HcIrMul, Args[0], Lanes(HcIrExp, Args[1]));
        case HcIntrinsicSign:
            if (IsFloat)
            {
                HC_VALUES Zero{ Ir.Float(0.0f) };
                HC_VALUES Above = Lanes(HcIrLt, Zero, Args[0]);
                HC_VALUES Below = Lanes(HcIrLt, Args[0], Zero);

                return Lanes(HcIrIAdd, Lanes(HcIrINeg, Above), Below);
            }
            {
                HC_VALUES Zero{ Ir.Constant(0) };
                HC_VALUES Above = Lanes(HcIrILt, Zero, Args[0]);
                HC_VALUES Below = Lanes(HcIrILt, Args[0], Zero);

                return Lanes(HcIrIAdd, Lanes(HcIrINeg, Above), Below);
            }
        case HcIntrinsicIsNan:
            return Lanes(HcIrNe, Args[0], Args[0]);
        case HcIntrinsicIsInf:
            return Lanes(HcIrEq, Lanes(HcIrAbs, Args[0]), HC_VALUES{ Ir.Constant(0x7F800000u) });
        case HcIntrinsicIsFinite:
            return Lanes(HcIrLt, Lanes(HcIrAbs, Args[0]), HC_VALUES{ Ir.Constant(0x7F800000u) });
        case HcIntrinsicAny:
        case HcIntrinsicAll:
        {
            HC_VALUES Test = IsFloat ? Lanes(HcIrNe, Args[0], HC_VALUES{ Ir.Float(0.0f) })
                                   : Lanes(HcIrINe, Args[0], HC_VALUES{ Ir.Constant(0) });
            UINT Value = Test[0];

            for (size_t Index = 1; Index < Test.size(); Index++)
                Value = Op2(Node->Intrinsic == HcIntrinsicAny ? HcIrOr : HcIrAnd, Value, Test[Index]);
            return HC_VALUES{ Value };
        }
        case HcIntrinsicDot:
            if (IsFloat)
                return HC_VALUES{ Dot(Args[0], Args[1]) };
            {
                UINT Sum = Op2(HcIrIMul, Args[0][0], Args[1][0]);

                for (size_t Index = 1; Index < Args[0].size(); Index++)
                    Sum = Op3(HcIrIMad, Args[0][Index], Args[1][Index], Sum);
                return HC_VALUES{ Sum };
            }
        case HcIntrinsicLength:
            if (Args[0].size() == 1)
                return Lanes(HcIrAbs, Args[0]);
            return HC_VALUES{ Op1(HcIrSqrt, Dot(Args[0], Args[0])) };
        case HcIntrinsicDistance:
        {
            HC_VALUES Delta = Lanes(HcIrAdd, Args[0], Lanes(HcIrNeg, Args[1]));

            if (Delta.size() == 1)
                return Lanes(HcIrAbs, Delta);
            return HC_VALUES{ Op1(HcIrSqrt, Dot(Delta, Delta)) };
        }
        case HcIntrinsicNormalize:
        {
            UINT Scale = Op1(HcIrRsq, Dot(Args[0], Args[0]));

            return Lanes(HcIrMul, Args[0], HC_VALUES{ Scale });
        }
        case HcIntrinsicCross:
        {
            HC_VALUES A1{ Args[0][2], Args[0][0], Args[0][1] };
            HC_VALUES B1{ Args[1][1], Args[1][2], Args[1][0] };
            HC_VALUES A2{ Args[0][1], Args[0][2], Args[0][0] };
            HC_VALUES B2{ Args[1][2], Args[1][0], Args[1][1] };
            HC_VALUES First = Lanes(HcIrMul, A1, B1);

            return Lanes(HcIrMad, A2, B2, Lanes(HcIrNeg, First));
        }
        case HcIntrinsicReflect:
        {
            UINT Scale = Dot(Args[0], Args[1]);

            Scale = Op2(HcIrAdd, Scale, Scale);
            return Lanes(HcIrMad, Lanes(HcIrNeg, HC_VALUES{ Scale }), Args[1], Args[0]);
        }
        case HcIntrinsicRefract:
        {
            UINT Cosine = Dot(Args[0], Args[1]);
            UINT Eta = Args[2][0];
            UINT K = Op3(HcIrMad, Op1(HcIrNeg, Cosine), Cosine, Float(1.0f));
            UINT Term;
            HC_VALUES Ray;

            K = Op3(HcIrMad, Op1(HcIrNeg, Op2(HcIrMul, Eta, Eta)), K, Float(1.0f));
            Term = Op3(HcIrMad, Eta, Cosine, Op1(HcIrSqrt, K));
            Ray = Lanes(HcIrMad, HC_VALUES{ Eta }, Args[0], Lanes(HcIrMul, HC_VALUES{ Op1(HcIrNeg, Term) }, Args[1]));
            return Lanes(HcIrAnd, HC_VALUES{ Op2(HcIrGe, K, Float(0.0f)) }, Ray);
        }
        case HcIntrinsicFaceForward:
        {
            UINT Facing = Op2(HcIrLt, Dot(Args[1], Args[2]), Float(0.0f));

            return Select(HC_VALUES{ Facing }, Args[0], Lanes(HcIrNeg, Args[0]));
        }
        case HcIntrinsicTranspose:
        {
            const HC_TYPE* Type = Node->Args[0]->Type;

            if (Type->Shape != HcShapeMatrix)
                return Args[0];
            for (UINT Column = 0; Column < Type->Columns; Column++)
            {
                for (UINT Row = 0; Row < Type->Rows; Row++)
                    Result.push_back(Args[0][Row * Type->Columns + Column]);
            }
            return Result;
        }
        case HcIntrinsicDeterminant:
        {
            const HC_TYPE* Type = Node->Args[0]->Type;
            const HC_VALUES& M = Args[0];
            UINT N = Type->Rows;

            if (N == 1)
                return HC_VALUES{ M[0] };
            if (N == 2)
                return HC_VALUES{ Op3(HcIrMad, M[0], M[3], Op1(HcIrNeg, Op2(HcIrMul, M[1], M[2]))) };
            if (N == 3)
            {
                UINT A = Op3(HcIrMad, M[4], M[8], Op1(HcIrNeg, Op2(HcIrMul, M[5], M[7])));
                UINT B = Op3(HcIrMad, M[3], M[8], Op1(HcIrNeg, Op2(HcIrMul, M[5], M[6])));
                UINT C = Op3(HcIrMad, M[3], M[7], Op1(HcIrNeg, Op2(HcIrMul, M[4], M[6])));
                UINT Sum = Op2(HcIrMul, M[0], A);

                Sum = Op3(HcIrMad, Op1(HcIrNeg, M[1]), B, Sum);
                return HC_VALUES{ Op3(HcIrMad, M[2], C, Sum) };
            }
            {
                UINT Sum = HC_NONE;

                for (UINT Column = 0; Column < 4; Column++)
                {
                    UINT Minor[9];
                    UINT Count = 0;
                    UINT A;
                    UINT B;
                    UINT C;
                    UINT Cofactor;

                    for (UINT Row = 1; Row < 4; Row++)
                    {
                        for (UINT Other = 0; Other < 4; Other++)
                        {
                            if (Other != Column)
                                Minor[Count++] = M[Row * 4 + Other];
                        }
                    }

                    A = Op3(HcIrMad, Minor[4], Minor[8], Op1(HcIrNeg, Op2(HcIrMul, Minor[5], Minor[7])));
                    B = Op3(HcIrMad, Minor[3], Minor[8], Op1(HcIrNeg, Op2(HcIrMul, Minor[5], Minor[6])));
                    C = Op3(HcIrMad, Minor[3], Minor[7], Op1(HcIrNeg, Op2(HcIrMul, Minor[4], Minor[6])));
                    Cofactor = Op2(HcIrMul, Minor[0], A);
                    Cofactor = Op3(HcIrMad, Op1(HcIrNeg, Minor[1]), B, Cofactor);
                    Cofactor = Op3(HcIrMad, Minor[2], C, Cofactor);
                    if (Column & 1)
                        Cofactor = Op1(HcIrNeg, Cofactor);
                    Sum = Sum == HC_NONE ? Op2(HcIrMul, M[Column], Cofactor) : Op3(HcIrMad, M[Column], Cofactor, Sum);
                }
                return HC_VALUES{ Sum };
            }
        }
        case HcIntrinsicAsFloat:
        case HcIntrinsicAsInt:
        case HcIntrinsicAsUint:
            return Args[0];
        case HcIntrinsicCountBits:
            return Lanes(HcIrCountBits, Args[0]);
        case HcIntrinsicNonUniformResourceIndex:
        {
            HC_VALUES Marked;

            for (UINT Value : Args[0])
            {
                HC_IR_INST Copy;

                if (Ir.IsConst(Value))
                {
                    Marked.push_back(Value);
                    continue;
                }
                Copy.Op = HcIrMov;
                Copy.ArgCount = 1;
                Copy.ArgWidth[0] = 1;
                Copy.Args.push_back(Value);
                Copy.Flags = HC_INST_NONUNIFORM;
                Marked.push_back(Ir.Insts[Emit(Copy)].Result[0]);
            }
            return Marked;
        }
        case HcIntrinsicMsad4:
        {
            /* Source bytes shifted by 0 to 3 places: (lo >> 8n) | (hi << (32 - 8n)) through bfi */
            UINT Low = Args[1][0];
            UINT High = Args[1][1];
            HC_VALUES Shifted;

            Shifted.push_back(Low);
            for (UINT Step = 1; Step < 4; Step++)
            {
                HC_VALUES Down = Lanes(HcIrUShr, HC_VALUES{ Low }, HC_VALUES{ Ir.Constant(8 * Step) });
                HC_VALUES Width{ Ir.Constant(8 * Step) };
                HC_VALUES Offset{ Ir.Constant(32 - 8 * Step) };
                std::vector<const HC_VALUES*> Operands;
                HC_VALUES Insert{ High };

                Operands = { &Width, &Offset, &Insert, &Down };
                Shifted.push_back(LaneOp(HcIrBfi, Operands)[0]);
            }
            {
                HC_VALUES Reference{ Args[0][0] };
                std::vector<const HC_VALUES*> Operands = { &Reference, &Shifted, &Args[2] };

                return LaneOp(HcIrMsad, Operands);
            }
        }
        case HcIntrinsicFirstBitHigh:
        {
            /* The instruction counts from the top bit; HLSL counts from bit 0 and returns -1 for none */
            HC_VALUES Top = Lanes(Signed ? HcIrFirstBitShi : HcIrFirstBitHi, Args[0]);
            HC_VALUES Index = Lanes(HcIrIAdd, Lanes(HcIrINeg, Top), HC_VALUES{ Ir.Constant(31) });
            HC_VALUES Found = Signed ? Lanes(HcIrINe, Top, HC_VALUES{ Ir.Constant(0xFFFFFFFFu) }) : Args[0];

            return Lanes(HcIrMovc, Found, Index, HC_VALUES{ Ir.Constant(0xFFFFFFFFu) });
        }
        case HcIntrinsicFirstBitLow:
            return Lanes(HcIrFirstBitLo, Args[0]);
        case HcIntrinsicReverseBits:
            return Lanes(HcIrBfRev, Args[0]);
        case HcIntrinsicF32ToF16:
            return Lanes(HcIrF32ToF16, Args[0]);
        case HcIntrinsicF16ToF32:
            return Lanes(HcIrF16ToF32, Args[0]);
        case HcIntrinsicClip:
        {
            HC_VALUES Ignored;
            HC_VALUES Negative;
            UINT Any;

            /* texkill tests every component itself */
            if (Model.LegacyMajor != 0)
            {
                UINT Id = ResourceInst(HcIrDiscard, 0, HC_NONE, HC_NONE, { Args[0] }, Ignored);

                if (Id != HC_NONE)
                    Ir.Insts[Id].Aux = 1;
                return HC_VALUES();
            }

            Negative = Lanes(HcIrLt, Args[0], HC_VALUES{ Ir.Float(0.0f) });
            Any = Negative[0];
            for (size_t Index = 1; Index < Negative.size(); Index++)
                Any = Op2(HcIrOr, Any, Negative[Index]);
            ResourceInst(HcIrDiscard, 0, HC_NONE, HC_NONE, { HC_VALUES{ Any } }, Ignored);
            return HC_VALUES();
        }
        case HcIntrinsicSinCos:
            Store(Node->Args[1], Lanes(HcIrSin, Args[0]));
            Store(Node->Args[2], Lanes(HcIrCos, Args[0]));
            return HC_VALUES();
        case HcIntrinsicModf:
        {
            HC_VALUES Whole = IsFloat ? Lanes(HcIrRoundZ, Args[0]) : Args[0];

            Store(Node->Args[1], Whole);
            if (!IsFloat)
                return HC_VALUES(Args[0].size(), Ir.Constant(0));
            return Lanes(HcIrAdd, Args[0], Lanes(HcIrNeg, Whole));
        }
        case HcIntrinsicFrexp:
        {
            HC_VALUES Exponent = Lanes(HcIrAnd, Args[0], HC_VALUES{ Ir.Constant(0x7F800000u) });
            HC_VALUES Mantissa;
            HC_VALUES Nonzero = Lanes(HcIrNe, Args[0], HC_VALUES{ Ir.Float(0.0f) });

            Exponent = Lanes(HcIrIAdd, Lanes(HcIrUShr, Exponent, HC_VALUES{ Ir.Constant(23) }), HC_VALUES{ Ir.Constant((UINT)-126) });
            Exponent = Lanes(HcIrAnd, Nonzero, Lanes(HcIrItoF, Exponent));
            Store(Node->Args[1], Exponent);
            Mantissa = Lanes(HcIrOr, Lanes(HcIrAnd, Args[0], HC_VALUES{ Ir.Constant(0x807FFFFFu) }),
                             HC_VALUES{ Ir.Constant(0x3F000000u) });
            return Lanes(HcIrAnd, Nonzero, Mantissa);
        }
        case HcIntrinsicLit:
        {
            UINT Diffuse = Args[0][0];
            UINT Specular = Args[1][0];
            UINT Power = Args[2][0];
            UINT Lit = Op2(HcIrMax, Diffuse, Float(0.0f));
            UINT Spec = Op1(HcIrExp, Op2(HcIrMul, Op1(HcIrLog, Op2(HcIrMax, Specular, Float(0.0f))), Power));
            UINT Mask = Op2(HcIrAnd, Op2(HcIrLt, Float(0.0f), Diffuse), Op2(HcIrLt, Float(0.0f), Specular));

            /* Vertex shaders before 4_0 select with arithmetic, so the power stays finite where it is thrown away */
            if (Model.LegacyMajor != 0 && Model.Stage == 'v')
            {
                UINT Scaled = Op2(HcIrMul, Op1(HcIrLog, Op2(HcIrMax, Specular, Float(1.17549435e-38f))), Power);

                Spec = Op1(HcIrExp, Op2(HcIrAnd, Mask, Scaled));
            }
            return HC_VALUES{ Float(1.0f), Lit, Op2(HcIrAnd, Mask, Spec), Float(1.0f) };
        }
        case HcIntrinsicDst:
            return HC_VALUES{ Float(1.0f), Op2(HcIrMul, Args[0][1], Args[1][1]), Args[0][2], Args[1][3] };
        case HcIntrinsicD3DColorToUbyte4:
        {
            HC_VALUES Swapped{ Args[0][2], Args[0][1], Args[0][0], Args[0][3] };

            return Lanes(HcIrFtoI, Lanes(HcIrMul, Swapped, HC_VALUES{ Ir.Float(255.001953f) }));
        }
        case HcIntrinsicInterlockedAdd:
        case HcIntrinsicInterlockedAnd:
        case HcIntrinsicInterlockedCompareExchange:
        case HcIntrinsicInterlockedCompareStore:
        case HcIntrinsicInterlockedExchange:
        case HcIntrinsicInterlockedMax:
        case HcIntrinsicInterlockedMin:
        case HcIntrinsicInterlockedOr:
        case HcIntrinsicInterlockedXor:
        {
            std::vector<HC_VALUES> Operands;
            UINT Values = Node->Intrinsic == HcIntrinsicInterlockedCompareExchange ||
                                  Node->Intrinsic == HcIntrinsicInterlockedCompareStore
                              ? 2
                              : 1;
            BOOL Want = Node->Args.size() > 1 + Values;
            HC_VALUES Old;

            for (UINT Index = 1; Index <= Values; Index++)
                Operands.push_back(Args[Index]);
            Old = Atomic(Node->Intrinsic, Node->Args[0], HC_VALUES(), Operands, Want || Node->Intrinsic == HcIntrinsicInterlockedExchange);
            if (Want && !Old.empty())
                Store(Node->Args.back(), Old);
            return HC_VALUES();
        }
        case HcIntrinsicGetRenderTargetSampleCount:
        case HcIntrinsicGetRenderTargetSamplePosition:
        {
            HC_IR_INST Inst;
            UINT Id;

            /* The rasterizer's sample pattern needs shader model 4.1 */
            if (Model.Major == 4 && Model.Minor == 0)
            {
                Diag.Error(&Node->Location, 4532, "cannot map expression to %s instruction set", HcProfileName(Model).c_str());
                Failed = TRUE;
                return Zeroes(Node->Type);
            }
            Inst.Op = Node->Intrinsic == HcIntrinsicGetRenderTargetSampleCount ? HcIrSampleInfo : HcIrSamplePos;
            Inst.Width = Inst.Op == HcIrSampleInfo ? 1 : 2;
            if (Inst.Op == HcIrSamplePos)
            {
                Inst.ArgCount = 1;
                Inst.ArgWidth[0] = 1;
                Inst.Args.push_back(Args[0][0]);
            }
            Id = Emit(Inst);
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                Result.push_back(Ir.Insts[Id].Result[Lane]);
            return Result;
        }
        case HcIntrinsicAllMemoryBarrier:
        case HcIntrinsicAllMemoryBarrierWithGroupSync:
        case HcIntrinsicDeviceMemoryBarrier:
        case HcIntrinsicDeviceMemoryBarrierWithGroupSync:
        case HcIntrinsicGroupMemoryBarrier:
        case HcIntrinsicGroupMemoryBarrierWithGroupSync:
        {
            HC_IR_INST Inst;
            BOOL Uavs = FALSE;

            /* Outside compute shaders only device memory can be fenced, and only when there are UAVs */
            if (Model.Stage != 'c' && Node->Intrinsic != HcIntrinsicDeviceMemoryBarrier)
            {
                Diag.Error(&Node->Location, 3664, "%s does not support thread synchronization operations",
                           HcProfileName(Model).c_str());
                Failed = TRUE;
                return HC_VALUES();
            }
            for (HC_VARIABLE* Variable : Program.Globals)
            {
                const HC_TYPE* Leaf = Variable->Type;

                while (Leaf->Shape == HcShapeArray)
                    Leaf = Leaf->Element;
                if (Leaf->Shape == HcShapeObject && HcIsWritableObject(Leaf->Object))
                    Uavs = TRUE;
            }
            if (Model.Stage != 'c' && !Uavs)
                return HC_VALUES();

            Inst.Op = HcIrSync;
            Inst.Width = 0;
            Inst.Aux = Node->Intrinsic;
            Inst.Flags = HC_INST_SIDE_EFFECT;
            Emit(Inst);
            return HC_VALUES();
        }
        default:
            Diag.Error(&Node->Location, 4500, "intrinsic is not supported by this compiler yet");
            Failed = TRUE;
            return Zeroes(Node->Type);
    }
}

/* X4532 for an expression a shader model 1 to 3 target has no instruction for */
VOID
HcLowerer::CannotMap(
    _In_ const HC_LOCATION& Location)
{
    if (!MapReported)
        Diag.Error(&Location, 4532, "cannot map expression to %s shader instruction set", Model.Stage == 'v' ? "vertex" : "pixel");
    MapReported = TRUE;
    Failed = TRUE;
    Ir.Failure = E_NOTIMPL;
}

/* Shader models 1 and 2 without dynamic flow control: every pixel shader before 3_0, vs_1_1 and vs_2_0 */
BOOL
HcLowerer::StaticFlowOnly(VOID) const
{
    if (Model.LegacyMajor == 0)
        return FALSE;
    if (Model.Stage == 'p')
        return Model.LegacyMajor < 3;
    return Model.LegacyMajor < 2 || (Model.LegacyMajor == 2 && Model.LegacyVariant == '0');
}

/* tex1D..texCUBEproj sample through a texture made for the sampler; shader model 4 needs the compatibility flag */
HC_VALUES
HcLowerer::TextureIntrinsic(
    _In_ HC_EXPR* Node)
{
    static const struct
    {
        HC_OBJECT Sampler;
        HC_OBJECT Texture;
        D3D_SRV_DIMENSION Dimension;
        UINT Width;
    } Kinds[] = {
        { HcObjectSampler1D, HcObjectTexture1D, D3D_SRV_DIMENSION_TEXTURE1D, 1 },
        { HcObjectSampler2D, HcObjectTexture2D, D3D_SRV_DIMENSION_TEXTURE2D, 2 },
        { HcObjectSampler3D, HcObjectTexture3D, D3D_SRV_DIMENSION_TEXTURE3D, 3 },
        { HcObjectSamplerCube, HcObjectTextureCube, D3D_SRV_DIMENSION_TEXTURECUBE, 3 },
    };
    HC_OBJECT Kind;
    HC_TEXTURE_FORM Form;
    UINT Sampler;
    UINT Texture;
    UINT Width = 2;
    UINT Pick = 1;
    BOOL Legacy = Model.LegacyMajor != 0;
    std::vector<HC_VALUES> Args;
    HC_IR_INST Inst;
    UINT Id;
    HC_VALUES Result;

    HcTextureForm((HC_INTRINSIC)Node->Intrinsic, &Kind, &Form);
    if (!Legacy && !(Model.Flags1 & D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY))
    {
        if (!Dx9Reported)
            Diag.Error(&Node->Location, 3523, "DX9-style intrinsics are disabled when not in dx9 compatibility mode.");
        Dx9Reported = TRUE;
        Failed = TRUE;
        return Zeroes(Node->Type);
    }

    /* What each model can sample: no vertex textures before vs_3_0, only levels there, no levels before ps_3_0 */
    if (Legacy && Model.Stage == 'v' && Model.LegacyMajor < 3)
    {
        if (!Dx9Reported)
            Diag.Error(nullptr, 4545, "%s target does not support texture lookups", HcProfileName(Model).c_str());
        Dx9Reported = TRUE;
        Failed = TRUE;
        return Zeroes(Node->Type);
    }
    if (Legacy && Model.Stage == 'v' && Form != HcTextureLod)
    {
        CannotMap(Node->Location);
        return Zeroes(Node->Type);
    }
    if (Legacy && Model.LegacyMajor < 3 && Form == HcTextureLod && Model.LegacyVariant != 'w')
    {
        if (!MapReported)
            Diag.Error(&Node->Location, 4532, "texlod not supported on this target");
        MapReported = TRUE;
        Failed = TRUE;
        Ir.Failure = E_NOTIMPL;
        return Zeroes(Node->Type);
    }
    if (Legacy && Model.LegacyMajor < 3 && Model.LegacyVariant == '0' &&
        (Form == HcTextureGrad || Node->Args.size() == 4))
    {
        HC_LOCATION Where = Node->Location;

        /* The assembler's validation turns these down, at the start of the call */
        Where.EndLine = Where.Line;
        Where.EndColumn = Where.Column;
        Diag.Error(&Where, 5190, "Instruction not supported by version %s pixel shader.", HcProfileName(Model).c_str());
        Failed = TRUE;
        Ir.Failure = (HRESULT)0x88760B59L;
        return Zeroes(Node->Type);
    }

    Sampler = ResourceIndex(Node->Args[0], nullptr);
    if (Sampler == HC_NONE)
    {
        Diag.Error(&Node->Location, 4500, "resource objects must be global variables");
        Failed = TRUE;
        return Zeroes(Node->Type);
    }
    for (UINT Index = 0; Index < ARRAYSIZE(Kinds); Index++)
    {
        if (Kinds[Index].Sampler == Kind)
            Pick = Index;
    }
    Width = Kinds[Pick].Width;
    for (size_t Index = 1; Index < Node->Args.size(); Index++)
        Args.push_back(Expr(Node->Args[Index]));

    /* One texture binding per sampler and dimension, named like the sampler */
    auto Found = SamplerTextures.find(std::make_pair(Sampler, Pick));
    if (Found == SamplerTextures.end())
    {
        HC_IR_RESOURCE Made = Ir.Resources[Sampler];

        Made.Type = D3D_SIT_TEXTURE;
        Made.Object = Kinds[Pick].Texture;
        Made.Dimension = Kinds[Pick].Dimension;
        Made.ReturnType = D3D_RETURN_TYPE_FLOAT;
        Made.Components = 4;
        Made.Comparison = FALSE;
        Ir.Resources.push_back(Made);
        Texture = (UINT)Ir.Resources.size() - 1;
        SamplerTextures[std::make_pair(Sampler, Pick)] = Texture;
    }
    else
    {
        Texture = Found->second;
    }
    Ir.Resources[Texture].Used = TRUE;
    Ir.Resources[Sampler].Used = TRUE;

    auto Coordinates = [&](const HC_VALUES& Values, UINT Count) -> HC_VALUES {
        HC_VALUES Out;

        for (UINT Lane = 0; Lane < Count; Lane++)
            Out.push_back(Values[std::min<size_t>(Lane, Values.size() - 1)]);
        return Out;
    };

    Inst.Width = 4;
    Inst.Resource = Texture;
    Inst.Sampler = Sampler;
    switch (Form)
    {
        case HcTextureBias:
        case HcTextureLod:
            /* Shader model 3 reads the level from .w of the coordinate register itself */
            Inst.Op = Form == HcTextureBias ? HcIrSampleB : HcIrSampleL;
            Args.push_back(HC_VALUES{ Args[0][3] });
            Args[0] = Coordinates(Args[0], Legacy ? 4 : Width);
            break;
        case HcTextureProj:
            Inst.Op = HcIrSample;
            if (Legacy)
            {
                /* Marks the sample as projected for the shader model 2 and 3 translation */
                Inst.Aux = 1;
                break;
            }
            {
                HC_VALUES Divided;

                for (UINT Lane = 0; Lane < Width; Lane++)
                    Divided.push_back(Op2(HcIrDiv, Args[0][Lane], Args[0][3]));
                Args[0] = Divided;
            }
            break;
        default:
            Inst.Op = Args.size() == 3 ? HcIrSampleD : HcIrSample;
            for (HC_VALUES& Values : Args)
                Values = Coordinates(Values, Width);
            break;
    }

    Inst.ArgCount = (UCHAR)Args.size();
    for (size_t Index = 0; Index < Args.size(); Index++)
    {
        Inst.ArgWidth[Index] = (UCHAR)Args[Index].size();
        Inst.Args.insert(Inst.Args.end(), Args[Index].begin(), Args[Index].end());
    }
    Id = Emit(Inst);
    for (UINT Lane = 0; Lane < 4; Lane++)
        Result.push_back(Ir.Insts[Id].Result[Lane]);
    return Result;
}

HC_VALUES
HcLowerer::Method(
    _In_ HC_EXPR* Node)
{
    UINT Element;
    UINT Resource;
    UINT Sampler = HC_NONE;
    std::vector<HC_VALUES> Args;
    HC_VALUES Results;
    HC_IR_RESOURCE* Info;
    UINT Coordinates;
    UINT Count;
    UINT Id;
    BOOL HasOffset = FALSE;
    INT Offsets[3] = {};

    /* Control points of a patch are plain values per point */
    if (Node->Args[0]->Type->Shape == HcShapeObject &&
        (Node->Args[0]->Type->Object == HcObjectInputPatch || Node->Args[0]->Type->Object == HcObjectOutputPatch))
    {
        HC_VALUES Points = Expr(Node->Args[0]);
        HC_VALUES Index = Expr(Node->Args[1]);
        UINT Each = HcComponentCount(Node->Type);
        UINT Total = Each != 0 ? (UINT)Points.size() / Each : 0;
        HC_VALUES Picked;

        if (Total == 0)
            return Zeroes(Node->Type);
        if (Ir.IsConst(Index[0]))
        {
            UINT Point = std::min(Ir.ConstBits(Index[0]), Total - 1);

            return HC_VALUES(Points.begin() + Point * Each, Points.begin() + (Point + 1) * Each);
        }

        /* A point picked at run time is read through a relative index */
        for (UINT Lane = 0; Lane < Each; Lane++)
            Picked.push_back(RelativePoint(Points[Lane], Index[0]));
        return Picked;
    }

    /* Stream output of geometry shaders */
    if (Node->Args[0]->Type->Shape == HcShapeObject && Node->Args[0]->Type->Object >= HcObjectPointStream &&
        Node->Args[0]->Type->Object <= HcObjectTriangleStream)
    {
        HC_IR_INST Inst;

        if (Node->Intrinsic == HcMethodAppend)
        {
            HC_VALUES Vertex = Expr(Node->Args[1]);

            Inst.Op = HcIrEmit;
            Inst.ArgCount = 1;
            Inst.ArgWidth[0] = (UCHAR)std::min<size_t>(Vertex.size(), 255);
            Inst.Args = Vertex;
        }
        else
        {
            Inst.Op = HcIrCut;
        }
        Inst.Width = 0;
        Inst.Flags = HC_INST_SIDE_EFFECT;
        Emit(Inst);
        return HC_VALUES();
    }

    Resource = ResourceIndex(Node->Args[0], &Element);
    if (Resource == HC_NONE)
    {
        Diag.Error(&Node->Location, 4500, "resource objects must be global variables");
        Failed = TRUE;
        return Zeroes(Node->Type);
    }

    Info = &Ir.Resources[Resource];
    Coordinates = HcObjectCoordinates(Info->Object);
    Count = Node->Type != nullptr && Node->Type->Shape != HcShapeVoid ? HcComponentCount(Node->Type) : 0;

    /* Shader models 1 to 3 only sample */
    if (Model.LegacyMajor != 0 && Node->Intrinsic != HcMethodSample && Node->Intrinsic != HcMethodSampleBias &&
        Node->Intrinsic != HcMethodSampleGrad && Node->Intrinsic != HcMethodSampleLevel)
    {
        CannotMap(Node->Location);
        return Zeroes(Node->Type);
    }

    for (size_t Index = 1; Index < Node->Args.size(); Index++)
    {
        HC_EXPR* Arg = Node->Args[Index];

        if (Arg->Type->Shape == HcShapeObject)
        {
            Sampler = ResourceIndex(Arg, nullptr);
            continue;
        }
        if (Arg->LValue && Node->Intrinsic == HcMethodGetDimensions)
        {
            Args.push_back(HC_VALUES());
            continue;
        }
        Args.push_back(Expr(Arg));
    }

    auto TakeOffset = [&](size_t Position) {
        if (Args.size() > Position)
        {
            HasOffset = TRUE;
            for (size_t Lane = 0; Lane < Args[Position].size() && Lane < 3; Lane++)
            {
                if (!Ir.IsConst(Args[Position][Lane]))
                {
                    Diag.Error(&Node->Location, 4000, "texture offsets must be literal values");
                    Failed = TRUE;
                    return;
                }
                Offsets[Lane] = (INT)Ir.ConstBits(Args[Position][Lane]);
            }
            Args.resize(Position);
        }
    };

    UINT FinishAux = 0;
    auto Finish = [&](HC_IR_OP Op, UINT Width) -> HC_VALUES {
        HC_IR_INST Inst;
        UINT Inst2;
        HC_VALUES Out;

        Inst.Op = Op;
        Inst.Aux = FinishAux;
        Inst.Width = Width;
        Inst.Resource = Resource;
        Inst.Sampler = Sampler;
        Inst.Offsets[0] = Offsets[0];
        Inst.Offsets[1] = Offsets[1];
        Inst.Offsets[2] = Offsets[2];
        /* An offset argument is encoded even when it is zero */
        if (HasOffset && Op != HcIrResInfo && Op != HcIrBufInfo)
            Inst.Aux2 |= 0x80000000u;
        Inst.ArgCount = (UCHAR)Args.size();
        for (size_t Index = 0; Index < Args.size(); Index++)
        {
            Inst.ArgWidth[Index] = (UCHAR)Args[Index].size();
            Inst.Args.insert(Inst.Args.end(), Args[Index].begin(), Args[Index].end());
        }
        if (Op >= HcIrStoreIndexable)
            Inst.Flags |= HC_INST_SIDE_EFFECT;
        if (HcIsUavType(Ir.Resources[Resource].Type))
            Inst.Flags |= HC_INST_VOLATILE;
        Inst2 = Emit(Inst);
        for (UINT Lane = 0; Lane < Width; Lane++)
            Out.push_back(Ir.Insts[Inst2].Result[Lane]);
        return Out;
    };

    /* Evaluating the arguments may have grown the resource table */
    Info = &Ir.Resources[Resource];
    Info->Used = TRUE;
    if (Sampler != HC_NONE)
        Ir.Resources[Sampler].Used = TRUE;
    (VOID)Element;

    switch (Node->Intrinsic)
    {
        case HcMethodSample:
            TakeOffset(1);
            Results = Finish(HcIrSample, 4);
            break;
        case HcMethodSampleBias:
            TakeOffset(2);
            Results = Finish(HcIrSampleB, 4);
            break;
        case HcMethodSampleLevel:
            TakeOffset(2);
            Results = Finish(HcIrSampleL, 4);
            break;
        case HcMethodSampleGrad:
            TakeOffset(3);
            Results = Finish(HcIrSampleD, 4);
            break;
        case HcMethodSampleCmp:
            TakeOffset(2);
            Results = Finish(HcIrSampleC, 1);
            return Results;
        case HcMethodSampleCmpLevelZero:
            TakeOffset(2);
            Results = Finish(HcIrSampleCLz, 1);
            return Results;
        case HcMethodGather:
        case HcMethodGatherRed:
        case HcMethodGatherGreen:
        case HcMethodGatherBlue:
        case HcMethodGatherAlpha:
            /* The channel gather reads ends up as the sampler operand's component */
            FinishAux = Node->Intrinsic == HcMethodGather ? 0 : Node->Intrinsic - HcMethodGatherRed;
            TakeOffset(1);
            Results = Finish(HcIrGather4, 4);
            return Results;
        case HcMethodGatherCmp:
        case HcMethodGatherCmpRed:
        case HcMethodGatherCmpGreen:
        case HcMethodGatherCmpBlue:
        case HcMethodGatherCmpAlpha:
            FinishAux = Node->Intrinsic == HcMethodGatherCmp ? 0 : Node->Intrinsic - HcMethodGatherCmpRed;
            TakeOffset(2);
            Results = Finish(HcIrGather4C, 4);
            return Results;
        case HcMethodGetSamplePosition:
            Results = Finish(HcIrSamplePos, 2);
            return Results;
        case HcMethodCalculateLevelOfDetail:
        case HcMethodCalculateLevelOfDetailUnclamped:
        {
            HC_VALUES Lod = Finish(HcIrLod, 2);

            return HC_VALUES{ Lod[Node->Intrinsic == HcMethodCalculateLevelOfDetail ? 0 : 1] };
        }
        case HcMethodLoad:
        case HcMethodIndex:
            if (Info->Type == D3D_SIT_TEXTURE && Info->Dimension != D3D_SRV_DIMENSION_BUFFER)
            {
                BOOL Multisample = Info->Object == HcObjectTexture2DMS || Info->Object == HcObjectTexture2DMSArray;
                HC_VALUES Address = Args[0];

                if (Node->Intrinsic == HcMethodIndex)
                {
                    /* tex[uv] reads mip 0 */
                    Address.push_back(Ir.Constant(0));
                    Args[0] = Address;
                }

                if (Multisample)
                {
                    TakeOffset(2);
                    while (Args[0].size() < 4)
                        Args[0].push_back(Ir.Constant(0));
                    Results = Finish(HcIrLdMs, 4);
                    break;
                }

                TakeOffset(1);
                {
                    HC_VALUES Full;
                    UINT Mip = Args[0].back();

                    for (UINT Lane = 0; Lane < Coordinates; Lane++)
                        Full.push_back(Args[0][Lane]);
                    while (Full.size() < 3)
                        Full.push_back(Mip);
                    Full.push_back(Mip);
                    Args[0] = Full;
                }
                Results = Finish(HcIrLd, 4);
                break;
            }
            if (Info->Type == D3D_SIT_TEXTURE)
            {
                Args[0] = HC_VALUES(4, Args[0][0]);
                Results = Finish(HcIrLd, 4);
                break;
            }
            if (Info->Type == D3D_SIT_BYTEADDRESS || Info->Type == D3D_SIT_UAV_RWBYTEADDRESS)
            {
                Results = Finish(HcIrLdRaw, 1);
                return Results;
            }
            if (Info->Type == D3D_SIT_STRUCTURED || Info->Type == D3D_SIT_UAV_RWSTRUCTURED)
            {
                HC_VALUES Index = Args[0];
                UINT Width = std::max<UINT>(1, Count);
                HC_VALUES All;

                for (UINT Start = 0; Start < Width; Start += 4)
                {
                    UINT Chunk = std::min<UINT>(4, Width - Start);
                    HC_VALUES Part;

                    Args.clear();
                    Args.push_back(Index);
                    Args.push_back(HC_VALUES{ Ir.Constant(Start * 4) });
                    Part = Finish(HcIrLdStructured, Chunk);
                    All.insert(All.end(), Part.begin(), Part.end());
                }
                return All;
            }
            if (Info->Type == D3D_SIT_UAV_RWTYPED)
            {
                HC_VALUES Address = Args[0];

                /* Before d3dcompiler_47 typed UAV loads read one component only */
                if (HcVersion.Number < 47 && Info->Components > 1)
                {
                    Diag.Error(&ExprLocation, 3676, HcVersion.Number >= 42 ?
                               "typed UAV loads are only allowed for single-component 32-bit element types" :
                               "typed UAV loads are only allowed for single-component element types");
                    Failed = TRUE;
                }

                while (Address.size() < 4)
                    Address.push_back(Address.back());
                Args[0] = Address;
                Results = Finish(HcIrLdUavTyped, 4);
                break;
            }
            Results = Finish(HcIrLd, 4);
            break;

        case HcMethodLoad2:
        case HcMethodLoad3:
        case HcMethodLoad4:
            Results = Finish(HcIrLdRaw, 2 + (Node->Intrinsic - HcMethodLoad2));
            return Results;

        case HcMethodStore:
        case HcMethodStore2:
        case HcMethodStore3:
        case HcMethodStore4:
            Finish(HcIrStoreRaw, 0);
            return HC_VALUES();

        case HcMethodIncrementCounter:
            Results = Finish(HcIrAllocCounter, 1);
            Info = &Ir.Resources[Resource];
            Info->Counter = TRUE;
            return Results;

        case HcMethodDecrementCounter:
            Results = Finish(HcIrConsumeCounter, 1);
            Info = &Ir.Resources[Resource];
            Info->Counter = TRUE;
            return Results;

        case HcMethodAppend:
        {
            HC_VALUES Data = Args[0];
            HC_VALUES Slot;
            UINT Width = (UINT)Data.size();

            Args.clear();
            Slot = Finish(HcIrAllocCounter, 1);
            for (UINT Start = 0; Start < Width; Start += 4)
            {
                HC_VALUES Part(Data.begin() + Start, Data.begin() + std::min<UINT>(Width, Start + 4));

                Args.clear();
                Args.push_back(Slot);
                Args.push_back(HC_VALUES{ Ir.Constant(Start * 4) });
                Args.push_back(Part);
                Finish(HcIrStoreStructured, 0);
            }
            return HC_VALUES();
        }

        case HcMethodConsume:
        {
            HC_VALUES Slot;
            HC_VALUES All;

            Args.clear();
            Slot = Finish(HcIrConsumeCounter, 1);
            for (UINT Start = 0; Start < Count; Start += 4)
            {
                Args.clear();
                Args.push_back(Slot);
                Args.push_back(HC_VALUES{ Ir.Constant(Start * 4) });
                HC_VALUES Part = Finish(HcIrLdStructured, std::min<UINT>(4, Count - Start));
                All.insert(All.end(), Part.begin(), Part.end());
            }
            return All;
        }

        case HcMethodGetDimensions:
        {
            HC_VALUES Info4;
            std::vector<HC_EXPR*> Outputs;
            UINT Mip = Ir.Constant(0);
            BOOL HasMip = FALSE;

            for (size_t Index = 1; Index < Node->Args.size(); Index++)
            {
                if (Node->Args[Index]->LValue)
                    Outputs.push_back(Node->Args[Index]);
                else if (!Args.empty() && !Args[0].empty())
                {
                    Mip = Args[0][0];
                    HasMip = TRUE;
                }
            }
            (VOID)HasMip;

            if (Info->Dimension == D3D_SRV_DIMENSION_BUFFER)
            {
                Args.clear();
                Info4 = Finish(HcIrBufInfo, 1);
                if (Info->Type == D3D_SIT_STRUCTURED || Info->Type == D3D_SIT_UAV_RWSTRUCTURED)
                {
                    if (!Outputs.empty())
                        Store(Outputs[0], HC_VALUES{ Info4[0] });
                    if (Outputs.size() > 1)
                        Store(Outputs[1], HC_VALUES{ Ir.Constant(Info->Stride) });
                    return HC_VALUES();
                }
                if (!Outputs.empty())
                {
                    HC_VALUES Value{ Info4[0] };

                    if (HcIsFloatBase(Outputs[0]->Type->Base))
                        Value = Lanes(HcIrUtoF, Value);
                    Store(Outputs[0], Value);
                }
                return HC_VALUES();
            }

            /* resinfo returns uints when the first output is an integer; CSE keys on that */
            Args.clear();
            Args.push_back(HC_VALUES{ Mip });
            FinishAux = Outputs.empty() || HcIsFloatBase(Outputs[0]->Type->Base) ? 0 : 1;
            Info4 = Finish(HcIrResInfo, 4);
            for (size_t Index = 0; Index < Outputs.size(); Index++)
            {
                /* Width, height, depth or slices, then the mip count in .w */
                UINT Lane = (UINT)Index;
                UINT Dimensions = Coordinates;
                HC_VALUES Value;

                if (Index + 1 == Outputs.size() && Index >= Dimensions)
                    Lane = 3;
                Value.push_back(Info4[Lane]);

                /* Multisampled textures report their sample count through sampleinfo */
                if (Lane == 3 && (Info->Object == HcObjectTexture2DMS || Info->Object == HcObjectTexture2DMSArray))
                {
                    Args.clear();
                    FinishAux = 1;
                    Value = Finish(HcIrSampleInfo, 1);
                    if (HcIsFloatBase(Outputs[Index]->Type->Base))
                        Value = Lanes(HcIrUtoF, Value);
                }
                Store(Outputs[Index], Value);
            }
            return HC_VALUES();
        }

        default:
            if (Node->Intrinsic >= HcMethodInterlockedAdd && Node->Intrinsic <= HcMethodInterlockedXor)
            {
                static const UINT Ops[] = {
                    HcIntrinsicInterlockedAdd,      HcIntrinsicInterlockedAnd,      HcIntrinsicInterlockedCompareExchange,
                    HcIntrinsicInterlockedCompareStore, HcIntrinsicInterlockedExchange, HcIntrinsicInterlockedMax,
                    HcIntrinsicInterlockedMin,      HcIntrinsicInterlockedOr,       HcIntrinsicInterlockedXor,
                };
                UINT Op = Ops[Node->Intrinsic - HcMethodInterlockedAdd];
                UINT Values = Op == HcIntrinsicInterlockedCompareExchange || Op == HcIntrinsicInterlockedCompareStore ? 2 : 1;
                std::vector<HC_VALUES> Operands;
                BOOL Want = Node->Args.size() > 2 + Values;
                HC_IR_INST Inst;

                Inst.Op = Want || Op == HcIntrinsicInterlockedExchange ? HcIrImmAtomic : HcIrAtomic;
                Inst.Width = Inst.Op == HcIrImmAtomic ? 1 : 0;
                Inst.Resource = Resource;
                Inst.Aux = Op;
                Inst.Flags = HC_INST_SIDE_EFFECT;
                Inst.ArgCount = (UCHAR)(1 + Values);
                for (UINT Index = 0; Index <= Values && Index < Args.size(); Index++)
                {
                    Inst.ArgWidth[Index] = (UCHAR)Args[Index].size();
                    Inst.Args.insert(Inst.Args.end(), Args[Index].begin(), Args[Index].end());
                }
                Id = Emit(Inst);
                if (Want)
                    Store(Node->Args.back(), HC_VALUES{ Ir.Insts[Id].Result[0] });
                return HC_VALUES();
            }
            Diag.Error(&Node->Location, 4500, "method is not supported by this compiler yet");
            Failed = TRUE;
            return Zeroes(Node->Type);
    }

    (VOID)Id;
    if (Count == 0)
        return HC_VALUES();
    Results.resize(std::min<size_t>(Results.size(), Count));
    while (Results.size() < Count)
        Results.push_back(Results.back());
    return Results;
}

/* Analysis */

BOOL
HcLowerer::ExprHeavy(
    _In_opt_ HC_EXPR* Node)
{
    if (Node == nullptr)
        return FALSE;

    if (Node->Kind == HcExprMethod)
        return TRUE;
    if (Node->Kind == HcExprIntrinsic)
    {
        if (Node->Intrinsic == HcIntrinsicClip || (Node->Intrinsic >= HcIntrinsicAllMemoryBarrier))
            return TRUE;
    }
    if (Node->Kind == HcExprCall && Node->Function != nullptr)
    {
        for (HC_FUNCTION* Active : CallStack)
        {
            if (Active == Node->Function)
                return TRUE;
        }
        CallStack.push_back(Node->Function);
        BOOL Heavy = HasHeavyWork(Node->Function->Body);
        CallStack.pop_back();
        if (Heavy)
            return TRUE;
    }

    for (HC_EXPR* Arg : Node->Args)
    {
        if (ExprHeavy(Arg))
            return TRUE;
    }

    return FALSE;
}

/* Texture reads, side effects and loops keep an if as a real branch */
BOOL
HcLowerer::HasHeavyWork(
    _In_opt_ HC_STMT* Stmt)
{
    if (Stmt == nullptr)
        return FALSE;

    switch (Stmt->Kind)
    {
        case HcStmtFor:
        case HcStmtWhile:
        case HcStmtDo:
        case HcStmtDiscard:
        case HcStmtSwitch:
        case HcStmtBreak:
        case HcStmtContinue:
            return TRUE;
        case HcStmtExpr:
        case HcStmtReturn:
            return ExprHeavy(Stmt->Expr);
        case HcStmtDecl:
            for (HC_VARIABLE* Variable : Stmt->Variables)
            {
                if (ExprHeavy(Variable->Init))
                    return TRUE;
            }
            return FALSE;
        case HcStmtBlock:
            for (HC_STMT* Inner : Stmt->List)
            {
                if (HasHeavyWork(Inner))
                    return TRUE;
            }
            return FALSE;
        case HcStmtIf:
            return ExprHeavy(Stmt->Condition) || HasHeavyWork(Stmt->Body) || HasHeavyWork(Stmt->Else);
        default:
            return FALSE;
    }
}

BOOL
HcLowerer::HasLoopExit(
    _In_opt_ HC_STMT* Stmt,
    _In_ BOOL Nested)
{
    if (Stmt == nullptr)
        return FALSE;

    switch (Stmt->Kind)
    {
        case HcStmtBreak:
        case HcStmtContinue:
            return !Nested;
        case HcStmtBlock:
            for (HC_STMT* Inner : Stmt->List)
            {
                if (HasLoopExit(Inner, Nested))
                    return TRUE;
            }
            return FALSE;
        case HcStmtIf:
            return HasLoopExit(Stmt->Body, Nested) || HasLoopExit(Stmt->Else, Nested);
        default:
            return FALSE;
    }
}

BOOL
HcLowerer::HasReturn(
    _In_opt_ HC_STMT* Stmt)
{
    if (Stmt == nullptr)
        return FALSE;

    switch (Stmt->Kind)
    {
        case HcStmtReturn:
            return TRUE;
        case HcStmtBlock:
            for (HC_STMT* Inner : Stmt->List)
            {
                if (HasReturn(Inner))
                    return TRUE;
            }
            return FALSE;
        case HcStmtIf:
            return HasReturn(Stmt->Body) || HasReturn(Stmt->Else);
        case HcStmtFor:
        case HcStmtWhile:
        case HcStmtDo:
        case HcStmtSwitch:
            return HasReturn(Stmt->Body);
        default:
            return FALSE;
    }
}

VOID
HcLowerer::CollectAssignedExpr(
    _In_opt_ HC_EXPR* Node,
    _Inout_ std::set<const void*>& Found)
{
    if (Node == nullptr)
        return;

    if (Node->Kind == HcExprAssign || (Node->Kind == HcExprUnary && Node->Op >= HcOpPreIncrement))
    {
        const void* Root = HcRootOf(Node->Args[0]);

        if (Root != nullptr)
            Found.insert(Root);
    }

    if (Node->Kind == HcExprCall && Node->Function != nullptr)
    {
        for (size_t Index = 0; Index < Node->Function->Parameters.size() && Index < Node->Args.size(); Index++)
        {
            if (Node->Function->Parameters[Index]->Storage & HC_STORE_OUT)
            {
                const void* Root = HcRootOf(Node->Args[Index]);

                if (Root != nullptr)
                    Found.insert(Root);
            }
        }

        BOOL Active = FALSE;
        for (HC_FUNCTION* Function : CallStack)
        {
            if (Function == Node->Function)
                Active = TRUE;
        }
        if (!Active)
        {
            CallStack.push_back(Node->Function);
            CollectAssigned(Node->Function->Body, Found);
            CallStack.pop_back();
        }
    }

    if (Node->Kind == HcExprIntrinsic || Node->Kind == HcExprMethod)
    {
        for (HC_EXPR* Arg : Node->Args)
        {
            if (Arg->LValue && Arg->Type->Shape != HcShapeObject)
            {
                const void* Root = HcRootOf(Arg);

                if (Root != nullptr)
                    Found.insert(Root);
            }
        }
    }

    for (HC_EXPR* Arg : Node->Args)
        CollectAssignedExpr(Arg, Found);
}

VOID
HcLowerer::CollectAssigned(
    _In_opt_ HC_STMT* Stmt,
    _Inout_ std::set<const void*>& Found)
{
    if (Stmt == nullptr)
        return;

    CollectAssignedExpr(Stmt->Expr, Found);
    CollectAssignedExpr(Stmt->Condition, Found);
    CollectAssignedExpr(Stmt->Step, Found);
    CollectAssigned(Stmt->Init, Found);
    CollectAssigned(Stmt->Body, Found);
    CollectAssigned(Stmt->Else, Found);
    for (HC_STMT* Inner : Stmt->List)
        CollectAssigned(Inner, Found);
    for (HC_VARIABLE* Variable : Stmt->Variables)
    {
        CollectAssignedExpr(Variable->Init, Found);
        Found.insert(Variable);
    }
}

/* Statements */

UINT
HcLowerer::ReturnedValue(VOID)
{
    if (Frames.empty())
        return Ir.Constant(0);
    return State.Env[Frames.back().ReturnedKey][0];
}

VOID
HcLowerer::Statements(
    _In_ const std::vector<HC_STMT*>& List,
    _In_ size_t First)
{
    for (size_t Index = First; Index < List.size(); Index++)
    {
        UINT Returned;

        if (!State.Reachable || Failed)
            return;

        Returned = Ir.Resolve(ReturnedValue());
        if (Ir.IsConst(Returned))
        {
            if (Ir.ConstBits(Returned) != 0)
                return;
            Statement(List[Index]);
            continue;
        }

        /* Once a return may have happened the rest only runs when it did not */
        {
            BOOL Heavy = FALSE;
            std::vector<HC_STMT*> Rest(List.begin() + Index, List.end());

            for (HC_STMT* Stmt : Rest)
            {
                if (HasHeavyWork(Stmt))
                    Heavy = TRUE;
            }

            Conditional(
                Returned, !Heavy, [&]() {},
                [&]() {
                    /* On this path nothing has returned yet */
                    State.Env[Frames.back().ReturnedKey] = HC_VALUES{ Ir.Constant(0) };
                    Statements(List, Index);
                });
        }
        return;
    }
}

VOID
HcLowerer::Statement(
    _In_ HC_STMT* Stmt)
{
    if (Stmt == nullptr || !State.Reachable || Failed)
        return;

    HcSiteScope Scope(Ir, Stmt);

    switch (Stmt->Kind)
    {
        case HcStmtEmpty:
            return;

        case HcStmtExpr:
            Expr(Stmt->Expr);
            return;

        case HcStmtDecl:
            for (HC_VARIABLE* Variable : Stmt->Variables)
            {
                if (Variable->Storage & HC_STORE_STATIC)
                {
                    Storage(Variable);
                    continue;
                }

                if (Indexable.count(Variable))
                {
                    HC_PLACE Whole;
                    HC_EXPR Access;

                    if (Variable->Init == nullptr)
                        continue;
                    Access.Kind = HcExprVariable;
                    Access.Variable = Variable;
                    Access.Type = Variable->Type;
                    if (IndexablePath(&Access, Whole))
                        IndexWrite(Whole, Expr(Variable->Init));
                    continue;
                }

                if (Variable->Init != nullptr)
                {
                    State.Env[Variable] = Expr(Variable->Init);
                    HcBindDebugValues(Ir, Variable, nullptr, State.Env[Variable]);
                }
                else
                {
                    State.Env[Variable] = Undefined(Variable->Type);
                }
            }
            return;

        case HcStmtBlock:
            Statements(Stmt->List, 0);
            return;

        case HcStmtIf:
            IfStatement(Stmt);
            return;

        case HcStmtFor:
        case HcStmtWhile:
        case HcStmtDo:
            Loop(Stmt);
            return;

        case HcStmtBreak:
            Break();
            return;

        case HcStmtContinue:
            Continue();
            return;

        case HcStmtReturn:
            Return(Stmt);
            return;

        case HcStmtDiscard:
        {
            HC_VALUES Ignored;
            UINT Condition = Ir.Constant(HC_TRUE);

            for (UINT Guard : FlatGuards)
                Condition = Ir.IsConst(Condition) ? Guard : Op2(HcIrAnd, Condition, Guard);
            ResourceInst(HcIrDiscard, 0, HC_NONE, HC_NONE, { HC_VALUES{ Condition } }, Ignored);
            return;
        }

        case HcStmtSwitch:
            Switch(Stmt);
            return;
    }
}

VOID
HcLowerer::Return(
    _In_ HC_STMT* Stmt)
{
    /* Copied because evaluating the value may inline calls that grow the frame list */
    HC_FRAME Frame = Frames.back();

    if (Frames.size() == 1)
        Ir.ReturnSite = HcReturnSite(Ir, Stmt);

    if (Stmt->Expr != nullptr)
    {
        HC_VALUES Value = Expr(Stmt->Expr);

        if (!State.Reachable)
            return;
        if (Frame.Function->ReturnType->Shape != HcShapeVoid)
            State.Env[Frame.ValueKey] = Value;
    }

    State.Env[Frame.ReturnedKey] = HC_VALUES{ Ir.Constant(HC_TRUE) };

    /* A return inside a loop leaves the loop; the flag guards what follows */
    if (Loops.size() > Frame.LoopBase)
        Break();
}

VOID
HcLowerer::Conditional(
    _In_ UINT Condition,
    _In_ BOOL Flat,
    _In_ const std::function<VOID()>& Then,
    _In_ const std::function<VOID()>& Else)
{
    HC_STATE Saved = State;
    HC_STATE ThenState;
    HC_STATE ElseState;
    UINT Node;
    UINT Outer = Block;

    Condition = Ir.Resolve(Condition);
    if (Ir.IsConst(Condition))
    {
        if (Ir.ConstBits(Condition) != 0)
            Then();
        else
            Else();
        return;
    }

    if (Flat)
    {
        FlatGuards.push_back(Condition);
        Then();
        FlatGuards.back() = Op1(HcIrNot, Condition);
        ThenState = State;
        State = Saved;
        Else();
        FlatGuards.pop_back();
        ElseState = State;
        Merge(HC_NONE, Condition, ThenState, ElseState, TRUE);
        return;
    }

    Node = Ir.NewNode(HcNodeIf);
    Ir.Nodes[Node].Condition = Condition;
    Ir.Nodes[Node].Then = Ir.NewBlock();
    Ir.Nodes[Node].Else = Ir.NewBlock();
    Ir.Append(Outer, Node);

    Block = Ir.Nodes[Node].Then;
    PushCse();
    Then();
    PopCse();
    ThenState = State;

    State = Saved;
    Block = Ir.Nodes[Node].Else;
    PushCse();
    Else();
    PopCse();
    ElseState = State;

    Block = Outer;
    Ir.Nodes[Node].EndSite = Ir.Site;
    Merge(Node, Condition, ThenState, ElseState, FALSE);
}

VOID
HcLowerer::IfStatement(
    _In_ HC_STMT* Stmt)
{
    UINT Condition = Expr(Stmt->Condition)[0];
    BOOL Flat;

    if (!State.Reachable)
        return;

    Condition = Ir.Resolve(Condition);
    if (Ir.IsConst(Condition))
    {
        Statement(Ir.ConstBits(Condition) != 0 ? Stmt->Body : Stmt->Else);
        return;
    }

    if (!Loops.empty() && Loops.back()->Unrolling && (HasLoopExit(Stmt->Body, FALSE) || HasLoopExit(Stmt->Else, FALSE)))
    {
        Loops.back()->Failed = TRUE;
        State.Reachable = FALSE;
        return;
    }

    /* if (c) break; and if (c) continue; are single instructions */
    if (Stmt->Else == nullptr && !Loops.empty())
    {
        HC_STMT* Body = Stmt->Body;

        while (Body != nullptr && Body->Kind == HcStmtBlock && Body->List.size() == 1)
            Body = Body->List[0];

        if (Body != nullptr && (Body->Kind == HcStmtBreak || Body->Kind == HcStmtContinue))
        {
            HC_LOOP* Context = Loops.back();
            UINT Node = Ir.NewNode(Body->Kind == HcStmtBreak ? HcNodeBreakIf : HcNodeContinueIf);
            HC_VALUES Snapshot;

            if (Body->Kind == HcStmtContinue && Context->Statement->Kind == HcStmtFor && Context->Statement->Step != nullptr)
            {
                /* The step has to run before continuing; keep it a branch */
            }
            else
            {
                for (auto& Carried : Context->Carried)
                    Snapshot.push_back(State.Env[Carried.first][Carried.second]);

                Ir.Nodes[Node].Condition = Condition;
                Ir.Nodes[Node].Loop = Context->Node;
                if (Body->Kind == HcStmtBreak)
                {
                    Ir.Nodes[Node].Edge = (UINT)Context->Exits.size();
                    Context->Exits.push_back(Snapshot);
                }
                else
                {
                    Ir.Nodes[Node].Edge = (UINT)Context->BackEdges.size();
                    Context->BackEdges.push_back(Snapshot);
                }
                Ir.Append(Block, Node);
                return;
            }
        }
    }

    Flat = !(Stmt->Attributes & HC_ATTR_BRANCH) && !HasHeavyWork(Stmt->Body) && !HasHeavyWork(Stmt->Else);
    if (Stmt->Attributes & HC_ATTR_FLATTEN)
        Flat = !HasLoopExit(Stmt->Body, FALSE) && !HasLoopExit(Stmt->Else, FALSE);

    /* Targets without dynamic flow control flatten every if; vs_2_0 still branches on a bool uniform */
    if (StaticFlowOnly())
    {
        HC_EXPR* Test = Stmt->Condition;
        BOOL Static;

        while (Test != nullptr && Test->Kind == HcExprCast && !Test->Args.empty())
            Test = Test->Args[0];
        Static = Model.Stage == 'v' && Model.LegacyMajor >= 2 && Test != nullptr && Test->Kind == HcExprVariable &&
                 Test->Variable->Buffer != nullptr && Test->Variable->Type->Shape == HcShapeScalar &&
                 Test->Variable->Type->Base == HcBaseBool;
        if ((Stmt->Attributes & HC_ATTR_BRANCH) && !Static)
        {
            Diag.Error(&Stmt->HeaderLocation, 3528, "can't use flow control on this profile");
            Failed = TRUE;
        }
        Flat = !HasLoopExit(Stmt->Body, FALSE) && !HasLoopExit(Stmt->Else, FALSE);
        if (Static && (Stmt->Attributes & HC_ATTR_BRANCH))
            Flat = FALSE;
    }

    Conditional(
        Condition, Flat, [&]() { Statement(Stmt->Body); },
        [&]() {
            Statement(Stmt->Else);
            HcSiteAtEnd(Ir, Stmt);
        });
}

VOID
HcLowerer::Break(VOID)
{
    HC_LOOP* Context;
    UINT Node;
    HC_VALUES Snapshot;

    if (Loops.empty())
        return;

    Context = Loops.back();
    if (Context->Unrolling)
    {
        Context->Broke = TRUE;
        State.Reachable = FALSE;
        return;
    }

    for (auto& Carried : Context->Carried)
        Snapshot.push_back(State.Env[Carried.first][Carried.second]);

    Node = Ir.NewNode(HcNodeBreak);
    Ir.Nodes[Node].Loop = Context->Node;
    Ir.Nodes[Node].Edge = (UINT)Context->Exits.size();
    Context->Exits.push_back(Snapshot);
    Ir.Append(Block, Node);
    State.Reachable = FALSE;
}

VOID
HcLowerer::Continue(VOID)
{
    HC_LOOP* Context;
    UINT Node;
    HC_VALUES Snapshot;

    if (Loops.empty())
        return;

    Context = Loops.back();
    if (Context->Statement->Kind == HcStmtFor && Context->Statement->Step != nullptr)
        Expr(Context->Statement->Step);

    if (Context->Unrolling)
    {
        State.Reachable = FALSE;
        return;
    }

    for (auto& Carried : Context->Carried)
        Snapshot.push_back(State.Env[Carried.first][Carried.second]);

    Node = Ir.NewNode(HcNodeContinue);
    Ir.Nodes[Node].Loop = Context->Node;
    Ir.Nodes[Node].Edge = (UINT)Context->BackEdges.size();
    Context->BackEdges.push_back(Snapshot);
    Ir.Append(Block, Node);
    State.Reachable = FALSE;
}

/* One trip through the body: condition, statements and step */
VOID
HcLowerer::LoopBody(
    _In_ HC_STMT* Stmt,
    _Inout_ HC_LOOP& Context)
{
    if (Stmt->Kind != HcStmtDo && Stmt->Condition != nullptr)
    {
        UINT Condition = Ir.Resolve(Expr(Stmt->Condition)[0]);

        if (Ir.IsConst(Condition))
        {
            if (Ir.ConstBits(Condition) == 0)
            {
                if (Context.Unrolling)
                {
                    Context.Broke = TRUE;
                    State.Reachable = FALSE;
                }
                else
                {
                    Break();
                }
                return;
            }
        }
        else if (Context.Unrolling)
        {
            Context.Failed = TRUE;
            State.Reachable = FALSE;
            return;
        }
        else
        {
            UINT Node = Ir.NewNode(HcNodeBreakIf);
            HC_VALUES Snapshot;

            for (auto& Carried : Context.Carried)
                Snapshot.push_back(State.Env[Carried.first][Carried.second]);
            Ir.Nodes[Node].Condition = Condition;
            Ir.Nodes[Node].OnZero = TRUE;
            Ir.Nodes[Node].Loop = Context.Node;
            Ir.Nodes[Node].Edge = (UINT)Context.Exits.size();
            Context.Exits.push_back(Snapshot);
            Ir.Append(Block, Node);
        }
    }

    Statement(Stmt->Body);
    if (Context.Failed || Context.Broke)
        return;

    if (!State.Reachable)
    {
        /* Ended in continue: the next trip starts from the merged back edges */
        return;
    }

    if (Stmt->Kind == HcStmtFor && Stmt->Step != nullptr)
        Expr(Stmt->Step);

    if (Stmt->Kind == HcStmtDo)
    {
        UINT Condition = Ir.Resolve(Expr(Stmt->Condition)[0]);

        if (Ir.IsConst(Condition))
        {
            if (Ir.ConstBits(Condition) == 0)
            {
                if (Context.Unrolling)
                {
                    Context.Broke = TRUE;
                    State.Reachable = FALSE;
                }
                else
                {
                    Break();
                }
            }
            return;
        }

        if (Context.Unrolling)
        {
            Context.Failed = TRUE;
            State.Reachable = FALSE;
            return;
        }

        UINT Node = Ir.NewNode(HcNodeBreakIf);
        HC_VALUES Snapshot;

        for (auto& Carried : Context.Carried)
            Snapshot.push_back(State.Env[Carried.first][Carried.second]);
        Ir.Nodes[Node].Condition = Condition;
        Ir.Nodes[Node].OnZero = TRUE;
        Ir.Nodes[Node].Loop = Context.Node;
        Ir.Nodes[Node].Edge = (UINT)Context.Exits.size();
        Context.Exits.push_back(Snapshot);
        Ir.Append(Block, Node);
    }
}

BOOL
HcLowerer::TryUnroll(
    _In_ HC_STMT* Stmt)
{
    HC_STATE Saved = State;
    UINT InstMark = (UINT)Ir.Insts.size();
    UINT ValueMark = (UINT)Ir.Values.size();
    UINT NodeMark = (UINT)Ir.Nodes.size();
    UINT BlockMark = (UINT)Ir.Blocks.size();
    size_t BlockLength = Ir.Blocks[Block].Nodes.size();
    size_t ResourceMark = Ir.Resources.size();
    HC_LOOP Context;
    UINT Trips = 0;

    Context.Unrolling = TRUE;
    Context.Statement = Stmt;
    Loops.push_back(&Context);

    for (;;)
    {
        Context.Broke = FALSE;
        LoopBody(Stmt, Context);
        if (Context.Failed)
            break;

        State.Reachable = TRUE;
        if (Context.Broke)
            break;
        if (++Trips > HC_UNROLL_LIMIT || Ir.Insts.size() - InstMark > HC_UNROLL_INSTRUCTIONS)
        {
            Context.Failed = TRUE;
            break;
        }
    }

    Loops.pop_back();
    UnrollTrips = Trips;
    if (!Context.Failed)
    {
        /* Targets without loops unroll every loop and say nothing */
        if (Trips == 1 && !(Stmt->Attributes & HC_ATTR_UNROLL) && Stmt->Kind != HcStmtDo && !NoLoops())
        {
            Diag.Warning(&Stmt->HeaderLocation, 3557, "loop only executes for %u iteration(s), forcing loop to unroll", Trips);
        }
        State.Reachable = TRUE;
        return TRUE;
    }

    /* Roll everything back and build a real loop instead */
    for (UINT Index = InstMark; Index < Ir.Insts.size(); Index++)
        Ir.Insts[Index].Dead = TRUE;
    Ir.Insts.resize(InstMark);
    Ir.Values.resize(ValueMark);
    Ir.Replaced.resize(ValueMark);
    Ir.Nodes.resize(NodeMark);
    Ir.Blocks.resize(BlockMark);
    Ir.Blocks[Block].Nodes.resize(BlockLength);
    Ir.Resources.resize(ResourceMark);
    for (auto Entry = ResourceMap.begin(); Entry != ResourceMap.end();)
    {
        if (Entry->second >= ResourceMark)
            Entry = ResourceMap.erase(Entry);
        else
            ++Entry;
    }
    for (auto Entry = ElementResources.begin(); Entry != ElementResources.end();)
    {
        if (Entry->second >= ResourceMark)
            Entry = ElementResources.erase(Entry);
        else
            ++Entry;
    }
    for (auto Entry = Ir.ConstantMap.begin(); Entry != Ir.ConstantMap.end();)
    {
        if (Entry->second >= ValueMark)
            Entry = Ir.ConstantMap.erase(Entry);
        else
            ++Entry;
    }
    for (auto Entry = Ir.WideConstantMap.begin(); Entry != Ir.WideConstantMap.end();)
    {
        if (Entry->second >= ValueMark)
            Entry = Ir.WideConstantMap.erase(Entry);
        else
            ++Entry;
    }
    for (auto& Level : Cse)
    {
        for (auto Entry = Level.begin(); Entry != Level.end();)
        {
            if (Entry->second >= InstMark)
                Entry = Level.erase(Entry);
            else
                ++Entry;
        }
    }
    State = Saved;
    return FALSE;
}

VOID
HcLowerer::Loop(
    _In_ HC_STMT* Stmt)
{
    HC_LOOP Context;
    std::set<const void*> Assigned;
    UINT Node;
    UINT Outer = Block;
    HC_ENV Entry;

    if (Stmt->Kind == HcStmtFor && Stmt->Init != nullptr)
        Statement(Stmt->Init);

    if ((!(Stmt->Attributes & HC_ATTR_LOOP) || NoLoops()) && TryUnroll(Stmt))
        return;

    /* Pixel shaders before 3_0 and vs_1_1 have no loops at all */
    if (NoLoops())
    {
        Diag.Error(&Stmt->HeaderLocation, 3511,
                   "unable to unroll loop, loop does not appear to terminate in a timely manner (%u iterations) or unrolled "
                   "loop is too large, use the [unroll(n)] attribute to force an exact higher number",
                   UnrollTrips);
        Failed = TRUE;
        return;
    }

    CollectAssigned(Stmt->Body, Assigned);
    CollectAssignedExpr(Stmt->Condition, Assigned);
    CollectAssignedExpr(Stmt->Step, Assigned);
    if (!Frames.empty() && HasReturn(Stmt->Body))
    {
        Assigned.insert(Frames.back().ReturnedKey);
        Assigned.insert(Frames.back().ValueKey);
    }

    Node = Ir.NewNode(HcNodeLoop);
    Ir.Nodes[Node].Body = Ir.NewBlock();
    Ir.Append(Outer, Node);

    Context.Node = Node;
    Context.Statement = Stmt;

    /* Header phis for everything the body may change */
    for (auto& Variable : State.Env)
    {
        if (Assigned.count(Variable.first) == 0)
            continue;

        for (UINT Index = 0; Index < Variable.second.size(); Index++)
        {
            HC_IR_PHI Phi;

            Phi.Result = Ir.NewValue(HcValuePhi);
            Ir.Values[Phi.Result].Node = Node;
            Ir.Values[Phi.Result].Wide = Ir.Values[Ir.Resolve(Variable.second[Index])].Wide;
            Phi.Inputs.push_back(Ir.Resolve(Variable.second[Index]));
            Ir.Nodes[Node].Phis.push_back(Phi);
            Context.Carried.emplace_back(Variable.first, Index);
            Variable.second[Index] = Phi.Result;
        }
    }

    Entry = State.Env;
    Loops.push_back(&Context);
    Block = Ir.Nodes[Node].Body;
    PushCse();

    LoopBody(Stmt, Context);
    if (State.Reachable)
    {
        HC_VALUES Snapshot;

        for (auto& Carried : Context.Carried)
            Snapshot.push_back(State.Env[Carried.first][Carried.second]);
        Context.BackEdges.push_back(Snapshot);
    }

    PopCse();
    Loops.pop_back();
    Block = Outer;

    for (size_t Index = 0; Index < Context.Carried.size(); Index++)
    {
        for (const HC_VALUES& Edge : Context.BackEdges)
            Ir.Nodes[Node].Phis[Index].Inputs.push_back(Edge[Index]);
    }
    Ir.Nodes[Node].BackEdges = (UINT)Context.BackEdges.size();
    Ir.Nodes[Node].Exits = (UINT)Context.Exits.size();

    /* After the loop each carried value is what it was at the exits */
    State.Env = Entry;
    State.Reachable = !Context.Exits.empty();
    for (size_t Index = 0; Index < Context.Carried.size(); Index++)
    {
        UINT Value = HC_NONE;
        BOOL Same = TRUE;

        for (const HC_VALUES& Exit : Context.Exits)
        {
            if (Value == HC_NONE)
                Value = Exit[Index];
            else if (Ir.Resolve(Value) != Ir.Resolve(Exit[Index]))
                Same = FALSE;
        }

        if (Value == HC_NONE)
            continue;

        if (!Same)
        {
            HC_IR_PHI Phi;

            Phi.Result = Ir.NewValue(HcValuePhi);
            Ir.Values[Phi.Result].Node = Node;
            Ir.Values[Phi.Result].Wide = Ir.Values[Ir.Resolve(Context.Exits[0][Index])].Wide;
            for (const HC_VALUES& Exit : Context.Exits)
                Phi.Inputs.push_back(Exit[Index]);
            Ir.Nodes[Node].ExitPhis.push_back(Phi);
            Value = Phi.Result;
        }

        State.Env[Context.Carried[Index].first][Context.Carried[Index].second] = Value;
    }

    /* A return in an inner loop has to leave the outer loops too */
    if (!Frames.empty() && Loops.size() > Frames.back().LoopBase && HasReturn(Stmt->Body))
    {
        UINT Returned = Ir.Resolve(ReturnedValue());

        if (!Ir.IsConst(Returned) || Ir.ConstBits(Returned) != 0)
        {
            HC_LOOP* Parent = Loops.back();
            UINT Exit = Ir.NewNode(HcNodeBreakIf);
            HC_VALUES Snapshot;

            for (auto& Carried : Parent->Carried)
                Snapshot.push_back(State.Env[Carried.first][Carried.second]);
            Ir.Nodes[Exit].Condition = Returned;
            Ir.Nodes[Exit].Loop = Parent->Node;
            Ir.Nodes[Exit].Edge = (UINT)Parent->Exits.size();
            Parent->Exits.push_back(Snapshot);
            Ir.Append(Block, Exit);
        }
    }
}

VOID
HcLowerer::Switch(
    _In_ HC_STMT* Stmt)
{
    UINT Selector = Expr(Stmt->Condition)[0];
    std::vector<HC_STMT*>& Body = Stmt->Body->List;
    HC_LOOP Context;
    UINT Node;
    UINT Outer = Block;
    BOOL Real = !Ir.IsConst(Selector);

    /* A real switch needs every case that has code to leave with a break, except the last one */
    for (UINT Index = 0; Index < Stmt->Cases.size() && Real; Index++)
    {
        UINT End = Index + 1 < Stmt->Cases.size() ? Stmt->Cases[Index + 1].First : (UINT)Body.size();

        if (Stmt->Cases[Index].First == End || End == Body.size())
            continue;
        if (Body[End - 1]->Kind != HcStmtBreak)
            Real = FALSE;
    }

    /* Otherwise it is lowered as a loop that runs once so break leaves it */
    Node = Ir.NewNode(HcNodeLoop);
    Ir.Nodes[Node].Body = Ir.NewBlock();
    if (Real)
    {
        Ir.Nodes[Node].Switch = TRUE;
        Ir.Nodes[Node].Condition = Selector;
    }

    std::set<const void*> Assigned;
    CollectAssigned(Stmt->Body, Assigned);
    if (!Frames.empty() && HasReturn(Stmt->Body))
    {
        Assigned.insert(Frames.back().ReturnedKey);
        Assigned.insert(Frames.back().ValueKey);
    }

    Ir.Append(Outer, Node);
    Context.Node = Node;
    Context.Statement = Stmt;
    for (auto& Variable : State.Env)
    {
        if (Assigned.count(Variable.first) == 0)
            continue;
        for (UINT Index = 0; Index < Variable.second.size(); Index++)
        {
            HC_IR_PHI Phi;

            Phi.Result = Ir.NewValue(HcValuePhi);
            Ir.Values[Phi.Result].Node = Node;
            Ir.Values[Phi.Result].Wide = Ir.Values[Ir.Resolve(Variable.second[Index])].Wide;
            Phi.Inputs.push_back(Ir.Resolve(Variable.second[Index]));
            Ir.Nodes[Node].Phis.push_back(Phi);
            Context.Carried.emplace_back(Variable.first, Index);
            Variable.second[Index] = Phi.Result;
        }
    }

    HC_ENV Entry = State.Env;
    Loops.push_back(&Context);
    Block = Ir.Nodes[Node].Body;
    PushCse();

    /* Each group of labels with code starts from the state before the switch */
    if (Real)
    {
        for (UINT Index = 0; Index < Stmt->Cases.size(); Index++)
        {
            const HC_CASE& Case = Stmt->Cases[Index];
            UINT End = Index + 1 < Stmt->Cases.size() ? Stmt->Cases[Index + 1].First : (UINT)Body.size();
            UINT Label = Ir.NewNode(HcNodeCase);

            Ir.Nodes[Label].Loop = Node;
            Ir.Nodes[Label].CaseDefault = Case.Default;
            Ir.Nodes[Label].CaseValue = (UINT)Case.Value;
            Ir.Append(Block, Label);
            if (Case.First == End)
                continue;

            std::vector<HC_STMT*> Part(Body.begin() + Case.First, Body.begin() + End);

            State.Env = Entry;
            State.Reachable = TRUE;
            PushCse();
            Statements(Part, 0);
            if (State.Reachable)
                Break();
            PopCse();
        }

        /* Without a default the switch can also be left untouched */
        BOOL HasDefault = FALSE;
        for (const HC_CASE& Case : Stmt->Cases)
        {
            if (Case.Default)
                HasDefault = TRUE;
        }
        if (!HasDefault)
        {
            UINT Label = Ir.NewNode(HcNodeCase);

            Ir.Nodes[Label].Loop = Node;
            Ir.Nodes[Label].CaseDefault = TRUE;
            Ir.Append(Block, Label);
            State.Env = Entry;
            State.Reachable = TRUE;
            Break();
        }
        State.Reachable = FALSE;
    }
    else
    {
        UINT Matched = Ir.Constant(0);
        UINT DefaultCase = HC_NONE;

        for (UINT Index = 0; Index < Stmt->Cases.size(); Index++)
        {
            if (Stmt->Cases[Index].Default)
                DefaultCase = Index;
        }

        UINT NoneMatched = Ir.Constant(HC_TRUE);
        for (const HC_CASE& Case : Stmt->Cases)
        {
            if (!Case.Default)
                NoneMatched = Op2(HcIrAnd, NoneMatched, Op2(HcIrINe, Selector, Ir.Constant((UINT)Case.Value)));
        }

        for (UINT Index = 0; Index < Stmt->Cases.size(); Index++)
        {
            const HC_CASE& Case = Stmt->Cases[Index];
            UINT End = Index + 1 < Stmt->Cases.size() ? Stmt->Cases[Index + 1].First : (UINT)Body.size();
            UINT Hit = Case.Default ? NoneMatched : Op2(HcIrIEq, Selector, Ir.Constant((UINT)Case.Value));

            Matched = Op2(HcIrOr, Matched, Hit);
            if (Case.First == End)
                continue;

            std::vector<HC_STMT*> Part(Body.begin() + Case.First, Body.begin() + End);
            UINT Condition = Matched;

            if (!State.Reachable)
                State.Reachable = TRUE;
            Conditional(
                Condition, FALSE, [&]() { Statements(Part, 0); }, [&]() {});
            (VOID)DefaultCase;
        }
    }

    if (State.Reachable)
        Break();

    PopCse();
    Loops.pop_back();
    Block = Outer;

    for (size_t Index = 0; Index < Context.Carried.size(); Index++)
    {
        for (const HC_VALUES& Edge : Context.BackEdges)
            Ir.Nodes[Node].Phis[Index].Inputs.push_back(Edge[Index]);
    }
    Ir.Nodes[Node].BackEdges = (UINT)Context.BackEdges.size();
    Ir.Nodes[Node].Exits = (UINT)Context.Exits.size();

    State.Env = Entry;
    State.Reachable = TRUE;
    for (size_t Index = 0; Index < Context.Carried.size(); Index++)
    {
        UINT Value = HC_NONE;
        BOOL Same = TRUE;

        for (const HC_VALUES& Exit : Context.Exits)
        {
            if (Value == HC_NONE)
                Value = Exit[Index];
            else if (Ir.Resolve(Value) != Ir.Resolve(Exit[Index]))
                Same = FALSE;
        }

        if (Value == HC_NONE)
            continue;

        if (!Same)
        {
            HC_IR_PHI Phi;

            Phi.Result = Ir.NewValue(HcValuePhi);
            Ir.Values[Phi.Result].Node = Node;
            Ir.Values[Phi.Result].Wide = Ir.Values[Ir.Resolve(Context.Exits[0][Index])].Wide;
            for (const HC_VALUES& Exit : Context.Exits)
                Phi.Inputs.push_back(Exit[Index]);
            Ir.Nodes[Node].ExitPhis.push_back(Phi);
            Value = Phi.Result;
        }

        State.Env[Context.Carried[Index].first][Context.Carried[Index].second] = Value;
    }
}

/* Signatures */

static D3D_NAME
HcSystemValue(
    _In_ const std::string& Name)
{
    static const struct
    {
        PCSTR Name;
        D3D_NAME Value;
    } Names[] = {
        { "SV_POSITION", D3D_NAME_POSITION },
        { "SV_CLIPDISTANCE", D3D_NAME_CLIP_DISTANCE },
        { "SV_CULLDISTANCE", D3D_NAME_CULL_DISTANCE },
        { "SV_RENDERTARGETARRAYINDEX", D3D_NAME_RENDER_TARGET_ARRAY_INDEX },
        { "SV_VIEWPORTARRAYINDEX", D3D_NAME_VIEWPORT_ARRAY_INDEX },
        { "SV_VERTEXID", D3D_NAME_VERTEX_ID },
        { "SV_PRIMITIVEID", D3D_NAME_PRIMITIVE_ID },
        { "SV_INSTANCEID", D3D_NAME_INSTANCE_ID },
        { "SV_ISFRONTFACE", D3D_NAME_IS_FRONT_FACE },
        { "SV_SAMPLEINDEX", D3D_NAME_SAMPLE_INDEX },
        { "SV_TARGET", D3D_NAME_TARGET },
        { "SV_DEPTH", D3D_NAME_DEPTH },
        { "SV_COVERAGE", D3D_NAME_COVERAGE },
        { "SV_DEPTHGREATEREQUAL", D3D_NAME_DEPTH_GREATER_EQUAL },
        { "SV_DEPTHLESSEQUAL", D3D_NAME_DEPTH_LESS_EQUAL },
        { "SV_STENCILREF", D3D_NAME_STENCIL_REF },
        { "SV_INNERCOVERAGE", D3D_NAME_INNER_COVERAGE },
    };
    std::string Upper = Name;

    for (CHAR& Letter : Upper)
        Letter = (CHAR)toupper((UCHAR)Letter);

    for (const auto& Entry : Names)
    {
        if (Upper == Entry.Name)
            return Entry.Value;
    }

    return D3D_NAME_UNDEFINED;
}

static BOOL
HcIsComputeSystemValue(
    _In_ const std::string& Name)
{
    std::string Upper = Name;

    for (CHAR& Letter : Upper)
        Letter = (CHAR)toupper((UCHAR)Letter);
    return Upper == "SV_DISPATCHTHREADID" || Upper == "SV_GROUPID" || Upper == "SV_GROUPTHREADID" ||
           Upper == "SV_GROUPINDEX" || Upper == "SV_GSINSTANCEID" || Upper == "SV_OUTPUTCONTROLPOINTID" ||
           Upper == "SV_DOMAINLOCATION";
}

BOOL
HcLowerer::MakeElement(
    _In_ const HC_TYPE* Type,
    _In_ const std::string& Name,
    _In_ UINT Index,
    _In_ UINT Storage,
    _In_ BOOL Output,
    _In_ const HC_LOCATION& Location,
    _Inout_ HC_VALUES& Values)
{
    HC_IR_ELEMENT Element;
    std::vector<HC_IR_ELEMENT>& List = ToPatch ? Ir.Patch : Output ? Ir.Outputs : Ir.Inputs;
    UINT Id = (UINT)List.size();
    HC_BASE Base = Type->Base;

    if (Base == HcBaseDouble)
    {
        Diag.Error(&Location, 3687, "doubles cannot be used as shader inputs or outputs. If you need to pass a double between "
                                    "shader stages you must pass it as two uints and use asuint and asdouble to convert "
                                    "between forms");
        return FALSE;
    }

    Element.Name = Name;
    Element.Index = Index;
    Element.Output = Output;
    Element.Components = HcComponentCount(Type);
    Element.Location = Location;
    Element.SystemValue = HcSystemValue(Name);
    {
        std::string Upper = Name;

        for (CHAR& Letter : Upper)
            Letter = (CHAR)toupper((UCHAR)Letter);

        /* Shader model 2 and 3 name their positions, colors and depth without the SV_ prefix */
        if (Model.LegacyMajor != 0 && Output && Model.Stage == 'p' && (Upper == "COLOR" || Upper == "DEPTH"))
            Element.SystemValue = Upper == "COLOR" ? D3D_NAME_TARGET : D3D_NAME_DEPTH;
        if (Model.LegacyMajor != 0 && Output && Model.Stage == 'v' && Upper == "POSITION")
            Element.SystemValue = D3D_NAME_POSITION;

        /* Pixel shaders before 3_0 read texture coordinates and colors only, unread inputs are dropped */
        if (!Output && Model.Stage == 'p' && Model.LegacyMajor != 0 && Model.LegacyMajor < 3 && Upper != "TEXCOORD" &&
            Upper != "COLOR")
        {
            Element.Unsupported = HcFormat("invalid %s input semantic '%s'", HcProfileName(Model).c_str(),
                                           SemanticText.c_str());
            Element.UnsupportedWhere = SemanticWhere;
        }
        if (Output && Model.Stage == 'p' && Element.SystemValue == D3D_NAME_UNDEFINED)
        {
            std::string Profile = HcProfileName(Model);

            if (!Mismatched)
                Diag.Error(&SemanticWhere, 4502, "invalid %s output semantic '%s'", Profile.c_str(), SemanticText.c_str());
            Mismatched = TRUE;
            Failed = TRUE;
        }
        if (Upper == "SV_TESSFACTOR")
        {
            if (Ir.Domain == 1)
                Element.SystemValue = Index == 0 ? D3D_NAME_FINAL_LINE_DENSITY_TESSFACTOR : D3D_NAME_FINAL_LINE_DETAIL_TESSFACTOR;
            else
                Element.SystemValue = Ir.Domain == 3 ? D3D_NAME_FINAL_QUAD_EDGE_TESSFACTOR : D3D_NAME_FINAL_TRI_EDGE_TESSFACTOR;
        }
        else if (Upper == "SV_INSIDETESSFACTOR")
        {
            Element.SystemValue = Ir.Domain == 3 ? D3D_NAME_FINAL_QUAD_INSIDE_TESSFACTOR : D3D_NAME_FINAL_TRI_INSIDE_TESSFACTOR;
        }
        else if (Upper == "SV_PRIMITIVEID" && Model.Stage != 'p')
        {
            Element.Special = TRUE;
        }
    }
    /* Vertex inputs only know the IDs the input assembler generates */
    if (Model.Stage == 'v' && !Output && Element.SystemValue != D3D_NAME_VERTEX_ID &&
        Element.SystemValue != D3D_NAME_INSTANCE_ID)
    {
        Element.SystemValue = D3D_NAME_UNDEFINED;
    }
    Element.Interpolation = Storage & HC_STORE_INTERPOLATION;
    Element.Special = Element.Special || HcIsComputeSystemValue(Name);
    Element.ComponentType = HcIsSignedBase(Base)                 ? D3D_REGISTER_COMPONENT_SINT32
                            : HcIsIntBase(Base) || Base == HcBaseBool ? D3D_REGISTER_COMPONENT_UINT32
                                                                 : D3D_REGISTER_COMPONENT_FLOAT32;
    if (Base == HcBaseMin16Float || Base == HcBaseHalf)
        Element.MinPrecision = Base == HcBaseHalf ? D3D_MIN_PRECISION_DEFAULT : D3D_MIN_PRECISION_FLOAT_16;
    if (Base == HcBaseMin10Float)
        Element.MinPrecision = D3D_MIN_PRECISION_FLOAT_2_8;
    if (Base == HcBaseMin16Int)
        Element.MinPrecision = D3D_MIN_PRECISION_SINT_16;
    if (Base == HcBaseMin16Uint)
        Element.MinPrecision = D3D_MIN_PRECISION_UINT_16;

    /* Pixel shader outputs other than targets and the depth registers are special */
    if (Output && Model.Stage == 'p' &&
        (Element.SystemValue == D3D_NAME_DEPTH || Element.SystemValue == D3D_NAME_COVERAGE ||
         Element.SystemValue == D3D_NAME_DEPTH_GREATER_EQUAL || Element.SystemValue == D3D_NAME_DEPTH_LESS_EQUAL ||
         Element.SystemValue == D3D_NAME_STENCIL_REF))
    {
        Element.Special = FALSE;
    }

    List.push_back(Element);
    for (UINT Component = 0; Component < Element.Components; Component++)
    {
        if (Output)
        {
            OutputSlots.emplace_back(Id, Component);
            continue;
        }

        UINT Value = Ir.NewValue(HcValueInput);

        Ir.Values[Value].Element = Id;
        Ir.Values[Value].Offset = Component;
        Ir.Values[Value].Space = ToPatch ? HC_SPACE_PATCH : ValueSpace;
        Ir.Values[Value].Float = !HcIsIntBase(Base) && Base != HcBaseBool;
        if (Base == HcBaseBool)
            Value = Op2(HcIrINe, Value, Ir.Constant(0));
        Values.push_back(Value);
    }

    return TRUE;
}

/* Group shared variables live in memory; this finds the element and dwords an access touches */
BOOL
HcLowerer::SharedPath(
    _In_ HC_EXPR* Access,
    _Out_ HC_PLACE& Out)
{
    std::vector<HC_EXPR*> Path;
    HC_EXPR* Walk = Access;
    HC_VARIABLE* Variable;
    const HC_TYPE* Type;
    UINT Index = HC_NONE;
    std::vector<UINT> Dwords;

    Out = HC_PLACE();
    while (Walk->Kind == HcExprMember || Walk->Kind == HcExprSwizzle || Walk->Kind == HcExprIndex)
    {
        Path.push_back(Walk);
        Walk = Walk->Args[0];
    }

    if (Walk->Kind != HcExprVariable || !(Walk->Variable->Storage & HC_STORE_GROUPSHARED))
        return FALSE;

    Variable = Walk->Variable;
    Type = Variable->Type;
    Out.Memory = TRUE;
    Out.Resource = TRUE;
    Out.Shared = ResourceOf(Variable);
    Out.Type = Access->Type;

    /* Array dimensions pick the element */
    size_t Step = Path.size();
    while (Step > 0 && Type->Shape == HcShapeArray && Path[Step - 1]->Kind == HcExprIndex)
    {
        HC_VALUES Position = Expr(Path[Step - 1]->Args[1]);

        if (Index == HC_NONE)
            Index = Position[0];
        else
            Index = Op3(HcIrIMad, Index, Ir.Constant(Type->Count), Position[0]);
        Type = Type->Element;
        Step--;
    }

    /* A whole array is not addressed through here; deeper levels pick dwords */
    while (Type->Shape == HcShapeArray)
        return FALSE;

    if (Index == HC_NONE)
        Index = Ir.Constant(0);

    for (UINT Component = 0; Component < HcComponentCount(Type); Component++)
        Dwords.push_back(Component);

    while (Step > 0)
    {
        HC_EXPR* Node = Path[--Step];
        std::vector<UINT> Picked;

        if (Node->Kind == HcExprMember)
        {
            UINT Start = HcFieldStart(Type->Struct, Node->Member);

            Picked.assign(Dwords.begin() + Start, Dwords.begin() + Start + HcComponentCount(Node->Type));
        }
        else if (Node->Kind == HcExprSwizzle)
        {
            for (UINT Lane = 0; Lane < Node->ComponentCount; Lane++)
                Picked.push_back(Dwords[Node->Components[Lane]]);
        }
        else
        {
            HC_VALUES Position = Expr(Node->Args[1]);
            UINT Each = HcComponentCount(Node->Type);

            if (!Ir.IsConst(Position[0]))
                return FALSE;
            Picked.assign(Dwords.begin() + Ir.ConstBits(Position[0]) * Each, Dwords.begin() + (Ir.ConstBits(Position[0]) + 1) * Each);
        }

        Dwords = Picked;
        Type = Node->Type;
    }

    Out.Index = Index;
    Out.Dwords = Dwords;
    return TRUE;
}

/* Local arrays of scalars or vectors are what may live in an indexable temp */
BOOL
HcLowerer::IndexableCandidate(
    _In_opt_ const void* Root)
{
    const HC_VARIABLE* Variable = (const HC_VARIABLE*)Root;
    const HC_TYPE* Element;

    if (Variable == nullptr || Variable->Kind != HcVarLocal || Variable->Buffer != nullptr ||
        (Variable->Storage & (HC_STORE_STATIC | HC_STORE_GROUPSHARED | HC_STORE_UNIFORM)))
    {
        return FALSE;
    }
    if (Variable->Type->Shape != HcShapeArray)
        return FALSE;

    Element = Variable->Type->Element;
    return (Element->Shape == HcShapeScalar || Element->Shape == HcShapeVector) && HcComponentCount(Element) <= 4;
}

/* The x# register of a variable, declared on first use */
UINT
HcLowerer::IndexableId(
    _In_ HC_VARIABLE* Variable)
{
    auto Found = IndexableIds.find(Variable);
    UINT Id;

    if (Found != IndexableIds.end())
        return Found->second;

    Id = (UINT)Ir.Indexables.size();
    Ir.Indexables.emplace_back(HcComponentCount(Variable->Type->Element), Variable->Type->Count);
    Ir.IndexableVariables.push_back(Variable);
    IndexableIds[Variable] = Id;
    return Id;
}

BOOL
HcLowerer::IndexablePath(
    _In_ HC_EXPR* Access,
    _Out_ HC_PLACE& Out)
{
    std::vector<HC_EXPR*> Path;
    HC_EXPR* Walk = Access;
    HC_VARIABLE* Variable;
    UINT Each;
    std::vector<UINT> Dwords;

    Out = HC_PLACE();
    while (Walk->Kind == HcExprMember || Walk->Kind == HcExprSwizzle || Walk->Kind == HcExprIndex)
    {
        Path.push_back(Walk);
        Walk = Walk->Args[0];
    }

    if (Walk->Kind != HcExprVariable || !Indexable.count(Walk->Variable))
        return FALSE;

    Variable = Walk->Variable;
    Each = HcComponentCount(Variable->Type->Element);
    Out.Indexable = IndexableId(Variable);
    Out.Type = Access->Type;

    /* The whole array, element by element */
    if (Path.empty())
    {
        for (UINT Dword = 0; Dword < Each * Variable->Type->Count; Dword++)
            Out.Dwords.push_back(Dword);
        return TRUE;
    }

    if (Path.back()->Kind != HcExprIndex)
        return FALSE;
    Out.Element = Path.back();
    Out.Index = Expr(Path.back()->Args[1])[0];
    for (UINT Dword = 0; Dword < Each; Dword++)
        Dwords.push_back(Dword);

    /* Swizzles and constant component indices pick lanes of the element */
    for (size_t Step = Path.size() - 1; Step-- > 0;)
    {
        HC_EXPR* Node = Path[Step];
        std::vector<UINT> Picked;

        if (Node->Kind == HcExprSwizzle)
        {
            for (UINT Lane = 0; Lane < Node->ComponentCount; Lane++)
                Picked.push_back(Dwords[Node->Components[Lane]]);
        }
        else if (Node->Kind == HcExprIndex)
        {
            HC_VALUES Position = Expr(Node->Args[1]);

            if (!Ir.IsConst(Position[0]) || Ir.ConstBits(Position[0]) >= Dwords.size())
                return FALSE;
            Picked.push_back(Dwords[Ir.ConstBits(Position[0])]);
        }
        else
        {
            return FALSE;
        }
        Dwords = Picked;
    }

    Out.Dwords = Dwords;
    return TRUE;
}

HC_VALUES
HcLowerer::IndexRead(
    _In_ const HC_PLACE& Where)
{
    UINT Each = Ir.Indexables[Where.Indexable].first;
    HC_VALUES Values;

    auto Load = [&](UINT Index, const std::vector<UINT>& Lanes) {
        HC_IR_INST Inst;
        UINT Id;

        Inst.Op = HcIrLoadIndexable;
        Inst.Width = (UINT)Lanes.size();
        Inst.ArgCount = 1;
        Inst.ArgWidth[0] = 1;
        Inst.Args.push_back(Index);
        Inst.Aux = Where.Indexable;
        Inst.Flags = HC_INST_VOLATILE;
        for (UINT Lane = 0; Lane < Lanes.size(); Lane++)
            Inst.Swizzle[Lane] = (UCHAR)Lanes[Lane];
        Id = Emit(Inst);
        for (UINT Lane = 0; Lane < Lanes.size(); Lane++)
            Values.push_back(Ir.Insts[Id].Result[Lane]);
    };

    if (Where.Index != HC_NONE)
    {
        Load(Where.Index, Where.Dwords);
        return Values;
    }

    for (UINT Element = 0; Element * Each < Where.Dwords.size(); Element++)
    {
        std::vector<UINT> Lanes;

        for (UINT Lane = 0; Lane < Each; Lane++)
            Lanes.push_back(Lane);
        Load(Ir.Constant(Element), Lanes);
    }
    return Values;
}

VOID
HcLowerer::IndexWrite(
    _In_ const HC_PLACE& Where,
    _In_ const HC_VALUES& Values)
{
    UINT Each = Ir.Indexables[Where.Indexable].first;

    auto Store2 = [&](UINT Index, const std::vector<UINT>& Lanes, size_t First) {
        HC_IR_INST Inst;

        Inst.Op = HcIrStoreIndexable;
        Inst.Width = 0;
        Inst.ArgCount = 2;
        Inst.ArgWidth[0] = 1;
        Inst.ArgWidth[1] = (UCHAR)Lanes.size();
        Inst.Args.push_back(Index);
        for (size_t Lane = 0; Lane < Lanes.size(); Lane++)
            Inst.Args.push_back(First + Lane < Values.size() ? Values[First + Lane] : Ir.Constant(0));
        Inst.Aux = Where.Indexable;
        Inst.Flags = HC_INST_SIDE_EFFECT;
        for (UINT Lane = 0; Lane < Lanes.size(); Lane++)
            Inst.Swizzle[Lane] = (UCHAR)Lanes[Lane];
        Emit(Inst);
    };

    if (Where.Index != HC_NONE)
    {
        Store2(Where.Index, Where.Dwords, 0);
        return;
    }

    for (UINT Element = 0; Element * Each < Where.Dwords.size(); Element++)
    {
        std::vector<UINT> Lanes;

        for (UINT Lane = 0; Lane < Each; Lane++)
            Lanes.push_back(Lane);
        Store2(Ir.Constant(Element), Lanes, Element * Each);
    }
}

/* A constant array read with a computed index comes from the immediate constant buffer */
HC_VALUES
HcLowerer::IcbRead(
    _In_ const void* Root,
    _In_ const HC_VALUES& Whole,
    _In_ UINT Index,
    _In_ UINT Count,
    _In_ UINT Limit)
{
    HC_VALUES Values;
    std::vector<UINT> Lanes;
    std::vector<size_t> Slots;
    UINT Row;
    auto Found = IcbRows.find(Root);

    /* Shader models 1 to 3 have no immediate constant buffer: pick the element with selects */
    if (Model.LegacyMajor != 0)
    {
        for (UINT Lane = 0; Lane < Count; Lane++)
        {
            UINT Picked = Whole[Lane];

            for (UINT Element = 1; Element < Limit; Element++)
                Picked = Op3(HcIrMovc, Op2(HcIrIEq, Index, Ir.Constant(Element)), Whole[Element * Count + Lane], Picked);
            Values.push_back(Picked);
        }
        return Values;
    }

    if (Found == IcbRows.end())
    {
        Row = (UINT)Ir.ImmediateConstants.size() / 4;
        for (UINT Element = 0; Element < Limit; Element++)
        {
            for (UINT Lane = 0; Lane < 4; Lane++)
                Ir.ImmediateConstants.push_back(Lane < Count ? Ir.ConstBits(Whole[Element * Count + Lane]) : 0);
        }
        IcbRows[Root] = Row;
    }
    else
    {
        Row = Found->second;
    }

    /* Lanes that hold the same value in every element need no load */
    for (UINT Lane = 0; Lane < Count; Lane++)
    {
        BOOL Same = TRUE;

        for (UINT Element = 1; Element < Limit && Same; Element++)
        {
            if (Ir.ConstBits(Whole[Element * Count + Lane]) != Ir.ConstBits(Whole[Lane]))
                Same = FALSE;
        }
        if (Same && Limit > 1)
        {
            Values.push_back(Whole[Lane]);
        }
        else
        {
            Values.push_back(HC_NONE);
            Lanes.push_back(Lane);
            Slots.push_back(Values.size() - 1);
        }
    }

    if (!Lanes.empty())
    {
        HC_IR_INST Inst;
        UINT Id;

        Inst.Op = HcIrLoadIcb;
        Inst.Width = (UINT)Lanes.size();
        Inst.ArgCount = 1;
        Inst.ArgWidth[0] = 1;
        Inst.Args.push_back(Index);
        Inst.Aux = Row;
        for (UINT Lane = 0; Lane < Lanes.size(); Lane++)
            Inst.Swizzle[Lane] = (UCHAR)Lanes[Lane];
        Id = Emit(Inst);
        for (UINT Lane = 0; Lane < Lanes.size(); Lane++)
            Values[Slots[Lane]] = Ir.Insts[Id].Result[Lane];
    }

    return Values;
}

HC_VALUES
HcLowerer::SharedRead(
    _In_ const HC_PLACE& Where)
{
    HC_VALUES Values;

    /* Runs of consecutive dwords come in with one load each */
    for (size_t Start = 0; Start < Where.Dwords.size();)
    {
        size_t End = Start + 1;
        HC_VALUES Loaded;

        while (End < Where.Dwords.size() && End - Start < 4 && Where.Dwords[End] == Where.Dwords[End - 1] + 1)
            End++;

        HC_IR_INST Inst;
        UINT Id;

        Inst.Op = HcIrLdStructured;
        Inst.Width = (UINT)(End - Start);
        Inst.Resource = Where.Shared;
        Inst.ArgCount = 2;
        Inst.ArgWidth[0] = 1;
        Inst.ArgWidth[1] = 1;
        Inst.Args.push_back(Where.Index);
        Inst.Args.push_back(Ir.Constant(Where.Dwords[Start] * 4));
        Inst.Flags = HC_INST_VOLATILE;
        Id = Emit(Inst);
        for (UINT Lane = 0; Lane < End - Start; Lane++)
            Values.push_back(Ir.Insts[Id].Result[Lane]);
        Start = End;
    }

    return Values;
}

VOID
HcLowerer::SharedWrite(
    _In_ const HC_PLACE& Where,
    _In_ const HC_VALUES& Values)
{
    for (size_t Start = 0; Start < Where.Dwords.size() && Start < Values.size();)
    {
        size_t End = Start + 1;
        HC_VALUES Results;

        while (End < Where.Dwords.size() && End - Start < 4 && Where.Dwords[End] == Where.Dwords[End - 1] + 1)
            End++;

        HC_VALUES Index{ Where.Index };
        HC_VALUES Offset{ Ir.Constant(Where.Dwords[Start] * 4) };
        HC_VALUES Data(Values.begin() + Start, Values.begin() + std::min(End, Values.size()));

        ResourceInst(HcIrStoreStructured, 0, Where.Shared, HC_NONE, { Index, Offset, Data }, Results);
        Start = End;
    }
}

/* Interlocked operations on a resource element or group shared memory */
HC_VALUES
HcLowerer::Atomic(
    _In_ UINT Op,
    _In_ HC_EXPR* Destination,
    _In_ const HC_VALUES& Address,
    _In_ const std::vector<HC_VALUES>& Operands,
    _In_ BOOL WantResult)
{
    HC_IR_INST Inst;
    HC_PLACE Where;
    HC_VALUES Location = Address;
    UINT Resource = HC_NONE;
    UINT Id;

    if (Destination != nullptr)
    {
        if (!Place(Destination, Where) || !Where.Resource)
        {
            Diag.Error(&Destination->Location, 3671, "interlocked targets must be groupshared or UAV elements");
            Failed = TRUE;
            return HC_VALUES();
        }

        if (Where.Memory)
        {
            Resource = Where.Shared;
            Location = HC_VALUES{ Where.Index, Ir.Constant(Where.Dwords.empty() ? 0 : Where.Dwords[0] * 4) };
        }
        else
        {
            Resource = ResourceIndex(Where.Object, nullptr);
            if (Resource == HC_NONE)
                return HC_VALUES();
            Location = Where.Address;
            if (Ir.Resources[Resource].Type == D3D_SIT_UAV_RWSTRUCTURED)
                Location.push_back(Ir.Constant(Where.ByteOffset));
        }
    }

    Inst.Op = WantResult ? HcIrImmAtomic : HcIrAtomic;
    Inst.Width = WantResult ? 1 : 0;
    Inst.Resource = Resource;
    Inst.Aux = Op;
    Inst.Aux2 = Destination != nullptr && HcIsSignedBase(Destination->Type->Base) ? 1 : 0;
    Inst.Flags = HC_INST_SIDE_EFFECT;
    Inst.ArgCount = (UCHAR)(1 + Operands.size());
    Inst.ArgWidth[0] = (UCHAR)Location.size();
    Inst.Args = Location;
    for (size_t Index = 0; Index < Operands.size(); Index++)
    {
        Inst.ArgWidth[1 + Index] = (UCHAR)Operands[Index].size();
        Inst.Args.insert(Inst.Args.end(), Operands[Index].begin(), Operands[Index].end());
    }

    Id = Emit(Inst);
    if (!WantResult)
        return HC_VALUES();
    return HC_VALUES{ Ir.Insts[Id].Result[0] };
}

/* One value per constant buffer component so repeated reads fold together */
UINT
HcLowerer::BufferValue(
    _In_ UINT Buffer,
    _In_ UINT Offset,
    _In_ BOOL Wide,
    _In_ UINT Item)
{
    auto Found = BufferValues.find(std::make_tuple(Buffer, Item, Offset));
    UINT Value;

    /* Unroll attempts that were rolled back may have dropped the cached value */
    if (Found != BufferValues.end() && Found->second < Ir.Values.size() && Ir.Values[Found->second].Kind == HcValueBuffer &&
        Ir.Values[Found->second].Element == Buffer && Ir.Values[Found->second].Offset == Offset &&
        Ir.Values[Found->second].ArrayIndex == Item)
    {
        return Found->second;
    }

    Value = Ir.NewValue(HcValueBuffer);
    Ir.Values[Value].Element = Buffer;
    Ir.Values[Value].Offset = Offset;
    Ir.Values[Value].Wide = Wide;
    Ir.Values[Value].ArrayIndex = Item;
    BufferValues[std::make_tuple(Buffer, Item, Offset)] = Value;
    return Value;
}

/* The same input read from another vertex, keeping the bool test around it */
UINT
HcLowerer::PerVertex(
    _In_ UINT Value,
    _In_ UINT Vertex)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];
    UINT Copy;

    if (Info.Kind == HcValueInst)
    {
        UINT Source = PerVertex(Ir.Insts[Info.Inst].Args[0], Vertex);

        return Op2(HcIrINe, Source, Ir.Constant(0));
    }

    if (Info.Kind != HcValueInput)
        return Value;

    if (Vertex == 0 && Info.Space == ValueSpace)
    {
        Ir.Values[Value].Vertex = 0;
        return Value;
    }

    Copy = Ir.NewValue(HcValueInput);
    Ir.Values[Copy] = Ir.Values[Value];
    Ir.Values[Copy].Vertex = Vertex;
    Ir.Values[Copy].Space = ValueSpace;
    return Copy;
}

/* The same control point input read from the point Index names */
UINT
HcLowerer::RelativePoint(
    _In_ UINT Value,
    _In_ UINT Index)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];
    UINT Copy;

    if (Info.Kind == HcValueInst)
        return Op2(HcIrINe, RelativePoint(Ir.Insts[Info.Inst].Args[0], Index), Ir.Constant(0));
    if (Info.Kind != HcValueInput)
        return Value;

    auto Found = RelativePoints.find(std::make_pair(Value, Index));
    if (Found != RelativePoints.end() && Found->second < Ir.Values.size() && Ir.Values[Found->second].Index == Index)
        return Found->second;

    Copy = Ir.NewValue(HcValueInput);
    Ir.Values[Copy] = Ir.Values[Value];
    Ir.Values[Copy].Vertex = 0;
    Ir.Values[Copy].Index = Index;
    RelativePoints[std::make_pair(Value, Index)] = Copy;
    return Copy;
}

/* Flattens a parameter into signature elements, structs by member semantics */
BOOL
HcLowerer::AddElements(
    _In_ const HC_TYPE* Type,
    _In_ const HC_SEMANTIC& Semantic,
    _In_ UINT Storage,
    _In_ BOOL Output,
    _In_ const HC_LOCATION& Location,
    _Inout_ HC_VALUES& Values,
    _Inout_ UINT& NextIndex,
    _In_ BOOL Inherit)
{
    if (!Semantic.Text.empty())
    {
        SemanticWhere = Semantic.Location;
        SemanticText = Semantic.Text;
    }

    if (Type->Shape == HcShapeStruct)
    {
        for (const HC_FIELD& Field : Type->Struct->Fields)
        {
            HC_SEMANTIC FieldSemantic = Field.Semantic;
            UINT Index = FieldSemantic.Index;

            if (Inherit || FieldSemantic.Text.empty())
            {
                if (Semantic.Text.empty() && FieldSemantic.Text.empty())
                {
                    if (Field.Type->Shape == HcShapeStruct)
                    {
                        if (!AddElements(Field.Type, FieldSemantic, Storage | Field.Storage, Output, Field.Location,
                                         Values, Index, FALSE))
                            return FALSE;
                        continue;
                    }

                    Diag.Error(HcSignatureWhere(&Field.Location), 3502, "'%s': input parameter '%s' missing semantics",
                               Frames.empty() ? "" : Frames[0].Function->Name.c_str(), Field.Name.c_str());
                    Failed = TRUE;
                    return FALSE;
                }
                if (!Semantic.Text.empty())
                {
                    FieldSemantic = Semantic;
                    FieldSemantic.Index = NextIndex;
                }
            }

            Index = FieldSemantic.Index;
            if (!AddElements(Field.Type, FieldSemantic, Storage | Field.Storage, Output, Field.Location, Values,
                             Index, !Semantic.Text.empty() && (Inherit || Field.Semantic.Text.empty())))
            {
                return FALSE;
            }
            if (!Semantic.Text.empty())
                NextIndex = Index;
        }
        return TRUE;
    }

    if (Semantic.Text.empty())
        return FALSE;

    if (Type->Shape == HcShapeArray)
    {
        std::vector<HC_IR_ELEMENT>& List = ToPatch ? Ir.Patch : Output ? Ir.Outputs : Ir.Inputs;
        UINT Index = Semantic.Index;
        size_t First = List.size();

        for (UINT Element = 0; Element < Type->Count; Element++)
        {
            HC_SEMANTIC Item = Semantic;

            Item.Index = Index;
            if (!AddElements(Type->Element, Item, Storage, Output, Location, Values, Index, TRUE))
                return FALSE;
        }
        for (size_t Item = First; Item < List.size(); Item++)
            List[Item].Array = TRUE;
        NextIndex = Index;
        return TRUE;
    }

    if (Type->Shape == HcShapeMatrix)
    {
        HC_VALUES Rows;
        BOOL RowMajor = HcIsRowMajor(Type);
        UINT Vectors = RowMajor ? Type->Rows : Type->Columns;
        UINT Length = RowMajor ? Type->Columns : Type->Rows;
        std::vector<HC_VALUES> Parts;

        for (UINT Vector = 0; Vector < Vectors; Vector++)
        {
            HC_VALUES Part;

            MakeElement(Program.Vector(Type->Base, Length), Semantic.Name, Semantic.Index + Vector, Storage, Output,
                        Location, Part);
            Parts.push_back(Part);
        }

        if (!Output)
        {
            for (UINT Row = 0; Row < Type->Rows; Row++)
            {
                for (UINT Column = 0; Column < Type->Columns; Column++)
                    Values.push_back(RowMajor ? Parts[Row][Column] : Parts[Column][Row]);
            }
        }
        else
        {
            /* Output slots were appended vector by vector; reorder to row major component order */
            size_t Base = OutputSlots.size() - Vectors * Length;
            std::vector<std::pair<UINT, UINT>> Slots(OutputSlots.begin() + Base, OutputSlots.end());

            OutputSlots.resize(Base);
            for (UINT Row = 0; Row < Type->Rows; Row++)
            {
                for (UINT Column = 0; Column < Type->Columns; Column++)
                    OutputSlots.push_back(RowMajor ? Slots[Row * Length + Column] : Slots[Column * Length + Row]);
            }
        }

        NextIndex = Semantic.Index + Vectors;
        return TRUE;
    }

    MakeElement(Type, Semantic.Name, Semantic.Index, Storage, Output, Location, Values);
    NextIndex = Semantic.Index + 1;
    return TRUE;
}

BOOL
HcLowerer::Run(
    _In_ HC_FUNCTION* Entry)
{
    HC_FRAME Frame;
    std::vector<std::pair<HC_VARIABLE*, UINT>> OutputParameters;
    HC_VALUES Result;

    Ir.Entry = Ir.NewBlock();
    Ir.SiteFunction = Entry;
    Block = Ir.Entry;
    PushCse();

    Keys.push_back(0);
    Frame.Function = Entry;
    Frame.ReturnedKey = &Keys.back();
    Keys.push_back(0);
    Frame.ValueKey = &Keys.back();
    Frames.push_back(Frame);
    CallStack.push_back(Entry);

    /* Shader models 1 to 3 keep no half uniforms unless the compatibility flag treats them as float */
    if (Model.LegacyMajor != 0 && !(Model.Flags1 & D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY))
    {
        for (HC_VARIABLE* Variable : Program.Globals)
        {
            const HC_TYPE* Leaf = Variable->Type;
            HC_LOCATION Where = Variable->Location;

            while (Leaf->Shape == HcShapeArray)
                Leaf = Leaf->Element;
            if (Variable->Buffer == nullptr || !HcIsNumeric(Leaf) || Leaf->Base != HcBaseHalf)
                continue;
            Where.EndLine = Where.Line;
            Where.EndColumn = Where.Column;
            Diag.Error(&Where, 3650,
                       "'%s': global variables cannot use the 'half' type in %s. To treat this variable as a float, use the "
                       "backwards compatibility flag.",
                       Variable->Name.c_str(), HcProfileName(Model).c_str());
            Failed = TRUE;
        }
    }

    /* Tessellator state from the attributes */
    {
        const HC_FUNCTION_ATTRIBUTES& Attributes = Entry->Attributes;

        Ir.Domain = Attributes.Domain == "isoline" ? 1 : Attributes.Domain == "tri" ? 2 : Attributes.Domain == "quad" ? 3 : 0;
        Ir.Partitioning = Attributes.Partitioning == "integer"           ? 1
                          : Attributes.Partitioning == "pow2"            ? 2
                          : Attributes.Partitioning == "fractional_odd"  ? 3
                          : Attributes.Partitioning == "fractional_even" ? 4
                                                                         : 0;
        Ir.OutputPrimitive = Attributes.OutputTopology == "point"          ? 1
                             : Attributes.OutputTopology == "line"         ? 2
                             : Attributes.OutputTopology == "triangle_cw"  ? 3
                             : Attributes.OutputTopology == "triangle_ccw" ? 4
                                                                           : 0;
        Ir.OutputControlPoints = Attributes.OutputControlPoints;
        Ir.MaxTessFactor = Attributes.MaxTessFactor;
        Ir.HasMaxTessFactor = Attributes.HasMaxTessFactor;
    }

    AssignClassTypes();

    /* The reference compiler gives up on interfaces in shader model 5.1 */
    if (!Program.InterfaceVariables.empty() && Model.Major == 5 && Model.Minor == 1)
    {
        Diag.AddRaw("internal error: compilation aborted unexpectedly\n");
        return FALSE;
    }

    /* Before shader model 5 a double variable is an error by itself; before d3dcompiler_42 the message is shorter */
    if (Model.Major < 5 || Model.Level9 || Model.LegacyMajor != 0 || HcVersion.Number <= 40)
    {
        for (HC_VARIABLE* Variable : Program.Globals)
        {
            const HC_TYPE* Leaf = Variable->Type;

            while (Leaf->Shape == HcShapeArray)
                Leaf = Leaf->Element;
            if (HcIsNumeric(Leaf) && Leaf->Base == HcBaseDouble)
            {
                Diag.Error(&Variable->Location, 3651, HcVersion.Number >= 42 ? "'%s': %s does not support doubles as a storage type" :
                           "'%s': %s does not support doubles", Variable->Name.c_str(), HcProfileName(Model).c_str());
                return FALSE;
            }
        }
    }

    if ((Model.Stage == 'h' || Model.Stage == 'd') && !PatchParameters(Entry, FALSE))
        return FALSE;

    /* Inputs */
    for (HC_VARIABLE* Parameter : Entry->Parameters)
    {
        HC_VALUES Values;
        UINT Index = Parameter->Semantic.Index;

        if (State.Env.count(Parameter) != 0)
            continue;

        if (Parameter->Type->Shape == HcShapeObject)
        {
            HC_OBJECT Object = Parameter->Type->Object;
            HC_VALUES Ignored;
            UINT Slot = Parameter->Semantic.Index;
            size_t First = OutputSlots.size();
            UINT Handle;

            if (Object < HcObjectPointStream || Object > HcObjectTriangleStream)
                continue;

            /* The stream's vertex type becomes the output signature */
            if (!AddElements(Parameter->Type->Inner, Parameter->Semantic, 0, TRUE, Parameter->Location, Ignored, Slot, FALSE))
            {
                Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': output parameter '%s' missing semantics", Entry->Name.c_str(),
                           Parameter->Name.c_str());
                Failed = TRUE;
                break;
            }

            for (size_t Index2 = First; Index2 < OutputSlots.size(); Index2++)
            {
                HC_IR_OUTPUT Slot2;

                Slot2.Element = OutputSlots[Index2].first;
                Slot2.Component = OutputSlots[Index2].second;
                Ir.StreamSlots.push_back(Slot2);
            }
            OutputSlots.resize(First);

            Ir.OutputTopology = Object == HcObjectPointStream ? D3D10_SB_PRIMITIVE_TOPOLOGY_POINTLIST
                                : Object == HcObjectLineStream ? D3D10_SB_PRIMITIVE_TOPOLOGY_LINESTRIP
                                                               : D3D10_SB_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
            Handle = Ir.NewValue(HcValueResource);
            Ir.Values[Handle].Bits = HC_NONE;
            State.Env[Parameter] = HC_VALUES{ Handle };
            continue;
        }

        /* Geometry shader vertices: one set of elements read once per vertex */
        if (Model.Stage == 'g' && Parameter->Type->Shape == HcShapeArray && (Parameter->Storage & HC_STORE_PRIMITIVE))
        {
            HC_VALUES First;
            UINT Vertices = Parameter->Type->Count;

            Ir.InputVertices = Vertices;
            Ir.InputPrimitive = (Parameter->Storage & HC_STORE_POINT)         ? D3D10_SB_PRIMITIVE_POINT
                                : (Parameter->Storage & HC_STORE_LINE)        ? D3D10_SB_PRIMITIVE_LINE
                                : (Parameter->Storage & HC_STORE_TRIANGLE)    ? D3D10_SB_PRIMITIVE_TRIANGLE
                                : (Parameter->Storage & HC_STORE_LINEADJ)     ? D3D10_SB_PRIMITIVE_LINE_ADJ
                                                                              : D3D10_SB_PRIMITIVE_TRIANGLE_ADJ;
            if (!AddElements(Parameter->Type->Element, Parameter->Semantic, Parameter->Storage, FALSE, Parameter->Location,
                             First, Index, FALSE))
            {
                Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': input parameter '%s' missing semantics", Entry->Name.c_str(),
                           Parameter->Name.c_str());
                Failed = TRUE;
                break;
            }

            for (UINT Vertex = 0; Vertex < Vertices; Vertex++)
            {
                for (UINT Value : First)
                    Values.push_back(PerVertex(Value, Vertex));
            }
            State.Env[Parameter] = Values;
            continue;
        }

        if ((Parameter->Storage & HC_STORE_IN) || !(Parameter->Storage & HC_STORE_OUT))
        {
            if ((Parameter->Storage & HC_STORE_UNIFORM) && Model.Uniforms != nullptr &&
                Model.Uniforms->count(Parameter) != 0)
            {
                for (const HC_SCALAR& Value : Model.Uniforms->at(Parameter))
                    Values.push_back(Ir.Constant(Value.Uint));
                State.Env[Parameter] = Values;
                continue;
            }

            /* Placed in the constants already; reads go through the buffer */
            if ((Parameter->Storage & HC_STORE_UNIFORM) && Parameter->Buffer != nullptr)
                continue;

            if (Parameter->Storage & HC_STORE_UNIFORM)
            {
                Diag.Error(&Parameter->Location, 4500, "uniform entry point parameters are not supported yet");
                Failed = TRUE;
                break;
            }

            if (!AddElements(Parameter->Type, Parameter->Semantic, Parameter->Storage, FALSE, Parameter->Location, Values,
                             Index, FALSE))
            {
                if (!Failed)
                {
                    Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': input parameter '%s' missing semantics",
                               Entry->Name.c_str(), Parameter->Name.c_str());
                    Failed = TRUE;
                }
                break;
            }
            State.Env[Parameter] = Values;
        }
        else
        {
            State.Env[Parameter] = Undefined(Parameter->Type);
        }
    }

    State.Env[Frame.ReturnedKey] = HC_VALUES{ Ir.Constant(0) };
    State.Env[Frame.ValueKey] = Zeroes(Entry->ReturnType);
    Ir.MaxVertices = Entry->Attributes.MaxVertexCount;

    if (!Failed)
        Statement(Entry->Body);

    if (Failed)
        return FALSE;

    /* Without a return statement the final ret belongs to the closing brace */
    if (Ir.ReturnSite == HC_NONE && Entry->Body != nullptr)
    {
        UINT Saved = Ir.Site;

        HcSiteAtEnd(Ir, Entry->Body);
        Ir.ReturnSite = Ir.Site;
        Ir.Site = Saved;
    }

    State.Reachable = TRUE;
    Result = State.Env[Frame.ValueKey];

    /* Outputs: the return value first, then out parameters */
    if (Entry->ReturnType->Shape != HcShapeVoid)
    {
        HC_VALUES Ignored;
        UINT Index = Entry->Semantic.Index;
        size_t First = OutputSlots.size();

        if (!AddElements(Entry->ReturnType, Entry->Semantic, 0, TRUE, Entry->NameLocation, Ignored, Index, FALSE))
        {
            HC_LOCATION Where = Entry->NameLocation;

            /* The reference reports this from the end of the name to the closing parenthesis, older versions at the name */
            Where.HasPoint = TRUE;
            Where.PointLine = Where.Line;
            Where.PointColumn = Where.Column;
            Where.Column = Where.EndColumn;
            Where.EndLine = Entry->CloseLocation.EndLine;
            Where.EndColumn = Entry->CloseLocation.EndColumn;
            Diag.Error(HcSignatureWhere(&Where), 3503, "'%s': function return value missing semantics", Entry->Name.c_str());
            return FALSE;
        }

        for (size_t Slot = First; Slot < OutputSlots.size() && Slot - First < Result.size(); Slot++)
        {
            HC_IR_OUTPUT Write;

            Write.Element = OutputSlots[Slot].first;
            Write.Component = OutputSlots[Slot].second;
            Write.Value = Ir.Resolve(Result[Slot - First]);
            if (Write.Value == UndefinedValue)
                Uninitialized = TRUE;
            else
                Ir.Writes.push_back(Write);
        }
    }

    for (HC_VARIABLE* Parameter : Entry->Parameters)
    {
        HC_VALUES Ignored;
        HC_VALUES Values;
        UINT Index = Parameter->Semantic.Index;
        size_t First = OutputSlots.size();

        if (!(Parameter->Storage & HC_STORE_OUT) || Parameter->Type->Shape == HcShapeObject)
            continue;

        if (!AddElements(Parameter->Type, Parameter->Semantic, Parameter->Storage, TRUE, Parameter->Location, Ignored,
                         Index, FALSE))
        {
            Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': output parameter '%s' missing semantics", Entry->Name.c_str(),
                       Parameter->Name.c_str());
            return FALSE;
        }

        Values = State.Env[Parameter];
        for (size_t Slot = First; Slot < OutputSlots.size() && Slot - First < Values.size(); Slot++)
        {
            HC_IR_OUTPUT Write;

            Write.Element = OutputSlots[Slot].first;
            Write.Component = OutputSlots[Slot].second;
            Write.Value = Ir.Resolve(Values[Slot - First]);
            if (Write.Value == UndefinedValue)
                Uninitialized = TRUE;
            else
                Ir.Writes.push_back(Write);
        }
    }

    /* Output components nothing wrote stay unwritten */
    if (Uninitialized)
    {
        HC_LOCATION Where = Entry->NameLocation;

        /* Older versions report it at the name */
        Where.HasPoint = TRUE;
        Where.PointLine = Where.Line;
        Where.PointColumn = Where.Column;
        Where.Column = Where.EndColumn;
        Where.EndLine = Entry->Semantic.Text.empty() ? Entry->CloseLocation.EndLine : Entry->Semantic.Location.EndLine;
        Where.EndColumn = Entry->Semantic.Text.empty() ? Entry->CloseLocation.EndColumn : Entry->Semantic.Location.EndColumn;
        Diag.Warning(&Where, 3578, "Output value '%s' is not completely initialized", Entry->Name.c_str());
    }

    if (Model.Stage == 'h' && !Failed)
        LowerPatchFunction(Entry);

    return !Failed;
}

/* Patch parameters of hull and domain shaders: control points, patch constants and their system values */
BOOL
HcLowerer::PatchParameters(
    _In_ HC_FUNCTION* Function,
    _In_ BOOL PatchFunction)
{
    for (HC_VARIABLE* Parameter : Function->Parameters)
    {
        const HC_TYPE* Type = Parameter->Type;
        HC_VALUES Values;
        UINT Index = Parameter->Semantic.Index;

        if (Type->Shape == HcShapeObject && (Type->Object == HcObjectInputPatch || Type->Object == HcObjectOutputPatch))
        {
            UINT Points = Type->Samples;
            HC_VALUES First;

            if (Type->Object == HcObjectOutputPatch && PatchFunction)
            {
                /* The control point phase outputs, read back per point */
                for (UINT Point = 0; Point < Points; Point++)
                {
                    for (auto& Slot : ControlSlots)
                    {
                        UINT Value = Ir.NewValue(HcValueInput);

                        Ir.Values[Value].Element = Slot.first;
                        Ir.Values[Value].Offset = Slot.second;
                        Ir.Values[Value].Vertex = Point;
                        Ir.Values[Value].Space = HC_SPACE_CONTROL_OUT;
                        Values.push_back(Value);
                    }
                }
                State.Env[Parameter] = Values;
                continue;
            }

            if (PatchFunction)
            {
                /* The same input control points as the control point phase, read through vicp */
                ValueSpace = HC_SPACE_CONTROL_IN;
                for (UINT Point = 0; Point < Points; Point++)
                {
                    for (UINT Value : PatchTemplate)
                        Values.push_back(PerVertex(Value, Point));
                }
                ValueSpace = HC_SPACE_INPUT;
                State.Env[Parameter] = Values;
                continue;
            }

            ValueSpace = Model.Stage == 'd' ? HC_SPACE_CONTROL_IN : HC_SPACE_INPUT;
            Ir.InputControlPoints = Points;
            if (!AddElements(Type->Inner, Parameter->Semantic, Parameter->Storage, FALSE, Parameter->Location, First, Index,
                             FALSE))
            {
                ValueSpace = HC_SPACE_INPUT;
                Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': input parameter '%s' missing semantics", Function->Name.c_str(),
                           Parameter->Name.c_str());
                Failed = TRUE;
                return FALSE;
            }
            PatchTemplate = First;
            for (UINT Point = 0; Point < Points; Point++)
            {
                for (UINT Value : First)
                    Values.push_back(PerVertex(Value, Point));
            }
            ValueSpace = HC_SPACE_INPUT;
            State.Env[Parameter] = Values;
            continue;
        }

        /* Domain shader patch constants come in through vpc */
        if (Model.Stage == 'd' && !PatchFunction)
        {
            std::string Upper = Parameter->Semantic.Name;

            for (CHAR& Letter : Upper)
                Letter = (CHAR)toupper((UCHAR)Letter);
            if (Upper == "SV_DOMAINLOCATION" || Upper == "SV_PRIMITIVEID")
                continue;

            ToPatch = TRUE;
            if (!AddElements(Type, Parameter->Semantic, Parameter->Storage, FALSE, Parameter->Location, Values, Index, FALSE))
            {
                ToPatch = FALSE;
                Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': input parameter '%s' missing semantics", Function->Name.c_str(),
                           Parameter->Name.c_str());
                Failed = TRUE;
                return FALSE;
            }
            ToPatch = FALSE;
            State.Env[Parameter] = Values;
        }
    }

    return TRUE;
}

/* The patch constant function of a hull shader becomes its own block */
VOID
HcLowerer::LowerPatchFunction(
    _In_ HC_FUNCTION* Entry)
{
    HC_FUNCTION* Function = nullptr;
    HC_FRAME Frame;
    HC_VALUES Result;
    UINT EntryReturn;

    for (HC_FUNCTION* Candidate : Program.Functions)
    {
        if (Candidate->Name == Entry->Attributes.PatchConstantFunction && Candidate->Defined)
            Function = Candidate;
    }

    if (Function == nullptr)
    {
        Diag.Error(&Entry->NameLocation, 3502, "'%s': patch constant function not found",
                   Entry->Attributes.PatchConstantFunction.c_str());
        Failed = TRUE;
        return;
    }

    FindForkOnly(Entry, Function);

    /* Every UAV element the program declares becomes an empty join phase */
    for (HC_VARIABLE* Variable : Program.Globals)
    {
        const HC_TYPE* Leaf = Variable->Type;
        UINT Count = 1;

        if (Variable->Storage & HC_STORE_STATIC)
            continue;
        while (Leaf->Shape == HcShapeArray)
        {
            Count *= Leaf->Count;
            Leaf = Leaf->Element;
        }
        if (Leaf->Shape == HcShapeObject && Leaf->Object >= HcObjectRWTexture1D && Leaf->Object <= HcObjectConsumeStructuredBuffer)
            Ir.EmptyJoins += Count;
    }

    /* Control point outputs in the order the entry point returned them */
    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        ControlSlots.emplace_back(Write.Element, Write.Component);

    Ir.PatchEntry = Ir.NewBlock();
    Block = Ir.PatchEntry;
    State = HC_STATE();
    Cse.clear();
    PushCse();
    NoCse = !(Model.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION);

    /* The local every return statement hands back */
    {
        std::function<VOID(HC_STMT*)> Find;
        BOOL Single = TRUE;

        Find = [&](HC_STMT* Stmt) {
            if (Stmt == nullptr)
                return;
            if (Stmt->Kind == HcStmtReturn)
            {
                if (Stmt->Expr == nullptr || Stmt->Expr->Kind != HcExprVariable || Stmt->Expr->Variable->Kind != HcVarLocal ||
                    (PatchReturn != nullptr && PatchReturn != Stmt->Expr->Variable))
                {
                    Single = FALSE;
                }
                else
                {
                    PatchReturn = Stmt->Expr->Variable;
                }
            }
            Find(Stmt->Init);
            Find(Stmt->Body);
            Find(Stmt->Else);
            for (HC_STMT* Child : Stmt->List)
                Find(Child);
        };
        Find(Function->Body);
        if (!Single || !NoCse)
            PatchReturn = nullptr;
    }

    Keys.push_back(0);
    Frame.Function = Function;
    Frame.ReturnedKey = &Keys.back();
    Keys.push_back(0);
    Frame.ValueKey = &Keys.back();
    Frames.clear();
    Frames.push_back(Frame);
    CallStack.clear();
    CallStack.push_back(Function);

    /* Debug information sees the patch function as a call at the end of the entry point */
    EntryReturn = Ir.ReturnSite;
    HcSiteAtEnd(Ir, Entry->Body);
    Ir.PatchCaller = Ir.Site;
    Ir.Site = HC_NONE;
    Ir.SiteCaller = Ir.PatchCaller;
    Ir.SiteFunction = Function;
    Ir.ReturnSite = HC_NONE;

    if (!PatchParameters(Function, TRUE))
        return;

    for (HC_VARIABLE* Parameter : Function->Parameters)
    {
        HC_VALUES Values;
        UINT Index = Parameter->Semantic.Index;

        if (State.Env.count(Parameter) != 0)
            continue;
        if (!AddElements(Parameter->Type, Parameter->Semantic, Parameter->Storage, FALSE, Parameter->Location, Values, Index,
                         FALSE))
        {
            Diag.Error(HcSignatureWhere(&Parameter->Location), 3502, "'%s': input parameter '%s' missing semantics", Function->Name.c_str(),
                       Parameter->Name.c_str());
            Failed = TRUE;
            return;
        }
        State.Env[Parameter] = Values;
    }

    State.Env[Frame.ReturnedKey] = HC_VALUES{ Ir.Constant(0) };
    State.Env[Frame.ValueKey] = Zeroes(Function->ReturnType);
    Statement(Function->Body);
    if (Failed)
        return;

    Result = State.Env[Frame.ValueKey];
    PatchReturn = nullptr;
    Ir.PatchReturnSite = Ir.ReturnSite;
    Ir.ReturnSite = EntryReturn;
    Ir.SiteCaller = HC_NONE;
    Ir.SiteFunction = Entry;

    /* What is returned is the stored value, not a read of it */
    for (UINT& Value : Result)
    {
        UINT Resolved = Ir.Resolve(Value);

        if (Ir.Values[Resolved].Kind == HcValueInst && (Ir.Insts[Ir.Values[Resolved].Inst].Flags & HC_INST_OUTPUT_READ))
            Value = Ir.Resolve(Ir.Insts[Ir.Values[Resolved].Inst].Args[0]);
    }
    {
        HC_VALUES Ignored;
        UINT Index = Function->Semantic.Index;
        size_t First = OutputSlots.size();

        ToPatch = TRUE;
        if (!AddElements(Function->ReturnType, Function->Semantic, 0, TRUE, Function->NameLocation, Ignored, Index, FALSE))
        {
            ToPatch = FALSE;
            Diag.Error(HcSignatureWhere(&Function->NameLocation), 3503, "'%s': function return value missing semantics", Function->Name.c_str());
            Failed = TRUE;
            return;
        }
        ToPatch = FALSE;

        BOOL Partial = FALSE;

        for (size_t Slot = First; Slot < OutputSlots.size() && Slot - First < Result.size(); Slot++)
        {
            HC_IR_OUTPUT Write;

            Write.Element = OutputSlots[Slot].first;
            Write.Component = OutputSlots[Slot].second;
            Write.Value = Ir.Resolve(Result[Slot - First]);
            if (Write.Value != UndefinedValue)
                Ir.PatchWrites.push_back(Write);
            else
                Partial = TRUE;
        }

        /* Patch constants nothing wrote get the same warning as the control point outputs */
        if (Partial)
        {
            HC_LOCATION Where = Function->NameLocation;

            Where.HasPoint = TRUE;
            Where.PointLine = Where.Line;
            Where.PointColumn = Where.Column;
            Where.Column = Where.EndColumn;
            Where.EndLine = Function->Semantic.Text.empty() ? Function->CloseLocation.EndLine : Function->Semantic.Location.EndLine;
            Where.EndColumn =
                Function->Semantic.Text.empty() ? Function->CloseLocation.EndColumn : Function->Semantic.Location.EndColumn;
            Diag.Warning(&Where, 3578, "Output value '%s' is not completely initialized", Function->Name.c_str());
        }
    }
}

/* The copies NonUniformResourceIndex made have done their job once the operands are marked */
static VOID
HcDropNonUniformMarks(
    _Inout_ HcIr& Ir)
{
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead || !(Inst.Flags & HC_INST_NONUNIFORM))
            continue;
        Ir.Replaced[Inst.Result[0]] = Ir.Resolve(Inst.Args[0]);
        Inst.Dead = TRUE;
    }
}

BOOL
HcLowerProgram(
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ HcIr& Ir)
{
    HcLowerer Lowerer(Program, Target, Diag, Ir);
    std::set<HC_VARIABLE*> Arrays;
    HcDiagnostics Quiet;
    BOOL Ok;

    if (!Lowerer.Run(Entry))
        return FALSE;
    if (Lowerer.WantIndexable.empty())
    {
        HcDropNonUniformMarks(Ir);
        return TRUE;
    }

    /* Arrays indexed with computed values go to x# registers, which takes a second pass */
    Arrays = Lowerer.WantIndexable;
    Ir = HcIr();
    {
        HcLowerer Again(Program, Target, Quiet, Ir);

        Again.Indexable = Arrays;
        Ok = Again.Run(Entry);
    }
    HcDropNonUniformMarks(Ir);
    return Ok;
}
