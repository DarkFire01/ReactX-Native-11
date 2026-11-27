/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Audio endpoint, content protection, source transfer, web and EME interfaces of the engine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

HRESULT
STDMETHODCALLTYPE
MeEngine::SetAudioEndpointId(
    _In_opt_ LPCWSTR Id)
{
    PWSTR Copy = nullptr;
    SIZE_T Size;

    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }
    if (Id != nullptr)
    {
        Size = (wcslen(Id) + 1) * sizeof(*Id);
        Copy = static_cast<PWSTR>(CoTaskMemAlloc(Size));
        if (Copy == nullptr)
        {
            LeaveCriticalSection(&Lock);
            return E_OUTOFMEMORY;
        }
        memcpy(Copy, Id, Size);
    }
    CoTaskMemFree(EndpointId);
    EndpointId = Copy;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetAudioEndpointId(
    _Outptr_ LPWSTR* Id)
{
    HRESULT hr = S_OK;

    if (Id == nullptr)
        return E_POINTER;
    *Id = nullptr;
    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        hr = MF_E_SHUTDOWN;
    }
    else if (EndpointId != nullptr)
    {
        SIZE_T Size = (wcslen(EndpointId) + 1) * sizeof(*EndpointId);

        *Id = static_cast<PWSTR>(CoTaskMemAlloc(Size));
        if (*Id != nullptr)
            memcpy(*Id, EndpointId, Size);
        else
            hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::ShareResources(
    _In_ IUnknown* DeviceContext)
{
    if (DeviceContext == nullptr)
        return E_POINTER;
    return S_OK;
}

/* Nothing played here is protected, so frames need no output protection */
HRESULT
STDMETHODCALLTYPE
MeEngine::GetRequiredProtections(
    _Out_ DWORD* Flags)
{
    if (Flags == nullptr)
        return E_POINTER;
    *Flags = 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetOPMWindow(
    _In_ HWND OpmWindow)
{
    if (OpmWindow != nullptr && !IsWindow(OpmWindow))
        return E_INVALIDARG;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::TransferVideoFrame(
    _In_ IUnknown* Surface,
    _In_opt_ const MFVideoNormalizedRect* SourceRect,
    _In_ const RECT* Destination,
    _In_opt_ const MFARGB* Border,
    _Out_ DWORD* Flags)
{
    if (Flags == nullptr)
        return E_POINTER;
    *Flags = 0;
    return TransferVideoFrame(Surface, SourceRect, Destination, Border);
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetContentProtectionManager(
    _In_opt_ IMFContentProtectionManager* ProtectionManager)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetApplicationCertificate(
    _In_reads_bytes_(Size) const BYTE* Blob,
    _In_ DWORD Size)
{
    if (Blob == nullptr && Size != 0)
        return E_POINTER;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::ShouldTransferSource(
    _Out_ BOOL* Transfer)
{
    if (Transfer == nullptr)
        return E_POINTER;
    *Transfer = FALSE;
    return S_OK;
}

/* Moving a live source between engines is used by the XAML media player for picture in picture */
HRESULT
STDMETHODCALLTYPE
MeEngine::DetachMediaSource(
    _COM_Outptr_ IMFByteStream** Stream,
    _COM_Outptr_ IMFMediaSource** SourceOut,
    _COM_Outptr_ IMFMediaSourceExtension** ExtensionOut)
{
    if (Stream == nullptr || SourceOut == nullptr || ExtensionOut == nullptr)
        return E_POINTER;
    *Stream = nullptr;
    *SourceOut = nullptr;
    *ExtensionOut = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::AttachMediaSource(
    _In_opt_ IMFByteStream* Stream,
    _In_ IMFMediaSource* SourceIn,
    _In_opt_ IMFMediaSourceExtension* ExtensionIn)
{
    if (SourceIn == nullptr)
        return E_POINTER;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::TransferSourceToMediaEngine(
    _In_ IMFMediaEngine* Destination)
{
    if (Destination == nullptr)
        return E_POINTER;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetOPMInfo(
    _Out_ MF_MEDIA_ENGINE_OPM_STATUS* Status,
    _Out_ BOOL* Constricted)
{
    if (Status == nullptr || Constricted == nullptr)
        return E_POINTER;
    *Status = MF_MEDIA_ENGINE_OPM_NOT_REQUESTED;
    *Constricted = FALSE;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
MeEngine::ShouldDelayTheLoadEvent(VOID)
{
    BOOL Delay;

    EnterCriticalSection(&Lock);
    Delay = NetworkState == MF_MEDIA_ENGINE_NETWORK_LOADING && ReadyState < MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA;
    LeaveCriticalSection(&Lock);
    return Delay;
}

/* Web Audio taps the decoded audio before the renderer; not provided */
HRESULT
STDMETHODCALLTYPE
MeEngine::ConnectWebAudio(
    _In_ DWORD SampleRate,
    _COM_Outptr_ IAudioSourceProvider** Provider)
{
    if (Provider == nullptr)
        return E_POINTER;
    *Provider = nullptr;
    RX_UNIMPLEMENTED();
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::DisconnectWebAudio(VOID)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::get_Keys(
    _COM_Outptr_result_maybenull_ IMFMediaKeys** KeysOut)
{
    if (KeysOut == nullptr)
        return E_POINTER;
    EnterCriticalSection(&Lock);
    *KeysOut = Keys.Copy();
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::SetMediaKeys(
    _In_opt_ IMFMediaKeys* KeysIn)
{
    EnterCriticalSection(&Lock);
    if (IsShutdown)
    {
        LeaveCriticalSection(&Lock);
        return MF_E_SHUTDOWN;
    }
    Keys = KeysIn;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeEngine::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}
