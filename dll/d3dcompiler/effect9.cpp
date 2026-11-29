/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 effects: parameters, techniques, passes, states and their compiled shaders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect9.hpp"

/* Version tag of the Direct3D 9 effect binary */
#define HC_FX9_TAG 0xFEFF0901u

/* Internal compile flag the reference ORs into the constant table of shaders a pass compiles inline */
#define HC_FX9_INLINE_TABLE_FLAG 0x20000000u

/* How an assignment record carries its value */
#define HC_FX9_RECORD_CODE 0
#define HC_FX9_RECORD_NAME 1
#define HC_FX9_RECORD_INDEXED 2

#define HC_FX9_NO_INDEX 0xFFFFFFFFu

/* What the second step compiles for a record */
enum HC_FX9_JOB
{
    HcFx9JobNone,
    HcFx9JobString,
    HcFx9JobShader,
    HcFx9JobName,
    HcFx9JobIndexed,
    HcFx9JobExpression,
};

struct HC_FX9_RECORD
{
    /* Object records: the object; assignment records: where the state lives */
    UINT Id = 0;
    UINT Where[4] = {};
    UINT Kind = HC_FX9_RECORD_CODE;
    HC_FX9_JOB Job = HcFx9JobNone;
    const HC_FX_VALUE* Value = nullptr;
    std::string Text;
    /* Pass shaders get the inline flag in their constant table */
    BOOL Inline = FALSE;
    /* Stage a shader variable wants, 0 for any */
    CHAR Stage = 0;
    HC_LOCATION Location;
    std::vector<BYTE> Data;
};

typedef std::vector<HC_FX9_RECORD> HC_FX9_RECORDS;

/* Records of one parameter or technique, in the groups the reference walks them */
struct HC_FX9_OWNER
{
    HC_FX9_RECORDS Own;
    std::vector<HC_FX9_RECORDS> Annotations;
    std::vector<std::vector<HC_FX9_RECORDS>> Passes;
};

/* Pool positions waiting for the offset of a string written later */
struct HC_FX9_NAME
{
    size_t At;
    std::string Text;
};

typedef std::vector<HC_FX9_NAME> HC_FX9_NAMES;

/* Value of a state as the second step needs it */
struct HC_FX9_RHS
{
    /* Constant values, or a reference that becomes a record */
    BOOL Constant = TRUE;
    UINT Type = HC_FX9_TYPE_INT;
    UINT Class = HC_FX9_CLASS_MATRIX_ROWS;
    UINT Elements = 0;
    UINT DimA = 1;
    UINT DimB = 1;
    std::vector<UINT> Values;
    HC_FX9_JOB Job = HcFx9JobNone;
    UINT Kind = HC_FX9_RECORD_CODE;
    std::string Text;
    CHAR Stage = 0;
};

/* A parameter, from an HLSL global or an effect shader declaration */
struct HC_FX9_SOURCE_PARAM
{
    std::string Name;
    /* HLSL type of a global, null for shader declarations */
    const HC_TYPE* Type = nullptr;
    const HC_TYPE* Leaf = nullptr;
    UINT Kind = 0;
    UINT Elements = 0;
    const HC_VARIABLE* Variable = nullptr;
    const HC_FX_OBJECT_DECL* Shader = nullptr;
};

class HcFx9Builder
{
public:
    HcFx9Builder(_Inout_ HcDiagnostics& Diagnostics, _In_ const HcPreprocessor& Preprocessor, _Inout_ HcProgram& Prog,
                 _In_ UINT CompileFlags1)
        : Diag(Diagnostics), Pp(Preprocessor), Program(Prog), Flags1(CompileFlags1)
    {
        Pool.push_back(0);
    }

    BOOL Initialize(VOID);
    BOOL Compile(VOID);
    HRESULT Write(_Outptr_ ID3DBlob** Blob);

    UINT Techniques = 0;

private:
    UINT Offset(VOID) const { return (UINT)(Pool.size() * 4); }
    VOID PutName(_Inout_ HC_FX9_NAMES& Names, _In_opt_ const std::string* Text);
    VOID FlushNames(_Inout_ HC_FX9_NAMES& Names);
    UINT PutString(_In_opt_ const std::string* Text);
    BOOL PutType(_In_ const HC_TYPE* Type, _In_opt_ const std::string* Name, _In_opt_ const std::string* Semantic,
                 _In_ BOOL Member, _In_ const HC_LOCATION& Location, _Inout_ HC_FX9_NAMES& Names);
    VOID PutValues(_In_ const HC_TYPE* Type, _In_ const std::vector<HC_SCALAR>* Values, _Inout_ UINT* Next);
    BOOL PutAnnotations(_In_opt_ const HC_FX_ANNOTATIONS* Source, _Inout_ std::vector<UINT>& Refs,
                        _Inout_ std::vector<HC_FX9_RECORDS>& Records);
    BOOL AddParameter(_In_ const HC_FX9_SOURCE_PARAM& Param);
    BOOL AddTechnique(_In_ const HC_FX_TECHNIQUE& Technique);
    BOOL PutBlock(_In_ const HC_FX_BLOCK& Block, _In_ BOOL Sampler, _In_ UINT Where0, _In_ UINT Where1,
                  _In_ UINT Where2, _Inout_ std::vector<UINT>& States, _Out_ UINT* Count);
    BOOL EvaluateRhs(_In_ const HC_FX9_STATE* State, _In_ UINT Number, _In_ const HC_FX_ASSIGN& Assign,
                     _Out_ HC_FX9_RHS& Rhs);
    BOOL Constant(_In_ const HC_FX9_STATE* State, _In_ const HC_FX_VALUE* Value, _Inout_ std::vector<HC_SCALAR>& Out,
                  _Inout_ std::vector<HC_BASE>& Bases);
    const HC_FX9_SOURCE_PARAM* FindParameter(_In_ const std::string& Name) const;
    BOOL UsesParameter(_In_ const HC_FX_VALUE* Value) const;
    BOOL CompileRecord(_Inout_ HC_FX9_RECORD& Record);
    BOOL CompileShader(_In_ const HC_FX_VALUE* Value, _In_ UINT TableFlags, _In_ CHAR Stage,
                       _Out_ std::vector<BYTE>& Code);
    BOOL CompileExpression(_In_ const HC_FX_VALUE* Value, _In_ UINT TableFlags, _Out_ std::vector<BYTE>& Code);

    HcDiagnostics& Diag;
    const HcPreprocessor& Pp;
    HcProgram& Program;
    UINT Flags1;
    BOOL Failed = FALSE;

    std::vector<UINT> Pool;
    std::vector<UINT> ParamRecords;
    std::vector<UINT> TechniqueRecords;
    UINT Parameters = 0;
    UINT Blocks = 0;
    UINT NextObject = 1;
    /* Parameters declared so far, the names states may refer to */
    std::vector<HC_FX9_SOURCE_PARAM> Known;
    std::vector<HC_FX9_OWNER> ParamOwners;
    std::vector<HC_FX9_OWNER> TechniqueOwners;
    /* Assignment records in the order the reference creates them */
    HC_FX9_RECORDS Assigns;
    /* Records the current owner collects */
    HC_FX9_RECORDS* PassRecords = nullptr;
};

VOID
HcFx9Builder::PutName(
    _Inout_ HC_FX9_NAMES& Names,
    _In_opt_ const std::string* Text)
{
    if (Text == nullptr)
    {
        Pool.push_back(0);
        return;
    }
    Names.push_back({ Pool.size(), *Text });
    Pool.push_back(0);
}

/* Length dword and the padded text, or just a zero length without one */
UINT
HcFx9Builder::PutString(
    _In_opt_ const std::string* Text)
{
    UINT At = Offset();
    size_t Start;

    if (Text == nullptr)
    {
        Pool.push_back(0);
        return At;
    }

    Pool.push_back((UINT)Text->size() + 1);
    Start = Pool.size();
    Pool.resize(Start + (Text->size() + 4) / 4, 0);
    memcpy(&Pool[Start], Text->c_str(), Text->size());
    return At;
}

VOID
HcFx9Builder::FlushNames(
    _Inout_ HC_FX9_NAMES& Names)
{
    for (const HC_FX9_NAME& Name : Names)
        Pool[Name.At] = PutString(&Name.Text);
    Names.clear();
}

/* Parameter type of the binary for a scalar base */
static UINT
HcFx9NumericType(
    _In_ HC_BASE Base)
{
    switch (Base)
    {
        case HcBaseBool:
            return HC_FX9_TYPE_BOOL;
        case HcBaseInt:
        case HcBaseUint:
        case HcBaseMin16Int:
        case HcBaseMin12Int:
        case HcBaseMin16Uint:
            return HC_FX9_TYPE_INT;
        default:
            return HC_FX9_TYPE_FLOAT;
    }
}

static UINT
HcFx9ObjectType(
    _In_ HC_OBJECT Object)
{
    switch (Object)
    {
        case HcObjectTexture:
            return HC_FX9_TYPE_TEXTURE;
        case HcObjectTexture1D:
            return HC_FX9_TYPE_TEXTURE1D;
        case HcObjectTexture2D:
            return HC_FX9_TYPE_TEXTURE2D;
        case HcObjectTexture3D:
            return HC_FX9_TYPE_TEXTURE3D;
        case HcObjectTextureCube:
            return HC_FX9_TYPE_TEXTURECUBE;
        case HcObjectSampler:
            return HC_FX9_TYPE_SAMPLER;
        case HcObjectSampler1D:
            return HC_FX9_TYPE_SAMPLER1D;
        case HcObjectSampler2D:
            return HC_FX9_TYPE_SAMPLER2D;
        case HcObjectSampler3D:
            return HC_FX9_TYPE_SAMPLER3D;
        case HcObjectSamplerCube:
            return HC_FX9_TYPE_SAMPLERCUBE;
        default:
            return MAXUINT;
    }
}

static BOOL
HcFx9IsSampler(
    _In_ UINT Type)
{
    return Type >= HC_FX9_TYPE_SAMPLER && Type <= HC_FX9_TYPE_SAMPLERCUBE;
}

static BOOL
HcFx9IsTexture(
    _In_ UINT Type)
{
    return Type >= HC_FX9_TYPE_TEXTURE && Type <= HC_FX9_TYPE_TEXTURECUBE;
}

/* Element count of an array type with every dimension folded, and its leaf type */
static const HC_TYPE*
HcFx9Leaf(
    _In_ const HC_TYPE* Type,
    _Out_ UINT* Elements)
{
    *Elements = 0;
    while (Type->Shape == HcShapeArray)
    {
        *Elements = (*Elements != 0 ? *Elements : 1) * Type->Count;
        Type = Type->Element;
    }
    return Type;
}

/* Binary type of a parameter type, MAXUINT for what effects cannot hold */
static UINT
HcFx9TypeOf(
    _In_ const HC_TYPE* Leaf)
{
    switch (Leaf->Shape)
    {
        case HcShapeScalar:
        case HcShapeVector:
        case HcShapeMatrix:
            return HcFx9NumericType(Leaf->Base);
        case HcShapeStruct:
            return HC_FX9_TYPE_VOID;
        case HcShapeString:
            return HC_FX9_TYPE_STRING;
        case HcShapeObject:
            return HcFx9ObjectType(Leaf->Object);
        default:
            return MAXUINT;
    }
}

/* The two dimension words of a numeric type: columns and 1 for vectors, rows and columns for matrices */
static VOID
HcFx9Dimensions(
    _In_ const HC_TYPE* Leaf,
    _Out_ UINT* Class,
    _Out_ UINT* DimA,
    _Out_ UINT* DimB)
{
    switch (Leaf->Shape)
    {
        case HcShapeVector:
            *Class = HC_FX9_CLASS_VECTOR;
            *DimA = Leaf->Columns;
            *DimB = 1;
            break;
        case HcShapeMatrix:
            *Class = HC_FX9_CLASS_MATRIX_ROWS;
            *DimA = Leaf->Rows;
            *DimB = Leaf->Columns;
            break;
        default:
            *Class = HC_FX9_CLASS_SCALAR;
            *DimA = 1;
            *DimB = 1;
            break;
    }
}

BOOL
HcFx9Builder::PutType(
    _In_ const HC_TYPE* Type,
    _In_opt_ const std::string* Name,
    _In_opt_ const std::string* Semantic,
    _In_ BOOL Member,
    _In_ const HC_LOCATION& Location,
    _Inout_ HC_FX9_NAMES& Names)
{
    UINT Elements;
    const HC_TYPE* Leaf = HcFx9Leaf(Type, &Elements);
    UINT Kind = HcFx9TypeOf(Leaf);

    if (Kind == MAXUINT)
        return FALSE;

    if (Leaf->Shape == HcShapeStruct)
    {
        Pool.push_back(HC_FX9_TYPE_VOID);
        Pool.push_back(HC_FX9_CLASS_STRUCT);
        PutName(Names, Name);
        PutName(Names, Semantic);
        Pool.push_back(Elements);
        Pool.push_back((UINT)Leaf->Struct->Fields.size());
        for (const HC_FIELD& Field : Leaf->Struct->Fields)
        {
            if (!PutType(Field.Type, &Field.Name, Field.Semantic.Text.empty() ? nullptr : &Field.Semantic.Text, TRUE,
                         Location, Names))
                return FALSE;
        }
        return TRUE;
    }

    if (Leaf->Shape == HcShapeObject || Leaf->Shape == HcShapeString)
    {
        if (Member)
        {
            Diag.Error(&Location, 0, "ID3DXEffectCompiler: Only numeric types are allowed inside structures");
            return FALSE;
        }
        if (Elements != 0 && HcFx9IsTexture(Kind))
        {
            Diag.Error(&Location, 0, "ID3DXEffectCompiler: Arrays must be either numeric, structure, string or shader");
            return FALSE;
        }
        Pool.push_back(Kind);
        Pool.push_back(HC_FX9_CLASS_OBJECT);
        PutName(Names, Name);
        PutName(Names, Semantic);
        Pool.push_back(Elements);
        return TRUE;
    }

    {
        UINT Class;
        UINT DimA;
        UINT DimB;

        HcFx9Dimensions(Leaf, &Class, &DimA, &DimB);
        Pool.push_back(Kind);
        Pool.push_back(Class);
        PutName(Names, Name);
        PutName(Names, Semantic);
        Pool.push_back(Elements);
        Pool.push_back(DimA);
        Pool.push_back(DimB);
    }
    return TRUE;
}

/* Default value bits of a numeric or struct type, components in the order the initializer wrote them */
VOID
HcFx9Builder::PutValues(
    _In_ const HC_TYPE* Type,
    _In_ const std::vector<HC_SCALAR>* Values,
    _Inout_ UINT* Next)
{
    UINT Elements;
    const HC_TYPE* Leaf = HcFx9Leaf(Type, &Elements);

    for (UINT Element = 0; Element < (Elements != 0 ? Elements : 1); Element++)
    {
        if (Leaf->Shape == HcShapeStruct)
        {
            for (const HC_FIELD& Field : Leaf->Struct->Fields)
                PutValues(Field.Type, Values, Next);
            continue;
        }

        for (UINT Index = 0; Index < HcComponentCount(Leaf); Index++)
        {
            UINT Bits = 0;

            if (Values != nullptr && *Next < Values->size())
            {
                HC_SCALAR Value = (*Values)[*Next];

                if (Leaf->Base == HcBaseDouble)
                    Value.Float = (float)Value.Double;
                Bits = Leaf->Base == HcBaseBool ? (Value.Uint != 0) : Value.Uint;
            }
            (*Next)++;
            Pool.push_back(Bits);
        }
    }
}

BOOL
HcFx9Builder::PutAnnotations(
    _In_opt_ const HC_FX_ANNOTATIONS* Source,
    _Inout_ std::vector<UINT>& Refs,
    _Inout_ std::vector<HC_FX9_RECORDS>& Records)
{
    BOOL Ok = TRUE;

    if (Source == nullptr)
        return TRUE;

    for (const HC_FX_ANNOTATION& Annotation : *Source)
    {
        HC_FX9_NAMES Names;
        HC_FX9_RECORDS Own;
        UINT Elements;
        const HC_TYPE* Leaf = HcFx9Leaf(Annotation.Type, &Elements);
        UINT Kind = HcFx9TypeOf(Leaf);
        UINT ValueAt;
        UINT TypeAt;

        if (Kind == MAXUINT)
            continue;
        if (Kind > HC_FX9_TYPE_STRING)
        {
            Diag.Error(&Annotation.Location, 0, "ID3DXEffectCompiler: Only numeric types and strings are allowed as annotations");
            Ok = FALSE;
            continue;
        }

        ValueAt = Offset();
        if (Kind == HC_FX9_TYPE_STRING)
        {
            for (UINT Index = 0; Index < (Elements != 0 ? Elements : 1); Index++)
            {
                HC_FX9_RECORD Record;

                Record.Id = NextObject++;
                Record.Job = HcFx9JobString;
                if (Index < Annotation.Strings.size())
                    Record.Text = Annotation.Strings[Index];
                Pool.push_back(Record.Id);
                Own.push_back(Record);
            }
        }
        else
        {
            UINT Next = 0;

            PutValues(Annotation.Type, &Annotation.Values, &Next);
        }

        TypeAt = Offset();
        if (!PutType(Annotation.Type, &Annotation.Name, nullptr, FALSE, Annotation.Location, Names))
        {
            Ok = FALSE;
            continue;
        }
        FlushNames(Names);
        Refs.push_back(TypeAt);
        Refs.push_back(ValueAt);
        Records.push_back(Own);
    }
    return Ok;
}

const HC_FX9_SOURCE_PARAM*
HcFx9Builder::FindParameter(
    _In_ const std::string& Name) const
{
    for (const HC_FX9_SOURCE_PARAM& Param : Known)
    {
        if (Param.Name == Name)
            return &Param;
    }
    return nullptr;
}

BOOL
HcFx9Builder::AddParameter(
    _In_ const HC_FX9_SOURCE_PARAM& Param)
{
    const HC_FX_SOURCE* Source = Program.Effect.get();
    HC_FX9_OWNER Owner;
    HC_FX9_NAMES Names;
    std::vector<UINT> AnnotationRefs;
    const HC_FX_ANNOTATIONS* Annotations = nullptr;
    const std::string* Semantic = nullptr;
    HC_LOCATION Location;
    UINT Elements;
    const HC_TYPE* Leaf;
    UINT Kind;
    UINT TypeAt;
    UINT ValueAt;
    UINT Flags = 0;
    UINT Count;

    if (Param.Variable != nullptr)
    {
        Location = Param.Variable->Location;
        if (!Param.Variable->Semantic.Text.empty())
            Semantic = &Param.Variable->Semantic.Text;
        if (Param.Variable->Storage & HC_STORE_SHARED)
            Flags |= 1;
        if (Source != nullptr)
        {
            auto Found = Source->Annotations.find(Param.Variable);

            if (Found != Source->Annotations.end())
                Annotations = &Found->second;
        }
    }
    else
    {
        Location = Param.Shader->Location;
        if (!Param.Shader->Semantic.Text.empty())
            Semantic = &Param.Shader->Semantic.Text;
        if (Param.Shader->Storage & HC_STORE_SHARED)
            Flags |= 1;
        Annotations = &Param.Shader->Annotations;
    }

    Leaf = Param.Leaf;
    Elements = Param.Elements;
    Kind = Param.Kind;
    Count = Elements != 0 ? Elements : 1;
    if (Kind == MAXUINT)
        return TRUE;

    TypeAt = Offset();
    if (Param.Shader != nullptr)
    {
        Pool.push_back(Kind);
        Pool.push_back(HC_FX9_CLASS_OBJECT);
        PutName(Names, &Param.Name);
        PutName(Names, Semantic);
        Pool.push_back(Elements);
    }
    else if (!PutType(Param.Type, &Param.Name, Semantic, FALSE, Location, Names))
    {
        Diag.Error(&Location, 0, "ID3DXEffectCompiler: Error initializing variable type");
        return FALSE;
    }

    if (HcFx9IsSampler(Kind))
    {
        std::vector<UINT> Value;
        const std::vector<HC_FX_BLOCK>* SamplerBlocks = nullptr;

        if (Source != nullptr)
        {
            auto Found = Source->Blocks.find(Param.Variable);

            if (Found != Source->Blocks.end())
                SamplerBlocks = &Found->second;
        }

        for (UINT Element = 0; Element < Count; Element++)
        {
            std::vector<UINT> States;
            UINT States9 = 0;

            if (SamplerBlocks != nullptr && Element < SamplerBlocks->size())
            {
                PassRecords = &Assigns;
                if (!PutBlock((*SamplerBlocks)[Element], TRUE, HC_FX9_NO_INDEX, Parameters, Element, States, &States9))
                    return FALSE;
            }
            Value.push_back(States9);
            Value.insert(Value.end(), States.begin(), States.end());
        }
        Blocks += Count;
        ValueAt = Offset();
        Pool.insert(Pool.end(), Value.begin(), Value.end());
    }
    else if (Param.Shader != nullptr || Leaf->Shape == HcShapeObject || Leaf->Shape == HcShapeString)
    {
        const std::vector<std::string>* Strings = nullptr;

        if (Source != nullptr && Param.Variable != nullptr)
        {
            auto Found = Source->Strings.find(Param.Variable);

            if (Found != Source->Strings.end())
                Strings = &Found->second;
        }

        ValueAt = Offset();
        for (UINT Element = 0; Element < Count; Element++)
        {
            HC_FX9_RECORD Record;

            Record.Id = NextObject++;
            Record.Location = Location;
            if (Kind == HC_FX9_TYPE_STRING)
            {
                /* A string without an initializer keeps an empty record */
                if (Strings != nullptr && Element < Strings->size())
                {
                    Record.Job = HcFx9JobString;
                    Record.Text = (*Strings)[Element];
                }
            }
            else if (Param.Shader != nullptr)
            {
                Blocks++;
                Record.Stage = Kind == HC_FX9_TYPE_VERTEXSHADER ? 'v' : 'p';
                if (Element < Param.Shader->Shaders.size())
                {
                    Record.Job = HcFx9JobShader;
                    Record.Value = Param.Shader->Shaders[Element];
                }
            }
            Pool.push_back(Record.Id);
            Owner.Own.push_back(Record);
        }
    }
    else
    {
        UINT Next = 0;

        ValueAt = Offset();
        PutValues(Param.Type, Param.Variable->HasDefault ? &Param.Variable->Constant : nullptr, &Next);
    }

    if (!PutAnnotations(Annotations, AnnotationRefs, Owner.Annotations))
        return FALSE;
    FlushNames(Names);

    ParamRecords.push_back(TypeAt);
    ParamRecords.push_back(ValueAt);
    ParamRecords.push_back(Flags);
    ParamRecords.push_back((UINT)AnnotationRefs.size() / 2);
    ParamRecords.insert(ParamRecords.end(), AnnotationRefs.begin(), AnnotationRefs.end());
    ParamOwners.push_back(Owner);
    Parameters++;
    return TRUE;
}

BOOL
HcFx9Builder::AddTechnique(
    _In_ const HC_FX_TECHNIQUE& Technique)
{
    HC_FX9_OWNER Owner;
    std::vector<UINT> AnnotationRefs;
    std::vector<UINT> PassWords;
    UINT NameAt;
    BOOL Ok = TRUE;

    if (!PutAnnotations(&Technique.Annotations, AnnotationRefs, Owner.Annotations))
        Ok = FALSE;

    for (UINT Index = 0; Index < Technique.Passes.size(); Index++)
    {
        const HC_FX_PASS& Pass = Technique.Passes[Index];
        std::vector<UINT> PassRefs;
        std::vector<UINT> States;
        std::vector<HC_FX9_RECORDS> PassAnnotations;
        UINT Count = 0;

        if (!PutAnnotations(&Pass.Annotations, PassRefs, PassAnnotations))
            Ok = FALSE;
        PassRecords = &Assigns;
        if (Ok && !PutBlock(Pass.Assigns, FALSE, Techniques, Index, HC_FX9_NO_INDEX, States, &Count))
            Ok = FALSE;
        if (!Ok)
            continue;

        NameAt = PutString(&Pass.Name);
        PassWords.push_back(NameAt);
        PassWords.push_back((UINT)PassRefs.size() / 2);
        PassWords.push_back(Count);
        PassWords.insert(PassWords.end(), PassRefs.begin(), PassRefs.end());
        PassWords.insert(PassWords.end(), States.begin(), States.end());
        Owner.Passes.push_back(PassAnnotations);
    }
    Blocks += (UINT)Technique.Passes.size();
    if (!Ok)
        return FALSE;

    NameAt = PutString(&Technique.Name);
    TechniqueRecords.push_back(NameAt);
    TechniqueRecords.push_back((UINT)AnnotationRefs.size() / 2);
    TechniqueRecords.push_back((UINT)Technique.Passes.size());
    TechniqueRecords.insert(TechniqueRecords.end(), AnnotationRefs.begin(), AnnotationRefs.end());
    TechniqueRecords.insert(TechniqueRecords.end(), PassWords.begin(), PassWords.end());
    TechniqueOwners.push_back(Owner);
    Techniques++;
    return TRUE;
}

BOOL
HcFx9Builder::UsesParameter(
    _In_ const HC_FX_VALUE* Value) const
{
    if (Value->Kind == HcFxValueName && FindParameter(Value->Name) != nullptr)
        return TRUE;
    if (Value->Kind == HcFxValueIndex && FindParameter(Value->Name) != nullptr)
        return TRUE;
    for (const HC_FX_VALUE* Arg : Value->Args)
    {
        if (UsesParameter(Arg))
            return TRUE;
    }
    return FALSE;
}

/* Folds a constant right hand side into scalars, enum names looked up in the state's values */
BOOL
HcFx9Builder::Constant(
    _In_ const HC_FX9_STATE* State,
    _In_ const HC_FX_VALUE* Value,
    _Inout_ std::vector<HC_SCALAR>& Out,
    _Inout_ std::vector<HC_BASE>& Bases)
{
    HC_SCALAR Scalar = {};

    switch (Value->Kind)
    {
        case HcFxValueNumber:
            Out.push_back(Value->Number);
            Bases.push_back(Value->Base);
            return TRUE;

        case HcFxValueName:
        {
            UINT Found;

            if (Value->Name == "NULL" || Value->Name == "null")
            {
                Out.push_back(Scalar);
                Bases.push_back(HcBaseInt);
                return TRUE;
            }
            if (!HcFx9FindEnum(State, Value->Name, &Found))
            {
                Diag.Error(&Value->Location, 0, "Unrecognized RHS value in assignment: '%s'", Value->Name.c_str());
                return FALSE;
            }
            Scalar.Uint = Found;
            Out.push_back(Scalar);
            Bases.push_back(HcBaseUint);
            return TRUE;
        }

        case HcFxValueUnary:
        {
            std::vector<HC_SCALAR> Inner;
            std::vector<HC_BASE> InnerBases;

            if (!Constant(State, Value->Args[0], Inner, InnerBases) || Inner.size() != 1)
                return FALSE;
            Scalar = Inner[0];
            if (Value->Op == "-")
            {
                if (HcIsFloatBase(InnerBases[0]))
                    Scalar.Float = -Scalar.Float;
                else
                    Scalar.Int = -Scalar.Int;
            }
            else if (Value->Op == "~")
                Scalar.Uint = ~Scalar.Uint;
            else if (Value->Op == "!")
                Scalar.Uint = HcIsFloatBase(InnerBases[0]) ? Scalar.Float == 0.0f : Scalar.Uint == 0;
            Out.push_back(Scalar);
            Bases.push_back(Value->Op == "!" ? HcBaseBool : InnerBases[0]);
            return TRUE;
        }

        case HcFxValueBinary:
        {
            std::vector<HC_SCALAR> Left;
            std::vector<HC_SCALAR> Right;
            std::vector<HC_BASE> LeftBases;
            std::vector<HC_BASE> RightBases;

            if (Value->Op != "|")
                break;
            if (!Constant(State, Value->Args[0], Left, LeftBases) || !Constant(State, Value->Args[1], Right, RightBases) ||
                Left.size() != 1 || Right.size() != 1)
                return FALSE;
            Scalar.Uint = Left[0].Uint | Right[0].Uint;
            Out.push_back(Scalar);
            Bases.push_back(HcBaseUint);
            return TRUE;
        }

        case HcFxValueList:
            for (const HC_FX_VALUE* Item : Value->Args)
            {
                if (Item->Kind == HcFxValueList || !Constant(State, Item, Out, Bases))
                    return FALSE;
            }
            return TRUE;

        /* The reference keeps only the first argument of a constructor and zeros the other components */
        case HcFxValueConstruct:
        {
            size_t Digit = Value->Name.find_first_of("1234");
            UINT Width = Digit == std::string::npos ? 1 : (UINT)(Value->Name[Digit] - '0');
            size_t First = Out.size();

            if (Value->Args.empty() || !Constant(State, Value->Args[0], Out, Bases) || Out.size() != First + 1)
                return FALSE;
            if (Digit != std::string::npos && Digit + 2 < Value->Name.size() && Value->Name[Digit + 1] == 'x')
                Width *= (UINT)(Value->Name[Digit + 2] - '0');
            while (Out.size() < First + Width)
            {
                Out.push_back(Scalar);
                Bases.push_back(Bases[First]);
            }
            return TRUE;
        }

        default:
            break;
    }

    Diag.Error(&Value->Location, 0, "ID3DXEffectCompiler: State '%s' was assigned an unsupported value", State->Name);
    return FALSE;
}

/* Converts a folded scalar to the component type of a state */
static UINT
HcFx9Convert(
    _In_ HC_SCALAR Value,
    _In_ HC_BASE From,
    _In_ UINT To)
{
    HC_SCALAR Out;
    BOOL Float = HcIsFloatBase(From);

    if (To == HC_FX9_TYPE_FLOAT)
        Out.Float = Float ? Value.Float : From == HcBaseUint ? (float)Value.Uint : From == HcBaseBool ? (float)(Value.Uint != 0) : (float)Value.Int;
    else if (To == HC_FX9_TYPE_BOOL)
        Out.Uint = Float ? Value.Float != 0.0f : Value.Uint != 0;
    else
        Out.Int = Float ? (INT)Value.Float : From == HcBaseBool ? (Value.Uint != 0) : Value.Int;
    return Out.Uint;
}

BOOL
HcFx9Builder::EvaluateRhs(
    _In_ const HC_FX9_STATE* State,
    _In_ UINT Number,
    _In_ const HC_FX_ASSIGN& Assign,
    _Out_ HC_FX9_RHS& Rhs)
{
    const HC_FX_VALUE* Value = Assign.Value;
    UINT Call = HC_FX9_CODE_CLASS(State->Code);
    BOOL Columns = Call == HC_FX9_CALL_VERTEX_CONSTANT || Call == HC_FX9_CALL_PIXEL_CONSTANT;
    BOOL ObjectState = State->Type == HcFx9StateTexture || State->Type == HcFx9StateSampler ||
                       State->Type == HcFx9StatePixelShader || State->Type == HcFx9StateVertexShader;

    UNREFERENCED_PARAMETER(Number);
    Rhs = HC_FX9_RHS();
    Rhs.Class = Columns ? HC_FX9_CLASS_MATRIX_COLUMNS : HC_FX9_CLASS_MATRIX_ROWS;

    /* compile profile entry(args) in a pass */
    if (Value->Kind == HcFxValueCompile)
    {
        BOOL Vertex = !Value->Name.empty() && (Value->Name[0] == 'v' || Value->Name[0] == 'V');

        Rhs.Constant = FALSE;
        Rhs.Type = Vertex ? HC_FX9_TYPE_VERTEXSHADER : HC_FX9_TYPE_PIXELSHADER;
        Rhs.Class = HC_FX9_CLASS_OBJECT;
        Rhs.Job = HcFx9JobShader;
        Rhs.Stage = Vertex ? 'v' : 'p';
        return TRUE;
    }

    /* A parameter by name, or one element of a shader array */
    if ((Value->Kind == HcFxValueName || Value->Kind == HcFxValueIndex) && Value->Swizzle.empty())
    {
        const HC_FX9_SOURCE_PARAM* Param = FindParameter(Value->Name);

        if (Param != nullptr && Param->Kind != MAXUINT)
        {
            UINT Elements = Param->Elements;
            const HC_TYPE* Leaf = Param->Leaf;
            UINT Kind = Param->Kind;

            Rhs.Constant = FALSE;
            if (Param->Shader != nullptr || Kind >= HC_FX9_TYPE_STRING)
            {
                Rhs.Type = Kind;
                Rhs.Class = HC_FX9_CLASS_OBJECT;
                if (Value->Kind == HcFxValueIndex)
                {
                    const HC_FX_VALUE* Index = Value->Args[0];

                    if (Index->Kind == HcFxValueNumber)
                    {
                        UINT At = HcIsFloatBase(Index->Base) ? (UINT)(INT)(Index->Number.Float + 0.00001f) : Index->Number.Uint;

                        if (At >= (Elements != 0 ? Elements : 1))
                        {
                            Diag.Error(&Assign.Location, 0,
                                       "ID3DXEffectCompiler::CompileEffect: Shader arrays index %d out of bounds [0, %d]", At,
                                       (Elements != 0 ? Elements : 1) - 1);
                            return FALSE;
                        }
                        Rhs.Job = HcFx9JobName;
                        Rhs.Text = HcFormat("%s[%u]", Param->Name.c_str(), At);
                    }
                    else
                    {
                        Rhs.Job = HcFx9JobIndexed;
                        Rhs.Kind = HC_FX9_RECORD_INDEXED;
                        Rhs.Text = Param->Name;
                    }
                }
                else
                {
                    Rhs.Job = HcFx9JobName;
                    Rhs.Text = Param->Name;
                    Rhs.Elements = 0;
                }
                if (Rhs.Job == HcFx9JobName)
                    Rhs.Kind = HC_FX9_RECORD_NAME;
                return TRUE;
            }

            /* Numeric parameters are read through an expression */
            Rhs.Type = Kind == HC_FX9_TYPE_VOID ? HC_FX9_TYPE_FLOAT : Kind;
            HcFx9Dimensions(Leaf, &Rhs.Class, &Rhs.DimA, &Rhs.DimB);
            Rhs.Class = Columns ? HC_FX9_CLASS_MATRIX_COLUMNS : HC_FX9_CLASS_MATRIX_ROWS;
            Rhs.Elements = Value->Kind == HcFxValueIndex ? 0 : Elements;
            Rhs.Job = HcFx9JobExpression;
            return TRUE;
        }
    }

    if (UsesParameter(Value))
    {
        Rhs.Constant = FALSE;
        Rhs.Type = State->Type == HcFx9StateFloat ? HC_FX9_TYPE_FLOAT : HC_FX9_TYPE_INT;
        Rhs.Class = Columns ? HC_FX9_CLASS_MATRIX_COLUMNS : HC_FX9_CLASS_MATRIX_ROWS;
        Rhs.Job = HcFx9JobExpression;
        return TRUE;
    }

    {
        std::vector<HC_SCALAR> Scalars;
        std::vector<HC_BASE> Bases;
        UINT To;

        if (!Constant(State, Value, Scalars, Bases))
        {
            if (Value->Kind == HcFxValueName)
                Diag.Error(&Assign.Location, 0, "ID3DXEffectCompiler: Unexpected error");
            return FALSE;
        }

        if (ObjectState)
        {
            if (Scalars.size() != 1 || Scalars[0].Uint != 0)
            {
                Diag.Error(&Assign.Location, 0, "ID3DXEffectCompiler: Error in type checking");
                return FALSE;
            }
            To = HC_FX9_TYPE_INT;
        }
        else if (State->Type == HcFx9StateFloat)
            To = HC_FX9_TYPE_FLOAT;
        else if (State->Type == HcFx9StateBool)
            To = HC_FX9_TYPE_BOOL;
        else
            To = HC_FX9_TYPE_INT;

        if (Scalars.size() > 1)
        {
            if (State->Type == HcFx9StateDword && (!State->Color || Scalars.size() != 4))
            {
                Diag.Error(&Assign.Location, 0,
                           "ID3DXEffectCompiler: State '%s' must be assigned a numeric scalar or a 4-float vector",
                           State->Name);
                return FALSE;
            }
            if (State->Type == HcFx9StateFloat && State->Rows * State->Columns == 1)
            {
                Diag.Error(&Assign.Location, 0, "ID3DXEffectCompiler: State '%s' must be assigned a scalar", State->Name);
                return FALSE;
            }
        }

        Rhs.Type = To;
        Rhs.DimA = (UINT)Scalars.size();
        Rhs.DimB = 1;
        for (size_t Index = 0; Index < Scalars.size(); Index++)
            Rhs.Values.push_back(HcFx9Convert(Scalars[Index], Bases[Index], To));
    }
    return TRUE;
}

BOOL
HcFx9Builder::PutBlock(
    _In_ const HC_FX_BLOCK& Block,
    _In_ BOOL Sampler,
    _In_ UINT Where0,
    _In_ UINT Where1,
    _In_ UINT Where2,
    _Inout_ std::vector<UINT>& States,
    _Out_ UINT* Count)
{
    struct HC_FX9_RESOLVED
    {
        const HC_FX_ASSIGN* Assign;
        const HC_FX9_STATE* State;
        UINT Number;
        UINT Index;
    };
    std::vector<HC_FX9_RESOLVED> Resolved;
    BOOL Ok = TRUE;

    *Count = 0;

    /* Names and indices first, every assignment of the block is checked */
    for (const HC_FX_ASSIGN& Assign : Block)
    {
        HC_FX9_RESOLVED Entry;
        UINT Index = 0;
        HC_LOCATION Where = Assign.Location;

        if (!Assign.Function.empty())
        {
            Diag.Error(&Where, 0, "ID3DXEffectCompiler: Unrecognized state '%s'", Assign.Function.c_str());
            Ok = FALSE;
            continue;
        }

        Entry.Assign = &Assign;
        Entry.State = HcFx9FindState(Assign.State, Sampler, &Entry.Number);
        if (Entry.State == nullptr)
        {
            Diag.Error(&Where, 0, "ID3DXEffectCompiler: Unrecognized state '%s'", Assign.State.c_str());
            Ok = FALSE;
            continue;
        }

        if (Assign.Index == nullptr)
        {
            if (Entry.State->Count == HC_FX9_ANY_INDEX)
            {
                Diag.Error(&Where, 0, "ID3DXEffectCompiler: Index is required for state '%s'", Entry.State->Name);
                Ok = FALSE;
                continue;
            }
        }
        else
        {
            if (Entry.State->Count == 1)
            {
                Diag.Error(&Where, 0, "ID3DXEffectCompiler: State '%s' is not indexed", Entry.State->Name);
                Ok = FALSE;
                continue;
            }
            if (Assign.Index->Kind == HcFxValueNumber)
                Index = HcIsFloatBase(Assign.Index->Base) ? (UINT)Assign.Index->Number.Float : Assign.Index->Number.Uint;
            if (Entry.State->Count != HC_FX9_ANY_INDEX && Index >= Entry.State->Count)
            {
                Diag.Error(&Where, 0, "ID3DXEffectCompiler: Max index for effect state '%s' is %d", Entry.State->Name,
                           Entry.State->Count - 1);
                Ok = FALSE;
                continue;
            }
        }
        if (Sampler)
            Index = HC_FX9_SAMPLER_BLOCK_INDEX;
        else if (HC_FX9_CODE_CLASS(Entry.State->Code) == HC_FX9_CALL_SAMPLER || Entry.State->Code == 0)
        {
            if (Index >= 16 && Index != HC_FX9_SAMPLER_BLOCK_INDEX && Index < 257)
            {
                Diag.Error(&Where, 0, "ID3DXEffectCompiler: Invalid sampler index %d", Index);
                Ok = FALSE;
                continue;
            }
        }
        Entry.Index = Index;

        /* FILTER sets the three filters, MIPLODBIAS is MIPMAPLODBIAS */
        if (_stricmp(Entry.State->Name, "FILTER") == 0)
        {
            static const PCSTR Filters[] = { "MAGFILTER", "MINFILTER", "MIPFILTER" };

            for (PCSTR Filter : Filters)
            {
                HC_FX9_RESOLVED Part = Entry;

                Part.State = HcFx9FindState(Filter, Sampler, &Part.Number);
                Resolved.push_back(Part);
            }
            continue;
        }
        if (_stricmp(Entry.State->Name, "MIPLODBIAS") == 0)
            Entry.State = HcFx9FindState("MIPMAPLODBIAS", Sampler, &Entry.Number);
        Resolved.push_back(Entry);
    }
    if (!Ok)
        return FALSE;

    for (size_t Position = 0; Position < Resolved.size(); Position++)
    {
        const HC_FX9_RESOLVED& Entry = Resolved[Position];
        HC_FX9_RHS Rhs;
        BOOL Later = FALSE;
        UINT ValueAt;
        UINT TypeAt;

        /* A later assignment of the same state replaces this one */
        for (size_t Next = Position + 1; Next < Resolved.size(); Next++)
        {
            if (Resolved[Next].Number == Entry.Number && (Sampler || Resolved[Next].Index == Entry.Index))
                Later = TRUE;
        }
        if (Later)
            continue;

        if (!EvaluateRhs(Entry.State, Entry.Number, *Entry.Assign, Rhs))
        {
            Ok = FALSE;
            continue;
        }

        ValueAt = Offset();
        if (Rhs.Constant)
            Pool.insert(Pool.end(), Rhs.Values.begin(), Rhs.Values.end());
        else
        {
            HC_FX9_RECORD Record;

            if (HcFx9IsTexture(Rhs.Type) || Rhs.Type == HC_FX9_TYPE_PIXELSHADER || Rhs.Type == HC_FX9_TYPE_VERTEXSHADER)
            {
                if (Rhs.Type == HC_FX9_TYPE_PIXELSHADER || Rhs.Type == HC_FX9_TYPE_VERTEXSHADER)
                    Blocks++;
                Pool.push_back(NextObject++);
            }
            else if (HcFx9IsSampler(Rhs.Type))
                Pool.push_back(0);
            else
                Pool.resize(Pool.size() + Rhs.DimA * Rhs.DimB * (Rhs.Elements != 0 ? Rhs.Elements : 1), 0);

            Record.Where[0] = Where0;
            Record.Where[1] = Where1;
            Record.Where[2] = Where2;
            Record.Where[3] = *Count;
            Record.Kind = Rhs.Kind;
            Record.Job = Rhs.Job;
            Record.Value = Entry.Assign->Value;
            Record.Text = Rhs.Text;
            Record.Stage = Rhs.Stage;
            Record.Inline = TRUE;
            Record.Location = Entry.Assign->Location;
            PassRecords->push_back(Record);
        }

        TypeAt = Offset();
        Pool.push_back(Rhs.Type);
        Pool.push_back(Rhs.Class);
        Pool.push_back(0);
        Pool.push_back(0);
        Pool.push_back(Rhs.Elements);
        if (Rhs.Class != HC_FX9_CLASS_OBJECT)
        {
            Pool.push_back(Rhs.DimA);
            Pool.push_back(Rhs.DimB);
        }

        States.push_back(Entry.Number);
        States.push_back(Entry.Index);
        States.push_back(TypeAt);
        States.push_back(ValueAt);
        (*Count)++;
    }
    return Ok;
}

BOOL
HcFx9Builder::Initialize(VOID)
{
    HC_FX_SOURCE Empty;
    const HC_FX_SOURCE& Source = Program.Effect != nullptr ? *Program.Effect : Empty;
    struct HC_FX9_ENTRY
    {
        UINT Order;
        UINT Rank;
        HC_FX9_SOURCE_PARAM Param;
        const HC_FX_TECHNIQUE* Technique;
    };
    std::vector<HC_FX9_ENTRY> Entries;
    BOOL Ok = TRUE;

    for (const HC_VARIABLE* Variable : Program.Globals)
    {
        HC_FX9_ENTRY Entry = {};

        if ((Variable->Storage & (HC_STORE_STATIC | HC_STORE_GROUPSHARED)) != 0 || Variable->Kind != HcVarGlobal)
            continue;
        Entry.Order = Variable->Order;
        Entry.Rank = 1;
        Entry.Param.Name = Variable->Name;
        Entry.Param.Type = Variable->Type;
        Entry.Param.Variable = Variable;
        Entries.push_back(Entry);
    }

    for (const HC_FX_OBJECT_DECL& Decl : Source.Objects)
    {
        HC_FX9_ENTRY Entry = {};

        if (Decl.Object != HcFxObjectVertexShader && Decl.Object != HcFxObjectPixelShader)
            continue;
        Entry.Order = Decl.Order;
        Entry.Rank = 1;
        Entry.Param.Name = Decl.Name;
        Entry.Param.Shader = &Decl;
        Entries.push_back(Entry);
    }

    for (const HC_FX_GROUP& Group : Source.Groups)
    {
        for (const HC_FX_TECHNIQUE& Technique : Group.Techniques)
        {
            HC_FX9_ENTRY Entry = {};

            /* technique10 and technique11 are left to the later targets */
            if (Technique.Version != 9)
                continue;
            Entry.Order = Technique.Order;
            Entry.Rank = 0;
            Entry.Technique = &Technique;
            Entries.push_back(Entry);
        }
    }

    std::stable_sort(Entries.begin(), Entries.end(), [](const HC_FX9_ENTRY& A, const HC_FX9_ENTRY& B) {
        return A.Order != B.Order ? A.Order < B.Order : A.Rank < B.Rank;
    });

    for (HC_FX9_ENTRY& Entry : Entries)
    {
        if (Entry.Technique != nullptr)
        {
            if (!AddTechnique(*Entry.Technique))
                Ok = FALSE;
            continue;
        }

        if (Entry.Param.Shader != nullptr)
        {
            Entry.Param.Kind = Entry.Param.Shader->Object == HcFxObjectVertexShader ? HC_FX9_TYPE_VERTEXSHADER
                                                                                    : HC_FX9_TYPE_PIXELSHADER;
            Entry.Param.Elements = Entry.Param.Shader->Array ? Entry.Param.Shader->Count : 0;
        }
        else
        {
            Entry.Param.Leaf = HcFx9Leaf(Entry.Param.Type, &Entry.Param.Elements);
            Entry.Param.Kind = HcFx9TypeOf(Entry.Param.Leaf);
        }
        Known.push_back(Entry.Param);
        if (!AddParameter(Entry.Param))
            Ok = FALSE;
    }
    return Ok;
}

/* Finds the entry point and compiles it for the profile a compile value names */
BOOL
HcFx9Builder::CompileShader(
    _In_ const HC_FX_VALUE* Value,
    _In_ UINT TableFlags,
    _In_ CHAR Stage,
    _Out_ std::vector<BYTE>& Code)
{
    HC_TARGET Target;
    HC_FUNCTION* Entry = nullptr;
    ID3DBlob* Blob = nullptr;
    std::map<const HC_VARIABLE*, std::vector<HC_SCALAR>> Uniforms;
    size_t Arg = 0;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Stage);
    Code.clear();
    if (Value->Kind != HcFxValueCompile)
        return FALSE;

    if (!HcParseShaderTarget(Value->Name.c_str(), &Target) || Target.LegacyMajor == 0)
    {
        Diag.Error(&Value->Location, 3041, "unsupported compiler target '%s'", Value->Name.c_str());
        return FALSE;
    }

    for (HC_FUNCTION* Function : Program.Functions)
    {
        size_t Uniform = 0;

        if (Function->Name != Value->Entry || !Function->Defined)
            continue;
        for (const HC_VARIABLE* Parameter : Function->Parameters)
            Uniform += (Parameter->Storage & HC_STORE_UNIFORM) != 0;
        if (Uniform == Value->CallArgs.size())
        {
            Entry = Function;
            break;
        }
    }
    if (Entry == nullptr)
    {
        Diag.Error(&Value->Location, 3013, "'%s': no matching %u parameter function", Value->Entry.c_str(),
                   (UINT)Value->CallArgs.size());
        return FALSE;
    }

    for (const HC_VARIABLE* Parameter : Entry->Parameters)
    {
        std::vector<HC_SCALAR> Values;
        UINT Count = HcComponentCount(Parameter->Type);

        if ((Parameter->Storage & HC_STORE_UNIFORM) == 0)
            continue;
        if (!Value->ArgConstant[Arg])
        {
            Diag.Error(&Value->CallArgs[Arg]->Location, 3011, "value cannot be used as a uniform input");
            return FALSE;
        }
        for (UINT Index = 0; Index < Count; Index++)
        {
            const std::vector<HC_SCALAR>& Given = Value->ArgValues[Arg];
            HC_SCALAR In = Given.empty() ? HC_SCALAR() : Given[Given.size() == 1 ? 0 : std::min<size_t>(Index, Given.size() - 1)];
            HC_BASE From = Value->CallArgs[Arg]->Type != nullptr ? Value->CallArgs[Arg]->Type->Base : HcBaseFloat;
            HC_BASE To = HcFxElementType(Parameter->Type)->Base;
            HC_SCALAR Out;

            if (HcIsFloatBase(To))
                Out.Float = HcIsFloatBase(From) ? In.Float : From == HcBaseUint ? (float)In.Uint : (float)In.Int;
            else if (To == HcBaseBool)
                Out.Uint = (HcIsFloatBase(From) ? In.Float != 0.0f : In.Uint != 0) ? 1 : 0;
            else
                Out.Int = HcIsFloatBase(From) ? (INT)In.Float : In.Int;
            Values.push_back(Out);
        }
        Uniforms[Parameter] = Values;
        Arg++;
    }

    Target.Flags1 = Flags1;
    Target.Flags2 = 0;
    Target.Uniforms = &Uniforms;
    Target.LegacyTableFlags = TableFlags;
    hr = HcBuildShader(Pp, Program, Entry, Target, Diag, &Blob);
    if (FAILED(hr))
        return FALSE;

    Code.assign((const BYTE*)Blob->GetBufferPointer(), (const BYTE*)Blob->GetBufferPointer() + Blob->GetBufferSize());
    Blob->Release();
    return TRUE;
}

BOOL
HcFx9Builder::CompileExpression(
    _In_ const HC_FX_VALUE* Value,
    _In_ UINT TableFlags,
    _Out_ std::vector<BYTE>& Code)
{
    std::vector<HC_FX9_EXPR_INPUT> Inputs;
    UINT Components;

    for (const HC_FX9_SOURCE_PARAM& Param : Known)
    {
        HC_FX9_EXPR_INPUT Input;

        if (Param.Variable == nullptr)
            continue;
        Input.Name = Param.Name;
        Input.Type = Param.Type;
        if (Param.Variable->HasDefault)
            Input.Default = Param.Variable->Constant;
        Inputs.push_back(Input);
    }
    return HcFx9CompileExpression(Value, Inputs, TableFlags, Diag, Code, &Components);
}

BOOL
HcFx9Builder::CompileRecord(
    _Inout_ HC_FX9_RECORD& Record)
{
    switch (Record.Job)
    {
        case HcFx9JobString:
            Record.Data.assign(Record.Text.begin(), Record.Text.end());
            Record.Data.push_back(0);
            return TRUE;

        case HcFx9JobName:
            Record.Data.assign(Record.Text.begin(), Record.Text.end());
            Record.Data.push_back(0);
            return TRUE;

        case HcFx9JobShader:
            if (Record.Value->Kind == HcFxValueName && (Record.Value->Name == "NULL" || Record.Value->Name == "null"))
                return TRUE;
            if (Record.Value->Kind == HcFxValueNumber && Record.Value->Number.Uint == 0)
                return TRUE;
            if (!CompileShader(Record.Value, Record.Inline ? Flags1 | HC_FX9_INLINE_TABLE_FLAG : Flags1, Record.Stage,
                               Record.Data))
            {
                Diag.Error(&Record.Location, 0,
                           Record.Inline ? "ID3DXEffectCompiler::CompileEffect: There was an error compiling expression"
                                         : "ID3DXEffectCompiler::CompileEffect: There was an error compiling HLL shader parameter");
                return FALSE;
            }
            return TRUE;

        case HcFx9JobExpression:
            if (!CompileExpression(Record.Value, Flags1 | D3DCOMPILE_NO_PRESHADER | HC_FX9_INLINE_TABLE_FLAG, Record.Data))
            {
                Diag.Error(&Record.Location, 0, "ID3DXEffectCompiler::CompileEffect: There was an error compiling expression");
                return FALSE;
            }
            return TRUE;

        case HcFx9JobIndexed:
        {
            std::vector<BYTE> Code;
            UINT Padded = ((UINT)Record.Text.size() + 4) & ~3u;

            if (!CompileExpression(Record.Value->Args[0], Flags1 | D3DCOMPILE_NO_PRESHADER, Code))
            {
                Diag.Error(&Record.Location, 0, "ID3DXEffectCompiler::CompileEffect: There was an error compiling expression");
                return FALSE;
            }
            Record.Data.assign(4 + Padded, 0);
            memcpy(Record.Data.data(), &Padded, sizeof(Padded));
            memcpy(Record.Data.data() + 4, Record.Text.c_str(), Record.Text.size());
            Record.Data.insert(Record.Data.end(), Code.begin(), Code.end());
            return TRUE;
        }

        default:
            return TRUE;
    }
}

/* Objects in the order the reference walks its prepended lists, then the assignments newest first */
BOOL
HcFx9Builder::Compile(VOID)
{
    for (size_t Index = ParamOwners.size(); Index-- > 0;)
    {
        HC_FX9_OWNER& Owner = ParamOwners[Index];

        for (HC_FX9_RECORD& Record : Owner.Own)
        {
            if (!CompileRecord(Record))
                return FALSE;
        }
        for (size_t Annotation = Owner.Annotations.size(); Annotation-- > 0;)
        {
            for (HC_FX9_RECORD& Record : Owner.Annotations[Annotation])
                CompileRecord(Record);
        }
    }
    for (size_t Index = TechniqueOwners.size(); Index-- > 0;)
    {
        HC_FX9_OWNER& Owner = TechniqueOwners[Index];

        for (size_t Annotation = Owner.Annotations.size(); Annotation-- > 0;)
        {
            for (HC_FX9_RECORD& Record : Owner.Annotations[Annotation])
                CompileRecord(Record);
        }
        for (size_t Pass = Owner.Passes.size(); Pass-- > 0;)
        {
            for (size_t Annotation = Owner.Passes[Pass].size(); Annotation-- > 0;)
            {
                for (HC_FX9_RECORD& Record : Owner.Passes[Pass][Annotation])
                    CompileRecord(Record);
            }
        }
    }
    for (size_t Index = Assigns.size(); Index-- > 0;)
    {
        if (!CompileRecord(Assigns[Index]))
            return FALSE;
    }
    return TRUE;
}

static VOID
HcFx9PutRecord(
    _Inout_ std::vector<UINT>& Out,
    _In_ const std::vector<BYTE>& Data)
{
    size_t Start;

    Out.push_back((UINT)Data.size());
    Start = Out.size();
    Out.resize(Start + (Data.size() + 3) / 4, 0);
    if (!Data.empty())
        memcpy(&Out[Start], Data.data(), Data.size());
}

HRESULT
HcFx9Builder::Write(
    _Outptr_ ID3DBlob** Blob)
{
    std::vector<UINT> Out;
    std::vector<UINT> Objects;
    std::vector<UINT> Records;
    UINT ObjectCount = 0;
    auto PutObjects = [&](const HC_FX9_RECORDS& List) {
        for (const HC_FX9_RECORD& Record : List)
        {
            Objects.push_back(Record.Id);
            HcFx9PutRecord(Objects, Record.Data);
            ObjectCount++;
        }
    };

    for (size_t Index = ParamOwners.size(); Index-- > 0;)
    {
        PutObjects(ParamOwners[Index].Own);
        for (size_t Annotation = ParamOwners[Index].Annotations.size(); Annotation-- > 0;)
            PutObjects(ParamOwners[Index].Annotations[Annotation]);
    }
    for (size_t Index = TechniqueOwners.size(); Index-- > 0;)
    {
        const HC_FX9_OWNER& Owner = TechniqueOwners[Index];

        for (size_t Annotation = Owner.Annotations.size(); Annotation-- > 0;)
            PutObjects(Owner.Annotations[Annotation]);
        for (size_t Pass = Owner.Passes.size(); Pass-- > 0;)
        {
            for (size_t Annotation = Owner.Passes[Pass].size(); Annotation-- > 0;)
                PutObjects(Owner.Passes[Pass][Annotation]);
        }
    }
    for (size_t Index = Assigns.size(); Index-- > 0;)
    {
        const HC_FX9_RECORD& Record = Assigns[Index];

        Records.insert(Records.end(), Record.Where, Record.Where + 4);
        Records.push_back(Record.Kind);
        HcFx9PutRecord(Records, Record.Data);
    }

    Out.push_back(HC_FX9_TAG);
    Out.push_back((UINT)Pool.size() * 4);
    Out.insert(Out.end(), Pool.begin(), Pool.end());
    Out.push_back(Parameters);
    Out.push_back(Techniques);
    Out.push_back(Blocks);
    Out.push_back(NextObject);
    Out.insert(Out.end(), ParamRecords.begin(), ParamRecords.end());
    Out.insert(Out.end(), TechniqueRecords.begin(), TechniqueRecords.end());
    Out.push_back(ObjectCount);
    Out.push_back((UINT)Assigns.size());
    Out.insert(Out.end(), Objects.begin(), Objects.end());
    Out.insert(Out.end(), Records.begin(), Records.end());

    return HcCreateBlobFrom(Out.data(), Out.size() * sizeof(UINT), Blob);
}

HRESULT
HcCompileEffect9(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_z_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _In_ UINT Flags1,
    _Out_opt_ ID3DBlob** ppCode,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HcDiagnostics Diag;
    HcPreprocessor Pp(Diag);
    HC_PREPROCESS_INPUT Input;
    HcProgram Program;
    ID3DBlob* Blob = nullptr;
    std::string SourceName = HcCompileSourceName(pSrcData, pSourceName);
    HRESULT hr;

    HcSetLegacyLayout(TRUE);
    Input.Source = pSrcData;
    Input.SourceSize = SrcDataSize;
    Input.SourceName = SourceName.c_str();
    Input.Defines = pDefines;
    Input.Include = pInclude;
    Input.Flags1 = Flags1;

    Program.Options.Flags1 = Flags1;
    Program.Options.Major = 4;
    Program.Options.Minor = 0;
    Program.Options.Stage = 'e';
    Program.Options.LegacyMajor = 2;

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
        HcFx9Builder Builder(Diag, Pp, Program, Flags1);

        /* The reference warns once the source parsed */
        Diag.Warning(nullptr, 4717, "Effects deprecated for D3DCompiler_47");
        if (!Builder.Initialize())
        {
            Diag.Error(nullptr, 0, "ID3DXEffectCompiler: There was an error initializing the compiler");
            hr = E_FAIL;
        }
        else if (Builder.Techniques == 0)
        {
            Diag.Error(nullptr, 0, "ID3DXEffectCompiler: There were no techniques");
            Diag.Error(nullptr, 0, "ID3DXEffectCompiler: Compilation failed");
            hr = E_FAIL;
        }
        else if (!Builder.Compile())
        {
            Diag.Error(nullptr, 0, "ID3DXEffectCompiler: Compilation failed");
            hr = E_FAIL;
        }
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
    HcSetLegacyLayout(FALSE);
    return hr;
}
