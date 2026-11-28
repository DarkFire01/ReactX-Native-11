/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D11LibraryReflection and ID3D12LibraryReflection objects and D3DReflectLibrary
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "module.hpp"

/* Library functions carry this program type in their version token */
#define HC_LIBRARY_PROGRAM_TYPE 0xFFF0

/* Legacy version tokens of the level 9 vertex and pixel code a library function can carry */
#define HC_LEGACY_VERTEX_CODE 0x4C560000u
#define HC_LEGACY_PIXEL_CODE 0x4C500000u

/* Aon9 header: 36 bytes, the fourth dword locates the legacy version token */
#define HC_LEGACY_HEADER_SIZE 36

/* Each LFS0 parameter record is twelve dwords */
#define HC_LFS0_RECORD_SIZE 48

/* Stand ins handed out for lookups that miss, every query on them fails */
class HcNullParameter final : public ID3D12FunctionParameterReflection
{
public:
    STDMETHODIMP GetDesc(_Out_ D3D12_PARAMETER_DESC* Desc) override;
};

class HcNullFunction final : public ID3D12FunctionReflection
{
public:
    STDMETHODIMP GetDesc(_Out_ D3D12_FUNCTION_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByIndex(_In_ UINT Index) override;
    STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*) GetConstantBufferByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDesc(_In_ UINT Index, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP_(ID3D12ShaderReflectionVariable*) GetVariableByName(_In_ LPCSTR Name) override;
    STDMETHODIMP GetResourceBindingDescByName(_In_ LPCSTR Name, _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc) override;
    STDMETHODIMP_(ID3D12FunctionParameterReflection*) GetFunctionParameter(_In_ INT Index) override;
};

static HcNullParameter HcMissingParameter;
static HcNullFunction HcMissingFunction;

STDMETHODIMP
HcNullParameter::GetDesc(
    _Out_ D3D12_PARAMETER_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP
HcNullFunction::GetDesc(
    _Out_ D3D12_FUNCTION_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcNullFunction::GetConstantBufferByIndex(
    _In_ UINT Index)
{
    return HcGetMissingBuffer();
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcNullFunction::GetConstantBufferByName(
    _In_ LPCSTR Name)
{
    return HcGetMissingBuffer();
}

STDMETHODIMP
HcNullFunction::GetResourceBindingDesc(
    _In_ UINT Index,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcNullFunction::GetVariableByName(
    _In_ LPCSTR Name)
{
    return HcGetMissingVariable();
}

STDMETHODIMP
HcNullFunction::GetResourceBindingDescByName(
    _In_ LPCSTR Name,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Desc)
{
    return E_FAIL;
}

STDMETHODIMP_(ID3D12FunctionParameterReflection*)
HcNullFunction::GetFunctionParameter(
    _In_ INT Index)
{
    return &HcMissingParameter;
}

HcParameterInfo::HcParameterInfo(VOID)
{
    memset(&Desc, 0, sizeof(Desc));
}

STDMETHODIMP
HcParameterInfo::GetDesc(
    _Out_ D3D12_PARAMETER_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

HcLibraryFunction::HcLibraryFunction(VOID)
{
    memset(&Desc, 0, sizeof(Desc));
}

HcLibraryFunction::~HcLibraryFunction(VOID)
{
    if (Resources != nullptr)
        Resources->Release();
}

/* Keeps the NUL terminated string at Base + Offset, which has to end before Limit */
static HRESULT
HcKeepBoundedString(
    _In_ HcShaderReflection* Store,
    _In_ const BYTE* Base,
    _In_ UINT Offset,
    _In_ const BYTE* Limit,
    _Outptr_ LPCSTR* Result)
{
    const BYTE* Text = Base + Offset;
    const BYTE* End;

    if (Text >= Limit)
        return E_FAIL;

    End = static_cast<const BYTE*>(memchr(Text, 0, Limit - Text));
    if (End == nullptr)
        return E_FAIL;

    return Store->KeepString(reinterpret_cast<const char*>(Text), End - Text, Result);
}

HRESULT
HcLibraryFunction::ReadLegacyCode(VOID)
{
    const BYTE* Chunk;
    UINT Header[HC_LEGACY_HEADER_SIZE / sizeof(UINT)];
    UINT Size;
    UINT Version;
    UINT Index;

    /* A function has at most a vertex and a pixel flavor of level 9 code; the first one sets the model */
    Index = Container.Find(HC_TAG_AON9);
    for (UINT Seen = 0; Seen < 2 && Index != MAXUINT; Seen++)
    {
        Chunk = Container.GetData(Index);
        Size = Container.GetSize(Index);
        if (Size < sizeof(Header))
            return E_FAIL;

        memcpy(Header, Chunk, sizeof(Header));
        if (Header[2] < 4 || (UINT64)Header[3] + sizeof(UINT) > Size)
            return E_FAIL;

        Version = HcReadUint(Chunk + Header[3]);
        if (Seen == 0)
            LegacyModel = Version;
        if ((Version & 0xFFFF0000) == HC_LEGACY_VERTEX_CODE)
            Desc.Has10Level9VertexShader = TRUE;
        if ((Version & 0xFFFF0000) == HC_LEGACY_PIXEL_CODE)
            Desc.Has10Level9PixelShader = TRUE;

        Index = Container.Find(HC_TAG_AON9, Index + 1);
    }

    return S_OK;
}

HRESULT
HcLibraryFunction::ReadCode(
    _In_ const BYTE* Limit)
{
    const BYTE* Code;
    UINT Size;
    HRESULT hr;

    if (!Container.Lookup(HC_TAG_SHEX, &Code, &Size) && !Container.Lookup(HC_TAG_SHDR, &Code, &Size))
        return E_FAIL;
    if (Code + sizeof(UINT) > Limit || HcReadUshort(Code + 2) != HC_LIBRARY_PROGRAM_TYPE)
        return E_FAIL;

    /* The declaration walk fills the version, model and global flag requirements */
    hr = HcScanDeclarations(Resources, Code, Limit);
    if (FAILED(hr))
        return hr;

    Desc.Version = Resources->Desc.Version;
    ModelVersion = Resources->ModelVersion;
    return S_OK;
}

/* Feature bits a library function reports, the rest of SFI0 is dropped */
static const UINT64 HcFunctionFeatures = D3D_SHADER_REQUIRES_DOUBLES | D3D_SHADER_REQUIRES_UAVS_AT_EVERY_STAGE |
                                         D3D_SHADER_REQUIRES_64_UAVS | D3D_SHADER_REQUIRES_MINIMUM_PRECISION |
                                         D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS |
                                         D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS |
                                         D3D_SHADER_REQUIRES_LEVEL_9_COMPARISON_FILTERING |
                                         D3D_SHADER_REQUIRES_TILED_RESOURCES;

HRESULT
HcLibraryFunction::ReadFeatures(VOID)
{
    UINT64 Features = 0;
    const BYTE* Chunk;
    UINT Size;

    if (!Container.Lookup(HC_TAG_SFI0, &Chunk, &Size))
        return S_OK;
    if (Size > sizeof(Features))
        return E_FAIL;

    memcpy(&Features, Chunk, Size);
    Resources->RequiresFlags |= Features & HcFunctionFeatures;
    return S_OK;
}

HRESULT
HcLibraryFunction::ReadStatistics(VOID)
{
    UINT Stat[HcStatFieldCount] = {};
    const BYTE* Chunk;
    UINT Size;

    if (!Container.Lookup(HC_TAG_STAT, &Chunk, &Size))
        return S_OK;

    /* Same 28, 29 and 37 dword layouts as shaders; texture counters are not reported */
    if (Size != 28 * sizeof(UINT) && Size != 29 * sizeof(UINT) && Size != sizeof(Stat))
        return E_FAIL;

    memcpy(Stat, Chunk, Size);
    Desc.InstructionCount = Stat[HcStatInstructions];
    Desc.TempRegisterCount = Stat[HcStatTemps];
    Desc.TempArrayCount = Stat[HcStatTempArrays];
    Desc.DefCount = Stat[HcStatDefs];
    Desc.DclCount = Stat[HcStatDcls];
    Desc.FloatInstructionCount = Stat[HcStatFloatOps];
    Desc.IntInstructionCount = Stat[HcStatIntOps];
    Desc.UintInstructionCount = Stat[HcStatUintOps];
    Desc.StaticFlowControlCount = Stat[HcStatStaticFlow];
    Desc.DynamicFlowControlCount = Stat[HcStatDynamicFlow];
    Desc.MacroInstructionCount = Stat[HcStatMacros];
    Desc.ArrayInstructionCount = Stat[HcStatArrayOps];
    Desc.MovInstructionCount = Stat[HcStatMovs];
    Desc.MovcInstructionCount = Stat[HcStatMovcs];
    Desc.ConversionInstructionCount = Stat[HcStatConversions];
    Desc.BitwiseInstructionCount = Stat[HcStatBitwise];
    return S_OK;
}

HRESULT
HcLibraryFunction::ReadParameters(
    _In_ const BYTE* Limit)
{
    const BYTE* Chunk;
    const BYTE* Table;
    UINT Record[HC_LFS0_RECORD_SIZE / sizeof(UINT)];
    UINT Size;
    UINT Count;
    HRESULT hr;

    /* Header: parameter count including the return value, then the record table offset */
    if (!Container.Lookup(HC_TAG_LFS0, &Chunk, &Size))
        return E_FAIL;
    if (Chunk > Limit || (UINT64)(Limit - Chunk) < 2 * sizeof(UINT))
        return E_FAIL;

    Count = HcReadUint(Chunk);
    if (Count == 0)
        return E_FAIL;

    Table = Chunk + HcReadUint(Chunk + 4);
    if (Table > Limit || (UINT64)(Limit - Table) < (UINT64)Count * HC_LFS0_RECORD_SIZE)
        return E_FAIL;

    Desc.FunctionParameterCount = (INT)(Count - 1);
    Parameters.resize(Count);
    for (UINT Index = 0; Index < Count; Index++)
    {
        D3D12_PARAMETER_DESC* Parameter = &Parameters[Index].Desc;

        memcpy(Record, Table + (SIZE_T)Index * HC_LFS0_RECORD_SIZE, sizeof(Record));
        if (Record[0] != 0)
        {
            hr = HcKeepBoundedString(Resources, Chunk, Record[0], Limit, &Parameter->Name);
            if (FAILED(hr))
                return hr;
        }

        if (Record[1] != 0)
        {
            hr = HcKeepBoundedString(Resources, Chunk, Record[1], Limit, &Parameter->SemanticName);
            if (FAILED(hr))
                return hr;
        }

        /* Column major matrices are recorded with their dimensions the other way around */
        Parameter->Type = (D3D_SHADER_VARIABLE_TYPE)Record[2];
        Parameter->Class = (D3D_SHADER_VARIABLE_CLASS)Record[3];
        Parameter->Rows = Parameter->Class == D3D_SVC_MATRIX_COLUMNS ? Record[5] : Record[4];
        Parameter->Columns = Parameter->Class == D3D_SVC_MATRIX_COLUMNS ? Record[4] : Record[5];
        Parameter->InterpolationMode = (D3D_INTERPOLATION_MODE)Record[6];
        Parameter->Flags = (D3D_PARAMETER_FLAGS)Record[7];
        Parameter->FirstInRegister = Record[8];
        Parameter->FirstInComponent = Record[9];
        Parameter->FirstOutRegister = Record[10];
        Parameter->FirstOutComponent = Record[11];
    }

    Desc.HasReturn = Parameters[0].Desc.Type != D3D_SVT_VOID;
    return S_OK;
}

HRESULT
HcLibraryFunction::Initialize(
    _In_ HcLibrary* Owner,
    _In_ const HC_LIBRARY_FUNCTION* Function,
    _In_ const BYTE* Limit)
{
    const BYTE* Chunk;
    UINT Size;
    HRESULT hr;

    Library = Owner;
    Blob = Function->Blob;
    BlobSize = Function->Size;

    Resources = new (std::nothrow) HcShaderReflection();
    if (Resources == nullptr)
        return E_OUTOFMEMORY;

    hr = Container.Open(Blob, BlobSize, TRUE);
    if (FAILED(hr))
        return hr;

    hr = ReadLegacyCode();
    if (FAILED(hr))
        return hr;

    hr = ReadCode(Limit);
    if (FAILED(hr))
        return hr;

    hr = ReadFeatures();
    if (FAILED(hr))
        return hr;

    /* The feature level lookup prefers the level 9 model when there is one */
    Resources->LegacyModel = LegacyModel;
    hr = Resources->GetMinFeatureLevel(&Desc.MinFeatureLevel);
    if (FAILED(hr))
        return hr;

    Desc.RequiredFeatureFlags = Resources->RequiresFlags;
    if (Container.Lookup(HC_TAG_RDEF, &Chunk, &Size))
    {
        hr = HcReadResources(Resources, Chunk, Size, Limit);
        if (FAILED(hr))
            return hr;

        Desc.Creator = Resources->Desc.Creator;
        Desc.Flags = Resources->Desc.Flags;
        Desc.ConstantBuffers = Resources->Desc.ConstantBuffers;
        Desc.BoundResources = Resources->Desc.BoundResources;
    }

    hr = ReadStatistics();
    if (FAILED(hr))
        return hr;

    hr = ReadParameters(Limit);
    if (FAILED(hr))
        return hr;

    return Resources->KeepString(Function->Name, strlen(Function->Name), &Desc.Name);
}

STDMETHODIMP
HcLibraryFunction::GetDesc(
    _Out_ D3D12_FUNCTION_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcLibraryFunction::GetConstantBufferByIndex(
    _In_ UINT Index)
{
    return Resources->GetConstantBufferByIndex(Index);
}

STDMETHODIMP_(ID3D12ShaderReflectionConstantBuffer*)
HcLibraryFunction::GetConstantBufferByName(
    _In_ LPCSTR Name)
{
    return Resources->GetConstantBufferByName(Name);
}

/* ID3D11LibraryReflection callers get the binding without the range id */
static VOID
HcCopyFunctionBinding(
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
HcLibraryFunction::GetResourceBindingDesc(
    _In_ UINT Index,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Result)
{
    if (Result == nullptr || Index >= Resources->Bindings.size())
        return E_INVALIDARG;

    HcCopyFunctionBinding(Library->Version11, &Resources->Bindings[Index], Result);
    return S_OK;
}

STDMETHODIMP_(ID3D12ShaderReflectionVariable*)
HcLibraryFunction::GetVariableByName(
    _In_ LPCSTR Name)
{
    return Resources->GetVariableByName(Name);
}

STDMETHODIMP
HcLibraryFunction::GetResourceBindingDescByName(
    _In_ LPCSTR Name,
    _Out_ D3D12_SHADER_INPUT_BIND_DESC* Result)
{
    if (Name == nullptr || Result == nullptr)
        return E_INVALIDARG;

    for (const D3D12_SHADER_INPUT_BIND_DESC& Binding : Resources->Bindings)
    {
        if (strcmp(Binding.Name, Name) == 0)
        {
            HcCopyFunctionBinding(Library->Version11, &Binding, Result);
            return S_OK;
        }
    }

    return E_INVALIDARG;
}

STDMETHODIMP_(ID3D12FunctionParameterReflection*)
HcLibraryFunction::GetFunctionParameter(
    _In_ INT Index)
{
    UINT Slot;

    /* -1 is the return value, which is stored first */
    if (Index < -1)
        return &HcMissingParameter;

    Slot = (UINT)(Index + 1);
    if (Slot >= Parameters.size())
        return &HcMissingParameter;

    return &Parameters[Slot];
}

HcLibrary::HcLibrary(VOID)
{
    memset(&Desc, 0, sizeof(Desc));
}

HRESULT
HcLibrary::Initialize(
    _In_ const HcContainer& Library,
    _In_ REFIID Riid)
{
    std::vector<HC_LIBRARY_FUNCTION> Entries;
    const char* CreatorText;
    UINT Flags;
    HRESULT hr;

    if (IsEqualGUID(Riid, IID_ID3D11LibraryReflection))
        Version11 = TRUE;
    else if (!IsEqualGUID(Riid, IID_ID3D12LibraryReflection))
        return E_NOINTERFACE;

    hr = HcReadLibrary(Library, &CreatorText, &Flags, &Entries);
    if (FAILED(hr))
        return hr;

    Creator = CreatorText;
    Desc.Creator = Creator.c_str();
    Desc.Flags = Flags;
    Desc.FunctionCount = (UINT)Entries.size();

    for (const HC_LIBRARY_FUNCTION& Entry : Entries)
    {
        std::unique_ptr<HcLibraryFunction> Function(new (std::nothrow) HcLibraryFunction());

        if (!Function)
            return E_OUTOFMEMORY;

        hr = Function->Initialize(this, &Entry, Library.GetBase() + Library.GetTotalSize());
        if (FAILED(hr))
            return hr;

        Functions.push_back(std::move(Function));
    }

    return S_OK;
}

HcLibraryFunction*
HcLibrary::FindFunction(
    _In_z_ LPCSTR Name) const
{
    for (const std::unique_ptr<HcLibraryFunction>& Function : Functions)
    {
        if (strcmp(Function->Desc.Name, Name) == 0)
            return Function.get();
    }

    return nullptr;
}

STDMETHODIMP
HcLibrary::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D12LibraryReflection) && !IsEqualGUID(Riid, IID_ID3D11LibraryReflection))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D12LibraryReflection*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcLibrary::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcLibrary::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

STDMETHODIMP
HcLibrary::GetDesc(
    _Out_ D3D12_LIBRARY_DESC* Result)
{
    if (Result == nullptr)
        return E_FAIL;

    *Result = Desc;
    return S_OK;
}

STDMETHODIMP_(ID3D12FunctionReflection*)
HcLibrary::GetFunctionByIndex(
    _In_ INT Index)
{
    if (Index < 0 || (UINT)Index >= Functions.size())
        return &HcMissingFunction;

    return Functions[Index].get();
}

extern "C"
HRESULT
WINAPI
D3DReflectLibrary(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID riid,
    _Out_ LPVOID* ppReflector)
{
    HcLibrary* Library;
    HcContainer Container;
    HRESULT hr;

    hr = Container.Open(pSrcData, SrcDataSize, TRUE);
    if (FAILED(hr))
        return hr;

    Library = new (std::nothrow) HcLibrary();
    if (Library == nullptr)
        return E_OUTOFMEMORY;

    /* Any parse failure, an unknown interface included, is reported as a bad argument */
    hr = Library->Initialize(Container, riid);
    if (SUCCEEDED(hr))
        hr = Library->QueryInterface(riid, ppReflector);
    else
        hr = E_INVALIDARG;

    Library->Release();
    return FAILED(hr) ? hr : S_OK;
}
