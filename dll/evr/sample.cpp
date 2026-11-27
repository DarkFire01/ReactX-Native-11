/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Video samples over Direct3D 9 surfaces and the pool that recycles them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "evr.hpp"

/* Tags a lent sample with the allocator generation it came from */
static const GUID EvSampleGeneration = { 0x5c1b9e27, 0x3f0d, 0x4a62, { 0x9b, 0x8e, 0x71, 0xd4, 0x0a, 0x26, 0xe3, 0x58 } };

/* A sample whose buffer is a surface, which can tell an allocator when it is free again */
class EvVideoSample final : public IMFSample,
                            public IMFDesiredSample,
                            public IMFTrackedSample
{
public:
    EvVideoSample(
        _In_ IMFSample* Wrapped) : Inner(Wrapped)
    {
        InitializeCriticalSection(&Lock);
        EvModuleLock();
    }

    ~EvVideoSample()
    {
        DeleteCriticalSection(&Lock);
        EvModuleUnlock();
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == IID_IUnknown || Riid == __uuidof(IMFSample) || Riid == __uuidof(IMFAttributes))
            *Object = static_cast<IMFSample*>(this);
        else if (Riid == __uuidof(IMFDesiredSample))
            *Object = static_cast<IMFDesiredSample*>(this);
        else if (Riid == __uuidof(IMFTrackedSample))
            *Object = static_cast<IMFTrackedSample*>(this);
        else
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IMFAttributes */
    EV_FORWARD_ATTRIBUTES

    /* IMFSample */
    EV_FORWARD(GetSampleFlags, (_Out_ DWORD* Flags), (Flags))
    EV_FORWARD(SetSampleFlags, (_In_ DWORD Flags), (Flags))
    EV_FORWARD(GetSampleTime, (_Out_ LONGLONG* Time), (Time))
    EV_FORWARD(SetSampleTime, (_In_ LONGLONG Time), (Time))
    EV_FORWARD(GetSampleDuration, (_Out_ LONGLONG* Duration), (Duration))
    EV_FORWARD(SetSampleDuration, (_In_ LONGLONG Duration), (Duration))
    EV_FORWARD(GetBufferCount, (_Out_ DWORD* Count), (Count))
    EV_FORWARD(GetBufferByIndex, (_In_ DWORD Index, _Out_ IMFMediaBuffer** Buffer), (Index, Buffer))
    EV_FORWARD(ConvertToContiguousBuffer, (_Out_ IMFMediaBuffer** Buffer), (Buffer))
    EV_FORWARD(AddBuffer, (_In_ IMFMediaBuffer* Buffer), (Buffer))
    EV_FORWARD(RemoveBufferByIndex, (_In_ DWORD Index), (Index))
    EV_FORWARD(RemoveAllBuffers, (VOID), ())
    EV_FORWARD(GetTotalLength, (_Out_ DWORD* Length), (Length))
    EV_FORWARD(CopyToBuffer, (_In_ IMFMediaBuffer* Buffer), (Buffer))

    /* IMFDesiredSample */
    HRESULT STDMETHODCALLTYPE GetDesiredSampleTimeAndDuration(_Out_ LONGLONG* Time, _Out_ LONGLONG* Duration) override;
    void STDMETHODCALLTYPE SetDesiredSampleTimeAndDuration(_In_ LONGLONG Time, _In_ LONGLONG Duration) override;
    void STDMETHODCALLTYPE Clear(VOID) override;

    /* IMFTrackedSample */
    HRESULT STDMETHODCALLTYPE SetAllocator(_In_ IMFAsyncCallback* Callback, _In_opt_ IUnknown* State) override;

private:
    RxComPtr<IMFSample> Inner;
    CRITICAL_SECTION Lock;
    LONG RefCount = 1;
    BOOLEAN HasDesired = FALSE;
    LONGLONG DesiredTime = 0;
    LONGLONG DesiredDuration = 0;
    RxComPtr<IMFAsyncCallback> Tracker;
    RxComPtr<IUnknown> TrackerState;
};

/* The last release hands a tracked sample back to its allocator instead of freeing it */
ULONG
STDMETHODCALLTYPE
EvVideoSample::Release(VOID)
{
    RxComPtr<IMFAsyncCallback> Callback;
    RxComPtr<IUnknown> State;
    RxComPtr<IMFAsyncResult> Result;
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count != 0)
        return Count;

    EnterCriticalSection(&Lock);
    Callback = Tracker;
    State = TrackerState;
    Tracker.Reset();
    TrackerState.Reset();
    LeaveCriticalSection(&Lock);

    if (Callback.Get() != nullptr)
    {
        RefCount = 1;
        if (SUCCEEDED(MFCreateAsyncResult(static_cast<IMFSample*>(this), Callback.Get(), State.Get(), Result.Put())))
        {
            Release();
            MFInvokeCallback(Result.Get());
            return 0;
        }
        RefCount = 0;
    }
    delete this;
    return 0;
}

HRESULT
STDMETHODCALLTYPE
EvVideoSample::GetDesiredSampleTimeAndDuration(
    _Out_ LONGLONG* Time,
    _Out_ LONGLONG* Duration)
{
    HRESULT hr = S_OK;

    if (Time == nullptr || Duration == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (HasDesired)
    {
        *Time = DesiredTime;
        *Duration = DesiredDuration;
    }
    else
    {
        hr = MF_E_NOT_AVAILABLE;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

void
STDMETHODCALLTYPE
EvVideoSample::SetDesiredSampleTimeAndDuration(
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration)
{
    EnterCriticalSection(&Lock);
    HasDesired = TRUE;
    DesiredTime = Time;
    DesiredDuration = Duration;
    LeaveCriticalSection(&Lock);
}

void
STDMETHODCALLTYPE
EvVideoSample::Clear(VOID)
{
    EnterCriticalSection(&Lock);
    HasDesired = FALSE;
    LeaveCriticalSection(&Lock);
}

HRESULT
STDMETHODCALLTYPE
EvVideoSample::SetAllocator(
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    HRESULT hr = S_OK;

    if (Callback == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    if (Tracker.Get() != nullptr)
    {
        hr = MF_E_NOTACCEPTING;
    }
    else
    {
        Tracker = Callback;
        TrackerState = State;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
EvCreateVideoSample(
    _In_opt_ IUnknown* Surface,
    _Outptr_ IMFSample** Sample)
{
    RxComPtr<IMFSample> Inner;
    RxComPtr<IMFMediaBuffer> Buffer;
    EvVideoSample* Created;
    HRESULT hr;

    *Sample = nullptr;
    hr = MFCreateSample(Inner.Put());
    if (SUCCEEDED(hr) && Surface != nullptr)
    {
        hr = MFCreateDXSurfaceBuffer(__uuidof(IDirect3DSurface9), Surface, FALSE, Buffer.Put());
        if (SUCCEEDED(hr))
            hr = Inner->AddBuffer(Buffer.Get());
    }
    if (FAILED(hr))
        return hr;
    Created = new (std::nothrow) EvVideoSample(Inner.Get());
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    *Sample = Created;
    return S_OK;
}

class EvSampleAllocator;

/* Receives the samples the allocator lent out as their last reference goes away */
class EvReturnCallback final : public IMFAsyncCallback
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    HRESULT STDMETHODCALLTYPE GetParameters(_Out_ DWORD* Flags, _Out_ DWORD* Queue) override;
    HRESULT STDMETHODCALLTYPE Invoke(_In_ IMFAsyncResult* Result) override;

    EvSampleAllocator* Owner = nullptr;
};

class EvSampleAllocator final : public IMFVideoSampleAllocatorEx,
                                public IMFVideoSampleAllocatorCallback
{
public:
    EvSampleAllocator()
    {
        InitializeCriticalSection(&Lock);
        Returner.Owner = this;
        EvModuleLock();
    }

    ~EvSampleAllocator()
    {
        Free.clear();
        DeleteCriticalSection(&Lock);
        EvModuleUnlock();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    HRESULT STDMETHODCALLTYPE SetDirectXManager(_In_opt_ IUnknown* Manager) override;
    HRESULT STDMETHODCALLTYPE UninitializeSampleAllocator(VOID) override;
    HRESULT STDMETHODCALLTYPE InitializeSampleAllocator(_In_ DWORD Count, _In_ IMFMediaType* Type) override;
    HRESULT STDMETHODCALLTYPE AllocateSample(_Outptr_ IMFSample** Sample) override;
    HRESULT STDMETHODCALLTYPE InitializeSampleAllocatorEx(_In_ DWORD Initial, _In_ DWORD Maximum,
                                                          _In_opt_ IMFAttributes* Attributes, _In_ IMFMediaType* Type) override;

    HRESULT STDMETHODCALLTYPE SetCallback(_In_opt_ IMFVideoSampleAllocatorNotify* Notify) override;
    HRESULT STDMETHODCALLTYPE GetFreeSampleCount(_Out_ LONG* Count) override;

    VOID
    TakeBack(
        _In_ IMFSample* Sample);

private:
    LONG RefCount = 1;
    CRITICAL_SECTION Lock;
    RxComPtr<IDirect3DDeviceManager9> Manager;
    RxComPtr<IMFVideoSampleAllocatorNotify> Notify;
    std::vector<RxComPtr<IMFSample>> Free;
    EvReturnCallback Returner;
    ULONG Generation = 0;
    LONG Outstanding = 0;
    BOOLEAN Initialized = FALSE;
};

HRESULT
STDMETHODCALLTYPE
EvReturnCallback::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == IID_IUnknown || Riid == __uuidof(IMFAsyncCallback))
    {
        *Object = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

ULONG
STDMETHODCALLTYPE
EvReturnCallback::AddRef(VOID)
{
    return Owner->AddRef();
}

ULONG
STDMETHODCALLTYPE
EvReturnCallback::Release(VOID)
{
    return Owner->Release();
}

HRESULT
STDMETHODCALLTYPE
EvReturnCallback::GetParameters(
    _Out_ DWORD* Flags,
    _Out_ DWORD* Queue)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
EvReturnCallback::Invoke(
    _In_ IMFAsyncResult* Result)
{
    RxComPtr<IUnknown> Object;
    RxComPtr<IMFSample> Sample;

    if (SUCCEEDED(Result->GetObject(Object.Put())) && SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(Sample.Put()))))
        Owner->TakeBack(Sample.Get());
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
EvSampleAllocator::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

ULONG
STDMETHODCALLTYPE
EvSampleAllocator::Release(VOID)
{
    ULONG Count = InterlockedDecrement(&RefCount);

    if (Count == 0)
        delete this;
    return Count;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == IID_IUnknown || Riid == __uuidof(IMFVideoSampleAllocator) || Riid == __uuidof(IMFVideoSampleAllocatorEx))
        *Object = static_cast<IMFVideoSampleAllocatorEx*>(this);
    else if (Riid == __uuidof(IMFVideoSampleAllocatorCallback))
        *Object = static_cast<IMFVideoSampleAllocatorCallback*>(this);
    else
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::SetDirectXManager(
    _In_opt_ IUnknown* NewManager)
{
    RxComPtr<IDirect3DDeviceManager9> Direct3D;
    HRESULT hr;

    if (NewManager != nullptr)
    {
        hr = NewManager->QueryInterface(IID_PPV_ARGS(Direct3D.Put()));
        if (FAILED(hr))
            return hr;
    }
    EnterCriticalSection(&Lock);
    Manager = Direct3D;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::UninitializeSampleAllocator(VOID)
{
    std::vector<RxComPtr<IMFSample>> Dropped;

    EnterCriticalSection(&Lock);
    Dropped.swap(Free);
    Generation++;
    Outstanding = 0;
    Initialized = FALSE;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::InitializeSampleAllocator(
    _In_ DWORD Count,
    _In_ IMFMediaType* Type)
{
    return InitializeSampleAllocatorEx(Count, Count, nullptr, Type);
}

/* Allocates the surfaces up front as video processor render targets, the way the mixer writes them */
HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::InitializeSampleAllocatorEx(
    _In_ DWORD Initial,
    _In_ DWORD Maximum,
    _In_opt_ IMFAttributes* Attributes,
    _In_ IMFMediaType* Type)
{
    RxComPtr<IDirectXVideoAccelerationService> Service;
    std::vector<IDirect3DSurface9*> Surfaces;
    std::vector<RxComPtr<IMFSample>> Created;
    HANDLE Handle = nullptr;
    GUID Subtype = GUID_NULL;
    UINT32 Width = 0;
    UINT32 Height = 0;
    DWORD Index;
    HRESULT hr;

    if (Type == nullptr)
        return E_POINTER;
    if (Initial == 0 || Maximum < Initial)
        return E_INVALIDARG;

    EnterCriticalSection(&Lock);
    if (Manager.Get() == nullptr)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_NOT_INITIALIZED;
    }
    hr = Type->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (SUCCEEDED(hr))
        hr = MFGetAttributeSize(Type, MF_MT_FRAME_SIZE, &Width, &Height);
    if (SUCCEEDED(hr))
        hr = Manager->OpenDeviceHandle(&Handle);
    if (SUCCEEDED(hr))
        hr = Manager->GetVideoService(Handle, IID_PPV_ARGS(Service.Put()));
    if (Handle != nullptr)
        Manager->CloseDeviceHandle(Handle);
    if (SUCCEEDED(hr))
    {
        Surfaces.resize(Initial);
        hr = Service->CreateSurface(Width, Height, Initial - 1, static_cast<D3DFORMAT>(Subtype.Data1), D3DPOOL_DEFAULT, 0,
                                    DXVA2_VideoProcessorRenderTarget, Surfaces.data(), nullptr);
    }
    for (Index = 0; SUCCEEDED(hr) && Index < Initial; Index++)
    {
        RxComPtr<IMFSample> Sample;

        hr = EvCreateVideoSample(Surfaces[Index], Sample.Put());
        if (SUCCEEDED(hr))
            Created.push_back(Sample);
    }
    for (IDirect3DSurface9* Surface : Surfaces)
    {
        if (Surface != nullptr)
            Surface->Release();
    }
    if (SUCCEEDED(hr))
    {
        Free.swap(Created);
        Generation++;
        Outstanding = 0;
        Initialized = TRUE;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::AllocateSample(
    _Outptr_ IMFSample** Sample)
{
    RxComPtr<IMFTrackedSample> Tracked;
    RxComPtr<IMFSample> Taken;
    HRESULT hr;

    if (Sample == nullptr)
        return E_POINTER;
    *Sample = nullptr;

    EnterCriticalSection(&Lock);
    if (!Initialized)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_NOT_INITIALIZED;
    }
    if (Free.empty())
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SAMPLEALLOCATOR_EMPTY;
    }
    Taken = Free.back();
    Free.pop_back();
    Outstanding++;
    LeaveCriticalSection(&Lock);

    /* The generation rides along so samples from before a reinitialization are dropped when they return */
    Taken->SetUINT32(EvSampleGeneration, Generation);
    hr = Taken->QueryInterface(IID_PPV_ARGS(Tracked.Put()));
    if (SUCCEEDED(hr))
        hr = Tracked->SetAllocator(&Returner, nullptr);
    if (FAILED(hr))
    {
        TakeBack(Taken.Get());
        return hr;
    }
    *Sample = Taken.Copy();
    return S_OK;
}

VOID
EvSampleAllocator::TakeBack(
    _In_ IMFSample* Sample)
{
    RxComPtr<IMFVideoSampleAllocatorNotify> Listener;
    UINT32 Tag = MAXUINT32;

    Sample->GetUINT32(EvSampleGeneration, &Tag);
    EnterCriticalSection(&Lock);
    if (Initialized && Tag == Generation)
    {
        Free.push_back(Sample);
        Outstanding--;
        Listener = Notify;
    }
    LeaveCriticalSection(&Lock);
    if (Listener.Get() != nullptr)
        Listener->NotifyRelease();
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::SetCallback(
    _In_opt_ IMFVideoSampleAllocatorNotify* NewNotify)
{
    EnterCriticalSection(&Lock);
    Notify = NewNotify;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
EvSampleAllocator::GetFreeSampleCount(
    _Out_ LONG* Count)
{
    if (Count == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *Count = static_cast<LONG>(Free.size());
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
EvCreateSampleAllocator(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    EvSampleAllocator* Created = new (std::nothrow) EvSampleAllocator();
    HRESULT hr;

    if (Created == nullptr)
        return E_OUTOFMEMORY;
    hr = Created->QueryInterface(Riid, Object);
    Created->Release();
    return hr;
}
