/*
 * PROJECT:     ReactX NativeVideoDecode
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ISO BMFF (MP4) reader for the first AVC or AV1 video track
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "source.hpp"
#include "isobmff.hpp"

#include <algorithm>

class Mp4Source final : public VideoSource
{
public:
    BOOLEAN
    Open(
        _In_z_ PCWSTR Path,
        _Out_ std::string& Error);

    BOOLEAN
    ReadAccessUnit(
        _Out_ AccessUnit& Unit) override;

    VOID
    Rewind() override
    {
        NextSample = 0;
        NeedsConfig = TRUE;
    }

    PCSTR
    GetContainerName() const override
    {
        return "MP4";
    }

    VideoCodec
    GetCodec() const override
    {
        return Codec;
    }

    double
    GetFrameRate() const override
    {
        return FrameRate;
    }

    UINT64
    GetFrameCount() const override
    {
        return Samples.size();
    }

    INT64
    GetDuration() const override
    {
        return Duration;
    }

    BOOLEAN
    SeekToKeyFrame(
        _In_ INT64 Time) override;

private:
    struct Sample
    {
        UINT64 Offset;
        UINT32 Size;
        INT64 PresentationTime;
        BOOLEAN IsKeyFrame;
    };

    BOOLEAN
    BuildSamples(
        _In_ const RxIsoTrack& Track,
        _Out_ std::string& Error);

    RxFileInput File;
    std::vector<Sample> Samples;
    VideoCodec Codec = VideoCodec::H264;

    /* H.264 parameter sets as Annex B, or AV1 configOBUs, sent ahead of the next unit read */
    std::vector<UINT8> ParameterSets;
    BOOLEAN NeedsConfig = TRUE;
    UINT32 LengthSize = 4;
    SIZE_T NextSample = 0;
    double FrameRate = 0;
    INT64 Duration = 0;
};

BOOLEAN
Mp4Source::SeekToKeyFrame(
    _In_ INT64 Time)
{
    SIZE_T Best = 0;
    SIZE_T Index;

    /* Decode order: the last key frame whose picture is due no later than Time */
    for (Index = 0; Index < Samples.size(); Index++)
    {
        if (Samples[Index].IsKeyFrame && Samples[Index].PresentationTime <= Time)
            Best = Index;
    }

    NextSample = Best;
    NeedsConfig = TRUE;
    return TRUE;
}

BOOLEAN
Mp4Source::BuildSamples(
    _In_ const RxIsoTrack& Track,
    _Out_ std::string& Error)
{
    UINT64 TotalDuration = 0;
    INT64 Earliest = INT64_MAX;

    if (Track.Samples.empty() || Track.Timescale == 0)
    {
        Error = "video track has no samples";
        return FALSE;
    }

    Samples.reserve(Track.Samples.size());
    for (const RxIsoSample& Entry : Track.Samples)
    {
        Sample Each;

        Each.Offset = Entry.Offset;
        Each.Size = Entry.Size;
        Each.PresentationTime = (INT64)Entry.DecodeTime + Entry.CompositionOffset;
        Each.IsKeyFrame = Entry.IsSync;
        Earliest = std::min(Earliest, Each.PresentationTime);
        TotalDuration += Entry.Duration;
        Samples.push_back(Each);
    }

    /* Edit lists are ignored, so start the clock at the earliest presentation time */
    for (Sample& Each : Samples)
        Each.PresentationTime = (Each.PresentationTime - Earliest) * 10000000 / Track.Timescale;

    if (TotalDuration > 0)
    {
        FrameRate = (double)Samples.size() * Track.Timescale / (double)TotalDuration;
        Duration = (INT64)(TotalDuration * 10000000 / Track.Timescale);
    }

    return TRUE;
}

BOOLEAN
Mp4Source::Open(
    _In_z_ PCWSTR Path,
    _Out_ std::string& Error)
{
    RxIsoMovie Movie;
    const std::vector<UINT8>* Config;

    if (!File.Open(Path))
    {
        Error = "cannot open file";
        return FALSE;
    }

    if (!Movie.Open(&File, Error))
        return FALSE;

    for (const RxIsoTrack& Track : Movie.Tracks)
    {
        if (Track.Handler != RxFourCc('v', 'i', 'd', 'e'))
            continue;

        switch (Track.EntryType)
        {
            case RxFourCc('a', 'v', 'c', '1'):
            case RxFourCc('a', 'v', 'c', '3'):
                Codec = VideoCodec::H264;
                Config = Track.FindEntryBox(RxFourCc('a', 'v', 'c', 'C'));
                if (Config == nullptr || !RxParseAvcConfig(Config->data(), Config->size(), ParameterSets,
                                                           &LengthSize, Error))
                {
                    Error = "avcC record is missing or malformed";
                    return FALSE;
                }
                break;

            case RxFourCc('a', 'v', '0', '1'):
                Codec = VideoCodec::Av1;
                Config = Track.FindEntryBox(RxFourCc('a', 'v', '1', 'C'));
                if (Config == nullptr || !RxParseAv1Config(Config->data(), Config->size(), ParameterSets, Error))
                {
                    Error = "av1C record is missing or malformed";
                    return FALSE;
                }
                break;

            default:
                Error = "first video track is neither H.264 nor AV1";
                return FALSE;
        }

        /* The track header is the presentation size; the sample entry may carry the coded one */
        if (Track.PresentationWidth != 0 && Track.PresentationHeight != 0)
            DisplaySize = { (LONG)Track.PresentationWidth, (LONG)Track.PresentationHeight };
        else
            DisplaySize = { (LONG)Track.Width, (LONG)Track.Height };
        return BuildSamples(Track, Error);
    }

    Error = "no video track";
    return FALSE;
}

BOOLEAN
Mp4Source::ReadAccessUnit(
    _Out_ AccessUnit& Unit)
{
    std::vector<UINT8> Payload;
    const Sample* Current;

    if (NextSample >= Samples.size())
        return FALSE;

    Current = &Samples[NextSample];
    Payload.resize(Current->Size);
    if (!File.ReadAt(Current->Offset, Payload.data(), Current->Size))
        return FALSE;

    Unit.Data.clear();
    Unit.Data.reserve(Payload.size() + ParameterSets.size() + 64);

    /* The first unit after open, rewind or seek carries the configuration record's contents */
    if (NeedsConfig)
    {
        Unit.Data = ParameterSets;
        NeedsConfig = FALSE;
    }

    /* AV1 samples are already sized OBUs; H.264 ones need start codes */
    if (Codec == VideoCodec::Av1)
        Unit.Data.insert(Unit.Data.end(), Payload.begin(), Payload.end());
    else
        RxAppendAnnexB(Payload.data(), Payload.size(), LengthSize, Unit.Data);

    Unit.PresentationTime = Current->PresentationTime;
    Unit.IsKeyFrame = Current->IsKeyFrame;
    NextSample++;
    return TRUE;
}

std::unique_ptr<VideoSource>
NvdOpenMp4Source(
    _In_z_ PCWSTR Path,
    _Out_ std::string& Error)
{
    std::unique_ptr<Mp4Source> Source = std::make_unique<Mp4Source>();

    if (!Source->Open(Path, Error))
        return nullptr;

    return Source;
}
