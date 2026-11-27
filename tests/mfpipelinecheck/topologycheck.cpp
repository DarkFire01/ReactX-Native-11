/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Topologies, nodes and the topology loader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <wmcodecdsp.h>
#include <stdio.h>

#include <algorithm>

/* Puts the connect method on the output node instead of the source node */
#define CHECK_METHOD_ON_OUTPUT 0x80000000

/* Splits the video branch with a tee that also feeds an RGB32 grabber */
#define CHECK_VIDEO_TEE 0x40000000

static const GUID CheckClsidMpeg4 = { 0x271c3902, 0x6095, 0x4c45, { 0xa2, 0x2f, 0x20, 0x09, 0x18, 0x16, 0xee, 0x9e } };

static
PCSTR
CheckNodeTypeName(
    _In_ MF_TOPOLOGY_TYPE Type)
{
    switch (Type)
    {
        case MF_TOPOLOGY_OUTPUT_NODE:
            return "output";
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            return "source";
        case MF_TOPOLOGY_TRANSFORM_NODE:
            return "transform";
        case MF_TOPOLOGY_TEE_NODE:
            return "tee";
        default:
            return "unknown";
    }
}

/* A grabber callback that only counts, for loader checks that never run the graph */
class CheckNullGrabber final : public IMFSampleGrabberSinkCallback
{
public:
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFClockStateSink) ||
            Riid == __uuidof(IMFSampleGrabberSinkCallback))
        {
            *Object = static_cast<IMFSampleGrabberSinkCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&References);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&References);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP OnClockStart(_In_ MFTIME, _In_ LONGLONG) override { return S_OK; }
    STDMETHODIMP OnClockStop(_In_ MFTIME) override { return S_OK; }
    STDMETHODIMP OnClockPause(_In_ MFTIME) override { return S_OK; }
    STDMETHODIMP OnClockRestart(_In_ MFTIME) override { return S_OK; }
    STDMETHODIMP OnClockSetRate(_In_ MFTIME, _In_ float) override { return S_OK; }
    STDMETHODIMP OnSetPresentationClock(_In_ IMFPresentationClock*) override { return S_OK; }

    STDMETHODIMP
    OnProcessSample(
        _In_ REFGUID MajorType,
        _In_ DWORD Flags,
        _In_ LONGLONG Time,
        _In_ LONGLONG Duration,
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ DWORD Size) override
    {
        return S_OK;
    }

    STDMETHODIMP OnShutdown(VOID) override { return S_OK; }

private:
    LONG References = 1;
};

static
VOID
CheckNodeBasics(VOID)
{
    ComPtr<IMFTopologyNode> Nodes[4];
    ComPtr<IMFTopologyNode> Clone;
    ComPtr<IMFTopologyNode> Peer;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFTopology> Second;
    ComPtr<IMFCollection> Collection;
    ComPtr<IMFMediaType> Type;
    ComPtr<IMFMediaType> Got;
    ComPtr<IUnknown> Object;
    MF_TOPOLOGY_TYPE NodeType;
    TOPOID Id = 0;
    TOPOID Id2 = 0;
    TOPOID NodeIds[4] = {};
    DWORD Count;
    DWORD Index;
    WORD Words;
    HRESULT hr;
    UINT32 Value;

    CheckPrint("[topology] api");
    hr = MFCreateTopology(nullptr);
    CheckPrint("  create null: %s", CheckHrName(hr).c_str());
    hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, nullptr);
    CheckPrint("  create node null: %s", CheckHrName(hr).c_str());
    hr = MFCreateTopologyNode((MF_TOPOLOGY_TYPE)7, &Peer);
    CheckPrint("  create node type 7: %s", CheckHrName(hr).c_str());
    Peer.Reset();

    if (!CheckResult("  create", MFCreateTopology(&Topology)))
        return;
    MFCreateTopology(&Second);
    Topology->GetTopologyID(&Id);
    Second->GetTopologyID(&Id2);
    CheckPrint("  ids nonzero %d, next is +1 %d", Id != 0, Id2 == Id + 1);
    hr = Topology->GetTopologyID(nullptr);
    CheckPrint("  id null: %s", CheckHrName(hr).c_str());
    Count = 0;
    Topology->GetCount(reinterpret_cast<UINT32*>(&Count));
    CheckPrint("  attributes: %lu", Count);

    for (Index = 0; Index < 4; Index++)
    {
        hr = MFCreateTopologyNode((MF_TOPOLOGY_TYPE)Index, &Nodes[Index]);
        Nodes[Index]->GetNodeType(&NodeType);
        Nodes[Index]->GetTopoNodeID(&NodeIds[Index]);
        Count = 0;
        Nodes[Index]->GetCount(reinterpret_cast<UINT32*>(&Count));
        CheckPrint("  node %lu: %s type %s attributes %lu", Index, CheckHrName(hr).c_str(), CheckNodeTypeName(NodeType),
                   Count);
    }
    CheckPrint("  node ids increase by 1: %d %d %d", NodeIds[1] == NodeIds[0] + 1, NodeIds[2] == NodeIds[1] + 1,
               NodeIds[3] == NodeIds[2] + 1);
    CheckPrint("  node id high word same as topology id high word: %d", (NodeIds[0] >> 32) == (Id >> 32));

    for (Index = 0; Index < 4; Index++)
    {
        DWORD Inputs = 99;
        DWORD Outputs = 99;

        Nodes[Index]->GetInputCount(&Inputs);
        Nodes[Index]->GetOutputCount(&Outputs);
        CheckPrint("  %s inputs %lu outputs %lu", CheckNodeTypeName((MF_TOPOLOGY_TYPE)Index), Inputs, Outputs);
    }

    hr = Topology->AddNode(nullptr);
    CheckPrint("  add null: %s", CheckHrName(hr).c_str());
    for (Index = 0; Index < 4; Index++)
    {
        hr = Topology->AddNode(Nodes[Index].Get());
        CheckPrint("  add %s: %s", CheckNodeTypeName((MF_TOPOLOGY_TYPE)Index), CheckHrName(hr).c_str());
    }
    hr = Topology->AddNode(Nodes[0].Get());
    CheckPrint("  add twice: %s", CheckHrName(hr).c_str());
    hr = Second->AddNode(Nodes[0].Get());
    CheckPrint("  add to second topology: %s", CheckHrName(hr).c_str());
    Second->Clear();

    Words = 0;
    Topology->GetNodeCount(&Words);
    CheckPrint("  node count %u", Words);
    hr = Topology->GetNode(4, &Peer);
    CheckPrint("  get node 4: %s", CheckHrName(hr).c_str());
    hr = Topology->GetNode(2, &Peer);
    CheckPrint("  get node 2: %s same %d", CheckHrName(hr).c_str(), Peer.Get() == Nodes[2].Get());
    Peer.Reset();
    hr = Topology->GetNodeByID(NodeIds[3], &Peer);
    CheckPrint("  by id: %s same %d", CheckHrName(hr).c_str(), Peer.Get() == Nodes[3].Get());
    Peer.Reset();
    hr = Topology->GetNodeByID(12345, &Peer);
    CheckPrint("  by bad id: %s", CheckHrName(hr).c_str());

    /* Node id changes and collisions */
    hr = Nodes[3]->SetTopoNodeID(NodeIds[2]);
    CheckPrint("  set duplicate id: %s", CheckHrName(hr).c_str());
    Nodes[3]->SetTopoNodeID(NodeIds[3]);

    /* Connections: source 1 to transform 2 to tee 3 to output 0 */
    hr = Nodes[1]->ConnectOutput(0, Nodes[2].Get(), 0);
    CheckPrint("  connect source to transform: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->ConnectOutput(0, Nodes[3].Get(), 0);
    CheckPrint("  connect transform to tee: %s", CheckHrName(hr).c_str());
    hr = Nodes[3]->ConnectOutput(0, Nodes[0].Get(), 0);
    CheckPrint("  connect tee to output: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->ConnectOutput(0, Nodes[1].Get(), 0);
    CheckPrint("  connect output to source: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->ConnectOutput(0, nullptr, 0);
    CheckPrint("  connect to null: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->ConnectOutput(3, Nodes[0].Get(), 2);
    CheckPrint("  connect transform output 3 to output input 2: %s", CheckHrName(hr).c_str());

    for (Index = 0; Index < 4; Index++)
    {
        DWORD Inputs = 99;
        DWORD Outputs = 99;

        Nodes[Index]->GetInputCount(&Inputs);
        Nodes[Index]->GetOutputCount(&Outputs);
        CheckPrint("  after connect %s inputs %lu outputs %lu", CheckNodeTypeName((MF_TOPOLOGY_TYPE)Index), Inputs,
                   Outputs);
    }

    Count = 99;
    hr = Nodes[2]->GetOutput(0, &Peer, &Count);
    CheckPrint("  transform output 0: %s peer tee %d index %lu", CheckHrName(hr).c_str(), Peer.Get() == Nodes[3].Get(),
               Count);
    Peer.Reset();
    hr = Nodes[2]->GetOutput(1, &Peer, &Count);
    CheckPrint("  transform output 1: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->GetOutput(9, &Peer, &Count);
    CheckPrint("  transform output 9: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->GetInput(1, &Peer, &Count);
    CheckPrint("  output input 1: %s", CheckHrName(hr).c_str());
    Peer.Reset();
    hr = Nodes[0]->GetInput(0, &Peer, &Count);
    CheckPrint("  output input 0: %s peer tee %d index %lu", CheckHrName(hr).c_str(), Peer.Get() == Nodes[3].Get(),
               Count);
    Peer.Reset();

    /* Reconnecting an input replaces the old upstream link */
    hr = Nodes[1]->ConnectOutput(0, Nodes[0].Get(), 0);
    CheckPrint("  reconnect source to output: %s", CheckHrName(hr).c_str());
    Count = 99;
    hr = Nodes[2]->GetInput(0, &Peer, &Count);
    CheckPrint("  transform input after: %s", CheckHrName(hr).c_str());
    Peer.Reset();
    hr = Nodes[3]->GetOutput(0, &Peer, &Count);
    CheckPrint("  tee output after: %s", CheckHrName(hr).c_str());
    Peer.Reset();
    hr = Nodes[1]->DisconnectOutput(0);
    CheckPrint("  disconnect: %s", CheckHrName(hr).c_str());
    hr = Nodes[1]->DisconnectOutput(0);
    CheckPrint("  disconnect again: %s", CheckHrName(hr).c_str());
    hr = Nodes[1]->DisconnectOutput(5);
    CheckPrint("  disconnect 5: %s", CheckHrName(hr).c_str());

    /* Objects and preferred types */
    hr = Nodes[0]->GetObject(&Object);
    CheckPrint("  get object none: %s", CheckHrName(hr).c_str());
    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    hr = Nodes[0]->SetObject(Type.Get());
    CheckPrint("  set object: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->GetObject(&Object);
    CheckPrint("  get object: %s same %d", CheckHrName(hr).c_str(), Object.Get() == static_cast<IUnknown*>(Type.Get()));
    Object.Reset();
    hr = Nodes[0]->SetObject(nullptr);
    CheckPrint("  set object null: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->GetObject(&Object);
    CheckPrint("  get object after null: %s", CheckHrName(hr).c_str());
    Object.Reset();

    hr = Nodes[2]->GetInputPrefType(0, &Got);
    CheckPrint("  input pref none: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->SetInputPrefType(0, Type.Get());
    CheckPrint("  set input pref 0: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->SetInputPrefType(4, Type.Get());
    CheckPrint("  set input pref 4: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->GetInputPrefType(0, &Got);
    CheckPrint("  input pref 0: %s same %d", CheckHrName(hr).c_str(), Got.Get() == Type.Get());
    Got.Reset();
    hr = Nodes[2]->GetInputPrefType(2, &Got);
    CheckPrint("  input pref 2: %s", CheckHrName(hr).c_str());
    hr = Nodes[2]->SetOutputPrefType(1, Type.Get());
    CheckPrint("  set output pref 1: %s", CheckHrName(hr).c_str());
    hr = Nodes[1]->SetInputPrefType(0, Type.Get());
    CheckPrint("  source set input pref: %s", CheckHrName(hr).c_str());
    hr = Nodes[1]->SetOutputPrefType(0, Type.Get());
    CheckPrint("  source set output pref: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->SetOutputPrefType(0, Type.Get());
    CheckPrint("  output set output pref: %s", CheckHrName(hr).c_str());
    hr = Nodes[0]->SetInputPrefType(0, Type.Get());
    CheckPrint("  output set input pref: %s", CheckHrName(hr).c_str());
    hr = Nodes[3]->SetOutputPrefType(2, Type.Get());
    CheckPrint("  tee set output pref 2: %s", CheckHrName(hr).c_str());
    hr = Nodes[3]->SetInputPrefType(1, Type.Get());
    CheckPrint("  tee set input pref 1: %s", CheckHrName(hr).c_str());
    for (Index = 0; Index < 4; Index++)
    {
        DWORD Inputs = 99;
        DWORD Outputs = 99;

        Nodes[Index]->GetInputCount(&Inputs);
        Nodes[Index]->GetOutputCount(&Outputs);
        CheckPrint("  after prefs %s inputs %lu outputs %lu", CheckNodeTypeName((MF_TOPOLOGY_TYPE)Index), Inputs,
                   Outputs);
    }

    /* Clones */
    Nodes[2]->SetUINT32(MF_TOPONODE_CONNECT_METHOD, 1);
    MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &Clone);
    hr = Clone->CloneFrom(Nodes[2].Get());
    CheckPrint("  clone node across types: %s", CheckHrName(hr).c_str());
    Clone.Reset();
    MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, &Clone);
    Nodes[2]->SetObject(Type.Get());
    hr = Clone->CloneFrom(Nodes[2].Get());
    Clone->GetTopoNodeID(&Id2);
    Value = 0;
    Clone->GetUINT32(MF_TOPONODE_CONNECT_METHOD, &Value);
    Count = 0;
    Clone->GetInputCount(&Count);
    {
        DWORD Outputs = 0;

        Clone->GetOutputCount(&Outputs);
        CheckPrint("  clone node: %s same id %d attr %u inputs %lu outputs %lu", CheckHrName(hr).c_str(),
                   Id2 == NodeIds[2], Value, Count, Outputs);
    }
    hr = Clone->GetObject(&Object);
    CheckPrint("  clone object: %s same %d", CheckHrName(hr).c_str(),
               Object.Get() == static_cast<IUnknown*>(Type.Get()));
    Object.Reset();
    hr = Clone->GetInputPrefType(0, &Got);
    CheckPrint("  clone input pref: %s same %d", CheckHrName(hr).c_str(), Got.Get() == Type.Get());
    Got.Reset();
    Count = 99;
    hr = Clone->GetInput(0, &Peer, &Count);
    CheckPrint("  clone connections: %s", CheckHrName(hr).c_str());
    Peer.Reset();

    /* Collections and topology clone */
    Nodes[1]->ConnectOutput(0, Nodes[2].Get(), 0);
    Nodes[2]->ConnectOutput(0, Nodes[0].Get(), 0);
    Topology->SetUINT32(MF_TOPOLOGY_DXVA_MODE, 1);
    hr = Topology->GetSourceNodeCollection(&Collection);
    Count = 0;
    if (Collection)
        Collection->GetElementCount(&Count);
    CheckPrint("  source nodes: %s %lu", CheckHrName(hr).c_str(), Count);
    Collection.Reset();
    hr = Topology->GetOutputNodeCollection(&Collection);
    Count = 0;
    if (Collection)
        Collection->GetElementCount(&Count);
    CheckPrint("  output nodes: %s %lu", CheckHrName(hr).c_str(), Count);
    Collection.Reset();

    MFCreateTopology(&Second);
    Second->SetUINT32(MF_TOPOLOGY_HARDWARE_MODE, 1);
    hr = Second->CloneFrom(Topology.Get());
    Words = 0;
    Second->GetNodeCount(&Words);
    Count = 0;
    Second->GetCount(reinterpret_cast<UINT32*>(&Count));
    Second->GetTopologyID(&Id2);
    CheckPrint("  clone topology: %s nodes %u attributes %lu same id %d", CheckHrName(hr).c_str(), Words, Count,
               Id2 == Id);
    hr = Second->GetNodeByID(NodeIds[2], &Peer);
    CheckPrint("  clone has node id: %s new object %d", CheckHrName(hr).c_str(), Peer.Get() != Nodes[2].Get());
    if (Peer)
    {
        ComPtr<IMFTopologyNode> Down;

        Count = 99;
        hr = Peer->GetOutput(0, &Down, &Count);
        CheckPrint("  clone connection: %s", CheckHrName(hr).c_str());
        if (Down)
        {
            Down->GetTopoNodeID(&Id2);
            CheckPrint("  clone connection to cloned output %d", Id2 == NodeIds[0] && Down.Get() != Nodes[0].Get());
        }
        hr = Peer->GetObject(&Object);
        CheckPrint("  clone node object: %s same %d", CheckHrName(hr).c_str(),
                   Object.Get() == static_cast<IUnknown*>(Type.Get()));
        Object.Reset();
    }
    Peer.Reset();

    /* Removing a connected node */
    hr = Topology->RemoveNode(Nodes[2].Get());
    Words = 0;
    Topology->GetNodeCount(&Words);
    CheckPrint("  remove: %s count %u", CheckHrName(hr).c_str(), Words);
    Count = 99;
    hr = Nodes[1]->GetOutput(0, &Peer, &Count);
    CheckPrint("  source output after remove: %s", CheckHrName(hr).c_str());
    Peer.Reset();
    hr = Topology->RemoveNode(Nodes[2].Get());
    CheckPrint("  remove again: %s", CheckHrName(hr).c_str());
    hr = Topology->Clear();
    Words = 9;
    Topology->GetNodeCount(&Words);
    Count = 0;
    Topology->GetCount(reinterpret_cast<UINT32*>(&Count));
    CheckPrint("  clear: %s count %u attributes %lu", CheckHrName(hr).c_str(), Words, Count);

    /* Current type of a node */
    Nodes[1]->ConnectOutput(0, Nodes[0].Get(), 0);
    hr = MFGetTopoNodeCurrentType(Nodes[1].Get(), 0, TRUE, &Got);
    CheckPrint("  current type source no stream: %s", CheckHrName(hr).c_str());
    Got.Reset();
    hr = MFGetTopoNodeCurrentType(Nodes[0].Get(), 0, FALSE, &Got);
    CheckPrint("  current type output with media type object: %s", CheckHrName(hr).c_str());
    Got.Reset();
}

struct CheckBranch
{
    PCSTR Name;
    const GUID* Subtype;
};

static
VOID
CheckDumpNode(
    _In_ IMFTopologyNode* Node,
    _In_ DWORD Depth)
{
    std::vector<std::pair<std::string, std::string>> Lines;
    ComPtr<IMFTopologyNode> Next;
    ComPtr<IMFMediaType> Current;
    ComPtr<IUnknown> Object;
    ComPtr<IMFTransform> Transform;
    ComPtr<IMFAttributes> Attributes;
    MF_TOPOLOGY_TYPE Type;
    CHAR Prefix[64];
    GUID Clsid = GUID_NULL;
    GUID Subtype = GUID_NULL;
    DWORD Outputs = 0;
    DWORD Inputs = 0;
    DWORD Index;
    DWORD Peer;
    UINT32 Count = 0;
    HRESULT hr;

    Node->GetNodeType(&Type);
    Node->GetInputCount(&Inputs);
    Node->GetOutputCount(&Outputs);
    sprintf_s(Prefix, "%*s", (int)(Depth * 2 + 2), "");
    CheckPrint("%s%s inputs %lu outputs %lu", Prefix, CheckNodeTypeName(Type), Inputs, Outputs);

    if (SUCCEEDED(Node->GetGUID(MF_TOPONODE_TRANSFORM_OBJECTID, &Clsid)))
        CheckPrint("%s  clsid %s", Prefix, CheckGuidName(Clsid).c_str());
    if (SUCCEEDED(Node->GetObject(&Object)))
    {
        ComPtr<IMFActivate> Activate;
        ComPtr<IMFMediaSink> Sink;
        ComPtr<IMFStreamSink> StreamSink;

        CheckPrint("%s  object%s%s%s%s", Prefix, SUCCEEDED(Object.As(&Transform)) ? " transform" : "",
                   SUCCEEDED(Object.As(&Activate)) ? " activate" : "", SUCCEEDED(Object.As(&Sink)) ? " sink" : "",
                   SUCCEEDED(Object.As(&StreamSink)) ? " streamsink" : "");
    }

    /* Attributes that hold pointers or ids print as their presence only */
    Node->GetCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        PROPVARIANT Value;
        GUID Key;
        CHAR Text[64];

        PropVariantInit(&Value);
        if (FAILED(Node->GetItemByIndex(Index, &Key, &Value)))
            continue;
        if (Value.vt == VT_UI4)
            sprintf_s(Text, "%lu", Value.ulVal);
        else if (Value.vt == VT_CLSID)
            strcpy_s(Text, CheckGuidName(*Value.puuid).c_str());
        else if (Value.vt == VT_UI8)
            sprintf_s(Text, "%llu", Value.uhVal.QuadPart);
        else
            sprintf_s(Text, "vt%u", Value.vt);
        Lines.emplace_back(CheckGuidName(Key), Text);
        PropVariantClear(&Value);
    }
    std::sort(Lines.begin(), Lines.end());
    for (const auto& Line : Lines)
        CheckPrint("%s  attr %s = %s", Prefix, Line.first.c_str(), Line.second.c_str());

    if (Type == MF_TOPOLOGY_OUTPUT_NODE)
    {
        CHAR TypePrefix[80];

        hr = MFGetTopoNodeCurrentType(Node, 0, FALSE, &Current);
        CheckPrint("%s  input type: %s", Prefix, CheckHrName(hr).c_str());
        sprintf_s(TypePrefix, "%s   ", Prefix);
        if (SUCCEEDED(hr))
            CheckDumpMediaType(TypePrefix, Current.Get());
        Current.Reset();
    }

    for (Index = 0; Index < Outputs; Index++)
    {
        Next.Reset();
        if (FAILED(Node->GetOutput(Index, &Next, &Peer)))
            continue;
        Current.Reset();
        hr = MFGetTopoNodeCurrentType(Node, Index, TRUE, &Current);
        Subtype = GUID_NULL;
        if (Current)
            Current->GetGUID(MF_MT_SUBTYPE, &Subtype);
        CheckPrint("%s  output %lu to input %lu: current %s %s", Prefix, Index, Peer, CheckHrName(hr).c_str(),
                   CheckGuidName(Subtype).c_str());
        CheckDumpNode(Next.Get(), Depth + 1);
    }
}

/* Builds source to grabber branches, loads them and prints the result */
static
VOID
CheckLoad(
    _Inout_ CheckContext& Context,
    _In_z_ PCSTR Name,
    _In_ const CheckBranch& Video,
    _In_ const CheckBranch& Audio,
    _In_ UINT32 ConnectMethod,
    _In_ BOOLEAN Hardware,
    _In_ BOOLEAN ActivateFirst = TRUE)
{
    ComPtr<IMFPresentationDescriptor> Presentation;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFTopology> Resolved;
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFTopoLoader> Loader;
    ComPtr<IMFCollection> Collection;
    std::vector<ComPtr<IMFActivate>> Sinks;
    CheckNullGrabber* Grabber;
    DWORD Streams = 0;
    DWORD Index;
    HRESULT hr;
    UINT32 Status = 0;
    WORD Count = 0;

    CheckPrint("[topology] load %s", Name);
    hr = CheckCreateSource(Context, CheckClsidMpeg4, Context.Clips.AvcAac, FALSE, Source);
    if (FAILED(hr))
    {
        CheckPrint("  source: %s", CheckHrName(hr).c_str());
        return;
    }
    Source->CreatePresentationDescriptor(&Presentation);
    Presentation->GetStreamDescriptorCount(&Streams);
    MFCreateTopology(&Topology);
    if (Hardware)
        Topology->SetUINT32(MF_TOPOLOGY_HARDWARE_MODE, MFTOPOLOGY_HWMODE_USE_HARDWARE);

    for (Index = 0; Index < Streams; Index++)
    {
        ComPtr<IMFStreamDescriptor> Stream;
        ComPtr<IMFMediaTypeHandler> Handler;
        ComPtr<IMFTopologyNode> SourceNode;
        ComPtr<IMFTopologyNode> OutputNode;
        ComPtr<IMFMediaType> Type;
        ComPtr<IMFActivate> Activate;
        const CheckBranch* Branch;
        BOOL Selected;
        GUID Major;

        Presentation->GetStreamDescriptorByIndex(Index, &Selected, &Stream);
        Stream->GetMediaTypeHandler(&Handler);
        Handler->GetMajorType(&Major);
        Branch = IsEqualGUID(Major, MFMediaType_Video) ? &Video : &Audio;
        if (Branch->Subtype == nullptr)
        {
            Presentation->DeselectStream(Index);
            continue;
        }

        MFCreateMediaType(&Type);
        Type->SetGUID(MF_MT_MAJOR_TYPE, Major);
        Type->SetGUID(MF_MT_SUBTYPE, *Branch->Subtype);
        Grabber = new CheckNullGrabber;
        hr = MFCreateSampleGrabberSinkActivate(Type.Get(), Grabber, &Activate);
        Grabber->Release();
        if (FAILED(hr))
        {
            CheckPrint("  grabber activate: %s", CheckHrName(hr).c_str());
            continue;
        }

        MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &SourceNode);
        SourceNode->SetUnknown(MF_TOPONODE_SOURCE, Source.Get());
        SourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, Presentation.Get());
        SourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, Stream.Get());
        if (ConnectMethod != MAXDWORD && !(ConnectMethod & CHECK_METHOD_ON_OUTPUT))
            SourceNode->SetUINT32(MF_TOPONODE_CONNECT_METHOD, ConnectMethod);
        MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &OutputNode);
        if (!ActivateFirst)
        {
            OutputNode->SetObject(Activate.Get());
        }
        else
        {
            ComPtr<IMFMediaSink> Sink;
            ComPtr<IMFStreamSink> StreamSink;

            hr = Activate->ActivateObject(IID_PPV_ARGS(&Sink));
            if (SUCCEEDED(hr))
                hr = Sink->GetStreamSinkByIndex(0, &StreamSink);
            if (FAILED(hr))
            {
                CheckPrint("  grabber sink: %s", CheckHrName(hr).c_str());
                continue;
            }
            OutputNode->SetObject(StreamSink.Get());
            Sinks.push_back(Activate);
        }
        if (ConnectMethod != MAXDWORD && (ConnectMethod & CHECK_METHOD_ON_OUTPUT))
            OutputNode->SetUINT32(MF_TOPONODE_CONNECT_METHOD,
                                  ConnectMethod & ~(CHECK_METHOD_ON_OUTPUT | CHECK_VIDEO_TEE));
        Topology->AddNode(SourceNode.Get());
        Topology->AddNode(OutputNode.Get());

        if (ConnectMethod != MAXDWORD && (ConnectMethod & CHECK_VIDEO_TEE) && IsEqualGUID(Major, MFMediaType_Video))
        {
            ComPtr<IMFTopologyNode> Tee;
            ComPtr<IMFTopologyNode> Second;
            ComPtr<IMFMediaType> SecondType;
            ComPtr<IMFActivate> SecondActivate;
            ComPtr<IMFMediaSink> Sink;
            ComPtr<IMFStreamSink> StreamSink;

            MFCreateMediaType(&SecondType);
            SecondType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            SecondType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            Grabber = new CheckNullGrabber;
            hr = MFCreateSampleGrabberSinkActivate(SecondType.Get(), Grabber, &SecondActivate);
            Grabber->Release();
            if (SUCCEEDED(hr))
                hr = SecondActivate->ActivateObject(IID_PPV_ARGS(&Sink));
            if (SUCCEEDED(hr))
                hr = Sink->GetStreamSinkByIndex(0, &StreamSink);
            if (FAILED(hr))
            {
                CheckPrint("  second grabber: %s", CheckHrName(hr).c_str());
                continue;
            }
            Sinks.push_back(SecondActivate);
            MFCreateTopologyNode(MF_TOPOLOGY_TEE_NODE, &Tee);
            MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &Second);
            Second->SetObject(StreamSink.Get());
            Topology->AddNode(Tee.Get());
            Topology->AddNode(Second.Get());
            SourceNode->ConnectOutput(0, Tee.Get(), 0);
            Tee->ConnectOutput(0, OutputNode.Get(), 0);
            Tee->ConnectOutput(1, Second.Get(), 0);
            continue;
        }
        SourceNode->ConnectOutput(0, OutputNode.Get(), 0);
    }

    MFCreateTopoLoader(&Loader);
    hr = Loader->Load(Topology.Get(), &Resolved, nullptr);
    CheckPrint("  load: %s", CheckHrName(hr).c_str());
    if (SUCCEEDED(hr))
    {
        TOPOID Id = 0;
        TOPOID ResolvedId = 0;

        Topology->GetTopologyID(&Id);
        Resolved->GetTopologyID(&ResolvedId);
        Resolved->GetNodeCount(&Count);
        Resolved->GetUINT32(MF_TOPOLOGY_RESOLUTION_STATUS, &Status);
        CheckPrint("  resolved: nodes %u status %u same object %d same id %d", Count, Status,
                   Resolved.Get() == Topology.Get(), Id == ResolvedId);
        {
            std::vector<std::pair<std::string, std::string>> Lines;
            UINT32 Attributes = 0;
            UINT32 Item;

            Resolved->GetCount(&Attributes);
            for (Item = 0; Item < Attributes; Item++)
            {
                PROPVARIANT Value;
                GUID Key;

                PropVariantInit(&Value);
                if (SUCCEEDED(Resolved->GetItemByIndex(Item, &Key, &Value)))
                {
                    CHAR Text[32];

                    sprintf_s(Text, Value.vt == VT_UI4 ? "%lu" : "vt%u", Value.vt == VT_UI4 ? Value.ulVal : Value.vt);
                    Lines.emplace_back(CheckGuidName(Key), Text);
                }
                PropVariantClear(&Value);
            }
            std::sort(Lines.begin(), Lines.end());
            for (const auto& Line : Lines)
                CheckPrint("  topology attr %s = %s", Line.first.c_str(), Line.second.c_str());
        }
        Resolved->GetSourceNodeCollection(&Collection);
        Streams = 0;
        if (Collection)
            Collection->GetElementCount(&Streams);
        for (Index = 0; Index < Streams; Index++)
        {
            ComPtr<IUnknown> Element;
            ComPtr<IMFTopologyNode> Node;

            Collection->GetElement(Index, &Element);
            if (SUCCEEDED(Element.As(&Node)))
                CheckDumpNode(Node.Get(), 0);
        }
    }

    for (const ComPtr<IMFActivate>& Activate : Sinks)
        Activate->ShutdownObject();
    Source->Shutdown();
}

static
VOID
CheckLoaderErrors(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFTopology> Topology;
    ComPtr<IMFTopology> Resolved;
    ComPtr<IMFTopoLoader> Loader;
    ComPtr<IMFTopologyNode> Node;
    HRESULT hr;

    CheckPrint("[topology] loader errors");
    hr = MFCreateTopoLoader(nullptr);
    CheckPrint("  create null: %s", CheckHrName(hr).c_str());
    MFCreateTopoLoader(&Loader);
    hr = Loader->Load(nullptr, &Resolved, nullptr);
    CheckPrint("  load null: %s", CheckHrName(hr).c_str());
    MFCreateTopology(&Topology);
    hr = Loader->Load(Topology.Get(), nullptr, nullptr);
    CheckPrint("  load null out: %s", CheckHrName(hr).c_str());
    hr = Loader->Load(Topology.Get(), &Resolved, nullptr);
    CheckPrint("  load empty: %s", CheckHrName(hr).c_str());
    Resolved.Reset();

    MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &Node);
    Topology->AddNode(Node.Get());
    hr = Loader->Load(Topology.Get(), &Resolved, nullptr);
    CheckPrint("  load lone output: %s", CheckHrName(hr).c_str());
    Resolved.Reset();

    Topology->Clear();
    Node.Reset();
    MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &Node);
    Topology->AddNode(Node.Get());
    hr = Loader->Load(Topology.Get(), &Resolved, nullptr);
    CheckPrint("  load source without source: %s", CheckHrName(hr).c_str());
}

VOID
CheckTopology(
    _Inout_ CheckContext& Context)
{
    static const CheckBranch Rgb32 = { "rgb32", &MFVideoFormat_RGB32 };
    static const CheckBranch Nv12 = { "nv12", &MFVideoFormat_NV12 };
    static const CheckBranch H264 = { "h264", &MFVideoFormat_H264 };
    static const CheckBranch Pcm = { "pcm", &MFAudioFormat_PCM };
    static const CheckBranch Float = { "float", &MFAudioFormat_Float };
    static const CheckBranch Aac = { "aac", &MFAudioFormat_AAC };
    static const CheckBranch None = { "none", nullptr };
    static const CheckBranch Yuy2 = { "yuy2", &MFVideoFormat_YUY2 };
    static const CheckBranch Mjpg = { "mjpg", &MFVideoFormat_MJPG };
    static const CheckBranch I420 = { "i420", &MFVideoFormat_I420 };

    CheckNodeBasics();
    CheckLoaderErrors(Context);
    CheckLoad(Context, "activates", Nv12, Float, MAXDWORD, FALSE, FALSE);
    CheckLoad(Context, "nv12 + float", Nv12, Float, MAXDWORD, FALSE);
    CheckLoad(Context, "rgb32 + pcm", Rgb32, Pcm, MAXDWORD, FALSE);
    CheckLoad(Context, "h264 + aac passthrough", H264, Aac, MAXDWORD, FALSE);
    CheckLoad(Context, "rgb32 decoder only", Rgb32, None, MF_CONNECT_ALLOW_DECODER, FALSE);
    CheckLoad(Context, "nv12 direct only", Nv12, None, MF_CONNECT_DIRECT, FALSE);
    CheckLoad(Context, "rgb32 converter only", Rgb32, None, MF_CONNECT_ALLOW_CONVERTER, FALSE);
    CheckLoad(Context, "h264 direct", H264, None, MF_CONNECT_DIRECT, FALSE);
    CheckLoad(Context, "pcm as video", None, Pcm, MAXDWORD, FALSE);
    CheckLoad(Context, "nv12 direct on output", Nv12, None, MF_CONNECT_DIRECT | CHECK_METHOD_ON_OUTPUT, FALSE);
    CheckLoad(Context, "rgb32 converter on output", Rgb32, None, MF_CONNECT_ALLOW_CONVERTER | CHECK_METHOD_ON_OUTPUT,
              FALSE);
    CheckLoad(Context, "h264 direct on output", H264, None, MF_CONNECT_DIRECT | CHECK_METHOD_ON_OUTPUT, FALSE);
    CheckLoad(Context, "mjpg unreachable", Mjpg, None, MAXDWORD, FALSE);
    CheckLoad(Context, "mjpg optional", Mjpg, Pcm,
              MF_CONNECT_AS_OPTIONAL | MF_CONNECT_ALLOW_DECODER | CHECK_METHOD_ON_OUTPUT, FALSE);
    CheckLoad(Context, "yuy2 + pcm 16", Yuy2, Pcm, MAXDWORD, FALSE);
    CheckLoad(Context, "i420 + aac", I420, Aac, MAXDWORD, FALSE);
    CheckLoad(Context, "rgb32 hardware mode", Rgb32, None, MAXDWORD, TRUE);
    CheckLoad(Context, "tee nv12 and rgb32", Nv12, None, CHECK_VIDEO_TEE, FALSE);
}
