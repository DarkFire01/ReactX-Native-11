/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL type table and layout rules
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "hlsl.hpp"

HcProgram::HcProgram(VOID)
{
    HC_TYPE Type;

    Type.Shape = HcShapeVoid;
    Void = Intern(Type);
    Type.Shape = HcShapeString;
    Type.Base = HcBaseString;
    String = Intern(Type);
}

static BOOL
HcTypeKeyEqual(
    _In_ const HC_TYPE& Left,
    _In_ const HC_TYPE& Right)
{
    return Left.Shape == Right.Shape && Left.Base == Right.Base && Left.Rows == Right.Rows &&
           Left.Columns == Right.Columns && Left.Modifiers == Right.Modifiers && Left.Element == Right.Element &&
           Left.Count == Right.Count && Left.Struct == Right.Struct && Left.Object == Right.Object &&
           Left.Inner == Right.Inner && Left.Samples == Right.Samples && Left.Alias == Right.Alias;
}

const HC_TYPE*
HcProgram::Intern(
    _In_ const HC_TYPE& Type)
{
    for (const HC_TYPE& Known : Types)
    {
        if (HcTypeKeyEqual(Known, Type))
            return &Known;
    }

    Types.push_back(Type);
    return &Types.back();
}

const HC_TYPE*
HcProgram::Scalar(
    _In_ HC_BASE Base)
{
    HC_TYPE Type;

    Type.Shape = HcShapeScalar;
    Type.Base = Base;
    return Intern(Type);
}

const HC_TYPE*
HcProgram::Vector(
    _In_ HC_BASE Base,
    _In_ UINT Columns)
{
    HC_TYPE Type;

    Type.Shape = HcShapeVector;
    Type.Base = Base;
    Type.Columns = Columns;
    return Intern(Type);
}

const HC_TYPE*
HcProgram::Matrix(
    _In_ HC_BASE Base,
    _In_ UINT Rows,
    _In_ UINT Columns,
    _In_ UINT Modifiers)
{
    HC_TYPE Type;

    Type.Shape = HcShapeMatrix;
    Type.Base = Base;
    Type.Rows = Rows;
    Type.Columns = Columns;
    Type.Modifiers = Modifiers & (HC_TYPE_ROW_MAJOR | HC_TYPE_COLUMN_MAJOR);
    return Intern(Type);
}

const HC_TYPE*
HcProgram::Array(
    _In_ const HC_TYPE* Element,
    _In_ UINT Count)
{
    HC_TYPE Type;

    Type.Shape = HcShapeArray;
    Type.Element = Element;
    Type.Count = Count;
    Type.Base = Element->Base;
    return Intern(Type);
}

const HC_TYPE*
HcProgram::StructType(
    _In_ HC_STRUCT* Struct)
{
    HC_TYPE Type;

    Type.Shape = HcShapeStruct;
    Type.Struct = Struct;
    return Intern(Type);
}

const HC_TYPE*
HcProgram::ObjectType(
    _In_ HC_OBJECT Object,
    _In_opt_ const HC_TYPE* Inner,
    _In_ UINT Samples)
{
    HC_TYPE Type;

    Type.Shape = HcShapeObject;
    Type.Object = Object;
    Type.Inner = Inner;
    Type.Samples = Samples;
    return Intern(Type);
}

const HC_TYPE*
HcProgram::WithModifiers(
    _In_ const HC_TYPE* Type,
    _In_ UINT Modifiers)
{
    HC_TYPE Copy = *Type;

    if (Type->Shape == HcShapeArray)
    {
        Copy.Element = WithModifiers(Type->Element, Modifiers);
        return Intern(Copy);
    }

    if (Type->Shape != HcShapeMatrix)
        return Type;

    Copy.Modifiers = Modifiers & (HC_TYPE_ROW_MAJOR | HC_TYPE_COLUMN_MAJOR);
    return Intern(Copy);
}

const HC_TYPE*
HcProgram::WithAlias(
    _In_ const HC_TYPE* Type,
    _In_ const std::string& Alias)
{
    HC_TYPE Copy = *Type;

    Copy.Alias = Keep(Alias);
    return Intern(Copy);
}

const HC_TYPE*
HcProgram::WithBase(
    _In_ const HC_TYPE* Type,
    _In_ HC_BASE Base)
{
    switch (Type->Shape)
    {
        case HcShapeScalar:
            return Scalar(Base);
        case HcShapeVector:
            return Vector(Base, Type->Columns);
        case HcShapeMatrix:
            return Matrix(Base, Type->Rows, Type->Columns, Type->Modifiers);
        case HcShapeArray:
            return Array(WithBase(Type->Element, Base), Type->Count);
        default:
            return Type;
    }
}

HC_EXPR*
HcProgram::NewExpr(
    _In_ HC_EXPR_KIND Kind,
    _In_ const HC_LOCATION& Location)
{
    Exprs.emplace_back();
    Exprs.back().Kind = Kind;
    Exprs.back().Location = Location;
    return &Exprs.back();
}

HC_STMT*
HcProgram::NewStmt(
    _In_ HC_STMT_KIND Kind,
    _In_ const HC_LOCATION& Location)
{
    Stmts.emplace_back();
    Stmts.back().Kind = Kind;
    Stmts.back().Location = Location;
    return &Stmts.back();
}

HC_VARIABLE*
HcProgram::NewVariable(VOID)
{
    Variables.emplace_back();
    return &Variables.back();
}

HC_FUNCTION*
HcProgram::NewFunction(VOID)
{
    FunctionStore.emplace_back();
    return &FunctionStore.back();
}

HC_STRUCT*
HcProgram::NewStruct(VOID)
{
    Structs.emplace_back();
    return &Structs.back();
}

HC_BUFFER*
HcProgram::NewBuffer(VOID)
{
    BufferStore.emplace_back();
    return &BufferStore.back();
}

const std::string*
HcProgram::Keep(
    _In_ const std::string& Text)
{
    Strings.push_back(Text);
    return &Strings.back();
}

BOOL
HcIsFloatBase(
    _In_ HC_BASE Base)
{
    return Base == HcBaseHalf || Base == HcBaseFloat || Base == HcBaseDouble || Base == HcBaseMin16Float ||
           Base == HcBaseMin10Float;
}

BOOL
HcIsIntBase(
    _In_ HC_BASE Base)
{
    return Base == HcBaseInt || Base == HcBaseUint || Base == HcBaseMin16Int || Base == HcBaseMin12Int ||
           Base == HcBaseMin16Uint;
}

BOOL
HcIsSignedBase(
    _In_ HC_BASE Base)
{
    return Base == HcBaseInt || Base == HcBaseMin16Int || Base == HcBaseMin12Int;
}

BOOL
HcIsNumeric(
    _In_ const HC_TYPE* Type)
{
    return Type->Shape == HcShapeScalar || Type->Shape == HcShapeVector || Type->Shape == HcShapeMatrix;
}

UINT
HcComponentCount(
    _In_ const HC_TYPE* Type)
{
    UINT Count = 0;

    switch (Type->Shape)
    {
        case HcShapeScalar:
        case HcShapeObject:
        case HcShapeString:
            return 1;
        case HcShapeVector:
            return Type->Columns;
        case HcShapeMatrix:
            return Type->Rows * Type->Columns;
        case HcShapeArray:
            return Type->Count * HcComponentCount(Type->Element);
        case HcShapeStruct:
            for (const HC_FIELD& Field : Type->Struct->Fields)
                Count += HcComponentCount(Field.Type);
            return Count;
        default:
            return 0;
    }
}

BOOL
HcSameType(
    _In_ const HC_TYPE* Left,
    _In_ const HC_TYPE* Right)
{
    if (Left == Right)
        return TRUE;
    if (Left->Shape != Right->Shape)
        return FALSE;

    switch (Left->Shape)
    {
        case HcShapeScalar:
        case HcShapeVector:
            return Left->Base == Right->Base && Left->Columns == Right->Columns;
        case HcShapeMatrix:
            return Left->Base == Right->Base && Left->Rows == Right->Rows && Left->Columns == Right->Columns;
        case HcShapeArray:
            return Left->Count == Right->Count && HcSameType(Left->Element, Right->Element);
        case HcShapeStruct:
            return Left->Struct == Right->Struct;
        case HcShapeObject:
            return Left->Object == Right->Object && Left->Samples == Right->Samples &&
                   ((Left->Inner == nullptr && Right->Inner == nullptr) ||
                    (Left->Inner != nullptr && Right->Inner != nullptr && HcSameType(Left->Inner, Right->Inner)));
        default:
            return TRUE;
    }
}

PCSTR
HcBaseName(
    _In_ HC_BASE Base)
{
    switch (Base)
    {
        case HcBaseBool:
            return "bool";
        case HcBaseInt:
            return "int";
        case HcBaseUint:
            return "uint";
        case HcBaseHalf:
            return "half";
        case HcBaseFloat:
            return "float";
        case HcBaseDouble:
            return "double";
        case HcBaseMin16Float:
            return "min16float";
        case HcBaseMin10Float:
            return "min10float";
        case HcBaseMin16Int:
            return "min16int";
        case HcBaseMin12Int:
            return "min12int";
        case HcBaseMin16Uint:
            return "min16uint";
        case HcBaseString:
            return "string";
        default:
            return "void";
    }
}

PCSTR
HcObjectName(
    _In_ HC_OBJECT Object)
{
    static const PCSTR Names[] = {
        "",
        "SamplerState",
        "SamplerComparisonState",
        "sampler1D",
        "sampler2D",
        "sampler3D",
        "samplerCUBE",
        "texture",
        "Texture1D",
        "Texture1DArray",
        "Texture2D",
        "Texture2DArray",
        "Texture2DMS",
        "Texture2DMSArray",
        "Texture3D",
        "TextureCube",
        "TextureCubeArray",
        "Buffer",
        "StructuredBuffer",
        "ByteAddressBuffer",
        "RWTexture1D",
        "RWTexture1DArray",
        "RWTexture2D",
        "RWTexture2DArray",
        "RWTexture3D",
        "RWBuffer",
        "RWStructuredBuffer",
        "RWByteAddressBuffer",
        "AppendStructuredBuffer",
        "ConsumeStructuredBuffer",
        "InputPatch",
        "OutputPatch",
        "PointStream",
        "LineStream",
        "TriangleStream",
    };

    if ((UINT)Object < ARRAYSIZE(Names))
        return Names[Object];
    return "";
}

std::string
HcTypeName(
    _In_ const HC_TYPE* Type)
{
    std::string Name;

    if (Type->Alias != nullptr)
        return *Type->Alias;

    switch (Type->Shape)
    {
        case HcShapeVoid:
            return "void";
        case HcShapeString:
            return "string";
        case HcShapeScalar:
            return HcBaseName(Type->Base);
        case HcShapeVector:
            return HcFormat("%s%u", HcBaseName(Type->Base), Type->Columns);
        case HcShapeMatrix:
            return HcFormat("%s%ux%u", HcBaseName(Type->Base), Type->Rows, Type->Columns);
        case HcShapeArray:
            return HcFormat("%s[%u]", HcTypeName(Type->Element).c_str(), Type->Count);
        case HcShapeStruct:
            return Type->Struct->Name.empty() ? std::string("struct") : Type->Struct->Name;
        case HcShapeObject:
            Name = HcObjectName(Type->Object);
            if (Type->Inner != nullptr)
            {
                Name += "<" + HcTypeName(Type->Inner);
                if (Type->Samples != 0)
                    Name += HcFormat(",%u", Type->Samples);
                Name += ">";
            }
            return Name;
        default:
            return "";
    }
}

BOOL
HcIsRowMajor(
    _In_ const HC_TYPE* Type)
{
    return (Type->Modifiers & HC_TYPE_ROW_MAJOR) != 0;
}

static thread_local BOOL HcLegacyLayout = FALSE;

VOID
HcSetLegacyLayout(
    _In_ BOOL Legacy)
{
    HcLegacyLayout = Legacy;
}

BOOL
HcBufferStartsRegister(
    _In_ const HC_TYPE* Type)
{
    if (HcLegacyLayout)
        return TRUE;
    if (Type->Shape == HcShapeMatrix)
        return (HcIsRowMajor(Type) ? Type->Rows : Type->Columns) > 1;
    return Type->Shape == HcShapeArray || Type->Shape == HcShapeStruct;
}

/* Bytes between rows (row major) or columns of a matrix in a constant buffer */
static UINT
HcMatrixStride(
    _In_ const HC_TYPE* Type)
{
    UINT Element = Type->Base == HcBaseDouble ? 8 : 4;
    UINT Line = (HcIsRowMajor(Type) ? Type->Columns : Type->Rows) * Element;

    return (Line + 15) & ~15u;
}

UINT
HcBufferPlace(
    _In_ const HC_TYPE* Type,
    _In_ UINT Offset)
{
    UINT Size = HcBufferSize(Type);

    if (HcBufferStartsRegister(Type))
        return (Offset + 15) & ~15u;
    if (Type->Base == HcBaseDouble)
        Offset = (Offset + 7) & ~7u;
    if ((Offset & 15) + Size > 16)
        Offset = (Offset + 15) & ~15u;
    return Offset;
}

UINT
HcBufferSize(
    _In_ const HC_TYPE* Type)
{
    UINT Size;
    UINT Offset;
    UINT Element = Type->Base == HcBaseDouble ? 8 : 4;

    switch (Type->Shape)
    {
        case HcShapeScalar:
            return Element;
        case HcShapeVector:
            return Type->Columns * Element;
        case HcShapeMatrix:
            if (HcIsRowMajor(Type))
                return (Type->Rows - 1) * HcMatrixStride(Type) + Type->Columns * Element;
            return (Type->Columns - 1) * HcMatrixStride(Type) + Type->Rows * Element;
        case HcShapeArray:
            Size = HcBufferSize(Type->Element);
            return (Type->Count - 1) * ((Size + 15) & ~15u) + Size;
        case HcShapeStruct:
            Offset = 0;
            for (const HC_FIELD& Field : Type->Struct->Fields)
                Offset = HcBufferPlace(Field.Type, Offset) + HcBufferSize(Field.Type);
            return Offset;
        default:
            return 0;
    }
}

UINT
HcBufferComponentOffset(
    _In_ const HC_TYPE* Type,
    _In_ UINT Index)
{
    UINT Offset;
    UINT Row;
    UINT Column;
    UINT ElementCount;
    UINT ElementSize;

    switch (Type->Shape)
    {
        case HcShapeScalar:
            return 0;
        case HcShapeVector:
            return Index * (Type->Base == HcBaseDouble ? 8 : 4);
        case HcShapeMatrix:
            Row = Index / Type->Columns;
            Column = Index % Type->Columns;
            if (HcIsRowMajor(Type))
                return Row * HcMatrixStride(Type) + Column * (Type->Base == HcBaseDouble ? 8 : 4);
            return Column * HcMatrixStride(Type) + Row * (Type->Base == HcBaseDouble ? 8 : 4);
        case HcShapeArray:
            ElementCount = HcComponentCount(Type->Element);
            ElementSize = (HcBufferSize(Type->Element) + 15) & ~15u;
            return (Index / ElementCount) * ElementSize + HcBufferComponentOffset(Type->Element, Index % ElementCount);
        case HcShapeStruct:
            Offset = 0;
            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                UINT FieldSize = HcBufferSize(Field.Type);
                UINT FieldCount = HcComponentCount(Field.Type);

                Offset = HcBufferPlace(Field.Type, Offset);
                if (Index < FieldCount)
                    return Offset + HcBufferComponentOffset(Field.Type, Index);
                Index -= FieldCount;
                Offset += FieldSize;
            }
            return Offset;
        default:
            return 0;
    }
}

HC_BASE
HcComponentBase(
    _In_ const HC_TYPE* Type,
    _In_ UINT Index)
{
    UINT ElementCount;

    switch (Type->Shape)
    {
        case HcShapeArray:
            ElementCount = HcComponentCount(Type->Element);
            return HcComponentBase(Type->Element, Index % ElementCount);
        case HcShapeStruct:
            for (const HC_FIELD& Field : Type->Struct->Fields)
            {
                UINT FieldCount = HcComponentCount(Field.Type);

                if (Index < FieldCount)
                    return HcComponentBase(Field.Type, Index);
                Index -= FieldCount;
            }
            return HcBaseVoid;
        default:
            return Type->Base;
    }
}

UINT
HcObjectCoordinates(
    _In_ HC_OBJECT Object)
{
    switch (Object)
    {
        case HcObjectTexture1D:
        case HcObjectRWTexture1D:
        case HcObjectBuffer:
        case HcObjectRWBuffer:
        case HcObjectSampler1D:
            return 1;
        case HcObjectTexture1DArray:
        case HcObjectRWTexture1DArray:
        case HcObjectTexture2D:
        case HcObjectRWTexture2D:
        case HcObjectTexture2DMS:
        case HcObjectSampler2D:
            return 2;
        case HcObjectTexture2DArray:
        case HcObjectRWTexture2DArray:
        case HcObjectTexture2DMSArray:
        case HcObjectTexture3D:
        case HcObjectRWTexture3D:
        case HcObjectTextureCube:
        case HcObjectSampler3D:
        case HcObjectSamplerCube:
            return 3;
        case HcObjectTextureCubeArray:
            return 4;
        default:
            return 1;
    }
}

BOOL
HcIsTextureObject(
    _In_ HC_OBJECT Object)
{
    return Object >= HcObjectTexture1D && Object <= HcObjectTextureCubeArray;
}

BOOL
HcIsWritableObject(
    _In_ HC_OBJECT Object)
{
    return Object >= HcObjectRWTexture1D && Object <= HcObjectConsumeStructuredBuffer;
}

BOOL
HcIsSamplerObject(
    _In_ HC_OBJECT Object)
{
    return Object >= HcObjectSampler && Object <= HcObjectSamplerCube;
}
