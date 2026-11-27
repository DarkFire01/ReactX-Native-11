/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ICodecAPI, quality and real time interfaces of the H.264 decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "h264mft.hpp"

#include <vfwmsgs.h>

/* Each property is a view of one transform attribute, with the range Windows reports */
struct MVD_CODEC_PROPERTY
{
    const GUID* Api;
    const GUID* Attribute;
    VARTYPE Type;
    UINT32 Default;
    UINT32 Minimum;
    UINT32 Maximum;
    UINT32 Step;
};

static const MVD_CODEC_PROPERTY MvdCodecProperties[] =
{
    { &CODECAPI_AVDecVideoAcceleration_H264, &CODECAPI_AVDecVideoAcceleration_H264, VT_UI4, 1, 0, 1, 1 },
    { &CODECAPI_AVDecVideoThumbnailGenerationMode, &CODECAPI_AVDecVideoThumbnailGenerationMode, VT_UI4, 0, 0, 1, 1 },
    { &CODECAPI_AVDecVideoMaxCodedWidth, &CODECAPI_AVDecVideoMaxCodedWidth, VT_UI4, 8192, 64, 8192, 32 },
    { &CODECAPI_AVDecVideoMaxCodedHeight, &CODECAPI_AVDecVideoMaxCodedHeight, VT_UI4, 4320, 64, 4320, 32 },
    { &CODECAPI_AVDecNumWorkerThreads, &CODECAPI_AVDecNumWorkerThreads, VT_I4, (UINT32)-1, (UINT32)-1, 32, 1 },
    { &CODECAPI_AVLowLatencyMode, &MF_LOW_LATENCY, VT_UI4, 0, 0, 1, 1 },
};

static
const MVD_CODEC_PROPERTY*
MvdFindProperty(
    _In_ const GUID* Api)
{
    for (const MVD_CODEC_PROPERTY& Property : MvdCodecProperties)
    {
        if (*Property.Api == *Api)
            return &Property;
    }

    return nullptr;
}

static
VOID
MvdSetVariant(
    _Out_ VARIANT* Value,
    _In_ VARTYPE Type,
    _In_ UINT32 Bits)
{
    VariantInit(Value);
    Value->vt = Type;
    if (Type == VT_I4)
        Value->lVal = (LONG)Bits;
    else
        Value->ulVal = Bits;
}

STDMETHODIMP
MvdH264Decoder::IsSupported(
    _In_ const GUID* Api)
{
    if (Api == nullptr)
        return E_INVALIDARG;

    return MvdFindProperty(Api) != nullptr ? S_OK : E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::IsModifiable(
    _In_ const GUID* Api)
{
    if (Api == nullptr)
        return E_INVALIDARG;

    return MvdFindProperty(Api) != nullptr ? S_OK : S_FALSE;
}

STDMETHODIMP
MvdH264Decoder::GetParameterRange(
    _In_ const GUID* Api,
    _Out_ VARIANT* ValueMin,
    _Out_ VARIANT* ValueMax,
    _Out_ VARIANT* SteppingDelta)
{
    const MVD_CODEC_PROPERTY* Property;

    if (Api == nullptr || ValueMin == nullptr || ValueMax == nullptr || SteppingDelta == nullptr)
        return E_POINTER;

    Property = MvdFindProperty(Api);
    if (Property == nullptr)
        return E_NOTIMPL;

    MvdSetVariant(ValueMin, Property->Type, Property->Minimum);
    MvdSetVariant(ValueMax, Property->Type, Property->Maximum);
    MvdSetVariant(SteppingDelta, Property->Type, Property->Step);
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::GetParameterValues(
    _In_ const GUID* Api,
    _Outptr_result_buffer_all_(*ValuesCount) VARIANT** Values,
    _Out_ ULONG* ValuesCount)
{
    if (Api == nullptr || Values == nullptr || ValuesCount == nullptr)
        return E_POINTER;

    *Values = nullptr;
    *ValuesCount = 0;

    /* Every property is a linear range */
    return MvdFindProperty(Api) != nullptr ? VFW_E_CODECAPI_LINEAR_RANGE : E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetDefaultValue(
    _In_ const GUID* Api,
    _Out_ VARIANT* Value)
{
    const MVD_CODEC_PROPERTY* Property;

    if (Api == nullptr || Value == nullptr)
        return E_POINTER;

    Property = MvdFindProperty(Api);
    if (Property == nullptr)
        return E_NOTIMPL;

    MvdSetVariant(Value, Property->Type, Property->Default);
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::GetValue(
    _In_ const GUID* Api,
    _Out_ VARIANT* Value)
{
    const MVD_CODEC_PROPERTY* Property;

    if (Api == nullptr || Value == nullptr)
        return E_POINTER;

    Property = MvdFindProperty(Api);
    if (Property == nullptr)
        return E_NOTIMPL;

    MvdSetVariant(Value, Property->Type, MFGetAttributeUINT32(Attributes.Get(), *Property->Attribute, Property->Default));
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::SetValue(
    _In_ const GUID* Api,
    _In_ VARIANT* Value)
{
    const MVD_CODEC_PROPERTY* Property;

    if (Api == nullptr || Value == nullptr)
        return E_POINTER;

    Property = MvdFindProperty(Api);
    if (Property == nullptr)
        return E_NOTIMPL;

    /* Windows takes any value of the right type without checking the range */
    if (Value->vt != Property->Type)
        return E_INVALIDARG;

    return Attributes->SetUINT32(*Property->Attribute, (Property->Type == VT_I4) ? (UINT32)Value->lVal : Value->ulVal);
}

STDMETHODIMP
MvdH264Decoder::RegisterForEvent(
    _In_ const GUID* Api,
    _In_ LONG_PTR UserData)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::UnregisterForEvent(
    _In_ const GUID* Api)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::SetAllDefaults(VOID)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::SetValueWithNotify(
    _In_ const GUID* Api,
    _In_ VARIANT* Value,
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::SetAllDefaultsWithNotify(
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetAllSettings(
    _In_ IStream* Stream)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::SetAllSettings(
    _In_ IStream* Stream)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::SetAllSettingsWithNotify(
    _In_ IStream* Stream,
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParams,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MvdH264Decoder::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;

    *Object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

/* The quality controls only work once the decoder knows its input */
STDMETHODIMP
MvdH264Decoder::SetDropMode(
    _In_ MF_QUALITY_DROP_MODE Mode)
{
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr)
        hr = E_FAIL;
    else if (Mode < MF_DROP_MODE_NONE || Mode > MF_DROP_MODE_5)
        hr = MF_E_NO_MORE_DROP_MODES;
    else
        DropMode = Mode;
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::SetQualityLevel(
    _In_ MF_QUALITY_LEVEL Level)
{
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&Lock);
    if (InputType == nullptr)
        hr = E_FAIL;
    else if (Level < MF_QUALITY_NORMAL || Level > MF_QUALITY_NORMAL_MINUS_5)
        hr = MF_E_NO_MORE_QUALITY_LEVELS;
    else
        QualityLevel = Level;
    ReleaseSRWLockExclusive(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::GetDropMode(
    _Out_ MF_QUALITY_DROP_MODE* Mode)
{
    HRESULT hr = S_OK;

    if (Mode == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr)
        hr = E_FAIL;
    else
        *Mode = DropMode;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::GetQualityLevel(
    _Out_ MF_QUALITY_LEVEL* Level)
{
    HRESULT hr = S_OK;

    if (Level == nullptr)
        return E_POINTER;

    AcquireSRWLockShared(&Lock);
    if (InputType == nullptr)
        hr = E_FAIL;
    else
        *Level = QualityLevel;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::DropTime(
    _In_ LONGLONG Amount)
{
    HRESULT hr;

    AcquireSRWLockShared(&Lock);
    hr = (InputType == nullptr) ? E_FAIL : MF_E_DROPTIME_NOT_SUPPORTED;
    ReleaseSRWLockShared(&Lock);
    return hr;
}

STDMETHODIMP
MvdH264Decoder::NotifyQualityEvent(
    _In_opt_ IMFMediaEvent* Event,
    _Out_ DWORD* Flags)
{
    if (Event == nullptr || Flags == nullptr)
        return E_POINTER;

    *Flags = 0;
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::RegisterThreadsEx(
    _Inout_ DWORD* TaskIndex,
    _In_ LPCWSTR ClassName,
    _In_ LONG BasePriority)
{
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::UnregisterThreads(VOID)
{
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::SetWorkQueueEx(
    _In_ DWORD WorkQueueId,
    _In_ LONG BasePriority)
{
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::RegisterThreads(
    _In_ DWORD TaskIndex,
    _In_ LPCWSTR ClassName)
{
    return S_OK;
}

STDMETHODIMP
MvdH264Decoder::SetWorkQueue(
    _In_ DWORD WorkQueueId)
{
    return S_OK;
}
