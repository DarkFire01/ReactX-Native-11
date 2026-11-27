/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Byte streams on IStream, IStream on byte streams, wrappers and memory streams
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* An IMFByteStream that passes everything to an IStream */
class MpStreamByteStream final : public MpAttributes<IMFAttributes>, public IMFByteStream, public MpStreamIoTarget
{
public:
    MpStreamByteStream(
        _In_ IStream* Stream) : RefCount(1), Stream(Stream), Capabilities(0)
    {
        InitializeCriticalSection(&Lock);
    }

    HRESULT
    Initialize(VOID);

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetCapabilities(
        _Out_ DWORD* Result) override
    {
        *Result = Capabilities;
        return S_OK;
    }

    STDMETHODIMP
    GetLength(
        _Out_ QWORD* Result) override;

    STDMETHODIMP
    SetLength(
        _In_ QWORD NewLength) override;

    STDMETHODIMP
    GetCurrentPosition(
        _Out_ QWORD* Result) override;

    STDMETHODIMP
    SetCurrentPosition(
        _In_ QWORD NewPosition) override;

    STDMETHODIMP
    IsEndOfStream(
        _Out_ BOOL* EndOfStream) override;

    STDMETHODIMP
    Read(
        _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override
    {
        MpLock Guard(&Lock);

        return Stream->Read(Buffer, Size, Done);
    }

    STDMETHODIMP
    BeginRead(
        _Out_writes_bytes_(Size) BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndRead(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override
    {
        return MpEndStreamIo(Result, Done);
    }

    STDMETHODIMP
    Write(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override
    {
        MpLock Guard(&Lock);

        return Stream->Write(Buffer, Size, Done);
    }

    STDMETHODIMP
    BeginWrite(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndWrite(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override
    {
        return MpEndStreamIo(Result, Done);
    }

    STDMETHODIMP
    Seek(
        _In_ MFBYTESTREAM_SEEK_ORIGIN Origin,
        _In_ LONGLONG Offset,
        _In_ DWORD SeekFlags,
        _Out_opt_ QWORD* Result) override;

    STDMETHODIMP
    Flush(VOID) override
    {
        return Stream->Commit(STGC_DEFAULT);
    }

    /* The stream belongs to whoever made it, so closing leaves it working */
    STDMETHODIMP
    Close(VOID) override
    {
        return S_OK;
    }

    HRESULT
    ReadAt(
        _In_ QWORD Offset,
        _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override;

    HRESULT
    WriteAt(
        _In_ QWORD Offset,
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override;

private:
    ~MpStreamByteStream()
    {
        DeleteCriticalSection(&Lock);
    }

    HRESULT
    SeekTo(
        _In_ QWORD Target)
    {
        LARGE_INTEGER Move;

        Move.QuadPart = static_cast<LONGLONG>(Target);
        return Stream->Seek(Move, STREAM_SEEK_SET, nullptr);
    }

    LONG RefCount;
    CRITICAL_SECTION Lock;
    RxComPtr<IStream> Stream;
    DWORD Capabilities;
};

RX_IMPLEMENT_REFCOUNT(MpStreamByteStream)

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFByteStream))
        *ppvObject = static_cast<IMFByteStream*>(this);
    else if (IsEqualIID(riid, IID_IMFAttributes))
        *ppvObject = static_cast<IMFAttributes*>(this);
    else
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

HRESULT
MpStreamByteStream::Initialize(VOID)
{
    STATSTG Stat = {};
    DWORD Mode;
    HRESULT hr;

    hr = Stream->Stat(&Stat, STATFLAG_DEFAULT);
    if (FAILED(hr))
    {
        ZeroMemory(&Stat, sizeof(Stat));
        Stat.grfMode = STGM_READWRITE;
    }

    /* What the stream was opened for decides what the byte stream allows */
    Mode = Stat.grfMode & (STGM_WRITE | STGM_READWRITE);
    Capabilities = MFBYTESTREAM_IS_SEEKABLE;
    if (Mode != STGM_WRITE)
        Capabilities |= MFBYTESTREAM_IS_READABLE;
    if (Mode != STGM_READ)
        Capabilities |= MFBYTESTREAM_IS_WRITABLE;

    hr = S_OK;
    if (Stat.pwcsName != nullptr)
    {
        hr = Attributes.SetString(MF_BYTESTREAM_ORIGIN_NAME, Stat.pwcsName);
        CoTaskMemFree(Stat.pwcsName);
    }
    if (SUCCEEDED(hr) && (Stat.mtime.dwLowDateTime != 0 || Stat.mtime.dwHighDateTime != 0))
    {
        hr = Attributes.SetBlob(MF_BYTESTREAM_LAST_MODIFIED_TIME, reinterpret_cast<const UINT8*>(&Stat.mtime),
                                sizeof(Stat.mtime));
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::GetLength(
    _Out_ QWORD* Result)
{
    STATSTG Stat;
    HRESULT hr;

    hr = Stream->Stat(&Stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr))
        *Result = Stat.cbSize.QuadPart;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::SetLength(
    _In_ QWORD NewLength)
{
    ULARGE_INTEGER Size;
    QWORD Now;
    HRESULT hr;

    Size.QuadPart = NewLength;
    hr = Stream->SetSize(Size);

    /* The position never stays past the new end */
    if (SUCCEEDED(hr) && SUCCEEDED(GetCurrentPosition(&Now)) && Now > NewLength)
        SeekTo(NewLength);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::GetCurrentPosition(
    _Out_ QWORD* Result)
{
    LARGE_INTEGER Zero = {};
    ULARGE_INTEGER Now;
    HRESULT hr;

    hr = Stream->Seek(Zero, STREAM_SEEK_CUR, &Now);
    if (SUCCEEDED(hr))
        *Result = Now.QuadPart;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::SetCurrentPosition(
    _In_ QWORD NewPosition)
{
    MpLock Guard(&Lock);

    return SeekTo(NewPosition);
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::IsEndOfStream(
    _Out_ BOOL* EndOfStream)
{
    QWORD Now = 0;
    QWORD End = 0;
    HRESULT hr;

    hr = GetCurrentPosition(&Now);
    if (SUCCEEDED(hr))
        hr = GetLength(&End);
    if (SUCCEEDED(hr))
        *EndOfStream = Now >= End;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::Seek(
    _In_ MFBYTESTREAM_SEEK_ORIGIN Origin,
    _In_ LONGLONG Offset,
    _In_ DWORD SeekFlags,
    _Out_opt_ QWORD* Result)
{
    MpLock Guard(&Lock);
    LONGLONG Target;
    QWORD Now;
    HRESULT hr;

    UNREFERENCED_PARAMETER(SeekFlags);

    if (Origin == msoBegin)
    {
        Target = Offset;
    }
    else if (Origin == msoCurrent)
    {
        hr = GetCurrentPosition(&Now);
        if (FAILED(hr))
            return hr;
        Target = static_cast<LONGLONG>(Now) + Offset;
    }
    else
    {
        return E_INVALIDARG;
    }

    if (Target < 0)
        return E_INVALIDARG;

    hr = SeekTo(static_cast<QWORD>(Target));
    if (SUCCEEDED(hr) && Result != nullptr)
        *Result = static_cast<QWORD>(Target);
    return hr;
}

HRESULT
MpStreamByteStream::ReadAt(
    _In_ QWORD Offset,
    _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    MpLock Guard(&Lock);
    HRESULT hr;

    *Done = 0;
    hr = SeekTo(Offset);
    if (SUCCEEDED(hr))
        hr = Stream->Read(Buffer, Size, Done);
    return hr;
}

HRESULT
MpStreamByteStream::WriteAt(
    _In_ QWORD Offset,
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    MpLock Guard(&Lock);
    HRESULT hr;

    *Done = 0;
    hr = SeekTo(Offset);
    if (SUCCEEDED(hr))
        hr = Stream->Write(Buffer, Size, Done);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::BeginRead(
    _Out_writes_bytes_(Size) BYTE* Buffer,
    _In_ ULONG Size,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    QWORD Offset;
    HRESULT hr;

    if (Callback == nullptr)
        return E_INVALIDARG;

    hr = GetCurrentPosition(&Offset);
    if (FAILED(hr))
        return hr;
    return MpQueueStreamIo(static_cast<IMFByteStream*>(this), this, FALSE, Offset, Buffer, Size, Callback, State);
}

HRESULT
STDMETHODCALLTYPE
MpStreamByteStream::BeginWrite(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ ULONG Size,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    QWORD Offset;
    HRESULT hr;

    if (Callback == nullptr)
        return E_INVALIDARG;

    hr = GetCurrentPosition(&Offset);
    if (FAILED(hr))
        return hr;
    return MpQueueStreamIo(static_cast<IMFByteStream*>(this), this, TRUE, Offset, const_cast<BYTE*>(Buffer), Size,
                           Callback, State);
}

/* An IStream that passes everything to a byte stream */
class MpByteStreamStream final : public IStream, public IMFGetService
{
public:
    MpByteStreamStream(
        _In_ IMFByteStream* ByteStream) : RefCount(1), ByteStream(ByteStream)
    {
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    Read(
        _Out_writes_bytes_to_(Size, *Done) void* Buffer,
        _In_ ULONG Size,
        _Out_opt_ ULONG* Done) override;

    STDMETHODIMP
    Write(
        _In_reads_bytes_(Size) const void* Buffer,
        _In_ ULONG Size,
        _Out_opt_ ULONG* Done) override;

    STDMETHODIMP
    Seek(
        _In_ LARGE_INTEGER Move,
        _In_ DWORD Origin,
        _Out_opt_ ULARGE_INTEGER* NewPosition) override;

    STDMETHODIMP
    SetSize(
        _In_ ULARGE_INTEGER NewSize) override
    {
        return ByteStream->SetLength(NewSize.QuadPart);
    }

    STDMETHODIMP
    CopyTo(
        _In_ IStream* Destination,
        _In_ ULARGE_INTEGER Size,
        _Out_opt_ ULARGE_INTEGER* Read,
        _Out_opt_ ULARGE_INTEGER* Written) override;

    STDMETHODIMP
    Commit(
        _In_ DWORD Flags) override
    {
        UNREFERENCED_PARAMETER(Flags);
        return ByteStream->Flush();
    }

    STDMETHODIMP
    Revert(VOID) override
    {
        return STG_E_INVALIDFUNCTION;
    }

    STDMETHODIMP
    LockRegion(
        _In_ ULARGE_INTEGER Offset,
        _In_ ULARGE_INTEGER Size,
        _In_ DWORD LockType) override
    {
        return STG_E_INVALIDFUNCTION;
    }

    STDMETHODIMP
    UnlockRegion(
        _In_ ULARGE_INTEGER Offset,
        _In_ ULARGE_INTEGER Size,
        _In_ DWORD LockType) override
    {
        return STG_E_INVALIDFUNCTION;
    }

    STDMETHODIMP
    Stat(
        _Out_ STATSTG* Result,
        _In_ DWORD Flags) override;

    STDMETHODIMP
    Clone(
        _Outptr_ IStream** Result) override
    {
        *Result = new (std::nothrow) MpByteStreamStream(ByteStream.Get());
        return *Result != nullptr ? S_OK : E_OUTOFMEMORY;
    }

    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

private:
    ~MpByteStreamStream() = default;

    LONG RefCount;
    RxComPtr<IMFByteStream> ByteStream;
};

RX_IMPLEMENT_REFCOUNT(MpByteStreamStream)

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IStream))
        *ppvObject = static_cast<IStream*>(this);
    else if (IsEqualIID(riid, IID_IMFGetService))
        *ppvObject = static_cast<IMFGetService*>(this);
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
MpByteStreamStream::Read(
    _Out_writes_bytes_to_(Size, *Done) void* Buffer,
    _In_ ULONG Size,
    _Out_opt_ ULONG* Done)
{
    ULONG Moved = 0;
    HRESULT hr;

    hr = ByteStream->Read(static_cast<BYTE*>(Buffer), Size, &Moved);
    if (Done != nullptr)
        *Done = Moved;
    return FAILED(hr) ? hr : S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::Write(
    _In_reads_bytes_(Size) const void* Buffer,
    _In_ ULONG Size,
    _Out_opt_ ULONG* Done)
{
    ULONG Moved = 0;
    HRESULT hr;

    hr = ByteStream->Write(static_cast<const BYTE*>(Buffer), Size, &Moved);
    if (Done != nullptr)
        *Done = Moved;
    return FAILED(hr) ? hr : S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::Seek(
    _In_ LARGE_INTEGER Move,
    _In_ DWORD Origin,
    _Out_opt_ ULARGE_INTEGER* NewPosition)
{
    LONGLONG Target;
    QWORD Base = 0;
    HRESULT hr = S_OK;

    if (Origin == STREAM_SEEK_CUR)
        hr = ByteStream->GetCurrentPosition(&Base);
    else if (Origin == STREAM_SEEK_END)
        hr = ByteStream->GetLength(&Base);
    else if (Origin != STREAM_SEEK_SET)
        hr = STG_E_INVALIDFUNCTION;

    Target = static_cast<LONGLONG>(Base) + Move.QuadPart;
    if (SUCCEEDED(hr) && Target < 0)
        hr = E_INVALIDARG;
    if (SUCCEEDED(hr))
        hr = ByteStream->SetCurrentPosition(static_cast<QWORD>(Target));

    /* A failed seek reports position zero */
    if (NewPosition != nullptr)
        NewPosition->QuadPart = SUCCEEDED(hr) ? static_cast<QWORD>(Target) : 0;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::CopyTo(
    _In_ IStream* Destination,
    _In_ ULARGE_INTEGER Size,
    _Out_opt_ ULARGE_INTEGER* Read,
    _Out_opt_ ULARGE_INTEGER* Written)
{
    BYTE Chunk[4096];
    QWORD Left = Size.QuadPart;
    QWORD TotalRead = 0;
    QWORD TotalWritten = 0;
    ULONG Got;
    ULONG Put;
    HRESULT hr = S_OK;

    while (Left != 0)
    {
        Got = 0;
        hr = ByteStream->Read(Chunk, static_cast<ULONG>(Left < sizeof(Chunk) ? Left : sizeof(Chunk)), &Got);
        if (FAILED(hr) || Got == 0)
            break;
        TotalRead += Got;
        Left -= Got;

        Put = 0;
        hr = Destination->Write(Chunk, Got, &Put);
        TotalWritten += Put;
        if (FAILED(hr))
            break;
    }

    if (Read != nullptr)
        Read->QuadPart = TotalRead;
    if (Written != nullptr)
        Written->QuadPart = TotalWritten;
    return FAILED(hr) ? hr : S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::Stat(
    _Out_ STATSTG* Result,
    _In_ DWORD Flags)
{
    RxComPtr<IMFAttributes> Attributes;
    DWORD Capabilities = 0;
    UINT32 NameLength;
    QWORD Length = 0;
    HRESULT hr;

    if (Result == nullptr)
        return STG_E_INVALIDPOINTER;

    ZeroMemory(Result, sizeof(*Result));

    /* Windows hands over the name in a buffer that the origin name never fits */
    if ((Flags & STATFLAG_NONAME) == 0 &&
        SUCCEEDED(ByteStream->QueryInterface(IID_IMFAttributes, Attributes.PutVoid())) &&
        SUCCEEDED(Attributes->GetStringLength(MF_BYTESTREAM_ORIGIN_NAME, &NameLength)))
    {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

    hr = ByteStream->GetLength(&Length);
    if (FAILED(hr))
        return hr;
    ByteStream->GetCapabilities(&Capabilities);

    Result->type = STGTY_STREAM;
    Result->cbSize.QuadPart = Length;
    if ((Capabilities & MFBYTESTREAM_IS_WRITABLE) == 0)
        Result->grfMode = STGM_READ;
    else if ((Capabilities & MFBYTESTREAM_IS_READABLE) == 0)
        Result->grfMode = STGM_WRITE;
    else
        Result->grfMode = STGM_READWRITE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpByteStreamStream::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    if (!IsEqualGUID(Service, MF_WRAPPED_OBJECT))
        return MF_E_UNSUPPORTED_SERVICE;
    return ByteStream->QueryInterface(Riid, Object);
}

/* A byte stream that forwards to another, from MFCreateMFByteStreamWrapper and the reusable streams */
class MpByteStreamWrapper final : public IMFByteStream, public IMFGetService
{
public:
    MpByteStreamWrapper(
        _In_ IMFByteStream* Inner) : RefCount(1), Inner(Inner)
    {
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetCapabilities(
        _Out_ DWORD* Result) override
    {
        return Inner->GetCapabilities(Result);
    }

    STDMETHODIMP
    GetLength(
        _Out_ QWORD* Result) override
    {
        return Inner->GetLength(Result);
    }

    STDMETHODIMP
    SetLength(
        _In_ QWORD NewLength) override
    {
        return Inner->SetLength(NewLength);
    }

    STDMETHODIMP
    GetCurrentPosition(
        _Out_ QWORD* Result) override
    {
        return Inner->GetCurrentPosition(Result);
    }

    STDMETHODIMP
    SetCurrentPosition(
        _In_ QWORD NewPosition) override
    {
        return Inner->SetCurrentPosition(NewPosition);
    }

    STDMETHODIMP
    IsEndOfStream(
        _Out_ BOOL* EndOfStream) override
    {
        return Inner->IsEndOfStream(EndOfStream);
    }

    STDMETHODIMP
    Read(
        _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override
    {
        return Inner->Read(Buffer, Size, Done);
    }

    STDMETHODIMP
    BeginRead(
        _Out_writes_bytes_(Size) BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        return Inner->BeginRead(Buffer, Size, Callback, State);
    }

    STDMETHODIMP
    EndRead(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override
    {
        return Inner->EndRead(Result, Done);
    }

    STDMETHODIMP
    Write(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override
    {
        return Inner->Write(Buffer, Size, Done);
    }

    STDMETHODIMP
    BeginWrite(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override
    {
        return Inner->BeginWrite(Buffer, Size, Callback, State);
    }

    STDMETHODIMP
    EndWrite(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override
    {
        return Inner->EndWrite(Result, Done);
    }

    STDMETHODIMP
    Seek(
        _In_ MFBYTESTREAM_SEEK_ORIGIN Origin,
        _In_ LONGLONG Offset,
        _In_ DWORD SeekFlags,
        _Out_opt_ QWORD* Result) override
    {
        return Inner->Seek(Origin, Offset, SeekFlags, Result);
    }

    STDMETHODIMP
    Flush(VOID) override
    {
        return Inner->Flush();
    }

    STDMETHODIMP
    Close(VOID) override
    {
        return Inner->Close();
    }

    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

private:
    ~MpByteStreamWrapper() = default;

    LONG RefCount;
    RxComPtr<IMFByteStream> Inner;
};

RX_IMPLEMENT_REFCOUNT(MpByteStreamWrapper)

HRESULT
STDMETHODCALLTYPE
MpByteStreamWrapper::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    /* The attributes are those of the wrapped stream */
    if (IsEqualIID(riid, IID_IMFAttributes))
        return Inner->QueryInterface(riid, ppvObject);

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFByteStream))
        *ppvObject = static_cast<IMFByteStream*>(this);
    else if (IsEqualIID(riid, IID_IMFGetService))
        *ppvObject = static_cast<IMFGetService*>(this);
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
MpByteStreamWrapper::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    RxComPtr<IMFGetService> Services;

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;

    if (IsEqualGUID(Service, MF_WRAPPED_OBJECT))
        return Inner->QueryInterface(Riid, Object);
    if (FAILED(Inner->QueryInterface(IID_IMFGetService, Services.PutVoid())))
        return MF_E_UNSUPPORTED_SERVICE;
    return Services->GetService(Service, Riid, Object);
}

HRESULT
MpCreateByteStreamWrapper(
    _In_ IMFByteStream* Inner,
    _Outptr_ IMFByteStream** Wrapper)
{
    *Wrapper = new (std::nothrow) MpByteStreamWrapper(Inner);
    return *Wrapper != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
MpCreateByteStreamOnStream(
    _In_ IStream* Stream,
    _Outptr_ IMFByteStream** ByteStream)
{
    RxComPtr<IMFGetService> Services;
    MpStreamByteStream* Created;
    HRESULT hr;

    /* A stream made from a byte stream gives that byte stream back */
    if (SUCCEEDED(Stream->QueryInterface(IID_IMFGetService, Services.PutVoid())) &&
        SUCCEEDED(Services->GetService(MF_WRAPPED_OBJECT, IID_IMFByteStream, reinterpret_cast<void**>(ByteStream))))
    {
        return S_OK;
    }

    Created = new (std::nothrow) MpStreamByteStream(Stream);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize();
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *ByteStream = static_cast<IMFByteStream*>(Created);
    return S_OK;
}

STDAPI
MFCreateMFByteStreamOnStream(
    _In_ IStream* pStream,
    _Out_ IMFByteStream** ppByteStream)
{
    if (pStream == nullptr || ppByteStream == nullptr)
        return E_POINTER;
    return MpCreateByteStreamOnStream(pStream, ppByteStream);
}

STDAPI
MFCreateMFByteStreamOnStreamEx(
    _In_ IUnknown* punkStream,
    _Out_ IMFByteStream** ppByteStream)
{
    RxComPtr<IStream> Stream;
    HRESULT hr;

    if (punkStream == nullptr || ppByteStream == nullptr)
        return E_POINTER;

    hr = punkStream->QueryInterface(IID_IStream, Stream.PutVoid());
    if (FAILED(hr))
        return hr;
    return MpCreateByteStreamOnStream(Stream.Get(), ppByteStream);
}

/* The flags only tune how Windows buffers the stream */
EXTERN_C
HRESULT
WINAPI
MFCreateMFByteStreamOnIStreamWithFlags(
    _In_ IStream* Stream,
    _In_ DWORD Flags,
    _Out_ IMFByteStream** ByteStream)
{
    UNREFERENCED_PARAMETER(Flags);

    if (Stream == nullptr || ByteStream == nullptr)
        return E_POINTER;
    return MpCreateByteStreamOnStream(Stream, ByteStream);
}

STDAPI
MFCreateStreamOnMFByteStream(
    _In_ IMFByteStream* pByteStream,
    _Out_ IStream** ppStream)
{
    if (pByteStream == nullptr || ppStream == nullptr)
        return E_POINTER;

    *ppStream = new (std::nothrow) MpByteStreamStream(pByteStream);
    return *ppStream != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDAPI
MFCreateStreamOnMFByteStreamEx(
    _In_ IMFByteStream* pByteStream,
    _In_ REFIID riid,
    _Outptr_ void** ppv)
{
    IStream* Stream;
    HRESULT hr;

    if (pByteStream == nullptr || ppv == nullptr)
        return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualIID(riid, IID_IStream))
        return E_INVALIDARG;

    hr = MFCreateStreamOnMFByteStream(pByteStream, &Stream);
    if (SUCCEEDED(hr))
        *ppv = Stream;
    return hr;
}

STDAPI
MFCreateMFByteStreamWrapper(
    _In_ IMFByteStream* pStream,
    _Out_ IMFByteStream** ppStreamWrapper)
{
    if (pStream == nullptr || ppStreamWrapper == nullptr)
        return E_POINTER;
    return MpCreateByteStreamWrapper(pStream, ppStreamWrapper);
}

EXTERN_C
HRESULT
WINAPI
MFCreateReusableByteStream(
    _In_ IMFByteStream* Inner,
    _Out_ IMFByteStream** Stream)
{
    if (Inner == nullptr || Stream == nullptr)
        return E_POINTER;
    return MpCreateByteStreamWrapper(Inner, Stream);
}

EXTERN_C
HRESULT
WINAPI
MFCreateReusableByteStreamWithSharedLock(
    _In_ IMFByteStream* Inner,
    _Out_ IMFByteStream** Stream)
{
    if (Inner == nullptr || Stream == nullptr)
        return E_POINTER;
    return MpCreateByteStreamWrapper(Inner, Stream);
}

/* A read only IStream over a block of memory, copied or borrowed */
class MpMemoryStream final : public IStream
{
public:
    MpMemoryStream() : RefCount(1), Data(nullptr), Size(0), Position(0), Owned(FALSE) {}

    HRESULT
    Initialize(
        _In_reads_bytes_opt_(DataSize) const BYTE* Source,
        _In_ DWORD DataSize,
        _In_ BOOL Copy)
    {
        Size = DataSize;
        if (!Copy)
        {
            Data = const_cast<BYTE*>(Source);
            return S_OK;
        }

        Data = static_cast<BYTE*>(CoTaskMemAlloc(DataSize != 0 ? DataSize : 1));
        if (Data == nullptr)
            return E_OUTOFMEMORY;
        if (DataSize != 0)
            memcpy(Data, Source, DataSize);
        Owned = TRUE;
        return S_OK;
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    Read(
        _Out_writes_bytes_to_(Length, *Done) void* Buffer,
        _In_ ULONG Length,
        _Out_opt_ ULONG* Done) override
    {
        ULONG Moved = 0;

        if (Position < Size)
            Moved = static_cast<ULONG>(Size - Position < Length ? Size - Position : Length);
        if (Moved != 0)
            memcpy(Buffer, Data + Position, Moved);
        Position += Moved;
        if (Done != nullptr)
            *Done = Moved;
        return S_OK;
    }

    /* Only a stream with its own copy can be written, and a write has to fit in that copy */
    STDMETHODIMP
    Write(
        _In_reads_bytes_(Length) const void* Buffer,
        _In_ ULONG Length,
        _Out_opt_ ULONG* Done) override
    {
        if (!Owned)
            return E_NOTIMPL;

        if (Done != nullptr)
            *Done = 0;
        if (Position > Size || Length > Size - Position)
            return STG_E_MEDIUMFULL;

        memcpy(Data + Position, Buffer, Length);
        Position += Length;
        if (Done != nullptr)
            *Done = Length;
        return S_OK;
    }

    STDMETHODIMP
    Seek(
        _In_ LARGE_INTEGER Move,
        _In_ DWORD Origin,
        _Out_opt_ ULARGE_INTEGER* NewPosition) override
    {
        LONGLONG Target;

        if (Origin == STREAM_SEEK_SET)
            Target = Move.QuadPart;
        else if (Origin == STREAM_SEEK_CUR)
            Target = static_cast<LONGLONG>(Position) + Move.QuadPart;
        else if (Origin == STREAM_SEEK_END)
            Target = static_cast<LONGLONG>(Size) + Move.QuadPart;
        else
            return E_INVALIDARG;

        if (Target < 0 || Target > static_cast<LONGLONG>(Size))
            return E_INVALIDARG;

        Position = static_cast<QWORD>(Target);
        if (NewPosition != nullptr)
            NewPosition->QuadPart = Position;
        return S_OK;
    }

    STDMETHODIMP
    SetSize(
        _In_ ULARGE_INTEGER NewSize) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    CopyTo(
        _In_ IStream* Destination,
        _In_ ULARGE_INTEGER Length,
        _Out_opt_ ULARGE_INTEGER* Read,
        _Out_opt_ ULARGE_INTEGER* Written) override
    {
        QWORD Moved = 0;
        ULONG Put = 0;
        HRESULT hr = S_OK;

        if (Position < Size)
            Moved = Size - Position < Length.QuadPart ? Size - Position : Length.QuadPart;
        if (Moved != 0)
            hr = Destination->Write(Data + Position, static_cast<ULONG>(Moved), &Put);
        Position += Moved;
        if (Read != nullptr)
            Read->QuadPart = Moved;
        if (Written != nullptr)
            Written->QuadPart = Put;
        return hr;
    }

    STDMETHODIMP
    Commit(
        _In_ DWORD Flags) override
    {
        return S_OK;
    }

    STDMETHODIMP
    Revert(VOID) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    LockRegion(
        _In_ ULARGE_INTEGER Offset,
        _In_ ULARGE_INTEGER Length,
        _In_ DWORD LockType) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    UnlockRegion(
        _In_ ULARGE_INTEGER Offset,
        _In_ ULARGE_INTEGER Length,
        _In_ DWORD LockType) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Stat(
        _Out_ STATSTG* Result,
        _In_ DWORD Flags) override
    {
        ZeroMemory(Result, sizeof(*Result));
        Result->cbSize.QuadPart = Size;
        return S_OK;
    }

    STDMETHODIMP
    Clone(
        _Outptr_ IStream** Result) override
    {
        return E_NOTIMPL;
    }

private:
    ~MpMemoryStream()
    {
        if (Owned)
            CoTaskMemFree(Data);
    }

    LONG RefCount;
    BYTE* Data;
    QWORD Size;
    QWORD Position;
    BOOLEAN Owned;
};

RX_IMPLEMENT_REFCOUNT(MpMemoryStream)

HRESULT
STDMETHODCALLTYPE
MpMemoryStream::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IStream) || IsEqualIID(riid, IID_ISequentialStream))
    {
        *ppvObject = static_cast<IStream*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

/* Copy set makes the stream keep its own copy, otherwise it reads the caller's memory */
EXTERN_C
HRESULT
WINAPI
MFCreateMemoryStream(
    _In_reads_bytes_opt_(Size) const BYTE* Data,
    _In_ DWORD Size,
    _In_ BOOL Copy,
    _Out_ IStream** Stream)
{
    MpMemoryStream* Created;
    HRESULT hr;

    if (Stream == nullptr)
        return E_POINTER;

    Created = new (std::nothrow) MpMemoryStream;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(Data, Size, Copy);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Stream = Created;
    return S_OK;
}
