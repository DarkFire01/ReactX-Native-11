/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal declarations of the misc part of mfplat.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* propvariant.cpp: the stream form PropVariantToStream writes, a type then its value */
HRESULT
MpWritePropVariant(
    _In_ IStream* Stream,
    _In_ const PROPVARIANT* Value);

HRESULT
MpReadPropVariant(
    _In_ IStream* Stream,
    _Out_ PROPVARIANT* Value);
