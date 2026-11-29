/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D11ShaderReflection and ID3D12ShaderReflection objects and D3DReflect
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "reflect.hpp"

/* Stand ins handed out for lookups that miss, every query on them fails */
class HcNullType final : public HcTypeIdentity
{
public:
    constexpr HcNullType(VOID) : HcTypeIdentity(MAXUINT64) {}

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
};

class HcNullVariable final : public ID3D12ShaderReflectionVariable
{
public:
    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_VARIABLE_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionType*) GetType(VOID) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetBuffer(VOID) override;
    STDMETHODIMP_(UINT) GetInterfaceSlot(_In_ UINT ArrayIndex) override;
};

class HcNullBuffer final : public ID3D12ShaderReflectionConstantBuffer
{
public:
    STDMETHODIMP GetDesc(_Out_ D3D12_SHADER_BUFFER_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;
};

/* ID3D11ShaderReflection of the August 2009 SDK (d3dcompiler_40 to 42) and of the June 2010 SDK (43) */
static const GUID HcIidBetaShaderReflection = { 0x17f27486, 0xa342, 0x4d10, { 0x88, 0x42, 0xab, 0x08, 0x74, 0xe7, 0xf6, 0x70 } };
static const GUID HcIid2010ShaderReflection = { 0x0a233719, 0x3960, 0x4578, { 0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1 } };

/* The shader reflection interface this version hands out */
static BOOL
HcIsReflectionInterface(
    _In_ REFIID Riid)
{
    switch (HcVersion.Reflect)
    {
        case HcReflectBeta:
            return IsEqualGUID(Riid, HcIidBetaShaderReflection);
        case HcReflectJune2010:
            return IsEqualGUID(Riid, HcIid2010ShaderReflection);
        default:
            return IsEqualGUID(Riid, IID_ID3D12ShaderReflection) || IsEqualGUID(Riid, IID_ID3D11ShaderReflection);
    }
}

static HcNullType HcMissingType;
static HcNullVariable HcMissingNullVariable;
static HcBetaVariable HcMissingBetaVariable(&HcMissingNullVariable);
static HcNullBuffer HcMissingBuffer;

/* The stand in variable in the shape this version hands variables out */
static ID3D12ShaderReflectionVariable*
HcMissingVariableHandle(VOID)
{
    if (HcVersion.Number == 40)
        return reinterpret_cast<ID3D12ShaderReflectionVariable*>(&HcMissingBetaVariable);
    return &HcMissingNullVariable;
}

STDMETHODIMP
HcNullType::GetDesc(
    _Out_ D3D12_SHADER_TYPE_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullType::GetMemberTypeByIndex(
    _In_ UINT Index)
{
    return this;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullType::GetMemberTypeByName(
    _In_ LPCSTR Name)
{
    return this;
}

STDMETHODIMP_(LPCSTR)
HcNullType::GetMemberTypeName(
    _In_ UINT Index)
{
    return "$Invalid";
}

STDMETHODIMP
HcNullType::IsEqual(
    _In_ ID3D12ShaderReflectionType* Type)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullType::GetSubType(VOID)
{
    return this;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullType::GetBaseClass(VOID)
{
    return this;
}

STDMETHODIMP_(UINT)
HcNullType::GetNumInterfaces(VOID)
{
    return 0;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullType::GetInterfaceByIndex(
    _In_ UINT Index)
{
    return this;
}

STDMETHODIMP
HcNullType::IsOfType(
    _In_ ID3D12ShaderReflectionType* Type)
{
    return E_FAIL;
}

STDMETHODIMP
HcNullType::ImplementsInterface(
    _In_ ID3D12ShaderReflectionType* Base)
{
    return E_FAIL;
}

STDMETHODIMP
HcNullVariable::GetDesc(
    _Out_ D3D12_SHADER_VARIABLE_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcNullVariable::GetType(VOID)
{
    return &HcMissingType;
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcNullVariable::GetBuffer(VOID)
{
    return &HcMissingBuffer;
}

STDMETHODIMP_(UINT)
HcNullVariable::GetInterfaceSlot(
    _In_ UINT ArrayIndex)
{
    return MAXUINT;
}

STDMETHODIMP
HcNullBuffer::GetDesc(
    _Out_ D3D12_SHADER_BUFFER_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcNullBuffer::GetVariableByIndex(
    _In_ UINT Index)
{
    return HcMissingVariableHandle();
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcNullBuffer::GetVariableByName(
    _In_ LPCSTR Name)
{
    return HcMissingVariableHandle();
}

ID3D12ShaderReflectionConstantBuffer*
HcGetMissingBuffer(VOID)
{
    return &HcMissingBuffer;
}

ID3D12ShaderReflectionVariable*
HcGetMissingVariable(VOID)
{
    return HcMissingVariableHandle();
}

UINT64
HcTypeIdentity::OriginOf(
    _In_ ID3D12ShaderReflectionType* Type)
{
    return static_cast<HcTypeIdentity*>(Type)->Origin;
}

HcReflectionType::HcReflectionType(
    _In_ UINT Offset)
    : HcTypeIdentity(Offset)
{
    memset(&Desc, 0, sizeof(Desc));
}

STDMETHODIMP
HcReflectionType::GetDesc(
    _Out_ D3D12_SHADER_TYPE_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionType::GetMemberTypeByIndex(
    _In_ UINT Index)
{
    if (Index >= Members.size())
        return &HcMissingType;

    return Members[Index];
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionType::GetMemberTypeByName(
    _In_ LPCSTR Name)
{
    if (Name == nullptr)
        return &HcMissingType;

    for (SIZE_T Index = 0; Index < MemberNames.size(); Index++)
    {
        if (strcmp(MemberNames[Index], Name) == 0)
            return Members[Index];
    }

    return &HcMissingType;
}

STDMETHODIMP_(LPCSTR)
HcReflectionType::GetMemberTypeName(
    _In_ UINT Index)
{
    if (Index >= MemberNames.size())
        return nullptr;

    return MemberNames[Index];
}

STDMETHODIMP
HcReflectionType::IsEqual(
    _In_ ID3D12ShaderReflectionType* Type)
{
    if (Type == nullptr || OriginOf(Type) != Origin)
        return S_FALSE;

    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionType::GetSubType(VOID)
{
    return SubType;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionType::GetBaseClass(VOID)
{
    return BaseClass;
}

STDMETHODIMP_(UINT)
HcReflectionType::GetNumInterfaces(VOID)
{
    return (UINT)Interfaces.size();
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionType::GetInterfaceByIndex(
    _In_ UINT Index)
{
    if (Index >= Interfaces.size())
        return &HcMissingType;

    return Interfaces[Index];
}

STDMETHODIMP
HcReflectionType::IsOfType(
    _In_ ID3D12ShaderReflectionType* Type)
{
    if (Type == nullptr)
        return S_FALSE;

    /* A class is of its own type and of every class it derives from */
    for (HcReflectionType* Walk = this; Walk != nullptr; Walk = Walk->BaseClass)
    {
        if (Walk->Origin == OriginOf(Type))
            return S_OK;
    }

    return S_FALSE;
}

STDMETHODIMP
HcReflectionType::ImplementsInterface(
    _In_ ID3D12ShaderReflectionType* Base)
{
    if (Base == nullptr)
        return S_FALSE;

    for (HcReflectionType* Interface : Interfaces)
    {
        if (Interface->Origin == OriginOf(Base))
            return S_OK;
    }

    if (BaseClass == nullptr)
        return S_FALSE;

    return BaseClass->ImplementsInterface(Base);
}

HcReflectionVariable::HcReflectionVariable(VOID) : Beta(this)
{
    memset(&Desc, 0, sizeof(Desc));
}

ID3D12ShaderReflectionVariable*
HcReflectionVariable::Handle(VOID)
{
    if (HcVersion.Number == 40)
        return reinterpret_cast<ID3D12ShaderReflectionVariable*>(&Beta);
    return this;
}

/* The beta description stops before the texture and sampler ranges */
HRESULT
STDMETHODCALLTYPE
HcBetaVariable::GetDesc(
    _Out_ D3D12_SHADER_VARIABLE_DESC* Desc)
{
    D3D12_SHADER_VARIABLE_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_FAIL;

    hr = Inner->GetDesc(&Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, offsetof(D3D12_SHADER_VARIABLE_DESC, StartTexture));
    return hr;
}

ID3D12ShaderReflectionType*
STDMETHODCALLTYPE
HcBetaVariable::GetType(VOID)
{
    return Inner->GetType();
}

UINT
STDMETHODCALLTYPE
HcBetaVariable::GetInterfaceSlot(
    _In_ UINT ArrayIndex)
{
    return Inner->GetInterfaceSlot(ArrayIndex);
}

STDMETHODIMP
HcReflectionVariable::GetDesc(
    _Out_ D3D12_SHADER_VARIABLE_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionType*)
HcReflectionVariable::GetType(VOID)
{
    return Type;
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcReflectionVariable::GetBuffer(VOID)
{
    return Owner;
}

STDMETHODIMP_(UINT)
HcReflectionVariable::GetInterfaceSlot(
    _In_ UINT ArrayIndex)
{
    /* Interface pointers keep their first slot in StartOffset and the slot count in Size */
    if (!(Desc.uFlags & D3D_SVF_INTERFACE_POINTER) || ArrayIndex >= Desc.Size)
        return MAXUINT;

    return Desc.StartOffset + ArrayIndex;
}

HcReflectionBuffer::HcReflectionBuffer(VOID)
{
    memset(&Desc, 0, sizeof(Desc));
}

STDMETHODIMP
HcReflectionBuffer::GetDesc(
    _Out_ D3D12_SHADER_BUFFER_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcReflectionBuffer::GetVariableByIndex(
    _In_ UINT Index)
{
    if (Index >= Variables.size())
        return HcMissingVariableHandle();

    return Variables[Index]->Handle();
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcReflectionBuffer::GetVariableByName(
    _In_ LPCSTR Name)
{
    if (Name == nullptr)
        return HcMissingVariableHandle();

    for (HcReflectionVariable* Variable : Variables)
    {
        if (strcmp(Variable->Desc.Name, Name) == 0)
            return Variable->Handle();
    }

    return HcMissingVariableHandle();
}

HcShaderReflection::HcShaderReflection(VOID)
{
    memset(&Desc, 0, sizeof(Desc));
}

HRESULT
HcShaderReflection::KeepString(
    _In_reads_(Length) const char* Text,
    _In_ SIZE_T Length,
    _Outptr_ LPCSTR* Kept)
{
    std::unique_ptr<char[]> Copy(new (std::nothrow) char[Length + 1]);

    if (!Copy)
        return E_OUTOFMEMORY;

    memcpy(Copy.get(), Text, Length);
    Copy[Length] = '\0';
    *Kept = Copy.get();
    StringStore.push_back(std::move(Copy));
    return S_OK;
}

HRESULT
HcShaderReflection::KeepBytes(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Outptr_ LPVOID* Kept)
{
    std::unique_ptr<BYTE[]> Copy(new (std::nothrow) BYTE[Size]);

    if (!Copy)
        return E_OUTOFMEMORY;

    memcpy(Copy.get(), Data, Size);
    *Kept = Copy.get();
    ByteStore.push_back(std::move(Copy));
    return S_OK;
}

HcReflectionType*
HcShaderReflection::NewType(
    _In_ UINT Offset)
{
    std::unique_ptr<HcReflectionType> Type(new (std::nothrow) HcReflectionType(Offset));
    HcReflectionType* Result = Type.get();

    if (Result != nullptr)
        TypeStore.push_back(std::move(Type));

    return Result;
}

HcReflectionVariable*
HcShaderReflection::NewVariable(VOID)
{
    std::unique_ptr<HcReflectionVariable> Variable(new (std::nothrow) HcReflectionVariable());
    HcReflectionVariable* Result = Variable.get();

    if (Result != nullptr)
        VariableStore.push_back(std::move(Variable));

    return Result;
}

HcReflectionBuffer*
HcShaderReflection::NewBuffer(VOID)
{
    std::unique_ptr<HcReflectionBuffer> Buffer(new (std::nothrow) HcReflectionBuffer());
    HcReflectionBuffer* Result = Buffer.get();

    if (Result != nullptr)
        BufferStore.push_back(std::move(Buffer));

    return Result;
}

HRESULT
HcShaderReflection::ReadStatistics(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size)
{
    /* STAT comes in 28, 29 and 37 dword layouts, each one extending the previous */
    if (Size != 28 * sizeof(UINT) && Size != 29 * sizeof(UINT) && Size != sizeof(Stat))
        return E_FAIL;

    memcpy(Stat, Data, Size);

    Desc.InstructionCount = Stat[HcStatInstructions];
    Desc.TempRegisterCount = Stat[HcStatTemps];
    Desc.TempArrayCount = Stat[HcStatTempArrays];
    Desc.DefCount = Stat[HcStatDefs];
    Desc.DclCount = Stat[HcStatDcls];
    Desc.TextureNormalInstructions = Stat[HcStatSamples];
    Desc.TextureLoadInstructions = Stat[HcStatLoads];
    Desc.TextureCompInstructions = Stat[HcStatCompares];
    Desc.TextureBiasInstructions = Stat[HcStatBiasSamples];
    Desc.TextureGradientInstructions = Stat[HcStatGradients];
    Desc.FloatInstructionCount = Stat[HcStatFloatOps];
    Desc.IntInstructionCount = Stat[HcStatIntOps];
    Desc.UintInstructionCount = Stat[HcStatUintOps];
    Desc.StaticFlowControlCount = Stat[HcStatStaticFlow];
    Desc.DynamicFlowControlCount = Stat[HcStatDynamicFlow];
    Desc.MacroInstructionCount = Stat[HcStatMacros];
    Desc.ArrayInstructionCount = Stat[HcStatArrayOps];
    Desc.CutInstructionCount = Stat[HcStatCuts];
    Desc.EmitInstructionCount = Stat[HcStatEmits];
    Desc.GSOutputTopology = (D3D_PRIMITIVE_TOPOLOGY)Stat[HcStatOutputTopology];
    Desc.GSMaxOutputVertexCount = Stat[HcStatMaxVertices];
    Desc.InputPrimitive = (D3D_PRIMITIVE)Stat[HcStatInputPrimitive];
    Desc.cGSInstanceCount = Stat[HcStatGsInstances];
    Desc.cControlPoints = Stat[HcStatControlPoints];
    Desc.HSOutputPrimitive = (D3D_TESSELLATOR_OUTPUT_PRIMITIVE)Stat[HcStatTessOutput];
    Desc.HSPartitioning = (D3D_TESSELLATOR_PARTITIONING)Stat[HcStatTessPartitioning];
    Desc.TessellatorDomain = (D3D_TESSELLATOR_DOMAIN)Stat[HcStatTessDomain];
    Desc.cBarrierInstructions = Stat[HcStatBarriers];
    Desc.cInterlockedInstructions = Stat[HcStatInterlocked];
    Desc.cTextureStoreInstructions = Stat[HcStatStores];
    return S_OK;
}

/* Where a signature can live, in the order the chunks are looked for */
struct HC_SIGNATURE_SOURCE
{
    UINT Tag;
    UINT ElementSize;
};

static const HC_SIGNATURE_SOURCE HcInputSources[] =
{
    { HC_TAG_ISGN, 24 },
    { HC_TAG_ISG1, 32 },
};

static const HC_SIGNATURE_SOURCE HcOutputSources[] =
{
    { HC_TAG_OSGN, 24 },
    { HC_TAG_OSG5, 28 },
    { HC_TAG_OSG1, 32 },
};

static const HC_SIGNATURE_SOURCE HcPatchSources[] =
{
    { HC_TAG_PCSG, 24 },
    { HC_TAG_PSG1, 32 },
};

static BOOL
HcFindSignature(
    _In_ const HcContainer& Container,
    _In_reads_(Count) const HC_SIGNATURE_SOURCE* Sources,
    _In_ UINT Count,
    _Out_ const BYTE** Chunk,
    _Out_ UINT* ElementSize)
{
    UINT Size;

    for (UINT Index = 0; Index < Count; Index++)
    {
        if (Container.Lookup(Sources[Index].Tag, Chunk, &Size))
        {
            *ElementSize = Sources[Index].ElementSize;
            return TRUE;
        }
    }

    *ElementSize = 0;
    return FALSE;
}

HRESULT
HcShaderReflection::Initialize(
    _In_ const HcContainer& Container,
    _In_ REFIID Riid)
{
    const BYTE* Limit = Container.GetBase() + Container.GetTotalSize();
    const BYTE* Chunk;
    UINT ElementSize;
    UINT Size;
    HRESULT hr;

    /* Older versions build the object first and only refuse the interface when asked for it */
    if (HcVersion.Reflect != HcReflectCurrent)
        Version11 = TRUE;
    else if (IsEqualGUID(Riid, IID_ID3D11ShaderReflection))
        Version11 = TRUE;
    else if (!IsEqualGUID(Riid, IID_ID3D12ShaderReflection))
        return E_NOINTERFACE;

    if (Container.Lookup(HC_TAG_AON9, &Chunk, &Size))
    {
        hr = HcReadLegacyVersion(this, Chunk, Chunk + Size);
        if (FAILED(hr))
            return hr;
    }

    if (!Container.Lookup(HC_TAG_SHEX, &Chunk, &Size) && !Container.Lookup(HC_TAG_SHDR, &Chunk, &Size))
        return E_FAIL;

    hr = HcScanDeclarations(this, Chunk, Limit);
    if (FAILED(hr))
        return hr;

    if (Container.Lookup(HC_TAG_SFI0, &Chunk, &Size))
    {
        hr = HcReadFeatureFlags(this, Chunk, Size);
        if (FAILED(hr))
            return hr;
    }

    if (Container.Lookup(HC_TAG_RDEF, &Chunk, &Size))
    {
        hr = HcReadResources(this, Chunk, Size, Limit);
        if (FAILED(hr))
            return hr;
    }

    if (Container.Lookup(HC_TAG_STAT, &Chunk, &Size))
    {
        hr = ReadStatistics(Chunk, Size);
        if (FAILED(hr))
            return hr;
    }

    /* Input and output signatures are required, the patch constant one is not */
    if (!HcFindSignature(Container, HcInputSources, ARRAYSIZE(HcInputSources), &Chunk, &ElementSize))
        return E_FAIL;

    hr = HcReadSignature(this, Chunk, ElementSize, Limit, &Inputs, &Desc.InputParameters);
    if (FAILED(hr))
        return hr;

    if (!HcFindSignature(Container, HcOutputSources, ARRAYSIZE(HcOutputSources), &Chunk, &ElementSize))
        return E_FAIL;

    hr = HcReadSignature(this, Chunk, ElementSize, Limit, &Outputs, &Desc.OutputParameters);
    if (FAILED(hr))
        return hr;

    if (!HcFindSignature(Container, HcPatchSources, ARRAYSIZE(HcPatchSources), &Chunk, &ElementSize))
        Chunk = nullptr;

    return HcReadSignature(this, Chunk, ElementSize, Limit, &PatchConstants, &Desc.PatchConstantParameters);
}

STDMETHODIMP
HcShaderReflection::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!HcIsReflectionInterface(Riid) && !IsEqualGUID(Riid, __uuidof(IUnknown)))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D12ShaderReflection*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcShaderReflection::AddRef(VOID)
{
    return ++RefCount;
}

STDMETHODIMP_(ULONG)
HcShaderReflection::Release(VOID)
{
    ULONG Remaining = --RefCount;

    if (Remaining == 0)
        delete this;

    return Remaining;
}

STDMETHODIMP
HcShaderReflection::GetDesc(
    _Out_ D3D12_SHADER_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcShaderReflection::GetConstantBufferByIndex(
    _In_ UINT Index)
{
    if (Index >= Buffers.size())
        return &HcMissingBuffer;

    return Buffers[Index];
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcShaderReflection::GetConstantBufferByName(
    _In_ LPCSTR Name)
{
    if (Name == nullptr)
        return &HcMissingBuffer;

    for (HcReflectionBuffer* Buffer : Buffers)
    {
        if (strcmp(Buffer->Desc.Name, Name) == 0)
            return Buffer;
    }

    return &HcMissingBuffer;
}

/* ID3D11ShaderReflection callers get the binding without the register space fields */
static VOID
HcCopyBinding(
    _In_ BOOL Version11,
    _In_ const D3D12_SHADER_INPUT_BIND_DESC* Binding,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Result)
{
    if (Version11)
        memcpy(Result, Binding, sizeof(D3D11_SHADER_INPUT_BIND_DESC));
    else
        *Result = *Binding;
}

STDMETHODIMP
HcShaderReflection::GetResourceBindingDesc(
    _In_ UINT Index,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Result)
{
    if (Result == nullptr || Index >= Bindings.size())
        return E_INVALIDARG;

    HcCopyBinding(Version11, &Bindings[Index], Result);
    return S_OK;
}

STDMETHODIMP
HcShaderReflection::GetResourceBindingDescByName(
    _In_ LPCSTR Name,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Result)
{
    if (Name == nullptr || Result == nullptr)
        return E_INVALIDARG;

    for (const D3D12_SHADER_INPUT_BIND_DESC& Binding : Bindings)
    {
        if (strcmp(Binding.Name, Name) == 0)
        {
            HcCopyBinding(Version11, &Binding, Result);
            return S_OK;
        }
    }

    return E_INVALIDARG;
}

static HRESULT
HcCopyParameter(
    _In_ const std::vector<D3D12_SIGNATURE_PARAMETER_DESC>& Elements,
    _In_ UINT Index,
    _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Result)
{
    if (Result == nullptr || Index >= Elements.size())
        return E_INVALIDARG;

    /* Before d3dcompiler_47 the description ends before MinPrecision */
    if (HcVersion.Reflect != HcReflectCurrent)
        memcpy(Result, &Elements[Index], offsetof(D3D12_SIGNATURE_PARAMETER_DESC, MinPrecision));
    else
        *Result = Elements[Index];
    return S_OK;
}

STDMETHODIMP
HcShaderReflection::GetInputParameterDesc(
    _In_ UINT Index,
    _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Result)
{
    return HcCopyParameter(Inputs, Index, Result);
}

STDMETHODIMP
HcShaderReflection::GetOutputParameterDesc(
    _In_ UINT Index,
    _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Result)
{
    return HcCopyParameter(Outputs, Index, Result);
}

STDMETHODIMP
HcShaderReflection::GetPatchConstantParameterDesc(
    _In_ UINT Index,
    _Out_ D3D12_SIGNATURE_PARAMETER_DESC* Result)
{
    return HcCopyParameter(PatchConstants, Index, Result);
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcShaderReflection::GetVariableByName(
    _In_ LPCSTR Name)
{
    ID3D12ShaderReflectionVariable* Variable;

    if (Name == nullptr)
        return HcMissingVariableHandle();

    for (HcReflectionBuffer* Buffer : Buffers)
    {
        Variable = Buffer->GetVariableByName(Name);
        if (Variable != HcMissingVariableHandle())
            return Variable;
    }

    return HcMissingVariableHandle();
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetMovInstructionCount(VOID)
{
    return Stat[HcStatMovs];
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetMovcInstructionCount(VOID)
{
    return Stat[HcStatMovcs];
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetConversionInstructionCount(VOID)
{
    return Stat[HcStatConversions];
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetBitwiseInstructionCount(VOID)
{
    return Stat[HcStatBitwise];
}

STDMETHODIMP_(D3D_PRIMITIVE)
HcShaderReflection::GetGSInputPrimitive(VOID)
{
    return (D3D_PRIMITIVE)Stat[HcStatInputPrimitive];
}

STDMETHODIMP_(BOOL)
HcShaderReflection::IsSampleFrequencyShader(VOID)
{
    return (BOOL)Stat[HcStatSampleRate];
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetNumInterfaceSlots(VOID)
{
    return InterfaceSlots;
}

/* Lowest feature level for each shader model id, -1 where no Direct3D 10+ level can run it */
struct HC_MODEL_LEVEL
{
    UINT Model;
    UINT Level;
};

static const HC_MODEL_LEVEL HcModelLevels[] =
{
    { 0x43530000, 0xA000 }, { 0x43530400, 0xA000 }, { 0x43530401, 0xA100 }, { 0x43530500, 0xB000 },
    { 0x43530501, 0xB000 }, { 0x44530000, 0xB000 }, { 0x44530500, 0xB000 }, { 0x44530501, 0xB000 },
    { 0x46580200, MAXUINT }, { 0x46580400, 0xA000 }, { 0x46580401, 0xA100 }, { 0x46580500, 0xB000 },
    { 0x47530000, 0xA000 }, { 0x47530400, 0xA000 }, { 0x47530401, 0xA100 }, { 0x47530500, 0xB000 },
    { 0x47530501, 0xB000 }, { 0x48530000, 0xB000 }, { 0x48530500, 0xB000 }, { 0x48530501, 0xB000 },
    { 0x4C460000, 0xA000 }, { 0x4C460400, 0xA000 }, { 0x4C460401, 0xA100 }, { 0x4C460500, 0xB000 },
    { 0x4C560200, 0x9100 }, { 0x4C500200, 0x9100 }, { 0x4C560201, 0x9300 }, { 0x4C500201, 0x9300 },
    { 0x52530100, MAXUINT }, { 0x52530101, MAXUINT }, { 0x54580000, MAXUINT }, { 0x54580100, MAXUINT },
    { 0xFFFF0000, MAXUINT }, { 0xFFFF0100, MAXUINT }, { 0xFFFF0101, MAXUINT }, { 0xFFFF0102, MAXUINT },
    { 0xFFFF0103, MAXUINT }, { 0xFFFF0104, MAXUINT }, { 0xFFFF0200, MAXUINT }, { 0xFFFF0201, 0x9100 },
    { 0xFFFF0202, MAXUINT }, { 0xFFFF0203, MAXUINT }, { 0xFFFF0204, 0x9300 }, { 0xFFFF0265, 0x9000 },
    { 0xFFFF02FF, MAXUINT }, { 0xFFFF0300, MAXUINT }, { 0xFFFF03FF, MAXUINT }, { 0xFFFF0400, 0xA000 },
    { 0xFFFF0401, 0xA100 }, { 0xFFFF0500, 0xB000 }, { 0xFFFF0501, 0xB000 },
    { 0xFFFE0000, MAXUINT }, { 0xFFFE0100, MAXUINT }, { 0xFFFE0101, MAXUINT }, { 0xFFFE0200, MAXUINT },
    { 0xFFFE0201, 0x9100 }, { 0xFFFE0202, MAXUINT }, { 0xFFFE0203, 0x9300 }, { 0xFFFE0265, 0x9000 },
    { 0xFFFE02FF, MAXUINT }, { 0xFFFE0300, MAXUINT }, { 0xFFFE03FF, MAXUINT }, { 0xFFFE0400, 0xA000 },
    { 0xFFFE0401, 0xA100 }, { 0xFFFE0500, 0xB000 }, { 0xFFFE0501, 0xB000 },
};

STDMETHODIMP
HcShaderReflection::GetMinFeatureLevel(
    _Out_ D3D_FEATURE_LEVEL* Level)
{
    UINT Model = LegacyModel != 0 ? LegacyModel : ModelVersion;
    const HC_MODEL_LEVEL* Entry = nullptr;
    INT Found;

    if (Level == nullptr)
        return E_INVALIDARG;

    /* Before 47 only level 9 code has a model to look up */
    if (HcVersion.Reflect != HcReflectCurrent && LegacyModel == 0)
        return E_INVALIDARG;

    for (const HC_MODEL_LEVEL& Candidate : HcModelLevels)
    {
        if (Candidate.Model == Model)
        {
            Entry = &Candidate;
            break;
        }
    }

    if (Entry == nullptr)
        return E_INVALIDARG;

    Found = (INT)Entry->Level;
    *Level = (D3D_FEATURE_LEVEL)Found;
    if (Found == -1)
        return S_FALSE;

    /* UAVs outside the pixel and compute stages need 11.0, more than 8 UAVs need 11.1 */
    if (HcVersion.Reflect != HcReflectCurrent)
        return S_OK;
    if ((RequiresFlags & D3D_SHADER_REQUIRES_UAVS_AT_EVERY_STAGE) && Found < D3D_FEATURE_LEVEL_11_0)
        Found = D3D_FEATURE_LEVEL_11_0;
    if ((RequiresFlags & D3D_SHADER_REQUIRES_64_UAVS) && Found < D3D_FEATURE_LEVEL_11_1)
        Found = D3D_FEATURE_LEVEL_11_1;

    *Level = (D3D_FEATURE_LEVEL)Found;
    return S_OK;
}

STDMETHODIMP_(UINT)
HcShaderReflection::GetThreadGroupSize(
    _Out_opt_ UINT* SizeX,
    _Out_opt_ UINT* SizeY,
    _Out_opt_ UINT* SizeZ)
{
    if (SizeX != nullptr)
        *SizeX = ThreadGroup[0];
    if (SizeY != nullptr)
        *SizeY = ThreadGroup[1];
    if (SizeZ != nullptr)
        *SizeZ = ThreadGroup[2];

    return ThreadGroup[0] * ThreadGroup[1] * ThreadGroup[2];
}

STDMETHODIMP_(UINT64)
HcShaderReflection::GetRequiresFlags(VOID)
{
    return RequiresFlags;
}

extern "C"
HRESULT
WINAPI
D3DReflect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID pInterface,
    _Out_ void** ppReflector)
{
    HcShaderReflection* Reflection;
    HcContainer Container;
    HRESULT hr;

    hr = Container.Open(pSrcData, SrcDataSize, TRUE);
    if (FAILED(hr))
        return hr;

    Reflection = new (std::nothrow) HcShaderReflection();
    if (Reflection == nullptr)
        return E_OUTOFMEMORY;

    /* Parse failures are bad arguments; unknown interfaces too from d3dcompiler_47 on */
    hr = Reflection->Initialize(Container, pInterface);
    if (SUCCEEDED(hr))
        hr = Reflection->QueryInterface(pInterface, ppReflector);
    else
        hr = E_INVALIDARG;

    Reflection->Release();
    return FAILED(hr) ? hr : S_OK;
}
