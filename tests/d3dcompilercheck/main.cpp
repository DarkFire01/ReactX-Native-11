/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Every d3dcompiler_47 export run against the Windows compiler and a second one, side by side
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * d3dcompilercheck [-ref <dll>] [-test <dll>] [-all]
 *
 * Each case prints key: value lines for both compilers. A key starting with ~ is shown for reading
 * only, such as instruction counts that differ between two correct compilers; any other key whose
 * values differ counts as a mismatch. -all prints matching keys too.
 */

#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <d3d12shader.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

typedef HRESULT (WINAPI* PFN_COMPILE2)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, UINT,
                                       LPCVOID, SIZE_T, ID3DBlob**, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_CREATE_BLOB)(SIZE_T, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_GET_BLOB_PART)(LPCVOID, SIZE_T, D3D_BLOB_PART, UINT, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_SET_BLOB_PART)(LPCVOID, SIZE_T, D3D_BLOB_PART, UINT, LPCVOID, SIZE_T, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_GET_SIGNATURE)(LPCVOID, SIZE_T, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_STRIP)(LPCVOID, SIZE_T, UINT, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_REFLECT)(LPCVOID, SIZE_T, REFIID, void**);
typedef HRESULT (WINAPI* PFN_READ_FILE)(LPCWSTR, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_WRITE_FILE)(ID3DBlob*, LPCWSTR, BOOL);
typedef HRESULT (WINAPI* PFN_COMPRESS)(UINT, D3D_SHADER_DATA*, UINT, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_DECOMPRESS)(LPCVOID, SIZE_T, UINT, UINT, UINT*, UINT, ID3DBlob**, UINT*);
typedef HRESULT (WINAPI* PFN_LOAD_MODULE)(LPCVOID, SIZE_T, ID3D11Module**);
typedef HRESULT (WINAPI* PFN_CREATE_LINKER)(ID3D11Linker**);
typedef HRESULT (WINAPI* PFN_CREATE_GRAPH)(UINT, ID3D11FunctionLinkingGraph**);
typedef HRESULT (WINAPI* PFN_COMPILE_FROM_FILE)(LPCWSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                                ID3DBlob**, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_GET_OFFSETS)(LPCVOID, SIZE_T, UINT, SIZE_T, SIZE_T, SIZE_T*, SIZE_T*);
typedef HRESULT (WINAPI* PFN_DISASSEMBLE_REGION)(LPCVOID, SIZE_T, UINT, LPCSTR, SIZE_T, SIZE_T, SIZE_T*, ID3DBlob**);
typedef HRESULT (WINAPI* PFN_REFLECT_LIBRARY)(LPCVOID, SIZE_T, REFIID, LPVOID*);
typedef HRESULT (WINAPI* PFN_DEBUG_INFO)(LPCVOID, SIZE_T, ID3DBlob**);

typedef struct _DC_COMPILER
{
    HMODULE Module;
    pD3DCompile Compile;
    PFN_COMPILE2 Compile2;
    PFN_COMPILE_FROM_FILE CompileFromFile;
    pD3DPreprocess Preprocess;
    pD3DDisassemble Disassemble;
    PFN_CREATE_BLOB CreateBlob;
    PFN_GET_BLOB_PART GetBlobPart;
    PFN_SET_BLOB_PART SetBlobPart;
    PFN_GET_SIGNATURE GetInputSignature;
    PFN_GET_SIGNATURE GetOutputSignature;
    PFN_GET_SIGNATURE GetInputAndOutputSignature;
    PFN_STRIP Strip;
    PFN_REFLECT Reflect;
    PFN_REFLECT_LIBRARY ReflectLibrary;
    PFN_READ_FILE ReadFile;
    PFN_WRITE_FILE WriteFile;
    PFN_COMPRESS Compress;
    PFN_DECOMPRESS Decompress;
    PFN_LOAD_MODULE LoadModule;
    PFN_CREATE_LINKER CreateLinker;
    PFN_CREATE_GRAPH CreateGraph;
    PFN_GET_OFFSETS GetTraceOffsets;
    PFN_DISASSEMBLE_REGION DisassembleRegion;
    PFN_DEBUG_INFO GetDebugInfo;
} DC_COMPILER;

typedef std::vector<std::pair<std::string, std::string>> DC_LINES;

/* d3d10shader.h does not mix with d3d11shader.h */
static const IID DcIidD3D10Reflection = { 0xD40E20B6, 0xF8F7, 0x42AD, { 0xAB, 0x20, 0x4B, 0xAF, 0x8F, 0x15, 0xDF, 0xAA } };

static DC_COMPILER DcRef;
static DC_COMPILER DcTest;
static UINT DcMismatches;
static BOOL DcShowAll;

static const char DcVertexSource[] =
    "cbuffer Frame : register(b0)\n"
    "{\n"
    "    float4x4 ViewProj;\n"
    "    float3 Tint;\n"
    "    float Scale;\n"
    "    float2 Offsets[3];\n"
    "};\n"
    "struct VsIn { float3 Pos : POSITION; float2 Uv : TEXCOORD0; uint Id : SV_VertexID; };\n"
    "struct VsOut { float4 Pos : SV_Position; float2 Uv : TEXCOORD0; nointerpolation uint Id : ID; };\n"
    "VsOut main(VsIn In)\n"
    "{\n"
    "    VsOut Out;\n"
    "    Out.Pos = mul(float4(In.Pos * Scale, 1.0), ViewProj);\n"
    "    Out.Uv = In.Uv + Offsets[In.Id % 3] + Tint.xy;\n"
    "    Out.Id = In.Id >> 1;\n"
    "    return Out;\n"
    "}\n";

static const char DcPixelSource[] =
    "Texture2D Image : register(t0);\n"
    "Texture2D<uint> Mask;\n"
    "SamplerState Linear;\n"
    "float4 color_vec0;\n"
    "float unused_value;\n"
    "float3 color_range_min = { 0.0, 0.0, 0.0 };\n"
    "struct PsIn { float4 Pos : SV_Position; float2 Uv : TEXCOORD0; nointerpolation uint Id : ID; };\n"
    "float4 main(PsIn In) : SV_Target\n"
    "{\n"
    "    float3 Rgb = Image.Sample(Linear, In.Uv).rgb;\n"
    "    uint M = Mask.Load(int3(In.Pos.xy, 0));\n"
    "    return float4(max(Rgb * color_vec0.xyz, color_range_min), (float)(M + In.Id));\n"
    "}\n";

static const char DcComputeSource[] =
    "RWStructuredBuffer<uint> Output : register(u0);\n"
    "ByteAddressBuffer Input : register(t0);\n"
    "groupshared uint Shared[64];\n"
    "[numthreads(64, 1, 1)]\n"
    "void main(uint3 Id : SV_DispatchThreadID, uint Index : SV_GroupIndex)\n"
    "{\n"
    "    Shared[Index] = Input.Load(Id.x * 4);\n"
    "    GroupMemoryBarrierWithGroupSync();\n"
    "    Output[Id.x] = Shared[63 - Index] << 2;\n"
    "}\n";

static
std::string
DcFormat(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    CHAR Buffer[4096];
    va_list Arguments;

    va_start(Arguments, Format);
    vsnprintf(Buffer, sizeof(Buffer), Format, Arguments);
    va_end(Arguments);
    return Buffer;
}

static
std::string
DcBlobText(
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
    }

    return DcFormat("%Iu \"%s\"", Blob->GetBufferSize(), Text.c_str());
}

/* The four character codes of a DXBC container, in order, with sizes */
static
std::string
DcChunks(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size)
{
    const BYTE* Bytes = static_cast<const BYTE*>(Data);
    std::string Text;
    UINT Count;

    if (Size < 32 || memcmp(Bytes, "DXBC", 4) != 0)
        return DcFormat("not a container, %Iu bytes", Size);

    Count = *reinterpret_cast<const UINT*>(Bytes + 28);
    for (UINT Index = 0; Index < Count && 32 + Index * 4 + 4 <= Size; Index++)
    {
        UINT Offset = *reinterpret_cast<const UINT*>(Bytes + 32 + Index * 4);

        if (Offset + 8 > Size)
            break;
        Text += std::string(reinterpret_cast<const char*>(Bytes + Offset), 4);
        Text += " ";
    }

    return Text;
}

static
std::string
DcHr(
    _In_ HRESULT hr)
{
    return DcFormat("0x%08lX", hr);
}

static
VOID
DcResolve(
    _Inout_ DC_COMPILER* Compiler)
{
    HMODULE Module = Compiler->Module;

#define DC_GET(Field, Type, Name) Compiler->Field = reinterpret_cast<Type>(GetProcAddress(Module, Name))
    DC_GET(Compile, pD3DCompile, "D3DCompile");
    DC_GET(Compile2, PFN_COMPILE2, "D3DCompile2");
    DC_GET(CompileFromFile, PFN_COMPILE_FROM_FILE, "D3DCompileFromFile");
    DC_GET(Preprocess, pD3DPreprocess, "D3DPreprocess");
    DC_GET(Disassemble, pD3DDisassemble, "D3DDisassemble");
    DC_GET(CreateBlob, PFN_CREATE_BLOB, "D3DCreateBlob");
    DC_GET(GetBlobPart, PFN_GET_BLOB_PART, "D3DGetBlobPart");
    DC_GET(SetBlobPart, PFN_SET_BLOB_PART, "D3DSetBlobPart");
    DC_GET(GetInputSignature, PFN_GET_SIGNATURE, "D3DGetInputSignatureBlob");
    DC_GET(GetOutputSignature, PFN_GET_SIGNATURE, "D3DGetOutputSignatureBlob");
    DC_GET(GetInputAndOutputSignature, PFN_GET_SIGNATURE, "D3DGetInputAndOutputSignatureBlob");
    DC_GET(Strip, PFN_STRIP, "D3DStripShader");
    DC_GET(Reflect, PFN_REFLECT, "D3DReflect");
    DC_GET(ReflectLibrary, PFN_REFLECT_LIBRARY, "D3DReflectLibrary");
    DC_GET(ReadFile, PFN_READ_FILE, "D3DReadFileToBlob");
    DC_GET(WriteFile, PFN_WRITE_FILE, "D3DWriteBlobToFile");
    DC_GET(Compress, PFN_COMPRESS, "D3DCompressShaders");
    DC_GET(Decompress, PFN_DECOMPRESS, "D3DDecompressShaders");
    DC_GET(LoadModule, PFN_LOAD_MODULE, "D3DLoadModule");
    DC_GET(CreateLinker, PFN_CREATE_LINKER, "D3DCreateLinker");
    DC_GET(CreateGraph, PFN_CREATE_GRAPH, "D3DCreateFunctionLinkingGraph");
    DC_GET(GetTraceOffsets, PFN_GET_OFFSETS, "D3DGetTraceInstructionOffsets");
    DC_GET(DisassembleRegion, PFN_DISASSEMBLE_REGION, "D3DDisassembleRegion");
    DC_GET(GetDebugInfo, PFN_DEBUG_INFO, "D3DGetDebugInfo");
#undef DC_GET
}

/* Hands out "inc.h" and "nested.h" from memory and records what was asked for */
class DcInclude final : public ID3DInclude
{
public:
    std::string Log;

    HRESULT
    STDMETHODCALLTYPE
    Open(
        _In_ D3D_INCLUDE_TYPE IncludeType,
        _In_z_ LPCSTR FileName,
        _In_opt_ LPCVOID ParentData,
        _Outptr_result_bytebuffer_(*Bytes) LPCVOID* Data,
        _Out_ UINT* Bytes) override
    {
        static const char Include[] = "#include \"nested.h\"\n#define INC_VALUE (NESTED_VALUE * 2)\n";
        static const char Nested[] = "#define NESTED_VALUE 3\n";
        std::string Parent = ParentData ? std::string(static_cast<const char*>(ParentData), 8) : "null";

        for (char& Character : Parent)
        {
            if (Character == '\n')
                Character = '|';
        }
        Log += DcFormat("open %d %s parent[%s] ", IncludeType, FileName, Parent.c_str());
        if (_stricmp(FileName, "inc.h") == 0)
        {
            *Data = Include;
            *Bytes = sizeof(Include) - 1;
            return S_OK;
        }
        if (_stricmp(FileName, "nested.h") == 0)
        {
            *Data = Nested;
            *Bytes = sizeof(Nested) - 1;
            return S_OK;
        }

        *Data = nullptr;
        *Bytes = 0;
        return E_FAIL;
    }

    HRESULT
    STDMETHODCALLTYPE
    Close(
        _In_ LPCVOID Data) override
    {
        Log += "close ";
        return S_OK;
    }
};

static
VOID
DcAddCompile(
    _Inout_ DC_LINES& Lines,
    _In_z_ PCSTR Key,
    _In_ HRESULT hr,
    _In_opt_ ID3DBlob* Code,
    _In_opt_ ID3DBlob* Errors,
    _In_ BOOL Informational)
{
    std::string Prefix = Informational ? std::string("~") + Key : Key;

    Lines.push_back({ Prefix + ".hr", DcHr(hr) });
    Lines.push_back({ Prefix + ".code", Code ? "yes" : "no" });
    if (Code)
        Lines.push_back({ "~" + std::string(Key) + ".chunks", DcChunks(Code->GetBufferPointer(), Code->GetBufferSize()) });
    Lines.push_back({ "~" + std::string(Key) + ".errors", DcBlobText(Errors) });
    Lines.push_back({ Prefix + ".errors.present", Errors ? "yes" : "no" });
}

static
ID3DBlob*
DcCompileSimple(
    _In_ DC_COMPILER* Compiler,
    _In_z_ PCSTR Source,
    _In_z_ PCSTR Target,
    _In_ UINT Flags)
{
    ID3DBlob* Code = nullptr;
    ID3DBlob* Errors = nullptr;

    Compiler->Compile(Source, strlen(Source), "check.hlsl", nullptr, nullptr, "main", Target, Flags, 0, &Code, &Errors);
    if (Errors)
        Errors->Release();
    return Code;
}

static
VOID
DcCaseCompile(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    static const struct
    {
        PCSTR Key;
        PCSTR Source;
        PCSTR Entry;
        PCSTR Target;
        UINT Flags;
    } Cases[] =
    {
        { "vs50", DcVertexSource, "main", "vs_5_0", 0 },
        { "vs40", DcVertexSource, "main", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 },
        { "ps50", DcPixelSource, "main", "ps_5_0", 0 },
        { "ps40", DcPixelSource, "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 },
        { "cs50", DcComputeSource, "main", "cs_5_0", 0 },
        { "vs20", "float4 main(float4 p : POSITION) : POSITION { return p * 2; }", "main", "vs_2_0", 0 },
        { "ps30", "float4 c; float4 main() : COLOR { return c; }", "main", "ps_3_0", 0 },
        { "ps40l91", "float4 c; float4 main() : SV_Target { return c; }", "main", "ps_4_0_level_9_1", 0 },
        { "debug", DcPixelSource, "main", "ps_5_0", D3DCOMPILE_DEBUG },
        { "skipopt", DcPixelSource, "main", "ps_5_0", D3DCOMPILE_SKIP_OPTIMIZATION },
        { "rowmajor", DcVertexSource, "main", "vs_5_0", D3DCOMPILE_PACK_MATRIX_ROW_MAJOR },
        { "strict", DcPixelSource, "main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS },
        { "syntax", "float4 main( : SV_Target { return 0; }", "main", "ps_5_0", 0 },
        { "undeclared", "float4 main() : SV_Target { return missing; }", "main", "ps_5_0", 0 },
        { "warning", "float2 main(float4 v : V) : SV_Target { float2 x = v; return x; }", "main", "ps_5_0", 0 },
        { "warnerror", "float2 main(float4 v : V) : SV_Target { float2 x = v; return x; }", "main", "ps_5_0",
          D3DCOMPILE_WARNINGS_ARE_ERRORS },
        { "badprofile", "float4 main() : SV_Target { return 0; }", "main", "vs_9_9", 0 },
        { "noentry", "float4 main() : SV_Target { return 0; }", "other", "ps_5_0", 0 },
        { "lib", "export float f(float x) { return x * 2; }", "", "lib_5_0", 0 },
        { "fx50", "float4 c; technique11 T { pass P { } }", nullptr, "fx_5_0", 0 },
        { "fx40", "float4 c; BlendState B { BlendEnable[0] = TRUE; }; technique10 T { pass P { SetBlendState(B, float4(0, 0, 0, 0), 0xFFFFFFFF); } }", nullptr, "fx_4_0", 0 },
        { "fx40error", "BlendState B { Bogus = 1; };", nullptr, "fx_4_0", 0 },
        { "errordirective", "#error stop here\nfloat4 main() : SV_Target { return 0; }", "main", "ps_5_0", 0 },
    };

    for (const auto& Case : Cases)
    {
        ID3DBlob* Code = nullptr;
        ID3DBlob* Errors = nullptr;
        HRESULT hr;

        hr = Compiler->Compile(Case.Source, strlen(Case.Source), "check.hlsl", nullptr, nullptr, Case.Entry, Case.Target,
                               Case.Flags, 0, &Code, &Errors);
        DcAddCompile(Lines, (std::string("compile.") + Case.Key).c_str(), hr, Code, Errors, FALSE);
        if (Code)
            Code->Release();
        if (Errors)
            Errors->Release();
    }

    /* A null file name, then the same through D3DCompile2 */
    {
        static const char Source[] = "float4 main() : SV_Target { return missing; }";
        ID3DBlob* Code = nullptr;
        ID3DBlob* Errors = nullptr;
        HRESULT hr;

        hr = Compiler->Compile(Source, sizeof(Source) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &Code, &Errors);
        DcAddCompile(Lines, "compile.nullname", hr, Code, Errors, FALSE);
        if (Errors)
            Errors->Release();
        Errors = nullptr;

        hr = Compiler->Compile2(DcPixelSource, sizeof(DcPixelSource) - 1, "two.hlsl", nullptr, nullptr, "main", "ps_5_0", 0, 0,
                                0, nullptr, 0, &Code, &Errors);
        DcAddCompile(Lines, "compile2", hr, Code, Errors, FALSE);
        if (Code)
            Code->Release();
        if (Errors)
            Errors->Release();
    }

    /* Argument checks */
    {
        ID3DBlob* Code = nullptr;
        ID3DBlob* Errors = nullptr;

        Lines.push_back({ "compile.nulldata", DcHr(Compiler->Compile(nullptr, 10, "x", nullptr, nullptr, "main", "ps_5_0", 0, 0,
                                                                     &Code, &Errors)) });
        if (Errors)
            Errors->Release();
        Errors = nullptr;
        Lines.push_back({ "compile.nullcode", DcHr(Compiler->Compile(DcPixelSource, sizeof(DcPixelSource) - 1, "x", nullptr,
                                                                     nullptr, "main", "ps_5_0", 0, 0, nullptr, &Errors)) });
        if (Errors)
            Errors->Release();
        Errors = nullptr;
        Lines.push_back({ "compile.nullerrors", DcHr(Compiler->Compile("float4 main() : SV_Target { return missing; }", 45, "x",
                                                                       nullptr, nullptr, "main", "ps_5_0", 0, 0, &Code,
                                                                       nullptr)) });
    }

    /* Macros and an include handler */
    {
        static const char Source[] =
            "#include \"inc.h\"\n"
            "float4 main() : SV_Target { return INC_VALUE + EXTRA; }\n";
        D3D_SHADER_MACRO Macros[] = { { "EXTRA", "4" }, { nullptr, nullptr } };
        DcInclude Include;
        ID3DBlob* Code = nullptr;
        ID3DBlob* Errors = nullptr;
        HRESULT hr;

        hr = Compiler->Compile(Source, sizeof(Source) - 1, "main.hlsl", Macros, &Include, "main", "ps_5_0", 0, 0, &Code, &Errors);
        DcAddCompile(Lines, "compile.include", hr, Code, Errors, FALSE);
        Lines.push_back({ "compile.include.calls", Include.Log });
        if (Code)
            Code->Release();
        if (Errors)
            Errors->Release();
        Errors = nullptr;
        Code = nullptr;

        hr = Compiler->Compile(Source, sizeof(Source) - 1, "main.hlsl", Macros, nullptr, "main", "ps_5_0", 0, 0, &Code, &Errors);
        DcAddCompile(Lines, "compile.noinclude", hr, Code, Errors, FALSE);
        if (Errors)
            Errors->Release();
        Errors = nullptr;

        hr = Compiler->Compile(Source, sizeof(Source) - 1, "main.hlsl", Macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
                               "ps_5_0", 0, 0, &Code, &Errors);
        DcAddCompile(Lines, "compile.stdinclude.missing", hr, Code, Errors, FALSE);
        if (Errors)
            Errors->Release();
    }
}

static
VOID
DcCaseFiles(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    WCHAR Folder[MAX_PATH];
    WCHAR Path[MAX_PATH];
    CHAR NarrowPath[MAX_PATH];
    ID3DBlob* Blob = nullptr;
    ID3DBlob* Errors = nullptr;
    HANDLE File;
    DWORD Written;
    HRESULT hr;

    GetTempPathW(_countof(Folder), Folder);
    wcscat_s(Folder, L"d3dcompilercheck");
    CreateDirectoryW(Folder, nullptr);

    /* A shader on disk that includes a header next to it */
    swprintf_s(Path, L"%s\\header.h", Folder);
    File = CreateFileW(Path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    WriteFile(File, "#define FROM_HEADER 0.5\n", 24, &Written, nullptr);
    CloseHandle(File);
    swprintf_s(Path, L"%s\\shader.hlsl", Folder);
    File = CreateFileW(Path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    WriteFile(File, "#include \"header.h\"\nfloat4 main() : SV_Target { return FROM_HEADER; }\n", 70, &Written, nullptr);
    CloseHandle(File);

    hr = Compiler->CompileFromFile(Path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &Blob, &Errors);
    DcAddCompile(Lines, "fromfile", hr, Blob, Errors, FALSE);
    if (Errors)
        Errors->Release();
    Errors = nullptr;

    if (Blob)
    {
        WCHAR Out[MAX_PATH];
        ID3DBlob* Back = nullptr;

        swprintf_s(Out, L"%s\\out.bin", Folder);
        DeleteFileW(Out);
        Lines.push_back({ "write.new", DcHr(Compiler->WriteFile(Blob, Out, FALSE)) });
        Lines.push_back({ "write.exists.nooverwrite", DcHr(Compiler->WriteFile(Blob, Out, FALSE)) });
        Lines.push_back({ "write.exists.overwrite", DcHr(Compiler->WriteFile(Blob, Out, TRUE)) });
        hr = Compiler->ReadFile(Out, &Back);
        Lines.push_back({ "read", DcHr(hr) });
        if (Back)
        {
            Lines.push_back({ "read.same", Back->GetBufferSize() == Blob->GetBufferSize() &&
                                                   memcmp(Back->GetBufferPointer(), Blob->GetBufferPointer(),
                                                          Blob->GetBufferSize()) == 0 ? "yes" : "no" });
            Back->Release();
        }
        Blob->Release();
        Blob = nullptr;
    }

    swprintf_s(Path, L"%s\\missing.hlsl", Folder);
    hr = Compiler->CompileFromFile(Path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &Blob, &Errors);
    DcAddCompile(Lines, "fromfile.missing", hr, Blob, Errors, FALSE);
    if (Errors)
        Errors->Release();
    Lines.push_back({ "read.missing", DcHr(Compiler->ReadFile(Path, &Blob)) });

    /* The include error text names the path it looked in */
    WideCharToMultiByte(CP_ACP, 0, Folder, -1, NarrowPath, sizeof(NarrowPath), nullptr, nullptr);
    {
        static const char Source[] = "#include \"nothere.h\"\nfloat4 main() : SV_Target { return 0; }\n";
        std::string Name = std::string(NarrowPath) + "\\virtual.hlsl";
        ID3DBlob* Code = nullptr;

        Errors = nullptr;
        hr = Compiler->Compile(Source, sizeof(Source) - 1, Name.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
                               "ps_5_0", 0, 0, &Code, &Errors);
        Lines.push_back({ "stdinclude.relative.hr", DcHr(hr) });
        Lines.push_back({ "~stdinclude.relative.errors", DcBlobText(Errors) });
        if (Errors)
            Errors->Release();
    }
}

static
VOID
DcCasePreprocess(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    static const char Source[] =
        "#define A(x) (x + 1)\n"
        "#include \"inc.h\"\n"
        "float f = A(2) * INC_VALUE;\n"
        "#if 0\n"
        "hidden\n"
        "#endif\n"
        "/* comment */ float g; // line\n";
    DcInclude Include;
    ID3DBlob* Text = nullptr;
    ID3DBlob* Errors = nullptr;
    HRESULT hr;

    hr = Compiler->Preprocess(Source, sizeof(Source) - 1, "pre.hlsl", nullptr, &Include, &Text, &Errors);
    Lines.push_back({ "preprocess.hr", DcHr(hr) });
    Lines.push_back({ "preprocess.text", DcBlobText(Text) });
    Lines.push_back({ "preprocess.errors", DcBlobText(Errors) });
    if (Text)
        Text->Release();
    if (Errors)
        Errors->Release();
    Text = Errors = nullptr;

    hr = Compiler->Preprocess("#error bad\n", 11, "pre.hlsl", nullptr, nullptr, &Text, &Errors);
    Lines.push_back({ "preprocess.error.hr", DcHr(hr) });
    Lines.push_back({ "preprocess.error.text", Text ? "yes" : "no" });
    Lines.push_back({ "~preprocess.error.errors", DcBlobText(Errors) });
    if (Text)
        Text->Release();
    if (Errors)
        Errors->Release();
}

static
VOID
DcCaseBlobs(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    static const D3D_BLOB_PART Parts[] =
    {
        D3D_BLOB_INPUT_SIGNATURE_BLOB, D3D_BLOB_OUTPUT_SIGNATURE_BLOB, D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB,
        D3D_BLOB_PATCH_CONSTANT_SIGNATURE_BLOB, D3D_BLOB_ALL_SIGNATURE_BLOB, D3D_BLOB_DEBUG_INFO, D3D_BLOB_LEGACY_SHADER,
        D3D_BLOB_XNA_PREPASS_SHADER, D3D_BLOB_XNA_SHADER, D3D_BLOB_PDB, D3D_BLOB_PRIVATE_DATA, D3D_BLOB_ROOT_SIGNATURE,
        D3D_BLOB_DEBUG_NAME, D3D_BLOB_TEST_ALTERNATE_SHADER, D3D_BLOB_TEST_COMPILE_DETAILS, D3D_BLOB_TEST_COMPILE_PERF,
        D3D_BLOB_TEST_COMPILE_REPORT,
    };
    ID3DBlob* Blob = nullptr;
    ID3DBlob* Code;
    ID3DBlob* Debug;
    HRESULT hr;

    hr = Compiler->CreateBlob(0, &Blob);
    Lines.push_back({ "createblob.0", DcHr(hr) + (Blob ? DcFormat(" size %Iu ptr %s", Blob->GetBufferSize(),
                                                                Blob->GetBufferPointer() ? "set" : "null") : "") });
    if (Blob)
    {
        IUnknown* Unknown = nullptr;

        Lines.push_back({ "createblob.qi.blob", DcHr(Blob->QueryInterface(__uuidof(ID3DBlob), (void**)&Unknown)) });
        if (Unknown)
            Unknown->Release();
        Lines.push_back({ "createblob.release", DcFormat("%lu", Blob->Release()) });
    }
    Blob = nullptr;
    hr = Compiler->CreateBlob(33, &Blob);
    Lines.push_back({ "createblob.33", DcHr(hr) + (Blob ? DcFormat(" size %Iu", Blob->GetBufferSize()) : "") });
    if (Blob)
    {
        BYTE Zero[33] = {};

        Lines.push_back({ "~createblob.zeroed", memcmp(Blob->GetBufferPointer(), Zero, 33) == 0 ? "yes" : "no" });
        Blob->Release();
    }
    Lines.push_back({ "createblob.null", DcHr(Compiler->CreateBlob(4, nullptr)) });

    Code = DcCompileSimple(Compiler, DcVertexSource, "vs_5_0", 0);
    Debug = DcCompileSimple(Compiler, DcPixelSource, "ps_5_0", D3DCOMPILE_DEBUG);
    if (Code == nullptr || Debug == nullptr)
    {
        Lines.push_back({ "blobs", "compile failed" });
        return;
    }

    for (D3D_BLOB_PART Part : Parts)
    {
        for (ID3DBlob* Source : { Code, Debug })
        {
            CHAR Key[64];

            Blob = nullptr;
            hr = Compiler->GetBlobPart(Source->GetBufferPointer(), Source->GetBufferSize(), Part, 0, &Blob);
            snprintf(Key, sizeof(Key), "getblobpart.%s.%d", Source == Code ? "plain" : "debug", Part);
            Lines.push_back({ Key, DcHr(hr) });
            if (Blob)
            {
                Lines.push_back({ std::string("~") + Key + ".chunks", DcChunks(Blob->GetBufferPointer(), Blob->GetBufferSize()) });
                if (Part == D3D_BLOB_INPUT_SIGNATURE_BLOB || Part == D3D_BLOB_OUTPUT_SIGNATURE_BLOB)
                    Lines.push_back({ std::string(Key) + ".chunks", DcChunks(Blob->GetBufferPointer(), Blob->GetBufferSize()) });
                Blob->Release();
            }
        }
    }

    Blob = nullptr;
    Lines.push_back({ "getblobpart.flags", DcHr(Compiler->GetBlobPart(Code->GetBufferPointer(), Code->GetBufferSize(),
                                                                      D3D_BLOB_INPUT_SIGNATURE_BLOB, 1, &Blob)) });
    if (Blob)
        Blob->Release();
    Blob = nullptr;
    Lines.push_back({ "getblobpart.garbage", DcHr(Compiler->GetBlobPart("garbagegarbagegarbagegarbage1234", 32,
                                                                        D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &Blob)) });
    if (Blob)
        Blob->Release();
    Blob = nullptr;
    Lines.push_back({ "getblobpart.null", DcHr(Compiler->GetBlobPart(nullptr, 0, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &Blob)) });

    /* Signature exports, compared byte for byte against each compiler's own GetBlobPart */
    for (int Which = 0; Which < 3; Which++)
    {
        static const PCSTR Names[] = { "input", "output", "inputandoutput" };
        PFN_GET_SIGNATURE Get = Which == 0 ? Compiler->GetInputSignature :
                                Which == 1 ? Compiler->GetOutputSignature : Compiler->GetInputAndOutputSignature;

        Blob = nullptr;
        hr = Get(Code->GetBufferPointer(), Code->GetBufferSize(), &Blob);
        Lines.push_back({ std::string("signature.") + Names[Which], DcHr(hr) + (Blob ? " " + DcChunks(Blob->GetBufferPointer(),
                                                                                                   Blob->GetBufferSize()) : "") });
        if (Blob)
            Blob->Release();
    }

    /* Stripping */
    {
        static const UINT StripFlags[] =
        {
            0, D3DCOMPILER_STRIP_REFLECTION_DATA, D3DCOMPILER_STRIP_DEBUG_INFO, D3DCOMPILER_STRIP_TEST_BLOBS,
            D3DCOMPILER_STRIP_PRIVATE_DATA, D3DCOMPILER_STRIP_ROOT_SIGNATURE,
            D3DCOMPILER_STRIP_REFLECTION_DATA | D3DCOMPILER_STRIP_DEBUG_INFO,
        };

        for (UINT Flags : StripFlags)
        {
            Blob = nullptr;
            hr = Compiler->Strip(Debug->GetBufferPointer(), Debug->GetBufferSize(), Flags, &Blob);
            Lines.push_back({ DcFormat("strip.%u", Flags), DcHr(hr) });
            if (Blob)
            {
                Lines.push_back({ DcFormat("~strip.%u.chunks", Flags), DcChunks(Blob->GetBufferPointer(), Blob->GetBufferSize()) });
                Blob->Release();
            }
        }
        Blob = nullptr;
        Lines.push_back({ "strip.null", DcHr(Compiler->Strip(nullptr, 0, 0, &Blob)) });
    }

    /* Private data in and out */
    {
        static const char Private[] = "private bytes";
        ID3DBlob* Back = nullptr;

        Blob = nullptr;
        hr = Compiler->SetBlobPart(Code->GetBufferPointer(), Code->GetBufferSize(), D3D_BLOB_PRIVATE_DATA, 0, Private,
                                   sizeof(Private), &Blob);
        Lines.push_back({ "setblobpart.private", DcHr(hr) });
        if (Blob)
        {
            Lines.push_back({ "~setblobpart.private.chunks", DcChunks(Blob->GetBufferPointer(), Blob->GetBufferSize()) });
            hr = Compiler->GetBlobPart(Blob->GetBufferPointer(), Blob->GetBufferSize(), D3D_BLOB_PRIVATE_DATA, 0, &Back);
            Lines.push_back({ "setblobpart.private.back", DcHr(hr) + (Back ? " " + DcBlobText(Back) : "") });
            if (Back)
                Back->Release();
            Back = nullptr;
            hr = Compiler->Strip(Blob->GetBufferPointer(), Blob->GetBufferSize(), D3DCOMPILER_STRIP_PRIVATE_DATA, &Back);
            if (Back)
            {
                Lines.push_back({ "~setblobpart.private.stripped", DcChunks(Back->GetBufferPointer(), Back->GetBufferSize()) });
                Back->Release();
            }
            Blob->Release();
        }
        Blob = nullptr;
        Lines.push_back({ "setblobpart.input", DcHr(Compiler->SetBlobPart(Code->GetBufferPointer(), Code->GetBufferSize(),
                                                                          D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, Private,
                                                                          sizeof(Private), &Blob)) });
        if (Blob)
            Blob->Release();
    }

    /* Debug info */
    for (ID3DBlob* Source : { Code, Debug })
    {
        Blob = nullptr;
        hr = Compiler->GetDebugInfo(Source->GetBufferPointer(), Source->GetBufferSize(), &Blob);
        Lines.push_back({ Source == Code ? "debuginfo.plain" : "debuginfo.debug", DcHr(hr) });
        if (Blob)
            Blob->Release();
    }

    Code->Release();
    Debug->Release();
}

static
std::string
DcTypeText(
    _In_ ID3D11ShaderReflectionType* Type,
    _In_ int Depth)
{
    D3D11_SHADER_TYPE_DESC Desc;
    std::string Text;

    if (FAILED(Type->GetDesc(&Desc)))
        return "type failed";

    Text = DcFormat("class %d type %d rows %u cols %u elements %u members %u offset %u name %s", Desc.Class, Desc.Type, Desc.Rows,
                    Desc.Columns, Desc.Elements, Desc.Members, Desc.Offset, Desc.Name ? Desc.Name : "(null)");
    for (UINT Index = 0; Index < Desc.Members && Depth < 4; Index++)
    {
        Text += DcFormat(" {%s: ", Type->GetMemberTypeName(Index));
        Text += DcTypeText(Type->GetMemberTypeByIndex(Index), Depth + 1);
        Text += "}";
    }

    return Text;
}

static
VOID
DcReflectLines(
    _In_ DC_COMPILER* Compiler,
    _In_z_ PCSTR Name,
    _In_ ID3DBlob* Code,
    _Inout_ DC_LINES& Lines)
{
    ID3D11ShaderReflection* Reflection = nullptr;
    D3D11_SHADER_DESC Desc;
    std::string Key = std::string("reflect.") + Name;
    HRESULT hr;

    hr = Compiler->Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), IID_ID3D11ShaderReflection, (void**)&Reflection);
    Lines.push_back({ Key, DcHr(hr) });
    if (FAILED(hr))
        return;

    Reflection->GetDesc(&Desc);
    Lines.push_back({ Key + ".desc", DcFormat("version %X cbs %u res %u in %u out %u flags %X prim %d", Desc.Version,
                                              Desc.ConstantBuffers, Desc.BoundResources, Desc.InputParameters,
                                              Desc.OutputParameters, Desc.Flags, Desc.InputPrimitive) });
    Lines.push_back({ "~" + Key + ".stats", DcFormat("instr %u temps %u float %u int %u uint %u static %u dynamic %u tex %u/%u "
                                                     "creator %s", Desc.InstructionCount, Desc.TempRegisterCount,
                                                     Desc.FloatInstructionCount, Desc.IntInstructionCount,
                                                     Desc.UintInstructionCount, Desc.StaticFlowControlCount,
                                                     Desc.DynamicFlowControlCount, Desc.TextureNormalInstructions,
                                                     Desc.TextureLoadInstructions, Desc.Creator ? Desc.Creator : "(null)") });

    for (UINT Index = 0; Index < Desc.ConstantBuffers; Index++)
    {
        ID3D11ShaderReflectionConstantBuffer* Buffer = Reflection->GetConstantBufferByIndex(Index);
        D3D11_SHADER_BUFFER_DESC BufferDesc;

        Buffer->GetDesc(&BufferDesc);
        Lines.push_back({ Key + DcFormat(".cb%u", Index), DcFormat("%s type %d vars %u size %u flags %X", BufferDesc.Name,
                                                                  BufferDesc.Type, BufferDesc.Variables, BufferDesc.Size,
                                                                  BufferDesc.uFlags) });
        for (UINT Variable = 0; Variable < BufferDesc.Variables; Variable++)
        {
            ID3D11ShaderReflectionVariable* Var = Buffer->GetVariableByIndex(Variable);
            D3D11_SHADER_VARIABLE_DESC VarDesc;

            Var->GetDesc(&VarDesc);
            Lines.push_back({ Key + DcFormat(".cb%u.var%u", Index, Variable),
                              DcFormat("%s offset %u size %u texture %u/%u sampler %u/%u default %s", VarDesc.Name,
                                       VarDesc.StartOffset, VarDesc.Size, VarDesc.StartTexture, VarDesc.TextureSize,
                                       VarDesc.StartSampler, VarDesc.SamplerSize, VarDesc.DefaultValue ? "yes" : "no") });
            Lines.push_back({ "~" + Key + DcFormat(".cb%u.var%u.flags", Index, Variable), DcFormat("%X", VarDesc.uFlags) });
            Lines.push_back({ Key + DcFormat(".cb%u.var%u.type", Index, Variable), DcTypeText(Var->GetType(), 0) });
            Lines.push_back({ Key + DcFormat(".cb%u.var%u.buffer", Index, Variable), Var->GetBuffer() == Buffer ? "same" : "other" });
        }
    }

    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        D3D11_SHADER_INPUT_BIND_DESC Bind;

        Reflection->GetResourceBindingDesc(Index, &Bind);
        Lines.push_back({ Key + DcFormat(".res%u", Index), DcFormat("%s type %d point %u count %u flags %X return %d dim %d "
                                                                   "samples %u", Bind.Name, Bind.Type, Bind.BindPoint,
                                                                   Bind.BindCount, Bind.uFlags, Bind.ReturnType,
                                                                   Bind.Dimension, Bind.NumSamples) });
    }

    for (UINT Index = 0; Index < Desc.InputParameters + Desc.OutputParameters; Index++)
    {
        D3D11_SIGNATURE_PARAMETER_DESC Param;
        BOOL Input = Index < Desc.InputParameters;

        if (Input)
            Reflection->GetInputParameterDesc(Index, &Param);
        else
            Reflection->GetOutputParameterDesc(Index - Desc.InputParameters, &Param);
        Lines.push_back({ Key + DcFormat(".%s%u", Input ? "in" : "out", Index), DcFormat("%s%u reg %u sv %d type %d mask %X "
                                                                                        "stream %u minp %d", Param.SemanticName,
                                                                                        Param.SemanticIndex, Param.Register,
                                                                                        Param.SystemValueType, Param.ComponentType,
                                                                                        Param.Mask, Param.Stream,
                                                                                        Param.MinPrecision) });
        Lines.push_back({ "~" + Key + DcFormat(".%s%u.rw", Input ? "in" : "out", Index), DcFormat("%X", Param.ReadWriteMask) });
    }

    /* Lookups by name, including ones that are not there */
    {
        ID3D11ShaderReflectionConstantBuffer* Missing = Reflection->GetConstantBufferByName("nothere");
        ID3D11ShaderReflectionVariable* MissingVar = Reflection->GetVariableByName("nothere");
        ID3D11ShaderReflectionConstantBuffer* OutOfRange = Reflection->GetConstantBufferByIndex(99);
        D3D11_SHADER_BUFFER_DESC BufferDesc;
        D3D11_SHADER_VARIABLE_DESC VarDesc;
        D3D11_SHADER_INPUT_BIND_DESC Bind;
        UINT X = 0;
        UINT Y = 0;
        UINT Z = 0;
        UINT Total;

        Lines.push_back({ Key + ".missingcb", DcFormat("%s %s", Missing ? "object" : "null",
                                                       Missing ? DcHr(Missing->GetDesc(&BufferDesc)).c_str() : "") });
        Lines.push_back({ Key + ".missingvar", DcFormat("%s %s", MissingVar ? "object" : "null",
                                                        MissingVar ? DcHr(MissingVar->GetDesc(&VarDesc)).c_str() : "") });
        Lines.push_back({ Key + ".cbrange", DcFormat("%s %s", OutOfRange ? "object" : "null",
                                                     OutOfRange ? DcHr(OutOfRange->GetDesc(&BufferDesc)).c_str() : "") });
        Lines.push_back({ Key + ".missingvar.type", MissingVar && MissingVar->GetType() ? "object" : "null" });
        if (Desc.ConstantBuffers)
        {
            ID3D11ShaderReflectionConstantBuffer* First = Reflection->GetConstantBufferByIndex(0);
            ID3D11ShaderReflectionVariable* Range = First->GetVariableByIndex(99);

            First->GetDesc(&BufferDesc);
            Lines.push_back({ Key + ".byname", Reflection->GetConstantBufferByName(BufferDesc.Name) == First ? "same" : "other" });
            Lines.push_back({ Key + ".varrange", DcFormat("%s", Range ? "object" : "null") });
            if (BufferDesc.Variables)
            {
                ID3D11ShaderReflectionVariable* Var = First->GetVariableByIndex(0);

                Var->GetDesc(&VarDesc);
                Lines.push_back({ Key + ".varbyname", Reflection->GetVariableByName(VarDesc.Name) == Var ? "same" : "other" });
                Lines.push_back({ Key + ".cbvarbyname", First->GetVariableByName(VarDesc.Name) == Var ? "same" : "other" });
                Lines.push_back({ Key + ".typebyname", Var->GetType()->GetMemberTypeByName("x") ? "object" : "null" });
            }
        }
        Lines.push_back({ Key + ".bindbyname.missing", DcHr(Reflection->GetResourceBindingDescByName("nothere", &Bind)) });
        Lines.push_back({ Key + ".bindrange", DcHr(Reflection->GetResourceBindingDesc(99, &Bind)) });
        Lines.push_back({ Key + ".inrange", DcHr(Reflection->GetInputParameterDesc(99, nullptr)) });
        Total = Reflection->GetThreadGroupSize(&X, &Y, &Z);
        Lines.push_back({ Key + ".threads", DcFormat("%u %u %u %u", Total, X, Y, Z) });
        Lines.push_back({ "~" + Key + ".misc", DcFormat("mov %u movc %u conv %u bitwise %u slots %u sample %d requires %llX",
                                                        Reflection->GetMovInstructionCount(),
                                                        Reflection->GetMovcInstructionCount(),
                                                        Reflection->GetConversionInstructionCount(),
                                                        Reflection->GetBitwiseInstructionCount(),
                                                        Reflection->GetNumInterfaceSlots(),
                                                        Reflection->IsSampleFrequencyShader(),
                                                        Reflection->GetRequiresFlags()) });
        {
            D3D_FEATURE_LEVEL Level = {};
            HRESULT LevelResult = Reflection->GetMinFeatureLevel(&Level);

            Lines.push_back({ Key + ".minfl", DcHr(LevelResult) + DcFormat(" %X", Level) });
        }
    }

    {
        IUnknown* Other = nullptr;

        Lines.push_back({ Key + ".qi.d3d12", DcHr(Reflection->QueryInterface(IID_ID3D12ShaderReflection, (void**)&Other)) });
        if (Other)
            Other->Release();
        Other = nullptr;
        Lines.push_back({ Key + ".qi.unknown", DcHr(Reflection->QueryInterface(IID_IUnknown, (void**)&Other)) });
        if (Other)
            Other->Release();
    }

    Lines.push_back({ Key + ".release", DcFormat("%lu", Reflection->Release()) });
}

static
VOID
DcCaseReflect(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    static const struct
    {
        PCSTR Name;
        PCSTR Source;
        PCSTR Target;
        UINT Flags;
    } Shaders[] =
    {
        { "vs", DcVertexSource, "vs_5_0", 0 },
        { "vsrow", DcVertexSource, "vs_4_0", D3DCOMPILE_PACK_MATRIX_ROW_MAJOR },
        { "ps", DcPixelSource, "ps_5_0", 0 },
        { "ps40", DcPixelSource, "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 },
        { "cs", DcComputeSource, "cs_5_0", 0 },
    };

    for (const auto& Shader : Shaders)
    {
        /* The Windows compiler's output read by each reflector, then each compiler's output read by Windows */
        ID3DBlob* Code = DcCompileSimple(&DcRef, Shader.Source, Shader.Target, Shader.Flags);
        ID3DBlob* Own = DcCompileSimple(Compiler, Shader.Source, Shader.Target, Shader.Flags);

        if (Own)
        {
            DcReflectLines(&DcRef, (std::string("own.") + Shader.Name).c_str(), Own, Lines);
            Own->Release();
        }
        if (Code == nullptr)
        {
            Lines.push_back({ std::string("reflect.") + Shader.Name, "compile failed" });
            continue;
        }
        DcReflectLines(Compiler, Shader.Name, Code, Lines);

        /* The other reflection interfaces */
        if (strcmp(Shader.Name, "ps") == 0)
        {
            IUnknown* Object = nullptr;
            HRESULT hr;

            hr = Compiler->Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), IID_ID3D12ShaderReflection, (void**)&Object);
            Lines.push_back({ "reflect.d3d12", DcHr(hr) });
            if (Object)
            {
                ID3D12ShaderReflection* Reflection12 = static_cast<ID3D12ShaderReflection*>(Object);
                D3D12_SHADER_DESC Desc12;
                D3D12_SHADER_INPUT_BIND_DESC Bind12;

                Reflection12->GetDesc(&Desc12);
                Lines.push_back({ "reflect.d3d12.desc", DcFormat("cbs %u res %u", Desc12.ConstantBuffers, Desc12.BoundResources) });
                if (SUCCEEDED(Reflection12->GetResourceBindingDesc(0, &Bind12)))
                    Lines.push_back({ "reflect.d3d12.res0", DcFormat("%s space %u id %u", Bind12.Name, Bind12.Space, Bind12.uID) });
                Object->Release();
            }
            Object = nullptr;
            hr = Compiler->Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), DcIidD3D10Reflection, (void**)&Object);
            Lines.push_back({ "reflect.d3d10", DcHr(hr) });
            if (Object)
                Object->Release();
            Object = nullptr;
            hr = Compiler->Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), IID_IUnknown, (void**)&Object);
            Lines.push_back({ "reflect.iunknown", DcHr(hr) });
            if (Object)
                Object->Release();
            Object = nullptr;
            hr = Compiler->Reflect("garbagegarbagegarbagegarbage1234", 32, IID_ID3D11ShaderReflection, (void**)&Object);
            Lines.push_back({ "reflect.garbage", DcHr(hr) });
            if (Object)
                Object->Release();
            Object = nullptr;
            hr = Compiler->ReflectLibrary(Code->GetBufferPointer(), Code->GetBufferSize(), IID_ID3D11LibraryReflection,
                                          (void**)&Object);
            Lines.push_back({ "reflectlibrary.notlib", DcHr(hr) });
            if (Object)
                Object->Release();
        }

        Code->Release();
    }
}

static
VOID
DcCaseDisassemble(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    ID3DBlob* Code = DcCompileSimple(&DcRef, DcPixelSource, "ps_5_0", 0);
    ID3DBlob* Text = nullptr;
    HRESULT hr;

    if (Code == nullptr)
        return;

    for (UINT Flags : { 0u, (UINT)D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING, (UINT)D3D_DISASM_ENABLE_COLOR_CODE })
    {
        Text = nullptr;
        hr = Compiler->Disassemble(Code->GetBufferPointer(), Code->GetBufferSize(), Flags, "comment", &Text);
        Lines.push_back({ DcFormat("disassemble.%X", Flags), DcHr(hr) });
        if (Text)
        {
            Lines.push_back({ DcFormat("~disassemble.%X.text", Flags), DcBlobText(Text).substr(0, 600) });
            Lines.push_back({ DcFormat("disassemble.%X.terminated", Flags),
                              static_cast<const char*>(Text->GetBufferPointer())[Text->GetBufferSize() - 1] == 0 ? "yes" : "no" });
            Text->Release();
        }
    }
    Text = nullptr;
    Lines.push_back({ "disassemble.garbage", DcHr(Compiler->Disassemble("garbagegarbagegarbagegarbage1234", 32, 0, nullptr,
                                                                        &Text)) });
    if (Text)
        Text->Release();

    {
        SIZE_T Offsets[8] = {};
        SIZE_T Total = 0;

        hr = Compiler->GetTraceOffsets(Code->GetBufferPointer(), Code->GetBufferSize(), 0, 0, _countof(Offsets), Offsets, &Total);
        Lines.push_back({ "traceoffsets", DcHr(hr) + DcFormat(" total %Iu", Total) });
    }
    {
        SIZE_T Finish = 0;

        Text = nullptr;
        hr = Compiler->DisassembleRegion(Code->GetBufferPointer(), Code->GetBufferSize(), 0, nullptr, 0, 2, &Finish, &Text);
        Lines.push_back({ "disassembleregion", DcHr(hr) });
        if (Text)
            Text->Release();
    }

    Code->Release();
}

static
VOID
DcCaseCompress(
    _In_ DC_COMPILER* Compiler,
    _In_ DC_COMPILER* Other,
    _Inout_ DC_LINES& Lines)
{
    ID3DBlob* Shaders[2] = { DcCompileSimple(Compiler, DcVertexSource, "vs_5_0", 0),
                             DcCompileSimple(Compiler, DcPixelSource, "ps_5_0", 0) };
    D3D_SHADER_DATA Data[2];
    ID3DBlob* Packed = nullptr;
    HRESULT hr;

    if (Shaders[0] == nullptr || Shaders[1] == nullptr)
        return;

    for (UINT Index = 0; Index < 2; Index++)
    {
        Data[Index].pBytecode = Shaders[Index]->GetBufferPointer();
        Data[Index].BytecodeLength = Shaders[Index]->GetBufferSize();
    }

    hr = Compiler->Compress(2, Data, D3D_COMPRESS_SHADER_KEEP_ALL_PARTS, &Packed);
    Lines.push_back({ "compress", DcHr(hr) });
    if (Packed == nullptr)
        return;
    Lines.push_back({ "~compress.size", DcFormat("%Iu", Packed->GetBufferSize()) });

    /* Unpacked by this compiler and by the other one */
    for (DC_COMPILER* Unpacker : { Compiler, Other })
    {
        ID3DBlob* Out[2] = {};
        UINT Total = 0;
        std::string Key = Unpacker == Compiler ? "decompress.self" : "decompress.other";

        hr = Unpacker->Decompress(Packed->GetBufferPointer(), Packed->GetBufferSize(), 2, 0, nullptr, 0, Out, &Total);
        Lines.push_back({ Key, DcHr(hr) + DcFormat(" total %u", Total) });
        for (UINT Index = 0; Index < 2; Index++)
        {
            if (Out[Index])
            {
                Lines.push_back({ Key + DcFormat(".%u", Index), Out[Index]->GetBufferSize() == Data[Index].BytecodeLength &&
                                                                memcmp(Out[Index]->GetBufferPointer(), Data[Index].pBytecode,
                                                                       Data[Index].BytecodeLength) == 0 ? "same" : "different" });
                Out[Index]->Release();
            }
        }
    }

    {
        ID3DBlob* Out[1] = {};
        UINT Indices[1] = { 1 };
        UINT Total = 0;

        hr = Compiler->Decompress(Packed->GetBufferPointer(), Packed->GetBufferSize(), 1, 0, Indices, 0, Out, &Total);
        Lines.push_back({ "decompress.index", DcHr(hr) + DcFormat(" total %u size %Iu", Total,
                                                                 Out[0] ? Out[0]->GetBufferSize() : 0) });
        if (Out[0])
            Out[0]->Release();
        Out[0] = nullptr;
        hr = Compiler->Decompress(Packed->GetBufferPointer(), Packed->GetBufferSize(), 1, 5, nullptr, 0, Out, &Total);
        Lines.push_back({ "decompress.range", DcHr(hr) + DcFormat(" total %u", Total) });
        if (Out[0])
            Out[0]->Release();
        Out[0] = nullptr;
        hr = Compiler->Decompress("garbagegarbagegarbagegarbage1234", 32, 1, 0, nullptr, 0, Out, &Total);
        Lines.push_back({ "decompress.garbage", DcHr(hr) });
        if (Out[0])
            Out[0]->Release();
    }

    Packed->Release();
    Shaders[0]->Release();
    Shaders[1]->Release();
}

static
VOID
DcCaseLinker(
    _In_ DC_COMPILER* Compiler,
    _Inout_ DC_LINES& Lines)
{
    ID3DBlob* Code = DcCompileSimple(Compiler, DcPixelSource, "ps_5_0", 0);
    ID3D11Module* Module = nullptr;
    ID3D11Linker* Linker = nullptr;
    ID3D11FunctionLinkingGraph* Graph = nullptr;
    HRESULT hr;

    if (Code)
    {
        hr = Compiler->LoadModule(Code->GetBufferPointer(), Code->GetBufferSize(), &Module);
        Lines.push_back({ "loadmodule.shader", DcHr(hr) });
        if (Module)
            Module->Release();
        Code->Release();
    }

    hr = Compiler->CreateLinker(&Linker);
    Lines.push_back({ "createlinker", DcHr(hr) + (Linker ? " object" : "") });
    if (Linker)
        Linker->Release();
    hr = Compiler->CreateGraph(0, &Graph);
    Lines.push_back({ "creategraph", DcHr(hr) + (Graph ? " object" : "") });
    if (Graph)
        Graph->Release();
}

static
VOID
DcRun(
    _In_ DC_COMPILER* Compiler,
    _In_ DC_COMPILER* Other,
    _Inout_ DC_LINES& Lines)
{
    DcCaseCompile(Compiler, Lines);
    DcCaseFiles(Compiler, Lines);
    DcCasePreprocess(Compiler, Lines);
    DcCaseBlobs(Compiler, Lines);
    DcCaseReflect(Compiler, Lines);
    DcCaseDisassemble(Compiler, Lines);
    DcCaseCompress(Compiler, Other, Lines);
    DcCaseLinker(Compiler, Lines);
}

static
BOOL
DcLoad(
    _In_z_ PCWSTR Path,
    _Out_ DC_COMPILER* Compiler)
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
    DcResolve(Compiler);
    return TRUE;
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    PCWSTR RefPath = L"C:\\Windows\\System32\\d3dcompiler_47.dll";
    PCWSTR TestPath = L"d3dcompiler_47.dll";
    DC_LINES RefLines;
    DC_LINES TestLines;
    SIZE_T Index;

    setvbuf(stdout, nullptr, _IONBF, 0);
    for (int Arg = 1; Arg < argc; Arg++)
    {
        if (_wcsicmp(argv[Arg], L"-ref") == 0 && Arg + 1 < argc)
            RefPath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-test") == 0 && Arg + 1 < argc)
            TestPath = argv[++Arg];
        else if (_wcsicmp(argv[Arg], L"-all") == 0)
            DcShowAll = TRUE;
    }

    if (!DcLoad(RefPath, &DcRef) || !DcLoad(TestPath, &DcTest))
        return 2;
    if (DcRef.Module == DcTest.Module)
        printf("note: both paths load the same module\n");

    DcRun(&DcRef, &DcTest, RefLines);
    DcRun(&DcTest, &DcRef, TestLines);

    /* Keys in the reference's order, then any only the tested compiler printed */
    for (const auto& Line : TestLines)
    {
        BOOL Known = FALSE;

        for (const auto& RefLine : RefLines)
            Known = Known || RefLine.first == Line.first;
        if (!Known)
            RefLines.push_back({ Line.first, "(missing)" });
    }

    for (Index = 0; Index < RefLines.size(); Index++)
    {
        const std::string& Key = RefLines[Index].first;
        const std::string& RefValue = RefLines[Index].second;
        std::string TestValue = "(missing)";
        BOOL Informational = Key[0] == '~';

        for (const auto& Line : TestLines)
        {
            if (Line.first == Key)
            {
                TestValue = Line.second;
                break;
            }
        }

        if (RefValue == TestValue)
        {
            if (DcShowAll)
                printf("%s: %s\n", Key.c_str(), RefValue.c_str());
            continue;
        }

        if (!Informational)
            DcMismatches++;
        printf("%s %s:\n    ref:  %s\n    test: %s\n", Informational ? "info" : "MISMATCH", Key.c_str(), RefValue.c_str(),
               TestValue.c_str());
    }

    printf("mismatches: %u\n", DcMismatches);
    return DcMismatches ? 1 : 0;
}
