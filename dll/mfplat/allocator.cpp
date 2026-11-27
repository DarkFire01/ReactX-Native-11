/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Video sample allocator over system memory or Direct3D 11 textures
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <vector>

class MpSampleAllocator final : public IMFVideoSampleAllocatorEx, public IMFVideoSampleAllocatorCallback,
                                public IMFAsyncCallback
{
public:
    MpSampleAllocator() : RefCount(1), Initialized(FALSE), MaxSamples(0), Width(0), Height(0), FourCC(0),
                          BottomUp(FALSE), DeviceHandle(nullptr), Usage(D3D11_USAGE_DEFAULT), BindFlags(0),
                          MiscFlags(0), CpuAccess(0)
    {
        InitializeCriticalSection(&Section);
    }

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override;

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

    /* IMFVideoSampleAllocator */
    STDMETHODIMP
    SetDirectXManager(
        _In_opt_ IUnknown* pManager) override;

    STDMETHODIMP
    UninitializeSampleAllocator(VOID) override;

    STDMETHODIMP
    InitializeSampleAllocator(
        _In_ DWORD cRequestedFrames,
        _In_ IMFMediaType* pMediaType) override
    {
        return InitializeSampleAllocatorEx(cRequestedFrames, cRequestedFrames, nullptr, pMediaType);
    }

    STDMETHODIMP
    AllocateSample(
        _Outptr_ IMFSample** ppSample) override;

    /* IMFVideoSampleAllocatorEx */
    STDMETHODIMP
    InitializeSampleAllocatorEx(
        _In_ DWORD cInitialSamples,
        _In_ DWORD cMaximumSamples,
        _In_opt_ IMFAttributes* pAttributes,
        _In_ IMFMediaType* pMediaType) override;

    /* IMFVideoSampleAllocatorCallback */
    STDMETHODIMP
    SetCallback(
        _In_opt_ IMFVideoSampleAllocatorNotify* pNotify) override
    {
        MpLock Guard(&Section);

        Notify = pNotify;
        return S_OK;
    }

    STDMETHODIMP
    GetFreeSampleCount(
        _Out_ LONG* plSamples) override
    {
        MpLock Guard(&Section);

        if (plSamples == nullptr)
            return E_POINTER;

        *plSamples = static_cast<LONG>(Free.size());
        return S_OK;
    }

    /* IMFAsyncCallback, how tracked samples come back */
    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* pdwFlags,
        _Out_ DWORD* pdwQueue) override
    {
        UNREFERENCED_PARAMETER(pdwFlags);
        UNREFERENCED_PARAMETER(pdwQueue);

        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* pAsyncResult) override;

private:
    ~MpSampleAllocator()
    {
        Discard();
        CloseDevice();
        DeleteCriticalSection(&Section);
    }

    VOID
    Discard(VOID)
    {
        for (IMFSample* Each : Free)
            Each->Release();
        Free.clear();
        Outstanding.clear();
    }

    VOID
    CloseDevice(VOID)
    {
        if (Manager.Get() != nullptr && DeviceHandle != nullptr)
            Manager->CloseDeviceHandle(DeviceHandle);
        DeviceHandle = nullptr;
        Manager.Reset();
    }

    HRESULT
    CreateBuffer(
        _Outptr_ IMFMediaBuffer** Buffer);

    HRESULT
    CreateSample(
        _Outptr_ IMFSample** Sample);

    LONG RefCount;
    CRITICAL_SECTION Section;
    BOOLEAN Initialized;
    DWORD MaxSamples;
    std::vector<IMFSample*> Free;
    std::vector<IMFSample*> Outstanding;
    RxComPtr<IMFVideoSampleAllocatorNotify> Notify;
    RxComPtr<IMFMediaType> Type;
    UINT32 Width;
    UINT32 Height;
    DWORD FourCC;
    BOOL BottomUp;
    RxComPtr<IMFDXGIDeviceManager> Manager;
    HANDLE DeviceHandle;
    D3D11_USAGE Usage;
    UINT BindFlags;
    UINT MiscFlags;
    UINT CpuAccess;
};

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IMFVideoSampleAllocator)) ||
        IsEqualIID(riid, __uuidof(IMFVideoSampleAllocatorEx)))
    {
        *ppvObject = static_cast<IMFVideoSampleAllocatorEx*>(this);
    }
    else if (IsEqualIID(riid, __uuidof(IMFVideoSampleAllocatorCallback)))
    {
        *ppvObject = static_cast<IMFVideoSampleAllocatorCallback*>(this);
    }
    else
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::SetDirectXManager(
    _In_opt_ IUnknown* pManager)
{
    MpLock Guard(&Section);
    IMFDXGIDeviceManager* NewManager = nullptr;
    HRESULT hr;

    if (pManager != nullptr)
    {
        hr = pManager->QueryInterface(IID_PPV_ARGS(&NewManager));
        if (FAILED(hr))
            return hr;
    }

    /* A different device makes the samples so far unusable */
    Discard();
    Initialized = FALSE;
    CloseDevice();
    Manager.Attach(NewManager);
    if (NewManager != nullptr)
    {
        hr = NewManager->OpenDeviceHandle(&DeviceHandle);
        if (FAILED(hr))
        {
            DeviceHandle = nullptr;
            Manager.Reset();
            return hr;
        }
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::UninitializeSampleAllocator(VOID)
{
    MpLock Guard(&Section);

    Discard();
    Initialized = FALSE;
    return S_OK;
}

HRESULT
MpSampleAllocator::CreateBuffer(
    _Outptr_ IMFMediaBuffer** Buffer)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    ID3D11Texture2D* Texture;
    ID3D11Device* Device;
    HRESULT hr;

    if (Manager.Get() == nullptr)
        return MpCreate2DMemoryBuffer(Width, Height, FourCC, BottomUp, Buffer);

    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = MFMapDX9FormatToDXGIFormat(FourCC);
    Desc.SampleDesc.Count = 1;
    Desc.Usage = Usage;
    Desc.BindFlags = BindFlags;
    Desc.CPUAccessFlags = CpuAccess;
    Desc.MiscFlags = MiscFlags;
    if (Desc.Format == DXGI_FORMAT_UNKNOWN)
        return MF_E_INVALIDMEDIATYPE;

    hr = Manager->LockDevice(DeviceHandle, IID_PPV_ARGS(&Device), TRUE);
    if (FAILED(hr))
        return hr;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Texture);
    Manager->UnlockDevice(DeviceHandle, FALSE);
    Device->Release();
    if (FAILED(hr))
        return hr;

    hr = MpCreateDXGISurfaceBuffer(Texture, 0, FALSE, Buffer);
    Texture->Release();
    return hr;
}

HRESULT
MpSampleAllocator::CreateSample(
    _Outptr_ IMFSample** Sample)
{
    IMFTrackedSample* Tracked;
    IMFMediaBuffer* Buffer;
    HRESULT hr;

    hr = CreateBuffer(&Buffer);
    if (FAILED(hr))
        return hr;

    hr = MFCreateTrackedSample(&Tracked);
    if (SUCCEEDED(hr))
    {
        hr = Tracked->QueryInterface(IID_PPV_ARGS(Sample));
        Tracked->Release();
    }
    if (SUCCEEDED(hr))
    {
        hr = (*Sample)->AddBuffer(Buffer);
        if (FAILED(hr))
            (*Sample)->Release();
    }
    Buffer->Release();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::InitializeSampleAllocatorEx(
    _In_ DWORD cInitialSamples,
    _In_ DWORD cMaximumSamples,
    _In_opt_ IMFAttributes* pAttributes,
    _In_ IMFMediaType* pMediaType)
{
    MpLock Guard(&Section);
    UINT32 NewWidth;
    UINT32 NewHeight;
    INT32 Stride;
    GUID Subtype;
    BOOL Same = FALSE;
    DWORD Flags;
    IMFSample* Sample;
    UINT32 Value;
    DWORD Index;
    HRESULT hr;

    if (pMediaType == nullptr)
        return E_POINTER;
    if (cInitialSamples > cMaximumSamples)
        return E_INVALIDARG;

    hr = MFGetAttributeSize(pMediaType, MF_MT_FRAME_SIZE, &NewWidth, &NewHeight);
    if (FAILED(hr))
        return hr;
    hr = pMediaType->GetGUID(MF_MT_SUBTYPE, &Subtype);
    if (FAILED(hr))
        return hr;

    /* The texture settings come from the attributes only when the type changes */
    if (Type.Get() != nullptr && pMediaType->IsEqual(Type.Get(), &Flags) == S_OK)
        Same = TRUE;
    if (!Same)
    {
        Usage = D3D11_USAGE_DEFAULT;
        BindFlags = 0;
        MiscFlags = 0;
        CpuAccess = 0;
        if (pAttributes != nullptr)
        {
            if (SUCCEEDED(pAttributes->GetUINT32(MF_SA_D3D11_USAGE, &Value)))
                Usage = static_cast<D3D11_USAGE>(Value);
            if (SUCCEEDED(pAttributes->GetUINT32(MF_SA_D3D11_BINDFLAGS, &Value)))
                BindFlags = Value;
            if (SUCCEEDED(pAttributes->GetUINT32(MF_SA_D3D11_SHARED, &Value)) && Value != 0)
                MiscFlags |= D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            if (SUCCEEDED(pAttributes->GetUINT32(MF_SA_D3D11_SHARED_WITHOUT_MUTEX, &Value)) && Value != 0)
                MiscFlags |= D3D11_RESOURCE_MISC_SHARED;
        }
        if (Usage == D3D11_USAGE_STAGING)
        {
            BindFlags = 0;
            CpuAccess = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
        }
        else if (Usage == D3D11_USAGE_DYNAMIC)
        {
            CpuAccess = D3D11_CPU_ACCESS_WRITE;
        }
    }

    Type.Reset();
    hr = MFCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = pMediaType->CopyAllItems(Type.Get());
    if (FAILED(hr))
        return hr;

    Width = NewWidth;
    Height = NewHeight;
    FourCC = Subtype.Data1;
    BottomUp = SUCCEEDED(pMediaType->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32*>(&Stride))) && Stride < 0;

    /* Free samples are rebuilt; ones still out count toward the maximum and still come back */
    for (IMFSample* Each : Free)
        Each->Release();
    Free.clear();
    if (cInitialSamples == 0)
        cInitialSamples = 1;
    MaxSamples = cMaximumSamples > cInitialSamples ? cMaximumSamples : cInitialSamples;
    for (Index = 0; Index < cInitialSamples; Index++)
    {
        hr = CreateSample(&Sample);
        if (FAILED(hr))
        {
            Discard();
            Initialized = FALSE;
            return hr;
        }
        Free.push_back(Sample);
    }

    Initialized = TRUE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::AllocateSample(
    _Outptr_ IMFSample** ppSample)
{
    IMFTrackedSample* Tracked;
    IMFSample* Sample;
    HRESULT hr;

    if (ppSample == nullptr)
        return E_POINTER;

    {
        MpLock Guard(&Section);

        if (!Initialized)
            return MF_E_NOT_INITIALIZED;

        if (!Free.empty())
        {
            Sample = Free.back();
            Free.pop_back();
        }
        else
        {
            if (Outstanding.size() >= MaxSamples)
                return MF_E_SAMPLEALLOCATOR_EMPTY;
            hr = CreateSample(&Sample);
            if (FAILED(hr))
                return hr;
        }

        hr = Sample->QueryInterface(IID_PPV_ARGS(&Tracked));
        if (SUCCEEDED(hr))
        {
            hr = Tracked->SetAllocator(static_cast<IMFAsyncCallback*>(this), nullptr);
            Tracked->Release();
        }
        if (FAILED(hr))
        {
            Sample->Release();
            return hr;
        }
        Outstanding.push_back(Sample);
    }

    *ppSample = Sample;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpSampleAllocator::Invoke(
    _In_ IMFAsyncResult* pAsyncResult)
{
    RxComPtr<IMFVideoSampleAllocatorNotify> Listener;
    IUnknown* Object;
    IMFSample* Sample;
    BOOLEAN Kept = FALSE;
    SIZE_T Index;

    if (FAILED(pAsyncResult->GetObject(&Object)))
        return S_OK;
    if (FAILED(Object->QueryInterface(IID_PPV_ARGS(&Sample))))
    {
        Object->Release();
        return S_OK;
    }
    Object->Release();

    {
        MpLock Guard(&Section);

        /* Samples still out when the allocator was emptied are not taken back */
        for (Index = 0; Index < Outstanding.size(); Index++)
        {
            if (Outstanding[Index] != Sample)
                continue;
            Outstanding.erase(Outstanding.begin() + Index);
            Free.push_back(Sample);
            Kept = TRUE;
            Listener = Notify.Get();
            break;
        }
    }

    if (!Kept)
        Sample->Release();
    else if (Listener.Get() != nullptr)
        Listener->NotifyRelease();
    return S_OK;
}

STDAPI
MFCreateVideoSampleAllocatorEx(
    _In_ REFIID riid,
    _Outptr_ void** ppSampleAllocator)
{
    MpSampleAllocator* Allocator;
    HRESULT hr;

    if (ppSampleAllocator == nullptr)
        return E_POINTER;
    *ppSampleAllocator = nullptr;

    Allocator = new (std::nothrow) MpSampleAllocator;
    if (Allocator == nullptr)
        return E_OUTOFMEMORY;

    hr = Allocator->QueryInterface(riid, ppSampleAllocator);
    Allocator->Release();
    return hr == E_NOINTERFACE ? E_INVALIDARG : hr;
}
