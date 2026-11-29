/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Readers for the chunks shader reflection is built from
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "reflect.hpp"
#include <d3d11TokenizedProgramFormat.hpp>

/* Resource definition headers newer than SM4 carry their record sizes after one of these */
#define HC_RDEF_TAG_SM50 HC_FOURCC('R', 'D', '1', '1')
#define HC_RDEF_TAG_SM51 0x25441313u
#define HC_RDEF_SM4_HEADER 28
#define HC_RDEF_SM5_HEADER 60

/* Deeper type nesting than this only comes from offsets that loop back on themselves */
#define HC_RDEF_MAX_NESTING 256

/* Record strides and the chunk all RDEF offsets are relative to */
struct HC_RDEF_VIEW
{
    const BYTE* Chunk;
    const BYTE* Limit;
    UINT BufferStride;
    UINT BindingStride;
    UINT VariableStride;
    UINT TypeStride;
    UINT MemberStride;
};

/* Reads Count dwords at Where, failing when any of them would cross Limit */
static BOOL
HcFetch(
    _In_ const BYTE* Where,
    _In_ const BYTE* Limit,
    _In_ UINT Count,
    _Out_writes_(Count) UINT* Values)
{
    if (Where > Limit || (UINT64)(Limit - Where) < (UINT64)Count * sizeof(UINT))
        return FALSE;

    memcpy(Values, Where, Count * sizeof(UINT));
    return TRUE;
}

/* Copies the NUL terminated string at Base + Offset, which has to end before Limit */
static HRESULT
HcCopyString(
    _In_ HcShaderReflection* Reflection,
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

    return Reflection->KeepString(reinterpret_cast<const char*>(Text), End - Text, Result);
}

/* A record lies past the start of the chunk, has a size and ends by the limit */
static BOOL
HcRecordFits(
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT64 Offset,
    _In_ UINT Stride)
{
    UINT64 Room = View->Limit - View->Chunk;

    return Offset != 0 && Offset < Room && Stride != 0 && Stride <= Room - Offset;
}

/* A table of Count records of Stride bytes has to start and end by the limit */
static BOOL
HcTableFits(
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT Offset,
    _In_ UINT Stride,
    _In_ UINT Count)
{
    UINT64 Room = View->Limit - View->Chunk;

    return Offset <= Room && (UINT)(Stride * Count) <= Room - Offset;
}

static HRESULT
HcReadType(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT Offset,
    _In_ UINT Nesting,
    _Outptr_ HcReflectionType** Result);

static HRESULT
HcReadMembers(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT ListOffset,
    _In_ UINT Nesting,
    _Inout_ HcReflectionType* Type)
{
    HcReflectionType* Member;
    UINT Fields[3];
    LPCSTR Name;
    HRESULT hr;

    if (!HcTableFits(View, ListOffset, View->MemberStride, Type->Desc.Members))
        return E_FAIL;

    /* Each member record is a name offset, a type offset and the byte offset in the parent */
    for (UINT Index = 0; Index < Type->Desc.Members; Index++)
    {
        if (!HcFetch(View->Chunk + ListOffset + (UINT)(View->MemberStride * Index), View->Limit, 3, Fields))
            return E_FAIL;

        hr = HcCopyString(Reflection, View->Chunk, Fields[0], View->Limit, &Name);
        if (FAILED(hr))
            return hr;

        hr = HcReadType(Reflection, View, Fields[1], Nesting, &Member);
        if (FAILED(hr))
            return hr;

        Member->Desc.Offset = Fields[2];
        Type->MemberNames.push_back(Name);
        Type->Members.push_back(Member);
    }

    return S_OK;
}

static HRESULT
HcReadType(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT Offset,
    _In_ UINT Nesting,
    _Outptr_ HcReflectionType** Result)
{
    HcReflectionType* Type;
    HcReflectionType* Linked;
    UINT Shape[4];
    UINT Extra[5];
    UINT Target;
    HRESULT hr;

    if (Nesting >= HC_RDEF_MAX_NESTING)
        return E_FAIL;
    if (!HcRecordFits(View, Offset, View->TypeStride) || !HcFetch(View->Chunk + Offset, View->Limit, 3, Shape))
        return E_FAIL;

    Type = Reflection->NewType(Offset);
    if (Type == nullptr)
        return E_OUTOFMEMORY;

    *Result = Type;

    /* Class, type, rows, columns, elements and member count are packed as 16 bit fields */
    Type->Desc.Class = (D3D_SHADER_VARIABLE_CLASS)LOWORD(Shape[0]);
    Type->Desc.Type = (D3D_SHADER_VARIABLE_TYPE)HIWORD(Shape[0]);
    Type->Desc.Rows = LOWORD(Shape[1]);
    Type->Desc.Columns = HIWORD(Shape[1]);
    Type->Desc.Elements = LOWORD(Shape[2]);
    Type->Desc.Members = HIWORD(Shape[2]);

    if (Type->Desc.Members != 0)
    {
        if (!HcFetch(View->Chunk + Offset, View->Limit, 4, Shape))
            return E_FAIL;

        hr = HcReadMembers(Reflection, View, Shape[3], Nesting + 1, Type);
        if (FAILED(hr))
            return hr;
    }

    /* SM5 types add the class hierarchy and a name after the member list */
    if (View->TypeStride < 36)
        return S_OK;

    if (!HcFetch(View->Chunk + Offset + 16, View->Limit, 5, Extra))
        return E_FAIL;

    if (Extra[0] != 0)
    {
        hr = HcReadType(Reflection, View, Extra[0], Nesting + 1, &Linked);
        if (FAILED(hr))
            return hr;

        Type->SubType = Linked;
    }

    if (Extra[1] != 0)
    {
        hr = HcReadType(Reflection, View, Extra[1], Nesting + 1, &Linked);
        if (FAILED(hr))
            return hr;

        Type->BaseClass = Linked;
    }

    for (UINT Index = 0; Index < Extra[2]; Index++)
    {
        if (!HcFetch(View->Chunk + (UINT)(Extra[3] + Index * sizeof(UINT)), View->Limit, 1, &Target))
            return E_FAIL;

        hr = HcReadType(Reflection, View, Target, Nesting + 1, &Linked);
        if (FAILED(hr))
            return hr;

        Type->Interfaces.push_back(Linked);
    }

    if (Extra[4] != 0)
        return HcCopyString(Reflection, View->Chunk, Extra[4], View->Limit, &Type->Desc.Name);

    return S_OK;
}

static HRESULT
HcReadVariable(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT64 Offset,
    _In_ HcReflectionBuffer* Owner)
{
    const BYTE* Record = View->Chunk + Offset;
    HcReflectionVariable* Variable;
    UINT Fields[6];
    UINT Bindings[4];
    HRESULT hr;

    if (!HcRecordFits(View, Offset, View->VariableStride) || !HcFetch(Record, View->Limit, 6, Fields))
        return E_FAIL;

    Variable = Reflection->NewVariable();
    if (Variable == nullptr)
        return E_OUTOFMEMORY;

    Variable->Owner = Owner;
    Owner->Variables.push_back(Variable);

    hr = HcCopyString(Reflection, View->Chunk, Fields[0], View->Limit, &Variable->Desc.Name);
    if (FAILED(hr))
        return hr;

    Variable->Desc.StartOffset = Fields[1];
    Variable->Desc.Size = Fields[2];
    Variable->Desc.uFlags = Fields[3] & (D3D_SVF_USERPACKED | D3D_SVF_USED | D3D_SVF_INTERFACE_POINTER |
                                         D3D_SVF_INTERFACE_PARAMETER);

    /* The default value is only kept when it lies wholly inside the container */
    if (Fields[2] != 0 && Fields[5] != 0)
    {
        if ((UINT64)Fields[5] + Fields[2] > (UINT64)(View->Limit - View->Chunk))
            return E_FAIL;

        hr = Reflection->KeepBytes(View->Chunk + Fields[5], Fields[2], &Variable->Desc.DefaultValue);
        if (FAILED(hr))
            return hr;
    }

    if (View->VariableStride >= 40)
    {
        if (!HcFetch(Record + 24, View->Limit, 4, Bindings))
            return E_FAIL;

        Variable->Desc.StartTexture = Bindings[0];
        Variable->Desc.TextureSize = Bindings[1];
        Variable->Desc.StartSampler = Bindings[2];
        Variable->Desc.SamplerSize = Bindings[3];
    }
    else
    {
        Variable->Desc.StartTexture = MAXUINT;
        Variable->Desc.StartSampler = MAXUINT;
    }

    return HcReadType(Reflection, View, Fields[4], 0, &Variable->Type);
}

static HRESULT
HcReadBuffer(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT64 Offset)
{
    HcReflectionBuffer* Buffer;
    UINT Fields[6];
    UINT64 Last;
    HRESULT hr;

    if (!HcRecordFits(View, Offset, View->BufferStride) || !HcFetch(View->Chunk + Offset, View->Limit, 6, Fields))
        return E_FAIL;

    Buffer = Reflection->NewBuffer();
    if (Buffer == nullptr)
        return E_OUTOFMEMORY;

    Reflection->Buffers.push_back(Buffer);

    hr = HcCopyString(Reflection, View->Chunk, Fields[0], View->Limit, &Buffer->Desc.Name);
    if (FAILED(hr))
        return hr;

    Buffer->Desc.Type = (D3D_CBUFFER_TYPE)Fields[5];
    Buffer->Desc.Variables = Fields[1];
    Buffer->Desc.Size = Fields[3];
    Buffer->Desc.uFlags = Fields[4] & D3D_CBF_USERPACKED;

    /* A variable list running past the container fails up front rather than record by record */
    Last = Fields[2] + (UINT64)View->VariableStride * (Fields[1] - 1);
    if (Fields[1] != 0 && !HcRecordFits(View, Last, View->VariableStride))
        return E_FAIL;

    for (UINT Index = 0; Index < Fields[1]; Index++)
    {
        hr = HcReadVariable(Reflection, View, (UINT64)Fields[2] + (UINT)(View->VariableStride * Index), Buffer);
        if (FAILED(hr))
            return hr;
    }

    return S_OK;
}

static HRESULT
HcReadBindings(
    _In_ HcShaderReflection* Reflection,
    _In_ const HC_RDEF_VIEW* View,
    _In_ UINT ListOffset,
    _In_ UINT Count)
{
    D3D12_SHADER_INPUT_BIND_DESC Binding;
    const BYTE* Record;
    UINT Fields[10];
    HRESULT hr;

    if (!HcTableFits(View, ListOffset, View->BindingStride, Count))
        return E_FAIL;

    for (UINT Index = 0; Index < Count; Index++)
    {
        Record = View->Chunk + ListOffset + (UINT)(View->BindingStride * Index);
        if (!HcFetch(Record, View->Limit, View->BindingStride >= 40 ? 10 : 8, Fields))
            return E_FAIL;

        memset(&Binding, 0, sizeof(Binding));
        hr = HcCopyString(Reflection, View->Chunk, Fields[0], View->Limit, &Binding.Name);
        if (FAILED(hr))
            return hr;

        Binding.Type = (D3D_SHADER_INPUT_TYPE)Fields[1];
        Binding.ReturnType = (D3D_RESOURCE_RETURN_TYPE)Fields[2];
        Binding.Dimension = (D3D_SRV_DIMENSION)Fields[3];
        Binding.NumSamples = Fields[4];
        Binding.BindPoint = Fields[5];
        Binding.BindCount = Fields[6];
        Binding.uFlags = Fields[7] & (D3D_SIF_USERPACKED | D3D_SIF_COMPARISON_SAMPLER | D3D_SIF_TEXTURE_COMPONENT_0 |
                                      D3D_SIF_TEXTURE_COMPONENT_1 | D3D_SIF_UNUSED);

        /* SM5.1 bindings name their register space and range id, older ones use the bind point */
        if (View->BindingStride >= 40)
        {
            Binding.Space = Fields[8];
            Binding.uID = Fields[9];
        }
        else
        {
            Binding.uID = Binding.BindPoint;
        }

        Reflection->Bindings.push_back(Binding);
    }

    return S_OK;
}

HRESULT
HcReadResources(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ UINT Size,
    _In_ const BYTE* Limit)
{
    UINT Header[HC_RDEF_SM5_HEADER / sizeof(UINT)];
    HC_RDEF_VIEW View;
    HRESULT hr;

    if ((UINT64)(Limit - Chunk) < Size || Size < HC_RDEF_SM4_HEADER)
        return E_FAIL;

    memset(Header, 0, sizeof(Header));
    memcpy(Header, Chunk, Size < sizeof(Header) ? Size : sizeof(Header));

    View.Chunk = Chunk;
    View.Limit = Limit;

    /* Header: buffer count and offset, binding count and offset, target, flags, creator */
    if (Size >= HC_RDEF_SM5_HEADER && (Header[7] == HC_RDEF_TAG_SM50 || Header[7] == HC_RDEF_TAG_SM51) &&
        Header[8] == HC_RDEF_SM5_HEADER)
    {
        View.BufferStride = Header[9];
        View.BindingStride = Header[10];
        View.VariableStride = Header[11];
        View.TypeStride = Header[12];
        View.MemberStride = Header[13];
        Reflection->InterfaceSlots = Header[14];
    }
    else
    {
        View.BufferStride = 24;
        View.BindingStride = 32;
        View.VariableStride = 24;
        View.TypeStride = 16;
        View.MemberStride = 12;
    }

    Reflection->Desc.Flags = Header[5];
    hr = HcCopyString(Reflection, Chunk, Header[6], Limit, &Reflection->Desc.Creator);
    if (FAILED(hr))
        return hr;

    Reflection->Desc.ConstantBuffers = Header[0];
    for (UINT Index = 0; Index < Header[0]; Index++)
    {
        hr = HcReadBuffer(Reflection, &View, (UINT64)Header[1] + (UINT)(View.BufferStride * Index));
        if (FAILED(hr))
            return hr;
    }

    Reflection->Desc.BoundResources = Header[2];
    if (Header[2] == 0)
        return S_OK;

    return HcReadBindings(Reflection, &View, Header[3], Header[2]);
}

/* Pixel shader targets and depth are stored without a system value and are known by name */
struct HC_PIXEL_OUTPUT_NAME
{
    LPCSTR Semantic;
    D3D_NAME Value;
};

static const HC_PIXEL_OUTPUT_NAME HcPixelOutputNames[] =
{
    { "SV_TARGET", D3D_NAME_TARGET },
    { "SV_DEPTH", D3D_NAME_DEPTH },
    { "SV_DEPTHGREATEREQUAL", D3D_NAME_DEPTH_GREATER_EQUAL },
    { "SV_DEPTHLESSEQUAL", D3D_NAME_DEPTH_LESS_EQUAL },
    { "SV_COVERAGE", D3D_NAME_COVERAGE },
    { "SV_INNERCOVERAGE", D3D_NAME_INNER_COVERAGE },
    { "SV_STENCILREF", D3D_NAME_STENCIL_REF },
};

HRESULT
HcReadSignature(
    _Inout_ HcShaderReflection* Reflection,
    _In_opt_ const BYTE* Chunk,
    _In_ UINT ElementSize,
    _In_ const BYTE* Limit,
    _Inout_ std::vector<D3D12_SIGNATURE_PARAMETER_DESC>* Elements,
    _Out_ UINT* Count)
{
    D3D12_SIGNATURE_PARAMETER_DESC Element;
    UINT Header[2];
    UINT Fields[8];
    const BYTE* List;
    INT64 Span;
    UINT Skip;
    HRESULT hr;

    *Count = 0;
    if (Chunk == nullptr)
        return S_FALSE;

    if (!HcFetch(Chunk, Limit, 2, Header))
        return E_FAIL;
    if (Header[0] == 0)
        return S_OK;

    *Count = Header[0];
    List = Chunk + Header[1];
    Span = (INT)(ElementSize * Header[0]);
    if (List > Limit || Span < 0 || Span > Limit - List)
        return E_FAIL;

    /* 24 byte elements lack the leading stream index of the 28 byte form and the trailing precision of the 32 byte one */
    Skip = ElementSize == 24 ? 1 : 0;
    for (UINT Index = 0; Index < Header[0]; Index++)
    {
        memset(Fields, 0, sizeof(Fields));
        memcpy(Fields + Skip, List + (UINT)(ElementSize * Index), ElementSize);

        memset(&Element, 0, sizeof(Element));
        hr = HcCopyString(Reflection, Chunk, Fields[1], Limit, &Element.SemanticName);
        if (FAILED(hr))
            return hr;

        Element.Stream = Fields[0];
        Element.SemanticIndex = Fields[2];
        Element.SystemValueType = (D3D_NAME)Fields[3];
        Element.ComponentType = (D3D_REGISTER_COMPONENT_TYPE)Fields[4];
        Element.Register = Fields[5];
        Element.Mask = LOBYTE(Fields[6]);
        Element.ReadWriteMask = HIBYTE(LOWORD(Fields[6]));
        Element.MinPrecision = (D3D_MIN_PRECISION)Fields[7];

        if (Element.SystemValueType == D3D_NAME_UNDEFINED && Reflection->ProgramType == D3D11_SHVER_PIXEL_SHADER)
        {
            for (const HC_PIXEL_OUTPUT_NAME& Known : HcPixelOutputNames)
            {
                if (_stricmp(Element.SemanticName, Known.Semantic) == 0)
                {
                    Element.SystemValueType = Known.Value;
                    break;
                }
            }
        }

        Elements->push_back(Element);
    }

    return S_OK;
}

HRESULT
HcReadLegacyVersion(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ const BYTE* Limit)
{
    UINT Header[9];
    UINT Version;

    /* Aon9 has a 36 byte header whose fourth dword locates the legacy version token */
    if (!HcFetch(Chunk, Limit, 9, Header) || Header[2] < 4)
        return E_FAIL;
    if (!HcFetch(Chunk + Header[3], Limit, 1, &Version))
        return E_FAIL;

    /* Level 9 bytecode is counted as the matching 4_0_level_9_x profile; d3dcompiler_43 and 46 look the token up as is */
    switch (HcVersion.Number != 43 && HcVersion.Number != 46 ? Version : 0)
    {
        case 0xFFFE0200:
            Version = 0xFFFE0201;
            break;
        case 0xFFFE0201:
            Version = 0xFFFE0203;
            break;
        case 0xFFFF0200:
            Version = 0xFFFF0201;
            break;
        case 0xFFFF0201:
            Version = 0xFFFF0204;
            break;
        default:
            break;
    }

    Reflection->LegacyModel = Version;
    return S_OK;
}

/* Shader model id the feature level table is keyed by */
static UINT
HcModelFromVersion(
    _In_ UINT ProgramType,
    _In_ UINT Major,
    _In_ UINT Minor)
{
    UINT Prefix;

    switch (ProgramType)
    {
        case D3D11_SHVER_PIXEL_SHADER:
            Prefix = 0xFFFF0000;
            break;
        case D3D11_SHVER_VERTEX_SHADER:
            Prefix = 0xFFFE0000;
            break;
        case D3D11_SHVER_GEOMETRY_SHADER:
            Prefix = HC_FOURCC(0, 0, 'S', 'G');
            break;
        case D3D11_SHVER_HULL_SHADER:
            Prefix = HC_FOURCC(0, 0, 'S', 'H');
            break;
        case D3D11_SHVER_DOMAIN_SHADER:
            Prefix = HC_FOURCC(0, 0, 'S', 'D');
            break;
        case D3D11_SHVER_COMPUTE_SHADER:
            Prefix = HC_FOURCC(0, 0, 'S', 'C');
            break;
        case D3D11_SHVER_RESERVED0:
            Prefix = HC_FOURCC(0, 0, 'F', 'L');
            break;
        default:
            return 0;
    }

    return Prefix | (Major << 8) | Minor;
}

static BOOL
HcIsDeclaration(
    _In_ UINT Opcode)
{
    if (Opcode >= D3D10_SB_OPCODE_DCL_RESOURCE && Opcode <= D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS)
        return TRUE;
    if (Opcode >= D3D11_SB_OPCODE_HS_DECLS && Opcode <= D3D11_SB_OPCODE_HS_JOIN_PHASE)
        return TRUE;
    if (Opcode >= D3D11_SB_OPCODE_DCL_STREAM && Opcode <= D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED)
        return TRUE;

    return Opcode == D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT || Opcode == D3D10_SB_OPCODE_CUSTOMDATA;
}

/* Global flags that show up in GetRequiresFlags */
struct HC_GLOBAL_REQUIREMENT
{
    UINT GlobalFlag;
    UINT64 Requires;
};

static const HC_GLOBAL_REQUIREMENT HcGlobalRequirements[] =
{
    { D3D11_SB_GLOBAL_FLAG_ENABLE_DOUBLE_PRECISION_FLOAT_OPS, D3D_SHADER_REQUIRES_DOUBLES },
    { D3D11_SB_GLOBAL_FLAG_FORCE_EARLY_DEPTH_STENCIL, D3D_SHADER_REQUIRES_EARLY_DEPTH_STENCIL },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_MINIMUM_PRECISION, D3D_SHADER_REQUIRES_MINIMUM_PRECISION },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_DOUBLE_EXTENSIONS, D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS },
    { D3D11_1_SB_GLOBAL_FLAG_ENABLE_SHADER_EXTENSIONS, D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS },
};

HRESULT
HcScanDeclarations(
    _Inout_ HcShaderReflection* Reflection,
    _In_ const BYTE* Chunk,
    _In_ const BYTE* Limit)
{
    const UINT* Code = reinterpret_cast<const UINT*>(Chunk);
    UINT Available;
    UINT Version;
    UINT Length;
    UINT Cursor;
    UINT Token;
    UINT Next;
    UINT Step;

    if (!HcFetch(Chunk, Limit, 1, &Version))
        return E_FAIL;

    Reflection->ProgramType = DECODE_D3D10_SB_TOKENIZED_PROGRAM_TYPE(Version);
    Reflection->Desc.Version = D3D11_SHVER_GET_TYPE(Version) << 16 | (Version & 0xFF);
    Reflection->ModelVersion = HcModelFromVersion(Reflection->ProgramType,
                                                  DECODE_D3D10_SB_TOKENIZED_PROGRAM_MAJOR_VERSION(Version),
                                                  DECODE_D3D10_SB_TOKENIZED_PROGRAM_MINOR_VERSION(Version));

    Available = (UINT)std::min<UINT64>((Limit - Chunk) / sizeof(UINT), MAXUINT);
    if (Available < 2)
        return S_OK;

    /* Walk the declaration block at the top of the program, it ends at the first instruction */
    Length = std::min(Code[1], Available);
    for (Cursor = 2; Cursor < Length; Cursor += Step)
    {
        Token = Code[Cursor];
        if (DECODE_D3D10_SB_OPCODE_TYPE(Token) >= D3D10_SB_NUM_OPCODES)
            return E_FAIL;
        if (!HcIsDeclaration(DECODE_D3D10_SB_OPCODE_TYPE(Token)))
            break;

        Step = DECODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(Token);
        Next = Cursor + 1;
        if (DECODE_IS_D3D10_SB_OPCODE_EXTENDED(Token))
        {
            /* Interface declarations reuse the extended bit to carry a dword length */
            if (DECODE_D3D10_SB_OPCODE_TYPE(Token) == D3D11_SB_OPCODE_DCL_FUNCTION_TABLE ||
                DECODE_D3D10_SB_OPCODE_TYPE(Token) == D3D11_SB_OPCODE_DCL_INTERFACE)
            {
                if (Next >= Length)
                    break;
                Step = Code[Next++];
            }
            else
            {
                for (UINT Extended = 0; Extended < 3 && Next < Length; Extended++)
                {
                    if (!DECODE_IS_D3D10_SB_OPCODE_EXTENDED(Code[Next++]))
                        break;
                }
            }
        }

        switch (DECODE_D3D10_SB_OPCODE_TYPE(Token))
        {
            case D3D10_SB_OPCODE_CUSTOMDATA:
                if (Next >= Length)
                    return S_OK;
                Step = Code[Next];
                break;
            case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:
                for (const HC_GLOBAL_REQUIREMENT& Requirement : HcGlobalRequirements)
                {
                    if (DECODE_D3D10_SB_GLOBAL_FLAGS(Token) & Requirement.GlobalFlag)
                        Reflection->RequiresFlags |= Requirement.Requires;
                }
                break;
            case D3D11_SB_OPCODE_DCL_THREAD_GROUP:
                if (Next + 3 > Length)
                    return S_OK;
                Reflection->ThreadGroup[0] = Code[Next];
                Reflection->ThreadGroup[1] = Code[Next + 1];
                Reflection->ThreadGroup[2] = Code[Next + 2];
                break;
            default:
                break;
        }

        /* A zero length would never advance, so the walk stops there */
        if (Step == 0)
            break;
    }

    return S_OK;
}

HRESULT
HcReadFeatureFlags(
    _Inout_ HcShaderReflection* Reflection,
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size)
{
    UINT64 Features = 0;

    if (Size > sizeof(Features))
        return E_FAIL;

    memcpy(&Features, Chunk, Size);

    /* The shader feature bits line up with the requires flags, except early depth which comes from code */
    Reflection->RequiresFlags |= Features & (D3D_SHADER_REQUIRES_DOUBLES | D3D_SHADER_REQUIRES_UAVS_AT_EVERY_STAGE |
                                             D3D_SHADER_REQUIRES_64_UAVS | D3D_SHADER_REQUIRES_MINIMUM_PRECISION |
                                             D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS |
                                             D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS |
                                             D3D_SHADER_REQUIRES_LEVEL_9_COMPARISON_FILTERING |
                                             D3D_SHADER_REQUIRES_TILED_RESOURCES | D3D_SHADER_REQUIRES_STENCIL_REF |
                                             D3D_SHADER_REQUIRES_INNER_COVERAGE |
                                             D3D_SHADER_REQUIRES_TYPED_UAV_LOAD_ADDITIONAL_FORMATS |
                                             D3D_SHADER_REQUIRES_ROVS |
                                             D3D_SHADER_REQUIRES_VIEWPORT_AND_RT_ARRAY_INDEX_FROM_ANY_SHADER_FEEDING_RASTERIZER);
    return S_OK;
}
