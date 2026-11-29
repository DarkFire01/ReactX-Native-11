/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader reflection objects handed out by D3DReflect
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <memory>

class HcShaderReflection;

/* Types compare by the RDEF offset they were read from, so every type object carries one */
class HcTypeIdentity : public ID3D12ShaderReflectionType
{
public:
    constexpr HcTypeIdentity(
        _In_ UINT64 Where)
        : Origin(Where)
    {
    }

    static UINT64 OriginOf(_In_ ID3D12ShaderReflectionType* Type);

protected:
    UINT64 Origin;
};

class HcReflectionType final : public HcTypeIdentity
{
public:
    HcReflectionType(_In_ UINT Offset);

    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_TYPE_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetMemberTypeByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetMemberTypeByName(_In_ LPCSTR Name) override;
    STDMETHODIMP_(LPCSTR) GetMemberTypeName(_In_ UINT Index) override;
    STDMETHODIMP IsEqual(_In_ ID3D12ShaderReflectionType* Type) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetSubType(VOID) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetBaseClass(VOID) override;
    STDMETHODIMP_(UINT) GetNumInterfaces(VOID) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetInterfaceByIndex(_In_ UINT Index) override;
    STDMETHODIMP IsOfType(_In_ ID3D12ShaderReflectionType* Type) override;
    STDMETHODIMP ImplementsInterface(_In_ ID3D12ShaderReflectionType* Base) override;

    D3D12_SHADER_TYPE_DESC Desc;
    std::vector<LPCSTR> MemberNames;
    std::vector<HcReflectionType*> Members;
    std::vector<HcReflectionType*> Interfaces;
    HcReflectionType* SubType = nullptr;
    HcReflectionType* BaseClass = nullptr;
};

/* The variable interface d3dcompiler_40 hands out: no GetBuffer and the shorter description */
class HcBetaVariable
{
public:
    constexpr HcBetaVariable(_In_opt_ ID3D12ShaderReflectionVariable* Variable) : Inner(Variable) {}

    virtual HRESULT STDMETHODCALLTYPE GetDesc(_Out_ D3D12_SHADER_VARIABLE_DESC* Desc);
    virtual ID3D12ShaderReflectionType* STDMETHODCALLTYPE GetType(VOID);
    virtual UINT STDMETHODCALLTYPE GetInterfaceSlot(_In_ UINT ArrayIndex);

    ID3D12ShaderReflectionVariable* Inner;
};

class HcReflectionVariable final : public ID3D12ShaderReflectionVariable
{
public:
    HcReflectionVariable(VOID);

    /* What callers get: this object, or its beta shape for d3dcompiler_40 */
    ID3D12ShaderReflectionVariable* Handle(VOID);

    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_VARIABLE_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetType(VOID) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetBuffer(VOID) override;
    STDMETHODIMP_(UINT) GetInterfaceSlot(_In_ UINT ArrayIndex) override;

    D3D12_SHADER_VARIABLE_DESC Desc;
    HcReflectionType* Type = nullptr;
    ID3D12ShaderReflectionConstantBuffer* Owner = nullptr;
    HcBetaVariable Beta;
};

class HcReflectionBuffer final : public ID3D12ShaderReflectionConstantBuffer
{
public:
    HcReflectionBuffer(VOID);

    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_BUFFER_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;

    D3D12_SHADER_BUFFER_DESC Desc;
    std::vector<HcReflectionVariable*> Variables;
};

/* Raw counters from the STAT chunk, one dword each */
enum HC_STAT_FIELD
{
    HcStatInstructions,
    HcStatTemps,
    HcStatDefs,
    HcStatDcls,
    HcStatFloatOps,
    HcStatIntOps,
    HcStatUintOps,
    HcStatStaticFlow,
    HcStatDynamicFlow,
    HcStatMacros,
    HcStatTempArrays,
    HcStatArrayOps,
    HcStatCuts,
    HcStatEmits,
    HcStatSamples,
    HcStatLoads,
    HcStatCompares,
    HcStatBiasSamples,
    HcStatGradients,
    HcStatMovs,
    HcStatMovcs,
    HcStatConversions,
    HcStatBitwise,
    HcStatInputPrimitive,
    HcStatOutputTopology,
    HcStatMaxVertices,
    HcStatReserved0,
    HcStatReserved1,
    HcStatSampleRate,
    HcStatGsInstances,
    HcStatControlPoints,
    HcStatTessOutput,
    HcStatTessPartitioning,
    HcStatTessDomain,
    HcStatBarriers,
    HcStatInterlocked,
    HcStatStores,
    HcStatFieldCount
};

class HcShaderReflection final : public ID3D12ShaderReflection
{
public:
    HcShaderReflection(VOID);

    HRESULT Initialize(_In_ const HcContainer& Container, _In_ REFIID Riid);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDesc(_In_ UINT Index, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP GetInputParameterDesc(_In_ UINT Index, _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Desc) override;
    STDMETHODIMP GetOutputParameterDesc(_In_ UINT Index, _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Desc) override;
    STDMETHODIMP GetPatchConstantParameterDesc(_In_ UINT Index, _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDescByName(_In_ LPCSTR Name, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP_(UINT) GetMovInstructionCount(VOID) override;
    STDMETHODIMP_(UINT) GetMovcInstructionCount(VOID) override;
    STDMETHODIMP_(UINT) GetConversionInstructionCount(VOID) override;
    STDMETHODIMP_(UINT) GetBitwiseInstructionCount(VOID) override;
    STDMETHODIMP_(D3D_PRIMITIVE) GetGSInputPrimitive(VOID) override;
    STDMETHODIMP_(BOOL) IsSampleFrequencyShader(VOID) override;
    STDMETHODIMP_(UINT) GetNumInterfaceSlots(VOID) override;
    STDMETHODIMP GetMinFeatureLevel(_Out_ D3D_FEATURE_LEVEL* Level) override;
    STDMETHODIMP_(UINT) GetThreadGroupSize(_Out_opt_ UINT* SizeX, _Out_opt_ UINT* SizeY, _Out_opt_ UINT* SizeZ) override;
    STDMETHODIMP_(UINT64) GetRequiresFlags(VOID) override;

    /* Storage the parsers hand strings, default values and sub objects to */
    HRESULT KeepString(_In_reads_(Length) const char* Text, _In_ SIZE_T Length, _Outptr_ LPCSTR* Kept);
    HRESULT KeepBytes(_In_reads_bytes_(Size) const BYTE* Data, _In_ UINT Size, _Outptr_ LPVOID* Kept);
    HcReflectionType* NewType(_In_ UINT Offset);
    HcReflectionVariable* NewVariable(VOID);
    HcReflectionBuffer* NewBuffer(VOID);

    D3D12_SHADER_DESC Desc;
    UINT ProgramType = 0;
    UINT ModelVersion = 0;
    UINT LegacyModel = 0;
    UINT InterfaceSlots = 0;
    UINT ThreadGroup[3] = {};
    UINT64 RequiresFlags = 0;
    UINT Stat[HcStatFieldCount] = {};
    std::vector<HcReflectionBuffer*> Buffers;
    std::vector<D3D12_SHADER_INPUT_BIND_DESC> Bindings;
    std::vector<D3D12_SIGNATURE_PARAMETER_DESC> Inputs;
    std::vector<D3D12_SIGNATURE_PARAMETER_DESC> Outputs;
    std::vector<D3D12_SIGNATURE_PARAMETER_DESC> PatchConstants;

private:
    ~HcShaderReflection(VOID) = default;

    HRESULT ReadStatistics(_In_reads_bytes_(Size) const BYTE* Data, _In_ UINT Size);

    LONG RefCount = 1;
    BOOL Version11 = FALSE;
    std::vector<std::unique_ptr<char[]>> StringStore;
    std::vector<std::unique_ptr<BYTE[]>> ByteStore;
    std::vector<std::unique_ptr<HcReflectionType>> TypeStore;
    std::vector<std::unique_ptr<HcReflectionVariable>> VariableStore;
    std::vector<std::unique_ptr<HcReflectionBuffer>> BufferStore;
};

/* The stand ins lookups that miss hand out */
ID3D12ShaderReflectionConstantBuffer*
HcGetMissingBuffer(VOID);

ID3D12ShaderReflectionVariable*
HcGetMissingVariable(VOID);

/* Chunk readers, each fills part of the reflection from one chunk */
HRESULT
HcReadLegacyVersion(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ const BYTE* Limit);

HRESULT
HcScanDeclarations(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ const BYTE* Limit);

HRESULT
HcReadFeatureFlags(
    _Inout_ HcShaderReflection* Reflection,
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size);

HRESULT
HcReadResources(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ UINT Size,
    _In_ const BYTE* Limit);

HRESULT
HcReadSignature(
    _Inout_ HcShaderReflection* Reflection,
    _In_opt_ const BYTE* Chunk,
    _In_ UINT ElementSize,
    _In_ const BYTE* Limit,
    _Inout_ std::vector<D3D12_SIGNATURE_PARAMETER_DESC>* Elements,
    _Out_ UINT* Count);
