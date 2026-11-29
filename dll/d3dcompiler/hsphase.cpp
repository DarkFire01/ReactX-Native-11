/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hull shader patch functions split into fork and join phases
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>

/* One patch constant component the patch function writes */
struct HC_PHASE_OUTPUT
{
    UINT Write = 0;
    UINT Value = HC_NONE;
    BOOL Join = FALSE;
    UINT Group = 0;
    BOOL Taken = FALSE;
};

/* A leaf that differs between instances, by where the group's computation reads it */
struct HC_INSTANCE_SITE
{
    UINT Inst = HC_NONE;
    UINT Arg = 0;
    std::vector<UINT> Leaves;
};

/* An immediate constant buffer column an instanced phase reads */
struct HC_INSTANCE_COLUMN
{
    std::vector<UINT> Rows;
    UINT Value = HC_NONE;
    BOOL Stray = FALSE;
};

class HcPhaseSplitter
{
public:
    explicit HcPhaseSplitter(_Inout_ HcIr& Code) : Ir(Code) {}

    VOID Run(VOID);
    VOID Schedule(_In_ UINT Block, _In_ UINT Id);

private:
    BOOL Scan(_In_ UINT Block, _In_ UINT LoopNode);
    VOID Cone(_In_ UINT Output, _Out_ std::set<UINT>& Own, _Out_ std::set<UINT>& Reads);
    UINT Root(_In_ UINT Output);
    BOOL Compatible(_In_ UINT Member, _In_ UINT Candidate, _In_ UINT Instance);
    BOOL Equivalent(_In_ UINT Left, _In_ UINT Right, _In_ UINT Member, _In_ UINT Candidate, _In_ UINT Inst, _In_ UINT Arg,
                    _Inout_ std::map<UINT, UINT>& Paired, _Inout_ std::vector<std::array<UINT, 4>>& Found);
    BOOL Realizable(_In_ const HC_INSTANCE_SITE& Site);
    BOOL IntegerSite(_In_ const HC_INSTANCE_SITE& Site);
    UINT CloneBlock(_In_ UINT Block, _In_ BOOL Pass);
    UINT Map(_In_ UINT Value);
    UINT NewOp(_In_ HC_IR_OP Op, _In_ UINT Left, _In_ UINT Right);
    UINT InstanceInput(_In_ BOOL Join);
    VOID Deduplicate(_In_ UINT Block, _Inout_ std::vector<std::map<std::vector<UINT>, UINT>>& Scopes);
    VOID Literals(_In_ UINT Value, _In_ HC_IR_OP User, _Inout_ std::set<UINT>& Seen, _Inout_ std::vector<UINT>& Found);
    UINT Rank(_In_ UINT Value);
    VOID Reorder(_In_ UINT Block);
    VOID Identities(_In_ UINT Block);
    BOOL ReadsOutputs(_In_ UINT Value);
    VOID StripReads(VOID);
    VOID FollowBindings(_In_ size_t Count);

    HcIr& Ir;
    std::vector<HC_PHASE_OUTPUT> Outputs;
    std::map<UINT, UINT> Owner;
    std::map<UINT, UINT> PhiNode;
    std::map<UINT, std::vector<UINT>> LoopConditions;
    std::vector<UINT> Parent;
    /* Values by the first output writing them, whether or not that output owns them */
    std::map<UINT, UINT> Written;

    /* Cloning state: value, instruction and node maps of the copy being made */
    std::map<UINT, UINT> ValueMap;
    std::map<UINT, UINT> InstMap;
    std::map<UINT, UINT> NodeMap;
    std::map<UINT, UINT> Override;
    std::vector<HC_INSTANCE_COLUMN> Columns;
    /* Instructions computing instance values, placed at the start of the phase in this order */
    std::vector<UINT> Prefix;
    UINT ForkInput = HC_NONE;
    UINT JoinInput = HC_NONE;
    /* Debug position of the instruction the next phase prefix ops are made for */
    UINT PrefixSite = HC_NONE;
};

/* Records phis and loop exit conditions; FALSE when the body holds something phases cannot copy */
BOOL
HcPhaseSplitter::Scan(
    _In_ UINT Block,
    _In_ UINT LoopNode)
{
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        HC_IR_NODE& Node = Ir.Nodes[NodeId];

        for (const HC_IR_PHI& Phi : Node.Phis)
            PhiNode[Phi.Result] = NodeId;
        for (const HC_IR_PHI& Phi : Node.ExitPhis)
            PhiNode[Phi.Result] = NodeId;

        switch (Node.Kind)
        {
            case HcNodeInst:
                if (Ir.Insts[Node.Inst].Flags & HC_INST_SIDE_EFFECT)
                    return FALSE;
                break;
            case HcNodeIf:
                if (!Scan(Node.Then, LoopNode) || (Node.Else != HC_NONE && !Scan(Node.Else, LoopNode)))
                    return FALSE;
                break;
            case HcNodeLoop:
                if (!Scan(Node.Body, NodeId))
                    return FALSE;
                break;
            case HcNodeBreakIf:
            case HcNodeContinueIf:
            case HcNodeCase:
                if (Node.Condition != HC_NONE && LoopNode != HC_NONE)
                    LoopConditions[LoopNode].push_back(Node.Condition);
                break;
            case HcNodeBreak:
            case HcNodeContinue:
                break;
            default:
                return FALSE;
        }
    }
    return TRUE;
}

/* Instruction lanes an output computes itself, and the outputs whose values it reads */
VOID
HcPhaseSplitter::Cone(
    _In_ UINT Output,
    _Out_ std::set<UINT>& Own,
    _Out_ std::set<UINT>& Reads)
{
    std::set<UINT> SeenOwn;
    std::set<UINT> SeenThrough;
    std::function<VOID(UINT, BOOL)> Visit;

    Own.clear();
    Reads.clear();
    Visit = [&](UINT Value, BOOL Through) {
        Value = Ir.Resolve(Value);
        if (Value == HC_NONE || !(Through ? SeenThrough : SeenOwn).insert(Value).second)
            return;

        /* Values another output writes are read back from it; a join's are made again */
        auto Found = Owner.find(Value);
        if (Found != Owner.end() && Found->second != Output)
        {
            Reads.insert(Found->second);
            if (!Outputs[Found->second].Join)
                return;
            Through = TRUE;
        }

        const HC_IR_VALUE& Info = Ir.Values[Value];

        /* The returned struct read back is a read of the output holding that value */
        if (Info.Kind == HcValueInst && (Ir.Insts[Info.Inst].Flags & HC_INST_OUTPUT_READ))
        {
            UINT Source = Ir.Resolve(Ir.Insts[Info.Inst].Args[0]);
            auto Holder = Written.find(Source);

            if (Holder != Written.end() && Holder->second != Output)
            {
                Reads.insert(Holder->second);
                if (!Outputs[Holder->second].Join)
                    return;
                Through = TRUE;
            }
            Visit(Source, Through);
            return;
        }

        if (Info.Kind == HcValueInst)
        {
            const HC_IR_INST& Inst = Ir.Insts[Info.Inst];
            std::vector<UINT> Args;

            /* Lanes of one instruction are separate work */
            if (!Through)
                Own.insert(HcIsLaneOp(Inst.Op) ? Info.Inst * 4 + Info.Lane : Info.Inst * 4);
            if (HcIsLaneOp(Inst.Op))
            {
                for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
                    Args.push_back(Inst.Args[Operand * Inst.Width + Info.Lane]);
            }
            else
            {
                Args = Inst.Args;
            }
            for (UINT Arg : Args)
                Visit(Arg, Through);
        }
        else if (Info.Kind == HcValuePhi)
        {
            UINT NodeId = PhiNode.count(Value) ? PhiNode[Value] : HC_NONE;

            if (NodeId == HC_NONE)
                return;
            if (!Through)
                Own.insert(0x80000000u | NodeId);
            for (const HC_IR_PHI& Phi : Ir.Nodes[NodeId].Phis)
            {
                if (Ir.Resolve(Phi.Result) == Value)
                {
                    for (UINT Input : Phi.Inputs)
                        Visit(Input, Through);
                }
            }
            for (const HC_IR_PHI& Phi : Ir.Nodes[NodeId].ExitPhis)
            {
                if (Ir.Resolve(Phi.Result) == Value)
                {
                    for (UINT Input : Phi.Inputs)
                        Visit(Input, Through);
                }
            }
            if (Ir.Nodes[NodeId].Kind == HcNodeIf && Ir.Nodes[NodeId].Condition != HC_NONE)
                Visit(Ir.Nodes[NodeId].Condition, Through);
            for (UINT Condition : LoopConditions[NodeId])
                Visit(Condition, Through);
        }
        else if (Info.Kind == HcValueInput && Info.Index != HC_NONE)
        {
            Visit(Info.Index, Through);
        }
    };

    Visit(Outputs[Output].Value, FALSE);
}

/* Does a computation read an output, owned or through the returned struct */
BOOL
HcPhaseSplitter::ReadsOutputs(
    _In_ UINT Value)
{
    std::set<UINT> Seen;
    std::function<BOOL(UINT, BOOL)> Visit;

    Visit = [&](UINT Current, BOOL Top) -> BOOL {
        Current = Ir.Resolve(Current);
        if (Current == HC_NONE || !Seen.insert(Current).second)
            return FALSE;
        if (!Top && Owner.count(Current))
            return TRUE;

        const HC_IR_VALUE& Info = Ir.Values[Current];

        if (Info.Index != HC_NONE && Visit(Info.Index, FALSE))
            return TRUE;
        if (Info.Kind == HcValueInst)
        {
            if (Ir.Insts[Info.Inst].Flags & HC_INST_OUTPUT_READ)
                return TRUE;
            for (UINT Arg : std::vector<UINT>(Ir.Insts[Info.Inst].Args))
            {
                if (Visit(Arg, FALSE))
                    return TRUE;
            }
        }
        else if (Info.Kind == HcValuePhi && PhiNode.count(Current))
        {
            const HC_IR_NODE& Node = Ir.Nodes[PhiNode[Current]];

            for (const HC_IR_PHI& Phi : Node.Phis)
            {
                for (UINT Input : Phi.Inputs)
                {
                    if (Ir.Resolve(Phi.Result) == Current && Visit(Input, FALSE))
                        return TRUE;
                }
            }
            for (const HC_IR_PHI& Phi : Node.ExitPhis)
            {
                for (UINT Input : Phi.Inputs)
                {
                    if (Ir.Resolve(Phi.Result) == Current && Visit(Input, FALSE))
                        return TRUE;
                }
            }
        }
        return FALSE;
    };

    return Visit(Value, TRUE);
}

/* Reads of the returned struct are the values themselves once phases exist */
VOID
HcPhaseSplitter::StripReads(VOID)
{
    for (HC_IR_INST& Inst : Ir.Insts)
    {
        if (Inst.Dead || !(Inst.Flags & HC_INST_OUTPUT_READ))
            continue;
        if (Inst.Result[0] != HC_NONE)
            Ir.Replaced[Inst.Result[0]] = Ir.Resolve(Inst.Args[0]);
        Inst.Dead = TRUE;
    }
}

UINT
HcPhaseSplitter::Root(
    _In_ UINT Output)
{
    while (Parent[Output] != Output)
    {
        Parent[Output] = Parent[Parent[Output]];
        Output = Parent[Output];
    }
    return Output;
}

/* Can Candidate be instance Instance of Member: the next element of the same array, same component */
BOOL
HcPhaseSplitter::Compatible(
    _In_ UINT Member,
    _In_ UINT Candidate,
    _In_ UINT Instance)
{
    const HC_IR_OUTPUT& Left = Ir.PatchWrites[Outputs[Member].Write];
    const HC_IR_OUTPUT& Right = Ir.PatchWrites[Outputs[Candidate].Write];
    const HC_IR_ELEMENT& A = Ir.Patch[Left.Element];
    const HC_IR_ELEMENT& B = Ir.Patch[Right.Element];

    if (Left.Component != Right.Component || A.ComponentType != B.ComponentType || A.SystemValue != B.SystemValue)
        return FALSE;
    if (_stricmp(A.Name.c_str(), B.Name.c_str()) != 0 || B.Index != A.Index + Instance)
        return FALSE;
    return A.Array && B.Array;
}

/* Structural equality of two computations; leaves that differ are noted as Found entries (inst, arg, left, right) */
BOOL
HcPhaseSplitter::Equivalent(
    _In_ UINT Left,
    _In_ UINT Right,
    _In_ UINT Member,
    _In_ UINT Candidate,
    _In_ UINT Inst,
    _In_ UINT Arg,
    _Inout_ std::map<UINT, UINT>& Paired,
    _Inout_ std::vector<std::array<UINT, 4>>& Found)
{
    Left = Ir.Resolve(Left);
    Right = Ir.Resolve(Right);
    if (Left == Right)
        return TRUE;

    /* Values other outputs own must be the very same */
    auto LeftOwner = Owner.find(Left);
    auto RightOwner = Owner.find(Right);
    if ((LeftOwner != Owner.end() && LeftOwner->second != Member) || (RightOwner != Owner.end() && RightOwner->second != Candidate))
        return FALSE;

    const HC_IR_VALUE A = Ir.Values[Left];
    const HC_IR_VALUE B = Ir.Values[Right];

    if (A.Kind != B.Kind)
        return FALSE;

    switch (A.Kind)
    {
        case HcValueInst:
        {
            const HC_IR_INST& First = Ir.Insts[A.Inst];
            const HC_IR_INST& Second = Ir.Insts[B.Inst];
            auto Known = Paired.find(A.Inst);

            if (Known != Paired.end())
                return Known->second == B.Inst && A.Lane == B.Lane;
            if (First.Op != Second.Op || First.Width != Second.Width || First.ArgCount != Second.ArgCount ||
                First.Flags != Second.Flags || First.Aux != Second.Aux || First.Aux2 != Second.Aux2 ||
                First.Resource != Second.Resource || First.Sampler != Second.Sampler || First.Saturate != Second.Saturate ||
                A.Lane != B.Lane || memcmp(First.Offsets, Second.Offsets, sizeof(First.Offsets)) != 0 ||
                memcmp(First.Swizzle, Second.Swizzle, sizeof(First.Swizzle)) != 0 ||
                memcmp(First.ArgWidth, Second.ArgWidth, sizeof(First.ArgWidth)) != 0 || First.Args.size() != Second.Args.size())
            {
                return FALSE;
            }
            Paired[A.Inst] = B.Inst;

            if (HcIsLaneOp(First.Op))
            {
                for (UINT Operand = 0; Operand < First.ArgCount; Operand++)
                {
                    UINT Position = Operand * First.Width + A.Lane;

                    if (!Equivalent(First.Args[Position], Ir.Insts[B.Inst].Args[Position], Member, Candidate, A.Inst, Position,
                                    Paired, Found))
                    {
                        return FALSE;
                    }
                }
                return TRUE;
            }
            /* Other instructions take their operands as they are */
            for (UINT Position = 0; Position < First.Args.size(); Position++)
            {
                size_t Before = Found.size();

                if (!Equivalent(Ir.Insts[A.Inst].Args[Position], Ir.Insts[B.Inst].Args[Position], Member, Candidate, A.Inst,
                                Position, Paired, Found) ||
                    Found.size() != Before)
                {
                    return FALSE;
                }
            }
            return TRUE;
        }

        case HcValueConst:
            if (A.Wide || B.Wide)
                return FALSE;
            Found.push_back({ Inst, Arg, Left, Right });
            return TRUE;

        case HcValueBuffer:
            if (A.Element != B.Element || A.Index != HC_NONE || B.Index != HC_NONE || A.Wide || B.Wide ||
                (A.Offset & 15) != (B.Offset & 15))
            {
                return FALSE;
            }
            if (A.Offset != B.Offset)
                Found.push_back({ Inst, Arg, Left, Right });
            return TRUE;

        case HcValueInput:
            if (A.Space != B.Space || A.Element != B.Element || A.Offset != B.Offset || A.Index != HC_NONE ||
                B.Index != HC_NONE)
            {
                return FALSE;
            }
            if (A.Vertex == B.Vertex)
                return TRUE;
            if (A.Space != HC_SPACE_CONTROL_IN && A.Space != HC_SPACE_CONTROL_OUT)
                return FALSE;
            Found.push_back({ Inst, Arg, Left, Right });
            return TRUE;

        default:
            return FALSE;
    }
}

/* Does the leaf at this site feed integer arithmetic */
BOOL
HcPhaseSplitter::IntegerSite(
    _In_ const HC_INSTANCE_SITE& Site)
{
    if (Site.Inst == HC_NONE)
        return FALSE;
    HC_IR_OP Op = Ir.Insts[Site.Inst].Op;

    return (Op >= HcIrIAdd && Op <= HcIrUGe) || Op == HcIrItoF || Op == HcIrUtoF;
}

/* Can the leaves of a site become one value of the instance index */
BOOL
HcPhaseSplitter::Realizable(
    _In_ const HC_INSTANCE_SITE& Site)
{
    const HC_IR_VALUE& First = Ir.Values[Site.Leaves[0]];

    for (UINT Instance = 1; Instance < Site.Leaves.size(); Instance++)
    {
        const HC_IR_VALUE& Info = Ir.Values[Site.Leaves[Instance]];

        switch (First.Kind)
        {
            case HcValueConst:
                if (IntegerSite(Site) && Info.Bits != First.Bits + Instance)
                    return FALSE;
                break;
            case HcValueBuffer:
                if (Info.Offset != First.Offset + Instance * 16)
                    return FALSE;
                break;
            case HcValueInput:
            {
                UINT Points = First.Space == HC_SPACE_CONTROL_OUT ? Ir.OutputControlPoints : Ir.InputControlPoints;

                if (Info.Vertex != First.Vertex + Instance && (Points == 0 || Info.Vertex != (First.Vertex + Instance) % Points))
                    return FALSE;
                break;
            }
            default:
                return FALSE;
        }
    }
    return TRUE;
}

UINT
HcPhaseSplitter::Map(
    _In_ UINT Value)
{
    Value = Ir.Resolve(Value);
    if (Value == HC_NONE)
        return Value;

    auto Replaced = Override.find(Value);
    if (Replaced != Override.end())
        return Replaced->second;

    auto Found = ValueMap.find(Value);
    if (Found != ValueMap.end())
        return Found->second;

    const UINT Original = Ir.Values[Value].Index;

    if (Original != HC_NONE)
    {
        UINT Index = Map(Original);
        UINT Copy;

        if (Index == Original)
            return Value;
        Copy = Ir.NewValue(Ir.Values[Value].Kind);
        Ir.Values[Copy] = Ir.Values[Value];
        Ir.Values[Copy].Index = Index;
        ValueMap[Value] = Copy;
        return Copy;
    }
    return Value;
}

/* Debug bindings the patch function made, repeated with the values of the phase just copied */
VOID
HcPhaseSplitter::FollowBindings(
    _In_ size_t Count)
{
    for (size_t Index = 0; Index < Count; Index++)
    {
        HC_IR_BINDING Binding = Ir.Bindings[Index];
        UINT Frame = Binding.Frame;
        BOOL Moved = FALSE;

        while (Frame != HC_NONE && Frame != Ir.PatchCaller)
            Frame = Ir.Sites[Frame].Caller;
        if (Frame == HC_NONE)
            continue;

        for (UINT& Value : Binding.Values)
        {
            UINT Resolved = Ir.Resolve(Value);
            auto Replaced = Override.find(Resolved);
            auto Found = ValueMap.find(Resolved);

            if (Replaced != Override.end())
                Value = Replaced->second;
            else if (Found != ValueMap.end())
                Value = Found->second;
            else
                continue;
            Moved = TRUE;
        }
        if (Moved)
            Ir.Bindings.push_back(Binding);
    }
}

/* Copies a block; the first pass makes nodes and results, the second fills in operands */
UINT
HcPhaseSplitter::CloneBlock(
    _In_ UINT Block,
    _In_ BOOL Pass)
{
    UINT Copy;

    if (Block == HC_NONE)
        return HC_NONE;

    if (!Pass)
    {
        Copy = Ir.NewBlock();
        NodeMap[0x80000000u | Block] = Copy;
        for (UINT Index = 0; Index < Ir.Blocks[Block].Nodes.size(); Index++)
        {
            UINT NodeId = Ir.Blocks[Block].Nodes[Index];
            UINT New = Ir.NewNode(Ir.Nodes[NodeId].Kind);
            HC_IR_NODE Node = Ir.Nodes[NodeId];

            NodeMap[NodeId] = New;
            if (Node.Kind == HcNodeInst)
            {
                UINT Inst = (UINT)Ir.Insts.size();

                Ir.Insts.push_back(Ir.Insts[Node.Inst]);
                InstMap[Node.Inst] = Inst;
                for (UINT Lane = 0; Lane < Ir.Insts[Inst].Width; Lane++)
                {
                    UINT Old = Ir.Insts[Inst].Result[Lane];
                    UINT Result;

                    if (Old == HC_NONE)
                        continue;
                    Result = Ir.NewValue(HcValueInst);
                    Ir.Values[Result].Inst = Inst;
                    Ir.Values[Result].Lane = Lane;
                    Ir.Insts[Inst].Result[Lane] = Result;
                    ValueMap[Old] = Result;
                }
                Node.Inst = Inst;
            }
            for (HC_IR_PHI& Phi : Node.Phis)
            {
                UINT Result = Ir.NewValue(HcValuePhi);

                Ir.Values[Result] = Ir.Values[Phi.Result];
                ValueMap[Phi.Result] = Result;
                Phi.Result = Result;
            }
            for (HC_IR_PHI& Phi : Node.ExitPhis)
            {
                UINT Result = Ir.NewValue(HcValuePhi);

                Ir.Values[Result] = Ir.Values[Phi.Result];
                ValueMap[Phi.Result] = Result;
                Phi.Result = Result;
            }
            Node.Then = CloneBlock(Node.Then, FALSE);
            Node.Else = CloneBlock(Node.Else, FALSE);
            Node.Body = CloneBlock(Node.Body, FALSE);
            Ir.Nodes[New] = Node;
            Ir.Blocks[Copy].Nodes.push_back(New);
        }
        return Copy;
    }

    Copy = NodeMap[0x80000000u | Block];
    for (UINT Index = 0; Index < Ir.Blocks[Block].Nodes.size(); Index++)
    {
        UINT NodeId = Ir.Blocks[Block].Nodes[Index];
        UINT New = NodeMap[NodeId];

        if (Ir.Nodes[NodeId].Kind == HcNodeInst)
        {
            UINT Inst = Ir.Nodes[New].Inst;

            for (UINT& Arg : Ir.Insts[Inst].Args)
                Arg = Map(Arg);
        }
        if (Ir.Nodes[New].Condition != HC_NONE)
            Ir.Nodes[New].Condition = Map(Ir.Nodes[New].Condition);
        if (Ir.Nodes[New].Loop != HC_NONE && NodeMap.count(Ir.Nodes[New].Loop))
            Ir.Nodes[New].Loop = NodeMap[Ir.Nodes[New].Loop];
        for (HC_IR_PHI& Phi : Ir.Nodes[New].Phis)
        {
            for (UINT& Input : Phi.Inputs)
                Input = Map(Input);
        }
        for (HC_IR_PHI& Phi : Ir.Nodes[New].ExitPhis)
        {
            for (UINT& Input : Phi.Inputs)
                Input = Map(Input);
        }
        CloneBlock(Ir.Nodes[NodeId].Then, TRUE);
        CloneBlock(Ir.Nodes[NodeId].Else, TRUE);
        CloneBlock(Ir.Nodes[NodeId].Body, TRUE);
    }
    return Copy;
}

/* A two operand lane op for the start of a phase */
UINT
HcPhaseSplitter::NewOp(
    _In_ HC_IR_OP Op,
    _In_ UINT Left,
    _In_ UINT Right)
{
    UINT Inst = Ir.NewInst(Op, 1);
    UINT Result = Ir.NewValue(HcValueInst);
    UINT Node = Ir.NewNode(HcNodeInst);

    Ir.Insts[Inst].ArgCount = 2;
    Ir.Insts[Inst].ArgWidth[0] = 1;
    Ir.Insts[Inst].ArgWidth[1] = 1;
    Ir.Insts[Inst].Args = { Left, Right };
    Ir.Insts[Inst].Result[0] = Result;
    Ir.Insts[Inst].Site = PrefixSite;
    Ir.Values[Result].Inst = Inst;
    Ir.Nodes[Node].Inst = Inst;
    Prefix.push_back(Node);
    return Result;
}

/* The fork or join instance ID, a special input of the phases that are instanced */
UINT
HcPhaseSplitter::InstanceInput(
    _In_ BOOL Join)
{
    UINT& Element = Join ? JoinInput : ForkInput;
    UINT Value;

    if (Element == HC_NONE)
    {
        HC_IR_ELEMENT Input;

        Input.Name = Join ? "vJoinInstanceID" : "vForkInstanceID";
        Input.Special = TRUE;
        Input.Components = 1;
        Input.ComponentType = D3D_REGISTER_COMPONENT_UINT32;
        Element = (UINT)Ir.Inputs.size();
        Ir.Inputs.push_back(Input);
    }

    Value = Ir.NewValue(HcValueInput);
    Ir.Values[Value].Element = Element;
    Ir.Values[Value].Offset = 0;
    Ir.Values[Value].Float = FALSE;
    return Value;
}

/* Literals a value's computation reads, in operand order; x * 2 is x + x unless it ends up in a mad */
VOID
HcPhaseSplitter::Literals(
    _In_ UINT Value,
    _In_ HC_IR_OP User,
    _Inout_ std::set<UINT>& Seen,
    _Inout_ std::vector<UINT>& Found)
{
    Value = Ir.Resolve(Value);
    if (!Seen.insert(Value).second)
        return;

    const HC_IR_VALUE& Info = Ir.Values[Value];

    if (Info.Kind == HcValueConst)
    {
        Found.push_back(Info.Bits);
        return;
    }
    if (Info.Kind != HcValueInst)
        return;

    const HC_IR_INST& Inst = Ir.Insts[Info.Inst];

    if (HcIsLaneOp(Inst.Op))
    {
        for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
        {
            UINT Arg = Ir.Resolve(Inst.Args[Operand * Inst.Width + Info.Lane]);

            if (Ir.IsConst(Arg) && !(Inst.Op == HcIrMul && Ir.ConstBits(Arg) == 0x40000000u && User != HcIrAdd))
                Found.push_back(Ir.ConstBits(Arg));
            else if (!Ir.IsConst(Arg))
                Literals(Arg, Inst.Op, Seen, Found);
        }
        return;
    }
    for (UINT Arg : Inst.Args)
    {
        if (Ir.IsConst(Arg))
            Found.push_back(Ir.ConstBits(Arg));
        else
            Literals(Arg, Inst.Op, Seen, Found);
    }
}

/* Operand order of commutative ops once phases read instance tables and patch constants: those go last */
UINT
HcPhaseSplitter::Rank(
    _In_ UINT Value)
{
    Value = Ir.Resolve(Value);

    /* A negated or absolute operand ranks as what it modifies */
    while (Ir.Values[Value].Kind == HcValueInst &&
           (Ir.Insts[Ir.Values[Value].Inst].Op == HcIrNeg || Ir.Insts[Ir.Values[Value].Inst].Op == HcIrAbs))
    {
        Value = Ir.Resolve(Ir.Insts[Ir.Values[Value].Inst].Args[Ir.Values[Value].Lane]);
    }

    const HC_IR_VALUE& Info = Ir.Values[Value];

    switch (Info.Kind)
    {
        case HcValueInput:
            if (Info.Space == HC_SPACE_PATCH)
                return 5;
            return Info.Index != HC_NONE ? 4 : 1;
        case HcValueBuffer:
            return Info.Index != HC_NONE ? 4 : 2;
        case HcValueConst:
            return 3;
        default:
            return 0;
    }
}

VOID
HcPhaseSplitter::Reorder(
    _In_ UINT Block)
{
    if (Block == HC_NONE)
        return;
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        const HC_IR_NODE& Node = Ir.Nodes[NodeId];

        if (Node.Kind == HcNodeInst)
        {
            HC_IR_INST& Inst = Ir.Insts[Node.Inst];
            BOOL Commutes = FALSE;

            switch (Inst.Op)
            {
                case HcIrAdd:
                case HcIrMul:
                case HcIrMad:
                case HcIrMin:
                case HcIrMax:
                case HcIrEq:
                case HcIrNe:
                case HcIrIAdd:
                case HcIrIMul:
                case HcIrIMad:
                case HcIrIMin:
                case HcIrIMax:
                case HcIrUMin:
                case HcIrUMax:
                case HcIrAnd:
                case HcIrOr:
                case HcIrXor:
                case HcIrIEq:
                case HcIrINe:
                    Commutes = Inst.ArgCount >= 2;
                    break;
                default:
                    break;
            }
            for (UINT Lane = 0; Commutes && Lane < Inst.Width; Lane++)
            {
                UINT& Left = Inst.Args[Lane];
                UINT& Right = Inst.Args[Inst.Width + Lane];
                UINT A = Rank(Left);
                UINT B = Rank(Right);

                if ((A >= 4 || B >= 4) && A > B)
                    std::swap(Left, Right);
            }
        }
        Reorder(Node.Then);
        Reorder(Node.Else);
        Reorder(Node.Body);
    }
}

/* In an instanced phase the work that does not depend on the instance comes first, and is the first operand */
VOID
HcPhaseSplitter::Schedule(
    _In_ UINT Block,
    _In_ UINT Id)
{
    std::set<UINT> Varies;
    std::vector<UINT> Fixed;
    std::vector<UINT> Moving;

    auto Depends = [&](UINT Value) -> BOOL {
        Value = Ir.Resolve(Value);
        if (Value == Id || Varies.count(Value))
            return TRUE;
        if (Ir.Values[Value].Index != HC_NONE)
        {
            UINT Index = Ir.Resolve(Ir.Values[Value].Index);

            return Index == Id || Varies.count(Index) != 0;
        }
        return FALSE;
    };

    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        if (Ir.Nodes[NodeId].Kind != HcNodeInst)
            return;
    }
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        HC_IR_INST& Inst = Ir.Insts[Ir.Nodes[NodeId].Inst];
        BOOL Any = FALSE;

        for (UINT Arg : Inst.Args)
            Any = Any || Depends(Arg);
        if (Any)
        {
            for (UINT Lane = 0; Lane < Inst.Width; Lane++)
            {
                if (Inst.Result[Lane] != HC_NONE)
                    Varies.insert(Inst.Result[Lane]);
            }
            if ((Inst.Op == HcIrAdd || Inst.Op == HcIrMul) && Inst.ArgCount == 2)
            {
                for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                {
                    UINT& Left = Inst.Args[Lane];
                    UINT& Right = Inst.Args[Inst.Width + Lane];

                    if (Depends(Left) && !Depends(Right) && Ir.Values[Ir.Resolve(Right)].Kind == HcValueInst)
                        std::swap(Left, Right);
                }
            }
            Moving.push_back(NodeId);
        }
        else
        {
            Fixed.push_back(NodeId);
        }
    }
    Fixed.insert(Fixed.end(), Moving.begin(), Moving.end());
    Ir.Blocks[Block].Nodes = Fixed;
}

/* x + 0 and x * 1 fold once the phase is on its own */
VOID
HcPhaseSplitter::Identities(
    _In_ UINT Block)
{
    if (Block == HC_NONE)
        return;
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        const HC_IR_NODE& Node = Ir.Nodes[NodeId];

        if (Node.Kind == HcNodeInst)
        {
            HC_IR_INST& Inst = Ir.Insts[Node.Inst];

            BOOL Float = Inst.Op == HcIrAdd || Inst.Op == HcIrMul;
            BOOL Integer = Inst.Op == HcIrIAdd || Inst.Op == HcIrIMul || Inst.Op == HcIrOr || Inst.Op == HcIrXor;

            if ((Float || Integer) && Inst.ArgCount == 2 && !Inst.Saturate && !(Inst.Flags & HC_INST_PRECISE))
            {
                UINT Neutral = Inst.Op == HcIrMul ? 0x3F800000u : Inst.Op == HcIrIMul ? 1u : 0u;

                for (UINT Side = 0; Side < 2; Side++)
                {
                    BOOL Identity = TRUE;

                    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                    {
                        UINT Arg = Ir.Resolve(Inst.Args[Side * Inst.Width + Lane]);

                        if (!Ir.IsConst(Arg) || !(Inst.Op == HcIrAdd ? (Ir.ConstBits(Arg) & 0x7FFFFFFFu) == 0
                                                                     : Ir.ConstBits(Arg) == Neutral))
                        {
                            Identity = FALSE;
                        }
                    }
                    if (!Identity)
                        continue;
                    for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                    {
                        if (Inst.Result[Lane] != HC_NONE)
                            Ir.Replaced[Inst.Result[Lane]] = Ir.Resolve(Inst.Args[(1 - Side) * Inst.Width + Lane]);
                    }
                    break;
                }
            }
        }
        Identities(Node.Then);
        Identities(Node.Else);
        Identities(Node.Body);
    }
}

/* The same pure instruction twice in a phase becomes one, the way later optimization would */
VOID
HcPhaseSplitter::Deduplicate(
    _In_ UINT Block,
    _Inout_ std::vector<std::map<std::vector<UINT>, UINT>>& Scopes)
{
    std::vector<UINT> Kept;

    if (Block == HC_NONE)
        return;
    Scopes.emplace_back();
    for (UINT NodeId : Ir.Blocks[Block].Nodes)
    {
        HC_IR_NODE& Node = Ir.Nodes[NodeId];

        if (Node.Kind == HcNodeInst)
        {
            HC_IR_INST& Inst = Ir.Insts[Node.Inst];
            std::vector<UINT> Key;
            UINT Match = HC_NONE;

            for (UINT& Arg : Inst.Args)
                Arg = Ir.Resolve(Arg);
            if (!(Inst.Flags & (HC_INST_SIDE_EFFECT | HC_INST_VOLATILE)) && Inst.Op < HcIrLoadIndexable)
            {
                Key = { (UINT)Inst.Op, Inst.Width, Inst.Flags, Inst.Aux, Inst.Aux2, Inst.Resource, Inst.Sampler,
                        (UINT)Inst.Offsets[0], (UINT)Inst.Offsets[1], (UINT)Inst.Offsets[2], *(const UINT*)Inst.Swizzle,
                        (UINT)Inst.Saturate };
                for (UINT Operand = 0; Operand < Inst.ArgCount; Operand++)
                    Key.push_back(Inst.ArgWidth[Operand]);
                Key.insert(Key.end(), Inst.Args.begin(), Inst.Args.end());
                for (size_t Level = Scopes.size(); Level > 0 && Match == HC_NONE; Level -= 1)
                {
                    auto Found = Scopes[Level - 1].find(Key);

                    if (Found != Scopes[Level - 1].end())
                        Match = Found->second;
                }
            }
            if (Match != HC_NONE)
            {
                for (UINT Lane = 0; Lane < Inst.Width; Lane++)
                {
                    if (Inst.Result[Lane] != HC_NONE)
                        Ir.Replaced[Inst.Result[Lane]] = Ir.Insts[Match].Result[Lane];
                }
                Inst.Dead = TRUE;
                continue;
            }
            if (!Key.empty())
                Scopes.back()[Key] = Node.Inst;
        }
        Deduplicate(Node.Then, Scopes);
        Deduplicate(Node.Else, Scopes);
        Deduplicate(Node.Body, Scopes);
        Kept.push_back(NodeId);
    }
    Ir.Blocks[Block].Nodes = Kept;
    Scopes.pop_back();
}

VOID
HcPhaseSplitter::Run(VOID)
{
    std::vector<std::set<UINT>> Own;
    std::vector<std::set<UINT>> Reads;
    std::vector<UINT> Order;
    std::vector<HC_IR_OUTPUT> Writes;
    std::vector<HC_IR_PHASE> Phases;
    UINT LastInstanced = HC_NONE;
    size_t Bindings = Ir.Bindings.size();

    if (Ir.PatchEntry == HC_NONE || Ir.PatchWrites.empty() || !Scan(Ir.PatchEntry, HC_NONE))
    {
        StripReads();
        return;
    }

    /* Outputs in register order, each value owned by the first output that writes it */
    for (UINT Index = 0; Index < Ir.PatchWrites.size(); Index++)
    {
        HC_PHASE_OUTPUT Output;

        Output.Write = Index;
        Output.Value = Ir.Resolve(Ir.PatchWrites[Index].Value);
        Outputs.push_back(Output);
    }
    std::stable_sort(Outputs.begin(), Outputs.end(), [&](const HC_PHASE_OUTPUT& Left, const HC_PHASE_OUTPUT& Right) {
        const HC_IR_OUTPUT& A = Ir.PatchWrites[Left.Write];
        const HC_IR_OUTPUT& B = Ir.PatchWrites[Right.Write];

        if (A.Element != B.Element)
            return A.Element < B.Element;
        return A.Component < B.Component;
    });
    /* A value becomes the output's own register only when it reads no output itself; earlier values decide first.
       A branch's merged value read more than once stays a temp. */
    std::vector<UINT> ByValue;
    std::map<UINT, UINT> Uses;
    std::function<VOID(UINT)> Count;

    Count = [&](UINT Block) {
        for (UINT NodeId : Ir.Blocks[Block].Nodes)
        {
            const HC_IR_NODE& Node = Ir.Nodes[NodeId];

            if (Node.Kind == HcNodeInst && !Ir.Insts[Node.Inst].Dead)
            {
                for (UINT Arg : Ir.Insts[Node.Inst].Args)
                    Uses[Ir.Resolve(Arg)]++;
            }
            for (const HC_IR_PHI& Phi : Node.Phis)
            {
                for (UINT Input : Phi.Inputs)
                    Uses[Ir.Resolve(Input)]++;
            }
            if (Node.Then != HC_NONE)
                Count(Node.Then);
            if (Node.Else != HC_NONE)
                Count(Node.Else);
            if (Node.Body != HC_NONE)
                Count(Node.Body);
        }
    };
    Count(Ir.PatchEntry);
    for (const HC_PHASE_OUTPUT& Output : Outputs)
        Uses[Output.Value]++;

    auto Shared = [&](UINT Value) -> BOOL {
        const HC_IR_VALUE& Info = Ir.Values[Value];

        return Info.Kind == HcValueInst && (Ir.Insts[Info.Inst].Flags & HC_INST_BRANCH_MERGE) && Uses[Value] > 1;
    };

    for (UINT Index = 0; Index < Outputs.size(); Index++)
    {
        HC_VALUE_KIND Kind = Ir.Values[Outputs[Index].Value].Kind;

        if ((Kind == HcValueInst || Kind == HcValuePhi) && !Written.count(Outputs[Index].Value))
        {
            Written[Outputs[Index].Value] = Index;
            ByValue.push_back(Index);
        }
    }
    std::stable_sort(ByValue.begin(), ByValue.end(), [&](UINT Left, UINT Right) { return Outputs[Left].Value < Outputs[Right].Value; });
    for (UINT Index : ByValue)
    {
        if (!ReadsOutputs(Outputs[Index].Value) && !Shared(Outputs[Index].Value))
            Owner[Outputs[Index].Value] = Index;
    }

    /* Outputs copied from a shared branch merge are written by moves, which makes them joins */
    for (HC_PHASE_OUTPUT& Output : Outputs)
    {
        if (Shared(Output.Value))
            Output.Join = TRUE;
    }

    /* Outputs reading what a fork phase wrote are joins; outputs sharing work share a phase */
    Own.resize(Outputs.size());
    Reads.resize(Outputs.size());
    for (BOOL Changed = TRUE; Changed;)
    {
        Changed = FALSE;
        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            Cone(Index, Own[Index], Reads[Index]);
            for (UINT Other : Reads[Index])
            {
                if (!Outputs[Other].Join && !Outputs[Index].Join)
                {
                    Outputs[Index].Join = TRUE;
                    Changed = TRUE;
                }
            }
        }
        if (Changed)
            continue;

        std::map<UINT, UINT> First;

        Parent.resize(Outputs.size());
        for (UINT Index = 0; Index < Outputs.size(); Index++)
            Parent[Index] = Index;
        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            for (UINT Inst : Own[Index])
            {
                auto Found = First.find(Inst);

                if (Found == First.end())
                    First[Inst] = Index;
                else
                    Parent[Root(Index)] = Root(Found->second);
            }
        }
        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            UINT Group = Root(Index);

            Outputs[Index].Group = Group;
            if (Outputs[Index].Join && !Outputs[Group].Join)
            {
                Outputs[Group].Join = TRUE;
                Changed = TRUE;
            }
        }
        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            if (Outputs[Outputs[Index].Group].Join && !Outputs[Index].Join)
            {
                Outputs[Index].Join = TRUE;
                Changed = TRUE;
            }
        }
    }

    /* Fork phases come first, each group where its first output is */
    for (UINT Pass = 0; Pass < 2; Pass++)
    {
        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            if (Outputs[Index].Group == Index && Outputs[Index].Join == (Pass != 0))
                Order.push_back(Index);
        }
    }

    for (UINT Group : Order)
    {
        std::vector<UINT> Members;
        std::vector<HC_INSTANCE_SITE> Sites;
        HC_IR_PHASE Phase;
        UINT Instances = 1;

        for (UINT Index = 0; Index < Outputs.size(); Index++)
        {
            if (Outputs[Index].Group == Group && !Outputs[Index].Taken)
                Members.push_back(Index);
        }
        if (Members.empty())
            continue;
        for (UINT Member : Members)
            Outputs[Member].Taken = TRUE;
        Phase.Join = Outputs[Group].Join;

        /* A single output repeated over the next elements of its array becomes an instanced phase */
        if (Members.size() == 1)
        {
            UINT Member = Members[0];

            for (;;)
            {
                UINT Candidate = HC_NONE;
                std::map<UINT, UINT> Paired;
                std::vector<std::array<UINT, 4>> Found;
                std::vector<HC_INSTANCE_SITE> Next = Sites;
                BOOL Fits = TRUE;

                for (UINT Index = 0; Index < Outputs.size() && Candidate == HC_NONE; Index++)
                {
                    if (!Outputs[Index].Taken && Compatible(Member, Index, Instances))
                        Candidate = Index;
                }
                if (Candidate == HC_NONE ||
                    !Equivalent(Outputs[Member].Value, Outputs[Candidate].Value, Member, Candidate, HC_NONE, 0, Paired, Found))
                {
                    break;
                }

                /* Every site gets this instance's leaf, the group's own where it did not differ */
                for (HC_INSTANCE_SITE& Site : Next)
                    Site.Leaves.push_back(Site.Leaves[0]);
                for (const std::array<UINT, 4>& Entry : Found)
                {
                    HC_INSTANCE_SITE* Site = nullptr;

                    for (HC_INSTANCE_SITE& Known : Next)
                    {
                        if (Known.Inst == Entry[0] && Known.Arg == Entry[1])
                            Site = &Known;
                    }
                    if (Site == nullptr)
                    {
                        Next.emplace_back();
                        Site = &Next.back();
                        Site->Inst = Entry[0];
                        Site->Arg = Entry[1];
                        Site->Leaves.assign(Instances + 1, Entry[2]);
                    }
                    Site->Leaves[Instances] = Entry[3];
                }
                for (const HC_INSTANCE_SITE& Site : Next)
                {
                    if (!Realizable(Site))
                        Fits = FALSE;
                }
                if (!Fits)
                    break;

                Sites = Next;
                Outputs[Candidate].Taken = TRUE;
                Instances++;
            }
        }

        /* The phase is a copy of the whole function; values fork phases wrote come in as patch constants */
        ValueMap.clear();
        InstMap.clear();
        NodeMap.clear();
        Override.clear();
        if (Phase.Join)
        {
            for (auto& Entry : Owner)
            {
                const HC_PHASE_OUTPUT& Source = Outputs[Entry.second];
                const HC_IR_OUTPUT& Write = Ir.PatchWrites[Source.Write];
                UINT Value;

                if (Source.Join || Source.Group == Group)
                    continue;
                Value = Ir.NewValue(HcValueInput);
                Ir.Values[Value].Element = Write.Element;
                Ir.Values[Value].Offset = Write.Component;
                Ir.Values[Value].Space = HC_SPACE_PATCH;
                Ir.Values[Value].Float = Ir.Patch[Write.Element].ComponentType == D3D_REGISTER_COMPONENT_FLOAT32;
                Override[Entry.first] = Value;
            }

            /* The returned struct read back from a fork output */
            for (const HC_IR_INST& Inst : std::vector<HC_IR_INST>(Ir.Insts))
            {
                if (Inst.Dead || !(Inst.Flags & HC_INST_OUTPUT_READ) || Inst.Result[0] == HC_NONE)
                    continue;

                auto Holder = Written.find(Ir.Resolve(Inst.Args[0]));
                UINT Value;

                if (Holder == Written.end() || Outputs[Holder->second].Join || Outputs[Holder->second].Group == Group)
                    continue;

                const HC_IR_OUTPUT& Write = Ir.PatchWrites[Outputs[Holder->second].Write];

                Value = Ir.NewValue(HcValueInput);
                Ir.Values[Value].Element = Write.Element;
                Ir.Values[Value].Offset = Write.Component;
                Ir.Values[Value].Space = HC_SPACE_PATCH;
                Ir.Values[Value].Float = Ir.Patch[Write.Element].ComponentType == D3D_REGISTER_COMPONENT_FLOAT32;
                Override[Inst.Result[0]] = Value;
            }
        }
        Phase.Block = CloneBlock(Ir.PatchEntry, FALSE);
        CloneBlock(Ir.PatchEntry, TRUE);
        Phase.Instances = Instances;

        if (Instances > 1)
        {
            UINT Id = InstanceInput(Phase.Join);

            Phase.InstanceInput = Ir.Values[Id].Element;
            for (const HC_INSTANCE_SITE& Site : Sites)
            {
                const HC_IR_VALUE First = Ir.Values[Site.Leaves[0]];
                UINT Leaf = HC_NONE;

                PrefixSite = Site.Inst != HC_NONE ? Ir.Insts[Site.Inst].Site : HC_NONE;
                switch (First.Kind)
                {
                    case HcValueConst:
                        if (IntegerSite(Site) && First.Bits != 0 && Ir.Insts[Site.Inst].Op == HcIrIAdd &&
                            Ir.Insts[Site.Inst].Width == 1)
                        {
                            /* x + (id + c) is reassociated to (x + id) + c */
                            UINT Consumer = InstMap[Site.Inst];
                            UINT Sum = NewOp(HcIrIAdd, Ir.Insts[Consumer].Args[1 - Site.Arg], Id);
                            UINT Literal = Ir.Constant(First.Bits);

                            Ir.Insts[Consumer].Args[0] = Sum;
                            Ir.Insts[Consumer].Args[1] = Literal;
                            continue;
                        }
                        if (IntegerSite(Site))
                        {
                            Leaf = First.Bits == 0 ? Id : NewOp(HcIrIAdd, Id, Ir.Constant(First.Bits));
                        }
                        else
                        {
                            HC_INSTANCE_COLUMN Column;

                            for (UINT Value : Site.Leaves)
                                Column.Rows.push_back(Ir.Values[Value].Bits);
                            Leaf = Ir.NewValue(HcValueInput);
                            Ir.Values[Leaf].Space = HC_SPACE_ICB;
                            Ir.Values[Leaf].Index = Id;
                            Ir.Values[Leaf].Float = TRUE;
                            Column.Value = Leaf;
                            Columns.push_back(Column);
                        }
                        break;
                    case HcValueBuffer:
                        Leaf = Ir.NewValue(HcValueBuffer);
                        Ir.Values[Leaf] = Ir.Values[Site.Leaves[0]];
                        Ir.Values[Leaf].Index = Id;
                        Ir.Values[Leaf].Reach = Instances;
                        break;
                    case HcValueInput:
                    {
                        UINT Points = First.Space == HC_SPACE_CONTROL_OUT ? Ir.OutputControlPoints : Ir.InputControlPoints;
                        BOOL Wraps = First.Vertex + Instances > Points;
                        UINT Index = Id;
                        UINT Base = First.Vertex;

                        if (Wraps)
                        {
                            UINT Sum = NewOp(HcIrIAdd, Id, Ir.Constant(First.Vertex));

                            /* A power of two count wraps with a mask */
                            if ((Points & (Points - 1)) == 0)
                                Index = NewOp(HcIrAnd, Sum, Ir.Constant(Points - 1));
                            else
                                Index = NewOp(HcIrURem, Sum, Ir.Constant(Points));
                            Base = 0;
                        }
                        Leaf = Ir.NewValue(HcValueInput);
                        Ir.Values[Leaf] = Ir.Values[Site.Leaves[0]];
                        Ir.Values[Leaf].Vertex = Base;
                        Ir.Values[Leaf].Index = Index;
                        break;
                    }
                    default:
                        break;
                }

                if (Site.Inst == HC_NONE)
                    Override[Site.Leaves[0]] = Leaf;
                else
                    Ir.Insts[InstMap[Site.Inst]].Args[Site.Arg] = Leaf;
            }

            Ir.Blocks[Phase.Block].Nodes.insert(Ir.Blocks[Phase.Block].Nodes.begin(), Prefix.begin(), Prefix.end());
            Prefix.clear();

            HC_IR_OUTPUT Write = Ir.PatchWrites[Outputs[Members[0]].Write];

            Write.Value = Map(Write.Value);
            Write.Index = Id;
            Write.Count = Instances;
            Phase.Writes.push_back((UINT)Writes.size());
            Writes.push_back(Write);
            LastInstanced = (UINT)Phases.size();
        }
        else
        {
            for (UINT Member : Members)
            {
                HC_IR_OUTPUT Write = Ir.PatchWrites[Outputs[Member].Write];

                Write.Value = Map(Write.Value);
                Phase.Writes.push_back((UINT)Writes.size());
                Writes.push_back(Write);
            }
        }

        {
            std::vector<std::map<std::vector<UINT>, UINT>> Scopes;

            Reorder(Phase.Block);
            Identities(Phase.Block);
            Deduplicate(Phase.Block, Scopes);
        }
        FollowBindings(Bindings);
        Phases.push_back(Phase);
    }

    /* The phase after the last instanced one leaves its literals in the table, at row zero */
    for (UINT Index = LastInstanced == HC_NONE || Columns.empty() ? (UINT)Phases.size() : LastInstanced + 1; Index < Phases.size();
         Index++)
    {
        std::vector<UINT> Found;
        std::set<UINT> Seen;

        for (UINT Write : Phases[Index].Writes)
            Literals(Writes[Write].Value, HcIrMov, Seen, Found);
        if (Found.empty())
            continue;

        std::vector<HC_INSTANCE_COLUMN> Strays;
        for (UINT Bits : Found)
        {
            BOOL Present = FALSE;

            for (const HC_INSTANCE_COLUMN& Column : Columns)
            {
                if (!Column.Rows.empty() && Column.Rows[0] == Bits)
                    Present = TRUE;
            }
            for (const HC_INSTANCE_COLUMN& Column : Strays)
            {
                if (Column.Rows[0] == Bits)
                    Present = TRUE;
            }
            if (!Present)
            {
                HC_INSTANCE_COLUMN Column;

                Column.Rows.push_back(Bits);
                Column.Stray = TRUE;
                Strays.push_back(Column);
            }
        }
        Columns.insert(Columns.begin(), Strays.begin(), Strays.end());
        break;
    }

    /* Strays first, then the instanced columns, the latest made leftmost */
    if (!Columns.empty())
    {
        std::vector<HC_INSTANCE_COLUMN> Sorted;
        UINT Rows = 0;

        for (const HC_INSTANCE_COLUMN& Column : Columns)
        {
            if (Column.Stray)
                Sorted.push_back(Column);
        }
        for (size_t Index = Columns.size(); Index > 0; Index -= 1)
        {
            if (!Columns[Index - 1].Stray)
                Sorted.push_back(Columns[Index - 1]);
        }
        if (Sorted.size() > 4 || !Ir.ImmediateConstants.empty())
        {
            StripReads();
            return;
        }
        for (const HC_INSTANCE_COLUMN& Column : Sorted)
            Rows = std::max<UINT>(Rows, (UINT)Column.Rows.size());
        Ir.ImmediateConstants.assign(Rows * 4, 0);
        for (UINT Column = 0; Column < Sorted.size(); Column++)
        {
            for (UINT Row = 0; Row < Sorted[Column].Rows.size(); Row++)
                Ir.ImmediateConstants[Row * 4 + Column] = Sorted[Column].Rows[Row];
            if (Sorted[Column].Value != HC_NONE)
                Ir.Values[Sorted[Column].Value].Offset = Column;
        }
    }

    StripReads();
    Ir.PatchWrites = Writes;
    Ir.Phases = Phases;
    Ir.Blocks[Ir.PatchEntry].Nodes.clear();
}

VOID
HcSplitPatchPhases(
    _Inout_ HcIr& Ir)
{
    HcPhaseSplitter Splitter(Ir);

    Splitter.Run();
}

VOID
HcSchedulePatchPhases(
    _Inout_ HcIr& Ir)
{
    HcPhaseSplitter Splitter(Ir);

    for (const HC_IR_PHASE& Phase : Ir.Phases)
    {
        if (Phase.Instances > 1 && !Phase.Writes.empty())
            Splitter.Schedule(Phase.Block, Ir.PatchWrites[Phase.Writes[0]].Index);
    }
}
