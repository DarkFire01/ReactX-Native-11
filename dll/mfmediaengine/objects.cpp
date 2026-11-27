/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Time ranges and media errors handed out by the media engine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

VOID
MeAddInterval(
    _Inout_ std::vector<MeInterval>& Ranges,
    _In_ double Start,
    _In_ double End)
{
    MeInterval Merged = { Start, End };
    std::vector<MeInterval> Result;
    BOOLEAN Placed = FALSE;

    if (End < Start)
        return;

    /* Overlapping and touching intervals fold into the new one */
    for (const MeInterval& Range : Ranges)
    {
        if (Range.End < Merged.Start || Range.Start > Merged.End)
            continue;
        Merged.Start = std::min(Merged.Start, Range.Start);
        Merged.End = std::max(Merged.End, Range.End);
    }

    for (const MeInterval& Range : Ranges)
    {
        if (Range.Start >= Merged.Start && Range.End <= Merged.End)
            continue;
        if (!Placed && Range.Start > Merged.End)
        {
            Result.push_back(Merged);
            Placed = TRUE;
        }
        Result.push_back(Range);
    }
    if (!Placed)
        Result.push_back(Merged);
    Ranges.swap(Result);
}

class MeTimeRange final : public IMFMediaTimeRange
{
public:
    MeTimeRange()
    {
        MeModuleLock();
    }

    ~MeTimeRange()
    {
        MeModuleUnlock();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    DWORD STDMETHODCALLTYPE GetLength(VOID) override;
    HRESULT STDMETHODCALLTYPE GetStart(_In_ DWORD Index, _Out_ double* Start) override;
    HRESULT STDMETHODCALLTYPE GetEnd(_In_ DWORD Index, _Out_ double* End) override;
    BOOL STDMETHODCALLTYPE ContainsTime(_In_ double Time) override;
    HRESULT STDMETHODCALLTYPE AddRange(_In_ double Start, _In_ double End) override;
    HRESULT STDMETHODCALLTYPE Clear(VOID) override;

    std::vector<MeInterval> Ranges;

private:
    LONG RefCount = 1;
    SRWLOCK Lock = SRWLOCK_INIT;
};

RX_IMPLEMENT_REFCOUNT(MeTimeRange)

HRESULT
STDMETHODCALLTYPE
MeTimeRange::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == IID_IUnknown || Riid == __uuidof(IMFMediaTimeRange))
    {
        *Object = static_cast<IMFMediaTimeRange*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

DWORD
STDMETHODCALLTYPE
MeTimeRange::GetLength(VOID)
{
    DWORD Length;

    AcquireSRWLockShared(&Lock);
    Length = static_cast<DWORD>(Ranges.size());
    ReleaseSRWLockShared(&Lock);
    return Length;
}

HRESULT
STDMETHODCALLTYPE
MeTimeRange::GetStart(
    _In_ DWORD Index,
    _Out_ double* Start)
{
    HRESULT hr = S_OK;

    if (Start == nullptr)
        return E_POINTER;
    AcquireSRWLockShared(&Lock);
    if (Index < Ranges.size())
    {
        *Start = Ranges[Index].Start;
    }
    else
    {
        *Start = 0;
        hr = E_INVALIDARG;
    }
    ReleaseSRWLockShared(&Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MeTimeRange::GetEnd(
    _In_ DWORD Index,
    _Out_ double* End)
{
    HRESULT hr = S_OK;

    if (End == nullptr)
        return E_POINTER;
    AcquireSRWLockShared(&Lock);
    if (Index < Ranges.size())
    {
        *End = Ranges[Index].End;
    }
    else
    {
        *End = 0;
        hr = E_INVALIDARG;
    }
    ReleaseSRWLockShared(&Lock);
    return hr;
}

BOOL
STDMETHODCALLTYPE
MeTimeRange::ContainsTime(
    _In_ double Time)
{
    BOOL Contains = FALSE;

    AcquireSRWLockShared(&Lock);
    for (const MeInterval& Range : Ranges)
    {
        if (Time >= Range.Start && Time <= Range.End)
        {
            Contains = TRUE;
            break;
        }
    }
    ReleaseSRWLockShared(&Lock);
    return Contains;
}

HRESULT
STDMETHODCALLTYPE
MeTimeRange::AddRange(
    _In_ double Start,
    _In_ double End)
{
    AcquireSRWLockExclusive(&Lock);
    MeAddInterval(Ranges, Start, End);
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeTimeRange::Clear(VOID)
{
    AcquireSRWLockExclusive(&Lock);
    Ranges.clear();
    ReleaseSRWLockExclusive(&Lock);
    return S_OK;
}

HRESULT
MeCreateTimeRange(
    _COM_Outptr_ IMFMediaTimeRange** Range)
{
    MeTimeRange* Created;

    if (Range == nullptr)
        return E_POINTER;
    Created = new (std::nothrow) MeTimeRange();
    *Range = Created;
    return Created != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
MeRangesToObject(
    _In_ const std::vector<MeInterval>& Ranges,
    _COM_Outptr_ IMFMediaTimeRange** Range)
{
    MeTimeRange* Created;

    if (Range == nullptr)
        return E_POINTER;
    Created = new (std::nothrow) MeTimeRange();
    *Range = Created;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    Created->Ranges = Ranges;
    return S_OK;
}

class MeError final : public IMFMediaError
{
public:
    MeError()
    {
        MeModuleLock();
    }

    ~MeError()
    {
        MeModuleUnlock();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Riid, _COM_Outptr_ void** Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    USHORT STDMETHODCALLTYPE GetErrorCode(VOID) override;
    HRESULT STDMETHODCALLTYPE GetExtendedErrorCode(VOID) override;
    HRESULT STDMETHODCALLTYPE SetErrorCode(_In_ MF_MEDIA_ENGINE_ERR Code) override;
    HRESULT STDMETHODCALLTYPE SetExtendedErrorCode(_In_ HRESULT Extended) override;

    volatile LONG Code = MF_MEDIA_ENGINE_ERR_NOERROR;
    volatile LONG Extended = S_OK;

private:
    LONG RefCount = 1;
};

RX_IMPLEMENT_REFCOUNT(MeError)

HRESULT
STDMETHODCALLTYPE
MeError::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_POINTER;
    if (Riid == IID_IUnknown || Riid == __uuidof(IMFMediaError))
    {
        *Object = static_cast<IMFMediaError*>(this);
        AddRef();
        return S_OK;
    }
    *Object = nullptr;
    return E_NOINTERFACE;
}

USHORT
STDMETHODCALLTYPE
MeError::GetErrorCode(VOID)
{
    return static_cast<USHORT>(Code);
}

HRESULT
STDMETHODCALLTYPE
MeError::GetExtendedErrorCode(VOID)
{
    return static_cast<HRESULT>(Extended);
}

HRESULT
STDMETHODCALLTYPE
MeError::SetErrorCode(
    _In_ MF_MEDIA_ENGINE_ERR NewCode)
{
    if (static_cast<UINT>(NewCode) > MF_MEDIA_ENGINE_ERR_ENCRYPTED)
        return E_INVALIDARG;
    InterlockedExchange(&Code, NewCode);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MeError::SetExtendedErrorCode(
    _In_ HRESULT NewExtended)
{
    InterlockedExchange(&Extended, NewExtended);
    return S_OK;
}

HRESULT
MeCreateError(
    _In_ USHORT Code,
    _In_ HRESULT Extended,
    _COM_Outptr_ IMFMediaError** Error)
{
    MeError* Created;

    if (Error == nullptr)
        return E_POINTER;
    Created = new (std::nothrow) MeError();
    *Error = Created;
    if (Created == nullptr)
        return E_OUTOFMEMORY;
    Created->Code = Code;
    Created->Extended = Extended;
    return S_OK;
}
