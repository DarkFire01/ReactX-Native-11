/*
 * PROJECT:     ReactX DirectWrite
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Font face references: a file, a face index, simulations and axis values
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "variations.hpp"

class RxFontFace;

class RxFontFaceReference final : public IDWriteFontFaceReference1
{
public:
    /* Keeps the caller's file object; the face index is checked when a face is made */
    static
    HRESULT
    Create(
        _In_ IDWriteFontFile* File,
        _In_ UINT32 FaceIndex,
        _In_ DWRITE_FONT_SIMULATIONS Simulations,
        _In_reads_opt_(ValueCount) const DWRITE_FONT_AXIS_VALUE* Values,
        _In_ UINT32 ValueCount,
        _COM_Outptr_ IDWriteFontFaceReference1** Reference);

    /* One of ours, or NULL; the caller keeps its own reference */
    static
    RxFontFaceReference*
    FromInterface(
        _In_opt_ IUnknown* Reference);

    RX_DECLARE_IUNKNOWN

    HRESULT
    STDMETHODCALLTYPE
    CreateFontFace(
        _COM_Outptr_ IDWriteFontFace3** fontFace) override;

    HRESULT
    STDMETHODCALLTYPE
    CreateFontFaceWithSimulations(
        DWRITE_FONT_SIMULATIONS fontFaceSimulationFlags,
        _COM_Outptr_ IDWriteFontFace3** fontFace) override;

    BOOL
    STDMETHODCALLTYPE
    Equals(
        IDWriteFontFaceReference* fontFaceReference) override;

    UINT32
    STDMETHODCALLTYPE
    GetFontFaceIndex(VOID) override;

    DWRITE_FONT_SIMULATIONS
    STDMETHODCALLTYPE
    GetSimulations(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    GetFontFile(
        _COM_Outptr_ IDWriteFontFile** fontFile) override;

    UINT64
    STDMETHODCALLTYPE
    GetLocalFileSize(VOID) override;

    UINT64
    STDMETHODCALLTYPE
    GetFileSize(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    GetFileTime(
        _Out_ FILETIME* lastWriteTime) override;

    DWRITE_LOCALITY
    STDMETHODCALLTYPE
    GetLocality(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    EnqueueFontDownloadRequest(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    EnqueueCharacterDownloadRequest(
        _In_reads_(characterCount) WCHAR const* characters,
        UINT32 characterCount) override;

    HRESULT
    STDMETHODCALLTYPE
    EnqueueGlyphDownloadRequest(
        _In_reads_(glyphCount) UINT16 const* glyphIndices,
        UINT32 glyphCount) override;

    HRESULT
    STDMETHODCALLTYPE
    EnqueueFileFragmentDownloadRequest(
        UINT64 fileOffset,
        UINT64 fragmentSize) override;

    HRESULT
    STDMETHODCALLTYPE
    CreateFontFace(
        _COM_Outptr_ IDWriteFontFace5** fontFace) override;

    UINT32
    STDMETHODCALLTYPE
    GetFontAxisValueCount(VOID) override;

    HRESULT
    STDMETHODCALLTYPE
    GetFontAxisValues(
        _Out_writes_(fontAxisValueCount) DWRITE_FONT_AXIS_VALUE* fontAxisValues,
        UINT32 fontAxisValueCount) override;

    /* Same file, index, simulations and axis values */
    BOOLEAN
    SameInstance(
        _In_ IDWriteFontFile* OtherFile,
        _In_ UINT32 OtherIndex,
        _In_ DWRITE_FONT_SIMULATIONS OtherSimulations,
        _In_ const std::vector<RxAxisValue>& OtherValues) const;

private:
    RxFontFaceReference() : RefCount(1), FaceIndex(0), Simulations(DWRITE_FONT_SIMULATIONS_NONE) {}

    HRESULT
    MakeFace(
        _In_ DWRITE_FONT_SIMULATIONS FaceSimulations,
        _Outptr_ RxFontFace** Face);

    LONG RefCount;
    RxComPtr<IDWriteFontFile> File;
    UINT32 FaceIndex;
    DWRITE_FONT_SIMULATIONS Simulations;
    std::vector<RxAxisValue> Values;
};

/* Same object, or the same loader with the same key bytes */
BOOLEAN
RxSameFontFile(
    _In_ IDWriteFontFile* First,
    _In_ IDWriteFontFile* Second);

/* What a reference reports about the file behind it; 0 or zero times when the loader cannot say */
UINT64
RxReferenceFileSize(
    _In_ IDWriteFontFile* File,
    _In_ BOOLEAN LocalPart);

HRESULT
RxReferenceFileTime(
    _In_ IDWriteFontFile* File,
    _Out_ FILETIME* LastWriteTime);

DWRITE_LOCALITY
RxReferenceLocality(
    _In_ IDWriteFontFile* File);
