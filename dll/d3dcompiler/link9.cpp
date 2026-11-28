/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Links the level 9 (shader model 2) code of a function linking graph
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/*
 * Level 9 targets carry a second, shader model 2 copy of the linked shader in an Aon9 chunk.
 * Every library function has its own Aon9 code; the linker rebuilds the constant, boolean,
 * integer and sampler register files, lets the graph allocator place the values passed
 * between functions in temps once more, then stitches the functions together.
 */

#include "precomp.hpp"
#include "diag.hpp"
#include "linkgraph.hpp"

#include <d3d9types.h>

/* Errors only level 9 links report */
#define HC_LINK_E_LEGACY_SAMPLERS 9217
#define HC_LINK_E_LEGACY_INPUT 9218
#define HC_LINK_E_LEGACY_ACCESS 9219
#define HC_LINK_E_LEGACY_DEFC 9228
#define HC_LINK_E_LEGACY_DEFB 9229
#define HC_LINK_E_LEGACY_DEFI 9230
#define HC_LINK_E_LEGACY_INVALID 9215

/* Aon9 chunk header: total size, version, code size and offset, then five counted tables */
#define HC_AON9_HEADER_SIZE 36
#define HC_AON9_CODE_SIZE 8
#define HC_AON9_CODE_OFFSET 12
#define HC_AON9_VECTORS 16
#define HC_AON9_INTS 20
#define HC_AON9_BOOLS 24
#define HC_AON9_SAMPLERS 28
#define HC_AON9_RUNTIME 32
#define HC_AON9_VECTOR_SIZE 12
#define HC_AON9_SCALAR_SIZE 8
#define HC_AON9_SAMPLER_SIZE 4
#define HC_AON9_RUNTIME_SIZE 4

/* Vector table targets at or above this are clip planes rather than c registers */
#define HC_AON9_CLIP_TARGET 0x1000

/* Version tokens of library level 9 code */
#define HC_LEGACY_LIBRARY_VS 0x4C560000u
#define HC_LEGACY_LIBRARY_PS 0x4C500000u

#define HC_LEGACY_INDEX_MASK 0x7FFu
/* Register index bits kept when a register number is merged into a source or destination token */
#define HC_LEGACY_SOURCE_INDEX 0x0F0027FFu
#define HC_LEGACY_DESTINATION_INDEX 0x0FF027FFu
/* Every token bit but the register type */
#define HC_LEGACY_NOT_TYPE 0x8FFFE7FFu
#define HC_LEGACY_NOT_PRECISION 0xFFFF3FFFu
#define HC_LEGACY_SWIZZLE_SHIFT 16
#define HC_LEGACY_IDENTITY_SWIZZLE 0xE4u
#define HC_LEGACY_NO_REGISTER 0x7FFFFFFFu

/* Shader model 2 opcodes the linker treats specially beyond the ones d3d9types.h names */
#define HC_LEGACY_OPCODE_COMMENT 0xFFFE
#define HC_LEGACY_OPCODE_END 0xFFFF

/* The eight swizzles a ps_2_0 source may use, as component lists */
static const UCHAR HcPs20Swizzles[8][4] =
{
    { 0, 0, 0, 0 },
    { 1, 1, 1, 1 },
    { 2, 2, 2, 2 },
    { 3, 3, 3, 3 },
    { 0, 1, 2, 3 },
    { 1, 2, 0, 3 },
    { 2, 0, 1, 3 },
    { 3, 2, 1, 0 },
};

BOOL
HcLinkInOrder(
    _In_reads_(4) const UCHAR* Lanes)
{
    UINT Lane = 0;

    /* Lanes 0 to n in order, then nothing */
    for (; Lane < 4 && Lanes[Lane] != HC_NO_COMPONENT; Lane++)
    {
        if (Lanes[Lane] != Lane)
            return FALSE;
    }
    for (; Lane < 4; Lane++)
    {
        if (Lanes[Lane] != HC_NO_COMPONENT)
            return FALSE;
    }
    return TRUE;
}

BOOL
HcLinkIsIdentity(
    _In_reads_(4) const UCHAR* Lanes)
{
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Lanes[Lane] != Lane)
            return FALSE;
    }
    return TRUE;
}

static BOOL
HcLegacyIsVertexCode(
    _In_ UINT Version)
{
    UINT Program = Version & 0xFFFF0000;

    return Program == HC_LEGACY_LIBRARY_VS || Program == 0xFFFE0000;
}

static BOOL
HcLegacyIsPixelCode(
    _In_ UINT Version)
{
    UINT Program = Version & 0xFFFF0000;

    return Program == HC_LEGACY_LIBRARY_PS || Program == 0xFFFF0000;
}

BOOL
HcLinkLegacyCodeMatches(
    _In_ UINT Version,
    _In_ BOOL Pixel)
{
    return Pixel ? HcLegacyIsPixelCode(Version) : HcLegacyIsVertexCode(Version);
}

/* Register type of a source or destination token */
static UINT
HcLegacyRegisterType(
    _In_ UINT Token)
{
    return ((Token & D3DSP_REGTYPE_MASK) >> D3DSP_REGTYPE_SHIFT) | ((Token & D3DSP_REGTYPE_MASK2) >> D3DSP_REGTYPE_SHIFT2);
}

/* Token bits naming register type Type */
static UINT
HcLegacyTypeBits(
    _In_ UINT Type)
{
    return ((Type << D3DSP_REGTYPE_SHIFT) & D3DSP_REGTYPE_MASK) | ((Type << D3DSP_REGTYPE_SHIFT2) & D3DSP_REGTYPE_MASK2);
}

/* Shader model 2 register type of a linker register */
static UINT
HcLegacyType(
    _In_ UINT Type,
    _In_ BOOL Pixel)
{
    switch (Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP:
            return D3DSPR_TEMP;
        case D3D10_SB_OPERAND_TYPE_INPUT:
            return Pixel ? D3DSPR_TEXTURE : D3DSPR_INPUT;
        case D3D10_SB_OPERAND_TYPE_OUTPUT:
            return Pixel ? D3DSPR_COLOROUT : D3DSPR_TEXCRDOUT;
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
            return D3DSPR_DEPTHOUT;
    }

    return HC_LEGACY_NO_REGISTER;
}

/* Type bits of a function temp or input once it has been placed; anything unplaced reads as aL */
static UINT
HcLegacyPlacedBits(
    _In_ UINT Type,
    _In_ BOOL Pixel)
{
    switch (Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP:
        case D3D10_SB_OPERAND_TYPE_INPUT:
        case D3D10_SB_OPERAND_TYPE_OUTPUT:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
            return HcLegacyTypeBits(HcLegacyType(Type, Pixel));
    }

    return HcLegacyTypeBits(D3DSPR_LOOP);
}

/* Swizzle byte of a lane list; unused lanes repeat the smallest lane */
static UINT
HcLegacySwizzleByte(
    _In_reads_(4) const UCHAR* Lanes)
{
    UCHAR Lowest = HC_NO_COMPONENT;
    UCHAR Result = 0;

    for (UINT Lane = 0; Lane < 4; Lane++)
        Lowest = std::min(Lowest, Lanes[Lane]);

    for (UINT Lane = 0; Lane < 4; Lane++)
        Result |= (UCHAR)((Lanes[Lane] == HC_NO_COMPONENT ? Lowest : Lanes[Lane]) << (2 * Lane));
    return Result;
}

/* Rewrites the swizzle field of Token through a component map */
static UINT
HcLegacyRemapSwizzle(
    _In_ UINT Token,
    _In_reads_(4) const UCHAR* Map)
{
    UCHAR Lanes[4];

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        UCHAR From = (Token >> (HC_LEGACY_SWIZZLE_SHIFT + 2 * Lane)) & 3;

        Lanes[Lane] = Map[From] == HC_NO_COMPONENT ? From : Map[From];
    }

    return (Token & ~D3DVS_SWIZZLE_MASK) | (HcLegacySwizzleByte(Lanes) << HC_LEGACY_SWIZZLE_SHIFT);
}

static UINT
HcLegacyDestination(
    _In_ UINT Index,
    _In_ UINT Type,
    _In_ UINT Mask)
{
    if (Type == D3DSPR_DEPTHOUT)
        return 0x80000000 | HcLegacyTypeBits(D3DSPR_DEPTHOUT) | D3DSP_WRITEMASK_ALL;

    return ((Index & HC_LEGACY_DESTINATION_INDEX) | 0x80000000 | (Mask << HC_LEGACY_SWIZZLE_SHIFT) | HcLegacyTypeBits(Type)) &
           HC_LEGACY_NOT_PRECISION;
}

static UINT
HcLegacySource(
    _In_ UINT Index,
    _In_ UINT Type,
    _In_ UINT Swizzle)
{
    return (Index & HC_LEGACY_SOURCE_INDEX) | 0x80000000 | (Swizzle << HC_LEGACY_SWIZZLE_SHIFT) | HcLegacyTypeBits(Type);
}

/* Extra consecutive registers the matrix opcodes read through their second source */
static UINT
HcLegacyMatrixRows(
    _In_ UINT Opcode)
{
    switch (Opcode)
    {
        case D3DSIO_M4x4:
        case D3DSIO_M3x4:
            return 3;
        case D3DSIO_M4x3:
        case D3DSIO_M3x3:
            return 2;
        case D3DSIO_M3x2:
            return 1;
    }

    return 0;
}

/* Minimum precision a level 9 input declaration carries for a parameter type */
static UINT
HcLegacyPrecision(
    _In_ UINT Type)
{
    switch (Type)
    {
        case D3D_SVT_MIN10FLOAT:
            return D3DMP_2_8;
        case D3D_SVT_UINT8:
        case D3D_SVT_MIN16FLOAT:
        case D3D_SVT_MIN12INT:
            return D3DMP_16;
    }

    return D3DMP_DEFAULT;
}

static VOID
HcLegacyFillComponents(
    _Inout_ HC_LINK_REG* Reg)
{
    UINT Top = 4;

    while (Top > 0 && !Reg->Live[Top - 1])
        Top--;
    for (UINT Component = 0; Component < Top; Component++)
        Reg->SetLive(Component);
}

/* Walks the instructions of level 9 code, skipping the version token and stopping at the end token */
class HcLegacyCursor
{
public:
    HcLegacyCursor(
        _In_reads_(Count) const UINT* Tokens,
        _In_ UINT Count)
        : Code(Tokens), Length(Count)
    {
        Done = Length <= 1 || (Code[1] & D3DSI_OPCODE_MASK) == HC_LEGACY_OPCODE_END;
    }

    /* Reads the next instruction other than those Skip names; FALSE at the end */
    BOOL Next(_In_ UINT Skip);

    UINT Token = 0;
    UINT Opcode = 0;
    UINT Count = 0;
    UINT Operands[5] = {};

private:
    const UINT* Code;
    UINT Length;
    UINT Position = 1;
    BOOL Done;
};

BOOL
HcLegacyCursor::Next(
    _In_ UINT Skip)
{
    do
    {
        UINT Size;

        if (Done)
            return FALSE;

        Token = Code[Position];
        Opcode = Token & D3DSI_OPCODE_MASK;
        Count = (Token & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT;
        for (UINT Index = 0; Index < ARRAYSIZE(Operands); Index++)
            Operands[Index] = Index < Count && Position + 1 + Index < Length ? Code[Position + 1 + Index] : 0;

        Size = Count + 1;
        if (Position + Size >= Length || Opcode == HC_LEGACY_OPCODE_END)
            Done = TRUE;
        else
            Position += Size;
    } while (Opcode == Skip);

    return TRUE;
}

HRESULT
HcGraphLinker::VerifyLegacySignature(
    _In_ BOOL Input)
{
    const HC_LINK_PROFILE* Legacy = Linker->Target->Legacy;
    const HC_LINK_NODE& Node = Input ? Nodes.front() : Nodes.back();
    const char* Side = Input ? "input" : "output";
    const char* Target = Linker->TargetName.c_str();
    BOOL Targets[8] = {};
    HRESULT hr = S_OK;

    if (Legacy == nullptr)
        return S_OK;

    for (UINT Index = 1; Index < Node.Params.size(); Index++)
    {
        const HC_LINK_PARAM& Param = Node.Params[Index];
        const char* Semantic = Param.SemanticName();
        const HC_LINK_SEMANTIC* Rules = HcLinkFindSemantic(Input ? Legacy->Inputs : Legacy->Outputs, Semantic);

        if (Param.SemanticIndex < Rules->MinIndex || Param.Rows + Param.SemanticIndex - 1 > Rules->MaxIndex)
        {
            hr = Fail(HC_LINK_E_SEMANTIC, HC_LINKER "%s sematic %s number must be in range [%u, %u] for shader target '%s'", Side,
                      Semantic, Rules->MinIndex, Rules->MaxIndex, Target);
            if (FAILED(hr))
                return hr;
        }

        /* System values the full profile knows must be known to the level 9 one as well */
        if (Param.Rules->Name != nullptr &&
            (Rules->Name == nullptr || Legacy->Major < Rules->MinMajor ||
             (Legacy->Major == Rules->MinMajor && Legacy->Minor < Rules->MinMinor)))
        {
            hr = Fail(HC_LINK_E_SEMANTIC, HC_LINKER "invalid %s SV_ semantic '%s' for shader target '%s'", Side, Semantic, Target);
            if (FAILED(hr))
                return hr;
        }

        if (Param.Rules->Kind == D3D_NAME_TARGET)
        {
            if (Param.SemanticIndex >= ARRAYSIZE(Targets))
                return E_FAIL;
            Targets[Param.SemanticIndex] = TRUE;
            if (Param.Columns < Rules->MinComponents || Param.Columns > Rules->MaxComponents)
            {
                hr = Fail(HC_LINK_E_SEMANTIC,
                          HC_LINKER "%s semantic '%s' can only have one row and number of components between [%u,%u]", Side,
                          Semantic, Rules->MinComponents, Rules->MaxComponents);
                if (FAILED(hr))
                    return hr;
            }
        }

        if (Param.Rules->Kind == D3D_NAME_POSITION && !Input && Profile->ProgramType == D3D10_SB_VERTEX_SHADER && Param.Columns < 4)
        {
            hr = Fail(HC_LINK_E_UNINITIALIZED, HC_LINKER "all components of %s semantic '%s' must be initialized by '%s' shaders",
                      Side, Semantic, Target);
            if (FAILED(hr))
                return hr;
        }
    }

    /* Render targets may not leave holes */
    for (UINT Index = 1; Index < ARRAYSIZE(Targets); Index++)
    {
        if (Targets[Index] && !Targets[Index - 1])
        {
            hr = Fail(HC_LINK_E_SEMANTIC,
                      HC_LINKER "SV_Target outputs must be contiguous from SV_Target0 to SV_TargetN for shader target '%s'", Target);
            if (FAILED(hr))
                break;
        }
    }

    return hr;
}

static VOID
HcLegacySetRemap(
    _Inout_ std::vector<UINT>* Remap,
    _In_ UINT Register,
    _In_ UINT Id)
{
    if (Register >= Remap->size())
        Remap->resize(Register + 1, MAXUINT);
    (*Remap)[Register] = Id;
}

HRESULT
HcGraphLinker::RecordLegacyBuffer(
    _In_ UINT Slot,
    _In_ UINT Entry,
    _In_ UINT Conversion,
    _In_ UINT Source,
    _Out_ UINT* Id)
{
    std::vector<HC_LEGACY_CONSTANT>& Table = LegacyConstants[HcLegacyVectors];
    HC_LEGACY_CONSTANT Constant;

    for (const HC_LEGACY_CONSTANT& Existing : Table)
    {
        if (Existing.Source == HcLegacyBufferVector && (Existing.Data[0] & 0xFFFF) == (Slot & 0xFFFF) && Existing.Data[1] == Entry)
        {
            *Id = Existing.Id;
            return S_OK;
        }
    }

    Constant.Id = (UINT)Table.size();
    Constant.Source = Source;
    Constant.Data[0] = Slot & 0xFFFF;
    Constant.Data[1] = Entry;
    Constant.Data[2] = 1;
    Constant.Data[3] = Conversion;
    Table.push_back(Constant);
    *Id = Constant.Id;
    return S_OK;
}

HRESULT
HcGraphLinker::RecordLegacyScalar(
    _In_ UINT Table,
    _In_ UINT Source,
    _In_ UINT Slot,
    _In_ UINT Entry,
    _In_ UINT Component,
    _Out_ UINT* Id)
{
    std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Table];
    HC_LEGACY_CONSTANT Constant;

    for (const HC_LEGACY_CONSTANT& Existing : Constants)
    {
        if (Existing.Source == Source && (Existing.Data[0] & 0xFFFF) == Slot && Existing.Data[1] == Entry &&
            (Existing.Data[0] >> 16) == Component)
        {
            *Id = Existing.Id;
            return S_OK;
        }
    }

    Constant.Id = (UINT)Constants.size();
    Constant.Source = Source;
    Constant.Data[0] = (Slot & 0xFFFF) | ((Component & 0xFFFF) << 16);
    Constant.Data[1] = Entry;
    Constant.Data[2] = 0;
    Constant.Data[3] = 0;
    Constants.push_back(Constant);
    *Id = Constant.Id;
    return S_OK;
}

HRESULT
HcGraphLinker::RecordLegacyLiteral(
    _In_ UINT Table,
    _In_ UINT Source,
    _In_reads_(4) const UINT* Values,
    _In_ BOOL Share,
    _Out_ UINT* Id)
{
    std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Table];
    HC_LEGACY_CONSTANT Constant;

    if (Share)
    {
        for (const HC_LEGACY_CONSTANT& Existing : Constants)
        {
            if (Existing.Source == Source && memcmp(Existing.Data, Values, sizeof(Existing.Data)) == 0)
            {
                *Id = Existing.Id;
                return S_OK;
            }
        }
    }

    Constant.Id = (UINT)Constants.size();
    Constant.Source = Source;
    memcpy(Constant.Data, Values, sizeof(Constant.Data));
    Constants.push_back(Constant);
    *Id = Constant.Id;
    return S_OK;
}

static INT
HcLegacyCompare(
    _In_ UINT Left,
    _In_ UINT Right)
{
    return Left < Right ? -1 : (Left > Right ? 1 : 0);
}

/* c registers: the position offset first, then buffer entries by slot and entry, then literals as recorded */
static INT
HcLegacyCompareVectors(
    _In_ const HC_LEGACY_CONSTANT& Left,
    _In_ const HC_LEGACY_CONSTANT& Right)
{
    if (Left.Source == HcLegacyPositionOffset)
        return -1;
    if (Right.Source == HcLegacyPositionOffset)
        return 1;
    if (Left.Source != Right.Source)
        return HcLegacyCompare(Left.Source, Right.Source);
    if (Left.Source != HcLegacyBufferVector)
        return HcLegacyCompare(Left.Id, Right.Id);
    if ((Left.Data[0] & 0xFFFF) != (Right.Data[0] & 0xFFFF))
        return HcLegacyCompare(Left.Data[0] & 0xFFFF, Right.Data[0] & 0xFFFF);
    return HcLegacyCompare(Left.Data[1], Right.Data[1]);
}

/* b and i registers: buffer entries by slot, entry and component, then literals as recorded */
static INT
HcLegacyCompareScalars(
    _In_ const HC_LEGACY_CONSTANT& Left,
    _In_ const HC_LEGACY_CONSTANT& Right)
{
    if (Left.Source != Right.Source)
        return HcLegacyCompare(Left.Source, Right.Source);
    if (Left.Source != HcLegacyBufferBool && Left.Source != HcLegacyBufferInt)
        return HcLegacyCompare(Left.Id, Right.Id);
    if ((Left.Data[0] & 0xFFFF) != (Right.Data[0] & 0xFFFF))
        return HcLegacyCompare(Left.Data[0] & 0xFFFF, Right.Data[0] & 0xFFFF);
    if (Left.Data[1] != Right.Data[1])
        return HcLegacyCompare(Left.Data[1], Right.Data[1]);
    return HcLegacyCompare(Left.Data[0] >> 16, Right.Data[0] >> 16);
}

VOID
HcGraphLinker::SortLegacyConstants(VOID)
{
    for (UINT Table = 0; Table < 3; Table++)
    {
        std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Table];

        LegacyOrder[Table].assign(Constants.size(), MAXUINT);
        if (Constants.empty())
            continue;

        if (Table == HcLegacyVectors)
            HcLinkHeapSort(&Constants, HcLegacyCompareVectors);
        else
            HcLinkHeapSort(&Constants, HcLegacyCompareScalars);

        for (UINT Position = 0; Position < Constants.size(); Position++)
        {
            if (Constants[Position].Id < LegacyOrder[Table].size())
                LegacyOrder[Table][Constants[Position].Id] = Position;
        }
    }
}

/*
 * Whether Next continues the run of buffer registers that starts at Base. The entry has to
 * sit Offset registers past the first, Offset being the position of the entry before Next.
 */
static BOOL
HcLegacyContinuesRun(
    _In_ const HC_LEGACY_CONSTANT& Base,
    _In_ const HC_LEGACY_CONSTANT& Next,
    _In_ UINT Offset)
{
    return Next.Source == Base.Source && (Next.Data[0] & 0xFFFF) == (Base.Data[0] & 0xFFFF) && Next.Data[1] == Base.Data[1] + Offset &&
           (Next.Data[0] >> 16) == (Base.Data[0] >> 16) && Next.Data[3] == Base.Data[3];
}

UINT
HcGraphLinker::CountLegacyRanges(
    _In_ UINT Table) const
{
    const std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Table];
    UINT Ranges = 0;

    for (UINT Position = 0; Position < Constants.size(); Position++)
    {
        UINT Base = Position;

        /* The table index doubles as the buffer backed source kind it holds */
        if (Constants[Position].Source != Table)
            continue;

        Ranges++;
        while (Position + 1 < Constants.size() && HcLegacyContinuesRun(Constants[Base], Constants[Position + 1], Position))
            Position++;
    }

    return Ranges;
}

HRESULT
HcGraphLinker::AnalyzeLegacyCode(
    _Inout_ HC_LINK_NODE* Node)
{
    std::vector<HC_LINK_REG>& Temps = Node->Regs[D3D10_SB_OPERAND_TYPE_TEMP];
    std::vector<HC_LINK_REG>& Inputs = Node->Regs[D3D10_SB_OPERAND_TYPE_INPUT];
    std::vector<HC_LINK_REG>& Outputs = Node->Regs[D3D10_SB_OPERAND_TYPE_OUTPUT];
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    const UINT* Tokens = (const UINT*)(Node->Legacy + HcReadUint(Node->Legacy + HC_AON9_CODE_OFFSET));
    UINT Length = HcReadUint(Node->Legacy + HC_AON9_CODE_SIZE) / sizeof(UINT);
    HRESULT hr;

    Temps.clear();
    if (!HcLegacyIsPixelCode(Tokens[0]) && !HcLegacyIsVertexCode(Tokens[0]))
        return E_FAIL;

    HcLegacyCursor Cursor(Tokens, Length);

    while (Cursor.Next(HC_LEGACY_OPCODE_COMMENT))
    {
        const UINT* Operands = Cursor.Operands;
        UINT Id;

        switch (Cursor.Opcode)
        {
            case D3DSIO_CALL:
            case D3DSIO_CALLNZ:
            case D3DSIO_LABEL:
                return E_FAIL;
            case D3DSIO_RET:
            case D3DSIO_DCL:
            case D3DSIO_TEXCOORD:
            case HC_LEGACY_OPCODE_END:
                continue;
            case D3DSIO_DEFB:
            {
                UINT Values[4] = { Operands[1], 0, 0, 0 };

                if (HcLegacyRegisterType(Operands[0]) != D3DSPR_CONSTBOOL)
                    return E_FAIL;
                hr = RecordLegacyLiteral(HcLegacyBools, HcLegacyLiteralBool, Values, Pixel, &Id);
                if (FAILED(hr))
                    return hr;
                HcLegacySetRemap(&Node->LegacyConstants[HcLegacyBools], Operands[0] & HC_LEGACY_INDEX_MASK, Id);
                continue;
            }
            case D3DSIO_DEFI:
                if (HcLegacyRegisterType(Operands[0]) != D3DSPR_CONSTINT)
                    return E_FAIL;
                hr = RecordLegacyLiteral(HcLegacyInts, HcLegacyLiteralInt, &Operands[1], Pixel, &Id);
                if (FAILED(hr))
                    return hr;
                HcLegacySetRemap(&Node->LegacyConstants[HcLegacyInts], Operands[0] & HC_LEGACY_INDEX_MASK, Id);
                continue;
            case D3DSIO_DEF:
                if (HcLegacyRegisterType(Operands[0]) != D3DSPR_CONST)
                    return E_FAIL;
                hr = RecordLegacyLiteral(HcLegacyVectors, HcLegacyLiteralVector, &Operands[1], Pixel, &Id);
                if (FAILED(hr))
                    return hr;
                HcLegacySetRemap(&Node->LegacyConstants[HcLegacyVectors], Operands[0] & HC_LEGACY_INDEX_MASK, Id);
                continue;
        }

        for (UINT Operand = 0; Operand < Cursor.Count && Operand < ARRAYSIZE(Cursor.Operands); Operand++)
        {
            UINT Register = Operands[Operand] & HC_LEGACY_INDEX_MASK;
            UINT Type = HcLegacyRegisterType(Operands[Operand]);

            if (Type == D3DSPR_TEMP || Type == D3DSPR_TEMPFLOAT16)
            {
                UINT Last = Register + (Operand == 2 ? HcLegacyMatrixRows(Cursor.Opcode) : 0);

                if (Last >= Temps.size())
                    Temps.resize(Last + 1);
                for (UINT Row = Register; Row <= Last; Row++)
                {
                    HC_LINK_REG& Temp = Temps[Row];

                    Temp.Valid = TRUE;
                    Temp.Index = Row;
                    Temp.Type = D3D10_SB_OPERAND_TYPE_TEMP;
                    Temp.MinPrecision = 0;
                    Temp.Whole = TRUE;
                    for (UINT Component = 0; Component < 4; Component++)
                        Temp.SetLive(Component);
                }
            }

            /* Pixel outputs written by anything but a plain full mov have to go through a temp */
            if (Type == D3DSPR_TEXCRDOUT && Pixel && Register < Outputs.size())
            {
                BOOL Plain = Cursor.Opcode == D3DSIO_MOV && (Operands[0] & D3DSP_DSTMOD_MASK) == 0 &&
                             (Operands[1] & D3DSP_SRCMOD_MASK) == 0 &&
                             ((Operands[1] & D3DVS_SWIZZLE_MASK) >> HC_LEGACY_SWIZZLE_SHIFT) == HC_LEGACY_IDENTITY_SWIZZLE &&
                             (Operands[0] & D3DSP_WRITEMASK_ALL) == D3DSP_WRITEMASK_ALL;

                Outputs[Register].Forward = Plain;
            }
        }

        /* Texture coordinates cannot be read in place */
        if (Cursor.Opcode == D3DSIO_TEX || Cursor.Opcode == D3DSIO_TEXLDD || Cursor.Opcode == D3DSIO_TEXLDL)
        {
            UINT Register = Operands[1] & HC_LEGACY_INDEX_MASK;
            UINT Type = HcLegacyRegisterType(Operands[1]);

            if (Type == D3DSPR_TEMP && Register < Temps.size())
                Temps[Register].Forward = FALSE;
            else if (Type == D3DSPR_TEXTURE && Register < Inputs.size())
                Inputs[Register].Forward = FALSE;
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::CheckLegacyReads(VOID)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    const char* Target = Linker->TargetName.c_str();
    HRESULT hr;

    for (UINT Index = 1; Index < Nodes.front().Params.size(); Index++)
    {
        HC_LINK_PARAM& Param = Nodes.front().Params[Index];
        UINT Kind = Param.Rules->Kind;
        BOOL Unread = TRUE;

        if (Kind != D3D_NAME_COVERAGE && (!Pixel || Kind != D3D_NAME_POSITION))
            continue;
        if (Param.Graph->Outgoing.empty())
            continue;

        for (const HC_GRAPH_EDGE* Edge : Param.Graph->Outgoing)
        {
            HC_LINK_PARAM* Reader = DestinationOf(Edge);
            const std::vector<HC_LINK_REG>* Inputs;

            if (Reader == nullptr)
                continue;
            Inputs = &Reader->Owner->Regs[D3D10_SB_OPERAND_TYPE_INPUT];
            if (Reader->FirstInRegister < Inputs->size() && (*Inputs)[Reader->FirstInRegister].Valid)
                Unread = FALSE;
        }

        if (!Unread)
        {
            hr = Fail(Kind == D3D_NAME_POSITION ? HC_LINK_E_LEGACY_ACCESS : HC_LINK_E_LEGACY_INPUT,
                      HC_LINKER "input semantic '%s' cannot be read by '%s' shaders", Param.SemanticName(), Target);
            if (FAILED(hr))
                return hr;
        }
    }

    for (UINT Index = 1; Index < Nodes.back().Params.size(); Index++)
    {
        HC_LINK_PARAM& Param = Nodes.back().Params[Index];
        BOOL Unwritten = TRUE;

        if (Param.Rules->Kind != D3D_NAME_COVERAGE || Param.Graph->Incoming.empty())
            continue;

        for (const HC_GRAPH_EDGE* Edge : Param.Graph->Incoming)
        {
            HC_LINK_PARAM* Writer = SourceOf(Edge);
            const std::vector<HC_LINK_REG>* Outputs;

            if (Writer == nullptr)
                continue;
            Outputs = &Writer->Owner->Regs[D3D10_SB_OPERAND_TYPE_OUTPUT];
            if (Writer->FirstOutRegister < Outputs->size() && (*Outputs)[Writer->FirstOutRegister].Valid)
                Unwritten = FALSE;
        }

        if (!Unwritten)
        {
            hr = Fail(HC_LINK_E_LEGACY_ACCESS, HC_LINKER "output semantic '%s' cannot be written by '%s' shaders", Param.SemanticName(),
                      Target);
            if (FAILED(hr))
                return hr;
        }
    }

    return S_OK;
}

HRESULT
HcGraphLinker::AnalyzeLegacy(VOID)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    UINT Last = (UINT)Nodes.size() - 1;
    HRESULT hr;

    /* Each function sampler and resource pair becomes one shader model 2 sampler */
    LegacySamplers.assign(Profile->SamplerSlots, { MAXUINT, MAXUINT });
    for (UINT Position = 1; Position < Last; Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        UINT Count = HcReadUshort(Node.Legacy + HC_AON9_SAMPLERS);
        const BYTE* Table = Node.Legacy + HcReadUshort(Node.Legacy + HC_AON9_SAMPLERS + 2);

        if (Count > Profile->SamplerSlots)
            return E_FAIL;

        Node.LegacySamplers.assign(HC_LINK_SOURCE_SAMPLERS, MAXUINT);
        for (UINT Index = 0; Index < Count; Index++)
        {
            const BYTE* Entry = Table + HC_AON9_SAMPLER_SIZE * Index;
            UINT Sampler;
            UINT Resource;
            UINT Slot = 0;

            if (Entry[1] >= Node.Instance->Samplers.size() || Entry[0] >= Node.Instance->Resources.size())
                return E_FAIL;
            Sampler = Node.Instance->Samplers[Entry[1]].Slot;
            Resource = Node.Instance->Resources[Entry[0]].Slot;

            while (Slot < LegacySamplers.size() && LegacySamplers[Slot].Sampler != MAXUINT &&
                   (LegacySamplers[Slot].Sampler != Sampler || LegacySamplers[Slot].Resource != Resource))
            {
                Slot++;
            }
            if (Slot == LegacySamplers.size())
            {
                return Fail(HC_LINK_E_LEGACY_SAMPLERS, HC_LINKER "the number of sample entries exceeded the limit of %u",
                            Profile->SamplerSlots);
            }

            LegacySamplers[Slot].Sampler = Sampler;
            LegacySamplers[Slot].Resource = Resource;
            if (Entry[2] < Node.LegacySamplers.size())
                Node.LegacySamplers[Entry[2]] = Slot;
        }
    }

    for (UINT Table = 0; Table < 3; Table++)
        LegacyConstants[Table].clear();

    /* Vertex shaders keep c0 for the position offset the runtime supplies */
    if (!Pixel)
    {
        UINT Id;

        hr = RecordLegacyBuffer(0xFFFF, MAXUINT, 0, HcLegacyPositionOffset, &Id);
        if (FAILED(hr))
            return hr;
    }

    for (UINT Position = 1; Position < Last; Position++)
    {
        HC_LINK_NODE& Node = Nodes[Position];
        const BYTE* Header = Node.Legacy;
        UINT Count;
        const BYTE* Table;

        if (HcReadUshort(Header + HC_AON9_RUNTIME) != 0)
            return E_FAIL;

        for (UINT Kind = 0; Kind < 3; Kind++)
            Node.LegacyConstants[Kind].clear();

        Count = HcReadUshort(Header + HC_AON9_VECTORS);
        Table = Header + HcReadUshort(Header + HC_AON9_VECTORS + 2);
        for (UINT Index = 0; Index < Count; Index++)
        {
            const BYTE* Entry = Table + HC_AON9_VECTOR_SIZE * Index;
            UINT Buffer = HcReadUshort(Entry);
            UINT Start = HcReadUshort(Entry + 2);
            UINT Registers = HcReadUshort(Entry + 4);
            UINT Target = HcReadUshort(Entry + 6);
            UINT Conversion = HcReadUint(Entry + 8);
            const HC_BUFFER_BINDING* Binding;

            if (Buffer >= Node.Instance->ConstantBuffers.size())
                return E_FAIL;
            Binding = &Node.Instance->ConstantBuffers[Buffer];
            for (UINT Row = 0; Row < Registers; Row++)
            {
                UINT Id;

                hr = RecordLegacyBuffer(Binding->Slot, Binding->Offset + Start + Row, Conversion, HcLegacyBufferVector, &Id);
                if (FAILED(hr))
                    return hr;
                HcLegacySetRemap(&Node.LegacyConstants[HcLegacyVectors], Target + Row, Id);
            }
        }

        for (UINT Kind = HcLegacyBools; Kind <= HcLegacyInts; Kind++)
        {
            UINT Field = Kind == HcLegacyBools ? HC_AON9_BOOLS : HC_AON9_INTS;

            Count = HcReadUshort(Header + Field);
            Table = Header + HcReadUshort(Header + Field + 2);
            for (UINT Index = 0; Index < Count; Index++)
            {
                const BYTE* Entry = Table + HC_AON9_SCALAR_SIZE * Index;
                UINT Buffer = HcReadUshort(Entry);
                const HC_BUFFER_BINDING* Binding;
                UINT Id;

                if (Buffer >= Node.Instance->ConstantBuffers.size())
                    return E_FAIL;
                Binding = &Node.Instance->ConstantBuffers[Buffer];
                hr = RecordLegacyScalar(Kind, Kind == HcLegacyBools ? HcLegacyBufferBool : HcLegacyBufferInt, Binding->Slot & 0xFFFF,
                                        Binding->Offset + HcReadUshort(Entry + 2), HcReadUshort(Entry + 4), &Id);
                if (FAILED(hr))
                    return hr;
                HcLegacySetRemap(&Node.LegacyConstants[Kind], HcReadUshort(Entry + 6), Id);
            }
        }
    }

    /* Level 9 registers are passed whole up to the last component used */
    for (UINT Position = 1; Position < Last; Position++)
    {
        for (HC_LINK_REG& Reg : Nodes[Position].Regs[D3D10_SB_OPERAND_TYPE_INPUT])
            HcLegacyFillComponents(&Reg);
        for (HC_LINK_REG& Reg : Nodes[Position].Regs[D3D10_SB_OPERAND_TYPE_OUTPUT])
            HcLegacyFillComponents(&Reg);
    }

    for (UINT Position = 1; Position < Last; Position++)
    {
        hr = AnalyzeLegacyCode(&Nodes[Position]);
        if (FAILED(hr))
            return hr;
    }

    SortLegacyConstants();
    return CheckLegacyReads();
}

HRESULT
HcGraphLinker::AllocateLegacyOutputs(
    _In_ UINT Last)
{
    HC_LINK_NODE& Output = Nodes.back();

    for (UINT Index = 1; Index < Output.Params.size(); Index++)
    {
        HC_LINK_PARAM& Param = Output.Params[Index];
        const HC_GRAPH_EDGE* Edge;
        HC_LINK_PARAM* Source;

        if (Param.Graph->Incoming.empty())
            continue;
        Edge = Param.Graph->Incoming[0];
        Source = SourceOf(Edge);
        if (Source == nullptr)
            continue;

        for (UINT Row = 0; Row < Param.Rows; Row++)
        {
            BOOL Direct = Param.Graph->Incoming.size() == 1 && HcLinkInOrder(Edge->SourceComponents) &&
                          HcLinkInOrder(Edge->DestinationComponents) && !Source->Owner->IsInput() && !Source->Owner->IsOutput();

            if (Direct)
            {
                const std::vector<HC_LINK_MAP>& Maps = Source->Owner->Maps[D3D10_SB_OPERAND_TYPE_OUTPUT];
                UINT Register = Source->FirstOutRegister + Row;
                const HC_LINK_REG& From = Source->Producer[Row];

                for (UINT Component = 0; Component < 4; Component++)
                {
                    if (!From.Live[Component])
                        continue;
                    if (Register >= Maps.size() || From.Order[Component] != Maps[Register].Component[Component])
                        Direct = FALSE;
                }
            }

            if (Direct)
                continue;
            if (FAILED(EnsureRegister(&Param.Producer[Row], Last, 4, FALSE, FALSE, Param.Consumer[Row].MinPrecision, FALSE)))
                return Fail(HC_LINK_E_TEMPS, HC_LINKER "not enough temporary registers (max=%u).", Profile->TempRegisters);
        }
    }

    return S_OK;
}

/* Opcodes whose first operand is a register they write */
static BOOL
HcLegacyWritesFirst(
    _In_ UINT Opcode)
{
    switch (Opcode)
    {
        case D3DSIO_NOP:
        case D3DSIO_CALL:
        case D3DSIO_CALLNZ:
        case D3DSIO_LOOP:
        case D3DSIO_RET:
        case D3DSIO_ENDLOOP:
        case D3DSIO_LABEL:
        case D3DSIO_DCL:
        case D3DSIO_REP:
        case D3DSIO_ENDREP:
        case D3DSIO_IF:
        case D3DSIO_IFC:
        case D3DSIO_ELSE:
        case D3DSIO_ENDIF:
        case D3DSIO_BREAK:
        case D3DSIO_BREAKC:
        case D3DSIO_TEXKILL:
        case D3DSIO_DEFB:
        case D3DSIO_DEFI:
        case D3DSIO_DEF:
        case D3DSIO_BREAKP:
            return FALSE;
    }

    return Opcode < D3DSIO_PHASE;
}

/* Checks the rules of the pixel shader validator that linked code can break, in the order it reports them */
VOID
HcGraphLinker::ValidateLegacy(
    _In_ UINT Token,
    _In_reads_(Count) const UINT* Operands,
    _In_ UINT Count)
{
    UINT Opcode = Token & D3DSI_OPCODE_MASK;
    UINT First = HcLegacyWritesFirst(Opcode) ? 1 : 0;
    UINT Mask = Count != 0 ? (Operands[0] & D3DSP_WRITEMASK_ALL) >> HC_LEGACY_SWIZZLE_SHIFT : 0;

    if (Profile->ProgramType != D3D10_SB_PIXEL_SHADER || Opcode == D3DSIO_DCL || Opcode == D3DSIO_DEF || Opcode == D3DSIO_DEFB ||
        Opcode == D3DSIO_DEFI || Opcode == HC_LEGACY_OPCODE_COMMENT || Opcode == HC_LEGACY_OPCODE_END)
    {
        return;
    }

    /* Pixel shaders have 32 c registers and 16 b and i registers */
    for (UINT Operand = First; Operand < Count; Operand++)
    {
        static const char* const Places[] = { "First source", "Second source", "Third source", "Fourth source" };
        UINT Type = HcLegacyRegisterType(Operands[Operand]);
        UINT Register = Operands[Operand] & HC_LEGACY_INDEX_MASK;
        UINT Limit = Type == D3DSPR_CONST ? 31 : (Type == D3DSPR_CONSTINT || Type == D3DSPR_CONSTBOOL ? 15 : MAXUINT);

        if (Register <= Limit || Operand - First >= ARRAYSIZE(Places))
            continue;
        Fail(HC_LINK_E_LEGACY_INVALID, HC_LINKER "validation error:  (%s param) Invalid register number: %u. Max allowed for this type is %u.",
             Count - First == 1 ? "Source" : Places[Operand - First], Register, Limit);
    }

    if (Profile->Minor == 0)
    {
        for (UINT Operand = First; Operand < Count; Operand++)
            CheckLegacyRead(Operands[Operand], LegacyReadLanes(Token, Operands, Operand));
    }

    if (First != 0 && Count != 0 && HcLegacyRegisterType(Operands[0]) == D3DSPR_COLOROUT)
    {
        for (UINT Operand = 1; Operand < Count; Operand++)
        {
            if (((Operands[Operand] & D3DVS_SWIZZLE_MASK) >> HC_LEGACY_SWIZZLE_SHIFT) != HC_LEGACY_IDENTITY_SWIZZLE)
                Fail(HC_LINK_E_LEGACY_INVALID, HC_LINKER "validation error:  Source parameter for instruction writing to oCn cannot use swizzles.");
        }
        if (Mask != 0xF)
        {
            Fail(HC_LINK_E_LEGACY_INVALID,
                 HC_LINKER "validation error:  Write to oCn register must use full writemask (equivalent to not specifying writemask at all).");
        }
    }

    /*
     * ps_2_0 texture reads may be dependent to the third order. A read is dependent when its
     * coordinate is a temp or it overwrites a temp, one order past what those temps hold.
     */
    if (Profile->Minor != 0 || Count == 0 || (First == 0 && Opcode != D3DSIO_TEXKILL))
        return;

    if (Opcode == D3DSIO_TEX || Opcode == D3DSIO_TEXKILL)
    {
        UINT Coordinate = Opcode == D3DSIO_TEX ? Operands[1] : Operands[0];
        BOOL Dependent = FALSE;
        UCHAR Order = 0;

        if (HcLegacyRegisterType(Coordinate) == D3DSPR_TEMP && (Coordinate & HC_LEGACY_INDEX_MASK) < LegacyLevels.size())
        {
            Dependent = TRUE;
            Order = LegacyLevels[Coordinate & HC_LEGACY_INDEX_MASK];
        }
        if (Opcode == D3DSIO_TEX && HcLegacyRegisterType(Operands[0]) == D3DSPR_TEMP &&
            (Operands[0] & HC_LEGACY_INDEX_MASK) < LegacyLevels.size() && LegacyWritten[Operands[0] & HC_LEGACY_INDEX_MASK] != 0)
        {
            Dependent = TRUE;
            Order = std::max(Order, LegacyLevels[Operands[0] & HC_LEGACY_INDEX_MASK]);
        }
        if (Dependent)
            Order++;

        if (Order > 3)
        {
            Fail(HC_LINK_E_LEGACY_INVALID, HC_LINKER "validation error:  Shader uses texture addressing operations in a dependency chain "
                                                     "that is too complex for the target shader model (ps_2_0) to handle.  ");
        }
        if (Opcode == D3DSIO_TEX && HcLegacyRegisterType(Operands[0]) == D3DSPR_TEMP && (Operands[0] & HC_LEGACY_INDEX_MASK) < LegacyLevels.size())
            LegacyLevels[Operands[0] & HC_LEGACY_INDEX_MASK] = Order;
        return;
    }

    if (HcLegacyRegisterType(Operands[0]) == D3DSPR_TEMP && (Operands[0] & HC_LEGACY_INDEX_MASK) < LegacyLevels.size())
    {
        UINT Register = Operands[0] & HC_LEGACY_INDEX_MASK;
        UCHAR Order = LegacyLevels[Register];

        /* The order a temp holds only grows, even when it is overwritten whole */
        for (UINT Operand = 1; Operand < Count; Operand++)
        {
            if (HcLegacyRegisterType(Operands[Operand]) == D3DSPR_TEMP && (Operands[Operand] & HC_LEGACY_INDEX_MASK) < LegacyLevels.size())
                Order = std::max(Order, LegacyLevels[Operands[Operand] & HC_LEGACY_INDEX_MASK]);
        }
        LegacyLevels[Register] = Order;
    }
}

VOID
HcGraphLinker::EmitLegacyInstruction(
    _In_ UINT Token,
    _In_reads_(Count) const UINT* Operands,
    _In_ UINT Count)
{
    ValidateLegacy(Token, Operands, Count);
    LegacyCode.push_back(Token);
    LegacyCode.insert(LegacyCode.end(), Operands, Operands + Count);

    if (Count != 0 && HcLegacyWritesFirst(Token & D3DSI_OPCODE_MASK) && HcLegacyRegisterType(Operands[0]) == D3DSPR_TEMP &&
        (Operands[0] & HC_LEGACY_INDEX_MASK) < LegacyWritten.size())
    {
        LegacyWritten[Operands[0] & HC_LEGACY_INDEX_MASK] |= (UCHAR)((Operands[0] & D3DSP_WRITEMASK_ALL) >> HC_LEGACY_SWIZZLE_SHIFT);
    }
}

/* Reports a read of temp components nothing wrote, which the ps_2_0 validator refuses */
VOID
HcGraphLinker::CheckLegacyRead(
    _In_ UINT Source,
    _In_ UINT Lanes)
{
    static const char* const Names[4] = { "r/x/0", "g/y/1", "b/z/2", "a/w/3" };
    UINT Register = Source & HC_LEGACY_INDEX_MASK;
    UINT Missing = 0;
    UINT Count = 0;
    std::string Detail;

    if (HcLegacyRegisterType(Source) != D3DSPR_TEMP || Register >= LegacyWritten.size())
        return;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        UINT Component = (Source >> (HC_LEGACY_SWIZZLE_SHIFT + 2 * Lane)) & 3;

        if ((Lanes & (1u << Lane)) && !(LegacyWritten[Register] & (1u << Component)))
            Missing |= 1u << Component;
    }
    if (Missing == 0)
        return;

    for (UINT Component = 0; Component < 4; Component++)
    {
        if (Missing & (1u << Component))
            Count++;
        Detail += HcFormat("%s%s%s", Component != 0 ? " " : "", (Missing & (1u << Component)) ? "*" : "", Names[Component]);
    }
    Fail(HC_LINK_E_LEGACY_INVALID, HC_LINKER "validation error:  Read of uninitialized component%s(*) in r%u: %s", Count > 1 ? "s" : "",
         Register, Detail.c_str());
}

/* Source lanes a ps_2_0 instruction reads from operand Index */
UINT
HcGraphLinker::LegacyReadLanes(
    _In_ UINT Token,
    _In_reads_(Index + 1) const UINT* Operands,
    _In_ UINT Index)
{
    UINT Mask = (Operands[0] & D3DSP_WRITEMASK_ALL) >> HC_LEGACY_SWIZZLE_SHIFT;

    switch (Token & D3DSI_OPCODE_MASK)
    {
        case D3DSIO_RCP:
        case D3DSIO_RSQ:
        case D3DSIO_EXP:
        case D3DSIO_LOG:
        case D3DSIO_POW:
        case D3DSIO_SINCOS:
            return 0x1;
        case D3DSIO_DP3:
        case D3DSIO_CRS:
        case D3DSIO_NRM:
        case D3DSIO_M3x2:
        case D3DSIO_M3x3:
        case D3DSIO_M3x4:
            return 0x7;
        case D3DSIO_DP4:
        case D3DSIO_M4x3:
        case D3DSIO_M4x4:
            return 0xF;
        case D3DSIO_DP2ADD:
            return Index == 3 ? 0x1 : 0x3;
        case D3DSIO_TEXKILL:
            return Mask;
        case D3DSIO_TEX:
        {
            UINT Sampler = Operands[2] & HC_LEGACY_INDEX_MASK;
            UINT Dimension = 0;

            if (Index != 1)
                return 0;
            if (Token & (D3DSI_TEXLD_PROJECT | D3DSI_TEXLD_BIAS))
                return 0xF;
            if (Sampler < LegacySamplers.size() && LegacySamplers[Sampler].Resource < Linker->ResourceViews.size())
                Dimension = Linker->ResourceViews[LegacySamplers[Sampler].Resource].Dimension;
            return Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D ? 0x3 : 0x7;
        }
    }

    return Mask;
}

VOID
HcGraphLinker::EmitLegacyMov(
    _In_ const HC_LINK_REG& Destination,
    _In_reads_(4) const UCHAR* DestinationLanes,
    _In_ const HC_LINK_REG& Source,
    _In_reads_(4) const UCHAR* SourceLanes)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    UINT Token = D3DSIO_MOV | (2 << D3DSI_INSTLENGTH_SHIFT);
    UINT DestinationType = HcLegacyType(Destination.Type, Pixel);
    UINT SourceType = HcLegacyType(Source.Type, Pixel);
    UCHAR Read[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };
    UINT Written[4] = { HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT, HC_NO_COMPONENT };
    UINT Lanes = 0;
    UINT Mask = 0;
    UINT Operands[2];

    /* Source lane k of the edge is component Order[k] of the register holding the value */
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (SourceLanes[Lane] != HC_NO_COMPONENT)
            Lanes++;
    }
    for (UINT Lane = 0; Lane < Lanes; Lane++)
        Read[Lane] = Source.Order[SourceLanes[Lane] & 3];

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (DestinationLanes[Lane] != HC_NO_COMPONENT)
            Mask |= 1u << DestinationLanes[Lane];
    }

    if (Profile->Swizzles)
    {
        Operands[0] = HcLegacyDestination(Destination.Index, DestinationType, Mask & 0xFF);
        Operands[1] = HcLegacySource(Source.Index, SourceType, HcLegacySwizzleByte(Read));
        EmitLegacyInstruction(Token, Operands, 2);
        return;
    }

    /* ps_2_0 sources only take a few swizzles, so the copy may need several movs */
    {
        UINT Count = 0;
        UCHAR Choices[4];
        UCHAR Masks[4];
        UINT Pieces = 0;
        UINT Active = 0;

        for (UINT Component = 0; Component < 4; Component++)
        {
            if (Mask & (1u << Component))
                Written[Count++] = Component;
        }

        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (Read[Lane] != HC_NO_COMPONENT)
                Active++;
        }

        /* Tries to cover the lanes picked by Pick with one allowed swizzle */
        auto Cover = [&](UCHAR Pick) -> BOOL
        {
            for (UINT Choice = 0; Choice < ARRAYSIZE(HcPs20Swizzles); Choice++)
            {
                BOOL Fits = TRUE;

                for (UINT Lane = 0; Lane < 4; Lane++)
                {
                    if ((Pick & (1u << Lane)) && Read[Lane] != HcPs20Swizzles[Choice][Written[Lane] & 3])
                        Fits = FALSE;
                }
                if (!Fits)
                    continue;

                if (Pieces < ARRAYSIZE(Choices))
                {
                    Choices[Pieces] = (UCHAR)Choice;
                    Masks[Pieces] = 0;
                    for (UINT Lane = 0; Lane < 4; Lane++)
                    {
                        if (Pick & (1u << Lane))
                            Masks[Pieces] |= (UCHAR)(1u << Written[Lane]);
                    }
                }
                Pieces++;
                return TRUE;
            }
            return FALSE;
        };

        /* Covers Pick and the rest of All; with Split a rest that does not fit goes one lane at a time, highest first */
        auto CoverPair = [&](UCHAR Pick, UCHAR All, BOOL Split) -> BOOL
        {
            UCHAR Rest = All & ~Pick;

            if (!Cover(Pick))
                return FALSE;
            if (!Split)
                return Cover(Rest);
            if (Cover(Rest))
                return TRUE;
            for (UINT Lane = 4; Lane-- > 0;)
            {
                if (Rest & (1u << Lane))
                    Cover((UCHAR)(1u << Lane));
            }
            return TRUE;
        };

        switch (Active)
        {
            case 4:
            {
                static const UCHAR Triples[] = { 0x7, 0xB, 0xD, 0xE };
                static const UCHAR Pairs[] = { 0x3, 0x5, 0x6, 0x9, 0xA, 0xC };
                BOOL Done = Cover(0xF);

                for (UINT Index = 0; !Done && Index < ARRAYSIZE(Triples); Index++)
                {
                    if (Cover(Triples[Index]))
                        Done = Cover(0xF & ~Triples[Index]);
                }
                for (UINT Index = 0; !Done && Index < ARRAYSIZE(Pairs); Index++)
                    Done = CoverPair(Pairs[Index], 0xF, TRUE);
                if (!Done)
                {
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        Cover((UCHAR)(1u << Lane));
                }
                break;
            }
            case 3:
            {
                static const UCHAR Pairs[] = { 0x3, 0x5, 0x6 };
                BOOL Done = Cover(0x7);

                for (UINT Index = 0; !Done && Index < ARRAYSIZE(Pairs); Index++)
                    Done = CoverPair(Pairs[Index], 0x7, FALSE);
                if (!Done)
                {
                    for (UINT Lane = 0; Lane < 3; Lane++)
                        Cover((UCHAR)(1u << Lane));
                }
                break;
            }
            case 2:
                if (!Cover(0x3))
                {
                    Cover(0x1);
                    Cover(0x2);
                }
                break;
            case 1:
                Cover(0x1);
                break;
        }

        for (UINT Piece = 0; Piece < Pieces && Piece < ARRAYSIZE(Choices); Piece++)
        {
            Operands[0] = HcLegacyDestination(Destination.Index, DestinationType, Masks[Piece]);
            Operands[1] = HcLegacySource(Source.Index, SourceType, HcLegacySwizzleByte(HcPs20Swizzles[Choices[Piece]]));
                EmitLegacyInstruction(Token, Operands, 2);
        }
    }
}

VOID
HcGraphLinker::EmitPositionOffset(
    _In_ const HC_LINK_REG& Source)
{
    UINT Type = HcLegacyType(Source.Type, Profile->ProgramType == D3D10_SB_PIXEL_SHADER);
    UINT Operands[4];

    /* oPos.xy = pos.xy + c0.xy * pos.w, the rest copied as is */
    Operands[0] = HcLegacyDestination(0, D3DSPR_RASTOUT, 0x3);
    Operands[1] = HcLegacySource(Source.Index, Type, 0xFF);
    Operands[2] = HcLegacySource(0, D3DSPR_CONST, HC_LEGACY_IDENTITY_SWIZZLE);
    Operands[3] = HcLegacySource(Source.Index, Type, HC_LEGACY_IDENTITY_SWIZZLE);
    EmitLegacyInstruction(D3DSIO_MAD | (4 << D3DSI_INSTLENGTH_SHIFT), Operands, 4);

    Operands[0] = HcLegacyDestination(0, D3DSPR_RASTOUT, 0xC);
    Operands[1] = HcLegacySource(Source.Index, Type, HC_LEGACY_IDENTITY_SWIZZLE);
    EmitLegacyInstruction(D3DSIO_MOV | (2 << D3DSI_INSTLENGTH_SHIFT), Operands, 2);
}

VOID
HcGraphLinker::EmitLegacyNodeMovs(
    _In_ HC_LINK_NODE* Node)
{
    for (HC_LINK_PARAM& Param : Node->Params)
    {
        if (!(Param.Flags & D3D_PF_IN))
            continue;

        for (const HC_GRAPH_EDGE* Edge : Param.Graph->Incoming)
        {
            HC_LINK_PARAM* Source = SourceOf(Edge);

            if (Source == nullptr)
                continue;

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                const HC_LINK_REG& From = Source->Producer[Row];

                if (!Param.Consumer[Row].Valid)
                    continue;

                if (!Node->IsInput() && !Node->IsOutput() && !Param.ConsumerShared[Row])
                    EmitLegacyMov(Param.Consumer[Row], Edge->DestinationComponents, From, Edge->SourceComponents);

                if (!Node->IsOutput() || Source->ProducerShared[Row])
                    continue;
                if (Param.Rules->SystemValue == D3D_NAME_POSITION)
                    EmitPositionOffset(From);
                else if (Param.Producer[Row].Valid)
                    EmitLegacyMov(Param.Producer[Row], Edge->DestinationComponents, From, Edge->SourceComponents);
                else
                    EmitLegacyMov(Param.Consumer[Row], Edge->DestinationComponents, From, Edge->SourceComponents);
            }
        }
    }
}

HRESULT
HcGraphLinker::RemapLegacyOperand(
    _In_ const HC_LINK_NODE* Node,
    _In_ UINT Opcode,
    _In_ UINT Index,
    _Inout_ UINT* Token)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    UINT Register = *Token & HC_LEGACY_INDEX_MASK;
    UINT Kind;

    switch (HcLegacyRegisterType(*Token))
    {
        case D3DSPR_TEMP:
        {
            const std::vector<HC_LINK_MAP>& Maps = Node->Maps[D3D10_SB_OPERAND_TYPE_TEMP];
            UINT Last = Register + (Index == 2 ? HcLegacyMatrixRows(Opcode) : 0);
            UINT Value = *Token;

            /* A matrix row read walks every row it covers and keeps the last one */
            for (UINT Row = Register; Row <= Last; Row++)
            {
                if (Row >= Maps.size())
                    return E_FAIL;
                Value = ((Maps[Row].Register | (Value & ~HC_LEGACY_INDEX_MASK)) & HC_LEGACY_NOT_TYPE) |
                        HcLegacyPlacedBits(Maps[Row].Type, Pixel);
                Value = HcLegacyRemapSwizzle(Value, Maps[Row].Component);
            }
            *Token = Value;
            return S_OK;
        }
        case D3DSPR_INPUT:
            if (!Pixel)
            {
                const std::vector<HC_LINK_MAP>& Maps = Node->Maps[D3D10_SB_OPERAND_TYPE_INPUT];
                UINT Value;

                if (Register >= Maps.size())
                    return E_FAIL;
                Value = (Maps[Register].Register | (*Token & ~HC_LEGACY_INDEX_MASK)) & HC_LEGACY_NOT_TYPE;
                Value |= HcLegacyTypeBits(HcLegacyType(Maps[Register].Type, Pixel));
                *Token = HcLegacyRemapSwizzle(Value, Maps[Register].Component);
            }
            return S_OK;
        case D3DSPR_TEXTURE:
            if (Pixel)
            {
                const std::vector<HC_LINK_MAP>& Maps = Node->Maps[D3D10_SB_OPERAND_TYPE_INPUT];
                UINT Value;

                if (Register >= Maps.size())
                    return E_FAIL;
                Value = (Maps[Register].Register | (*Token & ~HC_LEGACY_INDEX_MASK)) & HC_LEGACY_NOT_TYPE;
                Value |= HcLegacyPlacedBits(Maps[Register].Type, Pixel);
                *Token = HcLegacyRemapSwizzle(Value, Maps[Register].Component);
            }
            return S_OK;
        case D3DSPR_TEXCRDOUT:
        {
            const std::vector<HC_LINK_MAP>& Maps = Node->Maps[D3D10_SB_OPERAND_TYPE_OUTPUT];
            UINT Value;

            if (Register >= Maps.size())
                return E_FAIL;
            Value = (Maps[Register].Register | (*Token & ~HC_LEGACY_INDEX_MASK)) & HC_LEGACY_NOT_TYPE;
            *Token = Value | HcLegacyTypeBits(HcLegacyType(Maps[Register].Type, Pixel));
            return S_OK;
        }
        case D3DSPR_SAMPLER:
            if (Register >= Node->LegacySamplers.size())
                return E_FAIL;
            *Token = Node->LegacySamplers[Register] | (*Token & ~HC_LEGACY_INDEX_MASK);
            return S_OK;
        case D3DSPR_CONST:
            Kind = HcLegacyVectors;
            break;
        case D3DSPR_CONSTBOOL:
            Kind = HcLegacyBools;
            break;
        case D3DSPR_CONSTINT:
            Kind = HcLegacyInts;
            break;
        case D3DSPR_CONST2:
        case D3DSPR_CONST3:
        case D3DSPR_CONST4:
        case D3DSPR_MISCTYPE:
        case D3DSPR_LABEL:
            return E_FAIL;
        default:
            return S_OK;
    }

    {
        const std::vector<UINT>& Remap = Node->LegacyConstants[Kind];
        UINT Id = Register < Remap.size() ? Remap[Register] : MAXUINT;

        if (Id >= LegacyOrder[Kind].size())
            return E_FAIL;
        *Token = LegacyOrder[Kind][Id] | (*Token & ~HC_LEGACY_INDEX_MASK);
    }
    return S_OK;
}

HRESULT
HcGraphLinker::EmitLegacyFunction(
    _In_ HC_LINK_NODE* Node)
{
    const UINT* Tokens = (const UINT*)(Node->Legacy + HcReadUint(Node->Legacy + HC_AON9_CODE_OFFSET));
    UINT Length = HcReadUint(Node->Legacy + HC_AON9_CODE_SIZE) / sizeof(UINT);
    HRESULT hr;

    if (!HcLegacyIsPixelCode(Tokens[0]) && !HcLegacyIsVertexCode(Tokens[0]))
        return E_FAIL;

    HcLegacyCursor Cursor(Tokens, Length);

    while (Cursor.Next(D3DSIO_RET))
    {
        UINT Count = std::min<UINT>(Cursor.Count, ARRAYSIZE(Cursor.Operands));

        switch (Cursor.Opcode)
        {
            case D3DSIO_CALL:
            case D3DSIO_CALLNZ:
            case D3DSIO_LABEL:
                return E_FAIL;
            case D3DSIO_DCL:
            case D3DSIO_DEFB:
            case D3DSIO_DEFI:
            case D3DSIO_TEXCOORD:
            case D3DSIO_DEF:
            case HC_LEGACY_OPCODE_COMMENT:
            case HC_LEGACY_OPCODE_END:
                continue;
        }

        for (UINT Operand = 0; Operand < Count; Operand++)
        {
            hr = RemapLegacyOperand(Node, Cursor.Opcode, Operand, &Cursor.Operands[Operand]);
            if (FAILED(hr))
                return hr;
        }

        EmitLegacyInstruction(Cursor.Token, Cursor.Operands, Count);
    }

    return S_OK;
}

HRESULT
HcGraphLinker::EmitLegacyDefinitions(VOID)
{
    static const struct
    {
        UINT Table;
        UINT Source;
        UINT Error;
        const char* Name;
    } Kinds[] =
    {
        { HcLegacyVectors, HcLegacyLiteralVector, HC_LINK_E_LEGACY_DEFC, "defc" },
        { HcLegacyBools, HcLegacyLiteralBool, HC_LINK_E_LEGACY_DEFB, "defb" },
        { HcLegacyInts, HcLegacyLiteralInt, HC_LINK_E_LEGACY_DEFI, "defi" },
    };

    for (const auto& Kind : Kinds)
    {
        const std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Kind.Table];
        UINT Limit = Kind.Table == HcLegacyVectors ? Profile->LegacyConstants :
                     (Kind.Table == HcLegacyBools ? Profile->LegacyBoolConstants : Profile->LegacyIntConstants);
        UINT Count = 0;

        for (const HC_LEGACY_CONSTANT& Constant : Constants)
        {
            if (Constant.Source == Kind.Source)
                Count++;
        }
        if (Count > Limit)
        {
            Fail(Kind.Error, HC_LINKER "the shader requires %u %s constants, which exceeds the allowed limit of %u", Count, Kind.Name,
                 Limit);
            return E_FAIL;
        }

        for (UINT Position = 0; Position < Constants.size(); Position++)
        {
            const HC_LEGACY_CONSTANT& Constant = Constants[Position];
            UINT Operands[5];

            if (Constant.Source != Kind.Source)
                continue;

            switch (Kind.Table)
            {
                case HcLegacyVectors:
                    Operands[0] = HcLegacyDestination(Position, D3DSPR_CONST, 0xF);
                    memcpy(&Operands[1], Constant.Data, sizeof(Constant.Data));
                    EmitLegacyInstruction(D3DSIO_DEF | (5 << D3DSI_INSTLENGTH_SHIFT), Operands, 5);
                    break;
                case HcLegacyBools:
                    Operands[0] = HcLegacyDestination(Position, D3DSPR_CONSTBOOL, 0xF);
                    Operands[1] = Constant.Data[0];
                    EmitLegacyInstruction(D3DSIO_DEFB | (2 << D3DSI_INSTLENGTH_SHIFT), Operands, 2);
                    break;
                default:
                    Operands[0] = HcLegacyDestination(Position, D3DSPR_CONSTINT, 0xF);
                    memcpy(&Operands[1], Constant.Data, sizeof(Constant.Data));
                    EmitLegacyInstruction(D3DSIO_DEFI | (5 << D3DSI_INSTLENGTH_SHIFT), Operands, 5);
                    break;
            }
        }
    }

    return S_OK;
}

VOID
HcGraphLinker::EmitLegacyDeclarations(VOID)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    UCHAR Masks[32] = {};
    UINT Precisions[32] = {};
    const HC_LINK_NODE& Input = Nodes.front();

    for (UINT Index = 1; Index < Input.Params.size(); Index++)
    {
        const HC_LINK_PARAM& Param = Input.Params[Index];

        for (UINT Row = 0; Row < Param.Rows; Row++)
        {
            const HC_LINK_REG& Reg = Param.Producer[Row];
            UINT Mask = Reg.LiveMask();

            if (!Reg.Valid || Mask == 0 || Param.Rules->Kind == D3D_NAME_POSITION || Reg.Index >= ARRAYSIZE(Masks))
                continue;
            Masks[Reg.Index] |= (UCHAR)Mask;
            Precisions[Reg.Index] = HcLegacyPrecision(Param.Type);
        }
    }

    for (UINT Register = 0; Register < ARRAYSIZE(Masks); Register++)
    {
        UINT Operands[2];

        if (Masks[Register] == 0)
            continue;

        if (Pixel)
        {
            Operands[0] = 0x80000000;
            Operands[1] = HcLegacyDestination(Register, D3DSPR_TEXTURE, Masks[Register]) | (Precisions[Register] << D3DSP_MIN_PRECISION_SHIFT);
        }
        else
        {
            /* Vertex inputs are all declared as texture coordinates of their own register number */
            Operands[0] = 0x80000000 | D3DDECLUSAGE_TEXCOORD | (Register << D3DSP_DCL_USAGEINDEX_SHIFT);
            Operands[1] = HcLegacyDestination(Register, D3DSPR_INPUT, 0xF) | (Precisions[Register] << D3DSP_MIN_PRECISION_SHIFT);
        }
        EmitLegacyInstruction(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT), Operands, 2);
    }

    for (UINT Slot = 0; Slot < LegacySamplers.size(); Slot++)
    {
        UINT Resource = LegacySamplers[Slot].Resource;
        UINT Texture = D3DSTT_UNKNOWN;
        UINT Operands[2];

        if (Resource == MAXUINT)
            continue;

        if (Resource < Linker->ResourceViews.size())
        {
            switch (Linker->ResourceViews[Resource].Dimension)
            {
                case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D:
                    Texture = D3DSTT_2D;
                    break;
                case D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D:
                    Texture = D3DSTT_VOLUME;
                    break;
                case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE:
                    Texture = D3DSTT_CUBE;
                    break;
            }
        }

        Operands[0] = 0x80000000 | Texture;
        Operands[1] = HcLegacyDestination(Slot, D3DSPR_SAMPLER, 0xF);
        EmitLegacyInstruction(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT), Operands, 2);
    }
}

HRESULT
HcGraphLinker::EmitLegacyCode(VOID)
{
    BOOL Pixel = Profile->ProgramType == D3D10_SB_PIXEL_SHADER;
    UCHAR Identity[4] = { 0, 1, 2, 3 };
    HRESULT hr;

    LegacyCode.clear();
    LegacyWritten.assign(Profile->TempRegisters, 0);
    LegacyLevels.assign(Profile->TempRegisters, 0);
    LegacyCode.push_back((Pixel ? 0xFFFF0000 : 0xFFFE0000) | (Profile->Major << 8) | Profile->Minor);

    hr = EmitLegacyDefinitions();
    if (FAILED(hr))
        return hr;
    EmitLegacyDeclarations();

    for (UINT Position = 1; Position + 1 < Nodes.size(); Position++)
    {
        EmitLegacyNodeMovs(&Nodes[Position]);
        hr = EmitLegacyFunction(&Nodes[Position]);
        if (FAILED(hr))
            return hr;
    }
    EmitLegacyNodeMovs(&Nodes.back());

    /* Pixel outputs staged in temps are copied out last */
    if (Pixel)
    {
        for (UINT Index = 1; Index < Nodes.back().Params.size(); Index++)
        {
            const HC_LINK_PARAM& Param = Nodes.back().Params[Index];

            for (UINT Row = 0; Row < Param.Rows; Row++)
            {
                if (Param.Producer[Row].Valid)
                    EmitLegacyMov(Param.Consumer[Row], Identity, Param.Producer[Row], Identity);
            }
        }
    }

    LegacyCode.push_back(D3DSIO_END);

    /* Any error this linker ever reported, validation ones included, fails the level 9 code */
    return Linker->Reported ? E_FAIL : S_OK;
}

HRESULT
HcGraphLinker::EmitLegacy(
    _Inout_ HcContainerWriter* Writer)
{
    BOOL Vertex = Profile->ProgramType == D3D10_SB_VERTEX_SHADER;
    UINT Vectors;
    UINT Bools;
    UINT Ints;
    UINT SamplerCount = 0;
    UINT Total;
    UINT Offset;
    UINT CodeSize;
    std::vector<BYTE> Chunk;
    HRESULT hr;

    auto Put16 = [&](UINT At, UINT Value)
    {
        if (At + 2 <= Chunk.size())
        {
            Chunk[At] = (BYTE)Value;
            Chunk[At + 1] = (BYTE)(Value >> 8);
        }
    };
    auto Put32 = [&](UINT At, UINT Value)
    {
        Put16(At, Value & 0xFFFF);
        Put16(At + 2, Value >> 16);
    };

    hr = EmitLegacyCode();
    if (FAILED(hr))
        return hr;

    CodeSize = (UINT)(LegacyCode.size() * sizeof(UINT));
    Vectors = (UINT)Linker->ClipPlanes.size() + CountLegacyRanges(HcLegacyVectors);
    Bools = CountLegacyRanges(HcLegacyBools);
    Ints = CountLegacyRanges(HcLegacyInts);
    for (const HC_LEGACY_SAMPLER& Sampler : LegacySamplers)
    {
        if (Sampler.Sampler != MAXUINT)
            SamplerCount++;
    }

    Total = HC_AON9_HEADER_SIZE + HC_AON9_VECTOR_SIZE * Vectors + HC_AON9_SCALAR_SIZE * (Bools + Ints) +
            HC_AON9_SAMPLER_SIZE * SamplerCount + HC_AON9_RUNTIME_SIZE * (Vertex ? 1 : 0) + CodeSize;

    /* Tables are laid out from the counts; entries past a short table run into the next one */
    Chunk.assign(Total + 4 * HC_AON9_SCALAR_SIZE * (LegacyConstants[HcLegacyBools].size() + LegacyConstants[HcLegacyInts].size()) +
                     HC_AON9_VECTOR_SIZE * LegacyConstants[HcLegacyVectors].size(),
                 0);
    Put32(0, Total);

    /* c register ranges backed by constant buffers, then the clip planes */
    Offset = HC_AON9_HEADER_SIZE;
    Put16(HC_AON9_VECTORS, Vectors);
    Put16(HC_AON9_VECTORS + 2, Offset);
    {
        const std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[HcLegacyVectors];
        UINT Written = 0;

        for (UINT Position = 0; Position < Constants.size(); Position++)
        {
            const HC_LEGACY_CONSTANT& Base = Constants[Position];
            UINT At = Offset + HC_AON9_VECTOR_SIZE * Written;
            UINT Target = Position;
            UINT Registers = Base.Data[2];

            if (Base.Source != HcLegacyBufferVector)
                continue;
            while (Position + 1 < Constants.size() && HcLegacyContinuesRun(Base, Constants[Position + 1], Position))
            {
                Position++;
                Registers++;
            }
            Put16(At, Base.Data[0]);
            Put16(At + 2, Base.Data[1]);
            Put16(At + 4, Registers);
            Put16(At + 6, Target);
            Put32(At + 8, Base.Data[3]);
            Written++;
        }

        for (UINT Plane = 0; Plane < Linker->ClipPlanes.size(); Plane++)
        {
            UINT At = Offset + HC_AON9_VECTOR_SIZE * Written;

            Put16(At, Linker->ClipPlanes[Plane].Slot);
            Put16(At + 2, Linker->ClipPlanes[Plane].Entry);
            Put16(At + 4, 1);
            Put16(At + 6, HC_AON9_CLIP_TARGET + Plane);
            Put32(At + 8, 0);
            Written++;
        }
    }
    Offset += HC_AON9_VECTOR_SIZE * Vectors;

    /* b and i registers backed by constant buffers */
    for (UINT Kind = HcLegacyBools; Kind <= HcLegacyInts; Kind++)
    {
        const std::vector<HC_LEGACY_CONSTANT>& Constants = LegacyConstants[Kind];
        UINT Field = Kind == HcLegacyBools ? HC_AON9_BOOLS : HC_AON9_INTS;
        UINT Source = Kind == HcLegacyBools ? HcLegacyBufferBool : HcLegacyBufferInt;
        UINT Written = 0;

        Put16(Field, Kind == HcLegacyBools ? Bools : Ints);
        Put16(Field + 2, Offset);
        for (UINT Position = 0; Position < Constants.size(); Position++)
        {
            const HC_LEGACY_CONSTANT& Constant = Constants[Position];
            UINT At = Offset + HC_AON9_SCALAR_SIZE * Written;

            if (Constant.Source != Source)
                continue;
            Put16(At, Constant.Data[0] & 0xFFFF);
            Put16(At + 2, Constant.Data[1]);
            Put16(At + 4, Constant.Data[0] >> 16);
            Put16(At + 6, Position);
            Written++;
        }
        Offset += HC_AON9_SCALAR_SIZE * (Kind == HcLegacyBools ? Bools : Ints);
    }

    /* s registers with the sampler and resource each combines */
    Put16(HC_AON9_SAMPLERS, SamplerCount);
    Put16(HC_AON9_SAMPLERS + 2, Offset);
    {
        UINT Written = 0;

        for (const HC_LEGACY_SAMPLER& Sampler : LegacySamplers)
        {
            UINT At = Offset + HC_AON9_SAMPLER_SIZE * Written;

            if (Sampler.Resource == MAXUINT)
                continue;
            if (At + HC_AON9_SAMPLER_SIZE <= Chunk.size())
            {
                Chunk[At] = (BYTE)Sampler.Resource;
                Chunk[At + 1] = (BYTE)Sampler.Sampler;
                Chunk[At + 2] = (BYTE)Written;
                Chunk[At + 3] = 0;
            }
            Written++;
        }
    }
    Offset += HC_AON9_SAMPLER_SIZE * SamplerCount;

    /* Vertex shaders get the position offset in c0 from the runtime */
    Put16(HC_AON9_RUNTIME, Vertex ? 1 : 0);
    Put16(HC_AON9_RUNTIME + 2, Offset);
    if (Vertex)
        Put32(Offset, 0);
    Offset += HC_AON9_RUNTIME_SIZE * (Vertex ? 1 : 0);

    memcpy(&Chunk[Offset], LegacyCode.data(), CodeSize);
    Put32(4, LegacyCode[0] & 0xFFFFFF00);
    Put32(HC_AON9_CODE_SIZE, CodeSize);
    Put32(HC_AON9_CODE_OFFSET, Offset);

    Chunk.resize(Total);
    return Writer->Add(HC_TAG_AON9, Chunk.data(), Total);
}
