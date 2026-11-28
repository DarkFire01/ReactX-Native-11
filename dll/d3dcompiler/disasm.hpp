/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations for the shader disassembler
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "sm4code.hpp"

#include <stdarg.h>
#include <map>

enum HC_TEXT_COLOR
{
    HcColorComment,
    HcColorKeyword,
    HcColorCode,
    HcColorLiteral,
};

struct ID3D11ShaderTrace;
struct D3D11_TRACE_STEP;

/* The trace step being listed by D3DDisassemble11Trace */
struct HC_TRACE_CURSOR
{
    ID3D11ShaderTrace* Trace;
    const D3D11_TRACE_STEP* Step;
    UINT StepIndex;
    UINT64 Cycle;
};

/* Growing text buffer with the column and color handling the listings need */
class HcDisasmText
{
public:
    VOID Printf(_In_z_ _Printf_format_string_ const char* Format, ...);
    VOID Append(_In_z_ const char* Text);
    VOID Align(_In_ UINT Column);
    VOID SetColor(_In_ HC_TEXT_COLOR Color);
    VOID UnsetColor(VOID);

    const std::string& GetText(VOID) const { return Text; }

    BOOL Html = FALSE;
    BOOL Numbering = FALSE;
    BOOL Cycles = FALSE;
    BOOL Offsets = FALSE;
    BOOL NoDebugInfo = FALSE;
    BOOL InstructionOnly = FALSE;
    BOOL DefaultValues = FALSE;
    BOOL HexLiterals = FALSE;
    /* Shader model 5.1 spells resource registers in upper case */
    BOOL RangeRegisters = FALSE;
    /* Register values are appended to operands while this is set */
    const HC_TRACE_CURSOR* Trace = nullptr;

private:
    std::string Text;
};

/* Newline, then Message in the comment color; Message is used as a format string */
VOID
HcErrorComment(
    _Inout_ HcDisasmText* Out,
    _In_z_ const char* Message);

/* Prints a 32 bit literal whose type the instruction does not pin down */
VOID
HcPrintLooseLiteral(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Bits);

/* Disassembler spelling of a register type, or nullptr when unknown */
const char*
HcRegisterName(
    _In_ const HcDisasmText* Out,
    _In_ UINT Type);

/* A type from the resource definition chunk */
struct HC_RDEF_TYPE
{
    UINT Class;
    UINT Type;
    UINT Rows;
    UINT Columns;
    UINT Elements;
    UINT MemberCount;
    UINT Offset;
    const char* Name;
    std::vector<const char*> MemberNames;
    std::vector<HC_RDEF_TYPE> Members;
};

struct HC_RDEF_VARIABLE
{
    const char* Name;
    UINT StartOffset;
    UINT Size;
    UINT Flags;
    const BYTE* DefaultValue;
    UINT StartTexture;
    UINT TextureSize;
    UINT StartSampler;
    UINT SamplerSize;
    HC_RDEF_TYPE Type;
};

struct HC_RDEF_BUFFER
{
    const char* Name;
    UINT Type;
    UINT VariableCount;
    UINT Size;
    UINT Flags;
    std::vector<HC_RDEF_VARIABLE> Variables;
};

struct HC_RDEF_BINDING
{
    const char* Name;
    UINT Type;
    UINT BindPoint;
    UINT BindCount;
    UINT Flags;
    UINT ReturnType;
    UINT Dimension;
    UINT NumSamples;
    UINT Space;
    UINT Id;
};

struct HC_SIGNATURE_ELEMENT
{
    const char* Name;
    UINT SemanticIndex;
    UINT Register;
    UINT SystemValue;
    UINT ComponentType;
    UINT Mask;
    UINT ReadWrite;
    UINT Stream;
    UINT MinPrecision;
};

/* One entry of a library function signature; entry zero is the return value */
struct HC_FUNCTION_PARAMETER
{
    const char* Name;
    const char* Semantic;
    UINT Type;
    UINT Class;
    UINT Rows;
    UINT Columns;
    UINT Flags;
    UINT FirstInRegister;
    UINT FirstInComponent;
    UINT FirstOutRegister;
    UINT FirstOutComponent;
};

/* What the listing header needs to know about a shader */
struct HC_SHADER_SUMMARY
{
    BOOL IsFunction;
    BOOL HasReturn;
    std::vector<HC_FUNCTION_PARAMETER> Parameters;
    UINT Version;
    const char* Creator;
    UINT64 RequiresFlags;
    std::vector<HC_RDEF_BUFFER> Buffers;
    std::vector<HC_RDEF_BINDING> Bindings;
    std::vector<HC_SIGNATURE_ELEMENT> Inputs;
    std::vector<HC_SIGNATURE_ELEMENT> Outputs;
    std::vector<HC_SIGNATURE_ELEMENT> PatchConstants;
    UINT InstructionCount;
    UINT ControlPoints;
    UINT OutputPrimitive;
    UINT Partitioning;
    UINT Domain;
    BOOL SampleFrequency;
};

/* Mirrors the checks D3DReflect makes; fails when the reflection data is unusable */
HRESULT
HcSummarizeShader(
    _In_ const HcContainer& Container,
    _Out_ HC_SHADER_SUMMARY* Summary);

/* Same for one function of a library; End bounds every reference, like D3DReflectLibrary does */
HRESULT
HcSummarizeFunction(
    _In_ const HcContainer& Function,
    _In_ const BYTE* End,
    _Out_ HC_SHADER_SUMMARY* Summary);

class HcShaderPdb;
struct HC_PDB_PIECE;

/* Per call state of a disassembly */
struct HC_DISASM_JOB
{
    ~HC_DISASM_JOB(VOID);

    /* Debug information from the SPDB chunk */
    BOOL HasPdbChunk;
    HcShaderPdb* Pdb;
    std::vector<UINT> VisitedFrames;
    std::map<UINT, std::vector<const HC_PDB_PIECE*>> Contributions;
    UINT LastFile;
    UINT LastLine;
    UINT BlockLine;

    HcContainer Container;
    BOOL IsContainer;
    BOOL DebugHash;
    const char* Comments;
    SIZE_T StartOffset;
    SIZE_T InstructionLimit;
    UINT StartPosition;
    UINT FinishPosition;
    const BYTE* Code;
    UINT CodeSize;
    BOOL Sm51;
    BOOL HaveSummary;
    HC_SHADER_SUMMARY Summary;
    UINT Indent;
};

HRESULT
HcDisassembleSm4(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job);

/* Prints one decoded instruction as a listing line; Number is its executable index */
HRESULT
HcPrintInstruction(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_ const HC_SM4_INSTRUCTION* Instruction,
    _In_ UINT Number);

/* Appends "=values" for operand Slot of the traced step; RelativeSlot picks a relative index or is MAXUINT */
VOID
HcPrintTraceValue(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_ UINT Slot,
    _In_ UINT RelativeSlot,
    _In_ BOOL Double);

HRESULT
HcDisassembleSm2(
    _Inout_ HcDisasmText* Out,
    _In_opt_z_ const char* Comments,
    _In_ BOOL Standalone,
    _In_reads_bytes_(Bytes) const BYTE* Data,
    _In_ SIZE_T Bytes);

/* Available counts the bytes from Chunk to the end of the container */
VOID
HcPrintLegacyMapping(
    _Inout_ HcDisasmText* Out,
    _In_reads_bytes_(Available) const BYTE* Chunk,
    _In_ UINT Available);
