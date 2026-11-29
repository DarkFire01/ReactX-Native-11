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
#define HC_CV_MOD_LINE 0x0201
#define HC_CV_MOD_TRIANGLE 0x0202
#define HC_CV_MOD_LINEADJ 0x0203
#define HC_CV_MOD_TRIANGLEADJ 0x0204
#define HC_CV_MOD_LINEAR 0x0205
#define HC_CV_MOD_CENTROID 0x0206
#define HC_CV_MOD_CONSTINTERP 0x0207
#define HC_CV_MOD_NOPERSPECTIVE 0x0208
#define HC_CV_MOD_SAMPLE 0x0209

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

/* Byte offsets of the components one signature element holds */
struct HC_PDB_LEAF
{
    std::vector<UINT> Offsets;
    BOOL InArray = FALSE;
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
    UINT ParameterType(_In_ const HC_VARIABLE* Parameter);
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
    BOOL PlaceSignature(_In_ const HC_TYPE* Type, _In_ const std::vector<HC_IR_ELEMENT>& Elements, _Inout_ UINT& Next,
                        _In_ UINT RegisterType, _In_ BOOL Output, _In_ UINT Vertex, _In_ UINT Base, _In_ UINT Start,
                        _In_ UINT Length, _Inout_ std::vector<HC_PDB_PIECE_RANGE>& Pieces);
    VOID PatchReturnPieces(_In_ const HC_TYPE* Type, _Inout_ std::vector<HC_PDB_PIECE_RANGE>& Pieces);
    UINT PatchStart(VOID) const;
    VOID EmitSignatureVariables(_Inout_ HcCvBuffer& Symbols, _In_ const HC_FUNCTION* Function, _In_ BOOL PatchFunction);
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
    /* Hull shaders: the patch phases as first instruction and end, and where the control point phase ends */
    std::vector<std::pair<UINT, UINT>> PatchPhases;
    BOOL ControlPhase = FALSE;
    UINT ControlEnd = 0;
    /* Input elements the entry point's parameters took, which the patch function's own inputs follow */
    UINT EntryInputs = 0;
    BOOL EntryPlaced = FALSE;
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

/* Entry point parameters carry their primitive and interpolation modifiers, in the order the kinds are numbered */
UINT
HcPdbBuilder::ParameterType(
    _In_ const HC_VARIABLE* Parameter)
{
    static const UINT Kinds[][2] = {
        { HC_STORE_LINE, HC_CV_MOD_LINE },
        { HC_STORE_TRIANGLE, HC_CV_MOD_TRIANGLE },
        { HC_STORE_LINEADJ, HC_CV_MOD_LINEADJ },
        { HC_STORE_TRIANGLEADJ, HC_CV_MOD_TRIANGLEADJ },
        { HC_STORE_LINEAR, HC_CV_MOD_LINEAR },
        { HC_STORE_CENTROID, HC_CV_MOD_CENTROID },
        { HC_STORE_NOINTERPOLATION, HC_CV_MOD_CONSTINTERP },
        { HC_STORE_NOPERSPECTIVE, HC_CV_MOD_NOPERSPECTIVE },
        { HC_STORE_SAMPLE, HC_CV_MOD_SAMPLE },
    };
    HcCvBuffer Record;
    UINT Type = TypeOf(Parameter->Type);
    UINT Count = 0;

    Record.Ushort(0);
    Record.Ushort(HC_CV_LF_MODIFIER_EX);
    Record.Uint(Type);
    Record.Ushort(0);
    for (const UINT* Kind : Kinds)
    {
        if (!(Parameter->Storage & Kind[0]))
            continue;
        Record.Ushort(Kind[1]);
        Count++;
    }
    if (Count == 0)
        return Type;
    Record.PutUshort(8, Count);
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

            /* Patches are described as constant arrays of their control points */
            if ((Type->Object == HcObjectInputPatch || Type->Object == HcObjectOutputPatch) && Type->Inner != nullptr)
            {
                Element = TypeOf(Type->Inner);
                Record.Ushort(HC_CV_LF_STRIDED_ARRAY);
                Record.Uint(Element);
                Record.Uint(HC_CV_T_INDEX);
                Record.Uint(ArrayStride(Type->Inner));
                HcCvNumeric(Record, Type->Samples * ArrayStride(Type->Inner));
                Record.String("");
                return Modified(AddType(Record), HC_CV_MOD_CONST);
            }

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

            /* Multisampled textures carry their sample count as a property */
            if (Type->Object == HcObjectTexture2DMS || Type->Object == HcObjectTexture2DMSArray)
            {
                Record.Ushort(1);
                HcCvNumeric(Record, Type->Samples);
            }
            else
            {
                Record.Ushort(0);
            }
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

/* Declarations, and the markers that open hull shader phases, are not code the line tables cover */
static BOOL
HcPdbIsDeclaration(
    _In_ UINT Opcode)
{
    return (Opcode >= D3D10_SB_OPCODE_DCL_RESOURCE && Opcode <= D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS) ||
           (Opcode >= D3D11_SB_OPCODE_HS_DECLS && Opcode <= D3D11_SB_OPCODE_HS_JOIN_PHASE) ||
           (Opcode >= D3D11_SB_OPCODE_DCL_STREAM && Opcode <= D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED) ||
           Opcode == D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT;
}

/* Splits the code after the declarations into instructions and tags each with its site */
VOID
HcPdbBuilder::CollectInstructions(VOID)
{
    UINT Mark = 0;
    UINT Site = HC_NONE;
    UINT Token;
    BOOL PhaseOpen = FALSE;

    CodeSize = (UINT)Out.Tokens.size() * sizeof(UINT);
    if (Out.Sites.empty())
        return;

    for (Token = 2; Token < Out.Tokens.size();)
    {
        UINT Opcode = DECODE_D3D10_SB_OPCODE_TYPE(Out.Tokens[Token]);
        UINT Length = DECODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(Out.Tokens[Token]);

        if (Opcode == D3D10_SB_OPCODE_CUSTOMDATA && Token + 1 < Out.Tokens.size())
            Length = Out.Tokens[Token + 1];
        if (Length == 0)
            break;

        /* Hull shader phases: the patch function's ones run from their first instruction to the next phase */
        if (Opcode == D3D11_SB_OPCODE_HS_CONTROL_POINT_PHASE)
        {
            ControlPhase = TRUE;
        }
        else if (Opcode == D3D11_SB_OPCODE_HS_FORK_PHASE || Opcode == D3D11_SB_OPCODE_HS_JOIN_PHASE)
        {
            if (PatchPhases.empty())
                ControlEnd = Token * (UINT)sizeof(UINT);
            else
                PatchPhases.back().second = Token * (UINT)sizeof(UINT);
            PatchPhases.emplace_back(HC_NONE, CodeSize);
            PhaseOpen = TRUE;
        }
        else if (PhaseOpen && !HcPdbIsDeclaration(Opcode))
        {
            PatchPhases.back().first = Token * (UINT)sizeof(UINT);
            PhaseOpen = FALSE;
        }

        if (Token >= Out.Sites[0].Token && !HcPdbIsDeclaration(Opcode))
        {
            while (Mark < Out.Sites.size() && Out.Sites[Mark].Token <= Token)
            {
                if (Out.Sites[Mark].Site != HC_NONE || Site == HC_NONE)
                    Site = Out.Sites[Mark].Site;
                Mark++;
            }
            Instructions.push_back({ Token * (UINT)sizeof(UINT), Length * (UINT)sizeof(UINT), Site });
        }
        Token += Length;
    }

    CodeStart = Out.Sites[0].Token * (UINT)sizeof(UINT);
    if (PatchPhases.empty())
        ControlEnd = CodeSize;
}

/* Where the patch function's variables start to be valid: the first instruction of its first phase */
UINT
HcPdbBuilder::PatchStart(VOID) const
{
    if (PatchPhases.empty() || PatchPhases[0].first == HC_NONE)
        return CodeStart;
    return PatchPhases[0].first;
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

    if (Frames[Frame].Site == Ir.PatchCaller)
        EmitSignatureVariables(Symbols, Function, TRUE);
    EmitLocals(Symbols, Frame);
    for (UINT Child : Frames[Frame].Children)
        EmitFrame(Symbols, Child, Start);

    Symbols.PutUint(Start + 8, 4 + Symbols.Size());
    Symbols.Ushort(2);
    Symbols.Ushort(HC_CV_S_INLINESITE_END);
}

/* Byte offsets of the components of a value, one leaf per signature element it fills */
static VOID
HcPdbLeaves(
    _In_ const HC_TYPE* Type,
    _In_ UINT Base,
    _In_ BOOL InArray,
    _Inout_ std::vector<HC_PDB_LEAF>& Leaves)
{
    HC_PDB_LEAF Leaf;

    Leaf.InArray = InArray;
    switch (Type->Shape)
    {
        case HcShapeScalar:
            Leaf.Offsets.push_back(Base);
            Leaves.push_back(Leaf);
            break;

        case HcShapeVector:
            for (UINT Column = 0; Column < Type->Columns; Column++)
                Leaf.Offsets.push_back(Base + Column * 4);
            Leaves.push_back(Leaf);
            break;

        case HcShapeMatrix:
        {
            BOOL RowMajor = HcIsRowMajor(Type);
            UINT Vectors = RowMajor ? Type->Rows : Type->Columns;
            UINT Length = RowMajor ? Type->Columns : Type->Rows;

            for (UINT Vector = 0; Vector < Vectors; Vector++)
            {
                Leaf.Offsets.clear();
                for (UINT Item = 0; Item < Length; Item++)
                    Leaf.Offsets.push_back(Base + (Vector * Length + Item) * 4);
                Leaves.push_back(Leaf);
            }
            break;
        }

        case HcShapeArray:
        {
            UINT Stride = HcPdbTightSize(Type->Element);

            for (UINT Index = 0; Index < Type->Count; Index++)
                HcPdbLeaves(Type->Element, Base + Index * Stride, TRUE, Leaves);
            break;
        }

        case HcShapeStruct:
        {
            UINT Offset = 0;

            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                HcPdbLeaves(Field.Type, Base + Offset, InArray, Leaves);
                Offset += HcPdbTightSize(Field.Type);
            }
            break;
        }

        default:
            break;
    }
}

/* System values in registers outside the signature; the indexed ones count from negative register numbers */
static BOOL
HcPdbSpecialRegister(
    _In_ const std::string& Semantic,
    _In_ CHAR Stage,
    _In_ BOOL Output,
    _Out_ UINT* RegisterType,
    _Out_ UINT* Index,
    _Out_ UINT* Indices)
{
    std::string Name = Semantic;

    for (CHAR& Letter : Name)
        Letter = (CHAR)toupper((UCHAR)Letter);

    *RegisterType = 0;
    *Index = 0;
    *Indices = 1;
    if (Output)
    {
        *Indices = 0;
        if (Stage != 'p')
            return FALSE;
        if (Name == "SV_DEPTH")
            *RegisterType = D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH;
        else if (Name == "SV_COVERAGE")
            *RegisterType = D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK;
        else if (Name == "SV_DEPTHGREATEREQUAL")
            *RegisterType = D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL;
        else if (Name == "SV_DEPTHLESSEQUAL")
            *RegisterType = D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL;
        return *RegisterType != 0;
    }

    if (Name == "SV_DISPATCHTHREADID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID, *Index = (UINT)-80;
    else if (Name == "SV_GROUPID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID, *Index = (UINT)-112;
    else if (Name == "SV_GROUPTHREADID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP, *Index = (UINT)-96;
    else if (Name == "SV_GROUPINDEX")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED, *Index = (UINT)-128;
    else if (Name == "SV_OUTPUTCONTROLPOINTID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID, *Index = (UINT)-48;
    else if (Name == "SV_DOMAINLOCATION")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT, *Index = (UINT)-64;
    else if (Name == "SV_GSINSTANCEID")
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID, *Index = (UINT)-160;
    else if (Name == "SV_COVERAGE" && Stage == 'p')
        *RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK, *Index = (UINT)-144;
    else if (Name == "SV_PRIMITIVEID" && Stage != 'p')
    {
        /* Geometry shaders name vPrim without an index */
        *RegisterType = D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID, *Index = (UINT)-32;
        *Indices = Stage == 'g' ? 0 : 1;
    }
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
    Symbols.Data.resize(Symbols.Data.size() + 29, 0);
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

/* The domain shader inputs that do not come from the patch constants */
static BOOL
HcPdbLocationOrPrimitive(
    _In_ const std::string& Semantic)
{
    std::string Name = Semantic;

    for (CHAR& Letter : Name)
        Letter = (CHAR)toupper((UCHAR)Letter);
    return Name == "SV_DOMAINLOCATION" || Name == "SV_PRIMITIVEID";
}

/* Pieces of one value read from or written to signature registers, in the order the reference lists them:
   plain members first, then members of arrays, then special registers */
BOOL
HcPdbBuilder::PlaceSignature(
    _In_ const HC_TYPE* Type,
    _In_ const std::vector<HC_IR_ELEMENT>& Elements,
    _Inout_ UINT& Next,
    _In_ UINT RegisterType,
    _In_ BOOL Output,
    _In_ UINT Vertex,
    _In_ UINT Base,
    _In_ UINT Start,
    _In_ UINT Length,
    _Inout_ std::vector<HC_PDB_PIECE_RANGE>& Pieces)
{
    std::vector<HC_PDB_LEAF> Leaves;
    std::vector<HC_PDB_PIECE_RANGE> Groups[3];

    HcPdbLeaves(Type, Base, FALSE, Leaves);
    for (const HC_PDB_LEAF& Leaf : Leaves)
    {
        const HC_IR_ELEMENT* Element;
        UINT Special;
        UINT SpecialIndex;
        UINT Indices;
        BOOL IsSpecial;

        if (Next >= Elements.size())
            return FALSE;

        Element = &Elements[Next++];
        IsSpecial = HcPdbSpecialRegister(Element->Name, Target.Stage, Output, &Special, &SpecialIndex, &Indices);
        if (!IsSpecial && (Element->Special || Element->Register == HC_NONE))
            continue;

        for (UINT Index = 0; Index < Leaf.Offsets.size(); Index++)
        {
            HC_PDB_PIECE_RANGE Piece;

            Piece.RegisterType = RegisterType;
            Piece.Register = Element->Register;
            Piece.Component = Element->FirstComponent + Index;
            Piece.Index = Piece.Register * 16 + Piece.Component * 4;
            Piece.Vertex = Vertex;
            if (IsSpecial)
            {
                Piece.RegisterType = Special;
                Piece.Register = Special;
                Piece.Index = SpecialIndex + Index * 4;
                Piece.Indices = Indices;
            }
            Piece.Offset = Leaf.Offsets[Index];
            Piece.Start = Start;
            Piece.Length = Length;
            Groups[IsSpecial ? 2 : Leaf.InArray ? 1 : 0].push_back(Piece);
        }
    }

    for (const std::vector<HC_PDB_PIECE_RANGE>& Group : Groups)
        Pieces.insert(Pieces.end(), Group.begin(), Group.end());
    return TRUE;
}

/* Patch constants by the phase that writes them, then each write of an output register until its phase ends */
VOID
HcPdbBuilder::PatchReturnPieces(
    _In_ const HC_TYPE* Type,
    _Inout_ std::vector<HC_PDB_PIECE_RANGE>& Pieces)
{
    std::vector<HC_PDB_LEAF> Leaves;
    std::set<std::pair<UINT, UINT>> Any;
    UINT Start = PatchStart();

    HcPdbLeaves(Type, 0, FALSE, Leaves);

    /* Components no phase writes stay in their output registers */
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
    {
        for (UINT Instance = 0; Instance < std::max<UINT>(Write.Count, 1); Instance++)
            Any.emplace(Write.Element + Instance, Write.Component);
    }
    for (UINT Item = 0; Item < Leaves.size() && Item < Ir.Patch.size(); Item++)
    {
        const HC_IR_ELEMENT& Element = Ir.Patch[Item];

        for (UINT Component = 0; Component < Leaves[Item].Offsets.size() && Element.Register != HC_NONE; Component++)
        {
            HC_PDB_PIECE_RANGE Piece;

            if (Any.count({ Item, Component }))
                continue;
            Piece.RegisterType = D3D10_SB_OPERAND_TYPE_OUTPUT;
            Piece.Register = Element.Register;
            Piece.Component = Element.FirstComponent + Component;
            Piece.Index = Piece.Register * 16 + Piece.Component * 4;
            Piece.Offset = Leaves[Item].Offsets[Component];
            Piece.Start = Start;
            Piece.Length = CodeSize - Start;
            Pieces.push_back(Piece);
        }
    }

    for (UINT PhaseIndex = 0; PhaseIndex < PatchPhases.size(); PhaseIndex++)
    {
        std::vector<std::pair<UINT, UINT>> Written;

        if (Ir.Phases.empty())
        {
            if (PhaseIndex == 0)
            {
                for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
                {
                    for (UINT Instance = 0; Instance < std::max<UINT>(Write.Count, 1); Instance++)
                        Written.emplace_back(Write.Element + Instance, Write.Component);
                }
            }
        }
        else if (PhaseIndex < Ir.Phases.size())
        {
            for (UINT WriteIndex : Ir.Phases[PhaseIndex].Writes)
            {
                const HC_IR_OUTPUT& Write = Ir.PatchWrites[WriteIndex];

                for (UINT Instance = 0; Instance < std::max<UINT>(Write.Count, 1); Instance++)
                    Written.emplace_back(Write.Element + Instance, Write.Component);
            }
        }

        std::sort(Written.begin(), Written.end(), [&](const std::pair<UINT, UINT>& Left, const std::pair<UINT, UINT>& Right) {
            UINT LeftKey = Ir.Patch[Left.first].Register * 4 + Ir.Patch[Left.first].FirstComponent + Left.second;
            UINT RightKey = Ir.Patch[Right.first].Register * 4 + Ir.Patch[Right.first].FirstComponent + Right.second;

            return LeftKey < RightKey;
        });
        Written.erase(std::unique(Written.begin(), Written.end()), Written.end());

        for (const std::pair<UINT, UINT>& Item : Written)
        {
            const HC_IR_ELEMENT& Element = Ir.Patch[Item.first];
            HC_PDB_PIECE_RANGE Piece;

            if (Item.first >= Leaves.size() || Item.second >= Leaves[Item.first].Offsets.size() ||
                Element.Register == HC_NONE)
            {
                continue;
            }
            Piece.RegisterType = D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT;
            Piece.Register = Element.Register;
            Piece.Component = Element.FirstComponent + Item.second;
            Piece.Index = Piece.Register * 16 + Piece.Component * 4;
            Piece.Offset = Leaves[Item.first].Offsets[Item.second];
            Piece.Start = Start;
            Piece.Length = CodeSize - Start;
            Pieces.push_back(Piece);
        }
    }

    /* Writes to an output register by immediate index */
    for (const HC_PDB_INSTRUCTION& Instruction : Instructions)
    {
        UINT Token = Instruction.Offset / sizeof(UINT);
        UINT Operand;
        UINT Register;
        UINT Mask;
        UINT End = HC_NONE;

        for (const std::pair<UINT, UINT>& Phase : PatchPhases)
        {
            if (Instruction.Offset >= Phase.first && Instruction.Offset < Phase.second)
                End = Phase.second;
        }
        if (End == HC_NONE || Instruction.Size < 12)
            continue;

        while (Token < Out.Tokens.size() && (Out.Tokens[Token] & 0x80000000))
            Token++;
        Token++;
        if (Token + 1 >= Out.Tokens.size())
            continue;
        Operand = Out.Tokens[Token];
        if (DECODE_D3D10_SB_OPERAND_TYPE(Operand) != D3D10_SB_OPERAND_TYPE_OUTPUT ||
            DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(Operand) != D3D10_SB_OPERAND_INDEX_1D ||
            DECODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, Operand) != D3D10_SB_OPERAND_INDEX_IMMEDIATE32 ||
            DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(Operand) != D3D10_SB_OPERAND_4_COMPONENT ||
            DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(Operand) != D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE)
        {
            continue;
        }
        if (Operand & 0x80000000)
            Token++;
        Register = Out.Tokens[Token + 1];
        Mask = DECODE_D3D10_SB_OPERAND_4_COMPONENT_MASK(Operand) >> D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT;

        for (UINT Component = 0; Component < 4; Component++)
        {
            if (!(Mask & (1u << Component)))
                continue;
            for (UINT Item = 0; Item < Ir.Patch.size() && Item < Leaves.size(); Item++)
            {
                const HC_IR_ELEMENT& Element = Ir.Patch[Item];
                HC_PDB_PIECE_RANGE Piece;

                if (Element.Register != Register || Component < Element.FirstComponent ||
                    Component - Element.FirstComponent >= Leaves[Item].Offsets.size())
                {
                    continue;
                }
                Piece.RegisterType = D3D10_SB_OPERAND_TYPE_OUTPUT;
                Piece.Register = Register;
                Piece.Component = Component;
                Piece.Index = Register * 16 + Component * 4;
                Piece.Offset = Leaves[Item].Offsets[Component - Element.FirstComponent];
                Piece.Start = Instruction.Offset + Instruction.Size;
                Piece.Length = End - Piece.Start;
                Pieces.push_back(Piece);
            }
        }
    }
}

/* Parameters and the return value of the entry point, or of a hull shader's patch function, sit in
   signature registers while their function runs */
VOID
HcPdbBuilder::EmitSignatureVariables(
    _Inout_ HcCvBuffer& Symbols,
    _In_ const HC_FUNCTION* Function,
    _In_ BOOL PatchFunction)
{
    UINT Start = PatchFunction ? PatchStart() : CodeStart;
    UINT Length = CodeSize - Start;
    UINT NextInput = PatchFunction ? EntryInputs : 0;
    UINT NextOutput = 0;
    UINT NextPatch = 0;
    UINT Count = (UINT)Function->Parameters.size();
    std::vector<std::vector<HC_PDB_PIECE_RANGE>> PerParameter(Count);
    std::vector<UINT> Rank(Count, HC_NONE);
    std::vector<HC_PDB_PIECE_RANGE> Returned;
    BOOL Usable = strchr("vpcghd", Target.Stage) != nullptr;
    BOOL Hull = Target.Stage == 'h' || Target.Stage == 'd';

    auto IsPatch = [](const HC_TYPE* Type) {
        return Type->Shape == HcShapeObject && (Type->Object == HcObjectInputPatch || Type->Object == HcObjectOutputPatch);
    };
    auto IsStream = [](const HC_TYPE* Type) {
        return Type->Shape == HcShapeObject && Type->Object >= HcObjectPointStream && Type->Object <= HcObjectTriangleStream;
    };

    if (!Usable || (PatchFunction && !EntryPlaced))
        return;

    /* Control points first, the way lowering made their elements */
    for (UINT Index = 0; Index < Count && Usable && Hull; Index++)
    {
        const HC_VARIABLE* Parameter = Function->Parameters[Index];
        const HC_TYPE* Type = Parameter->Type;
        BOOL OutputPatch = Type->Object == HcObjectOutputPatch;
        const std::vector<HC_IR_ELEMENT>& Elements = PatchFunction && OutputPatch ? Ir.Outputs : Ir.Inputs;
        UINT RegisterType = PatchFunction ? (OutputPatch ? D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT
                                                         : D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT)
                            : Target.Stage == 'd' ? D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT
                                                  : D3D10_SB_OPERAND_TYPE_INPUT;
        UINT First = PatchFunction ? 0 : NextInput;
        UINT Last = First;

        if (!IsPatch(Type))
            continue;
        /* Without a control point phase the patch function reads the input control points instead */
        if (PatchFunction && OutputPatch && !ControlPhase)
            continue;
        Rank[Index] = 4;
        for (UINT Point = 0; Point < Type->Samples && Usable; Point++)
        {
            Last = First;
            Usable = PlaceSignature(Type->Inner, Elements, Last, RegisterType, FALSE, Point,
                                    Point * HcPdbTightSize(Type->Inner), Start, Length, PerParameter[Index]);
        }
        if (!PatchFunction)
            NextInput = Last;
    }

    for (UINT Index = 0; Index < Count && Usable; Index++)
    {
        const HC_VARIABLE* Parameter = Function->Parameters[Index];
        const HC_TYPE* Type = Parameter->Type;
        BOOL Output = (Parameter->Storage & HC_STORE_OUT) && !(Parameter->Storage & HC_STORE_IN);

        if (IsPatch(Type) || (Parameter->Storage & HC_STORE_UNIFORM))
            continue;

        if (IsStream(Type))
        {
            HC_PDB_PIECE_RANGE Piece;

            Rank[Index] = 3;
            Piece.RegisterType = D3D11_SB_OPERAND_TYPE_STREAM;
            Piece.Register = 0;
            Piece.Component = 0;
            Piece.Index = Parameter->Semantic.Index;
            Piece.Offset = 0;
            Piece.Start = Start;
            Piece.Length = Length;
            PerParameter[Index].push_back(Piece);
            continue;
        }
        if (Type->Shape == HcShapeObject)
            continue;

        if (Target.Stage == 'g' && Type->Shape == HcShapeArray && (Parameter->Storage & HC_STORE_PRIMITIVE))
        {
            UINT First = NextInput;

            /* Every vertex reads the same elements */
            Rank[Index] = 4;
            for (UINT Vertex = 0; Vertex < Type->Count && Usable; Vertex++)
            {
                NextInput = First;
                Usable = PlaceSignature(Type->Element, Ir.Inputs, NextInput, D3D10_SB_OPERAND_TYPE_INPUT, FALSE, Vertex,
                                        Vertex * HcPdbTightSize(Type->Element), Start, Length, PerParameter[Index]);
            }
            continue;
        }

        Rank[Index] = Output ? 2 : 0;
        if (Output)
            continue;
        if (Target.Stage == 'd' && !PatchFunction && !HcPdbLocationOrPrimitive(Parameter->Semantic.Name))
        {
            /* Domain shader patch constants come in through vpc */
            Usable = PlaceSignature(Type, Ir.Patch, NextPatch, D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT, FALSE, HC_NONE, 0,
                                    Start, Length, PerParameter[Index]);
            continue;
        }
        Usable = PlaceSignature(Type, Ir.Inputs, NextInput, D3D10_SB_OPERAND_TYPE_INPUT, FALSE, HC_NONE, 0, Start, Length,
                                PerParameter[Index]);
    }
    if (!Usable)
        return;
    if (!PatchFunction)
    {
        EntryInputs = NextInput;
        EntryPlaced = TRUE;
    }

    /* The return value fills the first outputs, out parameters follow */
    if (PatchFunction)
    {
        PatchReturnPieces(Function->ReturnType, Returned);
    }
    else if (Function->ReturnType->Shape != HcShapeVoid)
    {
        BOOL ControlPoints = Target.Stage == 'h';
        UINT OutputLength = ControlPoints && ControlPhase ? ControlEnd - Start : Length;

        if (!PlaceSignature(Function->ReturnType, Ir.Outputs, NextOutput, D3D10_SB_OPERAND_TYPE_OUTPUT, TRUE, HC_NONE, 0,
                            Start, OutputLength, Returned))
        {
            return;
        }

        /* The return value lists its output registers last to first, except a hull shader that only passes its
           control points through */
        if (!ControlPoints || ControlPhase)
        {
            std::stable_sort(Returned.begin(), Returned.end(), [](const HC_PDB_PIECE_RANGE& Left, const HC_PDB_PIECE_RANGE& Right) {
                return Left.Register > Right.Register;
            });
        }
    }
    for (UINT Index = 0; Index < Count && !PatchFunction; Index++)
    {
        const HC_VARIABLE* Parameter = Function->Parameters[Index];

        if (Rank[Index] != 2)
            continue;
        if (!PlaceSignature(Parameter->Type, Ir.Outputs, NextOutput, D3D10_SB_OPERAND_TYPE_OUTPUT, TRUE, HC_NONE, 0, Start,
                            Length, PerParameter[Index]))
        {
            return;
        }
    }

    /* Inputs, the return value, outputs, streams, then vertices and control points */
    for (UINT Pass = 0; Pass < 5; Pass++)
    {
        if (Pass == 1)
        {
            if (Function->ReturnType->Shape != HcShapeVoid)
            {
                EmitVariable(Symbols, "<" + Function->Name + " return value>",
                             Modified(TypeOf(Function->ReturnType), HC_CV_MOD_CONST), 0x80,
                             Function->ReturnType->Shape != HcShapeScalar, Returned);
            }
            continue;
        }
        for (UINT Index = 0; Index < Count; Index++)
        {
            const HC_VARIABLE* Parameter = Function->Parameters[Index];
            BOOL Aggregate = Parameter->Type->Shape != HcShapeScalar;

            if (Rank[Index] != Pass)
                continue;
            if (Rank[Index] == 3)
                Aggregate = FALSE;
            EmitVariable(Symbols, Parameter->Name, ParameterType(Parameter), 0x1, Aggregate, PerParameter[Index]);
        }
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
    std::vector<UINT> DefinedMark;
    std::vector<UINT> LastRead;
    std::vector<UINT> MarkEnd;
    std::vector<std::set<UINT>> Overwrites;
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
    DefinedMark.assign(Ir.Values.size(), HC_NONE);
    LastRead.assign(Ir.Values.size(), 0);
    MarkEnd.assign(Out.Sites.size(), CodeEnd);
    Overwrites.resize(Out.Sites.size());
    for (UINT Index = 0; Index < Out.Sites.size(); Index++)
    {
        const HC_CODE_MARK& Mark = Out.Sites[Index];
        UINT End = Index + 1 < Out.Sites.size() ? Out.Sites[Index + 1].Token * (UINT)sizeof(UINT) : CodeEnd;

        MarkEnd[Index] = End;
        for (UINT Value : Mark.Writes)
        {
            if (Value < Defined.size() && Defined[Value] == HC_NONE)
            {
                Defined[Value] = End;
                DefinedMark[Value] = Index;
            }
            if (Value < Out.TempOf.size() && Out.TempOf[Value].first != HC_NONE)
                Overwrites[Index].insert(Out.TempOf[Value].first * 4 + Out.TempOf[Value].second);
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

            /* The value stays where it is until something else takes the register or its scope ends */
            {
                UINT Key = Piece.Register * 4 + Piece.Component;
                UINT End = Frame != 0 ? FrameEnd(Frame) : CodeEnd;

                for (const std::pair<UINT, UINT>& Phase : PatchPhases)
                {
                    if (Piece.Start > Phase.first && Piece.Start <= Phase.second)
                        End = std::min(End, Phase.second);
                }
                if (ControlPhase && Piece.Start <= ControlEnd)
                    End = std::min(End, ControlEnd);
                for (UINT Mark = DefinedMark[Value] + 1; Mark < Out.Sites.size() && MarkEnd[Mark] < End; Mark++)
                {
                    if (Overwrites[Mark].count(Key))
                    {
                        End = MarkEnd[Mark];
                        break;
                    }
                }
                Piece.Length = End - Piece.Start;
            }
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

            /* A new value in the same register right where the old one ends is one location */
            for (UINT Index = 0; Index + 1 < Local.Pieces.size();)
            {
                HC_PDB_PIECE_RANGE& Piece = Local.Pieces[Index];
                const HC_PDB_PIECE_RANGE& Next = Local.Pieces[Index + 1];

                if (Next.Offset == Piece.Offset && Next.RegisterType == Piece.RegisterType && Next.Index == Piece.Index &&
                    Piece.Start + Piece.Length == Next.Start)
                {
                    Piece.Length += Next.Length;
                    Local.Pieces.erase(Local.Pieces.begin() + Index + 1);
                    continue;
                }
                Index++;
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

    EmitSignatureVariables(Symbols, Entry, FALSE);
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
                    Out.BufferSlot[Index] != HC_NONE &&
                    (Out.UsedVariables.count(Variable) || Out.UnmarkedReads.count(Variable)))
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
