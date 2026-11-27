/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Topology loader: resolves partial topologies by inserting decoders and converters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "pipeline.hpp"

/* IDirect3DDeviceManager9, without pulling in the Direct3D 9 headers */
static const IID RxIidDirect3DDeviceManager9 =
    { 0xa0cade0f, 0x06d5, 0x4cf4, { 0xa1, 0xc7, 0xf3, 0xcd, 0xd7, 0x25, 0xaa, 0x75 } };

/* What a connection may insert, the low bits of MF_TOPONODE_CONNECT_METHOD */
#define RX_CONNECT_TYPE_MASK 0x0000000F

/* Everything one Load call needs while it walks the topology */
struct RxLoadContext
{
    IMFTopology* Topology;
    UINT32 HardwareMode;
    UINT32 DxvaMode;
    BOOLEAN EnumerateSourceTypes;
    BOOLEAN PreferVideoProcessor;
};

BOOLEAN
RxMfTypeHasItems(
    _In_ IMFMediaType* Type,
    _In_ IMFMediaType* Items)
{
    BOOL Same = FALSE;

    return SUCCEEDED(Items->Compare(Type, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &Same)) && Same;
}

VOID
RxMfConverterCategories(
    _In_ REFGUID Major,
    _Out_writes_(2) GUID* Categories)
{
    if (IsEqualGUID(Major, MFMediaType_Video))
    {
        Categories[0] = MFT_CATEGORY_VIDEO_EFFECT;
        Categories[1] = MFT_CATEGORY_VIDEO_PROCESSOR;
    }
    else
    {
        Categories[0] = MFT_CATEGORY_AUDIO_EFFECT;
        Categories[1] = GUID_NULL;
    }
}

/* Media types an upstream node can put on one of its outputs, best first */
static
HRESULT
RxMfOutputCandidates(
    _In_ const RxLoadContext& Context,
    _In_ IMFTopologyNode* Node,
    _In_ DWORD Output,
    _Inout_ std::vector<RxComPtr<IMFMediaType>>& Candidates)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFTopologyNode> Upstream;
    RxComPtr<IMFTransform> Transform;
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IUnknown> Object;
    MF_TOPOLOGY_TYPE NodeType;
    DWORD UpstreamOutput;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    Candidates.clear();
    Node->GetNodeType(&NodeType);

    switch (NodeType)
    {
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            hr = Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(Descriptor.Put()));
            if (SUCCEEDED(hr))
                hr = Descriptor->GetMediaTypeHandler(Handler.Put());
            if (FAILED(hr))
                return MF_E_TOPO_UNSUPPORTED;

            /* The current type goes first; the rest only when the topology asks for them */
            if (SUCCEEDED(Handler->GetCurrentMediaType(Type.Put())))
                Candidates.push_back(Type);
            if (Candidates.empty() || Context.EnumerateSourceTypes)
            {
                Handler->GetMediaTypeCount(&Count);
                for (Index = 0; Index < Count; Index++)
                {
                    if (FAILED(Handler->GetMediaTypeByIndex(Index, Type.Put())))
                        continue;
                    if (!Candidates.empty() && Candidates[0].Get() == Type.Get())
                        continue;
                    Candidates.push_back(Type);
                }
            }
            break;

        case MF_TOPOLOGY_TRANSFORM_NODE:
            hr = Node->GetObject(Object.Put());
            if (SUCCEEDED(hr))
                hr = Object->QueryInterface(IID_PPV_ARGS(Transform.Put()));
            if (FAILED(hr))
                return MF_E_TOPO_UNSUPPORTED;
            for (Index = 0;; Index++)
            {
                hr = Transform->GetOutputAvailableType(Output, Index, Type.Put());
                if (hr == MF_E_NO_MORE_TYPES || hr == E_NOTIMPL || hr == MF_E_TRANSFORM_TYPE_NOT_SET)
                    break;
                if (FAILED(hr))
                    return hr;
                Candidates.push_back(Type);
            }
            break;

        case MF_TOPOLOGY_TEE_NODE:
            hr = Node->GetInput(0, Upstream.Put(), &UpstreamOutput);
            if (SUCCEEDED(hr))
                hr = MFGetTopoNodeCurrentType(Upstream.Get(), UpstreamOutput, TRUE, Type.Put());
            if (FAILED(hr))
                return MF_E_TOPO_UNSUPPORTED;
            Candidates.push_back(Type);
            break;

        default:
            return MF_E_TOPO_UNSUPPORTED;
    }

    return Candidates.empty() ? MF_E_INVALIDMEDIATYPE : S_OK;
}

/* Commits the type an upstream node puts on an output */
static
HRESULT
RxMfSetUpstreamType(
    _In_ IMFTopologyNode* Node,
    _In_ DWORD Output,
    _In_ IMFMediaType* Type)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFTransform> Transform;
    RxComPtr<IUnknown> Object;
    MF_TOPOLOGY_TYPE NodeType;
    HRESULT hr;

    Node->GetNodeType(&NodeType);
    switch (NodeType)
    {
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            hr = Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(Descriptor.Put()));
            if (SUCCEEDED(hr))
                hr = Descriptor->GetMediaTypeHandler(Handler.Put());
            if (SUCCEEDED(hr))
                hr = Handler->SetCurrentMediaType(Type);
            return hr;

        case MF_TOPOLOGY_TRANSFORM_NODE:
            hr = Node->GetObject(Object.Put());
            if (SUCCEEDED(hr))
                hr = Object->QueryInterface(IID_PPV_ARGS(Transform.Put()));
            if (SUCCEEDED(hr))
                hr = Transform->SetOutputType(Output, Type, 0);
            return hr;

        default:
            return S_OK;
    }
}

/* Whether a stream sink takes Type; sets it as the sink's type when the sink holds a different one */
static
HRESULT
RxMfSinkAccept(
    _In_ IMFStreamSink* StreamSink,
    _In_ IMFMediaType* Type,
    _In_ BOOLEAN Commit)
{
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Current;
    HRESULT hr;

    hr = StreamSink->GetMediaTypeHandler(Handler.Put());
    if (FAILED(hr))
        return hr;

    /* A sink that already has a type matching this one keeps it as it is */
    if (SUCCEEDED(Handler->GetCurrentMediaType(Current.Put())) && RxMfTypeHasItems(Type, Current.Get()))
        return S_OK;

    hr = Handler->IsMediaTypeSupported(Type, nullptr);
    if (hr != S_OK)
        return MF_E_INVALIDMEDIATYPE;
    return Commit ? Handler->SetCurrentMediaType(Type) : S_OK;
}

/* Type a converter should produce for a sink, completed from the type it is given */
static
HRESULT
RxMfCompleteSinkType(
    _In_ IMFMediaType* Wanted,
    _In_ IMFMediaType* Input,
    _COM_Outptr_ IMFMediaType** Completed)
{
    RxComPtr<IMFMediaType> Type;
    UINT32 Channels = 0;
    UINT32 Bits = 0;
    UINT32 Rate = 0;
    GUID Major = GUID_NULL;
    HRESULT hr;

    *Completed = nullptr;
    hr = MFCreateMediaType(Type.Put());
    if (FAILED(hr))
        return hr;
    Input->CopyAllItems(Type.Get());
    Wanted->CopyAllItems(Type.Get());
    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);

    if (IsEqualGUID(Major, MFMediaType_Audio))
    {
        GUID Subtype = GUID_NULL;
        UINT32 Unused;

        /* Sizes the wanted format does not give are worked out again rather than copied */
        if (FAILED(Wanted->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &Bits)))
        {
            Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
            Bits = IsEqualGUID(Subtype, MFAudioFormat_Float) ? 32 : 16;
            Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Bits);
        }
        Type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels);
        Type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate);
        if (FAILED(Wanted->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &Unused)))
            Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Channels * Bits / 8);
        if (FAILED(Wanted->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &Unused)))
            Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Rate * Channels * Bits / 8);
    }
    else
    {
        Type->DeleteItem(MF_MT_DEFAULT_STRIDE);
        Type->DeleteItem(MF_MT_SAMPLE_SIZE);
    }

    *Completed = Type.Copy();
    return S_OK;
}

/* Creates the MFT an activate stands for and gives it the D3D manager the sink offers */
static
HRESULT
RxMfActivateTransform(
    _In_ const RxLoadContext& Context,
    _In_ IMFActivate* Activate,
    _In_opt_ IUnknown* DeviceManager,
    _COM_Outptr_ IMFTransform** Transform,
    _Out_ BOOLEAN* D3DAware)
{
    RxComPtr<IMFAttributes> Attributes;
    RxComPtr<IMFTransform> Created;
    UINT32 Aware = 0;
    HRESULT hr;

    *Transform = nullptr;
    *D3DAware = FALSE;
    hr = Activate->ActivateObject(IID_PPV_ARGS(Created.Put()));
    if (FAILED(hr))
        return hr;

    if (DeviceManager != nullptr && Context.DxvaMode != MFTOPOLOGY_DXVA_NONE &&
        SUCCEEDED(Created->GetAttributes(Attributes.Put())))
    {
        RxComPtr<IMFDXGIDeviceManager> Dxgi;
        HRESULT Probe = DeviceManager->QueryInterface(IID_PPV_ARGS(Dxgi.Put()));

        if (SUCCEEDED(Probe))
            Attributes->GetUINT32(MF_SA_D3D11_AWARE, &Aware);
        else
            Attributes->GetUINT32(MF_SA_D3D_AWARE, &Aware);
        if (Aware != 0 &&
            SUCCEEDED(Created->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(DeviceManager))))
        {
            *D3DAware = TRUE;
        }
    }

    *Transform = Created.Copy();
    return S_OK;
}

/* Enumerates MFTs that take Input, and produce Output when one is given */
static
HRESULT
RxMfEnumTransforms(
    _In_ const RxLoadContext& Context,
    _In_ REFGUID Category,
    _In_ IMFMediaType* Input,
    _In_opt_ IMFMediaType* Output,
    _Inout_ std::vector<RxComPtr<IMFActivate>>& Activates)
{
    MFT_REGISTER_TYPE_INFO InputInfo = {};
    MFT_REGISTER_TYPE_INFO OutputInfo = {};
    IMFActivate** Found = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    UINT32 Flags;
    HRESULT hr;

    Activates.clear();
    Input->GetGUID(MF_MT_MAJOR_TYPE, &InputInfo.guidMajorType);
    Input->GetGUID(MF_MT_SUBTYPE, &InputInfo.guidSubtype);
    if (Output != nullptr)
    {
        Output->GetGUID(MF_MT_MAJOR_TYPE, &OutputInfo.guidMajorType);
        if (FAILED(Output->GetGUID(MF_MT_SUBTYPE, &OutputInfo.guidSubtype)))
            Output = nullptr;
    }

    /* Hardware MFTs are asynchronous, which the session does not drive; they are left out */
    Flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;
    UNREFERENCED_PARAMETER(Context);

    hr = MFTEnumEx(Category, Flags, &InputInfo, Output != nullptr ? &OutputInfo : nullptr, &Found, &Count);
    if (FAILED(hr))
        return hr;
    for (Index = 0; Index < Count; Index++)
    {
        Activates.emplace_back(Found[Index]);
        Found[Index]->Release();
    }
    CoTaskMemFree(Found);
    return S_OK;
}

static
HRESULT
RxMfConnectToSink(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ UINT32 Method,
    _Out_ IMFTopologyNode** MarkNode);

static
HRESULT
RxMfResolveOutputs(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Node);

/* Puts a new transform node between two linked nodes */
static
HRESULT
RxMfInsertNode(
    _In_ const RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ IMFTransform* Transform,
    _In_ REFCLSID Clsid,
    _Outptr_ IMFTopologyNode** Inserted)
{
    RxComPtr<IMFTopologyNode> Node;
    HRESULT hr;

    hr = MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, Node.Put());
    if (SUCCEEDED(hr))
        hr = Node->SetObject(Transform);
    if (SUCCEEDED(hr) && !IsEqualGUID(Clsid, GUID_NULL))
        hr = Node->SetGUID(MF_TOPONODE_TRANSFORM_OBJECTID, Clsid);
    if (SUCCEEDED(hr))
        hr = Context.Topology->AddNode(Node.Get());
    if (SUCCEEDED(hr))
        hr = Upstream->ConnectOutput(Output, Node.Get(), 0);
    if (SUCCEEDED(hr))
        hr = Node->ConnectOutput(0, Downstream, Input);
    if (FAILED(hr))
        return hr;
    *Inserted = Node.Copy();
    return S_OK;
}

/* Undoes RxMfInsertNode */
static
VOID
RxMfRemoveInserted(
    _In_ const RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFTopologyNode* Inserted,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input)
{
    Context.Topology->RemoveNode(Inserted);
    Upstream->ConnectOutput(Output, Downstream, Input);
}

static
VOID
RxMfShutdownTransform(
    _In_ IMFActivate* Activate)
{
    Activate->ShutdownObject();
}

/* Device manager a video stream sink offers for accelerated decoding */
static
VOID
RxMfGetSinkDeviceManager(
    _In_ IMFStreamSink* StreamSink,
    _Out_ RxComPtr<IUnknown>& Manager)
{
    RxComPtr<IMFDXGIDeviceManager> Dxgi;

    Manager.Reset();
    if (SUCCEEDED(MFGetService(StreamSink, MR_VIDEO_ACCELERATION_SERVICE, IID_PPV_ARGS(Dxgi.Put()))))
    {
        Manager.Attach(Dxgi.Copy());
        return;
    }
    MFGetService(StreamSink, MR_VIDEO_ACCELERATION_SERVICE, RxIidDirect3DDeviceManager9, Manager.PutVoid());
}

/* Tries a converter between a committed upstream type and the sink */
static
HRESULT
RxMfInsertConverter(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFMediaType* Type,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ IMFStreamSink* StreamSink)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Wanted;
    RxComPtr<IUnknown> Manager;
    GUID Categories[2];
    GUID Major = GUID_NULL;
    ULONG Pass;
    HRESULT hr;

    StreamSink->GetMediaTypeHandler(Handler.Put());
    if (Handler.Get() != nullptr && FAILED(Handler->GetCurrentMediaType(Wanted.Put())))
        Handler->GetMediaTypeByIndex(0, Wanted.Put());

    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    RxMfConverterCategories(Major, Categories);
    if (Context.PreferVideoProcessor && IsEqualGUID(Major, MFMediaType_Video))
        std::swap(Categories[0], Categories[1]);
    if (IsEqualGUID(Major, MFMediaType_Video))
        RxMfGetSinkDeviceManager(StreamSink, Manager);

    for (Pass = 0; Pass < 2; Pass++)
    {
        if (IsEqualGUID(Categories[Pass], GUID_NULL))
            continue;
        if (FAILED(RxMfEnumTransforms(Context, Categories[Pass], Type, nullptr, Activates)))
            continue;

        for (const RxComPtr<IMFActivate>& Activate : Activates)
        {
            RxComPtr<IMFTopologyNode> Node;
            RxComPtr<IMFTransform> Transform;
            RxComPtr<IMFMediaType> OutputType;
            BOOLEAN D3DAware;
            GUID Clsid = GUID_NULL;
            DWORD Index;
            BOOLEAN Connected = FALSE;

            if (FAILED(RxMfActivateTransform(Context, Activate.Get(), Manager.Get(), Transform.Put(), &D3DAware)))
                continue;
            if (FAILED(Transform->SetInputType(0, Type, 0)))
            {
                RxMfShutdownTransform(Activate.Get());
                continue;
            }

            /* The converter's own offers first, then the sink's type completed from the input */
            for (Index = 0; !Connected; Index++)
            {
                hr = Transform->GetOutputAvailableType(0, Index, OutputType.Put());
                if (FAILED(hr))
                    break;
                if (SUCCEEDED(RxMfSinkAccept(StreamSink, OutputType.Get(), FALSE)) &&
                    SUCCEEDED(Transform->SetOutputType(0, OutputType.Get(), 0)))
                {
                    Connected = TRUE;
                }
            }
            if (!Connected && Wanted.Get() != nullptr &&
                SUCCEEDED(RxMfCompleteSinkType(Wanted.Get(), Type, OutputType.Put())) &&
                SUCCEEDED(RxMfSinkAccept(StreamSink, OutputType.Get(), FALSE)) &&
                SUCCEEDED(Transform->SetOutputType(0, OutputType.Get(), 0)))
            {
                Connected = TRUE;
            }
            if (!Connected || FAILED(RxMfSinkAccept(StreamSink, OutputType.Get(), TRUE)))
            {
                RxMfShutdownTransform(Activate.Get());
                continue;
            }

            Activate->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid);
            hr = RxMfInsertNode(Context, Upstream, Output, Downstream, Input, Transform.Get(), Clsid, Node.Put());
            if (FAILED(hr))
                return hr;
            if (D3DAware)
                Node->SetUINT32(MF_TOPONODE_D3DAWARE, TRUE);
            return S_OK;
        }
    }

    return MF_E_INVALIDMEDIATYPE;
}

/* Connects an upstream output straight to a sink or through one converter */
static
HRESULT
RxMfConnectTypes(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ const std::vector<RxComPtr<IMFMediaType>>& Candidates,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ IMFStreamSink* StreamSink,
    _In_ BOOLEAN AllowConverter)
{
    for (const RxComPtr<IMFMediaType>& Type : Candidates)
    {
        if (SUCCEEDED(RxMfSinkAccept(StreamSink, Type.Get(), FALSE)) &&
            SUCCEEDED(RxMfSetUpstreamType(Upstream, Output, Type.Get())) &&
            SUCCEEDED(RxMfSinkAccept(StreamSink, Type.Get(), TRUE)))
        {
            return S_OK;
        }
    }

    if (!AllowConverter)
        return MF_E_INVALIDMEDIATYPE;

    for (const RxComPtr<IMFMediaType>& Type : Candidates)
    {
        if (FAILED(RxMfSetUpstreamType(Upstream, Output, Type.Get())))
            continue;
        if (SUCCEEDED(RxMfInsertConverter(Context, Upstream, Output, Type.Get(), Downstream, Input, StreamSink)))
            return S_OK;
    }

    return MF_E_INVALIDMEDIATYPE;
}

/* Tries the decoders that take one of the upstream types */
static
HRESULT
RxMfInsertDecoder(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ const std::vector<RxComPtr<IMFMediaType>>& Candidates,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ IMFStreamSink* StreamSink,
    _Out_ IMFTopologyNode** MarkNode)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    RxComPtr<IUnknown> Manager;
    GUID Major = GUID_NULL;
    HRESULT hr;

    for (const RxComPtr<IMFMediaType>& Type : Candidates)
    {
        Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
        if (IsEqualGUID(Major, MFMediaType_Video))
            RxMfGetSinkDeviceManager(StreamSink, Manager);
        hr = RxMfEnumTransforms(Context,
                                IsEqualGUID(Major, MFMediaType_Video) ? MFT_CATEGORY_VIDEO_DECODER
                                                                      : MFT_CATEGORY_AUDIO_DECODER,
                                Type.Get(), nullptr, Activates);
        if (FAILED(hr))
            continue;

        for (const RxComPtr<IMFActivate>& Activate : Activates)
        {
            std::vector<RxComPtr<IMFMediaType>> Outputs;
            RxComPtr<IMFTopologyNode> Node;
            RxComPtr<IMFTransform> Transform;
            BOOLEAN D3DAware;
            GUID Clsid = GUID_NULL;

            if (FAILED(RxMfActivateTransform(Context, Activate.Get(), Manager.Get(), Transform.Put(), &D3DAware)))
                continue;
            if (FAILED(Transform->SetInputType(0, Type.Get(), 0)) ||
                FAILED(RxMfSetUpstreamType(Upstream, Output, Type.Get())))
            {
                RxMfShutdownTransform(Activate.Get());
                continue;
            }

            Activate->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid);
            hr = RxMfInsertNode(Context, Upstream, Output, Downstream, Input, Transform.Get(), Clsid, Node.Put());
            if (FAILED(hr))
                return hr;
            Node->SetUINT32(MF_TOPONODE_DECODER, TRUE);
            if (D3DAware)
                Node->SetUINT32(MF_TOPONODE_D3DAWARE, TRUE);

            if (SUCCEEDED(RxMfOutputCandidates(Context, Node.Get(), 0, Outputs)) &&
                SUCCEEDED(RxMfConnectTypes(Context, Node.Get(), 0, Outputs, Downstream, Input, StreamSink, TRUE)))
            {
                *MarkNode = Node.Copy();
                return S_OK;
            }

            RxMfRemoveInserted(Context, Upstream, Output, Node.Get(), Downstream, Input);
            RxMfShutdownTransform(Activate.Get());
        }
    }

    return MF_E_TOPO_CODEC_NOT_FOUND;
}

static
HRESULT
RxMfConnectToSink(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input,
    _In_ UINT32 Method,
    _Out_ IMFTopologyNode** MarkNode)
{
    std::vector<RxComPtr<IMFMediaType>> Candidates;
    RxComPtr<IMFStreamSink> StreamSink;
    DWORD Identifier = 0;
    UINT32 Kind;
    HRESULT hr;

    *MarkNode = nullptr;
    hr = RxMfGetOutputStreamSink(Downstream, StreamSink.Put());
    if (FAILED(hr))
        return MF_E_TOPO_UNSUPPORTED;
    if (SUCCEEDED(StreamSink->GetIdentifier(&Identifier)))
        Downstream->SetUINT32(MF_TOPONODE_STREAMID, Identifier);

    hr = RxMfOutputCandidates(Context, Upstream, Output, Candidates);
    if (FAILED(hr))
        return hr;

    Kind = Method & RX_CONNECT_TYPE_MASK;
    hr = RxMfConnectTypes(Context, Upstream, Output, Candidates, Downstream, Input, StreamSink.Get(),
                          (Kind & MF_CONNECT_ALLOW_CONVERTER) != 0);
    if (SUCCEEDED(hr))
        return hr;
    if ((Kind & MF_CONNECT_ALLOW_DECODER) != MF_CONNECT_ALLOW_DECODER)
        return hr;
    return RxMfInsertDecoder(Context, Upstream, Output, Candidates, Downstream, Input, StreamSink.Get(), MarkNode);
}

/* Makes sure a transform node the application placed holds a transform */
static
HRESULT
RxMfPrepareTransformNode(
    _In_ IMFTopologyNode* Node,
    _COM_Outptr_ IMFTransform** Transform)
{
    RxComPtr<IUnknown> Object;
    RxComPtr<IMFActivate> Activate;
    CLSID Clsid;
    HRESULT hr;

    *Transform = nullptr;
    if (SUCCEEDED(Node->GetObject(Object.Put())))
    {
        if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Transform))))
            return S_OK;
        hr = Object->QueryInterface(IID_PPV_ARGS(Activate.Put()));
        if (FAILED(hr))
            return MF_E_TOPO_UNSUPPORTED;
        hr = Activate->ActivateObject(IID_PPV_ARGS(Transform));
    }
    else
    {
        hr = Node->GetGUID(MF_TOPONODE_TRANSFORM_OBJECTID, &Clsid);
        if (FAILED(hr))
            return MF_E_TOPO_UNSUPPORTED;
        hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Transform));
    }
    if (SUCCEEDED(hr))
        Node->SetObject(*Transform);
    return hr;
}

/* Gives a transform node the application placed one of the upstream types */
static
HRESULT
RxMfConnectToTransform(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Upstream,
    _In_ DWORD Output,
    _In_ IMFTopologyNode* Downstream,
    _In_ DWORD Input)
{
    std::vector<RxComPtr<IMFMediaType>> Candidates;
    RxComPtr<IMFTransform> Transform;
    HRESULT hr;

    hr = RxMfPrepareTransformNode(Downstream, Transform.Put());
    if (FAILED(hr))
        return hr;
    hr = RxMfOutputCandidates(Context, Upstream, Output, Candidates);
    if (FAILED(hr))
        return hr;

    for (const RxComPtr<IMFMediaType>& Type : Candidates)
    {
        if (SUCCEEDED(Transform->SetInputType(Input, Type.Get(), MFT_SET_TYPE_TEST_ONLY)) &&
            SUCCEEDED(RxMfSetUpstreamType(Upstream, Output, Type.Get())) &&
            SUCCEEDED(Transform->SetInputType(Input, Type.Get(), 0)))
        {
            return RxMfResolveOutputs(Context, Downstream);
        }
    }

    return MF_E_INVALIDMEDIATYPE;
}

/* Resolves every link leaving a node */
static
HRESULT
RxMfResolveOutputs(
    _Inout_ RxLoadContext& Context,
    _In_ IMFTopologyNode* Node)
{
    std::vector<RxComPtr<IMFMediaType>> Candidates;
    MF_TOPOLOGY_TYPE NodeType;
    DWORD Outputs = 0;
    DWORD Output;
    HRESULT hr;

    Node->GetNodeType(&NodeType);
    Node->GetOutputCount(&Outputs);

    /* A tee hands the same type to every output */
    if (NodeType == MF_TOPOLOGY_TEE_NODE)
    {
        RxComPtr<IMFTopologyNode> Upstream;
        DWORD UpstreamOutput;

        hr = Node->GetInput(0, Upstream.Put(), &UpstreamOutput);
        if (FAILED(hr))
            return MF_E_TOPO_UNSUPPORTED;
    }

    for (Output = 0; Output < Outputs; Output++)
    {
        RxComPtr<IMFTopologyNode> Downstream;
        RxComPtr<IMFTopologyNode> Mark;
        MF_TOPOLOGY_TYPE DownstreamType;
        DWORD Input;
        UINT32 Method = MF_CONNECT_ALLOW_DECODER;

        if (FAILED(Node->GetOutput(Output, Downstream.Put(), &Input)))
            continue;
        Downstream->GetNodeType(&DownstreamType);

        switch (DownstreamType)
        {
            case MF_TOPOLOGY_OUTPUT_NODE:
                Downstream->GetUINT32(MF_TOPONODE_CONNECT_METHOD, &Method);
                hr = RxMfConnectToSink(Context, Node, Output, Downstream.Get(), Input, Method, Mark.Put());
                if (FAILED(hr) && (Method & MF_CONNECT_AS_OPTIONAL))
                    hr = MF_E_TOPO_UNSUPPORTED;
                if (FAILED(hr))
                    return hr;

                /* Samples are trimmed to the start and stop times where they are first uncompressed */
                if (Mark.Get() == nullptr && NodeType == MF_TOPOLOGY_SOURCESTREAM_NODE)
                    Mark = RxComPtr<IMFTopologyNode>(Node);
                if (Mark.Get() != nullptr)
                {
                    Mark->SetUINT32(MF_TOPONODE_MARKIN_HERE, TRUE);
                    Mark->SetUINT32(MF_TOPONODE_MARKOUT_HERE, TRUE);
                }
                break;

            case MF_TOPOLOGY_TRANSFORM_NODE:
                hr = RxMfConnectToTransform(Context, Node, Output, Downstream.Get(), Input);
                if (FAILED(hr))
                    return hr;
                break;

            case MF_TOPOLOGY_TEE_NODE:
                hr = RxMfOutputCandidates(Context, Node, Output, Candidates);
                if (SUCCEEDED(hr))
                    hr = RxMfSetUpstreamType(Node, Output, Candidates[0].Get());
                if (SUCCEEDED(hr))
                    hr = RxMfResolveOutputs(Context, Downstream.Get());
                if (FAILED(hr))
                    return hr;

                /* A source that feeds a tee is marked too, besides whatever each branch marks */
                if (NodeType == MF_TOPOLOGY_SOURCESTREAM_NODE)
                {
                    Node->SetUINT32(MF_TOPONODE_MARKIN_HERE, TRUE);
                    Node->SetUINT32(MF_TOPONODE_MARKOUT_HERE, TRUE);
                }
                break;

            default:
                return MF_E_TOPO_UNSUPPORTED;
        }
    }

    return S_OK;
}

class RxTopoLoader final : public IMFTopoLoader
{
public:
    RxTopoLoader()
    {
        MfModuleLock();
    }

    ~RxTopoLoader()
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
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTopoLoader))
        {
            *Object = static_cast<IMFTopoLoader*>(this);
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
    Load(
        _In_ IMFTopology* Input,
        _Outptr_ IMFTopology** Output,
        _In_opt_ IMFTopology* Current) override;

private:
    LONG RefCount = 1;
};

/* Checks what a partial topology holds before anything gets inserted */
static
HRESULT
RxMfValidatePartial(
    _In_ IMFTopology* Topology)
{
    RxComPtr<IMFTopologyNode> Node;
    MF_TOPOLOGY_TYPE Type;
    BOOLEAN HasSource = FALSE;
    WORD Count = 0;
    WORD Index;

    Topology->GetNodeCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        if (FAILED(Topology->GetNode(Index, Node.Put())))
            continue;
        Node->GetNodeType(&Type);
        if (Type == MF_TOPOLOGY_SOURCESTREAM_NODE)
        {
            RxComPtr<IUnknown> Object;

            HasSource = TRUE;
            if (FAILED(Node->GetUnknown(MF_TOPONODE_SOURCE, IID_PPV_ARGS(Object.Put()))) ||
                FAILED(Node->GetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, IID_PPV_ARGS(Object.Put()))) ||
                FAILED(Node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_PPV_ARGS(Object.Put()))))
            {
                return MF_E_TOPO_UNSUPPORTED;
            }
        }
        else if (Type == MF_TOPOLOGY_OUTPUT_NODE)
        {
            RxComPtr<IUnknown> Object;
            RxComPtr<IMFActivate> Activate;

            if (SUCCEEDED(Node->GetObject(Object.Put())) &&
                SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Activate.Put()))))
            {
                return MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED;
            }
        }
    }

    return HasSource ? S_OK : MF_E_TOPO_UNSUPPORTED;
}

STDMETHODIMP
RxTopoLoader::Load(
    _In_ IMFTopology* Input,
    _Outptr_ IMFTopology** Output,
    _In_opt_ IMFTopology* Current)
{
    RxComPtr<IMFCollection> Sources;
    RxComPtr<IMFTopology> Full;
    RxLoadContext Context = {};
    UINT32 Flag = 0;
    DWORD Count = 0;
    DWORD Index;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Current);

    if (Input == nullptr || Output == nullptr)
        return E_POINTER;
    *Output = nullptr;

    hr = RxMfValidatePartial(Input);
    if (FAILED(hr))
        return hr;

    hr = MFCreateTopology(Full.Put());
    if (SUCCEEDED(hr))
        hr = Full->CloneFrom(Input);
    if (FAILED(hr))
        return hr;

    Context.Topology = Full.Get();
    Context.DxvaMode = MFTOPOLOGY_DXVA_DEFAULT;
    Full->GetUINT32(MF_TOPOLOGY_DXVA_MODE, &Context.DxvaMode);
    Full->GetUINT32(MF_TOPOLOGY_HARDWARE_MODE, &Context.HardwareMode);
    if (SUCCEEDED(Full->GetUINT32(MF_TOPOLOGY_ENUMERATE_SOURCE_TYPES, &Flag)))
        Context.EnumerateSourceTypes = Flag != 0;
    Flag = 0;
    if (SUCCEEDED(Full->GetUINT32(MF_TOPOLOGY_ENABLE_XVP_FOR_PLAYBACK, &Flag)))
        Context.PreferVideoProcessor = Flag != 0;

    hr = Full->GetSourceNodeCollection(Sources.Put());
    if (FAILED(hr))
        return hr;
    Sources->GetElementCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        RxComPtr<IMFTopologyNode> Node;
        RxComPtr<IUnknown> Element;
        UINT64 Start;

        Sources->GetElement(Index, Element.Put());
        if (Element.Get() == nullptr || FAILED(Element->QueryInterface(IID_PPV_ARGS(Node.Put()))))
            continue;
        if (FAILED(Node->GetUINT64(MF_TOPONODE_MEDIASTART, &Start)))
            Node->SetUINT64(MF_TOPONODE_MEDIASTART, 0);
        hr = RxMfResolveOutputs(Context, Node.Get());
        if (FAILED(hr))
            return hr;
    }

    Full->SetUINT32(MF_TOPOLOGY_RESOLUTION_STATUS, MF_TOPOLOGY_RESOLUTION_SUCCEEDED);
    *Output = Full.Copy();
    return S_OK;
}

HRESULT
WINAPI
MFCreateTopoLoader(
    _Outptr_ IMFTopoLoader** Loader)
{
    if (Loader == nullptr)
        return E_POINTER;
    *Loader = new (std::nothrow) RxTopoLoader();
    return *Loader != nullptr ? S_OK : E_OUTOFMEMORY;
}
