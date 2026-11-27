/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The frame stitcher and histogram transforms msvproc also serves
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

HRESULT
VpCreateFrameStitcher(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
VpCreateHistogram(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);
