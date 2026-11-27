/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Default EVR mixer: converts decoded pictures into the presenter's RGB surfaces through DXVA2
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "evr.hpp"

#include <mftransform.h>

#define EV_MAX_STREAMS 16

/* The zoom rectangle attribute evr.h names, defined here so the module needs no GUID library for it */
static const GUID EvZoomRect = { 0x7aaa1638, 0x1b7f, 0x4c93, { 0xbd, 0x89, 0x5b, 0x9c, 0x9f, 0xb6, 0xfc, 0xf0 } };

/* One input of the mixer; stream 0 is the reference stream and always exists */
struct EvMixerStream
{
    DWORD Id;
    DWORD ZOrder;
    MFVideoNormalizedRect OutputRect;
    RxComPtr<IMFMediaType> Type;
    RxComPtr<IMFSample> Pending;
    RxComPtr<IMFAttributes> Attributes;
};


class EvMixer final : public IMFTransform,
                      public IMFVideoDeviceID,
                      public IMFTopologyServiceLookupClient,
                      public IMFGetService,
                      public IMFVideoMixerControl2,
                      public IMFVideoProcessor,
                      public IMFVideoMixerBitmap,
                      public IMFVideoPositionMapper,
                      public IMFAttributes,
                      public IMFQualityAdvise
{
public:
    EvMixer();
    ~EvMixer();

    HRESULT
    Initialize(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IMFTransform */
    HRESULT STDMETHODCALLTYPE GetStreamLimits(_Out_ DWORD* InputMinimum, _Out_ DWORD* InputMaximum,
                                              _Out_ DWORD* OutputMinimum, _Out_ DWORD* OutputMaximum) override;
    HRESULT STDMETHODCALLTYPE GetStreamCount(_Out_ DWORD* Inputs, _Out_ DWORD* Outputs) override;
    HRESULT STDMETHODCALLTYPE GetStreamIDs(_In_ DWORD InputSize, _Out_writes_(InputSize) DWORD* InputIds,
                                           _In_ DWORD OutputSize, _Out_writes_(OutputSize) DWORD* OutputIds) override;
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(_In_ DWORD Id, _Out_ MFT_INPUT_STREAM_INFO* Info) override;
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(_In_ DWORD Id, _Out_ MFT_OUTPUT_STREAM_INFO* Info) override;
    HRESULT STDMETHODCALLTYPE GetAttributes(_Outptr_ IMFAttributes** Attributes) override;
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(_In_ DWORD Id, _Outptr_ IMFAttributes** Attributes) override;
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(_In_ DWORD Id, _Outptr_ IMFAttributes** Attributes) override;
    HRESULT STDMETHODCALLTYPE DeleteInputStream(_In_ DWORD Id) override;
    HRESULT STDMETHODCALLTYPE AddInputStreams(_In_ DWORD Count, _In_reads_(Count) DWORD* Ids) override;
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(_In_ DWORD Id, _In_ DWORD Index, _Outptr_ IMFMediaType** Type) override;
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(_In_ DWORD Id, _In_ DWORD Index, _Outptr_ IMFMediaType** Type) override;
    HRESULT STDMETHODCALLTYPE SetInputType(_In_ DWORD Id, _In_opt_ IMFMediaType* Type, _In_ DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE SetOutputType(_In_ DWORD Id, _In_opt_ IMFMediaType* Type, _In_ DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(_In_ DWORD Id, _Outptr_ IMFMediaType** Type) override;
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(_In_ DWORD Id, _Outptr_ IMFMediaType** Type) override;
    HRESULT STDMETHODCALLTYPE GetInputStatus(_In_ DWORD Id, _Out_ DWORD* Flags) override;
    HRESULT STDMETHODCALLTYPE GetOutputStatus(_Out_ DWORD* Flags) override;
    HRESULT STDMETHODCALLTYPE SetOutputBounds(_In_ LONGLONG Lower, _In_ LONGLONG Upper) override;
    HRESULT STDMETHODCALLTYPE ProcessEvent(_In_ DWORD Id, _In_opt_ IMFMediaEvent* Event) override;
    HRESULT STDMETHODCALLTYPE ProcessMessage(_In_ MFT_MESSAGE_TYPE Message, _In_ ULONG_PTR Param) override;
    HRESULT STDMETHODCALLTYPE ProcessInput(_In_ DWORD Id, _In_ IMFSample* Sample, _In_ DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE ProcessOutput(_In_ DWORD Flags, _In_ DWORD Count,
                                            _Inout_updates_(Count) MFT_OUTPUT_DATA_BUFFER* Buffers, _Out_ DWORD* Status) override;

    /* IMFVideoDeviceID */
    HRESULT STDMETHODCALLTYPE GetDeviceID(_Out_ IID* DeviceId) override;

    /* IMFTopologyServiceLookupClient */
    HRESULT STDMETHODCALLTYPE InitServicePointers(_In_ IMFTopologyServiceLookup* Lookup) override;
    HRESULT STDMETHODCALLTYPE ReleaseServicePointers(VOID) override;

    /* IMFGetService */
    HRESULT STDMETHODCALLTYPE GetService(_In_ REFGUID Service, _In_ REFIID Riid, _Outptr_ LPVOID* Object) override;

    /* IMFVideoMixerControl and IMFVideoMixerControl2 */
    HRESULT STDMETHODCALLTYPE SetStreamZOrder(_In_ DWORD Id, _In_ DWORD ZOrder) override;
    HRESULT STDMETHODCALLTYPE GetStreamZOrder(_In_ DWORD Id, _Out_ DWORD* ZOrder) override;
    HRESULT STDMETHODCALLTYPE SetStreamOutputRect(_In_ DWORD Id, _In_ const MFVideoNormalizedRect* Rect) override;
    HRESULT STDMETHODCALLTYPE GetStreamOutputRect(_In_ DWORD Id, _Out_ MFVideoNormalizedRect* Rect) override;
    HRESULT STDMETHODCALLTYPE SetMixingPrefs(_In_ DWORD Prefs) override;
    HRESULT STDMETHODCALLTYPE GetMixingPrefs(_Out_ DWORD* Prefs) override;

    /* IMFVideoProcessor */
    HRESULT STDMETHODCALLTYPE GetAvailableVideoProcessorModes(_Inout_ UINT* Count, _Outptr_ GUID** Modes) override;
    HRESULT STDMETHODCALLTYPE GetVideoProcessorCaps(_In_ LPGUID Mode, _Out_ DXVA2_VideoProcessorCaps* Caps) override;
    HRESULT STDMETHODCALLTYPE GetVideoProcessorMode(_Out_ LPGUID Mode) override;
    HRESULT STDMETHODCALLTYPE SetVideoProcessorMode(_In_ LPGUID Mode) override;
    HRESULT STDMETHODCALLTYPE GetProcAmpRange(_In_ DWORD Property, _Out_ DXVA2_ValueRange* Range) override;
    HRESULT STDMETHODCALLTYPE GetProcAmpValues(_In_ DWORD Flags, _Out_ DXVA2_ProcAmpValues* Values) override;
    HRESULT STDMETHODCALLTYPE SetProcAmpValues(_In_ DWORD Flags, _In_ DXVA2_ProcAmpValues* Values) override;
    HRESULT STDMETHODCALLTYPE GetFilteringRange(_In_ DWORD Property, _Out_ DXVA2_ValueRange* Range) override;
    HRESULT STDMETHODCALLTYPE GetFilteringValue(_In_ DWORD Property, _Out_ DXVA2_Fixed32* Value) override;
    HRESULT STDMETHODCALLTYPE SetFilteringValue(_In_ DWORD Property, _In_ DXVA2_Fixed32* Value) override;
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(_Out_ COLORREF* Color) override;
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(_In_ COLORREF Color) override;

    /* IMFVideoMixerBitmap */
    HRESULT STDMETHODCALLTYPE SetAlphaBitmap(_In_ const MFVideoAlphaBitmap* Bitmap) override;
    HRESULT STDMETHODCALLTYPE ClearAlphaBitmap(VOID) override;
    HRESULT STDMETHODCALLTYPE UpdateAlphaBitmapParameters(_In_ const MFVideoAlphaBitmapParams* Params) override;
    HRESULT STDMETHODCALLTYPE GetAlphaBitmapParameters(_Out_ MFVideoAlphaBitmapParams* Params) override;

    /* IMFVideoPositionMapper */
    HRESULT STDMETHODCALLTYPE MapOutputCoordinateToInputStream(_In_ float OutputX, _In_ float OutputY, _In_ DWORD OutputId,
                                                               _In_ DWORD InputId, _Out_ float* InputX,
                                                               _Out_ float* InputY) override;

    /* IMFAttributes */
    EV_FORWARD_ATTRIBUTES

    /* IMFQualityAdvise */
    HRESULT STDMETHODCALLTYPE SetDropMode(_In_ MF_QUALITY_DROP_MODE Mode) override;
    HRESULT STDMETHODCALLTYPE SetQualityLevel(_In_ MF_QUALITY_LEVEL Level) override;
    HRESULT STDMETHODCALLTYPE GetDropMode(_Out_ MF_QUALITY_DROP_MODE* Mode) override;
    HRESULT STDMETHODCALLTYPE GetQualityLevel(_Out_ MF_QUALITY_LEVEL* Level) override;
    HRESULT STDMETHODCALLTYPE DropTime(_In_ LONGLONG Amount) override;

private:
    EvMixerStream* FindStream(_In_ DWORD Id);
    HRESULT VideoService(_Outptr_ IDirectXVideoProcessorService** Service);
    HRESULT VideoDescription(_Out_ DXVA2_VideoDesc* Desc);
    HRESULT Blit(_In_ IMFSample* Input, _In_ IMFSample* Output);
    HRESULT InputSurface(_In_ IMFSample* Input, _In_ IDirect3DDevice9* Device, _Outptr_ IDirect3DSurface9** Surface);
    VOID RequestInput(VOID);

    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IMFAttributes> Inner;
    RxComPtr<IDirect3DDeviceManager9> Manager;
    RxComPtr<IMediaEventSink> EventSink;
    RxComPtr<IDirectXVideoProcessor> Processor;
    RxComPtr<IDirect3DSurface9> Upload;
    RxComPtr<IMFMediaType> OutputType;
    std::vector<EvMixerStream> Streams;
    GUID Mode = DXVA2_VideoProcProgressiveDevice;
    DXVA2_ProcAmpValues ProcAmp = {};
    DXVA2_Fixed32 Filters[8] = {};
    COLORREF Background = RGB(0, 0, 0);
    DWORD MixingPrefs = 0;
    MF_QUALITY_DROP_MODE DropMode = MF_DROP_MODE_NONE;
    MF_QUALITY_LEVEL QualityLevel = MF_QUALITY_NORMAL;
    BOOLEAN HasBitmap = FALSE;
    BOOLEAN Streaming = FALSE;
    MFVideoAlphaBitmapParams BitmapParams = {};
};

/* The renderer feeds an input only after the mixer asks for it with EC_SAMPLE_NEEDED */
VOID
EvMixer::RequestInput(VOID)
{
    RxComPtr<IMediaEventSink> Target;
    std::vector<DWORD> Wanted;

    EnterCriticalSection(&Lock);
    if (Streaming && OutputType.Get() != nullptr)
    {
        for (const EvMixerStream& Stream : Streams)
        {
            if (Stream.Type.Get() != nullptr && Stream.Pending.Get() == nullptr)
                Wanted.push_back(Stream.Id);
        }
        Target = EventSink;
    }
    LeaveCriticalSection(&Lock);
    if (Target.Get() == nullptr)
        return;
    for (DWORD Id : Wanted)
        Target->Notify(EC_SAMPLE_NEEDED, Id, 0);
}

EvMixer::EvMixer()
{
    EvMixerStream Reference = {};

    InitializeCriticalSection(&Lock);
    Reference.OutputRect = { 0.0f, 0.0f, 1.0f, 1.0f };
    Streams.push_back(Reference);
    ProcAmp.Contrast = DXVA2FloatToFixed(1.0f);
    ProcAmp.Saturation = DXVA2FloatToFixed(1.0f);
    EvModuleLock();
}

EvMixer::~EvMixer()
{
    DeleteCriticalSection(&Lock);
    EvModuleUnlock();
}

/* Each input asks for one sample at a time; the mixer itself starts with no zoom */
HRESULT
EvMixer::Initialize(VOID)
{
    static const MFVideoNormalizedRect Whole = { 0.0f, 0.0f, 1.0f, 1.0f };
    HRESULT hr;

    hr = MFCreateAttributes(Inner.Put(), 2);
    if (SUCCEEDED(hr))
        hr = Inner->SetBlob(EvZoomRect, reinterpret_cast<const UINT8*>(&Whole), sizeof(Whole));
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(Streams[0].Attributes.Put(), 1);
    if (SUCCEEDED(hr))
        hr = Streams[0].Attributes->SetUINT32(MF_SA_REQUIRED_SAMPLE_COUNT, 1);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == IID_IUnknown || Riid == __uuidof(IMFTransform))
        *Object = static_cast<IMFTransform*>(this);
    else if (Riid == __uuidof(IMFVideoDeviceID))
        *Object = static_cast<IMFVideoDeviceID*>(this);
    else if (Riid == __uuidof(IMFTopologyServiceLookupClient))
        *Object = static_cast<IMFTopologyServiceLookupClient*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFVideoMixerControl) || Riid == __uuidof(IMFVideoMixerControl2))
        *Object = static_cast<IMFVideoMixerControl2*>(this);
    else if (Riid == __uuidof(IMFVideoProcessor))
        *Object = static_cast<IMFVideoProcessor*>(this);
    else if (Riid == __uuidof(IMFVideoMixerBitmap))
        *Object = static_cast<IMFVideoMixerBitmap*>(this);
    else if (Riid == __uuidof(IMFVideoPositionMapper))
        *Object = static_cast<IMFVideoPositionMapper*>(this);
    else if (Riid == __uuidof(IMFAttributes))
        *Object = static_cast<IMFAttributes*>(this);
    else if (Riid == __uuidof(IMFQualityAdvise))
        *Object = static_cast<IMFQualityAdvise*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
EvMixer::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
EvMixer::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

EvMixerStream*
EvMixer::FindStream(
    _In_ DWORD Id)
{
    for (EvMixerStream& Stream : Streams)
    {
        if (Stream.Id == Id)
            return &Stream;
    }
    return nullptr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetStreamLimits(
    _Out_ DWORD* InputMinimum,
    _Out_ DWORD* InputMaximum,
    _Out_ DWORD* OutputMinimum,
    _Out_ DWORD* OutputMaximum)
{
    if (InputMinimum == nullptr || InputMaximum == nullptr || OutputMinimum == nullptr || OutputMaximum == nullptr)
        return E_POINTER;
    *InputMinimum = 1;
    *InputMaximum = EV_MAX_STREAMS;
    *OutputMinimum = 1;
    *OutputMaximum = 1;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetStreamCount(
    _Out_ DWORD* Inputs,
    _Out_ DWORD* Outputs)
{
    if (Inputs == nullptr || Outputs == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Inputs = static_cast<DWORD>(Streams.size());
    LeaveCriticalSection(&Lock);
    *Outputs = 1;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetStreamIDs(
    _In_ DWORD InputSize,
    _Out_writes_(InputSize) DWORD* InputIds,
    _In_ DWORD OutputSize,
    _Out_writes_(OutputSize) DWORD* OutputIds)
{
    DWORD Index;
    HRESULT hr = S_OK;

    if (InputIds == nullptr || OutputIds == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (InputSize < Streams.size() || OutputSize < 1)
    {
        hr = MF_E_BUFFERTOOSMALL;
    }
    else
    {
        for (Index = 0; Index < Streams.size(); Index++)
            InputIds[Index] = Streams[Index].Id;
        OutputIds[0] = 0;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetInputStreamInfo(
    _In_ DWORD Id,
    _Out_ MFT_INPUT_STREAM_INFO* Info)
{
    HRESULT hr = S_OK;

    if (Info == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (FindStream(Id) == nullptr)
    {
        hr = MF_E_INVALIDSTREAMNUMBER;
    }
    else
    {
        ZeroMemory(Info, sizeof(*Info));
        Info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE | MFT_INPUT_STREAM_HOLDS_BUFFERS;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetOutputStreamInfo(
    _In_ DWORD Id,
    _Out_ MFT_OUTPUT_STREAM_INFO* Info)
{
    if (Info == nullptr)
        return E_POINTER;
    if (Id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    ZeroMemory(Info, sizeof(*Info));
    Info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                    MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetAttributes(
    _Outptr_ IMFAttributes** Attributes)
{
    if (Attributes == nullptr)
        return E_POINTER;
    *Attributes = Inner.Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetInputStreamAttributes(
    _In_ DWORD Id,
    _Outptr_ IMFAttributes** Attributes)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Attributes == nullptr)
        return E_POINTER;
    *Attributes = nullptr;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else
        *Attributes = Stream->Attributes.Copy();
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetOutputStreamAttributes(
    _In_ DWORD Id,
    _Outptr_ IMFAttributes** Attributes)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::DeleteInputStream(
    _In_ DWORD Id)
{
    HRESULT hr = MF_E_INVALIDSTREAMNUMBER;
    SIZE_T Index;

    EnterCriticalSection(&Lock);
    for (Index = 1; Index < Streams.size(); Index++)
    {
        if (Streams[Index].Id == Id)
        {
            Streams.erase(Streams.begin() + Index);
            hr = S_OK;
            break;
        }
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::AddInputStreams(
    _In_ DWORD Count,
    _In_reads_(Count) DWORD* Ids)
{
    DWORD Index;
    DWORD Other;
    HRESULT hr = S_OK;

    if (Ids == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (Streams.size() + Count > EV_MAX_STREAMS)
        hr = E_INVALIDARG;
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        if (Ids[Index] == 0 || FindStream(Ids[Index]) != nullptr)
            hr = E_INVALIDARG;
        for (Other = 0; Other < Index; Other++)
        {
            if (Ids[Other] == Ids[Index])
                hr = E_INVALIDARG;
        }
    }
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
    {
        EvMixerStream Stream = {};

        Stream.Id = Ids[Index];
        Stream.ZOrder = static_cast<DWORD>(Streams.size());
        Stream.OutputRect = { 0.0f, 0.0f, 1.0f, 1.0f };
        hr = MFCreateAttributes(Stream.Attributes.Put(), 1);
        if (SUCCEEDED(hr))
            hr = Stream.Attributes->SetUINT32(MF_SA_REQUIRED_SAMPLE_COUNT, 1);
        if (SUCCEEDED(hr))
            Streams.push_back(Stream);
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetInputAvailableType(
    _In_ DWORD Id,
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    return E_NOTIMPL;
}

/* The visible part of the reference picture, which is the size of every output picture */
static
VOID
EvPictureArea(
    _In_ IMFMediaType* Type,
    _Out_ RECT* Area)
{
    MFVideoArea Aperture;
    UINT32 Width = 0;
    UINT32 Height = 0;

    MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
    SetRect(Area, 0, 0, Width, Height);
    if ((SUCCEEDED(Type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&Aperture), sizeof(Aperture), nullptr)) ||
         SUCCEEDED(Type->GetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&Aperture), sizeof(Aperture), nullptr))) &&
        Aperture.Area.cx > 0 && Aperture.Area.cy > 0)
    {
        SetRect(Area, Aperture.OffsetX.value, Aperture.OffsetY.value, Aperture.OffsetX.value + Aperture.Area.cx,
                Aperture.OffsetY.value + Aperture.Area.cy);
    }
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetOutputAvailableType(
    _In_ DWORD Id,
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    static const GUID* Subtypes[] = { &MFVideoFormat_RGB32, &MFVideoFormat_ARGB32 };
    RxComPtr<IMFMediaType> Offer;
    RxComPtr<IMFMediaType> Input;
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    RECT Area;
    UINT32 Width;
    UINT32 Height;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    EnterCriticalSection(&Lock);
    Input = Streams[0].Type;
    LeaveCriticalSection(&Lock);
    if (Input.Get() == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (Index >= _countof(Subtypes))
        return MF_E_NO_MORE_TYPES;

    EvPictureArea(Input.Get(), &Area);
    Width = Area.right - Area.left;
    Height = Area.bottom - Area.top;
    hr = MFCreateMediaType(Offer.Put());
    if (FAILED(hr))
        return hr;
    Offer->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Offer->SetGUID(MF_MT_SUBTYPE, *Subtypes[Index]);
    MFSetAttributeSize(Offer.Get(), MF_MT_FRAME_SIZE, Width, Height);
    if (SUCCEEDED(MFGetAttributeRatio(Input.Get(), MF_MT_PIXEL_ASPECT_RATIO, &Numerator, &Denominator)) && Numerator != 0)
        MFSetAttributeRatio(Offer.Get(), MF_MT_PIXEL_ASPECT_RATIO, Numerator, Denominator);
    else
        MFSetAttributeRatio(Offer.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(MFGetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, &Numerator, &Denominator)) && Numerator != 0)
        MFSetAttributeRatio(Offer.Get(), MF_MT_FRAME_RATE, Numerator, Denominator);
    Offer->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    Offer->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    Offer->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    Offer->SetUINT32(MF_MT_SAMPLE_SIZE, Width * Height * 4);
    Offer->SetUINT32(MF_MT_DEFAULT_STRIDE, Width * 4);
    Offer->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
    *Type = Offer.Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetInputType(
    _In_ DWORD Id,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    EvMixerStream* Stream;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 Width = 0;
    UINT32 Height = 0;
    HRESULT hr = S_OK;

    if (Type != nullptr)
    {
        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video ||
            FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) ||
            memcmp(&Subtype.Data2, &MFVideoFormat_Base.Data2, sizeof(GUID) - sizeof(Subtype.Data1)) != 0 ||
            !EvIsMixerInputFormat(Subtype.Data1) ||
            FAILED(MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height)) || Width == 0 || Height == 0)
        {
            return MF_E_INVALIDMEDIATYPE;
        }
    }

    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else if (Id != 0 && Type != nullptr && Streams[0].Type.Get() == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (Stream->Pending.Get() != nullptr && !(Flags & MFT_SET_TYPE_TEST_ONLY))
        hr = MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
    if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
    {
        Stream->Type = Type;
        if (Id == 0)
        {
            OutputType.Reset();
            Processor.Reset();
            Upload.Reset();
        }
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetOutputType(
    _In_ DWORD Id,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    RxComPtr<IMFMediaType> Expected;
    GUID Subtype = GUID_NULL;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 WantWidth = 0;
    UINT32 WantHeight = 0;
    HRESULT hr;

    if (Id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (Type == nullptr)
    {
        if (!(Flags & MFT_SET_TYPE_TEST_ONLY))
        {
            EnterCriticalSection(&Lock);
            OutputType.Reset();
            LeaveCriticalSection(&Lock);
        }
        return S_OK;
    }

    hr = GetOutputAvailableType(0, 0, Expected.Put());
    if (FAILED(hr))
        return hr;
    MFGetAttributeSize(Expected.Get(), MF_MT_FRAME_SIZE, &WantWidth, &WantHeight);
    if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) ||
        (Subtype != MFVideoFormat_RGB32 && Subtype != MFVideoFormat_ARGB32) ||
        FAILED(MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height)) || Width != WantWidth || Height != WantHeight)
    {
        return MF_E_INVALIDMEDIATYPE;
    }
    if (!(Flags & MFT_SET_TYPE_TEST_ONLY))
    {
        EnterCriticalSection(&Lock);
        OutputType = Type;
        Processor.Reset();
        LeaveCriticalSection(&Lock);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetInputCurrentType(
    _In_ DWORD Id,
    _Outptr_ IMFMediaType** Type)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else if (Stream->Type.Get() == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else
        *Type = Stream->Type.Copy();
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetOutputCurrentType(
    _In_ DWORD Id,
    _Outptr_ IMFMediaType** Type)
{
    HRESULT hr = S_OK;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (Id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    EnterCriticalSection(&Lock);
    if (OutputType.Get() == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else
        *Type = OutputType.Copy();
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetInputStatus(
    _In_ DWORD Id,
    _Out_ DWORD* Flags)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else
        *Flags = Stream->Pending.Get() == nullptr ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    if (Flags == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Flags = Streams[0].Pending.Get() != nullptr ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetOutputBounds(
    _In_ LONGLONG Lower,
    _In_ LONGLONG Upper)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ProcessEvent(
    _In_ DWORD Id,
    _In_opt_ IMFMediaEvent* Event)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    BOOLEAN Request = FALSE;
    HRESULT hr = S_OK;

    EnterCriticalSection(&Lock);
    switch (Message)
    {
        case MFT_MESSAGE_COMMAND_FLUSH:
            for (EvMixerStream& Stream : Streams)
                Stream.Pending.Reset();
            Request = TRUE;
            break;

        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
            Streaming = TRUE;
            Request = TRUE;
            break;

        case MFT_MESSAGE_NOTIFY_END_STREAMING:
            Streaming = FALSE;
            break;

        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            Request = TRUE;
            break;

        case MFT_MESSAGE_SET_D3D_MANAGER:
        {
            RxComPtr<IDirect3DDeviceManager9> NewManager;

            if (Param != 0)
                hr = reinterpret_cast<IUnknown*>(Param)->QueryInterface(IID_PPV_ARGS(NewManager.Put()));
            if (SUCCEEDED(hr))
            {
                Manager = NewManager;
                Processor.Reset();
                Upload.Reset();
            }
            break;
        }

        default:
            break;
    }
    LeaveCriticalSection(&Lock);
    if (Request)
        RequestInput();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ProcessInput(
    _In_ DWORD Id,
    _In_ IMFSample* Sample,
    _In_ DWORD Flags)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Sample == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else if (Stream->Type.Get() == nullptr || OutputType.Get() == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (Stream->Pending.Get() != nullptr)
        hr = MF_E_NOTACCEPTING;
    else
        Stream->Pending = Sample;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
EvMixer::VideoService(
    _Outptr_ IDirectXVideoProcessorService** Service)
{
    HANDLE Handle = nullptr;
    HRESULT hr;

    *Service = nullptr;
    if (Manager.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    hr = Manager->OpenDeviceHandle(&Handle);
    if (SUCCEEDED(hr))
    {
        hr = Manager->GetVideoService(Handle, IID_PPV_ARGS(Service));
        Manager->CloseDeviceHandle(Handle);
    }
    return hr;
}

/* Describes the reference stream the way DXVA2 wants it, filling in what the media type leaves out */
HRESULT
EvMixer::VideoDescription(
    _Out_ DXVA2_VideoDesc* Desc)
{
    IMFMediaType* Type = Streams[0].Type.Get();
    GUID Subtype = GUID_NULL;
    UINT32 Value;
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    UINT32 Width = 0;
    UINT32 Height = 0;

    ZeroMemory(Desc, sizeof(*Desc));
    if (Type == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
    Desc->SampleWidth = Width;
    Desc->SampleHeight = Height;
    Desc->Format = static_cast<D3DFORMAT>(Subtype.Data1);
    Desc->SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
    Desc->SampleFormat.VideoChromaSubsampling = SUCCEEDED(Type->GetUINT32(MF_MT_VIDEO_CHROMA_SITING, &Value))
                                                    ? Value : DXVA2_VideoChromaSubsampling_MPEG2;
    if (SUCCEEDED(Type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &Value)) && Value != MFNominalRange_Unknown)
        Desc->SampleFormat.NominalRange = Value;
    else
        Desc->SampleFormat.NominalRange = MFIsFormatYUV(Subtype.Data1) ? DXVA2_NominalRange_16_235 : DXVA2_NominalRange_0_255;
    if (SUCCEEDED(Type->GetUINT32(MF_MT_YUV_MATRIX, &Value)) && Value != MFVideoTransferMatrix_Unknown)
        Desc->SampleFormat.VideoTransferMatrix = Value;
    else
        Desc->SampleFormat.VideoTransferMatrix = Width > 1024 || Height > 576 ? DXVA2_VideoTransferMatrix_BT709
                                                                              : DXVA2_VideoTransferMatrix_BT601;
    Desc->SampleFormat.VideoLighting = DXVA2_VideoLighting_dim;
    Desc->SampleFormat.VideoPrimaries = SUCCEEDED(Type->GetUINT32(MF_MT_VIDEO_PRIMARIES, &Value)) && Value != 0
                                            ? Value : DXVA2_VideoPrimaries_BT709;
    Desc->SampleFormat.VideoTransferFunction = SUCCEEDED(Type->GetUINT32(MF_MT_TRANSFER_FUNCTION, &Value)) && Value != 0
                                                   ? Value : DXVA2_VideoTransFunc_709;
    if (SUCCEEDED(MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Numerator, &Denominator)) && Numerator != 0)
    {
        Desc->InputSampleFreq.Numerator = Numerator;
        Desc->InputSampleFreq.Denominator = Denominator;
        Desc->OutputFrameFreq = Desc->InputSampleFreq;
    }
    return S_OK;
}

/* Decoders that return system memory pictures get them copied into a surface first */
HRESULT
EvMixer::InputSurface(
    _In_ IMFSample* Input,
    _In_ IDirect3DDevice9* Device,
    _Outptr_ IDirect3DSurface9** Surface)
{
    RxComPtr<IMFMediaBuffer> Buffer;
    RxComPtr<IMF2DBuffer> Planar;
    D3DSURFACE_DESC SurfaceDesc;
    D3DLOCKED_RECT Locked;
    DXVA2_VideoDesc Desc;
    BYTE* Data = nullptr;
    LONG Pitch = 0;
    DWORD Length = 0;
    UINT RowBytes;
    HRESULT hr;

    if (SUCCEEDED(EvSampleSurface(Input, Surface)))
        return S_OK;

    VideoDescription(&Desc);
    if (Upload.Get() != nullptr)
    {
        Upload->GetDesc(&SurfaceDesc);
        if (SurfaceDesc.Width != Desc.SampleWidth || SurfaceDesc.Height != Desc.SampleHeight || SurfaceDesc.Format != Desc.Format)
            Upload.Reset();
    }
    if (Upload.Get() == nullptr)
    {
        hr = Device->CreateOffscreenPlainSurface(Desc.SampleWidth, Desc.SampleHeight, Desc.Format, D3DPOOL_DEFAULT,
                                                 Upload.Put(), nullptr);
        if (FAILED(hr))
            return hr;
    }

    hr = Input->ConvertToContiguousBuffer(Buffer.Put());
    if (FAILED(hr))
        return hr;
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(Planar.Put()))))
        hr = Planar->Lock2D(&Data, &Pitch);
    else
        hr = Buffer->Lock(&Data, nullptr, &Length);
    if (FAILED(hr))
        return hr;

    switch (static_cast<DWORD>(Desc.Format))
    {
        case MAKEFOURCC('N', 'V', '1', '2'):
            RowBytes = Desc.SampleWidth;
            break;
        case MAKEFOURCC('Y', 'U', 'Y', '2'):
        case MAKEFOURCC('U', 'Y', 'V', 'Y'):
            RowBytes = Desc.SampleWidth * 2;
            break;
        default:
            RowBytes = Desc.SampleWidth * 4;
            break;
    }
    if (Planar.Get() == nullptr)
        Pitch = static_cast<LONG>(RowBytes);

    hr = Upload->LockRect(&Locked, nullptr, D3DLOCK_DISCARD);
    if (SUCCEEDED(hr))
    {
        BYTE* Target = static_cast<BYTE*>(Locked.pBits);

        MFCopyImage(Target, Locked.Pitch, Data, Pitch, RowBytes, Desc.SampleHeight);
        if (Desc.Format == static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2')))
        {
            MFCopyImage(Target + static_cast<SIZE_T>(Locked.Pitch) * Desc.SampleHeight, Locked.Pitch,
                        Data + static_cast<SIZE_T>(Pitch) * Desc.SampleHeight, Pitch, RowBytes, Desc.SampleHeight / 2);
        }
        Upload->UnlockRect();
    }
    if (Planar.Get() != nullptr)
        Planar->Unlock2D();
    else
        Buffer->Unlock();
    if (FAILED(hr))
        return hr;
    *Surface = Upload.Copy();
    return S_OK;
}

/* Converts an RGB background color into the studio range Y'CbCr DXVA2 expects */
static
DXVA2_AYUVSample16
EvBackgroundSample(
    _In_ COLORREF Color)
{
    DXVA2_AYUVSample16 Sample;
    float Red = GetRValue(Color);
    float Green = GetGValue(Color);
    float Blue = GetBValue(Color);
    float Luma = 16.0f + (65.481f * Red + 128.553f * Green + 24.966f * Blue) / 255.0f;
    float Cb = 128.0f + (-37.797f * Red - 74.203f * Green + 112.0f * Blue) / 255.0f;
    float Cr = 128.0f + (112.0f * Red - 93.786f * Green - 18.214f * Blue) / 255.0f;

    Sample.Y = static_cast<USHORT>(Luma * 256.0f);
    Sample.Cb = static_cast<USHORT>(Cb * 256.0f);
    Sample.Cr = static_cast<USHORT>(Cr * 256.0f);
    Sample.Alpha = 0xFFFF;
    return Sample;
}

HRESULT
EvMixer::Blit(
    _In_ IMFSample* Input,
    _In_ IMFSample* Output)
{
    RxComPtr<IDirect3DSurface9> Source;
    RxComPtr<IDirect3DSurface9> Target;
    DXVA2_VideoProcessBltParams Params = {};
    DXVA2_VideoSample Picture = {};
    DXVA2_VideoDesc Desc;
    D3DSURFACE_DESC TargetDesc;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    RECT Area;
    HRESULT hr;

    if (Manager.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    hr = EvSampleSurface(Output, Target.Put());
    if (FAILED(hr))
        return hr;
    Target->GetDesc(&TargetDesc);

    EvDeviceLock Device(Manager.Get());
    hr = Device.Status();
    if (FAILED(hr))
        return hr;
    hr = InputSurface(Input, Device.Device, Source.Put());
    if (FAILED(hr))
        return hr;

    VideoDescription(&Desc);
    if (Processor.Get() == nullptr)
    {
        RxComPtr<IDirectXVideoProcessorService> Service;

        hr = VideoService(Service.Put());
        if (SUCCEEDED(hr))
            hr = Service->CreateVideoProcessor(Mode, &Desc, TargetDesc.Format, 0, Processor.Put());
        if (FAILED(hr) && Mode != DXVA2_VideoProcProgressiveDevice)
            hr = Service->CreateVideoProcessor(DXVA2_VideoProcProgressiveDevice, &Desc, TargetDesc.Format, 0, Processor.Put());
    }

    Input->GetSampleTime(&Time);
    Input->GetSampleDuration(&Duration);
    EvPictureArea(Streams[0].Type.Get(), &Area);

    /* A device without a DXVA2 video processor still converts and scales through StretchRect */
    if (Processor.Get() == nullptr)
    {
        Device.Device->ColorFill(Target.Get(), nullptr,
                                 D3DCOLOR_XRGB(GetRValue(Background), GetGValue(Background), GetBValue(Background)));
        return Device.Device->StretchRect(Source.Get(), &Area, Target.Get(), nullptr, D3DTEXF_LINEAR);
    }

    Params.TargetFrame = Time;
    SetRect(&Params.TargetRect, 0, 0, TargetDesc.Width, TargetDesc.Height);
    Params.ConstrictionSize.cx = TargetDesc.Width;
    Params.ConstrictionSize.cy = TargetDesc.Height;
    Params.BackgroundColor = EvBackgroundSample(Background);

    /* An unspecified destination format gives full range RGB, as the default EVR mixer produces */
    Params.DestFormat.value = 0;
    Params.ProcAmpValues = ProcAmp;
    Params.Alpha = DXVA2_Fixed32OpaqueAlpha();

    Picture.Start = Time;
    Picture.End = Time + Duration;
    Picture.SampleFormat = Desc.SampleFormat;
    Picture.SrcSurface = Source.Get();
    Picture.SrcRect = Area;
    Picture.DstRect = Params.TargetRect;
    Picture.PlanarAlpha = DXVA2_Fixed32OpaqueAlpha();
    return Processor->VideoProcessBlt(Target.Get(), &Params, &Picture, 1, nullptr);
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD Count,
    _Inout_updates_(Count) MFT_OUTPUT_DATA_BUFFER* Buffers,
    _Out_ DWORD* Status)
{
    RxComPtr<IMFSample> Input;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    UINT32 Discontinuity = 0;
    HRESULT hr;

    if (Buffers == nullptr || Status == nullptr)
        return E_POINTER;
    *Status = 0;
    if (Count != 1 || Buffers[0].dwStreamID != 0)
        return E_INVALIDARG;
    Buffers[0].dwStatus = 0;

    EnterCriticalSection(&Lock);
    if (OutputType.Get() == nullptr)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    Input = Streams[0].Pending;
    if (Input.Get() == nullptr)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_TRANSFORM_NEED_MORE_INPUT;
    }
    if (Buffers[0].pSample == nullptr)
    {
        LeaveCriticalSection(&Lock);
        return E_INVALIDARG;
    }

    hr = Blit(Input.Get(), Buffers[0].pSample);
    if (SUCCEEDED(hr))
    {
        Input->GetSampleTime(&Time);
        Input->GetSampleDuration(&Duration);
        Buffers[0].pSample->SetSampleTime(Time);
        Buffers[0].pSample->SetSampleDuration(Duration);
        if (SUCCEEDED(Input->GetUINT32(MFSampleExtension_Discontinuity, &Discontinuity)))
            Buffers[0].pSample->SetUINT32(MFSampleExtension_Discontinuity, Discontinuity);
    }
    for (EvMixerStream& Stream : Streams)
        Stream.Pending.Reset();
    LeaveCriticalSection(&Lock);
    RequestInput();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetDeviceID(
    _Out_ IID* DeviceId)
{
    if (DeviceId == nullptr)
        return E_POINTER;
    *DeviceId = __uuidof(IDirect3DDevice9);
    return S_OK;
}

/* The device manager comes from the presenter, through the renderer's service lookup */
HRESULT
STDMETHODCALLTYPE
EvMixer::InitServicePointers(
    _In_ IMFTopologyServiceLookup* Lookup)
{
    RxComPtr<IDirect3DDeviceManager9> Found;
    RxComPtr<IMediaEventSink> Sink;
    DWORD Objects = 1;
    HRESULT hr;

    if (Lookup == nullptr)
        return E_POINTER;
    hr = Lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL, 0, MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(Found.Put()), &Objects);
    if (FAILED(hr))
        return hr;
    Objects = 1;
    hr = Lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL, 0, MR_VIDEO_RENDER_SERVICE, IID_PPV_ARGS(Sink.Put()), &Objects);
    if (FAILED(hr))
        return hr;
    EnterCriticalSection(&Lock);
    EventSink = Sink;
    if (Manager.Get() != Found.Get())
    {
        Manager = Found;
        Processor.Reset();
        Upload.Reset();
    }
    LeaveCriticalSection(&Lock);

    /* With a device the mixer takes Direct3D surfaces, which tells the renderer to hand decoders the device */
    Inner->SetUINT32(MF_SA_D3D_AWARE, TRUE);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ReleaseServicePointers(VOID)
{
    EnterCriticalSection(&Lock);
    Processor.Reset();
    Upload.Reset();
    Manager.Reset();
    EventSink.Reset();
    Streaming = FALSE;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IDirect3DDeviceManager9> Current;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Service == MR_VIDEO_MIXER_SERVICE)
    {
        if (Riid == __uuidof(IMFVideoMixerControl) || Riid == __uuidof(IMFVideoMixerControl2) ||
            Riid == __uuidof(IMFVideoProcessor) || Riid == __uuidof(IMFVideoMixerBitmap) ||
            Riid == __uuidof(IMFVideoPositionMapper))
        {
            return QueryInterface(Riid, Object);
        }
        return E_NOINTERFACE;
    }
    if (Service == MR_VIDEO_ACCELERATION_SERVICE)
    {
        EnterCriticalSection(&Lock);
        Current = Manager;
        LeaveCriticalSection(&Lock);
        if (Current.Get() == nullptr)
            return MF_E_UNSUPPORTED_SERVICE;
        return Current->QueryInterface(Riid, Object);
    }
    return MF_E_UNSUPPORTED_SERVICE;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetStreamZOrder(
    _In_ DWORD Id,
    _In_ DWORD ZOrder)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else if (ZOrder >= Streams.size() || (Id == 0 && ZOrder != 0) || (Id != 0 && ZOrder == 0))
        hr = E_INVALIDARG;
    else
        Stream->ZOrder = ZOrder;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetStreamZOrder(
    _In_ DWORD Id,
    _Out_ DWORD* ZOrder)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (ZOrder == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else
        *ZOrder = Stream->ZOrder;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetStreamOutputRect(
    _In_ DWORD Id,
    _In_ const MFVideoNormalizedRect* Rect)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Rect == nullptr)
        return E_POINTER;
    if (Rect->left > Rect->right || Rect->top > Rect->bottom || Rect->left < 0 || Rect->top < 0 || Rect->right > 1 ||
        Rect->bottom > 1)
    {
        return E_INVALIDARG;
    }
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else
        Stream->OutputRect = *Rect;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetStreamOutputRect(
    _In_ DWORD Id,
    _Out_ MFVideoNormalizedRect* Rect)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (Rect == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    Stream = FindStream(Id);
    if (Stream == nullptr)
        hr = MF_E_INVALIDSTREAMNUMBER;
    else
        *Rect = Stream->OutputRect;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetMixingPrefs(
    _In_ DWORD Prefs)
{
    EnterCriticalSection(&Lock);
    MixingPrefs = Prefs;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetMixingPrefs(
    _Out_ DWORD* Prefs)
{
    if (Prefs == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Prefs = MixingPrefs;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetAvailableVideoProcessorModes(
    _Inout_ UINT* Count,
    _Outptr_ GUID** Modes)
{
    RxComPtr<IDirectXVideoProcessorService> Service;
    DXVA2_VideoDesc Desc;
    HRESULT hr;

    if (Count == nullptr || Modes == nullptr)
        return E_POINTER;
    *Modes = nullptr;
    *Count = 0;
    EnterCriticalSection(&Lock);
    hr = VideoDescription(&Desc);
    if (SUCCEEDED(hr))
        hr = VideoService(Service.Put());
    LeaveCriticalSection(&Lock);
    if (SUCCEEDED(hr))
        hr = Service->GetVideoProcessorDeviceGuids(&Desc, Count, Modes);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetVideoProcessorCaps(
    _In_ LPGUID Device,
    _Out_ DXVA2_VideoProcessorCaps* Caps)
{
    RxComPtr<IDirectXVideoProcessorService> Service;
    DXVA2_VideoDesc Desc;
    HRESULT hr;

    if (Device == nullptr || Caps == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    hr = VideoDescription(&Desc);
    if (SUCCEEDED(hr))
        hr = VideoService(Service.Put());
    LeaveCriticalSection(&Lock);
    if (SUCCEEDED(hr))
        hr = Service->GetVideoProcessorCaps(*Device, &Desc, D3DFMT_X8R8G8B8, Caps);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetVideoProcessorMode(
    _Out_ LPGUID Device)
{
    if (Device == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Device = Mode;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetVideoProcessorMode(
    _In_ LPGUID Device)
{
    if (Device == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    Mode = *Device;
    Processor.Reset();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetProcAmpRange(
    _In_ DWORD Property,
    _Out_ DXVA2_ValueRange* Range)
{
    RxComPtr<IDirectXVideoProcessorService> Service;
    DXVA2_VideoDesc Desc;
    HRESULT hr;

    if (Range == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    hr = VideoDescription(&Desc);
    if (SUCCEEDED(hr))
        hr = VideoService(Service.Put());
    LeaveCriticalSection(&Lock);
    if (SUCCEEDED(hr))
        hr = Service->GetProcAmpRange(Mode, &Desc, D3DFMT_X8R8G8B8, Property, Range);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetProcAmpValues(
    _In_ DWORD Flags,
    _Out_ DXVA2_ProcAmpValues* Values)
{
    if (Values == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Values = ProcAmp;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetProcAmpValues(
    _In_ DWORD Flags,
    _In_ DXVA2_ProcAmpValues* Values)
{
    if (Values == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (Flags & DXVA2_ProcAmp_Brightness)
        ProcAmp.Brightness = Values->Brightness;
    if (Flags & DXVA2_ProcAmp_Contrast)
        ProcAmp.Contrast = Values->Contrast;
    if (Flags & DXVA2_ProcAmp_Hue)
        ProcAmp.Hue = Values->Hue;
    if (Flags & DXVA2_ProcAmp_Saturation)
        ProcAmp.Saturation = Values->Saturation;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetFilteringRange(
    _In_ DWORD Property,
    _Out_ DXVA2_ValueRange* Range)
{
    RxComPtr<IDirectXVideoProcessorService> Service;
    DXVA2_VideoDesc Desc;
    HRESULT hr;

    if (Range == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    hr = VideoDescription(&Desc);
    if (SUCCEEDED(hr))
        hr = VideoService(Service.Put());
    LeaveCriticalSection(&Lock);
    if (SUCCEEDED(hr))
        hr = Service->GetFilterPropertyRange(Mode, &Desc, D3DFMT_X8R8G8B8, Property, Range);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetFilteringValue(
    _In_ DWORD Property,
    _Out_ DXVA2_Fixed32* Value)
{
    if (Value == nullptr)
        return E_POINTER;
    if (Property < DXVA2_NoiseFilterLumaLevel || Property > DXVA2_DetailFilterChromaRadius)
        return E_INVALIDARG;
    EnterCriticalSection(&Lock);
    *Value = Filters[Property - DXVA2_NoiseFilterLumaLevel];
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetFilteringValue(
    _In_ DWORD Property,
    _In_ DXVA2_Fixed32* Value)
{
    if (Value == nullptr)
        return E_POINTER;
    if (Property < DXVA2_NoiseFilterLumaLevel || Property > DXVA2_DetailFilterChromaRadius)
        return E_INVALIDARG;
    EnterCriticalSection(&Lock);
    Filters[Property - DXVA2_NoiseFilterLumaLevel] = *Value;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetBackgroundColor(
    _Out_ COLORREF* Color)
{
    if (Color == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Color = Background;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetBackgroundColor(
    _In_ COLORREF Color)
{
    EnterCriticalSection(&Lock);
    Background = Color;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

/* The alpha bitmap is kept but not yet blended into the output */
HRESULT
STDMETHODCALLTYPE
EvMixer::SetAlphaBitmap(
    _In_ const MFVideoAlphaBitmap* Bitmap)
{
    if (Bitmap == nullptr)
        return E_POINTER;
    RX_UNIMPLEMENTED();
    EnterCriticalSection(&Lock);
    HasBitmap = TRUE;
    BitmapParams = Bitmap->params;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::ClearAlphaBitmap(VOID)
{
    EnterCriticalSection(&Lock);
    HasBitmap = FALSE;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::UpdateAlphaBitmapParameters(
    _In_ const MFVideoAlphaBitmapParams* Params)
{
    HRESULT hr = S_OK;

    if (Params == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (!HasBitmap)
        hr = MF_E_NOT_INITIALIZED;
    else
        BitmapParams = *Params;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetAlphaBitmapParameters(
    _Out_ MFVideoAlphaBitmapParams* Params)
{
    HRESULT hr = S_OK;

    if (Params == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (!HasBitmap)
        hr = MF_E_NOT_INITIALIZED;
    else
        *Params = BitmapParams;
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::MapOutputCoordinateToInputStream(
    _In_ float OutputX,
    _In_ float OutputY,
    _In_ DWORD OutputId,
    _In_ DWORD InputId,
    _Out_ float* InputX,
    _Out_ float* InputY)
{
    EvMixerStream* Stream;
    HRESULT hr = S_OK;

    if (InputX == nullptr || InputY == nullptr)
        return E_POINTER;
    if (OutputId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    EnterCriticalSection(&Lock);
    Stream = FindStream(InputId);
    if (Stream == nullptr)
    {
        hr = MF_E_INVALIDSTREAMNUMBER;
    }
    else
    {
        MFVideoNormalizedRect Rect = Stream->OutputRect;
        float Width = Rect.right - Rect.left;
        float Height = Rect.bottom - Rect.top;

        *InputX = Width > 0 ? (OutputX - Rect.left) / Width : 0;
        *InputY = Height > 0 ? (OutputY - Rect.top) / Height : 0;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetDropMode(
    _In_ MF_QUALITY_DROP_MODE NewMode)
{
    if (NewMode > MF_DROP_MODE_5)
        return MF_E_NO_MORE_DROP_MODES;
    DropMode = NewMode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::SetQualityLevel(
    _In_ MF_QUALITY_LEVEL Level)
{
    if (Level > MF_QUALITY_NORMAL_MINUS_5)
        return MF_E_NO_MORE_QUALITY_LEVELS;
    QualityLevel = Level;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetDropMode(
    _Out_ MF_QUALITY_DROP_MODE* ModeOut)
{
    if (ModeOut == nullptr)
        return E_POINTER;
    *ModeOut = DropMode;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::GetQualityLevel(
    _Out_ MF_QUALITY_LEVEL* Level)
{
    if (Level == nullptr)
        return E_POINTER;
    *Level = QualityLevel;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvMixer::DropTime(
    _In_ LONGLONG Amount)
{
    return MF_E_DROPTIME_NOT_SUPPORTED;
}

HRESULT
EvCreateMixer(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    EvMixer* Created = new (std::nothrow) EvMixer();
    HRESULT hr;

    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->Initialize();
    if (SUCCEEDED(hr))
        hr = Created->QueryInterface(Riid, Object);
    Created->Release();
    return hr;
}
