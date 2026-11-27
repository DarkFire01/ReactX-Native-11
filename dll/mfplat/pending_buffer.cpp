/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports of this area that are not written yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Only windows.h, so the placeholders do not clash with the SDK prototypes */
#include <windows.h>

#define MP_PLACEHOLDER(Name)     EXTERN_C     HRESULT     WINAPI     Name(VOID)     {         return E_NOTIMPL;     }

MP_PLACEHOLDER(MFCombineSamples)
MP_PLACEHOLDER(MFCreate2DMediaBuffer)
MP_PLACEHOLDER(MFCreate2DMediaBufferOn1DMediaBuffer)
MP_PLACEHOLDER(MFCreateAlignedMemoryBuffer)
MP_PLACEHOLDER(MFCreateAlignedSharedMemoryBuffer)
MP_PLACEHOLDER(MFCreateDXGICrossAdapterBuffer)
MP_PLACEHOLDER(MFCreateDXGIDeviceManager)
MP_PLACEHOLDER(MFCreateDXGISurfaceBuffer)
MP_PLACEHOLDER(MFCreateDXSurfaceBuffer)
MP_PLACEHOLDER(MFCreateLegacyMediaBufferOnMFMediaBuffer)
MP_PLACEHOLDER(MFCreateMediaBufferFromMediaType)
MP_PLACEHOLDER(MFCreateMediaBufferWrapper)
MP_PLACEHOLDER(MFCreateMemoryBuffer)
MP_PLACEHOLDER(MFCreateMemoryBufferFromRawBuffer)
MP_PLACEHOLDER(MFCreateMuxStreamSample)
MP_PLACEHOLDER(MFCreateSample)
MP_PLACEHOLDER(MFCreateSharedMemoryMediaBufferFromMediaType)
MP_PLACEHOLDER(MFCreateStagingSurfaceWrapper)
MP_PLACEHOLDER(MFCreateTrackedSample)
MP_PLACEHOLDER(MFCreateVideoSampleAllocatorEx)
MP_PLACEHOLDER(MFCreateWICBitmapBuffer)
MP_PLACEHOLDER(MFGetDXGIDeviceManageMode)
MP_PLACEHOLDER(MFLockDXGIDeviceManager)
MP_PLACEHOLDER(MFSplitSample)
MP_PLACEHOLDER(MFUnlockDXGIDeviceManager)
