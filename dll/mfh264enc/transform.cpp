/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media types, streaming and sample handling of the H.264 encoder transform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* MFSampleExtension_LastSlice, which mfuuid.lib does not carry */
static const GUID MheLastSlice = { 0x2b5d5457, 0x5547, 0x4f07, { 0xb8, 0xc8, 0xb4, 0xa3, 0xa9, 0xa1, 0xda, 0xac } };

static const GUID* const MheInputSubtypes[] =
{
    &MFVideoFormat_IYUV,
    &MFVideoFormat_YV12,
    &MFVideoFormat_NV12,
    &MFVideoFormat_YUY2,
};

/* Smallest and largest frame dimension the encoder takes */
constexpr UINT32 MheMinDimension = 34;
constexpr UINT32 MheMaxDimension = 8192;

/* Frame rates above this many frames a second are refused */
constexpr UINT32 MheMaxFrameRate = 172;

/* Pictures held back before the first output, and slices per picture in low latency mode */
constexpr UINT MheLookahead = 16;
constexpr UINT MheLowLatencySlices = 5;

/* Annex A limits: level_idc, MaxMBPS, MaxFS and MaxBR in units of 1000 bits a second; 9 stands for level 1b */
struct MHE_LEVEL
{
    UINT Idc;
    UINT MaxMbps;
    UINT MaxFs;
    UINT MaxBr;
};

static const MHE_LEVEL MheLevels[] =
{
    { 10, 1485, 99, 64 },
    { 9, 1485, 99, 128 },
    { 11, 3000, 396, 192 },
    { 12, 6000, 396, 384 },
    { 13, 11880, 396, 768 },
    { 20, 11880, 396, 2000 },
    { 21, 19800, 792, 4000 },
    { 22, 20250, 1620, 4000 },
    { 30, 40500, 1620, 10000 },
    { 31, 108000, 3600, 14000 },
    { 32, 216000, 5120, 20000 },
    { 40, 245760, 8192, 20000 },
    { 41, 245760, 8192, 50000 },
    { 42, 522240, 8704, 50000 },
    { 50, 589824, 22080, 135000 },
    { 51, 983040, 36864, 240000 },
    { 52, 2073600, 36864, 240000 },
    { 60, 4177920, 139264, 240000 },
    { 61, 8355840, 139264, 480000 },
    { 62, 16711680, 139264, 800000 },
};

LONG MheObjectCount;

MheEncoderTransform::MheEncoderTransform()
{
    InterlockedIncrement(&MheObjectCount);
}

MheEncoderTransform::~MheEncoderTransform()
{
    if (InputType != nullptr)
        InputType->Release();
    if (OutputType != nullptr)
        OutputType->Release();
    if (Attributes != nullptr)
        Attributes->Release();
    InterlockedDecrement(&MheObjectCount);
}

HRESULT
MheEncoderTransform::CreateInstance(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MheEncoderTransform* Transform;
    HRESULT hr;

    *Object = nullptr;
    Transform = new (std::nothrow) MheEncoderTransform();
    if (Transform == nullptr)
        return E_OUTOFMEMORY;

    hr = Transform->Initialize();
    if (SUCCEEDED(hr))
        hr = Transform->QueryInterface(Riid, Object);
    Transform->Release();
    return hr;
}

STDMETHODIMP
MheEncoderTransform::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
        *Object = static_cast<IMFTransform*>(this);
    else if (Riid == __uuidof(ICodecAPI))
        *Object = static_cast<ICodecAPI*>(this);
    else if (Riid == __uuidof(IMFRealTimeClientEx))
        *Object = static_cast<IMFRealTimeClientEx*>(this);
    else if (Riid == __uuidof(IMFAttributes))
        *Object = static_cast<IMFAttributes*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
MheEncoderTransform::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
MheEncoderTransform::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
MheEncoderTransform::GetStreamLimits(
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
MheEncoderTransform::GetStreamCount(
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
MheEncoderTransform::GetStreamIDs(
    _In_ DWORD InputIdArraySize,
    _Out_writes_(InputIdArraySize) DWORD* InputIds,
    _In_ DWORD OutputIdArraySize,
    _Out_writes_(OutputIdArraySize) DWORD* OutputIds)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::GetInputStreamInfo(
    _In_ DWORD StreamId,
    _Out_ MFT_INPUT_STREAM_INFO* StreamInfo)
{
    if (StreamInfo == nullptr)
        return E_POINTER;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    memset(StreamInfo, 0, sizeof(*StreamInfo));
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::GetOutputStreamInfo(
    _In_ DWORD StreamId,
    _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo)
{
    UINT32 Width = 0;
    UINT32 Height = 0;

    if (StreamInfo == nullptr)
        return E_POINTER;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    memset(StreamInfo, 0, sizeof(*StreamInfo));

    /* The largest access unit allowed is 480 bytes for every macroblock */
    if (OutputType != nullptr && SUCCEEDED(MFGetAttributeSize(OutputType, MF_MT_FRAME_SIZE, &Width, &Height)))
        StreamInfo->cbSize = ((Width + 15) / 16) * ((Height + 15) / 16) * 480;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::GetAttributes(
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result == nullptr)
        return E_POINTER;

    *Result = Attributes;
    Attributes->AddRef();
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::GetInputStreamAttributes(
    _In_ DWORD StreamId,
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result != nullptr)
        *Result = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::GetOutputStreamAttributes(
    _In_ DWORD StreamId,
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result != nullptr)
        *Result = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::DeleteInputStream(
    _In_ DWORD StreamId)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::AddInputStreams(
    _In_ DWORD Streams,
    _In_ DWORD* StreamIds)
{
    return E_NOTIMPL;
}

static
HRESULT
MheCopyType(
    _In_ IMFMediaType* Source,
    _COM_Outptr_ IMFMediaType** Copy)
{
    HRESULT hr;

    *Copy = nullptr;
    hr = MFCreateMediaType(Copy);
    if (SUCCEEDED(hr))
        hr = Source->CopyAllItems(*Copy);
    if (FAILED(hr) && *Copy != nullptr)
    {
        (*Copy)->Release();
        *Copy = nullptr;
    }

    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetInputAvailableType(
    _In_ DWORD StreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    IMFMediaType* Result = nullptr;
    UINT64 Value;
    UINT32 Interlace;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (OutputType == nullptr)
    {
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    else if (TypeIndex >= _countof(MheInputSubtypes))
    {
        hr = MF_E_NO_MORE_TYPES;
    }
    else
    {
        hr = MFCreateMediaType(&Result);
        if (SUCCEEDED(hr))
            hr = Result->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr))
            hr = Result->SetGUID(MF_MT_SUBTYPE, *MheInputSubtypes[TypeIndex]);

        /* A fully accepted output also fixes the size, rate and layout of the input */
        if (SUCCEEDED(hr) && IsConfigured)
        {
            if (SUCCEEDED(OutputType->GetUINT64(MF_MT_FRAME_SIZE, &Value)))
                Result->SetUINT64(MF_MT_FRAME_SIZE, Value);
            if (SUCCEEDED(OutputType->GetUINT64(MF_MT_FRAME_RATE, &Value)))
                Result->SetUINT64(MF_MT_FRAME_RATE, Value);
            if (SUCCEEDED(OutputType->GetUINT32(MF_MT_INTERLACE_MODE, &Interlace)))
                Result->SetUINT32(MF_MT_INTERLACE_MODE, Interlace);
            if (FAILED(OutputType->GetUINT64(MF_MT_PIXEL_ASPECT_RATIO, &Value)))
                Value = ((UINT64)1 << 32) | 1;
            Result->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, Value);
            Result->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        }

        if (SUCCEEDED(hr))
        {
            *Type = Result;
            Result = nullptr;
        }
    }
    ReleaseSRWLockExclusive(&Lock);

    if (Result != nullptr)
        Result->Release();
    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetOutputAvailableType(
    _In_ DWORD StreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (TypeIndex != 0)
        return MF_E_NO_MORE_TYPES;

    hr = MFCreateMediaType(Type);
    if (SUCCEEDED(hr))
        hr = (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = (*Type)->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (FAILED(hr) && *Type != nullptr)
    {
        (*Type)->Release();
        *Type = nullptr;
    }

    return hr;
}

static
BOOLEAN
MheIsValidLevel(
    _In_ UINT32 Level)
{
    /* Level 1b is only ever picked automatically */
    for (const MHE_LEVEL& Each : MheLevels)
    {
        if (Each.Idc == Level && Level != 9)
            return TRUE;
    }

    return FALSE;
}

static
BOOLEAN
MheFitsLevel(
    _In_ const MHE_LEVEL& Level,
    _In_ UINT FrameSize,
    _In_ UINT32 RateNum,
    _In_ UINT32 RateDen)
{
    return FrameSize <= Level.MaxFs && (UINT64)FrameSize * RateNum <= (UINT64)Level.MaxMbps * RateDen;
}

HRESULT
MheEncoderTransform::BuildSettings(
    _In_ IMFMediaType* Type,
    _Out_ AVC_SETTINGS* Result) const
{
    AVC_SETTINGS Built = {};
    UINT32 Profile = eAVEncH264VProfile_Main;
    UINT32 Level = 0;
    UINT32 Bitrate = 0;
    UINT32 SarWidth = 0;
    UINT32 SarHeight = 0;
    UINT FrameSize;
    UINT BrFactor;
    UINT Ltr;
    UINT MaxRefs;
    BOOLEAN IsLowLatency = (Values[MheLowLatency] != 0);
    BOOLEAN HasLayers = (Values[MheTemporalLayers] > 1);
    HRESULT hr;

    *Result = Built;
    hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Built.Width, &Built.Height);
    if (FAILED(hr))
        return hr;

    hr = MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &Built.FrameRateNum, &Built.FrameRateDen);
    if (FAILED(hr))
        return hr;
    if (Built.FrameRateNum == 0 || Built.FrameRateDen == 0 || Built.FrameRateNum > (UINT64)MheMaxFrameRate * Built.FrameRateDen)
        return E_FAIL;

    if (FAILED(Type->GetUINT32(MF_MT_AVG_BITRATE, &Bitrate)) || Bitrate == 0)
        return E_FAIL;

    Type->GetUINT32(MF_MT_MPEG2_PROFILE, &Profile);
    switch (Profile)
    {
        case eAVEncH264VProfile_Base:
        case eAVEncH264VProfile_ConstrainedBase:
            Built.ProfileIdc = 66;
            Built.ConstraintFlags = 0xC0;
            break;

        case eAVEncH264VProfile_Main:
            Built.ProfileIdc = 77;
            Built.ConstraintFlags = 0x40;
            break;

        case eAVEncH264VProfile_High:
            Built.ProfileIdc = 100;
            Built.ConstraintFlags = 0;
            break;

        case eAVEncH264VProfile_UCConstrainedHigh:
            Built.ProfileIdc = 100;
            Built.ConstraintFlags = 0x0C;
            break;

        default:
            return MF_E_INVALIDTYPE;
    }

    /* Bitrates are checked against the NAL HRD limits of the profile */
    FrameSize = ((Built.Width + 15) / 16) * ((Built.Height + 15) / 16);
    BrFactor = (Built.ProfileIdc == 100) ? 1500 : 1200;
    if (SUCCEEDED(Type->GetUINT32(MF_MT_MPEG2_LEVEL, &Level)))
    {
        const MHE_LEVEL* Limits = nullptr;

        if (!MheIsValidLevel(Level))
            return E_INVALIDARG;
        for (const MHE_LEVEL& Each : MheLevels)
        {
            if (Each.Idc == Level)
                Limits = &Each;
        }

        if ((UINT64)Bitrate > (UINT64)Limits->MaxBr * BrFactor)
            return E_FAIL;
        if (!MheFitsLevel(*Limits, FrameSize, Built.FrameRateNum, Built.FrameRateDen))
            return MF_E_NOT_INITIALIZED;
        Built.LevelIdc = Level;
    }
    else
    {
        for (const MHE_LEVEL& Each : MheLevels)
        {
            if (MheFitsLevel(Each, FrameSize, Built.FrameRateNum, Built.FrameRateDen) &&
                (UINT64)Bitrate <= (UINT64)Each.MaxBr * BrFactor)
            {
                Built.LevelIdc = Each.Idc;
                break;
            }
        }

        if (Built.LevelIdc == 0)
            return MF_E_NOT_INITIALIZED;

        /* Outside High profiles level 1b is level_idc 11 with constraint_set3_flag */
        if (Built.LevelIdc == 9 && Built.ProfileIdc != 100)
        {
            Built.LevelIdc = 11;
            Built.ConstraintFlags |= 0x10;
        }
    }

    /* Slice modes need a slice size; the type is still taken, without a sequence header */
    if (HasValue[MheSliceMode] && Values[MheSliceMode] != 0 && Values[MheSliceSize] == 0)
        hr = E_FAIL;

    Built.BFrames = (Built.ProfileIdc == 66 || IsLowLatency || HasLayers) ? 0 : (UINT)Values[MheBFrames];
    MaxRefs = (UINT)Values[MheMaxRefFrames];
    Ltr = HasValue[MheLtrBufferControl] ? (UINT)(Values[MheLtrBufferControl] & 0xFFFF) : 0;
    if (Built.ProfileIdc == 66 || HasLayers)
    {
        Built.DefaultRefsL0 = MaxRefs;
        Built.NumRefFrames = MaxRefs + Ltr;
    }
    else
    {
        /* One reference stays reserved for the anchor B pictures look back to */
        if (MaxRefs < 2)
        {
            MaxRefs = 2;
            hr = E_FAIL;
        }
        Built.DefaultRefsL0 = MaxRefs - 1;
        Built.NumRefFrames = Built.DefaultRefsL0 + (Built.BFrames != 0 ? 1 : 0) + Ltr;
    }

    Built.HasReordering = (Built.BFrames != 0);
    Built.AllowFrameNumGaps = HasLayers;
    Built.HasDeblockingControl = !IsLowLatency;
    Built.SpsId = (UINT)Values[MheSpsId];
    Built.PpsId = (UINT)Values[MhePpsId];

    if (SUCCEEDED(MFGetAttributeRatio(Type, MF_MT_PIXEL_ASPECT_RATIO, &SarWidth, &SarHeight)) && SarWidth != 0 && SarHeight != 0)
    {
        Built.HasAspectRatio = TRUE;
        Built.SarWidth = SarWidth;
        Built.SarHeight = SarHeight;
    }

    {
        UINT32 Interlace = MFVideoInterlace_Progressive;

        Type->GetUINT32(MF_MT_INTERLACE_MODE, &Interlace);
        Built.IsInterlaced = (Interlace != MFVideoInterlace_Progressive && Interlace != MFVideoInterlace_Unknown);

        /* Pictures are coded as frames; pic_struct tells which field comes first */
        if (Built.IsInterlaced)
        {
            Built.PicStruct = (Interlace == MFVideoInterlace_FieldInterleavedLowerFirst ||
                               Interlace == MFVideoInterlace_FieldSingleLower) ? 4 : 3;
        }
    }

    Built.GopSize = (Values[MheGopSize] != 0) ? (UINT)Values[MheGopSize]
                                              : (2 * Built.FrameRateNum + Built.FrameRateDen / 2) / Built.FrameRateDen;
    Built.Lookahead = IsLowLatency ? 0 : MheLookahead;
    Built.SliceCount = IsLowLatency ? MheLowLatencySlices : 1;
    Built.Bitrate = WasSet[MheMeanBitRate] ? (UINT)Values[MheMeanBitRate] : Bitrate;
    Built.IsConstantQp = (Values[MheRateControlMode] == eAVEncCommonRateControlMode_Quality);
    Built.Qp = Built.IsConstantQp ? DefaultQp() : 26;
    Built.BQpOffset = 3;
    Built.MinQp = (UINT)Values[MheMinQp];
    Built.MaxQp = (UINT)Values[MheMaxQp];

    *Result = Built;
    return hr;
}

UINT
MheEncoderTransform::DefaultQp() const
{
    /* An explicit QP wins; otherwise quality 0 to 100 maps onto QP 44 to 16 */
    if (WasSet[MheEncodeQp])
        return (UINT)(Values[MheEncodeQp] & 0xFFFF) > 51 ? 51 : (UINT)(Values[MheEncodeQp] & 0xFFFF);

    return 44 - (UINT)((28 * Values[MheQuality] + 50) / 100);
}

UINT
MheEncoderTransform::GetEffectiveBFrames() const
{
    if (!Settings.HasReordering)
        return 0;
    return (UINT)Values[MheBFrames];
}

VOID
MheEncoderTransform::ApplyRuntimeProperties()
{
    BOOLEAN IsConstant = (Values[MheRateControlMode] == eAVEncCommonRateControlMode_Quality);
    UINT FrameRateNum = Settings.FrameRateNum;
    UINT FrameRateDen = Settings.FrameRateDen;

    if (!IsEncoderStarted)
        return;

    Encoder.SetBFrames(GetEffectiveBFrames());
    Encoder.SetGopSize((Values[MheGopSize] != 0) ? (UINT)Values[MheGopSize] : (2 * FrameRateNum + FrameRateDen / 2) / FrameRateDen);
    if (WasSet[MheMeanBitRate])
        Encoder.SetBitrate((UINT)Values[MheMeanBitRate]);
    Encoder.SetConstantQp(IsConstant, DefaultQp());
    Encoder.SetQpBounds((UINT)Values[MheMinQp], (UINT)Values[MheMaxQp]);
}

STDMETHODIMP
MheEncoderTransform::SetInputType(
    _In_ DWORD StreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    IMFMediaType* Copy = nullptr;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 OutputWidth = 0;
    UINT32 OutputHeight = 0;
    UINT32 RateNum = 0;
    UINT32 RateDen = 0;
    UINT32 OutputNum = 0;
    UINT32 OutputDen = 0;
    UINT32 Stride = 0;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    BOOLEAN IsKnown = FALSE;
    HRESULT hr = S_OK;

    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (Type == nullptr)
    {
        if ((Flags & MFT_SET_TYPE_TEST_ONLY) == 0 && InputType != nullptr)
        {
            InputType->Release();
            InputType = nullptr;
        }
        ReleaseSRWLockExclusive(&Lock);
        return S_OK;
    }

    if (OutputType == nullptr)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video ||
        FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
    {
        hr = MF_E_INVALIDMEDIATYPE;
    }

    if (SUCCEEDED(hr))
    {
        for (const GUID* Each : MheInputSubtypes)
        {
            if (*Each == Subtype)
                IsKnown = TRUE;
        }
        if (!IsKnown)
            hr = MF_E_INVALIDMEDIATYPE;
    }

    if (SUCCEEDED(hr))
    {
        MFGetAttributeSize(OutputType, MF_MT_FRAME_SIZE, &OutputWidth, &OutputHeight);
        hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
        if (SUCCEEDED(hr) && (Width != OutputWidth || Height != OutputHeight))
            hr = MF_E_INVALIDMEDIATYPE;
    }

    if (SUCCEEDED(hr))
    {
        MFGetAttributeRatio(OutputType, MF_MT_FRAME_RATE, &OutputNum, &OutputDen);
        hr = MFGetAttributeRatio(Type, MF_MT_FRAME_RATE, &RateNum, &RateDen);
        if (SUCCEEDED(hr) && (UINT64)RateNum * OutputDen != (UINT64)OutputNum * RateDen)
            hr = MF_E_INVALIDMEDIATYPE;
    }

    if (SUCCEEDED(hr) && (Flags & MFT_SET_TYPE_TEST_ONLY) == 0)
    {
        hr = MheCopyType(Type, &Copy);
        if (SUCCEEDED(hr))
        {
            if (InputType != nullptr)
                InputType->Release();
            InputType = Copy;
            InputSubtype = Subtype;

            /* Rows of contiguous buffers follow the default stride when the type gives one */
            if (FAILED(Type->GetUINT32(MF_MT_DEFAULT_STRIDE, &Stride)) || (INT32)Stride == 0)
                Stride = (Subtype == MFVideoFormat_YUY2) ? Width * 2 : Width;
            InputStride = ((INT32)Stride < 0) ? (UINT)(-(INT32)Stride) : Stride;
        }
    }
    ReleaseSRWLockExclusive(&Lock);

    return hr;
}

STDMETHODIMP
MheEncoderTransform::SetOutputType(
    _In_ DWORD StreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    IMFMediaType* Copy = nullptr;
    std::vector<UINT8> Header;
    AVC_SETTINGS Built;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 Interlace;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    HRESULT Status = S_OK;
    HRESULT hr;

    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (Type == nullptr)
    {
        if ((Flags & MFT_SET_TYPE_TEST_ONLY) == 0)
        {
            if (OutputType != nullptr)
                OutputType->Release();
            if (InputType != nullptr)
                InputType->Release();
            OutputType = nullptr;
            InputType = nullptr;
            IsConfigured = FALSE;
            IsEncoderStarted = FALSE;
            Pending.clear();
        }
        ReleaseSRWLockExclusive(&Lock);
        return S_OK;
    }

    hr = S_OK;
    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video ||
        FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)) || Subtype != MFVideoFormat_H264)
    {
        hr = MF_E_INVALIDMEDIATYPE;
    }

    if (SUCCEEDED(hr))
        hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
    if (SUCCEEDED(hr) && (Width < MheMinDimension || Height < MheMinDimension || Width > MheMaxDimension ||
                          Height > MheMaxDimension || (Width & 1) != 0 || (Height & 1) != 0))
    {
        hr = MF_E_INVALIDMEDIATYPE;
    }

    if (FAILED(hr) || (Flags & MFT_SET_TYPE_TEST_ONLY) != 0)
    {
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

    hr = BuildSettings(Type, &Built);
    if (SUCCEEDED(hr) || hr == E_FAIL)
    {
        Status = hr;
        hr = MheCopyType(Type, &Copy);
        if (SUCCEEDED(hr) && SUCCEEDED(Status))
        {
            AvcWriteParameterSets(Built, Header);
            hr = Copy->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Header.data(), (UINT32)Header.size());
        }
        else if (SUCCEEDED(hr) && Built.Width == 0)
        {
            /* Rejected before the stream was described */
            Copy->Release();
            Copy = nullptr;
            hr = Status;
        }
    }

    if (SUCCEEDED(hr) && Copy != nullptr)
    {
        if (OutputType != nullptr)
            OutputType->Release();
        OutputType = Copy;
        Copy = nullptr;
        Settings = Built;
        IsEncoderStarted = FALSE;
        Pending.clear();

        /* The type stays set without an interlace mode, but the input is not described yet */
        IsConfigured = SUCCEEDED(Type->GetUINT32(MF_MT_INTERLACE_MODE, &Interlace));
        if (FAILED(Status))
            hr = Status;
        else if (!IsConfigured)
            hr = MF_E_ATTRIBUTENOTFOUND;
    }
    ReleaseSRWLockExclusive(&Lock);

    if (Copy != nullptr)
        Copy->Release();
    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetInputCurrentType(
    _In_ DWORD StreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    hr = (InputType == nullptr) ? MF_E_TRANSFORM_TYPE_NOT_SET : MheCopyType(InputType, Type);
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetOutputCurrentType(
    _In_ DWORD StreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    hr = (OutputType == nullptr) ? MF_E_TRANSFORM_TYPE_NOT_SET : MheCopyType(OutputType, Type);
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetInputStatus(
    _In_ DWORD StreamId,
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;
    *Flags = 0;
    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (Pending.empty())
        *Flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MheEncoderTransform::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;
    *Flags = 0;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (!Pending.empty())
        *Flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MheEncoderTransform::SetOutputBounds(
    _In_ LONGLONG LowerBound,
    _In_ LONGLONG UpperBound)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::ProcessEvent(
    _In_ DWORD StreamId,
    _In_ IMFMediaEvent* Event)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Parameter)
{
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&Lock);
    switch (Message)
    {
        case MFT_MESSAGE_SET_D3D_MANAGER:
            hr = E_NOTIMPL;
            break;

        case MFT_MESSAGE_COMMAND_FLUSH:
            if (IsEncoderStarted)
                Encoder.Flush();
            Pending.clear();
            break;

        case MFT_MESSAGE_COMMAND_DRAIN:
            if (IsEncoderStarted)
                Encoder.Encode(TRUE, Pending);
            break;

        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
            IsStreaming = TRUE;
            break;

        case MFT_MESSAGE_NOTIFY_END_STREAMING:
            IsStreaming = FALSE;
            break;

        default:
            break;
    }
    ReleaseSRWLockExclusive(&Lock);

    return hr;
}

HRESULT
MheEncoderTransform::CopyInputFrame(
    _In_ IMFSample* Sample,
    _Out_ std::unique_ptr<AvcPicture>& Picture)
{
    IMFMediaBuffer* Buffer = nullptr;
    IMF2DBuffer* Buffer2D = nullptr;
    BYTE* Data = nullptr;
    LONG Pitch = 0;
    DWORD Length = 0;
    DWORD BufferCount = 0;
    UINT Width = Settings.Width;
    UINT Height = Settings.Height;
    UINT WidthInMbs = (Width + 15) / 16;
    UINT HeightInMbs = (Height + 15) / 16;
    BOOLEAN IsLocked2D = FALSE;
    SIZE_T Needed;
    HRESULT hr;

    if (FAILED(Sample->GetBufferCount(&BufferCount)) || BufferCount == 0)
        return E_INVALIDARG;

    hr = (BufferCount == 1) ? Sample->GetBufferByIndex(0, &Buffer) : Sample->ConvertToContiguousBuffer(&Buffer);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(&Buffer2D))) && SUCCEEDED(Buffer2D->Lock2D(&Data, &Pitch)) && Pitch > 0)
    {
        IsLocked2D = TRUE;
    }
    else
    {
        if (Buffer2D != nullptr && Data != nullptr)
            Buffer2D->Unlock2D();
        Pitch = (LONG)InputStride;
        hr = Buffer->Lock(&Data, nullptr, &Length);
        if (FAILED(hr))
        {
            if (Buffer2D != nullptr)
                Buffer2D->Release();
            Buffer->Release();
            return hr;
        }

        Needed = (InputSubtype == MFVideoFormat_YUY2) ? (SIZE_T)Pitch * Height : (SIZE_T)Pitch * Height * 3 / 2;
        if (Length < Needed)
        {
            Buffer->Unlock();
            if (Buffer2D != nullptr)
                Buffer2D->Release();
            Buffer->Release();
            return E_INVALIDARG;
        }
    }

    Picture = std::make_unique<AvcPicture>();
    if (Picture->Width != WidthInMbs * 16 || Picture->Height != HeightInMbs * 16)
        Picture->Allocate(WidthInMbs, HeightInMbs);

    {
        UINT8* Luma = Picture->Plane(0);
        UINT8* Cb = Picture->Plane(1);
        UINT8* Cr = Picture->Plane(2);
        INT LumaStride = Picture->Stride(0);
        INT ChromaStride = Picture->Stride(1);
        UINT Row;
        UINT Column;

        if (InputSubtype == MFVideoFormat_YUY2)
        {
            for (Row = 0; Row < Height; Row++)
            {
                const BYTE* Line = Data + (SIZE_T)Row * Pitch;

                for (Column = 0; Column < Width; Column++)
                    Luma[(SIZE_T)Row * LumaStride + Column] = Line[Column * 2];

                /* 4:2:2 to 4:2:0 keeps the chroma of the even rows */
                if ((Row & 1) == 0)
                {
                    for (Column = 0; Column < Width / 2; Column++)
                    {
                        Cb[(SIZE_T)(Row / 2) * ChromaStride + Column] = Line[Column * 4 + 1];
                        Cr[(SIZE_T)(Row / 2) * ChromaStride + Column] = Line[Column * 4 + 3];
                    }
                }
            }
        }
        else
        {
            const BYTE* ChromaBase = Data + (SIZE_T)Pitch * Height;

            for (Row = 0; Row < Height; Row++)
                memcpy(Luma + (SIZE_T)Row * LumaStride, Data + (SIZE_T)Row * Pitch, Width);

            if (InputSubtype == MFVideoFormat_NV12)
            {
                for (Row = 0; Row < Height / 2; Row++)
                {
                    const BYTE* Line = ChromaBase + (SIZE_T)Row * Pitch;

                    for (Column = 0; Column < Width / 2; Column++)
                    {
                        Cb[(SIZE_T)Row * ChromaStride + Column] = Line[Column * 2];
                        Cr[(SIZE_T)Row * ChromaStride + Column] = Line[Column * 2 + 1];
                    }
                }
            }
            else
            {
                SIZE_T PlaneSize = (SIZE_T)(Pitch / 2) * (Height / 2);
                const BYTE* First = ChromaBase;
                const BYTE* Second = ChromaBase + PlaneSize;
                const BYTE* U = (InputSubtype == MFVideoFormat_YV12) ? Second : First;
                const BYTE* V = (InputSubtype == MFVideoFormat_YV12) ? First : Second;

                for (Row = 0; Row < Height / 2; Row++)
                {
                    memcpy(Cb + (SIZE_T)Row * ChromaStride, U + (SIZE_T)Row * (Pitch / 2), Width / 2);
                    memcpy(Cr + (SIZE_T)Row * ChromaStride, V + (SIZE_T)Row * (Pitch / 2), Width / 2);
                }
            }
        }

        /* Pictures that do not fill whole macroblocks repeat their last column and row */
        for (UINT Plane = 0; Plane < 3; Plane++)
        {
            UINT8* Base = Picture->Plane(Plane);
            INT PlaneStride = Picture->Stride(Plane);
            UINT Shift = (Plane == 0) ? 0 : 1;
            UINT VisibleWidth = Width >> Shift;
            UINT VisibleHeight = Height >> Shift;
            UINT FullWidth = Picture->Width >> Shift;
            UINT FullHeight = Picture->Height >> Shift;

            if (FullWidth > VisibleWidth)
            {
                for (Row = 0; Row < VisibleHeight; Row++)
                {
                    UINT8* Line = Base + (SIZE_T)Row * PlaneStride;

                    memset(Line + VisibleWidth, Line[VisibleWidth - 1], FullWidth - VisibleWidth);
                }
            }

            for (Row = VisibleHeight; Row < FullHeight; Row++)
                memcpy(Base + (SIZE_T)Row * PlaneStride, Base + (SIZE_T)(VisibleHeight - 1) * PlaneStride, FullWidth);
        }
    }

    if (IsLocked2D)
        Buffer2D->Unlock2D();
    else
        Buffer->Unlock();
    if (Buffer2D != nullptr)
        Buffer2D->Release();
    Buffer->Release();
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::ProcessInput(
    _In_ DWORD StreamId,
    _In_ IMFSample* Sample,
    _In_ DWORD Flags)
{
    std::unique_ptr<AvcPicture> Picture;
    LONGLONG Time;
    LONGLONG Duration;
    HRESULT hr;

    if (StreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (Sample == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
    {
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    else if (!Pending.empty())
    {
        hr = MF_E_NOTACCEPTING;
    }
    else if (FAILED(Sample->GetSampleTime(&Time)))
    {
        hr = MF_E_NO_SAMPLE_TIMESTAMP;
    }
    else
    {
        if (FAILED(Sample->GetSampleDuration(&Duration)))
            Duration = (LONGLONG)(10000000ull * Settings.FrameRateDen / Settings.FrameRateNum);

        hr = CopyInputFrame(Sample, Picture);
        if (SUCCEEDED(hr))
        {
            if (!IsEncoderStarted)
            {
                Encoder.Start(Settings);
                IsEncoderStarted = TRUE;
                ApplyRuntimeProperties();
            }

            Encoder.PushFrame(std::move(Picture), Time, Duration, IsForceKeyPending);
            IsForceKeyPending = FALSE;
            Encoder.Encode(FALSE, Pending);
        }
    }
    ReleaseSRWLockExclusive(&Lock);

    return hr;
}

STDMETHODIMP
MheEncoderTransform::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD OutputBufferCount,
    _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
    _Out_ DWORD* Status)
{
    IMFMediaBuffer* Buffer = nullptr;
    IMFSample* Sample;
    BYTE* Data = nullptr;
    DWORD MaxLength = 0;
    DWORD BufferCount = 0;
    HRESULT hr;

    if (OutputSamples == nullptr || Status == nullptr)
        return E_POINTER;
    if (OutputBufferCount != 1 || OutputSamples[0].dwStreamID != 0)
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

    if (Pending.empty())
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_NEED_MORE_INPUT;
    }

    Sample = OutputSamples[0].pSample;
    if (Sample == nullptr || FAILED(Sample->GetBufferCount(&BufferCount)) || BufferCount == 0 ||
        FAILED(Sample->GetBufferByIndex(0, &Buffer)))
    {
        ReleaseSRWLockExclusive(&Lock);
        return E_INVALIDARG;
    }

    {
        const AVC_SAMPLE& Encoded = Pending.front();

        hr = Buffer->Lock(&Data, &MaxLength, nullptr);
        if (SUCCEEDED(hr))
        {
            if (MaxLength < Encoded.Data.size())
            {
                hr = MF_E_BUFFERTOOSMALL;
            }
            else
            {
                memcpy(Data, Encoded.Data.data(), Encoded.Data.size());
                Buffer->SetCurrentLength((DWORD)Encoded.Data.size());
            }
            Buffer->Unlock();
        }

        if (SUCCEEDED(hr))
        {
            Sample->SetSampleTime(Encoded.Time);
            Sample->SetSampleDuration(Encoded.Duration);
            Sample->SetUINT32(MFSampleExtension_CleanPoint, Encoded.Type == AvcPictureIdr ? 1 : 0);
            Sample->SetUINT64(MFSampleExtension_DecodeTimestamp, (UINT64)Encoded.DecodeTime);
            Sample->SetUINT32(MFSampleExtension_LongTermReferenceFrameInfo, 0xFFFF);
            Sample->SetUINT32(MFSampleExtension_VideoEncodePictureType, (UINT32)Encoded.Type);
            Sample->SetUINT64(MFSampleExtension_VideoEncodeQP, Encoded.Qp);
            Sample->SetUINT32(MheLastSlice, 1);
            Pending.pop_front();
        }
    }
    ReleaseSRWLockExclusive(&Lock);

    Buffer->Release();
    return hr;
}

STDMETHODIMP
MheEncoderTransform::UnregisterThreads(VOID)
{
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::RegisterThreadsEx(
    _Inout_ DWORD* TaskIndex,
    _In_ LPCWSTR ClassName,
    _In_ LONG BasePriority)
{
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::SetWorkQueueEx(
    _In_ DWORD WorkQueueId,
    _In_ LONG WorkItemBasePriority)
{
    return S_OK;
}
