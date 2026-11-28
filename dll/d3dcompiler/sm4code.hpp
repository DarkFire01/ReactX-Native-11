/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 4 and 5 token stream decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <d3d11TokenizedProgramFormat.hpp>

#define HC_SM4_OPCODE_COUNT 236
#define HC_SM4_MAX_OPERANDS 8
#define HC_SM4_MAX_EXTENDED 3

/* Broad instruction families, used to tell declarations from code */
enum HC_SM4_OPCODE_CLASS
{
    HcSm4ClassFloat,
    HcSm4ClassInt,
    HcSm4ClassUint,
    HcSm4ClassBit,
    HcSm4ClassFlow,
    HcSm4ClassTexture,
    HcSm4ClassDeclaration,
    HcSm4ClassAtomic,
    HcSm4ClassMemory,
    HcSm4ClassDouble,
    HcSm4ClassFloatToDouble,
    HcSm4ClassDoubleToFloat,
    HcSm4ClassDebug,
};

struct HC_SM4_OPCODE_INFO
{
    const char* Name;
    UCHAR OperandCount;
    /* Bit N set when operand N carries the destination's minimum precision */
    UCHAR PrecisionMask;
    UCHAR Class;
};

/* One dimension of a register index */
struct HC_SM4_INDEX
{
    D3D10_SB_OPERAND_INDEX_REPRESENTATION Representation;
    UINT64 Value;
    /* Register that supplies the relative part, when there is one */
    D3D10_SB_OPERAND_TYPE RelativeType;
    UINT RelativeIndexCount;
    UINT RelativeIndex[2];
    UINT RelativeComponent;
    UINT RelativeMinPrecision;
};

struct HC_SM4_OPERAND
{
    D3D10_SB_OPERAND_TYPE Type;
    D3D10_SB_OPERAND_NUM_COMPONENTS Components;
    D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE Selection;
    UINT Mask;
    UCHAR Swizzle[4];
    UINT Select;
    D3D10_SB_OPERAND_MODIFIER Modifier;
    UINT MinPrecision;
    BOOL NonUniform;
    UINT IndexCount;
    HC_SM4_INDEX Index[3];
    UINT Immediate[4];
};

/* Payload of a shader message custom data block */
struct HC_SM4_MESSAGE
{
    UINT Type;
    UINT Format;
    const char* Text;
    UINT ArgumentCount;
    std::vector<HC_SM4_OPERAND> Arguments;
};

struct HC_SM4_INSTRUCTION
{
    D3D10_SB_OPCODE_TYPE Opcode;
    UINT Length;
    BOOL Saturate;
    UINT PreciseMask;
    BOOL NonZero;

    UINT ExtendedCount;
    D3D10_SB_EXTENDED_OPCODE_TYPE Extended[HC_SM4_MAX_EXTENDED];
    INT TexelOffset[3];
    UINT ResourceDimension;
    UINT ResourceStride;
    UINT ResourceReturn[4];

    UINT OperandCount;
    HC_SM4_OPERAND Operand[HC_SM4_MAX_OPERANDS];

    /* Declaration fields, meaning depends on the opcode */
    UINT Dimension;
    UINT SampleCount;
    UINT ReturnType[4];
    UINT Space;
    UINT Stride;
    UINT Count;
    UINT Value;
    UINT Name;
    UINT Interpolation;
    UINT Flags;
    UINT ThreadGroup[3];
    UINT Register;
    UINT ArrayLength;
    BOOL Dynamic;
    BOOL SyncThreads;
    BOOL SyncGroupMemory;
    BOOL SyncGroupUav;
    BOOL SyncGlobalUav;

    /* Function tables, interface bodies and custom data */
    UINT CustomClass;
    std::vector<UINT> Data;
    BOOL HasMessage;
    HC_SM4_MESSAGE Message;
};

const HC_SM4_OPCODE_INFO*
HcSm4GetOpcodeInfo(
    _In_ UINT Opcode);

/* TRUE for code the GPU runs, as opposed to declarations; Phase reports hull shader phase markers */
BOOL
HcSm4IsExecutable(
    _In_ const HC_SM4_INSTRUCTION* Instruction,
    _Out_opt_ BOOL* Phase);

/* Walks the instructions of a SHDR or SHEX chunk */
class HcSm4Reader
{
public:
    HRESULT Open(_In_reads_bytes_(Size) const BYTE* Chunk, _In_ UINT Size);

    UINT GetVersion(VOID) const { return Version; }
    UINT GetProgramType(VOID) const { return Version >> 16; }
    BOOL IsShaderModel51(VOID) const;
    BOOL AtEnd(VOID) const { return Position >= End; }
    /* Byte offset of the next instruction from the start of the chunk */
    UINT GetOffset(VOID) const { return Position * 4; }
    HRESULT Next(_Out_ HC_SM4_INSTRUCTION* Instruction);

private:
    BOOL Take(_Out_ UINT* Token);
    BOOL Peek(_Out_ UINT* Token) const;
    HRESULT ReadOperand(_Out_ HC_SM4_OPERAND* Operand);
    HRESULT ReadOperandsInto(_In_ UINT Start, _In_ UINT Limit, _In_ UINT Count, _Inout_ HC_SM4_MESSAGE* Message);

    const UINT* Tokens = nullptr;
    UINT Version = 0;
    UINT Position = 0;
    UINT End = 0;
    UINT Limit = 0;
};
