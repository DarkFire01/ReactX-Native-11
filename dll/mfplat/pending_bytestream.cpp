/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports of this area that are not written yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Only windows.h, so the placeholders do not clash with the SDK prototypes */
#include <windows.h>

#define MP_PLACEHOLDER(Name)     EXTERN_C     HRESULT     WINAPI     Name(VOID)     {         return E_NOTIMPL;     }

MP_PLACEHOLDER(MFBeginCreateFile)
MP_PLACEHOLDER(MFCancelCreateFile)
MP_PLACEHOLDER(MFCreateFile)
MP_PLACEHOLDER(MFCreateFileFromHandle)
MP_PLACEHOLDER(MFCreateMFByteStreamOnIStreamWithFlags)
MP_PLACEHOLDER(MFCreateMFByteStreamOnStream)
MP_PLACEHOLDER(MFCreateMFByteStreamOnStreamEx)
MP_PLACEHOLDER(MFCreateMFByteStreamWrapper)
MP_PLACEHOLDER(MFCreateMemoryStream)
MP_PLACEHOLDER(MFCreatePathFromURL)
MP_PLACEHOLDER(MFCreatePresentationDescriptor)
MP_PLACEHOLDER(MFCreateReusableByteStream)
MP_PLACEHOLDER(MFCreateReusableByteStreamWithSharedLock)
MP_PLACEHOLDER(MFCreateSourceResolver)
MP_PLACEHOLDER(MFCreateSourceResolverInternal)
MP_PLACEHOLDER(MFCreateStreamDescriptor)
MP_PLACEHOLDER(MFCreateStreamOnMFByteStream)
MP_PLACEHOLDER(MFCreateStreamOnMFByteStreamEx)
MP_PLACEHOLDER(MFCreateSystemTimeSource)
MP_PLACEHOLDER(MFCreateTempFile)
MP_PLACEHOLDER(MFCreateURLFromPath)
MP_PLACEHOLDER(MFDeserializePresentationDescriptor)
MP_PLACEHOLDER(MFEndCreateFile)
MP_PLACEHOLDER(MFGetSupportedMimeTypes)
MP_PLACEHOLDER(MFGetSupportedSchemes)
MP_PLACEHOLDER(MFHasLocallyRegisteredByteStreamHandlers)
MP_PLACEHOLDER(MFHasLocallyRegisteredSchemeHandlers)
MP_PLACEHOLDER(MFIsLocallyRegisteredMimeType)
MP_PLACEHOLDER(MFIsLocallyRegisteredSchemeHandler)
MP_PLACEHOLDER(MFRegisterLocalByteStreamHandler)
MP_PLACEHOLDER(MFRegisterLocalSchemeHandler)
MP_PLACEHOLDER(MFSerializePresentationDescriptor)
MP_PLACEHOLDER(MFStreamDescriptorProtectMediaType)
