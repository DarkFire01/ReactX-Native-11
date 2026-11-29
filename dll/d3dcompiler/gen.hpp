/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 4 and 5 code generation and container assembly
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "ir.hpp"
#include "reflect.hpp"

#include <set>

/* Where the code of one queued instruction starts, its debug site and the values it reads and writes */
struct HC_CODE_MARK
{
    UINT Token = 0;
    UINT Site = HC_NONE;
    std::vector<UINT> Reads;
    std::vector<UINT> Writes;
};

/* What code generation hands to the reflection and signature writers */
struct HC_SHADER_CODE
{
    std::vector<UINT> Tokens;
    /* Per constant buffer in program order: slot or HC_NONE when the shader does not read it */
    std::vector<UINT> BufferSlot;
    std::vector<UINT> BufferRegisters;
    std::vector<BOOL> BufferDynamic;
    /* Shader model 5.1 range ids of the constant buffers */
    std::vector<UINT> BufferRange;
    std::set<const HC_VARIABLE*> UsedVariables;
    /* Hull shaders: variables the code reads that reflection still leaves unmarked */
    std::set<const HC_VARIABLE*> UnmarkedReads;
    UINT Stat[HcStatFieldCount] = {};
    UINT TempCount = 0;
    /* D3D_SHADER_REQUIRES_* flags for the SFI0 chunk */
    UINT64 Requires = 0;
    /* Code of each debug site in emission order, and temp registers of the values it touches */
    std::vector<HC_CODE_MARK> Sites;
    std::vector<std::pair<UINT, UINT>> TempOf;
    /* Aux of every sample instruction in token order; 1 marks a projected shader model 2 and 3 sample */
    std::vector<UINT> SampleForms;
};

/* Packs signatures, assigns resource slots and emits the token stream */
BOOL
HcGenerateCode(
    _Inout_ HcProgram& Program,
    _Inout_ HcIr& Ir,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ HC_SHADER_CODE& Code);

/* Turns reads of tbuffer variables into loads from the tbuffer's t# binding */
BOOL
HcLoadTextureBuffers(
    _Inout_ HcProgram& Program,
    _Inout_ HcIr& Ir,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag);

/* Compiles the shader model 2 version of a feature level 9 shader into an Aon9 chunk */
BOOL
HcBuildLevel9(
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<BYTE>& Chunk);

/* Builds the DXBC container with RDEF, signatures, code and STAT, and Aon9 when Legacy has one */
HRESULT
HcBuildContainer(
    _In_ HcProgram& Program,
    _In_ HcIr& Ir,
    _In_ const HC_SHADER_CODE& Code,
    _In_ const HC_TARGET& Target,
    _In_ const std::vector<BYTE>& Legacy,
    _Outptr_ ID3DBlob** Blob);
