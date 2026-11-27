/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Byte streams on files
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <stdio.h>

/* FileModeInformation and its synchronous I/O bits, as documented for NtQueryInformationFile */
#define MP_FILE_MODE_INFORMATION    16
#define MP_FILE_SYNCHRONOUS_MODES   0x00000030

typedef LONG (NTAPI *MP_QUERY_INFORMATION_FILE)(HANDLE, PVOID, PVOID, ULONG, ULONG);

/* Whether a handle was opened for overlapped I/O */
static
BOOLEAN
MpIsOverlappedHandle(
    _In_ HANDLE File)
{
    static MP_QUERY_INFORMATION_FILE Query;
    ULONG_PTR Status[2];
    ULONG Mode = 0;

    if (Query == nullptr)
    {
        Query = reinterpret_cast<MP_QUERY_INFORMATION_FILE>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile"));
        if (Query == nullptr)
            return FALSE;
    }

    if (Query(File, Status, &Mode, sizeof(Mode), MP_FILE_MODE_INFORMATION) < 0)
        return FALSE;
    return (Mode & MP_FILE_SYNCHRONOUS_MODES) == 0;
}

/* A file opened through MFCreateFile and its relatives */
class MpFileStream final : public MpAttributes<IMFAttributes>, public IMFByteStream, public IMFGetService,
                           public MpStreamIoTarget
{
public:
    MpFileStream() : RefCount(1), File(INVALID_HANDLE_VALUE), Access(MF_ACCESSMODE_READ), Position(0), Length(0),
                     Closed(FALSE)
    {
        InitializeCriticalSection(&Lock);
    }

    HRESULT
    Initialize(
        _In_ MF_FILE_ACCESSMODE AccessMode,
        _In_ MF_FILE_OPENMODE OpenMode,
        _In_ MF_FILE_FLAGS Flags,
        _In_ BOOLEAN Temporary,
        _In_opt_ LPCWSTR Path,
        _In_opt_ HANDLE Existing);

    RX_DECLARE_IUNKNOWN

    /* IMFByteStream */
    STDMETHODIMP
    GetCapabilities(
        _Out_ DWORD* Capabilities) override;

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
        _Out_ ULONG* Done) override;

    STDMETHODIMP
    BeginRead(
        _Out_writes_bytes_(Size) BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndRead(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override;

    STDMETHODIMP
    Write(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done) override;

    STDMETHODIMP
    BeginWrite(
        _In_reads_bytes_(Size) const BYTE* Buffer,
        _In_ ULONG Size,
        _In_ IMFAsyncCallback* Callback,
        _In_opt_ IUnknown* State) override;

    STDMETHODIMP
    EndWrite(
        _In_ IMFAsyncResult* Result,
        _Out_ ULONG* Done) override;

    STDMETHODIMP
    Seek(
        _In_ MFBYTESTREAM_SEEK_ORIGIN Origin,
        _In_ LONGLONG Offset,
        _In_ DWORD SeekFlags,
        _Out_opt_ QWORD* Result) override;

    STDMETHODIMP
    Flush(VOID) override;

    STDMETHODIMP
    Close(VOID) override;

    /* IMFGetService */
    STDMETHODIMP
    GetService(
        _In_ REFGUID Service,
        _In_ REFIID Riid,
        _Outptr_ LPVOID* Object) override;

    /* MpStreamIoTarget */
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
    ~MpFileStream();

    HRESULT
    Transfer(
        _In_ BOOLEAN IsWrite,
        _In_ QWORD Offset,
        _Inout_updates_bytes_(Size) BYTE* Buffer,
        _In_ ULONG Size,
        _Out_ ULONG* Done);

    BOOLEAN
    CanRead(VOID) const
    {
        return Access == MF_ACCESSMODE_READ || Access == MF_ACCESSMODE_READWRITE;
    }

    BOOLEAN
    CanWrite(VOID) const
    {
        return Access == MF_ACCESSMODE_WRITE || Access == MF_ACCESSMODE_READWRITE;
    }

    LONG RefCount;
    CRITICAL_SECTION Lock;
    HANDLE File;
    MF_FILE_ACCESSMODE Access;
    QWORD Position;
    QWORD Length;
    BOOLEAN Closed;
};

RX_IMPLEMENT_REFCOUNT(MpFileStream)

MpFileStream::~MpFileStream()
{
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    DeleteCriticalSection(&Lock);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFByteStream))
        *ppvObject = static_cast<IMFByteStream*>(this);
    else if (IsEqualIID(riid, IID_IMFAttributes))
        *ppvObject = static_cast<IMFAttributes*>(this);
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
MpFileStream::Initialize(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS Flags,
    _In_ BOOLEAN Temporary,
    _In_opt_ LPCWSTR Path,
    _In_opt_ HANDLE Existing)
{
    WIN32_FILE_ATTRIBUTE_DATA Before;
    BOOLEAN Existed = FALSE;
    LARGE_INTEGER Size;
    DWORD DesiredAccess = 0;
    DWORD ShareMode;
    DWORD Disposition;
    DWORD FlagsAndAttributes;
    HRESULT hr;

    Access = AccessMode;
    if (CanRead())
        DesiredAccess |= GENERIC_READ;
    if (CanWrite())
        DesiredAccess |= GENERIC_WRITE;

    switch (OpenMode)
    {
        case MF_OPENMODE_FAIL_IF_NOT_EXIST:
            Disposition = OPEN_EXISTING;
            break;
        case MF_OPENMODE_FAIL_IF_EXIST:
            Disposition = CREATE_NEW;
            break;
        case MF_OPENMODE_RESET_IF_EXIST:
            Disposition = TRUNCATE_EXISTING;
            break;
        case MF_OPENMODE_APPEND_IF_EXIST:
            Disposition = OPEN_ALWAYS;
            break;
        default:
            Disposition = CREATE_ALWAYS;
            break;
    }

    /* Readers only ever share reading, unless the caller lets others write */
    ShareMode = FILE_SHARE_READ;
    if ((Flags & MF_FILEFLAGS_ALLOW_WRITE_SHARING) != 0)
        ShareMode |= FILE_SHARE_WRITE;

    FlagsAndAttributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED;
    if (Temporary)
        FlagsAndAttributes |= FILE_FLAG_DELETE_ON_CLOSE;

    if (Existing != nullptr)
    {
        File = Existing;
    }
    else
    {
        if (Path != nullptr && GetFileAttributesExW(Path, GetFileExInfoStandard, &Before))
            Existed = TRUE;

        File = CreateFileW(Path, DesiredAccess, ShareMode, nullptr, Disposition,
                           FlagsAndAttributes | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return HRESULT_FROM_WIN32(GetLastError());
    }

    if (GetFileSizeEx(File, &Size))
        Length = Size.QuadPart;

    if (Path != nullptr)
    {
        hr = Attributes.SetString(MF_BYTESTREAM_ORIGIN_NAME, Path);
        if (FAILED(hr))
            return hr;
    }
    if (Existed)
    {
        hr = Attributes.SetBlob(MF_BYTESTREAM_LAST_MODIFIED_TIME, reinterpret_cast<const UINT8*>(&Before.ftLastWriteTime),
                                sizeof(Before.ftLastWriteTime));
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

HRESULT
MpFileStream::Transfer(
    _In_ BOOLEAN IsWrite,
    _In_ QWORD Offset,
    _Inout_updates_bytes_(Size) BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    OVERLAPPED Overlapped = {};
    DWORD Moved = 0;
    BOOL Success;
    DWORD Error;

    *Done = 0;
    Overlapped.Offset = static_cast<DWORD>(Offset);
    Overlapped.OffsetHigh = static_cast<DWORD>(Offset >> 32);
    Overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (Overlapped.hEvent == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());

    if (IsWrite)
        Success = WriteFile(File, Buffer, Size, nullptr, &Overlapped);
    else
        Success = ReadFile(File, Buffer, Size, nullptr, &Overlapped);

    Error = Success ? ERROR_SUCCESS : GetLastError();
    if (Success || Error == ERROR_IO_PENDING)
    {
        Error = ERROR_SUCCESS;
        if (!GetOverlappedResult(File, &Overlapped, &Moved, TRUE))
            Error = GetLastError();
    }
    CloseHandle(Overlapped.hEvent);

    *Done = Moved;
    return Error == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(Error);
}

HRESULT
MpFileStream::ReadAt(
    _In_ QWORD Offset,
    _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    QWORD End;

    HRESULT hr;

    EnterCriticalSection(&Lock);
    End = Length;
    LeaveCriticalSection(&Lock);

    /* Reading right at the end is an empty read, past it is the file system's EOF */
    *Done = 0;
    hr = Offset == End ? S_OK : Transfer(FALSE, Offset, Buffer, Size, Done);

    /* A finished read leaves the position after what it really read */
    MpLock Guard(&Lock);
    Position = Offset + *Done;
    return hr;
}

HRESULT
MpFileStream::WriteAt(
    _In_ QWORD Offset,
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    LARGE_INTEGER NewSize;
    HRESULT hr;

    hr = Transfer(TRUE, Offset, const_cast<BYTE*>(Buffer), Size, Done);

    /* The cached length follows the file after every write */
    MpLock Guard(&Lock);
    if (GetFileSizeEx(File, &NewSize))
        Length = NewSize.QuadPart;
    Position = Offset + *Done;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::GetCapabilities(
    _Out_ DWORD* Capabilities)
{
    MpLock Guard(&Lock);
    DWORD Result;

    if (Closed)
    {
        *Capabilities = 0;
        return S_OK;
    }

    Result = MFBYTESTREAM_IS_SEEKABLE | MFBYTESTREAM_DOES_NOT_USE_NETWORK;
    if (CanRead())
        Result |= MFBYTESTREAM_IS_READABLE;
    if (CanWrite())
        Result |= MFBYTESTREAM_IS_WRITABLE;
    *Capabilities = Result;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::GetLength(
    _Out_ QWORD* Result)
{
    MpLock Guard(&Lock);

    if (Closed)
        return MF_E_INVALIDREQUEST;
    *Result = Length;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::SetLength(
    _In_ QWORD NewLength)
{
    MpLock Guard(&Lock);
    FILE_END_OF_FILE_INFO End;

    if (Closed)
        return E_UNEXPECTED;
    if (!CanWrite())
        return E_FAIL;

    End.EndOfFile.QuadPart = static_cast<LONGLONG>(NewLength);
    if (!SetFileInformationByHandle(File, FileEndOfFileInfo, &End, sizeof(End)))
        return HRESULT_FROM_WIN32(GetLastError());

    /* Windows either pulls the position back or takes the new length, never both; writes catch the length up */
    if (Position > NewLength)
        Position = NewLength;
    else
        Length = NewLength;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::GetCurrentPosition(
    _Out_ QWORD* Result)
{
    MpLock Guard(&Lock);

    *Result = Position;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::SetCurrentPosition(
    _In_ QWORD NewPosition)
{
    MpLock Guard(&Lock);

    Position = NewPosition;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::IsEndOfStream(
    _Out_ BOOL* EndOfStream)
{
    MpLock Guard(&Lock);

    if (Closed)
        return MF_E_INVALIDREQUEST;
    *EndOfStream = Position >= Length;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::Read(
    _Out_writes_bytes_to_(Size, *Done) BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    QWORD Offset;

    {
        MpLock Guard(&Lock);

        if (Closed)
            return MF_E_INVALIDREQUEST;
        if (!CanRead())
            return E_ACCESSDENIED;
        Offset = Position;
    }

    return ReadAt(Offset, Buffer, Size, Done);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::BeginRead(
    _Out_writes_bytes_(Size) BYTE* Buffer,
    _In_ ULONG Size,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    QWORD Offset;

    {
        MpLock Guard(&Lock);

        if (Closed)
            return MF_E_INVALIDREQUEST;
        if (Callback == nullptr)
            return E_INVALIDARG;
        if (!CanRead())
            return E_ACCESSDENIED;

        /* The position moves when the request is made, not when it completes */
        Offset = Position;
        Position += Size;
    }

    return MpQueueStreamIo(static_cast<IMFByteStream*>(this), this, FALSE, Offset, Buffer, Size, Callback, State);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::EndRead(
    _In_ IMFAsyncResult* Result,
    _Out_ ULONG* Done)
{
    return MpEndStreamIo(Result, Done);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::Write(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ ULONG Size,
    _Out_ ULONG* Done)
{
    QWORD Offset;

    {
        MpLock Guard(&Lock);

        if (Closed)
            return MF_E_INVALIDREQUEST;
        if (!CanWrite())
            return E_ACCESSDENIED;
        Offset = Position;
    }

    return WriteAt(Offset, Buffer, Size, Done);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::BeginWrite(
    _In_reads_bytes_(Size) const BYTE* Buffer,
    _In_ ULONG Size,
    _In_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    QWORD Offset;

    {
        MpLock Guard(&Lock);

        if (Closed)
            return MF_E_INVALIDREQUEST;
        if (Callback == nullptr)
            return E_INVALIDARG;
        if (!CanWrite())
            return E_ACCESSDENIED;

        Offset = Position;
        Position += Size;
    }

    return MpQueueStreamIo(static_cast<IMFByteStream*>(this), this, TRUE, Offset, const_cast<BYTE*>(Buffer), Size,
                           Callback, State);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::EndWrite(
    _In_ IMFAsyncResult* Result,
    _Out_ ULONG* Done)
{
    return MpEndStreamIo(Result, Done);
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::Seek(
    _In_ MFBYTESTREAM_SEEK_ORIGIN Origin,
    _In_ LONGLONG Offset,
    _In_ DWORD SeekFlags,
    _Out_opt_ QWORD* Result)
{
    MpLock Guard(&Lock);
    LONGLONG Target;

    UNREFERENCED_PARAMETER(SeekFlags);

    if (Result == nullptr)
        return E_INVALIDARG;
    if (Closed)
        return MF_E_INVALIDREQUEST;

    if (Origin == msoBegin)
        Target = Offset;
    else if (Origin == msoCurrent)
        Target = static_cast<LONGLONG>(Position) + Offset;
    else
        return E_INVALIDARG;

    if (Target < 0)
        return E_INVALIDARG;

    Position = static_cast<QWORD>(Target);
    *Result = Position;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::Flush(VOID)
{
    MpLock Guard(&Lock);

    if (Closed)
        return E_INVALIDARG;
    if (!FlushFileBuffers(File))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::Close(VOID)
{
    MpLock Guard(&Lock);

    if (Closed)
        return E_INVALIDARG;

    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;
    Closed = TRUE;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpFileStream::GetService(
    _In_ REFGUID Service,
    _In_ REFIID Riid,
    _Outptr_ LPVOID* Object)
{
    UNREFERENCED_PARAMETER(Service);
    UNREFERENCED_PARAMETER(Riid);

    if (Object == nullptr)
        return E_POINTER;
    *Object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

HRESULT
MpCreateFileStream(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS Flags,
    _In_opt_ LPCWSTR Path,
    _In_opt_ HANDLE File,
    _Outptr_ IMFByteStream** Stream)
{
    MpFileStream* Created;
    HRESULT hr;

    if (AccessMode < MF_ACCESSMODE_READ || AccessMode > MF_ACCESSMODE_READWRITE ||
        OpenMode < MF_OPENMODE_FAIL_IF_NOT_EXIST || OpenMode > MF_OPENMODE_DELETE_IF_EXIST)
    {
        return E_INVALIDARG;
    }

    Created = new (std::nothrow) MpFileStream;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(AccessMode, OpenMode, Flags, FALSE, Path, File);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Stream = Created;
    return S_OK;
}

STDAPI
MFCreateFile(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS fFlags,
    _In_ LPCWSTR pwszFileURL,
    _Out_ IMFByteStream** ppIByteStream)
{
    if (pwszFileURL == nullptr || ppIByteStream == nullptr)
        return E_POINTER;
    if (!MpIsStarted())
        return MF_E_SHUTDOWN;
    return MpCreateFileStream(AccessMode, OpenMode, fFlags, pwszFileURL, nullptr, ppIByteStream);
}

/*
 * The stream takes the handle over and closes it when it goes away, so it has to be open for overlapped I/O.
 * A handle that does not qualify is closed right away, as Windows does.
 */
EXTERN_C
HRESULT
WINAPI
MFCreateFileFromHandle(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS Flags,
    _In_ LPCWSTR Path,
    _In_ HANDLE File,
    _Out_ IMFByteStream** Stream)
{
    if (File == INVALID_HANDLE_VALUE)
        return E_INVALIDARG;
    if (Path == nullptr || Stream == nullptr)
        return E_POINTER;
    if (!MpIsStarted())
        return MF_E_SHUTDOWN;

    if (!MpIsOverlappedHandle(File))
    {
        CloseHandle(File);
        return E_INVALIDARG;
    }
    return MpCreateFileStream(AccessMode, OpenMode, Flags, Path, File, Stream);
}

STDAPI
MFCreateTempFile(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS fFlags,
    _Out_ IMFByteStream** ppIByteStream)
{
    MpFileStream* Created;
    WCHAR Path[MAX_PATH + 32];
    GUID Random;
    DWORD Length;
    HRESULT hr;

    if (ppIByteStream == nullptr)
        return E_POINTER;
    if (!MpIsStarted())
        return MF_E_SHUTDOWN;
    if (AccessMode < MF_ACCESSMODE_READ || AccessMode > MF_ACCESSMODE_READWRITE ||
        OpenMode < MF_OPENMODE_FAIL_IF_NOT_EXIST || OpenMode > MF_OPENMODE_DELETE_IF_EXIST)
    {
        return E_INVALIDARG;
    }

    Length = GetTempPathW(MAX_PATH, Path);
    if (Length == 0 || Length >= MAX_PATH)
        return HRESULT_FROM_WIN32(GetLastError());

    /* MFP, sixteen random hex digits and .TMP, like the names Windows picks */
    hr = CoCreateGuid(&Random);
    if (FAILED(hr))
        return hr;
    _snwprintf_s(Path + Length, _countof(Path) - Length, _TRUNCATE, L"MFP%08lX%08lX.TMP", Random.Data1,
                 *reinterpret_cast<const ULONG*>(&Random.Data4[4]));

    Created = new (std::nothrow) MpFileStream;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->Initialize(AccessMode, OpenMode, fFlags, TRUE, Path, nullptr);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *ppIByteStream = Created;
    return S_OK;
}

/* An MFBeginCreateFile in flight; it is also the cancel cookie */
class MpCreateFileOperation final : public IMFAsyncCallback
{
public:
    MpCreateFileOperation() : RefCount(1), AccessMode(MF_ACCESSMODE_READ), OpenMode(MF_OPENMODE_FAIL_IF_NOT_EXIST),
                              FileFlags(MF_FILEFLAGS_NONE), Path(nullptr), Next(nullptr)
    {
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        UNREFERENCED_PARAMETER(Flags);
        UNREFERENCED_PARAMETER(Queue);
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* WorkResult) override;

    LONG RefCount;
    MF_FILE_ACCESSMODE AccessMode;
    MF_FILE_OPENMODE OpenMode;
    MF_FILE_FLAGS FileFlags;
    PWSTR Path;
    RxComPtr<IMFAsyncResult> Result;
    RxComPtr<IMFByteStream> Stream;
    MpCreateFileOperation* Next;

private:
    ~MpCreateFileOperation()
    {
        CoTaskMemFree(Path);
    }
};

RX_IMPLEMENT_REFCOUNT(MpCreateFileOperation)

/* Finished operations wait here for MFEndCreateFile, found by their result */
static SRWLOCK MpCreateFileListLock = SRWLOCK_INIT;
static MpCreateFileOperation* MpCreateFileList;

HRESULT
STDMETHODCALLTYPE
MpCreateFileOperation::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback))
    {
        *ppvObject = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
STDMETHODCALLTYPE
MpCreateFileOperation::Invoke(
    _In_ IMFAsyncResult* WorkResult)
{
    HRESULT hr;

    UNREFERENCED_PARAMETER(WorkResult);

    hr = MpCreateFileStream(AccessMode, OpenMode, FileFlags, Path, nullptr, Stream.Put());

    AddRef();
    AcquireSRWLockExclusive(&MpCreateFileListLock);
    Next = MpCreateFileList;
    MpCreateFileList = this;
    ReleaseSRWLockExclusive(&MpCreateFileListLock);

    Result->SetStatus(hr);
    RtwqInvokeCallback(reinterpret_cast<IRtwqAsyncResult*>(Result.Get()));
    return S_OK;
}

STDAPI
MFBeginCreateFile(
    _In_ MF_FILE_ACCESSMODE AccessMode,
    _In_ MF_FILE_OPENMODE OpenMode,
    _In_ MF_FILE_FLAGS fFlags,
    _In_ LPCWSTR pwszFilePath,
    _In_ IMFAsyncCallback* pCallback,
    _In_ IUnknown* pState,
    _Out_ IUnknown** ppCancelCookie)
{
    MpCreateFileOperation* Operation;
    IRtwqAsyncResult* Result;
    SIZE_T Size;
    HRESULT hr;

    if (pwszFilePath == nullptr || pCallback == nullptr)
        return E_POINTER;
    if (!MpIsStarted())
        return MF_E_SHUTDOWN;

    if (ppCancelCookie != nullptr)
        *ppCancelCookie = nullptr;

    Operation = new (std::nothrow) MpCreateFileOperation;
    if (Operation == nullptr)
        return E_OUTOFMEMORY;

    Size = (wcslen(pwszFilePath) + 1) * sizeof(WCHAR);
    Operation->Path = static_cast<PWSTR>(CoTaskMemAlloc(Size));
    if (Operation->Path == nullptr)
    {
        Operation->Release();
        return E_OUTOFMEMORY;
    }
    memcpy(Operation->Path, pwszFilePath, Size);
    Operation->AccessMode = AccessMode;
    Operation->OpenMode = OpenMode;
    Operation->FileFlags = fFlags;

    hr = RtwqCreateAsyncResult(nullptr, reinterpret_cast<IRtwqAsyncCallback*>(pCallback), pState, &Result);
    if (SUCCEEDED(hr))
    {
        Operation->Result.Attach(reinterpret_cast<IMFAsyncResult*>(Result));
        hr = MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_IO, 0, Operation, nullptr);
    }
    if (SUCCEEDED(hr) && ppCancelCookie != nullptr)
    {
        Operation->AddRef();
        *ppCancelCookie = static_cast<IMFAsyncCallback*>(Operation);
    }
    Operation->Release();
    return hr;
}

STDAPI
MFEndCreateFile(
    _In_ IMFAsyncResult* pResult,
    _Out_ IMFByteStream** ppFile)
{
    MpCreateFileOperation** Link;
    MpCreateFileOperation* Found = nullptr;
    HRESULT hr;

    if (pResult == nullptr || ppFile == nullptr)
        return E_POINTER;

    AcquireSRWLockExclusive(&MpCreateFileListLock);
    for (Link = &MpCreateFileList; *Link != nullptr; Link = &(*Link)->Next)
    {
        if ((*Link)->Result.Get() == pResult)
        {
            Found = *Link;
            *Link = Found->Next;
            break;
        }
    }
    ReleaseSRWLockExclusive(&MpCreateFileListLock);

    if (Found == nullptr)
        return E_INVALIDARG;

    hr = pResult->GetStatus();
    if (SUCCEEDED(hr))
        *ppFile = Found->Stream.Copy();
    Found->Release();
    return hr;
}

/* The open runs to completion either way, as it does on Windows once it has started */
STDAPI
MFCancelCreateFile(
    _In_ IUnknown* pCancelCookie)
{
    if (pCancelCookie == nullptr)
        return E_POINTER;
    return S_OK;
}
