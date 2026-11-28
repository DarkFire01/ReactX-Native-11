/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect compilation: builds the effect description and compiles its shaders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effectgen.hpp"

/* Effect binary version tags */
#define HC_FX_TAG_40 0xFEFF1001u
#define HC_FX_TAG_41 0xFEFF1011u
#define HC_FX_TAG_50 0xFEFF2001u

HcFxBuilder::HcFxBuilder(
    _Inout_ HcDiagnostics& Diagnostics,
    _In_ const HcPreprocessor& Preprocessor,
    _Inout_ HcProgram& Prog,
    _In_ UINT Version,
    _In_ UINT CompileFlags1,
    _In_ UINT CompileFlags2)
    : Diag(Diagnostics), Pp(Preprocessor), Program(Prog), Fx5(Version == 50), Fx41(Version == 41),
      Flags1(CompileFlags1), Flags2(CompileFlags2)
{
    Tag = Version == 50 ? HC_FX_TAG_50 : Version == 41 ? HC_FX_TAG_41 : HC_FX_TAG_40;

    /* Only fx_4_x effects share variables through an effect pool */
    Child = !Fx5 && (Flags2 & D3DCOMPILE_EFFECT_CHILD_EFFECT) != 0;
}

/* Effect type of a numeric HLSL type, laid out from Offset the way cbuffers pack */
const HC_FX_TYPE*
HcFxBuilder::NumericType(
    _In_ const HC_TYPE* Type,
    _Inout_ UINT* Offset)
{
    HC_FX_TYPE Out;
    UINT Layout;
    UINT Base;
    UINT Rows = Type->Shape == HcShapeMatrix ? Type->Rows : 1;
    UINT Columns = Type->Shape == HcShapeScalar ? 1 : Type->Columns;
    UINT Registers;
    UINT Components;
    BOOL ColumnMajor = FALSE;

    switch (Type->Base)
    {
        case HcBaseBool:
            Base = 4;
            break;
        case HcBaseInt:
        case HcBaseMin16Int:
        case HcBaseMin12Int:
            Base = 2;
            break;
        case HcBaseUint:
        case HcBaseMin16Uint:
            Base = 3;
            break;
        default:
            Base = 1;
            break;
    }

    Layout = Type->Shape == HcShapeMatrix ? 3 : Type->Shape == HcShapeVector ? 2 : 1;
    if (Layout == 3)
    {
        if (Type->Modifiers & HC_TYPE_ROW_MAJOR)
            ColumnMajor = FALSE;
        else if (Type->Modifiers & HC_TYPE_COLUMN_MAJOR)
            ColumnMajor = TRUE;
        else
            ColumnMajor = (Flags1 & D3DCOMPILE_PACK_MATRIX_ROW_MAJOR) == 0;
    }

    Out.Class = HC_FX_CLASS_NUMERIC;
    Out.Desc = Layout | (Base << 3) | (Rows << 8) | (Columns << 11) | (ColumnMajor ? 0x4000 : 0);
    Out.Name = HcFxNumericName(Base, Layout, Rows, Columns);

    Registers = ColumnMajor ? Columns : Rows;
    Components = ColumnMajor ? Rows : Columns;
    if (Registers > 1 || (*Offset & 15) + 4 * Components > 16)
        *Offset = (*Offset + 15) & ~15u;

    Out.Size = 16 * (Registers - 1) + 4 * Components;
    Out.Stride = (Out.Size + 15) & ~15u;
    Out.Packed = 4 * Registers * Components;
    return Intern(Out);
}

const HC_FX_TYPE*
HcFxBuilder::Intern(
    _In_ const HC_FX_TYPE& Type)
{
    Types.push_back(Type);
    return &Types.back();
}

/* Converts an HLSL type, InStruct and InArray select the checks fxc applies to members and elements */
const HC_FX_TYPE*
HcFxBuilder::ConvertType(
    _In_ const HC_TYPE* Type,
    _In_ const HC_LOCATION& Location,
    _Inout_ UINT* Offset,
    _In_ BOOL InStruct)
{
    HC_FX_TYPE Out;

    switch (Type->Shape)
    {
        case HcShapeScalar:
        case HcShapeVector:
        case HcShapeMatrix:
            /* Effects keep only 32 bit components */
            if (Type->Base == HcBaseDouble || Type->Base >= HcBaseMin16Float)
            {
                Diag.Error(&Location, 0, "Unexpected component type");
                Failed = TRUE;
                return nullptr;
            }
            return NumericType(Type, Offset);

        case HcShapeArray:
        {
            const HC_FX_TYPE* Element;

            *Offset = (*Offset + 15) & ~15u;
            Element = ConvertType(Type->Element, Location, Offset, InStruct);
            if (Element == nullptr)
                return nullptr;
            *Offset = (*Offset + 15) & ~15u;

            Out = *Element;
            if (Out.Elements == 0)
                Out.Elements = 1;
            Out.Elements *= Type->Count;
            Out.Packed *= Type->Count;
            Out.Size += (Type->Count - 1) * ((Out.Size + 15) & ~15u);
            return Intern(Out);
        }

        case HcShapeStruct:
        {
            UINT Inner = 0;

            *Offset = (*Offset + 15) & ~15u;
            Out.Class = HC_FX_CLASS_STRUCT;
            Out.Name = Type->Struct->Name;
            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                HC_FX_MEMBER Member;

                Member.Name = Field.Name;
                Member.Semantic = Field.Semantic.Text;
                Member.Type = ConvertType(Field.Type, Location, &Inner, TRUE);
                if (Member.Type == nullptr)
                    return nullptr;
                Member.Offset = Inner;
                Inner += Member.Type->Size;
                Out.Packed += Member.Type->Packed;
                Out.Members.push_back(Member);
            }
            Out.Size = Inner;
            Out.Stride = (Inner + 15) & ~15u;
            return Intern(Out);
        }

        case HcShapeString:
            Out.Class = HC_FX_CLASS_OBJECT;
            Out.Name = "String";
            Out.Desc = HC_FX_STRING;
            return Intern(Out);

        case HcShapeObject:
        {
            PCSTR Name;
            UINT Kind = HcFxObjectKind(Type->Object, Fx5, &Name);

            if (InStruct)
            {
                Diag.Error(&Location, 0, "Objects not allowed in structures");
                Failed = TRUE;
                return nullptr;
            }
            if (Kind == 0)
                return nullptr;
            Out.Class = HC_FX_CLASS_OBJECT;
            Out.Name = Name;
            Out.Desc = Kind;
            return Intern(Out);
        }

        default:
            return nullptr;
    }
}

const HC_FX_TYPE*
HcFxBuilder::ObjectType(
    _In_ UINT Kind,
    _In_z_ PCSTR Name,
    _In_ UINT Count)
{
    HC_FX_TYPE Out;

    Out.Class = HC_FX_CLASS_OBJECT;
    Out.Name = Name;
    Out.Desc = Kind;
    Out.Elements = Count;
    return Intern(Out);
}

VOID
HcFxBuilder::ConvertAnnotations(
    _In_opt_ const HC_FX_ANNOTATIONS* Source,
    _Out_ std::vector<HC_FX_OUT_ANNOTATION>& Out)
{
    Out.clear();
    if (Source == nullptr)
        return;

    for (const HC_FX_ANNOTATION& Annotation : *Source)
    {
        HC_FX_OUT_ANNOTATION Item;
        UINT Offset = 0;

        Item.Name = Annotation.Name;
        Item.Type = ConvertType(Annotation.Type, Annotation.Location, &Offset, FALSE);
        if (Item.Type == nullptr)
            continue;
        Item.Strings = Annotation.Strings;
        for (const HC_SCALAR& Value : Annotation.Values)
            Item.Values.push_back(Value.Uint);
        Out.push_back(Item);
    }
}

/* Numeric variables of one cbuffer or tbuffer */
VOID
HcFxBuilder::AddBuffer(
    _In_ const HC_BUFFER* Buffer,
    _In_ BOOL Shared)
{
    HC_FX_CBUFFER Out;

    Out.Name = Buffer->Name;
    Out.Size = Buffer->Size;
    Out.Flags = Buffer->Texture ? 1 : 0;
    Out.Bind = Buffer->Binding.HasRegister ? Buffer->Binding.Index : MAXUINT;
    if (Program.Effect != nullptr)
    {
        auto Found = Program.Effect->Annotations.find(Buffer);

        if (Found != Program.Effect->Annotations.end())
            ConvertAnnotations(&Found->second, Out.Annotations);
    }

    for (const HC_VARIABLE* Variable : Buffer->Variables)
    {
        HC_FX_VAR Var;
        UINT Offset = Variable->Offset;

        if (Variable->Storage & HC_STORE_SHARED)
        {
            Diag.Error(&Variable->Location, 0, "Numeric variables ('%s') can't be shared; share the containing cbuffer instead",
                       Variable->Name.c_str());
            Failed = TRUE;
            return;
        }

        Var.Name = Variable->Name;
        Var.Order = Variable->Order;
        Var.Semantic = Variable->Semantic.Text;
        Var.Type = ConvertType(Variable->Type, Variable->Location, &Offset, FALSE);
        if (Var.Type == nullptr)
            continue;
        Var.Offset = Variable->Offset;
        Var.Flags = Variable->Binding.HasPackOffset ? 4 : 0;
        if (Variable->HasDefault)
        {
            Var.HasDefault = TRUE;
            for (const HC_SCALAR& Value : Variable->Constant)
                Var.Default.push_back(Value.Uint);
        }
        if (Program.Effect != nullptr)
        {
            auto Annotations = Program.Effect->Annotations.find(Variable);

            if (Annotations != Program.Effect->Annotations.end())
                ConvertAnnotations(&Annotations->second, Var.Annotations);
        }
        Out.Variables.push_back(Var);
    }

    /* Buffers with neither variables nor annotations are dropped */
    if (Out.Variables.empty() && Out.Annotations.empty())
        return;

    (Shared ? SharedBuffers : Buffers).push_back(Out);
}

/* Effect types the effect compiler does not keep */
static BOOL
HcFxSkipped(
    _In_ const HC_VARIABLE* Variable)
{
    return (Variable->Storage & (HC_STORE_STATIC | HC_STORE_GROUPSHARED)) != 0 || Variable->Kind != HcVarGlobal;
}

BOOL
HcFxBuilder::Build(VOID)
{
    HC_FX_SOURCE Empty;
    HC_FX_SOURCE& Source = Program.Effect != nullptr ? *Program.Effect : Empty;
    std::vector<std::pair<UINT, const VOID*>> Order;

    for (const HC_BUFFER* Buffer : Program.Buffers)
    {
        BOOL Shared = std::find(Source.SharedBuffers.begin(), Source.SharedBuffers.end(), Buffer) !=
                      Source.SharedBuffers.end();

        AddBuffer(Buffer, Shared && Child);
        if (Failed)
            return FALSE;
    }

    /* Objects in declaration order, HLSL objects and effect objects interleaved */
    for (const HC_VARIABLE* Variable : Program.Globals)
    {
        const HC_TYPE* Leaf = HcFxElementType(Variable->Type);

        if (HcFxSkipped(Variable) || (Leaf->Shape != HcShapeObject && Leaf->Shape != HcShapeString))
            continue;
        Order.push_back({ Variable->Order, Variable });
    }
    for (const HC_FX_OBJECT_DECL& Decl : Source.Objects)
        Order.push_back({ Decl.Order, &Decl });
    std::stable_sort(Order.begin(), Order.end(), [](const auto& A, const auto& B) { return A.first < B.first; });

    for (const auto& Entry : Order)
    {
        BOOL Ok;

        if (std::find_if(Source.Objects.begin(), Source.Objects.end(),
                         [&](const HC_FX_OBJECT_DECL& Decl) { return &Decl == Entry.second; }) != Source.Objects.end())
            Ok = AddEffectObject(*(const HC_FX_OBJECT_DECL*)Entry.second);
        else
            Ok = AddObject((const HC_VARIABLE*)Entry.second);
        if (!Ok || Failed)
            return FALSE;
    }

    for (const HC_FX_GROUP& Group : Source.Groups)
    {
        if (!AddGroup(Group))
            return FALSE;
    }

    return !Failed;
}

BOOL
HcFxBuilder::AddObject(
    _In_ const HC_VARIABLE* Variable)
{
    HC_FX_VAR Var;
    UINT Offset = 0;
    UINT Count;
    const HC_FX_SOURCE* Source = Program.Effect.get();

    if (Source != nullptr &&
        std::find(Source->BufferObjects.begin(), Source->BufferObjects.end(), Variable) != Source->BufferObjects.end())
    {
        Diag.Error(&Variable->Location, 0, "Only numeric variables ('%s') can be added to a cbuffer", Variable->Name.c_str());
        Failed = TRUE;
        return FALSE;
    }

    Var.Name = Variable->Name;
    Var.Order = Variable->Order;
    Var.Semantic = Variable->Semantic.Text;
    Var.Type = ConvertType(Variable->Type, Variable->Location, &Offset, FALSE);
    if (Var.Type == nullptr)
        return !Failed;
    /* Registers of objects are left to the shaders, the record keeps none */
    Var.Bind = MAXUINT;
    Var.Shared = (Variable->Storage & HC_STORE_SHARED) != 0 && Child;
    Count = Var.Type->Elements != 0 ? Var.Type->Elements : 1;

    if (Source != nullptr)
    {
        auto Annotations = Source->Annotations.find(Variable);
        auto Strings = Source->Strings.find(Variable);
        auto Blocks = Source->Blocks.find(Variable);

        if (Annotations != Source->Annotations.end())
            ConvertAnnotations(&Annotations->second, Var.Annotations);
        if (Strings != Source->Strings.end())
            Var.Strings = Strings->second;
        if (Blocks != Source->Blocks.end())
        {
            for (const HC_FX_BLOCK& Block : Blocks->second)
            {
                Var.Blocks.emplace_back();
                if (!CompileBlock(Block, HcFxBlockSampler, Var.Blocks.back()))
                    return FALSE;
            }
        }
    }

    if (Var.Type->Desc == HC_FX_SAMPLER)
        Var.Blocks.resize(Count);
    if (Var.Type->Desc == HC_FX_STRING)
        Var.Strings.resize(Count);

    (Var.Shared ? SharedObjects : Objects).push_back(Var);
    return TRUE;
}

BOOL
HcFxBuilder::AddEffectObject(
    _In_ const HC_FX_OBJECT_DECL& Decl)
{
    HC_FX_VAR Var;
    UINT Count = Decl.Array ? Decl.Count : 1;
    UINT Kind;
    PCSTR Name;
    HC_FX_BLOCK_KIND Block = HcFxBlockPass;

    switch (Decl.Object)
    {
        case HcFxObjectBlend:
            Kind = HC_FX_BLEND;
            Name = "BlendState";
            Block = HcFxBlockBlend;
            break;
        case HcFxObjectDepthStencil:
            Kind = HC_FX_DEPTH_STENCIL;
            Name = "DepthStencilState";
            Block = HcFxBlockDepthStencil;
            break;
        case HcFxObjectRasterizer:
            Kind = HC_FX_RASTERIZER;
            Name = "RasterizerState";
            Block = HcFxBlockRasterizer;
            break;
        case HcFxObjectVertexShader:
            Kind = HC_FX_VERTEX_SHADER;
            Name = "VertexShader";
            break;
        case HcFxObjectPixelShader:
            Kind = HC_FX_PIXEL_SHADER;
            Name = "PixelShader";
            break;
        case HcFxObjectGeometryShader:
            Kind = HC_FX_GEOMETRY_SHADER;
            Name = "GeometryShader";
            break;
        case HcFxObjectComputeShader:
            Kind = HC_FX_COMPUTE_SHADER;
            Name = "ComputeShader";
            break;
        case HcFxObjectHullShader:
            Kind = HC_FX_HULL_SHADER;
            Name = "HullShader";
            break;
        case HcFxObjectDomainShader:
            Kind = HC_FX_DOMAIN_SHADER;
            Name = "DomainShader";
            break;
        case HcFxObjectRenderTargetView:
            Kind = HC_FX_RENDER_TARGET_VIEW;
            Name = "RenderTargetView";
            break;
        default:
            Kind = HC_FX_DEPTH_STENCIL_VIEW;
            Name = "DepthStencilView";
            break;
    }

    /* Shader model 5 only shader kinds are dropped by the older targets */
    if (!Fx5 && (Kind == HC_FX_COMPUTE_SHADER || Kind == HC_FX_HULL_SHADER || Kind == HC_FX_DOMAIN_SHADER))
        return TRUE;

    Var.Name = Decl.Name;
    Var.Order = Decl.Order;
    Var.Semantic = Decl.Semantic.Text;
    Var.Bind = MAXUINT;
    Var.Shared = (Decl.Storage & HC_STORE_SHARED) != 0 && Child;
    ConvertAnnotations(&Decl.Annotations, Var.Annotations);

    if (Block != HcFxBlockPass)
    {
        for (const HC_FX_BLOCK& Assigns : Decl.Blocks)
        {
            Var.Blocks.emplace_back();
            if (!CompileBlock(Assigns, Block, Var.Blocks.back()))
                return FALSE;
        }
        Var.Blocks.resize(Count);
    }
    else if (Kind != HC_FX_RENDER_TARGET_VIEW && Kind != HC_FX_DEPTH_STENCIL_VIEW)
    {
        Var.Initialized = (UINT)Decl.Shaders.size();
        Var.Shaders.resize(Count);
        for (UINT Index = 0; Index < Decl.Shaders.size() && Index < Count; Index++)
        {
            DeclLocation = Decl.Location;
            if (!CompileShaderValue(Decl.Shaders[Index], Kind, Var.Shaders[Index]))
                return FALSE;
            if (Var.Shaders[Index].Streams)
                Kind = HC_FX_GEOMETRY_SHADER_5;
            else if (Var.Shaders[Index].StreamOut && Kind != HC_FX_GEOMETRY_SHADER_5)
                Kind = HC_FX_GEOMETRY_SHADER_SO;
        }
    }

    Var.Type = ObjectType(Kind, Name, Decl.Array ? Decl.Count : 0);
    (Var.Shared ? SharedObjects : Objects).push_back(Var);
    return TRUE;
}

/* Converts a folded scalar between HLSL component types */
static HC_SCALAR
HcFxConvertScalar(
    _In_ HC_SCALAR In,
    _In_ HC_BASE From,
    _In_ HC_BASE To)
{
    HC_SCALAR Out;
    BOOL FromFloat = HcIsFloatBase(From);

    if (HcIsFloatBase(To))
        Out.Float = FromFloat ? In.Float : From == HcBaseUint ? (float)In.Uint : (float)In.Int;
    else if (To == HcBaseBool)
        Out.Uint = (FromFloat ? In.Float != 0.0f : In.Uint != 0) ? 1 : 0;
    else if (To == HcBaseUint)
        Out.Uint = FromFloat ? (UINT)In.Float : In.Uint;
    else
        Out.Int = FromFloat ? (INT)In.Float : In.Int;
    return Out;
}

/* Finds the entry point and compiles it for the profile a compile value names */
BOOL
HcFxBuilder::CompileShaderValue(
    _In_ const HC_FX_VALUE* Value,
    _In_ UINT Kind,
    _Out_ HC_FX_SHADER& Shader)
{
    const HC_FX_VALUE* Compile = Value;
    HC_TARGET Target;
    HC_FUNCTION* Entry = nullptr;
    ID3DBlob* Blob = nullptr;
    std::map<const HC_VARIABLE*, std::vector<HC_SCALAR>> Uniforms;
    HRESULT hr;

    Shader = HC_FX_SHADER();
    if (Value->Kind == HcFxValueName && Value->Name == "NULL")
        return TRUE;
    if (Value->Kind == HcFxValueNumber && Value->Number.Uint == 0)
        return TRUE;

    if (Value->Kind == HcFxValueStreamOut)
    {
        if ((Value->Args.size() != 2 && (Value->Args.size() != 6 || !Fx5)) || Value->Args[0]->Kind != HcFxValueCompile)
        {
            Diag.Error(&Value->Location, 0, "Invalid StreamOut decl");
            Failed = TRUE;
            return FALSE;
        }
        Compile = Value->Args[0];
        Shader.StreamOut = TRUE;

        /* Four declarations and the rasterized stream in the fx_5_0 form */
        for (size_t Index = 1; Index < Value->Args.size() && Index <= 4; Index++)
        {
            const HC_FX_VALUE* Decl = Value->Args[Index];

            if (Decl->Kind == HcFxValueString)
            {
                Shader.Decls[Index - 1] = Decl->Text;
                Shader.HasDecl[Index - 1] = TRUE;
            }
            else if (Decl->Kind != HcFxValueName || Decl->Name != "NULL")
            {
                Diag.Error(&Decl->Location, 0, "StreamOut declarations must be a literal string");
                Failed = TRUE;
                return FALSE;
            }
        }
        Shader.Decl = Shader.Decls[0];
        if (Value->Args.size() == 6)
        {
            const HC_FX_VALUE* Stream = Value->Args[5];

            if (Stream->Kind == HcFxValueUnary && Stream->Op == "-" && Stream->Args[0]->Kind == HcFxValueNumber)
                Shader.Stream = (UINT)-(INT)Stream->Args[0]->Number.Uint;
            else if (Stream->Kind == HcFxValueNumber)
                Shader.Stream = Stream->Number.Uint;
            else
            {
                Diag.Error(&Stream->Location, 0, "StreamOut rasterization stream index must be a literal");
                Failed = TRUE;
                return FALSE;
            }
            Shader.Streams = 4;
        }
    }

    if (Compile->Kind != HcFxValueCompile)
    {
        Diag.Error(&Value->Location, 0, "Illegal initializer");
        Failed = TRUE;
        return FALSE;
    }

    if (!HcParseShaderTarget(Compile->Name.c_str(), &Target))
    {
        Diag.Error(&Compile->Location, 3041, "unsupported compiler target '%s'", Compile->Name.c_str());
        Failed = TRUE;
        return FALSE;
    }
    /* A shader variable takes only shaders of its own stage, a geometry shader also a vertex shader with stream out */
    if (Kind != 0)
    {
        static const struct
        {
            UINT Kind;
            CHAR Stage;
            PCSTR Name;
        } Stages[] = {
            { HC_FX_VERTEX_SHADER, 'v', "VertexShader" }, { HC_FX_PIXEL_SHADER, 'p', "PixelShader" },
            { HC_FX_GEOMETRY_SHADER, 'g', "GeometryShader" }, { HC_FX_COMPUTE_SHADER, 'c', "ComputeShader" },
            { HC_FX_HULL_SHADER, 'h', "HullShader" }, { HC_FX_DOMAIN_SHADER, 'd', "DomainShader" },
        };
        PCSTR Wanted = nullptr;
        PCSTR Given = nullptr;

        for (const auto& Stage : Stages)
        {
            if (Stage.Kind == Kind || (Kind == HC_FX_GEOMETRY_SHADER_SO && Stage.Kind == HC_FX_GEOMETRY_SHADER))
                Wanted = Stage.Name;
            if (Stage.Stage == Target.Stage)
                Given = Stage.Name;
        }
        if (Wanted != nullptr && Given != nullptr && Wanted != Given && !(Shader.StreamOut && Target.Stage == 'v'))
        {
            HC_LOCATION Where = DeclLocation;

            Where.EndLine = Value->Location.EndLine;
            Where.EndColumn = Value->Location.EndColumn;
            Diag.Error(&Where, 3017, "cannot implicitly convert from 'const %s' to 'const %s'", Given, Wanted);
            Failed = TRUE;
            return FALSE;
        }
    }

    if (!Fx5 && Target.Major >= 5)
    {
        Diag.Error(&Compile->Location, 0, "Shader model %s is not allowed in D3D10 techniques", Compile->Name.c_str());
        Failed = TRUE;
        return FALSE;
    }

    for (HC_FUNCTION* Function : Program.Functions)
    {
        size_t Uniform = 0;

        if (Function->Name != Compile->Entry || !Function->Defined)
            continue;
        for (const HC_VARIABLE* Parameter : Function->Parameters)
            Uniform += (Parameter->Storage & HC_STORE_UNIFORM) != 0;
        if (Uniform == Compile->CallArgs.size())
        {
            Entry = Function;
            break;
        }
    }
    if (Entry == nullptr)
    {
        Diag.Error(&Compile->Location, 3013, "'%s': no matching %u parameter function", Compile->Entry.c_str(),
                   (UINT)Compile->CallArgs.size());
        Failed = TRUE;
        return FALSE;
    }

    /* The call arguments give the uniform parameters their values, in order */
    for (const HC_VARIABLE* Parameter : Entry->Parameters)
    {
        size_t Arg = Uniforms.size();
        std::vector<HC_SCALAR> Values;
        UINT Count = HcComponentCount(Parameter->Type);

        if ((Parameter->Storage & HC_STORE_UNIFORM) == 0)
            continue;
        if (!Compile->ArgConstant[Arg])
        {
            Diag.Error(&Compile->CallArgs[Arg]->Location, 3011, "value cannot be used as a uniform input");
            Failed = TRUE;
            return FALSE;
        }
        for (UINT Index = 0; Index < Count; Index++)
        {
            const std::vector<HC_SCALAR>& Given = Compile->ArgValues[Arg];
            HC_SCALAR In = Given.empty() ? HC_SCALAR() : Given[Given.size() == 1 ? 0 : std::min<size_t>(Index, Given.size() - 1)];

            Values.push_back(HcFxConvertScalar(In, Compile->CallArgs[Arg]->Type->Base, HcFxElementType(Parameter->Type)->Base));
        }
        Uniforms[Parameter] = Values;
    }

    Target.Flags1 = Flags1;
    Target.Flags2 = 0;
    Target.Uniforms = &Uniforms;
    hr = HcBuildShader(Pp, Program, Entry, Target, Diag, &Blob);
    if (FAILED(hr))
    {
        Diag.Error(&Compile->Location, 0, Kind != 0 ? "There was an error compiling HLSL shader variable"
                                                    : "There was an error compiling expression");
        Failed = TRUE;
        return FALSE;
    }

    Shader.Present = TRUE;
    Shader.Code.assign((const BYTE*)Blob->GetBufferPointer(), (const BYTE*)Blob->GetBufferPointer() + Blob->GetBufferSize());
    Blob->Release();
    return TRUE;
}

BOOL
HcFxBuilder::AddGroup(
    _In_ const HC_FX_GROUP& Group)
{
    HC_FX_OUT_GROUP Out;

    Out.Name = Group.Name;
    ConvertAnnotations(&Group.Annotations, Out.Annotations);

    for (const HC_FX_TECHNIQUE& Technique : Group.Techniques)
    {
        HC_FX_OUT_TECHNIQUE Tech;

        /* technique is fx_2_0 only, technique11 needs fx_5_0 */
        if (Technique.Version == 9 || (Technique.Version == 11 && !Fx5))
            continue;

        Tech.Name = Technique.Name;
        VisibleOrder = Technique.Order;
        for (size_t Index = 0; Index < Technique.Passes.size(); Index++)
        {
            for (size_t Earlier = 0; Earlier < Index; Earlier++)
            {
                if (!Technique.Passes[Index].Name.empty() && Technique.Passes[Index].Name == Technique.Passes[Earlier].Name)
                {
                    Diag.Error(nullptr, 0, "Redefinition of pass \"%s\"", Technique.Passes[Index].Name.c_str());
                    Failed = TRUE;
                    return FALSE;
                }
            }
        }
        ConvertAnnotations(&Technique.Annotations, Tech.Annotations);
        for (const HC_FX_PASS& Pass : Technique.Passes)
        {
            HC_FX_OUT_PASS OutPass;

            OutPass.Name = Pass.Name;
            ConvertAnnotations(&Pass.Annotations, OutPass.Annotations);
            if (!CompileBlock(Pass.Assigns, HcFxBlockPass, OutPass.Assigns))
                return FALSE;
            if (!CheckLinkage(Technique.Name.empty() ? "(null)" : Technique.Name, Pass.Name, OutPass.Assigns))
                return FALSE;
            Tech.Passes.push_back(OutPass);
        }
        Out.Techniques.push_back(Tech);
    }
    VisibleOrder = MAXUINT;

    /* Groups only exist in fx_5_0; earlier targets keep the techniques in one list */
    if (Fx5 || Groups.empty())
        Groups.push_back(Out);
    else
        Groups[0].Techniques.insert(Groups[0].Techniques.end(), Out.Techniques.begin(), Out.Techniques.end());
    return TRUE;
}

HRESULT
HcCompileEffect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_z_ LPCSTR pTarget,
    _In_ UINT Flags1,
    _In_ UINT Flags2,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;
    HcPreprocessor Pp(Diag);
    HC_PREPROCESS_INPUT Input;
    HcProgram Program;
    ID3DBlob* Blob = nullptr;
    std::string SourceName = HcCompileSourceName(pSrcData, pSourceName);
    UINT Version = strcmp(pTarget, "fx_5_0") == 0 ? 50 : strcmp(pTarget, "fx_4_1") == 0 ? 41 : 40;
    HRESULT hr;

    /* D3D9 effects use a binary of their own that is not written yet */
    if (strcmp(pTarget, "fx_2_0") == 0)
    {
        Diag.Error(nullptr, 3506, "compiler target '%s' is not supported yet", pTarget);
        if (ppErrorMsgs != nullptr)
            Diag.ToBlob(ppErrorMsgs);
        return E_NOTIMPL;
    }

    /* Effects keep warnings as warnings, D3DCOMPILE_WARNINGS_ARE_ERRORS has no effect on them */
    Diag.Warning(nullptr, 4717, "Effects deprecated for D3DCompiler_47");

    Input.Source = pSrcData;
    Input.SourceSize = SrcDataSize;
    Input.SourceName = SourceName.c_str();
    Input.Defines = pDefines;
    Input.Include = pInclude;
    Input.Flags1 = Flags1;

    Program.Options.Flags1 = Flags1;
    Program.Options.Major = Version == 50 ? 5 : 4;
    Program.Options.Minor = Version == 41 ? 1 : 0;
    Program.Options.Stage = 'e';

    hr = Pp.Initialize(Input);
    if (SUCCEEDED(hr))
    {
        BOOL Ok = HcParseProgram(Pp, Diag, Program);

        Pp.Finish();
        if (!Ok || Diag.GetRealErrorCount() != 0)
            hr = E_FAIL;
    }

    if (SUCCEEDED(hr))
    {
        HcFxBuilder Builder(Diag, Pp, Program, Version, Flags1, Flags2);

        if (!Builder.Build())
            hr = FAILED(Builder.Result) ? Builder.Result : E_FAIL;
        else
            hr = Builder.Write(&Blob);
    }

    if (SUCCEEDED(hr) && ppCode != nullptr)
    {
        *ppCode = Blob;
        Blob = nullptr;
    }
    if (Blob != nullptr)
        Blob->Release();

    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);
    return hr;
}
