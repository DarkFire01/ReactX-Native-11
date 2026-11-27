/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Topologies and topology nodes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

/* Links between nodes change under one lock, so connecting two nodes never takes two locks */
static SRWLOCK RxMfLinkLock = SRWLOCK_INIT;

static LONG64 RxMfNextTopologyId;
static LONG64 RxMfNextNodeId;

/* Lets a node recognize the nodes it can link to */
static const IID IID_RxTopologyNode =
    { 0x3d0f6f1a, 0x92c4, 0x4f0b, { 0x8a, 0x6e, 0x27, 0x51, 0x90, 0xc3, 0x44, 0xd8 } };

/* Nodes unlinked under the link lock, released once the lock is dropped */
class RxNodeReleases
{
public:
    RxNodeReleases() = default;
    RxNodeReleases(const RxNodeReleases&) = delete;
    RxNodeReleases& operator=(const RxNodeReleases&) = delete;

    ~RxNodeReleases()
    {
        for (IUnknown* Node : Nodes)
            Node->Release();
    }

    VOID
    Add(
        _In_ IUnknown* Node)
    {
        Nodes.push_back(Node);
    }

private:
    std::vector<IUnknown*> Nodes;
};

class RxTopologyNode final : public RxMfAttributes<IMFTopologyNode>
{
public:
    RxTopologyNode(
        _In_ MF_TOPOLOGY_TYPE NodeType) : Kind(NodeType)
    {
        if (RxMfNextNodeId == 0)
            InterlockedCompareExchange64(&RxMfNextNodeId, (LONG64)GetCurrentProcessId() << 32, 0);
        Id = (TOPOID)InterlockedIncrement64(&RxMfNextNodeId);
        MfModuleLock();
    }

    ~RxTopologyNode()
    {
        RxNodeReleases Later;

        AcquireSRWLockExclusive(&RxMfLinkLock);
        UnlinkAll(Later);
        ReleaseSRWLockExclusive(&RxMfLinkLock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return InitializeAttributes(0);
    }

    /* AddRef for a weak holder; fails once the last reference is gone */
    BOOLEAN
    TryAddRef(VOID)
    {
        LONG Count = RefCount;

        while (Count != 0)
        {
            LONG Seen = InterlockedCompareExchange(&RefCount, Count + 1, Count);

            if (Seen == Count)
                return TRUE;
            Count = Seen;
        }
        return FALSE;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_RxTopologyNode)
        {
            *Object = this;
            AddRef();
            return S_OK;
        }
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAttributes) || Riid == __uuidof(IMFTopologyNode))
        {
            *Object = static_cast<IMFTopologyNode*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    SetObject(
        _In_opt_ IUnknown* NewObject) override
    {
        AcquireSRWLockExclusive(&RxMfLinkLock);
        NodeObject = RxComPtr<IUnknown>(NewObject);
        ReleaseSRWLockExclusive(&RxMfLinkLock);
        return S_OK;
    }

    STDMETHODIMP
    GetObject(
        _Outptr_ IUnknown** Result) override
    {
        if (Result == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&RxMfLinkLock);
        *Result = NodeObject.Copy();
        ReleaseSRWLockShared(&RxMfLinkLock);
        return *Result != nullptr ? S_OK : E_FAIL;
    }

    STDMETHODIMP
    GetNodeType(
        _Out_ MF_TOPOLOGY_TYPE* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Kind;
        return S_OK;
    }

    STDMETHODIMP
    GetTopoNodeID(
        _Out_ TOPOID* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Id;
        return S_OK;
    }

    STDMETHODIMP
    SetTopoNodeID(
        _In_ TOPOID NewId) override
    {
        Id = NewId;
        return S_OK;
    }

    STDMETHODIMP
    GetInputCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&RxMfLinkLock);
        *Count = (DWORD)Inputs.size();
        ReleaseSRWLockShared(&RxMfLinkLock);
        return S_OK;
    }

    STDMETHODIMP
    GetOutputCount(
        _Out_ DWORD* Count) override
    {
        if (Count == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&RxMfLinkLock);
        *Count = (DWORD)Outputs.size();
        ReleaseSRWLockShared(&RxMfLinkLock);
        return S_OK;
    }

    STDMETHODIMP
    ConnectOutput(
        _In_ DWORD Output,
        _In_opt_ IMFTopologyNode* Downstream,
        _In_ DWORD Input) override;

    STDMETHODIMP
    DisconnectOutput(
        _In_ DWORD Output) override
    {
        RxNodeReleases Later;
        HRESULT hr = S_OK;

        AcquireSRWLockExclusive(&RxMfLinkLock);
        if (Output >= Outputs.size())
            hr = E_INVALIDARG;
        else if (Outputs[Output].Peer == nullptr)
            hr = MF_E_NOT_FOUND;
        else
            UnlinkOutput(Output, Later);
        ReleaseSRWLockExclusive(&RxMfLinkLock);
        return hr;
    }

    STDMETHODIMP
    GetInput(
        _In_ DWORD Input,
        _Outptr_ IMFTopologyNode** Upstream,
        _Out_ DWORD* UpstreamOutput) override
    {
        HRESULT hr = S_OK;

        if (Upstream == nullptr || UpstreamOutput == nullptr)
            return E_POINTER;
        *Upstream = nullptr;
        *UpstreamOutput = 0;

        AcquireSRWLockShared(&RxMfLinkLock);
        if (Input >= Inputs.size())
        {
            hr = E_INVALIDARG;
        }
        else if (Inputs[Input].Peer == nullptr || !Inputs[Input].Peer->TryAddRef())
        {
            hr = MF_E_NOT_FOUND;
        }
        else
        {
            *Upstream = Inputs[Input].Peer;
            *UpstreamOutput = Inputs[Input].PeerIndex;
        }
        ReleaseSRWLockShared(&RxMfLinkLock);
        return hr;
    }

    STDMETHODIMP
    GetOutput(
        _In_ DWORD Output,
        _Outptr_ IMFTopologyNode** Downstream,
        _Out_ DWORD* DownstreamInput) override
    {
        HRESULT hr = S_OK;

        if (Downstream == nullptr || DownstreamInput == nullptr)
            return E_POINTER;
        *Downstream = nullptr;
        *DownstreamInput = 0;

        AcquireSRWLockShared(&RxMfLinkLock);
        if (Output >= Outputs.size())
        {
            hr = E_INVALIDARG;
        }
        else if (Outputs[Output].Peer == nullptr)
        {
            hr = MF_E_NOT_FOUND;
        }
        else
        {
            Outputs[Output].Peer->AddRef();
            *Downstream = Outputs[Output].Peer;
            *DownstreamInput = Outputs[Output].PeerIndex;
        }
        ReleaseSRWLockShared(&RxMfLinkLock);
        return hr;
    }

    STDMETHODIMP
    SetOutputPrefType(
        _In_ DWORD Output,
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    GetOutputPrefType(
        _In_ DWORD Output,
        _Outptr_ IMFMediaType** Type) override
    {
        if (Type == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&RxMfLinkLock);
        *Type = Output < Outputs.size() ? Outputs[Output].Preferred.Copy() : nullptr;
        ReleaseSRWLockShared(&RxMfLinkLock);
        return *Type != nullptr ? S_OK : E_FAIL;
    }

    STDMETHODIMP
    SetInputPrefType(
        _In_ DWORD Input,
        _In_ IMFMediaType* Type) override;

    STDMETHODIMP
    GetInputPrefType(
        _In_ DWORD Input,
        _Outptr_ IMFMediaType** Type) override
    {
        if (Type == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&RxMfLinkLock);
        *Type = Input < Inputs.size() ? Inputs[Input].Preferred.Copy() : nullptr;
        ReleaseSRWLockShared(&RxMfLinkLock);
        return *Type != nullptr ? S_OK : E_FAIL;
    }

    STDMETHODIMP
    CloneFrom(
        _In_ IMFTopologyNode* Source) override;

    /* Drops every link this node takes part in; the link lock must be held */
    VOID
    UnlinkAll(
        _Inout_ RxNodeReleases& Later)
    {
        SIZE_T Index;

        for (Index = 0; Index < Outputs.size(); Index++)
        {
            if (Outputs[Index].Peer != nullptr)
                UnlinkOutput((DWORD)Index, Later);
        }
        for (Index = 0; Index < Inputs.size(); Index++)
        {
            RxTopologyNode* Peer = Inputs[Index].Peer;

            if (Peer != nullptr)
                Peer->UnlinkOutput(Inputs[Index].PeerIndex, Later);
        }
    }

    /* Drops one output link; the link lock must be held */
    VOID
    UnlinkOutput(
        _In_ DWORD Output,
        _Inout_ RxNodeReleases& Later)
    {
        RxTopologyNode* Peer = Outputs[Output].Peer;
        DWORD PeerIndex = Outputs[Output].PeerIndex;

        Outputs[Output].Peer = nullptr;
        if (PeerIndex < Peer->Inputs.size() && Peer->Inputs[PeerIndex].Peer == this)
            Peer->Inputs[PeerIndex].Peer = nullptr;
        Later.Add(static_cast<IMFTopologyNode*>(Peer));
    }

private:
    struct OutputLink
    {
        RxTopologyNode* Peer = nullptr;
        DWORD PeerIndex = 0;
        RxComPtr<IMFMediaType> Preferred;
    };

    /* An upstream node does not hold its downstream peer alive, the downstream side holds no reference */
    struct InputLink
    {
        RxTopologyNode* Peer = nullptr;
        DWORD PeerIndex = 0;
        RxComPtr<IMFMediaType> Preferred;
    };

    LONG RefCount = 1;
    MF_TOPOLOGY_TYPE Kind;
    TOPOID Id;
    RxComPtr<IUnknown> NodeObject;
    std::vector<OutputLink> Outputs;
    std::vector<InputLink> Inputs;
};

_Ret_maybenull_
RxTopologyNode*
RxMfFindNode(
    _In_ IMFTopologyNode* Node)
{
    RxTopologyNode* Ours = nullptr;

    if (Node == nullptr || FAILED(Node->QueryInterface(IID_RxTopologyNode, reinterpret_cast<void**>(&Ours))))
        return nullptr;
    Ours->Release();
    return Ours;
}

STDMETHODIMP
RxTopologyNode::ConnectOutput(
    _In_ DWORD Output,
    _In_opt_ IMFTopologyNode* Downstream,
    _In_ DWORD Input)
{
    RxNodeReleases Later;
    RxTopologyNode* Peer;

    /* Connecting to nothing drops the link, as Windows does */
    if (Downstream == nullptr)
    {
        AcquireSRWLockExclusive(&RxMfLinkLock);
        if (Output < Outputs.size() && Outputs[Output].Peer != nullptr)
            UnlinkOutput(Output, Later);
        ReleaseSRWLockExclusive(&RxMfLinkLock);
        return S_OK;
    }

    Peer = RxMfFindNode(Downstream);
    if (Peer == nullptr)
        return E_INVALIDARG;
    if (Kind == MF_TOPOLOGY_OUTPUT_NODE || Peer->Kind == MF_TOPOLOGY_SOURCESTREAM_NODE)
        return E_FAIL;
    if (Peer->Kind == MF_TOPOLOGY_TEE_NODE && Input != 0)
        return MF_E_INVALIDTYPE;

    AcquireSRWLockExclusive(&RxMfLinkLock);
    if (Output < Outputs.size() && Outputs[Output].Peer != nullptr)
        UnlinkOutput(Output, Later);
    if (Input < Peer->Inputs.size() && Peer->Inputs[Input].Peer != nullptr)
    {
        RxTopologyNode* Previous = Peer->Inputs[Input].Peer;

        Previous->UnlinkOutput(Peer->Inputs[Input].PeerIndex, Later);
    }

    if (Output >= Outputs.size())
        Outputs.resize(Output + 1);
    if (Input >= Peer->Inputs.size())
        Peer->Inputs.resize(Input + 1);

    Peer->AddRef();
    Outputs[Output].Peer = Peer;
    Outputs[Output].PeerIndex = Input;
    Peer->Inputs[Input].Peer = this;
    Peer->Inputs[Input].PeerIndex = Output;
    ReleaseSRWLockExclusive(&RxMfLinkLock);
    return S_OK;
}

STDMETHODIMP
RxTopologyNode::SetOutputPrefType(
    _In_ DWORD Output,
    _In_ IMFMediaType* Type)
{
    if (Kind == MF_TOPOLOGY_OUTPUT_NODE)
        return E_NOTIMPL;

    AcquireSRWLockExclusive(&RxMfLinkLock);
    if (Output >= Outputs.size())
        Outputs.resize(Output + 1);
    Outputs[Output].Preferred = RxComPtr<IMFMediaType>(Type);
    ReleaseSRWLockExclusive(&RxMfLinkLock);
    return S_OK;
}

STDMETHODIMP
RxTopologyNode::SetInputPrefType(
    _In_ DWORD Input,
    _In_ IMFMediaType* Type)
{
    if (Kind == MF_TOPOLOGY_SOURCESTREAM_NODE)
        return E_NOTIMPL;
    if (Kind == MF_TOPOLOGY_TEE_NODE && Input != 0)
        return MF_E_INVALIDTYPE;

    AcquireSRWLockExclusive(&RxMfLinkLock);
    if (Input >= Inputs.size())
        Inputs.resize(Input + 1);
    Inputs[Input].Preferred = RxComPtr<IMFMediaType>(Type);
    ReleaseSRWLockExclusive(&RxMfLinkLock);
    return S_OK;
}

STDMETHODIMP
RxTopologyNode::CloneFrom(
    _In_ IMFTopologyNode* Source)
{
    RxTopologyNode* Other;
    HRESULT hr;
    SIZE_T Index;

    Other = RxMfFindNode(Source);
    if (Other == nullptr)
        return E_INVALIDARG;
    if (Other == this)
        return S_OK;
    if (Other->Kind != Kind)
        return MF_E_INVALIDREQUEST;

    RxNodeReleases Later;

    Attributes->DeleteAllItems();
    hr = Other->Attributes->CopyAllItems(Attributes.Get());
    if (FAILED(hr))
        return hr;

    /* Clones keep the sizes and preferred types of the original but none of its links */
    AcquireSRWLockExclusive(&RxMfLinkLock);
    UnlinkAll(Later);
    Id = Other->Id;
    NodeObject = Other->NodeObject;
    Outputs.clear();
    Inputs.clear();
    Outputs.resize(Other->Outputs.size());
    Inputs.resize(Other->Inputs.size());
    for (Index = 0; Index < Outputs.size(); Index++)
        Outputs[Index].Preferred = Other->Outputs[Index].Preferred;
    for (Index = 0; Index < Inputs.size(); Index++)
        Inputs[Index].Preferred = Other->Inputs[Index].Preferred;
    ReleaseSRWLockExclusive(&RxMfLinkLock);
    return S_OK;
}

static
HRESULT
RxMfCreateNode(
    _In_ MF_TOPOLOGY_TYPE Type,
    _Outptr_ IMFTopologyNode** Node)
{
    RxTopologyNode* Created;
    HRESULT hr;

    Created = new (std::nothrow) RxTopologyNode(Type);
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Node = Created;
    return S_OK;
}

class RxTopology final : public RxMfAttributes<IMFTopology>
{
public:
    RxTopology()
    {
        Id = (TOPOID)InterlockedIncrement64(&RxMfNextTopologyId);
        InitializeCriticalSection(&Lock);
        MfModuleLock();
    }

    ~RxTopology()
    {
        DeleteCriticalSection(&Lock);
        MfModuleUnlock();
    }

    HRESULT
    Initialize(VOID)
    {
        return InitializeAttributes(0);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAttributes) || Riid == __uuidof(IMFTopology))
        {
            *Object = static_cast<IMFTopology*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    GetTopologyID(
        _Out_ TOPOID* Result) override
    {
        if (Result == nullptr)
            return E_POINTER;
        *Result = Id;
        return S_OK;
    }

    STDMETHODIMP
    AddNode(
        _In_ IMFTopologyNode* Node) override
    {
        RxMfLock Guard(&Lock);

        if (Node == nullptr)
            return E_POINTER;
        if (RxMfFindNode(Node) == nullptr)
            return E_INVALIDARG;
        if (Find(Node) != MAXSIZE_T)
            return E_INVALIDARG;
        Nodes.emplace_back(Node);
        return S_OK;
    }

    STDMETHODIMP
    RemoveNode(
        _In_ IMFTopologyNode* Node) override
    {
        RxTopologyNode* Ours;
        SIZE_T Index;

        {
            RxMfLock Guard(&Lock);

            Index = Find(Node);
            if (Index == MAXSIZE_T)
                return E_INVALIDARG;
            Nodes.erase(Nodes.begin() + Index);
        }

        RxNodeReleases Later;

        Ours = RxMfFindNode(Node);
        AcquireSRWLockExclusive(&RxMfLinkLock);
        Ours->UnlinkAll(Later);
        ReleaseSRWLockExclusive(&RxMfLinkLock);
        return S_OK;
    }

    STDMETHODIMP
    GetNodeCount(
        _Out_ WORD* Count) override
    {
        RxMfLock Guard(&Lock);

        if (Count == nullptr)
            return E_POINTER;
        *Count = (WORD)Nodes.size();
        return S_OK;
    }

    STDMETHODIMP
    GetNode(
        _In_ WORD Index,
        _Outptr_ IMFTopologyNode** Node) override
    {
        RxMfLock Guard(&Lock);

        if (Node == nullptr)
            return E_POINTER;
        *Node = nullptr;
        if (Index >= Nodes.size())
            return MF_E_INVALIDINDEX;
        *Node = Nodes[Index].Copy();
        return S_OK;
    }

    STDMETHODIMP
    Clear(VOID) override
    {
        std::vector<RxComPtr<IMFTopologyNode>> Removed;

        {
            RxMfLock Guard(&Lock);

            Removed.swap(Nodes);
        }
        return S_OK;
    }

    STDMETHODIMP
    CloneFrom(
        _In_ IMFTopology* Source) override;

    STDMETHODIMP
    GetNodeByID(
        _In_ TOPOID NodeId,
        _Outptr_ IMFTopologyNode** Node) override
    {
        RxMfLock Guard(&Lock);
        TOPOID Current;

        if (Node == nullptr)
            return E_POINTER;
        *Node = nullptr;
        for (const RxComPtr<IMFTopologyNode>& Entry : Nodes)
        {
            if (SUCCEEDED(Entry->GetTopoNodeID(&Current)) && Current == NodeId)
            {
                *Node = Entry.Copy();
                return S_OK;
            }
        }
        return MF_E_NOT_FOUND;
    }

    STDMETHODIMP
    GetSourceNodeCollection(
        _Outptr_ IMFCollection** Collection) override
    {
        return Collect(MF_TOPOLOGY_SOURCESTREAM_NODE, Collection);
    }

    STDMETHODIMP
    GetOutputNodeCollection(
        _Outptr_ IMFCollection** Collection) override
    {
        return Collect(MF_TOPOLOGY_OUTPUT_NODE, Collection);
    }

private:
    SIZE_T
    Find(
        _In_ IMFTopologyNode* Node)
    {
        SIZE_T Index;

        for (Index = 0; Index < Nodes.size(); Index++)
        {
            if (Nodes[Index].Get() == Node)
                return Index;
        }
        return MAXSIZE_T;
    }

    HRESULT
    Collect(
        _In_ MF_TOPOLOGY_TYPE Wanted,
        _Outptr_ IMFCollection** Collection)
    {
        RxComPtr<IMFCollection> Result;
        MF_TOPOLOGY_TYPE Type;
        HRESULT hr;

        if (Collection == nullptr)
            return E_POINTER;
        *Collection = nullptr;

        hr = MFCreateCollection(Result.Put());
        if (FAILED(hr))
            return hr;

        RxMfLock Guard(&Lock);
        for (const RxComPtr<IMFTopologyNode>& Entry : Nodes)
        {
            if (SUCCEEDED(Entry->GetNodeType(&Type)) && Type == Wanted)
            {
                hr = Result->AddElement(Entry.Get());
                if (FAILED(hr))
                    return hr;
            }
        }
        *Collection = Result.Copy();
        return S_OK;
    }

    LONG RefCount = 1;
    TOPOID Id;
    CRITICAL_SECTION Lock;
    std::vector<RxComPtr<IMFTopologyNode>> Nodes;
};

STDMETHODIMP
RxTopology::CloneFrom(
    _In_ IMFTopology* Source)
{
    std::vector<RxComPtr<IMFTopologyNode>> Originals;
    std::vector<RxComPtr<IMFTopologyNode>> Clones;
    RxComPtr<IMFTopologyNode> Original;
    MF_TOPOLOGY_TYPE Type = MF_TOPOLOGY_OUTPUT_NODE;
    HRESULT hr;
    WORD Count = 0;
    WORD Index;
    SIZE_T Peer;
    DWORD Outputs;
    DWORD Output;

    if (Source == nullptr)
        return E_POINTER;

    hr = Source->GetNodeCount(&Count);
    if (FAILED(hr))
        return hr;
    for (Index = 0; Index < Count; Index++)
    {
        RxComPtr<IMFTopologyNode> Clone;

        hr = Source->GetNode(Index, Original.Put());
        if (SUCCEEDED(hr))
            hr = Original->GetNodeType(&Type);
        if (SUCCEEDED(hr))
            hr = RxMfCreateNode(Type, Clone.Put());
        if (SUCCEEDED(hr))
            hr = Clone->CloneFrom(Original.Get());
        if (FAILED(hr))
            return hr;
        Originals.push_back(Original);
        Clones.push_back(Clone);
    }

    /* Recreate the links between the clones */
    for (Index = 0; Index < Count; Index++)
    {
        Outputs = 0;
        Originals[Index]->GetOutputCount(&Outputs);
        for (Output = 0; Output < Outputs; Output++)
        {
            RxComPtr<IMFTopologyNode> Downstream;
            DWORD Input;

            if (FAILED(Originals[Index]->GetOutput(Output, Downstream.Put(), &Input)))
                continue;
            for (Peer = 0; Peer < Originals.size(); Peer++)
            {
                if (Originals[Peer].Get() == Downstream.Get())
                {
                    Clones[Index]->ConnectOutput(Output, Clones[Peer].Get(), Input);
                    break;
                }
            }
        }
    }

    Attributes->DeleteAllItems();
    hr = Source->CopyAllItems(Attributes.Get());
    if (FAILED(hr))
        return hr;
    Source->GetTopologyID(&Id);

    {
        RxMfLock Guard(&Lock);

        Nodes.swap(Clones);
    }
    return S_OK;
}

HRESULT
WINAPI
MFCreateTopology(
    _Outptr_ IMFTopology** Topology)
{
    RxTopology* Created;
    HRESULT hr;

    if (Topology == nullptr)
        return E_POINTER;
    *Topology = nullptr;

    Created = new (std::nothrow) RxTopology();
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Topology = Created;
    return S_OK;
}

HRESULT
WINAPI
MFCreateTopologyNode(
    _In_ MF_TOPOLOGY_TYPE NodeType,
    _Outptr_ IMFTopologyNode** Node)
{
    if (Node == nullptr)
        return E_POINTER;
    *Node = nullptr;
    if ((ULONG)NodeType > MF_TOPOLOGY_TEE_NODE)
        return E_INVALIDARG;
    return RxMfCreateNode(NodeType, Node);
}

HRESULT
RxMfGetOutputStreamSink(
    _In_ IMFTopologyNode* Node,
    _COM_Outptr_ IMFStreamSink** StreamSink)
{
    RxComPtr<IUnknown> Object;
    HRESULT hr;

    *StreamSink = nullptr;
    hr = Node->GetObject(Object.Put());
    if (FAILED(hr))
        return hr;
    hr = Object->QueryInterface(IID_PPV_ARGS(StreamSink));
    return SUCCEEDED(hr) ? S_OK : E_FAIL;
}

/* Current type of an input or output of a node, following tees to the stream they pass on */
HRESULT
WINAPI
MFGetTopoNodeCurrentType(
    _In_ IMFTopologyNode* Node,
    _In_ DWORD StreamIndex,
    _In_ BOOL Output,
    _Outptr_ IMFMediaType** Type)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFStreamSink> StreamSink;
    RxComPtr<IMFTopologyNode> Upstream;
    RxComPtr<IMFTransform> Transform;
    RxComPtr<IUnknown> Object;
    MF_TOPOLOGY_TYPE NodeType;
    DWORD UpstreamOutput;
    HRESULT hr;

    if (Node == nullptr || Type == nullptr)
        return E_POINTER;
    *Type = nullptr;

    hr = Node->GetNodeType(&NodeType);
    if (FAILED(hr))
        return hr;

    switch (NodeType)
    {
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            if (!Output || StreamIndex != 0)
                return E_INVALIDARG;
            hr = Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(Descriptor.Put()));
            if (SUCCEEDED(hr))
                hr = Descriptor->GetMediaTypeHandler(Handler.Put());
            if (SUCCEEDED(hr))
                hr = Handler->GetCurrentMediaType(Type);
            return hr;

        case MF_TOPOLOGY_OUTPUT_NODE:
            if (Output || StreamIndex != 0)
                return E_INVALIDARG;
            hr = RxMfGetOutputStreamSink(Node, StreamSink.Put());
            if (SUCCEEDED(hr))
                hr = StreamSink->GetMediaTypeHandler(Handler.Put());
            if (SUCCEEDED(hr))
                hr = Handler->GetCurrentMediaType(Type);
            return hr;

        case MF_TOPOLOGY_TRANSFORM_NODE:
            hr = Node->GetObject(Object.Put());
            if (SUCCEEDED(hr) && FAILED(Object->QueryInterface(IID_PPV_ARGS(Transform.Put()))))
                hr = E_FAIL;
            if (FAILED(hr))
                return hr;
            return Output ? Transform->GetOutputCurrentType(StreamIndex, Type)
                          : Transform->GetInputCurrentType(StreamIndex, Type);

        case MF_TOPOLOGY_TEE_NODE:
            hr = Node->GetInput(0, Upstream.Put(), &UpstreamOutput);
            if (FAILED(hr))
                return hr;
            return MFGetTopoNodeCurrentType(Upstream.Get(), UpstreamOutput, TRUE, Type);

        default:
            return E_UNEXPECTED;
    }
}
