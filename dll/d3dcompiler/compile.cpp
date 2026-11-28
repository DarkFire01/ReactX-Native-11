/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DCompile, D3DCompile2 and D3DCompileFromFile
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "gen.hpp"

/* Splits names like ps_4_0, vs_5_0 or ps_4_0_level_9_1 into stage and model */
static BOOL
HcParseTarget(
    _In_opt_z_ PCSTR Name,
    _Out_ HC_TARGET* Target)
{
    std::string Text;

    *Target = HC_TARGET();
    if (Name == nullptr)
        return FALSE;

    Text = Name;
    if (Text.size() < 6 || Text[1] != 's' || Text[2] != '_' || Text[4] != '_')
        return FALSE;

    switch (Text[0])
    {
        case 'v':
        case 'p':
        case 'g':
        case 'h':
        case 'd':
        case 'c':
            Target->Stage = Text[0];
            break;
        default:
            return FALSE;
    }

    if (Text[3] < '4' || Text[3] > '5' || Text[5] < '0' || Text[5] > '1')
        return FALSE;

    Target->Major = Text[3] - '0';
    Target->Minor = Text[5] - '0';

    if (Text.size() == 6)
    {
        if (Target->Major == 5 && Target->Minor == 1)
            return FALSE;
        if ((Target->Stage == 'h' || Target->Stage == 'd') && Target->Major < 5)
            return FALSE;
        if (Target->Stage == 'c' && Target->Major < 5)
            return FALSE;
        return TRUE;
    }

    if (Text.compare(6, 7, "_level_") == 0 && Target->Major == 4 && Target->Minor == 0 &&
        (Target->Stage == 'v' || Target->Stage == 'p'))
    {
        Target->Level9 = TRUE;
        return FALSE;
    }

    return FALSE;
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

static HRESULT
HcCompileShader(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_z_ PCSTR SourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_opt_z_ LPCSTR pEntrypoint,
    _In_ const HC_TARGET& Target,
    _Out_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;
    HcPreprocessor Pp(Diag);
    HC_PREPROCESS_INPUT Input;
    HcProgram Program;
    HC_FUNCTION* Entry = nullptr;
    HcIr Ir;
    HC_SHADER_CODE Code;
    BOOL Ok;
    HRESULT hr;

    Diag.SetWarningsAreErrors((Target.Flags1 & D3DCOMPILE_WARNINGS_ARE_ERRORS) != 0);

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

    hr = Pp.Initialize(Input);
    if (SUCCEEDED(hr))
    {
        Ok = HcParseProgram(Pp, Diag, Program);
        Pp.Finish();
    }
    else
    {
        Ok = FALSE;
    }

    if (Ok && pEntrypoint != nullptr)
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
    else if (Ok)
    {
        Diag.Error(nullptr, 3501, "'%s': entrypoint not found", "");
        Ok = FALSE;
    }

    if (Ok)
    {
        HcFillDefaults(Program);
        Ok = HcLowerProgram(Program, Entry, Target, Diag, Ir) && Diag.GetErrorCount() == 0;
    }

    if (Ok)
    {
        HcOptimize(Ir, Target);
        Ok = HcGenerateCode(Program, Ir, Entry, Target, Diag, Code);
    }

    if (Ok)
    {
        hr = HcBuildContainer(Program, Ir, Code, Target, ppCode);
        if (FAILED(hr))
            Ok = FALSE;
    }

    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);

    if (!Ok)
    {
        if (*ppCode != nullptr)
        {
            (*ppCode)->Release();
            *ppCode = nullptr;
        }
        return FAILED(hr) && hr != E_FAIL ? hr : E_FAIL;
    }

    return S_OK;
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
    std::string SourceName;

    if (ppCode != nullptr)
        *ppCode = nullptr;
    if (ppErrorMsgs != nullptr)
        *ppErrorMsgs = nullptr;

    if ((SecondaryDataFlags & ~7u) != 0 || (SecondaryDataFlags == 0 && (pSecondaryData != nullptr || SecondaryDataSize != 0)))
        return E_INVALIDARG;

    if (ppCode == nullptr)
        return E_INVALIDARG;

    if (!HcParseTarget(pTarget, &Target))
    {
        HcDiagnostics Diag;

        Diag.Error(nullptr, 3501, "'%s': invalid or unsupported target", pTarget != nullptr ? pTarget : "");
        if (ppErrorMsgs != nullptr)
            Diag.ToBlob(ppErrorMsgs);
        return E_FAIL;
    }

    Target.Flags1 = Flags1;
    Target.Flags2 = Flags2;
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
