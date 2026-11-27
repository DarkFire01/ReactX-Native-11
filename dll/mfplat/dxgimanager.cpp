/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The DXGI device manager that shares one Direct3D device between components
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <d3d12.h>
#include <d3d11on12.h>

/* Answered only by managers from this module, to reach their device mode */
static const GUID MpManagerIdentity =
    { 0x96b863f3, 0x56b6, 0x4396, { 0x85, 0x05, 0x4f, 0x51, 0x2a, 0x5f, 0xa6, 0x75 } };

/* One open device handle */
typedef struct _MP_DEVICE_HANDLE
{
    BOOLEAN Used;
    BOOLEAN Locked;
    ULONG Generation;
} MP_DEVICE_HANDLE;

class MpDXGIDeviceManager final : public IMFDXGIDeviceManager, public IAgileObject
{
public:
    MpDXGIDeviceManager() : RefCount(1), Token(0), Device(nullptr), Mode(MF_DXGI_DEVICE_MANAGER_MODE_INVALID),
                            Generation(0), Handles(nullptr), HandleCount(0), Owner(0), OwnerLocks(0)
    {
        InitializeCriticalSection(&Section);
        InitializeConditionVariable(&Released);
    }

    HRESULT
    Initialize(VOID)
    {
        LARGE_INTEGER Counter;

        /* The token only has to be hard to guess and never zero */
        QueryPerformanceCounter(&Counter);
        Token = static_cast<UINT>(Counter.LowPart ^ (reinterpret_cast<ULONG_PTR>(this) >> 4) ^ GetCurrentThreadId());
        if (Token == 0)
            Token = 1;
        return CoCreateFreeThreadedMarshaler(static_cast<IMFDXGIDeviceManager*>(this), Marshaler.Put());
    }

    UINT
    GetToken(VOID) const
    {
        return Token;
    }

    HRESULT
    GetMode(
        _Out_ MF_DXGI_DEVICE_MANAGER_MODE* Result)
    {
        MpLock Guard(&Section);

        if (Device == nullptr)
            return MF_E_DXGI_DEVICE_NOT_INITIALIZED;
        *Result = Mode;
        return S_OK;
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

    /* IMFDXGIDeviceManager */
    STDMETHODIMP
    CloseDeviceHandle(
        _In_ HANDLE hDevice) override;

    STDMETHODIMP
    GetVideoService(
        _In_ HANDLE hDevice,
        _In_ REFIID riid,
        _Outptr_ void** ppService) override;

    STDMETHODIMP
    LockDevice(
        _In_ HANDLE hDevice,
        _In_ REFIID riid,
        _Outptr_ void** ppUnkDevice,
        _In_ BOOL fBlock) override;

    STDMETHODIMP
    OpenDeviceHandle(
        _Out_ HANDLE* phDevice) override;

    STDMETHODIMP
    ResetDevice(
        _In_ IUnknown* pUnkDevice,
        _In_ UINT resetToken) override;

    STDMETHODIMP
    TestDevice(
        _In_ HANDLE hDevice) override;

    STDMETHODIMP
    UnlockDevice(
        _In_ HANDLE hDevice,
        _In_ BOOL fSaveState) override;

private:
    ~MpDXGIDeviceManager()
    {
        if (Device != nullptr)
            Device->Release();
        CoTaskMemFree(Handles);
        DeleteCriticalSection(&Section);
    }

    /* The entry of a handle, or nullptr when the handle is not open */
    MP_DEVICE_HANDLE*
    Lookup(
        _In_ HANDLE Handle)
    {
        ULONG_PTR Index = reinterpret_cast<ULONG_PTR>(Handle);

        if (Index == 0 || Index > HandleCount || !Handles[Index - 1].Used)
            return nullptr;
        return &Handles[Index - 1];
    }

    /* Checks a handle and gives the entry for it, the caller holding the lock */
    HRESULT
    Validate(
        _In_ HANDLE Handle,
        _Outptr_ MP_DEVICE_HANDLE** Entry)
    {
        *Entry = Lookup(Handle);
        if (*Entry == nullptr)
            return E_HANDLE;
        if ((*Entry)->Generation != Generation)
            return MF_E_DXGI_NEW_VIDEO_DEVICE;
        return S_OK;
    }

    HRESULT
    QueryDevice(
        _In_ REFIID riid,
        _Outptr_ void** Object);

    LONG RefCount;
    UINT Token;
    IUnknown* Device;
    RxComPtr<ID3D11Device> Device11On12;
    MF_DXGI_DEVICE_MANAGER_MODE Mode;
    ULONG Generation;
    MP_DEVICE_HANDLE* Handles;
    ULONG HandleCount;
    DWORD Owner;
    ULONG OwnerLocks;
    CRITICAL_SECTION Section;
    CONDITION_VARIABLE Released;
    RxComPtr<IUnknown> Marshaler;
};

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFDXGIDeviceManager))
        *ppvObject = static_cast<IMFDXGIDeviceManager*>(this);
    else if (IsEqualIID(riid, __uuidof(IAgileObject)))
        *ppvObject = static_cast<IAgileObject*>(this);
    else if (IsEqualIID(riid, MpManagerIdentity))
        *ppvObject = this;
    else if (IsEqualIID(riid, IID_IMarshal))
        return Marshaler->QueryInterface(riid, ppvObject);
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
MpDXGIDeviceManager::OpenDeviceHandle(
    _Out_ HANDLE* phDevice)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Grown;
    ULONG Index;

    if (Device == nullptr)
        return MF_E_DXGI_DEVICE_NOT_INITIALIZED;

    for (Index = 0; Index < HandleCount; Index++)
    {
        if (!Handles[Index].Used)
            break;
    }

    if (Index == HandleCount)
    {
        Grown = static_cast<MP_DEVICE_HANDLE*>(CoTaskMemRealloc(Handles, (HandleCount + 8) * sizeof(*Handles)));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        ZeroMemory(Grown + HandleCount, 8 * sizeof(*Grown));
        Handles = Grown;
        HandleCount += 8;
    }

    Handles[Index].Used = TRUE;
    Handles[Index].Locked = FALSE;
    Handles[Index].Generation = Generation;
    *phDevice = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(Index) + 1);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::CloseDeviceHandle(
    _In_ HANDLE hDevice)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Entry = Lookup(hDevice);

    if (Entry == nullptr)
        return E_HANDLE;

    /* Closing a handle that holds the lock gives the lock up */
    if (Entry->Locked && --OwnerLocks == 0)
    {
        Owner = 0;
        WakeAllConditionVariable(&Released);
    }
    Entry->Used = FALSE;
    Entry->Locked = FALSE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::TestDevice(
    _In_ HANDLE hDevice)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Entry;

    return Validate(hDevice, &Entry);
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::GetVideoService(
    _In_ HANDLE hDevice,
    _In_ REFIID riid,
    _Outptr_ void** ppService)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Entry;
    HRESULT hr;

    if (ppService == nullptr)
        return E_POINTER;
    *ppService = nullptr;

    hr = Validate(hDevice, &Entry);
    if (FAILED(hr))
        return hr;
    return QueryDevice(riid, ppService);
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::LockDevice(
    _In_ HANDLE hDevice,
    _In_ REFIID riid,
    _Outptr_ void** ppUnkDevice,
    _In_ BOOL fBlock)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Entry;
    DWORD Self = GetCurrentThreadId();
    HRESULT hr;

    if (ppUnkDevice == nullptr)
        return E_POINTER;
    *ppUnkDevice = nullptr;

    for (;;)
    {
        hr = Validate(hDevice, &Entry);
        if (FAILED(hr))
            return hr;

        /* The owning thread may lock again through any handle */
        if (Owner == 0 || Owner == Self)
            break;
        if (!fBlock)
            return MF_E_DXGI_VIDEO_DEVICE_LOCKED;
        SleepConditionVariableCS(&Released, &Section, INFINITE);
    }

    hr = QueryDevice(riid, ppUnkDevice);
    if (FAILED(hr))
        return hr;

    /* Each lock counts, though a handle unlocks only once as Windows does */
    Entry->Locked = TRUE;
    Owner = Self;
    OwnerLocks++;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::UnlockDevice(
    _In_ HANDLE hDevice,
    _In_ BOOL fSaveState)
{
    MpLock Guard(&Section);
    MP_DEVICE_HANDLE* Entry = Lookup(hDevice);

    UNREFERENCED_PARAMETER(fSaveState);

    if (Entry == nullptr)
        return E_HANDLE;
    if (!Entry->Locked)
        return E_INVALIDARG;

    Entry->Locked = FALSE;
    if (--OwnerLocks == 0)
    {
        Owner = 0;
        WakeAllConditionVariable(&Released);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpDXGIDeviceManager::ResetDevice(
    _In_ IUnknown* pUnkDevice,
    _In_ UINT resetToken)
{
    MF_DXGI_DEVICE_MANAGER_MODE NewMode;
    IUnknown* NewDevice;
    HRESULT hr;

    if (pUnkDevice == nullptr || resetToken != Token)
        return E_INVALIDARG;

    /* Direct3D 11 first, then Direct3D 12 */
    hr = pUnkDevice->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&NewDevice));
    NewMode = MF_DXGI_DEVICE_MANAGER_MODE_D3D11;
    if (FAILED(hr))
    {
        hr = pUnkDevice->QueryInterface(__uuidof(ID3D12Device), reinterpret_cast<void**>(&NewDevice));
        NewMode = MF_DXGI_DEVICE_MANAGER_MODE_D3D12;
    }
    if (FAILED(hr))
        return hr;

    {
        MpLock Guard(&Section);

        if (Device != nullptr)
            Device->Release();
        Device = NewDevice;
        Mode = NewMode;
        Device11On12.Reset();
        Generation++;
    }
    return S_OK;
}

/* An interface of the device, where a Direct3D 12 device answers for Direct3D 11 through 11on12 */
HRESULT
MpDXGIDeviceManager::QueryDevice(
    _In_ REFIID riid,
    _Outptr_ void** Object)
{
    PFN_D3D11ON12_CREATE_DEVICE Create;
    D3D12_COMMAND_QUEUE_DESC QueueDesc = {};
    ID3D12CommandQueue* Queue;
    ID3D12Device* Device12;
    HMODULE D3D11;
    HRESULT hr;

    hr = Device->QueryInterface(riid, Object);
    if (hr != E_NOINTERFACE || Mode != MF_DXGI_DEVICE_MANAGER_MODE_D3D12)
        return hr;

    if (Device11On12.Get() == nullptr)
    {
        D3D11 = LoadLibraryW(L"d3d11.dll");
        Create = D3D11 != nullptr ?
                 reinterpret_cast<PFN_D3D11ON12_CREATE_DEVICE>(GetProcAddress(D3D11, "D3D11On12CreateDevice")) :
                 nullptr;
        if (Create == nullptr)
            return E_NOINTERFACE;

        hr = Device->QueryInterface(IID_PPV_ARGS(&Device12));
        if (FAILED(hr))
            return E_NOINTERFACE;

        QueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        hr = Device12->CreateCommandQueue(&QueueDesc, IID_PPV_ARGS(&Queue));
        if (SUCCEEDED(hr))
        {
            hr = Create(Device12, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                        reinterpret_cast<IUnknown* const*>(&Queue), 1, 0, Device11On12.Put(), nullptr, nullptr);
            Queue->Release();
        }
        Device12->Release();
        if (FAILED(hr))
            return E_NOINTERFACE;
    }
    return Device11On12->QueryInterface(riid, Object);
}

HRESULT
MpCreateDXGIDeviceManager(
    _Out_opt_ UINT* Token,
    _Outptr_ MpDXGIDeviceManager** Manager)
{
    MpDXGIDeviceManager* Created;
    HRESULT hr;

    Created = new (std::nothrow) MpDXGIDeviceManager;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    if (Token != nullptr)
        *Token = Created->GetToken();
    *Manager = Created;
    return S_OK;
}

STDAPI
MFCreateDXGIDeviceManager(
    _Out_ UINT* resetToken,
    _Outptr_ IMFDXGIDeviceManager** ppDeviceManager)
{
    MpDXGIDeviceManager* Manager;
    HRESULT hr;

    if (ppDeviceManager == nullptr)
        return E_POINTER;

    hr = MpCreateDXGIDeviceManager(resetToken, &Manager);
    if (FAILED(hr))
        return hr;

    *ppDeviceManager = Manager;
    return S_OK;
}

STDAPI
MFGetDXGIDeviceManageMode(
    _In_ IUnknown* pDeviceManager,
    _Out_ MF_DXGI_DEVICE_MANAGER_MODE* mode)
{
    MpDXGIDeviceManager* Manager;
    HRESULT hr;

    if (pDeviceManager == nullptr || mode == nullptr)
        return E_INVALIDARG;

    hr = pDeviceManager->QueryInterface(MpManagerIdentity, reinterpret_cast<void**>(&Manager));
    if (FAILED(hr))
        return hr;

    hr = Manager->GetMode(mode);
    Manager->Release();
    return hr;
}

/* The process wide manager behind MFLockDXGIDeviceManager */
static SRWLOCK MpSharedLock = SRWLOCK_INIT;
static MpDXGIDeviceManager* MpSharedManager;
static ULONG MpSharedLocks;

STDAPI
MFLockDXGIDeviceManager(
    _Out_opt_ UINT* pResetToken,
    _Outptr_ IMFDXGIDeviceManager** ppManager)
{
    HRESULT hr;

    if (ppManager == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&MpSharedLock);
    if (MpSharedManager == nullptr)
    {
        hr = MpCreateDXGIDeviceManager(nullptr, &MpSharedManager);
        if (FAILED(hr))
        {
            ReleaseSRWLockExclusive(&MpSharedLock);
            return hr;
        }
    }
    MpSharedLocks++;
    MpSharedManager->AddRef();
    *ppManager = MpSharedManager;
    if (pResetToken != nullptr)
        *pResetToken = MpSharedManager->GetToken();
    ReleaseSRWLockExclusive(&MpSharedLock);
    return S_OK;
}

STDAPI
MFUnlockDXGIDeviceManager(VOID)
{
    MpDXGIDeviceManager* Last = nullptr;

    AcquireSRWLockExclusive(&MpSharedLock);
    if (MpSharedLocks != 0 && --MpSharedLocks == 0)
    {
        Last = MpSharedManager;
        MpSharedManager = nullptr;
    }
    ReleaseSRWLockExclusive(&MpSharedLock);

    if (Last != nullptr)
        Last->Release();
    return S_OK;
}
