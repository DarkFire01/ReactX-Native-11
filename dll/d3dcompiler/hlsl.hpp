/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL types, syntax tree and symbols the front end builds
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "preproc.hpp"

#include <deque>
#include <memory>
#include <unordered_map>

/* Scalar kinds, ordered so a larger value wins when two meet in arithmetic */
enum HC_BASE
{
    HcBaseVoid,
    HcBaseBool,
    HcBaseInt,
    HcBaseUint,
    HcBaseHalf,
    HcBaseFloat,
    HcBaseDouble,
    HcBaseMin16Float,
    HcBaseMin10Float,
    HcBaseMin16Int,
    HcBaseMin12Int,
    HcBaseMin16Uint,
    HcBaseString,
};

enum HC_SHAPE
{
    HcShapeVoid,
    HcShapeScalar,
    HcShapeVector,
    HcShapeMatrix,
    HcShapeArray,
    HcShapeStruct,
    HcShapeObject,
    HcShapeString,
};

enum HC_OBJECT
{
    HcObjectNone,
    HcObjectSampler,
    HcObjectSamplerComparison,
    HcObjectSampler1D,
    HcObjectSampler2D,
    HcObjectSampler3D,
    HcObjectSamplerCube,
    HcObjectTexture,
    HcObjectTexture1D,
    HcObjectTexture1DArray,
    HcObjectTexture2D,
    HcObjectTexture2DArray,
    HcObjectTexture2DMS,
    HcObjectTexture2DMSArray,
    HcObjectTexture3D,
    HcObjectTextureCube,
    HcObjectTextureCubeArray,
    HcObjectBuffer,
    HcObjectStructuredBuffer,
    HcObjectByteAddressBuffer,
    HcObjectRWTexture1D,
    HcObjectRWTexture1DArray,
    HcObjectRWTexture2D,
    HcObjectRWTexture2DArray,
    HcObjectRWTexture3D,
    HcObjectRWBuffer,
    HcObjectRWStructuredBuffer,
    HcObjectRWByteAddressBuffer,
    HcObjectAppendStructuredBuffer,
    HcObjectConsumeStructuredBuffer,
    HcObjectInputPatch,
    HcObjectOutputPatch,
    HcObjectPointStream,
    HcObjectLineStream,
    HcObjectTriangleStream,
};

/* Type modifiers kept on HC_TYPE::Modifiers */
#define HC_TYPE_ROW_MAJOR 0x0001
#define HC_TYPE_COLUMN_MAJOR 0x0002
#define HC_TYPE_CONST 0x0004
#define HC_TYPE_UNORM 0x0008
#define HC_TYPE_SNORM 0x0010

struct HC_STRUCT;

struct HC_TYPE
{
    HC_SHAPE Shape = HcShapeVoid;
    HC_BASE Base = HcBaseVoid;
    /* Vectors use Columns; matrices Rows x Columns */
    UINT Rows = 1;
    UINT Columns = 1;
    UINT Modifiers = 0;
    /* Arrays */
    const HC_TYPE* Element = nullptr;
    UINT Count = 0;
    /* Structs */
    HC_STRUCT* Struct = nullptr;
    /* Objects: the element type, sample count or patch size */
    HC_OBJECT Object = HcObjectNone;
    const HC_TYPE* Inner = nullptr;
    UINT Samples = 0;
    /* Name a typedef gave the type, shown in reflection */
    const std::string* Alias = nullptr;
};

struct HC_SEMANTIC
{
    /* Full spelling, empty when none */
    std::string Text;
    std::string Name;
    UINT Index = 0;
    HC_LOCATION Location;
};

/* register(), packoffset() and interpolation modifiers on a declaration */
struct HC_BINDING
{
    CHAR Kind = 0;
    UINT Index = 0;
    UINT Space = 0;
    BOOL HasRegister = FALSE;
    BOOL HasPackOffset = FALSE;
    UINT PackRegister = 0;
    UINT PackComponent = 0;
    HC_LOCATION Location;
};

struct HC_FIELD
{
    std::string Name;
    const HC_TYPE* Type = nullptr;
    HC_SEMANTIC Semantic;
    UINT Storage = 0;
    HC_LOCATION Location;
};

struct HC_FUNCTION;

struct HC_STRUCT
{
    std::string Name;
    std::vector<HC_FIELD> Fields;
    HC_LOCATION Location;
    /* Classes and interfaces: the interfaces a class implements and the methods it declares */
    BOOL Class = FALSE;
    BOOL Interface = FALSE;
    std::vector<HC_STRUCT*> Bases;
    std::vector<HC_FUNCTION*> Methods;
};

/* Storage and parameter qualifiers on HC_VARIABLE::Storage and HC_FIELD::Storage */
#define HC_STORE_STATIC 0x00000001
#define HC_STORE_UNIFORM 0x00000002
#define HC_STORE_EXTERN 0x00000004
#define HC_STORE_SHARED 0x00000008
#define HC_STORE_GROUPSHARED 0x00000010
#define HC_STORE_CONST 0x00000020
#define HC_STORE_VOLATILE 0x00000040
#define HC_STORE_PRECISE 0x00000080
#define HC_STORE_IN 0x00000100
#define HC_STORE_OUT 0x00000200
#define HC_STORE_LINEAR 0x00001000
#define HC_STORE_CENTROID 0x00002000
#define HC_STORE_NOINTERPOLATION 0x00004000
#define HC_STORE_NOPERSPECTIVE 0x00008000
#define HC_STORE_SAMPLE 0x00010000
#define HC_STORE_POINT 0x00100000
#define HC_STORE_LINE 0x00200000
#define HC_STORE_TRIANGLE 0x00400000
#define HC_STORE_LINEADJ 0x00800000
#define HC_STORE_TRIANGLEADJ 0x01000000
#define HC_STORE_INOUT (HC_STORE_IN | HC_STORE_OUT)
#define HC_STORE_INTERPOLATION \
    (HC_STORE_LINEAR | HC_STORE_CENTROID | HC_STORE_NOINTERPOLATION | HC_STORE_NOPERSPECTIVE | HC_STORE_SAMPLE)
#define HC_STORE_PRIMITIVE \
    (HC_STORE_POINT | HC_STORE_LINE | HC_STORE_TRIANGLE | HC_STORE_LINEADJ | HC_STORE_TRIANGLEADJ)

/* One component of a constant, stored as the bits it has in a register; doubles keep the whole value */
union HC_SCALAR
{
    float Float;
    INT Int;
    UINT Uint;
    double Double;
};

struct HC_EXPR;
struct HC_FX_SOURCE;
struct HC_STMT;
struct HC_FUNCTION;
struct HC_BUFFER;

enum HC_VAR_KIND
{
    HcVarGlobal,
    HcVarLocal,
    HcVarParameter,
};

struct HC_VARIABLE
{
    std::string Name;
    const HC_TYPE* Type = nullptr;
    HC_VAR_KIND Kind = HcVarGlobal;
    UINT Storage = 0;
    HC_SEMANTIC Semantic;
    HC_BINDING Binding;
    HC_EXPR* Init = nullptr;
    HC_LOCATION Location;
    /* Constant buffer the variable lives in, null for statics and objects */
    HC_BUFFER* Buffer = nullptr;
    UINT Offset = 0;
    UINT Size = 0;
    /* Declaration order among globals */
    UINT Order = 0;
    /* Folded value of a static const scalar or vector, for array sizes and folding */
    BOOL HasConstant = FALSE;
    std::vector<HC_SCALAR> Constant;
    /* Default value bytes for uniforms with initializers */
    std::vector<BYTE> Default;
    BOOL HasDefault = FALSE;
};

/* A cbuffer or tbuffer, $Globals included */
struct HC_BUFFER
{
    std::string Name;
    BOOL Texture = FALSE;
    /* Declared as ConstantBuffer<T>, which reflection never shows as user packed */
    BOOL Template = FALSE;
    /* ConstantBuffer<T> arrays: how many buffers the binding has, 0 when unbounded */
    UINT Count = 1;
    HC_BINDING Binding;
    std::vector<HC_VARIABLE*> Variables;
    UINT Size = 0;
    UINT Order = 0;
    HC_LOCATION Location;
};

enum HC_EXPR_KIND
{
    HcExprConstant,
    HcExprVariable,
    HcExprMember,
    HcExprSwizzle,
    HcExprIndex,
    HcExprCall,
    HcExprIntrinsic,
    HcExprMethod,
    HcExprUnary,
    HcExprBinary,
    HcExprAssign,
    HcExprConditional,
    HcExprCast,
    HcExprConstruct,
    HcExprComma,
    HcExprInitList,
};

enum HC_OP
{
    HcOpNone,
    /* Unary */
    HcOpNegate,
    HcOpPlus,
    HcOpNot,
    HcOpBitNot,
    HcOpPreIncrement,
    HcOpPreDecrement,
    HcOpPostIncrement,
    HcOpPostDecrement,
    /* Binary */
    HcOpAdd,
    HcOpSub,
    HcOpMul,
    HcOpDiv,
    HcOpMod,
    HcOpShl,
    HcOpShr,
    HcOpBitAnd,
    HcOpBitOr,
    HcOpBitXor,
    HcOpLess,
    HcOpGreater,
    HcOpLessEqual,
    HcOpGreaterEqual,
    HcOpEqual,
    HcOpNotEqual,
    HcOpLogicalAnd,
    HcOpLogicalOr,
};

struct HC_EXPR
{
    HC_EXPR_KIND Kind = HcExprConstant;
    const HC_TYPE* Type = nullptr;
    HC_LOCATION Location;
    HC_OP Op = HcOpNone;
    /* For assignments, the operator of a compound assignment */
    std::vector<HC_EXPR*> Args;
    HC_VARIABLE* Variable = nullptr;
    HC_FUNCTION* Function = nullptr;
    /* Intrinsic or method number */
    UINT Intrinsic = 0;
    /* Swizzles: component numbers into the flattened source; members: field number */
    UINT Components[16] = {};
    UINT ComponentCount = 0;
    UINT Member = 0;
    /* Constants, one entry per flattened component */
    std::vector<HC_SCALAR> Value;
    BOOL LValue = FALSE;
    /* An identifier that did not resolve, which leaves a return without a value */
    BOOL Undeclared = FALSE;
    /* A method call: Args[0] is the object the method runs on */
    BOOL ThisCall = FALSE;
    /* A conversion the compiler inserted rather than one the source spelled */
    BOOL Inserted = FALSE;
};

enum HC_STMT_KIND
{
    HcStmtEmpty,
    HcStmtExpr,
    HcStmtDecl,
    HcStmtBlock,
    HcStmtIf,
    HcStmtFor,
    HcStmtWhile,
    HcStmtDo,
    HcStmtBreak,
    HcStmtContinue,
    HcStmtReturn,
    HcStmtDiscard,
    HcStmtSwitch,
};

/* Statement attributes */
#define HC_ATTR_UNROLL 0x0001
#define HC_ATTR_LOOP 0x0002
#define HC_ATTR_FASTOPT 0x0004
#define HC_ATTR_ALLOW_UAV_CONDITION 0x0008
#define HC_ATTR_BRANCH 0x0010
#define HC_ATTR_FLATTEN 0x0020
#define HC_ATTR_FORCECASE 0x0040
#define HC_ATTR_CALL 0x0080

struct HC_CASE
{
    BOOL Default = FALSE;
    INT Value = 0;
    /* Index of the first statement of the case in the switch body */
    UINT First = 0;
    HC_LOCATION Location;
};

struct HC_STMT
{
    HC_STMT_KIND Kind = HcStmtEmpty;
    HC_LOCATION Location;
    /* Loops: from the keyword to the parenthesis that closes the header */
    HC_LOCATION HeaderLocation;
    UINT Attributes = 0;
    UINT UnrollCount = 0;
    HC_EXPR* Expr = nullptr;
    HC_EXPR* Condition = nullptr;
    HC_EXPR* Step = nullptr;
    HC_STMT* Init = nullptr;
    HC_STMT* Body = nullptr;
    HC_STMT* Else = nullptr;
    std::vector<HC_STMT*> List;
    std::vector<HC_VARIABLE*> Variables;
    std::vector<HC_CASE> Cases;
};

/* Function attributes kept for the entry point */
struct HC_FUNCTION_ATTRIBUTES
{
    UINT NumThreads[3] = {};
    BOOL HasNumThreads = FALSE;
    UINT MaxVertexCount = 0;
    BOOL EarlyDepthStencil = FALSE;
    std::string Domain;
    std::string Partitioning;
    std::string OutputTopology;
    UINT OutputControlPoints = 0;
    std::string PatchConstantFunction;
    float MaxTessFactor = 0;
    BOOL HasMaxTessFactor = FALSE;
    UINT Instance = 0;
};

struct HC_FUNCTION
{
    std::string Name;
    const HC_TYPE* ReturnType = nullptr;
    HC_SEMANTIC Semantic;
    std::vector<HC_VARIABLE*> Parameters;
    HC_STMT* Body = nullptr;
    HC_LOCATION Location;
    HC_LOCATION NameLocation;
    /* Where the parameter list closes, messages about the signature end there */
    HC_LOCATION CloseLocation;
    HC_FUNCTION_ATTRIBUTES Attributes;
    HC_FUNCTION* Definition = nullptr;
    BOOL Defined = FALSE;
    BOOL Visiting = FALSE;
    /* Methods: the class or interface and the variable that stands for this */
    HC_STRUCT* Owner = nullptr;
    HC_VARIABLE* This = nullptr;
};

/* Front end options taken from the compile flags */
struct HC_FRONT_OPTIONS
{
    UINT Flags1 = 0;
    UINT Major = 4;
    UINT Minor = 0;
    /* 'v', 'p', 'g', 'h', 'd', 'c' */
    CHAR Stage = 'p';
    BOOL Level9 = FALSE;
    /* Shader model 1 to 3 targets */
    UINT LegacyMajor = 0;
};

/* Everything the parser collected, owning all nodes */
class HcProgram
{
public:
    HcProgram(VOID);
    HcProgram(const HcProgram&) = delete;
    HcProgram& operator=(const HcProgram&) = delete;

    const HC_TYPE* Scalar(_In_ HC_BASE Base);
    const HC_TYPE* Vector(_In_ HC_BASE Base, _In_ UINT Columns);
    const HC_TYPE* Matrix(_In_ HC_BASE Base, _In_ UINT Rows, _In_ UINT Columns, _In_ UINT Modifiers);
    const HC_TYPE* Array(_In_ const HC_TYPE* Element, _In_ UINT Count);
    const HC_TYPE* StructType(_In_ HC_STRUCT* Struct);
    const HC_TYPE* ObjectType(_In_ HC_OBJECT Object, _In_opt_ const HC_TYPE* Inner, _In_ UINT Samples);
    const HC_TYPE* WithModifiers(_In_ const HC_TYPE* Type, _In_ UINT Modifiers);
    const HC_TYPE* WithAlias(_In_ const HC_TYPE* Type, _In_ const std::string& Alias);
    const HC_TYPE* WithBase(_In_ const HC_TYPE* Type, _In_ HC_BASE Base);
    const HC_TYPE* VoidType(VOID) { return Void; }
    const HC_TYPE* StringType(VOID) { return String; }

    HC_EXPR* NewExpr(_In_ HC_EXPR_KIND Kind, _In_ const HC_LOCATION& Location);
    HC_STMT* NewStmt(_In_ HC_STMT_KIND Kind, _In_ const HC_LOCATION& Location);
    HC_VARIABLE* NewVariable(VOID);
    HC_FUNCTION* NewFunction(VOID);
    HC_STRUCT* NewStruct(VOID);
    HC_BUFFER* NewBuffer(VOID);
    const std::string* Keep(_In_ const std::string& Text);

    std::vector<HC_VARIABLE*> Globals;
    std::vector<HC_FUNCTION*> Functions;
    std::vector<HC_BUFFER*> Buffers;
    HC_BUFFER* GlobalBuffer = nullptr;
    /* Classes in declaration order, and interface variables with their first slot in Offset and count in Size */
    std::vector<HC_STRUCT*> Classes;
    std::vector<HC_VARIABLE*> InterfaceVariables;
    UINT InterfaceSlots = 0;
    HC_FRONT_OPTIONS Options;
    /* Techniques, state blocks and annotations, see effect.hpp */
    std::shared_ptr<HC_FX_SOURCE> Effect;

private:
    const HC_TYPE* Intern(_In_ const HC_TYPE& Type);

    std::deque<HC_TYPE> Types;
    std::deque<HC_EXPR> Exprs;
    std::deque<HC_STMT> Stmts;
    std::deque<HC_VARIABLE> Variables;
    std::deque<HC_FUNCTION> FunctionStore;
    std::deque<HC_STRUCT> Structs;
    std::deque<HC_BUFFER> BufferStore;
    std::deque<std::string> Strings;
    const HC_TYPE* Void = nullptr;
    const HC_TYPE* String = nullptr;
};

/* Type helpers */
BOOL
HcIsNumeric(
    _In_ const HC_TYPE* Type);

BOOL
HcIsFloatBase(
    _In_ HC_BASE Base);

BOOL
HcIsIntBase(
    _In_ HC_BASE Base);

BOOL
HcIsSignedBase(
    _In_ HC_BASE Base);

/* Number of scalar components when flattened, objects count one */
UINT
HcComponentCount(
    _In_ const HC_TYPE* Type);

BOOL
HcSameType(
    _In_ const HC_TYPE* Left,
    _In_ const HC_TYPE* Right);

/* Spelling used in messages, like float4 or float3x3 */
std::string
HcTypeName(
    _In_ const HC_TYPE* Type);

PCSTR
HcBaseName(
    _In_ HC_BASE Base);

/* Is the matrix stored row by row in registers */
BOOL
HcIsRowMajor(
    _In_ const HC_TYPE* Type);

/* Where a member of the type goes in a constant buffer whose contents end at Offset */
UINT
HcBufferPlace(
    _In_ const HC_TYPE* Type,
    _In_ UINT Offset);

/* Does the type start a new register in a constant buffer: arrays, structs and matrices of more than one register */
BOOL
HcBufferStartsRegister(
    _In_ const HC_TYPE* Type);

/* Shader models 1 to 3 start every value in a register of its own; set for the compile on this thread */
VOID
HcSetLegacyLayout(
    _In_ BOOL Legacy);

/* Bytes the type takes in a constant buffer (last register not padded) */
UINT
HcBufferSize(
    _In_ const HC_TYPE* Type);

/* Byte offset of flattened component Index inside a constant buffer layout of Type */
UINT
HcBufferComponentOffset(
    _In_ const HC_TYPE* Type,
    _In_ UINT Index);

/* Base scalar kind of a flattened component */
HC_BASE
HcComponentBase(
    _In_ const HC_TYPE* Type,
    _In_ UINT Index);

/* Parses and checks a whole program; errors go to Diag, returns FALSE when there were any */
BOOL
HcParseProgram(
    _Inout_ HcPreprocessor& Pp,
    _Inout_ HcDiagnostics& Diag,
    _Inout_ HcProgram& Program);

/* Intrinsics and object methods */
enum HC_INTRINSIC
{
    HcIntrinsicNone,
    HcIntrinsicAbs,
    HcIntrinsicAcos,
    HcIntrinsicAll,
    HcIntrinsicAny,
    HcIntrinsicAsDouble,
    HcIntrinsicAsFloat,
    HcIntrinsicAsInt,
    HcIntrinsicAsUint,
    HcIntrinsicAsin,
    HcIntrinsicAtan,
    HcIntrinsicAtan2,
    HcIntrinsicCeil,
    HcIntrinsicClamp,
    HcIntrinsicClip,
    HcIntrinsicCos,
    HcIntrinsicCosh,
    HcIntrinsicCountBits,
    HcIntrinsicCross,
    HcIntrinsicD3DColorToUbyte4,
    HcIntrinsicDdx,
    HcIntrinsicDdxCoarse,
    HcIntrinsicDdxFine,
    HcIntrinsicDdy,
    HcIntrinsicDdyCoarse,
    HcIntrinsicDdyFine,
    HcIntrinsicDegrees,
    HcIntrinsicDeterminant,
    HcIntrinsicDistance,
    HcIntrinsicDot,
    HcIntrinsicDst,
    HcIntrinsicExp,
    HcIntrinsicExp2,
    HcIntrinsicF16ToF32,
    HcIntrinsicF32ToF16,
    HcIntrinsicMsad4,
    HcIntrinsicFaceForward,
    HcIntrinsicFirstBitHigh,
    HcIntrinsicFirstBitLow,
    HcIntrinsicFloor,
    HcIntrinsicFma,
    HcIntrinsicFmod,
    HcIntrinsicFrac,
    HcIntrinsicFrexp,
    HcIntrinsicFwidth,
    HcIntrinsicIsFinite,
    HcIntrinsicIsInf,
    HcIntrinsicIsNan,
    HcIntrinsicLdexp,
    HcIntrinsicLength,
    HcIntrinsicLerp,
    HcIntrinsicLit,
    HcIntrinsicLog,
    HcIntrinsicLog10,
    HcIntrinsicLog2,
    HcIntrinsicMad,
    HcIntrinsicMax,
    HcIntrinsicMin,
    HcIntrinsicModf,
    HcIntrinsicMul,
    HcIntrinsicNonUniformResourceIndex,
    HcIntrinsicNormalize,
    HcIntrinsicPow,
    HcIntrinsicRadians,
    HcIntrinsicRcp,
    HcIntrinsicReflect,
    HcIntrinsicRefract,
    HcIntrinsicReverseBits,
    HcIntrinsicRound,
    HcIntrinsicRsqrt,
    HcIntrinsicSaturate,
    HcIntrinsicSign,
    HcIntrinsicSin,
    HcIntrinsicSinCos,
    HcIntrinsicSinh,
    HcIntrinsicSmoothStep,
    HcIntrinsicSqrt,
    HcIntrinsicStep,
    HcIntrinsicTan,
    HcIntrinsicTanh,
    HcIntrinsicTranspose,
    HcIntrinsicTrunc,
    HcIntrinsicAllMemoryBarrier,
    HcIntrinsicAllMemoryBarrierWithGroupSync,
    HcIntrinsicDeviceMemoryBarrier,
    HcIntrinsicDeviceMemoryBarrierWithGroupSync,
    HcIntrinsicGroupMemoryBarrier,
    HcIntrinsicGroupMemoryBarrierWithGroupSync,
    HcIntrinsicInterlockedAdd,
    HcIntrinsicInterlockedAnd,
    HcIntrinsicInterlockedCompareExchange,
    HcIntrinsicInterlockedCompareStore,
    HcIntrinsicInterlockedExchange,
    HcIntrinsicInterlockedMax,
    HcIntrinsicInterlockedMin,
    HcIntrinsicInterlockedOr,
    HcIntrinsicInterlockedXor,
    /* Shader model 1 to 3 sampling, five forms per sampler kind in the order HcTextureForm expects */
    HcIntrinsicTex1D,
    HcIntrinsicTex1DBias,
    HcIntrinsicTex1DGrad,
    HcIntrinsicTex1DLod,
    HcIntrinsicTex1DProj,
    HcIntrinsicTex2D,
    HcIntrinsicTex2DBias,
    HcIntrinsicTex2DGrad,
    HcIntrinsicTex2DLod,
    HcIntrinsicTex2DProj,
    HcIntrinsicTex3D,
    HcIntrinsicTex3DBias,
    HcIntrinsicTex3DGrad,
    HcIntrinsicTex3DLod,
    HcIntrinsicTex3DProj,
    HcIntrinsicTexCube,
    HcIntrinsicTexCubeBias,
    HcIntrinsicTexCubeGrad,
    HcIntrinsicTexCubeLod,
    HcIntrinsicTexCubeProj,
    HcIntrinsicGetRenderTargetSampleCount,
    HcIntrinsicGetRenderTargetSamplePosition,
    HcIntrinsicCount,
};

/* Forms of the shader model 1 to 3 sampling intrinsics */
enum HC_TEXTURE_FORM
{
    HcTexturePlain,
    HcTextureBias,
    HcTextureGrad,
    HcTextureLod,
    HcTextureProj,
};

/* The sampler kind a tex* intrinsic takes and its form */
static inline BOOL
HcTextureForm(
    _In_ HC_INTRINSIC Intrinsic,
    _Out_ HC_OBJECT* Sampler,
    _Out_ HC_TEXTURE_FORM* Form)
{
    static const HC_OBJECT Kinds[] = { HcObjectSampler1D, HcObjectSampler2D, HcObjectSampler3D, HcObjectSamplerCube };
    UINT Index;

    *Sampler = HcObjectNone;
    *Form = HcTexturePlain;
    if (Intrinsic < HcIntrinsicTex1D || Intrinsic > HcIntrinsicTexCubeProj)
        return FALSE;
    Index = (UINT)(Intrinsic - HcIntrinsicTex1D);
    *Sampler = Kinds[Index / 5];
    *Form = (HC_TEXTURE_FORM)(Index % 5);
    return TRUE;
}

enum HC_METHOD
{
    HcMethodNone,
    HcMethodSample,
    HcMethodSampleBias,
    HcMethodSampleCmp,
    HcMethodSampleCmpLevelZero,
    HcMethodSampleGrad,
    HcMethodSampleLevel,
    HcMethodLoad,
    HcMethodLoad2,
    HcMethodLoad3,
    HcMethodLoad4,
    HcMethodStore,
    HcMethodStore2,
    HcMethodStore3,
    HcMethodStore4,
    HcMethodGetDimensions,
    HcMethodGather,
    HcMethodGatherRed,
    HcMethodGatherGreen,
    HcMethodGatherBlue,
    HcMethodGatherAlpha,
    HcMethodGatherCmp,
    HcMethodGatherCmpRed,
    HcMethodGatherCmpGreen,
    HcMethodGatherCmpBlue,
    HcMethodGatherCmpAlpha,
    HcMethodCalculateLevelOfDetail,
    HcMethodCalculateLevelOfDetailUnclamped,
    HcMethodGetSamplePosition,
    HcMethodAppend,
    HcMethodConsume,
    HcMethodIncrementCounter,
    HcMethodDecrementCounter,
    HcMethodRestartStrip,
    HcMethodInterlockedAdd,
    HcMethodInterlockedAnd,
    HcMethodInterlockedCompareExchange,
    HcMethodInterlockedCompareStore,
    HcMethodInterlockedExchange,
    HcMethodInterlockedMax,
    HcMethodInterlockedMin,
    HcMethodInterlockedOr,
    HcMethodInterlockedXor,
    /* operator[] reads and writes of resources */
    HcMethodIndex,
};

/* Spelling of an object kind without its element type, like Texture2D */
PCSTR
HcObjectName(
    _In_ HC_OBJECT Object);

/* Texture dimension in coordinates, arrays included, for an object kind */
UINT
HcObjectCoordinates(
    _In_ HC_OBJECT Object);

BOOL
HcIsTextureObject(
    _In_ HC_OBJECT Object);

BOOL
HcIsWritableObject(
    _In_ HC_OBJECT Object);

BOOL
HcIsSamplerObject(
    _In_ HC_OBJECT Object);
