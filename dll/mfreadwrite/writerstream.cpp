/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sink writer encoders and converters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "writer.hpp"

#include <wmcodecdsp.h>

/* Encoding parameters are codec API properties; the ones the encoder does not know are left out */
static
VOID
RwApplyEncodingParameters(
    _In_ IMFTransform* Encoder,
    _In_opt_ IMFAttributes* Parameters)
{
    RxComPtr<ICodecAPI> Codec;
    PROPVARIANT Value;
    VARIANT Converted;
    UINT32 Count = 0;
    UINT32 Index;
    GUID Key;

    if (Parameters == nullptr || FAILED(Encoder->QueryInterface(IID_PPV_ARGS(Codec.Put()))))
        return;

    Parameters->GetCount(&Count);
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        if (FAILED(Parameters->GetItemByIndex(Index, &Key, &Value)))
            continue;

        VariantInit(&Converted);
        switch (Value.vt)
        {
            case VT_UI4:
                Converted.vt = VT_UI4;
                Converted.ulVal = Value.ulVal;
                break;
            case VT_UI8:
                Converted.vt = VT_UI8;
                Converted.ullVal = Value.uhVal.QuadPart;
                break;
            case VT_R8:
                Converted.vt = VT_R8;
                Converted.dblVal = Value.dblVal;
                break;
            default:
                break;
        }

        if (Converted.vt != VT_EMPTY && Codec->IsSupported(&Key) == S_OK)
            Codec->SetValue(&Key, &Converted);
        PropVariantClear(&Value);
    }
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

static
BOOLEAN
RwSameRawFormat(
    _In_ IMFMediaType* Input,
    _In_ IMFMediaType* Target)
{
    static const GUID* const VideoKeys[] = { &MF_MT_FRAME_SIZE };
    static const GUID* const AudioKeys[] =
    {
        &MF_MT_AUDIO_SAMPLES_PER_SECOND,
        &MF_MT_AUDIO_NUM_CHANNELS,
        &MF_MT_AUDIO_BITS_PER_SAMPLE,
    };
    BOOLEAN Video = IsEqualGUID(RwGetMajorType(Input), MFMediaType_Video) != FALSE;
    const GUID* const* Keys = Video ? VideoKeys : AudioKeys;
    SIZE_T Count = Video ? _countof(VideoKeys) : _countof(AudioKeys);
    PROPVARIANT Ours;
    BOOL Equal;
    SIZE_T Index;

    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Ours);
        if (FAILED(Target->GetItem(*Keys[Index], &Ours)))
            continue;
        Equal = FALSE;
        Input->CompareItem(*Keys[Index], Ours, &Equal);
        PropVariantClear(&Ours);
        if (!Equal)
            return FALSE;
    }
    return TRUE;
}

HRESULT
RwSinkWriter::AddConverter(
    _In_ IMFMediaType* Input,
    _In_ IMFMediaType* Output,
    _Inout_ RwTransformChain& Chain)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    GUID Major = RwGetMajorType(Input);
    MFT_REGISTER_TYPE_INFO InputInfo = { Major, RwGetSubtype(Input) };
    MFT_REGISTER_TYPE_INFO OutputInfo = { Major, RwGetSubtype(Output) };
    const GUID* Category;
    const CLSID* Preferred;
    RwTransform Node;
    GUID Clsid;
    SIZE_T Index;
    HRESULT hr;

    if (DisableConverters)
        return MF_E_INVALIDMEDIATYPE;

    if (IsEqualGUID(Major, MFMediaType_Audio))
    {
        Category = &MFT_CATEGORY_AUDIO_EFFECT;
        Preferred = &CLSID_CResamplerMediaObject;
    }
    else
    {
        Category = &MFT_CATEGORY_VIDEO_PROCESSOR;
        Preferred = &CLSID_VideoProcessorMFT;
    }

    if (IsEqualGUID(*Category, MFT_CATEGORY_VIDEO_PROCESSOR))
    {
        hr = RwEnumTransforms(*Category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                              &InputInfo, &OutputInfo, Activates);
        if (FAILED(hr))
            return hr;
        if (Activates.empty())
            return MF_E_TOPO_CODEC_NOT_FOUND;

        for (Index = 0; Index < Activates.size(); Index++)
        {
            if (SUCCEEDED(Activates[Index]->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid)) &&
                IsEqualGUID(Clsid, *Preferred))
            {
                break;
            }
        }
        if (Index == Activates.size())
            Index = 0;
        hr = RwActivateTransform(Activates[Index].Get(), *Category, D3DManager.Get(), nullptr, Node);
    }
    else
    {
        hr = RwCreateTransform(*Preferred, *Category, Node);
    }
    if (FAILED(hr))
        return hr;

    hr = Node.Mft->SetInputType(Node.InputId, Input, 0);
    if (SUCCEEDED(hr))
        hr = RwSetOutputType(Node, Output);
    if (FAILED(hr))
    {
        RwShutdownNode(Node);
        return MF_E_INVALIDMEDIATYPE;
    }

    Chain.Append(std::move(Node));
    return S_OK;
}

/* Fills in what an encoder's input type leaves open from what the application feeds */
static
HRESULT
RwCompleteInputType(
    _In_ IMFMediaType* Candidate,
    _In_ IMFMediaType* Input,
    _COM_Outptr_ IMFMediaType** Completed)
{
    static const GUID* const Keys[] =
    {
        &MF_MT_FRAME_SIZE,
        &MF_MT_FRAME_RATE,
        &MF_MT_PIXEL_ASPECT_RATIO,
        &MF_MT_INTERLACE_MODE,
        &MF_MT_AUDIO_SAMPLES_PER_SECOND,
        &MF_MT_AUDIO_NUM_CHANNELS,
    };
    RxComPtr<IMFMediaType> Type;
    PROPVARIANT Value;
    HRESULT hr;

    *Completed = nullptr;
    hr = RwCloneType(Candidate, Type.Put());
    if (FAILED(hr))
        return hr;

    for (const GUID* Key : Keys)
    {
        PropVariantInit(&Value);
        if (FAILED(Type->GetItem(*Key, nullptr)) && SUCCEEDED(Input->GetItem(*Key, &Value)))
            Type->SetItem(*Key, Value);
        PropVariantClear(&Value);
    }

    if (IsEqualGUID(RwGetMajorType(Type.Get()), MFMediaType_Audio) &&
        FAILED(Type->GetItem(MF_MT_AUDIO_BLOCK_ALIGNMENT, nullptr)))
    {
        RwUpdateAudioLayout(Type.Get(), FALSE);
    }

    *Completed = Type.Copy();
    return S_OK;
}

struct RwH264Level
{
    UINT32 Level;
    UINT32 MaxMacroblocksPerSecond;
    UINT32 MaxFrameMacroblocks;
    UINT32 MaxKilobitsPerSecond;
};

static const RwH264Level RwH264Levels[] =
{
    { 10, 1485, 99, 64 },
    { 11, 3000, 396, 192 },
    { 12, 6000, 396, 384 },
    { 13, 11880, 396, 768 },
    { 20, 11880, 396, 2000 },
    { 21, 19800, 792, 4000 },
    { 22, 20250, 1620, 4000 },
    { 30, 40500, 1620, 10000 },
    { 31, 108000, 3600, 14000 },
    { 32, 216000, 5120, 20000 },
    { 40, 245760, 8192, 20000 },
    { 41, 245760, 8192, 50000 },
    { 42, 522240, 8704, 50000 },
    { 50, 589824, 22080, 135000 },
    { 51, 983040, 36864, 240000 },
    { 52, 2073600, 36864, 240000 },
};

/* An H.264 target without a profile gets baseline, and without a level the lowest one the stream fits */
static
HRESULT
RwCompleteH264Target(
    _In_ IMFMediaType* Target,
    _COM_Outptr_ IMFMediaType** Completed)
{
    RxComPtr<IMFMediaType> Type;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 Numerator = 0;
    UINT32 Denominator = 1;
    UINT64 FrameMacroblocks;
    UINT64 Rate;
    UINT32 Bitrate;
    UINT32 Value;
    SIZE_T Index;
    HRESULT hr;

    *Completed = nullptr;
    hr = RwCloneType(Target, Type.Put());
    if (FAILED(hr))
        return hr;

    if (FAILED(Type->GetUINT32(MF_MT_MPEG2_PROFILE, &Value)))
        Type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);

    if (FAILED(Type->GetUINT32(MF_MT_MPEG2_LEVEL, &Value)) &&
        SUCCEEDED(MFGetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, &Width, &Height)))
    {
        MFGetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE, &Numerator, &Denominator);
        if (Denominator == 0)
            Denominator = 1;
        FrameMacroblocks = (UINT64)((Width + 15) / 16) * ((Height + 15) / 16);
        Rate = FrameMacroblocks * ((Numerator + Denominator - 1) / Denominator);
        Bitrate = MFGetAttributeUINT32(Type.Get(), MF_MT_AVG_BITRATE, 0);

        for (Index = 0; Index < _countof(RwH264Levels); Index++)
        {
            if (FrameMacroblocks <= RwH264Levels[Index].MaxFrameMacroblocks &&
                Rate <= RwH264Levels[Index].MaxMacroblocksPerSecond &&
                Bitrate <= RwH264Levels[Index].MaxKilobitsPerSecond * 1000ull)
            {
                break;
            }
        }
        if (Index == _countof(RwH264Levels))
            Index--;
        Type->SetUINT32(MF_MT_MPEG2_LEVEL, RwH264Levels[Index].Level);
    }

    *Completed = Type.Copy();
    return S_OK;
}

HRESULT
RwSinkWriter::SetupEncoder(
    _Inout_ RwWriterStream& Stream,
    _In_ IMFActivate* Activate,
    _In_ IMFMediaType* Input,
    _In_opt_ IMFAttributes* Parameters,
    _In_ BOOLEAN Convert,
    _Inout_ RwTransformChain& Chain)
{
    RxComPtr<IMFMediaType> Target;
    RxComPtr<IMFMediaType> Output;
    RxComPtr<IMFMediaType> Candidate;
    RxComPtr<IMFMediaType> Completed;
    BOOLEAN Video = IsEqualGUID(Stream.Major, MFMediaType_Video) != FALSE;
    RwTransform Node;
    DWORD Index;
    HRESULT hr;

    hr = RwActivateTransform(Activate, Video ? MFT_CATEGORY_VIDEO_ENCODER : MFT_CATEGORY_AUDIO_ENCODER,
                             Video ? D3DManager.Get() : nullptr, Settings.Get(), Node);
    if (FAILED(hr))
        return hr;

    RwApplyEncodingParameters(Node.Mft.Get(), Parameters);

    if (IsEqualGUID(RwGetSubtype(Stream.Target.Get()), MFVideoFormat_H264))
        hr = RwCompleteH264Target(Stream.Target.Get(), Target.Put());
    else
        hr = RwCloneType(Stream.Target.Get(), Target.Put());
    if (FAILED(hr))
    {
        RwShutdownNode(Node);
        return hr;
    }

    /* Encoders take their output type first; a partial target is completed from what they offer */
    hr = RwSetOutputType(Node, Target.Get());
    if (FAILED(hr))
    {
        hr = RwFindOutputType(Node, Target.Get(), Output.Put());
        if (SUCCEEDED(hr))
            hr = RwSetOutputType(Node, Output.Get());
    }
    if (FAILED(hr))
    {
        RwShutdownNode(Node);
        return hr;
    }

    if (!Convert)
    {
        hr = Node.Mft->SetInputType(Node.InputId, Input, 0);
        if (FAILED(hr))
        {
            RwShutdownNode(Node);
            return hr;
        }
        Chain.Append(std::move(Node));
        return S_OK;
    }

    for (Index = 0;; Index++)
    {
        hr = Node.Mft->GetInputAvailableType(Node.InputId, Index, Candidate.Put());
        if (FAILED(hr))
            break;
        if (FAILED(RwCompleteInputType(Candidate.Get(), Input, Completed.Put())))
            continue;
        if (FAILED(Node.Mft->SetInputType(Node.InputId, Completed.Get(), MFT_SET_TYPE_TEST_ONLY)))
            continue;

        hr = AddConverter(Input, Completed.Get(), Chain);
        if (FAILED(hr))
            continue;
        hr = Node.Mft->SetInputType(Node.InputId, Completed.Get(), 0);
        if (SUCCEEDED(hr))
        {
            Chain.Append(std::move(Node));
            return S_OK;
        }
        Chain.Clear();
    }

    RwShutdownNode(Node);
    return MF_E_INVALIDMEDIATYPE;
}

HRESULT
RwSinkWriter::ConfigureInput(
    _Inout_ RwWriterStream& Stream,
    _In_ IMFMediaType* Input,
    _In_opt_ IMFAttributes* Parameters)
{
    std::vector<RxComPtr<IMFActivate>> Activates;
    RxComPtr<IMFMediaType> Encoded;
    RwTransformChain Chain;
    GUID TargetSubtype = RwGetSubtype(Stream.Target.Get());
    GUID InputSubtype = RwGetSubtype(Input);
    MFT_REGISTER_TYPE_INFO InputInfo = { Stream.Major, InputSubtype };
    MFT_REGISTER_TYPE_INFO OutputInfo = { Stream.Major, TargetSubtype };
    BOOLEAN Video = IsEqualGUID(Stream.Major, MFMediaType_Video) != FALSE;
    UINT32 Flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;
    SIZE_T Index;
    BOOLEAN Done = FALSE;
    HRESULT hr = S_OK;

    if (State != RwWriterState::Created)
    {
        /* Once writing, the input may only change to something the current chain still takes */
        if (Stream.Chain.Count() == 0)
            return IsEqualGUID(InputSubtype, TargetSubtype) ? S_OK : MF_E_INVALIDMEDIATYPE;
        hr = Stream.Chain.At(0).Mft->SetInputType(Stream.Chain.At(0).InputId, Input, 0);
        if (SUCCEEDED(hr))
            RwCloneType(Input, Stream.Input.Put());
        return hr;
    }

    if (IsEqualGUID(InputSubtype, TargetSubtype) &&
        (!RwIsUncompressedType(Input) || RwSameRawFormat(Input, Stream.Target.Get())))
    {
        Stream.Chain.Clear();
        Stream.SinkType = Stream.Target;
        return RwCloneType(Input, Stream.Input.Put());
    }

    if (RwIsUncompressedType(Stream.Target.Get()))
    {
        hr = AddConverter(Input, Stream.Target.Get(), Chain);
        if (FAILED(hr))
            return hr;
        Done = TRUE;
    }

    if (!Done)
    {
        if (HardwareTransforms)
            Flags |= MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE;

        hr = RwEnumTransforms(Video ? MFT_CATEGORY_VIDEO_ENCODER : MFT_CATEGORY_AUDIO_ENCODER, Flags, &InputInfo,
                              &OutputInfo, Activates);
        for (Index = 0; SUCCEEDED(hr) && Index < Activates.size() && !Done; Index++)
            Done = SUCCEEDED(SetupEncoder(Stream, Activates[Index].Get(), Input, Parameters, FALSE, Chain));

        /* No encoder takes this input as it is; put a converter in front of one that takes something else */
        if (!Done && !DisableConverters)
        {
            Activates.clear();
            hr = RwEnumTransforms(Video ? MFT_CATEGORY_VIDEO_ENCODER : MFT_CATEGORY_AUDIO_ENCODER, Flags, nullptr,
                                  &OutputInfo, Activates);
            for (Index = 0; SUCCEEDED(hr) && Index < Activates.size() && !Done; Index++)
                Done = SUCCEEDED(SetupEncoder(Stream, Activates[Index].Get(), Input, Parameters, TRUE, Chain));
        }

        if (!Done)
            return FAILED(hr) ? hr : MF_E_TOPO_CODEC_NOT_FOUND;
    }

    if (FAILED(Chain.GetOutputType(Encoded.Put())))
        Encoded = Stream.Target;

    Stream.Chain = std::move(Chain);
    Stream.SinkType = Encoded;
    return RwCloneType(Input, Stream.Input.Put());
}
