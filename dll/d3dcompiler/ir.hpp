/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Scalar SSA intermediate form with structured control flow
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "hlsl.hpp"

#include <set>

#define HC_NONE 0xFFFFFFFFu

/* Operations; lane ops work on each component independently */
enum HC_IR_OP
{
    /* Float lane ops */
    HcIrMov,
    HcIrAdd,
    HcIrMul,
    HcIrMad,
    HcIrDiv,
    HcIrMin,
    HcIrMax,
    HcIrNeg,
    HcIrAbs,
    HcIrSat,
    HcIrFrc,
    HcIrRoundNi,
    HcIrRoundPi,
    HcIrRoundNe,
    HcIrRoundZ,
    HcIrSqrt,
    HcIrRsq,
    HcIrRcp,
    HcIrExp,
    HcIrLog,
    HcIrSin,
    HcIrCos,
    HcIrDerivRtx,
    HcIrDerivRty,
    HcIrDerivRtxCoarse,
    HcIrDerivRtyCoarse,
    HcIrDerivRtxFine,
    HcIrDerivRtyFine,
    HcIrEq,
    HcIrNe,
    HcIrLt,
    HcIrGe,
    /* Integer lane ops */
    HcIrIAdd,
    HcIrIMul,
    HcIrIMad,
    HcIrINeg,
    HcIrIMin,
    HcIrIMax,
    HcIrUMin,
    HcIrUMax,
    HcIrUDiv,
    HcIrURem,
    HcIrIShl,
    HcIrIShr,
    HcIrUShr,
    HcIrAnd,
    HcIrOr,
    HcIrXor,
    HcIrNot,
    HcIrIEq,
    HcIrINe,
    HcIrILt,
    HcIrIGe,
    HcIrULt,
    HcIrUGe,
    HcIrFtoI,
    HcIrFtoU,
    HcIrItoF,
    HcIrUtoF,
    HcIrF32ToF16,
    HcIrF16ToF32,
    HcIrCountBits,
    HcIrFirstBitHi,
    HcIrFirstBitShi,
    HcIrFirstBitLo,
    HcIrBfRev,
    HcIrBfi,
    HcIrUbfe,
    HcIrIbfe,
    HcIrMsad,
    HcIrMovc,
    HcIrLaneOpLast = HcIrMovc,
    /* Reductions: one result from vector operands */
    HcIrDp2,
    HcIrDp3,
    HcIrDp4,
    /* Double precision: one lane per double while lowering, two register halves after HcSplitDoubles */
    HcIrDAdd,
    HcIrDMul,
    HcIrDMin,
    HcIrDMax,
    HcIrDDiv,
    HcIrDFma,
    HcIrDRcp,
    HcIrDNeg,
    HcIrDAbs,
    HcIrDSat,
    HcIrDEq,
    HcIrDNe,
    HcIrDLt,
    HcIrDGe,
    HcIrDMovc,
    HcIrDtoF,
    HcIrFtoD,
    HcIrDtoI,
    HcIrDtoU,
    HcIrItoD,
    HcIrUtoD,
    /* A double from two halves and the halves of a double; no code is made for them */
    HcIrDMake,
    HcIrDLo,
    HcIrDHi,
    /* Resources */
    HcIrSample,
    HcIrSampleL,
    HcIrSampleB,
    HcIrSampleD,
    HcIrSampleC,
    HcIrSampleCLz,
    HcIrLd,
    HcIrLdMs,
    HcIrLdUavTyped,
    HcIrLdRaw,
    HcIrLdStructured,
    HcIrGather4,
    HcIrGather4C,
    HcIrLod,
    HcIrResInfo,
    HcIrBufInfo,
    HcIrSampleInfo,
    HcIrSamplePos,
    HcIrLoadCb,
    HcIrLoadIcb,
    /* this[Aux].component Aux2 of an interface slot, Args[0] an index when the slot is picked at run time */
    HcIrLoadThis,
    /* cb[Args[1]][Args[0] + Aux2].Swizzle[0]: class instance data found through a this pointer */
    HcIrLoadCbThis,
    HcIrLoadIndexable,
    /* Instructions with side effects */
    HcIrStoreIndexable,
    HcIrStoreUavTyped,
    HcIrStoreRaw,
    HcIrStoreStructured,
    HcIrAtomic,
    HcIrImmAtomic,
    HcIrAllocCounter,
    HcIrConsumeCounter,
    HcIrSync,
    HcIrDiscard,
    HcIrEmit,
    HcIrCut,
};

/* Flags on HC_IR_INST::Flags */
#define HC_INST_SIDE_EFFECT 0x0001
#define HC_INST_DISCARD_ZERO 0x0002
#define HC_INST_PRECISE 0x0004
/* Reads of memory other invocations may write: never merged with another read */
#define HC_INST_VOLATILE 0x0008
/* A hull shader patch function reading back the struct it returns, kept apart until its phases are split */
#define HC_INST_OUTPUT_READ 0x0010
/* A select a flattened branch of the patch function merges with */
#define HC_INST_BRANCH_MERGE 0x0020
/* The value NonUniformResourceIndex marks; dropped once lowering has seen which indices it reaches */
#define HC_INST_NONUNIFORM 0x0040

/* HC_IR_INST::Indexed and NonUniform bits: the resource or the sampler is an array element picked at run time */
#define HC_INDEX_RESOURCE 0x01
#define HC_INDEX_SAMPLER 0x02

enum HC_VALUE_KIND
{
    HcValueConst,
    HcValueInst,
    HcValueInput,
    HcValueBuffer,
    HcValuePhi,
    HcValueUndef,
    HcValueResource,
    HcValueSampler,
};

struct HC_IR_VALUE
{
    HC_VALUE_KIND Kind = HcValueUndef;
    /* Constants: the register bits; resources and samplers: the table index */
    UINT Bits = 0;
    UINT Inst = HC_NONE;
    UINT Lane = 0;
    /* Inputs: signature element and component; buffers: buffer index and byte offset */
    UINT Element = 0;
    UINT Offset = 0;
    /* Phis: the node that owns the phi */
    UINT Node = HC_NONE;
    /* Inputs that are a system value generated per invocation, like SV_PrimitiveID */
    BOOL Float = TRUE;
    /* Inputs of primitive or patch stages: which vertex or control point */
    UINT Vertex = HC_NONE;
    /* Read through a relative index: the value holding it (control point, buffer register or icb row) */
    UINT Index = HC_NONE;
    /* Buffer registers a relative constant buffer read may reach from Offset */
    UINT Reach = 0;
    /* Which register file an input comes from, one of HC_SPACE_* */
    UINT Space = 0;
    /* A double before HcSplitDoubles; constants keep their upper half in High */
    BOOL Wide = FALSE;
    UINT High = 0;
    /* Resources picked from an array at run time: the flattened index and whether it varies per lane;
       constant buffer values: which buffer of a ConstantBuffer<T> array */
    UINT ArrayIndex = HC_NONE;
    BOOL NonUniform = FALSE;
};

/* Input spaces: plain inputs, input control points, output control points and patch constants */
#define HC_SPACE_INPUT 0
#define HC_SPACE_CONTROL_IN 1
#define HC_SPACE_CONTROL_OUT 2
#define HC_SPACE_PATCH 3
/* Columns of the immediate constant buffer an instanced hull shader phase reads by instance */
#define HC_SPACE_ICB 4

struct HC_IR_INST
{
    HC_IR_OP Op = HcIrMov;
    UINT Width = 1;
    UINT Result[4] = { HC_NONE, HC_NONE, HC_NONE, HC_NONE };
    /* Operand lanes, one operand after the other */
    std::vector<UINT> Args;
    UCHAR ArgWidth[8] = {};
    UCHAR ArgCount = 0;
    UINT Resource = HC_NONE;
    UINT Sampler = HC_NONE;
    INT Offsets[3] = {};
    UINT Flags = 0;
    /* Op specific: atomic op, buffer slot, gather channel, resinfo kind */
    UINT Aux = 0;
    UINT Aux2 = 0;
    /* Swizzle of the result lanes for loads that read whole registers */
    UCHAR Swizzle[4] = { 0, 1, 2, 3 };
    /* Run time array indices of the resource and the sampler, as the last operands in that order */
    UCHAR Indexed = 0;
    UCHAR NonUniform = 0;
    /* Source modifiers per argument lane, filled by code generation */
    std::vector<UCHAR> Mods;
    BOOL Saturate = FALSE;
    BOOL Dead = FALSE;
    /* Source position for debug information, an index into HcIr::Sites */
    UINT Site = HC_NONE;
};

/* Source modifier bits on HC_IR_INST::Mods */
#define HC_MOD_NEG 0x01
#define HC_MOD_ABS 0x02

enum HC_NODE_KIND
{
    HcNodeInst,
    HcNodeIf,
    HcNodeLoop,
    HcNodeBreak,
    HcNodeContinue,
    HcNodeBreakIf,
    HcNodeContinueIf,
    HcNodeReturn,
    /* A case or default label inside a switch body */
    HcNodeCase,
    /* An interface call: one body per class; Inst is the interface, Edge the call site, Condition a run time index */
    HcNodeCall,
};

struct HC_IR_PHI
{
    UINT Result = HC_NONE;
    std::vector<UINT> Inputs;
    /* After HcSplitDoubles: this phi is the low half of a double and the next phi its high half */
    BOOL Pair = FALSE;
};

struct HC_IR_NODE
{
    HC_NODE_KIND Kind = HcNodeInst;
    UINT Inst = HC_NONE;
    UINT Condition = HC_NONE;
    /* Branch or break when the condition is zero instead of nonzero */
    BOOL OnZero = FALSE;
    UINT Then = HC_NONE;
    UINT Else = HC_NONE;
    UINT Body = HC_NONE;
    /* If: merge phis with inputs (then, else). Loop: header phis with inputs (entry, back edges...) */
    std::vector<HC_IR_PHI> Phis;
    /* Loop exit phis, one input per break in order */
    std::vector<HC_IR_PHI> ExitPhis;
    /* Break and continue: the loop and which edge they are */
    UINT Loop = HC_NONE;
    UINT Edge = 0;
    /* Loops: number of back edges and exits */
    UINT BackEdges = 0;
    UINT Exits = 0;
    /* A loop node that is a switch on Condition, with case nodes in its body */
    BOOL Switch = FALSE;
    UINT CaseValue = 0;
    BOOL CaseDefault = FALSE;
    /* Interface calls: the block of each class, in function table order */
    std::vector<UINT> Bodies;
    /* Debug positions of the node and of the copies that merge its branches */
    UINT Site = HC_NONE;
    UINT EndSite = HC_NONE;
};

struct HC_IR_BLOCK
{
    std::vector<UINT> Nodes;
};

/* Statement and expression an instruction comes from, and the call that inlined its function */
struct HC_IR_SITE
{
    HC_LOCATION Statement;
    HC_LOCATION Expression;
    HC_FUNCTION* Function = nullptr;
    UINT Caller = HC_NONE;
};

/* A variable, or the value a function returns, taking new values inside an inlined call or the entry point */
struct HC_IR_BINDING
{
    const HC_VARIABLE* Variable = nullptr;
    const HC_FUNCTION* ReturnOf = nullptr;
    UINT Frame = HC_NONE;
    std::vector<UINT> Values;
};

/* A signature element before registers are packed */
struct HC_IR_ELEMENT
{
    std::string Name;
    UINT Index = 0;
    D3D_NAME SystemValue = D3D_NAME_UNDEFINED;
    D3D_REGISTER_COMPONENT_TYPE ComponentType = D3D_REGISTER_COMPONENT_FLOAT32;
    D3D_MIN_PRECISION MinPrecision = D3D_MIN_PRECISION_DEFAULT;
    UINT Components = 4;
    UINT Interpolation = 0;
    BOOL Output = FALSE;
    /* Filled by packing */
    UINT Register = 0;
    UINT FirstComponent = 0;
    /* Components the shader reads (inputs) or writes (outputs) */
    UINT UsedMask = 0;
    /* Special registers such as oDepth or vCoverage have no signature register */
    BOOL Special = FALSE;
    /* Elements of an array start a register of their own */
    BOOL Array = FALSE;
    HC_LOCATION Location;
    /* Pixel shader 2_x inputs with a semantic the profile lacks, an error only once the shader reads them */
    std::string Unsupported;
    HC_LOCATION UnsupportedWhere;
};

/* A texture, buffer, sampler or UAV binding */
struct HC_IR_RESOURCE
{
    HC_VARIABLE* Variable = nullptr;
    std::string Name;
    D3D_SHADER_INPUT_TYPE Type = D3D_SIT_TEXTURE;
    D3D_SRV_DIMENSION Dimension = D3D_SRV_DIMENSION_UNKNOWN;
    D3D_RESOURCE_RETURN_TYPE ReturnType = D3D_RETURN_TYPE_FLOAT;
    UINT Components = 4;
    UINT Samples = 0;
    UINT Stride = 0;
    UINT Slot = 0;
    UINT Count = 1;
    UINT Space = 0;
    BOOL Used = FALSE;
    BOOL Comparison = FALSE;
    BOOL Counter = FALSE;
    BOOL GloballyCoherent = FALSE;
    /* Thread group shared memory, declared as g# instead of a binding */
    BOOL Shared = FALSE;
    /* One element of a resource array that was indexed with a constant, and the whole array's resource */
    UINT ArrayElement = HC_NONE;
    UINT Parent = HC_NONE;
    /* An element picked at run time: the index value instructions take as their last operand */
    UINT DynamicIndex = HC_NONE;
    BOOL NonUniform = FALSE;
    /* A shader model 5.1 array without a size, which takes every register from its first one on */
    BOOL Unbounded = FALSE;
    /* Listed in reflection, with how many bind points and the name of its structure description */
    BOOL Listed = FALSE;
    UINT ListedCount = 0;
    std::string Described;
    /* Shader model 5.1: the range id declarations and operands name the binding by */
    UINT Range = 0;
    /* The tbuffer, as an index into the program's buffers, whose reads this binding serves */
    UINT TextureBuffer = HC_NONE;
    HC_OBJECT Object = HcObjectNone;
    const HC_TYPE* Inner = nullptr;
};

/* Name of one element of a resource array, flattened index Item: T[1][2] */
std::string
HcArrayElementName(
    _In_ const HC_IR_RESOURCE& Resource,
    _In_ UINT Item);

/* Unordered access views among the shader input types */
static inline BOOL
HcIsUavType(
    _In_ D3D_SHADER_INPUT_TYPE Type)
{
    return Type == D3D_SIT_UAV_RWTYPED || Type == D3D_SIT_UAV_RWSTRUCTURED || Type == D3D_SIT_UAV_RWBYTEADDRESS ||
           Type == D3D_SIT_UAV_APPEND_STRUCTURED || Type == D3D_SIT_UAV_CONSUME_STRUCTURED ||
           Type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER;
}

/* An interface variable: the classes behind its function tables and the first function body of each call site */
struct HC_IR_INTERFACE
{
    HC_VARIABLE* Variable = nullptr;
    std::vector<UINT> Classes;
    std::vector<UINT> Sites;
    UINT FirstTable = 0;
    BOOL Dynamic = FALSE;
    BOOL Used = FALSE;
};

/* A value written to an output component when the shader returns */
struct HC_IR_OUTPUT
{
    UINT Element = 0;
    UINT Component = 0;
    UINT Value = HC_NONE;
    /* Instanced hull shader phases: the instance index picking one of Count registers from Element */
    UINT Index = HC_NONE;
    UINT Count = 1;
};

/* A fork or join phase of a hull shader's patch function */
struct HC_IR_PHASE
{
    UINT Block = HC_NONE;
    /* Indices into HcIr::PatchWrites */
    std::vector<UINT> Writes;
    BOOL Join = FALSE;
    UINT Instances = 1;
    /* The special input element of the instance ID */
    UINT InstanceInput = HC_NONE;
};

class HcIr
{
public:
    UINT Constant(_In_ UINT Bits);
    UINT Float(_In_ float Value);
    UINT Constant64(_In_ UINT64 Bits);
    UINT Double(_In_ double Value);
    UINT NewValue(_In_ HC_VALUE_KIND Kind);
    UINT NewInst(_In_ HC_IR_OP Op, _In_ UINT Width);
    UINT NewBlock(VOID);
    UINT NewNode(_In_ HC_NODE_KIND Kind);
    VOID Append(_In_ UINT Block, _In_ UINT Node) { Blocks[Block].Nodes.push_back(Node); }

    /* Follows replacements made by phi simplification */
    UINT Resolve(_In_ UINT Value) const;
    BOOL IsConst(_In_ UINT Value) const { return Values[Resolve(Value)].Kind == HcValueConst; }
    UINT ConstBits(_In_ UINT Value) const { return Values[Resolve(Value)].Bits; }

    UINT ArgStart(_In_ const HC_IR_INST& Inst, _In_ UINT Operand) const;

    std::vector<HC_IR_VALUE> Values;
    std::vector<UINT> Replaced;
    std::vector<HC_IR_INST> Insts;
    std::vector<HC_IR_NODE> Nodes;
    std::vector<HC_IR_BLOCK> Blocks;
    UINT Entry = HC_NONE;

    std::vector<HC_IR_ELEMENT> Inputs;
    std::vector<HC_IR_ELEMENT> Outputs;
    std::vector<HC_IR_OUTPUT> Writes;
    std::vector<HC_IR_RESOURCE> Resources;
    /* Immediate constant buffer contents */
    std::vector<UINT> ImmediateConstants;
    /* Indexable temps: component count and register count per array */
    std::vector<std::pair<UINT, UINT>> Indexables;
    /* The local each indexable temp holds, for debug information */
    std::vector<const HC_VARIABLE*> IndexableVariables;

    /* Hull and domain shaders: patch constants, the hull shader's patch function and tessellator state */
    std::vector<HC_IR_ELEMENT> Patch;
    std::vector<HC_IR_OUTPUT> PatchWrites;
    UINT PatchEntry = HC_NONE;
    /* The patch function split into phases, and the empty join phases declared UAVs leave behind */
    std::vector<HC_IR_PHASE> Phases;
    UINT EmptyJoins = 0;
    UINT InputControlPoints = 0;
    UINT OutputControlPoints = 0;
    UINT Domain = 0;
    UINT Partitioning = 0;
    UINT OutputPrimitive = 0;
    float MaxTessFactor = 0;
    BOOL HasMaxTessFactor = FALSE;

    /* Geometry shaders: output components in the order Emit instructions list them */
    std::vector<HC_IR_OUTPUT> StreamSlots;
    UINT InputPrimitive = 0;
    UINT InputVertices = 0;
    UINT OutputTopology = 0;
    UINT MaxVertices = 0;

    std::unordered_map<UINT, UINT> ConstantMap;
    std::unordered_map<UINT64, UINT> WideConstantMap;
    /* Hull shaders: constant buffer variables read only by loops over the tess factors, which the reference
       turns into instanced fork phases and leaves unmarked in reflection */
    std::set<const HC_VARIABLE*> ForkOnly;

    /* Dynamic linkage: classes by type id, interface variables in slot order, function bodies made */
    std::vector<HC_STRUCT*> ClassTypes;
    std::vector<HC_IR_INTERFACE> Interfaces;
    UINT FunctionBodies = 0;

    /* Set by HcSplitDoubles: double ops are used, and ones from the 11.1 double extensions */
    BOOL Doubles = FALSE;
    BOOL DoubleExtensions = FALSE;

    /* Debug positions; Site is where new instructions and nodes come from */
    std::vector<HC_IR_SITE> Sites;
    UINT Site = HC_NONE;
    UINT SiteCaller = HC_NONE;
    HC_FUNCTION* SiteFunction = nullptr;
    UINT ReturnSite = HC_NONE;
    /* Hull shaders: the patch function's return statement, and the site at the end of the entry point its
       body hangs off like an inlined call */
    UINT PatchReturnSite = HC_NONE;
    UINT PatchCaller = HC_NONE;
    std::vector<HC_IR_BINDING> Bindings;

    /* What a failed compile returns; recursion reports E_NOTIMPL like the reference */
    HRESULT Failure = E_FAIL;
};

/* Stage and model being compiled */
struct HC_TARGET
{
    CHAR Stage = 'p';
    UINT Major = 4;
    UINT Minor = 0;
    BOOL Level9 = FALSE;
    /* Feature level 9 targets: the minor level, 1 or 3 */
    UINT LegacyMinor = 0;
    /* Shader model 1 to 3 targets: the major model, compiled through the same legacy translation */
    UINT LegacyMajor = 0;
    /* Their variant: '0' for x_0 and x_1, 'a', 'b', or 'w' for the software models */
    CHAR LegacyVariant = '0';
    /* ps_1_x compiled as ps_2_0 under the backwards compatibility flag */
    BOOL Upgraded = FALSE;
    UINT Flags1 = 0;
    UINT Flags2 = 0;
    /* Values effects give uniform entry point parameters, one scalar per component */
    const std::map<const HC_VARIABLE*, std::vector<HC_SCALAR>>* Uniforms = nullptr;
    /* Flags word of the constant table of fx_2_0 effect shaders, MAXUINT outside them */
    UINT LegacyTableFlags = MAXUINT;
};

/* The profile name of a shader model 1 to 3 target as messages and constant tables spell it */
static inline std::string
HcLegacyProfileName(
    _In_ const HC_TARGET& Target)
{
    std::string Name = Target.Stage == 'v' ? "vs_" : "ps_";

    Name += (CHAR)('0' + Target.LegacyMajor);
    Name += '_';
    if (Target.LegacyVariant == 'w')
        Name += "sw";
    else if (Target.LegacyVariant == 'a' || Target.LegacyVariant == 'b')
        Name += Target.LegacyVariant;
    else
        Name += Target.LegacyMajor == 1 ? '1' : '0';
    return Name;
}

/* Makes the statement the source of what lowering emits until the scope ends */
class HcSiteScope
{
public:
    HcSiteScope(_Inout_ HcIr& Ir, _In_ const HC_STMT* Stmt);
    ~HcSiteScope(VOID) { Owner.Site = Saved; }

private:
    HcIr& Owner;
    UINT Saved;
};

/* Makes an expression the source of the instructions its evaluation emits until the scope ends */
class HcExprScope
{
public:
    HcExprScope(_Inout_ HcIr& Ir, _In_ const HC_EXPR* Expr);
    ~HcExprScope(VOID) { Owner.Site = Saved; }

private:
    HcIr& Owner;
    UINT Saved;
};

/* Statements of an inlined function name the current site as their caller until the scope ends */
class HcCallScope
{
public:
    HcCallScope(_Inout_ HcIr& Ir, _In_ HC_FUNCTION* Function);
    ~HcCallScope(VOID);

private:
    HcIr& Owner;
    UINT Site;
    UINT Caller;
    HC_FUNCTION* Function;
};

/* Points the current site at the last character of a statement, where its branches merge */
VOID
HcSiteAtEnd(
    _Inout_ HcIr& Ir,
    _In_ const HC_STMT* Stmt);

/* Notes the values a variable holds from now on, for debug variable locations */
VOID
HcBindDebugValues(
    _Inout_ HcIr& Ir,
    _In_opt_ const HC_VARIABLE* Variable,
    _In_opt_ const HC_FUNCTION* ReturnOf,
    _In_ const std::vector<UINT>& Values);

/* A site for the return itself and the output writes it implies, apart from computing the value */
UINT
HcReturnSite(
    _Inout_ HcIr& Ir,
    _In_ const HC_STMT* Stmt);

/* Lowers the entry point to IR; FALSE with errors in Diag on failure */
BOOL
HcLowerProgram(
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ HcIr& Ir);

/* Removes unused values and simplifies the IR in place */
VOID
HcOptimize(
    _Inout_ HcIr& Ir,
    _In_ const HC_TARGET& Target);

/* Splits a hull shader's patch function into fork and join phases */
VOID
HcSplitPatchPhases(
    _Inout_ HcIr& Ir);

/* Puts the work of instanced phases that does not depend on the instance first */
VOID
HcSchedulePatchPhases(
    _Inout_ HcIr& Ir);

/* A division of 1.0 by its operand in every lane, which the reference treats as a reciprocal */
BOOL
HcIsReciprocal(
    _In_ const HcIr& Ir,
    _In_ const HC_IR_INST& Inst);

/* Merges independent lane ops that read the same registers into wider ones */
VOID
HcVectorize(
    _Inout_ HcIr& Ir);

BOOL
HcIsLaneOp(
    _In_ HC_IR_OP Op);

/* Ops on doubles, in either form */
BOOL
HcIsDoubleOp(
    _In_ HC_IR_OP Op);

/* Double ops whose results are doubles rather than 32 bit values */
BOOL
HcMakesDouble(
    _In_ HC_IR_OP Op);

/* Is operand Index of a double op a double */
BOOL
HcTakesDouble(
    _In_ HC_IR_OP Op,
    _In_ UINT Index);

/* Replaces every double value by its two register halves; FALSE when a double reaches code that cannot take one */
BOOL
HcSplitDoubles(
    _Inout_ HcIr& Ir);

/* Folds a lane op whose operands are all constants */
BOOL
HcFoldLane(
    _In_ HC_IR_OP Op,
    _In_reads_(Count) const UINT* Args,
    _In_ UINT Count,
    _Out_ UINT* Result);
