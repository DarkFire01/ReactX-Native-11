/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The frame stitcher and histogram transforms msvproc also serves
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* What tells the two helper transforms apart */
struct VP_HELPER_CONFIG
{
    const DWORD* InputCodes;
    UINT InputCount;
    DWORD OutputFlags;

    /* The stitcher wants a frame size and an output that matches the input */
    BOOLEAN ChecksSize;
};

/* P010, NV12, ARGB32 and ARGB64F */
static const DWORD VpStitcherInputs[] = { 0x30313050, 0x3231564E, 21, 113 };

/* ARGB32 and RGB32 */
static const DWORD VpHistogramInputs[] = { 21, 22 };

static const VP_HELPER_CONFIG VpStitcherConfig =
{
    VpStitcherInputs,
    _countof(VpStitcherInputs),
    MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE | MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
        MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES,
    TRUE,
};

static const VP_HELPER_CONFIG VpHistogramConfig =
{
    VpHistogramInputs,
    _countof(VpHistogramInputs),
    0,
    FALSE,
};

/* A one in, one out transform that hands frames through unchanged; the analysis Windows does is not reproduced */
class VpHelperTransform final : public IMFTransform
{
public:
    explicit VpHelperTransform(
        _In_ const VP_HELPER_CONFIG* Config)
        : Config(Config)
    {
        InterlockedIncrement(&VpObjectCount);
    }

    ~VpHelperTransform()
    {
        InterlockedDecrement(&VpObjectCount);
    }

    HRESULT
    Initialize(VOID)
    {
        HRESULT hr;

        hr = MFCreateAttributes(&Attributes, 1);
        if (SUCCEEDED(hr))
            hr = Attributes->SetUINT32(MF_SA_D3D11_AWARE, TRUE);
        return hr;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;

        if (Riid != __uuidof(IUnknown) && Riid != __uuidof(IMFTransform))
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        *Object = static_cast<IMFTransform*>(this);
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
    GetStreamLimits(
        _Out_ DWORD* InputMinimum,
        _Out_ DWORD* InputMaximum,
        _Out_ DWORD* OutputMinimum,
        _Out_ DWORD* OutputMaximum) override
    {
        if (InputMinimum == nullptr || InputMaximum == nullptr || OutputMinimum == nullptr || OutputMaximum == nullptr)
            return E_POINTER;

        *InputMinimum = *InputMaximum = *OutputMinimum = *OutputMaximum = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* InputStreams,
        _Out_ DWORD* OutputStreams) override
    {
        if (InputStreams == nullptr || OutputStreams == nullptr)
            return E_POINTER;

        *InputStreams = 1;
        *OutputStreams = 1;
        return S_OK;
    }

    STDMETHODIMP
    GetStreamIDs(
        _In_ DWORD InputIdCount,
        _Out_writes_(InputIdCount) DWORD* InputIds,
        _In_ DWORD OutputIdCount,
        _Out_writes_(OutputIdCount) DWORD* OutputIds) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputStreamInfo(
        _In_ DWORD InputStream,
        _Out_ MFT_INPUT_STREAM_INFO* Info) override
    {
        if (Info == nullptr)
            return E_POINTER;
        if (InputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        ZeroMemory(Info, sizeof(*Info));
        return S_OK;
    }

    STDMETHODIMP
    GetOutputStreamInfo(
        _In_ DWORD OutputStream,
        _Out_ MFT_OUTPUT_STREAM_INFO* Info) override
    {
        if (Info == nullptr)
            return E_POINTER;
        if (OutputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        ZeroMemory(Info, sizeof(*Info));
        Info->dwFlags = Config->OutputFlags;
        return S_OK;
    }

    STDMETHODIMP
    GetAttributes(
        _COM_Outptr_ IMFAttributes** Result) override
    {
        if (Result == nullptr)
            return E_POINTER;

        *Result = Attributes.Get();
        (*Result)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    GetInputStreamAttributes(
        _In_ DWORD InputStream,
        _COM_Outptr_ IMFAttributes** Result) override
    {
        if (Result != nullptr)
            *Result = nullptr;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetOutputStreamAttributes(
        _In_ DWORD OutputStream,
        _COM_Outptr_ IMFAttributes** Result) override
    {
        if (Result != nullptr)
            *Result = nullptr;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    DeleteInputStream(
        _In_ DWORD StreamId) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    AddInputStreams(
        _In_ DWORD Count,
        _In_reads_(Count) DWORD* StreamIds) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetInputAvailableType(
        _In_ DWORD InputStream,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        HRESULT hr;

        if (Type == nullptr)
            return E_POINTER;

        *Type = nullptr;
        if (InputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (TypeIndex >= Config->InputCount)
            return MF_E_NO_MORE_TYPES;

        hr = MFCreateMediaType(Type);
        if (SUCCEEDED(hr))
            hr = (*Type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr))
            hr = (*Type)->SetGUID(MF_MT_SUBTYPE, VpSubtypeFromCode(Config->InputCodes[TypeIndex]));
        return hr;
    }

    STDMETHODIMP
    GetOutputAvailableType(
        _In_ DWORD OutputStream,
        _In_ DWORD TypeIndex,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        HRESULT hr = MF_E_NO_MORE_TYPES;

        if (Type == nullptr)
            return E_POINTER;

        *Type = nullptr;
        if (OutputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        /* The output is the input type */
        AcquireSRWLockShared(&Lock);
        if (InputType != nullptr && TypeIndex == 0)
        {
            hr = MFCreateMediaType(Type);
            if (SUCCEEDED(hr))
                hr = InputType->CopyAllItems(*Type);
        }
        ReleaseSRWLockShared(&Lock);
        return hr;
    }

    STDMETHODIMP
    SetInputType(
        _In_ DWORD InputStream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override
    {
        HRESULT hr;

        if (InputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        hr = (Type != nullptr) ? Validate(Type) : S_OK;
        if (FAILED(hr) || (Flags & MFT_SET_TYPE_TEST_ONLY))
            return hr;

        AcquireSRWLockExclusive(&Lock);
        InputType = Type;
        ReleaseSRWLockExclusive(&Lock);
        return S_OK;
    }

    STDMETHODIMP
    SetOutputType(
        _In_ DWORD OutputStream,
        _In_opt_ IMFMediaType* Type,
        _In_ DWORD Flags) override
    {
        BOOL IsMatch = FALSE;
        HRESULT hr;

        if (OutputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        hr = (Type != nullptr) ? Validate(Type) : S_OK;
        if (FAILED(hr))
            return hr;

        AcquireSRWLockExclusive(&Lock);
        if (Config->ChecksSize && Type != nullptr && InputType != nullptr &&
            (FAILED(InputType->Compare(Type, MF_ATTRIBUTES_MATCH_INTERSECTION, &IsMatch)) || !IsMatch))
        {
            hr = MF_E_INVALIDMEDIATYPE;
        }
        if (SUCCEEDED(hr) && !(Flags & MFT_SET_TYPE_TEST_ONLY))
            OutputType = Type;
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

    STDMETHODIMP
    GetInputCurrentType(
        _In_ DWORD InputStream,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        return GetCurrent(InputStream, InputType, Type);
    }

    STDMETHODIMP
    GetOutputCurrentType(
        _In_ DWORD OutputStream,
        _COM_Outptr_ IMFMediaType** Type) override
    {
        return GetCurrent(OutputStream, OutputType, Type);
    }

    STDMETHODIMP
    GetInputStatus(
        _In_ DWORD InputStream,
        _Out_ DWORD* Flags) override
    {
        HRESULT hr = S_OK;

        if (Flags == nullptr)
            return E_POINTER;
        if (InputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        AcquireSRWLockShared(&Lock);
        *Flags = (Pending == nullptr) ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
        if (InputType == nullptr || OutputType == nullptr)
        {
            *Flags = 0;
            hr = MF_E_TRANSFORM_TYPE_NOT_SET;
        }
        ReleaseSRWLockShared(&Lock);
        return hr;
    }

    STDMETHODIMP
    GetOutputStatus(
        _Out_ DWORD* Flags) override
    {
        HRESULT hr = S_OK;

        if (Flags == nullptr)
            return E_POINTER;

        AcquireSRWLockShared(&Lock);
        *Flags = (Pending != nullptr) ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
        if (InputType == nullptr || OutputType == nullptr)
        {
            *Flags = 0;
            hr = MF_E_TRANSFORM_TYPE_NOT_SET;
        }
        ReleaseSRWLockShared(&Lock);
        return hr;
    }

    STDMETHODIMP
    SetOutputBounds(
        _In_ LONGLONG LowerBound,
        _In_ LONGLONG UpperBound) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessEvent(
        _In_ DWORD InputStream,
        _In_ IMFMediaEvent* Event) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    ProcessMessage(
        _In_ MFT_MESSAGE_TYPE Message,
        _In_ ULONG_PTR Param) override
    {
        if (Message == MFT_MESSAGE_COMMAND_FLUSH)
        {
            AcquireSRWLockExclusive(&Lock);
            Pending.Reset();
            ReleaseSRWLockExclusive(&Lock);
        }

        return S_OK;
    }

    STDMETHODIMP
    ProcessInput(
        _In_ DWORD InputStream,
        _In_ IMFSample* Sample,
        _In_ DWORD Flags) override
    {
        HRESULT hr = S_OK;

        if (InputStream != 0)
            return MF_E_INVALIDSTREAMNUMBER;
        if (Sample == nullptr)
            return E_POINTER;

        AcquireSRWLockExclusive(&Lock);
        if (InputType == nullptr || OutputType == nullptr)
            hr = MF_E_TRANSFORM_TYPE_NOT_SET;
        else if (Pending != nullptr)
            hr = MF_E_NOTACCEPTING;
        else
            Pending = Sample;
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

    STDMETHODIMP
    ProcessOutput(
        _In_ DWORD Flags,
        _In_ DWORD OutputBufferCount,
        _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
        _Out_ DWORD* Status) override
    {
        HRESULT hr;

        if (OutputBufferCount != 1)
            return E_INVALIDARG;
        if (OutputSamples == nullptr || Status == nullptr)
            return E_POINTER;

        *Status = 0;
        AcquireSRWLockExclusive(&Lock);
        if (InputType == nullptr || OutputType == nullptr)
            hr = MF_E_TRANSFORM_TYPE_NOT_SET;
        else if (Pending == nullptr)
            hr = MF_E_TRANSFORM_NEED_MORE_INPUT;
        else
            hr = HandOver(OutputSamples);
        ReleaseSRWLockExclusive(&Lock);
        return hr;
    }

private:
    HRESULT
    Validate(
        _In_ IMFMediaType* Type)
    {
        GUID Major = GUID_NULL;
        GUID Subtype = GUID_NULL;
        UINT32 Width = 0;
        UINT32 Height = 0;
        UINT Index;
        HRESULT hr;

        if (FAILED(Type->GetGUID(MF_MT_MAJOR_TYPE, &Major)) || Major != MFMediaType_Video ||
            FAILED(Type->GetGUID(MF_MT_SUBTYPE, &Subtype)))
        {
            return MF_E_INVALIDMEDIATYPE;
        }

        for (Index = 0; Index < Config->InputCount; Index++)
        {
            if (VpSubtypeFromCode(Config->InputCodes[Index]) == Subtype)
                break;
        }
        if (Index == Config->InputCount)
            return MF_E_INVALIDMEDIATYPE;

        if (!Config->ChecksSize)
            return S_OK;

        hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
        if (FAILED(hr))
            return hr;

        return (Width == 0 || Height == 0) ? MF_E_INVALIDMEDIATYPE : S_OK;
    }

    HRESULT
    GetCurrent(
        _In_ DWORD Stream,
        _In_ const ComPtr<IMFMediaType>& Current,
        _COM_Outptr_ IMFMediaType** Type)
    {
        HRESULT hr = MF_E_TRANSFORM_TYPE_NOT_SET;

        if (Type == nullptr)
            return E_POINTER;

        *Type = nullptr;
        if (Stream != 0)
            return MF_E_INVALIDSTREAMNUMBER;

        AcquireSRWLockShared(&Lock);
        if (Current != nullptr)
        {
            *Type = Current.Get();
            (*Type)->AddRef();
            hr = S_OK;
        }
        ReleaseSRWLockShared(&Lock);
        return hr;
    }

    /* Both helpers hand the input sample itself back out */
    HRESULT
    HandOver(
        _Inout_ MFT_OUTPUT_DATA_BUFFER* Output)
    {
        Output->pSample = Pending.Detach();
        return S_OK;
    }

    const VP_HELPER_CONFIG* Config;
    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;
    ComPtr<IMFAttributes> Attributes;
    ComPtr<IMFMediaType> InputType;
    ComPtr<IMFMediaType> OutputType;
    ComPtr<IMFSample> Pending;
};

static
HRESULT
VpCreateHelper(
    _In_ const VP_HELPER_CONFIG* Config,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    VpHelperTransform* Helper;
    HRESULT hr;

    *Object = nullptr;
    Helper = new (std::nothrow) VpHelperTransform(Config);
    if (Helper == nullptr)
        return E_OUTOFMEMORY;

    hr = Helper->Initialize();
    if (SUCCEEDED(hr))
        hr = Helper->QueryInterface(Riid, Object);
    Helper->Release();
    return hr;
}

HRESULT
VpCreateFrameStitcher(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return VpCreateHelper(&VpStitcherConfig, Riid, Object);
}

HRESULT
VpCreateHistogram(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    return VpCreateHelper(&VpHistogramConfig, Riid, Object);
}
