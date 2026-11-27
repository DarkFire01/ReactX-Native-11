/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Matroska and WebM reader for the media source
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"
#include "ebml.hpp"
#include "codecconfig.hpp"

#include <algorithm>
#include <deque>
#include <string>

/* Attributes the Windows Matroska source names the codec and the forced flag with */
static const GUID SsAttributeCodecId =
    { 0x9668dde5, 0xc869, 0x4d6a, { 0xb0, 0x2e, 0x46, 0x3b, 0x7c, 0x23, 0x1b, 0x53 } };
static const GUID SsAttributeForced =
    { 0x1913678b, 0xfc0f, 0x44da, { 0x8f, 0x43, 0x1b, 0xa3, 0xb5, 0x26, 0xf4, 0xae } };

/* A stream nobody reads stops queuing frames past this many */
#define SS_MKV_QUEUE_LIMIT 4096

struct SsMkvFrame
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    LONGLONG Duration;
    BOOLEAN IsKey;
};

struct SsMkvTrack
{
    UINT64 Number = 0;
    UINT64 Type = 0;
    std::string CodecId;
    std::vector<UINT8> Private;
    std::string Language = "eng";
    UINT64 DefaultDuration = 0;
    UINT64 Forced = 0;
    UINT64 Width = 0;
    UINT64 Height = 0;
    UINT64 DisplayWidth = 0;
    UINT64 DisplayHeight = 0;
    double SamplingFrequency = 8000.0;
    UINT64 Channels = 1;
    UINT64 BitDepth = 0;

    /* H.264 and HEVC samples come out in Annex B */
    UINT32 LengthSize = 0;

    /* Prepended to key frames: NAL parameter sets, or the AV1 config OBUs */
    std::vector<UINT8> ParameterSets;

    std::deque<SsMkvFrame> Queue;
    BOOLEAN Discontinuity = TRUE;
    LONGLONG SkipBefore = LLONG_MIN;
};

struct SsMkvCue
{
    LONGLONG Time;
    UINT64 Track;
    UINT64 Cluster;
};

/* Two letter codes for the languages Matroska names with three */
static
std::wstring
SsMkvLanguage(
    _In_ const std::string& Code)
{
    static const char* Pairs[][2] =
    {
        { "eng", "en" }, { "jpn", "ja" }, { "ger", "de" }, { "deu", "de" }, { "fre", "fr" }, { "fra", "fr" },
        { "spa", "es" }, { "ita", "it" }, { "rus", "ru" }, { "chi", "zh" }, { "zho", "zh" }, { "kor", "ko" },
        { "por", "pt" }, { "dut", "nl" }, { "nld", "nl" }, { "pol", "pl" }, { "swe", "sv" }, { "tur", "tr" },
        { "ara", "ar" }, { "hin", "hi" },
    };
    std::string Result = Code;

    for (const auto& Pair : Pairs)
    {
        if (Code == Pair[0])
            Result = Pair[1];
    }

    return std::wstring(Result.begin(), Result.end());
}

class SsMkvDemuxer final : public SsDemuxer
{
public:
    explicit
    SsMkvDemuxer(
        _In_ IMFByteStream* Stream) : Input(Stream)
    {
    }

    HRESULT
    Open(VOID);

    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Descriptor) override;

    HRESULT
    Seek(
        _In_ LONGLONG Time) override;

    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Sample) override;

    SsRateTraits
    GetRateTraits(VOID) override
    {
        return { TRUE, FALSE, 128.0f };
    }

    DWORD
    GetCharacteristics(VOID) override
    {
        return MFMEDIASOURCE_CAN_SEEK | MFMEDIASOURCE_CAN_PAUSE;
    }

    BOOLEAN
    TagsNullTokens(VOID) override
    {
        return FALSE;
    }

private:
    BOOLEAN
    ReadElement(
        _In_ UINT64 Offset,
        _Out_ MkvElement* Element);

    BOOLEAN
    ReadPayload(
        _In_ const MkvElement& Element,
        _Out_ std::vector<UINT8>& Payload);

    VOID
    ParseTracks(
        _In_ const std::vector<UINT8>& Payload);

    VOID
    ParseCues(
        _In_ const std::vector<UINT8>& Payload);

    HRESULT
    CreateType(
        _Inout_ SsMkvTrack& Track,
        _COM_Outptr_ IMFMediaType** Type);

    /* Parses the next cluster into the track queues; FALSE at the end */
    BOOLEAN
    ParseCluster(VOID);

    VOID
    ParseBlock(
        _In_reads_bytes_(Size) const UINT8* Block,
        _In_ SIZE_T Size,
        _In_ LONGLONG ClusterTime,
        _In_ BOOLEAN IsSimple,
        _In_ BOOLEAN HasReference,
        _In_ UINT64 BlockDuration);

    SsByteStreamInput Input;
    std::vector<SsMkvTrack> Tracks;
    std::vector<RxComPtr<IMFMediaType>> Types;
    std::vector<SsMkvCue> Cues;
    UINT64 SegmentStart = 0;
    UINT64 SegmentEnd = 0;
    UINT64 FirstCluster = 0;
    UINT64 Position = 0;
    UINT64 CuesOffset = 0;
    UINT64 TimecodeScale = 1000000;
    double Duration = 0;
};

BOOLEAN
SsMkvDemuxer::ReadElement(
    _In_ UINT64 Offset,
    _Out_ MkvElement* Element)
{
    UINT8 Header[12] = {};
    UINT32 Available;

    if (Offset >= Input.GetSize())
        return FALSE;
    Available = (UINT32)std::min<UINT64>(sizeof(Header), Input.GetSize() - Offset);
    if (!Input.ReadAt(Offset, Header, Available))
        return FALSE;

    MkvReader Reader(Header, Available);
    if (!Reader.ReadId(&Element->Id) || !Reader.ReadSize(&Element->Size))
        return FALSE;
    Element->DataOffset = Offset + Reader.GetOffset();
    return TRUE;
}

BOOLEAN
SsMkvDemuxer::ReadPayload(
    _In_ const MkvElement& Element,
    _Out_ std::vector<UINT8>& Payload)
{
    if (Element.Size == MkvUnknownSize || Element.Size > 256ull * 1024 * 1024 ||
        Element.DataOffset + Element.Size > Input.GetSize())
    {
        return FALSE;
    }

    Payload.resize((SIZE_T)Element.Size);
    return Payload.empty() || Input.ReadAt(Element.DataOffset, Payload.data(), (UINT32)Payload.size());
}

VOID
SsMkvDemuxer::ParseTracks(
    _In_ const std::vector<UINT8>& Payload)
{
    MkvReader Entries(Payload.data(), Payload.size());
    const UINT8* Entry;
    const UINT8* Value;
    SIZE_T EntrySize;
    SIZE_T Size;
    UINT32 Id;

    while (Entries.Next(&Id, &Entry, &EntrySize))
    {
        SsMkvTrack Track;

        if (Id != MkvTrackEntry)
            continue;

        MkvReader Fields(Entry, EntrySize);
        while (Fields.Next(&Id, &Value, &Size))
        {
            switch (Id)
            {
                case MkvTrackNumber:
                    Track.Number = MkvUnsigned(Value, Size);
                    break;
                case MkvTrackType:
                    Track.Type = MkvUnsigned(Value, Size);
                    break;
                case MkvCodecId:
                    Track.CodecId.assign((const char*)Value, Size);
                    break;
                case MkvCodecPrivate:
                    Track.Private.assign(Value, Value + Size);
                    break;
                case MkvDefaultDuration:
                    Track.DefaultDuration = MkvUnsigned(Value, Size);
                    break;
                case MkvLanguage:
                    Track.Language.assign((const char*)Value, strnlen((const char*)Value, Size));
                    break;
                case MkvFlagForced:
                    Track.Forced = MkvUnsigned(Value, Size);
                    break;

                case MkvVideo:
                {
                    MkvReader Video(Value, Size);
                    const UINT8* Field;
                    SIZE_T FieldSize;

                    while (Video.Next(&Id, &Field, &FieldSize))
                    {
                        if (Id == MkvPixelWidth)
                            Track.Width = MkvUnsigned(Field, FieldSize);
                        else if (Id == MkvPixelHeight)
                            Track.Height = MkvUnsigned(Field, FieldSize);
                        else if (Id == MkvDisplayWidth)
                            Track.DisplayWidth = MkvUnsigned(Field, FieldSize);
                        else if (Id == MkvDisplayHeight)
                            Track.DisplayHeight = MkvUnsigned(Field, FieldSize);
                    }
                    break;
                }

                case MkvAudio:
                {
                    MkvReader Audio(Value, Size);
                    const UINT8* Field;
                    SIZE_T FieldSize;

                    while (Audio.Next(&Id, &Field, &FieldSize))
                    {
                        if (Id == MkvSamplingFrequency)
                            Track.SamplingFrequency = MkvFloat(Field, FieldSize);
                        else if (Id == MkvChannels)
                            Track.Channels = MkvUnsigned(Field, FieldSize);
                        else if (Id == MkvBitDepth)
                            Track.BitDepth = MkvUnsigned(Field, FieldSize);
                    }
                    break;
                }
            }
        }

        /* Video and audio play; subtitles and the rest are left out */
        if (Track.Type == 1 || Track.Type == 2)
            Tracks.push_back(std::move(Track));
    }
}

VOID
SsMkvDemuxer::ParseCues(
    _In_ const std::vector<UINT8>& Payload)
{
    MkvReader Points(Payload.data(), Payload.size());
    const UINT8* Point;
    const UINT8* Value;
    SIZE_T PointSize;
    SIZE_T Size;
    UINT32 Id;

    while (Points.Next(&Id, &Point, &PointSize))
    {
        LONGLONG Time = 0;

        if (Id != MkvCuePoint)
            continue;

        MkvReader Fields(Point, PointSize);
        while (Fields.Next(&Id, &Value, &Size))
        {
            if (Id == MkvCueTime)
            {
                Time = (LONGLONG)(MkvUnsigned(Value, Size) * TimecodeScale / 100);
            }
            else if (Id == MkvCueTrackPositions)
            {
                MkvReader Positions(Value, Size);
                const UINT8* Field;
                SIZE_T FieldSize;
                SsMkvCue Cue = { Time, 0, 0 };

                while (Positions.Next(&Id, &Field, &FieldSize))
                {
                    if (Id == MkvCueTrack)
                        Cue.Track = MkvUnsigned(Field, FieldSize);
                    else if (Id == MkvCueClusterPosition)
                        Cue.Cluster = SegmentStart + MkvUnsigned(Field, FieldSize);
                }
                Cues.push_back(Cue);
            }
        }
    }
}

HRESULT
SsMkvDemuxer::CreateType(
    _Inout_ SsMkvTrack& Track,
    _COM_Outptr_ IMFMediaType** Result)
{
    RxComPtr<IMFMediaType> Type;
    std::wstring CodecId(Track.CodecId.begin(), Track.CodecId.end());
    std::string Error;
    GUID Subtype = GUID_NULL;
    HRESULT hr;

    *Result = nullptr;
    hr = MFCreateMediaType(Type.Put());
    if (FAILED(hr))
        return hr;

    if (Track.Type == 1)
    {
        if (Track.CodecId == "V_AV1")
            Subtype = MFVideoFormat_AV1;
        else if (Track.CodecId == "V_VP9")
            Subtype = MFVideoFormat_VP90;
        else if (Track.CodecId == "V_VP8")
            Subtype = MFVideoFormat_VP80;
        else if (Track.CodecId == "V_MPEG4/ISO/AVC")
            Subtype = MFVideoFormat_H264;
        else if (Track.CodecId == "V_MPEGH/ISO/HEVC")
            Subtype = MFVideoFormat_HEVC;
        else if (Track.CodecId == "V_MJPEG")
            Subtype = MFVideoFormat_MJPG;
        else
            return MF_E_INVALIDMEDIATYPE;

        if (Subtype == MFVideoFormat_AV1 && Track.Private.size() > 4 && Track.Private[0] == 0x81)
            Track.ParameterSets.assign(Track.Private.begin() + 4, Track.Private.end());

        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 0);
        MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, (UINT32)Track.Width, (UINT32)Track.Height);

        /* Frames per second in hundred millionths, from the 100 ns frame duration */
        if (Track.DefaultDuration >= 100)
            MFSetAttributeRatio(Type.Get(), MF_MT_FRAME_RATE,
                                (UINT32)(1000000000000000ull / (Track.DefaultDuration / 100)), 100000000);

        if (Track.DisplayWidth != 0 && Track.DisplayHeight != 0 && Track.Width != 0 && Track.Height != 0)
            MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, (UINT32)(Track.DisplayWidth * Track.Height),
                                (UINT32)(Track.DisplayHeight * Track.Width));
        else
            MFSetAttributeRatio(Type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        /* NAL codecs leave the container in Annex B with their parameter sets announced */
        if (Subtype == MFVideoFormat_H264 || Subtype == MFVideoFormat_HEVC)
        {
            RxNalConfig Record;
            BOOLEAN Parsed = (Subtype == MFVideoFormat_H264)
                                 ? RxReadAvcRecord(Track.Private.data(), Track.Private.size(), &Record)
                                 : RxReadHevcRecord(Track.Private.data(), Track.Private.size(), &Record);

            if (Parsed)
            {
                Track.LengthSize = Record.LengthSize;
                for (const std::vector<UINT8>& Unit : Record.Units)
                {
                    static const UINT8 StartCode[4] = { 0, 0, 0, 1 };

                    Track.ParameterSets.insert(Track.ParameterSets.end(), StartCode, StartCode + 4);
                    Track.ParameterSets.insert(Track.ParameterSets.end(), Unit.begin(), Unit.end());
                }
                Type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Track.ParameterSets.data(),
                              (UINT32)Track.ParameterSets.size());
                Type->SetUINT32(MF_MT_MPEG2_PROFILE, Record.ProfileIdc);
                Type->SetUINT32(MF_MT_MPEG2_LEVEL, Record.LevelIdc);
            }
        }
    }
    else
    {
        if (Track.CodecId.compare(0, 5, "A_AAC") == 0)
            Subtype = MFAudioFormat_AAC;
        else if (Track.CodecId == "A_OPUS")
            Subtype = MFAudioFormat_Opus;
        else if (Track.CodecId == "A_VORBIS")
            Subtype = MFAudioFormat_Vorbis;
        else if (Track.CodecId == "A_FLAC")
            Subtype = MFAudioFormat_FLAC;
        else if (Track.CodecId == "A_MPEG/L3")
            Subtype = MFAudioFormat_MP3;
        else if (Track.CodecId == "A_MPEG/L2" || Track.CodecId == "A_MPEG/L1")
            Subtype = MFAudioFormat_MPEG;
        else if (Track.CodecId == "A_AC3")
            Subtype = MFAudioFormat_Dolby_AC3;
        else if (Track.CodecId == "A_EAC3")
            Subtype = MFAudioFormat_Dolby_DDPlus;
        else if (Track.CodecId == "A_PCM/INT/LIT")
            Subtype = MFAudioFormat_PCM;
        else if (Track.CodecId == "A_PCM/FLOAT/IEEE")
            Subtype = MFAudioFormat_Float;
        else
            return MF_E_INVALIDMEDIATYPE;

        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
        Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)Track.Channels);
        Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)Track.SamplingFrequency);
        if (Track.BitDepth != 0)
            Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, (UINT32)Track.BitDepth);

        if (Subtype == MFAudioFormat_PCM || Subtype == MFAudioFormat_Float)
        {
            UINT32 Block = (UINT32)(Track.Channels * ((Track.BitDepth ? Track.BitDepth : 16) / 8));

            Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Block);
            Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Block * (UINT32)Track.SamplingFrequency);
        }
        else if (Subtype == MFAudioFormat_AAC)
        {
            std::vector<UINT8> UserData(12, 0);

            UserData.insert(UserData.end(), Track.Private.begin(), Track.Private.end());
            Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
            Type->SetBlob(MF_MT_USER_DATA, UserData.data(), (UINT32)UserData.size());
        }
        else if (!Track.Private.empty())
        {
            Type->SetBlob(MF_MT_USER_DATA, Track.Private.data(), (UINT32)Track.Private.size());
        }
    }

    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    Type->SetUINT32(MF_MT_COMPRESSED, (Subtype == MFAudioFormat_PCM || Subtype == MFAudioFormat_Float) ? 0 : 1);
    Type->SetUINT32(MF_MT_AVG_BITRATE, 0);
    Type->SetString(SsAttributeCodecId, CodecId.c_str());

    *Result = Type.Copy();
    return S_OK;
}

HRESULT
SsMkvDemuxer::Open(VOID)
{
    std::vector<UINT8> Payload;
    MkvElement Element;
    UINT64 Offset;
    BOOLEAN HasTracks = FALSE;
    SIZE_T Index;
    HRESULT hr;

    if (!ReadElement(0, &Element) || Element.Id != MkvEbml || !ReadPayload(Element, Payload))
        return MF_E_INVALID_FILE_FORMAT;

    {
        MkvReader Header(Payload.data(), Payload.size());
        const UINT8* Value;
        SIZE_T Size;
        UINT32 Id;
        std::string DocType;

        while (Header.Next(&Id, &Value, &Size))
        {
            if (Id == MkvDocType)
                DocType.assign((const char*)Value, strnlen((const char*)Value, Size));
        }
        if (DocType != "matroska" && DocType != "webm")
            return MF_E_INVALID_FILE_FORMAT;
    }

    Offset = Element.DataOffset + Element.Size;
    if (!ReadElement(Offset, &Element) || Element.Id != MkvSegment)
        return MF_E_INVALID_FILE_FORMAT;
    SegmentStart = Element.DataOffset;
    SegmentEnd = (Element.Size == MkvUnknownSize) ? Input.GetSize()
                                                  : std::min<UINT64>(Input.GetSize(), SegmentStart + Element.Size);

    /* Everything needed ahead of the first cluster, and a SeekHead pointing at the Cues */
    for (Offset = SegmentStart; Offset < SegmentEnd && ReadElement(Offset, &Element);)
    {
        if (Element.Id == MkvCluster)
        {
            FirstCluster = Offset;
            break;
        }
        if (Element.Size == MkvUnknownSize)
            break;

        if (Element.Id == MkvInfo && ReadPayload(Element, Payload))
        {
            MkvReader Info(Payload.data(), Payload.size());
            const UINT8* Value;
            SIZE_T Size;
            UINT32 Id;

            while (Info.Next(&Id, &Value, &Size))
            {
                if (Id == MkvTimecodeScale)
                    TimecodeScale = MkvUnsigned(Value, Size);
                else if (Id == MkvDuration)
                    Duration = MkvFloat(Value, Size);
            }
            if (TimecodeScale == 0)
                TimecodeScale = 1000000;
        }
        else if (Element.Id == MkvTracks && ReadPayload(Element, Payload))
        {
            ParseTracks(Payload);
            HasTracks = TRUE;
        }
        else if (Element.Id == MkvSeekHead && ReadPayload(Element, Payload))
        {
            MkvReader Seeks(Payload.data(), Payload.size());
            const UINT8* Entry;
            SIZE_T EntrySize;
            UINT32 Id;

            while (Seeks.Next(&Id, &Entry, &EntrySize))
            {
                MkvReader Fields(Entry, EntrySize);
                const UINT8* Value;
                UINT64 SeekId = 0;
                UINT64 SeekPosition = 0;
                SIZE_T Size;

                if (Id != MkvSeek)
                    continue;
                while (Fields.Next(&Id, &Value, &Size))
                {
                    if (Id == MkvSeekId)
                        SeekId = MkvUnsigned(Value, Size);
                    else if (Id == MkvSeekPosition)
                        SeekPosition = MkvUnsigned(Value, Size);
                }
                if (SeekId == MkvCues)
                    CuesOffset = SegmentStart + SeekPosition;
            }
        }
        else if (Element.Id == MkvCues)
        {
            CuesOffset = Offset;
        }

        Offset = Element.DataOffset + Element.Size;
    }

    if (!HasTracks || FirstCluster == 0)
        return MF_E_INVALID_FILE_FORMAT;

    if (CuesOffset != 0 && ReadElement(CuesOffset, &Element) && Element.Id == MkvCues &&
        ReadPayload(Element, Payload))
    {
        ParseCues(Payload);
    }

    /* Video first in the stream order, as the file lists its tracks within each kind */
    std::stable_sort(Tracks.begin(), Tracks.end(), [](const SsMkvTrack& Left, const SsMkvTrack& Right)
    {
        return Left.Type < Right.Type;
    });

    for (Index = 0; Index < Tracks.size();)
    {
        RxComPtr<IMFMediaType> Type;

        hr = CreateType(Tracks[Index], Type.Put());
        if (FAILED(hr))
        {
            RX_TRACE(L"Matroska track %S skipped", Tracks[Index].CodecId.c_str());
            Tracks.erase(Tracks.begin() + Index);
            continue;
        }
        Types.push_back(Type);
        Index++;
    }

    if (Tracks.empty())
        return MF_E_INVALID_FILE_FORMAT;

    Position = FirstCluster;
    return S_OK;
}

HRESULT
SsMkvDemuxer::CreatePresentationDescriptor(
    _COM_Outptr_ IMFPresentationDescriptor** Result)
{
    std::vector<RxComPtr<IMFStreamDescriptor>> Descriptors;
    std::vector<IMFStreamDescriptor*> Pointers;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    BOOLEAN HasVideo = FALSE;
    BOOLEAN HasAudio = FALSE;
    SIZE_T Index;
    HRESULT hr;

    *Result = nullptr;
    for (Index = 0; Index < Tracks.size(); Index++)
    {
        RxComPtr<IMFStreamDescriptor> Descriptor;

        hr = SsCreateStreamDescriptor((DWORD)Index + 1, Types[Index].Get(), TRUE, Descriptor.Put());
        if (FAILED(hr))
            return hr;
        Descriptor->SetString(MF_SD_LANGUAGE, SsMkvLanguage(Tracks[Index].Language).c_str());
        Descriptor->SetUINT32(SsAttributeForced, (UINT32)Tracks[Index].Forced);
        Descriptors.push_back(Descriptor);
        Pointers.push_back(Descriptor.Get());
    }

    hr = MFCreatePresentationDescriptor((DWORD)Pointers.size(), Pointers.data(), Presentation.Put());
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Tracks.size(); Index++)
    {
        BOOLEAN* Seen = (Tracks[Index].Type == 1) ? &HasVideo : &HasAudio;

        if (*Seen)
            Presentation->DeselectStream((DWORD)Index);
        else
            Presentation->SelectStream((DWORD)Index);
        *Seen = TRUE;
    }

    Presentation->SetUINT64(MF_PD_DURATION, (UINT64)(Duration * (double)TimecodeScale / 100.0));
    Presentation->SetString(MF_PD_MIME_TYPE, HasVideo ? L"video/x-matroska" : L"audio/x-matroska");
    Presentation->SetUINT64(MF_PD_TOTAL_FILE_SIZE, Input.GetSize());

    *Result = Presentation.Copy();
    return S_OK;
}

VOID
SsMkvDemuxer::ParseBlock(
    _In_reads_bytes_(Size) const UINT8* Block,
    _In_ SIZE_T Size,
    _In_ LONGLONG ClusterTime,
    _In_ BOOLEAN IsSimple,
    _In_ BOOLEAN HasReference,
    _In_ UINT64 BlockDuration)
{
    std::vector<SIZE_T> Sizes;
    MkvReader Reader(Block, Size);
    SsMkvTrack* Track = nullptr;
    LONGLONG Time;
    LONGLONG FrameDuration;
    UINT64 Number;
    SIZE_T Offset;
    SIZE_T Frame;
    UINT8 Flags;
    UINT32 Count;

    if (!Reader.ReadSize(&Number))
        return;
    for (SsMkvTrack& Each : Tracks)
    {
        if (Each.Number == Number)
            Track = &Each;
    }
    if (Track == nullptr || Track->Queue.size() >= SS_MKV_QUEUE_LIMIT)
        return;

    Offset = Reader.GetOffset();
    if (Offset + 3 > Size)
        return;
    Time = (ClusterTime + (INT16)((Block[Offset] << 8) | Block[Offset + 1])) * (LONGLONG)TimecodeScale / 100;
    Flags = Block[Offset + 2];
    Offset += 3;

    /* Laced blocks hold several frames that share the block's timestamp onwards */
    if ((Flags & 0x06) == 0)
    {
        Sizes.push_back(Size - Offset);
    }
    else
    {
        if (Offset >= Size)
            return;
        Count = Block[Offset++] + 1u;

        if ((Flags & 0x06) == 0x02)
        {
            /* Xiph lacing: each size but the last as a run of bytes */
            for (Frame = 0; Frame + 1 < Count; Frame++)
            {
                SIZE_T Length = 0;

                while (Offset < Size && Block[Offset] == 0xFF)
                    Length += Block[Offset++];
                if (Offset >= Size)
                    return;
                Length += Block[Offset++];
                Sizes.push_back(Length);
            }
        }
        else if ((Flags & 0x06) == 0x06)
        {
            /* EBML lacing: the first size, then signed differences */
            MkvReader Lacing(Block + Offset, Size - Offset);
            UINT64 First;
            INT64 Last;

            if (!Lacing.ReadSize(&First))
                return;
            Sizes.push_back((SIZE_T)First);
            Last = (INT64)First;
            for (Frame = 1; Frame + 1 < Count; Frame++)
            {
                UINT64 Raw;
                SIZE_T Before = Lacing.GetOffset();
                UINT32 Bytes;

                if (!Lacing.ReadSize(&Raw))
                    return;
                Bytes = (UINT32)(Lacing.GetOffset() - Before);
                Last += (INT64)Raw - (INT64)((1ull << (7 * Bytes - 1)) - 1);
                if (Last < 0)
                    return;
                Sizes.push_back((SIZE_T)Last);
            }
            Offset += Lacing.GetOffset();
        }

        if ((Flags & 0x06) == 0x04)
        {
            if ((Size - Offset) % Count != 0)
                return;
            Sizes.assign(Count, (Size - Offset) / Count);
        }
        else
        {
            SIZE_T Used = 0;

            for (SIZE_T Length : Sizes)
                Used += Length;
            if (Used > Size - Offset)
                return;
            Sizes.push_back(Size - Offset - Used);
        }
    }

    FrameDuration = (BlockDuration != 0) ? (LONGLONG)(BlockDuration * TimecodeScale / 100) / (LONGLONG)Sizes.size()
                                         : (LONGLONG)(Track->DefaultDuration / 100);

    for (SIZE_T Length : Sizes)
    {
        SsMkvFrame Entry;

        if (Length > Size - Offset)
            return;

        if (Track->LengthSize != 0)
        {
            /* Length fields become start codes; key frames lead with the parameter sets */
            if (IsSimple ? (Flags & 0x80) != 0 : !HasReference)
                Entry.Data = Track->ParameterSets;
            for (SIZE_T Unit = Offset; Unit + Track->LengthSize <= Offset + Length;)
            {
                UINT32 UnitSize = 0;
                UINT32 Byte;

                for (Byte = 0; Byte < Track->LengthSize; Byte++)
                    UnitSize = (UnitSize << 8) | Block[Unit + Byte];
                Unit += Track->LengthSize;
                if (UnitSize == 0 || UnitSize > Offset + Length - Unit)
                    break;
                Entry.Data.push_back(0);
                Entry.Data.push_back(0);
                Entry.Data.push_back(0);
                Entry.Data.push_back(1);
                Entry.Data.insert(Entry.Data.end(), Block + Unit, Block + Unit + UnitSize);
                Unit += UnitSize;
            }
        }
        else
        {
            if (IsSimple ? (Flags & 0x80) != 0 : !HasReference)
                Entry.Data = Track->ParameterSets;
            Entry.Data.insert(Entry.Data.end(), Block + Offset, Block + Offset + Length);
        }

        Entry.Time = Time;
        Entry.Duration = FrameDuration;
        Entry.IsKey = IsSimple ? (Flags & 0x80) != 0 : !HasReference;
        if (Track->Type == 2)
            Entry.IsKey = TRUE;
        Offset += Length;
        Time += FrameDuration;

        /* After a seek, frames ahead of the start are dropped, and video waits for a key frame */
        if (Entry.Time < Track->SkipBefore && Track->Type == 2)
            continue;
        if (Track->SkipBefore != LLONG_MIN && Track->Type == 1)
        {
            if (!Entry.IsKey)
                continue;
            Track->SkipBefore = LLONG_MIN;
        }
        Track->Queue.push_back(std::move(Entry));
    }
}

BOOLEAN
SsMkvDemuxer::ParseCluster(VOID)
{
    std::vector<UINT8> Payload;
    MkvElement Element;
    LONGLONG ClusterTime = 0;
    UINT64 End;
    UINT64 Offset;

    while (Position < SegmentEnd && ReadElement(Position, &Element))
    {
        if (Element.Id != MkvCluster)
        {
            if (Element.Size == MkvUnknownSize)
                return FALSE;
            Position = Element.DataOffset + Element.Size;
            continue;
        }

        /* A cluster of unknown size runs to the next cluster or the end */
        End = (Element.Size == MkvUnknownSize) ? SegmentEnd : Element.DataOffset + Element.Size;
        for (Offset = Element.DataOffset; Offset < End && ReadElement(Offset, &Element);)
        {
            if (Element.Id == MkvCluster || Element.Size == MkvUnknownSize)
                break;
            Offset = Element.DataOffset + Element.Size;

            if (Element.Id == MkvTimecode && ReadPayload(Element, Payload))
            {
                ClusterTime = (LONGLONG)MkvUnsigned(Payload.data(), Payload.size());
            }
            else if (Element.Id == MkvSimpleBlock && ReadPayload(Element, Payload))
            {
                ParseBlock(Payload.data(), Payload.size(), ClusterTime, TRUE, FALSE, 0);
            }
            else if (Element.Id == MkvBlockGroup && ReadPayload(Element, Payload))
            {
                MkvReader Group(Payload.data(), Payload.size());
                const UINT8* Block = nullptr;
                const UINT8* Value;
                SIZE_T BlockSize = 0;
                SIZE_T Size;
                UINT64 BlockDuration = 0;
                BOOLEAN HasReference = FALSE;
                UINT32 Id;

                while (Group.Next(&Id, &Value, &Size))
                {
                    if (Id == MkvBlock)
                    {
                        Block = Value;
                        BlockSize = Size;
                    }
                    else if (Id == MkvReferenceBlock)
                    {
                        HasReference = TRUE;
                    }
                    else if (Id == MkvBlockDuration)
                    {
                        BlockDuration = MkvUnsigned(Value, Size);
                    }
                }
                if (Block != nullptr)
                    ParseBlock(Block, BlockSize, ClusterTime, FALSE, HasReference, BlockDuration);
            }
        }

        Position = Offset;
        return TRUE;
    }

    return FALSE;
}

HRESULT
SsMkvDemuxer::Seek(
    _In_ LONGLONG Time)
{
    UINT64 Target = FirstCluster;
    LONGLONG TargetTime = 0;
    UINT64 VideoTrack = 0;

    for (const SsMkvTrack& Track : Tracks)
    {
        if (Track.Type == 1 && VideoTrack == 0)
            VideoTrack = Track.Number;
    }

    /* Cue points name clusters that start with a key frame; video ones decide when there is video */
    for (const SsMkvCue& Cue : Cues)
    {
        if ((VideoTrack == 0 || Cue.Track == VideoTrack) && Cue.Time <= Time && Cue.Time >= TargetTime)
        {
            Target = Cue.Cluster;
            TargetTime = Cue.Time;
        }
    }

    Position = Target;
    for (SsMkvTrack& Track : Tracks)
    {
        Track.Queue.clear();
        Track.Discontinuity = TRUE;
        Track.SkipBefore = (Track.Type == 1) ? 0 : TargetTime;
    }
    return S_OK;
}

HRESULT
SsMkvDemuxer::ReadSample(
    _In_ DWORD Stream,
    _COM_Outptr_ IMFSample** Result)
{
    RxComPtr<IMFSample> Sample;
    SsMkvTrack* Track;
    SsMkvFrame Frame;
    HRESULT hr;

    *Result = nullptr;
    if (Stream >= Tracks.size())
        return E_INVALIDARG;
    Track = &Tracks[Stream];

    while (Track->Queue.empty())
    {
        if (!ParseCluster())
            return MF_E_END_OF_STREAM;
    }

    Frame = std::move(Track->Queue.front());
    Track->Queue.pop_front();

    hr = SsCreateSampleFromBytes(Frame.Data.data(), (DWORD)Frame.Data.size(), Sample.Put());
    if (FAILED(hr))
        return hr;
    Sample->SetSampleTime(Frame.Time);
    if (Frame.Duration != 0)
        Sample->SetSampleDuration(Frame.Duration);
    if (Frame.IsKey)
        Sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
    if (Track->Discontinuity)
        Sample->SetUINT32(MFSampleExtension_Discontinuity, 1);
    Track->Discontinuity = FALSE;

    *Result = Sample.Copy();
    return S_OK;
}

HRESULT
SsOpenMatroskaDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    std::unique_ptr<SsMkvDemuxer> Reader(new (std::nothrow) SsMkvDemuxer(Stream));
    HRESULT hr;

    if (!Reader)
        return E_OUTOFMEMORY;
    hr = Reader->Open();
    if (FAILED(hr))
        return hr;

    Demuxer = std::move(Reader);
    return S_OK;
}
