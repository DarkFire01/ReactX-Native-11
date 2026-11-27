/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source reader output types, decoders and converters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "reader.hpp"

#include <wmcodecdsp.h>

/* Picks the transform registered under Clsid when the list has it, the first one otherwise */
static
HRESULT
RwActivatePreferred(
    _In_ REFGUID Category,
    _In_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_ const MFT_REGISTER_TYPE_INFO* Output,
    _In_ REFCLSID Preferred,
    _In_opt_ IUnknown* D3DManager,
    _Out_ RwTransform& Node)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    GUID Clsid;
    SIZE_T Index;
    HRESULT hr;

    hr = RwEnumTransforms(Category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                          Input, Output, Activates);
    if (FAILED(hr))
        return hr;
    if (Activates.empty())
        return MF_E_TOPO_CODEC_NOT_FOUND;

    for (Index = 0; Index < Activates.size(); Index++)
    {
        if (SUCCEEDED(Activates[Index]->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid)) &&
            IsEqualGUID(Clsid, Preferred))
        {
            break;
        }
    }
    if (Index == Activates.size())
        Index = 0;

    return RwActivateTransform(Activates[Index].Get(), Category, D3DManager, nullptr, Node);
}

static
VOID
RwShutdownNode(
    _Inout_ RwTransform& Node)
{
    if (Node.Activate.Get() != nullptr)
        Node.Activate->ShutdownObject();
    Node.Activate.Reset();
    Node.Mft.Reset();
}

HRESULT
RwSourceReader::AddVideoConverter(
    _In_ IMFMediaType* Input,
    _In_ IMFMediaType* Wanted,
    _Inout_ RwTransformChain& Chain,
    _COM_Outptr_ IMFMediaType** Output)
{
    MFT_REGISTER_TYPE_INFO InputInfo = { MFMediaType_Video, RwGetSubtype(Input) };
    MFT_REGISTER_TYPE_INFO OutputInfo = { MFMediaType_Video, RwGetSubtype(Wanted) };
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IMFMediaType> Layout;
    RwTransform Node;
    UINT64 Packed;
    HRESULT hr;

    *Output = nullptr;
    if (AdvancedProcessing)
    {
        hr = RwActivatePreferred(MFT_CATEGORY_VIDEO_PROCESSOR, &InputInfo, &OutputInfo, CLSID_VideoProcessorMFT,
                                 D3DManager.Get(), Node);
        if (FAILED(hr))
            return hr;

        /* The processor output carries only what the caller asked for plus the frame layout */
        hr = MFCreateMediaType(Type.Put());
        if (SUCCEEDED(hr))
            hr = Wanted->CopyAllItems(Type.Get());
        if (FAILED(hr))
        {
            RwShutdownNode(Node);
            return hr;
        }
        for (const GUID* Key : { &MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE })
        {
            if (FAILED(Type->GetUINT64(*Key, &Packed)) && SUCCEEDED(Input->GetUINT64(*Key, &Packed)))
                Type->SetUINT64(*Key, Packed);
        }
        if (FAILED(Type->GetItem(MF_MT_INTERLACE_MODE, nullptr)))
            Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        Type->SetUINT32(MF_MT_COMPRESSED, FALSE);
        Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        Node.Category = MFT_CATEGORY_VIDEO_PROCESSOR;
    }
    else
    {
        hr = RwCreateTransform(CLSID_CColorConvertDMO, MFT_CATEGORY_VIDEO_EFFECT, Node);
        if (FAILED(hr))
            return hr;

        /* The color converter keeps the frame as it is and only changes the format */
        hr = RwCloneType(Input, Type.Put());
        if (FAILED(hr))
        {
            RwShutdownNode(Node);
            return hr;
        }
        Type->SetGUID(MF_MT_SUBTYPE, RwGetSubtype(Wanted));
        Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        RwUpdateVideoLayout(Type.Get());
        if (!RwTypeSatisfies(Wanted, Type.Get()))
        {
            RX_TRACE(L"color converter cannot give what was asked for");
            RwShutdownNode(Node);
            return MF_E_INVALIDMEDIATYPE;
        }
        Node.Hidden = TRUE;
        Node.FollowInput = TRUE;
    }

    /* The processor is told the layout, so RGB comes out top-down, though the application is not shown it */
    hr = RwCloneType(Type.Get(), Layout.Put());
    if (SUCCEEDED(hr))
    {
        RwUpdateVideoLayout(Layout.Get());
        hr = Node.Mft->SetInputType(Node.InputId, Input, 0);
    }
    if (SUCCEEDED(hr))
        hr = RwSetOutputType(Node, Layout.Get());
    if (FAILED(hr))
    {
        RX_TRACE(L"video converter refused the types (0x%08lX)", hr);
        RwShutdownNode(Node);
        return MF_E_INVALIDMEDIATYPE;
    }

    Chain.Append(std::move(Node));
    *Output = Type.Copy();
    return S_OK;
}

HRESULT
RwSourceReader::AddAudioConverter(
    _In_ IMFMediaType* Input,
    _In_ IMFMediaType* Wanted,
    _Inout_ RwTransformChain& Chain,
    _COM_Outptr_ IMFMediaType** Output)
{
    static const GUID* const Copied[] =
    {
        &MF_MT_AUDIO_SAMPLES_PER_SECOND,
        &MF_MT_AUDIO_NUM_CHANNELS,
    };
    RxComPtr<IMFMediaType> Type;
    RwTransform Node;
    UINT32 Value;
    HRESULT hr;

    *Output = nullptr;
    if (!RwIsUncompressedSubtype(MFMediaType_Audio, RwGetSubtype(Wanted)))
        return MF_E_INVALIDMEDIATYPE;

    hr = RwCreateTransform(CLSID_CResamplerMediaObject, MFT_CATEGORY_AUDIO_EFFECT, Node);
    if (FAILED(hr))
        return hr;

    hr = MFCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = Wanted->CopyAllItems(Type.Get());
    if (FAILED(hr))
    {
        RwShutdownNode(Node);
        return hr;
    }

    for (const GUID* Key : Copied)
    {
        if (FAILED(Type->GetUINT32(*Key, &Value)) && SUCCEEDED(Input->GetUINT32(*Key, &Value)))
            Type->SetUINT32(*Key, Value);
    }
    Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
    RwUpdateAudioLayout(Type.Get(), TRUE);

    hr = Node.Mft->SetInputType(Node.InputId, Input, 0);
    if (SUCCEEDED(hr))
        hr = RwSetOutputType(Node, Type.Get());
    if (FAILED(hr))
    {
        RwShutdownNode(Node);
        return MF_E_INVALIDMEDIATYPE;
    }

    Node.Category = MFT_CATEGORY_AUDIO_EFFECT;
    Chain.Append(std::move(Node));
    *Output = Type.Copy();
    return S_OK;
}

HRESULT
RwSourceReader::BuildDecoder(
    _In_ RwReaderStream& Stream,
    _In_ IMFMediaType* Native,
    _In_ IMFMediaType* Wanted,
    _Inout_ RwTransformChain& Chain,
    _COM_Outptr_ IMFMediaType** Output)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    MFT_REGISTER_TYPE_INFO InputInfo = { Stream.Major, RwGetSubtype(Native) };
    RxComPtr<IMFMediaType> Decoded;
    BOOLEAN Video = IsEqualGUID(Stream.Major, MFMediaType_Video) != FALSE;
    BOOLEAN CanConvert;
    BOOLEAN Accepted = FALSE;
    const GUID& Category = Video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER;
    UINT32 Flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;
    SIZE_T Index;
    HRESULT hr;

    *Output = nullptr;
    if (HardwareTransforms)
        Flags |= MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE;

    hr = RwEnumTransforms(Category, Flags, &InputInfo, nullptr, Activates);
    if (FAILED(hr))
        return hr;

    CanConvert = Video ? (VideoProcessing || AdvancedProcessing) : (BOOLEAN)!DisableConverters;
    for (Index = 0; Index < Activates.size(); Index++)
    {
        RwTransform Node;

        hr = RwActivateTransform(Activates[Index].Get(), Category, Video ? D3DManager.Get() : nullptr,
                                 Settings.Get(), Node);
        if (FAILED(hr))
            continue;

        hr = Node.Mft->SetInputType(Node.InputId, Native, 0);
        if (FAILED(hr))
        {
            RwShutdownNode(Node);
            continue;
        }
        Accepted = TRUE;

        hr = RwFindOutputType(Node, Wanted, Decoded.Put());
        if (SUCCEEDED(hr) && SUCCEEDED(RwSetOutputType(Node, Decoded.Get())))
        {
            Chain.Append(std::move(Node));
            return RwCloneType(Decoded.Get(), Output);
        }

        if (!CanConvert)
        {
            RwShutdownNode(Node);
            continue;
        }

        /* Audio converts from the closest format the decoder offers, video from its preferred one */
        hr = E_FAIL;
        if (!Video)
        {
            RxComPtr<IMFMediaType> Same;

            if (SUCCEEDED(MFCreateMediaType(Same.Put())))
            {
                Same->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                Same->SetGUID(MF_MT_SUBTYPE, RwGetSubtype(Wanted));
                hr = RwFindOutputType(Node, Same.Get(), Decoded.Put());
            }
        }
        if (FAILED(hr))
            hr = RwFindOutputType(Node, nullptr, Decoded.Put());
        if (SUCCEEDED(hr))
            hr = RwSetOutputType(Node, Decoded.Get());
        if (FAILED(hr))
        {
            RwShutdownNode(Node);
            continue;
        }

        Chain.Append(std::move(Node));
        if (Video)
            hr = AddVideoConverter(Decoded.Get(), Wanted, Chain, Output);
        else
            hr = AddAudioConverter(Decoded.Get(), Wanted, Chain, Output);
        if (SUCCEEDED(hr))
            return hr;
        Chain.Clear();
    }

    return Accepted ? MF_E_INVALIDMEDIATYPE : MF_E_TOPO_CODEC_NOT_FOUND;
}

HRESULT
RwSourceReader::ConfigureStream(
    _In_ DWORD Index,
    _In_ IMFMediaType* Wanted)
{
    RwReaderStream& Stream = Streams[Index];
    RxComPtr<IMFMediaType> Native;
    RxComPtr<IMFMediaType> Output;
    RwTransformChain Chain;
    DWORD TypeIndex;
    HRESULT hr;

    if (!IsEqualGUID(RwGetMajorType(Wanted), Stream.Major))
        return MF_E_INVALIDMEDIATYPE;

    /* What was decoded in the old format is not wanted any more; samples from the source still are */
    Stream.Outputs.clear();
    Stream.Draining = FALSE;

    for (TypeIndex = 0; SUCCEEDED(Stream.Handler->GetMediaTypeByIndex(TypeIndex, Native.Put())); TypeIndex++)
    {
        if (!RwTypeSatisfies(Wanted, Native.Get()))
            continue;

        hr = Stream.Handler->SetCurrentMediaType(Native.Get());
        if (FAILED(hr))
            return hr;
        Stream.Chain.Clear();
        Stream.TypeInvalid = FALSE;
        return RwCloneType(Native.Get(), Stream.Current.Put());
    }

    hr = Stream.Handler->GetCurrentMediaType(Native.Put());
    if (FAILED(hr))
        return hr;

    Stream.Chain.Clear();
    if (RwIsUncompressedType(Native.Get()))
    {
        if (IsEqualGUID(Stream.Major, MFMediaType_Video))
            hr = (VideoProcessing || AdvancedProcessing) ? AddVideoConverter(Native.Get(), Wanted, Chain, Output.Put())
                                                         : MF_E_INVALIDMEDIATYPE;
        else
            hr = DisableConverters ? MF_E_INVALIDMEDIATYPE : AddAudioConverter(Native.Get(), Wanted, Chain,
                                                                               Output.Put());
    }
    else
    {
        hr = BuildDecoder(Stream, Native.Get(), Wanted, Chain, Output.Put());
    }

    if (FAILED(hr))
    {
        RX_TRACE(L"stream %lu has no way to %s (0x%08lX)", Index,
                 RxMfGuidName(RwGetSubtype(Wanted)) != nullptr ? RxMfGuidName(RwGetSubtype(Wanted)) : L"?", hr);
        Stream.TypeInvalid = TRUE;
        return hr;
    }

    Stream.Chain = std::move(Chain);
    Stream.Chain.Begin();
    Stream.TypeInvalid = FALSE;
    Stream.Current = Output;
    return S_OK;
}
