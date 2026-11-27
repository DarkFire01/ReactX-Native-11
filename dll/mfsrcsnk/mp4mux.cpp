/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-4, fragmented MPEG-4 and 3GP writer for the archive sinks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"
#include "isobmff.hpp"
#include "codecconfig.hpp"

#include <algorithm>

/* Chunks, or fragments, hold up to three tenths of a second of the leading track */
#define SS_MP4_SEGMENT_TIME 3000000

/* Other tracks are flushed on their own when the leading one stalls this long */
#define SS_MP4_STALL_TIME 100000000

/* Box writer for the private header the Windows sink leads with */
static const UINT8 SsWriterUuid[16] =
{
    0x5c, 0xa7, 0x08, 0xfb, 0x32, 0x8e, 0x42, 0x05, 0xa8, 0x61, 0x65, 0x0e, 0xca, 0x0a, 0x95, 0x96,
};

enum class SsTrackCodec
{
    Avc,
    Hevc,
    Aac,
    Mp3,
    Described,
};

struct SsMuxSample
{
    UINT64 Offset;
    UINT32 Size;
    LONGLONG Time;
    LONGLONG Decode;
    LONGLONG Duration;
    BOOLEAN IsSync;
};

struct SsMuxTrack
{
    UINT32 Id;
    SsTrackCodec Codec;
    BOOLEAN IsVideo;
    UINT32 Timescale;
    UINT32 Width;
    UINT32 Height;
    UINT32 Channels;
    UINT32 SampleRate;
    UINT32 Bitrate;
    UINT32 AacPayload;
    std::vector<UINT8> AudioConfig;
    std::vector<UINT8> Described;

    /* Composition offsets are written once the input carries decode times */
    BOOLEAN HasDecodeTimes;

    /* Parameter sets, without prefixes, in VPS SPS PPS order */
    std::vector<std::vector<UINT8>> ParameterSets;

    std::vector<SsMuxSample> Samples;

    /* Data and samples waiting for their chunk or fragment */
    std::vector<UINT8> Pending;
    SIZE_T PendingFirst = 0;

    /* Written chunks: offset and sample count */
    std::vector<std::pair<UINT64, UINT32>> Chunks;
};

class SsMp4Muxer final : public SsMuxer
{
public:
    SsMp4Muxer(
        _In_ SsContainer Container) : Container(Container)
    {
    }

    HRESULT
    CheckType(
        _In_ DWORD Stream,
        _In_ IMFMediaType* Type) override;

    HRESULT
    Begin(
        _In_ IMFByteStream* Target,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_reads_(StreamCount) const DWORD* Identifiers) override;

    HRESULT
    WriteSample(
        _In_ DWORD Stream,
        _In_ IMFSample* Sample) override;

    HRESULT
    Finish(VOID) override;

    DWORD
    GetCharacteristics(VOID) override
    {
        return MEDIASINK_RATELESS;
    }

    BOOLEAN
    RequestsBeforeStart(VOID) override
    {
        return TRUE;
    }

    BOOLEAN
    MarkersNeedContext(VOID) override
    {
        return TRUE;
    }

private:
    HRESULT
    Write(
        _In_reads_bytes_(Size) const VOID* Data,
        _In_ SIZE_T Size);

    /* Writes each track's pending samples that start before Cut */
    HRESULT
    FlushSegment(
        _In_ LONGLONG Cut);

    HRESULT
    WriteChunks(
        _In_ const std::vector<SIZE_T>& Counts);

    HRESULT
    WriteFragment(
        _In_ const std::vector<SIZE_T>& Counts);

    /* Flushes the cuts every track has reached */
    HRESULT
    FlushReadySegments(VOID);

    HRESULT
    StartMediaData(VOID);

    HRESULT
    CloseMediaData(VOID);

    VOID
    WriteFragmentIndex(
        _Inout_ RxBoxWriter& Writer);

    VOID
    WriteHeaderBoxes(
        _Inout_ RxBoxWriter& Writer);

    VOID
    WriteMovie(
        _Inout_ RxBoxWriter& Writer);

    VOID
    WriteTrack(
        _Inout_ RxBoxWriter& Writer,
        _In_ SsMuxTrack& Track,
        _In_ UINT32 Id);

    VOID
    WriteSampleEntry(
        _Inout_ RxBoxWriter& Writer,
        _In_ SsMuxTrack& Track);

    VOID
    WriteSampleTable(
        _Inout_ RxBoxWriter& Writer,
        _In_ SsMuxTrack& Track);

    BOOLEAN
    IsFragmented(VOID) const
    {
        return Container == SsContainer::FragmentedMpeg4;
    }

    UINT64
    TrackEnd(
        _In_ const SsMuxTrack& Track) const;

    SsContainer Container;
    RxComPtr<IMFByteStream> Output;
    std::vector<SsMuxTrack> Tracks;
    UINT32 MovieTimescale = 0;
    UINT64 CreationTime = 0;
    UINT64 Position = 0;
    UINT64 MediaDataStart = 0;
    UINT64 HeaderStart = 0;
    UINT64 MovieHeaderDuration = 0;
    UINT64 ProgressiveInfo = 0;
    UINT32 FragmentNumber = 0;
    LONGLONG BaseTime = LLONG_MIN;
    /* Audio only files have no leading track and go out as one chunk */
    SIZE_T Lead = SIZE_MAX;

    /* Segment boundaries the leading track has decided, oldest first */
    std::vector<LONGLONG> Cuts;

    /* Random access points per track: time in track units, moof offset, traf and sample numbers */
    struct SsAccessPoint
    {
        UINT64 Time;
        UINT64 Moof;
        UINT32 Traf;
        UINT32 Sample;
    };
    std::vector<std::vector<SsAccessPoint>> AccessPoints;
};

/* Media time in units of a timescale, rounded */
static
UINT64
SsToUnits(
    _In_ LONGLONG Time,
    _In_ UINT32 Timescale)
{
    if (Time <= 0)
        return 0;
    return ((UINT64)Time * Timescale + 5000000) / 10000000;
}

static
UINT64
SsToUnitsTruncated(
    _In_ LONGLONG Time,
    _In_ UINT32 Timescale)
{
    if (Time <= 0)
        return 0;
    return (UINT64)Time / 10000000 * Timescale + (UINT64)Time % 10000000 * Timescale / 10000000;
}

/* Seconds since 1904, the epoch ISO files count from */
static
UINT64
SsIsoNow(VOID)
{
    FILETIME Now;
    ULARGE_INTEGER Value;

    GetSystemTimeAsFileTime(&Now);
    Value.LowPart = Now.dwLowDateTime;
    Value.HighPart = Now.dwHighDateTime;

    /* FILETIME counts from 1601; 1904 is 9561628800 seconds later */
    return Value.QuadPart / 10000000 - 9561628800ull;
}

/* Splits Annex B data into units without their start codes */
static
VOID
SsSplitUnits(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Inout_ std::vector<std::pair<const UINT8*, SIZE_T>>& Units)
{
    SIZE_T Start = SIZE_MAX;
    SIZE_T Index = 0;
    SIZE_T End;

    while (Index + 3 <= Size)
    {
        if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
        {
            if (Start != SIZE_MAX)
            {
                End = Index;
                while (End > Start && Data[End - 1] == 0)
                    End--;
                Units.emplace_back(Data + Start, End - Start);
            }
            Index += 3;
            Start = Index;
            continue;
        }
        Index++;
    }

    if (Start != SIZE_MAX && Start < Size)
        Units.emplace_back(Data + Start, Size - Start);
}

static
BOOLEAN
SsIsAnnexB(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size)
{
    return (Size >= 3 && Data[0] == 0 && Data[1] == 0 && Data[2] == 1) ||
           (Size >= 4 && Data[0] == 0 && Data[1] == 0 && Data[2] == 0 && Data[3] == 1);
}

HRESULT
SsMp4Muxer::CheckType(
    _In_ DWORD Stream,
    _In_ IMFMediaType* Type)
{
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 Size = 0;

    UNREFERENCED_PARAMETER(Stream);

    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        return MF_E_INVALIDMEDIATYPE;

    if (IsEqualGUID(Major, MFMediaType_Video))
    {
        if (IsEqualGUID(Subtype, MFVideoFormat_H264) || IsEqualGUID(Subtype, MFVideoFormat_H264_ES))
            return S_OK;
        if (Container != SsContainer::ThreeGp && IsEqualGUID(Subtype, MFVideoFormat_HEVC))
            return S_OK;
        if (Container != SsContainer::ThreeGp && SUCCEEDED(Type->GetBlobSize(MF_MT_MPEG4_SAMPLE_DESCRIPTION, &Size)))
            return S_OK;
        return MF_E_INVALIDMEDIATYPE;
    }

    if (IsEqualGUID(Major, MFMediaType_Audio))
    {
        if (IsEqualGUID(Subtype, MFAudioFormat_AAC))
            return S_OK;
        if (Container != SsContainer::ThreeGp && IsEqualGUID(Subtype, MFAudioFormat_MP3))
            return S_OK;
        if (Container != SsContainer::ThreeGp && SUCCEEDED(Type->GetBlobSize(MF_MT_MPEG4_SAMPLE_DESCRIPTION, &Size)))
            return S_OK;
        return MF_E_INVALIDMEDIATYPE;
    }

    return MF_E_INVALIDMEDIATYPE;
}

HRESULT
SsMp4Muxer::Write(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size)
{
    ULONG Written = 0;
    HRESULT hr;

    hr = Output->Write(static_cast<const BYTE*>(Data), (ULONG)Size, &Written);
    if (SUCCEEDED(hr) && Written != Size)
        hr = E_FAIL;
    if (SUCCEEDED(hr))
        Position += Size;
    return hr;
}

VOID
SsMp4Muxer::WriteHeaderBoxes(
    _Inout_ RxBoxWriter& Writer)
{
    using RtlGetVersionFunction = LONG(WINAPI*)(_Out_ OSVERSIONINFOW* Version);
    RtlGetVersionFunction GetVersionInfo;
    OSVERSIONINFOW Version = {};
    CHAR Text[64];
    int Length;

    Writer.Begin(RxFourCc('f', 't', 'y', 'p'));
    if (Container == SsContainer::ThreeGp)
    {
        Writer.U32(RxFourCc('3', 'g', 'p', '4'));
        Writer.U32(0);
        Writer.U32(RxFourCc('3', 'g', 'p', '4'));
        Writer.U32(RxFourCc('i', 's', 'o', 'm'));
    }
    else
    {
        Writer.U32(RxFourCc('m', 'p', '4', '2'));
        Writer.U32(0);
        Writer.U32(RxFourCc('m', 'p', '4', '1'));
        Writer.U32(RxFourCc('i', 's', 'o', 'm'));
    }
    Writer.End();

    /* The system version string, as the Windows sink records it */
    Version.dwOSVersionInfoSize = sizeof(Version);
    GetVersionInfo = reinterpret_cast<RtlGetVersionFunction>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    if (GetVersionInfo != nullptr)
        GetVersionInfo(&Version);
    Length = sprintf_s(Text, "%lu.%lu.%lu.0", Version.dwMajorVersion, Version.dwMinorVersion, Version.dwBuildNumber);
    Writer.Begin(RxFourCc('u', 'u', 'i', 'd'));
    Writer.Bytes(SsWriterUuid, sizeof(SsWriterUuid));
    Writer.U32((UINT32)Length);
    Writer.Bytes(Text, Length);
    Writer.End();
}

HRESULT
SsMp4Muxer::Begin(
    _In_ IMFByteStream* Target,
    _In_ DWORD StreamCount,
    _In_reads_(StreamCount) IMFMediaType** Types,
    _In_reads_(StreamCount) const DWORD* Identifiers)
{
    RxBoxWriter Writer;
    QWORD Start = 0;
    DWORD Index;
    HRESULT hr;

    Output = Target;
    Target->GetCurrentPosition(&Start);
    Position = Start;
    HeaderStart = Start;
    CreationTime = SsIsoNow();

    for (Index = 0; Index < StreamCount; Index++)
    {
        IMFMediaType* Type = Types[Index];
        SsMuxTrack Track = {};
        UINT32 Numerator = 0;
        UINT32 Denominator = 0;
        UINT32 Size = 0;
        GUID Major = GUID_NULL;
        GUID Subtype = GUID_NULL;

        Track.Id = Identifiers[Index];
        Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
        Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
        Track.IsVideo = IsEqualGUID(Major, MFMediaType_Video) != FALSE;

        if (IsEqualGUID(Subtype, MFVideoFormat_H264) || IsEqualGUID(Subtype, MFVideoFormat_H264_ES))
            Track.Codec = SsTrackCodec::Avc;
        else if (IsEqualGUID(Subtype, MFVideoFormat_HEVC))
            Track.Codec = SsTrackCodec::Hevc;
        else if (IsEqualGUID(Subtype, MFAudioFormat_AAC))
            Track.Codec = SsTrackCodec::Aac;
        else if (IsEqualGUID(Subtype, MFAudioFormat_MP3))
            Track.Codec = SsTrackCodec::Mp3;
        else
            Track.Codec = SsTrackCodec::Described;

        /* A sample description from a demuxer is carried over as it is */
        if (Track.Codec == SsTrackCodec::Described &&
            SUCCEEDED(Type->GetBlobSize(MF_MT_MPEG4_SAMPLE_DESCRIPTION, &Size)) && Size > 8)
        {
            std::vector<UINT8> Description(Size);
            RxBox Box;

            Type->GetBlob(MF_MT_MPEG4_SAMPLE_DESCRIPTION, Description.data(), Size, nullptr);
            if (RxBe32(Description.data() + 4) == RxFourCc('s', 't', 's', 'd') && RxReadBox(Description.data(), Size,
                16, &Box))
            {
                Track.Described.assign(Description.begin() + 16, Description.begin() + 16 + Box.Size);
            }
            else
            {
                Track.Described = Description;
            }
        }

        if (Track.IsVideo)
        {
            MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Track.Width, &Track.Height);
            MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Numerator, &Denominator);

            /* Whole rates count in thousandths of a frame, the others in their own units */
            if (Numerator != 0 && Denominator == 1)
                Track.Timescale = Numerator * 1000;
            else if (Numerator != 0)
                Track.Timescale = Numerator;
            else
                Track.Timescale = 90000;
        }
        else
        {
            Track.Channels = MFGetAttributeUINT32(Type, MF_MT_AUDIO_NUM_CHANNELS, 2);
            Track.SampleRate = MFGetAttributeUINT32(Type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            Track.Bitrate = MFGetAttributeUINT32(Type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0) * 8;
            if (Track.Bitrate == 0)
                Track.Bitrate = MFGetAttributeUINT32(Type, MF_MT_AVG_BITRATE, 0);
            Track.AacPayload = MFGetAttributeUINT32(Type, MF_MT_AAC_PAYLOAD_TYPE, 0);
            Track.Timescale = Track.SampleRate;

            if (Track.Codec == SsTrackCodec::Aac &&
                SUCCEEDED(Type->GetBlobSize(MF_MT_USER_DATA, &Size)) && Size > 12)
            {
                std::vector<UINT8> UserData(Size);

                Type->GetBlob(MF_MT_USER_DATA, UserData.data(), Size, nullptr);
                Track.AudioConfig.assign(UserData.begin() + 12, UserData.end());
            }
            if (Track.Codec == SsTrackCodec::Aac && Track.AudioConfig.empty())
            {
                UINT32 RateIndex = RxAacSampleRateIndex(Track.SampleRate);

                Track.AudioConfig.push_back((UINT8)((2 << 3) | (RateIndex >> 1)));
                Track.AudioConfig.push_back((UINT8)(((RateIndex & 1) << 7) | (Track.Channels << 3)));
            }
        }

        /* Parameter sets the encoder already announced */
        if ((Track.Codec == SsTrackCodec::Avc || Track.Codec == SsTrackCodec::Hevc) &&
            SUCCEEDED(Type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &Size)) && Size > 0)
        {
            std::vector<std::pair<const UINT8*, SIZE_T>> Units;
            std::vector<UINT8> Header(Size);

            Type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Header.data(), Size, nullptr);
            SsSplitUnits(Header.data(), Header.size(), Units);
            for (const auto& Unit : Units)
                Track.ParameterSets.emplace_back(Unit.first, Unit.first + Unit.second);
        }

        if (Track.Timescale == 0)
            return MF_E_INVALIDMEDIATYPE;
        MovieTimescale = std::max(MovieTimescale, Track.Timescale);
        Tracks.push_back(std::move(Track));
    }

    /* The first video track decides where chunks and fragments end */
    for (Index = 0; Index < Tracks.size(); Index++)
    {
        if (Tracks[Index].IsVideo)
        {
            Lead = Index;
            break;
        }
    }
    AccessPoints.resize(Tracks.size());

    WriteHeaderBoxes(Writer);
    if (IsFragmented())
    {
        /* Progressive download rate, filled in at the end */
        Writer.BeginFull(RxFourCc('p', 'd', 'i', 'n'), 0, 0);
        ProgressiveInfo = Position + Writer.GetSize();
        Writer.U32(0);
        Writer.U32(0);
        Writer.End();
        WriteMovie(Writer);
        return Write(Writer.Data.data(), Writer.Data.size());
    }

    hr = Write(Writer.Data.data(), Writer.Data.size());
    if (SUCCEEDED(hr))
        hr = StartMediaData();
    return hr;
}

/* The eight bytes after the header are room for a 64 bit size, should the data need one */
HRESULT
SsMp4Muxer::StartMediaData(VOID)
{
    UINT8 Header[16] = { 0, 0, 0, 0, 'm', 'd', 'a', 't', 0, 0, 0, 0, 0, 0, 0, 16 };

    MediaDataStart = Position;
    return Write(Header, sizeof(Header));
}

HRESULT
SsMp4Muxer::CloseMediaData(VOID)
{
    UINT64 End = Position;
    UINT64 Size = End - MediaDataStart;
    UINT8 Header[16];
    UINT32 Length;
    UINT32 Index;
    HRESULT hr;

    if (Size <= 0xFFFFFFFFull)
    {
        for (Index = 0; Index < 4; Index++)
            Header[Index] = (UINT8)(Size >> (24 - Index * 8));
        Length = 4;
    }
    else
    {
        Header[0] = 0;
        Header[1] = 0;
        Header[2] = 0;
        Header[3] = 1;
        memcpy(Header + 4, "mdat", 4);
        for (Index = 0; Index < 8; Index++)
            Header[8 + Index] = (UINT8)(Size >> (56 - Index * 8));
        Length = 16;
    }

    hr = Output->SetCurrentPosition(MediaDataStart);
    if (SUCCEEDED(hr))
        hr = Write(Header, Length);
    Position = End;
    if (SUCCEEDED(hr))
        hr = Output->SetCurrentPosition(End);
    return hr;
}

HRESULT
SsMp4Muxer::WriteSample(
    _In_ DWORD Stream,
    _In_ IMFSample* Sample)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    SsMuxSample Entry = {};
    SsMuxTrack* Track;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    UINT64 Decode = 0;
    BYTE* Data;
    DWORD Size = 0;
    SIZE_T Before;
    HRESULT hr;

    if (Stream >= Tracks.size())
        return E_INVALIDARG;
    Track = &Tracks[Stream];

    if (FAILED(Sample->GetSampleTime(&Time)))
        Time = Track->Samples.empty() ? 0 : Track->Samples.back().Time + Track->Samples.back().Duration;
    if (FAILED(Sample->GetSampleDuration(&Duration)))
        Duration = 0;
    if (BaseTime == LLONG_MIN)
        BaseTime = Time;

    /* The sample before this one ends where this one starts */
    if (!Track->Samples.empty() && Track->Samples.back().Duration == 0)
        Track->Samples.back().Duration = Time - Track->Samples.back().Time;

    /* The leading track ends a segment when this sample would take it past its length */
    if (Stream == Lead && Track->PendingFirst < Track->Samples.size())
    {
        LONGLONG First = Track->Samples[Track->PendingFirst].Time;
        LONGLONG Last = Cuts.empty() ? First : std::max(First, Cuts.back());

        if (Time + Duration - Last > SS_MP4_SEGMENT_TIME)
            Cuts.push_back(Time);
    }

    hr = Sample->ConvertToContiguousBuffer(Buffer.Put());
    if (FAILED(hr))
        return hr;
    hr = Buffer->Lock(&Data, nullptr, &Size);
    if (FAILED(hr))
        return hr;

    Before = Track->Pending.size();
    Entry.IsSync = MFGetAttributeUINT32(Sample, MFSampleExtension_CleanPoint, Track->IsVideo ? 0 : 1) != 0;

    if ((Track->Codec == SsTrackCodec::Avc || Track->Codec == SsTrackCodec::Hevc) && SsIsAnnexB(Data, Size))
    {
        std::vector<std::pair<const UINT8*, SIZE_T>> Units;

        /* Parameter sets move to the sample entry; everything else gets a length field */
        SsSplitUnits(Data, Size, Units);
        for (const auto& Unit : Units)
        {
            UINT32 NalType;
            BOOLEAN IsParameterSet;

            if (Unit.second == 0)
                continue;
            if (Track->Codec == SsTrackCodec::Avc)
            {
                NalType = Unit.first[0] & 0x1F;
                IsParameterSet = (NalType == 7 || NalType == 8);
                if (NalType == 5)
                    Entry.IsSync = TRUE;
            }
            else
            {
                NalType = (Unit.first[0] >> 1) & 0x3F;
                IsParameterSet = (NalType >= 32 && NalType <= 34);
                if (NalType >= 16 && NalType <= 21)
                    Entry.IsSync = TRUE;
            }

            if (IsParameterSet)
            {
                BOOLEAN Known = FALSE;

                for (const std::vector<UINT8>& Set : Track->ParameterSets)
                {
                    if (Set.size() == Unit.second && memcmp(Set.data(), Unit.first, Unit.second) == 0)
                        Known = TRUE;
                }
                if (!Known && Track->Samples.empty())
                    Track->ParameterSets.emplace_back(Unit.first, Unit.first + Unit.second);
                continue;
            }

            Track->Pending.push_back((UINT8)(Unit.second >> 24));
            Track->Pending.push_back((UINT8)(Unit.second >> 16));
            Track->Pending.push_back((UINT8)(Unit.second >> 8));
            Track->Pending.push_back((UINT8)Unit.second);
            Track->Pending.insert(Track->Pending.end(), Unit.first, Unit.first + Unit.second);
        }
    }
    else if (Track->Codec == SsTrackCodec::Aac && Track->AacPayload == 1 && Size >= 7 && Data[0] == 0xFF)
    {
        /* ADTS input loses its headers */
        DWORD Header = (Data[1] & 1) ? 7 : 9;

        if (Size > Header)
            Track->Pending.insert(Track->Pending.end(), Data + Header, Data + Size);
    }
    else
    {
        Track->Pending.insert(Track->Pending.end(), Data, Data + Size);
    }
    Buffer->Unlock();

    if (SUCCEEDED(Sample->GetUINT64(MFSampleExtension_DecodeTimestamp, &Decode)))
    {
        Entry.Decode = (LONGLONG)Decode;
        Track->HasDecodeTimes = TRUE;
    }
    else
    {
        Entry.Decode = Time;
    }

    Entry.Size = (UINT32)(Track->Pending.size() - Before);
    Entry.Time = Time;
    Entry.Duration = Duration;
    Track->Samples.push_back(Entry);
    return FlushReadySegments();
}

HRESULT
SsMp4Muxer::FlushReadySegments(VOID)
{
    HRESULT hr;

    while (!Cuts.empty())
    {
        LONGLONG Cut = Cuts.front();
        BOOLEAN Ready = TRUE;

        /* A segment is complete once every other track has a sample at or past its end */
        for (SIZE_T Index = 0; Index < Tracks.size(); Index++)
        {
            const SsMuxTrack& Track = Tracks[Index];
            BOOLEAN Stalled;

            if (Index == Lead)
                continue;
            Stalled = (Tracks[Lead].Samples.back().Time - Cut > SS_MP4_STALL_TIME);
            if (!Stalled && (Track.Samples.empty() || Track.Samples.back().Time < Cut))
                Ready = FALSE;
        }
        if (!Ready)
            break;

        Cuts.erase(Cuts.begin());
        hr = FlushSegment(Cut);
        if (FAILED(hr))
            return hr;
    }

    return S_OK;
}

HRESULT
SsMp4Muxer::FlushSegment(
    _In_ LONGLONG Cut)
{
    std::vector<SIZE_T> Counts(Tracks.size(), 0);
    BOOLEAN Any = FALSE;
    SIZE_T Index;
    HRESULT hr;

    for (Index = 0; Index < Tracks.size(); Index++)
    {
        SsMuxTrack& Track = Tracks[Index];
        SIZE_T End = Track.PendingFirst;

        while (End < Track.Samples.size() && Track.Samples[End].Time < Cut)
            End++;
        Counts[Index] = End - Track.PendingFirst;
        if (Counts[Index] != 0)
            Any = TRUE;

        /* The last sample taken may still need its duration */
        if (Counts[Index] != 0 && Track.Samples[End - 1].Duration == 0)
        {
            if (End < Track.Samples.size())
                Track.Samples[End - 1].Duration = Track.Samples[End].Time - Track.Samples[End - 1].Time;
            else if (End >= 2)
                Track.Samples[End - 1].Duration = Track.Samples[End - 2].Duration;
        }
    }
    if (!Any)
        return S_OK;

    hr = IsFragmented() ? WriteFragment(Counts) : WriteChunks(Counts);
    if (FAILED(hr))
        return hr;

    /* Drop what was written from each track's pending data */
    for (Index = 0; Index < Tracks.size(); Index++)
    {
        SsMuxTrack& Track = Tracks[Index];
        SIZE_T Bytes = 0;
        SIZE_T Each;

        for (Each = Track.PendingFirst; Each < Track.PendingFirst + Counts[Index]; Each++)
            Bytes += Track.Samples[Each].Size;
        Track.Pending.erase(Track.Pending.begin(), Track.Pending.begin() + Bytes);
        Track.PendingFirst += Counts[Index];
    }

    return S_OK;
}

HRESULT
SsMp4Muxer::WriteChunks(
    _In_ const std::vector<SIZE_T>& Counts)
{
    SIZE_T Index;
    HRESULT hr;

    for (Index = 0; Index < Tracks.size(); Index++)
    {
        SsMuxTrack& Track = Tracks[Index];
        SIZE_T Bytes = 0;
        SIZE_T Each;
        UINT64 Offset;

        if (Counts[Index] == 0)
            continue;
        for (Each = Track.PendingFirst; Each < Track.PendingFirst + Counts[Index]; Each++)
            Bytes += Track.Samples[Each].Size;

        Offset = Position;
        hr = Write(Track.Pending.data(), Bytes);
        if (FAILED(hr))
            return hr;

        Track.Chunks.emplace_back(Offset, (UINT32)Counts[Index]);
        for (Each = Track.PendingFirst; Each < Track.PendingFirst + Counts[Index]; Each++)
        {
            Track.Samples[Each].Offset = Offset;
            Offset += Track.Samples[Each].Size;
        }
    }

    return S_OK;
}

HRESULT
SsMp4Muxer::WriteFragment(
    _In_ const std::vector<SIZE_T>& Counts)
{
    RxBoxWriter Writer;
    std::vector<SIZE_T> DataOffsetFields;
    UINT64 MoofStart = Position;
    UINT64 DataStart;
    UINT32 Within = 0;
    UINT32 Traf = 0;
    SIZE_T TrackIndex;
    SIZE_T Index;
    HRESULT hr;

    Writer.Begin(RxFourCc('m', 'o', 'o', 'f'));
    Writer.BeginFull(RxFourCc('m', 'f', 'h', 'd'), 0, 0);
    Writer.U32(++FragmentNumber);
    Writer.End();

    for (TrackIndex = 0; TrackIndex < Tracks.size(); TrackIndex++)
    {
        SsMuxTrack& Track = Tracks[TrackIndex];
        BOOLEAN Indexed = FALSE;

        if (Counts[TrackIndex] == 0)
            continue;
        Traf++;

        Writer.Begin(RxFourCc('t', 'r', 'a', 'f'));
        Writer.BeginFull(RxFourCc('t', 'f', 'h', 'd'), 0, 0x000001);
        Writer.U32(Track.Id);
        DataOffsetFields.push_back(Writer.GetSize());
        Writer.U64(0);
        Writer.End();

        Writer.BeginFull(RxFourCc('t', 'r', 'u', 'n'), 1, 0x000F01);
        Writer.U32((UINT32)Counts[TrackIndex]);
        Writer.U32(Within);
        for (Index = Track.PendingFirst; Index < Track.PendingFirst + Counts[TrackIndex]; Index++)
        {
            const SsMuxSample& Sample = Track.Samples[Index];
            INT64 Offset = (INT64)SsToUnits(Sample.Time - BaseTime, Track.Timescale) -
                           (INT64)SsToUnits(Sample.Decode - BaseTime, Track.Timescale);

            Writer.U32((UINT32)SsToUnits(Sample.Duration, Track.Timescale));
            Writer.U32(Sample.Size);
            Writer.U32((Track.IsVideo && !Sample.IsSync) ? 0x00010000 : 0);
            Writer.U32((UINT32)(INT32)Offset);
            Within += Sample.Size;

            /* The first sync sample of each traf is a random access point */
            if (Sample.IsSync && !Indexed)
            {
                AccessPoints[TrackIndex].push_back({ SsToUnitsTruncated(Sample.Time - BaseTime, Track.Timescale),
                                                     MoofStart, Traf, (UINT32)(Index - Track.PendingFirst + 1) });
                Indexed = TRUE;
            }
        }
        Writer.End();
        Writer.End();
    }
    Writer.End();

    /* Every traf counts from the start of the fragment's mdat payload */
    DataStart = MoofStart + Writer.GetSize() + 8;
    for (SIZE_T Field : DataOffsetFields)
    {
        Writer.PatchU32(Field, (UINT32)(DataStart >> 32));
        Writer.PatchU32(Field + 4, (UINT32)DataStart);
    }

    Writer.U32(8 + Within);
    Writer.U32(RxFourCc('m', 'd', 'a', 't'));
    for (TrackIndex = 0; TrackIndex < Tracks.size(); TrackIndex++)
    {
        SsMuxTrack& Track = Tracks[TrackIndex];
        SIZE_T Bytes = 0;

        for (Index = Track.PendingFirst; Index < Track.PendingFirst + Counts[TrackIndex]; Index++)
            Bytes += Track.Samples[Index].Size;
        Writer.Bytes(Track.Pending.data(), Bytes);
    }

    hr = Write(Writer.Data.data(), Writer.Data.size());
    return hr;
}

VOID
SsMp4Muxer::WriteFragmentIndex(
    _Inout_ RxBoxWriter& Writer)
{
    SIZE_T Start = Writer.GetSize();
    SIZE_T Index;

    Writer.Begin(RxFourCc('m', 'f', 'r', 'a'));
    for (Index = 0; Index < Tracks.size(); Index++)
    {
        if (AccessPoints[Index].empty())
            continue;

        /* One byte traf and trun numbers, two byte sample numbers */
        Writer.BeginFull(RxFourCc('t', 'f', 'r', 'a'), 1, 0);
        Writer.U32(Tracks[Index].Id);
        Writer.U32(1);
        Writer.U32((UINT32)AccessPoints[Index].size());
        for (const SsAccessPoint& Point : AccessPoints[Index])
        {
            Writer.U64(Point.Time);
            Writer.U64(Point.Moof);
            Writer.U8((UINT8)Point.Traf);
            Writer.U8(1);
            Writer.U16((UINT16)Point.Sample);
        }
        Writer.End();
    }

    Writer.BeginFull(RxFourCc('m', 'f', 'r', 'o'), 0, 0);
    Writer.U32((UINT32)(Writer.GetSize() - Start + 4));
    Writer.End();
    Writer.End();
}

UINT64
SsMp4Muxer::TrackEnd(
    _In_ const SsMuxTrack& Track) const
{
    if (Track.Samples.empty())
        return 0;
    return (UINT64)(Track.Samples.back().Time + Track.Samples.back().Duration - BaseTime);
}

VOID
SsMp4Muxer::WriteSampleEntry(
    _Inout_ RxBoxWriter& Writer,
    _In_ SsMuxTrack& Track)
{
    if (Track.Codec == SsTrackCodec::Described)
    {
        Writer.Bytes(Track.Described.data(), Track.Described.size());
        return;
    }

    if (Track.IsVideo)
    {
        static const char AvcName[] = "AVC Coding";
        static const char HevcName[] = "HEVC Coding";
        const char* Name = (Track.Codec == SsTrackCodec::Avc) ? AvcName : HevcName;
        UINT8 Compressor[32] = {};

        Compressor[0] = (UINT8)strlen(Name);
        memcpy(Compressor + 1, Name, Compressor[0]);

        Writer.Begin((Track.Codec == SsTrackCodec::Avc) ? RxFourCc('a', 'v', 'c', '1') : RxFourCc('h', 'v', 'c', '1'));
        Writer.Zeros(6);
        Writer.U16(1);
        Writer.Zeros(16);
        Writer.U16((UINT16)Track.Width);
        Writer.U16((UINT16)Track.Height);
        Writer.U32(0x00480000);
        Writer.U32(0x00480000);
        Writer.U32(0);
        Writer.U16(1);
        Writer.Bytes(Compressor, sizeof(Compressor));
        Writer.U16(0x0018);
        Writer.U16(0xFFFF);

        if (Track.Codec == SsTrackCodec::Avc)
        {
            std::vector<const std::vector<UINT8>*> Sps;
            std::vector<const std::vector<UINT8>*> Pps;

            for (const std::vector<UINT8>& Set : Track.ParameterSets)
            {
                if (!Set.empty() && (Set[0] & 0x1F) == 7)
                    Sps.push_back(&Set);
                else if (!Set.empty() && (Set[0] & 0x1F) == 8)
                    Pps.push_back(&Set);
            }

            Writer.Begin(RxFourCc('a', 'v', 'c', 'C'));
            Writer.U8(1);
            Writer.U8((!Sps.empty() && Sps[0]->size() > 3) ? (*Sps[0])[1] : 66);
            Writer.U8((!Sps.empty() && Sps[0]->size() > 3) ? (*Sps[0])[2] : 0);
            Writer.U8((!Sps.empty() && Sps[0]->size() > 3) ? (*Sps[0])[3] : 30);
            Writer.U8(0xFF);
            Writer.U8((UINT8)(0xE0 | Sps.size()));
            for (const std::vector<UINT8>* Set : Sps)
            {
                Writer.U16((UINT16)Set->size());
                Writer.Bytes(Set->data(), Set->size());
            }
            Writer.U8((UINT8)Pps.size());
            for (const std::vector<UINT8>* Set : Pps)
            {
                Writer.U16((UINT16)Set->size());
                Writer.Bytes(Set->data(), Set->size());
            }
            Writer.End();
        }
        else
        {
            RxHevcSps Sps;
            BOOLEAN HasSps = FALSE;
            UINT32 Type;

            for (const std::vector<UINT8>& Set : Track.ParameterSets)
            {
                if (!HasSps && Set.size() > 2 && ((Set[0] >> 1) & 0x3F) == 33)
                    HasSps = RxReadHevcSps(Set.data(), Set.size(), &Sps);
            }

            Writer.Begin(RxFourCc('h', 'v', 'c', 'C'));
            Writer.U8(1);
            Writer.Bytes(Sps.GeneralProfile, sizeof(Sps.GeneralProfile));
            Writer.U16(0xF000);
            Writer.U8(0xFC);
            Writer.U8((UINT8)(0xFC | Sps.ChromaFormat));
            Writer.U8((UINT8)(0xF8 | (Sps.BitDepthLuma - 8)));
            Writer.U8((UINT8)(0xF8 | (Sps.BitDepthChroma - 8)));
            Writer.U16((UINT16)((UINT64)Track.Timescale * 256 / 1000));
            Writer.U8((UINT8)((Sps.MaxSubLayers << 3) | (Sps.TemporalIdNesting ? 4 : 0) | 3));

            Writer.U8(3);
            for (Type = 32; Type <= 34; Type++)
            {
                UINT16 Count = 0;

                for (const std::vector<UINT8>& Set : Track.ParameterSets)
                {
                    if (!Set.empty() && ((Set[0] >> 1) & 0x3FU) == Type)
                        Count++;
                }
                Writer.U8((UINT8)(0x80 | Type));
                Writer.U16(Count);
                for (const std::vector<UINT8>& Set : Track.ParameterSets)
                {
                    if (!Set.empty() && ((Set[0] >> 1) & 0x3FU) == Type)
                    {
                        Writer.U16((UINT16)Set.size());
                        Writer.Bytes(Set.data(), Set.size());
                    }
                }
            }
            Writer.End();
            UNREFERENCED_PARAMETER(HasSps);
        }

        Writer.End();
        return;
    }

    /* mp4a with an esds whose descriptors use four byte lengths */
    Writer.Begin(RxFourCc('m', 'p', '4', 'a'));
    Writer.Zeros(6);
    Writer.U16(1);
    Writer.Zeros(8);
    Writer.U16((UINT16)Track.Channels);
    Writer.U16(16);
    Writer.U32(0);
    Writer.U32(Track.SampleRate << 16);

    Writer.BeginFull(RxFourCc('e', 's', 'd', 's'), 0, 0);
    {
        SIZE_T Specific = (Track.Codec == SsTrackCodec::Aac) ? 5 + Track.AudioConfig.size() : 0;
        SIZE_T Config = 13 + Specific;
        SIZE_T Elementary = 3 + 5 + Config + 3;

        auto Length = [&](SIZE_T Value)
        {
            Writer.U8(0x80);
            Writer.U8(0x80);
            Writer.U8(0x80);
            Writer.U8((UINT8)Value);
        };

        Writer.U8(0x03);
        Length(Elementary);
        Writer.U16(0);
        Writer.U8(0);

        Writer.U8(0x04);
        Length(Config);
        Writer.U8((Track.Codec == SsTrackCodec::Aac) ? 0x40 : 0x6B);
        Writer.U8(0x15);
        Writer.U8(0);
        Writer.U16((UINT16)(768 * Track.Channels));
        Writer.U32(Track.Bitrate);
        Writer.U32(Track.Bitrate);
        if (Track.Codec == SsTrackCodec::Aac)
        {
            Writer.U8(0x05);
            Length(Track.AudioConfig.size());
            Writer.Bytes(Track.AudioConfig.data(), Track.AudioConfig.size());
        }

        /* The SL config descriptor is the one with a short length */
        Writer.U8(0x06);
        Writer.U8(1);
        Writer.U8(0x02);
    }
    Writer.End();
    Writer.End();
}

VOID
SsMp4Muxer::WriteSampleTable(
    _Inout_ RxBoxWriter& Writer,
    _In_ SsMuxTrack& Track)
{
    std::vector<std::pair<UINT32, UINT32>> Deltas;
    std::vector<std::pair<UINT32, INT32>> Offsets;
    std::vector<UINT32> Syncs;
    BOOLEAN NeedsCompositionTable = Track.HasDecodeTimes;
    BOOLEAN Large = FALSE;
    SIZE_T Index;

    Writer.Begin(RxFourCc('s', 't', 'b', 'l'));

    Writer.BeginFull(RxFourCc('s', 't', 's', 'd'), 0, 0);
    Writer.U32(1);
    WriteSampleEntry(Writer, Track);
    Writer.End();

    for (Index = 0; Index < Track.Samples.size(); Index++)
    {
        const SsMuxSample& Sample = Track.Samples[Index];
        UINT64 Decode = SsToUnits(Sample.Decode - BaseTime, Track.Timescale);
        UINT32 Delta;
        INT32 Shift;

        Delta = (Index + 1 < Track.Samples.size())
                    ? (UINT32)(SsToUnits(Track.Samples[Index + 1].Decode - BaseTime, Track.Timescale) - Decode)
                    : (UINT32)SsToUnits(Sample.Duration, Track.Timescale);
        Shift = (INT32)((INT64)SsToUnits(Sample.Time - BaseTime, Track.Timescale) - (INT64)Decode);

        if (!Deltas.empty() && Deltas.back().second == Delta)
            Deltas.back().first++;
        else
            Deltas.emplace_back(1, Delta);

        if (!Offsets.empty() && Offsets.back().second == Shift)
            Offsets.back().first++;
        else
            Offsets.emplace_back(1, Shift);
        if (Shift != 0)
            NeedsCompositionTable = TRUE;

        if (Sample.IsSync)
            Syncs.push_back((UINT32)Index + 1);
        if (Sample.Offset > 0xFFFFFFFFull)
            Large = TRUE;
    }

    Writer.BeginFull(RxFourCc('s', 't', 't', 's'), 0, 0);
    Writer.U32((UINT32)Deltas.size());
    for (const auto& Entry : Deltas)
    {
        Writer.U32(Entry.first);
        Writer.U32(Entry.second);
    }
    Writer.End();

    if (NeedsCompositionTable && !Track.Samples.empty() && !IsFragmented())
    {
        Writer.BeginFull(RxFourCc('c', 't', 't', 's'), 0, 0);
        Writer.U32((UINT32)Offsets.size());
        for (const auto& Entry : Offsets)
        {
            Writer.U32(Entry.first);
            Writer.U32((UINT32)Entry.second);
        }
        Writer.End();
    }

    Writer.BeginFull(RxFourCc('s', 't', 's', 'c'), 0, 0);
    {
        std::vector<std::pair<UINT32, UINT32>> Runs;

        for (Index = 0; Index < Track.Chunks.size(); Index++)
        {
            if (Runs.empty() || Runs.back().second != Track.Chunks[Index].second)
                Runs.emplace_back((UINT32)Index + 1, Track.Chunks[Index].second);
        }
        Writer.U32((UINT32)Runs.size());
        for (const auto& Run : Runs)
        {
            Writer.U32(Run.first);
            Writer.U32(Run.second);
            Writer.U32(1);
        }
    }
    Writer.End();

    Writer.BeginFull(RxFourCc('s', 't', 's', 'z'), 0, 0);
    Writer.U32(0);
    Writer.U32((UINT32)Track.Samples.size());
    for (const SsMuxSample& Sample : Track.Samples)
        Writer.U32(Sample.Size);
    Writer.End();

    Writer.BeginFull(Large ? RxFourCc('c', 'o', '6', '4') : RxFourCc('s', 't', 'c', 'o'), 0, 0);
    Writer.U32((UINT32)Track.Chunks.size());
    for (const auto& Chunk : Track.Chunks)
    {
        if (Large)
            Writer.U64(Chunk.first);
        else
            Writer.U32((UINT32)Chunk.first);
    }
    Writer.End();

    if (Track.IsVideo || IsFragmented())
    {
        Writer.BeginFull(RxFourCc('s', 't', 's', 's'), 0, 0);
        Writer.U32((UINT32)Syncs.size());
        for (UINT32 Sync : Syncs)
            Writer.U32(Sync);
        Writer.End();
    }

    Writer.End();
}

VOID
SsMp4Muxer::WriteTrack(
    _Inout_ RxBoxWriter& Writer,
    _In_ SsMuxTrack& Track,
    _In_ UINT32 Id)
{
    static const UINT32 Matrix[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 };
    UINT64 End = IsFragmented() ? 0 : TrackEnd(Track);
    UINT32 Index;

    Writer.Begin(RxFourCc('t', 'r', 'a', 'k'));

    Writer.BeginFull(RxFourCc('t', 'k', 'h', 'd'), 0, 1);
    Writer.U32((UINT32)CreationTime);
    Writer.U32((UINT32)CreationTime);
    Writer.U32(Id);
    Writer.U32(0);
    Writer.U32((UINT32)SsToUnitsTruncated((LONGLONG)End, MovieTimescale));
    Writer.Zeros(8);
    Writer.U16(0);
    Writer.U16(0);
    Writer.U16(Track.IsVideo ? 0 : 0x0100);
    Writer.U16(0);
    for (Index = 0; Index < 9; Index++)
        Writer.U32(Matrix[Index]);
    Writer.U32(Track.IsVideo ? Track.Width << 16 : 0);
    Writer.U32(Track.IsVideo ? Track.Height << 16 : 0);
    Writer.End();

    Writer.Begin(RxFourCc('m', 'd', 'i', 'a'));
    Writer.BeginFull(RxFourCc('m', 'd', 'h', 'd'), 0, 0);
    Writer.U32((UINT32)CreationTime);
    Writer.U32((UINT32)CreationTime);
    Writer.U32(Track.Timescale);
    Writer.U32((UINT32)SsToUnitsTruncated((LONGLONG)End, Track.Timescale));
    Writer.U16(0x55C4);
    Writer.U16(0);
    Writer.End();

    Writer.BeginFull(RxFourCc('h', 'd', 'l', 'r'), 0, 0);
    Writer.U32(0);
    Writer.U32(Track.IsVideo ? RxFourCc('v', 'i', 'd', 'e') : RxFourCc('s', 'o', 'u', 'n'));
    Writer.Zeros(12);
    if (Track.IsVideo)
        Writer.Bytes("VideoHandler", 13);
    else
        Writer.Bytes("SoundHandler", 13);
    Writer.End();

    Writer.Begin(RxFourCc('m', 'i', 'n', 'f'));
    if (Track.IsVideo)
    {
        Writer.BeginFull(RxFourCc('v', 'm', 'h', 'd'), 0, 1);
        Writer.Zeros(8);
        Writer.End();
    }
    else
    {
        Writer.BeginFull(RxFourCc('s', 'm', 'h', 'd'), 0, 0);
        Writer.Zeros(4);
        Writer.End();
    }

    Writer.Begin(RxFourCc('d', 'i', 'n', 'f'));
    Writer.BeginFull(RxFourCc('d', 'r', 'e', 'f'), 0, 0);
    Writer.U32(1);
    Writer.BeginFull(RxFourCc('u', 'r', 'l', ' '), 0, 1);
    Writer.End();
    Writer.End();
    Writer.End();

    WriteSampleTable(Writer, Track);
    Writer.End();
    Writer.End();
    Writer.End();
}

VOID
SsMp4Muxer::WriteMovie(
    _Inout_ RxBoxWriter& Writer)
{
    static const UINT32 Matrix[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 };
    UINT64 Longest = 0;
    UINT32 Index;

    for (const SsMuxTrack& Track : Tracks)
        Longest = std::max<UINT64>(Longest, SsToUnitsTruncated((LONGLONG)TrackEnd(Track), MovieTimescale));

    Writer.Begin(RxFourCc('m', 'o', 'o', 'v'));

    /* The fragmented header takes 64 bit times so its duration can be patched in place */
    if (IsFragmented())
    {
        Writer.BeginFull(RxFourCc('m', 'v', 'h', 'd'), 1, 0);
        Writer.U64(CreationTime);
        Writer.U64(CreationTime);
        Writer.U32(MovieTimescale);
        MovieHeaderDuration = Writer.GetSize();
        Writer.U64(Longest);
    }
    else
    {
        Writer.BeginFull(RxFourCc('m', 'v', 'h', 'd'), 0, 0);
        Writer.U32((UINT32)CreationTime);
        Writer.U32((UINT32)CreationTime);
        Writer.U32(MovieTimescale);
        Writer.U32((UINT32)Longest);
    }
    Writer.U32(0x00010000);
    Writer.U16(0x0100);
    Writer.Zeros(10);
    for (Index = 0; Index < 9; Index++)
        Writer.U32(Matrix[Index]);
    Writer.Zeros(24);
    {
        UINT32 NextId = 1;

        for (const SsMuxTrack& Track : Tracks)
            NextId = std::max(NextId, Track.Id + 1);
        Writer.U32(NextId);
    }
    Writer.End();

    for (Index = 0; Index < Tracks.size(); Index++)
        WriteTrack(Writer, Tracks[Index], Tracks[Index].Id);

    if (IsFragmented())
    {
        Writer.Begin(RxFourCc('m', 'v', 'e', 'x'));
        for (Index = 0; Index < Tracks.size(); Index++)
        {
            Writer.BeginFull(RxFourCc('t', 'r', 'e', 'x'), 0, 0);
            Writer.U32(Tracks[Index].Id);
            Writer.U32(1);
            Writer.U32(0);
            Writer.U32(0);
            Writer.U32(0x00010000);
            Writer.End();
        }
        Writer.End();
    }
    else
    {
        /* Empty iTunes style metadata and the Xtra box Windows keeps its properties in */
        Writer.Begin(RxFourCc('u', 'd', 't', 'a'));
        Writer.BeginFull(RxFourCc('m', 'e', 't', 'a'), 0, 0);
        Writer.BeginFull(RxFourCc('h', 'd', 'l', 'r'), 0, 0);
        Writer.U32(0);
        Writer.U32(RxFourCc('m', 'd', 'i', 'r'));
        Writer.Zeros(13);
        Writer.End();
        Writer.Begin(RxFourCc('i', 'l', 's', 't'));
        Writer.End();
        Writer.End();
        Writer.Begin(RxFourCc('X', 't', 'r', 'a'));
        Writer.End();
        Writer.End();
    }

    Writer.End();
}

HRESULT
SsMp4Muxer::Finish(VOID)
{
    RxBoxWriter Writer;
    UINT64 MovieStart;
    UINT64 Longest = 0;
    UINT8 Bytes[8];
    UINT32 Index;
    HRESULT hr;

    if (BaseTime == LLONG_MIN)
        BaseTime = 0;

    /* Whatever is left goes out as the last segments */
    while (!Cuts.empty())
    {
        hr = FlushSegment(Cuts.front());
        if (FAILED(hr))
            return hr;
        Cuts.erase(Cuts.begin());
    }
    hr = FlushSegment(LLONG_MAX);
    if (FAILED(hr))
        return hr;

    if (IsFragmented())
    {
        WriteFragmentIndex(Writer);
        hr = Write(Writer.Data.data(), Writer.Data.size());
        if (FAILED(hr))
            return hr;

        /* The header written up front learns the duration and download rate now */
        for (const SsMuxTrack& Track : Tracks)
            Longest = std::max<UINT64>(Longest, SsToUnitsTruncated((LONGLONG)TrackEnd(Track), MovieTimescale));
        for (Index = 0; Index < 8; Index++)
            Bytes[Index] = (UINT8)(Longest >> (56 - Index * 8));

        MovieStart = Position;
        hr = Output->SetCurrentPosition(HeaderStart + MovieHeaderDuration);
        if (SUCCEEDED(hr))
            hr = Write(Bytes, sizeof(Bytes));

        if (SUCCEEDED(hr) && Longest != 0)
        {
            UINT64 Rate = (MovieStart - HeaderStart) * MovieTimescale / Longest;

            for (Index = 0; Index < 4; Index++)
                Bytes[Index] = (UINT8)(Rate >> (24 - Index * 8));
            hr = Output->SetCurrentPosition(ProgressiveInfo);
            if (SUCCEEDED(hr))
                hr = Write(Bytes, 4);
        }

        Position = MovieStart;
        if (SUCCEEDED(hr))
            hr = Output->SetCurrentPosition(MovieStart);
        if (SUCCEEDED(hr))
            hr = Output->Flush();
        return hr;
    }

    /* Close the mdat, then put the movie header after it */
    hr = CloseMediaData();
    if (FAILED(hr))
        return hr;

    WriteMovie(Writer);
    hr = Write(Writer.Data.data(), Writer.Data.size());
    if (SUCCEEDED(hr))
        hr = Output->Flush();
    return hr;
}

std::unique_ptr<SsMuxer>
SsCreateMpeg4Muxer(
    _In_ SsContainer Container,
    _In_opt_ IMFAttributes* Configuration)
{
    UNREFERENCED_PARAMETER(Configuration);

    return std::unique_ptr<SsMuxer>(new (std::nothrow) SsMp4Muxer(Container));
}
