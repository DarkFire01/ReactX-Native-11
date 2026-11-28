/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D11Linker: links function linking graphs and remaps compute shaders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "module.hpp"
#include "sm4code.hpp"

/* Linker error numbers, reported as "error X<number>" */
#define HC_LINK_E_ARGUMENT 9200
#define HC_LINK_E_MISSING_FUNCTION 9201
#define HC_LINK_E_PROTOTYPE 9202
#define HC_LINK_E_ENTRY_SET 9203
#define HC_LINK_E_TEMPS 9205
#define HC_LINK_E_PACK 9206
#define HC_LINK_E_SAMPLER 9207
#define HC_LINK_E_RESOURCE 9208
#define HC_LINK_E_UAV 9209
#define HC_LINK_E_BUFFER 9210
#define HC_LINK_E_VERSION 9211
#define HC_LINK_E_IMMEDIATE 9212
#define HC_LINK_E_SEMANTIC 9213
#define HC_LINK_E_GENERATE 9214
#define HC_LINK_E_LEGACY_BLOB 9216
#define HC_LINK_E_UNINITIALIZED 9220
#define HC_LINK_E_DUPLICATE 9221
#define HC_LINK_E_CLIP_ARGUMENT 9222
#define HC_LINK_E_CLIP_COUNT 9223
#define HC_LINK_E_CLIP_TARGET 9224
#define HC_LINK_E_CLIP_DISTANCE 9225
#define HC_LINK_E_CLIP_POSITION 9226

/* Clip planes AddClipPlaneFromCBuffer accepts */
#define HC_LINK_MAX_CLIP_PLANES 6
#define HC_LINK_MAX_CLIP_BUFFER 14
#define HC_LINK_MAX_CLIP_ENTRY 4095

/* What a target allows for one signature semantic; Name is NULL for the entry that matches the rest */
struct HC_LINK_SEMANTIC
{
    const char* Name;
    D3D_NAME Kind;
    UINT SystemValue;
    UINT MinMajor;
    UINT MinMinor;
    BOOL IntegerInput;
    UINT MinIndex;
    UINT MaxIndex;
    UINT MinComponents;
    UINT MaxComponents;
    /* Readable as a normal register, its own register outside the packed ones, listed in the signature */
    BOOL Register;
    BOOL Dedicated;
    BOOL Listed;
    D3D_REGISTER_COMPONENT_TYPE ComponentType;
    /* Takes a whole register at its semantic index, and the class registers may be shared within */
    BOOL Fixed;
    UINT PackClass;
    UINT InputOperand;
    UINT OutputOperand;
    UINT Declaration;
    D3D_INTERPOLATION_MODE Interpolation;
    D3D_INTERPOLATION_MODE AlternateInterpolation;
};

/* Limits and signature rules of one shader target */
struct HC_LINK_PROFILE
{
    UINT Major;
    UINT Minor;
    D3D_FEATURE_LEVEL FeatureLevel;
    D3D10_SB_TOKENIZED_PROGRAM_TYPE ProgramType;
    UINT InstructionLimit;
    UINT ArithmeticLimit;
    UINT TextureLimit;
    UINT InputRegisters;
    UINT OutputRegisters;
    UINT TempRegisters;
    UINT ResourceSlots;
    UINT SamplerSlots;
    UINT UavSlots;
    UINT BufferSlots;
    UINT BufferEntries;
    UINT LegacyConstants;
    UINT LegacyIntConstants;
    UINT LegacyBoolConstants;
    BOOL Swizzles;
    UINT LegacyVersion;
    const HC_LINK_SEMANTIC* const* Inputs;
    const HC_LINK_SEMANTIC* const* Outputs;
};

struct HC_LINK_TARGET
{
    const char* Name;
    const HC_LINK_PROFILE* Profile;
    const HC_LINK_PROFILE* Legacy;
};

/* A clip plane read from constant buffer Slot at Entry, and where the plane ends up */
struct HC_CLIP_PLANE
{
    UINT Slot;
    UINT Entry;
    UINT Register;
    UINT Component;
};

/* Declared properties of one real resource or UAV slot */
struct HC_LINK_VIEW
{
    UINT Opcode;
    BOOL Used;
    UINT ReturnType[4];
    UINT Dimension;
    UINT Stride;
    UINT Flags;
};

class HcFunctionLinker final : public ID3D11Linker
{
public:
    HcFunctionLinker(VOID);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP Link(_In_ ID3D11ModuleInstance* Entry, _In_ LPCSTR EntryName, _In_ LPCSTR TargetName, _In_ UINT Flags,
                      _Out_ ID3DBlob** Code, _Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors) override;
    STDMETHODIMP UseLibrary(_In_ ID3D11ModuleInstance* Library) override;
    STDMETHODIMP AddClipPlaneFromCBuffer(_In_ UINT BufferSlot, _In_ UINT BufferEntry) override;

    HRESULT Error(_In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);

    const HC_LINK_TARGET* Target = nullptr;
    const HC_LINK_PROFILE* Profile = nullptr;
    std::string TargetName;
    HcBoundModule* Entry = nullptr;
    std::vector<HcBoundModule*> Libraries;
    std::vector<HC_CLIP_PLANE> ClipPlanes;
    std::vector<HC_LINK_VIEW> ResourceViews;
    std::vector<HC_LINK_VIEW> UavViews;
    UINT64 FeatureFlags = 0;

private:
    ~HcFunctionLinker(VOID);

    HRESULT RemapComputeShader(_Inout_ HcContainerWriter* Writer);
    HRESULT RemapComputeCode(_Inout_ HcContainerWriter* Writer, _In_reads_bytes_(Size) const BYTE* Chunk, _In_ UINT Size);
    HRESULT RecordComputeView(_In_ const UINT* Tokens, _In_ UINT Length);
    VOID EmitComputeViews(_Inout_ std::vector<UINT>* Code);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    std::string Messages;
};

/* Token level view of one shader model 4 or 5 instruction */
struct HC_LINK_OPERAND
{
    /* Position of the operand token within the instruction */
    UINT Position;
    UINT Type;
    UINT IndexCount;
    UINT Representation[3];
    /* Position of each immediate index dword, or MAXUINT for a purely relative index */
    UINT IndexPosition[3];
};

struct HC_LINK_INSTRUCTION
{
    UINT Opcode;
    UINT Length;
    UINT ExtendedCount;
    UINT OperandCount;
    HC_LINK_OPERAND Operand[HC_SM4_MAX_OPERANDS];
};

/* Splits an instruction into operands; FALSE when it does not fit in Available dwords */
BOOL
HcLinkParseInstruction(
    _In_reads_(Available) const UINT* Tokens,
    _In_ UINT Available,
    _Out_ HC_LINK_INSTRUCTION* Instruction);

/* TRUE for the opcodes the linker treats as declarations */
BOOL
HcLinkIsDeclaration(
    _In_ UINT Opcode);
