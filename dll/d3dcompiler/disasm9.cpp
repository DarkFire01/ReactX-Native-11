/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 1 to 3 listing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"

#include <d3d9types.h>

#define HC_SM2_TAG_CTAB HC_FOURCC('C', 'T', 'A', 'B')
#define HC_SM2_TAG_DBUG HC_FOURCC('D', 'B', 'U', 'G')
#define HC_SM2_TAG_TEXT HC_FOURCC('T', 'E', 'X', 'T')
#define HC_SM2_TAG_PRES HC_FOURCC('P', 'R', 'E', 'S')

#define HC_SM2_COMMENT 0xFFFE
#define HC_SM2_END 0xFFFF
#define HC_SM2_PHASE 0xFFFD

#define HC_SM2_VS 0xFFFE0000u
#define HC_SM2_PS 0xFFFF0000u
#define HC_SM2_LIB_VS 0x4C560000u
#define HC_SM2_LIB_PS 0x4C500000u
#define HC_SM2_TX 0x54580000u

/* Register sets of the constant table */
#define HC_SM2_SET_BOOL 0
#define HC_SM2_SET_INT4 1
#define HC_SM2_SET_FLOAT4 2
#define HC_SM2_SET_SAMPLER 3

/* Opcode numbers of the version 1 to 3 token stream */
enum HC_SM2_OPCODE
{
    HcSm2Nop = 0, HcSm2Mov, HcSm2Add, HcSm2Sub, HcSm2Mad, HcSm2Mul, HcSm2Rcp, HcSm2Rsq, HcSm2Dp3, HcSm2Dp4,
    HcSm2Min, HcSm2Max, HcSm2Slt, HcSm2Sge, HcSm2Exp, HcSm2Log, HcSm2Lit, HcSm2Dst, HcSm2Lrp, HcSm2Frc,
    HcSm2M4x4, HcSm2M4x3, HcSm2M3x4, HcSm2M3x3, HcSm2M3x2, HcSm2Call, HcSm2CallNz, HcSm2Loop, HcSm2Ret,
    HcSm2EndLoop, HcSm2Label, HcSm2Dcl, HcSm2Pow, HcSm2Crs, HcSm2Sgn, HcSm2Abs, HcSm2Nrm, HcSm2SinCos,
    HcSm2Rep, HcSm2EndRep, HcSm2If, HcSm2IfC, HcSm2Else, HcSm2EndIf, HcSm2Break, HcSm2BreakC, HcSm2Mova,
    HcSm2DefB, HcSm2DefI,
    HcSm2TexCoord = 64, HcSm2TexKill, HcSm2Tex, HcSm2TexBem, HcSm2TexBemL, HcSm2TexReg2Ar, HcSm2TexReg2Gb,
    HcSm2TexM3x2Pad, HcSm2TexM3x2Tex, HcSm2TexM3x3Pad, HcSm2TexM3x3Tex, HcSm2Reserved0, HcSm2TexM3x3Spec,
    HcSm2TexM3x3VSpec, HcSm2ExpP, HcSm2LogP, HcSm2Cnd, HcSm2Def, HcSm2TexReg2Rgb, HcSm2TexDp3Tex,
    HcSm2TexM3x2Depth, HcSm2TexDp3, HcSm2TexM3x3, HcSm2TexDepth, HcSm2Cmp, HcSm2Bem, HcSm2Dp2Add, HcSm2Dsx,
    HcSm2Dsy, HcSm2TexLdd, HcSm2SetP, HcSm2TexLdl, HcSm2BreakP, HcSm2Trunc, HcSm2Sin, HcSm2Cos,
};

/* How an opcode prints and what it costs in the slot estimate */
struct HC_SM2_OPCODE_INFO
{
    const char* Name;
    UCHAR Arithmetic;
    UCHAR Texture;
    BOOLEAN Opens;
};

static const HC_SM2_OPCODE_INFO HcSm2Opcodes[] =
{
    { "nop", 0, 0 }, { "mov", 1, 0 }, { "add", 1, 0 }, { "sub", 1, 0 }, { "mad", 1, 0 }, { "mul", 1, 0 },
    { "rcp", 1, 0 }, { "rsq", 1, 0 }, { "dp3", 1, 0 }, { "dp4", 1, 0 }, { "min", 1, 0 }, { "max", 1, 0 },
    { "slt", 1, 0 }, { "sge", 1, 0 }, { "exp", 1, 0 }, { "log", 1, 0 }, { "lit", 1, 0 }, { "dst", 1, 0 },
    { "lrp", 1, 0 }, { "frc", 1, 0 }, { "m4x4", 4, 0 }, { "m4x3", 3, 0 }, { "m3x4", 4, 0 }, { "m3x3", 3, 0 },
    { "m3x2", 2, 0 }, { "call", 2, 0 }, { "callnz", 3, 0 }, { "loop", 3, 0, TRUE }, { "ret", 1, 0 },
    { "endloop", 2, 0 }, { "label", 0, 0 }, { "dcl", 0, 0 }, { "pow", 3, 0 }, { "crs", 2, 0 }, { "sgn", 3, 0 },
    { "abs", 1, 0 }, { "nrm", 3, 0 }, { "sincos", 8, 0 }, { "rep", 3, 0, TRUE }, { "endrep", 2, 0 },
    { "if", 3, 0, TRUE }, { "if", 3, 0, TRUE }, { "else", 1, 0, TRUE }, { "endif", 1, 0 }, { "break", 1, 0 },
    { "break", 3, 0 }, { "mova", 1, 0 }, { "defb", 0, 0 }, { "defi", 0, 0 },
};

static const HC_SM2_OPCODE_INFO HcSm2TextureOpcodes[] =
{
    { "texcoord", 0, 1 }, { "texkill", 1, 0 }, { "tex", 0, 1 }, { "texbem", 0, 1 }, { "texbeml", 0, 1 },
    { "texreg2ar", 0, 1 }, { "texreg2gb", 0, 1 }, { "texm3x2pad", 0, 1 }, { "texm3x2tex", 0, 1 },
    { "texm3x3pad", 0, 1 }, { "texm3x3tex", 0, 1 }, { "reserved0", 0, 0 }, { "texm3x3spec", 0, 1 },
    { "texm3x3vspec", 0, 1 }, { "expp", 1, 0 }, { "logp", 1, 0 }, { "cnd", 1, 0 }, { "def", 0, 0 },
    { "texreg2rgb", 0, 1 }, { "texdp3tex", 0, 1 }, { "texm3x2depth", 0, 1 }, { "texdp3", 0, 1 },
    { "texm3x3", 0, 1 }, { "texdepth", 1, 0 }, { "cmp", 1, 0 }, { "bem", 2, 0 }, { "dp2add", 2, 0 },
    { "dsx", 2, 0 }, { "dsy", 2, 0 }, { "texldd", 2, 1 }, { "setp", 1, 0 }, { "texldl", 0, 2 },
    { "break", 3, 0 }, { "trunc", 1, 0 }, { "sin", 1, 0 }, { "cos", 1, 0 },
};

/* Source line and variable tables from the DBUG comment */
struct HC_SM2_DEBUG
{
    const BYTE* Base;
    UINT Size;
    UINT FileCount;
    const BYTE* Files;
    const BYTE* Lines;
    const BYTE* LinesEnd;
    const BYTE* Variables;
    const BYTE* VariablesEnd;
    const char* EntryName;
};

/* Running state of one listing */
struct HC_SM2_STATE
{
    HcDisasmText* Out;
    UINT Version;
    const UINT* Start;
    HC_SM2_DEBUG Debug;
    const BYTE* Line;
    UINT LastFile;
    UINT LastLine;
    UINT BlockLine;
    UINT MaxTemp;
};

static BOOL
HcSm2IsKnownProgram(
    _In_ UINT Version)
{
    switch (Version & 0xFFFF0000)
    {
        case 0x46580000:
        case HC_SM2_LIB_PS:
        case HC_SM2_LIB_VS:
        case HC_SM2_TX:
        case 0x7FFE0000:
        case 0x7FFF0000:
        case HC_SM2_VS:
        case HC_SM2_PS:
            return TRUE;
        default:
            return FALSE;
    }
}

/* Walks the token stream for a comment block with the given tag; S_FALSE when there is none */
static HRESULT
HcSm2FindComment(
    _In_reads_bytes_(Size) const UINT* Tokens,
    _In_ SIZE_T Size,
    _In_ UINT Tag,
    _Out_ const BYTE** Data,
    _Out_ UINT* Length)
{
    SIZE_T Left;
    UINT Version;

    *Data = nullptr;
    *Length = 0;
    if (Tokens == nullptr || Size < 4)
        return HC_E_INVALIDCALL;

    Version = Tokens[0];
    if (!HcSm2IsKnownProgram(Version))
        return E_FAIL;

    Left = Size - 4;
    for (const UINT* Cursor = Tokens + 1; ; Cursor++)
    {
        UINT Token;
        UINT Skip;

        if (Left < 4)
            return HC_E_INVALIDCALL;

        Token = *Cursor;
        Left -= 4;
        if (Token & 0x80000000)
            continue;

        if ((Token & 0xFFFF) == HC_SM2_END)
            return S_FALSE;

        if ((Token & 0xFFFF) == HC_SM2_COMMENT)
        {
            Skip = (Token >> 16) & 0x7FFF;
            if ((Left >> 2) < Skip)
                return HC_E_INVALIDCALL;
            if (Skip > 1 && Cursor[1] == Tag)
            {
                *Data = reinterpret_cast<const BYTE*>(Cursor + 2);
                *Length = 4 * Skip - 4;
                return S_OK;
            }
        }
        else if ((Version & 0xFFFF) >= 0x200)
        {
            Skip = (Token >> 24) & 0xF;
            if ((Left >> 2) < Skip)
                return HC_E_INVALIDCALL;
        }
        else if ((Token & 0xFFFF) == HcSm2Def)
        {
            if ((Left & ~(SIZE_T)3) < 20)
                return HC_E_INVALIDCALL;
            Cursor += 5;
            Left -= 20;
            continue;
        }
        else
        {
            continue;
        }

        Cursor += Skip;
        Left -= 4 * (SIZE_T)Skip;
    }
}

/* Offset based string lookup used by the constant table and debug data; offset zero means none */
static const char*
HcSm2String(
    _In_ UINT Offset,
    _In_ const BYTE* Base,
    _In_ UINT Size)
{
    if (Offset == 0 || Offset >= Size)
        return nullptr;

    return reinterpret_cast<const char*>(Base + Offset);
}

static const char*
HcSm2TypeName(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D_SVT_VOID: return "void";
        case D3D_SVT_BOOL: return "bool";
        case D3D_SVT_INT: return "int";
        case D3D_SVT_FLOAT: return "float";
        case D3D_SVT_STRING: return "string";
        case D3D_SVT_TEXTURE: return "Texture";
        case D3D_SVT_TEXTURE1D: return "Texture1D";
        case D3D_SVT_TEXTURE2D: return "Texture2D";
        case D3D_SVT_TEXTURE3D: return "Texture3D";
        case D3D_SVT_TEXTURECUBE: return "TextureCube";
        case D3D_SVT_SAMPLER: return "sampler";
        case D3D_SVT_SAMPLER1D: return "sampler1D";
        case D3D_SVT_SAMPLER2D: return "sampler2D";
        case D3D_SVT_SAMPLER3D: return "sampler3D";
        case D3D_SVT_SAMPLERCUBE: return "samplerCUBE";
        case D3D_SVT_PIXELSHADER: return "PixelShader";
        case D3D_SVT_VERTEXSHADER: return "VertexShader";
        case D3D_SVT_PIXELFRAGMENT: return "pixelfragment";
        case D3D_SVT_VERTEXFRAGMENT: return "vertexfragment";
        case D3D_SVT_UINT: return "uint";
        case D3D_SVT_UINT8: return "byte";
        case D3D_SVT_GEOMETRYSHADER: return "GeometryShader";
        case D3D_SVT_RASTERIZER: return "RasterizerState";
        case D3D_SVT_DEPTHSTENCIL: return "DepthStencilState";
        case D3D_SVT_BLEND: return "BlendState";
        case D3D_SVT_BUFFER: return "Buffer";
        case D3D_SVT_TEXTURE1DARRAY: return "Texture1DArray";
        case D3D_SVT_TEXTURE2DARRAY: return "Texture2DArray";
        case D3D_SVT_RENDERTARGETVIEW: return "RenderTargetView";
        case D3D_SVT_DEPTHSTENCILVIEW: return "DepthStencilView";
        case D3D_SVT_TEXTURE2DMS: return "Texture2DMS";
        case D3D_SVT_TEXTURE2DMSARRAY: return "Texture2DMSArray";
        case D3D_SVT_TEXTURECUBEARRAY: return "TextureCubeArray";
        case D3D_SVT_HULLSHADER: return "HullShader";
        case D3D_SVT_DOMAINSHADER: return "DomainShader";
        case D3D_SVT_INTERFACE_POINTER: return "interface";
        case D3D_SVT_COMPUTESHADER: return "ComputeShader";
        case D3D_SVT_DOUBLE: return "double";
        case D3D_SVT_MIN8FLOAT: return "min8float";
        case D3D_SVT_MIN10FLOAT: return "min10float";
        case D3D_SVT_MIN16FLOAT: return "min16float";
        case D3D_SVT_MIN12INT: return "min12int";
        case D3D_SVT_MIN16INT: return "min16int";
        case D3D_SVT_MIN16UINT: return "min16uint";
        default: return "UNKNOWN";
    }
}

static VOID
HcSm2Indent(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Depth)
{
    Out->Printf("//   ");
    for (UINT Level = 0; Level < Depth; Level++)
        Out->Printf("    ");
}

/* Prints a constant table type; Info points at class, type, rows, columns, elements, members, member offset */
static VOID
HcSm2PrintType(
    _Inout_ HcDisasmText* Out,
    _In_ const BYTE* Table,
    _In_ UINT TableSize,
    _In_opt_z_ const char* Name,
    _In_ const BYTE* Info,
    _In_ UINT Depth,
    _In_ UINT Index,
    _Inout_ BOOL* AfterStruct)
{
    USHORT Class = HcReadUshort(Info);
    const char* TypeName = HcSm2TypeName(HcReadUshort(Info + 2));
    USHORT Rows = HcReadUshort(Info + 4);
    USHORT Columns = HcReadUshort(Info + 6);
    USHORT Elements = HcReadUshort(Info + 8);
    USHORT Members = HcReadUshort(Info + 10);

    HcSm2Indent(Out, Depth);
    if (*AfterStruct || (Index != 0 && Class == D3D_SVC_STRUCT))
    {
        Out->Printf("\n");
        HcSm2Indent(Out, Depth);
    }
    *AfterStruct = Class == D3D_SVC_STRUCT;

    switch (Class)
    {
        case D3D_SVC_SCALAR:
        case D3D_SVC_OBJECT:
            Out->Printf("%s", TypeName);
            break;
        case D3D_SVC_VECTOR:
            Out->Printf("%s%u", TypeName, Columns);
            break;
        case D3D_SVC_MATRIX_ROWS:
            Out->Printf("row_major %s%ux%u", TypeName, Rows, Columns);
            break;
        case D3D_SVC_MATRIX_COLUMNS:
            Out->Printf("%s%ux%u", TypeName, Rows, Columns);
            break;
        case D3D_SVC_STRUCT:
        {
            const BYTE* Member = Table + HcReadUint(Info + 12);
            const BYTE* End = Table + TableSize;
            BOOL InnerStruct = FALSE;

            Out->Printf("struct\n");
            HcSm2Indent(Out, Depth);
            Out->Printf("{\n");
            for (UINT Field = 0; Field < Members; Field++, Member += 8)
            {
                if (Member < Table || Member + 8 < Member || Member + 8 >= End)
                {
                    Out->Printf("<invalid member offset>\n");
                    break;
                }

                HcSm2PrintType(Out, Table, TableSize, HcSm2String(HcReadUint(Member), Table, TableSize),
                               Table + HcReadUint(Member + 4), Depth + 1, Field, &InnerStruct);
            }
            Out->Printf("//\n");
            HcSm2Indent(Out, Depth);
            Out->Printf("}");
            break;
        }
        default:
            break;
    }

    Out->Printf(" %s", Name);
    if (Elements > 1)
        Out->Printf("[%u]", Elements);
    Out->Printf(";\n");
}

static char
HcSm2RegisterSetLetter(
    _In_ USHORT Set)
{
    switch (Set)
    {
        case HC_SM2_SET_BOOL: return 'b';
        case HC_SM2_SET_INT4: return 'i';
        case HC_SM2_SET_FLOAT4: return 'c';
        case HC_SM2_SET_SAMPLER: return 's';
        default: return 'x';
    }
}

/* Prints the parameter, register and default value tables of the constant table comment */
static HRESULT
HcSm2PrintConstantTable(
    _Inout_ HcDisasmText* Out,
    _In_opt_z_ const char* Comments,
    _In_reads_bytes_(Size) const UINT* Tokens,
    _In_ SIZE_T Size)
{
    const BYTE* Table;
    const BYTE* Infos;
    const BYTE* End;
    const char* Creator;
    const char* Previous = nullptr;
    UINT TableSize;
    UINT Count;
    UINT Width = 12;
    BOOL AfterStruct = FALSE;
    BOOL AnyDefaults = FALSE;
    std::vector<UINT> Order;
    HRESULT hr;

    hr = HcSm2FindComment(Tokens, Size, HC_SM2_TAG_CTAB, &Table, &TableSize);
    if (hr != S_OK)
        return hr;

    Out->Printf("//\n");
    Out->Printf("// Generated by ");
    Creator = HcSm2String(HcReadUint(Table + 4), Table, TableSize);
    if (Creator != nullptr)
        Out->Printf("%s", Creator);
    else
        Out->Printf("Microsoft (R) D3DX9 Shader Disassembler");
    Out->Printf("\n");
    if (Comments != nullptr)
        Out->Printf("%s", Comments);

    Count = HcReadUint(Table + 12);
    if (Count == 0)
        return S_OK;

    Infos = Table + HcReadUint(Table + 16);
    End = Table + TableSize;
    if (Infos < Table || Infos + 20ull * Count < Infos || Infos + 20ull * Count >= End)
    {
        Out->Printf("<invalid constant table>\n");
        return E_FAIL;
    }

    /* Registers are listed by register set, then by register number */
    for (UINT Index = 0; Index < Count; Index++)
    {
        USHORT Set = HcReadUshort(Infos + 20 * Index + 4);
        USHORT Register = HcReadUshort(Infos + 20 * Index + 6);
        UINT Slot = 0;

        while (Slot < Index)
        {
            const BYTE* Other = Infos + 20 * Order[Slot];

            if (Set < HcReadUshort(Other + 4) || (Set == HcReadUshort(Other + 4) && Register < HcReadUshort(Other + 6)))
                break;
            Slot++;
        }
        Order.insert(Order.begin() + Slot, Index);
    }

    Out->Printf("//\n");
    Out->Printf("// Parameters:\n");
    Out->Printf("//\n");
    for (UINT Index = 0; Index < Count; Index++)
    {
        const BYTE* Info = Infos + 20 * Index;
        const char* Name = HcSm2String(HcReadUint(Info), Table, TableSize);
        const BYTE* Type;

        if (Name == nullptr)
            return E_FAIL;
        if (Previous != nullptr && strcmp(Name, Previous) == 0)
            continue;

        Type = Table + HcReadUint(Info + 12);
        if (Type < Table || Type + 16 < Type || Type + 16 >= End)
        {
            Out->Printf("<invalid type offset>\n");
            return E_FAIL;
        }

        HcSm2PrintType(Out, Table, TableSize, Name, Type, 0, Index, &AfterStruct);
        Width = std::max<UINT>(Width, (UINT)strlen(Name));
        Previous = Name;
    }

    Out->Printf("//\n");
    Out->Printf("//\n");
    Out->Printf("// Registers:\n");
    Out->Printf("//\n");
    Out->Printf("//   Name");
    for (UINT Pad = 4; Pad < Width; Pad++)
        Out->Printf(" ");
    Out->Printf(" Reg   Size\n");
    Out->Printf("//   ");
    for (UINT Pad = 0; Pad < Width; Pad++)
        Out->Printf("-");
    Out->Printf(" ----- ----\n");

    for (UINT Index : Order)
    {
        const BYTE* Info = Infos + 20 * Index;
        const char* Name = HcSm2String(HcReadUint(Info), Table, TableSize);

        if (Name == nullptr)
            return E_FAIL;

        Out->Printf("//   ");
        Out->Printf("%s", Name);
        for (UINT Pad = (UINT)strlen(Name); Pad < Width; Pad++)
            Out->Printf(" ");
        Out->Printf(" %c%-4u", HcSm2RegisterSetLetter(HcReadUshort(Info + 4)), HcReadUshort(Info + 6));
        Out->Printf(" %4u", HcReadUshort(Info + 8));
        Out->Printf("\n");
    }
    Out->Printf("//\n");

    for (UINT Index : Order)
    {
        const BYTE* Info = Infos + 20 * Index;
        const char* Name = HcSm2String(HcReadUint(Info), Table, TableSize);
        USHORT Set = HcReadUshort(Info + 4);
        UINT DefaultOffset = HcReadUint(Info + 16);
        const BYTE* Value;

        if (Name == nullptr)
            return E_FAIL;
        if (Set != HC_SM2_SET_BOOL && Set != HC_SM2_SET_INT4 && Set != HC_SM2_SET_FLOAT4)
            continue;
        if (DefaultOffset == 0 || !Out->DefaultValues)
            continue;

        if (!AnyDefaults)
        {
            Out->Printf("//\n");
            Out->Printf("// Default values:\n");
            AnyDefaults = TRUE;
        }
        Out->Printf("//\n");
        Out->Printf("//   %s\n", Name);

        Value = Table + DefaultOffset;
        for (UINT Register = 0; Register < HcReadUshort(Info + 8); Register++)
        {
            Out->Printf("//     %c%-4u= ", HcSm2RegisterSetLetter(Set), Register + HcReadUshort(Info + 6));
            if (Value < Table || Value + 4 < Value || Value + 4 >= End)
            {
                Out->Printf("<invalid default value offset>\n");
                return E_FAIL;
            }

            if (Set == HC_SM2_SET_BOOL)
            {
                Out->Printf(HcReadUint(Value) ? "true" : "false");
                Value += 4;
            }
            else if (Set == HC_SM2_SET_INT4)
            {
                Out->Printf("{ %d, %d, %d, %d }", (INT)HcReadUint(Value), (INT)HcReadUint(Value + 4), (INT)HcReadUint(Value + 8),
                            (INT)HcReadUint(Value + 12));
                Value += 16;
            }
            else
            {
                float Lanes[4];

                memcpy(Lanes, Value, sizeof(Lanes));
                Out->Printf("{ %g, %g, %g, %g }", Lanes[0], Lanes[1], Lanes[2], Lanes[3]);
                Value += 16;
            }
            Out->Printf(";\n");
        }
    }

    if (AnyDefaults)
        Out->Printf("//\n");
    Out->Printf("\n");
    return S_OK;
}

static VOID
HcSm2PrintSwizzle(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Token)
{
    static const char* const Letters[] = { "x", "y", "z", "w" };
    UINT Swizzle = (Token >> 16) & 0xFF;
    UINT First = Swizzle & 3;
    UINT Same = 1;

    if (Swizzle == 0xE4)
        return;

    Out->Printf(".");
    while (Same < 4 && ((Swizzle >> (2 * Same)) & 3) == First)
        Same++;

    if (Same >= 4)
    {
        Out->Printf(Letters[First]);
        return;
    }

    for (UINT Lane = 0; Lane < 4; Lane++)
        Out->Printf(Letters[(Swizzle >> (2 * Lane)) & 3]);
}

static VOID
HcSm2PrintMinPrecision(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Token)
{
    UINT Precision = (Token >> 14) & 3;

    if (Precision != 1 && Precision != 2)
        return;

    Out->SetColor(HcColorComment);
    Out->Printf(Precision == 1 ? " {min16f}" : " {min2_8f}");
    Out->UnsetColor();
}

static VOID
HcSm2PrintRegister(
    _Inout_ HC_SM2_STATE* State,
    _In_ UINT Token,
    _In_opt_ const UINT* Relative)
{
    HcDisasmText* Out = State->Out;
    UINT Number = Token & 0x7FF;
    UINT Type = ((Token >> 28) & 7) | ((Token >> 8) & 0x18);
    static const UINT Nested = 0;

    /* Without the parameter bit the token names no known register */
    if (!(Token & 0x80000000))
        Type = MAXUINT;

    switch (Type)
    {
        case D3DSPR_TEMP:
            Out->Printf("r%u", Number);
            State->MaxTemp = std::max(State->MaxTemp, Number);
            break;
        case D3DSPR_INPUT: Out->Printf("v%u", Number); break;
        case D3DSPR_CONST: Out->Printf("c%u", Number); break;
        case D3DSPR_ADDR:
            if ((State->Version & 0xFFFF0000) == HC_SM2_VS || (State->Version & 0xFFFF0000) == HC_SM2_LIB_VS)
                Out->Printf("a%u", Number);
            else
                Out->Printf("t%u", Number);
            break;
        case D3DSPR_RASTOUT:
            if (Number == 0)
                Out->Printf("oPos");
            else if (Number == 1)
                Out->Printf("oFog");
            else if (Number == 2)
                Out->Printf("oPts");
            else
                Out->Printf("oX%u", Number);
            break;
        case D3DSPR_ATTROUT: Out->Printf("oD%u", Number); break;
        case D3DSPR_TEXCRDOUT: Out->Printf((State->Version & 0xFFFF) >= 0x300 ? "o%u" : "oT%u", Number); break;
        case D3DSPR_CONSTINT: Out->Printf("i%u", Number); break;
        case D3DSPR_COLOROUT: Out->Printf("oC%u", Number); break;
        case D3DSPR_DEPTHOUT: Out->Printf("oDepth"); break;
        case D3DSPR_SAMPLER: Out->Printf("s%u", Number); break;
        case D3DSPR_CONST2: Out->Printf("c%u", Number + 2048); break;
        case D3DSPR_CONST3: Out->Printf("c%u", Number + 4096); break;
        case D3DSPR_CONST4: Out->Printf("c%u", Number + 6144); break;
        case D3DSPR_CONSTBOOL: Out->Printf("b%u", Number); break;
        case D3DSPR_LOOP: Out->Printf("aL"); break;
        case D3DSPR_MISCTYPE:
            if (Number == 0)
                Out->Printf("vPos");
            else if (Number == 1)
                Out->Printf("vFace");
            else
                Out->Printf("m%u", Number);
            break;
        case D3DSPR_LABEL: Out->Printf("l%u", Number); break;
        case D3DSPR_PREDICATE: Out->Printf("p%u", Number); break;
        default: Out->Printf("x%u", Number); break;
    }

    if (Token & D3DSHADER_ADDRMODE_RELATIVE)
    {
        /* Version 1 shaders always index with a0.x */
        UINT Index = Relative != nullptr ? *Relative : (0x80000000u | (D3DSPR_ADDR << 28));

        Out->Printf("[");
        HcSm2PrintRegister(State, Index, &Nested);
        HcSm2PrintSwizzle(Out, Index);
        Out->Printf("]");
    }
}

static VOID
HcSm2ReadDebugInfo(
    _In_reads_bytes_(Size) const UINT* Tokens,
    _In_ SIZE_T Size,
    _Out_ HC_SM2_DEBUG* Debug,
    _Out_ HRESULT* Result)
{
    static const UINT Empty[10] = { 40 };
    const BYTE* Data;
    UINT Length;

    *Debug = HC_SM2_DEBUG();
    *Result = HcSm2FindComment(Tokens, Size, HC_SM2_TAG_DBUG, &Data, &Length);
    if (FAILED(*Result))
        return;

    if (*Result == S_FALSE)
    {
        Data = reinterpret_cast<const BYTE*>(Empty);
        Length = sizeof(Empty);
    }

    Debug->Base = Data;
    Debug->Size = Length;
    Debug->FileCount = HcReadUint(Data + 12);
    Debug->Files = Data + HcReadUint(Data + 16);
    Debug->Lines = Data + HcReadUint(Data + 24);
    Debug->LinesEnd = Debug->Lines + 8ull * HcReadUint(Data + 20);
    Debug->Variables = Data + HcReadUint(Data + 32);
    Debug->VariablesEnd = Debug->Variables + 20ull * HcReadUint(Data + 28);
    Debug->EntryName = HcReadUint(Data + 36) != 0 ? reinterpret_cast<const char*>(Data + HcReadUint(Data + 36)) : "";
}

/* Emits #line markers when the instruction at Position starts a new source line */
static VOID
HcSm2TrackLine(
    _Inout_ HC_SM2_STATE* State,
    _In_ UINT Position)
{
    HcDisasmText* Out = State->Out;
    const HC_SM2_DEBUG* Debug = &State->Debug;
    const BYTE* Entry = State->Line;
    UINT Line = HcReadUshort(Entry);
    UINT File = HcReadUshort(Entry + 2);

    if (Position == HcReadUint(Entry + 4) / 4)
    {
        if (File == State->LastFile)
        {
            if (Line != State->LastLine)
            {
                if (Line > State->LastLine + 2 || Line + 2 < State->LastLine || Line > State->BlockLine + 10 ||
                    Line + 10 < State->BlockLine)
                {
                    Out->Printf("\n");
                    Out->SetColor(HcColorKeyword);
                    Out->Printf("#line ");
                    Out->UnsetColor();
                    Out->SetColor(HcColorLiteral);
                    Out->Printf("%u\n", Line);
                    Out->UnsetColor();
                    State->BlockLine = Line;
                }
                State->LastLine = Line;
            }
        }
        else
        {
            if (File != 0xFFFF && File < Debug->FileCount)
            {
                Out->Printf("\n");
                Out->SetColor(HcColorKeyword);
                Out->Printf("#line ");
                Out->UnsetColor();
                Out->SetColor(HcColorLiteral);
                Out->Printf("%u \"%s\"\n", Line, reinterpret_cast<const char*>(Debug->Base + HcReadUint(Debug->Files + 4 * File)));
                Out->UnsetColor();
                State->BlockLine = Line;
            }
            State->LastFile = File;
            State->LastLine = Line;
        }
    }

    while (Entry < Debug->LinesEnd && Position >= HcReadUint(Entry + 4) / 4)
    {
        Entry += 8;
        if (Entry >= Debug->LinesEnd || Position < HcReadUint(Entry + 4) / 4)
            break;
    }
    State->Line = Entry;
}

/* Comment naming the HLSL variables an instruction writes */
static VOID
HcSm2PrintVariables(
    _Inout_ HC_SM2_STATE* State)
{
    HcDisasmText* Out = State->Out;
    const HC_SM2_DEBUG* Debug = &State->Debug;
    UINT Instruction = (UINT)((State->Line - Debug->Lines) / 8) - 1;
    const char* Scope[4] = {};
    const char* Name[4] = {};
    UINT Component[4] = {};
    BOOL Found = FALSE;

    for (const BYTE* Record = Debug->Variables; Record < Debug->VariablesEnd; Record += 20)
    {
        const BYTE* Element = Debug->Base + HcReadUint(Record + 16);
        const BYTE* Last = Element + 12ull * HcReadUint(Record + 12);

        for (; Element < Last; Element += 12)
        {
            if (HcReadUint(Element) != Instruction)
                continue;

            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                USHORT Value = HcReadUshort(Element + 4 + 2 * Lane);

                if (Value == 0xFFFF)
                    continue;

                Scope[Lane] = HcReadUint(Record) ? reinterpret_cast<const char*>(Debug->Base + HcReadUint(Record)) : nullptr;
                Name[Lane] = HcReadUint(Record + 4) ? reinterpret_cast<const char*>(Debug->Base + HcReadUint(Record + 4)) : nullptr;
                Component[Lane] = Value;
                Found = TRUE;
            }
            break;
        }
    }

    Out->SetColor(HcColorComment);
    if (Found)
    {
        const char* LastScope = nullptr;
        const char* LastName = nullptr;
        BOOL Any = FALSE;

        Out->Printf("  // ");
        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (Name[Lane] == nullptr)
                continue;

            if (LastScope == Scope[Lane] && LastName == Name[Lane])
            {
                Out->Printf(",%d", Component[Lane]);
            }
            else
            {
                if (Any)
                    Out->Printf(">, ");
                if (Scope[Lane] == nullptr)
                    Out->Printf("::");
                else if (strcmp(Scope[Lane], Debug->EntryName) != 0)
                    Out->Printf("%s::", Scope[Lane]);
                Out->Printf("%s<%d", Name[Lane], Component[Lane]);
            }
            LastScope = Scope[Lane];
            LastName = Name[Lane];
            Any = TRUE;
        }
        if (Any)
            Out->Printf(">");
    }
    Out->UnsetColor();
}

static VOID
HcSm2PrintDeclaration(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Version,
    _In_ UINT Token)
{
    static const char* const Usages[] =
    {
        "_position", "_blendweight", "_blendindices", "_normal", "_psize", "_texcoord", "_tangent", "_binormal",
        "_tessfactor", "_positiont", "_color", "_fog", "_depth", "_sample",
    };
    UINT Sampler = Token & 0x78000000;

    if (Sampler != 0)
    {
        switch (Sampler)
        {
            case D3DSTT_2D: Out->Printf("_2d"); break;
            case D3DSTT_CUBE: Out->Printf("_cube"); break;
            case D3DSTT_VOLUME: Out->Printf("_volume"); break;
            default: Out->Printf("_unknown"); break;
        }
        return;
    }

    if ((Token & 0x7FFFFFFF) == 0 && (Version & 0xFFFF0000) != HC_SM2_VS)
        return;

    if ((Token & 0xF) < ARRAYSIZE(Usages))
        Out->Printf(Usages[Token & 0xF]);
    else
        Out->Printf("_unknown");

    if ((Token >> 16) & 0xF)
        Out->Printf("%u", (Token >> 16) & 0xF);
}

static VOID
HcSm2PrintComparison(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Control)
{
    static const char* const Names[] = { "_gt", "_eq", "_ge", "_lt", "_ne", "_le" };

    if (Control >= 1 && Control <= 6)
        Out->Printf(Names[Control - 1]);
}

static VOID
HcSm2PrintSourceModifier(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Modifier,
    _In_ BOOL Prefix)
{
    if (Prefix)
    {
        switch (Modifier)
        {
            case D3DSPSM_NEG:
            case D3DSPSM_BIASNEG:
            case D3DSPSM_SIGNNEG:
            case D3DSPSM_X2NEG:
            case D3DSPSM_ABSNEG:
                Out->Printf("-");
                break;
            case D3DSPSM_COMP:
                Out->Printf("1-");
                break;
            case D3DSPSM_NOT:
                Out->Printf("!");
                break;
            default:
                break;
        }
        return;
    }

    switch (Modifier)
    {
        case D3DSPSM_BIAS:
        case D3DSPSM_BIASNEG:
            Out->Printf("_bias");
            break;
        case D3DSPSM_SIGN:
        case D3DSPSM_SIGNNEG:
            Out->Printf("_bx2");
            break;
        case D3DSPSM_X2:
        case D3DSPSM_X2NEG:
            Out->Printf("_x2");
            break;
        case D3DSPSM_DZ:
            Out->Printf("_dz");
            break;
        case D3DSPSM_DW:
            Out->Printf("_dw");
            break;
        case D3DSPSM_ABS:
        case D3DSPSM_ABSNEG:
            Out->Printf("_abs");
            break;
        default:
            break;
    }
}

/* Name and slot costs of an opcode, taking the shader version into account */
static HC_SM2_OPCODE_INFO
HcSm2Describe(
    _In_ UINT Opcode,
    _In_ UINT Control,
    _In_ UINT Version)
{
    HC_SM2_OPCODE_INFO Info = { "???", 0, 0, FALSE };
    USHORT Model = Version & 0xFFFF;

    if (Opcode == HC_SM2_PHASE)
    {
        Info.Name = "phase";
        return Info;
    }

    if (Opcode < ARRAYSIZE(HcSm2Opcodes))
    {
        Info = HcSm2Opcodes[Opcode];
        if ((Opcode == HcSm2Exp || Opcode == HcSm2Log) && Model == 0x101)
            Info.Arithmetic = 10;
        else if (Opcode == HcSm2Frc && Model == 0x101)
            Info.Arithmetic = 3;
        return Info;
    }

    if (Opcode >= HcSm2TexCoord && Opcode < HcSm2TexCoord + ARRAYSIZE(HcSm2TextureOpcodes))
    {
        Info = HcSm2TextureOpcodes[Opcode - HcSm2TexCoord];
        if (Opcode == HcSm2TexCoord && Model >= 0x104)
        {
            Info.Name = "texcrd";
        }
        else if (Opcode == HcSm2Tex && Model >= 0x104)
        {
            if (Control == 1)
                Info.Name = "texldp";
            else if (Control == 2)
                Info.Name = "texldb";
            else
                Info.Name = "texld";
        }
    }

    return Info;
}

/* Opcodes that carry a destination parameter */
static BOOL
HcSm2HasDestination(
    _In_ UINT Opcode)
{
    switch (Opcode)
    {
        case HcSm2Nop:
        case HcSm2Call:
        case HcSm2CallNz:
        case HcSm2Loop:
        case HcSm2Ret:
        case HcSm2EndLoop:
        case HcSm2Label:
        case HcSm2Rep:
        case HcSm2EndRep:
        case HcSm2If:
        case HcSm2IfC:
        case HcSm2Else:
        case HcSm2EndIf:
        case HcSm2Break:
        case HcSm2BreakC:
        case HC_SM2_PHASE:
            return FALSE;
        default:
            return TRUE;
    }
}

static HRESULT
HcSm2PrintProgram(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Version)
{
    switch (Version)
    {
        case 0xFFFE0201: Out->Printf("    vs_2_x\n"); return S_OK;
        case 0x4C560201: Out->Printf("    lib_4_0_vs_2_x\n"); return S_OK;
        case 0xFFFE02FF: Out->Printf("    vs_2_sw\n"); return S_OK;
        case 0xFFFE03FF: Out->Printf("    vs_3_sw\n"); return S_OK;
        case 0xFFFF0201: Out->Printf("    ps_2_x\n"); return S_OK;
        case 0x4C500201: Out->Printf("    lib_4_0_ps_2_x\n"); return S_OK;
        case 0xFFFF02FF: Out->Printf("    ps_2_sw\n"); return S_OK;
        case 0xFFFF03FF: Out->Printf("    ps_3_sw\n"); return S_OK;
        default: break;
    }

    switch (Version & 0xFFFF0000)
    {
        case HC_SM2_LIB_PS: Out->Printf("    lib_4_0_ps_%u_%u\n", (Version >> 8) & 0xFF, Version & 0xFF); return S_OK;
        case HC_SM2_LIB_VS: Out->Printf("    lib_4_0_vs_%u_%u\n", (Version >> 8) & 0xFF, Version & 0xFF); return S_OK;
        case HC_SM2_VS: Out->Printf("    vs_%u_%u\n", (Version >> 8) & 0xFF, Version & 0xFF); return S_OK;
        case HC_SM2_PS: Out->Printf("    ps_%u_%u\n", (Version >> 8) & 0xFF, Version & 0xFF); return S_OK;
        case HC_SM2_TX: return E_NOTIMPL;
        default: break;
    }

    Out->UnsetColor();
    Out->SetColor(HcColorComment);
    Out->Printf("// disassembly only available for VS and PS targets\n");
    Out->UnsetColor();
    return E_FAIL;
}

HRESULT
HcDisassembleSm2(
    _Inout_ HcDisasmText* Out,
    _In_opt_z_ const char* Comments,
    _In_ BOOL Standalone,
    _In_reads_bytes_(Bytes) const BYTE* Data,
    _In_ SIZE_T Bytes)
{
    HC_SM2_STATE State = {};
    SIZE_T Count = (Bytes + 3) / 4;
    SIZE_T Size = 4 * Count;
    std::vector<UINT> Copy(Count + 8, 0);
    const UINT* Tokens = Copy.data();
    const UINT* End = Tokens + Count;
    const UINT* Cursor;
    const BYTE* Unused;
    UINT UnusedLength;
    UINT Arithmetic = 0;
    UINT Texture = 0;
    UINT Depth = 0;
    HRESULT hr;

    /* Padding keeps parameter scans of a truncated stream inside the copy */
    memcpy(Copy.data(), Data, Bytes);

    /* Preshaders only come with effects, which this listing does not cover */
    if (!Out->InstructionOnly && HcSm2FindComment(Tokens, Size, HC_SM2_TAG_PRES, &Unused, &UnusedLength) == S_OK)
        return E_NOTIMPL;

    Out->SetColor(HcColorComment);
    if (Standalone && !Out->InstructionOnly)
        HcSm2PrintConstantTable(Out, Comments, Tokens, Size);

    HcSm2ReadDebugInfo(Tokens, Size, &State.Debug, &hr);
    if (FAILED(hr))
        return E_FAIL;

    State.Out = Out;
    State.Version = Tokens[0];
    State.Start = Tokens;
    State.Line = State.Debug.Lines;
    State.LastFile = MAXUINT;

    Out->UnsetColor();
    Out->SetColor(HcColorKeyword);
    hr = HcSm2PrintProgram(Out, State.Version);
    if (FAILED(hr))
        return hr;

    Cursor = Tokens + 1;
    for (;;)
    {
        UINT Token;
        UINT Opcode;
        UINT Control;
        UINT Before;
        BOOL HasDestination;
        BOOL Predicated = FALSE;
        BOOL Separator = FALSE;
        const UINT* Param;
        HC_SM2_OPCODE_INFO Info;

        if (Cursor >= End)
        {
            Out->Printf("Error: unexpected end of buffer\n");
            return E_FAIL;
        }

        Token = *Cursor;
        Opcode = Token & 0xFFFF;
        Control = (Token >> 16) & 0xFF;
        if (Opcode == HC_SM2_END)
            break;

        if (Opcode == HC_SM2_COMMENT)
        {
            UINT Length = Token >> 16;

            Cursor++;
            if (Length != 0 && *Cursor == HC_SM2_TAG_TEXT)
            {
                Out->SetColor(HcColorComment);
                for (UINT Level = 0; Level < Depth; Level++)
                    Out->Printf("  ");
                Out->Printf("    // %s\n", reinterpret_cast<const char*>(Cursor + 1));
                Out->UnsetColor();
            }
            Cursor += Length;
            continue;
        }

        if (State.Line < State.Debug.LinesEnd && !Out->NoDebugInfo)
            HcSm2TrackLine(&State, (UINT)(Cursor - Tokens));

        if (Out->Numbering)
        {
            BOOL Blank = Opcode == HcSm2Nop || Opcode == HcSm2Label || Opcode == HcSm2Dcl || Opcode == HcSm2DefB ||
                         Opcode == HcSm2DefI || Opcode == HcSm2Def || (Token & D3DSI_COISSUE);

            if (Blank)
            {
                Out->Printf("      ");
            }
            else
            {
                Out->SetColor(HcColorCode);
                Out->Printf("%4u%c ", Arithmetic, Out->Offsets ? ' ' : ':');
                Out->UnsetColor();
            }
        }

        if (Out->Offsets)
        {
            Out->SetColor(HcColorCode);
            Out->Printf("0x%08X: ", (UINT)(4 * (Cursor - Tokens)));
            Out->UnsetColor();
        }

        if (Depth != 0)
        {
            if (Opcode == HcSm2EndLoop || Opcode == HcSm2EndRep || Opcode == HcSm2Else || Opcode == HcSm2EndIf)
                Depth--;
            for (UINT Level = 0; Level < Depth; Level++)
                Out->Printf("  ");
        }

        if (Token & D3DSI_COISSUE)
        {
            Out->SetColor(HcColorCode);
            Out->Printf("  + ");
            Out->UnsetColor();
            if (Arithmetic != 0)
                Arithmetic--;
        }
        else
        {
            Out->Printf("    ");
        }

        HasDestination = HcSm2HasDestination(Opcode);
        if (Token & D3DSHADER_INSTRUCTION_PREDICATED)
        {
            UINT Predicate = HasDestination ? Cursor[2] : Cursor[1];

            if (Predicate & 0x80000000)
            {
                Out->SetColor(HcColorCode);
                Out->Printf("(");
                if ((Predicate & D3DSP_SRCMOD_MASK) == D3DSPSM_NOT)
                    Out->Printf("!");
                HcSm2PrintRegister(&State, Predicate, nullptr);
                HcSm2PrintSwizzle(Out, Predicate);
                Out->Printf(") ");
                Out->UnsetColor();
                Predicated = TRUE;
                Arithmetic++;
            }
        }
        Before = Predicated ? Arithmetic - 1 : Arithmetic;

        Info = HcSm2Describe(Opcode, Control, State.Version);
        Out->Printf("%s", Info.Name);
        Arithmetic += Info.Arithmetic;
        Texture += Info.Texture;
        if (Info.Opens)
            Depth++;

        /* Pixel shaders before 2.0 count every instruction as one slot */
        if ((State.Version & 0xFFFF0000) == HC_SM2_PS && (State.Version & 0xFFFF) < 0x200 && Arithmetic > Before)
            Arithmetic = Before + 1;

        Param = Cursor + 1;
        if (Opcode == HcSm2Dcl)
        {
            HcSm2PrintDeclaration(Out, State.Version, *Param);
            Param++;
        }

        if (Opcode == HcSm2IfC || Opcode == HcSm2BreakC || Opcode == HcSm2SetP)
            HcSm2PrintComparison(Out, Control);

        if (HasDestination && (*Param & 0x80000000))
        {
            UINT Destination = *Param;
            const UINT* Relative = nullptr;
            UINT Shift = (Destination >> 24) & 0xF;

            if ((Destination & D3DSHADER_ADDRMODE_RELATIVE) && (State.Version & 0xFFFF) >= 0x200)
                Relative = ++Param;

            switch (Shift)
            {
                case 1: Out->Printf("_x2"); break;
                case 2: Out->Printf("_x4"); break;
                case 3: Out->Printf("_x8"); break;
                case 0xD: Out->Printf("_d8"); break;
                case 0xE: Out->Printf("_d4"); break;
                case 0xF: Out->Printf("_d2"); break;
                default: break;
            }
            if (Destination & D3DSPDM_SATURATE)
                Out->Printf("_sat");
            if (Destination & D3DSPDM_PARTIALPRECISION)
                Out->Printf("_pp");
            if (Destination & D3DSPDM_MSAMPCENTROID)
                Out->Printf("_centroid");

            Out->Printf(" ");
            Out->SetColor(HcColorCode);
            HcSm2PrintRegister(&State, Destination, Relative);
            if ((Destination & D3DSP_WRITEMASK_ALL) != D3DSP_WRITEMASK_ALL)
            {
                Out->Printf(".");
                if (Destination & D3DSP_WRITEMASK_0)
                    Out->Printf("x");
                if (Destination & D3DSP_WRITEMASK_1)
                    Out->Printf("y");
                if (Destination & D3DSP_WRITEMASK_2)
                    Out->Printf("z");
                if (Destination & D3DSP_WRITEMASK_3)
                    Out->Printf("w");
            }
            HcSm2PrintMinPrecision(Out, Destination);
            Out->UnsetColor();
            Separator = TRUE;
            Param++;
        }

        if (Predicated)
            Param++;

        if (Opcode == HcSm2Def || Opcode == HcSm2DefI)
        {
            for (UINT Lane = 0; Lane < 4; Lane++, Param++)
            {
                Out->SetColor(HcColorCode);
                Out->Printf(", ");
                Out->UnsetColor();
                Out->SetColor(HcColorLiteral);
                if (Opcode == HcSm2DefI)
                {
                    Out->Printf("%d", (INT)*Param);
                }
                else if (Out->HexLiterals)
                {
                    Out->Printf("0x%08x", *Param);
                }
                else
                {
                    float Value;

                    memcpy(&Value, Param, sizeof(Value));
                    Out->Printf("%.9g", Value);
                }
                Out->UnsetColor();
            }
        }
        else if (Opcode == HcSm2DefB)
        {
            Out->SetColor(HcColorCode);
            Out->Printf(", ");
            Out->UnsetColor();
            Out->SetColor(HcColorLiteral);
            Out->Printf("%s", *Param ? "true" : "false");
            Out->UnsetColor();
            Param++;
        }

        while (*Param & 0x80000000)
        {
            UINT Source = *Param;
            const UINT* Relative = nullptr;
            UINT Modifier = Source & D3DSP_SRCMOD_MASK;

            Out->SetColor(HcColorCode);
            Out->Printf(Separator ? ", " : " ");
            if ((Source & D3DSHADER_ADDRMODE_RELATIVE) && (State.Version & 0xFFFF) >= 0x200)
                Relative = ++Param;

            HcSm2PrintSourceModifier(Out, Modifier, TRUE);
            HcSm2PrintRegister(&State, Source, Relative);
            HcSm2PrintSourceModifier(Out, Modifier, FALSE);
            HcSm2PrintSwizzle(Out, Source);
            HcSm2PrintMinPrecision(Out, Source);
            Param++;
            Separator = TRUE;
            Out->UnsetColor();
        }
        Cursor = Param;

        if (!Out->NoDebugInfo)
            HcSm2PrintVariables(&State);
        Out->Printf("\n");
    }

    Out->Printf("\n");
    Out->UnsetColor();
    Out->SetColor(HcColorComment);
    Out->Printf("// approximately %u instruction slot%s used", Texture + Arithmetic, Texture + Arithmetic != 1 ? "s" : "");
    if (Texture != 0)
        Out->Printf(" (%u texture, %u arithmetic)", Texture, Arithmetic);
    Out->Printf("\n");
    Out->UnsetColor();
    return S_OK;
}

VOID
HcPrintLegacyMapping(
    _Inout_ HcDisasmText* Out,
    _In_reads_bytes_(Available) const BYTE* Source,
    _In_ UINT Available)
{
    static const char* const Conversions[] = { " FLT", "BOOL", " INT", "UINT", "UNKN" };
    static const UINT EntrySizes[] = { 12, 8, 8, 4, 4 };
    std::vector<BYTE> Copy;
    const BYTE* Chunk;
    UINT64 Needed = 36;
    USHORT Constants;
    USHORT Integers;
    USHORT Booleans;
    USHORT Samplers;
    USHORT Runtime;

    /* Tables may point anywhere a 16 bit offset reaches; whatever lies past the container reads as zero */
    Copy.assign(Source, Source + std::min<UINT>(Available, 36));
    Copy.resize(36, 0);
    for (UINT Table = 0; Table < 5; Table++)
    {
        UINT64 End = HcReadUshort(Copy.data() + 18 + 4 * Table) + (UINT64)HcReadUshort(Copy.data() + 16 + 4 * Table) * EntrySizes[Table];

        Needed = std::max(Needed, End);
    }
    Copy.assign(Source, Source + std::min<UINT64>(Available, Needed));
    Copy.resize((SIZE_T)Needed, 0);
    Chunk = Copy.data();

    Constants = HcReadUshort(Chunk + 16);
    Integers = HcReadUshort(Chunk + 20);
    Booleans = HcReadUshort(Chunk + 24);
    Samplers = HcReadUshort(Chunk + 28);
    Runtime = HcReadUshort(Chunk + 32);

    if (Constants != 0 || Booleans != 0 || Integers != 0)
    {
        Out->Printf("//\n");
        Out->Printf("// Constant buffer to DX9 shader constant mappings:\n");
        Out->Printf("//\n");
    }

    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        USHORT Entries = Pass == 0 ? Booleans : Integers;
        const BYTE* Table = Chunk + HcReadUshort(Chunk + (Pass == 0 ? 26 : 22));

        if (Entries == 0)
            continue;

        Out->Printf("// Target Reg Buffer  Source Reg Component\n");
        Out->Printf("// ---------- ------- ---------- ---------\n");
        for (UINT Index = 0; Index < Entries; Index++)
        {
            const BYTE* Entry = Table + 8 * Index;

            Out->Printf(Pass == 0 ? "// b%-9d cb%-5d %10d %9d\n" : "// i%-9d cb%-5d %10d %9d\n", HcReadUshort(Entry + 6),
                        HcReadUshort(Entry), HcReadUshort(Entry + 2), HcReadUshort(Entry + 4));
        }
        Out->Printf("//\n");
    }

    if (Constants != 0)
    {
        const BYTE* Table = Chunk + HcReadUshort(Chunk + 18);

        Out->Printf("// Target Reg Buffer  Start Reg # of Regs        Data Conversion\n");
        Out->Printf("// ---------- ------- --------- --------- ----------------------\n");
        for (UINT Index = 0; Index < Constants; Index++)
        {
            const BYTE* Entry = Table + 12 * Index;
            USHORT Target = HcReadUshort(Entry + 6);
            UINT Kinds = HcReadUint(Entry + 8);

            if (Target < 0x1000)
                Out->Printf("// c%-9d cb%-5d %9d %9d  (", Target, HcReadUshort(Entry), HcReadUshort(Entry + 2), HcReadUshort(Entry + 4));
            else
                Out->Printf("// clip%-6d cb%-5d %9d %9d  (", Target - 0x1000, HcReadUshort(Entry), HcReadUshort(Entry + 2),
                            HcReadUshort(Entry + 4));

            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                UINT Kind = std::min<UINT>((Kinds >> (8 * Lane)) & 0xFF, 4);

                if (Lane != 0)
                    Out->Printf(",");
                Out->Printf("%s", Conversions[Kind]);
            }
            Out->Printf(")\n");
        }
        Out->Printf("//\n");
    }

    if (Runtime != 0)
    {
        const BYTE* Table = Chunk + HcReadUshort(Chunk + 34);

        Out->Printf("//\n");
        Out->Printf("// Runtime generated constant mappings:\n");
        Out->Printf("//\n");
        Out->Printf("// Target Reg                               Constant Description\n");
        Out->Printf("// ---------- --------------------------------------------------\n");
        for (UINT Index = 0; Index < Runtime; Index++)
        {
            USHORT Kind = HcReadUshort(Table + 4 * Index);
            const char* Description = Kind == 0 ? "Vertex Shader position offset" : (Kind == 1 ? "Instance ID" : "Unknown Value");

            Out->Printf("// c%-10d %49s\n", HcReadUshort(Table + 4 * Index + 2), Description);
        }
        Out->Printf("//\n");
    }

    if (Samplers != 0)
    {
        const BYTE* Table = Chunk + HcReadUshort(Chunk + 30);

        Out->Printf("//\n");
        Out->Printf("// Sampler/Resource to DX9 shader sampler mappings:\n");
        Out->Printf("//\n");
        Out->Printf("// Target Sampler Source Sampler  Source Resource\n");
        Out->Printf("// -------------- --------------- ----------------\n");
        for (UINT Index = 0; Index < Samplers; Index++)
        {
            const BYTE* Entry = Table + 4 * Index;

            Out->Printf("// s%-13d s%-14d t%-16d\n", Entry[2], Entry[1], Entry[0]);
        }
        Out->Printf("//\n");
    }
}
