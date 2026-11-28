/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D11Module and ID3D11ModuleInstance objects and D3DLoadModule
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "module.hpp"

/* {6B0F4D2A-93C5-4E1B-A87D-25F1C3E90B64} */
const GUID HC_IID_BOUND_MODULE = { 0x6b0f4d2a, 0x93c5, 0x4e1b, { 0xa8, 0x7d, 0x25, 0xf1, 0xc3, 0xe9, 0x0b, 0x64 } };

/* Largest module D3DLoadModule takes */
#define HC_MODULE_MAX_SIZE 0x7FFFFFFEu

/* Destination register counts the Bind calls accept */
#define HC_BIND_BUFFER_LIMIT 15
#define HC_BIND_RESOURCE_LIMIT 128
#define HC_BIND_SAMPLER_LIMIT 16
#define HC_BIND_UAV_LIMIT 64

/* Binding kinds, as bit masks over D3D_SHADER_INPUT_TYPE */
#define HC_SIT_MASK(Type) (1u << (Type))
#define HC_BUFFER_TYPES HC_SIT_MASK(D3D_SIT_CBUFFER)
#define HC_RESOURCE_TYPES (HC_SIT_MASK(D3D_SIT_TBUFFER) | HC_SIT_MASK(D3D_SIT_TEXTURE) | HC_SIT_MASK(D3D_SIT_STRUCTURED) | \
                           HC_SIT_MASK(D3D_SIT_BYTEADDRESS))
#define HC_SAMPLER_TYPES HC_SIT_MASK(D3D_SIT_SAMPLER)
#define HC_UAV_TYPES (HC_SIT_MASK(D3D_SIT_UAV_RWTYPED) | HC_SIT_MASK(D3D_SIT_UAV_RWSTRUCTURED) | \
                      HC_SIT_MASK(D3D_SIT_UAV_RWBYTEADDRESS) | HC_SIT_MASK(D3D_SIT_UAV_APPEND_STRUCTURED) | \
                      HC_SIT_MASK(D3D_SIT_UAV_CONSUME_STRUCTURED) | HC_SIT_MASK(D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER))

static BOOL
HcTypeIn(
    _In_ D3D_SHADER_INPUT_TYPE Type,
    _In_ UINT Mask)
{
    return (UINT)Type < 32 && (Mask & HC_SIT_MASK(Type)) != 0;
}

/* A run of Count registers from First fits below Limit; the sum wraps like a 32 bit register would */
static BOOL
HcRangeFits(
    _In_ UINT First,
    _In_ UINT Count,
    _In_ UINT Limit)
{
    return Count != 0 && First < Limit && (UINT)(First + Count) <= Limit;
}

/* Flags every register of the binding as referenced, FALSE when it does not fit the table */
static BOOL
HcMarkPending(
    _Inout_ std::vector<HC_VIEW_BINDING>* Table,
    _In_ const D3D12_SHADER_INPUT_BIND_DESC* Binding)
{
    if (!HcRangeFits(Binding->BindPoint, Binding->BindCount, (UINT)Table->size()))
        return FALSE;

    for (UINT Slot = 0; Slot < Binding->BindCount; Slot++)
        (*Table)[Binding->BindPoint + Slot].Slot = HC_BIND_PENDING;

    return TRUE;
}

HcLoadedModule::~HcLoadedModule(VOID)
{
    if (Library != nullptr)
        Library->Release();
    if (Shader != nullptr)
        Shader->Release();
}

HRESULT
HcLoadedModule::Initialize(
    _In_reads_bytes_(Size) const void* Data,
    _In_ SIZE_T Size)
{
    const BYTE* Code;
    UINT CodeSize;
    UINT Version;
    HRESULT hr;

    Bytecode.assign(static_cast<const BYTE*>(Data), static_cast<const BYTE*>(Data) + Size);
    if (!HcCheckContainerLayout(Bytecode.data(), Bytecode.size()))
        return E_FAIL;

    hr = Container.Open(Bytecode.data(), Bytecode.size(), TRUE);
    if (FAILED(hr))
        return E_FAIL;

    /* Compute shaders from cs_5_0 on can be linked as they are, everything else has to be a library */
    if (Container.Lookup(HC_TAG_SHEX, &Code, &CodeSize))
    {
        if (CodeSize < sizeof(UINT))
            return E_FAIL;

        Version = HcReadUint(Code);
        if ((Version >> 16) == D3D11_SHVER_COMPUTE_SHADER && ((Version >> 4) & 0xF) >= 5)
            IsShader = TRUE;
    }

    if (IsShader)
    {
        if (Container.Find(HC_TAG_RDEF) == MAXUINT)
            return S_OK;

        Shader = new (std::nothrow) HcShaderReflection();
        if (Shader == nullptr)
            return E_OUTOFMEMORY;

        /* A shader whose reflection cannot be read still loads, it just has nothing to bind by name */
        if (FAILED(Shader->Initialize(Container, IID_ID3D12ShaderReflection)))
        {
            Shader->Release();
            Shader = nullptr;
        }

        return S_OK;
    }

    Library = new (std::nothrow) HcLibrary();
    if (Library == nullptr)
        return E_OUTOFMEMORY;

    if (FAILED(Library->Initialize(Container, IID_ID3D12LibraryReflection)))
    {
        Library->Release();
        Library = nullptr;
        return E_INVALIDARG;
    }

    return S_OK;
}

STDMETHODIMP
HcLoadedModule::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D11Module))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D11Module*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcLoadedModule::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcLoadedModule::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

STDMETHODIMP
HcLoadedModule::CreateInstance(
    _In_opt_ LPCSTR Namespace,
    _COM_Outptr_ ID3D11ModuleInstance** Instance)
{
    HcBoundModule* Created;
    HRESULT hr;

    if (Instance == nullptr)
        return E_INVALIDARG;

    *Instance = nullptr;
    Created = new (std::nothrow) HcBoundModule(IsShader ? HcInstanceShader : HcInstanceLibrary);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(this, Namespace != nullptr ? Namespace : "");
    if (SUCCEEDED(hr))
    {
        *Instance = Created;
        return hr;
    }

    Created->Release();
    return hr;
}

HcBoundModule::HcBoundModule(
    _In_ HC_INSTANCE_KIND InstanceKind)
    : Kind(InstanceKind)
{
    InitializeCriticalSection(&Lock);
}

HcBoundModule::~HcBoundModule(VOID)
{
    if (Module != nullptr)
        Module->Release();
    if (Graph != nullptr)
        Graph->Release();

    DeleteCriticalSection(&Lock);
}

HRESULT
HcBoundModule::InitializeLibrary(VOID)
{
    D3D12_SHADER_INPUT_BIND_DESC Binding;
    std::vector<HC_VIEW_BINDING>* Table;
    HRESULT hr;

    if (Module->IsShader)
        return E_FAIL;

    ConstantBuffers.assign(HC_LIBRARY_BUFFER_SLOTS, { HC_BIND_UNUSED, HC_BIND_UNUSED });
    Resources.assign(HC_LIBRARY_RESOURCE_SLOTS, { HC_BIND_UNUSED, FALSE });
    Samplers.assign(HC_LIBRARY_SAMPLER_SLOTS, { HC_BIND_UNUSED, FALSE });
    Uavs.assign(HC_LIBRARY_UAV_SLOTS, { HC_BIND_UNUSED, FALSE });

    /* Every register any function of the library uses has to be bound before linking */
    for (const std::unique_ptr<HcLibraryFunction>& Function : Module->Library->Functions)
    {
        for (UINT Index = 0; Index < Function->Desc.BoundResources; Index++)
        {
            hr = Function->GetResourceBindingDesc(Index, &Binding);
            if (FAILED(hr))
                return hr;
            if (Binding.BindCount == 0)
                return E_FAIL;

            if (HcTypeIn(Binding.Type, HC_BUFFER_TYPES))
            {
                if (!HcRangeFits(Binding.BindPoint, Binding.BindCount, (UINT)ConstantBuffers.size()))
                    return E_FAIL;

                for (UINT Slot = 0; Slot < Binding.BindCount; Slot++)
                    ConstantBuffers[Binding.BindPoint + Slot].Slot = HC_BIND_PENDING;

                continue;
            }

            if (HcTypeIn(Binding.Type, HC_RESOURCE_TYPES))
                Table = &Resources;
            else if (HcTypeIn(Binding.Type, HC_SAMPLER_TYPES))
                Table = &Samplers;
            else if (HcTypeIn(Binding.Type, HC_UAV_TYPES))
                Table = &Uavs;
            else
                continue;

            if (!HcMarkPending(Table, &Binding))
                return E_FAIL;
        }
    }

    return S_OK;
}

HRESULT
HcBoundModule::InitializeShader(VOID)
{
    D3D12_SHADER_INPUT_BIND_DESC Binding;
    D3D12_SHADER_DESC Desc;
    std::vector<HC_VIEW_BINDING>* Table;
    HRESULT hr;

    if (!Module->IsShader)
        return E_FAIL;

    /* Shaders only rebind views; with no reflection every register counts as bindable */
    Resources.assign(HC_SHADER_RESOURCE_SLOTS, { HC_BIND_UNUSED, FALSE });
    Uavs.assign(HC_SHADER_UAV_SLOTS, { HC_BIND_UNUSED, FALSE });
    if (Module->Shader == nullptr)
        return S_OK;

    hr = Module->Shader->GetDesc(&Desc);
    if (FAILED(hr))
        return hr;

    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        hr = Module->Shader->GetResourceBindingDesc(Index, &Binding);
        if (FAILED(hr))
            return hr;
        if (Binding.BindCount == 0)
            return E_FAIL;

        if (HcTypeIn(Binding.Type, HC_RESOURCE_TYPES))
            Table = &Resources;
        else if (HcTypeIn(Binding.Type, HC_UAV_TYPES))
            Table = &Uavs;
        else
            continue;

        if (!HcMarkPending(Table, &Binding))
            return E_FAIL;
    }

    return S_OK;
}

HRESULT
HcBoundModule::Initialize(
    _In_ HcLoadedModule* Owner,
    _In_z_ LPCSTR Name)
{
    HRESULT hr;

    Module = Owner;
    Module->AddRef();
    if (Kind == HcInstanceLibrary)
    {
        Namespace = Name;
        hr = InitializeLibrary();
    }
    else
    {
        hr = InitializeShader();
    }

    if (FAILED(hr))
    {
        Module->Release();
        Module = nullptr;
    }

    return hr;
}

HcBoundModule*
HcBoundModule::FromInterface(
    _In_opt_ ID3D11ModuleInstance* Instance)
{
    void* Found = nullptr;

    if (Instance == nullptr || FAILED(Instance->QueryInterface(HC_IID_BOUND_MODULE, &Found)))
        return nullptr;

    return static_cast<HcBoundModule*>(Found);
}

STDMETHODIMP
HcBoundModule::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D11ModuleInstance) && !IsEqualGUID(Riid, HC_IID_BOUND_MODULE))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = this;
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcBoundModule::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcBoundModule::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

STDMETHODIMP
HcBoundModule::BindConstantBuffer(
    _In_ UINT SrcSlot,
    _In_ UINT DstSlot,
    _In_ UINT DstOffset)
{
    HC_BUFFER_BINDING* Entry;
    HRESULT hr;

    if (Kind != HcInstanceLibrary)
        return E_FAIL;

    EnterCriticalSection(&Lock);
    if (SrcSlot >= ConstantBuffers.size() || DstSlot >= HC_BIND_BUFFER_LIMIT || (DstOffset & 15) != 0)
    {
        hr = E_INVALIDARG;
    }
    else
    {
        /* Binding a buffer the module never reads is allowed but reported, binding one twice is not */
        Entry = &ConstantBuffers[SrcSlot];
        if (Entry->Slot == HC_BIND_PENDING)
        {
            Entry->Slot = DstSlot;
            Entry->Offset = DstOffset / 16;
            hr = S_OK;
        }
        else
        {
            hr = Entry->Slot == HC_BIND_UNUSED ? S_FALSE : E_INVALIDARG;
        }
    }

    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
HcBoundModule::BindViews(
    _Inout_ std::vector<HC_VIEW_BINDING>* Table,
    _In_ UINT SrcSlot,
    _In_ UINT DstSlot,
    _In_ UINT Count,
    _In_ UINT DstLimit,
    _In_ BOOL AsUav,
    _In_ BOOL AllowUnused)
{
    HC_VIEW_BINDING* Entry;
    HRESULT hr = S_OK;
    UINT End;

    EnterCriticalSection(&Lock);
    if (!HcRangeFits(SrcSlot, Count, (UINT)Table->size()) || !HcRangeFits(DstSlot, Count, DstLimit))
    {
        hr = E_INVALIDARG;
        goto Exit;
    }

    /* Registers bound earlier in the run stay bound when a later one is refused */
    End = SrcSlot + Count;
    for (UINT Slot = SrcSlot; Slot < End; Slot++)
    {
        Entry = &(*Table)[Slot];
        if (Entry->Slot == HC_BIND_PENDING || (AllowUnused && Entry->Slot == HC_BIND_UNUSED))
        {
            Entry->Slot = DstSlot + (Slot - SrcSlot);
            Entry->AsUav = AsUav;
        }
        else if (Entry->Slot != HC_BIND_UNUSED)
        {
            hr = E_INVALIDARG;
            goto Exit;
        }
        else
        {
            hr = S_FALSE;
        }
    }

Exit:
    LeaveCriticalSection(&Lock);
    return hr;
}

STDMETHODIMP
HcBoundModule::BindResource(
    _In_ UINT SrcSlot,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    if (Kind == HcInstanceGraph)
        return E_FAIL;

    /* A shader without reflection data cannot tell used registers apart, so all of them bind */
    return BindViews(&Resources, SrcSlot, DstSlot, Count, HC_BIND_RESOURCE_LIMIT, FALSE,
                     Module->IsShader && Module->Shader == nullptr);
}

STDMETHODIMP
HcBoundModule::BindSampler(
    _In_ UINT SrcSlot,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    if (Kind != HcInstanceLibrary)
        return E_FAIL;

    return BindViews(&Samplers, SrcSlot, DstSlot, Count, HC_BIND_SAMPLER_LIMIT, FALSE, FALSE);
}

STDMETHODIMP
HcBoundModule::BindUnorderedAccessView(
    _In_ UINT SrcSlot,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    if (Kind == HcInstanceGraph)
        return E_FAIL;

    return BindViews(&Uavs, SrcSlot, DstSlot, Count, HC_BIND_UAV_LIMIT, FALSE,
                     Module->IsShader && Module->Shader == nullptr);
}

STDMETHODIMP
HcBoundModule::BindResourceAsUnorderedAccessView(
    _In_ UINT SrcSrvSlot,
    _In_ UINT DstUavSlot,
    _In_ UINT Count)
{
    if (Kind == HcInstanceGraph)
        return E_FAIL;

    return BindViews(&Resources, SrcSrvSlot, DstUavSlot, Count, HC_BIND_UAV_LIMIT, TRUE,
                     Module->IsShader && Module->Shader == nullptr);
}

/* S_OK with the register of the first binding of a matching kind, S_FALSE when no function has one */
HRESULT
HcBoundModule::FindLibraryBinding(
    _In_opt_ LPCSTR Name,
    _In_ UINT TypeMask,
    _Out_ UINT* BindPoint)
{
    D3D12_SHADER_INPUT_BIND_DESC Binding;
    HRESULT hr;

    if (Name == nullptr)
        return E_INVALIDARG;

    for (const std::unique_ptr<HcLibraryFunction>& Function : Module->Library->Functions)
    {
        for (UINT Index = 0; Index < Function->Desc.BoundResources; Index++)
        {
            hr = Function->GetResourceBindingDesc(Index, &Binding);
            if (FAILED(hr))
                return hr;

            if (HcTypeIn(Binding.Type, TypeMask) && strcmp(Binding.Name, Name) == 0)
            {
                *BindPoint = Binding.BindPoint;
                return S_OK;
            }
        }
    }

    return S_FALSE;
}

/* Shaders look the name up in their reflection regardless of the binding kind */
HRESULT
HcBoundModule::FindShaderBinding(
    _In_opt_ LPCSTR Name,
    _Out_ UINT* BindPoint)
{
    D3D12_SHADER_INPUT_BIND_DESC Binding;

    if (Name == nullptr || Module->Shader == nullptr)
        return E_INVALIDARG;
    if (FAILED(Module->Shader->GetResourceBindingDescByName(Name, &Binding)))
        return S_FALSE;

    *BindPoint = Binding.BindPoint;
    return S_OK;
}

STDMETHODIMP
HcBoundModule::BindConstantBufferByName(
    _In_ LPCSTR Name,
    _In_ UINT DstSlot,
    _In_ UINT DstOffset)
{
    UINT BindPoint;
    HRESULT hr;

    if (Kind != HcInstanceLibrary)
        return E_FAIL;

    hr = FindLibraryBinding(Name, HC_BUFFER_TYPES, &BindPoint);
    if (hr != S_OK)
        return hr;

    return BindConstantBuffer(BindPoint, DstSlot, DstOffset);
}

STDMETHODIMP
HcBoundModule::BindResourceByName(
    _In_ LPCSTR Name,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    UINT BindPoint;
    HRESULT hr;

    if (Kind == HcInstanceGraph)
        return E_FAIL;

    if (Kind == HcInstanceShader)
        hr = FindShaderBinding(Name, &BindPoint);
    else
        hr = FindLibraryBinding(Name, HC_RESOURCE_TYPES, &BindPoint);
    if (hr != S_OK)
        return hr;

    return BindResource(BindPoint, DstSlot, Count);
}

STDMETHODIMP
HcBoundModule::BindSamplerByName(
    _In_ LPCSTR Name,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    UINT BindPoint;
    HRESULT hr;

    if (Kind != HcInstanceLibrary)
        return E_FAIL;

    hr = FindLibraryBinding(Name, HC_SAMPLER_TYPES, &BindPoint);
    if (hr != S_OK)
        return hr;

    return BindSampler(BindPoint, DstSlot, Count);
}

STDMETHODIMP
HcBoundModule::BindUnorderedAccessViewByName(
    _In_ LPCSTR Name,
    _In_ UINT DstSlot,
    _In_ UINT Count)
{
    UINT BindPoint;
    HRESULT hr;

    if (Kind == HcInstanceGraph)
        return E_FAIL;

    if (Kind == HcInstanceShader)
        hr = FindShaderBinding(Name, &BindPoint);
    else
        hr = FindLibraryBinding(Name, HC_UAV_TYPES, &BindPoint);
    if (hr != S_OK)
        return hr;

    return BindUnorderedAccessView(BindPoint, DstSlot, Count);
}

STDMETHODIMP
HcBoundModule::BindResourceAsUnorderedAccessViewByName(
    _In_ LPCSTR SrvName,
    _In_ UINT DstUavSlot,
    _In_ UINT Count)
{
    UINT BindPoint;
    HRESULT hr;

    if (Kind == HcInstanceGraph)
        return E_FAIL;

    if (Kind == HcInstanceShader)
        hr = FindShaderBinding(SrvName, &BindPoint);
    else
        hr = FindLibraryBinding(SrvName, HC_RESOURCE_TYPES, &BindPoint);
    if (hr != S_OK)
        return hr;

    return BindResourceAsUnorderedAccessView(BindPoint, DstUavSlot, Count);
}

extern "C"
HRESULT
WINAPI
D3DLoadModule(
    _In_ LPCVOID pSrcData,
    _In_ SIZE_T cbSrcDataSize,
    _Out_ ID3D11Module** ppModule)
{
    HcLoadedModule* Module;
    HRESULT hr;

    if (ppModule == nullptr || pSrcData == nullptr || cbSrcDataSize == 0 || cbSrcDataSize > HC_MODULE_MAX_SIZE)
        return E_INVALIDARG;

    *ppModule = nullptr;
    Module = new (std::nothrow) HcLoadedModule();
    if (Module == nullptr)
        return E_OUTOFMEMORY;

    hr = Module->Initialize(pSrcData, cbSrcDataSize);
    if (SUCCEEDED(hr))
    {
        *ppModule = Module;
        return hr;
    }

    Module->Release();
    return hr;
}
