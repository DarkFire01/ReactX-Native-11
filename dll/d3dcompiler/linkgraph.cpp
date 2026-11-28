/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Links a function linking graph into a shader model 4 or 5 shader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "diag.hpp"
#include "linker.hpp"

#define HC_LINKER "ID3D11Linker::Link: "

/* Register index of an element that lives in a dedicated register such as oDepth */
#define HC_LINK_DEDICATED 0x7FFFFFFF

#define HC_NO_COMPONENT 0xFF

/* Highest source registers a library function may declare */
#define HC_LINK_SOURCE_BUFFERS 256
#define HC_LINK_SOURCE_SAMPLERS 128
#define HC_LINK_SOURCE_UAVS 512
#define HC_LINK_SOURCE_RESOURCES 2048

/* RDEF layout the linker understands */
#define HC_RDEF_HEADER_SIZE 60
#define HC_RDEF_BUFFER_SIZE 24
#define HC_RDEF_BINDING_SIZE 32
#define HC_RDEF_VARIABLE_SIZE 40
#define HC_RDEF_TYPE_SIZE 36
#define HC_RDEF_MEMBER_SIZE 12

/* Binding kinds, ordered the way the reflection lists them */
enum HC_LINK_VIEW_KIND
{
    HcViewSampler,
    HcViewResource,
    HcViewUav,
    HcViewBuffer,
};

/* Register the linker tracks, with which components are live */
struct HC_LINK_REG
{
    UINT Index = MAXUINT;
    UCHAR Live[4] = {};
    UCHAR Order[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };
    UCHAR Wide[4] = {};
    UINT Type = 0xFF;
    UINT Count = 0;
    UINT WideCount = 0;
    BOOL Whole = FALSE;
    BOOL Marked = FALSE;
    BOOL Reduced = FALSE;
    BOOL Valid = FALSE;
    UINT MinPrecision = 0;

    VOID Refresh(VOID);
    VOID SetLive(_In_ UINT Component);
    VOID SetWide(_In_ UINT Component, _In_ BOOL Value);
    HRESULT Check(VOID) const;
    VOID Claim(_In_ UINT Register, _In_ UINT RegisterType, _In_ UINT Precision);
    UINT LiveMask(VOID) const;
};

VOID
HC_LINK_REG::Refresh(VOID)
{
    Count = 0;
    WideCount = 0;
    for (UINT Component = 0; Component < 4; Component++)
    {
        Order[Component] = HC_NO_COMPONENT;
    }
    for (UINT Component = 0; Component < 4; Component++)
    {
        if (Live[Component])
            Order[Count++] = (UCHAR)Component;
        if (Wide[Component])
            WideCount++;
    }
}

VOID
HC_LINK_REG::SetLive(
    _In_ UINT Component)
{
    if (Live[Component])
        return;
    Live[Component] = TRUE;
    Refresh();
}

VOID
HC_LINK_REG::SetWide(
    _In_ UINT Component,
    _In_ BOOL Value)
{
    if ((Wide[Component] != 0) == (Value != FALSE))
        return;
    Wide[Component] = Value ? TRUE : FALSE;
    Refresh();
}

HRESULT
HC_LINK_REG::Check(VOID) const
{
    UINT LiveCount = 0;
    UINT Wides = 0;

    if (!Valid || Type > D3D10_SB_OPERAND_TYPE_OUTPUT)
        return E_FAIL;

    for (UINT Component = 0; Component < 4; Component++)
    {
        if (Live[Component])
            LiveCount++;
        if (Wide[Component])
        {
            if (!Live[Component])
                return E_FAIL;
            Wides++;
        }
        if (Order[Component] != HC_NO_COMPONENT && !Live[Order[Component]])
            return E_FAIL;
    }

    if (LiveCount != Count || Wides != WideCount)
        return E_FAIL;
    if ((Wide[0] || Wide[1]) && Wide[0] != Wide[1])
        return E_FAIL;
    if ((Wide[2] || Wide[3]) && Wide[2] != Wide[3])
        return E_FAIL;
    return S_OK;
}

VOID
HC_LINK_REG::Claim(
    _In_ UINT Register,
    _In_ UINT RegisterType,
    _In_ UINT Precision)
{
    Index = Register;
    Type = RegisterType;
    MinPrecision = Precision;
    Valid = TRUE;
}

UINT
HC_LINK_REG::LiveMask(VOID) const
{
    UINT Mask = 0;

    for (UINT Component = 0; Component < 4; Component++)
    {
        if (Live[Component])
            Mask |= 1u << Component;
    }
    return Mask;
}

/* Where a function's register lands in the linked shader */
struct HC_LINK_MAP
{
    UINT Register = MAXUINT;
    UCHAR Component[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };
    UINT Type = 0xFF;
    UINT MinPrecision = 0;
};

/* One temp register of the linked shader and when each component is last read */
struct HC_LINK_SLOT
{
    UINT Count = 0;
    UINT LastUse[4] = {};
    UCHAR Taken[4] = {};
};

struct HC_LINK_NODE;

struct HC_LINK_PARAM
{
    HC_LINK_NODE* Owner = nullptr;
    HC_GRAPH_PARAMETER* Graph = nullptr;
    D3D_SHADER_VARIABLE_TYPE Type = D3D_SVT_VOID;
    D3D_SHADER_VARIABLE_CLASS Class = D3D_SVC_SCALAR;
    UINT Rows = 0;
    UINT Columns = 0;
    UINT Interpolation = 0;
    UINT Flags = 0;
    UINT FirstInRegister = 0;
    UINT FirstInComponent = 0;
    UINT FirstOutRegister = 0;
    UINT FirstOutComponent = 0;

    /* Signature parameters only */
    const HC_LINK_SEMANTIC* Rules = nullptr;
    const char* Canonical = nullptr;
    UINT BaseLength = 0;
    UINT SemanticIndex = 0;
    UINT Operand = 0;
    BOOL Fixed = FALSE;
    UINT PackClass = 0;
    BOOL Dedicated = FALSE;

    /* Registers the value is read from and written to, per row */
    HC_LINK_REG Consumer[4];
    HC_LINK_REG Producer[4];
    BOOL ConsumerShared[4] = {};
    BOOL ProducerShared[4] = {};

    const char* SemanticName(VOID) const { return Graph->HasSemantic ? Graph->Semantic.c_str() : nullptr; }
};

struct HC_LINK_NODE
{
    HcGraphNode* Graph = nullptr;
    UINT Position = 0;
    HcBoundModule* Instance = nullptr;
    HcLibraryFunction* Function = nullptr;
    const UINT* Code = nullptr;
    UINT CodeLength = 0;
    const BYTE* Rdef = nullptr;
    UINT RdefSize = 0;
    const BYTE* Legacy = nullptr;
    std::vector<HC_LINK_PARAM> Params;
    std::vector<HC_LINK_REG> Regs[3];
    std::vector<HC_LINK_MAP> Maps[3];
    std::vector<UINT> Labels;
    UINT Subroutine = MAXUINT;
    UINT InputRows = 0;
    UINT OutputRows = 0;
    UINT ImmediateBase = 0;

    BOOL IsInput(VOID) const { return Graph->Kind == HcNodeInput; }
    BOOL IsOutput(VOID) const { return Graph->Kind == HcNodeOutput; }
};

/* A resource, sampler, UAV or constant buffer the linked shader reflects */
struct HC_LINK_BINDING
{
    HC_LINK_NODE* Node;
    UINT Binding;
    UINT Buffer;
    UINT Slot;
    UINT Count;
    UINT Offset;
    UINT Kind;
    BOOL AsUav;
};

struct HC_LINK_BUFFER
{
    BOOL Used = FALSE;
    UINT Size = 0;
    UINT Access = 0;
    BOOL ClipPlane = FALSE;
};

struct HC_LINK_SAMPLER
{
    BOOL Used = FALSE;
    UINT Mode = 0;
};

struct HC_LINK_ARRAY
{
    UINT Size = 0;
    UINT Mask = 0;
};

/* String and table pool of an RDEF or signature chunk */
class HcLinkPool
{
public:
    UINT Add(_In_reads_bytes_(Size) const void* Data, _In_ UINT Size, _In_ BOOL Align, _In_ BOOL Share);
    UINT AddString(_In_z_ const char* Text, _In_ BOOL Share) { return Add(Text, (UINT)strlen(Text) + 1, FALSE, Share); }
    VOID Patch(_In_ UINT Offset, _In_reads_bytes_(Size) const void* Data, _In_ UINT Size);
    VOID PatchUint(_In_ UINT Offset, _In_ UINT Value) { Patch(Offset, &Value, sizeof(Value)); }
    std::vector<BYTE> Finish(VOID) const;

private:
    struct HC_POOL_BLOCK
    {
        UINT Offset;
        UINT Size;
        BOOL Shared;
    };

    std::vector<BYTE> Bytes;
    std::vector<HC_POOL_BLOCK> Blocks;
};

UINT
HcLinkPool::Add(
    _In_reads_bytes_(Size) const void* Data,
    _In_ UINT Size,
    _In_ BOOL Align,
    _In_ BOOL Share)
{
    HC_POOL_BLOCK Block;

    if (Share)
    {
        for (const HC_POOL_BLOCK& Existing : Blocks)
        {
            if (Existing.Shared && Existing.Size == Size && memcmp(&Bytes[Existing.Offset], Data, Size) == 0)
                return Existing.Offset;
        }
    }

    if (Align)
    {
        while (Bytes.size() & 3)
            Bytes.push_back(0xAB);
    }

    Block.Offset = (UINT)Bytes.size();
    Block.Size = Size;
    Block.Shared = Share;
    Blocks.push_back(Block);
    Bytes.insert(Bytes.end(), (const BYTE*)Data, (const BYTE*)Data + Size);
    return Block.Offset;
}

VOID
HcLinkPool::Patch(
    _In_ UINT Offset,
    _In_reads_bytes_(Size) const void* Data,
    _In_ UINT Size)
{
    memcpy(&Bytes[Offset], Data, Size);
}

std::vector<BYTE>
HcLinkPool::Finish(VOID) const
{
    std::vector<BYTE> Result = Bytes;

    while (Result.size() & 3)
        Result.push_back(0xAB);
    return Result;
}

/* Heap sort as the reflection and signature writers order their tables */
template <typename T, typename C>
static VOID
HcLinkHeapSort(
    _Inout_ std::vector<T>* Items,
    _In_ C Compare)
{
    std::vector<T>& A = *Items;
    UINT Count = (UINT)A.size();

    if (Count < 2)
        return;

    auto Sift = [&](UINT Start, UINT Limit, T Value)
    {
        UINT Hole = Start;
        UINT Child = 2 * Start + 1;

        while (Child < Limit)
        {
            if (Child + 1 < Limit && Compare(A[Child + 1], A[Child]) > 0)
                Child++;
            if (Compare(A[Child], Value) <= 0)
                break;
            A[Hole] = A[Child];
            Hole = Child;
            Child = 2 * Child + 1;
        }
        A[Hole] = Value;
    };

    for (UINT Start = Count / 2; Start-- > 0;)
        Sift(Start, Count, A[Start]);

    for (UINT Last = Count - 1; Last > 0; Last--)
    {
        T Value = A[Last];

        A[Last] = A[0];
        Sift(0, Last, Value);
    }
}

static D3D_REGISTER_COMPONENT_TYPE
HcLinkComponentType(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D_SVT_BOOL:
        case D3D_SVT_UINT:
        case D3D_SVT_UINT8:
        case D3D_SVT_MIN16UINT:
            return D3D_REGISTER_COMPONENT_UINT32;
        case D3D_SVT_INT:
        case D3D_SVT_MIN12INT:
        case D3D_SVT_MIN16INT:
            return D3D_REGISTER_COMPONENT_SINT32;
        case D3D_SVT_FLOAT:
        case D3D_SVT_MIN10FLOAT:
        case D3D_SVT_MIN16FLOAT:
            return D3D_REGISTER_COMPONENT_FLOAT32;
    }

    return D3D_REGISTER_COMPONENT_UNKNOWN;
}

/* Operand minimum precision of a variable type */
static UINT
HcLinkMinPrecision(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D_SVT_MIN10FLOAT:
            return D3D11_SB_OPERAND_MIN_PRECISION_FLOAT_2_8;
        case D3D_SVT_MIN16FLOAT:
            return D3D11_SB_OPERAND_MIN_PRECISION_FLOAT_16;
        case D3D_SVT_MIN12INT:
        case D3D_SVT_MIN16INT:
            return D3D11_SB_OPERAND_MIN_PRECISION_SINT_16;
        case D3D_SVT_UINT8:
        case D3D_SVT_MIN16UINT:
            return D3D11_SB_OPERAND_MIN_PRECISION_UINT_16;
    }

    return D3D11_SB_OPERAND_MIN_PRECISION_DEFAULT;
}

/* Bool and int travel as uint when deciding whether two values can share a register */
static UINT
HcLinkPassingType(
    _In_ UINT Type)
{
    return Type == D3D_SVT_BOOL || Type == D3D_SVT_INT ? D3D_SVT_UINT : Type;
}

/* Registers with no index, like oDepth */
static BOOL
HcLinkIsSpecialRegister(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        case D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL:
            return TRUE;
    }

    return FALSE;
}

static BOOL
HcLinkIsScalarRegister(
    _In_ UINT Type)
{
    return Type == D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH || Type == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL ||
           Type == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL;
}

static UINT
HcLinkBitCount(
    _In_ UINT Mask)
{
    UINT Count = 0;

    for (UINT Component = 0; Component < 4; Component++)
        Count += (Mask >> Component) & 1;
    return Count;
}

/* Name with the trailing index digits removed, as a length */
static UINT
HcLinkBaseLength(
    _In_z_ const char* Name)
{
    UINT Length = (UINT)strlen(Name);

    while (Length > 0 && isdigit((unsigned char)Name[Length - 1]))
        Length--;
    return Length;
}

static BOOL
HcLinkValidSemantic(
    _In_opt_z_ const char* Name)
{
    size_t Length;

    if (Name == nullptr)
        return FALSE;

    Length = strlen(Name);
    if (Length == 0 || Length + 1 >= 64 || (!isalpha((unsigned char)Name[0]) && Name[0] != '_'))
        return FALSE;

    for (size_t Index = 0; Index < Length; Index++)
    {
        if (!isalpha((unsigned char)Name[Index]) && !isdigit((unsigned char)Name[Index]) && Name[Index] != '_')
            return FALSE;
    }

    return TRUE;
}

/* Rules for a semantic; the entry with no name catches everything the table does not list */
static const HC_LINK_SEMANTIC*
HcLinkFindSemantic(
    _In_ const HC_LINK_SEMANTIC* const* Table,
    _In_z_ const char* Name)
{
    UINT Length = HcLinkBaseLength(Name);

    for (UINT Index = 0;; Index++)
    {
        if (Table[Index]->Name == nullptr)
            return Table[Index];
        if (_strnicmp(Table[Index]->Name, Name, Length) == 0)
            return Table[Index];
    }
}

static UINT
HcReadAt(
    _In_ const BYTE* Base,
    _In_ UINT Offset)
{
    return HcReadUint(Base + Offset);
}

/* All the state one Link of a function linking graph needs */
class HcGraphLinker
{
public:
    HcGraphLinker(
        _In_ HcFunctionLinker* Owner)
        : Linker(Owner)
    {
    }

    HRESULT Run(_Inout_ HcContainerWriter* Writer);

private:
    HRESULT Fail(_In_ UINT Number, _In_z_ _Printf_format_string_ PCSTR Format, ...);
    HRESULT PrepareNodes(VOID);
    HRESULT CheckPrototypes(VOID);
    HRESULT CollectBindings(VOID);
    HRESULT AddBinding(_In_ const HC_LINK_BINDING& Binding);
    HRESULT FinalizeSignature(_In_ BOOL Input);
    HRESULT PackSignature(_In_ HC_LINK_NODE* Node, _In_ BOOL Input, _In_ UINT Limit, _In_ BOOL Share);
    HRESULT AnalyzeFunctions(VOID);
    HRESULT AnalyzeOperands(_Inout_ HC_LINK_NODE* Node, _In_ const HC_LINK_SM4& Instruction);
    HRESULT RecordView(_Inout_ HC_LINK_NODE* Node, _In_reads_(Length) const UINT* Tokens, _In_ UINT Length);
    HRESULT AllocateRegisters(VOID);
    HRESULT EnsureRegister(_Inout_ HC_LINK_REG* Reg, _In_ UINT LastUse, _In_ UINT Count, _In_ BOOL WideLow,
                           _In_ BOOL WideHigh, _In_ UINT Precision, _In_ BOOL Whole);
    HRESULT EnsureRegisterLayout(_Inout_ HC_LINK_REG* Reg, _In_ UINT LastUse, _In_ UINT Precision, _In_ BOOL Whole);
    VOID FreeRegisters(_In_ UINT Position);
    HRESULT EmitCode(_Inout_ HcContainerWriter* Writer);
    VOID EmitDeclarations(VOID);
    VOID EmitMov(_In_ const HC_LINK_REG& Destination, _In_reads_(4) const UCHAR* DestinationLanes,
                 _In_ const HC_LINK_REG& Source, _In_reads_(4) const UCHAR* SourceLanes);
    VOID EmitNodeMovs(_In_ HC_LINK_NODE* Node, _In_ BOOL Direct);
    HRESULT EmitFunction(_In_ HC_LINK_NODE* Node, _In_ BOOL Body);
    HRESULT RemapInstruction(_In_ HC_LINK_NODE* Node, _Inout_ HC_LINK_SM4* Instruction);
    HRESULT RemapOperand(_In_ HC_LINK_NODE* Node, _In_ const HC_LINK_SM4& Instruction, _In_ UINT Index,
                         _In_ UINT DestinationMask, _In_reads_(4) const UCHAR* Lanes, _Inout_ HC_LINK_OPND* Operand);
    VOID EmitClipPlanes(VOID);
    HRESULT EmitSignature(_Inout_ HcContainerWriter* Writer, _In_ BOOL Input);
    HRESULT EmitReflection(_Inout_ HcContainerWriter* Writer);
    VOID EmitBuffer(_Inout_ HcLinkPool* Pool, _In_ const HC_LINK_BINDING& Binding, _In_ UINT Entry, _In_ UINT BufferTable);
    UINT EmitType(_Inout_ HcLinkPool* Pool, _In_ const HC_LINK_NODE* Node, _In_ UINT TypeOffset);
    HRESULT EmitTrailer(_Inout_ HcContainerWriter* Writer);
    UINT ReadMask(_In_ const HC_LINK_NODE* Node, _In_ const HC_LINK_SM4& Instruction, _In_ UINT Index, _In_ UINT DestinationMask);
    const char* NamespaceOf(_In_ const HC_LINK_NODE* Node) const;
    HC_LINK_PARAM* SourceOf(_In_ const HC_GRAPH_EDGE* Edge);
    HC_LINK_PARAM* DestinationOf(_In_ const HC_GRAPH_EDGE* Edge);

    HcFunctionLinker* Linker;
    const HC_LINK_PROFILE* Profile = nullptr;
    HcCallGraph* Graph = nullptr;
    std::vector<HC_LINK_NODE> Nodes;
    std::vector<HC_LINK_BINDING> Bindings;
    UINT BufferCount = 0;
    UINT ClipBufferCount = 0;
    std::vector<HC_LINK_BUFFER> Buffers;
    std::vector<HC_LINK_SAMPLER> Samplers;
    std::vector<HC_LINK_ARRAY> Arrays;
    std::vector<UINT> Immediates;
    UINT ImmediateCount = 0;
    UINT GlobalFlags = 0;
    BOOL MinPrecision = FALSE;
    BOOL SampleFrequency = FALSE;
    BOOL PendingLoad = FALSE;
    HC_LINK_PARAM* PositionParam = nullptr;
    UINT LegacyPosition = MAXUINT;
    UINT InputElements = 0;
    UINT OutputElements = 0;
    std::vector<HC_LINK_SLOT> Slots;
    INT HighestLive = -1;
    INT HighestUsed = -1;
    UINT NextLabel = 0;
    UINT Movs = 0;
    UINT Calls = 0;
    UINT TempCount = 0;
    UINT ArrayRegisters = 0;
    UINT Declarations = 0;
    std::vector<UINT> Code;
};

HRESULT
HcGraphLinker::Fail(
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;
    std::string Text;

    va_start(Arguments, Format);
    Text = HcFormatV(Format, Arguments);
    va_end(Arguments);
    return Linker->Error(Number, "%s", Text.c_str());
}

const char*
HcGraphLinker::NamespaceOf(
    _In_ const HC_LINK_NODE* Node) const
{
    return Node->Graph->Namespace.c_str();
}

HC_LINK_PARAM*
HcGraphLinker::SourceOf(
    _In_ const HC_GRAPH_EDGE* Edge)
{
    for (HC_LINK_NODE& Node : Nodes)
    {
        if (Node.Graph == Edge->Source->Node)
            return &Node.Params[Edge->Source->Index];
    }
    return nullptr;
}

HC_LINK_PARAM*
HcGraphLinker::DestinationOf(
    _In_ const HC_GRAPH_EDGE* Edge)
{
    for (HC_LINK_NODE& Node : Nodes)
    {
        if (Node.Graph == Edge->Destination->Node)
            return &Node.Params[Edge->Destination->Index];
    }
    return nullptr;
}

HRESULT
HcGraphLinker::PrepareNodes(VOID)
{
    UINT Count = (UINT)Graph->Nodes.size();

    if (Count < 2)
        return E_FAIL;

    Nodes.resize(Count);
    for (UINT Position = 0; Position < Count; Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        HcGraphNode* Source = Graph->Nodes[Position];

        Node.Graph = Source;
        Node.Position = Position;
        Node.Params.resize(Source->Parameters.size());
        for (UINT Index = 0; Index < Source->Parameters.size(); Index++)
        {
            HC_LINK_PARAM& Param = Node.Params[Index];
            HC_GRAPH_PARAMETER& From = Source->Parameters[Index];

            Param.Owner = &Node;
            Param.Graph = &From;
            Param.Type = From.Type;
            Param.Class = From.Class;
            Param.Rows = From.Rows;
            Param.Columns = From.Columns;
            Param.Interpolation = From.Interpolation;
            Param.Flags = From.Flags;
            Param.FirstInRegister = From.FirstInRegister;
            Param.FirstInComponent = From.FirstInComponent & 0xFF;
            Param.FirstOutRegister = From.FirstOutRegister;
            Param.FirstOutComponent = From.FirstOutComponent & 0xFF;
        }
    }

    /* Each call resolves against the first library instance with its namespace that has the function */
    for (UINT Position = 1; Position + 1 < Count; Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];

        for (HcBoundModule* Library : Linker->Libraries)
        {
            if (Library->Kind != HcInstanceLibrary || Library->Module == nullptr || Library->Module->Library == nullptr)
                continue;
            if (Library->Namespace != Node.Graph->Namespace)
                continue;

            Node.Function = Library->Module->Library->FindFunction(Node.Graph->Function.c_str());
            if (Node.Function != nullptr)
            {
                Node.Instance = Library;
                break;
            }
        }

        if (Node.Function == nullptr)
        {
            return Fail(HC_LINK_E_MISSING_FUNCTION, HC_LINKER "function '%s::%s' is not found in registered module instances",
                        NamespaceOf(&Node), Node.Graph->Function.c_str());
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::CheckPrototypes(VOID)
{
    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        const char* Space = NamespaceOf(&Node);
        const char* Name = Node.Graph->Function.c_str();
        HcLibraryFunction* Function = Node.Function;

        if (Node.Params.size() != Function->Parameters.size())
            return Fail(HC_LINK_E_PROTOTYPE, HC_LINKER "function '%s::%s' prototype does not match function signature", Space, Name);

        for (UINT Index = 0; Index < Function->Parameters.size(); Index++)
        {
            const D3D12_PARAMETER_DESC& Desc = Function->Parameters[Index].Desc;
            const HC_GRAPH_PARAMETER& Param = Node.Graph->Parameters[Index];
            const char* Semantic = Param.HasSemantic ? Param.Semantic.c_str() : nullptr;
            UINT Rows = Desc.Class == D3D_SVC_MATRIX_COLUMNS ? Desc.Columns : Desc.Rows;
            UINT Columns = Desc.Class == D3D_SVC_MATRIX_COLUMNS ? Desc.Rows : Desc.Columns;

            if ((Desc.SemanticName == nullptr) != (Semantic == nullptr) ||
                (Semantic != nullptr && strcmp(Desc.SemanticName, Semantic) != 0))
            {
                return Fail(HC_LINK_E_PROTOTYPE,
                            HC_LINKER "function '%s::%s' prototype and signature semantics do not match for parameter %u", Space,
                            Name, Index);
            }
            if ((UINT)Desc.Flags != (UINT)Param.Flags)
            {
                return Fail(HC_LINK_E_PROTOTYPE,
                            HC_LINKER "function '%s::%s' prototype and signature flags do not match for parameter %u", Space, Name,
                            Index);
            }
            if (Desc.Class != Param.Class || Desc.Type != Param.Type || Columns != Param.Columns || Rows != Param.Rows ||
                Desc.FirstInComponent != Param.FirstInComponent || Desc.FirstOutComponent != Param.FirstOutComponent)
            {
                return Fail(HC_LINK_E_PROTOTYPE,
                            HC_LINKER "function '%s::%s' prototype and signature types do not match for parameter %u", Space, Name,
                            Index);
            }
        }
    }

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        const HcContainer& Container = Node.Function->Container;
        const BYTE* Data;
        UINT Size;

        if (!Container.Lookup(HC_TAG_SHEX, &Data, &Size) && !Container.Lookup(HC_TAG_SHDR, &Data, &Size))
            return E_FAIL;
        if (Size < 8)
            return E_FAIL;
        Node.Code = (const UINT*)Data;
        Node.CodeLength = std::min(HcReadUint(Data + 4), Size / 4);

        if (!Container.Lookup(HC_TAG_RDEF, &Node.Rdef, &Node.RdefSize))
            return E_FAIL;

        if (Linker->Target->Legacy != nullptr)
        {
            const HC_LINK_PROFILE* Legacy = Linker->Target->Legacy;
            UINT Version;

            Node.Legacy = nullptr;
            for (UINT Index = 0; Index < Container.GetChunkCount(); Index++)
            {
                const BYTE* Chunk = Container.GetData(Index);
                UINT Program;

                if (Container.GetTag(Index) != HC_TAG_AON9 || Container.GetSize(Index) < 0x24)
                    continue;
                Program = HcReadUint(Chunk + 4) >> 16;
                if ((Program == 0xFFFE && Legacy->ProgramType == D3D10_SB_VERTEX_SHADER) ||
                    (Program == 0xFFFF && Legacy->ProgramType == D3D10_SB_PIXEL_SHADER))
                {
                    Node.Legacy = Chunk;
                    break;
                }
            }

            if (Node.Legacy == nullptr)
            {
                return Fail(HC_LINK_E_LEGACY_BLOB,
                            HC_LINKER "function '%s::%s' is missing a legacy shader blob necessary to link '%s' target",
                            NamespaceOf(&Node), Node.Graph->Function.c_str(), Linker->TargetName.c_str());
            }

            Version = HcReadUint(Node.Legacy + HcReadUint(Node.Legacy + 4 + 8));
            if (((Version >> 8) & 0xFF) != Legacy->Major || (Version & 0xFF) > Legacy->Minor)
            {
                return Fail(HC_LINK_E_VERSION,
                            HC_LINKER "function '%s::%s' legacy byte code (version '%u.%u') cannot be used to link shader target '%s'",
                            NamespaceOf(&Node), Node.Graph->Function.c_str(), (Version >> 8) & 0xFF, Version & 0xFF,
                            Linker->Target->Name);
            }
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::AddBinding(
    _In_ const HC_LINK_BINDING& Binding)
{
    Bindings.push_back(Binding);
    return S_OK;
}

/* Name of a binding of a node's RDEF */
static const char*
HcLinkBindingName(
    _In_ const HC_LINK_NODE* Node,
    _In_ UINT Binding)
{
    UINT Table = HcReadAt(Node->Rdef, 12);

    return (const char*)Node->Rdef + HcReadAt(Node->Rdef, Table + HC_RDEF_BINDING_SIZE * Binding);
}

/* Checks a remapped register range is contiguous and consistent */
static BOOL
HcLinkRangeMapped(
    _In_ const std::vector<HC_VIEW_BINDING>& Table,
    _In_ UINT First,
    _In_ UINT Count,
    _In_ BOOL CheckUav)
{
    UINT Base = Table[First].Slot;
    BOOL Mapped = Base != HC_BIND_UNUSED && Base != HC_BIND_PENDING;

    for (UINT Index = 1; Index < Count; Index++)
    {
        if (Table[First + Index].Slot != Base + Index)
            Mapped = FALSE;
        if (CheckUav && Table[First + Index].AsUav != Table[First].AsUav)
            Mapped = FALSE;
    }

    return Mapped;
}

HRESULT
HcGraphLinker::CollectBindings(VOID)
{
    UINT Kept;

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        HcBoundModule* Instance = Node.Instance;
        const BYTE* Rdef = Node.Rdef;
        const char* Space = NamespaceOf(&Node);
        const char* Name = Node.Graph->Function.c_str();
        UINT BindingCount;
        UINT BindingTable;

        if (Node.RdefSize < HC_RDEF_HEADER_SIZE - 4 || HcReadAt(Rdef, 28) != HC_FOURCC('R', 'D', '1', '1') ||
            HcReadAt(Rdef, 32) != HC_RDEF_HEADER_SIZE || HcReadAt(Rdef, 36) != HC_RDEF_BUFFER_SIZE ||
            HcReadAt(Rdef, 40) != HC_RDEF_VARIABLE_SIZE - 8 || HcReadAt(Rdef, 44) != HC_RDEF_VARIABLE_SIZE ||
            HcReadAt(Rdef, 48) != HC_RDEF_TYPE_SIZE || HcReadAt(Rdef, 52) != HC_RDEF_MEMBER_SIZE)
        {
            return E_FAIL;
        }

        BindingCount = HcReadAt(Rdef, 8);
        BindingTable = HcReadAt(Rdef, 12);
        for (UINT Index = 0; Index < BindingCount; Index++)
        {
            const BYTE* Entry = Rdef + BindingTable + HC_RDEF_BINDING_SIZE * Index;
            UINT Type = HcReadUint(Entry + 4);
            UINT Point = HcReadUint(Entry + 20);
            UINT Count = HcReadUint(Entry + 24);
            HC_LINK_BINDING Binding = {};

            Binding.Node = &Node;
            Binding.Binding = Index;
            Binding.Buffer = MAXUINT;

            switch (Type)
            {
                case D3D_SIT_CBUFFER:
                case D3D_SIT_TBUFFER:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                {
                    UINT Declared = HcReadAt(Rdef, 0);
                    UINT BufferTable = HcReadAt(Rdef, 4);

                    for (UINT Buffer = 0; Buffer < Declared; Buffer++)
                    {
                        const char* BufferName = (const char*)Rdef + HcReadAt(Rdef, BufferTable + HC_RDEF_BUFFER_SIZE * Buffer);

                        if (strcmp(BufferName, (const char*)Rdef + HcReadUint(Entry)) == 0)
                        {
                            Binding.Buffer = Buffer;
                            BufferCount++;
                            break;
                        }
                    }
                    break;
                }
            }

            if (Type == D3D_SIT_CBUFFER)
            {
                const HC_BUFFER_BINDING* Remap;

                if (Point >= Instance->ConstantBuffers.size())
                    return E_FAIL;
                Remap = &Instance->ConstantBuffers[Point];
                if (Remap->Slot == HC_BIND_PENDING || Remap->Slot == HC_BIND_UNUSED)
                {
                    return Fail(HC_LINK_E_BUFFER,
                                HC_LINKER "remapping has not been specified for cbuffer slot %u in function '%s::%s'", Point, Space,
                                Name);
                }
                if (Remap->Slot >= Profile->BufferSlots)
                {
                    return Fail(HC_LINK_E_BUFFER,
                                HC_LINKER "cbuffer slot %u in function '%s::%s' maps to real slot %u that is too big (max=%u)", Point,
                                Space, Name, Remap->Slot, Profile->BufferSlots);
                }

                Binding.Slot = Remap->Slot;
                Binding.Count = 1;
                Binding.Offset = 16 * Remap->Offset;
                Binding.Kind = HcViewBuffer;
                AddBinding(Binding);
                continue;
            }

            switch (Type)
            {
                case D3D_SIT_TBUFFER:
                case D3D_SIT_TEXTURE:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_BYTEADDRESS:
                    if (Point + Count >= Instance->Resources.size())
                        return E_FAIL;
                    if (!HcLinkRangeMapped(Instance->Resources, Point, Count, TRUE))
                    {
                        return Fail(HC_LINK_E_RESOURCE,
                                    HC_LINKER "illegal remapping specified for resource slot range [%u, %u] in function '%s::%s'", Point,
                                    Point + Count - 1, Space, Name);
                    }
                    Binding.Slot = Instance->Resources[Point].Slot;
                    Binding.Count = Count;
                    Binding.AsUav = Instance->Resources[Point].AsUav;
                    Binding.Kind = Binding.AsUav ? HcViewUav : HcViewResource;
                    AddBinding(Binding);
                    break;
                case D3D_SIT_SAMPLER:
                    if (Point + Count >= Instance->Samplers.size())
                        return E_FAIL;
                    if (!HcLinkRangeMapped(Instance->Samplers, Point, Count, FALSE))
                    {
                        return Fail(HC_LINK_E_SAMPLER,
                                    HC_LINKER "illegal remapping specified for sampler slot range [%u, %u] in function '%s::%s'", Point,
                                    Point + Count - 1, Space, Name);
                    }
                    Binding.Slot = Instance->Samplers[Point].Slot;
                    Binding.Count = Count;
                    Binding.Kind = HcViewSampler;
                    AddBinding(Binding);
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    if (Point + Count >= Instance->Uavs.size())
                        return E_FAIL;
                    if (!HcLinkRangeMapped(Instance->Uavs, Point, Count, FALSE))
                    {
                        return Fail(HC_LINK_E_RESOURCE,
                                    HC_LINKER "illegal remapping specified for UAV slot range [%u, %u] in function '%s::%s'", Point,
                                    Point + Count - 1, Space, Name);
                    }
                    Binding.Slot = Instance->Uavs[Point].Slot;
                    Binding.Count = Count;
                    Binding.Kind = HcViewUav;
                    AddBinding(Binding);
                    break;
            }
        }
    }

    /* Ordered by namespace and name first; ties across instances are not reported */
    HcLinkHeapSort(&Bindings, [](const HC_LINK_BINDING& Left, const HC_LINK_BINDING& Right) -> int
    {
        int Order;

        if (Left.Node->Instance != Right.Node->Instance)
        {
            Order = strcmp(Left.Node->Instance->Namespace.c_str(), Right.Node->Instance->Namespace.c_str());
            if (Order != 0)
                return Order < 0 ? -1 : 1;
        }

        Order = strcmp(HcLinkBindingName(Left.Node, Left.Binding), HcLinkBindingName(Right.Node, Right.Binding));
        return Order < 0 ? -1 : Order > 0 ? 1 : 0;
    });

    if (Bindings.empty())
        return S_OK;

    HcLinkHeapSort(&Bindings, [](const HC_LINK_BINDING& Left, const HC_LINK_BINDING& Right) -> int
    {
        int Order;

        if ((int)Left.Kind != (int)Right.Kind)
            return (int)Left.Kind < (int)Right.Kind ? -1 : 1;
        if (Left.Slot != Right.Slot)
            return Left.Slot < Right.Slot ? -1 : 1;
        Order = strcmp(HcLinkBindingName(Left.Node, Left.Binding), HcLinkBindingName(Right.Node, Right.Binding));
        return Order < 0 ? -1 : Order > 0 ? 1 : 0;
    });

    /* The same binding seen through several calls, or one name bound to one slot, is listed once */
    Kept = 0;
    for (UINT Index = 1; Index < Bindings.size(); Index++)
    {
        const HC_LINK_BINDING& Last = Bindings[Kept];
        const HC_LINK_BINDING& Next = Bindings[Index];

        if (Last.Node->Rdef == Next.Node->Rdef && Last.Binding == Next.Binding)
            continue;
        if (Last.Kind == Next.Kind && Last.Slot == Next.Slot &&
            strcmp(HcLinkBindingName(Last.Node, Last.Binding), HcLinkBindingName(Next.Node, Next.Binding)) == 0)
        {
            continue;
        }

        Kept++;
        if (Kept != Index)
            Bindings[Kept] = Next;
    }
    Bindings.resize(Kept + 1);

    return S_OK;
}

HRESULT
HcGraphLinker::FinalizeSignature(
    _In_ BOOL Input)
{
    HC_LINK_NODE* Node = Input ? &Nodes.front() : &Nodes.back();
    const char* Side = Input ? "input" : "output";
    const char* Target = Linker->TargetName.c_str();
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    BOOL Vertex = Profile->ProgramType == D3D10_SB_VERTEX_SHADER;
    UINT Depths = 0;
    HRESULT hr;

    for (UINT Index = 1; Index < Node->Params.size(); Index++)
    {
        HC_LINK_PARAM& Param = Node->Params[Index];
        const char* Semantic = Param.SemanticName();
        const HC_LINK_SEMANTIC* Rules;
        BOOL Known;

        if (!HcLinkValidSemantic(Semantic))
        {
            hr = Fail(HC_LINK_E_SEMANTIC, HC_LINKER "bad %s semantic name '%s'", Side, Semantic);
            return hr;
        }

        Rules = HcLinkFindSemantic(Input ? Profile->Inputs : Profile->Outputs, Semantic);
        Known = Rules->Name != nullptr;
        Param.Rules = Rules;
        Param.Canonical = Known ? Rules->Name : Semantic;
        Param.BaseLength = HcLinkBaseLength(Semantic);
        Param.SemanticIndex = Param.BaseLength < strlen(Semantic) ? strtoul(Semantic + Param.BaseLength, nullptr, 10) : 0;

        if (Param.SemanticIndex < Rules->MinIndex || Param.Rows + Param.SemanticIndex - 1 > Rules->MaxIndex)
        {
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "%s sematic %s number must be in range [%u, %u] for shader target '%s'", Side,
                        Semantic, Rules->MinIndex, Rules->MaxIndex, Target);
        }

        if ((Semantic[0] == 'S' || Semantic[0] == 's') && (Semantic[1] == 'V' || Semantic[1] == 'v') && Semantic[2] == '_' &&
            (!Vertex || !Input || _stricmp(Semantic, "SV_Position") != 0) &&
            (!Known || Profile->Major < Rules->MinMajor || (Profile->Major == Rules->MinMajor && Profile->Minor < Rules->MinMinor)))
        {
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "invalid %s SV_ semantic '%s' for shader target '%s'", Side, Semantic, Target);
        }

        if (Known && Rules->ComponentType != D3D_REGISTER_COMPONENT_UNKNOWN)
        {
            if (Param.Type == D3D_SVT_BOOL || Param.Type == D3D_SVT_INT)
                Param.Type = D3D_SVT_UINT;
            if (HcLinkComponentType(Param.Type) != Rules->ComponentType)
                return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "invalid type specified for %s semantic '%s'", Side, Semantic);
        }

        if (HcLinkMinPrecision(Param.Type) != 0)
            MinPrecision = TRUE;

        if (Known && (Param.Columns < Rules->MinComponents || Param.Columns > Rules->MaxComponents ||
                      (Param.Rows != 1 && Rules->Kind != D3D_NAME_TARGET)))
        {
            return Fail(HC_LINK_E_SEMANTIC,
                        HC_LINKER "%s semantic '%s' can only have one row and number of components between [%u,%u]", Side, Semantic,
                        Rules->MinComponents, Rules->MaxComponents);
        }

        if ((UINT)Rules->AlternateInterpolation == 0xFF)
            Param.Interpolation = Rules->Interpolation;
        if (Param.Interpolation == D3D_INTERPOLATION_UNDEFINED)
        {
            if (Known)
            {
                Param.Interpolation = Rules->Interpolation;
            }
            else if (Input && Pixel)
            {
                D3D_REGISTER_COMPONENT_TYPE Component = HcLinkComponentType(Param.Type);

                if (Component == D3D_REGISTER_COMPONENT_FLOAT32)
                    Param.Interpolation = D3D_INTERPOLATION_LINEAR;
                else if (Component == D3D_REGISTER_COMPONENT_UINT32 || Component == D3D_REGISTER_COMPONENT_SINT32)
                    Param.Interpolation = D3D_INTERPOLATION_CONSTANT;
            }
        }

        if (Known && Param.Interpolation != (UINT)Rules->Interpolation && Param.Interpolation != (UINT)Rules->AlternateInterpolation)
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "invalid interpolation mode specified for %s semantic '%s'", Side, Semantic);

        if (Vertex)
            Param.Interpolation = D3D_INTERPOLATION_UNDEFINED;

        if (Pixel && Input && HcLinkComponentType(Param.Type) != D3D_REGISTER_COMPONENT_FLOAT32 &&
            Param.Interpolation != D3D_INTERPOLATION_CONSTANT)
        {
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "integer types must have constant interpolation mode for %s semantic '%s'", Side,
                        Semantic);
        }

        if (Known && Rules->MaxComponents == 1 && Param.Class != D3D_SVC_SCALAR)
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "invalid class specified for %s semantic '%s'", Side, Semantic);

        if (Rules->OutputOperand == D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH ||
            Rules->OutputOperand == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL ||
            Rules->OutputOperand == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL)
        {
            Depths++;
        }
        if (Depths > 1)
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "only one Depth sematic can be spesified for shader target '%s'", Target);

        if (Pixel && !Input && !Known)
            return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "pixel shaders cannot declare arbitrary output semantics ('%s')", Semantic);

        if (Pixel && Input)
        {
            if (Param.Interpolation == D3D_INTERPOLATION_LINEAR_SAMPLE ||
                Param.Interpolation == D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE)
            {
                SampleFrequency = TRUE;
            }
            if (Rules->Kind == D3D_NAME_SAMPLE_INDEX)
                SampleFrequency = TRUE;
        }

        if (Rules->Kind == D3D_NAME_CLIP_DISTANCE && !Linker->ClipPlanes.empty())
        {
            return Linker->Error(HC_LINK_E_CLIP_DISTANCE,
                                 HC_LINKER "SV_ClipDistance semantics cannot be used when using the clipplanes attribute");
        }

        if (Rules->Kind == D3D_NAME_POSITION)
            PositionParam = &Param;

        Param.Operand = Input ? Rules->InputOperand : Rules->OutputOperand;
        Param.PackClass = Rules->PackClass;
        Param.Fixed = Rules->Fixed;
        Param.Dedicated = Rules->Dedicated;
    }

    for (UINT First = 1; First < Node->Params.size(); First++)
    {
        HC_LINK_PARAM& Left = Node->Params[First];

        for (UINT Second = First + 1; Second < Node->Params.size(); Second++)
        {
            HC_LINK_PARAM& Right = Node->Params[Second];
            UINT LeftLast = Left.SemanticIndex + Left.Graph->Rows - 1;
            UINT RightLast = Right.SemanticIndex + Right.Graph->Rows - 1;

            if (Left.BaseLength != Right.BaseLength || strncmp(Left.Canonical, Right.Canonical, Left.BaseLength) != 0)
                continue;

            if ((Left.SemanticIndex >= Right.SemanticIndex && Left.SemanticIndex <= RightLast) ||
                (LeftLast >= Right.SemanticIndex && LeftLast <= RightLast))
            {
                return Fail(HC_LINK_E_SEMANTIC, HC_LINKER "overlapping %s sematics %s are not supported", Side, Left.Canonical);
            }
        }
    }

    if (!Input && !Linker->ClipPlanes.empty())
    {
        if (Vertex)
        {
            if (PositionParam == nullptr || PositionParam->Columns != 4)
            {
                return Linker->Error(HC_LINK_E_CLIP_POSITION,
                                     HC_LINKER "Cannot use clipplanes attribute without specifying a 4-component SV_Position output");
            }
        }
        else
        {
            return Linker->Error(HC_LINK_E_CLIP_TARGET, HC_LINKER "clipplanes can only specified for Vertex shaders");
        }
    }

    if (Input)
    {
        UINT Distances = 0;

        hr = PackSignature(Node, TRUE, Profile->InputRegisters, Pixel);
        if (FAILED(hr))
            return hr;

        for (UINT Index = 1; Index < Node->Params.size(); Index++)
        {
            const char* Canonical = Node->Params[Index].Canonical;

            if ((strcmp(Canonical, "SV_ClipDistance") == 0 || strcmp(Canonical, "SV_CullDistance") == 0) && ++Distances > 2)
            {
                return Fail(HC_LINK_E_SEMANTIC,
                            HC_LINKER "SV_ClipDistance and SV_CullDistance occupy %u %s registers, only two are allowed", Distances,
                            Side);
            }
        }

        if (Linker->Target->Legacy != nullptr && Pixel && Node->Params.size() > 1)
        {
            for (UINT Index = 1; Index < Node->Params.size(); Index++)
            {
                if (Node->Params[Index].Rules->Kind == D3D_NAME_POSITION)
                    LegacyPosition = Node->Params[Index].Producer[0].Index;
            }
        }

        return S_OK;
    }

    hr = PackSignature(Node, FALSE, Profile->OutputRegisters, Vertex);
    if (FAILED(hr) || Linker->ClipPlanes.empty())
        return hr;

    /* Clip planes go in the first wholly free output registers */
    {
        UINT Free = 0;

        for (; Free < Profile->OutputRegisters; Free++)
        {
            BOOL Empty = TRUE;

            for (UINT Index = 1; Index < Node->Params.size() && Empty; Index++)
            {
                const HC_LINK_PARAM& Param = Node->Params[Index];

                if (Param.Dedicated)
                    continue;
                for (UINT Row = 0; Row < Param.Rows; Row++)
                {
                    if (Param.Consumer[Row].Index == Free)
                        Empty = FALSE;
                }
            }
            if (Empty)
                break;
        }

        if (Free + (Linker->ClipPlanes.size() > 4 ? 1 : 0) + 1 > Profile->OutputRegisters)
            return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", "output");

        for (UINT Plane = 0; Plane < Linker->ClipPlanes.size(); Plane++)
        {
            Linker->ClipPlanes[Plane].Register = Free + Plane / 4;
            Linker->ClipPlanes[Plane].Component = Plane % 4;
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::PackSignature(
    _In_ HC_LINK_NODE* Node,
    _In_ BOOL Input,
    _In_ UINT Limit,
    _In_ BOOL Share)
{
    struct HC_PACK_CELL
    {
        BOOL Used;
        UINT Interpolation;
        UINT Class;
    };
    HC_PACK_CELL Cells[32][4] = {};
    UINT* Elements = Input ? &InputElements : &OutputElements;
    UINT Next = 0;

    if (Limit > 32)
        return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", Input ? "input" : "output");

    for (UINT Index = 1; Index < Node->Params.size(); Index++)
    {
        HC_LINK_PARAM& Param = Node->Params[Index];
        HC_LINK_REG* Regs = Input ? Param.Producer : Param.Consumer;
        UINT Row = 0;
        UINT Column = 0;
        BOOL Placed = FALSE;

        if (Param.Dedicated)
        {
            if (Param.Rows != 1)
                return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", Input ? "input" : "output");

            Regs[0].Claim(HC_LINK_DEDICATED, Param.Operand, HcLinkMinPrecision(Param.Type));
            for (UINT Component = 0; Component < Param.Columns; Component++)
                Regs[0].SetLive(Component);
            if (Param.Rules->Listed)
                (*Elements)++;
            continue;
        }

        if (Param.Fixed)
        {
            Row = Param.SemanticIndex;
            for (UINT Line = 0; Line < Param.Rows; Line++)
            {
                for (UINT Component = 0; Component < 4; Component++)
                {
                    if (Row + Line >= 32 || Cells[Row + Line][Component].Used)
                        return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", Input ? "input" : "output");
                }
            }
            Placed = TRUE;
        }
        else if (Share)
        {
            for (Column = 0; Param.Columns + Column <= 4 && !Placed; Column++)
            {
                for (Row = 0; Param.Rows + Row <= Next; Row++)
                {
                    BOOL Fits = TRUE;

                    for (UINT Line = 0; Line < Param.Rows && Fits; Line++)
                    {
                        const HC_PACK_CELL* Cell = Cells[Row + Line];

                        for (UINT Component = 0; Component < 4; Component++)
                        {
                            if (Cell[Component].Used && (Cell[Component].Interpolation != (Param.Interpolation & 0xFF) ||
                                                         Cell[Component].Class != Param.PackClass))
                            {
                                Fits = FALSE;
                            }
                        }
                        for (UINT Component = 0; Component < Param.Columns; Component++)
                        {
                            if (Cell[Column + Component].Used)
                                Fits = FALSE;
                        }
                    }

                    if (Fits)
                    {
                        Placed = TRUE;
                        break;
                    }
                }
                if (Placed)
                    break;
            }
        }

        if (!Placed)
        {
            Row = Next;
            Column = 0;
            Next += Param.Rows;
            if (Next > Limit)
                return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", Input ? "input" : "output");
        }

        for (UINT Line = 0; Line < Param.Rows; Line++)
        {
            HC_LINK_REG& Reg = Regs[Line];

            (*Elements)++;
            Reg.Claim(Row + Line, Param.Operand, HcLinkMinPrecision(Param.Type));
            for (UINT Component = 0; Component < Param.Columns; Component++)
            {
                HC_PACK_CELL& Cell = Cells[Row + Line][Column + Component];

                if (Cell.Used)
                    return Fail(HC_LINK_E_PACK, HC_LINKER "failed to pack %s signature", Input ? "input" : "output");
                Cell.Used = TRUE;
                Cell.Interpolation = Param.Interpolation & 0xFF;
                Cell.Class = Param.PackClass;
                Reg.SetLive(Column + Component);
            }

            if (Param.Fixed)
            {
                for (UINT Component = 0; Component < 4; Component++)
                    Cells[Row + Line][Component].Used = TRUE;
            }
        }
    }

    return S_OK;
}

/* Components operand Index reads, from the rule of its opcode */
UINT
HcGraphLinker::ReadMask(
    _In_ const HC_LINK_NODE* Node,
    _In_ const HC_LINK_SM4& Instruction,
    _In_ UINT Index,
    _In_ UINT DestinationMask)
{
    const HC_LINK_OPCODE_RULE* Rule = HcLinkGetRule(Instruction.Opcode);
    const HC_LINK_OPERAND_RULE& Operand = Rule->Operand[Index];
    UINT Dimension = 0;
    UINT Mask;

    switch (Operand.Read)
    {
        case 0:
            return DestinationMask;
        case 1:
            if (Rule->Resource != 0xFF && Rule->Resource < Instruction.Operands.size())
            {
                const HC_LINK_OPND& Resource = Instruction.Operands[Rule->Resource];
                UINT Source = (UINT)Resource.Index[0].Value;

                if (Resource.Type == D3D10_SB_OPERAND_TYPE_RESOURCE && Source < Node->Instance->Resources.size())
                {
                    const HC_VIEW_BINDING& View = Node->Instance->Resources[Source];
                    const std::vector<HC_LINK_VIEW>& Table = View.AsUav ? Linker->UavViews : Linker->ResourceViews;

                    if (View.Slot < Table.size())
                        Dimension = Table[View.Slot].Dimension;
                }
                else if (Resource.Type == D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW && Source < Node->Instance->Uavs.size())
                {
                    UINT Slot = Node->Instance->Uavs[Source].Slot;

                    if (Slot < Linker->UavViews.size())
                        Dimension = Linker->UavViews[Slot].Dimension;
                }
            }
            Mask = HcLinkCoordinateMask(Dimension);
            if (Rule->Flags & 0x40)
                Mask |= 8;
            return Mask;
        case 2:
            return HcLinkLowMask(Operand.Count);
        case 3:
            return HcLinkLowMask((2 * HcLinkBitCount(DestinationMask)) & 0xFF);
        case 4:
            return HcLinkLowMask(HcLinkBitCount(DestinationMask) >> 1);
    }

    return 0xF;
}

HRESULT
HcGraphLinker::AnalyzeOperands(
    _Inout_ HC_LINK_NODE* Node,
    _In_ const HC_LINK_SM4& Instruction)
{
    const HC_LINK_OPCODE_RULE* Rule = HcLinkGetRule(Instruction.Opcode);
    UINT DestinationMask = 0;
    UINT Destinations = 0;
    BOOL Whole;

    for (UINT Index = 0; Index < Rule->Destinations && Index < Instruction.Operands.size(); Index++)
    {
        const HC_LINK_OPND& Operand = Instruction.Operands[Index];

        if (Operand.Selection == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE && !(Rule->Operand[Index].Flags & 2) && Operand.Mask)
        {
            DestinationMask |= Operand.Mask;
            Destinations++;
        }
    }

    Whole = (Rule->Flags & 0x20) != 0 || Destinations > 1;

    for (UINT Index = 0; Index < Instruction.Operands.size(); Index++)
    {
        const HC_LINK_OPND& Operand = Instruction.Operands[Index];
        UINT Precision = Operand.GetMinPrecision();
        UINT Register = (UINT)Operand.Index[0].Value;
        HC_LINK_REG* Reg;
        HRESULT hr;

        if (Precision != 0)
            MinPrecision = TRUE;

        if (Operand.Selection == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE)
        {
            if (Operand.Type == D3D10_SB_OPERAND_TYPE_TEMP || Operand.Type == D3D10_SB_OPERAND_TYPE_OUTPUT)
            {
                if (Register >= Node->Regs[Operand.Type].size())
                    return E_FAIL;
                Reg = &Node->Regs[Operand.Type][Register];
                Reg->Claim(Register, Operand.Type, Precision);
                for (UINT Component = 0; Component < 4; Component++)
                {
                    if (!(Operand.Mask & (1u << Component)))
                        continue;
                    Reg->SetLive(Component);
                    Reg->SetWide(Component, (Rule->Operand[Index].Flags & 1) || Reg->Wide[Component]);
                }
                Reg->Whole = Whole;
                Reg->Reduced = Precision != 0;
                if (Rule->Flags & 0x10)
                    Reg->Marked = TRUE;
                hr = Reg->Check();
                if (FAILED(hr))
                    return hr;
            }
        }
        else if (Operand.Selection == D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE)
        {
            if (Operand.Type <= D3D10_SB_OPERAND_TYPE_INPUT)
            {
                UINT Mask;

                if (Register >= Node->Regs[Operand.Type].size())
                    return E_FAIL;
                Reg = &Node->Regs[Operand.Type][Register];
                Reg->Claim(Register, Operand.Type, Precision);
                Mask = ReadMask(Node, Instruction, Index, DestinationMask);
                Reg->Reduced = Precision != 0;
                for (UINT Lane = 0; Lane < 4; Lane++)
                {
                    UINT Component;

                    if (!(Mask & (1u << Lane)))
                        continue;
                    Component = Operand.Swizzle[Lane];
                    Reg->SetLive(Component);
                    Reg->SetWide(Component, (Rule->Operand[Index].Flags & 1) || Reg->Wide[Component]);
                }
                hr = Reg->Check();
                if (FAILED(hr))
                    return hr;
            }
        }
        else if (Operand.Selection == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE)
        {
            if (Operand.Type <= D3D10_SB_OPERAND_TYPE_INPUT)
            {
                if (Operand.Select >= 4 || Register >= Node->Regs[Operand.Type].size())
                    return E_FAIL;
                Reg = &Node->Regs[Operand.Type][Register];
                Reg->Claim(Register, Operand.Type, Precision);
                Reg->SetLive(Operand.Select);
                Reg->Reduced = Precision != 0;
            }
        }
        else
        {
            return E_FAIL;
        }

        for (UINT Dim = 0; Dim < Operand.IndexCount; Dim++)
        {
            const HC_LINK_INDEX& Index2 = Operand.Index[Dim];
            const HC_LINK_OPND* Relative = Index2.Relative.get();
            UINT Component;

            if (Index2.Representation < D3D10_SB_OPERAND_INDEX_RELATIVE || Relative == nullptr)
                continue;
            if (Relative->Type > D3D10_SB_OPERAND_TYPE_INPUT)
                continue;

            Register = (UINT)Relative->Index[0].Value;
            Component = Relative->Selection == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE ? Relative->Select : Relative->Swizzle[0];
            if (Register >= Node->Regs[Relative->Type].size() || Component >= 4)
                return E_FAIL;
            Reg = &Node->Regs[Relative->Type][Register];
            Reg->Claim(Register, Relative->Type, Relative->GetMinPrecision());
            Reg->SetLive(Component);
            Reg->Reduced = Relative->GetMinPrecision() != 0;
        }
    }

    return S_OK;
}

/* Records a resource or UAV declaration of a function against its real slot */
HRESULT
HcGraphLinker::RecordView(
    _Inout_ HC_LINK_NODE* Node,
    _In_reads_(Length) const UINT* Tokens,
    _In_ UINT Length)
{
    UINT Opcode = Tokens[0] & 0x7FF;
    UINT Source = Length > 2 ? Tokens[2] : 0;
    HC_LINK_VIEW View = {};
    std::vector<HC_LINK_VIEW>* Table;
    HC_LINK_VIEW Previous;
    UINT Slot;

    if (Length < 3)
        return E_FAIL;
    View.Used = TRUE;

    if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED || Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW ||
        Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED)
    {
        if (Source >= HC_LINK_SOURCE_UAVS || Source >= Node->Instance->Uavs.size())
            return E_FAIL;
        Slot = Node->Instance->Uavs[Source].Slot;
        if (Slot >= Profile->UavSlots)
            return E_FAIL;

        View.Opcode = Opcode;
        View.Flags = Tokens[0] & 0x00830000;
        if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED)
        {
            if (Length < 4)
                return E_FAIL;
            View.Dimension = DECODE_D3D10_SB_RESOURCE_DIMENSION(Tokens[0]);
            for (UINT Lane = 0; Lane < 4; Lane++)
                View.ReturnType[Lane] = (Tokens[3] >> (4 * Lane)) & 0xF;
        }
        else if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED)
        {
            if (Length < 4)
                return E_FAIL;
            View.Stride = Tokens[3];
        }

        if (Slot >= Linker->UavViews.size())
            Linker->UavViews.resize(Slot + 1);
        Previous = Linker->UavViews[Slot];
        if (Previous.Used)
            View.Flags |= Previous.Flags;
        Linker->UavViews[Slot] = View;
        if (Previous.Used && (View.Opcode != Previous.Opcode || View.Dimension != Previous.Dimension ||
                              View.Stride != Previous.Stride || View.Flags != Previous.Flags ||
                              memcmp(View.ReturnType, Previous.ReturnType, sizeof(View.ReturnType)) != 0))
        {
            return Fail(HC_LINK_E_UAV, HC_LINKER "several UAVs/SRVs with incompatible properties map to slot %u", Slot);
        }
        return S_OK;
    }

    if (Source >= HC_LINK_SOURCE_RESOURCES || Source >= Node->Instance->Resources.size())
        return E_FAIL;

    {
        const HC_VIEW_BINDING& Binding = Node->Instance->Resources[Source];

        Slot = Binding.Slot;
        View.Dimension = Opcode == D3D10_SB_OPCODE_DCL_RESOURCE ? DECODE_D3D10_SB_RESOURCE_DIMENSION(Tokens[0]) : 0;
        if (Binding.AsUav && Opcode == D3D10_SB_OPCODE_DCL_RESOURCE && View.Dimension != D3D10_SB_RESOURCE_DIMENSION_BUFFER &&
            View.Dimension != D3D11_SB_RESOURCE_DIMENSION_RAW_BUFFER && View.Dimension != D3D11_SB_RESOURCE_DIMENSION_STRUCTURED_BUFFER)
        {
            return Fail(HC_LINK_E_RESOURCE,
                        HC_LINKER "remapping of resource (slot %u) to UAV (slot %u) in function '%s::%s' is allowed only for buffers",
                        Source, Slot, NamespaceOf(Node), Node->Graph->Function.c_str());
        }

        switch (Opcode)
        {
            case D3D10_SB_OPCODE_DCL_RESOURCE:
                if (Length < 4)
                    return E_FAIL;
                View.Opcode = Binding.AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED : D3D10_SB_OPCODE_DCL_RESOURCE;
                for (UINT Lane = 0; Lane < 4; Lane++)
                    View.ReturnType[Lane] = (Tokens[3] >> (4 * Lane)) & 0xF;
                if (!Binding.AsUav)
                    View.Flags = DECODE_D3D10_SB_RESOURCE_SAMPLE_COUNT(Tokens[0]);
                break;
            case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
                View.Opcode = Binding.AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW : D3D11_SB_OPCODE_DCL_RESOURCE_RAW;
                break;
            default:
                if (Length < 4)
                    return E_FAIL;
                View.Opcode = Binding.AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED : D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED;
                View.Stride = Tokens[3];
                break;
        }

        Table = Binding.AsUav ? &Linker->UavViews : &Linker->ResourceViews;
        if (Slot >= Table->size())
            Table->resize(Slot + 1);
        Previous = (*Table)[Slot];
        (*Table)[Slot] = View;
        if (Previous.Used && (View.Opcode != Previous.Opcode || View.Dimension != Previous.Dimension ||
                              View.Stride != Previous.Stride || View.Flags != Previous.Flags ||
                              memcmp(View.ReturnType, Previous.ReturnType, sizeof(View.ReturnType)) != 0))
        {
            return Fail(HC_LINK_E_RESOURCE, HC_LINKER "several virtual resources with incompatible properties map to real %s slot %u",
                        Binding.AsUav ? "UAV" : "resource", Slot);
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::AnalyzeFunctions(VOID)
{
    UINT LastCall = (UINT)Nodes.size() - 2;
    HRESULT hr;

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        UINT Version = Node.Code[0];
        UINT Depth = 0;
        BOOL Main = TRUE;
        UINT Offset;

        Node.InputRows = 0;
        Node.OutputRows = 0;
        for (const HC_LINK_PARAM& Param : Node.Params)
        {
            if (Param.Type == D3D_SVT_VOID)
                continue;
            if (Param.Flags & D3D_PF_IN)
                Node.InputRows += Param.Rows;
            if (Param.Flags & D3D_PF_OUT)
                Node.OutputRows += Param.Rows;
        }
        Node.Regs[D3D10_SB_OPERAND_TYPE_INPUT].resize(Node.InputRows);
        Node.Regs[D3D10_SB_OPERAND_TYPE_OUTPUT].resize(Node.OutputRows);
        Node.Subroutine = MAXUINT;

        if (((Version >> 4) & 0xF) > Profile->Major || (((Version >> 4) & 0xF) == Profile->Major && (Version & 0xF) > Profile->Minor))
        {
            return Fail(HC_LINK_E_VERSION,
                        HC_LINKER "function '%s::%s' byte code (version '%u.%u') cannot be used for the requested shader target '%s'",
                        NamespaceOf(&Node), Node.Graph->Function.c_str(), (Version >> 4) & 0xF, Version & 0xF, Linker->Target->Name);
        }

        for (Offset = 2; Offset < Node.CodeLength;)
        {
            const UINT* Tokens = &Node.Code[Offset];
            UINT Opcode = Tokens[0] & 0x7FF;
            UINT Length;

            if (Opcode == D3D10_SB_OPCODE_CUSTOMDATA)
                Length = Offset + 1 < Node.CodeLength ? Tokens[1] : 0;
            else
                Length = (Tokens[0] >> 24) & 0x7F;
            if (Length == 0 || Offset + Length > Node.CodeLength)
                return E_FAIL;
            Offset += Length;

            switch (Opcode)
            {
                case D3D10_SB_OPCODE_RET:
                    if (Depth != 0)
                    {
                        if (Main && Node.Subroutine == MAXUINT && Position != LastCall)
                            Node.Subroutine = NextLabel++;
                    }
                    else
                    {
                        Main = FALSE;
                    }
                    break;
                case D3D10_SB_OPCODE_RETC:
                    if (Main && Node.Subroutine == MAXUINT && Position != LastCall)
                        Node.Subroutine = NextLabel++;
                    break;
                case D3D10_SB_OPCODE_ENDIF:
                case D3D10_SB_OPCODE_ENDLOOP:
                case D3D10_SB_OPCODE_ENDSWITCH:
                    Depth--;
                    break;
                case D3D10_SB_OPCODE_IF:
                case D3D10_SB_OPCODE_LOOP:
                case D3D10_SB_OPCODE_SWITCH:
                    Depth++;
                    break;
                case D3D10_SB_OPCODE_LABEL:
                {
                    UINT Label = Length > 2 ? Tokens[2] : 0;

                    if (Label >= Node.Labels.size())
                        Node.Labels.resize(Label + 1, MAXUINT);
                    Node.Labels[Label] = NextLabel++;
                    break;
                }
                case D3D10_SB_OPCODE_CUSTOMDATA:
                {
                    UINT Bytes = (Length - 2) * 4;
                    UINT Entries = (Bytes + 15) >> 4;

                    if (DECODE_D3D10_SB_CUSTOMDATA_CLASS(Tokens[0]) != D3D10_SB_CUSTOMDATA_DCL_IMMEDIATE_CONSTANT_BUFFER)
                        break;
                    if (Entries >= Profile->BufferEntries || Entries + ImmediateCount >= Profile->BufferEntries)
                    {
                        return Fail(HC_LINK_E_IMMEDIATE, HC_LINKER "immediate cbuffer (%u entries) exceeds the limit of %u entries",
                                    Entries + ImmediateCount, Profile->BufferEntries);
                    }
                    Immediates.resize(4 * (ImmediateCount + Entries), 0);
                    memcpy(&Immediates[4 * ImmediateCount], Tokens + 2, Bytes);
                    Node.ImmediateBase = ImmediateCount;
                    ImmediateCount += Entries;
                    break;
                }
                case D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER:
                {
                    UINT Source = Tokens[2];
                    UINT Size = Tokens[3];
                    UINT Access = DECODE_D3D10_SB_CONSTANT_BUFFER_ACCESS_PATTERN(Tokens[0]);
                    const HC_BUFFER_BINDING* Remap;

                    if (Source >= HC_LINK_SOURCE_BUFFERS || Source >= Node.Instance->ConstantBuffers.size())
                        return E_FAIL;
                    Remap = &Node.Instance->ConstantBuffers[Source];
                    if (Remap->Slot >= Profile->BufferSlots)
                        return E_FAIL;
                    if (Remap->Offset + Size >= Profile->BufferEntries)
                    {
                        return Fail(HC_LINK_E_BUFFER,
                                    HC_LINKER "cbuffer (size=%u) remapping <vslot %u>-><slot %u, offset %u> in function '%s::%s' exceeds the maximum cbuffer size (%u)",
                                    Size, Source, Remap->Slot, Remap->Offset, NamespaceOf(&Node), Node.Graph->Function.c_str(),
                                    Profile->BufferEntries);
                    }

                    if (Remap->Slot >= Buffers.size())
                        Buffers.resize(Remap->Slot + 1);
                    {
                        HC_LINK_BUFFER& Buffer = Buffers[Remap->Slot];

                        Buffer.Size = std::max(Buffer.Size, Size + Remap->Offset);
                        if (Buffer.Access == 0)
                            Buffer.Access = Access;
                        Buffer.Used = TRUE;
                    }
                    break;
                }
                case D3D10_SB_OPCODE_DCL_SAMPLER:
                {
                    UINT Source = Tokens[2];
                    UINT Mode = DECODE_D3D10_SB_SAMPLER_MODE(Tokens[0]);
                    UINT Slot;

                    if (Source >= HC_LINK_SOURCE_SAMPLERS || Source >= Node.Instance->Samplers.size())
                        return E_FAIL;
                    Slot = Node.Instance->Samplers[Source].Slot;
                    if (Slot >= Profile->SamplerSlots)
                        return E_FAIL;
                    if (Slot >= Samplers.size())
                        Samplers.resize(Slot + 1);
                    if (Samplers[Slot].Used && Samplers[Slot].Mode != Mode)
                    {
                        return Fail(HC_LINK_E_SAMPLER,
                                    HC_LINKER "several virtual samplers with incompatible sampler modes map to slot %u", Slot);
                    }
                    Samplers[Slot].Used = TRUE;
                    Samplers[Slot].Mode = Mode;
                    break;
                }
                case D3D10_SB_OPCODE_DCL_INDEX_RANGE:
                case D3D10_SB_OPCODE_DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY:
                case D3D10_SB_OPCODE_DCL_GS_INPUT_PRIMITIVE:
                case D3D10_SB_OPCODE_DCL_MAX_OUTPUT_VERTEX_COUNT:
                case D3D10_SB_OPCODE_DCL_INPUT_SGV:
                case D3D10_SB_OPCODE_DCL_INPUT_SIV:
                case D3D10_SB_OPCODE_DCL_INPUT_PS:
                case D3D10_SB_OPCODE_DCL_INPUT_PS_SGV:
                case D3D10_SB_OPCODE_DCL_INPUT_PS_SIV:
                case D3D10_SB_OPCODE_DCL_OUTPUT_SGV:
                case D3D10_SB_OPCODE_DCL_OUTPUT_SIV:
                case D3D11_SB_OPCODE_DCL_STREAM:
                case D3D11_SB_OPCODE_DCL_FUNCTION_BODY:
                case D3D11_SB_OPCODE_DCL_FUNCTION_TABLE:
                case D3D11_SB_OPCODE_DCL_INTERFACE:
                case D3D11_SB_OPCODE_DCL_INPUT_CONTROL_POINT_COUNT:
                case D3D11_SB_OPCODE_DCL_OUTPUT_CONTROL_POINT_COUNT:
                case D3D11_SB_OPCODE_DCL_TESS_DOMAIN:
                case D3D11_SB_OPCODE_DCL_TESS_PARTITIONING:
                case D3D11_SB_OPCODE_DCL_TESS_OUTPUT_PRIMITIVE:
                case D3D11_SB_OPCODE_DCL_HS_MAX_TESSFACTOR:
                case D3D11_SB_OPCODE_DCL_HS_FORK_PHASE_INSTANCE_COUNT:
                case D3D11_SB_OPCODE_DCL_HS_JOIN_PHASE_INSTANCE_COUNT:
                case D3D11_SB_OPCODE_DCL_THREAD_GROUP:
                case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_RAW:
                case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED:
                case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:
                    return E_FAIL;
                case D3D10_SB_OPCODE_DCL_INPUT:
                {
                    UINT Register = Tokens[2];

                    if (Node.Regs[D3D10_SB_OPERAND_TYPE_INPUT].size() <= Register)
                    {
                        Node.InputRows = Register + 1;
                        Node.Regs[D3D10_SB_OPERAND_TYPE_INPUT].resize(Register + 1);
                    }
                    break;
                }
                case D3D10_SB_OPCODE_DCL_OUTPUT:
                {
                    UINT Register = Tokens[2];

                    if (Node.Regs[D3D10_SB_OPERAND_TYPE_OUTPUT].size() <= Register)
                    {
                        Node.OutputRows = Register + 1;
                        Node.Regs[D3D10_SB_OPERAND_TYPE_OUTPUT].resize(Register + 1);
                    }
                    break;
                }
                case D3D10_SB_OPCODE_DCL_TEMPS:
                    if (Node.Regs[D3D10_SB_OPERAND_TYPE_TEMP].size() < Tokens[1])
                        Node.Regs[D3D10_SB_OPERAND_TYPE_TEMP].resize(Tokens[1]);
                    break;
                case D3D10_SB_OPCODE_DCL_INDEXABLE_TEMP:
                {
                    UINT Register = Tokens[1];

                    if (Register >= Profile->TempRegisters)
                        return E_FAIL;
                    if (Register >= Arrays.size())
                        Arrays.resize(Register + 1);
                    Arrays[Register].Size = std::max(Arrays[Register].Size, Tokens[2]);
                    Arrays[Register].Mask |= HcLinkLowMask(std::min(Tokens[3], 4u));
                    break;
                }
                case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:
                    GlobalFlags |= Tokens[0] & 0x00FFF800;
                    break;
                case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
                case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
                case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
                case D3D10_SB_OPCODE_DCL_RESOURCE:
                case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
                case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
                    hr = RecordView(&Node, Tokens, Length);
                    if (FAILED(hr))
                        return hr;
                    break;
            }

            if (HcLinkIsDeclaration(Opcode))
                continue;

            {
                HC_LINK_SM4 Instruction;

                hr = HcLinkDecode(Tokens, Length, &Instruction);
                if (FAILED(hr))
                    return hr;
                hr = AnalyzeOperands(&Node, Instruction);
                if (FAILED(hr))
                    return hr;
            }
        }
    }

    for (const HC_CLIP_PLANE& Plane : Linker->ClipPlanes)
    {
        if (Plane.Slot >= Buffers.size())
            Buffers.resize(Plane.Slot + 1);

        HC_LINK_BUFFER& Buffer = Buffers[Plane.Slot];

        if (Buffer.Used)
        {
            if (Plane.Entry >= Buffer.Size)
                Buffer.Size = Plane.Entry + 1;
        }
        else
        {
            Buffer.ClipPlane = TRUE;
            Buffer.Used = TRUE;
            Buffer.Access = 0;
            Buffer.Size = Plane.Entry + 1;
            ClipBufferCount++;
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::EnsureRegister(
    _Inout_ HC_LINK_REG* Reg,
    _In_ UINT LastUse,
    _In_ UINT Count,
    _In_ BOOL WideLow,
    _In_ BOOL WideHigh,
    _In_ UINT Precision,
    _In_ BOOL Whole)
{
    UINT Wides = 2 * ((WideLow ? 1 : 0) + (WideHigh ? 1 : 0));
    UINT Register;
    UINT Pair = 0;

    if (Count < 1 || Count > 4)
        return E_FAIL;

    for (Register = 0; Register < Slots.size(); Register++)
    {
        HC_LINK_SLOT& Slot = Slots[Register];

        if (Slot.Count + Count > 4 || ((Whole || Precision) && Slot.Count != 0))
            continue;

        if (Wides != 2)
        {
            UINT Taken = 0;

            Reg->Reduced = Precision != 0;
            Reg->Claim(Register, D3D10_SB_OPERAND_TYPE_TEMP, Precision);
            HighestLive = std::max(HighestLive, (INT)Register);
            for (UINT Component = 0; Component < 4; Component++)
            {
                if (!Slot.Taken[Component])
                {
                    Reg->SetLive(Component);
                    Reg->SetWide(Component, Wides == 4);
                    Slot.Taken[Component] = TRUE;
                    Slot.Count++;
                    Taken++;
                    Slot.LastUse[Component] = LastUse;
                }
                if (Taken == Count)
                    break;
            }
            goto Placed;
        }

        if (WideLow && !Slot.Taken[0] && !Slot.Taken[1])
        {
            Pair = 0;
            break;
        }
        if (WideHigh && !Slot.Taken[2] && !Slot.Taken[3])
        {
            Pair = 2;
            break;
        }
    }

    if (Register >= Slots.size())
        return E_FAIL;

    {
        HC_LINK_SLOT& Slot = Slots[Register];
        UINT Taken = 2;

        Reg->Claim(Register, D3D10_SB_OPERAND_TYPE_TEMP, Precision);
        Reg->Reduced = Precision != 0;
        HighestLive = std::max(HighestLive, (INT)Register);
        Reg->SetLive(Pair);
        Reg->SetLive(Pair + 1);
        Reg->SetWide(Pair, TRUE);
        Reg->SetWide(Pair + 1, TRUE);
        Slot.Taken[Pair] = TRUE;
        Slot.Taken[Pair + 1] = TRUE;
        Slot.Count += 2;
        Slot.LastUse[Pair] = LastUse;
        Slot.LastUse[Pair + 1] = LastUse;
        for (UINT Component = 0; Component < 4 && Taken < Count; Component++)
        {
            if (Slot.Taken[Component])
                continue;
            Reg->SetLive(Component);
            Reg->SetWide(Component, FALSE);
            Slot.Taken[Component] = TRUE;
            Slot.Count++;
            Taken++;
            Slot.LastUse[Component] = LastUse;
        }
    }

Placed:
    if (Whole || Precision)
    {
        HC_LINK_SLOT& Slot = Slots[Register];

        Slot.Count = 4;
        for (UINT Component = 0; Component < 4; Component++)
        {
            Slot.Taken[Component] = TRUE;
            Slot.LastUse[Component] = LastUse;
        }
    }

    HighestUsed = std::max(HighestUsed, (INT)Register);
    return S_OK;
}

HRESULT
HcGraphLinker::EnsureRegisterLayout(
    _Inout_ HC_LINK_REG* Reg,
    _In_ UINT LastUse,
    _In_ UINT Precision,
    _In_ BOOL Whole)
{
    UINT Count = Reg->Count;
    UINT Register;
    HRESULT hr;

    if (Count == 0)
        return E_FAIL;

    for (Register = 0; Register < Slots.size(); Register++)
    {
        const HC_LINK_SLOT& Slot = Slots[Register];
        BOOL Clash = FALSE;

        if (Slot.Count + Count > 4 || ((Whole || Precision) && Slot.Count != 0))
            continue;
        for (UINT Component = 0; Component < 4; Component++)
        {
            if (Reg->Live[Component] && Slot.Taken[Component])
                Clash = TRUE;
        }
        if (!Clash)
            break;
    }

    if (Register >= Slots.size())
        return E_FAIL;

    {
        HC_LINK_SLOT& Slot = Slots[Register];

        Reg->Claim(Register, D3D10_SB_OPERAND_TYPE_TEMP, Precision);
        Reg->Whole = TRUE;
        Reg->Reduced = Precision != 0;
        HighestLive = std::max(HighestLive, (INT)Register);
        for (UINT Component = 0; Component < 4; Component++)
        {
            if (!Reg->Live[Component])
                continue;
            Slot.Taken[Component] = TRUE;
            Slot.Count++;
            Slot.LastUse[Component] = LastUse;
        }
        if (Whole || Precision)
        {
            Slot.Count = 4;
            for (UINT Component = 0; Component < 4; Component++)
            {
                Slot.Taken[Component] = TRUE;
                Slot.LastUse[Component] = LastUse;
            }
        }
    }

    hr = Reg->Check();
    if (SUCCEEDED(hr))
        HighestUsed = std::max(HighestUsed, (INT)Register);
    return hr;
}

VOID
HcGraphLinker::FreeRegisters(
    _In_ UINT Position)
{
    for (INT Register = HighestLive; Register >= 0; Register--)
    {
        HC_LINK_SLOT& Slot = Slots[Register];

        if (Slot.Count != 0)
        {
            for (UINT Component = 0; Component < 4; Component++)
            {
                if (Slot.Taken[Component] && Slot.LastUse[Component] <= Position)
                {
                    Slot.LastUse[Component] = 0;
                    Slot.Taken[Component] = FALSE;
                    Slot.Count--;
                }
            }
        }
        if (HighestLive == Register && Slot.Count == 0)
            HighestLive--;
    }
}

HRESULT
HcGraphLinker::AllocateRegisters(VOID)
{
    UINT Last = (UINT)Nodes.size() - 1;
    HRESULT hr;

    if (Profile->Major == 2 && LegacyPosition != MAXUINT)
    {
        for (UINT Index = 1; Index < Nodes.front().Params.size(); Index++)
        {
            HC_LINK_PARAM& Param = Nodes.front().Params[Index];

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                if (Param.Producer[Row].Index > LegacyPosition && Param.Producer[Row].Index != HC_LINK_DEDICATED)
                    Param.Producer[Row].Index--;
            }
        }
    }

    for (UINT Position = 1; Position < Last; Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];

        for (UINT Kind = 0; Kind < 3; Kind++)
            Node.Maps[Kind].assign(Node.Regs[Kind].size(), HC_LINK_MAP());

        /* Inputs read straight from the register that produced them when nothing reshuffles components */
        for (HC_LINK_PARAM& Param : Node.Params)
        {
            if (!(Param.Flags & D3D_PF_IN))
                continue;

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                UINT Register = Param.FirstInRegister + Row;
                HC_LINK_REG* Read;
                HC_LINK_MAP* Map;

                Param.Consumer[Row] = HC_LINK_REG();
                if (Register >= Node.Regs[D3D10_SB_OPERAND_TYPE_INPUT].size())
                    continue;
                Read = &Node.Regs[D3D10_SB_OPERAND_TYPE_INPUT][Register];
                Map = &Node.Maps[D3D10_SB_OPERAND_TYPE_INPUT][Register];
                if (!Read->Valid)
                    continue;

                if (Param.Graph->Incoming.size() == 1)
                {
                    const HC_GRAPH_EDGE* Edge = Param.Graph->Incoming[0];
                    HC_LINK_PARAM* Source = SourceOf(Edge);

                    if (Source != nullptr && HcLinkPassingType(Source->Type) == HcLinkPassingType(Param.Type))
                    {
                        const HC_LINK_REG& From = Source->Producer[Row];

                        Param.ConsumerShared[Row] = TRUE;
                        Map->Register = From.Index;
                        Map->Type = From.Type;
                        Map->MinPrecision = From.MinPrecision;
                        for (UINT Component = 0; Component < Param.Columns; Component++)
                        {
                            UINT Target = Param.FirstInComponent + Edge->DestinationComponents[Component];
                            UINT Taken = Edge->SourceComponents[Component];

                            if (Target < 4 && Taken < 4)
                                Map->Component[Target] = From.Order[Taken];
                        }
                        continue;
                    }
                }

                Param.ConsumerShared[Row] = FALSE;
                if (Profile->Major == 2)
                    Read->Whole = TRUE;

                {
                    HC_LINK_REG& Into = Param.Consumer[Row];

                    if (!Read->Whole)
                    {
                        hr = EnsureRegister(&Into, Position, Read->Count, Read->Wide[0], Read->Wide[2], Read->MinPrecision, FALSE);
                    }
                    else
                    {
                        for (UINT Component = 0; Component < Read->Count; Component++)
                        {
                            UINT Slot = Param.FirstInComponent + Component;

                            if (Slot < 4 && Read->Order[Slot] != HC_NO_COMPONENT)
                                Into.SetLive(Read->Order[Slot]);
                        }
                        hr = EnsureRegisterLayout(&Into, Position, Read->MinPrecision, FALSE);
                    }

                    if (FAILED(hr))
                    {
                        return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);
                    }

                    Map->Register = Into.Index;
                    Map->Type = Into.Type;
                    Map->MinPrecision = Into.MinPrecision;
                    for (UINT Component = 0; Component < Read->Count; Component++)
                    {
                        UINT Target = Param.FirstInComponent + Component;

                        if (Target < 4)
                            Map->Component[Target] = Into.Order[Component];
                    }
                }
            }
        }

        if (Profile->Major >= 4 && !Linker->ClipPlanes.empty() && PositionParam != nullptr && PositionParam->Consumer[0].Type == D3D10_SB_OPERAND_TYPE_OUTPUT)
        {
            UINT First = MAXUINT;

            for (const HC_GRAPH_EDGE* Edge : PositionParam->Graph->Incoming)
            {
                HC_LINK_PARAM* Source = SourceOf(Edge);

                if (Source != nullptr)
                    First = std::min(First, Source->Owner->Position);
            }

            if (First == Node.Position)
            {
                PositionParam->ConsumerShared[0] = TRUE;
                PositionParam->Producer[0] = PositionParam->Consumer[0];
                hr = EnsureRegister(&PositionParam->Consumer[0], Last, 4, FALSE, FALSE, PositionParam->Producer[0].MinPrecision, TRUE);
                if (FAILED(hr))
                    return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);
            }
        }

        /* Outputs that feed only the output signature are written in place */
        for (HC_LINK_PARAM& Param : Node.Params)
        {
            if (!(Param.Flags & D3D_PF_OUT))
                continue;

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                UINT Register = Param.FirstOutRegister + Row;
                HC_LINK_REG* Written;
                HC_LINK_MAP* Map;
                UINT LastUse;
                BOOL Marked;

                Param.Producer[Row] = HC_LINK_REG();
                if (Register >= Node.Regs[D3D10_SB_OPERAND_TYPE_OUTPUT].size())
                    continue;
                Written = &Node.Regs[D3D10_SB_OPERAND_TYPE_OUTPUT][Register];
                Map = &Node.Maps[D3D10_SB_OPERAND_TYPE_OUTPUT][Register];

                if (!Written->Valid)
                {
                    BOOL Needed = FALSE;

                    for (const HC_GRAPH_EDGE* Edge : Param.Graph->Outgoing)
                    {
                        HC_LINK_PARAM* Target = DestinationOf(Edge);

                        if (Target != nullptr && !Target->Owner->IsOutput() && Target->Consumer[Row].Valid)
                            Needed = TRUE;
                    }
                    if (!Needed)
                        continue;
                }

                Marked = Written->Marked;
                if (Param.Graph->Outgoing.size() == 1 && !Marked)
                {
                    const HC_GRAPH_EDGE* Edge = Param.Graph->Outgoing[0];
                    HC_LINK_PARAM* Target = DestinationOf(Edge);
                    BOOL Coalesce = Target != nullptr && Target->Owner->IsOutput();

                    if (Coalesce && Profile->Major == 2 && Profile->ProgramType == D3D10_SB_VERTEX_SHADER &&
                        Target->Rules->Kind == D3D_NAME_POSITION)
                    {
                        Coalesce = FALSE;
                    }
                    if (Coalesce && HcLinkPassingType(Target->Type) != HcLinkPassingType(Param.Type))
                        Coalesce = FALSE;

                    if (Coalesce)
                    {
                        UCHAR Seen[4] = {};
                        UINT Covered = 0;

                        for (UINT Component = 0; Component < Edge->Count; Component++)
                        {
                            if (Edge->SourceComponents[Component] < 4)
                                Seen[Edge->SourceComponents[Component]]++;
                        }
                        while (Covered < Param.Columns && Seen[Covered] == 1)
                            Covered++;
                        if (Covered != Param.Columns || Covered > Target->Columns)
                            Coalesce = FALSE;
                    }

                    if (Coalesce && Written->Whole)
                    {
                        for (UINT Component = 0; Component < Param.Columns; Component++)
                        {
                            if (Written->Order[Component] != Target->Consumer[Row].Order[Component])
                                Coalesce = FALSE;
                        }
                    }

                    if (Coalesce)
                    {
                        const HC_LINK_REG& Into = Target->Consumer[Row];

                        Param.ProducerShared[Row] = TRUE;
                        Map->Register = Into.Index;
                        Map->Type = Into.Type;
                        Map->MinPrecision = Into.MinPrecision;
                        for (UINT Component = 0; Component < Param.Columns; Component++)
                        {
                            UINT Slot = Param.FirstOutComponent + Edge->SourceComponents[Component];
                            UINT Taken = Edge->DestinationComponents[Component];

                            if (Slot < 4 && Taken < 4)
                                Map->Component[Slot] = Into.Order[Taken];
                        }
                        continue;
                    }
                }

                Param.ProducerShared[Row] = FALSE;
                LastUse = Node.Position;
                for (const HC_GRAPH_EDGE* Edge : Param.Graph->Outgoing)
                {
                    HC_LINK_PARAM* Target = DestinationOf(Edge);

                    if (Target != nullptr)
                        LastUse = std::max(LastUse, Target->Owner->Position);
                }
                if (Profile->Major == 2)
                    Written->Whole = TRUE;

                {
                    HC_LINK_REG& Into = Param.Producer[Row];

                    if (Written->Whole)
                    {
                        for (UINT Component = 0; Component < Written->Count; Component++)
                        {
                            UINT Slot = Param.FirstOutComponent + Component;

                            if (Slot < 4 && Written->Order[Slot] != HC_NO_COMPONENT)
                                Into.SetLive(Written->Order[Slot]);
                        }
                        hr = EnsureRegisterLayout(&Into, LastUse, Written->MinPrecision, Marked);
                    }
                    else
                    {
                        hr = EnsureRegister(&Into, LastUse, Written->Count, Written->Wide[0], Written->Wide[2],
                                            Written->MinPrecision, Marked);
                    }

                    if (FAILED(hr))
                    {
                        return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);
                    }

                    Map->Register = Into.Index;
                    Map->Type = Into.Type;
                    Map->MinPrecision = Into.MinPrecision;
                    for (UINT Component = 0; Component < Written->Count; Component++)
                    {
                        UINT Slot = Param.FirstOutComponent + Component;

                        if (Slot < 4)
                            Map->Component[Slot] = Into.Order[Component];
                    }
                }
            }
        }

        /* Temps of each function get registers of their own until the function is done */
        for (UINT Register = 0; Register < Node.Regs[D3D10_SB_OPERAND_TYPE_TEMP].size(); Register++)
        {
            const HC_LINK_REG& Temp = Node.Regs[D3D10_SB_OPERAND_TYPE_TEMP][Register];
            HC_LINK_MAP& Map = Node.Maps[D3D10_SB_OPERAND_TYPE_TEMP][Register];
            HC_LINK_REG Into;

            if (Temp.Whole)
            {
                for (UINT Component = 0; Component < Temp.Count; Component++)
                    Into.SetLive(Temp.Order[Component]);
                hr = E_FAIL;
                for (UINT Slot = 0; Into.Count != 0 && Slot < Slots.size(); Slot++)
                {
                    HC_LINK_SLOT& Free = Slots[Slot];
                    BOOL Clash = FALSE;

                    if (Free.Count + Into.Count > 4 || (Temp.MinPrecision && Free.Count != 0))
                        continue;
                    for (UINT Component = 0; Component < 4; Component++)
                    {
                        if (Into.Live[Component] && Free.Taken[Component])
                            Clash = TRUE;
                    }
                    if (Clash)
                        continue;

                    Into.Claim(Slot, D3D10_SB_OPERAND_TYPE_TEMP, Temp.MinPrecision);
                    Into.Reduced = Temp.MinPrecision != 0;
                    Into.Whole = TRUE;
                    HighestLive = std::max(HighestLive, (INT)Slot);
                    for (UINT Component = 0; Component < 4; Component++)
                    {
                        if (!Into.Live[Component])
                            continue;
                        Free.Taken[Component] = TRUE;
                        Free.Count++;
                        Free.LastUse[Component] = Position;
                    }
                    if (Temp.MinPrecision)
                    {
                        Free.Count = 4;
                        for (UINT Component = 0; Component < 4; Component++)
                        {
                            Free.Taken[Component] = TRUE;
                            Free.LastUse[Component] = Position;
                        }
                    }
                    hr = Into.Check();
                    if (SUCCEEDED(hr))
                        HighestUsed = std::max(HighestUsed, (INT)Slot);
                    break;
                }
            }
            else
            {
                hr = EnsureRegister(&Into, Position, Temp.Count, Temp.Wide[0], Temp.Wide[2], Temp.MinPrecision, FALSE);
            }

            if (FAILED(hr))
                return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);

            Map.Register = Into.Index;
            Map.Type = Into.Type;
            Map.MinPrecision = Into.MinPrecision;
            for (UINT Component = 0; Component < Temp.Count; Component++)
                Map.Component[Temp.Order[Component]] = Into.Order[Component];
        }

        FreeRegisters(Position);
    }

    if (Nodes.size() == 2 && Profile->Major >= 4 && !Linker->ClipPlanes.empty() && PositionParam != nullptr &&
        PositionParam->Consumer[0].Type == D3D10_SB_OPERAND_TYPE_OUTPUT)
    {
        PositionParam->ConsumerShared[0] = TRUE;
        PositionParam->Producer[0] = PositionParam->Consumer[0];
        hr = EnsureRegister(&PositionParam->Consumer[0], Last, 4, FALSE, FALSE, PositionParam->Producer[0].MinPrecision, TRUE);
        if (FAILED(hr))
            return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);
    }

    FreeRegisters(Last);
    return S_OK;
}

/* Writes an operand naming Reg with the components in Mask */
static VOID
HcLinkRegisterOperand(
    _Out_ HC_LINK_OPND* Operand,
    _In_ const HC_LINK_REG& Reg)
{
    *Operand = HC_LINK_OPND();
    Operand->Type = Reg.Type;
    Operand->Components = HcLinkIsScalarRegister(Reg.Type) ? D3D10_SB_OPERAND_1_COMPONENT : D3D10_SB_OPERAND_4_COMPONENT;
    Operand->IndexCount = HcLinkIsSpecialRegister(Reg.Type) ? 0 : 1;
    Operand->Index[0].Value = Reg.Index;
    Operand->SetMinPrecision(Reg.MinPrecision);
}

VOID
HcGraphLinker::EmitMov(
    _In_ const HC_LINK_REG& Destination,
    _In_reads_(4) const UCHAR* DestinationLanes,
    _In_ const HC_LINK_REG& Source,
    _In_reads_(4) const UCHAR* SourceLanes)
{
    HC_LINK_SM4 Mov;
    HC_LINK_OPND* Write;
    HC_LINK_OPND* Read;
    UINT Mask = 0;
    UINT Next = 0;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (DestinationLanes[Lane] != HC_NO_COMPONENT)
            Mask |= 1u << DestinationLanes[Lane];
    }

    Mov.Opcode = D3D10_SB_OPCODE_MOV;
    Mov.Operands.resize(2);
    Write = &Mov.Operands[0];
    Read = &Mov.Operands[1];

    HcLinkRegisterOperand(Write, Destination);
    Write->Selection = D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE;
    Write->Mask = Mask & 0xF;

    /* A single written component reads its source with a select */
    HcLinkRegisterOperand(Read, Source);
    if (HcLinkBitCount(Mask) == 1)
    {
        Read->Selection = D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE;
        Read->Select = SourceLanes[0];
    }
    else
    {
        Read->Selection = D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Read->Swizzle[Lane] = (Mask & (1u << Lane)) ? SourceLanes[Next++] : SourceLanes[0];
    }

    HcLinkEncode(Mov, &Code);
    Movs++;
}

VOID
HcGraphLinker::EmitNodeMovs(
    _In_ HC_LINK_NODE* Node,
    _In_ BOOL Direct)
{
    for (HC_LINK_PARAM& Param : Node->Params)
    {
        if (!(Param.Flags & D3D_PF_IN))
            continue;

        for (const HC_GRAPH_EDGE* Edge : Param.Graph->Incoming)
        {
            HC_LINK_PARAM* Source = SourceOf(Edge);
            BOOL Through;

            if (Source == nullptr)
                continue;
            Through = Source->Owner->IsInput() && Node->IsOutput();
            if (Through != Direct)
                continue;

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                const HC_LINK_REG& From = Source->Producer[Row];
                UCHAR Lanes[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };

                if (!Param.Consumer[Row].Valid || !From.Valid)
                    continue;

                if (Source->Owner->IsInput() || Source->Owner->IsOutput())
                {
                    UCHAR Live[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };
                    UINT Count = 0;

                    for (UINT Component = 0; Component < 4; Component++)
                    {
                        if (From.Live[Component])
                            Live[Count++] = (UCHAR)Component;
                    }
                    for (UINT Lane = 0; Lane < 4; Lane++)
                    {
                        if (Edge->SourceComponents[Lane] != HC_NO_COMPONENT)
                            Lanes[Lane] = Live[Edge->SourceComponents[Lane] & 3];
                    }
                }
                else
                {
                    UINT Register = Source->FirstOutRegister + Row;
                    const std::vector<HC_LINK_MAP>& Maps = Source->Owner->Maps[D3D10_SB_OPERAND_TYPE_OUTPUT];

                    if (Register < Maps.size())
                    {
                        for (UINT Lane = 0; Lane < 4; Lane++)
                        {
                            if (Edge->SourceComponents[Lane] != HC_NO_COMPONENT)
                                Lanes[Lane] = Maps[Register].Component[Edge->SourceComponents[Lane] & 3];
                        }
                    }
                }

                if (!Node->IsInput() && !Node->IsOutput() && !Param.ConsumerShared[Row])
                    EmitMov(Param.Consumer[Row], Edge->DestinationComponents, From, Lanes);
                if (Node->IsOutput() && !Source->ProducerShared[Row])
                    EmitMov(Param.Consumer[Row], Edge->DestinationComponents, From, Lanes);
            }
        }
    }
}

static VOID
HcLinkEmitDeclaration(
    _Inout_ std::vector<UINT>* Code,
    _In_ UINT Opcode,
    _In_ const HC_LINK_OPND& Operand,
    _In_ UINT Extra,
    _In_ BOOL HasExtra)
{
    UINT Start = (UINT)Code->size();

    Code->push_back(Opcode);
    HcLinkEncodeOperand(Operand, Code);
    if (HasExtra)
        Code->push_back(Extra);
    (*Code)[Start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH((UINT)Code->size() - Start);
}

static HC_LINK_OPND
HcLinkMaskOperand(
    _In_ UINT Type,
    _In_ UINT Register,
    _In_ UINT Mask,
    _In_ UINT Precision)
{
    HC_LINK_OPND Operand;

    Operand.Type = Type;
    Operand.Components = D3D10_SB_OPERAND_4_COMPONENT;
    Operand.Selection = D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE;
    Operand.Mask = Mask;
    Operand.IndexCount = 1;
    Operand.Index[0].Value = Register;
    Operand.SetMinPrecision(Precision);
    return Operand;
}

static HC_LINK_OPND
HcLinkSpecialOperand(
    _In_ UINT Type,
    _In_ UINT Precision)
{
    HC_LINK_OPND Operand;

    Operand.Type = Type;
    Operand.Components = HcLinkIsScalarRegister(Type) || Type == D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK ? D3D10_SB_OPERAND_1_COMPONENT
                                                                                                        : D3D10_SB_OPERAND_0_COMPONENT;
    Operand.IndexCount = 0;
    Operand.SetMinPrecision(Precision);
    return Operand;
}

VOID
HcGraphLinker::EmitDeclarations(VOID)
{
    BOOL Vertex = Profile->ProgramType == D3D10_SB_VERTEX_SHADER;

    Code.push_back(ENCODE_D3D10_SB_TOKENIZED_PROGRAM_VERSION_TOKEN(Profile->ProgramType, Profile->Major, Profile->Minor));
    Code.push_back(0);

    if (MinPrecision)
    {
        Linker->FeatureFlags |= D3D_SHADER_REQUIRES_MINIMUM_PRECISION;
        GlobalFlags |= D3D11_1_SB_GLOBAL_FLAG_ENABLE_MINIMUM_PRECISION;
    }
    if (GlobalFlags != 0)
        Code.push_back(D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS | GlobalFlags | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(1));

    if (ImmediateCount != 0)
    {
        Code.push_back(D3D10_SB_OPCODE_CUSTOMDATA | ENCODE_D3D10_SB_CUSTOMDATA_CLASS(D3D10_SB_CUSTOMDATA_DCL_IMMEDIATE_CONSTANT_BUFFER));
        Code.push_back(2 + 4 * ImmediateCount);
        Code.insert(Code.end(), Immediates.begin(), Immediates.begin() + 4 * ImmediateCount);
    }

    for (UINT Slot = 0; Slot < Buffers.size(); Slot++)
    {
        if (!Buffers[Slot].Used)
            continue;
        Code.push_back(D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER | ENCODE_D3D10_SB_D3D10_SB_CONSTANT_BUFFER_ACCESS_PATTERN(Buffers[Slot].Access) |
                       ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
        Code.push_back(0x00208E46);
        Code.push_back(Slot);
        Code.push_back(Buffers[Slot].Size);
    }

    for (UINT Slot = 0; Slot < Samplers.size(); Slot++)
    {
        if (!Samplers[Slot].Used)
            continue;
        Code.push_back(D3D10_SB_OPCODE_DCL_SAMPLER | ENCODE_D3D10_SB_SAMPLER_MODE(Samplers[Slot].Mode) |
                       ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(3));
        Code.push_back(0x00106000);
        Code.push_back(Slot);
    }

    Linker->EmitViews(&Code);

    for (UINT Index = 1; Index < Nodes.front().Params.size(); Index++)
    {
        const HC_LINK_PARAM& Param = Nodes.front().Params[Index];

        for (UINT Row = 0; Row < Param.Rows; Row++)
        {
            const HC_LINK_REG& Reg = Param.Producer[Row];
            UINT Mask = Reg.LiveMask();
            UINT Precision = HcLinkMinPrecision(Param.Type);

            if (Mask == 0)
                continue;

            switch (Param.Rules->Kind)
            {
                case D3D_NAME_VERTEX_ID:
                case D3D_NAME_INSTANCE_ID:
                    if (Vertex)
                        HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_SGV, HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                              Param.Rules->Kind == D3D_NAME_VERTEX_ID ? D3D10_SB_NAME_VERTEX_ID : D3D10_SB_NAME_INSTANCE_ID, TRUE);
                    else
                        HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_PS_SGV | ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(D3D10_SB_INTERPOLATION_CONSTANT),
                                              HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                              Param.Rules->SystemValue, TRUE);
                    break;
                case D3D_NAME_PRIMITIVE_ID:
                    if (Vertex)
                        HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT, HcLinkSpecialOperand(D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID, Precision), 0, FALSE);
                    else
                        HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_PS_SGV | ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(D3D10_SB_INTERPOLATION_CONSTANT),
                                              HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                              D3D10_SB_NAME_PRIMITIVE_ID, TRUE);
                    break;
                case D3D_NAME_COVERAGE:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT, HcLinkSpecialOperand(D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK, Precision), 0, FALSE);
                    break;
                default:
                    switch (Param.Rules->Declaration)
                    {
                        case D3D10_SB_OPCODE_DCL_INPUT_PS:
                            HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_PS | ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(Param.Interpolation),
                                                  HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision), 0, FALSE);
                            break;
                        case D3D10_SB_OPCODE_DCL_INPUT:
                            HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT, HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                                  0, FALSE);
                            break;
                        case D3D10_SB_OPCODE_DCL_INPUT_PS_SGV:
                            HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_PS_SGV | ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(D3D10_SB_INTERPOLATION_CONSTANT),
                                                  HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                                  Param.Rules->SystemValue, TRUE);
                            break;
                        case D3D10_SB_OPCODE_DCL_INPUT_PS_SIV:
                            HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_INPUT_PS_SIV | ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(Param.Interpolation),
                                                  HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_INPUT, Reg.Index, Mask, Precision),
                                                  Param.Rules->SystemValue, TRUE);
                            break;
                    }
                    break;
            }
            Declarations++;
        }
    }

    for (UINT Index = 1; Index < Nodes.back().Params.size(); Index++)
    {
        const HC_LINK_PARAM& Param = Nodes.back().Params[Index];

        if (Param.Graph->Incoming.empty())
            continue;

        for (UINT Row = 0; Row < Param.Rows; Row++)
        {
            const HC_LINK_REG& Reg = Param.ConsumerShared[Row] ? Param.Producer[Row] : Param.Consumer[Row];
            UINT Mask = Reg.LiveMask();
            UINT Precision = HcLinkMinPrecision(Param.Type);
            BOOL Fed = FALSE;

            if (Mask == 0)
                continue;

            for (const HC_GRAPH_EDGE* Edge : Param.Graph->Incoming)
            {
                HC_LINK_PARAM* Source = SourceOf(Edge);

                if (Source != nullptr && (Source->ProducerShared[Row] || Source->Producer[Row].Valid))
                    Fed = TRUE;
            }
            if (!Fed)
                continue;

            switch (Param.Rules->Kind)
            {
                case D3D_NAME_POSITION:
                case D3D_NAME_CLIP_DISTANCE:
                case D3D_NAME_CULL_DISTANCE:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT_SIV, HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_OUTPUT, Reg.Index, Mask, Precision),
                                          Param.Rules->SystemValue, TRUE);
                    break;
                case D3D_NAME_DEPTH:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT, HcLinkSpecialOperand(D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH, Precision), 0, FALSE);
                    break;
                case D3D_NAME_COVERAGE:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT, HcLinkSpecialOperand(D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK, Precision), 0, FALSE);
                    break;
                case D3D_NAME_DEPTH_GREATER_EQUAL:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT, HcLinkSpecialOperand(D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL, Precision), 0, FALSE);
                    break;
                case D3D_NAME_DEPTH_LESS_EQUAL:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT, HcLinkSpecialOperand(D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL, Precision), 0, FALSE);
                    break;
                default:
                    HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT, HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_OUTPUT, Reg.Index, Mask, Precision), 0, FALSE);
                    break;
            }
            Declarations++;
        }
    }

    for (UINT Group = 0; Group < (Linker->ClipPlanes.size() + 3) / 4; Group++)
    {
        UINT Count = std::min((UINT)Linker->ClipPlanes.size() - 4 * Group, 4u);

        HcLinkEmitDeclaration(&Code, D3D10_SB_OPCODE_DCL_OUTPUT_SIV,
                              HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_OUTPUT, Linker->ClipPlanes[4 * Group].Register, HcLinkLowMask(Count), 0),
                              D3D10_SB_NAME_CLIP_DISTANCE, TRUE);
    }

    TempCount = (UINT)(HighestUsed + 1);
    if (HighestUsed != -1)
    {
        Code.push_back(D3D10_SB_OPCODE_DCL_TEMPS | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(2));
        Code.push_back(TempCount);
    }

    ArrayRegisters = 0;
    for (UINT Register = 0; Register < Profile->TempRegisters && Register < Arrays.size(); Register++)
    {
        if (Arrays[Register].Size == 0)
            continue;
        Code.push_back(D3D10_SB_OPCODE_DCL_INDEXABLE_TEMP | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
        Code.push_back(Register);
        Code.push_back(Arrays[Register].Size);
        Code.push_back(HcLinkBitCount(Arrays[Register].Mask));
        ArrayRegisters += Arrays[Register].Size;
    }
}

HRESULT
HcGraphLinker::RemapOperand(
    _In_ HC_LINK_NODE* Node,
    _In_ const HC_LINK_SM4& Instruction,
    _In_ UINT Index,
    _In_ UINT DestinationMask,
    _In_reads_(4) const UCHAR* Lanes,
    _Inout_ HC_LINK_OPND* Operand)
{
    const HC_LINK_OPCODE_RULE* Rule = HcLinkGetRule(Instruction.Opcode);
    const HC_LINK_OPERAND_RULE& OperandRule = Rule->Operand[Index];

    if (Operand->Type <= D3D10_SB_OPERAND_TYPE_OUTPUT)
    {
        UINT Register = (UINT)Operand->Index[0].Value;
        const HC_LINK_MAP* Map = Register < Node->Maps[Operand->Type].size() ? &Node->Maps[Operand->Type][Register] : nullptr;

        if (Map == nullptr)
            return E_FAIL;

        Operand->Index[0].Value = Map->Register;
        Operand->Type = Map->Type;
        Operand->IndexCount = HcLinkIsSpecialRegister(Map->Type) ? 0 : 1;

        if (Operand->Selection == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE)
        {
            UINT Mask = 0;

            for (UINT Component = 0; Component < 4; Component++)
            {
                if (Operand->Mask & (1u << Component))
                    Mask |= 1u << (Map->Component[Component] & 7);
            }
            Operand->Mask = Mask & 0xF;
        }
        else if (Operand->Selection == D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE)
        {
            UINT Read = ReadMask(Node, Instruction, Index, DestinationMask);
            UINT Previous = 0;

            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                if (!(Read & (1u << Lane)))
                    continue;
                Previous = Operand->Swizzle[Lane];
                Operand->Swizzle[Lane] = Map->Component[Previous & 3];
            }
            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                UINT Component;

                if (Read & (1u << Lane))
                    continue;
                if (Operand->Swizzle[Lane] >= 4)
                    return E_FAIL;
                Component = Map->Component[Operand->Swizzle[Lane]];
                if (Component == 4)
                    Component = Map->Component[Previous & 3];
                Operand->Swizzle[Lane] = (UCHAR)Component;
            }
        }
        else
        {
            Operand->Select = Map->Component[Operand->Select & 3];
        }
    }

    for (UINT Dim = 0; Dim < Operand->IndexCount; Dim++)
    {
        HC_LINK_INDEX& Index2 = Operand->Index[Dim];
        HC_LINK_OPND* Relative = Index2.Relative.get();

        if (Index2.Representation < D3D10_SB_OPERAND_INDEX_RELATIVE || Relative == nullptr || Relative->Type > D3D10_SB_OPERAND_TYPE_OUTPUT)
            continue;

        UINT Register = (UINT)Relative->Index[0].Value;
        const HC_LINK_MAP* Map = Register < Node->Maps[Relative->Type].size() ? &Node->Maps[Relative->Type][Register] : nullptr;

        if (Map == nullptr)
            return E_FAIL;
        Relative->Index[0].Value = Map->Register;
        Relative->Type = Map->Type;
        if (Relative->Selection == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE)
            Relative->Select = Map->Component[Relative->Select & 3];
    }

    if (OperandRule.Flags & 4)
        return S_OK;
    if (Operand->Selection != D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE && Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 &&
        Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        return S_OK;
    }
    if (OperandRule.Read > 1 || (OperandRule.Flags & 0x20))
        return S_OK;

    switch (Operand->Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP:
        case D3D10_SB_OPERAND_TYPE_INPUT:
        case D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP:
        case D3D10_SB_OPERAND_TYPE_RESOURCE:
        case D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER:
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE_CONSTANT_BUFFER:
        case D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW:
            if (Operand->Selection == D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE)
            {
                UCHAR Moved[4] = { 0xFF, 0xFF, 0xFF, 0xFF };

                for (UINT Lane = 0; Lane < 4; Lane++)
                    Moved[Lanes[Lane] & 3] = Operand->Swizzle[Lane];
                memcpy(Operand->Swizzle, Moved, sizeof(Moved));
            }
            break;
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE32:
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE64:
            if (Operand->Components == D3D10_SB_OPERAND_4_COMPONENT &&
                Operand->Selection != D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE && HcLinkBitCount(DestinationMask) > 1)
            {
                UINT Moved[4];

                for (UINT Lane = 0; Lane < 4; Lane++)
                    Moved[Lanes[Lane] & 3] = Operand->Immediate[Lane];
                memcpy(Operand->Immediate, Moved, sizeof(Moved));
            }
            break;
    }

    return S_OK;
}

HRESULT
HcGraphLinker::RemapInstruction(
    _In_ HC_LINK_NODE* Node,
    _Inout_ HC_LINK_SM4* Instruction)
{
    const HC_LINK_OPCODE_RULE* Rule = HcLinkGetRule(Instruction->Opcode);
    UCHAR Lanes[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
    UCHAR Spare[4] = { 0, 1, 2, 3 };
    UINT DestinationMask = 0;
    UINT Next;
    HRESULT hr;

    for (UINT Index = 0; Index < Rule->Destinations && Index < Instruction->Operands.size(); Index++)
    {
        const HC_LINK_OPND& Operand = Instruction->Operands[Index];

        if (Operand.Selection == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE && !(Rule->Operand[Index].Flags & 2))
            DestinationMask |= Operand.Mask;
    }

    for (UINT Index = 0; Index < Rule->Destinations && Index < Instruction->Operands.size(); Index++)
    {
        const HC_LINK_OPND& Operand = Instruction->Operands[Index];

        if (Operand.Selection != D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE || (Rule->Operand[Index].Flags & 2))
            continue;

        if (Operand.Type == D3D10_SB_OPERAND_TYPE_TEMP || Operand.Type == D3D10_SB_OPERAND_TYPE_OUTPUT)
        {
            UINT Register = (UINT)Operand.Index[0].Value;
            const HC_LINK_MAP* Map = Register < Node->Maps[Operand.Type].size() ? &Node->Maps[Operand.Type][Register] : nullptr;

            for (UINT Component = 0; Component < 4 && Map != nullptr; Component++)
            {
                if (Operand.Mask & (1u << Component))
                    Lanes[Component] = Map->Component[Component];
            }
        }
        else
        {
            for (UINT Component = 0; Component < 4; Component++)
            {
                if (Operand.Mask & (1u << Component))
                    Lanes[Component] = (UCHAR)Component;
            }
        }
    }

    /* Lanes the destination does not use take the remaining components in order */
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Lanes[Lane] != 0xFF && Lanes[Lane] < 4)
            Spare[Lanes[Lane]] = 0xFF;
    }
    Next = 0;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Spare[Lane] != 0xFF)
            Spare[Next++] = Spare[Lane];
    }
    Next = 0;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Lanes[Lane] == 0xFF)
            Lanes[Lane] = Spare[Next++];
    }

    for (UINT Index = 0; Index < Instruction->Operands.size(); Index++)
    {
        hr = RemapOperand(Node, *Instruction, Index, DestinationMask, Lanes, &Instruction->Operands[Index]);
        if (FAILED(hr))
            return hr;
    }

    for (HC_LINK_OPND& Operand : Instruction->Operands)
    {
        UINT Source = (UINT)Operand.Index[0].Value;

        switch (Operand.Type)
        {
            case D3D10_SB_OPERAND_TYPE_SAMPLER:
                if (Source < Node->Instance->Samplers.size())
                    Operand.Index[0].Value = Node->Instance->Samplers[Source].Slot;
                break;
            case D3D10_SB_OPERAND_TYPE_RESOURCE:
                if (Source < Node->Instance->Resources.size())
                {
                    Operand.Index[0].Value = Node->Instance->Resources[Source].Slot;
                    if (Node->Instance->Resources[Source].AsUav)
                    {
                        Operand.Type = D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW;
                        PendingLoad = TRUE;
                    }
                }
                break;
            case D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER:
                if (Source < Node->Instance->ConstantBuffers.size())
                {
                    const HC_BUFFER_BINDING& Remap = Node->Instance->ConstantBuffers[Source];

                    Operand.Index[0].Value = Remap.Slot;
                    if (Remap.Offset != 0)
                    {
                        UINT Representation = Operand.Index[1].Representation;

                        if (Representation == D3D10_SB_OPERAND_INDEX_RELATIVE ||
                            Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE)
                        {
                            Operand.Index[1].Representation = D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE;
                            Operand.Index[1].Value += Remap.Offset;
                        }
                        else if (Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32)
                        {
                            Operand.Index[1].Value += Remap.Offset;
                        }
                    }
                }
                break;
            case D3D10_SB_OPERAND_TYPE_IMMEDIATE_CONSTANT_BUFFER:
                if (Node->ImmediateBase != 0)
                {
                    UINT Representation = Operand.Index[0].Representation;

                    if (Representation == D3D10_SB_OPERAND_INDEX_RELATIVE ||
                        Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE)
                    {
                        Operand.Index[0].Representation = D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE;
                        Operand.Index[0].Value += Node->ImmediateBase;
                    }
                    else if (Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32)
                    {
                        Operand.Index[0].Value += Node->ImmediateBase;
                    }
                }
                break;
            case D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW:
                if (Source < Node->Instance->Uavs.size())
                    Operand.Index[0].Value = Node->Instance->Uavs[Source].Slot;
                break;
        }
    }

    if (PendingLoad && (Instruction->Opcode == D3D10_SB_OPCODE_LD || Instruction->Opcode == D3DWDDM1_3_SB_OPCODE_LD_FEEDBACK))
    {
        std::vector<UINT> Tokens;
        HC_LINK_INSTRUCTION Parsed;

        HcLinkEncode(*Instruction, &Tokens);
        if (!HcLinkParseInstruction(Tokens.data(), (UINT)Tokens.size(), &Parsed))
            return E_FAIL;
        hr = Linker->RewriteLoad(Tokens, Parsed, &Code);
        if (SUCCEEDED(hr))
            PendingLoad = FALSE;
        return hr;
    }

    HcLinkEncode(*Instruction, &Code);
    return S_OK;
}

/* Emits a function's instructions; Body selects the code after its first top level return */
HRESULT
HcGraphLinker::EmitFunction(
    _In_ HC_LINK_NODE* Node,
    _In_ BOOL Body)
{
    UINT Depth = 0;
    BOOL Main = TRUE;
    HRESULT hr;

    for (UINT Offset = 2; Offset < Node->CodeLength;)
    {
        const UINT* Tokens = &Node->Code[Offset];
        UINT Opcode = Tokens[0] & 0x7FF;
        UINT Length = Opcode == D3D10_SB_OPCODE_CUSTOMDATA ? Tokens[1] : (Tokens[0] >> 24) & 0x7F;
        HC_LINK_SM4 Instruction;

        Offset += Length;
        if (HcLinkIsDeclaration(Opcode))
            continue;

        hr = HcLinkDecode(Tokens, Length, &Instruction);
        if (FAILED(hr))
            return hr;

        switch (Opcode)
        {
            case D3D10_SB_OPCODE_CALL:
            case D3D10_SB_OPCODE_CALLC:
            case D3D10_SB_OPCODE_LABEL:
            {
                HC_LINK_OPND& Label = Instruction.Operands[Opcode == D3D10_SB_OPCODE_CALLC ? 1 : 0];

                if (Opcode == D3D10_SB_OPCODE_LABEL && !Body)
                    break;
                if (Label.Index[0].Value < Node->Labels.size())
                    Label.Index[0].Value = Node->Labels[(UINT)Label.Index[0].Value];
                break;
            }
            case D3D10_SB_OPCODE_ENDIF:
            case D3D10_SB_OPCODE_ENDLOOP:
            case D3D10_SB_OPCODE_ENDSWITCH:
                Depth--;
                break;
            case D3D10_SB_OPCODE_IF:
            case D3D10_SB_OPCODE_LOOP:
            case D3D10_SB_OPCODE_SWITCH:
                Depth++;
                break;
        }

        if (!Body)
        {
            if (Opcode == D3D10_SB_OPCODE_RET && Depth == 0)
                break;
            hr = RemapInstruction(Node, &Instruction);
            if (FAILED(hr))
                return hr;
            continue;
        }

        if (!Main || Node->Subroutine != MAXUINT)
        {
            hr = RemapInstruction(Node, &Instruction);
            if (FAILED(hr))
                return hr;
        }
        if (Opcode == D3D10_SB_OPCODE_RET && Depth == 0)
            Main = FALSE;
    }

    return S_OK;
}

VOID
HcGraphLinker::EmitClipPlanes(VOID)
{
    static const UCHAR Identity[4] = { 0, 1, 2, 3 };

    if (Linker->ClipPlanes.empty() || PositionParam == nullptr)
        return;

    EmitMov(PositionParam->Producer[0], Identity, PositionParam->Consumer[0], Identity);

    for (const HC_CLIP_PLANE& Plane : Linker->ClipPlanes)
    {
        HC_LINK_SM4 Dot;

        Dot.Opcode = D3D10_SB_OPCODE_DP4;
        Dot.Operands.resize(3);
        Dot.Operands[0] = HcLinkMaskOperand(D3D10_SB_OPERAND_TYPE_OUTPUT, Plane.Register, 1u << Plane.Component, 0);

        /* The position copy is always read as a temp */
        HcLinkRegisterOperand(&Dot.Operands[1], PositionParam->Consumer[0]);
        Dot.Operands[1].Type = D3D10_SB_OPERAND_TYPE_TEMP;
        Dot.Operands[1].IndexCount = 1;
        Dot.Operands[1].Components = D3D10_SB_OPERAND_4_COMPONENT;
        Dot.Operands[1].Selection = D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Dot.Operands[1].Swizzle[Lane] = (UCHAR)Lane;

        Dot.Operands[2].Type = D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER;
        Dot.Operands[2].Components = D3D10_SB_OPERAND_4_COMPONENT;
        Dot.Operands[2].Selection = D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Dot.Operands[2].Swizzle[Lane] = (UCHAR)Lane;
        Dot.Operands[2].IndexCount = 2;
        Dot.Operands[2].Index[0].Value = Plane.Slot;
        Dot.Operands[2].Index[1].Value = Plane.Entry;

        HcLinkEncode(Dot, &Code);
        Movs++;
    }

    PositionParam->Consumer[0] = PositionParam->Producer[0];
    PositionParam->ConsumerShared[0] = FALSE;
}

HRESULT
HcGraphLinker::EmitCode(
    _Inout_ HcContainerWriter* Writer)
{
    HRESULT hr;

    PendingLoad = FALSE;
    EmitDeclarations();
    EmitNodeMovs(&Nodes.back(), TRUE);

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];

        EmitNodeMovs(&Node, FALSE);
        if (Node.Subroutine == MAXUINT)
        {
            hr = EmitFunction(&Node, FALSE);
            if (FAILED(hr))
                return hr;
            continue;
        }

        Code.push_back(D3D10_SB_OPCODE_CALL | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(3));
        Code.push_back(0x0010A000);
        Code.push_back(Node.Subroutine);
        Calls++;
    }

    EmitNodeMovs(&Nodes.back(), FALSE);
    EmitClipPlanes();
    Code.push_back(D3D10_SB_OPCODE_RET | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(1));

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];

        if (Node.Subroutine != MAXUINT)
        {
            Code.push_back(D3D10_SB_OPCODE_LABEL | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(3));
            Code.push_back(0x0010A000);
            Code.push_back(Node.Subroutine);
        }
        hr = EmitFunction(&Node, TRUE);
        if (FAILED(hr))
            return hr;
    }

    Code[1] = (UINT)Code.size();
    /* Shader model 4 vertex shaders keep the old chunk name */
    return Writer->Add(Profile->Major < 5 && Profile->ProgramType != D3D10_SB_PIXEL_SHADER ? HC_TAG_SHDR : HC_TAG_SHEX, Code.data(),
                       (UINT)(Code.size() * 4));
}

HRESULT
HcGraphLinker::EmitSignature(
    _Inout_ HcContainerWriter* Writer,
    _In_ BOOL Input)
{
    struct HC_SIG_ELEMENT
    {
        UINT Name;
        UINT Index;
        UINT SystemValue;
        UINT ComponentType;
        UINT Register;
        UCHAR Mask;
        UCHAR ReadWrite;
        UINT MinPrecision;
    };
    const HC_LINK_NODE& Node = Input ? Nodes.front() : Nodes.back();
    std::vector<HC_SIG_ELEMENT> Elements;
    UINT PlaneGroups = Input ? 0 : (UINT)(Linker->ClipPlanes.size() + 3) / 4;
    UINT ElementSize = MinPrecision ? 32 : 24;
    UINT Total = (Input ? InputElements : OutputElements) + PlaneGroups;
    std::vector<BYTE> Table(ElementSize * Total, 0);
    std::vector<BYTE> Chunk;
    HcLinkPool Pool;
    UINT Header[2] = { Total, 8 };
    UINT TableOffset;
    UINT Tag;

    /* Names go into the pool in parameter order, before the elements are sorted */
    Pool.Add(Header, sizeof(Header), TRUE, FALSE);
    TableOffset = Pool.Add(Table.data(), (UINT)Table.size(), TRUE, FALSE);

    for (UINT Index = 1; Index < Node.Params.size(); Index++)
    {
        const HC_LINK_PARAM& Param = Node.Params[Index];
        std::string Name;

        if (!Param.Rules->Listed)
            continue;

        if (Param.BaseLength >= 64)
            return E_FAIL;
        Name.assign(Param.Canonical, std::min((size_t)Param.BaseLength, strlen(Param.Canonical)));

        for (UINT Row = 0; Row < Param.Rows; Row++)
        {
            const HC_LINK_REG& Reg = Input ? Param.Producer[Row] : Param.Consumer[Row];
            HC_SIG_ELEMENT Element = {};
            UINT Mask = Reg.LiveMask();

            Element.Name = Pool.AddString(Name.c_str(), TRUE);
            Element.Index = Param.SemanticIndex + Row;
            Element.SystemValue = Param.Rules->Kind;
            Element.ComponentType = HcLinkComponentType(Param.Type);
            Element.Register = Reg.Index == HC_LINK_DEDICATED ? MAXUINT : Reg.Index;
            Element.Mask = (UCHAR)Mask;
            if (Input)
            {
                Element.ReadWrite = (UCHAR)Mask;
                if (Profile->ProgramType == D3D10_SB_PIXEL_SHADER && Linker->Target->Legacy != nullptr &&
                    Param.Rules->Kind == D3D_NAME_POSITION)
                {
                    Element.ReadWrite = 0;
                }
            }
            else
            {
                Element.ReadWrite = (UCHAR)~Mask;
            }
            Element.MinPrecision = HcLinkMinPrecision(Param.Type);
            Elements.push_back(Element);
        }
    }

    for (UINT Group = 0; Group < PlaneGroups; Group++)
    {
        HC_SIG_ELEMENT Element = {};
        UINT Mask = 0;

        Element.Name = Pool.AddString("SV_ClipDistance", TRUE);
        Element.Index = Group;
        Element.SystemValue = D3D_NAME_CLIP_DISTANCE;
        Element.ComponentType = D3D_REGISTER_COMPONENT_FLOAT32;
        Element.Register = Linker->ClipPlanes[4 * Group].Register;
        for (UINT Plane = 4 * Group; Plane < std::min(4 * Group + 4, (UINT)Linker->ClipPlanes.size()); Plane++)
            Mask |= 1u << Linker->ClipPlanes[Plane].Component;
        Element.Mask = (UCHAR)Mask;
        Element.ReadWrite = 0;
        Element.MinPrecision = 0;
        Elements.push_back(Element);
    }

    HcLinkHeapSort(&Elements, [](const HC_SIG_ELEMENT& Left, const HC_SIG_ELEMENT& Right) -> int
    {
        if (Left.Register != Right.Register)
            return Left.Register < Right.Register ? -1 : 1;
        if (Left.Mask != Right.Mask)
            return Left.Mask < Right.Mask ? -1 : 1;
        return 0;
    });

    for (UINT Index = 0; Index < Elements.size() && Index < Total; Index++)
    {
        const HC_SIG_ELEMENT& Element = Elements[Index];
        UINT Field = TableOffset + ElementSize * Index;

        if (MinPrecision)
        {
            Pool.PatchUint(Field, 0);
            Field += 4;
        }
        Pool.PatchUint(Field, Element.Name);
        Pool.PatchUint(Field + 4, Element.Index);
        Pool.PatchUint(Field + 8, Element.SystemValue);
        Pool.PatchUint(Field + 12, Element.ComponentType);
        Pool.PatchUint(Field + 16, Element.Register);
        Pool.PatchUint(Field + 20, Element.Mask | ((UINT)Element.ReadWrite << 8));
        if (MinPrecision)
            Pool.PatchUint(Field + 24, Element.MinPrecision);
    }

    Chunk = Pool.Finish();
    if (MinPrecision)
        Tag = Input ? HC_TAG_ISG1 : HC_TAG_OSG1;
    else
        Tag = Input ? HC_TAG_ISGN : HC_TAG_OSGN;
    return Writer->Add(Tag, Chunk.data(), (UINT)Chunk.size());
}

UINT
HcGraphLinker::EmitType(
    _Inout_ HcLinkPool* Pool,
    _In_ const HC_LINK_NODE* Node,
    _In_ UINT TypeOffset)
{
    const BYTE* Rdef = Node->Rdef;
    BYTE Type[HC_RDEF_TYPE_SIZE];
    UINT Offset;
    UINT Members;

    memcpy(Type, Rdef + TypeOffset, sizeof(Type));
    Offset = Pool->Add(Type, sizeof(Type), TRUE, FALSE);
    Pool->PatchUint(Offset + 32, Pool->AddString((const char*)Rdef + HcReadUint(Type + 32), TRUE));
    Pool->PatchUint(Offset + 16, 0);
    Pool->PatchUint(Offset + 20, 0);
    Pool->PatchUint(Offset + 24, 0);
    Pool->PatchUint(Offset + 28, 0);

    Members = HcReadUshort(Type + 10);
    if (Members != 0)
    {
        std::vector<BYTE> Table(HC_RDEF_MEMBER_SIZE * Members);
        UINT Source = HcReadUint(Type + 12);
        UINT TableOffset = Pool->Add(Table.data(), (UINT)Table.size(), TRUE, FALSE);

        Pool->PatchUint(Offset + 12, TableOffset);
        for (UINT Member = 0; Member < Members; Member++)
        {
            const BYTE* Entry = Rdef + Source + HC_RDEF_MEMBER_SIZE * Member;
            UINT At = TableOffset + HC_RDEF_MEMBER_SIZE * Member;

            Pool->PatchUint(At, Pool->AddString((const char*)Rdef + HcReadUint(Entry), TRUE));
            Pool->PatchUint(At + 8, HcReadUint(Entry + 8));
            Pool->PatchUint(At + 4, EmitType(Pool, Node, HcReadUint(Entry + 4)));
        }
    }

    return Offset;
}

/* Name of a binding as the linked shader reflects it, with the namespace in front */
static std::string
HcLinkFullName(
    _In_ const HcBoundModule* Instance,
    _In_z_ const char* Name)
{
    if (Instance->Namespace.empty())
        return Name;
    return Instance->Namespace + "::" + Name;
}

VOID
HcGraphLinker::EmitBuffer(
    _Inout_ HcLinkPool* Pool,
    _In_ const HC_LINK_BINDING& Binding,
    _In_ UINT Entry,
    _In_ UINT BufferTable)
{
    const HC_LINK_NODE* Node = Binding.Node;
    const BYTE* Rdef = Node->Rdef;
    const BYTE* Buffer = Rdef + HcReadAt(Rdef, 4) + HC_RDEF_BUFFER_SIZE * Binding.Buffer;
    UINT At = BufferTable + HC_RDEF_BUFFER_SIZE * Entry;
    UINT Variables = HcReadUint(Buffer + 4);
    UINT VariableSource = HcReadUint(Buffer + 8);
    std::string Name = HcLinkFullName(Node->Instance, (const char*)Rdef + HcReadUint(Buffer));
    std::vector<BYTE> Table(HC_RDEF_VARIABLE_SIZE * Variables);
    UINT TableOffset;

    Pool->Patch(At, Buffer, HC_RDEF_BUFFER_SIZE);
    Pool->PatchUint(At, Pool->AddString(Name.c_str(), TRUE));

    TableOffset = Pool->Add(Table.data(), (UINT)Table.size(), TRUE, FALSE);
    Pool->PatchUint(At + 8, TableOffset);

    for (UINT Variable = 0; Variable < Variables; Variable++)
    {
        const BYTE* Source = Rdef + VariableSource + HC_RDEF_VARIABLE_SIZE * Variable;
        UINT Into = TableOffset + HC_RDEF_VARIABLE_SIZE * Variable;

        Pool->Patch(Into, Source, HC_RDEF_VARIABLE_SIZE);
        Pool->PatchUint(Into + 4, HcReadUint(Source + 4) + Binding.Offset);
        Pool->PatchUint(Into + 12, HcReadUint(Source + 12) | D3D_SVF_USED);
        Pool->PatchUint(Into, Pool->AddString((const char*)Rdef + HcReadUint(Source), TRUE));
        if (HcReadUint(Source + 20) != 0)
            Pool->PatchUint(Into + 20, Pool->Add(Rdef + HcReadUint(Source + 20), HcReadUint(Source + 8), TRUE, TRUE));
        Pool->PatchUint(Into + 16, EmitType(Pool, Node, HcReadUint(Source + 16)));
    }
}

HRESULT
HcGraphLinker::EmitReflection(
    _Inout_ HcContainerWriter* Writer)
{
    static const char Creator[] = "Microsoft (R) Shader Linker";
    HcLinkPool Pool;
    UINT Header[15] = {};
    UINT HeaderOffset;
    UINT BindingTable;
    UINT BufferTable;
    UINT BindingCount = (UINT)Bindings.size() + ClipBufferCount;
    UINT BufferEntries = BufferCount + ClipBufferCount;
    std::vector<BYTE> Zero;
    std::vector<BYTE> Chunk;
    UINT Entry = 0;
    UINT Next;

    HeaderOffset = Pool.Add(Header, sizeof(Header), TRUE, FALSE);
    Header[6] = Pool.Add(Creator, sizeof(Creator), FALSE, FALSE);

    Zero.assign(HC_RDEF_BINDING_SIZE * BindingCount, 0);
    BindingTable = Pool.Add(Zero.data(), (UINT)Zero.size(), TRUE, FALSE);
    Zero.assign(HC_RDEF_BUFFER_SIZE * BufferEntries, 0);
    BufferTable = Pool.Add(Zero.data(), (UINT)Zero.size(), TRUE, FALSE);

    Header[0] = BufferEntries;
    Header[1] = BufferTable;
    Header[2] = BindingCount;
    Header[3] = BindingTable;
    Header[4] = Profile->LegacyVersion;
    Header[5] = 0;
    Header[7] = HC_FOURCC('R', 'D', '1', '1');
    Header[8] = HC_RDEF_HEADER_SIZE;
    Header[9] = HC_RDEF_BUFFER_SIZE;
    Header[10] = HC_RDEF_VARIABLE_SIZE - 8;
    Header[11] = HC_RDEF_VARIABLE_SIZE;
    Header[12] = HC_RDEF_TYPE_SIZE;
    Header[13] = HC_RDEF_MEMBER_SIZE;
    Header[14] = 0;
    Pool.Patch(HeaderOffset, Header, sizeof(Header));

    for (Next = 0; Next < Bindings.size(); Next++)
    {
        const HC_LINK_BINDING& Binding = Bindings[Next];
        const BYTE* Source = Binding.Node->Rdef + HcReadAt(Binding.Node->Rdef, 12) + HC_RDEF_BINDING_SIZE * Binding.Binding;
        UINT At = BindingTable + HC_RDEF_BINDING_SIZE * Next;
        UINT Type = HcReadUint(Source + 4);
        std::string Name = HcLinkFullName(Binding.Node->Instance, (const char*)Binding.Node->Rdef + HcReadUint(Source));

        Pool.Patch(At, Source, HC_RDEF_BINDING_SIZE);
        Pool.PatchUint(At + 20, Binding.Slot);
        Pool.PatchUint(At, Pool.AddString(Name.c_str(), TRUE));

        if (Binding.AsUav)
        {
            switch (Type)
            {
                case D3D_SIT_TBUFFER:
                case D3D_SIT_TEXTURE:
                    Pool.PatchUint(At + 4, D3D_SIT_UAV_RWTYPED);
                    break;
                case D3D_SIT_STRUCTURED:
                    Pool.PatchUint(At + 4, D3D_SIT_UAV_RWSTRUCTURED);
                    break;
                case D3D_SIT_BYTEADDRESS:
                    Pool.PatchUint(At + 4, D3D_SIT_UAV_RWBYTEADDRESS);
                    break;
            }
        }

        switch (Type)
        {
            case D3D_SIT_CBUFFER:
            case D3D_SIT_TBUFFER:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                if (Binding.Buffer != MAXUINT)
                    EmitBuffer(&Pool, Binding, Entry, BufferTable);
                Entry++;
                break;
        }
    }

    for (UINT Plane = 0; Plane < Linker->ClipPlanes.size(); Plane++)
    {
        UINT Slot = Linker->ClipPlanes[Plane].Slot;
        UINT At = BindingTable + HC_RDEF_BINDING_SIZE * Next;

        UINT Name;

        if (Slot >= Buffers.size() || !Buffers[Slot].ClipPlane)
            continue;

        /* Planes sharing a buffer each get a binding; the ones past the table only add their name */
        Name = Pool.AddString(HcFormat("$CBufferForClipPlane_%u", Plane).c_str(), TRUE);
        if (Next < BindingCount)
        {
            Pool.PatchUint(At + 4, D3D_SIT_CBUFFER);
            Pool.PatchUint(At + 20, Slot);
            Pool.PatchUint(At + 24, 1);
            Pool.PatchUint(At, Name);
        }
        Next++;
    }

    Chunk = Pool.Finish();
    return Writer->Add(HC_TAG_RDEF, Chunk.data(), (UINT)Chunk.size());
}

HRESULT
HcGraphLinker::EmitTrailer(
    _Inout_ HcContainerWriter* Writer)
{
    UINT Stat[37] = {};
    BOOL HaveStat = FALSE;
    HRESULT hr;

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        const HcContainer& Container = Nodes[Position].Function->Container;
        const BYTE* Data;
        UINT Size;

        if (Container.Lookup(HC_TAG_SFI0, &Data, &Size))
        {
            UINT64 Flags;

            if (Size < 8)
                return E_FAIL;
            memcpy(&Flags, Data, sizeof(Flags));
            Linker->FeatureFlags |= Flags;
        }

        if (Container.Lookup(HC_TAG_STAT, &Data, &Size))
        {
            UINT Field[37] = {};

            if (Size != 148 && Size != 116)
                return E_FAIL;
            memcpy(Field, Data, Size);
            HaveStat = TRUE;
            Stat[0] += Field[0];
            for (UINT Index = 3; Index <= 9; Index++)
                Stat[Index] += Field[Index];
            for (UINT Index = 11; Index <= 22; Index++)
                Stat[Index] += Field[Index];
            Stat[26] += Field[26];
            Stat[27] += Field[27];
            Stat[28] |= Field[28];
            if (Size == 148)
            {
                Stat[34] += Field[34];
                Stat[35] += Field[35];
                Stat[36] += Field[36];
            }
        }
    }

    if (Linker->FeatureFlags != 0)
    {
        hr = Writer->Add(HC_TAG_SFI0, &Linker->FeatureFlags, sizeof(Linker->FeatureFlags));
        if (FAILED(hr))
            return hr;
    }

    if (!HaveStat && Nodes.size() != 2)
        return S_OK;

    Stat[19] += Movs;
    Stat[0] = Stat[0] + 3 + Movs + Calls - (UINT)Nodes.size();
    Stat[1] = TempCount;
    Stat[2] = ImmediateCount;
    Stat[10] = ArrayRegisters;
    Stat[28] |= SampleFrequency ? 1 : 0;
    return Writer->Add(HC_TAG_STAT, Stat, Profile->Major < 5 ? 116 : 148);
}

HRESULT
HcGraphLinker::Run(
    _Inout_ HcContainerWriter* Writer)
{
    HRESULT hr;

    Profile = Linker->Profile;
    Graph = Linker->Entry->Graph;
    if (Graph == nullptr)
        return E_FAIL;

    Slots.resize(Profile->TempRegisters);
    Buffers.resize(Profile->BufferSlots);
    Samplers.resize(Profile->SamplerSlots);

    hr = PrepareNodes();
    if (SUCCEEDED(hr))
        hr = CheckPrototypes();
    if (SUCCEEDED(hr))
        hr = CollectBindings();
    if (SUCCEEDED(hr))
        hr = FinalizeSignature(TRUE);
    if (SUCCEEDED(hr))
        hr = FinalizeSignature(FALSE);
    if (SUCCEEDED(hr))
        hr = AnalyzeFunctions();
    if (SUCCEEDED(hr))
        hr = AllocateRegisters();
    if (SUCCEEDED(hr))
        hr = EmitCode(Writer);
    if (SUCCEEDED(hr))
        hr = EmitSignature(Writer, TRUE);
    if (SUCCEEDED(hr))
        hr = EmitSignature(Writer, FALSE);
    if (SUCCEEDED(hr))
        hr = EmitReflection(Writer);
    if (SUCCEEDED(hr))
        hr = EmitTrailer(Writer);
    if (SUCCEEDED(hr) && TempCount + ArrayRegisters >= Profile->TempRegisters)
    {
        hr = Fail(HC_LINK_E_TEMPS, HC_LINKER "total number of registers %u exceeds %u.", TempCount + ArrayRegisters,
                  Profile->TempRegisters);
    }

    /* Level 9 targets also need the legacy shader model 2 blob */
    if (SUCCEEDED(hr) && Linker->Target->Legacy != nullptr)
        hr = E_NOTIMPL;
    return hr;
}

HRESULT
HcLinkGraph(
    _Inout_ HcFunctionLinker* Linker,
    _Inout_ HcContainerWriter* Writer)
{
    HcGraphLinker Session(Linker);

    return Session.Run(Writer);
}
