/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IR cleanups: phi simplification, dead code removal and multiply-add forming
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

#include <functional>

static VOID
HcWalkBlock(
    _In_ HcIr& Ir,
    _In_ UINT Block,
    _In_ const std::function<VOID(UINT Node)>& Visit)
{
    if (Block == HC_NONE)
        return;

    for (UINT Node : Ir.Blocks[Block].Nodes)
    {
        Visit(Node);
        HC_IR_NODE& Entry = Ir.Nodes[Node];
        if (Entry.Kind == HcNodeIf)
        {
            HcWalkBlock(Ir, Entry.Then, Visit);
            HcWalkBlock(Ir, Entry.Else, Visit);
        }
        else if (Entry.Kind == HcNodeLoop)
        {
            HcWalkBlock(Ir, Entry.Body, Visit);
        }
    }
}

/* Both program bodies: the entry point and a hull shader's patch function */
static VOID
HcWalkAll(
    _In_ HcIr& Ir,
    _In_ const std::function<VOID(UINT Node)>& Visit)
{
    HcWalkBlock(Ir, Ir.Entry, Visit);
    HcWalkBlock(Ir, Ir.PatchEntry, Visit);
}

/* Phis whose inputs are all the same value or the phi itself disappear */
static BOOL
HcSimplifyPhis(
    _Inout_ HcIr& Ir)
{
    BOOL Changed = FALSE;

    HcWalkAll(Ir, [&](UINT Node) {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        auto Simplify = [&](std::vector<HC_IR_PHI>& Phis) {
            for (HC_IR_PHI& Phi : Phis)
            {
                UINT Unique = HC_NONE;
                BOOL Trivial = TRUE;

                if (Ir.Replaced[Phi.Result] != HC_NONE)
                    continue;

                for (UINT Input : Phi.Inputs)
                {
                    UINT Value = Ir.Resolve(Input);

                    if (Value == Phi.Result)
                        continue;
                    if (Unique == HC_NONE)
                        Unique = Value;
                    else if (Unique != Value)
                        Trivial = FALSE;
                }

                if (Trivial && Unique != HC_NONE)
                {
                    Ir.Replaced[Phi.Result] = Unique;
                    Changed = TRUE;
                }
            }
        };

        Simplify(Entry.Phis);
        Simplify(Entry.ExitPhis);
    });

    return Changed;
}

static VOID
HcResolveAll(
    _Inout_ HcIr& Ir)
{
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
}

/* Liveness per value with lane precision for lane ops */
static VOID
HcRemoveDeadCode(
    _Inout_ HcIr& Ir)
{
    std::vector<BOOL> LiveValue(Ir.Values.size(), FALSE);
    std::vector<BOOL> LiveNode(Ir.Nodes.size(), FALSE);
    std::vector<UINT> Parent(Ir.Nodes.size(), HC_NONE);
    std::vector<UINT> InstNode(Ir.Insts.size(), HC_NONE);
    std::vector<UINT> PhiOwner(Ir.Values.size(), HC_NONE);
    std::vector<UINT> Work;

    std::function<VOID(UINT, UINT)> Link = [&](UINT Block, UINT Owner) {
        if (Block == HC_NONE)
            return;
        for (UINT Node : Ir.Blocks[Block].Nodes)
        {
            HC_IR_NODE& Entry = Ir.Nodes[Node];

            Parent[Node] = Owner;
            if (Entry.Kind == HcNodeInst)
                InstNode[Entry.Inst] = Node;
            for (HC_IR_PHI& Phi : Entry.Phis)
                PhiOwner[Phi.Result] = Node;
            for (HC_IR_PHI& Phi : Entry.ExitPhis)
                PhiOwner[Phi.Result] = Node;
            if (Entry.Kind == HcNodeIf)
            {
                Link(Entry.Then, Node);
                Link(Entry.Else, Node);
            }
            else if (Entry.Kind == HcNodeLoop)
            {
                Link(Entry.Body, Node);
            }
        }
    };

    Link(Ir.Entry, HC_NONE);
    Link(Ir.PatchEntry, HC_NONE);

    auto MarkValue = [&](UINT Value) {
        Value = Ir.Resolve(Value);
        if (Value == HC_NONE || LiveValue[Value])
            return;
        LiveValue[Value] = TRUE;
        Work.push_back(Value);
    };

    std::function<VOID(UINT)> MarkNode = [&](UINT Node) {
        while (Node != HC_NONE && !LiveNode[Node])
        {
            HC_IR_NODE& Entry = Ir.Nodes[Node];

            LiveNode[Node] = TRUE;
            if (Entry.Condition != HC_NONE && Entry.Kind != HcNodeInst)
                MarkValue(Entry.Condition);

            /* A live loop keeps its exits */
            if (Entry.Kind == HcNodeLoop)
            {
                HcWalkBlock(Ir, Entry.Body, [&](UINT Inner) {
                    HC_IR_NODE& Child = Ir.Nodes[Inner];

                    if ((Child.Kind == HcNodeBreakIf || Child.Kind == HcNodeContinueIf || Child.Kind == HcNodeBreak ||
                         Child.Kind == HcNodeContinue) &&
                        Child.Loop == Node)
                    {
                        if (!LiveNode[Inner])
                        {
                            LiveNode[Inner] = TRUE;
                            if (Child.Condition != HC_NONE)
                                MarkValue(Child.Condition);
                            MarkNode(Parent[Inner]);
                        }
                    }
                });
            }

            Node = Parent[Node];
        }
    };

    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        MarkValue(Write.Value);
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        MarkValue(Write.Value);

    for (UINT Index = 0; Index < Ir.Insts.size(); Index++)
    {
        HC_IR_INST& Inst = Ir.Insts[Index];

        if (Inst.Dead || InstNode[Index] == HC_NONE)
            continue;
        if (Inst.Flags & HC_INST_SIDE_EFFECT)
        {
            for (UINT Arg : Inst.Args)
                MarkValue(Arg);
            MarkNode(InstNode[Index]);
        }
    }

    std::vector<std::vector<BOOL>> LiveLane(Ir.Insts.size());

    while (!Work.empty())
    {
        UINT Value = Work.back();
        HC_IR_VALUE& Info = Ir.Values[Value];

        Work.pop_back();
        if (Info.Kind == HcValueInst)
        {
            HC_IR_INST& Inst = Ir.Insts[Info.Inst];
            std::vector<BOOL>& Lanes = LiveLane[Info.Inst];

            if (Lanes.empty())
                Lanes.assign(Inst.Width, FALSE);
            if (InstNode[Info.Inst] != HC_NONE)
                MarkNode(InstNode[Info.Inst]);

            if (HcIsLaneOp(Inst.Op))
            {
                if (!Lanes[Info.Lane])
                {
                    Lanes[Info.Lane] = TRUE;
                    for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
                        MarkValue(Inst.Args[Operand * Inst.Width + Info.Lane]);
                }
            }
            else
            {
                BOOL First = TRUE;

                for (BOOL Lane : Lanes)
                {
                    if (Lane)
                        First = FALSE;
                }
                Lanes[Info.Lane] = TRUE;
                if (First)
                {
                    for (UINT Arg : Inst.Args)
                        MarkValue(Arg);
                }
            }
        }
        else if (Info.Kind == HcValuePhi)
        {
            UINT Owner = PhiOwner[Value];

            if (Owner == HC_NONE)
                continue;
            MarkNode(Owner);
            for (HC_IR_PHI& Phi : Ir.Nodes[Owner].Phis)
            {
                if (Phi.Result == Value)
                {
                    for (UINT Input : Phi.Inputs)
                        MarkValue(Input);
                }
            }
            for (HC_IR_PHI& Phi : Ir.Nodes[Owner].ExitPhis)
            {
                if (Phi.Result == Value)
                {
                    for (UINT Input : Phi.Inputs)
                        MarkValue(Input);
                }
            }
        }
    }

    /* Drop dead lanes, instructions, phis and nodes */
    for (UINT Index = 0; Index < Ir.Insts.size(); Index++)
    {
        HC_IR_INST& Inst = Ir.Insts[Index];
        std::vector<BOOL>& Lanes = LiveLane[Index];

        if (Inst.Dead)
            continue;
        if (Inst.Flags & HC_INST_SIDE_EFFECT)
            continue;
        if (Lanes.empty())
        {
            Inst.Dead = TRUE;
            continue;
        }

        if (HcIsLaneOp(Inst.Op))
        {
            std::vector<UINT> Args;
            UINT Width = 0;
            UINT Results[4];

            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                if (Lanes[Lane])
                    Results[Width++] = Inst.Result[Lane];
            }

            if (Width == Inst.Width)
                continue;

            for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
            {
                for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                {
                    if (Lanes[Lane])
                        Args.push_back(Inst.Args[Operand * Inst.Width + Lane]);
                }
                Inst.ArgWidth[Operand] = (UCHAR)Width;
            }

            Inst.Args = Args;
            for (UINT Lane = 0; Lane < 4; Lane++)
                Inst.Result[Lane] = Lane < Width ? Results[Lane] : HC_NONE;
            Inst.Width = Width;
            for (UINT Lane = 0; Lane < Width; Lane++)
                Ir.Values[Inst.Result[Lane]].Lane = Lane;
        }
    }

    for (UINT Index = 0; Index < Ir.Nodes.size(); Index++)
    {
        HC_IR_NODE& Node = Ir.Nodes[Index];

        auto Prune = [&](std::vector<HC_IR_PHI>& Phis) {
            std::vector<HC_IR_PHI> Kept;

            for (HC_IR_PHI& Phi : Phis)
            {
                if (LiveValue[Phi.Result])
                    Kept.push_back(Phi);
            }
            Phis = Kept;
        };

        Prune(Node.Phis);
        Prune(Node.ExitPhis);
    }

    for (HC_IR_BLOCK& Block : Ir.Blocks)
    {
        std::vector<UINT> Kept;

        for (UINT Node : Block.Nodes)
        {
            HC_IR_NODE& Entry = Ir.Nodes[Node];

            if (Entry.Kind == HcNodeInst)
            {
                if (!Ir.Insts[Entry.Inst].Dead)
                    Kept.push_back(Node);
                continue;
            }

            if (LiveNode[Node])
                Kept.push_back(Node);
        }

        Block.Nodes = Kept;
    }
}

/* Counts uses of every value by instructions, conditions, phis and outputs */
static std::vector<UINT>
HcCountUses(
    _In_ HcIr& Ir)
{
    std::vector<UINT> Uses(Ir.Values.size(), 0);

    HcWalkAll(Ir, [&](UINT Node) {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind == HcNodeInst)
        {
            for (UINT Arg : Ir.Insts[Entry.Inst].Args)
                Uses[Ir.Resolve(Arg)]++;
        }
        if (Entry.Condition != HC_NONE)
            Uses[Ir.Resolve(Entry.Condition)]++;
        for (HC_IR_PHI& Phi : Entry.Phis)
        {
            for (UINT Input : Phi.Inputs)
                Uses[Ir.Resolve(Input)]++;
        }
        for (HC_IR_PHI& Phi : Entry.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                Uses[Ir.Resolve(Input)]++;
        }
    });

    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        Uses[Ir.Resolve(Write.Value)]++;
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        Uses[Ir.Resolve(Write.Value)]++;

    return Uses;
}

/* a * b + c becomes mad when the product feeds nothing else */
static BOOL
HcFormMad(
    _Inout_ HcIr& Ir,
    _In_ BOOL Integer)
{
    std::vector<UINT> Uses = HcCountUses(Ir);
    BOOL Changed = FALSE;
    HC_IR_OP AddOp = Integer ? HcIrIAdd : HcIrAdd;
    HC_IR_OP MulOp = Integer ? HcIrIMul : HcIrMul;
    HC_IR_OP MadOp = Integer ? HcIrIMad : HcIrMad;

    HcWalkAll(Ir, [&](UINT Node) {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind != HcNodeInst)
            return;

        HC_IR_INST& Add = Ir.Insts[Entry.Inst];
        if (Add.Op != AddOp || Add.Dead || (Add.Flags & HC_INST_PRECISE))
            return;

        UINT Width = Add.Width;
        INT Side = -1;

        /* Pick one operand position where every lane is a single use product */
        for (INT Try = 0; Try < 2 && Side < 0; Try++)
        {
            BOOL Fits = TRUE;

            for (UINT Lane = 0; Lane < Width && Fits; Lane++)
            {
                UINT Value = Ir.Resolve(Add.Args[Try * Width + Lane]);
                const HC_IR_VALUE& Info = Ir.Values[Value];

                if (Info.Kind != HcValueInst || Ir.Insts[Info.Inst].Op != MulOp || Ir.Insts[Info.Inst].Dead ||
                    Uses[Value] != 1)
                {
                    Fits = FALSE;
                }
            }

            if (Fits)
                Side = Try;
        }

        if (Side < 0)
            return;

        std::vector<UINT> Args(Width * 3);
        for (UINT Lane = 0; Lane < Width; Lane++)
        {
            UINT Value = Ir.Resolve(Add.Args[Side * Width + Lane]);
            const HC_IR_VALUE& Info = Ir.Values[Value];
            HC_IR_INST& Mul = Ir.Insts[Info.Inst];

            Args[Lane] = Mul.Args[Info.Lane];
            Args[Width + Lane] = Mul.Args[Mul.Width + Info.Lane];
            Args[2 * Width + Lane] = Add.Args[(1 - Side) * Width + Lane];
        }

        Add.Op = MadOp;
        Add.Args = Args;
        Add.ArgCount = 3;
        Add.ArgWidth[0] = Add.ArgWidth[1] = Add.ArgWidth[2] = (UCHAR)Width;
        Changed = TRUE;
    });

    return Changed;
}

VOID
HcOptimize(
    _Inout_ HcIr& Ir,
    _In_ const HC_TARGET& Target)
{
    UINT Rounds = 0;

    while (HcSimplifyPhis(Ir) && Rounds++ < 64)
        ;

    HcResolveAll(Ir);
    HcRemoveDeadCode(Ir);

    if (!(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION))
    {
        if (HcFormMad(Ir, FALSE))
            HcRemoveDeadCode(Ir);
        if (HcFormMad(Ir, TRUE))
            HcRemoveDeadCode(Ir);
    }
}
