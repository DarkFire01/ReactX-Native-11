/*
 * PROJECT:     ReactX Media Foundation video processor
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Common includes of msvproc.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mfd3d12.h>
#include <activation.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.h>
#include <wrl/client.h>

#include <algorithm>
#include <new>
#include <vector>

#include "trace.hpp"

using Microsoft::WRL::ComPtr;

#include "formats.hpp"
#include "pixels.hpp"
#include "d3dpath.hpp"
#include "videoproc.hpp"
#include "helpers.hpp"

/* Every live object and LockServer call keeps the module loaded */
extern LONG VpObjectCount;
