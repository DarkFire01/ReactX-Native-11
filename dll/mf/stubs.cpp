/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports for features ReactX does not provide
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "media.hpp"

/* Clears an out parameter and reports the feature as missing */
template <typename T>
static
HRESULT
MfNotProvided(
    _Out_opt_ T** Object)
{
    RX_UNIMPLEMENTED();
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFContentInfo(
    _Outptr_ IMFASFContentInfo** ContentInfo)
{
    return MfNotProvided(ContentInfo);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFIndexer(
    _Outptr_ IMFASFIndexer** Indexer)
{
    return MfNotProvided(Indexer);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFIndexerByteStream(
    _In_ IMFByteStream* ContentStream,
    _In_ QWORD IndexStartOffset,
    _Outptr_ IMFByteStream** IndexStream)
{
    UNREFERENCED_PARAMETER(ContentStream);
    UNREFERENCED_PARAMETER(IndexStartOffset);

    return MfNotProvided(IndexStream);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFSplitter(
    _Outptr_ IMFASFSplitter** Splitter)
{
    return MfNotProvided(Splitter);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFProfile(
    _Outptr_ IMFASFProfile** Profile)
{
    return MfNotProvided(Profile);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFProfileFromPresentationDescriptor(
    _In_ IMFPresentationDescriptor* Descriptor,
    _Outptr_ IMFASFProfile** Profile)
{
    UNREFERENCED_PARAMETER(Descriptor);

    return MfNotProvided(Profile);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreatePresentationDescriptorFromASFProfile(
    _In_ IMFASFProfile* Profile,
    _Outptr_ IMFPresentationDescriptor** Descriptor)
{
    UNREFERENCED_PARAMETER(Profile);

    return MfNotProvided(Descriptor);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFMultiplexer(
    _Outptr_ IMFASFMultiplexer** Multiplexer)
{
    return MfNotProvided(Multiplexer);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFStreamSelector(
    _In_ IMFASFProfile* Profile,
    _Outptr_ IMFASFStreamSelector** Selector)
{
    UNREFERENCED_PARAMETER(Profile);

    return MfNotProvided(Selector);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFMediaSink(
    _In_ IMFByteStream* Stream,
    _Outptr_ IMFMediaSink** Sink)
{
    UNREFERENCED_PARAMETER(Stream);

    return MfNotProvided(Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFMediaSinkActivate(
    _In_ LPCWSTR FileName,
    _In_opt_ IMFASFContentInfo* ContentInfo,
    _Outptr_ IMFActivate** Activate)
{
    UNREFERENCED_PARAMETER(FileName);
    UNREFERENCED_PARAMETER(ContentInfo);

    return MfNotProvided(Activate);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFStreamingMediaSink(
    _In_ IMFByteStream* Stream,
    _Outptr_ IMFMediaSink** Sink)
{
    UNREFERENCED_PARAMETER(Stream);

    return MfNotProvided(Sink);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateASFStreamingMediaSinkActivate(
    _In_ IMFActivate* StreamActivate,
    _In_opt_ IMFASFContentInfo* ContentInfo,
    _Outptr_ IMFActivate** Activate)
{
    UNREFERENCED_PARAMETER(StreamActivate);
    UNREFERENCED_PARAMETER(ContentInfo);

    return MfNotProvided(Activate);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateCredentialCache(
    _Outptr_ IMFNetCredentialCache** Cache)
{
    return MfNotProvided(Cache);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateProxyLocator(
    _In_ LPCWSTR Protocol,
    _In_opt_ IPropertyStore* Config,
    _Outptr_ IMFNetProxyLocator** Locator)
{
    UNREFERENCED_PARAMETER(Protocol);
    UNREFERENCED_PARAMETER(Config);

    return MfNotProvided(Locator);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateRemoteDesktopPlugin(
    _Outptr_ IMFRemoteDesktopPlugin** Plugin)
{
    return MfNotProvided(Plugin);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateProtectedEnvironmentAccess(
    _Outptr_ IMFProtectedEnvironmentAccess** Access)
{
    return MfNotProvided(Access);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetSystemId(
    _Outptr_ IMFSystemId** Id)
{
    return MfNotProvided(Id);
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFGetLocalId(
    _In_reads_bytes_(Size) const BYTE* Verifier,
    _In_ UINT32 Size,
    _Outptr_ LPWSTR* Id)
{
    UNREFERENCED_PARAMETER(Verifier);
    UNREFERENCED_PARAMETER(Size);

    RX_UNIMPLEMENTED();
    if (Id == nullptr)
        return E_POINTER;
    *Id = nullptr;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateEncryptedMediaExtensionsStoreActivate(
    _In_ IMFPMPHostApp* Host,
    _In_ IStream* ObjectStream,
    _In_ LPCWSTR ClassId,
    _Outptr_ IMFActivate** Activate)
{
    UNREFERENCED_PARAMETER(Host);
    UNREFERENCED_PARAMETER(ObjectStream);
    UNREFERENCED_PARAMETER(ClassId);

    return MfNotProvided(Activate);
}

/* Exports with no public prototype; each takes an interface id and returns the object */
#define MF_PRIVATE_NOT_PROVIDED(Name) \
    EXTERN_C \
    HRESULT \
    STDAPICALLTYPE \
    Name( \
        _In_ REFIID Riid, \
        _COM_Outptr_ void** Object) \
    { \
        UNREFERENCED_PARAMETER(Riid); \
        return MfNotProvided(Object); \
    }

MF_PRIVATE_NOT_PROVIDED(MFCreateByteCacheFile)
MF_PRIVATE_NOT_PROVIDED(MFCreateCacheManager)
MF_PRIVATE_NOT_PROVIDED(MFCreateFileBlockMap)
MF_PRIVATE_NOT_PROVIDED(MFRR_CreateActivate)

/* Takes a source object, an interface id and the out pointer */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAppSourceProxy(
    _In_ IUnknown* Source,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    UNREFERENCED_PARAMETER(Source);
    UNREFERENCED_PARAMETER(Riid);

    return MfNotProvided(Object);
}

/* Remote streams of the sequencer serve protected playback across processes */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateSequencerSourceRemoteStream(
    _In_ IUnknown* Stream,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    UNREFERENCED_PARAMETER(Stream);
    UNREFERENCED_PARAMETER(Riid);

    return MfNotProvided(Object);
}
