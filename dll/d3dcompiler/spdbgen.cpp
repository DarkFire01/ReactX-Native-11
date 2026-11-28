/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CodeView symbols, types and line tables for the SPDB chunk of a debug shader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "spdb.hpp"

#include <d3d11TokenizedProgramFormat.hpp>
#include <map>
#include <set>

/* Primitive type indices the compiler uses for HLSL scalars */
#define HC_CV_T_VOID 0x0003
#define HC_CV_T_BOOL 0x0062
#define HC_CV_T_INT 0x0074
#define HC_CV_T_UINT 0x0075
#define HC_CV_T_FLOAT 0x0040
#define HC_CV_T_DOUBLE 0x0041
#define HC_CV_T_INDEX 0x0022

/* Modifier bits of LF_MODIFIER_EX */
#define HC_CV_MOD_CONST 0x0001
#define HC_CV_MOD_UNIFORM 0x0200

/* Built in HLSL type kinds of LF_HLSL */
#define HC_CV_BI_TEXTURE1D 0x0201
#define HC_CV_BI_SAMPLER 0x020A
#define HC_CV_BI_MIN10FLOAT 0x021F
#define HC_CV_BI_MIN16FLOAT 0x0220
#define HC_CV_BI_MIN12INT 0x0221
#define HC_CV_BI_MIN16INT 0x0222
#define HC_CV_BI_MIN16UINT 0x0223

#define HC_CV_COMPILER_NAME "Microsoft (R) HLSL Shader Compiler 10.1"

/* Byte offset and size of one shader instruction */
struct HC_PDB_INSTRUCTION
{
    UINT Offset;
    UINT Size;
    UINT Site;
};

/* Where one component of a variable lives over a range of code */
struct HC_PDB_PIECE_RANGE
{
    UINT RegisterType;
    UINT Register;
    UINT Component;
    /* Byte offset in the register file; special registers count from negative register numbers */
    UINT Index;
    /* Geometry shader inputs also name the vertex */
    UINT Vertex = HC_NONE;
    /* Register indices the range names; HC_NONE means one, or two with a vertex */
    UINT Indices = HC_NONE;
    UINT Offset;
    UINT Size = 4;
    UINT Start;
    UINT Length;
    /* A whole indexable temp, which is not marked spilled like members are */
    BOOL Whole = FALSE;
};

/* A variable of one frame and the ranges its components live in */
struct HC_PDB_LOCAL
{
    const HC_VARIABLE* Variable = nullptr;
    const HC_FUNCTION* ReturnOf = nullptr;
    std::vector<HC_PDB_PIECE_RANGE> Pieces;
};

/* The entry point or one inlined call, with the instructions that run on its behalf */
struct HC_PDB_FRAME
{
    std::vector<HC_PDB_LOCAL> Locals;
    UINT Site = HC_NONE;
    UINT Parent = HC_NONE;
    const HC_FUNCTION* Callee = nullptr;
    std::vector<UINT> Children;
    UINT First = MAXUINT;
    UINT Last = 0;
    std::vector<UINT> Files;
};

/* State of the binary annotation encoder: the previous position and code offset */
struct HC_PDB_ANNOTATION_STATE
{
    UINT File;
    INT Line;
    INT Column;
    INT EndLine;
    INT EndColumn;
    UINT Offset;
};

class HcPdbBuilder
{
public:
    HcPdbBuilder(_In_ const HcPreprocessor& Preprocessor, _In_ HcProgram& Prog, _In_ const HcIr& Code,
                 _In_ const HC_SHADER_CODE& Shader, _In_ HC_FUNCTION* Function, _In_ const HC_TARGET& Tgt)
        : Pp(Preprocessor), Program(Prog), Ir(Code), Out(Shader), Entry(Function), Target(Tgt)
    {
    }

    HRESULT Build(_Out_ HC_PDB_CONTENT& Content);

private:
    UINT AddType(_In_ HcCvBuffer& Record);
    UINT TypeOf(_In_ const HC_TYPE* Type);
    UINT LayoutSize(_In_ const HC_TYPE* Type) const;
    UINT ArrayStride(_In_ const HC_TYPE* Element) const;
    UINT Modified(_In_ UINT Type, _In_ UINT Modifier);
    UINT ConstOf(_In_ const HC_TYPE* Type);
    UINT FunctionType(_In_ const HC_FUNCTION* Function);
    UINT FileOf(_In_ const std::string* File) const;
    VOID CollectInstructions(VOID);
    UINT RootSite(_In_ UINT Site) const;
    HC_LOCATION SiteLocation(_In_ UINT Site, _In_ BOOL Statement) const;
    VOID BuildLines(VOID);
    VOID BuildSymbols(VOID);
    VOID BuildGlobals(VOID);
    VOID BuildFrames(VOID);
    VOID EmitVariable(_Inout_ HcCvBuffer& Symbols, _In_ const std::string& Name, _In_ UINT Type, _In_ UINT Flags,
                      _In_ BOOL Aggregate,
                      _In_ const std::vector<HC_PDB_PIECE_RANGE>& Pieces);
    VOID EmitSignatureVariables(_Inout_ HcCvBuffer& Symbols);
    VOID BuildLocals(VOID);
    VOID EmitLocals(_Inout_ HcCvBuffer& Symbols, _In_ UINT Frame);
    BOOL InFrame(_In_ UINT Frame, _In_ UINT Instruction) const;
    UINT FrameStart(_In_ UINT Frame) const;
    UINT FrameEnd(_In_ UINT Frame) const;
    UINT SiteIn(_In_ UINT Frame, _In_ UINT Instruction) const;
    VOID Annotate(_In_ UINT Frame, _Inout_ HcCvBuffer& Annotations);
    VOID EncodeRange(_Inout_ HcCvBuffer& Annotations, _In_ UINT Start, _In_ UINT End, _In_ BOOL Contiguous,
                     _In_ const HC_LOCATION& Where, _Inout_ HC_PDB_ANNOTATION_STATE& State);
    UINT AddId(_In_ HcCvBuffer& Record);
    VOID EmitFrame(_Inout_ HcCvBuffer& Symbols, _In_ UINT Frame, _In_ UINT Parent);
    std::string ProfileName(VOID) const;

    const HcPreprocessor& Pp;
    HcProgram& Program;
    const HcIr& Ir;
    const HC_SHADER_CODE& Out;
    HC_FUNCTION* Entry;
    const HC_TARGET& Target;

    HC_PDB_CONTENT* Result = nullptr;
    std::vector<const std::string*> FileKeys;
    std::map<std::vector<BYTE>, UINT> TypeIndex;
    /* Types of constant buffer variables use the register packed layout */
    BOOL Packed = FALSE;
    std::vector<HC_PDB_INSTRUCTION> Instructions;
    std::vector<HC_PDB_FRAME> Frames;
    std::vector<std::vector<UINT>> Chains;
    std::map<UINT, UINT> FrameOfSite;
    std::map<std::vector<BYTE>, UINT> IdIndex;
    HcCvBuffer Inlinees;
    UINT CodeStart = 0;
    UINT CodeSize = 0;
};

/* Appends a type record once; identical records share an index like the database merges them */
UINT
HcPdbBuilder::AddType(
    _Inout_ HcCvBuffer& Record)
{
    std::map<std::vector<BYTE>, UINT>::iterator Found;
    UINT Index;

    Record.PutUshort(0, Record.Size() - 2);
    Found = TypeIndex.find(Record.Data);
    if (Found != TypeIndex.end())
        return Found->second;

    Index = 0x1000 + (UINT)Result->Types.size();
    TypeIndex[Record.Data] = Index;
    Result->Types.push_back(Record.Data);
    return Index;
}

static VOID
HcCvNumeric(
    _Inout_ HcCvBuffer& Record,
    _In_ UINT Value)
{
    if (Value < 0x8000)
    {
        Record.Ushort(Value);
        return;
    }

    Record.Ushort(HC_CV_LF_ULONG);
    Record.Uint(Value);
}

UINT
HcPdbBuilder::Modified(
    _In_ UINT Type,
    _In_ UINT Modifier)
{
    HcCvBuffer Record;

    Record.Ushort(0);
    Record.Ushort(HC_CV_LF_MODIFIER_EX);
    Record.Uint(Type);
    Record.Ushort(1);
    Record.Ushort(Modifier);
    return AddType(Record);
}

/* Size of a value without the constant buffer register alignment, the layout of locals and parameters */
static UINT
HcPdbTightSize(
    _In_ const HC_TYPE* Type)
{
    UINT Scalar = Type->Base == HcBaseDouble ? 8 : 4;
    UINT Size = 0;

    switch (Type->Shape)
    {
        case HcShapeScalar:
            return Scalar;
        case HcShapeVector:
            return Type->Columns * Scalar;
        case HcShapeMatrix:
            return Type->Rows * Type->Columns * Scalar;
        case HcShapeArray:
            return Type->Count * HcPdbTightSize(Type->Element);
        case HcShapeStruct:
            for (const HC_FIELD& Field : Type->Struct->Fields)
                Size += HcPdbTightSize(Field.Type);
            return Size;
        default:
            return 0;
    }
}

/* Byte offset of a component, counted the way lowering lays values out, in the tight layout */
static UINT
HcPdbTightOffset(
    _In_ const HC_TYPE* Type,
    _In_ UINT Index)
{
    UINT Scalar = Type->Base == HcBaseDouble ? 8 : 4;
    UINT Offset = 0;
    UINT Count;

    switch (Type->Shape)
    {
        case HcShapeVector:
            return Index * Scalar;
        case HcShapeMatrix:
            if (HcIsRowMajor(Type))
                return Index * Scalar;
            return ((Index % Type->Columns) * Type->Rows + Index / Type->Columns) * Scalar;
        case HcShapeArray:
            Count = HcComponentCount(Type->Element);
            return (Index / Count) * HcPdbTightSize(Type->Element) + HcPdbTightOffset(Type->Element, Index % Count);
        case HcShapeStruct:
            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                Count = HcComponentCount(Field.Type);
                if (Index < Count)
                    return Offset + HcPdbTightOffset(Field.Type, Index);
                Index -= Count;
                Offset += HcPdbTightSize(Field.Type);
            }
            return Offset;
        default:
            return 0;
    }
}

/* Size of a value in the layout the debug types describe */
UINT
HcPdbBuilder::LayoutSize(
    _In_ const HC_TYPE* Type) const
{
    if (!Packed)
        return HcPdbTightSize(Type);
    if (Type->Shape == HcShapeMatrix)
        return (Type->Columns - 1) * 16 + Type->Rows * (Type->Base == HcBaseDouble ? 8 : 4);
    return HcBufferSize(Type);
}

UINT
HcPdbBuilder::ArrayStride(
    _In_ const HC_TYPE* Element) const
{
    return Packed ? (HcBufferSize(Element) + 15) & ~15u : HcPdbTightSize(Element);
}

UINT
HcPdbBuilder::TypeOf(
    _In_ const HC_TYPE* Type)
{
    HcCvBuffer Record;
    UINT Element;

    Record.Ushort(0);
    switch (Type->Shape)
    {
        case HcShapeVoid:
            return HC_CV_T_VOID;

        case HcShapeScalar:
            switch (Type->Base)
            {
                case HcBaseBool:
                    return HC_CV_T_BOOL;
                case HcBaseInt:
                    return HC_CV_T_INT;
                case HcBaseUint:
                    return HC_CV_T_UINT;
                case HcBaseDouble:
                    return HC_CV_T_DOUBLE;
                case HcBaseMin16Float:
                case HcBaseMin10Float:
                case HcBaseMin16Int:
                case HcBaseMin12Int:
                case HcBaseMin16Uint:
                    Record.Ushort(HC_CV_LF_HLSL);
                    Record.Uint(0);
                    Record.Ushort(Type->Base == HcBaseMin16Float  ? HC_CV_BI_MIN16FLOAT
                                  : Type->Base == HcBaseMin10Float ? HC_CV_BI_MIN10FLOAT
                                  : Type->Base == HcBaseMin16Int   ? HC_CV_BI_MIN16INT
                                  : Type->Base == HcBaseMin12Int   ? HC_CV_BI_MIN12INT
                                                                   : HC_CV_BI_MIN16UINT);
                    Record.Ushort(0);
                    HcCvNumeric(Record, 4);
                    return AddType(Record);
                default:
                    return HC_CV_T_FLOAT;
            }

        case HcShapeVector:
            Element = TypeOf(Program.Scalar(Type->Base));
            Record.Ushort(HC_CV_LF_VECTOR);
            Record.Uint(Element);
            Record.Uint(Type->Columns);
            HcCvNumeric(Record, LayoutSize(Type));
            Record.String(HcTypeName(Type));
            return AddType(Record);

        case HcShapeMatrix:
            Element = TypeOf(Program.Scalar(Type->Base));
            Record.Ushort(HC_CV_LF_MATRIX);
            Record.Uint(Element);
            Record.Uint(Type->Rows);
            Record.Uint(Type->Columns);
            Record.Uint(Packed ? 16 : (HcIsRowMajor(Type) ? Type->Columns : Type->Rows) * 4);
            Record.Byte(HcIsRowMajor(Type) ? 1 : 0);
            HcCvNumeric(Record, LayoutSize(Type));
            Record.String(HcFormat("%s%ux%u", HcBaseName(Type->Base), Type->Rows, Type->Columns));
            return AddType(Record);

        case HcShapeArray:
            Element = TypeOf(Type->Element);
            Record.Ushort(HC_CV_LF_STRIDED_ARRAY);
            Record.Uint(Element);
            Record.Uint(HC_CV_T_INDEX);
            Record.Uint(ArrayStride(Type->Element));
            HcCvNumeric(Record, LayoutSize(Type));
            Record.String("");
            return AddType(Record);

        case HcShapeStruct:
        {
            HcCvBuffer Fields;
            UINT FieldList;
            UINT Offset = 0;

            Fields.Ushort(0);
            Fields.Ushort(HC_CV_LF_FIELDLIST);
            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                UINT FieldType = TypeOf(Field.Type);
                UINT FieldSize = Packed ? HcBufferSize(Field.Type) : HcPdbTightSize(Field.Type);
                BOOL Aligned = HcBufferStartsRegister(Field.Type);

                if (Packed && (Aligned || (Offset & 15) + FieldSize > 16))
                    Offset = (Offset + 15) & ~15u;

                Fields.Ushort(HC_CV_LF_MEMBER);
                Fields.Ushort(3);
                Fields.Uint(FieldType);
                HcCvNumeric(Fields, Offset);
                Fields.String(Field.Name);
                Fields.PadTo4(TRUE);
                Offset += FieldSize;
            }
            FieldList = AddType(Fields);

            Record.Ushort(HC_CV_LF_STRUCTURE);
            Record.Ushort((UINT)Type->Struct->Fields.size());
            Record.Ushort(0);
            Record.Uint(FieldList);
            Record.Uint(0);
            Record.Uint(0);
            HcCvNumeric(Record, LayoutSize(Type));
            Record.String(Type->Struct->Name);
            return AddType(Record);
        }

        case HcShapeObject:
        {
            UINT Inner = 0;
            UINT Kind;

            switch (Type->Object)
            {
                case HcObjectSampler:
                case HcObjectSampler1D:
                case HcObjectSampler2D:
                case HcObjectSampler3D:
                case HcObjectSamplerCube:
                    Kind = HC_CV_BI_SAMPLER;
                    break;
                case HcObjectSamplerComparison:
                    Kind = HC_CV_BI_SAMPLER + 1;
                    break;
                case HcObjectByteAddressBuffer:
                case HcObjectRWByteAddressBuffer:
                    Inner = HC_CV_T_UINT;
                    Kind = Type->Object == HcObjectByteAddressBuffer ? 0x0218 : 0x0219;
                    break;
                default:
                {
                    /* The rest follow the order of the built in kind list */
                    static const HC_OBJECT Order[] = {
                        HcObjectTexture1D, HcObjectTexture1DArray, HcObjectTexture2D, HcObjectTexture2DArray,
                        HcObjectTexture3D, HcObjectTextureCube, HcObjectTextureCubeArray, HcObjectTexture2DMS,
                        HcObjectTexture2DMSArray, HcObjectNone, HcObjectNone, HcObjectBuffer, HcObjectPointStream,
                        HcObjectLineStream, HcObjectTriangleStream, HcObjectInputPatch, HcObjectOutputPatch,
                        HcObjectRWTexture1D, HcObjectRWTexture1DArray, HcObjectRWTexture2D, HcObjectRWTexture2DArray,
                        HcObjectRWTexture3D, HcObjectRWBuffer, HcObjectNone, HcObjectNone, HcObjectStructuredBuffer,
                        HcObjectRWStructuredBuffer, HcObjectAppendStructuredBuffer, HcObjectConsumeStructuredBuffer,
                    };
                    HC_OBJECT Object = Type->Object == HcObjectTexture ? HcObjectTexture2D : Type->Object;

                    Kind = HC_CV_BI_TEXTURE1D;
                    for (UINT Index = 0; Index < ARRAYSIZE(Order); Index++)
                    {
                        if (Order[Index] == Object)
                            Kind = HC_CV_BI_TEXTURE1D + Index;
                    }
                    if (Type->Inner != nullptr)
                        Inner = TypeOf(Type->Inner);
                    else if (Object != HcObjectPointStream && Object != HcObjectLineStream &&
                             Object != HcObjectTriangleStream)
                        Inner = TypeOf(Program.Vector(HcBaseFloat, 4));
                    break;
                }
            }

            Record.Ushort(HC_CV_LF_HLSL);
            Record.Uint(Inner);
            Record.Ushort(Kind);
            Record.Ushort(0);
            HcCvNumeric(Record, 0);
            return AddType(Record);
        }

        default:
            return HC_CV_T_VOID;
    }
}

/* Const applies to the elements of an array and to everything else as a whole */
UINT
HcPdbBuilder::ConstOf(
    _In_ const HC_TYPE* Type)
{
    if (Type->Shape == HcShapeArray)
    {
        HcCvBuffer Record;

        Record.Ushort(0);
        Record.Ushort(HC_CV_LF_STRIDED_ARRAY);
        Record.Uint(ConstOf(Type->Element));
        Record.Uint(HC_CV_T_INDEX);
        Record.Uint(ArrayStride(Type->Element));
        HcCvNumeric(Record, LayoutSize(Type));
        Record.String("");
        return AddType(Record);
    }

    return Modified(TypeOf(Type), HC_CV_MOD_CONST);
}

UINT
HcPdbBuilder::FunctionType(
    _In_ const HC_FUNCTION* Function)
{
    HcCvBuffer Arguments;
    HcCvBuffer Record;
    UINT ArgumentList;
    UINT Return;
    std::vector<UINT> Types;

    for (const HC_VARIABLE* Parameter : Function->Parameters)
        Types.push_back(TypeOf(Parameter->Type));

    Arguments.Ushort(0);
    Arguments.Ushort(HC_CV_LF_ARGLIST);
    Arguments.Uint((UINT)Types.size());
    for (UINT Type : Types)
        Arguments.Uint(Type);
    ArgumentList = AddType(Arguments);
    Return = Modified(TypeOf(Function->ReturnType), HC_CV_MOD_CONST);

    Record.Ushort(0);
    Record.Ushort(HC_CV_LF_PROCEDURE);
    Record.Uint(Return);
    Record.Byte(0x17);
    Record.Byte(0);
    Record.Ushort((UINT)Types.size());
    Record.Uint(ArgumentList);
    return AddType(Record);
}

UINT
HcPdbBuilder::FileOf(
    _In_ const std::string* File) const
{
    for (UINT Index = 0; Index < FileKeys.size(); Index++)
    {
        if (File != nullptr && *FileKeys[Index] == *File)
            return Index;
    }

    return HC_NONE;
}

/* Splits the code after the declarations into instructions and tags each with its site */
VOID
HcPdbBuilder::CollectInstructions(VOID)
{
    UINT Mark = 0;
    UINT Site = HC_NONE;
    UINT Token;

    CodeSize = (UINT)Out.Tokens.size() * sizeof(UINT);
    if (Out.Sites.empty())
        return;

    Token = Out.Sites[0].Token;
    CodeStart = Token * sizeof(UINT);
    while (Token < Out.Tokens.size())
    {
        UINT Opcode = DECODE_D3D10_SB_OPCODE_TYPE(Out.Tokens[Token]);
        UINT Length = DECODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(Out.Tokens[Token]);

        if (Opcode == D3D10_SB_OPCODE_CUSTOMDATA && Token + 1 < Out.Tokens.size())
            Length = Out.Tokens[Token + 1];
        if (Length == 0)
            break;

        while (Mark < Out.Sites.size() && Out.Sites[Mark].Token <= Token)
        {
            if (Out.Sites[Mark].Site != HC_NONE || Site == HC_NONE)
                Site = Out.Sites[Mark].Site;
            Mark++;
        }

        Instructions.push_back({ Token * (UINT)sizeof(UINT), Length * (UINT)sizeof(UINT), Site });
        Token += Length;
    }
}

UINT
HcPdbBuilder::RootSite(
    _In_ UINT Site) const
{
    while (Site != HC_NONE && Ir.Sites[Site].Caller != HC_NONE)
        Site = Ir.Sites[Site].Caller;
    return Site;
}

/* Where code without a site of its own goes: the end of the entry point's body */
HC_LOCATION
HcPdbBuilder::SiteLocation(
    _In_ UINT Site,
    _In_ BOOL Statement) const
{
    HC_LOCATION End;

    if (Site != HC_NONE)
        return Statement ? Ir.Sites[Site].Statement : Ir.Sites[Site].Expression;

    if (Entry->Body != nullptr)
        End = Entry->Body->Location;
    End.Line = End.EndLine;
    End.Column = End.EndColumn;
    return End;
}

VOID
HcPdbBuilder::BuildLines(VOID)
{
    HcCvBuffer Lines;
    UINT Index = 0;

    Lines.Uint(0);
    Lines.Ushort(1);
    Lines.Ushort(1);
    Lines.Uint(CodeSize);

    /* One block per run of instructions from the same file, two rows per instruction */
    while (Index < Instructions.size())
    {
        HC_LOCATION First = SiteLocation(RootSite(Instructions[Index].Site), TRUE);
        UINT File = FileOf(First.File);
        UINT End = Index;
        std::vector<HC_LOCATION> Rows;
        std::vector<UINT> Offsets;

        while (End < Instructions.size())
        {
            UINT Root = RootSite(Instructions[End].Site);
            HC_LOCATION Statement = SiteLocation(Root, TRUE);

            if (FileOf(Statement.File) != File)
                break;
            Rows.push_back(Statement);
            Rows.push_back(SiteLocation(Root, FALSE));
            Offsets.push_back(Instructions[End].Offset);
            End++;
        }

        if (File != HC_NONE)
        {
            Lines.Uint(File * 24);
            Lines.Uint((UINT)Rows.size());
            Lines.Uint(12 + (UINT)Rows.size() * 12);
            for (UINT Row = 0; Row < Rows.size(); Row++)
            {
                Lines.Uint(Offsets[Row / 2]);
                Lines.Uint((Rows[Row].Line & 0xFFFFFF) | ((Row & 1) ? 0 : 0x80000000u));
            }
            for (const HC_LOCATION& Row : Rows)
            {
                Lines.Ushort(Row.Column + 1);
                Lines.Ushort((Row.EndLine == Row.Line ? Row.EndColumn : Row.Column) + 1);
            }
        }

        Index = End == Index ? Index + 1 : End;
    }

    Result->Lines = std::move(Lines.Data);
}

std::string
HcPdbBuilder::ProfileName(VOID) const
{
    if (Target.Level9)
        return HcFormat("%cs_4_0_level_9_%u", Target.Stage, Target.LegacyMinor);
    return HcFormat("%cs_%u_%u", Target.Stage, Target.Major, Target.Minor);
}

/* Groups instructions by the inlined calls they come from; frame 0 is the entry point */
VOID
HcPdbBuilder::BuildFrames(VOID)
{
    std::map<UINT, UINT>& BySite = FrameOfSite;

    Frames.assign(1, HC_PDB_FRAME());
    Chains.assign(Instructions.size(), {});
    for (UINT Index = 0; Index < Instructions.size(); Index++)
    {
        std::vector<UINT> Calls;
        std::vector<const HC_FUNCTION*> Callees;
        UINT Site = Instructions[Index].Site;

        /* A site that names a caller belongs to the function that call went to */
        while (Site != HC_NONE && Ir.Sites[Site].Caller != HC_NONE)
        {
            Callees.push_back(Ir.Sites[Site].Function);
            Site = Ir.Sites[Site].Caller;
            Calls.push_back(Site);
        }

        /* Outermost call first so every frame finds its parent */
        for (size_t Depth = Calls.size(); Depth-- > 0;)
        {
            auto Found = BySite.find(Calls[Depth]);
            UINT Frame;

            if (Found == BySite.end())
            {
                HC_PDB_FRAME New;

                New.Site = Calls[Depth];
                New.Callee = Callees[Depth];
                New.Parent = Depth + 1 < Calls.size() ? BySite[Calls[Depth + 1]] : 0;
                Frame = (UINT)Frames.size();
                BySite[Calls[Depth]] = Frame;
                Frames.push_back(New);
                Frames[New.Parent].Children.push_back(Frame);
            }
            else
            {
                Frame = Found->second;
            }

            Frames[Frame].First = std::min(Frames[Frame].First, Index);
            Frames[Frame].Last = std::max(Frames[Frame].Last, Index);
            Chains[Index].push_back(Frame);
        }
    }

    /* Calls nest in the order lowering met them */
    for (HC_PDB_FRAME& Frame : Frames)
    {
        std::sort(Frame.Children.begin(), Frame.Children.end(),
                  [&](UINT Left, UINT Right) { return Frames[Left].Site < Frames[Right].Site; });
    }
}

BOOL
HcPdbBuilder::InFrame(
    _In_ UINT Frame,
    _In_ UINT Instruction) const
{
    if (Frame == 0)
        return TRUE;
    return std::find(Chains[Instruction].begin(), Chains[Instruction].end(), Frame) != Chains[Instruction].end();
}

/* Code offsets a frame covers, from its first instruction to the end of its last */
UINT
HcPdbBuilder::FrameStart(
    _In_ UINT Frame) const
{
    if (Frame == 0 || Frames[Frame].First >= Instructions.size())
        return CodeStart;
    return Instructions[Frames[Frame].First].Offset;
}

/* An inlined call's variables last through the instruction that takes its result */
UINT
HcPdbBuilder::FrameEnd(
    _In_ UINT Frame) const
{
    UINT Last;

    if (Frame == 0 || Frames[Frame].Last >= Instructions.size())
        return CodeSize;
    Last = std::min<UINT>(Frames[Frame].Last + 1, (UINT)Instructions.size() - 1);
    return Instructions[Last].Offset + Instructions[Last].Size;
}

/* The site an instruction has as seen from a frame: its own, or the call that leads to it */
UINT
HcPdbBuilder::SiteIn(
    _In_ UINT Frame,
    _In_ UINT Instruction) const
{
    UINT Site = Instructions[Instruction].Site;

    while (Site != HC_NONE && Ir.Sites[Site].Caller != Frames[Frame].Site)
        Site = Ir.Sites[Site].Caller;
    return Site;
}

static VOID
HcAnnotation(
    _Inout_ HcCvBuffer& Out,
    _In_ UINT Value)
{
    if (Value < 0x80)
    {
        Out.Byte(Value);
    }
    else if (Value < 0x4000)
    {
        Out.Byte(0x80 | (Value >> 8));
        Out.Byte(Value & 0xFF);
    }
    else
    {
        Out.Byte(0xC0 | ((Value >> 24) & 0x1F));
        Out.Byte((Value >> 16) & 0xFF);
        Out.Byte((Value >> 8) & 0xFF);
        Out.Byte(Value & 0xFF);
    }
}

static VOID
HcAnnotation(
    _Inout_ HcCvBuffer& Out,
    _In_ UINT Op,
    _In_ UINT Value)
{
    HcAnnotation(Out, Op);
    HcAnnotation(Out, Value);
}

#define HC_BA_CODE_OFFSET 1
#define HC_BA_CHANGE_CODE_OFFSET 3
#define HC_BA_CHANGE_CODE_LENGTH 4
#define HC_BA_CHANGE_FILE 5
#define HC_BA_CHANGE_LINE_OFFSET 6
#define HC_BA_CHANGE_LINE_END_DELTA 7
#define HC_BA_CHANGE_RANGE_KIND 8
#define HC_BA_CHANGE_COLUMN_START 9
#define HC_BA_CODE_OFFSET_AND_LINE 11
#define HC_BA_CODE_LENGTH_AND_OFFSET 12
#define HC_BA_CHANGE_COLUMN_END 13

/* One run of code at one position, written as the change from the previous run */
VOID
HcPdbBuilder::EncodeRange(
    _Inout_ HcCvBuffer& Annotations,
    _In_ UINT Start,
    _In_ UINT End,
    _In_ BOOL Contiguous,
    _In_ const HC_LOCATION& Where,
    _Inout_ HC_PDB_ANNOTATION_STATE& State)
{
    UINT File = FileOf(Where.File);
    INT Line = (INT)Where.Line;
    INT EndLine = (INT)Where.EndLine;
    UINT Relative = Start - CodeStart;
    UINT Length = End - Start;
    UINT Previous = State.Offset;
    UINT LineDelta;
    UINT CodeDelta;
    BOOL Moved;

    if (File != State.File)
        HcAnnotation(Annotations, HC_BA_CHANGE_FILE, File * 24);
    if (EndLine - Line != State.EndLine - State.Line)
        HcAnnotation(Annotations, HC_BA_CHANGE_LINE_END_DELTA, (UINT)(EndLine - Line));
    if ((INT)Where.Column != State.Column)
        HcAnnotation(Annotations, HC_BA_CHANGE_COLUMN_START, Where.Column + 1);
    if ((INT)Where.EndColumn != State.EndColumn)
        HcAnnotation(Annotations, HC_BA_CHANGE_COLUMN_END, Where.EndColumn + 1);

    LineDelta = Line >= State.Line ? (UINT)(Line - State.Line) * 2 : ((UINT)(State.Line - Line) * 2) | 1;
    CodeDelta = Relative - Previous;
    Moved = Relative != Previous || Previous == 0;

    /* A fresh pass starts from an absolute offset */
    if (Relative < Previous)
    {
        HcAnnotation(Annotations, HC_BA_CODE_OFFSET, Start);
        CodeDelta = 0;
    }
    State.Offset = Relative;
    State.File = File;
    State.Line = Line;
    State.Column = (INT)Where.Column;
    State.EndLine = EndLine;
    State.EndColumn = (INT)Where.EndColumn;

    if (LineDelta != 0 && LineDelta < 8 && CodeDelta < 16)
    {
        HcAnnotation(Annotations, HC_BA_CODE_OFFSET_AND_LINE, CodeDelta | (LineDelta << 4));
    }
    else if (!Moved)
    {
        if (LineDelta != 0)
            HcAnnotation(Annotations, HC_BA_CHANGE_LINE_OFFSET, LineDelta);
    }
    else if (Contiguous)
    {
        if (LineDelta != 0)
            HcAnnotation(Annotations, HC_BA_CHANGE_LINE_OFFSET, LineDelta);
        HcAnnotation(Annotations, HC_BA_CHANGE_CODE_OFFSET, CodeDelta);
    }
    else
    {
        /* A run with a gap after it carries its length and offset together */
        if (LineDelta != 0)
            HcAnnotation(Annotations, HC_BA_CHANGE_LINE_OFFSET, LineDelta);
        HcAnnotation(Annotations, HC_BA_CODE_LENGTH_AND_OFFSET);
        HcAnnotation(Annotations, Length);
        HcAnnotation(Annotations, CodeDelta);
        return;
    }

    if (!Contiguous)
    {
        HcAnnotation(Annotations, HC_BA_CHANGE_CODE_LENGTH, Length);
        State.Offset += Length;
    }
}

/* Statement rows first, then expression rows, for the instructions the frame owns */
VOID
HcPdbBuilder::Annotate(
    _In_ UINT Frame,
    _Inout_ HcCvBuffer& Annotations)
{
    const HC_FUNCTION* Function = Frames[Frame].Callee;
    HC_LOCATION Begin = Function->Body != nullptr ? Function->Body->Location : Function->Location;
    HC_PDB_ANNOTATION_STATE State;

    State.File = FileOf(Begin.File);
    State.Line = (INT)Begin.Line;
    State.Column = -1;
    State.EndLine = (INT)Begin.Line + 1;
    State.EndColumn = -1;
    State.Offset = 0;

    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        if (Pass == 1)
        {
            HcAnnotation(Annotations, HC_BA_CHANGE_RANGE_KIND, 0);
            State.Offset = MAXUINT;
        }

        for (UINT Index = Frames[Frame].First; Index <= Frames[Frame].Last && Index < Instructions.size();)
        {
            UINT Site = SiteIn(Frame, Index);
            HC_LOCATION Where;
            UINT End;
            UINT Next;
            BOOL Contiguous = FALSE;

            if (!InFrame(Frame, Index) || Site == HC_NONE)
            {
                Index++;
                continue;
            }

            Where = Pass == 0 ? Ir.Sites[Site].Statement : Ir.Sites[Site].Expression;
            End = Instructions[Index].Offset + Instructions[Index].Size;
            for (Next = Index + 1; Next <= Frames[Frame].Last && Next < Instructions.size(); Next++)
            {
                UINT Other;
                HC_LOCATION There;

                if (!InFrame(Frame, Next))
                    break;
                Other = SiteIn(Frame, Next);
                There = Pass == 0 ? Ir.Sites[Other].Statement : Ir.Sites[Other].Expression;
                if (FileOf(There.File) != FileOf(Where.File) || There.Line != Where.Line || There.Column != Where.Column ||
                    There.EndLine != Where.EndLine || There.EndColumn != Where.EndColumn)
                {
                    Contiguous = TRUE;
                    break;
                }
                End = Instructions[Next].Offset + Instructions[Next].Size;
            }

            if (FileOf(Where.File) != HC_NONE)
            {
                UINT File = FileOf(Where.File);

                if (std::find(Frames[Frame].Files.begin(), Frames[Frame].Files.end(), File) == Frames[Frame].Files.end())
                    Frames[Frame].Files.push_back(File);
                EncodeRange(Annotations, Instructions[Index].Offset, End, Contiguous, Where, State);
            }
            Index = Next;
        }
    }
}

UINT
HcPdbBuilder::AddId(
    _Inout_ HcCvBuffer& Record)
{
    std::map<std::vector<BYTE>, UINT>::iterator Found;
    UINT Index;

    Record.PutUshort(0, Record.Size() - 2);
    Found = IdIndex.find(Record.Data);
    if (Found != IdIndex.end())
        return Found->second;

    Index = 0x1000 + (UINT)Result->Ids.size();
    IdIndex[Record.Data] = Index;
    Result->Ids.push_back(Record.Data);
    return Index;
}

/* An inline site with its annotations, then the calls it holds, closed by an end record */
VOID
HcPdbBuilder::EmitFrame(
    _Inout_ HcCvBuffer& Symbols,
    _In_ UINT Frame,
    _In_ UINT Parent)
{
    const HC_FUNCTION* Function = Frames[Frame].Callee;
    HC_LOCATION Begin = Function->Body != nullptr ? Function->Body->Location : Function->Location;
    HcCvBuffer Annotations;
    HcCvBuffer Id;
    UINT Inlinee;
    UINT Start;
    UINT File;

    Annotate(Frame, Annotations);
    if (Annotations.Size() == 0)
        return;

    Id.Ushort(0);
    Id.Ushort(HC_CV_LF_FUNC_ID);
    Id.Uint(0);
    Id.Uint(FunctionType(Function));
    Id.String(Function->Name);
    Inlinee = AddId(Id);

    Start = Symbols.Size();
    Symbols.Ushort(0);
    Symbols.Ushort(HC_CV_S_INLINESITE);
    Symbols.Uint(4 + Parent);
    Symbols.Uint(0);
    Symbols.Uint(Inlinee);
    Symbols.Bytes(Annotations.Data.data(), Annotations.Size());
    Symbols.PadTo4(FALSE);
    Symbols.PutUshort(Start, Symbols.Size() - Start - 2);

    /* Where the inlined function begins, and in a multi file database the other files it touches */
    File = FileOf(Begin.File);
    Inlinees.Uint(Inlinee);
    Inlinees.Uint(File * 24);
    Inlinees.Uint(Begin.Line);
    if (Result->Files.size() > 1)
    {
        UINT Extra = 0;
        size_t CountAt = Inlinees.Size();

        Inlinees.Uint(0);
        for (UINT Other : Frames[Frame].Files)
        {
            if (Other == File)
                continue;
            Inlinees.Uint(Other * 24);
            Extra++;
        }
        Inlinees.PutUint(CountAt, Extra);
    }

    EmitLocals(Symbols, Frame);
    for (UINT Child : Frames[Frame].Children)
        EmitFrame(Symbols, Child, Start);

    Symbols.PutUint(Start + 8, 4 + Symbols.Size());
    Symbols.Ushort(2);
    Symbols.Ushort(HC_CV_S_INLINESITE_END);
}

/* Byte offsets of the components of a value, one list per signature element it fills */
static VOID
HcPdbLeaves(
    _In_ const HC_TYPE* Type,
    _In_ UINT Base,
    _Inout_ std::vector<std::vector<UINT>>& Leaves)
{
    switch (Type->Shape)
    {
        case HcShapeScalar:
            Leaves.push_back({ Base });
            break;

        case HcShapeVector:
        {
            std::vector<UINT> Leaf;

            for (UINT Column = 0; Column < Type->Columns; Column++)
                Leaf.push_back(Base + Column * 4);
            Leaves.push_back(Leaf);
            break;
        }

        case HcShapeMatrix:
        {
            BOOL RowMajor = HcIsRowMajor(Type);
            UINT Vectors = RowMajor ? Type->Rows : Type->Columns;
            UINT Length = RowMajor ? Type->Columns : Type->Rows;

            for (UINT Vector = 0; Vector < Vectors; Vector++)
            {
                std::vector<UINT> Leaf;

                for (UINT Item = 0; Item < Length; Item++)
                    Leaf.push_back(Base + (Vector * Length + Item) * 4);
                Leaves.push_back(Leaf);
            }
            break;
        }

        case HcShapeArray:
        {
            UINT Stride = HcPdbTightSize(Type->Element);

            for (UINT Index = 0; Index < Type->Count; Index++)
                HcPdbLeaves(Type->Element, Base + Index * Stride, Leaves);
            break;
        }

        case HcShapeStruct:
        {
            UINT Offset = 0;

            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                HcPdbLeaves(Field.Type, Base + Offset, Leaves);
                Offset += HcPdbTightSize(Field.Type);
            }
            break;
        }

        default:
            break;
    }
}

/* Compute shader thread ids live in registers the debug information numbers below zero */
static BOOL
HcPdbSpecialRegister(
    _In_ const std::string& Semantic,
    _Out_ UINT* RegisterType,
    _Out_ UINT* Index)
{
    std::string Name = Semantic;

    for (CHAR& Letter : Name)
        Letter = (CHAR)toupper((UCHAR)Letter);

    *RegisterType = 0;
    *Index = 0;
    if (Name == "SV_DISPATCHTHREADID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID, *Index = (UINT)-80;
    else if (Name == "SV_GROUPID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID, *Index = (UINT)-112;
    else if (Name == "SV_GROUPTHREADID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP, *Index = (UINT)-96;
    else if (Name == "SV_GROUPINDEX")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED, *Index = (UINT)-128;
    return *RegisterType != 0;
}

/* A local or parameter record followed by one range record per component location */
VOID
HcPdbBuilder::EmitVariable(
    _Inout_ HcCvBuffer& Symbols,
    _In_ const std::string& Name,
    _In_ UINT Type,
    _In_ UINT Flags,
    _In_ BOOL Aggregate,
    _In_ const std::vector<HC_PDB_PIECE_RANGE>& Pieces)
{
    UINT Start = Symbols.Size();

    if (Pieces.empty())
        return;

    Symbols.Ushort(0);
    Symbols.Ushort(HC_CV_S_LOCAL);
    Symbols.Uint(Type);
    Symbols.Ushort(Aggregate ? Flags | 0x8 : Flags);
    Symbols.String(Name);
    Symbols.Data.resize(Symbols.Data.size() + 30, 0);
    Symbols.PadTo4(FALSE);
    Symbols.PutUshort(Start, Symbols.Size() - Start - 2);

    for (const HC_PDB_PIECE_RANGE& Piece : Pieces)
    {
        UINT Indices = Piece.Indices != HC_NONE ? Piece.Indices : Piece.Vertex != HC_NONE ? 2 : 1;

        Start = Symbols.Size();
        Symbols.Ushort(0);
        Symbols.Ushort(HC_CV_S_DEFRANGE_HLSL);
        Symbols.Ushort(Piece.RegisterType);
        /* Register index count; members of vectors and structures are marked spilled */
        Symbols.Ushort(Indices | (Aggregate && !Piece.Whole ? 0x4 : 0));
        Symbols.Ushort(Piece.Offset);
        Symbols.Ushort(Piece.Size);
        Symbols.Uint(Piece.Start);
        Symbols.Ushort(1);
        Symbols.Ushort(Piece.Length);
        if (Indices > 0)
            Symbols.Uint(Piece.Index);
        if (Indices > 1)
            Symbols.Uint(Piece.Vertex);
        Symbols.PutUshort(Start, Symbols.Size() - Start - 2);
    }
}

/* Entry point parameters and return value sit in signature registers for the whole program */
VOID
HcPdbBuilder::EmitSignatureVariables(
    _Inout_ HcCvBuffer& Symbols)
{
    UINT NextInput = 0;
    UINT NextOutput = 0;
    UINT Length = CodeSize - CodeStart;
    BOOL Usable = Target.Stage == 'v' || Target.Stage == 'p' || Target.Stage == 'c' || Target.Stage == 'g';

    auto Place = [&](const HC_TYPE* Type, BOOL Output, std::vector<HC_PDB_PIECE_RANGE>& Pieces, UINT Vertex,
                     UINT Base) {
        std::vector<std::vector<UINT>> Leaves;
        const std::vector<HC_IR_ELEMENT>& Elements = Output ? Ir.Outputs : Ir.Inputs;
        UINT& Next = Output ? NextOutput : NextInput;

        HcPdbLeaves(Type, Base, Leaves);
        for (UINT LeafIndex = 0; LeafIndex < Leaves.size(); LeafIndex++)
        {
            const std::vector<UINT>& Leaf = Leaves[LeafIndex];
            const HC_IR_ELEMENT* Element;

            if (Next >= Elements.size())
            {
                Usable = FALSE;
                return;
            }

            Element = &Elements[Next++];
            for (UINT Index = 0; Index < Leaf.size(); Index++)
            {
                HC_PDB_PIECE_RANGE Piece;

                Piece.RegisterType = Output ? D3D10_SB_OPERAND_TYPE_OUTPUT : D3D10_SB_OPERAND_TYPE_INPUT;
                Piece.Register = Element->Register;
                Piece.Component = Element->FirstComponent + Index;
                Piece.Index = Piece.Register * 16 + Piece.Component * 4;
                Piece.Vertex = Vertex;
                if (Element->Special)
                {
                    if (!HcPdbSpecialRegister(Element->Name, &Piece.RegisterType, &Piece.Index))
                        break;
                    Piece.Register = Piece.RegisterType;
                    Piece.Index += Index * 4;
                }
                else if (Element->Register == HC_NONE)
                {
                    break;
                }
                Piece.Offset = Leaf[Index];
                Piece.Start = CodeStart;
                Piece.Length = Length;
                Pieces.push_back(Piece);
            }
        }
    };

    if (!Usable)
        return;

    /* The return value fills the first outputs, out parameters follow */
    {
        std::vector<HC_PDB_PIECE_RANGE> Ignored;

        if (Entry->ReturnType->Shape != HcShapeVoid)
            Place(Entry->ReturnType, TRUE, Ignored, HC_NONE, 0);
    }

    /* Geometry shader output streams come first */
    for (const HC_VARIABLE* Parameter : Entry->Parameters)
    {
        std::vector<HC_PDB_PIECE_RANGE> Pieces(1);
        HC_OBJECT Object = Parameter->Type->Object;

        if (Parameter->Type->Shape != HcShapeObject || Object < HcObjectPointStream || Object > HcObjectTriangleStream)
            continue;
        Pieces[0].RegisterType = D3D11_SB_OPERAND_TYPE_STREAM;
        Pieces[0].Register = 0;
        Pieces[0].Component = 0;
        Pieces[0].Index = Parameter->Semantic.Index;
        Pieces[0].Offset = 0;
        Pieces[0].Start = CodeStart;
        Pieces[0].Length = Length;
        EmitVariable(Symbols, Parameter->Name, TypeOf(Parameter->Type), 0x1, FALSE, Pieces);
    }

    for (const HC_VARIABLE* Parameter : Entry->Parameters)
    {
        std::vector<HC_PDB_PIECE_RANGE> Pieces;
        BOOL Output = (Parameter->Storage & HC_STORE_OUT) && !(Parameter->Storage & HC_STORE_IN);

        if (Parameter->Type->Shape == HcShapeObject || (Parameter->Storage & HC_STORE_UNIFORM))
            continue;
        if (Target.Stage == 'g' && Parameter->Type->Shape == HcShapeArray && (Parameter->Storage & HC_STORE_PRIMITIVE))
        {
            UINT First = NextInput;

            /* Every vertex reads the same elements */
            for (UINT Vertex = 0; Vertex < Parameter->Type->Count && Usable; Vertex++)
            {
                NextInput = First;
                Place(Parameter->Type->Element, FALSE, Pieces, Vertex, Vertex * HcPdbTightSize(Parameter->Type->Element));
            }
        }
        else
        {
            Place(Parameter->Type, Output, Pieces, HC_NONE, 0);
        }
        if (!Usable)
            return;
        EmitVariable(Symbols, Parameter->Name, TypeOf(Parameter->Type), 0x1, Parameter->Type->Shape != HcShapeScalar, Pieces);
    }

    if (Entry->ReturnType->Shape != HcShapeVoid)
    {
        std::vector<HC_PDB_PIECE_RANGE> Pieces;

        NextOutput = 0;
        Place(Entry->ReturnType, TRUE, Pieces, HC_NONE, 0);

        /* The return value lists its output registers last to first */
        std::stable_sort(Pieces.begin(), Pieces.end(), [](const HC_PDB_PIECE_RANGE& Left, const HC_PDB_PIECE_RANGE& Right) {
            return Left.Register > Right.Register;
        });
        EmitVariable(Symbols, "<" + Entry->Name + " return value>", Modified(TypeOf(Entry->ReturnType), HC_CV_MOD_CONST),
                     0x80, Entry->ReturnType->Shape != HcShapeScalar, Pieces);
    }
}

/* Variables declared anywhere in a statement tree */
static VOID
HcPdbCollectDeclared(
    _In_opt_ const HC_STMT* Stmt,
    _Inout_ std::set<const HC_VARIABLE*>& Known)
{
    if (Stmt == nullptr)
        return;

    for (const HC_VARIABLE* Variable : Stmt->Variables)
        Known.insert(Variable);
    for (const HC_STMT* Child : Stmt->List)
        HcPdbCollectDeclared(Child, Known);
    HcPdbCollectDeclared(Stmt->Init, Known);
    HcPdbCollectDeclared(Stmt->Body, Known);
    HcPdbCollectDeclared(Stmt->Else, Known);
}

/* Turns the values variables took during lowering into register ranges per frame */
VOID
HcPdbBuilder::BuildLocals(VOID)
{
    std::set<const HC_VARIABLE*> Known;
    std::vector<UINT> Defined;
    std::vector<UINT> LastRead;
    std::set<std::pair<UINT, UINT>> Claimed;
    UINT CodeEnd = CodeSize;

    for (const HC_FUNCTION* Function : Program.Functions)
    {
        for (const HC_VARIABLE* Parameter : Function->Parameters)
            Known.insert(Parameter);
        HcPdbCollectDeclared(Function->Body, Known);
    }

    /* Where each value is ready and where its last reader ends */
    Defined.assign(Ir.Values.size(), HC_NONE);
    LastRead.assign(Ir.Values.size(), 0);
    for (UINT Index = 0; Index < Out.Sites.size(); Index++)
    {
        const HC_CODE_MARK& Mark = Out.Sites[Index];
        UINT End = Index + 1 < Out.Sites.size() ? Out.Sites[Index + 1].Token * (UINT)sizeof(UINT) : CodeEnd;

        for (UINT Value : Mark.Writes)
        {
            if (Value < Defined.size() && Defined[Value] == HC_NONE)
                Defined[Value] = End;
        }
        for (UINT Value : Mark.Reads)
        {
            Value = Ir.Resolve(Value);
            if (Value < LastRead.size())
                LastRead[Value] = std::max(LastRead[Value], End);
        }
    }

    for (const HC_IR_BINDING& Binding : Ir.Bindings)
    {
        const HC_TYPE* Type;
        HC_PDB_LOCAL* Local = nullptr;
        UINT Frame = 0;

        if (Binding.Variable != nullptr && !Known.count(Binding.Variable))
            continue;
        if (Binding.Frame != HC_NONE)
        {
            auto Found = FrameOfSite.find(Binding.Frame);

            if (Found == FrameOfSite.end())
                continue;
            Frame = Found->second;
        }
        else if (Binding.Variable != nullptr && std::find(Entry->Parameters.begin(), Entry->Parameters.end(),
                                                         Binding.Variable) != Entry->Parameters.end())
        {
            /* Entry point parameters already have their signature registers */
            continue;
        }

        Type = Binding.Variable != nullptr ? Binding.Variable->Type : Binding.ReturnOf->ReturnType;
        for (HC_PDB_LOCAL& Existing : Frames[Frame].Locals)
        {
            if (Existing.Variable == Binding.Variable && Existing.ReturnOf == Binding.ReturnOf)
                Local = &Existing;
        }
        if (Local == nullptr)
        {
            Frames[Frame].Locals.emplace_back();
            Local = &Frames[Frame].Locals.back();
            Local->Variable = Binding.Variable;
            Local->ReturnOf = Binding.ReturnOf;
        }

        for (UINT Component = 0; Component < Binding.Values.size(); Component++)
        {
            UINT Value = Ir.Resolve(Binding.Values[Component]);
            HC_PDB_PIECE_RANGE Piece;
            BOOL Seen = FALSE;

            if (Value >= Out.TempOf.size() || Out.TempOf[Value].first == HC_NONE || Defined[Value] == HC_NONE ||
                LastRead[Value] <= Defined[Value])
                continue;

            Piece.RegisterType = D3D10_SB_OPERAND_TYPE_TEMP;
            Piece.Register = Out.TempOf[Value].first;
            Piece.Component = Out.TempOf[Value].second;
            Piece.Index = Piece.Register * 16 + Piece.Component * 4;
            Piece.Offset = HcPdbTightOffset(Type, Component);
            Piece.Start = Defined[Value];
            Piece.Length = LastRead[Value] - Defined[Value];
            for (const HC_PDB_PIECE_RANGE& Other : Local->Pieces)
                Seen = Seen || (Other.Offset == Piece.Offset && Other.Start == Piece.Start);

            /* A register component written once names only the first variable that took it */
            if (!Seen && Claimed.insert({ Piece.Start, Piece.Register * 4 + Piece.Component }).second)
                Local->Pieces.push_back(Piece);
        }
    }

    /* A local held in indexable temps is there, whole, for as long as its frame runs */
    for (UINT FrameIndex = 0; FrameIndex < Frames.size(); FrameIndex++)
    {
        const HC_FUNCTION* Function = Frames[FrameIndex].Callee != nullptr ? Frames[FrameIndex].Callee : Entry;
        std::set<const HC_VARIABLE*> Declared;

        HcPdbCollectDeclared(Function->Body, Declared);
        for (UINT Array = 0; Array < Ir.IndexableVariables.size(); Array++)
        {
            const HC_VARIABLE* Variable = Ir.IndexableVariables[Array];
            HC_PDB_LOCAL* Local = nullptr;
            HC_PDB_PIECE_RANGE Piece;

            if (!Declared.count(Variable))
                continue;
            for (HC_PDB_LOCAL& Existing : Frames[FrameIndex].Locals)
            {
                if (Existing.Variable == Variable)
                    Local = &Existing;
            }
            if (Local == nullptr)
            {
                Frames[FrameIndex].Locals.emplace_back();
                Local = &Frames[FrameIndex].Locals.back();
                Local->Variable = Variable;
            }

            Packed = TRUE;
            Piece.Size = LayoutSize(Variable->Type);
            Packed = FALSE;
            Piece.RegisterType = D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP;
            Piece.Register = Array;
            Piece.Component = 0;
            Piece.Index = Array;
            Piece.Indices = 1;
            Piece.Offset = 0;
            Piece.Whole = TRUE;
            Piece.Start = FrameStart(FrameIndex);
            Piece.Length = FrameEnd(FrameIndex) - Piece.Start;
            Local->Pieces.push_back(Piece);
        }
    }

    /* The return value first, then parameters, then locals as they were declared */
    for (HC_PDB_FRAME& Frame : Frames)
    {
        const HC_FUNCTION* Function = Frame.Callee != nullptr ? Frame.Callee : Entry;

        auto Rank = [&](const HC_PDB_LOCAL& Local) -> std::pair<UINT, UINT64> {
            const HC_VARIABLE* Variable = Local.Variable;

            if (Variable == nullptr)
                return { 0, 0 };
            if (Variable->Kind == HcVarParameter)
            {
                auto Found = std::find(Function->Parameters.begin(), Function->Parameters.end(), Variable);

                return { 1, (UINT64)(Found - Function->Parameters.begin()) };
            }
            return { 2, ((UINT64)Variable->Location.Line << 32) | Variable->Location.Column };
        };

        std::stable_sort(Frame.Locals.begin(), Frame.Locals.end(),
                         [&](const HC_PDB_LOCAL& Left, const HC_PDB_LOCAL& Right) { return Rank(Left) < Rank(Right); });
    }

    /* A component that takes a new value stops being where the old one was */
    for (HC_PDB_FRAME& Frame : Frames)
    {
        for (HC_PDB_LOCAL& Local : Frame.Locals)
        {
            std::stable_sort(Local.Pieces.begin(), Local.Pieces.end(),
                             [](const HC_PDB_PIECE_RANGE& Left, const HC_PDB_PIECE_RANGE& Right) {
                                 return Left.Offset != Right.Offset ? Left.Offset < Right.Offset : Left.Start < Right.Start;
                             });
            for (UINT Index = 0; Index + 1 < Local.Pieces.size(); Index++)
            {
                HC_PDB_PIECE_RANGE& Piece = Local.Pieces[Index];
                const HC_PDB_PIECE_RANGE& Next = Local.Pieces[Index + 1];

                if (Next.Offset == Piece.Offset && Piece.Start + Piece.Length > Next.Start)
                    Piece.Length = Next.Start - Piece.Start;
            }
        }
    }
}

VOID
HcPdbBuilder::EmitLocals(
    _Inout_ HcCvBuffer& Symbols,
    _In_ UINT Frame)
{
    for (const HC_PDB_LOCAL& Local : Frames[Frame].Locals)
    {
        if (Local.Variable != nullptr)
        {
            BOOL Parameter = Local.Variable->Kind == HcVarParameter;
            UINT Type;

            /* Indexable temps hold their arrays one element per register */
            Packed = !Local.Pieces.empty() && Local.Pieces[0].Whole;
            Type = TypeOf(Local.Variable->Type);
            Packed = FALSE;
            EmitVariable(Symbols, Local.Variable->Name, Type, Parameter ? 0x1 : 0,
                         Local.Variable->Type->Shape != HcShapeScalar, Local.Pieces);
        }
        else
        {
            EmitVariable(Symbols, "<" + Local.ReturnOf->Name + " return value>",
                         Modified(TypeOf(Local.ReturnOf->ReturnType), HC_CV_MOD_CONST), 0x80,
                         Local.ReturnOf->ReturnType->Shape != HcShapeScalar, Local.Pieces);
        }
    }
}

VOID
HcPdbBuilder::BuildSymbols(VOID)
{
    HcCvBuffer Symbols;
    UINT Start;
    UINT Procedure;
    UINT ProcedureType = FunctionType(Entry);

    /* Compiler identity */
    Start = Symbols.Size();
    Symbols.Ushort(0);
    Symbols.Ushort(HC_CV_S_COMPILE3);
    Symbols.Uint(0x110);
    Symbols.Ushort(0x100);
    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        Symbols.Ushort(10);
        Symbols.Ushort(1);
        Symbols.Ushort(9974);
        Symbols.Ushort(26100);
    }
    Symbols.String(HC_CV_COMPILER_NAME);
    Symbols.PadTo4(FALSE);
    Symbols.PutUshort(Start, Symbols.Size() - Start - 2);

    /* Build environment: flags, profile and entry point */
    Start = Symbols.Size();
    Symbols.Ushort(0);
    Symbols.Ushort(HC_CV_S_ENVBLOCK);
    Symbols.Byte(1);
    Symbols.String("hlslFlags");
    Symbols.String(HcFormat("0x%x", Target.Flags1));
    Symbols.String("hlslTarget");
    Symbols.String(ProfileName());
    Symbols.String("hlslEntry");
    Symbols.String(Entry->Name);

    /* Macros from the API, by name, spelled like command line options with the blanks squeezed out */
    {
        std::string Defines;

        for (const auto& Macro : Pp.GetMacros())
        {
            std::string Value;

            if (!Macro.second.FromApi)
                continue;
            for (const HC_PP_TOKEN& Token : Macro.second.Body)
            {
                if (Token.Text != nullptr)
                    Value.append(Token.Text, Token.Length);
            }
            Defines += " /D" + Macro.first;
            if (!Value.empty())
                Defines += "=" + Value;
        }

        if (!Defines.empty())
        {
            Symbols.String("hlslDefines");
            Symbols.String(Defines);
        }
    }
    Symbols.Byte(0);
    Symbols.PadTo4(FALSE);
    Symbols.PutUshort(Start, Symbols.Size() - Start - 2);

    Procedure = Symbols.Size();
    Symbols.Ushort(0);
    Symbols.Ushort(HC_CV_S_GPROC32);
    Symbols.Uint(0);
    Symbols.Uint(0);
    Symbols.Uint(0);
    Symbols.Uint(CodeSize - CodeStart);
    Symbols.Uint(0);
    Symbols.Uint(CodeSize - CodeStart);
    Symbols.Uint(ProcedureType);
    Symbols.Uint(CodeStart);
    Symbols.Ushort(1);
    Symbols.Byte(0xA0);
    Symbols.String(Entry->Name);
    Symbols.PadTo4(FALSE);
    Symbols.PutUshort(Procedure, Symbols.Size() - Procedure - 2);

    EmitSignatureVariables(Symbols);
    EmitLocals(Symbols, 0);
    for (UINT Child : Frames[0].Children)
        EmitFrame(Symbols, Child, Procedure);

    /* The end record closes the procedure; offsets count from the stream signature */
    Symbols.PutUint(Procedure + 8, 4 + Symbols.Size());
    Symbols.Ushort(2);
    Symbols.Ushort(HC_CV_S_END);

    Result->Symbols = std::move(Symbols.Data);
}

/* Uniforms and resources the shader reads, in declaration order */
VOID
HcPdbBuilder::BuildGlobals(VOID)
{
    HcCvBuffer Globals;
    std::vector<HC_VARIABLE*> Order = Program.Globals;

    std::stable_sort(Order.begin(), Order.end(),
                     [](const HC_VARIABLE* Left, const HC_VARIABLE* Right) { return Left->Order < Right->Order; });

    for (HC_VARIABLE* Variable : Order)
    {
        UINT Kind = HC_NONE;
        UINT DataSlot = 0xFFFF;
        UINT DataOffset = 0xFFFF;
        UINT Texture = 0xFFFF;
        UINT Sampler = 0xFFFF;
        UINT Uav = 0xFFFF;
        UINT Type;
        UINT Start;

        if (Variable->Buffer != nullptr)
        {
            for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
            {
                if (Program.Buffers[Index] == Variable->Buffer && Index < Out.BufferSlot.size() &&
                    Out.BufferSlot[Index] != HC_NONE && Out.UsedVariables.count(Variable))
                {
                    Kind = D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER;
                    DataSlot = Out.BufferSlot[Index];
                    DataOffset = Variable->Offset;
                }
            }
        }
        else
        {
            for (const HC_IR_RESOURCE& Resource : Ir.Resources)
            {
                if (Resource.Variable != Variable || !Resource.Used || Resource.Shared)
                    continue;
                if (Resource.Type == D3D_SIT_SAMPLER)
                {
                    Kind = D3D10_SB_OPERAND_TYPE_SAMPLER;
                    Sampler = Resource.Slot;
                }
                else if (HcIsUavType(Resource.Type))
                {
                    Kind = D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW;
                    Uav = Resource.Slot;
                }
                else
                {
                    Kind = D3D10_SB_OPERAND_TYPE_RESOURCE;
                    Texture = Resource.Slot;
                }
                break;
            }
        }

        if (Kind == HC_NONE)
            continue;

        /* Writable views are not const */
        Packed = Kind == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER;
        if (Kind == D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW)
            Type = Modified(TypeOf(Variable->Type), HC_CV_MOD_UNIFORM);
        else
            Type = Modified(ConstOf(Variable->Type), HC_CV_MOD_UNIFORM);
        Packed = FALSE;

        Start = Globals.Size();
        Globals.Ushort(0);
        Globals.Ushort(HC_CV_S_GDATA_HLSL);
        Globals.Uint(Type);
        Globals.Ushort(Kind);
        Globals.Ushort(DataSlot);
        Globals.Ushort(DataOffset);
        Globals.Ushort(Texture);
        Globals.Ushort(Sampler);
        Globals.Ushort(Uav);
        Globals.String(Variable->Name);
        Globals.PadTo4(FALSE);
        Globals.PutUshort(Start, Globals.Size() - Start - 2);
    }

    Result->Globals = std::move(Globals.Data);
}

HRESULT
HcPdbBuilder::Build(
    _Out_ HC_PDB_CONTENT& Content)
{
    Result = &Content;

    for (const auto& Source : Pp.GetSources())
    {
        if (!Source->HasData)
            continue;
        FileKeys.push_back(&Source->Path);
        Content.Files.push_back({ Source->Path, Source->Data });
    }

    Content.ModuleName = Entry->Name;
    CollectInstructions();
    BuildFrames();
    BuildLocals();
    Content.CodeSize = CodeSize;
    Inlinees.Uint(Content.Files.size() > 1 ? 1 : 0);

    BuildSymbols();
    BuildGlobals();
    BuildLines();

    Content.Inlinees = std::move(Inlinees.Data);

    return S_OK;
}

/* Hex digits of a digest, low nibble first, the way the debug name spells them */
static std::string
HcDebugNameOf(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size)
{
    static const char Digits[] = "0123456789abcdef";
    BYTE Digest[16];
    std::string Name;

    HcHashDebugData(Data, Size, Digest);
    for (BYTE Byte : Digest)
    {
        Name += Digits[Byte & 0xF];
        Name += Digits[Byte >> 4];
    }

    return Name + ".pdb";
}

HRESULT
HcAddDebugChunks(
    _In_ const HcPreprocessor& Pp,
    _In_ HcProgram& Program,
    _In_ const HcIr& Ir,
    _In_ const HC_SHADER_CODE& Code,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ ID3DBlob** Blob)
{
    HcPdbBuilder Builder(Pp, Program, Ir, Code, Entry, Target);
    HC_PDB_CONTENT Content;
    std::vector<BYTE> Pdb;
    HcContainer Source;
    HcContainerWriter Writer;
    ID3DBlob* Rebuilt = nullptr;
    BOOL Placed = FALSE;
    HRESULT hr;

    hr = Builder.Build(Content);
    if (SUCCEEDED(hr))
        hr = HcWriteShaderPdb(Content, Pdb);
    if (SUCCEEDED(hr))
        hr = Source.Open((*Blob)->GetBufferPointer(), (*Blob)->GetBufferSize(), TRUE);
    /* Feature level 9 containers carry the database right behind their code, the rest at the end */
    for (UINT Index = 0; SUCCEEDED(hr) && Index < Source.GetChunkCount(); Index++)
    {
        hr = Writer.Add(Source.GetTag(Index), Source.GetData(Index), Source.GetSize(Index));
        if (SUCCEEDED(hr) && Source.GetTag(Index) == HC_TAG_SHDR && Source.Find(HC_TAG_AON9) != HC_NONE)
        {
            hr = Writer.Add(HC_TAG_SPDB, Pdb.data(), (UINT)Pdb.size());
            Placed = TRUE;
        }
    }
    if (SUCCEEDED(hr) && !Placed)
        hr = Writer.Add(HC_TAG_SPDB, Pdb.data(), (UINT)Pdb.size());

    /* The debug name hashes the database or the code, and only debug builds get one */
    if (SUCCEEDED(hr) && (Target.Flags1 & (D3DCOMPILE_DEBUG_NAME_FOR_SOURCE | D3DCOMPILE_DEBUG_NAME_FOR_BINARY)))
    {
        const BYTE* Hashed = Pdb.data();
        UINT HashedSize = (UINT)Pdb.size();
        std::string Name;
        HcCvBuffer Chunk;

        if (Target.Flags1 & D3DCOMPILE_DEBUG_NAME_FOR_BINARY)
        {
            Hashed = reinterpret_cast<const BYTE*>(Code.Tokens.data());
            HashedSize = (UINT)Code.Tokens.size() * sizeof(UINT);
        }

        Name = HcDebugNameOf(Hashed, HashedSize);
        Chunk.Ushort(0);
        Chunk.Ushort((UINT)Name.size());
        Chunk.String(Name);
        Chunk.Data.resize(44, 0);
        hr = Writer.Add(HC_TAG_ILDN, Chunk.Data.data(), Chunk.Size());
    }

    if (SUCCEEDED(hr))
        hr = Writer.ToBlob(Source.GetHashRoutine(), &Rebuilt);
    if (SUCCEEDED(hr))
    {
        (*Blob)->Release();
        *Blob = Rebuilt;
    }

    return hr;
}
