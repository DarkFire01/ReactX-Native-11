/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source reader decoding, conversion, seeking and async mode
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <propvarutil.h>
#include <stdio.h>

#define FIRST_VIDEO MF_SOURCE_READER_FIRST_VIDEO_STREAM
#define FIRST_AUDIO MF_SOURCE_READER_FIRST_AUDIO_STREAM

static
std::string
ReaderFlagNames(
    _In_ DWORD Flags)
{
    static const struct
    {
        DWORD Flag;
        PCSTR Name;
    } Names[] =
    {
        { MF_SOURCE_READERF_ERROR, "ERROR" },
        { MF_SOURCE_READERF_ENDOFSTREAM, "ENDOFSTREAM" },
        { MF_SOURCE_READERF_NEWSTREAM, "NEWSTREAM" },
        { MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED, "NATIVETYPECHANGED" },
        { MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED, "CURRENTTYPECHANGED" },
        { MF_SOURCE_READERF_STREAMTICK, "STREAMTICK" },
        { MF_SOURCE_READERF_ALLEFFECTSREMOVED, "ALLEFFECTSREMOVED" },
    };
    std::string Text;
    SIZE_T Index;

    for (Index = 0; Index < _countof(Names); Index++)
    {
        if (Flags & Names[Index].Flag)
        {
            if (!Text.empty())
                Text += "|";
            Text += Names[Index].Name;
        }
    }

    return Text.empty() ? "0" : Text;
}

/* Names the transforms the reader put on a stream */
static
VOID
ReaderDumpTransforms(
    _In_z_ PCSTR Prefix,
    _In_ IMFSourceReader* Reader,
    _In_ DWORD Stream)
{
    ComPtr<IMFSourceReaderEx> Extended;
    ComPtr<IMFTransform> Transform;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IPersist> Persist;
    GUID Category;
    CLSID Clsid;
    DWORD Index;
    HRESULT hr;

    if (FAILED(Reader->QueryInterface(IID_PPV_ARGS(&Extended))))
    {
        CheckPrint("%s no IMFSourceReaderEx", Prefix);
        return;
    }

    for (Index = 0;; Index++)
    {
        Transform.Reset();
        hr = Extended->GetTransformForStream(Stream, Index, &Category, &Transform);
        if (FAILED(hr))
        {
            CheckPrint("%s transform %lu: %s", Prefix, Index, CheckHrName(hr).c_str());
            break;
        }

        Clsid = GUID_NULL;
        if (SUCCEEDED(Transform.As(&Persist)))
            Persist->GetClassID(&Clsid);
        Persist.Reset();
        CheckPrint("%s transform %lu: %s %s", Prefix, Index, CheckGuidName(Category).c_str(),
                   CheckGuidName(Clsid).c_str());
    }
}

/* Bytes of a decoded frame that are picture: the luma rows of NV12, all rows of RGB, everything for audio */
static
DWORD
ReaderVisibleBytes(
    _In_ IMFSourceReader* Reader,
    _In_ DWORD Stream)
{
    ComPtr<IMFMediaType> Type;
    MFVideoArea Aperture;
    UINT32 Width = 0;
    UINT32 Height = 0;
    GUID Subtype = GUID_NULL;

    if (FAILED(Reader->GetCurrentMediaType(Stream, &Type)) ||
        FAILED(MFGetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, &Width, &Height)))
    {
        return 0;
    }
    if (SUCCEEDED(Type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&Aperture),
                                sizeof(Aperture), nullptr)))
    {
        Height = Aperture.Area.cy;
    }

    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (IsEqualGUID(Subtype, MFVideoFormat_RGB32) || IsEqualGUID(Subtype, MFVideoFormat_ARGB32))
        return Width * 4 * Height;
    if (IsEqualGUID(Subtype, MFVideoFormat_NV12))
        return Width * Height;
    return 0;
}

/* Reads up to Limit samples from Stream and prints a summary that two runs can compare */
static
VOID
ReaderReadStream(
    _In_z_ PCSTR Prefix,
    _In_ IMFSourceReader* Reader,
    _In_ DWORD Stream,
    _In_ UINT Limit,
    _In_ UINT Detail)
{
    ComPtr<IMFSample> Sample;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Surface;
    DWORD Actual;
    DWORD Flags;
    DWORD Length;
    DWORD BufferCount;
    LONGLONG Time;
    LONGLONG Duration;
    LONGLONG Last = -1;
    UINT32 Clean;
    UINT32 Crc;
    UINT Count = 0;
    UINT Index;
    HRESULT hr;

    for (Index = 0; Index < Limit; Index++)
    {
        Sample.Reset();
        hr = Reader->ReadSample(Stream, 0, &Actual, &Flags, &Time, &Sample);
        if (FAILED(hr))
        {
            CheckPrint("%s read %u: %s", Prefix, Index, CheckHrName(hr).c_str());
            break;
        }

        if (Sample != nullptr)
        {
            Count++;
            Duration = -1;
            Sample->GetSampleDuration(&Duration);
            Clean = MFGetAttributeUINT32(Sample.Get(), MFSampleExtension_CleanPoint, 2);
            BufferCount = 0;
            Sample->GetBufferCount(&BufferCount);
            Buffer.Reset();
            Surface.Reset();
            Sample->GetBufferByIndex(0, &Buffer);
            if (Buffer != nullptr)
                Buffer.As(&Surface);
            Last = Time;
        }

        if (Index < Detail || Sample == nullptr || Flags != 0)
        {
            if (Sample != nullptr)
            {
                Crc = CheckSampleCrcPrefix(Sample.Get(), ReaderVisibleBytes(Reader, Actual), &Length);
                CheckPrint("%s read %u: stream %lu flags %s time %lld duration %lld clean %u buffers %lu%s len %lu "
                           "crc %08X", Prefix, Index, Actual, ReaderFlagNames(Flags).c_str(), Time, Duration, Clean,
                           BufferCount, Surface != nullptr ? " dxgi" : "", Length, Crc);
            }
            else
            {
                CheckPrint("%s read %u: stream %lu flags %s time %lld no sample", Prefix, Index, Actual,
                           ReaderFlagNames(Flags).c_str(), Time);
            }
        }

        if (Flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))
            break;
    }

    CheckPrint("%s samples %u last %lld", Prefix, Count, Last);
}

static
VOID
ReaderDumpTypes(
    _In_z_ PCSTR Prefix,
    _In_ IMFSourceReader* Reader)
{
    ComPtr<IMFMediaType> Type;
    CHAR Line[96];
    BOOL Selected;
    DWORD Stream;
    DWORD Index;
    HRESULT hr;

    for (Stream = 0;; Stream++)
    {
        hr = Reader->GetStreamSelection(Stream, &Selected);
        if (FAILED(hr))
        {
            CheckPrint("%s selection %lu: %s", Prefix, Stream, CheckHrName(hr).c_str());
            break;
        }
        CheckPrint("%s stream %lu selected %d", Prefix, Stream, Selected);

        for (Index = 0;; Index++)
        {
            Type.Reset();
            hr = Reader->GetNativeMediaType(Stream, Index, &Type);
            if (FAILED(hr))
            {
                CheckPrint("%s stream %lu native %lu: %s", Prefix, Stream, Index, CheckHrName(hr).c_str());
                break;
            }
            sprintf_s(Line, "%s stream %lu native %lu", Prefix, Stream, Index);
            CheckDumpMediaType(Line, Type.Get());
        }

        Type.Reset();
        hr = Reader->GetCurrentMediaType(Stream, &Type);
        sprintf_s(Line, "%s stream %lu current", Prefix, Stream);
        if (SUCCEEDED(hr))
            CheckDumpMediaType(Line, Type.Get());
        else
            CheckPrint("%s: %s", Line, CheckHrName(hr).c_str());
    }
}

static
VOID
ReaderPresentationAttribute(
    _In_z_ PCSTR Prefix,
    _In_ IMFSourceReader* Reader,
    _In_ DWORD Stream,
    _In_ REFGUID Key)
{
    PROPVARIANT Value;
    HRESULT hr;

    PropVariantInit(&Value);
    hr = Reader->GetPresentationAttribute(Stream, Key, &Value);
    if (FAILED(hr))
    {
        CheckPrint("%s %08lX %s: %s", Prefix, Stream, CheckGuidName(Key).c_str(), CheckHrName(hr).c_str());
        return;
    }

    if (Value.vt == VT_UI8)
        CheckPrint("%s %08lX %s = %llu", Prefix, Stream, CheckGuidName(Key).c_str(), Value.uhVal.QuadPart);
    else if (Value.vt == VT_UI4)
        CheckPrint("%s %08lX %s = %lu", Prefix, Stream, CheckGuidName(Key).c_str(), Value.ulVal);
    else if (Value.vt == VT_LPWSTR)
        CheckPrint("%s %08lX %s = %ls", Prefix, Stream, CheckGuidName(Key).c_str(), Value.pwszVal);
    else
        CheckPrint("%s %08lX %s = vt%u", Prefix, Stream, CheckGuidName(Key).c_str(), Value.vt);
    PropVariantClear(&Value);
}

static
HRESULT
ReaderOpen(
    _In_ const std::wstring& Path,
    _In_opt_ IMFAttributes* Attributes,
    _Out_ ComPtr<IMFSourceReader>& Reader)
{
    return MFCreateSourceReaderFromURL(Path.c_str(), Attributes, &Reader);
}

static
HRESULT
ReaderSetType(
    _In_z_ PCSTR Prefix,
    _In_ IMFSourceReader* Reader,
    _In_ DWORD Stream,
    _In_ REFGUID Major,
    _In_ REFGUID Subtype)
{
    ComPtr<IMFMediaType> Type;
    CHAR Line[96];
    HRESULT hr;

    MFCreateMediaType(&Type);
    Type->SetGUID(MF_MT_MAJOR_TYPE, Major);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    hr = Reader->SetCurrentMediaType(Stream, nullptr, Type.Get());
    CheckPrint("%s set %s: %s", Prefix, CheckGuidName(Subtype).c_str(), CheckHrName(hr).c_str());
    if (FAILED(hr))
        return hr;

    Type.Reset();
    if (SUCCEEDED(Reader->GetCurrentMediaType(Stream, &Type)))
    {
        sprintf_s(Line, "%s current", Prefix);
        CheckDumpMediaType(Line, Type.Get());
    }
    return hr;
}

/* The basics: streams, native types, presentation attributes and compressed samples */
static
VOID
ReaderNative(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSourceReader> Reader;

    if (!CheckResult("[reader] native open", ReaderOpen(Context.Clips.AvcAac, nullptr, Reader)))
        return;

    ReaderDumpTypes("[reader] native", Reader.Get());
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), MF_SOURCE_READER_MEDIASOURCE,
                                MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), MF_SOURCE_READER_MEDIASOURCE, MF_PD_MIME_TYPE);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), MF_SOURCE_READER_MEDIASOURCE,
                                MF_PD_TOTAL_FILE_SIZE);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), 0, MF_SD_LANGUAGE);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), 1, MF_SD_STREAM_NAME);
    ReaderPresentationAttribute("[reader] native attr", Reader.Get(), 7, MF_SD_LANGUAGE);
    ReaderDumpTransforms("[reader] native video", Reader.Get(), FIRST_VIDEO);

    ReaderReadStream("[reader] native video", Reader.Get(), FIRST_VIDEO, 1000, 3);
    ReaderReadStream("[reader] native video again", Reader.Get(), FIRST_VIDEO, 3, 3);
    ReaderReadStream("[reader] native audio", Reader.Get(), FIRST_AUDIO, 1000, 3);
}

/* Decoding to NV12 and PCM, read interleaved through ANY_STREAM */
static
VOID
ReaderDecode(
    _Inout_ CheckContext& Context,
    _In_z_ PCSTR Prefix,
    _In_ BOOLEAN UseManager,
    _In_ REFGUID VideoSubtype,
    _In_ UINT32 Processing)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFSample> Sample;
    CHAR Line[96];
    DWORD Actual;
    DWORD Flags;
    LONGLONG Time;
    std::vector<std::string> Lines[2];
    CHAR Text[160];
    UINT Counts[2] = {};
    UINT EndCount = 0;
    UINT Index;
    UINT32 Crc;
    DWORD Length;
    HRESULT hr;

    if (UseManager && Context.Manager == nullptr)
    {
        CheckPrint("%s skipped, no device manager", Prefix);
        return;
    }

    MFCreateAttributes(&Attributes, 4);
    if (UseManager)
        Attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, Context.Manager.Get());
    if (Processing == 1)
        Attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    else if (Processing == 2)
        Attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);

    sprintf_s(Line, "%s open", Prefix);
    if (!CheckResult(Line, ReaderOpen(Context.Clips.AvcAac, Attributes.Get(), Reader)))
        return;

    sprintf_s(Line, "%s video", Prefix);
    if (FAILED(ReaderSetType(Line, Reader.Get(), FIRST_VIDEO, MFMediaType_Video, VideoSubtype)))
        return;
    sprintf_s(Line, "%s audio", Prefix);
    if (FAILED(ReaderSetType(Line, Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_PCM)))
        return;
    sprintf_s(Line, "%s video", Prefix);
    ReaderDumpTransforms(Line, Reader.Get(), FIRST_VIDEO);
    sprintf_s(Line, "%s audio", Prefix);
    ReaderDumpTransforms(Line, Reader.Get(), FIRST_AUDIO);

    for (Index = 0; Index < 2000 && EndCount < 2; Index++)
    {
        Sample.Reset();
        hr = Reader->ReadSample(MF_SOURCE_READER_ANY_STREAM, 0, &Actual, &Flags, &Time, &Sample);
        if (FAILED(hr))
        {
            CheckPrint("%s read: %s", Prefix, CheckHrName(hr).c_str());
            break;
        }
        if (Actual < 2 && Sample != nullptr)
        {
            /* The first two of each stream, and every flagged read */
            if (Counts[Actual] < 2)
            {
                Crc = CheckSampleCrcPrefix(Sample.Get(), ReaderVisibleBytes(Reader.Get(), Actual), &Length);
                sprintf_s(Text, "%s stream %lu sample %u time %lld flags %s len %lu crc %08X", Prefix, Actual,
                          Counts[Actual], Time, ReaderFlagNames(Flags).c_str(), Length, Crc);
                Lines[Actual].push_back(Text);
            }
            Counts[Actual]++;
        }
        if (Flags != 0 && Counts[Actual < 2 ? Actual : 0] > 2)
        {
            sprintf_s(Text, "%s stream %lu flags %s time %lld", Prefix, Actual, ReaderFlagNames(Flags).c_str(), Time);
            Lines[Actual < 2 ? Actual : 0].push_back(Text);
        }
        if (Flags & MF_SOURCE_READERF_ENDOFSTREAM)
            EndCount++;
        if (Flags & MF_SOURCE_READERF_ERROR)
            break;
    }

    /* Streams interleave in whatever order their decoders finish, so each one prints on its own */
    for (const std::vector<std::string>& Stream : Lines)
    {
        for (const std::string& Entry : Stream)
            CheckPrint("%s", Entry.c_str());
    }
    CheckPrint("%s counts audio %u video %u", Prefix, Counts[0], Counts[1]);
}

static
VOID
ReaderConversions(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFMediaType> Type;

    /* RGB32 needs the video processor, which is off by default */
    if (CheckResult("[reader] rgb plain open", ReaderOpen(Context.Clips.AvcAac, nullptr, Reader)))
        ReaderSetType("[reader] rgb plain", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_RGB32);
    Reader.Reset();

    /* Audio conversions are always on unless disabled */
    if (CheckResult("[reader] float open", ReaderOpen(Context.Clips.AvcAac, nullptr, Reader)))
    {
        ReaderSetType("[reader] float", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_Float);
        ReaderDumpTransforms("[reader] float", Reader.Get(), FIRST_AUDIO);
        ReaderReadStream("[reader] float", Reader.Get(), FIRST_AUDIO, 3, 3);

        MFCreateMediaType(&Type);
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        Type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        Type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
        Type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
        Type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        CheckResult("[reader] pcm44 mono set", Reader->SetCurrentMediaType(FIRST_AUDIO, nullptr, Type.Get()));
        Type.Reset();
        if (SUCCEEDED(Reader->GetCurrentMediaType(FIRST_AUDIO, &Type)))
            CheckDumpMediaType("[reader] pcm44 mono current", Type.Get());
        ReaderDumpTransforms("[reader] pcm44 mono", Reader.Get(), FIRST_AUDIO);
        ReaderReadStream("[reader] pcm44 mono", Reader.Get(), FIRST_AUDIO, 3, 3);
    }
    Reader.Reset();

    MFCreateAttributes(&Attributes, 1);
    Attributes->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, TRUE);
    if (CheckResult("[reader] noconv open", ReaderOpen(Context.Clips.AvcAac, Attributes.Get(), Reader)))
        ReaderSetType("[reader] noconv", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_Float);
    Reader.Reset();

    /* Advanced processing also resizes */
    Attributes.Reset();
    MFCreateAttributes(&Attributes, 1);
    Attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (CheckResult("[reader] resize open", ReaderOpen(Context.Clips.AvcAac, Attributes.Get(), Reader)))
    {
        MFCreateMediaType(&Type);
        Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, 320, 180);
        CheckResult("[reader] resize set", Reader->SetCurrentMediaType(FIRST_VIDEO, nullptr, Type.Get()));
        Type.Reset();
        if (SUCCEEDED(Reader->GetCurrentMediaType(FIRST_VIDEO, &Type)))
            CheckDumpMediaType("[reader] resize current", Type.Get());
        ReaderReadStream("[reader] resize", Reader.Get(), FIRST_VIDEO, 2, 2);
    }
}

static
VOID
ReaderSeekAndSelect(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFSourceReader> EndReader;
    ComPtr<IMFSample> Sample;
    PROPVARIANT Position;
    DWORD Actual;
    DWORD Flags;
    LONGLONG Time;
    HRESULT hr;

    if (!CheckResult("[reader] seek open", ReaderOpen(Context.Clips.AvcAac, nullptr, Reader)))
        return;
    ReaderSetType("[reader] seek video", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
    ReaderSetType("[reader] seek audio", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_PCM);

    ReaderReadStream("[reader] seek before", Reader.Get(), FIRST_VIDEO, 2, 2);

    InitPropVariantFromInt64(10000000, &Position);
    CheckResult("[reader] seek to 1s", Reader->SetCurrentPosition(GUID_NULL, Position));
    ReaderReadStream("[reader] seek after video", Reader.Get(), FIRST_VIDEO, 3, 3);
    ReaderReadStream("[reader] seek after audio", Reader.Get(), FIRST_AUDIO, 2, 2);

    InitPropVariantFromInt64(0, &Position);
    CheckResult("[reader] seek bad format", Reader->SetCurrentPosition(MFMediaType_Video, Position));
    InitPropVariantFromUInt32(5, &Position);
    CheckResult("[reader] seek bad variant", Reader->SetCurrentPosition(GUID_NULL, Position));

    /* Seek near the end on a fresh reader, since a second seek while decoding hangs Windows */
    if (CheckResult("[reader] seek end open", ReaderOpen(Context.Clips.AvcAac, nullptr, EndReader)))
    {
        ReaderSetType("[reader] seek end video", EndReader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
        InitPropVariantFromInt64(19000000, &Position);
        CheckResult("[reader] seek to 1.9s", EndReader->SetCurrentPosition(GUID_NULL, Position));
        ReaderReadStream("[reader] seek end video", EndReader.Get(), FIRST_VIDEO, 100, 1);
        ReaderReadStream("[reader] seek end video again", EndReader.Get(), FIRST_VIDEO, 2, 2);
        EndReader.Reset();
    }

    /* Selection, on a reader that has not seeked yet for the same reason */
    Reader.Reset();
    if (!CheckResult("[reader] select open", ReaderOpen(Context.Clips.AvcAac, nullptr, Reader)))
        return;
    ReaderSetType("[reader] select video", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
    CheckResult("[reader] deselect audio", Reader->SetStreamSelection(FIRST_AUDIO, FALSE));
    Sample.Reset();
    hr = Reader->ReadSample(FIRST_AUDIO, 0, &Actual, &Flags, &Time, &Sample);
    CheckPrint("[reader] read deselected: %s", CheckHrName(hr).c_str());
    CheckResult("[reader] select bad", Reader->SetStreamSelection(9, TRUE));
    CheckResult("[reader] deselect all", Reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE));
    CheckResult("[reader] select video", Reader->SetStreamSelection(FIRST_VIDEO, TRUE));
    InitPropVariantFromInt64(0, &Position);
    CheckResult("[reader] seek to 0", Reader->SetCurrentPosition(GUID_NULL, Position));
    ReaderReadStream("[reader] video only", Reader.Get(), MF_SOURCE_READER_ANY_STREAM, 3, 3);

    Sample.Reset();
    hr = Reader->ReadSample(9, 0, &Actual, &Flags, &Time, &Sample);
    CheckPrint("[reader] read bad stream: %s", CheckHrName(hr).c_str());
    hr = Reader->ReadSample(FIRST_VIDEO, 0, nullptr, &Flags, &Time, &Sample);
    CheckPrint("[reader] read null actual: %s", CheckHrName(hr).c_str());
    Sample.Reset();
    hr = Reader->ReadSample(FIRST_VIDEO, 0, &Actual, nullptr, &Time, &Sample);
    CheckPrint("[reader] read null flags: %s", CheckHrName(hr).c_str());
    Sample.Reset();
    hr = Reader->ReadSample(FIRST_VIDEO, 0, &Actual, &Flags, nullptr, &Sample);
    CheckPrint("[reader] read null time: %s", CheckHrName(hr).c_str());
    Sample.Reset();

    CheckResult("[reader] flush video", Reader->Flush(FIRST_VIDEO));
    ReaderReadStream("[reader] after flush", Reader.Get(), FIRST_VIDEO, 2, 2);
    CheckResult("[reader] flush all", Reader->Flush(MF_SOURCE_READER_ALL_STREAMS));
    CheckResult("[reader] flush bad", Reader->Flush(9));

    /* Reading with nothing selected puts the reader in an error state */
    CheckResult("[reader] deselect all again", Reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE));
    Sample.Reset();
    Actual = 0x55;
    Flags = 0x55;
    hr = Reader->ReadSample(MF_SOURCE_READER_ANY_STREAM, 0, &Actual, &Flags, &Time, &Sample);
    CheckPrint("[reader] read any with none selected: %s actual %lu flags %s", CheckHrName(hr).c_str(), Actual,
               ReaderFlagNames(Flags).c_str());
    CheckResult("[reader] select after error", Reader->SetStreamSelection(FIRST_VIDEO, TRUE));
    CheckResult("[reader] seek after error", Reader->SetCurrentPosition(GUID_NULL, Position));
    CheckResult("[reader] flush after error", Reader->Flush(FIRST_VIDEO));
}

/* Async mode: ReadSample queues, the callback gets the samples */
class ReaderCallback final : public IMFSourceReaderCallback
{
public:
    ReaderCallback()
    {
        Done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Flushed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    ~ReaderCallback()
    {
        CloseHandle(Done);
        CloseHandle(Flushed);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSourceReaderCallback))
        {
            *Object = static_cast<IMFSourceReaderCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    OnReadSample(
        _In_ HRESULT Status,
        _In_ DWORD Stream,
        _In_ DWORD Flags,
        _In_ LONGLONG Time,
        _In_opt_ IMFSample* Sample) override
    {
        if (Sample != nullptr)
            Count++;
        if (Count <= 2 || Sample == nullptr || Flags != 0)
        {
            CheckPrint("[reader] async read: %s stream %lu flags %s time %lld %s", CheckHrName(Status).c_str(),
                       Stream, ReaderFlagNames(Flags).c_str(), Time, Sample != nullptr ? "sample" : "no sample");
        }

        if (FAILED(Status) || (Flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) || Count >= Stop)
        {
            SetEvent(Done);
            return S_OK;
        }

        Reader->ReadSample(Stream, 0, nullptr, nullptr, nullptr, nullptr);
        return S_OK;
    }

    STDMETHODIMP
    OnFlush(
        _In_ DWORD Stream) override
    {
        CheckPrint("[reader] async flush stream %lu", Stream);
        SetEvent(Flushed);
        return S_OK;
    }

    STDMETHODIMP
    OnEvent(
        _In_ DWORD Stream,
        _In_ IMFMediaEvent* Event) override
    {
        MediaEventType Type = MEUnknown;

        Event->GetType(&Type);
        CheckNote("[reader] async event stream %lu %s", Stream, CheckEventName(Type).c_str());
        return S_OK;
    }

    IMFSourceReader* Reader = nullptr;
    HANDLE Done;
    HANDLE Flushed;
    UINT Count = 0;
    UINT Stop = 100000;

private:
    LONG RefCount = 1;
};

static
VOID
ReaderAsync(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFSample> Sample;
    ReaderCallback* Callback;
    DWORD Actual;
    DWORD Flags;
    LONGLONG Time;
    HRESULT hr;

    Callback = new ReaderCallback();
    MFCreateAttributes(&Attributes, 1);
    Attributes->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, Callback);
    if (!CheckResult("[reader] async open", ReaderOpen(Context.Clips.AvcAac, Attributes.Get(), Reader)))
    {
        Callback->Release();
        return;
    }
    Callback->Reader = Reader.Get();

    ReaderSetType("[reader] async video", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);

    hr = Reader->ReadSample(FIRST_VIDEO, 0, &Actual, &Flags, &Time, &Sample);
    CheckPrint("[reader] async read with outputs: %s", CheckHrName(hr).c_str());

    CheckResult("[reader] async read", Reader->ReadSample(FIRST_VIDEO, 0, nullptr, nullptr, nullptr, nullptr));
    CheckPrint("[reader] async wait %lu", WaitForSingleObject(Callback->Done, 20000));
    CheckPrint("[reader] async video samples %u", Callback->Count);

    /* A flush cancels the requests still queued and reports through OnFlush */
    Callback->Count = 0;
    Callback->Stop = 3;
    CheckResult("[reader] async read again", Reader->ReadSample(FIRST_AUDIO, 0, nullptr, nullptr, nullptr, nullptr));
    CheckPrint("[reader] async wait %lu", WaitForSingleObject(Callback->Done, 20000));
    CheckResult("[reader] async flush", Reader->Flush(FIRST_AUDIO));
    CheckPrint("[reader] async flush wait %lu", WaitForSingleObject(Callback->Flushed, 20000));

    Reader.Reset();
    Callback->Release();
}

static
VOID
ReaderOtherInputs(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IMFByteStream> ByteStream;
    ComPtr<IMFMediaSource> Source;
    ComPtr<IUnknown> Object;
    ComPtr<IMFSourceReader> Reader;
    ComPtr<IMFAttributes> Attributes;
    MF_OBJECT_TYPE ObjectType;
    HRESULT hr;

    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                      Context.Clips.AvcAac.c_str(), &ByteStream);
    if (SUCCEEDED(hr))
    {
        hr = MFCreateSourceReaderFromByteStream(ByteStream.Get(), nullptr, &Reader);
        CheckPrint("[reader] from byte stream: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
            ReaderReadStream("[reader] from byte stream", Reader.Get(), FIRST_VIDEO, 2, 2);
    }
    Reader.Reset();

    MFCreateSourceResolver(&Resolver);
    hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr,
                                       &ObjectType, &Object);
    if (SUCCEEDED(hr))
    {
        Object.As(&Source);
        hr = MFCreateSourceReaderFromMediaSource(Source.Get(), nullptr, &Reader);
        CheckPrint("[reader] from media source: %s", CheckHrName(hr).c_str());
        if (SUCCEEDED(hr))
            ReaderReadStream("[reader] from media source", Reader.Get(), FIRST_AUDIO, 2, 2);
        Reader.Reset();

        /* The reader shut the source down when it went away */
        hr = Source->Start(nullptr, nullptr, nullptr);
        CheckPrint("[reader] source after reader: %s", CheckHrName(hr).c_str());
    }

    Object.Reset();
    Source.Reset();
    hr = Resolver->CreateObjectFromURL(Context.Clips.AvcAac.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr,
                                       &ObjectType, &Object);
    if (SUCCEEDED(hr))
    {
        Object.As(&Source);
        MFCreateAttributes(&Attributes, 1);
        Attributes->SetUINT32(MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN, TRUE);
        hr = MFCreateSourceReaderFromMediaSource(Source.Get(), Attributes.Get(), &Reader);
        CheckPrint("[reader] disconnect: %s", CheckHrName(hr).c_str());
        Reader.Reset();
        hr = Source->Start(nullptr, nullptr, nullptr);
        CheckPrint("[reader] disconnected source after reader: %s", CheckHrName(hr).c_str());
        Source->Shutdown();
    }

    hr = MFCreateSourceReaderFromURL(L"C:\\nonexistent\\file.mp4", nullptr, &Reader);
    CheckPrint("[reader] missing file: %s", CheckHrName(hr).c_str());
    hr = MFCreateSourceReaderFromURL(nullptr, nullptr, &Reader);
    CheckPrint("[reader] null url: %s", CheckHrName(hr).c_str());

    /* Audio only files, and the other containers */
    if (SUCCEEDED(ReaderOpen(Context.Clips.AacOnly, nullptr, Reader)))
    {
        ReaderDumpTypes("[reader] m4a", Reader.Get());
        ReaderSetType("[reader] m4a", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_PCM);
        ReaderReadStream("[reader] m4a", Reader.Get(), FIRST_AUDIO, 1000, 2);
        ReaderSetType("[reader] m4a video", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
    }
    Reader.Reset();

    if (SUCCEEDED(ReaderOpen(Context.Clips.Mp3, nullptr, Reader)))
    {
        ReaderSetType("[reader] mp3", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_PCM);
        ReaderReadStream("[reader] mp3", Reader.Get(), FIRST_AUDIO, 1000, 2);
    }
    Reader.Reset();

    if (SUCCEEDED(ReaderOpen(Context.Clips.Wave, nullptr, Reader)))
    {
        ReaderDumpTransforms("[reader] wav", Reader.Get(), FIRST_AUDIO);
        ReaderSetType("[reader] wav", Reader.Get(), FIRST_AUDIO, MFMediaType_Audio, MFAudioFormat_PCM);
        ReaderDumpTransforms("[reader] wav", Reader.Get(), FIRST_AUDIO);
        ReaderReadStream("[reader] wav", Reader.Get(), FIRST_AUDIO, 1000, 2);
    }
    Reader.Reset();

    if (SUCCEEDED(ReaderOpen(Context.Clips.AvcFragmented, nullptr, Reader)))
    {
        ReaderSetType("[reader] fragmented", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
        ReaderReadStream("[reader] fragmented", Reader.Get(), FIRST_VIDEO, 1000, 2);
    }
    Reader.Reset();

    if (Context.Manager != nullptr && GetFileAttributesW(Context.Clips.Hevc.c_str()) != INVALID_FILE_ATTRIBUTES)
    {
        MFCreateAttributes(&Attributes, 1);
        Attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, Context.Manager.Get());
        if (SUCCEEDED(ReaderOpen(Context.Clips.Hevc, Attributes.Get(), Reader)))
        {
            ReaderSetType("[reader] hevc", Reader.Get(), FIRST_VIDEO, MFMediaType_Video, MFVideoFormat_NV12);
            ReaderDumpTransforms("[reader] hevc", Reader.Get(), FIRST_VIDEO);
            ReaderReadStream("[reader] hevc", Reader.Get(), FIRST_VIDEO, 1000, 2);
        }
    }
}

static
VOID
ReaderClassFactory(
    _Inout_ CheckContext& Context)
{
    ComPtr<IMFReadWriteClassFactory> Factory;
    ComPtr<IMFSourceReader> Reader;
    HRESULT hr;

    hr = CoCreateInstance(CLSID_MFReadWriteClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Factory));
    if (Context.ReactXReadWrite)
    {
        /* COM would load the registered copy; take the factory from the loaded module instead */
        LPFNGETCLASSOBJECT GetClassObject = reinterpret_cast<LPFNGETCLASSOBJECT>(
            GetProcAddress(GetModuleHandleW(L"mfreadwrite.dll"), "DllGetClassObject"));
        ComPtr<IClassFactory> ClassFactory;

        Factory.Reset();
        hr = GetClassObject(CLSID_MFReadWriteClassFactory, IID_PPV_ARGS(&ClassFactory));
        if (SUCCEEDED(hr))
            hr = ClassFactory->CreateInstance(nullptr, IID_PPV_ARGS(&Factory));
    }
    CheckPrint("[reader] class factory: %s", CheckHrName(hr).c_str());
    if (FAILED(hr))
        return;

    hr = Factory->CreateInstanceFromURL(CLSID_MFSourceReader, Context.Clips.AvcAac.c_str(), nullptr,
                                        IID_PPV_ARGS(&Reader));
    CheckPrint("[reader] factory reader: %s", CheckHrName(hr).c_str());
    Reader.Reset();
    hr = Factory->CreateInstanceFromURL(CLSID_MFSinkWriter, nullptr, nullptr, IID_PPV_ARGS(&Reader));
    CheckPrint("[reader] factory wrong class: %s", CheckHrName(hr).c_str());
}

VOID
CheckReader(
    _Inout_ CheckContext& Context)
{
    ReaderNative(Context);
    ReaderDecode(Context, "[reader] decode sw nv12", FALSE, MFVideoFormat_NV12, 0);
    ReaderDecode(Context, "[reader] decode sw rgb32", FALSE, MFVideoFormat_RGB32, 1);
    ReaderDecode(Context, "[reader] decode sw adv rgb32", FALSE, MFVideoFormat_RGB32, 2);
    ReaderDecode(Context, "[reader] decode d3d nv12", TRUE, MFVideoFormat_NV12, 0);
    ReaderDecode(Context, "[reader] decode d3d rgb32", TRUE, MFVideoFormat_RGB32, 1);
    ReaderDecode(Context, "[reader] decode d3d adv rgb32", TRUE, MFVideoFormat_RGB32, 2);
    ReaderConversions(Context);
    ReaderSeekAndSelect(Context);
    ReaderAsync(Context);
    ReaderOtherInputs(Context);
    ReaderClassFactory(Context);
}
