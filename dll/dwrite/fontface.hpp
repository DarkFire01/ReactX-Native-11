/*
 * PROJECT:     ReactX DirectWrite
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Font face objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "facetables.hpp"
#include "variations.hpp"
#include "gpos.hpp"

class RxGlyphRasterizer;

/* A face is also the reference to itself, as GetFontFaceReference hands it out */
class RxFontFace final : public IDWriteFontFace5, public IDWriteFontFaceReference1
{
public:
    static
    HRESULT
    Create(
        _In_ IDWriteFontFile* File,
        _In_ UINT32 FaceIndex,
        _In_ DWRITE_FONT_SIMULATIONS Simulations,
        _In_reads_opt_(ValueCount) const RxAxisValue* Values,
        _In_ UINT32 ValueCount,
        _Outptr_ RxFontFace** Face);

    RX_DECLARE_IUNKNOWN

#include "fontface.inl"

    /* IDWriteFontFaceReference1; GetSimulations and the axis value methods are shared with the face */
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

    RxFaceTables*
    Tables(VOID) const
    {
        return Data;
    }

    /* Created on first use; NULL when out of memory */
    RxGlyphRasterizer*
    Rasterizer(VOID);

    /* Axis values the face is instanced at; empty without fvar */
    const std::vector<RxAxisValue>&
    Coordinates(VOID) const
    {
        return AxisValues;
    }

    /* Axis values as the face was asked for them, before clamping */
    const std::vector<RxAxisValue>&
    Requested(VOID) const
    {
        return RequestedValues;
    }

    /* Latin kern feature pairs, read on first use */
    const RxKerning&
    Kerning(VOID);

    /* Our own faces carry their tables; anything else is not one of ours */
    static
    RxFontFace*
    FromInterface(
        _In_opt_ IUnknown* Face);

private:
    RxFontFace() : RefCount(1), Data(nullptr), Simulations(DWRITE_FONT_SIMULATIONS_NONE), Metrics{},
                   GlyphRasterizer(nullptr), RasterizerOnce(INIT_ONCE_STATIC_INIT) {}
    ~RxFontFace();

    VOID
    ComputeMetrics(VOID);

    LONG RefCount;
    RxFaceTables* Data;
    DWRITE_FONT_SIMULATIONS Simulations;
    std::vector<RxAxisValue> AxisValues;
    std::vector<RxAxisValue> RequestedValues;
    /* What GetFontAxisValues reports: design axes, then the standard ones */
    std::vector<RxAxisValue> ReportedValues;
    DWRITE_FONT_METRICS1 Metrics;
    RxGlyphRasterizer* GlyphRasterizer;
    INIT_ONCE RasterizerOnce;
    RxKerning Pairs;
    INIT_ONCE PairsOnce = INIT_ONCE_STATIC_INIT;
};

/* GetUnicodeRanges of a font or face over its tables */
HRESULT
RxCopyUnicodeRanges(
    _In_ const RxFaceTables* Tables,
    _In_ UINT32 MaxCount,
    _Out_writes_to_opt_(MaxCount, *Count) DWRITE_UNICODE_RANGE* Ranges,
    _Out_ UINT32* Count);

/* Glyph box in font units from the glyf header; FALSE for a glyph without outline */
BOOLEAN
RxGlyphBox(
    _In_ const RxFaceTables* Tables,
    _In_ USHORT Glyph,
    _Out_ SHORT* XMin,
    _Out_ SHORT* YMin,
    _Out_ SHORT* XMax,
    _Out_ SHORT* YMax);
