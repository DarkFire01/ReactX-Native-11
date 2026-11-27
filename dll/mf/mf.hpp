/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mf.dll internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfshared.hpp"

#include <evr.h>
#include <wmcontainer.h>
#include <mfcontentdecryptionmodule.h>
#include <propsys.h>

#include <vector>

/* mfmain.cpp */
VOID
MfModuleLock(VOID);

VOID
MfModuleUnlock(VOID);

/* resolver.cpp */
HRESULT
MfCreateFileSchemeHandler(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* videorenderer.cpp */
HRESULT
MfCreateVideoRendererActivateObject(
    _In_opt_ HWND Window,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);
