/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     mfreadwrite.dll internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mfshared.hpp"

#include <codecapi.h>
#include <deque>
#include <vector>

/* main.cpp */
VOID
RwModuleLock(VOID);

VOID
RwModuleUnlock(VOID);

/* mediatype.cpp */
BOOLEAN
RwIsUncompressedSubtype(
    _In_ REFGUID Major,
    _In_ REFGUID Subtype);

BOOLEAN
RwIsUncompressedType(
    _In_ IMFMediaType* Type);

HRESULT
RwCloneType(
    _In_ IMFMediaType* Source,
    _COM_Outptr_ IMFMediaType** Clone);

GUID
RwGetMajorType(
    _In_ IMFMediaType* Type);

GUID
RwGetSubtype(
    _In_ IMFMediaType* Type);

/* TRUE when Candidate carries every item of Wanted with the same value */
BOOLEAN
RwTypeSatisfies(
    _In_ IMFMediaType* Wanted,
    _In_ IMFMediaType* Candidate);

/* Recomputes the stride and sample size of an uncompressed video type */
VOID
RwUpdateVideoLayout(
    _Inout_ IMFMediaType* Type);

/* Fills the derived fields of a PCM or float type from its rate, channels and sample size */
VOID
RwUpdateAudioLayout(
    _Inout_ IMFMediaType* Type,
    _In_ BOOLEAN AddChannelMask);

/* transform.cpp */
struct RwTransform
{
    RxComPtr<IMFTransform> Mft;
    RxComPtr<IMFActivate> Activate;
    RxComPtr<IMFMediaEventGenerator> Events;
    GUID Category = GUID_NULL;

    /* Subtype the output keeps across format changes */
    GUID OutputSubtype = GUID_NULL;
    DWORD InputId = 0;
    DWORD OutputId = 0;
    LONG NeedInput = 0;
    BOOLEAN Async = FALSE;
    BOOLEAN Hidden = FALSE;
    BOOLEAN AddedByApp = FALSE;
    BOOLEAN Drained = FALSE;
    BOOLEAN DrainSent = FALSE;

    /* Converters derive their output from their input again when the input changes */
    BOOLEAN FollowInput = FALSE;

    /* What a converter that follows its input reports to the application after a change */
    RxComPtr<IMFMediaType> Reported;
};

using RwSampleQueue = std::deque<RxComPtr<IMFSample>>;

class RwTransformChain
{
public:
    RwTransformChain() = default;
    RwTransformChain(const RwTransformChain&) = delete;
    RwTransformChain& operator=(const RwTransformChain&) = delete;
    RwTransformChain(RwTransformChain&&) = default;

    RwTransformChain&
    operator=(
        _Inout_ RwTransformChain&& Other)
    {
        if (this != &Other)
        {
            Clear();
            Nodes = std::move(Other.Nodes);
            TypeChanged = Other.TypeChanged;
            Other.Nodes.clear();
        }
        return *this;
    }

    ~RwTransformChain()
    {
        Clear();
    }

    SIZE_T
    Count(VOID) const
    {
        return Nodes.size();
    }

    RwTransform&
    At(
        _In_ SIZE_T Index)
    {
        return Nodes[Index];
    }

    VOID
    Append(
        _Inout_ RwTransform&& Node)
    {
        Nodes.push_back(std::move(Node));
    }

    /* Shuts the transforms down and forgets them */
    VOID
    Clear(VOID);

    /* Removes the transforms the application added */
    VOID
    RemoveAppTransforms(VOID);

    /* Starts streaming on every transform once the types are set */
    VOID
    Begin(VOID);

    HRESULT
    Process(
        _In_ IMFSample* Sample,
        _Inout_ RwSampleQueue& Outputs);

    /* Drains every transform in one go */
    HRESULT
    Drain(
        _Inout_ RwSampleQueue& Outputs);

    /* Drains a little at a time, so transforms with a fixed pool of samples are not starved */
    VOID
    BeginDrain(VOID);

    HRESULT
    DrainStep(
        _Inout_ RwSampleQueue& Outputs,
        _Out_ BOOLEAN* Done);

    VOID
    Flush(VOID);

    /* TRUE once after a transform changed its output type */
    BOOLEAN
    TakeTypeChange(VOID)
    {
        BOOLEAN Changed = TypeChanged;

        TypeChanged = FALSE;
        return Changed;
    }

    /* The type the last transform hands out, as the application sees it */
    HRESULT
    GetOutputType(
        _COM_Outptr_ IMFMediaType** Type);

private:
    HRESULT
    Feed(
        _In_ SIZE_T Index,
        _In_ IMFSample* Sample,
        _Inout_ RwSampleQueue& Outputs);

    HRESULT
    Pull(
        _In_ SIZE_T Index,
        _In_ BOOLEAN Once,
        _Inout_ RwSampleQueue& Outputs);

    HRESULT
    HandleEvent(
        _In_ SIZE_T Index,
        _In_ BOOLEAN Wait,
        _Inout_ RwSampleQueue& Outputs,
        _Out_ MediaEventType* Type);

    HRESULT
    Renegotiate(
        _In_ SIZE_T Index);

    HRESULT
    Forward(
        _In_ SIZE_T Index,
        _In_ IMFSample* Sample,
        _Inout_ RwSampleQueue& Outputs);

    std::vector<RwTransform> Nodes;
    SIZE_T DrainIndex = 0;
    BOOLEAN TypeChanged = FALSE;
};

/* Lists the transforms of a category that convert Input to Output, best first */
HRESULT
RwEnumTransforms(
    _In_ REFGUID Category,
    _In_ UINT32 Flags,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Input,
    _In_opt_ const MFT_REGISTER_TYPE_INFO* Output,
    _Inout_ std::vector<RxComPtr<IMFActivate>>& Activates);

/* Creates the transform, unlocks it when it is asynchronous and hands it the D3D manager */
HRESULT
RwActivateTransform(
    _In_ IMFActivate* Activate,
    _In_ REFGUID Category,
    _In_opt_ IUnknown* D3DManager,
    _In_opt_ IMFAttributes* Settings,
    _Out_ RwTransform& Node);

/* The color converter and resampler DSPs are made by class, as their registrations list only some formats */
HRESULT
RwCreateTransform(
    _In_ REFCLSID Clsid,
    _In_ REFGUID Category,
    _Out_ RwTransform& Node);

HRESULT
RwWrapTransform(
    _In_ IMFTransform* Mft,
    _In_ REFGUID Category,
    _In_opt_ IUnknown* D3DManager,
    _Out_ RwTransform& Node);

/* Sets the output type and remembers its subtype for later format changes */
HRESULT
RwSetOutputType(
    _Inout_ RwTransform& Node,
    _In_ IMFMediaType* Type);

/* First available output type of a transform that satisfies Wanted, or the first one when Wanted is null */
HRESULT
RwFindOutputType(
    _In_ RwTransform& Node,
    _In_opt_ IMFMediaType* Wanted,
    _COM_Outptr_ IMFMediaType** Type);

/* reader.cpp */
HRESULT
RwCreateSourceReader(
    _In_ IMFMediaSource* Source,
    _In_ BOOLEAN OwnsSource,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
RwCreateSourceReaderFromUrl(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
RwCreateSourceReaderFromObject(
    _In_ IUnknown* Unknown,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* writer.cpp */
HRESULT
RwCreateSinkWriterFromUrl(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFByteStream* ByteStream,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

HRESULT
RwCreateSinkWriterFromSink(
    _In_ IMFMediaSink* Sink,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object);

/* An IMFAsyncCallback that holds an internal reference on its owner */
template <typename Owner>
class RwCallback final : public IMFAsyncCallback
{
public:
    using Handler = HRESULT (Owner::*)(_In_ IMFAsyncResult* Result);

    RwCallback(
        _In_ Owner* Parent,
        _In_ Handler Method) : Parent(Parent), Method(Method)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFAsyncCallback))
        {
            *Object = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return Parent->InternalAddRef();
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return Parent->InternalRelease();
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        *Flags = 0;
        *Queue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
        return S_OK;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        return (Parent->*Method)(Result);
    }

private:
    Owner* Parent;
    Handler Method;
};
