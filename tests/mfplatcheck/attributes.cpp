/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Attribute stores, their order, blobs, streams and comparison
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplatcheck.hpp"

static
GUID
PcKey(
    _In_ ULONG First,
    _In_ BYTE Last)
{
    GUID Key = { First, 0, 0, { 0, 0, 0, 0, 0, 0, 0, Last } };

    return Key;
}

static
VOID
PcAttributeGetters(VOID)
{
    ComPtr<IMFAttributes> Store;
    ComPtr<IUnknown> Unknown;
    PROPVARIANT Value;
    MF_ATTRIBUTE_TYPE Type;
    UINT32 Length;
    UINT32 Number;
    UINT64 Wide;
    UINT8 Small[2];
    UINT8* Blob;
    WCHAR Text[8];
    PWSTR Allocated;
    GUID Key;
    HRESULT hr;

    PcReport("create_null", "0x%08lX", MFCreateAttributes(nullptr, 0));
    hr = MFCreateAttributes(&Store, 4);
    PcReport("create", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    PcReport("qi_marshal", "0x%08lX", Store->QueryInterface(IID_IMarshal, &Unknown));
    Unknown.Reset();
    PcReport("qi_agile", "0x%08lX", Store->QueryInterface(IID_IAgileObject, &Unknown));
    Unknown.Reset();
    PcReport("qi_mediatype", "0x%08lX", Store->QueryInterface(IID_IMFMediaType, &Unknown));
    Unknown.Reset();

    PcReport("get_missing", "0x%08lX", Store->GetUINT32(PcKey(1, 1), &Number));
    Store->SetUINT32(PcKey(1, 1), 0x12345678);
    Store->SetString(PcKey(1, 2), L"hello");
    Store->SetBlob(PcKey(1, 3), reinterpret_cast<const UINT8*>("abc"), 3);
    Store->SetUnknown(PcKey(1, 4), Store.Get());
    Store->SetUnknown(PcKey(1, 5), nullptr);
    PcReport("wrong_type", "0x%08lX", Store->GetUINT64(PcKey(1, 1), &Wide));

    Length = 99;
    hr = Store->GetString(PcKey(1, 2), Text, 5, &Length);
    PcReport("string_small", "0x%08lX %u", hr, Length);
    Length = 99;
    hr = Store->GetString(PcKey(1, 2), Text, 6, &Length);
    PcReport("string_exact", "0x%08lX %u %ls", hr, Length, Text);
    PcReport("string_no_length", "0x%08lX", Store->GetString(PcKey(1, 2), Text, 6, nullptr));
    Length = 99;
    hr = Store->GetStringLength(PcKey(1, 2), &Length);
    PcReport("string_length", "0x%08lX %u", hr, Length);
    Length = 99;
    hr = Store->GetBlobSize(PcKey(1, 2), &Length);
    PcReport("blobsize_of_string", "0x%08lX %u", hr, Length);
    Allocated = nullptr;
    hr = Store->GetAllocatedString(PcKey(1, 2), &Allocated, &Length);
    PcReport("string_allocated", "0x%08lX %u %ls", hr, Length, Allocated != nullptr ? Allocated : L"(null)");
    CoTaskMemFree(Allocated);

    Length = 99;
    hr = Store->GetBlob(PcKey(1, 3), Small, sizeof(Small), &Length);
    PcReport("blob_small", "0x%08lX %u", hr, Length);
    Blob = nullptr;
    hr = Store->GetAllocatedBlob(PcKey(1, 3), &Blob, &Length);
    PcReport("blob_allocated", "0x%08lX %u %s", hr, Length, Blob != nullptr ? PcHex(Blob, Length).c_str() : "");
    CoTaskMemFree(Blob);
    Store->SetBlob(PcKey(1, 6), nullptr, 0);
    Blob = nullptr;
    hr = Store->GetAllocatedBlob(PcKey(1, 6), &Blob, &Length);
    PcReport("blob_empty", "0x%08lX %u %d", hr, Length, Blob != nullptr);
    CoTaskMemFree(Blob);

    hr = Store->GetUnknown(PcKey(1, 4), IID_IMFAttributes, &Unknown);
    PcReport("unknown", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    Unknown.Reset();
    hr = Store->GetUnknown(PcKey(1, 4), IID_IMFMediaType, &Unknown);
    PcReport("unknown_wrong_iid", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    hr = Store->GetUnknown(PcKey(1, 5), IID_IUnknown, &Unknown);
    PcReport("unknown_null", "0x%08lX %d", hr, Unknown.Get() != nullptr);
    hr = Store->GetUnknown(PcKey(1, 2), IID_IUnknown, &Unknown);
    PcReport("unknown_of_string", "0x%08lX", hr);

    /* Rejected values still leave an empty item behind */
    PropVariantInit(&Value);
    Value.vt = VT_I4;
    Value.lVal = 3;
    PcReport("set_i4", "0x%08lX", Store->SetItem(PcKey(1, 7), Value));
    Value.vt = VT_EMPTY;
    PcReport("set_empty_over", "0x%08lX", Store->SetItem(PcKey(1, 1), Value));
    Value.vt = VT_UI4 | VT_VECTOR;
    PcReport("set_ui4_vector", "0x%08lX", Store->SetItem(PcKey(1, 8), Value));
    PcReport("set_string_null", "0x%08lX", Store->SetString(PcKey(1, 9), nullptr));
    Type = static_cast<MF_ATTRIBUTE_TYPE>(77);
    hr = Store->GetItemType(PcKey(1, 7), &Type);
    PcReport("type_of_empty", "0x%08lX %d", hr, Type);
    Type = static_cast<MF_ATTRIBUTE_TYPE>(77);
    hr = Store->GetItemType(PcKey(1, 99), &Type);
    PcReport("type_missing", "0x%08lX %d", hr, Type);
    PcReport("getitem_null", "0x%08lX", Store->GetItem(PcKey(1, 2), nullptr));
    PcReport("getitem_missing", "0x%08lX", Store->GetItem(PcKey(1, 99), nullptr));
    PcReport("delete_missing", "0x%08lX", Store->DeleteItem(PcKey(1, 99)));
    PcReport("byindex_out", "0x%08lX", Store->GetItemByIndex(100, &Key, nullptr));
    hr = Store->LockStore();
    PcReport("lock", "0x%08lX", hr);
    PcReport("unlock", "0x%08lX", Store->UnlockStore());
    PcReportAttributes("items", Store.Get());
}

static
VOID
PcAttributeOrder(VOID)
{
    static const ULONG Firsts[] = { 3, 1, 4, 1, 5, 9, 2, 6, 0x50, 0x4F, 0x51, 0x01000050 };
    static const BYTE Lasts[] = { 0, 0, 0, 2, 0, 0, 0, 0, 7, 1, 0, 0 };
    ComPtr<IMFAttributes> Store;
    ULONG Index;

    if (FAILED(MFCreateAttributes(&Store, 0)))
        return;

    for (Index = 0; Index < _countof(Firsts); Index++)
        Store->SetUINT32(PcKey(Firsts[Index], Lasts[Index]), Index);
    for (Index = 0; Index < 6; Index++)
        Store->SetUINT32(PcKey(0x77, static_cast<BYTE>(Index)), Index);
    PcReportAttributes("order", Store.Get());

    Store->DeleteItem(PcKey(4, 0));
    Store->SetUINT64(PcKey(1, 0), 100);
    Store->SetUINT32(PcKey(7, 0), 7);
    PcReportAttributes("order_after", Store.Get());
}

static
VOID
PcAttributeCompare(VOID)
{
    ComPtr<IMFAttributes> Ours;
    ComPtr<IMFAttributes> Theirs;
    ComPtr<IMFAttributes> Copy;
    PROPVARIANT Value;
    char Name[64];
    BOOL Result;
    int Type;
    HRESULT hr;

    MFCreateAttributes(&Ours, 0);
    MFCreateAttributes(&Theirs, 0);
    MFCreateAttributes(&Copy, 0);
    if (Ours == nullptr || Theirs == nullptr || Copy == nullptr)
        return;

    Ours->SetUINT32(PcKey(1, 1), 5);
    Ours->SetUINT32(PcKey(1, 2), 6);
    Theirs->SetUINT32(PcKey(1, 1), 5);
    for (Type = 0; Type <= 5; Type++)
    {
        Result = 7;
        hr = Ours->Compare(Theirs.Get(), static_cast<MF_ATTRIBUTES_MATCH_TYPE>(Type), &Result);
        sprintf_s(Name, "compare_%d", Type);
        PcReport(Name, "0x%08lX %d", hr, Result);
        Result = 7;
        hr = Theirs->Compare(Ours.Get(), static_cast<MF_ATTRIBUTES_MATCH_TYPE>(Type), &Result);
        sprintf_s(Name, "compare_back_%d", Type);
        PcReport(Name, "0x%08lX %d", hr, Result);
    }

    Theirs->SetUINT32(PcKey(1, 2), 7);
    Result = 7;
    hr = Ours->Compare(Theirs.Get(), MF_ATTRIBUTES_MATCH_INTERSECTION, &Result);
    PcReport("compare_intersection_differs", "0x%08lX %d", hr, Result);

    PropVariantInit(&Value);
    Value.vt = VT_UI4;
    Value.ulVal = 5;
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 1), Value, &Result);
    PcReport("compareitem", "0x%08lX %d", hr, Result);
    Value.vt = VT_UI8;
    Value.uhVal.QuadPart = 5;
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 1), Value, &Result);
    PcReport("compareitem_ui8", "0x%08lX %d", hr, Result);
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 9), Value, &Result);
    PcReport("compareitem_missing", "0x%08lX %d", hr, Result);

    Ours->SetString(PcKey(1, 3), L"hello");
    Value.vt = VT_LPWSTR;
    Value.pwszVal = const_cast<PWSTR>(L"HELLO");
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 3), Value, &Result);
    PcReport("compareitem_case", "0x%08lX %d", hr, Result);
    Ours->SetDouble(PcKey(1, 4), -0.0);
    Value.vt = VT_R8;
    Value.dblVal = 0.0;
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 4), Value, &Result);
    PcReport("compareitem_negative_zero", "0x%08lX %d", hr, Result);
    Ours->SetUnknown(PcKey(1, 5), Theirs.Get());
    Value.vt = VT_UNKNOWN;
    Value.punkVal = Copy.Get();
    Result = 7;
    hr = Ours->CompareItem(PcKey(1, 5), Value, &Result);
    PcReport("compareitem_other_unknown", "0x%08lX %d", hr, Result);

    hr = Ours->CopyAllItems(Copy.Get());
    PcReport("copyall", "0x%08lX", hr);
    PcReportAttributes("copied", Copy.Get());
    Result = 7;
    hr = Ours->Compare(Copy.Get(), MF_ATTRIBUTES_MATCH_ALL_ITEMS, &Result);
    PcReport("compare_copy", "0x%08lX %d", hr, Result);
}

static
VOID
PcAttributeBlobs(VOID)
{
    ComPtr<IMFAttributes> Store;
    ComPtr<IMFAttributes> Read;
    std::vector<UINT8> Blob;
    std::vector<UINT8> Bent;
    UINT32 Size = 0;
    UINT32 Count;
    HRESULT hr;

    MFCreateAttributes(&Store, 0);
    MFCreateAttributes(&Read, 0);
    if (Store == nullptr || Read == nullptr)
        return;

    Store->SetUINT32(PcKey(1, 1), 0xAABBCCDD);
    Store->SetUINT64(PcKey(1, 2), 0x1122334455667788ULL);
    Store->SetDouble(PcKey(1, 3), 1.5);
    Store->SetGUID(PcKey(1, 4), MFMediaType_Video);
    Store->SetString(PcKey(1, 5), L"hello");
    Store->SetString(PcKey(1, 6), L"");
    Store->SetBlob(PcKey(1, 7), reinterpret_cast<const UINT8*>("\1\2\3\4\5"), 5);
    Store->SetBlob(PcKey(1, 8), nullptr, 0);
    Store->SetUnknown(PcKey(1, 9), Read.Get());

    hr = MFGetAttributesAsBlobSize(Store.Get(), &Size);
    PcReport("blob_size", "0x%08lX %u", hr, Size);
    Blob.resize(Size + 16);
    PcReport("blob_too_small", "0x%08lX", MFGetAttributesAsBlob(Store.Get(), Blob.data(), Size - 1));
    hr = MFGetAttributesAsBlob(Store.Get(), Blob.data(), Size);
    PcReport("blob", "0x%08lX %s", hr, PcHex(Blob.data(), Size).c_str());

    hr = MFInitAttributesFromBlob(Read.Get(), Blob.data(), Size);
    PcReport("init", "0x%08lX", hr);
    PcReportAttributes("init_items", Read.Get());

    /* Each bent blob starts from the good one, and the store keeps what the previous one left */
    struct
    {
        PCSTR Name;
        UINT32 Offset;
        DWORD Value;
        INT32 SizeDelta;
    } Bends[] =
    {
        { "init_short", 0, 0, -1 },
        { "init_longer", 0, 0, 10 },
        { "init_header_only", 0, 0, -static_cast<INT32>(Size) + 8 },
        { "init_three", 0, 0, -static_cast<INT32>(Size) + 3 },
        { "init_magic", 0, 0, 0 },
        { "init_bad_type", 8 + 16, VT_I4, 0 },
        { "init_big_count", 4, 100, 0 },
        { "init_small_count", 4, 1, 0 },
        { "init_reserved", 8 + 20, 5, 0 },
        { "init_guid_size3", 8 + 4 * 32 + 24, 3, 0 },
        { "init_guid_size0", 8 + 4 * 32 + 24, 0, 0 },
        { "init_guid_offset0", 8 + 4 * 32 + 28, 0, 0 },
        { "init_guid_offset_end", 8 + 4 * 32 + 28, Size - 8, 0 },
        { "init_string_odd", 8 + 3 * 32 + 24, 3, 0 },
        { "init_string_zero", 8 + 3 * 32 + 24, 0, 0 },
        { "init_string_unterminated", 8 + 3 * 32 + 24, 10, 0 },
        { "init_string_offset_end", 8 + 3 * 32 + 28, Size, 0 },
        { "init_blob_long", 8 + 1 * 32 + 24, 100, 0 },
        { "init_blob_offset_end", 8 + 1 * 32 + 28, Size, 0 },
        { "init_blob_offset_past", 8 + 1 * 32 + 28, Size + 1, 0 },
    };
    for (const auto& Bend : Bends)
    {
        Bent = Blob;
        if (Bend.Offset != 0 || strcmp(Bend.Name, "init_magic") == 0)
            memcpy(Bent.data() + Bend.Offset, &Bend.Value, sizeof(Bend.Value));
        hr = MFInitAttributesFromBlob(Read.Get(), Bent.data(), static_cast<UINT>(Size + Bend.SizeDelta));
        Count = 0;
        Read->GetCount(&Count);
        PcReport(Bend.Name, "0x%08lX count %u", hr, Count);
        if (strncmp(Bend.Name, "init_string", 11) == 0 && SUCCEEDED(hr))
            PcReportAttributes(Bend.Name, Read.Get());
    }
}

static
VOID
PcAttributeStreams(VOID)
{
    ComPtr<IMFAttributes> Store;
    ComPtr<IMFAttributes> Read;
    ComPtr<IUnknown> Unknown;
    ComPtr<IUnknown> Expected;
    ComPtr<IStream> Stream;
    std::vector<UINT8> Bytes;
    LARGE_INTEGER Zero = {};
    STATSTG Stat;
    ULONG Done;
    HRESULT hr;

    MFCreateAttributes(&Store, 0);
    MFCreateAttributes(&Read, 0);
    if (Store == nullptr || Read == nullptr)
        return;

    Store->SetUINT32(PcKey(1, 1), 3);
    Store->SetString(PcKey(1, 2), L"text");
    Store->SetUnknown(PcKey(1, 3), Read.Get());

    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = MFSerializeAttributesToStream(Store.Get(), 0, Stream.Get());
    Stream->Stat(&Stat, STATFLAG_NONAME);
    Bytes.resize(static_cast<SIZE_T>(Stat.cbSize.QuadPart));
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    Stream->Read(Bytes.data(), static_cast<ULONG>(Bytes.size()), &Done);
    PcReport("stream", "0x%08lX %s", hr, PcHex(Bytes.data(), Done).c_str());
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    hr = MFDeserializeAttributesFromStream(Read.Get(), 0, Stream.Get());
    PcReport("stream_read", "0x%08lX", hr);
    PcReportAttributes("stream_items", Read.Get());

    /* By reference the IUnknown items follow as marshaled interfaces, which differ per run */
    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = MFSerializeAttributesToStream(Store.Get(), MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, Stream.Get());
    Stream->Stat(&Stat, STATFLAG_NONAME);
    PcReport("stream_byref", "0x%08lX %llu", hr, Stat.cbSize.QuadPart);
    Stream->Seek(Zero, STREAM_SEEK_SET, nullptr);
    MFCreateAttributes(&Read, 0);
    hr = MFDeserializeAttributesFromStream(Read.Get(), MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, Stream.Get());
    PcReport("stream_byref_read", "0x%08lX", hr);
    Store->GetUnknown(PcKey(1, 3), IID_IUnknown, &Expected);
    hr = Read->GetUnknown(PcKey(1, 3), IID_IUnknown, &Unknown);
    PcReport("stream_byref_unknown", "0x%08lX same %d", hr, Unknown.Get() == Expected.Get());

    Store->SetUnknown(PcKey(1, 4), nullptr);
    Stream.Attach(SHCreateMemStream(nullptr, 0));
    hr = MFSerializeAttributesToStream(Store.Get(), MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, Stream.Get());
    Stream->Stat(&Stat, STATFLAG_NONAME);
    PcReport("stream_byref_null", "0x%08lX %llu", hr, Stat.cbSize.QuadPart);

    Stream.Attach(SHCreateMemStream(nullptr, 0));
    PcReport("stream_read_empty", "0x%08lX", MFDeserializeAttributesFromStream(Read.Get(), 0, Stream.Get()));
}

VOID
PcRunAttributes(VOID)
{
    PcAttributeGetters();
    PcAttributeOrder();
    PcAttributeCompare();
    PcAttributeBlobs();
    PcAttributeStreams();
}
