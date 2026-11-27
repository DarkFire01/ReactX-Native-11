/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A media source that presents the streams of several other sources as its own
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "media.hpp"

#include <memory>

class MfProxySource;

/* One stream of the proxy, fed by a stream of an inner source */
class MfProxyStream final : public IMFMediaStream
{
    friend class MfProxySource;

public:
    MfProxyStream(
        _In_ MfProxySource* Owner,
        _In_ IMFStreamDescriptor* ProxyDescriptor);

    ~MfProxyStream();

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    STDMETHODIMP
    GetMediaSource(
        _Outptr_ IMFMediaSource** Source) override;

    STDMETHODIMP
    GetStreamDescriptor(
        _Outptr_ IMFStreamDescriptor** Descriptor) override;

    STDMETHODIMP
    RequestSample(
        _In_opt_ IUnknown* Token) override;

private:
    HRESULT
    OnInnerEvent(
        _In_ IMFAsyncResult* Result);

    VOID
    Attach(
        _In_opt_ IMFMediaStream* NewInner);

    LONG RefCount = 1;
    MfProxySource* Parent;
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFMediaStream> Inner;
    RxMfCallback<MfProxyStream> InnerCallback;
};

/* Where a proxy stream comes from */
struct MfProxyMapping
{
    SIZE_T Source;
    DWORD InnerIndex;
    RxComPtr<IMFStreamDescriptor> InnerDescriptor;
    RxComPtr<IMFStreamDescriptor> ProxyDescriptor;
    RxComPtr<MfProxyStream> Stream;
    BOOLEAN Active = FALSE;
};

/* An inner source and its presentation */
struct MfProxyInner
{
    RxComPtr<IMFMediaSource> Source;
    RxComPtr<IMFPresentationDescriptor> Descriptor;
};

class MfProxySource : public IMFMediaSource, public IMFGetService
{
    friend class MfProxyStream;

public:
    MfProxySource();
    virtual ~MfProxySource();

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    STDMETHODIMP
    GetEvent(
        _In_ DWORD Flags,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    BeginGetEvent(
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndGetEvent(
        _In_ IMFAsyncResult* Result,
        _Outptr_ IMFMediaEvent** Event) override;

    STDMETHODIMP
    QueueEvent(
        _In_ MediaEventType Type,
        _In_ REFGUID ExtendedType,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value) override;

    STDMETHODIMP
    GetCharacteristics(
        _Out_ DWORD* Characteristics) override;

    STDMETHODIMP
    CreatePresentationDescriptor(
        _Outptr_ IMFPresentationDescriptor** Descriptor) override;

    STDMETHODIMP
    Start(
        _In_opt_ IMFPresentationDescriptor* Descriptor,
        _In_opt_ const GUID* TimeFormat,
        _In_opt_ const PROPVARIANT* StartPosition) override;

    STDMETHODIMP
    Stop(VOID) override;

    STDMETHODIMP
    Pause(VOID) override;

    STDMETHODIMP
    Shutdown(VOID) override;

    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    HRESULT
    InitializeEvents(VOID);

protected:
    /* Builds the proxy presentation from a set of sources; FirstId numbers the proxy streams */
    HRESULT
    SetInners(
        _In_ std::vector<RxComPtr<IMFMediaSource>>& Sources,
        _In_ DWORD FirstId);

    /* Called with the lock held when every inner source reached its end */
    virtual
    VOID
    OnPresentationEnded(VOID);

    /* Shuts down the inner sources too unless they are borrowed */
    virtual
    BOOLEAN
    OwnsInners(VOID)
    {
        return TRUE;
    }

    VOID
    Post(
        _In_ MediaEventType Type,
        _In_ HRESULT Status,
        _In_opt_ const PROPVARIANT* Value)
    {
        if (Events.Get() != nullptr)
            Events->QueueEventParamVar(Type, GUID_NULL, Status, Value);
    }

    /* Stops listening to and lets go of the inner sources */
    VOID
    ReleaseInners(VOID);

    CRITICAL_SECTION Lock;
    BOOLEAN IsShutdown = FALSE;
    RxComPtr<IMFMediaEventQueue> Events;
    RxComPtr<IMFPresentationDescriptor> Presentation;
    std::vector<MfProxyInner> Inners;
    std::vector<MfProxyMapping> Mappings;

private:
    class Listener;

    VOID
    OnInnerEvent(
        _In_ SIZE_T Index,
        _In_ IMFMediaEvent* Event);

    LONG RefCount = 1;
    std::vector<RxComPtr<IMFAsyncCallback>> Listeners;
    UINT32 Generation = 0;

    /* Inner replies still owed for the operation in flight */
    MediaEventType PendingEvent = MEUnknown;
    SIZE_T PendingReplies = 0;
    HRESULT PendingStatus = S_OK;
    PROPVARIANT PendingValue = {};
    SIZE_T EndedSources = 0;
};
