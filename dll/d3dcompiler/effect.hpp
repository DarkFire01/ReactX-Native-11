/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect compilation for the fx_4_0, fx_4_1 and fx_5_0 targets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "parse.hpp"
#include "gen.hpp"

#include <map>

/* Right hand side of a state assignment, kept as written until the effect is built */
enum HC_FX_VALUE_KIND
{
    HcFxValueNumber,
    HcFxValueName,
    HcFxValueIndex,
    HcFxValueConstruct,
    HcFxValueString,
    HcFxValueCompile,
    HcFxValueStreamOut,
    HcFxValueUnary,
    HcFxValueBinary,
    /* { a, b, ... } of a Direct3D 9 state */
    HcFxValueList,
};

struct HC_FX_VALUE
{
    HC_FX_VALUE_KIND Kind = HcFxValueNumber;
    HC_LOCATION Location;
    /* Numbers: the literal and its class, HcBaseInt, HcBaseUint, HcBaseFloat or HcBaseBool */
    HC_SCALAR Number = {};
    HC_BASE Base = HcBaseInt;
    /* Names, the array of an index, the type of a constructor, the profile of a compile */
    std::string Name;
    /* Constructor and stream out arguments, the index, operands */
    std::vector<HC_FX_VALUE*> Args;
    /* Compiles: the entry point and the values of its uniform parameters */
    std::string Entry;
    std::vector<HC_EXPR*> CallArgs;
    std::vector<std::vector<HC_SCALAR>> ArgValues;
    std::vector<BOOL> ArgConstant;
    /* Strings, and the .member or .swizzle after a name */
    std::string Text;
    std::string Swizzle;
    /* Unary and binary operators by spelling */
    std::string Op;
};

/* One annotation in angle brackets */
struct HC_FX_ANNOTATION
{
    std::string Name;
    const HC_TYPE* Type = nullptr;
    HC_LOCATION Location;
    /* Numeric values converted to the annotation type, one per component */
    std::vector<HC_SCALAR> Values;
    BOOL Constant = FALSE;
    std::vector<std::string> Strings;
};

typedef std::vector<HC_FX_ANNOTATION> HC_FX_ANNOTATIONS;

/* State = value or Set...() call inside a state block or pass */
struct HC_FX_ASSIGN
{
    std::string State;
    HC_LOCATION Location;
    HC_LOCATION StateLocation;
    /* The [index] after the state name, null when there is none */
    HC_FX_VALUE* Index = nullptr;
    HC_FX_VALUE* Value = nullptr;
    /* Set...() calls in passes: the function name; Value then holds the first argument */
    std::string Function;
    std::vector<HC_FX_VALUE*> Args;
};

typedef std::vector<HC_FX_ASSIGN> HC_FX_BLOCK;

/* Objects only effects know, like BlendState and VertexShader */
enum HC_FX_OBJECT
{
    HcFxObjectNone,
    HcFxObjectBlend,
    HcFxObjectDepthStencil,
    HcFxObjectRasterizer,
    HcFxObjectVertexShader,
    HcFxObjectPixelShader,
    HcFxObjectGeometryShader,
    HcFxObjectComputeShader,
    HcFxObjectHullShader,
    HcFxObjectDomainShader,
    HcFxObjectRenderTargetView,
    HcFxObjectDepthStencilView,
};

/* A global declared with one of the effect only object types */
struct HC_FX_OBJECT_DECL
{
    std::string Name;
    HC_FX_OBJECT Object = HcFxObjectNone;
    HC_LOCATION Location;
    UINT Storage = 0;
    /* Array element count, 0 for a single object */
    UINT Count = 0;
    BOOL Array = FALSE;
    HC_SEMANTIC Semantic;
    HC_BINDING Binding;
    UINT Order = 0;
    HC_FX_ANNOTATIONS Annotations;
    /* State objects: one block per element */
    std::vector<HC_FX_BLOCK> Blocks;
    /* Shaders: one initializer per element */
    std::vector<HC_FX_VALUE*> Shaders;
    BOOL HasInit = FALSE;
};

struct HC_FX_PASS
{
    std::string Name;
    HC_LOCATION Location;
    HC_FX_ANNOTATIONS Annotations;
    HC_FX_BLOCK Assigns;
};

struct HC_FX_TECHNIQUE
{
    std::string Name;
    HC_LOCATION Location;
    /* 9 for technique, 10 for technique10, 11 for technique11 */
    UINT Version = 10;
    UINT Order = 0;
    HC_FX_ANNOTATIONS Annotations;
    std::vector<HC_FX_PASS> Passes;
};

struct HC_FX_GROUP
{
    std::string Name;
    HC_LOCATION Location;
    UINT Order = 0;
    BOOL Explicit = FALSE;
    HC_FX_ANNOTATIONS Annotations;
    std::vector<HC_FX_TECHNIQUE> Techniques;
};

/* Everything effect specific the parser collected, attached to the program */
struct HC_FX_SOURCE
{
    std::deque<HC_FX_VALUE> Values;
    std::vector<HC_FX_OBJECT_DECL> Objects;
    /* Annotations and state blocks of variables and buffers the HLSL front end declared */
    std::map<const VOID*, HC_FX_ANNOTATIONS> Annotations;
    std::map<const HC_VARIABLE*, std::vector<HC_FX_BLOCK>> Blocks;
    /* Initializers of string variables, one entry per element */
    std::map<const HC_VARIABLE*, std::vector<std::string>> Strings;
    /* Techniques outside an fxgroup share one group without a name, placed where the first of them is */
    std::vector<HC_FX_GROUP> Groups;
    UINT LooseGroup = MAXUINT;
    std::vector<const HC_BUFFER*> SharedBuffers;
    /* Buffer whose declarations are being parsed, and objects declared inside a buffer */
    const HC_BUFFER* OpenBuffer = nullptr;
    std::vector<const HC_VARIABLE*> BufferObjects;

    HC_FX_VALUE* NewValue(_In_ HC_FX_VALUE_KIND Kind, _In_ const HC_LOCATION& Location);
};

/* Where a state may be assigned */
enum HC_FX_BLOCK_KIND
{
    HcFxBlockPass,
    HcFxBlockRasterizer,
    HcFxBlockDepthStencil,
    HcFxBlockBlend,
    HcFxBlockSampler,
};

/* What a state holds */
enum HC_FX_LHS
{
    HcFxLhsNumber,
    HcFxLhsRasterizer,
    HcFxLhsDepthStencil,
    HcFxLhsBlend,
    HcFxLhsRenderTargetView,
    HcFxLhsDepthStencilView,
    HcFxLhsResource,
    HcFxLhsVertexShader,
    HcFxLhsPixelShader,
    HcFxLhsGeometryShader,
    HcFxLhsHullShader,
    HcFxLhsDomainShader,
    HcFxLhsComputeShader,
};

/* Count of states that hold one value per render target, and only from fx_4_1 on */
#define HC_FX_PER_TARGET MAXUINT

struct HC_FX_ENUM
{
    PCSTR Name;
    UINT Value;
};

struct HC_FX_STATE
{
    PCSTR Name;
    UINT Id;
    HC_FX_BLOCK_KIND Block;
    HC_FX_LHS Lhs;
    /* Components of the value */
    UINT Dimension;
    /* Elements of an indexed state, 0 when the state takes no index */
    UINT Count;
    const HC_FX_ENUM* Values;
};

/* State tables, effectstate.cpp */
const HC_FX_STATE*
HcFxFindState(
    _In_ const std::string& Name);

const HC_FX_STATE*
HcFxStateById(
    _In_ UINT Id);

BOOL
HcFxFindEnum(
    _In_ const HC_FX_STATE* State,
    _In_ const std::string& Name,
    _Out_ UINT* Value);

PCSTR
HcFxBlockName(
    _In_ HC_FX_BLOCK_KIND Kind);

/* Lowers one entry point of a parsed program and builds its container, compile.cpp */
HRESULT
HcBuildShader(
    _In_ const HcPreprocessor& Pp,
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Outptr_result_maybenull_ ID3DBlob** Blob);

/* Fills Target for a shader profile name the compiler generates code for */
BOOL
HcParseShaderTarget(
    _In_z_ PCSTR Name,
    _Out_ HC_TARGET* Target);

/* Element type of an array, the type itself otherwise */
inline const HC_TYPE*
HcFxElementType(
    _In_ const HC_TYPE* Type)
{
    while (Type->Shape == HcShapeArray)
        Type = Type->Element;
    return Type;
}

/* Parser hooks: effect declarations at file scope, annotations, sampler state blocks, string initializers */
BOOL
HcFxParseTopLevel(
    _Inout_ HcParser& P);

VOID
HcFxParseAnnotations(
    _Inout_ HcParser& P,
    _In_opt_ const VOID* Owner,
    _Out_opt_ HC_FX_ANNOTATIONS* Into);

VOID
HcFxParseStateBlocks(
    _Inout_ HcParser& P,
    _In_ HC_VARIABLE* Variable);

VOID
HcFxParseBufferStart(
    _Inout_ HcParser& P,
    _In_ const HC_BUFFER* Buffer);

BOOL
HcFxParseStrings(
    _Inout_ HcParser& P,
    _In_ HC_VARIABLE* Variable);

/* Compiles a whole effect file into the binary ID3D10Effect and ID3DX11Effect load */
HRESULT
HcCompileEffect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs);
