/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Byte streams, descriptors, the source resolver and the system time source
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

#include <propsys.h>

typedef HRESULT (WINAPI *PC_CREATE_FILE_FROM_HANDLE)(MF_FILE_ACCESSMODE, MF_FILE_OPENMODE, MF_FILE_FLAGS, LPCWSTR,
                                                     HANDLE, IMFByteStream**);
typedef HRESULT (WINAPI *PC_CREATE_MEMORY_STREAM)(const BYTE*, DWORD, BOOL, IStream**);
typedef HRESULT (WINAPI *PC_WRAP_STREAM)(IMFByteStream*, IMFByteStream**);
typedef HRESULT (WINAPI *PC_QUERY_BOOL)(BOOL*);
typedef HRESULT (WINAPI *PC_QUERY_NAME)(LPCWSTR, BOOL*);
typedef HRESULT (WINAPI *PC_CONVERT_URL)(LPCWSTR, LPWSTR*);

static
FARPROC
PcExport(
    _In_z_ PCSTR Name)
{
    return GetProcAddress(GetModuleHandleW(L"mfplat.dll"), Name);
}

/* The interfaces an object answers, as a list of names */
static
VOID
PcReportInterfaces(
    _In_z_ PCSTR Key,
    _In_ IUnknown* Object)
{
    static const struct
    {
        const IID* Iid;
        PCSTR Name;
    } Interfaces[] =
    {
        { &IID_IMarshal, "marshal" },
        { &IID_IAgileObject, "agile" },
        { &IID_IMFAttributes, "attributes" },
        { &IID_IMFByteStream, "bytestream" },
        { &IID_IMFGetService, "getservice" },
        { &IID_IMFByteStreamBuffering, "buffering" },
        { &IID_IMFByteStreamCacheControl, "cachecontrol" },
        { &IID_IPropertyStore, "propertystore" },
        { &IID_IStream, "stream" },
        { &IID_ISequentialStream, "sequential" },
        { &IID_IMFMediaEventGenerator, "eventgenerator" },
        { &IID_IMFStreamDescriptor, "streamdescriptor" },
        { &IID_IMFMediaTypeHandler, "typehandler" },
        { &IID_IMFPresentationDescriptor, "presentationdescriptor" },
        { &IID_IMFSourceResolver, "resolver" },
        { &IID_IMFClock, "clock" },
        { &IID_IMFPresentationTimeSource, "timesource" },
        { &IID_IMFClockStateSink, "statesink" },
        { &IID_IMFShutdown, "shutdown" },
    };
    std::string Text;
    IUnknown* Found;

    for (const auto& Each : Interfaces)
    {
        Found = nullptr;
        if (SUCCEEDED(Object->QueryInterface(*Each.Iid, reinterpret_cast<void**>(&Found))) && Found != nullptr)
        {
            Text += Text.empty() ? "" : " ";
            Text += Each.Name;
            Found->Release();
        }
    }
    PcReport(Key, "%s", Text.c_str());
}

/* Attributes of a byte stream with names and times reduced to what stays the same between runs */
static
VOID
PcReportStreamAttributes(
    _In_z_ PCSTR Key,
    _In_ IUnknown* Object)
{
    ComPtr<IMFAttributes> Attributes;
    PROPVARIANT Value;
    UINT32 Count = 0;
    UINT32 Index;
    GUID Item;
    char Name[160];
    char Text[160];

    if (FAILED(Object->QueryInterface(IID_PPV_ARGS(&Attributes))))
    {
        PcReport(Key, "none");
        return;
    }

    Attributes->GetCount(&Count);
    PcReport(Key, "count %u", Count);
    for (Index = 0; Index < Count; Index++)
    {
        PropVariantInit(&Value);
        Attributes->GetItemByIndex(Index, &Item, &Value);
        sprintf_s(Name, "%s[%u]", Key, Index);
        if (Value.vt == VT_LPWSTR && Value.pwszVal != nullptr)
        {
            PCWSTR Leaf = wcsrchr(Value.pwszVal, L'\\');

            Leaf = Leaf != nullptr ? Leaf + 1 : Value.pwszVal;
            if (_wcsnicmp(Leaf, L"MFP", 3) == 0 && wcslen(Leaf) == 23)
                Leaf = L"MFP<random>.TMP";
            WideCharToMultiByte(CP_UTF8, 0, Leaf, -1, Text, sizeof(Text), nullptr, nullptr);
            PcReport(Name, "%s string leaf \"%s\"", PcGuidName(Item).c_str(), Text);
        }
        else if (Value.vt == (VT_VECTOR | VT_UI1))
        {
            PcReport(Name, "%s blob of %lu", PcGuidName(Item).c_str(), Value.caub.cElems);
        }
        else
        {
            PcReport(Name, "%s %s", PcGuidName(Item).c_str(), PcValueText(&Value).c_str());
        }
        PropVariantClear(&Value);
    }
}

/* Finishes Begin calls and records what the callback saw */
class PcIoCallback final : public IMFAsyncCallback
{
public:
    PcIoCallback() : Done(CreateEventW(nullptr, FALSE, FALSE, nullptr)), Stream(nullptr), Write(FALSE),
                     Status(E_FAIL), Moved(0), Position(0), ObjectStatus(E_FAIL), StateSeen(nullptr)
    {
    }

    ~PcIoCallback()
    {
        CloseHandle(Done);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback))
        {
            *ppvObject = static_cast<IMFAsyncCallback*>(this);
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return 2;
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return 1;
    }

    STDMETHODIMP
    GetParameters(
        _Out_ DWORD* Flags,
        _Out_ DWORD* Queue) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ IMFAsyncResult* Result) override
    {
        ComPtr<IUnknown> Object;

        ObjectStatus = Result->GetObject(&Object);
        StateSeen = Result->GetStateNoAddRef();
        if (Stream != nullptr)
        {
            Status = Write ? Stream->EndWrite(Result, &Moved) : Stream->EndRead(Result, &Moved);
            Stream->GetCurrentPosition(&Position);
        }
        Completed = Result;
        SetEvent(Done);
        return S_OK;
    }

    BOOLEAN
    Wait(VOID)
    {
        return WaitForSingleObject(Done, 10000) == WAIT_OBJECT_0;
    }

    HANDLE Done;
    IMFByteStream* Stream;
    BOOLEAN Write;
    HRESULT Status;
    ULONG Moved;
    QWORD Position;
    HRESULT ObjectStatus;
    IUnknown* StateSeen;
    ComPtr<IMFAsyncResult> Completed;
};

static
std::wstring
PcTempPath(
    _In_z_ PCWSTR Name)
{
    WCHAR Directory[MAX_PATH];

    GetTempPathW(_countof(Directory), Directory);
    return std::wstring(Directory) + Name;
}

static
VOID
PcFileStreams(VOID)
{
    std::wstring Path = PcTempPath(L"mfplatcheck_stream.bin");
    ComPtr<IMFByteStream> Stream;
    ComPtr<IMFByteStream> Other;
    BYTE Data[100];
    BYTE Read[200];
    DWORD Capabilities;
    QWORD Position;
    QWORD Length;
    QWORD Moved;
    ULONG Count;
    BOOL End;
    HRESULT hr;
    int Index;

    for (Index = 0; Index < _countof(Data); Index++)
        Data[Index] = static_cast<BYTE>(Index);
    DeleteFileW(Path.c_str());

    PcReport("file_missing", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                       MF_FILEFLAGS_NONE, Path.c_str(), &Stream));
    PcReport("file_null_path", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                         MF_FILEFLAGS_NONE, nullptr, &Stream));
    PcReport("file_null_out", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                        MF_FILEFLAGS_NONE, Path.c_str(), nullptr));
    PcReport("file_empty_path", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                          MF_FILEFLAGS_NONE, L"", &Stream));
    PcReport("file_url", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                   MF_FILEFLAGS_NONE, L"file:///C:/Windows/win.ini", &Stream));
    PcReport("file_bad_open", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READWRITE, static_cast<MF_FILE_OPENMODE>(9),
                                                        MF_FILEFLAGS_NONE, Path.c_str(), &Stream));
    PcReport("file_access_0", "0x%08lX", MFCreateFile(static_cast<MF_FILE_ACCESSMODE>(0),
                                                        MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                                                        Path.c_str(), &Stream));
    PcReport("file_reset_missing", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_RESET_IF_EXIST,
                                                             MF_FILEFLAGS_NONE, Path.c_str(), &Stream));
    Stream.Reset();
    DeleteFileW(Path.c_str());

    hr = MFCreateFile(MF_ACCESSMODE_WRITE, MF_OPENMODE_FAIL_IF_EXIST, MF_FILEFLAGS_NONE, Path.c_str(), &Stream);
    PcReport("file_create", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    Stream->GetCapabilities(&Capabilities);
    PcReport("write_caps", "0x%08lX", Capabilities);
    PcReportInterfaces("write_interfaces", Stream.Get());
    PcReportStreamAttributes("write_attributes", Stream.Get());

    hr = Stream->Write(Data, sizeof(Data), &Count);
    Stream->GetCurrentPosition(&Position);
    Stream->GetLength(&Length);
    PcReport("write", "0x%08lX %lu pos %llu len %llu", hr, Count, Position, Length);
    Count = 77;
    hr = Stream->Read(Read, 10, &Count);
    PcReport("read_write_only", "0x%08lX %lu", hr, Count);
    PcReport("begin_read_write_only", "0x%08lX", Stream->BeginRead(Read, 10, nullptr, nullptr));
    hr = Stream->IsEndOfStream(&End);
    PcReport("eos", "0x%08lX %d", hr, End);
    hr = Stream->SetCurrentPosition(200);
    Stream->GetCurrentPosition(&Position);
    PcReport("setpos_past", "0x%08lX %llu", hr, Position);
    hr = Stream->SetLength(150);
    Stream->GetLength(&Length);
    Stream->GetCurrentPosition(&Position);
    PcReport("setlength_grow", "0x%08lX len %llu pos %llu", hr, Length, Position);
    hr = Stream->SetLength(20);
    Stream->GetLength(&Length);
    Stream->GetCurrentPosition(&Position);
    PcReport("setlength_shrink", "0x%08lX len %llu pos %llu", hr, Length, Position);
    Stream->SetCurrentPosition(10);
    hr = Stream->Write(Data, 5, &Count);
    Stream->GetLength(&Length);
    PcReport("write_middle", "0x%08lX len %llu", hr, Length);
    Stream->SetCurrentPosition(18);
    hr = Stream->Write(Data, 10, &Count);
    Stream->GetLength(&Length);
    PcReport("write_over_end", "0x%08lX len %llu", hr, Length);
    PcReport("flush", "0x%08lX", Stream->Flush());

    PcReport("second_open_read", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                           MF_FILEFLAGS_NONE, Path.c_str(), &Other));
    Other.Reset();

    PcReport("close", "0x%08lX", Stream->Close());
    PcReport("closed_write", "0x%08lX", Stream->Write(Data, 1, &Count));
    PcReport("closed_read", "0x%08lX", Stream->Read(Read, 1, &Count));
    PcReport("closed_length", "0x%08lX", Stream->GetLength(&Length));
    PcReport("closed_setlength", "0x%08lX", Stream->SetLength(5));
    PcReport("closed_getpos", "0x%08lX", Stream->GetCurrentPosition(&Position));
    PcReport("closed_setpos", "0x%08lX", Stream->SetCurrentPosition(1));
    PcReport("closed_seek", "0x%08lX", Stream->Seek(msoBegin, 0, 0, &Moved));
    PcReport("closed_eos", "0x%08lX", Stream->IsEndOfStream(&End));
    PcReport("closed_flush", "0x%08lX", Stream->Flush());
    hr = Stream->GetCapabilities(&Capabilities);
    PcReport("closed_caps", "0x%08lX 0x%08lX", hr, Capabilities);
    PcReport("closed_close", "0x%08lX", Stream->Close());
    Stream.Reset();

    PcReport("create_existing", "0x%08lX", MFCreateFile(MF_ACCESSMODE_WRITE, MF_OPENMODE_FAIL_IF_EXIST,
                                                          MF_FILEFLAGS_NONE, Path.c_str(), &Stream));
    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, Path.c_str(), &Stream);
    PcReport("open_read", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    Stream->GetCapabilities(&Capabilities);
    Stream->GetLength(&Length);
    PcReport("read_caps", "0x%08lX len %llu", Capabilities, Length);
    PcReportStreamAttributes("read_attributes", Stream.Get());
    hr = Stream->Read(Read, 10, &Count);
    PcReport("read", "0x%08lX %lu last %u", hr, Count, Read[9]);
    Moved = 99;
    hr = Stream->Seek(msoCurrent, 5, 0, &Moved);
    PcReport("seek_current", "0x%08lX %llu", hr, Moved);
    Moved = 99;
    hr = Stream->Seek(msoBegin, -5, 0, &Moved);
    PcReport("seek_negative", "0x%08lX %llu", hr, Moved);
    Moved = 99;
    hr = Stream->Seek(msoCurrent, -500, 0, &Moved);
    PcReport("seek_current_negative", "0x%08lX %llu", hr, Moved);
    Moved = 99;
    hr = Stream->Seek(static_cast<MFBYTESTREAM_SEEK_ORIGIN>(5), 0, 0, &Moved);
    PcReport("seek_bad_origin", "0x%08lX %llu", hr, Moved);
    PcReport("seek_null", "0x%08lX", Stream->Seek(msoBegin, 4, 0, nullptr));
    Moved = 99;
    hr = Stream->Seek(msoBegin, 3, MFBYTESTREAM_SEEK_FLAG_CANCEL_PENDING_IO, &Moved);
    PcReport("seek_cancel_io", "0x%08lX %llu", hr, Moved);
    Stream->SetCurrentPosition(0);
    hr = Stream->Read(Read, sizeof(Read), &Count);
    Stream->GetCurrentPosition(&Position);
    PcReport("read_all", "0x%08lX %lu pos %llu", hr, Count, Position);
    Count = 55;
    hr = Stream->Read(Read, 10, &Count);
    PcReport("read_at_end", "0x%08lX %lu", hr, Count);
    Stream->IsEndOfStream(&End);
    PcReport("read_at_end_eos", "%d", End);
    Stream->SetCurrentPosition(1000);
    Count = 55;
    hr = Stream->Read(Read, 10, &Count);
    PcReport("read_past_end", "0x%08lX %lu", hr, Count);
    Stream->SetCurrentPosition(2);
    Count = 55;
    hr = Stream->Read(Read, 0, &Count);
    PcReport("read_zero", "0x%08lX %lu", hr, Count);
    PcReport("write_read_only", "0x%08lX", Stream->Write(Data, 1, &Count));
    PcReport("setlength_read_only", "0x%08lX", Stream->SetLength(10));
    PcReport("flush_read_only", "0x%08lX", Stream->Flush());
    PcReport("begin_write_read_only", "0x%08lX", Stream->BeginWrite(Data, 1, nullptr, nullptr));

    PcReport("share_read", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                     MF_FILEFLAGS_NONE, Path.c_str(), &Other));
    Other.Reset();
    PcReport("share_write", "0x%08lX", MFCreateFile(MF_ACCESSMODE_WRITE, MF_OPENMODE_APPEND_IF_EXIST,
                                                      MF_FILEFLAGS_NONE, Path.c_str(), &Other));
    Other.Reset();
    PcReport("share_write_allowed", "0x%08lX", MFCreateFile(MF_ACCESSMODE_WRITE, MF_OPENMODE_APPEND_IF_EXIST,
                                                              MF_FILEFLAGS_ALLOW_WRITE_SHARING, Path.c_str(), &Other));
    Other.Reset();
    Stream.Reset();

    struct
    {
        PCSTR Name;
        MF_FILE_ACCESSMODE Access;
        MF_FILE_OPENMODE Open;
        MF_FILE_FLAGS Flags;
    } Modes[] =
    {
        { "mode_append", MF_ACCESSMODE_READWRITE, MF_OPENMODE_APPEND_IF_EXIST, MF_FILEFLAGS_NONE },
        { "mode_reset", MF_ACCESSMODE_READWRITE, MF_OPENMODE_RESET_IF_EXIST, MF_FILEFLAGS_NONE },
        { "mode_delete", MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE },
        { "mode_read_create", MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_EXIST, MF_FILEFLAGS_NONE },
        { "mode_nobuffering", MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NOBUFFERING },
        { "mode_flags_0x10", MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, static_cast<MF_FILE_FLAGS>(0x10) },
        { "mode_write_existing", MF_ACCESSMODE_WRITE, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE },
    };
    for (const auto& Mode : Modes)
    {
        char Name[64];

        if (Mode.Open == MF_OPENMODE_FAIL_IF_EXIST)
            DeleteFileW(Path.c_str());
        hr = MFCreateFile(Mode.Access, Mode.Open, Mode.Flags, Path.c_str(), &Stream);
        Capabilities = 0;
        Length = 0;
        Position = 0;
        if (SUCCEEDED(hr))
        {
            Stream->GetCapabilities(&Capabilities);
            Stream->GetLength(&Length);
            Stream->GetCurrentPosition(&Position);
        }
        PcReport(Mode.Name, "0x%08lX caps 0x%08lX len %llu pos %llu", hr, Capabilities, Length, Position);
        if (SUCCEEDED(hr))
        {
            sprintf_s(Name, "%s_attributes", Mode.Name);
            PcReportStreamAttributes(Name, Stream.Get());
            if (Length == 0)
                Stream->Write(Data, 28, &Count);
        }
        Stream.Reset();
    }

    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, L"C:\\Windows\\win.ini",
                      &Stream);
    PcReport("winini", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportStreamAttributes("winini_attributes", Stream.Get());
    Stream.Reset();
    DeleteFileW(Path.c_str());
}

static
VOID
PcFileAsync(VOID)
{
    std::wstring Path = PcTempPath(L"mfplatcheck_async.bin");
    ComPtr<IMFByteStream> Stream;
    PcIoCallback Callback;
    BYTE Data[64];
    BYTE Read[64] = {};
    QWORD Position;
    ULONG Count;
    HRESULT hr;
    int Index;

    for (Index = 0; Index < _countof(Data); Index++)
        Data[Index] = static_cast<BYTE>(Index + 1);

    hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, Path.c_str(),
                      &Stream);
    PcReport("async_create", "0x%08lX", hr);
    if (FAILED(hr))
        return;
    Stream->Write(Data, 28, &Count);

    Callback.Stream = Stream.Get();
    Stream->SetCurrentPosition(4);
    hr = Stream->BeginRead(Read, 10, &Callback, nullptr);
    Stream->GetCurrentPosition(&Position);
    PcReport("begin_read", "0x%08lX pos %llu", hr, Position);
    if (SUCCEEDED(hr) && Callback.Wait())
    {
        PcReport("end_read", "0x%08lX %lu pos %llu first %u object 0x%08lX", Callback.Status, Callback.Moved,
                 Callback.Position, Read[0], Callback.ObjectStatus);
    }

    Stream->SetCurrentPosition(20);
    hr = Stream->BeginRead(Read, 20, &Callback, nullptr);
    if (SUCCEEDED(hr) && Callback.Wait())
        PcReport("end_read_partial", "0x%08lX %lu pos %llu", Callback.Status, Callback.Moved, Callback.Position);

    Stream->SetCurrentPosition(1000);
    hr = Stream->BeginRead(Read, 10, &Callback, nullptr);
    PcReport("begin_read_past", "0x%08lX", hr);
    if (SUCCEEDED(hr) && Callback.Wait())
        PcReport("end_read_past", "0x%08lX %lu pos %llu", Callback.Status, Callback.Moved, Callback.Position);

    PcReport("begin_read_null", "0x%08lX", Stream->BeginRead(Read, 10, nullptr, nullptr));
    PcReport("end_read_null", "0x%08lX", Stream->EndRead(nullptr, &Count));

    Callback.Write = TRUE;
    Stream->SetCurrentPosition(2);
    hr = Stream->BeginWrite(Data, 10, &Callback, nullptr);
    Stream->GetCurrentPosition(&Position);
    PcReport("begin_write", "0x%08lX pos %llu", hr, Position);
    if (SUCCEEDED(hr) && Callback.Wait())
        PcReport("end_write", "0x%08lX %lu pos %llu", Callback.Status, Callback.Moved, Callback.Position);

    Stream->SetCurrentPosition(60);
    hr = Stream->BeginWrite(Data, 10, &Callback, nullptr);
    if (SUCCEEDED(hr) && Callback.Wait())
    {
        QWORD Length = 0;

        Stream->GetLength(&Length);
        PcReport("end_write_past", "0x%08lX %lu len %llu", Callback.Status, Callback.Moved, Length);
    }

    Stream->Close();
    Stream.Reset();
    DeleteFileW(Path.c_str());
}

static
VOID
PcFileOpens(VOID)
{
    PC_CREATE_FILE_FROM_HANDLE CreateFromHandle =
        reinterpret_cast<PC_CREATE_FILE_FROM_HANDLE>(PcExport("MFCreateFileFromHandle"));
    ComPtr<IMFByteStream> Stream;
    ComPtr<IUnknown> Cookie;
    PcIoCallback Callback;
    DWORD Capabilities;
    QWORD Length;
    BYTE Read[8];
    ULONG Count;
    HANDLE File;
    HRESULT hr;

    hr = MFCreateTempFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, &Stream);
    PcReport("temp", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Stream->GetCapabilities(&Capabilities);
        PcReport("temp_caps", "0x%08lX", Capabilities);
        PcReportInterfaces("temp_interfaces", Stream.Get());
        PcReportStreamAttributes("temp_attributes", Stream.Get());
    }
    Stream.Reset();
    PcReport("temp_read_missing", "0x%08lX", MFCreateTempFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                                MF_FILEFLAGS_NONE, &Stream));
    Stream.Reset();
    PcReport("temp_null", "0x%08lX", MFCreateTempFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                        MF_FILEFLAGS_NONE, nullptr));

    if (CreateFromHandle != nullptr)
    {
        File = CreateFileW(L"C:\\Windows\\win.ini", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
        hr = CreateFromHandle(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, nullptr, File,
                              &Stream);
        PcReport("from_handle_synchronous", "0x%08lX kept %d", hr, GetFileType(File) != FILE_TYPE_UNKNOWN);
        Stream.Reset();
        File = CreateFileW(L"C:\\Windows\\win.ini", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        hr = CreateFromHandle(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                              L"C:\\Windows\\win.ini", File, &Stream);
        PcReport("from_handle", "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            Stream->GetCapabilities(&Capabilities);
            Stream->GetLength(&Length);
            hr = Stream->Read(Read, sizeof(Read), &Count);
            PcReport("from_handle_stream", "caps 0x%08lX read 0x%08lX %lu len_nonzero %d", Capabilities, hr, Count,
                     Length != 0);
            PcReportStreamAttributes("from_handle_attributes", Stream.Get());
        }
        Stream.Reset();
        PcReport("from_handle_kept", "%d", GetFileType(File) != FILE_TYPE_UNKNOWN);
        PcReport("from_handle_invalid", "0x%08lX", CreateFromHandle(MF_ACCESSMODE_READ,
                                                                     MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                                     MF_FILEFLAGS_NONE, nullptr,
                                                                     INVALID_HANDLE_VALUE, &Stream));
        CloseHandle(File);
    }

    hr = MFBeginCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                           L"C:\\Windows\\win.ini", &Callback, nullptr, &Cookie);
    PcReport("begin_create", "0x%08lX cookie %d", hr, Cookie.Get() != nullptr);
    if (SUCCEEDED(hr) && Callback.Wait())
    {
        PcReport("begin_create_result", "0x%08lX object 0x%08lX", Callback.Completed->GetStatus(),
                 Callback.ObjectStatus);
        hr = MFEndCreateFile(Callback.Completed.Get(), &Stream);
        PcReport("end_create", "0x%08lX %d", hr, Stream.Get() != nullptr);
        Stream.Reset();
        PcReport("cancel_done", "0x%08lX", MFCancelCreateFile(Cookie.Get()));
    }
    Cookie.Reset();

    hr = MFBeginCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                           L"C:\\mfplatcheck\\none.bin", &Callback, nullptr, nullptr);
    PcReport("begin_create_missing", "0x%08lX", hr);
    if (SUCCEEDED(hr) && Callback.Wait())
    {
        PcReport("begin_create_missing_result", "0x%08lX", Callback.Completed->GetStatus());
        PcReport("end_create_missing", "0x%08lX", MFEndCreateFile(Callback.Completed.Get(), &Stream));
    }
}

static
VOID
PcStreamWrappers(VOID)
{
    PC_CREATE_MEMORY_STREAM CreateMemoryStream =
        reinterpret_cast<PC_CREATE_MEMORY_STREAM>(PcExport("MFCreateMemoryStream"));
    PC_WRAP_STREAM CreateReusable = reinterpret_cast<PC_WRAP_STREAM>(PcExport("MFCreateReusableByteStream"));
    ComPtr<IMFByteStream> ByteStream;
    ComPtr<IMFByteStream> Temp;
    ComPtr<IMFByteStream> Back;
    ComPtr<IStream> Memory;
    ComPtr<IStream> Stream;
    ComPtr<IStream> Copy;
    ComPtr<IUnknown> Unknown;
    ULARGE_INTEGER Size;
    ULARGE_INTEGER NewPosition;
    ULARGE_INTEGER CopiedRead;
    ULARGE_INTEGER CopiedWritten;
    LARGE_INTEGER Move;
    STATSTG Stat;
    BYTE Data[100];
    BYTE Read[200];
    DWORD Capabilities;
    QWORD Position;
    QWORD Length;
    QWORD Moved;
    ULONG Count;
    BOOL End;
    HRESULT hr;
    int Index;

    for (Index = 0; Index < _countof(Data); Index++)
        Data[Index] = static_cast<BYTE>(Index);

    Memory.Attach(SHCreateMemStream(Data, sizeof(Data)));
    hr = MFCreateMFByteStreamOnStream(Memory.Get(), &ByteStream);
    PcReport("on_stream", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        ByteStream->GetCapabilities(&Capabilities);
        ByteStream->GetLength(&Length);
        PcReport("on_stream_caps", "0x%08lX len %llu", Capabilities, Length);
        PcReportInterfaces("on_stream_interfaces", ByteStream.Get());
        PcReportStreamAttributes("on_stream_attributes", ByteStream.Get());
        hr = ByteStream->Read(Read, 10, &Count);
        PcReport("on_stream_read", "0x%08lX %lu", hr, Count);
        ByteStream->SetCurrentPosition(100);
        Count = 9;
        hr = ByteStream->Read(Read, 10, &Count);
        ByteStream->IsEndOfStream(&End);
        PcReport("on_stream_read_end", "0x%08lX %lu eos %d", hr, Count, End);
        hr = ByteStream->SetCurrentPosition(150);
        ByteStream->GetCurrentPosition(&Position);
        PcReport("on_stream_setpos_past", "0x%08lX %llu", hr, Position);
        Moved = 7;
        hr = ByteStream->Seek(msoBegin, -1, 0, &Moved);
        PcReport("on_stream_seek_negative", "0x%08lX %llu", hr, Moved);
        Moved = 7;
        hr = ByteStream->Seek(msoCurrent, -10, 0, &Moved);
        PcReport("on_stream_seek_back", "0x%08lX %llu", hr, Moved);
        PcReport("on_stream_seek_bad", "0x%08lX", ByteStream->Seek(static_cast<MFBYTESTREAM_SEEK_ORIGIN>(3), 0, 0,
                                                                    &Moved));
        ByteStream->SetCurrentPosition(98);
        hr = ByteStream->Write(Data, 10, &Count);
        ByteStream->GetLength(&Length);
        PcReport("on_stream_write", "0x%08lX %lu len %llu", hr, Count, Length);
        hr = ByteStream->SetLength(50);
        ByteStream->GetLength(&Length);
        ByteStream->GetCurrentPosition(&Position);
        PcReport("on_stream_setlength", "0x%08lX len %llu pos %llu", hr, Length, Position);
        PcReport("on_stream_flush", "0x%08lX", ByteStream->Flush());
        PcReport("on_stream_close", "0x%08lX", ByteStream->Close());
        ByteStream->SetCurrentPosition(0);
        PcReport("on_stream_closed_read", "0x%08lX", ByteStream->Read(Read, 1, &Count));
        ByteStream->GetCapabilities(&Capabilities);
        PcReport("on_stream_closed_caps", "0x%08lX close 0x%08lX", Capabilities, ByteStream->Close());
    }
    ByteStream.Reset();

    hr = MFCreateMFByteStreamOnStreamEx(Memory.Get(), &ByteStream);
    PcReport("on_stream_ex", "0x%08lX", hr);
    if (SUCCEEDED(hr))
        PcReportInterfaces("on_stream_ex_interfaces", ByteStream.Get());
    ByteStream.Reset();

    hr = SHCreateStreamOnFileEx(L"C:\\Windows\\win.ini", STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &Stream);
    if (SUCCEEDED(hr))
        hr = MFCreateMFByteStreamOnStream(Stream.Get(), &ByteStream);
    if (SUCCEEDED(hr))
    {
        ByteStream->GetCapabilities(&Capabilities);
        PcReport("on_file_stream_caps", "0x%08lX", Capabilities);
        PcReportStreamAttributes("on_file_stream_attributes", ByteStream.Get());
        PcReport("on_file_stream_write", "0x%08lX", ByteStream->Write(Data, 1, &Count));
    }
    ByteStream.Reset();
    Stream.Reset();

    hr = MFCreateTempFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, &Temp);
    if (FAILED(hr))
        return;
    Temp->Write(Data, sizeof(Data), &Count);
    Temp->SetCurrentPosition(0);

    hr = MFCreateStreamOnMFByteStream(Temp.Get(), &Stream);
    PcReport("stream_on", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportInterfaces("stream_on_interfaces", Stream.Get());
        ZeroMemory(&Stat, sizeof(Stat));
        hr = Stream->Stat(&Stat, STATFLAG_NONAME);
        PcReport("stream_on_stat", "0x%08lX type %lu size %llu mode 0x%lX locks %lu", hr, Stat.type,
                 Stat.cbSize.QuadPart, Stat.grfMode, Stat.grfLocksSupported);
        ZeroMemory(&Stat, sizeof(Stat));
        hr = Stream->Stat(&Stat, STATFLAG_DEFAULT);
        PcReport("stream_on_stat_name", "0x%08lX %d", hr, Stat.pwcsName != nullptr);
        CoTaskMemFree(Stat.pwcsName);
        hr = Stream->Read(Read, 10, &Count);
        PcReport("stream_on_read", "0x%08lX %lu", hr, Count);
        Move.QuadPart = -5;
        hr = Stream->Seek(Move, STREAM_SEEK_CUR, &NewPosition);
        PcReport("stream_on_seek_back", "0x%08lX %llu", hr, NewPosition.QuadPart);
        Move.QuadPart = -50;
        NewPosition.QuadPart = 99;
        hr = Stream->Seek(Move, STREAM_SEEK_CUR, &NewPosition);
        PcReport("stream_on_seek_negative", "0x%08lX %llu", hr, NewPosition.QuadPart);
        Move.QuadPart = 0;
        hr = Stream->Seek(Move, STREAM_SEEK_END, &NewPosition);
        PcReport("stream_on_seek_end", "0x%08lX %llu", hr, NewPosition.QuadPart);
        Count = 7;
        hr = Stream->Read(Read, 10, &Count);
        PcReport("stream_on_read_end", "0x%08lX %lu", hr, Count);
        Size.QuadPart = 40;
        PcReport("stream_on_setsize", "0x%08lX", Stream->SetSize(Size));
        PcReport("stream_on_commit", "0x%08lX", Stream->Commit(STGC_DEFAULT));
        PcReport("stream_on_revert", "0x%08lX", Stream->Revert());
        PcReport("stream_on_lock", "0x%08lX", Stream->LockRegion(Size, Size, 0));
        PcReport("stream_on_unlock", "0x%08lX", Stream->UnlockRegion(Size, Size, 0));
        PcReport("stream_on_clone", "0x%08lX", Stream->Clone(&Copy));
        Copy.Reset();
        Move.QuadPart = 0;
        Stream->Seek(Move, STREAM_SEEK_SET, nullptr);
        Copy.Attach(SHCreateMemStream(nullptr, 0));
        Size.QuadPart = 30;
        hr = Stream->CopyTo(Copy.Get(), Size, &CopiedRead, &CopiedWritten);
        PcReport("stream_on_copyto", "0x%08lX %llu %llu", hr, CopiedRead.QuadPart, CopiedWritten.QuadPart);
        Copy.Reset();
        PcReport("stream_on_write", "0x%08lX", Stream->Write(Data, 5, &Count));

        hr = MFCreateMFByteStreamOnStream(Stream.Get(), &Back);
        PcReport("stream_on_round_trip", "0x%08lX same %d", hr, Back.Get() == Temp.Get());
        Back.Reset();
    }
    Stream.Reset();

    PcReport("stream_on_ex_attributes", "0x%08lX", MFCreateStreamOnMFByteStreamEx(Temp.Get(),
                                                                                   IID_PPV_ARGS(&Unknown)));
    hr = MFCreateStreamOnMFByteStreamEx(Temp.Get(), IID_PPV_ARGS(&Stream));
    PcReport("stream_on_ex", "0x%08lX", hr);
    Stream.Reset();

    hr = MFCreateMFByteStreamWrapper(Temp.Get(), &ByteStream);
    PcReport("wrapper", "0x%08lX same %d", hr, ByteStream.Get() == Temp.Get());
    if (SUCCEEDED(hr))
    {
        ByteStream->GetCapabilities(&Capabilities);
        PcReport("wrapper_caps", "0x%08lX", Capabilities);
        PcReportInterfaces("wrapper_interfaces", ByteStream.Get());
        PcReportStreamAttributes("wrapper_attributes", ByteStream.Get());
    }
    ByteStream.Reset();

    if (CreateReusable != nullptr)
    {
        hr = CreateReusable(Temp.Get(), &ByteStream);
        PcReport("reusable", "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            ByteStream->GetCapabilities(&Capabilities);
            PcReport("reusable_caps", "0x%08lX", Capabilities);
        }
        ByteStream.Reset();
    }
    Temp.Reset();

    if (CreateMemoryStream == nullptr)
        return;

    for (Index = 0; Index < 2; Index++)
    {
        BYTE Source[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
        char Name[64];

        hr = CreateMemoryStream(Source, sizeof(Source), Index, &Stream);
        sprintf_s(Name, "memory_%d", Index);
        PcReport(Name, "0x%08lX", hr);
        if (FAILED(hr))
            continue;

        Source[0] = 99;
        sprintf_s(Name, "memory_%d_interfaces", Index);
        PcReportInterfaces(Name, Stream.Get());
        hr = Stream->Read(Read, 4, &Count);
        sprintf_s(Name, "memory_%d_read", Index);
        PcReport(Name, "0x%08lX %lu first %u", hr, Count, Read[0]);
        Count = 77;
        hr = Stream->Write(Data, 3, &Count);
        sprintf_s(Name, "memory_%d_write", Index);
        PcReport(Name, "0x%08lX %lu", hr, Count);
        ZeroMemory(&Stat, sizeof(Stat));
        hr = Stream->Stat(&Stat, STATFLAG_NONAME);
        sprintf_s(Name, "memory_%d_stat", Index);
        PcReport(Name, "0x%08lX size %llu type %lu mode 0x%lX", hr, Stat.cbSize.QuadPart, Stat.type, Stat.grfMode);
        Size.QuadPart = 3;
        sprintf_s(Name, "memory_%d_setsize", Index);
        PcReport(Name, "0x%08lX", Stream->SetSize(Size));
        Move.QuadPart = 20;
        NewPosition.QuadPart = 5;
        hr = Stream->Seek(Move, STREAM_SEEK_SET, &NewPosition);
        sprintf_s(Name, "memory_%d_seek_past", Index);
        PcReport(Name, "0x%08lX %llu", hr, NewPosition.QuadPart);
        Move.QuadPart = 0;
        hr = Stream->Seek(Move, STREAM_SEEK_END, &NewPosition);
        sprintf_s(Name, "memory_%d_seek_end", Index);
        PcReport(Name, "0x%08lX %llu", hr, NewPosition.QuadPart);
        Count = 7;
        hr = Stream->Read(Read, 4, &Count);
        sprintf_s(Name, "memory_%d_read_end", Index);
        PcReport(Name, "0x%08lX %lu", hr, Count);
        Move.QuadPart = 8;
        Stream->Seek(Move, STREAM_SEEK_SET, nullptr);
        Count = 77;
        hr = Stream->Write(Data, 5, &Count);
        Stream->Stat(&Stat, STATFLAG_NONAME);
        sprintf_s(Name, "memory_%d_write_end", Index);
        PcReport(Name, "0x%08lX %lu size %llu", hr, Count, Stat.cbSize.QuadPart);
        sprintf_s(Name, "memory_%d_commit", Index);
        PcReport(Name, "0x%08lX", Stream->Commit(STGC_DEFAULT));
        sprintf_s(Name, "memory_%d_clone", Index);
        PcReport(Name, "0x%08lX", Stream->Clone(&Copy));
        Copy.Reset();
        Stream.Reset();
    }
}

static
ComPtr<IMFMediaType>
PcVideoType(
    _In_ REFGUID Subtype,
    _In_ UINT32 Width,
    _In_ UINT32 Height)
{
    ComPtr<IMFMediaType> Type;

    if (FAILED(MFCreateMediaType(&Type)))
        return Type;
    Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Type->SetGUID(MF_MT_SUBTYPE, Subtype);
    if (Width != 0)
        MFSetAttributeSize(Type.Get(), MF_MT_FRAME_SIZE, Width, Height);
    return Type;
}

static
VOID
PcDescriptors(VOID)
{
    ComPtr<IMFMediaType> First = PcVideoType(MFVideoFormat_NV12, 64, 32);
    ComPtr<IMFMediaType> Second = PcVideoType(MFVideoFormat_YUY2, 0, 0);
    ComPtr<IMFMediaType> Query;
    ComPtr<IMFMediaType> Got;
    ComPtr<IMFStreamDescriptor> Descriptor;
    ComPtr<IMFStreamDescriptor> Other;
    ComPtr<IMFStreamDescriptor> Got2;
    ComPtr<IMFMediaTypeHandler> Handler;
    ComPtr<IMFMediaTypeHandler> Handler2;
    ComPtr<IMFPresentationDescriptor> Presentation;
    ComPtr<IMFPresentationDescriptor> Clone;
    ComPtr<IMFPresentationDescriptor> Read;
    IMFMediaType* Types[2];
    IMFStreamDescriptor* Streams[2];
    IMFMediaType* Closest;
    BYTE* Blob = nullptr;
    DWORD Size = 0;
    DWORD Count;
    DWORD Identifier;
    DWORD Items;
    BOOL Selected;
    GUID Major;
    HRESULT hr;

    if (First == nullptr || Second == nullptr)
    {
        PcReport("media_types", "unavailable");
        return;
    }

    Types[0] = First.Get();
    Types[1] = Second.Get();
    PcReport("sd_no_types", "0x%08lX", MFCreateStreamDescriptor(5, 0, Types, &Descriptor));
    PcReport("sd_null_types", "0x%08lX", MFCreateStreamDescriptor(5, 1, nullptr, &Descriptor));
    hr = MFCreateStreamDescriptor(7, 2, Types, &Descriptor);
    PcReport("sd", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportInterfaces("sd_interfaces", Descriptor.Get());
    Descriptor->GetStreamIdentifier(&Identifier);
    PcReport("sd_id", "%lu", Identifier);
    hr = Descriptor->GetMediaTypeHandler(&Handler);
    Descriptor->GetMediaTypeHandler(&Handler2);
    PcReport("handler", "0x%08lX same %d", hr, Handler.Get() == Handler2.Get());
    PcReportInterfaces("handler_interfaces", Handler.Get());
    Handler->GetMediaTypeCount(&Count);
    PcReport("handler_count", "%lu", Count);
    hr = Handler->GetMajorType(&Major);
    PcReport("handler_major", "0x%08lX %s", hr, PcGuidName(Major).c_str());
    PcReport("handler_current_none", "0x%08lX", Handler->GetCurrentMediaType(&Got));
    hr = Handler->GetMediaTypeByIndex(1, &Got);
    PcReport("handler_index", "0x%08lX same %d", hr, Got.Get() == Second.Get());
    Got.Reset();
    PcReport("handler_index_past", "0x%08lX", Handler->GetMediaTypeByIndex(2, &Got));

    struct
    {
        PCSTR Name;
        ComPtr<IMFMediaType> Type;
    } Offers[] =
    {
        { "supported_partial", PcVideoType(MFVideoFormat_NV12, 0, 0) },
        { "supported_exact", PcVideoType(MFVideoFormat_NV12, 64, 32) },
        { "supported_other_size", PcVideoType(MFVideoFormat_NV12, 64, 64) },
        { "supported_other_subtype", PcVideoType(MFVideoFormat_RGB32, 0, 0) },
        { "supported_superset", PcVideoType(MFVideoFormat_NV12, 64, 32) },
        { "supported_major_only", nullptr },
        { "supported_empty", nullptr },
    };
    Offers[4].Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFCreateMediaType(&Offers[5].Type);
    Offers[5].Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    MFCreateMediaType(&Offers[6].Type);
    for (const auto& Offer : Offers)
    {
        Closest = reinterpret_cast<IMFMediaType*>(1);
        hr = Handler->IsMediaTypeSupported(Offer.Type.Get(), &Closest);
        PcReport(Offer.Name, "0x%08lX closest %d", hr, Closest != nullptr);
    }
    PcReport("supported_null", "0x%08lX", Handler->IsMediaTypeSupported(nullptr, nullptr));

    MFCreateMediaType(&Query);
    Query->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    PcReport("set_current_audio", "0x%08lX", Handler->SetCurrentMediaType(Query.Get()));
    hr = Handler->GetMajorType(&Major);
    PcReport("handler_major_after", "0x%08lX %s", hr, PcGuidName(Major).c_str());
    PcReport("set_current", "0x%08lX", Handler->SetCurrentMediaType(Offers[4].Type.Get()));
    hr = Handler->GetCurrentMediaType(&Got);
    PcReport("get_current", "0x%08lX same %d", hr, Got.Get() == Offers[4].Type.Get());
    Got.Reset();
    PcReport("set_current_null", "0x%08lX", Handler->SetCurrentMediaType(nullptr));
    Descriptor->SetString(MF_SD_LANGUAGE, L"en");

    hr = MFCreatePresentationDescriptor(0, nullptr, &Presentation);
    Count = 99;
    if (SUCCEEDED(hr))
        Presentation->GetStreamDescriptorCount(&Count);
    PcReport("pd_empty", "0x%08lX count %lu", hr, Count);
    Presentation.Reset();

    hr = MFCreateStreamDescriptor(9, 1, &Types[1], &Other);
    if (FAILED(hr))
        return;
    Streams[0] = Descriptor.Get();
    Streams[1] = Other.Get();
    hr = MFCreatePresentationDescriptor(2, Streams, &Presentation);
    PcReport("pd", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportInterfaces("pd_interfaces", Presentation.Get());
    hr = Presentation->GetStreamDescriptorByIndex(0, &Selected, &Got2);
    PcReport("pd_index", "0x%08lX selected %d same %d", hr, Selected, Got2.Get() == Descriptor.Get());
    Got2.Reset();
    PcReport("pd_index_past", "0x%08lX", Presentation->GetStreamDescriptorByIndex(5, &Selected, &Got2));
    PcReport("pd_select", "0x%08lX", Presentation->SelectStream(1));
    PcReport("pd_select_past", "0x%08lX", Presentation->SelectStream(5));
    PcReport("pd_deselect", "0x%08lX", Presentation->DeselectStream(0));
    PcReport("pd_deselect_past", "0x%08lX", Presentation->DeselectStream(5));
    Presentation->SetUINT64(MF_PD_DURATION, 12345);

    hr = Presentation->Clone(&Clone);
    PcReport("pd_clone", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Clone->GetStreamDescriptorByIndex(0, &Selected, &Got2);
        PcReport("pd_clone_stream", "same %d selected %d", Got2.Get() == Descriptor.Get(), Selected);
        Got2.Reset();
        Clone->GetStreamDescriptorByIndex(1, &Selected, &Got2);
        PcReport("pd_clone_stream1", "selected %d", Selected);
        Got2.Reset();
        PcReportAttributes("pd_clone_attributes", Clone.Get());
    }

    hr = MFSerializePresentationDescriptor(Presentation.Get(), &Size, &Blob);
    PcReport("pd_serialize", "0x%08lX %lu", hr, Size);
    if (FAILED(hr))
        return;
    PcReport("pd_serialized", "%s", PcHex(Blob, Size).c_str());

    hr = MFDeserializePresentationDescriptor(Size, Blob, &Read);
    PcReport("pd_deserialize", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        Read->GetStreamDescriptorCount(&Count);
        PcReport("pd_deserialize_count", "%lu", Count);
        PcReportAttributes("pd_deserialize_attributes", Read.Get());
        for (DWORD Index = 0; Index < Count; Index++)
        {
            char Name[64];

            Read->GetStreamDescriptorByIndex(Index, &Selected, &Got2);
            Got2->GetStreamIdentifier(&Identifier);
            Got2->GetMediaTypeHandler(&Handler2);
            Handler2->GetMediaTypeCount(&Items);
            hr = Handler2->GetCurrentMediaType(&Got);
            sprintf_s(Name, "pd_deserialize_stream%lu", Index);
            PcReport(Name, "id %lu selected %d types %lu current 0x%08lX", Identifier, Selected,
                     static_cast<ULONG>(Items), hr);
            if (SUCCEEDED(hr))
            {
                sprintf_s(Name, "pd_deserialize_stream%lu_current", Index);
                PcReportAttributes(Name, Got.Get());
            }
            sprintf_s(Name, "pd_deserialize_stream%lu_attributes", Index);
            PcReportAttributes(Name, Got2.Get());
            Got.Reset();
            Got2.Reset();
            Handler2.Reset();
        }
    }
    Read.Reset();
    PcReport("pd_deserialize_short", "0x%08lX", MFDeserializePresentationDescriptor(Size - 1, Blob, &Read));
    PcReport("pd_deserialize_header", "0x%08lX", MFDeserializePresentationDescriptor(4, Blob, &Read));
    CoTaskMemFree(Blob);

    hr = MFCreatePresentationDescriptor(1, &Streams[1], &Clone);
    if (SUCCEEDED(hr) && SUCCEEDED(MFSerializePresentationDescriptor(Clone.Get(), &Size, &Blob)))
    {
        PcReport("pd_serialized_plain", "%s", PcHex(Blob, Size).c_str());
        CoTaskMemFree(Blob);
    }

    typedef HRESULT (WINAPI *PC_PROTECT)(IMFStreamDescriptor*, REFGUID);
    PC_PROTECT Protect = reinterpret_cast<PC_PROTECT>(PcExport("MFStreamDescriptorProtectMediaType"));

    if (Protect != nullptr && SUCCEEDED(MFCreateStreamDescriptor(3, 2, Types, &Other)))
    {
        Other->GetMediaTypeHandler(&Handler2);
        Handler2->SetCurrentMediaType(Second.Get());
        PcReport("protect", "0x%08lX", Protect(Other.Get(), MFVideoFormat_RGB32));
        for (DWORD Index = 0; Index < 2; Index++)
        {
            char Name[64];

            Handler2->GetMediaTypeByIndex(Index, &Got);
            sprintf_s(Name, "protect_type%lu", Index);
            PcReport(Name, "same %d", Got.Get() == Types[Index]);
            PcReportAttributes(Name, Got.Get());
            Got.Reset();
        }
        Handler2->GetCurrentMediaType(&Got);
        PcReport("protect_current", "same %d", Got.Get() == Second.Get());
    }
}

/* A short silent PCM WAV file the in-box WAV source can open */
static
VOID
PcWriteWave(
    _In_z_ PCWSTR Path)
{
    BYTE Header[44] = {};
    BYTE Silence[8000] = {};
    DWORD Written;
    HANDLE File;

    memcpy(Header, "RIFF", 4);
    *reinterpret_cast<DWORD*>(Header + 4) = 36 + sizeof(Silence);
    memcpy(Header + 8, "WAVEfmt ", 8);
    *reinterpret_cast<DWORD*>(Header + 16) = 16;
    *reinterpret_cast<WORD*>(Header + 20) = WAVE_FORMAT_PCM;
    *reinterpret_cast<WORD*>(Header + 22) = 1;
    *reinterpret_cast<DWORD*>(Header + 24) = 8000;
    *reinterpret_cast<DWORD*>(Header + 28) = 16000;
    *reinterpret_cast<WORD*>(Header + 32) = 2;
    *reinterpret_cast<WORD*>(Header + 34) = 16;
    memcpy(Header + 36, "data", 4);
    *reinterpret_cast<DWORD*>(Header + 40) = sizeof(Silence);

    File = CreateFileW(Path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    WriteFile(File, Header, sizeof(Header), &Written, nullptr);
    WriteFile(File, Silence, sizeof(Silence), &Written, nullptr);
    CloseHandle(File);
}

/* What a resolve produced, shut down afterwards */
static
VOID
PcReportResolved(
    _In_z_ PCSTR Key,
    _In_ HRESULT Status,
    _In_ MF_OBJECT_TYPE Type,
    _Inout_ ComPtr<IUnknown>& Object)
{
    ComPtr<IMFMediaSource> Source;
    ComPtr<IMFPresentationDescriptor> Presentation;
    DWORD Streams = 0;

    if (Object != nullptr && SUCCEEDED(Object.As(&Source)))
    {
        if (SUCCEEDED(Source->CreatePresentationDescriptor(&Presentation)))
            Presentation->GetStreamDescriptorCount(&Streams);
        Source->Shutdown();
    }
    PcReport(Key, "0x%08lX type %d streams %lu", Status, SUCCEEDED(Status) ? Type : -1, Streams);
    Object.Reset();
}

static
VOID
PcResolver(VOID)
{
    std::wstring Wave = PcTempPath(L"mfplatcheck_resolve.wav");
    std::wstring Unknown = PcTempPath(L"mfplatcheck_resolve.qqq");
    ComPtr<IMFSourceResolver> Resolver;
    ComPtr<IMFByteStream> Stream;
    ComPtr<IUnknown> Object;
    ComPtr<IUnknown> Cookie;
    ComPtr<IStream> Memory;
    PcIoCallback Callback;
    MF_OBJECT_TYPE Type;
    HRESULT hr;

    PcWriteWave(Wave.c_str());
    CopyFileW(Wave.c_str(), Unknown.c_str(), FALSE);

    hr = MFCreateSourceResolver(&Resolver);
    PcReport("resolver", "0x%08lX", hr);
    if (FAILED(hr))
        return;
    PcReportInterfaces("resolver_interfaces", Resolver.Get());

    struct
    {
        PCSTR Name;
        PCWSTR Url;
        DWORD Flags;
    } Urls[] =
    {
        { "url_wave", Wave.c_str(), MF_RESOLUTION_MEDIASOURCE },
        { "url_wave_bytestream", Wave.c_str(), MF_RESOLUTION_BYTESTREAM },
        { "url_wave_both", Wave.c_str(), MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM },
        { "url_wave_no_flags", Wave.c_str(), 0 },
        { "url_bad_scheme", L"mfplatcheck://x", MF_RESOLUTION_MEDIASOURCE },
        { "url_missing", L"C:\\mfplatcheck\\none.wav", MF_RESOLUTION_MEDIASOURCE },
        { "url_unknown_extension", Unknown.c_str(), MF_RESOLUTION_MEDIASOURCE },
        { "url_unknown_extension_any", Unknown.c_str(),
          MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE },
    };
    for (const auto& Each : Urls)
    {
        Type = static_cast<MF_OBJECT_TYPE>(77);
        hr = Resolver->CreateObjectFromURL(Each.Url, Each.Flags, nullptr, &Type, &Object);
        PcReportResolved(Each.Name, hr, Type, Object);
    }
    PcReport("url_null", "0x%08lX", Resolver->CreateObjectFromURL(nullptr, MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                                                   &Object));

    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, Wave.c_str(), &Stream);
    if (SUCCEEDED(hr))
    {
        Type = static_cast<MF_OBJECT_TYPE>(77);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), nullptr, MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_wave", hr, Type, Object);
        Stream->SetCurrentPosition(0);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), nullptr, MF_RESOLUTION_BYTESTREAM, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_wave_as_bytestream", hr, Type, Object);
        Stream->SetCurrentPosition(0);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), nullptr, 0, nullptr, &Type, &Object);
        PcReportResolved("bs_wave_no_flags", hr, Type, Object);
        Stream->SetCurrentPosition(0);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), nullptr,
                                                  MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_wave_both", hr, Type, Object);
        Stream->SetCurrentPosition(0);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), L"x.qqq",
                                                  MF_RESOLUTION_MEDIASOURCE |
                                                  MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                                                  nullptr, &Type, &Object);
        PcReportResolved("bs_wave_any_content", hr, Type, Object);
    }
    Stream.Reset();

    Memory.Attach(SHCreateMemStream(nullptr, 0));
    if (SUCCEEDED(MFCreateMFByteStreamOnStream(Memory.Get(), &Stream)))
    {
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), nullptr, MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_no_name", hr, Type, Object);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), L"x.zzz", MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_unknown_extension", hr, Type, Object);
        hr = Resolver->CreateObjectFromByteStream(Stream.Get(), L"x.wav", MF_RESOLUTION_MEDIASOURCE, nullptr, &Type,
                                                  &Object);
        PcReportResolved("bs_empty_wave", hr, Type, Object);
    }
    Stream.Reset();
    PcReport("bs_null", "0x%08lX", Resolver->CreateObjectFromByteStream(nullptr, L"x.wav", MF_RESOLUTION_MEDIASOURCE,
                                                                         nullptr, &Type, &Object));

    hr = Resolver->BeginCreateObjectFromURL(Wave.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &Cookie, &Callback,
                                            nullptr);
    PcReport("begin_url", "0x%08lX cookie %d", hr, Cookie.Get() != nullptr);
    if (SUCCEEDED(hr) && Callback.Wait())
    {
        PcReport("begin_url_result", "0x%08lX object 0x%08lX", Callback.Completed->GetStatus(),
                 Callback.ObjectStatus);
        hr = Resolver->EndCreateObjectFromURL(Callback.Completed.Get(), &Type, &Object);
        PcReportResolved("end_url", hr, Type, Object);
        hr = Resolver->EndCreateObjectFromURL(Callback.Completed.Get(), &Type, &Object);
        PcReportResolved("end_url_again", hr, Type, Object);
        PcReport("cancel_done", "0x%08lX", Resolver->CancelObjectCreation(Cookie.Get()));
    }
    Cookie.Reset();
    hr = Resolver->BeginCreateObjectFromURL(L"mfplatcheck://x", MF_RESOLUTION_MEDIASOURCE, nullptr, nullptr,
                                            &Callback, nullptr);
    PcReport("begin_bad_scheme", "0x%08lX", hr);
    if (SUCCEEDED(hr) && Callback.Wait())
        PcReport("begin_bad_scheme_result", "0x%08lX", Callback.Completed->GetStatus());
    PcReport("cancel_null", "0x%08lX", Resolver->CancelObjectCreation(nullptr));

    DeleteFileW(Wave.c_str());
    DeleteFileW(Unknown.c_str());
}

static
VOID
PcReportStrings(
    _In_z_ PCSTR Key,
    _In_ HRESULT Status,
    _In_ const PROPVARIANT* Value)
{
    std::string Text;
    char Narrow[256];
    ULONG Index;

    for (Index = 0; Value->vt == (VT_VECTOR | VT_LPWSTR) && Index < Value->calpwstr.cElems; Index++)
    {
        WideCharToMultiByte(CP_UTF8, 0, Value->calpwstr.pElems[Index], -1, Narrow, sizeof(Narrow), nullptr, nullptr);
        Text += " ";
        Text += Narrow;
    }
    PcReport(Key, "0x%08lX vt 0x%X count %lu:%s", Status, Value->vt, Value->calpwstr.cElems, Text.c_str());
}

static
VOID
PcHandlers(VOID)
{
    PC_QUERY_BOOL HasSchemes = reinterpret_cast<PC_QUERY_BOOL>(PcExport("MFHasLocallyRegisteredSchemeHandlers"));
    PC_QUERY_BOOL HasByteStreams =
        reinterpret_cast<PC_QUERY_BOOL>(PcExport("MFHasLocallyRegisteredByteStreamHandlers"));
    PC_QUERY_NAME IsScheme = reinterpret_cast<PC_QUERY_NAME>(PcExport("MFIsLocallyRegisteredSchemeHandler"));
    PC_QUERY_NAME IsMimeType = reinterpret_cast<PC_QUERY_NAME>(PcExport("MFIsLocallyRegisteredMimeType"));
    PC_CONVERT_URL UrlFromPath = reinterpret_cast<PC_CONVERT_URL>(PcExport("MFCreateURLFromPath"));
    PC_CONVERT_URL PathFromUrl = reinterpret_cast<PC_CONVERT_URL>(PcExport("MFCreatePathFromURL"));
    ComPtr<IMFActivate> Activate;
    PROPVARIANT Value;
    BOOL Result;
    HRESULT hr;

    if (HasSchemes == nullptr || HasByteStreams == nullptr || IsScheme == nullptr || IsMimeType == nullptr ||
        FAILED(MFCreateTransformActivate(&Activate)))
    {
        PcReport("handlers", "unavailable");
        return;
    }

    Result = 7;
    hr = HasSchemes(&Result);
    PcReport("has_schemes", "0x%08lX %d", hr, Result);
    Result = 7;
    hr = HasByteStreams(&Result);
    PcReport("has_bytestreams", "0x%08lX %d", hr, Result);
    PcReport("register_scheme", "0x%08lX", MFRegisterLocalSchemeHandler(L"zzq:", Activate.Get()));
    PcReport("register_scheme_null", "0x%08lX", MFRegisterLocalSchemeHandler(nullptr, Activate.Get()));
    PcReport("register_scheme_no_activate", "0x%08lX", MFRegisterLocalSchemeHandler(L"zzq:", nullptr));
    PcReport("register_bytestream", "0x%08lX", MFRegisterLocalByteStreamHandler(L".zzq", L"video/zzq",
                                                                                 Activate.Get()));
    PcReport("register_bytestream_nulls", "0x%08lX", MFRegisterLocalByteStreamHandler(nullptr, nullptr,
                                                                                       Activate.Get()));
    PcReport("register_bytestream_extension", "0x%08lX", MFRegisterLocalByteStreamHandler(L".zzr", nullptr,
                                                                                           Activate.Get()));
    PcReport("register_bytestream_no_activate", "0x%08lX", MFRegisterLocalByteStreamHandler(L".zzs", nullptr,
                                                                                             nullptr));
    Result = 7;
    hr = HasSchemes(&Result);
    PcReport("has_schemes_after", "0x%08lX %d", hr, Result);
    Result = 7;
    hr = HasByteStreams(&Result);
    PcReport("has_bytestreams_after", "0x%08lX %d", hr, Result);

    for (PCWSTR Name : { L"zzq:", L"ZZQ:", L"zzq", L"http:" })
    {
        char Key[64];

        Result = 7;
        hr = IsScheme(Name, &Result);
        sprintf_s(Key, "is_scheme_%ls", Name);
        PcReport(Key, "0x%08lX %d", hr, Result);
    }
    for (PCWSTR Name : { L"video/zzq", L"VIDEO/ZZQ", L".zzq", L"video/mp4" })
    {
        char Key[64];

        Result = 7;
        hr = IsMimeType(Name, &Result);
        sprintf_s(Key, "is_mime_%ls", Name);
        PcReport(Key, "0x%08lX %d", hr, Result);
    }

    PropVariantInit(&Value);
    hr = MFGetSupportedSchemes(&Value);
    PcReportStrings("schemes", hr, &Value);
    PropVariantClear(&Value);
    hr = MFGetSupportedMimeTypes(&Value);
    PcReportStrings("mime_types", hr, &Value);
    PropVariantClear(&Value);

    if (UrlFromPath == nullptr || PathFromUrl == nullptr)
        return;

    for (PCWSTR Each : { L"C:\\Windows\\win.ini", L"file:///C:/Windows/win.ini", L"file://C:/x y.txt",
                         L"C:\\x y#1.txt", L"\\\\server\\share\\a.mp4", L"http://x/y", L"relative\\a.mp4", L"" })
    {
        LPWSTR Converted = nullptr;
        char Key[96];

        hr = UrlFromPath(Each, &Converted);
        sprintf_s(Key, "url_from(%ls)", Each);
        PcReport(Key, "0x%08lX %ls", hr, Converted != nullptr ? Converted : L"-");
        CoTaskMemFree(Converted);
        Converted = nullptr;
        hr = PathFromUrl(Each, &Converted);
        sprintf_s(Key, "path_from(%ls)", Each);
        PcReport(Key, "0x%08lX %ls", hr, Converted != nullptr ? Converted : L"-");
        CoTaskMemFree(Converted);
    }
}

static
VOID
PcTimeSource(VOID)
{
    ComPtr<IMFPresentationTimeSource> Source;
    ComPtr<IMFClockStateSink> Sink;
    ComPtr<IMFClock> Clock;
    MFCLOCK_PROPERTIES Properties;
    MFCLOCK_STATE State;
    LONGLONG ClockTime;
    MFTIME SystemTime;
    MFTIME Now;
    DWORD Value;
    HRESULT hr;

    hr = MFCreateSystemTimeSource(&Source);
    PcReport("timesource", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportInterfaces("timesource_interfaces", Source.Get());
    Source->GetClockCharacteristics(&Value);
    PcReport("timesource_characteristics", "0x%lX", Value);
    Value = 7;
    hr = Source->GetContinuityKey(&Value);
    PcReport("timesource_key", "0x%08lX %lu", hr, Value);
    hr = Source->GetState(0, &State);
    PcReport("timesource_state", "0x%08lX %d", hr, State);
    ZeroMemory(&Properties, sizeof(Properties));
    hr = Source->GetProperties(&Properties);
    PcReport("timesource_properties", "0x%08lX rate %llu id %s flags 0x%lX frequency %llu tolerance %lu jitter %lu",
             hr, Properties.qwCorrelationRate, PcGuidName(Properties.guidClockId).c_str(), Properties.dwClockFlags,
             Properties.qwClockFrequency, Properties.dwClockTolerance, Properties.dwClockJitter);
    hr = Source->GetCorrelatedTime(0, &ClockTime, &SystemTime);
    PcReport("timesource_time_invalid", "0x%08lX clock %lld", hr, ClockTime);

    hr = Source->GetUnderlyingClock(&Clock);
    PcReport("timesource_underlying", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        PcReportInterfaces("underlying_interfaces", Clock.Get());
        Clock->GetClockCharacteristics(&Value);
        PcReport("underlying_characteristics", "0x%lX", Value);
        hr = Clock->GetState(0, &State);
        PcReport("underlying_state", "0x%08lX %d", hr, State);
        hr = Clock->GetCorrelatedTime(0, &ClockTime, &SystemTime);
        PcReport("underlying_time", "0x%08lX same %d", hr, ClockTime == SystemTime);
    }

    if (FAILED(Source.As(&Sink)))
        return;

    MFTIME Start = MFGetSystemTime();

    PcReport("start", "0x%08lX", Sink->OnClockStart(Start, 1000000));
    Source->GetState(0, &State);
    Source->GetCorrelatedTime(0, &ClockTime, &Now);
    PcReport("start_state", "%d near %d", State, ClockTime >= 1000000 && ClockTime - 1000000 < 50000000);
    PcReport("pause", "0x%08lX", Sink->OnClockPause(Now));
    Source->GetState(0, &State);
    Source->GetCorrelatedTime(0, &ClockTime, &SystemTime);
    PcReport("pause_state", "%d frozen %d", State, ClockTime == 1000000 + (Now - Start));
    PcReport("pause_again", "0x%08lX", Sink->OnClockPause(Now));
    PcReport("restart", "0x%08lX", Sink->OnClockRestart(Now));
    Source->GetState(0, &State);
    PcReport("restart_state", "%d", State);
    PcReport("restart_again", "0x%08lX", Sink->OnClockRestart(Now));
    PcReport("set_rate", "0x%08lX", Sink->OnClockSetRate(Now, 2.0f));
    PcReport("set_rate_zero", "0x%08lX", Sink->OnClockSetRate(Now, 0.0f));
    PcReport("set_rate_negative", "0x%08lX", Sink->OnClockSetRate(Now, -1.0f));
    PcReport("stop", "0x%08lX", Sink->OnClockStop(Now));
    Source->GetState(0, &State);
    Source->GetCorrelatedTime(0, &ClockTime, &SystemTime);
    PcReport("stop_state", "%d clock %lld", State, ClockTime);
    PcReport("stop_again", "0x%08lX", Sink->OnClockStop(Now));
    PcReport("pause_stopped", "0x%08lX", Sink->OnClockPause(Now));
    PcReport("restart_stopped", "0x%08lX", Sink->OnClockRestart(Now));
    PcReport("start_current", "0x%08lX", Sink->OnClockStart(Now, PRESENTATION_CURRENT_POSITION));
    Source->GetCorrelatedTime(0, &ClockTime, &SystemTime);
    PcReport("start_current_time", "small %d", ClockTime >= 0 && ClockTime < 50000000);
}

VOID
PcRunByteStreams(VOID)
{
    ComPtr<IMFByteStream> Late;
    HRESULT hr;

    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    PcReport("startup", "0x%08lX", hr);

    PcFileStreams();
    PcFileAsync();
    PcFileOpens();
    PcStreamWrappers();
    PcDescriptors();
    PcHandlers();
    PcTimeSource();
    PcResolver();

    if (SUCCEEDED(hr))
        MFShutdown();
    PcReport("after_shutdown", "0x%08lX", MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                                        MF_FILEFLAGS_NONE, L"C:\\Windows\\win.ini", &Late));
}
