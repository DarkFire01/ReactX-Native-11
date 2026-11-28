/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL compilation and preprocessing through vkd3d-shader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "d3dcompiler.hpp"

#include <stdio.h>
#include <string>
#include <vector>

/* A file the include bridge opened, and where it lives for the files it includes in turn */
typedef struct _DC_OPEN_FILE
{
    const char* Data;
    std::string Directory;
    BOOL Owned;
} DC_OPEN_FILE;

typedef struct _DC_INCLUDE_CONTEXT
{
    ID3DInclude* Include;
    BOOL Standard;
    std::string RootDirectory;
    std::vector<DC_OPEN_FILE> Files;
} DC_INCLUDE_CONTEXT;

/* Everything one compile or preprocess call hands vkd3d-shader */
typedef struct _DC_REQUEST
{
    std::string SourceName;
    std::vector<vkd3d_shader_macro> Macros;
    DC_INCLUDE_CONTEXT Includes;
    vkd3d_shader_preprocess_info Preprocess;
} DC_REQUEST;

HRESULT
DcResultFromVkd3d(
    _In_ int Result)
{
    switch (Result)
    {
        case VKD3D_OK:
            return S_OK;
        case VKD3D_ERROR_OUT_OF_MEMORY:
            return E_OUTOFMEMORY;
        case VKD3D_ERROR_INVALID_ARGUMENT:
            return E_INVALIDARG;
        case VKD3D_ERROR_NOT_IMPLEMENTED:
            return E_NOTIMPL;
        default:
            return E_FAIL;
    }
}

static
std::string
DcDirectoryOf(
    _In_ const std::string& Path)
{
    size_t Slash = Path.find_last_of("\\/");

    return Slash == std::string::npos ? std::string() : Path.substr(0, Slash + 1);
}

/* Reads a whole file into a heap buffer, for the standard include handler */
static
BOOL
DcReadWholeFile(
    _In_ const std::string& Path,
    _Outptr_result_bytebuffer_(*Size) char** Data,
    _Out_ UINT* Size)
{
    LARGE_INTEGER Length;
    HANDLE File;
    DWORD Read = 0;
    BOOL Result = FALSE;

    *Data = nullptr;
    *Size = 0;
    File = CreateFileA(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    if (GetFileSizeEx(File, &Length) && Length.QuadPart < 0x7FFFFFFF)
    {
        *Data = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Length.QuadPart + 1));
        if (*Data && ReadFile(File, *Data, (DWORD)Length.QuadPart, &Read, nullptr) && Read == (DWORD)Length.QuadPart)
        {
            *Size = Read;
            Result = TRUE;
        }
        else if (*Data)
        {
            HeapFree(GetProcessHeap(), 0, *Data);
            *Data = nullptr;
        }
    }

    CloseHandle(File);
    return Result;
}

static
int
DcOpenInclude(
    _In_z_ const char* FileName,
    _In_ bool Local,
    _In_opt_ const char* ParentData,
    _In_ void* Context,
    _Out_ vkd3d_shader_code* Out)
{
    DC_INCLUDE_CONTEXT* Includes = static_cast<DC_INCLUDE_CONTEXT*>(Context);
    DC_OPEN_FILE Opened;

    Opened.Owned = FALSE;
    if (Includes->Standard)
    {
        std::string Base = Includes->RootDirectory;
        std::string Path;
        char* Data;
        UINT Size;

        for (const DC_OPEN_FILE& File : Includes->Files)
        {
            if (File.Data == ParentData)
                Base = File.Directory;
        }

        /* Next to the including file, then as given */
        Path = Base + FileName;
        if (!DcReadWholeFile(Path, &Data, &Size))
        {
            Path = FileName;
            if (!DcReadWholeFile(Path, &Data, &Size))
                return VKD3D_ERROR;
        }

        Opened.Data = Data;
        Opened.Directory = DcDirectoryOf(Path);
        Opened.Owned = TRUE;
        Out->code = Data;
        Out->size = Size;
    }
    else if (Includes->Include)
    {
        LPCVOID Data = nullptr;
        UINT Size = 0;

        if (FAILED(Includes->Include->Open(Local ? D3D_INCLUDE_LOCAL : D3D_INCLUDE_SYSTEM, FileName, ParentData, &Data,
                                           &Size)))
        {
            return VKD3D_ERROR;
        }

        Opened.Data = static_cast<const char*>(Data);
        Out->code = Data;
        Out->size = Size;
    }
    else
    {
        return VKD3D_ERROR;
    }

    Includes->Files.push_back(Opened);
    return VKD3D_OK;
}

static
void
DcCloseInclude(
    _In_ const vkd3d_shader_code* Code,
    _In_ void* Context)
{
    DC_INCLUDE_CONTEXT* Includes = static_cast<DC_INCLUDE_CONTEXT*>(Context);

    for (DC_OPEN_FILE& File : Includes->Files)
    {
        if (File.Data != Code->code)
            continue;

        if (File.Owned)
            HeapFree(GetProcessHeap(), 0, const_cast<char*>(File.Data));
        else
            Includes->Include->Close(Code->code);

        /* Keep the entry for its directory; only the data is gone */
        File.Data = nullptr;
        return;
    }
}

/* The name messages carry: a full path, or Shader@0x<address> for unnamed source */
static
std::string
DcSourceName(
    _In_opt_z_ LPCSTR Name,
    _In_ LPCVOID Data)
{
    CHAR Unnamed[64];
    CHAR Full[MAX_PATH * 2];
    DWORD Length;

    if (Name == nullptr)
    {
        snprintf(Unnamed, sizeof(Unnamed), "Shader@0x%p", Data);
        Name = Unnamed;
    }

    Length = GetFullPathNameA(Name, sizeof(Full), Full, nullptr);
    if (Length == 0 || Length >= sizeof(Full))
        return Name;
    return Full;
}

static
VOID
DcPrepareRequest(
    _Inout_ DC_REQUEST* Request,
    _In_ LPCVOID Data,
    _In_opt_z_ LPCSTR SourceName,
    _In_opt_ const D3D_SHADER_MACRO* Defines,
    _In_opt_ ID3DInclude* Include)
{
    Request->SourceName = DcSourceName(SourceName, Data);

    for (const D3D_SHADER_MACRO* Macro = Defines; Macro && Macro->Name; Macro++)
        Request->Macros.push_back({ Macro->Name, Macro->Definition ? Macro->Definition : "" });

    Request->Includes.Standard = Include == D3D_COMPILE_STANDARD_FILE_INCLUDE;
    Request->Includes.Include = Request->Includes.Standard ? nullptr : Include;
    Request->Includes.RootDirectory = DcDirectoryOf(Request->SourceName);

    ZeroMemory(&Request->Preprocess, sizeof(Request->Preprocess));
    Request->Preprocess.type = VKD3D_SHADER_STRUCTURE_TYPE_PREPROCESS_INFO;
    Request->Preprocess.macros = Request->Macros.empty() ? nullptr : Request->Macros.data();
    Request->Preprocess.macro_count = (unsigned int)Request->Macros.size();
    Request->Preprocess.pfn_open_include = DcOpenInclude;
    Request->Preprocess.pfn_close_include = DcCloseInclude;
    Request->Preprocess.include_context = &Request->Includes;
}

/* Source sizes often count the terminating zero, which the lexer would read as a stray character */
static
SIZE_T
DcSourceLength(
    _In_reads_bytes_(Size) LPCVOID Data,
    _In_ SIZE_T Size)
{
    const char* Text = static_cast<const char*>(Data);

    while (Size && Text[Size - 1] == '\0')
        Size--;
    return Size;
}

typedef struct _DC_MESSAGE
{
    std::string Location;
    char Severity;
    std::string Code;
    std::string Text;
} DC_MESSAGE;

static
BOOL
DcAllDigits(
    _In_ const std::string& Text,
    _In_ size_t Start,
    _In_ size_t End)
{
    if (End <= Start)
        return FALSE;

    for (size_t Index = Start; Index < End; Index++)
    {
        if (Text[Index] < '0' || Text[Index] > '9')
            return FALSE;
    }

    return TRUE;
}

/*
 * vkd3d-shader writes "name:line:column: E1234: text". The Windows compiler writes
 * "name(line,column): error X1234: text", the shape tools that read the log look for.
 */
static
VOID
DcSplitMessage(
    _In_ const std::string& Line,
    _Out_ DC_MESSAGE* Message)
{
    size_t Start = 0;

    Message->Location.clear();
    Message->Severity = 0;
    Message->Code.clear();

    /* The first ":<digits>:<digits>: " ends the name; a drive letter colon never has digits after it */
    for (size_t Row = Line.find(':'); Row != std::string::npos; Row = Line.find(':', Row + 1))
    {
        size_t Column = Line.find(':', Row + 1);
        size_t Space = Column == std::string::npos ? std::string::npos : Line.find(": ", Column + 1);

        if (Space != std::string::npos && DcAllDigits(Line, Row + 1, Column) && DcAllDigits(Line, Column + 1, Space))
        {
            Message->Location = Line.substr(0, Row) + "(" + Line.substr(Row + 1, Column - Row - 1) + "," +
                                Line.substr(Column + 1, Space - Column - 1) + "): ";
            Start = Space + 2;
            break;
        }
    }

    if (Line.size() >= Start + 7 && (Line[Start] == 'E' || Line[Start] == 'W') && Line.compare(Start + 5, 2, ": ") == 0 &&
        DcAllDigits(Line, Start + 1, Start + 5))
    {
        Message->Severity = Line[Start];
        Message->Code = Line.substr(Start, 5);
        Start += 7;
    }

    Message->Text = Line.substr(Start);
}

/* Turns vkd3d-shader's log into the message blob the caller gets, zero terminated like Windows' */
static
HRESULT
DcMakeMessages(
    _In_opt_z_ const char* Messages,
    _In_ BOOL WarningsAsErrors,
    _Out_ BOOL* HasWarnings,
    _Outptr_result_maybenull_ ID3DBlob** Blob)
{
    std::string Text;
    const char* Line = Messages;

    *Blob = nullptr;
    *HasWarnings = FALSE;
    while (Line && *Line)
    {
        const char* End = strchr(Line, '\n');
        DC_MESSAGE Message;

        DcSplitMessage(std::string(Line, End ? End - Line : strlen(Line)), &Message);
        if (Message.Severity == 'W')
        {
            /* The first warning that turns into an error is announced the way Windows does */
            if (WarningsAsErrors && !*HasWarnings)
                Text += Message.Location + "error X3129: warning treated as error\n";
            *HasWarnings = TRUE;
        }

        Text += Message.Location;
        if (Message.Severity)
            Text += (Message.Severity == 'W' && !WarningsAsErrors ? "warning " : "error ") + Message.Code + ": ";
        Text += Message.Text + "\n";
        Line = End ? End + 1 : nullptr;
    }

    if (Text.empty())
        return S_OK;

    return DcCopyToBlob(Text.c_str(), Text.size() + 1, Blob);
}

static
HRESULT
DcFinishMessages(
    _In_opt_z_ const char* Messages,
    _In_ BOOL WarningsAsErrors,
    _Out_ BOOL* HasWarnings,
    _Outptr_opt_result_maybenull_ ID3DBlob** ppErrorMsgs)
{
    ID3DBlob* Blob;
    HRESULT hr;

    hr = DcMakeMessages(Messages, WarningsAsErrors, HasWarnings, &Blob);
    if (FAILED(hr))
        return hr;

    if (ppErrorMsgs)
        *ppErrorMsgs = Blob;
    else if (Blob)
        Blob->Release();
    return S_OK;
}

static
HRESULT
DcFailWithMessage(
    _In_ HRESULT Status,
    _In_z_ const char* Text,
    _Outptr_opt_result_maybenull_ ID3DBlob** ppErrorMsgs)
{
    if (ppErrorMsgs)
        DcCopyToBlob(Text, strlen(Text) + 1, ppErrorMsgs);
    return Status;
}

typedef enum _DC_PROFILE_KIND
{
    DcProfileUnknown,
    DcProfileBytecode,
    DcProfileTpf,
    DcProfileEffect,
    DcProfileLibrary,
} DC_PROFILE_KIND;

/* Sorts a target into what vkd3d-shader has to produce for it, or says the Windows compiler rejects it */
static
DC_PROFILE_KIND
DcClassifyProfile(
    _In_z_ LPCSTR Profile)
{
    static const char* const Bytecode[] =
    {
        "vs_1_1", "vs_2_0", "vs_2_a", "vs_2_sw", "vs_3_0", "vs_3_sw",
        "ps_2_0", "ps_2_a", "ps_2_b", "ps_2_sw", "ps_3_0", "ps_3_sw", "tx_1_0",
    };
    static const char* const Tpf[] =
    {
        "vs_4_0_level_9_0", "vs_4_0_level_9_1", "vs_4_0_level_9_3",
        "ps_4_0_level_9_0", "ps_4_0_level_9_1", "ps_4_0_level_9_3",
        "vs_4_0", "ps_4_0", "gs_4_0", "cs_4_0",
        "vs_4_1", "ps_4_1", "gs_4_1", "cs_4_1",
        "vs_5_0", "ps_5_0", "gs_5_0", "hs_5_0", "ds_5_0", "cs_5_0",
        "vs_5_1", "ps_5_1", "gs_5_1", "hs_5_1", "ds_5_1", "cs_5_1",
    };
    static const char* const Effect[] = { "fx_2_0", "fx_4_0", "fx_4_1", "fx_5_0" };
    static const char* const Library[] =
    {
        "lib_4_0", "lib_4_1", "lib_5_0", "lib_4_0_level_9_1", "lib_4_0_level_9_1_vs_only",
        "lib_4_0_level_9_1_ps_only", "lib_4_0_level_9_3", "lib_4_0_level_9_3_vs_only", "lib_4_0_level_9_3_ps_only",
    };

    /* Shader model 5.1 came after d3dcompiler_43 */
    if (DC_COMPILER_VERSION < 47 && strstr(Profile, "_5_1") != nullptr)
        return DcProfileUnknown;

    for (const char* Name : Bytecode)
    {
        if (strcmp(Profile, Name) == 0)
            return DcProfileBytecode;
    }
    for (const char* Name : Tpf)
    {
        if (strcmp(Profile, Name) == 0)
            return DcProfileTpf;
    }
    for (const char* Name : Effect)
    {
        if (strcmp(Profile, Name) == 0)
            return DcProfileEffect;
    }
    for (const char* Name : Library)
    {
        if (strcmp(Profile, Name) == 0)
            return DcProfileLibrary;
    }

    return DcProfileUnknown;
}

/*
 * fx_4_x effects come wrapped in a container with one FX10 chunk. SM4 and later programs get the
 * compile flags written into RDEF, which Windows always marks with D3DCOMPILE_NO_PRESHADER.
 */
static
HRESULT
DcWrapOutput(
    _In_ const vkd3d_shader_code* Code,
    _In_z_ LPCSTR Profile,
    _In_ UINT Flags,
    _Outptr_ ID3DBlob** Blob)
{
    DC_CONTAINER Container;
    std::vector<BYTE> Rdef;
    UINT RecordedFlags = Flags | D3DCOMPILE_NO_PRESHADER;

    if (strcmp(Profile, "fx_4_0") == 0 || strcmp(Profile, "fx_4_1") == 0)
    {
        DC_CHUNK Chunk;

        Chunk.Tag = DC_FOURCC('F', 'X', '1', '0');
        Chunk.Size = (UINT)Code->size;
        Chunk.Data = static_cast<const BYTE*>(Code->code);
        return DcBuildContainer(&Chunk, 1, Blob);
    }

    /* RDEF also goes first, where Windows puts it */
    if (SUCCEEDED(DcParseContainer(Code->code, Code->size, &Container)))
    {
        for (UINT Index = 0; Index < Container.Count; Index++)
        {
            DC_CHUNK Chunk = Container.Chunks[Index];

            if (Chunk.Tag != DC_TAG_RDEF || Chunk.Size < 24)
                continue;

            Rdef.assign(Chunk.Data, Chunk.Data + Chunk.Size);
            memcpy(Rdef.data() + 20, &RecordedFlags, sizeof(RecordedFlags));
            Chunk.Data = Rdef.data();
            memmove(&Container.Chunks[1], &Container.Chunks[0], Index * sizeof(Container.Chunks[0]));
            Container.Chunks[0] = Chunk;
            return DcBuildContainer(Container.Chunks, Container.Count, Blob);
        }
    }

    return DcCopyToBlob(Code->code, Code->size, Blob);
}

HRESULT
WINAPI
D3DCompile2(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_z_ LPCSTR pEntrypoint,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _In_ UINT SecondaryDataFlags,
    _In_reads_bytes_opt_(SecondaryDataSize) LPCVOID pSecondaryData,
    _In_ SIZE_T SecondaryDataSize,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    vkd3d_shader_compile_option Options[8];
    vkd3d_shader_hlsl_source_info HlslInfo = {};
    vkd3d_shader_compile_info CompileInfo = {};
    vkd3d_shader_code Output = {};
    const BOOL WarningsAsErrors = (Flags1 & D3DCOMPILE_WARNINGS_ARE_ERRORS) != 0;
    DC_PROFILE_KIND Kind;
    DC_REQUEST Request;
    char* Messages = nullptr;
    BOOL HasWarnings;
    UINT OptionCount = 0;
    HRESULT hr;
    int Result;

    if (ppCode)
        *ppCode = nullptr;
    if (ppErrorMsgs)
        *ppErrorMsgs = nullptr;

    if (pSrcData == nullptr || pTarget == nullptr)
        return DC_INVALID_CALL;

    RX_TRACE(L"D3DCompile2 %S entry %S target %S flags %#x %#x", pSourceName ? pSourceName : "(null)",
             pEntrypoint ? pEntrypoint : "(null)", pTarget, Flags1, Flags2);

    Kind = DcClassifyProfile(pTarget);
    if (Kind == DcProfileUnknown)
    {
        std::string Text = std::string("error X3506: unrecognized compiler target '") + pTarget + "'\n";
        return DcFailWithMessage(DC_INVALID_CALL, Text.c_str(), ppErrorMsgs);
    }
    if (Kind == DcProfileLibrary)
    {
        if (pEntrypoint)
        {
            return DcFailWithMessage(DC_INVALID_CALL, "error X3713: D3DCompile: Entry point cannot be specified for a "
                                     "library (mark library entry points with the export keyword)\n", ppErrorMsgs);
        }
        return DcFailWithMessage(E_FAIL, "error X3502: library targets are not supported by this compiler\n", ppErrorMsgs);
    }

    if (SecondaryDataFlags || pSecondaryData)
        RX_TRACE(L"D3DCompile2 ignores secondary data flags %#x", SecondaryDataFlags);

    DcPrepareRequest(&Request, pSrcData, pSourceName, pDefines, pInclude);

    Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_API_VERSION;
    Options[OptionCount++].value = VKD3D_SHADER_API_VERSION_2_1;
    Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_FEATURE;
    Options[OptionCount++].value = VKD3D_SHADER_COMPILE_OPTION_FEATURE_FLOAT64;
    if (Flags1 & D3DCOMPILE_PACK_MATRIX_ROW_MAJOR)
    {
        Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ORDER;
        Options[OptionCount++].value = VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ROW_MAJOR;
    }
    else if (Flags1 & D3DCOMPILE_PACK_MATRIX_COLUMN_MAJOR)
    {
        Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ORDER;
        Options[OptionCount++].value = VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_COLUMN_MAJOR;
    }
    if (Flags1 & D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY)
    {
        Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_BACKWARD_COMPATIBILITY;
        Options[OptionCount++].value = VKD3D_SHADER_COMPILE_OPTION_BACKCOMPAT_MAP_SEMANTIC_NAMES;
    }
    if (Flags2 & D3DCOMPILE_EFFECT_CHILD_EFFECT)
    {
        Options[OptionCount].name = VKD3D_SHADER_COMPILE_OPTION_CHILD_EFFECT;
        Options[OptionCount++].value = TRUE;
    }

    HlslInfo.type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;
    HlslInfo.entry_point = pEntrypoint;
    HlslInfo.profile = pTarget;
    Request.Preprocess.next = &HlslInfo;

    CompileInfo.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    CompileInfo.next = &Request.Preprocess;
    CompileInfo.source.code = pSrcData;
    CompileInfo.source.size = DcSourceLength(pSrcData, SrcDataSize);
    CompileInfo.source_type = VKD3D_SHADER_SOURCE_HLSL;
    CompileInfo.target_type = Kind == DcProfileBytecode ? VKD3D_SHADER_TARGET_D3D_BYTECODE :
                              Kind == DcProfileEffect ? VKD3D_SHADER_TARGET_FX : VKD3D_SHADER_TARGET_DXBC_TPF;
    CompileInfo.options = Options;
    CompileInfo.option_count = OptionCount;
    CompileInfo.log_level = VKD3D_SHADER_LOG_WARNING;
    CompileInfo.source_name = Request.SourceName.c_str();

    Result = vkd3d_shader_compile(&CompileInfo, &Output, &Messages);

    /* d3dcompiler_47 still builds effects but warns that they are deprecated */
    if (Kind == DcProfileEffect && DC_COMPILER_VERSION >= 47)
    {
        std::string Combined = std::string("warning X4717: Effects deprecated for D3DCompiler_47\n") +
                               (Messages ? Messages : "");

        hr = DcFinishMessages(Combined.c_str(), WarningsAsErrors, &HasWarnings, ppErrorMsgs);
    }
    else
    {
        hr = DcFinishMessages(Messages, WarningsAsErrors, &HasWarnings, ppErrorMsgs);
    }
    vkd3d_shader_free_messages(Messages);
    if (FAILED(hr))
    {
        vkd3d_shader_free_shader_code(&Output);
        return hr;
    }

    if (Result != VKD3D_OK)
    {
        RX_TRACE(L"D3DCompile2 failed, vkd3d result %d", Result);
        return DcResultFromVkd3d(Result);
    }

    if (WarningsAsErrors && HasWarnings)
    {
        vkd3d_shader_free_shader_code(&Output);
        return DC_WARNING_AS_ERROR;
    }

    if (ppCode)
        hr = DcWrapOutput(&Output, pTarget, Flags1, ppCode);
    vkd3d_shader_free_shader_code(&Output);
    return hr;
}

HRESULT
WINAPI
D3DCompile(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_z_ LPCSTR pEntrypoint,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return D3DCompile2(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, 0,
                       nullptr, 0, ppCode, ppErrorMsgs);
}

HRESULT
WINAPI
D3DCompileFromFile(
    _In_z_ LPCWSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_z_ LPCSTR pEntrypoint,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    CHAR Name[MAX_PATH];
    ID3DBlob* Source = nullptr;
    HRESULT hr;

    /* The name goes over as UTF-8, cut to MAX_PATH as Windows does */
    if (WideCharToMultiByte(CP_UTF8, 0, pFileName, -1, Name, MAX_PATH, nullptr, nullptr) == 0)
        return E_FAIL;
    Name[MAX_PATH - 1] = '\0';

    hr = D3DReadFileToBlob(pFileName, &Source);
    if (SUCCEEDED(hr))
    {
        hr = D3DCompile2(Source->GetBufferPointer(), Source->GetBufferSize(), Name, pDefines, pInclude, pEntrypoint,
                         pTarget, Flags1, Flags2, 0, nullptr, 0, ppCode, ppErrorMsgs);
        Source->Release();
    }

    return hr;
}

HRESULT
WINAPI
D3DPreprocess(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _Out_ ID3DBlob** ppCodeText,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    vkd3d_shader_compile_info CompileInfo = {};
    vkd3d_shader_code Output = {};
    DC_REQUEST Request;
    char* Messages = nullptr;
    BOOL HasWarnings;
    HRESULT hr;
    int Result;

    if (pSrcData == nullptr || ppCodeText == nullptr)
        return E_INVALIDARG;

    *ppCodeText = nullptr;
    if (ppErrorMsgs)
        *ppErrorMsgs = nullptr;

    DcPrepareRequest(&Request, pSrcData, pSourceName, pDefines, pInclude);

    CompileInfo.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    CompileInfo.next = &Request.Preprocess;
    CompileInfo.source.code = pSrcData;
    CompileInfo.source.size = DcSourceLength(pSrcData, SrcDataSize);
    CompileInfo.source_type = VKD3D_SHADER_SOURCE_HLSL;
    CompileInfo.target_type = VKD3D_SHADER_TARGET_NONE;
    CompileInfo.log_level = VKD3D_SHADER_LOG_WARNING;
    CompileInfo.source_name = Request.SourceName.c_str();

    Result = vkd3d_shader_preprocess(&CompileInfo, &Output, &Messages);

    hr = DcFinishMessages(Messages, FALSE, &HasWarnings, ppErrorMsgs);
    vkd3d_shader_free_messages(Messages);
    if (SUCCEEDED(hr) && Result != VKD3D_OK)
        hr = DcResultFromVkd3d(Result);

    /* The text comes back zero terminated, as Windows hands it out */
    if (SUCCEEDED(hr))
    {
        hr = DcCreateBlob(Output.size + 1, ppCodeText);
        if (SUCCEEDED(hr))
        {
            memcpy((*ppCodeText)->GetBufferPointer(), Output.code, Output.size);
            static_cast<char*>((*ppCodeText)->GetBufferPointer())[Output.size] = '\0';
        }
    }

    vkd3d_shader_free_shader_code(&Output);
    return hr;
}
