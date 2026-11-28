/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CodeView symbols, types and line tables for the SPDB chunk of a debug shader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "spdb.hpp"

#include <d3d11TokenizedProgramFormat.hpp>
#include <map>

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
    std::vector<HC_PDB_INSTRUCTION> Instructions;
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

/* Size of a value in the register layout the debug types describe */
static UINT
HcPdbTypeSize(
    _In_ const HC_TYPE* Type)
{
    if (Type->Shape == HcShapeMatrix)
        return (Type->Columns - 1) * 16 + Type->Rows * (Type->Base == HcBaseDouble ? 8 : 4);
    return HcBufferSize(Type);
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
            HcCvNumeric(Record, HcPdbTypeSize(Type));
            Record.String(HcTypeName(Type));
            return AddType(Record);

        case HcShapeMatrix:
            Element = TypeOf(Program.Scalar(Type->Base));
            Record.Ushort(HC_CV_LF_MATRIX);
            Record.Uint(Element);
            Record.Uint(Type->Rows);
            Record.Uint(Type->Columns);
            Record.Uint(16);
            Record.Byte(HcIsRowMajor(Type) ? 1 : 0);
            HcCvNumeric(Record, HcPdbTypeSize(Type));
            Record.String(HcFormat("%s%ux%u", HcBaseName(Type->Base), Type->Rows, Type->Columns));
            return AddType(Record);

        case HcShapeArray:
            Element = TypeOf(Type->Element);
            Record.Ushort(HC_CV_LF_STRIDED_ARRAY);
            Record.Uint(Element);
            Record.Uint(HC_CV_T_INDEX);
            Record.Uint((HcBufferSize(Type->Element) + 15) & ~15u);
            HcCvNumeric(Record, HcPdbTypeSize(Type));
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
                UINT FieldSize = HcBufferSize(Field.Type);
                BOOL Aligned = Field.Type->Shape == HcShapeArray || Field.Type->Shape == HcShapeStruct ||
                               Field.Type->Shape == HcShapeMatrix;

                if (Aligned || (Offset & 15) + FieldSize > 16)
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
            HcCvNumeric(Record, HcBufferSize(Type));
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
        Record.Uint((HcBufferSize(Type->Element) + 15) & ~15u);
        HcCvNumeric(Record, HcPdbTypeSize(Type));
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

    Token = Out.Sites[0].first;
    CodeStart = Token * sizeof(UINT);
    while (Token < Out.Tokens.size())
    {
        UINT Opcode = DECODE_D3D10_SB_OPCODE_TYPE(Out.Tokens[Token]);
        UINT Length = DECODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(Out.Tokens[Token]);

        if (Opcode == D3D10_SB_OPCODE_CUSTOMDATA && Token + 1 < Out.Tokens.size())
            Length = Out.Tokens[Token + 1];
        if (Length == 0)
            break;

        while (Mark < Out.Sites.size() && Out.Sites[Mark].first <= Token)
        {
            if (Out.Sites[Mark].second != HC_NONE || Site == HC_NONE)
                Site = Out.Sites[Mark].second;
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
        if (Kind == D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW)
            Type = Modified(TypeOf(Variable->Type), HC_CV_MOD_UNIFORM);
        else
            Type = Modified(ConstOf(Variable->Type), HC_CV_MOD_UNIFORM);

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
    Content.CodeSize = CodeSize;

    BuildSymbols();
    BuildGlobals();
    BuildLines();

    {
        HcCvBuffer Inlinees;

        Inlinees.Uint(Content.Files.size() > 1 ? 1 : 0);
        Content.Inlinees = std::move(Inlinees.Data);
    }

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
    HRESULT hr;

    hr = Builder.Build(Content);
    if (SUCCEEDED(hr))
        hr = HcWriteShaderPdb(Content, Pdb);
    if (SUCCEEDED(hr))
        hr = Source.Open((*Blob)->GetBufferPointer(), (*Blob)->GetBufferSize(), TRUE);
    for (UINT Index = 0; SUCCEEDED(hr) && Index < Source.GetChunkCount(); Index++)
        hr = Writer.Add(Source.GetTag(Index), Source.GetData(Index), Source.GetSize(Index));
    if (SUCCEEDED(hr))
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
