/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D10ShaderReflection and ID3D10ShaderReflection1 for d3dcompiler_33 to 39 (D3DReflectCode)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "reflect.hpp"
#include <d3d10_1shader.h>
#include <map>

class HcShaderReflection10;

class HcType10 final : public ID3D10ShaderReflectionType
{
public:
    HcType10(_In_ HcShaderReflection10* Owner, _In_ ID3D12ShaderReflectionType* Inner) : Owner(Owner), Inner(Inner) {}

    STDMETHODIMP GetDesc(_Out_ D3D10_SHADER_TYPE_DESC* Desc) override;
    STDMETHODIMP_(ID3D10ShaderReflectionType*) GetMemberTypeByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D10ShaderReflectionType*) GetMemberTypeByName(_In_ LPCSTR Name) override;
    STDMETHODIMP_(LPCSTR) GetMemberTypeName(_In_ UINT Index) override;

private:
    HcShaderReflection10* Owner;
    ID3D12ShaderReflectionType* Inner;
};

class HcVariable10 final : public ID3D10ShaderReflectionVariable
{
public:
    HcVariable10(_In_ HcShaderReflection10* Owner, _In_ ID3D12ShaderReflectionVariable* Inner) : Owner(Owner), Inner(Inner) {}

    STDMETHODIMP GetDesc(_Out_ D3D10_SHADER_VARIABLE_DESC* Desc) override;
    STDMETHODIMP_(ID3D10ShaderReflectionType*) GetType(VOID) override;

private:
    HcShaderReflection10* Owner;
    ID3D12ShaderReflectionVariable* Inner;
};

class HcBuffer10 final : public ID3D10ShaderReflectionConstantBuffer
{
public:
    HcBuffer10(_In_ HcShaderReflection10* Owner, _In_ ID3D12ShaderReflectionConstantBuffer* Inner) : Owner(Owner), Inner(Inner) {}

    STDMETHODIMP GetDesc(_Out_ D3D10_SHADER_BUFFER_DESC* Desc) override;
    STDMETHODIMP_(ID3D10ShaderReflectionVariable*) GetVariableByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D10ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;

private:
    HcShaderReflection10* Owner;
    ID3D12ShaderReflectionConstantBuffer* Inner;
};

/* One object serves both interfaces: ID3D10ShaderReflection1 begins with the ID3D10ShaderReflection methods */
class HcShaderReflection10 final : public ID3D10ShaderReflection1
{
public:
    HcShaderReflection10(_In_ ID3D12ShaderReflection* Inner, _In_ BOOL Level9) : Inner(Inner), Level9(Level9) {}

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP GetDesc(_Out_ D3D10_SHADER_DESC* Desc) override;
    STDMETHODIMP_(ID3D10ShaderReflectionConstantBuffer*) GetConstantBufferByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D10ShaderReflectionConstantBuffer*) GetConstantBufferByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDesc(_In_ UINT ResourceIndex, _Out_ D3D10_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP GetInputParameterDesc(_In_ UINT ParameterIndex, _Out_ D3D10_SIGNATURE_PARAMETER_DESC* Desc) override;
    STDMETHODIMP GetOutputParameterDesc(_In_ UINT ParameterIndex, _Out_ D3D10_SIGNATURE_PARAMETER_DESC* Desc) override;
    STDMETHODIMP_(ID3D10ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDescByName(_In_ LPCSTR Name, _Out_ D3D10_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP GetMovInstructionCount(_Out_ UINT* Count) override;
    STDMETHODIMP GetMovcInstructionCount(_Out_ UINT* Count) override;
    STDMETHODIMP GetConversionInstructionCount(_Out_ UINT* Count) override;
    STDMETHODIMP GetBitwiseInstructionCount(_Out_ UINT* Count) override;
    STDMETHODIMP GetGSInputPrimitive(_Out_ D3D10_PRIMITIVE* Primitive) override;
    STDMETHODIMP IsLevel9Shader(_Out_ BOOL* Level9Shader) override;
    STDMETHODIMP IsSampleFrequencyShader(_Out_ BOOL* SampleFrequency) override;

    ID3D10ShaderReflectionType* WrapType(_In_ ID3D12ShaderReflectionType* Type);
    ID3D10ShaderReflectionVariable* WrapVariable(_In_ ID3D12ShaderReflectionVariable* Variable);
    ID3D10ShaderReflectionConstantBuffer* WrapBuffer(_In_ ID3D12ShaderReflectionConstantBuffer* Buffer);

private:
    ~HcShaderReflection10(VOID)
    {
        Inner->Release();
    }

    HRESULT Count(_In_ UINT Value, _Out_ UINT* Result);

    LONG RefCount = 1;
    ID3D12ShaderReflection* Inner;
    BOOL Level9;
    std::map<void*, std::unique_ptr<HcType10>> Types;
    std::map<void*, std::unique_ptr<HcVariable10>> Variables;
    std::map<void*, std::unique_ptr<HcBuffer10>> Buffers;
};

/* The D3D10 descriptions are the leading part of the newer ones */
STDMETHODIMP
HcType10::GetDesc(
    _Out_ D3D10_SHADER_TYPE_DESC* Desc)
{
    D3D12_SHADER_TYPE_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_FAIL;

    hr = Inner->GetDesc(&Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

STDMETHODIMP_(ID3D10ShaderReflectionType*)
HcType10::GetMemberTypeByIndex(
    _In_ UINT Index)
{
    return Owner->WrapType(Inner->GetMemberTypeByIndex(Index));
}

STDMETHODIMP_(ID3D10ShaderReflectionType*)
HcType10::GetMemberTypeByName(
    _In_ LPCSTR Name)
{
    return Owner->WrapType(Inner->GetMemberTypeByName(Name));
}

STDMETHODIMP_(LPCSTR)
HcType10::GetMemberTypeName(
    _In_ UINT Index)
{
    return Inner->GetMemberTypeName(Index);
}

STDMETHODIMP
HcVariable10::GetDesc(
    _Out_ D3D10_SHADER_VARIABLE_DESC* Desc)
{
    D3D12_SHADER_VARIABLE_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_FAIL;

    hr = Inner->GetDesc(&Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

STDMETHODIMP_(ID3D10ShaderReflectionType*)
HcVariable10::GetType(VOID)
{
    return Owner->WrapType(Inner->GetType());
}

STDMETHODIMP
HcBuffer10::GetDesc(
    _Out_ D3D10_SHADER_BUFFER_DESC* Desc)
{
    D3D12_SHADER_BUFFER_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_FAIL;

    hr = Inner->GetDesc(&Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

STDMETHODIMP_(ID3D10ShaderReflectionVariable*)
HcBuffer10::GetVariableByIndex(
    _In_ UINT Index)
{
    return Owner->WrapVariable(Inner->GetVariableByIndex(Index));
}

STDMETHODIMP_(ID3D10ShaderReflectionVariable*)
HcBuffer10::GetVariableByName(
    _In_ LPCSTR Name)
{
    return Owner->WrapVariable(Inner->GetVariableByName(Name));
}

/* Wrappers are made once per object so callers can compare the pointers they get */
ID3D10ShaderReflectionType*
HcShaderReflection10::WrapType(
    _In_ ID3D12ShaderReflectionType* Type)
{
    std::unique_ptr<HcType10>& Slot = Types[Type];

    if (!Slot)
        Slot.reset(new (std::nothrow) HcType10(this, Type));
    return Slot.get();
}

ID3D10ShaderReflectionVariable*
HcShaderReflection10::WrapVariable(
    _In_ ID3D12ShaderReflectionVariable* Variable)
{
    std::unique_ptr<HcVariable10>& Slot = Variables[Variable];

    if (!Slot)
        Slot.reset(new (std::nothrow) HcVariable10(this, Variable));
    return Slot.get();
}

ID3D10ShaderReflectionConstantBuffer*
HcShaderReflection10::WrapBuffer(
    _In_ ID3D12ShaderReflectionConstantBuffer* Buffer)
{
    std::unique_ptr<HcBuffer10>& Slot = Buffers[Buffer];

    if (!Slot)
        Slot.reset(new (std::nothrow) HcBuffer10(this, Buffer));
    return Slot.get();
}

STDMETHODIMP
HcShaderReflection10::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D10ShaderReflection) && !IsEqualGUID(Riid, IID_ID3D10ShaderReflection1) &&
        !IsEqualGUID(Riid, __uuidof(IUnknown)))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D10ShaderReflection1*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcShaderReflection10::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcShaderReflection10::Release(VOID)
{
    ULONG Remaining = (ULONG)InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;
    return Remaining;
}

STDMETHODIMP
HcShaderReflection10::GetDesc(
    _Out_ D3D10_SHADER_DESC* Desc)
{
    D3D12_SHADER_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_FAIL;

    hr = Inner->GetDesc(&Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

STDMETHODIMP_(ID3D10ShaderReflectionConstantBuffer*)
HcShaderReflection10::GetConstantBufferByIndex(
    _In_ UINT Index)
{
    return WrapBuffer(Inner->GetConstantBufferByIndex(Index));
}

STDMETHODIMP_(ID3D10ShaderReflectionConstantBuffer*)
HcShaderReflection10::GetConstantBufferByName(
    _In_ LPCSTR Name)
{
    return WrapBuffer(Inner->GetConstantBufferByName(Name));
}

STDMETHODIMP
HcShaderReflection10::GetResourceBindingDesc(
    _In_ UINT ResourceIndex,
    _Out_ D3D10_SHADER_INPUT_BIND_DESC* Desc)
{
    D3D12_SHADER_INPUT_BIND_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_INVALIDARG;

    hr = Inner->GetResourceBindingDesc(ResourceIndex, &Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

static HRESULT
HcCopySignature10(
    _In_ HRESULT Result,
    _In_ const D3D12_SIGNATURE_PARAMETER_DESC& Full,
    _Out_ D3D10_SIGNATURE_PARAMETER_DESC* Desc)
{
    if (SUCCEEDED(Result))
    {
        memcpy(Desc, &Full, offsetof(D3D12_SIGNATURE_PARAMETER_DESC, Stream));

        /* d3dcompiler_33 and 34 know no output names past the system values, SV_Target reads as undefined */
        if (HcVersion.Number <= 34 && Desc->SystemValueType >= D3D10_NAME_TARGET)
            Desc->SystemValueType = D3D10_NAME_UNDEFINED;
    }
    return Result;
}

STDMETHODIMP
HcShaderReflection10::GetInputParameterDesc(
    _In_ UINT ParameterIndex,
    _Out_ D3D10_SIGNATURE_PARAMETER_DESC* Desc)
{
    D3D12_SIGNATURE_PARAMETER_DESC Full;

    if (Desc == nullptr)
        return E_INVALIDARG;
    return HcCopySignature10(Inner->GetInputParameterDesc(ParameterIndex, &Full), Full, Desc);
}

STDMETHODIMP
HcShaderReflection10::GetOutputParameterDesc(
    _In_ UINT ParameterIndex,
    _Out_ D3D10_SIGNATURE_PARAMETER_DESC* Desc)
{
    D3D12_SIGNATURE_PARAMETER_DESC Full;

    if (Desc == nullptr)
        return E_INVALIDARG;
    return HcCopySignature10(Inner->GetOutputParameterDesc(ParameterIndex, &Full), Full, Desc);
}

STDMETHODIMP_(ID3D10ShaderReflectionVariable*)
HcShaderReflection10::GetVariableByName(
    _In_ LPCSTR Name)
{
    return WrapVariable(Inner->GetVariableByName(Name));
}

STDMETHODIMP
HcShaderReflection10::GetResourceBindingDescByName(
    _In_ LPCSTR Name,
    _Out_ D3D10_SHADER_INPUT_BIND_DESC* Desc)
{
    D3D12_SHADER_INPUT_BIND_DESC Full;
    HRESULT hr;

    if (Desc == nullptr)
        return E_INVALIDARG;

    hr = Inner->GetResourceBindingDescByName(Name, &Full);
    if (SUCCEEDED(hr))
        memcpy(Desc, &Full, sizeof(*Desc));
    return hr;
}

HRESULT
HcShaderReflection10::Count(
    _In_ UINT Value,
    _Out_ UINT* Result)
{
    if (Result == nullptr)
        return E_INVALIDARG;

    *Result = Value;
    return S_OK;
}

STDMETHODIMP
HcShaderReflection10::GetMovInstructionCount(
    _Out_ UINT* Count)
{
    return this->Count(Inner->GetMovInstructionCount(), Count);
}

STDMETHODIMP
HcShaderReflection10::GetMovcInstructionCount(
    _Out_ UINT* Count)
{
    return this->Count(Inner->GetMovcInstructionCount(), Count);
}

STDMETHODIMP
HcShaderReflection10::GetConversionInstructionCount(
    _Out_ UINT* Count)
{
    return this->Count(Inner->GetConversionInstructionCount(), Count);
}

STDMETHODIMP
HcShaderReflection10::GetBitwiseInstructionCount(
    _Out_ UINT* Count)
{
    return this->Count(Inner->GetBitwiseInstructionCount(), Count);
}

STDMETHODIMP
HcShaderReflection10::GetGSInputPrimitive(
    _Out_ D3D10_PRIMITIVE* Primitive)
{
    if (Primitive == nullptr)
        return E_INVALIDARG;

    *Primitive = static_cast<D3D10_PRIMITIVE>(Inner->GetGSInputPrimitive());
    return S_OK;
}

/* d3dcompiler_33 and 34 have no such method in this slot: it fails */
STDMETHODIMP
HcShaderReflection10::IsLevel9Shader(
    _Out_ BOOL* Level9Shader)
{
    if (HcVersion.Number <= 34)
        return E_FAIL;
    if (Level9Shader == nullptr)
        return E_INVALIDARG;

    *Level9Shader = Level9;
    return S_OK;
}

STDMETHODIMP
HcShaderReflection10::IsSampleFrequencyShader(
    _Out_ BOOL* SampleFrequency)
{
    if (HcVersion.Number <= 34)
        return E_FAIL;
    if (SampleFrequency == nullptr)
        return E_INVALIDARG;

    *SampleFrequency = Inner->IsSampleFrequencyShader();
    return S_OK;
}

extern "C"
HRESULT
WINAPI
D3DReflectCode(
    _In_ REFIID Interface,
    _In_reads_bytes_(BytecodeLength) LPCVOID pShaderBytecode,
    _In_ SIZE_T BytecodeLength,
    _Out_ void** ppReflector)
{
    ID3D12ShaderReflection* Inner = nullptr;
    HcShaderReflection10* Reflection;
    HcContainer Container;
    const BYTE* Chunk;
    UINT Size;
    BOOL Level9;
    HRESULT hr;

    if (ppReflector == nullptr || pShaderBytecode == nullptr)
        return E_INVALIDARG;
    *ppReflector = nullptr;

    hr = Container.Open(pShaderBytecode, BytecodeLength, TRUE);
    if (FAILED(hr))
        return E_INVALIDARG;
    Level9 = Container.Lookup(HC_TAG_AON9, &Chunk, &Size);

    hr = D3DReflect(pShaderBytecode, BytecodeLength, IID_ID3D12ShaderReflection, reinterpret_cast<void**>(&Inner));
    if (FAILED(hr))
        return E_INVALIDARG;

    Reflection = new (std::nothrow) HcShaderReflection10(Inner, Level9);
    if (Reflection == nullptr)
    {
        Inner->Release();
        return E_OUTOFMEMORY;
    }

    hr = Reflection->QueryInterface(Interface, ppReflector);
    Reflection->Release();
    return hr;
}
