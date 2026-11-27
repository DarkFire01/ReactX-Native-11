/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfsrcsnk.dll internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfshared.hpp"
#include "containerio.hpp"

#include <memory>
#include <vector>

/* main.cpp */
VOID
SsModuleLock(VOID);

VOID
SsModuleUnlock(VOID);

/* Synchronous container input over an IMFByteStream */
class SsByteStreamInput final : public RxContainerInput
{
public:
    explicit
    SsByteStreamInput(
        _In_ IMFByteStream* Stream);

    ~SsByteStreamInput() override;

    BOOLEAN
    ReadAt(
        _In_ UINT64 Offset,
        _Out_writes_bytes_(Size) VOID* Buffer,
        _In_ UINT32 Size) override;

    UINT64
    GetSize(VOID) override
    {
        return Length;
    }

    IMFByteStream*
    GetStream(VOID) const
    {
        return Stream.Get();
    }

private:
    RxComPtr<IMFByteStream> Stream;
    CRITICAL_SECTION Lock;
    UINT64 Length = 0;
};

/* What a format reader tells the generic source about rates */
struct SsRateTraits
{
    BOOLEAN Thinning;
    BOOLEAN Reverse;
    float Fastest = 1000000.0f;
};

/*
 * A container reader the generic media source drives. Stream indexes are
 * positions in the presentation descriptor. All calls come from the source's
 * work queue, one at a time.
 */
class SsDemuxer
{
public:
    virtual ~SsDemuxer() = default;

    virtual
    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Descriptor) = 0;

    /* Positions every stream so playback starts at Time */
    virtual
    HRESULT
    Seek(
        _In_ LONGLONG Time) = 0;

    /* The next sample of a stream, MF_E_END_OF_STREAM after the last one */
    virtual
    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Sample) = 0;

    virtual
    SsRateTraits
    GetRateTraits(VOID) = 0;

    /* FALSE for formats whose seeked events carry no position */
    virtual
    BOOLEAN
    SeekEventsCarryTime(VOID)
    {
        return TRUE;
    }

    virtual
    DWORD
    GetCharacteristics(VOID)
    {
        return MFMEDIASOURCE_CAN_SEEK | MFMEDIASOURCE_CAN_PAUSE | MFMEDIASOURCE_DOES_NOT_USE_NETWORK;
    }

    /* Whether samples carry MFSampleExtension_Token when the request had none */
    virtual
    BOOLEAN
    TagsNullTokens(VOID)
    {
        return TRUE;
    }
};

/* Format readers; each fails with MF_E_INVALID_FILE_FORMAT on another format */
HRESULT
SsOpenMpeg4Demuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

HRESULT
SsOpenWaveDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

HRESULT
SsOpenMp3Demuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

HRESULT
SsOpenAdtsDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

HRESULT
SsOpenMatroskaDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

/* mediasource.cpp: wraps a reader in an IMFMediaSource, taking it over */
HRESULT
SsCreateMediaSource(
    _Inout_ std::unique_ptr<SsDemuxer>& Demuxer,
    _COM_Outptr_ IMFMediaSource** Source);

/* handler.cpp */
using SsOpenFunction = HRESULT (*)(_In_ IMFByteStream* Stream, _Out_ std::unique_ptr<SsDemuxer>& Demuxer);

HRESULT
SsCreateByteStreamHandler(
    _In_ SsOpenFunction Open,
    _In_ QWORD MaxBytesForResolution,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/*
 * A container writer the generic media sink drives. Calls come from the
 * stream sinks under the sink lock.
 */
class SsMuxer
{
public:
    virtual ~SsMuxer() = default;

    /* Checks a type for a stream; NULL Types in CreateMediaSink are filled in later */
    virtual
    HRESULT
    CheckType(
        _In_ DWORD Stream,
        _In_ IMFMediaType* Type) = 0;

    /* Called once all stream types are known, before the first sample */
    virtual
    HRESULT
    Begin(
        _In_ IMFByteStream* Output,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_reads_(StreamCount) const DWORD* Identifiers) = 0;

    virtual
    HRESULT
    WriteSample(
        _In_ DWORD Stream,
        _In_ IMFSample* Sample) = 0;

    /* Writes indexes and headers once every stream has ended */
    virtual
    HRESULT
    Finish(VOID) = 0;

    /* Whether the sink is finalizable; WAVE and the raw sinks are too */
    virtual
    BOOLEAN
    NeedsFinalize(VOID)
    {
        return TRUE;
    }

    /* MEDIASINK_ flags; sinks without MEDIASINK_FIXED_STREAMS take new streams until the first sample */
    virtual
    DWORD
    GetCharacteristics(VOID)
    {
        return MEDIASINK_FIXED_STREAMS | MEDIASINK_RATELESS;
    }

    /* The MP3 sink still answers GetCharacteristics once shut down */
    virtual
    BOOLEAN
    AnswersAfterShutdown(VOID)
    {
        return FALSE;
    }

    /* The MPEG-4 sinks ask for samples before they report the start */
    virtual
    BOOLEAN
    RequestsBeforeStart(VOID)
    {
        return FALSE;
    }

    /* The MPEG-4 sinks turn down markers without a context value */
    virtual
    BOOLEAN
    MarkersNeedContext(VOID)
    {
        return FALSE;
    }

    /* A partial type a stream sink offers before one is set; S_FALSE when there is none */
    virtual
    HRESULT
    GetPreferredType(
        _COM_Outptr_result_maybenull_ IMFMediaType** Type)
    {
        *Type = nullptr;
        return S_FALSE;
    }
};

enum class SsContainer
{
    Mpeg4,
    FragmentedMpeg4,
    ThreeGp,
    Mp3,
    Adts,
    Wave,
    Avi,
};

std::unique_ptr<SsMuxer>
SsCreateMpeg4Muxer(
    _In_ SsContainer Container,
    _In_opt_ IMFAttributes* Configuration);

std::unique_ptr<SsMuxer>
SsCreateWaveMuxer(VOID);

std::unique_ptr<SsMuxer>
SsCreateRawMuxer(
    _In_ SsContainer Container);

/*
 * mediasink.cpp: Types may hold null entries for types set later. Stream sink
 * identifiers count from 1 unless given. The muxer is taken over.
 */
HRESULT
SsCreateMediaSink(
    _In_ IMFByteStream* Output,
    _In_ DWORD StreamCount,
    _In_reads_(StreamCount) IMFMediaType** Types,
    _In_reads_opt_(StreamCount) const DWORD* Identifiers,
    _Inout_ std::unique_ptr<SsMuxer>& Muxer,
    _COM_Outptr_ IMFMediaSink** Sink);

/* sinkfactory.cpp */
HRESULT
SsCreateSinkFactory(
    _In_ SsContainer Container,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* Helpers shared by the format readers */
HRESULT
SsCreateSampleFromBytes(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size,
    _COM_Outptr_ IMFSample** Sample);

HRESULT
SsCreateStreamDescriptor(
    _In_ DWORD Identifier,
    _In_ IMFMediaType* Type,
    _In_ BOOLEAN SetCurrent,
    _COM_Outptr_ IMFStreamDescriptor** Descriptor);

/* Truncating 100 ns conversion that cannot overflow for media times */
LONGLONG
SsScaleTime(
    _In_ UINT64 Value,
    _In_ UINT32 Timescale);
