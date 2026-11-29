/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DCompile, D3DCompile2 and D3DCompileFromFile
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect.hpp"
#include "spdb.hpp"

/* Returned when a compile succeeded but warnings were treated as errors */
#define HC_E_WARNINGS_AS_ERRORS ((HRESULT)0x88760B59L)

/* Flags D3DCompile refuses together */
#define HC_FLAGS1_DEBUG_NAMES (D3DCOMPILE_DEBUG_NAME_FOR_SOURCE | D3DCOMPILE_DEBUG_NAME_FOR_BINARY)

/* How the compiler can handle a target name */
enum HC_TARGET_KIND
{
    HcTargetUnknown,
    HcTargetShader,
    HcTargetLibrary,
    HcTargetEffect,
    HcTargetOther,
};

/* Profile names D3DCompile accepts */
static const PCSTR HcProfiles[] = {
    "cs_4_0", "cs_4_1", "cs_5_0", "cs_5_1", "ds_5_0", "ds_5_1", "gs_4_0", "gs_4_1", "gs_5_0", "gs_5_1", "hs_5_0",
    "hs_5_1", "lib_4_0", "lib_4_1", "lib_4_0_level_9_1", "lib_4_0_level_9_1_vs_only", "lib_4_0_level_9_1_ps_only",
    "lib_4_0_level_9_3", "lib_4_0_level_9_3_vs_only", "lib_4_0_level_9_3_ps_only", "lib_5_0", "ps.1.0", "ps.1.1",
    "ps.1.2", "ps.1.3", "ps.1.4", "ps.2.0", "ps.2.a", "ps.2.b", "ps.2.sw", "ps.3.0", "ps_1_0",
    "ps_1_1", "ps_1_2", "ps_1_3", "ps_1_4", "ps_2_0", "ps_2_a", "ps_2_b", "ps_2_sw", "ps_3_0", "ps_3_sw", "ps_4_0",
    "ps_4_0_level_9_1", "ps_4_0_level_9_3", "ps_4_0_level_9_0", "ps_4_1", "ps_5_0", "ps_5_1", "rootsig_1_0",
    "rootsig_1_1", "tx_1_0", "vs.1.0", "vs.1.1", "vs.2.0", "vs.2.a", "vs.2.sw", "vs.3.0", "vs.3.sw", "vs_1_0",
    "vs_1_1", "vs_2_0", "vs_2_a", "vs_2_sw", "vs_3_0", "vs_3_sw", "vs_4_0", "vs_4_0_level_9_1", "vs_4_0_level_9_3",
    "vs_4_0_level_9_0", "vs_4_1", "vs_5_0", "vs_5_1",
};

static HC_TARGET_KIND
HcClassifyTarget(
    _In_opt_z_ PCSTR Name,
    _Out_ HC_TARGET* Target)
{
    BOOL Known = FALSE;
    std::string Text;

    *Target = HC_TARGET();
    if (Name == nullptr)
        return HcTargetUnknown;

    Text = Name;
    if (!HcVersionKnowsTarget(Name))
        return HcTargetUnknown;
    if (Text == "fx_2_0" || Text == "fx_4_0" || Text == "fx_4_1" || Text == "fx_5_0")
        return HcTargetEffect;

    for (PCSTR Profile : HcProfiles)
    {
        if (Text == Profile)
            Known = TRUE;
    }

    if (!Known)
        return HcTargetUnknown;
    if (Text.compare(0, 4, "lib_") == 0)
        return HcTargetLibrary;

    /* Vertex and pixel shaders for feature levels 9_1 and 9_3 */
    if (Text.size() == 16 && (Text[0] == 'v' || Text[0] == 'p') && Text.compare(1, 14, "s_4_0_level_9_") == 0 &&
        (Text[15] == '1' || Text[15] == '3'))
    {
        Target->Stage = Text[0];
        Target->Major = 4;
        Target->Minor = 0;
        Target->Level9 = TRUE;
        Target->LegacyMinor = Text[15] - '0';
        return HcTargetShader;
    }

    /* Shader models 1 to 3, also spelled with dots, go through the legacy translation */
    if ((Text[0] == 'v' || Text[0] == 'p') && Text.size() >= 6 && Text[1] == 's' && (Text[2] == '_' || Text[2] == '.') &&
        Text[4] == Text[2] && Text[3] >= '1' && Text[3] <= '3')
    {
        std::string Rest = Text.substr(5);

        Target->Stage = Text[0];
        Target->Major = 4;
        Target->Minor = 0;
        Target->LegacyMajor = Text[3] - '0';
        if (Rest == "a" || Rest == "b")
            Target->LegacyVariant = Rest[0];
        else if (Rest == "sw")
            Target->LegacyVariant = 'w';
        return HcTargetShader;
    }

    /* What this compiler generates so far: every SM4 and SM5 stage */
    if (Text.size() != 6 || Text[1] != 's' || Text[2] != '_' || Text[4] != '_')
        return HcTargetOther;

    Target->Stage = Text[0];
    Target->Major = Text[3] - '0';
    Target->Minor = Text[5] - '0';
    if (Target->Major < 4 || Target->Major > 5 || (Target->Major == 5 && Target->Minor > 1))
        return HcTargetOther;

    return HcTargetShader;
}

/* Default values of uniforms laid out the way the constant buffer stores them */
static VOID
HcFillDefaults(
    _Inout_ HcProgram& Program)
{
    for (HC_BUFFER* Buffer : Program.Buffers)
    {
        for (HC_VARIABLE* Variable : Buffer->Variables)
        {
            UINT Count;

            if (!Variable->HasDefault)
                continue;

            Count = HcComponentCount(Variable->Type);
            Variable->Default.assign(Variable->Size, 0);
            for (UINT Index = 0; Index < Count && Index < Variable->Constant.size(); Index++)
            {
                UINT Offset = HcBufferComponentOffset(Variable->Type, Index);
                UINT Bits = Variable->Constant[Index].Uint;

                if (Offset + 4 <= Variable->Default.size())
                    memcpy(&Variable->Default[Offset], &Bits, sizeof(Bits));
            }
        }
    }
}

/* Shader models 1 to 3 read uniform entry parameters from constants named $Name after the globals */
static VOID
HcPlaceUniformParameters(
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry)
{
    for (HC_VARIABLE* Parameter : Entry->Parameters)
    {
        if (!(Parameter->Storage & HC_STORE_UNIFORM) || Parameter->Buffer != nullptr)
            continue;
        if (Program.GlobalBuffer == nullptr)
        {
            Program.GlobalBuffer = Program.NewBuffer();
            Program.GlobalBuffer->Name = "$Globals";
            Program.GlobalBuffer->Order = 0;
            Program.Buffers.insert(Program.Buffers.begin(), Program.GlobalBuffer);
        }
        Parameter->Name = "$" + Parameter->Name;
        Parameter->Buffer = Program.GlobalBuffer;
        Parameter->Offset = (Program.GlobalBuffer->Size + 15) & ~15u;
        Parameter->Size = HcBufferSize(Parameter->Type);
        Parameter->Order = (UINT)Program.Globals.size() + (UINT)Program.GlobalBuffer->Variables.size();
        Program.GlobalBuffer->Variables.push_back(Parameter);
        Program.GlobalBuffer->Size = (Parameter->Offset + Parameter->Size + 15) & ~15u;
    }
}

/* Reports a message without a location and hands the blob back like the reference does */
static HRESULT
HcFailEarly(
    _In_ HRESULT Result,
    _In_ UINT Number,
    _In_z_ PCSTR Text,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;

    Diag.Error(nullptr, Number, "%s", Text);
    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);
    return Result;
}

/* Up to d3dcompiler_41 two constant buffers may not name the same register, used or not */
static BOOL
HcCheckBufferBanks(
    _In_ const HcProgram& Program,
    _Inout_ HcDiagnostics& Diag)
{
    std::vector<UINT> Banks;

    if (HcVersion.Number > 41)
        return TRUE;

    for (const HC_BUFFER* Buffer : Program.Buffers)
    {
        if (Buffer->Texture || !Buffer->Binding.HasRegister)
            continue;
        if (std::find(Banks.begin(), Banks.end(), Buffer->Binding.Index) != Banks.end())
        {
            Diag.Error(nullptr, 4578, "cbuffer bank %u used more than once", Buffer->Binding.Index);
            return FALSE;
        }
        Banks.push_back(Buffer->Binding.Index);
    }
    return TRUE;
}

/* d3dcompiler_40 allows UAVs in ps_5_0 and compute shaders only, declared ones count even when unused */
static BOOL
HcCheckStageUavs(
    _In_ const HcProgram& Program,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag)
{
    if (HcVersion.Number != 40 || Target.Stage == 'c' || (Target.Stage == 'p' && Target.Major >= 5))
        return TRUE;

    for (const HC_VARIABLE* Variable : Program.Globals)
    {
        const HC_TYPE* Type = Variable->Type;

        while (Type->Shape == HcShapeArray)
            Type = Type->Element;
        if (Type->Object < HcObjectRWTexture1D || Type->Object > HcObjectConsumeStructuredBuffer)
            continue;
        Diag.Error(&Variable->Location, 3667, "'%s': %c%c_%u_%u%s does not support UAVs", Variable->Name.c_str(), Target.Stage,
                   's', Target.Major, Target.Minor, Target.Stage == 'h' ? " control point" : "");
        return FALSE;
    }
    return TRUE;
}

HRESULT
HcBuildShader(
    _In_ const HcPreprocessor& Pp,
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Outptr_result_maybenull_ ID3DBlob** Blob)
{
    HcIr Ir;
    HC_SHADER_CODE Code;
    std::vector<BYTE> Legacy;
    BOOL Ok;
    HRESULT hr = S_OK;

    *Blob = nullptr;
    HcFillDefaults(Program);
    Ok = HcCheckBufferBanks(Program, Diag) && HcCheckStageUavs(Program, Target, Diag) && HcLowerProgram(Program, Entry, Target, Diag, Ir) && Diag.GetRealErrorCount() == 0;

    if (Ok)
    {
        HcOptimize(Ir, Target);
        Ok = HcGenerateCode(Program, Ir, Entry, Target, Diag, Code);
    }

    if (Ok && (Target.Level9 || Target.LegacyMajor != 0))
        Ok = HcBuildLevel9(Program, Entry, Target, Diag, Legacy);

    if (Ok && Target.LegacyMajor != 0)
    {
        hr = HcCreateBlobFrom(Legacy.data(), Legacy.size(), Blob);
        if (FAILED(hr))
            Ok = FALSE;
    }
    else if (Ok)
    {
        hr = HcBuildContainer(Program, Ir, Code, Target, Legacy, Blob);
        if (SUCCEEDED(hr) && (Target.Flags1 & D3DCOMPILE_DEBUG))
            hr = HcAddDebugChunks(Pp, Program, Ir, Code, Entry, Target, Blob);
        if (FAILED(hr))
            Ok = FALSE;
    }

    if (!Ok && SUCCEEDED(hr))
        hr = Ir.Failure;
    if (FAILED(hr) && *Blob != nullptr)
    {
        (*Blob)->Release();
        *Blob = nullptr;
    }
    return hr;
}

BOOL
HcParseShaderTarget(
    _In_z_ PCSTR Name,
    _Out_ HC_TARGET* Target)
{
    return HcClassifyTarget(Name, Target) == HcTargetShader;
}

static HRESULT
HcCompileShader(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_z_ PCSTR SourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_z_ LPCSTR pEntrypoint,
    _In_ const HC_TARGET& Target,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;
    HcPreprocessor Pp(Diag);
    HC_PREPROCESS_INPUT Input;
    HcProgram Program;
    HC_FUNCTION* Entry = nullptr;
    ID3DBlob* Blob = nullptr;
    BOOL Ok = FALSE;
    HRESULT hr;

    Diag.SetWarningsAreErrors((Target.Flags1 & D3DCOMPILE_WARNINGS_ARE_ERRORS) != 0);
    HcSetLegacyLayout(Target.LegacyMajor != 0);
    if (Target.Upgraded)
        Diag.Warning(nullptr, 3561, "ps_1_x is no longer supported; using ps_2_0");

    Input.Source = pSrcData;
    Input.SourceSize = SrcDataSize;
    Input.SourceName = SourceName;
    Input.Defines = pDefines;
    Input.Include = pInclude;
    Input.Flags1 = Target.Flags1;

    Program.Options.Flags1 = Target.Flags1;
    Program.Options.Major = Target.Major;
    Program.Options.Minor = Target.Minor;
    Program.Options.Stage = Target.Stage;
    Program.Options.LegacyMajor = Target.LegacyMajor;

    hr = Pp.Initialize(Input);
    if (SUCCEEDED(hr))
    {
        /* Versions before 43 refuse bad flags and a missing entry point without a message */
        if (Target.Flags1 & HcVersionInvalidFlags())
        {
            if (HcVersion.Number >= 43)
                Diag.Error(nullptr, 0, "D3DCompile: Invalid flags specified");
            hr = HC_E_INVALIDCALL;
        }
        else if ((Target.Flags1 & HC_FLAGS1_DEBUG_NAMES) == HC_FLAGS1_DEBUG_NAMES)
        {
            Diag.Error(nullptr, 0, "D3DCompile: cannot specify source and binary debug names");
            hr = HC_E_INVALIDCALL;
        }
        else if (pEntrypoint == nullptr)
        {
            if (HcVersion.Number >= 47)
                Diag.Error(nullptr, 0, "D3DCompile: pEntrypoint pointer is invalid");
            hr = HC_E_INVALIDCALL;
        }
    }

    if (SUCCEEDED(hr))
    {
        Ok = HcParseProgram(Pp, Diag, Program);
        Pp.Finish();

        if (Ok)
        {
            for (HC_FUNCTION* Function : Program.Functions)
            {
                if (Function->Name == pEntrypoint && Function->Defined)
                {
                    Entry = Function;
                    break;
                }
            }

            if (Entry == nullptr)
            {
                Diag.Error(nullptr, 3501, "'%s': entrypoint not found", pEntrypoint);
                Ok = FALSE;
            }
        }

        if (Ok && Target.LegacyMajor != 0)
            HcPlaceUniformParameters(Program, Entry);
        if (Ok)
            hr = HcBuildShader(Pp, Program, Entry, Target, Diag, &Blob);
        else
            hr = E_FAIL;
    }

    /* Warnings turned into errors fail the call only after the shader was built */
    if (SUCCEEDED(hr) && Diag.GetErrorCount() != 0)
        hr = HC_E_WARNINGS_AS_ERRORS;

    if (SUCCEEDED(hr) && ppCode != nullptr)
    {
        *ppCode = Blob;
        Blob = nullptr;
    }

    if (Blob != nullptr)
        Blob->Release();

    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);

    HcSetLegacyLayout(FALSE);
    return hr;
}

extern "C"
HRESULT
WINAPI
D3DCompile2(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _In_ UINT SecondaryDataFlags,
    _In_reads_bytes_opt_(SecondaryDataSize) LPCVOID pSecondaryData,
    _In_ SIZE_T SecondaryDataSize,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HC_TARGET Target;
    HC_TARGET_KIND Kind;
    std::string SourceName;

    if (ppCode != nullptr)
        *ppCode = nullptr;
    if (ppErrorMsgs != nullptr)
        *ppErrorMsgs = nullptr;

    if ((SecondaryDataFlags & ~7u) != 0 || (SecondaryDataFlags == 0 && (pSecondaryData != nullptr || SecondaryDataSize != 0)))
        return E_INVALIDARG;

    Kind = HcClassifyTarget(pTarget, &Target);
    if (Kind == HcTargetUnknown)
    {
        std::string Text = HcFormat("unrecognized compiler target '%s'", pTarget != nullptr ? pTarget : "(null)");

        return HcFailEarly(HC_E_INVALIDCALL, 3506, Text.c_str(), ppErrorMsgs);
    }

    if (Kind == HcTargetLibrary && pEntrypoint != nullptr)
    {
        return HcFailEarly(HC_E_INVALIDCALL, 3713,
                           "D3DCompile: Entry point cannot be specified for a library (mark library entry points with "
                           "the export keyword)",
                           ppErrorMsgs);
    }

    if (Kind == HcTargetEffect)
    {
        if (SecondaryDataFlags != 0)
            return E_INVALIDARG;
        return HcCompileEffect(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pTarget, Flags1, Flags2, ppCode,
                               ppErrorMsgs);
    }

    /* Libraries, root signatures and the older models are not generated yet */
    if (Kind != HcTargetShader)
        return HcFailEarly(E_NOTIMPL, 3506, HcFormat("compiler target '%s' is not supported yet", pTarget).c_str(),
                           ppErrorMsgs);

    Target.Flags1 = Flags1;
    Target.Flags2 = Flags2;

    /* ps_1_x only compiles as ps_2_0, and only when asked to */
    if (Target.LegacyMajor == 1 && Target.Stage == 'p')
    {
        if (!(Flags1 & D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY))
        {
            HcDiagnostics Diag;

            Diag.Error(nullptr, 3539, "ps_1_x is no longer supported; use /Gec in fxc to automatically upgrade to ps_2_0");
            Diag.Error(nullptr, 3539, "Alternately, fxc's /LD option allows use of the old compiler DLL\n");
            if (ppErrorMsgs != nullptr)
                Diag.ToBlob(ppErrorMsgs);
            return E_NOTIMPL;
        }
        Target.LegacyMajor = 2;
        Target.Upgraded = TRUE;
    }
    SourceName = HcCompileSourceName(pSrcData, pSourceName);

    return HcCompileShader(pSrcData, SrcDataSize, SourceName.c_str(), pDefines, pInclude, pEntrypoint, Target, ppCode,
                           ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DCompile(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    return D3DCompile2(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, 0,
                       nullptr, 0, ppCode, ppErrorMsgs);
}

extern "C"
HRESULT
WINAPI
D3DCompileFromFile(
    _In_ LPCWSTR pFileName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ LPCSTR pEntrypoint,
    _In_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    std::string SourceName;
    ID3DBlob* Contents = nullptr;
    HRESULT hr;

    if (ppCode != nullptr)
        *ppCode = nullptr;
    if (ppErrorMsgs != nullptr)
        *ppErrorMsgs = nullptr;
    if (pFileName == nullptr)
        return E_INVALIDARG;

    hr = HcReadSourceFile(pFileName, SourceName, &Contents);
    if (FAILED(hr))
        return hr;

    hr = D3DCompile2(Contents->GetBufferPointer(), Contents->GetBufferSize(), SourceName.c_str(), pDefines, pInclude,
                     pEntrypoint, pTarget, Flags1, Flags2, 0, nullptr, 0, ppCode, ppErrorMsgs);
    Contents->Release();
    return hr;
}
