/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The video processor transform, CLSID_VideoProcessorMFT
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

const WCHAR VpRuntimeClassName[] = L"Windows.Media.Effects.VideoTransformEffect";

/* Opaque black */
static const MFARGB VpDefaultBorder = { 0, 0, 0, 0xFF };

/* Frames this tall and up are taken as high definition when the type names no matrix */
constexpr UINT VpHighDefinitionHeight = 720;

VpVideoProcessor::VpVideoProcessor()
{
    InterlockedIncrement(&VpObjectCount);
    Border = VpDefaultBorder;
}

VpVideoProcessor::~VpVideoProcessor()
{
    InterlockedDecrement(&VpObjectCount);
}

HRESULT
VpVideoProcessor::CreateInstance(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    VpVideoProcessor* Processor;
    HRESULT hr;

    *Object = nullptr;
    Processor = new (std::nothrow) VpVideoProcessor();
    if (Processor == nullptr)
        return E_OUTOFMEMORY;

    hr = Processor->Initialize();
    if (SUCCEEDED(hr))
        hr = Processor->QueryInterface(Riid, Object);
    Processor->Release();
    return hr;
}

HRESULT
VpVideoProcessor::Initialize(VOID)
{
    HRESULT hr;

    hr = MFCreateAttributes(&Attributes, 3);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MFT_SUPPORT_3DVIDEO, TRUE);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MF_SA_D3D11_AWARE, TRUE);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MF_SA_D3D12_AWARE, TRUE);
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&OutputAttributes, 0);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
        *Object = static_cast<IMFTransform*>(this);
    else if (Riid == __uuidof(IMFVideoProcessorControl) || Riid == __uuidof(IMFVideoProcessorControl2) ||
             Riid == __uuidof(IMFVideoProcessorControl3))
        *Object = static_cast<IMFVideoProcessorControl3*>(this);
    else if (Riid == __uuidof(IMFGetService))
        *Object = static_cast<IMFGetService*>(this);
    else if (Riid == __uuidof(IMFRealTimeClientEx))
        *Object = static_cast<IMFRealTimeClientEx*>(this);
    else if (Riid == __uuidof(IInspectable) || Riid == __uuidof(ABI::Windows::Media::IMediaExtension))
        *Object = static_cast<ABI::Windows::Media::IMediaExtension*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
VpVideoProcessor::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
VpVideoProcessor::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
VpVideoProcessor::GetIids(
    _Out_ ULONG* Count,
    _Outptr_result_buffer_maybenull_(*Count) IID** Iids)
{
    static const IID Listed[] =
    {
        __uuidof(ABI::Windows::Media::IMediaExtension),
        __uuidof(IMFTransform),
        __uuidof(IMFRealTimeClientEx),
        __uuidof(IMFVideoProcessorControl3),
        __uuidof(IMFVideoProcessorControl2),
        __uuidof(IMFVideoProcessorControl),
        __uuidof(IMFGetService),
    };

    if (Count == nullptr || Iids == nullptr)
        return E_POINTER;

    *Iids = static_cast<IID*>(CoTaskMemAlloc(sizeof(Listed)));
    if (*Iids == nullptr)
    {
        *Count = 0;
        return E_OUTOFMEMORY;
    }

    memcpy(*Iids, Listed, sizeof(Listed));
    *Count = _countof(Listed);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetRuntimeClassName(
    _Outptr_result_maybenull_ HSTRING* Name)
{
    if (Name == nullptr)
        return E_POINTER;

    return WindowsCreateString(VpRuntimeClassName, (UINT32)wcslen(VpRuntimeClassName), Name);
}

STDMETHODIMP
VpVideoProcessor::GetTrustLevel(
    _Out_ TrustLevel* Level)
{
    if (Level == nullptr)
        return E_POINTER;

    *Level = BaseTrust;
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetProperties(
    _In_opt_ ABI::Windows::Foundation::Collections::IPropertySet* Configuration)
{
    /* The effect definition properties are not mapped onto the processor yet */
    RX_UNIMPLEMENTED();
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetStreamLimits(
    _Out_ DWORD* InputMinimum,
    _Out_ DWORD* InputMaximum,
    _Out_ DWORD* OutputMinimum,
    _Out_ DWORD* OutputMaximum)
{
    if (InputMinimum == nullptr || InputMaximum == nullptr || OutputMinimum == nullptr || OutputMaximum == nullptr)
        return E_POINTER;

    /* Windows reports room for substreams, though only the main stream exists */
    *InputMinimum = 1;
    *InputMaximum = 4;
    *OutputMinimum = 1;
    *OutputMaximum = 1;
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetStreamCount(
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
VpVideoProcessor::GetStreamIDs(
    _In_ DWORD InputIdCount,
    _Out_writes_(InputIdCount) DWORD* InputIds,
    _In_ DWORD OutputIdCount,
    _Out_writes_(OutputIdCount) DWORD* OutputIds)
{
    if (InputIds == nullptr || OutputIds == nullptr)
        return E_POINTER;
    if (InputIdCount < 1 || OutputIdCount < 1)
        return MF_E_BUFFERTOOSMALL;

    InputIds[0] = 0;
    OutputIds[0] = 0;
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetInputStreamInfo(
    _In_ DWORD InputStream,
    _Out_ MFT_INPUT_STREAM_INFO* Info)
{
    if (Info == nullptr)
        return E_POINTER;
    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    ZeroMemory(Info, sizeof(*Info));
    if (InputFormat != nullptr)
        Info->cbSize = VpGetImageSize(InputFormat, InputWidth, InputHeight);
    ReleaseSRWLockShared(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetOutputStreamInfo(
    _In_ DWORD OutputStream,
    _Out_ MFT_OUTPUT_STREAM_INFO* Info)
{
    if (Info == nullptr)
        return E_POINTER;
    if (OutputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    ZeroMemory(Info, sizeof(*Info));
    if (UsesDevice())
        Info->dwFlags = MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    if (OutputFormat != nullptr)
        Info->cbSize = VpGetImageSize(OutputFormat, OutputWidth, OutputHeight);
    ReleaseSRWLockShared(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetAttributes(
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result == nullptr)
        return E_POINTER;

    *Result = Attributes.Get();
    (*Result)->AddRef();
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetInputStreamAttributes(
    _In_ DWORD InputStream,
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result != nullptr)
        *Result = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
VpVideoProcessor::GetOutputStreamAttributes(
    _In_ DWORD OutputStream,
    _COM_Outptr_ IMFAttributes** Result)
{
    if (Result == nullptr)
        return E_POINTER;

    *Result = nullptr;
    if (OutputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    *Result = OutputAttributes.Get();
    (*Result)->AddRef();
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::DeleteInputStream(
    _In_ DWORD StreamId)
{
    return E_NOTIMPL;
}

STDMETHODIMP
VpVideoProcessor::AddInputStreams(
    _In_ DWORD Count,
    _In_reads_(Count) DWORD* StreamIds)
{
    /* Substreams are not composed */
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

static
HRESULT
VpCreateSubtypeType(
    _In_ DWORD Code,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    hr = MFCreateMediaType(Type);
    if (FAILED(hr))
        return hr;

    hr = (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = (*Type)->SetGUID(MF_MT_SUBTYPE, VpSubtypeFromCode(Code));
    if (FAILED(hr))
    {
        (*Type)->Release();
        *Type = nullptr;
    }

    return hr;
}

STDMETHODIMP
VpVideoProcessor::GetInputAvailableType(
    _In_ DWORD InputStream,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    DWORD Code;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    Code = (TypeIndex < VpGetInputCount(UsesDevice())) ? VpGetInputCode(UsesDevice(), TypeIndex) : 0;
    ReleaseSRWLockShared(&Lock);

    if (Code == 0)
        return MF_E_NO_MORE_TYPES;

    return VpCreateSubtypeType(Code, Type);
}

STDMETHODIMP
VpVideoProcessor::GetOutputAvailableType(
    _In_ DWORD OutputStream,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    const DWORD* Codes = nullptr;
    UINT Count = 0;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    if (InputFormat != nullptr)
        Count = VpGetOutputCodes(UsesDevice(), InputFormat->Code, &Codes);
    ReleaseSRWLockShared(&Lock);

    if (TypeIndex >= Count)
        return MF_E_NO_MORE_TYPES;

    return VpCreateSubtypeType(Codes[TypeIndex], Type);
}

HRESULT
VpVideoProcessor::ValidateType(
    _In_ IMFMediaType* Type,
    _In_ BOOLEAN IsOutput,
    _Outptr_ const VP_FORMAT** Format)
{
    const VP_FORMAT* Found;
    GUID Major = GUID_NULL;
    GUID Subtype = GUID_NULL;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT Count;
    UINT Index;
    HRESULT hr;

    *Format = nullptr;
    if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video)
        return MF_E_INVALIDMEDIATYPE;
    if (FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        return MF_E_INVALIDMEDIATYPE;

    Found = VpFindFormat(Subtype);
    if (Found == nullptr || Found->Pixel == VpPixelNone)
        return MF_E_INVALIDMEDIATYPE;

    if (IsOutput && InputFormat != nullptr)
    {
        if (!VpIsOutputListed(UsesDevice(), InputFormat->Code, Found->Code))
            return MF_E_INVALIDMEDIATYPE;
    }
    else
    {
        Count = VpGetInputCount(UsesDevice());
        for (Index = 0; Index < Count; Index++)
        {
            if (VpGetInputCode(UsesDevice(), Index) == Found->Code)
                break;
        }
        if (Index == Count)
            return MF_E_INVALIDMEDIATYPE;
    }

    hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
    if (FAILED(hr))
        return hr;

    /* Subsampled formats need whole chroma samples */
    if (Width == 0 || Height == 0 || Width > VpMaxFrameDimension || Height > VpMaxFrameDimension)
        return MF_E_INVALIDMEDIATYPE;
    if ((Width & ((1u << Found->ShiftX) - 1)) != 0 || (Height & ((1u << Found->ShiftY) - 1)) != 0)
        return MF_E_INVALIDMEDIATYPE;

    *Format = Found;
    return S_OK;
}

static
HRESULT
VpCopyType(
    _In_ IMFMediaType* Source,
    _COM_Outptr_ IMFMediaType** Copy)
{
    HRESULT hr;

    hr = MFCreateMediaType(Copy);
    if (FAILED(hr))
        return hr;

    hr = Source->CopyAllItems(*Copy);
    if (FAILED(hr))
    {
        (*Copy)->Release();
        *Copy = nullptr;
    }

    return hr;
}

STDMETHODIMP
VpVideoProcessor::SetInputType(
    _In_ DWORD InputStream,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    const VP_FORMAT* Format = nullptr;
    ComPtr<IMFMediaType> Copy;
    UINT32 Width = 0;
    UINT32 Height = 0;
    HRESULT hr = S_OK;

    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (Type != nullptr)
    {
        hr = ValidateType(Type, FALSE, &Format);
        if (SUCCEEDED(hr))
            hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
        if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
            hr = VpCopyType(Type, &Copy);
    }

    if (SUCCEEDED(hr) && Pending != nullptr && !(Flags & MFT_SET_TYPE_TEST_ONLY))
        hr = MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;

    if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
    {
        InputType = Copy;
        InputFormat = Format;
        InputWidth = Width;
        InputHeight = Height;
        Device.ResetStreaming();
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::SetOutputType(
    _In_ DWORD OutputStream,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    const VP_FORMAT* Format = nullptr;
    ComPtr<IMFMediaType> Copy;
    UINT32 Width = 0;
    UINT32 Height = 0;
    HRESULT hr = S_OK;

    if (OutputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockExclusive(&Lock);
    if (Type != nullptr)
    {
        hr = ValidateType(Type, TRUE, &Format);
        if (SUCCEEDED(hr))
            hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
        if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
            hr = VpCopyType(Type, &Copy);
    }

    if (SUCCEEDED(hr) && Pending != nullptr && !(Flags & MFT_SET_TYPE_TEST_ONLY))
        hr = MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;

    if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
    {
        OutputType = Copy;
        OutputFormat = Format;
        OutputWidth = Width;
        OutputHeight = Height;
        Device.ResetStreaming();
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::GetInputCurrentType(
    _In_ DWORD InputStream,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    hr = (InputType != nullptr) ? VpCopyType(InputType.Get(), Type) : MF_E_TRANSFORM_TYPE_NOT_SET;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::GetOutputCurrentType(
    _In_ DWORD OutputStream,
    _COM_Outptr_ IMFMediaType** Type)
{
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    AcquireSRWLockShared(&Lock);
    hr = (OutputType != nullptr) ? VpCopyType(OutputType.Get(), Type) : MF_E_TRANSFORM_TYPE_NOT_SET;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::GetInputStatus(
    _In_ DWORD InputStream,
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;
    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    /* Windows never reports MFT_INPUT_STATUS_ACCEPT_DATA here */
    *Flags = 0;
    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    HRESULT hr = S_OK;

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
    else if (Pending != nullptr)
        *Flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::SetOutputBounds(
    _In_ LONGLONG LowerBound,
    _In_ LONGLONG UpperBound)
{
    return E_NOTIMPL;
}

STDMETHODIMP
VpVideoProcessor::ProcessEvent(
    _In_ DWORD InputStream,
    _In_ IMFMediaEvent* Event)
{
    return E_NOTIMPL;
}

STDMETHODIMP
VpVideoProcessor::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    ComPtr<IMFDXGIDeviceManager> Manager;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&Lock);
    switch (Message)
    {
        case MFT_MESSAGE_COMMAND_FLUSH:
            Pending.Reset();
            PendingFields = 0;
            Device.ResetHistory();
            break;

        case MFT_MESSAGE_SET_D3D_MANAGER:
            if (Param != 0)
            {
                hr = reinterpret_cast<IUnknown*>(Param)->QueryInterface(IID_PPV_ARGS(&Manager));
                if (FAILED(hr))
                    break;
            }
            Pending.Reset();
            PendingFields = 0;
            hr = Device.SetManager(Manager.Get());
            break;

        default:
            break;
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::ProcessInput(
    _In_ DWORD InputStream,
    _In_ IMFSample* Sample,
    _In_ DWORD Flags)
{
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Dxgi;
    UINT32 Interlace = MFVideoInterlace_Progressive;
    UINT32 SampleInterlaced = 0;
    HRESULT hr = S_OK;

    if (InputStream != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (Sample == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    if (Pending != nullptr)
    {
        ReleaseSRWLockExclusive(&Lock);
        return MF_E_NOTACCEPTING;
    }

    /* The device path deinterlaces by showing each field as its own frame */
    PendingFields = 1;
    NextField = 0;
    if (UsesDevice())
    {
        InputType->GetUINT32(MF_MT_INTERLACE_MODE, &Interlace);
        if (Interlace == MFVideoInterlace_FieldInterleavedUpperFirst || Interlace == MFVideoInterlace_FieldInterleavedLowerFirst)
        {
            PendingFields = 2;
            if (SUCCEEDED(Sample->GetUINT32(MFSampleExtension_Interlaced, &SampleInterlaced)) && !SampleInterlaced)
                PendingFields = 1;
        }
        else if (Interlace == MFVideoInterlace_MixedInterlaceOrProgressive &&
                 SUCCEEDED(Sample->GetUINT32(MFSampleExtension_Interlaced, &SampleInterlaced)) && SampleInterlaced)
        {
            PendingFields = 2;
        }
    }

    /* Windows holds on to the sample even when it cannot use it */
    Pending = Sample;
    if (UsesDevice())
    {
        hr = Sample->GetBufferByIndex(0, &Buffer);
        if (SUCCEEDED(hr))
            hr = Buffer.As(&Dxgi);
    }

    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

static
VOID
VpReadColor(
    _In_ IMFMediaType* Type,
    _In_ const VP_FORMAT* Format,
    _In_ UINT Height,
    _Out_ VP_COLOR* Color)
{
    UINT32 Matrix = MFVideoTransferMatrix_Unknown;
    UINT32 Range = MFNominalRange_Unknown;

    /* Without a matrix deep YUV is BT.2020, and the rest follows the frame height */
    Type->GetUINT32(MF_MT_YUV_MATRIX, &Matrix);
    Type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &Range);
    if (Matrix == MFVideoTransferMatrix_Unknown)
    {
        if (!Format->IsRgb && VpIsDeepFormat(Format))
            Matrix = MFVideoTransferMatrix_BT2020_10;
        else
            Matrix = (Height >= VpHighDefinitionHeight) ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601;
    }

    Color->Matrix = (MFVideoTransferMatrix)Matrix;
    Color->IsFullRange = (Range == MFNominalRange_0_255);
}

VOID
VpVideoProcessor::GetColors(
    _Out_ VP_COLOR* Input,
    _Out_ VP_COLOR* Output) const
{
    VpReadColor(InputType.Get(), InputFormat, InputHeight, Input);
    VpReadColor(OutputType.Get(), OutputFormat, OutputHeight, Output);

    /* YUV of the same depth keeps the coding of the input */
    if (!InputFormat->IsRgb && !OutputFormat->IsRgb && VpIsDeepFormat(InputFormat) == VpIsDeepFormat(OutputFormat))
        *Output = *Input;
}

VOID
VpVideoProcessor::BuildBlit(
    _Out_ VP_BLIT* Blit) const
{
    UINT32 TypeRotation = 0;
    UINT32 ParNumerator = 1;
    UINT32 ParDenominator = 1;
    UINT SourceWidth;
    UINT SourceHeight;
    double PictureAspect;
    double FrameAspect;
    LONG Width;
    LONG Height;
    UINT AlignX;
    UINT AlignY;

    ZeroMemory(Blit, sizeof(*Blit));
    Blit->Source = { 0, 0, (LONG)InputWidth, (LONG)InputHeight };
    if (HasSourceRect)
    {
        Blit->Source.left = std::max<LONG>(SourceRect.left, 0);
        Blit->Source.top = std::max<LONG>(SourceRect.top, 0);
        Blit->Source.right = std::min<LONG>(SourceRect.right, (LONG)InputWidth);
        Blit->Source.bottom = std::min<LONG>(SourceRect.bottom, (LONG)InputHeight);
    }

    /* The override only takes the place of a rotation the input type asks for */
    if (RotationMode == ROTATION_NORMAL)
    {
        InputType->GetUINT32(MF_MT_VIDEO_ROTATION, &TypeRotation);
        Blit->Rotation = TypeRotation % 360;
        if (Blit->Rotation != 0 && HasRotationOverride)
            Blit->Rotation = RotationOverride;
    }

    Blit->MirrorX = (Mirror == MIRROR_HORIZONTAL);
    Blit->MirrorY = (Mirror == MIRROR_VERTICAL);
    Blit->Constriction = Constriction;
    Blit->Border = Border;

    if (HasDestRect)
    {
        Blit->Dest = DestRect;
        return;
    }

    Blit->FillBorder = TRUE;

    /* Without a destination rectangle the picture keeps its shape and is centered */
    SourceWidth = (UINT)(Blit->Source.right - Blit->Source.left);
    SourceHeight = (UINT)(Blit->Source.bottom - Blit->Source.top);
    if (Blit->Rotation == 90 || Blit->Rotation == 270)
        std::swap(SourceWidth, SourceHeight);

    MFGetAttributeRatio(InputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, &ParNumerator, &ParDenominator);
    if (ParNumerator == 0 || ParDenominator == 0)
        ParNumerator = ParDenominator = 1;
    if (Blit->Rotation == 90 || Blit->Rotation == 270)
        std::swap(ParNumerator, ParDenominator);

    PictureAspect = (double)SourceWidth * ParNumerator / ((double)SourceHeight * ParDenominator);
    FrameAspect = (double)OutputWidth / OutputHeight;
    AlignX = 1u << OutputFormat->ShiftX;
    AlignY = 1u << OutputFormat->ShiftY;

    if (PictureAspect > FrameAspect)
    {
        Width = (LONG)OutputWidth;
        Height = (LONG)(OutputWidth / PictureAspect + 0.5);
        Height -= Height % AlignY;
    }
    else
    {
        Height = (LONG)OutputHeight;
        Width = (LONG)(OutputHeight * PictureAspect + 0.5);
        Width -= Width % AlignX;
    }

    Blit->Dest.left = ((LONG)OutputWidth - Width) / 2;
    Blit->Dest.left -= Blit->Dest.left % AlignX;
    Blit->Dest.top = ((LONG)OutputHeight - Height) / 2;
    Blit->Dest.top -= Blit->Dest.top % AlignY;
    Blit->Dest.right = Blit->Dest.left + Width;
    Blit->Dest.bottom = Blit->Dest.top + Height;
}

/* Finds the first line and pitch of a frame in a media buffer, locking it */
static
HRESULT
VpLockFrame(
    _In_ IMFMediaBuffer* Buffer,
    _In_ IMFMediaType* Type,
    _In_ const VP_FORMAT* Format,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ BOOLEAN ForWriting,
    _Out_ VP_PLANES* Planes,
    _Out_ ComPtr<IMF2DBuffer>* Locked2D)
{
    ComPtr<IMF2DBuffer> Buffer2D;
    BYTE* Scanline = nullptr;
    BYTE* Data = nullptr;
    DWORD MaxLength = 0;
    DWORD Length = 0;
    LONG Pitch = 0;
    LONG DefaultPitch = VpGetDefaultPitch(Format, Width);
    UINT32 Stride = 0;
    SIZE_T Needed;
    HRESULT hr;

    Locked2D->Reset();
    if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(&Buffer2D))) && SUCCEEDED(Buffer2D->Lock2D(&Scanline, &Pitch)))
    {
        VpLocatePlanes(Format, Scanline, Pitch, Height, Planes);
        *Locked2D = Buffer2D;
        return S_OK;
    }

    /* A negative default stride makes the buffer bottom up, as DIB style RGB is without one */
    if (SUCCEEDED(Type->GetUINT32(MF_MT_DEFAULT_STRIDE, &Stride)) && (LONG)Stride != 0 && std::abs((LONG)Stride) >= DefaultPitch)
        Pitch = (LONG)Stride;
    else if (VpIsBottomUpByDefault(Format))
        Pitch = -DefaultPitch;
    else
        Pitch = DefaultPitch;

    hr = Buffer->Lock(&Data, &MaxLength, &Length);
    if (FAILED(hr))
        return hr;

    Needed = VpGetFrameBytes(Format, Pitch, Height);
    if ((ForWriting ? MaxLength : Length) < Needed)
    {
        Buffer->Unlock();
        return ForWriting ? MF_E_BUFFERTOOSMALL : E_INVALIDARG;
    }

    if (Pitch < 0)
        Data += (SIZE_T)(-Pitch) * (Height - 1);
    VpLocatePlanes(Format, Data, Pitch, Height, Planes);
    return S_OK;
}

static
VOID
VpUnlockFrame(
    _In_ IMFMediaBuffer* Buffer,
    _In_ const ComPtr<IMF2DBuffer>& Locked2D)
{
    if (Locked2D != nullptr)
        Locked2D->Unlock2D();
    else
        Buffer->Unlock();
}

HRESULT
VpVideoProcessor::ProcessOnCpu(
    _In_ IMFSample* Input,
    _In_ IMFSample* Output)
{
    ComPtr<IMFMediaBuffer> InputBuffer;
    ComPtr<IMFMediaBuffer> OutputBuffer;
    ComPtr<IMF2DBuffer> Input2D;
    ComPtr<IMF2DBuffer> Output2D;
    MFPaletteEntry Palette[256];
    UINT32 PaletteBytes = 0;
    VP_FRAME Source = {};
    VP_FRAME Target = {};
    VP_BLIT Blit;
    HRESULT hr;

    hr = Input->ConvertToContiguousBuffer(&InputBuffer);
    if (SUCCEEDED(hr))
        hr = Output->GetBufferByIndex(0, &OutputBuffer);
    if (FAILED(hr))
        return hr;

    Source.Format = InputFormat;
    Source.Width = InputWidth;
    Source.Height = InputHeight;
    GetColors(&Source.Color, &Target.Color);
    if (SUCCEEDED(InputType->GetBlob(MF_MT_PALETTE, reinterpret_cast<UINT8*>(Palette), sizeof(Palette), &PaletteBytes)))
    {
        Source.Palette = Palette;
        Source.PaletteCount = PaletteBytes / sizeof(Palette[0]);
    }

    Target.Format = OutputFormat;
    Target.Width = OutputWidth;
    Target.Height = OutputHeight;

    BuildBlit(&Blit);

    hr = VpLockFrame(InputBuffer.Get(), InputType.Get(), InputFormat, InputWidth, InputHeight, FALSE, &Source.Planes, &Input2D);
    if (FAILED(hr))
        return hr;

    hr = VpLockFrame(OutputBuffer.Get(), OutputType.Get(), OutputFormat, OutputWidth, OutputHeight, TRUE, &Target.Planes, &Output2D);
    if (SUCCEEDED(hr))
    {
        hr = VpProcessFrame(&Source, &Target, &Blit);
        VpUnlockFrame(OutputBuffer.Get(), Output2D);
    }

    VpUnlockFrame(InputBuffer.Get(), Input2D);
    if (SUCCEEDED(hr))
        OutputBuffer->SetCurrentLength(VpGetImageSize(OutputFormat, OutputWidth, OutputHeight));
    return hr;
}

HRESULT
VpVideoProcessor::ProcessOnDevice(
    _In_ IMFSample* Input,
    _COM_Outptr_ IMFSample** Output)
{
    VP_DEVICE_JOB Job = {};
    UINT32 Interlace = MFVideoInterlace_Progressive;
    UINT32 BottomFirst = 0;
    UINT32 RateNumerator = 0;
    UINT32 RateDenominator = 0;

    Job.Input = Input;
    Job.InputFormat = InputFormat;
    Job.InputWidth = InputWidth;
    Job.InputHeight = InputHeight;
    GetColors(&Job.InputColor, &Job.OutputColor);
    Job.FrameRate = { 30, 1 };
    if (SUCCEEDED(MFGetAttributeRatio(InputType.Get(), MF_MT_FRAME_RATE, &RateNumerator, &RateDenominator)) &&
        RateNumerator != 0 && RateDenominator != 0)
    {
        Job.FrameRate = { RateNumerator, RateDenominator };
    }

    InputType->GetUINT32(MF_MT_INTERLACE_MODE, &Interlace);
    Job.IsInterlaced = (PendingFields == 2);
    Job.IsTopFirst = (Interlace != MFVideoInterlace_FieldInterleavedLowerFirst);
    if (SUCCEEDED(Input->GetUINT32(MFSampleExtension_BottomFieldFirst, &BottomFirst)))
        Job.IsTopFirst = !BottomFirst;
    Job.Field = NextField;

    Job.OutputType = OutputType.Get();
    Job.OutputFormat = OutputFormat;
    Job.OutputWidth = OutputWidth;
    Job.OutputHeight = OutputHeight;

    BuildBlit(&Job.Blit);
    return Device.Process(&Job, Output);
}

STDMETHODIMP
VpVideoProcessor::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD OutputBufferCount,
    _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
    _Out_ DWORD* Status)
{
    ComPtr<IMFSample> Produced;
    ComPtr<IMFMediaBuffer> Buffer;
    ComPtr<IMFDXGIBuffer> Dxgi;
    LONGLONG Time = 0;
    LONGLONG Duration = 0;
    HRESULT hr;

    if (OutputBufferCount != 1)
        return E_INVALIDARG;
    if (OutputSamples == nullptr || Status == nullptr)
        return E_POINTER;

    *Status = 0;
    OutputSamples->dwStatus = 0;
    OutputSamples->pEvents = nullptr;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr || OutputType == nullptr)
    {
        hr = MF_E_TRANSFORM_TYPE_NOT_SET;
        goto Exit;
    }

    if (!UsesDevice() && OutputSamples->pSample == nullptr)
    {
        hr = E_INVALIDARG;
        goto Exit;
    }

    if (Pending == nullptr)
    {
        hr = MF_E_TRANSFORM_NEED_MORE_INPUT;
        goto Exit;
    }

    hr = Pending->GetSampleTime(&Time);
    if (FAILED(hr))
    {
        hr = MF_E_NO_SAMPLE_TIMESTAMP;
        goto Exit;
    }

    if (FAILED(Pending->GetSampleDuration(&Duration)))
        Duration = 0;

    if (UsesDevice())
    {
        hr = Pending->GetBufferByIndex(0, &Buffer);
        if (SUCCEEDED(hr))
            hr = Buffer.As(&Dxgi);
        if (SUCCEEDED(hr))
            hr = ProcessOnDevice(Pending.Get(), &Produced);
        if (FAILED(hr))
            goto Exit;

        /* Each field of an interlaced frame takes half of its time */
        if (PendingFields == 2)
        {
            Duration /= 2;
            Time += Duration * NextField;
        }

        Produced->SetSampleTime(Time);
        Produced->SetSampleDuration(Duration);
        OutputSamples->pSample = Produced.Detach();
    }
    else
    {
        hr = ProcessOnCpu(Pending.Get(), OutputSamples->pSample);
        if (FAILED(hr))
            goto Exit;

        OutputSamples->pSample->SetSampleTime(Time);
        OutputSamples->pSample->SetSampleDuration(Duration);
        OutputSamples->pSample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        OutputSamples->pSample->SetUINT32(MFSampleExtension_Interlaced, FALSE);
    }

    NextField++;
    if (NextField >= PendingFields)
    {
        Pending.Reset();
        PendingFields = 0;
        NextField = 0;
    }

Exit:
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
VpVideoProcessor::SetBorderColor(
    _In_opt_ MFARGB* BorderColor)
{
    AcquireSRWLockExclusive(&Lock);
    if (BorderColor != nullptr)
        Border = *BorderColor;
    else
        Border = VpDefaultBorder;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetSourceRectangle(
    _In_opt_ RECT* Rect)
{
    AcquireSRWLockExclusive(&Lock);
    HasSourceRect = (Rect != nullptr);
    if (Rect != nullptr)
        SourceRect = *Rect;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetDestinationRectangle(
    _In_opt_ RECT* Rect)
{
    AcquireSRWLockExclusive(&Lock);
    HasDestRect = (Rect != nullptr);
    if (Rect != nullptr)
        DestRect = *Rect;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetMirror(
    _In_ MF_VIDEO_PROCESSOR_MIRROR NewMirror)
{
    AcquireSRWLockExclusive(&Lock);
    Mirror = NewMirror;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetRotation(
    _In_ MF_VIDEO_PROCESSOR_ROTATION Rotation)
{
    AcquireSRWLockExclusive(&Lock);
    RotationMode = Rotation;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetConstrictionSize(
    _In_opt_ SIZE* ConstrictionSize)
{
    AcquireSRWLockExclusive(&Lock);
    if (ConstrictionSize != nullptr)
        Constriction = *ConstrictionSize;
    else
        Constriction = {};
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetRotationOverride(
    _In_ UINT Rotation)
{
    if (Rotation % 90 != 0 || Rotation >= 360)
        return E_INVALIDARG;

    AcquireSRWLockExclusive(&Lock);
    HasRotationOverride = TRUE;
    RotationOverride = Rotation;
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::EnableHardwareEffects(
    _In_ BOOL Enabled)
{
    /* No driver effects are exposed */
    return MF_E_INVALIDREQUEST;
}

STDMETHODIMP
VpVideoProcessor::GetSupportedHardwareEffects(
    _Out_ UINT* Support)
{
    if (Support == nullptr)
        return E_POINTER;

    *Support = 0;
    return MF_E_INVALIDREQUEST;
}

STDMETHODIMP
VpVideoProcessor::GetNaturalOutputType(
    _Outptr_ IMFMediaType** Type)
{
    ComPtr<IMFMediaType> Natural;
    GUID Subtype = GUID_NULL;
    UINT32 Width = 0;
    UINT32 Height = 0;
    UINT32 Numerator = 0;
    UINT32 Denominator = 0;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr)
    {
        ReleaseSRWLockShared(&Lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    /* The input as a progressive, square pixel picture with no rotation, 3D or color hints */
    hr = MFCreateMediaType(&Natural);
    if (SUCCEEDED(hr))
        hr = Natural->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr) && SUCCEEDED(InputType->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        hr = Natural->SetGUID(MF_MT_SUBTYPE, Subtype);
    if (SUCCEEDED(hr) && SUCCEEDED(MFGetAttributeSize(InputType.Get(), MF_MT_FRAME_SIZE, &Width, &Height)))
        hr = MFSetAttributeSize(Natural.Get(), MF_MT_FRAME_SIZE, Width, Height);
    if (SUCCEEDED(hr) && SUCCEEDED(MFGetAttributeRatio(InputType.Get(), MF_MT_FRAME_RATE, &Numerator, &Denominator)))
        hr = MFSetAttributeRatio(Natural.Get(), MF_MT_FRAME_RATE, Numerator, Denominator);
    if (SUCCEEDED(hr))
        hr = Natural->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(Natural.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr))
        hr = Natural->SetUINT32(MF_MT_VIDEO_3D, FALSE);
    if (SUCCEEDED(hr))
        hr = Natural->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_Unknown);
    if (SUCCEEDED(hr))
        hr = Natural->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_Unknown);
    if (SUCCEEDED(hr))
        hr = Natural->SetUINT32(MF_MT_VIDEO_ROTATION, MFVideoRotationFormat_0);
    ReleaseSRWLockShared(&Lock);

    if (SUCCEEDED(hr))
        *Type = Natural.Detach();
    return hr;
}

STDMETHODIMP
VpVideoProcessor::EnableSphericalVideoProcessing(
    _In_ BOOL Enable,
    _In_ MFVideoSphericalFormat Format,
    _In_ MFVideoSphericalProjectionMode ProjectionMode)
{
    /* Spherical projection needs the shader geometry path, which ReactX does not have */
    return MF_E_UNSUPPORTED_FORMAT;
}

STDMETHODIMP
VpVideoProcessor::SetSphericalVideoProperties(
    _In_ float X,
    _In_ float Y,
    _In_ float Z,
    _In_ float W,
    _In_ float FieldOfView)
{
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetOutputDevice(
    _In_ IUnknown* OutputDevice)
{
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

STDMETHODIMP
VpVideoProcessor::RegisterThreadsEx(
    _Inout_ DWORD* TaskIndex,
    _In_ LPCWSTR ClassName,
    _In_ LONG BasePriority)
{
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::UnregisterThreads(VOID)
{
    return S_OK;
}

STDMETHODIMP
VpVideoProcessor::SetWorkQueueEx(
    _In_ DWORD WorkQueueId,
    _In_ LONG BasePriority)
{
    return S_OK;
}
