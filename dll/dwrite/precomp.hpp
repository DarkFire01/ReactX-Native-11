/*
 * PROJECT:     ReactX DirectWrite
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Common includes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

/* This module defines DWriteCreateFactory, so the header must not import it */
#define DWRITE_EXPORT WINAPI
#include <dwrite_3.h>

#include <new>
#include <vector>
#include <algorithm>

#include "trace.hpp"

#include "rxcomptr.hpp"

/* TRUE in DWriteCore.dll, where a few answers differ from dwrite.dll */
extern const BOOLEAN RxCoreModule;

/* DWriteCore's isolated factory without installed fonts; the Windows SDK has no name for it */
static constexpr DWRITE_FACTORY_TYPE RxFactoryIsolated2 = static_cast<DWRITE_FACTORY_TYPE>(2);
