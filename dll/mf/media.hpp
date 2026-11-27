/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Declarations shared by the resolver, renderers, sinks and helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mf.hpp"

#include <string>

/* Cancel cookie of one file scheme request; a cancel discards the result when it arrives */
class MfCancelCookie final : public IUnknown
{
public:
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    VOID
    Cancel(VOID)
    {
        InterlockedExchange(&Canceled, 1);
    }

    BOOLEAN
    IsCanceled(VOID)
    {
        return InterlockedCompareExchange(&Canceled, 0, 0) != 0;
    }

    /* Returns the cookie object behind an IUnknown, or null when it is not one */
    static
    MfCancelCookie*
    FromUnknown(
        _In_opt_ IUnknown* Unknown);

private:
    LONG RefCount = 1;
    volatile LONG Canceled = 0;
};

/* sinks.cpp: a sink from a ReactX sink factory class */
HRESULT
MfCreateFactorySink(
    _In_ REFCLSID Factory,
    _In_ IMFByteStream* Stream,
    _In_ DWORD TypeCount,
    _In_reads_(TypeCount) IMFMediaType** Types,
    _COM_Outptr_ IMFMediaSink** Sink);

/* services.cpp: a media type handler that holds one type */
HRESULT
MfCreateSimpleTypeHandler(
    _COM_Outptr_ IMFMediaTypeHandler** Handler);

/* audiorenderer.cpp */
HRESULT
MfCreateAudioRendererSink(
    _In_opt_ IMFAttributes* Attributes,
    _COM_Outptr_ IMFMediaSink** Sink);
