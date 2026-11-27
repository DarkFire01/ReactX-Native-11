/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source reader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "reader.hpp"

RwSourceReader::RwSourceReader() :
    SourceCallback(this, &RwSourceReader::OnSourceEvent),
    StreamCallback(this, &RwSourceReader::OnStreamEvent),
    WorkCallback(this, &RwSourceReader::OnWork)
{
    InitializeCriticalSection(&Lock);
    InitializeConditionVariable(&Changed);
    PropVariantInit(&PendingPosition);
    RwModuleLock();
}

RwSourceReader::~RwSourceReader()
{
    PropVariantClear(&PendingPosition);
    DeleteCriticalSection(&Lock);
    RwModuleUnlock();
}

ULONG
RwSourceReader::InternalRelease(VOID)
{
    ULONG Count = InterlockedDecrement(&InternalRefs);

    if (Count == 0)
        delete this;
    return Count;
}

STDMETHODIMP
RwSourceReader::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;

    if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IMFSourceReader) || Riid == __uuidof(IMFSourceReaderEx))
    {
        *Object = static_cast<IMFSourceReaderEx*>(this);
        AddRef();
        return S_OK;
    }

    *Object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
RwSourceReader::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
RwSourceReader::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
    {
        Shutdown();
        InternalRelease();
    }
    return Count;
}

HRESULT
RwSourceReader::Initialize(
    _In_ IMFMediaSource* MediaSource,
    _In_ BOOLEAN Owns,
    _In_opt_ IMFAttributes* Attributes)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaType> Native;
    DWORD Count;
    DWORD Index;
    BOOL Selected;
    HRESULT hr;

    Source = MediaSource;
    OwnsSource = Owns;

    hr = MFCreateAttributes(Settings.Put(), 4);
    if (FAILED(hr))
        return hr;
    if (Attributes != nullptr)
    {
        Attributes->CopyAllItems(Settings.Get());
        Attributes->GetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, IID_PPV_ARGS(Callback.Put()));
        Attributes->GetUnknown(MF_SOURCE_READER_D3D_MANAGER, IID_PPV_ARGS(D3DManager.Put()));
        VideoProcessing = MFGetAttributeUINT32(Attributes, MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, FALSE) != 0;
        AdvancedProcessing =
            MFGetAttributeUINT32(Attributes, MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, FALSE) != 0;
        DisableConverters = MFGetAttributeUINT32(Attributes, MF_READWRITE_DISABLE_CONVERTERS, FALSE) != 0;
        HardwareTransforms = MFGetAttributeUINT32(Attributes, MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE) != 0;
        Disconnect = MFGetAttributeUINT32(Attributes, MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN, FALSE) != 0;
    }

    /* The plain color converter only works in system memory */
    if (D3DManager.Get() != nullptr && VideoProcessing && !AdvancedProcessing)
        return E_INVALIDARG;

    hr = Source->CreatePresentationDescriptor(Presentation.Put());
    if (FAILED(hr))
        return hr;

    hr = Presentation->GetStreamDescriptorCount(&Count);
    if (FAILED(hr))
        return hr;

    Streams.resize(Count);
    for (Index = 0; Index < Count; Index++)
    {
        RwReaderStream& Stream = Streams[Index];

        hr = Presentation->GetStreamDescriptorByIndex(Index, &Selected, Descriptor.Put());
        if (FAILED(hr))
            return hr;
        Stream.Descriptor = Descriptor;
        Stream.Selected = Selected != FALSE;
        Descriptor->GetStreamIdentifier(&Stream.Identifier);

        hr = Descriptor->GetMediaTypeHandler(Stream.Handler.Put());
        if (SUCCEEDED(hr))
            hr = Stream.Handler->GetMajorType(&Stream.Major);
        if (FAILED(hr))
            return hr;

        hr = Stream.Handler->GetCurrentMediaType(Native.Put());
        if (FAILED(hr))
        {
            hr = Stream.Handler->GetMediaTypeByIndex(0, Native.Put());
            if (SUCCEEDED(hr))
                hr = Stream.Handler->SetCurrentMediaType(Native.Get());
        }
        if (SUCCEEDED(hr))
            hr = RwCloneType(Native.Get(), Stream.Current.Put());
        if (FAILED(hr))
            return hr;
    }

    return Source->BeginGetEvent(&SourceCallback, nullptr);
}

VOID
RwSourceReader::Shutdown(VOID)
{
    RxComPtr<IMFMediaSource> Owned;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return;
    }
    IsShutdown = TRUE;
    Requests.clear();
    for (RwReaderStream& Stream : Streams)
    {
        Stream.Chain.Clear();
        Stream.Inputs.clear();
        Stream.Outputs.clear();
    }
    Owned = Source;
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);

    if (Owned.Get() == nullptr)
        return;
    if (Disconnect)
        Owned->Stop();
    else
        Owned->Shutdown();
}

HRESULT
RwSourceReader::ResolveStream(
    _In_ DWORD StreamIndex,
    _Out_ DWORD* Resolved)
{
    const GUID* Major;
    DWORD Index;

    *Resolved = 0;
    if (StreamIndex == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)
        Major = &MFMediaType_Video;
    else if (StreamIndex == (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM)
        Major = &MFMediaType_Audio;
    else
        Major = nullptr;

    if (Major == nullptr)
    {
        if (StreamIndex >= Streams.size())
            return MF_E_INVALIDSTREAMNUMBER;
        *Resolved = StreamIndex;
        return S_OK;
    }

    for (Index = 0; Index < Streams.size(); Index++)
    {
        if (IsEqualGUID(Streams[Index].Major, *Major))
        {
            *Resolved = Index;
            return S_OK;
        }
    }
    return MF_E_INVALIDSTREAMNUMBER;
}

HRESULT
RwSourceReader::StartSource(
    _In_ const PROPVARIANT* Position)
{
    DWORD Index;
    HRESULT hr;

    for (Index = 0; Index < Streams.size(); Index++)
    {
        RwReaderStream& Stream = Streams[Index];

        if (Stream.Selected)
            Presentation->SelectStream(Index);
        else
            Presentation->DeselectStream(Index);

        /* A restart without a position keeps the streams that run; only new ones wait for their start */
        if (Stream.Selected && (Position->vt != VT_EMPTY || !Stream.Active))
        {
            Stream.AwaitingStart = TRUE;
            Stream.Requests = 0;
        }
        if (!Stream.Selected)
            Stream.Active = FALSE;
    }

    hr = Source->Start(Presentation.Get(), &GUID_NULL, Position);
    if (FAILED(hr))
    {
        RX_TRACE(L"source start failed (0x%08lX)", hr);
        return hr;
    }

    Started = TRUE;
    NeedRestart = FALSE;
    return S_OK;
}

VOID
RwSourceReader::RequestSample(
    _Inout_ RwReaderStream& Stream)
{
    RwSourceItem Item;
    HRESULT hr;

    if (Stream.Requests > 0 || Stream.SourceEnded || Stream.AwaitingStart || Stream.Stream.Get() == nullptr)
        return;

    hr = Stream.Stream->RequestSample(nullptr);
    if (SUCCEEDED(hr))
    {
        Stream.Requests++;
        return;
    }

    if (hr == MF_E_END_OF_STREAM)
    {
        Item.Kind = RwSourceItemKind::EndOfStream;
        Stream.SourceEnded = TRUE;
    }
    else
    {
        Item.Kind = RwSourceItemKind::Error;
        Item.Status = hr;
    }
    Stream.Inputs.push_back(std::move(Item));
}

HRESULT
RwSourceReader::PushOutput(
    _In_ DWORD Index,
    _In_ IMFSample* Sample)
{
    RwReaderStream& Stream = Streams[Index];
    RxComPtr<IMFMediaType> Type;
    RwReadResult Result;
    LONGLONG Duration = 0;
    SIZE_T Last;
    UINT32 Clean;

    /* A processor at the end keeps the type the application chose; anything else reports its new one */
    if (Stream.Chain.TakeTypeChange())
    {
        Result.Flags |= MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED;
        Last = Stream.Chain.Count() - 1;
        if ((Last == 0 || Stream.Chain.At(Last).FollowInput) && SUCCEEDED(Stream.Chain.GetOutputType(Type.Put())))
            RwCloneType(Type.Get(), Stream.Current.Put());
    }
    if (Stream.NativeChanged)
    {
        Result.Flags |= MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED;
        Stream.NativeChanged = FALSE;
    }

    /* Decoded and converted frames all stand on their own */
    if (Stream.Chain.Count() != 0 && FAILED(Sample->GetUINT32(MFSampleExtension_CleanPoint, &Clean)))
        Sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);

    if (FAILED(Sample->GetSampleTime(&Result.Time)))
        Result.Time = 0;
    if (SUCCEEDED(Sample->GetSampleDuration(&Duration)))
        Stream.NextTime = Result.Time + Duration;
    else
        Stream.NextTime = Result.Time;

    Result.Sample = Sample;
    Stream.Outputs.push_back(std::move(Result));
    return S_OK;
}

VOID
RwSourceReader::ProcessInput(
    _In_ DWORD Index)
{
    RwReaderStream& Stream = Streams[Index];
    RwSourceItem Item;
    RxComPtr<IMFMediaBuffer> Contiguous;
    RwSampleQueue Produced;
    RwReadResult Result;
    DWORD BufferCount = 0;
    BOOLEAN Done = FALSE;
    HRESULT hr = S_OK;

    if (Stream.Draining)
    {
        hr = Stream.Chain.DrainStep(Produced, &Done);
        while (!Produced.empty())
        {
            PushOutput(Index, Produced.front().Get());
            Produced.pop_front();
        }
        if (FAILED(hr) || Done)
        {
            Stream.Draining = FALSE;
            Result.Status = hr;
            Result.Flags = FAILED(hr) ? MF_SOURCE_READERF_ERROR : MF_SOURCE_READERF_ENDOFSTREAM;
            if (FAILED(hr) || Stream.DrainEnds)
                Stream.Outputs.push_back(std::move(Result));
        }
        return;
    }

    Item = std::move(Stream.Inputs.front());
    Stream.Inputs.pop_front();
    switch (Item.Kind)
    {
        case RwSourceItemKind::Sample:
            /* Samples leave the reader in one piece, as decoders and applications expect */
            if (SUCCEEDED(Item.Sample->GetBufferCount(&BufferCount)) && BufferCount > 1)
            {
                hr = Item.Sample->ConvertToContiguousBuffer(Contiguous.Put());
                if (FAILED(hr))
                    break;
            }
            hr = Stream.Chain.Process(Item.Sample.Get(), Produced);
            break;

        case RwSourceItemKind::EndOfStream:
            Stream.Chain.BeginDrain();
            Stream.Draining = TRUE;
            Stream.DrainEnds = TRUE;
            return;

        case RwSourceItemKind::Tick:
            Result.Flags = MF_SOURCE_READERF_STREAMTICK;
            Result.Time = Item.Time;
            Stream.Outputs.push_back(std::move(Result));
            return;

        case RwSourceItemKind::FormatChange:
            Stream.NativeChanged = TRUE;
            if (Stream.Chain.Count() == 0)
                RwCloneType(Item.Type.Get(), Stream.Current.Put());
            else
                hr = Stream.Chain.At(0).Mft->SetInputType(Stream.Chain.At(0).InputId, Item.Type.Get(), 0);
            break;

        case RwSourceItemKind::Error:
            hr = Item.Status;
            break;
    }

    while (!Produced.empty())
    {
        PushOutput(Index, Produced.front().Get());
        Produced.pop_front();
    }

    if (FAILED(hr))
    {
        RX_TRACE(L"stream %lu failed (0x%08lX)", Index, hr);
        Result.Status = hr;
        Result.Flags = MF_SOURCE_READERF_ERROR;
        Stream.Outputs.push_back(std::move(Result));
        return;
    }
}

BOOLEAN
RwSourceReader::Service(
    _In_ DWORD StreamIndex,
    _Out_ DWORD* Actual,
    _Out_ RwReadResult* Result)
{
    LONGLONG BestTime;
    LONGLONG Time;
    DWORD Best;
    DWORD Index;
    BOOLEAN Progress;
    BOOLEAN Waiting;

    *Actual = StreamIndex;
    for (;;)
    {
        if (StreamIndex != (DWORD)MF_SOURCE_READER_ANY_STREAM)
        {
            RwReaderStream& Stream = Streams[StreamIndex];

            if (!Stream.Outputs.empty())
            {
                *Result = std::move(Stream.Outputs.front());
                Stream.Outputs.pop_front();
                if (Result->Flags & MF_SOURCE_READERF_ENDOFSTREAM)
                    Stream.Ended = TRUE;
                else if (Result->Sample.Get() != nullptr)
                    RequestSample(Stream);
                return TRUE;
            }
            if (Stream.HasWork())
            {
                ProcessInput(StreamIndex);
                continue;
            }
            if (Stream.Ended)
            {
                *Result = RwReadResult();
                Result->Flags = MF_SOURCE_READERF_ENDOFSTREAM;
                return TRUE;
            }

            RequestSample(Stream);
            return FALSE;
        }

        /* Any stream: once every running stream has something, the earliest one goes first */
        Progress = FALSE;
        Waiting = FALSE;
        for (Index = 0; Index < Streams.size(); Index++)
        {
            RwReaderStream& Stream = Streams[Index];

            if (!Stream.Selected || Stream.Ended || !Stream.Outputs.empty())
                continue;
            if (Stream.HasWork())
            {
                ProcessInput(Index);
                Progress = TRUE;
            }
            else
            {
                RequestSample(Stream);
                Waiting = TRUE;
            }
        }
        if (Progress)
            continue;

        Best = MAXDWORD;
        BestTime = 0;
        for (Index = 0; Index < Streams.size() && !Waiting; Index++)
        {
            RwReaderStream& Stream = Streams[Index];

            if (!Stream.Selected || Stream.Ended)
                continue;

            Time = Stream.Outputs.front().Sample.Get() != nullptr ? Stream.Outputs.front().Time : Stream.NextTime;
            if (Best == MAXDWORD || Time < BestTime)
            {
                Best = Index;
                BestTime = Time;
            }
        }
        if (Waiting)
            return FALSE;

        if (Best != MAXDWORD)
        {
            StreamIndex = Best;
            *Actual = Best;
            continue;
        }

        *Result = RwReadResult();
        Result->Flags = MF_SOURCE_READERF_ENDOFSTREAM;
        return TRUE;
    }
}

VOID
RwSourceReader::FlushStream(
    _In_ DWORD Index)
{
    RwReaderStream& Stream = Streams[Index];

    Stream.Chain.Flush();
    Stream.Inputs.clear();
    Stream.Outputs.clear();
    Stream.Draining = FALSE;
}

VOID
RwSourceReader::ScheduleWork(VOID)
{
    HRESULT hr;

    if (WorkQueued || IsShutdown)
        return;

    WorkQueued = TRUE;
    hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_MULTITHREADED, 0, &WorkCallback, nullptr);
    if (FAILED(hr))
    {
        RX_TRACE(L"work item failed (0x%08lX)", hr);
        WorkQueued = FALSE;
    }
}

HRESULT
RwSourceReader::OnWork(
    _In_ IMFAsyncResult* Result)
{
    RwReadResult Read;
    RwAsyncRequest Request;
    PROPVARIANT Empty;
    DWORD Actual;

    UNREFERENCED_PARAMETER(Result);

    EnterCriticalSection(&Lock);
    WorkQueued = FALSE;
    if (Working || IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return S_OK;
    }
    Working = TRUE;

    PropVariantInit(&Empty);
    if (!Started)
        StartSource(&PendingPosition);
    else if (NeedRestart)
        StartSource(&Empty);

    while (!Requests.empty() && !IsShutdown)
    {
        Request = Requests.front();
        if (Request.Flush)
        {
            Requests.pop_front();
            LeaveCriticalSection(&Lock);
            Callback->OnFlush(Request.Stream);
            EnterCriticalSection(&Lock);
            continue;
        }

        if (!Service(Request.Stream, &Actual, &Read))
            break;

        Requests.pop_front();
        LeaveCriticalSection(&Lock);
        Callback->OnReadSample(Read.Status, Actual, Read.Flags, Read.Time, Read.Sample.Get());
        Read = RwReadResult();
        EnterCriticalSection(&Lock);
    }

    Working = FALSE;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
RwSourceReader::OnSourceEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IMFMediaEvent> Event;
    MediaEventType Type = MEUnknown;
    BOOLEAN Rearm;
    BOOLEAN Forward;
    HRESULT hr;

    hr = Source->EndGetEvent(Result, Event.Put());
    if (FAILED(hr))
        return S_OK;
    Event->GetType(&Type);

    EnterCriticalSection(&Lock);
    HandleSourceEvent(Event.Get());
    Rearm = !IsShutdown;
    Forward = Callback.Get() != nullptr && !IsShutdown && Type != MENewStream && Type != MEUpdatedStream &&
              Type != MESourceStarted && Type != MESourceSeeked && Type != MESourceStopped &&
              Type != MESourcePaused && Type != MEEndOfPresentation;
    if (Callback.Get() != nullptr && !Requests.empty())
        ScheduleWork();
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);

    if (Forward)
        Callback->OnEvent((DWORD)MF_SOURCE_READER_MEDIASOURCE, Event.Get());
    if (Rearm)
        Source->BeginGetEvent(&SourceCallback, nullptr);
    return S_OK;
}

VOID
RwSourceReader::HandleSourceEvent(
    _In_ IMFMediaEvent* Event)
{
    RxComPtr<IMFMediaStream> MediaStream;
    RxComPtr<IMFStreamDescriptor> Descriptor;
    MediaEventType Type = MEUnknown;
    PROPVARIANT Value;
    HRESULT Status = S_OK;
    DWORD Identifier;
    DWORD Index;

    Event->GetType(&Type);
    Event->GetStatus(&Status);
    if (Type != MENewStream && Type != MEUpdatedStream)
    {
        if (Type == MEError && FAILED(Status))
        {
            for (RwReaderStream& Stream : Streams)
            {
                RwSourceItem Item;

                Item.Kind = RwSourceItemKind::Error;
                Item.Status = Status;
                if (Stream.Selected)
                    Stream.Inputs.push_back(std::move(Item));
            }
        }
        return;
    }

    PropVariantInit(&Value);
    if (FAILED(Event->GetValue(&Value)) || Value.vt != VT_UNKNOWN || Value.punkVal == nullptr ||
        FAILED(Value.punkVal->QueryInterface(IID_PPV_ARGS(MediaStream.Put()))))
    {
        PropVariantClear(&Value);
        return;
    }
    PropVariantClear(&Value);

    if (FAILED(MediaStream->GetStreamDescriptor(Descriptor.Put())) ||
        FAILED(Descriptor->GetStreamIdentifier(&Identifier)))
    {
        return;
    }

    for (Index = 0; Index < Streams.size(); Index++)
    {
        if (Streams[Index].Identifier != Identifier)
            continue;

        if (Streams[Index].Stream.Get() != MediaStream.Get())
        {
            Streams[Index].Stream = MediaStream;
            if (FAILED(MediaStream->BeginGetEvent(&StreamCallback, MediaStream.Get())))
                RX_TRACE(L"stream %lu event loop did not start", Index);
        }
        Streams[Index].Active = TRUE;
        return;
    }
}

HRESULT
RwSourceReader::OnStreamEvent(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IUnknown> State;
    RxComPtr<IMFMediaStream> MediaStream;
    RxComPtr<IMFMediaEvent> Event;
    BOOLEAN Rearm;
    HRESULT hr;

    if (FAILED(Result->GetState(State.Put())) || State.Get() == nullptr ||
        FAILED(State->QueryInterface(IID_PPV_ARGS(MediaStream.Put()))))
    {
        return S_OK;
    }

    hr = MediaStream->EndGetEvent(Result, Event.Put());
    if (FAILED(hr))
        return S_OK;

    EnterCriticalSection(&Lock);
    HandleStreamEvent(MediaStream.Get(), Event.Get());
    Rearm = !IsShutdown;
    if (Callback.Get() != nullptr && !Requests.empty())
        ScheduleWork();
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);

    if (Rearm)
        MediaStream->BeginGetEvent(&StreamCallback, MediaStream.Get());
    return S_OK;
}

VOID
RwSourceReader::HandleStreamEvent(
    _In_ IMFMediaStream* MediaStream,
    _In_ IMFMediaEvent* Event)
{
    RwReaderStream* Stream = nullptr;
    MediaEventType Type = MEUnknown;
    RwSourceItem Item;
    PROPVARIANT Value;
    HRESULT Status = S_OK;

    for (RwReaderStream& Candidate : Streams)
    {
        if (Candidate.Stream.Get() == MediaStream)
        {
            Stream = &Candidate;
            break;
        }
    }
    if (Stream == nullptr)
        return;

    Event->GetType(&Type);
    Event->GetStatus(&Status);
    PropVariantInit(&Value);
    Event->GetValue(&Value);

    switch (Type)
    {
        case MEStreamStarted:
        case MEStreamSeeked:
            Stream->AwaitingStart = FALSE;
            Stream->Requests = 0;
            break;

        case MEMediaSample:
            if (Stream->Requests > 0)
                Stream->Requests--;
            if (Stream->AwaitingStart || Value.vt != VT_UNKNOWN || Value.punkVal == nullptr)
                break;
            if (SUCCEEDED(Value.punkVal->QueryInterface(IID_PPV_ARGS(Item.Sample.Put()))))
            {
                Item.Kind = RwSourceItemKind::Sample;
                Stream->Inputs.push_back(std::move(Item));
            }
            break;

        case MEEndOfStream:
            if (Stream->AwaitingStart)
                break;
            Stream->Requests = 0;
            Stream->SourceEnded = TRUE;
            Item.Kind = RwSourceItemKind::EndOfStream;
            Stream->Inputs.push_back(std::move(Item));
            break;

        case MEStreamTick:
            Item.Kind = RwSourceItemKind::Tick;
            Item.Time = Value.vt == VT_I8 ? Value.hVal.QuadPart : 0;
            Stream->Inputs.push_back(std::move(Item));
            break;

        case MEStreamFormatChanged:
            if (Value.vt == VT_UNKNOWN && Value.punkVal != nullptr &&
                SUCCEEDED(Value.punkVal->QueryInterface(IID_PPV_ARGS(Item.Type.Put()))))
            {
                Item.Kind = RwSourceItemKind::FormatChange;
                Stream->Inputs.push_back(std::move(Item));
            }
            break;

        case MEError:
            Item.Kind = RwSourceItemKind::Error;
            Item.Status = FAILED(Status) ? Status : E_FAIL;
            Stream->Inputs.push_back(std::move(Item));
            break;

        default:
            break;
    }

    PropVariantClear(&Value);
}

STDMETHODIMP
RwSourceReader::GetStreamSelection(
    _In_ DWORD StreamIndex,
    _Out_ BOOL* Selected)
{
    DWORD Index;
    HRESULT hr;

    if (Selected == nullptr)
        return E_POINTER;

    RxMfLock Guard(&Lock);
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;
    *Selected = Streams[Index].Selected;
    return S_OK;
}

STDMETHODIMP
RwSourceReader::SetStreamSelection(
    _In_ DWORD StreamIndex,
    _In_ BOOL Selected)
{
    DWORD First;
    DWORD Last;
    DWORD Index;
    HRESULT hr;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FAILED(Error))
        return Error;

    if (StreamIndex == (DWORD)MF_SOURCE_READER_ALL_STREAMS)
    {
        First = 0;
        Last = (DWORD)Streams.size();
    }
    else
    {
        hr = ResolveStream(StreamIndex, &First);
        if (FAILED(hr))
            return hr;
        Last = First + 1;
    }

    for (Index = First; Index < Last; Index++)
    {
        RwReaderStream& Stream = Streams[Index];

        if (Selected)
            Presentation->SelectStream(Index);
        else
            Presentation->DeselectStream(Index);

        if (Selected && !Stream.Selected && Started && !Stream.Active)
            NeedRestart = TRUE;
        if (!Selected && Stream.Selected)
            FlushStream(Index);
        Stream.Selected = Selected != FALSE;
    }

    return S_OK;
}

STDMETHODIMP
RwSourceReader::GetNativeMediaType(
    _In_ DWORD StreamIndex,
    _In_ DWORD TypeIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    RxComPtr<IMFMediaType> Native;
    DWORD Index;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;

    RxMfLock Guard(&Lock);
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;

    if (TypeIndex == (DWORD)MF_SOURCE_READER_CURRENT_TYPE_INDEX)
        hr = Streams[Index].Handler->GetCurrentMediaType(Native.Put());
    else
        hr = Streams[Index].Handler->GetMediaTypeByIndex(TypeIndex, Native.Put());
    if (FAILED(hr))
        return hr;

    return RwCloneType(Native.Get(), Type);
}

STDMETHODIMP
RwSourceReader::GetCurrentMediaType(
    _In_ DWORD StreamIndex,
    _COM_Outptr_ IMFMediaType** Type)
{
    DWORD Index;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    *Type = nullptr;

    RxMfLock Guard(&Lock);
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;
    return RwCloneType(Streams[Index].Current.Get(), Type);
}

STDMETHODIMP
RwSourceReader::SetCurrentMediaType(
    _In_ DWORD StreamIndex,
    _Reserved_ DWORD* Reserved,
    _In_ IMFMediaType* Type)
{
    DWORD Index;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Reserved);

    if (Type == nullptr)
        return E_POINTER;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FAILED(Error))
        return Error;
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;
    return ConfigureStream(Index, Type);
}

STDMETHODIMP
RwSourceReader::SetCurrentPosition(
    _In_ REFGUID TimeFormat,
    _In_ REFPROPVARIANT Position)
{
    DWORD Index;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FAILED(Error))
        return Error;
    if (!IsEqualGUID(TimeFormat, GUID_NULL))
        return MF_E_UNSUPPORTED_TIME_FORMAT;
    if (Position.vt != VT_I8)
        return E_INVALIDARG;
    if (Callback.Get() != nullptr && !Requests.empty())
        return MF_E_INVALIDREQUEST;

    for (Index = 0; Index < Streams.size(); Index++)
    {
        FlushStream(Index);
        Streams[Index].SourceEnded = FALSE;
        Streams[Index].Ended = FALSE;
    }

    if (!Started)
        return PropVariantCopy(&PendingPosition, &Position);
    return StartSource(&Position);
}

STDMETHODIMP
RwSourceReader::ReadSample(
    _In_ DWORD StreamIndex,
    _In_ DWORD ControlFlags,
    _Out_opt_ DWORD* ActualStreamIndex,
    _Out_opt_ DWORD* StreamFlags,
    _Out_opt_ LONGLONG* Timestamp,
    _COM_Outptr_opt_ IMFSample** Sample)
{
    RwReadResult Result;
    RwAsyncRequest Request;
    PROPVARIANT Empty;
    BOOLEAN AnySelected = FALSE;
    DWORD Index = StreamIndex;
    DWORD Actual;
    HRESULT hr;

    if (Callback.Get() != nullptr)
    {
        if (ActualStreamIndex != nullptr || StreamFlags != nullptr || Timestamp != nullptr || Sample != nullptr)
            return E_INVALIDARG;
    }
    else if (StreamFlags == nullptr)
    {
        return E_POINTER;
    }

    if (Sample != nullptr)
        *Sample = nullptr;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FAILED(Error))
        return Error;

    if (StreamIndex == (DWORD)MF_SOURCE_READER_ANY_STREAM)
    {
        for (const RwReaderStream& Stream : Streams)
            AnySelected = AnySelected || Stream.Selected;

        /* Nothing can come back; the reader gives up for good */
        if (!AnySelected)
        {
            Error = E_INVALIDARG;
            if (Callback.Get() == nullptr)
            {
                if (ActualStreamIndex != nullptr)
                    *ActualStreamIndex = StreamIndex;
                *StreamFlags = MF_SOURCE_READERF_ERROR;
                if (Timestamp != nullptr)
                    *Timestamp = 0;
            }
            return Error;
        }
    }
    else
    {
        hr = ResolveStream(StreamIndex, &Index);
        if (FAILED(hr))
            return hr;
        if (!Streams[Index].Selected)
            return MF_E_INVALIDREQUEST;
        if (Streams[Index].TypeInvalid)
            return MF_E_INVALIDMEDIATYPE;
    }

    PropVariantInit(&Empty);
    if (!Started)
    {
        hr = StartSource(&PendingPosition);
        if (FAILED(hr))
            return hr;
    }
    else if (NeedRestart)
    {
        StartSource(&Empty);
    }

    /* A drain request pushes out what the decoders hold before the next sample */
    if ((ControlFlags & MF_SOURCE_READER_CONTROLF_DRAIN) && Index != (DWORD)MF_SOURCE_READER_ANY_STREAM &&
        !Streams[Index].Draining && Streams[Index].Chain.Count() != 0)
    {
        Streams[Index].Chain.BeginDrain();
        Streams[Index].Draining = TRUE;
        Streams[Index].DrainEnds = FALSE;
    }

    if (Callback.Get() != nullptr)
    {
        Request.Stream = Index;
        Request.Flags = ControlFlags;
        Request.Flush = FALSE;
        Requests.push_back(Request);
        ScheduleWork();
        return S_OK;
    }

    while (!Service(Index, &Actual, &Result))
    {
        SleepConditionVariableCS(&Changed, &Lock, INFINITE);
        if (IsShutdown)
            return MF_E_SHUTDOWN;
    }

    if (ActualStreamIndex != nullptr)
        *ActualStreamIndex = Actual;
    *StreamFlags = Result.Flags;
    if (Timestamp != nullptr)
        *Timestamp = Result.Time;
    if (Sample != nullptr)
        *Sample = Result.Sample.Copy();
    return Result.Status;
}

STDMETHODIMP
RwSourceReader::Flush(
    _In_ DWORD StreamIndex)
{
    RwAsyncRequest Notice;
    DWORD Index = 0;
    HRESULT hr;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    if (FAILED(Error))
        return Error;

    if (StreamIndex != (DWORD)MF_SOURCE_READER_ALL_STREAMS)
    {
        hr = ResolveStream(StreamIndex, &Index);
        if (FAILED(hr))
            return hr;
    }

    /* Requests still queued for the flushed streams are dropped without a callback */
    for (auto Entry = Requests.begin(); Entry != Requests.end();)
    {
        if (!Entry->Flush && (StreamIndex == (DWORD)MF_SOURCE_READER_ALL_STREAMS || Entry->Stream == Index))
            Entry = Requests.erase(Entry);
        else
            ++Entry;
    }

    if (StreamIndex == (DWORD)MF_SOURCE_READER_ALL_STREAMS)
    {
        for (Index = 0; Index < Streams.size(); Index++)
            FlushStream(Index);
        Index = StreamIndex;
    }
    else
    {
        FlushStream(Index);
    }

    if (Callback.Get() != nullptr)
    {
        Notice.Stream = Index;
        Notice.Flags = 0;
        Notice.Flush = TRUE;
        Requests.push_back(Notice);
        ScheduleWork();
    }
    return S_OK;
}

STDMETHODIMP
RwSourceReader::GetServiceForStream(
    _In_ DWORD StreamIndex,
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    RxComPtr<IMFMediaSource> MediaSource;
    std::vector<RxComPtr<IMFTransform>> Transforms;
    DWORD Index;
    SIZE_T Node;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    {
        RxMfLock Guard(&Lock);
        if (IsShutdown)
            return MF_E_SHUTDOWN;
        MediaSource = Source;
        if (StreamIndex != (DWORD)MF_SOURCE_READER_MEDIASOURCE)
        {
            hr = ResolveStream(StreamIndex, &Index);
            if (FAILED(hr))
                return hr;
            for (Node = Streams[Index].Chain.Count(); Node > 0; Node--)
                Transforms.push_back(Streams[Index].Chain.At(Node - 1).Mft);
        }
    }

    /* The last transform of the stream answers first, the source last */
    for (const RxComPtr<IMFTransform>& Transform : Transforms)
    {
        if (IsEqualGUID(Service, GUID_NULL))
            hr = Transform->QueryInterface(Riid, Object);
        else
            hr = MFGetService(Transform.Get(), Service, Riid, Object);
        if (SUCCEEDED(hr))
            return hr;
    }

    if (IsEqualGUID(Service, GUID_NULL))
        return MediaSource->QueryInterface(Riid, Object);
    return MFGetService(MediaSource.Get(), Service, Riid, Object);
}

STDMETHODIMP
RwSourceReader::GetPresentationAttribute(
    _In_ DWORD StreamIndex,
    _In_ REFGUID Key,
    _Out_ PROPVARIANT* Value)
{
    DWORD Characteristic;
    DWORD Index;
    HRESULT hr;

    if (Value == nullptr)
        return E_POINTER;
    PropVariantInit(Value);

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;

    if (StreamIndex == (DWORD)MF_SOURCE_READER_MEDIASOURCE)
    {
        if (IsEqualGUID(Key, MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS))
        {
            hr = Source->GetCharacteristics(&Characteristic);
            if (FAILED(hr))
                return hr;
            Value->vt = VT_UI4;
            Value->ulVal = Characteristic;
            return S_OK;
        }
        return Presentation->GetItem(Key, Value);
    }

    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;
    return Streams[Index].Descriptor->GetItem(Key, Value);
}

STDMETHODIMP
RwSourceReader::SetNativeMediaType(
    _In_ DWORD StreamIndex,
    _In_ IMFMediaType* Type,
    _Out_ DWORD* StreamFlags)
{
    DWORD Index;
    HRESULT hr;

    if (Type == nullptr || StreamFlags == nullptr)
        return E_POINTER;
    *StreamFlags = 0;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;

    RwReaderStream& Stream = Streams[Index];
    hr = Stream.Handler->SetCurrentMediaType(Type);
    if (FAILED(hr))
        return hr;

    for (SIZE_T Node = 0; Node < Stream.Chain.Count(); Node++)
    {
        if (Stream.Chain.At(Node).AddedByApp)
            *StreamFlags |= MF_SOURCE_READERF_ALLEFFECTSREMOVED;
    }
    *StreamFlags |= MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED;

    FlushStream(Index);
    Stream.Chain.Clear();
    Stream.TypeInvalid = FALSE;
    return RwCloneType(Type, Stream.Current.Put());
}

STDMETHODIMP
RwSourceReader::AddTransformForStream(
    _In_ DWORD StreamIndex,
    _In_ IUnknown* TransformOrActivate)
{
    RxComPtr<IMFTransform> Mft;
    RxComPtr<IMFActivate> Activate;
    RxComPtr<IMFMediaType> Output;
    RwTransform Node;
    DWORD Index;
    HRESULT hr;

    if (TransformOrActivate == nullptr)
        return E_INVALIDARG;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;

    RwReaderStream& Stream = Streams[Index];
    const GUID& Category =
        IsEqualGUID(Stream.Major, MFMediaType_Video) ? MFT_CATEGORY_VIDEO_EFFECT : MFT_CATEGORY_AUDIO_EFFECT;

    if (SUCCEEDED(TransformOrActivate->QueryInterface(IID_PPV_ARGS(Mft.Put()))))
        hr = RwWrapTransform(Mft.Get(), Category, D3DManager.Get(), Node);
    else if (SUCCEEDED(TransformOrActivate->QueryInterface(IID_PPV_ARGS(Activate.Put()))))
        hr = RwActivateTransform(Activate.Get(), Category, D3DManager.Get(), nullptr, Node);
    else
        return E_NOINTERFACE;
    if (FAILED(hr))
        return hr;

    hr = Node.Mft->SetInputType(Node.InputId, Stream.Current.Get(), 0);
    if (FAILED(hr))
        return MF_E_INVALIDMEDIATYPE;

    /* The effect keeps the format when it can */
    hr = RwSetOutputType(Node, Stream.Current.Get());
    if (FAILED(hr))
    {
        hr = RwFindOutputType(Node, nullptr, Output.Put());
        if (SUCCEEDED(hr))
            hr = RwSetOutputType(Node, Output.Get());
        if (FAILED(hr))
            return MF_E_INVALIDMEDIATYPE;
    }

    Node.AddedByApp = TRUE;
    Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    Node.Mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    Stream.Chain.Append(std::move(Node));

    Output.Reset();
    if (SUCCEEDED(Stream.Chain.GetOutputType(Output.Put())))
        RwCloneType(Output.Get(), Stream.Current.Put());
    return S_OK;
}

STDMETHODIMP
RwSourceReader::RemoveAllTransformsForStream(
    _In_ DWORD StreamIndex)
{
    RxComPtr<IMFMediaType> Output;
    DWORD Index;
    HRESULT hr;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;

    RwReaderStream& Stream = Streams[Index];
    Stream.Chain.RemoveAppTransforms();
    if (SUCCEEDED(Stream.Chain.GetOutputType(Output.Put())))
        return RwCloneType(Output.Get(), Stream.Current.Put());

    hr = Stream.Handler->GetCurrentMediaType(Output.Put());
    if (SUCCEEDED(hr))
        hr = RwCloneType(Output.Get(), Stream.Current.Put());
    return hr;
}

STDMETHODIMP
RwSourceReader::GetTransformForStream(
    _In_ DWORD StreamIndex,
    _In_ DWORD TransformIndex,
    _Out_opt_ GUID* Category,
    _COM_Outptr_ IMFTransform** Transform)
{
    DWORD Index;
    DWORD Visible = 0;
    SIZE_T Node;
    HRESULT hr;

    if (Transform == nullptr)
        return E_POINTER;
    *Transform = nullptr;

    RxMfLock Guard(&Lock);
    if (IsShutdown)
        return MF_E_SHUTDOWN;
    hr = ResolveStream(StreamIndex, &Index);
    if (FAILED(hr))
        return hr;

    for (Node = 0; Node < Streams[Index].Chain.Count(); Node++)
    {
        RwTransform& Entry = Streams[Index].Chain.At(Node);

        if (Entry.Hidden)
            continue;
        if (Visible++ != TransformIndex)
            continue;

        if (Category != nullptr)
            *Category = Entry.Category;
        *Transform = Entry.Mft.Copy();
        return S_OK;
    }

    return MF_E_INVALIDINDEX;
}

HRESULT
RwCreateSourceReader(
    _In_ IMFMediaSource* Source,
    _In_ BOOLEAN OwnsSource,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RwSourceReader* Reader;
    HRESULT hr;

    *Object = nullptr;
    Reader = new (std::nothrow) RwSourceReader();
    if (Reader == nullptr)
        return E_OUTOFMEMORY;

    hr = Reader->Initialize(Source, OwnsSource, Attributes);
    if (SUCCEEDED(hr))
        hr = Reader->QueryInterface(Riid, Object);
    Reader->Release();
    return hr;
}

static
HRESULT
RwResolveSource(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFByteStream* ByteStream,
    _COM_Outptr_ IMFMediaSource** Source)
{
    RxComPtr<IMFSourceResolver> Resolver;
    RxComPtr<IUnknown> Object;
    MF_OBJECT_TYPE Type = MF_OBJECT_INVALID;
    DWORD Flags = MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE;
    HRESULT hr;

    *Source = nullptr;
    hr = MFCreateSourceResolver(Resolver.Put());
    if (FAILED(hr))
        return hr;

    if (ByteStream != nullptr)
        hr = Resolver->CreateObjectFromByteStream(ByteStream, Url, Flags, nullptr, &Type, Object.Put());
    else
        hr = Resolver->CreateObjectFromURL(Url, Flags, nullptr, &Type, Object.Put());
    if (FAILED(hr))
        return hr;

    return Object->QueryInterface(IID_PPV_ARGS(Source));
}

HRESULT
RwCreateSourceReaderFromUrl(
    _In_opt_z_ LPCWSTR Url,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RxComPtr<IMFMediaSource> Source;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Url == nullptr)
        return E_INVALIDARG;

    hr = RwResolveSource(Url, nullptr, Source.Put());
    if (FAILED(hr))
        return hr;

    hr = RwCreateSourceReader(Source.Get(), TRUE, Attributes, Riid, Object);
    if (FAILED(hr))
        Source->Shutdown();
    return hr;
}

HRESULT
RwCreateSourceReaderFromObject(
    _In_ IUnknown* Unknown,
    _In_opt_ IMFAttributes* Attributes,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    RxComPtr<IMFMediaSource> Source;
    RxComPtr<IMFByteStream> ByteStream;
    HRESULT hr;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    if (Unknown == nullptr)
        return E_INVALIDARG;

    if (SUCCEEDED(Unknown->QueryInterface(IID_PPV_ARGS(Source.Put()))))
        return RwCreateSourceReader(Source.Get(), FALSE, Attributes, Riid, Object);

    hr = Unknown->QueryInterface(IID_PPV_ARGS(ByteStream.Put()));
    if (FAILED(hr))
        return E_INVALIDARG;

    hr = RwResolveSource(nullptr, ByteStream.Get(), Source.Put());
    if (FAILED(hr))
        return hr;

    hr = RwCreateSourceReader(Source.Get(), TRUE, Attributes, Riid, Object);
    if (FAILED(hr))
        Source->Shutdown();
    return hr;
}
