/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sequencer source and its segment offsets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "proxysource.hpp"

/* Marks the segment offset objects this module hands out */
static const IID IID_MfSegmentOffset = { 0x6a3c5e21, 0x8f47, 0x4b19, { 0x9d, 0x0e, 0x51, 0x2c, 0x7b, 0x84, 0xa6, 0x33 } };

/* Presentation descriptor attribute naming the segment it belongs to */
static const GUID MfSequencerSegmentKey = { 0x0d94b6f8, 0x2e51, 0x4c7a, { 0xb3, 0x68, 0x9a, 0x17, 0xe4, 0x05, 0xc2, 0x7b } };

/* The first stream of a segment's presentation gets this id */
#define MF_SEQUENCER_FIRST_STREAM   2

class MfSegmentOffset final : public IUnknown
{
public:
    MfSegmentOffset(
        _In_ MFSequencerElementId SegmentId,
        _In_ MFTIME SegmentOffset) : Id(SegmentId), Offset(SegmentOffset)
    {
        MfModuleLock();
    }

    ~MfSegmentOffset()
    {
        MfModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == IID_MfSegmentOffset)
        {
            *Object = static_cast<IUnknown*>(this);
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

    MFSequencerElementId Id;
    MFTIME Offset;

private:
    LONG RefCount = 1;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateSequencerSegmentOffset(
    _In_ MFSequencerElementId SegmentId,
    _In_ MFTIME Offset,
    _Out_ PROPVARIANT* SegmentOffset)
{
    MfSegmentOffset* Created;

    if (SegmentOffset == nullptr)
        return E_POINTER;

    Created = new (std::nothrow) MfSegmentOffset(SegmentId, Offset);
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    PropVariantInit(SegmentOffset);
    SegmentOffset->vt = VT_UNKNOWN;
    SegmentOffset->punkVal = Created;
    return S_OK;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFReadSequencerSegmentOffset(
    _In_ const PROPVARIANT* SegmentOffset,
    _Out_ MFSequencerElementId* SegmentId,
    _Out_ MFTIME* Offset)
{
    MfSegmentOffset* Found = nullptr;

    if (SegmentOffset == nullptr || SegmentId == nullptr || Offset == nullptr)
        return E_POINTER;
    if (SegmentOffset->vt != VT_UNKNOWN || SegmentOffset->punkVal == nullptr ||
        FAILED(SegmentOffset->punkVal->QueryInterface(IID_MfSegmentOffset, reinterpret_cast<void**>(&Found))))
    {
        return E_INVALIDARG;
    }
    *SegmentId = Found->Id;
    *Offset = Found->Offset;
    Found->Release();
    return S_OK;
}

struct MfSegment
{
    MFSequencerElementId Id;
    RxComPtr<IMFTopology> Topology;
    DWORD Flags;
    std::vector<RxComPtr<IMFMediaSource>> Sources;
};

/* The distinct sources the source nodes of a topology name */
static
HRESULT
MfCollectSources(
    _In_ IMFTopology* Topology,
    _Out_ std::vector<RxComPtr<IMFMediaSource>>& Sources)
{
    RxComPtr<IMFCollection> Nodes;
    RxComPtr<IUnknown> Element;
    RxComPtr<IMFTopologyNode> Node;
    RxComPtr<IMFMediaSource> Source;
    DWORD Count = 0;
    DWORD Index;
    BOOLEAN Known;
    HRESULT hr;

    Sources.clear();
    hr = Topology->GetSourceNodeCollection(Nodes.Put());
    if (SUCCEEDED(hr))
        hr = Nodes->GetElementCount(&Count);
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        Element.Reset();
        Node.Reset();
        Source.Reset();
        if (FAILED(Nodes->GetElement(Index, Element.Put())) ||
            FAILED(Element->QueryInterface(IID_PPV_ARGS(Node.Put()))) ||
            FAILED(Node->GetUnknown(MF_TOPONODE_SOURCE, IID_PPV_ARGS(Source.Put()))))
        {
            continue;
        }
        Known = FALSE;
        for (const RxComPtr<IMFMediaSource>& Existing : Sources)
        {
            if (Existing.Get() == Source.Get())
                Known = TRUE;
        }
        if (!Known)
            Sources.push_back(Source);
    }
    if (SUCCEEDED(hr) && Sources.empty())
        hr = E_INVALIDARG;
    return hr;
}

class MfSequencerSource final : public MfProxySource, public IMFSequencerSource, public IMFMediaSourceTopologyProvider
{
public:
    HRESULT
    Initialize(VOID)
    {
        return InitializeEvents();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IMFSequencerSource))
            *Object = static_cast<IMFSequencerSource*>(this);
        else if (Riid == __uuidof(IMFMediaSourceTopologyProvider))
            *Object = static_cast<IMFMediaSourceTopologyProvider*>(this);
        else
            return MfProxySource::QueryInterface(Riid, Object);
        MfProxySource::AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return MfProxySource::AddRef();
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return MfProxySource::Release();
    }

    STDMETHODIMP
    AppendTopology(
        _In_ IMFTopology* Topology,
        _In_ DWORD Flags,
        _Out_ MFSequencerElementId* Id) override
    {
        RxMfLock Guard(&Lock);
        MfSegment Segment;
        HRESULT hr;

        if (Topology == nullptr || Id == nullptr)
            return E_INVALIDARG;
        if (IsShutdown)
            return MF_E_SHUTDOWN;

        hr = MfCollectSources(Topology, Segment.Sources);
        if (FAILED(hr))
            return hr;
        Segment.Id = NextId++;
        Segment.Topology = RxComPtr<IMFTopology>(Topology);
        Segment.Flags = Flags;
        Segments.push_back(Segment);
        *Id = Segment.Id;

        if (CurrentId == 0)
            return Activate(Segments.size() - 1);
        return S_OK;
    }

    STDMETHODIMP
    DeleteTopology(
        _In_ MFSequencerElementId Id) override
    {
        RxMfLock Guard(&Lock);
        SIZE_T Index;

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        for (Index = 0; Index < Segments.size(); Index++)
        {
            if (Segments[Index].Id != Id)
                continue;
            if (CurrentId == Id)
                CurrentId = 0;
            Segments.erase(Segments.begin() + Index);
            return S_OK;
        }
        return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
    }

    STDMETHODIMP
    GetPresentationContext(
        _In_ IMFPresentationDescriptor* Descriptor,
        _Out_opt_ MFSequencerElementId* Id,
        _Out_opt_ IMFTopology** Topology) override
    {
        RxMfLock Guard(&Lock);
        MfSegment* Segment;
        UINT32 SegmentId = 0;

        if (Topology != nullptr)
            *Topology = nullptr;
        if (Descriptor == nullptr)
            return E_POINTER;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (FAILED(Descriptor->GetUINT32(MfSequencerSegmentKey, &SegmentId)))
            return MF_E_INVALIDREQUEST;
        Segment = FindSegment(SegmentId);
        if (Segment == nullptr)
            return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
        if (Id != nullptr)
            *Id = Segment->Id;
        if (Topology != nullptr)
            *Topology = Segment->Topology.Copy();
        return S_OK;
    }

    STDMETHODIMP
    UpdateTopology(
        _In_ MFSequencerElementId Id,
        _In_ IMFTopology* Topology) override
    {
        RxMfLock Guard(&Lock);
        std::vector<RxComPtr<IMFMediaSource>> Sources;
        MfSegment* Segment;
        HRESULT hr;

        if (Topology == nullptr)
            return E_INVALIDARG;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        Segment = FindSegment(Id);
        if (Segment == nullptr)
            return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
        hr = MfCollectSources(Topology, Sources);
        if (FAILED(hr))
            return hr;
        Segment->Topology = RxComPtr<IMFTopology>(Topology);
        Segment->Sources = Sources;
        return S_OK;
    }

    STDMETHODIMP
    UpdateTopologyFlags(
        _In_ MFSequencerElementId Id,
        _In_ DWORD Flags) override
    {
        RxMfLock Guard(&Lock);
        MfSegment* Segment;

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        Segment = FindSegment(Id);
        if (Segment == nullptr)
            return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
        Segment->Flags = Flags;
        return S_OK;
    }

    /* The segment topology with its source nodes pointed at the sequencer */
    STDMETHODIMP
    GetMediaSourceTopology(
        _In_ IMFPresentationDescriptor* Descriptor,
        _Outptr_ IMFTopology** Topology) override
    {
        RxComPtr<IMFTopology> Clone;
        RxComPtr<IMFCollection> Nodes;
        RxMfLock Guard(&Lock);
        MfSegment* Segment;
        UINT32 SegmentId = 0;
        DWORD Count = 0;
        DWORD Index;
        HRESULT hr;

        if (Descriptor == nullptr || Topology == nullptr)
            return E_POINTER;
        *Topology = nullptr;
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (FAILED(Descriptor->GetUINT32(MfSequencerSegmentKey, &SegmentId)))
            return MF_E_INVALIDREQUEST;
        Segment = FindSegment(SegmentId);
        if (Segment == nullptr)
            return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
        if (Segment->Id != CurrentId)
        {
            hr = Activate(Segment - Segments.data());
            if (FAILED(hr))
                return hr;
        }

        hr = MFCreateTopology(Clone.Put());
        if (SUCCEEDED(hr))
            hr = Clone->CloneFrom(Segment->Topology.Get());
        if (SUCCEEDED(hr))
            hr = Clone->GetSourceNodeCollection(Nodes.Put());
        if (SUCCEEDED(hr))
            hr = Nodes->GetElementCount(&Count);
        for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
        {
            RxComPtr<IUnknown> Element;
            RxComPtr<IMFTopologyNode> Node;
            RxComPtr<IMFMediaSource> NodeSource;
            RxComPtr<IMFStreamDescriptor> NodeStream;
            RxComPtr<IMFStreamDescriptor> ProxyStream;

            if (FAILED(Nodes->GetElement(Index, Element.Put())) ||
                FAILED(Element->QueryInterface(IID_PPV_ARGS(Node.Put()))) ||
                FAILED(Node->GetUnknown(MF_TOPONODE_SOURCE, IID_PPV_ARGS(NodeSource.Put()))) ||
                FAILED(Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(NodeStream.Put()))))
            {
                continue;
            }
            hr = FindProxyStream(Descriptor, NodeSource.Get(), NodeStream.Get(), ProxyStream.Put());
            if (FAILED(hr))
                break;
            Node->SetUnknown(MF_TOPONODE_SOURCE, static_cast<IMFMediaSource*>(this));
            Node->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, Descriptor);
            Node->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, ProxyStream.Get());
        }
        if (SUCCEEDED(hr))
            *Topology = Clone.Copy();
        return hr;
    }

    /* A segment offset start moves to that segment first */
    STDMETHODIMP
    Start(
        _In_opt_ IMFPresentationDescriptor* Descriptor,
        _In_opt_ const GUID* TimeFormat,
        _In_opt_ const PROPVARIANT* StartPosition) override
    {
        RxComPtr<IMFPresentationDescriptor> Wanted(Descriptor);
        RxMfLock Guard(&Lock);
        MFSequencerElementId SegmentId;
        MfSegment* Segment;
        PROPVARIANT Position;
        MFTIME Offset;
        UINT32 PresentationId = 0;
        HRESULT hr;

        if (IsShutdown)
            return MF_E_SHUTDOWN;
        if (StartPosition == nullptr)
            return E_INVALIDARG;

        PropVariantInit(&Position);
        if (SUCCEEDED(MFReadSequencerSegmentOffset(StartPosition, &SegmentId, &Offset)))
        {
            Segment = FindSegment(SegmentId);
            if (Segment == nullptr)
                return MF_E_SEQUENCER_UNKNOWN_SEGMENT_ID;
            Position.vt = VT_I8;
            Position.hVal.QuadPart = Offset;
        }
        else
        {
            PropVariantCopy(&Position, StartPosition);
            Segment = (Descriptor != nullptr && SUCCEEDED(Descriptor->GetUINT32(MfSequencerSegmentKey, &PresentationId)))
                          ? FindSegment(PresentationId)
                          : FindSegment(CurrentId);
        }

        if (Segment != nullptr && Segment->Id != CurrentId)
        {
            hr = Activate(Segment - Segments.data());
            if (FAILED(hr))
                return hr;
            Wanted = Presentation;
        }
        if (Wanted.Get() == nullptr)
            Wanted = Presentation;

        hr = MfProxySource::Start(Wanted.Get(), TimeFormat, &Position);
        PropVariantClear(&Position);
        return hr;
    }

    STDMETHODIMP
    Shutdown(VOID) override
    {
        std::vector<MfSegment> Remaining;
        HRESULT hr;

        {
            RxMfLock Guard(&Lock);

            Remaining = Segments;
            Segments.clear();
            CurrentId = 0;
        }
        hr = MfProxySource::Shutdown();
        if (FAILED(hr))
            return hr;
        for (const MfSegment& Segment : Remaining)
        {
            for (const RxComPtr<IMFMediaSource>& Source : Segment.Sources)
                Source->Shutdown();
        }
        return S_OK;
    }

protected:
    /* Moves on to the next segment, or ends the presentation after the last one */
    VOID
    OnPresentationEnded(VOID) override
    {
        RxComPtr<IMFPresentationDescriptor> Next;
        MfSegment* Current = FindSegment(CurrentId);
        PROPVARIANT Value;
        SIZE_T Index;

        if (Current == nullptr || (Current->Flags & SequencerTopologyFlags_Last))
        {
            Post(MEEndOfPresentation, S_OK, nullptr);
            return;
        }
        Index = (Current - Segments.data()) + 1;
        if (Index >= Segments.size() || FAILED(Activate(Index)) || FAILED(Presentation->Clone(Next.Put())))
        {
            Post(MEEndOfPresentation, S_OK, nullptr);
            return;
        }

        PropVariantInit(&Value);
        Value.vt = VT_UNKNOWN;
        Value.punkVal = Next.Get();
        Post(MENewPresentation, S_OK, &Value);
    }

private:
    MfSegment*
    FindSegment(
        _In_ MFSequencerElementId Id)
    {
        for (MfSegment& Segment : Segments)
        {
            if (Segment.Id == Id)
                return &Segment;
        }
        return nullptr;
    }

    /* Makes a segment the one the sequencer presents */
    HRESULT
    Activate(
        _In_ SIZE_T Index)
    {
        std::vector<RxComPtr<IMFMediaSource>> Sources = Segments[Index].Sources;
        HRESULT hr;

        hr = SetInners(Sources, MF_SEQUENCER_FIRST_STREAM);
        if (FAILED(hr))
            return hr;
        CurrentId = Segments[Index].Id;
        Presentation->SetUINT32(MfSequencerSegmentKey, CurrentId);
        return S_OK;
    }

    /* The proxy stream in Descriptor that stands for Stream of Source */
    HRESULT
    FindProxyStream(
        _In_ IMFPresentationDescriptor* Descriptor,
        _In_ IMFMediaSource* Source,
        _In_ IMFStreamDescriptor* Stream,
        _Outptr_ IMFStreamDescriptor** Proxy)
    {
        RxComPtr<IMFStreamDescriptor> Candidate;
        DWORD InnerId = 0;
        DWORD MappedId;
        DWORD ProxyId;
        DWORD Count = 0;
        DWORD Index;
        BOOL Selected;

        *Proxy = nullptr;
        Stream->GetStreamIdentifier(&InnerId);
        for (const MfProxyMapping& Mapping : Mappings)
        {
            if (Inners[Mapping.Source].Source.Get() != Source ||
                FAILED(Mapping.InnerDescriptor->GetStreamIdentifier(&MappedId)) || MappedId != InnerId)
            {
                continue;
            }
            Mapping.ProxyDescriptor->GetStreamIdentifier(&ProxyId);
            Descriptor->GetStreamDescriptorCount(&Count);
            for (Index = 0; Index < Count; Index++)
            {
                Candidate.Reset();
                if (SUCCEEDED(Descriptor->GetStreamDescriptorByIndex(Index, &Selected, Candidate.Put())) &&
                    SUCCEEDED(Candidate->GetStreamIdentifier(&MappedId)) && MappedId == ProxyId)
                {
                    *Proxy = Candidate.Copy();
                    return S_OK;
                }
            }
        }
        return MF_E_INVALIDSTREAMNUMBER;
    }

    std::vector<MfSegment> Segments;
    MFSequencerElementId CurrentId = 0;
    MFSequencerElementId NextId = 1;
};

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateSequencerSource(
    _In_opt_ IUnknown* Reserved,
    _Outptr_ IMFSequencerSource** Sequencer)
{
    MfSequencerSource* Created;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Reserved);

    if (Sequencer == nullptr)
        return E_POINTER;
    *Sequencer = nullptr;

    Created = new (std::nothrow) MfSequencerSource;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }
    *Sequencer = Created;
    return S_OK;
}
