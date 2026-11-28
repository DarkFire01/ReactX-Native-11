/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Double precision values: from one lane per double to register halves
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

BOOL
HcIsDoubleOp(
    _In_ HC_IR_OP Op)
{
    return Op >= HcIrDAdd && Op <= HcIrDHi;
}

BOOL
HcMakesDouble(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrDEq:
        case HcIrDNe:
        case HcIrDLt:
        case HcIrDGe:
        case HcIrDtoF:
        case HcIrDtoI:
        case HcIrDtoU:
        case HcIrDLo:
        case HcIrDHi:
            return FALSE;
        default:
            return HcIsDoubleOp(Op);
    }
}

BOOL
HcTakesDouble(
    _In_ HC_IR_OP Op,
    _In_ UINT Index)
{
    switch (Op)
    {
        case HcIrDMovc:
            return Index != 0;
        case HcIrFtoD:
        case HcIrItoD:
        case HcIrUtoD:
        case HcIrDMake:
            return FALSE;
        default:
            return HcIsDoubleOp(Op);
    }
}

/* Ops that need the Direct3D 11.1 double extensions */
static BOOL
HcIsDoubleExtension(
    _In_ HC_IR_OP Op)
{
    switch (Op)
    {
        case HcIrDDiv:
        case HcIrDFma:
        case HcIrDRcp:
        case HcIrDtoI:
        case HcIrDtoU:
        case HcIrItoD:
        case HcIrUtoD:
            return TRUE;
        default:
            return FALSE;
    }
}

BOOL
HcSplitDoubles(
    _Inout_ HcIr& Ir)
{
    UINT Count = (UINT)Ir.Values.size();
    std::vector<UINT> Low(Count, HC_NONE);
    std::vector<UINT> High(Count, HC_NONE);

    auto IsWide = [&](UINT Value) -> BOOL { return Value < Count && Ir.Values[Value].Wide; };

    /* Every double gets a value for each half; instruction results keep their id for the low half */
    for (UINT Value = 0; Value < Count; Value++)
    {
        HC_IR_VALUE Info = Ir.Values[Value];

        if (!Info.Wide)
            continue;

        switch (Info.Kind)
        {
            case HcValueConst:
                Low[Value] = Ir.Constant(Info.Bits);
                High[Value] = Ir.Constant(Info.High);
                break;
            case HcValueBuffer:
                Low[Value] = Value;
                High[Value] = Ir.NewValue(HcValueBuffer);
                Ir.Values[High[Value]].Element = Info.Element;
                Ir.Values[High[Value]].Offset = Info.Offset + 4;
                Ir.Values[High[Value]].ArrayIndex = Info.ArrayIndex;
                break;
            case HcValuePhi:
                Low[Value] = Value;
                High[Value] = Ir.NewValue(HcValuePhi);
                Ir.Values[High[Value]].Node = Info.Node;
                break;
            case HcValueInst:
                if (Info.Inst < Ir.Insts.size() && Ir.Insts[Info.Inst].Op == HcIrDMake)
                    break;
                Low[Value] = Value;
                High[Value] = Ir.NewValue(HcValueInst);
                break;
            default:
                Low[Value] = Value;
                High[Value] = Value;
                break;
        }
    }

    for (UINT Id = 0; Id < Ir.Insts.size(); Id++)
    {
        HC_IR_INST& Inst = Ir.Insts[Id];
        std::vector<UINT> Args;

        if (Inst.Dead)
            continue;

        /* Halves taken out of a double resolve to it, so check what the code names before resolving */
        if (!HcIsDoubleOp(Inst.Op))
        {
            for (UINT& Arg : Inst.Args)
            {
                if (IsWide(Arg))
                    return FALSE;
                Arg = Ir.Resolve(Arg);
            }
            continue;
        }
        for (UINT& Arg : Inst.Args)
            Arg = Ir.Resolve(Arg);

        Ir.Doubles = TRUE;
        if (HcIsDoubleExtension(Inst.Op))
            Ir.DoubleExtensions = TRUE;

        /* Making and taking apart doubles needs no code, only the halves change hands */
        if (Inst.Op == HcIrDMake)
        {
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                Low[Inst.Result[Lane]] = Inst.Args[Lane];
                High[Inst.Result[Lane]] = Inst.Args[Inst.Width + Lane];
            }
            Inst.Dead = TRUE;
            continue;
        }
        if (Inst.Op == HcIrDLo || Inst.Op == HcIrDHi)
        {
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                UINT Source = Inst.Args[Lane];

                if (!IsWide(Source) || Low[Source] == HC_NONE)
                    return FALSE;
                Ir.Replaced[Inst.Result[Lane]] = Inst.Op == HcIrDLo ? Low[Source] : High[Source];
            }
            Inst.Dead = TRUE;
            continue;
        }

        for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
        {
            UINT Start = Ir.ArgStart(Inst, Operand);
            UINT Width = Inst.ArgWidth[Operand];
            BOOL Double = HcTakesDouble(Inst.Op, Operand);

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                UINT Value = Inst.Args[Start + Lane];

                if (IsWide(Value) != Double || (Double && Low[Value] == HC_NONE))
                    return FALSE;
                if (Double)
                {
                    Args.push_back(Low[Value]);
                    Args.push_back(High[Value]);
                }
                else
                {
                    Args.push_back(Value);
                }
            }
        }
        for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
        {
            if (HcTakesDouble(Inst.Op, Operand))
                Inst.ArgWidth[Operand] = (UCHAR)(Inst.ArgWidth[Operand] * 2);
        }
        Inst.Args = Args;

        if (HcMakesDouble(Inst.Op))
        {
            UINT Results[2] = { Inst.Result[0], Inst.Result[1] };
            UINT Width = Inst.Width;

            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                Inst.Result[Lane * 2] = Results[Lane];
                Inst.Result[Lane * 2 + 1] = High[Results[Lane]];
                Ir.Values[Results[Lane]].Lane = Lane * 2;
                Ir.Values[High[Results[Lane]]].Inst = Id;
                Ir.Values[High[Results[Lane]]].Lane = Lane * 2 + 1;
            }
            Inst.Width = Width * 2;
        }
    }

    /* A double phi becomes a phi for each half, side by side */
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        for (std::vector<HC_IR_PHI>* List : { &Node.Phis, &Node.ExitPhis })
        {
            std::vector<HC_IR_PHI> Split;

            for (HC_IR_PHI& Phi : *List)
            {
                HC_IR_PHI Upper;

                if (!IsWide(Phi.Result))
                {
                    for (UINT& Input : Phi.Inputs)
                    {
                        if (IsWide(Input))
                            return FALSE;
                        Input = Ir.Resolve(Input);
                    }
                    Split.push_back(Phi);
                    continue;
                }

                for (UINT& Input : Phi.Inputs)
                    Input = Ir.Resolve(Input);

                Upper.Result = High[Phi.Result];
                for (UINT& Input : Phi.Inputs)
                {
                    if (!IsWide(Input) || Low[Input] == HC_NONE)
                        return FALSE;
                    Upper.Inputs.push_back(High[Input]);
                    Input = Low[Input];
                }
                Phi.Pair = TRUE;
                Split.push_back(Phi);
                Split.push_back(Upper);
            }
            *List = Split;
        }

        if (Node.Condition != HC_NONE && IsWide(Node.Condition))
            return FALSE;
    }

    for (const HC_IR_OUTPUT& Write : Ir.Writes)
    {
        if (IsWide(Write.Value))
            return FALSE;
    }
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
    {
        if (IsWide(Write.Value))
            return FALSE;
    }

    for (HC_IR_VALUE& Value : Ir.Values)
        Value.Wide = FALSE;

    /* Halves taken out with DLo and DHi may stand for other values now */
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

    /* Dead halves leave their blocks */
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
    return TRUE;
}
