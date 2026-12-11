/*
 * PROJECT:     ReactX WARP
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 shader models 1 to 3, translated into WARP programs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "d3d9.hpp"

/*
 * WARP temps a translated program uses. Direct3D 9 registers of every file live in temps,
 * so relative addressing of inputs and outputs is relative addressing of temps.
 */
static constexpr UINT RxWarp9TempOutput = 32;       /* vertex outputs: 13 */
static constexpr UINT RxWarp9TempAddress = 45;
static constexpr UINT RxWarp9TempPredicate = 47;
static constexpr UINT RxWarp9TempLoop = 48;         /* aL of each loop depth */
static constexpr UINT RxWarp9TempCounter = 52;      /* count and step of each loop depth */
static constexpr UINT RxWarp9TempScratch = 56;      /* eight, reused by every instruction */
static constexpr UINT RxWarp9TempInput = 64;        /* inputs: 16 */
static constexpr UINT RxWarp9TempCoord = 66;        /* ps 1.4 and 2.x texture coordinates t# */
static constexpr UINT RxWarp9TempPosition = 74;     /* vPos */
static constexpr UINT RxWarp9TempFace = 75;         /* vFace */
static constexpr UINT RxWarp9TempMatrix = 76;       /* ps 1.x texm3x* rows */
static constexpr UINT RxWarp9TempTexture = 80;      /* ps 1.1 to 1.3 t# */
static constexpr UINT RxWarp9TempColor = 88;        /* oC# */
static constexpr UINT RxWarp9TempDepth = 92;
static constexpr UINT RxWarp9TempScratchHigh = 93;  /* three more scratch */
static constexpr UINT RxWarp9TempCount = 96;

/* Constant buffers every translated stage reads */
static constexpr UINT RxWarp9BufferFloat = 0;
static constexpr UINT RxWarp9BufferInteger = 1;
static constexpr UINT RxWarp9BufferBoolean = 2;
static constexpr UINT RxWarp9BufferExtra = 3;

static constexpr UINT RxWarp9One = 0x3F800000;

/* One parameter token, with the address register that indexes it */
typedef struct _RX_WARP9_PARAM
{
    UINT Token;
    UINT Type;
    UINT Number;
    BOOLEAN Relative;
    UINT RelativeToken;     /* zero for vs 1.x, where a0.x is implied */
} RX_WARP9_PARAM;

typedef struct _RX_WARP9_OP
{
    UINT Token;
    UINT Opcode;
    BOOLEAN HasDestination;
    BOOLEAN Predicated;
    UINT SourceCount;
    RX_WARP9_PARAM Destination;
    RX_WARP9_PARAM Predicate;
    RX_WARP9_PARAM Sources[4];
    UINT Literal[4];        /* def values, or the dcl token */
} RX_WARP9_OP;

static
UINT
RxWarp9RegisterType(
    _In_ UINT Token)
{
    return ((Token & D3DSP_REGTYPE_MASK) >> D3DSP_REGTYPE_SHIFT) | ((Token & D3DSP_REGTYPE_MASK2) >> D3DSP_REGTYPE_SHIFT2);
}

/* Destination and source counts of model 1 instructions, which carry no length */
static
BOOLEAN
RxWarp9Shape(
    _In_ UINT Opcode,
    _In_ BOOLEAN Pixel,
    _In_ UINT Major,
    _In_ UINT Minor,
    _Out_ BOOLEAN *Destination,
    _Out_ UINT *Sources)
{
    BOOLEAN Ps14 = Pixel && Major == 1 && Minor >= 4;

    *Destination = TRUE;
    *Sources = 0;
    switch (Opcode)
    {
        case D3DSIO_NOP:
        case D3DSIO_RET:
        case D3DSIO_ENDLOOP:
        case D3DSIO_ENDREP:
        case D3DSIO_ELSE:
        case D3DSIO_ENDIF:
        case D3DSIO_BREAK:
        case D3DSIO_PHASE:
            *Destination = FALSE;
            break;
        case D3DSIO_CALL:
        case D3DSIO_LABEL:
        case D3DSIO_REP:
        case D3DSIO_IF:
        case D3DSIO_BREAKP:
            *Destination = FALSE;
            *Sources = 1;
            break;
        case D3DSIO_CALLNZ:
        case D3DSIO_LOOP:
        case D3DSIO_IFC:
        case D3DSIO_BREAKC:
            *Destination = FALSE;
            *Sources = 2;
            break;
        case D3DSIO_MOV:
        case D3DSIO_RCP:
        case D3DSIO_RSQ:
        case D3DSIO_EXP:
        case D3DSIO_LOG:
        case D3DSIO_LIT:
        case D3DSIO_FRC:
        case D3DSIO_ABS:
        case D3DSIO_NRM:
        case D3DSIO_MOVA:
        case D3DSIO_EXPP:
        case D3DSIO_LOGP:
        case D3DSIO_DSX:
        case D3DSIO_DSY:
        case D3DSIO_TEXBEM:
        case D3DSIO_TEXBEML:
        case D3DSIO_TEXREG2AR:
        case D3DSIO_TEXREG2GB:
        case D3DSIO_TEXREG2RGB:
        case D3DSIO_TEXM3x2PAD:
        case D3DSIO_TEXM3x2TEX:
        case D3DSIO_TEXM3x3PAD:
        case D3DSIO_TEXM3x3TEX:
        case D3DSIO_TEXM3x3VSPEC:
        case D3DSIO_TEXDP3TEX:
        case D3DSIO_TEXM3x2DEPTH:
        case D3DSIO_TEXDP3:
        case D3DSIO_TEXM3x3:
            *Sources = 1;
            break;
        case D3DSIO_SINCOS:
            *Sources = (Major >= 3) ? 1 : 3;
            break;
        case D3DSIO_ADD:
        case D3DSIO_SUB:
        case D3DSIO_MUL:
        case D3DSIO_DP3:
        case D3DSIO_DP4:
        case D3DSIO_MIN:
        case D3DSIO_MAX:
        case D3DSIO_SLT:
        case D3DSIO_SGE:
        case D3DSIO_DST:
        case D3DSIO_M4x4:
        case D3DSIO_M4x3:
        case D3DSIO_M3x4:
        case D3DSIO_M3x3:
        case D3DSIO_M3x2:
        case D3DSIO_POW:
        case D3DSIO_CRS:
        case D3DSIO_TEXM3x3SPEC:
        case D3DSIO_BEM:
        case D3DSIO_SETP:
        case D3DSIO_TEXLDL:
            *Sources = 2;
            break;
        case D3DSIO_MAD:
        case D3DSIO_LRP:
        case D3DSIO_SGN:
        case D3DSIO_CND:
        case D3DSIO_CMP:
        case D3DSIO_DP2ADD:
            *Sources = 3;
            break;
        case D3DSIO_TEXLDD:
            *Sources = 4;
            break;
        case D3DSIO_TEXKILL:
        case D3DSIO_TEXDEPTH:
            break;
        case D3DSIO_TEXCOORD:
            *Sources = Ps14 ? 1 : 0;
            break;
        case D3DSIO_TEX:
            *Sources = (Major >= 2) ? 2 : (Ps14 ? 1 : 0);
            break;
        default:
            return FALSE;
    }
    return TRUE;
}

static
BOOLEAN
RxWarp9ReadParam(
    _In_reads_(End) const UINT *Code,
    _In_ UINT End,
    _Inout_ UINT *Cursor,
    _In_ UINT Major,
    _Out_ RX_WARP9_PARAM *Param)
{
    ZeroMemory(Param, sizeof(*Param));
    if (*Cursor >= End)
        return FALSE;
    Param->Token = Code[*Cursor];
    *Cursor += 1;
    Param->Type = RxWarp9RegisterType(Param->Token);
    Param->Number = Param->Token & D3DSP_REGNUM_MASK;
    Param->Relative = (Param->Token & D3DSHADER_ADDRESSMODE_MASK) != 0;
    if (Param->Relative && Major >= 2)
    {
        if (*Cursor >= End)
            return FALSE;
        Param->RelativeToken = Code[*Cursor];
        *Cursor += 1;
    }
    return TRUE;
}

/* Splits a token stream into instructions; comments and the version token are dropped */
static
BOOLEAN
RxWarp9Parse(
    _In_reads_(Count) const UINT *Code,
    _In_ UINT Count,
    _Out_ std::vector<RX_WARP9_OP> *Ops)
{
    BOOLEAN Pixel = (Code[0] >> 16) == 0xFFFF;
    UINT Major = D3DSHADER_VERSION_MAJOR(Code[0]);
    UINT Minor = D3DSHADER_VERSION_MINOR(Code[0]);
    UINT Position = 1;

    Ops->clear();
    while (Position < Count)
    {
        UINT Token = Code[Position];
        RX_WARP9_OP Op = {};
        BOOLEAN Destination;
        UINT Sources;
        UINT End;
        UINT Cursor;

        if (Token == D3DSIO_END)
            return TRUE;
        if ((Token & D3DSI_OPCODE_MASK) == D3DSIO_COMMENT)
        {
            Position += 1 + ((Token & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT);
            continue;
        }
        Op.Token = Token;
        Op.Opcode = Token & D3DSI_OPCODE_MASK;
        Op.Predicated = (Token & D3DSHADER_INSTRUCTION_PREDICATED) != 0;
        Cursor = Position + 1;
        End = (Major >= 2) ? Cursor + ((Token & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT) : Count;
        if (End > Count)
            return FALSE;

        switch (Op.Opcode)
        {
            case D3DSIO_DCL:
                if (Cursor + 2 > End)
                    return FALSE;
                Op.Literal[0] = Code[Cursor];
                Cursor += 1;
                Op.HasDestination = TRUE;
                if (!RxWarp9ReadParam(Code, End, &Cursor, Major, &Op.Destination))
                    return FALSE;
                break;
            case D3DSIO_DEF:
            case D3DSIO_DEFI:
            case D3DSIO_DEFB:
            {
                UINT Values = (Op.Opcode == D3DSIO_DEFB) ? 1 : 4;

                Op.HasDestination = TRUE;
                if (!RxWarp9ReadParam(Code, End, &Cursor, 0, &Op.Destination) || Cursor + Values > End)
                    return FALSE;
                for (UINT Index = 0; Index < Values; Index++)
                    Op.Literal[Index] = Code[Cursor + Index];
                Cursor += Values;
                break;
            }
            default:
                if (!RxWarp9Shape(Op.Opcode, Pixel, Major, Minor, &Destination, &Sources))
                    return FALSE;
                Op.HasDestination = Destination;
                if (Destination && !RxWarp9ReadParam(Code, End, &Cursor, Major, &Op.Destination))
                    return FALSE;
                if (Op.Predicated && !RxWarp9ReadParam(Code, End, &Cursor, Major, &Op.Predicate))
                    return FALSE;
                /* Models with lengths say how many sources there really are */
                if (Major >= 2)
                {
                    Sources = 0;
                    while (Cursor < End && Sources < 4)
                    {
                        if (!RxWarp9ReadParam(Code, End, &Cursor, Major, &Op.Sources[Sources]))
                            return FALSE;
                        Sources += 1;
                    }
                }
                else
                {
                    for (UINT Index = 0; Index < Sources; Index++)
                    {
                        if (!RxWarp9ReadParam(Code, End, &Cursor, Major, &Op.Sources[Index]))
                            return FALSE;
                    }
                }
                Op.SourceCount = Sources;
                break;
        }
        Ops->push_back(Op);
        Position = (Major >= 2) ? End : Cursor;
    }
    return FALSE;
}

RxWarp9Shader::~RxWarp9Shader()
{
    for (RxWarp9Variant &Variant : Variants)
        delete Variant.Program;
}

HRESULT
RxWarp9Shader::Initialize(
    _In_reads_(Count) const UINT *Code,
    _In_ UINT Count)
{
    std::vector<RX_WARP9_OP> Ops;

    if (Code == nullptr || Count < 2)
        return E_INVALIDARG;
    Tokens.assign(Code, Code + Count);
    Pixel = (Code[0] >> 16) == 0xFFFF;
    if (!Pixel && (Code[0] >> 16) != 0xFFFE)
        return E_INVALIDARG;
    Major = D3DSHADER_VERSION_MAJOR(Code[0]);
    Minor = D3DSHADER_VERSION_MINOR(Code[0]);
    if (Major < 1 || Major > 3)
        return E_INVALIDARG;
    if (!RxWarp9Parse(Code, Count, &Ops))
        return E_INVALIDARG;

    for (const RX_WARP9_OP &Op : Ops)
    {
        const RX_WARP9_PARAM &Target = Op.Destination;
        RX_WARP9_DEFINE Define = {};

        switch (Op.Opcode)
        {
            case D3DSIO_DCL:
            {
                RX_WARP9_DECLARED Declared = {};

                Declared.Type = (UINT8)Target.Type;
                Declared.Register = (UINT8)Target.Number;
                Declared.Mask = (UINT8)((Target.Token & D3DSP_WRITEMASK_ALL) >> 16);
                Declared.Usage = (UINT8)((Op.Literal[0] & D3DSP_DCL_USAGE_MASK) >> D3DSP_DCL_USAGE_SHIFT);
                Declared.Index = (UINT8)((Op.Literal[0] & D3DSP_DCL_USAGEINDEX_MASK) >> D3DSP_DCL_USAGEINDEX_SHIFT);
                Declared.Centroid = (Target.Token & D3DSPDM_MSAMPCENTROID) != 0;
                if (Target.Type == D3DSPR_SAMPLER)
                {
                    if (Target.Number < 16)
                    {
                        SamplerType[Target.Number] = Op.Literal[0] & D3DSP_TEXTURETYPE_MASK;
                        SamplerMask |= (UINT16)(1u << Target.Number);
                    }
                }
                else if (Target.Type == D3DSPR_MISCTYPE)
                {
                    if (Target.Number == D3DSMO_POSITION)
                        UsesPosition = TRUE;
                    else if (Target.Number == D3DSMO_FACE)
                        UsesFace = TRUE;
                }
                else if (Target.Type == D3DSPR_OUTPUT && !Pixel)
                {
                    Outputs.push_back(Declared);
                    if (Declared.Usage == D3DDECLUSAGE_PSIZE)
                        WritesPointSize = TRUE;
                    if (Declared.Usage == D3DDECLUSAGE_FOG)
                        WritesFog = TRUE;
                }
                else if (Declared.Register < 16)
                {
                    Inputs.push_back(Declared);
                }
                break;
            }
            case D3DSIO_DEF:
            case D3DSIO_DEFI:
            case D3DSIO_DEFB:
                Define.Register = Target.Number;
                memcpy(Define.Value, Op.Literal, sizeof(Define.Value));
                if (Op.Opcode == D3DSIO_DEF)
                    Floats.push_back(Define);
                else if (Op.Opcode == D3DSIO_DEFI)
                    Integers.push_back(Define);
                else
                    Booleans.push_back(Define);
                break;
            default:
                if (!Op.HasDestination)
                    break;
                if (Target.Type == D3DSPR_DEPTHOUT || Op.Opcode == D3DSIO_TEXDEPTH || Op.Opcode == D3DSIO_TEXM3x2DEPTH)
                    WritesDepth = TRUE;
                if (Target.Type == D3DSPR_COLOROUT && Target.Number < RxWarp9Targets)
                    TargetMask |= (UINT8)(1u << Target.Number);
                if (!Pixel && Major < 3 && Target.Type == D3DSPR_RASTOUT && Target.Number == D3DSRO_POINT_SIZE)
                    WritesPointSize = TRUE;
                if (!Pixel && Major < 3 && Target.Type == D3DSPR_RASTOUT && Target.Number == D3DSRO_FOG)
                    WritesFog = TRUE;
                if (Pixel && Major == 1 && Op.Opcode >= D3DSIO_TEXCOORD && Op.Opcode <= D3DSIO_TEXDEPTH && Target.Number < 8)
                    TextureStages |= 1u << Target.Number;
                break;
        }
    }
    if (Pixel && Major < 2)
        TargetMask = 1;
    return S_OK;
}

/* The pixel shader for draws with none: ps_2_0, dcl v0, mov oC0, v0 */
static const UINT RxWarp9DefaultPixel[] =
{
    0xFFFF0200,
    0x0200001F, 0x80000000, 0x900F0000,
    0x02000001, 0x800F0800, 0x90E40000,
    0x0000FFFF,
};

const UINT *
RxWarp9DefaultPixelCode(
    _Out_ UINT *Count)
{
    *Count = _countof(RxWarp9DefaultPixel);
    return RxWarp9DefaultPixel;
}

/* Semantics without a fixed register get the next free one, for the life of the process */
UINT
RxWarp9LinkRegister(
    _In_ UINT Usage,
    _In_ UINT Index)
{
    static UINT16 Assigned[9];
    static UINT AssignedCount;

    switch (Usage)
    {
        case D3DDECLUSAGE_POSITION:
        case D3DDECLUSAGE_POSITIONT:
            if (Index == 0)
                return RxWarp9LinkPosition;
            break;
        case D3DDECLUSAGE_COLOR:
            if (Index < 2)
                return RxWarp9LinkColor + Index;
            break;
        case D3DDECLUSAGE_TEXCOORD:
            if (Index < 16)
                return RxWarp9LinkTexture + Index;
            break;
        case D3DDECLUSAGE_FOG:
            return RxWarp9LinkFog;
        case D3DDECLUSAGE_PSIZE:
            return RxWarp9LinkPointSize;
        default:
            break;
    }
    for (UINT Slot = 0; Slot < AssignedCount; Slot++)
    {
        if (Assigned[Slot] == (UINT16)((Usage << 8) | Index))
            return 23 + Slot;
    }
    if (AssignedCount >= _countof(Assigned))
        return UINT_MAX;
    Assigned[AssignedCount] = (UINT16)((Usage << 8) | Index);
    AssignedCount += 1;
    return 23 + AssignedCount - 1;
}

/* Builds WARP instructions */
class RxWarp9Builder
{
public:
    explicit
    RxWarp9Builder(
        _In_ RxWarpShader *Target) :
        Out(Target)
    {
    }

    static
    RX_WARP_OPERAND
    Blank(
        _In_ UINT Type)
    {
        RX_WARP_OPERAND Operand = {};

        Operand.Type = (UINT8)Type;
        Operand.Dimensions = 1;
        Operand.Mask = 0xF;
        for (UINT Component = 0; Component < 4; Component++)
            Operand.Swizzle[Component] = (UINT8)Component;
        for (UINT Dimension = 0; Dimension < 3; Dimension++)
            Operand.Index[Dimension].RelativeType = RxWarpNoRelative;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Temp(
        _In_ UINT Register,
        _In_ UINT Mask = 0xF)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_TEMP);

        Operand.Index[0].Immediate = Register;
        Operand.Mask = (UINT8)Mask;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Input(
        _In_ UINT Register)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_INPUT);

        Operand.Index[0].Immediate = Register;
        return Operand;
    }

    /* v[Vertex][Register] of a geometry shader */
    static
    RX_WARP_OPERAND
    VertexInput(
        _In_ UINT Vertex,
        _In_ UINT Register)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_INPUT);

        Operand.Dimensions = 2;
        Operand.Index[0].Immediate = Vertex;
        Operand.Index[1].Immediate = Register;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Output(
        _In_ UINT Register,
        _In_ UINT Mask = 0xF)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_OUTPUT);

        Operand.Index[0].Immediate = Register;
        Operand.Mask = (UINT8)Mask;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Constant(
        _In_ UINT Buffer,
        _In_ UINT Element)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER);

        Operand.Dimensions = 2;
        Operand.Index[0].Immediate = Buffer;
        Operand.Index[1].Immediate = Element;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Bits(
        _In_ UINT X,
        _In_ UINT Y,
        _In_ UINT Z,
        _In_ UINT W)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_IMMEDIATE32);

        Operand.Dimensions = 0;
        Operand.Immediate[0] = X;
        Operand.Immediate[1] = Y;
        Operand.Immediate[2] = Z;
        Operand.Immediate[3] = W;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Float(
        _In_ FLOAT X,
        _In_ FLOAT Y,
        _In_ FLOAT Z,
        _In_ FLOAT W)
    {
        UINT Value[4];
        FLOAT Source[4] = { X, Y, Z, W };

        memcpy(Value, Source, sizeof(Value));
        return Bits(Value[0], Value[1], Value[2], Value[3]);
    }

    static
    RX_WARP_OPERAND
    Scalar(
        _In_ FLOAT Value)
    {
        return Float(Value, Value, Value, Value);
    }

    static
    RX_WARP_OPERAND
    Resource(
        _In_ UINT Slot)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_RESOURCE);

        Operand.Index[0].Immediate = Slot;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Sampler(
        _In_ UINT Slot)
    {
        RX_WARP_OPERAND Operand = Blank(D3D10_SB_OPERAND_TYPE_SAMPLER);

        Operand.Index[0].Immediate = Slot;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Swizzle(
        _In_ RX_WARP_OPERAND Operand,
        _In_ UINT X,
        _In_ UINT Y,
        _In_ UINT Z,
        _In_ UINT W)
    {
        UINT8 Was[4];

        memcpy(Was, Operand.Swizzle, sizeof(Was));
        Operand.Swizzle[0] = Was[X];
        Operand.Swizzle[1] = Was[Y];
        Operand.Swizzle[2] = Was[Z];
        Operand.Swizzle[3] = Was[W];
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Replicate(
        _In_ RX_WARP_OPERAND Operand,
        _In_ UINT Component)
    {
        return Swizzle(Operand, Component, Component, Component, Component);
    }

    static
    RX_WARP_OPERAND
    Negated(
        _In_ RX_WARP_OPERAND Operand)
    {
        Operand.Negate = !Operand.Negate;
        return Operand;
    }

    static
    RX_WARP_OPERAND
    Masked(
        _In_ RX_WARP_OPERAND Operand,
        _In_ UINT Mask)
    {
        Operand.Mask = (UINT8)Mask;
        return Operand;
    }

    RX_WARP_INSTRUCTION &
    Emit(
        _In_ UINT Opcode,
        _In_reads_(Count) const RX_WARP_OPERAND *Operands,
        _In_ UINT Count,
        _In_ BOOLEAN Saturate = FALSE)
    {
        RX_WARP_INSTRUCTION Instruction = {};

        Instruction.Opcode = (UINT16)Opcode;
        Instruction.OperandCount = (UINT8)Count;
        Instruction.Saturate = Saturate ? 1 : 0;
        for (UINT Index = 0; Index < Count && Index < RxWarpMaxOperands; Index++)
            Instruction.Operands[Index] = Operands[Index];
        Out->Program.push_back(Instruction);
        return Out->Program.back();
    }

    VOID
    Op0(
        _In_ UINT Opcode)
    {
        Emit(Opcode, nullptr, 0);
    }

    VOID
    Op1(
        _In_ UINT Opcode,
        _In_ const RX_WARP_OPERAND &Target,
        _In_ const RX_WARP_OPERAND &A,
        _In_ BOOLEAN Saturate = FALSE)
    {
        RX_WARP_OPERAND List[2] = { Target, A };

        Emit(Opcode, List, 2, Saturate);
    }

    VOID
    Op2(
        _In_ UINT Opcode,
        _In_ const RX_WARP_OPERAND &Target,
        _In_ const RX_WARP_OPERAND &A,
        _In_ const RX_WARP_OPERAND &B,
        _In_ BOOLEAN Saturate = FALSE)
    {
        RX_WARP_OPERAND List[3] = { Target, A, B };

        Emit(Opcode, List, 3, Saturate);
    }

    VOID
    Op3(
        _In_ UINT Opcode,
        _In_ const RX_WARP_OPERAND &Target,
        _In_ const RX_WARP_OPERAND &A,
        _In_ const RX_WARP_OPERAND &B,
        _In_ const RX_WARP_OPERAND &C,
        _In_ BOOLEAN Saturate = FALSE)
    {
        RX_WARP_OPERAND List[4] = { Target, A, B, C };

        Emit(Opcode, List, 4, Saturate);
    }

    /* Flow that tests one component: if, breakc and discard */
    VOID
    Test(
        _In_ UINT Opcode,
        _In_ const RX_WARP_OPERAND &Condition,
        _In_ BOOLEAN NonZero)
    {
        RX_WARP_INSTRUCTION &Instruction = Emit(Opcode, &Condition, 1);

        Instruction.NonZero = NonZero ? 1 : 0;
    }

    VOID
    Mov(
        _In_ const RX_WARP_OPERAND &Target,
        _In_ const RX_WARP_OPERAND &A,
        _In_ BOOLEAN Saturate = FALSE)
    {
        Op1(D3D10_SB_OPCODE_MOV, Target, A, Saturate);
    }

    VOID
    DeclareInput(
        _In_ UINT Register,
        _In_ UINT Mask,
        _In_ UINT Mode,
        _In_ UINT Name = D3D10_SB_NAME_UNDEFINED)
    {
        if (Register >= RxWarpMaxRegisters)
            return;
        Out->InputMask[Register] |= (UINT8)Mask;
        Out->InputMode[Register] = (UINT8)Mode;
        if (Name != D3D10_SB_NAME_UNDEFINED)
        {
            Out->InputName[Register] = (UINT8)Name;
            for (UINT Component = 0; Component < 4; Component++)
                Out->InputParts[Register][Component] = (UINT8)Name;
        }
        if (Name == D3D10_SB_NAME_POSITION)
            Out->PositionInput = Register;
        if (Register + 1 > Out->InputCount)
            Out->InputCount = Register + 1;
    }

    VOID
    DeclareOutput(
        _In_ UINT Register,
        _In_ UINT Mask,
        _In_ UINT Name = D3D10_SB_NAME_UNDEFINED)
    {
        if (Register >= RxWarpMaxRegisters)
            return;
        Out->OutputMask[Register] |= (UINT8)Mask;
        if (Name != D3D10_SB_NAME_UNDEFINED)
            Out->OutputName[Register] = (UINT8)Name;
        if (Name == D3D10_SB_NAME_POSITION)
            Out->PositionOutput = Register;
        if (Name == D3D10_SB_NAME_CLIP_DISTANCE)
            Out->ClipMask[Register] |= (UINT8)Mask;
        if (Register + 1 > Out->OutputCount)
            Out->OutputCount = Register + 1;
    }

    RxWarpShader *Out;
};

/* Loop kinds kept on the translator's own stack */
typedef enum _RX_WARP9_BLOCK
{
    RxWarp9BlockIf,
    RxWarp9BlockLoop,
    RxWarp9BlockRep
} RX_WARP9_BLOCK;

class RxWarp9Translator : public RxWarp9Builder
{
public:
    RxWarp9Translator(
        _In_ const RxWarp9Shader *From,
        _In_ RxWarpShader *To) :
        RxWarp9Builder(To),
        Source(From)
    {
    }

    BOOLEAN
    Vertex(
        _In_ const RX_WARP9_VERTEX_KEY *Key);

    BOOLEAN
    Pixel(
        _In_ const RX_WARP9_PIXEL_KEY *Key);

private:
    BOOLEAN
    Prepare(VOID);

    UINT
    Scratch(VOID);

    UINT
    Sample(
        _In_ UINT Slot) const;

    RX_WARP_OPERAND
    Base(
        _In_ const RX_WARP9_PARAM &Param);

    RX_WARP_OPERAND
    Read(
        _In_ const RX_WARP9_PARAM &Param);

    RX_WARP_OPERAND
    Plain(
        _In_ const RX_WARP_OPERAND &Operand);

    RX_WARP_OPERAND
    Target(
        _In_ const RX_WARP9_OP &Op);

    VOID
    Write(
        _In_ const RX_WARP9_OP &Op,
        _In_ UINT Opcode,
        _In_reads_(Count) const RX_WARP_OPERAND *Sources,
        _In_ UINT Count);

    VOID
    WriteFrom(
        _In_ const RX_WARP9_OP &Op,
        _In_ UINT Register);

    RX_WARP_OPERAND
    Compare(
        _In_ UINT Comparison,
        _In_ const RX_WARP_OPERAND &A,
        _In_ const RX_WARP_OPERAND &B);

    RX_WARP_OPERAND
    Condition(
        _In_ const RX_WARP9_PARAM &Param,
        _Out_ BOOLEAN *NonZero);

    VOID
    Fetch(
        _In_ UINT Opcode,
        _In_ UINT Target,
        _In_ const RX_WARP_OPERAND &Coordinate,
        _In_ UINT Slot,
        _In_ const RX_WARP_OPERAND *Extra,
        _In_ UINT ExtraCount,
        _In_opt_ const RX_WARP9_PARAM *Swizzled);

    VOID
    StageFetch(
        _In_ UINT Stage,
        _In_ UINT Target,
        _In_ RX_WARP_OPERAND Coordinate,
        _In_ BOOLEAN AllowProject);

    BOOLEAN
    Lower(
        _In_ UINT Index,
        _Inout_ UINT *Next);

    BOOLEAN
    Run(
        _In_ UINT First);

    VOID
    VertexEpilogue(
        _In_ const RX_WARP9_VERTEX_KEY *Key);

    VOID
    Position(
        _In_ const RX_WARP_OPERAND &Value,
        _In_ UINT ClipPlanes);

    const RxWarp9Shader *Source;
    std::vector<RX_WARP9_OP> Ops;
    const RX_WARP9_PIXEL_KEY *PixelKey = nullptr;
    UINT NextScratch = 0;
    UINT Blocks[16] = {};
    UINT BlockDepth = 0;
    UINT LoopDepth = 0;
    UINT CallDepth = 0;
    BOOLEAN Failed = FALSE;
};

UINT
RxWarp9Translator::Scratch(VOID)
{
    UINT Slot = NextScratch % 11;

    NextScratch += 1;
    return (Slot < 8) ? RxWarp9TempScratch + Slot : RxWarp9TempScratchHigh + (Slot - 8);
}

BOOLEAN
RxWarp9Translator::Prepare(VOID)
{
    if (!RxWarp9Parse(Source->Tokens.data(), (UINT)Source->Tokens.size(), &Ops))
        return FALSE;
    Out->TempCount = RxWarp9TempCount;
    Out->ConstantMask = 0xF;
    return TRUE;
}

/* The WARP resource dimension a sampler slot is read with */
UINT
RxWarp9Translator::Sample(
    _In_ UINT Slot) const
{
    UINT Type;

    if (Source->Major >= 2)
    {
        Type = (Slot < 16) ? Source->SamplerType[Slot] : D3DSTT_2D;
        if (Type == D3DSTT_CUBE)
            return D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE;
        if (Type == D3DSTT_VOLUME)
            return D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D;
        return D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D;
    }
    Type = (PixelKey != nullptr && Slot < 16) ? (PixelKey->StageTypes >> (Slot * 2)) & 3 : 0;
    if (Type == 1)
        return D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE;
    if (Type == 2)
        return D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D;
    return D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D;
}

/* Where a Direct3D 9 register lives, with its relative address, before swizzles and modifiers */
RX_WARP_OPERAND
RxWarp9Translator::Base(
    _In_ const RX_WARP9_PARAM &Param)
{
    BOOLEAN Pixel = Source->Pixel;
    UINT Major = Source->Major;
    UINT Number = Param.Number;
    RX_WARP_OPERAND Operand;

    switch (Param.Type)
    {
        case D3DSPR_TEMP:
            Operand = Temp(Number);
            break;
        case D3DSPR_INPUT:
            Operand = Temp(RxWarp9TempInput + Number);
            break;
        case D3DSPR_CONST:
        case D3DSPR_CONST2:
        case D3DSPR_CONST3:
        case D3DSPR_CONST4:
        {
            UINT Bank = (Param.Type == D3DSPR_CONST) ? 0 : (Param.Type - D3DSPR_CONST2 + 1) * 2048;

            Operand = Constant(RxWarp9BufferFloat, Number + Bank);
            break;
        }
        case D3DSPR_ADDR:
            if (!Pixel)
                Operand = Temp(RxWarp9TempAddress);
            else if (Major == 1 && Source->Minor < 4)
                Operand = Temp(RxWarp9TempTexture + Number);
            else
                Operand = Temp(RxWarp9TempCoord + Number);
            break;
        case D3DSPR_RASTOUT:
            if (Number == D3DSRO_POSITION)
                Operand = Temp(RxWarp9TempOutput);
            else if (Number == D3DSRO_FOG)
                Operand = Temp(RxWarp9TempOutput + 11);
            else
                Operand = Temp(RxWarp9TempOutput + 12);
            break;
        case D3DSPR_ATTROUT:
            Operand = Temp(RxWarp9TempOutput + 1 + (Number & 1));
            break;
        case D3DSPR_TEXCRDOUT:
            /* vs 3.0 calls this file its outputs */
            Operand = Temp(RxWarp9TempOutput + ((Major >= 3) ? Number : 3 + Number));
            break;
        case D3DSPR_CONSTINT:
        {
            for (const RX_WARP9_DEFINE &Define : Source->Integers)
            {
                if (Define.Register == Number)
                    return Bits(Define.Value[0], Define.Value[1], Define.Value[2], Define.Value[3]);
            }
            Operand = Constant(RxWarp9BufferInteger, Number);
            break;
        }
        case D3DSPR_CONSTBOOL:
        {
            for (const RX_WARP9_DEFINE &Define : Source->Booleans)
            {
                if (Define.Register == Number)
                {
                    UINT Value = Define.Value[0] ? 0xFFFFFFFF : 0;

                    return Bits(Value, Value, Value, Value);
                }
            }
            Operand = Constant(RxWarp9BufferBoolean, Number);
            break;
        }
        case D3DSPR_COLOROUT:
            Operand = Temp(RxWarp9TempColor + (Number & 3));
            break;
        case D3DSPR_DEPTHOUT:
            Operand = Temp(RxWarp9TempDepth);
            break;
        case D3DSPR_LOOP:
            Operand = Temp(RxWarp9TempLoop + ((LoopDepth > 0) ? LoopDepth - 1 : 0));
            break;
        case D3DSPR_MISCTYPE:
            Operand = Temp((Number == D3DSMO_FACE) ? RxWarp9TempFace : RxWarp9TempPosition);
            break;
        case D3DSPR_PREDICATE:
            Operand = Temp(RxWarp9TempPredicate);
            break;
        default:
            Operand = Bits(0, 0, 0, 0);
            return Operand;
    }

    if (Param.Relative)
    {
        RX_WARP_INDEX *Index = (Operand.Type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER) ? &Operand.Index[1] : &Operand.Index[0];
        UINT Register = RxWarp9TempAddress;
        UINT Component = 0;

        if (Param.RelativeToken != 0)
        {
            Component = (Param.RelativeToken >> D3DSP_SWIZZLE_SHIFT) & 3;
            if (RxWarp9RegisterType(Param.RelativeToken) == D3DSPR_LOOP)
                Register = RxWarp9TempLoop + ((LoopDepth > 0) ? LoopDepth - 1 : 0);
        }
        Index->RelativeType = D3D10_SB_OPERAND_TYPE_TEMP;
        Index->RelativeRegister = Register;
        Index->RelativeComponent = (UINT8)Component;
    }
    return Operand;
}

/* A source with its swizzle and modifier; modifiers WARP lacks are worked out into a scratch temp */
RX_WARP_OPERAND
RxWarp9Translator::Read(
    _In_ const RX_WARP9_PARAM &Param)
{
    RX_WARP_OPERAND Value = Base(Param);
    UINT Modifier = Param.Token & D3DSP_SRCMOD_MASK;
    UINT Scratched;

    if (Value.Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Param.Type == D3DSPR_CONSTINT || Param.Type == D3DSPR_CONSTBOOL)
    {
        UINT Pattern = (Param.Token & D3DSP_SWIZZLE_MASK) >> D3DSP_SWIZZLE_SHIFT;

        Value = Swizzle(Value, Pattern & 3, (Pattern >> 2) & 3, (Pattern >> 4) & 3, (Pattern >> 6) & 3);
    }

    switch (Modifier)
    {
        case D3DSPSM_NONE:
        case D3DSPSM_NOT:
            return Value;
        case D3DSPSM_NEG:
            return Negated(Value);
        case D3DSPSM_ABS:
            Value.Absolute = 1;
            return Value;
        case D3DSPSM_ABSNEG:
            Value.Absolute = 1;
            Value.Negate = 1;
            return Value;
        default:
            break;
    }

    Scratched = Scratch();
    switch (Modifier)
    {
        case D3DSPSM_BIAS:
            Op2(D3D10_SB_OPCODE_ADD, Temp(Scratched), Value, Scalar(-0.5f));
            break;
        case D3DSPSM_BIASNEG:
            Op2(D3D10_SB_OPCODE_ADD, Temp(Scratched), Negated(Value), Scalar(0.5f));
            break;
        case D3DSPSM_SIGN:
            Op3(D3D10_SB_OPCODE_MAD, Temp(Scratched), Value, Scalar(2.0f), Scalar(-1.0f));
            break;
        case D3DSPSM_SIGNNEG:
            Op3(D3D10_SB_OPCODE_MAD, Temp(Scratched), Value, Scalar(-2.0f), Scalar(1.0f));
            break;
        case D3DSPSM_COMP:
            Op2(D3D10_SB_OPCODE_ADD, Temp(Scratched), Negated(Value), Scalar(1.0f));
            break;
        case D3DSPSM_X2:
            Op2(D3D10_SB_OPCODE_ADD, Temp(Scratched), Value, Value);
            break;
        case D3DSPSM_X2NEG:
            Op2(D3D10_SB_OPCODE_MUL, Temp(Scratched), Value, Scalar(-2.0f));
            break;
        case D3DSPSM_DZ:
            Mov(Temp(Scratched), Value);
            Op2(D3D10_SB_OPCODE_DIV, Temp(Scratched, 0x3), Value, Replicate(Value, 2));
            break;
        case D3DSPSM_DW:
            Mov(Temp(Scratched), Value);
            Op2(D3D10_SB_OPCODE_DIV, Temp(Scratched, 0x3), Value, Replicate(Value, 3));
            break;
        default:
            Mov(Temp(Scratched), Value);
            break;
    }
    return Temp(Scratched);
}

/* movc and the integer operations treat a negate as integer negation, so modified floats go through a temp first */
RX_WARP_OPERAND
RxWarp9Translator::Plain(
    _In_ const RX_WARP_OPERAND &Operand)
{
    UINT Scratched;

    if (!Operand.Negate && !Operand.Absolute)
        return Operand;
    Scratched = Scratch();
    Mov(Temp(Scratched), Operand);
    return Temp(Scratched);
}

RX_WARP_OPERAND
RxWarp9Translator::Target(
    _In_ const RX_WARP9_OP &Op)
{
    RX_WARP_OPERAND Operand = Base(Op.Destination);

    Operand.Mask = (UINT8)((Op.Destination.Token & D3DSP_WRITEMASK_ALL) >> 16);
    return Operand;
}

/* Writes an operation's result through the destination's mask, shift, saturate and predicate */
VOID
RxWarp9Translator::Write(
    _In_ const RX_WARP9_OP &Op,
    _In_ UINT Opcode,
    _In_reads_(Count) const RX_WARP_OPERAND *Sources,
    _In_ UINT Count)
{
    RX_WARP_OPERAND Final = Target(Op);
    RX_WARP_OPERAND List[5];
    BOOLEAN Saturate = (Op.Destination.Token & D3DSPDM_SATURATE) != 0;
    INT Shift = (INT)((Op.Destination.Token & D3DSP_DSTSHIFT_MASK) >> D3DSP_DSTSHIFT_SHIFT);
    UINT Result;

    if (Shift >= 8)
        Shift -= 16;
    if (Count > 4)
        Count = 4;
    if (Shift == 0 && !Op.Predicated)
    {
        List[0] = Final;
        for (UINT Index = 0; Index < Count; Index++)
            List[1 + Index] = Sources[Index];
        Emit(Opcode, List, 1 + Count, Saturate);
        return;
    }

    Result = Scratch();
    List[0] = Temp(Result, Final.Mask);
    for (UINT Index = 0; Index < Count; Index++)
        List[1 + Index] = Sources[Index];
    Emit(Opcode, List, 1 + Count, Saturate && Shift == 0);
    if (Shift != 0)
        Op2(D3D10_SB_OPCODE_MUL, Temp(Result, Final.Mask), Temp(Result), Scalar(ldexpf(1.0f, Shift)), Saturate);
    if (!Op.Predicated)
    {
        Mov(Final, Temp(Result));
        return;
    }

    RX_WARP_OPERAND Predicate = Read(Op.Predicate);
    RX_WARP_OPERAND Old = Base(Op.Destination);

    Predicate.Negate = 0;
    if ((Op.Predicate.Token & D3DSP_SRCMOD_MASK) == D3DSPSM_NOT)
        Op3(D3D10_SB_OPCODE_MOVC, Final, Predicate, Old, Temp(Result));
    else
        Op3(D3D10_SB_OPCODE_MOVC, Final, Predicate, Temp(Result), Old);
}

VOID
RxWarp9Translator::WriteFrom(
    _In_ const RX_WARP9_OP &Op,
    _In_ UINT Register)
{
    RX_WARP_OPERAND Value = Temp(Register);

    Write(Op, D3D10_SB_OPCODE_MOV, &Value, 1);
}

/* All ones where the comparison holds */
RX_WARP_OPERAND
RxWarp9Translator::Compare(
    _In_ UINT Comparison,
    _In_ const RX_WARP_OPERAND &A,
    _In_ const RX_WARP_OPERAND &B)
{
    UINT Result = Scratch();

    switch (Comparison)
    {
        case D3DSPC_GT:
            Op2(D3D10_SB_OPCODE_LT, Temp(Result), B, A);
            break;
        case D3DSPC_EQ:
            Op2(D3D10_SB_OPCODE_EQ, Temp(Result), A, B);
            break;
        case D3DSPC_GE:
            Op2(D3D10_SB_OPCODE_GE, Temp(Result), A, B);
            break;
        case D3DSPC_LT:
            Op2(D3D10_SB_OPCODE_LT, Temp(Result), A, B);
            break;
        case D3DSPC_NE:
            Op2(D3D10_SB_OPCODE_NE, Temp(Result), A, B);
            break;
        case D3DSPC_LE:
            Op2(D3D10_SB_OPCODE_GE, Temp(Result), B, A);
            break;
        default:
            Mov(Temp(Result), Bits(0, 0, 0, 0));
            break;
    }
    return Temp(Result);
}

/* A boolean constant or predicate component, ready for a test */
RX_WARP_OPERAND
RxWarp9Translator::Condition(
    _In_ const RX_WARP9_PARAM &Param,
    _Out_ BOOLEAN *NonZero)
{
    RX_WARP_OPERAND Value = Read(Param);

    *NonZero = (Param.Token & D3DSP_SRCMOD_MASK) != D3DSPSM_NOT;
    Value.Negate = 0;
    return Replicate(Value, 0);
}

/* One sample instruction; Swizzled carries the sampler register's swizzle onto the result */
VOID
RxWarp9Translator::Fetch(
    _In_ UINT Opcode,
    _In_ UINT Target,
    _In_ const RX_WARP_OPERAND &Coordinate,
    _In_ UINT Slot,
    _In_reads_(ExtraCount) const RX_WARP_OPERAND *Extra,
    _In_ UINT ExtraCount,
    _In_opt_ const RX_WARP9_PARAM *Swizzled)
{
    RX_WARP_OPERAND List[7];
    RX_WARP_OPERAND Texture = Resource(Slot);
    UINT Count = 4;

    if (Swizzled != nullptr)
    {
        UINT Pattern = (Swizzled->Token & D3DSP_SWIZZLE_MASK) >> D3DSP_SWIZZLE_SHIFT;

        Texture = Swizzle(Texture, Pattern & 3, (Pattern >> 2) & 3, (Pattern >> 4) & 3, (Pattern >> 6) & 3);
    }
    if (Slot < 128)
        Out->ResourceDimension[Slot] = Sample(Slot);
    if (Slot < 32)
        Out->SamplerMask |= 1u << Slot;
    List[0] = Temp(Target);
    List[1] = Coordinate;
    List[2] = Texture;
    List[3] = Sampler(Slot);
    for (UINT Index = 0; Index < ExtraCount && Count < 7; Index++)
    {
        List[Count] = Extra[Index];
        Count += 1;
    }
    Emit(Opcode, List, Count);
}

/* ps 1.x lookups: the stage's own texture, divided through when its transform says so */
VOID
RxWarp9Translator::StageFetch(
    _In_ UINT Stage,
    _In_ UINT Target,
    _In_ RX_WARP_OPERAND Coordinate,
    _In_ BOOLEAN AllowProject)
{
    if (AllowProject && PixelKey != nullptr && (PixelKey->Projected & (1u << Stage)))
    {
        UINT Divided = Scratch();
        UINT Last = (PixelKey->ProjectZ & (1u << Stage)) ? 2 : 3;

        Op2(D3D10_SB_OPCODE_DIV, Temp(Divided), Coordinate, Replicate(Coordinate, Last));
        Coordinate = Temp(Divided);
    }
    Fetch(D3D10_SB_OPCODE_SAMPLE, Target, Coordinate, Stage, nullptr, 0, nullptr);
}

/* Lowers one instruction; Next is where translation goes on, past any block it consumed */
BOOLEAN
RxWarp9Translator::Lower(
    _In_ UINT Index,
    _Inout_ UINT *Next)
{
    const RX_WARP9_OP &Op = Ops[Index];
    BOOLEAN Pixel = Source->Pixel;
    UINT Major = Source->Major;
    UINT Minor = Source->Minor;
    BOOLEAN Ps13 = Pixel && Major == 1 && Minor < 4;
    RX_WARP_OPERAND S[4];
    UINT Comparison = (Op.Token & D3DSHADER_COMPARISON_MASK) >> D3DSHADER_COMPARISON_SHIFT;
    UINT R;

    NextScratch = 0;
    *Next = Index + 1;

    /* Flow, declarations and the instructions that read their sources in their own ways */
    switch (Op.Opcode)
    {
        case D3DSIO_NOP:
        case D3DSIO_DCL:
        case D3DSIO_DEF:
        case D3DSIO_DEFI:
        case D3DSIO_DEFB:
        case D3DSIO_PHASE:
            return TRUE;
        case D3DSIO_IF:
        {
            BOOLEAN NonZero;
            RX_WARP_OPERAND Tested = Condition(Op.Sources[0], &NonZero);

            Test(D3D10_SB_OPCODE_IF, Tested, NonZero);
            return TRUE;
        }
        case D3DSIO_IFC:
            S[0] = Compare(Comparison, Replicate(Read(Op.Sources[0]), 0), Replicate(Read(Op.Sources[1]), 0));
            Test(D3D10_SB_OPCODE_IF, Replicate(S[0], 0), TRUE);
            return TRUE;
        case D3DSIO_ELSE:
            Op0(D3D10_SB_OPCODE_ELSE);
            return TRUE;
        case D3DSIO_ENDIF:
            Op0(D3D10_SB_OPCODE_ENDIF);
            return TRUE;
        case D3DSIO_BREAK:
            Op0(D3D10_SB_OPCODE_BREAK);
            return TRUE;
        case D3DSIO_BREAKC:
            S[0] = Compare(Comparison, Replicate(Read(Op.Sources[0]), 0), Replicate(Read(Op.Sources[1]), 0));
            Test(D3D10_SB_OPCODE_BREAKC, Replicate(S[0], 0), TRUE);
            return TRUE;
        case D3DSIO_BREAKP:
        {
            BOOLEAN NonZero;
            RX_WARP_OPERAND Tested = Condition(Op.Sources[0], &NonZero);

            Test(D3D10_SB_OPCODE_BREAKC, Tested, NonZero);
            return TRUE;
        }
        case D3DSIO_LOOP:
        case D3DSIO_REP:
        {
            /* Counts come from an integer constant: x iterations, y the first aL, z its step; at most 255 */
            RX_WARP_OPERAND Count = Read(Op.Sources[(Op.Opcode == D3DSIO_LOOP) ? 1 : 0]);
            UINT Counter = RxWarp9TempCounter + LoopDepth;
            UINT Loop = RxWarp9TempLoop + LoopDepth;

            if (LoopDepth >= 4)
                return FALSE;
            Mov(Temp(Counter, 0x1), Replicate(Count, 0));
            Op2(D3D10_SB_OPCODE_IMIN, Temp(Counter, 0x1), Temp(Counter), Bits(255, 255, 255, 255));
            if (Op.Opcode == D3DSIO_LOOP)
            {
                Mov(Temp(Loop, 0x1), Replicate(Count, 1));
                Mov(Temp(Counter, 0x2), Replicate(Count, 2));
            }
            Op0(D3D10_SB_OPCODE_LOOP);
            R = Scratch();
            Op2(D3D10_SB_OPCODE_ILT, Temp(R, 0x1), Bits(0, 0, 0, 0), Replicate(Temp(Counter), 0));
            Test(D3D10_SB_OPCODE_BREAKC, Replicate(Temp(R), 0), FALSE);
            Blocks[BlockDepth] = (Op.Opcode == D3DSIO_LOOP) ? RxWarp9BlockLoop : RxWarp9BlockRep;
            BlockDepth += 1;
            LoopDepth += 1;
            return TRUE;
        }
        case D3DSIO_ENDLOOP:
        case D3DSIO_ENDREP:
        {
            UINT Counter;

            if (LoopDepth == 0 || BlockDepth == 0)
                return FALSE;
            LoopDepth -= 1;
            BlockDepth -= 1;
            Counter = RxWarp9TempCounter + LoopDepth;
            Op2(D3D10_SB_OPCODE_IADD, Temp(Counter, 0x1), Temp(Counter), Bits(0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF));
            if (Blocks[BlockDepth] == RxWarp9BlockLoop)
            {
                UINT Loop = RxWarp9TempLoop + LoopDepth;

                Op2(D3D10_SB_OPCODE_IADD, Temp(Loop, 0x1), Temp(Loop), Replicate(Temp(Counter), 1));
            }
            Op0(D3D10_SB_OPCODE_ENDLOOP);
            return TRUE;
        }
        case D3DSIO_CALL:
        case D3DSIO_CALLNZ:
        {
            UINT Label = Op.Sources[0].Number;
            UINT Start = UINT_MAX;
            BOOLEAN NonZero = TRUE;

            for (UINT Search = 0; Search < (UINT)Ops.size(); Search++)
            {
                if (Ops[Search].Opcode == D3DSIO_LABEL && Ops[Search].Sources[0].Number == Label)
                {
                    Start = Search + 1;
                    break;
                }
            }
            if (Start == UINT_MAX || CallDepth >= 8)
                return FALSE;
            if (Op.Opcode == D3DSIO_CALLNZ)
                Test(D3D10_SB_OPCODE_IF, Condition(Op.Sources[1], &NonZero), NonZero);
            CallDepth += 1;
            if (!Run(Start))
                return FALSE;
            CallDepth -= 1;
            if (Op.Opcode == D3DSIO_CALLNZ)
                Op0(D3D10_SB_OPCODE_ENDIF);
            return TRUE;
        }
        case D3DSIO_TEXKILL:
        {
            RX_WARP_OPERAND Value;
            UINT Components = (Major >= 2) ? 4 : 3;

            if (Ps13)
                Value = Input(RxWarp9LinkTexture + Op.Destination.Number);
            else
                Value = Base(Op.Destination);
            R = Scratch();
            Op2(D3D10_SB_OPCODE_LT, Temp(R), Value, Scalar(0.0f));
            for (UINT Component = 1; Component < Components; Component++)
                Op2(D3D10_SB_OPCODE_OR, Temp(R, 0x1), Replicate(Temp(R), 0), Replicate(Temp(R), Component));
            Test(D3D10_SB_OPCODE_DISCARD, Replicate(Temp(R), 0), TRUE);
            Out->Discards = TRUE;
            return TRUE;
        }
        case D3DSIO_SETP:
            S[0] = Compare(Comparison, Read(Op.Sources[0]), Read(Op.Sources[1]));
            Mov(Target(Op), S[0]);
            return TRUE;
        case D3DSIO_LABEL:
        case D3DSIO_RET:
            return TRUE;
        default:
            break;
    }

    for (UINT Item = 0; Item < Op.SourceCount && Item < 4; Item++)
        S[Item] = Read(Op.Sources[Item]);

    switch (Op.Opcode)
    {
        case D3DSIO_MOV:
            if (Op.Destination.Type == D3DSPR_ADDR && !Pixel)
            {
                /* vs 1.x rounds down into a0; later models use mova, which rounds to nearest */
                R = Scratch();
                Op1((Major < 2) ? D3D10_SB_OPCODE_ROUND_NI : D3D10_SB_OPCODE_ROUND_NE, Temp(R), S[0]);
                Op1(D3D10_SB_OPCODE_FTOI, Target(Op), Temp(R));
                return TRUE;
            }
            Write(Op, D3D10_SB_OPCODE_MOV, S, 1);
            return TRUE;
        case D3DSIO_MOVA:
            R = Scratch();
            Op1(D3D10_SB_OPCODE_ROUND_NE, Temp(R), S[0]);
            Op1(D3D10_SB_OPCODE_FTOI, Target(Op), Temp(R));
            return TRUE;
        case D3DSIO_ADD:
            Write(Op, D3D10_SB_OPCODE_ADD, S, 2);
            return TRUE;
        case D3DSIO_SUB:
            S[1] = Negated(S[1]);
            Write(Op, D3D10_SB_OPCODE_ADD, S, 2);
            return TRUE;
        case D3DSIO_MUL:
            Write(Op, D3D10_SB_OPCODE_MUL, S, 2);
            return TRUE;
        case D3DSIO_MAD:
            Write(Op, D3D10_SB_OPCODE_MAD, S, 3);
            return TRUE;
        case D3DSIO_MIN:
            Write(Op, D3D10_SB_OPCODE_MIN, S, 2);
            return TRUE;
        case D3DSIO_MAX:
            Write(Op, D3D10_SB_OPCODE_MAX, S, 2);
            return TRUE;
        case D3DSIO_FRC:
            Write(Op, D3D10_SB_OPCODE_FRC, S, 1);
            return TRUE;
        case D3DSIO_ABS:
            S[0].Absolute = 1;
            S[0].Negate = 0;
            Write(Op, D3D10_SB_OPCODE_MOV, S, 1);
            return TRUE;
        case D3DSIO_DP3:
            Write(Op, D3D10_SB_OPCODE_DP3, S, 2);
            return TRUE;
        case D3DSIO_DP4:
            Write(Op, D3D10_SB_OPCODE_DP4, S, 2);
            return TRUE;
        case D3DSIO_DSX:
            Write(Op, D3D10_SB_OPCODE_DERIV_RTX, S, 1);
            return TRUE;
        case D3DSIO_DSY:
            Write(Op, D3D10_SB_OPCODE_DERIV_RTY, S, 1);
            return TRUE;

        /* Scalar functions read the replicated component, or w without a swizzle */
        case D3DSIO_RCP:
            S[0] = Replicate(S[0], 3);
            Write(Op, D3D11_SB_OPCODE_RCP, S, 1);
            return TRUE;
        case D3DSIO_RSQ:
            S[0] = Replicate(S[0], 3);
            S[0].Absolute = 1;
            S[0].Negate = 0;
            Write(Op, D3D10_SB_OPCODE_RSQ, S, 1);
            return TRUE;
        case D3DSIO_EXP:
            S[0] = Replicate(S[0], 3);
            Write(Op, D3D10_SB_OPCODE_EXP, S, 1);
            return TRUE;
        case D3DSIO_LOG:
            S[0] = Replicate(S[0], 3);
            S[0].Absolute = 1;
            S[0].Negate = 0;
            Write(Op, D3D10_SB_OPCODE_LOG, S, 1);
            return TRUE;
        case D3DSIO_EXPP:
            S[0] = Replicate(S[0], 3);
            if (Major >= 2)
            {
                Write(Op, D3D10_SB_OPCODE_EXP, S, 1);
                return TRUE;
            }
            /* vs 1.x: 2^floor(x), frac(x), 2^x, 1 */
            R = Scratch();
            Op1(D3D10_SB_OPCODE_ROUND_NI, Temp(R, 0x1), S[0]);
            Op1(D3D10_SB_OPCODE_EXP, Temp(R, 0x1), Temp(R));
            Op1(D3D10_SB_OPCODE_FRC, Temp(R, 0x2), S[0]);
            Op1(D3D10_SB_OPCODE_EXP, Temp(R, 0x4), S[0]);
            Mov(Temp(R, 0x8), Scalar(1.0f));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_LOGP:
            S[0] = Replicate(S[0], 3);
            S[0].Absolute = 1;
            S[0].Negate = 0;
            if (Major >= 2)
            {
                Write(Op, D3D10_SB_OPCODE_LOG, S, 1);
                return TRUE;
            }
            /* vs 1.x: the exponent, the mantissa in [1, 2), log2(x), 1 */
            R = Scratch();
            Op1(D3D10_SB_OPCODE_LOG, Temp(R, 0x4), S[0]);
            Op1(D3D10_SB_OPCODE_ROUND_NI, Temp(R, 0x1), Replicate(Temp(R), 2));
            Op1(D3D10_SB_OPCODE_EXP, Temp(R, 0x2), Negated(Replicate(Temp(R), 0)));
            Op2(D3D10_SB_OPCODE_MUL, Temp(R, 0x2), Replicate(Temp(R), 1), S[0]);
            Mov(Temp(R, 0x8), Scalar(1.0f));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_POW:
        {
            /* |a|^b through exp2(b * log2 |a|) */
            RX_WARP_OPERAND Magnitude = Replicate(S[0], 3);

            Magnitude.Absolute = 1;
            Magnitude.Negate = 0;
            R = Scratch();
            Op1(D3D10_SB_OPCODE_LOG, Temp(R), Magnitude);
            Op2(D3D10_SB_OPCODE_MUL, Temp(R), Temp(R), Replicate(S[1], 3));
            S[0] = Temp(R);
            Write(Op, D3D10_SB_OPCODE_EXP, S, 1);
            return TRUE;
        }
        case D3DSIO_SINCOS:
        {
            UINT Sine = Scratch();
            RX_WARP_OPERAND List[3];

            R = Scratch();
            List[0] = Temp(Sine);
            List[1] = Temp(R);
            List[2] = Replicate(S[0], 3);
            Emit(D3D10_SB_OPCODE_SINCOS, List, 3);
            Mov(Temp(R, 0x2), Temp(Sine));
            WriteFrom(Op, R);
            return TRUE;
        }
        case D3DSIO_SLT:
        case D3DSIO_SGE:
            R = Scratch();
            Op2((Op.Opcode == D3DSIO_SLT) ? D3D10_SB_OPCODE_LT : D3D10_SB_OPCODE_GE, Temp(R), S[0], S[1]);
            Op2(D3D10_SB_OPCODE_AND, Temp(R), Temp(R), Bits(RxWarp9One, RxWarp9One, RxWarp9One, RxWarp9One));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_SGN:
        {
            UINT Below = Scratch();

            R = Scratch();
            Op2(D3D10_SB_OPCODE_LT, Temp(R), Scalar(0.0f), S[0]);
            Op2(D3D10_SB_OPCODE_LT, Temp(Below), S[0], Scalar(0.0f));
            Op2(D3D10_SB_OPCODE_IADD, Temp(R), Temp(Below), Negated(Temp(R)));
            Op1(D3D10_SB_OPCODE_ITOF, Temp(R), Temp(R));
            WriteFrom(Op, R);
            return TRUE;
        }
        case D3DSIO_LIT:
        {
            /* (1, max(x, 0), x > 0 and y > 0 ? y^w : 0, 1), the power held inside +-128 */
            UINT Power = Scratch();
            UINT Gate = Scratch();

            R = Scratch();
            Mov(Temp(R, 0x9), Scalar(1.0f));
            Op2(D3D10_SB_OPCODE_MAX, Temp(R, 0x2), Replicate(S[0], 0), Scalar(0.0f));
            Op2(D3D10_SB_OPCODE_MAX, Temp(Power, 0x1), Replicate(S[0], 3), Scalar(-127.9961f));
            Op2(D3D10_SB_OPCODE_MIN, Temp(Power, 0x1), Replicate(Temp(Power), 0), Scalar(127.9961f));
            Op1(D3D10_SB_OPCODE_LOG, Temp(Power, 0x2), Replicate(S[0], 1));
            Op2(D3D10_SB_OPCODE_MUL, Temp(Power, 0x2), Replicate(Temp(Power), 1), Replicate(Temp(Power), 0));
            Op1(D3D10_SB_OPCODE_EXP, Temp(Power, 0x4), Replicate(Temp(Power), 1));
            Op2(D3D10_SB_OPCODE_LT, Temp(Gate, 0x1), Scalar(0.0f), Replicate(S[0], 0));
            Op2(D3D10_SB_OPCODE_LT, Temp(Gate, 0x2), Scalar(0.0f), Replicate(S[0], 1));
            Op2(D3D10_SB_OPCODE_AND, Temp(Gate, 0x1), Replicate(Temp(Gate), 0), Replicate(Temp(Gate), 1));
            Op3(D3D10_SB_OPCODE_MOVC, Temp(R, 0x4), Replicate(Temp(Gate), 0), Replicate(Temp(Power), 2), Scalar(0.0f));
            WriteFrom(Op, R);
            return TRUE;
        }
        case D3DSIO_DST:
            R = Scratch();
            Mov(Temp(R, 0x1), Scalar(1.0f));
            Op2(D3D10_SB_OPCODE_MUL, Temp(R, 0x2), S[0], S[1]);
            Mov(Temp(R, 0x4), S[0]);
            Mov(Temp(R, 0x8), S[1]);
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_LRP:
            R = Scratch();
            Op2(D3D10_SB_OPCODE_ADD, Temp(R), S[1], Negated(S[2]));
            S[1] = Temp(R);
            Write(Op, D3D10_SB_OPCODE_MAD, S, 3);
            return TRUE;
        case D3DSIO_NRM:
            R = Scratch();
            Op2(D3D10_SB_OPCODE_DP3, Temp(R, 0x1), S[0], S[0]);
            Op1(D3D10_SB_OPCODE_RSQ, Temp(R, 0x1), Replicate(Temp(R), 0));
            S[1] = Replicate(Temp(R), 0);
            Write(Op, D3D10_SB_OPCODE_MUL, S, 2);
            return TRUE;
        case D3DSIO_CRS:
            R = Scratch();
            Op2(D3D10_SB_OPCODE_MUL, Temp(R), Swizzle(S[0], 2, 0, 1, 3), Swizzle(S[1], 1, 2, 0, 3));
            Op3(D3D10_SB_OPCODE_MAD, Temp(R), Swizzle(S[0], 1, 2, 0, 3), Swizzle(S[1], 2, 0, 1, 3), Negated(Temp(R)));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_M4x4:
        case D3DSIO_M4x3:
        case D3DSIO_M3x4:
        case D3DSIO_M3x3:
        case D3DSIO_M3x2:
        {
            UINT Rows = (Op.Opcode == D3DSIO_M4x4 || Op.Opcode == D3DSIO_M3x4) ? 4 : (Op.Opcode == D3DSIO_M3x2) ? 2 : 3;
            UINT Dot = (Op.Opcode == D3DSIO_M4x4 || Op.Opcode == D3DSIO_M4x3) ? D3D10_SB_OPCODE_DP4 : D3D10_SB_OPCODE_DP3;

            R = Scratch();
            for (UINT Row = 0; Row < Rows; Row++)
            {
                RX_WARP9_PARAM Matrix = Op.Sources[1];

                Matrix.Number += Row;
                Op2(Dot, Temp(R, 1u << Row), S[0], Read(Matrix));
            }
            WriteFrom(Op, R);
            return TRUE;
        }
        case D3DSIO_DP2ADD:
            R = Scratch();
            Op2(D3D10_SB_OPCODE_DP2, Temp(R), S[0], S[1]);
            Op2(D3D10_SB_OPCODE_ADD, Temp(R), Temp(R), Replicate(S[2], 0));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_CMP:
            R = Scratch();
            Op2(D3D10_SB_OPCODE_GE, Temp(R), S[0], Scalar(0.0f));
            S[0] = Temp(R);
            S[1] = Plain(S[1]);
            S[2] = Plain(S[2]);
            Write(Op, D3D10_SB_OPCODE_MOVC, S, 3);
            return TRUE;
        case D3DSIO_CND:
            /* ps 1.1 to 1.3 test r0.a alone */
            R = Scratch();
            Op2(D3D10_SB_OPCODE_LT, Temp(R), Scalar(0.5f), Ps13 ? Replicate(S[0], 3) : S[0]);
            S[0] = Temp(R);
            S[1] = Plain(S[1]);
            S[2] = Plain(S[2]);
            Write(Op, D3D10_SB_OPCODE_MOVC, S, 3);
            return TRUE;
        case D3DSIO_BEM:
        {
            RX_WARP_OPERAND Matrix = Constant(RxWarp9BufferExtra, RxWarp9PsBumpMatrix + (Op.Destination.Number & 7));

            R = Scratch();
            Mov(Temp(R), S[0]);
            Op3(D3D10_SB_OPCODE_MAD, Temp(R, 0x1), Replicate(Matrix, 0), Replicate(S[1], 0), Replicate(Temp(R), 0));
            Op3(D3D10_SB_OPCODE_MAD, Temp(R, 0x1), Replicate(Matrix, 2), Replicate(S[1], 1), Replicate(Temp(R), 0));
            Op3(D3D10_SB_OPCODE_MAD, Temp(R, 0x2), Replicate(Matrix, 1), Replicate(S[1], 0), Replicate(Temp(R), 1));
            Op3(D3D10_SB_OPCODE_MAD, Temp(R, 0x2), Replicate(Matrix, 3), Replicate(S[1], 1), Replicate(Temp(R), 1));
            WriteFrom(Op, R);
            return TRUE;
        }

        /* Lookups of models 2 and 3 */
        case D3DSIO_TEX:
            if (Major >= 2)
            {
                UINT Slot = Op.Sources[1].Number;
                UINT Control = Op.Token & D3DSP_OPCODESPECIFICCONTROL_MASK;
                RX_WARP_OPERAND Coordinate = S[0];

                R = Scratch();
                if (Control == D3DSI_TEXLD_PROJECT)
                {
                    UINT Divided = Scratch();

                    Op2(D3D10_SB_OPCODE_DIV, Temp(Divided), Coordinate, Replicate(Coordinate, 3));
                    Fetch(D3D10_SB_OPCODE_SAMPLE, R, Temp(Divided), Slot, nullptr, 0, &Op.Sources[1]);
                }
                else if (Control == D3DSI_TEXLD_BIAS)
                {
                    RX_WARP_OPERAND Bias = Replicate(Coordinate, 3);

                    Fetch(D3D10_SB_OPCODE_SAMPLE_B, R, Coordinate, Slot, &Bias, 1, &Op.Sources[1]);
                }
                else
                {
                    Fetch(D3D10_SB_OPCODE_SAMPLE, R, Coordinate, Slot, nullptr, 0, &Op.Sources[1]);
                }
                WriteFrom(Op, R);
                return TRUE;
            }
            R = Scratch();
            if (Ps13)
            {
                StageFetch(Op.Destination.Number, R, Input(RxWarp9LinkTexture + Op.Destination.Number), TRUE);
                Mov(Temp(RxWarp9TempTexture + Op.Destination.Number), Temp(R));
                return TRUE;
            }
            /* ps 1.4 texld r#, src: the stage of the destination's number */
            StageFetch(Op.Destination.Number, R, S[0], FALSE);
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_TEXLDL:
        {
            RX_WARP_OPERAND Level = Replicate(S[0], 3);
            UINT Slot = Op.Sources[1].Number;

            R = Scratch();
            Fetch(D3D10_SB_OPCODE_SAMPLE_L, R, S[0], Slot, &Level, 1, &Op.Sources[1]);
            WriteFrom(Op, R);
            return TRUE;
        }
        case D3DSIO_TEXLDD:
        {
            RX_WARP_OPERAND Gradients[2] = { S[2], S[3] };
            UINT Slot = Op.Sources[1].Number;

            R = Scratch();
            Fetch(D3D10_SB_OPCODE_SAMPLE_D, R, S[0], Slot, Gradients, 2, &Op.Sources[1]);
            WriteFrom(Op, R);
            return TRUE;
        }

        /* ps 1.x texture addressing */
        case D3DSIO_TEXCOORD:
            if (Ps13)
            {
                UINT Stage = Op.Destination.Number;

                Mov(Temp(RxWarp9TempTexture + Stage), Input(RxWarp9LinkTexture + Stage), TRUE);
                Mov(Temp(RxWarp9TempTexture + Stage, 0x8), Scalar(1.0f));
                return TRUE;
            }
            /* texcrd copies the coordinate as it is */
            R = Scratch();
            Mov(Temp(R), S[0]);
            Mov(Temp(R, 0x8), Scalar(1.0f));
            WriteFrom(Op, R);
            return TRUE;
        case D3DSIO_TEXBEM:
        case D3DSIO_TEXBEML:
        {
            UINT Stage = Op.Destination.Number & 7;
            RX_WARP_OPERAND Matrix = Constant(RxWarp9BufferExtra, RxWarp9PsBumpMatrix + Stage);
            UINT Coordinate = Scratch();

            R = Scratch();
            Mov(Temp(Coordinate), Input(RxWarp9LinkTexture + Stage));
            Op3(D3D10_SB_OPCODE_MAD, Temp(Coordinate, 0x1), Replicate(Matrix, 0), Replicate(S[0], 0), Replicate(Temp(Coordinate), 0));
            Op3(D3D10_SB_OPCODE_MAD, Temp(Coordinate, 0x1), Replicate(Matrix, 2), Replicate(S[0], 1), Replicate(Temp(Coordinate), 0));
            Op3(D3D10_SB_OPCODE_MAD, Temp(Coordinate, 0x2), Replicate(Matrix, 1), Replicate(S[0], 0), Replicate(Temp(Coordinate), 1));
            Op3(D3D10_SB_OPCODE_MAD, Temp(Coordinate, 0x2), Replicate(Matrix, 3), Replicate(S[0], 1), Replicate(Temp(Coordinate), 1));
            StageFetch(Stage, R, Temp(Coordinate), FALSE);
            if (Op.Opcode == D3DSIO_TEXBEML)
            {
                RX_WARP_OPERAND Luminance = Constant(RxWarp9BufferExtra, RxWarp9PsBumpLuminance + Stage);
                UINT Scale = Scratch();

                Op3(D3D10_SB_OPCODE_MAD, Temp(Scale, 0x1), Replicate(S[0], 2), Replicate(Luminance, 0), Replicate(Luminance, 1), TRUE);
                Op2(D3D10_SB_OPCODE_MUL, Temp(R, 0x7), Temp(R), Replicate(Temp(Scale), 0));
            }
            Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
            return TRUE;
        }
        case D3DSIO_TEXREG2AR:
        case D3DSIO_TEXREG2GB:
        case D3DSIO_TEXREG2RGB:
        {
            UINT Stage = Op.Destination.Number & 7;
            RX_WARP_OPERAND Coordinate = (Op.Opcode == D3DSIO_TEXREG2AR) ? Swizzle(S[0], 3, 0, 2, 3) :
                                         (Op.Opcode == D3DSIO_TEXREG2GB) ? Swizzle(S[0], 1, 2, 2, 3) : S[0];

            R = Scratch();
            StageFetch(Stage, R, Coordinate, FALSE);
            Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
            return TRUE;
        }
        case D3DSIO_TEXM3x2PAD:
        case D3DSIO_TEXM3x3PAD:
        {
            /* The row this pad fills follows from which stage it names relative to the final instruction */
            UINT Stage = Op.Destination.Number & 7;
            UINT Row = 0;

            for (UINT Ahead = Index + 1; Ahead < (UINT)Ops.size(); Ahead++)
            {
                UINT Code = Ops[Ahead].Opcode;

                if (Code == D3DSIO_TEXM3x2PAD || Code == D3DSIO_TEXM3x3PAD)
                    continue;
                if (Code == D3DSIO_TEXM3x2TEX || Code == D3DSIO_TEXM3x2DEPTH)
                    Row = 1 - ((Ops[Ahead].Destination.Number - Stage) & 1);
                else
                    Row = (UINT)(2 - (INT)(Ops[Ahead].Destination.Number - Stage));
                break;
            }
            if (Row > 2)
                Row = 0;
            Op2(D3D10_SB_OPCODE_DP3, Temp(RxWarp9TempMatrix, 1u << Row), Input(RxWarp9LinkTexture + Stage), S[0]);
            return TRUE;
        }
        case D3DSIO_TEXM3x2TEX:
        case D3DSIO_TEXM3x2DEPTH:
        {
            UINT Stage = Op.Destination.Number & 7;

            Op2(D3D10_SB_OPCODE_DP3, Temp(RxWarp9TempMatrix, 0x2), Input(RxWarp9LinkTexture + Stage), S[0]);
            if (Op.Opcode == D3DSIO_TEXM3x2DEPTH)
            {
                UINT Zero = Scratch();

                R = Scratch();
                Op2(D3D10_SB_OPCODE_DIV, Temp(R, 0x1), Replicate(Temp(RxWarp9TempMatrix), 0), Replicate(Temp(RxWarp9TempMatrix), 1));
                Op2(D3D10_SB_OPCODE_EQ, Temp(Zero, 0x1), Replicate(Temp(RxWarp9TempMatrix), 1), Scalar(0.0f));
                Op3(D3D10_SB_OPCODE_MOVC, Temp(RxWarp9TempDepth, 0x1), Replicate(Temp(Zero), 0), Scalar(1.0f), Replicate(Temp(R), 0));
                return TRUE;
            }
            R = Scratch();
            Mov(Temp(R), Temp(RxWarp9TempMatrix));
            Mov(Temp(R, 0xC), Scalar(0.0f));
            StageFetch(Stage, R, Temp(R), FALSE);
            Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
            return TRUE;
        }
        case D3DSIO_TEXM3x3TEX:
        case D3DSIO_TEXM3x3:
        case D3DSIO_TEXM3x3SPEC:
        case D3DSIO_TEXM3x3VSPEC:
        {
            UINT Stage = Op.Destination.Number & 7;

            Op2(D3D10_SB_OPCODE_DP3, Temp(RxWarp9TempMatrix, 0x4), Input(RxWarp9LinkTexture + Stage), S[0]);
            R = Scratch();
            if (Op.Opcode == D3DSIO_TEXM3x3)
            {
                Mov(Temp(RxWarp9TempTexture + Stage), Temp(RxWarp9TempMatrix));
                Mov(Temp(RxWarp9TempTexture + Stage, 0x8), Scalar(1.0f));
                return TRUE;
            }
            if (Op.Opcode == D3DSIO_TEXM3x3TEX)
            {
                StageFetch(Stage, R, Temp(RxWarp9TempMatrix), FALSE);
                Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
                return TRUE;
            }

            /* Reflect the eye vector about the normal: 2 N (N.E) / (N.N) - E */
            UINT Eye = Scratch();
            UINT Dots = Scratch();

            if (Op.Opcode == D3DSIO_TEXM3x3SPEC)
            {
                Mov(Temp(Eye), S[1]);
            }
            else
            {
                Mov(Temp(Eye, 0x1), Replicate(Input(RxWarp9LinkTexture + Stage - 2), 3));
                Mov(Temp(Eye, 0x2), Replicate(Input(RxWarp9LinkTexture + Stage - 1), 3));
                Mov(Temp(Eye, 0x4), Replicate(Input(RxWarp9LinkTexture + Stage), 3));
            }
            Op2(D3D10_SB_OPCODE_DP3, Temp(Dots, 0x1), Temp(RxWarp9TempMatrix), Temp(Eye));
            Op2(D3D10_SB_OPCODE_DP3, Temp(Dots, 0x2), Temp(RxWarp9TempMatrix), Temp(RxWarp9TempMatrix));
            Op2(D3D10_SB_OPCODE_DIV, Temp(Dots, 0x1), Replicate(Temp(Dots), 0), Replicate(Temp(Dots), 1));
            Op2(D3D10_SB_OPCODE_ADD, Temp(Dots, 0x1), Replicate(Temp(Dots), 0), Replicate(Temp(Dots), 0));
            Op3(D3D10_SB_OPCODE_MAD, Temp(R, 0x7), Temp(RxWarp9TempMatrix), Replicate(Temp(Dots), 0), Negated(Temp(Eye)));
            StageFetch(Stage, R, Temp(R), FALSE);
            Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
            return TRUE;
        }
        case D3DSIO_TEXDP3TEX:
        case D3DSIO_TEXDP3:
        {
            UINT Stage = Op.Destination.Number & 7;

            R = Scratch();
            Op2(D3D10_SB_OPCODE_DP3, Temp(R), Input(RxWarp9LinkTexture + Stage), S[0]);
            if (Op.Opcode == D3DSIO_TEXDP3TEX)
            {
                Mov(Temp(R, 0xE), Scalar(0.0f));
                StageFetch(Stage, R, Temp(R), FALSE);
            }
            Mov(Temp(RxWarp9TempTexture + Stage), Temp(R));
            return TRUE;
        }
        case D3DSIO_TEXDEPTH:
        {
            RX_WARP_OPERAND Value = Base(Op.Destination);
            UINT Zero = Scratch();

            R = Scratch();
            Op2(D3D10_SB_OPCODE_DIV, Temp(R, 0x1), Replicate(Value, 0), Replicate(Value, 1));
            Op2(D3D10_SB_OPCODE_EQ, Temp(Zero, 0x1), Replicate(Value, 1), Scalar(0.0f));
            Op3(D3D10_SB_OPCODE_MOVC, Temp(RxWarp9TempDepth, 0x1), Replicate(Temp(Zero), 0), Scalar(1.0f), Replicate(Temp(R), 0));
            return TRUE;
        }
        default:
            break;
    }
    return FALSE;
}

/* Lowers from First until the end of the main program, or the ret that closes a subroutine */
BOOLEAN
RxWarp9Translator::Run(
    _In_ UINT First)
{
    UINT Nesting = 0;

    for (UINT Index = First; Index < (UINT)Ops.size();)
    {
        UINT Opcode = Ops[Index].Opcode;
        UINT Next;

        if (Opcode == D3DSIO_LABEL)
            return TRUE;
        if (Opcode == D3DSIO_RET && Nesting == 0)
            return TRUE;
        if (Opcode == D3DSIO_IF || Opcode == D3DSIO_IFC || Opcode == D3DSIO_LOOP || Opcode == D3DSIO_REP)
            Nesting += 1;
        else if ((Opcode == D3DSIO_ENDIF || Opcode == D3DSIO_ENDLOOP || Opcode == D3DSIO_ENDREP) && Nesting > 0)
            Nesting -= 1;
        if (!Lower(Index, &Next))
            return FALSE;
        Index = Next;
    }
    return TRUE;
}

/* Clip distances, then the half pixel shift that puts Direct3D 9 pixel centers where WARP samples */
VOID
RxWarp9Translator::Position(
    _In_ const RX_WARP_OPERAND &Value,
    _In_ UINT ClipPlanes)
{
    for (UINT Plane = 0; Plane < RxWarp9ClipPlanes; Plane++)
    {
        UINT Register = RxWarp9LinkClip + Plane / 4;
        UINT Mask = 1u << (Plane % 4);

        if (!(ClipPlanes & (1u << Plane)))
            continue;
        Op2(D3D10_SB_OPCODE_DP4, Output(Register, Mask), Value, Constant(RxWarp9BufferExtra, RxWarp9VsClipPlane + Plane));
        DeclareOutput(Register, Mask, D3D10_SB_NAME_CLIP_DISTANCE);
    }
    Op3(D3D10_SB_OPCODE_MAD, Output(RxWarp9LinkPosition, 0x3), Replicate(Value, 3), Constant(RxWarp9BufferExtra, RxWarp9VsHalfPixel),
        Value);
    Mov(Output(RxWarp9LinkPosition, 0xC), Value);
    DeclareOutput(RxWarp9LinkPosition, 0xF, D3D10_SB_NAME_POSITION);
}

static
UINT
RxWarp9LowestComponent(
    _In_ UINT Mask)
{
    for (UINT Component = 0; Component < 4; Component++)
    {
        if (Mask & (1u << Component))
            return Component;
    }
    return 0;
}

VOID
RxWarp9Translator::VertexEpilogue(
    _In_ const RX_WARP9_VERTEX_KEY *Key)
{
    if (Source->Major < 3)
    {
        Position(Temp(RxWarp9TempOutput), Key->ClipPlanes);
        Mov(Output(RxWarp9LinkColor), Temp(RxWarp9TempOutput + 1), TRUE);
        Mov(Output(RxWarp9LinkColor + 1), Temp(RxWarp9TempOutput + 2), TRUE);
        DeclareOutput(RxWarp9LinkColor, 0xF);
        DeclareOutput(RxWarp9LinkColor + 1, 0xF);
        for (UINT Stage = 0; Stage < 8; Stage++)
        {
            Mov(Output(RxWarp9LinkTexture + Stage), Temp(RxWarp9TempOutput + 3 + Stage));
            DeclareOutput(RxWarp9LinkTexture + Stage, 0xF);
        }
        if (Source->WritesFog)
            Mov(Output(RxWarp9LinkFog, 0x1), Replicate(Temp(RxWarp9TempOutput + 11), 0), TRUE);
        else
            Mov(Output(RxWarp9LinkFog, 0x1), Scalar(1.0f));
        DeclareOutput(RxWarp9LinkFog, 0x1);
        if (Source->WritesPointSize)
        {
            Mov(Output(RxWarp9LinkPointSize, 0x1), Replicate(Temp(RxWarp9TempOutput + 12), 0));
            DeclareOutput(RxWarp9LinkPointSize, 0x1);
        }
        return;
    }

    /* vs 3.0: each declared output goes to its semantic's register, starting at x */
    BOOLEAN Placed = FALSE;

    for (const RX_WARP9_DECLARED &Declared : Source->Outputs)
    {
        UINT Low = RxWarp9LowestComponent(Declared.Mask);
        UINT Register = RxWarp9LinkRegister(Declared.Usage, Declared.Index);
        UINT Mask = 0;
        RX_WARP_OPERAND Value = Temp(RxWarp9TempOutput + Declared.Register);

        if (Declared.Usage == D3DDECLUSAGE_POSITION && Declared.Index == 0)
        {
            Position(Value, Key->ClipPlanes);
            Placed = TRUE;
            continue;
        }
        if (Register >= RxWarpMaxRegisters || Register == RxWarp9LinkPosition)
            continue;
        for (UINT Component = 0; Component + Low < 4; Component++)
        {
            if (Declared.Mask & (1u << (Component + Low)))
                Mask |= 1u << Component;
        }
        Value = Swizzle(Value, Low, (Low + 1 < 4) ? Low + 1 : 3, (Low + 2 < 4) ? Low + 2 : 3, 3);
        Mov(Output(Register, Mask), Value);
        DeclareOutput(Register, Mask);
    }
    if (!Placed)
        Position(Temp(RxWarp9TempOutput), Key->ClipPlanes);
    if (!Source->WritesFog)
    {
        Mov(Output(RxWarp9LinkFog, 0x1), Scalar(1.0f));
        DeclareOutput(RxWarp9LinkFog, 0x1);
    }
}

BOOLEAN
RxWarp9Translator::Vertex(
    _In_ const RX_WARP9_VERTEX_KEY *Key)
{
    if (!Prepare())
        return FALSE;
    Out->Type = D3D10_SB_VERTEX_SHADER;

    /* Inputs land in temps, converted where the declaration's type has no direct WARP format */
    for (const RX_WARP9_DECLARED &Declared : Source->Inputs)
    {
        UINT Register = Declared.Register;
        UINT Convert = (Key->Convert[Register / 8] >> ((Register % 8) * 4)) & 0xF;
        RX_WARP_OPERAND Into = Temp(RxWarp9TempInput + Register);
        UINT R;

        DeclareInput(Register, 0xF, 0);
        switch (Convert)
        {
            case RxWarp9ConvertMissing:
                Mov(Into, Float(0.0f, 0.0f, 0.0f, 1.0f));
                break;
            case RxWarp9ConvertUnsigned:
                Op1(D3D10_SB_OPCODE_UTOF, Into, Input(Register));
                break;
            case RxWarp9ConvertSigned:
                Op1(D3D10_SB_OPCODE_ITOF, Into, Input(Register));
                break;
            case RxWarp9ConvertUdec3:
                Op1(D3D10_SB_OPCODE_UTOF, Masked(Into, 0x7), Input(Register));
                Mov(Masked(Into, 0x8), Scalar(1.0f));
                break;
            case RxWarp9ConvertDec3n:
                R = RxWarp9TempScratch;
                Op2(D3D10_SB_OPCODE_ISHL, Temp(R), Input(Register), Bits(22, 22, 22, 22));
                Op2(D3D10_SB_OPCODE_ISHR, Temp(R), Temp(R), Bits(22, 22, 22, 22));
                Op1(D3D10_SB_OPCODE_ITOF, Temp(R), Temp(R));
                Op2(D3D10_SB_OPCODE_MUL, Masked(Into, 0x7), Temp(R), Scalar(1.0f / 511.0f));
                Mov(Masked(Into, 0x8), Scalar(1.0f));
                break;
            default:
                Mov(Into, Input(Register));
                break;
        }
    }
    for (UINT Slot = 0; Slot < 13; Slot++)
        Mov(Temp(RxWarp9TempOutput + Slot), Float(0.0f, 0.0f, 0.0f, 1.0f));
    if (Source->Major < 3)
        Mov(Temp(RxWarp9TempOutput + 1), Float(1.0f, 1.0f, 1.0f, 1.0f));

    if (!Run(0))
        return FALSE;
    VertexEpilogue(Key);
    if (Out->OutputCount < RxWarp9LinkPointSize + 1)
        Out->OutputCount = RxWarp9LinkPointSize + 1;
    return SUCCEEDED(Out->Decode(nullptr, 0, 0));
}

BOOLEAN
RxWarp9Translator::Pixel(
    _In_ const RX_WARP9_PIXEL_KEY *Key)
{
    UINT Major = Source->Major;
    UINT ColorMode = Key->Flat ? D3D10_SB_INTERPOLATION_CONSTANT : D3D10_SB_INTERPOLATION_LINEAR;
    UINT Color;
    UINT TargetMask = Source->TargetMask ? Source->TargetMask : 1;

    PixelKey = Key;
    if (!Prepare())
        return FALSE;
    Out->Type = D3D10_SB_PIXEL_SHADER;

    /* Inputs into temps: 3.0 by semantic, older models by their fixed color and texture registers */
    if (Major >= 3)
    {
        for (const RX_WARP9_DECLARED &Declared : Source->Inputs)
        {
            UINT Register = RxWarp9LinkRegister(Declared.Usage, Declared.Index);
            UINT Low = RxWarp9LowestComponent(Declared.Mask);
            UINT Mode = D3D10_SB_INTERPOLATION_LINEAR;
            UINT8 Pick[4];

            if (Declared.Type != D3DSPR_INPUT || Register >= RxWarpMaxRegisters || Register == RxWarp9LinkPosition)
                continue;
            if (Declared.Usage == D3DDECLUSAGE_COLOR)
                Mode = ColorMode;
            if (Declared.Centroid && Mode == D3D10_SB_INTERPOLATION_LINEAR)
                Mode = D3D10_SB_INTERPOLATION_LINEAR_CENTROID;
            DeclareInput(Register, 0xF, Mode);
            for (UINT Component = 0; Component < 4; Component++)
                Pick[Component] = (UINT8)((Component >= Low) ? Component - Low : 0);
            Mov(Temp(RxWarp9TempInput + Declared.Register, Declared.Mask), Swizzle(Input(Register), Pick[0], Pick[1], Pick[2], Pick[3]));
        }
    }
    else
    {
        BOOLEAN Centroid[10] = {};

        for (const RX_WARP9_DECLARED &Declared : Source->Inputs)
        {
            if (Declared.Type == D3DSPR_INPUT && Declared.Register < 2)
                Centroid[Declared.Register] = Declared.Centroid;
            else if (Declared.Type == D3DSPR_TEXTURE && Declared.Register < 8)
                Centroid[2 + Declared.Register] = Declared.Centroid;
        }
        for (UINT Index = 0; Index < 2; Index++)
        {
            UINT Mode = (Centroid[Index] && !Key->Flat) ? D3D10_SB_INTERPOLATION_LINEAR_CENTROID : ColorMode;

            DeclareInput(RxWarp9LinkColor + Index, 0xF, Mode);
            Mov(Temp(RxWarp9TempInput + Index), Input(RxWarp9LinkColor + Index));
        }
        for (UINT Stage = 0; Stage < 8; Stage++)
        {
            UINT Mode = Centroid[2 + Stage] ? D3D10_SB_INTERPOLATION_LINEAR_CENTROID : D3D10_SB_INTERPOLATION_LINEAR;

            DeclareInput(RxWarp9LinkTexture + Stage, 0xF, Mode);
            Mov(Temp(RxWarp9TempCoord + Stage), Input(RxWarp9LinkTexture + Stage));
        }
    }
    if (Source->UsesPosition || (Key->FogMode > 1 && Major < 3))
    {
        DeclareInput(RxWarp9LinkPosition, 0xF, D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE, D3D10_SB_NAME_POSITION);
        Op2(D3D10_SB_OPCODE_ADD, Temp(RxWarp9TempPosition), Input(RxWarp9LinkPosition), Float(-0.5f, -0.5f, 0.0f, 0.0f));
    }
    if (Source->UsesFace)
    {
        DeclareInput(RxWarp9LinkFace, 0x1, D3D10_SB_INTERPOLATION_CONSTANT, D3D10_SB_NAME_IS_FRONT_FACE);
        Op3(D3D10_SB_OPCODE_MOVC, Temp(RxWarp9TempFace), Replicate(Input(RxWarp9LinkFace), 0), Scalar(1.0f), Scalar(-1.0f));
    }
    if (Key->FogMode == 1 && Major < 3)
        DeclareInput(RxWarp9LinkFog, 0x1, D3D10_SB_INTERPOLATION_LINEAR);

    if (!Run(0))
        return FALSE;

    /* Fog blends the first color toward the fog color by the factor, for models before 3.0 */
    Color = (Major < 2) ? 0 : RxWarp9TempColor;
    if (Key->FogMode != 0 && Major < 3)
    {
        UINT Factor = RxWarp9TempScratch;
        UINT Blend = RxWarp9TempScratch + 1;
        RX_WARP_OPERAND Fog = Constant(RxWarp9BufferExtra, RxWarp9PsFog);
        RX_WARP_OPERAND Distance = Replicate(Input(RxWarp9LinkPosition), Key->FogFromW ? 3 : 2);

        switch (Key->FogMode)
        {
            case 1:
                Mov(Temp(Factor, 0x1), Replicate(Input(RxWarp9LinkFog), 0));
                break;
            case D3DFOG_EXP + 1:
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Distance, Replicate(Fog, 2));
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Replicate(Temp(Factor), 0), Scalar(-1.442695f));
                Op1(D3D10_SB_OPCODE_EXP, Temp(Factor, 0x1), Replicate(Temp(Factor), 0));
                break;
            case D3DFOG_EXP2 + 1:
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Distance, Replicate(Fog, 2));
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Replicate(Temp(Factor), 0), Replicate(Temp(Factor), 0));
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Replicate(Temp(Factor), 0), Scalar(-1.442695f));
                Op1(D3D10_SB_OPCODE_EXP, Temp(Factor, 0x1), Replicate(Temp(Factor), 0));
                break;
            default:
                Op2(D3D10_SB_OPCODE_ADD, Temp(Factor, 0x1), Replicate(Fog, 1), Negated(Distance));
                Op2(D3D10_SB_OPCODE_MUL, Temp(Factor, 0x1), Replicate(Temp(Factor), 0), Replicate(Fog, 3));
                break;
        }
        Mov(Temp(Factor, 0x1), Replicate(Temp(Factor), 0), TRUE);
        Op2(D3D10_SB_OPCODE_ADD, Temp(Blend, 0x7), Temp(Color), Negated(Constant(RxWarp9BufferExtra, RxWarp9PsFogColor)));
        Op3(D3D10_SB_OPCODE_MAD, Temp(Color, 0x7), Temp(Blend), Replicate(Temp(Factor), 0),
            Constant(RxWarp9BufferExtra, RxWarp9PsFogColor));
    }

    /* Alpha test compares the eight bit alpha with the reference */
    if (Key->AlphaFunc != 0 && Key->AlphaFunc != D3DCMP_ALWAYS)
    {
        UINT Alpha = RxWarp9TempScratch;
        UINT Pass = RxWarp9TempScratch + 1;
        RX_WARP_OPERAND Reference = Replicate(Constant(RxWarp9BufferExtra, RxWarp9PsAlphaRef), 0);

        Mov(Temp(Alpha, 0x1), Replicate(Temp(Color), 3), TRUE);
        Op2(D3D10_SB_OPCODE_MUL, Temp(Alpha, 0x1), Replicate(Temp(Alpha), 0), Scalar(255.0f));
        Op1(D3D10_SB_OPCODE_ROUND_NE, Temp(Alpha, 0x1), Replicate(Temp(Alpha), 0));
        switch (Key->AlphaFunc)
        {
            case D3DCMP_LESS:
                Op2(D3D10_SB_OPCODE_LT, Temp(Pass, 0x1), Replicate(Temp(Alpha), 0), Reference);
                break;
            case D3DCMP_EQUAL:
                Op2(D3D10_SB_OPCODE_EQ, Temp(Pass, 0x1), Replicate(Temp(Alpha), 0), Reference);
                break;
            case D3DCMP_LESSEQUAL:
                Op2(D3D10_SB_OPCODE_GE, Temp(Pass, 0x1), Reference, Replicate(Temp(Alpha), 0));
                break;
            case D3DCMP_GREATER:
                Op2(D3D10_SB_OPCODE_LT, Temp(Pass, 0x1), Reference, Replicate(Temp(Alpha), 0));
                break;
            case D3DCMP_NOTEQUAL:
                Op2(D3D10_SB_OPCODE_NE, Temp(Pass, 0x1), Replicate(Temp(Alpha), 0), Reference);
                break;
            case D3DCMP_GREATEREQUAL:
                Op2(D3D10_SB_OPCODE_GE, Temp(Pass, 0x1), Replicate(Temp(Alpha), 0), Reference);
                break;
            default:
                Mov(Temp(Pass, 0x1), Bits(0, 0, 0, 0));
                break;
        }
        Test(D3D10_SB_OPCODE_DISCARD, Replicate(Temp(Pass), 0), FALSE);
        Out->Discards = TRUE;
    }

    for (UINT Index = 0; Index < RxWarp9Targets; Index++)
    {
        RX_WARP_OPERAND Value = Temp((Major < 2) ? 0 : RxWarp9TempColor + Index);

        if (!(TargetMask & (1u << Index)))
            continue;
        if (Key->SwapTargets & (1u << Index))
            Value = Swizzle(Value, 2, 1, 0, 3);
        Mov(Output(Index), Value);
        DeclareOutput(Index, 0xF);
    }
    if (Source->WritesDepth)
    {
        RX_WARP_OPERAND Depth = Blank(D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH);

        Depth.Dimensions = 0;
        Depth.Mask = 0x1;
        Mov(Depth, Replicate(Temp(RxWarp9TempDepth), 0), TRUE);
        Out->WritesDepth = TRUE;
    }
    return SUCCEEDED(Out->Decode(nullptr, 0, 0));
}

RxWarpShader *
RxWarp9TranslateVertex(
    _In_ const RxWarp9Shader *Shader,
    _In_ const RX_WARP9_VERTEX_KEY *Key)
{
    RxWarpShader *Program = new (std::nothrow) RxWarpShader();

    if (Program == nullptr)
        return nullptr;
    RxWarp9Translator Translator(Shader, Program);

    if (!Translator.Vertex(Key))
    {
        delete Program;
        return nullptr;
    }
    return Program;
}

RxWarpShader *
RxWarp9TranslatePixel(
    _In_ const RxWarp9Shader *Shader,
    _In_ const RX_WARP9_PIXEL_KEY *Key)
{
    RxWarpShader *Program = new (std::nothrow) RxWarpShader();

    if (Program == nullptr)
        return nullptr;
    RxWarp9Translator Translator(Shader, Program);

    if (!Translator.Pixel(Key))
    {
        delete Program;
        return nullptr;
    }
    return Program;
}

/*
 * Pretransformed vertices: x and y are window coordinates with integer pixel centers, z is the
 * depth itself and the last is 1/w. Each element comes in through the register of its position.
 */
RxWarpShader *
RxWarp9BuildPassthrough(
    _In_ const RxWarp9Declaration *Declaration)
{
    RxWarpShader *Program = new (std::nothrow) RxWarpShader();
    RX_WARP_OPERAND Transform = RxWarp9Builder::Constant(RxWarp9BufferExtra, RxWarp9VsTransformed);
    BOOLEAN Diffuse = FALSE;
    BOOLEAN Specular = FALSE;
    UINT SpecularRegister = 0;

    if (Program == nullptr)
        return nullptr;
    RxWarp9Builder Build(Program);

    Program->Type = D3D10_SB_VERTEX_SHADER;
    Program->TempCount = 4;
    Program->ConstantMask = 0xF;
    for (UINT Index = 0; Index < (UINT)Declaration->Elements.size() && Index < 16; Index++)
    {
        const D3DDDIVERTEXELEMENT &Element = Declaration->Elements[Index];
        RX_WARP_OPERAND Value = RxWarp9Builder::Input(Index);
        UINT Register;

        Build.DeclareInput(Index, 0xF, 0);
        if (Element.Usage == D3DDECLUSAGE_POSITIONT && Element.UsageIndex == 0)
        {
            RX_WARP_OPERAND W = RxWarp9Builder::Temp(0);

            Build.Op1(D3D11_SB_OPCODE_RCP, RxWarp9Builder::Temp(0, 0x8), RxWarp9Builder::Replicate(Value, 3));
            Build.Op3(D3D10_SB_OPCODE_MAD, RxWarp9Builder::Temp(0, 0x3), Value, RxWarp9Builder::Swizzle(Transform, 0, 1, 0, 1),
                      RxWarp9Builder::Swizzle(Transform, 2, 3, 2, 3));
            Build.Mov(RxWarp9Builder::Temp(0, 0x4), Value);
            Build.Op2(D3D10_SB_OPCODE_MUL, RxWarp9Builder::Output(RxWarp9LinkPosition, 0x7), RxWarp9Builder::Temp(0),
                      RxWarp9Builder::Replicate(W, 3));
            Build.Mov(RxWarp9Builder::Output(RxWarp9LinkPosition, 0x8), RxWarp9Builder::Replicate(W, 3));
            Build.DeclareOutput(RxWarp9LinkPosition, 0xF, D3D10_SB_NAME_POSITION);
            continue;
        }
        Register = RxWarp9LinkRegister(Element.Usage, Element.UsageIndex);
        if (Register >= RxWarpMaxRegisters || Register == RxWarp9LinkPosition)
            continue;
        if (Element.Usage == D3DDECLUSAGE_COLOR && Element.UsageIndex == 0)
            Diffuse = TRUE;
        if (Element.Usage == D3DDECLUSAGE_COLOR && Element.UsageIndex == 1)
        {
            Specular = TRUE;
            SpecularRegister = Index;
        }
        Build.Mov(RxWarp9Builder::Output(Register), Value);
        Build.DeclareOutput(Register, 0xF);
    }

    /* Without a diffuse color vertices are white; the fog factor rides in the specular alpha */
    if (!Diffuse)
    {
        Build.Mov(RxWarp9Builder::Output(RxWarp9LinkColor), RxWarp9Builder::Scalar(1.0f));
        Build.DeclareOutput(RxWarp9LinkColor, 0xF);
    }
    if (Specular)
        Build.Mov(RxWarp9Builder::Output(RxWarp9LinkFog, 0x1), RxWarp9Builder::Replicate(RxWarp9Builder::Input(SpecularRegister), 3));
    else
        Build.Mov(RxWarp9Builder::Output(RxWarp9LinkFog, 0x1), RxWarp9Builder::Scalar(1.0f));
    Build.DeclareOutput(RxWarp9LinkFog, 0x1);
    if (Program->OutputCount < RxWarp9LinkPointSize + 1)
        Program->OutputCount = RxWarp9LinkPointSize + 1;
    if (FAILED(Program->Decode(nullptr, 0, 0)))
    {
        delete Program;
        return nullptr;
    }
    return Program;
}

/*
 * Points larger than a pixel, and sprites: each point becomes a square of the point size in pixels,
 * as a strip of four. Sprites also replace every texture coordinate with the corner's.
 */
RxWarpShader *
RxWarp9BuildPointExpander(
    _In_ BOOLEAN Sprite,
    _In_ BOOLEAN ShaderSize)
{
    static const FLOAT Corners[4][4] =
    {
        { -1.0f, 1.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f, 0.0f },
        { -1.0f, -1.0f, 0.0f, 1.0f },
        { 1.0f, -1.0f, 1.0f, 1.0f },
    };
    RxWarpShader *Program = new (std::nothrow) RxWarpShader();
    RX_WARP_OPERAND Point = RxWarp9Builder::Constant(RxWarp9BufferExtra, RxWarp9VsPoint);
    RX_WARP_OPERAND Viewport = RxWarp9Builder::Constant(RxWarp9BufferExtra, RxWarp9VsViewport);
    RX_WARP_OPERAND Center = RxWarp9Builder::VertexInput(0, RxWarp9LinkPosition);

    if (Program == nullptr)
        return nullptr;
    RxWarp9Builder Build(Program);

    Program->Type = D3D10_SB_GEOMETRY_SHADER;
    Program->TempCount = 2;
    Program->ConstantMask = 0xF;
    Program->GsInputPrimitive = D3D10_SB_PRIMITIVE_POINT;
    Program->GsOutputTopology = D3D10_SB_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    Program->GsMaxVertices = 4;
    for (UINT Register = 0; Register < RxWarpMaxRegisters; Register++)
    {
        Program->InputMask[Register] = 0xF;
        Program->OutputMask[Register] = 0xF;
    }
    Program->InputCount = RxWarpMaxRegisters;
    Program->OutputCount = RxWarpMaxRegisters;
    Program->OutputName[RxWarp9LinkPosition] = D3D10_SB_NAME_POSITION;
    Program->PositionOutput = RxWarp9LinkPosition;

    /* The size in pixels, clamped, then half of it in clip units on each axis */
    if (ShaderSize)
        Build.Mov(RxWarp9Builder::Temp(0, 0x1), RxWarp9Builder::Replicate(RxWarp9Builder::VertexInput(0, RxWarp9LinkPointSize), 0));
    else
        Build.Mov(RxWarp9Builder::Temp(0, 0x1), RxWarp9Builder::Replicate(Point, 0));
    Build.Op2(D3D10_SB_OPCODE_MAX, RxWarp9Builder::Temp(0, 0x1), RxWarp9Builder::Replicate(RxWarp9Builder::Temp(0), 0),
              RxWarp9Builder::Replicate(Point, 1));
    Build.Op2(D3D10_SB_OPCODE_MIN, RxWarp9Builder::Temp(0, 0x1), RxWarp9Builder::Replicate(RxWarp9Builder::Temp(0), 0),
              RxWarp9Builder::Replicate(Point, 2));
    Build.Op2(D3D10_SB_OPCODE_MUL, RxWarp9Builder::Temp(0, 0x6), RxWarp9Builder::Replicate(RxWarp9Builder::Temp(0), 0),
              RxWarp9Builder::Swizzle(Viewport, 0, 2, 3, 0));
    Build.Op2(D3D10_SB_OPCODE_MUL, RxWarp9Builder::Temp(0, 0x6), RxWarp9Builder::Temp(0), RxWarp9Builder::Replicate(Center, 3));

    for (UINT Corner = 0; Corner < 4; Corner++)
    {
        for (UINT Register = 1; Register < RxWarpMaxRegisters; Register++)
            Build.Mov(RxWarp9Builder::Output(Register), RxWarp9Builder::VertexInput(0, Register));
        Build.Op3(D3D10_SB_OPCODE_MAD, RxWarp9Builder::Output(RxWarp9LinkPosition, 0x3), RxWarp9Builder::Swizzle(RxWarp9Builder::Temp(0), 1, 2, 1, 2),
                  RxWarp9Builder::Float(Corners[Corner][0], Corners[Corner][1], 0.0f, 0.0f), Center);
        Build.Mov(RxWarp9Builder::Output(RxWarp9LinkPosition, 0xC), Center);
        if (Sprite)
        {
            for (UINT Stage = 0; Stage < 16; Stage++)
            {
                Build.Mov(RxWarp9Builder::Output(RxWarp9LinkTexture + Stage),
                          RxWarp9Builder::Float(Corners[Corner][2], Corners[Corner][3], 0.0f, 1.0f));
            }
        }
        Build.Op0(D3D10_SB_OPCODE_EMIT);
    }
    Build.Op0(D3D10_SB_OPCODE_CUT);
    if (FAILED(Program->Decode(nullptr, 0, 0)))
    {
        delete Program;
        return nullptr;
    }
    return Program;
}
