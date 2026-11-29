/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature level 9 shaders: the shader model 2 program and the Aon9 chunk
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "gen.hpp"
#include "sm4code.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <d3d9types.h>

/* Shader model 2 register files as d3d9types.h numbers them */
#define HC_L9_TEMP 0
#define HC_L9_INPUT 1
#define HC_L9_CONST 2
#define HC_L9_TEXTURE 3
#define HC_L9_RASTOUT 4
#define HC_L9_TEXCRDOUT 6
#define HC_L9_COLOROUT 8
#define HC_L9_SAMPLER 10

/* Kinds of runtime generated constants in the chunk header */
#define HC_L9_RUNTIME_POSITION 0

#define HC_L9_FLOAT_ONE 0x3F800000u

/* A shader model 2 register reference */
struct HC_L9_REG
{
    UINT File = HC_L9_TEMP;
    UINT Index = 0;
    UCHAR Swizzle[4] = { 0, 1, 2, 3 };
    BOOL Negate = FALSE;
    BOOL Absolute = FALSE;
    /* Constants read at c[a0.x + Index] */
    BOOL Relative = FALSE;
};

/* An input or output declaration of shader models 2 and 3 */
struct HC_L9_DCL
{
    HC_L9_REG Reg;
    UINT Usage = 0;
    UINT UsageIndex = 0;
    UINT Mask = 0xF;
    /* vPos and vFace are declared without a usage */
    BOOL Misc = FALSE;
};

/* A uniform and the registers it got */
struct HC_L9_CONSTANT
{
    const HC_VARIABLE* Variable = nullptr;
    UINT Register = 0;
    UINT Count = 0;
    /* D3DXREGISTER_SET numbering: 0 bool, 1 int, 2 float, 3 sampler */
    UINT Set = 2;
    /* Sampler entries: the D3D_SVT sampler type */
    UINT SamplerType = 0;
    /* A texture and sampler object pair: Sampler+Texture, named for both */
    std::string Name;
};

/* A loop that runs a known number of times: a literal count or an integer uniform's register */
struct HC_L9_COUNTED
{
    UINT Count = 0;
    UINT Slot = HC_NONE;
    UINT Register = 0;
};

/* What a temp lane holds after a comparison was turned into arithmetic */
enum HC_L9_CONDITION
{
    /* Pixel shaders keep a difference that is true when >= 0, < 0, == 0 or != 0 */
    HcL9AtLeastZero,
    HcL9BelowZero,
    HcL9IsZero,
    HcL9NotZero,
    /* Vertex shaders keep 1.0 for true and 0.0 for false */
    HcL9OneOrZero,
};

class HcLegacyTranslator
{
public:
    HcLegacyTranslator(
        _In_ const HcProgram& Program,
        _In_ const HcIr& Ir,
        _In_ const HC_SHADER_CODE& Code,
        _In_ const HC_TARGET& Target,
        _In_ UINT RuntimeSlot,
        _Inout_ HcDiagnostics& Diag)
        : Program2(Program), Ir(Ir), Code(Code), Target(Target), RuntimeSlot(RuntimeSlot), Diag(Diag)
    {
        Native = Target.LegacyMajor != 0;
    }

    BOOL Run(_Out_ std::vector<BYTE>& Chunk);

private:
    BOOL Scan(VOID);
    VOID MapRegisters(VOID);
    BOOL MapNative(VOID);
    VOID MapUniforms(VOID);
    VOID ConstantTable(_In_ UINT Version, _Inout_ std::vector<UINT>& Tokens);
    VOID ComputeLiveness(VOID);
    BOOL Translate(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL Compare(_In_ const HC_SM4_INSTRUCTION& Inst, _In_ HC_L9_CONDITION Kind, _In_ BOOL Swap);
    BOOL Select(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL Sample(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL Flow(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL Logic(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL Truth(_In_ const HC_SM4_OPERAND& Operand, _In_ UINT Mask, _Out_ HC_L9_REG* Reg);
    BOOL Extra(_In_ const HC_SM4_INSTRUCTION& Inst);
    BOOL ReadsCondition(_In_ const HC_SM4_OPERAND& Operand);
    BOOL FlowTest(_In_ const HC_SM4_OPERAND& Operand, _In_ BOOL NonZero, _Out_ UINT* Comparison, _Out_writes_(2) HC_L9_REG* Sources);
    VOID EmitRaw(_In_ UINT Opcode, _In_reads_(Count) const HC_L9_REG* Sources, _In_ UINT Count);
    UINT Unit(_In_ UINT Texture, _In_ UINT Sampler);
    VOID MapSamplers(VOID);
    VOID FindCountedLoops(VOID);
    VOID FindBoolIfs(VOID);
    BOOL CheckSlots(VOID);
    BOOL Condition(_In_ const HC_SM4_OPERAND& Operand, _In_ UINT Mask, _Out_ HC_L9_CONDITION* Kind);
    BOOL Source(_In_ const HC_SM4_OPERAND& Operand, _In_ UINT Mask, _In_ BOOL Replicate, _Out_ HC_L9_REG* Reg);
    BOOL Dest(_In_ const HC_SM4_OPERAND& Operand, _Out_ HC_L9_REG* Reg, _Out_ UINT* Mask);
    UINT Literal(_In_reads_(4) const UINT* Bits, _In_ UINT Mask, _Out_writes_(4) UCHAR* Swizzle);
    HC_L9_REG Scalar(_In_ UINT Bits);
    UINT Scratch(VOID);
    VOID Emit(_In_ UINT Opcode, _In_ const HC_L9_REG& Dst, _In_ UINT Mask, _In_ BOOL Saturate,
              _In_reads_(Count) const HC_L9_REG* Sources, _In_ UINT Count);
    VOID EmitLegal(_In_ UINT Opcode, _In_ const HC_L9_REG& Dst, _In_ UINT Mask, _In_ BOOL Saturate,
                   _Inout_updates_(Count) HC_L9_REG* Sources, _In_reads_(Count) const UINT* ReadMasks, _In_ UINT Count);
    VOID EmitSaturated(_In_ UINT Opcode, _In_ const HC_L9_REG& Dst, _In_ UINT Mask, _In_ BOOL Saturate,
                       _Inout_updates_(Count) HC_L9_REG* Sources, _In_reads_(Count) const UINT* ReadMasks,
                       _In_ UINT Count);
    VOID LimitPorts(_Inout_updates_(Count) HC_L9_REG* Sources, _In_ UINT Count, _In_ UINT File, _In_ const HC_L9_REG& Dst,
                    _In_ UINT Mask, _In_reads_opt_(Count) const UINT* ReadMasks);
    VOID NoteWrite(_In_ const HC_SM4_OPERAND& Operand);
    BOOL ScalarOutput(_In_ const HC_L9_REG& Reg);
    BOOL Unsupported(_In_z_ PCSTR What);

    static UINT DestToken(_In_ const HC_L9_REG& Reg, _In_ UINT Mask, _In_ BOOL Saturate);
    static UINT SourceToken(_In_ const HC_L9_REG& Reg);

    const HcProgram& Program2;
    const HcIr& Ir;
    const HC_SHADER_CODE& Code;
    const HC_TARGET& Target;
    UINT RuntimeSlot;
    HcDiagnostics& Diag;
    BOOL Pixel = FALSE;
    /* Shader model 2 and 3 targets rather than feature level 9 */
    BOOL Native = FALSE;
    std::set<std::pair<UINT, UINT>> RegistersRead;
    /* Base registers of constant buffer reads with a computed index; their whole variable is mapped */
    std::set<std::pair<UINT, UINT>> RelativeReads;
    std::map<std::pair<UINT, UINT>, const HC_VARIABLE*> Owner;
    std::map<std::pair<UINT, UINT>, UINT> NativeConstant;
    std::vector<HC_L9_CONSTANT> Uniforms;
    std::map<UINT, HC_L9_DCL> NativeInputs;
    std::map<UINT, HC_L9_DCL> NativeOutputs;
    /* ps_2_x and vs_2_x read any swizzle; ps_2_0 only replicates or the identity */
    BOOL AnySwizzle = FALSE;

    std::vector<HC_SM4_INSTRUCTION> Program;
    /* Constant buffer slot to its first and last register read */
    std::map<UINT, std::pair<UINT, UINT>> Ranges;
    std::map<UINT, UINT> RangeTarget;
    UINT RuntimeTarget = HC_NONE;
    UINT DefBase = 0;
    std::vector<std::array<UINT, 4>> DefValues;
    /* Lanes of each def register some instruction reads */
    std::vector<UINT> DefReferenced;
    /* Texture and sampler pairs in order of first use */
    std::vector<std::pair<UINT, UINT>> Samplers;
    std::map<UINT, UINT> SamplerDimension;
    /* Shader model 2 and 3: sampler register of each shader model 4 sampler slot, and the kind of each register */
    std::map<UINT, UINT> SamplerUnits;
    std::map<UINT, UINT> UnitKinds;
    UINT SampleIndex = 0;
    /* Integer constants: register and value */
    std::vector<std::pair<UINT, std::array<UINT, 4>>> IntDefs;
    /* Shader models 1 and 2 without dynamic flow control */
    BOOL StaticFlow = FALSE;
    /* Loops that become rep with a fixed count, the instructions their count needed, and uniforms read as counts */
    std::map<UINT, HC_L9_COUNTED> Counted;
    std::set<UINT> Skipped;
    std::set<std::pair<UINT, UINT>> LoopCounts;
    std::map<std::pair<UINT, UINT>, UINT> IntegerRegister;
    UINT IntegerBase = 0;
    /* Open loops, TRUE for the ones that became a fixed rep */
    std::vector<BOOL> OpenLoops;
    /* ifs on a bool uniform, which test b# registers, and the uniforms they read */
    std::map<UINT, std::pair<UINT, UINT>> BoolIfs;
    std::set<std::pair<UINT, UINT>> BoolTests;
    std::map<std::pair<UINT, UINT>, UINT> BoolRegister;
    std::vector<BOOL> OpenIfs;
    /* Translate keeps the scratch temps an earlier rewrite of the same instruction took */
    BOOL KeepBusy = FALSE;
    /* Pixel shader inputs as texture coordinate registers, outputs kept in temps until the end */
    std::map<UINT, UINT> InputMap;
    std::map<UINT, UINT> InputMask;
    std::map<UINT, HC_L9_REG> OutputMap;
    std::map<UINT, UINT> OutputTemp;
    std::map<UINT, UINT> OutputMask;
    std::set<UINT> InputsRead;
    /* Live temp lanes before and after every instruction, four bits per temp */
    UINT TempLimit = 0;
    std::vector<std::vector<UCHAR>> LiveIn;
    std::vector<std::vector<UCHAR>> LiveOut;
    UINT Current = 0;
    std::set<UINT> Busy;
    std::map<std::pair<UINT, UINT>, HC_L9_CONDITION> Conditions;
    std::vector<UINT> Body;
};

BOOL
HcLegacyTranslator::Unsupported(
    _In_z_ PCSTR What)
{
    Diag.Error(nullptr, 4500, "%s is not supported by this compiler for feature level 9 targets yet", What);
    return FALSE;
}

UINT
HcLegacyTranslator::DestToken(
    _In_ const HC_L9_REG& Reg,
    _In_ UINT Mask,
    _In_ BOOL Saturate)
{
    return 0x80000000u | (Reg.Index & D3DSP_REGNUM_MASK) | ((Reg.File << D3DSP_REGTYPE_SHIFT) & D3DSP_REGTYPE_MASK) |
           ((Reg.File << D3DSP_REGTYPE_SHIFT2) & D3DSP_REGTYPE_MASK2) | (Mask << 16) | (Saturate ? D3DSPDM_SATURATE : 0);
}

UINT
HcLegacyTranslator::SourceToken(
    _In_ const HC_L9_REG& Reg)
{
    UINT Token = 0x80000000u | (Reg.Index & D3DSP_REGNUM_MASK) | ((Reg.File << D3DSP_REGTYPE_SHIFT) & D3DSP_REGTYPE_MASK) |
                 ((Reg.File << D3DSP_REGTYPE_SHIFT2) & D3DSP_REGTYPE_MASK2);

    for (UINT Lane = 0; Lane < 4; Lane++)
        Token |= (UINT)Reg.Swizzle[Lane] << (D3DSP_SWIZZLE_SHIFT + 2 * Lane);
    if (Reg.Absolute)
        Token |= Reg.Negate ? D3DSPSM_ABSNEG : D3DSPSM_ABS;
    else if (Reg.Negate)
        Token |= D3DSPSM_NEG;
    if (Reg.Relative)
        Token |= D3DSHADER_ADDRMODE_RELATIVE;
    return Token;
}

VOID
HcLegacyTranslator::Emit(
    _In_ UINT Opcode,
    _In_ const HC_L9_REG& Dst,
    _In_ UINT Mask,
    _In_ BOOL Saturate,
    _In_reads_(Count) const HC_L9_REG* Sources,
    _In_ UINT Count)
{
    UINT Extra = 0;

    /* Shader model 2 and later name the address register in a token after a relative source */
    for (UINT Index = 0; Index < Count; Index++)
    {
        if (Sources[Index].Relative && Target.LegacyMajor >= 2)
            Extra++;
    }
    Body.push_back(Opcode | ((Count + 1 + Extra) << D3DSI_INSTLENGTH_SHIFT));
    Body.push_back(DestToken(Dst, Mask, Saturate));
    for (UINT Index = 0; Index < Count; Index++)
    {
        Body.push_back(SourceToken(Sources[Index]));
        if (Sources[Index].Relative && Target.LegacyMajor >= 2)
        {
            HC_L9_REG Address;

            Address.File = D3DSPR_ADDR;
            for (UINT Lane = 0; Lane < 4; Lane++)
                Address.Swizzle[Lane] = 0;
            Body.push_back(SourceToken(Address));
        }
    }
}

/* Finds or adds a def register holding the literal lanes the mask reads */
UINT
HcLegacyTranslator::Literal(
    _In_reads_(4) const UINT* Bits,
    _In_ UINT Mask,
    _Out_writes_(4) UCHAR* Swizzle)
{
    for (UINT Lane = 0; Lane < 4; Lane++)
        Swizzle[Lane] = (UCHAR)Lane;

    /* An existing register that has the values, or room for the missing ones in lanes nobody reads */
    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        for (UINT Def = 0; Def < DefValues.size(); Def++)
        {
            std::array<UINT, 4> Values = DefValues[Def];
            UINT Referenced = DefReferenced[Def];
            UCHAR Found[4] = { 0, 1, 2, 3 };
            BOOL All = TRUE;

            for (UINT Lane = 0; Lane < 4 && All; Lane++)
            {
                BOOL Here = FALSE;

                if (!(Mask & (1u << Lane)))
                    continue;
                for (UINT Slot = 0; Slot < 4 && !Here; Slot++)
                {
                    if (Values[Slot] == Bits[Lane] && ((Referenced & (1u << Slot)) || Pass == 1))
                    {
                        Found[Lane] = (UCHAR)Slot;
                        Here = TRUE;
                    }
                }
                for (UINT Slot = 0; Slot < 4 && !Here && Pass == 1; Slot++)
                {
                    if (!(Referenced & (1u << Slot)))
                    {
                        Values[Slot] = Bits[Lane];
                        Found[Lane] = (UCHAR)Slot;
                        Here = TRUE;
                    }
                }
                if (Here)
                    Referenced |= 1u << Found[Lane];
                All = Here;
            }

            if (All)
            {
                DefValues[Def] = Values;
                DefReferenced[Def] = Referenced;
                memcpy(Swizzle, Found, sizeof(Found));
                return DefBase + Def;
            }
        }
    }

    /* New register: distinct values from x on, zero after them */
    std::array<UINT, 4> Values = { 0, 0, 0, 0 };
    UINT Used = 0;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        BOOL Seen = FALSE;

        if (!(Mask & (1u << Lane)))
            continue;
        for (UINT Slot = 0; Slot < Used; Slot++)
        {
            if (Values[Slot] == Bits[Lane])
            {
                Swizzle[Lane] = (UCHAR)Slot;
                Seen = TRUE;
            }
        }
        if (!Seen)
        {
            Values[Used] = Bits[Lane];
            Swizzle[Lane] = (UCHAR)Used;
            Used++;
        }
    }

    DefValues.push_back(Values);
    DefReferenced.push_back((1u << Used) - 1);
    return DefBase + (UINT)DefValues.size() - 1;
}

BOOL
HcLegacyTranslator::Source(
    _In_ const HC_SM4_OPERAND& Operand,
    _In_ UINT Mask,
    _In_ BOOL Replicate,
    _Out_ HC_L9_REG* Reg)
{
    UCHAR Swizzle[4] = { 0, 1, 2, 3 };
    UINT First = HC_NONE;
    BOOL Single;

    *Reg = HC_L9_REG();
    Reg->Negate = Operand.Modifier == D3D10_SB_OPERAND_MODIFIER_NEG || Operand.Modifier == D3D10_SB_OPERAND_MODIFIER_ABSNEG;
    Reg->Absolute = Operand.Modifier == D3D10_SB_OPERAND_MODIFIER_ABS || Operand.Modifier == D3D10_SB_OPERAND_MODIFIER_ABSNEG;

    switch (Operand.Type)
    {
        case D3D10_SB_OPERAND_TYPE_IMMEDIATE32:
        {
            UINT Bits[4];

            for (UINT Lane = 0; Lane < 4; Lane++)
                Bits[Lane] = Operand.Components == D3D10_SB_OPERAND_1_COMPONENT ? Operand.Immediate[0] : Operand.Immediate[Lane];
            Reg->File = HC_L9_CONST;
            Reg->Index = Literal(Bits, Mask, Swizzle);
            break;
        }
        case D3D10_SB_OPERAND_TYPE_TEMP:
            Reg->File = HC_L9_TEMP;
            Reg->Index = (UINT)Operand.Index[0].Value;
            memcpy(Swizzle, Operand.Swizzle, sizeof(Swizzle));
            break;
        case D3D10_SB_OPERAND_TYPE_INPUT:
            if (Native)
            {
                auto Found = NativeInputs.find((UINT)Operand.Index[0].Value);

                if (Found == NativeInputs.end())
                    return Unsupported("reading this input");
                Reg->File = Found->second.Reg.File;
                Reg->Index = Found->second.Reg.Index;

                /* vFace only feeds cmp and branches; its sign as 1 or -1 is what arithmetic reads */
                if (Reg->File == D3DSPR_MISCTYPE && Reg->Index == D3DSMO_FACE)
                {
                    HC_L9_REG Choice[3];
                    HC_L9_REG Into;
                    UINT Masks[3] = { 0x1, 0x1, 0x1 };

                    Choice[0] = *Reg;
                    Choice[0].Negate = FALSE;
                    Choice[0].Absolute = FALSE;
                    Choice[1] = Scalar(HC_L9_FLOAT_ONE);
                    Choice[2] = Scalar(0xBF800000u);
                    Into.Index = Scratch();
                    EmitLegal(D3DSIO_CMP, Into, 0x1, FALSE, Choice, Masks, 3);
                    Reg->File = HC_L9_TEMP;
                    Reg->Index = Into.Index;
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        Swizzle[Lane] = 0;
                    break;
                }
            }
            else if (Pixel)
            {
                auto Found = InputMap.find((UINT)Operand.Index[0].Value);

                if (Found == InputMap.end())
                    return Unsupported("reading this pixel shader input");
                Reg->File = HC_L9_TEXTURE;
                Reg->Index = Found->second;
            }
            else
            {
                Reg->File = HC_L9_INPUT;
                Reg->Index = (UINT)Operand.Index[0].Value;
            }
            memcpy(Swizzle, Operand.Swizzle, sizeof(Swizzle));
            break;
        case D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER:
        {
            UINT Slot = (UINT)Operand.Index[0].Value;
            UINT Register = (UINT)Operand.Index[1].Value;

            if (Operand.Index[1].Representation != D3D10_SB_OPERAND_INDEX_IMMEDIATE32)
            {
                HC_L9_REG Address;
                HC_L9_REG Index;
                const HC_SM4_INDEX& Relative = Operand.Index[1];
                auto Found = Owner.find(std::make_pair(Slot, Register));

                /* Vertex shaders index constants through a0: mova a0.x first */
                if (Pixel || !Native || Relative.RelativeType != D3D10_SB_OPERAND_TYPE_TEMP || Found == Owner.end())
                    return Unsupported("relative constant buffer addressing");
                Index.Index = Relative.RelativeIndex[0];
                for (UINT Lane = 0; Lane < 4; Lane++)
                    Index.Swizzle[Lane] = (UCHAR)Relative.RelativeComponent;
                Address.File = D3DSPR_ADDR;
                Emit(Target.LegacyMajor >= 2 ? D3DSIO_MOVA : D3DSIO_MOV, Address, 0x1, FALSE, &Index, 1);

                Reg->File = HC_L9_CONST;
                Reg->Relative = TRUE;
                Reg->Index = HC_NONE;
                for (const HC_L9_CONSTANT& Constant : Uniforms)
                {
                    if (Constant.Variable == Found->second && Constant.Set == 2)
                        Reg->Index = Constant.Register + Register - Found->second->Offset / 16;
                }
                if (Reg->Index == HC_NONE)
                    return Unsupported("relative constant buffer addressing");
                memcpy(Swizzle, Operand.Swizzle, sizeof(Swizzle));
                break;
            }
            Reg->File = HC_L9_CONST;
            if (Native)
                Reg->Index = NativeConstant[std::make_pair(Slot, Register)];
            else if (Slot == RuntimeSlot)
                Reg->Index = RuntimeTarget;
            else
                Reg->Index = RangeTarget[Slot] + Register - Ranges[Slot].first;
            memcpy(Swizzle, Operand.Swizzle, sizeof(Swizzle));
            break;
        }
        default:
            return Unsupported("this operand");
    }

    /* Read lanes that all take one component replicate it, otherwise unread lanes keep their own position */
    Single = TRUE;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (!(Mask & (1u << Lane)))
            continue;
        if (First == HC_NONE)
            First = Swizzle[Lane];
        else if (Swizzle[Lane] != First)
            Single = Replicate;
    }
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Single && First != HC_NONE)
            Reg->Swizzle[Lane] = (UCHAR)First;
        else
            Reg->Swizzle[Lane] = (Mask & (1u << Lane)) ? Swizzle[Lane] : (UCHAR)Lane;
    }

    return TRUE;
}

BOOL
HcLegacyTranslator::Dest(
    _In_ const HC_SM4_OPERAND& Operand,
    _Out_ HC_L9_REG* Reg,
    _Out_ UINT* Mask)
{
    *Reg = HC_L9_REG();
    *Mask = Operand.Mask;

    switch (Operand.Type)
    {
        case D3D10_SB_OPERAND_TYPE_TEMP:
            Reg->Index = (UINT)Operand.Index[0].Value;
            return TRUE;
        case D3D10_SB_OPERAND_TYPE_OUTPUT:
        {
            UINT Register = (UINT)Operand.Index[0].Value;

            if (Pixel && OutputTemp.count(Register))
            {
                Reg->Index = OutputTemp[Register];
                return TRUE;
            }

            auto Found = OutputMap.find(Register);
            if (Found == OutputMap.end())
                return Unsupported("writing this output");
            *Reg = Found->second;
            return TRUE;
        }
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
            if (!Native || !Pixel)
                return Unsupported("this destination");
            Reg->File = D3DSPR_DEPTHOUT;
            return TRUE;
        default:
            return Unsupported("this destination");
    }
}

/* A literal read with every lane replicated */
HC_L9_REG
HcLegacyTranslator::Scalar(
    _In_ UINT Bits)
{
    HC_L9_REG Reg;
    UINT Lanes[4] = { Bits, Bits, Bits, Bits };
    UCHAR Swizzle[4];

    Reg.File = HC_L9_CONST;
    Reg.Index = Literal(Lanes, 0x1, Swizzle);
    for (UINT Lane = 0; Lane < 4; Lane++)
        Reg.Swizzle[Lane] = Swizzle[0];
    return Reg;
}

/* The lowest temp that holds nothing live around the current instruction */
UINT
HcLegacyTranslator::Scratch(VOID)
{
    for (UINT Temp = 0;; Temp++)
    {
        BOOL Live = Temp < TempLimit && (LiveIn[Current][Temp] != 0 || LiveOut[Current][Temp] != 0);

        if (!Live && !Busy.count(Temp))
        {
            Busy.insert(Temp);
            return Temp;
        }
    }
}

/* Moves all but the last source of one register file into temps; both models read one c# and ps one t# */
VOID
HcLegacyTranslator::LimitPorts(
    _Inout_updates_(Count) HC_L9_REG* Sources,
    _In_ UINT Count,
    _In_ UINT File,
    _In_ const HC_L9_REG& Dst,
    _In_ UINT Mask,
    _In_reads_opt_(Count) const UINT* ReadMasks)
{
    UINT Keep = HC_NONE;

    for (UINT Index = Count; Index-- > 0;)
    {
        HC_L9_REG Moved;
        HC_L9_REG Into;
        /* The destination works as scratch when the instruction reads no lane of the source it does not write */
        BOOL DestFree = Dst.File == HC_L9_TEMP && !Busy.count(Dst.Index) &&
                        (ReadMasks == nullptr || (ReadMasks[Index] & ~Mask) == 0);

        if (Sources[Index].File != File)
            continue;
        if (Keep == HC_NONE || Keep == Sources[Index].Index)
        {
            Keep = Sources[Index].Index;
            continue;
        }

        /* The destination works as scratch when no other source reads it */
        for (UINT Other = 0; Other < Count; Other++)
        {
            if (Sources[Other].File == HC_L9_TEMP && Sources[Other].Index == Dst.Index)
                DestFree = FALSE;
        }

        Moved = Sources[Index];
        Moved.Negate = FALSE;
        Moved.Absolute = FALSE;
        if (DestFree)
        {
            Into.Index = Dst.Index;
            Busy.insert(Dst.Index);
            Emit(D3DSIO_MOV, Into, Mask, FALSE, &Moved, 1);
            for (UINT Lane = 0; Lane < 4; Lane++)
                Sources[Index].Swizzle[Lane] = (UCHAR)Lane;
        }
        else
        {
            UINT Lanes = 0xF;

            /* Only the components the instruction reads; the rest may not be declared */
            if (ReadMasks != nullptr)
            {
                Lanes = 0;
                for (UINT Lane = 0; Lane < 4; Lane++)
                {
                    if (ReadMasks[Index] & (1u << Lane))
                        Lanes |= 1u << Sources[Index].Swizzle[Lane];
                }
            }
            Into.Index = Scratch();
            for (UINT Lane = 0; Lane < 4; Lane++)
                Moved.Swizzle[Lane] = (UCHAR)Lane;
            Emit(D3DSIO_MOV, Into, Lanes != 0 ? Lanes : 0xF, FALSE, &Moved, 1);
        }
        Sources[Index].File = HC_L9_TEMP;
        Sources[Index].Index = Into.Index;
    }
}

VOID
HcLegacyTranslator::EmitLegal(
    _In_ UINT Opcode,
    _In_ const HC_L9_REG& Dst,
    _In_ UINT Mask,
    _In_ BOOL Saturate,
    _Inout_updates_(Count) HC_L9_REG* Sources,
    _In_reads_(Count) const UINT* ReadMasks,
    _In_ UINT Count)
{
    for (UINT Index = 0; Index < Count; Index++)
    {
        HC_L9_REG& Reg = Sources[Index];
        BOOL Identity = TRUE;
        BOOL Same = TRUE;
        UINT First = HC_NONE;

        /* Only the lanes the instruction reads matter */
        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (!(ReadMasks[Index] & (1u << Lane)))
                continue;
            if (Reg.Swizzle[Lane] != Lane)
                Identity = FALSE;
            if (First == HC_NONE)
                First = Reg.Swizzle[Lane];
            else if (Reg.Swizzle[Lane] != First)
                Same = FALSE;
        }
        if (!AnySwizzle && Same && First != HC_NONE)
        {
            for (UINT Lane = 0; Lane < 4; Lane++)
                Reg.Swizzle[Lane] = (UCHAR)First;
        }
        else if (!AnySwizzle && Identity)
        {
            for (UINT Lane = 0; Lane < 4; Lane++)
                Reg.Swizzle[Lane] = (UCHAR)Lane;
        }

        /* ps_2_0 gathers other swizzles lane by lane with replicating moves */
        if (!AnySwizzle && !Identity && !Same && Reg.File != HC_L9_SAMPLER)
        {
            HC_L9_REG Into;
            HC_L9_REG Lane1 = Reg;

            Into.Index = Scratch();
            Lane1.Negate = FALSE;
            Lane1.Absolute = FALSE;
            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                if (!(ReadMasks[Index] & (1u << Lane)))
                    continue;
                for (UINT Copy = 0; Copy < 4; Copy++)
                    Lane1.Swizzle[Copy] = Reg.Swizzle[Lane];
                Emit(D3DSIO_MOV, Into, 1u << Lane, FALSE, &Lane1, 1);
            }
            Reg.File = HC_L9_TEMP;
            Reg.Index = Into.Index;
            for (UINT Lane = 0; Lane < 4; Lane++)
                Reg.Swizzle[Lane] = (UCHAR)Lane;
        }

        /* Absolute values come from the abs instruction, max(x, -x) on vs_1_1, for the components read */
        if (Reg.Absolute)
        {
            HC_L9_REG Into;
            HC_L9_REG Plain[2] = { Reg, Reg };
            UINT Lanes = 0;

            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                if (ReadMasks[Index] & (1u << Lane))
                    Lanes |= 1u << Reg.Swizzle[Lane];
                Plain[0].Swizzle[Lane] = (UCHAR)Lane;
            }
            Into.Index = Scratch();
            Plain[0].Negate = FALSE;
            Plain[0].Absolute = FALSE;
            Plain[1] = Plain[0];
            Plain[1].Negate = TRUE;
            if (Native && Target.LegacyMajor == 1)
                Emit(D3DSIO_MAX, Into, Lanes != 0 ? Lanes : 0xF, FALSE, Plain, 2);
            else
                Emit(D3DSIO_ABS, Into, Lanes != 0 ? Lanes : 0xF, FALSE, Plain, 1);
            Reg.File = HC_L9_TEMP;
            Reg.Index = Into.Index;
            Reg.Absolute = FALSE;
            Reg.Relative = FALSE;
        }
    }

    /* vs_1_1 frc writes .y or .xy only: two lanes at a time through a temp */
    if (Native && Target.LegacyMajor == 1 && Opcode == D3DSIO_FRC && Mask != 0x2 && Mask != 0x3)
    {
        HC_L9_REG Into;
        UINT Lanes[4];
        UINT Total = 0;

        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (Mask & (1u << Lane))
                Lanes[Total++] = Lane;
        }
        Into.Index = Scratch();
        for (UINT Pair = 0; Pair < Total; Pair += 2)
        {
            HC_L9_REG Source = Sources[0];
            HC_L9_REG Value = Into;
            UINT Two = 0x3;

            Source.Swizzle[0] = Sources[0].Swizzle[Lanes[Pair]];
            Source.Swizzle[1] = Sources[0].Swizzle[Lanes[Pair + 1 < Total ? Pair + 1 : Pair]];
            Emit(D3DSIO_FRC, Into, Two, FALSE, &Source, 1);
            for (UINT Half = 0; Half < 2 && Pair + Half < Total; Half++)
            {
                UINT Write = 1u << Lanes[Pair + Half];

                for (UINT Copy = 0; Copy < 4; Copy++)
                    Value.Swizzle[Copy] = (UCHAR)Half;
                Emit(D3DSIO_MOV, Dst, Write, FALSE, &Value, 1);
            }
        }
        return;
    }

    if (Pixel)
        LimitPorts(Sources, Count, HC_L9_TEXTURE, Dst, Mask, ReadMasks);
    if (Native)
        LimitPorts(Sources, Count, HC_L9_INPUT, Dst, Mask, ReadMasks);
    LimitPorts(Sources, Count, HC_L9_CONST, Dst, Mask, ReadMasks);

    /* Fog and point size are scalars written whole */
    if (Native && Mask != 0xF && ScalarOutput(Dst))
    {
        UINT Lane = 0;

        while (Lane < 4 && !(Mask & (1u << Lane)))
            Lane++;
        for (UINT Index = 0; Index < Count; Index++)
        {
            for (UINT Copy = 0; Copy < 4; Copy++)
                Sources[Index].Swizzle[Copy] = Sources[Index].Swizzle[Lane];
        }
        Mask = 0xF;
    }
    Emit(Opcode, Dst, Mask, Saturate, Sources, Count);
}

/* Vertex shaders have no saturate modifier and clamp with max and min instead */
VOID
HcLegacyTranslator::EmitSaturated(
    _In_ UINT Opcode,
    _In_ const HC_L9_REG& Dst,
    _In_ UINT Mask,
    _In_ BOOL Saturate,
    _Inout_updates_(Count) HC_L9_REG* Sources,
    _In_reads_(Count) const UINT* ReadMasks,
    _In_ UINT Count)
{
    HC_L9_REG Into;
    HC_L9_REG Clamp[2];
    UINT Masks[2] = { Mask, Mask };

    if (Pixel || !Saturate)
    {
        EmitLegal(Opcode, Dst, Mask, Saturate, Sources, ReadMasks, Count);
        return;
    }

    Into.Index = Dst.File == HC_L9_TEMP ? Dst.Index : Scratch();
    EmitLegal(Opcode, Into, Mask, FALSE, Sources, ReadMasks, Count);
    Clamp[0] = Into;
    Clamp[1] = Scalar(0);
    EmitLegal(D3DSIO_MAX, Into, Mask, FALSE, Clamp, Masks, 2);
    Clamp[0] = Into;
    Clamp[1] = Scalar(HC_L9_FLOAT_ONE);
    EmitLegal(D3DSIO_MIN, Dst, Mask, FALSE, Clamp, Masks, 2);
}

/* oFog, oPts and vs_3_0 outputs declared as fog or point size */
BOOL
HcLegacyTranslator::ScalarOutput(
    _In_ const HC_L9_REG& Reg)
{
    if (Pixel)
        return Reg.File == D3DSPR_DEPTHOUT;
    if (Reg.File == HC_L9_RASTOUT)
        return Reg.Index != 0;
    if (Reg.File == HC_L9_TEXCRDOUT && Target.LegacyMajor >= 3)
    {
        for (const auto& Entry : NativeOutputs)
        {
            if (Entry.second.Reg.Index == Reg.Index &&
                (Entry.second.Usage == D3DDECLUSAGE_PSIZE || Entry.second.Usage == D3DDECLUSAGE_FOG))
            {
                return TRUE;
            }
        }
    }
    return FALSE;
}

/* Lanes a non comparison writes stop holding a comparison */
VOID
HcLegacyTranslator::NoteWrite(
    _In_ const HC_SM4_OPERAND& Operand)
{
    if (Operand.Type != D3D10_SB_OPERAND_TYPE_TEMP)
        return;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Operand.Mask & (1u << Lane))
            Conditions.erase(std::make_pair((UINT)Operand.Index[0].Value, Lane));
    }
}

/* The comparison every read lane of a condition operand holds, when they all hold the same kind */
BOOL
HcLegacyTranslator::Condition(
    _In_ const HC_SM4_OPERAND& Operand,
    _In_ UINT Mask,
    _Out_ HC_L9_CONDITION* Kind)
{
    BOOL First = TRUE;

    *Kind = HcL9AtLeastZero;
    if (Operand.Type != D3D10_SB_OPERAND_TYPE_TEMP || Operand.Modifier != D3D10_SB_OPERAND_MODIFIER_NONE)
        return FALSE;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (!(Mask & (1u << Lane)))
            continue;

        auto Found = Conditions.find(std::make_pair((UINT)Operand.Index[0].Value, (UINT)Operand.Swizzle[Lane]));
        if (Found == Conditions.end() || (!First && Found->second != *Kind))
            return FALSE;
        *Kind = Found->second;
        First = FALSE;
    }

    return !First;
}

/* a < b and the other comparisons keep a - b, or 1.0 and 0.0 in vertex shaders */
BOOL
HcLegacyTranslator::Compare(
    _In_ const HC_SM4_INSTRUCTION& Inst,
    _In_ HC_L9_CONDITION Kind,
    _In_ BOOL Swap)
{
    HC_SM4_OPERAND Left = Inst.Operand[Swap ? 2 : 1];
    HC_SM4_OPERAND Right = Inst.Operand[Swap ? 1 : 2];
    HC_L9_REG Dst;
    HC_L9_REG Sources[2];
    UINT Mask;
    UINT Masks[2];

    if (!Dest(Inst.Operand[0], &Dst, &Mask) || Inst.Operand[0].Type != D3D10_SB_OPERAND_TYPE_TEMP)
        return Unsupported("this comparison");
    Masks[0] = Masks[1] = Mask;

    if (Pixel)
    {
        /* A literal on the right is negated where it is defined */
        if (Right.Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
        {
            for (UINT Lane = 0; Lane < 4; Lane++)
                Right.Immediate[Lane] ^= 0x80000000u;
        }
        else if (Right.Modifier == D3D10_SB_OPERAND_MODIFIER_NEG)
            Right.Modifier = D3D10_SB_OPERAND_MODIFIER_NONE;
        else if (Right.Modifier == D3D10_SB_OPERAND_MODIFIER_NONE)
            Right.Modifier = D3D10_SB_OPERAND_MODIFIER_NEG;
        else if (Right.Modifier == D3D10_SB_OPERAND_MODIFIER_ABS)
            Right.Modifier = D3D10_SB_OPERAND_MODIFIER_ABSNEG;
        else
            Right.Modifier = D3D10_SB_OPERAND_MODIFIER_ABS;

        if (!Source(Right, Mask, FALSE, &Sources[0]) || !Source(Left, Mask, FALSE, &Sources[1]))
            return FALSE;
        if (Right.Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            std::swap(Sources[0], Sources[1]);
        EmitLegal(D3DSIO_ADD, Dst, Mask, FALSE, Sources, Masks, 2);
    }
    else
    {
        if (!Source(Left, Mask, FALSE, &Sources[0]) || !Source(Right, Mask, FALSE, &Sources[1]))
            return FALSE;
        if (Kind == HcL9IsZero || Kind == HcL9NotZero)
        {
            HC_L9_REG Into;
            HC_L9_REG Both[2];
            HC_L9_REG Swapped[2] = { Sources[1], Sources[0] };

            /* a == b is (a >= b) * (b >= a); a != b is (a < b) + (b < a) */
            Into.Index = Scratch();
            EmitLegal(Kind == HcL9IsZero ? D3DSIO_SGE : D3DSIO_SLT, Into, Mask, FALSE, Sources, Masks, 2);
            EmitLegal(Kind == HcL9IsZero ? D3DSIO_SGE : D3DSIO_SLT, Dst, Mask, FALSE, Swapped, Masks, 2);
            Both[0] = Into;
            Both[1] = Dst;
            EmitLegal(Kind == HcL9IsZero ? D3DSIO_MUL : D3DSIO_ADD, Dst, Mask, FALSE, Both, Masks, 2);
        }
        else
        {
            EmitLegal(Kind == HcL9BelowZero ? D3DSIO_SLT : D3DSIO_SGE, Dst, Mask, FALSE, Sources, Masks, 2);
        }
        Kind = HcL9OneOrZero;
    }

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Mask & (1u << Lane))
            Conditions[std::make_pair((UINT)Inst.Operand[0].Index[0].Value, Lane)] = Kind;
    }
    return TRUE;
}

/* movc and the and that turns a comparison into a float become cmp, or a blend in vertex shaders */
BOOL
HcLegacyTranslator::Select(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    HC_L9_CONDITION Kind;
    HC_L9_REG Dst;
    HC_L9_REG Test;
    HC_L9_REG Choice[2];
    HC_L9_REG Sources[3];
    UINT Masks[3];
    UINT Mask;

    if (!Dest(Inst.Operand[0], &Dst, &Mask))
        return FALSE;
    Masks[0] = Masks[1] = Masks[2] = Mask;

    /* Anything else tests nonzero; vertex shaders only see such values as bools of 0 and 1 */
    if (!Condition(Inst.Operand[1], Mask, &Kind))
        Kind = Pixel ? HcL9NotZero : HcL9OneOrZero;

    {
        HC_SM4_OPERAND Plain = Inst.Operand[1];

        if (!Source(Plain, Mask, FALSE, &Test))
            return FALSE;
    }

    if (Inst.Opcode == D3D10_SB_OPCODE_AND)
    {
        const HC_SM4_OPERAND& Value = Inst.Operand[2];

        if (Value.Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            return Unsupported("this and");
        if (!Source(Value, Mask, FALSE, &Choice[0]))
            return FALSE;
        Choice[1] = Scalar(0);
    }
    else if (!Source(Inst.Operand[2], Mask, FALSE, &Choice[0]) || !Source(Inst.Operand[3], Mask, FALSE, &Choice[1]))
    {
        return FALSE;
    }

    if (Kind == HcL9OneOrZero)
    {
        HC_L9_REG Delta;
        HC_L9_REG Into;

        /* b + c * (a - b) */
        Into.Index = Scratch();
        Sources[0] = Choice[0];
        Sources[1] = Choice[1];
        Sources[1].Negate = !Sources[1].Negate;
        EmitLegal(D3DSIO_ADD, Into, Mask, FALSE, Sources, Masks, 2);
        Delta = Into;
        Sources[0] = Test;
        Sources[1] = Delta;
        Sources[2] = Choice[1];
        EmitSaturated(D3DSIO_MAD, Dst, Mask, Inst.Saturate, Sources, Masks, 3);
        return TRUE;
    }

    if (Kind == HcL9IsZero || Kind == HcL9NotZero)
    {
        HC_L9_REG Into;
        HC_L9_REG Plain = Test;
        UINT Full = 0xF;

        Into.Index = Scratch();
        EmitLegal(D3DSIO_ABS, Into, Mask, FALSE, &Plain, &Full, 1);
        Test = Into;
        Test.Negate = TRUE;
    }

    Sources[0] = Test;
    if (Kind == HcL9AtLeastZero || Kind == HcL9IsZero)
    {
        Sources[1] = Choice[0];
        Sources[2] = Choice[1];
    }
    else
    {
        Sources[1] = Choice[1];
        Sources[2] = Choice[0];
    }
    EmitLegal(D3DSIO_CMP, Dst, Mask, Inst.Saturate, Sources, Masks, 3);
    return TRUE;
}

/* Does a source operand read a lane that holds a comparison */
BOOL
HcLegacyTranslator::ReadsCondition(
    _In_ const HC_SM4_OPERAND& Operand)
{
    if (Operand.Type != D3D10_SB_OPERAND_TYPE_TEMP)
        return FALSE;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Conditions.count(std::make_pair((UINT)Operand.Index[0].Value, (UINT)Operand.Swizzle[Lane])))
            return TRUE;
    }
    return FALSE;
}

/* A register holding 1 where the operand's condition holds and 0 elsewhere */
BOOL
HcLegacyTranslator::Truth(
    _In_ const HC_SM4_OPERAND& Operand,
    _In_ UINT Mask,
    _Out_ HC_L9_REG* Reg)
{
    HC_L9_CONDITION Kind;
    HC_L9_REG Choice[3];
    HC_L9_REG Into;
    UINT Masks[3] = { Mask, Mask, Mask };
    BOOL High;

    if (!Source(Operand, Mask, FALSE, Reg))
        return FALSE;
    if (!Condition(Operand, Mask, &Kind))
        Kind = Pixel ? HcL9NotZero : HcL9OneOrZero;
    if (Kind == HcL9OneOrZero)
        return TRUE;

    Choice[0] = *Reg;
    if (Kind == HcL9IsZero || Kind == HcL9NotZero)
    {
        Choice[0].Absolute = TRUE;
        Choice[0].Negate = !Choice[0].Negate;
    }
    High = Kind == HcL9AtLeastZero || Kind == HcL9IsZero;
    Choice[1] = Scalar(High ? HC_L9_FLOAT_ONE : 0);
    Choice[2] = Scalar(High ? 0 : HC_L9_FLOAT_ONE);
    Into.Index = Scratch();
    EmitLegal(D3DSIO_CMP, Into, Mask, FALSE, Choice, Masks, 3);
    *Reg = Into;
    return TRUE;
}

/* and, or and not of comparisons, and copies of them */
BOOL
HcLegacyTranslator::Logic(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    HC_L9_REG Dst;
    HC_L9_REG Sources[2];
    UINT Masks[2];
    UINT Mask;
    UINT Temp = (UINT)Inst.Operand[0].Index[0].Value;

    if (!Dest(Inst.Operand[0], &Dst, &Mask))
        return FALSE;
    Masks[0] = Masks[1] = Mask;

    if (Inst.Opcode == D3D10_SB_OPCODE_MOV)
    {
        std::map<UINT, HC_L9_CONDITION> Kinds;

        if (!Source(Inst.Operand[1], Mask, FALSE, &Sources[0]))
            return FALSE;
        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            auto Found = Conditions.find(std::make_pair((UINT)Inst.Operand[1].Index[0].Value, (UINT)Inst.Operand[1].Swizzle[Lane]));

            if ((Mask & (1u << Lane)) && Found != Conditions.end())
                Kinds[Lane] = Found->second;
        }
        EmitSaturated(D3DSIO_MOV, Dst, Mask, Inst.Saturate, Sources, Masks, 1);
        NoteWrite(Inst.Operand[0]);
        for (const auto& Entry : Kinds)
        {
            if (Inst.Operand[0].Type == D3D10_SB_OPERAND_TYPE_TEMP && Inst.Operand[1].Modifier == D3D10_SB_OPERAND_MODIFIER_NONE)
                Conditions[std::make_pair(Temp, Entry.first)] = Entry.second;
        }
        return TRUE;
    }

    if (!Truth(Inst.Operand[1], Mask, &Sources[0]))
        return FALSE;
    if (Inst.Opcode == D3D10_SB_OPCODE_NOT)
    {
        /* not a = 1 - a */
        Sources[0].Negate = !Sources[0].Negate;
        Sources[1] = Scalar(HC_L9_FLOAT_ONE);
        EmitLegal(D3DSIO_ADD, Dst, Mask, FALSE, Sources, Masks, 2);
    }
    else
    {
        if (!Truth(Inst.Operand[2], Mask, &Sources[1]))
            return FALSE;
        EmitLegal(Inst.Opcode == D3D10_SB_OPCODE_AND ? D3DSIO_MUL : D3DSIO_MAX, Dst, Mask, FALSE, Sources, Masks, 2);
    }

    NoteWrite(Inst.Operand[0]);
    for (UINT Lane = 0; Lane < 4 && Inst.Operand[0].Type == D3D10_SB_OPERAND_TYPE_TEMP; Lane++)
    {
        if (Mask & (1u << Lane))
            Conditions[std::make_pair(Temp, Lane)] = HcL9OneOrZero;
    }
    return TRUE;
}

/* sincos with its range reduction, ceil, trunc, round and the derivatives */
BOOL
HcLegacyTranslator::Extra(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    HC_L9_REG Dst;
    HC_L9_REG Value;
    HC_L9_REG Parts[3];
    UINT Mask;
    UINT Masks[3];

    if (Inst.Opcode == D3D10_SB_OPCODE_SINCOS)
    {
        HC_L9_REG Sin;
        HC_L9_REG Cos;
        UINT SinMask = 0;
        UINT CosMask = 0;
        HC_L9_REG Work;
        HC_L9_REG Pair;
        UINT One = 0x1;
        UINT Two = 0x3;

        NoteWrite(Inst.Operand[0]);
        NoteWrite(Inst.Operand[1]);
        if (Inst.Operand[0].Type != D3D10_SB_OPERAND_TYPE_NULL && !Dest(Inst.Operand[0], &Sin, &SinMask))
            return FALSE;
        if (Inst.Operand[1].Type != D3D10_SB_OPERAND_TYPE_NULL && !Dest(Inst.Operand[1], &Cos, &CosMask))
            return FALSE;
        Work.Index = Scratch();
        Pair.Index = Scratch();

        /* Several lanes at once, and vs_1_1 without sincos, take the cosine series on x reduced to [-pi, pi];
           sin(x) is cos(x - pi / 2) */
        if ((SinMask & (SinMask - 1)) != 0 || (CosMask & (CosMask - 1)) != 0 || (Native && Target.LegacyMajor == 1))
        {
            static const UINT Series[4] = { 0xB4878163u, 0x37CFB5A1u, 0xBAB609BAu, 0x3D2AAAA4u };

            for (UINT Which = 0; Which < 2; Which++)
            {
                UINT Lanes = Which == 0 ? SinMask : CosMask;
                HC_L9_REG Into = Which == 0 ? Sin : Cos;
                HC_L9_REG Square = Pair;

                if (Lanes == 0)
                    continue;
                if (!Source(Inst.Operand[2], Lanes, FALSE, &Value))
                    return FALSE;
                Masks[0] = Masks[1] = Masks[2] = Lanes;
                Parts[0] = Value;
                Parts[1] = Scalar(0x3E22F983u);
                Parts[2] = Scalar(Which == 0 ? 0x3E800000u : 0x3F000000u);
                EmitLegal(D3DSIO_MAD, Work, Lanes, FALSE, Parts, Masks, 3);
                EmitLegal(D3DSIO_FRC, Work, Lanes, FALSE, &Work, Masks, 1);
                Parts[0] = Work;
                Parts[1] = Scalar(0x40C90FDBu);
                Parts[2] = Scalar(0xC0490FDBu);
                EmitLegal(D3DSIO_MAD, Work, Lanes, FALSE, Parts, Masks, 3);
                Parts[0] = Work;
                Parts[1] = Work;
                EmitLegal(D3DSIO_MUL, Square, Lanes, FALSE, Parts, Masks, 2);
                Parts[0] = Square;
                Parts[1] = Scalar(Series[0]);
                Parts[2] = Scalar(Series[1]);
                EmitLegal(D3DSIO_MAD, Work, Lanes, FALSE, Parts, Masks, 3);
                for (UINT Term = 2; Term < 5; Term++)
                {
                    Parts[0] = Square;
                    Parts[1] = Work;
                    Parts[2] = Scalar(Term < 4 ? Series[Term] : 0xBF000000u);
                    EmitLegal(D3DSIO_MAD, Work, Lanes, FALSE, Parts, Masks, 3);
                }
                Parts[0] = Square;
                Parts[1] = Work;
                Parts[2] = Scalar(HC_L9_FLOAT_ONE);
                EmitSaturated(D3DSIO_MAD, Into, Lanes, Inst.Saturate, Parts, Masks, 3);
            }
            return TRUE;
        }

        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            if (!((SinMask | CosMask) & (1u << Lane)))
                continue;
            if (!Source(Inst.Operand[2], 1u << Lane, FALSE, &Value))
                return FALSE;
            for (UINT Copy = 0; Copy < 4; Copy++)
                Value.Swizzle[Copy] = Value.Swizzle[Lane];

            /* The angle is brought into [-pi, pi] first: frc(x / 2pi + 0.5) * 2pi - pi */
            Parts[0] = Value;
            Parts[1] = Scalar(0x3E22F983u);
            Parts[2] = Scalar(0x3F000000u);
            Masks[0] = Masks[1] = Masks[2] = One;
            EmitLegal(D3DSIO_MAD, Work, One, FALSE, Parts, Masks, 3);
            Parts[0] = Work;
            for (UINT Copy = 0; Copy < 4; Copy++)
                Parts[0].Swizzle[Copy] = 0;
            EmitLegal(D3DSIO_FRC, Work, One, FALSE, Parts, Masks, 1);
            Parts[1] = Scalar(0x40C90FDBu);
            Parts[2] = Scalar(0xC0490FDBu);
            EmitLegal(D3DSIO_MAD, Work, One, FALSE, Parts, Masks, 3);

            /* Models before 3_0 take the series constants as two more sources */
            if (Native && Target.LegacyMajor >= 3)
            {
                Emit(D3DSIO_SINCOS, Pair, Two, FALSE, Parts, 1);
            }
            else
            {
                static const UINT Series[2][4] = { { 0xB5D00D01u, 0xB7B60B61u, 0x3B2AAAABu, 0x39888889u },
                                                   { 0xBCAAAAABu, 0xBE000000u, 0x3F800000u, 0x3F000000u } };
                HC_L9_REG Sources[3] = { Parts[0] };

                for (UINT Index = 0; Index < 2; Index++)
                {
                    UCHAR Swizzle[4];

                    Sources[1 + Index].File = HC_L9_CONST;
                    Sources[1 + Index].Index = Literal(Series[Index], 0xF, Swizzle);
                    memcpy(Sources[1 + Index].Swizzle, Swizzle, sizeof(Swizzle));
                }
                Emit(D3DSIO_SINCOS, Pair, Two, FALSE, Sources, 3);
            }
            for (UINT Copy = 0; Copy < 4; Copy++)
                Value.Swizzle[Copy] = 1;
            Value.File = HC_L9_TEMP;
            Value.Index = Pair.Index;
            Value.Negate = FALSE;
            Value.Absolute = FALSE;
            if (SinMask & (1u << Lane))
            {
                UINT Write = 1u << Lane;

                EmitSaturated(D3DSIO_MOV, Sin, Write, Inst.Saturate, &Value, &Write, 1);
            }
            if (CosMask & (1u << Lane))
            {
                UINT Write = 1u << Lane;

                for (UINT Copy = 0; Copy < 4; Copy++)
                    Value.Swizzle[Copy] = 0;
                EmitSaturated(D3DSIO_MOV, Cos, Write, Inst.Saturate, &Value, &Write, 1);
            }
        }
        return TRUE;
    }

    NoteWrite(Inst.Operand[0]);
    if (!Dest(Inst.Operand[0], &Dst, &Mask) || !Source(Inst.Operand[1], Mask, FALSE, &Value))
        return FALSE;
    Masks[0] = Masks[1] = Masks[2] = Mask;

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_DERIV_RTX:
        case D3D10_SB_OPCODE_DERIV_RTY:
            if (!Pixel)
                return Unsupported("derivatives in a vertex shader");
            EmitSaturated(Inst.Opcode == D3D10_SB_OPCODE_DERIV_RTX ? D3DSIO_DSX : D3DSIO_DSY, Dst, Mask, Inst.Saturate, &Value,
                          Masks, 1);
            return TRUE;
        case D3D10_SB_OPCODE_ROUND_PI:
        {
            HC_L9_REG Work;

            /* ceil(x) = x + frac(-x) */
            Work.Index = Scratch();
            Parts[0] = Value;
            Parts[0].Negate = !Parts[0].Negate;
            EmitLegal(D3DSIO_FRC, Work, Mask, FALSE, Parts, Masks, 1);
            Parts[0] = Value;
            Parts[1] = Work;
            EmitSaturated(D3DSIO_ADD, Dst, Mask, Inst.Saturate, Parts, Masks, 2);
            return TRUE;
        }
        case D3D10_SB_OPCODE_ROUND_NE:
        {
            HC_L9_REG Work;
            HC_L9_REG Frac;

            /* floor(x + 0.5) */
            Work.Index = Scratch();
            Frac.Index = Scratch();
            Parts[0] = Value;
            Parts[1] = Scalar(0x3F000000u);
            EmitLegal(D3DSIO_ADD, Work, Mask, FALSE, Parts, Masks, 2);
            EmitLegal(D3DSIO_FRC, Frac, Mask, FALSE, &Work, Masks, 1);
            Parts[0] = Work;
            Parts[1] = Frac;
            Parts[1].Negate = TRUE;
            EmitSaturated(D3DSIO_ADD, Dst, Mask, Inst.Saturate, Parts, Masks, 2);
            return TRUE;
        }
        case D3D10_SB_OPCODE_ROUND_Z:
        {
            HC_L9_REG Floor;
            HC_L9_REG Ceil;

            /* x - frac(x) below zero is one too low; frac(-x) moves it back up */
            Floor.Index = Scratch();
            Ceil.Index = Scratch();
            EmitLegal(D3DSIO_FRC, Floor, Mask, FALSE, &Value, Masks, 1);
            Parts[0] = Value;
            Parts[1] = Floor;
            Parts[1].Negate = TRUE;
            EmitLegal(D3DSIO_ADD, Floor, Mask, FALSE, Parts, Masks, 2);
            Parts[0] = Value;
            Parts[0].Negate = !Parts[0].Negate;
            EmitLegal(D3DSIO_FRC, Ceil, Mask, FALSE, Parts, Masks, 1);
            Parts[0] = Value;
            Parts[1] = Ceil;
            EmitLegal(D3DSIO_ADD, Ceil, Mask, FALSE, Parts, Masks, 2);
            if (Pixel)
            {
                Parts[0] = Value;
                Parts[1] = Floor;
                Parts[2] = Ceil;
                EmitSaturated(D3DSIO_CMP, Dst, Mask, Inst.Saturate, Parts, Masks, 3);
                return TRUE;
            }
            {
                HC_L9_REG Below;

                /* floor + (ceil - floor) * (x < 0) */
                Below.Index = Scratch();
                Parts[0] = Value;
                Parts[1] = Scalar(0);
                EmitLegal(D3DSIO_SLT, Below, Mask, FALSE, Parts, Masks, 2);
                Parts[0] = Ceil;
                Parts[1] = Floor;
                Parts[1].Negate = TRUE;
                EmitLegal(D3DSIO_ADD, Ceil, Mask, FALSE, Parts, Masks, 2);
                Parts[0] = Below;
                Parts[1] = Ceil;
                Parts[2] = Floor;
                EmitSaturated(D3DSIO_MAD, Dst, Mask, Inst.Saturate, Parts, Masks, 3);
            }
            return TRUE;
        }
        default:
            return Unsupported("this instruction");
    }
}

/* An instruction without a destination */
VOID
HcLegacyTranslator::EmitRaw(
    _In_ UINT Opcode,
    _In_reads_(Count) const HC_L9_REG* Sources,
    _In_ UINT Count)
{
    Body.push_back(Opcode | (Count << D3DSI_INSTLENGTH_SHIFT));
    for (UINT Index = 0; Index < Count; Index++)
        Body.push_back(SourceToken(Sources[Index]));
}

/* The comparison that is true when a test operand is nonzero, or zero, written as x op -x */
BOOL
HcLegacyTranslator::FlowTest(
    _In_ const HC_SM4_OPERAND& Operand,
    _In_ BOOL NonZero,
    _Out_ UINT* Comparison,
    _Out_writes_(2) HC_L9_REG* Sources)
{
    HC_L9_CONDITION Kind;
    HC_SM4_OPERAND Lane = Operand;

    *Comparison = D3DSPC_NE;
    for (UINT Index = 0; Index < 4; Index++)
        Lane.Swizzle[Index] = Operand.Swizzle[0];
    if (!Source(Lane, 0x1, FALSE, &Sources[0]))
        return FALSE;

    /* Pixel shader conditions hold a - b, and x >= -x holds when x >= 0 */
    if (Condition(Lane, 0x1, &Kind) && Kind != HcL9OneOrZero)
    {
        static const UINT Tests[] = { D3DSPC_GE, D3DSPC_LT, D3DSPC_EQ, D3DSPC_NE };

        *Comparison = Tests[Kind];
    }
    if (!NonZero)
    {
        switch (*Comparison)
        {
            case D3DSPC_GE:
                *Comparison = D3DSPC_LT;
                break;
            case D3DSPC_LT:
                *Comparison = D3DSPC_GE;
                break;
            case D3DSPC_EQ:
                *Comparison = D3DSPC_NE;
                break;
            default:
                *Comparison = D3DSPC_EQ;
                break;
        }
    }

    /* Absolute values come from the abs instruction */
    if (Sources[0].Absolute)
    {
        HC_L9_REG Into;
        HC_L9_REG Plain = Sources[0];
        UINT Full = 0xF;

        Into.Index = Scratch();
        Plain.Negate = FALSE;
        Plain.Absolute = FALSE;
        EmitLegal(D3DSIO_ABS, Into, 0xF, FALSE, &Plain, &Full, 1);
        Into.Negate = Sources[0].Negate;
        for (UINT Index = 0; Index < 4; Index++)
            Into.Swizzle[Index] = Sources[0].Swizzle[Index];
        Sources[0] = Into;
    }
    Sources[1] = Sources[0];
    Sources[1].Negate = !Sources[0].Negate;
    return TRUE;
}

/* if, loop and break with their conditions; loops repeat at most 255 times and leave through break_comp */
BOOL
HcLegacyTranslator::Flow(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    HC_L9_REG Sources[2];
    UINT Comparison;

    /* Without dynamic flow control only loops of a fixed count and ifs on bool uniforms remain */
    if (StaticFlow && Inst.Opcode != D3D10_SB_OPCODE_DISCARD &&
        !(Inst.Opcode == D3D10_SB_OPCODE_LOOP && Counted.count(Current) && !Pixel) &&
        !(Inst.Opcode == D3D10_SB_OPCODE_ENDLOOP && !OpenLoops.empty() && OpenLoops.back()) &&
        !(Inst.Opcode == D3D10_SB_OPCODE_IF && BoolIfs.count(Current) && !Pixel) &&
        !((Inst.Opcode == D3D10_SB_OPCODE_ELSE || Inst.Opcode == D3D10_SB_OPCODE_ENDIF) && !OpenIfs.empty() && OpenIfs.back()))
    {
        return Unsupported("dynamic flow control on this target");
    }

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_IF:
        {
            auto Found = BoolIfs.find(Current);

            OpenIfs.push_back(Found != BoolIfs.end());
            if (Found != BoolIfs.end())
            {
                HC_L9_REG Bool;

                Bool.File = D3DSPR_CONSTBOOL;
                Bool.Index = BoolRegister[Found->second];
                EmitRaw(D3DSIO_IF, &Bool, 1);
                return TRUE;
            }
            if (!FlowTest(Inst.Operand[0], Inst.NonZero, &Comparison, Sources))
                return FALSE;
            EmitRaw(D3DSIO_IFC | (Comparison << D3DSHADER_COMPARISON_SHIFT), Sources, 2);
            return TRUE;
        }
        case D3D10_SB_OPCODE_ELSE:
            EmitRaw(D3DSIO_ELSE, nullptr, 0);
            return TRUE;
        case D3D10_SB_OPCODE_ENDIF:
            if (!OpenIfs.empty())
                OpenIfs.pop_back();
            EmitRaw(D3DSIO_ENDIF, nullptr, 0);
            return TRUE;
        case D3D10_SB_OPCODE_LOOP:
        {
            HC_L9_REG Count;
            UINT Trips = 255;
            auto Found = Counted.find(Current);

            OpenLoops.push_back(Found != Counted.end());
            Count.File = D3DSPR_CONSTINT;
            if (Found != Counted.end() && Found->second.Slot != HC_NONE)
            {
                Count.Index = IntegerRegister[std::make_pair(Found->second.Slot, Found->second.Register)];
                EmitRaw(D3DSIO_REP, &Count, 1);
                return TRUE;
            }
            if (Found != Counted.end())
                Trips = Found->second.Count;

            /* One integer constant per count, after the uniforms */
            Count.Index = HC_NONE;
            for (const auto& Def : IntDefs)
            {
                if (Def.second[0] == Trips && Def.second[1] == 0 && Def.second[2] == 0)
                    Count.Index = Def.first;
            }
            if (Count.Index == HC_NONE)
            {
                Count.Index = IntegerBase + (UINT)IntDefs.size();
                IntDefs.push_back(std::make_pair(Count.Index, std::array<UINT, 4>{ Trips, 0, 0, 0 }));
            }
            EmitRaw(D3DSIO_REP, &Count, 1);
            return TRUE;
        }
        case D3D10_SB_OPCODE_ENDLOOP:
            if (!OpenLoops.empty())
                OpenLoops.pop_back();
            EmitRaw(D3DSIO_ENDREP, nullptr, 0);
            return TRUE;
        case D3D10_SB_OPCODE_BREAK:
            EmitRaw(D3DSIO_BREAK, nullptr, 0);
            return TRUE;
        case D3D10_SB_OPCODE_BREAKC:
            if (!FlowTest(Inst.Operand[0], Inst.NonZero, &Comparison, Sources))
                return FALSE;
            EmitRaw(D3DSIO_BREAKC | (Comparison << D3DSHADER_COMPARISON_SHIFT), Sources, 2);
            return TRUE;
        case D3D10_SB_OPCODE_DISCARD:
        {
            HC_L9_CONDITION Kind = HcL9NotZero;
            HC_L9_REG Value;
            HC_L9_REG Into;
            HC_L9_REG Choice[3];
            UINT Masks[3] = { 0xF, 0xF, 0xF };
            BOOL Kill;

            /* texkill drops the pixel when a component is negative; clip() hands its value over whole */
            if (!Pixel)
                return Unsupported("discard in a vertex shader");
            if (Inst.Operand[0].Selection == D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE)
            {
                if (!Source(Inst.Operand[0], 0xF, FALSE, &Value))
                    return FALSE;
                if (Value.File != HC_L9_TEMP || Value.Negate || Value.Absolute || Value.Swizzle[0] != 0 ||
                    Value.Swizzle[1] != 1 || Value.Swizzle[2] != 2 || Value.Swizzle[3] != 3)
                {
                    Into.Index = Scratch();
                    EmitLegal(D3DSIO_MOV, Into, 0xF, FALSE, &Value, Masks, 1);
                    Value = Into;
                }
                Body.push_back(D3DSIO_TEXKILL | (1 << D3DSI_INSTLENGTH_SHIFT));
                Body.push_back(DestToken(Value, 0xF, FALSE));
                return TRUE;
            }

            {
                HC_SM4_OPERAND Lane = Inst.Operand[0];
                HC_L9_CONDITION Found;

                for (UINT Index = 0; Index < 4; Index++)
                    Lane.Swizzle[Index] = Inst.Operand[0].Swizzle[0];
                if (!Source(Lane, 0x1, FALSE, &Value))
                    return FALSE;
                if (Condition(Lane, 0x1, &Found) && Found != HcL9OneOrZero)
                    Kind = Found;
            }
            /* Otherwise cmp builds -1 where the pixel goes and 1 where it stays */
            Into.Index = Scratch();
            Choice[0] = Value;
            if (Kind == HcL9IsZero || Kind == HcL9NotZero)
            {
                Choice[0].Absolute = TRUE;
                Choice[0].Negate = !Choice[0].Negate;
            }
            /* cmp picks the second source when its test is at least zero */
            Kill = Kind == HcL9AtLeastZero || Kind == HcL9IsZero;
            if (!Inst.NonZero)
                Kill = !Kill;
            Choice[1] = Scalar(Kill ? 0xBF800000u : HC_L9_FLOAT_ONE);
            Choice[2] = Scalar(Kill ? HC_L9_FLOAT_ONE : 0xBF800000u);
            EmitLegal(D3DSIO_CMP, Into, 0xF, FALSE, Choice, Masks, 3);
            Body.push_back(D3DSIO_TEXKILL | (1 << D3DSI_INSTLENGTH_SHIFT));
            Body.push_back(DestToken(Into, 0xF, FALSE));
            return TRUE;
        }
        default:
            return Unsupported("this flow control");
    }
}

/* sample, sample_l, sample_b and sample_d become texld, texldp, texldl, texldb or texldd */
BOOL
HcLegacyTranslator::Sample(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    UINT Texture = (UINT)Inst.Operand[2].Index[0].Value;
    UINT Sampler = (UINT)Inst.Operand[3].Index[0].Value;
    UINT Register = Unit(Texture, Sampler);
    UINT Form = SampleIndex < Code.SampleForms.size() ? Code.SampleForms[SampleIndex] : 0;
    UINT Dimension = SamplerDimension[Texture];
    UINT Lanes = Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D   ? 0x1
                 : Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D ? 0x3
                                                                      : 0x7;
    UINT Need = Lanes;
    BOOL Model3 = Native && Target.LegacyMajor >= 3;
    BOOL Direct;
    UINT Opcode = D3DSIO_TEX;
    UINT Mask;
    UINT Count = 2;
    HC_L9_REG Dst;
    HC_L9_REG Read[4];

    SampleIndex++;
    if (Register == HC_NONE || !Dest(Inst.Operand[0], &Dst, &Mask))
        return FALSE;

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_SAMPLE_L:
            Opcode = D3DSIO_TEXLDL;
            Need = 0xF;
            break;
        case D3D10_SB_OPCODE_SAMPLE_B:
            Opcode = D3DSIO_TEX | D3DSI_TEXLD_BIAS;
            Need = 0xF;
            break;
        case D3D10_SB_OPCODE_SAMPLE_D:
            Opcode = D3DSIO_TEXLDD;
            Count = 4;
            break;
        default:
            if (Form == 1)
            {
                Opcode = D3DSIO_TEX | D3DSI_TEXLD_PROJECT;
                Need = 0xF;
            }
            break;
    }
    if (!Pixel && Opcode != D3DSIO_TEXLDL)
        return Unsupported("sampling in a vertex shader");

    if (!Source(Inst.Operand[1], Need, FALSE, &Read[0]))
        return FALSE;

    /* Coordinates read in place keep the register's other lanes, they feed the derivatives */
    Direct = TRUE;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if ((Need & (1u << Lane)) && Inst.Operand[1].Swizzle[Lane] != Lane)
            Direct = FALSE;
    }
    for (UINT Lane = 0; Lane < 4 && Direct; Lane++)
        Read[0].Swizzle[Lane] = (UCHAR)Lane;

    /* texldl and texldb take the level from .w of the coordinate register */
    if (Inst.Opcode == D3D10_SB_OPCODE_SAMPLE_L || Inst.Opcode == D3D10_SB_OPCODE_SAMPLE_B)
    {
        HC_L9_REG Level;

        if (!Source(Inst.Operand[4], 0x1, FALSE, &Level))
            return FALSE;
        if (Level.File != Read[0].File || Level.Index != Read[0].Index || Level.Swizzle[0] != Read[0].Swizzle[3] ||
            Level.Negate != Read[0].Negate || Level.Absolute != Read[0].Absolute)
        {
            HC_L9_REG Into;
            UINT Last = 0x8;

            Into.Index = Scratch();
            EmitLegal(D3DSIO_MOV, Into, Lanes, FALSE, &Read[0], &Lanes, 1);
            for (UINT Lane = 0; Lane < 4; Lane++)
                Level.Swizzle[Lane] = Level.Swizzle[0];
            EmitLegal(D3DSIO_MOV, Into, Last, FALSE, &Level, &Last, 1);
            Read[0] = Into;
        }
    }

    /* Shader model 3 reads coordinates with any swizzle; earlier models want a plain t# or r# */
    Direct = !Read[0].Negate && !Read[0].Absolute && Read[0].File != HC_L9_CONST;
    for (UINT Lane = 0; Lane < 4 && Direct && !Model3; Lane++)
    {
        if ((Need & (1u << Lane)) && Read[0].Swizzle[Lane] != Lane)
            Direct = FALSE;
    }
    if (!Direct)
    {
        HC_L9_REG Into;

        Into.Index = Scratch();
        EmitLegal(D3DSIO_MOV, Into, Need, FALSE, &Read[0], &Need, 1);
        Read[0] = Into;
    }
    if (!Model3)
    {
        for (UINT Lane = 0; Lane < 4; Lane++)
            Read[0].Swizzle[Lane] = (UCHAR)Lane;
    }
    Read[1] = HC_L9_REG();
    Read[1].File = HC_L9_SAMPLER;
    Read[1].Index = Register;

    if (Count == 4)
    {
        if (!Source(Inst.Operand[4], Need, FALSE, &Read[2]) || !Source(Inst.Operand[5], Need, FALSE, &Read[3]))
            return FALSE;

        /* Gradients come from temps read without a swizzle */
        for (UINT Index = 2; Index < 4; Index++)
        {
            HC_L9_REG Into;
            BOOL Plain = Read[Index].File == HC_L9_TEMP && !Read[Index].Negate && !Read[Index].Absolute;

            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                if ((Need & (1u << Lane)) && Read[Index].Swizzle[Lane] != Lane)
                    Plain = FALSE;
            }
            if (Plain)
            {
                for (UINT Lane = 0; Lane < 4; Lane++)
                    Read[Index].Swizzle[Lane] = (UCHAR)Lane;
                continue;
            }
            Into.Index = Scratch();
            EmitLegal(D3DSIO_MOV, Into, Need, FALSE, &Read[Index], &Need, 1);
            Read[Index] = Into;
        }
    }

    /* The texture swizzle and partial writes go through a temp */
    Direct = Mask == 0xF && (Dst.File == HC_L9_TEMP || (Model3 && Pixel && Dst.File == HC_L9_COLOROUT));
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Inst.Operand[2].Swizzle[Lane] != Lane && (Mask & (1u << Lane)))
            Direct = FALSE;
    }
    if (Direct)
    {
        Emit(Opcode, Dst, 0xF, FALSE, Read, Count);
        return TRUE;
    }

    {
        HC_L9_REG Into;
        HC_L9_REG Value;

        Into.Index = Scratch();
        Emit(Opcode, Into, 0xF, FALSE, Read, Count);
        Value = Into;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Value.Swizzle[Lane] = Inst.Operand[2].Swizzle[Lane];
        EmitLegal(D3DSIO_MOV, Dst, Mask, FALSE, &Value, &Mask, 1);
    }
    return TRUE;
}

BOOL
HcLegacyTranslator::Translate(
    _In_ const HC_SM4_INSTRUCTION& Inst)
{
    HC_L9_REG Dst;
    HC_L9_REG Sources[3];
    UINT Masks[3];
    UINT Mask = 0;
    UINT Opcode;
    UINT Count;

    if (!KeepBusy)
        Busy.clear();
    KeepBusy = FALSE;

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_IF:
        case D3D10_SB_OPCODE_ELSE:
        case D3D10_SB_OPCODE_ENDIF:
        case D3D10_SB_OPCODE_LOOP:
        case D3D10_SB_OPCODE_ENDLOOP:
        case D3D10_SB_OPCODE_BREAK:
        case D3D10_SB_OPCODE_BREAKC:
        case D3D10_SB_OPCODE_CONTINUE:
        case D3D10_SB_OPCODE_CONTINUEC:
        case D3D10_SB_OPCODE_DISCARD:
        case D3D10_SB_OPCODE_RETC:
            return Flow(Inst);
        case D3D10_SB_OPCODE_RET:
            if (Current + 1 != Program.size())
                return Unsupported("returning early");
            return TRUE;
        default:
            break;
    }

    /* A value and a comparison is the value where the comparison holds, a select against zero */
    if (Inst.Opcode == D3D10_SB_OPCODE_AND && Inst.Operand[2].Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 &&
        ReadsCondition(Inst.Operand[1]) != ReadsCondition(Inst.Operand[2]))
    {
        HC_SM4_INSTRUCTION Pick = Inst;
        BOOL Ok;

        Pick.Opcode = D3D10_SB_OPCODE_MOVC;
        Pick.OperandCount = 4;
        if (!ReadsCondition(Inst.Operand[1]))
        {
            Pick.Operand[1] = Inst.Operand[2];
            Pick.Operand[2] = Inst.Operand[1];
        }
        Pick.Operand[3] = HC_SM4_OPERAND();
        Pick.Operand[3].Type = D3D10_SB_OPERAND_TYPE_IMMEDIATE32;
        Pick.Operand[3].Components = D3D10_SB_OPERAND_1_COMPONENT;
        Ok = Select(Pick);
        NoteWrite(Inst.Operand[0]);
        return Ok;
    }

    /* Bool logic on comparison results works on 1 and 0 */
    if (Inst.Opcode == D3D10_SB_OPCODE_OR || Inst.Opcode == D3D10_SB_OPCODE_NOT ||
        (Inst.Opcode == D3D10_SB_OPCODE_AND && Inst.Operand[2].Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32) ||
        (Inst.Opcode == D3D10_SB_OPCODE_MOV && ReadsCondition(Inst.Operand[1])))
    {
        return Logic(Inst);
    }

    /* Comparison results read as numbers are the integers -1 and 0 */
    if (Inst.Opcode != D3D10_SB_OPCODE_MOVC && Inst.Opcode != D3D10_SB_OPCODE_AND)
    {
        HC_SM4_INSTRUCTION Fixed = Inst;
        BOOL Changed = FALSE;

        for (UINT Index = 1; Index < Inst.OperandCount; Index++)
        {
            HC_SM4_OPERAND Whole = Inst.Operand[Index];
            HC_L9_REG Value;
            HC_L9_REG Into;
            UINT Lanes = 0;

            if (!ReadsCondition(Whole))
                continue;
            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                Lanes |= 1u << Whole.Swizzle[Lane];
                Whole.Swizzle[Lane] = (UCHAR)Lane;
            }
            Whole.Modifier = D3D10_SB_OPERAND_MODIFIER_NONE;
            if (!Truth(Whole, Lanes, &Value))
                return FALSE;
            Into.Index = Scratch();
            Value.Negate = !Value.Negate;
            EmitLegal(D3DSIO_MOV, Into, Lanes, FALSE, &Value, &Lanes, 1);
            Fixed.Operand[Index].Index[0].Value = Into.Index;
            Changed = TRUE;
        }
        if (Changed)
        {
            KeepBusy = TRUE;
            return Translate(Fixed);
        }
    }

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_LT:
            return Compare(Inst, HcL9BelowZero, FALSE);
        case D3D10_SB_OPCODE_GE:
            return Compare(Inst, HcL9AtLeastZero, FALSE);
        case D3D10_SB_OPCODE_EQ:
            return Compare(Inst, HcL9IsZero, FALSE);
        case D3D10_SB_OPCODE_NE:
            return Compare(Inst, HcL9NotZero, FALSE);
        case D3D10_SB_OPCODE_MOVC:
        case D3D10_SB_OPCODE_AND:
        {
            BOOL Ok = Select(Inst);

            NoteWrite(Inst.Operand[0]);
            return Ok;
        }
        default:
            break;
    }

    NoteWrite(Inst.Operand[0]);

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_MOV:
            Opcode = D3DSIO_MOV;
            Count = 1;
            break;
        case D3D10_SB_OPCODE_ADD:
            Opcode = D3DSIO_ADD;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_MUL:
            Opcode = D3DSIO_MUL;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_MAD:
            Opcode = D3DSIO_MAD;
            Count = 3;
            break;
        case D3D10_SB_OPCODE_MIN:
            Opcode = D3DSIO_MIN;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_MAX:
            Opcode = D3DSIO_MAX;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_FRC:
            Opcode = D3DSIO_FRC;
            Count = 1;
            break;
        case D3D10_SB_OPCODE_DP2:
            Opcode = D3DSIO_DP2ADD;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_DP3:
            Opcode = D3DSIO_DP3;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_DP4:
            Opcode = D3DSIO_DP4;
            Count = 2;
            break;
        case D3D10_SB_OPCODE_RSQ:
            Opcode = D3DSIO_RSQ;
            Count = 1;
            break;
        case D3D10_SB_OPCODE_EXP:
            Opcode = D3DSIO_EXP;
            Count = 1;
            break;
        case D3D10_SB_OPCODE_LOG:
            Opcode = D3DSIO_LOG;
            Count = 1;
            break;
        case D3D10_SB_OPCODE_SQRT:
        case D3D10_SB_OPCODE_DIV:
        case D3D10_SB_OPCODE_ROUND_NI:
            Opcode = D3DSIO_NOP;
            Count = Inst.Opcode == D3D10_SB_OPCODE_DIV ? 2 : 1;
            break;
        case D3D10_SB_OPCODE_SAMPLE:
        case D3D10_SB_OPCODE_SAMPLE_L:
        case D3D10_SB_OPCODE_SAMPLE_B:
        case D3D10_SB_OPCODE_SAMPLE_D:
            return Sample(Inst);
        case D3D10_SB_OPCODE_SINCOS:
        case D3D10_SB_OPCODE_ROUND_PI:
        case D3D10_SB_OPCODE_ROUND_Z:
        case D3D10_SB_OPCODE_ROUND_NE:
        case D3D10_SB_OPCODE_DERIV_RTX:
        case D3D10_SB_OPCODE_DERIV_RTY:
            return Extra(Inst);
        default:
            return Unsupported("this instruction");
    }

    if (!Dest(Inst.Operand[0], &Dst, &Mask))
        return FALSE;

    for (UINT Index = 0; Index < Count; Index++)
    {
        Masks[Index] = Mask;
        if (Inst.Opcode == D3D10_SB_OPCODE_DP2)
            Masks[Index] = 0x3;
        else if (Opcode == D3DSIO_DP3)
            Masks[Index] = 0x7;
        else if (Opcode == D3DSIO_DP4)
            Masks[Index] = 0xF;

        if (!Source(Inst.Operand[1 + Index], Masks[Index], FALSE, &Sources[Index]))
            return FALSE;
        if (Opcode == D3DSIO_DP3)
            Sources[Index].Swizzle[3] = 3;
    }

    /* dp2 is dp2add with zero in pixel shaders and a mul and mad in vertex shaders */
    if (Inst.Opcode == D3D10_SB_OPCODE_DP2)
    {
        HC_L9_REG Parts[3];
        UINT PartMasks[3] = { 0xF, 0xF, 0xF };

        if (Pixel)
        {
            Parts[0] = Sources[0];
            Parts[1] = Sources[1];
            Parts[2] = Scalar(0);
            EmitSaturated(D3DSIO_DP2ADD, Dst, Mask, Inst.Saturate, Parts, PartMasks, 3);
            return TRUE;
        }

        HC_L9_REG Work;
        Work.Index = Scratch();
        for (UINT Lane = 0; Lane < 2; Lane++)
        {
            Parts[0] = Sources[0];
            Parts[1] = Sources[1];
            for (UINT Copy = 0; Copy < 4; Copy++)
            {
                Parts[0].Swizzle[Copy] = Sources[0].Swizzle[Lane];
                Parts[1].Swizzle[Copy] = Sources[1].Swizzle[Lane];
            }
            if (Lane == 0)
            {
                EmitLegal(D3DSIO_MUL, Work, 0x1, FALSE, Parts, PartMasks, 2);
            }
            else
            {
                Parts[2] = Work;
                for (UINT Copy = 0; Copy < 4; Copy++)
                    Parts[2].Swizzle[Copy] = 0;
                EmitSaturated(D3DSIO_MAD, Dst, Mask, Inst.Saturate, Parts, PartMasks, 3);
            }
        }
        return TRUE;
    }

    /* Scalar operations take one replicated component per instruction */
    if (Opcode == D3DSIO_RSQ || Opcode == D3DSIO_EXP || Opcode == D3DSIO_LOG || Opcode == D3DSIO_NOP)
    {
        UINT Done = 0;
        HC_L9_REG Work;

        if (Inst.Opcode == D3D10_SB_OPCODE_DIV || Inst.Opcode == D3D10_SB_OPCODE_SQRT ||
            Inst.Opcode == D3D10_SB_OPCODE_ROUND_NI)
        {
            Work.Index = Scratch();
        }

        if (Inst.Opcode == D3D10_SB_OPCODE_ROUND_NI)
        {
            HC_L9_REG Parts[2] = { Sources[0], Work };

            /* floor(x) = x - frac(x) */
            EmitLegal(D3DSIO_FRC, Work, Mask, FALSE, &Sources[0], Masks, 1);
            Parts[1].Negate = TRUE;
            EmitSaturated(D3DSIO_ADD, Dst, Mask, Inst.Saturate, Parts, Masks, 2);
            return TRUE;
        }

        HC_L9_REG& Split = Inst.Opcode == D3D10_SB_OPCODE_DIV ? Sources[1] : Sources[0];
        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            UINT Group = 0;
            HC_L9_REG One = Split;
            UINT Full = 0xF;

            if (!(Mask & (1u << Lane)) || (Done & (1u << Lane)))
                continue;
            for (UINT Other = Lane; Other < 4; Other++)
            {
                if ((Mask & (1u << Other)) && Split.Swizzle[Other] == Split.Swizzle[Lane])
                    Group |= 1u << Other;
            }
            for (UINT Copy = 0; Copy < 4; Copy++)
                One.Swizzle[Copy] = Split.Swizzle[Lane];
            Done |= Group;

            if (Inst.Opcode == D3D10_SB_OPCODE_DIV)
            {
                EmitLegal(D3DSIO_RCP, Work, Group, FALSE, &One, &Full, 1);
            }
            else if (Inst.Opcode == D3D10_SB_OPCODE_SQRT)
            {
                HC_L9_REG Root = Work;

                /* sqrt(x) = 1 / rsq(x) */
                EmitLegal(D3DSIO_RSQ, Work, 1u << Lane, FALSE, &One, &Full, 1);
                for (UINT Copy = 0; Copy < 4; Copy++)
                    Root.Swizzle[Copy] = (UCHAR)Lane;
                EmitSaturated(D3DSIO_RCP, Dst, Group, Inst.Saturate, &Root, &Full, 1);
            }
            else
            {
                EmitSaturated(Opcode, Dst, Group, Inst.Saturate, &One, &Full, 1);
            }
        }

        if (Inst.Opcode == D3D10_SB_OPCODE_DIV)
        {
            HC_L9_REG Parts[2] = { Sources[0], Work };

            EmitSaturated(D3DSIO_MUL, Dst, Mask, Inst.Saturate, Parts, Masks, 2);
        }
        return TRUE;
    }

    EmitSaturated(Opcode, Dst, Mask, Inst.Saturate, Sources, Masks, Count);
    return TRUE;
}

/* Temp lanes that stay live across each instruction, from backward scans that follow ifs, loops and breaks */
VOID
HcLegacyTranslator::ComputeLiveness(VOID)
{
    UINT Count = (UINT)Program.size();
    std::vector<UCHAR> Live;
    std::vector<UINT> Match(Count, HC_NONE);
    std::vector<UINT> Enclosing(Count, HC_NONE);
    std::vector<UINT> Opened;
    std::vector<UINT> Loops;
    std::map<UINT, std::vector<UCHAR>> After;
    std::map<UINT, std::vector<UCHAR>> ElseStart;
    std::map<UINT, std::vector<UCHAR>> Head;
    BOOL Changed = TRUE;

    TempLimit = Code.TempCount;
    for (const HC_SM4_INSTRUCTION& Inst : Program)
    {
        for (UINT Index = 0; Index < Inst.OperandCount; Index++)
        {
            if (Inst.Operand[Index].Type == D3D10_SB_OPERAND_TYPE_TEMP)
                TempLimit = std::max(TempLimit, (UINT)Inst.Operand[Index].Index[0].Value + 1);
        }
    }
    TempLimit += 4;

    /* Pair every endif, else and endloop with its opening instruction, and breaks with their loop */
    for (UINT Position = 0; Position < Count; Position++)
    {
        D3D10_SB_OPCODE_TYPE Opcode = Program[Position].Opcode;

        Enclosing[Position] = Loops.empty() ? HC_NONE : Loops.back();
        if (Opcode == D3D10_SB_OPCODE_IF)
        {
            Opened.push_back(Position);
        }
        else if ((Opcode == D3D10_SB_OPCODE_ELSE || Opcode == D3D10_SB_OPCODE_ENDIF) && !Opened.empty())
        {
            Match[Position] = Opened.back();
            if (Opcode == D3D10_SB_OPCODE_ENDIF)
                Opened.pop_back();
        }
        else if (Opcode == D3D10_SB_OPCODE_LOOP)
        {
            Loops.push_back(Position);
        }
        else if (Opcode == D3D10_SB_OPCODE_ENDLOOP && !Loops.empty())
        {
            Match[Position] = Loops.back();
            Loops.pop_back();
        }
    }

    LiveIn.assign(Count + 1, std::vector<UCHAR>(TempLimit, 0));
    LiveOut.assign(Count + 1, std::vector<UCHAR>(TempLimit, 0));

    auto Use = [&](const HC_SM4_OPERAND& Operand) {
        for (UINT Dim = 0; Dim < Operand.IndexCount; Dim++)
        {
            const HC_SM4_INDEX& Index = Operand.Index[Dim];

            if (Index.Representation != D3D10_SB_OPERAND_INDEX_IMMEDIATE32 && Index.RelativeType == D3D10_SB_OPERAND_TYPE_TEMP &&
                Index.RelativeIndex[0] < TempLimit)
            {
                Live[Index.RelativeIndex[0]] |= (UCHAR)(1u << Index.RelativeComponent);
            }
        }
        if (Operand.Type != D3D10_SB_OPERAND_TYPE_TEMP)
            return;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Live[(UINT)Operand.Index[0].Value] |= (UCHAR)(1u << Operand.Swizzle[Lane]);
    };
    auto Join = [&](const std::vector<UCHAR>& Other) {
        for (UINT Temp = 0; Temp < TempLimit && Temp < Other.size(); Temp++)
            Live[Temp] |= Other[Temp];
    };

    /* Loops need a second scan once their heads are known */
    for (UINT Pass = 0; Pass < 8 && Changed; Pass++)
    {
        Changed = FALSE;
        Live.assign(TempLimit, 0);

        for (UINT Step = 0; Step < Count; Step++)
        {
            UINT Position = Count - 1 - Step;
            const HC_SM4_INSTRUCTION& Inst = Program[Position];

            LiveOut[Position] = Live;
            switch (Inst.Opcode)
            {
                case D3D10_SB_OPCODE_ENDIF:
                    After[Match[Position]] = Live;
                    break;
                case D3D10_SB_OPCODE_ELSE:
                    ElseStart[Match[Position]] = Live;
                    Live = After[Match[Position]];
                    break;
                case D3D10_SB_OPCODE_IF:
                    Join(ElseStart.count(Position) ? ElseStart[Position] : After[Position]);
                    Use(Inst.Operand[0]);
                    break;
                case D3D10_SB_OPCODE_ENDLOOP:
                    After[Match[Position]] = Live;
                    if (Head.count(Match[Position]))
                        Join(Head[Match[Position]]);
                    break;
                case D3D10_SB_OPCODE_BREAK:
                    Live = Enclosing[Position] != HC_NONE ? After[Enclosing[Position]] : std::vector<UCHAR>(TempLimit, 0);
                    break;
                case D3D10_SB_OPCODE_BREAKC:
                    if (Enclosing[Position] != HC_NONE)
                        Join(After[Enclosing[Position]]);
                    Use(Inst.Operand[0]);
                    break;
                case D3D10_SB_OPCODE_DISCARD:
                    Use(Inst.Operand[0]);
                    break;
                case D3D10_SB_OPCODE_LOOP:
                    if (Head[Position] != Live)
                        Changed = TRUE;
                    Head[Position] = Live;
                    break;
                default:
                    if (Inst.OperandCount != 0 && Inst.Operand[0].Type == D3D10_SB_OPERAND_TYPE_TEMP)
                        Live[(UINT)Inst.Operand[0].Index[0].Value] &= (UCHAR)~Inst.Operand[0].Mask;
                    for (UINT Index = 1; Index < Inst.OperandCount; Index++)
                        Use(Inst.Operand[Index]);
                    break;
            }
            LiveIn[Position] = Live;
        }
    }
}

/* D3DDECLUSAGE of a semantic name, or HC_NONE */
static UINT
HcLegacyUsage(
    _In_ const std::string& Name)
{
    static const struct
    {
        PCSTR Name;
        UINT Usage;
    } Usages[] = {
        { "POSITION", D3DDECLUSAGE_POSITION }, { "SV_POSITION", D3DDECLUSAGE_POSITION },
        { "BLENDWEIGHT", D3DDECLUSAGE_BLENDWEIGHT }, { "BLENDINDICES", D3DDECLUSAGE_BLENDINDICES },
        { "NORMAL", D3DDECLUSAGE_NORMAL }, { "PSIZE", D3DDECLUSAGE_PSIZE }, { "TEXCOORD", D3DDECLUSAGE_TEXCOORD },
        { "TANGENT", D3DDECLUSAGE_TANGENT }, { "BINORMAL", D3DDECLUSAGE_BINORMAL },
        { "TESSFACTOR", D3DDECLUSAGE_TESSFACTOR }, { "POSITIONT", D3DDECLUSAGE_POSITIONT },
        { "COLOR", D3DDECLUSAGE_COLOR }, { "SV_TARGET", D3DDECLUSAGE_COLOR }, { "FOG", D3DDECLUSAGE_FOG },
        { "DEPTH", D3DDECLUSAGE_DEPTH }, { "SV_DEPTH", D3DDECLUSAGE_DEPTH },
    };
    std::string Upper = Name;

    for (CHAR& Letter : Upper)
        Letter = (CHAR)toupper((UCHAR)Letter);
    for (const auto& Entry : Usages)
    {
        if (Upper == Entry.Name)
            return Entry.Usage;
    }
    return HC_NONE;
}

/* Flow control instructions, and those of them that read their first operand */
static BOOL
HcIsFlow(
    _In_ D3D10_SB_OPCODE_TYPE Opcode)
{
    return Opcode == D3D10_SB_OPCODE_IF || Opcode == D3D10_SB_OPCODE_ELSE || Opcode == D3D10_SB_OPCODE_ENDIF ||
           Opcode == D3D10_SB_OPCODE_LOOP || Opcode == D3D10_SB_OPCODE_ENDLOOP || Opcode == D3D10_SB_OPCODE_BREAK ||
           Opcode == D3D10_SB_OPCODE_BREAKC || Opcode == D3D10_SB_OPCODE_CONTINUE || Opcode == D3D10_SB_OPCODE_CONTINUEC ||
           Opcode == D3D10_SB_OPCODE_RET || Opcode == D3D10_SB_OPCODE_RETC;
}

static BOOL
HcReadsFirst(
    _In_ D3D10_SB_OPCODE_TYPE Opcode)
{
    return Opcode == D3D10_SB_OPCODE_IF || Opcode == D3D10_SB_OPCODE_BREAKC || Opcode == D3D10_SB_OPCODE_DISCARD ||
           Opcode == D3D10_SB_OPCODE_CONTINUEC || Opcode == D3D10_SB_OPCODE_RETC;
}

/* Does the instruction read the temp lane */
static BOOL
HcReadsLane(
    _In_ const HC_SM4_INSTRUCTION& Inst,
    _In_ UINT Temp,
    _In_ UINT Lane)
{
    for (UINT Index = HcReadsFirst(Inst.Opcode) ? 0 : 1; Index < Inst.OperandCount; Index++)
    {
        const HC_SM4_OPERAND& Operand = Inst.Operand[Index];

        for (UINT Dim = 0; Dim < Operand.IndexCount; Dim++)
        {
            if (Operand.Index[Dim].Representation != D3D10_SB_OPERAND_INDEX_IMMEDIATE32 &&
                Operand.Index[Dim].RelativeType == D3D10_SB_OPERAND_TYPE_TEMP && Operand.Index[Dim].RelativeIndex[0] == Temp &&
                Operand.Index[Dim].RelativeComponent == Lane)
            {
                return TRUE;
            }
        }
        if (Operand.Type != D3D10_SB_OPERAND_TYPE_TEMP || Operand.Index[0].Value != Temp)
            continue;
        for (UINT Component = 0; Component < 4; Component++)
        {
            if (Operand.Swizzle[Component] == Lane)
                return TRUE;
        }
    }
    return FALSE;
}

/* Does the instruction write the temp lane */
static BOOL
HcWritesLane(
    _In_ const HC_SM4_INSTRUCTION& Inst,
    _In_ UINT Temp,
    _In_ UINT Lane)
{
    return !HcReadsFirst(Inst.Opcode) && !HcIsFlow(Inst.Opcode) && Inst.OperandCount != 0 && Inst.Operand[0].Type == D3D10_SB_OPERAND_TYPE_TEMP &&
           Inst.Operand[0].Index[0].Value == Temp && (Inst.Operand[0].Mask & (1u << Lane));
}

/* Is the temp lane read from From on, other than at Ignore, before it is written again */
static BOOL
HcReadsLaneAfter(
    _In_ const std::vector<HC_SM4_INSTRUCTION>& Program,
    _In_ UINT From,
    _In_ UINT Temp,
    _In_ UINT Lane,
    _In_ UINT Ignore)
{
    for (UINT Position = From; Position < Program.size(); Position++)
    {
        if (Position != Ignore && HcReadsLane(Program[Position], Temp, Lane))
            return TRUE;
        if (HcWritesLane(Program[Position], Temp, Lane))
            return FALSE;
    }
    return FALSE;
}

/* Instruction slots against the limits of the 1_x and 2_x models; macros and sincos take several */
BOOL
HcLegacyTranslator::CheckSlots(VOID)
{
    UINT Arithmetic = 0;
    UINT Texture = 0;
    UINT ArithmeticLimit = HC_NONE;
    UINT TotalLimit = HC_NONE;
    std::string Profile = HcLegacyProfileName(Target);

    if (Target.LegacyVariant == 'w' || Target.LegacyMajor >= 3)
        return TRUE;
    if (Pixel)
    {
        ArithmeticLimit = Target.LegacyVariant == '0' ? 64 : HC_NONE;
        TotalLimit = Target.LegacyVariant == '0' ? 96 : 512;
    }
    else
    {
        TotalLimit = Target.LegacyMajor == 1 ? 128 : 256;
    }

    for (size_t At = 0; At < Body.size();)
    {
        UINT Token = Body[At];
        UINT Opcode = Token & D3DSI_OPCODE_MASK;

        At += 1 + ((Token & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT);
        switch (Opcode)
        {
            case D3DSIO_TEX:
            case D3DSIO_TEXLDD:
            case D3DSIO_TEXLDL:
            case D3DSIO_TEXKILL:
                Texture++;
                break;
            case D3DSIO_SINCOS:
                Arithmetic += 8;
                break;
            case D3DSIO_FRC:
                Arithmetic += Target.LegacyMajor == 1 ? 3 : 1;
                break;
            case D3DSIO_ELSE:
            case D3DSIO_ENDIF:
            case D3DSIO_ENDREP:
                break;
            default:
                Arithmetic++;
                break;
        }
    }

    if (ArithmeticLimit != HC_NONE && Arithmetic > ArithmeticLimit)
    {
        Diag.Error(nullptr, 5608,
                   "Compiled shader code uses too many arithmetic instruction slots (%u). Max. allowed by the target (%s) is %u. "
                   "Consider increasing optimization level to reduce instruction count.",
                   Arithmetic, Profile.c_str(), ArithmeticLimit);
    }
    if (Arithmetic + Texture > TotalLimit)
    {
        HC_LOCATION Start;

        Start.Line = 1;
        Diag.Error(Pixel ? &Start : nullptr, Pixel ? 5609 : 5615,
                   "Compiled shader code uses too many instruction slots (%u). Max. allowed by the target (%s) is %u.",
                   Arithmetic + Texture, Profile.c_str(), TotalLimit);
    }
    return (ArithmeticLimit == HC_NONE || Arithmetic <= ArithmeticLimit) && Arithmetic + Texture <= TotalLimit;
}

/* if (b) on a bool uniform: ne t, cb[r].x, 0 and if_nz t become if b# */
VOID
HcLegacyTranslator::FindBoolIfs(VOID)
{
    for (UINT If = 0; If < Program.size(); If++)
    {
        const HC_SM4_INSTRUCTION& Inst = Program[If];
        UINT Temp;
        UINT Lane;
        UINT Test = HC_NONE;

        if (Inst.Opcode != D3D10_SB_OPCODE_IF || !Inst.NonZero || Inst.Operand[0].Type != D3D10_SB_OPERAND_TYPE_TEMP)
            continue;
        Temp = (UINT)Inst.Operand[0].Index[0].Value;
        Lane = Inst.Operand[0].Swizzle[0];
        for (UINT Back = 1; Back <= If && Test == HC_NONE; Back++)
        {
            if (HcIsFlow(Program[If - Back].Opcode))
                break;
            if (HcWritesLane(Program[If - Back], Temp, Lane))
                Test = If - Back;
        }
        if (Test == HC_NONE || Program[Test].Opcode != D3D10_SB_OPCODE_NE || Program[Test].OperandCount != 3)
            continue;

        {
            const HC_SM4_OPERAND* Bool = &Program[Test].Operand[1];
            const HC_SM4_OPERAND* Zero = &Program[Test].Operand[2];
            const HC_BUFFER* Buffer = nullptr;
            const HC_VARIABLE* Owner2 = nullptr;
            UINT Slot;
            UINT Register;

            if (Bool->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
                std::swap(Bool, Zero);
            if (Bool->Type != D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER || Zero->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 ||
                Zero->Immediate[0] != 0 || Bool->Index[1].Representation != D3D10_SB_OPERAND_INDEX_IMMEDIATE32 ||
                Bool->Modifier != D3D10_SB_OPERAND_MODIFIER_NONE)
            {
                continue;
            }
            Slot = (UINT)Bool->Index[0].Value;
            Register = (UINT)Bool->Index[1].Value;
            if (Bool->Swizzle[Lane] != 0)
                continue;

            /* The register must be a bool variable of its own */
            for (UINT Index = 0; Index < Code.BufferSlot.size(); Index++)
            {
                if (Code.BufferSlot[Index] == Slot)
                    Buffer = Program2.Buffers[Index];
            }
            for (UINT Index = 0; Buffer != nullptr && Index < Buffer->Variables.size(); Index++)
            {
                const HC_VARIABLE* Variable = Buffer->Variables[Index];

                if (Variable->Offset / 16 == Register && Variable->Type->Shape == HcShapeScalar && Variable->Type->Base == HcBaseBool)
                    Owner2 = Variable;
            }
            if (Owner2 == nullptr)
                continue;

            /* Only when nothing else reads it as a number */
            {
                BOOL Elsewhere = FALSE;

                for (UINT Position = 0; Position < Program.size() && !Elsewhere; Position++)
                {
                    for (UINT Index = 0; Index < Program[Position].OperandCount && Position != Test; Index++)
                    {
                        const HC_SM4_OPERAND& Operand = Program[Position].Operand[Index];

                        if (Operand.Type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER && Operand.IndexCount == 2 &&
                            Operand.Index[0].Value == Slot && Operand.Index[1].Value == Register)
                        {
                            Elsewhere = TRUE;
                        }
                    }
                }
                if (Elsewhere)
                    continue;
            }

            BoolIfs[If] = std::make_pair(Slot, Register);
            BoolTests.insert(std::make_pair(Slot, Register));
            if (!HcReadsLaneAfter(Program, Test + 1, Temp, Lane, If) &&
                (Program[Test].Operand[0].Mask & (Program[Test].Operand[0].Mask - 1)) == 0)
                Skipped.insert(Test);
        }
    }
}

/* for (i = a; i < b; i++) with literal a and a literal or uniform b: the loop is a rep and its counter may go */
VOID
HcLegacyTranslator::FindCountedLoops(VOID)
{
    UINT Count = (UINT)Program.size();

    for (UINT Loop = 0; Loop < Count; Loop++)
    {
        UINT End = HC_NONE;
        UINT Depth = 0;
        UINT Test = Loop + 1;
        UINT Exit = HC_NONE;
        UINT Counter;
        UINT CounterLane;
        UINT Flag;
        UINT FlagLane;
        UINT Init = HC_NONE;
        UINT Step = HC_NONE;
        UINT Copy = HC_NONE;
        float Start;
        HC_L9_COUNTED Result;
        BOOL Others = FALSE;

        if (Program[Loop].Opcode != D3D10_SB_OPCODE_LOOP)
            continue;
        for (UINT Position = Loop + 1; Position < Count && End == HC_NONE; Position++)
        {
            if (Program[Position].Opcode == D3D10_SB_OPCODE_LOOP)
                Depth++;
            else if (Program[Position].Opcode == D3D10_SB_OPCODE_ENDLOOP && Depth == 0)
                End = Position;
            else if (Program[Position].Opcode == D3D10_SB_OPCODE_ENDLOOP)
                Depth = Depth - 1;
        }
        if (End == HC_NONE || Test >= End)
            continue;

        /* lt flag, counter, bound and breakc_z flag, or ge and breakc_nz */
        const HC_SM4_INSTRUCTION& Compare = Program[Test];
        if ((Compare.Opcode != D3D10_SB_OPCODE_LT && Compare.Opcode != D3D10_SB_OPCODE_GE) || Compare.OperandCount != 3 ||
            Compare.Operand[0].Type != D3D10_SB_OPERAND_TYPE_TEMP || Compare.Operand[1].Type != D3D10_SB_OPERAND_TYPE_TEMP ||
            Compare.Operand[1].Modifier != D3D10_SB_OPERAND_MODIFIER_NONE || Compare.Operand[2].Modifier != D3D10_SB_OPERAND_MODIFIER_NONE)
        {
            continue;
        }
        Flag = (UINT)Compare.Operand[0].Index[0].Value;
        FlagLane = 0;
        while (FlagLane < 4 && !(Compare.Operand[0].Mask & (1u << FlagLane)))
            FlagLane++;
        Counter = (UINT)Compare.Operand[1].Index[0].Value;
        CounterLane = Compare.Operand[1].Swizzle[FlagLane];
        for (UINT Position = Test + 1; Position < End && Exit == HC_NONE; Position++)
        {
            const HC_SM4_INSTRUCTION& Inst = Program[Position];

            if (Inst.Opcode == D3D10_SB_OPCODE_BREAKC && HcReadsLane(Inst, Flag, FlagLane))
            {
                if ((Inst.NonZero != FALSE) == (Compare.Opcode == D3D10_SB_OPCODE_GE))
                    Exit = Position;
                break;
            }
            if (HcIsFlow(Inst.Opcode) || HcWritesLane(Inst, Flag, FlagLane) || HcWritesLane(Inst, Counter, CounterLane))
                break;
        }
        if (Exit == HC_NONE)
            continue;

        /* The counter starts from a literal */
        for (UINT Back = 1; Back <= Loop && Init == HC_NONE; Back++)
        {
            UINT Position = Loop - Back;

            if (HcWritesLane(Program[Position], Counter, CounterLane))
                Init = Position;
            else if (HcIsFlow(Program[Position].Opcode))
                break;
        }
        if (Init == HC_NONE || Program[Init].Opcode != D3D10_SB_OPCODE_MOV ||
            Program[Init].Operand[1].Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
        {
            continue;
        }
        {
            const HC_SM4_OPERAND& Value = Program[Init].Operand[1];
            UINT Bits = Value.Components == D3D10_SB_OPERAND_1_COMPONENT ? Value.Immediate[0] : Value.Immediate[CounterLane];

            memcpy(&Start, &Bits, sizeof(Start));
        }

        /* and grows by one once per pass, outside any if */
        Depth = 0;
        for (UINT Position = Exit + 1; Position < End; Position++)
        {
            const HC_SM4_INSTRUCTION& Inst = Program[Position];

            if (Inst.Opcode == D3D10_SB_OPCODE_IF || Inst.Opcode == D3D10_SB_OPCODE_LOOP)
                Depth++;
            else if (Inst.Opcode == D3D10_SB_OPCODE_ENDIF || Inst.Opcode == D3D10_SB_OPCODE_ENDLOOP)
                Depth = Depth - 1;
            if (!HcWritesLane(Inst, Counter, CounterLane))
                continue;
            if (Step != HC_NONE || Depth != 0)
            {
                Step = HC_NONE;
                break;
            }
            Step = Position;
        }
        if (Step == HC_NONE)
            continue;
        {
            const HC_SM4_INSTRUCTION& Inst = Program[Step];
            const HC_SM4_INSTRUCTION* Add = &Inst;
            UINT Source = Step;

            /* The add may sit a few instructions before the move that copies it back */
            if (Inst.Opcode == D3D10_SB_OPCODE_MOV && Inst.Operand[1].Type == D3D10_SB_OPERAND_TYPE_TEMP)
            {
                UINT From = (UINT)Inst.Operand[1].Index[0].Value;
                UINT FromLane = Inst.Operand[1].Swizzle[CounterLane];

                Copy = Step;
                Source = HC_NONE;
                for (UINT Position = Step; Position > Exit + 1 && Source == HC_NONE;)
                {
                    Position = Position - 1;
                    if (HcIsFlow(Program[Position].Opcode))
                        break;
                    if (HcWritesLane(Program[Position], From, FromLane))
                        Source = Position;
                }
                if (Source == HC_NONE)
                    continue;
                Add = &Program[Source];
            }
            if (Add->Opcode != D3D10_SB_OPCODE_ADD || Add->OperandCount != 3)
                continue;
            {
                const HC_SM4_OPERAND* One = &Add->Operand[2];
                const HC_SM4_OPERAND* From = &Add->Operand[1];
                UINT Bits;

                if (One->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
                    std::swap(One, From);
                if (One->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || From->Type != D3D10_SB_OPERAND_TYPE_TEMP ||
                    From->Index[0].Value != Counter || From->Modifier != D3D10_SB_OPERAND_MODIFIER_NONE)
                {
                    continue;
                }
                Bits = One->Immediate[0];
                if (Bits != HC_L9_FLOAT_ONE)
                    continue;
            }
            Step = Source;
        }

        /* The bound: a literal, or an integer uniform when counting from zero */
        {
            const HC_SM4_OPERAND& Bound = Compare.Operand[2];

            if (Bound.Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            {
                UINT Bits = Bound.Components == D3D10_SB_OPERAND_1_COMPONENT ? Bound.Immediate[0] : Bound.Immediate[FlagLane];
                float Last;
                float Trips;

                memcpy(&Last, &Bits, sizeof(Last));
                Trips = Last - Start;
                if (Trips < 1.0f || Trips > 255.0f || Trips != (float)(UINT)Trips || Start != (float)(INT)Start)
                    continue;
                Result.Count = (UINT)Trips;
            }
            else if (Bound.Type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER && Start == 0.0f &&
                     Bound.Index[1].Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32 &&
                     Bound.Swizzle[FlagLane] == 0)
            {
                Result.Slot = (UINT)Bound.Index[0].Value;
                Result.Register = (UINT)Bound.Index[1].Value;
            }
            else
            {
                continue;
            }
        }

        Counted[Loop] = Result;
        Skipped.insert(Exit);

        /* The flag and the counter go when nothing else reads them before the lane is written again */
        auto ReadElsewhere = [&](UINT From, UINT Temp, UINT Lane, const std::set<UINT>& Ignore) -> BOOL {
            for (UINT Position = From; Position < Count; Position++)
            {
                if (!Ignore.count(Position) && HcReadsLane(Program[Position], Temp, Lane))
                    return TRUE;
                if (!Ignore.count(Position) && HcWritesLane(Program[Position], Temp, Lane))
                    return FALSE;
            }
            return FALSE;
        };

        /* Only instructions that write nothing but the lane can go */
        auto Alone = [&](UINT Position) -> BOOL {
            UINT Mask;

            if (Position == HC_NONE)
                return TRUE;
            Mask = Program[Position].Operand[0].Mask;
            return (Mask & (Mask - 1)) == 0;
        };

        Others = ReadElsewhere(Test + 1, Flag, FlagLane, { Exit });
        if (!Others && Alone(Test))
            Skipped.insert(Test);
        Others = !Alone(Init) || !Alone(Step) || (Copy != HC_NONE && !Alone(Copy));
        Others = Others || ReadElsewhere(Init + 1, Counter, CounterLane, { Test, Step, Copy });
        if (!Others && Copy != HC_NONE)
        {
            Others = ReadElsewhere(Step + 1, (UINT)Program[Copy].Operand[1].Index[0].Value,
                                   Program[Copy].Operand[1].Swizzle[CounterLane], { Copy });
        }
        if (!Others && Skipped.count(Test))
        {
            Skipped.insert(Init);
            Skipped.insert(Step);
            if (Copy != HC_NONE)
                Skipped.insert(Copy);
        }
    }

    /* Uniforms only the skipped tests read are integer registers now */
    std::set<std::pair<UINT, UINT>> Kept;

    for (UINT Position = 0; Position < Count; Position++)
    {
        if (Skipped.count(Position))
            continue;
        for (UINT Index = 0; Index < Program[Position].OperandCount; Index++)
        {
            const HC_SM4_OPERAND& Operand = Program[Position].Operand[Index];

            if (Operand.Type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER && Operand.IndexCount == 2)
                Kept.insert(std::make_pair((UINT)Operand.Index[0].Value, (UINT)Operand.Index[1].Value));
        }
    }
    for (const auto& Loop : Counted)
    {
        if (Loop.second.Slot != HC_NONE)
            LoopCounts.insert(std::make_pair(Loop.second.Slot, Loop.second.Register));
    }
    for (auto Read = RegistersRead.begin(); Read != RegistersRead.end();)
    {
        if (!Kept.count(*Read))
            Read = RegistersRead.erase(Read);
        else
            ++Read;
    }
}

/* Registers and declarations of a shader model 2 or 3 target, from the semantics */
BOOL
HcLegacyTranslator::MapNative(VOID)
{
    for (const HC_IR_ELEMENT& Element : Ir.Inputs)
    {
        UINT Usage = HcLegacyUsage(Element.Name);
        HC_L9_DCL Dcl;
        std::string Upper = Element.Name;

        for (CHAR& Letter : Upper)
            Letter = (CHAR)toupper((UCHAR)Letter);

        /* Inputs the profile lacks were left unread, they get no register */
        if (!Element.Unsupported.empty())
            continue;

        /* ps_3_0 reads the pixel position and the face from the misc registers */
        if (Target.Stage == 'p' && Target.LegacyMajor >= 3 && (Upper == "VPOS" || Upper == "VFACE"))
        {
            Dcl.Misc = TRUE;
            Dcl.Reg.File = D3DSPR_MISCTYPE;
            Dcl.Reg.Index = Upper == "VPOS" ? D3DSMO_POSITION : D3DSMO_FACE;
            Dcl.Mask = Upper == "VPOS" ? ((1u << Element.Components) - 1) << Element.FirstComponent : 0xF;
            NativeInputs[Element.Register] = Dcl;
            continue;
        }
        if (Usage == HC_NONE)
            return Unsupported("this input semantic");
        Dcl.Usage = Usage;
        Dcl.UsageIndex = Element.Index;
        Dcl.Mask = Target.Stage == 'v' ? 0xF : ((1u << Element.Components) - 1) << Element.FirstComponent;
        if (Target.Stage == 'p' && Target.LegacyMajor < 3)
        {
            /* ps_2_0 reads texture coordinates from t# and colors from v# */
            Dcl.Reg.File = Usage == D3DDECLUSAGE_COLOR ? HC_L9_INPUT : HC_L9_TEXTURE;
            Dcl.Reg.Index = Element.Index;
            if (Usage != D3DDECLUSAGE_COLOR && Usage != D3DDECLUSAGE_TEXCOORD)
                return Unsupported("this pixel shader input semantic");
        }
        else
        {
            Dcl.Reg.File = HC_L9_INPUT;
            Dcl.Reg.Index = Element.Register;
        }
        if (NativeInputs.count(Element.Register))
            NativeInputs[Element.Register].Mask |= Dcl.Mask;
        else
            NativeInputs[Element.Register] = Dcl;
    }

    for (const HC_IR_ELEMENT& Element : Ir.Outputs)
    {
        UINT Usage = HcLegacyUsage(Element.Name);
        HC_L9_REG Reg;

        if (Usage == HC_NONE)
            return Unsupported("this output semantic");
        if (Target.Stage == 'p')
        {
            Reg.File = Usage == D3DDECLUSAGE_DEPTH ? 9 : HC_L9_COLOROUT;
            Reg.Index = Usage == D3DDECLUSAGE_DEPTH ? 0 : Element.Index;
            OutputMap[Element.Register] = Reg;
            continue;
        }
        if (Target.LegacyMajor >= 3)
        {
            HC_L9_DCL Dcl;

            Reg.File = HC_L9_TEXCRDOUT;
            Reg.Index = Element.Register;
            Dcl.Reg = Reg;
            Dcl.Usage = Usage;
            Dcl.UsageIndex = Element.Index;
            Dcl.Mask = ((1u << Element.Components) - 1) << Element.FirstComponent;
            if (Usage == D3DDECLUSAGE_PSIZE || Usage == D3DDECLUSAGE_FOG)
                Dcl.Mask = 0xF;
            if (NativeOutputs.count(Element.Register))
                NativeOutputs[Element.Register].Mask |= Dcl.Mask;
            else
                NativeOutputs[Element.Register] = Dcl;
            OutputMap[Element.Register] = Reg;
            continue;
        }

        /* vs_2_0 has fixed output registers per semantic */
        if (Usage == D3DDECLUSAGE_POSITION)
        {
            Reg.File = HC_L9_RASTOUT;
        }
        else if (Usage == D3DDECLUSAGE_FOG || Usage == D3DDECLUSAGE_PSIZE)
        {
            Reg.File = HC_L9_RASTOUT;
            Reg.Index = Usage == D3DDECLUSAGE_FOG ? 1 : 2;
        }
        else if (Usage == D3DDECLUSAGE_COLOR)
        {
            Reg.File = 5;
            Reg.Index = Element.Index;
        }
        else if (Usage == D3DDECLUSAGE_TEXCOORD)
        {
            Reg.File = HC_L9_TEXCRDOUT;
            Reg.Index = Element.Index;
        }
        else
        {
            return Unsupported("this vertex shader output semantic");
        }
        OutputMap[Element.Register] = Reg;
    }

    return TRUE;
}

/* Uniforms the code reads get float registers, the biggest first, in declaration order otherwise */
VOID
HcLegacyTranslator::MapUniforms(VOID)
{
    std::vector<std::pair<const HC_VARIABLE*, UINT>> Used;
    UINT Next = 0;

    for (UINT Index = 0; Index < Code.BufferSlot.size(); Index++)
    {
        HC_BUFFER* Buffer = Program2.Buffers[Index];

        if (Code.BufferSlot[Index] == HC_NONE)
            continue;
        for (HC_VARIABLE* Variable : Buffer->Variables)
        {
            UINT Start = Variable->Offset / 16;
            UINT Last = HC_NONE;

            for (auto& Read : RegistersRead)
            {
                if (Read.first == Code.BufferSlot[Index] && Read.second >= Start &&
                    Read.second < Start + (Variable->Size + 15) / 16)
                {
                    Last = Last == HC_NONE ? Read.second : std::max(Last, Read.second);
                }
            }
            for (auto& Read : RelativeReads)
            {
                if (Read.first == Code.BufferSlot[Index] && Read.second >= Start && Read.second < Start + (Variable->Size + 15) / 16)
                    Last = Start + (Variable->Size + 15) / 16 - 1;
            }
            if (Last != HC_NONE)
                Used.emplace_back(Variable, Last - Start + 1);
            for (UINT Register = Start; Last != HC_NONE && Register <= Last; Register++)
                Owner[std::make_pair(Code.BufferSlot[Index], Register)] = Variable;
        }
    }

    std::stable_sort(Used.begin(), Used.end(), [](const std::pair<const HC_VARIABLE*, UINT>& Left,
                                                  const std::pair<const HC_VARIABLE*, UINT>& Right) {
        return Left.second > Right.second;
    });

    /* Bool uniforms that ifs test live in bool registers */
    {
        UINT NextBool = 0;

        for (UINT Index = 0; Index < Code.BufferSlot.size(); Index++)
        {
            if (Code.BufferSlot[Index] == HC_NONE)
                continue;
            for (HC_VARIABLE* Variable : Program2.Buffers[Index]->Variables)
            {
                HC_L9_CONSTANT Constant;
                std::pair<UINT, UINT> Key(Code.BufferSlot[Index], Variable->Offset / 16);

                if (!BoolTests.count(Key) || RegistersRead.count(Key))
                    continue;
                Constant.Variable = Variable;
                Constant.Set = 0;
                Constant.Count = 1;
                Constant.Register = Variable->Binding.HasRegister ? Variable->Binding.Index : NextBool++;
                BoolRegister[Key] = Constant.Register;
                Uniforms.push_back(Constant);
            }
        }
    }

    /* Integer uniforms that count loops live in integer registers */
    {
        std::set<UINT> Integers;
        std::vector<const HC_VARIABLE*> Counts;

        for (UINT Index = 0; Index < Code.BufferSlot.size(); Index++)
        {
            if (Code.BufferSlot[Index] == HC_NONE)
                continue;
            for (HC_VARIABLE* Variable : Program2.Buffers[Index]->Variables)
            {
                if (LoopCounts.count(std::make_pair(Code.BufferSlot[Index], Variable->Offset / 16)))
                    Counts.push_back(Variable);
            }
        }
        for (const HC_VARIABLE* Variable : Counts)
        {
            if (Variable->Binding.HasRegister)
                Integers.insert(Variable->Binding.Index);
        }
        for (const HC_VARIABLE* Variable : Counts)
        {
            HC_L9_CONSTANT Constant;
            UINT Slot = HC_NONE;

            Constant.Variable = Variable;
            Constant.Set = 1;
            Constant.Count = 1;
            if (Variable->Binding.HasRegister)
            {
                Constant.Register = Variable->Binding.Index;
            }
            else
            {
                while (Integers.count(Constant.Register))
                    Constant.Register++;
                Integers.insert(Constant.Register);
            }
            for (UINT Index = 0; Index < Code.BufferSlot.size(); Index++)
            {
                if (Code.BufferSlot[Index] != HC_NONE &&
                    std::find(Program2.Buffers[Index]->Variables.begin(), Program2.Buffers[Index]->Variables.end(), Variable) !=
                        Program2.Buffers[Index]->Variables.end())
                {
                    Slot = Code.BufferSlot[Index];
                }
            }
            IntegerRegister[std::make_pair(Slot, Variable->Offset / 16)] = Constant.Register;
            IntegerBase = std::max(IntegerBase, Constant.Register + 1);
            Uniforms.push_back(Constant);
        }
    }

    /* Bound uniforms keep their register; the rest take the first free run */
    std::set<UINT> Taken;
    for (auto& Entry : Used)
    {
        if (!Entry.first->Binding.HasRegister)
            continue;
        for (UINT Index = 0; Index < Entry.second; Index++)
            Taken.insert(Entry.first->Binding.Index + Index);
    }
    for (auto& Entry : Used)
    {
        HC_L9_CONSTANT Constant;

        Constant.Variable = Entry.first;
        Constant.Count = Entry.second;
        if (Entry.first->Binding.HasRegister)
        {
            Constant.Register = Entry.first->Binding.Index;
        }
        else
        {
            for (Constant.Register = 0;; Constant.Register++)
            {
                BOOL Free = TRUE;

                for (UINT Index = 0; Index < Entry.second; Index++)
                {
                    if (Taken.count(Constant.Register + Index))
                        Free = FALSE;
                }
                if (Free)
                    break;
            }
            for (UINT Index = 0; Index < Entry.second; Index++)
                Taken.insert(Constant.Register + Index);
        }
        Uniforms.push_back(Constant);
        Next = std::max(Next, Constant.Register + Constant.Count);
    }
    DefBase = Next;

    for (auto& Read : RegistersRead)
    {
        auto Found = Owner.find(Read);

        if (Found == Owner.end())
            continue;
        for (const HC_L9_CONSTANT& Constant : Uniforms)
        {
            if (Constant.Variable == Found->second)
                NativeConstant[Read] = Constant.Register + Read.second - Found->second->Offset / 16;
        }
    }
}

/* Sampler registers: explicit ones first, then whole variables in declaration order */
VOID
HcLegacyTranslator::MapSamplers(VOID)
{
    std::map<const HC_VARIABLE*, std::vector<std::pair<UINT, UINT>>> Variables;
    std::map<const HC_VARIABLE*, const HC_VARIABLE*> Textures;
    std::vector<const HC_VARIABLE*> Order;
    std::set<UINT> Taken;

    for (const auto& Pair : Samplers)
    {
        for (const HC_IR_RESOURCE& Resource : Ir.Resources)
        {
            if (Resource.Type != D3D_SIT_SAMPLER || !Resource.Used || Resource.Slot != Pair.second || Resource.Variable == nullptr)
                continue;
            if (!Variables.count(Resource.Variable))
                Order.push_back(Resource.Variable);
            Variables[Resource.Variable].emplace_back(Pair.second, Resource.ArrayElement != HC_NONE ? Resource.ArrayElement : 0);
            for (const HC_IR_RESOURCE& Texture : Ir.Resources)
            {
                if (Texture.Type == D3D_SIT_TEXTURE && Texture.Used && Texture.Slot == Pair.first && Texture.Variable != nullptr &&
                    Texture.Variable != Resource.Variable)
                {
                    Textures[Resource.Variable] = Texture.Variable;
                }
            }
            break;
        }
    }

    std::stable_sort(Order.begin(), Order.end(), [](const HC_VARIABLE* Left, const HC_VARIABLE* Right) {
        BOOL LeftFixed = Left->Binding.HasRegister;
        BOOL RightFixed = Right->Binding.HasRegister;

        if (LeftFixed != RightFixed)
            return LeftFixed > RightFixed;
        return Left->Order < Right->Order;
    });

    for (const HC_VARIABLE* Variable : Order)
    {
        const HC_TYPE* Type = Variable->Type;
        HC_L9_CONSTANT Constant;
        UINT Count = 1;
        UINT Base = 0;
        UINT Kind = D3D_SVT_SAMPLER2D;

        while (Type->Shape == HcShapeArray)
        {
            Count *= Type->Count;
            Type = Type->Element;
        }
        if (Variable->Binding.HasRegister)
        {
            Base = Variable->Binding.Index;
        }
        else
        {
            for (;; Base++)
            {
                BOOL Free = TRUE;

                for (UINT Index = 0; Index < Count; Index++)
                {
                    if (Taken.count(Base + Index))
                        Free = FALSE;
                }
                if (Free)
                    break;
            }
        }
        for (UINT Index = 0; Index < Count; Index++)
            Taken.insert(Base + Index);

        for (const auto& Use : Variables[Variable])
        {
            UINT Dimension = D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D;

            for (const auto& Pair : Samplers)
            {
                if (Pair.second == Use.first)
                    Dimension = SamplerDimension[Pair.first];
            }
            Kind = Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D     ? D3D_SVT_SAMPLER1D
                   : Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D   ? D3D_SVT_SAMPLER3D
                   : Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE ? D3D_SVT_SAMPLERCUBE
                                                                          : D3D_SVT_SAMPLER2D;
            SamplerUnits[Use.first] = Base + Use.second;
            UnitKinds[Base + Use.second] = Dimension;
        }

        Constant.Variable = Variable;
        Constant.Register = Base;
        Constant.Count = Count;
        Constant.Set = 3;
        Constant.SamplerType = Kind;

        /* Shader model 4 style objects pair up as one entry of the texture's type */
        if (Textures.count(Variable))
        {
            Constant.Name = Variable->Name + "+" + Textures[Variable]->Name;
            Constant.SamplerType = Kind - D3D_SVT_SAMPLER1D + D3D_SVT_TEXTURE1D;
        }
        Uniforms.push_back(Constant);
    }
}

/* The register a sample instruction reads its texture through */
UINT
HcLegacyTranslator::Unit(
    _In_ UINT Texture,
    _In_ UINT Sampler)
{
    if (Native)
    {
        auto Found = SamplerUnits.find(Sampler);

        return Found == SamplerUnits.end() ? HC_NONE : Found->second;
    }
    for (UINT Index = 0; Index < Samplers.size(); Index++)
    {
        if (Samplers[Index].first == Texture && Samplers[Index].second == Sampler)
            return Index;
    }
    return HC_NONE;
}

/* Appends a NUL terminated string and returns where it starts */
static UINT
HcTableString(
    _Inout_ std::vector<BYTE>& Table,
    _In_ const std::string& Text)
{
    UINT At = (UINT)Table.size();

    Table.insert(Table.end(), Text.begin(), Text.end());
    Table.push_back(0);
    return At;
}

static VOID
HcTableAlign(
    _Inout_ std::vector<BYTE>& Table)
{
    while (Table.size() % 4)
        Table.push_back(0xAB);
}

/* Appends the type description of a constant table entry, members before the structure that lists them; equal
   descriptions of types that agree on const are written once */
static UINT
HcTableType(
    _Inout_ std::vector<BYTE>& Table,
    _Inout_ std::vector<std::pair<UINT, BOOL>>& Written,
    _In_ const HC_TYPE* Type,
    _In_ UINT SamplerType,
    _In_ BOOL Constant)
{
    USHORT Info[6] = { 0, 0, 1, 1, 1, 0 };
    UINT Members = 0;
    UINT At;

    while (Type->Shape == HcShapeArray)
    {
        Info[4] = (USHORT)(Info[4] * Type->Count);
        Type = Type->Element;
    }

    if (SamplerType != 0)
    {
        Info[0] = D3D_SVC_OBJECT;
        Info[1] = (USHORT)SamplerType;
        if (SamplerType >= D3D_SVT_TEXTURE1D && SamplerType <= D3D_SVT_TEXTURECUBE)
            Info[3] = 4;
    }
    else if (Type->Shape == HcShapeStruct)
    {
        std::vector<std::pair<UINT, UINT>> Fields;

        for (const HC_FIELD& Field : Type->Struct->Fields)
        {
            UINT Name = HcTableString(Table, Field.Name);

            Fields.emplace_back(Name, HcTableType(Table, Written, Field.Type, 0, FALSE));
        }
        HcTableAlign(Table);
        Members = (UINT)Table.size();
        for (const auto& Field : Fields)
        {
            Table.insert(Table.end(), (const BYTE*)&Field.first, (const BYTE*)&Field.first + 4);
            Table.insert(Table.end(), (const BYTE*)&Field.second, (const BYTE*)&Field.second + 4);
        }
        Info[0] = D3D_SVC_STRUCT;
        Info[1] = D3D_SVT_VOID;
        Info[3] = (USHORT)HcComponentCount(Type);
        Info[5] = (USHORT)Fields.size();
    }
    else
    {
        Info[0] = (USHORT)(Type->Shape == HcShapeScalar   ? D3D_SVC_SCALAR
                           : Type->Shape == HcShapeVector ? D3D_SVC_VECTOR
                           : HcIsRowMajor(Type)           ? D3D_SVC_MATRIX_ROWS
                                                          : D3D_SVC_MATRIX_COLUMNS);
        Info[1] = (USHORT)(Type->Base == HcBaseInt ? D3D_SVT_INT : Type->Base == HcBaseBool ? D3D_SVT_BOOL : D3D_SVT_FLOAT);
        Info[2] = (USHORT)Type->Rows;
        Info[3] = (USHORT)Type->Columns;
    }

    for (const auto& Earlier : Written)
    {
        if (SamplerType == 0 && Earlier.second == Constant && memcmp(Table.data() + Earlier.first, Info, sizeof(Info)) == 0 &&
            memcmp(Table.data() + Earlier.first + 12, &Members, 4) == 0)
        {
            return Earlier.first;
        }
    }
    HcTableAlign(Table);
    At = (UINT)Table.size();
    Table.insert(Table.end(), (const BYTE*)Info, (const BYTE*)Info + sizeof(Info));
    Table.insert(Table.end(), (const BYTE*)&Members, (const BYTE*)&Members + sizeof(Members));
    if (SamplerType == 0)
        Written.emplace_back(At, Constant);
    return At;
}

/* The constant table comment that describes the uniforms */
VOID
HcLegacyTranslator::ConstantTable(
    _In_ UINT Version,
    _Inout_ std::vector<UINT>& Tokens)
{
    std::vector<BYTE> Table(28, 0);
    std::vector<const HC_L9_CONSTANT*> Sorted;
    std::vector<std::pair<UINT, BOOL>> Written;
    static const char Creator[] = "Microsoft (R) HLSL Shader Compiler 10.1";
    std::string Profile = HcLegacyProfileName(Target);
    UINT Header[7];

    for (const HC_L9_CONSTANT& Constant : Uniforms)
        Sorted.push_back(&Constant);
    std::sort(Sorted.begin(), Sorted.end(), [](const HC_L9_CONSTANT* Left, const HC_L9_CONSTANT* Right) {
        return (Left->Name.empty() ? Left->Variable->Name : Left->Name) < (Right->Name.empty() ? Right->Variable->Name : Right->Name);
    });

    Table.resize(28 + 20 * Sorted.size(), 0);
    for (size_t Index = 0; Index < Sorted.size(); Index++)
    {
        const HC_L9_CONSTANT* Constant = Sorted[Index];
        const HC_VARIABLE* Variable = Constant->Variable;
        USHORT Info[4] = { (USHORT)Constant->Set, (USHORT)Constant->Register, (USHORT)Constant->Count, 0 };
        UINT Entry[5];

        /* Bound registers are noted in the reserved field as the register times four plus two */
        if (Variable->Binding.HasRegister)
            Info[3] = (USHORT)(Variable->Binding.Index * 4 + 2);
        Entry[0] = HcTableString(Table, Constant->Name.empty() ? Variable->Name : Constant->Name);
        Entry[3] = HcTableType(Table, Written, Variable->Type, Constant->SamplerType, (Variable->Storage & HC_STORE_CONST) != 0);
        Entry[4] = 0;

        /* Defaults cover the registers the entry names, four components each */
        if (Variable->HasDefault && Constant->Set == 2)
        {
            HcTableAlign(Table);
            Entry[4] = (UINT)Table.size();
            for (UINT Byte = 0; Byte < Constant->Count * 16; Byte++)
                Table.push_back(Byte < Variable->Default.size() ? Variable->Default[Byte] : 0);
        }
        memcpy(&Entry[1], Info, sizeof(Info));
        memcpy(Table.data() + 28 + 20 * Index, Entry, sizeof(Entry));
    }

    Header[6] = (UINT)Table.size();
    Table.insert(Table.end(), Profile.c_str(), Profile.c_str() + Profile.size() + 1);
    Header[1] = (UINT)Table.size();
    Table.insert(Table.end(), Creator, Creator + sizeof(Creator));
    HcTableAlign(Table);

    Header[0] = 28;
    Header[2] = Version;
    Header[3] = (UINT)Sorted.size();
    Header[4] = Sorted.empty() ? 0 : 28;
    Header[5] = Target.LegacyTableFlags != MAXUINT ? Target.LegacyTableFlags : Target.Flags1 | D3DCOMPILE_NO_PRESHADER;
    memcpy(Table.data(), Header, sizeof(Header));

    Tokens.push_back(D3DSIO_COMMENT | ((UINT)(Table.size() / 4 + 1) << 16));
    Tokens.push_back(HC_FOURCC('C', 'T', 'A', 'B'));
    for (size_t At = 0; At < Table.size(); At += 4)
    {
        UINT Word;

        memcpy(&Word, Table.data() + At, 4);
        Tokens.push_back(Word);
    }
}

/* Reads the program and collects what the register mappings need */
BOOL
HcLegacyTranslator::Scan(VOID)
{
    HcSm4Reader Reader;

    if (FAILED(Reader.Open(reinterpret_cast<const BYTE*>(Code.Tokens.data()), (UINT)Code.Tokens.size() * sizeof(UINT))))
        return FALSE;

    while (!Reader.AtEnd())
    {
        HC_SM4_INSTRUCTION Inst;

        if (FAILED(Reader.Next(&Inst)))
            return FALSE;

        if (Inst.Opcode == D3D10_SB_OPCODE_DCL_RESOURCE)
            SamplerDimension[(UINT)Inst.Operand[0].Index[0].Value] = Inst.Dimension;
        if (!HcSm4IsExecutable(&Inst, nullptr))
            continue;
        Program.push_back(Inst);
    }

    for (const HC_SM4_INSTRUCTION& Inst : Program)
    {
        if (Inst.Opcode == D3D10_SB_OPCODE_SAMPLE || Inst.Opcode == D3D10_SB_OPCODE_SAMPLE_L ||
            Inst.Opcode == D3D10_SB_OPCODE_SAMPLE_B || Inst.Opcode == D3D10_SB_OPCODE_SAMPLE_D)
        {
            std::pair<UINT, UINT> Pair((UINT)Inst.Operand[2].Index[0].Value, (UINT)Inst.Operand[3].Index[0].Value);

            if (std::find(Samplers.begin(), Samplers.end(), Pair) == Samplers.end())
                Samplers.push_back(Pair);
        }

        for (UINT Index = 0; Index < Inst.OperandCount; Index++)
        {
            const HC_SM4_OPERAND& Operand = Inst.Operand[Index];

            if (Operand.Type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER && Operand.IndexCount == 2)
            {
                UINT Slot = (UINT)Operand.Index[0].Value;
                UINT Register = (UINT)Operand.Index[1].Value;

                if (Operand.Index[1].Representation != D3D10_SB_OPERAND_INDEX_IMMEDIATE32)
                    RelativeReads.insert(std::make_pair(Slot, Register));

                if (Slot == RuntimeSlot)
                    continue;
                RegistersRead.insert(std::make_pair(Slot, Register));
                auto Found = Ranges.find(Slot);
                if (Found == Ranges.end())
                    Ranges[Slot] = std::make_pair(Register, Register);
                else
                {
                    Found->second.first = std::min(Found->second.first, Register);
                    Found->second.second = std::max(Found->second.second, Register);
                }
            }
            if (Operand.Type == D3D10_SB_OPERAND_TYPE_INPUT)
                InputsRead.insert((UINT)Operand.Index[0].Value);
        }
    }

    return TRUE;
}

VOID
HcLegacyTranslator::MapRegisters(VOID)
{
    UINT Next = 0;
    std::map<UINT, UINT> FirstWrite;

    if (RuntimeSlot != HC_NONE)
        RuntimeTarget = Next++;
    for (auto& Range : Ranges)
    {
        RangeTarget[Range.first] = Next;
        Next += Range.second.second - Range.second.first + 1;
    }
    DefBase = Next;

    if (Native)
    {
        MapUniforms();
        MapSamplers();
    }
    else if (Pixel)
    {
        UINT Texture = 0;
        std::set<UINT> Registers;

        for (const HC_IR_ELEMENT& Element : Ir.Inputs)
        {
            if (Element.SystemValue == D3D_NAME_POSITION || Element.Special)
                continue;
            Registers.insert(Element.Register);
            InputMask[Element.Register] |= ((1u << Element.Components) - 1) << Element.FirstComponent;
        }
        for (UINT Register : Registers)
            InputMap[Register] = Texture++;
    }
    else
    {
        UINT Texture = 0;
        std::set<UINT> Registers;

        for (const HC_IR_ELEMENT& Element : Ir.Outputs)
        {
            if (Element.SystemValue == D3D_NAME_POSITION)
            {
                HC_L9_REG Reg;

                Reg.File = HC_L9_RASTOUT;
                OutputMap[Element.Register] = Reg;
            }
            else
            {
                Registers.insert(Element.Register);
            }
        }
        for (UINT Register : Registers)
        {
            HC_L9_REG Reg;

            Reg.File = HC_L9_TEXCRDOUT;
            Reg.Index = Texture++;
            OutputMap[Register] = Reg;
        }
    }

    /* Pixel outputs live in the lowest temp that is free from their first write on */
    ComputeLiveness();
    if (!Pixel || (Native && Target.LegacyMajor >= 3))
        return;

    for (UINT Position = 0; Position < Program.size(); Position++)
    {
        UINT Written = Program[Position].Opcode == D3D10_SB_OPCODE_SINCOS ? 2 : 1;

        for (UINT Which = 0; Which < Written && Which < Program[Position].OperandCount; Which++)
        {
            const HC_SM4_OPERAND& Operand = Program[Position].Operand[Which];
            UINT Register = (UINT)Operand.Index[0].Value;

            if (Operand.Type != D3D10_SB_OPERAND_TYPE_OUTPUT || HcReadsFirst(Program[Position].Opcode))
                continue;
            if (!FirstWrite.count(Register))
                FirstWrite[Register] = Position;
            OutputMask[Register] |= Operand.Mask;
        }
    }

    for (auto& Write : FirstWrite)
    {
        UINT Temp = 0;

        for (;; Temp++)
        {
            BOOL Free = TRUE;

            for (UINT Position = Write.second; Position < Program.size() && Free && Temp < TempLimit; Position++)
            {
                if (LiveOut[Position][Temp] != 0 || (Position > Write.second && LiveIn[Position][Temp] != 0))
                    Free = FALSE;
            }
            if (Free)
                break;
        }

        if (Temp >= TempLimit)
        {
            TempLimit = Temp + 1;
            for (UINT Position = 0; Position <= Program.size(); Position++)
            {
                LiveIn[Position].resize(TempLimit, 0);
                LiveOut[Position].resize(TempLimit, 0);
            }
        }

        /* The temp now holds the output until the final move */
        OutputTemp[Write.first] = Temp;
        for (UINT Position = Write.second; Position < Program.size(); Position++)
        {
            LiveOut[Position][Temp] = 0xF;
            if (Position > Write.second)
                LiveIn[Position][Temp] = 0xF;
        }
    }
}

BOOL
HcLegacyTranslator::Run(
    _Out_ std::vector<BYTE>& Chunk)
{
    std::vector<UINT> Code2;
    UINT Version;

    Chunk.clear();
    Pixel = Target.Stage == 'p';

    if (!Scan())
        return FALSE;
    if (Native && !MapNative())
        return FALSE;
    if (Native)
    {
        FindBoolIfs();
        FindCountedLoops();
    }
    MapRegisters();

    StaticFlow = Native && (Pixel ? Target.LegacyMajor < 3 : Target.LegacyMajor < 2 || (Target.LegacyMajor == 2 && Target.LegacyVariant == '0'));
    if (Native)
        AnySwizzle = !Pixel || Target.LegacyMajor >= 3 || Target.LegacyVariant == 'a' || Target.LegacyVariant == 'w';
    else
        AnySwizzle = !Pixel || Target.LegacyMinor >= 3;
    for (Current = 0; Current < Program.size(); Current++)
    {
        if (!Skipped.count(Current) && !Translate(Program[Current]))
            return FALSE;
    }
    Current = (UINT)Program.size();
    Busy.clear();

    /* Pixel outputs leave their temps through a plain move */
    for (auto& Output : OutputTemp)
    {
        HC_L9_REG Dst;
        HC_L9_REG Value;

        Dst.File = HC_L9_COLOROUT;
        Dst.Index = Output.first;
        Value.Index = Output.second;
        if (Native)
        {
            /* Color outputs are written whole */
            Dst = OutputMap[Output.first];
            Emit(D3DSIO_MOV, Dst, 0xF, FALSE, &Value, 1);
            continue;
        }
        Emit(D3DSIO_MOV, Dst, OutputMask[Output.first], FALSE, &Value, 1);
    }

    if (Native)
    {
        Version = (Pixel ? 0xFFFF0000u : 0xFFFE0000u) | (Target.LegacyMajor << 8);
        if (Target.LegacyVariant == 'w')
            Version |= 0xFF;
        else if (Target.LegacyVariant != '0' || Target.LegacyMajor == 1)
            Version |= 1;
    }
    else
    {
        Version = (Pixel ? 0xFFFF0000u : 0xFFFE0000u) | 0x200 | (Target.LegacyMinor >= 3 ? 1 : 0);
    }
    Code2.push_back(Version);
    if (Native)
        ConstantTable(Version, Code2);

    for (UINT Def = 0; Def < DefValues.size(); Def++)
    {
        HC_L9_REG Reg;

        Reg.File = HC_L9_CONST;
        Reg.Index = DefBase + Def;
        Code2.push_back(D3DSIO_DEF | (5 << D3DSI_INSTLENGTH_SHIFT));
        Code2.push_back(DestToken(Reg, 0xF, FALSE));
        Code2.insert(Code2.end(), DefValues[Def].begin(), DefValues[Def].end());
    }
    for (const auto& Def : IntDefs)
    {
        HC_L9_REG Reg;

        Reg.File = D3DSPR_CONSTINT;
        Reg.Index = Def.first;
        Code2.push_back(D3DSIO_DEFI | (5 << D3DSI_INSTLENGTH_SHIFT));
        Code2.push_back(DestToken(Reg, 0xF, FALSE));
        Code2.insert(Code2.end(), Def.second.begin(), Def.second.end());
    }

    if (Native)
    {
        for (const auto* List : { &NativeInputs, &NativeOutputs })
        {
            for (auto& Entry : *List)
            {
                const HC_L9_DCL& Dcl = Entry.second;
                BOOL Usage = !(Pixel && Target.LegacyMajor < 3);

                if (List == &NativeInputs && !InputsRead.count(Entry.first))
                    continue;
                Code2.push_back(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT));
                Code2.push_back(0x80000000u | (Usage && !Dcl.Misc ? Dcl.Usage | (Dcl.UsageIndex << D3DSP_DCL_USAGEINDEX_SHIFT) : 0));
                Code2.push_back(DestToken(Dcl.Reg, Dcl.Mask, FALSE));
            }
        }
        for (auto& Entry : UnitKinds)
        {
            HC_L9_REG Reg;
            UINT Kind = D3DSTT_2D;

            if (Entry.second == D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE)
                Kind = D3DSTT_CUBE;
            else if (Entry.second == D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D)
                Kind = D3DSTT_VOLUME;
            Reg.File = HC_L9_SAMPLER;
            Reg.Index = Entry.first;
            Code2.push_back(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT));
            Code2.push_back(0x80000000u | Kind);
            Code2.push_back(DestToken(Reg, 0xF, FALSE));
        }
    }
    else if (Pixel)
    {
        for (auto& Input : InputMap)
        {
            HC_L9_REG Reg;

            if (!InputsRead.count(Input.first))
                continue;
            Reg.File = HC_L9_TEXTURE;
            Reg.Index = Input.second;
            Code2.push_back(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT));
            Code2.push_back(0x80000000u);
            Code2.push_back(DestToken(Reg, InputMask[Input.first], FALSE));
        }
        for (UINT Index = 0; Index < Samplers.size(); Index++)
        {
            HC_L9_REG Reg;
            UINT Dimension = SamplerDimension[Samplers[Index].first];
            UINT Kind = D3DSTT_2D;

            if (Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE)
                Kind = D3DSTT_CUBE;
            else if (Dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D)
                Kind = D3DSTT_VOLUME;

            Reg.File = HC_L9_SAMPLER;
            Reg.Index = Index;
            Code2.push_back(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT));
            Code2.push_back(0x80000000u | Kind);
            Code2.push_back(DestToken(Reg, 0xF, FALSE));
        }
    }
    else
    {
        for (UINT Register : InputsRead)
        {
            HC_L9_REG Reg;

            Reg.File = HC_L9_INPUT;
            Reg.Index = Register;
            Code2.push_back(D3DSIO_DCL | (2 << D3DSI_INSTLENGTH_SHIFT));
            Code2.push_back(0x80000000u | D3DDECLUSAGE_TEXCOORD | (Register << D3DSP_DCL_USAGEINDEX_SHIFT));
            Code2.push_back(DestToken(Reg, 0xF, FALSE));
        }
    }

    if (Native && !CheckSlots())
        return FALSE;
    Code2.insert(Code2.end(), Body.begin(), Body.end());
    Code2.push_back(D3DSIO_END);

    /* Shader model 1 instruction tokens leave the length field zero */
    if (Native && Target.LegacyMajor == 1)
    {
        for (size_t At = 1; At < Code2.size() && Code2[At] != D3DSIO_END;)
        {
            UINT Token = Code2[At];

            if ((Token & D3DSI_OPCODE_MASK) == D3DSIO_COMMENT)
            {
                At += 1 + ((Token & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT);
                continue;
            }
            Code2[At] = Token & ~D3DSI_INSTLENGTH_MASK;
            At += 1 + ((Token & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT);
        }
    }

    /* Shader model 1 to 3 targets return the bare token stream */
    if (Native)
    {
        Chunk.resize(Code2.size() * sizeof(UINT));
        memcpy(Chunk.data(), Code2.data(), Chunk.size());
        return TRUE;
    }

    /* Header, then the sampler, constant, integer, boolean and runtime tables, then the code */
    std::vector<BYTE> Tables;
    USHORT Offsets[5];
    USHORT Counts[5] = { (USHORT)Ranges.size(), 0, 0, (USHORT)Samplers.size(), (USHORT)(RuntimeSlot != HC_NONE ? 1 : 0) };
    auto Put16 = [&](USHORT Value) {
        Tables.push_back((BYTE)Value);
        Tables.push_back((BYTE)(Value >> 8));
    };
    auto Put32 = [&](UINT Value) {
        Put16((USHORT)Value);
        Put16((USHORT)(Value >> 16));
    };

    Offsets[3] = (USHORT)(36 + Tables.size());
    for (UINT Index = 0; Index < Samplers.size(); Index++)
    {
        Tables.push_back((BYTE)Samplers[Index].first);
        Tables.push_back((BYTE)Samplers[Index].second);
        Tables.push_back((BYTE)Index);
        Tables.push_back(0);
    }
    Offsets[0] = (USHORT)(36 + Tables.size());
    for (auto& Range : Ranges)
    {
        Put16((USHORT)Range.first);
        Put16((USHORT)Range.second.first);
        Put16((USHORT)(Range.second.second - Range.second.first + 1));
        Put16((USHORT)RangeTarget[Range.first]);
        Put32(0);
    }
    Offsets[1] = (USHORT)(36 + Tables.size());
    Offsets[2] = (USHORT)(36 + Tables.size());
    Offsets[4] = (USHORT)(36 + Tables.size());
    if (RuntimeSlot != HC_NONE)
    {
        Put16(HC_L9_RUNTIME_POSITION);
        Put16((USHORT)RuntimeTarget);
    }

    UINT Start = 36 + (UINT)Tables.size();
    UINT CodeBytes = (UINT)Code2.size() * sizeof(UINT);
    /* The header names the 2_0 model even when the code uses the 2_x token */
    UINT Header[4] = { Start + CodeBytes, Version & ~0xFFu, CodeBytes, Start };

    Chunk.resize(Start + CodeBytes);
    memcpy(Chunk.data(), Header, sizeof(Header));
    for (UINT Table = 0; Table < 5; Table++)
    {
        memcpy(Chunk.data() + 16 + 4 * Table, &Counts[Table], sizeof(USHORT));
        memcpy(Chunk.data() + 18 + 4 * Table, &Offsets[Table], sizeof(USHORT));
    }
    if (!Tables.empty())
        memcpy(Chunk.data() + 36, Tables.data(), Tables.size());
    memcpy(Chunk.data() + Start, Code2.data(), CodeBytes);
    return TRUE;
}

/* The float op shader models 1 to 3 run an integer op as, HcIrMov when the value just carries over */
static BOOL
HcFloatOpOf(
    _In_ HC_IR_OP Op,
    _Out_ HC_IR_OP* Float,
    _Out_ BOOL* Unsigned)
{
    static const struct
    {
        HC_IR_OP Op;
        HC_IR_OP Float;
        BOOL Unsigned;
    } Ops[] = {
        { HcIrIAdd, HcIrAdd, FALSE }, { HcIrIMul, HcIrMul, FALSE }, { HcIrIMad, HcIrMad, FALSE },
        { HcIrINeg, HcIrNeg, FALSE }, { HcIrIMin, HcIrMin, FALSE }, { HcIrIMax, HcIrMax, FALSE },
        { HcIrUMin, HcIrMin, TRUE },  { HcIrUMax, HcIrMax, TRUE },  { HcIrIEq, HcIrEq, FALSE },
        { HcIrINe, HcIrNe, FALSE },   { HcIrILt, HcIrLt, FALSE },   { HcIrIGe, HcIrGe, FALSE },
        { HcIrULt, HcIrLt, TRUE },    { HcIrUGe, HcIrGe, TRUE },    { HcIrItoF, HcIrMov, FALSE },
        { HcIrUtoF, HcIrMov, TRUE },  { HcIrFtoI, HcIrRoundZ, FALSE }, { HcIrFtoU, HcIrRoundNi, FALSE },
        { HcIrUDiv, HcIrUDiv, TRUE },  { HcIrURem, HcIrURem, TRUE },
    };

    for (const auto& Entry : Ops)
    {
        if (Entry.Op == Op)
        {
            *Float = Entry.Float;
            *Unsigned = Entry.Unsigned;
            return TRUE;
        }
    }
    *Float = Op;
    *Unsigned = FALSE;
    return FALSE;
}

/* Unsigned division and remainder of integers held as floats; half a step keeps frc off the integer edges:
   a % b = round(frc((a + 0.5) / b) * b - 0.5) and a / b = round((a - a % b) / b) */
static VOID
HcFloatDivisions(
    _Inout_ HcIr& Ir)
{
    for (UINT Block = 0; Block < Ir.Blocks.size(); Block++)
    {
        for (size_t Position = 0; Position < Ir.Blocks[Block].Nodes.size(); Position++)
        {
            UINT Node = Ir.Blocks[Block].Nodes[Position];
            std::vector<UINT> Made;
            UINT Id;

            if (Ir.Nodes[Node].Kind != HcNodeInst)
                continue;
            Id = Ir.Nodes[Node].Inst;
            if (Ir.Insts[Id].Dead || (Ir.Insts[Id].Op != HcIrUDiv && Ir.Insts[Id].Op != HcIrURem))
                continue;

            auto Op = [&](HC_IR_OP Kind, UINT Left, UINT Right) -> UINT {
                UINT Inst = Ir.NewInst(Kind, 1);
                UINT Value = Ir.NewValue(HcValueInst);
                UINT Step = Ir.NewNode(HcNodeInst);

                Ir.Insts[Inst].Args = { Left };
                Ir.Insts[Inst].ArgWidth[0] = 1;
                Ir.Insts[Inst].ArgCount = 1;
                if (Right != HC_NONE)
                {
                    Ir.Insts[Inst].Args.push_back(Right);
                    Ir.Insts[Inst].ArgWidth[1] = 1;
                    Ir.Insts[Inst].ArgCount = 2;
                }
                Ir.Insts[Inst].Result[0] = Value;
                Ir.Insts[Inst].Site = Ir.Insts[Id].Site;
                Ir.Values[Value].Inst = Inst;
                Ir.Nodes[Step].Inst = Inst;
                Made.push_back(Step);
                return Value;
            };

            for (UINT Lane = 0; Lane < Ir.Insts[Id].Width; Lane++)
            {
                const HC_IR_INST Inst = Ir.Insts[Id];
                UINT Left = Inst.Args[Ir.ArgStart(Inst, 0) + (Inst.ArgWidth[0] == 1 ? 0 : Lane)];
                UINT Right = Inst.Args[Ir.ArgStart(Inst, 1) + (Inst.ArgWidth[1] == 1 ? 0 : Lane)];
                UINT Half = Op(HcIrAdd, Left, Ir.Float(0.5f));
                UINT Part = Op(HcIrMul, Op(HcIrFrc, Op(HcIrDiv, Half, Right), HC_NONE), Right);
                UINT Rest = Op(HcIrRoundNe, Op(HcIrAdd, Part, Ir.Float(-0.5f)), HC_NONE);
                UINT Result = Rest;

                if (Inst.Op == HcIrUDiv)
                    Result = Op(HcIrRoundNe, Op(HcIrDiv, Op(HcIrAdd, Left, Op(HcIrNeg, Rest, HC_NONE)), Right), HC_NONE);
                if (Inst.Result[Lane] != HC_NONE)
                    Ir.Replaced[Inst.Result[Lane]] = Result;
            }
            Ir.Insts[Id].Dead = TRUE;
            Ir.Blocks[Block].Nodes.insert(Ir.Blocks[Block].Nodes.begin() + Position, Made.begin(), Made.end());
            Position += Made.size();
        }
    }

    /* Readers take the new values directly */
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        for (UINT& Arg : Inst.Args)
            Arg = Ir.Resolve(Arg);
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Node.Condition = Ir.Resolve(Node.Condition);
        for (auto* List : { &Node.Phis, &Node.ExitPhis })
        {
            for (HC_IR_PHI& Phi : *List)
            {
                for (UINT& Input : Phi.Inputs)
                    Input = Ir.Resolve(Input);
            }
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        Write.Value = Ir.Resolve(Write.Value);
}

/* Shader models 1 to 3 have no integers: integer ops become float ops and the constants they read float values */
static VOID
HcFloatIntegers(
    _Inout_ HcIr& Ir)
{
    std::vector<BOOL> Integer(Ir.Values.size(), FALSE);
    BOOL Changed = TRUE;

    auto Mark = [&](UINT Value) {
        if (Value != HC_NONE && Value < Integer.size() && !Integer[Value])
        {
            Integer[Value] = TRUE;
            Changed = TRUE;
        }
    };
    auto IsInteger = [&](UINT Value) { return Value < Integer.size() && Integer[Ir.Resolve(Value)]; };

    /* Values that hold integers: results of integer ops and the moves, selects and phis that carry them */
    while (Changed)
    {
        Changed = FALSE;
        for (HC_IR_INST& Inst : Ir.Insts)
        {
            HC_IR_OP Float;
            BOOL Unsigned;
            BOOL Result = FALSE;

            if (Inst.Dead)
                continue;
            if (HcFloatOpOf(Inst.Op, &Float, &Unsigned))
                Result = Float != HcIrEq && Float != HcIrNe && Float != HcIrLt && Float != HcIrGe && Inst.Op != HcIrItoF &&
                         Inst.Op != HcIrUtoF;
            else if (Inst.Op == HcIrMov && !Inst.Args.empty())
                Result = IsInteger(Inst.Args[0]);
            else if (Inst.Op == HcIrMovc && Inst.Args.size() >= 3)
                Result = IsInteger(Inst.Args[1]) || IsInteger(Inst.Args[2]);
            for (UINT Lane = 0; Lane < 4 && Result; Lane++)
                Mark(Inst.Result[Lane]);

            /* and backwards: what integer ops read are integers, through moves and selects */
            if (HcFloatOpOf(Inst.Op, &Float, &Unsigned) && Inst.Op != HcIrFtoI && Inst.Op != HcIrFtoU)
            {
                for (UINT Arg : Inst.Args)
                {
                    if (!Ir.IsConst(Arg))
                        Mark(Ir.Resolve(Arg));
                }
            }
            else if ((Inst.Op == HcIrMov || Inst.Op == HcIrMovc) && Inst.Result[0] != HC_NONE && IsInteger(Inst.Result[0]))
            {
                for (UINT Index = Inst.Op == HcIrMovc ? 1 : 0; Index < Inst.Args.size(); Index++)
                {
                    if (!Ir.IsConst(Inst.Args[Index]))
                        Mark(Ir.Resolve(Inst.Args[Index]));
                }
            }
        }
        for (HC_IR_NODE& Node : Ir.Nodes)
        {
            for (auto* List : { &Node.Phis, &Node.ExitPhis })
            {
                for (HC_IR_PHI& Phi : *List)
                {
                    for (UINT Input : Phi.Inputs)
                    {
                        if (IsInteger(Input))
                            Mark(Phi.Result);
                    }
                    for (UINT Input : Phi.Inputs)
                    {
                        if (IsInteger(Phi.Result) && !Ir.IsConst(Input))
                            Mark(Ir.Resolve(Input));
                    }
                }
            }
        }
    }

    auto Convert = [&](UINT& Arg, BOOL Unsigned) {
        UINT Bits;

        if (!Ir.IsConst(Arg))
            return;
        Bits = Ir.ConstBits(Arg);
        Arg = Ir.Float(Unsigned ? (float)Bits : (float)(INT)Bits);
    };

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        HC_IR_OP Float;
        BOOL Unsigned;

        if (Inst.Dead)
            continue;
        if (HcFloatOpOf(Inst.Op, &Float, &Unsigned))
        {
            /* Float to integer conversions read floats; everything else reads integers */
            if (Inst.Op != HcIrFtoI && Inst.Op != HcIrFtoU)
            {
                for (UINT& Arg : Inst.Args)
                    Convert(Arg, Unsigned);
            }
            Inst.Op = Float;
        }
        else if (Inst.Op == HcIrMov && Inst.Result[0] != HC_NONE && IsInteger(Inst.Result[0]))
        {
            for (UINT& Arg : Inst.Args)
                Convert(Arg, FALSE);
        }
        else if (Inst.Op == HcIrMovc && Inst.Result[0] != HC_NONE && IsInteger(Inst.Result[0]))
        {
            for (UINT Index = 1; Index < Inst.Args.size(); Index++)
                Convert(Inst.Args[Index], FALSE);
        }
        else if (Inst.Op == HcIrAnd && Inst.Result[0] != HC_NONE && IsInteger(Inst.Result[0]))
        {
            /* A bool made an integer: the mask picks the number, which is a float now */
            for (UINT& Arg : Inst.Args)
                Convert(Arg, FALSE);
        }
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        for (auto* List : { &Node.Phis, &Node.ExitPhis })
        {
            for (HC_IR_PHI& Phi : *List)
            {
                if (!IsInteger(Phi.Result))
                    continue;
                for (UINT& Input : Phi.Inputs)
                    Convert(Input, FALSE);
            }
        }
    }

    HcFloatDivisions(Ir);
}

/* Vertex shaders add the runtime half pixel offset scaled by w to the position */
static UINT
HcAddPositionOffset(
    _Inout_ HcProgram& Program,
    _Inout_ HcIr& Ir,
    _Inout_ HC_BUFFER* Runtime)
{
    UINT Buffer = (UINT)Program.Buffers.size();
    UINT Position = HC_NONE;
    UINT W = HC_NONE;

    for (UINT Index = 0; Index < Ir.Outputs.size(); Index++)
    {
        if (Ir.Outputs[Index].SystemValue == D3D_NAME_POSITION)
            Position = Index;
    }
    if (Position == HC_NONE)
        return HC_NONE;

    for (const HC_IR_OUTPUT& Write : Ir.Writes)
    {
        if (Write.Element == Position && Write.Component == 3)
            W = Write.Value;
    }

    for (HC_IR_OUTPUT& Write : Ir.Writes)
    {
        UINT Offset;
        UINT Scaled;

        if (Write.Element != Position || Write.Component > 1)
            continue;

        Offset = Ir.NewValue(HcValueBuffer);
        Ir.Values[Offset].Element = Buffer;
        Ir.Values[Offset].Offset = Write.Component * 4;

        auto Op = [&](HC_IR_OP Kind, UINT Left, UINT Right) -> UINT {
            UINT Id = Ir.NewInst(Kind, 1);
            UINT Value = Ir.NewValue(HcValueInst);
            UINT Node = Ir.NewNode(HcNodeInst);

            Ir.Insts[Id].Args = { Left, Right };
            Ir.Insts[Id].ArgCount = 2;
            Ir.Insts[Id].ArgWidth[0] = Ir.Insts[Id].ArgWidth[1] = 1;
            Ir.Insts[Id].Result[0] = Value;
            Ir.Values[Value].Inst = Id;
            Ir.Nodes[Node].Inst = Id;
            Ir.Append(Ir.Entry, Node);
            return Value;
        };

        Scaled = Offset;
        if (W == HC_NONE || !Ir.IsConst(W) || Ir.ConstBits(W) != HC_L9_FLOAT_ONE)
            Scaled = Op(HcIrMul, W == HC_NONE ? Ir.Float(0.0f) : W, Offset);
        Write.Value = Op(HcIrAdd, Write.Value, Scaled);
    }

    /* A stand in buffer gets a slot like any other and becomes the runtime constant */
    Runtime->Name = "$Level9";
    Runtime->Size = 16;
    Runtime->Order = Buffer;
    Program.Buffers.push_back(Runtime);
    return Buffer;
}

BOOL
HcBuildLevel9(
    _Inout_ HcProgram& Program,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ std::vector<BYTE>& Chunk)
{
    HcDiagnostics Quiet;
    HcIr Ir;
    HC_SHADER_CODE Code;
    HC_BUFFER Stand;
    UINT Runtime = HC_NONE;
    UINT RuntimeSlot = HC_NONE;
    BOOL Ok;

    Chunk.clear();
    if (!HcLowerProgram(Program, Entry, Target, Quiet, Ir) || Quiet.GetRealErrorCount() != 0)
        return FALSE;

    if (Target.Stage == 'v' && Target.LegacyMajor == 0)
        Runtime = HcAddPositionOffset(Program, Ir, &Stand);
    if (Target.LegacyMajor != 0)
        HcFloatIntegers(Ir);

    HcOptimize(Ir, Target);
    Ok = HcGenerateCode(Program, Ir, Entry, Target, Quiet, Code);
    if (Runtime != HC_NONE)
    {
        if (Ok && Runtime < Code.BufferSlot.size())
            RuntimeSlot = Code.BufferSlot[Runtime];
        Program.Buffers.pop_back();
    }
    if (!Ok)
        return FALSE;

    HcLegacyTranslator Translator(Program, Ir, Code, Target, RuntimeSlot, Diag);
    return Translator.Run(Chunk);
}
