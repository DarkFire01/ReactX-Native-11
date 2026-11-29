/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Register allocation and SM4/SM5 token emission
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "gen.hpp"

#include "sm4code.hpp"
#include <array>
#include <functional>
#include <map>

/* oStencilRef, newer than the SDK header this builds with */
#define HC_OPERAND_STENCIL_REF ((D3D10_SB_OPERAND_TYPE)41)

/* Linear instruction kinds before registers are known */
enum HC_VKIND
{
    HcVOp,
    HcVMove,
    HcVIf,
    HcVElse,
    HcVEndIf,
    HcVLoop,
    HcVEndLoop,
    HcVSwitch,
    HcVCase,
    HcVDefault,
    HcVEndSwitch,
    HcVBreak,
    HcVBreakC,
    HcVContinue,
    HcVContinueC,
    HcVOutput,
    HcVRet,
    /* An interface call, and each class body that runs in its place, emitted after the program */
    HcVCall,
    HcVBody,
    HcVBodyEnd,
    HcVCallEnd,
};

struct HC_VINST
{
    HC_VKIND Kind = HcVOp;
    UINT Inst = HC_NONE;
    std::vector<UINT> Dest;
    std::vector<UINT> Src;
    BOOL OnZero = FALSE;
    /* Debug position, an index into HcIr::Sites */
    UINT Site = HC_NONE;
};

/* Extended operand modifier bit marking an index that may differ between lanes (shader model 5.1) */
#define HC_OPERAND_NON_UNIFORM 0x00020000u

/* Where one scalar lives */
struct HC_LOC
{
    D3D10_SB_OPERAND_TYPE File = D3D10_SB_OPERAND_TYPE_IMMEDIATE32;
    UINT Index = 0;
    UINT Register = 0;
    UINT Component = 0;
    UINT Bits = 0;
    /* Dynamic constant buffer reads keep the index value and the base register */
    BOOL Relative = FALSE;
    /* Per vertex inputs of geometry and patch stages */
    UINT Vertex = HC_NONE;
    /* Control points picked at run time: the temp value holding the point number */
    UINT PointIndex = HC_NONE;
    /* Shader model 5.1 constant buffers: the range id */
    UINT Range = 0;
};

/* The last register of a resource's range; unbounded ranges end at the largest value */
static UINT
HcLastSlot(
    _In_ const HC_IR_RESOURCE& Resource)
{
    return Resource.Unbounded ? 0xFFFFFFFFu : Resource.Slot + Resource.Count - 1;
}

/* Operand token builders */

static UINT
HcOperandToken(
    _In_ D3D10_SB_OPERAND_TYPE Type,
    _In_ UINT Dimension)
{
    return ENCODE_D3D10_SB_OPERAND_TYPE(Type) | ENCODE_D3D10_SB_OPERAND_INDEX_DIMENSION((D3D10_SB_OPERAND_INDEX_DIMENSION)Dimension);
}

class HcCodegen
{
public:
    HcCodegen(_Inout_ HcProgram& Prog, _Inout_ HcIr& Code, _In_ HC_FUNCTION* Function, _In_ const HC_TARGET& Tgt,
              _Inout_ HcDiagnostics& Diagnostics, _Out_ HC_SHADER_CODE& Result)
        : Program(Prog), Ir(Code), EntryPoint(Function), Target(Tgt), Diag(Diagnostics), Out(Result)
    {
    }

    BOOL Run(VOID);

private:
    VOID FoldModifiers(VOID);
    BOOL SwapOperands(_In_ const HC_IR_INST& Inst, _In_ const std::vector<UINT>& Lanes);
    VOID NegatedMads(VOID);
    VOID WidenOutputs(VOID);
    VOID NarrowResults(VOID);
    BOOL AssignSlots(VOID);
    VOID PackSignature(_Inout_ std::vector<HC_IR_ELEMENT>& Elements, _In_ BOOL PerRegister, _In_ BOOL Targets);
    BOOL Schedule(_In_ UINT Block);
    VOID PlaceOutputs(_In_ UINT Before);
    VOID Linearize(_In_ UINT Block);
    VOID LinearizeNodes(_In_ UINT Block);
    VOID EmitPhiMoves(_In_ const std::vector<HC_IR_PHI>& Phis, _In_ UINT Input);
    VOID LoopEdgeMoves(_In_ UINT LoopNode, _In_ UINT Edge, _In_ BOOL Exit);
    VOID MarkSites(_In_ size_t First, _In_ UINT Site);
    UINT NewTemp(VOID);
    VOID GatherOperands(_In_ UINT Inst, _In_ BOOL LaneOp);
    UINT SourceKey(_In_ UINT Value);
    UINT LocalIndex(_In_ UINT Index);
    UINT LocalPoint(_In_ UINT Value);
    BOOL Allocatable(_In_ UINT Value);
    VOID Allocate(VOID);
    HC_LOC Where(_In_ UINT Value);

    /* Token emission */
    VOID Emit(_In_ UINT First, _In_ UINT Last);
    VOID EmitInterfaceDeclarations(VOID);
    VOID ThisOperand(_In_ UINT Slot, _In_ UINT Component, _In_ UINT Index);
    VOID Begin(_In_ UINT Opcode);
    VOID End(VOID);
    VOID DestRegister(_In_ const HC_LOC& Location, _In_ UINT Mask);
    /* The register part of a relative index, as one selected component */
    VOID RelativeIndex(_In_ UINT Value);
    VOID DestNull(VOID);
    VOID Source(_In_ const std::vector<UINT>& Values, _In_ const std::vector<UINT>& DestComponents, _In_ UCHAR Modifier,
                _In_ BOOL ScalarSelect);
    VOID SourceScalar(_In_ UINT Value);
    VOID ImmediateScalar(_In_ UINT Bits);
    VOID ResourceOperand(_In_ D3D10_SB_OPERAND_TYPE Type, _In_opt_ const HC_IR_RESOURCE* Info, _In_opt_ const UCHAR* Swizzle,
                         _In_ UINT Index = HC_NONE, _In_ BOOL NonUniform = FALSE);
    VOID BindingOperand(_In_ D3D10_SB_OPERAND_TYPE Type, _In_opt_ const HC_IR_RESOURCE* Info, _In_ UINT Selection, _In_ UINT Index,
                        _In_ BOOL NonUniform);
    VOID RangeDeclaration(_In_ D3D10_SB_OPERAND_TYPE Type, _In_ UINT Range, _In_ UINT Slot, _In_ UINT Last, _In_ UINT Components);
    VOID EmitOp(_In_ UINT Inst);
    VOID EmitLaneOp(_In_ UINT Inst, _In_ UINT Opcode);
    VOID EmitDouble(_In_ UINT Inst);
    VOID DoubleSource(_In_ const UINT* Slots, _In_ UCHAR Modifier);
    BOOL PairedInPlace(_In_ const UINT* Lanes, _In_ UINT Count);
    VOID EmitMove(_In_ const std::vector<UINT>& Dest, _In_ const std::vector<UINT>& Src);
    VOID EmitDeclarations(VOID);
    VOID CountStat(_In_ UINT Opcode);

    HcProgram& Program;
    HcIr& Ir;
    HC_FUNCTION* EntryPoint;
    const HC_TARGET& Target;
    HcDiagnostics& Diag;
    HC_SHADER_CODE& Out;

    std::vector<HC_VINST> Code;
    std::vector<UINT> Group;
    std::vector<std::vector<UINT>> Groups;
    std::vector<HC_LOC> Location;
    std::vector<BOOL> Placed;
    std::vector<UINT> Uses;
    std::vector<std::pair<UINT, UINT>> LoopRanges;
    std::vector<UINT> Body;
    std::vector<UINT> Instruction;
    std::vector<UINT> Stack;
    UINT Temps = 0;
    BOOL Sm5 = FALSE;
    /* Shader model 5.1 names bindings by range id and register space */
    BOOL Sm51 = FALSE;
    /* Outputs and writes of the phase being generated; hull shaders swap in the patch constants */
    std::vector<HC_IR_ELEMENT>* OutList = nullptr;
    std::vector<HC_IR_OUTPUT>* WriteList = nullptr;
    /* Components each phase reads, for its declarations */
    std::vector<UINT> PhaseInputs;
    std::vector<UINT> PhasePatch;
    std::vector<UINT> PhaseControl;
    std::vector<std::map<std::vector<UINT>, std::vector<UINT>>> GatherScopes;
    std::vector<UINT> IrUses;
    std::set<std::string> PhaseSpecials;
    /* Keys of relative control point reads and their copies indexed by a temp */
    std::map<std::pair<UINT, UINT>, UINT> PointKeys;
    std::map<std::pair<UINT, UINT>, UINT> PointCopies;
    /* Hull shader phases: the phase being made, its output masks and the temps holding instance indices */
    const HC_IR_PHASE* Phase = nullptr;
    std::vector<UINT> PhaseOutputs;
    std::vector<UINT> WriteIndex;
    std::vector<HC_IR_OUTPUT> PhaseWrites;
    VOID BuildGroups(VOID);
    VOID BuildPhase(_In_ UINT EntryBlock);
    BOOL PassThrough(VOID);
    VOID EmitGlobalDeclarations(VOID);
    VOID EmitPatchDeclarations(VOID);
    std::vector<std::vector<UINT>> LoopBreakNodes;
    /* Groups whose lanes are double halves, low then high, that must start at x or z */
    std::set<UINT> Paired;
    /* Function bodies met while emitting, as their id and range of linear code */
    std::vector<std::array<UINT, 3>> Deferred;
    /* A scheduled block: each output element goes after this many of its nodes */
    UINT ScheduledBlock = HC_NONE;
    std::vector<std::pair<UINT, UINT>> OutputSlots;
    size_t NextOutputSlot = 0;
    /* Position in the linear code of the last write to each temp component emitted so far */
    std::vector<UINT> TempWrites;
    VOID NoteWrites(_In_ UINT Position);
};

static UINT
HcOpcodeOf(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrMov:
        case HcIrNeg:
        case HcIrAbs:
        case HcIrSat:
            return D3D10_SB_OPCODE_MOV;
        case HcIrAdd:
            return D3D10_SB_OPCODE_ADD;
        case HcIrMul:
            return D3D10_SB_OPCODE_MUL;
        case HcIrMad:
            return D3D10_SB_OPCODE_MAD;
        case HcIrDiv:
            return D3D10_SB_OPCODE_DIV;
        case HcIrMin:
            return D3D10_SB_OPCODE_MIN;
        case HcIrMax:
            return D3D10_SB_OPCODE_MAX;
        case HcIrFrc:
            return D3D10_SB_OPCODE_FRC;
        case HcIrRoundNi:
            return D3D10_SB_OPCODE_ROUND_NI;
        case HcIrRoundPi:
            return D3D10_SB_OPCODE_ROUND_PI;
        case HcIrRoundNe:
            return D3D10_SB_OPCODE_ROUND_NE;
        case HcIrRoundZ:
            return D3D10_SB_OPCODE_ROUND_Z;
        case HcIrSqrt:
            return D3D10_SB_OPCODE_SQRT;
        case HcIrRsq:
            return D3D10_SB_OPCODE_RSQ;
        case HcIrRcp:
            return D3D11_SB_OPCODE_RCP;
        case HcIrExp:
            return D3D10_SB_OPCODE_EXP;
        case HcIrLog:
            return D3D10_SB_OPCODE_LOG;
        case HcIrSin:
        case HcIrCos:
            return D3D10_SB_OPCODE_SINCOS;
        case HcIrDerivRtx:
            return D3D10_SB_OPCODE_DERIV_RTX;
        case HcIrDerivRty:
            return D3D10_SB_OPCODE_DERIV_RTY;
        case HcIrDerivRtxCoarse:
            return D3D11_SB_OPCODE_DERIV_RTX_COARSE;
        case HcIrDerivRtyCoarse:
            return D3D11_SB_OPCODE_DERIV_RTY_COARSE;
        case HcIrDerivRtxFine:
            return D3D11_SB_OPCODE_DERIV_RTX_FINE;
        case HcIrDerivRtyFine:
            return D3D11_SB_OPCODE_DERIV_RTY_FINE;
        case HcIrEq:
            return D3D10_SB_OPCODE_EQ;
        case HcIrNe:
            return D3D10_SB_OPCODE_NE;
        case HcIrLt:
            return D3D10_SB_OPCODE_LT;
        case HcIrGe:
            return D3D10_SB_OPCODE_GE;
        case HcIrIAdd:
        case HcIrINeg:
            return Op == HcIrINeg ? D3D10_SB_OPCODE_INEG : D3D10_SB_OPCODE_IADD;
        case HcIrIMul:
            return D3D10_SB_OPCODE_IMUL;
        case HcIrIMad:
            return D3D10_SB_OPCODE_IMAD;
        case HcIrIMin:
            return D3D10_SB_OPCODE_IMIN;
        case HcIrIMax:
            return D3D10_SB_OPCODE_IMAX;
        case HcIrUMin:
            return D3D10_SB_OPCODE_UMIN;
        case HcIrUMax:
            return D3D10_SB_OPCODE_UMAX;
        case HcIrUDiv:
        case HcIrURem:
            return D3D10_SB_OPCODE_UDIV;
        case HcIrIShl:
            return D3D10_SB_OPCODE_ISHL;
        case HcIrIShr:
            return D3D10_SB_OPCODE_ISHR;
        case HcIrUShr:
            return D3D10_SB_OPCODE_USHR;
        case HcIrAnd:
            return D3D10_SB_OPCODE_AND;
        case HcIrOr:
            return D3D10_SB_OPCODE_OR;
        case HcIrXor:
            return D3D10_SB_OPCODE_XOR;
        case HcIrNot:
            return D3D10_SB_OPCODE_NOT;
        case HcIrIEq:
            return D3D10_SB_OPCODE_IEQ;
        case HcIrINe:
            return D3D10_SB_OPCODE_INE;
        case HcIrILt:
            return D3D10_SB_OPCODE_ILT;
        case HcIrIGe:
            return D3D10_SB_OPCODE_IGE;
        case HcIrULt:
            return D3D10_SB_OPCODE_ULT;
        case HcIrUGe:
            return D3D10_SB_OPCODE_UGE;
        case HcIrFtoI:
            return D3D10_SB_OPCODE_FTOI;
        case HcIrFtoU:
            return D3D10_SB_OPCODE_FTOU;
        case HcIrItoF:
            return D3D10_SB_OPCODE_ITOF;
        case HcIrUtoF:
            return D3D10_SB_OPCODE_UTOF;
        case HcIrF32ToF16:
            return D3D11_SB_OPCODE_F32TOF16;
        case HcIrF16ToF32:
            return D3D11_SB_OPCODE_F16TOF32;
        case HcIrCountBits:
            return D3D11_SB_OPCODE_COUNTBITS;
        case HcIrFirstBitHi:
            return D3D11_SB_OPCODE_FIRSTBIT_HI;
        case HcIrFirstBitShi:
            return D3D11_SB_OPCODE_FIRSTBIT_SHI;
        case HcIrFirstBitLo:
            return D3D11_SB_OPCODE_FIRSTBIT_LO;
        case HcIrBfRev:
            return D3D11_SB_OPCODE_BFREV;
        case HcIrBfi:
            return D3D11_SB_OPCODE_BFI;
        case HcIrUbfe:
            return D3D11_SB_OPCODE_UBFE;
        case HcIrIbfe:
            return D3D11_SB_OPCODE_IBFE;
        case HcIrMsad:
            return D3D11_1_SB_OPCODE_MSAD;
        case HcIrMovc:
            return D3D10_SB_OPCODE_MOVC;
        default:
            return D3D10_SB_OPCODE_NOP;
    }
}

/* Float ops whose sources take neg and abs modifiers */
/* Counts a read of Value, and of the index of a control point picked at run time */
static VOID
HcCountUse(
    _In_ const HcIr& Ir,
    _Inout_ std::vector<UINT>& Count,
    _In_ UINT Value,
    _In_ UINT Step)
{
    Count[Value] += Step;
    if (Ir.Values[Value].Index != HC_NONE)
        Count[Ir.Values[Value].Index] += Step;
}

static BOOL
HcTakesFloatModifiers(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrMov:
        case HcIrAdd:
        case HcIrMul:
        case HcIrMad:
        case HcIrDiv:
        case HcIrMin:
        case HcIrMax:
        case HcIrSat:
        case HcIrFrc:
        case HcIrRoundNi:
        case HcIrRoundPi:
        case HcIrRoundNe:
        case HcIrRoundZ:
        case HcIrSqrt:
        case HcIrRsq:
        case HcIrRcp:
        case HcIrExp:
        case HcIrLog:
        case HcIrSin:
        case HcIrCos:
        case HcIrDerivRtx:
        case HcIrDerivRty:
        case HcIrEq:
        case HcIrNe:
        case HcIrLt:
        case HcIrGe:
        case HcIrFtoI:
        case HcIrFtoU:
        case HcIrDp2:
        case HcIrDp3:
        case HcIrDp4:
        case HcIrDAdd:
        case HcIrDMul:
        case HcIrDMin:
        case HcIrDMax:
        case HcIrDNeg:
        case HcIrDAbs:
        case HcIrDSat:
        case HcIrDEq:
        case HcIrDNe:
        case HcIrDLt:
        case HcIrDGe:
        case HcIrDtoF:
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
HcIsFloatArithmetic(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrAdd:
        case HcIrMul:
        case HcIrMad:
        case HcIrDiv:
        case HcIrMin:
        case HcIrMax:
        case HcIrFrc:
        case HcIrRoundNi:
        case HcIrRoundPi:
        case HcIrRoundNe:
        case HcIrRoundZ:
        case HcIrSqrt:
        case HcIrRsq:
        case HcIrRcp:
        case HcIrExp:
        case HcIrLog:
        case HcIrDp2:
        case HcIrDp3:
        case HcIrDp4:
        case HcIrMov:
        case HcIrMovc:
        case HcIrSample:
        case HcIrSampleL:
        case HcIrSampleB:
        case HcIrSampleD:
            return TRUE;
        default:
            return FALSE;
    }
}

/* Neg, abs and saturate move into the instructions that use or make the value */
VOID
HcCodegen::FoldModifiers(VOID)
{
    std::vector<UINT> Count(Ir.Values.size(), 0);

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        Inst.Mods.assign(Inst.Args.size(), 0);
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
            HcCountUse(Ir, Count, Arg, 1);
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Count[Node.Condition]++;
        for (HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
        for (HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        HcCountUse(Ir, Count, Write.Value, 1);
    for (HC_IR_OUTPUT& Write : Ir.PatchWrites)
        HcCountUse(Ir, Count, Write.Value, 1);

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        BOOL Double = HcIsDoubleOp(Inst.Op);
        std::vector<UINT> Original = Inst.Args;

        if (Inst.Dead || !HcTakesFloatModifiers(Inst.Op))
            continue;

        for (size_t Index = 0; Index < Inst.Args.size(); Index++)
        {
            for (UINT Round = 0; Round < 2; Round++)
            {
                UINT Value = Inst.Args[Index];
                const HC_IR_VALUE& Info = Ir.Values[Value];
                HC_IR_INST* Source;

                if (Info.Kind != HcValueInst)
                    break;
                Source = &Ir.Insts[Info.Inst];
                if (Source->Dead)
                    break;

                /* Double operands only take the double forms, whose halves line up with the operand's */
                if (Double ? (Source->Op != HcIrDNeg && Source->Op != HcIrDAbs)
                           : ((Source->Op != HcIrNeg && Source->Op != HcIrAbs) || Source->Saturate))
                {
                    break;
                }

                /* Compose outer(op(inner(x))) into one neg/abs pair applied to x */
                {
                    UCHAR Inner = Source->Mods.size() > Info.Lane ? Source->Mods[Info.Lane] : 0;
                    UCHAR Outer = Inst.Mods[Index];
                    BOOL Abs = (Inner & HC_MOD_ABS) != 0;
                    BOOL Neg = (Inner & HC_MOD_NEG) != 0;

                    if (Source->Op == HcIrNeg || Source->Op == HcIrDNeg)
                    {
                        Neg = !Neg;
                    }
                    else
                    {
                        Abs = TRUE;
                        Neg = FALSE;
                    }

                    if (Outer & HC_MOD_ABS)
                    {
                        Abs = TRUE;
                        Neg = FALSE;
                    }
                    if (Outer & HC_MOD_NEG)
                        Neg = !Neg;

                    Inst.Mods[Index] = (UCHAR)((Abs ? HC_MOD_ABS : 0) | (Neg ? HC_MOD_NEG : 0));
                }

                Count[Value]--;
                Inst.Args[Index] = Source->Args[Info.Lane];
                Count[Inst.Args[Index]]++;
            }
        }

        /* One modifier covers a whole double operand, so lanes that disagree go back to their sources */
        for (UINT Operand = 0; Double && Operand < Inst.ArgCount; Operand++)
        {
            UINT Start = Ir.ArgStart(Inst, Operand);
            BOOL Same = TRUE;

            for (UINT Lane = 1; Lane < Inst.ArgWidth[Operand]; Lane++)
            {
                if (Inst.Mods[Start + Lane] != Inst.Mods[Start])
                    Same = FALSE;
            }
            if (Same)
                continue;
            for (UINT Lane = 0; Lane < Inst.ArgWidth[Operand]; Lane++)
            {
                Count[Inst.Args[Start + Lane]]--;
                Inst.Args[Start + Lane] = Original[Start + Lane];
                Inst.Mods[Start + Lane] = 0;
                Count[Inst.Args[Start + Lane]]++;
            }
        }
    }

    /* Saturate of values made by single use float instructions becomes _sat on them */
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        std::set<UINT> Producers;
        BOOL Fold = TRUE;

        if (Inst.Dead || Inst.Op != HcIrSat)
            continue;

        for (UINT Lane = 0; Lane < Inst.Width && Fold; Lane++)
        {
            const HC_IR_VALUE& Info = Ir.Values[Inst.Args[Lane]];

            if (Inst.Mods[Lane] != 0 || Info.Kind != HcValueInst || Count[Inst.Args[Lane]] != 1)
                Fold = FALSE;
            else if (!HcIsFloatArithmetic(Ir.Insts[Info.Inst].Op) || Ir.Insts[Info.Inst].Saturate ||
                     Ir.Insts[Info.Inst].Dead)
                Fold = FALSE;
            else
                Producers.insert(Info.Inst);
        }

        /* Every live lane of each producer has to flow into this saturate */
        for (UINT Producer : Producers)
        {
            HC_IR_INST& Source = Ir.Insts[Producer];

            for (UINT Lane = 0; Lane < Source.Width && Fold; Lane++)
            {
                BOOL Found = FALSE;

                if (Source.Result[Lane] == HC_NONE)
                    continue;
                for (UINT Mine = 0; Mine < Inst.Width; Mine++)
                {
                    if (Inst.Args[Mine] == Source.Result[Lane])
                        Found = TRUE;
                }
                if (!Found)
                    Fold = FALSE;
            }
        }

        if (!Fold)
            continue;

        for (UINT Producer : Producers)
            Ir.Insts[Producer].Saturate = TRUE;
        for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            Ir.Replaced[Inst.Result[Lane]] = Inst.Args[Lane];
        Inst.Dead = TRUE;
    }

    /* Apply the replacements and drop instructions nobody reads any more */
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        for (UINT& Arg : Inst.Args)
            Arg = Ir.Resolve(Arg);
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Node.Condition = Ir.Resolve(Node.Condition);
        for (HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT& Input : Phi.Inputs)
                Input = Ir.Resolve(Input);
        }
        for (HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT& Input : Phi.Inputs)
                Input = Ir.Resolve(Input);
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        Write.Value = Ir.Resolve(Write.Value);
    for (HC_IR_OUTPUT& Write : Ir.PatchWrites)
        Write.Value = Ir.Resolve(Write.Value);

    Count.assign(Ir.Values.size(), 0);
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
            HcCountUse(Ir, Count, Arg, 1);
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Count[Node.Condition]++;
        for (HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
        for (HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        HcCountUse(Ir, Count, Write.Value, 1);
    for (HC_IR_OUTPUT& Write : Ir.PatchWrites)
        HcCountUse(Ir, Count, Write.Value, 1);

    /* Neg and abs instructions with no readers left are gone; repeat until stable */
    for (BOOL Changed = TRUE; Changed;)
    {
        Changed = FALSE;
        for (HC_IR_INST& Inst : Ir.Insts)
        {
            BOOL Used = FALSE;

            if (Inst.Dead || (Inst.Flags & HC_INST_SIDE_EFFECT))
                continue;
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                if (Inst.Result[Lane] != HC_NONE && Count[Inst.Result[Lane]] != 0)
                    Used = TRUE;
            }
            if (Used)
                continue;
            Inst.Dead = TRUE;
            for (UINT Arg : Inst.Args)
                HcCountUse(Ir, Count, Arg, (UINT)-1);
            Changed = TRUE;
        }
    }

    for (HC_IR_BLOCK& Block : Ir.Blocks)
    {
        std::vector<UINT> Kept;

        for (UINT Node : Block.Nodes)
        {
            if (Ir.Nodes[Node].Kind == HcNodeInst && Ir.Insts[Ir.Nodes[Node].Inst].Dead)
                continue;
            Kept.push_back(Node);
        }
        Block.Nodes = Kept;
    }
}

/*
 * Operand order of a symmetric op on the final code, like the reference: a second operand written first moves to
 * the front, otherwise register file and number decide and an equal pair trades places.
 */
BOOL
HcCodegen::SwapOperands(
    _In_ const HC_IR_INST& Inst,
    _In_ const std::vector<UINT>& Lanes)
{
    UINT First = HC_NONE;
    UINT Last = HC_NONE;
    UINT64 Keys[2];
    UINT Classes[2];

    switch (Inst.Op)
    {
        case HcIrAdd:
        case HcIrMul:
        case HcIrMin:
        case HcIrMax:
        case HcIrEq:
        case HcIrNe:
        case HcIrIAdd:
        case HcIrIMul:
        case HcIrIMin:
        case HcIrIMax:
        case HcIrUMin:
        case HcIrUMax:
        case HcIrAnd:
        case HcIrOr:
        case HcIrXor:
        case HcIrIEq:
        case HcIrINe:
            break;
        default:
            return FALSE;
    }
    if (Inst.ArgCount != 2 || Lanes.empty())
        return FALSE;

    auto Writer = [&](UINT Value) -> UINT {
        HC_LOC Loc = Where(Value);
        UINT Slot = Loc.Index * 4 + Loc.Component;

        if (Loc.File != D3D10_SB_OPERAND_TYPE_TEMP || Slot >= TempWrites.size())
            return HC_NONE;
        return TempWrites[Slot];
    };

    for (UINT Lane : Lanes)
        First = std::min(First, Writer(Inst.Args[Lane]));
    Last = Writer(Inst.Args[Inst.Width + Lanes.back()]);
    if (Last != HC_NONE && (First == HC_NONE || Last < First))
        return TRUE;

    for (UINT Operand = 0; Operand < 2; Operand++)
    {
        UINT Value = Inst.Args[Operand * Inst.Width + Lanes[0]];
        const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Value)];
        HC_LOC Loc = Where(Value);

        /* Reads through an index, per vertex inputs and patch constants come after literals */
        if (Info.Index != HC_NONE || Info.Vertex != HC_NONE || Loc.Relative || Loc.PointIndex != HC_NONE ||
            (Info.Kind == HcValueInput && Info.Space == HC_SPACE_PATCH))
        {
            Classes[Operand] = 4;
            Keys[Operand] = ((UINT64)Loc.File << 32) | Loc.Index;
        }
        else if (Loc.File == D3D10_SB_OPERAND_TYPE_TEMP)
        {
            Classes[Operand] = 0;
            Keys[Operand] = Loc.Index;
        }
        else if (Loc.File == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER)
        {
            Classes[Operand] = 2;
            Keys[Operand] = ((UINT64)Loc.Index << 32) | Loc.Register;
        }
        else if (Loc.File == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
        {
            Classes[Operand] = 3;
            Keys[Operand] = 0;
        }
        else
        {
            Classes[Operand] = 1;
            Keys[Operand] = ((UINT64)(Loc.File != D3D10_SB_OPERAND_TYPE_INPUT) << 40) | ((UINT64)Loc.File << 32) | Loc.Index;
        }
    }

    if (Classes[0] != Classes[1])
        return Classes[0] > Classes[1];
    return Keys[0] >= Keys[1];
}

/* x - a * b and x - (a + a) become mad with a negated factor once negation is a source modifier, even with other readers */
VOID
HcCodegen::NegatedMads(VOID)
{
    std::vector<UINT> Count(Ir.Values.size(), 0);

    for (const HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
            HcCountUse(Ir, Count, Arg, 1);
    }
    for (const HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Count[Node.Condition]++;
        for (const HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
        for (const HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
    }
    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        HcCountUse(Ir, Count, Write.Value, 1);
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        HcCountUse(Ir, Count, Write.Value, 1);

    for (HC_IR_INST& Add : Ir.Insts)
    {
        UINT Width = Add.Width;

        if (Add.Dead || Add.Op != HcIrAdd || Add.Saturate || (Add.Flags & HC_INST_PRECISE))
            continue;

        for (UINT Side = 0; Side < 2; Side++)
        {
            BOOL Fits = TRUE;

            for (UINT Lane = 0; Lane < Width && Fits; Lane++)
            {
                UINT Value = Add.Args[Side * Width + Lane];
                const HC_IR_VALUE& Info = Ir.Values[Value];

                if (Add.Mods[Side * Width + Lane] != HC_MOD_NEG || Info.Kind != HcValueInst || Count[Value] == 0)
                {
                    Fits = FALSE;
                }
                else
                {
                    const HC_IR_INST& Product = Ir.Insts[Info.Inst];
                    BOOL Doubled = Product.Op == HcIrAdd && Product.Args[Info.Lane] == Product.Args[Product.Width + Info.Lane] &&
                                   Product.Mods[Info.Lane] == Product.Mods[Product.Width + Info.Lane];

                    if ((Product.Op != HcIrMul && !Doubled) || Product.Dead || Product.Saturate || (Product.Flags & HC_INST_PRECISE))
                        Fits = FALSE;
                }
            }

            if (!Fits)
                continue;

            std::vector<UINT> Args(Width * 3);
            std::vector<UCHAR> Mods(Width * 3, 0);

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                const HC_IR_VALUE& Info = Ir.Values[Add.Args[Side * Width + Lane]];
                const HC_IR_INST& Mul = Ir.Insts[Info.Inst];

                Args[Lane] = Mul.Args[Info.Lane];
                Mods[Lane] = (UCHAR)(Mul.Mods[Info.Lane] ^ HC_MOD_NEG);
                Args[Width + Lane] = Mul.Args[Mul.Width + Info.Lane];
                Mods[Width + Lane] = Mul.Mods[Mul.Width + Info.Lane];
                if (Mul.Op == HcIrAdd)
                {
                    Args[Width + Lane] = Ir.Float(2.0f);
                    Mods[Width + Lane] = 0;
                }
                Args[2 * Width + Lane] = Add.Args[(1 - Side) * Width + Lane];
                Mods[2 * Width + Lane] = Add.Mods[(1 - Side) * Width + Lane];
                if (Mul.Mods[Info.Lane] & HC_MOD_ABS)
                    Fits = FALSE;
            }

            if (!Fits)
                continue;

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                const HC_IR_VALUE& Info = Ir.Values[Add.Args[Side * Width + Lane]];
                HC_IR_INST& Mul = Ir.Insts[Info.Inst];
                BOOL Used = FALSE;

                /* The product dies once nothing else reads any of its lanes */
                Count[Add.Args[Side * Width + Lane]]--;
                for (UINT Other = 0; Other < Mul.Width; Other++)
                {
                    if (Mul.Result[Other] != HC_NONE && Count[Mul.Result[Other]] != 0)
                        Used = TRUE;
                }
                if (!Used)
                    Mul.Dead = TRUE;
            }

            Add.Op = HcIrMad;
            Add.Args = Args;
            Add.Mods = Mods;
            Add.ArgCount = 3;
            Add.ArgWidth[0] = Add.ArgWidth[1] = Add.ArgWidth[2] = (UCHAR)Width;
            break;
        }
    }

    for (HC_IR_BLOCK& Block : Ir.Blocks)
    {
        std::vector<UINT> Kept;

        for (UINT Node : Block.Nodes)
        {
            if (Ir.Nodes[Node].Kind == HcNodeInst && Ir.Insts[Ir.Nodes[Node].Inst].Dead)
                continue;
            Kept.push_back(Node);
        }
        Block.Nodes = Kept;
    }
}

/* From shader model 4.1 on, texture reads write only the components something reads */
VOID
HcCodegen::NarrowResults(VOID)
{
    std::vector<UINT> Readers(Ir.Values.size(), 0);

    if (Target.Major == 4 && Target.Minor == 0)
        return;

    for (const HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
        {
            Readers[Ir.Resolve(Arg)]++;
            if (Ir.Values[Arg].Index != HC_NONE)
                Readers[Ir.Resolve(Ir.Values[Arg].Index)]++;
        }
    }
    for (const HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Readers[Ir.Resolve(Node.Condition)]++;
        for (const HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                Readers[Ir.Resolve(Input)]++;
        }
        for (const HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                Readers[Ir.Resolve(Input)]++;
        }
    }
    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        Readers[Ir.Resolve(Write.Value)]++;
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        Readers[Ir.Resolve(Write.Value)]++;

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        BOOL Any = FALSE;

        if (Inst.Dead)
            continue;
        switch (Inst.Op)
        {
            case HcIrSample:
            case HcIrSampleL:
            case HcIrSampleB:
            case HcIrSampleD:
            case HcIrSampleC:
            case HcIrSampleCLz:
            case HcIrLd:
            case HcIrLdMs:
            case HcIrGather4:
            case HcIrGather4C:
                break;
            default:
                continue;
        }
        for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            Any = Any || (Inst.Result[Lane] != HC_NONE && Readers[Inst.Result[Lane]] != 0);
        if (!Any)
            continue;
        for (UINT Lane = 0; Lane < Inst.Width; Lane++)
        {
            if (Inst.Result[Lane] != HC_NONE && Readers[Inst.Result[Lane]] == 0)
                Inst.Result[Lane] = HC_NONE;
        }
    }
}

/* A scalar written to several components of one output register is computed that wide in place */
VOID
HcCodegen::WidenOutputs(VOID)
{
    std::map<UINT, std::vector<UINT>> ByValue;
    std::vector<UINT> Count(Ir.Values.size(), 0);

    for (const HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
            HcCountUse(Ir, Count, Arg, 1);
    }
    for (const HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            Count[Node.Condition]++;
        for (const HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
        for (const HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                HcCountUse(Ir, Count, Input, 1);
        }
    }
    for (UINT Index = 0; Index < Ir.Writes.size(); Index++)
    {
        Count[Ir.Writes[Index].Value]++;
        ByValue[Ir.Writes[Index].Value].push_back(Index);
    }

    for (auto& Entry : ByValue)
    {
        UINT Value = Entry.first;
        std::vector<UINT>& Writes = Entry.second;
        const HC_IR_VALUE& Info = Ir.Values[Value];
        BOOL Same = TRUE;

        if (Writes.size() < 2 || Writes.size() > 4 || Count[Value] != Writes.size() || Info.Kind != HcValueInst)
            continue;

        HC_IR_INST& Inst = Ir.Insts[Info.Inst];

        if (Inst.Dead || !HcIsLaneOp(Inst.Op) || Inst.Width != 1 || (Inst.Flags & HC_INST_SIDE_EFFECT) ||
            Inst.Op == HcIrSin || Inst.Op == HcIrCos || Inst.Op == HcIrUDiv || Inst.Op == HcIrURem || Inst.Op == HcIrIMul)
        {
            continue;
        }

        for (UINT Write : Writes)
        {
            if (Ir.Outputs[Ir.Writes[Write].Element].Register != Ir.Outputs[Ir.Writes[Writes[0]].Element].Register ||
                Ir.Writes[Write].Element != Ir.Writes[Writes[0]].Element)
            {
                Same = FALSE;
            }
        }
        if (!Same)
            continue;

        std::vector<UINT> Args;
        std::vector<UCHAR> Mods;
        UINT Width = (UINT)Writes.size();

        for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
        {
            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                Args.push_back(Inst.Args[Operand]);
                Mods.push_back(Inst.Mods.size() > Operand ? Inst.Mods[Operand] : 0);
            }
            Inst.ArgWidth[Operand] = (UCHAR)Width;
        }
        Inst.Args = Args;
        Inst.Mods = Mods;
        Inst.Width = Width;

        UINT Producer = Info.Inst;

        /* New values may move the value table, so only ids are kept from here */
        for (UINT Lane = 1; Lane < Width; Lane++)
        {
            UINT Copy = Ir.NewValue(HcValueInst);

            Ir.Values[Copy].Inst = Producer;
            Ir.Values[Copy].Lane = Lane;
            Ir.Insts[Producer].Result[Lane] = Copy;
            Ir.Writes[Writes[Lane]].Value = Copy;
        }
    }

    /* A vector read only by one output element in another order or with repeats takes that order itself */
    std::map<UINT, std::vector<UINT>> ByInst;

    for (UINT Index = 0; Index < Ir.Writes.size(); Index++)
    {
        const HC_IR_VALUE& Info = Ir.Values[Ir.Writes[Index].Value];

        if (Info.Kind == HcValueInst && Ir.Writes[Index].Index == HC_NONE)
            ByInst[Info.Inst].push_back(Index);
    }
    for (auto& Entry : ByInst)
    {
        HC_IR_INST& Inst = Ir.Insts[Entry.first];
        std::vector<UINT>& Writes = Entry.second;
        std::set<UINT> Components;
        BOOL Fits = Writes.size() <= 4 && Inst.Width > 1 && Writes.size() > 1;
        BOOL Identity = Writes.size() == Inst.Width;

        if (Inst.Dead || !HcIsLaneOp(Inst.Op) || (Inst.Flags & HC_INST_SIDE_EFFECT) || Inst.Op == HcIrSin || Inst.Op == HcIrCos ||
            Inst.Op == HcIrUDiv || Inst.Op == HcIrURem || Inst.Op == HcIrIMul)
        {
            continue;
        }
        for (UINT Lane = 0; Lane < Inst.Width && Fits; Lane++)
        {
            UINT Written = 0;

            for (UINT Write : Writes)
                Written += Ir.Writes[Write].Value == Inst.Result[Lane] ? 1 : 0;
            if (Inst.Result[Lane] == HC_NONE || Written == 0 || Count[Inst.Result[Lane]] != Written)
                Fits = FALSE;
        }
        for (UINT Write : Writes)
        {
            if (Ir.Writes[Write].Element != Ir.Writes[Writes[0]].Element || !Components.insert(Ir.Writes[Write].Component).second)
                Fits = FALSE;
        }
        std::sort(Writes.begin(), Writes.end(), [&](UINT Left, UINT Right) {
            return Ir.Writes[Left].Component < Ir.Writes[Right].Component;
        });
        for (UINT Lane = 0; Identity && Lane < Writes.size(); Lane++)
            Identity = Ir.Writes[Writes[Lane]].Value == Inst.Result[Lane];
        if (!Fits || Identity)
            continue;

        std::vector<UINT> Source;
        std::vector<UINT> Args;
        std::vector<UCHAR> Mods;
        std::vector<BOOL> Reused(Inst.Width, FALSE);
        UINT Width = (UINT)Writes.size();
        UINT Producer = Entry.first;

        for (UINT Write : Writes)
            Source.push_back(Ir.Values[Ir.Writes[Write].Value].Lane);
        for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
        {
            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                Args.push_back(Inst.Args[Operand * Inst.Width + Source[Lane]]);
                Mods.push_back(Inst.Mods.size() > Operand * Inst.Width + Source[Lane] ? Inst.Mods[Operand * Inst.Width + Source[Lane]] : 0);
            }
            Inst.ArgWidth[Operand] = (UCHAR)Width;
        }

        UINT Old[4] = { Inst.Result[0], Inst.Result[1], Inst.Result[2], Inst.Result[3] };

        Inst.Args = Args;
        Inst.Mods = Mods;
        Inst.Width = Width;
        for (UINT Lane = 0; Lane < 4; Lane++)
            Ir.Insts[Producer].Result[Lane] = HC_NONE;

        /* New values may move the value table, so only ids are kept from here */
        for (UINT Lane = 0; Lane < Width; Lane++)
        {
            UINT Value = Old[Source[Lane]];

            if (Reused[Source[Lane]])
                Value = Ir.NewValue(HcValueInst);
            Reused[Source[Lane]] = TRUE;
            Ir.Values[Value].Inst = Producer;
            Ir.Values[Value].Lane = Lane;
            Ir.Insts[Producer].Result[Lane] = Value;
            Ir.Writes[Writes[Lane]].Value = Value;
        }
    }
}

/* Slots for the resources and constant buffers the code still uses; FALSE when they do not fit */
BOOL
HcCodegen::AssignSlots(VOID)
{
    std::vector<BOOL> Used(Ir.Resources.size(), FALSE);
    std::map<CHAR, std::set<UINT>> Taken;

    /* A buffer value marks its register and variables; read through an index, every register it reaches */
    std::function<VOID(UINT)> NoteBuffer = [&](UINT Arg) {
        const HC_IR_VALUE& Value = Ir.Values[Arg];
        UINT Reach = Value.Index != HC_NONE ? std::max<UINT>(Value.Reach, 1) : 1;

        if (Value.Index != HC_NONE && Ir.Values[Value.Index].Kind == HcValueBuffer)
            NoteBuffer(Value.Index);
        if (Value.Kind != HcValueBuffer)
            return;
        HC_BUFFER* Buffer = Program.Buffers[Value.Element];

        if (Out.BufferSlot[Value.Element] == HC_NONE)
            Out.BufferSlot[Value.Element] = 0;
        Out.BufferRegisters[Value.Element] = std::max(Out.BufferRegisters[Value.Element], Value.Offset / 16 + Reach);
        if (Value.Index != HC_NONE)
            Out.BufferDynamic[Value.Element] = TRUE;
        for (UINT Step = 0; Step < Reach; Step++)
        {
            UINT Offset = Value.Offset + Step * 16;

            for (HC_VARIABLE* Variable : Buffer->Variables)
            {
                if (Offset >= Variable->Offset && Offset < Variable->Offset + Variable->Size)
                    Out.UsedVariables.insert(Variable);
            }
        }
    };

    Out.BufferSlot.assign(Program.Buffers.size(), HC_NONE);
    Out.BufferRegisters.assign(Program.Buffers.size(), 0);
    Out.BufferDynamic.assign(Program.Buffers.size(), FALSE);

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        if (Inst.Resource != HC_NONE)
            Used[Inst.Resource] = TRUE;
        if (Inst.Sampler != HC_NONE)
            Used[Inst.Sampler] = TRUE;
        if (Inst.Op == HcIrLoadCb)
        {
            HC_BUFFER* Buffer = Program.Buffers[Inst.Aux];

            Out.BufferDynamic[Inst.Aux] = TRUE;
            for (HC_VARIABLE* Variable : Buffer->Variables)
            {
                UINT Start = Variable->Offset / 16;
                UINT End = (Variable->Offset + Variable->Size + 15) / 16;

                if (Inst.Aux2 >= Start && Inst.Aux2 < End)
                {
                    Out.UsedVariables.insert(Variable);
                    Out.BufferRegisters[Inst.Aux] = std::max(Out.BufferRegisters[Inst.Aux], End);
                }
            }
            if (Out.BufferSlot[Inst.Aux] == HC_NONE)
                Out.BufferSlot[Inst.Aux] = 0;
        }

        for (UINT Arg : Inst.Args)
        {
            const HC_IR_VALUE& Value = Ir.Values[Arg];

            if (Value.Kind == HcValueBuffer)
                NoteBuffer(Arg);
        }
    }


    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            NoteBuffer(Node.Condition);
        for (HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                NoteBuffer(Input);
        }
        for (HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                NoteBuffer(Input);
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        NoteBuffer(Write.Value);
    for (HC_IR_OUTPUT& Write : Ir.PatchWrites)
        NoteBuffer(Write.Value);

    if (!Ir.Phases.empty())
    {
        /* Each constant buffer keeps the variables of the last patch phase that read it, besides the control points' */
        std::set<const HC_VARIABLE*> Kept;
        std::vector<std::set<const HC_VARIABLE*>> PerPhase(Ir.Phases.size());
        std::function<VOID(UINT, std::set<const HC_VARIABLE*>&)> Value;
        std::function<VOID(UINT, std::set<const HC_VARIABLE*>&)> Walk;

        Value = [&](UINT Arg, std::set<const HC_VARIABLE*>& Into) {
            const HC_IR_VALUE& Info = Ir.Values[Arg];

            if (Info.Index != HC_NONE)
                Value(Info.Index, Into);
            if (Info.Kind != HcValueBuffer)
                return;
            for (UINT Step = 0; Step < (Info.Index != HC_NONE ? std::max<UINT>(Info.Reach, 1) : 1); Step++)
            {
                for (HC_VARIABLE* Variable : Program.Buffers[Info.Element]->Variables)
                {
                    if (Info.Offset + Step * 16 >= Variable->Offset && Info.Offset + Step * 16 < Variable->Offset + Variable->Size)
                        Into.insert(Variable);
                }
            }
        };
        Walk = [&](UINT Block, std::set<const HC_VARIABLE*>& Into) {
            if (Block == HC_NONE)
                return;
            for (UINT NodeId : Ir.Blocks[Block].Nodes)
            {
                const HC_IR_NODE& Node = Ir.Nodes[NodeId];

                if (Node.Kind == HcNodeInst && !Ir.Insts[Node.Inst].Dead)
                {
                    const HC_IR_INST& Inst = Ir.Insts[Node.Inst];

                    for (UINT Arg : Inst.Args)
                        Value(Arg, Into);
                    if (Inst.Op == HcIrLoadCb)
                    {
                        for (HC_VARIABLE* Variable : Program.Buffers[Inst.Aux]->Variables)
                        {
                            if (Inst.Aux2 >= Variable->Offset / 16 && Inst.Aux2 < (Variable->Offset + Variable->Size + 15) / 16)
                                Into.insert(Variable);
                        }
                    }
                }
                if (Node.Condition != HC_NONE)
                    Value(Node.Condition, Into);
                for (const HC_IR_PHI& Phi : Node.Phis)
                {
                    for (UINT Input : Phi.Inputs)
                        Value(Input, Into);
                }
                for (const HC_IR_PHI& Phi : Node.ExitPhis)
                {
                    for (UINT Input : Phi.Inputs)
                        Value(Input, Into);
                }
                Walk(Node.Then, Into);
                Walk(Node.Else, Into);
                Walk(Node.Body, Into);
            }
        };

        Walk(Ir.Entry, Kept);
        for (const HC_IR_OUTPUT& Write : Ir.Writes)
            Value(Write.Value, Kept);
        for (UINT Index = 0; Index < Ir.Phases.size(); Index++)
        {
            Walk(Ir.Phases[Index].Block, PerPhase[Index]);
            for (UINT Write : Ir.Phases[Index].Writes)
                Value(Ir.PatchWrites[Write].Value, PerPhase[Index]);
        }
        for (HC_BUFFER* Buffer : Program.Buffers)
        {
            for (size_t Index = PerPhase.size(); Index > 0; Index -= 1)
            {
                BOOL Reads = FALSE;

                for (const HC_VARIABLE* Variable : PerPhase[Index - 1])
                {
                    if (Variable->Buffer == Buffer)
                    {
                        Kept.insert(Variable);
                        Reads = TRUE;
                    }
                }
                if (Reads)
                    break;
            }
        }
        for (auto Entry = Out.UsedVariables.begin(); Entry != Out.UsedVariables.end();)
        {
            if (!Kept.count(*Entry))
            {
                Out.UnmarkedReads.insert(*Entry);
                Entry = Out.UsedVariables.erase(Entry);
            }
            else
            {
                ++Entry;
            }
        }
    }
    else
    {
        /* Variables only instanced fork phases read stay unmarked, as the reference leaves them */
        for (const HC_VARIABLE* Variable : Ir.ForkOnly)
        {
            if (Out.UsedVariables.erase(const_cast<HC_VARIABLE*>(Variable)))
                Out.UnmarkedReads.insert(Variable);
        }
    }

    /* Class instances can be reached through any interface slot */
    for (HC_VARIABLE* Variable : Program.Globals)
    {
        const HC_TYPE* Leaf = Variable->Type;

        while (Leaf->Shape == HcShapeArray)
            Leaf = Leaf->Element;
        if (Variable->Buffer == nullptr || Leaf->Shape != HcShapeStruct ||
            std::find(Ir.ClassTypes.begin(), Ir.ClassTypes.end(), Leaf->Struct) == Ir.ClassTypes.end())
        {
            continue;
        }
        for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
        {
            if (Program.Buffers[Index] != Variable->Buffer)
                continue;
            if (Out.BufferSlot[Index] == HC_NONE)
                Out.BufferSlot[Index] = 0;
            Out.BufferRegisters[Index] = std::max(Out.BufferRegisters[Index], (Variable->Offset + Variable->Size + 15) / 16);
            Out.UsedVariables.insert(Variable);
        }
    }

    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
        Ir.Resources[Index].Used = Used[Index];

    /* A tbuffer load marks the variable holding the first component the code reads, like the reference */
    {
        std::vector<BOOL> Read(Ir.Values.size(), FALSE);
        auto NoteRead = [&](UINT Value) {
            if (Value < Read.size())
                Read[Value] = TRUE;
        };

        for (const HC_IR_INST& Inst : Ir.Insts)
        {
            if (Inst.Dead)
                continue;
            for (UINT Arg : Inst.Args)
                NoteRead(Arg);
        }
        for (const HC_IR_NODE& Node : Ir.Nodes)
        {
            if (Node.Condition != HC_NONE)
                NoteRead(Node.Condition);
            for (const HC_IR_PHI& Phi : Node.Phis)
            {
                for (UINT Input : Phi.Inputs)
                    NoteRead(Input);
            }
            for (const HC_IR_PHI& Phi : Node.ExitPhis)
            {
                for (UINT Input : Phi.Inputs)
                    NoteRead(Input);
            }
        }
        for (const HC_IR_OUTPUT& Write : Ir.Writes)
            NoteRead(Write.Value);
        for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
            NoteRead(Write.Value);

        for (const HC_IR_INST& Inst : Ir.Insts)
        {
            UINT Lane = 0;

            if (Inst.Dead || Inst.Op != HcIrLd || Inst.Resource == HC_NONE || Ir.Resources[Inst.Resource].TextureBuffer == HC_NONE)
                continue;
            while (Lane < 3 && !(Inst.Result[Lane] < Read.size() && Read[Inst.Result[Lane]]))
                Lane++;
            for (HC_VARIABLE* Variable : Program.Buffers[Ir.Resources[Inst.Resource].TextureBuffer]->Variables)
            {
                UINT Offset = Inst.Aux * 16 + Lane * 4;

                if (Offset >= Variable->Offset && Offset < Variable->Offset + Variable->Size)
                    Out.UsedVariables.insert(Variable);
            }
        }
    }

    auto BindingOf = [&](const HC_IR_RESOURCE& Resource) -> const HC_BINDING& {
        if (Resource.TextureBuffer != HC_NONE)
            return Program.Buffers[Resource.TextureBuffer]->Binding;
        return Resource.Variable->Binding;
    };

    auto KindOf = [](const HC_IR_RESOURCE& Resource) -> CHAR {
        if (Resource.Shared)
            return 'g';
        if (Resource.Type == D3D_SIT_SAMPLER)
            return 's';
        if (HcIsUavType(Resource.Type))
            return 'u';
        return 't';
    };

    /* An array takes slots for all of its elements when any of them is read */
    std::vector<BOOL> Wanted(Ir.Resources.size(), FALSE);
    std::vector<UINT> Reach(Ir.Resources.size(), 0);
    std::vector<UINT> Lowest(Ir.Resources.size(), HC_NONE);
    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
    {
        const HC_IR_RESOURCE& Resource = Ir.Resources[Index];

        if (Resource.Parent == HC_NONE)
        {
            Wanted[Index] = Wanted[Index] || Resource.Used;
            if (Resource.Used)
                Lowest[Index] = 0;
        }
        else if (Resource.Used)
        {
            UINT Element = Resource.ArrayElement != HC_NONE ? Resource.ArrayElement : 0;
            UINT Last = Resource.ArrayElement != HC_NONE ? Resource.ArrayElement + 1 : std::max<UINT>(Ir.Resources[Resource.Parent].Count, 1);

            Wanted[Resource.Parent] = TRUE;
            Reach[Resource.Parent] = std::max(Reach[Resource.Parent], Last);
            Lowest[Resource.Parent] = std::min(Lowest[Resource.Parent], Element);
        }
    }

    /* Unbounded arrays need the compile flag that allows them */
    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
    {
        const HC_IR_RESOURCE& Resource = Ir.Resources[Index];

        if (Wanted[Index] && Resource.Unbounded && Resource.Parent == HC_NONE &&
            !(Target.Flags1 & D3DCOMPILE_ENABLE_UNBOUNDED_DESCRIPTOR_TABLES))
        {
            HC_LOCATION Where = Resource.Variable->Location;

            Where.EndLine = Where.Line;
            Where.EndColumn = Where.Column;
            Diag.Error(&Where, 3596,
                       "By default, unbounded size descriptor tables are disabled to support frame captures in graphics tools. "
                       "Use of unbounded (or large) size descriptor tables can produce unusually large and potentially unusable "
                       "frame captures in graphics tools.  Please specify a reasonably small upper bound on table size.  If that "
                       "isn?t an option, unbounded size descriptor tables can be enabled using the compiler using switch: "
                       "/enable_unbounded_descriptor_tables");
            return FALSE;
        }
    }

    /* Slots an unbounded array leaves no room after, per kind and space */
    std::map<std::pair<CHAR, UINT>, UINT> Open;

    /* Explicit registers first, then the rest in declaration order */
    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
    {
        HC_IR_RESOURCE& Resource = Ir.Resources[Index];

        if (!Wanted[Index] || !BindingOf(Resource).HasRegister || Resource.Shared)
            continue;
        Resource.Slot = BindingOf(Resource).Index;
        Resource.Space = BindingOf(Resource).Space;
        if (Resource.Unbounded)
            Open[{ KindOf(Resource), Resource.Space }] = Resource.Slot;
        if (Resource.Space != 0)
            continue;
        for (UINT Element = 0; Element < Resource.Count; Element++)
            Taken[KindOf(Resource)].insert(Resource.Slot + Element);
    }

    std::vector<HC_IR_RESOURCE*> Order;
    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
    {
        if (Wanted[Index] && (!BindingOf(Ir.Resources[Index]).HasRegister || Ir.Resources[Index].Shared))
            Order.push_back(&Ir.Resources[Index]);
    }
    /*
     * Unbound tbuffers take t# slots ahead of textures. Shader model 5.1 goes by the lowest element read,
     * then puts tbuffers after textures.
     */
    auto Rank = [&](const HC_IR_RESOURCE* Resource) -> std::tuple<UINT, UINT, UINT> {
        UINT First = Sm51 ? Lowest[Resource - Ir.Resources.data()] : 0;

        if (Resource->TextureBuffer != HC_NONE)
            return { First, Sm51 ? 2u : 0u, Program.Buffers[Resource->TextureBuffer]->Order };
        return { First, 1u, Resource->Variable->Order };
    };
    std::stable_sort(Order.begin(), Order.end(),
                     [&](const HC_IR_RESOURCE* Left, const HC_IR_RESOURCE* Right) { return Rank(Left) < Rank(Right); });

    for (HC_IR_RESOURCE* Resource : Order)
    {
        std::set<UINT>& Slots = Taken[KindOf(*Resource)];
        auto Limit = Open.find({ KindOf(*Resource), 0u });
        UINT Slot = 0;

        /* An unbounded array goes after everything taken so far */
        if (Resource->Unbounded && !Slots.empty())
            Slot = *Slots.rbegin() + 1;
        for (;;)
        {
            BOOL Free = TRUE;

            for (UINT Index = 0; Index < Resource->Count; Index++)
            {
                if (Slots.count(Slot + Index))
                    Free = FALSE;
            }
            if (Free)
                break;
            Slot++;
        }

        if (!Resource->Shared && Limit != Open.end() && Slot + std::max<UINT>(Resource->Count, 1) > Limit->second)
        {
            /* The reference ends this message with an empty line */
            Diag.Error(nullptr, 4609, "Overflow of resource binding range\n");
            return FALSE;
        }

        Resource->Slot = Slot;
        for (UINT Index = 0; Index < Resource->Count; Index++)
            Slots.insert(Slot + Index);
        if (Resource->Unbounded)
            Open[{ KindOf(*Resource), 0u }] = Slot;
    }

    /*
     * Elements read with constant indices sit at the array's slot plus the index. Shader model 4 reflects
     * the array up to the last element read, 5.0 each element, and 5.1 declares the whole array as one range.
     */
    for (UINT Index = 0; Index < Ir.Resources.size(); Index++)
    {
        HC_IR_RESOURCE& Resource = Ir.Resources[Index];

        Resource.Listed = Resource.Used;
        Resource.ListedCount = Resource.Count;
        if (Resource.Parent != HC_NONE)
        {
            const HC_IR_RESOURCE& Whole = Ir.Resources[Resource.Parent];

            Resource.Slot = Whole.Slot + (Resource.ArrayElement != HC_NONE ? Resource.ArrayElement : 0);
            Resource.Space = Whole.Space;
            Resource.Listed = Resource.Used && Target.Major == 5 && !Sm51;
            if (Sm51)
                Resource.Used = FALSE;
        }
        else if (Reach[Index] != 0)
        {
            /* A structured array is described under its first element read, or element 0 in 5.1 */
            UINT First = Reach[Index] - 1;

            for (const HC_IR_RESOURCE& Element : Ir.Resources)
            {
                if (Element.Parent == Index && Element.Used)
                    First = std::min(First, Element.ArrayElement != HC_NONE ? Element.ArrayElement : 0);
            }
            if (Target.Major == 4)
            {
                Resource.Listed = TRUE;
                Resource.Described = HcArrayElementName(Resource, First);
                if (!Resource.Used)
                    Resource.ListedCount = Reach[Index];
            }
            else if (Sm51)
            {
                Resource.Used = TRUE;
                Resource.Listed = TRUE;
                Resource.Described = HcArrayElementName(Resource, 0);
            }
        }
    }

    /* Constant buffers, with ConstantBuffer<T> arrays taking a slot per buffer */
    std::set<UINT>& Banks = Taken['b'];
    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
    {
        if (Out.BufferSlot[Index] != HC_NONE && Program.Buffers[Index]->Binding.HasRegister && !Program.Buffers[Index]->Texture)
        {
            Out.BufferSlot[Index] = Program.Buffers[Index]->Binding.Index;
            for (UINT Item = 0; Item < std::max<UINT>(Program.Buffers[Index]->Count, 1); Item++)
                Banks.insert(Out.BufferSlot[Index] + Item);
        }
    }
    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
    {
        UINT Slot = 0;
        UINT Count = std::max<UINT>(Program.Buffers[Index]->Count, 1);
        auto Fits = [&](UINT First) -> BOOL {
            for (UINT Item = 0; Item < Count; Item++)
            {
                if (Banks.count(First + Item))
                    return FALSE;
            }
            return TRUE;
        };

        if (Out.BufferSlot[Index] == HC_NONE || Program.Buffers[Index]->Binding.HasRegister || Program.Buffers[Index]->Texture)
            continue;
        while (!Fits(Slot))
            Slot++;
        Out.BufferSlot[Index] = Slot;
        for (UINT Item = 0; Item < Count; Item++)
            Banks.insert(Slot + Item);
    }

    /* Shader model 5.1 numbers the ranges of each kind by space and register */
    {
        std::vector<HC_IR_RESOURCE*> Ranged;
        std::map<CHAR, UINT> Next;
        std::vector<UINT> Buffers;

        for (HC_IR_RESOURCE& Resource : Ir.Resources)
        {
            if (Resource.Used && !Resource.Shared)
                Ranged.push_back(&Resource);
        }
        std::stable_sort(Ranged.begin(), Ranged.end(), [](const HC_IR_RESOURCE* Left, const HC_IR_RESOURCE* Right) {
            if (Left->Space != Right->Space)
                return Left->Space < Right->Space;
            return Left->Slot < Right->Slot;
        });
        for (HC_IR_RESOURCE* Resource : Ranged)
            Resource->Range = Next[KindOf(*Resource)]++;
        for (HC_IR_RESOURCE& Resource : Ir.Resources)
        {
            if (Resource.Parent != HC_NONE)
                Resource.Range = Ir.Resources[Resource.Parent].Range;
        }

        Out.BufferRange.assign(Program.Buffers.size(), 0);
        for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
        {
            if (Out.BufferSlot[Index] != HC_NONE && !Program.Buffers[Index]->Texture)
                Buffers.push_back(Index);
        }
        std::stable_sort(Buffers.begin(), Buffers.end(), [&](UINT Left, UINT Right) {
            if (Program.Buffers[Left]->Binding.Space != Program.Buffers[Right]->Binding.Space)
                return Program.Buffers[Left]->Binding.Space < Program.Buffers[Right]->Binding.Space;
            return Out.BufferSlot[Left] < Out.BufferSlot[Right];
        });
        for (UINT Index = 0; Index < Buffers.size(); Index++)
            Out.BufferRange[Buffers[Index]] = Index;
    }

    /* A tbuffer is described with the constant buffers but bound through its t# resource */
    for (const HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        if (Resource.Used && Resource.TextureBuffer != HC_NONE)
        {
            Out.BufferSlot[Resource.TextureBuffer] = Resource.Slot;
            Out.BufferRange[Resource.TextureBuffer] = Resource.Range;
        }
    }
    return TRUE;

    /* Dynamic reads cover the whole variable they index */
    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
    {
        if (!Out.BufferDynamic[Index])
            continue;
        for (const HC_VARIABLE* Variable : Out.UsedVariables)
        {
            if (Variable->Buffer == Program.Buffers[Index])
                Out.BufferRegisters[Index] = std::max(Out.BufferRegisters[Index], (Variable->Offset + Variable->Size + 15) / 16);
        }
    }
}

/* Worst fit packing: each element goes to the compatible row with the most room */
VOID
HcCodegen::PackSignature(
    _Inout_ std::vector<HC_IR_ELEMENT>& Elements,
    _In_ BOOL PerRegister,
    _In_ BOOL Targets)
{
    struct HC_ROW
    {
        UINT Used = 0;
        UINT Key = 0;
    };
    std::vector<HC_ROW> Rows;

    for (HC_IR_ELEMENT& Element : Elements)
    {
        UINT Key;
        INT Best = -1;
        UINT BestFree = 0;

        if (Element.Special)
            continue;

        if (Targets)
        {
            if (Element.SystemValue == D3D_NAME_TARGET)
            {
                Element.Register = Element.Index;
                Element.FirstComponent = 0;
            }
            else
            {
                Element.Register = HC_NONE;
            }
            continue;
        }

        /* Patch constant arrays leave the rest of their rows to other patch constants */
        if (PerRegister || Element.Array)
        {
            Element.Register = (UINT)Rows.size();
            Element.FirstComponent = 0;
            Rows.emplace_back();
            Rows.back().Used = &Elements == &Ir.Patch ? Element.Components : 4;
            continue;
        }

        /* Integers are never interpolated, so they share rows with nointerpolation floats */
        Key = Element.Interpolation;
        if (Element.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32)
            Key = HC_STORE_NOINTERPOLATION;
        if (Element.SystemValue != D3D_NAME_UNDEFINED)
            Key |= 0x40000000u | (Element.SystemValue << 20);

        for (UINT Row = 0; Row < Rows.size(); Row++)
        {
            UINT Free = 4 - Rows[Row].Used;

            if (Rows[Row].Key != Key || Free < Element.Components)
                continue;
            if (Best < 0 || Free > BestFree)
            {
                Best = (INT)Row;
                BestFree = Free;
            }
        }

        if (Best < 0)
        {
            Rows.emplace_back();
            Rows.back().Key = Key;
            Best = (INT)Rows.size() - 1;
        }

        Element.Register = (UINT)Best;
        Element.FirstComponent = Rows[Best].Used;
        Rows[Best].Used += Element.Components;
    }
}

/* Linearization */

BOOL
HcCodegen::Allocatable(
    _In_ UINT Value)
{
    HC_VALUE_KIND Kind = Ir.Values[Value].Kind;

    return Kind == HcValueInst || Kind == HcValuePhi || (Kind == HcValueUndef && Value < Group.size() && Group[Value] != HC_NONE);
}

UINT
HcCodegen::NewTemp(VOID)
{
    UINT Value = Ir.NewValue(HcValueUndef);

    Group.resize(Ir.Values.size(), HC_NONE);
    return Value;
}

/* A key naming the register a value sits in before allocation */
UINT
HcCodegen::SourceKey(
    _In_ UINT Value)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];

    switch (Info.Kind)
    {
        case HcValueConst:
        case HcValueUndef:
            if (Value < Group.size() && Group[Value] != HC_NONE)
                return 0x10000000u | Group[Value];
            return 0;
        case HcValueInput:
            if (Info.Index != HC_NONE)
            {
                UINT Register = Info.Space == HC_SPACE_CONTROL_OUT ? Ir.Outputs[Info.Element].Register
                                : Info.Space == HC_SPACE_ICB       ? 0
                                                                   : Ir.Inputs[Info.Element].Register;
                auto Key = std::make_pair(Info.Index, (Info.Space << 16) | Register);
                auto Found = PointKeys.find(Key);

                if (Found == PointKeys.end())
                    Found = PointKeys.emplace(Key, 0x08000000u | (UINT)PointKeys.size()).first;
                return Found->second;
            }
            if (Info.Space == HC_SPACE_PATCH)
                return 0x50000000u | Ir.Patch[Info.Element].Register;
            if (Info.Space == HC_SPACE_CONTROL_OUT)
                return 0x60000000u | Ir.Outputs[Info.Element].Register | ((Info.Vertex + 1) << 12);
            if (Ir.Inputs[Info.Element].Special)
                return 0x30000000u | Info.Element;
            return 0x20000000u | (Info.Space << 24) | Ir.Inputs[Info.Element].Register | ((Info.Vertex + 1) << 12);
        case HcValueBuffer:
            if (Info.Index != HC_NONE)
            {
                auto Key = std::make_pair(Info.Index, 0x80000000u | (Info.Element << 16) | (Info.Offset / 16));
                auto Found = PointKeys.find(Key);

                if (Found == PointKeys.end())
                    Found = PointKeys.emplace(Key, 0x08000000u | (UINT)PointKeys.size()).first;
                return Found->second;
            }
            /* Registers of other buffers in a ConstantBuffer<T> array only share a key when it stays unique */
            if (Info.ArrayIndex != HC_NONE && Info.ArrayIndex != 0 && (Info.ArrayIndex > 0xFF || Info.Element > 0x3F))
                return 0x70000000u | Value;
            return 0x40000000u | (((Info.Element & 0x3F) | ((Info.ArrayIndex != HC_NONE ? Info.ArrayIndex : 0) << 6)) << 16) | (Info.Offset / 16);
        default:
            if (Value < Group.size() && Group[Value] != HC_NONE)
                return 0x10000000u | Group[Value];
            return 0x70000000u | Value;
    }
}

/* A relative index in a temp: the value itself, or a copy made where it is first needed */
UINT
HcCodegen::LocalIndex(
    _In_ UINT Index)
{
    UINT Temp = HC_NONE;
    std::vector<UINT> Wanted;

    Index = Ir.Resolve(Index);
    if (Allocatable(Index))
        return Index;

    Wanted = { HC_NONE, HC_NONE, Index };
    for (size_t Level = GatherScopes.size(); Level > 0 && Temp == HC_NONE; Level -= 1)
    {
        auto Found = GatherScopes[Level - 1].find(Wanted);

        if (Found != GatherScopes[Level - 1].end())
            Temp = Found->second[0];
    }
    if (Temp == HC_NONE)
    {
        HC_VINST Move;

        Temp = NewTemp();
        Group[Temp] = (UINT)Groups.size();
        Groups.emplace_back(std::vector<UINT>{ Temp });
        Move.Kind = HcVMove;
        Move.Dest.push_back(Temp);
        Move.Src.push_back(Index);
        Code.push_back(Move);
        if (!GatherScopes.empty())
            GatherScopes.back()[Wanted] = std::vector<UINT>{ Temp };
    }
    return Temp;
}

/* A relative read whose index sits in a temp */
UINT
HcCodegen::LocalPoint(
    _In_ UINT Value)
{
    UINT Temp;

    if (Ir.Values[Value].Index == HC_NONE)
        return Value;
    Temp = LocalIndex(Ir.Values[Value].Index);
    if (Temp == Ir.Resolve(Ir.Values[Value].Index))
        return Value;

    auto Copy = PointCopies.find(std::make_pair(Value, Temp));
    if (Copy != PointCopies.end())
        return Copy->second;

    UINT Local = Ir.NewValue(Ir.Values[Value].Kind);

    Ir.Values[Local] = Ir.Values[Value];
    Ir.Values[Local].Index = Temp;
    Group.resize(Ir.Values.size(), HC_NONE);
    PointCopies[std::make_pair(Value, Temp)] = Local;
    return Local;
}

/* Non lane instructions need each operand in one register */
VOID
HcCodegen::GatherOperands(
    _In_ UINT Index,
    _In_ BOOL LaneOp)
{
    /* Instructions may be added below, so always index afresh */
    UINT Start = 0;

    for (UINT Operand = 0; Operand < Ir.Insts[Index].ArgCount; Operand++)
    {
        UINT Width = Ir.Insts[Index].ArgWidth[Operand];
        UINT First = SourceKey(Ir.Insts[Index].Args[Start]);
        BOOL Mixed = FALSE;
        BOOL Modified = FALSE;
        BOOL AllConstant = TRUE;
        BOOL Double = HcIsDoubleOp(Ir.Insts[Index].Op) && HcTakesDouble(Ir.Insts[Index].Op, Operand);

        for (UINT Lane = 0; Lane < Width; Lane++)
        {
            UINT Value = Ir.Insts[Index].Args[Start + Lane];

            if (SourceKey(Value) != First)
                Mixed = TRUE;
            if (Ir.Values[Value].Kind != HcValueConst)
                AllConstant = FALSE;
            if (Ir.Insts[Index].Mods.size() > Start + Lane && Ir.Insts[Index].Mods[Start + Lane] != Ir.Insts[Index].Mods[Start])
            {
                Mixed = TRUE;
                Modified = TRUE;
            }
        }

        /* A lane op splits lanes with different modifiers instead. Lanes that are each a lone result share
           one register from the start, the way the reference coalesces a vector built from them */
        if (LaneOp && Mixed && !Modified)
        {
            BOOL Lone = TRUE;

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                UINT Value = Ir.Insts[Index].Args[Start + Lane];

                if (Ir.Values[Value].Kind != HcValueInst || Group[Value] == HC_NONE || Groups[Group[Value]].size() != 1 ||
                    Paired.count(Group[Value]))
                {
                    Lone = FALSE;
                }
                for (UINT Other = 0; Other < Lane; Other++)
                {
                    if (Ir.Insts[Index].Args[Start + Other] == Value)
                        Lone = FALSE;
                }
            }
            if (Lone)
            {
                UINT GroupId = (UINT)Groups.size();

                Groups.emplace_back();
                for (UINT Lane = 0; Lane < Width; Lane++)
                {
                    UINT Value = Ir.Insts[Index].Args[Start + Lane];

                    Groups[Group[Value]].clear();
                    Group[Value] = GroupId;
                    Groups[GroupId].push_back(Value);
                }
                Start += Width;
                continue;
            }
        }
        if (LaneOp && Modified)
        {
            Start += Width;
            continue;
        }

        /* Relative indices have to come from a temp register */
        UINT IndexOperands = ((Ir.Insts[Index].Indexed & HC_INDEX_RESOURCE) ? 1 : 0) + ((Ir.Insts[Index].Indexed & HC_INDEX_SAMPLER) ? 1 : 0);
        if ((((Ir.Insts[Index].Op == HcIrLoadCb || Ir.Insts[Index].Op == HcIrLoadIcb || Ir.Insts[Index].Op == HcIrLoadIndexable ||
               Ir.Insts[Index].Op == HcIrStoreIndexable || Ir.Insts[Index].Op == HcIrLoadThis) &&
              Operand == 0) ||
             (Ir.Insts[Index].Op == HcIrLoadCb && Operand == 1) ||
             Ir.Insts[Index].Op == HcIrLoadCbThis || Operand + IndexOperands >= Ir.Insts[Index].ArgCount) &&
            !Ir.IsConst(Ir.Insts[Index].Args[Start]))
        {
            HC_VALUE_KIND Kind = Ir.Values[Ir.Insts[Index].Args[Start]].Kind;

            if (Kind != HcValueInst && Kind != HcValuePhi)
            {
                Mixed = TRUE;
                AllConstant = FALSE;
            }
        }

        /* Double halves must sit in place in one register */
        if (Double && !Mixed && !AllConstant && !PairedInPlace(&Ir.Insts[Index].Args[Start], Width))
            Mixed = TRUE;

        /* The same lanes gathered earlier in a block that dominates this one are reused */
        std::vector<UINT> Wanted(Ir.Insts[Index].Args.begin() + Start, Ir.Insts[Index].Args.begin() + Start + Width);
        if (Mixed && !AllConstant)
        {
            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                if (Double)
                    Wanted.push_back(0x100);
                else if (LaneOp)
                    Wanted.push_back(0x200);
                else
                    Wanted.push_back(Ir.Insts[Index].Mods.size() > Start + Lane ? Ir.Insts[Index].Mods[Start + Lane] : 0);
            }

            BOOL Reused = FALSE;
            for (size_t Level = GatherScopes.size(); Level-- > 0 && !Reused;)
            {
                auto Found = GatherScopes[Level].find(Wanted);

                if (Found != GatherScopes[Level].end())
                {
                    for (UINT Lane = 0; Lane < Width; Lane++)
                    {
                        Ir.Insts[Index].Args[Start + Lane] = Found->second[Lane];
                        if (!Double && !LaneOp)
                            Ir.Insts[Index].Mods[Start + Lane] = 0;
                    }
                    Reused = TRUE;
                }
            }
            if (Reused)
            {
                Start += Width;
                continue;
            }
        }

        if (Mixed && !AllConstant)
        {
            std::vector<UINT> Copies;
            UINT GroupId = (UINT)Groups.size();
            HC_VINST Move;

            Groups.emplace_back();
            if (Double)
                Paired.insert(GroupId);

            /* A producer read only here writes straight into the gathered register */
            std::vector<BOOL> Direct(Width, FALSE);
            for (UINT Lane = 0; Lane < Width && !Double; Lane++)
            {
                UINT Value = Ir.Insts[Index].Args[Start + Lane];
                const HC_IR_VALUE& Info = Ir.Values[Value];
                BOOL Fits;

                if (Info.Kind != HcValueInst || Value >= IrUses.size() || IrUses[Value] != 1 || Group[Value] == HC_NONE ||
                    (Ir.Insts[Index].Mods.size() > Start + Lane && Ir.Insts[Index].Mods[Start + Lane] != 0))
                {
                    continue;
                }

                Fits = TRUE;
                for (UINT Member : Groups[Group[Value]])
                {
                    BOOL Seen = FALSE;

                    for (UINT Other = 0; Other < Width; Other++)
                    {
                        if (Ir.Insts[Index].Args[Start + Other] == Member)
                            Seen = TRUE;
                    }
                    if (!Seen || Member >= IrUses.size() || IrUses[Member] != 1)
                        Fits = FALSE;
                }
                Direct[Lane] = Fits;
            }

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                UINT Value = Ir.Insts[Index].Args[Start + Lane];

                if (Direct[Lane])
                {
                    std::vector<UINT>& Old = Groups[Group[Value]];

                    Old.erase(std::remove(Old.begin(), Old.end(), Value), Old.end());
                    Group[Value] = GroupId;
                    Groups[GroupId].push_back(Value);
                    Copies.push_back(Value);
                    continue;
                }

                UINT Temp = NewTemp();

                Group[Temp] = GroupId;
                Groups[GroupId].push_back(Temp);
                Copies.push_back(Temp);
            }

            Move.Kind = HcVMove;
            std::vector<UINT> MoveLanes;
            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                if (Direct[Lane])
                    continue;
                Move.Dest.push_back(Copies[Lane]);
                Move.Src.push_back(Ir.Insts[Index].Args[Start + Lane]);
                MoveLanes.push_back(Lane);
            }

            /* Keep the modifiers on the move; a double or a lane op keeps its own on the instruction */
            for (UINT Entry = 0; Entry < MoveLanes.size() && !Double && !LaneOp; Entry++)
            {
                UINT Lane = MoveLanes[Entry];

                if (Ir.Insts[Index].Mods.size() > Start + Lane && Ir.Insts[Index].Mods[Start + Lane] != 0)
                {
                    UINT Value = Move.Src[Entry];
                    HC_IR_INST Fix;
                    UINT FixId;
                    UINT Result;

                    Fix.Op = (Ir.Insts[Index].Mods[Start + Lane] & HC_MOD_ABS) ? HcIrAbs : HcIrNeg;
                    Fix.Width = 1;
                    Fix.ArgCount = 1;
                    Fix.ArgWidth[0] = 1;
                    Fix.Args.push_back(Value);
                    Fix.Mods.push_back((UCHAR)(Ir.Insts[Index].Mods[Start + Lane] & HC_MOD_NEG && Fix.Op == HcIrAbs ? HC_MOD_NEG : 0));
                    FixId = (UINT)Ir.Insts.size();
                    Ir.Insts.push_back(Fix);
                    Result = Ir.NewValue(HcValueInst);
                    Ir.Values[Result].Inst = FixId;
                    Ir.Values[Result].Lane = 0;
                    Ir.Insts[FixId].Result[0] = Result;
                    Group.resize(Ir.Values.size(), HC_NONE);
                    Group[Result] = (UINT)Groups.size();
                    Groups.emplace_back(std::vector<UINT>{ Result });

                    HC_VINST Pre;
                    Pre.Kind = HcVOp;
                    Pre.Inst = FixId;
                    Code.push_back(Pre);
                    Move.Src[Entry] = Result;
                    Ir.Insts[Index].Mods[Start + Lane] = 0;
                }
            }

            Code.push_back(Move);
            for (UINT Lane = 0; Lane < Width; Lane++)
                Ir.Insts[Index].Args[Start + Lane] = Copies[Lane];
            if (!GatherScopes.empty())
                GatherScopes.back()[Wanted] = Copies;
        }

        Start += Width;
    }
}

/* Do these lanes, low and high halves of doubles, already sit where a double operand can read them */
BOOL
HcCodegen::PairedInPlace(
    _In_ const UINT* Lanes,
    _In_ UINT Count)
{
    for (UINT Lane = 0; Lane + 1 < Count; Lane += 2)
    {
        const HC_IR_VALUE& Low = Ir.Values[Lanes[Lane]];
        const HC_IR_VALUE& High = Ir.Values[Lanes[Lane + 1]];

        if (Low.Kind == HcValueBuffer)
        {
            if (High.Kind != HcValueBuffer || (Low.Offset & 7) != 0 || High.Offset != Low.Offset + 4)
                return FALSE;
            continue;
        }

        UINT Owner = Lanes[Lane] < Group.size() ? Group[Lanes[Lane]] : HC_NONE;

        if (Owner == HC_NONE || !Paired.count(Owner) || Lanes[Lane + 1] >= Group.size() || Group[Lanes[Lane + 1]] != Owner)
            return FALSE;

        const std::vector<UINT>& Members = Groups[Owner];
        auto Found = std::find(Members.begin(), Members.end(), Lanes[Lane]);
        size_t Position = Found - Members.begin();

        if (Found == Members.end() || (Position & 1) != 0 || Position + 1 >= Members.size() || Members[Position + 1] != Lanes[Lane + 1])
            return FALSE;
    }
    return TRUE;
}

VOID
HcCodegen::EmitPhiMoves(
    _In_ const std::vector<HC_IR_PHI>& Phis,
    _In_ UINT Input)
{
    HC_VINST Move;

    for (const HC_IR_PHI& Phi : Phis)
    {
        if (Input >= Phi.Inputs.size())
            continue;
        if (Ir.Resolve(Phi.Inputs[Input]) == Phi.Result)
            continue;
        Move.Dest.push_back(Phi.Result);
        Move.Src.push_back(LocalPoint(Phi.Inputs[Input]));
    }

    if (Move.Dest.empty())
        return;

    /* Sources that are destinations of the same copy go through temps first */
    std::set<UINT> Targets(Move.Dest.begin(), Move.Dest.end());
    for (size_t Index = 0; Index < Move.Src.size(); Index++)
    {
        if (Targets.count(Move.Src[Index]) && Move.Src[Index] != Move.Dest[Index])
        {
            HC_VINST Save;
            UINT Temp = NewTemp();

            Group[Temp] = (UINT)Groups.size();
            Groups.emplace_back(std::vector<UINT>{ Temp });
            Save.Kind = HcVMove;
            Save.Dest.push_back(Temp);
            Save.Src.push_back(Move.Src[Index]);
            Code.push_back(Save);
            Move.Src[Index] = Temp;
        }
    }

    Move.Kind = HcVMove;
    Code.push_back(Move);
}

VOID
HcCodegen::LoopEdgeMoves(
    _In_ UINT LoopNode,
    _In_ UINT Edge,
    _In_ BOOL Exit)
{
    HC_IR_NODE& Loop = Ir.Nodes[LoopNode];

    if (Exit)
        EmitPhiMoves(Loop.ExitPhis, Edge);
    else
        EmitPhiMoves(Loop.Phis, Edge + 1);
}

/* Gives the instructions queued since First the site when they have none yet */
VOID
HcCodegen::MarkSites(
    _In_ size_t First,
    _In_ UINT Site)
{
    for (size_t Index = First; Index < Code.size(); Index++)
    {
        if (Code[Index].Site == HC_NONE)
            Code[Index].Site = Site;
    }
}

/*
 * Orders a block without control flow like the reference: roots in program order, each after its inputs, cheapest
 * input first. A producer whose last pending reader becomes ready is followed by that reader.
 */
BOOL
HcCodegen::Schedule(
    _In_ UINT Block)
{
    struct HC_SCHED_ITEM
    {
        UINT Node = HC_NONE;
        std::vector<UINT> Parents;
        std::vector<UINT> Children;
        INT Weight = 0;
        UINT Mark = HC_NONE;
        BOOL Done = FALSE;
        BOOL Root = FALSE;
    };
    std::vector<HC_SCHED_ITEM> Items;
    std::vector<UINT> ItemOf(Ir.Insts.size(), HC_NONE);
    std::vector<UINT> Dead;
    std::vector<UINT> Order;
    std::vector<UINT> Depth;
    std::vector<UINT> ElementOf;
    std::function<VOID(UINT, UINT, UINT&)> MarkAncestors;
    std::function<VOID(UINT)> Place;
    std::function<VOID(UINT)> FollowLoneChild;
    BOOL WritesMemory = FALSE;
    BOOL ReadsMemory = FALSE;

    /* Shader models 1 to 3 order their outputs differently; double halves are kept as they were lowered */
    if (Target.Stage == 'h' || Target.Stage == 'g' || Target.LegacyMajor != 0 || Ir.Doubles || !Ir.Indexables.empty())
        return FALSE;

    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        const HC_IR_NODE& Node = Ir.Nodes[NodeId];

        if (Node.Kind != HcNodeInst)
            return FALSE;

        const HC_IR_INST& Inst = Ir.Insts[Node.Inst];

        if (Inst.Dead)
        {
            Dead.push_back(NodeId);
            continue;
        }
        switch (Inst.Op)
        {
            case HcIrStoreUavTyped:
            case HcIrStoreRaw:
            case HcIrStoreStructured:
            case HcIrAtomic:
            case HcIrImmAtomic:
            case HcIrAllocCounter:
            case HcIrConsumeCounter:
            case HcIrSync:
                WritesMemory = TRUE;
                break;

            case HcIrLdUavTyped:
                ReadsMemory = TRUE;
                break;

            case HcIrLdRaw:
            case HcIrLdStructured:
                if (Inst.Resource != HC_NONE &&
                    (Ir.Resources[Inst.Resource].Shared || HcIsUavType(Ir.Resources[Inst.Resource].Type)))
                {
                    ReadsMemory = TRUE;
                }
                break;

            default:
                break;
        }
        ItemOf[Node.Inst] = (UINT)Items.size();
        Items.emplace_back();
        Items.back().Node = NodeId;
    }
    /* Loads could pass the stores before them */
    if (WritesMemory && ReadsMemory)
        return FALSE;

    auto AddParent = [&](UINT Item, UINT Value) {
        const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Value)];

        if (Info.Kind == HcValueInst && ItemOf[Info.Inst] != HC_NONE)
            Items[Item].Parents.push_back(ItemOf[Info.Inst]);
        if (Info.Index != HC_NONE)
        {
            const HC_IR_VALUE& Index = Ir.Values[Ir.Resolve(Info.Index)];

            if (Index.Kind == HcValueInst && ItemOf[Index.Inst] != HC_NONE)
                Items[Item].Parents.push_back(ItemOf[Index.Inst]);
        }
    };

    for (UINT Item = 0; Item < Items.size(); Item++)
    {
        for (UINT Arg : Ir.Insts[Ir.Nodes[Items[Item].Node].Inst].Args)
            AddParent(Item, Arg);
    }

    /* Each output element is one copy at the end in register order, after any earlier copy into the same register */
    {
        std::vector<UINT> Elements;
        UINT Previous = HC_NONE;
        UINT PreviousElement = HC_NONE;

        for (const HC_IR_OUTPUT& Write : *WriteList)
        {
            if (std::find(Elements.begin(), Elements.end(), Write.Element) == Elements.end())
                Elements.push_back(Write.Element);
        }
        std::stable_sort(Elements.begin(), Elements.end(), [&](UINT Left, UINT Right) {
            const HC_IR_ELEMENT& A = (*OutList)[Left];
            const HC_IR_ELEMENT& B = (*OutList)[Right];

            if (A.Register != B.Register)
                return A.Register < B.Register;
            return A.FirstComponent < B.FirstComponent;
        });
        for (UINT Element : Elements)
        {
            UINT Item = (UINT)Items.size();

            Items.emplace_back();
            ElementOf.resize(Items.size(), HC_NONE);
            ElementOf[Item] = Element;
            for (const HC_IR_OUTPUT& Write : *WriteList)
            {
                if (Write.Element != Element)
                    continue;
                AddParent(Item, Write.Value);
                if (Write.Index != HC_NONE)
                    AddParent(Item, Write.Index);
            }
            if (Previous != HC_NONE && (*OutList)[PreviousElement].Register == (*OutList)[Element].Register)
                Items[Item].Parents.push_back(Previous);
            Previous = Item;
            PreviousElement = Element;
        }
    }

    for (UINT Item = 0; Item < Items.size(); Item++)
    {
        std::vector<UINT>& Parents = Items[Item].Parents;

        std::sort(Parents.begin(), Parents.end());
        Parents.erase(std::unique(Parents.begin(), Parents.end()), Parents.end());
        for (UINT Parent : Parents)
            Items[Parent].Children.push_back(Item);
    }

    /* Very long chains are cut into separate roots */
    Depth.assign(Items.size(), 0);
    for (UINT Item = 0; Item < Items.size(); Item++)
    {
        for (UINT Parent : Items[Item].Parents)
            Depth[Item] = std::max(Depth[Item], Depth[Parent] + 1);
        if (Depth[Item] > 128)
        {
            Depth[Item] = 0;
            Items[Item].Root = TRUE;
        }
        if (Items[Item].Children.empty())
            Items[Item].Root = TRUE;
    }

    MarkAncestors = [&](UINT Item, UINT Owner, UINT& Count) {
        for (;;)
        {
            if (Items[Item].Mark == Owner)
                return;
            Count++;
            Items[Item].Mark = Owner;
            if (Items[Item].Parents.size() != 1)
            {
                for (UINT Parent : Items[Item].Parents)
                    MarkAncestors(Parent, Owner, Count);
                return;
            }
            Item = Items[Item].Parents[0];
        }
    };

    Place = [&](UINT Item) {
        std::vector<UINT>& Parents = Items[Item].Parents;

        if (Items[Item].Done)
            return;

        /* Cost of an input: pending work over its tree that reads finished values lowers it, pending
           work elsewhere that reads into its tree raises it */
        for (UINT Parent : Parents)
        {
            UINT Count = 0;
            INT Score = 0;

            MarkAncestors(Parent, Parent, Count);
            for (const HC_SCHED_ITEM& Other : Items)
            {
                if (Other.Done)
                    continue;
                for (UINT Input : Other.Parents)
                {
                    if (Other.Mark == Parent)
                    {
                        if (Items[Input].Done)
                            Score -= 0x10000;
                    }
                    else if (Items[Input].Mark == Parent)
                    {
                        Score += 0x10000;
                    }
                }
            }
            Items[Parent].Weight = Score / (INT)(Count + 1);
        }
        std::sort(Parents.begin(), Parents.end(), [&](UINT Left, UINT Right) {
            if (Items[Left].Weight != Items[Right].Weight)
                return Items[Left].Weight < Items[Right].Weight;
            return Left < Right;
        });
        for (UINT Index = 0; Index < Parents.size(); Index++)
            Place(Parents[Index]);
        if (Items[Item].Done)
            return;
        Items[Item].Done = TRUE;
        Order.push_back(Item);
        for (UINT Index = 0; Index < Items[Item].Parents.size(); Index++)
            FollowLoneChild(Items[Item].Parents[Index]);
    };

    FollowLoneChild = [&](UINT Item) {
        UINT Pending = HC_NONE;

        for (UINT Child : Items[Item].Children)
        {
            if (Items[Child].Done)
                continue;
            if (Pending != HC_NONE)
                return;
            Pending = Child;
        }
        if (Pending == HC_NONE)
            return;
        for (UINT Parent : Items[Pending].Parents)
        {
            if (!Items[Parent].Done)
                return;
        }
        Place(Pending);
        FollowLoneChild(Pending);
    };

    {
        std::vector<UINT> Roots;

        for (UINT Item = 0; Item < Items.size(); Item++)
        {
            if (Items[Item].Root)
                Roots.push_back(Item);
        }
        for (UINT Root : Roots)
            Place(Root);
    }

    Ir.Blocks[Block].Nodes.clear();
    OutputSlots.clear();
    NextOutputSlot = 0;
    for (UINT Item : Order)
    {
        if (Items[Item].Node != HC_NONE)
            Ir.Blocks[Block].Nodes.push_back(Items[Item].Node);
        else
            OutputSlots.emplace_back((UINT)Ir.Blocks[Block].Nodes.size(), ElementOf[Item]);
    }
    Ir.Blocks[Block].Nodes.insert(Ir.Blocks[Block].Nodes.end(), Dead.begin(), Dead.end());
    ScheduledBlock = Block;
    return TRUE;
}

/* Writes the output elements of a scheduled block that go after its first Before nodes */
VOID
HcCodegen::PlaceOutputs(
    _In_ UINT Before)
{
    while (NextOutputSlot < OutputSlots.size() && OutputSlots[NextOutputSlot].first <= Before)
    {
        HC_VINST Entry;

        Entry.Kind = HcVOutput;
        Entry.Site = Ir.ReturnSite;
        for (UINT Index = 0; Index < WriteList->size(); Index++)
        {
            if ((*WriteList)[Index].Element != OutputSlots[NextOutputSlot].second)
                continue;
            Entry.Dest.push_back(Index);
            Entry.Src.push_back(LocalPoint((*WriteList)[Index].Value));
        }
        if (!Entry.Dest.empty())
            Code.push_back(Entry);
        NextOutputSlot++;
    }
}

VOID
HcCodegen::Linearize(
    _In_ UINT Block)
{
    GatherScopes.emplace_back();
    LinearizeNodes(Block);
    GatherScopes.pop_back();
}

VOID
HcCodegen::LinearizeNodes(
    _In_ UINT Block)
{
    UINT Position = 0;

    if (Block == ScheduledBlock)
        PlaceOutputs(0);
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        HC_IR_NODE& Node = Ir.Nodes[NodeId];
        HC_VINST Entry;
        size_t First = Code.size();

        switch (Node.Kind)
        {
            case HcNodeInst:
            {
                HC_IR_INST& Inst = Ir.Insts[Node.Inst];

                if (Inst.Dead)
                    break;
                for (UINT Lane = 0; Lane < Ir.Insts[Node.Inst].Args.size(); Lane++)
                    Ir.Insts[Node.Inst].Args[Lane] = LocalPoint(Ir.Insts[Node.Inst].Args[Lane]);
                /* Emit writes each output with its own moves, so its operands may come from anywhere; a vector
                   lane op reads each operand from one register like the reference, gathering lanes built from parts */
                if (!HcIsLaneOp(Inst.Op) && Inst.Op != HcIrEmit)
                    GatherOperands(Node.Inst, FALSE);
                else if (HcIsLaneOp(Inst.Op) && Inst.Width > 1 && Target.LegacyMajor == 0 &&
                         !(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION))
                {
                    GatherOperands(Node.Inst, TRUE);
                }
                Entry.Kind = HcVOp;
                Entry.Inst = Node.Inst;
                Entry.Site = Inst.Site;
                Code.push_back(Entry);
                break;
            }

            case HcNodeIf:
            {
                UINT Condition = Ir.Resolve(Node.Condition);

                if (Ir.IsConst(Condition))
                {
                    BOOL Taken = (Ir.ConstBits(Condition) != 0) != (Node.OnZero != FALSE);

                    Linearize(Taken ? Node.Then : Node.Else);
                    EmitPhiMoves(Node.Phis, Taken ? 0 : 1);
                    break;
                }

                Entry.Kind = HcVIf;
                Entry.Src.push_back(Condition);
                Entry.OnZero = Node.OnZero;
                Code.push_back(Entry);
                Linearize(Node.Then);
                {
                    size_t Merge = Code.size();

                    EmitPhiMoves(Node.Phis, 0);
                    MarkSites(Merge, Node.EndSite);
                }

                {
                    size_t Mark = Code.size();
                    HC_VINST Else;

                    Else.Kind = HcVElse;
                    Code.push_back(Else);
                    Linearize(Node.Else);
                    {
                        size_t Merge = Code.size();

                        EmitPhiMoves(Node.Phis, 1);
                        MarkSites(Merge, Node.EndSite);
                    }
                    if (Code.size() == Mark + 1)
                        Code.pop_back();
                }

                Entry = HC_VINST();
                Entry.Kind = HcVEndIf;
                Code.push_back(Entry);
                break;
            }

            case HcNodeLoop:
            {
                size_t Start;
                BOOL EndsWithBreak = FALSE;

                /* A switch runs its body once, so it needs no back edge ranges */
                if (Node.Switch)
                {
                    Entry.Kind = HcVSwitch;
                    Entry.Inst = NodeId;
                    Entry.Src.push_back(Ir.Resolve(Node.Condition));
                    Code.push_back(Entry);
                    Linearize(Node.Body);
                    Entry = HC_VINST();
                    Entry.Kind = HcVEndSwitch;
                    Entry.Inst = NodeId;
                    Code.push_back(Entry);
                    break;
                }

                EmitPhiMoves(Node.Phis, 0);
                Start = Code.size();
                Entry.Kind = HcVLoop;
                Entry.Inst = NodeId;
                Code.push_back(Entry);
                Linearize(Node.Body);

                if (!Ir.Blocks[Node.Body].Nodes.empty())
                {
                    HC_IR_NODE& Last = Ir.Nodes[Ir.Blocks[Node.Body].Nodes.back()];

                    if (Last.Kind == HcNodeBreak && Last.Loop == NodeId)
                        EndsWithBreak = TRUE;
                }

                /* The last back edge is the fall through at the end of the body */
                if (!EndsWithBreak && Node.BackEdges > 0)
                    EmitPhiMoves(Node.Phis, Node.BackEdges);

                Entry = HC_VINST();
                Entry.Kind = HcVEndLoop;
                Entry.Inst = NodeId;
                Code.push_back(Entry);
                LoopRanges.emplace_back((UINT)Start, (UINT)Code.size() - 1);
                break;
            }

            case HcNodeBreak:
                LoopEdgeMoves(Node.Loop, Node.Edge, TRUE);
                Entry.Kind = HcVBreak;
                Code.push_back(Entry);
                break;

            case HcNodeCase:
                Entry.Kind = Node.CaseDefault ? HcVDefault : HcVCase;
                Entry.Inst = Node.CaseValue;
                Code.push_back(Entry);
                break;

            case HcNodeCall:
            {
                /* The bodies are laid out one after the other so registers live across the call stay put */
                UINT Index = Node.Condition != HC_NONE ? Ir.Resolve(Node.Condition) : HC_NONE;
                UINT FirstSite = Ir.Interfaces[Node.Inst].Sites[Node.Edge];
                UINT CallId = NodeId;

                if (Index != HC_NONE && Ir.Values[Index].Kind != HcValueInst && Ir.Values[Index].Kind != HcValuePhi)
                {
                    HC_VINST Move;
                    UINT Temp = NewTemp();

                    Group[Temp] = (UINT)Groups.size();
                    Groups.emplace_back(std::vector<UINT>{ Temp });
                    Move.Kind = HcVMove;
                    Move.Dest.push_back(Temp);
                    Move.Src.push_back(Index);
                    Code.push_back(Move);
                    Index = Temp;
                }

                Entry.Kind = HcVCall;
                Entry.Inst = CallId;
                if (Index != HC_NONE)
                    Entry.Src.push_back(Index);
                Code.push_back(Entry);
                for (UINT Class = 0; Class < Ir.Nodes[CallId].Bodies.size(); Class++)
                {
                    HC_VINST Mark;

                    Mark.Kind = HcVBody;
                    Mark.Inst = FirstSite + Class;
                    Code.push_back(Mark);
                    Linearize(Ir.Nodes[CallId].Bodies[Class]);
                    EmitPhiMoves(Ir.Nodes[CallId].Phis, Class);
                    Mark = HC_VINST();
                    Mark.Kind = HcVBodyEnd;
                    Code.push_back(Mark);
                }
                Entry = HC_VINST();
                Entry.Kind = HcVCallEnd;
                Code.push_back(Entry);
                break;
            }

            case HcNodeBreakIf:
                LoopEdgeMoves(Node.Loop, Node.Edge, TRUE);
                Entry.Kind = HcVBreakC;
                Entry.Src.push_back(Ir.Resolve(Node.Condition));
                Entry.OnZero = Node.OnZero;
                Code.push_back(Entry);
                break;

            case HcNodeContinue:
                LoopEdgeMoves(Node.Loop, Node.Edge, FALSE);
                Entry.Kind = HcVContinue;
                Code.push_back(Entry);
                break;

            case HcNodeContinueIf:
            {
                /* Back edge copies must not run when the loop goes on, so wrap them */
                HC_VINST If;

                If.Kind = HcVIf;
                If.Src.push_back(Ir.Resolve(Node.Condition));
                If.OnZero = Node.OnZero;
                Code.push_back(If);
                LoopEdgeMoves(Node.Loop, Node.Edge, FALSE);
                Entry.Kind = HcVContinue;
                Code.push_back(Entry);
                Entry = HC_VINST();
                Entry.Kind = HcVEndIf;
                Code.push_back(Entry);
                break;
            }

            default:
                break;
        }

        MarkSites(First, Node.Kind == HcNodeInst ? Ir.Insts[Node.Inst].Site : Node.Site);
        if (Block == ScheduledBlock)
            PlaceOutputs(++Position);
    }
}

/* Register allocation */

VOID
HcCodegen::Allocate(VOID)
{
    std::vector<UINT> First(Ir.Values.size(), HC_NONE);
    std::vector<UINT> Last(Ir.Values.size(), 0);
    std::vector<UINT> FirstDef(Ir.Values.size(), HC_NONE);
    std::vector<UINT> FirstUse(Ir.Values.size(), HC_NONE);
    std::vector<UINT> OutputUse(Ir.Values.size(), HC_NONE);

    Uses.assign(Ir.Values.size(), 0);
    Location.assign(Ir.Values.size(), HC_LOC());
    Placed.assign(Ir.Values.size(), FALSE);

    auto Touch = [&](UINT Value, UINT Position, BOOL Def) {
        if (Value >= First.size())
            return;
        if (First[Value] == HC_NONE || Position < First[Value])
            First[Value] = Position;
        if (Position > Last[Value])
            Last[Value] = Position;
        if (Def)
        {
            if (FirstDef[Value] == HC_NONE)
                FirstDef[Value] = Position;
        }
        else
        {
            Uses[Value]++;
            if (FirstUse[Value] == HC_NONE)
                FirstUse[Value] = Position;
        }
    };

    for (UINT Position = 0; Position < Code.size(); Position++)
    {
        HC_VINST& Entry = Code[Position];

        if (Entry.Kind == HcVOp)
        {
            HC_IR_INST& Inst = Ir.Insts[Entry.Inst];

            for (UINT Arg : Inst.Args)
            {
                Touch(Arg, Position, FALSE);
                if (Ir.Values[Arg].Index != HC_NONE)
                    Touch(Ir.Values[Arg].Index, Position, FALSE);
            }
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                if (Inst.Result[Lane] != HC_NONE)
                    Touch(Inst.Result[Lane], Position, TRUE);
            }
            continue;
        }

        for (UINT Value : Entry.Src)
        {
            Touch(Value, Position, FALSE);
            if (Ir.Values[Value].Index != HC_NONE)
                Touch(Ir.Values[Value].Index, Position, FALSE);
        }

        /* Output writes list write numbers, not values; instanced ones read the instance index */
        if (Entry.Kind == HcVOutput)
        {
            for (UINT Write : Entry.Dest)
            {
                if (Write < WriteIndex.size() && WriteIndex[Write] != HC_NONE)
                    Touch(WriteIndex[Write], Position, FALSE);
            }
            continue;
        }
        for (UINT Value : Entry.Dest)
            Touch(Value, Position, TRUE);
    }

    /* Loops stretch values that cross their bounds or carry over between trips */
    for (UINT Round = 0; Round < 2; Round++)
    {
        for (auto& Range : LoopRanges)
        {
            for (UINT Value = 0; Value < First.size(); Value++)
            {
                if (First[Value] == HC_NONE)
                    continue;
                if (Last[Value] < Range.first || First[Value] > Range.second)
                    continue;

                BOOL Outside = First[Value] < Range.first || Last[Value] > Range.second;
                BOOL Carried = FirstUse[Value] != HC_NONE && FirstDef[Value] != HC_NONE && FirstUse[Value] <= FirstDef[Value] &&
                               Allocatable(Value);

                if (Outside || Carried)
                {
                    First[Value] = std::min(First[Value], Range.first);
                    Last[Value] = std::max(Last[Value], Range.second);
                }
            }
        }
    }

    /* Results whose only reader is one output component write straight to it */
    std::vector<UINT> OutputRegister(Ir.Values.size(), HC_NONE);
    std::vector<UINT> OutputComponent(Ir.Values.size(), 0);

    for (const HC_VINST& Entry : Code)
    {
        if (Entry.Kind != HcVOutput)
            continue;
        for (size_t Index = 0; Index < Entry.Src.size(); Index++)
        {
            const HC_IR_OUTPUT& Write = (*WriteList)[Entry.Dest[Index]];
            const HC_IR_ELEMENT& Element = (*OutList)[Write.Element];

            if (Write.Index != HC_NONE)
                continue;
            OutputRegister[Entry.Src[Index]] = Element.Register == HC_NONE ? 0xFFFF0000u | Write.Element : Element.Register;
            OutputComponent[Entry.Src[Index]] = Element.FirstComponent + Write.Component;
        }
    }

    /* A double half nobody reads still gets its register next to the other half */
    for (UINT GroupId : Paired)
    {
        std::vector<UINT>& Lanes = Groups[GroupId];

        for (size_t Lane = 0; Lane + 1 < Lanes.size(); Lane += 2)
        {
            UINT Low = Lanes[Lane];
            UINT High = Lanes[Lane + 1];

            if (First[Low] == HC_NONE && First[High] != HC_NONE)
            {
                First[Low] = First[High];
                Last[Low] = std::max(Last[Low], First[High]);
            }
            else if (First[High] == HC_NONE && First[Low] != HC_NONE)
            {
                First[High] = First[Low];
                Last[High] = std::max(Last[High], First[Low]);
            }
        }
    }

    for (UINT GroupId = 0; GroupId < Groups.size(); GroupId++)
    {
        std::vector<UINT>& Lanes = Groups[GroupId];
        BOOL Direct = !Lanes.empty() && !Paired.count(GroupId);
        UINT Register = HC_NONE;

        for (UINT Value : Lanes)
        {
            const HC_IR_VALUE& Info = Ir.Values[Value];

            if (Info.Kind != HcValueInst || Uses[Value] != 1 || OutputRegister[Value] == HC_NONE)
            {
                Direct = FALSE;
                break;
            }
            if (Register == HC_NONE)
                Register = OutputRegister[Value];
            else if (Register != OutputRegister[Value])
                Direct = FALSE;
            if (Ir.Insts[Info.Inst].Op == HcIrSin || Ir.Insts[Info.Inst].Op == HcIrCos ||
                Ir.Insts[Info.Inst].Op == HcIrUDiv || Ir.Insts[Info.Inst].Op == HcIrURem ||
                Ir.Insts[Info.Inst].Op == HcIrIMul)
            {
                Direct = Direct && TRUE;
            }
        }

        /* Lanes of one value written to one component twice cannot share */
        if (Direct)
        {
            std::set<UINT> Components;

            for (UINT Value : Lanes)
            {
                if (!Components.insert(OutputComponent[Value]).second)
                    Direct = FALSE;
            }
        }

        if (!Direct)
            continue;

        for (UINT Value : Lanes)
        {
            HC_LOC Where;

            if (OutputRegister[Value] >= 0xFFFF0000u)
            {
                const HC_IR_ELEMENT& Element = (*OutList)[OutputRegister[Value] & 0xFFFF];

                Where.File = Element.SystemValue == D3D_NAME_DEPTH                 ? D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH
                             : Element.SystemValue == D3D_NAME_COVERAGE            ? D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK
                             : Element.SystemValue == D3D_NAME_DEPTH_GREATER_EQUAL ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL
                             : Element.SystemValue == D3D_NAME_DEPTH_LESS_EQUAL    ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL
                                                                                   : HC_OPERAND_STENCIL_REF;
                Where.Index = 0;
            }
            else
            {
                Where.File = D3D10_SB_OPERAND_TYPE_OUTPUT;
                Where.Index = OutputRegister[Value];
            }
            Where.Component = OutputComponent[Value];
            Location[Value] = Where;
            Placed[Value] = TRUE;
        }
    }

    /* Linear scan over groups ordered by where they start */
    std::vector<UINT> Order;
    std::vector<UINT> GroupStart(Groups.size(), HC_NONE);

    for (UINT GroupId = 0; GroupId < Groups.size(); GroupId++)
    {
        for (UINT Value : Groups[GroupId])
        {
            if (First[Value] != HC_NONE)
                GroupStart[GroupId] = std::min(GroupStart[GroupId], First[Value]);
        }
        if (GroupStart[GroupId] != HC_NONE && !Groups[GroupId].empty() && !Placed[Groups[GroupId][0]])
            Order.push_back(GroupId);
    }

    std::stable_sort(Order.begin(), Order.end(), [&](UINT Left, UINT Right) { return GroupStart[Left] < GroupStart[Right]; });

    std::vector<std::array<UINT, 4>> Busy;

    /* An instruction that stays one token can write over sources it reads for the last time */
    auto SingleInstruction = [&](UINT GroupId) -> BOOL {
        const HC_IR_VALUE& Info = Ir.Values[Groups[GroupId][0]];
        const HC_IR_INST* Inst;

        if (Info.Kind != HcValueInst || Info.Inst >= Ir.Insts.size())
            return FALSE;
        Inst = &Ir.Insts[Info.Inst];
        if (!HcIsLaneOp(Inst->Op))
            return Inst->Op >= HcIrDp2 && Inst->Op <= HcIrLoadIndexable;
        for (UINT Operand = 0; Operand < Inst->ArgCount; Operand++)
        {
            UINT First = SourceKey(Inst->Args[Operand * Inst->Width]);
            UCHAR Mod = Inst->Mods.size() > Operand * Inst->Width ? Inst->Mods[Operand * Inst->Width] : 0;

            for (UINT Lane = 1; Lane < Inst->Width; Lane++)
            {
                UINT Index = Operand * Inst->Width + Lane;

                if (SourceKey(Inst->Args[Index]) != First || (Inst->Mods.size() > Index && Inst->Mods[Index] != Mod))
                    return FALSE;
            }
        }
        return TRUE;
    };

    for (UINT GroupId : Order)
    {
        std::vector<UINT>& Lanes = Groups[GroupId];
        UINT Start = GroupStart[GroupId];
        std::vector<UINT> Live;
        BOOL Share = SingleInstruction(GroupId);

        for (UINT Value : Lanes)
        {
            if (First[Value] != HC_NONE)
                Live.push_back(Value);
        }

        if (Live.empty())
            continue;
        if (Live.size() > 4)
        {
            Diag.Error(nullptr, 4500, "internal error: a value group wider than a register");
            return;
        }

        for (UINT Register = 0;; Register++)
        {
            UINT FreeMask = 0;
            UINT FreeCount = 0;

            if (Register >= Busy.size())
                Busy.push_back({ 0, 0, 0, 0 });

            for (UINT Component = 0; Component < 4; Component++)
            {
                if (Busy[Register][Component] == 0 || Busy[Register][Component] - 1 < Start ||
                    (Share && Busy[Register][Component] - 1 == Start))
                {
                    FreeMask |= 1u << Component;
                    FreeCount++;
                }
            }

            if (FreeCount < Live.size())
                continue;

            /* Doubles take x and y or z and w */
            if (Paired.count(GroupId))
            {
                std::vector<UINT> Halves;

                for (UINT Pair = 0; Pair < 2; Pair++)
                {
                    if ((FreeMask >> (Pair * 2) & 3) == 3)
                        Halves.push_back(Pair * 2);
                }
                if (Halves.size() * 2 < Live.size())
                    continue;
                for (size_t Lane = 0; Lane < Live.size(); Lane++)
                {
                    UINT Slot = Halves[Lane / 2] + (UINT)(Lane & 1);

                    Location[Live[Lane]].File = D3D10_SB_OPERAND_TYPE_TEMP;
                    Location[Live[Lane]].Index = Register;
                    Location[Live[Lane]].Component = Slot;
                    Placed[Live[Lane]] = TRUE;
                    Busy[Register][Slot] = Last[Live[Lane]] + 1;
                }
                Temps = std::max(Temps, Register + 1);
                break;
            }

            UINT Component = 0;
            for (UINT Value : Live)
            {
                while (!(FreeMask & (1u << Component)))
                    Component++;
                Location[Value].File = D3D10_SB_OPERAND_TYPE_TEMP;
                Location[Value].Index = Register;
                Location[Value].Component = Component;
                Placed[Value] = TRUE;
                Busy[Register][Component] = Last[Value] + 1;
                Component++;
            }

            Temps = std::max(Temps, Register + 1);
            break;
        }
    }
}

HC_LOC
HcCodegen::Where(
    _In_ UINT Value)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];
    HC_LOC Location2;

    if (Value < Placed.size() && Placed[Value])
        return Location[Value];

    switch (Info.Kind)
    {
        case HcValueConst:
            Location2.File = D3D10_SB_OPERAND_TYPE_IMMEDIATE32;
            Location2.Bits = Info.Bits;
            return Location2;
        case HcValueInput:
        {
            if (Info.Space == HC_SPACE_ICB)
            {
                Location2.File = D3D10_SB_OPERAND_TYPE_IMMEDIATE_CONSTANT_BUFFER;
                Location2.Component = Info.Offset;
                Location2.PointIndex = Info.Index;
                return Location2;
            }

            /* Patch constants and control point outputs index other element lists */
            const HC_IR_ELEMENT& Element = Info.Space == HC_SPACE_PATCH         ? Ir.Patch[Info.Element]
                                           : Info.Space == HC_SPACE_CONTROL_OUT ? Ir.Outputs[Info.Element]
                                                                                : Ir.Inputs[Info.Element];

            if (Element.Special && Info.Space != HC_SPACE_PATCH && Info.Space != HC_SPACE_CONTROL_OUT)
            {
                std::string Name = Element.Name;

                for (CHAR& Letter : Name)
                    Letter = (CHAR)toupper((UCHAR)Letter);
                Location2.File = Name == "SV_DISPATCHTHREADID" ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID
                                 : Name == "SV_GROUPID"        ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID
                                 : Name == "SV_GROUPTHREADID"  ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP
                                 : Name == "SV_GROUPINDEX"     ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED
                                 : Name == "SV_GSINSTANCEID"   ? D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID
                                 : Name == "SV_DOMAINLOCATION" ? D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT
                                 : Name == "SV_PRIMITIVEID"    ? D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID
                                 : Name == "VFORKINSTANCEID"   ? D3D11_SB_OPERAND_TYPE_INPUT_FORK_INSTANCE_ID
                                 : Name == "VJOININSTANCEID"   ? D3D11_SB_OPERAND_TYPE_INPUT_JOIN_INSTANCE_ID
                                                               : D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID;
                Location2.Component = Info.Offset;
                return Location2;
            }

            if (Info.Space == HC_SPACE_PATCH)
            {
                const HC_IR_ELEMENT& Constant = Ir.Patch[Info.Element];

                Location2.File = D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT;
                Location2.Index = Constant.Register;
                Location2.Component = Constant.FirstComponent + Info.Offset;
                return Location2;
            }
            if (Info.Space == HC_SPACE_CONTROL_OUT)
            {
                const HC_IR_ELEMENT& Point = Ir.Outputs[Info.Element];

                Location2.File = D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT;
                Location2.Index = Point.Register;
                Location2.Component = Point.FirstComponent + Info.Offset;
                Location2.Vertex = Info.Vertex;
                Location2.Register = Info.Vertex + 1;
                Location2.PointIndex = Info.Index;
                return Location2;
            }

            Location2.File = Info.Space == HC_SPACE_CONTROL_IN ? D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT
                                                               : D3D10_SB_OPERAND_TYPE_INPUT;
            Location2.Index = Element.Register;
            Location2.Component = Element.FirstComponent + Info.Offset;
            Location2.Vertex = Info.Vertex;
            Location2.Register = Info.Vertex + 1;
            Location2.PointIndex = Info.Index;
            return Location2;
        }
        case HcValueBuffer:
            Location2.File = D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER;
            Location2.Index = Out.BufferSlot[Info.Element] + (Info.ArrayIndex != HC_NONE ? Info.ArrayIndex : 0);
            Location2.Range = Out.BufferRange.size() > Info.Element ? Out.BufferRange[Info.Element] : 0;
            Location2.Register = Info.Offset / 16;
            Location2.Component = (Info.Offset / 4) & 3;
            Location2.PointIndex = Info.Index;
            return Location2;
        default:
            Location2.File = D3D10_SB_OPERAND_TYPE_IMMEDIATE32;
            Location2.Bits = 0;
            return Location2;
    }
}

/* Token emission */

VOID
HcCodegen::Begin(
    _In_ UINT Opcode)
{
    Stack.push_back((UINT)Instruction.size());
    Instruction.push_back(ENCODE_D3D10_SB_OPCODE_TYPE(Opcode));
    CountStat(Opcode);
}

VOID
HcCodegen::End(VOID)
{
    UINT Start = Stack.back();

    Stack.pop_back();
    Instruction[Start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH((UINT)Instruction.size() - Start);
}

static UINT
HcIndexDimension(
    _In_ D3D10_SB_OPERAND_TYPE File)
{
    if (File == HC_OPERAND_STENCIL_REF)
        return D3D10_SB_OPERAND_INDEX_0D;

    switch (File)
    {
        case D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER:
            return D3D10_SB_OPERAND_INDEX_2D;
        case D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH:
        case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP:
        case D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED:
        case D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT:
        case D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID:
        case D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID:
        case D3D11_SB_OPERAND_TYPE_INPUT_FORK_INSTANCE_ID:
        case D3D11_SB_OPERAND_TYPE_INPUT_JOIN_INSTANCE_ID:
            return D3D10_SB_OPERAND_INDEX_0D;
        default:
            return D3D10_SB_OPERAND_INDEX_1D;
    }
}

static BOOL
HcIsScalarFile(
    _In_ D3D10_SB_OPERAND_TYPE File)
{
    return File == D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH || File == D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK ||
           File == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL || File == D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL ||
           File == HC_OPERAND_STENCIL_REF || File == D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED ||
           File == D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID || File == D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID ||
           File == D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID;
}

VOID
HcCodegen::DestRegister(
    _In_ const HC_LOC& Location2,
    _In_ UINT Mask)
{
    UINT Dimension = HcIndexDimension(Location2.File);

    if (HcIsScalarFile(Location2.File))
    {
        Instruction.push_back(HcOperandToken(Location2.File, Dimension) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_1_COMPONENT));
        return;
    }

    if (Location2.PointIndex != HC_NONE)
    {
        /* An instanced phase's output register picked by the instance index */
        Instruction.push_back(HcOperandToken(Location2.File, Dimension) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                              (Mask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT) |
                              ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                  0, Location2.Index != 0 ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE
                                                          : D3D10_SB_OPERAND_INDEX_RELATIVE));
        if (Location2.Index != 0)
            Instruction.push_back(Location2.Index);
        RelativeIndex(Location2.PointIndex);
        return;
    }

    Instruction.push_back(HcOperandToken(Location2.File, Dimension) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                          (Mask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT));
    if (Dimension >= D3D10_SB_OPERAND_INDEX_1D)
        Instruction.push_back(Location2.Index);
}

VOID
HcCodegen::DestNull(VOID)
{
    Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_NULL, D3D10_SB_OPERAND_INDEX_0D) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
}

VOID
HcCodegen::ImmediateScalar(
    _In_ UINT Bits)
{
    Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_IMMEDIATE32, D3D10_SB_OPERAND_INDEX_0D) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_1_COMPONENT));
    Instruction.push_back(Bits);
}

/* A source operand reading Values into the destination components listed */
VOID
HcCodegen::RelativeIndex(
    _In_ UINT Value)
{
    HC_LOC Index = Where(Value);

    if (Index.File == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
        Index.File = D3D10_SB_OPERAND_TYPE_TEMP;
    Instruction.push_back(HcOperandToken(Index.File, HcIndexDimension(Index.File)) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(Index.Component));
    if (HcIndexDimension(Index.File) == D3D10_SB_OPERAND_INDEX_1D)
        Instruction.push_back(Index.Index);
    else if (HcIndexDimension(Index.File) == D3D10_SB_OPERAND_INDEX_2D)
    {
        Instruction.push_back(Index.Index);
        Instruction.push_back(Index.Register);
    }
}

VOID
HcCodegen::Source(
    _In_ const std::vector<UINT>& Values,
    _In_ const std::vector<UINT>& DestComponents,
    _In_ UCHAR Modifier,
    _In_ BOOL ScalarSelect)
{
    HC_LOC First = Where(Values[0]);
    UINT Token;
    UINT Dimension;
    UINT Swizzle[4];
    D3D10_SB_OPERAND_MODIFIER Mod = D3D10_SB_OPERAND_MODIFIER_NONE;

    if (Modifier == HC_MOD_NEG)
        Mod = D3D10_SB_OPERAND_MODIFIER_NEG;
    else if (Modifier == HC_MOD_ABS)
        Mod = D3D10_SB_OPERAND_MODIFIER_ABS;
    else if (Modifier == (HC_MOD_NEG | HC_MOD_ABS))
        Mod = D3D10_SB_OPERAND_MODIFIER_ABSNEG;

    if (First.File == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
    {
        UINT Bits[4] = {};

        if (ScalarSelect || Values.size() == 1 && DestComponents.size() == 1)
        {
            ImmediateScalar(Where(Values[0]).Bits);
            return;
        }

        for (size_t Lane = 0; Lane < Values.size(); Lane++)
            Bits[DestComponents[Lane]] = Where(Values[Lane]).Bits;
        Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_IMMEDIATE32, D3D10_SB_OPERAND_INDEX_0D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT));
        for (UINT Lane = 0; Lane < 4; Lane++)
            Instruction.push_back(Bits[Lane]);
        return;
    }

    Dimension = HcIndexDimension(First.File);
    if (First.Vertex != HC_NONE)
        Dimension = D3D10_SB_OPERAND_INDEX_2D;
    if (Sm51 && First.File == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER)
        Dimension = D3D10_SB_OPERAND_INDEX_3D;
    if (HcIsScalarFile(First.File))
    {
        Token = HcOperandToken(First.File, Dimension) | ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_1_COMPONENT);
    }
    else if (ScalarSelect)
    {
        Token = HcOperandToken(First.File, Dimension) | ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(First.Component);
    }
    else
    {
        for (UINT Lane = 0; Lane < 4; Lane++)
            Swizzle[Lane] = First.Component;
        for (size_t Lane = 0; Lane < Values.size(); Lane++)
            Swizzle[DestComponents[Lane]] = Where(Values[Lane]).Component;
        Token = HcOperandToken(First.File, Dimension) | ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Swizzle[0], Swizzle[1], Swizzle[2], Swizzle[3]);
    }

    if (First.PointIndex != HC_NONE && First.File == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER)
    {
        Token |= ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
            Dimension == D3D10_SB_OPERAND_INDEX_3D ? 2 : 1,
            First.Register != 0 ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE : D3D10_SB_OPERAND_INDEX_RELATIVE);
    }
    else if (First.PointIndex != HC_NONE)
    {
        UINT Offset = First.Vertex != HC_NONE ? First.Vertex : First.Index;

        Token |= ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
            0, Offset != 0 ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE : D3D10_SB_OPERAND_INDEX_RELATIVE);
    }

    if (Mod != D3D10_SB_OPERAND_MODIFIER_NONE)
    {
        Instruction.push_back(Token | ENCODE_D3D10_SB_OPERAND_EXTENDED(1));
        Instruction.push_back(ENCODE_D3D10_SB_EXTENDED_OPERAND_TYPE(D3D10_SB_EXTENDED_OPERAND_MODIFIER) |
                              ENCODE_D3D10_SB_EXTENDED_OPERAND_MODIFIER(Mod));
    }
    else
    {
        Instruction.push_back(Token);
    }

    if (Dimension == D3D10_SB_OPERAND_INDEX_1D && First.PointIndex != HC_NONE)
    {
        if (First.Index != 0)
            Instruction.push_back(First.Index);
        RelativeIndex(First.PointIndex);
    }
    else if (Dimension == D3D10_SB_OPERAND_INDEX_1D)
        Instruction.push_back(First.Index);
    else if (Dimension == D3D10_SB_OPERAND_INDEX_2D && First.Vertex != HC_NONE)
    {
        if (First.PointIndex == HC_NONE || First.Vertex != 0)
            Instruction.push_back(First.Vertex);
        if (First.PointIndex != HC_NONE)
            RelativeIndex(First.PointIndex);
        Instruction.push_back(First.Index);
    }
    else if (Dimension == D3D10_SB_OPERAND_INDEX_2D)
    {
        Instruction.push_back(First.Index);
        if (First.PointIndex == HC_NONE || First.Register != 0)
            Instruction.push_back(First.Register);
        if (First.PointIndex != HC_NONE)
            RelativeIndex(First.PointIndex);
    }
    else if (Dimension == D3D10_SB_OPERAND_INDEX_3D)
    {
        Instruction.push_back(First.Range);
        Instruction.push_back(First.Index);
        if (First.PointIndex == HC_NONE || First.Register != 0)
            Instruction.push_back(First.Register);
        if (First.PointIndex != HC_NONE)
            RelativeIndex(First.PointIndex);
    }
}

VOID
HcCodegen::SourceScalar(
    _In_ UINT Value)
{
    Source(std::vector<UINT>{ Value }, std::vector<UINT>{ 0 }, 0, TRUE);
}

VOID
HcCodegen::ResourceOperand(
    _In_ D3D10_SB_OPERAND_TYPE Type,
    _In_opt_ const HC_IR_RESOURCE* Info,
    _In_opt_ const UCHAR* Swizzle,
    _In_ UINT Index,
    _In_ BOOL NonUniform)
{
    if (Swizzle == nullptr)
    {
        BindingOperand(Type, Info, ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT), Index, NonUniform);
        return;
    }
    BindingOperand(Type, Info,
                   ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                       ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                       ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Swizzle[0], Swizzle[1], Swizzle[2], Swizzle[3]),
                   Index, NonUniform);
}

/* A t#, s#, u# or g# operand with its component selection; shader model 5.1 adds the range and a run time index */
VOID
HcCodegen::BindingOperand(
    _In_ D3D10_SB_OPERAND_TYPE Type,
    _In_opt_ const HC_IR_RESOURCE* Info,
    _In_ UINT Selection,
    _In_ UINT Index,
    _In_ BOOL NonUniform)
{
    BOOL Ranged = Sm51 && Type != D3D11_SB_OPERAND_TYPE_THREAD_GROUP_SHARED_MEMORY && (Info == nullptr || !Info->Shared);
    UINT Token = HcOperandToken(Type, Ranged ? D3D10_SB_OPERAND_INDEX_2D : D3D10_SB_OPERAND_INDEX_1D) | Selection;

    if (Ranged && Index != HC_NONE)
        Token |= ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(1, D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE);
    if (NonUniform)
        Token |= ENCODE_D3D10_SB_OPERAND_EXTENDED(1);
    Instruction.push_back(Token);
    if (NonUniform)
    {
        Instruction.push_back(ENCODE_D3D10_SB_EXTENDED_OPERAND_TYPE(D3D10_SB_EXTENDED_OPERAND_MODIFIER) |
                              HC_OPERAND_NON_UNIFORM);
    }
    if (Ranged)
        Instruction.push_back(Info != nullptr ? Info->Range : 0);
    Instruction.push_back(Info != nullptr ? Info->Slot : 0);
    if (Ranged && Index != HC_NONE)
        RelativeIndex(Index);
}

/* A shader model 5.1 range in a declaration: id, first and last register */
VOID
HcCodegen::RangeDeclaration(
    _In_ D3D10_SB_OPERAND_TYPE Type,
    _In_ UINT Range,
    _In_ UINT Slot,
    _In_ UINT Last,
    _In_ UINT Components)
{
    Instruction.push_back(HcOperandToken(Type, D3D10_SB_OPERAND_INDEX_3D) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(Components == 4 ? D3D10_SB_OPERAND_4_COMPONENT
                                                                                 : D3D10_SB_OPERAND_0_COMPONENT) |
                          (Components == 4 ? ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                                                 D3D10_SB_OPERAND_4_COMPONENT_NOSWIZZLE
                                           : 0));
    Instruction.push_back(Range);
    Instruction.push_back(Slot);
    Instruction.push_back(Last);
}

/* this[Slot] or this[Index + Slot], one component */
VOID
HcCodegen::ThisOperand(
    _In_ UINT Slot,
    _In_ UINT Component,
    _In_ UINT Index)
{
    Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_THIS_POINTER, D3D10_SB_OPERAND_INDEX_1D) |
                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(Component) |
                          ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                              0, Index != HC_NONE ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE : D3D10_SB_OPERAND_INDEX_IMMEDIATE32));
    Instruction.push_back(Slot);
    if (Index != HC_NONE)
        RelativeIndex(Index);
}

/* Function bodies, the function table of each class behind an interface variable, and the interfaces */
VOID
HcCodegen::EmitInterfaceDeclarations(VOID)
{
    for (UINT Id = 0; Id < Ir.FunctionBodies; Id++)
    {
        Begin(D3D11_SB_OPCODE_DCL_FUNCTION_BODY);
        Instruction.push_back(Id);
        End();
    }

    for (const HC_IR_INTERFACE& Interface : Ir.Interfaces)
    {
        for (UINT Class = 0; Class < Interface.Classes.size(); Class++)
        {
            Begin(D3D11_SB_OPCODE_DCL_FUNCTION_TABLE);
            Instruction.push_back(Interface.FirstTable + Class);
            Instruction.push_back((UINT)Interface.Sites.size());
            for (UINT Site : Interface.Sites)
                Instruction.push_back(Site + Class);
            End();
        }
    }

    for (const HC_IR_INTERFACE& Interface : Ir.Interfaces)
    {
        Begin(D3D11_SB_OPCODE_DCL_INTERFACE);
        if (Interface.Dynamic)
            Instruction.back() |= ENCODE_D3D11_SB_INTERFACE_INDEXED_BIT(1);
        Instruction.push_back(Interface.Variable->Offset);
        Instruction.push_back((UINT)Interface.Sites.size());
        Instruction.push_back((Interface.Variable->Size << 16) | (UINT)Interface.Classes.size());
        for (UINT Class = 0; Class < Interface.Classes.size(); Class++)
            Instruction.push_back(Interface.FirstTable + Class);
        End();
    }
}

/* Lane ops split into one instruction per set of lanes that read the same registers */
VOID
HcCodegen::EmitLaneOp(
    _In_ UINT Index,
    _In_ UINT Opcode)
{
    HC_IR_INST& Inst = Ir.Insts[Index];
    std::vector<UINT> Lanes;
    std::vector<BOOL> Done(Inst.Width, FALSE);

    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
    {
        if (Inst.Result[Lane] != HC_NONE && Placed[Inst.Result[Lane]])
            Lanes.push_back(Lane);
    }

    auto Key = [&](UINT Lane, UINT Operand) -> UINT64 {
        UINT Value = Inst.Args[Operand * Inst.Width + Lane];
        HC_LOC Loc = Where(Value);
        UINT64 Mod = Inst.Mods.size() > Operand * Inst.Width + Lane ? Inst.Mods[Operand * Inst.Width + Lane] : 0;

        if (Loc.File == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            return 0xFFFFFFFFull | (Mod << 40);
        return ((UINT64)Loc.File << 48) | ((UINT64)Loc.Index << 24) | Loc.Register | (Mod << 40);
    };

    for (UINT Seed : Lanes)
    {
        std::vector<UINT> Group2;
        UINT Mask = 0;

        if (Done[Seed])
            continue;

        for (UINT Lane : Lanes)
        {
            BOOL Fits = !Done[Lane];

            for (UINT Operand = 0; Operand < Inst.ArgCount && Fits; Operand++)
            {
                if (Key(Lane, Operand) != Key(Seed, Operand))
                    Fits = FALSE;
            }

            if (Fits)
            {
                Group2.push_back(Lane);
                Done[Lane] = TRUE;
            }
        }

        std::vector<UINT> Components;
        HC_LOC DestLoc = Where(Inst.Result[Group2[0]]);

        for (UINT Lane : Group2)
        {
            UINT Component = Where(Inst.Result[Lane]).Component;

            Components.push_back(Component);
            Mask |= 1u << Component;
        }

        /* Ordering lanes by component keeps swizzles aligned */
        Begin(Opcode);
        if (Inst.Saturate || Inst.Op == HcIrSat)
            Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_SATURATE(1);

        if (Inst.Op == HcIrSin)
        {
            DestRegister(DestLoc, Mask);
            DestNull();
        }
        else if (Inst.Op == HcIrCos || Inst.Op == HcIrURem || Inst.Op == HcIrIMul)
        {
            DestNull();
            DestRegister(DestLoc, Mask);
        }
        else if (Inst.Op == HcIrUDiv)
        {
            DestRegister(DestLoc, Mask);
            DestNull();
        }
        else
        {
            DestRegister(DestLoc, Mask);
        }

        std::vector<UINT> Ordered = Group2;
        BOOL Swap;

        std::sort(Ordered.begin(), Ordered.end(),
                  [&](UINT Left, UINT Right) { return Where(Inst.Result[Left]).Component < Where(Inst.Result[Right]).Component; });
        Swap = SwapOperands(Inst, Ordered);
        for (UINT Slot = 0; Slot < Inst.ArgCount; Slot++)
        {
            UINT Operand = Swap && Slot < 2 ? 1 - Slot : Slot;
            std::vector<UINT> Values;
            UCHAR Modifier = 0;

            for (UINT Lane : Group2)
                Values.push_back(Inst.Args[Operand * Inst.Width + Lane]);
            if (Inst.Mods.size() > Operand * Inst.Width + Group2[0])
                Modifier = Inst.Mods[Operand * Inst.Width + Group2[0]];
            if (Inst.Op == HcIrNeg)
                Modifier ^= HC_MOD_NEG;
            else if (Inst.Op == HcIrAbs)
                Modifier |= HC_MOD_ABS;

            /* A reciprocal divides a four component 1.0 */
            if (Operand == 0 && HcIsReciprocal(Ir, Inst) && Where(Values[0]).File == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            {
                Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_IMMEDIATE32, D3D10_SB_OPERAND_INDEX_0D) |
                                      ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT));
                for (UINT Lane = 0; Lane < 4; Lane++)
                    Instruction.push_back(0x3F800000u);
                continue;
            }

            Source(Values, Components, Modifier, Components.size() == 1);
        }
        End();
    }
}

/* A double source: Slots holds the low and high half for each of the two operand positions */
VOID
HcCodegen::DoubleSource(
    _In_ const UINT* Slots,
    _In_ UCHAR Modifier)
{
    UINT First = Slots[0] != HC_NONE ? 0 : 2;
    BOOL Constant = TRUE;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        if (Slots[Lane] != HC_NONE && Where(Slots[Lane]).File != D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
            Constant = FALSE;
    }

    if (Constant)
    {
        Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_IMMEDIATE64, D3D10_SB_OPERAND_INDEX_0D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT));
        for (UINT Lane = 0; Lane < 4; Lane++)
            Instruction.push_back(Slots[Lane] != HC_NONE ? Where(Slots[Lane]).Bits : 0);
        return;
    }

    std::vector<UINT> Values;
    std::vector<UINT> Components;

    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        Values.push_back(Slots[Slots[Lane] != HC_NONE ? Lane : First + (Lane & 1)]);
        Components.push_back(Lane);
    }
    Source(Values, Components, Modifier, FALSE);
}

VOID
HcCodegen::EmitDouble(
    _In_ UINT Index)
{
    HC_IR_INST& Inst = Ir.Insts[Index];
    BOOL Wide = HcMakesDouble(Inst.Op);
    UINT Count = Wide ? Inst.Width / 2 : Inst.Width;
    std::vector<UINT> Order;
    UINT Mask = 0;
    UINT Opcode;
    HC_LOC DestLoc;

    switch (Inst.Op)
    {
        case HcIrDAdd:
            Opcode = D3D11_SB_OPCODE_DADD;
            break;
        case HcIrDMul:
            Opcode = D3D11_SB_OPCODE_DMUL;
            break;
        case HcIrDMin:
            Opcode = D3D11_SB_OPCODE_DMIN;
            break;
        case HcIrDMax:
            Opcode = D3D11_SB_OPCODE_DMAX;
            break;
        case HcIrDDiv:
            Opcode = D3D11_1_SB_OPCODE_DDIV;
            break;
        case HcIrDFma:
            Opcode = D3D11_1_SB_OPCODE_DFMA;
            break;
        case HcIrDRcp:
            Opcode = D3D11_1_SB_OPCODE_DRCP;
            break;
        case HcIrDEq:
            Opcode = D3D11_SB_OPCODE_DEQ;
            break;
        case HcIrDNe:
            Opcode = D3D11_SB_OPCODE_DNE;
            break;
        case HcIrDLt:
            Opcode = D3D11_SB_OPCODE_DLT;
            break;
        case HcIrDGe:
            Opcode = D3D11_SB_OPCODE_DGE;
            break;
        case HcIrDMovc:
            Opcode = D3D11_SB_OPCODE_DMOVC;
            break;
        case HcIrDtoF:
            Opcode = D3D11_SB_OPCODE_DTOF;
            break;
        case HcIrFtoD:
            Opcode = D3D11_SB_OPCODE_FTOD;
            break;
        case HcIrDtoI:
            Opcode = D3D11_1_SB_OPCODE_DTOI;
            break;
        case HcIrDtoU:
            Opcode = D3D11_1_SB_OPCODE_DTOU;
            break;
        case HcIrItoD:
            Opcode = D3D11_1_SB_OPCODE_ITOD;
            break;
        case HcIrUtoD:
            Opcode = D3D11_1_SB_OPCODE_UTOD;
            break;
        default:
            Opcode = D3D11_SB_OPCODE_DMOV;
            break;
    }

    /* Results in destination order: doubles by register half, 32 bit results by component */
    for (UINT Item = 0; Item < Count; Item++)
    {
        UINT Value = Inst.Result[Wide ? Item * 2 : Item];

        if (Value != HC_NONE && Placed[Value])
            Order.push_back(Item);
    }
    if (Order.empty())
        return;
    std::stable_sort(Order.begin(), Order.end(), [&](UINT Left, UINT Right) {
        return Where(Inst.Result[Wide ? Left * 2 : Left]).Component < Where(Inst.Result[Wide ? Right * 2 : Right]).Component;
    });

    DestLoc = Where(Inst.Result[Wide ? Order[0] * 2 : Order[0]]);
    for (UINT Item : Order)
    {
        UINT Component = Where(Inst.Result[Wide ? Item * 2 : Item]).Component;

        Mask |= Wide ? 3u << Component : 1u << Component;
    }

    Begin(Opcode);
    if (Inst.Op == HcIrDSat)
        Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_SATURATE(1);
    DestRegister(DestLoc, Mask);

    for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
    {
        UINT Start = Ir.ArgStart(Inst, Operand);
        UCHAR Modifier = Inst.Mods.size() > Start ? Inst.Mods[Start] : 0;
        UINT Slot[4] = { HC_NONE, HC_NONE, HC_NONE, HC_NONE };

        if (Inst.Op == HcIrDNeg)
            Modifier ^= HC_MOD_NEG;
        else if (Inst.Op == HcIrDAbs)
            Modifier |= HC_MOD_ABS;

        /* Destination half p reads operand positions 2p and 2p + 1 */
        for (size_t Position = 0; Position < Order.size(); Position++)
        {
            UINT Item = Order[Position];
            UINT Pair = Wide ? Where(Inst.Result[Item * 2]).Component / 2 : (UINT)Position;

            if (HcTakesDouble(Inst.Op, Operand))
            {
                Slot[Pair * 2] = Inst.Args[Start + Item * 2];
                Slot[Pair * 2 + 1] = Inst.Args[Start + Item * 2 + 1];
            }
            else
            {
                Slot[Pair] = Inst.Args[Start + Item];
            }
        }

        if (HcTakesDouble(Inst.Op, Operand))
        {
            DoubleSource(Slot, Modifier);
            continue;
        }

        /* A 32 bit operand gives one component per double */
        {
            std::vector<UINT> Values;
            std::vector<UINT> Components;
            UINT Fill = Slot[0] != HC_NONE ? Slot[0] : Slot[1];

            if (Order.size() == 1 && Inst.Op != HcIrDMovc)
            {
                SourceScalar(Fill);
                continue;
            }
            for (UINT Lane = 0; Lane < 4; Lane++)
            {
                Values.push_back(Lane < 2 && Slot[Lane] != HC_NONE ? Slot[Lane] : Fill);
                Components.push_back(Lane);
            }
            Source(Values, Components, Modifier, FALSE);
        }
    }
    End();
}

VOID
HcCodegen::EmitMove(
    _In_ const std::vector<UINT>& Dest,
    _In_ const std::vector<UINT>& Src)
{
    std::vector<BOOL> Done(Dest.size(), FALSE);

    for (size_t Seed = 0; Seed < Dest.size(); Seed++)
    {
        std::vector<size_t> Lanes;
        std::vector<UINT> Components;
        std::vector<UINT> Values;
        HC_LOC DestLoc;
        HC_LOC SourceLoc;
        UINT Mask = 0;

        if (Done[Seed] || !Placed[Dest[Seed]])
            continue;

        DestLoc = Where(Dest[Seed]);
        SourceLoc = Where(Src[Seed]);
        for (size_t Lane = Seed; Lane < Dest.size(); Lane++)
        {
            HC_LOC Other;
            HC_LOC OtherSource;

            if (Done[Lane] || !Placed[Dest[Lane]])
                continue;
            Other = Where(Dest[Lane]);
            OtherSource = Where(Src[Lane]);
            if (Other.File != DestLoc.File || Other.Index != DestLoc.Index || Other.PointIndex != DestLoc.PointIndex)
                continue;
            if (OtherSource.File != SourceLoc.File || OtherSource.Index != SourceLoc.Index ||
                OtherSource.Register != SourceLoc.Register || OtherSource.PointIndex != SourceLoc.PointIndex ||
                OtherSource.Vertex != SourceLoc.Vertex)
            {
                continue;
            }
            if (Mask & (1u << Other.Component))
                continue;

            Lanes.push_back(Lane);
            Done[Lane] = TRUE;
            Mask |= 1u << Other.Component;
            Components.push_back(Other.Component);
            Values.push_back(Src[Lane]);
        }

        /* Moves onto themselves vanish */
        BOOL Same = TRUE;
        for (size_t Index = 0; Index < Lanes.size(); Index++)
        {
            HC_LOC From = Where(Values[Index]);

            if (From.File != DestLoc.File || From.Index != DestLoc.Index || From.Component != Components[Index])
                Same = FALSE;
        }
        if (Same)
            continue;

        Begin(D3D10_SB_OPCODE_MOV);
        DestRegister(DestLoc, Mask);
        Source(Values, Components, 0, Components.size() == 1);
        End();
    }
}

VOID
HcCodegen::EmitOp(
    _In_ UINT Index)
{
    HC_IR_INST& Inst = Ir.Insts[Index];
    UINT Opcode = HcOpcodeOf(Inst.Op);
    std::vector<UINT> Lanes;
    std::vector<UINT> Components;
    UINT Mask = 0;
    HC_LOC DestLoc;
    UCHAR Swizzle[4] = { 0, 1, 2, 3 };
    HC_IR_RESOURCE* Resource = Inst.Resource != HC_NONE ? &Ir.Resources[Inst.Resource] : nullptr;
    HC_IR_RESOURCE* Sampler = Inst.Sampler != HC_NONE ? &Ir.Resources[Inst.Sampler] : nullptr;
    /* Run time array indices follow the operands the opcode itself takes */
    UINT OwnOperands = Inst.ArgCount;
    UINT SamplerAt = HC_NONE;
    UINT ResourceAt = HC_NONE;
    BOOL ResourceVaries = (Inst.NonUniform & HC_INDEX_RESOURCE) != 0;
    BOOL SamplerVaries = (Inst.NonUniform & HC_INDEX_SAMPLER) != 0;

    if (Inst.Indexed & HC_INDEX_SAMPLER)
        SamplerAt = Inst.Args[Ir.ArgStart(Inst, --OwnOperands)];
    if (Inst.Indexed & HC_INDEX_RESOURCE)
        ResourceAt = Inst.Args[Ir.ArgStart(Inst, --OwnOperands)];

    if (HcIsLaneOp(Inst.Op))
    {
        EmitLaneOp(Index, Opcode);
        return;
    }
    if (HcIsDoubleOp(Inst.Op))
    {
        EmitDouble(Index);
        return;
    }

    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
    {
        if (Inst.Result[Lane] != HC_NONE && Placed[Inst.Result[Lane]])
        {
            Lanes.push_back(Lane);
            Components.push_back(Where(Inst.Result[Lane]).Component);
            Mask |= 1u << Where(Inst.Result[Lane]).Component;
        }
    }

    if (!Lanes.empty())
    {
        BOOL Fill = FALSE;

        DestLoc = Where(Inst.Result[Lanes[0]]);
        for (UINT Component = 0; Component < 4; Component++)
            Swizzle[Component] = (UCHAR)Lanes[0];
        for (size_t Lane = 0; Lane < Lanes.size(); Lane++)
            Swizzle[Components[Lane]] = (UCHAR)Inst.Swizzle[Lanes[Lane]];

        /* Texture reads that write some components select the rest in order where nothing is written */
        switch (Inst.Op)
        {
            case HcIrSample:
            case HcIrSampleL:
            case HcIrSampleB:
            case HcIrSampleD:
            case HcIrLd:
            case HcIrLdMs:
            case HcIrResInfo:
                Fill = Lanes.size() < 4;
                break;
            default:
                break;
        }
        if (Fill)
        {
            UINT Taken = 0;
            UINT Next = 0;

            for (size_t Lane = 0; Lane < Lanes.size(); Lane++)
                Taken |= 1u << Inst.Swizzle[Lanes[Lane]];
            for (UINT Component = 0; Component < 4; Component++)
            {
                if (Mask & (1u << Component))
                    continue;
                while (Taken & (1u << Next))
                    Next++;
                Swizzle[Component] = (UCHAR)Next++;
            }
        }
    }

    /* The rasterizer stands in for a resource when the render target's samples are asked for */
    auto RasterizerOperand = [&](const UCHAR* Selected) {
        Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_RASTERIZER, D3D10_SB_OPERAND_INDEX_0D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Selected[0], Selected[1], Selected[2], Selected[3]));
    };

    /* Operand values for the n-th argument, laid out from x */
    auto Operand = [&](UINT Which) -> std::vector<UINT> {
        UINT Start = Ir.ArgStart(Inst, Which);

        return std::vector<UINT>(Inst.Args.begin() + Start, Inst.Args.begin() + Start + Inst.ArgWidth[Which]);
    };
    auto Linear = [](UINT Count) -> std::vector<UINT> {
        std::vector<UINT> Components2;

        for (UINT Index2 = 0; Index2 < Count; Index2++)
            Components2.push_back(Index2);
        return Components2;
    };
    auto ModOf = [&](UINT Which) -> UCHAR {
        UINT Start = Ir.ArgStart(Inst, Which);

        return Inst.Mods.size() > Start ? Inst.Mods[Start] : 0;
    };
    auto Address = [&](UINT Which) {
        std::vector<UINT> Values = Operand(Which);

        Source(Values, Linear((UINT)Values.size()), ModOf(Which), FALSE);
    };
    /* Offsets, and on SM5 the resource dimension and return type, go in extended opcode tokens */
    auto TextureOffsets = [&]() {
        std::vector<UINT> Extended;

        if (Inst.Offsets[0] != 0 || Inst.Offsets[1] != 0 || Inst.Offsets[2] != 0 ||
            ((Inst.Aux2 & 0x80000000u) && Inst.Op != HcIrLdStructured && Inst.Op != HcIrLdRaw))
        {
            Extended.push_back(ENCODE_D3D10_SB_EXTENDED_OPCODE_TYPE(D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS) |
                               ENCODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_U, Inst.Offsets[0]) |
                               ENCODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_V, Inst.Offsets[1]) |
                               ENCODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_W, Inst.Offsets[2]));
        }

        /* Shader model 5.1 names the range in the operand and leaves these tokens out */
        if (Sm5 && !Sm51 && Resource != nullptr && !Resource->Shared)
        {
            static const UINT Dimensions[] = {
                D3D10_SB_RESOURCE_DIMENSION_UNKNOWN,       D3D10_SB_RESOURCE_DIMENSION_BUFFER,
                D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURE1DARRAY,
                D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DARRAY,
                D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMS,   D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMSARRAY,
                D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE,
                D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBEARRAY,
            };
            BOOL Structured = Resource->Stride != 0;
            BOOL Raw = Resource->Type == D3D_SIT_BYTEADDRESS || Resource->Type == D3D_SIT_UAV_RWBYTEADDRESS;
            UINT Dimension = Structured ? D3D11_SB_RESOURCE_DIMENSION_STRUCTURED_BUFFER
                             : Raw      ? D3D11_SB_RESOURCE_DIMENSION_RAW_BUFFER
                                        : Dimensions[Resource->Dimension];
            UINT Return = Structured || Raw ? D3D10_SB_RETURN_TYPE_MIXED : (UINT)Resource->ReturnType;

            Extended.push_back(ENCODE_D3D10_SB_EXTENDED_OPCODE_TYPE(D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_DIMENSION(Dimension) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_DIMENSION_STRUCTURE_STRIDE(Structured ? Resource->Stride : 0));
            Extended.push_back(ENCODE_D3D10_SB_EXTENDED_OPCODE_TYPE(D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_RETURN_TYPE(Return, 0) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_RETURN_TYPE(Return, 1) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_RETURN_TYPE(Return, 2) |
                               ENCODE_D3D11_SB_EXTENDED_RESOURCE_RETURN_TYPE(Return, 3));
        }

        if (Extended.empty())
            return;
        Instruction.back() |= ENCODE_D3D10_SB_OPCODE_EXTENDED(1);
        for (size_t Index = 0; Index < Extended.size(); Index++)
            Instruction.push_back(Extended[Index] | ENCODE_D3D10_SB_OPCODE_EXTENDED(Index + 1 < Extended.size()));
    };
    auto ResourceSlot = [&](HC_IR_RESOURCE* Info) -> UINT { return Info != nullptr ? Info->Slot : 0; };
    auto UavFile = [&](HC_IR_RESOURCE* Info) -> D3D10_SB_OPERAND_TYPE {
        if (Info != nullptr && Info->Shared)
            return D3D11_SB_OPERAND_TYPE_THREAD_GROUP_SHARED_MEMORY;
        return Info != nullptr && HcIsUavType(Info->Type) ? D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW
                                                                    : D3D10_SB_OPERAND_TYPE_RESOURCE;
    };

    switch (Inst.Op)
    {
        case HcIrDp2:
        case HcIrDp3:
        case HcIrDp4:
            if (Lanes.empty())
                return;
            Begin(Inst.Op == HcIrDp2 ? D3D10_SB_OPCODE_DP2 : Inst.Op == HcIrDp3 ? D3D10_SB_OPCODE_DP3 : D3D10_SB_OPCODE_DP4);
            if (Inst.Saturate)
                Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_SATURATE(1);
            DestRegister(DestLoc, Mask);
            Address(0);
            Address(1);
            End();
            return;

        case HcIrSample:
        case HcIrSampleL:
        case HcIrSampleB:
        case HcIrSampleD:
        case HcIrSampleC:
        case HcIrSampleCLz:
        case HcIrGather4:
        case HcIrGather4C:
        case HcIrLod:
        {
            static const UINT Opcodes[] = {
                D3D10_SB_OPCODE_SAMPLE,   D3D10_SB_OPCODE_SAMPLE_L, D3D10_SB_OPCODE_SAMPLE_B,     D3D10_SB_OPCODE_SAMPLE_D,
                D3D10_SB_OPCODE_SAMPLE_C, D3D10_SB_OPCODE_SAMPLE_C_LZ,
            };
            UINT Code2;

            if (Lanes.empty())
                return;
            if (Inst.Op == HcIrGather4)
                Code2 = D3D10_1_SB_OPCODE_GATHER4;
            else if (Inst.Op == HcIrGather4C)
                Code2 = D3D11_SB_OPCODE_GATHER4_C;
            else if (Inst.Op == HcIrLod)
                Code2 = D3D10_1_SB_OPCODE_LOD;
            else
                Code2 = Opcodes[Inst.Op - HcIrSample];

            if (Inst.Op <= HcIrSampleCLz)
                Out.SampleForms.push_back(Inst.Aux);
            Begin(Code2);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            Address(0);
            ResourceOperand(D3D10_SB_OPERAND_TYPE_RESOURCE, Resource, Swizzle, ResourceAt, ResourceVaries);
            if (Inst.Op == HcIrGather4 || Inst.Op == HcIrGather4C)
            {
                BindingOperand(D3D10_SB_OPERAND_TYPE_SAMPLER, Sampler,
                               ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                                   ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                                   ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(Inst.Aux & 3),
                               SamplerAt, SamplerVaries);
            }
            else
            {
                ResourceOperand(D3D10_SB_OPERAND_TYPE_SAMPLER, Sampler, nullptr, SamplerAt, SamplerVaries);
            }
            for (UINT Extra = 1; Extra < OwnOperands; Extra++)
            {
                std::vector<UINT> Values = Operand(Extra);

                if (Values.size() == 1)
                    SourceScalar(Values[0]);
                else
                    Source(Values, Linear((UINT)Values.size()), ModOf(Extra), FALSE);
            }
            End();
            return;
        }

        case HcIrLd:
        case HcIrLdMs:
        case HcIrLdUavTyped:
            if (Lanes.empty())
                return;
            if (Inst.Op == HcIrLdUavTyped && Resource != nullptr && Resource->Components > 1)
                Out.Requires |= D3D_SHADER_REQUIRES_TYPED_UAV_LOAD_ADDITIONAL_FORMATS;
            Begin(Inst.Op == HcIrLd ? D3D10_SB_OPCODE_LD : Inst.Op == HcIrLdMs ? D3D10_SB_OPCODE_LD_MS : D3D11_SB_OPCODE_LD_UAV_TYPED);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            Address(0);
            ResourceOperand(UavFile(Resource), Resource, Swizzle, ResourceAt, ResourceVaries);
            if (Inst.Op == HcIrLdMs)
                SourceScalar(Operand(1)[0]);
            End();
            return;

        case HcIrResInfo:
            if (Lanes.empty())
                return;
            Begin(D3D10_SB_OPCODE_RESINFO);
            Instruction.back() |= ENCODE_D3D10_SB_RESINFO_INSTRUCTION_RETURN_TYPE(
                Inst.Aux != 0 ? D3D10_SB_RESINFO_INSTRUCTION_RETURN_UINT : D3D10_SB_RESINFO_INSTRUCTION_RETURN_FLOAT);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            SourceScalar(Operand(0)[0]);
            ResourceOperand(UavFile(Resource), Resource, Swizzle, ResourceAt, ResourceVaries);
            End();
            return;

        case HcIrSamplePos:
            if (Lanes.empty())
                return;
            Begin(D3D10_1_SB_OPCODE_SAMPLE_POS);
            DestRegister(DestLoc, Mask);
            if (Resource == nullptr)
                RasterizerOperand(Swizzle);
            else
                ResourceOperand(D3D10_SB_OPERAND_TYPE_RESOURCE, Resource, Swizzle, ResourceAt, ResourceVaries);
            SourceScalar(Operand(0)[0]);
            End();
            return;

        case HcIrSampleInfo:
            if (Lanes.empty())
                return;
            Begin(D3D10_1_SB_OPCODE_SAMPLE_INFO);
            if (Inst.Aux2 == 0)
                Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_RETURN_TYPE(D3D10_SB_INSTRUCTION_RETURN_UINT);
            DestRegister(DestLoc, Mask);
            if (Resource == nullptr)
                RasterizerOperand(Swizzle);
            else
                ResourceOperand(D3D10_SB_OPERAND_TYPE_RESOURCE, Resource, Swizzle, ResourceAt, ResourceVaries);
            End();
            return;

        case HcIrBufInfo:
            if (Lanes.empty())
                return;
            Begin(D3D11_SB_OPCODE_BUFINFO);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            ResourceOperand(UavFile(Resource), Resource, Swizzle, ResourceAt, ResourceVaries);
            End();
            return;

        case HcIrLdRaw:
            if (Lanes.empty())
                return;
            Begin(D3D11_SB_OPCODE_LD_RAW);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            SourceScalar(Operand(0)[0]);
            ResourceOperand(UavFile(Resource), Resource, Swizzle, ResourceAt, ResourceVaries);
            End();
            return;

        case HcIrLdStructured:
            if (Lanes.empty())
                return;
            Begin(D3D11_SB_OPCODE_LD_STRUCTURED);
            TextureOffsets();
            DestRegister(DestLoc, Mask);
            SourceScalar(Operand(0)[0]);
            SourceScalar(Operand(1)[0]);
            {
                UINT Base = Ir.IsConst(Operand(1)[0]) ? Ir.ConstBits(Operand(1)[0]) / 4 : 0;
                UCHAR Shifted[4];

                for (UINT Lane = 0; Lane < 4; Lane++)
                    Shifted[Lane] = (UCHAR)((Swizzle[Lane]) & 3);
                (VOID)Base;
                ResourceOperand(UavFile(Resource), Resource, Shifted, ResourceAt, ResourceVaries);
            }
            End();
            return;

        case HcIrLoadThis:
            if (Lanes.empty())
                return;
            Begin(D3D10_SB_OPCODE_MOV);
            DestRegister(DestLoc, Mask);
            ThisOperand(Inst.Aux, Inst.Aux2, Inst.ArgCount != 0 ? Inst.Args[0] : HC_NONE);
            End();
            return;

        case HcIrLoadCbThis:
            if (Lanes.empty())
                return;
            Begin(D3D10_SB_OPCODE_MOV);
            DestRegister(DestLoc, Mask);
            Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER, D3D10_SB_OPERAND_INDEX_2D) |
                                  ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                                  ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                                  ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Swizzle[0], Swizzle[1], Swizzle[2], Swizzle[3]) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_RELATIVE) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                      1, Inst.Aux2 != 0 ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE : D3D10_SB_OPERAND_INDEX_RELATIVE));
            RelativeIndex(Inst.Args[1]);
            if (Inst.Aux2 != 0)
                Instruction.push_back(Inst.Aux2);
            RelativeIndex(Inst.Args[0]);
            End();
            return;

        case HcIrLoadCb:
        {
            /* cb[slot][register + index]; a ConstantBuffer<T> array also picks its buffer, by constant or at run time */
            UINT Slot = Out.BufferSlot[Inst.Aux];
            UINT Register = Inst.Args[0];
            UINT Item = Inst.ArgCount > 1 ? Inst.Args[1] : HC_NONE;
            BOOL FixedRegister = Ir.IsConst(Register);
            BOOL FixedItem = Item == HC_NONE || Ir.IsConst(Item);
            UINT SlotDimension = Sm51 ? 1 : 0;

            if (Lanes.empty())
                return;
            Begin(D3D10_SB_OPCODE_MOV);
            DestRegister(DestLoc, Mask);
            Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER,
                                                 Sm51 ? D3D10_SB_OPERAND_INDEX_3D : D3D10_SB_OPERAND_INDEX_2D) |
                                  ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                                  (Components.size() == 1
                                       ? ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                                             ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(Inst.Swizzle[0])
                                       : ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                                             ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Inst.Swizzle[0], Inst.Swizzle[0],
                                                                                         Inst.Swizzle[0], Inst.Swizzle[0])) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_IMMEDIATE32) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                      SlotDimension, FixedItem ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32 : D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                      SlotDimension + 1,
                                      FixedRegister ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32 : D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE) |
                                  ENCODE_D3D10_SB_OPERAND_EXTENDED((Inst.NonUniform & HC_INDEX_RESOURCE) ? 1 : 0));
            if (Inst.NonUniform & HC_INDEX_RESOURCE)
            {
                Instruction.push_back(ENCODE_D3D10_SB_EXTENDED_OPERAND_TYPE(D3D10_SB_EXTENDED_OPERAND_MODIFIER) |
                                      HC_OPERAND_NON_UNIFORM);
            }
            if (Sm51)
                Instruction.push_back(Out.BufferRange[Inst.Aux]);
            Instruction.push_back(Slot + (Item != HC_NONE && FixedItem ? Ir.ConstBits(Item) : 0));
            if (!FixedItem)
                RelativeIndex(Item);
            Instruction.push_back(Inst.Aux2 + (FixedRegister ? Ir.ConstBits(Register) : 0));
            if (!FixedRegister)
                RelativeIndex(Register);
            End();
            return;
        }

        case HcIrLoadIcb:
        case HcIrLoadIndexable:
        {
            BOOL Icb = Inst.Op == HcIrLoadIcb;
            UINT IndexValue = Inst.Args[0];
            BOOL Fixed = Ir.IsConst(IndexValue);
            UINT Operand0;

            if (Lanes.empty())
                return;
            Begin(D3D10_SB_OPCODE_MOV);
            DestRegister(DestLoc, Mask);
            Operand0 = HcOperandToken(Icb ? D3D10_SB_OPERAND_TYPE_IMMEDIATE_CONSTANT_BUFFER : D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP,
                                      Icb ? D3D10_SB_OPERAND_INDEX_1D : D3D10_SB_OPERAND_INDEX_2D) |
                       ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT);
            if (!Icb && Components.size() == 1)
            {
                Operand0 |= ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) |
                            ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(Swizzle[Components[0]]);
            }
            else
            {
                Operand0 |= ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                            ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE(Swizzle[0], Swizzle[1], Swizzle[2], Swizzle[3]);
            }
            if (Icb)
            {
                Operand0 |= ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                    0, Fixed ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32
                             : Inst.Aux != 0 ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE : D3D10_SB_OPERAND_INDEX_RELATIVE);
                Instruction.push_back(Operand0);
                if (Fixed || Inst.Aux != 0)
                    Instruction.push_back(Inst.Aux + (Fixed ? Ir.ConstBits(IndexValue) : 0));
            }
            else
            {
                Operand0 |= ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_IMMEDIATE32) |
                            ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                1, Fixed ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32 : D3D10_SB_OPERAND_INDEX_RELATIVE);
                Instruction.push_back(Operand0);
                Instruction.push_back(Inst.Aux);
                if (Fixed)
                    Instruction.push_back(Ir.ConstBits(IndexValue));
            }
            if (!Fixed)
                RelativeIndex(IndexValue);
            End();
            if (!Icb)
            {
                /* Indexable temp moves count as array instructions instead of moves */
                Out.Stat[HcStatMovs]--;
                Out.Stat[HcStatArrayOps]++;
            }
            return;
        }

        case HcIrStoreIndexable:
        {
            UINT IndexValue = Inst.Args[0];
            BOOL Fixed = Ir.IsConst(IndexValue);
            std::vector<UINT> Data = Operand(1);
            std::vector<UINT> Targets;
            UINT StoreMask = 0;

            for (UINT Lane = 0; Lane < Data.size(); Lane++)
            {
                Targets.push_back(Inst.Swizzle[Lane]);
                StoreMask |= 1u << Inst.Swizzle[Lane];
            }

            Begin(D3D10_SB_OPCODE_MOV);
            Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_INDEXABLE_TEMP, D3D10_SB_OPERAND_INDEX_2D) |
                                  ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                                  ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                                  (StoreMask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_IMMEDIATE32) |
                                  ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                      1, Fixed ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32 : D3D10_SB_OPERAND_INDEX_RELATIVE));
            Instruction.push_back(Inst.Aux);
            if (Fixed)
                Instruction.push_back(Ir.ConstBits(IndexValue));
            if (!Fixed)
                RelativeIndex(IndexValue);
            Source(Data, Targets, ModOf(1), Data.size() == 1 && !HcIsScalarFile(Where(Data[0]).File));
            End();
            Out.Stat[HcStatMovs]--;
            Out.Stat[HcStatArrayOps]++;
            return;
        }

        case HcIrStoreUavTyped:
        {
            Begin(D3D11_SB_OPCODE_STORE_UAV_TYPED);
            BindingOperand(D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW, Resource,
                           ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                               ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                               D3D10_SB_OPERAND_4_COMPONENT_MASK_ALL,
                           ResourceAt, ResourceVaries);
            Address(0);
            Address(1);
            End();
            return;
        }

        case HcIrStoreRaw:
        case HcIrStoreStructured:
        {
            std::vector<UINT> Data = Operand(Inst.Op == HcIrStoreRaw ? 1 : 2);
            UINT StoreMask = (1u << Data.size()) - 1;

            Begin(Inst.Op == HcIrStoreRaw ? D3D11_SB_OPCODE_STORE_RAW : D3D11_SB_OPCODE_STORE_STRUCTURED);
            BindingOperand(UavFile(Resource), Resource,
                           ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                               ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                               (StoreMask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT),
                           ResourceAt, ResourceVaries);
            SourceScalar(Operand(0)[0]);
            if (Inst.Op == HcIrStoreStructured)
                SourceScalar(Operand(1)[0]);
            Source(Data, Linear((UINT)Data.size()), 0, FALSE);
            End();
            return;
        }

        case HcIrAtomic:
        case HcIrImmAtomic:
        {
            BOOL Immediate = Inst.Op == HcIrImmAtomic;
            BOOL Signed = Inst.Aux2 != 0;
            UINT Code2;

            switch (Inst.Aux)
            {
                case HcIntrinsicInterlockedAdd:
                    Code2 = Immediate ? D3D11_SB_OPCODE_IMM_ATOMIC_IADD : D3D11_SB_OPCODE_ATOMIC_IADD;
                    break;
                case HcIntrinsicInterlockedAnd:
                    Code2 = Immediate ? D3D11_SB_OPCODE_IMM_ATOMIC_AND : D3D11_SB_OPCODE_ATOMIC_AND;
                    break;
                case HcIntrinsicInterlockedOr:
                    Code2 = Immediate ? D3D11_SB_OPCODE_IMM_ATOMIC_OR : D3D11_SB_OPCODE_ATOMIC_OR;
                    break;
                case HcIntrinsicInterlockedXor:
                    Code2 = Immediate ? D3D11_SB_OPCODE_IMM_ATOMIC_XOR : D3D11_SB_OPCODE_ATOMIC_XOR;
                    break;
                case HcIntrinsicInterlockedMin:
                    Code2 = Immediate ? (Signed ? D3D11_SB_OPCODE_IMM_ATOMIC_IMIN : D3D11_SB_OPCODE_IMM_ATOMIC_UMIN)
                                      : (Signed ? D3D11_SB_OPCODE_ATOMIC_IMIN : D3D11_SB_OPCODE_ATOMIC_UMIN);
                    break;
                case HcIntrinsicInterlockedMax:
                    Code2 = Immediate ? (Signed ? D3D11_SB_OPCODE_IMM_ATOMIC_IMAX : D3D11_SB_OPCODE_IMM_ATOMIC_UMAX)
                                      : (Signed ? D3D11_SB_OPCODE_ATOMIC_IMAX : D3D11_SB_OPCODE_ATOMIC_UMAX);
                    break;
                case HcIntrinsicInterlockedExchange:
                    Code2 = D3D11_SB_OPCODE_IMM_ATOMIC_EXCH;
                    break;
                case HcIntrinsicInterlockedCompareExchange:
                    Code2 = D3D11_SB_OPCODE_IMM_ATOMIC_CMP_EXCH;
                    break;
                default:
                    Code2 = D3D11_SB_OPCODE_ATOMIC_CMP_STORE;
                    break;
            }

            Begin(Code2);
            if (Immediate)
            {
                if (Lanes.empty())
                    DestNull();
                else
                    DestRegister(DestLoc, Mask);
            }
            BindingOperand(UavFile(Resource), Resource,
                           ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                               ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                               D3D10_SB_OPERAND_4_COMPONENT_MASK_X,
                           ResourceAt, ResourceVaries);
            {
                std::vector<UINT> Coords = Operand(0);

                if (Coords.size() == 1)
                    SourceScalar(Coords[0]);
                else
                    Source(Coords, Linear((UINT)Coords.size()), 0, FALSE);
            }
            for (UINT Extra = 1; Extra < OwnOperands; Extra++)
                SourceScalar(Operand(Extra)[0]);
            End();
            Out.Stat[HcStatInterlocked]++;
            return;
        }

        case HcIrAllocCounter:
        case HcIrConsumeCounter:
            if (Lanes.empty())
            {
                DestLoc.File = D3D10_SB_OPERAND_TYPE_NULL;
            }
            Begin(Inst.Op == HcIrAllocCounter ? D3D11_SB_OPCODE_IMM_ATOMIC_ALLOC : D3D11_SB_OPCODE_IMM_ATOMIC_CONSUME);
            if (Lanes.empty())
                DestNull();
            else
                DestRegister(DestLoc, Mask);
            ResourceOperand(D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW, Resource, nullptr, ResourceAt, ResourceVaries);
            End();
            return;

        case HcIrSync:
        {
            UINT Flags = 0;

            switch (Inst.Aux)
            {
                case HcIntrinsicGroupMemoryBarrierWithGroupSync:
                    Flags = D3D11_SB_SYNC_THREADS_IN_GROUP | D3D11_SB_SYNC_THREAD_GROUP_SHARED_MEMORY;
                    break;
                case HcIntrinsicGroupMemoryBarrier:
                    Flags = D3D11_SB_SYNC_THREAD_GROUP_SHARED_MEMORY;
                    break;
                case HcIntrinsicDeviceMemoryBarrier:
                    Flags = D3D11_SB_SYNC_UNORDERED_ACCESS_VIEW_MEMORY_GLOBAL;
                    break;
                case HcIntrinsicDeviceMemoryBarrierWithGroupSync:
                    Flags = D3D11_SB_SYNC_THREADS_IN_GROUP | D3D11_SB_SYNC_UNORDERED_ACCESS_VIEW_MEMORY_GLOBAL;
                    break;
                case HcIntrinsicAllMemoryBarrier:
                    Flags = D3D11_SB_SYNC_THREAD_GROUP_SHARED_MEMORY | D3D11_SB_SYNC_UNORDERED_ACCESS_VIEW_MEMORY_GLOBAL;
                    break;
                default:
                    Flags = D3D11_SB_SYNC_THREADS_IN_GROUP | D3D11_SB_SYNC_THREAD_GROUP_SHARED_MEMORY |
                            D3D11_SB_SYNC_UNORDERED_ACCESS_VIEW_MEMORY_GLOBAL;
                    break;
            }
            Begin(D3D11_SB_OPCODE_SYNC);
            Instruction.back() |= ENCODE_D3D11_SB_SYNC_FLAGS(Flags);
            End();
            return;
        }

        case HcIrEmit:
        {
            std::vector<UINT> Dest;
            std::vector<UINT> Sources;

            /* Write every output the stream vertex covers, then emit it */
            for (UINT Index2 = 0; Index2 < Inst.Args.size() && Index2 < Ir.StreamSlots.size(); Index2++)
            {
                const HC_IR_ELEMENT& Element = Ir.Outputs[Ir.StreamSlots[Index2].Element];
                UINT Pseudo = Ir.NewValue(HcValueUndef);
                HC_LOC To;

                To.File = D3D10_SB_OPERAND_TYPE_OUTPUT;
                To.Index = Element.Register;
                To.Component = Element.FirstComponent + Ir.StreamSlots[Index2].Component;
                Placed.resize(Ir.Values.size(), FALSE);
                Location.resize(Ir.Values.size());
                Group.resize(Ir.Values.size(), HC_NONE);
                Placed[Pseudo] = TRUE;
                Location[Pseudo] = To;
                Dest.push_back(Pseudo);
                Sources.push_back(Ir.Insts[Index].Args[Index2]);
            }

            EmitMove(Dest, Sources);
            if (Sm5)
            {
                Begin(D3D11_SB_OPCODE_EMIT_STREAM);
                Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_STREAM, D3D10_SB_OPERAND_INDEX_1D) |
                                      ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
                Instruction.push_back(0);
            }
            else
            {
                Begin(D3D10_SB_OPCODE_EMIT);
            }
            End();
            Out.Stat[HcStatEmits]++;
            return;
        }

        case HcIrCut:
            if (Sm5)
            {
                Begin(D3D11_SB_OPCODE_CUT_STREAM);
                Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_STREAM, D3D10_SB_OPERAND_INDEX_1D) |
                                      ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
                Instruction.push_back(0);
            }
            else
            {
                Begin(D3D10_SB_OPCODE_CUT);
            }
            End();
            Out.Stat[HcStatCuts]++;
            return;

        case HcIrDiscard:
            Begin(D3D10_SB_OPCODE_DISCARD);
            Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(D3D10_SB_INSTRUCTION_TEST_NONZERO);
            /* Shader models 1 to 3 hand clip() its whole value, read as a swizzle for the translation */
            if (Inst.Aux == 1)
                Source(Inst.Args, Linear((UINT)Inst.Args.size()), 0, FALSE);
            else
                SourceScalar(Inst.Args[0]);
            End();
            return;

        default:
            Diag.Error(nullptr, 4500, "internal error: no code for an IR operation");
            return;
    }
}

VOID
HcCodegen::CountStat(
    _In_ UINT Opcode)
{
    const HC_SM4_OPCODE_INFO* Info = HcSm4GetOpcodeInfo(Opcode);

    if (Info == nullptr)
        return;

    if (Info->Class == HcSm4ClassDeclaration)
    {
        if ((Opcode >= D3D10_SB_OPCODE_DCL_INPUT && Opcode <= D3D10_SB_OPCODE_DCL_OUTPUT_SIV))
            Out.Stat[HcStatDcls]++;
        return;
    }

    Out.Stat[HcStatInstructions]++;
    switch (Opcode)
    {
        case D3D10_SB_OPCODE_MOV:
            Out.Stat[HcStatMovs]++;
            return;
        case D3D10_SB_OPCODE_MOVC:
            Out.Stat[HcStatMovcs]++;
            return;
        case D3D10_SB_OPCODE_FTOI:
        case D3D10_SB_OPCODE_FTOU:
        case D3D10_SB_OPCODE_ITOF:
        case D3D10_SB_OPCODE_UTOF:
            /* Conversions are counted from d3dcompiler_42 on */
            if (HcVersion.Number >= 42)
                Out.Stat[HcStatConversions]++;
            return;
        case D3D10_SB_OPCODE_SAMPLE:
        case D3D10_SB_OPCODE_SAMPLE_L:
            Out.Stat[HcStatSamples]++;
            return;
        case D3D10_SB_OPCODE_SAMPLE_B:
            Out.Stat[HcStatBiasSamples]++;
            return;
        case D3D10_SB_OPCODE_SAMPLE_D:
            Out.Stat[HcStatGradients]++;
            return;
        case D3D10_SB_OPCODE_SAMPLE_C:
        case D3D10_SB_OPCODE_SAMPLE_C_LZ:
            Out.Stat[HcStatCompares]++;
            return;
        case D3D10_SB_OPCODE_LD:
        case D3D10_SB_OPCODE_LD_MS:
        case D3D10_SB_OPCODE_RESINFO:
            /* Before d3dcompiler_47 loads are not counted as texture loads */
            if (HcVersion.Number >= 46)
                Out.Stat[HcStatLoads]++;
            return;
        /* Before d3dcompiler_47 mad and imad are not counted as arithmetic */
        case D3D10_SB_OPCODE_MAD:
        case D3D10_SB_OPCODE_IMAD:
            if (HcVersion.Number < 47)
                return;
            break;
        case D3D10_SB_OPCODE_IF:
        case D3D10_SB_OPCODE_LOOP:
        case D3D10_SB_OPCODE_BREAKC:
        case D3D10_SB_OPCODE_CONTINUEC:
            Out.Stat[HcStatDynamicFlow]++;
            return;
        case D3D10_SB_OPCODE_RET:
            Out.Stat[HcStatStaticFlow]++;
            return;
        case D3D10_SB_OPCODE_ELSE:
        case D3D10_SB_OPCODE_ENDIF:
        case D3D10_SB_OPCODE_ENDLOOP:
        case D3D10_SB_OPCODE_BREAK:
        case D3D10_SB_OPCODE_CONTINUE:
            return;
        /* Logic ops count as unsigned and signed shifts as integer, like the reference */
        case D3D10_SB_OPCODE_AND:
        case D3D10_SB_OPCODE_OR:
        case D3D10_SB_OPCODE_XOR:
        case D3D10_SB_OPCODE_NOT:
        case D3D10_SB_OPCODE_USHR:
            Out.Stat[HcStatUintOps]++;
            return;
        case D3D10_SB_OPCODE_ISHL:
        case D3D10_SB_OPCODE_ISHR:
            Out.Stat[HcStatIntOps]++;
            return;
        default:
            break;
    }

    if (Info->Class == HcSm4ClassInt)
        Out.Stat[HcStatIntOps]++;
    else if (Info->Class == HcSm4ClassUint)
        Out.Stat[HcStatUintOps]++;
    else if (Info->Class == HcSm4ClassFloat)
        Out.Stat[HcStatFloatOps]++;
}

static D3D10_SB_INTERPOLATION_MODE
HcInterpolation(
    _In_ const HC_IR_ELEMENT& Element)
{
    UINT Mode = Element.Interpolation;

    if (Mode & HC_STORE_NOINTERPOLATION || Element.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32)
        return D3D10_SB_INTERPOLATION_CONSTANT;
    if (Element.SystemValue == D3D_NAME_POSITION)
    {
        if (Mode & HC_STORE_SAMPLE)
            return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE;
        if (Mode & HC_STORE_CENTROID)
            return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE_CENTROID;
        return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE;
    }
    if (Mode & HC_STORE_NOPERSPECTIVE)
    {
        if (Mode & HC_STORE_SAMPLE)
            return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE;
        if (Mode & HC_STORE_CENTROID)
            return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE_CENTROID;
        return D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE;
    }
    if (Mode & HC_STORE_SAMPLE)
        return D3D10_SB_INTERPOLATION_LINEAR_SAMPLE;
    if (Mode & HC_STORE_CENTROID)
        return D3D10_SB_INTERPOLATION_LINEAR_CENTROID;
    return D3D10_SB_INTERPOLATION_LINEAR;
}

static D3D10_SB_NAME
HcSbName(
    _In_ D3D_NAME Name)
{
    return (D3D10_SB_NAME)Name;
}

VOID
HcCodegen::EmitGlobalDeclarations(VOID)
{
    std::vector<HC_IR_RESOURCE*> Sorted;

    if (Sm5)
    {
        UINT Flags = D3D10_SB_GLOBAL_FLAG_REFACTORING_ALLOWED;

        if (EntryPoint->Attributes.EarlyDepthStencil)
            Flags |= D3D11_SB_GLOBAL_FLAG_FORCE_EARLY_DEPTH_STENCIL;
        for (const HC_IR_INST& Inst : Ir.Insts)
        {
            if (!Inst.Dead && Inst.Op == HcIrMsad)
            {
                Flags |= D3D11_1_SB_GLOBAL_FLAG_ENABLE_SHADER_EXTENSIONS;
                Out.Requires |= D3D_SHADER_REQUIRES_11_1_SHADER_EXTENSIONS;
            }
        }
        if (Ir.Doubles)
        {
            Flags |= D3D11_SB_GLOBAL_FLAG_ENABLE_DOUBLE_PRECISION_FLOAT_OPS;
            Out.Requires |= D3D_SHADER_REQUIRES_DOUBLES;
        }
        if (Ir.DoubleExtensions)
        {
            Flags |= D3D11_1_SB_GLOBAL_FLAG_ENABLE_DOUBLE_EXTENSIONS;
            Out.Requires |= D3D_SHADER_REQUIRES_11_1_DOUBLE_EXTENSIONS;
        }

        Begin(D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS);
        Instruction.back() |= ENCODE_D3D10_SB_GLOBAL_FLAGS(Flags);
        End();
    }

    /* Constant arrays read with computed indices */
    if (!Ir.ImmediateConstants.empty())
    {
        Begin(D3D10_SB_OPCODE_CUSTOMDATA);
        Instruction.back() |= ENCODE_D3D10_SB_CUSTOMDATA_CLASS(D3D10_SB_CUSTOMDATA_DCL_IMMEDIATE_CONSTANT_BUFFER);
        Instruction.push_back((UINT)Ir.ImmediateConstants.size() + 2);
        Instruction.insert(Instruction.end(), Ir.ImmediateConstants.begin(), Ir.ImmediateConstants.end());
        /* Custom data carries its length in the second token, not in the opcode */
        Stack.pop_back();
    }

    std::vector<UINT> BufferOrder;

    for (UINT Index = 0; Index < Program.Buffers.size(); Index++)
        BufferOrder.push_back(Index);
    if (Sm51)
        std::stable_sort(BufferOrder.begin(), BufferOrder.end(), [&](UINT Left, UINT Right) { return Out.BufferRange[Left] < Out.BufferRange[Right]; });

    for (UINT Index : BufferOrder)
    {
        if (Out.BufferSlot[Index] == HC_NONE || Program.Buffers[Index]->Texture)
            continue;
        Begin(D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER);
        Instruction.back() |= ENCODE_D3D10_SB_D3D10_SB_CONSTANT_BUFFER_ACCESS_PATTERN(
            Out.BufferDynamic[Index] ? D3D10_SB_CONSTANT_BUFFER_DYNAMIC_INDEXED : D3D10_SB_CONSTANT_BUFFER_IMMEDIATE_INDEXED);
        if (Sm51)
        {
            RangeDeclaration(D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER, Out.BufferRange[Index], Out.BufferSlot[Index],
                             Program.Buffers[Index]->Count == 0 ? 0xFFFFFFFFu : Out.BufferSlot[Index] + Program.Buffers[Index]->Count - 1, 4);
            Instruction.push_back(std::max<UINT>(1, Out.BufferRegisters[Index]));
            Instruction.push_back(Program.Buffers[Index]->Binding.Space);
            End();
            continue;
        }
        Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER, D3D10_SB_OPERAND_INDEX_2D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE) |
                              D3D10_SB_OPERAND_4_COMPONENT_NOSWIZZLE);
        Instruction.push_back(Out.BufferSlot[Index]);
        Instruction.push_back(std::max<UINT>(1, Out.BufferRegisters[Index]));
        End();
    }

    for (HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        if (Resource.Used && !Resource.Shared)
            Sorted.push_back(&Resource);
    }
    std::stable_sort(Sorted.begin(), Sorted.end(), [&](const HC_IR_RESOURCE* Left, const HC_IR_RESOURCE* Right) {
        if (Sm51 && HcIsUavType(Left->Type) != HcIsUavType(Right->Type))
            return !HcIsUavType(Left->Type);
        if (Left->Space != Right->Space)
            return Left->Space < Right->Space;
        return Left->Slot < Right->Slot;
    });

    for (HC_IR_RESOURCE* Resource : Sorted)
    {
        if (Resource->Type != D3D_SIT_SAMPLER)
            continue;
        Begin(D3D10_SB_OPCODE_DCL_SAMPLER);
        Instruction.back() |= ENCODE_D3D10_SB_SAMPLER_MODE(Resource->Comparison ? D3D10_SB_SAMPLER_MODE_COMPARISON
                                                                                : D3D10_SB_SAMPLER_MODE_DEFAULT);
        if (Sm51)
        {
            RangeDeclaration(D3D10_SB_OPERAND_TYPE_SAMPLER, Resource->Range, Resource->Slot, HcLastSlot(*Resource), 0);
            Instruction.push_back(Resource->Space);
            End();
            continue;
        }
        Instruction.push_back(HcOperandToken(D3D10_SB_OPERAND_TYPE_SAMPLER, D3D10_SB_OPERAND_INDEX_1D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
        Instruction.push_back(Resource->Slot);
        End();
    }

    for (HC_IR_RESOURCE* Resource : Sorted)
    {
        static const D3D10_SB_RESOURCE_DIMENSION Dimensions[] = {
            D3D10_SB_RESOURCE_DIMENSION_UNKNOWN,       D3D10_SB_RESOURCE_DIMENSION_BUFFER,
            D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURE1DARRAY,
            D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DARRAY,
            D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMS,   D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMSARRAY,
            D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D,     D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE,
            D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBEARRAY,
        };
        BOOL Uav = HcIsUavType(Resource->Type);
        D3D10_SB_OPERAND_TYPE File = Uav ? D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW : D3D10_SB_OPERAND_TYPE_RESOURCE;
        UINT Return = Resource->ReturnType == D3D_RETURN_TYPE_SINT     ? D3D10_SB_RETURN_TYPE_SINT
                      : Resource->ReturnType == D3D_RETURN_TYPE_UINT   ? D3D10_SB_RETURN_TYPE_UINT
                      : Resource->ReturnType == D3D_RETURN_TYPE_UNORM  ? D3D10_SB_RETURN_TYPE_UNORM
                      : Resource->ReturnType == D3D_RETURN_TYPE_SNORM  ? D3D10_SB_RETURN_TYPE_SNORM
                      : Resource->ReturnType == D3D_RETURN_TYPE_MIXED  ? D3D10_SB_RETURN_TYPE_MIXED
                                                                       : D3D10_SB_RETURN_TYPE_FLOAT;

        if (Resource->Type == D3D_SIT_SAMPLER)
            continue;

        if (Resource->Type == D3D_SIT_STRUCTURED || Resource->Type == D3D_SIT_UAV_RWSTRUCTURED ||
            Resource->Type == D3D_SIT_UAV_APPEND_STRUCTURED || Resource->Type == D3D_SIT_UAV_CONSUME_STRUCTURED)
        {
            Begin(Uav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED : D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED);
            if (Uav && Resource->Counter)
                Instruction.back() |= D3D11_SB_UAV_HAS_ORDER_PRESERVING_COUNTER;
            if (Sm51)
                RangeDeclaration(File, Resource->Range, Resource->Slot, HcLastSlot(*Resource), 0);
            else
                ResourceOperand(File, Resource, nullptr);
            Instruction.push_back(Resource->Stride);
            if (Sm51)
                Instruction.push_back(Resource->Space);
            End();
            continue;
        }

        if (Resource->Type == D3D_SIT_BYTEADDRESS || Resource->Type == D3D_SIT_UAV_RWBYTEADDRESS)
        {
            Begin(Uav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW : D3D11_SB_OPCODE_DCL_RESOURCE_RAW);
            if (Sm51)
            {
                RangeDeclaration(File, Resource->Range, Resource->Slot, HcLastSlot(*Resource), 0);
                Instruction.push_back(Resource->Space);
            }
            else
            {
                ResourceOperand(File, Resource, nullptr);
            }
            End();
            continue;
        }

        Begin(Uav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED : D3D10_SB_OPCODE_DCL_RESOURCE);
        Instruction.back() |= ENCODE_D3D10_SB_RESOURCE_DIMENSION(Dimensions[Resource->Dimension]);
        if (Resource->Samples != 0)
            Instruction.back() |= ENCODE_D3D10_SB_RESOURCE_SAMPLE_COUNT(Resource->Samples);
        if (Sm51)
            RangeDeclaration(File, Resource->Range, Resource->Slot, HcLastSlot(*Resource), 0);
        else
            ResourceOperand(File, Resource, nullptr);
        Instruction.push_back(ENCODE_D3D10_SB_RESOURCE_RETURN_TYPE(Return, D3D10_SB_4_COMPONENT_X) |
                              ENCODE_D3D10_SB_RESOURCE_RETURN_TYPE(Return, D3D10_SB_4_COMPONENT_Y) |
                              ENCODE_D3D10_SB_RESOURCE_RETURN_TYPE(Return, D3D10_SB_4_COMPONENT_Z) |
                              ENCODE_D3D10_SB_RESOURCE_RETURN_TYPE(Return, D3D10_SB_4_COMPONENT_W));
        if (Sm51)
            Instruction.push_back(Resource->Space);
        End();
    }

    if (!Ir.Interfaces.empty())
        EmitInterfaceDeclarations();
}

/* Tessellator declarations that come before the global flags */
VOID
HcCodegen::EmitPatchDeclarations(VOID)
{
    if (Target.Stage == 'h')
    {
        Begin(D3D11_SB_OPCODE_HS_DECLS);
        End();
    }

    Begin(D3D11_SB_OPCODE_DCL_INPUT_CONTROL_POINT_COUNT);
    Instruction.back() |= ENCODE_D3D11_SB_INPUT_CONTROL_POINT_COUNT(Ir.InputControlPoints);
    End();

    if (Target.Stage == 'h')
    {
        Begin(D3D11_SB_OPCODE_DCL_OUTPUT_CONTROL_POINT_COUNT);
        Instruction.back() |= ENCODE_D3D11_SB_OUTPUT_CONTROL_POINT_COUNT(Ir.OutputControlPoints);
        End();
    }

    Begin(D3D11_SB_OPCODE_DCL_TESS_DOMAIN);
    Instruction.back() |= ENCODE_D3D11_SB_TESS_DOMAIN((D3D11_SB_TESSELLATOR_DOMAIN)Ir.Domain);
    End();

    if (Target.Stage == 'h')
    {
        Begin(D3D11_SB_OPCODE_DCL_TESS_PARTITIONING);
        Instruction.back() |= ENCODE_D3D11_SB_TESS_PARTITIONING((D3D11_SB_TESSELLATOR_PARTITIONING)Ir.Partitioning);
        End();
        Begin(D3D11_SB_OPCODE_DCL_TESS_OUTPUT_PRIMITIVE);
        Instruction.back() |= ENCODE_D3D11_SB_TESS_OUTPUT_PRIMITIVE((D3D11_SB_TESSELLATOR_OUTPUT_PRIMITIVE)Ir.OutputPrimitive);
        End();
    }
}

VOID
HcCodegen::EmitDeclarations(VOID)
{
    /* Geometry shaders declare inputs per vertex */
    auto InputOperand = [&](UINT Register, UINT Mask) {
        D3D10_SB_OPERAND_TYPE File = D3D10_SB_OPERAND_TYPE_INPUT;
        UINT Points = Ir.InputVertices;

        if (Target.Stage == 'd' || (Target.Stage == 'h' && PhaseSpecials.count("$fork")))
        {
            File = D3D11_SB_OPERAND_TYPE_INPUT_CONTROL_POINT;
            Points = Ir.InputControlPoints;
        }
        else if (Target.Stage == 'h')
        {
            Points = Ir.InputControlPoints;
        }
        else if (Target.Stage != 'g')
        {
            DestRegister(HC_LOC{ D3D10_SB_OPERAND_TYPE_INPUT, Register }, Mask);
            return;
        }
        Instruction.push_back(HcOperandToken(File, D3D10_SB_OPERAND_INDEX_2D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                              (Mask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT));
        Instruction.push_back(Points);
        Instruction.push_back(Register);
    };

    if (Phase != nullptr && Phase->Instances > 1)
    {
        Begin(Phase->Join ? D3D11_SB_OPCODE_DCL_HS_JOIN_PHASE_INSTANCE_COUNT : D3D11_SB_OPCODE_DCL_HS_FORK_PHASE_INSTANCE_COUNT);
        Instruction.push_back(Phase->Instances);
        End();
    }

    /* The instance ID of a phase, declared without components */
    auto InstanceDeclaration = [&](BOOL Join) {
        if (Phase == nullptr || Phase->Instances < 2 || Phase->Join != Join)
            return;
        Begin(D3D10_SB_OPCODE_DCL_INPUT);
        Instruction.push_back(HcOperandToken(Join ? D3D11_SB_OPERAND_TYPE_INPUT_JOIN_INSTANCE_ID
                                                  : D3D11_SB_OPERAND_TYPE_INPUT_FORK_INSTANCE_ID,
                                             D3D10_SB_OPERAND_INDEX_0D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
        End();
    };

    /* Inputs by register and component */
    std::vector<HC_IR_ELEMENT*> Inputs;
    for (UINT Index = 0; Index < Ir.Inputs.size(); Index++)
    {
        if (PhaseInputs[Index] != 0)
            Inputs.push_back(&Ir.Inputs[Index]);
    }
    std::stable_sort(Inputs.begin(), Inputs.end(), [](const HC_IR_ELEMENT* Left, const HC_IR_ELEMENT* Right) {
        if (Left->Special != Right->Special)
            return Left->Special != FALSE;
        if (Left->Register != Right->Register)
            return Left->Register < Right->Register;
        return Left->FirstComponent < Right->FirstComponent;
    });

    for (HC_IR_ELEMENT* Element : Inputs)
    {
        UINT Mask = PhaseInputs[Element - Ir.Inputs.data()] << Element->FirstComponent;
        BOOL System = Element->SystemValue != D3D_NAME_UNDEFINED;

        if (Element->Special)
        {
            HC_LOC Special;
            HC_IR_VALUE Probe;

            if (!PhaseSpecials.count(Element->Name))
                continue;
            if (Element->Name == "vForkInstanceID" || Element->Name == "vJoinInstanceID")
            {
                InstanceDeclaration(FALSE);
                continue;
            }

            Begin(D3D10_SB_OPCODE_DCL_INPUT);
            {
                std::string Name = Element->Name;
                D3D10_SB_OPERAND_TYPE File;

                for (CHAR& Letter : Name)
                    Letter = (CHAR)toupper((UCHAR)Letter);
                File = Name == "SV_DISPATCHTHREADID" ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID
                       : Name == "SV_GROUPID"        ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_GROUP_ID
                       : Name == "SV_GROUPTHREADID"  ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP
                       : Name == "SV_GROUPINDEX"     ? D3D11_SB_OPERAND_TYPE_INPUT_THREAD_ID_IN_GROUP_FLATTENED
                       : Name == "SV_GSINSTANCEID"   ? D3D11_SB_OPERAND_TYPE_INPUT_GS_INSTANCE_ID
                       : Name == "SV_DOMAINLOCATION" ? D3D11_SB_OPERAND_TYPE_INPUT_DOMAIN_POINT
                       : Name == "SV_PRIMITIVEID"    ? D3D10_SB_OPERAND_TYPE_INPUT_PRIMITIVEID
                                                     : D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT_ID;
                /* Scalar system values are declared without components */
                if (HcIsScalarFile(File))
                {
                    Instruction.push_back(HcOperandToken(File, D3D10_SB_OPERAND_INDEX_0D) |
                                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
                }
                else
                {
                    Instruction.push_back(HcOperandToken(File, D3D10_SB_OPERAND_INDEX_0D) |
                                          ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                                          ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                                          (PhaseInputs[Element - Ir.Inputs.data()] << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT));
                }
            }
            End();
            (VOID)Special;
            (VOID)Probe;
            continue;
        }

        if (Target.Stage == 'p')
        {
            BOOL Generated = Element->SystemValue == D3D_NAME_IS_FRONT_FACE || Element->SystemValue == D3D_NAME_PRIMITIVE_ID ||
                             Element->SystemValue == D3D_NAME_SAMPLE_INDEX || Element->SystemValue == D3D_NAME_RENDER_TARGET_ARRAY_INDEX ||
                             Element->SystemValue == D3D_NAME_VIEWPORT_ARRAY_INDEX;
            UINT Opcode = !System ? D3D10_SB_OPCODE_DCL_INPUT_PS
                          : Generated ? D3D10_SB_OPCODE_DCL_INPUT_PS_SGV
                                      : D3D10_SB_OPCODE_DCL_INPUT_PS_SIV;

            Begin(Opcode);
            if (Opcode != D3D10_SB_OPCODE_DCL_INPUT_PS_SGV)
                Instruction.back() |= ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(HcInterpolation(*Element));
            else if (Element->SystemValue != D3D_NAME_IS_FRONT_FACE && Element->SystemValue != D3D_NAME_SAMPLE_INDEX)
                Instruction.back() |= ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(D3D10_SB_INTERPOLATION_CONSTANT);
            else
                Instruction.back() |= ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(D3D10_SB_INTERPOLATION_CONSTANT);
            DestRegister(HC_LOC{ D3D10_SB_OPERAND_TYPE_INPUT, Element->Register }, Mask);
            if (System)
                Instruction.push_back(ENCODE_D3D10_SB_NAME(HcSbName(Element->SystemValue)));
            End();
            continue;
        }

        /* Control points of patch stages are plain inputs */
        if (System && Target.Stage != 'h' && Target.Stage != 'd')
        {
            Begin(Element->SystemValue == D3D_NAME_VERTEX_ID || Element->SystemValue == D3D_NAME_INSTANCE_ID ||
                          Element->SystemValue == D3D_NAME_PRIMITIVE_ID
                      ? D3D10_SB_OPCODE_DCL_INPUT_SGV
                      : D3D10_SB_OPCODE_DCL_INPUT_SIV);
            InputOperand(Element->Register, Mask);
            Instruction.push_back(ENCODE_D3D10_SB_NAME(HcSbName(Element->SystemValue)));
            End();
            continue;
        }

        Begin(D3D10_SB_OPCODE_DCL_INPUT);
        InputOperand(Element->Register, Mask);
        End();
    }

    /* Patch constants a domain shader or a fork phase reads */
    for (UINT Index = 0; Index < Ir.Patch.size(); Index++)
    {
        const HC_IR_ELEMENT& Element = Ir.Patch[Index];

        if (Index >= PhasePatch.size() || PhasePatch[Index] == 0)
            continue;
        Begin(D3D10_SB_OPCODE_DCL_INPUT);
        Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_INPUT_PATCH_CONSTANT, D3D10_SB_OPERAND_INDEX_1D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                              ((PhasePatch[Index] << Element.FirstComponent) << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT));
        Instruction.push_back(Element.Register);
        End();
    }

    if (PhaseSpecials.count("vJoinInstanceID"))
        InstanceDeclaration(TRUE);

    /* Control point outputs a fork phase reads back */
    for (UINT Index = 0; Index < PhaseControl.size(); Index++)
    {
        const HC_IR_ELEMENT& Element = Ir.Outputs[Index];

        if (PhaseControl[Index] == 0)
            continue;
        Begin(D3D10_SB_OPCODE_DCL_INPUT);
        Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_OUTPUT_CONTROL_POINT, D3D10_SB_OPERAND_INDEX_2D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) |
                              ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE) |
                              ((PhaseControl[Index] << Element.FirstComponent) << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT));
        Instruction.push_back(Ir.OutputControlPoints);
        Instruction.push_back(Element.Register);
        End();
    }

    auto EmitOutputs = [&]() {
        /* Outputs */
        std::vector<HC_IR_ELEMENT*> Outputs;
        /* Outputs nothing writes are not declared */
        for (UINT Index = 0; Index < OutList->size(); Index++)
        {
            HC_IR_ELEMENT& Element = (*OutList)[Index];

            if (Phase != nullptr ? PhaseOutputs[Index] != 0 : Element.UsedMask != 0)
                Outputs.push_back(&Element);
        }
        std::stable_sort(Outputs.begin(), Outputs.end(), [](const HC_IR_ELEMENT* Left, const HC_IR_ELEMENT* Right) {
            if (Left->Register != Right->Register)
                return Left->Register < Right->Register;
            return Left->FirstComponent < Right->FirstComponent;
        });

        for (HC_IR_ELEMENT* Element : Outputs)
        {
            UINT Mask = ((1u << Element->Components) - 1) << Element->FirstComponent;

            /* A patch phase declares the components it writes */
            if (Phase != nullptr)
                Mask = PhaseOutputs[Element - OutList->data()] << Element->FirstComponent;

            if (Element->Register == HC_NONE)
            {
                D3D10_SB_OPERAND_TYPE File = Element->SystemValue == D3D_NAME_DEPTH ? D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH
                                             : Element->SystemValue == D3D_NAME_COVERAGE ? D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK
                                             : Element->SystemValue == D3D_NAME_DEPTH_GREATER_EQUAL
                                                 ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL
                                             : Element->SystemValue == D3D_NAME_DEPTH_LESS_EQUAL ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL
                                                                                               : HC_OPERAND_STENCIL_REF;

                Begin(D3D10_SB_OPCODE_DCL_OUTPUT);
                Instruction.push_back(HcOperandToken(File, D3D10_SB_OPERAND_INDEX_0D) |
                                      ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_1_COMPONENT));
                End();
                continue;
            }

            /* Control point outputs are plain values to the tessellator, whatever their semantic */
            if (Element->SystemValue != D3D_NAME_UNDEFINED && Element->SystemValue != D3D_NAME_TARGET &&
                !(Target.Stage == 'h' && OutList == &Ir.Outputs))
            {
                UINT Name = HcSbName(Element->SystemValue);

                /* Tessellation factors name each edge on its own */
                switch (Element->SystemValue)
                {
                    case D3D_NAME_FINAL_QUAD_EDGE_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_QUAD_U_EQ_0_EDGE_TESSFACTOR + Element->Index;
                        break;
                    case D3D_NAME_FINAL_QUAD_INSIDE_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_QUAD_U_INSIDE_TESSFACTOR + Element->Index;
                        break;
                    case D3D_NAME_FINAL_TRI_EDGE_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_TRI_U_EQ_0_EDGE_TESSFACTOR + Element->Index;
                        break;
                    case D3D_NAME_FINAL_TRI_INSIDE_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_TRI_INSIDE_TESSFACTOR;
                        break;
                    case D3D_NAME_FINAL_LINE_DETAIL_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_LINE_DETAIL_TESSFACTOR;
                        break;
                    case D3D_NAME_FINAL_LINE_DENSITY_TESSFACTOR:
                        Name = D3D11_SB_NAME_FINAL_LINE_DENSITY_TESSFACTOR;
                        break;
                    default:
                        break;
                }

                Begin(D3D10_SB_OPCODE_DCL_OUTPUT_SIV);
                DestRegister(HC_LOC{ D3D10_SB_OPERAND_TYPE_OUTPUT, Element->Register }, Mask);
                Instruction.push_back(ENCODE_D3D10_SB_NAME((D3D10_SB_NAME)Name));
                End();
                continue;
            }

            Begin(D3D10_SB_OPCODE_DCL_OUTPUT);
            DestRegister(HC_LOC{ D3D10_SB_OPERAND_TYPE_OUTPUT, Element->Register }, Mask);
            End();
        }


    };

    if (Target.Stage == 'g')
    {
        if (Temps != 0)
        {
            Begin(D3D10_SB_OPCODE_DCL_TEMPS);
            Instruction.push_back(Temps);
            End();
        }


        Begin(D3D10_SB_OPCODE_DCL_GS_INPUT_PRIMITIVE);
        Instruction.back() |= ENCODE_D3D10_SB_GS_INPUT_PRIMITIVE((D3D10_SB_PRIMITIVE)Ir.InputPrimitive);
        End();
        if (Sm5)
        {
            Begin(D3D11_SB_OPCODE_DCL_STREAM);
            Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_STREAM, D3D10_SB_OPERAND_INDEX_1D) |
                                  ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
            Instruction.push_back(0);
            End();
        }
        Begin(D3D10_SB_OPCODE_DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY);
        Instruction.back() |= ENCODE_D3D10_SB_GS_OUTPUT_PRIMITIVE_TOPOLOGY((D3D10_SB_PRIMITIVE_TOPOLOGY)Ir.OutputTopology);
        End();
        EmitOutputs();
        Begin(D3D10_SB_OPCODE_DCL_MAX_OUTPUT_VERTEX_COUNT);
        Instruction.push_back(Ir.MaxVertices);
        End();
        if (EntryPoint->Attributes.Instance != 0)
        {
            Begin(D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT);
            Instruction.push_back(EntryPoint->Attributes.Instance);
            End();
        }
        return;
    }

    EmitOutputs();

    if (Temps != 0)
    {
        Begin(D3D10_SB_OPCODE_DCL_TEMPS);
        Instruction.push_back(Temps);
        End();
    }

    /* The outputs an instanced phase writes through its instance index */
    for (const HC_IR_OUTPUT& Write : *WriteList)
    {
        const HC_IR_ELEMENT& Element = (*OutList)[Write.Element];

        if (Write.Count < 2)
            continue;
        Begin(D3D10_SB_OPCODE_DCL_INDEX_RANGE);
        DestRegister(HC_LOC{ D3D10_SB_OPERAND_TYPE_OUTPUT, Element.Register }, 1u << (Element.FirstComponent + Write.Component));
        Instruction.push_back(Write.Count);
        End();
    }

    for (UINT Index = 0; Index < Ir.Indexables.size(); Index++)
    {
        Begin(D3D10_SB_OPCODE_DCL_INDEXABLE_TEMP);
        Instruction.push_back(Index);
        Instruction.push_back(Ir.Indexables[Index].second);
        /* The reference declares every element four components wide */
        Instruction.push_back(4);
        End();
        Out.Stat[HcStatTempArrays] += Ir.Indexables[Index].second;
    }

    for (HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        if (!Resource.Used || !Resource.Shared)
            continue;
        Begin(D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED);
        Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_THREAD_GROUP_SHARED_MEMORY, D3D10_SB_OPERAND_INDEX_1D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
        Instruction.push_back(Resource.Slot);
        Instruction.push_back(Resource.Stride);
        Instruction.push_back(Resource.Count);
        End();
    }

    if (Target.Stage == 'c')
    {
        Begin(D3D11_SB_OPCODE_DCL_THREAD_GROUP);
        Instruction.push_back(std::max<UINT>(1, EntryPoint->Attributes.NumThreads[0]));
        Instruction.push_back(std::max<UINT>(1, EntryPoint->Attributes.NumThreads[1]));
        Instruction.push_back(std::max<UINT>(1, EntryPoint->Attributes.NumThreads[2]));
        End();
    }
}

VOID
HcCodegen::Emit(
    _In_ UINT First,
    _In_ UINT Last)
{
    for (UINT Position = First; Position < Last; Position++)
    {
        const HC_VINST& Entry = Code[Position];

        HC_CODE_MARK Mark;

        Mark.Token = (UINT)Instruction.size() + 2;
        Mark.Site = Entry.Site;
        Mark.Reads = Entry.Src;
        Mark.Writes = Entry.Dest;
        if (Entry.Kind == HcVOp)
        {
            const HC_IR_INST& Inst = Ir.Insts[Entry.Inst];

            Mark.Reads = Inst.Args;
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                Mark.Writes.push_back(Inst.Result[Lane]);
        }
        else if (Entry.Kind == HcVOutput)
        {
            Mark.Writes.clear();
        }
        Out.Sites.push_back(Mark);
        switch (Entry.Kind)
        {
            case HcVCall:
            {
                const HC_IR_NODE& Node = Ir.Nodes[Entry.Inst];

                Begin(D3D11_SB_OPCODE_INTERFACE_CALL);
                Instruction.push_back(Node.Edge);
                Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_INTERFACE, D3D10_SB_OPERAND_INDEX_2D) |
                                      ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT) |
                                      ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_IMMEDIATE32) |
                                      ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(
                                          1, Entry.Src.empty() ? D3D10_SB_OPERAND_INDEX_IMMEDIATE32
                                                               : D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE));
                Instruction.push_back(Ir.Interfaces[Node.Inst].Variable->Offset);
                Instruction.push_back(Node.CaseValue);
                if (!Entry.Src.empty())
                    RelativeIndex(Entry.Src[0]);
                End();
                break;
            }
            case HcVBody:
            {
                UINT End2 = Position + 1;
                UINT Depth = 0;

                /* Bodies come after the program; nested calls keep their own bodies inside */
                while (End2 < Last && !(Code[End2].Kind == HcVBodyEnd && Depth == 0))
                {
                    if (Code[End2].Kind == HcVBody)
                        Depth++;
                    else if (Code[End2].Kind == HcVBodyEnd)
                        Depth--;
                    End2++;
                }
                Deferred.push_back({ Entry.Inst, Position + 1, End2 });
                Position = End2;
                break;
            }
            case HcVBodyEnd:
            case HcVCallEnd:
                break;
            case HcVOp:
                EmitOp(Entry.Inst);
                break;
            case HcVMove:
                EmitMove(Entry.Dest, Entry.Src);
                break;
            case HcVOutput:
            {
                std::vector<UINT> Dest;
                std::vector<UINT> Sources;

                /* Output writes go through locations made up for the occasion */
                for (size_t Index = 0; Index < Entry.Src.size(); Index++)
                {
                    const HC_IR_OUTPUT& Write = (*WriteList)[Entry.Dest[Index]];
                    const HC_IR_ELEMENT& Element = (*OutList)[Write.Element];
                    UINT Value = Entry.Src[Index];
                    HC_LOC From = Where(Value);
                    HC_LOC To;

                    if (Element.Register == HC_NONE)
                    {
                        To.File = Element.SystemValue == D3D_NAME_DEPTH ? D3D10_SB_OPERAND_TYPE_OUTPUT_DEPTH
                                  : Element.SystemValue == D3D_NAME_COVERAGE ? D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK
                                  : Element.SystemValue == D3D_NAME_DEPTH_GREATER_EQUAL
                                      ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_GREATER_EQUAL
                                  : Element.SystemValue == D3D_NAME_DEPTH_LESS_EQUAL ? D3D11_SB_OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL
                                                                                    : HC_OPERAND_STENCIL_REF;
                    }
                    else
                    {
                        To.File = D3D10_SB_OPERAND_TYPE_OUTPUT;
                        To.Index = Element.Register;
                    }
                    To.Component = Element.FirstComponent + Write.Component;
                    if (Entry.Dest[Index] < WriteIndex.size())
                        To.PointIndex = WriteIndex[Entry.Dest[Index]];

                    if (From.File == To.File && From.Index == To.Index && From.Component == To.Component &&
                        To.PointIndex == HC_NONE)
                    {
                        continue;
                    }

                    UINT Pseudo = Ir.NewValue(HcValueUndef);
                    Placed.resize(Ir.Values.size(), FALSE);
                    Location.resize(Ir.Values.size());
                    Group.resize(Ir.Values.size(), HC_NONE);
                    Placed[Pseudo] = TRUE;
                    Location[Pseudo] = To;
                    Dest.push_back(Pseudo);
                    Sources.push_back(Value);
                }

                EmitMove(Dest, Sources);
                break;
            }
            case HcVIf:
                Begin(D3D10_SB_OPCODE_IF);
                Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(Entry.OnZero ? D3D10_SB_INSTRUCTION_TEST_ZERO
                                                                                           : D3D10_SB_INSTRUCTION_TEST_NONZERO);
                SourceScalar(Entry.Src[0]);
                End();
                break;
            case HcVElse:
                Begin(D3D10_SB_OPCODE_ELSE);
                End();
                break;
            case HcVEndIf:
                Begin(D3D10_SB_OPCODE_ENDIF);
                End();
                break;
            case HcVLoop:
                Begin(D3D10_SB_OPCODE_LOOP);
                End();
                break;
            case HcVEndLoop:
                Begin(D3D10_SB_OPCODE_ENDLOOP);
                End();
                break;
            case HcVSwitch:
                Begin(D3D10_SB_OPCODE_SWITCH);
                SourceScalar(Entry.Src[0]);
                End();
                break;
            case HcVCase:
                Begin(D3D10_SB_OPCODE_CASE);
                ImmediateScalar(Entry.Inst);
                End();
                break;
            case HcVDefault:
                Begin(D3D10_SB_OPCODE_DEFAULT);
                End();
                break;
            case HcVEndSwitch:
                Begin(D3D10_SB_OPCODE_ENDSWITCH);
                End();
                break;
            case HcVBreak:
                Begin(D3D10_SB_OPCODE_BREAK);
                End();
                break;
            case HcVBreakC:
                Begin(D3D10_SB_OPCODE_BREAKC);
                Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(Entry.OnZero ? D3D10_SB_INSTRUCTION_TEST_ZERO
                                                                                           : D3D10_SB_INSTRUCTION_TEST_NONZERO);
                SourceScalar(Entry.Src[0]);
                End();
                break;
            case HcVContinue:
                Begin(D3D10_SB_OPCODE_CONTINUE);
                End();
                break;
            case HcVContinueC:
                Begin(D3D10_SB_OPCODE_CONTINUEC);
                Instruction.back() |= ENCODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(Entry.OnZero ? D3D10_SB_INSTRUCTION_TEST_ZERO
                                                                                           : D3D10_SB_INSTRUCTION_TEST_NONZERO);
                SourceScalar(Entry.Src[0]);
                End();
                break;
            case HcVRet:
                Begin(D3D10_SB_OPCODE_RET);
                End();
                break;
        }
        NoteWrites(Position);
    }
}

/* Records the temp components the entry at Position wrote */
VOID
HcCodegen::NoteWrites(
    _In_ UINT Position)
{
    const HC_VINST& Entry = Code[Position];
    auto Write = [&](UINT Value) {
        if (Value >= Placed.size() || !Placed[Value] || Location[Value].File != D3D10_SB_OPERAND_TYPE_TEMP)
            return;

        UINT Slot = Location[Value].Index * 4 + Location[Value].Component;

        if (Slot >= TempWrites.size())
            TempWrites.resize(Slot + 1, HC_NONE);
        TempWrites[Slot] = Position;
    };

    if (Entry.Kind == HcVOp)
    {
        for (UINT Lane = 0; Lane < Ir.Insts[Entry.Inst].Width; Lane++)
        {
            if (Ir.Insts[Entry.Inst].Result[Lane] != HC_NONE)
                Write(Ir.Insts[Entry.Inst].Result[Lane]);
        }
    }
    else if (Entry.Kind != HcVOutput)
    {
        for (UINT Value : Entry.Dest)
            Write(Value);
    }
}

/* Groups: one per instruction result set and per run of phis */
VOID
HcCodegen::BuildGroups(VOID)
{
    Group.assign(Ir.Values.size(), HC_NONE);
    for (UINT Index = 0; Index < Ir.Insts.size(); Index++)
    {
        HC_IR_INST& Inst = Ir.Insts[Index];
        std::vector<UINT> Lanes;

        if (Inst.Dead)
            continue;
        for (UINT Lane = 0; Lane < Inst.Width; Lane++)
        {
            if (Inst.Result[Lane] != HC_NONE)
            {
                Group[Inst.Result[Lane]] = (UINT)Groups.size();
                Lanes.push_back(Inst.Result[Lane]);
            }
        }
        if (!Lanes.empty())
        {
            if (HcIsDoubleOp(Inst.Op) && HcMakesDouble(Inst.Op))
                Paired.insert((UINT)Groups.size());
            Groups.push_back(Lanes);
        }
    }

    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        /* Single phis fill groups four at a time, double halves two doubles at a time */
        auto Chunk = [&](std::vector<HC_IR_PHI>& Phis) {
            std::vector<UINT> Lanes;
            std::vector<UINT> Halves;

            for (size_t Index = 0; Index < Phis.size(); Index++)
            {
                std::vector<UINT>& Into = Phis[Index].Pair ? Halves : Lanes;
                UINT Take = Phis[Index].Pair && Index + 1 < Phis.size() ? 2 : 1;

                if (Into.size() + Take > 4)
                {
                    if (&Into == &Halves)
                        Paired.insert((UINT)Groups.size());
                    Groups.push_back(Into);
                    Into.clear();
                }
                for (UINT Part = 0; Part < Take; Part++)
                {
                    Group[Phis[Index + Part].Result] = (UINT)Groups.size();
                    Into.push_back(Phis[Index + Part].Result);
                }
                Index += Take - 1;
            }
            for (std::vector<UINT>* Into : { &Lanes, &Halves })
            {
                if (Into->empty())
                    continue;
                for (UINT Value : *Into)
                    Group[Value] = (UINT)Groups.size();
                if (Into == &Halves)
                    Paired.insert((UINT)Groups.size());
                Groups.push_back(*Into);
            }
        };

        Chunk(Node.Phis);
        Chunk(Node.ExitPhis);
    }
}

/* A control point phase that hands every input control point on as it is needs no code */
BOOL
HcCodegen::PassThrough(VOID)
{
    std::vector<UINT> Passed(Ir.Inputs.size(), 0);

    if (Ir.InputControlPoints != Ir.OutputControlPoints || Ir.EmptyJoins != 0 || Ir.Writes.empty())
        return FALSE;

    for (const HC_IR_OUTPUT& Write : Ir.Writes)
    {
        const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Write.Value)];
        const HC_IR_ELEMENT& Output = Ir.Outputs[Write.Element];

        if (Info.Kind != HcValueInput || Info.Space != HC_SPACE_INPUT || Info.Index == HC_NONE || Info.Vertex != 0)
            return FALSE;

        const HC_IR_VALUE& Point = Ir.Values[Ir.Resolve(Info.Index)];
        const HC_IR_ELEMENT& Input = Ir.Inputs[Info.Element];

        if (Point.Kind != HcValueInput || !Ir.Inputs[Point.Element].Special ||
            _stricmp(Ir.Inputs[Point.Element].Name.c_str(), "SV_OutputControlPointID") != 0)
        {
            return FALSE;
        }
        if (Input.Special || Input.Register != Output.Register || Input.FirstComponent + Info.Offset != Output.FirstComponent + Write.Component)
            return FALSE;
        Passed[Info.Element] |= 1u << Info.Offset;
    }

    for (UINT Index = 0; Index < Ir.Inputs.size(); Index++)
    {
        if (!Ir.Inputs[Index].Special && Passed[Index] != (1u << Ir.Inputs[Index].Components) - 1)
            return FALSE;
    }
    return TRUE;
}

/* One program body: linear code, registers, declarations and tokens */
VOID
HcCodegen::BuildPhase(
    _In_ UINT EntryBlock)
{
    HC_VINST Final;
    /* Hull shader patch phases end where the patch function returns */
    UINT ReturnSite = EntryBlock == Ir.Entry ? Ir.ReturnSite : Ir.PatchReturnSite;
    size_t First;
    size_t EarlyEnd;

    Code.clear();
    LoopRanges.clear();
    Temps = 0;

    /* Outputs copied straight from inputs or constants are written first, the rest at the end */
    HC_VINST Early;

    Early.Kind = HcVOutput;
    Final.Kind = HcVOutput;
    Early.Site = ReturnSite;
    Final.Site = ReturnSite;
    {
        /* Outputs are written in register order, so only leading registers that are plain copies move up */
        std::vector<UINT> Order;
        std::set<UINT> Computed;
        BOOL Leading = TRUE;

        auto Copy = [&](UINT Index) -> BOOL {
            UINT Value = (*WriteList)[Index].Value;
            HC_VALUE_KIND Kind = Ir.Values[Value].Kind;

            /* A read through a computed index waits for its index */
            if (Ir.Values[Value].Index != HC_NONE && Allocatable(Ir.Resolve(Ir.Values[Value].Index)))
                return FALSE;
            return (Kind == HcValueInput || Kind == HcValueConst || Kind == HcValueBuffer) && (*WriteList)[Index].Index == HC_NONE;
        };
        for (UINT Index = 0; Index < WriteList->size(); Index++)
        {
            if (!Copy(Index))
                Computed.insert((*OutList)[(*WriteList)[Index].Element].Register);
        }

        for (UINT Index = 0; Index < WriteList->size(); Index++)
            Order.push_back(Index);
        std::stable_sort(Order.begin(), Order.end(), [&](UINT Left, UINT Right) {
            const HC_IR_ELEMENT& A = (*OutList)[(*WriteList)[Left].Element];
            const HC_IR_ELEMENT& B = (*OutList)[(*WriteList)[Right].Element];

            if (A.Register != B.Register)
                return A.Register < B.Register;
            return A.FirstComponent + (*WriteList)[Left].Component < B.FirstComponent + (*WriteList)[Right].Component;
        });

        for (UINT Index : Order)
        {
            UINT Value = (*WriteList)[Index].Value;

            if (Computed.count((*OutList)[(*WriteList)[Index].Element].Register))
                Leading = FALSE;
            if (Leading)
            {
                Early.Dest.push_back(Index);
                Early.Src.push_back(Value);
            }
        }

        for (UINT Index = 0; Index < WriteList->size(); Index++)
        {
            if (std::find(Early.Dest.begin(), Early.Dest.end(), Index) != Early.Dest.end())
                continue;
            Final.Dest.push_back(Index);
            Final.Src.push_back((*WriteList)[Index].Value);
        }
    }
    /* Index copies the early output writes need go with the next instruction reading through them, the others
       with the writes */
    GatherScopes.emplace_back();
    ScheduledBlock = HC_NONE;
    WriteIndex.assign(WriteList->size(), HC_NONE);
    if (!(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION) && Schedule(EntryBlock))
    {
        /* Each output element is written where the schedule put it */
        First = Code.size();
        LinearizeNodes(EntryBlock);
        PlaceOutputs(HC_NONE);
        ScheduledBlock = HC_NONE;
        MarkSites(First, ReturnSite);
        GatherScopes.pop_back();
    }
    else
    {
        First = Code.size();
        for (UINT& Value : Early.Src)
            Value = LocalPoint(Value);
        if (!Early.Src.empty())
            Code.push_back(Early);
        EarlyEnd = Code.size();
        LinearizeNodes(EntryBlock);
        for (size_t Index = First; Index < EarlyEnd; Index++)
        {
            UINT CopySite = ReturnSite;

            if (Code[Index].Site != HC_NONE)
                continue;
            if (Code[Index].Kind == HcVMove && !Code[Index].Dest.empty())
            {
                UINT Temp = Code[Index].Dest[0];
                auto Through = [&](UINT Value) { return Value < Ir.Values.size() && Ir.Values[Value].Index == Temp; };

                for (size_t Later = EarlyEnd; Later < Code.size(); Later++)
                {
                    const HC_VINST& Entry = Code[Later];
                    BOOL Reads = std::any_of(Entry.Src.begin(), Entry.Src.end(), Through);

                    if (Entry.Kind == HcVOp)
                        Reads = Reads || std::any_of(Ir.Insts[Entry.Inst].Args.begin(), Ir.Insts[Entry.Inst].Args.end(), Through);
                    if (Reads)
                    {
                        if (Entry.Site != HC_NONE)
                            CopySite = Entry.Site;
                        break;
                    }
                }
            }
            Code[Index].Site = CopySite;
        }
        First = Code.size();
        for (UINT& Value : Final.Src)
            Value = LocalPoint(Value);
        for (UINT Write : Final.Dest)
        {
            if ((*WriteList)[Write].Index != HC_NONE)
                WriteIndex[Write] = LocalIndex((*WriteList)[Write].Index);
        }
        GatherScopes.pop_back();
        Code.push_back(Final);
        MarkSites(First, ReturnSite);
    }

    Allocate();

    /* Components this phase reads and writes */
    PhaseInputs.assign(Ir.Inputs.size(), 0);
    PhasePatch.assign(Ir.Patch.size(), 0);
    PhaseControl.assign(Target.Stage == 'h' && OutList != &Ir.Outputs ? Ir.Outputs.size() : 0, 0);
    for (const HC_VINST& Entry : Code)
    {
        auto Note = [&](UINT Value) {
            const HC_IR_VALUE& Info = Ir.Values[Value];

            if (Info.Kind != HcValueInput || Info.Space == HC_SPACE_ICB)
                return;
            if (Info.Space == HC_SPACE_PATCH)
            {
                PhasePatch[Info.Element] |= 1u << Info.Offset;
                Ir.Patch[Info.Element].UsedMask |= 1u << Info.Offset;
            }
            else if (Info.Space == HC_SPACE_CONTROL_OUT)
            {
                if (Info.Element < PhaseControl.size())
                    PhaseControl[Info.Element] |= 1u << Info.Offset;
            }
            else
            {
                PhaseInputs[Info.Element] |= 1u << Info.Offset;
                Ir.Inputs[Info.Element].UsedMask |= 1u << Info.Offset;
                if (Ir.Inputs[Info.Element].Special)
                    PhaseSpecials.insert(Ir.Inputs[Info.Element].Name);
            }
        };

        if (Entry.Kind == HcVOp)
        {
            for (UINT Arg : Ir.Insts[Entry.Inst].Args)
                Note(Arg);
        }
        for (UINT Value : Entry.Src)
            Note(Value);
    }
    PhaseOutputs.assign(OutList->size(), 0);
    for (const HC_IR_OUTPUT& Write : *WriteList)
    {
        for (UINT Instance = 0; Instance < Write.Count && Write.Element + Instance < OutList->size(); Instance++)
        {
            (*OutList)[Write.Element + Instance].UsedMask |= 1u << Write.Component;
            PhaseOutputs[Write.Element + Instance] |= 1u << Write.Component;
        }
    }
    for (const HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead || Inst.Op != HcIrEmit)
            continue;
        for (UINT Index = 0; Index < Inst.Args.size() && Index < Ir.StreamSlots.size(); Index++)
            Ir.Outputs[Ir.StreamSlots[Index].Element].UsedMask |= 1u << Ir.StreamSlots[Index].Component;
    }

    EmitDeclarations();
    Deferred.clear();
    TempWrites.clear();
    Emit(0, (UINT)Code.size());
    {
        HC_CODE_MARK Mark;

        Mark.Token = (UINT)Instruction.size() + 2;
        Mark.Site = ReturnSite;
        Out.Sites.push_back(Mark);
    }
    Begin(D3D10_SB_OPCODE_RET);
    End();

    /* Function bodies follow the program, each a label up to its own ret */
    for (size_t Index = 0; Index < Deferred.size(); Index++)
    {
        std::array<UINT, 3> Range = Deferred[Index];

        Begin(D3D10_SB_OPCODE_LABEL);
        Instruction.push_back(HcOperandToken(D3D11_SB_OPERAND_TYPE_FUNCTION_BODY, D3D10_SB_OPERAND_INDEX_1D) |
                              ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_0_COMPONENT));
        Instruction.push_back(Range[0]);
        End();
        Emit(Range[1], Range[2]);
        Begin(D3D10_SB_OPCODE_RET);
        End();
    }

    Out.TempCount = std::max(Out.TempCount, Temps);

    /* Temp register and component of every value that has one, for debug variable locations; each hull
       shader phase places its own values */
    if (Out.TempOf.size() < Location.size())
        Out.TempOf.resize(Location.size(), { HC_NONE, 0 });
    for (UINT Value = 0; Value < Location.size() && Value < Placed.size(); Value++)
    {
        if (Placed[Value] && Location[Value].File == D3D10_SB_OPERAND_TYPE_TEMP)
            Out.TempOf[Value] = { Location[Value].Index, Location[Value].Component };
    }
}

BOOL
HcCodegen::Run(VOID)
{
    D3D10_SB_TOKENIZED_PROGRAM_TYPE Type;

    Sm5 = Target.Major >= 5;
    Sm51 = Target.Major == 5 && Target.Minor == 1;
    OutList = &Ir.Outputs;
    WriteList = &Ir.Writes;

    if (!HcSplitDoubles(Ir))
    {
        Diag.Error(nullptr, 4500, "internal error: a double reached an operation without a double form");
        return FALSE;
    }
    if (!HcLoadTextureBuffers(Program, Ir, Target, Diag))
        return FALSE;

    FoldModifiers();
    NarrowResults();
    if (!(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION))
    {
        NegatedMads();
        HcVectorize(Ir);
        WidenOutputs();
    }
    if (!AssignSlots())
        return FALSE;

    /* Signatures; shader models 2 and 3 give every semantic its own register */
    PackSignature(Ir.Inputs, Target.Stage == 'v' || Target.LegacyMajor != 0, FALSE);
    PackSignature(Ir.Outputs, Target.LegacyMajor != 0 && Target.Stage == 'v', Target.Stage == 'p');
    PackSignature(Ir.Patch, FALSE, FALSE);

    BuildGroups();

    /* Readers of every value, for gathers that can take a producer's register */
    IrUses.assign(Ir.Values.size(), 0);
    for (const HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead)
            continue;
        for (UINT Arg : Inst.Args)
        {
            IrUses[Arg]++;
            if (Ir.Values[Arg].Index != HC_NONE)
                IrUses[Ir.Values[Arg].Index]++;
        }
    }
    for (const HC_IR_NODE& Node : Ir.Nodes)
    {
        if (Node.Condition != HC_NONE)
            IrUses[Node.Condition]++;
        for (const HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT Input : Phi.Inputs)
                IrUses[Input]++;
        }
        for (const HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                IrUses[Input]++;
        }
    }
    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        IrUses[Write.Value]++;
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        IrUses[Write.Value]++;

    if (Target.Stage == 'h' || Target.Stage == 'd')
        EmitPatchDeclarations();
    EmitGlobalDeclarations();

    if (Target.Stage == 'h')
    {
        if (!PassThrough())
        {
            Begin(D3D11_SB_OPCODE_HS_CONTROL_POINT_PHASE);
            End();
            BuildPhase(Ir.Entry);
        }
        else
        {
            std::vector<UINT> Source(Ir.Outputs.size(), HC_NONE);

            /* The signatures still read and write every control point component */
            for (const HC_IR_OUTPUT& Write : Ir.Writes)
            {
                const HC_IR_VALUE& Info = Ir.Values[Ir.Resolve(Write.Value)];

                Ir.Outputs[Write.Element].UsedMask |= 1u << Write.Component;
                Ir.Inputs[Info.Element].UsedMask |= 1u << Info.Offset;
                Source[Write.Element] = Info.Element;
            }

            /* Control point outputs the patch function reads are the input control points */
            for (HC_IR_VALUE& Value : Ir.Values)
            {
                if (Value.Kind == HcValueInput && Value.Space == HC_SPACE_CONTROL_OUT && Value.Element < Source.size() &&
                    Source[Value.Element] != HC_NONE)
                {
                    Value.Space = HC_SPACE_CONTROL_IN;
                    Value.Element = Source[Value.Element];
                }
            }
        }

        if (!Ir.Phases.empty())
        {
            OutList = &Ir.Patch;
            for (const HC_IR_PHASE& Each : Ir.Phases)
            {
                PhaseSpecials.clear();
                PhaseSpecials.insert("$fork");
                Phase = &Each;
                PhaseWrites.clear();
                for (UINT Write : Each.Writes)
                    PhaseWrites.push_back(Ir.PatchWrites[Write]);
                WriteList = &PhaseWrites;
                Begin(Each.Join ? D3D11_SB_OPCODE_HS_JOIN_PHASE : D3D11_SB_OPCODE_HS_FORK_PHASE);
                End();
                BuildPhase(Each.Block);
            }
            Phase = nullptr;
            OutList = &Ir.Outputs;
            WriteList = &Ir.Writes;
        }
        else if (Ir.PatchEntry != HC_NONE)
        {
            PhaseSpecials.clear();
            PhaseSpecials.insert("$fork");
            OutList = &Ir.Patch;
            WriteList = &Ir.PatchWrites;
            Begin(D3D11_SB_OPCODE_HS_FORK_PHASE);
            End();
            BuildPhase(Ir.PatchEntry);
            OutList = &Ir.Outputs;
            WriteList = &Ir.Writes;
        }

        /* Each UAV the program declares leaves an empty join phase behind, unless real joins took them in */
        BOOL Joins = FALSE;

        for (const HC_IR_PHASE& Each : Ir.Phases)
            Joins = Joins || Each.Join;
        for (UINT Index = 0; Index < (Joins ? 0 : Ir.EmptyJoins); Index++)
        {
            Begin(D3D11_SB_OPCODE_HS_JOIN_PHASE);
            End();
            Begin(D3D10_SB_OPCODE_RET);
            End();
        }
    }
    else
    {
        BuildPhase(Ir.Entry);
    }

    for (const HC_IR_RESOURCE& Resource : Ir.Resources)
    {
        if (!Resource.Used || Resource.Shared || !HcIsUavType(Resource.Type))
            continue;
        if (Target.Stage != 'c' && Target.Stage != 'p')
            Out.Requires |= D3D_SHADER_REQUIRES_UAVS_AT_EVERY_STAGE;
        if (Resource.Slot + Resource.Count > 8)
            Out.Requires |= D3D_SHADER_REQUIRES_64_UAVS;
    }
    if (EntryPoint->Attributes.EarlyDepthStencil)
        Out.Requires |= D3D_SHADER_REQUIRES_EARLY_DEPTH_STENCIL;

    if (Target.Stage == 'g')
    {
        Out.Stat[HcStatInputPrimitive] = Ir.InputPrimitive;
        Out.Stat[HcStatOutputTopology] = Ir.OutputTopology;
        Out.Stat[HcStatMaxVertices] = Ir.MaxVertices;
        Out.Stat[HcStatGsInstances] = EntryPoint->Attributes.Instance;
    }
    else if (Target.Stage == 'h')
    {
        Out.Stat[HcStatInputPrimitive] = D3D_PRIMITIVE_1_CONTROL_POINT_PATCH + Ir.InputControlPoints - 1;
        Out.Stat[HcStatControlPoints] = Ir.OutputControlPoints;
        Out.Stat[HcStatTessOutput] = Ir.OutputPrimitive;
        Out.Stat[HcStatTessPartitioning] = Ir.Partitioning;
        Out.Stat[HcStatTessDomain] = Ir.Domain;
    }
    else if (Target.Stage == 'd')
    {
        Out.Stat[HcStatControlPoints] = Ir.InputControlPoints;
        Out.Stat[HcStatTessDomain] = Ir.Domain;
    }

    switch (Target.Stage)
    {
        case 'v':
            Type = D3D10_SB_VERTEX_SHADER;
            break;
        case 'g':
            Type = D3D10_SB_GEOMETRY_SHADER;
            break;
        case 'h':
            Type = D3D11_SB_HULL_SHADER;
            break;
        case 'd':
            Type = D3D11_SB_DOMAIN_SHADER;
            break;
        case 'c':
            Type = D3D11_SB_COMPUTE_SHADER;
            break;
        default:
            Type = D3D10_SB_PIXEL_SHADER;
            break;
    }

    Out.Tokens.clear();
    Out.Tokens.push_back(ENCODE_D3D10_SB_TOKENIZED_PROGRAM_VERSION_TOKEN(Type, Target.Major, Target.Minor));
    Out.Tokens.push_back((UINT)Instruction.size() + 2);
    Out.Tokens.insert(Out.Tokens.end(), Instruction.begin(), Instruction.end());
    Out.Stat[HcStatTemps] = Out.TempCount;
    return Diag.GetRealErrorCount() == 0;
}

BOOL
HcGenerateCode(
    _Inout_ HcProgram& Program,
    _Inout_ HcIr& Ir,
    _In_ HC_FUNCTION* Entry,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag,
    _Out_ HC_SHADER_CODE& Code)
{
    HcCodegen Generator(Program, Ir, Entry, Target, Diag, Code);

    if (!Generator.Run())
        return FALSE;

    for (const HC_IR_ELEMENT& Element : Ir.Inputs)
    {
        if (!Element.Unsupported.empty() && Element.UsedMask != 0)
        {
            Diag.Error(&Element.UnsupportedWhere, 4502, "%s", Element.Unsupported.c_str());
            return FALSE;
        }
    }
    return TRUE;
}
