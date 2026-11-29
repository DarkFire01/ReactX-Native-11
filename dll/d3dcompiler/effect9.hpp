/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 effects, the fx_2_0 target
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "effect.hpp"

/* Parameter types and classes of the Direct3D 9 effect binary, as D3DXPARAMETER_TYPE and D3DXPARAMETER_CLASS */
#define HC_FX9_TYPE_VOID 0
#define HC_FX9_TYPE_BOOL 1
#define HC_FX9_TYPE_INT 2
#define HC_FX9_TYPE_FLOAT 3
#define HC_FX9_TYPE_STRING 4
#define HC_FX9_TYPE_TEXTURE 5
#define HC_FX9_TYPE_TEXTURE1D 6
#define HC_FX9_TYPE_TEXTURE2D 7
#define HC_FX9_TYPE_TEXTURE3D 8
#define HC_FX9_TYPE_TEXTURECUBE 9
#define HC_FX9_TYPE_SAMPLER 10
#define HC_FX9_TYPE_SAMPLER1D 11
#define HC_FX9_TYPE_SAMPLER2D 12
#define HC_FX9_TYPE_SAMPLER3D 13
#define HC_FX9_TYPE_SAMPLERCUBE 14
#define HC_FX9_TYPE_PIXELSHADER 15
#define HC_FX9_TYPE_VERTEXSHADER 16

#define HC_FX9_CLASS_SCALAR 0
#define HC_FX9_CLASS_VECTOR 1
#define HC_FX9_CLASS_MATRIX_ROWS 2
#define HC_FX9_CLASS_MATRIX_COLUMNS 3
#define HC_FX9_CLASS_OBJECT 4
#define HC_FX9_CLASS_STRUCT 5

/* What a Direct3D 9 effect state holds */
enum HC_FX9_STATE_TYPE
{
    HcFx9StateDword,
    HcFx9StateBool,
    HcFx9StateInt,
    HcFx9StateFloat,
    HcFx9StateTexture,
    HcFx9StateSampler,
    HcFx9StatePixelShader,
    HcFx9StateVertexShader,
    HcFx9StateBlock,
};

/* Index count of states that need an index but take any */
#define HC_FX9_ANY_INDEX 0

struct HC_FX9_STATE
{
    PCSTR Name;
    HC_FX9_STATE_TYPE Type;
    /* Dword states that also take a four float color */
    BOOL Color;
    UINT Rows;
    UINT Columns;
    /* 1 for states without an index, HC_FX9_ANY_INDEX, or the number of indices */
    UINT Count;
    /* Device call class in the high byte, the Direct3D state number below it */
    UINT Code;
    const HC_FX_ENUM* Values;
};

/* Device call classes of HC_FX9_STATE::Code */
#define HC_FX9_CODE_CLASS(Code) ((Code) >> 24)
#define HC_FX9_CALL_SAMPLER 3
#define HC_FX9_CALL_FVF 5
#define HC_FX9_CALL_TEXTURE 9
#define HC_FX9_CALL_VERTEX_SHADER 10
#define HC_FX9_CALL_PIXEL_SHADER 11
#define HC_FX9_CALL_VERTEX_CONSTANT 12
#define HC_FX9_CALL_PIXEL_CONSTANT 13

/* Index sampler_state blocks give their states, the runtime picks the real sampler */
#define HC_FX9_SAMPLER_BLOCK_INDEX 256

/* State tables, effect9state.cpp. Sampler is TRUE inside sampler_state blocks */
const HC_FX9_STATE*
HcFx9FindState(
    _In_ const std::string& Name,
    _In_ BOOL Sampler,
    _Out_ UINT* Number);

const HC_FX9_STATE*
HcFx9StateByNumber(
    _In_ UINT Number);

BOOL
HcFx9FindEnum(
    _In_ const HC_FX9_STATE* State,
    _In_ const std::string& Name,
    _Out_ UINT* Value);

/* Compiles a whole effect file into the binary ID3DXEffect loads */
HRESULT
HcCompileEffect9(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ UINT Flags1,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs);

/* Expression blob that computes a state value or shader array index from parameters, effect9expr.cpp */
struct HC_FX9_EXPR_INPUT
{
    std::string Name;
    const HC_TYPE* Type = nullptr;
    /* Default value of the parameter, one scalar per component */
    std::vector<HC_SCALAR> Default;
};

BOOL
HcFx9CompileExpression(
    _In_ const HC_FX_VALUE* Value,
    _In_ const std::vector<HC_FX9_EXPR_INPUT>& Inputs,
    _In_ UINT TableFlags,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<BYTE>& Blob,
    _Out_ UINT* Components,
    _Out_ HC_BASE* Base);
