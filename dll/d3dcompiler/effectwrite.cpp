/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect binary writer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effectgen.hpp"

std::string
HcFxNumericName(
    _In_ UINT Base,
    _In_ UINT Layout,
    _In_ UINT Rows,
    _In_ UINT Columns)
{
    static const PCSTR Bases[] = { "", "float", "int", "uint", "bool" };
    std::string Name = Base < ARRAYSIZE(Bases) ? Bases[Base] : "";

    if (Layout == 2)
        Name += (CHAR)('0' + Columns);
    else if (Layout == 3)
        Name += HcFormat("%ux%u", Rows, Columns);
    return Name;
}

UINT
HcFxObjectKind(
    _In_ HC_OBJECT Object,
    _In_ BOOL Fx5,
    _Out_ PCSTR* Name)
{
    static const struct
    {
        HC_OBJECT Object;
        UINT Kind;
        PCSTR Name;
        BOOL Fx5Only;
    } Kinds[] = {
        { HcObjectSampler, HC_FX_SAMPLER, "SamplerState", FALSE },
        { HcObjectSamplerComparison, HC_FX_SAMPLER, "SamplerComparisonState", FALSE },
        { HcObjectTexture, HC_FX_TEXTURE, "texture", FALSE },
        { HcObjectTexture1D, HC_FX_TEXTURE_1D, "Texture1D", FALSE },
        { HcObjectTexture1DArray, HC_FX_TEXTURE_1D_ARRAY, "Texture1DArray", FALSE },
        { HcObjectTexture2D, HC_FX_TEXTURE_2D, "Texture2D", FALSE },
        { HcObjectTexture2DArray, HC_FX_TEXTURE_2D_ARRAY, "Texture2DArray", FALSE },
        { HcObjectTexture2DMS, HC_FX_TEXTURE_2D_MS, "Texture2DMS", FALSE },
        { HcObjectTexture2DMSArray, HC_FX_TEXTURE_2D_MS_ARRAY, "Texture2DMSArray", FALSE },
        { HcObjectTexture3D, HC_FX_TEXTURE_3D, "Texture3D", FALSE },
        { HcObjectTextureCube, HC_FX_TEXTURE_CUBE, "TextureCube", FALSE },
        { HcObjectTextureCubeArray, HC_FX_TEXTURE_CUBE_ARRAY, "TextureCubeArray", FALSE },
        { HcObjectBuffer, HC_FX_BUFFER, "Buffer", FALSE },
        { HcObjectStructuredBuffer, HC_FX_STRUCTURED_BUFFER, "StructuredBuffer", TRUE },
        { HcObjectByteAddressBuffer, HC_FX_BYTE_ADDRESS_BUFFER, "ByteAddressBuffer", TRUE },
        { HcObjectRWTexture1D, HC_FX_RW_TEXTURE_1D, "RWTexture1D", TRUE },
        { HcObjectRWTexture1DArray, HC_FX_RW_TEXTURE_1D_ARRAY, "RWTexture1DArray", TRUE },
        { HcObjectRWTexture2D, HC_FX_RW_TEXTURE_2D, "RWTexture2D", TRUE },
        { HcObjectRWTexture2DArray, HC_FX_RW_TEXTURE_2D_ARRAY, "RWTexture2DArray", TRUE },
        { HcObjectRWTexture3D, HC_FX_RW_TEXTURE_3D, "RWTexture3D", TRUE },
        { HcObjectRWBuffer, HC_FX_RW_BUFFER, "RWBuffer", TRUE },
        { HcObjectRWByteAddressBuffer, HC_FX_RW_BYTE_ADDRESS_BUFFER, "RWByteAddressBuffer", TRUE },
        { HcObjectRWStructuredBuffer, HC_FX_RW_STRUCTURED_BUFFER, "RWStructuredBuffer", TRUE },
        { HcObjectAppendStructuredBuffer, HC_FX_APPEND_STRUCTURED_BUFFER, "AppendStructuredBuffer", TRUE },
        { HcObjectConsumeStructuredBuffer, HC_FX_CONSUME_STRUCTURED_BUFFER, "ConsumeStructuredBuffer", TRUE },
    };

    *Name = nullptr;
    for (const auto& Entry : Kinds)
    {
        if (Entry.Object == Object && (Fx5 || !Entry.Fx5Only))
        {
            *Name = Entry.Name;
            return Entry.Kind;
        }
    }
    return 0;
}

/* The two halves of the binary: pooled strings, types and data, then the records that point into them */
class HcFxWriter
{
public:
    explicit HcFxWriter(_In_ BOOL IsFx5) : Fx5(IsFx5) { Unstructured.resize(4); }

    UINT Data(_In_reads_bytes_(Size) const VOID* Bytes, _In_ UINT Size);
    UINT Block(_In_ const std::vector<BYTE>& Bytes);
    UINT String(_In_ const std::string& Text, _In_ BOOL Present);
    UINT Name(_In_ const std::string& Text) { return String(Text, !Text.empty()); }
    UINT Type(_In_ const HC_FX_TYPE* Type);
    UINT Values(_In_ const std::vector<UINT>& Values);
    VOID Put(_In_ UINT Value);
    VOID Annotations(_In_ const HC_FX_OUT_ANNOTATIONS& List);
    VOID Assign(_In_ const HC_FX_OUT_ASSIGN& Assign);
    UINT Shader5(_In_opt_ const HC_FX_SHADER* Shader, _In_ BOOL Inline);

    BOOL Fx5;
    std::vector<BYTE> Unstructured;
    std::vector<BYTE> Structured;

private:
    std::map<std::string, UINT> Strings;
    std::map<std::vector<BYTE>, UINT> TypeRecords;
};

UINT
HcFxWriter::Data(
    _In_reads_bytes_(Size) const VOID* Bytes,
    _In_ UINT Size)
{
    UINT Offset = (UINT)Unstructured.size();

    Unstructured.insert(Unstructured.end(), (const BYTE*)Bytes, (const BYTE*)Bytes + Size);
    return Offset;
}

UINT
HcFxWriter::Block(
    _In_ const std::vector<BYTE>& Bytes)
{
    UINT Size = (UINT)Bytes.size();
    UINT Offset = Data(&Size, sizeof(Size));

    Data(Bytes.data(), Size);
    return Offset;
}

UINT
HcFxWriter::String(
    _In_ const std::string& Text,
    _In_ BOOL Present)
{
    auto Found = Strings.find(Text);
    UINT Offset;

    if (!Present)
        return 0;
    if (Found != Strings.end())
        return Found->second;

    Offset = Data(Text.c_str(), (UINT)Text.size() + 1);
    Strings[Text] = Offset;
    return Offset;
}

UINT
HcFxWriter::Values(
    _In_ const std::vector<UINT>& Values)
{
    if (Values.empty())
        return 0;
    return Data(Values.data(), (UINT)(Values.size() * sizeof(UINT)));
}

VOID
HcFxWriter::Put(
    _In_ UINT Value)
{
    Structured.insert(Structured.end(), (const BYTE*)&Value, (const BYTE*)&Value + sizeof(Value));
}

/* Types are pooled by their record, so equal types share one */
UINT
HcFxWriter::Type(
    _In_ const HC_FX_TYPE* Type)
{
    std::vector<UINT> Record;
    std::vector<BYTE> Bytes;
    UINT Offset;

    Record.push_back(Name(Type->Name));
    Record.push_back(Type->Class);
    Record.push_back(Type->Elements);
    Record.push_back(Type->Size);
    Record.push_back(Type->Stride);
    Record.push_back(Type->Packed);

    if (Type->Class == HC_FX_CLASS_NUMERIC || Type->Class == HC_FX_CLASS_OBJECT)
    {
        Record.push_back(Type->Desc);
    }
    else if (Type->Class == HC_FX_CLASS_STRUCT)
    {
        std::vector<UINT> Members;

        for (const HC_FX_MEMBER& Member : Type->Members)
        {
            Members.push_back(Name(Member.Name));
            Members.push_back(Name(Member.Semantic));
            Members.push_back(Member.Offset);
            Members.push_back(this->Type(Member.Type));
        }
        Record.push_back((UINT)Type->Members.size());
        Record.insert(Record.end(), Members.begin(), Members.end());
        if (Fx5)
        {
            /* No base class and no interfaces */
            Record.push_back(0);
            Record.push_back(0);
        }
    }

    Bytes.assign((const BYTE*)Record.data(), (const BYTE*)Record.data() + Record.size() * sizeof(UINT));
    auto Found = TypeRecords.find(Bytes);
    if (Found != TypeRecords.end())
        return Found->second;

    Offset = Data(Bytes.data(), (UINT)Bytes.size());
    TypeRecords[Bytes] = Offset;
    return Offset;
}

VOID
HcFxWriter::Annotations(
    _In_ const HC_FX_OUT_ANNOTATIONS& List)
{
    Put((UINT)List.size());
    for (const HC_FX_OUT_ANNOTATION& Annotation : List)
    {
        UINT TypeOffset = Type(Annotation.Type);
        UINT NameOffset = Name(Annotation.Name);

        Put(NameOffset);
        Put(TypeOffset);
        if (Annotation.Type->Class == HC_FX_CLASS_OBJECT)
        {
            UINT Count = Annotation.Type->Elements != 0 ? Annotation.Type->Elements : 1;

            for (UINT Index = 0; Index < Count; Index++)
                Put(Index < Annotation.Strings.size() ? String(Annotation.Strings[Index], TRUE) : 0);
        }
        else
        {
            Put(Values(Annotation.Values));
        }
    }
}

/* Shader record of fx_5_0: code, four stream out declarations, stream counts and interface bindings */
UINT
HcFxWriter::Shader5(
    _In_opt_ const HC_FX_SHADER* Shader,
    _In_ BOOL Inline)
{
    UINT Record[9] = {};

    if (Shader != nullptr && Shader->Present)
    {
        Record[0] = Block(Shader->Code);
        for (UINT Index = 0; Index < 4; Index++)
            Record[1 + Index] = String(Shader->Decls[Index], Shader->HasDecl[Index]);
        Record[5] = Shader->Streams;
        Record[6] = Shader->Stream;
    }

    if (Inline)
        return Data(Record, sizeof(Record));
    for (UINT Value : Record)
        Put(Value);
    return 0;
}

VOID
HcFxWriter::Assign(
    _In_ const HC_FX_OUT_ASSIGN& Assign)
{
    UINT Offset = 0;

    switch (Assign.Rhs)
    {
        case HC_FX_RHS_CONSTANT:
        {
            std::vector<UINT> Pairs;

            Pairs.push_back((UINT)Assign.Constants.size());
            for (const auto& Constant : Assign.Constants)
            {
                Pairs.push_back(Constant.first);
                Pairs.push_back(Constant.second);
            }
            Offset = Values(Pairs);
            break;
        }

        case HC_FX_RHS_VARIABLE:
            Offset = Name(Assign.Name);
            break;

        case HC_FX_RHS_CONSTANT_INDEX:
        {
            UINT Pair[2];

            Pair[0] = Name(Assign.Name);
            Pair[1] = Assign.ConstantIndex;
            Offset = Data(Pair, sizeof(Pair));
            break;
        }

        case HC_FX_RHS_VARIABLE_INDEX:
        {
            UINT Pair[2];

            Pair[0] = Name(Assign.Name);
            Pair[1] = Name(Assign.IndexName);
            Offset = Data(Pair, sizeof(Pair));
            break;
        }

        case HC_FX_RHS_INLINE_SHADER:
        {
            UINT Pair[2];

            Pair[0] = Block(Assign.Shader.Code);
            Pair[1] = String(Assign.Shader.Decl, Assign.Shader.StreamOut);
            Offset = Data(Pair, sizeof(Pair));
            break;
        }

        case HC_FX_RHS_EXPRESSION_INDEX:
        {
            UINT Pair[2];

            Pair[1] = Block(Assign.Expression);
            Pair[0] = Name(Assign.Name);
            Offset = Data(Pair, sizeof(Pair));
            break;
        }

        case HC_FX_RHS_INLINE_SHADER_5:
            Offset = Shader5(&Assign.Shader, TRUE);
            break;

        default:
            break;
    }

    Put(Assign.State);
    Put(Assign.Index);
    Put(Assign.Rhs);
    Put(Offset);
}

HRESULT
HcFxBuilder::Write(
    _Outptr_ ID3DBlob** Blob)
{
    HcFxWriter Out(Fx5);
    UINT Header[24] = {};
    UINT HeaderSize = Fx5 ? 24 : 19;
    std::vector<BYTE> Binary;
    UINT Techniques = 0;

    *Blob = nullptr;
    Header[0] = Tag;

    for (const HC_FX_CBUFFER& Buffer : Buffers)
    {
        Out.Put(Out.Name(Buffer.Name));
        Out.Put((Buffer.Size + 15) & ~15u);
        Out.Put(Buffer.Flags);
        Out.Put((UINT)Buffer.Variables.size());
        Out.Put(Buffer.Bind);
        Out.Annotations(Buffer.Annotations);

        for (const HC_FX_VAR& Var : Buffer.Variables)
        {
            UINT TypeOffset = Out.Type(Var.Type);
            UINT NameOffset = Out.Name(Var.Name);
            UINT SemanticOffset = Out.Name(Var.Semantic);
            UINT DefaultOffset = Var.HasDefault ? Out.Values(Var.Default) : 0;

            Out.Put(NameOffset);
            Out.Put(TypeOffset);
            Out.Put(SemanticOffset);
            Out.Put(Var.Offset);
            Out.Put(DefaultOffset);
            Out.Put(Var.Flags);
            Out.Annotations(Var.Annotations);
            Header[2]++;
        }
        Header[1]++;
    }

    for (const HC_FX_VAR& Var : Objects)
    {
        UINT TypeOffset = Out.Type(Var.Type);
        UINT NameOffset = Out.Name(Var.Name);
        UINT SemanticOffset = Out.Name(Var.Semantic);
        UINT Kind = Var.Type->Desc;
        UINT Count = Var.Type->Elements != 0 ? Var.Type->Elements : 1;

        Out.Put(NameOffset);
        Out.Put(TypeOffset);
        Out.Put(SemanticOffset);
        Out.Put(Var.Bind);
        Header[3]++;

        if (Kind == HC_FX_BLEND || Kind == HC_FX_DEPTH_STENCIL || Kind == HC_FX_RASTERIZER || Kind == HC_FX_SAMPLER)
        {
            for (UINT Index = 0; Index < Count; Index++)
            {
                const HC_FX_OUT_BLOCK* Assigns = Index < Var.Blocks.size() ? &Var.Blocks[Index] : nullptr;

                Out.Put(Assigns != nullptr ? (UINT)Assigns->size() : 0);
                if (Assigns != nullptr)
                {
                    for (const HC_FX_OUT_ASSIGN& Assign : *Assigns)
                        Out.Assign(Assign);
                }
            }
        }
        else if (Kind == HC_FX_PIXEL_SHADER || Kind == HC_FX_VERTEX_SHADER || Kind == HC_FX_GEOMETRY_SHADER)
        {
            for (UINT Index = 0; Index < Count; Index++)
            {
                const HC_FX_SHADER* Shader = Index < Var.Shaders.size() ? &Var.Shaders[Index] : nullptr;

                Out.Put(Shader != nullptr && Shader->Present ? Out.Block(Shader->Code) : 0);
            }
        }
        else if (Kind == HC_FX_GEOMETRY_SHADER_SO)
        {
            for (UINT Index = 0; Index < Count; Index++)
            {
                const HC_FX_SHADER* Shader = Index < Var.Shaders.size() ? &Var.Shaders[Index] : nullptr;
                UINT Code = 0;
                UINT Decl = 0;

                if (Shader != nullptr && Shader->Present)
                {
                    Code = Out.Block(Shader->Code);
                    Decl = Out.String(Shader->Decl, Shader->StreamOut);
                }
                Out.Put(Code);
                Out.Put(Decl);
            }
        }
        else if (Kind >= HC_FX_PIXEL_SHADER_5 && Kind <= HC_FX_DOMAIN_SHADER)
        {
            for (UINT Index = 0; Index < Count; Index++)
                Out.Shader5(Index < Var.Shaders.size() ? &Var.Shaders[Index] : nullptr, FALSE);
        }
        else if (Kind == HC_FX_STRING)
        {
            for (UINT Index = 0; Index < Count; Index++)
                Out.Put(Index < Var.Strings.size() && Index < Var.Strings.size() ? Out.String(Var.Strings[Index], TRUE) : 0);
        }
        Out.Annotations(Var.Annotations);

        /* Per kind element counts of the header */
        switch (Kind)
        {
            case HC_FX_STRING:
                Header[9] += Count;
                break;
            case HC_FX_DEPTH_STENCIL:
                Header[11] += Count;
                break;
            case HC_FX_BLEND:
                Header[12] += Count;
                break;
            case HC_FX_RASTERIZER:
                Header[13] += Count;
                break;
            case HC_FX_SAMPLER:
                Header[14] += Count;
                break;
            case HC_FX_RENDER_TARGET_VIEW:
                Header[15] += Count;
                break;
            case HC_FX_DEPTH_STENCIL_VIEW:
                Header[16] += Count;
                break;
            case HC_FX_PIXEL_SHADER:
            case HC_FX_VERTEX_SHADER:
            case HC_FX_GEOMETRY_SHADER:
            case HC_FX_GEOMETRY_SHADER_SO:
                Header[17] += Count;
                break;
            default:
                if (Kind >= HC_FX_PIXEL_SHADER_5 && Kind <= HC_FX_DOMAIN_SHADER)
                    Header[17] += Count;
                else if ((Kind >= HC_FX_TEXTURE && Kind <= HC_FX_TEXTURE_CUBE) || Kind == HC_FX_BUFFER ||
                         Kind == HC_FX_TEXTURE_CUBE_ARRAY || Kind == HC_FX_BYTE_ADDRESS_BUFFER ||
                         Kind == HC_FX_STRUCTURED_BUFFER)
                    Header[10] += Count;
                else
                    Header[20] += Count;
                break;
        }
    }

    for (const HC_FX_CBUFFER& Buffer : SharedBuffers)
    {
        Out.Put(Out.Name(Buffer.Name));
        Out.Put((Buffer.Size + 15) & ~15u);
        Out.Put(Buffer.Flags);
        Out.Put((UINT)Buffer.Variables.size());
        Out.Put(Buffer.Bind);
        for (const HC_FX_VAR& Var : Buffer.Variables)
        {
            UINT TypeOffset = Out.Type(Var.Type);
            UINT NameOffset = Out.Name(Var.Name);
            UINT SemanticOffset = Out.Name(Var.Semantic);

            Out.Put(NameOffset);
            Out.Put(TypeOffset);
            Out.Put(SemanticOffset);
            Out.Put(Var.Offset);
            Out.Put(0);
            Out.Put(Var.Flags);
            Header[5]++;
        }
        Header[4]++;
    }

    for (const HC_FX_VAR& Var : SharedObjects)
    {
        UINT TypeOffset = Out.Type(Var.Type);
        UINT NameOffset = Out.Name(Var.Name);
        UINT SemanticOffset = Out.Name(Var.Semantic);

        Out.Put(NameOffset);
        Out.Put(TypeOffset);
        Out.Put(SemanticOffset);
        Out.Put(Var.Bind);
        Header[6]++;
    }

    for (const HC_FX_OUT_GROUP& Group : Groups)
    {
        if (Fx5)
        {
            Out.Put(Out.Name(Group.Name));
            Out.Put((UINT)Group.Techniques.size());
            Out.Annotations(Group.Annotations);
            Header[19]++;
        }

        for (const HC_FX_OUT_TECHNIQUE& Technique : Group.Techniques)
        {
            Out.Put(Out.Name(Technique.Name));
            Out.Put((UINT)Technique.Passes.size());
            Out.Annotations(Technique.Annotations);
            Techniques++;

            for (const HC_FX_OUT_PASS& Pass : Technique.Passes)
            {
                Out.Put(Out.Name(Pass.Name));
                Out.Put((UINT)Pass.Assigns.size());
                Out.Annotations(Pass.Annotations);
                for (const HC_FX_OUT_ASSIGN& Assign : Pass.Assigns)
                {
                    if (Assign.Rhs == HC_FX_RHS_INLINE_SHADER || Assign.Rhs == HC_FX_RHS_INLINE_SHADER_5)
                    {
                        Header[17]++;
                        Header[18]++;
                    }
                    Out.Assign(Assign);
                }
            }
        }
    }

    Header[7] = Techniques;
    Header[8] = (UINT)Out.Unstructured.size();

    Binary.assign((const BYTE*)Header, (const BYTE*)Header + HeaderSize * sizeof(UINT));
    Binary.insert(Binary.end(), Out.Unstructured.begin(), Out.Unstructured.end());
    Binary.insert(Binary.end(), Out.Structured.begin(), Out.Structured.end());

    /* fx_5_0 is the bare binary, the older targets wrap it in a container */
    if (Fx5)
        return HcCreateBlobFrom(Binary.data(), Binary.size(), Blob);

    {
        HcContainerWriter Container;
        HRESULT hr = Container.Add(HC_TAG_FX10, Binary.data(), (UINT)Binary.size());

        if (FAILED(hr))
            return hr;
        return Container.ToBlob(HcHashRetailData, Blob);
    }
}
