/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ICodecAPI properties of the H.264 encoder transform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

struct MHE_PROPERTY_INFO
{
    const GUID* Api;
    VARTYPE Type;
    UINT64 Initial;
    BOOLEAN HasInitial;
};

static const MHE_PROPERTY_INFO MheProperties[MhePropertyCount] =
{
    { &CODECAPI_AVEncCommonRateControlMode, VT_UI4, eAVEncCommonRateControlMode_CBR, TRUE },
    { &CODECAPI_AVEncCommonQuality, VT_UI4, 65, TRUE },
    { &CODECAPI_AVEncCommonQualityVsSpeed, VT_UI4, 33, TRUE },
    { &CODECAPI_AVEncCommonMeanBitRate, VT_UI4, 500000, TRUE },
    { &CODECAPI_AVEncCommonMaxBitRate, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncCommonBufferSize, VT_UI4, 0, TRUE },
    { &CODECAPI_AVLowLatencyMode, VT_BOOL, 0, TRUE },
    { &CODECAPI_AVEncH264CABACEnable, VT_BOOL, 0, TRUE },
    { &CODECAPI_AVEncVideoContentType, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncNumWorkerThreads, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoEncodeQP, VT_UI8, 26, TRUE },
    { &CODECAPI_AVEncVideoMinQP, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoForceKeyFrame, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncH264SPSID, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncH264PPSID, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncAdaptiveMode, VT_UI4, 0, TRUE },
    { &CODECAPI_AVScenarioInfo, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoGradualIntraRefresh, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncLowPowerEncoder, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoSelectLayer, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoTemporalLayerCount, VT_UI4, 1, TRUE },
    { &CODECAPI_AVEncVideoEncodeFrameTypeQP, VT_UI8, MAXUINT64, TRUE },
    { &CODECAPI_AVEncSliceControlMode, VT_UI4, 0, FALSE },
    { &CODECAPI_AVEncSliceControlSize, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncSliceGenerationMode, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoMaxNumRefFrame, VT_UI4, 2, TRUE },
    { &CODECAPI_AVEncVideoMeanAbsoluteDifference, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoMaxQP, VT_UI4, 51, TRUE },
    { &CODECAPI_AVEncVideoLTRBufferControl, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoMarkLTRFrame, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoUseLTRFrame, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoROIEnabled, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncVideoDirtyRectEnabled, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncMPVGOPSize, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncMPVDefaultBPictureCount, VT_UI4, 1, TRUE },
    { &CODECAPI_FeatureMapFlagsUsed, VT_UI4, MAXUINT32, TRUE },
    { &CODECAPI_AVEncNoInputCopy, VT_UI4, 0, TRUE },
    { &CODECAPI_AVEncChromaEncodeMode, VT_UI4, 0, TRUE },
};

HRESULT
MheEncoderTransform::Initialize()
{
    UINT Index;
    HRESULT hr;

    hr = MFCreateAttributes(&Attributes, 1);
    if (SUCCEEDED(hr))
        hr = Attributes->SetUINT32(MFT_ENCODER_SUPPORTS_CONFIG_EVENT, TRUE);

    for (Index = 0; Index < MhePropertyCount; Index++)
    {
        Values[Index] = MheProperties[Index].Initial;
        HasValue[Index] = MheProperties[Index].HasInitial;
    }

    return hr;
}

INT
MheEncoderTransform::FindProperty(
    _In_ const GUID* Api) const
{
    INT Index;

    if (Api == nullptr)
        return -1;

    for (Index = 0; Index < MhePropertyCount; Index++)
    {
        if (*MheProperties[Index].Api == *Api)
            return Index;
    }

    return -1;
}

static
VOID
MheSetVariant(
    _Out_ VARIANT* Variant,
    _In_ VARTYPE Type,
    _In_ UINT64 Value)
{
    VariantInit(Variant);
    Variant->vt = Type;
    if (Type == VT_BOOL)
        Variant->boolVal = Value ? VARIANT_TRUE : VARIANT_FALSE;
    else if (Type == VT_UI8)
        Variant->ullVal = Value;
    else
        Variant->ulVal = (ULONG)Value;
}

STDMETHODIMP
MheEncoderTransform::IsSupported(
    _In_ const GUID* Api)
{
    return FindProperty(Api) >= 0 ? S_OK : E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::IsModifiable(
    _In_ const GUID* Api)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::GetParameterRange(
    _In_ const GUID* Api,
    _Out_ VARIANT* ValueMin,
    _Out_ VARIANT* ValueMax,
    _Out_ VARIANT* SteppingDelta)
{
    UINT64 Minimum;
    UINT64 Maximum;

    if (ValueMin == nullptr || ValueMax == nullptr || SteppingDelta == nullptr)
        return E_POINTER;

    switch (FindProperty(Api))
    {
        case MheMinQp:
        case MheMaxQp:
            Minimum = 0;
            Maximum = 51;
            break;

        case MheTemporalLayers:
            Minimum = 1;
            Maximum = 3;
            break;

        case MheSliceMode:
            Minimum = 0;
            Maximum = 2;
            break;

        case MheSliceSize:
            AcquireSRWLockExclusive(&Lock);
            Minimum = (OutputType != nullptr) ? 1 : 0;
            Maximum = (OutputType != nullptr) ? 1 : MAXUINT32;
            ReleaseSRWLockExclusive(&Lock);
            break;

        case MheMaxRefFrames:
            Minimum = 1;
            Maximum = 7;
            break;

        default:
            return E_NOTIMPL;
    }

    MheSetVariant(ValueMin, VT_UI4, Minimum);
    MheSetVariant(ValueMax, VT_UI4, Maximum);
    MheSetVariant(SteppingDelta, VT_UI4, 1);
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::GetParameterValues(
    _In_ const GUID* Api,
    _Outptr_result_buffer_all_(*ValuesCount) VARIANT** ValueList,
    _Out_ ULONG* ValuesCount)
{
    static const UINT32 IntraRefreshModes[] = { 0, 1, 2 };
    static const UINT32 LtrModes[] = { 0x10000, 0x10001, 0x10002, 0x10003, 0x10004, 0x10005 };
    static const UINT32 FeatureMaps[] = { 63 };
    const UINT32* List;
    ULONG Count;
    ULONG Index;

    if (ValueList == nullptr || ValuesCount == nullptr)
        return E_POINTER;
    *ValueList = nullptr;
    *ValuesCount = 0;

    switch (FindProperty(Api))
    {
        case MheIntraRefresh:
            List = IntraRefreshModes;
            Count = _countof(IntraRefreshModes);
            break;

        case MheLtrBufferControl:
            List = LtrModes;
            Count = _countof(LtrModes);
            break;

        case MheFeatureMapFlags:
            List = FeatureMaps;
            Count = _countof(FeatureMaps);
            break;

        case MheTemporalLayers:
            return VFW_E_CODECAPI_LINEAR_RANGE;

        default:
            return E_NOTIMPL;
    }

    *ValueList = static_cast<VARIANT*>(CoTaskMemAlloc(Count * sizeof(**ValueList)));
    if (*ValueList == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < Count; Index++)
        MheSetVariant(&(*ValueList)[Index], VT_UI4, List[Index]);
    *ValuesCount = Count;
    return S_OK;
}

STDMETHODIMP
MheEncoderTransform::GetDefaultValue(
    _In_ const GUID* Api,
    _Out_ VARIANT* Value)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::GetValue(
    _In_ const GUID* Api,
    _Out_ VARIANT* Value)
{
    INT Index = FindProperty(Api);
    HRESULT hr = S_OK;

    if (Value == nullptr)
        return E_POINTER;
    if (Index < 0)
        return E_NOTIMPL;

    AcquireSRWLockExclusive(&Lock);
    if (Index == MheForceKeyFrame)
        MheSetVariant(Value, VT_UI4, 0);
    else if (!HasValue[Index])
        hr = VFW_E_CODECAPI_NO_CURRENT_VALUE;
    else
        MheSetVariant(Value, MheProperties[Index].Type, Values[Index]);
    ReleaseSRWLockExclusive(&Lock);

    return hr;
}

STDMETHODIMP
MheEncoderTransform::SetValue(
    _In_ const GUID* Api,
    _In_ VARIANT* Value)
{
    INT Index = FindProperty(Api);
    BOOLEAN IsTyped;
    UINT64 Number;
    HRESULT hr = S_OK;

    if (Index < 0)
        return E_NOTIMPL;
    if (Value == nullptr)
        return E_POINTER;
    if (Value->vt != MheProperties[Index].Type)
        return E_INVALIDARG;

    if (Value->vt == VT_BOOL)
        Number = (Value->boolVal != VARIANT_FALSE) ? 1 : 0;
    else if (Value->vt == VT_UI8)
        Number = Value->ullVal;
    else
        Number = Value->ulVal;

    AcquireSRWLockExclusive(&Lock);
    IsTyped = (OutputType != nullptr);
    switch (Index)
    {
        case MheRateControlMode:
            if (Number > eAVEncCommonRateControlMode_Quality)
                hr = E_INVALIDARG;
            break;

        case MheQuality:
            /* The value is kept even when the rate control mode ignores it */
            if (Number > 100)
                Number = 100;
            if (IsTyped && Values[MheRateControlMode] != eAVEncCommonRateControlMode_Quality)
            {
                Values[MheQuality] = Number;
                WasSet[MheQuality] = TRUE;
                hr = E_INVALIDARG;
            }
            break;

        case MheBFrames:
            if (Number > 2)
                hr = E_INVALIDARG;
            break;

        case MheCabac:
            /* Accepted once the profile is known, but the encoder only writes CAVLC */
            hr = (IsTyped && Values[MheTemporalLayers] <= 1) ? S_FALSE : E_INVALIDARG;
            break;

        case MheEncodeQp:
            Values[MheFrameTypeQp] = (Number & 0xFFFF) | ((Number & 0xFFFF) << 16) | ((Number & 0xFFFF) << 32);
            break;

        case MheMinQp:
        case MheMaxQp:
            if (Number > 51)
                hr = E_INVALIDARG;
            break;

        case MheTemporalLayers:
            if (Number < 1 || Number > 3)
                hr = E_INVALIDARG;
            break;

        case MheSliceMode:
            if (IsTyped)
                hr = E_FAIL;
            else if (Number > 2)
                hr = E_INVALIDARG;
            break;

        case MheForceKeyFrame:
            IsForceKeyPending = (Number != 0);
            hr = S_FALSE;
            break;

        case MheGopSize:
            /* Temporal layer patterns repeat every four pictures */
            if (WasSet[MheTemporalLayers])
                Number = (Number + 3) & ~3ull;
            break;

        default:
            break;
    }

    if (hr == S_OK)
    {
        Values[Index] = Number;
        HasValue[Index] = TRUE;
        WasSet[Index] = TRUE;
        ApplyRuntimeProperties();
    }
    else if (hr == S_FALSE)
    {
        hr = S_OK;
    }
    ReleaseSRWLockExclusive(&Lock);

    return hr;
}

STDMETHODIMP
MheEncoderTransform::RegisterForEvent(
    _In_ const GUID* Api,
    _In_ LONG_PTR UserData)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::UnregisterForEvent(
    _In_ const GUID* Api)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::SetAllDefaults(VOID)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::SetValueWithNotify(
    _In_ const GUID* Api,
    _In_ VARIANT* Value,
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::SetAllDefaultsWithNotify(
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::GetAllSettings(
    _In_ IStream* Stream)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::SetAllSettings(
    _In_ IStream* Stream)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MheEncoderTransform::SetAllSettingsWithNotify(
    _In_ IStream* Stream,
    _Outptr_result_buffer_all_(*ChangedParamCount) GUID** ChangedParam,
    _Out_ ULONG* ChangedParamCount)
{
    return E_NOTIMPL;
}
