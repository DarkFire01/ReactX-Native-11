/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Library reflection, shader modules, module instances and function linking graphs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/*
 * Object model shared by D3DReflectLibrary, D3DLoadModule, D3DCreateFunctionLinkingGraph and the linker.
 *
 * HcLibrary          one per lib_* container, owns an HcLibraryFunction per LIBF chunk.
 * HcLibraryFunction  a library function: its own DXBC container (Container) holding SHEX or SHDR,
 *                    RDEF, LFS0, SFI0, STAT and optional Aon9 chunks, plus the parsed reflection.
 * HcLoadedModule     a private copy of the loaded bytecode with either a library (IsShader FALSE)
 *                    or, for a cs_5_0 or later shader, an optional shader reflection.
 * HcBoundModule      what ID3D11ModuleInstance hands out: a namespace and binding tables over a
 *                    module, or a function linking graph when Kind is HcInstanceGraph.
 *                    HcBoundModule::FromInterface gets one back from an ID3D11ModuleInstance.
 * HcCallGraph        the nodes (input signature first, output signature last once set) and the
 *                    pass value edges in the order they were first created.
 */

#pragma once

#include "reflect.hpp"

/* A library function as listed by the LIBH chunk */
struct HC_LIBRARY_FUNCTION
{
    const char* Name;
    const BYTE* Blob;
    UINT Size;
};

/* Pairs the LIBH function table with the LIBF chunks, in order */
HRESULT
HcReadLibrary(
    _In_ const HcContainer& Library,
    _Out_ const char** Creator,
    _Out_ UINT* Flags,
    _Out_ std::vector<HC_LIBRARY_FUNCTION>* Functions);

class HcLibrary;
class HcLoadedModule;
class HcCallGraph;
class HcGraphNode;

class HcParameterInfo final : public ID3D12FunctionParameterReflection
{
public:
    HcParameterInfo(VOID);

    STDMETHODIMP GetDesc(_Out_ D3D12_PARAMETER_DESC* Desc) override;

    D3D12_PARAMETER_DESC Desc;
};

class HcLibraryFunction final : public ID3D12FunctionReflection
{
public:
    HcLibraryFunction(VOID);
    ~HcLibraryFunction(VOID);

    HRESULT Initialize(_In_ HcLibrary* Owner, _In_ const HC_LIBRARY_FUNCTION* Function, _In_ const BYTE* Limit);

    STDMETHODIMP GetDesc(_Out_ D3D12_FUNCTION_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDesc(_In_ UINT Index, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDescByName(_In_ LPCSTR Name, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP_(ID3D12FunctionParameterReflection*) GetFunctionParameter(_In_ INT Index) override;

    HcLibrary* Library = nullptr;

    /* The LIBF payload, itself a DXBC container; points into the bytes the library was read from */
    const BYTE* Blob = nullptr;
    UINT BlobSize = 0;
    HcContainer Container;

    D3D12_FUNCTION_DESC Desc;
    UINT ModelVersion = 0;
    UINT LegacyModel = 0;

    /* Element 0 is the return value, the rest follow the declaration order */
    std::vector<HcParameterInfo> Parameters;

    /* Constant buffers, bindings and every string the reflection hands out */
    HcShaderReflection* Resources = nullptr;

private:
    HRESULT ReadLegacyCode(VOID);
    HRESULT ReadCode(_In_ const BYTE* Limit);
    HRESULT ReadFeatures(VOID);
    HRESULT ReadStatistics(VOID);
    HRESULT ReadParameters(_In_ const BYTE* Limit);
};

class HcLibrary final : public ID3D12LibraryReflection
{
public:
    HcLibrary(VOID);

    HRESULT Initialize(_In_ const HcContainer& Library, _In_ REFIID Riid);
    HcLibraryFunction* FindFunction(_In_z_ LPCSTR Name) const;

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP GetDesc(_Out_ D3D12_LIBRARY_DESC* Desc) override;
    STDMETHODIMP_(ID3D12FunctionReflection*) GetFunctionByIndex(_In_ INT Index) override;

    /* TRUE when created for ID3D11LibraryReflection, whose bindings lack the register space */
    BOOL Version11 = FALSE;
    D3D12_LIBRARY_DESC Desc;
    std::string Creator;
    std::vector<std::unique_ptr<HcLibraryFunction>> Functions;

private:
    ~HcLibrary(VOID) = default;

    LONG RefCount = 1;
};

class HcLoadedModule final : public ID3D11Module
{
public:
    HRESULT Initialize(_In_reads_bytes_(Size) const void* Data, _In_ SIZE_T Size);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP CreateInstance(_In_opt_ LPCSTR Namespace, _COM_Outptr_ ID3D11ModuleInstance** Instance) override;

    std::vector<BYTE> Bytecode;
    HcContainer Container;

    /* A cs_5_0 or later shader rather than a library */
    BOOL IsShader = FALSE;

    /* Set for libraries; Shader is set for compute shaders whose reflection could be read */
    HcLibrary* Library = nullptr;
    HcShaderReflection* Shader = nullptr;

private:
    ~HcLoadedModule(VOID);

    LONG RefCount = 1;
};

enum HC_INSTANCE_KIND
{
    HcInstanceLibrary,
    HcInstanceShader,
    HcInstanceGraph,
};

/* Slot values of a binding table entry that has not been bound */
#define HC_BIND_UNUSED MAXUINT
#define HC_BIND_PENDING 0xFFFFF000u

/* Constant buffer binding; Offset counts 16 byte constants */
struct HC_BUFFER_BINDING
{
    UINT Slot;
    UINT Offset;
};

/* Resource, sampler or UAV binding; AsUav marks a resource rebound as an unordered access view */
struct HC_VIEW_BINDING
{
    UINT Slot;
    BOOL AsUav;
};

/* Private interface id that hands out the HcBoundModule behind an ID3D11ModuleInstance */
extern const GUID HC_IID_BOUND_MODULE;

class HcBoundModule final : public ID3D11ModuleInstance
{
public:
    HcBoundModule(_In_ HC_INSTANCE_KIND InstanceKind);

    HRESULT Initialize(_In_ HcLoadedModule* Owner, _In_z_ LPCSTR Name);

    /* Returns a referenced instance, or NULL when the interface is not one of ours */
    static HcBoundModule* FromInterface(_In_opt_ ID3D11ModuleInstance* Instance);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP BindConstantBuffer(_In_ UINT SrcSlot, _In_ UINT DstSlot, _In_ UINT DstOffset) override;
    STDMETHODIMP BindConstantBufferByName(_In_ LPCSTR Name, _In_ UINT DstSlot, _In_ UINT DstOffset) override;
    STDMETHODIMP BindResource(_In_ UINT SrcSlot, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindResourceByName(_In_ LPCSTR Name, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindSampler(_In_ UINT SrcSlot, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindSamplerByName(_In_ LPCSTR Name, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindUnorderedAccessView(_In_ UINT SrcSlot, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindUnorderedAccessViewByName(_In_ LPCSTR Name, _In_ UINT DstSlot, _In_ UINT Count) override;
    STDMETHODIMP BindResourceAsUnorderedAccessView(_In_ UINT SrcSrvSlot, _In_ UINT DstUavSlot, _In_ UINT Count) override;
    STDMETHODIMP BindResourceAsUnorderedAccessViewByName(_In_ LPCSTR SrvName, _In_ UINT DstUavSlot,
                                                         _In_ UINT Count) override;

    HC_INSTANCE_KIND Kind;

    /* Owning module for library and shader instances, the graph for graph instances */
    HcLoadedModule* Module = nullptr;
    HcCallGraph* Graph = nullptr;

    /* Library instances only; shader instances have no namespace */
    std::string Namespace;

    /* Indexed by the source register the module uses */
    std::vector<HC_BUFFER_BINDING> ConstantBuffers;
    std::vector<HC_VIEW_BINDING> Resources;
    std::vector<HC_VIEW_BINDING> Samplers;
    std::vector<HC_VIEW_BINDING> Uavs;

private:
    ~HcBoundModule(VOID);

    HRESULT InitializeLibrary(VOID);
    HRESULT InitializeShader(VOID);
    HRESULT FindLibraryBinding(_In_opt_ LPCSTR Name, _In_ UINT TypeMask, _Out_ UINT* BindPoint);
    HRESULT FindShaderBinding(_In_opt_ LPCSTR Name, _Out_ UINT* BindPoint);
    HRESULT BindViews(_Inout_ std::vector<HC_VIEW_BINDING>* Table, _In_ UINT SrcSlot, _In_ UINT DstSlot, _In_ UINT Count,
                      _In_ UINT DstLimit, _In_ BOOL AsUav, _In_ BOOL AllowUnused);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
};

/* Source registers the module instance tables cover */
#define HC_LIBRARY_BUFFER_SLOTS 256
#define HC_LIBRARY_RESOURCE_SLOTS 2048
#define HC_LIBRARY_SAMPLER_SLOTS 128
#define HC_LIBRARY_UAV_SLOTS 512
#define HC_SHADER_RESOURCE_SLOTS 128
#define HC_SHADER_UAV_SLOTS 64

enum HC_NODE_KIND
{
    HcNodeInput,
    HcNodeOutput,
    HcNodeCall,
};

struct HC_GRAPH_EDGE;

/*
 * A node parameter. Rows and Columns describe the register layout: for column major matrices they
 * are swapped relative to D3D11_PARAMETER_DESC, so Columns is always the component count.
 */
struct HC_GRAPH_PARAMETER
{
    HcGraphNode* Node = nullptr;
    UINT Index = 0;
    BOOL HasName = FALSE;
    std::string Name;
    BOOL HasSemantic = FALSE;
    std::string Semantic;
    D3D_SHADER_VARIABLE_TYPE Type = D3D_SVT_VOID;
    D3D_SHADER_VARIABLE_CLASS Class = D3D_SVC_SCALAR;
    UINT Rows = 0;
    UINT Columns = 0;
    D3D_INTERPOLATION_MODE Interpolation = D3D_INTERPOLATION_UNDEFINED;
    D3D_PARAMETER_FLAGS Flags = D3D_PF_NONE;
    UINT FirstInRegister = 0;
    UINT FirstInComponent = 0;
    UINT FirstOutRegister = 0;
    UINT FirstOutComponent = 0;
    std::vector<HC_GRAPH_EDGE*> Incoming;
    std::vector<HC_GRAPH_EDGE*> Outgoing;
    BOOL Written[4] = {};
};

/*
 * Copies Count components; the destination components are sorted ascending and the source
 * component at the same position feeds each one. Unused entries hold 0xFF.
 */
struct HC_GRAPH_EDGE
{
    HC_GRAPH_PARAMETER* Source;
    HC_GRAPH_PARAMETER* Destination;
    UINT Count;
    BYTE SourceComponents[4];
    BYTE DestinationComponents[4];
};

class HcGraphNode final : public ID3D11LinkingNode
{
public:
    HcGraphNode(_In_ HC_NODE_KIND NodeKind, _In_ UINT NodeIndex);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;

    HC_NODE_KIND Kind;
    UINT Index;

    /* The called function, or "Input" and "Output" for the signatures */
    std::string Function;
    std::string Namespace;

    /* Call nodes: the module the prototype came from and the prototype itself */
    HcLoadedModule* Module = nullptr;
    HcLibraryFunction* Prototype = nullptr;

    /* Element 0 is the return value; sized once so edges can point at the elements */
    std::vector<HC_GRAPH_PARAMETER> Parameters;

private:
    ~HcGraphNode(VOID);

    LONG RefCount = 1;
};

class HcCallGraph final : public ID3D11FunctionLinkingGraph
{
public:
    HcCallGraph(VOID);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    STDMETHODIMP_(ULONG) AddRef(VOID) override;
    STDMETHODIMP_(ULONG) Release(VOID) override;
    STDMETHODIMP CreateModuleInstance(_COM_Outptr_ ID3D11ModuleInstance** Instance,
                                      _Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors) override;
    STDMETHODIMP SetInputSignature(_In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters, _In_ UINT Count,
                                   _COM_Outptr_ ID3D11LinkingNode** Node) override;
    STDMETHODIMP SetOutputSignature(_In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters, _In_ UINT Count,
                                    _COM_Outptr_ ID3D11LinkingNode** Node) override;
    STDMETHODIMP CallFunction(_In_opt_ LPCSTR Namespace, _In_ ID3D11Module* Module, _In_ LPCSTR Name,
                              _COM_Outptr_ ID3D11LinkingNode** Node) override;
    STDMETHODIMP PassValue(_In_ ID3D11LinkingNode* Source, _In_ INT SourceParameter, _In_ ID3D11LinkingNode* Destination,
                           _In_ INT DestinationParameter) override;
    STDMETHODIMP PassValueWithSwizzle(_In_ ID3D11LinkingNode* Source, _In_ INT SourceParameter, _In_opt_ LPCSTR SourceSwizzle,
                                      _In_ ID3D11LinkingNode* Destination, _In_ INT DestinationParameter,
                                      _In_opt_ LPCSTR DestinationSwizzle) override;
    STDMETHODIMP GetLastError(_Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors) override;
    STDMETHODIMP GenerateHlsl(_In_ UINT Flags, _COM_Outptr_ ID3DBlob** Buffer) override;

    /* Input signature first, then calls in order, then the output signature once it is set */
    std::vector<HcGraphNode*> Nodes;
    std::vector<std::unique_ptr<HC_GRAPH_EDGE>> Edges;

    /* Errors and warnings as GetLastError returns them */
    std::string Messages;

    /* Set by the first error; every later change is refused */
    BOOL Failed = FALSE;
    BOOL Instantiated = FALSE;

private:
    ~HcCallGraph(VOID);

    HRESULT Error(_In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    VOID Warning(_In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    HRESULT AddSignature(_In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters, _In_ UINT Count, _In_ BOOL Input,
                         _Outptr_ ID3D11LinkingNode** Node);
    HRESULT ReadSourceComponents(_In_ const HC_GRAPH_PARAMETER* From, _In_opt_z_ LPCSTR Swizzle,
                                 _Out_writes_(4) BYTE* Components, _Out_ UINT* Count);
    HRESULT ReadDestinationComponents(_In_ const HC_GRAPH_PARAMETER* To, _In_opt_z_ LPCSTR Swizzle,
                                      _Out_writes_(4) BYTE* Components, _Out_ UINT* Count);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    HcGraphNode* ImplicitInput = nullptr;
    HcGraphNode* ImplicitOutput = nullptr;
};
