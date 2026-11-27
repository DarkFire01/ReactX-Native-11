/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Headers the media type sources share
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfplat.hpp"

#include <strmif.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <mmreg.h>
#include <uuids.h>
#include <mpegtype.h>
#include <d3d9types.h>
#include <propsys.h>
#include <inspectable.h>
#include <ks.h>
#include <ksmedia.h>

/* mfapi.h leaves these out unless ksmedia.h came before it */
STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader(
    _In_ const KS_VIDEOINFOHEADER* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    DWORD dwPixelAspectRatioX,
    DWORD dwPixelAspectRatioY,
    MFVideoInterlaceMode InterlaceMode,
    QWORD VideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType);

STDAPI
MFCreateVideoMediaTypeFromVideoInfoHeader2(
    _In_ const KS_VIDEOINFOHEADER2* pVideoInfoHeader,
    DWORD cbVideoInfoHeader,
    QWORD AdditionalVideoFlags,
    _In_opt_ const GUID* pSubtype,
    _Out_ IMFVideoMediaType** ppIVideoMediaType);
