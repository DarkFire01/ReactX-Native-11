/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     H.264 remux: elementary stream bytes in, one access unit per sample out
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

#include "h264syntax.hpp"

#include <algorithm>
#include <deque>

/* The output buffer size Windows asks for, whatever the picture size */
constexpr DWORD MvdRemuxOutputSize = 4955200;

class MvdH264Remux final : public IMFTransform,
                           public IMFGetService,
                           public IMFRealTimeClientEx,
                           public IMFRealTimeClient
{
public:
    MvdH264Remux()
    {
        InterlockedIncrement(&MvdObjectCount);
    }

    ~MvdH264Remux()
    {
        InterlockedDecrement(&MvdObjectCount);
    }

    HRESULT
    Initialize(VOID);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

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

    /* IMFTransform */
    STDMETHODIMP
    GetStreamLimits(
        _Out_ DWORD* InputMinimum,
        _Out_ DWORD* InputMaximum,
        _Out_ DWORD* OutputMinimum,
        _Out_ DWORD* OutputMaximum) override;

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* InputStreams,
        _Out_ DWORD* OutputStreams) override;

    STDMETHODIMP
    GetStreamIDs(
        _In_ DWORD InputIdArraySize,
        _Out_writes_(InputIdArraySize) DWORD* InputIds,
        _In_ DWORD OutputIdArraySize,
        _Out_writes_(OutputIdArraySize) DWORD* OutputIds) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputStreamInfo(
        _In_ DWORD InputStreamId,
        _Out_ MFT_INPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD OutputStreamId,
        _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo) override;

    STDMETHODIMP
    GetAttributes(
        _COM_Outptr_ IMFAttributes** Store) override;

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD InputStreamId,
        _COM_Outptr_ IMFAttributes** Store) override
    {
        if (Store != nullptr)
            *Store = nullptr;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD OutputStreamId,
        _COM_Outptr_ IMFAttributes** Store) override;

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD StreamId) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Streams,
        _In_ DWORD* StreamIds) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD InputStreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD OutputStreamId,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetInputType(
        _In_ DWORD InputStreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD OutputStreamId,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD InputStreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD OutputStreamId,
        _COM_Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD InputStreamId,
        _Out_ DWORD* Flags) override;

    STDMETHODIMP
    GetOutputStatus(
        _Out_ DWORD* Flags) override;

    STDMETHODIMP
    SetOutputBounds(
        _In_ LONGLONG LowerBound,
        _In_ LONGLONG UpperBound) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessEvent(
        _In_ DWORD InputStreamId,
        _In_ IMFMediaEvent* Event) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Param) override;

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD InputStreamId,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD OutputBufferCount,
        _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
        _Out_ DWORD* Status) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        *Object = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }

    /* IMFRealTimeClientEx and IMFRealTimeClient; the remux has no threads of its own */
    STDMETHODIMP
    RegisterThreadsEx(
        _Inout_ DWORD* TaskIndex,
        _In_ LPCWSTR ClassName,
        _In_ LONG BasePriority) override
    {
        return S_OK;
    }

    STDMETHODIMP
    UnregisterThreads(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    SetWorkQueueEx(
        _In_ DWORD WorkQueueId,
        _In_ LONG BasePriority) override
    {
        return S_OK;
    }

    STDMETHODIMP
    RegisterThreads(
        _In_ DWORD TaskIndex,
        _In_ LPCWSTR ClassName) override
    {
        return S_OK;
    }

    STDMETHODIMP
    SetWorkQueue(
        _In_ DWORD WorkQueueId) override
    {
        return S_OK;
    }

private:
    struct PendingUnit
    {
        MvdUnit Unit;
        BOOLEAN IsCleanPoint;
        std::vector<DWORD> NalSizes;
    };

    VOID
    QueueUnit(
        _In_ MvdUnit& Unit);

    VOID
    ResetStreaming(VOID);

    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;
    ComPtr<IUnknown> FreeThreadedMarshaler;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFAttributes> OutputAttributes;
    ComPtr<IMFMediaType> InputType;
    ComPtr<IMFMediaType> OutputType;
    MvdAccessUnitSplitter Splitter;
    std::deque<PendingUnit> Ready;

    /* Decode times are counted from the first unit after the start or a flush */
    LONGLONG FirstTime = 0;
    UINT64 OutputCount = 0;
    UINT32 ReorderDepth = 0;
    std::vector<H264Sps> SpsTable = std::vector<H264Sps>(H264MaxSpsCount);
    std::vector<H264Pps> PpsTable = std::vector<H264Pps>(H264MaxPpsCount);
};

HRESULT
MvdH264Remux::Initialize(VOID)
{
    HRESULT hr;

    hr = CoCreateFreeThreadedMarshaler(static_cast<IMFTransform*>(this), &FreeThreadedMarshaler);
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&Attributes, 12);
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&OutputAttributes, 0);
    if (FAILED(hr))
        return hr;

    Attributes->SetUINT32(CODECAPI_AVDecNumWorkerThreads, 1);
    Attributes->SetUINT32(CODECAPI_AVDecVideoAcceleration_H264, 0);
    Attributes->SetUINT32(CODECAPI_AVDecVideoMaxCodedHeight, 4096);
    Attributes->SetUINT32(CODECAPI_AVDecVideoMaxCodedWidth, 4096);
    Attributes->SetUINT32(CODECAPI_AVDecVideoThumbnailGenerationMode, 0);
    Attributes->SetUINT32(MFT_DECODER_EXPOSE_OUTPUT_TYPES_IN_NATIVE_ORDER, 0);
    Attributes->SetUINT32(MFT_REMUX_MARK_I_PICTURE_AS_CLEAN_POINT, 0);
    Attributes->SetUINT32(MF_LOW_LATENCY, 0);
    Attributes->SetUINT32(MF_SA_D3D11_AWARE, 0);
    Attributes->SetUINT32(MF_SA_D3D_AWARE, 0);
    Attributes->SetUINT32(MvdAttributeUnnamed1, 0);
    Attributes->SetUINT32(MvdAttributeUnnamed3, 0);
    return S_OK;
}

HRESULT
MvdCreateH264Remux(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MvdH264Remux* Remux;
    HRESULT hr;

    *Object = nullptr;
    Remux = new (std::nothrow) MvdH264Remux();
    if (Remux == nullptr)
        return E_OUTOFMEMORY;

    hr = Remux->Initialize();
    if (SUCCEEDED(hr))
        hr = Remux->QueryInterface(Riid, Object);
    Remux->Release();
    return hr;
}

STDMETHODIMP
MvdH264Remux::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
        *Object = static_cast<IMFTransform*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFRealTimeClientEx))
        *Object = static_cast<IMFRealTimeClientEx*>(this);
    else if (Riid == __uuidof(IMFRealTimeClient))
        *Object = static_cast<IMFRealTimeClient*>(this);
    else if (Riid == __uuidof(IMarshal))
        return FreeThreadedMarshaler->QueryInterface(Riid, Object);
    else
        return E_NOINTERFACE;

    AddRef();
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetStreamLimits(
    _Out_ DWORD* InputMinimum,
    _Out_ DWORD* InputMaximum,
    _Out_ DWORD* OutputMinimum,
    _Out_ DWORD* OutputMaximum)
{
    if (InputMinimum == nullptr || InputMaximum == nullptr || OutputMinimum == nullptr || OutputMaximum == nullptr)
        return E_POINTER;

    *InputMinimum = 1;
    *InputMaximum = 1;
    *OutputMinimum = 1;
    *OutputMaximum = 1;
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetStreamCount(
    _Out_ DWORD* InputStreams,
    _Out_ DWORD* OutputStreams)
{
    if (InputStreams == nullptr || OutputStreams == nullptr)
        return E_POINTER;

    *InputStreams = 1;
    *OutputStreams = 1;
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetInputStreamInfo(
    _In_ DWORD InputStreamId,
    _Out_ MFT_INPUT_STREAM_INFO* StreamInfo)
{
    if (StreamInfo == nullptr)
        return E_POINTER;

    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    StreamInfo->hnsMaxLatency = 0;
    StreamInfo->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                          MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE;
    StreamInfo->cbSize = 4096;
    StreamInfo->cbMaxLookahead = 0;
    StreamInfo->cbAlignment = 0;
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetOutputStreamInfo(
    _In_ DWORD OutputStreamId,
    _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo)
{
    if (StreamInfo == nullptr)
        return E_POINTER;

    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    StreamInfo->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                          MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    StreamInfo->cbSize = MvdRemuxOutputSize;
    StreamInfo->cbAlignment = 0;
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetAttributes(
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store == nullptr)
        return E_POINTER;

    *Store = Attributes.Get();
    (*Store)->AddRef();
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetOutputStreamAttributes(
    _In_ DWORD OutputStreamId,
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store == nullptr)
        return E_POINTER;

    *Store = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    *Store = OutputAttributes.Get();
    (*Store)->AddRef();
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::GetInputAvailableType(
    _In_ DWORD InputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    ComPtr<IMFMediaType> Offered;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (TypeIndex != 0)
        return MF_E_NO_MORE_TYPES;

    hr = MFCreateMediaType(&Offered);
    if (SUCCEEDED(hr))
        hr = Offered->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = Offered->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264_ES);
    if (SUCCEEDED(hr))
        *Type = Offered.Detach();
    return hr;
}

STDMETHODIMP
MvdH264Remux::GetOutputAvailableType(
    _In_ DWORD OutputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    static const GUID* const Carried[] = { &MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO, &MF_MT_INTERLACE_MODE };
    ComPtr<IMFMediaType> Offered;
    PROPVARIANT Value;
    HRESULT hr = S_OK;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (TypeIndex != 0)
        hr = MF_E_NO_MORE_TYPES;
    if (SUCCEEDED(hr))
        hr = MFCreateMediaType(&Offered);
    if (SUCCEEDED(hr))
    {
        /* The access units come out unchanged, so the picture description is the input's */
        Offered->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        Offered->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        for (const GUID* Key : Carried)
        {
            PropVariantInit(&Value);
            if (SUCCEEDED(InputType->GetItem(*Key, &Value)))
                Offered->SetItem(*Key, Value);
            PropVariantClear(&Value);
        }
        Offered->SetUINT32(MF_NALU_LENGTH_SET, TRUE);
        *Type = Offered.Detach();
    }
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::SetInputType(
    _In_ DWORD InputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaType> Stored;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    HRESULT hr;

    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (Type == nullptr)
    {
        if (!(Flags & MFT_SET_TYPE_TEST_ONLY))
        {
            AcquireSRWLockExclusive(&Lock);
            ResetStreaming();
            InputType.Reset();
            OutputType.Reset();
            ReleaseSRWLockExclusive(&Lock);
        }
        return S_OK;
    }

    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (Major != MFMediaType_Video || Subtype != MFVideoFormat_H264_ES)
        return MF_E_INVALIDMEDIATYPE;

    if (Flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;

    hr = MFCreateMediaType(&Stored);
    if (SUCCEEDED(hr))
        hr = Type->CopyAllItems(Stored.Get());
    if (FAILED(hr))
        return hr;

    if (FAILED(Stored->GetItem(MF_MT_FRAME_SIZE, nullptr)))
        MFSetAttributeSize(Stored.Get(), MF_MT_FRAME_SIZE, 1920, 1080);

    AcquireSRWLockExclusive(&Lock);
    ResetStreaming();
    InputType = Stored;
    OutputType.Reset();
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::SetOutputType(
    _In_ DWORD OutputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaType> Stored;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    HRESULT hr = S_OK;

    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr)
    {
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    else if (Type == nullptr)
    {
        if (!(Flags & MFT_SET_TYPE_TEST_ONLY))
            OutputType.Reset();
    }
    else
    {
        Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
        Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
        if (Major != MFMediaType_Video || Subtype != MFVideoFormat_H264)
            hr = MF_E_INVALIDMEDIATYPE;

        if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
        {
            hr = MFCreateMediaType(&Stored);
            if (SUCCEEDED(hr))
                hr = Type->CopyAllItems(Stored.Get());
            if (SUCCEEDED(hr))
            {
                Stored->SetUINT32(MF_MT_AVG_BIT_ERROR_RATE, 0);
                Stored->SetUINT32(MF_MT_COMPRESSED, FALSE);
                OutputType = Stored;
            }
        }
    }
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::GetInputCurrentType(
    _In_ DWORD InputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    hr = (InputType == nullptr) ? MF_E_TRANSFORM_TYPE_NOT_SET : MFCreateMediaType(Type);
    if (SUCCEEDED(hr))
        hr = InputType->CopyAllItems(*Type);
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::GetOutputCurrentType(
    _In_ DWORD OutputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    hr = (OutputType == nullptr) ? MF_E_TRANSFORM_TYPE_NOT_SET : MFCreateMediaType(Type);
    if (SUCCEEDED(hr))
        hr = OutputType->CopyAllItems(*Type);
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::GetInputStatus(
    _In_ DWORD InputStreamId,
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else
        *Flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (!Ready.empty())
        *Flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

VOID
MvdH264Remux::ResetStreaming(VOID)
{
    Splitter.Clear();
    Ready.clear();
    OutputCount = 0;
}

VOID
MvdH264Remux::QueueUnit(
    _In_ MvdUnit& Unit)
{
    BOOLEAN MarkIntra = MFGetAttributeUINT32(Attributes.Get(), MFT_REMUX_MARK_I_PICTURE_AS_CLEAN_POINT, 0) != 0;
    std::vector<SIZE_T> Starts;
    PendingUnit Entry;
    H264SliceHeader Header;
    SIZE_T Code;
    SIZE_T Next;
    SIZE_T Index;
    BOOLEAN HasSlice = FALSE;
    const UINT8* Payload;
    UINT8 Type;
    H264Sps Sps;
    H264Pps Pps;

    Entry.IsCleanPoint = FALSE;

    for (Code = MvdFindStartCode(Unit.Data.data(), Unit.Data.size(), 0); Code < Unit.Data.size(); Code = Next)
    {
        Next = MvdFindStartCode(Unit.Data.data(), Unit.Data.size(), Code + 3);

        /* A zero byte in front of the start code belongs to the NAL unit that follows it */
        if (Starts.empty())
            Starts.push_back(0);
        else
            Starts.push_back((Unit.Data[Code - 1] == 0) ? Code - 1 : Code);

        if (Code + 4 > Unit.Data.size())
            continue;

        Payload = &Unit.Data[Code + 3];
        Type = Payload[0] & 0x1F;
        if (Type == 7 && H264ParseSps(Payload, Next - Code - 3, &Sps))
        {
            SpsTable[Sps.SpsId] = Sps;
            /* Untimed decode times trail by one picture more than the stream may reorder */
            ReorderDepth = Sps.BitstreamRestriction ? Sps.MaxNumReorderFrames + 1 : 0;
        }
        else if (Type == 8 && H264ParsePps(Payload, Next - Code - 3, SpsTable.data(), &Pps))
        {
            PpsTable[Pps.PpsId] = Pps;
        }
        else if (Type == 5 && !HasSlice)
        {
            Entry.IsCleanPoint = TRUE;
            HasSlice = TRUE;
        }
        else if (Type == 1 && !HasSlice)
        {
            HasSlice = TRUE;
            if (MarkIntra && H264ParseSliceHeader(Payload, Next - Code - 3, SpsTable.data(), PpsTable.data(), &Header))
                Entry.IsCleanPoint = (Header.SliceType == H264SliceI);
        }
    }

    /* One length per NAL unit, its start code included, as MF_NALU_LENGTH_INFORMATION wants */
    for (Index = 0; Index < Starts.size(); Index++)
    {
        Next = (Index + 1 < Starts.size()) ? Starts[Index + 1] : Unit.Data.size();
        Entry.NalSizes.push_back((DWORD)(Next - Starts[Index]));
    }

    Entry.Unit = std::move(Unit);
    Ready.push_back(std::move(Entry));
}

STDMETHODIMP
MvdH264Remux::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    MvdUnit Unit;

    AcquireSRWLockExclusive(&Lock);
    switch (Message)
    {
        case MFT_MESSAGE_COMMAND_FLUSH:
            ResetStreaming();
            break;

        case MFT_MESSAGE_COMMAND_DRAIN:
            while (Splitter.Next(TRUE, Unit))
                QueueUnit(Unit);
            Splitter.Clear();
            break;

        case MFT_MESSAGE_SET_D3D_MANAGER:
            ReleaseSRWLockExclusive(&Lock);
            return E_NOTIMPL;

        default:
            break;
    }
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
MvdH264Remux::ProcessInput(
    _In_ DWORD InputStreamId,
    _In_ IMFSample* Sample,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Data = nullptr;
    DWORD Length = 0;
    UINT32 Discontinuity = 0;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    BOOLEAN HasTime;
    MvdUnit Unit;
    HRESULT hr;

    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (Sample == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    HasTime = SUCCEEDED(Sample->GetSampleTime(&Time));
    if (FAILED(Sample->GetSampleDuration(&Duration)))
        Duration = 0;
    Sample->GetUINT32(MFSampleExtension_Discontinuity, &Discontinuity);

    hr = Sample->ConvertToContiguousBuffer(&Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Data, nullptr, &Length);
    if (SUCCEEDED(hr))
    {
        Splitter.Append(Data, Length, Time, Duration, HasTime, Discontinuity != 0);
        Buffer->Unlock();
        while (Splitter.Next(FALSE, Unit))
            QueueUnit(Unit);
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Remux::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD OutputBufferCount,
    _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
    _Out_ DWORD* Status)
{
    ComPtr<IMFMediaBuffer> Buffer;
    UINT32 RateNumerator = 0;
    UINT32 RateDenominator = 0;
    LONGLONG Duration;
    LONGLONG DecodeTime;
    UINT64 Lag;
    BYTE* Target = nullptr;
    DWORD MaxLength = 0;
    IMFSample* Sample;
    HRESULT hr;

    if (OutputSamples == nullptr || Status == nullptr)
        return E_POINTER;

    if (OutputBufferCount != 1)
        return E_INVALIDARG;

    *Status = 0;
    OutputSamples[0].dwStatus = 0;
    OutputSamples[0].pEvents = nullptr;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    if (Ready.empty())
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_NEED_MORE_INPUT;
    }

    Sample = OutputSamples[0].pSample;
    if (Sample == nullptr || FAILED(Sample->GetBufferByIndex(0, &Buffer)))
    {
        ReleaseSRWLockExclusive(&Lock);
        return E_INVALIDARG;
    }

    PendingUnit& Entry = Ready.front();
    hr = Buffer->Lock(&Target, &MaxLength, nullptr);
    if (SUCCEEDED(hr))
    {
        if (MaxLength < Entry.Unit.Data.size())
            hr = MF_E_BUFFERTOOSMALL;
        else
            memcpy(Target, Entry.Unit.Data.data(), Entry.Unit.Data.size());
        Buffer->Unlock();
    }

    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

    Buffer->SetCurrentLength((DWORD)Entry.Unit.Data.size());

    Duration = Entry.Unit.Duration;
    MFGetAttributeRatio(InputType.Get(), MF_MT_FRAME_RATE, &RateNumerator, &RateDenominator);
    if (Duration <= 0 && RateNumerator != 0)
        Duration = (LONGLONG)(10000000ull * RateDenominator / RateNumerator);

    /* Decode times step by one frame from the first unit's time; untimed streams also wait out the reorder depth */
    if (OutputCount == 0)
        FirstTime = Entry.Unit.HasTime ? Entry.Unit.Time : 0;
    Lag = Entry.Unit.HasTime ? 0 : ReorderDepth;
    DecodeTime = FirstTime + ((OutputCount > Lag) ? (LONGLONG)(OutputCount - Lag) * Duration : 0);
    OutputCount++;

    Sample->SetSampleTime(Entry.Unit.HasTime ? Entry.Unit.Time : 0);
    Sample->SetSampleDuration(Duration);
    Sample->SetUINT32(MFSampleExtension_CleanPoint, Entry.IsCleanPoint);
    Sample->SetUINT64(MFSampleExtension_DecodeTimestamp, (UINT64)DecodeTime);
    Sample->SetUINT32(MFSampleExtension_FrameCorruption, 0);
    if (Entry.Unit.IsDiscontinuity)
        Sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
    Sample->SetBlob(MFSampleExtension_NALULengthInfo, reinterpret_cast<UINT8*>(Entry.NalSizes.data()),
                    (UINT32)(Entry.NalSizes.size() * sizeof(DWORD)));

    Ready.pop_front();
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}
