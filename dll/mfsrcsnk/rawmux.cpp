/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WAVE, MP3 and ADTS writers for the archive sinks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"
#include "codecconfig.hpp"

#define SS_WAVE_JUNK_SIZE 28

/* The ID3 tag the MP3 sink leads with has a fixed size, so its fields can be filled in at the end */
#define SS_ID3_TAG_SIZE 431

static
HRESULT
SsWriteBytes(
    _In_ IMFByteStream* Output,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ ULONG Size)
{
    ULONG Written = 0;
    HRESULT hr;

    hr = Output->Write(static_cast<const BYTE*>(Data), Size, &Written);
    if (SUCCEEDED(hr) && Written != Size)
        hr = E_FAIL;
    return hr;
}

/* Calls Write with the sample's bytes, after Prefix when there is one */
static
HRESULT
SsWriteSampleBytes(
    _In_ IMFByteStream* Output,
    _In_ IMFSample* Sample,
    _Out_opt_ DWORD* Length)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    BYTE* Data;
    DWORD Size = 0;
    HRESULT hr;

    if (Length != nullptr)
        *Length = 0;
    hr = Sample->ConvertToContiguousBuffer(Buffer.Put());
    if (FAILED(hr))
        return hr;
    hr = Buffer->Lock(&Data, nullptr, &Size);
    if (FAILED(hr))
        return hr;
    hr = SsWriteBytes(Output, Data, Size);
    Buffer->Unlock();
    if (Length != nullptr)
        *Length = Size;
    return hr;
}

static
VOID
SsPutLe32(
    _Out_writes_bytes_(4) UINT8* Data,
    _In_ UINT32 Value)
{
    Data[0] = (UINT8)Value;
    Data[1] = (UINT8)(Value >> 8);
    Data[2] = (UINT8)(Value >> 16);
    Data[3] = (UINT8)(Value >> 24);
}

class SsWaveMuxer final : public SsMuxer
{
public:
    HRESULT
    CheckType(
        _In_ DWORD Stream,
        _In_ IMFMediaType* Type) override
    {
        WAVEFORMATEX* Format = nullptr;
        UINT32 Size = 0;
        GUID Major = GUID_NULL;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Stream);

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || !IsEqualGUID(Major, MFMediaType_Audio))
            return MF_E_INVALIDMEDIATYPE;
        hr = MFCreateWaveFormatExFromMFMediaType(Type, &Format, &Size, MFWaveFormatExConvertFlag_Normal);
        if (FAILED(hr))
            return MF_E_INVALIDMEDIATYPE;
        CoTaskMemFree(Format);
        return S_OK;
    }

    HRESULT
    Begin(
        _In_ IMFByteStream* Target,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_reads_(StreamCount) const DWORD* Identifiers) override
    {
        std::vector<UINT8> Header;
        WAVEFORMATEX* Format = nullptr;
        UINT32 Size = 0;
        QWORD Position = 0;
        HRESULT hr;

        UNREFERENCED_PARAMETER(StreamCount);
        UNREFERENCED_PARAMETER(Identifiers);

        hr = MFCreateWaveFormatExFromMFMediaType(Types[0], &Format, &Size, MFWaveFormatExConvertFlag_Normal);
        if (FAILED(hr))
            return hr;

        /* JUNK holds the room a ds64 chunk needs should the file outgrow RIFF */
        Header.resize(12 + 8 + SS_WAVE_JUNK_SIZE + 8 + Size + 8);
        memcpy(Header.data(), "RIFF", 4);
        memcpy(Header.data() + 8, "WAVE", 4);
        memcpy(Header.data() + 12, "JUNK", 4);
        SsPutLe32(Header.data() + 16, SS_WAVE_JUNK_SIZE);
        memcpy(Header.data() + 20 + SS_WAVE_JUNK_SIZE, "fmt ", 4);
        SsPutLe32(Header.data() + 24 + SS_WAVE_JUNK_SIZE, Size);
        memcpy(Header.data() + 28 + SS_WAVE_JUNK_SIZE, Format, Size);
        memcpy(Header.data() + 28 + SS_WAVE_JUNK_SIZE + Size, "data", 4);
        CoTaskMemFree(Format);

        Output = Target;
        Target->GetCurrentPosition(&Position);
        Start = Position;
        DataSizeOffset = Start + Header.size() - 4;
        return SsWriteBytes(Target, Header.data(), (ULONG)Header.size());
    }

    HRESULT
    WriteSample(
        _In_ DWORD Stream,
        _In_ IMFSample* Sample) override
    {
        DWORD Length;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Stream);

        hr = SsWriteSampleBytes(Output.Get(), Sample, &Length);
        DataSize += Length;
        return hr;
    }

    HRESULT
    Finish(VOID) override
    {
        UINT8 Value[4];
        QWORD End = DataSizeOffset + 4 + DataSize;
        HRESULT hr;

        /* Chunks are padded to even sizes */
        if (DataSize & 1)
        {
            UINT8 Pad = 0;

            hr = SsWriteBytes(Output.Get(), &Pad, 1);
            if (FAILED(hr))
                return hr;
            End++;
        }

        SsPutLe32(Value, (UINT32)(End - Start - 8));
        hr = Output->SetCurrentPosition(Start + 4);
        if (SUCCEEDED(hr))
            hr = SsWriteBytes(Output.Get(), Value, 4);
        SsPutLe32(Value, (UINT32)DataSize);
        if (SUCCEEDED(hr))
            hr = Output->SetCurrentPosition(DataSizeOffset);
        if (SUCCEEDED(hr))
            hr = SsWriteBytes(Output.Get(), Value, 4);
        if (SUCCEEDED(hr))
            hr = Output->SetCurrentPosition(End);
        if (SUCCEEDED(hr))
            hr = Output->Flush();
        return hr;
    }

private:
    RxComPtr<IMFByteStream> Output;
    QWORD Start = 0;
    QWORD DataSizeOffset = 0;
    QWORD DataSize = 0;
};

/* MP3 frames are written as they come; ADTS adds a header to raw AAC frames */
class SsRawMuxer final : public SsMuxer
{
public:
    explicit
    SsRawMuxer(
        _In_ SsContainer Container) : Container(Container)
    {
    }

    HRESULT
    CheckType(
        _In_ DWORD Stream,
        _In_ IMFMediaType* Type) override
    {
        GUID Major = GUID_NULL;
        GUID Subtype = GUID_NULL;

        UNREFERENCED_PARAMETER(Stream);

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) ||
            !IsEqualGUID(Major, MFMediaType_Audio))
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        if (Container == SsContainer::Mp3)
            return IsEqualGUID(Subtype, MFAudioFormat_MP3) ? S_OK : MF_E_INVALIDMEDIATYPE;
        return IsEqualGUID(Subtype, MFAudioFormat_AAC) ? S_OK : MF_E_INVALIDMEDIATYPE;
    }

    DWORD
    GetCharacteristics(VOID) override
    {
        if (Container == SsContainer::Mp3)
            return MEDIASINK_FIXED_STREAMS | MEDIASINK_RATELESS | MEDIASINK_CLOCK_REQUIRED;
        return MEDIASINK_FIXED_STREAMS | MEDIASINK_RATELESS;
    }

    BOOLEAN
    AnswersAfterShutdown(VOID) override
    {
        return Container == SsContainer::Mp3;
    }

    HRESULT
    GetPreferredType(
        _COM_Outptr_result_maybenull_ IMFMediaType** Type) override
    {
        RxComPtr<IMFMediaType> Partial;
        HRESULT hr;

        *Type = nullptr;
        if (Container != SsContainer::Mp3)
            return S_FALSE;

        hr = MFCreateMediaType(Partial.Put());
        if (FAILED(hr))
            return hr;
        Partial->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Partial->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
        *Type = Partial.Copy();
        return S_OK;
    }

    HRESULT
    Begin(
        _In_ IMFByteStream* Target,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_reads_(StreamCount) const DWORD* Identifiers) override
    {
        UINT8 UserData[64];
        UINT32 UserSize = 0;
        UINT32 PayloadType = 0;
        UINT32 Rate = 0;
        UINT32 Channels = 0;
        RxAacConfig Aac;

        UNREFERENCED_PARAMETER(StreamCount);
        UNREFERENCED_PARAMETER(Identifiers);

        Output = Target;
        if (Container == SsContainer::Mp3)
        {
            QWORD Position = 0;

            SampleRate = MFGetAttributeUINT32(Types[0], MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
            Delay = MFGetAttributeUINT32(Types[0], MF_SD_AUDIO_ENCODER_DELAY, 0);
            Padding = MFGetAttributeUINT32(Types[0], MF_SD_AUDIO_ENCODER_PADDING, 0);
            Target->GetCurrentPosition(&Position);
            TagStart = Position;
            return WriteTag(0);
        }

        Types[0]->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &PayloadType);
        AddHeaders = (PayloadType == 0);
        Types[0]->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &Rate);
        Types[0]->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Channels);

        /* The AudioSpecificConfig follows 12 bytes of HEAACWAVEINFO */
        ObjectType = 2;
        if (SUCCEEDED(Types[0]->GetBlob(MF_MT_USER_DATA, UserData, sizeof(UserData), &UserSize)) && UserSize > 12 &&
            RxReadAacConfig(UserData + 12, UserSize - 12, &Aac))
        {
            ObjectType = Aac.ObjectType;
            Rate = Aac.SampleRate ? Aac.SampleRate : Rate;
            Channels = Aac.Channels ? Aac.Channels : Channels;
        }
        RateIndex = RxAacSampleRateIndex(Rate);
        ChannelConfig = Channels;
        if (AddHeaders && (RateIndex == 15 || ObjectType == 0 || ObjectType > 4))
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }

    HRESULT
    WriteSample(
        _In_ DWORD Stream,
        _In_ IMFSample* Sample) override
    {
        RxComPtr<IMFMediaBuffer> Buffer;
        UINT8 Header[7];
        DWORD Size = 0;
        UINT32 Length;
        BYTE* Data;
        HRESULT hr;

        UNREFERENCED_PARAMETER(Stream);

        /* Gapless length counts samples, which the frame durations give */
        if (Container == SsContainer::Mp3)
        {
            LONGLONG Duration = 0;

            if (SUCCEEDED(Sample->GetSampleDuration(&Duration)) && Duration > 0)
                Samples += (UINT64)Duration * SampleRate / 10000000;
        }

        if (!AddHeaders)
            return SsWriteSampleBytes(Output.Get(), Sample, nullptr);

        hr = Sample->ConvertToContiguousBuffer(Buffer.Put());
        if (FAILED(hr))
            return hr;
        hr = Buffer->Lock(&Data, nullptr, &Size);
        if (FAILED(hr))
            return hr;

        /* MPEG-4, no CRC, one raw data block and a zero buffer fullness */
        Length = Size + 7;
        Header[0] = 0xFF;
        Header[1] = 0xF1;
        Header[2] = (UINT8)(((ObjectType - 1) << 6) | (RateIndex << 2) | (ChannelConfig >> 2));
        Header[3] = (UINT8)(((ChannelConfig & 3) << 6) | (Length >> 11));
        Header[4] = (UINT8)(Length >> 3);
        Header[5] = (UINT8)((Length & 7) << 5);
        Header[6] = 0;

        hr = SsWriteBytes(Output.Get(), Header, sizeof(Header));
        if (SUCCEEDED(hr))
            hr = SsWriteBytes(Output.Get(), Data, Size);
        Buffer->Unlock();
        return hr;
    }

    HRESULT
    Finish(VOID) override
    {
        QWORD End = 0;
        HRESULT hr;

        /* The gapless fields are known once every frame has been counted */
        if (Container == SsContainer::Mp3 && (Delay != 0 || Padding != 0))
        {
            hr = Output->GetCurrentPosition(&End);
            if (SUCCEEDED(hr))
                hr = Output->SetCurrentPosition(TagStart);
            if (SUCCEEDED(hr))
                hr = WriteTag(Samples > Delay + Padding ? Samples - Delay - Padding : 0);
            if (SUCCEEDED(hr))
                hr = Output->SetCurrentPosition(End);
            if (FAILED(hr))
                return hr;
        }

        return Output->Flush();
    }

private:
    /* ID3v2.3 with the codec name and an iTunSMPB comment carrying the gapless fields */
    HRESULT
    WriteTag(
        _In_ UINT64 Length)
    {
        static const UINT8 Header[6] = { 'I', 'D', '3', 3, 0, 0 };
        static const UINT8 Codec[] = { 0x01, 0xFF, 0xFE, 'M', 0, 'P', 0, 'G', 0, '/', 0, '3', 0, 0, 0 };
        UINT8 Tag[SS_ID3_TAG_SIZE] = {};
        CHAR Text[160];
        UINT32 Body = SS_ID3_TAG_SIZE - 10;
        UINT32 Comment;
        SIZE_T Offset;
        int TextSize;

        TextSize = sprintf_s(Text, " 00000000 %08X %08X %016llX 00000000 00000000 00000000 00000000 00000000 "
                             "00000000 00000000 00000000", Delay, Padding, Length);
        Comment = 1 + 3 + 9 + (UINT32)TextSize + 1;

        memcpy(Tag, Header, sizeof(Header));
        Tag[6] = (UINT8)((Body >> 21) & 0x7F);
        Tag[7] = (UINT8)((Body >> 14) & 0x7F);
        Tag[8] = (UINT8)((Body >> 7) & 0x7F);
        Tag[9] = (UINT8)(Body & 0x7F);
        Offset = 10;

        memcpy(Tag + Offset, "TFLT", 4);
        Tag[Offset + 7] = sizeof(Codec);
        memcpy(Tag + Offset + 10, Codec, sizeof(Codec));
        Offset += 10 + sizeof(Codec);

        memcpy(Tag + Offset, "COMM", 4);
        Tag[Offset + 6] = (UINT8)(Comment >> 8);
        Tag[Offset + 7] = (UINT8)Comment;
        memcpy(Tag + Offset + 11, "eng", 3);
        memcpy(Tag + Offset + 14, "iTunSMPB", 9);
        memcpy(Tag + Offset + 23, Text, TextSize);

        return SsWriteBytes(Output.Get(), Tag, sizeof(Tag));
    }

    SsContainer Container;
    RxComPtr<IMFByteStream> Output;
    QWORD TagStart = 0;
    UINT32 Delay = 0;
    UINT32 Padding = 0;
    UINT32 SampleRate = 0;
    UINT64 Samples = 0;
    BOOLEAN AddHeaders = FALSE;
    UINT32 ObjectType = 2;
    UINT32 RateIndex = 0;
    UINT32 ChannelConfig = 0;
};

std::unique_ptr<SsMuxer>
SsCreateWaveMuxer(VOID)
{
    return std::unique_ptr<SsMuxer>(new (std::nothrow) SsWaveMuxer());
}

std::unique_ptr<SsMuxer>
SsCreateRawMuxer(
    _In_ SsContainer Container)
{
    return std::unique_ptr<SsMuxer>(new (std::nothrow) SsRawMuxer(Container));
}
