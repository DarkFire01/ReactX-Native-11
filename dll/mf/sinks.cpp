/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media sink creation exports served by the mfsrcsnk sink factories
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

HRESULT
MfCreateFactorySink(
    _In_ REFCLSID Factory,
    _In_ IMFByteStream* Stream,
    _In_ DWORD TypeCount,
    _In_reads_(TypeCount) IMFMediaType** Types,
    _COM_Outptr_ IMFMediaSink** Sink)
{
    RxComPtr<IRxMfSinkFactory> Creator;
    HRESULT hr;

    *Sink = nullptr;

    hr = RxMfCreateInstance(Factory, nullptr, IID_PPV_ARGS(Creator.Put()));
    if (FAILED(hr))
    {
        RX_TRACE(L"no sink factory for this container (0x%08lX)", hr);
        return hr == E_NOINTERFACE || hr == REGDB_E_CLASSNOTREG ? E_NOTIMPL : hr;
    }
    return Creator->CreateMediaSink(Stream, TypeCount, Types, nullptr, Sink);
}

/* The MPEG-4 family takes an optional video and an optional audio type */
static
HRESULT
MfCreateAudioVideoSink(
    _In_ REFCLSID Factory,
    _In_ IMFByteStream* Stream,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    IMFMediaType* Types[2] = { Video, Audio };

    if (Stream == nullptr || Sink == nullptr)
        return E_POINTER;
    return MfCreateFactorySink(Factory, Stream, _countof(Types), Types, Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateMPEG4MediaSink(
    _In_ IMFByteStream* Stream,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    return MfCreateAudioVideoSink(CLSID_RxMfMpeg4SinkFactory, Stream, Video, Audio, Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateFMPEG4MediaSink(
    _In_ IMFByteStream* Stream,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    return MfCreateAudioVideoSink(CLSID_RxMfFragmentedMpeg4SinkFactory, Stream, Video, Audio, Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreate3GPMediaSink(
    _In_ IMFByteStream* Stream,
    _In_opt_ IMFMediaType* Video,
    _In_opt_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    return MfCreateAudioVideoSink(CLSID_RxMf3gpSinkFactory, Stream, Video, Audio, Sink);
}

/* The MP3 sink takes its type later, on the stream sink */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateMP3MediaSink(
    _In_ IMFByteStream* Stream,
    _Outptr_ IMFMediaSink** Sink)
{
    IMFMediaType* Types[1] = { nullptr };

    if (Stream == nullptr || Sink == nullptr)
        return E_POINTER;
    return MfCreateFactorySink(CLSID_RxMfMp3SinkFactory, Stream, _countof(Types), Types, Sink);
}

static
HRESULT
MfCreateSingleAudioSink(
    _In_ REFCLSID Factory,
    _In_ IMFByteStream* Stream,
    _In_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    IMFMediaType* Types[1] = { Audio };
    GUID Major = GUID_NULL;

    if (Stream == nullptr || Sink == nullptr)
        return E_POINTER;
    *Sink = nullptr;
    if (Audio == nullptr)
        return E_INVALIDARG;
    if (FAILED(Audio->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Audio)
        return MF_E_INVALIDMEDIATYPE;
    return MfCreateFactorySink(Factory, Stream, _countof(Types), Types, Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateADTSMediaSink(
    _In_ IMFByteStream* Stream,
    _In_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    return MfCreateSingleAudioSink(CLSID_RxMfAdtsSinkFactory, Stream, Audio, Sink);
}

/* The AC-3 sink factory CLSID the registry names */
static const CLSID MfAc3SinkFactory = { 0x255a6fda, 0x6f93, 0x4e8a, { 0x96, 0x11, 0xde, 0xd1, 0x16, 0x9e, 0xef, 0xb4 } };

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAC3MediaSink(
    _In_ IMFByteStream* Stream,
    _In_ IMFMediaType* Audio,
    _Outptr_ IMFMediaSink** Sink)
{
    return MfCreateSingleAudioSink(MfAc3SinkFactory, Stream, Audio, Sink);
}

/* The MPEG-2 transport stream mux is not provided */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateMuxSink(
    _In_ GUID OutputSubtype,
    _In_opt_ IMFAttributes* OutputAttributes,
    _In_opt_ IMFByteStream* Stream,
    _Outptr_ IMFMediaSink** Sink)
{
    UNREFERENCED_PARAMETER(OutputSubtype);
    UNREFERENCED_PARAMETER(OutputAttributes);
    UNREFERENCED_PARAMETER(Stream);

    RX_UNIMPLEMENTED();
    if (Sink == nullptr)
        return E_POINTER;
    *Sink = nullptr;
    return E_NOTIMPL;
}
