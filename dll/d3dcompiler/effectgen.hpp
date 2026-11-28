/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect description the effect compiler builds and serializes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "effect.hpp"

#include <deque>

/* Type classes of the effect binary */
#define HC_FX_CLASS_NUMERIC 1
#define HC_FX_CLASS_OBJECT 2
#define HC_FX_CLASS_STRUCT 3
#define HC_FX_CLASS_INTERFACE 4

/* Object kinds of the effect binary */
#define HC_FX_STRING 1
#define HC_FX_BLEND 2
#define HC_FX_DEPTH_STENCIL 3
#define HC_FX_RASTERIZER 4
#define HC_FX_PIXEL_SHADER 5
#define HC_FX_VERTEX_SHADER 6
#define HC_FX_GEOMETRY_SHADER 7
#define HC_FX_GEOMETRY_SHADER_SO 8
#define HC_FX_TEXTURE 9
#define HC_FX_TEXTURE_1D 10
#define HC_FX_TEXTURE_1D_ARRAY 11
#define HC_FX_TEXTURE_2D 12
#define HC_FX_TEXTURE_2D_ARRAY 13
#define HC_FX_TEXTURE_2D_MS 14
#define HC_FX_TEXTURE_2D_MS_ARRAY 15
#define HC_FX_TEXTURE_3D 16
#define HC_FX_TEXTURE_CUBE 17
#define HC_FX_RENDER_TARGET_VIEW 19
#define HC_FX_DEPTH_STENCIL_VIEW 20
#define HC_FX_SAMPLER 21
#define HC_FX_BUFFER 22
#define HC_FX_TEXTURE_CUBE_ARRAY 23
#define HC_FX_PIXEL_SHADER_5 25
#define HC_FX_VERTEX_SHADER_5 26
#define HC_FX_GEOMETRY_SHADER_5 27
#define HC_FX_COMPUTE_SHADER 28
#define HC_FX_HULL_SHADER 29
#define HC_FX_DOMAIN_SHADER 30
#define HC_FX_RW_TEXTURE_1D 31
#define HC_FX_RW_TEXTURE_1D_ARRAY 32
#define HC_FX_RW_TEXTURE_2D 33
#define HC_FX_RW_TEXTURE_2D_ARRAY 34
#define HC_FX_RW_TEXTURE_3D 35
#define HC_FX_RW_BUFFER 36
#define HC_FX_BYTE_ADDRESS_BUFFER 37
#define HC_FX_RW_BYTE_ADDRESS_BUFFER 38
#define HC_FX_STRUCTURED_BUFFER 39
#define HC_FX_RW_STRUCTURED_BUFFER 40
#define HC_FX_APPEND_STRUCTURED_BUFFER 43
#define HC_FX_CONSUME_STRUCTURED_BUFFER 44

/* How an assignment stores its value */
#define HC_FX_RHS_CONSTANT 1
#define HC_FX_RHS_VARIABLE 2
#define HC_FX_RHS_CONSTANT_INDEX 3
#define HC_FX_RHS_VARIABLE_INDEX 4
#define HC_FX_RHS_EXPRESSION_INDEX 5
#define HC_FX_RHS_EXPRESSION 6
#define HC_FX_RHS_INLINE_SHADER 7
#define HC_FX_RHS_INLINE_SHADER_5 8

/* Component types of assignment constants */
#define HC_FX_CONSTANT_FLOAT 1
#define HC_FX_CONSTANT_INT 2
#define HC_FX_CONSTANT_UINT 3
#define HC_FX_CONSTANT_BOOL 4

struct HC_FX_TYPE;
struct HC_FX_SIGNATURES;

struct HC_FX_MEMBER
{
    std::string Name;
    std::string Semantic;
    UINT Offset = 0;
    const HC_FX_TYPE* Type = nullptr;
};

struct HC_FX_TYPE
{
    UINT Class = 0;
    std::string Name;
    UINT Elements = 0;
    UINT Size = 0;
    UINT Stride = 0;
    UINT Packed = 0;
    /* Numeric layout bits or object kind */
    UINT Desc = 0;
    std::vector<HC_FX_MEMBER> Members;
};

struct HC_FX_OUT_ANNOTATION
{
    std::string Name;
    const HC_FX_TYPE* Type = nullptr;
    std::vector<UINT> Values;
    std::vector<std::string> Strings;
};

typedef std::vector<HC_FX_OUT_ANNOTATION> HC_FX_OUT_ANNOTATIONS;

/* Compiled shader of a shader variable element or inline assignment */
struct HC_FX_SHADER
{
    BOOL Present = FALSE;
    std::vector<BYTE> Code;
    BOOL StreamOut = FALSE;
    std::string Decl;
    /* fx_5_0 form: one declaration per stream, how many slots it gave and the rasterized stream */
    std::string Decls[4];
    BOOL HasDecl[4] = {};
    UINT Streams = 0;
    UINT Stream = 0;
};

struct HC_FX_OUT_ASSIGN
{
    UINT State = 0;
    UINT Index = 0;
    UINT Rhs = HC_FX_RHS_CONSTANT;
    /* Constants: component type and bits */
    std::vector<std::pair<UINT, UINT>> Constants;
    /* Variables, and the array of an indexed reference */
    std::string Name;
    std::string IndexName;
    UINT ConstantIndex = 0;
    HC_FX_SHADER Shader;
    /* Expression blob that computes an index */
    std::vector<BYTE> Expression;
};

typedef std::vector<HC_FX_OUT_ASSIGN> HC_FX_OUT_BLOCK;

struct HC_FX_VAR
{
    std::string Name;
    std::string Semantic;
    const HC_FX_TYPE* Type = nullptr;
    UINT Offset = 0;
    UINT Bind = MAXUINT;
    UINT Flags = 0;
    BOOL Shared = FALSE;
    BOOL HasDefault = FALSE;
    std::vector<UINT> Default;
    HC_FX_OUT_ANNOTATIONS Annotations;
    std::vector<HC_FX_OUT_BLOCK> Blocks;
    std::vector<std::string> Strings;
    std::vector<HC_FX_SHADER> Shaders;
    /* Initializers the declaration gave */
    UINT Initialized = 0;
    /* Declaration order, for the forward reference check of assignments */
    UINT Order = 0;
};

struct HC_FX_CBUFFER
{
    std::string Name;
    UINT Size = 0;
    UINT Flags = 0;
    UINT Bind = MAXUINT;
    HC_FX_OUT_ANNOTATIONS Annotations;
    std::vector<HC_FX_VAR> Variables;
};

struct HC_FX_OUT_PASS
{
    std::string Name;
    HC_FX_OUT_ANNOTATIONS Annotations;
    HC_FX_OUT_BLOCK Assigns;
};

struct HC_FX_OUT_TECHNIQUE
{
    std::string Name;
    HC_FX_OUT_ANNOTATIONS Annotations;
    std::vector<HC_FX_OUT_PASS> Passes;
};

struct HC_FX_OUT_GROUP
{
    std::string Name;
    HC_FX_OUT_ANNOTATIONS Annotations;
    std::vector<HC_FX_OUT_TECHNIQUE> Techniques;
};

/* Collects the effect from the parsed program, compiles its shaders and writes the binary */
class HcFxBuilder
{
public:
    HcFxBuilder(_Inout_ HcDiagnostics& Diagnostics, _In_ const HcPreprocessor& Preprocessor, _Inout_ HcProgram& Prog,
                _In_ UINT Version, _In_ UINT CompileFlags1, _In_ UINT CompileFlags2);

    BOOL Build(VOID);
    HRESULT Write(_Outptr_ ID3DBlob** Blob);

    HRESULT Result = S_OK;

private:
    const HC_FX_TYPE* Intern(_In_ const HC_FX_TYPE& Type);
    const HC_FX_TYPE* NumericType(_In_ const HC_TYPE* Type, _Inout_ UINT* Offset);
    const HC_FX_TYPE* ConvertType(_In_ const HC_TYPE* Type, _In_ const HC_LOCATION& Location, _Inout_ UINT* Offset,
                                  _In_ BOOL InStruct);
    const HC_FX_TYPE* ObjectType(_In_ UINT Kind, _In_z_ PCSTR Name, _In_ UINT Count);
    VOID ConvertAnnotations(_In_opt_ const HC_FX_ANNOTATIONS* Source, _Out_ HC_FX_OUT_ANNOTATIONS& Out);
    VOID AddBuffer(_In_ const HC_BUFFER* Buffer, _In_ BOOL Shared);
    BOOL AddObject(_In_ const HC_VARIABLE* Variable);
    BOOL AddEffectObject(_In_ const HC_FX_OBJECT_DECL& Decl);
    BOOL AddGroup(_In_ const HC_FX_GROUP& Group);
    BOOL CompileShaderValue(_In_ const HC_FX_VALUE* Value, _In_ UINT Kind, _Out_ HC_FX_SHADER& Shader);

    /* effectassign.cpp */
    BOOL CompileBlock(_In_ const HC_FX_BLOCK& Block, _In_ HC_FX_BLOCK_KIND Kind, _Out_ HC_FX_OUT_BLOCK& Out);
    BOOL CompileAssign(_In_ const HC_FX_ASSIGN& Assign, _In_ HC_FX_BLOCK_KIND Kind, _Inout_ HC_FX_OUT_BLOCK& Out);
    BOOL CompileValue(_In_ const HC_FX_STATE* State, _In_ const HC_FX_VALUE* Value, _In_ HC_FX_BLOCK_KIND Kind,
                      _Out_ HC_FX_OUT_ASSIGN& Out);
    BOOL CompileObjectValue(_In_ const HC_FX_STATE* State, _In_ const HC_FX_VALUE* Value, _Out_ HC_FX_OUT_ASSIGN& Out);
    const HC_FX_VAR* FindVariable(_In_ const std::string& Name);
    BOOL UsesVariable(_In_ const HC_FX_VALUE* Value);
    BOOL IndexExpression(_In_ const HC_FX_VALUE* Value, _Out_ std::vector<BYTE>& Blob);
    BOOL Evaluate(_In_ const HC_FX_STATE* State, _In_ const HC_FX_VALUE* Value,
                  _Out_ std::vector<std::pair<UINT, UINT>>& Constants);
    BOOL Error(_In_ const HC_LOCATION& Location, _In_z_ _Printf_format_string_ PCSTR Format, ...);

    /* effectlink.cpp */
    BOOL SignaturesLink(_In_ const HC_FX_SIGNATURES& From, _In_ const HC_FX_SIGNATURES& To, _In_ UINT Link,
                        _Out_ BOOL* Compatible);
    BOOL StagesLink(_In_ const std::vector<HC_FX_SIGNATURES>& From, _In_ const std::vector<HC_FX_SIGNATURES>& To,
                    _In_ UINT Link, _Out_ UINT* Linkage);
    BOOL StageCandidates(_In_ const HC_FX_OUT_ASSIGN& Assign, _Out_ std::vector<const HC_FX_SHADER*>& Candidates,
                         _Out_ BOOL* Shared);
    BOOL CheckLinkage(_In_ const std::string& Technique, _In_ const std::string& Pass, _In_ const HC_FX_OUT_BLOCK& Assigns);

    HcDiagnostics& Diag;
    const HcPreprocessor& Pp;
    HcProgram& Program;
    BOOL Fx5;
    BOOL Fx41;
    UINT Flags1;
    UINT Flags2;
    UINT Tag;
    BOOL Child;
    BOOL Failed = FALSE;
    /* Variables declared before this order are visible to the assignments being compiled */
    UINT VisibleOrder = MAXUINT;
    /* Name of the shader variable whose initializer is being compiled */
    HC_LOCATION DeclLocation;

    std::deque<HC_FX_TYPE> Types;
    std::vector<HC_FX_CBUFFER> Buffers;
    std::vector<HC_FX_CBUFFER> SharedBuffers;
    std::vector<HC_FX_VAR> Objects;
    std::vector<HC_FX_VAR> SharedObjects;
    std::vector<HC_FX_OUT_GROUP> Groups;
};

/* Names and kinds, effectwrite.cpp */
std::string
HcFxNumericName(
    _In_ UINT Base,
    _In_ UINT Layout,
    _In_ UINT Rows,
    _In_ UINT Columns);

UINT
HcFxObjectKind(
    _In_ HC_OBJECT Object,
    _In_ BOOL Fx5,
    _Out_ PCSTR* Name);
