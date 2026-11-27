/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Synchronous one in, one out transform shared by the decoders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "transform.hpp"

#include <math.h>

/* Holds the transform lock for one scope */
class AudLockHolder
{
public:
    explicit AudLockHolder(
        _In_ SRWLOCK* Lock)
        : Lock(Lock)
    {
        AcquireSRWLockExclusive(Lock);
    }

    ~AudLockHolder()
    {
        ReleaseSRWLockExclusive(Lock);
    }

private:
    SRWLOCK* Lock;
};

AudTransform::AudTransform()
{
    InterlockedIncrement(&AudObjectCount);
}

AudTransform::~AudTransform()
{
    InterlockedDecrement(&AudObjectCount);
}

HRESULT
AudTransform::InitializeBase(
    _In_ UINT32 AttributeCount)
{
    return MFCreateAttributes(&Attributes, AttributeCount);
}

STDMETHODIMP
AudTransform::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFTransform))
    {
        *Object = static_cast<IMFTransform*>(this);
    }
    else if (Riid == __uuidof(IMFAttributes))
    {
        *Object = static_cast<IMFAttributes*>(this);
    }
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
AudTransform::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
AudTransform::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
AudTransform::GetStreamLimits(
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
AudTransform::GetStreamCount(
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
AudTransform::GetStreamIDs(
    _In_ DWORD InputIdArraySize,
    _Out_writes_(InputIdArraySize) DWORD* InputIds,
    _In_ DWORD OutputIdArraySize,
    _Out_writes_(OutputIdArraySize) DWORD* OutputIds)
{
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::GetInputStreamInfo(
    _In_ DWORD InputStreamId,
    _Out_ MFT_INPUT_STREAM_INFO* StreamInfo)
{
    AudLockHolder Holder(&Lock);

    if (StreamInfo == nullptr)
        return E_POINTER;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    ZeroMemory(StreamInfo, sizeof(*StreamInfo));
    FillInputInfo(StreamInfo);
    return S_OK;
}

STDMETHODIMP
AudTransform::GetOutputStreamInfo(
    _In_ DWORD OutputStreamId,
    _Out_ MFT_OUTPUT_STREAM_INFO* StreamInfo)
{
    AudLockHolder Holder(&Lock);

    if (StreamInfo == nullptr)
        return E_POINTER;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    ZeroMemory(StreamInfo, sizeof(*StreamInfo));
    FillOutputInfo(StreamInfo);
    return S_OK;
}

STDMETHODIMP
AudTransform::GetAttributes(
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store == nullptr)
        return E_POINTER;

    *Store = static_cast<IMFAttributes*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP
AudTransform::GetInputStreamAttributes(
    _In_ DWORD InputStreamId,
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store != nullptr)
        *Store = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::GetOutputStreamAttributes(
    _In_ DWORD OutputStreamId,
    _COM_Outptr_ IMFAttributes** Store)
{
    if (Store != nullptr)
        *Store = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::DeleteInputStream(
    _In_ DWORD StreamId)
{
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::AddInputStreams(
    _In_ DWORD Streams,
    _In_ DWORD* StreamIds)
{
    return E_NOTIMPL;
}

HRESULT
AudTransform::CloneType(
    _In_ IMFMediaType* Type,
    _COM_Outptr_ IMFMediaType** Clone)
{
    HRESULT hr;

    hr = MFCreateMediaType(Clone);
    if (SUCCEEDED(hr))
        hr = Type->CopyAllItems(*Clone);
    if (FAILED(hr) && *Clone != nullptr)
    {
        (*Clone)->Release();
        *Clone = nullptr;
    }

    return hr;
}

STDMETHODIMP
AudTransform::GetInputAvailableType(
    _In_ DWORD InputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    AudLockHolder Holder(&Lock);

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    return GetInputTypeAt(TypeIndex, Type);
}

STDMETHODIMP
AudTransform::GetOutputAvailableType(
    _In_ DWORD OutputStreamId,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    AudLockHolder Holder(&Lock);

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (InputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    return GetOutputTypeAt(TypeIndex, Type);
}

STDMETHODIMP
AudTransform::SetInputType(
    _In_ DWORD InputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    AudLockHolder Holder(&Lock);
    ComPtr<IMFMediaType> Copy;
    HRESULT hr;

    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (Type == nullptr)
    {
        if (Flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        InputType.Reset();
        OutputType.Reset();
        Pending.Reset();
        OnTypesChanged(TRUE);
        return S_OK;
    }

    hr = CheckInputType(Type);
    if (FAILED(hr) || (Flags & MFT_SET_TYPE_TEST_ONLY))
        return hr;

    hr = CloneType(Type, &Copy);
    if (FAILED(hr))
        return hr;

    InputType = Copy;
    OutputType.Reset();
    Pending.Reset();
    OnTypesChanged(TRUE);
    return S_OK;
}

STDMETHODIMP
AudTransform::SetOutputType(
    _In_ DWORD OutputStreamId,
    _In_opt_ IMFMediaType* Type,
    _In_ DWORD Flags)
{
    AudLockHolder Holder(&Lock);
    ComPtr<IMFMediaType> Copy;
    HRESULT hr;

    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (Type == nullptr)
    {
        if (Flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        OutputType.Reset();
        OnTypesChanged(FALSE);
        return S_OK;
    }

    if (InputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    hr = CheckOutputType(Type);
    if (FAILED(hr) || (Flags & MFT_SET_TYPE_TEST_ONLY))
        return hr;

    hr = CloneType(Type, &Copy);
    if (FAILED(hr))
        return hr;

    OutputType = Copy;
    OnTypesChanged(FALSE);
    return S_OK;
}

STDMETHODIMP
AudTransform::GetInputCurrentType(
    _In_ DWORD InputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    AudLockHolder Holder(&Lock);

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (InputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    return CloneType(InputType.Get(), Type);
}

STDMETHODIMP
AudTransform::GetOutputCurrentType(
    _In_ DWORD OutputStreamId,
    _COM_Outptr_ IMFMediaType** Type)
{
    AudLockHolder Holder(&Lock);

    if (Type == nullptr)
        return E_POINTER;

    *Type = nullptr;
    if (OutputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (OutputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    return CloneType(OutputType.Get(), Type);
}

STDMETHODIMP
AudTransform::GetInputStatus(
    _In_ DWORD InputStreamId,
    _Out_ DWORD* Flags)
{
    AudLockHolder Holder(&Lock);

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (InputType == nullptr || OutputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    if (Pending == nullptr)
        *Flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}

STDMETHODIMP
AudTransform::GetOutputStatus(
    _Out_ DWORD* Flags)
{
    AudLockHolder Holder(&Lock);

    if (Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    if (InputType == nullptr || OutputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    if (Pending != nullptr)
        *Flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    return S_OK;
}

STDMETHODIMP
AudTransform::SetOutputBounds(
    _In_ LONGLONG LowerBound,
    _In_ LONGLONG UpperBound)
{
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::ProcessEvent(
    _In_ DWORD InputStreamId,
    _In_ IMFMediaEvent* Event)
{
    return E_NOTIMPL;
}

STDMETHODIMP
AudTransform::ProcessMessage(
    _In_ MFT_MESSAGE_TYPE Message,
    _In_ ULONG_PTR Param)
{
    AudLockHolder Holder(&Lock);

    switch (Message)
    {
        case MFT_MESSAGE_COMMAND_FLUSH:
            Pending.Reset();
            OnFlush();
            break;

        case MFT_MESSAGE_COMMAND_DRAIN:
            OnDrain();
            break;

        case MFT_MESSAGE_SET_D3D_MANAGER:
            if (Param != 0)
                return E_NOTIMPL;
            break;

        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
            OnStreamBoundary();
            break;

        default:
            break;
    }

    return S_OK;
}

STDMETHODIMP
AudTransform::ProcessInput(
    _In_ DWORD InputStreamId,
    _In_ IMFSample* Sample,
    _In_ DWORD Flags)
{
    AudLockHolder Holder(&Lock);

    if (Sample == nullptr)
        return E_POINTER;
    if (InputStreamId != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (InputType == nullptr || OutputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (Pending != nullptr)
        return MF_E_NOTACCEPTING;

    Pending = Sample;
    return S_OK;
}

STDMETHODIMP
AudTransform::ProcessOutput(
    _In_ DWORD Flags,
    _In_ DWORD OutputBufferCount,
    _Inout_updates_(OutputBufferCount) MFT_OUTPUT_DATA_BUFFER* OutputSamples,
    _Out_ DWORD* Status)
{
    AudLockHolder Holder(&Lock);

    if (OutputSamples == nullptr || Status == nullptr)
        return E_POINTER;

    *Status = 0;
    if (OutputBufferCount != 1)
        return E_INVALIDARG;
    if (InputType == nullptr || OutputType == nullptr)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (OutputSamples[0].pSample == nullptr)
        return E_INVALIDARG;

    OutputSamples[0].dwStatus = 0;
    return Produce(&OutputSamples[0]);
}

STDMETHODIMP
AudTransform::GetItem(
    _In_ REFGUID Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    return Attributes->GetItem(Key, Value);
}

STDMETHODIMP
AudTransform::GetItemType(
    _In_ REFGUID Key,
    _Out_ MF_ATTRIBUTE_TYPE* Type)
{
    return Attributes->GetItemType(Key, Type);
}

STDMETHODIMP
AudTransform::CompareItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value,
    _Out_ BOOL* Result)
{
    return Attributes->CompareItem(Key, Value, Result);
}

STDMETHODIMP
AudTransform::Compare(
    _In_ IMFAttributes* Theirs,
    _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
    _Out_ BOOL* Result)
{
    return Attributes->Compare(Theirs, MatchType, Result);
}

STDMETHODIMP
AudTransform::GetUINT32(
    _In_ REFGUID Key,
    _Out_ UINT32* Value)
{
    return Attributes->GetUINT32(Key, Value);
}

STDMETHODIMP
AudTransform::GetUINT64(
    _In_ REFGUID Key,
    _Out_ UINT64* Value)
{
    return Attributes->GetUINT64(Key, Value);
}

STDMETHODIMP
AudTransform::GetDouble(
    _In_ REFGUID Key,
    _Out_ double* Value)
{
    return Attributes->GetDouble(Key, Value);
}

STDMETHODIMP
AudTransform::GetGUID(
    _In_ REFGUID Key,
    _Out_ GUID* Value)
{
    return Attributes->GetGUID(Key, Value);
}

STDMETHODIMP
AudTransform::GetStringLength(
    _In_ REFGUID Key,
    _Out_ UINT32* Length)
{
    return Attributes->GetStringLength(Key, Length);
}

STDMETHODIMP
AudTransform::GetString(
    _In_ REFGUID Key,
    _Out_writes_(Size) LPWSTR Value,
    _In_ UINT32 Size,
    _Inout_opt_ UINT32* Length)
{
    return Attributes->GetString(Key, Value, Size, Length);
}

STDMETHODIMP
AudTransform::GetAllocatedString(
    _In_ REFGUID Key,
    _Out_ LPWSTR* Value,
    _Out_ UINT32* Length)
{
    return Attributes->GetAllocatedString(Key, Value, Length);
}

STDMETHODIMP
AudTransform::GetBlobSize(
    _In_ REFGUID Key,
    _Out_ UINT32* Size)
{
    return Attributes->GetBlobSize(Key, Size);
}

STDMETHODIMP
AudTransform::GetBlob(
    _In_ REFGUID Key,
    _Out_writes_bytes_(Size) UINT8* Buffer,
    _In_ UINT32 Size,
    _Inout_opt_ UINT32* BlobSize)
{
    return Attributes->GetBlob(Key, Buffer, Size, BlobSize);
}

STDMETHODIMP
AudTransform::GetAllocatedBlob(
    _In_ REFGUID Key,
    _Out_ UINT8** Buffer,
    _Out_ UINT32* Size)
{
    return Attributes->GetAllocatedBlob(Key, Buffer, Size);
}

STDMETHODIMP
AudTransform::GetUnknown(
    _In_ REFGUID Key,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    return Attributes->GetUnknown(Key, Riid, Object);
}

STDMETHODIMP
AudTransform::SetItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value)
{
    return Attributes->SetItem(Key, Value);
}

STDMETHODIMP
AudTransform::DeleteItem(
    _In_ REFGUID Key)
{
    return Attributes->DeleteItem(Key);
}

STDMETHODIMP
AudTransform::DeleteAllItems(VOID)
{
    return Attributes->DeleteAllItems();
}

STDMETHODIMP
AudTransform::SetUINT32(
    _In_ REFGUID Key,
    _In_ UINT32 Value)
{
    return Attributes->SetUINT32(Key, Value);
}

STDMETHODIMP
AudTransform::SetUINT64(
    _In_ REFGUID Key,
    _In_ UINT64 Value)
{
    return Attributes->SetUINT64(Key, Value);
}

STDMETHODIMP
AudTransform::SetDouble(
    _In_ REFGUID Key,
    _In_ double Value)
{
    return Attributes->SetDouble(Key, Value);
}

STDMETHODIMP
AudTransform::SetGUID(
    _In_ REFGUID Key,
    _In_ REFGUID Value)
{
    return Attributes->SetGUID(Key, Value);
}

STDMETHODIMP
AudTransform::SetString(
    _In_ REFGUID Key,
    _In_ LPCWSTR Value)
{
    return Attributes->SetString(Key, Value);
}

STDMETHODIMP
AudTransform::SetBlob(
    _In_ REFGUID Key,
    _In_reads_bytes_(Size) const UINT8* Buffer,
    _In_ UINT32 Size)
{
    return Attributes->SetBlob(Key, Buffer, Size);
}

STDMETHODIMP
AudTransform::SetUnknown(
    _In_ REFGUID Key,
    _In_opt_ IUnknown* Unknown)
{
    return Attributes->SetUnknown(Key, Unknown);
}

STDMETHODIMP
AudTransform::LockStore(VOID)
{
    return Attributes->LockStore();
}

STDMETHODIMP
AudTransform::UnlockStore(VOID)
{
    return Attributes->UnlockStore();
}

STDMETHODIMP
AudTransform::GetCount(
    _Out_ UINT32* Items)
{
    return Attributes->GetCount(Items);
}

STDMETHODIMP
AudTransform::GetItemByIndex(
    _In_ UINT32 Index,
    _Out_ GUID* Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    return Attributes->GetItemByIndex(Index, Key, Value);
}

STDMETHODIMP
AudTransform::CopyAllItems(
    _In_ IMFAttributes* Destination)
{
    return Attributes->CopyAllItems(Destination);
}

HRESULT
AudWritePcm(
    _In_ IMFSample* Sample,
    _In_reads_(Frames * Channels) const float* Samples,
    _In_ UINT32 Frames,
    _In_ UINT32 Channels,
    _In_ BOOLEAN IsFloat)
{
    ComPtr<IMFMediaBuffer> Buffer;
    UINT32 Count = Frames * Channels;
    DWORD Needed = Count * (IsFloat ? sizeof(float) : sizeof(INT16));
    DWORD Capacity = 0;
    BYTE* Data = nullptr;
    UINT32 Index;
    HRESULT hr;

    hr = Sample->GetBufferByIndex(0, &Buffer);
    if (FAILED(hr))
        return hr;

    hr = Buffer->Lock(&Data, &Capacity, nullptr);
    if (FAILED(hr))
        return hr;

    if (Capacity < Needed)
    {
        Buffer->Unlock();
        return MF_E_BUFFERTOOSMALL;
    }

    if (IsFloat)
    {
        memcpy(Data, Samples, Needed);
    }
    else
    {
        INT16* Pcm = reinterpret_cast<INT16*>(Data);

        for (Index = 0; Index < Count; Index++)
        {
            float Scaled = roundf(Samples[Index] * 32768.0f);

            /* Halves round away from zero, as the system decoders do */
            if (Scaled >= 32767.0f)
                Pcm[Index] = 32767;
            else if (Scaled <= -32768.0f)
                Pcm[Index] = -32768;
            else
                Pcm[Index] = (INT16)Scaled;
        }
    }

    Buffer->Unlock();
    return Buffer->SetCurrentLength(Needed);
}

LONGLONG
AudFramesToTime(
    _In_ UINT64 Frames,
    _In_ UINT32 Rate)
{
    if (Rate == 0)
        return 0;

    return (LONGLONG)((Frames * 10000000ull + Rate / 2) / Rate);
}

HRESULT
AudMakePcmType(
    _In_ BOOLEAN IsFloat,
    _In_ UINT32 Rate,
    _In_ UINT32 Channels,
    _In_ UINT32 ChannelMask,
    _In_ BOOLEAN PreferWaveFormatEx,
    _COM_Outptr_ IMFMediaType** Type)
{
    UINT32 Bytes = IsFloat ? 4 : 2;
    ComPtr<IMFMediaType> Created;
    HRESULT hr;

    *Type = nullptr;
    hr = MFCreateMediaType(&Created);
    if (FAILED(hr))
        return hr;

    Created->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    Created->SetGUID(MF_MT_SUBTYPE, IsFloat ? MFAudioFormat_Float : MFAudioFormat_PCM);
    Created->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, Bytes * 8);
    Created->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate);
    Created->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels);
    Created->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, Bytes * Channels);
    Created->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, Bytes * Channels * Rate);
    Created->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (ChannelMask != 0)
        Created->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, ChannelMask);
    if (PreferWaveFormatEx)
        Created->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);

    *Type = Created.Detach();
    return S_OK;
}
