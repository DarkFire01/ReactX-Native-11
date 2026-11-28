/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Texture buffer reads as loads from the buffer's t# resource
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "gen.hpp"

#include <map>

/* Where a value is read: a node of a block, or the end of a block for output writes */
struct HC_TB_USE
{
    UINT Block = HC_NONE;
    UINT Node = HC_NONE;
    UINT Site = HC_NONE;
};

/* Registers read with constant addresses: buffer, register and program body */
struct HC_TB_KEY
{
    UINT Buffer;
    UINT Register;
    UINT Root;

    bool operator<(_In_ const HC_TB_KEY& Other) const
    {
        if (Buffer != Other.Buffer)
            return Buffer < Other.Buffer;
        if (Register != Other.Register)
            return Register < Other.Register;
        return Root < Other.Root;
    }
};

struct HC_TB_GROUP
{
    std::vector<HC_TB_USE> Uses;
    /* Buffer values read through this register and the component each one is */
    std::vector<std::pair<UINT, UINT>> Values;
};

/* Computed address reads of one register in one block, merged into one load */
struct HC_TB_DYNAMIC
{
    UINT Buffer = 0;
    UINT Register = 0;
    UINT Index = HC_NONE;
    UINT Block = HC_NONE;
    UINT FirstNode = HC_NONE;
    std::vector<UINT> Insts;
};

class HcTextureBuffers
{
public:
    HcTextureBuffers(
        _Inout_ HcProgram& Program,
        _Inout_ HcIr& Ir) :
        Program(Program), Ir(Ir)
    {
    }

    BOOL Run(_In_ const HC_TARGET& Target, _Inout_ HcDiagnostics& Diag);

private:
    VOID MapBlock(_In_ UINT Block, _In_ UINT Root);
    VOID NoteUse(_In_ UINT Value, _In_ UINT Block, _In_ UINT Node, _In_ UINT Site);
    BOOL IsTextureBuffer(_In_ UINT Buffer) const;
    UINT ResourceFor(_In_ UINT Buffer);
    UINT NewLoad(_In_ UINT Resource, _In_ UINT Address, _In_ UINT Register, _In_ UINT Site);
    VOID Insert(_In_ UINT Block, _In_ UINT Before, _In_ UINT Node);
    UINT CommonBlock(_In_ const std::vector<HC_TB_USE>& Uses) const;
    BOOL Contains(_In_ UINT Outer, _In_ UINT Block) const;
    UINT FirstNodeFor(_In_ UINT Target, _In_ const std::vector<HC_TB_USE>& Uses) const;
    VOID Substitute(VOID);

    HcProgram& Program;
    HcIr& Ir;
    /* Owning block of every node and owning node of every nested block */
    std::vector<UINT> NodeBlock;
    std::vector<UINT> BlockParent;
    std::vector<UINT> BlockRoot;
    std::vector<UINT> InstNode;
    std::map<HC_TB_KEY, HC_TB_GROUP> Groups;
    std::vector<HC_TB_DYNAMIC> Dynamic;
    std::map<UINT, UINT> Resources;
    std::vector<UINT> Map;
};

BOOL
HcTextureBuffers::IsTextureBuffer(
    _In_ UINT Buffer) const
{
    return Buffer < Program.Buffers.size() && Program.Buffers[Buffer]->Texture;
}

VOID
HcTextureBuffers::MapBlock(
    _In_ UINT Block,
    _In_ UINT Root)
{
    if (Block == HC_NONE)
        return;

    BlockRoot[Block] = Root;
    for (UINT Node : Ir.Blocks[Block].Nodes)
    {
        const HC_IR_NODE& Entry = Ir.Nodes[Node];
        std::vector<UINT> Children;

        NodeBlock[Node] = Block;
        if (Entry.Kind == HcNodeInst && Entry.Inst < InstNode.size())
            InstNode[Entry.Inst] = Node;
        if (Entry.Kind == HcNodeIf)
            Children = { Entry.Then, Entry.Else };
        else if (Entry.Kind == HcNodeLoop)
            Children = { Entry.Body };
        else if (Entry.Kind == HcNodeCall)
            Children = Entry.Bodies;

        for (UINT Child : Children)
        {
            if (Child == HC_NONE)
                continue;
            BlockParent[Child] = Node;
            MapBlock(Child, Root);
        }
    }
}

VOID
HcTextureBuffers::NoteUse(
    _In_ UINT Value,
    _In_ UINT Block,
    _In_ UINT Node,
    _In_ UINT Site)
{
    HC_TB_USE Use;
    UINT Resolved;

    if (Value == HC_NONE || Value >= Ir.Values.size() || Block == HC_NONE)
        return;
    Resolved = Ir.Resolve(Value);
    const HC_IR_VALUE& Info = Ir.Values[Resolved];
    if (Info.Kind != HcValueBuffer || !IsTextureBuffer(Info.Element))
        return;

    Use.Block = Block;
    Use.Node = Node;
    Use.Site = Site;
    HC_TB_GROUP& Group = Groups[HC_TB_KEY{ Info.Element, Info.Offset / 16, BlockRoot[Block] }];
    Group.Uses.push_back(Use);
    Group.Values.push_back({ Resolved, (Info.Offset / 4) & 3 });
}

/* One t# binding per texture buffer, named like the buffer */
UINT
HcTextureBuffers::ResourceFor(
    _In_ UINT Buffer)
{
    auto Found = Resources.find(Buffer);
    HC_IR_RESOURCE Resource;

    if (Found != Resources.end())
        return Found->second;

    Resource.Name = Program.Buffers[Buffer]->Name;
    if (Program.Buffers[Buffer]->Template && Resource.Name.compare(0, 2, "$$") == 0)
        Resource.Name.erase(0, 2);
    Resource.Type = D3D_SIT_TBUFFER;
    Resource.Dimension = D3D_SRV_DIMENSION_BUFFER;
    Resource.ReturnType = D3D_RETURN_TYPE_MIXED;
    Resource.TextureBuffer = Buffer;
    Resource.Used = TRUE;
    Ir.Resources.push_back(Resource);
    Resources[Buffer] = (UINT)Ir.Resources.size() - 1;
    return (UINT)Ir.Resources.size() - 1;
}

UINT
HcTextureBuffers::NewLoad(
    _In_ UINT Resource,
    _In_ UINT Address,
    _In_ UINT Register,
    _In_ UINT Site)
{
    UINT Id = Ir.NewInst(HcIrLd, 4);
    UINT Node;

    /* Aux keeps the register the address starts at, for the variable reflection marks as used */
    Ir.Insts[Id].Resource = Resource;
    Ir.Insts[Id].Aux = Register;
    Ir.Insts[Id].ArgCount = 1;
    Ir.Insts[Id].ArgWidth[0] = 4;
    Ir.Insts[Id].Args.assign(4, Address);
    Ir.Insts[Id].Site = Site;
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        UINT Value = Ir.NewValue(HcValueInst);

        Ir.Values[Value].Inst = Id;
        Ir.Values[Value].Lane = Lane;
        Ir.Insts[Id].Result[Lane] = Value;
    }

    Node = Ir.NewNode(HcNodeInst);
    Ir.Nodes[Node].Inst = Id;
    Ir.Nodes[Node].Site = Site;
    return Node;
}

/* Puts Node before Before in Block, or at the end when Before is HC_NONE */
VOID
HcTextureBuffers::Insert(
    _In_ UINT Block,
    _In_ UINT Before,
    _In_ UINT Node)
{
    std::vector<UINT>& Nodes = Ir.Blocks[Block].Nodes;
    auto Where = Before == HC_NONE ? Nodes.end() : std::find(Nodes.begin(), Nodes.end(), Before);

    Nodes.insert(Where, Node);
    if (Node >= NodeBlock.size())
        NodeBlock.resize(Node + 1, HC_NONE);
    NodeBlock[Node] = Block;
}

/* Is Block Outer itself or nested somewhere inside it */
BOOL
HcTextureBuffers::Contains(
    _In_ UINT Outer,
    _In_ UINT Block) const
{
    while (Block != HC_NONE)
    {
        if (Block == Outer)
            return TRUE;
        if (BlockParent[Block] == HC_NONE)
            return FALSE;
        Block = NodeBlock[BlockParent[Block]];
    }
    return FALSE;
}

/* Innermost block holding every use, moved out of loops so the load runs once */
UINT
HcTextureBuffers::CommonBlock(
    _In_ const std::vector<HC_TB_USE>& Uses) const
{
    UINT Common = Uses[0].Block;
    UINT Walk;

    for (const HC_TB_USE& Use : Uses)
    {
        while (!Contains(Common, Use.Block))
            Common = NodeBlock[BlockParent[Common]];
    }

    Walk = Common;
    while (BlockParent[Walk] != HC_NONE)
    {
        UINT Owner = BlockParent[Walk];

        Walk = NodeBlock[Owner];
        if (Ir.Nodes[Owner].Kind == HcNodeLoop)
            Common = Walk;
    }
    return Common;
}

/* The first node of Target that is or holds a use; HC_NONE when only the end of Target reads it */
UINT
HcTextureBuffers::FirstNodeFor(
    _In_ UINT Target,
    _In_ const std::vector<HC_TB_USE>& Uses) const
{
    const std::vector<UINT>& Nodes = Ir.Blocks[Target].Nodes;
    size_t Best = Nodes.size();

    for (const HC_TB_USE& Use : Uses)
    {
        UINT Node = Use.Node;
        UINT Block = Use.Block;

        while (Block != Target)
        {
            Node = BlockParent[Block];
            Block = NodeBlock[Node];
        }
        if (Node == HC_NONE)
            continue;
        Best = std::min<size_t>(Best, std::find(Nodes.begin(), Nodes.end(), Node) - Nodes.begin());
    }
    return Best < Nodes.size() ? Nodes[Best] : HC_NONE;
}

/* Rewrites every reader of a replaced value */
VOID
HcTextureBuffers::Substitute(VOID)
{
    auto Fix = [&](UINT& Value) {
        if (Value == HC_NONE || Value >= Ir.Values.size())
            return;
        Value = Ir.Resolve(Value);
        if (Value < Map.size() && Map[Value] != HC_NONE)
            Value = Map[Value];
    };

    for (HC_IR_INST& Inst : Ir.Insts)
    {
        for (UINT& Arg : Inst.Args)
            Fix(Arg);
    }
    for (HC_IR_NODE& Node : Ir.Nodes)
    {
        Fix(Node.Condition);
        for (HC_IR_PHI& Phi : Node.Phis)
        {
            for (UINT& Input : Phi.Inputs)
                Fix(Input);
        }
        for (HC_IR_PHI& Phi : Node.ExitPhis)
        {
            for (UINT& Input : Phi.Inputs)
                Fix(Input);
        }
    }
    for (HC_IR_OUTPUT& Write : Ir.Writes)
        Fix(Write.Value);
    for (HC_IR_OUTPUT& Write : Ir.PatchWrites)
        Fix(Write.Value);
    for (HC_IR_BINDING& Binding : Ir.Bindings)
    {
        for (UINT& Value : Binding.Values)
            Fix(Value);
    }
    for (UINT Value = 0; Value < Map.size(); Value++)
    {
        if (Map[Value] != HC_NONE)
            Ir.Replaced[Value] = Map[Value];
    }
}

BOOL
HcTextureBuffers::Run(
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag)
{
    BOOL Any = FALSE;

    for (HC_BUFFER* Buffer : Program.Buffers)
        Any |= Buffer->Texture;
    if (!Any)
        return TRUE;

    NodeBlock.assign(Ir.Nodes.size(), HC_NONE);
    BlockParent.assign(Ir.Blocks.size(), HC_NONE);
    BlockRoot.assign(Ir.Blocks.size(), HC_NONE);
    InstNode.assign(Ir.Insts.size(), HC_NONE);
    MapBlock(Ir.Entry, Ir.Entry);
    MapBlock(Ir.PatchEntry, Ir.PatchEntry);

    /* Readers in program order */
    std::vector<UINT> Order;
    std::vector<std::pair<UINT, UINT>> Stack;
    auto Walk = [&](UINT Root) {
        Stack.push_back({ Root, 0 });
        while (!Stack.empty())
        {
            UINT Block = Stack.back().first;
            UINT Position = Stack.back().second++;

            if (Position >= Ir.Blocks[Block].Nodes.size())
            {
                Stack.pop_back();
                continue;
            }

            UINT Node = Ir.Blocks[Block].Nodes[Position];
            const HC_IR_NODE& Entry = Ir.Nodes[Node];
            std::vector<UINT> Children;

            Order.push_back(Node);
            if (Entry.Kind == HcNodeIf)
                Children = { Entry.Else, Entry.Then };
            else if (Entry.Kind == HcNodeLoop)
                Children = { Entry.Body };
            else if (Entry.Kind == HcNodeCall)
                Children.assign(Entry.Bodies.rbegin(), Entry.Bodies.rend());
            for (UINT Child : Children)
            {
                if (Child != HC_NONE)
                    Stack.push_back({ Child, 0 });
            }
        }
    };
    if (Ir.Entry != HC_NONE)
        Walk(Ir.Entry);
    if (Ir.PatchEntry != HC_NONE)
        Walk(Ir.PatchEntry);

    for (UINT Node : Order)
    {
        const HC_IR_NODE& Entry = Ir.Nodes[Node];
        UINT Block = NodeBlock[Node];

        NoteUse(Entry.Condition, Block, Node, Entry.Site);
        for (const HC_IR_PHI& Phi : Entry.Phis)
        {
            for (UINT Input : Phi.Inputs)
                NoteUse(Input, Block, Node, Entry.Site);
        }
        for (const HC_IR_PHI& Phi : Entry.ExitPhis)
        {
            for (UINT Input : Phi.Inputs)
                NoteUse(Input, Block, Node, Entry.Site);
        }
        if (Entry.Kind != HcNodeInst)
            continue;

        HC_IR_INST& Inst = Ir.Insts[Entry.Inst];
        if (Inst.Dead)
            continue;
        if (Inst.Op == HcIrLoadCb && IsTextureBuffer(Inst.Aux))
        {
            UINT Index = Ir.Resolve(Inst.Args[0]);
            HC_TB_DYNAMIC* Found = nullptr;

            for (HC_TB_DYNAMIC& Read : Dynamic)
            {
                if (Read.Buffer == Inst.Aux && Read.Register == Inst.Aux2 && Read.Index == Index && Read.Block == Block)
                    Found = &Read;
            }
            if (Found == nullptr)
            {
                Dynamic.emplace_back();
                Found = &Dynamic.back();
                Found->Buffer = Inst.Aux;
                Found->Register = Inst.Aux2;
                Found->Index = Index;
                Found->Block = Block;
                Found->FirstNode = Node;
            }
            Found->Insts.push_back(Entry.Inst);
            continue;
        }
        for (UINT Arg : Inst.Args)
            NoteUse(Arg, Block, Node, Inst.Site);
    }
    for (const HC_IR_OUTPUT& Write : Ir.Writes)
        NoteUse(Write.Value, Ir.Entry, HC_NONE, Ir.ReturnSite);
    for (const HC_IR_OUTPUT& Write : Ir.PatchWrites)
        NoteUse(Write.Value, Ir.PatchEntry, HC_NONE, Ir.ReturnSite);

    if (Groups.empty() && Dynamic.empty())
        return TRUE;

    /* Feature level 9 and shader model 2 and 3 have no buffer loads */
    if (Target.Level9 || Target.LegacyMajor != 0)
    {
        UINT Site = !Groups.empty() ? Groups.begin()->second.Uses[0].Site : Ir.Insts[Dynamic[0].Insts[0]].Site;
        const HC_LOCATION* Where = nullptr;
        std::string Profile = Target.Level9 ? HcFormat("%cs_4_0_level_9_%u", Target.Stage, Target.LegacyMinor)
                                            : HcFormat("%cs_%u_0", Target.Stage, Target.LegacyMajor);

        if (Site != HC_NONE && Site < Ir.Sites.size())
            Where = Ir.Sites[Site].Expression.File != nullptr ? &Ir.Sites[Site].Expression : &Ir.Sites[Site].Statement;
        Diag.Error(Where, 3546, "Reading from texture buffers is unsupported on %s", Profile.c_str());
        if (Target.LegacyMajor != 0)
            Ir.Failure = HC_E_COMPILE_FAILED;
        return FALSE;
    }

    Map.assign(Ir.Values.size(), HC_NONE);

    for (auto& Pair : Groups)
    {
        const HC_TB_GROUP& Group = Pair.second;
        UINT Common = CommonBlock(Group.Uses);
        UINT Before = FirstNodeFor(Common, Group.Uses);
        UINT Node = NewLoad(ResourceFor(Pair.first.Buffer), Ir.Constant(Pair.first.Register), Pair.first.Register, Group.Uses[0].Site);
        const HC_IR_INST& Load = Ir.Insts[Ir.Nodes[Node].Inst];

        Insert(Common, Before, Node);
        for (const auto& Read : Group.Values)
            Map[Read.first] = Load.Result[Read.second];
    }

    for (const HC_TB_DYNAMIC& Read : Dynamic)
    {
        UINT Site = Ir.Insts[Read.Insts[0]].Site;
        UINT Address = Read.Index;

        if (Read.Register != 0)
        {
            UINT Add = Ir.NewInst(HcIrIAdd, 1);
            UINT AddNode;

            Ir.Insts[Add].ArgCount = 2;
            Ir.Insts[Add].ArgWidth[0] = 1;
            Ir.Insts[Add].ArgWidth[1] = 1;
            Ir.Insts[Add].Args = { Read.Index, Ir.Constant(Read.Register) };
            Ir.Insts[Add].Site = Site;
            Address = Ir.NewValue(HcValueInst);
            Ir.Values[Address].Inst = Add;
            Ir.Insts[Add].Result[0] = Address;
            AddNode = Ir.NewNode(HcNodeInst);
            Ir.Nodes[AddNode].Inst = Add;
            Ir.Nodes[AddNode].Site = Site;
            Insert(Read.Block, Read.FirstNode, AddNode);
        }

        UINT Node = NewLoad(ResourceFor(Read.Buffer), Address, Read.Register, Site);
        const HC_IR_INST& Load = Ir.Insts[Ir.Nodes[Node].Inst];

        Insert(Read.Block, Read.FirstNode, Node);
        for (UINT Id : Read.Insts)
        {
            Map.resize(Ir.Values.size(), HC_NONE);
            Map[Ir.Insts[Id].Result[0]] = Load.Result[Ir.Insts[Id].Swizzle[0] & 3];
            Ir.Insts[Id].Dead = TRUE;
        }
    }

    Map.resize(Ir.Values.size(), HC_NONE);
    Substitute();
    return TRUE;
}

BOOL
HcLoadTextureBuffers(
    _Inout_ HcProgram& Program,
    _Inout_ HcIr& Ir,
    _In_ const HC_TARGET& Target,
    _Inout_ HcDiagnostics& Diag)
{
    HcTextureBuffers Pass(Program, Ir);

    return Pass.Run(Target, Diag);
}
