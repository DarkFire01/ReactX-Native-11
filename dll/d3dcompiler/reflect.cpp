/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader reflection over the RDEF, signature, STAT and SFI0 chunks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "d3dcompiler.hpp"

#include <string>
#include <vector>

/* RDEF in its SM5 layout carries the size of each record kind after this tag */
#define DC_RDEF_TAG_SM5             DC_FOURCC('R', 'D', '1', '1')
#define DC_RDEF_TAG_SM51            0x25441313
#define DC_RDEF_SM5_HEADER_SIZE     60

/* STAT lengths the reflection takes: SM4, SM4.1 and SM5 */
#define DC_STAT_SM4_SIZE            112
#define DC_STAT_SM41_SIZE           116
#define DC_STAT_SM5_SIZE            148
#define DC_STAT_WORDS               37

#define DC_PROGRAM_PIXEL            0
#define DC_OPCODE_CUSTOMDATA        0x35
#define DC_OPCODE_GLOBAL_FLAGS      0x6A
#define DC_OPCODE_THREAD_GROUP      0x9B

/* Sizes of each RDEF record, from the RD11 header or the SM4 defaults */
typedef struct _DC_RDEF_LAYOUT
{
    UINT BufferSize;
    UINT BindSize;
    UINT VariableSize;
    UINT TypeSize;
    UINT MemberSize;
} DC_RDEF_LAYOUT;

/* Bounds checked reads from one chunk */
class DcReader
{
public:
    const BYTE* Data;
    UINT Size;

    BOOL
    Read(
        _In_ UINT Offset,
        _Out_ UINT* Value) const
    {
        if ((ULONGLONG)Offset + 4 > Size)
            return FALSE;
        memcpy(Value, Data + Offset, 4);
        return TRUE;
    }

    BOOL
    ReadShort(
        _In_ UINT Offset,
        _Out_ USHORT* Value) const
    {
        if ((ULONGLONG)Offset + 2 > Size)
            return FALSE;
        memcpy(Value, Data + Offset, 2);
        return TRUE;
    }

    BOOL
    String(
        _In_ UINT Offset,
        _Out_ std::string* Value) const
    {
        const BYTE* End;

        if (Offset >= Size)
            return FALSE;
        End = static_cast<const BYTE*>(memchr(Data + Offset, 0, Size - Offset));
        if (End == nullptr)
            return FALSE;
        Value->assign(reinterpret_cast<const char*>(Data + Offset), End - (Data + Offset));
        return TRUE;
    }

    BOOL
    Fits(
        _In_ UINT Offset,
        _In_ ULONGLONG Length) const
    {
        return (ULONGLONG)Offset + Length <= Size;
    }
};

/* Types answer IsEqual and IsOfType by where they sit in RDEF, so the stand in has a place no type has */
class DcTypeBase : public ID3D12ShaderReflectionType
{
public:
    ULONGLONG Position = ~0ull;
};

class DcInvalidType final : public DcTypeBase
{
public:
    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_TYPE_DESC* pDesc) override
    {
        return E_FAIL;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetMemberTypeByIndex)(
        _In_ UINT Index) override;

    STDMETHOD_(ID3D12ShaderReflectionType*, GetMemberTypeByName)(
        _In_ LPCSTR Name) override;

    STDMETHOD_(LPCSTR, GetMemberTypeName)(
        _In_ UINT Index) override
    {
        return "$Invalid";
    }

    STDMETHOD(IsEqual)(
        _In_ ID3D12ShaderReflectionType* pType) override
    {
        return E_FAIL;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetSubType)(VOID) override
    {
        return this;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetBaseClass)(VOID) override
    {
        return this;
    }

    STDMETHOD_(UINT, GetNumInterfaces)(VOID) override
    {
        return 0;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetInterfaceByIndex)(
        _In_ UINT uIndex) override
    {
        return this;
    }

    STDMETHOD(IsOfType)(
        _In_ ID3D12ShaderReflectionType* pType) override
    {
        return E_FAIL;
    }

    STDMETHOD(ImplementsInterface)(
        _In_ ID3D12ShaderReflectionType* pBase) override
    {
        return E_FAIL;
    }
};

static DcInvalidType DcNoType;

ID3D12ShaderReflectionType*
STDMETHODCALLTYPE
DcInvalidType::GetMemberTypeByIndex(
    _In_ UINT Index)
{
    return &DcNoType;
}

ID3D12ShaderReflectionType*
STDMETHODCALLTYPE
DcInvalidType::GetMemberTypeByName(
    _In_ LPCSTR Name)
{
    return &DcNoType;
}

class DcType final : public DcTypeBase
{
public:
    D3D12_SHADER_TYPE_DESC Desc = {};
    std::string Name;
    std::vector<DcType*> Members;
    std::vector<std::string> MemberNames;
    std::vector<DcType*> Interfaces;
    DcType* SubType = nullptr;
    DcType* BaseClass = nullptr;

    ~DcType()
    {
        for (DcType* Member : Members)
            delete Member;
        for (DcType* Interface : Interfaces)
            delete Interface;
        delete SubType;
        delete BaseClass;
    }

    /* Reads the type record at Offset and everything it points at */
    HRESULT
    Load(
        _In_ const DcReader& Rdef,
        _In_ const DC_RDEF_LAYOUT& Layout,
        _In_ UINT Offset,
        _In_ UINT Depth)
    {
        USHORT Fields[6];
        UINT MemberOffset;

        if (Depth > 64 || !Rdef.Fits(Offset, Layout.TypeSize))
            return E_FAIL;

        Position = Offset;
        for (UINT Index = 0; Index < 6; Index++)
            Rdef.ReadShort(Offset + Index * 2, &Fields[Index]);
        Rdef.Read(Offset + 12, &MemberOffset);

        Desc.Class = (D3D_SHADER_VARIABLE_CLASS)Fields[0];
        Desc.Type = (D3D_SHADER_VARIABLE_TYPE)Fields[1];
        Desc.Rows = Fields[2];
        Desc.Columns = Fields[3];
        Desc.Elements = Fields[4];
        Desc.Members = Fields[5];

        if (Desc.Members)
        {
            if (!Rdef.Fits(MemberOffset, (ULONGLONG)Layout.MemberSize * Desc.Members))
                return E_FAIL;

            for (UINT Index = 0; Index < Desc.Members; Index++)
            {
                UINT Record = MemberOffset + Index * Layout.MemberSize;
                UINT NameOffset;
                UINT TypeOffset;
                UINT MemberStart;
                std::string MemberName;
                DcType* Member;
                HRESULT hr;

                Rdef.Read(Record, &NameOffset);
                Rdef.Read(Record + 4, &TypeOffset);
                Rdef.Read(Record + 8, &MemberStart);
                if (!Rdef.String(NameOffset, &MemberName))
                    return E_FAIL;

                Member = new (std::nothrow) DcType();
                if (Member == nullptr)
                    return E_OUTOFMEMORY;
                Members.push_back(Member);
                MemberNames.push_back(MemberName);
                hr = Member->Load(Rdef, Layout, TypeOffset, Depth + 1);
                if (FAILED(hr))
                    return hr;
                Member->Desc.Offset = MemberStart;
            }
        }

        /* The SM5 record adds the subtype, base class, interfaces and the name */
        if (Layout.TypeSize >= 36)
        {
            UINT SubOffset;
            UINT BaseOffset;
            UINT InterfaceCount;
            UINT InterfaceList;
            UINT NameOffset;
            HRESULT hr;

            Rdef.Read(Offset + 16, &SubOffset);
            Rdef.Read(Offset + 20, &BaseOffset);
            Rdef.Read(Offset + 24, &InterfaceCount);
            Rdef.Read(Offset + 28, &InterfaceList);
            Rdef.Read(Offset + 32, &NameOffset);

            if (SubOffset)
            {
                SubType = new (std::nothrow) DcType();
                if (SubType == nullptr)
                    return E_OUTOFMEMORY;
                hr = SubType->Load(Rdef, Layout, SubOffset, Depth + 1);
                if (FAILED(hr))
                    return hr;
            }
            if (BaseOffset)
            {
                BaseClass = new (std::nothrow) DcType();
                if (BaseClass == nullptr)
                    return E_OUTOFMEMORY;
                hr = BaseClass->Load(Rdef, Layout, BaseOffset, Depth + 1);
                if (FAILED(hr))
                    return hr;
            }
            for (UINT Index = 0; Index < InterfaceCount; Index++)
            {
                UINT InterfaceOffset;
                DcType* Interface;

                if (!Rdef.Read(InterfaceList + Index * 4, &InterfaceOffset))
                    return E_FAIL;
                Interface = new (std::nothrow) DcType();
                if (Interface == nullptr)
                    return E_OUTOFMEMORY;
                Interfaces.push_back(Interface);
                hr = Interface->Load(Rdef, Layout, InterfaceOffset, Depth + 1);
                if (FAILED(hr))
                    return hr;
            }
            if (NameOffset)
            {
                if (!Rdef.String(NameOffset, &Name))
                    return E_FAIL;
                Desc.Name = Name.c_str();
            }
        }

        return S_OK;
    }

    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_TYPE_DESC* pDesc) override
    {
        if (pDesc == nullptr)
            return E_FAIL;
        *pDesc = Desc;
        return S_OK;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetMemberTypeByIndex)(
        _In_ UINT Index) override
    {
        return Index < Members.size() ? static_cast<ID3D12ShaderReflectionType*>(Members[Index]) : &DcNoType;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetMemberTypeByName)(
        _In_ LPCSTR MemberName) override
    {
        if (MemberName == nullptr)
            return &DcNoType;

        for (size_t Index = 0; Index < MemberNames.size(); Index++)
        {
            if (MemberNames[Index] == MemberName)
                return Members[Index];
        }

        return &DcNoType;
    }

    STDMETHOD_(LPCSTR, GetMemberTypeName)(
        _In_ UINT Index) override
    {
        return Index < MemberNames.size() ? MemberNames[Index].c_str() : nullptr;
    }

    STDMETHOD(IsEqual)(
        _In_ ID3D12ShaderReflectionType* pType) override
    {
        return static_cast<DcTypeBase*>(pType)->Position == Position ? S_OK : S_FALSE;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetSubType)(VOID) override
    {
        return SubType;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetBaseClass)(VOID) override
    {
        return BaseClass;
    }

    STDMETHOD_(UINT, GetNumInterfaces)(VOID) override
    {
        return (UINT)Interfaces.size();
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetInterfaceByIndex)(
        _In_ UINT uIndex) override
    {
        return uIndex < Interfaces.size() ? static_cast<ID3D12ShaderReflectionType*>(Interfaces[uIndex]) : &DcNoType;
    }

    STDMETHOD(IsOfType)(
        _In_ ID3D12ShaderReflectionType* pType) override
    {
        ULONGLONG Wanted = static_cast<DcTypeBase*>(pType)->Position;

        if (Wanted == Position)
            return S_OK;
        for (DcType* Base = BaseClass; Base; Base = Base->BaseClass)
        {
            if (Base->Position == Wanted)
                return S_OK;
        }

        return S_FALSE;
    }

    STDMETHOD(ImplementsInterface)(
        _In_ ID3D12ShaderReflectionType* pBase) override
    {
        ULONGLONG Wanted = static_cast<DcTypeBase*>(pBase)->Position;

        for (DcType* Interface : Interfaces)
        {
            if (Interface->Position == Wanted)
                return S_OK;
        }

        return BaseClass ? BaseClass->ImplementsInterface(pBase) : S_FALSE;
    }
};

class DcInvalidBuffer;

class DcInvalidVariable final : public ID3D12ShaderReflectionVariable
{
public:
    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_VARIABLE_DESC* pDesc) override
    {
        return E_FAIL;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetType)(VOID) override
    {
        return &DcNoType;
    }

    STDMETHOD_(ID3D12ShaderReflectionConstantBuffer*, GetBuffer)(VOID) override;

    STDMETHOD_(UINT, GetInterfaceSlot)(
        _In_ UINT uArrayIndex) override
    {
        return UINT_MAX;
    }
};

static DcInvalidVariable DcNoVariable;

class DcInvalidBuffer final : public ID3D12ShaderReflectionConstantBuffer
{
public:
    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_BUFFER_DESC* pDesc) override
    {
        return E_FAIL;
    }

    STDMETHOD_(ID3D12ShaderReflectionVariable*, GetVariableByIndex)(
        _In_ UINT Index) override
    {
        return &DcNoVariable;
    }

    STDMETHOD_(ID3D12ShaderReflectionVariable*, GetVariableByName)(
        _In_ LPCSTR Name) override
    {
        return &DcNoVariable;
    }
};

static DcInvalidBuffer DcNoBuffer;

ID3D12ShaderReflectionConstantBuffer*
STDMETHODCALLTYPE
DcInvalidVariable::GetBuffer(VOID)
{
    return &DcNoBuffer;
}

class DcBuffer;

class DcVariable final : public ID3D12ShaderReflectionVariable
{
public:
    D3D12_SHADER_VARIABLE_DESC Desc = {};
    std::string Name;
    std::vector<BYTE> Default;
    DcType Type;
    DcBuffer* Owner = nullptr;

    HRESULT
    Load(
        _In_ const DcReader& Rdef,
        _In_ const DC_RDEF_LAYOUT& Layout,
        _In_ UINT Offset)
    {
        UINT Fields[10] = {};
        UINT Count = Layout.VariableSize >= 40 ? 10 : 6;

        if (!Rdef.Fits(Offset, Layout.VariableSize))
            return E_FAIL;
        for (UINT Index = 0; Index < Count; Index++)
            Rdef.Read(Offset + Index * 4, &Fields[Index]);

        if (!Rdef.String(Fields[0], &Name))
            return E_FAIL;
        Desc.Name = Name.c_str();
        Desc.StartOffset = Fields[1];
        Desc.Size = Fields[2];
        Desc.uFlags = Fields[3] & 0xF;

        if (Desc.Size && Fields[5])
        {
            if (!Rdef.Fits(Fields[5], Desc.Size))
                return E_FAIL;
            Default.assign(Rdef.Data + Fields[5], Rdef.Data + Fields[5] + Desc.Size);
            Desc.DefaultValue = Default.data();
        }

        /* SM4 records have no texture or sampler ranges */
        if (Layout.VariableSize >= 40)
        {
            Desc.StartTexture = Fields[6];
            Desc.TextureSize = Fields[7];
            Desc.StartSampler = Fields[8];
            Desc.SamplerSize = Fields[9];
        }
        else
        {
            Desc.StartTexture = UINT_MAX;
            Desc.StartSampler = UINT_MAX;
        }

        return Type.Load(Rdef, Layout, Fields[4], 0);
    }

    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_VARIABLE_DESC* pDesc) override
    {
        if (pDesc == nullptr)
            return E_FAIL;
        *pDesc = Desc;
        return S_OK;
    }

    STDMETHOD_(ID3D12ShaderReflectionType*, GetType)(VOID) override
    {
        return &Type;
    }

    STDMETHOD_(ID3D12ShaderReflectionConstantBuffer*, GetBuffer)(VOID) override;

    STDMETHOD_(UINT, GetInterfaceSlot)(
        _In_ UINT uArrayIndex) override
    {
        if ((Desc.uFlags & D3D_SVF_INTERFACE_POINTER) && uArrayIndex < Desc.Size)
            return Desc.StartOffset + uArrayIndex;
        return UINT_MAX;
    }
};

class DcBuffer final : public ID3D12ShaderReflectionConstantBuffer
{
public:
    D3D12_SHADER_BUFFER_DESC Desc = {};
    std::string Name;
    std::vector<DcVariable*> Variables;

    ~DcBuffer()
    {
        for (DcVariable* Variable : Variables)
            delete Variable;
    }

    HRESULT
    Load(
        _In_ const DcReader& Rdef,
        _In_ const DC_RDEF_LAYOUT& Layout,
        _In_ UINT Offset)
    {
        UINT Fields[6];

        if (!Rdef.Fits(Offset, Layout.BufferSize))
            return E_FAIL;
        for (UINT Index = 0; Index < 6; Index++)
            Rdef.Read(Offset + Index * 4, &Fields[Index]);

        if (!Rdef.String(Fields[0], &Name))
            return E_FAIL;
        Desc.Name = Name.c_str();
        Desc.Variables = Fields[1];
        Desc.Size = Fields[3];
        Desc.uFlags = Fields[4] & D3D_CBF_USERPACKED;
        Desc.Type = (D3D_CBUFFER_TYPE)Fields[5];

        if (Desc.Variables && !Rdef.Fits(Fields[2], (ULONGLONG)Layout.VariableSize * Desc.Variables))
            return E_FAIL;

        for (UINT Index = 0; Index < Desc.Variables; Index++)
        {
            DcVariable* Variable = new (std::nothrow) DcVariable();
            HRESULT hr;

            if (Variable == nullptr)
                return E_OUTOFMEMORY;
            Variables.push_back(Variable);
            Variable->Owner = this;
            hr = Variable->Load(Rdef, Layout, Fields[2] + Index * Layout.VariableSize);
            if (FAILED(hr))
                return hr;
        }

        return S_OK;
    }

    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_BUFFER_DESC* pDesc) override
    {
        if (pDesc == nullptr)
            return E_FAIL;
        *pDesc = Desc;
        return S_OK;
    }

    STDMETHOD_(ID3D12ShaderReflectionVariable*, GetVariableByIndex)(
        _In_ UINT Index) override
    {
        return Index < Variables.size() ? static_cast<ID3D12ShaderReflectionVariable*>(Variables[Index]) : &DcNoVariable;
    }

    STDMETHOD_(ID3D12ShaderReflectionVariable*, GetVariableByName)(
        _In_ LPCSTR VariableName) override
    {
        if (VariableName == nullptr)
            return &DcNoVariable;

        for (DcVariable* Variable : Variables)
        {
            if (Variable->Name == VariableName)
                return Variable;
        }

        return &DcNoVariable;
    }
};

ID3D12ShaderReflectionConstantBuffer*
STDMETHODCALLTYPE
DcVariable::GetBuffer(VOID)
{
    return Owner;
}

/* Signature elements, with the semantic name kept alive next to the description */
typedef struct _DC_PARAMETER
{
    D3D12_SIGNATURE_PARAMETER_DESC Desc;
    std::string Name;
} DC_PARAMETER;

typedef struct _DC_BINDING
{
    D3D12_SHADER_INPUT_BIND_DESC Desc;
    std::string Name;
} DC_BINDING;

/* d3dcompiler_43 hands out the older ID3D11ShaderReflection, which has an IID of its own */
static const IID DcIidReflection43 = { 0x0A233719, 0x3960, 0x4578, { 0x9D, 0x7C, 0x20, 0x3B, 0x8B, 0x1D, 0x9C, 0xC1 } };

static
BOOL
DcIsReflectionIid(
    _In_ REFIID Riid)
{
#if DC_COMPILER_VERSION >= 47
    return Riid == IID_ID3D11ShaderReflection || Riid == IID_ID3D12ShaderReflection;
#else
    return Riid == DcIidReflection43;
#endif
}

/* One object answers both the D3D11 and the D3D12 interface; D3D12Layout picks the binding layout it hands out */
class DcReflection final : public ID3D12ShaderReflection
{
public:
    LONG RefCount = 1;
    BOOL D3D12Layout = FALSE;
    D3D12_SHADER_DESC Desc = {};
    std::string Creator;
    std::vector<DcBuffer*> Buffers;
    std::vector<DC_BINDING> Bindings;
    std::vector<DC_PARAMETER> Inputs;
    std::vector<DC_PARAMETER> Outputs;
    std::vector<DC_PARAMETER> Patches;
    UINT ProgramType = 0;
    UINT InterfaceSlots = 0;
    UINT Stats[DC_STAT_WORDS] = {};
    UINT64 Requires = 0;
    UINT ThreadGroup[3] = {};

    ~DcReflection()
    {
        for (DcBuffer* Buffer : Buffers)
            delete Buffer;
    }

    HRESULT
    LoadProgram(
        _In_ const DC_CHUNK* Program)
    {
        UINT Token;
        UINT Length;

        if (Program == nullptr || Program->Size < 8)
            return E_FAIL;

        memcpy(&Token, Program->Data, 4);
        memcpy(&Length, Program->Data + 4, 4);
        ProgramType = Token >> 16;
        Desc.Version = (Token & 0xFF) | (ProgramType << 16);
        if (Length > Program->Size / 4)
            Length = Program->Size / 4;

        /* Only the declarations at the head of the program carry what reflection reports */
        for (UINT Position = 2; Position < Length;)
        {
            const UINT* Words = reinterpret_cast<const UINT*>(Program->Data);
            UINT Opcode = Words[Position] & 0x7FF;
            UINT Size;

            if (Opcode == DC_OPCODE_CUSTOMDATA)
                Size = Position + 1 < Length ? Words[Position + 1] : 0;
            else
                Size = (Words[Position] >> 24) & 0x7F;
            if (Size == 0)
                break;

            if (Opcode == DC_OPCODE_GLOBAL_FLAGS)
            {
                UINT Flags = Words[Position];

                if (Flags & (1u << 12))
                    Requires |= D3D_SHADER_REQUIRES_DOUBLES;
                if (Flags & (1u << 13))
                    Requires |= D3D_SHADER_REQUIRES_EARLY_DEPTH_STENCIL;
                if (Flags & (1u << 16))
                    Requires |= D3D_SHADER_REQUIRES_MINIMUM_PRECISION;
                if (Flags & (1u << 17))
                    Requires |= D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS;
                if (Flags & (1u << 18))
                    Requires |= D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS;
            }
            else if (Opcode == DC_OPCODE_THREAD_GROUP && Size >= 4 && Position + 3 < Length)
            {
                ThreadGroup[0] = Words[Position + 1];
                ThreadGroup[1] = Words[Position + 2];
                ThreadGroup[2] = Words[Position + 3];
            }
            else if (Opcode != DC_OPCODE_CUSTOMDATA && !((Opcode >= 0x58 && Opcode <= 0x6A) || Opcode == 0x71 ||
                     (Opcode >= 0x8F && Opcode <= 0xA2) || Opcode == 0xCE))
            {
                break;
            }

            Position += Size;
        }

        return S_OK;
    }

    HRESULT
    LoadResourceDefinition(
        _In_ const DC_CHUNK* Chunk)
    {
        DC_RDEF_LAYOUT Layout = { 24, 32, 24, 16, 12 };
        DcReader Rdef = { Chunk->Data, Chunk->Size };
        UINT Header[15] = {};
        UINT Words = Chunk->Size >= DC_RDEF_SM5_HEADER_SIZE ? 15 : 7;

        if (Chunk->Size < 28)
            return E_FAIL;
        for (UINT Index = 0; Index < Words; Index++)
            Rdef.Read(Index * 4, &Header[Index]);

        if (Words == 15 && (Header[7] == DC_RDEF_TAG_SM5 || Header[7] == DC_RDEF_TAG_SM51) &&
            Header[8] == DC_RDEF_SM5_HEADER_SIZE)
        {
            Layout.BufferSize = Header[9];
            Layout.BindSize = Header[10];
            Layout.VariableSize = Header[11];
            Layout.TypeSize = Header[12];
            Layout.MemberSize = Header[13];
            InterfaceSlots = Header[14];
        }

        Desc.Flags = Header[5];
        if (!Rdef.String(Header[6], &Creator))
            return E_FAIL;
        Desc.Creator = Creator.c_str();

        if (Header[0] && !Rdef.Fits(Header[1], (ULONGLONG)Layout.BufferSize * Header[0]))
            return E_FAIL;
        for (UINT Index = 0; Index < Header[0]; Index++)
        {
            DcBuffer* Buffer = new (std::nothrow) DcBuffer();
            HRESULT hr;

            if (Buffer == nullptr)
                return E_OUTOFMEMORY;
            Buffers.push_back(Buffer);
            hr = Buffer->Load(Rdef, Layout, Header[1] + Index * Layout.BufferSize);
            if (FAILED(hr))
                return hr;
        }
        Desc.ConstantBuffers = Header[0];

        if (Header[2] && !Rdef.Fits(Header[3], (ULONGLONG)Layout.BindSize * Header[2]))
            return E_FAIL;
        Bindings.resize(Header[2]);
        for (UINT Index = 0; Index < Header[2]; Index++)
        {
            UINT Record = Header[3] + Index * Layout.BindSize;
            UINT Fields[10] = {};
            DC_BINDING& Binding = Bindings[Index];

            for (UINT Field = 0; Field < (Layout.BindSize >= 40 ? 10u : 8u); Field++)
                Rdef.Read(Record + Field * 4, &Fields[Field]);
            if (!Rdef.String(Fields[0], &Binding.Name))
                return E_FAIL;

            Binding.Desc = {};
            Binding.Desc.Type = (D3D_SHADER_INPUT_TYPE)Fields[1];
            Binding.Desc.ReturnType = (D3D_RESOURCE_RETURN_TYPE)Fields[2];
            Binding.Desc.Dimension = (D3D_SRV_DIMENSION)Fields[3];
            Binding.Desc.NumSamples = Fields[4];
            Binding.Desc.BindPoint = Fields[5];
            Binding.Desc.BindCount = Fields[6];
            Binding.Desc.uFlags = Fields[7] & 0x1F;

            /* Before SM5.1 there are no spaces and the id is the bind point */
            Binding.Desc.Space = Layout.BindSize >= 40 ? Fields[8] : 0;
            Binding.Desc.uID = Layout.BindSize >= 40 ? Fields[9] : Fields[5];
        }
        Desc.BoundResources = Header[2];

        /* The names were copied out; point at the copies now that the vector holds still */
        for (DC_BINDING& Binding : Bindings)
            Binding.Desc.Name = Binding.Name.c_str();

        return S_OK;
    }

    HRESULT
    LoadSignature(
        _In_opt_ const DC_CHUNK* Chunk,
        _In_ UINT ElementSize,
        _Inout_ std::vector<DC_PARAMETER>* Parameters)
    {
        static const struct
        {
            const char* Name;
            D3D_NAME Value;
        } PixelOutputs[] =
        {
            { "SV_TARGET", D3D_NAME_TARGET },
            { "SV_DEPTH", D3D_NAME_DEPTH },
            { "SV_COVERAGE", D3D_NAME_COVERAGE },
            { "SV_DEPTHGREATEREQUAL", D3D_NAME_DEPTH_GREATER_EQUAL },
            { "SV_DEPTHLESSEQUAL", D3D_NAME_DEPTH_LESS_EQUAL },
            { "SV_STENCILREF", D3D_NAME_STENCIL_REF },
            { "SV_INNERCOVERAGE", D3D_NAME_INNER_COVERAGE },
        };
        DcReader Signature;
        UINT Count;
        UINT First;

        if (Chunk == nullptr)
            return S_OK;

        Signature = { Chunk->Data, Chunk->Size };
        if (!Signature.Read(0, &Count) || !Signature.Read(4, &First))
            return E_FAIL;
        if (Count == 0)
            return S_OK;
        if (!Signature.Fits(First, (ULONGLONG)ElementSize * Count))
            return E_FAIL;

        Parameters->resize(Count);
        for (UINT Index = 0; Index < Count; Index++)
        {
            UINT Record = First + Index * ElementSize;
            DC_PARAMETER& Parameter = (*Parameters)[Index];
            UINT Fields[8] = {};
            UINT Base = 0;

            /* OSG5 and the *G1 layouts lead with the stream; only the *G1 ones end with the precision */
            if (ElementSize >= 28)
            {
                Signature.Read(Record, &Fields[7]);
                Base = 4;
            }
            for (UINT Field = 0; Field < 6; Field++)
                Signature.Read(Record + Base + Field * 4, &Fields[Field]);
            if (ElementSize >= 32)
                Signature.Read(Record + 28, &Fields[6]);
            else
                Fields[6] = 0;

            if (!Signature.String(Fields[0], &Parameter.Name))
                return E_FAIL;

            Parameter.Desc = {};
            Parameter.Desc.SemanticIndex = Fields[1];
            Parameter.Desc.SystemValueType = (D3D_NAME)Fields[2];
            Parameter.Desc.ComponentType = (D3D_REGISTER_COMPONENT_TYPE)Fields[3];
            Parameter.Desc.Register = Fields[4];
            Parameter.Desc.Mask = (BYTE)(Fields[5] & 0xFF);
            Parameter.Desc.ReadWriteMask = (BYTE)((Fields[5] >> 8) & 0xFF);
            Parameter.Desc.Stream = ElementSize >= 28 ? Fields[7] : 0;
            Parameter.Desc.MinPrecision = (D3D_MIN_PRECISION)Fields[6];

            /* Pixel shaders mark their outputs by name alone; give them the value the name stands for */
            if (Parameter.Desc.SystemValueType == D3D_NAME_UNDEFINED && ProgramType == DC_PROGRAM_PIXEL)
            {
                for (const auto& Output : PixelOutputs)
                {
                    if (_stricmp(Parameter.Name.c_str(), Output.Name) == 0)
                        Parameter.Desc.SystemValueType = Output.Value;
                }
            }
        }

        for (DC_PARAMETER& Parameter : *Parameters)
            Parameter.Desc.SemanticName = Parameter.Name.c_str();
        return S_OK;
    }

    HRESULT
    Load(
        _In_ const DC_CONTAINER* Container)
    {
        const DC_CHUNK* Chunk;
        HRESULT hr;

        Chunk = DcFindChunk(Container, DC_TAG_SHEX);
        if (Chunk == nullptr)
            Chunk = DcFindChunk(Container, DC_TAG_SHDR);
        hr = LoadProgram(Chunk);
        if (FAILED(hr))
            return hr;

        Chunk = DcFindChunk(Container, DC_TAG_SFI0);
        if (Chunk)
        {
            UINT64 Features = 0;

            if (Chunk->Size > sizeof(Features))
                return E_FAIL;
            memcpy(&Features, Chunk->Data, Chunk->Size);
            Requires |= Features & 0x3FFD;
        }

        Chunk = DcFindChunk(Container, DC_TAG_RDEF);
        if (Chunk)
        {
            hr = LoadResourceDefinition(Chunk);
            if (FAILED(hr))
                return hr;
        }

        Chunk = DcFindChunk(Container, DC_TAG_STAT);
        if (Chunk)
        {
            if (Chunk->Size != DC_STAT_SM4_SIZE && Chunk->Size != DC_STAT_SM41_SIZE && Chunk->Size != DC_STAT_SM5_SIZE)
                return E_FAIL;
            memcpy(Stats, Chunk->Data, Chunk->Size);
        }

        /* Inputs and outputs must be there in one of their layouts; the patch constants may be missing */
        if ((Chunk = DcFindChunk(Container, DC_TAG_ISGN)) != nullptr)
            hr = LoadSignature(Chunk, 24, &Inputs);
        else if ((Chunk = DcFindChunk(Container, DC_TAG_ISG1)) != nullptr)
            hr = LoadSignature(Chunk, 32, &Inputs);
        else
            hr = E_FAIL;
        if (FAILED(hr))
            return hr;

        if ((Chunk = DcFindChunk(Container, DC_TAG_OSGN)) != nullptr)
            hr = LoadSignature(Chunk, 24, &Outputs);
        else if ((Chunk = DcFindChunk(Container, DC_TAG_OSG5)) != nullptr)
            hr = LoadSignature(Chunk, 28, &Outputs);
        else if ((Chunk = DcFindChunk(Container, DC_TAG_OSG1)) != nullptr)
            hr = LoadSignature(Chunk, 32, &Outputs);
        else
            hr = E_FAIL;
        if (FAILED(hr))
            return hr;

        if ((Chunk = DcFindChunk(Container, DC_TAG_PCSG)) != nullptr)
            hr = LoadSignature(Chunk, 24, &Patches);
        else
            hr = LoadSignature(DcFindChunk(Container, DC_TAG_PSG1), 32, &Patches);
        if (FAILED(hr))
            return hr;

        Desc.InputParameters = (UINT)Inputs.size();
        Desc.OutputParameters = (UINT)Outputs.size();
        Desc.PatchConstantParameters = (UINT)Patches.size();

        Desc.InstructionCount = Stats[0];
        Desc.TempRegisterCount = Stats[1];
        Desc.DefCount = Stats[2];
        Desc.DclCount = Stats[3];
        Desc.FloatInstructionCount = Stats[4];
        Desc.IntInstructionCount = Stats[5];
        Desc.UintInstructionCount = Stats[6];
        Desc.StaticFlowControlCount = Stats[7];
        Desc.DynamicFlowControlCount = Stats[8];
        Desc.MacroInstructionCount = Stats[9];
        Desc.TempArrayCount = Stats[10];
        Desc.ArrayInstructionCount = Stats[11];
        Desc.CutInstructionCount = Stats[12];
        Desc.EmitInstructionCount = Stats[13];
        Desc.TextureNormalInstructions = Stats[14];
        Desc.TextureLoadInstructions = Stats[15];
        Desc.TextureCompInstructions = Stats[16];
        Desc.TextureBiasInstructions = Stats[17];
        Desc.TextureGradientInstructions = Stats[18];
        Desc.InputPrimitive = (D3D_PRIMITIVE)Stats[23];
        Desc.GSOutputTopology = (D3D_PRIMITIVE_TOPOLOGY)Stats[24];
        Desc.GSMaxOutputVertexCount = Stats[25];
        Desc.cGSInstanceCount = Stats[29];
        Desc.cControlPoints = Stats[30];
        Desc.HSOutputPrimitive = (D3D_TESSELLATOR_OUTPUT_PRIMITIVE)Stats[31];
        Desc.HSPartitioning = (D3D_TESSELLATOR_PARTITIONING)Stats[32];
        Desc.TessellatorDomain = (D3D_TESSELLATOR_DOMAIN)Stats[33];
        Desc.cBarrierInstructions = Stats[34];
        Desc.cInterlockedInstructions = Stats[35];
        Desc.cTextureStoreInstructions = Stats[36];
        return S_OK;
    }

    STDMETHOD(QueryInterface)(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_FAIL;

        if (DcIsReflectionIid(riid) || riid == IID_IUnknown)
        {
            *ppvObject = this;
            AddRef();
            return S_OK;
        }

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHOD_(ULONG, AddRef)(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHOD_(ULONG, Release)(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHOD(GetDesc)(
        _Out_ D3D12_SHADER_DESC* pDesc) override
    {
        if (pDesc == nullptr)
            return E_FAIL;
        *pDesc = Desc;
        return S_OK;
    }

    STDMETHOD_(ID3D12ShaderReflectionConstantBuffer*, GetConstantBufferByIndex)(
        _In_ UINT Index) override
    {
        return Index < Buffers.size() ? static_cast<ID3D12ShaderReflectionConstantBuffer*>(Buffers[Index]) : &DcNoBuffer;
    }

    STDMETHOD_(ID3D12ShaderReflectionConstantBuffer*, GetConstantBufferByName)(
        _In_ LPCSTR Name) override
    {
        if (Name == nullptr)
            return &DcNoBuffer;

        for (DcBuffer* Buffer : Buffers)
        {
            if (Buffer->Name == Name)
                return Buffer;
        }

        return &DcNoBuffer;
    }

    /* The D3D11 interface has the smaller binding description without Space and uID */
    HRESULT
    CopyBinding(
        _In_ const DC_BINDING& Binding,
        _Out_ D3D12_SHADER_INPUT_BIND_DESC* pDesc)
    {
        if (D3D12Layout)
            *pDesc = Binding.Desc;
        else
            memcpy(pDesc, &Binding.Desc, sizeof(D3D11_SHADER_INPUT_BIND_DESC));
        return S_OK;
    }

    STDMETHOD(GetResourceBindingDesc)(
        _In_ UINT ResourceIndex,
        _Out_ D3D12_SHADER_INPUT_BIND_DESC* pDesc) override
    {
        if (pDesc == nullptr || ResourceIndex >= Bindings.size())
            return E_INVALIDARG;
        return CopyBinding(Bindings[ResourceIndex], pDesc);
    }

    HRESULT
    GetParameter(
        _In_ const std::vector<DC_PARAMETER>& Parameters,
        _In_ UINT Index,
        _Out_ D3D12_SIGNATURE_PARAMETER_DESC* pDesc)
    {
        if (pDesc == nullptr || Index >= Parameters.size())
            return E_INVALIDARG;
        *pDesc = Parameters[Index].Desc;
        return S_OK;
    }

    STDMETHOD(GetInputParameterDesc)(
        _In_ UINT ParameterIndex,
        _Out_ D3D12_SIGNATURE_PARAMETER_DESC* pDesc) override
    {
        return GetParameter(Inputs, ParameterIndex, pDesc);
    }

    STDMETHOD(GetOutputParameterDesc)(
        _In_ UINT ParameterIndex,
        _Out_ D3D12_SIGNATURE_PARAMETER_DESC* pDesc) override
    {
        return GetParameter(Outputs, ParameterIndex, pDesc);
    }

    STDMETHOD(GetPatchConstantParameterDesc)(
        _In_ UINT ParameterIndex,
        _Out_ D3D12_SIGNATURE_PARAMETER_DESC* pDesc) override
    {
        return GetParameter(Patches, ParameterIndex, pDesc);
    }

    STDMETHOD_(ID3D12ShaderReflectionVariable*, GetVariableByName)(
        _In_ LPCSTR Name) override
    {
        if (Name == nullptr)
            return &DcNoVariable;

        for (DcBuffer* Buffer : Buffers)
        {
            ID3D12ShaderReflectionVariable* Variable = Buffer->GetVariableByName(Name);

            if (Variable != &DcNoVariable)
                return Variable;
        }

        return &DcNoVariable;
    }

    STDMETHOD(GetResourceBindingDescByName)(
        _In_ LPCSTR Name,
        _Out_ D3D12_SHADER_INPUT_BIND_DESC* pDesc) override
    {
        if (Name == nullptr || pDesc == nullptr)
            return E_INVALIDARG;

        for (const DC_BINDING& Binding : Bindings)
        {
            if (Binding.Name == Name)
                return CopyBinding(Binding, pDesc);
        }

        return E_INVALIDARG;
    }

    STDMETHOD_(UINT, GetMovInstructionCount)(VOID) override
    {
        return Stats[19];
    }

    STDMETHOD_(UINT, GetMovcInstructionCount)(VOID) override
    {
        return Stats[20];
    }

    STDMETHOD_(UINT, GetConversionInstructionCount)(VOID) override
    {
        return Stats[21];
    }

    STDMETHOD_(UINT, GetBitwiseInstructionCount)(VOID) override
    {
        return Stats[22];
    }

    STDMETHOD_(D3D_PRIMITIVE, GetGSInputPrimitive)(VOID) override
    {
        return (D3D_PRIMITIVE)Stats[23];
    }

    STDMETHOD_(BOOL, IsSampleFrequencyShader)(VOID) override
    {
        return Stats[28];
    }

    STDMETHOD_(UINT, GetNumInterfaceSlots)(VOID) override
    {
        return InterfaceSlots;
    }

    STDMETHOD(GetMinFeatureLevel)(
        _Out_ enum D3D_FEATURE_LEVEL* pLevel) override;

    STDMETHOD_(UINT, GetThreadGroupSize)(
        _Out_opt_ UINT* pSizeX,
        _Out_opt_ UINT* pSizeY,
        _Out_opt_ UINT* pSizeZ) override
    {
        if (pSizeX)
            *pSizeX = ThreadGroup[0];
        if (pSizeY)
            *pSizeY = ThreadGroup[1];
        if (pSizeZ)
            *pSizeZ = ThreadGroup[2];
        return ThreadGroup[0] * ThreadGroup[1] * ThreadGroup[2];
    }

    STDMETHOD_(UINT64, GetRequiresFlags)(VOID) override
    {
        return Requires;
    }
};

/* The lowest level that runs this program type and model, raised by what the shader requires */
HRESULT
STDMETHODCALLTYPE
DcReflection::GetMinFeatureLevel(
    _Out_ enum D3D_FEATURE_LEVEL* pLevel)
{
    UINT Model = Desc.Version & 0xFF;
    D3D_FEATURE_LEVEL Level;

    if (pLevel == nullptr)
        return E_INVALIDARG;

    if (Model >= 0x50)
        Level = D3D_FEATURE_LEVEL_11_0;
    else if (Model == 0x41)
        Level = D3D_FEATURE_LEVEL_10_1;
    else
        Level = D3D_FEATURE_LEVEL_10_0;

    /* Compute shaders on SM4 hardware need 10_0 too; anything with UAVs everywhere or 64 of them needs 11 */
    if ((Requires & D3D_SHADER_REQUIRES_UAVS_AT_EVERY_STAGE) && Level < D3D_FEATURE_LEVEL_11_0)
        Level = D3D_FEATURE_LEVEL_11_0;
    if ((Requires & D3D_SHADER_REQUIRES_64_UAVS) && Level < D3D_FEATURE_LEVEL_11_1)
        Level = D3D_FEATURE_LEVEL_11_1;

    *pLevel = Level;
    return S_OK;
}

HRESULT
DcCreateReflection(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size,
    _In_ REFIID Riid,
    _Outptr_ void** Reflection)
{
    DC_CONTAINER Container;
    DcReflection* Object;
    HRESULT hr;

    hr = DcParseContainer(Data, Size, &Container);
    if (FAILED(hr))
        return hr;

    /* Only the two shader reflection interfaces can be asked for up front */
    if (!DcIsReflectionIid(Riid))
        return E_INVALIDARG;

    Object = new (std::nothrow) DcReflection();
    if (Object == nullptr)
        return E_OUTOFMEMORY;

    Object->D3D12Layout = Riid == IID_ID3D12ShaderReflection;
    hr = Object->Load(&Container);
    if (FAILED(hr))
    {
        Object->Release();
        return E_INVALIDARG;
    }

    *Reflection = static_cast<ID3D12ShaderReflection*>(Object);
    return S_OK;
}

HRESULT
WINAPI
D3DReflect(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ REFIID pInterface,
    _Out_ void** ppReflector)
{
    if (ppReflector == nullptr)
        return DC_INVALID_CALL;
    *ppReflector = nullptr;

    return DcCreateReflection(pSrcData, SrcDataSize, pInterface, ppReflector);
}
