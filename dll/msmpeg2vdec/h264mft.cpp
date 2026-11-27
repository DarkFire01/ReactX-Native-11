/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     H.264 decoder transform: types, messages and the decode loop
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "h264mft.hpp"

#include <algorithm>

static const MVD_OUTPUT_FORMAT MvdOutputFormats[] =
{
    { &MFVideoFormat_NV12, 3 },
    { &MFVideoFormat_YV12, 3 },
    { &MFVideoFormat_IYUV, 3 },
    { &MFVideoFormat_I420, 3 },
    { &MFVideoFormat_YUY2, 4 },
};

/* The frame size and rate Windows assumes until the input type or the stream says otherwise */
constexpr UINT32 MvdDefaultWidth = 1920;
constexpr UINT32 MvdDefaultHeight = 1080;
constexpr UINT32 MvdDefaultCodedHeight = 1088;
constexpr UINT32 MvdDefaultRateNumerator = 30000;
constexpr UINT32 MvdDefaultRateDenominator = 1001;

/* Tags of access units that never produced a picture are forgotten after this many more */
constexpr INT64 MvdPictureTagWindow = 256;

/* Hands a surface back to its decoder once the tracked sample carrying it is released */
class MvdSurfaceReturn final : public IMFAsyncCallback
{
public:
    MvdSurfaceReturn(
        _In_ const std::shared_ptr<MvdSession>& Session,
        _In_ UINT SurfaceIndex)
        : Session(Session),
          SurfaceIndex(SurfaceIndex)
    {
        InterlockedIncrement(&MvdObjectCount);
    }

    ~MvdSurfaceReturn()
    {
        GiveBack();
        InterlockedDecrement(&MvdObjectCount);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        if (Riid != __uuidof(IUnknown) && Riid != __uuidof(IMFAsyncCallback))
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        *Object = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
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
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        GiveBack();
        return S_OK;
    }

private:
    VOID
    GiveBack(VOID)
    {
        if (InterlockedExchange(&IsReturned, 1) != 0)
            return;

        AcquireSRWLockExclusive(&Session->SurfaceLock);
        Session->Decoder.ReleaseFrame(SurfaceIndex);
        ReleaseSRWLockExclusive(&Session->SurfaceLock);
    }

    LONG RefCount = 1;
    LONG IsReturned = 0;
    std::shared_ptr<MvdSession> Session;
    UINT SurfaceIndex;
};

MvdH264Decoder::MvdH264Decoder()
{
    InterlockedIncrement(&MvdObjectCount);
}

MvdH264Decoder::~MvdH264Decoder()
{
    ResetStreaming();
    if (DeviceManager != nullptr && DeviceHandle != nullptr)
        DeviceManager->CloseDeviceHandle(DeviceHandle);
    InterlockedDecrement(&MvdObjectCount);
}

HRESULT
MvdH264Decoder::Initialize(VOID)
{
    HRESULT hr;

    hr = CoCreateFreeThreadedMarshaler(static_cast<IMFTransform*>(this), &FreeThreadedMarshaler);
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&Attributes, 14);
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&OutputAttributes, 0);
    if (FAILED(hr))
        return hr;

    Attributes->SetUINT32(CODECAPI_AVDecNumWorkerThreads, (UINT32)-1);
    Attributes->SetUINT32(CODECAPI_AVDecVideoAcceleration_H264, 1);
    Attributes->SetUINT32(CODECAPI_AVDecVideoMaxCodedHeight, 4320);
    Attributes->SetUINT32(CODECAPI_AVDecVideoMaxCodedWidth, 8192);
    Attributes->SetUINT32(CODECAPI_AVDecVideoThumbnailGenerationMode, 0);
    Attributes->SetUINT32(MFT_DECODER_EXPOSE_OUTPUT_TYPES_IN_NATIVE_ORDER, 0);
    Attributes->SetUINT32(MFT_DECODER_QUALITY_MANAGEMENT_CUSTOM_CONTROL, 0);
    Attributes->SetUINT32(MFT_DECODER_QUALITY_MANAGEMENT_RECOVERY_WITHOUT_ARTIFACTS, 1);
    Attributes->SetUINT32(MF_LOW_LATENCY, 0);
    Attributes->SetUINT32(MF_SA_D3D11_AWARE, 1);
    Attributes->SetUINT32(MF_SA_D3D_AWARE, 1);
    Attributes->SetUINT32(MvdAttributeUnnamed1, 0);
    Attributes->SetUINT32(MvdAttributeUnnamed2, 0);
    Attributes->SetUINT32(MvdAttributeUnnamed3, 0);
    return S_OK;
}

HRESULT
MvdCreateH264Decoder(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MvdH264Decoder* Decoder;
    HRESULT hr;

    *Object = nullptr;
    Decoder = new (std::nothrow) MvdH264Decoder();
    if (Decoder == nullptr)
        return E_OUTOFMEMORY;

    hr = Decoder->Initialize();
    if (SUCCEEDED(hr))
        hr = Decoder->QueryInterface(Riid, Object);
    Decoder->Release();
    return hr;
}

STDMETHODIMP
MvdH264Decoder::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
        *Object = static_cast<IMFTransform*>(this);
    else if (Riid == __uuidof(ICodecAPI))
        *Object = static_cast<ICodecAPI*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFQualityAdvise) || Riid == __uuidof(IMFQualityAdvise2))
        *Object = static_cast<IMFQualityAdvise2*>(this);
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

STDMETHODIMP_(ULONG)
MvdH264Decoder::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
MvdH264Decoder::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
MvdH264Decoder::GetStreamLimits(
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
MvdH264Decoder::GetStreamCount(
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
MvdH264Decoder::GetStreamIDs(
    _In_ DWORD InputIdArraySize,
    _Out_writes_(InputIdArraySize) DWORD* InputIds,
    _In_ DWORD OutputIdArraySize,
    _Out_writes_(OutputIdArraySize) DWORD* OutputIds)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetInputStreamInfo(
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
MvdH264Decoder::GetOutputStreamInfo(
    _In_ DWORD OutputStreamId,
    _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo)
{
    MvdStreamFormat Format;

    if (StreamInfo == nullptr)
        return E_POINTER;

    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    Format = GetCurrentFormat();
    StreamInfo->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                          MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    if (DeviceManager != nullptr)
        StreamInfo->dwFlags |= MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    ReleaseSRWLockShared(&Lock);

    /* Room for the largest format offered, YUY2 */
    StreamInfo->cbSize = Format.Width * Format.Height * 2;
    StreamInfo->cbAlignment = 0;
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::GetAttributes(
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store == nullptr)
        return E_POINTER;

    *Store = Attributes.Get();
    (*Store)->AddRef();
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::GetInputStreamAttributes(
    _In_ DWORD InputStreamId,
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store != nullptr)
        *Store = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetOutputStreamAttributes(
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
MvdH264Decoder::DeleteInputStream(
    _In_ DWORD StreamId)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::AddInputStreams(
    _In_ DWORD Streams,
    _In_ DWORD* StreamIds)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetInputAvailableType(
    _In_ DWORD InputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    static const GUID* const Subtypes[] = { &MFVideoFormat_H264, &MFVideoFormat_H264_ES };
    ComPtr<IMFMediaType> Offered;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (TypeIndex >= _countof(Subtypes))
        return MF_E_NO_MORE_TYPES;

    hr = MFCreateMediaType(&Offered);
    if (SUCCEEDED(hr))
        hr = Offered->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = Offered->SetGUID(MF_MT_SUBTYPE, *Subtypes[TypeIndex]);
    if (SUCCEEDED(hr))
        *Type = Offered.Detach();
    return hr;
}

BOOLEAN
MvdH264Decoder::UsesDeviceOutput() const
{
    GUID Subtype = GUID_NULL;

    if (DeviceManager == nullptr || OutputType == nullptr)
        return FALSE;

    OutputType->GetGUID(MF_MT_SUBTYPE, &Subtype);
    return Subtype == MFVideoFormat_NV12;
}

MvdStreamFormat
MvdH264Decoder::GetCurrentFormat() const
{
    MvdStreamFormat Format = {};

    if (NegotiatedFormat.HasPicture)
        return NegotiatedFormat;

    Format.Width = MvdDefaultWidth;
    Format.Height = MvdDefaultCodedHeight;
    Format.SarWidth = 1;
    Format.SarHeight = 1;
    Format.RateNumerator = MvdDefaultRateNumerator;
    Format.RateDenominator = MvdDefaultRateDenominator;

    if (InputType != nullptr)
    {
        MFGetAttributeSize(InputType.Get(), MF_MT_FRAME_SIZE, &Format.Width, &Format.Height);
        MFGetAttributeRatio(InputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, &Format.SarWidth, &Format.SarHeight);
        MFGetAttributeRatio(InputType.Get(), MF_MT_FRAME_RATE, &Format.RateNumerator, &Format.RateDenominator);
    }

    Format.Visible = { 0, 0, (LONG)Format.Width, (LONG)Format.Height };
    return Format;
}

static
MFVideoArea
MvdMakeArea(
    _In_ const RECT& Visible)
{
    MFVideoArea Area = {};

    Area.OffsetX.value = (SHORT)Visible.left;
    Area.OffsetY.value = (SHORT)Visible.top;
    Area.Area.cx = Visible.right - Visible.left;
    Area.Area.cy = Visible.bottom - Visible.top;
    return Area;
}

HRESULT
MvdH264Decoder::BuildOutputType(
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type) const
{
    MvdStreamFormat Format = GetCurrentFormat();
    const MVD_OUTPUT_FORMAT* Entry;
    ComPtr<IMFMediaType> Offered;
    MFVideoArea Area;
    BOOLEAN IsDeviceType;
    UINT32 Stride;
    HRESULT hr;

    *Type = nullptr;
    if (InputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    /* Once the stream is known, a decoder with a device offers its surfaces in NV12 only */
    IsDeviceType = DeviceManager != nullptr && Format.HasPicture;
    if (TypeIndex >= (IsDeviceType ? 1u : (DWORD)_countof(MvdOutputFormats)))
        return MF_E_NO_MORE_TYPES;

    Entry = &MvdOutputFormats[TypeIndex];
    Stride = (Entry->BytesPerPixelTimes2 == 4) ? Format.Width * 2 : Format.Width;

    hr = MFCreateMediaType(&Offered);
    if (FAILED(hr))
        return hr;

    Offered->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Offered->SetGUID(MF_MT_SUBTYPE, *Entry->Subtype);
    Offered->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    Offered->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    Offered->SetUINT32(MF_MT_DEFAULT_STRIDE, Stride);
    Offered->SetUINT32(MF_MT_SAMPLE_SIZE, Format.Width * Format.Height * Entry->BytesPerPixelTimes2 / 2);
    MFSetAttributeSize(Offered.Get(), MF_MT_FRAME_SIZE, Format.Width, Format.Height);
    MFSetAttributeRatio(Offered.Get(), MF_MT_FRAME_RATE, Format.RateNumerator, Format.RateDenominator);
    MFSetAttributeRatio(Offered.Get(), MF_MT_PIXEL_ASPECT_RATIO, Format.SarWidth, Format.SarHeight);
    Offered->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    Offered->SetUINT32(MF_MT_VIDEO_ROTATION, MFVideoRotationFormat_0);

    if (Format.HasPicture)
    {
        Area = MvdMakeArea(Format.Visible);
        Offered->SetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&Area), sizeof(Area));
        Offered->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&Area), sizeof(Area));
        Offered->SetBlob(MF_MT_PAN_SCAN_APERTURE, reinterpret_cast<UINT8*>(&Area), sizeof(Area));
        Offered->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, Format.IsFullRange ? MFNominalRange_0_255 : MFNominalRange_16_235);
    }

    if (IsDeviceType)
        Offered->SetGUID(MvdAttributeDecoderProfile, D3D11_DECODER_PROFILE_H264_VLD_NOFGT);

    *Type = Offered.Detach();
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::GetOutputAvailableType(
    _In_ DWORD OutputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    hr = BuildOutputType(TypeIndex, Type);
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::SetInputType(
    _In_ DWORD InputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaType> Stored;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 HeaderSize = 0;
    HRESULT hr;

    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (Type == nullptr)
    {
        if (Flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        AcquireSRWLockExclusive(&Lock);
        ResetStreaming();
        InputType.Reset();
        OutputType.Reset();
        ReleaseSRWLockExclusive(&Lock);
        return S_OK;
    }

    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (Major != MFMediaType_Video || (Subtype != MFVideoFormat_H264 && Subtype != MFVideoFormat_H264_ES))
        return MF_E_INVALIDMEDIATYPE;

    if (Flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;

    /* The decoder keeps its own copy, filled in the way Windows reports it back */
    hr = MFCreateMediaType(&Stored);
    if (SUCCEEDED(hr))
        hr = Type->CopyAllItems(Stored.Get());
    if (FAILED(hr))
        return hr;

    Stored->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, FALSE);
    Stored->SetUINT32(MF_MT_AVG_BIT_ERROR_RATE, 0);
    Stored->SetUINT32(MF_MT_COMPRESSED, TRUE);
    Stored->SetUINT32(MF_MT_DEFAULT_STRIDE, 0);
    Stored->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, FALSE);
    if (FAILED(Stored->GetItem(MF_MT_FRAME_SIZE, nullptr)))
        MFSetAttributeSize(Stored.Get(), MF_MT_FRAME_SIZE, MvdDefaultWidth, MvdDefaultHeight);

    AcquireSRWLockExclusive(&Lock);
    ResetStreaming();
    InputType = Stored;
    OutputType.Reset();
    IsElementaryStream = (Subtype == MFVideoFormat_H264_ES);
    SequenceHeader.clear();
    if (SUCCEEDED(Stored->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &HeaderSize)) && HeaderSize != 0)
    {
        SequenceHeader.resize(HeaderSize);
        if (FAILED(Stored->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, SequenceHeader.data(), HeaderSize, nullptr)))
            SequenceHeader.clear();
    }
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

HRESULT
MvdH264Decoder::CheckOutputType(
    _In_ IMFMediaType* Type) const
{
    MvdStreamFormat Format = GetCurrentFormat();
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 Width;
    UINT32 Height;
    DWORD Index;
    DWORD Count;

    Type->GetGUID(MF_MT_MAJOR_TYPE, &Major);
    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (Major != MFMediaType_Video)
        return MF_E_INVALIDMEDIATYPE;

    Count = (DeviceManager != nullptr && Format.HasPicture) ? 1 : (DWORD)_countof(MvdOutputFormats);
    for (Index = 0; Index < Count; Index++)
    {
        if (*MvdOutputFormats[Index].Subtype == Subtype)
            break;
    }

    if (Index == Count)
        return MF_E_INVALIDMEDIATYPE;

    /* A frame size is optional, but it has to be the decoder's own */
    if (FAILED(MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height)))
        return S_OK;

    if (Width != Format.Width || Height != Format.Height)
        return MF_E_INVALIDMEDIATYPE;

    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::SetOutputType(
    _In_ DWORD OutputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaType> Stored;
    HRESULT hr;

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
        hr = S_OK;
    }
    else
    {
        hr = CheckOutputType(Type);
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
MvdH264Decoder::GetInputCurrentType(
    _In_ DWORD InputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr = S_OK;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else
        hr = MFCreateMediaType(Type);
    if (SUCCEEDED(hr))
        hr = InputType->CopyAllItems(*Type);
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::GetOutputCurrentType(
    _In_ DWORD OutputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr = S_OK;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    if (OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else
        hr = MFCreateMediaType(Type);
    if (SUCCEEDED(hr))
        hr = OutputType->CopyAllItems(*Type);
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::GetInputStatus(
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
    else if (ReadyFrames.empty() && !IsDraining)
        *Flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (!ReadyFrames.empty())
        *Flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::SetOutputBounds(
    _In_ LONGLONG LowerBound,
    _In_ LONGLONG UpperBound)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::ProcessEvent(
    _In_ DWORD InputStreamId,
    _In_ IMFMediaEvent* Event)
{
    return E_NOTIMPL;
}

/* Drops every picture waiting for output and gives its surface back */
static
VOID
MvdReleaseReadyFrames(
    _Inout_ std::vector<MvdReadyFrame>& Frames)
{
    for (MvdReadyFrame& Ready : Frames)
    {
        AcquireSRWLockExclusive(&Ready.Session->SurfaceLock);
        Ready.Session->Decoder.ReleaseFrame(Ready.Frame.SurfaceIndex);
        ReleaseSRWLockExclusive(&Ready.Session->SurfaceLock);
    }

    Frames.clear();
}

VOID
MvdH264Decoder::ResetStreaming(VOID)
{
    MvdReleaseReadyFrames(ReadyFrames);
    Session.reset();
    Splitter.Clear();
    Pictures.clear();
    NegotiatedGeneration = 0;
    NegotiatedFormat = MvdStreamFormat();
    NextOutputTime = 0;
    IsDraining = FALSE;
    IsDiscontinuityPending = FALSE;
}

HRESULT
MvdH264Decoder::SetDeviceManager(
    _In_opt_ IUnknown* Manager)
{
    ComPtr<IMFDXGIDeviceManager> NewManager;
    ComPtr<ID3D11VideoDevice> VideoDevice;
    ComPtr<ID3D11Device> Device;
    HANDLE NewHandle = nullptr;
    HRESULT hr;

    if (Manager != nullptr)
    {
        /* A Direct3D 9 manager is accepted, and decoding then goes to system memory */
        if (FAILED(Manager->QueryInterface(IID_PPV_ARGS(&NewManager))))
            return S_OK;

        hr = NewManager->OpenDeviceHandle(&NewHandle);
        if (FAILED(hr))
            return hr;

        hr = NewManager->GetVideoService(NewHandle, IID_PPV_ARGS(&VideoDevice));
        if (FAILED(hr))
        {
            NewManager->CloseDeviceHandle(NewHandle);
            return hr;
        }
    }

    ResetStreaming();
    if (DeviceManager != nullptr && DeviceHandle != nullptr)
        DeviceManager->CloseDeviceHandle(DeviceHandle);

    DeviceManager = NewManager;
    DeviceHandle = NewHandle;
    return S_OK;
}

HRESULT
MvdH264Decoder::LockDevice(
    _COM_Outptr_ ID3D11Device** Device)
{
    static const D3D_FEATURE_LEVEL Levels[] =
    {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3,
    };
    ComPtr<ID3D10Multithread> Multithread;
    HRESULT hr;

    *Device = nullptr;
    if (DeviceManager != nullptr)
    {
        hr = DeviceManager->LockDevice(DeviceHandle, IID_PPV_ARGS(Device), TRUE);
        if (hr == MF_E_DXGI_NEW_VIDEO_DEVICE)
        {
            /* The application swapped devices; everything on the old one goes */
            DeviceManager->CloseDeviceHandle(DeviceHandle);
            DeviceHandle = nullptr;
            hr = DeviceManager->OpenDeviceHandle(&DeviceHandle);
            if (SUCCEEDED(hr))
                hr = DeviceManager->LockDevice(DeviceHandle, IID_PPV_ARGS(Device), TRUE);
        }
        return hr;
    }

    /* Without a manager the decoder still runs on the GPU and copies pictures out */
    if (OwnDevice == nullptr)
    {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                               Levels, _countof(Levels), D3D11_SDK_VERSION, &OwnDevice, nullptr, nullptr);
        if (FAILED(hr))
        {
            RX_TRACE(L"no hardware device for decoding to system memory (0x%08lX)", hr);
            return hr;
        }

        if (SUCCEEDED(OwnDevice.As(&Multithread)))
            Multithread->SetMultithreadProtected(TRUE);
    }

    *Device = OwnDevice.Get();
    (*Device)->AddRef();
    return S_OK;
}

VOID
MvdH264Decoder::UnlockDevice(VOID)
{
    if (DeviceManager != nullptr && DeviceHandle != nullptr)
        DeviceManager->UnlockDevice(DeviceHandle, FALSE);
}

HRESULT
MvdH264Decoder::CreateSession(
    _Out_ std::shared_ptr<MvdSession>& NewSession)
{
    ComPtr<ID3D11Device> Device;
    UINT ConsumerSurfaces = 2;
    UINT32 Extra;
    HRESULT hr;

    NewSession.reset();
    hr = LockDevice(&Device);
    if (FAILED(hr))
        return hr;

    NewSession = std::make_shared<MvdSession>();
    NewSession->Device = Device;
    Device->GetImmediateContext(&NewSession->Context);

    /* Surfaces handed downstream stay out of the decoder until the samples are released; Windows keeps five spare */
    if (DeviceManager != nullptr)
    {
        ConsumerSurfaces = 5 + MFGetAttributeUINT32(OutputAttributes.Get(), MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT, 0);
        Extra = MFGetAttributeUINT32(OutputAttributes.Get(), MF_SA_D3D11_BINDFLAGS, 0);
        NewSession->Decoder.SetExtraBindFlags(Extra & ~(UINT32)D3D11_BIND_DECODER);
    }

    hr = NewSession->Decoder.Initialize(Device.Get(), NewSession->Context.Get(), ConsumerSurfaces, FALSE);
    UnlockDevice();
    if (FAILED(hr))
    {
        NewSession.reset();
        return hr;
    }

    NewSession->Generation = NextGeneration++;
    return S_OK;
}

VOID
MvdH264Decoder::CollectFrames(
    _In_ const std::shared_ptr<MvdSession>& Owner,
    _In_ std::vector<DecodedFrame>& Frames)
{
    MvdReadyFrame Ready;

    for (const DecodedFrame& Frame : Frames)
    {
        auto Found = Pictures.find(Frame.PresentationTime);

        Ready.Session = Owner;
        Ready.Frame = Frame;
        Ready.Info = MvdPictureInfo();
        if (Found != Pictures.end())
        {
            Ready.Info = Found->second;
            Pictures.erase(Found);
        }

        /* A discontinuity stays pending until a picture survives to carry it */
        if (IsDiscontinuityPending)
        {
            Ready.Info.IsDiscontinuity = TRUE;
            IsDiscontinuityPending = FALSE;
        }

        ReadyFrames.push_back(Ready);
    }

    Frames.clear();
}

VOID
MvdH264Decoder::DrainDecoder(VOID)
{
    std::vector<DecodedFrame> Frames;

    if (Session == nullptr)
        return;

    AcquireSRWLockExclusive(&Session->SurfaceLock);
    Session->Decoder.Drain(Frames);
    ReleaseSRWLockExclusive(&Session->SurfaceLock);
    CollectFrames(Session, Frames);
}

HRESULT
MvdH264Decoder::DecodeUnit(
    _In_ MvdUnit& Unit)
{
    std::vector<DecodedFrame> Frames;
    ComPtr<ID3D11Device> Device;
    MvdPictureInfo Info = {};
    AccessUnit Access;
    BOOLEAN HasSlice = FALSE;
    BOOLEAN IsReference = FALSE;
    BOOLEAN IsNewSize = FALSE;
    SIZE_T Code;
    SIZE_T Next;
    UINT8 Type;
    H264Sps Sps;
    HRESULT hr;

    /* Look ahead for the picture's reference flag and for a parameter set with a new picture size */
    for (Code = MvdFindStartCode(Unit.Data.data(), Unit.Data.size(), 0); Code < Unit.Data.size(); Code = Next)
    {
        Next = MvdFindStartCode(Unit.Data.data(), Unit.Data.size(), Code + 3);
        if (Code + 4 > Unit.Data.size())
            break;

        Type = Unit.Data[Code + 3] & 0x1F;
        if ((Type == 1 || Type == 5) && !HasSlice)
        {
            HasSlice = TRUE;
            IsReference = (Unit.Data[Code + 3] & 0x60) != 0;
        }
        else if (Type == 7 && Session != nullptr && Session->Decoder.IsConfigured() &&
                 H264ParseSps(&Unit.Data[Code + 3], Next - Code - 3, &Sps))
        {
            const H264Sps& Active = Session->Decoder.GetActiveSps();

            IsNewSize |= Sps.CodedWidth != Active.CodedWidth || Sps.CodedHeight != Active.CodedHeight ||
                         Sps.ChromaFormatIdc != Active.ChromaFormatIdc ||
                         Sps.BitDepthLumaMinus8 != Active.BitDepthLumaMinus8;
        }
    }

    if (Unit.IsDiscontinuity)
        IsDiscontinuityPending = TRUE;

    /* Drop modes from the quality manager skip pictures nothing else refers to */
    if (HasSlice && !IsReference && DropMode != MF_DROP_MODE_NONE)
        return S_OK;

    /* Pictures of the old size come out first, then a new decoder takes over */
    if (IsNewSize)
    {
        DrainDecoder();
        Session.reset();
    }

    if (Session != nullptr && DeviceManager != nullptr)
    {
        hr = LockDevice(&Device);
        if (FAILED(hr))
            return hr;
        UnlockDevice();
        if (Device.Get() != Session->Device.Get())
        {
            MvdReleaseReadyFrames(ReadyFrames);
            Session.reset();
        }
    }

    if (Session == nullptr)
    {
        hr = CreateSession(Session);
        if (FAILED(hr))
            return hr;
    }

    if (Session->NeedsParameterSets && !SequenceHeader.empty())
        Access.Data = SequenceHeader;
    Session->NeedsParameterSets = FALSE;
    Access.Data.insert(Access.Data.end(), Unit.Data.begin(), Unit.Data.end());
    Access.PresentationTime = NextTag;

    if (HasSlice)
    {
        DecodedPictures++;
        if (!IsReference)
            NonReferencePictures++;
    }

    Info.Time = Unit.Time;
    Info.Duration = Unit.Duration;
    Info.HasTime = Unit.HasTime;
    Info.NonReferencePercent = (DecodedPictures != 0) ? (UINT32)(NonReferencePictures * 100 / DecodedPictures) : 0;
    Pictures[NextTag] = Info;
    Pictures.erase(Pictures.begin(), Pictures.lower_bound(NextTag - MvdPictureTagWindow));
    NextTag++;

    if (DeviceManager != nullptr)
    {
        hr = LockDevice(&Device);
        if (FAILED(hr))
            return hr;
    }

    AcquireSRWLockExclusive(&Session->SurfaceLock);
    Session->Decoder.SetReorderBumping(MFGetAttributeUINT32(Attributes.Get(), MF_LOW_LATENCY, 0) != 0);
    hr = Session->Decoder.DecodeAccessUnit(Access, Frames);
    ReleaseSRWLockExclusive(&Session->SurfaceLock);
    if (DeviceManager != nullptr)
        UnlockDevice();

    CollectFrames(Session, Frames);

    /* A picture the hardware cannot take is lost, as a corrupt one would be, and decoding goes on */
    if (FAILED(hr))
        RX_TRACE(L"access unit %lld not decoded (0x%08lX)", Access.PresentationTime, hr);

    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    MvdUnit Unit;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&Lock);
    switch (Message)
    {
        case MFT_MESSAGE_COMMAND_FLUSH:
            MvdReleaseReadyFrames(ReadyFrames);
            Splitter.Clear();
            Pictures.clear();
            IsDraining = FALSE;
            IsDiscontinuityPending = FALSE;
            if (Session != nullptr)
            {
                AcquireSRWLockExclusive(&Session->SurfaceLock);
                Session->Decoder.Reset();
                ReleaseSRWLockExclusive(&Session->SurfaceLock);
            }
            break;

        case MFT_MESSAGE_COMMAND_DRAIN:
            if (InputType == nullptr || OutputType == nullptr)
                break;

            while (Splitter.Next(TRUE, Unit))
            {
                hr = DecodeUnit(Unit);
                if (FAILED(hr))
                    break;
            }
            Splitter.Clear();
            DrainDecoder();
            IsDraining = !ReadyFrames.empty();
            hr = S_OK;
            break;

        case MFT_MESSAGE_SET_D3D_MANAGER:
            hr = SetDeviceManager(reinterpret_cast<IUnknown*>(Param));
            break;

        default:
            break;
    }
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::ProcessInput(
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

    if (!ReadyFrames.empty() || IsDraining)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_NOTACCEPTING;
    }

    HasTime = SUCCEEDED(Sample->GetSampleTime(&Time));
    if (FAILED(Sample->GetSampleDuration(&Duration)))
        Duration = 0;
    Sample->GetUINT32(MFSampleExtension_Discontinuity, &Discontinuity);

    hr = Sample->ConvertToContiguousBuffer(&Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Data, nullptr, &Length);
    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

    if (IsElementaryStream)
    {
        /* Byte stream input: pieces of units are carried over until the next boundary shows up */
        Splitter.Append(Data, Length, Time, Duration, HasTime, Discontinuity != 0);
        Buffer->Unlock();
        while (SUCCEEDED(hr) && Splitter.Next(FALSE, Unit))
            hr = DecodeUnit(Unit);
    }
    else
    {
        /* Each sample carries whole access units */
        Unit.Data.assign(Data, Data + Length);
        Buffer->Unlock();
        Unit.Time = Time;
        Unit.Duration = Duration;
        Unit.HasTime = HasTime;
        Unit.IsDiscontinuity = Discontinuity != 0;
        hr = DecodeUnit(Unit);
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

BOOLEAN
MvdH264Decoder::NeedsFormatChange(
    _In_ const MvdSession& Candidate) const
{
    const H264Sps& Sps = Candidate.Decoder.GetActiveSps();
    UINT32 Width = 0;
    UINT32 Height = 0;

    if (FAILED(MFGetAttributeSize(OutputType.Get(), MF_MT_FRAME_SIZE, &Width, &Height)))
        MFGetAttributeSize(InputType.Get(), MF_MT_FRAME_SIZE, &Width, &Height);

    if (Width != Sps.CodedWidth || Height != Sps.CodedHeight)
        return TRUE;

    /* The first output type of a decoder with a device does not name its surfaces yet */
    if (UsesDeviceOutput() && FAILED(OutputType->GetItem(MvdAttributeDecoderProfile, nullptr)))
        return TRUE;

    if (NegotiatedFormat.HasPicture && !EqualRect(&NegotiatedFormat.Visible, &Sps.Crop))
        return TRUE;

    return FALSE;
}

static
MvdStreamFormat
MvdFormatFromSps(
    _In_ const H264Sps& Sps,
    _In_opt_ IMFMediaType* InputType)
{
    MvdStreamFormat Format = {};

    Format.Width = Sps.CodedWidth;
    Format.Height = Sps.CodedHeight;
    Format.Visible = Sps.Crop;
    Format.IsFullRange = Sps.VideoFullRange;
    Format.HasPicture = TRUE;
    Format.SarWidth = 1;
    Format.SarHeight = 1;
    Format.RateNumerator = MvdDefaultRateNumerator;
    Format.RateDenominator = MvdDefaultRateDenominator;

    if (InputType != nullptr)
        MFGetAttributeRatio(InputType, MF_MT_PIXEL_ASPECT_RATIO, &Format.SarWidth, &Format.SarHeight);
    if (Sps.SarWidth != 0 && Sps.SarHeight != 0)
    {
        Format.SarWidth = Sps.SarWidth;
        Format.SarHeight = Sps.SarHeight;
    }

    /* Like Windows, the stream's own timing information is not used for the rate */
    if (InputType != nullptr)
        MFGetAttributeRatio(InputType, MF_MT_FRAME_RATE, &Format.RateNumerator, &Format.RateDenominator);

    return Format;
}

STDMETHODIMP
MvdH264Decoder::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD OutputBufferCount,
    _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
    _Out_ DWORD* Status)
{
    std::shared_ptr<MvdSession> Target;
    ComPtr<IMFSample> Produced;
    MvdReadyFrame Ready;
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

    /* The format of the next picture, or of a decoder that has just learned its stream, is announced first */
    Target = ReadyFrames.empty() ? Session : ReadyFrames.front().Session;
    if (Target != nullptr && Target->Generation != NegotiatedGeneration && Target->Decoder.IsConfigured())
    {
        BOOLEAN IsChange = NeedsFormatChange(*Target);

        NegotiatedGeneration = Target->Generation;
        NegotiatedFormat = MvdFormatFromSps(Target->Decoder.GetActiveSps(), InputType.Get());
        if (IsChange)
        {
            OutputSamples[0].dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
            *Status = MFT_PROCESS_OUTPUT_STATUS_NEW_STREAMS;
            ReleaseSRWLockExclusive(&Lock);
            return MF_E_TRANSFORM_STREAM_CHANGE;
        }
    }

    if (ReadyFrames.empty())
    {
        IsDraining = FALSE;
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_NEED_MORE_INPUT;
    }

    Ready = ReadyFrames.front();
    ReadyFrames.erase(ReadyFrames.begin());

    if (UsesDeviceOutput())
    {
        hr = DeliverToDevice(Ready, &Produced);
        if (SUCCEEDED(hr))
            OutputSamples[0].pSample = Produced.Detach();
    }
    else
    {
        hr = DeliverToMemory(Ready, &OutputSamples[0].pSample);
    }

    if (ReadyFrames.empty() && IsDraining)
        IsDraining = FALSE;
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

HRESULT
MvdH264Decoder::SetSampleItems(
    _In_ const MvdReadyFrame& Ready,
    _In_ IMFSample* Sample)
{
    static const UINT8 Empty = 0;
    MvdStreamFormat Format = GetCurrentFormat();
    ComPtr<IMFCollection> Forwarded;
    LONGLONG Duration = Ready.Info.Duration;
    LONGLONG Time;

    if (Duration <= 0 && Format.RateNumerator != 0)
        Duration = (LONGLONG)(10000000ull * Format.RateDenominator / Format.RateNumerator);

    /* Pictures without a time follow on from the previous one */
    Time = Ready.Info.HasTime ? Ready.Info.Time : NextOutputTime;
    NextOutputTime = Time + Duration;

    Sample->SetSampleTime(Time);
    Sample->SetSampleDuration(Duration);
    Sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    Sample->SetUINT32(MFSampleExtension_Discontinuity, Ready.Info.IsDiscontinuity ? TRUE : FALSE);
    Sample->SetUINT32(MFSampleExtension_Interlaced, FALSE);
    Sample->SetUINT32(MFSampleExtension_FrameCorruption, 0);
    Sample->SetUINT32(MFSampleExtension_AccumulatedNonRefPicPercent, Ready.Info.NonReferencePercent);
    Sample->SetBlob(MFSampleExtension_NALULengthInfo, &Empty, 0);
    if (SUCCEEDED(MFCreateCollection(&Forwarded)))
        Sample->SetUnknown(MFSampleExtension_ForwardedDecodeUnits, Forwarded.Get());
    if (UsesDeviceOutput())
        Sample->SetUINT32(MFSampleExtension_Encryption_ResumeVideoOutput, FALSE);
    return S_OK;
}

HRESULT
MvdH264Decoder::DeliverToDevice(
    _In_ MvdReadyFrame& Ready,
    _COM_Outptr_ IMFSample** Sample)
{
    ComPtr<IMFTrackedSample> Tracked;
    ComPtr<IMFSample> Produced;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    MvdSurfaceReturn* Return;
    DWORD Length = 0;
    HRESULT hr;

    *Sample = nullptr;
    Return = new (std::nothrow) MvdSurfaceReturn(Ready.Session, Ready.Frame.SurfaceIndex);
    if (Return == nullptr)
    {
        std::vector<MvdReadyFrame> Lost(1, Ready);

        MvdReleaseReadyFrames(Lost);
        return E_OUTOFMEMORY;
    }

    /* From here the callback owns the surface reference, whatever happens */
    hr = MFCreateTrackedSample(&Tracked);
    if (SUCCEEDED(hr))
        hr = Tracked.As(&Produced);
    if (SUCCEEDED(hr))
    {
        hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Ready.Session->Decoder.GetTexture(),
                                       Ready.Frame.SurfaceIndex, FALSE, &Buffer);
    }
    if (SUCCEEDED(hr) && SUCCEEDED(Buffer.As(&Buffer2D)) && SUCCEEDED(Buffer2D->GetContiguousLength(&Length)))
        Buffer->SetCurrentLength(Length);
    if (SUCCEEDED(hr))
        hr = Produced->AddBuffer(Buffer.Get());
    if (SUCCEEDED(hr))
        hr = Tracked->SetAllocator(Return, nullptr);
    Return->Release();
    if (FAILED(hr))
        return hr;

    SetSampleItems(Ready, Produced.Get());
    *Sample = Produced.Detach();
    return S_OK;
}

/* Writes the visible rows of an NV12 picture in one of the system memory layouts */
static
VOID
MvdWritePicture(
    _In_ const BYTE* Source,
    _In_ UINT SourcePitch,
    _In_ UINT SourceRows,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ REFGUID Subtype,
    _Out_ BYTE* Target,
    _In_ LONG TargetPitch,
    _In_ UINT TargetRows)
{
    const BYTE* SourceChroma = Source + (SIZE_T)SourcePitch * SourceRows;
    BYTE* FirstPlane;
    BYTE* SecondPlane;
    LONG ChromaPitch;
    UINT Row;
    UINT Column;

    if (Subtype == MFVideoFormat_YUY2)
    {
        for (Row = 0; Row < Height; Row++)
        {
            const BYTE* Luma = Source + (SIZE_T)Row * SourcePitch;
            const BYTE* Chroma = SourceChroma + (SIZE_T)(Row / 2) * SourcePitch;
            BYTE* Line = Target + (SSIZE_T)Row * TargetPitch;

            for (Column = 0; Column + 1 < Width; Column += 2)
            {
                Line[Column * 2] = Luma[Column];
                Line[Column * 2 + 1] = Chroma[Column];
                Line[Column * 2 + 2] = Luma[Column + 1];
                Line[Column * 2 + 3] = Chroma[Column + 1];
            }
        }
        return;
    }

    for (Row = 0; Row < Height; Row++)
        memcpy(Target + (SSIZE_T)Row * TargetPitch, Source + (SIZE_T)Row * SourcePitch, Width);

    if (Subtype == MFVideoFormat_NV12)
    {
        for (Row = 0; Row < Height / 2; Row++)
        {
            memcpy(Target + ((SSIZE_T)TargetRows + Row) * TargetPitch,
                   SourceChroma + (SIZE_T)Row * SourcePitch,
                   Width);
        }
        return;
    }

    /* Planar 4:2:0: YV12 puts V first, IYUV and I420 put U first */
    ChromaPitch = TargetPitch / 2;
    FirstPlane = Target + (SSIZE_T)TargetRows * TargetPitch;
    SecondPlane = FirstPlane + (SSIZE_T)(TargetRows / 2) * ChromaPitch;
    for (Row = 0; Row < Height / 2; Row++)
    {
        const BYTE* Chroma = SourceChroma + (SIZE_T)Row * SourcePitch;
        BYTE* U = ((Subtype == MFVideoFormat_YV12) ? SecondPlane : FirstPlane) + (SSIZE_T)Row * ChromaPitch;
        BYTE* V = ((Subtype == MFVideoFormat_YV12) ? FirstPlane : SecondPlane) + (SSIZE_T)Row * ChromaPitch;

        for (Column = 0; Column < Width / 2; Column++)
        {
            U[Column] = Chroma[Column * 2];
            V[Column] = Chroma[Column * 2 + 1];
        }
    }
}

HRESULT
MvdH264Decoder::DeliverToMemory(
    _In_ MvdReadyFrame& Ready,
    _Inout_ IMFSample** Output)
{
    std::vector<MvdReadyFrame> Done(1, Ready);
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    D3D11_TEXTURE2D_DESC Desc = {};
    MvdStreamFormat Format = GetCurrentFormat();
    ComPtr<IMFSample> Allocated;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMF2DBuffer> Buffer2D;
    ComPtr<ID3D11Device> Device;
    MvdSession& Owner = *Ready.Session;
    GUID Subtype = MFVideoFormat_NV12;
    IMFSample* Sample = *Output;
    BYTE* Target = nullptr;
    LONG Pitch = 0;
    DWORD MaxLength = 0;
    DWORD Needed;
    UINT Width;
    UINT Height;
    UINT Index;
    HRESULT hr;

    OutputType->GetGUID(MF_MT_SUBTYPE, &Subtype);
    for (Index = 0; Index < _countof(MvdOutputFormats) - 1; Index++)
    {
        if (*MvdOutputFormats[Index].Subtype == Subtype)
            break;
    }
    Needed = Format.Width * Format.Height * MvdOutputFormats[Index].BytesPerPixelTimes2 / 2;

    if (Sample == nullptr)
    {
        /* A device manager with a non NV12 output: the transform allocates the memory sample itself */
        if (DeviceManager == nullptr)
        {
            MvdReleaseReadyFrames(Done);
            return E_INVALIDARG;
        }

        hr = MFCreateSample(&Allocated);
        if (SUCCEEDED(hr))
            hr = MFCreateMemoryBuffer(Needed, &Buffer);
        if (SUCCEEDED(hr))
            hr = Allocated->AddBuffer(Buffer.Get());
        if (FAILED(hr))
        {
            MvdReleaseReadyFrames(Done);
            return hr;
        }
        Sample = Allocated.Get();
    }
    else
    {
        hr = Sample->GetBufferByIndex(0, &Buffer);
        if (FAILED(hr))
        {
            MvdReleaseReadyFrames(Done);
            return E_INVALIDARG;
        }
    }

    hr = LockDevice(&Device);
    if (FAILED(hr))
    {
        MvdReleaseReadyFrames(Done);
        return hr;
    }

    Owner.Decoder.GetTexture()->GetDesc(&Desc);
    if (Owner.Staging == nullptr)
    {
        Desc.ArraySize = 1;
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.BindFlags = 0;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Desc.MiscFlags = 0;
        hr = Owner.Device->CreateTexture2D(&Desc, nullptr, &Owner.Staging);
    }

    if (SUCCEEDED(hr))
    {
        Owner.Context->CopySubresourceRegion(Owner.Staging.Get(), 0, 0, 0, 0, Owner.Decoder.GetTexture(),
                                             Ready.Frame.SurfaceIndex, nullptr);
        hr = Owner.Context->Map(Owner.Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped);
    }

    Width = std::min<UINT>(Format.Width, Desc.Width);
    Height = std::min<UINT>(Format.Height, Desc.Height);

    /* Windows copies NV12 only down to the visible bottom and leaves the padding rows alone */
    if (Subtype == MFVideoFormat_NV12 && Format.HasPicture)
        Height = std::min<UINT>(Height, (UINT)Format.Visible.bottom & ~1u);

    if (SUCCEEDED(hr))
    {
        if (SUCCEEDED(Buffer.As(&Buffer2D)) && SUCCEEDED(Buffer2D->Lock2D(&Target, &Pitch)))
        {
            MvdWritePicture(static_cast<const BYTE*>(Mapped.pData), Mapped.RowPitch, Desc.Height, Width, Height,
                            Subtype, Target, Pitch, Format.Height);
            Buffer2D->Unlock2D();
            Buffer->SetCurrentLength(Needed);
        }
        else
        {
            hr = Buffer->Lock(&Target, &MaxLength, nullptr);
            if (SUCCEEDED(hr) && MaxLength < Needed)
            {
                Buffer->Unlock();
                hr = MF_E_BUFFERTOOSMALL;
            }

            if (SUCCEEDED(hr))
            {
                Pitch = (Subtype == MFVideoFormat_YUY2) ? (LONG)Format.Width * 2 : (LONG)Format.Width;
                MvdWritePicture(static_cast<const BYTE*>(Mapped.pData), Mapped.RowPitch, Desc.Height, Width, Height,
                                Subtype, Target, Pitch, Format.Height);
                Buffer->Unlock();
                Buffer->SetCurrentLength(Needed);
            }
        }

        Owner.Context->Unmap(Owner.Staging.Get(), 0);
    }

    UnlockDevice();
    MvdReleaseReadyFrames(Done);
    if (FAILED(hr))
        return hr;

    SetSampleItems(Ready, Sample);
    if (Allocated != nullptr)
        *Output = Allocated.Detach();
    return S_OK;
}
