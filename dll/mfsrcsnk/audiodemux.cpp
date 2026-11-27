/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WAVE, MP3 and ADTS readers for the media source
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"
#include "codecconfig.hpp"

#include <mmreg.h>

#include <algorithm>

/* Largest sample each reader hands out, in bytes of whole frames */
#define SS_MP3_SAMPLE_BYTES 8192
#define SS_ADTS_SAMPLE_BYTES 16384

/* The ADTS bit rate is measured over the frames that fit in this much of the file */
#define SS_ADTS_RATE_BYTES 24576

struct SsAudioFrame
{
    UINT64 Offset;
    UINT32 Size;
};

/* Reads a stream front to back in blocks so frame scans do not seek per header */
class SsBlockReader
{
public:
    SsBlockReader(
        _In_ RxContainerInput* Input) : Input(Input)
    {
    }

    /* Points at Size bytes from Offset; FALSE past the end */
    _Ret_maybenull_
    const UINT8*
    Peek(
        _In_ UINT64 Offset,
        _In_ UINT32 Size)
    {
        UINT64 Length = Input->GetSize();
        UINT32 Fill;

        if (Offset + Size > Length)
            return nullptr;
        if (Offset < Start || Offset + Size > Start + Block.size())
        {
            Fill = (UINT32)std::min<UINT64>(65536, Length - Offset);
            if (Fill < Size)
                Fill = Size;
            Block.resize(Fill);
            if (!Input->ReadAt(Offset, Block.data(), Fill))
                return nullptr;
            Start = Offset;
        }
        return Block.data() + (Offset - Start);
    }

private:
    RxContainerInput* Input;
    std::vector<UINT8> Block;
    UINT64 Start = 0;
};

/* Size of an ID3v2 tag at Offset, zero when there is none */
static
UINT32
SsId3Size(
    _Inout_ SsBlockReader& Reader,
    _In_ UINT64 Offset)
{
    const UINT8* Header = Reader.Peek(Offset, 10);

    if (Header == nullptr || memcmp(Header, "ID3", 3) != 0)
        return 0;

    /* Synchsafe size, plus the footer when the flags say it is there */
    return 10 + ((UINT32)(Header[6] & 0x7F) << 21 | (UINT32)(Header[7] & 0x7F) << 14 |
                 (UINT32)(Header[8] & 0x7F) << 7 | (Header[9] & 0x7F)) +
           ((Header[5] & 0x10) ? 10 : 0);
}

static
HRESULT
SsReadAll(
    _In_ RxContainerInput* Input,
    _In_ UINT64 Offset,
    _In_ UINT32 Size,
    _Out_ std::vector<UINT8>& Data)
{
    Data.resize(Size);
    if (Size != 0 && !Input->ReadAt(Offset, Data.data(), Size))
        return MF_E_INVALID_FILE_FORMAT;
    return S_OK;
}

/*
 * Groups whole frames from First into a sample of at most Limit bytes.
 * Returns the number of frames taken, zero at the end.
 */
static
SIZE_T
SsGatherFrames(
    _In_ RxContainerInput* Input,
    _In_ const std::vector<SsAudioFrame>& Frames,
    _In_ SIZE_T First,
    _In_ UINT32 Limit,
    _COM_Outptr_ IMFSample** Sample)
{
    std::vector<UINT8> Data;
    UINT64 End;
    SIZE_T Last = First;

    *Sample = nullptr;
    if (First >= Frames.size())
        return 0;

    End = Frames[First].Offset + Frames[First].Size;
    while (Last + 1 < Frames.size() && Frames[Last + 1].Offset + Frames[Last + 1].Size - Frames[First].Offset <= Limit)
    {
        Last++;
        End = Frames[Last].Offset + Frames[Last].Size;
    }

    if (FAILED(SsReadAll(Input, Frames[First].Offset, (UINT32)(End - Frames[First].Offset), Data)) ||
        FAILED(SsCreateSampleFromBytes(Data.data(), (DWORD)Data.size(), Sample)))
    {
        return 0;
    }

    return Last - First + 1;
}

/* WAVE: RIFF chunks around PCM or other WAVEFORMATEX data */
class SsWaveDemuxer final : public SsDemuxer
{
public:
    explicit
    SsWaveDemuxer(
        _In_ IMFByteStream* Stream) : Input(Stream)
    {
    }

    HRESULT
    Open(VOID)
    {
        std::vector<UINT8> Format;
        UINT8 Header[12];
        UINT64 Offset = 12;
        UINT32 ChunkSize;
        HRESULT hr;

        if (!Input.ReadAt(0, Header, sizeof(Header)) || memcmp(Header, "RIFF", 4) != 0 ||
            memcmp(Header + 8, "WAVE", 4) != 0)
        {
            return MF_E_INVALID_FILE_FORMAT;
        }

        while (Offset + 8 <= Input.GetSize())
        {
            UINT8 Chunk[8];

            if (!Input.ReadAt(Offset, Chunk, sizeof(Chunk)))
                break;
            ChunkSize = Chunk[4] | (Chunk[5] << 8) | (Chunk[6] << 16) | ((UINT32)Chunk[7] << 24);

            if (memcmp(Chunk, "fmt ", 4) == 0 && ChunkSize >= 14 && ChunkSize < 4096)
            {
                hr = SsReadAll(&Input, Offset + 8, ChunkSize, Format);
                if (FAILED(hr))
                    return hr;
            }
            else if (memcmp(Chunk, "data", 4) == 0)
            {
                DataStart = Offset + 8;
                DataSize = std::min<UINT64>(ChunkSize, Input.GetSize() - DataStart);
                break;
            }

            Offset += 8 + (UINT64)ChunkSize + (ChunkSize & 1);
        }

        if (Format.empty() || DataStart == 0)
            return MF_E_INVALID_FILE_FORMAT;

        /* PCMWAVEFORMAT chunks stop before cbSize */
        if (Format.size() < sizeof(WAVEFORMATEX))
            Format.resize(sizeof(WAVEFORMATEX), 0);
        WaveFormat = Format;
        Wave = reinterpret_cast<WAVEFORMATEX*>(WaveFormat.data());
        if (Wave->nAvgBytesPerSec == 0 || Wave->nBlockAlign == 0)
            return MF_E_INVALID_FILE_FORMAT;
        if (Format.size() < sizeof(WAVEFORMATEX) + Wave->cbSize)
            Wave->cbSize = (WORD)(Format.size() - sizeof(WAVEFORMATEX));

        hr = MFCreateMediaType(Type.Put());
        if (SUCCEEDED(hr))
            hr = MFInitMediaTypeFromWaveFormatEx(Type.Get(), Wave, (UINT32)WaveFormat.size());
        return hr;
    }

    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Result) override
    {
        RxComPtr<IMFStreamDescriptor> Descriptor;
        RxComPtr<IMFPresentationDescriptor> Presentation;
        IMFStreamDescriptor* List;
        HRESULT hr;

        *Result = nullptr;
        hr = SsCreateStreamDescriptor(1, Type.Get(), FALSE, Descriptor.Put());
        if (FAILED(hr))
            return hr;
        Descriptor->SetUINT32(MF_SD_AUDIO_ENCODER_DELAY, 0);
        Descriptor->SetUINT32(MF_SD_AUDIO_ENCODER_PADDING, 0);

        List = Descriptor.Get();
        hr = MFCreatePresentationDescriptor(1, &List, Presentation.Put());
        if (FAILED(hr))
            return hr;
        Presentation->SelectStream(0);
        Presentation->SetUINT32(MF_PD_AUDIO_ENCODING_BITRATE, Wave->nAvgBytesPerSec * 8);
        Presentation->SetUINT64(MF_PD_DURATION, DataSize * 10000000 / Wave->nAvgBytesPerSec);
        Presentation->SetString(MF_PD_MIME_TYPE, L"audio/wav");
        Presentation->SetUINT64(MF_PD_TOTAL_FILE_SIZE, Input.GetSize());

        *Result = Presentation.Copy();
        return S_OK;
    }

    HRESULT
    Seek(
        _In_ LONGLONG Time) override
    {
        UINT64 Position = (Time <= 0) ? 0 : (UINT64)Time * Wave->nAvgBytesPerSec / 10000000;

        Position -= Position % Wave->nBlockAlign;
        Next = std::min<UINT64>(Position, DataSize);
        return S_OK;
    }

    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Result) override
    {
        std::vector<UINT8> Data;
        RxComPtr<IMFSample> Sample;
        UINT32 Chunk;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Stream);

        *Result = nullptr;
        if (Next >= DataSize)
            return MF_E_END_OF_STREAM;

        /* A tenth of a second of whole blocks */
        Chunk = Wave->nAvgBytesPerSec / 10;
        Chunk -= Chunk % Wave->nBlockAlign;
        if (Chunk == 0)
            Chunk = Wave->nBlockAlign;
        Chunk = (UINT32)std::min<UINT64>(Chunk, DataSize - Next);

        hr = SsReadAll(&Input, DataStart + Next, Chunk, Data);
        if (SUCCEEDED(hr))
            hr = SsCreateSampleFromBytes(Data.data(), Chunk, Sample.Put());
        if (FAILED(hr))
            return hr;

        Sample->SetSampleTime((LONGLONG)(Next * 10000000 / Wave->nAvgBytesPerSec));
        Sample->SetSampleDuration((LONGLONG)((UINT64)Chunk * 10000000 / Wave->nAvgBytesPerSec));
        Sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
        Next += Chunk;

        *Result = Sample.Copy();
        return S_OK;
    }

    SsRateTraits
    GetRateTraits(VOID) override
    {
        return { TRUE, FALSE };
    }

private:
    SsByteStreamInput Input;
    std::vector<UINT8> WaveFormat;
    WAVEFORMATEX* Wave = nullptr;
    RxComPtr<IMFMediaType> Type;
    UINT64 DataStart = 0;
    UINT64 DataSize = 0;
    UINT64 Next = 0;
};

/* MPEG audio frame header fields */
struct SsMpegHeader
{
    UINT32 Version;
    UINT32 Layer;
    UINT32 Bitrate;
    UINT32 SampleRate;
    UINT32 Channels;
    UINT32 SamplesPerFrame;
    UINT32 Size;
};

static
BOOLEAN
SsReadMpegHeader(
    _In_reads_bytes_(4) const UINT8* Data,
    _Out_ SsMpegHeader* Header)
{
    static const UINT16 Rates[3] = { 44100, 48000, 32000 };
    static const UINT16 Bitrates[2][3][15] =
    {
        {
            { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
            { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
            { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 },
        },
        {
            { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
            { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
            { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
        },
    };
    UINT32 VersionBits;
    UINT32 LayerBits;
    UINT32 RateIndex;
    UINT32 BitrateIndex;
    UINT32 Padding;
    BOOLEAN Mpeg1;

    if (Data[0] != 0xFF || (Data[1] & 0xE0) != 0xE0)
        return FALSE;

    VersionBits = (Data[1] >> 3) & 3;
    LayerBits = (Data[1] >> 1) & 3;
    BitrateIndex = Data[2] >> 4;
    RateIndex = (Data[2] >> 2) & 3;
    Padding = (Data[2] >> 1) & 1;
    if (VersionBits == 1 || LayerBits == 0 || BitrateIndex == 0 || BitrateIndex == 15 || RateIndex == 3)
        return FALSE;

    Mpeg1 = (VersionBits == 3);
    Header->Version = VersionBits;
    Header->Layer = 4 - LayerBits;
    Header->Bitrate = Bitrates[Mpeg1 ? 0 : 1][Mpeg1 ? Header->Layer - 1 : (Header->Layer == 1 ? 0 : 1)]
                              [BitrateIndex] * 1000;
    Header->SampleRate = Rates[RateIndex] >> (Mpeg1 ? 0 : (VersionBits == 2 ? 1 : 2));
    Header->Channels = ((Data[3] >> 6) == 3) ? 1 : 2;

    if (Header->Layer == 1)
    {
        Header->SamplesPerFrame = 384;
        Header->Size = (12 * Header->Bitrate / Header->SampleRate + Padding) * 4;
    }
    else
    {
        Header->SamplesPerFrame = (Header->Layer == 3 && !Mpeg1) ? 576 : 1152;
        Header->Size = Header->SamplesPerFrame / 8 * Header->Bitrate / Header->SampleRate + Padding;
    }

    return Header->Size > 4;
}

/* MP3 and other MPEG audio layers */
class SsMp3Demuxer final : public SsDemuxer
{
public:
    explicit
    SsMp3Demuxer(
        _In_ IMFByteStream* Stream) : Input(Stream)
    {
    }

    HRESULT
    Open(VOID)
    {
        SsBlockReader Reader(&Input);
        SsMpegHeader Following;
        const UINT8* Data;
        UINT64 Offset;
        UINT64 Limit;
        UINT64 End = Input.GetSize();
        UINT32 Tag;

        Tag = SsId3Size(Reader, 0);
        if (Tag != 0)
            ReadEncoderGaps(Tag);
        DataStart = Tag;

        /* A trailing ID3v1 tag is not audio */
        Data = (End >= 128) ? Reader.Peek(End - 128, 3) : nullptr;
        if (Data != nullptr && memcmp(Data, "TAG", 3) == 0)
            End -= 128;
        DataEnd = End;

        /* The first frame is one whose successor also parses */
        Limit = std::min<UINT64>(End, DataStart + 65536);
        for (Offset = DataStart; Offset + 4 <= Limit; Offset++)
        {
            Data = Reader.Peek(Offset, 4);
            if (Data == nullptr || !SsReadMpegHeader(Data, &First))
                continue;
            Data = Reader.Peek(Offset + First.Size, 4);
            if (Offset + First.Size == End || (Data != nullptr && SsReadMpegHeader(Data, &Following)))
                break;
        }
        if (Offset + 4 > Limit)
            return MF_E_INVALID_FILE_FORMAT;

        while (Offset + 4 <= End)
        {
            Data = Reader.Peek(Offset, 4);
            if (Data == nullptr || !SsReadMpegHeader(Data, &Following) || Offset + Following.Size > End)
                break;
            Frames.push_back({ Offset, Following.Size });
            Offset += Following.Size;
        }

        FrameDuration = (LONGLONG)First.SamplesPerFrame * 10000000 / First.SampleRate;
        Duration = (LONGLONG)((DataEnd - DataStart) * 8 * 10000000 / First.Bitrate);
        return CreateType();
    }

    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Result) override
    {
        RxComPtr<IMFStreamDescriptor> Descriptor;
        RxComPtr<IMFPresentationDescriptor> Presentation;
        RxComPtr<IMFAttributes> StreamAttributes;
        IMFStreamDescriptor* List;
        UINT64 Modified;
        HRESULT hr;

        *Result = nullptr;
        hr = SsCreateStreamDescriptor(1, Type.Get(), TRUE, Descriptor.Put());
        if (FAILED(hr))
            return hr;
        Descriptor->SetUINT32(MF_SD_AUDIO_ENCODER_DELAY, EncoderDelay);
        Descriptor->SetUINT32(MF_SD_AUDIO_ENCODER_PADDING, EncoderPadding);

        List = Descriptor.Get();
        hr = MFCreatePresentationDescriptor(1, &List, Presentation.Put());
        if (FAILED(hr))
            return hr;
        Presentation->SelectStream(0);
        Presentation->SetUINT32(MF_PD_AUDIO_ENCODING_BITRATE, First.Bitrate);
        Presentation->SetUINT32(MF_PD_AUDIO_ISVARIABLEBITRATE, 0);
        Presentation->SetUINT64(MF_PD_DURATION, (UINT64)Duration);
        Presentation->SetString(MF_PD_MIME_TYPE, L"audio/mpeg");
        Presentation->SetUINT64(MF_PD_TOTAL_FILE_SIZE, Input.GetSize());

        /* The byte stream knows when the file last changed */
        if (SUCCEEDED(Input.GetStream()->QueryInterface(IID_PPV_ARGS(StreamAttributes.Put()))) &&
            SUCCEEDED(StreamAttributes->GetBlob(MF_BYTESTREAM_LAST_MODIFIED_TIME, reinterpret_cast<UINT8*>(&Modified),
                                                sizeof(Modified), nullptr)))
        {
            Presentation->SetBlob(MF_PD_LAST_MODIFIED_TIME, reinterpret_cast<UINT8*>(&Modified), sizeof(Modified));
        }

        *Result = Presentation.Copy();
        return S_OK;
    }

    HRESULT
    Seek(
        _In_ LONGLONG Time) override
    {
        /* Frames are spread evenly over the duration, as a seek table would */
        if (Time <= 0 || Duration <= 0)
            Next = 0;
        else
            Next = (SIZE_T)std::min<UINT64>(Frames.size(), (UINT64)Time * Frames.size() / (UINT64)Duration);
        NextTime = (Frames.empty()) ? 0 : (LONGLONG)((UINT64)Duration * Next / Frames.size());
        CleanPoint = TRUE;
        return S_OK;
    }

    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Result) override
    {
        RxComPtr<IMFSample> Sample;
        SIZE_T Taken;

        UNREFERENCED_PARAMETER(Stream);

        *Result = nullptr;
        Taken = SsGatherFrames(&Input, Frames, Next, SS_MP3_SAMPLE_BYTES, Sample.Put());
        if (Taken == 0)
            return MF_E_END_OF_STREAM;

        Sample->SetSampleTime(NextTime);
        Sample->SetSampleDuration(FrameDuration * (LONGLONG)Taken);
        if (CleanPoint)
            Sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
        CleanPoint = FALSE;
        Next += Taken;
        NextTime += FrameDuration * (LONGLONG)Taken;

        *Result = Sample.Copy();
        return S_OK;
    }

    SsRateTraits
    GetRateTraits(VOID) override
    {
        return { TRUE, FALSE };
    }

    BOOLEAN
    SeekEventsCarryTime(VOID) override
    {
        return FALSE;
    }

private:
    HRESULT
    CreateType(VOID)
    {
        MPEGLAYER3WAVEFORMAT Format = {};
        HRESULT hr;

        hr = MFCreateMediaType(Type.Put());
        if (FAILED(hr))
            return hr;

        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetGUID(MF_MT_SUBTYPE, (First.Layer == 3) ? MFAudioFormat_MP3 : MFAudioFormat_MPEG);
        Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, First.Channels);
        Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, First.SampleRate);
        Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, First.Bitrate / 8);
        Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
        Type->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, 1);

        /* MPEGLAYER3WAVEFORMAT past its WAVEFORMATEX */
        Format.wID = MPEGLAYER3_ID_MPEG;
        Format.fdwFlags = MPEGLAYER3_FLAG_PADDING_ISO;
        Format.nBlockSize = (WORD)(First.SamplesPerFrame / 8 * First.Bitrate / First.SampleRate);
        return Type->SetBlob(MF_MT_USER_DATA, reinterpret_cast<UINT8*>(&Format.wID),
                             sizeof(Format) - sizeof(Format.wfx));
    }

    /* iTunSMPB in an ID3 comment holds the encoder delay and padding in hex */
    VOID
    ReadEncoderGaps(
        _In_ UINT32 TagSize)
    {
        static const char Key[] = "iTunSMPB";
        std::vector<UINT8> Tag;
        UINT32 Fields[3] = {};
        UINT32 Field = 0;
        BOOLEAN InNumber = FALSE;
        SIZE_T Found;
        SIZE_T Index;

        if (TagSize > 1024 * 1024 || FAILED(SsReadAll(&Input, 0, TagSize, Tag)))
            return;

        for (Found = 0; Found + sizeof(Key) - 1 <= Tag.size(); Found++)
        {
            if (memcmp(Tag.data() + Found, Key, sizeof(Key) - 1) == 0)
                break;
        }
        if (Found + sizeof(Key) - 1 > Tag.size())
            return;

        for (Index = Found + sizeof(Key) - 1; Index < Tag.size() && Index < Found + 128 && Field < 3; Index++)
        {
            UINT8 Byte = Tag[Index];
            UINT32 Digit;

            if (Byte == 0 && !InNumber)
                continue;
            if (Byte >= '0' && Byte <= '9')
                Digit = Byte - '0';
            else if (Byte >= 'A' && Byte <= 'F')
                Digit = Byte - 'A' + 10;
            else if (Byte >= 'a' && Byte <= 'f')
                Digit = Byte - 'a' + 10;
            else
            {
                if (InNumber)
                    Field++;
                InNumber = FALSE;
                continue;
            }

            Fields[Field] = (Fields[Field] << 4) | Digit;
            InNumber = TRUE;
        }

        EncoderDelay = Fields[1];
        EncoderPadding = Fields[2];
    }

    SsByteStreamInput Input;
    RxComPtr<IMFMediaType> Type;
    std::vector<SsAudioFrame> Frames;
    SsMpegHeader First = {};
    UINT64 DataStart = 0;
    UINT64 DataEnd = 0;
    LONGLONG Duration = 0;
    LONGLONG FrameDuration = 0;
    LONGLONG NextTime = 0;
    SIZE_T Next = 0;
    UINT32 EncoderDelay = 0;
    UINT32 EncoderPadding = 0;
    BOOLEAN CleanPoint = TRUE;
};

struct SsAdtsHeader
{
    UINT32 ObjectType;
    UINT32 RateIndex;
    UINT32 Channels;
    UINT32 Size;
};

static
BOOLEAN
SsReadAdtsHeader(
    _In_reads_bytes_(7) const UINT8* Data,
    _Out_ SsAdtsHeader* Header)
{
    if (Data[0] != 0xFF || (Data[1] & 0xF6) != 0xF0)
        return FALSE;

    Header->ObjectType = (Data[2] >> 6) + 1;
    Header->RateIndex = (Data[2] >> 2) & 0xF;
    Header->Channels = ((Data[2] & 1) << 2) | (Data[3] >> 6);
    Header->Size = ((UINT32)(Data[3] & 3) << 11) | ((UINT32)Data[4] << 3) | (Data[5] >> 5);
    return Header->Size >= 7 && RxAacSampleRate(Header->RateIndex) != 0;
}

/* AAC in ADTS frames */
class SsAdtsDemuxer final : public SsDemuxer
{
public:
    explicit
    SsAdtsDemuxer(
        _In_ IMFByteStream* Stream) : Input(Stream)
    {
    }

    HRESULT
    Open(VOID)
    {
        SsBlockReader Reader(&Input);
        SsAdtsHeader Following;
        const UINT8* Data;
        UINT64 RateBytes = 0;
        UINT64 Offset;
        UINT64 End = Input.GetSize();
        SIZE_T RateFrames = 0;

        DataStart = SsId3Size(Reader, 0);
        Offset = DataStart;

        Data = Reader.Peek(Offset, 7);
        if (Data == nullptr || !SsReadAdtsHeader(Data, &First))
            return MF_E_INVALID_FILE_FORMAT;
        Data = Reader.Peek(Offset + First.Size, 7);
        if (Offset + First.Size != End && (Data == nullptr || !SsReadAdtsHeader(Data, &Following)))
            return MF_E_INVALID_FILE_FORMAT;

        while (Offset + 7 <= End)
        {
            Data = Reader.Peek(Offset, 7);
            if (Data == nullptr || !SsReadAdtsHeader(Data, &Following) || Offset + Following.Size > End)
                break;
            Frames.push_back({ Offset, Following.Size });
            if (Offset + Following.Size - DataStart <= SS_ADTS_RATE_BYTES)
            {
                RateBytes += Following.Size;
                RateFrames++;
            }
            Offset += Following.Size;
        }

        SampleRate = RxAacSampleRate(First.RateIndex);
        FrameDuration = 1024LL * 10000000 / SampleRate;
        Bitrate = (UINT32)(RateBytes * 8 * SampleRate / (RateFrames * 1024));
        if (Bitrate == 0)
            return MF_E_INVALID_FILE_FORMAT;
        return CreateType();
    }

    HRESULT
    CreatePresentationDescriptor(
        _COM_Outptr_ IMFPresentationDescriptor** Result) override
    {
        RxComPtr<IMFStreamDescriptor> Descriptor;
        RxComPtr<IMFPresentationDescriptor> Presentation;
        IMFStreamDescriptor* List;
        HRESULT hr;

        *Result = nullptr;
        hr = SsCreateStreamDescriptor(1, Type.Get(), FALSE, Descriptor.Put());
        if (FAILED(hr))
            return hr;

        List = Descriptor.Get();
        hr = MFCreatePresentationDescriptor(1, &List, Presentation.Put());
        if (FAILED(hr))
            return hr;
        Presentation->SelectStream(0);
        Presentation->SetUINT32(MF_PD_AUDIO_ENCODING_BITRATE, Bitrate);
        Presentation->SetUINT64(MF_PD_DURATION, Input.GetSize() * 10000000 / (Bitrate / 8));
        Presentation->SetString(MF_PD_MIME_TYPE, L"audio/vnd.dlna.adts");
        Presentation->SetUINT64(MF_PD_TOTAL_FILE_SIZE, Input.GetSize());

        *Result = Presentation.Copy();
        return S_OK;
    }

    HRESULT
    Seek(
        _In_ LONGLONG Time) override
    {
        UINT64 Target;

        /* The byte position the average rate puts the time at, then the next frame */
        Next = 0;
        NextTime = (Time > 0) ? Time : 0;
        Target = DataStart + (UINT64)NextTime * Bitrate / 8 / 10000000;
        while (Next < Frames.size() && Frames[Next].Offset < Target)
            Next++;
        return S_OK;
    }

    HRESULT
    ReadSample(
        _In_ DWORD Stream,
        _COM_Outptr_ IMFSample** Result) override
    {
        RxComPtr<IMFSample> Sample;
        SIZE_T Taken;

        UNREFERENCED_PARAMETER(Stream);

        *Result = nullptr;
        Taken = SsGatherFrames(&Input, Frames, Next, SS_ADTS_SAMPLE_BYTES, Sample.Put());
        if (Taken == 0)
            return MF_E_END_OF_STREAM;

        Sample->SetSampleTime(NextTime);
        Sample->SetSampleDuration(FrameDuration * (LONGLONG)Taken);
        Next += Taken;
        NextTime += FrameDuration * (LONGLONG)Taken;

        *Result = Sample.Copy();
        return S_OK;
    }

    SsRateTraits
    GetRateTraits(VOID) override
    {
        return { TRUE, TRUE };
    }

private:
    HRESULT
    CreateType(VOID)
    {
        UINT8 UserData[14] = {};
        HRESULT hr;

        hr = MFCreateMediaType(Type.Put());
        if (FAILED(hr))
            return hr;

        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, First.Channels);
        Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, SampleRate);
        Type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Bitrate / 8);
        Type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
        Type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1);
        Type->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0xFE);

        /* HEAACWAVEINFO tail naming ADTS, then the AudioSpecificConfig the header implies */
        UserData[0] = 1;
        UserData[2] = 0xFE;
        UserData[12] = (UINT8)((First.ObjectType << 3) | (First.RateIndex >> 1));
        UserData[13] = (UINT8)(((First.RateIndex & 1) << 7) | (First.Channels << 3));
        return Type->SetBlob(MF_MT_USER_DATA, UserData, sizeof(UserData));
    }

    SsByteStreamInput Input;
    RxComPtr<IMFMediaType> Type;
    std::vector<SsAudioFrame> Frames;
    SsAdtsHeader First = {};
    UINT64 DataStart = 0;
    UINT32 SampleRate = 0;
    UINT32 Bitrate = 0;
    LONGLONG FrameDuration = 0;
    LONGLONG NextTime = 0;
    SIZE_T Next = 0;
};

template <typename Reader>
static
HRESULT
SsOpenReader(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    std::unique_ptr<Reader> Result(new (std::nothrow) Reader(Stream));
    HRESULT hr;

    if (!Result)
        return E_OUTOFMEMORY;
    hr = Result->Open();
    if (FAILED(hr))
        return hr;

    Demuxer = std::move(Result);
    return S_OK;
}

HRESULT
SsOpenWaveDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    return SsOpenReader<SsWaveDemuxer>(Stream, Demuxer);
}

HRESULT
SsOpenMp3Demuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    return SsOpenReader<SsMp3Demuxer>(Stream, Demuxer);
}

HRESULT
SsOpenAdtsDemuxer(
    _In_ IMFByteStream* Stream,
    _Out_ std::unique_ptr<SsDemuxer>& Demuxer)
{
    return SsOpenReader<SsAdtsDemuxer>(Stream, Demuxer);
}
