/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private state of the function linking graph linker
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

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
    /* Level 9: the neighbor may read or write the register in place */
    BOOL Forward = TRUE;

    VOID Refresh(VOID);
    VOID SetLive(_In_ UINT Component);
    VOID SetWide(_In_ UINT Component, _In_ BOOL Value);
    HRESULT Check(VOID) const;
    VOID Claim(_In_ UINT Register, _In_ UINT RegisterType, _In_ UINT Precision);
    UINT LiveMask(VOID) const;
};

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

    /* Level 9: shader sampler and constant registers of the function, mapped to the linked ones */
    std::vector<UINT> LegacySamplers;
    std::vector<UINT> LegacyConstants[3];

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

/* Level 9 constant tables: float vectors, booleans and integers */
enum HC_LEGACY_TABLE
{
    HcLegacyVectors,
    HcLegacyBools,
    HcLegacyInts,
};

/* What a level 9 constant register holds */
enum HC_LEGACY_SOURCE
{
    HcLegacyBufferVector,
    HcLegacyBufferBool,
    HcLegacyBufferInt,
    HcLegacyLiteralVector,
    HcLegacyLiteralBool,
    HcLegacyLiteralInt,
    HcLegacyPositionOffset,
};

/*
 * A level 9 constant register. Buffer backed entries keep the slot and component in Data[0],
 * the buffer entry in Data[1], the register count in Data[2] and the conversions in Data[3];
 * literals keep their four values.
 */
struct HC_LEGACY_CONSTANT
{
    UINT Id;
    UINT Source;
    UINT Data[4];
};

/* A level 9 sampler register: the linked sampler and resource slots it combines */
struct HC_LEGACY_SAMPLER
{
    UINT Sampler;
    UINT Resource;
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

/* Rules for a semantic; the entry with no name catches everything the table does not list */
const HC_LINK_SEMANTIC*
HcLinkFindSemantic(
    _In_ const HC_LINK_SEMANTIC* const* Table,
    _In_z_ const char* Name);

/* TRUE when Lanes lists components 0 to n in order and nothing after them */
BOOL
HcLinkInOrder(
    _In_reads_(4) const UCHAR* Lanes);

/* TRUE when Lanes is exactly x, y, z, w */
BOOL
HcLinkIsIdentity(
    _In_reads_(4) const UCHAR* Lanes);

/* TRUE when the version token of level 9 code is for the pixel or vertex stage Pixel names */
BOOL
HcLinkLegacyCodeMatches(
    _In_ UINT Version,
    _In_ BOOL Pixel);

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

    /* Level 9 legacy code, link9.cpp */
    HRESULT VerifyLegacySignature(_In_ BOOL Input);
    HRESULT AnalyzeLegacy(VOID);
    HRESULT AnalyzeLegacyCode(_Inout_ HC_LINK_NODE* Node);
    HRESULT CheckLegacyReads(VOID);
    HRESULT RecordLegacyBuffer(_In_ UINT Slot, _In_ UINT Entry, _In_ UINT Conversion, _In_ UINT Source, _Out_ UINT* Id);
    HRESULT RecordLegacyScalar(_In_ UINT Table, _In_ UINT Source, _In_ UINT Slot, _In_ UINT Entry, _In_ UINT Component,
                               _Out_ UINT* Id);
    HRESULT RecordLegacyLiteral(_In_ UINT Table, _In_ UINT Source, _In_reads_(4) const UINT* Values, _In_ BOOL Share,
                                _Out_ UINT* Id);
    VOID SortLegacyConstants(VOID);
    UINT CountLegacyRanges(_In_ UINT Table) const;
    HRESULT AllocateLegacyOutputs(_In_ UINT Last);
    HRESULT EmitLegacy(_Inout_ HcContainerWriter* Writer);
    HRESULT EmitLegacyCode(VOID);
    HRESULT EmitLegacyDefinitions(VOID);
    VOID EmitLegacyDeclarations(VOID);
    HRESULT EmitLegacyFunction(_In_ HC_LINK_NODE* Node);
    HRESULT RemapLegacyOperand(_In_ const HC_LINK_NODE* Node, _In_ UINT Opcode, _In_ UINT Index, _Inout_ UINT* Token);
    VOID EmitLegacyNodeMovs(_In_ HC_LINK_NODE* Node);
    VOID EmitLegacyMov(_In_ const HC_LINK_REG& Destination, _In_reads_(4) const UCHAR* DestinationLanes,
                       _In_ const HC_LINK_REG& Source, _In_reads_(4) const UCHAR* SourceLanes);
    VOID EmitPositionOffset(_In_ const HC_LINK_REG& Source);
    VOID EmitLegacyInstruction(_In_ UINT Token, _In_reads_(Count) const UINT* Operands, _In_ UINT Count);
    VOID CheckLegacyRead(_In_ UINT Source, _In_ UINT Lanes);
    VOID ValidateLegacy(_In_ UINT Token, _In_reads_(Count) const UINT* Operands, _In_ UINT Count);
    UINT LegacyReadLanes(_In_ UINT Token, _In_reads_(Index + 1) const UINT* Operands, _In_ UINT Index);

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
    std::vector<UINT> Code;

    /* Level 9 state */
    std::vector<HC_LEGACY_SAMPLER> LegacySamplers;
    std::vector<HC_LEGACY_CONSTANT> LegacyConstants[3];
    std::vector<UINT> LegacyOrder[3];
    std::vector<UINT> LegacyCode;
    /* Temp components the level 9 code has written so far */
    std::vector<UCHAR> LegacyWritten;
    /* Dependent texture read order of what each ps_2_0 temp holds */
    std::vector<UCHAR> LegacyLevels;
};
