/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Platform startup, helpers, collections, property stores and the private exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

typedef ULONG PC_GET_ULONG(VOID);
typedef BOOL PC_GET_BOOL(VOID);
typedef BOOL PC_IS_FEATURE_ENABLED(ULONG Feature);
typedef PVOID PC_HEAP_ALLOC(SIZE_T Size, ULONG Flags, PCSTR File, int Line, int Type);
typedef VOID PC_HEAP_FREE(PVOID Block);
typedef HRESULT PC_GET_RANDOM(BYTE* Buffer, DWORD Size);
typedef HRESULT PC_SET_ALIGNMENT(DWORD Alignment);
typedef HRESULT PC_APPEND_COLLECTION(IMFCollection* Destination, IMFCollection* Source);
typedef HRESULT PC_CREATE_PROPERTY_STORE(IPropertyStore** Store);
typedef HRESULT PC_PROPVARIANT_TO_STREAM(IStream* Stream, const PROPVARIANT* Value);
typedef HRESULT PC_PROPVARIANT_FROM_STREAM(IStream* Stream, PROPVARIANT* Value);
typedef HRESULT PC_CREATE_PROPVARIANT(PROPVARIANT* Value, VARTYPE Type, const VOID* Data, DWORD Size);
typedef HRESULT PC_COPY_PROPVARIANT(PROPVARIANT* Destination, const PROPVARIANT* Source, VARTYPE Type);
typedef HRESULT PC_DESTROY_PROPVARIANT(PROPVARIANT* Value);
typedef HRESULT PC_GET_CONFIG_DWORD(DWORD Area, PCWSTR Name, DWORD* Value);
typedef HRESULT PC_COMPARE_SOCKADDR(const SOCKADDR_STORAGE* Left, const SOCKADDR_STORAGE* Right);
typedef HRESULT PC_SET_SOCKADDR_ANY(USHORT Family, SOCKADDR_STORAGE* Address);
typedef HRESULT PC_GET_PLUGIN_CONTROL(IMFPluginControl** Control);

static
FARPROC
PcMiscProc(
    _In_z_ PCSTR Name)
{
    return GetProcAddress(GetModuleHandleW(L"mfplat.dll"), Name);
}

#define PC_PROC(Type, Name) reinterpret_cast<Type*>(PcMiscProc(Name))

static
VOID
PcMiscStartup(VOID)
{
    PC_GET_ULONG* GetVersion = PC_PROC(PC_GET_ULONG, "MFGetPlatformVersion");
    PC_GET_ULONG* GetFlags = PC_PROC(PC_GET_ULONG, "MFGetPlatformFlags");
    PC_IS_FEATURE_ENABLED* IsFeatureEnabled = PC_PROC(PC_IS_FEATURE_ENABLED, "MFIsFeatureEnabled");
    static const struct
    {
        ULONG Version;
        DWORD Flags;
    } Starts[] =
    {
        { 0x00030000, MFSTARTUP_FULL },
        { 0x00020071, MFSTARTUP_FULL },
        { MF_VERSION, MFSTARTUP_NOSOCKET },
        { 0x00010070, MFSTARTUP_FULL },
        { 0x00000000, 4 },
        { MF_VERSION, 0xFFFFFFF0 },
        { MF_VERSION, MFSTARTUP_FULL },
    };
    char Name[64];
    ULONG Index;
    ULONG Started = 0;
    HRESULT hr;

    if (GetVersion == nullptr || GetFlags == nullptr || IsFeatureEnabled == nullptr)
    {
        PcReport("exports", "missing");
        return;
    }

    PcReport("initial", "version 0x%08lX flags 0x%08lX feature0 %d", GetVersion(), GetFlags(), IsFeatureEnabled(0));
    for (Index = 0; Index < _countof(Starts); Index++)
    {
        hr = MFStartup(Starts[Index].Version, Starts[Index].Flags);
        if (SUCCEEDED(hr))
            Started++;
        sprintf_s(Name, "start_%08lX_%lX", Starts[Index].Version, Starts[Index].Flags);
        PcReport(Name, "0x%08lX version 0x%08lX flags 0x%08lX features %d %d %d", hr, GetVersion(), GetFlags(),
                 IsFeatureEnabled(0), IsFeatureEnabled(1), IsFeatureEnabled(77));
    }

    /* Each start counts once, and the extra shutdowns are harmless */
    while (Started-- > 0)
        MFShutdown();
    PcReport("put_after_shutdown", "0x%08lX", MFPutWorkItem2(MFASYNC_CALLBACK_QUEUE_STANDARD, 0, nullptr, nullptr));
    PcReport("extra_shutdown", "0x%08lX", MFShutdown());
    PcReport("after", "version 0x%08lX flags 0x%08lX", GetVersion(), GetFlags());
}

static
VOID
PcMiscHelpers(VOID)
{
    PC_GET_BOOL* BigEndian = PC_PROC(PC_GET_BOOL, "MFPlatformBigEndian");
    PC_GET_BOOL* LittleEndian = PC_PROC(PC_GET_BOOL, "MFPlatformLittleEndian");
    PC_HEAP_ALLOC* HeapAllocate = PC_PROC(PC_HEAP_ALLOC, "MFHeapAlloc");
    PC_HEAP_FREE* HeapRelease = PC_PROC(PC_HEAP_FREE, "MFHeapFree");
    PC_GET_RANDOM* GetRandom = PC_PROC(PC_GET_RANDOM, "MFGetRandomNumber");
    PC_SET_ALIGNMENT* SetAlignment = PC_PROC(PC_SET_ALIGNMENT, "MFSetMinimumMemoryAlignment");
    static const LONGLONG Values[] =
    {
        0, 1, -1, 3, -3, 7, 10000000, -10000000, 0x7FFFFFFF, 0x100000000LL, 0x7FFFFFFFFFFFFFFFLL,
        static_cast<LONGLONG>(0x8000000000000000ULL), 0x123456789ABCDEFLL,
    };
    LARGE_INTEGER Counter;
    LARGE_INTEGER Frequency;
    LONGLONG Expected;
    LONGLONG Now;
    std::string Line;
    BYTE Random[16];
    PBYTE Block;
    char Text[64];
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Data;
    DWORD Max;

    if (BigEndian != nullptr && LittleEndian != nullptr)
        PcReport("endian", "big %d little %d", BigEndian(), LittleEndian());

    if (HeapAllocate != nullptr && HeapRelease != nullptr)
    {
        Block = static_cast<PBYTE>(HeapAllocate(32, HEAP_ZERO_MEMORY, __FILE__, __LINE__, 0));
        PcReport("heap", "%d %s", Block != nullptr, Block != nullptr ? PcHex(Block, 8).c_str() : "");
        HeapRelease(Block);
        HeapRelease(nullptr);
    }

    if (GetRandom != nullptr)
    {
        PcReport("random_null", "0x%08lX", GetRandom(nullptr, 4));
        PcReport("random_zero", "0x%08lX", GetRandom(Random, 0));
        PcReport("random", "0x%08lX", GetRandom(Random, sizeof(Random)));
    }

    /* (a * b + d) / c across signs, rounding and overflow */
    for (LONGLONG A : Values)
    {
        Line.clear();
        for (LONGLONG B : { 1LL, -1LL, 3LL, 10000000LL, 0x7FFFFFFFFFFFFFFFLL })
        {
            for (LONGLONG C : { 1LL, 2LL, -2LL, 3LL, 0LL, 10000000LL })
            {
                for (LONGLONG D : { 0LL, 1LL, -1LL, 5LL })
                {
                    sprintf_s(Text, " %llX", MFllMulDiv(A, B, C, D));
                    Line += Text;
                }
            }
        }
        sprintf_s(Text, "muldiv_%llX", A);
        PcReport(Text, "%s", Line.c_str());
    }

    /* The system time is the performance counter in 100ns units, without an offset */
    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Counter);
    Now = MFGetSystemTime();
    Expected = MFllMulDiv(Counter.QuadPart, 10000000, Frequency.QuadPart, 0);
    PcReport("system_time_near_counter", "%d", Now >= Expected && Now - Expected < 10000000);

    if (SetAlignment != nullptr)
    {
        for (ULONG Each : { 0UL, 1UL, 100UL, 4096UL })
        {
            sprintf_s(Text, "alignment_%lu", Each);
            PcReport(Text, "0x%08lX", SetAlignment(Each));
            Buffer.Reset();
            if (Each == 4096 && SUCCEEDED(MFCreateMemoryBuffer(64, &Buffer)) &&
                SUCCEEDED(Buffer->Lock(&Data, &Max, nullptr)))
            {
                PcReport("alignment_applied", "%d", (reinterpret_cast<ULONG_PTR>(Data) & 4095) == 0);
                Buffer->Unlock();
            }
        }
        SetAlignment(0);
    }

}

static
VOID
PcMiscCollections(VOID)
{
    PC_APPEND_COLLECTION* Append = PC_PROC(PC_APPEND_COLLECTION, "MFAppendCollection");
    ComPtr<IMFCollection> Collection;
    ComPtr<IMFCollection> Other;
    ComPtr<IMFAttributes> Element;
    ComPtr<IUnknown> Unknown;
    DWORD Count;
    HRESULT hr;

    PcReport("collection_null", "0x%08lX", MFCreateCollection(nullptr));
    hr = MFCreateCollection(&Collection);
    PcReport("collection", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReport("collection_marshal", "0x%08lX", Collection->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("collection_agile", "0x%08lX", Collection->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();

    MFCreateAttributes(&Element, 0);
    Count = 77;
    hr = Collection->GetElementCount(&Count);
    PcReport("count_empty", "0x%08lX %lu", hr, Count);
    PcReport("get_empty", "0x%08lX", Collection->GetElement(0, &Unknown));
    PcReport("add_null", "0x%08lX", Collection->AddElement(nullptr));
    PcReport("add", "0x%08lX", Collection->AddElement(Element.Get()));
    hr = Collection->GetElement(0, &Unknown);
    PcReport("get_null_element", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    hr = Collection->GetElement(1, &Unknown);
    PcReport("get_element", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    PcReport("get_past", "0x%08lX", Collection->GetElement(2, &Unknown));
    PcReport("insert_past", "0x%08lX", Collection->InsertElementAt(5, Element.Get()));
    Collection->GetElementCount(&Count);
    PcReport("count_after_insert_past", "%lu", Count);
    hr = Collection->GetElement(4, &Unknown);
    PcReport("get_gap", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    PcReport("insert_front", "0x%08lX", Collection->InsertElementAt(0, Element.Get()));
    hr = Collection->RemoveElement(0, &Unknown);
    PcReport("remove", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    PcReport("remove_past", "0x%08lX", Collection->RemoveElement(50, &Unknown));
    Collection->GetElementCount(&Count);
    PcReport("count", "%lu", Count);

    if (Append != nullptr && SUCCEEDED(MFCreateCollection(&Other)))
    {
        Other->AddElement(Element.Get());
        Other->AddElement(nullptr);
        PcReport("append_null", "0x%08lX 0x%08lX", Append(nullptr, Other.Get()), Append(Collection.Get(), nullptr));
        PcReport("append", "0x%08lX", Append(Collection.Get(), Other.Get()));
        Collection->GetElementCount(&Count);
        PcReport("count_appended", "%lu", Count);
    }

    PcReport("remove_all", "0x%08lX", Collection->RemoveAllElements());
    Collection->GetElementCount(&Count);
    PcReport("count_cleared", "%lu", Count);
}

static
VOID
PcMiscPropertyStore(VOID)
{
    PC_CREATE_PROPERTY_STORE* Create = PC_PROC(PC_CREATE_PROPERTY_STORE, "CreatePropertyStore");
    static const IID* Interfaces[] =
    {
        &IID_IPropertyStore, &IID_INamedPropertyStore, &IID_IPersistStream, &IID_IPersist, &IID_IMarshal,
        &IID_IAgileObject, &IID_IPropertyStoreCache, &IID_IPropertyStoreCapabilities, &IID_IMFAttributes,
        &IID_IPersistSerializedPropStorage,
    };
    ComPtr<IPropertyStore> Store;
    ComPtr<INamedPropertyStore> Named;
    ComPtr<IUnknown> Unknown;
    PROPERTYKEY Key;
    PROPERTYKEY Second;
    PROPVARIANT Value;
    char Name[64];
    DWORD Count;
    ULONG Index;
    HRESULT hr;

    if (Create == nullptr)
        return;

    PcReport("store_null", "0x%08lX", Create(nullptr));
    hr = Create(&Store);
    PcReport("store", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    for (Index = 0; Index < _countof(Interfaces); Index++)
    {
        sprintf_s(Name, "store_qi_%lu", Index);
        PcReport(Name, "0x%08lX", Store->QueryInterface(*Interfaces[Index], &Unknown));
        Unknown.Reset();
    }

    Key.fmtid = MF_MT_MAJOR_TYPE;
    Key.pid = 3;
    Second.fmtid = MF_MT_SUBTYPE;
    Second.pid = 1;
    Count = 77;
    hr = Store->GetCount(&Count);
    PcReport("store_count_empty", "0x%08lX %lu", hr, Count);
    PropVariantInit(&Value);
    Value.vt = VT_UI4;
    hr = Store->GetValue(Key, &Value);
    PcReport("store_get_missing", "0x%08lX vt %u", hr, Value.vt);
    PropVariantClear(&Value);
    hr = Store->GetAt(0, &Key);
    PcReport("store_getat_empty", "0x%08lX", hr);

    InitPropVariantFromUInt32(5, &Value);
    PcReport("store_set", "0x%08lX", Store->SetValue(Key, Value));
    InitPropVariantFromString(L"text", &Value);
    PcReport("store_set_string", "0x%08lX", Store->SetValue(Second, Value));
    PropVariantClear(&Value);
    InitPropVariantFromUInt32(6, &Value);
    PcReport("store_overwrite", "0x%08lX", Store->SetValue(Key, Value));
    Store->GetCount(&Count);
    PcReport("store_count", "%lu", Count);
    for (Index = 0; Index < Count + 1; Index++)
    {
        PROPERTYKEY At = {};

        hr = Store->GetAt(Index, &At);
        sprintf_s(Name, "store_at_%lu", Index);
        PcReport(Name, "0x%08lX %s %lu", hr, PcGuidName(At.fmtid).c_str(), At.pid);
    }
    PropVariantInit(&Value);
    hr = Store->GetValue(Key, &Value);
    PcReport("store_get", "0x%08lX %s", hr, PcValueText(&Value).c_str());
    PropVariantClear(&Value);
    PcReport("store_commit", "0x%08lX", Store->Commit());

    PropVariantInit(&Value);
    PcReport("store_set_empty", "0x%08lX", Store->SetValue(Key, Value));
    Store->GetCount(&Count);
    PcReport("store_count_after_empty", "%lu", Count);

    if (SUCCEEDED(Store.As(&Named)))
    {
        BSTR Text = nullptr;

        InitPropVariantFromInt32(-4, &Value);
        PcReport("named_set", "0x%08lX", Named->SetNamedValue(L"Alpha", Value));
        PcReport("named_set_null", "0x%08lX", Named->SetNamedValue(nullptr, Value));
        PropVariantClear(&Value);
        hr = Named->GetNamedValue(L"alpha", &Value);
        PcReport("named_get_case", "0x%08lX %s", hr, PcValueText(&Value).c_str());
        PropVariantClear(&Value);
        hr = Named->GetNamedValue(L"Beta", &Value);
        PcReport("named_get_missing", "0x%08lX %s", hr, PcValueText(&Value).c_str());
        Named->GetNameCount(&Count);
        PcReport("named_count", "%lu", Count);
        hr = Named->GetNameAt(0, &Text);
        PcReport("named_at", "0x%08lX %ls", hr, Text != nullptr ? Text : L"(null)");
        SysFreeString(Text);
        Text = nullptr;
        PcReport("named_at_past", "0x%08lX", Named->GetNameAt(5, &Text));
    }
}

static
VOID
PcMiscPropVariants(VOID)
{
    PC_PROPVARIANT_TO_STREAM* ToStream = PC_PROC(PC_PROPVARIANT_TO_STREAM, "PropVariantToStream");
    PC_PROPVARIANT_FROM_STREAM* FromStream = PC_PROC(PC_PROPVARIANT_FROM_STREAM, "PropVariantFromStream");
    PC_CREATE_PROPVARIANT* CreateValue = PC_PROC(PC_CREATE_PROPVARIANT, "CreatePropVariant");
    PC_COPY_PROPVARIANT* CopyValue = PC_PROC(PC_COPY_PROPVARIANT, "CopyPropVariant");
    PC_DESTROY_PROPVARIANT* DestroyValue = PC_PROC(PC_DESTROY_PROPVARIANT, "DestroyPropVariant");
    static const BYTE Bytes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    std::vector<PROPVARIANT> Values;
    ComPtr<IStream> Stream;
    ComPtr<IMFAttributes> Unknown;
    PROPVARIANT Value;
    PROPVARIANT Read;
    LARGE_INTEGER Zero = {};
    STATSTG Stat;
    BYTE Data[512];
    ULONG Done;
    char Name[64];
    UINT32 Index;
    HRESULT hr;

    if (ToStream == nullptr || FromStream == nullptr)
        return;

    PropVariantInit(&Value);
    Values.push_back(Value);
    Value.vt = VT_NULL;
    Values.push_back(Value);
    InitPropVariantFromUInt32(0x11223344, &Value);
    Values.push_back(Value);
    InitPropVariantFromUInt64(0x1122334455667788ULL, &Value);
    Values.push_back(Value);
    InitPropVariantFromInt16(-2, &Value);
    Values.push_back(Value);
    InitPropVariantFromBoolean(TRUE, &Value);
    Values.push_back(Value);
    InitPropVariantFromDouble(2.5, &Value);
    Values.push_back(Value);
    InitPropVariantFromCLSID(MFMediaType_Video, &Value);
    Values.push_back(Value);
    InitPropVariantFromString(L"wide", &Value);
    Values.push_back(Value);
    InitPropVariantFromBuffer(Bytes, 5, &Value);
    Values.push_back(Value);
    PropVariantInit(&Value);
    Value.vt = VT_BLOB;
    Value.blob.cbSize = 3;
    Value.blob.pBlobData = static_cast<BYTE*>(CoTaskMemAlloc(3));
    memcpy(Value.blob.pBlobData, Bytes, 3);
    Values.push_back(Value);
    PropVariantInit(&Value);
    Value.vt = VT_LPSTR;
    Value.pszVal = static_cast<LPSTR>(CoTaskMemAlloc(6));
    memcpy(Value.pszVal, "ascii", 6);
    Values.push_back(Value);
    InitPropVariantFromUInt32Vector(reinterpret_cast<const ULONG*>(Bytes), 3, &Value);
    Values.push_back(Value);
    PropVariantInit(&Value);
    Value.vt = VT_FILETIME;
    Value.filetime.dwLowDateTime = 0x01020304;
    Value.filetime.dwHighDateTime = 0x05060708;
    Values.push_back(Value);
    PropVariantInit(&Value);
    Value.vt = VT_BSTR;
    Value.bstrVal = SysAllocString(L"bstr");
    Values.push_back(Value);
    PropVariantInit(&Value);
    Value.vt = VT_I1;
    Value.cVal = -5;
    Values.push_back(Value);

    PcReport("to_stream_null", "0x%08lX 0x%08lX", ToStream(nullptr, &Values[2]), FromStream(nullptr, &Value));
    for (Index = 0; Index < Values.size(); Index++)
    {
        Stream.Attach(SHCreateMemStream(nullptr, 0));
        hr = ToStream(Stream.Get(), &Values[Index]);
        Stream->Stat(&Stat, STATFLAG_NONAME);
        Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
        Done = 0;
        Stream->Read(Data, sizeof(Data), &Done);
        sprintf_s(Name, "to_stream_vt%u", Values[Index].vt);
        PcReport(Name, "0x%08lX %s", hr, PcHex(Data, Done).c_str());

        Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
        PropVariantInit(&Read);
        hr = FromStream(Stream.Get(), &Read);
        sprintf_s(Name, "from_stream_vt%u", Values[Index].vt);
        PcReport(Name, "0x%08lX vt %u same %d", hr, Read.vt, PropVariantCompareEx(Read, Values[Index], PVCU_DEFAULT,
                                                                                       PVCF_DEFAULT) == 0);
        PropVariantClear(&Read);
    }

    MFCreateAttributes(&Unknown, 0);
    PropVariantInit(&Value);
    Value.vt = VT_UNKNOWN;
    Value.punkVal = Unknown.Get();
    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = ToStream(Stream.Get(), &Value);
    Stream->Stat(&Stat, STATFLAG_NONAME);
    PcReport("to_stream_unknown", "0x%08lX %llu", hr, Stat.cbSize.QuadPart);

    Stream.Attach(SHCreateMemStream(Bytes, 1));
    PropVariantInit(&Read);
    PcReport("from_stream_short", "0x%08lX", FromStream(Stream.Get(), &Read));
    Stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>("\x13\x00\x01"), 3));
    PcReport("from_stream_short_value", "0x%08lX", FromStream(Stream.Get(), &Read));
    Stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>("\x0e\x00\x01\x02"), 4));
    PcReport("from_stream_decimal", "0x%08lX", FromStream(Stream.Get(), &Read));
    PropVariantClear(&Read);

    if (CreateValue != nullptr)
    {
        UINT32 Number = 0x01020304;

        PropVariantInit(&Read);
        hr = CreateValue(&Read, VT_UI4, &Number, sizeof(Number));
        PcReport("create_ui4", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CreateValue(&Read, VT_LPWSTR, L"made", 10);
        PcReport("create_string", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CreateValue(&Read, VT_VECTOR | VT_UI1, Bytes, 4);
        PcReport("create_blob", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CreateValue(&Read, VT_CLSID, &MFMediaType_Audio, sizeof(GUID));
        PcReport("create_guid", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CreateValue(&Read, VT_UI4, &Number, 2);
        PcReport("create_short", "0x%08lX vt %u", hr, Read.vt);
        PropVariantClear(&Read);
    }

    if (CopyValue != nullptr)
    {
        PropVariantInit(&Read);
        hr = CopyValue(&Read, &Values[2], VT_UI4);
        PcReport("copy_same", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CopyValue(&Read, &Values[2], VT_UI8);
        PcReport("copy_convert", "0x%08lX %s", hr, PcValueText(&Read).c_str());
        PropVariantClear(&Read);
        hr = CopyValue(&Read, &Values[8], VT_UI4);
        PcReport("copy_bad_convert", "0x%08lX vt %u", hr, Read.vt);
        PropVariantClear(&Read);
        PcReport("copy_null", "0x%08lX", CopyValue(nullptr, &Values[2], VT_UI4));
    }

    if (DestroyValue != nullptr)
    {
        PropVariantCopy(&Read, &Values[8]);
        hr = DestroyValue(&Read);
        PcReport("destroy", "0x%08lX vt %u", hr, Read.vt);
    }

    for (PROPVARIANT& Each : Values)
        PropVariantClear(&Each);
}

static
VOID
PcMiscPlatformQueries(VOID)
{
    PC_GET_CONFIG_DWORD* GetConfigDword = PC_PROC(PC_GET_CONFIG_DWORD, "MFGetConfigurationDWORD");
    PC_COMPARE_SOCKADDR* CompareAddress = PC_PROC(PC_COMPARE_SOCKADDR, "MFCompareSockaddrAddresses");
    PC_SET_SOCKADDR_ANY* SetAny = PC_PROC(PC_SET_SOCKADDR_ANY, "MFSetSockaddrAny");
    PC_GET_PLUGIN_CONTROL* GetPluginControl = PC_PROC(PC_GET_PLUGIN_CONTROL, "MFGetPluginControl");
    ComPtr<IMFPluginControl> Control;
    ComPtr<IMFPluginControl2> Control2;
    ComPtr<IMFPluginControl> Again;
    SOCKADDR_STORAGE Left;
    SOCKADDR_STORAGE Right;
    CLSID Clsid;
    LPWSTR Selector;
    char Name[64];
    DWORD Value;
    DWORD Area;
    DWORD Type;
    DWORD Index;
    HRESULT hr;

    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (GetConfigDword != nullptr)
    {
        for (Area = 0; Area < 4; Area++)
        {
            Value = 77;
            hr = GetConfigDword(Area, L"ReactXNoSuchValue", &Value);
            sprintf_s(Name, "config_dword_%lu", Area);
            PcReport(Name, "0x%08lX %lu", hr, Value);
        }
    }

    if (SetAny != nullptr && CompareAddress != nullptr)
    {
        memset(&Left, 0xCC, sizeof(Left));
        hr = SetAny(AF_INET, &Left);
        PcReport("sockaddr_any4", "0x%08lX %s", hr, PcHex(&Left, sizeof(SOCKADDR_IN)).c_str());
        memset(&Right, 0xCC, sizeof(Right));
        hr = SetAny(AF_INET6, &Right);
        PcReport("sockaddr_any6", "0x%08lX %s", hr, PcHex(&Right, sizeof(SOCKADDR_IN6)).c_str());
        PcReport("sockaddr_any_bad", "0x%08lX", SetAny(77, &Right));
        PcReport("sockaddr_compare_diff", "0x%08lX", CompareAddress(&Left, &Right));
        PcReport("sockaddr_compare_same", "0x%08lX", CompareAddress(&Left, &Left));
        Right = Left;
        reinterpret_cast<SOCKADDR_IN*>(&Right)->sin_port = _byteswap_ushort(80);
        PcReport("sockaddr_compare_port", "0x%08lX", CompareAddress(&Left, &Right));
        reinterpret_cast<SOCKADDR_IN*>(&Right)->sin_addr.s_addr = _byteswap_ulong(0x7F000001);
        PcReport("sockaddr_compare_addr", "0x%08lX", CompareAddress(&Left, &Right));
    }

    MFShutdown();
    if (GetPluginControl == nullptr)
        return;

    PcReport("plugin_null", "0x%08lX", GetPluginControl(nullptr));
    hr = GetPluginControl(&Control);
    PcReport("plugin", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    GetPluginControl(&Again);
    PcReport("plugin_same", "%d", Again.Get() == Control.Get());
    PcReport("plugin2", "0x%08lX", Control.As(&Control2));

    for (Type = 0; Type < 4; Type++)
    {
        for (Index = 0; Index < 256; Index++)
        {
            Selector = nullptr;
            hr = Control->GetPreferredClsidByIndex(Type, Index, &Selector, &Clsid);
            sprintf_s(Name, "preferred_%lu_%lu", Type, Index);
            if (FAILED(hr))
            {
                PcReport(Name, "0x%08lX", hr);
                break;
            }
            PcReport(Name, "%ls %s", Selector != nullptr ? Selector : L"(null)", PcGuidName(Clsid).c_str());
            CoTaskMemFree(Selector);
        }
        for (Index = 0; Index < 256; Index++)
        {
            hr = Control->GetDisabledByIndex(Type, Index, &Clsid);
            sprintf_s(Name, "disabled_%lu_%lu", Type, Index);
            if (FAILED(hr))
            {
                PcReport(Name, "0x%08lX", hr);
                break;
            }
            PcReport(Name, "%s", PcGuidName(Clsid).c_str());
        }
    }

    hr = Control->GetPreferredClsid(MF_Plugin_Type_MFT, L"{0000000A-0000-0010-8000-00AA00389B71}", &Clsid);
    PcReport("preferred_lookup", "0x%08lX %s", hr, SUCCEEDED(hr) ? PcGuidName(Clsid).c_str() : "");
    hr = Control->GetPreferredClsid(MF_Plugin_Type_MFT, L"{0000000a-0000-0010-8000-00aa00389b71}", &Clsid);
    PcReport("preferred_lookup_case", "0x%08lX", hr);
    PcReport("preferred_missing", "0x%08lX", Control->GetPreferredClsid(MF_Plugin_Type_MFT, L"nothing", &Clsid));
    PcReport("preferred_bad_type", "0x%08lX", Control->GetPreferredClsid(9, L"nothing", &Clsid));
    PcReport("disabled_query", "0x%08lX", Control->IsDisabled(MF_Plugin_Type_MFT, MFMediaType_Video));
    PcReport("disabled_bad_type", "0x%08lX", Control->IsDisabled(9, MFMediaType_Video));

    /* In-process changes, undone right after */
    PcReport("set_preferred", "0x%08lX", Control->SetPreferredClsid(MF_Plugin_Type_MFT, L"ReactXSelector",
                                                                      &MFMediaType_Audio));
    hr = Control->GetPreferredClsid(MF_Plugin_Type_MFT, L"ReactXSelector", &Clsid);
    PcReport("get_set_preferred", "0x%08lX %s", hr, SUCCEEDED(hr) ? PcGuidName(Clsid).c_str() : "");
    PcReport("clear_preferred", "0x%08lX", Control->SetPreferredClsid(MF_Plugin_Type_MFT, L"ReactXSelector",
                                                                        nullptr));
    PcReport("get_cleared", "0x%08lX", Control->GetPreferredClsid(MF_Plugin_Type_MFT, L"ReactXSelector", &Clsid));
    PcReport("set_disabled", "0x%08lX", Control->SetDisabled(MF_Plugin_Type_MFT, MFMediaType_Audio, TRUE));
    PcReport("is_set_disabled", "0x%08lX", Control->IsDisabled(MF_Plugin_Type_MFT, MFMediaType_Audio));
    PcReport("clear_disabled", "0x%08lX", Control->SetDisabled(MF_Plugin_Type_MFT, MFMediaType_Audio, FALSE));
    PcReport("is_cleared_disabled", "0x%08lX", Control->IsDisabled(MF_Plugin_Type_MFT, MFMediaType_Audio));
    if (Control2 != nullptr)
    {
        PcReport("policy_bad", "0x%08lX", Control2->SetPolicy(static_cast<MF_PLUGIN_CONTROL_POLICY>(7)));
        PcReport("policy", "0x%08lX", Control2->SetPolicy(MF_PLUGIN_CONTROL_POLICY_USE_ALL_PLUGINS));
    }
}

static
VOID
PcMiscExtensionActivate(VOID)
{
    static const IID* Interfaces[] =
    {
        &IID_IClassFactory, &IID_IPersistStream, &IID_IMarshal, &IID_IAgileObject, &IID_IMFAttributes,
    };
    ComPtr<IMFActivate> Activate;
    ComPtr<IUnknown> Unknown;
    char Name[64];
    ULONG Index;
    HRESULT hr;

    PcReport("extension_null", "0x%08lX", MFCreateMediaExtensionActivate(nullptr, nullptr, IID_IMFActivate, &Unknown));
    PcReport("extension_bad_iid", "0x%08lX", MFCreateMediaExtensionActivate(L"ReactX.NoSuchClass", nullptr,
                                                                              IID_IMFMediaType, &Unknown));
    hr = MFCreateMediaExtensionActivate(L"ReactX.NoSuchClass", nullptr, IID_PPV_ARGS(&Activate));
    PcReport("extension", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReportAttributes("extension_items", Activate.Get());
    for (Index = 0; Index < _countof(Interfaces); Index++)
    {
        sprintf_s(Name, "extension_qi_%lu", Index);
        PcReport(Name, "0x%08lX", Activate->QueryInterface(*Interfaces[Index], &Unknown));
        Unknown.Reset();
    }
    PcReport("extension_activate", "0x%08lX", Activate->ActivateObject(IID_IUnknown, &Unknown));
    PcReport("extension_shutdown", "0x%08lX", Activate->ShutdownObject());
    PcReport("extension_detach", "0x%08lX", Activate->DetachObject());

    Activate.Reset();
    hr = MFCreateMediaExtensionActivate(L"Windows.Media.MediaExtensionManager", nullptr, IID_PPV_ARGS(&Activate));
    if (SUCCEEDED(hr))
        hr = Activate->ActivateObject(IID_IInspectable, &Unknown);
    PcReport("extension_real", "0x%08lX %d", hr, Unknown.Get() != nullptr);
}

VOID
PcRunMisc(VOID)
{
    PcMiscStartup();
    PcMiscHelpers();
    PcMiscCollections();
    PcMiscPropertyStore();
    PcMiscPropVariants();
    PcMiscPlatformQueries();
    PcMiscExtensionActivate();
}
