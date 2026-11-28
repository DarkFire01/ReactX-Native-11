/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 4 and 5 listing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"
#include "disasmpdb.hpp"

/* Register types whose immediate indices print in brackets */
#define HC_BRACKETED_REGISTERS 0x663801CEu

#define HC_PROGRAM_LIBRARY 0xFFF0

/* Shader model 5.1 additions the shared tokenized format header predates */
#define HC_OPERAND_TYPE_OUTPUT_STENCIL_REF 41
#define HC_OPERAND_TYPE_INNER_COVERAGE 42
#define HC_UAV_RASTERIZER_ORDERED (1 << 17)
#define HC_GLOBAL_FLAG_ALL_RESOURCES_BOUND (1 << 19)

static const char* const HcRequiresNames[] =
{
    "Double-precision floating point",
    "Early depth-stencil",
    "UAVs at every shader stage",
    "64 UAV slots",
    "Minimum-precision data types",
    "Double-precision extensions for 11.1",
    "Shader extensions for 11.1",
    "Comparison filtering for feature level 9",
    "Tiled resources",
    "PS Output Stencil Ref",
    "PS Inner Coverage",
    "Typed UAV Load Additional Formats",
    "Raster Ordered UAVs",
    "SV_RenderTargetArrayIndex or SV_ViewportArrayIndex from any shader feeding rasterizer",
};

static const struct
{
    UINT Flag;
    const char* Name;
} HcGlobalFlagNames[] =
{
    { D3D10_SB_GLOBAL_FLAG_REFACTORING_ALLOWED, "refactoringAllowed" },
    { D3D11_SB_GLOBAL_FLAG_ENABLE_DOUBLE_PRECISION_FLOAT_OPS, "enableDoublePrecisionFloatOps" },
    { D3D11_SB_GLOBAL_FLAG_ENABLE_RAW_AND_STRUCTURED_BUFFERS, "enableRawAndStructuredBuffers" },
    { D3D11_SB_GLOBAL_FLAG_FORCE_EARLY_DEPTH_STENCIL, "forceEarlyDepthStencil" },
    { D3D11_1_SB_GLOBAL_FLAG_SKIP_OPTIMIZATION, "skipOptimization" },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_MINIMUM_PRECISION, "enableMinimumPrecision" },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_DOUBLE_EXTENSIONS, "enable11_1DoubleExtensions" },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_SHADER_EXTENSIONS, "enable11_1ShaderExtensions" },
    { HC_GLOBAL_FLAG_ALL_RESOURCES_BOUND, "allResourcesBound" },
};

const char*
HcRegisterName(
    _In_ const HcDisasmText* Out,
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP: return "r";
        case D3D10_SB_OPERAND_TYPE_INPUT: return "v";
        case D3D10_SB_OPERAND_TYPE_OUTPUT: return "o";
        case D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP: return "x";
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE32: return "l";
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE64: return "d";
        case D3D10_SB_OPERAND_TYPE_SAMPLER: return Out->RangeRegisters ? "S" : "s";
        case D3D10_SB_OPERAND_TYPE_RESOURCE: return Out->RangeRegisters ? "T" : "t";
        case D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER: return Out->RangeRegisters ? "CB" : "cb";
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE_CONSTANT_BUFFER: return "icb";
        case D3D10_SB_OPERAND_TYPE_LABEL: return "label";
        case D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID: return "vPrim";
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH: return "oDepth";
        case D3D10_SB_OPERAND_TYPE_NULL: return "null";
        case D3D10_SB_OPERAND_TYPE_RASTERIZER: return "rasterizer";
        case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK: return "oMask";
        case D3D11_SB_OPERAND_TYPE_STREAM: return "m";
        case D3D11_SB_OPERAND_TYPE_FUNCTION_BODY: return "fb";
        case D3D11_SB_OPERAND_TYPE_FUNCTION_TABLE: return "ft";
        case D3D11_SB_OPERAND_TYPE_INTERFACE: return "fp";
        case D3D11_SB_OPERAND_TYPE_FUNCTION_INPUT: return "iv";
        case D3D11_SB_OPERAND_TYPE_FUNCTION_OUTPUT: return "ov";
        case D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID: return "vOutputControlPointID";
        case D3D11_SB_OPERAND_TYPE_INPUT_FORK_INSTANCE_ID: return "vForkInstanceID";
        case D3D11_SB_OPERAND_TYPE_INPUT_JOIN_INSTANCE_ID: return "vJoinInstanceID";
        case D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT: return "vicp";
        case D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT: return "vocp";
        case D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT: return "vpc";
        case D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT: return "vDomain";
        case D3D11_SB_OPERAND_TYPE_THIS_POINTER: return "this";
        case D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW: return Out->RangeRegisters ? "U" : "u";
        case D3D11_SB_OPERAND_TYPE_THREAD_GROUP_SHARED_MEMORY: return "g";
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID: return "vThreadID";
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID: return "vThreadGroupID";
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP: return "vThreadIDInGroup";
        case D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK: return "vCoverage";
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED: return "vThreadIDInGroupFlattened";
        case D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID: return "vGSInstanceID";
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL: return "oDepthGE";
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL: return "oDepthLE";
        case D3D11_SB_OPERAND_TYPE_CYCLE_COUNTER: return "vCycleCounter";
        case HC_OPERAND_TYPE_OUTPUT_STENCIL_REF: return "oStencilRef";
        case HC_OPERAND_TYPE_INNER_COVERAGE: return "vInnerCoverage";
        default: return nullptr;
    }
}

static HRESULT
HcPrintRegister(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Type)
{
    const char* Name = HcRegisterName(Out, Type);

    if (Name == nullptr)
    {
        Out->Printf("<unknown register type %u>", Type);
        return E_FAIL;
    }

    Out->Printf("%s", Name);
    return S_OK;
}

static VOID
HcPrintComponent(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Component)
{
    static const char* const Letters[] = { "x", "y", "z", "w" };

    if (Component < 4)
        Out->Printf(Letters[Component]);
}

static VOID
HcPrintPrecisionName(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Precision)
{
    switch (Precision)
    {
        case D3D11_SB_OPERAND_MIN_PRECISION_FLOAT_16: Out->Printf("min16f"); break;
        case D3D11_SB_OPERAND_MIN_PRECISION_FLOAT_2_8: Out->Printf("min2_8f"); break;
        case D3D11_SB_OPERAND_MIN_PRECISION_SINT_16: Out->Printf("min16i"); break;
        case D3D11_SB_OPERAND_MIN_PRECISION_UINT_16: Out->Printf("min16u"); break;
        default: Out->Printf("def32"); break;
    }
}

/* Precision is shown when set, or when it differs from what the destination dictates */
static VOID
HcPrintMinPrecision(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Precision,
    _In_ UINT Expected)
{
    BOOL Mismatch = Expected != 0xFF && Precision != Expected;

    if (!Mismatch && Precision == 0)
        return;

    Out->SetColor(HcColorComment);
    Out->Printf(" {");
    HcPrintPrecisionName(Out, Precision);
    if (Mismatch)
    {
        Out->Printf(" as ");
        HcPrintPrecisionName(Out, Expected);
    }
    Out->Printf("}");
    Out->UnsetColor();
}

static VOID
HcPrintNonUniform(
    _Inout_ HcDisasmText* Out,
    _In_ BOOL NonUniform)
{
    if (!NonUniform)
        return;

    Out->SetColor(HcColorComment);
    Out->Printf(" { nonuniform }");
    Out->UnsetColor();
}

VOID
HcPrintLooseLiteral(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Bits)
{
    UINT Exponent = Bits & 0x7F800000;
    INT Signed = (INT)Bits;

    if (!Out->HexLiterals)
    {
        if (Bits == 0x80000000 || (Exponent != 0x7F800000 && Exponent != 0))
        {
            float Value;

            memcpy(&Value, &Bits, sizeof(Value));
            Out->Printf("%f", Value);
            return;
        }

        if (abs(Signed) <= 10000)
        {
            Out->Printf("%d", Signed);
            return;
        }
    }

    Out->Printf("0x%08x", Bits);
}

static BOOL
HcIntegerNeedsHex(
    _In_ const HcDisasmText* Out,
    _In_ UINT Bits)
{
    return Out->HexLiterals || Bits == 0x80000000 || abs((INT)Bits) > 10000;
}

static VOID
HcPrintImmediate(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_ BOOL FloatData,
    _In_ BOOL LooseData)
{
    BOOL Wide = Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64;
    BOOL Single = Operand->Components == D3D10_SB_OPERAND_1_COMPONENT;

    if (Wide)
    {
        FloatData = TRUE;
        LooseData = FALSE;
    }

    Out->SetColor(HcColorLiteral);
    if (LooseData)
    {
        Out->Printf("(");
        for (UINT Lane = 0; Lane < (Single ? 1u : 4u); Lane++)
        {
            if (Lane != 0)
                Out->Printf(",");
            HcPrintLooseLiteral(Out, Operand->Immediate[Lane]);
        }
        Out->Printf(")");
    }
    else if (FloatData && !Out->HexLiterals)
    {
        float Lanes[4];

        memcpy(Lanes, Operand->Immediate, sizeof(Lanes));
        if (Single)
        {
            Out->Printf("(%f)", Lanes[0]);
        }
        else if (Wide)
        {
            double Pair[2];

            memcpy(Pair, Operand->Immediate, sizeof(Pair));
            Out->Printf("(%fl, %fl)", Pair[0], Pair[1]);
        }
        else
        {
            Out->Printf("(%f, %f, %f, %f)", Lanes[0], Lanes[1], Lanes[2], Lanes[3]);
        }
    }
    else if (Single)
    {
        if (HcIntegerNeedsHex(Out, Operand->Immediate[0]))
            Out->Printf("(0x%08x)", Operand->Immediate[0]);
        else
            Out->Printf("(%d)", (INT)Operand->Immediate[0]);
    }
    else
    {
        Out->Printf("(");
        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (HcIntegerNeedsHex(Out, Operand->Immediate[Lane]))
                Out->Printf("0x%08x", Operand->Immediate[Lane]);
            else
                Out->Printf("%d", (INT)Operand->Immediate[Lane]);
            if (Lane != 3)
                Out->Printf(", ");
        }
        Out->Printf(")");
    }
    Out->UnsetColor();
}

static HRESULT
HcPrintRelativeIndex(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_ const HC_SM4_INDEX* Index,
    _In_ UINT TraceSlot,
    _In_ UINT RelativeSlot)
{
    HRESULT hr;

    Out->Printf("[");
    hr = HcPrintRegister(Out, Index->RelativeType);
    if (FAILED(hr))
        return hr;

    if (Index->RelativeIndexCount == 2)
    {
        if (Index->RelativeType == D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP)
            Out->Printf("%d[%d].", Index->RelativeIndex[0], Index->RelativeIndex[1]);
        else
            Out->Printf("_%d_%d.", Index->RelativeIndex[1], Index->RelativeIndex[0]);
    }
    else
    {
        Out->Printf("%d.", Index->RelativeIndex[0]);
    }

    HcPrintComponent(Out, Index->RelativeComponent);
    HcPrintMinPrecision(Out, Index->RelativeMinPrecision, 0xFF);
    if (TraceSlot != MAXUINT && Out->Trace != nullptr)
        HcPrintTraceValue(Out, Operand, TraceSlot, RelativeSlot, FALSE);
    Out->Printf(" + %d]", (INT)(UINT)Index->Value);
    return S_OK;
}

static HRESULT
HcPrintOperand(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_ BOOL FloatData,
    _In_ BOOL LooseData,
    _In_ UINT ExpectedPrecision,
    _In_ UINT TraceSlot,
    _In_ BOOL TraceDouble)
{
    BOOL Negate = Operand->Modifier == D3D10_SB_OPERAND_MODIFIER_NEG || Operand->Modifier == D3D10_SB_OPERAND_MODIFIER_ABSNEG;
    BOOL Absolute = Operand->Modifier == D3D10_SB_OPERAND_MODIFIER_ABS || Operand->Modifier == D3D10_SB_OPERAND_MODIFIER_ABSNEG;
    UINT RelativeSlot = 0;
    HRESULT hr;

    if (Negate)
        Out->Printf("-");
    if (Absolute)
        Out->Printf("|");

    hr = HcPrintRegister(Out, Operand->Type);
    if (FAILED(hr))
        return hr;

    if (Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        HcPrintImmediate(Out, Operand, FloatData, LooseData);
    }
    else
    {
        if (Operand->IndexCount == 1 && Operand->Index[0].RelativeType == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
        {
            Out->Printf(Operand->Type == D3D11_SB_OPERAND_TYPE_THIS_POINTER ? "[%d]" : "%d", (INT)(UINT)Operand->Index[0].Value);
        }
        else
        {
            for (UINT Dim = 0; Dim < Operand->IndexCount && Dim < 3; Dim++)
            {
                const HC_SM4_INDEX* Index = &Operand->Index[Dim];

                if (Index->Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32)
                {
                    BOOL Bracket = Operand->Type <= 30 && ((HC_BRACKETED_REGISTERS >> Operand->Type) & 1);
                    BOOL Leading = Dim == 0 &&
                                   (Operand->IndexCount == 1 ||
                                    (Operand->Type != D3D10_SB_OPERAND_TYPE_INPUT && Operand->Type != D3D10_SB_OPERAND_TYPE_OUTPUT &&
                                     Operand->Type != D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT &&
                                     Operand->Type != D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT));

                    Out->Printf((Bracket && !Leading) ? "[%d]" : "%d", (INT)(UINT)Index->Value);
                }
                else if (Index->Representation == D3D10_SB_OPERAND_INDEX_RELATIVE ||
                         Index->Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE)
                {
                    hr = HcPrintRelativeIndex(Out, Operand, Index, TraceSlot, RelativeSlot++);
                    if (FAILED(hr))
                        return hr;
                }
            }
        }

        if (Operand->Components > D3D10_SB_OPERAND_1_COMPONENT)
        {
            Out->Printf(".");
            switch (Operand->Selection)
            {
                case D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE:
                    for (UINT Lane = 0; Lane < 4; Lane++)
                    {
                        if (Operand->Mask & (1 << Lane))
                            HcPrintComponent(Out, Lane);
                    }
                    break;
                case D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE:
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        HcPrintComponent(Out, Operand->Swizzle[Lane]);
                    break;
                default:
                    HcPrintComponent(Out, Operand->Select);
                    break;
            }
        }
    }

    HcPrintMinPrecision(Out, Operand->MinPrecision, ExpectedPrecision);
    HcPrintNonUniform(Out, Operand->NonUniform);

    if (TraceSlot != MAXUINT && Out->Trace != nullptr && Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 &&
        Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        HcPrintTraceValue(Out, Operand, TraceSlot, MAXUINT, TraceDouble);
    }

    if (Absolute)
        Out->Printf("|");
    return S_OK;
}

static const char*
HcResourceDimensionName(
    _In_ UINT Dimension)
{
    switch (Dimension)
    {
        case D3D10_SB_RESOURCE_DIMENSION_BUFFER: return "buffer";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D: return "texture1d";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D: return "texture2d";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMS: return "texture2dms";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D: return "texture3d";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE: return "texturecube";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE1DARRAY: return "texture1darray";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DARRAY: return "texture2darray";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMSARRAY: return "texture2dmsarray";
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBEARRAY: return "texturecubearray";
        case D3D11_SB_RESOURCE_DIMENSION_RAW_BUFFER: return "raw_buffer";
        case D3D11_SB_RESOURCE_DIMENSION_STRUCTURED_BUFFER: return "structured_buffer";
        default: return "<unknown dimension>";
    }
}

static const char*
HcReturnTypeName(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D10_SB_RETURN_TYPE_UNORM: return "unorm";
        case D3D10_SB_RETURN_TYPE_SNORM: return "snorm";
        case D3D10_SB_RETURN_TYPE_SINT: return "sint";
        case D3D10_SB_RETURN_TYPE_UINT: return "uint";
        case D3D10_SB_RETURN_TYPE_FLOAT: return "float";
        case D3D10_SB_RETURN_TYPE_MIXED: return "mixed";
        case D3D11_SB_RETURN_TYPE_DOUBLE: return "double";
        case D3D11_SB_RETURN_TYPE_CONTINUED: return "<continued>";
        case D3D11_SB_RETURN_TYPE_UNUSED: return "<unused>";
        default: return "<unknown resource return type>";
    }
}

static VOID
HcPrintReturnTypes(
    _Inout_ HcDisasmText* Out,
    _In_reads_(4) const UINT* Types)
{
    Out->Printf("(");
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        Out->Printf("%s", HcReturnTypeName(Types[Lane]));
        if (Lane < 3)
            Out->Printf(",");
    }
    Out->Printf(")");
}

static VOID
HcPrintUavFlags(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Flags)
{
    static const struct
    {
        UINT Bit;
        const char* Suffix;
    } Suffixes[] =
    {
        { D3D11_SB_GLOBALLY_COHERENT_ACCESS, "_glc" },
        { D3D11_SB_UAV_HAS_ORDER_PRESERVING_COUNTER, "_opc" },
        { HC_UAV_RASTERIZER_ORDERED, "_rov" },
    };

    for (const auto& Entry : Suffixes)
    {
        if (Flags & Entry.Bit)
        {
            Out->SetColor(HcColorKeyword);
            Out->Printf("%s", Entry.Suffix);
            Out->UnsetColor();
        }
    }
}

static const char*
HcSystemValueName(
    _In_ UINT Name)
{
    static const char* const Names[] =
    {
        "undefined",
        "position",
        "clip_distance",
        "cull_distance",
        "rendertarget_array_index",
        "viewport_array_index",
        "vertex_id",
        "primitive_id",
        "instance_id",
        "is_front_face",
        "sampleIndex",
        "finalQuadUeq0EdgeTessFactor",
        "finalQuadVeq0EdgeTessFactor",
        "finalQuadUeq1EdgeTessFactor",
        "finalQuadVeq1EdgeTessFactor",
        "finalQuadUInsideTessFactor",
        "finalQuadVInsideTessFactor",
        "finalTriUeq0EdgeTessFactor",
        "finalTriVeq0EdgeTessFactor",
        "finalTriWeq0EdgeTessFactor",
        "finalTriInsideTessFactor",
        "finalLineDetailTessFactor",
        "finalLineDensityTessFactor",
    };

    return Name < ARRAYSIZE(Names) ? Names[Name] : nullptr;
}

static VOID
HcPrintInterpolation(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Mode)
{
    static const char* const Modes[] =
    {
        " undefined ",
        " constant ",
        " linear ",
        " linear centroid ",
        " linear noperspective ",
        " linear noperspective centroid ",
        " linear sample ",
        " linear noperspective sample ",
    };

    Out->Printf(Mode < ARRAYSIZE(Modes) ? Modes[Mode] : " ??? ");
}

static VOID
HcPrintInputPrimitive(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Primitive)
{
    switch (Primitive)
    {
        case D3D10_SB_PRIMITIVE_UNDEFINED: Out->Printf(" undefined "); break;
        case D3D10_SB_PRIMITIVE_POINT: Out->Printf(" point "); break;
        case D3D10_SB_PRIMITIVE_LINE: Out->Printf(" line "); break;
        case D3D10_SB_PRIMITIVE_TRIANGLE: Out->Printf(" triangle "); break;
        case D3D10_SB_PRIMITIVE_LINE_ADJ: Out->Printf(" lineadj "); break;
        case D3D10_SB_PRIMITIVE_TRIANGLE_ADJ: Out->Printf(" triangleadj "); break;
        default:
            if (Primitive >= D3D11_SB_PRIMITIVE_1_CONTROL_POINT_PATCH && Primitive <= D3D11_SB_PRIMITIVE_32_CONTROL_POINT_PATCH)
                Out->Printf(" patch%u ", Primitive - D3D11_SB_PRIMITIVE_1_CONTROL_POINT_PATCH + 1);
            else
                Out->Printf(" ??? ");
            break;
    }
}

static VOID
HcPrintOutputTopology(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Topology)
{
    switch (Topology)
    {
        case D3D10_SB_PRIMITIVE_TOPOLOGY_UNDEFINED: Out->Printf(" undefined "); break;
        case D3D10_SB_PRIMITIVE_TOPOLOGY_POINTLIST: Out->Printf(" pointlist "); break;
        case D3D10_SB_PRIMITIVE_TOPOLOGY_LINESTRIP: Out->Printf(" linestrip "); break;
        case D3D10_SB_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: Out->Printf(" trianglestrip "); break;
        default: Out->Printf(" ??? "); break;
    }
}

/* Shader model 5.1 resource range: register id and the bound range */
static VOID
HcPrintRangeDeclaration(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_z_ const char* Prefix)
{
    UINT Upper = (UINT)Operand->Index[2].Value;

    Out->Printf("%s%u[%u:", Prefix, (UINT)Operand->Index[0].Value, (UINT)Operand->Index[1].Value);
    if (Upper == MAXUINT)
        Out->Printf("*]");
    else
        Out->Printf("%u]", Upper);
}

static VOID
HcPrintCustomData(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_INSTRUCTION* Instruction);

/* Literal typing of the plain operand list, by opcode */
static VOID
HcClassifyLiterals(
    _In_ UINT Opcode,
    _Out_ BOOL* FloatData,
    _Out_ BOOL* LooseData)
{
    *FloatData = FALSE;
    *LooseData = FALSE;

    switch (Opcode)
    {
        case D3D10_SB_OPCODE_MOV:
        case D3D10_SB_OPCODE_MOVC:
        case D3D11_SB_OPCODE_SWAPC:
        case D3D11_SB_OPCODE_STORE_UAV_TYPED:
        case D3D11_SB_OPCODE_STORE_RAW:
        case D3D11_SB_OPCODE_STORE_STRUCTURED:
            *LooseData = TRUE;
            break;

        case D3D10_SB_OPCODE_ADD:
        case D3D10_SB_OPCODE_DERIV_RTX:
        case D3D10_SB_OPCODE_DERIV_RTY:
        case D3D10_SB_OPCODE_DIV:
        case D3D10_SB_OPCODE_DP2:
        case D3D10_SB_OPCODE_DP3:
        case D3D10_SB_OPCODE_DP4:
        case D3D10_SB_OPCODE_EQ:
        case D3D10_SB_OPCODE_EXP:
        case D3D10_SB_OPCODE_FRC:
        case D3D10_SB_OPCODE_FTOI:
        case D3D10_SB_OPCODE_FTOU:
        case D3D10_SB_OPCODE_GE:
        case D3D10_SB_OPCODE_LOG:
        case D3D10_SB_OPCODE_LT:
        case D3D10_SB_OPCODE_MAD:
        case D3D10_SB_OPCODE_MIN:
        case D3D10_SB_OPCODE_MAX:
        case D3D10_SB_OPCODE_MUL:
        case D3D10_SB_OPCODE_NE:
        case D3D10_SB_OPCODE_ROUND_NE:
        case D3D10_SB_OPCODE_ROUND_NI:
        case D3D10_SB_OPCODE_ROUND_PI:
        case D3D10_SB_OPCODE_ROUND_Z:
        case D3D10_SB_OPCODE_RSQ:
        case D3D10_SB_OPCODE_SAMPLE:
        case D3D10_SB_OPCODE_SAMPLE_C:
        case D3D10_SB_OPCODE_SAMPLE_C_LZ:
        case D3D10_SB_OPCODE_SAMPLE_L:
        case D3D10_SB_OPCODE_SAMPLE_D:
        case D3D10_SB_OPCODE_SAMPLE_B:
        case D3D10_SB_OPCODE_SQRT:
        case D3D10_SB_OPCODE_SINCOS:
        case D3D10_1_SB_OPCODE_GATHER4:
        case D3D11_SB_OPCODE_GATHER4_C:
        case D3D11_SB_OPCODE_F32TOF16:
        case D3D11_SB_OPCODE_DADD:
        case D3D11_SB_OPCODE_DMAX:
        case D3D11_SB_OPCODE_DMIN:
        case D3D11_SB_OPCODE_DMUL:
        case D3D11_SB_OPCODE_DEQ:
        case D3D11_SB_OPCODE_DGE:
        case D3D11_SB_OPCODE_DLT:
        case D3D11_SB_OPCODE_DNE:
        case D3D11_SB_OPCODE_DMOV:
        case D3D11_SB_OPCODE_DMOVC:
        case D3D11_SB_OPCODE_DTOF:
        case D3D11_SB_OPCODE_FTOD:
        case D3D11_1_SB_OPCODE_DDIV:
        case D3DWDDM1_3_SB_OPCODE_GATHER4_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_GATHER4_C_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_L_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_C_LZ_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_CLAMP_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_B_CLAMP_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_D_CLAMP_FEEDBACK:
        case D3DWDDM1_3_SB_OPCODE_SAMPLE_C_CLAMP_FEEDBACK:
            *FloatData = TRUE;
            break;

        default:
            break;
    }
}

/* Whether trace values of an operand are shown as doubles */
static BOOL
HcIsDoubleOperand(
    _In_ UINT Opcode,
    _In_ UINT Slot)
{
    switch (Opcode)
    {
        case D3D11_SB_OPCODE_DADD:
        case D3D11_SB_OPCODE_DMAX:
        case D3D11_SB_OPCODE_DMIN:
        case D3D11_SB_OPCODE_DMUL:
        case D3D11_SB_OPCODE_DMOV:
        case D3D11_SB_OPCODE_DMOVC:
        case D3D11_1_SB_OPCODE_DDIV:
            return TRUE;

        case D3D11_SB_OPCODE_FTOD:
            return Slot == 0;

        case D3D11_SB_OPCODE_DEQ:
        case D3D11_SB_OPCODE_DGE:
        case D3D11_SB_OPCODE_DLT:
        case D3D11_SB_OPCODE_DNE:
        case D3D11_SB_OPCODE_DTOF:
            return Slot != 0;

        default:
            return FALSE;
    }
}

/* Prints the operand list the way most instructions show it */
static HRESULT
HcPrintOperandList(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_INSTRUCTION* Instruction)
{
    const HC_SM4_OPCODE_INFO* Info = HcSm4GetOpcodeInfo(Instruction->Opcode);
    UINT DestPrecision = Instruction->OperandCount != 0 ? Instruction->Operand[0].MinPrecision : 0xFF;
    BOOL FloatData;
    BOOL LooseData;

    HcClassifyLiterals(Instruction->Opcode, &FloatData, &LooseData);
    for (UINT Slot = 0; Slot < Instruction->OperandCount; Slot++)
    {
        UINT Expected = ((Info->PrecisionMask >> Slot) & 1) ? DestPrecision : 0xFF;
        HRESULT hr = HcPrintOperand(Out, &Instruction->Operand[Slot], FloatData, LooseData, Expected, Slot,
                                    HcIsDoubleOperand(Instruction->Opcode, Slot));

        if (FAILED(hr))
            return hr;
        if (Slot + 1 != Instruction->OperandCount)
            Out->Printf(", ");
    }

    return S_OK;
}

/* Text printed between the opcode and its operands, and whether the plain operand list follows */
static HRESULT
HcPrintInstructionBody(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_DISASM_JOB* Job,
    _In_ const HC_SM4_INSTRUCTION* Instruction)
{
    const HC_SM4_OPERAND* First = &Instruction->Operand[0];
    BOOL Ranges = Job->Sm51;
    const char* Name;
    HRESULT hr;

    switch (Instruction->Opcode)
    {
        case D3D10_SB_OPCODE_BREAKC:
        case D3D10_SB_OPCODE_CALLC:
        case D3D10_SB_OPCODE_CONTINUEC:
        case D3D10_SB_OPCODE_DISCARD:
        case D3D10_SB_OPCODE_IF:
        case D3D10_SB_OPCODE_RETC:
            Out->SetColor(HcColorKeyword);
            Out->Printf(Instruction->NonZero ? "_nz " : "_z ");
            Out->UnsetColor();
            break;

        case D3D10_SB_OPCODE_CUSTOMDATA:
            HcPrintCustomData(Out, Instruction);
            return S_OK;

        case D3D10_SB_OPCODE_RESINFO:
            if (Instruction->Value == D3D10_SB_RESINFO_INSTRUCTION_RETURN_RCPFLOAT)
                Out->Printf("_rcpfloat ");
            else if (Instruction->Value == D3D10_SB_RESINFO_INSTRUCTION_RETURN_UINT)
                Out->Printf("_uint ");
            else
                Out->Printf(" ");
            break;

        case D3D10_1_SB_OPCODE_SAMPLE_INFO:
            Out->Printf(Instruction->Value == D3D10_SB_INSTRUCTION_RETURN_UINT ? "_uint " : " ");
            break;

        case D3D10_SB_OPCODE_DCL_RESOURCE:
            Out->SetColor(HcColorKeyword);
            Out->Printf("_%s", HcResourceDimensionName(Instruction->Dimension));
            Out->UnsetColor();
            if (Instruction->Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMS ||
                Instruction->Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMSARRAY)
            {
                Out->Printf("(%d)", Instruction->SampleCount);
            }
            Out->Printf(" ");
            HcPrintReturnTypes(Out, Instruction->ReturnType);
            Out->Printf(" ");
            if (Ranges)
            {
                HcPrintRangeDeclaration(Out, First, "T");
                return S_FALSE;
            }
            break;

        case D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER:
            Out->Printf(" ");
            if (Ranges)
            {
                Out->Printf("CB%d[%d:", (INT)(UINT)First->Index[0].Value, (INT)(UINT)First->Index[1].Value);
                if ((UINT)First->Index[2].Value == MAXUINT)
                    Out->Printf("*]");
                else
                    Out->Printf("%d]", (INT)(UINT)First->Index[2].Value);
            }
            else
            {
                Out->Printf("CB%d", (INT)(UINT)First->Index[0].Value);
            }
            Out->Printf("[%d]", Instruction->Count);
            Out->Printf(Instruction->Value == D3D10_SB_CONSTANT_BUFFER_DYNAMIC_INDEXED ? ", dynamicIndexed" : ", immediateIndexed");
            if (Ranges)
                Out->Printf(", space=%d", Instruction->Space);
            return S_FALSE;

        case D3D10_SB_OPCODE_DCL_SAMPLER:
            Out->Printf(" ");
            if (Ranges)
            {
                HcPrintRangeDeclaration(Out, First, "S");
                return S_FALSE;
            }
            break;

        case D3D10_SB_OPCODE_DCL_INDEX_RANGE:
            Out->Printf(" ");
            hr = HcPrintOperand(Out, First, TRUE, FALSE, 0xFF, MAXUINT, FALSE);
            if (FAILED(hr))
                return hr;
            Out->Printf(" %i", Instruction->Value);
            return S_FALSE;

        case D3D10_SB_OPCODE_DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY:
            HcPrintOutputTopology(Out, Instruction->Value);
            break;

        case D3D10_SB_OPCODE_DCL_GS_INPUT_PRIMITIVE:
            HcPrintInputPrimitive(Out, Instruction->Value);
            break;

        case D3D10_SB_OPCODE_DCL_MAX_OUTPUT_VERTEX_COUNT:
        case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:
            Out->Printf(" %u", Instruction->Value);
            break;

        case D3D10_SB_OPCODE_DCL_INPUT_SGV:
        case D3D10_SB_OPCODE_DCL_INPUT_SIV:
        case D3D10_SB_OPCODE_DCL_OUTPUT_SGV:
        case D3D10_SB_OPCODE_DCL_OUTPUT_SIV:
        case D3D10_SB_OPCODE_DCL_INPUT_PS:
        case D3D10_SB_OPCODE_DCL_INPUT_PS_SGV:
        case D3D10_SB_OPCODE_DCL_INPUT_PS_SIV:
            if (Instruction->Opcode == D3D10_SB_OPCODE_DCL_INPUT_PS ||
                Instruction->Opcode == D3D10_SB_OPCODE_DCL_INPUT_PS_SGV ||
                Instruction->Opcode == D3D10_SB_OPCODE_DCL_INPUT_PS_SIV)
            {
                HcPrintInterpolation(Out, Instruction->Interpolation);
            }
            else
            {
                Out->Printf(" ");
            }
            hr = HcPrintOperand(Out, First, TRUE, FALSE, 0xFF, MAXUINT, FALSE);
            if (FAILED(hr))
                return hr;
            if (Instruction->Opcode != D3D10_SB_OPCODE_DCL_INPUT_PS)
            {
                Out->Printf(", ");
                Name = HcSystemValueName(Instruction->Name);
                if (Name != nullptr)
                    Out->Printf("%s", Name);
            }
            return S_FALSE;

        case D3D10_SB_OPCODE_DCL_TEMPS:
        case D3D11_SB_OPCODE_DCL_INPUT_CONTROL_POINT_COUNT:
        case D3D11_SB_OPCODE_DCL_OUTPUT_CONTROL_POINT_COUNT:
        case D3D11_SB_OPCODE_DCL_HS_FORK_PHASE_INSTANCE_COUNT:
        case D3D11_SB_OPCODE_DCL_HS_JOIN_PHASE_INSTANCE_COUNT:
            Out->Printf(" %d", Instruction->Value);
            break;

        case D3D10_SB_OPCODE_DCL_INDEXABLE_TEMP:
            Out->Printf(" x%i[%i], %d", Instruction->Register, Instruction->Count, Instruction->Value);
            return S_FALSE;

        case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:
        {
            BOOL Any = FALSE;

            for (const auto& Entry : HcGlobalFlagNames)
            {
                if (Instruction->Flags & Entry.Flag)
                {
                    Out->Printf(Any ? " | " : " ");
                    Out->Printf("%s", Entry.Name);
                    Any = TRUE;
                }
            }
            if (!Any)
                Out->Printf("none");
            return S_FALSE;
        }

        case D3D11_SB_OPCODE_INTERFACE_CALL:
            Out->Printf(" ");
            hr = HcPrintOperand(Out, First, TRUE, FALSE, 0xFF, 0, FALSE);
            if (FAILED(hr))
                return hr;
            Out->Printf("[%u]", Instruction->Value);
            return S_FALSE;

        case D3D11_SB_OPCODE_DCL_FUNCTION_BODY:
            Out->Printf(" ");
            Out->Printf("fb%u", Instruction->Value);
            break;

        case D3D11_SB_OPCODE_DCL_FUNCTION_TABLE:
            Out->Printf(" ft%u = {", Instruction->Value);
            for (UINT Slot = 0; Slot < Instruction->Data.size(); Slot++)
                Out->Printf(Slot == 0 ? "fb%u" : ", fb%u", Instruction->Data[Slot]);
            Out->Printf("}");
            break;

        case D3D11_SB_OPCODE_DCL_INTERFACE:
            if (Instruction->Dynamic)
            {
                Out->SetColor(HcColorKeyword);
                Out->Printf("_dynamicindexed");
                Out->UnsetColor();
            }
            Out->Printf(" fp%u[%u][%u] = {", Instruction->Value, Instruction->ArrayLength, Instruction->Count);
            for (UINT Slot = 0; Slot < Instruction->Data.size(); Slot++)
                Out->Printf(Slot == 0 ? "ft%u" : ", ft%u", Instruction->Data[Slot]);
            Out->Printf("}");
            break;

        case D3D11_SB_OPCODE_DCL_TESS_DOMAIN:
            switch (Instruction->Value)
            {
                case D3D11_SB_TESSELLATOR_DOMAIN_ISOLINE: Out->Printf(" domain_isoline"); break;
                case D3D11_SB_TESSELLATOR_DOMAIN_TRI: Out->Printf(" domain_tri"); break;
                case D3D11_SB_TESSELLATOR_DOMAIN_QUAD: Out->Printf(" domain_quad"); break;
                default: Out->Printf(" ???"); break;
            }
            break;

        case D3D11_SB_OPCODE_DCL_TESS_PARTITIONING:
            switch (Instruction->Value)
            {
                case D3D11_SB_TESSELLATOR_PARTITIONING_INTEGER: Out->Printf(" partitioning_integer"); break;
                case D3D11_SB_TESSELLATOR_PARTITIONING_POW2: Out->Printf(" partitioning_pow2"); break;
                case D3D11_SB_TESSELLATOR_PARTITIONING_FRACTIONAL_ODD: Out->Printf(" partitioning_fractional_odd"); break;
                case D3D11_SB_TESSELLATOR_PARTITIONING_FRACTIONAL_EVEN: Out->Printf(" partitioning_fractional_even"); break;
                default: Out->Printf(" ???"); break;
            }
            break;

        case D3D11_SB_OPCODE_DCL_TESS_OUTPUT_PRIMITIVE:
            switch (Instruction->Value)
            {
                case D3D11_SB_TESSELLATOR_OUTPUT_POINT: Out->Printf(" output_point"); break;
                case D3D11_SB_TESSELLATOR_OUTPUT_LINE: Out->Printf(" output_line"); break;
                case D3D11_SB_TESSELLATOR_OUTPUT_TRIANGLE_CW: Out->Printf(" output_triangle_cw"); break;
                case D3D11_SB_TESSELLATOR_OUTPUT_TRIANGLE_CCW: Out->Printf(" output_triangle_ccw"); break;
                default: break;
            }
            break;

        case D3D11_SB_OPCODE_DCL_HS_MAX_TESSFACTOR:
        {
            float Factor;

            memcpy(&Factor, &Instruction->Value, sizeof(Factor));
            Out->Printf(" l(%f)", Factor);
            break;
        }

        case D3D11_SB_OPCODE_DCL_THREAD_GROUP:
            Out->Printf(" %u, %u, %u", Instruction->ThreadGroup[0], Instruction->ThreadGroup[1], Instruction->ThreadGroup[2]);
            break;

        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
            if (Instruction->Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED)
            {
                Out->SetColor(HcColorKeyword);
                Out->Printf("_%s", HcResourceDimensionName(Instruction->Dimension));
                Out->UnsetColor();
            }
            HcPrintUavFlags(Out, Instruction->Flags);
            Out->Printf(" ");
            if (Instruction->Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED)
            {
                HcPrintReturnTypes(Out, Instruction->ReturnType);
                Out->Printf(" ");
            }
            if (Ranges)
            {
                HcPrintRangeDeclaration(Out, First, "U");
            }
            else
            {
                hr = HcPrintOperand(Out, First, FALSE, FALSE, 0xFF, MAXUINT, FALSE);
                if (FAILED(hr))
                    return hr;
            }
            if (Instruction->Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED)
                Out->Printf(", %u", Instruction->Stride);
            return S_FALSE;

        case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_RAW:
        case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED:
            Out->Printf(" ");
            hr = HcPrintOperand(Out, First, FALSE, FALSE, 0xFF, MAXUINT, FALSE);
            if (FAILED(hr))
                return hr;
            if (Instruction->Opcode == D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_RAW)
                Out->Printf(", %u", Instruction->Value);
            else
                Out->Printf(", %u, %u", Instruction->Stride, Instruction->Count);
            return S_FALSE;

        case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
        case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
            Out->Printf(" ");
            if (Ranges)
            {
                HcPrintRangeDeclaration(Out, First, "T");
            }
            else
            {
                hr = HcPrintOperand(Out, First, FALSE, FALSE, 0xFF, MAXUINT, FALSE);
                if (FAILED(hr))
                    return hr;
            }
            if (Instruction->Opcode == D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED)
                Out->Printf(", %u", Instruction->Stride);
            return S_FALSE;

        case D3D11_SB_OPCODE_SYNC:
            Out->SetColor(HcColorKeyword);
            if (Instruction->SyncGlobalUav)
                Out->Printf("_uglobal");
            else if (Instruction->SyncGroupUav)
                Out->Printf("_ugroup");
            if (Instruction->SyncGroupMemory)
                Out->Printf("_g");
            if (Instruction->SyncThreads)
                Out->Printf("_t");
            Out->UnsetColor();
            break;

        default:
            Out->Printf(" ");
            break;
    }

    return S_OK;
}

static VOID
HcPrintCustomData(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_INSTRUCTION* Instruction)
{
    switch (Instruction->CustomClass)
    {
        case D3D10_SB_CUSTOMDATA_COMMENT:
            if (Instruction->Data.empty())
                return;
            Out->SetColor(HcColorComment);
            Out->Printf("// COMMENT: %s", reinterpret_cast<const char*>(Instruction->Data.data()));
            Out->UnsetColor();
            return;

        case D3D10_SB_CUSTOMDATA_DCL_IMMEDIATE_CONSTANT_BUFFER:
        {
            UINT Rows = (UINT)Instruction->Data.size() / 4;

            Out->SetColor(HcColorKeyword);
            Out->Printf("dcl_immediateConstantBuffer");
            Out->UnsetColor();
            Out->Printf(" { ");
            for (UINT Row = 0; Row < Rows; Row++)
            {
                Out->Printf("{ ");
                for (UINT Lane = 0; Lane < 4; Lane++)
                {
                    HcPrintLooseLiteral(Out, Instruction->Data[4 * Row + Lane]);
                    if (Lane != 3)
                        Out->Printf(", ");
                }
                Out->Printf("}");
                if (Row + 1 < Rows)
                    Out->Printf(",\n                              ");
            }
            Out->Printf(" }");
            return;
        }

        case 4:
        {
            const HC_SM4_MESSAGE* Message = &Instruction->Message;
            BOOL Formatted;

            if (!Instruction->HasMessage)
                break;

            Formatted = Message->Format == 1;
            Out->SetColor(HcColorKeyword);
            if (Formatted && Message->Type == 0x200102)
                Out->Printf("printf ");
            else if (Formatted && Message->Type == 0x200103)
                Out->Printf("errorf ");
            else
                Out->Printf("<unknown> ");
            Out->UnsetColor();

            Out->SetColor(HcColorLiteral);
            Out->Printf("\"%s\"", Message->Text);
            Out->UnsetColor();

            for (UINT Arg = 0; Arg < Message->ArgumentCount; Arg++)
            {
                Out->Printf(", ");
                HcPrintOperand(Out, &Message->Arguments[Arg], FALSE, TRUE, 0xFF, Arg, FALSE);
            }
            return;
        }

        default:
            break;
    }

    Out->Printf("undecipherable custom data");
}

HC_DISASM_JOB::~HC_DISASM_JOB(VOID)
{
    delete Pdb;
}

/* Prints #line markers as the source position of the code changes */
static VOID
HcPrintLocation(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_ const HC_SM4_INSTRUCTION* Instruction)
{
    HC_PDB_LINE Line;
    BOOL FunctionBody;

    if (Job->Pdb == nullptr)
        return;

    if (Job->Pdb->FindLine(Job->StartPosition, Job->FinishPosition - Job->StartPosition, &Line) != S_OK)
    {
        HcErrorComment(Out, "// <internal error> unable to find instruction in PDB\n");
        return;
    }

    /* Function bodies of class methods always restate the file */
    FunctionBody = Instruction->Opcode == D3D10_SB_OPCODE_LABEL && Instruction->Operand[0].Type == D3D11_SB_OPERAND_TYPE_FUNCTION_BODY;
    if (!FunctionBody && Line.File == Job->LastFile)
    {
        if (Line.Line != Job->LastLine)
        {
            Out->Printf("\n");
            Out->SetColor(HcColorKeyword);
            Out->Printf("#line ");
            Out->UnsetColor();
            Out->SetColor(HcColorLiteral);
            Out->Printf("%u\n", Line.Line);
            Out->UnsetColor();
            Job->BlockLine = Line.Line;
            Job->LastLine = Line.Line;
        }
        return;
    }

    if (Line.File != MAXUINT)
    {
        Out->Printf("\n");
        Out->SetColor(HcColorKeyword);
        Out->Printf("#line ");
        Out->UnsetColor();
        Out->SetColor(HcColorLiteral);
        Out->Printf("%u \"%s\"\n", Line.Line, Line.FileName);
        Out->UnsetColor();
        Job->BlockLine = Line.Line;
    }
    Job->LastFile = Line.File;
    Job->LastLine = Line.Line;
}

static HRESULT
HcPrintRegisterLocation(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Type,
    _In_ UINT Count,
    _In_reads_(3) const UINT* Index)
{
    const char* Name;
    UINT Register = Count != 0 ? Index[0] >> 4 : 0;
    char Component = Count != 0 ? "xyzw"[(Index[0] >> 2) & 3] : 'x';

    Out->SetColor(HcColorCode);
    Name = HcRegisterName(Out, Type);
    switch (Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP:
        case D3D10_SB_OPERAND_TYPE_INPUT:
        case D3D10_SB_OPERAND_TYPE_OUTPUT:
        case D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT:
        case D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT:
            if (Count == 2)
                Out->Printf("%s[%u][%u].%c", Name, Index[1], Register, Component);
            else if (Count == 1)
                Out->Printf("%s%u.%c", Name, Register, Component);
            else
                return E_FAIL;
            break;

        case D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP:
        case D3D10_SB_OPERAND_TYPE_SAMPLER:
        case D3D10_SB_OPERAND_TYPE_RESOURCE:
        case D3D11_SB_OPERAND_TYPE_STREAM:
        case D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW:
            if (Count != 1)
                return E_FAIL;
            Out->Printf("%s%u", Name, Index[0]);
            break;

        case D3D11_SB_OPERAND_TYPE_THIS_POINTER:
            if (Count != 1)
                return E_FAIL;
            Out->Printf("%s[%u].%c", Name, Register, Component);
            break;

        case D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
        case D3D10_SB_OPERAND_TYPE_RASTERIZER:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_FORK_INSTANCE_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_JOIN_INSTANCE_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP:
        case D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED:
        case D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL:
        case D3D11_SB_OPERAND_TYPE_CYCLE_COUNTER:
        case HC_OPERAND_TYPE_OUTPUT_STENCIL_REF:
        case HC_OPERAND_TYPE_INNER_COVERAGE:
            Out->Printf("%s", Name);
            if (Count == 1)
                Out->Printf(".%c", Component);
            break;

        default:
            Out->UnsetColor();
            HcErrorComment(Out, "// <internal error> unexpected register type in PDB\n");
            return E_FAIL;
    }

    Out->UnsetColor();
    return S_OK;
}

/* Location of one live range, "r0.x <- name.member.x"; Last tracks the register for line breaks */
static HRESULT
HcPrintVariableLocation(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_ const HC_PDB_PIECE* Piece,
    _Inout_opt_ UINT* Last)
{
    HRESULT hr;

    if (Piece->IndexCount > 2)
    {
        HcErrorComment(Out, "// <internal error> could not get register index count from PDB\n");
        return E_FAIL;
    }

    if (Last != nullptr &&
        (Last[0] != Piece->RegisterType || (Piece->IndexCount != 0 && ((Last[1] ^ Piece->Index[0]) & ~0xFu) != 0) ||
         (Piece->IndexCount > 1 && Last[2] != Piece->Index[1])))
    {
        Out->Printf("\n//   ");
        Last[0] = Piece->RegisterType;
        Last[1] = Piece->Index[0];
        Last[2] = Piece->Index[1];
        Last[3] = Piece->Index[2];
    }

    hr = HcPrintRegisterLocation(Out, Piece->RegisterType, Piece->IndexCount, Piece->Index);
    if (FAILED(hr))
        return hr;

    if (Piece->Name == nullptr)
    {
        HcErrorComment(Out, "<internal error> unable to get variable name from PDB\n");
        return E_FAIL;
    }

    Out->Printf(" <- ");
    Out->Printf("%s", Piece->Name);
    if (!Piece->Spilled)
        return S_OK;

    return Job->Pdb->PrintTypeOffset(Out, Piece->Type, Piece->OffsetInParent);
}

/* Lists the variables whose live range starts at the address, with Instruction or before the first one */
static VOID
HcPrintOutputs(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_opt_ const HC_SM4_INSTRUCTION* Instruction)
{
    std::vector<UINT> Frames;
    UINT Last[4] = { MAXUINT, MAXUINT, MAXUINT, MAXUINT };
    UINT Address = Instruction != nullptr ? Job->FinishPosition : Job->StartPosition;
    BOOL First = TRUE;

    if (Job->Pdb == nullptr)
        return;

    if (!Job->Pdb->GetFrames(Job->StartPosition, &Frames))
    {
        HcErrorComment(Out, "// <internal error> could not find inner most frame in PDB\n");
        return;
    }

    /* Scopes contribute their variables the first time code inside them is listed */
    for (UINT Frame : Frames)
    {
        if (std::find(Job->VisitedFrames.begin(), Job->VisitedFrames.end(), Frame) != Job->VisitedFrames.end())
            continue;

        Job->VisitedFrames.push_back(Frame);
        for (const HC_PDB_PIECE& Piece : Job->Pdb->GetScope(Frame).Pieces)
        {
            std::vector<const HC_PDB_PIECE*>& Slot = Job->Contributions[Piece.Start];
            BOOL Known = FALSE;

            for (const HC_PDB_PIECE* Other : Slot)
                Known |= Other->Id == Piece.Id;
            if (!Known)
                Slot.push_back(&Piece);
        }
    }

    auto Entry = Job->Contributions.find(Address);
    if (Entry == Job->Contributions.end())
        return;

    for (const HC_PDB_PIECE* Piece : Entry->second)
    {
        HRESULT hr;

        if (First)
        {
            Out->SetColor(HcColorComment);
            if (Instruction == nullptr)
            {
                Out->Printf("//\n");
                Out->Printf("// Initial variable locations:");
            }
            else
            {
                Out->Printf("  // ");
                switch (Instruction->Opcode)
                {
                    case D3D10_SB_OPCODE_CALL:
                    case D3D11_SB_OPCODE_INTERFACE_CALL:
                        Out->Printf("Post-call locations: ");
                        break;
                    case D3D10_SB_OPCODE_CASE:
                    case D3D10_SB_OPCODE_ELSE:
                        Out->Printf("Prior locations: ");
                        break;
                    default:
                        break;
                }
            }
            First = FALSE;
        }
        else
        {
            Out->Printf("; ");
        }

        hr = HcPrintVariableLocation(Out, Job, Piece, Instruction == nullptr ? Last : nullptr);
        if (FAILED(hr))
            break;
    }

    if (First)
        return;
    if (Instruction == nullptr)
        Out->Printf("\n//");
    Out->UnsetColor();
}

HRESULT
HcPrintInstruction(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_ const HC_SM4_INSTRUCTION* Instruction,
    _In_ UINT Number)
{
    const HC_SM4_OPCODE_INFO* Info = HcSm4GetOpcodeInfo(Instruction->Opcode);
    BOOL Phase;
    BOOL Executable;
    HRESULT hr;

    switch (Instruction->Opcode)
    {
        case D3D10_SB_OPCODE_ELSE:
        case D3D10_SB_OPCODE_ENDIF:
        case D3D10_SB_OPCODE_ENDLOOP:
        case D3D10_SB_OPCODE_ENDSWITCH:
            if (Job->Indent != 0)
                Job->Indent--;
            break;
        default:
            break;
    }

    Executable = HcSm4IsExecutable(Instruction, &Phase);
    if (Executable)
    {
        if (Job->HasPdbChunk && !Out->NoDebugInfo && !Phase)
            HcPrintLocation(Out, Job, Instruction);
        if (Out->Html)
            Out->Printf("<!-- id=%d -->", Number);
    }

    if (Out->Cycles)
    {
        if (Executable && Out->Trace != nullptr)
        {
            Out->SetColor(HcColorCode);
            Out->Printf("[%8I64u] ", Out->Trace->Cycle);
            Out->UnsetColor();
        }
        else
        {
            Out->Printf("           ");
        }
    }

    if (Out->Numbering)
    {
        if (Executable)
        {
            Out->SetColor(HcColorCode);
            Out->Printf("%4u%c ", Number, Out->Offsets ? ' ' : ':');
            Out->UnsetColor();
        }
        else
        {
            Out->Printf("      ");
        }
    }

    if (Out->Offsets)
    {
        Out->SetColor(HcColorCode);
        Out->Printf("0x%08X: ", Job->StartPosition);
        Out->UnsetColor();
    }

    for (UINT Level = 0; Level < Job->Indent; Level++)
        Out->Printf("  ");

    Out->SetColor(HcColorKeyword);
    Out->Printf("%s", Info->Name);

    if (Instruction->Opcode != D3D11_SB_OPCODE_DCL_FUNCTION_TABLE && Instruction->Opcode != D3D11_SB_OPCODE_DCL_INTERFACE)
    {
        for (UINT Slot = 0; Slot < Instruction->ExtendedCount; Slot++)
        {
            if (Instruction->Extended[Slot] == D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS)
            {
                Out->Printf("_aoffimmi");
                break;
            }
        }
        for (UINT Slot = 0; Slot < Instruction->ExtendedCount; Slot++)
        {
            if (Instruction->Extended[Slot] == D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM ||
                Instruction->Extended[Slot] == D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE)
            {
                Out->Printf("_indexable");
                break;
            }
        }
    }

    if (Executable)
    {
        if (Instruction->Saturate)
            Out->Printf("_sat");
        if (Instruction->PreciseMask != 0)
        {
            Out->UnsetColor();
            Out->Printf(" [");
            Out->SetColor(HcColorKeyword);
            Out->Printf("precise");
            Out->UnsetColor();
            if (Instruction->PreciseMask != 0xF)
            {
                Out->Printf("(");
                Out->SetColor(HcColorLiteral);
                for (UINT Lane = 0; Lane < 4; Lane++)
                {
                    if (Instruction->PreciseMask & (1 << Lane))
                        HcPrintComponent(Out, Lane);
                }
                Out->UnsetColor();
                Out->Printf(")");
            }
            Out->Printf("]");
            Out->SetColor(HcColorKeyword);
        }
    }
    Out->UnsetColor();

    if (Instruction->Opcode != D3D11_SB_OPCODE_DCL_FUNCTION_TABLE && Instruction->Opcode != D3D11_SB_OPCODE_DCL_INTERFACE)
    {
        for (UINT Slot = 0; Slot < Instruction->ExtendedCount; Slot++)
        {
            if (Instruction->Extended[Slot] == D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS)
                Out->Printf("(%i,%i,%i)", Instruction->TexelOffset[0], Instruction->TexelOffset[1], Instruction->TexelOffset[2]);
        }
        for (UINT Slot = 0; Slot < Instruction->ExtendedCount; Slot++)
        {
            if (Instruction->Extended[Slot] == D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM)
            {
                Out->Printf("(");
                Out->Printf("%s", HcResourceDimensionName(Instruction->ResourceDimension));
                if (Instruction->ResourceStride != 0)
                    Out->Printf(", stride=%u", Instruction->ResourceStride);
                Out->Printf(")");
            }
        }
        for (UINT Slot = 0; Slot < Instruction->ExtendedCount; Slot++)
        {
            if (Instruction->Extended[Slot] == D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE)
                HcPrintReturnTypes(Out, Instruction->ResourceReturn);
        }
    }

    hr = HcPrintInstructionBody(Out, Job, Instruction);
    if (FAILED(hr))
        return hr;

    if (hr == S_OK)
    {
        hr = HcPrintOperandList(Out, Instruction);
        if (FAILED(hr))
            return hr;
    }

    switch (Instruction->Opcode)
    {
        case D3D10_SB_OPCODE_ELSE:
        case D3D10_SB_OPCODE_IF:
        case D3D10_SB_OPCODE_LOOP:
        case D3D10_SB_OPCODE_SWITCH:
            Job->Indent++;
            break;
        case D3D10_SB_OPCODE_DCL_SAMPLER:
            if (Instruction->Value == D3D10_SB_SAMPLER_MODE_DEFAULT)
                Out->Printf(", mode_default");
            else if (Instruction->Value == D3D10_SB_SAMPLER_MODE_COMPARISON)
                Out->Printf(", mode_comparison");
            else if (Instruction->Value == D3D10_SB_SAMPLER_MODE_MONO)
                Out->Printf(", mode_mono");
            break;
        default:
            break;
    }

    if (Job->Sm51)
    {
        switch (Instruction->Opcode)
        {
            case D3D10_SB_OPCODE_DCL_RESOURCE:
            case D3D10_SB_OPCODE_DCL_SAMPLER:
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
            case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
            case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
                Out->Printf(", space=%u", Instruction->Space);
                break;
            default:
                break;
        }
    }

    if (Job->HasPdbChunk && Executable && !Phase && !Out->NoDebugInfo)
        HcPrintOutputs(Out, Job, Instruction);

    Out->Printf("\n");
    return S_OK;
}

static HRESULT
HcPrintProgramName(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Version)
{
    UINT Major = (Version >> 4) & 0xF;
    UINT Minor = Version & 0xF;
    const char* Prefix;

    switch (Version >> 16)
    {
        case D3D10_SB_PIXEL_SHADER: Prefix = "ps"; break;
        case D3D10_SB_VERTEX_SHADER: Prefix = "vs"; break;
        case D3D10_SB_GEOMETRY_SHADER: Prefix = "gs"; break;
        case D3D11_SB_HULL_SHADER: Prefix = "hs"; break;
        case D3D11_SB_DOMAIN_SHADER: Prefix = "ds"; break;
        case D3D11_SB_COMPUTE_SHADER: Prefix = "cs"; break;
        case HC_PROGRAM_LIBRARY: Prefix = "lib"; break;
        default: return E_FAIL;
    }

    Out->Printf("%s_%d_%d\n", Prefix, Major, Minor);
    return S_OK;
}

static HRESULT
HcPrintCode(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job)
{
    HcSm4Reader Reader;
    HC_SM4_INSTRUCTION Instruction;
    UINT Printed = 0;
    UINT Executed = 0;
    BOOL InitialListed = FALSE;
    HRESULT hr;

    hr = Reader.Open(Job->Code, Job->CodeSize);
    if (FAILED(hr))
        return hr;

    if (Job->StartOffset < 8 && Job->InstructionLimit != 0)
    {
        if (Out->Numbering)
            Out->Printf("      ");
        if (Out->Offsets)
        {
            Out->SetColor(HcColorCode);
            Out->Printf("0x%08X: ", 0);
            Out->UnsetColor();
        }

        hr = HcPrintProgramName(Out, Reader.GetVersion());
        if (FAILED(hr))
            return hr;
        Printed = 1;
    }

    Job->Indent = 0;
    Job->LastFile = MAXUINT;
    Job->LastLine = MAXUINT;
    Job->BlockLine = MAXUINT;
    while (!Reader.AtEnd() && Printed < Job->InstructionLimit)
    {
        BOOL Counts;
        BOOL Phase;

        Job->StartPosition = Reader.GetOffset();
        hr = Reader.Next(&Instruction);
        if (FAILED(hr))
            return hr;
        Job->FinishPosition = Reader.GetOffset();

        Counts = HcSm4IsExecutable(&Instruction, &Phase);
        if (Job->StartPosition >= Job->StartOffset)
        {
            if (Job->HasPdbChunk && Counts && !InitialListed && !Phase && !Out->NoDebugInfo)
            {
                HcPrintOutputs(Out, Job, nullptr);
                InitialListed = TRUE;
            }

            hr = HcPrintInstruction(Out, Job, &Instruction, Executed);
            if (FAILED(hr))
                return hr;
            Printed++;
        }
        Executed += Counts;
    }

    return S_OK;
}

static const char*
HcVariableTypeName(
    _In_ UINT Type,
    _In_ BOOL Legacy)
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
        case D3D_SVT_SAMPLER: return Legacy ? "sampler" : "SamplerState";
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
HcPrintTypeIndent(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Depth)
{
    Out->Printf("//   ");
    for (UINT Level = 0; Level < Depth; Level++)
        Out->Printf("    ");
}

static HRESULT
HcPrintVariableType(
    _Inout_ HcDisasmText* Out,
    _In_opt_z_ const char* Name,
    _In_ const HC_RDEF_TYPE* Type,
    _In_ UINT Depth,
    _In_ UINT Index,
    _Inout_ BOOL* AfterStruct,
    _In_ UINT Offset)
{
    const char* TypeName;

    HcPrintTypeIndent(Out, Depth);
    if (Name == nullptr)
        return E_FAIL;

    TypeName = HcVariableTypeName(Type->Type, FALSE);
    if (*AfterStruct || (Index != 0 && Type->Class == D3D_SVC_STRUCT))
    {
        Out->Printf("\n");
        HcPrintTypeIndent(Out, Depth);
    }
    *AfterStruct = Type->Class == D3D_SVC_STRUCT;

    switch (Type->Class)
    {
        case D3D_SVC_SCALAR:
        case D3D_SVC_OBJECT:
            Out->Printf("%s", TypeName);
            break;
        case D3D_SVC_VECTOR:
            Out->Printf("%s%u", TypeName, Type->Columns);
            break;
        case D3D_SVC_MATRIX_ROWS:
            Out->Printf("row_major %s%ux%u", TypeName, Type->Rows, Type->Columns);
            break;
        case D3D_SVC_MATRIX_COLUMNS:
            Out->Printf("%s%ux%u", TypeName, Type->Rows, Type->Columns);
            break;
        case D3D_SVC_STRUCT:
            if (Type->Name != nullptr)
                Out->Printf("struct %s\n", Type->Name);
            else
                Out->Printf("struct\n");
            HcPrintTypeIndent(Out, Depth);
            Out->Printf("{\n");
            for (UINT Member = 0; Member < Type->MemberCount; Member++)
            {
                const HC_RDEF_TYPE* Field = &Type->Members[Member];
                HRESULT hr;

                hr = HcPrintVariableType(Out, Type->MemberNames[Member], Field, Depth + 1, Member, AfterStruct, Offset + Field->Offset);
                if (FAILED(hr))
                    return hr;
                Out->Align(40);
                Out->Printf("// Offset: %4u\n", Offset + Field->Offset);
            }
            Out->Printf("//\n");
            HcPrintTypeIndent(Out, Depth);
            Out->Printf("}");
            break;
        case D3D_SVC_INTERFACE_POINTER:
            if (Type->Name != nullptr)
                Out->Printf("%s %s", TypeName, Type->Name);
            else
                Out->Printf("%s", TypeName);
            break;
        default:
            break;
    }

    Out->Printf(" %s", Name);
    if (Type->Elements > 1)
        Out->Printf("[%u]", Type->Elements);
    Out->Printf(";");
    return S_OK;
}

static HRESULT
HcPrintBuffers(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SHADER_SUMMARY* Summary)
{
    Out->Printf("//\n");
    Out->Printf("// Buffer Definitions: \n");
    Out->Printf("//\n");

    for (const HC_RDEF_BUFFER& Buffer : Summary->Buffers)
    {
        const char* Kind;
        BOOL AfterStruct = FALSE;

        if (Buffer.VariableCount == 0)
            continue;

        switch (Buffer.Type)
        {
            case D3D_CT_CBUFFER: Kind = "cbuffer"; break;
            case D3D_CT_TBUFFER: Kind = "tbuffer"; break;
            case D3D_CT_INTERFACE_POINTERS: Kind = "interfaces"; break;
            case D3D_CT_RESOURCE_BIND_INFO: Kind = "Resource bind info for"; break;
            default: Kind = "<unknown buffer type>"; break;
        }

        Out->Printf("// %s %s\n", Kind, Buffer.Name);
        Out->Printf("// {\n");
        Out->Printf("//\n");

        for (UINT Index = 0; Index < Buffer.VariableCount; Index++)
        {
            const HC_RDEF_VARIABLE* Variable = &Buffer.Variables[Index];
            BOOL Used = (Variable->Flags & D3D_SVF_USED) != 0;
            HRESULT hr;

            hr = HcPrintVariableType(Out, Variable->Name, &Variable->Type, 0, Index, &AfterStruct, Variable->StartOffset);
            if (FAILED(hr))
                return hr;

            Out->Align(40);
            if (Buffer.Type == D3D_CT_INTERFACE_POINTERS && !Used)
            {
                Out->Printf("// Offset:  N/A Size:   N/A [unused]\n");
            }
            else
            {
                Out->Printf("// Offset: %4u Size: %5u%s\n", Variable->StartOffset, Variable->Size, Used ? "" : " [unused]");
                if (Variable->DefaultValue != nullptr)
                {
                    for (UINT Word = 0; 4ull * Word < Variable->Size; Word += 4)
                    {
                        Out->Printf("// ");
                        if (Word != 0)
                        {
                            Out->Align(10);
                        }
                        else
                        {
                            Out->Align(8);
                            Out->Printf("= ");
                        }
                        Out->SetColor(HcColorLiteral);
                        for (UINT Lane = 0; Lane < 4; Lane++)
                        {
                            UINT64 Byte = 4ull * (Word + Lane);

                            if (Byte >= Variable->Size)
                                break;
                            Out->Printf("0x%08x ", HcReadUint(Variable->DefaultValue + Byte));
                        }
                        Out->UnsetColor();
                        Out->Printf("\n");
                    }
                }
            }

            if (Variable->TextureSize == 0 && Variable->SamplerSize == 0)
                continue;

            Out->Align(40);
            Out->Printf("// ");
            if (Variable->TextureSize > 1)
                Out->Printf("Textures:  t%u-t%u", Variable->StartTexture, Variable->StartTexture + Variable->TextureSize - 1);
            else if (Variable->TextureSize == 1)
                Out->Printf("Texture:   t%u", Variable->StartTexture);
            if (Variable->TextureSize != 0 && Variable->SamplerSize != 0)
                Out->Printf(", ");
            if (Variable->SamplerSize > 1)
                Out->Printf("Samplers: s%u-s%u", Variable->StartSampler, Variable->StartSampler + Variable->SamplerSize - 1);
            else if (Variable->SamplerSize == 1)
                Out->Printf("Sampler: s%u", Variable->StartSampler);
            Out->Printf("\n");
        }

        Out->Printf("//\n");
        Out->Printf("// }\n");
        Out->Printf("//\n");
    }

    return S_OK;
}

static VOID
HcPrintBindings(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SHADER_SUMMARY* Summary)
{
    BOOL Ranges = Out->RangeRegisters;

    Out->Printf("//\n");
    Out->Printf("// Resource Bindings:\n");
    Out->Printf("//\n");
    if (Ranges)
    {
        Out->Printf("// Name                                 Type  Format         Dim      ID      HLSL Bind  Count\n");
        Out->Printf("// ------------------------------ ---------- ------- ----------- ------- -------------- ------\n");
    }
    else
    {
        Out->Printf("// Name                                 Type  Format         Dim      HLSL Bind  Count\n");
        Out->Printf("// ------------------------------ ---------- ------- ----------- -------------- ------\n");
    }

    for (const HC_RDEF_BINDING& Binding : Summary->Bindings)
    {
        const char* Kind;
        const char* Register;
        const char* Upper;
        const char* Format = "NA";
        const char* Dimension = "NA";
        char Samples[32];
        char Id[64];
        char Bind[64];
        char Count[64];
        UINT Components = 0;

        switch (Binding.Type)
        {
            case D3D_SIT_CBUFFER: Kind = "cbuffer"; Register = "cb"; Upper = "CB"; break;
            case D3D_SIT_TBUFFER: Kind = "tbuffer"; Register = "t"; Upper = "T"; break;
            case D3D_SIT_TEXTURE:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
                Kind = "texture"; Register = "t"; Upper = "T"; break;
            case D3D_SIT_SAMPLER:
                Kind = (Binding.Flags & D3D_SIF_COMPARISON_SAMPLER) ? "sampler_c" : "sampler";
                Register = "s";
                Upper = "S";
                break;
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                Kind = "UAV"; Register = "u"; Upper = "U"; break;
            default:
                Kind = "void"; Register = "bug"; Upper = "BUG"; break;
        }

        if (Binding.Type == D3D_SIT_TEXTURE || Binding.Type == D3D_SIT_UAV_RWTYPED)
            Components = ((Binding.Flags >> 2) & 3) + 1;

        switch (Binding.Type)
        {
            case D3D_SIT_TEXTURE:
            case D3D_SIT_UAV_RWTYPED:
            {
                BOOL Multisampled = FALSE;

                switch (Binding.Dimension)
                {
                    case D3D_SRV_DIMENSION_BUFFER: Dimension = "buf"; break;
                    case D3D_SRV_DIMENSION_TEXTURE1D: Dimension = "1d"; break;
                    case D3D_SRV_DIMENSION_TEXTURE1DARRAY: Dimension = "1darray"; break;
                    case D3D_SRV_DIMENSION_TEXTURE2D: Dimension = "2d"; break;
                    case D3D_SRV_DIMENSION_TEXTURE2DARRAY: Dimension = "2darray"; break;
                    case D3D_SRV_DIMENSION_TEXTURE2DMS: Dimension = "2d"; Multisampled = TRUE; break;
                    case D3D_SRV_DIMENSION_TEXTURE2DMSARRAY: Dimension = "2darray"; Multisampled = TRUE; break;
                    case D3D_SRV_DIMENSION_TEXTURE3D: Dimension = "3d"; break;
                    case D3D_SRV_DIMENSION_TEXTURECUBE: Dimension = "cube"; break;
                    case D3D_SRV_DIMENSION_TEXTURECUBEARRAY: Dimension = "cubearray"; break;
                    default: break;
                }

                switch (Binding.ReturnType)
                {
                    case D3D_RETURN_TYPE_UNORM: Format = "unorm"; break;
                    case D3D_RETURN_TYPE_SNORM: Format = "snorm"; break;
                    case D3D_RETURN_TYPE_SINT: Format = "sint"; break;
                    case D3D_RETURN_TYPE_UINT: Format = "uint"; break;
                    case D3D_RETURN_TYPE_FLOAT: Format = "float"; break;
                    case D3D_RETURN_TYPE_MIXED: Format = "mixed"; break;
                    case D3D_RETURN_TYPE_DOUBLE: Format = "double"; break;
                    case D3D_RETURN_TYPE_CONTINUED: Format = "<continued>"; break;
                    default: Format = "<unknown resource return type>"; break;
                }

                if (Multisampled)
                {
                    if (Binding.NumSamples != 0)
                        sprintf_s(Samples, "%sMS%d", Dimension, Binding.NumSamples);
                    else
                        sprintf_s(Samples, "%sMS", Dimension);
                    Dimension = Samples;
                }
                break;
            }
            case D3D_SIT_STRUCTURED: Dimension = "r/o"; Format = "struct"; break;
            case D3D_SIT_UAV_RWSTRUCTURED: Dimension = "r/w"; Format = "struct"; break;
            case D3D_SIT_BYTEADDRESS: Dimension = "r/o"; Format = "byte"; break;
            case D3D_SIT_UAV_RWBYTEADDRESS: Dimension = "r/w"; Format = "byte"; break;
            case D3D_SIT_UAV_APPEND_STRUCTURED: Dimension = "append"; Format = "struct"; break;
            case D3D_SIT_UAV_CONSUME_STRUCTURED: Dimension = "consume"; Format = "struct"; break;
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER: Dimension = "r/w+cnt"; Format = "struct"; break;
            default: break;
        }

        sprintf_s(Id, "%s%u", Upper, Binding.Id);
        if (Binding.Space != 0)
            sprintf_s(Bind, "%s%u,space%u", Register, Binding.BindPoint, Binding.Space);
        else
            sprintf_s(Bind, "%s%u", Register, Binding.BindPoint);
        if (Binding.BindCount != 0)
            sprintf_s(Count, "%u", Binding.BindCount);
        else
            sprintf_s(Count, "unbounded");

        const char* Unused = (Binding.Flags & D3D_SIF_UNUSED) ? " [unused]" : "";
        if (Ranges)
        {
            if (Components <= 1)
                Out->Printf("// %-30s %10s %7s %11s %7s %14s %6s %s\n", Binding.Name, Kind, Format, Dimension, Id, Bind, Count, Unused);
            else
                Out->Printf("// %-30s %10s %6s%d %11s %7s %14s %6s %s\n", Binding.Name, Kind, Format, Components, Dimension, Id, Bind, Count, Unused);
        }
        else
        {
            if (Components <= 1)
                Out->Printf("// %-30s %10s %7s %11s %14s %6s %s\n", Binding.Name, Kind, Format, Dimension, Bind, Count, Unused);
            else
                Out->Printf("// %-30s %10s %6s%d %11s %14s %6s %s\n", Binding.Name, Kind, Format, Components, Dimension, Bind, Count, Unused);
        }
    }

    Out->Printf("//\n");
}

static VOID
HcPrintMaskLetters(
    _Inout_ HcDisasmText* Out,
    _In_ UINT Mask)
{
    Out->Printf("   %c%c%c%c", (Mask & 1) ? 'x' : ' ', (Mask & 2) ? 'y' : ' ', (Mask & 4) ? 'z' : ' ', (Mask & 8) ? 'w' : ' ');
}

static const char*
HcSignatureValueName(
    _In_ UINT Value)
{
    switch (Value)
    {
        case D3D_NAME_POSITION: return "POS";
        case D3D_NAME_CLIP_DISTANCE: return "CLIPDST";
        case D3D_NAME_CULL_DISTANCE: return "CULLDST";
        case D3D_NAME_RENDER_TARGET_ARRAY_INDEX: return "RTINDEX";
        case D3D_NAME_VIEWPORT_ARRAY_INDEX: return "VPINDEX";
        case D3D_NAME_VERTEX_ID: return "VERTID";
        case D3D_NAME_PRIMITIVE_ID: return "PRIMID";
        case D3D_NAME_INSTANCE_ID: return "INSTID";
        case D3D_NAME_IS_FRONT_FACE: return "FFACE";
        case D3D_NAME_SAMPLE_INDEX: return "SAMPLE";
        case D3D_NAME_FINAL_QUAD_EDGE_TESSFACTOR: return "QUADEDGE";
        case D3D_NAME_FINAL_QUAD_INSIDE_TESSFACTOR: return "QUADINT";
        case D3D_NAME_FINAL_TRI_EDGE_TESSFACTOR: return "TRIEDGE";
        case D3D_NAME_FINAL_TRI_INSIDE_TESSFACTOR: return "TRIINT";
        case D3D_NAME_FINAL_LINE_DETAIL_TESSFACTOR: return "LINEDET";
        case D3D_NAME_FINAL_LINE_DENSITY_TESSFACTOR: return "LINEDEN";
        case D3D_NAME_TARGET: return "TARGET";
        case D3D_NAME_DEPTH: return "DEPTH";
        case D3D_NAME_COVERAGE: return "COVERAGE";
        case D3D_NAME_DEPTH_GREATER_EQUAL: return "DEPTHGE";
        case D3D_NAME_DEPTH_LESS_EQUAL: return "DEPTHLE";
        case D3D_NAME_STENCIL_REF: return "STENCILREF";
        case D3D_NAME_INNER_COVERAGE: return "INNERCOV";
        default: return "NONE";
    }
}

static VOID
HcPrintSignature(
    _Inout_ HcDisasmText* Out,
    _In_z_ const char* Title,
    _In_ const std::vector<HC_SIGNATURE_ELEMENT>& Elements,
    _In_ BOOL Input)
{
    static const struct
    {
        const char* Semantic;
        const char* Register;
    } Special[] =
    {
        { "SV_Depth", "   oDepth" },
        { "SV_DepthGreaterEqual", " oDepthGE" },
        { "SV_DepthLessEqual", " oDepthLE" },
        { "SV_Coverage", "    oMask" },
        { "SV_StencilRef", "    oStencilRef" },
    };
    BOOL Streams = FALSE;

    Out->Printf("//\n");
    Out->Printf("// %s signature:\n", Title);
    Out->Printf("//\n");
    Out->Printf("// Name                 Index   Mask Register SysValue  Format   Used\n");
    Out->Printf("// -------------------- ----- ------ -------- -------- ------- ------\n");

    if (Elements.empty())
    {
        Out->Printf("// no %s\n", Title);
        return;
    }

    for (const HC_SIGNATURE_ELEMENT& Element : Elements)
    {
        if (Element.Stream != 0)
            Streams = TRUE;
    }

    for (const HC_SIGNATURE_ELEMENT& Element : Elements)
    {
        const char* Format = "unknown";
        BOOL Placed = FALSE;
        UINT Used;

        Out->Printf("// ");
        if (Streams)
        {
            Out->Printf("m%u:", Element.Stream);
            Out->Printf("%-17s", Element.Name);
        }
        else
        {
            Out->Printf("%-20s", Element.Name);
        }
        Out->Printf(" %5u", Element.SemanticIndex);

        if (Element.Register == MAXUINT)
        {
            for (const auto& Entry : Special)
            {
                if (_stricmp(Element.Name, Entry.Semantic) == 0)
                {
                    Out->Printf("    N/A");
                    Out->Printf("%s", Entry.Register);
                    Placed = TRUE;
                    break;
                }
            }

            if (!Placed)
            {
                Out->Printf("    N/A");
                Out->Printf(Element.SystemValue == D3D_NAME_PRIMITIVE_ID ? "   primID" : "  special");
            }
        }
        else
        {
            HcPrintMaskLetters(Out, Element.Mask);
            Out->Printf(" %8u", Element.Register);
        }

        Out->Printf(" %8s", HcSignatureValueName(Element.SystemValue));

        switch (Element.ComponentType)
        {
            case D3D_REGISTER_COMPONENT_UINT32:
                Format = Element.MinPrecision == D3D_MIN_PRECISION_UINT_16 ? "min16u" : "uint";
                break;
            case D3D_REGISTER_COMPONENT_SINT32:
                Format = Element.MinPrecision == D3D_MIN_PRECISION_SINT_16 ? "min16i" : "int";
                break;
            case D3D_REGISTER_COMPONENT_FLOAT32:
                if (Element.MinPrecision == D3D_MIN_PRECISION_FLOAT_16)
                    Format = "min16f";
                else if (Element.MinPrecision == D3D_MIN_PRECISION_FLOAT_2_8)
                    Format = "min2_8f";
                else
                    Format = "float";
                break;
            default:
                break;
        }
        Out->Printf(" %7s", Format);

        /* Outputs list the components that are always written */
        Used = (Input ? Element.ReadWrite : ~Element.ReadWrite) & 0xFF;
        if (Element.Register == MAXUINT)
            Out->Printf(Used != 0 ? "    YES" : "     NO");
        else
            HcPrintMaskLetters(Out, Used);
        Out->Printf("\n");
    }

    Out->Printf("//\n");
}

/* Register, count and components of one direction of a function parameter */
static VOID
HcPrintParameterSlot(
    _Inout_ HcDisasmText* Out,
    _In_ BOOL Present,
    _In_z_ const char* Format,
    _In_ UINT Register,
    _In_ UINT Count,
    _In_ UINT Components,
    _In_ UINT FirstComponent,
    _In_ INT Width)
{
    static const char Letters[] = "xyzw";
    char Buffer[64];
    INT Length = 0;

    if (Present)
    {
        Length = sprintf_s(Buffer, 63, Format, Register, Count);
        if (Length < 40)
        {
            for (UINT Lane = 0; Lane < Components; Lane++)
                Length += sprintf_s(Buffer + Length, 63 - Length, "%c", Letters[(Lane + FirstComponent) & 3]);
        }
        Out->Printf("%s", Buffer);
    }

    if (Length < Width)
        Out->Printf("%*s", Width - Length, " ");
}

static HRESULT
HcPrintFunctionSignature(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SHADER_SUMMARY* Summary)
{
    UINT Count = (UINT)Summary->Parameters.size() - 1;

    Out->Printf("//\n");
    Out->Printf("// Function parameter signature (return: %s, parameters: %u):\n", Summary->HasReturn ? "yes" : "no", Count);
    Out->Printf("//\n");
    Out->Printf("// Name                 SemanticName         In 1st,Num,Mask Out 1st,Num,Mask Type                           \n");
    Out->Printf("// -------------------- -------------------- --------------- ---------------- ------------------------------ \n");

    for (const HC_FUNCTION_PARAMETER& Parameter : Summary->Parameters)
    {
        BOOL In = (Parameter.Flags & D3D_PF_IN) != 0;
        BOOL Output = (Parameter.Flags & D3D_PF_OUT) != 0;
        UINT Registers = Parameter.Rows;
        UINT Components = Parameter.Columns;

        if (Parameter.Class == D3D_SVC_MATRIX_COLUMNS)
        {
            Registers = Parameter.Columns;
            Components = Parameter.Rows;
        }

        Out->Printf("//");
        Out->Printf(" %-20s", Parameter.Name);
        Out->Printf(" %-20s", Parameter.Semantic != nullptr ? Parameter.Semantic : "");
        HcPrintParameterSlot(Out, In, "  v%-4u %-3u ", Parameter.FirstInRegister, Registers, Components, Parameter.FirstInComponent, 16);
        HcPrintParameterSlot(Out, Output, "   o%-4u %-3u ", Parameter.FirstOutRegister, Registers, Components, Parameter.FirstOutComponent, 17);

        if (In && Output)
            Out->Printf(" inout");
        else if (In)
            Out->Printf(" in");
        else if (Output)
            Out->Printf(" out");

        if (Parameter.Class == D3D_SVC_MATRIX_ROWS)
            Out->Printf(" row_major");

        switch (Parameter.Type)
        {
            case D3D_SVT_VOID: Out->Printf(" void"); break;
            case D3D_SVT_BOOL: Out->Printf(" bool"); break;
            case D3D_SVT_INT: Out->Printf(" int"); break;
            case D3D_SVT_FLOAT: Out->Printf(" float"); break;
            case D3D_SVT_UINT: Out->Printf(" uint"); break;
            case D3D_SVT_UINT8: Out->Printf(" min8uint"); break;
            case D3D_SVT_MIN10FLOAT: Out->Printf(" min10float"); break;
            case D3D_SVT_MIN16FLOAT: Out->Printf(" min16float"); break;
            case D3D_SVT_MIN12INT: Out->Printf(" min12int"); break;
            case D3D_SVT_MIN16INT: Out->Printf(" min16int"); break;
            case D3D_SVT_MIN16UINT: Out->Printf(" min16uint"); break;
            default: return E_FAIL;
        }

        switch (Parameter.Class)
        {
            case D3D_SVC_SCALAR:
                break;
            case D3D_SVC_VECTOR:
                Out->Printf("%u", Parameter.Columns);
                break;
            case D3D_SVC_MATRIX_ROWS:
            case D3D_SVC_MATRIX_COLUMNS:
                Out->Printf("%ux%u", Parameter.Rows, Parameter.Columns);
                break;
            default:
                return E_FAIL;
        }
        Out->Printf("\n");
    }

    Out->Printf("//\n");
    return S_OK;
}

static VOID
HcPrintTessellation(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SHADER_SUMMARY* Summary)
{
    static const char* const Domains[] = { "Undefined", "Isoline", "Triangle", "Quadrilateral" };
    static const char* const Primitives[] = { "Undefined", "Point", "Line", "Clockwise Triangles", "Counter-Clockwise Triangles" };
    static const char* const Partitions[] = { "Undefined", "Integer", "Integer Power of 2", "Odd Fractional", "Even Fractional" };

    if (Summary->ControlPoints != 0 || Summary->Domain != 0)
    {
        Out->Printf("// Tessellation Domain   # of control points\n");
        Out->Printf("// -------------------- --------------------\n");
        Out->Printf("// %-20s %20u\n", Summary->Domain < ARRAYSIZE(Domains) ? Domains[Summary->Domain] : "<internal error>", Summary->ControlPoints);
        Out->Printf("//\n");
    }

    if (Summary->OutputPrimitive == 0 && Summary->Partitioning == 0)
        return;

    Out->Printf("// Tessellation Output Primitive  Partitioning Type \n");
    Out->Printf("// ------------------------------ ------------------\n");
    Out->Printf("// %-30s %-18s\n",
                Summary->OutputPrimitive < ARRAYSIZE(Primitives) ? Primitives[Summary->OutputPrimitive] : "<internal error>",
                Summary->Partitioning < ARRAYSIZE(Partitions) ? Partitions[Summary->Partitioning] : "<internal error>");
    Out->Printf("//\n");
}

/* Reads that stay inside the container; anything outside comes back as zero */
struct HC_BOUNDED_VIEW
{
    const BYTE* Base;
    const BYTE* End;

    BOOL Inside(_In_ UINT64 Offset, _In_ UINT Width) const
    {
        return Offset + Width <= (UINT64)(End - Base);
    }
    UINT Uint(_In_ UINT64 Offset) const
    {
        return Inside(Offset, 4) ? HcReadUint(Base + Offset) : 0;
    }
    USHORT Ushort(_In_ UINT64 Offset) const
    {
        return Inside(Offset, 2) ? HcReadUshort(Base + Offset) : 0;
    }
    std::string Text(_In_ UINT64 Offset) const
    {
        if (!Inside(Offset, 1))
            return std::string();
        return std::string(reinterpret_cast<const char*>(Base + Offset), strnlen(reinterpret_cast<const char*>(Base + Offset), End - Base - (SIZE_T)Offset));
    }
};

static VOID
HcPrintInterfaces(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_BOUNDED_VIEW* View)
{
    UINT InstanceCount = View->Uint(0);
    UINT TypeCount = View->Uint(4);
    UINT SlotRecords = View->Uint(8);
    UINT64 Instances = View->Uint(16);
    UINT64 Types = View->Uint(20);
    UINT64 Slots = View->Uint(24);
    UINT64 Limit = View->End - View->Base;
    UINT FirstSlot = 0;
    UINT NextSlot = 0;

    Out->SetColor(HcColorComment);
    Out->Printf("//\n");
    Out->Printf("// Available Class Types:\n");
    Out->Printf("//\n");
    Out->Printf("// Name                             ID CB Stride Texture Sampler\n");
    Out->Printf("// ------------------------------ ---- --------- ------- -------\n");
    for (UINT Index = 0; Index < TypeCount && Types + 12ull * Index < Limit; Index++)
    {
        UINT64 Entry = Types + 12ull * Index;

        Out->Printf("// %-30s %4u %9u %7u %7u\n", View->Text(View->Uint(Entry)).c_str(), Index, View->Ushort(Entry + 6),
                    View->Ushort(Entry + 8), View->Ushort(Entry + 10));
    }

    if (InstanceCount != 0)
    {
        Out->Printf("//\n");
        Out->Printf("// Available Class Instances:\n");
        Out->Printf("//\n");
        Out->Printf("// Name                        Type CB CB Offset Texture Sampler\n");
        Out->Printf("// --------------------------- ---- -- --------- ------- -------\n");
        for (UINT Index = 0; Index < InstanceCount && Instances + 16ull * Index < Limit; Index++)
        {
            UINT64 Entry = Instances + 16ull * Index;
            std::string Name = View->Text(View->Uint(Entry));
            USHORT Count = View->Ushort(Entry + 6);
            char Label[512];

            if (Count == 1)
                _snprintf_s(Label, _TRUNCATE, "%s", Name.c_str());
            else
                _snprintf_s(Label, _TRUNCATE, "%s[%u]", Name.c_str(), Count);

            Out->Printf("// %-27s %4u ", Label, View->Ushort(Entry + 4));
            if (View->Ushort(Entry + 8) == 0xFFFF)
                Out->Printf(" -         - ");
            else
                Out->Printf("%2u %9u ", View->Ushort(Entry + 8), View->Ushort(Entry + 10));
            if (View->Ushort(Entry + 12) == 0xFFFF)
                Out->Printf("      - ");
            else
                Out->Printf("%7u ", View->Ushort(Entry + 12));
            if (View->Ushort(Entry + 14) == 0xFFFF)
                Out->Printf("      -\n");
            else
                Out->Printf("%7u\n", View->Ushort(Entry + 14));
        }
    }

    Out->Printf("//\n");
    Out->Printf("// Interface slots, %u total:\n", View->Uint(12));
    Out->Printf("//\n");
    Out->Printf("//             Slots\n");
    Out->Printf("// +----------+---------+---------------------------------------\n");
    for (UINT Record = 0; Record < SlotRecords && Slots + 16ull * Record < Limit; Record++)
    {
        UINT64 Entry = Slots + 16ull * Record;
        UINT Span = View->Uint(Entry);
        UINT Count = View->Uint(Entry + 4);
        UINT64 TypeIds = View->Uint(Entry + 8);
        UINT64 TableIds = View->Uint(Entry + 12);
        UINT Row = 0;

        while (Row < Count && TypeIds + 2ull * Row < Limit)
        {
            UINT Column;
            UINT RowEnd;

            if (Row != 0)
                Out->Printf("// | Type ID  |         |");
            else if (Span <= 1)
                Out->Printf("// | Type ID  |%4u     |", FirstSlot);
            else
                Out->Printf("// | Type ID  |%4u-%-4u|", FirstSlot, FirstSlot + Span - 1);

            for (Column = Row; Column < Count && Column - Row < 8; Column++)
                Out->Printf("%-5u", View->Ushort(TypeIds + 2ull * Column));

            Out->Printf("\n// | Table ID |         |");
            for (Column = Row; Column < Count && Column - Row < 8; Column++)
                Out->Printf("%-5u", View->Uint(TableIds + 4ull * Column));
            Out->Printf("\n");

            /* The running slot number advances once per printed row */
            NextSlot += Span;
            FirstSlot = NextSlot;
            RowEnd = std::min(Row + 8, Count);
            Row = RowEnd + 1;
        }

        Out->Printf("// +----------+---------+---------------------------------------\n");
    }
    Out->UnsetColor();
}

static HRESULT
HcPrintSecondaryShaders(
    _Inout_ HcDisasmText* Out,
    _In_ HC_DISASM_JOB* Job,
    _In_ UINT Tag,
    _In_z_ const char* Title)
{
    for (UINT Index = Job->Container.Find(Tag); Index != MAXUINT; Index = Job->Container.Find(Tag, Index + 1))
    {
        const BYTE* Chunk = Job->Container.GetData(Index);
        UINT Size = Job->Container.GetSize(Index);
        UINT Start;
        HRESULT hr;

        if (Chunk == nullptr)
            return E_FAIL;

        Out->SetColor(HcColorComment);
        HcPrintLegacyMapping(Out, Chunk, (UINT)(Job->Container.GetBase() + Job->Container.GetTotalSize() - Chunk));
        Out->UnsetColor();

        Start = Size >= 16 ? HcReadUint(Chunk + 12) : MAXUINT;
        if (Start > Size)
            return E_FAIL;

        Out->SetColor(HcColorComment);
        Out->Printf("//\n");
        Out->Printf("// %s shader bytecode:\n", Title);
        Out->Printf("//\n");
        hr = HcDisassembleSm2(Out, nullptr, FALSE, Chunk + Start, Size - Start);
        if (FAILED(hr))
            return hr;
        Out->UnsetColor();
    }

    return S_OK;
}

HRESULT
HcDisassembleSm4(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job)
{
    const HC_SHADER_SUMMARY* Summary = Job->HaveSummary ? &Job->Summary : nullptr;
    const BYTE* Data;
    UINT Size;
    HRESULT hr;

    Out->SetColor(HcColorComment);
    if (Summary != nullptr && !Out->InstructionOnly)
    {
        Out->Printf("//\n");
        Out->Printf("// Generated by ");
        if (Summary->Creator != nullptr)
            Out->Printf("%s\n", Summary->Creator);
        else
            Out->Printf("Microsoft (R) D3D Shader Disassembler\n");
        Out->Printf("//\n");

        if (Job->Comments != nullptr)
            Out->Printf("%s", Job->Comments);

        if (Job->DebugHash)
        {
            Out->Printf("//\n");
            Out->Printf("// Note: SHADER WILL ONLY WORK WITH THE DEBUG SDK LAYER ENABLED.\n");
            Out->Printf("//\n");
        }

        if (Summary->RequiresFlags != 0)
        {
            Out->Printf("//\n");
            Out->Printf("// Note: shader requires additional functionality:\n");
            for (UINT Bit = 0; Bit < ARRAYSIZE(HcRequiresNames); Bit++)
            {
                if (Summary->RequiresFlags & (1ull << Bit))
                    Out->Printf("//       %s\n", HcRequiresNames[Bit]);
            }
            Out->Printf("//\n");
        }

        if (Job->Container.Find(HC_TAG_RDEF) != MAXUINT)
        {
            if (!Summary->Buffers.empty())
            {
                hr = HcPrintBuffers(Out, Summary);
                if (FAILED(hr))
                    return hr;
            }
            if (!Summary->Bindings.empty())
                HcPrintBindings(Out, Summary);
            Out->Printf("//\n");
        }

        if (Summary->IsFunction)
        {
            if (Job->Container.Find(HC_TAG_LFS0) != MAXUINT)
            {
                hr = HcPrintFunctionSignature(Out, Summary);
                if (FAILED(hr))
                    return hr;
            }
        }
        else if (Job->Container.Find(HC_TAG_PCSG) != MAXUINT || Job->Container.Find(HC_TAG_PSG1) != MAXUINT)
            HcPrintSignature(Out, "Patch Constant", Summary->PatchConstants, (Summary->Version >> 16) == D3D11_SB_DOMAIN_SHADER);
        if (!Summary->IsFunction && (Job->Container.Find(HC_TAG_ISGN) != MAXUINT || Job->Container.Find(HC_TAG_ISG1) != MAXUINT))
            HcPrintSignature(Out, "Input", Summary->Inputs, TRUE);
        if (!Summary->IsFunction &&
            (Job->Container.Find(HC_TAG_OSGN) != MAXUINT || Job->Container.Find(HC_TAG_OSG5) != MAXUINT ||
             Job->Container.Find(HC_TAG_OSG1) != MAXUINT))
        {
            HcPrintSignature(Out, "Output", Summary->Outputs, FALSE);
        }

        if (Job->Container.Lookup(HC_TAG_ILDN, &Data, &Size) && Data[4] != 0)
            Out->Printf("// Debug name: %s\n", reinterpret_cast<const char*>(Data + 4));

        if (Summary->SampleFrequency)
        {
            Out->Printf("// Pixel Shader runs at sample frequency\n");
            Out->Printf("//\n");
        }

        if (!Summary->IsFunction)
            HcPrintTessellation(Out, Summary);
    }
    Out->UnsetColor();

    if (!Out->InstructionOnly)
    {
        if (Job->Container.Lookup(HC_TAG_IFCE, &Data, &Size))
        {
            HC_BOUNDED_VIEW View = { Data, Job->Container.GetBase() + Job->Container.GetTotalSize() };

            HcPrintInterfaces(Out, &View);
        }

        hr = HcPrintSecondaryShaders(Out, Job, HC_TAG_AON9, "Level9");
        if (FAILED(hr))
            return hr;
        hr = HcPrintSecondaryShaders(Out, Job, HC_TAG_XNAP, "XNA Prepass");
        if (FAILED(hr))
            return hr;
        hr = HcPrintSecondaryShaders(Out, Job, HC_TAG_XNAS, "XNA");
        if (FAILED(hr))
            return hr;
    }

    if (Job->Code == nullptr)
        return E_FAIL;

    Out->SetColor(HcColorCode);
    hr = HcPrintCode(Out, Job);
    if (FAILED(hr))
        return hr;
    Out->UnsetColor();

    if (Summary != nullptr && !Out->InstructionOnly)
    {
        Out->SetColor(HcColorComment);
        Out->Printf("// Approximately %i instruction slots used\n", Summary->InstructionCount);
        Out->UnsetColor();
    }

    return S_OK;
}
