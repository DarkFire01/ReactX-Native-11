/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Expression blobs the effect runtime evaluates to pick an array element
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effectgen.hpp"

/* Chunks of an expression blob */
#define HC_TAG_CTAB HC_FOURCC('C', 'T', 'A', 'B')
#define HC_TAG_CLI4 HC_FOURCC('C', 'L', 'I', '4')
#define HC_TAG_FXLC HC_FOURCC('F', 'X', 'L', 'C')

/* Version the constant table of an effect expression carries, "FX" and the target version */
#define HC_FX_EXPRESSION_VERSION 0x46580000u

/* Operations of the expression machine, high word of an instruction token */
#define HC_FX_OP_MOV 0x1000u
#define HC_FX_OP_FTOU 0x1330u
#define HC_FX_OP_IADD 0x2160u

/* Operand files */
#define HC_FX_FILE_LITERAL 1
#define HC_FX_FILE_CONSTANT 2
#define HC_FX_FILE_OUTPUT 4

/* Constant table class and type numbers, as in the D3DX constant table */
#define HC_FX_CTAB_SCALAR 0
#define HC_FX_CTAB_VECTOR 1
#define HC_FX_CTAB_BOOL 1
#define HC_FX_CTAB_INT 2
#define HC_FX_CTAB_FLOAT 3
#define HC_FX_CTAB_FLOAT4 2

static VOID
HcFxPutWord(
    _Inout_ std::vector<BYTE>& Out,
    _In_ UINT Value)
{
    Out.insert(Out.end(), (const BYTE*)&Value, (const BYTE*)&Value + sizeof(Value));
}

static VOID
HcFxPutShort(
    _Inout_ std::vector<BYTE>& Out,
    _In_ USHORT Value)
{
    Out.insert(Out.end(), (const BYTE*)&Value, (const BYTE*)&Value + sizeof(Value));
}

/* Appends Text with its terminator and pads with 0xAB to a dword boundary */
static VOID
HcFxPutPadded(
    _Inout_ std::vector<BYTE>& Out,
    _In_ const std::string& Text)
{
    Out.insert(Out.end(), Text.begin(), Text.end());
    Out.push_back(0);
    while (Out.size() & 3)
        Out.push_back(0xAB);
}

/* Constant table with the one variable the expression reads */
static std::vector<BYTE>
HcFxExpressionTable(
    _In_ const HC_FX_VAR& Var,
    _In_ UINT Version)
{
    std::vector<BYTE> Out;
    UINT Layout = Var.Type->Desc & 7;
    UINT Base = (Var.Type->Desc >> 3) & 0x1F;
    UINT Columns = (Var.Type->Desc >> 11) & 7;
    UINT NameOffset = 28 + 20;
    UINT TypeOffset;
    UINT TargetOffset;
    std::vector<BYTE> Name;

    HcFxPutPadded(Name, Var.Name);
    TypeOffset = NameOffset + (UINT)Name.size();
    TargetOffset = TypeOffset + 16;

    HcFxPutWord(Out, 28);
    HcFxPutWord(Out, TargetOffset + 3);
    HcFxPutWord(Out, HC_FX_EXPRESSION_VERSION | Version);
    HcFxPutWord(Out, 1);
    HcFxPutWord(Out, 28);
    HcFxPutWord(Out, 0x100);
    HcFxPutWord(Out, TargetOffset);

    HcFxPutWord(Out, NameOffset);
    HcFxPutShort(Out, HC_FX_CTAB_FLOAT4);
    HcFxPutShort(Out, 0);
    HcFxPutShort(Out, 1);
    HcFxPutShort(Out, 0);
    HcFxPutWord(Out, TypeOffset);
    HcFxPutWord(Out, 0);

    Out.insert(Out.end(), Name.begin(), Name.end());

    HcFxPutShort(Out, Layout == 2 ? HC_FX_CTAB_VECTOR : HC_FX_CTAB_SCALAR);
    HcFxPutShort(Out, Base == 1 ? HC_FX_CTAB_FLOAT : Base == 4 ? HC_FX_CTAB_BOOL : HC_FX_CTAB_INT);
    HcFxPutShort(Out, 1);
    HcFxPutShort(Out, (USHORT)Columns);
    HcFxPutShort(Out, 1);
    HcFxPutShort(Out, 0);
    HcFxPutWord(Out, 0);

    Out.push_back('t');
    Out.push_back('x');
    Out.push_back(0);
    HcFxPutPadded(Out, "Microsoft (R) HLSL Shader Compiler 10.1");
    return Out;
}

static UINT
HcFxSwizzleComponent(
    _In_ const std::string& Swizzle)
{
    static const CHAR Names[] = "xyzwrgba";
    const CHAR* Found;

    if (Swizzle.size() != 2)
        return Swizzle.empty() ? 0 : MAXUINT;
    Found = strchr(Names, Swizzle[1]);
    if (Found == nullptr || *Found == 0)
        return MAXUINT;
    return (UINT)(Found - Names) & 3;
}

/* Index expressions the effect runtime evaluates: one variable component, optionally plus or minus an integer */
BOOL
HcFxBuilder::IndexExpression(
    _In_ const HC_FX_VALUE* Value,
    _Out_ std::vector<BYTE>& Blob)
{
    const HC_FX_VALUE* Read = Value;
    const HC_FX_VAR* Var;
    std::vector<BYTE> Literals;
    std::vector<BYTE> Code;
    std::vector<BYTE> Table;
    HcContainerWriter Container;
    ID3DBlob* Built = nullptr;
    INT Literal = 0;
    BOOL HasLiteral = FALSE;
    UINT Component;
    UINT Base;
    HRESULT hr;

    Blob.clear();
    if (Value->Kind == HcFxValueBinary && (Value->Op == "+" || Value->Op == "-") &&
        Value->Args[1]->Kind == HcFxValueNumber && Value->Args[1]->Base != HcBaseFloat)
    {
        Read = Value->Args[0];
        HasLiteral = TRUE;
        Literal = Value->Op == "-" ? -Value->Args[1]->Number.Int : Value->Args[1]->Number.Int;
    }

    if (Read->Kind != HcFxValueName)
        return Error(Value->Location, "Effect expressions in state assignments are not supported yet");
    Var = FindVariable(Read->Name);
    Component = HcFxSwizzleComponent(Read->Swizzle);
    if (Var == nullptr || Var->Type->Class != HC_FX_CLASS_NUMERIC || (Var->Type->Desc & 7) > 2 || Component == MAXUINT ||
        Var->Type->Elements != 0)
    {
        return Error(Value->Location, "Effect expressions in state assignments are not supported yet");
    }

    Base = (Var->Type->Desc >> 3) & 0x1F;
    if ((HasLiteral && Base != 2 && Base != 3) || Base == 4)
        return Error(Value->Location, "Effect expressions in state assignments are not supported yet");

    Table = HcFxExpressionTable(*Var, Fx5 ? 0x500 : Fx41 ? 0x401 : 0x400);

    HcFxPutWord(Literals, HasLiteral ? 4 : 0);
    if (HasLiteral)
    {
        HcFxPutWord(Literals, (UINT)Literal);
        HcFxPutWord(Literals, 0);
        HcFxPutWord(Literals, 0);
        HcFxPutWord(Literals, 0);
    }

    HcFxPutWord(Code, 1);
    HcFxPutWord(Code, ((HasLiteral ? HC_FX_OP_IADD : Base == 1 ? HC_FX_OP_FTOU : HC_FX_OP_MOV) << 16) | 1);
    HcFxPutWord(Code, HasLiteral ? 2 : 1);
    HcFxPutWord(Code, 0);
    HcFxPutWord(Code, HC_FX_FILE_CONSTANT);
    HcFxPutWord(Code, Component);
    if (HasLiteral)
    {
        HcFxPutWord(Code, 0);
        HcFxPutWord(Code, HC_FX_FILE_LITERAL);
        HcFxPutWord(Code, 0);
    }
    HcFxPutWord(Code, 0);
    HcFxPutWord(Code, HC_FX_FILE_OUTPUT);
    HcFxPutWord(Code, 0);
    /* Every expression program ends with this pattern */
    HcFxPutWord(Code, 0xF0F0F0F0);
    HcFxPutWord(Code, 0x0F0F0F0F);
    HcFxPutWord(Code, 0x0000FFFF);

    hr = Container.Add(HC_TAG_CTAB, Table.data(), (UINT)Table.size());
    if (SUCCEEDED(hr))
        hr = Container.Add(HC_TAG_CLI4, Literals.data(), (UINT)Literals.size());
    if (SUCCEEDED(hr))
        hr = Container.Add(HC_TAG_FXLC, Code.data(), (UINT)Code.size());
    if (SUCCEEDED(hr))
        hr = Container.ToBlob(HcHashRetailData, &Built);
    if (FAILED(hr))
    {
        Result = hr;
        Failed = TRUE;
        return FALSE;
    }

    Blob.assign((const BYTE*)Built->GetBufferPointer(), (const BYTE*)Built->GetBufferPointer() + Built->GetBufferSize());
    Built->Release();
    return TRUE;
}
