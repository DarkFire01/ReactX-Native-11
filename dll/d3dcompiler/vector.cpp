/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packs independent scalar work into vector instructions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

#include <map>

/* Ops that are safe to widen: pure lane ops without results that depend on the lane count */
static BOOL
HcCanWiden(
    _In_ const HC_IR_INST& Inst)
{
    if (Inst.Dead || !HcIsLaneOp(Inst.Op) || (Inst.Flags & (HC_INST_SIDE_EFFECT | HC_INST_VOLATILE | HC_INST_PRECISE)))
        return FALSE;

    /* Two result ops write a second register the merged lanes would have to share */
    switch (Inst.Op)
    {
        case HcIrUDiv:
        case HcIrURem:
        case HcIrIMul:
            return FALSE;
        default:
            return TRUE;
    }
}

class HcVectorizer
{
public:
    explicit HcVectorizer(_Inout_ HcIr& Code) : Ir(Code) {}

    VOID Run(VOID);

private:
    VOID Block(_In_ UINT Id);
    BOOL TryBlock(_In_ UINT Id);
    UINT64 SourceKey(_In_ UINT Value, _In_ UCHAR Modifier);
    BOOL Compatible(_In_ const HC_IR_INST& Left, _In_ const HC_IR_INST& Right);
    BOOL Available(_In_ const HC_IR_INST& Inst, _In_ UINT Position, _In_ const std::map<UINT, UINT>& Positions);

    HcIr& Ir;
    std::vector<UINT64> PhiKey;
    /* The output element a value is written to when that is its only reader, plus one; zero for temps */
    std::vector<UINT> Destination;
    /* Hull shader phases write each patch constant register on its own, so their writers stay apart */
    std::set<UINT> PatchResults;
};

/* Where the value will sit before registers exist: its producer, input element, buffer register or an immediate */
UINT64
HcVectorizer::SourceKey(
    _In_ UINT Value,
    _In_ UCHAR Modifier)
{
    const HC_IR_VALUE& Info = Ir.Values[Value];
    UINT64 Mod = (UINT64)Modifier << 56;

    switch (Info.Kind)
    {
        case HcValueConst:
            return 1ull << 60;
        case HcValueInst:
            return (2ull << 60) | Mod | Info.Inst;
        case HcValueInput:
            if (Info.Index != HC_NONE)
                return (7ull << 60) | Mod | ((UINT64)(Info.Index & 0xFFFFFF) << 28) | ((UINT64)Info.Space << 24) | Info.Element;
            return (3ull << 60) | Mod | ((UINT64)Info.Space << 40) | ((UINT64)(Info.Vertex + 1) << 20) | Info.Element;
        case HcValueBuffer:
            if (Info.Index != HC_NONE)
                return (7ull << 60) | Mod | ((UINT64)(Info.Index & 0xFFFFFF) << 28) | (1ull << 27) | Info.Offset;
            return (4ull << 60) | Mod | ((UINT64)(Info.ArrayIndex != HC_NONE ? Info.ArrayIndex : 0) << 40) | ((UINT64)Info.Element << 20) |
                   (Info.Offset / 16);
        case HcValuePhi:
            return (5ull << 60) | Mod | (Value < PhiKey.size() ? PhiKey[Value] : Value);
        default:
            return (6ull << 60) | Value;
    }
}

BOOL
HcVectorizer::Compatible(
    _In_ const HC_IR_INST& Left,
    _In_ const HC_IR_INST& Right)
{
    if (Left.Op != Right.Op || Left.Saturate != Right.Saturate || Left.ArgCount != Right.ArgCount ||
        Left.Width + Right.Width > 4 || Left.Flags != Right.Flags)
    {
        return FALSE;
    }

    /* The reference keeps reciprocals apart from other divisions */
    if (Left.Op == HcIrDiv && HcIsReciprocal(Ir, Left) != HcIsReciprocal(Ir, Right))
        return FALSE;

    /* Results going straight to an output already name it as their register, which merged lanes must share */
    auto Output = [&](UINT Value) -> UINT { return Value < Destination.size() ? Destination[Value] : 0; };

    for (UINT Lane = 0; Lane < Right.Width; Lane++)
    {
        if (Output(Left.Result[0]) != Output(Right.Result[Lane]))
            return FALSE;
    }
    for (UINT Lane = 1; Lane < Left.Width; Lane++)
    {
        if (Output(Left.Result[0]) != Output(Left.Result[Lane]))
            return FALSE;
    }

    for (UINT Operand = 0; Operand < Left.ArgCount; Operand++)
    {
        UINT LeftArg = Left.Args[Operand * Left.Width];
        UINT RightArg = Right.Args[Operand * Right.Width];
        UCHAR LeftMod = Left.Mods.size() > Operand * Left.Width ? Left.Mods[Operand * Left.Width] : 0;
        UCHAR RightMod = Right.Mods.size() > Operand * Right.Width ? Right.Mods[Operand * Right.Width] : 0;

        if (SourceKey(LeftArg, LeftMod) != SourceKey(RightArg, RightMod))
            return FALSE;
    }

    return TRUE;
}

/* Every operand of Inst is defined before the given position of the block */
BOOL
HcVectorizer::Available(
    _In_ const HC_IR_INST& Inst,
    _In_ UINT Position,
    _In_ const std::map<UINT, UINT>& Positions)
{
    for (UINT Arg : Inst.Args)
    {
        const HC_IR_VALUE* Info = &Ir.Values[Arg];

        /* A value read through a relative index needs its index first */
        if (Info->Index != HC_NONE)
            Info = &Ir.Values[Info->Index];
        if (Info->Kind != HcValueInst)
            continue;

        auto Found = Positions.find(Info->Inst);

        if (Found != Positions.end() && Found->second >= Position)
            return FALSE;
    }

    return TRUE;
}

BOOL
HcVectorizer::TryBlock(
    _In_ UINT Id)
{
    std::vector<UINT>& Nodes = Ir.Blocks[Id].Nodes;
    std::map<UINT, UINT> Positions;

    for (UINT Position = 0; Position < Nodes.size(); Position++)
    {
        const HC_IR_NODE& Node = Ir.Nodes[Nodes[Position]];

        if (Node.Kind == HcNodeInst)
            Positions[Node.Inst] = Position;
    }

    for (UINT First = 0; First < Nodes.size(); First++)
    {
        HC_IR_NODE& Left = Ir.Nodes[Nodes[First]];

        if (Left.Kind != HcNodeInst || !HcCanWiden(Ir.Insts[Left.Inst]))
            continue;

        for (UINT Second = First + 1; Second < Nodes.size(); Second++)
        {
            HC_IR_NODE& Right = Ir.Nodes[Nodes[Second]];

            if (Right.Kind != HcNodeInst || !HcCanWiden(Ir.Insts[Right.Inst]))
                continue;

            HC_IR_INST& A = Ir.Insts[Left.Inst];
            HC_IR_INST& B = Ir.Insts[Right.Inst];
            BOOL Patch = FALSE;

            for (UINT Lane = 0; Lane < A.Width; Lane++)
                Patch = Patch || PatchResults.count(A.Result[Lane]) != 0;
            for (UINT Lane = 0; Lane < B.Width; Lane++)
                Patch = Patch || PatchResults.count(B.Result[Lane]) != 0;
            if (Patch || !Compatible(A, B) || !Available(B, First, Positions))
                continue;

            /* B moves up next to A and both become one instruction */
            HC_IR_INST Merged = A;
            UINT Width = A.Width + B.Width;

            Merged.Width = Width;
            /* The reference reports a merged instruction at the later statement */
            if (B.Site != HC_NONE)
                Merged.Site = B.Site;
            Merged.Args.clear();
            Merged.Mods.clear();
            for (UINT Operand = 0; Operand < A.ArgCount; Operand++)
            {
                for (UINT Lane = 0; Lane < A.Width; Lane++)
                {
                    Merged.Args.push_back(A.Args[Operand * A.Width + Lane]);
                    Merged.Mods.push_back(A.Mods.size() > Operand * A.Width + Lane ? A.Mods[Operand * A.Width + Lane] : 0);
                }
                for (UINT Lane = 0; Lane < B.Width; Lane++)
                {
                    Merged.Args.push_back(B.Args[Operand * B.Width + Lane]);
                    Merged.Mods.push_back(B.Mods.size() > Operand * B.Width + Lane ? B.Mods[Operand * B.Width + Lane] : 0);
                }
                Merged.ArgWidth[Operand] = (UCHAR)Width;
            }
            for (UINT Lane = 0; Lane < B.Width; Lane++)
                Merged.Result[A.Width + Lane] = B.Result[Lane];

            Ir.Insts[Left.Inst] = Merged;
            for (UINT Lane = 0; Lane < Width; Lane++)
            {
                Ir.Values[Merged.Result[Lane]].Inst = Left.Inst;
                Ir.Values[Merged.Result[Lane]].Lane = Lane;
            }

            Ir.Insts[Right.Inst].Dead = TRUE;
            Nodes.erase(Nodes.begin() + Second);
            return TRUE;
        }
    }

    return FALSE;
}

VOID
HcVectorizer::Block(
    _In_ UINT Id)
{
    UINT Rounds = 0;

    if (Id == HC_NONE)
        return;

    while (TryBlock(Id) && Rounds++ < 4096)
        ;

    for (UINT Node : Ir.Blocks[Id].Nodes)
    {
        const HC_IR_NODE& Entry = Ir.Nodes[Node];

        if (Entry.Kind == HcNodeIf)
        {
            Block(Entry.Then);
            Block(Entry.Else);
        }
        else if (Entry.Kind == HcNodeLoop)
        {
            Block(Entry.Body);
        }
        else if (Entry.Kind == HcNodeCall)
        {
            for (UINT Body : std::vector<UINT>(Entry.Bodies))
                Block(Body);
        }
    }
}

VOID
HcVectorizer::Run(VOID)
{
    /* Phis are allocated four at a time in node order, so that is their register */
    PhiKey.assign(Ir.Values.size(), 0);
    for (UINT Node = 0; Node < Ir.Nodes.size(); Node++)
    {
        UINT Index = 0;

        for (const HC_IR_PHI& Phi : Ir.Nodes[Node].Phis)
            PhiKey[Phi.Result] = ((UINT64)Node << 8) | (Index++ / 4);
        Index = 0;
        for (const HC_IR_PHI& Phi : Ir.Nodes[Node].ExitPhis)
            PhiKey[Phi.Result] = ((UINT64)Node << 8) | 0x80 | (Index++ / 4);
    }

    if (!Ir.Phases.empty())
    {
        for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
            PatchResults.insert(Ir.Resolve(Write.Value));
    }

    {
        std::vector<UINT> Readers(Ir.Values.size(), 0);

        Destination.assign(Ir.Values.size(), 0);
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
            Readers[Ir.Resolve(Write.Value)] += Write.Index != HC_NONE ? 2 : 1;
        for (const HC_IR_OUTPUT& Write : Ir.Writes)
        {
            UINT Value = Ir.Resolve(Write.Value);

            if (Readers[Value] == 1 && Ir.Values[Value].Kind == HcValueInst)
                Destination[Value] = Write.Element + 1;
        }
    }

    Block(Ir.Entry);
    Block(Ir.PatchEntry);
    for (const HC_IR_PHASE& Phase : Ir.Phases)
        Block(Phase.Block);
}

VOID
HcVectorize(
    _Inout_ HcIr& Ir)
{
    HcVectorizer Vectorizer(Ir);

    Vectorizer.Run();
}
