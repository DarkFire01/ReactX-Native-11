/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DDisassemble10Effect
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"

/* Color code, numbering, no debug info, offsets and hex literals */
#define HC_FX_ALLOWED_FLAGS (D3D_DISASM_ENABLE_COLOR_CODE | D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING | \
                             D3D_DISASM_DISABLE_DEBUG_INFO | D3D_DISASM_ENABLE_INSTRUCTION_OFFSET | \
                             D3D_DISASM_PRINT_HEX_LITERALS)

/* Pass stages in the order they are listed */
static const char* const HcFxStageNames[] =
{
    "VertexShader",
    "GeometryShader",
    "PixelShader",
};

/*
 * The helpers below return the result of the last effect interface call they made, or Previous
 * when they made none, because a successful listing reports that result.
 */

/* Appends Text with Indent spaces in front of its first line and every line after a newline */
static VOID
HcFxAppendIndented(
    _Inout_ HcDisasmText* Out,
    _In_z_ const char* Text,
    _In_ UINT Indent)
{
    std::string Indented(Indent, ' ');

    for (const char* Scan = Text; *Scan != 0; Scan++)
    {
        Indented.push_back(*Scan);
        if (*Scan == '\n')
            Indented.append(Indent, ' ');
    }

    Out->Append(Indented.c_str());
}

/* Disassembles embedded bytecode with the effect flags passed through */
static HRESULT
HcFxDisassembleBytecode(
    _In_ const D3D10_EFFECT_SHADER_DESC* Shader,
    _In_ UINT Flags,
    _Outptr_ ID3DBlob** Listing)
{
    *Listing = nullptr;
    return D3DDisassemble(Shader->pBytecode, Shader->BytecodeLength, Flags, nullptr, Listing);
}

/* Appends a listing produced by HcFxDisassembleBytecode and releases it */
static VOID
HcFxAppendListing(
    _Inout_ HcDisasmText* Out,
    _In_ ID3DBlob* Listing,
    _In_ UINT Indent)
{
    HcFxAppendIndented(Out, static_cast<const char*>(Listing->GetBufferPointer()), Indent);
    Listing->Release();
}

/* Lists a global shader variable, one asm block per element */
static HRESULT
HcFxPrintShaderVariable(
    _Inout_ HcDisasmText* Out,
    _In_ ID3D10EffectVariable* Variable,
    _In_ const D3D10_EFFECT_TYPE_DESC* TypeDesc,
    _In_ const D3D10_EFFECT_VARIABLE_DESC* VariableDesc,
    _In_ UINT Flags,
    _In_ HRESULT Previous)
{
    ID3D10EffectShaderVariable* Shader;
    BOOL IsArray = TypeDesc->Elements != 0;
    UINT Count = IsArray ? TypeDesc->Elements : 1;
    HRESULT hr = Previous;

    Shader = Variable->AsShader();
    if (!Shader->IsValid())
        return E_FAIL;

    if (IsArray)
        Out->Printf("%s %s[%d] = \n{\n", TypeDesc->TypeName, VariableDesc->Name, TypeDesc->Elements);
    else
        Out->Printf("%s %s = ", TypeDesc->TypeName, VariableDesc->Name);

    for (UINT Element = 0; Element < Count; Element++)
    {
        D3D10_EFFECT_SHADER_DESC ShaderDesc = {};
        ID3DBlob* Listing;

        hr = Shader->GetShaderDesc(Element, &ShaderDesc);
        if (FAILED(hr))
            return hr;

        if (ShaderDesc.BytecodeLength == 0)
        {
            Out->Printf(IsArray ? "\n    NULL,\n" : "NULL");
            continue;
        }

        hr = HcFxDisassembleBytecode(&ShaderDesc, Flags, &Listing);
        if (FAILED(hr))
            return hr;

        Out->Printf(IsArray ? "\n    asm {\n\n" : "asm {\n\n");
        HcFxAppendListing(Out, Listing, 4);
        Out->Printf(IsArray ? "\n    },\n" : "\n}");
    }

    if (IsArray)
        Out->Printf("\n}");
    Out->Printf(";\n\n");
    return hr;
}

/* Lists the shader bound to one stage of a pass */
static HRESULT
HcFxPrintPassStage(
    _Inout_ HcDisasmText* Out,
    _In_ const D3D10_PASS_SHADER_DESC* Binding,
    _In_z_ const char* Stage,
    _In_ UINT Flags,
    _In_ HRESULT Previous)
{
    D3D10_EFFECT_SHADER_DESC ShaderDesc = {};
    D3D10_EFFECT_TYPE_DESC TypeDesc = {};
    D3D10_EFFECT_VARIABLE_DESC VariableDesc = {};
    ID3DBlob* Listing;
    HRESULT hr;

    if (!Binding->pShaderVariable->IsValid())
    {
        Out->Printf("        // No embedded %s\n", Stage);
        return Previous;
    }

    hr = Binding->pShaderVariable->GetShaderDesc(Binding->ShaderIndex, &ShaderDesc);
    if (FAILED(hr))
        return hr;

    /* Shaders declared elsewhere are referenced by name */
    if (!ShaderDesc.IsInline)
    {
        hr = Binding->pShaderVariable->GetType()->GetDesc(&TypeDesc);
        if (FAILED(hr))
            return hr;

        hr = Binding->pShaderVariable->GetDesc(&VariableDesc);
        if (FAILED(hr))
            return hr;

        if (TypeDesc.Elements != 0)
            Out->Printf("        %s = %s[%d];\n", Stage, VariableDesc.Name, Binding->ShaderIndex);
        else
            Out->Printf("        %s = %s;\n", Stage, VariableDesc.Name);
        return hr;
    }

    if (ShaderDesc.BytecodeLength == 0)
    {
        Out->Printf("        %s = NULL;\n", Stage);
        return hr;
    }

    hr = HcFxDisassembleBytecode(&ShaderDesc, Flags, &Listing);
    if (FAILED(hr))
        return hr;

    Out->Printf("        %s = asm {\n\n", Stage);
    HcFxAppendListing(Out, Listing, 12);
    HcFxAppendIndented(Out, "\n};", 8);
    Out->Printf("\n");
    return hr;
}

static HRESULT
HcFxPrintPass(
    _Inout_ HcDisasmText* Out,
    _In_ ID3D10EffectPass* Pass,
    _In_ UINT Flags)
{
    D3D10_PASS_DESC PassDesc = {};
    D3D10_PASS_SHADER_DESC Bindings[ARRAYSIZE(HcFxStageNames)] = {};
    HRESULT hr;

    hr = Pass->GetDesc(&PassDesc);
    if (FAILED(hr))
        return hr;

    Out->Printf("    pass ");
    if (PassDesc.Name != nullptr)
        Out->Printf("%s", PassDesc.Name);
    Out->Printf("\n    {\n");

    hr = Pass->GetVertexShaderDesc(&Bindings[0]);
    if (SUCCEEDED(hr))
        hr = Pass->GetGeometryShaderDesc(&Bindings[1]);
    if (SUCCEEDED(hr))
        hr = Pass->GetPixelShaderDesc(&Bindings[2]);
    if (FAILED(hr))
        return hr;

    for (UINT Stage = 0; Stage < ARRAYSIZE(HcFxStageNames); Stage++)
    {
        hr = HcFxPrintPassStage(Out, &Bindings[Stage], HcFxStageNames[Stage], Flags, hr);
        if (FAILED(hr))
            return hr;
    }

    Out->Printf("    }\n");
    return hr;
}

static HRESULT
HcFxPrintTechnique(
    _Inout_ HcDisasmText* Out,
    _In_ ID3D10EffectTechnique* Technique,
    _In_ UINT Flags)
{
    D3D10_TECHNIQUE_DESC TechniqueDesc = {};
    HRESULT hr;

    hr = Technique->GetDesc(&TechniqueDesc);
    if (FAILED(hr))
        return hr;

    Out->Printf("technique10 ");
    if (TechniqueDesc.Name != nullptr)
        Out->Printf("%s", TechniqueDesc.Name);
    Out->Printf("\n{\n");

    for (UINT Index = 0; Index < TechniqueDesc.Passes; Index++)
    {
        ID3D10EffectPass* Pass = Technique->GetPassByIndex(Index);

        if (!Pass->IsValid())
            continue;

        hr = HcFxPrintPass(Out, Pass, Flags);
        if (FAILED(hr))
            return hr;
    }

    Out->Printf("}\n\n");
    return hr;
}

static HRESULT
HcFxPrintGlobals(
    _Inout_ HcDisasmText* Out,
    _In_ ID3D10Effect* Effect,
    _In_ const D3D10_EFFECT_DESC* EffectDesc,
    _In_ UINT Flags,
    _In_ HRESULT Previous)
{
    HRESULT hr = Previous;

    for (UINT Index = 0; Index < EffectDesc->GlobalVariables; Index++)
    {
        ID3D10EffectVariable* Variable = Effect->GetVariableByIndex(Index);
        ID3D10EffectType* Type;
        D3D10_EFFECT_TYPE_DESC TypeDesc = {};
        D3D10_EFFECT_VARIABLE_DESC VariableDesc = {};

        if (!Variable->IsValid())
            continue;

        Type = Variable->GetType();
        if (!Type->IsValid())
            return E_FAIL;

        hr = Type->GetDesc(&TypeDesc);
        if (FAILED(hr))
            return hr;

        hr = Variable->GetDesc(&VariableDesc);
        if (FAILED(hr))
            return hr;

        /* Only shader variables show up in the listing */
        if (TypeDesc.Type != D3D10_SVT_VERTEXSHADER && TypeDesc.Type != D3D10_SVT_GEOMETRYSHADER &&
            TypeDesc.Type != D3D10_SVT_PIXELSHADER)
        {
            continue;
        }

        hr = HcFxPrintShaderVariable(Out, Variable, &TypeDesc, &VariableDesc, Flags, hr);
        if (FAILED(hr))
            return hr;
    }

    return hr;
}

extern "C"
HRESULT
WINAPI
D3DDisassemble10Effect(
    _In_ ID3D10Effect* pEffect,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    D3D10_EFFECT_DESC EffectDesc = {};
    HcDisasmText Out;
    HRESULT Created;
    HRESULT hr;

    if (pEffect == nullptr || ppDisassembly == nullptr || (Flags & ~HC_FX_ALLOWED_FLAGS) != 0)
        return HC_E_INVALIDCALL;

    *ppDisassembly = nullptr;
    Out.Html = (Flags & D3D_DISASM_ENABLE_COLOR_CODE) != 0;
    if (Out.Html)
    {
        /* The system listing writes the body tag twice */
        Out.Printf("<pre>");
        Out.Printf("<body bgcolor=\"#000000\">");
        Out.Printf("<body bgcolor=\"#000000\">");
        Out.SetColor(HcColorCode);
    }

    hr = pEffect->GetDesc(&EffectDesc);
    if (FAILED(hr))
        return hr;

    hr = HcFxPrintGlobals(&Out, pEffect, &EffectDesc, Flags, hr);
    if (FAILED(hr))
        return hr;

    for (UINT Index = 0; Index < EffectDesc.Techniques; Index++)
    {
        hr = HcFxPrintTechnique(&Out, pEffect->GetTechniqueByIndex(Index), Flags);
        if (FAILED(hr))
            return hr;
    }

    Out.UnsetColor();
    Created = HcCreateBlobFrom(Out.GetText().c_str(), Out.GetText().size() + 1, ppDisassembly);
    return FAILED(Created) ? Created : hr;
}
