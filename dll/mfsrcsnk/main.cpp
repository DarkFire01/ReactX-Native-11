/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfsrcsnk.dll entry points and class objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

extern const WCHAR RxTraceModule[] = L"mfsrcsnk";

static LONG SsLockCount;

VOID
SsModuleLock(VOID)
{
    InterlockedIncrement(&SsLockCount);
}

VOID
SsModuleUnlock(VOID)
{
    InterlockedDecrement(&SsLockCount);
}

enum class SsClassKind
{
    Handler,
    SinkFactory,
};

struct SsClass
{
    const CLSID* Clsid;
    SsClassKind Kind;
    SsOpenFunction Open;
    QWORD MaxBytes;
    SsContainer Container;
};

static const SsClass SsClasses[] =
{
    { &CLSID_RxMfMpeg4ByteStreamHandler, SsClassKind::Handler, SsOpenMpeg4Demuxer, 1024, SsContainer::Mpeg4 },
    { &CLSID_RxMfMp3ByteStreamHandler, SsClassKind::Handler, SsOpenMp3Demuxer, MAXULONGLONG, SsContainer::Mp3 },
    { &CLSID_RxMfWavByteStreamHandler, SsClassKind::Handler, SsOpenWaveDemuxer, 44, SsContainer::Wave },
    { &CLSID_RxMfAdtsByteStreamHandler, SsClassKind::Handler, SsOpenAdtsDemuxer, 2048, SsContainer::Adts },
    { &CLSID_RxMfMkvByteStreamHandler, SsClassKind::Handler, SsOpenMatroskaDemuxer, 1024, SsContainer::Mpeg4 },
    { &CLSID_RxMfMpeg4SinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::Mpeg4 },
    { &CLSID_RxMfFragmentedMpeg4SinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::FragmentedMpeg4 },
    { &CLSID_RxMf3gpSinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::ThreeGp },
    { &CLSID_RxMfMp3SinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::Mp3 },
    { &CLSID_RxMfWaveSinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::Wave },
    { &CLSID_RxMfAdtsSinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::Adts },
    { &CLSID_RxMfAviSinkFactory, SsClassKind::SinkFactory, nullptr, 0, SsContainer::Avi },
};

class SsClassFactory final : public IClassFactory
{
public:
    explicit
    SsClassFactory(
        _In_ const SsClass* Class) : Class(Class)
    {
        SsModuleLock();
    }

    ~SsClassFactory()
    {
        SsModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IClassFactory))
        {
            *Object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    CreateInstance(
        _In_opt_ IUnknown* Outer,
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        *Object = nullptr;
        if (Outer != nullptr)
            return CLASS_E_NOAGGREGATION;

        if (Class->Kind == SsClassKind::Handler)
            return SsCreateByteStreamHandler(Class->Open, Class->MaxBytes, Riid, Object);
        return SsCreateSinkFactory(Class->Container, Riid, Object);
    }

    STDMETHODIMP
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            SsModuleLock();
        else
            SsModuleUnlock();
        return S_OK;
    }

private:
    LONG RefCount = 1;
    const SsClass* Class;
};

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    SsClassFactory* Factory;
    HRESULT hr;
    SIZE_T Index;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    for (Index = 0; Index < _countof(SsClasses); Index++)
    {
        if (!IsEqualCLSID(*SsClasses[Index].Clsid, Clsid))
            continue;

        Factory = new (std::nothrow) SsClassFactory(&SsClasses[Index]);
        if (Factory == nullptr)
            return E_OUTOFMEMORY;
        hr = Factory->QueryInterface(Riid, Object);
        Factory->Release();
        return hr;
    }

    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI
DllCanUnloadNow(VOID)
{
    return SsLockCount == 0 ? S_OK : S_FALSE;
}

EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateWAVEMediaSink(
    _In_ IMFByteStream* TargetByteStream,
    _In_ IMFMediaType* AudioMediaType,
    _Outptr_ IMFMediaSink** MediaSink)
{
    std::unique_ptr<SsMuxer> Muxer;

    if (MediaSink == nullptr)
        return E_POINTER;
    *MediaSink = nullptr;
    if (TargetByteStream == nullptr || AudioMediaType == nullptr)
        return E_INVALIDARG;

    Muxer = SsCreateWaveMuxer();
    if (!Muxer)
        return E_OUTOFMEMORY;
    return SsCreateMediaSink(TargetByteStream, 1, &AudioMediaType, nullptr, Muxer, MediaSink);
}

/* AVI writing is not provided */
EXTERN_C
HRESULT
STDAPICALLTYPE
MFCreateAVIMediaSink(
    _In_ IMFByteStream* ByteStream,
    _In_ IMFMediaType* VideoMediaType,
    _In_opt_ IMFMediaType* AudioMediaType,
    _Outptr_ IMFMediaSink** MediaSink)
{
    UNREFERENCED_PARAMETER(ByteStream);
    UNREFERENCED_PARAMETER(VideoMediaType);
    UNREFERENCED_PARAMETER(AudioMediaType);

    RX_UNIMPLEMENTED();
    if (MediaSink == nullptr)
        return E_POINTER;
    *MediaSink = nullptr;
    return E_NOTIMPL;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
