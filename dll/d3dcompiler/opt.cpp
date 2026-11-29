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
        else if (Entry.Kind == HcNodeCall)
        {
            for (UINT Body : std::vector<UINT>(Entry.Bodies))
                HcWalkBlock(Ir, Body, Visit);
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
    for (const HC_IR_PHASE& Phase : std::vector<HC_IR_PHASE>(Ir.Phases))
        HcWalkBlock(Ir, Phase.Block, Visit);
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
    for (HC_IR_VALUE& Value : Ir.Values)
    {
        if (Value.Index != HC_NONE)
            Value.Index = Ir.Resolve(Value.Index);
    }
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
            else if (Entry.Kind == HcNodeCall)
            {
                for (UINT Body : std::vector<UINT>(Entry.Bodies))
                    Link(Body, Node);
            }
        }
    };

    Link(Ir.Entry, HC_NONE);
    Link(Ir.PatchEntry, HC_NONE);
    for (const HC_IR_PHASE& Phase : Ir.Phases)
        Link(Phase.Block, HC_NONE);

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
                         Child.Kind == HcNodeContinue || Child.Kind == HcNodeCase) &&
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
        else if (Info.Index != HC_NONE)
        {
            MarkValue(Info.Index);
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

    /* Control points picked at run time read their index wherever they are read */
    for (UINT Value = 0; Value < Ir.Values.size(); Value++)
    {
        if (Uses[Value] != 0 && Ir.Values[Value].Index != HC_NONE)
            Uses[Ir.Resolve(Ir.Values[Value].Index)] += Uses[Value];
    }

    return Uses;
}

/* Program order positions of instructions and of the values they and phis define */
static VOID
HcNumberBlock(
    _In_ HcIr& Ir,
    _In_ UINT Block,
    _Inout_ std::vector<UINT>& InstPos,
    _Inout_ std::vector<UINT>& ValuePos,
    _Inout_ UINT& Next)
{
    if (Block == HC_NONE)
        return;

    for (UINT Node : Ir.Blocks[Block].Nodes)
    {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind == HcNodeInst)
        {
            const HC_IR_INST& Inst = Ir.Insts[Entry.Inst];

            InstPos[Entry.Inst] = Next;
            for (UINT Lane = 0; Lane < Inst.Width && Lane < 4; Lane++)
            {
                if (Inst.Result[Lane] != HC_NONE)
                    ValuePos[Inst.Result[Lane]] = Next;
            }
            Next++;
        }
        else if (Entry.Kind == HcNodeIf)
        {
            HcNumberBlock(Ir, Entry.Then, InstPos, ValuePos, Next);
            HcNumberBlock(Ir, Entry.Else, InstPos, ValuePos, Next);
            for (HC_IR_PHI& Phi : Entry.Phis)
                ValuePos[Phi.Result] = Next;
            Next++;
        }
        else if (Entry.Kind == HcNodeCall)
        {
            for (UINT Body : std::vector<UINT>(Entry.Bodies))
                HcNumberBlock(Ir, Body, InstPos, ValuePos, Next);
            for (HC_IR_PHI& Phi : Entry.Phis)
                ValuePos[Phi.Result] = Next;
            Next++;
        }
        else if (Entry.Kind == HcNodeLoop)
        {
            for (HC_IR_PHI& Phi : Entry.Phis)
                ValuePos[Phi.Result] = Next;
            Next++;
            HcNumberBlock(Ir, Entry.Body, InstPos, ValuePos, Next);
            for (HC_IR_PHI& Phi : Entry.ExitPhis)
                ValuePos[Phi.Result] = Next;
            Next++;
        }
    }
}

/*
 * Regroups chains of float adds or multiplies the way the reference does: literals are combined
 * or moved to the outer operation, and a repeated operand is paired with itself.
 */
static BOOL
HcReassociate(
    _Inout_ HcIr& Ir)
{
    std::vector<UINT> Uses = HcCountUses(Ir);
    std::vector<UINT> InstPos(Ir.Insts.size(), 0);
    std::vector<UINT> ValuePos(Ir.Values.size(), 0);
    std::vector<BOOL> Touched(Ir.Insts.size(), FALSE);
    BOOL Changed = FALSE;
    UINT Next = 1;

    HcNumberBlock(Ir, Ir.Entry, InstPos, ValuePos, Next);
    HcNumberBlock(Ir, Ir.PatchEntry, InstPos, ValuePos, Next);
    for (const HC_IR_PHASE& Phase : Ir.Phases)
        HcNumberBlock(Ir, Phase.Block, InstPos, ValuePos, Next);

    HcWalkAll(Ir, [&](UINT Node) {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind != HcNodeInst)
            return;

        UINT OuterId = Entry.Inst;
        HC_IR_INST& Outer = Ir.Insts[OuterId];
        UINT Width = Outer.Width;

        if ((Outer.Op != HcIrAdd && Outer.Op != HcIrMul) || Outer.Dead || (Outer.Flags & HC_INST_PRECISE))
            return;

        for (UINT Lane = 0; Lane < Width; Lane++)
        {
            for (UINT Side = 0; Side < 2; Side++)
            {
                UINT Value = Ir.Resolve(Outer.Args[Side * Width + Lane]);
                const HC_IR_VALUE& Info = Ir.Values[Value];

                if (Touched[OuterId] || Info.Kind != HcValueInst || Info.Inst == OuterId)
                    continue;

                HC_IR_INST& Inner = Ir.Insts[Info.Inst];
                if (Inner.Op != Outer.Op || Inner.Dead || Touched[Info.Inst] || (Inner.Flags & HC_INST_PRECISE))
                    continue;

                UINT& First = Inner.Args[Info.Lane];
                UINT& Second = Inner.Args[Inner.Width + Info.Lane];
                UINT& Other = Outer.Args[(1 - Side) * Width + Lane];
                BOOL FirstConst = Ir.IsConst(First);
                BOOL SecondConst = Ir.IsConst(Second);
                BOOL OtherConst = Ir.IsConst(Other);
                BOOL Done = FALSE;

                /* Combining literals leaves the inner operation alone; the other forms rewrite it */
                if ((FirstConst && SecondConst) || (Uses[Value] != 1 && !((FirstConst || SecondConst) && OtherConst)))
                    continue;

                if (FirstConst || SecondConst)
                {
                    UINT& Literal = FirstConst ? First : Second;
                    UINT Variable = FirstConst ? Second : First;

                    if (OtherConst)
                    {
                        UINT Bits[2] = { Ir.ConstBits(Literal), Ir.ConstBits(Other) };
                        UINT Folded;

                        if (!HcFoldLane(Outer.Op, Bits, 2, &Folded))
                            continue;
                        Outer.Args[Side * Width + Lane] = Variable;
                        Other = Ir.Constant(Folded);
                        Uses[Ir.Resolve(Variable)]++;
                        Uses[Value]--;
                        Done = TRUE;
                    }
                    else if (ValuePos[Ir.Resolve(Other)] < InstPos[Info.Inst])
                    {
                        std::swap(Literal, Other);
                        Done = TRUE;
                    }
                }
                else if (!OtherConst)
                {
                    UINT Match = Ir.Resolve(Other);

                    if (Ir.Resolve(First) == Match && Ir.Resolve(Second) != Match)
                    {
                        std::swap(Second, Other);
                        Done = TRUE;
                    }
                    else if (Ir.Resolve(Second) == Match && Ir.Resolve(First) != Match)
                    {
                        std::swap(First, Other);
                        Done = TRUE;
                    }
                }

                if (!Done)
                    continue;

                /* Keep a literal operand last like the lowering does */
                if (Ir.IsConst(Outer.Args[Lane]) && !Ir.IsConst(Outer.Args[Width + Lane]))
                    std::swap(Outer.Args[Lane], Outer.Args[Width + Lane]);
                Touched[OuterId] = TRUE;
                Touched[Info.Inst] = TRUE;
                Changed = TRUE;
            }
        }
    });

    return Changed;
}

/* The two factors a mad takes from an add operand, when it has a form that folds */
static BOOL
HcMadFactors(
    _In_ HcIr& Ir,
    _In_ UINT Value,
    _In_ BOOL Integer,
    _Out_ UINT* Left,
    _Out_ UINT* Right)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];
    BOOL Negate = FALSE;

    *Left = HC_NONE;
    *Right = HC_NONE;
    if (Info.Kind != HcValueInst)
        return FALSE;

    const HC_IR_INST* Source = &Ir.Insts[Info.Inst];
    UINT Lane = Info.Lane;

    /* a - (b + b) takes a doubled factor of -2 */
    if (!Integer && Source->Op == HcIrNeg && !Source->Dead)
    {
        const HC_IR_VALUE& Inner = Ir.Values[Ir.Resolve(Source->Args[Lane])];

        if (Inner.Kind != HcValueInst || Ir.Insts[Inner.Inst].Op != HcIrAdd)
            return FALSE;
        Source = &Ir.Insts[Inner.Inst];
        Lane = Inner.Lane;
        Negate = TRUE;
    }

    if (Source->Dead || (Source->Flags & HC_INST_PRECISE))
        return FALSE;
    if (Source->Op != (Integer ? HcIrIMul : HcIrMul) && Source->Op != (Integer ? HcIrIAdd : HcIrAdd))
        return FALSE;

    UINT First = Ir.Resolve(Source->Args[Lane]);
    UINT Second = Ir.Resolve(Source->Args[Source->Width + Lane]);

    if (!Negate && Source->Op == (Integer ? HcIrIMul : HcIrMul))
    {
        *Left = First;
        *Right = Second;
        return TRUE;
    }

    if (Source->Op == (Integer ? HcIrIAdd : HcIrAdd) && First == Second)
    {
        const HC_IR_VALUE& Doubled = Ir.Values[First];

        /* -b + -b folds the negation into the literal */
        if (!Integer && Doubled.Kind == HcValueInst && Ir.Insts[Doubled.Inst].Op == HcIrNeg &&
            !Ir.Insts[Doubled.Inst].Dead)
        {
            First = Ir.Resolve(Ir.Insts[Doubled.Inst].Args[Doubled.Lane]);
            Negate = !Negate;
        }
        *Left = First;
        *Right = Integer ? Ir.Constant(2) : Ir.Float(Negate ? -2.0f : 2.0f);
        return TRUE;
    }

    return FALSE;
}

/*
 * a + b * c and a + (b + b) become mad even when the product has other readers, the way the
 * reference does. Every lane has to take its product from the same operand.
 */
static BOOL
HcFormMad(
    _Inout_ HcIr& Ir,
    _In_ BOOL Integer)
{
    BOOL Changed = FALSE;
    HC_IR_OP AddOp = Integer ? HcIrIAdd : HcIrAdd;
    HC_IR_OP MadOp = Integer ? HcIrIMad : HcIrMad;

    HcWalkAll(Ir, [&](UINT Node) {
        HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind != HcNodeInst)
            return;

        HC_IR_INST& Add = Ir.Insts[Entry.Inst];
        if (Add.Op != AddOp || Add.Dead || (Add.Flags & HC_INST_PRECISE))
            return;

        UINT Width = Add.Width;
        std::vector<UINT> Args(Width * 3);

        for (UINT Side = 0; Side < 2; Side++)
        {
            BOOL Fits = TRUE;

            for (UINT Lane = 0; Lane < Width && Fits; Lane++)
            {
                Fits = HcMadFactors(Ir, Ir.Resolve(Add.Args[Side * Width + Lane]), Integer, &Args[Lane],
                                    &Args[Width + Lane]);
                Args[2 * Width + Lane] = Add.Args[(1 - Side) * Width + Lane];
            }

            if (!Fits)
                continue;

            Add.Op = MadOp;
            Add.Args = Args;
            Add.ArgCount = 3;
            Add.ArgWidth[0] = Add.ArgWidth[1] = Add.ArgWidth[2] = (UCHAR)Width;
            Changed = TRUE;
            break;
        }
    });

    return Changed;
}

/* x * 2 is computed as x + x, which mad forming may still pick up as a doubled factor */
static VOID
HcDoublesToAdds(
    _Inout_ HcIr& Ir)
{
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        UINT Width = Inst.Width;
        std::vector<UINT> Args(Width * 2);
        BOOL Fits = Inst.Op == HcIrMul && !Inst.Dead && !(Inst.Flags & HC_INST_PRECISE);

        for (UINT Lane = 0; Lane < Width && Fits; Lane++)
        {
            UINT Left = Ir.Resolve(Inst.Args[Lane]);
            UINT Right = Ir.Resolve(Inst.Args[Width + Lane]);

            if (Ir.IsConst(Right) && Ir.ConstBits(Right) == 0x40000000u && !Ir.IsConst(Left))
                Args[Lane] = Args[Width + Lane] = Left;
            else if (Ir.IsConst(Left) && Ir.ConstBits(Left) == 0x40000000u && !Ir.IsConst(Right))
                Args[Lane] = Args[Width + Lane] = Right;
            else
                Fits = FALSE;
        }

        if (!Fits)
            continue;
        Inst.Op = HcIrAdd;
        Inst.Args = Args;
    }
}

BOOL
HcIsReciprocal(
    _In_ const HcIr& Ir,
    _In_ const HC_IR_INST& Inst)
{
    if (Inst.Op != HcIrDiv || Inst.Args.size() < Inst.Width)
        return FALSE;
    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
    {
        if (!Ir.IsConst(Inst.Args[Lane]) || Ir.ConstBits(Inst.Args[Lane]) != 0x3F800000u)
            return FALSE;
    }
    return TRUE;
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

    /* Hull shaders: the patch function becomes fork and join phases before the arithmetic is reshaped */
    if (Target.Stage == 'h' && !(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION))
    {
        HcSplitPatchPhases(Ir);
        HcResolveAll(Ir);
        HcRemoveDeadCode(Ir);
    }

    if (!(Target.Flags1 & D3DCOMPILE_SKIP_OPTIMIZATION))
    {
        Rounds = 0;
        while (HcReassociate(Ir) && Rounds++ < 64)
            HcRemoveDeadCode(Ir);
        HcDoublesToAdds(Ir);
        if (HcFormMad(Ir, FALSE))
            HcRemoveDeadCode(Ir);
        if (HcFormMad(Ir, TRUE))
            HcRemoveDeadCode(Ir);
        HcSchedulePatchPhases(Ir);
    }
}
