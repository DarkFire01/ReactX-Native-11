/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     An HLSL corpus built by two d3dcompiler_47 builds, compared by reflection and by running it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * hlslcheck -corpus <dir> -test <dll> [-ref <dll>] [-only <name substring>] [-v] [-warp] [-save <dir>]
 *
 * Every <name>.hlsl with a <name>.txt beside it is compiled by both DLLs. Reflection and disassembly of
 * both outputs always go through the reference DLL. Each pair of shaders then runs on a D3D11 device
 * with the same inputs and the outputs are compared. A key starting with ~ is shown for reading only.
 * -v prints every key and a disassembly diff when the shader bytecode differs. -testflags <hex> is
 * XORed into the test compile flags, to see that differences get caught.
 *
 * A hull or domain shader entry needs pair=<entry>:<target> naming the other tessellation stage in the
 * same source; that stage is always built by the reference DLL. Pixel shaders with interfaces render once
 * for each class an interface slot can take. Shader model 5.1 pixel and compute shaders run on a
 * Direct3D 12 WARP device instead (render12.inl).
 */

#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <d3d12shader.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

typedef HRESULT (WINAPI* PFN_HK_REFLECT)(LPCVOID, SIZE_T, REFIID, void**);

typedef struct _HK_COMPILER
{
    HMODULE Module;
    pD3DCompile Compile;
    pD3DDisassemble Disassemble;
    PFN_HK_REFLECT Reflect;
} HK_COMPILER;

typedef struct _HK_CASE
{
    std::string Name;
    std::string Source;
    std::string SourceName;
    std::string Entry;
    std::string Target;
    UINT Flags1;
    UINT Flags2;
    std::vector<std::pair<std::string, std::string>> Defines;
    std::string PairEntry;
    std::string PairTarget;
} HK_CASE;

typedef std::vector<std::pair<std::string, std::string>> HK_LINES;

/* A result line that has no ref and test halves, such as a render comparison */
typedef struct _HK_NOTE
{
    std::string Key;
    std::string Value;
    BOOL Bad;
} HK_NOTE;

typedef enum _HK_KIND
{
    HkFloat,
    HkUint,
    HkSint,
    HkNorm8,
    HkRaw,
    HkIgnore
} HK_KIND;

typedef enum _HK_STAGE
{
    HkStageVertex,
    HkStagePixel,
    HkStageCompute,
    HkStageGeometry,
    HkStageHull,
    HkStageDomain
} HK_STAGE;

typedef struct _HK_SCALAR
{
    UINT Offset;
    D3D_SHADER_VARIABLE_TYPE Type;
} HK_SCALAR;

/* The interpolation modifiers of one pixel shader input declaration */
typedef struct _HK_MODE
{
    UINT Register;
    UINT Mask;
    std::string Modifiers;
} HK_MODE;

/* One output read back from the device, flattened to 32-bit words */
typedef struct _HK_OUTPUT
{
    std::string Name;
    UINT Width;
    UINT Height;
    UINT ElementWords;
    std::vector<UINT> Words;
    std::vector<BYTE> Kinds;
} HK_OUTPUT;

/* What a resource holds, for creating it and reading it back */
typedef struct _HK_SHAPE
{
    DXGI_FORMAT Format;
    HK_KIND Kind;
    UINT Channels;
    UINT ChannelBytes;
    UINT Stride;
    std::vector<BYTE> Kinds;
    BOOL Append;
} HK_SHAPE;

/* A resource the reference reflection binds, made once per run */
typedef struct _HK_BOUND
{
    std::string Name;
    D3D_SHADER_INPUT_TYPE Type;
    UINT Count;
    std::vector<ComPtr<ID3D11Buffer>> Constants;
    std::vector<ComPtr<ID3D11ShaderResourceView>> Views;
    std::vector<ComPtr<ID3D11SamplerState>> Samplers;
    std::vector<ComPtr<ID3D11UnorderedAccessView>> Uavs;
    std::vector<ComPtr<ID3D11Resource>> Objects;
    std::vector<UINT> Counters;
    HK_SHAPE Shape;
} HK_BOUND;

typedef struct _HK_RUN
{
    HRESULT CreateResult;
    std::string Failure;
    std::vector<HK_OUTPUT> Outputs;
} HK_RUN;

/* Stream output of the last stage before the rasterizer, with its statistics query */
typedef struct _HK_CAPTURE
{
    ComPtr<ID3D11GeometryShader> Shader;
    ComPtr<ID3D11Buffer> Stream;
    ComPtr<ID3D11Query> Query;
    UINT Stride;
    UINT Vertices;
    std::vector<BYTE> Kinds;
} HK_CAPTURE;

typedef struct _HK_VERDICT
{
    BOOL Compiled;
    BOOL CompileMatch;
    BOOL ReflectRun;
    BOOL ReflectMatch;
    BOOL RenderMatch;
    BOOL RenderSkipped;
    BOOL ShdrSame;
    BOOL ContainerSame;
} HK_VERDICT;

#define HK_TARGET_SIZE 64
#define HK_GRID 8
#define HK_BUFFER_ELEMENTS 256
#define HK_RAW_BYTES 4096
#define HK_VERTICES 32
#define HK_INSTANCES 2
#define HK_PRIMITIVES 16
#define HK_PATCHES 8
#define HK_TESS_VERTICES (1 << 16)
#define HK_UAV_SLOTS D3D11_1_UAV_SLOT_COUNT

static HK_COMPILER HkRef;
static HK_COMPILER HkTest;
static ComPtr<ID3D11Device> HkDevice;
static ComPtr<ID3D11DeviceContext> HkContext;
static D3D_FEATURE_LEVEL HkLevel;
static PFN_D3D11_CREATE_DEVICE HkCreateDevice;
static BOOL HkVerbose;
/* Compiles the vertex shaders that feed pixel shaders; System32 47 when the reference is an older version */
static pD3DCompile HkFeederCompile;
static BOOL HkWarp;
static UINT HkTestFlagsXor;

static std::string
HkFormat(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    std::string Text;
    va_list Arguments;
    int Length;

    va_start(Arguments, Format);
    Length = _vscprintf(Format, Arguments);
    va_end(Arguments);
    if (Length <= 0)
        return Text;

    Text.resize(static_cast<size_t>(Length) + 1);
    va_start(Arguments, Format);
    vsnprintf(&Text[0], Text.size(), Format, Arguments);
    va_end(Arguments);
    Text.resize(static_cast<size_t>(Length));
    return Text;
}

static std::string
HkHr(
    _In_ HRESULT hr)
{
    return HkFormat("0x%08lX", hr);
}

static std::string
HkNarrow(
    _In_z_ PCWSTR Text)
{
    std::string Result;

    for (; *Text; Text++)
        Result += *Text < 128 ? static_cast<char>(*Text) : '?';
    return Result;
}

static UINT
HkBitCount(
    _In_ UINT Value)
{
    UINT Count = 0;

    for (; Value; Value &= Value - 1)
        Count++;
    return Count;
}

static UINT
HkHighestBit(
    _In_ UINT Value)
{
    UINT Index = 0;

    while (Value >> (Index + 1))
        Index++;
    return Index;
}

static std::string
HkBlobText(
    _In_opt_ ID3DBlob* Blob)
{
    std::string Text;

    if (Blob == nullptr)
        return "(none)";

    Text.assign(static_cast<const char*>(Blob->GetBufferPointer()), Blob->GetBufferSize());
    for (char& Character : Text)
    {
        if (Character == '\n')
            Character = '|';
        else if (Character == '\0')
            Character = '0';
        else if (Character == '\r')
            Character = ' ';
    }

    return HkFormat("%Iu \"", Blob->GetBufferSize()) + Text + "\"";
}

/* Finds a chunk in a DXBC container and returns its data, or nullptr */
static const BYTE*
HkFindChunk(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _In_z_ PCSTR Tag,
    _Out_ UINT* ChunkSize)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Data);
    UINT Count;

    *ChunkSize = 0;
    if (Size < 32 || memcmp(Bytes, "DXBC", 4) != 0)
        return nullptr;

    Count = *reinterpret_cast<const UINT*>(Bytes + 28);
    for (UINT Index = 0; Index < Count && 32 + Index * 4 + 4 <= Size; Index++)
    {
        UINT Offset = *reinterpret_cast<const UINT*>(Bytes + 32 + Index * 4);
        UINT Length;

        if (static_cast<SIZE_T>(Offset) + 8 > Size)
            break;
        Length = *reinterpret_cast<const UINT*>(Bytes + Offset + 4);
        if (memcmp(Bytes + Offset, Tag, 4) == 0 && static_cast<SIZE_T>(Offset) + 8 + Length <= Size)
        {
            *ChunkSize = Length;
            return Bytes + Offset + 8;
        }
    }

    return nullptr;
}

/* Classes, instances and the classes each run of interface slots can take, from a container's IFCE chunk */
typedef struct _HK_LINKAGE
{
    std::vector<std::string> Types;
    std::vector<std::pair<std::string, UINT>> Instances;
    std::vector<std::pair<UINT, std::vector<UINT>>> Slots;
} HK_LINKAGE;

/* Which class each interface slot takes in the current render; every class gets a turn */
static UINT HkClassChoice = 0;

static BOOL
HkReadLinkage(
    _In_ ID3DBlob* Code,
    _Out_ HK_LINKAGE* Linkage)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Code->GetBufferPointer());
    SIZE_T Size = Code->GetBufferSize();
    const BYTE* Chunk = nullptr;
    UINT ChunkSize = 0;
    UINT Count;

    *Linkage = HK_LINKAGE();
    if (Size < 32 || memcmp(Bytes, "DXBC", 4) != 0)
        return FALSE;
    Count = *reinterpret_cast<const UINT*>(Bytes + 28);
    for (UINT Index = 0; Index < Count && 32 + Index * 4 + 4 <= Size; Index++)
    {
        UINT Offset = *reinterpret_cast<const UINT*>(Bytes + 32 + Index * 4);

        if (static_cast<SIZE_T>(Offset) + 8 <= Size && memcmp(Bytes + Offset, "IFCE", 4) == 0)
        {
            Chunk = Bytes + Offset + 8;
            ChunkSize = *reinterpret_cast<const UINT*>(Bytes + Offset + 4);
        }
    }
    if (Chunk == nullptr || ChunkSize < 36)
        return FALSE;

    auto Word = [&](UINT Offset) -> UINT { return Offset + 4 <= ChunkSize ? *reinterpret_cast<const UINT*>(Chunk + Offset) : 0; };
    auto Half = [&](UINT Offset) -> UINT { return Offset + 2 <= ChunkSize ? *reinterpret_cast<const USHORT*>(Chunk + Offset) : 0; };
    auto Text = [&](UINT Offset) -> std::string {
        return Offset < ChunkSize ? std::string(reinterpret_cast<const char*>(Chunk + Offset), strnlen(reinterpret_cast<const char*>(Chunk + Offset), ChunkSize - Offset)) : std::string();
    };

    for (UINT Index = 0; Index < Word(4); Index++)
        Linkage->Types.push_back(Text(Word(Word(20) + Index * 12)));
    for (UINT Index = 0; Index < Word(0); Index++)
        Linkage->Instances.emplace_back(Text(Word(Word(16) + Index * 16)), Half(Word(16) + Index * 16 + 4));
    for (UINT Index = 0; Index < Word(8); Index++)
    {
        UINT Record = Word(24) + Index * 16;
        std::vector<UINT> Classes;

        for (UINT Class = 0; Class < Word(Record + 4); Class++)
            Classes.push_back(Half(Word(Record + 8) + Class * 2));
        Linkage->Slots.emplace_back(Word(Record), Classes);
    }
    return TRUE;
}

static std::string
HkChunks(
    _In_ ID3DBlob* Code)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Code->GetBufferPointer());
    SIZE_T Size = Code->GetBufferSize();
    std::string Text;
    UINT Count;

    if (Size < 32 || memcmp(Bytes, "DXBC", 4) != 0)
        return HkFormat("not a container, %Iu bytes", Size);

    Count = *reinterpret_cast<const UINT*>(Bytes + 28);
    for (UINT Index = 0; Index < Count && 32 + Index * 4 + 4 <= Size; Index++)
    {
        UINT Offset = *reinterpret_cast<const UINT*>(Bytes + 32 + Index * 4);

        if (static_cast<SIZE_T>(Offset) + 8 > Size)
            break;
        if (!Text.empty())
            Text += " ";
        Text += std::string(reinterpret_cast<const char*>(Bytes + Offset), 4);
    }

    return Text;
}

static BOOL
HkReadFile(
    _In_z_ PCWSTR Path,
    _Out_ std::string* Contents)
{
    HANDLE File;
    LARGE_INTEGER Size;
    DWORD Read = 0;
    BOOL Result;

    Contents->clear();
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    if (!GetFileSizeEx(File, &Size) || Size.QuadPart > 64 * 1024 * 1024)
    {
        CloseHandle(File);
        return FALSE;
    }

    Contents->resize(static_cast<size_t>(Size.QuadPart));
    Result = Size.QuadPart == 0 ||
             (ReadFile(File, &(*Contents)[0], static_cast<DWORD>(Size.QuadPart), &Read, nullptr) &&
              Read == Size.QuadPart);
    CloseHandle(File);
    return Result;
}

static BOOL
HkWriteFile(
    _In_z_ PCWSTR Path,
    _In_ ID3DBlob* Blob)
{
    HANDLE File;
    DWORD Written = 0;
    BOOL Result;

    File = CreateFileW(Path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    Result = WriteFile(File, Blob->GetBufferPointer(), static_cast<DWORD>(Blob->GetBufferSize()), &Written, nullptr);
    CloseHandle(File);
    return Result && Written == Blob->GetBufferSize();
}

static UINT
HkHex(
    _In_ const std::string& Text)
{
    return static_cast<UINT>(strtoul(Text.c_str(), nullptr, 16));
}

/* Reads name=, entry=, target=, flags1=, flags2=, define= and pair=<entry>:<target> lines */
static BOOL
HkParseCase(
    _In_ const std::string& Text,
    _Inout_ HK_CASE* Case)
{
    size_t Start = 0;
    BOOL HaveTarget = FALSE;

    while (Start < Text.size())
    {
        size_t End = Text.find('\n', Start);
        std::string Line;
        std::string Key;
        std::string Value;
        size_t Equals;

        if (End == std::string::npos)
            End = Text.size();
        Line = Text.substr(Start, End - Start);
        Start = End + 1;
        while (!Line.empty() && (Line.back() == '\r' || Line.back() == ' '))
            Line.pop_back();

        Equals = Line.find('=');
        if (Equals == std::string::npos)
            continue;
        Key = Line.substr(0, Equals);
        Value = Line.substr(Equals + 1);

        if (Key == "name")
        {
            Case->SourceName = Value;
        }
        else if (Key == "entry")
        {
            Case->Entry = Value;
        }
        else if (Key == "target")
        {
            Case->Target = Value;
            HaveTarget = TRUE;
        }
        else if (Key == "flags1")
        {
            Case->Flags1 = HkHex(Value);
        }
        else if (Key == "flags2")
        {
            Case->Flags2 = HkHex(Value);
        }
        else if (Key == "pair")
        {
            size_t Split = Value.find(':');

            if (Split != std::string::npos)
            {
                Case->PairEntry = Value.substr(0, Split);
                Case->PairTarget = Value.substr(Split + 1);
            }
        }
        else if (Key == "define")
        {
            size_t Split = Value.find('=');

            if (Split == std::string::npos)
                Case->Defines.push_back({ Value, "1" });
            else
                Case->Defines.push_back({ Value.substr(0, Split), Value.substr(Split + 1) });
        }
    }

    return HaveTarget;
}

static HRESULT
HkCompileCase(
    _In_ HK_COMPILER* Compiler,
    _In_ const HK_CASE* Case,
    _In_ UINT Flags1,
    _Out_ ComPtr<ID3DBlob>* Code,
    _Out_ ComPtr<ID3DBlob>* Errors)
{
    std::vector<D3D_SHADER_MACRO> Macros;

    for (const auto& Define : Case->Defines)
        Macros.push_back({ Define.first.c_str(), Define.second.c_str() });
    if (!Macros.empty())
        Macros.push_back({ nullptr, nullptr });

    return Compiler->Compile(Case->Source.data(),
                             Case->Source.size(),
                             Case->SourceName.empty() ? nullptr : Case->SourceName.c_str(),
                             Macros.empty() ? nullptr : Macros.data(),
                             nullptr,
                             Case->Entry.empty() ? nullptr : Case->Entry.c_str(),
                             Case->Target.c_str(),
                             Flags1,
                             Case->Flags2,
                             Code->ReleaseAndGetAddressOf(),
                             Errors->ReleaseAndGetAddressOf());
}

static HRESULT
HkReflect(
    _In_ ID3DBlob* Code,
    _Out_ ComPtr<ID3D11ShaderReflection>* Reflection)
{
    return HkRef.Reflect(Code->GetBufferPointer(),
                         Code->GetBufferSize(),
                         IID_ID3D11ShaderReflection,
                         reinterpret_cast<void**>(Reflection->ReleaseAndGetAddressOf()));
}

static VOID
HkTypeLines(
    _In_opt_ ID3D11ShaderReflectionType* Type,
    _In_ const std::string& Key,
    _In_ UINT Depth,
    _Inout_ HK_LINES& Lines)
{
    D3D11_SHADER_TYPE_DESC Desc;
    D3D11_SHADER_TYPE_DESC Other;
    ID3D11ShaderReflectionType* Sub;
    ID3D11ShaderReflectionType* Base;
    std::string Text;

    if (Type == nullptr || FAILED(Type->GetDesc(&Desc)))
    {
        Lines.push_back({ Key, "no type" });
        return;
    }

    Text = HkFormat("class %d type %d rows %u columns %u elements %u members %u offset %u name %s",
                    Desc.Class,
                    Desc.Type,
                    Desc.Rows,
                    Desc.Columns,
                    Desc.Elements,
                    Desc.Members,
                    Desc.Offset,
                    Desc.Name ? Desc.Name : "(null)");
    Sub = Type->GetSubType();
    Base = Type->GetBaseClass();
    Text += HkFormat(" sub %s", Sub && SUCCEEDED(Sub->GetDesc(&Other)) && Other.Name ? Other.Name : "(none)");
    Text += HkFormat(" base %s", Base && SUCCEEDED(Base->GetDesc(&Other)) && Other.Name ? Other.Name : "(none)");
    Text += HkFormat(" interfaces %u", Type->GetNumInterfaces());
    Lines.push_back({ Key, Text });

    for (UINT Index = 0; Index < Desc.Members && Depth < 8; Index++)
    {
        PCSTR Name = Type->GetMemberTypeName(Index);

        HkTypeLines(Type->GetMemberTypeByIndex(Index),
                    Key + HkFormat(".m%u(%s)", Index, Name ? Name : "(null)"),
                    Depth + 1,
                    Lines);
    }
}

static std::string
HkParamText(
    _In_ const D3D11_SIGNATURE_PARAMETER_DESC* Param)
{
    return HkFormat("name %s index %u register %u sv %d type %d mask %X rw %X stream %u minp %d",
                    Param->SemanticName,
                    Param->SemanticIndex,
                    Param->Register,
                    Param->SystemValueType,
                    Param->ComponentType,
                    Param->Mask,
                    Param->ReadWriteMask,
                    Param->Stream,
                    Param->MinPrecision);
}

/* Every field ID3D11ShaderReflection hands out for one shader, read by the reference DLL */
static VOID
HkReflectLines(
    _In_ ID3DBlob* Code,
    _Inout_ HK_LINES& Lines)
{
    static const struct
    {
        PCSTR Name;
        SIZE_T Offset;
        BOOL Informational;
    } Fields[] =
    {
#define HK_FIELD(Field, Info) { #Field, offsetof(D3D11_SHADER_DESC, Field), Info }
        HK_FIELD(Version, FALSE),
        HK_FIELD(Flags, FALSE),
        HK_FIELD(ConstantBuffers, FALSE),
        HK_FIELD(BoundResources, FALSE),
        HK_FIELD(InputParameters, FALSE),
        HK_FIELD(OutputParameters, FALSE),
        HK_FIELD(InstructionCount, TRUE),
        HK_FIELD(TempRegisterCount, TRUE),
        HK_FIELD(TempArrayCount, TRUE),
        HK_FIELD(DefCount, TRUE),
        HK_FIELD(DclCount, TRUE),
        HK_FIELD(TextureNormalInstructions, TRUE),
        HK_FIELD(TextureLoadInstructions, TRUE),
        HK_FIELD(TextureCompInstructions, TRUE),
        HK_FIELD(TextureBiasInstructions, TRUE),
        HK_FIELD(TextureGradientInstructions, TRUE),
        HK_FIELD(FloatInstructionCount, TRUE),
        HK_FIELD(IntInstructionCount, TRUE),
        HK_FIELD(UintInstructionCount, TRUE),
        HK_FIELD(StaticFlowControlCount, TRUE),
        HK_FIELD(DynamicFlowControlCount, TRUE),
        HK_FIELD(MacroInstructionCount, TRUE),
        HK_FIELD(ArrayInstructionCount, TRUE),
        HK_FIELD(CutInstructionCount, TRUE),
        HK_FIELD(EmitInstructionCount, TRUE),
        HK_FIELD(GSOutputTopology, FALSE),
        HK_FIELD(GSMaxOutputVertexCount, FALSE),
        HK_FIELD(InputPrimitive, FALSE),
        HK_FIELD(PatchConstantParameters, FALSE),
        HK_FIELD(cGSInstanceCount, FALSE),
        HK_FIELD(cControlPoints, FALSE),
        HK_FIELD(HSOutputPrimitive, FALSE),
        HK_FIELD(HSPartitioning, FALSE),
        HK_FIELD(TessellatorDomain, FALSE),
        HK_FIELD(cBarrierInstructions, TRUE),
        HK_FIELD(cInterlockedInstructions, TRUE),
        HK_FIELD(cTextureStoreInstructions, TRUE),
#undef HK_FIELD
    };
    ComPtr<ID3D11ShaderReflection> Reflection;
    D3D11_SHADER_DESC Desc;
    HRESULT hr;

    Lines.push_back({ "chunks", HkChunks(Code) });
    hr = HkReflect(Code, &Reflection);
    Lines.push_back({ "reflect", HkHr(hr) });
    if (FAILED(hr))
        return;

    ZeroMemory(&Desc, sizeof(Desc));
    hr = Reflection->GetDesc(&Desc);
    Lines.push_back({ "desc", HkHr(hr) });
    if (FAILED(hr))
        return;

    Lines.push_back({ "desc.Creator", Desc.Creator ? Desc.Creator : "(null)" });
    for (const auto& Field : Fields)
    {
        UINT Value = *reinterpret_cast<const UINT*>(reinterpret_cast<const BYTE*>(&Desc) + Field.Offset);

        Lines.push_back({ std::string(Field.Informational ? "~" : "") + "desc." + Field.Name, HkFormat("%u", Value) });
    }

    for (UINT Index = 0; Index < Desc.ConstantBuffers; Index++)
    {
        ID3D11ShaderReflectionConstantBuffer* Buffer = Reflection->GetConstantBufferByIndex(Index);
        D3D11_SHADER_BUFFER_DESC BufferDesc;
        std::string Key = HkFormat("cb%u", Index);

        if (Buffer == nullptr || FAILED(Buffer->GetDesc(&BufferDesc)))
        {
            Lines.push_back({ Key, "no desc" });
            continue;
        }

        Lines.push_back({ Key, HkFormat("name %s type %d variables %u size %u flags %X",
                                        BufferDesc.Name,
                                        BufferDesc.Type,
                                        BufferDesc.Variables,
                                        BufferDesc.Size,
                                        BufferDesc.uFlags) });
        for (UINT Variable = 0; Variable < BufferDesc.Variables; Variable++)
        {
            ID3D11ShaderReflectionVariable* Var = Buffer->GetVariableByIndex(Variable);
            D3D11_SHADER_VARIABLE_DESC VarDesc;
            std::string VarKey = Key + HkFormat(".var%u", Variable);
            std::string Default = "null";

            if (Var == nullptr || FAILED(Var->GetDesc(&VarDesc)))
            {
                Lines.push_back({ VarKey, "no desc" });
                continue;
            }

            if (VarDesc.DefaultValue)
            {
                const BYTE* Bytes = static_cast<const BYTE*>(VarDesc.DefaultValue);

                Default.clear();
                for (UINT Byte = 0; Byte < VarDesc.Size; Byte++)
                    Default += HkFormat("%02X", Bytes[Byte]);
            }

            Lines.push_back({ VarKey, HkFormat("name %s offset %u size %u flags %X texture %u/%u sampler %u/%u",
                                               VarDesc.Name,
                                               VarDesc.StartOffset,
                                               VarDesc.Size,
                                               VarDesc.uFlags,
                                               VarDesc.StartTexture,
                                               VarDesc.TextureSize,
                                               VarDesc.StartSampler,
                                               VarDesc.SamplerSize) });
            Lines.push_back({ VarKey + ".default", Default });
            HkTypeLines(Var->GetType(), VarKey + ".type", 0, Lines);
        }
    }

    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        D3D11_SHADER_INPUT_BIND_DESC Bind;

        hr = Reflection->GetResourceBindingDesc(Index, &Bind);
        if (FAILED(hr))
        {
            Lines.push_back({ HkFormat("res%u", Index), HkHr(hr) });
            continue;
        }

        Lines.push_back({ HkFormat("res%u", Index), HkFormat("name %s type %d point %u count %u flags %X return %d "
                                                             "dimension %d samples %u",
                                                             Bind.Name,
                                                             Bind.Type,
                                                             Bind.BindPoint,
                                                             Bind.BindCount,
                                                             Bind.uFlags,
                                                             Bind.ReturnType,
                                                             Bind.Dimension,
                                                             Bind.NumSamples) });
    }

    /* Shader model 5.1 bindings carry a register space and range id only D3D12 reflection shows */
    if ((Desc.Version & 0xFF) == 0x51)
    {
        ComPtr<ID3D12ShaderReflection> Reflection12;

        hr = HkRef.Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), IID_ID3D12ShaderReflection,
                           reinterpret_cast<void**>(Reflection12.GetAddressOf()));
        Lines.push_back({ "reflect12", HkHr(hr) });
        for (UINT Index = 0; SUCCEEDED(hr) && Index < Desc.BoundResources; Index++)
        {
            D3D12_SHADER_INPUT_BIND_DESC Bind;

            if (FAILED(Reflection12->GetResourceBindingDesc(Index, &Bind)))
                continue;
            Lines.push_back({ HkFormat("res%u.d3d12", Index), HkFormat("name %s point %u count %u space %u id %u",
                                                                       Bind.Name, Bind.BindPoint, Bind.BindCount,
                                                                       Bind.Space, Bind.uID) });
        }
        if (SUCCEEDED(hr))
            Lines.push_back({ "requires12", HkFormat("%llX", Reflection12->GetRequiresFlags()) });
    }

    for (UINT Index = 0; Index < Desc.InputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;

        hr = Reflection->GetInputParameterDesc(Index, &Param);
        Lines.push_back({ HkFormat("in%u", Index), SUCCEEDED(hr) ? HkParamText(&Param) : HkHr(hr) });
    }
    for (UINT Index = 0; Index < Desc.OutputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;

        hr = Reflection->GetOutputParameterDesc(Index, &Param);
        Lines.push_back({ HkFormat("out%u", Index), SUCCEEDED(hr) ? HkParamText(&Param) : HkHr(hr) });
    }
    for (UINT Index = 0; Index < Desc.PatchConstantParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;

        hr = Reflection->GetPatchConstantParameterDesc(Index, &Param);
        Lines.push_back({ HkFormat("pc%u", Index), SUCCEEDED(hr) ? HkParamText(&Param) : HkHr(hr) });
    }

    {
        D3D_FEATURE_LEVEL Level = static_cast<D3D_FEATURE_LEVEL>(0);
        UINT X = 0;
        UINT Y = 0;
        UINT Z = 0;
        UINT Total;

        Lines.push_back({ "~mov", HkFormat("%u", Reflection->GetMovInstructionCount()) });
        Lines.push_back({ "~movc", HkFormat("%u", Reflection->GetMovcInstructionCount()) });
        Lines.push_back({ "~conversion", HkFormat("%u", Reflection->GetConversionInstructionCount()) });
        Lines.push_back({ "~bitwise", HkFormat("%u", Reflection->GetBitwiseInstructionCount()) });
        Lines.push_back({ "gsinput", HkFormat("%d", Reflection->GetGSInputPrimitive()) });
        Lines.push_back({ "samplefrequency", HkFormat("%d", Reflection->IsSampleFrequencyShader()) });
        Lines.push_back({ "interfaceslots", HkFormat("%u", Reflection->GetNumInterfaceSlots()) });
        hr = Reflection->GetMinFeatureLevel(&Level);
        Lines.push_back({ "minfeaturelevel", HkHr(hr) + HkFormat(" %X", Level) });
        Total = Reflection->GetThreadGroupSize(&X, &Y, &Z);
        Lines.push_back({ "threadgroup", HkFormat("%u %u %u %u", Total, X, Y, Z) });
        Lines.push_back({ "requires", HkFormat("%llX", Reflection->GetRequiresFlags()) });
    }
}

static const std::string*
HkFindLine(
    _In_ const HK_LINES& Lines,
    _In_ const std::string& Key)
{
    for (const auto& Line : Lines)
    {
        if (Line.first == Key)
            return &Line.second;
    }

    return nullptr;
}

/* Prints differing keys, or every key with -v, and returns the number of differing non ~ keys */
static UINT
HkCompareLines(
    _In_z_ PCSTR Group,
    _In_ const HK_LINES& RefLines,
    _In_ const HK_LINES& TestLines,
    _Inout_ std::string& Report)
{
    static const std::string Missing = "(missing)";
    HK_LINES Keys = RefLines;
    UINT Mismatches = 0;

    for (const auto& Line : TestLines)
    {
        if (HkFindLine(RefLines, Line.first) == nullptr)
            Keys.push_back({ Line.first, Missing });
    }

    for (const auto& Key : Keys)
    {
        const std::string* Found = HkFindLine(TestLines, Key.first);
        const std::string& TestValue = Found ? *Found : Missing;
        BOOL Informational = Key.first[0] == '~';
        std::string Name = Informational ? "~" + std::string(Group) + "." + Key.first.substr(1)
                                         : std::string(Group) + "." + Key.first;

        if (Key.second == TestValue)
        {
            if (HkVerbose)
                Report += "    " + Name + ": " + Key.second + "\n";
            continue;
        }

        if (!Informational)
            Mismatches++;
        if (!Informational || HkVerbose)
        {
            Report += HkFormat("    %s %s:\n", Informational ? "info" : "MISMATCH", Name.c_str());
            Report += "        ref:  " + Key.second + "\n";
            Report += "        test: " + TestValue + "\n";
        }
    }

    return Mismatches;
}

static VOID
HkAddNote(
    _Inout_ std::vector<HK_NOTE>& Notes,
    _In_ const std::string& Key,
    _In_ const std::string& Value,
    _In_ BOOL Bad)
{
    Notes.push_back({ Key, Value, Bad });
}

/* Size of one element of a type, collecting its scalars when Scalars is given */
static UINT
HkWalkType(
    _In_opt_ ID3D11ShaderReflectionType* Type,
    _In_ UINT Offset,
    _In_ BOOL Packed,
    _Inout_opt_ std::vector<HK_SCALAR>* Scalars);

static UINT
HkWalkElement(
    _In_ ID3D11ShaderReflectionType* Type,
    _In_ const D3D11_SHADER_TYPE_DESC* Desc,
    _In_ UINT Offset,
    _In_ BOOL Packed,
    _Inout_opt_ std::vector<HK_SCALAR>* Scalars)
{
    UINT Bytes = (Desc->Type == D3D_SVT_DOUBLE || Desc->Type == D3D_SVT_INT64 || Desc->Type == D3D_SVT_UINT64) ? 8 : 4;
    UINT Lines;
    UINT PerLine;
    UINT LineStride;
    UINT Size = 0;

    switch (Desc->Class)
    {
        case D3D_SVC_SCALAR:
        case D3D_SVC_VECTOR:
            Lines = 1;
            PerLine = Desc->Columns;
            break;
        case D3D_SVC_MATRIX_ROWS:
            Lines = Desc->Rows;
            PerLine = Desc->Columns;
            break;
        case D3D_SVC_MATRIX_COLUMNS:
            Lines = Desc->Columns;
            PerLine = Desc->Rows;
            break;
        case D3D_SVC_STRUCT:
        {
            for (UINT Index = 0; Index < Desc->Members; Index++)
            {
                ID3D11ShaderReflectionType* Member = Type->GetMemberTypeByIndex(Index);
                D3D11_SHADER_TYPE_DESC MemberDesc;
                UINT MemberSize;

                if (Member == nullptr || FAILED(Member->GetDesc(&MemberDesc)))
                    continue;
                MemberSize = HkWalkType(Member, Offset + MemberDesc.Offset, Packed, Scalars);
                Size = std::max(Size, MemberDesc.Offset + MemberSize);
            }
            return Size;
        }
        default:
            return 0;
    }

    LineStride = Packed ? PerLine * Bytes : 16;
    for (UINT Line = 0; Scalars && Line < Lines; Line++)
    {
        for (UINT Component = 0; Component < PerLine; Component++)
            Scalars->push_back({ Offset + Line * LineStride + Component * Bytes, Desc->Type });
    }

    return Lines ? (Lines - 1) * LineStride + PerLine * Bytes : 0;
}

static UINT
HkWalkType(
    _In_opt_ ID3D11ShaderReflectionType* Type,
    _In_ UINT Offset,
    _In_ BOOL Packed,
    _Inout_opt_ std::vector<HK_SCALAR>* Scalars)
{
    D3D11_SHADER_TYPE_DESC Desc;
    UINT Element;
    UINT Stride;
    UINT Count;

    if (Type == nullptr || FAILED(Type->GetDesc(&Desc)))
        return 0;

    Count = Desc.Elements ? Desc.Elements : 1;
    Element = HkWalkElement(Type, &Desc, 0, Packed, nullptr);
    Stride = Packed ? Element : (Element + 15) & ~15u;
    for (UINT Index = 0; Scalars && Index < Count; Index++)
        HkWalkElement(Type, &Desc, Offset + Index * Stride, Packed, Scalars);

    return (Count - 1) * Stride + Element;
}

static HK_KIND
HkScalarKind(
    _In_ D3D_SHADER_VARIABLE_TYPE Type)
{
    switch (Type)
    {
        case D3D_SVT_FLOAT:
        case D3D_SVT_MIN8FLOAT:
        case D3D_SVT_MIN10FLOAT:
        case D3D_SVT_MIN16FLOAT:
        case D3D_SVT_FLOAT16:
            return HkFloat;
        case D3D_SVT_INT:
        case D3D_SVT_MIN12INT:
        case D3D_SVT_MIN16INT:
        case D3D_SVT_INT16:
            return HkSint;
        case D3D_SVT_UINT:
        case D3D_SVT_BOOL:
        case D3D_SVT_UINT8:
        case D3D_SVT_MIN16UINT:
        case D3D_SVT_UINT16:
            return HkUint;
        default:
            return HkRaw;
    }
}

static float
HkPatternFloat(
    _In_ UINT Seed,
    _In_ UINT Index)
{
    return 0.1f + 0.1f * static_cast<float>((Seed * 7 + Index * 3) % 19);
}

/* Writes one scalar of a constant or structured buffer with a value that suits its type */
static VOID
HkWriteScalar(
    _Inout_ std::vector<BYTE>& Bytes,
    _In_ const HK_SCALAR* Scalar,
    _In_ UINT Seed,
    _In_ UINT Index)
{
    BYTE Value[8] = {};
    UINT Size = 4;

    switch (Scalar->Type)
    {
        case D3D_SVT_DOUBLE:
        {
            double Number = HkPatternFloat(Seed, Index);

            memcpy(Value, &Number, sizeof(Number));
            Size = 8;
            break;
        }
        case D3D_SVT_INT64:
        case D3D_SVT_UINT64:
        {
            UINT64 Number = (Seed + Index) % 4;

            memcpy(Value, &Number, sizeof(Number));
            Size = 8;
            break;
        }
        case D3D_SVT_BOOL:
        {
            UINT Number = ((Seed + Index) % 2) ? 0xFFFFFFFF : 0;

            memcpy(Value, &Number, sizeof(Number));
            break;
        }
        default:
        {
            if (HkScalarKind(Scalar->Type) == HkFloat)
            {
                float Number = HkPatternFloat(Seed, Index);

                memcpy(Value, &Number, sizeof(Number));
            }
            else
            {
                UINT Number = (Seed + Index) % 4;

                memcpy(Value, &Number, sizeof(Number));
            }
            break;
        }
    }

    if (static_cast<size_t>(Scalar->Offset) + Size <= Bytes.size())
        memcpy(&Bytes[Scalar->Offset], Value, Size);
}

/* Fills the words of a structured element from its type, or with a mix of floats and small ints */
static VOID
HkElementKinds(
    _In_ ID3D11ShaderReflection* Reflection,
    _In_ const std::string& Name,
    _In_ UINT Stride,
    _Out_ std::vector<HK_SCALAR>* Scalars,
    _Out_ std::vector<BYTE>* Kinds)
{
    ID3D11ShaderReflectionConstantBuffer* Buffer = Reflection->GetConstantBufferByName(Name.c_str());
    D3D11_SHADER_BUFFER_DESC Desc;

    Scalars->clear();
    Kinds->assign((Stride + 3) / 4, static_cast<BYTE>(HkRaw));
    if (Buffer && SUCCEEDED(Buffer->GetDesc(&Desc)) && Desc.Type == D3D_CT_RESOURCE_BIND_INFO && Desc.Variables)
    {
        ID3D11ShaderReflectionVariable* Element = Buffer->GetVariableByIndex(0);

        if (Element)
            HkWalkType(Element->GetType(), 0, TRUE, Scalars);
    }

    for (const auto& Scalar : *Scalars)
    {
        if (Scalar.Offset / 4 < Kinds->size())
            (*Kinds)[Scalar.Offset / 4] = static_cast<BYTE>(HkScalarKind(Scalar.Type));
    }
}

static VOID
HkFillElements(
    _Inout_ std::vector<BYTE>& Bytes,
    _In_ UINT Stride,
    _In_ UINT Count,
    _In_ const std::vector<HK_SCALAR>& Scalars,
    _In_ UINT Seed)
{
    for (UINT Element = 0; Element < Count; Element++)
    {
        std::vector<BYTE> One(Stride);

        if (Scalars.empty())
        {
            for (UINT Word = 0; Word < Stride / 4; Word++)
            {
                UINT Value = (Word % 2) ? (Element + Word + Seed) % 4 : 0;
                float Number = HkPatternFloat(Element + Seed, Word);

                if ((Word % 2) == 0)
                    memcpy(&Value, &Number, sizeof(Value));
                memcpy(&One[Word * 4], &Value, sizeof(Value));
            }
        }
        else
        {
            for (UINT Index = 0; Index < Scalars.size(); Index++)
                HkWriteScalar(One, &Scalars[Index], Element + Seed, Index);
        }

        memcpy(&Bytes[static_cast<size_t>(Element) * Stride], One.data(), Stride);
    }
}

/* Picks a texture or typed buffer format for a reflected return type and component count */
static VOID
HkPickFormat(
    _In_ D3D_RESOURCE_RETURN_TYPE ReturnType,
    _In_ UINT Components,
    _Out_ HK_SHAPE* Shape)
{
    static const DXGI_FORMAT Float[] =
    {
        DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT
    };
    static const DXGI_FORMAT Uint[] = { DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32G32_UINT, DXGI_FORMAT_R32G32B32A32_UINT };
    static const DXGI_FORMAT Sint[] = { DXGI_FORMAT_R32_SINT, DXGI_FORMAT_R32G32_SINT, DXGI_FORMAT_R32G32B32A32_SINT };
    static const DXGI_FORMAT Unorm[] = { DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM };
    static const DXGI_FORMAT Snorm[] = { DXGI_FORMAT_R8_SNORM, DXGI_FORMAT_R8G8_SNORM, DXGI_FORMAT_R8G8B8A8_SNORM };
    UINT Slot = Components <= 1 ? 0 : Components == 2 ? 1 : 2;

    Shape->Channels = Slot == 0 ? 1 : Slot == 1 ? 2 : 4;
    Shape->ChannelBytes = 4;
    Shape->Stride = 0;
    Shape->Append = FALSE;
    switch (ReturnType)
    {
        case D3D_RETURN_TYPE_UINT:
            Shape->Format = Uint[Slot];
            Shape->Kind = HkUint;
            break;
        case D3D_RETURN_TYPE_SINT:
            Shape->Format = Sint[Slot];
            Shape->Kind = HkSint;
            break;
        case D3D_RETURN_TYPE_UNORM:
            Shape->Format = Unorm[Slot];
            Shape->Kind = HkNorm8;
            Shape->ChannelBytes = 1;
            break;
        case D3D_RETURN_TYPE_SNORM:
            Shape->Format = Snorm[Slot];
            Shape->Kind = HkNorm8;
            Shape->ChannelBytes = 1;
            break;
        default:
            Shape->Format = Float[Slot];
            Shape->Kind = HkFloat;
            break;
    }

    Shape->Kinds.assign(Shape->Channels, static_cast<BYTE>(Shape->Kind));
}

/* One texel of the deterministic pattern every texture and typed buffer is filled with */
static VOID
HkTexel(
    _In_ const HK_SHAPE* Shape,
    _In_ UINT X,
    _In_ UINT Y,
    _In_ UINT Z,
    _In_ UINT Mip,
    _In_ UINT Seed,
    _Out_writes_bytes_(Shape->Channels * Shape->ChannelBytes) BYTE* Out)
{
    for (UINT Channel = 0; Channel < Shape->Channels; Channel++)
    {
        if (Shape->Kind == HkNorm8)
        {
            Out[Channel] = static_cast<BYTE>((X * 17 + Y * 29 + Z * 13 + Mip * 41 + Channel * 57 + Seed * 11) & 255);
        }
        else if (Shape->Kind == HkFloat)
        {
            float Value = 0.11f * X + 0.07f * Y + 0.13f * Z + 0.29f * Mip + 0.21f * Channel + 0.17f * Seed;

            Value = 0.05f + 0.9f * (Value - floorf(Value));
            memcpy(Out + Channel * 4, &Value, sizeof(Value));
        }
        else
        {
            UINT Value = (X + 2 * Y + 3 * Z + 5 * Mip + 7 * Channel + Seed) % 16;

            memcpy(Out + Channel * 4, &Value, sizeof(Value));
        }
    }
}

static VOID
HkTexelData(
    _In_ const HK_SHAPE* Shape,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Depth,
    _In_ UINT Mip,
    _In_ UINT Seed,
    _Out_ std::vector<BYTE>* Data)
{
    UINT TexelBytes = Shape->Channels * Shape->ChannelBytes;

    Data->resize(static_cast<size_t>(Width) * Height * Depth * TexelBytes);
    for (UINT Z = 0; Z < Depth; Z++)
    {
        for (UINT Y = 0; Y < Height; Y++)
        {
            for (UINT X = 0; X < Width; X++)
            {
                size_t Offset = ((static_cast<size_t>(Z) * Height + Y) * Width + X) * TexelBytes;

                HkTexel(Shape, X, Y, Z, Mip, Seed, Data->data() + Offset);
            }
        }
    }
}

static UINT
HkComponents(
    _In_ const D3D11_SHADER_INPUT_BIND_DESC* Bind)
{
    return ((Bind->uFlags & D3D_SIF_TEXTURE_COMPONENTS) >> 2) + 1;
}

/* A texture for a Texture* or RWTexture* binding, filled with the texel pattern */
static HRESULT
HkCreateTexture(
    _In_ const D3D11_SHADER_INPUT_BIND_DESC* Bind,
    _In_ BOOL Unordered,
    _In_ UINT Seed,
    _Inout_ HK_BOUND* Bound)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC ViewDesc = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC UavDesc = {};
    std::vector<std::vector<BYTE>> Levels;
    std::vector<D3D11_SUBRESOURCE_DATA> Initial;
    ComPtr<ID3D11Resource> Resource;
    ComPtr<ID3D11ShaderResourceView> View;
    ComPtr<ID3D11UnorderedAccessView> Uav;
    HK_SHAPE* Shape = &Bound->Shape;
    UINT Width = 16;
    UINT Height = 1;
    UINT Depth = 1;
    UINT Slices = 1;
    UINT Mips;
    UINT Samples = 0;
    UINT Misc = 0;
    UINT Dimensions = 2;
    UINT TexelBytes;
    HRESULT hr;

    HkPickFormat(Bind->ReturnType, HkComponents(Bind), Shape);
    TexelBytes = Shape->Channels * Shape->ChannelBytes;

    switch (Bind->Dimension)
    {
        case D3D_SRV_DIMENSION_TEXTURE1D:
            Width = Unordered ? HK_TARGET_SIZE : 16;
            Dimensions = 1;
            break;
        case D3D_SRV_DIMENSION_TEXTURE1DARRAY:
            Width = Unordered ? HK_TARGET_SIZE : 16;
            Slices = Unordered ? 4 : 3;
            Dimensions = 1;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2D:
            Width = Height = Unordered ? HK_TARGET_SIZE : 16;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2DARRAY:
            Width = Height = Unordered ? HK_TARGET_SIZE : 16;
            Slices = Unordered ? 4 : 3;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2DMS:
        case D3D_SRV_DIMENSION_TEXTURE2DMSARRAY:
            Width = Height = 16;
            Slices = Bind->Dimension == D3D_SRV_DIMENSION_TEXTURE2DMSARRAY ? 3 : 1;
            Samples = Bind->NumSamples && Bind->NumSamples <= 32 ? Bind->NumSamples : 4;
            break;
        case D3D_SRV_DIMENSION_TEXTURE3D:
            Width = Height = Unordered ? 16 : 8;
            Depth = Unordered ? 4 : 8;
            Dimensions = 3;
            break;
        case D3D_SRV_DIMENSION_TEXTURECUBE:
            Width = Height = 16;
            Slices = 6;
            Misc = D3D11_RESOURCE_MISC_TEXTURECUBE;
            break;
        case D3D_SRV_DIMENSION_TEXTURECUBEARRAY:
            Width = Height = 16;
            Slices = 12;
            Misc = D3D11_RESOURCE_MISC_TEXTURECUBE;
            break;
        default:
            return E_NOTIMPL;
    }

    Mips = 1;
    if (!Unordered && Samples == 0)
    {
        for (UINT Size = std::max(std::max(Width, Height), Depth); Size > 1; Size >>= 1)
            Mips++;
    }

    if (Samples == 0)
    {
        for (UINT Slice = 0; Slice < Slices; Slice++)
        {
            for (UINT Mip = 0; Mip < Mips; Mip++)
            {
                UINT MipWidth = std::max(Width >> Mip, 1u);
                UINT MipHeight = std::max(Height >> Mip, 1u);
                UINT MipDepth = std::max(Depth >> Mip, 1u);

                Levels.emplace_back();
                HkTexelData(Shape, MipWidth, MipHeight, MipDepth, Mip, Seed + Slice * 3, &Levels.back());
                Initial.push_back({ nullptr, MipWidth * TexelBytes, MipWidth * MipHeight * TexelBytes });
            }
        }
        for (size_t Index = 0; Index < Initial.size(); Index++)
            Initial[Index].pSysMem = Levels[Index].data();
    }

    if (Dimensions == 1)
    {
        D3D11_TEXTURE1D_DESC Desc = {};
        ComPtr<ID3D11Texture1D> Texture;

        Desc.Width = Width;
        Desc.MipLevels = Mips;
        Desc.ArraySize = Slices;
        Desc.Format = Shape->Format;
        Desc.Usage = D3D11_USAGE_DEFAULT;
        Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
        hr = HkDevice->CreateTexture1D(&Desc, Initial.data(), &Texture);
        Resource = Texture;
    }
    else if (Dimensions == 3)
    {
        D3D11_TEXTURE3D_DESC Desc = {};
        ComPtr<ID3D11Texture3D> Texture;

        Desc.Width = Width;
        Desc.Height = Height;
        Desc.Depth = Depth;
        Desc.MipLevels = Mips;
        Desc.Format = Shape->Format;
        Desc.Usage = D3D11_USAGE_DEFAULT;
        Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
        hr = HkDevice->CreateTexture3D(&Desc, Initial.data(), &Texture);
        Resource = Texture;
    }
    else
    {
        D3D11_TEXTURE2D_DESC Desc = {};
        ComPtr<ID3D11Texture2D> Texture;

        Desc.Width = Width;
        Desc.Height = Height;
        Desc.MipLevels = Mips;
        Desc.ArraySize = Slices;
        Desc.Format = Shape->Format;
        Desc.SampleDesc.Count = Samples ? Samples : 1;
        Desc.Usage = D3D11_USAGE_DEFAULT;
        Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
        Desc.MiscFlags = Misc;
        if (Samples)
        {
            UINT Quality = 0;

            if (FAILED(HkDevice->CheckMultisampleQualityLevels(Shape->Format, Samples, &Quality)) || Quality == 0)
                return DXGI_ERROR_UNSUPPORTED;
            Desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
        }
        hr = HkDevice->CreateTexture2D(&Desc, Samples ? nullptr : Initial.data(), &Texture);
        Resource = Texture;

        /* Multisampled content can only be written by the device, so each slice is cleared to its own color */
        if (SUCCEEDED(hr) && Samples)
        {
            for (UINT Slice = 0; Slice < Slices; Slice++)
            {
                D3D11_RENDER_TARGET_VIEW_DESC TargetDesc = {};
                ComPtr<ID3D11RenderTargetView> Target;
                float Color[4];

                TargetDesc.Format = Shape->Format;
                TargetDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
                TargetDesc.Texture2DMSArray.FirstArraySlice = Slice;
                TargetDesc.Texture2DMSArray.ArraySize = 1;
                if (FAILED(HkDevice->CreateRenderTargetView(Resource.Get(), &TargetDesc, &Target)))
                    continue;
                for (UINT Channel = 0; Channel < 4; Channel++)
                {
                    Color[Channel] = Shape->Kind == HkFloat || Shape->Kind == HkNorm8
                                         ? HkPatternFloat(Seed + Slice, Channel) * 0.5f
                                         : static_cast<float>((Seed + Slice + Channel) % 8);
                }
                HkContext->ClearRenderTargetView(Target.Get(), Color);
            }
        }
    }

    if (FAILED(hr))
        return hr;

    if (Unordered)
    {
        UavDesc.Format = Shape->Format;
        switch (Bind->Dimension)
        {
            case D3D_SRV_DIMENSION_TEXTURE1D:
                UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE1D;
                break;
            case D3D_SRV_DIMENSION_TEXTURE1DARRAY:
                UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE1DARRAY;
                UavDesc.Texture1DArray.ArraySize = Slices;
                break;
            case D3D_SRV_DIMENSION_TEXTURE2D:
                UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
                break;
            case D3D_SRV_DIMENSION_TEXTURE2DARRAY:
                UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
                UavDesc.Texture2DArray.ArraySize = Slices;
                break;
            case D3D_SRV_DIMENSION_TEXTURE3D:
                UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
                UavDesc.Texture3D.WSize = Depth;
                break;
            default:
                return E_NOTIMPL;
        }
        hr = HkDevice->CreateUnorderedAccessView(Resource.Get(), &UavDesc, &Uav);
        if (FAILED(hr))
            return hr;
        Bound->Uavs.push_back(Uav);
        Bound->Counters.push_back(0);
        Bound->Objects.push_back(Resource);
        return S_OK;
    }

    ViewDesc.Format = Shape->Format;
    switch (Bind->Dimension)
    {
        case D3D_SRV_DIMENSION_TEXTURE1D:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE1D;
            ViewDesc.Texture1D.MipLevels = Mips;
            break;
        case D3D_SRV_DIMENSION_TEXTURE1DARRAY:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE1DARRAY;
            ViewDesc.Texture1DArray.MipLevels = Mips;
            ViewDesc.Texture1DArray.ArraySize = Slices;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2D:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            ViewDesc.Texture2D.MipLevels = Mips;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2DARRAY:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            ViewDesc.Texture2DArray.MipLevels = Mips;
            ViewDesc.Texture2DArray.ArraySize = Slices;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2DMS:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
            break;
        case D3D_SRV_DIMENSION_TEXTURE2DMSARRAY:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
            ViewDesc.Texture2DMSArray.ArraySize = Slices;
            break;
        case D3D_SRV_DIMENSION_TEXTURE3D:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
            ViewDesc.Texture3D.MipLevels = Mips;
            break;
        case D3D_SRV_DIMENSION_TEXTURECUBE:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            ViewDesc.TextureCube.MipLevels = Mips;
            break;
        default:
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
            ViewDesc.TextureCubeArray.MipLevels = Mips;
            ViewDesc.TextureCubeArray.NumCubes = Slices / 6;
            break;
    }

    hr = HkDevice->CreateShaderResourceView(Resource.Get(), &ViewDesc, &View);
    if (FAILED(hr))
        return hr;
    Bound->Views.push_back(View);
    return S_OK;
}

/* A buffer for typed, structured, raw and tbuffer bindings, as a view or as an unordered view */
static HRESULT
HkCreateBuffer(
    _In_ ID3D11ShaderReflection* Reflection,
    _In_ const D3D11_SHADER_INPUT_BIND_DESC* Bind,
    _In_ UINT Seed,
    _Inout_ HK_BOUND* Bound)
{
    D3D11_BUFFER_DESC Desc = {};
    D3D11_SUBRESOURCE_DATA Initial = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC ViewDesc = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC UavDesc = {};
    std::vector<HK_SCALAR> Scalars;
    std::vector<BYTE> Bytes;
    ComPtr<ID3D11Buffer> Buffer;
    HK_SHAPE* Shape = &Bound->Shape;
    BOOL Unordered = FALSE;
    UINT Elements = HK_BUFFER_ELEMENTS;
    UINT Counter = 0;
    HRESULT hr;

    switch (Bind->Type)
    {
        case D3D_SIT_UAV_RWTYPED:
            Unordered = TRUE;
            [[fallthrough]];
        case D3D_SIT_TEXTURE:
        {
            HkPickFormat(Bind->ReturnType, HkComponents(Bind), Shape);
            Shape->Stride = Shape->Channels * Shape->ChannelBytes;
            Bytes.resize(static_cast<size_t>(Elements) * Shape->Stride);
            for (UINT Element = 0; Element < Elements; Element++)
                HkTexel(Shape, Element, Element / 16, 0, 0, Seed, &Bytes[static_cast<size_t>(Element) * Shape->Stride]);
            Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
            ViewDesc.Format = UavDesc.Format = Shape->Format;
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            ViewDesc.Buffer.NumElements = Elements;
            UavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            UavDesc.Buffer.NumElements = Elements;
            break;
        }
        case D3D_SIT_TBUFFER:
        {
            ID3D11ShaderReflectionConstantBuffer* Constants = Reflection->GetConstantBufferByName(Bind->Name);
            D3D11_SHADER_BUFFER_DESC ConstantsDesc;

            if (Constants == nullptr || FAILED(Constants->GetDesc(&ConstantsDesc)) || ConstantsDesc.Size == 0)
                return E_FAIL;
            Bytes.assign((ConstantsDesc.Size + 15) & ~15u, 0);
            for (UINT Variable = 0; Variable < ConstantsDesc.Variables; Variable++)
            {
                ID3D11ShaderReflectionVariable* Var = Constants->GetVariableByIndex(Variable);
                D3D11_SHADER_VARIABLE_DESC VarDesc;

                if (Var == nullptr || FAILED(Var->GetDesc(&VarDesc)))
                    continue;
                Scalars.clear();
                HkWalkType(Var->GetType(), VarDesc.StartOffset, FALSE, &Scalars);
                for (UINT Index = 0; Index < Scalars.size(); Index++)
                    HkWriteScalar(Bytes, &Scalars[Index], Seed + Variable, Index);
            }
            Elements = static_cast<UINT>(Bytes.size() / 16);
            Shape->Format = DXGI_FORMAT_R32G32B32A32_UINT;
            Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ViewDesc.Format = Shape->Format;
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            ViewDesc.Buffer.NumElements = Elements;
            break;
        }
        case D3D_SIT_UAV_RWSTRUCTURED:
        case D3D_SIT_UAV_APPEND_STRUCTURED:
        case D3D_SIT_UAV_CONSUME_STRUCTURED:
        case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
            Unordered = TRUE;
            [[fallthrough]];
        case D3D_SIT_STRUCTURED:
        {
            Shape->Stride = Bind->NumSamples ? Bind->NumSamples : 4;
            Shape->Channels = Shape->Stride / 4;
            Shape->ChannelBytes = 4;
            Shape->Format = DXGI_FORMAT_UNKNOWN;
            Shape->Kind = HkRaw;
            Shape->Append = Bind->Type == D3D_SIT_UAV_APPEND_STRUCTURED;
            HkElementKinds(Reflection, Bind->Name, Shape->Stride, &Scalars, &Shape->Kinds);
            Bytes.assign(static_cast<size_t>(Elements) * Shape->Stride, 0);
            HkFillElements(Bytes, Shape->Stride, Elements, Scalars, Seed);
            Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
            Desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            Desc.StructureByteStride = Shape->Stride;
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            ViewDesc.Buffer.NumElements = Elements;
            UavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            UavDesc.Buffer.NumElements = Elements;
            if (Bind->Type == D3D_SIT_UAV_APPEND_STRUCTURED || Bind->Type == D3D_SIT_UAV_CONSUME_STRUCTURED)
                UavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
            else if (Bind->Type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER)
                UavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_COUNTER;
            Counter = Bind->Type == D3D_SIT_UAV_CONSUME_STRUCTURED ? Elements : 0;
            break;
        }
        case D3D_SIT_UAV_RWBYTEADDRESS:
            Unordered = TRUE;
            [[fallthrough]];
        case D3D_SIT_BYTEADDRESS:
        {
            Elements = HK_RAW_BYTES / 4;
            Shape->Stride = 16;
            Shape->Channels = 4;
            Shape->ChannelBytes = 4;
            Shape->Format = DXGI_FORMAT_R32_TYPELESS;
            Shape->Kind = HkRaw;
            Shape->Kinds.assign(4, static_cast<BYTE>(HkRaw));
            Bytes.assign(HK_RAW_BYTES, 0);
            HkFillElements(Bytes, 16, HK_RAW_BYTES / 16, Scalars, Seed);
            Desc.BindFlags = Unordered ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_SHADER_RESOURCE;
            Desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
            ViewDesc.Format = UavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            ViewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            ViewDesc.BufferEx.NumElements = Elements;
            ViewDesc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
            UavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            UavDesc.Buffer.NumElements = Elements;
            UavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
            break;
        }
        default:
            return E_NOTIMPL;
    }

    Desc.ByteWidth = static_cast<UINT>(Bytes.size());
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Initial.pSysMem = Bytes.data();
    hr = HkDevice->CreateBuffer(&Desc, &Initial, &Buffer);
    if (FAILED(hr))
        return hr;

    if (Unordered)
    {
        ComPtr<ID3D11UnorderedAccessView> Uav;

        hr = HkDevice->CreateUnorderedAccessView(Buffer.Get(), &UavDesc, &Uav);
        if (FAILED(hr))
            return hr;
        Bound->Uavs.push_back(Uav);
        Bound->Counters.push_back(Counter);
        Bound->Objects.push_back(Buffer);
    }
    else
    {
        ComPtr<ID3D11ShaderResourceView> View;

        hr = HkDevice->CreateShaderResourceView(Buffer.Get(), &ViewDesc, &View);
        if (FAILED(hr))
            return hr;
        Bound->Views.push_back(View);
    }

    return S_OK;
}

static HRESULT
HkCreateConstants(
    _In_ ID3D11ShaderReflection* Reflection,
    _In_ const D3D11_SHADER_INPUT_BIND_DESC* Bind,
    _In_ UINT Seed,
    _Inout_ HK_BOUND* Bound)
{
    ID3D11ShaderReflectionConstantBuffer* Constants = Reflection->GetConstantBufferByName(Bind->Name);
    D3D11_SHADER_BUFFER_DESC Desc;
    D3D11_BUFFER_DESC BufferDesc = {};
    D3D11_SUBRESOURCE_DATA Initial = {};
    std::vector<BYTE> Bytes;
    ComPtr<ID3D11Buffer> Buffer;
    HRESULT hr;

    if (Constants == nullptr || FAILED(Constants->GetDesc(&Desc)))
        return E_FAIL;

    Bytes.assign(std::max((Desc.Size + 15) & ~15u, 16u), 0);
    for (UINT Variable = 0; Variable < Desc.Variables; Variable++)
    {
        ID3D11ShaderReflectionVariable* Var = Constants->GetVariableByIndex(Variable);
        D3D11_SHADER_VARIABLE_DESC VarDesc;
        std::vector<HK_SCALAR> Scalars;

        if (Var == nullptr || FAILED(Var->GetDesc(&VarDesc)))
            continue;
        HkWalkType(Var->GetType(), VarDesc.StartOffset, FALSE, &Scalars);
        for (UINT Index = 0; Index < Scalars.size(); Index++)
        {
            if (Scalars[Index].Offset < VarDesc.StartOffset + VarDesc.Size)
                HkWriteScalar(Bytes, &Scalars[Index], Seed + Variable, Index);
        }
    }

    BufferDesc.ByteWidth = static_cast<UINT>(Bytes.size());
    BufferDesc.Usage = D3D11_USAGE_DEFAULT;
    BufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    Initial.pSysMem = Bytes.data();
    hr = HkDevice->CreateBuffer(&BufferDesc, &Initial, &Buffer);
    if (FAILED(hr))
        return hr;

    Bound->Constants.push_back(Buffer);
    return S_OK;
}

static HRESULT
HkCreateSampler(
    _In_ const D3D11_SHADER_INPUT_BIND_DESC* Bind,
    _In_ UINT Index,
    _Inout_ HK_BOUND* Bound)
{
    D3D11_SAMPLER_DESC Desc = {};
    ComPtr<ID3D11SamplerState> Sampler;
    D3D11_TEXTURE_ADDRESS_MODE Address = (Index % 2) ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
    HRESULT hr;

    if (Bind->uFlags & D3D_SIF_COMPARISON_SAMPLER)
    {
        Desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
        Desc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    }
    else
    {
        Desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        Desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    }
    Desc.AddressU = Desc.AddressV = Desc.AddressW = Address;
    Desc.MaxAnisotropy = 1;
    Desc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = HkDevice->CreateSamplerState(&Desc, &Sampler);
    if (FAILED(hr))
        return hr;

    Bound->Samplers.push_back(Sampler);
    return S_OK;
}

/* Makes every resource the reference reflection binds; the set is rebuilt for each run */
static BOOL
HkCreateBindings(
    _In_ ID3D11ShaderReflection* Reflection,
    _Out_ std::vector<HK_BOUND>* Set,
    _Out_ std::string* Failure)
{
    D3D11_SHADER_DESC Desc;
    UINT Samplers = 0;

    Set->clear();
    if (FAILED(Reflection->GetDesc(&Desc)))
    {
        *Failure = "no reflection desc";
        return FALSE;
    }

    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        D3D11_SHADER_INPUT_BIND_DESC Bind;
        HK_BOUND Bound = {};
        UINT Count;
        HRESULT hr = S_OK;

        if (FAILED(Reflection->GetResourceBindingDesc(Index, &Bind)))
            continue;

        Bound.Name = Bind.Name;
        Bound.Type = Bind.Type;
        Count = std::min(std::max(Bind.BindCount, 1u), 16u);
        Bound.Count = Count;
        for (UINT Element = 0; Element < Count && SUCCEEDED(hr); Element++)
        {
            UINT Seed = Index * 5 + Element;

            switch (Bind.Type)
            {
                case D3D_SIT_CBUFFER:
                    hr = HkCreateConstants(Reflection, &Bind, Seed, &Bound);
                    break;
                case D3D_SIT_SAMPLER:
                    hr = HkCreateSampler(&Bind, Samplers++, &Bound);
                    break;
                case D3D_SIT_TEXTURE:
                    if (Bind.Dimension == D3D_SRV_DIMENSION_BUFFER)
                        hr = HkCreateBuffer(Reflection, &Bind, Seed, &Bound);
                    else
                        hr = HkCreateTexture(&Bind, FALSE, Seed, &Bound);
                    break;
                case D3D_SIT_UAV_RWTYPED:
                    if (Bind.Dimension == D3D_SRV_DIMENSION_BUFFER)
                        hr = HkCreateBuffer(Reflection, &Bind, Seed, &Bound);
                    else
                        hr = HkCreateTexture(&Bind, TRUE, Seed, &Bound);
                    break;
                default:
                    hr = HkCreateBuffer(Reflection, &Bind, Seed, &Bound);
                    break;
            }
        }

        if (FAILED(hr))
        {
            *Failure = HkFormat("resource %s type %d dimension %d not created, %s",
                                Bind.Name,
                                Bind.Type,
                                Bind.Dimension,
                                HkHr(hr).c_str());
            return FALSE;
        }

        Set->push_back(Bound);
    }

    return TRUE;
}

static BOOL
HkIsUav(
    _In_ D3D_SHADER_INPUT_TYPE Type)
{
    return Type == D3D_SIT_UAV_RWTYPED ||
           Type == D3D_SIT_UAV_RWSTRUCTURED ||
           Type == D3D_SIT_UAV_RWBYTEADDRESS ||
           Type == D3D_SIT_UAV_APPEND_STRUCTURED ||
           Type == D3D_SIT_UAV_CONSUME_STRUCTURED ||
           Type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER;
}

static VOID
HkSetConstants(
    _In_ HK_STAGE Stage,
    _In_ UINT Slot,
    _In_ UINT Count,
    _In_reads_(Count) ID3D11Buffer* const* Buffers)
{
    switch (Stage)
    {
        case HkStageVertex:
            HkContext->VSSetConstantBuffers(Slot, Count, Buffers);
            break;
        case HkStagePixel:
            HkContext->PSSetConstantBuffers(Slot, Count, Buffers);
            break;
        case HkStageGeometry:
            HkContext->GSSetConstantBuffers(Slot, Count, Buffers);
            break;
        case HkStageHull:
            HkContext->HSSetConstantBuffers(Slot, Count, Buffers);
            break;
        case HkStageDomain:
            HkContext->DSSetConstantBuffers(Slot, Count, Buffers);
            break;
        default:
            HkContext->CSSetConstantBuffers(Slot, Count, Buffers);
            break;
    }
}

static VOID
HkSetSamplers(
    _In_ HK_STAGE Stage,
    _In_ UINT Slot,
    _In_ UINT Count,
    _In_reads_(Count) ID3D11SamplerState* const* Samplers)
{
    switch (Stage)
    {
        case HkStageVertex:
            HkContext->VSSetSamplers(Slot, Count, Samplers);
            break;
        case HkStagePixel:
            HkContext->PSSetSamplers(Slot, Count, Samplers);
            break;
        case HkStageGeometry:
            HkContext->GSSetSamplers(Slot, Count, Samplers);
            break;
        case HkStageHull:
            HkContext->HSSetSamplers(Slot, Count, Samplers);
            break;
        case HkStageDomain:
            HkContext->DSSetSamplers(Slot, Count, Samplers);
            break;
        default:
            HkContext->CSSetSamplers(Slot, Count, Samplers);
            break;
    }
}

static VOID
HkSetViews(
    _In_ HK_STAGE Stage,
    _In_ UINT Slot,
    _In_ UINT Count,
    _In_reads_(Count) ID3D11ShaderResourceView* const* Views)
{
    switch (Stage)
    {
        case HkStageVertex:
            HkContext->VSSetShaderResources(Slot, Count, Views);
            break;
        case HkStagePixel:
            HkContext->PSSetShaderResources(Slot, Count, Views);
            break;
        case HkStageGeometry:
            HkContext->GSSetShaderResources(Slot, Count, Views);
            break;
        case HkStageHull:
            HkContext->HSSetShaderResources(Slot, Count, Views);
            break;
        case HkStageDomain:
            HkContext->DSSetShaderResources(Slot, Count, Views);
            break;
        default:
            HkContext->CSSetShaderResources(Slot, Count, Views);
            break;
    }
}

/* Binds the set to the slots this shader's own reflection names, so a slot mismatch changes the output */
static VOID
HkBindStage(
    _In_ HK_STAGE Stage,
    _In_ ID3D11ShaderReflection* Own,
    _In_ std::vector<HK_BOUND>& Set,
    _Inout_updates_(HK_UAV_SLOTS) ID3D11UnorderedAccessView** PixelUavs,
    _Inout_updates_(HK_UAV_SLOTS) UINT* PixelCounts)
{
    D3D11_SHADER_DESC Desc;

    if (FAILED(Own->GetDesc(&Desc)))
        return;

    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        D3D11_SHADER_INPUT_BIND_DESC Bind;
        HK_BOUND* Bound = nullptr;
        UINT Count;

        if (FAILED(Own->GetResourceBindingDesc(Index, &Bind)))
            continue;
        for (auto& Entry : Set)
        {
            if (Entry.Name == Bind.Name && Entry.Type == Bind.Type)
            {
                Bound = &Entry;
                break;
            }
        }
        if (Bound == nullptr)
            continue;

        Count = std::min(std::max(Bind.BindCount, 1u), Bound->Count);
        if (Bind.Type == D3D_SIT_CBUFFER)
        {
            std::vector<ID3D11Buffer*> Buffers;

            for (UINT Element = 0; Element < Count && Element < Bound->Constants.size(); Element++)
                Buffers.push_back(Bound->Constants[Element].Get());
            if (Buffers.empty() || Bind.BindPoint + Buffers.size() > D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
                continue;
            HkSetConstants(Stage, Bind.BindPoint, static_cast<UINT>(Buffers.size()), Buffers.data());
        }
        else if (Bind.Type == D3D_SIT_SAMPLER)
        {
            std::vector<ID3D11SamplerState*> Samplers;

            for (UINT Element = 0; Element < Count && Element < Bound->Samplers.size(); Element++)
                Samplers.push_back(Bound->Samplers[Element].Get());
            if (Samplers.empty() || Bind.BindPoint + Samplers.size() > D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT)
                continue;
            HkSetSamplers(Stage, Bind.BindPoint, static_cast<UINT>(Samplers.size()), Samplers.data());
        }
        else if (HkIsUav(Bind.Type))
        {
            std::vector<ID3D11UnorderedAccessView*> Uavs;
            std::vector<UINT> Counts;

            for (UINT Element = 0; Element < Count && Element < Bound->Uavs.size(); Element++)
            {
                Uavs.push_back(Bound->Uavs[Element].Get());
                Counts.push_back(Bound->Counters[Element]);
            }
            if (Uavs.empty() || Bind.BindPoint + Uavs.size() > HK_UAV_SLOTS)
                continue;
            if (Stage == HkStageCompute)
            {
                HkContext->CSSetUnorderedAccessViews(Bind.BindPoint,
                                                     static_cast<UINT>(Uavs.size()),
                                                     Uavs.data(),
                                                     Counts.data());
            }
            else if (Stage == HkStagePixel)
            {
                for (UINT Element = 0; Element < Uavs.size(); Element++)
                {
                    PixelUavs[Bind.BindPoint + Element] = Uavs[Element];
                    PixelCounts[Bind.BindPoint + Element] = Counts[Element];
                }
            }
        }
        else
        {
            std::vector<ID3D11ShaderResourceView*> Views;

            for (UINT Element = 0; Element < Count && Element < Bound->Views.size(); Element++)
                Views.push_back(Bound->Views[Element].Get());
            if (Views.empty() || Bind.BindPoint + Views.size() > D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT)
                continue;
            HkSetViews(Stage, Bind.BindPoint, static_cast<UINT>(Views.size()), Views.data());
        }
    }
}

static VOID
HkStoreWords(
    _In_reads_bytes_(Count * ChannelBytes) const BYTE* Data,
    _In_ UINT Count,
    _In_ UINT ChannelBytes,
    _Inout_ std::vector<UINT>* Words)
{
    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT Value = 0;

        if (ChannelBytes == 1)
            Value = Data[Index];
        else
            memcpy(&Value, Data + Index * 4, sizeof(Value));
        Words->push_back(Value);
    }
}

static BOOL
HkReadBuffer(
    _In_ ID3D11Buffer* Buffer,
    _In_ UINT ChannelBytes,
    _Out_ std::vector<UINT>* Words)
{
    D3D11_BUFFER_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ComPtr<ID3D11Buffer> Staging;

    Words->clear();
    Buffer->GetDesc(&Desc);
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    Desc.StructureByteStride = 0;
    if (FAILED(HkDevice->CreateBuffer(&Desc, nullptr, &Staging)))
        return FALSE;

    HkContext->CopyResource(Staging.Get(), Buffer);
    if (FAILED(HkContext->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
        return FALSE;
    HkStoreWords(static_cast<const BYTE*>(Mapped.pData), Desc.ByteWidth / ChannelBytes, ChannelBytes, Words);
    HkContext->Unmap(Staging.Get(), 0);
    return TRUE;
}

/* Reads mip 0 of every slice of a 1D, 2D or 3D texture into words */
static BOOL
HkReadTexture(
    _In_ ID3D11Resource* Resource,
    _In_ UINT Channels,
    _In_ UINT ChannelBytes,
    _Inout_ HK_OUTPUT* Output)
{
    D3D11_RESOURCE_DIMENSION Dimension;
    ComPtr<ID3D11Resource> Staging;
    UINT Width = 1;
    UINT Height = 1;
    UINT Depth = 1;
    UINT Slices = 1;
    UINT Mips = 1;
    HRESULT hr = E_FAIL;

    Resource->GetType(&Dimension);
    if (Dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D)
    {
        ComPtr<ID3D11Texture1D> Texture;
        ComPtr<ID3D11Texture1D> Copy;
        D3D11_TEXTURE1D_DESC Desc;

        Resource->QueryInterface(IID_PPV_ARGS(&Texture));
        Texture->GetDesc(&Desc);
        Width = Desc.Width;
        Slices = Desc.ArraySize;
        Mips = Desc.MipLevels;
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.BindFlags = 0;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Desc.MiscFlags = 0;
        hr = HkDevice->CreateTexture1D(&Desc, nullptr, &Copy);
        Staging = Copy;
    }
    else if (Dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        ComPtr<ID3D11Texture2D> Texture;
        ComPtr<ID3D11Texture2D> Copy;
        D3D11_TEXTURE2D_DESC Desc;

        Resource->QueryInterface(IID_PPV_ARGS(&Texture));
        Texture->GetDesc(&Desc);
        Width = Desc.Width;
        Height = Desc.Height;
        Slices = Desc.ArraySize;
        Mips = Desc.MipLevels;
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.BindFlags = 0;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Desc.MiscFlags = 0;
        if (Desc.Format == DXGI_FORMAT_R32_TYPELESS)
            Desc.Format = DXGI_FORMAT_R32_FLOAT;
        hr = HkDevice->CreateTexture2D(&Desc, nullptr, &Copy);
        Staging = Copy;
    }
    else if (Dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
    {
        ComPtr<ID3D11Texture3D> Texture;
        ComPtr<ID3D11Texture3D> Copy;
        D3D11_TEXTURE3D_DESC Desc;

        Resource->QueryInterface(IID_PPV_ARGS(&Texture));
        Texture->GetDesc(&Desc);
        Width = Desc.Width;
        Height = Desc.Height;
        Depth = Desc.Depth;
        Mips = Desc.MipLevels;
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.BindFlags = 0;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Desc.MiscFlags = 0;
        hr = HkDevice->CreateTexture3D(&Desc, nullptr, &Copy);
        Staging = Copy;
    }
    if (FAILED(hr))
        return FALSE;

    HkContext->CopyResource(Staging.Get(), Resource);
    Output->Width = Width;
    Output->Height = Height;
    Output->ElementWords = Channels;
    Output->Words.clear();
    for (UINT Slice = 0; Slice < Slices; Slice++)
    {
        D3D11_MAPPED_SUBRESOURCE Mapped;
        UINT Subresource = D3D11CalcSubresource(0, Slice, Mips);

        if (FAILED(HkContext->Map(Staging.Get(), Subresource, D3D11_MAP_READ, 0, &Mapped)))
            return FALSE;
        for (UINT Z = 0; Z < Depth; Z++)
        {
            for (UINT Y = 0; Y < Height; Y++)
            {
                const BYTE* Row = static_cast<const BYTE*>(Mapped.pData) + Z * Mapped.DepthPitch + Y * Mapped.RowPitch;

                HkStoreWords(Row, Width * Channels, ChannelBytes, &Output->Words);
            }
        }
        HkContext->Unmap(Staging.Get(), Subresource);
    }

    return TRUE;
}

/* Orders the appended elements, since append order is up to the device */
static VOID
HkSortElements(
    _Inout_ std::vector<UINT>* Words,
    _In_ UINT ElementWords,
    _In_ UINT Count)
{
    std::vector<std::vector<UINT>> Elements;

    if (ElementWords == 0)
        return;
    Count = std::min(Count, static_cast<UINT>(Words->size() / ElementWords));
    for (UINT Element = 0; Element < Count; Element++)
    {
        Elements.emplace_back(Words->begin() + static_cast<size_t>(Element) * ElementWords,
                              Words->begin() + static_cast<size_t>(Element + 1) * ElementWords);
    }
    std::sort(Elements.begin(), Elements.end());
    for (UINT Element = 0; Element < Count; Element++)
    {
        std::copy(Elements[Element].begin(),
                  Elements[Element].end(),
                  Words->begin() + static_cast<size_t>(Element) * ElementWords);
    }
}

static VOID
HkReadUavs(
    _In_ std::vector<HK_BOUND>& Set,
    _Inout_ HK_RUN* Run)
{
    for (auto& Bound : Set)
    {
        for (UINT Element = 0; Element < Bound.Objects.size(); Element++)
        {
            HK_OUTPUT Output;
            D3D11_RESOURCE_DIMENSION Dimension;
            ID3D11Resource* Resource = Bound.Objects[Element].Get();

            Output.Name = Bound.Count > 1 ? HkFormat("u:%s[%u]", Bound.Name.c_str(), Element) : "u:" + Bound.Name;
            Resource->GetType(&Dimension);
            if (Dimension == D3D11_RESOURCE_DIMENSION_BUFFER)
            {
                ComPtr<ID3D11Buffer> Buffer;

                Resource->QueryInterface(IID_PPV_ARGS(&Buffer));
                if (!HkReadBuffer(Buffer.Get(), Bound.Shape.ChannelBytes, &Output.Words))
                {
                    Run->Failure = "readback of " + Output.Name + " failed";
                    return;
                }
                Output.ElementWords = Bound.Shape.Channels;
                Output.Width = static_cast<UINT>(Output.Words.size() / std::max(Output.ElementWords, 1u));
                Output.Height = 1;

                if (Bound.Shape.Append)
                {
                    D3D11_BUFFER_DESC CountDesc = {};
                    ComPtr<ID3D11Buffer> CountBuffer;
                    std::vector<UINT> Count;
                    HK_OUTPUT CountOutput;

                    CountDesc.ByteWidth = 16;
                    CountDesc.Usage = D3D11_USAGE_DEFAULT;
                    if (SUCCEEDED(HkDevice->CreateBuffer(&CountDesc, nullptr, &CountBuffer)))
                    {
                        HkContext->CopyStructureCount(CountBuffer.Get(), 0, Bound.Uavs[Element].Get());
                        if (HkReadBuffer(CountBuffer.Get(), 4, &Count) && !Count.empty())
                        {
                            HkSortElements(&Output.Words, Output.ElementWords, Count[0]);
                            CountOutput.Name = Output.Name + ".count";
                            CountOutput.Width = 1;
                            CountOutput.Height = 1;
                            CountOutput.ElementWords = 1;
                            CountOutput.Words.push_back(Count[0]);
                            CountOutput.Kinds.push_back(static_cast<BYTE>(HkUint));
                            Run->Outputs.push_back(CountOutput);
                        }
                    }
                }
            }
            else if (!HkReadTexture(Resource, Bound.Shape.Channels, Bound.Shape.ChannelBytes, &Output))
            {
                Run->Failure = "readback of " + Output.Name + " failed";
                return;
            }

            Output.Kinds = Bound.Shape.Kinds;
            Run->Outputs.push_back(Output);
        }
    }
}

static HK_KIND
HkComponentKind(
    _In_ D3D_REGISTER_COMPONENT_TYPE Type)
{
    if (Type == D3D_REGISTER_COMPONENT_UINT32)
        return HkUint;
    if (Type == D3D_REGISTER_COMPONENT_SINT32)
        return HkSint;
    return HkFloat;
}

static PCSTR
HkHlslType(
    _In_ D3D_REGISTER_COMPONENT_TYPE Type)
{
    if (Type == D3D_REGISTER_COMPONENT_UINT32)
        return "uint";
    if (Type == D3D_REGISTER_COMPONENT_SINT32)
        return "int";
    return "float";
}

/* System values the rasterizer supplies or that a vertex shader cannot write */
static BOOL
HkFeederSkips(
    _In_ D3D_NAME Name)
{
    return Name != D3D_NAME_UNDEFINED &&
           Name != D3D_NAME_POSITION &&
           Name != D3D_NAME_CLIP_DISTANCE &&
           Name != D3D_NAME_CULL_DISTANCE;
}

/* Reads the dcl_input_ps lines of the reference disassembly, as the signature does not carry interpolation */
static VOID
HkInputModes(
    _In_ ID3DBlob* Code,
    _Out_ std::vector<HK_MODE>* Modes)
{
    static const struct
    {
        PCSTR Word;
        PCSTR Modifier;
    } Words[] =
    {
        { "constant", "nointerpolation " },
        { "centroid", "centroid " },
        { "noperspective", "noperspective " },
        { "sample", "sample " },
    };
    ComPtr<ID3DBlob> Text;
    std::string All;
    size_t Start = 0;

    Modes->clear();
    if (FAILED(HkRef.Disassemble(Code->GetBufferPointer(), Code->GetBufferSize(), 0, nullptr, &Text)))
        return;

    All.assign(static_cast<const char*>(Text->GetBufferPointer()), Text->GetBufferSize());
    while ((Start = All.find("dcl_input_ps", Start)) != std::string::npos)
    {
        size_t End = All.find('\n', Start);
        size_t Register;
        std::string Line = All.substr(Start, End == std::string::npos ? std::string::npos : End - Start);
        HK_MODE Mode = {};

        Start = End == std::string::npos ? All.size() : End;
        Register = Line.find(" v");
        if (Register == std::string::npos)
            continue;

        Mode.Register = static_cast<UINT>(strtoul(Line.c_str() + Register + 2, nullptr, 10));
        for (size_t Dot = Line.find('.', Register); Dot != std::string::npos && Dot + 1 < Line.size(); Dot++)
        {
            char Letter = Line[Dot + 1];

            if (Letter == 'x')
                Mode.Mask |= 1;
            else if (Letter == 'y')
                Mode.Mask |= 2;
            else if (Letter == 'z')
                Mode.Mask |= 4;
            else if (Letter == 'w')
                Mode.Mask |= 8;
            else
                break;
        }

        for (const auto& Word : Words)
        {
            size_t Found = Line.find(Word.Word);

            if (Found != std::string::npos && Found < Register)
                Mode.Modifiers += Word.Modifier;
        }
        Modes->push_back(Mode);
    }
}

static std::string
HkModifiers(
    _In_ const std::vector<HK_MODE>& Modes,
    _In_ UINT Register,
    _In_ UINT Mask)
{
    for (const auto& Mode : Modes)
    {
        if (Mode.Register == Register && (Mode.Mask & Mask))
            return Mode.Modifiers;
    }

    return "";
}

/*
 * Writes a vertex shader whose outputs land in the registers and components the next stage reads.
 * Gaps are filled with padding outputs and pixel shader interpolation modifiers are repeated, so the
 * packing cannot shift anything.
 */
static BOOL
HkFeederSource(
    _In_ ID3D11ShaderReflection* Consumer,
    _In_ ID3DBlob* ConsumerCode,
    _Out_ std::string* Source,
    _Out_ std::string* Failure)
{
    std::vector<HK_MODE> Modes;
    D3D11_SHADER_DESC Desc;
    std::vector<D3D11_SIGNATURE_PARAMETER_DESC> Params;
    INT Owner[32][4];
    std::string Members;
    std::string Body;
    UINT Registers = 0;
    UINT Member = 0;
    UINT Pads = 0;
    BOOL HavePosition = FALSE;

    memset(Owner, 0xFF, sizeof(Owner));
    HkInputModes(ConsumerCode, &Modes);
    if (FAILED(Consumer->GetDesc(&Desc)))
    {
        *Failure = "no consumer desc";
        return FALSE;
    }

    for (UINT Index = 0; Index < Desc.InputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;

        if (FAILED(Consumer->GetInputParameterDesc(Index, &Param)))
            continue;
        if (HkFeederSkips(Param.SystemValueType) || Param.Mask == 0)
            continue;
        if (Param.Register >= 32)
        {
            *Failure = HkFormat("input %s%u in register %u", Param.SemanticName, Param.SemanticIndex, Param.Register);
            return FALSE;
        }
        for (UINT Component = 0; Component < 4; Component++)
        {
            if (Param.Mask & (1u << Component))
                Owner[Param.Register][Component] = static_cast<INT>(Params.size());
        }
        Registers = std::max(Registers, Param.Register + 1);
        HavePosition = HavePosition || Param.SystemValueType == D3D_NAME_POSITION;
        Params.push_back(Param);
    }

    Body += "    uint Cell = Id / 6;\n";
    Body += HkFormat("    uint2 Grid = uint2(Cell %% %u, Cell / %u);\n", HK_GRID, HK_GRID);
    Body += HkFormat("    float2 Uv = (float2(Grid) + HkCorner[Id %% 6]) / %u.0;\n", HK_GRID);

    for (UINT Register = 0; Register < Registers; Register++)
    {
        UINT Component = 0;
        PCSTR PadType = "float";
        std::string PadModifiers;

        for (UINT Slot = 0; Slot < 4; Slot++)
        {
            if (Owner[Register][Slot] >= 0)
            {
                PadType = HkHlslType(Params[Owner[Register][Slot]].ComponentType);
                PadModifiers = HkModifiers(Modes, Register, Params[Owner[Register][Slot]].Mask);
                break;
            }
        }

        while (Component < 4)
        {
            INT Index = Owner[Register][Component];
            UINT Count;

            if (Index < 0)
            {
                for (Count = 0; Component + Count < 4 && Owner[Register][Component + Count] < 0; Count++)
                    ;
                Members += HkFormat("    %s%s%s M%u : HKPAD%u;\n", PadModifiers.c_str(), PadType,
                                    Count > 1 ? HkFormat("%u", Count).c_str() : "", Member, Pads++);
                Body += HkFormat("    Out.M%u = 0;\n", Member);
            }
            else
            {
                const D3D11_SIGNATURE_PARAMETER_DESC* Param = &Params[Index];
                std::string Value;
                PCSTR Type = HkHlslType(Param->ComponentType);

                Count = HkBitCount(Param->Mask);
                if (Param->SystemValueType == D3D_NAME_POSITION)
                {
                    Members += HkFormat("    float4 M%u : SV_Position;\n", Member);
                    Value = "float4(Uv.x * 2.0 - 1.0, 1.0 - Uv.y * 2.0, 0.25 + 0.5 * Uv.x, 1.0)";
                }
                else
                {
                    PCSTR Name = Param->SystemValueType == D3D_NAME_CLIP_DISTANCE ? "SV_ClipDistance" :
                                 Param->SystemValueType == D3D_NAME_CULL_DISTANCE ? "SV_CullDistance" :
                                 Param->SemanticName;

                    Members += HkFormat("    %s%s%s M%u : %s%u;\n",
                                        HkModifiers(Modes, Register, Param->Mask).c_str(),
                                        Type,
                                        Count > 1 ? HkFormat("%u", Count).c_str() : "",
                                        Member,
                                        Name,
                                        Param->SemanticIndex);
                    Value = HkFormat("%s%u(", Type, Count);
                    for (UINT Part = 0; Part < Count; Part++)
                    {
                        if (Part)
                            Value += ", ";
                        if (Param->ComponentType == D3D_REGISTER_COMPONENT_UINT32 ||
                            Param->ComponentType == D3D_REGISTER_COMPONENT_SINT32)
                        {
                            Value += HkFormat("%s((Grid.x * %uu + Grid.y * %uu + %uu) %% 8u)",
                                              Type,
                                              1 + (Member + Part) % 3,
                                              1 + (Member * 2 + Part) % 3,
                                              Part);
                        }
                        else
                        {
                            Value += HkFormat("Uv.x * %.4f + Uv.y * %.4f + %.4f",
                                              0.25 + 0.125 * ((Member * 5 + Part * 3) % 7),
                                              0.2 + 0.1 * ((Member * 3 + Part * 5) % 5),
                                              0.05 * ((Member + Part) % 4 + 1));
                        }
                    }
                    Value += ")";
                }
                Body += HkFormat("    Out.M%u = %s;\n", Member, Value.c_str());
            }

            Member++;
            Component += Count;
        }
    }

    if (!HavePosition)
    {
        Members += HkFormat("    float4 M%u : SV_Position;\n", Member);
        Body += HkFormat("    Out.M%u = float4(Uv.x * 2.0 - 1.0, 1.0 - Uv.y * 2.0, 0.5, 1.0);\n", Member);
    }

    *Source = "struct HkOut\n{\n" + Members + "};\n";
    *Source += "static const float2 HkCorner[6] =\n"
               "    { float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1) };\n";
    *Source += "HkOut main(uint Id : SV_VertexID)\n{\n    HkOut Out;\n" + Body + "    return Out;\n}\n";
    return TRUE;
}

/* Builds the feeder with the reference compiler and checks its outputs line up with the next stage */
static BOOL
HkBuildFeeder(
    _In_ ID3D11ShaderReflection* Consumer,
    _In_ ID3DBlob* ConsumerCode,
    _Out_ ComPtr<ID3DBlob>* Feeder,
    _Out_ std::string* Failure)
{
    ComPtr<ID3DBlob> Errors;
    ComPtr<ID3D11ShaderReflection> Reflection;
    D3D11_SHADER_DESC Desc;
    D3D11_SHADER_DESC FeederDesc;
    std::string Source;
    HRESULT hr;

    if (!HkFeederSource(Consumer, ConsumerCode, &Source, Failure))
        return FALSE;

    hr = HkFeederCompile(Source.data(), Source.size(), "hlslcheck_feeder", nullptr, nullptr, "main",
                       HkLevel >= D3D_FEATURE_LEVEL_11_0 ? "vs_5_0" : "vs_4_0", 0, 0,
                       Feeder->ReleaseAndGetAddressOf(), &Errors);
    if (FAILED(hr))
    {
        *Failure = "feeder vertex shader did not compile, " + HkHr(hr) + " " + HkBlobText(Errors.Get());
        return FALSE;
    }

    hr = HkReflect(Feeder->Get(), &Reflection);
    if (FAILED(hr) || FAILED(Reflection->GetDesc(&FeederDesc)) || FAILED(Consumer->GetDesc(&Desc)))
    {
        *Failure = "feeder vertex shader has no reflection";
        return FALSE;
    }

    for (UINT Index = 0; Index < Desc.InputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;
        BOOL Found = FALSE;

        if (FAILED(Consumer->GetInputParameterDesc(Index, &Param)))
            continue;
        if (HkFeederSkips(Param.SystemValueType) || Param.Mask == 0)
            continue;
        for (UINT Output = 0; Output < FeederDesc.OutputParameters && !Found; Output++)
        {
            D3D11_SIGNATURE_PARAMETER_DESC Out;

            if (FAILED(Reflection->GetOutputParameterDesc(Output, &Out)))
                continue;
            if (_stricmp(Out.SemanticName, Param.SemanticName) != 0 || Out.SemanticIndex != Param.SemanticIndex)
                continue;
            Found = TRUE;
            if (Out.Register != Param.Register || Out.Mask != Param.Mask)
            {
                *Failure = HkFormat("feeder output %s%u is register %u mask %X, "
                                    "the next stage reads register %u mask %X",
                                    Param.SemanticName,
                                    Param.SemanticIndex,
                                    Out.Register,
                                    Out.Mask,
                                    Param.Register,
                                    Param.Mask);
                return FALSE;
            }
        }
        if (!Found)
        {
            *Failure = HkFormat("feeder has no output %s%u", Param.SemanticName, Param.SemanticIndex);
            return FALSE;
        }
    }

    return TRUE;
}

static VOID
HkSetCommonState(
    _In_ BOOL DepthWrite)
{
    D3D11_RASTERIZER_DESC RasterDesc = {};
    D3D11_DEPTH_STENCIL_DESC DepthDesc = {};
    ComPtr<ID3D11RasterizerState> Raster;
    ComPtr<ID3D11DepthStencilState> DepthState;
    D3D11_VIEWPORT Viewport = { 0.0f, 0.0f, HK_TARGET_SIZE, HK_TARGET_SIZE, 0.0f, 1.0f };

    RasterDesc.FillMode = D3D11_FILL_SOLID;
    RasterDesc.CullMode = D3D11_CULL_NONE;
    RasterDesc.DepthClipEnable = TRUE;
    if (SUCCEEDED(HkDevice->CreateRasterizerState(&RasterDesc, &Raster)))
        HkContext->RSSetState(Raster.Get());

    DepthDesc.DepthEnable = DepthWrite;
    DepthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    DepthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (SUCCEEDED(HkDevice->CreateDepthStencilState(&DepthDesc, &DepthState)))
        HkContext->OMSetDepthStencilState(DepthState.Get(), 0);

    HkContext->RSSetViewports(1, &Viewport);
}

/* Draws a grid of quads covering the targets with the feeder and this pixel shader */
static VOID
HkRunPixel(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_ ID3D11ShaderReflection* Ref,
    _In_ ID3DBlob* Feeder,
    _Out_ HK_RUN* Run)
{
    ComPtr<ID3D11PixelShader> Shader;
    ComPtr<ID3D11VertexShader> Vertex;
    ComPtr<ID3D11Texture2D> Targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11RenderTargetView> TargetViews[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    D3D11_SIGNATURE_PARAMETER_DESC TargetParams[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11Texture2D> DepthTexture;
    ComPtr<ID3D11DepthStencilView> DepthView;
    ID3D11RenderTargetView* Views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11UnorderedAccessView* Uavs[HK_UAV_SLOTS] = {};
    UINT Counts[HK_UAV_SLOTS] = {};
    std::vector<HK_BOUND> Set;
    D3D11_SHADER_DESC Desc;
    UINT TargetCount = 0;
    UINT UavFirst = HK_UAV_SLOTS;
    UINT UavEnd = 0;
    BOOL Depth = FALSE;
    HRESULT hr;

    ComPtr<ID3D11ClassLinkage> Linkage;
    std::vector<ComPtr<ID3D11ClassInstance>> Instances;
    std::vector<ID3D11ClassInstance*> Bound;

    if (Own->GetNumInterfaceSlots() != 0 && FAILED(HkDevice->CreateClassLinkage(&Linkage)))
    {
        Run->Failure = "CreateClassLinkage failed";
        return;
    }
    Run->CreateResult = HkDevice->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), Linkage.Get(), &Shader);
    if (FAILED(Run->CreateResult))
        return;

    /* Each run of slots takes its classes in turn, by name so both compilers get the same choice */
    if (Linkage != nullptr)
    {
        HK_LINKAGE Info;

        if (!HkReadLinkage(Code, &Info))
        {
            Run->Failure = "no IFCE chunk";
            return;
        }
        for (const auto& Slots : Info.Slots)
        {
            std::vector<std::string> Names;

            for (UINT Class : Slots.second)
                Names.push_back(Class < Info.Types.size() ? Info.Types[Class] : std::string());
            std::sort(Names.begin(), Names.end());
            for (UINT Slot = 0; Slot < Slots.first; Slot++)
            {
                ComPtr<ID3D11ClassInstance> Instance;
                std::string Name = Names.empty() ? std::string() : Names[(HkClassChoice + Slot) % Names.size()];
                HRESULT Made = E_FAIL;

                for (const auto& Known : Info.Instances)
                {
                    if (Known.second < Info.Types.size() && Info.Types[Known.second] == Name && FAILED(Made))
                        Made = Linkage->GetClassInstance(Known.first.c_str(), 0, &Instance);
                }
                if (FAILED(Made) && !Name.empty())
                    Made = Linkage->CreateClassInstance(Name.c_str(), 0, 0, 0, 0, &Instance);
                if (FAILED(Made))
                {
                    Run->Failure = "no class instance for " + Name;
                    return;
                }
                Instances.push_back(Instance);
            }
        }
        for (const ComPtr<ID3D11ClassInstance>& Instance : Instances)
            Bound.push_back(Instance.Get());
    }
    hr = HkDevice->CreateVertexShader(Feeder->GetBufferPointer(), Feeder->GetBufferSize(), nullptr, &Vertex);
    if (FAILED(hr))
    {
        Run->Failure = "feeder CreateVertexShader " + HkHr(hr);
        return;
    }
    if (!HkCreateBindings(Ref, &Set, &Run->Failure))
        return;

    Ref->GetDesc(&Desc);
    ZeroMemory(TargetParams, sizeof(TargetParams));
    for (UINT Index = 0; Index < Desc.OutputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;

        if (FAILED(Ref->GetOutputParameterDesc(Index, &Param)))
            continue;
        if (Param.SystemValueType == D3D_NAME_TARGET && Param.SemanticIndex < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT)
        {
            D3D11_TEXTURE2D_DESC TextureDesc = {};
            UINT Slot = Param.SemanticIndex;
            float Clear[4] = { 0.25f, 0.5f, 0.75f, 1.0f };

            TextureDesc.Width = TextureDesc.Height = HK_TARGET_SIZE;
            TextureDesc.MipLevels = TextureDesc.ArraySize = 1;
            TextureDesc.Format = Param.ComponentType == D3D_REGISTER_COMPONENT_UINT32 ? DXGI_FORMAT_R32G32B32A32_UINT :
                                 Param.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? DXGI_FORMAT_R32G32B32A32_SINT :
                                 DXGI_FORMAT_R32G32B32A32_FLOAT;
            TextureDesc.SampleDesc.Count = 1;
            TextureDesc.Usage = D3D11_USAGE_DEFAULT;
            TextureDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            hr = HkDevice->CreateTexture2D(&TextureDesc, nullptr, &Targets[Slot]);
            if (SUCCEEDED(hr))
                hr = HkDevice->CreateRenderTargetView(Targets[Slot].Get(), nullptr, &TargetViews[Slot]);
            if (FAILED(hr))
            {
                Run->Failure = HkFormat("render target %u not created, %s", Slot, HkHr(hr).c_str());
                return;
            }
            if (Param.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32)
                Clear[0] = Clear[1] = Clear[2] = Clear[3] = 7.0f;
            HkContext->ClearRenderTargetView(TargetViews[Slot].Get(), Clear);
            Views[Slot] = TargetViews[Slot].Get();
            TargetParams[Slot] = Param;
            TargetCount = std::max(TargetCount, Slot + 1);
        }
        else if (Param.SystemValueType == D3D_NAME_DEPTH ||
                 Param.SystemValueType == D3D_NAME_DEPTH_GREATER_EQUAL ||
                 Param.SystemValueType == D3D_NAME_DEPTH_LESS_EQUAL)
        {
            Depth = TRUE;
        }
    }

    if (Depth)
    {
        D3D11_TEXTURE2D_DESC TextureDesc = {};
        D3D11_DEPTH_STENCIL_VIEW_DESC ViewDesc = {};

        TextureDesc.Width = TextureDesc.Height = HK_TARGET_SIZE;
        TextureDesc.MipLevels = TextureDesc.ArraySize = 1;
        TextureDesc.Format = DXGI_FORMAT_R32_TYPELESS;
        TextureDesc.SampleDesc.Count = 1;
        TextureDesc.Usage = D3D11_USAGE_DEFAULT;
        TextureDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
        ViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        hr = HkDevice->CreateTexture2D(&TextureDesc, nullptr, &DepthTexture);
        if (SUCCEEDED(hr))
            hr = HkDevice->CreateDepthStencilView(DepthTexture.Get(), &ViewDesc, &DepthView);
        if (FAILED(hr))
        {
            Run->Failure = "depth buffer not created, " + HkHr(hr);
            return;
        }
        HkContext->ClearDepthStencilView(DepthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    }

    HkSetCommonState(Depth);
    HkBindStage(HkStagePixel, Own, Set, Uavs, Counts);
    for (UINT Slot = 0; Slot < HK_UAV_SLOTS; Slot++)
    {
        if (Uavs[Slot])
        {
            UavFirst = std::min(UavFirst, Slot);
            UavEnd = Slot + 1;
        }
    }

    if (UavEnd)
    {
        HkContext->OMSetRenderTargetsAndUnorderedAccessViews(TargetCount,
                                                             Views,
                                                             DepthView.Get(),
                                                             UavFirst,
                                                             UavEnd - UavFirst,
                                                             Uavs + UavFirst,
                                                             Counts + UavFirst);
    }
    else
    {
        HkContext->OMSetRenderTargets(TargetCount, Views, DepthView.Get());
    }

    HkContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    HkContext->VSSetShader(Vertex.Get(), nullptr, 0);
    HkContext->PSSetShader(Shader.Get(), Bound.empty() ? nullptr : Bound.data(), (UINT)Bound.size());
    HkContext->Draw(HK_GRID * HK_GRID * 6, 0);
    HkContext->ClearState();

    for (UINT Slot = 0; Slot < TargetCount; Slot++)
    {
        HK_OUTPUT Output;

        if (Targets[Slot] == nullptr)
            continue;
        Output.Name = HkFormat("rt%u", Slot);
        if (!HkReadTexture(Targets[Slot].Get(), 4, 4, &Output))
        {
            Run->Failure = "readback of " + Output.Name + " failed";
            return;
        }
        for (UINT Channel = 0; Channel < 4; Channel++)
        {
            Output.Kinds.push_back(static_cast<BYTE>((TargetParams[Slot].Mask & (1u << Channel))
                                                     ? HkComponentKind(TargetParams[Slot].ComponentType)
                                                     : HkIgnore));
        }
        Run->Outputs.push_back(Output);
    }

    if (Depth)
    {
        HK_OUTPUT Output;

        Output.Name = "depth";
        if (!HkReadTexture(DepthTexture.Get(), 1, 4, &Output))
        {
            Run->Failure = "readback of depth failed";
            return;
        }
        Output.Kinds.push_back(static_cast<BYTE>(HkFloat));
        Run->Outputs.push_back(Output);
    }

    HkReadUavs(Set, Run);
}

/* A stream output shader for Code with one entry per stream 0 output of the reference signature */
static BOOL
HkCreateCapture(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Ref,
    _In_ UINT Vertices,
    _Out_ HK_CAPTURE* Capture,
    _Out_ std::string* Failure)
{
    std::vector<D3D11_SO_DECLARATION_ENTRY> Entries;
    std::vector<std::string> Names;
    std::vector<BYTE> Zero;
    D3D11_BUFFER_DESC BufferDesc = {};
    D3D11_SUBRESOURCE_DATA Initial = {};
    D3D11_QUERY_DESC QueryDesc = {};
    D3D11_SHADER_DESC Desc;
    HRESULT hr;

    Capture->Stride = 0;
    Capture->Vertices = Vertices;
    Capture->Kinds.clear();
    Ref->GetDesc(&Desc);
    Names.reserve(Desc.OutputParameters);
    for (UINT Index = 0; Index < Desc.OutputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;
        D3D11_SO_DECLARATION_ENTRY Entry = {};

        if (FAILED(Ref->GetOutputParameterDesc(Index, &Param)) || Param.Mask == 0 || Param.Stream != 0)
            continue;
        Names.push_back(Param.SemanticName);
        Entry.SemanticName = Names.back().c_str();
        Entry.SemanticIndex = Param.SemanticIndex;
        Entry.ComponentCount = static_cast<BYTE>(HkBitCount(Param.Mask));
        Entries.push_back(Entry);
        Capture->Stride += Entry.ComponentCount * 4;
        for (UINT Component = 0; Component < Entry.ComponentCount; Component++)
            Capture->Kinds.push_back(static_cast<BYTE>(HkComponentKind(Param.ComponentType)));
    }
    if (Entries.empty())
    {
        *Failure = "no outputs to capture";
        return FALSE;
    }

    hr = HkDevice->CreateGeometryShaderWithStreamOutput(Code->GetBufferPointer(),
                                                        Code->GetBufferSize(),
                                                        Entries.data(),
                                                        static_cast<UINT>(Entries.size()),
                                                        &Capture->Stride,
                                                        1,
                                                        HkLevel >= D3D_FEATURE_LEVEL_11_0 ? D3D11_SO_NO_RASTERIZED_STREAM : 0,
                                                        nullptr,
                                                        &Capture->Shader);
    if (FAILED(hr))
    {
        *Failure = "CreateGeometryShaderWithStreamOutput " + HkHr(hr);
        return FALSE;
    }

    /* Zeroed, so what lies past the written vertices is the same in both runs */
    Zero.assign(static_cast<size_t>(Capture->Stride) * Vertices, 0);
    Initial.pSysMem = Zero.data();
    BufferDesc.ByteWidth = Capture->Stride * Vertices;
    BufferDesc.Usage = D3D11_USAGE_DEFAULT;
    BufferDesc.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    hr = HkDevice->CreateBuffer(&BufferDesc, &Initial, &Capture->Stream);
    if (FAILED(hr))
    {
        *Failure = "stream output buffer " + HkHr(hr);
        return FALSE;
    }

    /* Without the query only the buffer is compared */
    QueryDesc.Query = HkLevel >= D3D_FEATURE_LEVEL_11_0 ? D3D11_QUERY_SO_STATISTICS_STREAM0 : D3D11_QUERY_SO_STATISTICS;
    HkDevice->CreateQuery(&QueryDesc, &Capture->Query);
    return TRUE;
}

static VOID
HkBeginCapture(
    _In_ HK_CAPTURE* Capture)
{
    UINT Offset = 0;

    HkContext->SOSetTargets(1, Capture->Stream.GetAddressOf(), &Offset);
    HkContext->GSSetShader(Capture->Shader.Get(), nullptr, 0);
    if (Capture->Query)
        HkContext->Begin(Capture->Query.Get());
}

/* Ends the draw and reads the captured vertices and primitive counts into the run */
static VOID
HkEndCapture(
    _In_ HK_CAPTURE* Capture,
    _Inout_ HK_RUN* Run)
{
    D3D11_QUERY_DATA_SO_STATISTICS Statistics = {};
    HK_OUTPUT Output;
    HRESULT hr = S_FALSE;

    if (Capture->Query)
        HkContext->End(Capture->Query.Get());
    HkContext->ClearState();

    Output.Name = "so";
    Output.ElementWords = Capture->Stride / 4;
    Output.Width = Capture->Vertices;
    Output.Height = 1;
    Output.Kinds = Capture->Kinds;
    if (!HkReadBuffer(Capture->Stream.Get(), 4, &Output.Words))
    {
        Run->Failure = "readback of the stream output failed";
        return;
    }
    Run->Outputs.push_back(Output);

    if (Capture->Query == nullptr)
        return;
    for (UINT Attempt = 0; Attempt < 1000000 && hr == S_FALSE; Attempt++)
    {
        hr = HkContext->GetData(Capture->Query.Get(), &Statistics, sizeof(Statistics), 0);
        if (hr == S_FALSE)
            SwitchToThread();
    }
    if (hr != S_OK)
    {
        Run->Failure = "stream output statistics " + HkHr(hr);
        return;
    }

    Output = HK_OUTPUT();
    Output.Name = "so.primitives";
    Output.ElementWords = 2;
    Output.Width = 1;
    Output.Height = 1;
    Output.Words.push_back(static_cast<UINT>(Statistics.NumPrimitivesWritten));
    Output.Words.push_back(static_cast<UINT>(Statistics.PrimitivesStorageNeeded));
    Output.Kinds.assign(2, static_cast<BYTE>(HkUint));
    Run->Outputs.push_back(Output);
}

/* Feeds points built from the input signature and captures every output with stream output */
static VOID
HkRunVertex(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_ ID3D11ShaderReflection* Ref,
    _Out_ HK_RUN* Run)
{
    static const DXGI_FORMAT Formats[3][4] =
    {
        { DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT },
        { DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32G32_UINT, DXGI_FORMAT_R32G32B32_UINT, DXGI_FORMAT_R32G32B32A32_UINT },
        { DXGI_FORMAT_R32_SINT, DXGI_FORMAT_R32G32_SINT, DXGI_FORMAT_R32G32B32_SINT, DXGI_FORMAT_R32G32B32A32_SINT },
    };
    ComPtr<ID3D11VertexShader> Shader;
    ComPtr<ID3D11InputLayout> Layout;
    ComPtr<ID3D11Buffer> Vertices;
    std::vector<D3D11_INPUT_ELEMENT_DESC> Elements;
    std::vector<std::string> Names;
    std::vector<BYTE> Kinds;
    std::vector<UINT> Data;
    std::vector<HK_BOUND> Set;
    ID3D11UnorderedAccessView* Uavs[HK_UAV_SLOTS] = {};
    UINT Counts[HK_UAV_SLOTS] = {};
    D3D11_SHADER_DESC Desc;
    HK_CAPTURE Capture;
    UINT VertexStride;
    HRESULT hr;

    Run->CreateResult = HkDevice->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), nullptr, &Shader);
    if (FAILED(Run->CreateResult))
        return;
    if (!HkCreateBindings(Ref, &Set, &Run->Failure))
        return;

    Ref->GetDesc(&Desc);
    Names.reserve(Desc.InputParameters);
    for (UINT Index = 0; Index < Desc.InputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;
        D3D11_INPUT_ELEMENT_DESC Element = {};
        UINT Components;

        if (FAILED(Ref->GetInputParameterDesc(Index, &Param)) || Param.SystemValueType != D3D_NAME_UNDEFINED)
            continue;
        Components = Param.Mask ? HkHighestBit(Param.Mask) + 1 : 4;
        Names.push_back(Param.SemanticName);
        Element.SemanticName = Names.back().c_str();
        Element.SemanticIndex = Param.SemanticIndex;
        Element.Format = Formats[Param.ComponentType == D3D_REGISTER_COMPONENT_UINT32 ? 1 :
                                 Param.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? 2 : 0][Components - 1];
        Element.AlignedByteOffset = static_cast<UINT>(Elements.size()) * 16;
        Element.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
        Elements.push_back(Element);
        Kinds.push_back(static_cast<BYTE>(HkComponentKind(Param.ComponentType)));
    }

    VertexStride = static_cast<UINT>(Elements.size()) * 16;
    for (UINT Vertex = 0; Vertex < HK_VERTICES; Vertex++)
    {
        for (UINT Element = 0; Element < Elements.size(); Element++)
        {
            for (UINT Component = 0; Component < 4; Component++)
            {
                UINT Value;

                if (Kinds[Element] == HkFloat)
                {
                    float Number = static_cast<float>((Vertex * 7 + Element * 3 + Component * 5) % 23) / 11.0f - 1.0f;

                    memcpy(&Value, &Number, sizeof(Value));
                }
                else
                {
                    Value = (Vertex + Element + Component) % 16;
                }
                Data.push_back(Value);
            }
        }
    }

    if (!Elements.empty())
    {
        D3D11_BUFFER_DESC BufferDesc = {};
        D3D11_SUBRESOURCE_DATA Initial = {};

        hr = HkDevice->CreateInputLayout(Elements.data(), static_cast<UINT>(Elements.size()), Code->GetBufferPointer(),
                                         Code->GetBufferSize(), &Layout);
        if (FAILED(hr))
        {
            Run->Failure = "CreateInputLayout " + HkHr(hr);
            return;
        }
        BufferDesc.ByteWidth = static_cast<UINT>(Data.size() * sizeof(UINT));
        BufferDesc.Usage = D3D11_USAGE_DEFAULT;
        BufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        Initial.pSysMem = Data.data();
        hr = HkDevice->CreateBuffer(&BufferDesc, &Initial, &Vertices);
        if (FAILED(hr))
        {
            Run->Failure = "vertex buffer " + HkHr(hr);
            return;
        }
    }

    if (!HkCreateCapture(Code, Ref, HK_VERTICES * HK_INSTANCES, &Capture, &Run->Failure))
        return;

    HkSetCommonState(FALSE);
    HkBindStage(HkStageVertex, Own, Set, Uavs, Counts);
    HkContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    HkContext->IASetInputLayout(Layout.Get());
    if (Vertices)
    {
        ID3D11Buffer* Buffer = Vertices.Get();
        UINT Zero = 0;

        HkContext->IASetVertexBuffers(0, 1, &Buffer, &VertexStride, &Zero);
    }
    HkContext->VSSetShader(Shader.Get(), nullptr, 0);
    HkBeginCapture(&Capture);
    HkContext->DrawInstanced(HK_VERTICES, HK_INSTANCES, 0, 0);
    HkEndCapture(&Capture, Run);
}

static BOOL
HkGeometryTopology(
    _In_ D3D_PRIMITIVE Primitive,
    _Out_ D3D11_PRIMITIVE_TOPOLOGY* Topology,
    _Out_ UINT* PerPrimitive)
{
    switch (Primitive)
    {
        case D3D_PRIMITIVE_POINT:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
            *PerPrimitive = 1;
            return TRUE;
        case D3D_PRIMITIVE_LINE:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
            *PerPrimitive = 2;
            return TRUE;
        case D3D_PRIMITIVE_TRIANGLE:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            *PerPrimitive = 3;
            return TRUE;
        case D3D_PRIMITIVE_LINE_ADJ:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
            *PerPrimitive = 4;
            return TRUE;
        case D3D_PRIMITIVE_TRIANGLE_ADJ:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;
            *PerPrimitive = 6;
            return TRUE;
        default:
            *Topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
            *PerPrimitive = 0;
            return FALSE;
    }
}

/* Draws feeder vertices as the primitive the geometry shader takes and captures what it emits */
static VOID
HkRunGeometry(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_ ID3D11ShaderReflection* Ref,
    _In_ ID3DBlob* Feeder,
    _Out_ HK_RUN* Run)
{
    ComPtr<ID3D11GeometryShader> Shader;
    ComPtr<ID3D11VertexShader> Vertex;
    std::vector<HK_BOUND> Set;
    ID3D11UnorderedAccessView* Uavs[HK_UAV_SLOTS] = {};
    UINT Counts[HK_UAV_SLOTS] = {};
    D3D11_PRIMITIVE_TOPOLOGY Topology;
    D3D11_SHADER_DESC Desc;
    HK_CAPTURE Capture;
    UINT PerPrimitive;
    UINT Emitted;
    HRESULT hr;

    Run->CreateResult = HkDevice->CreateGeometryShader(Code->GetBufferPointer(), Code->GetBufferSize(), nullptr, &Shader);
    if (FAILED(Run->CreateResult))
        return;
    hr = HkDevice->CreateVertexShader(Feeder->GetBufferPointer(), Feeder->GetBufferSize(), nullptr, &Vertex);
    if (FAILED(hr))
    {
        Run->Failure = "feeder CreateVertexShader " + HkHr(hr);
        return;
    }
    if (!HkGeometryTopology(Ref->GetGSInputPrimitive(), &Topology, &PerPrimitive))
    {
        Run->Failure = HkFormat("input primitive %d is not drawn", Ref->GetGSInputPrimitive());
        return;
    }
    if (!HkCreateBindings(Ref, &Set, &Run->Failure))
        return;

    /* A strip of n vertices is written out as a list of up to 3n */
    Ref->GetDesc(&Desc);
    Emitted = HK_PRIMITIVES * std::max(Desc.cGSInstanceCount, 1u) * std::max(Desc.GSMaxOutputVertexCount, 1u) * 3;
    if (!HkCreateCapture(Code, Ref, Emitted, &Capture, &Run->Failure))
        return;

    HkSetCommonState(FALSE);
    HkBindStage(HkStageGeometry, Own, Set, Uavs, Counts);
    HkContext->IASetPrimitiveTopology(Topology);
    HkContext->VSSetShader(Vertex.Get(), nullptr, 0);
    HkBeginCapture(&Capture);
    HkContext->Draw(HK_PRIMITIVES * PerPrimitive, 0);
    HkEndCapture(&Capture, Run);
}

/* Draws patches through a hull and domain shader pair, one of them under test, and captures the domain output */
static VOID
HkRunTessellation(
    _In_ HK_STAGE Stage,
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_ ID3D11ShaderReflection* Ref,
    _In_ ID3DBlob* PartnerCode,
    _In_ ID3D11ShaderReflection* Partner,
    _In_ ID3DBlob* Feeder,
    _Out_ HK_RUN* Run)
{
    ComPtr<ID3D11VertexShader> Vertex;
    ComPtr<ID3D11HullShader> Hull;
    ComPtr<ID3D11DomainShader> Domain;
    std::vector<HK_BOUND> Set;
    std::vector<HK_BOUND> PartnerSet;
    ID3D11UnorderedAccessView* Uavs[HK_UAV_SLOTS] = {};
    UINT Counts[HK_UAV_SLOTS] = {};
    BOOL TestingHull = Stage == HkStageHull;
    ID3DBlob* HullCode = TestingHull ? Code : PartnerCode;
    ID3DBlob* DomainCode = TestingHull ? PartnerCode : Code;
    ID3D11ShaderReflection* HullRef = TestingHull ? Ref : Partner;
    ID3D11ShaderReflection* DomainRef = TestingHull ? Partner : Ref;
    D3D11_SHADER_DESC HullDesc;
    HK_CAPTURE Capture;
    HRESULT HullResult;
    HRESULT DomainResult;
    HRESULT hr;
    UINT Points;

    HullResult = HkDevice->CreateHullShader(HullCode->GetBufferPointer(), HullCode->GetBufferSize(), nullptr, &Hull);
    DomainResult = HkDevice->CreateDomainShader(DomainCode->GetBufferPointer(), DomainCode->GetBufferSize(), nullptr,
                                                &Domain);
    Run->CreateResult = TestingHull ? HullResult : DomainResult;
    if (FAILED(Run->CreateResult))
        return;
    if (FAILED(TestingHull ? DomainResult : HullResult))
    {
        Run->Failure = "partner shader rejected, " + HkHr(TestingHull ? DomainResult : HullResult);
        return;
    }
    hr = HkDevice->CreateVertexShader(Feeder->GetBufferPointer(), Feeder->GetBufferSize(), nullptr, &Vertex);
    if (FAILED(hr))
    {
        Run->Failure = "feeder CreateVertexShader " + HkHr(hr);
        return;
    }

    HullRef->GetDesc(&HullDesc);
    if (HullDesc.InputPrimitive < D3D_PRIMITIVE_1_CONTROL_POINT_PATCH ||
        HullDesc.InputPrimitive > D3D_PRIMITIVE_32_CONTROL_POINT_PATCH)
    {
        Run->Failure = HkFormat("hull input primitive %d is not a patch", HullDesc.InputPrimitive);
        return;
    }
    Points = HullDesc.InputPrimitive - D3D_PRIMITIVE_1_CONTROL_POINT_PATCH + 1;

    if (!HkCreateBindings(Ref, &Set, &Run->Failure) || !HkCreateBindings(Partner, &PartnerSet, &Run->Failure))
        return;
    if (!HkCreateCapture(DomainCode, DomainRef, HK_TESS_VERTICES, &Capture, &Run->Failure))
        return;

    HkSetCommonState(FALSE);
    HkBindStage(Stage, Own, Set, Uavs, Counts);
    HkBindStage(TestingHull ? HkStageDomain : HkStageHull, Partner, PartnerSet, Uavs, Counts);
    HkContext->IASetPrimitiveTopology(
        static_cast<D3D11_PRIMITIVE_TOPOLOGY>(D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + Points - 1));
    HkContext->VSSetShader(Vertex.Get(), nullptr, 0);
    HkContext->HSSetShader(Hull.Get(), nullptr, 0);
    HkContext->DSSetShader(Domain.Get(), nullptr, 0);
    HkBeginCapture(&Capture);
    HkContext->Draw(HK_PATCHES * Points, 0);
    HkEndCapture(&Capture, Run);
}

static VOID
HkRunCompute(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_ ID3D11ShaderReflection* Ref,
    _Out_ HK_RUN* Run)
{
    ComPtr<ID3D11ComputeShader> Shader;
    std::vector<HK_BOUND> Set;
    ID3D11UnorderedAccessView* Uavs[HK_UAV_SLOTS] = {};
    UINT Counts[HK_UAV_SLOTS] = {};
    UINT X = 1;
    UINT Y = 1;
    UINT Z = 1;
    UINT GroupsX;
    UINT GroupsY;
    UINT GroupsZ;

    Run->CreateResult = HkDevice->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), nullptr, &Shader);
    if (FAILED(Run->CreateResult))
        return;
    if (!HkCreateBindings(Ref, &Set, &Run->Failure))
        return;

    /* Enough groups to cover a 64 by 64 target, so out of range writes are dropped by the device */
    Ref->GetThreadGroupSize(&X, &Y, &Z);
    X = std::max(X, 1u);
    Y = std::max(Y, 1u);
    Z = std::max(Z, 1u);
    GroupsX = std::min(std::max((HK_TARGET_SIZE + X - 1) / X, 2u), 64u);
    GroupsY = Y > 1 ? std::min((HK_TARGET_SIZE + Y - 1) / Y, 64u) : 1;
    GroupsZ = Z > 1 ? std::min((4 + Z - 1) / Z, 4u) : 1;

    HkBindStage(HkStageCompute, Own, Set, Uavs, Counts);
    HkContext->CSSetShader(Shader.Get(), nullptr, 0);
    HkContext->Dispatch(GroupsX, GroupsY, GroupsZ);
    HkContext->ClearState();
    HkReadUavs(Set, Run);
}

static BOOL
HkPlausibleFloat(
    _In_ float Value)
{
    float Magnitude = fabsf(Value);

    return std::isfinite(Value) && Magnitude > 1e-20f && Magnitude < 1e20f;
}

/* Compares one output word by word with the tolerance its kind calls for */
static BOOL
HkCompareOutput(
    _In_ const HK_OUTPUT* Ref,
    _In_ const HK_OUTPUT* Test,
    _Out_ std::string* Text)
{
    UINT Differences = 0;
    SIZE_T First = 0;
    double MaxError = 0.0;
    SIZE_T Count;

    if (Ref->Words.size() != Test->Words.size())
    {
        *Text = HkFormat("size differs, ref %Iu words, test %Iu words", Ref->Words.size(), Test->Words.size());
        return FALSE;
    }

    Count = Ref->Words.size();
    for (SIZE_T Index = 0; Index < Count; Index++)
    {
        UINT A = Ref->Words[Index];
        UINT B = Test->Words[Index];
        HK_KIND Kind = Ref->Kinds.empty() ? HkRaw : static_cast<HK_KIND>(Ref->Kinds[Index % Ref->Kinds.size()]);
        BOOL Same = TRUE;
        double Error = 0.0;

        if (Kind == HkIgnore || A == B)
            continue;

        if (Kind == HkFloat || Kind == HkRaw)
        {
            float FloatA;
            float FloatB;

            memcpy(&FloatA, &A, sizeof(FloatA));
            memcpy(&FloatB, &B, sizeof(FloatB));
            if (std::isnan(FloatA) && std::isnan(FloatB))
                continue;
            if (Kind == HkRaw && !(HkPlausibleFloat(FloatA) && HkPlausibleFloat(FloatB)))
            {
                Same = FALSE;
                Error = fabs(static_cast<double>(A) - static_cast<double>(B));
            }
            else if (!std::isfinite(FloatA) || !std::isfinite(FloatB))
            {
                Same = FALSE;
                Error = HUGE_VAL;
            }
            else
            {
                Error = fabs(static_cast<double>(FloatA) - static_cast<double>(FloatB));
                Same = Error <= 1e-4 + 1e-4 * std::max(fabs(static_cast<double>(FloatA)), fabs(static_cast<double>(FloatB)));
            }
        }
        else if (Kind == HkNorm8)
        {
            Error = fabs(static_cast<double>(A) - static_cast<double>(B));
            Same = Error <= 1.0;
        }
        else if (Kind == HkSint)
        {
            Error = fabs(static_cast<double>(static_cast<INT>(A)) - static_cast<double>(static_cast<INT>(B)));
            Same = FALSE;
        }
        else
        {
            Error = fabs(static_cast<double>(A) - static_cast<double>(B));
            Same = FALSE;
        }

        MaxError = std::max(MaxError, Error);
        if (!Same)
        {
            if (Differences == 0)
                First = Index;
            Differences++;
        }
    }

    if (Differences == 0)
    {
        std::vector<UINT> Distinct = Ref->Words;

        std::sort(Distinct.begin(), Distinct.end());
        *Text = HkFormat("match, %Iu words, %Iu distinct", Count,
                         static_cast<SIZE_T>(std::unique(Distinct.begin(), Distinct.end()) - Distinct.begin()));
        if (Count <= 4)
        {
            *Text += ",";
            for (UINT Word : Ref->Words)
                *Text += HkFormat(" %u", Word);
        }
        return TRUE;
    }

    {
        UINT Words = std::max(Ref->ElementWords, 1u);
        SIZE_T Element = First / Words;
        UINT Width = std::max(Ref->Width, 1u);
        UINT Height = std::max(Ref->Height, 1u);
        HK_KIND Kind = Ref->Kinds.empty() ? HkRaw : static_cast<HK_KIND>(Ref->Kinds[First % Ref->Kinds.size()]);
        UINT A = Ref->Words[First];
        UINT B = Test->Words[First];
        std::string Values;

        if (Kind == HkFloat)
        {
            float FloatA;
            float FloatB;

            memcpy(&FloatA, &A, sizeof(FloatA));
            memcpy(&FloatB, &B, sizeof(FloatB));
            Values = HkFormat("ref %.9g test %.9g", FloatA, FloatB);
        }
        else if (Kind == HkSint)
        {
            Values = HkFormat("ref %d test %d", static_cast<INT>(A), static_cast<INT>(B));
        }
        else if (Kind == HkRaw)
        {
            Values = HkFormat("ref 0x%08X test 0x%08X", A, B);
        }
        else
        {
            Values = HkFormat("ref %u test %u", A, B);
        }

        *Text = HkFormat("%u of %Iu words differ, max error %.6g, first at x %Iu y %Iu z %Iu c %Iu %s",
                         Differences,
                         Count,
                         MaxError,
                         Element % Width,
                         (Element / Width) % Height,
                         Element / (static_cast<SIZE_T>(Width) * Height),
                         First % Words,
                         Values.c_str());
    }

    return FALSE;
}

/* Compares the outputs of the two runs into render keys; returns FALSE when the render counts as skipped */
static BOOL
HkJudgeRuns(
    _In_ HK_RUN* RefRun,
    _In_ HK_RUN* TestRun,
    _Inout_ std::vector<HK_NOTE>& Notes,
    _Out_ BOOL* Match)
{
    BOOL AllMatch = TRUE;

    *Match = FALSE;
    if (FAILED(RefRun->CreateResult))
    {
        HkAddNote(Notes, "render", "skipped the device rejects the reference shader, " + HkHr(RefRun->CreateResult), FALSE);
        return FALSE;
    }
    if (!RefRun->Failure.empty())
    {
        HkAddNote(Notes, "render", "skipped " + RefRun->Failure, FALSE);
        return FALSE;
    }
    if (FAILED(TestRun->CreateResult))
    {
        HkAddNote(Notes, "render", "the device rejects the test shader, " + HkHr(TestRun->CreateResult), TRUE);
        return TRUE;
    }
    if (!TestRun->Failure.empty())
    {
        HkAddNote(Notes, "render", "test run failed, " + TestRun->Failure, TRUE);
        return TRUE;
    }
    if (RefRun->Outputs.size() != TestRun->Outputs.size())
    {
        HkAddNote(Notes, "render", HkFormat("output count differs, ref %Iu test %Iu", RefRun->Outputs.size(),
                                            TestRun->Outputs.size()), TRUE);
        return TRUE;
    }
    if (RefRun->Outputs.empty())
    {
        HkAddNote(Notes, "render", "skipped no outputs to compare", FALSE);
        return FALSE;
    }

    for (SIZE_T Index = 0; Index < RefRun->Outputs.size(); Index++)
    {
        std::string Text;
        BOOL Same = HkCompareOutput(&RefRun->Outputs[Index], &TestRun->Outputs[Index], &Text);

        HkAddNote(Notes, "render." + RefRun->Outputs[Index].Name, Text, !Same);
        AllMatch = AllMatch && Same;
    }

    HkAddNote(Notes, "render", AllMatch ? "match" : "mismatch", !AllMatch);
    *Match = AllMatch;
    return TRUE;
}

#include "render12.inl"

/* Shader model 5.1 pixel and compute shaders on the Direct3D 12 WARP device */
static BOOL
HkRender12(
    _In_ HK_STAGE Stage,
    _In_ ID3DBlob* RefCode,
    _In_ ID3DBlob* TestCode,
    _In_ ID3D11ShaderReflection* RefReflection,
    _In_ ID3D11ShaderReflection* TestReflection,
    _In_opt_ ID3DBlob* Feeder,
    _Inout_ std::vector<HK_NOTE>& Notes,
    _Out_ BOOL* Match)
{
    HK_RUN RefRun = {};
    HK_RUN TestRun = {};
    std::string Reason;

    *Match = FALSE;
    if (Stage != HkStagePixel && Stage != HkStageCompute)
    {
        HkAddNote(Notes, "render", "skipped only pixel and compute shader model 5.1 run on Direct3D 12", FALSE);
        return FALSE;
    }
    if (!Hk12Start(&Reason))
    {
        HkAddNote(Notes, "render", "skipped " + Reason, FALSE);
        return FALSE;
    }

    Hk12Run(Stage, RefCode, RefReflection, Feeder, &RefRun);
    Hk12Run(Stage, TestCode, TestReflection, Feeder, &TestRun);
    if (FAILED(Hk12Device->GetDeviceRemovedReason()))
    {
        HkAddNote(Notes, "render", "Direct3D 12 device removed " + HkHr(Hk12Device->GetDeviceRemovedReason()), TRUE);
        return TRUE;
    }
    return HkJudgeRuns(&RefRun, &TestRun, Notes, Match);
}

/* Runs a shader pair the same way and records the render keys; returns FALSE when the render was skipped */
static BOOL
HkRender(
    _In_ const HK_CASE* Case,
    _In_ ID3DBlob* RefCode,
    _In_ ID3DBlob* TestCode,
    _Inout_ std::vector<HK_NOTE>& Notes,
    _Out_ BOOL* Match)
{
    ComPtr<ID3D11ShaderReflection> RefReflection;
    ComPtr<ID3D11ShaderReflection> TestReflection;
    ComPtr<ID3D11ShaderReflection> PartnerReflection;
    ComPtr<ID3DBlob> PartnerCode;
    ComPtr<ID3DBlob> PartnerErrors;
    ComPtr<ID3DBlob> Feeder;
    HK_RUN RefRun = {};
    HK_RUN TestRun = {};
    HK_STAGE Stage;
    std::string Reason;

    *Match = FALSE;
    if (Case->Target.compare(0, 3, "ps_") == 0)
    {
        Stage = HkStagePixel;
    }
    else if (Case->Target.compare(0, 3, "vs_") == 0)
    {
        Stage = HkStageVertex;
    }
    else if (Case->Target.compare(0, 3, "cs_") == 0)
    {
        Stage = HkStageCompute;
    }
    else if (Case->Target.compare(0, 3, "gs_") == 0)
    {
        Stage = HkStageGeometry;
    }
    else if (Case->Target.compare(0, 3, "hs_") == 0)
    {
        Stage = HkStageHull;
    }
    else if (Case->Target.compare(0, 3, "ds_") == 0)
    {
        Stage = HkStageDomain;
    }
    else
    {
        HkAddNote(Notes, "render", "skipped " + Case->Target + " is not driven", FALSE);
        return FALSE;
    }

    if (Case->Target.find("_level_9_") != std::string::npos && Stage == HkStageCompute)
    {
        HkAddNote(Notes, "render", "skipped level 9 compute", FALSE);
        return FALSE;
    }

    if (FAILED(HkReflect(RefCode, &RefReflection)) || FAILED(HkReflect(TestCode, &TestReflection)))
    {
        HkAddNote(Notes, "render", "skipped no reflection", FALSE);
        return FALSE;
    }

    if (RefReflection->GetNumInterfaceSlots() && Stage != HkStagePixel)
    {
        HkAddNote(Notes, "render", "skipped shader uses interfaces", FALSE);
        return FALSE;
    }

    /* The other tessellation stage always comes from the reference compiler */
    if (Stage == HkStageHull || Stage == HkStageDomain)
    {
        HK_CASE Pair = *Case;
        HRESULT hr;

        if (Case->PairEntry.empty() || Case->PairTarget.empty())
        {
            HkAddNote(Notes, "render", "skipped no pair= partner stage", FALSE);
            return FALSE;
        }
        Pair.Entry = Case->PairEntry;
        Pair.Target = Case->PairTarget;
        hr = HkCompileCase(&HkRef, &Pair, Case->Flags1, &PartnerCode, &PartnerErrors);
        if (FAILED(hr) || PartnerCode == nullptr || FAILED(HkReflect(PartnerCode.Get(), &PartnerReflection)))
        {
            HkAddNote(Notes, "render", "skipped partner " + Pair.Entry + " did not compile, " + HkHr(hr), FALSE);
            return FALSE;
        }
    }

    if (Stage == HkStagePixel || Stage == HkStageGeometry || Stage == HkStageHull || Stage == HkStageDomain)
    {
        ID3D11ShaderReflection* Consumer = Stage == HkStageDomain ? PartnerReflection.Get() : RefReflection.Get();
        ID3DBlob* ConsumerCode = Stage == HkStageDomain ? PartnerCode.Get() : RefCode;

        if (!HkBuildFeeder(Consumer, ConsumerCode, &Feeder, &Reason))
        {
            HkAddNote(Notes, "render", "skipped " + Reason, FALSE);
            return FALSE;
        }
    }

    if (Case->Target.size() > 4 && Case->Target.compare(Case->Target.size() - 4, 4, "_5_1") == 0)
        return HkRender12(Stage, RefCode, TestCode, RefReflection.Get(), TestReflection.Get(), Feeder.Get(), Notes, Match);

    /* Shaders with interfaces render once per class choice and compare every render */
    UINT Choices = 1;
    HK_LINKAGE Classes;

    if (RefReflection->GetNumInterfaceSlots() && HkReadLinkage(RefCode, &Classes))
    {
        for (const auto& Slots : Classes.Slots)
            Choices = std::max<UINT>(Choices, (UINT)Slots.second.size());
    }

    for (UINT Pass = 0; Pass < 2 * Choices; Pass++)
    {
        ID3DBlob* Code = Pass % 2 == 0 ? RefCode : TestCode;
        ID3D11ShaderReflection* Own = Pass % 2 == 0 ? RefReflection.Get() : TestReflection.Get();
        HK_RUN* Run = Pass % 2 == 0 ? &RefRun : &TestRun;
        HK_RUN Extra;

        HkClassChoice = Pass / 2;
        if (Pass >= 2)
        {
            Run = &Extra;
            Extra.CreateResult = S_OK;
        }
        Run->CreateResult = S_OK;
        if (Stage == HkStagePixel)
            HkRunPixel(Code, Own, RefReflection.Get(), Feeder.Get(), Run);
        else if (Stage == HkStageVertex)
            HkRunVertex(Code, Own, RefReflection.Get(), Run);
        else if (Stage == HkStageGeometry)
            HkRunGeometry(Code, Own, RefReflection.Get(), Feeder.Get(), Run);
        else if (Stage == HkStageHull || Stage == HkStageDomain)
            HkRunTessellation(Stage, Code, Own, RefReflection.Get(), PartnerCode.Get(), PartnerReflection.Get(),
                              Feeder.Get(), Run);
        else
            HkRunCompute(Code, Own, RefReflection.Get(), Run);
        HkContext->ClearState();
        HkContext->Flush();

        /* Later class choices add their outputs under their own names */
        if (Pass >= 2)
        {
            HK_RUN* Into = Pass % 2 == 0 ? &RefRun : &TestRun;

            if (Into->Failure.empty())
                Into->Failure = Extra.Failure;
            if (SUCCEEDED(Into->CreateResult))
                Into->CreateResult = Extra.CreateResult;
            for (HK_OUTPUT& Output : Extra.Outputs)
            {
                Output.Name += HkFormat(".class%u", Pass / 2);
                Into->Outputs.push_back(Output);
            }
        }
    }

    if (FAILED(HkDevice->GetDeviceRemovedReason()))
    {
        HkAddNote(Notes, "render", "device removed " + HkHr(HkDevice->GetDeviceRemovedReason()), TRUE);
        return TRUE;
    }

    return HkJudgeRuns(&RefRun, &TestRun, Notes, Match);
}

static std::vector<std::string>
HkDisassemble(
    _In_ ID3DBlob* Code)
{
    std::vector<std::string> Lines;
    ComPtr<ID3DBlob> Text;
    std::string All;
    size_t Start = 0;

    if (FAILED(HkRef.Disassemble(Code->GetBufferPointer(), Code->GetBufferSize(), 0, nullptr, &Text)))
    {
        Lines.push_back("(disassembly failed)");
        return Lines;
    }

    All.assign(static_cast<const char*>(Text->GetBufferPointer()), Text->GetBufferSize());
    while (!All.empty() && All.back() == '\0')
        All.pop_back();
    while (Start <= All.size())
    {
        size_t End = All.find('\n', Start);

        if (End == std::string::npos)
            End = All.size();
        Lines.push_back(All.substr(Start, End - Start));
        if (!Lines.back().empty() && Lines.back().back() == '\r')
            Lines.back().pop_back();
        Start = End + 1;
    }

    return Lines;
}

/* A plain longest common subsequence diff of two disassemblies, changed lines only */
static VOID
HkDiff(
    _In_ const std::vector<std::string>& A,
    _In_ const std::vector<std::string>& B,
    _Inout_ std::string& Report)
{
    size_t Start = 0;
    size_t EndA = A.size();
    size_t EndB = B.size();
    size_t Rows;
    size_t Columns;
    size_t I = 0;
    size_t J = 0;
    BOOL InHunk = FALSE;
    std::vector<UINT> Table;

    while (Start < EndA && Start < EndB && A[Start] == B[Start])
        Start++;
    while (EndA > Start && EndB > Start && A[EndA - 1] == B[EndB - 1])
    {
        EndA--;
        EndB--;
    }

    Rows = EndA - Start;
    Columns = EndB - Start;
    Report += "    disassembly diff (- ref, + test):\n";
    if (Rows * Columns > 4 * 1024 * 1024)
    {
        for (size_t Index = Start; Index < EndA; Index++)
            Report += HkFormat("      -%5Iu ", Index + 1) + A[Index] + "\n";
        for (size_t Index = Start; Index < EndB; Index++)
            Report += HkFormat("      +%5Iu ", Index + 1) + B[Index] + "\n";
        return;
    }

    Table.assign((Rows + 1) * (Columns + 1), 0);
    for (size_t Row = Rows; Row-- > 0;)
    {
        for (size_t Column = Columns; Column-- > 0;)
        {
            UINT* Cell = &Table[Row * (Columns + 1) + Column];

            if (A[Start + Row] == B[Start + Column])
                *Cell = Table[(Row + 1) * (Columns + 1) + Column + 1] + 1;
            else
                *Cell = std::max(Table[(Row + 1) * (Columns + 1) + Column], Table[Row * (Columns + 1) + Column + 1]);
        }
    }

    while (I < Rows || J < Columns)
    {
        if (I < Rows && J < Columns && A[Start + I] == B[Start + J])
        {
            if (InHunk)
                Report += "      ...\n";
            InHunk = FALSE;
            I++;
            J++;
            continue;
        }

        InHunk = TRUE;
        if (J >= Columns || (I < Rows && Table[(I + 1) * (Columns + 1) + J] >= Table[I * (Columns + 1) + J + 1]))
        {
            Report += HkFormat("      -%5Iu ", Start + I + 1) + A[Start + I] + "\n";
            I++;
        }
        else
        {
            Report += HkFormat("      +%5Iu ", Start + J + 1) + B[Start + J] + "\n";
            J++;
        }
    }
}

static BOOL
HkSameBytes(
    _In_reads_bytes_opt_(SizeA) const VOID* A,
    _In_ SIZE_T SizeA,
    _In_reads_bytes_opt_(SizeB) const VOID* B,
    _In_ SIZE_T SizeB)
{
    if (A == nullptr || B == nullptr)
        return A == B;
    return SizeA == SizeB && memcmp(A, B, SizeA) == 0;
}

static VOID
HkPrintNotes(
    _In_ const std::vector<HK_NOTE>& Notes,
    _Inout_ std::string& Report)
{
    for (const auto& Note : Notes)
    {
        if (Note.Bad)
            Report += "    MISMATCH " + Note.Key + ": " + Note.Value + "\n";
        else if (HkVerbose)
            Report += "    " + Note.Key + ": " + Note.Value + "\n";
    }
}

static VOID
HkCheckCase(
    _In_ const HK_CASE* Case,
    _In_opt_z_ PCWSTR SaveFolder,
    _Out_ HK_VERDICT* Verdict)
{
    ComPtr<ID3DBlob> RefCode;
    ComPtr<ID3DBlob> RefErrors;
    ComPtr<ID3DBlob> TestCode;
    ComPtr<ID3DBlob> TestErrors;
    HK_LINES RefLines;
    HK_LINES TestLines;
    std::vector<HK_NOTE> Notes;
    std::string Report;
    std::string Line;
    HRESULT RefResult;
    HRESULT TestResult;
    UINT Mismatches;

    ZeroMemory(Verdict, sizeof(*Verdict));
    if (HkVerbose)
        printf("== %s %s\n", Case->Name.c_str(), Case->Target.c_str());

    RefResult = HkCompileCase(&HkRef, Case, Case->Flags1, &RefCode, &RefErrors);
    TestResult = HkCompileCase(&HkTest, Case, Case->Flags1 ^ HkTestFlagsXor, &TestCode, &TestErrors);
    RefLines.push_back({ "hr", HkHr(RefResult) });
    RefLines.push_back({ "code", RefCode ? "yes" : "no" });
    RefLines.push_back({ "messages", HkBlobText(RefErrors.Get()) });
    TestLines.push_back({ "hr", HkHr(TestResult) });
    TestLines.push_back({ "code", TestCode ? "yes" : "no" });
    TestLines.push_back({ "messages", HkBlobText(TestErrors.Get()) });
    Mismatches = HkCompareLines("compile", RefLines, TestLines, Report);
    Verdict->CompileMatch = Mismatches == 0;
    Verdict->Compiled = RefCode && TestCode && SUCCEEDED(RefResult) && SUCCEEDED(TestResult);

    if (SaveFolder)
    {
        WCHAR Path[MAX_PATH];

        if (RefCode)
        {
            swprintf_s(Path, L"%s\\%hs.ref.dxbc", SaveFolder, Case->Name.c_str());
            HkWriteFile(Path, RefCode.Get());
        }
        if (TestCode)
        {
            swprintf_s(Path, L"%s\\%hs.test.dxbc", SaveFolder, Case->Name.c_str());
            HkWriteFile(Path, TestCode.Get());
        }
    }

    if (Verdict->Compiled)
    {
        RefLines.clear();
        TestLines.clear();
        HkReflectLines(RefCode.Get(), RefLines);
        HkReflectLines(TestCode.Get(), TestLines);
        Verdict->ReflectRun = TRUE;
        Verdict->ReflectMatch = HkCompareLines("reflect", RefLines, TestLines, Report) == 0;

        Verdict->RenderSkipped = !HkRender(Case, RefCode.Get(), TestCode.Get(), Notes, &Verdict->RenderMatch);
        HkPrintNotes(Notes, Report);

        {
            UINT RefSize;
            UINT TestSize;
            const BYTE* RefShader = HkFindChunk(RefCode->GetBufferPointer(), RefCode->GetBufferSize(), "SHEX", &RefSize);
            const BYTE* TestShader = HkFindChunk(TestCode->GetBufferPointer(), TestCode->GetBufferSize(), "SHEX", &TestSize);

            if (RefShader == nullptr)
                RefShader = HkFindChunk(RefCode->GetBufferPointer(), RefCode->GetBufferSize(), "SHDR", &RefSize);
            if (TestShader == nullptr)
                TestShader = HkFindChunk(TestCode->GetBufferPointer(), TestCode->GetBufferSize(), "SHDR", &TestSize);
            Verdict->ShdrSame = RefShader && HkSameBytes(RefShader, RefSize, TestShader, TestSize);
            Verdict->ContainerSame = HkSameBytes(RefCode->GetBufferPointer(), RefCode->GetBufferSize(),
                                                 TestCode->GetBufferPointer(), TestCode->GetBufferSize());
            if (HkVerbose)
            {
                Report += HkFormat("    ~bytecode.shdr: %s, ref %u bytes, test %u bytes\n",
                                   Verdict->ShdrSame ? "identical" : "differs", RefSize, TestSize);
                Report += HkFormat("    ~bytecode.container: %s, ref %Iu bytes, test %Iu bytes\n",
                                   Verdict->ContainerSame ? "identical" : "differs",
                                   RefCode->GetBufferSize(), TestCode->GetBufferSize());
                if (!Verdict->ShdrSame)
                    HkDiff(HkDisassemble(RefCode.Get()), HkDisassemble(TestCode.Get()), Report);
            }
        }
    }
    else if (Verdict->CompileMatch)
    {
        /* Both failed the same way, which is the expected result */
        Verdict->ReflectMatch = TRUE;
        Verdict->RenderSkipped = TRUE;
    }

    Line = HkFormat("%s %s %s: compile %s, reflect %s, render %s",
                    (Verdict->CompileMatch && Verdict->ReflectMatch && (Verdict->RenderMatch || Verdict->RenderSkipped))
                        ? "PASS" : "FAIL",
                    Case->Name.c_str(),
                    Case->Target.c_str(),
                    Verdict->CompileMatch ? "match" : "MISMATCH",
                    !Verdict->Compiled && !Verdict->CompileMatch ? "n/a" : Verdict->ReflectMatch ? "match" : "MISMATCH",
                    !Verdict->Compiled && !Verdict->CompileMatch ? "n/a" :
                    Verdict->RenderSkipped ? "skipped" : Verdict->RenderMatch ? "match" : "MISMATCH");
    if (Verdict->Compiled)
    {
        Line += HkFormat(", shdr %s, container %s",
                         Verdict->ShdrSame ? "identical" : "differs",
                         Verdict->ContainerSame ? "identical" : "differs");
    }

    if (HkVerbose)
        printf("%s%s\n", Report.c_str(), Line.c_str());
    else
        printf("%s\n%s", Line.c_str(), Report.c_str());
}

static BOOL
HkLoad(
    _In_z_ PCWSTR Path,
    _Out_ HK_COMPILER* Compiler)
{
    WCHAR Module[MAX_PATH];

    ZeroMemory(Compiler, sizeof(*Compiler));
    Compiler->Module = LoadLibraryExW(Path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (Compiler->Module == nullptr)
    {
        printf("cannot load %ls, error %lu\n", Path, GetLastError());
        return FALSE;
    }

    GetModuleFileNameW(Compiler->Module, Module, _countof(Module));
    printf("loaded %ls\n", Module);
    Compiler->Compile = reinterpret_cast<pD3DCompile>(GetProcAddress(Compiler->Module, "D3DCompile"));
    Compiler->Disassemble = reinterpret_cast<pD3DDisassemble>(GetProcAddress(Compiler->Module, "D3DDisassemble"));
    Compiler->Reflect = reinterpret_cast<PFN_HK_REFLECT>(GetProcAddress(Compiler->Module, "D3DReflect"));
    /* d3dcompiler_33 to 39 name it D3DCompileFromMemory, with the same arguments */
    if (Compiler->Compile == nullptr)
        Compiler->Compile = reinterpret_cast<pD3DCompile>(GetProcAddress(Compiler->Module, "D3DCompileFromMemory"));
    if (Compiler->Compile == nullptr)
    {
        printf("%ls has no D3DCompile\n", Path);
        return FALSE;
    }

    return TRUE;
}

static BOOL
HkCreateDeviceObjects(VOID)
{
    static const D3D_FEATURE_LEVEL Levels[] =
    {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    HMODULE Module = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HRESULT hr = E_FAIL;
    BOOL Warp = HkWarp;

    if (Module == nullptr)
    {
        printf("cannot load d3d11.dll, error %lu\n", GetLastError());
        return FALSE;
    }
    HkCreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(Module, "D3D11CreateDevice"));
    if (HkCreateDevice == nullptr)
        return FALSE;

    for (UINT Attempt = 0; Attempt < 2 && FAILED(hr); Attempt++)
    {
        D3D_DRIVER_TYPE Driver = Warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;

        hr = HkCreateDevice(nullptr, Driver, nullptr, 0, Levels, _countof(Levels), D3D11_SDK_VERSION,
                            HkDevice.ReleaseAndGetAddressOf(), &HkLevel, HkContext.ReleaseAndGetAddressOf());
        if (hr == E_INVALIDARG)
        {
            hr = HkCreateDevice(nullptr, Driver, nullptr, 0, Levels + 1, _countof(Levels) - 1, D3D11_SDK_VERSION,
                                HkDevice.ReleaseAndGetAddressOf(), &HkLevel, HkContext.ReleaseAndGetAddressOf());
        }
        if (FAILED(hr))
        {
            if (Warp)
                break;
            printf("hardware device failed, %s, using WARP\n", HkHr(hr).c_str());
            Warp = TRUE;
        }
    }

    if (FAILED(hr))
    {
        printf("no D3D11 device, %s\n", HkHr(hr).c_str());
        return FALSE;
    }

    printf("device: %s, feature level %X\n", Warp ? "warp" : "hardware", HkLevel);
    HkWarp = Warp;
    return TRUE;
}

static VOID
HkListFailures(
    _In_z_ PCSTR Title,
    _In_ const std::vector<std::string>& Names)
{
    printf("%s:", Title);
    if (Names.empty())
        printf(" (none)");
    for (const auto& Name : Names)
        printf(" %s", Name.c_str());
    printf("\n");
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    PCWSTR RefPath = L"C:\\Windows\\System32\\d3dcompiler_47.dll";
    PCWSTR TestPath = nullptr;
    PCWSTR CorpusPath = nullptr;
    PCWSTR SavePath = nullptr;
    WCHAR Helper[MAX_PATH];
    std::string Only;
    std::vector<std::wstring> Files;
    std::vector<std::string> CompileFailures;
    std::vector<std::string> ReflectFailures;
    std::vector<std::string> RenderFailures;
    std::vector<std::string> ShdrDiffers;
    std::vector<std::string> ContainerDiffers;
    WIN32_FIND_DATAW Find;
    HANDLE Search;
    UINT Total = 0;
    UINT Compiled = 0;
    UINT CompileMatch = 0;
    UINT ReflectMatch = 0;
    UINT RenderMatch = 0;
    UINT RenderSkipped = 0;
    UINT ShdrSame = 0;
    UINT ContainerSame = 0;

    setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
    for (int Arg = 1; Arg < argc; Arg++)
    {
        if (_wcsicmp(argv[Arg], L"-ref") == 0 && Arg + 1 < argc)
            RefPath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-test") == 0 && Arg + 1 < argc)
            TestPath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-corpus") == 0 && Arg + 1 < argc)
            CorpusPath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-save") == 0 && Arg + 1 < argc)
            SavePath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-only") == 0 && Arg + 1 < argc)
            Only = HkNarrow(argv[++Arg]);
        else if (_wcsicmp(argv[Arg], L"-testflags") == 0 && Arg + 1 < argc)
            HkTestFlagsXor = static_cast<UINT>(wcstoul(argv[++Arg], nullptr, 16));
        else if (_wcsicmp(argv[Arg], L"-v") == 0)
            HkVerbose = TRUE;
        else if (_wcsicmp(argv[Arg], L"-warp") == 0)
            HkWarp = TRUE;
        else
            printf("unknown argument %ls\n", argv[Arg]);
    }

    if (CorpusPath == nullptr || TestPath == nullptr)
    {
        printf("usage: hlslcheck -corpus <dir> -test <dll> [-ref <dll>] [-only <name substring>] [-v] [-warp] "
               "[-save <dir>]\n");
        return 2;
    }

    if (!HkLoad(RefPath, &HkRef) || !HkLoad(TestPath, &HkTest))
        return 2;
    if (HkRef.Module == HkTest.Module)
    {
        printf("both paths load the same module, copy one of them under another path\n");
        return 2;
    }

    HkFeederCompile = HkRef.Compile;

    /* Older reference compilers reflect through other interfaces: reflect and disassemble with System32's 47 */
    GetModuleFileNameW(HkRef.Module, Helper, _countof(Helper));
    if (wcslen(Helper) < 18 || _wcsicmp(Helper + wcslen(Helper) - 18, L"d3dcompiler_47.dll") != 0)
    {
        HMODULE Current = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

        if (Current == nullptr)
        {
            printf("cannot load System32 d3dcompiler_47.dll for reflection\n");
            return 2;
        }
        HkRef.Reflect = reinterpret_cast<PFN_HK_REFLECT>(GetProcAddress(Current, "D3DReflect"));
        HkRef.Disassemble = reinterpret_cast<pD3DDisassemble>(GetProcAddress(Current, "D3DDisassemble"));
        HkFeederCompile = reinterpret_cast<pD3DCompile>(GetProcAddress(Current, "D3DCompile"));
        printf("reflecting with System32 d3dcompiler_47.dll\n");
    }
    if (HkRef.Reflect == nullptr || HkRef.Disassemble == nullptr)
    {
        printf("the reference DLL lacks D3DReflect or D3DDisassemble\n");
        return 2;
    }
    if (!HkCreateDeviceObjects())
        return 2;
    if (SavePath)
        CreateDirectoryW(SavePath, nullptr);

    Search = FindFirstFileW((std::wstring(CorpusPath) + L"\\*.hlsl").c_str(), &Find);
    if (Search != INVALID_HANDLE_VALUE)
    {
        do
        {
            Files.push_back(Find.cFileName);
        } while (FindNextFileW(Search, &Find));
        FindClose(Search);
    }
    std::sort(Files.begin(), Files.end());

    for (const auto& File : Files)
    {
        std::wstring Stem = File.substr(0, File.size() - 5);
        std::wstring Base = std::wstring(CorpusPath) + L"\\" + Stem;
        std::string Settings;
        HK_CASE Case;
        HK_VERDICT Verdict;

        Case.Name = HkNarrow(Stem.c_str());
        Case.Flags1 = 0;
        Case.Flags2 = 0;
        if (!Only.empty() && Case.Name.find(Only) == std::string::npos)
            continue;
        if (!HkReadFile((Base + L".txt").c_str(), &Settings))
            continue;
        if (!HkReadFile((Base + L".hlsl").c_str(), &Case.Source) || !HkParseCase(Settings, &Case))
        {
            printf("FAIL %s: cannot read the shader or its settings\n", Case.Name.c_str());
            CompileFailures.push_back(Case.Name);
            Total++;
            continue;
        }

        HkCheckCase(&Case, SavePath, &Verdict);
        Total++;
        Compiled += Verdict.Compiled;
        if (Verdict.CompileMatch)
            CompileMatch++;
        else
            CompileFailures.push_back(Case.Name);
        if (Verdict.ReflectMatch)
            ReflectMatch++;
        else if (Verdict.ReflectRun)
            ReflectFailures.push_back(Case.Name);
        if (Verdict.RenderSkipped)
            RenderSkipped++;
        else if (Verdict.RenderMatch)
            RenderMatch++;
        else if (Verdict.Compiled)
            RenderFailures.push_back(Case.Name);
        if (Verdict.Compiled)
        {
            if (Verdict.ShdrSame)
                ShdrSame++;
            else
                ShdrDiffers.push_back(Case.Name);
            if (Verdict.ContainerSame)
                ContainerSame++;
            else
                ContainerDiffers.push_back(Case.Name);
        }
        fflush(stdout);
    }

    printf("\nshaders: %u\n", Total);
    printf("compile match: %u\n", CompileMatch);
    printf("reflection match: %u\n", ReflectMatch);
    printf("render match: %u\n", RenderMatch);
    printf("render skipped: %u\n", RenderSkipped);
    printf("shdr identical: %u of %u\n", ShdrSame, Compiled);
    printf("container identical: %u of %u\n", ContainerSame, Compiled);
    HkListFailures("compile failing", CompileFailures);
    HkListFailures("reflection failing", ReflectFailures);
    HkListFailures("render failing", RenderFailures);
    HkListFailures("shdr differs", ShdrDiffers);
    HkListFailures("container differs", ContainerDiffers);
    fflush(stdout);

    return (CompileFailures.empty() && ReflectFailures.empty() && RenderFailures.empty() && Total) ? 0 : 1;
}
