/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Writes RDEF, signature and STAT chunks and assembles the container
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "gen.hpp"

#include <map>


/* Growing chunk body with 0xAB padding the way the compiler pads */
class HcChunkBuilder
{
public:
    UINT Size(VOID) const { return (UINT)Data.size(); }

    UINT Reserve(_In_ UINT Bytes)
    {
        UINT Offset = Size();

        Data.resize(Data.size() + Bytes, 0);
        return Offset;
    }

    VOID Put(_In_ UINT Offset, _In_ UINT Value) { memcpy(&Data[Offset], &Value, sizeof(Value)); }

    VOID PutWords(_In_ UINT Offset, _In_ UINT Low, _In_ UINT High) { Put(Offset, (Low & 0xFFFF) | (High << 16)); }

    UINT String(_In_ const std::string& Text)
    {
        UINT Offset = Size();

        Data.insert(Data.end(), Text.begin(), Text.end());
        Data.push_back(0);
        return Offset;
    }

    VOID Align(VOID)
    {
        while (Data.size() & 3)
            Data.push_back(0xAB);
    }

    std::vector<BYTE> Data;
};

static UINT
HcProgramType(
    _In_ CHAR Stage)
{
    switch (Stage)
    {
        case 'v':
            return 0xFFFE;
        case 'g':
            return 0x4753;
        case 'h':
            return 0x4853;
        case 'd':
            return 0x4453;
        case 'c':
            return 0x4353;
        default:
            return 0xFFFF;
    }
}

static D3D_SHADER_VARIABLE_TYPE
HcVariableType(
    _In_ HC_BASE Base)
{
    switch (Base)
    {
        case HcBaseBool:
            return D3D_SVT_BOOL;
        case HcBaseInt:
            return D3D_SVT_INT;
        case HcBaseUint:
            return D3D_SVT_UINT;
        case HcBaseDouble:
            return D3D_SVT_DOUBLE;
        case HcBaseMin16Float:
            return D3D_SVT_MIN16FLOAT;
        case HcBaseMin10Float:
            return D3D_SVT_MIN10FLOAT;
        case HcBaseMin16Int:
            return D3D_SVT_MIN16INT;
        case HcBaseMin12Int:
            return D3D_SVT_MIN12INT;
        case HcBaseMin16Uint:
            return D3D_SVT_MIN16UINT;
        default:
            return D3D_SVT_FLOAT;
    }
}

class HcRdefWriter
{
public:
    HcRdefWriter(_In_ HcProgram& Prog, _In_ HcIr& Code, _In_ const HC_SHADER_CODE& Generated, _In_ const HC_TARGET& Tgt)
        : Program(Prog), Ir(Code), Shader(Generated), Target(Tgt)
    {
        Sm5 = Target.Major >= 5;
    }

    VOID Build(VOID);
    HcChunkBuilder Chunk;

private:
    UINT TypeName(_In_ const HC_TYPE* Type);
    UINT EmitType(_In_ const HC_TYPE* Type, _In_ BOOL Member);
    UINT EmitInterface(_In_ HC_STRUCT* Interface);
    UINT EmitPointer(_In_ HC_VARIABLE* Variable);
    VOID EmitThisPointers(_In_ UINT Record);
    UINT SharedString(_In_ const std::string& Text);

    HcProgram& Program;
    HcIr& Ir;
    const HC_SHADER_CODE& Shader;
    const HC_TARGET& Target;
    BOOL Sm5 = FALSE;
    std::map<const HC_TYPE*, UINT> TopTypes;
    std::map<const HC_TYPE*, UINT> MemberTypes;
    /* A struct writes its member list once and every type of it points there */
    std::map<const HC_STRUCT*, UINT> MemberLists;
    std::map<std::string, UINT> Strings;
    std::map<HC_STRUCT*, UINT> InterfaceTypes;
};

/* An interface describes itself as an interface class with no members */
UINT
HcRdefWriter::EmitInterface(
    _In_ HC_STRUCT* Interface)
{
    auto Found = InterfaceTypes.find(Interface);
    UINT Offset;

    if (Found != InterfaceTypes.end())
        return Found->second;

    Chunk.Align();
    Offset = Chunk.Reserve(36);
    Chunk.PutWords(Offset, D3D_SVC_INTERFACE_CLASS, D3D_SVT_VOID);
    Chunk.PutWords(Offset + 4, 1, 0);
    Chunk.Put(Offset + 12, Offset);
    Chunk.Put(Offset + 32, SharedString(Interface->Name));
    InterfaceTypes[Interface] = Offset;
    return Offset;
}

/* The type of an interface variable: a pointer whose sub type is the interface */
UINT
HcRdefWriter::EmitPointer(
    _In_ HC_VARIABLE* Variable)
{
    const HC_TYPE* Leaf = Variable->Type;
    UINT Sub;
    UINT Offset;

    while (Leaf->Shape == HcShapeArray)
        Leaf = Leaf->Element;
    Sub = EmitInterface(Leaf->Struct);
    Chunk.Align();
    Offset = Chunk.Reserve(36);
    Chunk.PutWords(Offset, D3D_SVC_INTERFACE_POINTER, D3D_SVT_INTERFACE_POINTER);
    Chunk.PutWords(Offset + 4, 1, 4);
    Chunk.PutWords(Offset + 8, Variable->Type->Shape == HcShapeArray ? Variable->Type->Count : 0, 0);
    Chunk.Put(Offset + 16, Sub);
    Chunk.Put(Offset + 32, SharedString(Leaf->Struct->Name));
    return Offset;
}

/* The $ThisPointer buffer lists interface variables by slot */
VOID
HcRdefWriter::EmitThisPointers(
    _In_ UINT Record)
{
    UINT List;

    Chunk.Put(Record, SharedString("$ThisPointer"));
    Chunk.Put(Record + 4, (UINT)Program.InterfaceVariables.size());
    Chunk.Put(Record + 12, ((Program.InterfaceSlots + 3) / 4) * 16);
    Chunk.Put(Record + 16, 0);
    Chunk.Put(Record + 20, D3D_CT_INTERFACE_POINTERS);

    Chunk.Align();
    List = Chunk.Reserve((UINT)Program.InterfaceVariables.size() * 40);
    Chunk.Put(Record + 8, List);
    for (size_t Item = 0; Item < Program.InterfaceVariables.size(); Item++)
    {
        HC_VARIABLE* Variable = Program.InterfaceVariables[Item];
        UINT Entry = List + (UINT)Item * 40;
        UINT Name = Chunk.String(Variable->Name);
        UINT Type = EmitPointer(Variable);
        UINT Flags = D3D_SVF_INTERFACE_POINTER;

        for (const HC_IR_INTERFACE& Interface : Ir.Interfaces)
        {
            if (Interface.Variable == Variable && Interface.Used)
                Flags |= D3D_SVF_USED;
        }
        Chunk.Put(Entry, Name);
        Chunk.Put(Entry + 4, Variable->Offset);
        Chunk.Put(Entry + 8, Variable->Size);
        Chunk.Put(Entry + 12, Flags);
        Chunk.Put(Entry + 16, Type);
        Chunk.Put(Entry + 20, 0);
        Chunk.Put(Entry + 24, 0xFFFFFFFFu);
        Chunk.Put(Entry + 28, 0);
        Chunk.Put(Entry + 32, 0xFFFFFFFFu);
        Chunk.Put(Entry + 36, 0);
    }
}

UINT
HcRdefWriter::SharedString(
    _In_ const std::string& Text)
{
    auto Found = Strings.find(Text);
    UINT Offset;

    if (Found != Strings.end())
        return Found->second;

    Offset = Chunk.String(Text);
    Strings[Text] = Offset;
    return Offset;
}

UINT
HcRdefWriter::TypeName(
    _In_ const HC_TYPE* Type)
{
    while (Type->Shape == HcShapeArray)
        Type = Type->Element;

    /* Scalar uint is named after its internal spelling */
    if (Type->Shape == HcShapeScalar && Type->Base == HcBaseUint)
        return SharedString("dword");
    if (Type->Shape == HcShapeStruct && Type->Struct->Name.empty())
        return SharedString("<unnamed>");
    return SharedString(HcTypeName(Type));
}

/* Writes a type record, with members first for structs, and returns its offset */
UINT
HcRdefWriter::EmitType(
    _In_ const HC_TYPE* Type,
    _In_ BOOL Member)
{
    std::map<const HC_TYPE*, UINT>& Cache = Member ? MemberTypes : TopTypes;
    const HC_TYPE* Leaf = Type;
    UINT Elements = 1;
    UINT NameOffset = 0;
    UINT MemberOffset = 0;
    UINT Offset;
    UINT Class;
    UINT Rows;
    UINT Columns;
    UINT Members = 0;

    if (Type->Shape != HcShapeArray)
    {
        auto Found = Cache.find(Type);

        if (Found != Cache.end())
            return Found->second;
    }

    while (Leaf->Shape == HcShapeArray)
    {
        Elements *= Leaf->Count;
        Leaf = Leaf->Element;
    }
    /* Up to d3dcompiler_40 a lone value counts as one element */
    if (Type->Shape != HcShapeArray && HcVersion.Number >= 41)
        Elements = 0;

    if (Sm5)
        NameOffset = TypeName(Leaf);

    if (Leaf->Shape == HcShapeStruct && MemberLists.count(Leaf->Struct) != 0)
    {
        MemberOffset = MemberLists[Leaf->Struct];
        Members = (UINT)Leaf->Struct->Fields.size();
    }
    else if (Leaf->Shape == HcShapeStruct)
    {
        std::vector<std::pair<UINT, UINT>> Fields;
        UINT Position = 0;

        for (const HC_FIELD& Field : Leaf->Struct->Fields)
        {
            UINT FieldName = Chunk.String(Field.Name);
            UINT FieldType;

            Chunk.Align();
            FieldType = EmitType(Field.Type, TRUE);
            Fields.emplace_back(FieldName, FieldType);
        }

        Chunk.Align();
        MemberOffset = Chunk.Size();
        for (size_t Index = 0; Index < Fields.size(); Index++)
        {
            UINT Record = Chunk.Reserve(12);

            Chunk.Put(Record, Fields[Index].first);
            Chunk.Put(Record + 4, Fields[Index].second);
            Chunk.Put(Record + 8, HcBufferComponentOffset(Program.StructType(Leaf->Struct), Position));
            Position += HcComponentCount(Leaf->Struct->Fields[Index].Type);
        }
        Members = (UINT)Fields.size();
        MemberLists[Leaf->Struct] = MemberOffset;
    }

    switch (Leaf->Shape)
    {
        case HcShapeScalar:
            Class = D3D_SVC_SCALAR;
            Rows = 1;
            Columns = 1;
            break;
        case HcShapeVector:
            Class = D3D_SVC_VECTOR;
            Rows = 1;
            Columns = Leaf->Columns;
            break;
        case HcShapeMatrix:
            Class = HcIsRowMajor(Leaf) ? D3D_SVC_MATRIX_ROWS : D3D_SVC_MATRIX_COLUMNS;
            Rows = Leaf->Rows;
            Columns = Leaf->Columns;
            break;
        case HcShapeStruct:
            Class = D3D_SVC_STRUCT;
            Rows = 1;
            Columns = HcComponentCount(Leaf);
            break;
        default:
            Class = D3D_SVC_OBJECT;
            Rows = 1;
            Columns = 1;
            break;
    }

    std::vector<UINT> Implemented;

    if (Sm5 && Leaf->Shape == HcShapeStruct && Leaf->Struct->Class)
    {
        for (HC_STRUCT* Base : Leaf->Struct->Bases)
        {
            if (Base->Interface)
                Implemented.push_back(EmitInterface(Base));
        }
    }

    UINT InterfaceList = 0;

    if (!Implemented.empty())
    {
        Chunk.Align();
        InterfaceList = Chunk.Reserve((UINT)Implemented.size() * 4);
        for (size_t Index = 0; Index < Implemented.size(); Index++)
            Chunk.Put(InterfaceList + (UINT)Index * 4, Implemented[Index]);
    }

    Chunk.Align();
    Offset = Chunk.Reserve(Sm5 ? 36 : 16);
    Chunk.PutWords(Offset, Class, Leaf->Shape == HcShapeStruct ? D3D_SVT_VOID : HcVariableType(Leaf->Base));
    Chunk.PutWords(Offset + 4, Rows, Columns);
    Chunk.PutWords(Offset + 8, Elements, Members);
    Chunk.Put(Offset + 12, MemberOffset);
    if (Sm5)
    {
        Chunk.Put(Offset + 24, (UINT)Implemented.size());
        Chunk.Put(Offset + 28, InterfaceList);
        Chunk.Put(Offset + 32, NameOffset);
    }

    if (Type->Shape != HcShapeArray)
        Cache[Type] = Offset;
    return Offset;
}

VOID
HcRdefWriter::Build(VOID)
{
    struct HC_BINDING_ENTRY
    {
        std::string Name;
        UINT Class;
        UINT Slot;
        UINT Type;
        UINT Return;
        UINT Dimension;
        UINT Samples;
        UINT Count;
        UINT Flags;
        UINT Space;
        UINT Range;
    };
    std::vector<HC_BINDING_ENTRY> Bindings;
    BOOL Sm51 = Target.Major == 5 && Target.Minor == 1;
    UINT BindingSize = Sm51 ? 40 : 32;
    std::vector<UINT> Buffers;
    UINT Header = Sm5 ? 60 : 28;
    UINT BindingOffset;
    UINT BufferOffset;

    for (const HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        HC_BINDING_ENTRY Entry = {};

        if (!Resource.Listed || Resource.Shared)
            continue;

        Entry.Name = Resource.Name;
        Entry.Slot = Resource.Slot;
        Entry.Count = Resource.ListedCount;
        Entry.Type = Resource.Type;
        Entry.Space = Resource.Space;
        Entry.Range = Resource.Range;

        if (Resource.Type == D3D_SIT_SAMPLER)
        {
            Entry.Class = 0;
            Entry.Flags = Resource.Comparison ? D3D_SIF_COMPARISON_SAMPLER : 0;
        }
        else if (Resource.TextureBuffer != HC_NONE)
        {
            Entry.Class = 1;
            if (Program.Buffers[Resource.TextureBuffer]->Binding.HasRegister && !Program.Buffers[Resource.TextureBuffer]->Template)
                Entry.Flags = D3D_SIF_USERPACKED;
        }
        else
        {
            Entry.Class = HcIsUavType(Resource.Type) ? 2 : 1;
            Entry.Return = Resource.ReturnType;
            Entry.Dimension = Resource.Dimension;
            if (Resource.Type == D3D_SIT_STRUCTURED || Resource.Type == D3D_SIT_UAV_RWSTRUCTURED ||
                Resource.Type == D3D_SIT_UAV_APPEND_STRUCTURED || Resource.Type == D3D_SIT_UAV_CONSUME_STRUCTURED)
            {
                Entry.Samples = Resource.Stride;
            }
            else if (Resource.Type == D3D_SIT_BYTEADDRESS || Resource.Type == D3D_SIT_UAV_RWBYTEADDRESS)
            {
                Entry.Samples = 0;
                Entry.Return = D3D_RETURN_TYPE_MIXED;
            }
            else
            {
                Entry.Samples = Resource.Samples != 0 || HcVersion.Number < 40 ? Resource.Samples : 0xFFFFFFFFu;
                Entry.Flags = (Resource.Components - 1) << 2;
            }
        }

        if (Resource.Variable != nullptr && Resource.Variable->Binding.HasRegister && !Sm51)
            Entry.Flags |= D3D_SIF_USERPACKED;
        if (Resource.Type == D3D_SIT_UAV_RWSTRUCTURED && Resource.Counter)
            Entry.Type = D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER;
        Bindings.push_back(Entry);
    }

    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
    {
        HC_BINDING_ENTRY Entry = {};

        if (Shader.BufferSlot[Index] == HC_NONE)
            continue;

        Buffers.push_back(Index);
        if (Program.Buffers[Index]->Texture)
            continue;
        Entry.Name = Program.Buffers[Index]->Name;
        Entry.Class = 3;
        Entry.Slot = Shader.BufferSlot[Index];
        Entry.Count = Program.Buffers[Index]->Count == 0 ? 0xFFFFFFFFu : Program.Buffers[Index]->Count;
        Entry.Type = Program.Buffers[Index]->Texture ? D3D_SIT_TBUFFER : D3D_SIT_CBUFFER;
        Entry.Space = Program.Buffers[Index]->Binding.Space;
        Entry.Range = Shader.BufferRange.size() > Index ? Shader.BufferRange[Index] : 0;
        if (Program.Buffers[Index]->Binding.HasRegister && !Program.Buffers[Index]->Template)
            Entry.Flags = D3D_SIF_USERPACKED;
        Bindings.push_back(Entry);
    }

    std::stable_sort(Bindings.begin(), Bindings.end(), [](const HC_BINDING_ENTRY& Left, const HC_BINDING_ENTRY& Right) {
        if (Left.Class != Right.Class)
            return Left.Class < Right.Class;
        if (Left.Space != Right.Space)
            return Left.Space < Right.Space;
        return Left.Slot < Right.Slot;
    });

    Chunk.Reserve(Header);
    BindingOffset = Chunk.Reserve((UINT)Bindings.size() * BindingSize);
    for (size_t Index = 0; Index < Bindings.size(); Index++)
    {
        UINT Record = BindingOffset + (UINT)Index * BindingSize;

        if (Sm51)
        {
            Chunk.Put(Record + 32, Bindings[Index].Space);
            Chunk.Put(Record + 36, Bindings[Index].Range);
        }

        Chunk.Put(Record, SharedString(Bindings[Index].Name));
        /* d3dcompiler_40 and 41 number append and consume buffers two higher, as the beta headers did */
        if (HcVersion.Number <= 41 &&
            (Bindings[Index].Type == D3D_SIT_UAV_APPEND_STRUCTURED || Bindings[Index].Type == D3D_SIT_UAV_CONSUME_STRUCTURED))
        {
            Chunk.Put(Record + 4, Bindings[Index].Type + 2);
        }
        else
        {
            Chunk.Put(Record + 4, Bindings[Index].Type);
        }
        Chunk.Put(Record + 8, Bindings[Index].Return);
        Chunk.Put(Record + 12, Bindings[Index].Dimension);
        Chunk.Put(Record + 16, Bindings[Index].Samples);
        Chunk.Put(Record + 20, Bindings[Index].Slot);
        Chunk.Put(Record + 24, Bindings[Index].Count);
        Chunk.Put(Record + 28, Bindings[Index].Flags);
    }

    /* Structured resources describe their element as a one variable buffer after the real ones */
    std::vector<const HC_IR_RESOURCE*> Structured;
    for (const HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        if (Resource.Listed && !Resource.Shared && Resource.Stride != 0 && Resource.Inner != nullptr)
            Structured.push_back(&Resource);
    }
    std::stable_sort(Structured.begin(), Structured.end(), [](const HC_IR_RESOURCE* Left, const HC_IR_RESOURCE* Right) {
        BOOL LeftUav = HcIsUavType(Left->Type);
        BOOL RightUav = HcIsUavType(Right->Type);

        if (LeftUav != RightUav)
            return !LeftUav;
        return Left->Slot < Right->Slot;
    });

    UINT Pointers = Sm5 && !Program.InterfaceVariables.empty() ? 1 : 0;
    UINT PointerAt = !Buffers.empty() && Program.Buffers[Buffers[0]] == Program.GlobalBuffer ? 1 : 0;
    UINT BufferCount = (UINT)(Buffers.size() + Structured.size()) + Pointers;

    if (BufferCount != 0)
        Chunk.Align();
    BufferOffset = Chunk.Reserve(BufferCount * 24);
    if (Pointers != 0)
    {
        EmitThisPointers(BufferOffset + PointerAt * 24);
        Buffers.insert(Buffers.begin() + PointerAt, HC_NONE);
    }
    for (UINT Index = 0; Index < BufferCount; Index++)
    {
        UINT Record = BufferOffset + Index * 24;
        UINT VariableSize = Sm5 ? 40 : 24;
        UINT List;
        UINT Flags = 0;

        if (Index < Buffers.size() && Buffers[Index] == HC_NONE)
            continue;

        if (Index >= Buffers.size())
        {
            const HC_IR_RESOURCE* Resource = Structured[Index - Buffers.size()];
            UINT Name;
            UINT Type;

            Chunk.Put(Record, SharedString(Resource->Described.empty() ? Resource->Name : Resource->Described));
            Chunk.Put(Record + 4, 1);
            Chunk.Put(Record + 12, Resource->Stride);
            Chunk.Put(Record + 16, 0);
            Chunk.Put(Record + 20, D3D_CT_RESOURCE_BIND_INFO);

            Chunk.Align();
            List = Chunk.Reserve(VariableSize);
            Chunk.Put(Record + 8, List);
            Name = Chunk.String("$Element");
            Type = EmitType(Resource->Inner, FALSE);
            Chunk.Put(List, Name);
            Chunk.Put(List + 4, 0);
            Chunk.Put(List + 8, Resource->Stride);
            Chunk.Put(List + 12, D3D_SVF_USED);
            Chunk.Put(List + 16, Type);
            Chunk.Put(List + 20, 0);
            if (Sm5)
            {
                Chunk.Put(List + 24, 0xFFFFFFFFu);
                Chunk.Put(List + 28, 0);
                Chunk.Put(List + 32, 0xFFFFFFFFu);
                Chunk.Put(List + 36, 0);
            }
            continue;
        }

        HC_BUFFER* Buffer = Program.Buffers[Buffers[Index]];

        /* packoffset marks constant buffers as user packed but never a tbuffer */
        for (HC_VARIABLE* Variable : Buffer->Variables)
        {
            if (Variable->Binding.HasPackOffset && !Buffer->Texture)
                Flags = D3D_CBF_USERPACKED;
        }

        Chunk.Put(Record, SharedString(Buffer->Name));
        Chunk.Put(Record + 4, (UINT)Buffer->Variables.size());
        Chunk.Put(Record + 12, Buffer->Size);
        Chunk.Put(Record + 16, Flags);
        Chunk.Put(Record + 20, Buffer->Texture ? D3D_CT_TBUFFER : D3D_CT_CBUFFER);

        Chunk.Align();
        List = Chunk.Reserve((UINT)Buffer->Variables.size() * VariableSize);
        Chunk.Put(Record + 8, List);

        for (size_t Item = 0; Item < Buffer->Variables.size(); Item++)
        {
            HC_VARIABLE* Variable = Buffer->Variables[Item];
            UINT Entry = List + (UINT)Item * VariableSize;
            UINT Name = Chunk.String(Variable->Name);
            UINT Type;
            UINT Default = 0;
            UINT VariableFlags = 0;

            /* A ConstantBuffer<T> array describes its T as a one element array */
            if (Buffer->Template && Variable->Type->Shape == HcShapeArray)
            {
                const HC_TYPE* Leaf = Variable->Type;

                while (Leaf->Shape == HcShapeArray)
                    Leaf = Leaf->Element;
                Type = EmitType(Program.Array(Leaf, 1), FALSE);
            }
            else
            {
                Type = EmitType(Variable->Type, FALSE);
            }
            if (Variable->HasDefault && !Variable->Default.empty())
            {
                Chunk.Align();
                Default = Chunk.Size();
                Chunk.Data.insert(Chunk.Data.end(), Variable->Default.begin(), Variable->Default.end());
            }

            if (Shader.UsedVariables.count(Variable))
                VariableFlags |= D3D_SVF_USED;
            if (Variable->Binding.HasPackOffset && !Buffer->Texture)
                VariableFlags |= D3D_SVF_USERPACKED;

            Chunk.Put(Entry, Name);
            Chunk.Put(Entry + 4, Variable->Offset);
            Chunk.Put(Entry + 8, Variable->Size);
            Chunk.Put(Entry + 12, VariableFlags);
            Chunk.Put(Entry + 16, Type);
            Chunk.Put(Entry + 20, Default);
            if (Sm5)
            {
                Chunk.Put(Entry + 24, 0xFFFFFFFFu);
                Chunk.Put(Entry + 28, 0);
                Chunk.Put(Entry + 32, 0xFFFFFFFFu);
                Chunk.Put(Entry + 36, 0);
            }
        }
    }

    {
        UINT Creator = Chunk.String(HcVersionCreator());

        Chunk.Align();
        Chunk.Put(0, BufferCount);
        Chunk.Put(4, BufferCount == 0 ? 0 : BufferOffset);
        Chunk.Put(8, (UINT)Bindings.size());
        Chunk.Put(12, BindingOffset);
        Chunk.Put(16, Target.Minor | (Target.Major << 8) | (HcProgramType(Target.Stage) << 16));
        Chunk.Put(20, Target.Flags1 | D3DCOMPILE_NO_PRESHADER | (Sm51 ? D3DCOMPILE_PREFER_FLOW_CONTROL : 0));
        Chunk.Put(24, Creator);
    }

    if (Sm5)
    {
        Chunk.Put(28, Sm51 ? 0x25441313u : HC_FOURCC('R', 'D', '1', '1'));
        Chunk.Put(32, 60);
        Chunk.Put(36, 24);
        Chunk.Put(40, BindingSize);
        Chunk.Put(44, 40);
        Chunk.Put(48, 36);
        Chunk.Put(52, 12);
        Chunk.Put(56, Program.InterfaceSlots);
    }
}

/* Class types, class instances and what may sit in each interface slot, for dynamic linkage */
static VOID
HcWriteInterfaces(
    _In_ HcProgram& Program,
    _In_ HcIr& Ir,
    _In_ const HC_SHADER_CODE& Code,
    _Inout_ HcChunkBuilder& Chunk)
{
    struct HC_INSTANCE
    {
        HC_VARIABLE* Variable;
        UINT Type;
        UINT Count;
        UINT Buffer;
    };
    std::vector<HC_INSTANCE> Instances;
    std::vector<UINT> Names;
    UINT InstanceRecords;
    UINT Types;
    UINT Records;

    for (HC_VARIABLE* Variable : Program.Globals)
    {
        const HC_TYPE* Leaf = Variable->Type;
        HC_INSTANCE Instance;

        while (Leaf->Shape == HcShapeArray)
            Leaf = Leaf->Element;
        if (Variable->Buffer == nullptr || Leaf->Shape != HcShapeStruct)
            continue;
        auto Found = std::find(Ir.ClassTypes.begin(), Ir.ClassTypes.end(), Leaf->Struct);

        if (Found == Ir.ClassTypes.end())
            continue;
        Instance.Variable = Variable;
        Instance.Type = (UINT)(Found - Ir.ClassTypes.begin());
        Instance.Count = Variable->Type->Shape == HcShapeArray ? Variable->Type->Count : 1;
        Instance.Buffer = 0;
        for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
        {
            if (Program.Buffers[Index] == Variable->Buffer && Code.BufferSlot[Index] != HC_NONE)
                Instance.Buffer = Code.BufferSlot[Index];
        }
        Instances.push_back(Instance);
    }

    Chunk.Reserve(36);
    Records = Chunk.Reserve((UINT)Ir.Interfaces.size() * 16);
    Types = Chunk.Reserve((UINT)Ir.ClassTypes.size() * 12);
    InstanceRecords = Chunk.Reserve((UINT)Instances.size() * 16);
    Chunk.Put(0, (UINT)Instances.size());
    Chunk.Put(4, (UINT)Ir.ClassTypes.size());
    Chunk.Put(8, (UINT)Ir.Interfaces.size());
    Chunk.Put(12, Program.InterfaceSlots);
    Chunk.Put(16, InstanceRecords);
    Chunk.Put(20, Types);
    Chunk.Put(24, Records);

    for (size_t Index = 0; Index < Ir.Interfaces.size(); Index++)
    {
        const HC_IR_INTERFACE& Interface = Ir.Interfaces[Index];
        UINT Record = Records + (UINT)Index * 16;
        UINT Ids = Chunk.Reserve((UINT)Interface.Classes.size() * 2);
        UINT Tables;

        Chunk.Align();
        Tables = Chunk.Reserve((UINT)Interface.Classes.size() * 4);
        for (size_t Class = 0; Class < Interface.Classes.size(); Class++)
        {
            USHORT Id = (USHORT)Interface.Classes[Class];

            memcpy(&Chunk.Data[Ids + Class * 2], &Id, sizeof(Id));
            Chunk.Put(Tables + (UINT)Class * 4, Interface.FirstTable + (UINT)Class);
        }
        Chunk.Put(Record, Interface.Variable->Size);
        Chunk.Put(Record + 4, (UINT)Interface.Classes.size());
        Chunk.Put(Record + 8, Ids);
        Chunk.Put(Record + 12, Tables);
    }

    for (size_t Index = 0; Index < Instances.size(); Index++)
    {
        UINT Record = InstanceRecords + (UINT)Index * 16;

        Chunk.Put(Record, Chunk.String(Instances[Index].Variable->Name));
        Chunk.Align();
        Chunk.PutWords(Record + 4, Instances[Index].Type, Instances[Index].Count);
        Chunk.PutWords(Record + 8, Instances[Index].Buffer, Instances[Index].Variable->Offset / 16);
        Chunk.PutWords(Record + 12, 0xFFFF, 0xFFFF);
    }

    for (size_t Index = 0; Index < Ir.ClassTypes.size(); Index++)
    {
        UINT Record = Types + (UINT)Index * 12;

        Chunk.Put(Record, Chunk.String(Ir.ClassTypes[Index]->Name));
        Chunk.Align();
        Chunk.PutWords(Record + 4, (UINT)Index, (HcBufferSize(Program.StructType(Ir.ClassTypes[Index])) + 15) / 16);
        Chunk.PutWords(Record + 8, 0, 0);
    }
}

static VOID
HcWriteSignature(
    _In_ const std::vector<HC_IR_ELEMENT>& Elements,
    _In_ BOOL Output,
    _In_ BOOL PixelOutput,
    _In_ BOOL Streams,
    _In_ BOOL Primitive,
    _Out_ HcChunkBuilder& Chunk)
{
    UINT Stride = Streams ? 28 : 24;
    std::vector<const HC_IR_ELEMENT*> Sorted;
    UINT List;

    for (const HC_IR_ELEMENT& Element : Elements)
    {
        /* A geometry shader lists the primitive ID it reads, without a register */
        if (!Element.Special || (Primitive && Element.SystemValue == D3D_NAME_PRIMITIVE_ID))
            Sorted.push_back(&Element);
    }

    std::stable_sort(Sorted.begin(), Sorted.end(), [](const HC_IR_ELEMENT* Left, const HC_IR_ELEMENT* Right) {
        UINT LeftRegister = Left->Special ? 0xFFFFFFFFu : Left->Register;
        UINT RightRegister = Right->Special ? 0xFFFFFFFFu : Right->Register;

        if (LeftRegister != RightRegister)
            return LeftRegister < RightRegister;
        return Left->FirstComponent < Right->FirstComponent;
    });

    Chunk.Reserve(8);
    Chunk.Put(0, (UINT)Sorted.size());
    Chunk.Put(4, 8);
    List = Chunk.Reserve((UINT)Sorted.size() * Stride);

    std::map<std::string, UINT> Names;
    for (size_t Index = 0; Index < Sorted.size(); Index++)
    {
        const HC_IR_ELEMENT* Element = Sorted[Index];
        UINT Record = List + (UINT)Index * Stride;
        UINT Mask = ((1u << Element->Components) - 1) << Element->FirstComponent;
        UINT Used = (Element->UsedMask << Element->FirstComponent) & Mask;
        UINT NameOffset;
        auto Found = Names.find(Element->Name);

        if (Found != Names.end())
        {
            NameOffset = Found->second;
        }
        else
        {
            NameOffset = Chunk.String(Element->Name);
            Names[Element->Name] = NameOffset;
        }

        /* Outputs record the components that are never written */
        if (Output)
            Used = 0xF & ~Used;

        /* SM5 geometry outputs start each element with its stream */
        if (Streams)
        {
            Chunk.Put(Record, 0);
            Record += 4;
        }

        Chunk.Put(Record, NameOffset);
        Chunk.Put(Record + 4, Element->Index);
        Chunk.Put(Record + 8, PixelOutput ? D3D_NAME_UNDEFINED : Element->SystemValue);
        Chunk.Put(Record + 12, Element->ComponentType);
        Chunk.Put(Record + 16, Element->Special ? 0xFFFFFFFFu : Element->Register);
        Chunk.Put(Record + 20, Mask | (Used << 8));
    }

    Chunk.Align();
}

static UINT
HcSystemValueForSignature(
    _In_ const HC_IR_ELEMENT& Element,
    _In_ BOOL Output,
    _In_ CHAR Stage)
{
    /* Pixel shader targets and depth are named in the output signature, other stages' inputs too */
    (VOID)Output;
    (VOID)Stage;
    return Element.SystemValue;
}

HRESULT
HcBuildContainer(
    _In_ HcProgram& Program,
    _In_ HcIr& Ir,
    _In_ const HC_SHADER_CODE& Code,
    _In_ const HC_TARGET& Target,
    _In_ const std::vector<BYTE>& Legacy,
    _Outptr_ ID3DBlob** Blob)
{
    HcContainerWriter Writer;
    HcRdefWriter Rdef(Program, Ir, Code, Target);
    HcChunkBuilder Inputs;
    HcChunkBuilder Outputs;
    HcChunkBuilder Patch;
    std::vector<UINT> Stat;
    HRESULT hr;

    /* System values that the vertex shader reads are not system values in its input signature */
    for (HC_IR_ELEMENT& Element : Ir.Inputs)
    {
        if (Target.Stage == 'v' && Element.SystemValue != D3D_NAME_VERTEX_ID && Element.SystemValue != D3D_NAME_INSTANCE_ID)
            Element.SystemValue = D3D_NAME_UNDEFINED;
        if (Target.Stage == 'p' && Element.SystemValue == D3D_NAME_TARGET)
            Element.SystemValue = D3D_NAME_UNDEFINED;
        (VOID)HcSystemValueForSignature(Element, FALSE, Target.Stage);

        /* Before d3dcompiler_47 a position in control points is no system value */
        if (Target.Stage == 'd' && Element.SystemValue == D3D_NAME_POSITION && HcVersion.Number < 47)
            Element.SystemValue = D3D_NAME_UNDEFINED;
    }
    for (HC_IR_ELEMENT& Element : Ir.Outputs)
    {
        if (Target.Stage == 'h' && Element.SystemValue == D3D_NAME_POSITION && HcVersion.Number < 47)
            Element.SystemValue = D3D_NAME_UNDEFINED;
    }

    Rdef.Build();
    HcWriteSignature(Ir.Inputs, FALSE, FALSE, FALSE, Target.Stage == 'g', Inputs);
    HcWriteSignature(Ir.Outputs, TRUE, Target.Stage == 'p', Target.Stage == 'g' && Target.Major >= 5, FALSE, Outputs);
    if (Target.Stage == 'h' || Target.Stage == 'd')
        HcWriteSignature(Ir.Patch, Target.Stage == 'h', FALSE, FALSE, FALSE, Patch);

    /* d3dcompiler_33 and 34 end the statistics before the sample frequency field */
    Stat.assign(Target.Major >= 5 ? 37 : HcVersion.Number <= 34 ? 28 : 29, 0);
    for (UINT Index = 0; Index < Stat.size() && Index < HcStatFieldCount; Index++)
        Stat[Index] = Code.Stat[Index];

    /* Feature level 9 shaders lead with the legacy program and put the reflection chunks last */
    if (!Legacy.empty())
    {
        hr = Writer.Add(HC_TAG_AON9, Legacy.data(), (UINT)Legacy.size());
        if (SUCCEEDED(hr))
            hr = Writer.Add(HC_TAG_SHDR, Code.Tokens.data(), (UINT)Code.Tokens.size() * sizeof(UINT));
        if (SUCCEEDED(hr))
            hr = Writer.Add(HC_TAG_STAT, Stat.data(), (UINT)Stat.size() * sizeof(UINT));
        if (SUCCEEDED(hr))
            hr = Writer.Add(HC_TAG_RDEF, Rdef.Chunk.Data.data(), Rdef.Chunk.Size());
        if (SUCCEEDED(hr))
            hr = Writer.Add(HC_TAG_ISGN, Inputs.Data.data(), Inputs.Size());
        if (SUCCEEDED(hr))
            hr = Writer.Add(HC_TAG_OSGN, Outputs.Data.data(), Outputs.Size());
        if (FAILED(hr))
            return hr;
        return Writer.ToBlob(HcHashRetailData, Blob);
    }

    hr = Writer.Add(HC_TAG_RDEF, Rdef.Chunk.Data.data(), Rdef.Chunk.Size());
    if (SUCCEEDED(hr))
        hr = Writer.Add(HC_TAG_ISGN, Inputs.Data.data(), Inputs.Size());
    if (SUCCEEDED(hr) && Target.Stage == 'd')
        hr = Writer.Add(HC_TAG_PCSG, Patch.Data.data(), Patch.Size());
    if (SUCCEEDED(hr))
        hr = Writer.Add(Target.Stage == 'g' && Target.Major >= 5 ? HC_TAG_OSG5 : HC_TAG_OSGN, Outputs.Data.data(), Outputs.Size());
    if (SUCCEEDED(hr) && Target.Stage == 'h')
        hr = Writer.Add(HC_TAG_PCSG, Patch.Data.data(), Patch.Size());
    if (SUCCEEDED(hr) && !Ir.Interfaces.empty())
    {
        HcChunkBuilder Interfaces;

        HcWriteInterfaces(Program, Ir, Code, Interfaces);
        hr = Writer.Add(HC_TAG_IFCE, Interfaces.Data.data(), Interfaces.Size());
    }
    if (SUCCEEDED(hr))
        hr = Writer.Add(Target.Major >= 5 || Target.Stage == 'c' ? HC_TAG_SHEX : HC_TAG_SHDR, Code.Tokens.data(), (UINT)Code.Tokens.size() * sizeof(UINT));
    if (SUCCEEDED(hr) && Code.Requires != 0)
        hr = Writer.Add(HC_TAG_SFI0, &Code.Requires, sizeof(Code.Requires));
    if (SUCCEEDED(hr))
        hr = Writer.Add(HC_TAG_STAT, Stat.data(), (UINT)Stat.size() * sizeof(UINT));
    if (FAILED(hr))
        return hr;

    return Writer.ToBlob(HcHashRetailData, Blob);
}
