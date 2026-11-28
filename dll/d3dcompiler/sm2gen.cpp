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
};

class HcLegacyTranslator
{
public:
    HcLegacyTranslator(
        _In_ const HcIr& Ir,
        _In_ const HC_SHADER_CODE& Code,
        _In_ const HC_TARGET& Target,
        _In_ UINT RuntimeSlot,
        _Inout_ HcDiagnostics& Diag)
        : Ir(Ir), Code(Code), Target(Target), RuntimeSlot(RuntimeSlot), Diag(Diag)
    {
    }

    BOOL Run(_Out_ std::vector<BYTE>& Chunk);

private:
    BOOL Scan(VOID);
    VOID MapRegisters(VOID);
    BOOL Translate(_In_ const HC_SM4_INSTRUCTION& Inst, _In_ UINT Position);
    BOOL Source(_In_ const HC_SM4_OPERAND& Operand, _In_ UINT Mask, _In_ BOOL Replicate, _Out_ HC_L9_REG* Reg);
    BOOL Dest(_In_ const HC_SM4_OPERAND& Operand, _Out_ HC_L9_REG* Reg, _Out_ UINT* Mask);
    UINT Literal(_In_reads_(4) const UINT* Bits, _In_ UINT Mask, _Out_writes_(4) UCHAR* Swizzle);
    UINT Scratch(VOID) { return ScratchNext++; }
    VOID Emit(_In_ UINT Opcode, _In_ const HC_L9_REG& Dst, _In_ UINT Mask, _In_ BOOL Saturate,
              _In_reads_(Count) const HC_L9_REG* Sources, _In_ UINT Count);
    VOID LimitConstants(_Inout_updates_(Count) HC_L9_REG* Sources, _In_ UINT Count, _In_ const HC_L9_REG& Dst,
                        _In_ UINT Mask);
    BOOL Unsupported(_In_z_ PCSTR What);

    static UINT DestToken(_In_ const HC_L9_REG& Reg, _In_ UINT Mask, _In_ BOOL Saturate);
    static UINT SourceToken(_In_ const HC_L9_REG& Reg);

    const HcIr& Ir;
    const HC_SHADER_CODE& Code;
    const HC_TARGET& Target;
    UINT RuntimeSlot;
    HcDiagnostics& Diag;
    BOOL Pixel = FALSE;

    std::vector<HC_SM4_INSTRUCTION> Program;
    /* Constant buffer slot to its first and last register read */
    std::map<UINT, std::pair<UINT, UINT>> Ranges;
    std::map<UINT, UINT> RangeTarget;
    UINT RuntimeTarget = HC_NONE;
    UINT DefBase = 0;
    std::vector<std::array<UINT, 4>> DefValues;
    /* Texture and sampler pairs in order of first use */
    std::vector<std::pair<UINT, UINT>> Samplers;
    std::map<UINT, UINT> SamplerDimension;
    /* Pixel shader inputs as texture coordinate registers, outputs kept in temps until the end */
    std::map<UINT, UINT> InputMap;
    std::map<UINT, UINT> InputMask;
    std::map<UINT, HC_L9_REG> OutputMap;
    std::map<UINT, UINT> OutputTemp;
    std::map<UINT, UINT> OutputMask;
    std::set<UINT> InputsRead;
    UINT ScratchNext = 0;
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
    Body.push_back(Opcode | ((Count + 1) << D3DSI_INSTLENGTH_SHIFT));
    Body.push_back(DestToken(Dst, Mask, Saturate));
    for (UINT Index = 0; Index < Count; Index++)
        Body.push_back(SourceToken(Sources[Index]));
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

    for (UINT Def = 0; Def < DefValues.size(); Def++)
    {
        UCHAR Found[4] = { 0, 1, 2, 3 };
        BOOL All = TRUE;

        for (UINT Lane = 0; Lane < 4 && All; Lane++)
        {
            BOOL Here = FALSE;

            if (!(Mask & (1u << Lane)))
                continue;
            for (UINT Slot = 0; Slot < 4 && !Here; Slot++)
            {
                if (DefValues[Def][Slot] == Bits[Lane])
                {
                    Found[Lane] = (UCHAR)Slot;
                    Here = TRUE;
                }
            }
            All = Here;
        }

        if (All)
        {
            memcpy(Swizzle, Found, sizeof(Found));
            return DefBase + Def;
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
            if (Pixel)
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
                return Unsupported("relative constant buffer addressing");
            Reg->File = HC_L9_CONST;
            if (Slot == RuntimeSlot)
                Reg->Index = RuntimeTarget;
            else
                Reg->Index = RangeTarget[Slot] + Register - Ranges[Slot].first;
            memcpy(Swizzle, Operand.Swizzle, sizeof(Swizzle));
            break;
        }
        default:
            return Unsupported("this operand");
    }

    /* A single read lane is replicated, otherwise unread lanes keep their own position */
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if ((Mask & (1u << Lane)) && First == HC_NONE)
            First = Swizzle[Lane];
    }
    Single = (Mask & (Mask - 1)) == 0 || Replicate;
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

            if (Pixel)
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
        default:
            return Unsupported("this destination");
    }
}

/* Vertex shaders read one constant register per instruction; others move to the destination first */
VOID
HcLegacyTranslator::LimitConstants(
    _Inout_updates_(Count) HC_L9_REG* Sources,
    _In_ UINT Count,
    _In_ const HC_L9_REG& Dst,
    _In_ UINT Mask)
{
    UINT Keep = HC_NONE;

    if (Pixel)
        return;

    for (UINT Index = Count; Index-- > 0;)
    {
        HC_L9_REG Moved;
        UINT Temp;
        BOOL DestFree = Dst.File == HC_L9_TEMP;

        if (Sources[Index].File != HC_L9_CONST)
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

        Temp = DestFree ? Dst.Index : Scratch();
        Moved = Sources[Index];
        Moved.Negate = FALSE;
        Moved.Absolute = FALSE;
        {
            HC_L9_REG Into;

            Into.Index = Temp;
            Emit(D3DSIO_MOV, Into, DestFree ? Mask : 0xF, FALSE, &Moved, 1);
        }
        Sources[Index].File = HC_L9_TEMP;
        Sources[Index].Index = Temp;
        if (!DestFree)
        {
            for (UINT Lane = 0; Lane < 4; Lane++)
                Sources[Index].Swizzle[Lane] = (UCHAR)Lane;
        }
    }
}

BOOL
HcLegacyTranslator::Translate(
    _In_ const HC_SM4_INSTRUCTION& Inst,
    _In_ UINT Position)
{
    HC_L9_REG Dst;
    HC_L9_REG Sources[3];
    UINT Mask = 0;
    UINT Opcode;
    UINT Count;

    (VOID)Position;

    switch (Inst.Opcode)
    {
        case D3D10_SB_OPCODE_RET:
            return TRUE;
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
        case D3D10_SB_OPCODE_SAMPLE:
        {
            UINT Texture = (UINT)Inst.Operand[2].Index[0].Value;
            UINT Sampler = (UINT)Inst.Operand[3].Index[0].Value;
            UINT Target2 = HC_NONE;
            HC_L9_REG Read[2];

            if (!Pixel)
                return Unsupported("sampling in a vertex shader");
            for (UINT Index = 0; Index < Samplers.size(); Index++)
            {
                if (Samplers[Index].first == Texture && Samplers[Index].second == Sampler)
                    Target2 = Index;
            }
            if (Target2 == HC_NONE)
                return FALSE;
            if (!Dest(Inst.Operand[0], &Dst, &Mask) || !Source(Inst.Operand[1], 0x3, FALSE, &Read[0]))
                return FALSE;
            if (Mask != 0xF || Read[0].File == HC_L9_CONST || Read[0].Negate || Read[0].Absolute ||
                Read[0].Swizzle[0] != 0 || Read[0].Swizzle[1] != 1)
            {
                return Unsupported("this sample form");
            }
            for (UINT Lane = 0; Lane < 4; Lane++)
                Read[0].Swizzle[Lane] = (UCHAR)Lane;
            Read[1].File = HC_L9_SAMPLER;
            Read[1].Index = Target2;
            Emit(D3DSIO_TEX, Dst, Mask, FALSE, Read, 2);
            return TRUE;
        }
        default:
            return Unsupported("this instruction");
    }

    if (!Dest(Inst.Operand[0], &Dst, &Mask))
        return FALSE;

    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT ReadMask = Mask;

        if (Opcode == D3DSIO_DP3)
            ReadMask = 0x7;
        else if (Opcode == D3DSIO_DP4)
            ReadMask = 0xF;

        if (!Source(Inst.Operand[1 + Index], ReadMask, FALSE, &Sources[Index]))
            return FALSE;
        if (Opcode == D3DSIO_DP3)
            Sources[Index].Swizzle[3] = 3;
    }

    if (Inst.Saturate && !Pixel)
        return Unsupported("saturate in a vertex shader");

    /* Scalar operations take one replicated component per instruction */
    if (Opcode == D3DSIO_RSQ || Opcode == D3DSIO_EXP || Opcode == D3DSIO_LOG)
    {
        UINT Done = 0;

        for (UINT Lane = 0; Lane < 4; Lane++)
        {
            UINT Group = 0;
            HC_L9_REG One = Sources[0];

            if (!(Mask & (1u << Lane)) || (Done & (1u << Lane)))
                continue;
            for (UINT Other = Lane; Other < 4; Other++)
            {
                if ((Mask & (1u << Other)) && Sources[0].Swizzle[Other] == Sources[0].Swizzle[Lane])
                    Group |= 1u << Other;
            }
            for (UINT Copy = 0; Copy < 4; Copy++)
                One.Swizzle[Copy] = Sources[0].Swizzle[Lane];
            Emit(Opcode, Dst, Group, Inst.Saturate, &One, 1);
            Done |= Group;
        }
        return TRUE;
    }

    LimitConstants(Sources, Count, Dst, Mask);
    Emit(Opcode, Dst, Mask, Inst.Saturate, Sources, Count);
    return TRUE;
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
        if (Inst.Opcode == D3D10_SB_OPCODE_SAMPLE)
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

                if (Slot == RuntimeSlot)
                    continue;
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
    std::vector<UINT> LastRead(Code.TempCount + 1, 0);
    std::map<UINT, UINT> FirstWrite;

    if (RuntimeSlot != HC_NONE)
        RuntimeTarget = Next++;
    for (auto& Range : Ranges)
    {
        RangeTarget[Range.first] = Next;
        Next += Range.second.second - Range.second.first + 1;
    }
    DefBase = Next;

    if (Pixel)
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
    ScratchNext = Code.TempCount;
    if (!Pixel)
        return;

    for (UINT Position = 0; Position < Program.size(); Position++)
    {
        const HC_SM4_INSTRUCTION& Inst = Program[Position];

        for (UINT Index = 0; Index < Inst.OperandCount; Index++)
        {
            const HC_SM4_OPERAND& Operand = Inst.Operand[Index];
            UINT Register = (UINT)Operand.Index[0].Value;

            if (Operand.Type == D3D10_SB_OPERAND_TYPE_TEMP && Register < LastRead.size())
                LastRead[Register] = Position;
            if (Index == 0 && Operand.Type == D3D10_SB_OPERAND_TYPE_OUTPUT)
            {
                if (!FirstWrite.count(Register))
                    FirstWrite[Register] = Position;
                OutputMask[Register] |= Operand.Mask;
            }
        }
    }

    std::set<UINT> Taken;
    for (auto& Write : FirstWrite)
    {
        UINT Temp = 0;

        while (Taken.count(Temp) || (Temp < Code.TempCount && LastRead[Temp] > Write.second))
            Temp++;
        Taken.insert(Temp);
        OutputTemp[Write.first] = Temp;
        ScratchNext = std::max(ScratchNext, Temp + 1);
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
    MapRegisters();

    for (UINT Position = 0; Position < Program.size(); Position++)
    {
        if (!Translate(Program[Position], Position))
            return FALSE;
    }

    /* Pixel outputs leave their temps through a plain move */
    for (auto& Output : OutputTemp)
    {
        HC_L9_REG Dst;
        HC_L9_REG Value;

        Dst.File = HC_L9_COLOROUT;
        Dst.Index = Output.first;
        Value.Index = Output.second;
        Emit(D3DSIO_MOV, Dst, OutputMask[Output.first], FALSE, &Value, 1);
    }

    Version = (Pixel ? 0xFFFF0000u : 0xFFFE0000u) | 0x200 | (Target.LegacyMinor >= 3 ? 1 : 0);
    Code2.push_back(Version);

    for (UINT Def = 0; Def < DefValues.size(); Def++)
    {
        HC_L9_REG Reg;

        Reg.File = HC_L9_CONST;
        Reg.Index = DefBase + Def;
        Code2.push_back(D3DSIO_DEF | (5 << D3DSI_INSTLENGTH_SHIFT));
        Code2.push_back(DestToken(Reg, 0xF, FALSE));
        Code2.insert(Code2.end(), DefValues[Def].begin(), DefValues[Def].end());
    }

    if (Pixel)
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

    Code2.insert(Code2.end(), Body.begin(), Body.end());
    Code2.push_back(D3DSIO_END);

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
    UINT Header[4] = { Start + CodeBytes, Version, CodeBytes, Start };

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
            Scaled = Op(HcIrMul, Offset, W == HC_NONE ? Ir.Float(0.0f) : W);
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

    if (Target.Stage == 'v')
        Runtime = HcAddPositionOffset(Program, Ir, &Stand);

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

    HcLegacyTranslator Translator(Ir, Code, Target, RuntimeSlot, Diag);
    return Translator.Run(Chunk);
}
