/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Chains of decoders, encoders and converters, synchronous or asynchronous
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfreadwrite.hpp"

HRESULT
RwEnumTransforms(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ std::vector<RxComPtr<IMFActivate>>& Activates)
{
    IMFActivate** List = nullptr;
    UINT32 Count = 0;
    UINT32 Index;
    HRESULT hr;

    hr = MFTEnumEx(Category, Flags, Input, Output, &List, &Count);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Count; Index++)
    {
        Activates.emplace_back(List[Index]);
        List[Index]->Release();
    }
    CoTaskMemFree(List);
    return S_OK;
}

HRESULT
RwWrapTransform(
    _In_ IMFTransform* Mft,
    _In_ REFGUID Category,
    _In_opt_ IUnknown* D3DManager,
    _Out_ RwTransform& Node)
{
    RxComPtr<IMFAttributes> Attributes;
    RxComPtr<IMFDXGIDeviceManager> DxgiManager;
    GUID AwareKey;
    HRESULT hr;

    Node.Mft = Mft;
    Node.Category = Category;

    if (SUCCEEDED(Mft->GetAttributes(Attributes.Put())) && Attributes.Get() != nullptr &&
        MFGetAttributeUINT32(Attributes.Get(), MF_TRANSFORM_ASYNC, FALSE))
    {
        hr = Attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        if (FAILED(hr))
            return hr;
        hr = Mft->QueryInterface(IID_PPV_ARGS(Node.Events.Put()));
        if (FAILED(hr))
            return hr;
        Node.Async = TRUE;
    }

    hr = Mft->GetStreamIDs(1, &Node.InputId, 1, &Node.OutputId);
    if (FAILED(hr))
    {
        Node.InputId = 0;
        Node.OutputId = 0;
    }

    if (D3DManager != nullptr && Attributes.Get() != nullptr)
    {
        AwareKey = SUCCEEDED(D3DManager->QueryInterface(IID_PPV_ARGS(DxgiManager.Put()))) ? MF_SA_D3D11_AWARE
                                                                                         : MF_SA_D3D_AWARE;
        if (MFGetAttributeUINT32(Attributes.Get(), AwareKey, FALSE))
        {
            hr = Mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(D3DManager));
            if (FAILED(hr))
                RX_TRACE(L"transform %p refused the D3D manager (0x%08lX)", Mft, hr);
        }
    }

    return S_OK;
}

HRESULT
RwCreateTransform(
    _In_ REFCLSID Clsid,
    _In_ REFGUID Category,
    _Out_ RwTransform& Node)
{
    RxComPtr<IMFTransform> Mft;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Mft.Put()));
    if (FAILED(hr))
        return hr;
    return RwWrapTransform(Mft.Get(), Category, nullptr, Node);
}

HRESULT
RwActivateTransform(
    _In_ IMFActivate* Activate,
    _In_ REFGUID Category,
    _In_opt_ IUnknown* D3DManager,
    _In_opt_ IMFAttributes* Settings,
    _Out_ RwTransform& Node)
{
    RxComPtr<IMFTransform> Mft;
    RxComPtr<IMFAttributes> Attributes;
    HRESULT hr;

    hr = Activate->ActivateObject(IID_PPV_ARGS(Mft.Put()));
    if (FAILED(hr))
        return hr;

    Node.Activate = Activate;
    hr = RwWrapTransform(Mft.Get(), Category, D3DManager, Node);
    if (FAILED(hr))
    {
        Activate->ShutdownObject();
        Node.Activate.Reset();
        Node.Mft.Reset();
        return hr;
    }

    if (Settings != nullptr && MFGetAttributeUINT32(Settings, MF_LOW_LATENCY, FALSE) &&
        SUCCEEDED(Mft->GetAttributes(Attributes.Put())) && Attributes.Get() != nullptr)
    {
        Attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    }

    return S_OK;
}

HRESULT
RwSetOutputType(
    _Inout_ RwTransform& Node,
    _In_ IMFMediaType* Type)
{
    HRESULT hr;

    hr = Node.Mft->SetOutputType(Node.OutputId, Type, 0);
    if (SUCCEEDED(hr))
        Node.OutputSubtype = RwGetSubtype(Type);
    return hr;
}

HRESULT
RwFindOutputType(
    _In_ RwTransform& Node,
    _In_opt_ IMFMediaType* Wanted,
    _COM_Outptr_ IMFMediaType** Type)
{
    RxComPtr<IMFMediaType> Candidate;
    DWORD Index;
    HRESULT hr;

    *Type = nullptr;
    for (Index = 0;; Index++)
    {
        hr = Node.Mft->GetOutputAvailableType(Node.OutputId, Index, Candidate.Put());
        if (FAILED(hr))
            return hr == MF_E_NO_MORE_TYPES ? MF_E_INVALIDMEDIATYPE : hr;

        if (Wanted == nullptr || RwTypeSatisfies(Wanted, Candidate.Get()))
        {
            *Type = Candidate.Copy();
            return S_OK;
        }
    }
}

VOID
RwTransformChain::Clear(VOID)
{
    RxComPtr<IMFShutdown> Shutdown;

    for (RwTransform& Node : Nodes)
    {
        if (Node.Activate.Get() != nullptr)
            Node.Activate->ShutdownObject();
        else if (SUCCEEDED(Node.Mft->QueryInterface(IID_PPV_ARGS(Shutdown.Put()))))
            Shutdown->Shutdown();
    }
    Nodes.clear();
    TypeChanged = FALSE;
}

VOID
RwTransformChain::RemoveAppTransforms(VOID)
{
    SIZE_T Index = 0;

    while (Index < Nodes.size())
    {
        if (!Nodes[Index].AddedByApp)
        {
            Index++;
            continue;
        }
        if (Nodes[Index].Activate.Get() != nullptr)
            Nodes[Index].Activate->ShutdownObject();
        Nodes.erase(Nodes.begin() + Index);
    }
}

VOID
RwTransformChain::Begin(VOID)
{
    for (RwTransform& Node : Nodes)
    {
        Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        Node.Drained = FALSE;
    }
}

HRESULT
RwTransformChain::GetOutputType(
    _COM_Outptr_ IMFMediaType** Type)
{
    *Type = nullptr;
    if (Nodes.empty())
        return MF_E_NOT_INITIALIZED;
    if (Nodes.back().Reported.Get() != nullptr)
    {
        *Type = Nodes.back().Reported.Copy();
        return S_OK;
    }
    return Nodes.back().Mft->GetOutputCurrentType(Nodes.back().OutputId, Type);
}

HRESULT
RwTransformChain::Process(
    _In_ IMFSample* Sample,
    _Inout_ RwSampleQueue& Outputs)
{
    if (Nodes.empty())
    {
        Outputs.emplace_back(Sample);
        return S_OK;
    }
    return Feed(0, Sample, Outputs);
}

HRESULT
RwTransformChain::Forward(
    _In_ SIZE_T Index,
    _In_ IMFSample* Sample,
    _Inout_ RwSampleQueue& Outputs)
{
    if (Index + 1 >= Nodes.size())
    {
        Outputs.emplace_back(Sample);
        return S_OK;
    }
    return Feed(Index + 1, Sample, Outputs);
}

HRESULT
RwTransformChain::HandleEvent(
    _In_ SIZE_T Index,
    _In_ BOOLEAN Wait,
    _Inout_ RwSampleQueue& Outputs,
    _Out_ MediaEventType* Type)
{
    RxComPtr<IMFMediaEvent> Event;
    HRESULT Status = S_OK;
    HRESULT hr;

    *Type = MEUnknown;
    hr = Nodes[Index].Events->GetEvent(Wait ? 0 : MF_EVENT_FLAG_NO_WAIT, Event.Put());
    if (hr == MF_E_NO_EVENTS_AVAILABLE)
        return S_OK;
    if (FAILED(hr))
        return hr;

    Event->GetType(Type);
    Event->GetStatus(&Status);
    if (FAILED(Status))
        return Status;

    switch (*Type)
    {
        case METransformNeedInput:
            Nodes[Index].NeedInput++;
            return S_OK;

        case METransformHaveOutput:
            return Pull(Index, TRUE, Outputs);

        case MEError:
            return Status == S_OK ? E_FAIL : Status;

        default:
            return S_OK;
    }
}

HRESULT
RwTransformChain::Feed(
    _In_ SIZE_T Index,
    _In_ IMFSample* Sample,
    _Inout_ RwSampleQueue& Outputs)
{
    RwTransform& Node = Nodes[Index];
    MediaEventType Type;
    HRESULT hr;

    if (Node.Drained)
    {
        Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        Node.Drained = FALSE;
    }

    if (!Node.Async)
    {
        hr = Node.Mft->ProcessInput(Node.InputId, Sample, 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            hr = Pull(Index, FALSE, Outputs);
            if (SUCCEEDED(hr))
                hr = Node.Mft->ProcessInput(Node.InputId, Sample, 0);
        }
        if (FAILED(hr))
            return hr;
        return Pull(Index, FALSE, Outputs);
    }

    for (;;)
    {
        while (Nodes[Index].NeedInput == 0)
        {
            hr = HandleEvent(Index, TRUE, Outputs, &Type);
            if (FAILED(hr))
                return hr;
        }

        hr = Nodes[Index].Mft->ProcessInput(Nodes[Index].InputId, Sample, 0);
        Nodes[Index].NeedInput--;
        if (hr != MF_E_NOTACCEPTING)
            break;

        /* The transform asked for less than it was counted for; wait for its next request */
        Nodes[Index].NeedInput = 0;
    }
    if (FAILED(hr))
        return hr;

    /* Collect whatever it already has ready */
    do
    {
        hr = HandleEvent(Index, FALSE, Outputs, &Type);
    } while (SUCCEEDED(hr) && Type != MEUnknown);

    return hr;
}

static
HRESULT
RwAllocateOutput(
    _In_ IMFTransform* Mft,
    _In_ DWORD OutputId,
    _In_ const MFT_OUTPUT_STREAM_INFO& Info,
    _COM_Outptr_ IMFSample** Result)
{
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMFSample> Sample;
    UINT32 Width;
    UINT32 Height;
    UINT32 Size;
    DWORD Length = Info.cbSize;
    HRESULT hr;

    *Result = nullptr;
    if (SUCCEEDED(Mft->GetOutputCurrentType(OutputId, Type.Put())))
    {
        if (IsEqualGUID(RwGetMajorType(Type.Get()), MFMediaType_Video))
        {
            if (SUCCEEDED(MFGetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, &Width, &Height)) &&
                SUCCEEDED(MFCalculateImageSize(RwGetSubtype(Type.Get()), Width, Height, &Size)) && Size > Length)
            {
                Length = Size;
            }
        }
        else
        {
            /* Half a second, so a decoder or converter can hand back all it has in one sample */
            Size = MFGetAttributeUINT32(Type.Get(), MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0) / 2;
            if (Size > Length)
                Length = Size;
        }
    }
    if (Length == 0)
        Length = 0x100000;

    hr = MFCreateAlignedMemoryBuffer(Length, Info.cbAlignment > 1 ? Info.cbAlignment - 1 : 0, Buffer.Put());
    if (SUCCEEDED(hr))
        hr = MFCreateSample(Sample.Put());
    if (SUCCEEDED(hr))
        hr = Sample->AddBuffer(Buffer.Get());
    if (FAILED(hr))
        return hr;

    *Result = Sample.Copy();
    return S_OK;
}

HRESULT
RwTransformChain::Pull(
    _In_ SIZE_T Index,
    _In_ BOOLEAN Once,
    _Inout_ RwSampleQueue& Outputs)
{
    MFT_OUTPUT_STREAM_INFO Info;
    MFT_OUTPUT_DATA_BUFFER Data;
    RxComPtr<IMFSample> Allocated;
    RxComPtr<IMFSample> Produced;
    DWORD Status;
    HRESULT hr;

    for (;;)
    {
        RwTransform& Node = Nodes[Index];

        Allocated.Reset();
        hr = Node.Mft->GetOutputStreamInfo(Node.OutputId, &Info);
        if (FAILED(hr))
            return hr;
        if (!(Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)))
        {
            hr = RwAllocateOutput(Node.Mft.Get(), Node.OutputId, Info, Allocated.Put());
            if (FAILED(hr))
                return hr;
        }

        ZeroMemory(&Data, sizeof(Data));
        Data.dwStreamID = Node.OutputId;
        Data.pSample = Allocated.Get();
        Status = 0;
        hr = Node.Mft->ProcessOutput(0, 1, &Data, &Status);
        if (Data.pEvents != nullptr)
            Data.pEvents->Release();

        /* A sample the transform supplied belongs to us now */
        Produced.Reset();
        if (Data.pSample != nullptr && Data.pSample != Allocated.Get())
            Produced.Attach(Data.pSample);
        else if (Data.pSample != nullptr)
            Produced = Allocated;

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_FALSE;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            hr = Renegotiate(Index);
            if (FAILED(hr))
                return hr;
            continue;
        }
        if (FAILED(hr))
            return hr;

        if (Produced.Get() != nullptr && !(Data.dwStatus & MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE))
        {
            hr = Forward(Index, Produced.Get(), Outputs);
            if (FAILED(hr))
                return hr;
        }
        else if (!Node.Async)
        {
            return S_FALSE;
        }

        if (Once)
            return S_OK;
    }
}

HRESULT
RwTransformChain::Renegotiate(
    _In_ SIZE_T Index)
{
    RxComPtr<IMFMediaType> Chosen;
    RxComPtr<IMFMediaType> Candidate;
    RxComPtr<IMFMediaType> NextOutput;
    RxComPtr<IMFMediaType> Reported;
    DWORD TypeIndex;
    UINT64 Size;
    HRESULT hr;

    for (TypeIndex = 0;; TypeIndex++)
    {
        hr = Nodes[Index].Mft->GetOutputAvailableType(Nodes[Index].OutputId, TypeIndex, Candidate.Put());
        if (FAILED(hr))
            break;
        if (Chosen.Get() == nullptr)
            Chosen = Candidate;
        if (IsEqualGUID(RwGetSubtype(Candidate.Get()), Nodes[Index].OutputSubtype))
        {
            Chosen = Candidate;
            break;
        }
    }
    if (Chosen.Get() == nullptr)
        return FAILED(hr) ? hr : MF_E_INVALIDMEDIATYPE;

    hr = RwSetOutputType(Nodes[Index], Chosen.Get());
    if (FAILED(hr))
        return hr;
    TypeChanged = TRUE;

    if (Index + 1 >= Nodes.size())
        return S_OK;

    RwTransform& Next = Nodes[Index + 1];
    hr = Next.Mft->GetOutputCurrentType(Next.OutputId, NextOutput.Put());
    if (FAILED(hr))
        return hr;

    /* A converter keeps its output format and takes on the new frame size; the application sees the new input */
    if (Next.FollowInput)
    {
        hr = RwCloneType(Chosen.Get(), Reported.Put());
        if (FAILED(hr))
            return hr;
        Reported->SetGUID(MF_MT_SUBTYPE, Next.OutputSubtype);
        Reported->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        RwUpdateVideoLayout(Reported.Get());
        Next.Reported = Reported;

        if (SUCCEEDED(Chosen->GetUINT64(MF_MT_FRAME_SIZE, &Size)))
            NextOutput->SetUINT64(MF_MT_FRAME_SIZE, Size);
        RwUpdateVideoLayout(NextOutput.Get());
    }

    Next.Mft->SetOutputType(Next.OutputId, nullptr, 0);
    hr = Next.Mft->SetInputType(Next.InputId, Chosen.Get(), 0);
    if (SUCCEEDED(hr))
        hr = RwSetOutputType(Next, NextOutput.Get());
    return hr;
}

VOID
RwTransformChain::BeginDrain(VOID)
{
    DrainIndex = 0;
    for (RwTransform& Node : Nodes)
        Node.DrainSent = FALSE;
}

HRESULT
RwTransformChain::DrainStep(
    _Inout_ RwSampleQueue& Outputs,
    _Out_ BOOLEAN* Done)
{
    MediaEventType Type;
    HRESULT hr;

    *Done = FALSE;
    while (DrainIndex < Nodes.size())
    {
        RwTransform& Node = Nodes[DrainIndex];

        if (!Node.DrainSent)
        {
            Node.DrainSent = TRUE;
            if (Node.Drained)
            {
                DrainIndex++;
                continue;
            }
            Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            hr = Node.Mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
            if (FAILED(hr))
                return hr;
        }

        if (!Node.Async)
        {
            hr = Pull(DrainIndex, TRUE, Outputs);
            if (FAILED(hr))
                return hr;
            if (hr == S_OK)
                return S_OK;
        }
        else
        {
            hr = HandleEvent(DrainIndex, TRUE, Outputs, &Type);
            if (FAILED(hr))
                return hr;
            if (Type == METransformHaveOutput)
                return S_OK;
            if (Type != METransformDrainComplete)
                continue;
        }

        Nodes[DrainIndex].Drained = TRUE;
        DrainIndex++;
    }

    *Done = TRUE;
    return S_OK;
}

HRESULT
RwTransformChain::Drain(
    _Inout_ RwSampleQueue& Outputs)
{
    BOOLEAN Done = FALSE;
    HRESULT hr = S_OK;

    BeginDrain();
    while (!Done && SUCCEEDED(hr))
        hr = DrainStep(Outputs, &Done);
    return hr;
}

VOID
RwTransformChain::Flush(VOID)
{
    RxComPtr<IMFMediaEvent> Event;
    MediaEventType Type;

    for (RwTransform& Node : Nodes)
    {
        Node.Mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        if (!Node.Async)
            continue;

        /* Output that was signaled before the flush is gone; requests for input still stand */
        while (SUCCEEDED(Node.Events->GetEvent(MF_EVENT_FLAG_NO_WAIT, Event.Put())))
        {
            if (SUCCEEDED(Event->GetType(&Type)) && Type == METransformNeedInput)
                Node.NeedInput++;
        }
    }
}
