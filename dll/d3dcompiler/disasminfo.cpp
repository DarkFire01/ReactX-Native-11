/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reflection data gathered for the disassembly header
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"

#define HC_RD11_MAGIC HC_FOURCC('R', 'D', '1', '1')
#define HC_RD11_MAGIC_51 0x25441313u

/* Strides of the resource definition tables, either from the RD11 header or the defaults */
struct HC_RDEF_LAYOUT
{
    UINT Header[7];
    UINT BufferStride;
    UINT BindingStride;
    UINT VariableStride;
    UINT TypeStride;
    UINT MemberStride;
};

/* Bounds of the container that string and table references must stay inside */
struct HC_REF_SPAN
{
    const BYTE* Base;
    const BYTE* End;
};

static BOOL
HcReadString(
    _In_ const BYTE* Base,
    _In_ UINT Offset,
    _In_ const BYTE* End,
    _Out_ const char** Text)
{
    const BYTE* Cursor = Base + Offset;

    *Text = nullptr;
    if (Cursor < Base || Cursor >= End)
        return FALSE;

    for (const BYTE* Scan = Cursor; *Scan != 0; Scan++)
    {
        if (Scan + 1 >= End)
            return FALSE;
    }

    *Text = reinterpret_cast<const char*>(Cursor);
    return TRUE;
}

/* TRUE when [Start, Start + Length) is a non empty, non wrapping range that ends inside the span */
static BOOL
HcRangeInside(
    _In_ const BYTE* Start,
    _In_ UINT64 Length,
    _In_ const BYTE* End)
{
    UINT_PTR First = (UINT_PTR)Start;
    UINT_PTR Last = First + (UINT_PTR)Length;

    return Last >= First && Last <= (UINT_PTR)End;
}

/* Rejects tables whose last entry would start past the end, before anything is allocated for them */
static BOOL
HcTableFits(
    _In_ const BYTE* Table,
    _In_ UINT Stride,
    _In_ UINT Count,
    _In_ const BYTE* End)
{
    if (Stride == 0)
        return Count <= 0x10000;

    return (UINT_PTR)Table + (UINT64)Stride * (Count - 1) < (UINT_PTR)End && Table < End;
}

static HRESULT
HcReadType(
    _In_ const HC_RDEF_LAYOUT* Layout,
    _In_ const HC_REF_SPAN* Span,
    _In_ const BYTE* Entry,
    _Out_ HC_RDEF_TYPE* Type)
{
    const BYTE* Base = Span->Base;
    UINT Word[9] = {};

    Type->Name = nullptr;
    Type->Offset = 0;
    if (Entry <= Base || Entry >= Span->End)
        return E_FAIL;
    if (Entry + Layout->TypeStride <= Entry || Entry + Layout->TypeStride > Span->End)
        return E_FAIL;

    memcpy(Word, Entry, std::min<UINT>(Layout->TypeStride, sizeof(Word)));
    Type->Class = HcReadUshort(Entry);
    Type->Type = HcReadUshort(Entry + 2);
    Type->Rows = HcReadUshort(Entry + 4);
    Type->Columns = HcReadUshort(Entry + 6);
    Type->Elements = HcReadUshort(Entry + 8);
    Type->MemberCount = HcReadUshort(Entry + 10);

    if (Type->MemberCount != 0)
    {
        const BYTE* Members = Base + Word[3];

        if (Members > Span->End)
            return E_FAIL;
        if (!HcRangeInside(Members, (UINT64)Layout->MemberStride * Type->MemberCount, Span->End))
            return E_FAIL;

        Type->Members.resize(Type->MemberCount);
        Type->MemberNames.resize(Type->MemberCount);
        for (UINT Index = 0; Index < Type->MemberCount; Index++)
        {
            const BYTE* Member = Members + Layout->MemberStride * Index;
            HRESULT hr;

            if (!HcReadString(Base, HcReadUint(Member), Span->End, &Type->MemberNames[Index]))
                return E_FAIL;

            hr = HcReadType(Layout, Span, Base + HcReadUint(Member + 4), &Type->Members[Index]);
            if (FAILED(hr))
                return hr;

            Type->Members[Index].Offset = HcReadUint(Member + 8);
        }
    }

    if (Layout->TypeStride < 0x24)
        return S_OK;

    /* Sub type, base class and interfaces only need to be well formed */
    for (UINT Slot = 4; Slot <= 5; Slot++)
    {
        if (Word[Slot] != 0)
        {
            HC_RDEF_TYPE Linked = {};
            HRESULT hr = HcReadType(Layout, Span, Base + Word[Slot], &Linked);

            if (FAILED(hr))
                return hr;
        }
    }

    for (UINT Index = 0; Index < Word[6]; Index++)
    {
        HC_RDEF_TYPE Linked = {};
        const BYTE* Slot = Base + Word[7] + 4 * Index;
        HRESULT hr;

        if (!HcRangeInside(Slot, 4, Span->End))
            return E_FAIL;

        hr = HcReadType(Layout, Span, Base + HcReadUint(Slot), &Linked);
        if (FAILED(hr))
            return hr;
    }

    if (Word[8] != 0 && !HcReadString(Base, Word[8], Span->End, &Type->Name))
        return E_FAIL;

    return S_OK;
}

static HRESULT
HcReadVariable(
    _In_ const HC_RDEF_LAYOUT* Layout,
    _In_ const HC_REF_SPAN* Span,
    _In_ const BYTE* Entry,
    _Out_ HC_RDEF_VARIABLE* Variable)
{
    const BYTE* Base = Span->Base;
    UINT DefaultOffset;

    if (Entry <= Base || Entry >= Span->End)
        return E_FAIL;
    if (Entry + Layout->VariableStride <= Entry || Entry + Layout->VariableStride > Span->End)
        return E_FAIL;
    if (!HcReadString(Base, HcReadUint(Entry), Span->End, &Variable->Name))
        return E_FAIL;

    Variable->StartOffset = HcReadUint(Entry + 4);
    Variable->Size = HcReadUint(Entry + 8);
    Variable->Flags = HcReadUint(Entry + 12) & 0xF;
    Variable->DefaultValue = nullptr;

    DefaultOffset = HcReadUint(Entry + 20);
    if (Variable->Size != 0 && DefaultOffset != 0)
    {
        const BYTE* Value = Base + DefaultOffset;

        if (Value <= Base || !HcRangeInside(Value, Variable->Size, Span->End) || Value + Variable->Size == Value)
            return E_FAIL;

        Variable->DefaultValue = Value;
    }

    if (Layout->VariableStride >= 0x28)
    {
        Variable->StartTexture = HcReadUint(Entry + 24);
        Variable->TextureSize = HcReadUint(Entry + 28);
        Variable->StartSampler = HcReadUint(Entry + 32);
        Variable->SamplerSize = HcReadUint(Entry + 36);
    }
    else
    {
        Variable->StartTexture = MAXUINT;
        Variable->TextureSize = 0;
        Variable->StartSampler = MAXUINT;
        Variable->SamplerSize = 0;
    }

    return HcReadType(Layout, Span, Base + HcReadUint(Entry + 16), &Variable->Type);
}

static HRESULT
HcReadBuffer(
    _In_ const HC_RDEF_LAYOUT* Layout,
    _In_ const HC_REF_SPAN* Span,
    _In_ const BYTE* Entry,
    _Out_ HC_RDEF_BUFFER* Buffer)
{
    const BYTE* Base = Span->Base;

    if (Entry <= Base || Entry >= Span->End)
        return E_FAIL;
    if (Entry + Layout->BufferStride <= Entry || Entry + Layout->BufferStride > Span->End)
        return E_FAIL;
    if (!HcReadString(Base, HcReadUint(Entry), Span->End, &Buffer->Name))
        return E_FAIL;

    Buffer->VariableCount = HcReadUint(Entry + 4);
    Buffer->Size = HcReadUint(Entry + 12);
    Buffer->Flags = HcReadUint(Entry + 16) & 1;
    Buffer->Type = HcReadUint(Entry + 20);

    if (Buffer->VariableCount != 0)
    {
        const BYTE* Variables = Base + HcReadUint(Entry + 8);

        if (!HcTableFits(Variables, Layout->VariableStride, Buffer->VariableCount, Span->End))
            return E_FAIL;

        Buffer->Variables.resize(Buffer->VariableCount);
        for (UINT Index = 0; Index < Buffer->VariableCount; Index++)
        {
            HRESULT hr = HcReadVariable(Layout, Span, Variables + (UINT64)Layout->VariableStride * Index, &Buffer->Variables[Index]);

            if (FAILED(hr))
                return hr;
        }
    }

    return S_OK;
}

static HRESULT
HcReadResourceDefinition(
    _In_ const BYTE* Chunk,
    _In_ UINT Size,
    _In_ const BYTE* End,
    _Inout_ HC_SHADER_SUMMARY* Summary)
{
    HC_RDEF_LAYOUT Layout;
    HC_REF_SPAN Span = { Chunk, End };
    UINT BufferCount;
    UINT BindingCount;

    if (Chunk + Size > End || Size < 0x1C)
        return E_FAIL;

    memcpy(Layout.Header, Chunk, sizeof(Layout.Header));
    if (Size >= 0x3C &&
        (HcReadUint(Chunk + 28) == HC_RD11_MAGIC || HcReadUint(Chunk + 28) == HC_RD11_MAGIC_51) &&
        HcReadUint(Chunk + 32) == 60)
    {
        Layout.BufferStride = HcReadUint(Chunk + 36);
        Layout.BindingStride = HcReadUint(Chunk + 40);
        Layout.VariableStride = HcReadUint(Chunk + 44);
        Layout.TypeStride = HcReadUint(Chunk + 48);
        Layout.MemberStride = HcReadUint(Chunk + 52);
    }
    else
    {
        Layout.BufferStride = 24;
        Layout.BindingStride = 32;
        Layout.VariableStride = 24;
        Layout.TypeStride = 16;
        Layout.MemberStride = 12;
    }

    if (!HcReadString(Chunk, Layout.Header[6], End, &Summary->Creator))
        return E_FAIL;

    BufferCount = Layout.Header[0];
    if (BufferCount != 0)
    {
        const BYTE* Buffers = Chunk + Layout.Header[1];

        if (!HcTableFits(Buffers, Layout.BufferStride, BufferCount, End))
            return E_FAIL;

        Summary->Buffers.resize(BufferCount);
        for (UINT Index = 0; Index < BufferCount; Index++)
        {
            HRESULT hr = HcReadBuffer(&Layout, &Span, Buffers + (UINT64)Layout.BufferStride * Index, &Summary->Buffers[Index]);

            if (FAILED(hr))
                return hr;
        }
    }

    BindingCount = Layout.Header[2];
    if (BindingCount != 0)
    {
        const BYTE* Bindings = Chunk + Layout.Header[3];

        if (Bindings > End || !HcRangeInside(Bindings, (UINT64)Layout.BindingStride * BindingCount, End))
            return E_FAIL;

        Summary->Bindings.resize(BindingCount);
        for (UINT Index = 0; Index < BindingCount; Index++)
        {
            const BYTE* Entry = Bindings + Layout.BindingStride * Index;
            HC_RDEF_BINDING* Binding = &Summary->Bindings[Index];

            if (!HcReadString(Chunk, HcReadUint(Entry), End, &Binding->Name))
                return E_FAIL;

            Binding->Type = HcReadUint(Entry + 4);
            Binding->ReturnType = HcReadUint(Entry + 8);
            Binding->Dimension = HcReadUint(Entry + 12);
            Binding->NumSamples = HcReadUint(Entry + 16);
            Binding->BindPoint = HcReadUint(Entry + 20);
            Binding->BindCount = HcReadUint(Entry + 24);
            Binding->Flags = HcReadUint(Entry + 28) & 0x1F;
            if (Layout.BindingStride >= 0x28)
            {
                Binding->Space = HcReadUint(Entry + 32);
                Binding->Id = HcReadUint(Entry + 36);
            }
            else
            {
                Binding->Space = 0;
                Binding->Id = Binding->BindPoint;
            }
        }
    }

    return S_OK;
}

static HRESULT
HcReadSignature(
    _In_opt_ const BYTE* Chunk,
    _In_ UINT Stride,
    _In_ const BYTE* End,
    _In_ BOOL PixelShader,
    _Out_ std::vector<HC_SIGNATURE_ELEMENT>* Elements)
{
    static const struct
    {
        const char* Name;
        UINT Value;
    } Outputs[] =
    {
        { "SV_TARGET", D3D_NAME_TARGET },
        { "SV_DEPTH", D3D_NAME_DEPTH },
        { "SV_DEPTHGREATEREQUAL", D3D_NAME_DEPTH_GREATER_EQUAL },
        { "SV_DEPTHLESSEQUAL", D3D_NAME_DEPTH_LESS_EQUAL },
        { "SV_COVERAGE", D3D_NAME_COVERAGE },
        { "SV_INNERCOVERAGE", D3D_NAME_INNER_COVERAGE },
        { "SV_STENCILREF", D3D_NAME_STENCIL_REF },
    };
    const BYTE* Table;
    UINT Count;

    Elements->clear();
    if (Chunk == nullptr)
        return S_FALSE;
    if (Chunk + 8 > End)
        return E_FAIL;

    Count = HcReadUint(Chunk);
    if (Count == 0)
        return S_OK;

    Table = Chunk + HcReadUint(Chunk + 4);
    if (Table > End || !HcRangeInside(Table, (UINT64)Stride * Count, End))
        return E_FAIL;

    Elements->resize(Count);
    for (UINT Index = 0; Index < Count; Index++)
    {
        const BYTE* Entry = Table + Stride * Index;
        HC_SIGNATURE_ELEMENT* Element = &(*Elements)[Index];
        UINT Field[8] = {};

        /* Older layouts lack the leading stream and trailing precision fields */
        if (Stride == 32)
            memcpy(Field, Entry, 32);
        else if (Stride == 28)
            memcpy(Field, Entry, 28);
        else
            memcpy(Field + 1, Entry, 24);

        if (!HcReadString(Chunk, Field[1], End, &Element->Name))
            return E_FAIL;

        Element->Stream = Field[0];
        Element->SemanticIndex = Field[2];
        Element->SystemValue = Field[3];
        Element->ComponentType = Field[4];
        Element->Register = Field[5];
        Element->Mask = Field[6] & 0xFF;
        Element->ReadWrite = (Field[6] >> 8) & 0xFF;
        Element->MinPrecision = Field[7];

        if (Element->SystemValue == D3D_NAME_UNDEFINED && PixelShader)
        {
            for (const auto& Output : Outputs)
            {
                if (_stricmp(Element->Name, Output.Name) == 0)
                {
                    Element->SystemValue = Output.Value;
                    break;
                }
            }
        }
    }

    return S_OK;
}

/* Finds the first chunk with one of the tags and reports which stride its entries use */
static const BYTE*
HcFindSignature(
    _In_ const HcContainer& Container,
    _In_reads_(Count) const UINT* Tags,
    _In_reads_(Count) const UINT* Strides,
    _In_ UINT Count,
    _Out_ UINT* Stride)
{
    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT Chunk = Container.Find(Tags[Index]);

        if (Chunk != MAXUINT)
        {
            *Stride = Strides[Index];
            return Container.GetData(Chunk);
        }
    }

    *Stride = 0;
    return nullptr;
}

static HRESULT
HcScanDeclarations(
    _In_ const BYTE* Code,
    _In_ UINT Size,
    _Inout_ HC_SHADER_SUMMARY* Summary)
{
    HcSm4Reader Reader;
    HC_SM4_INSTRUCTION Instruction;
    HRESULT hr;

    hr = Reader.Open(Code, Size);
    if (FAILED(hr))
        return hr;

    Summary->Version = (Reader.GetVersion() & 0xFF) | (Reader.GetProgramType() << 16);
    while (!Reader.AtEnd())
    {
        hr = Reader.Next(&Instruction);
        if (FAILED(hr))
            return hr;

        if (HcSm4GetOpcodeInfo(Instruction.Opcode)->Class != HcSm4ClassDeclaration &&
            Instruction.Opcode != D3D10_SB_OPCODE_CUSTOMDATA)
        {
            break;
        }

        if (Instruction.Opcode == D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS)
        {
            UINT Flags = Instruction.Flags;

            if (Flags & D3D11_SB_GLOBAL_FLAG_ENABLE_DOUBLE_PRECISION_FLOAT_OPS)
                Summary->RequiresFlags |= D3D_SHADER_REQUIRES_DOUBLES;
            if (Flags & D3D11_SB_GLOBAL_FLAG_FORCE_EARLY_DEPTH_STENCIL)
                Summary->RequiresFlags |= D3D_SHADER_REQUIRES_EARLY_DEPTH_STENCIL;
            if (Flags & D3D11_1_SB_GLOBAL_FLAG_ENABLE_MINIMUM_PRECISION)
                Summary->RequiresFlags |= D3D_SHADER_REQUIRES_MINIMUM_PRECISION;
            if (Flags & D3D11_1_SB_GLOBAL_FLAG_ENABLE_DOUBLE_EXTENSIONS)
                Summary->RequiresFlags |= D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS;
            if (Flags & D3D11_1_SB_GLOBAL_FLAG_ENABLE_SHADER_EXTENSIONS)
                Summary->RequiresFlags |= D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS;
        }
    }

    return S_OK;
}

static HRESULT
HcCheckLegacyChunk(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size)
{
    if (Size < 36 || HcReadUint(Data + 8) < 4)
        return E_FAIL;
    if ((UINT64)HcReadUint(Data + 12) + 4 > Size)
        return E_FAIL;

    return S_OK;
}

static HRESULT
HcReadFunctionSignature(
    _In_ const BYTE* Chunk,
    _In_ const BYTE* End,
    _Inout_ HC_SHADER_SUMMARY* Summary)
{
    const BYTE* Table;
    UINT Count;

    if (Chunk + 8 > End)
        return E_FAIL;

    Count = HcReadUint(Chunk);
    if (Count == 0)
        return E_FAIL;

    Table = Chunk + HcReadUint(Chunk + 4);
    if (Table > End || !HcRangeInside(Table, 48ull * Count, End))
        return E_FAIL;

    Summary->Parameters.resize(Count);
    for (UINT Index = 0; Index < Count; Index++)
    {
        const BYTE* Entry = Table + 48 * Index;
        HC_FUNCTION_PARAMETER* Parameter = &Summary->Parameters[Index];
        UINT NameOffset = HcReadUint(Entry);
        UINT SemanticOffset = HcReadUint(Entry + 4);

        Parameter->Name = nullptr;
        Parameter->Semantic = nullptr;
        if (NameOffset != 0 && !HcReadString(Chunk, NameOffset, End, &Parameter->Name))
            return E_FAIL;
        if (SemanticOffset != 0 && !HcReadString(Chunk, SemanticOffset, End, &Parameter->Semantic))
            return E_FAIL;

        Parameter->Type = HcReadUint(Entry + 8);
        Parameter->Class = HcReadUint(Entry + 12);

        /* Column major matrices store their shape transposed */
        if (Parameter->Class == D3D_SVC_MATRIX_COLUMNS)
        {
            Parameter->Rows = HcReadUint(Entry + 20);
            Parameter->Columns = HcReadUint(Entry + 16);
        }
        else
        {
            Parameter->Rows = HcReadUint(Entry + 16);
            Parameter->Columns = HcReadUint(Entry + 20);
        }

        Parameter->Flags = HcReadUint(Entry + 28);
        Parameter->FirstInRegister = HcReadUint(Entry + 32);
        Parameter->FirstInComponent = HcReadUint(Entry + 36);
        Parameter->FirstOutRegister = HcReadUint(Entry + 40);
        Parameter->FirstOutComponent = HcReadUint(Entry + 44);

        if (Index == 0 && Parameter->Type != D3D_SVT_VOID)
            Summary->HasReturn = TRUE;
    }

    return S_OK;
}

HRESULT
HcSummarizeFunction(
    _In_ const HcContainer& Function,
    _In_ const BYTE* End,
    _Out_ HC_SHADER_SUMMARY* Summary)
{
    const BYTE* Data;
    UINT Size;
    UINT Legacy;
    HRESULT hr;

    *Summary = HC_SHADER_SUMMARY();
    Summary->IsFunction = TRUE;

    /* Only the first two level 9 chunks are looked at */
    Legacy = Function.Find(HC_TAG_AON9);
    for (UINT Pass = 0; Pass < 2 && Legacy != MAXUINT; Pass++)
    {
        hr = HcCheckLegacyChunk(Function.GetData(Legacy), Function.GetSize(Legacy));
        if (FAILED(hr))
            return hr;
        Legacy = Function.Find(HC_TAG_AON9, Legacy + 1);
    }

    if (!Function.Lookup(HC_TAG_SHEX, &Data, &Size) && !Function.Lookup(HC_TAG_SHDR, &Data, &Size))
        return E_FAIL;
    if (Data + 4 > End || Size < 4 || HcReadUshort(Data + 2) != 0xFFF0)
        return E_FAIL;

    hr = HcScanDeclarations(Data, (UINT)(End - Data), Summary);
    if (FAILED(hr))
        return hr;

    if (Function.Lookup(HC_TAG_SFI0, &Data, &Size))
    {
        UINT64 Features = 0;

        if (Size > 8)
            return E_FAIL;

        memcpy(&Features, Data, Size);
        Summary->RequiresFlags |= Features & 0x1FD;
    }

    if (Function.Lookup(HC_TAG_RDEF, &Data, &Size))
    {
        hr = HcReadResourceDefinition(Data, Size, End, Summary);
        if (FAILED(hr))
            return hr;
    }

    if (Function.Lookup(HC_TAG_STAT, &Data, &Size))
    {
        if (Size != 112 && Size != 116 && Size != 148)
            return E_FAIL;

        Summary->InstructionCount = HcReadUint(Data);
    }

    if (!Function.Lookup(HC_TAG_LFS0, &Data, &Size))
        return E_FAIL;

    return HcReadFunctionSignature(Data, End, Summary);
}

HRESULT
HcSummarizeShader(
    _In_ const HcContainer& Container,
    _Out_ HC_SHADER_SUMMARY* Summary)
{
    static const UINT InputTags[] = { HC_TAG_ISGN, HC_TAG_ISG1 };
    static const UINT InputStrides[] = { 24, 32 };
    static const UINT OutputTags[] = { HC_TAG_OSGN, HC_TAG_OSG5, HC_TAG_OSG1 };
    static const UINT OutputStrides[] = { 24, 28, 32 };
    static const UINT PatchTags[] = { HC_TAG_PCSG, HC_TAG_PSG1 };
    static const UINT PatchStrides[] = { 24, 32 };
    const BYTE* End = Container.GetBase() + Container.GetTotalSize();
    const BYTE* Data;
    UINT Size;
    UINT Stride;
    BOOL PixelShader;
    HRESULT hr;

    *Summary = HC_SHADER_SUMMARY();

    if (Container.Lookup(HC_TAG_AON9, &Data, &Size))
    {
        hr = HcCheckLegacyChunk(Data, Size);
        if (FAILED(hr))
            return hr;
    }

    if (!Container.Lookup(HC_TAG_SHEX, &Data, &Size) && !Container.Lookup(HC_TAG_SHDR, &Data, &Size))
        return E_FAIL;
    if (Data + 4 > End)
        return E_FAIL;

    hr = HcScanDeclarations(Data, (UINT)(End - Data), Summary);
    if (FAILED(hr))
        return hr;

    PixelShader = (Summary->Version >> 16) == D3D10_SB_PIXEL_SHADER;

    if (Container.Lookup(HC_TAG_SFI0, &Data, &Size))
    {
        UINT64 Features = 0;

        if (Size > 8)
            return E_FAIL;

        memcpy(&Features, Data, Size);
        Summary->RequiresFlags |= Features & 0x3FFD;
    }

    if (Container.Lookup(HC_TAG_RDEF, &Data, &Size))
    {
        hr = HcReadResourceDefinition(Data, Size, End, Summary);
        if (FAILED(hr))
            return hr;
    }

    if (Container.Lookup(HC_TAG_STAT, &Data, &Size))
    {
        UINT Stat[37] = {};

        if (Size != 112 && Size != 116 && Size != 148)
            return E_FAIL;

        memcpy(Stat, Data, Size);
        Summary->InstructionCount = Stat[0];
        Summary->SampleFrequency = Stat[28];
        Summary->ControlPoints = Stat[30];
        Summary->OutputPrimitive = Stat[31];
        Summary->Partitioning = Stat[32];
        Summary->Domain = Stat[33];
    }

    Data = HcFindSignature(Container, InputTags, InputStrides, ARRAYSIZE(InputTags), &Stride);
    if (Data == nullptr)
        return E_FAIL;
    hr = HcReadSignature(Data, Stride, End, PixelShader, &Summary->Inputs);
    if (FAILED(hr))
        return hr;

    Data = HcFindSignature(Container, OutputTags, OutputStrides, ARRAYSIZE(OutputTags), &Stride);
    if (Data == nullptr)
        return E_FAIL;
    hr = HcReadSignature(Data, Stride, End, PixelShader, &Summary->Outputs);
    if (FAILED(hr))
        return hr;

    Data = HcFindSignature(Container, PatchTags, PatchStrides, ARRAYSIZE(PatchTags), &Stride);
    hr = HcReadSignature(Data, Stride, End, PixelShader, &Summary->PatchConstants);
    return FAILED(hr) ? hr : S_OK;
}
