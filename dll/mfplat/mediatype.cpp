/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Media type objects, their comparison, wrapping and stream form
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mtpriv.hpp"

/* Compares the items two types share, leaving out the user data IsEqual weighs on its own */
static
BOOL
MpSharedItemsMatch(
    _In_ IMFMediaType* Ours,
    _In_ IMFMediaType* Theirs)
{
    PROPVARIANT Value;
    UINT32 Count = 0;
    UINT32 Index;
    BOOL Match = TRUE;
    BOOL Same;
    GUID Key;

    Ours->GetCount(&Count);
    for (Index = 0; Index < Count && Match; Index++)
    {
        PropVariantInit(&Value);
        if (FAILED(Ours->GetItemByIndex(Index, &Key, &Value)))
            break;
        if (!IsEqualGUID(Key, MF_MT_USER_DATA) && SUCCEEDED(Theirs->GetItem(Key, nullptr)))
        {
            Same = FALSE;
            Theirs->CompareItem(Key, Value, &Same);
            Match = Same;
        }
        PropVariantClear(&Value);
    }
    return Match;
}

/* User data only counts as a blob, anything else stored under the key is as good as none */
static
BOOL
MpUserDataMatches(
    _In_ IMFMediaType* Ours,
    _In_ IMFMediaType* Theirs)
{
    UINT8* OurData = nullptr;
    UINT8* TheirData = nullptr;
    UINT32 OurSize = 0;
    UINT32 TheirSize = 0;
    HRESULT hrOurs;
    HRESULT hrTheirs;
    BOOL Same;

    hrOurs = Ours->GetAllocatedBlob(MF_MT_USER_DATA, &OurData, &OurSize);
    hrTheirs = Theirs->GetAllocatedBlob(MF_MT_USER_DATA, &TheirData, &TheirSize);
    if (FAILED(hrOurs) || FAILED(hrTheirs))
        Same = FAILED(hrOurs) && FAILED(hrTheirs);
    else
        Same = OurSize == TheirSize && (OurSize == 0 || memcmp(OurData, TheirData, OurSize) == 0);
    CoTaskMemFree(OurData);
    CoTaskMemFree(TheirData);
    return Same;
}

/*
 * The IMFVideoMediaType side of a media type. Windows answers it on any type
 * whose major type is video, so every type carries one that calls back into it.
 */
class MpMediaType;

class MpVideoFace final : public IMFVideoMediaType
{
public:
    explicit
    MpVideoFace(
        _In_ MpMediaType* Owner) : Owner(Owner)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override;

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override;

    STDMETHODIMP_(ULONG)
    Release(VOID) override;

    STDMETHODIMP
    GetItem(
        _In_ REFGUID Key,
        _Inout_opt_ PROPVARIANT* Value) override;

    STDMETHODIMP
    GetItemType(
        _In_ REFGUID Key,
        _Out_ MF_ATTRIBUTE_TYPE* Type) override;

    STDMETHODIMP
    CompareItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value,
        _Out_ BOOL* Result) override;

    STDMETHODIMP
    Compare(
        _In_ IMFAttributes* Theirs,
        _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
        _Out_ BOOL* Result) override;

    STDMETHODIMP
    GetUINT32(
        _In_ REFGUID Key,
        _Out_ UINT32* Value) override;

    STDMETHODIMP
    GetUINT64(
        _In_ REFGUID Key,
        _Out_ UINT64* Value) override;

    STDMETHODIMP
    GetDouble(
        _In_ REFGUID Key,
        _Out_ double* Value) override;

    STDMETHODIMP
    GetGUID(
        _In_ REFGUID Key,
        _Out_ GUID* Value) override;

    STDMETHODIMP
    GetStringLength(
        _In_ REFGUID Key,
        _Out_ UINT32* Length) override;

    STDMETHODIMP
    GetString(
        _In_ REFGUID Key,
        _Out_writes_(BufferLength) LPWSTR Buffer,
        _In_ UINT32 BufferLength,
        _Inout_opt_ UINT32* Length) override;

    STDMETHODIMP
    GetAllocatedString(
        _In_ REFGUID Key,
        _Outptr_ LPWSTR* Value,
        _Out_ UINT32* Length) override;

    STDMETHODIMP
    GetBlobSize(
        _In_ REFGUID Key,
        _Out_ UINT32* Size) override;

    STDMETHODIMP
    GetBlob(
        _In_ REFGUID Key,
        _Out_writes_bytes_(BufferSize) UINT8* Buffer,
        _In_ UINT32 BufferSize,
        _Inout_opt_ UINT32* Size) override;

    STDMETHODIMP
    GetAllocatedBlob(
        _In_ REFGUID Key,
        _Outptr_result_bytebuffer_(*Size) UINT8** Buffer,
        _Out_ UINT32* Size) override;

    STDMETHODIMP
    GetUnknown(
        _In_ REFGUID Key,
        _In_ REFIID Riid,
        _COM_Outptr_ LPVOID* Object) override;

    STDMETHODIMP
    SetItem(
        _In_ REFGUID Key,
        _In_ REFPROPVARIANT Value) override;

    STDMETHODIMP
    DeleteItem(
        _In_ REFGUID Key) override;

    STDMETHODIMP
    DeleteAllItems(VOID) override;

    STDMETHODIMP
    SetUINT32(
        _In_ REFGUID Key,
        _In_ UINT32 Value) override;

    STDMETHODIMP
    SetUINT64(
        _In_ REFGUID Key,
        _In_ UINT64 Value) override;

    STDMETHODIMP
    SetDouble(
        _In_ REFGUID Key,
        _In_ double Value) override;

    STDMETHODIMP
    SetGUID(
        _In_ REFGUID Key,
        _In_ REFGUID Value) override;

    STDMETHODIMP
    SetString(
        _In_ REFGUID Key,
        _In_ LPCWSTR Value) override;

    STDMETHODIMP
    SetBlob(
        _In_ REFGUID Key,
        _In_reads_bytes_(Size) const UINT8* Buffer,
        _In_ UINT32 Size) override;

    STDMETHODIMP
    SetUnknown(
        _In_ REFGUID Key,
        _In_opt_ IUnknown* Unknown) override;

    STDMETHODIMP
    LockStore(VOID) override;

    STDMETHODIMP
    UnlockStore(VOID) override;

    STDMETHODIMP
    GetCount(
        _Out_ UINT32* Count) override;

    STDMETHODIMP
    GetItemByIndex(
        _In_ UINT32 Index,
        _Out_ GUID* Key,
        _Inout_opt_ PROPVARIANT* Value) override;

    STDMETHODIMP
    CopyAllItems(
        _In_ IMFAttributes* Destination) override;

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* pguidMajorType) override;

    STDMETHODIMP
    IsCompressedFormat(
        _Out_ BOOL* pfCompressed) override;

    STDMETHODIMP
    IsEqual(
        _In_ IMFMediaType* pIMediaType,
        _Out_ DWORD* pdwFlags) override;

    STDMETHODIMP
    GetRepresentation(
        _In_ GUID guidRepresentation,
        _Out_ LPVOID* ppvRepresentation) override;

    STDMETHODIMP
    FreeRepresentation(
        _In_ GUID guidRepresentation,
        _In_ LPVOID pvRepresentation) override;

    STDMETHODIMP_(const MFVIDEOFORMAT*)
    GetVideoFormat(VOID) override;

    STDMETHODIMP
    GetVideoRepresentation(
        _In_ GUID guidRepresentation,
        _Out_ LPVOID* ppvRepresentation,
        _In_ LONG lStride) override;

private:
    MpMediaType* Owner;
};

/* IMFMediaType on top of the attribute store, with the audio and video interfaces Windows puts on every type */
class MpMediaType final : public MpAttributes<IMFAudioMediaType>
{
public:
    MpMediaType() : RefCount(1), Video(this), AudioFormat(nullptr), VideoFormat(nullptr)
    {
    }

    /* The interface for a kind of type, before its major type is set */
    IUnknown*
    Face(
        _In_ MP_MEDIA_TYPE_KIND Kind)
    {
        if (Kind == MpMediaTypeVideo)
            return static_cast<IMFVideoMediaType*>(&Video);
        return static_cast<IMFAudioMediaType*>(this);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        GUID Major;

        if (ppvObject == nullptr)
            return E_POINTER;

        *ppvObject = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) ||
            IsEqualIID(riid, IID_IMFMediaType))
        {
            *ppvObject = static_cast<IMFAudioMediaType*>(this);
        }
        else if ((IsEqualIID(riid, IID_IMFAudioMediaType) || IsEqualIID(riid, IID_IMFVideoMediaType)) &&
                 SUCCEEDED(GetMajorType(&Major)))
        {
            /* The audio and video interfaces follow the major type the type has right now */
            if (IsEqualIID(riid, IID_IMFAudioMediaType) && IsEqualGUID(Major, MFMediaType_Audio))
                *ppvObject = static_cast<IMFAudioMediaType*>(this);
            else if (IsEqualIID(riid, IID_IMFVideoMediaType) && IsEqualGUID(Major, MFMediaType_Video))
                *ppvObject = static_cast<IMFVideoMediaType*>(&Video);
        }

        if (*ppvObject == nullptr)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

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

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* pguidMajorType) override
    {
        if (pguidMajorType == nullptr)
            return E_POINTER;
        return Attributes.GetGUID(MF_MT_MAJOR_TYPE, pguidMajorType);
    }

    STDMETHODIMP
    IsCompressedFormat(
        _Out_ BOOL* pfCompressed) override
    {
        UINT32 Independent = 0;

        if (pfCompressed == nullptr)
            return E_POINTER;

        /* Only MF_MT_ALL_SAMPLES_INDEPENDENT decides, MF_MT_COMPRESSED is not looked at */
        Attributes.GetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, &Independent);
        *pfCompressed = !Independent;
        return S_OK;
    }

    STDMETHODIMP
    IsEqual(
        _In_ IMFMediaType* pIMediaType,
        _Out_ DWORD* pdwFlags) override
    {
        GUID OurMajor;
        GUID TheirMajor;
        GUID OurSubtype;
        GUID TheirSubtype;
        HRESULT hrOurs;
        HRESULT hrTheirs;
        DWORD Flags = 0;

        if (pIMediaType == nullptr || pdwFlags == nullptr)
            return E_POINTER;

        *pdwFlags = 0;
        if (FAILED(GetMajorType(&OurMajor)) || FAILED(pIMediaType->GetMajorType(&TheirMajor)))
            return E_INVALIDARG;

        if (IsEqualGUID(OurMajor, TheirMajor))
            Flags |= MF_MEDIATYPE_EQUAL_MAJOR_TYPES;

        /* Two types without a subtype have the same format type */
        hrOurs = Attributes.GetGUID(MF_MT_SUBTYPE, &OurSubtype);
        hrTheirs = pIMediaType->GetGUID(MF_MT_SUBTYPE, &TheirSubtype);
        if (FAILED(hrOurs) || FAILED(hrTheirs))
        {
            if (FAILED(hrOurs) && FAILED(hrTheirs))
                Flags |= MF_MEDIATYPE_EQUAL_FORMAT_TYPES;
        }
        else if (IsEqualGUID(OurSubtype, TheirSubtype))
        {
            Flags |= MF_MEDIATYPE_EQUAL_FORMAT_TYPES;
        }

        if (MpSharedItemsMatch(this, pIMediaType))
            Flags |= MF_MEDIATYPE_EQUAL_FORMAT_DATA;
        if (MpUserDataMatches(this, pIMediaType))
            Flags |= MF_MEDIATYPE_EQUAL_FORMAT_USER_DATA;

        *pdwFlags = Flags;
        return Flags == (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES |
                         MF_MEDIATYPE_EQUAL_FORMAT_DATA | MF_MEDIATYPE_EQUAL_FORMAT_USER_DATA) ? S_OK : S_FALSE;
    }

    STDMETHODIMP
    GetRepresentation(
        _In_ GUID guidRepresentation,
        _Out_ LPVOID* ppvRepresentation) override
    {
        AM_MEDIA_TYPE* Type = nullptr;
        HRESULT hr;

        if (ppvRepresentation == nullptr)
            return E_POINTER;

        if (IsEqualGUID(guidRepresentation, AM_MEDIA_TYPE_REPRESENTATION))
            guidRepresentation = GUID_NULL;
        else if (!IsEqualGUID(guidRepresentation, FORMAT_VideoInfo) &&
                 !IsEqualGUID(guidRepresentation, FORMAT_VideoInfo2) &&
                 !IsEqualGUID(guidRepresentation, FORMAT_MFVideoFormat))
            return MF_E_UNSUPPORTED_REPRESENTATION;

        hr = MFCreateAMMediaTypeFromMFMediaType(this, guidRepresentation, &Type);
        if (FAILED(hr))
            return hr;

        *ppvRepresentation = Type;
        return S_OK;
    }

    STDMETHODIMP
    FreeRepresentation(
        _In_ GUID guidRepresentation,
        _In_ LPVOID pvRepresentation) override
    {
        UNREFERENCED_PARAMETER(guidRepresentation);

        MpFreeAmMediaType(static_cast<AM_MEDIA_TYPE*>(pvRepresentation));
        return S_OK;
    }

    /* The format stays valid until the next call or the last release */
    STDMETHODIMP_(const WAVEFORMATEX*)
    GetAudioFormat(VOID) override
    {
        WAVEFORMATEX* Fresh = nullptr;

        MpLock Lock(&Attributes.Section);
        if (FAILED(MpCreateWaveFormat(this, &Fresh, nullptr, MFWaveFormatExConvertFlag_Normal)))
            return AudioFormat;

        CoTaskMemFree(AudioFormat);
        AudioFormat = Fresh;
        return AudioFormat;
    }

    const MFVIDEOFORMAT*
    GetVideoFormat(VOID)
    {
        MFVIDEOFORMAT* Fresh = nullptr;
        UINT32 Size;

        MpLock Lock(&Attributes.Section);
        if (FAILED(MpCreateVideoFormat(this, &Fresh, &Size)))
            return VideoFormat;

        CoTaskMemFree(VideoFormat);
        VideoFormat = Fresh;
        return VideoFormat;
    }

    HRESULT
    GetVideoRepresentation(
        _In_ GUID guidRepresentation,
        _Out_ LPVOID* ppvRepresentation,
        _In_ LONG lStride)
    {
        AM_MEDIA_TYPE* Type;
        HRESULT hr;

        if (ppvRepresentation == nullptr)
            return E_POINTER;

        if (IsEqualGUID(guidRepresentation, AM_MEDIA_TYPE_REPRESENTATION))
            guidRepresentation = GUID_NULL;
        else if (!IsEqualGUID(guidRepresentation, FORMAT_VideoInfo) &&
                 !IsEqualGUID(guidRepresentation, FORMAT_VideoInfo2) &&
                 !IsEqualGUID(guidRepresentation, FORMAT_MFVideoFormat))
            return MF_E_UNSUPPORTED_REPRESENTATION;

        Type = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(*Type)));
        if (Type == nullptr)
            return E_OUTOFMEMORY;

        /* A stride of zero leaves the layout to MF_MT_DEFAULT_STRIDE */
        hr = MpInitAmMediaType(this, guidRepresentation, lStride, lStride != 0, Type);
        if (FAILED(hr))
        {
            CoTaskMemFree(Type);
            return hr;
        }

        *ppvRepresentation = Type;
        return S_OK;
    }

private:
    ~MpMediaType()
    {
        CoTaskMemFree(AudioFormat);
        CoTaskMemFree(VideoFormat);
    }

    LONG RefCount;
    MpVideoFace Video;
    WAVEFORMATEX* AudioFormat;
    MFVIDEOFORMAT* VideoFormat;
};

HRESULT
STDMETHODCALLTYPE
MpVideoFace::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    return Owner->QueryInterface(riid, ppvObject);
}

ULONG
STDMETHODCALLTYPE
MpVideoFace::AddRef(VOID)
{
    return Owner->AddRef();
}

ULONG
STDMETHODCALLTYPE
MpVideoFace::Release(VOID)
{
    return Owner->Release();
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetItem(
    _In_ REFGUID Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    return Owner->GetItem(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetItemType(
    _In_ REFGUID Key,
    _Out_ MF_ATTRIBUTE_TYPE* Type)
{
    return Owner->GetItemType(Key, Type);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::CompareItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value,
    _Out_ BOOL* Result)
{
    return Owner->CompareItem(Key, Value, Result);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::Compare(
    _In_ IMFAttributes* Theirs,
    _In_ MF_ATTRIBUTES_MATCH_TYPE MatchType,
    _Out_ BOOL* Result)
{
    return Owner->Compare(Theirs, MatchType, Result);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetUINT32(
    _In_ REFGUID Key,
    _Out_ UINT32* Value)
{
    return Owner->GetUINT32(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetUINT64(
    _In_ REFGUID Key,
    _Out_ UINT64* Value)
{
    return Owner->GetUINT64(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetDouble(
    _In_ REFGUID Key,
    _Out_ double* Value)
{
    return Owner->GetDouble(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetGUID(
    _In_ REFGUID Key,
    _Out_ GUID* Value)
{
    return Owner->GetGUID(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetStringLength(
    _In_ REFGUID Key,
    _Out_ UINT32* Length)
{
    return Owner->GetStringLength(Key, Length);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetString(
    _In_ REFGUID Key,
    _Out_writes_(BufferLength) LPWSTR Buffer,
    _In_ UINT32 BufferLength,
    _Inout_opt_ UINT32* Length)
{
    return Owner->GetString(Key, Buffer, BufferLength, Length);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetAllocatedString(
    _In_ REFGUID Key,
    _Outptr_ LPWSTR* Value,
    _Out_ UINT32* Length)
{
    return Owner->GetAllocatedString(Key, Value, Length);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetBlobSize(
    _In_ REFGUID Key,
    _Out_ UINT32* Size)
{
    return Owner->GetBlobSize(Key, Size);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetBlob(
    _In_ REFGUID Key,
    _Out_writes_bytes_(BufferSize) UINT8* Buffer,
    _In_ UINT32 BufferSize,
    _Inout_opt_ UINT32* Size)
{
    return Owner->GetBlob(Key, Buffer, BufferSize, Size);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetAllocatedBlob(
    _In_ REFGUID Key,
    _Outptr_result_bytebuffer_(*Size) UINT8** Buffer,
    _Out_ UINT32* Size)
{
    return Owner->GetAllocatedBlob(Key, Buffer, Size);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetUnknown(
    _In_ REFGUID Key,
    _In_ REFIID Riid,
    _COM_Outptr_ LPVOID* Object)
{
    return Owner->GetUnknown(Key, Riid, Object);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetItem(
    _In_ REFGUID Key,
    _In_ REFPROPVARIANT Value)
{
    return Owner->SetItem(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::DeleteItem(
    _In_ REFGUID Key)
{
    return Owner->DeleteItem(Key);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::DeleteAllItems(VOID)
{
    return Owner->DeleteAllItems();
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetUINT32(
    _In_ REFGUID Key,
    _In_ UINT32 Value)
{
    return Owner->SetUINT32(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetUINT64(
    _In_ REFGUID Key,
    _In_ UINT64 Value)
{
    return Owner->SetUINT64(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetDouble(
    _In_ REFGUID Key,
    _In_ double Value)
{
    return Owner->SetDouble(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetGUID(
    _In_ REFGUID Key,
    _In_ REFGUID Value)
{
    return Owner->SetGUID(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetString(
    _In_ REFGUID Key,
    _In_ LPCWSTR Value)
{
    return Owner->SetString(Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetBlob(
    _In_ REFGUID Key,
    _In_reads_bytes_(Size) const UINT8* Buffer,
    _In_ UINT32 Size)
{
    return Owner->SetBlob(Key, Buffer, Size);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::SetUnknown(
    _In_ REFGUID Key,
    _In_opt_ IUnknown* Unknown)
{
    return Owner->SetUnknown(Key, Unknown);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::LockStore(VOID)
{
    return Owner->LockStore();
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::UnlockStore(VOID)
{
    return Owner->UnlockStore();
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetCount(
    _Out_ UINT32* Count)
{
    return Owner->GetCount(Count);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetItemByIndex(
    _In_ UINT32 Index,
    _Out_ GUID* Key,
    _Inout_opt_ PROPVARIANT* Value)
{
    return Owner->GetItemByIndex(Index, Key, Value);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::CopyAllItems(
    _In_ IMFAttributes* Destination)
{
    return Owner->CopyAllItems(Destination);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetMajorType(
    _Out_ GUID* pguidMajorType)
{
    return Owner->GetMajorType(pguidMajorType);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::IsCompressedFormat(
    _Out_ BOOL* pfCompressed)
{
    return Owner->IsCompressedFormat(pfCompressed);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::IsEqual(
    _In_ IMFMediaType* pIMediaType,
    _Out_ DWORD* pdwFlags)
{
    return Owner->IsEqual(pIMediaType, pdwFlags);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetRepresentation(
    _In_ GUID guidRepresentation,
    _Out_ LPVOID* ppvRepresentation)
{
    return Owner->GetRepresentation(guidRepresentation, ppvRepresentation);
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::FreeRepresentation(
    _In_ GUID guidRepresentation,
    _In_ LPVOID pvRepresentation)
{
    return Owner->FreeRepresentation(guidRepresentation, pvRepresentation);
}

const MFVIDEOFORMAT*
STDMETHODCALLTYPE
MpVideoFace::GetVideoFormat(VOID)
{
    return Owner->GetVideoFormat();
}

HRESULT
STDMETHODCALLTYPE
MpVideoFace::GetVideoRepresentation(
    _In_ GUID guidRepresentation,
    _Out_ LPVOID* ppvRepresentation,
    _In_ LONG lStride)
{
    return Owner->GetVideoRepresentation(guidRepresentation, ppvRepresentation, lStride);
}

HRESULT
MpCreateMediaTypeOfKind(
    _In_ MP_MEDIA_TYPE_KIND Kind,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    MpMediaType* Type;
    IUnknown* Face;
    HRESULT hr = S_OK;

    *Object = nullptr;
    Type = new (std::nothrow) MpMediaType;
    if (Type == nullptr)
        return E_OUTOFMEMORY;

    /* The caller sets the major type afterwards, so the kind picks the interface */
    if (IsEqualIID(Riid, IID_IMFAudioMediaType) || IsEqualIID(Riid, IID_IMFVideoMediaType))
    {
        Face = Type->Face(Kind);
        Face->AddRef();
        *Object = Face;
    }
    else
    {
        hr = Type->QueryInterface(Riid, Object);
    }
    Type->Release();
    return hr;
}

HRESULT
MpCreateMediaType(
    _Outptr_ IMFMediaType** MediaType)
{
    return MpCreateMediaTypeOfKind(MpMediaTypePlain, IID_IMFMediaType, reinterpret_cast<void**>(MediaType));
}

STDAPI
MFCreateMediaType(
    _Outptr_ IMFMediaType** ppMFType)
{
    if (ppMFType == nullptr)
        return E_POINTER;
    return MpCreateMediaType(ppMFType);
}

STDAPI
MFWrapMediaType(
    _In_ IMFMediaType* pOrig,
    _In_ REFGUID MajorType,
    _In_ REFGUID SubType,
    _Out_ IMFMediaType** ppWrap)
{
    RxComPtr<IMFMediaType> Wrapper;
    UINT8* Blob;
    UINT32 Size = 0;
    HRESULT hr;

    hr = MpCreateMediaType(Wrapper.Put());
    if (FAILED(hr))
        return hr;

    hr = Wrapper->SetGUID(MF_MT_MAJOR_TYPE, MajorType);
    if (SUCCEEDED(hr))
        hr = Wrapper->SetGUID(MF_MT_SUBTYPE, SubType);
    if (SUCCEEDED(hr))
        hr = MFGetAttributesAsBlobSize(pOrig, &Size);
    if (FAILED(hr))
        return hr;

    Blob = static_cast<UINT8*>(CoTaskMemAlloc(Size));
    if (Blob == nullptr)
        return E_OUTOFMEMORY;

    hr = MFGetAttributesAsBlob(pOrig, Blob, Size);
    if (SUCCEEDED(hr))
        hr = Wrapper->SetBlob(MF_MT_WRAPPED_TYPE, Blob, Size);
    CoTaskMemFree(Blob);
    if (FAILED(hr))
        return hr;

    *ppWrap = Wrapper.Copy();
    return S_OK;
}

STDAPI
MFUnwrapMediaType(
    _In_ IMFMediaType* pWrap,
    _Out_ IMFMediaType** ppOrig)
{
    RxComPtr<IMFMediaType> Original;
    UINT8* Blob = nullptr;
    UINT32 Size = 0;
    HRESULT hr;

    hr = MpCreateMediaType(Original.Put());
    if (FAILED(hr))
        return hr;

    hr = pWrap->GetAllocatedBlob(MF_MT_WRAPPED_TYPE, &Blob, &Size);
    if (FAILED(hr))
        return hr;

    hr = MFInitAttributesFromBlob(Original.Get(), Blob, Size);
    CoTaskMemFree(Blob);
    if (FAILED(hr))
        return hr;

    *ppOrig = Original.Copy();
    return S_OK;
}

STDAPI_(BOOL)
MFCompareFullToPartialMediaType(
    _In_ IMFMediaType* pMFTypeFull,
    _In_ IMFMediaType* pMFTypePartial)
{
    GUID Major;
    BOOL Match = FALSE;

    /* A partial type has to name its major type at least */
    if (FAILED(pMFTypePartial->GetMajorType(&Major)))
        return FALSE;
    if (FAILED(pMFTypePartial->Compare(pMFTypeFull, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &Match)))
        return FALSE;
    return Match;
}

static
HRESULT
MpStreamWrite(
    _In_ IStream* Stream,
    _In_reads_bytes_(Size) const void* Data,
    _In_ ULONG Size)
{
    ULONG Written = 0;
    HRESULT hr;

    hr = Stream->Write(Data, Size, &Written);
    if (SUCCEEDED(hr) && Written != Size)
        hr = E_FAIL;
    return hr;
}

EXTERN_C
HRESULT
WINAPI
MFSerializeMediaTypeToStream(
    _In_opt_ IMFMediaType* MediaType,
    _In_ IStream* Stream)
{
    DWORD Present = MediaType != nullptr;
    HRESULT hr;

    /* A flag that says whether a type follows, then the type's attributes */
    hr = MpStreamWrite(Stream, &Present, sizeof(Present));
    if (FAILED(hr) || MediaType == nullptr)
        return hr;
    return MFSerializeAttributesToStream(MediaType, 0, Stream);
}

EXTERN_C
HRESULT
WINAPI
MFDeserializeMediaTypeFromStream(
    _Outptr_result_maybenull_ IMFMediaType** MediaType,
    _In_ IStream* Stream)
{
    RxComPtr<IMFMediaType> Type;
    DWORD Present = 0;
    ULONG Read = 0;
    HRESULT hr;

    *MediaType = nullptr;
    hr = Stream->Read(&Present, sizeof(Present), &Read);
    if (SUCCEEDED(hr) && Read != sizeof(Present))
        hr = E_INVALIDARG;
    if (FAILED(hr) || Present == 0)
        return hr;

    hr = MpCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = MFDeserializeAttributesFromStream(Type.Get(), 0, Stream);
    if (FAILED(hr))
        return hr;

    *MediaType = Type.Copy();
    return S_OK;
}

/* How the properties object below hands back the media type it was made from */
MIDL_INTERFACE("6b8f4a3e-2f0c-4d1a-9b7e-3c5d8e1f2a40")
IMpMediaTypeProperties : public IUnknown
{
    STDMETHOD(GetMediaType)(
        _Outptr_ IMFMediaType** MediaType) = 0;
};

/*
 * Stands in for the Windows.Media.MediaProperties object Windows makes. It answers IInspectable and
 * carries a copy of the media type so MFCreateMediaTypeFromProperties can undo it.
 */
class MpMediaTypeProperties final : public IInspectable, public IMpMediaTypeProperties
{
public:
    explicit
    MpMediaTypeProperties(
        _In_ IMFMediaType* Type) : RefCount(1), Type(Type)
    {
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IInspectable))
            *ppvObject = static_cast<IInspectable*>(this);
        else if (IsEqualIID(riid, __uuidof(IMpMediaTypeProperties)))
            *ppvObject = static_cast<IMpMediaTypeProperties*>(this);
        else
            *ppvObject = nullptr;
        if (*ppvObject == nullptr)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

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

    STDMETHODIMP
    GetIids(
        _Out_ ULONG* iidCount,
        _Outptr_result_buffer_maybenull_(*iidCount) IID** iids) override
    {
        *iidCount = 0;
        *iids = nullptr;
        return S_OK;
    }

    STDMETHODIMP
    GetRuntimeClassName(
        _Outptr_result_maybenull_ HSTRING* className) override
    {
        *className = nullptr;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetTrustLevel(
        _Out_ TrustLevel* trustLevel) override
    {
        *trustLevel = BaseTrust;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaType(
        _Outptr_ IMFMediaType** MediaType) override
    {
        RxComPtr<IMFMediaType> Copy;
        HRESULT hr;

        hr = MpCreateMediaType(Copy.Put());
        if (SUCCEEDED(hr))
            hr = Type->CopyAllItems(Copy.Get());
        if (FAILED(hr))
            return hr;
        *MediaType = Copy.Copy();
        return S_OK;
    }

private:
    ~MpMediaTypeProperties() = default;

    LONG RefCount;
    RxComPtr<IMFMediaType> Type;
};

STDAPI
MFCreateMediaTypeFromProperties(
    _In_ IUnknown* punkStream,
    _Outptr_ IMFMediaType** ppMediaType)
{
    RxComPtr<IMpMediaTypeProperties> Properties;
    HRESULT hr;

    *ppMediaType = nullptr;
    hr = punkStream->QueryInterface(__uuidof(IMpMediaTypeProperties), Properties.PutVoid());
    if (FAILED(hr))
        return hr;
    return Properties->GetMediaType(ppMediaType);
}

STDAPI
MFCreatePropertiesFromMediaType(
    _In_ IMFMediaType* pMediaType,
    _In_ REFIID riid,
    _Outptr_ void** ppv)
{
    RxComPtr<IMFMediaType> Copy;
    MpMediaTypeProperties* Properties;
    HRESULT hr;

    *ppv = nullptr;
    hr = MpCreateMediaType(Copy.Put());
    if (SUCCEEDED(hr))
        hr = pMediaType->CopyAllItems(Copy.Get());
    if (FAILED(hr))
        return hr;

    Properties = new (std::nothrow) MpMediaTypeProperties(Copy.Get());
    if (Properties == nullptr)
        return E_OUTOFMEMORY;
    hr = Properties->QueryInterface(riid, ppv);
    Properties->Release();
    return hr;
}

/* The streams a multiplexed type carries and the stream combinations the caller has set up */
class MpMuxTypeManager final : public IMFMuxStreamMediaTypeManager
{
public:
    MpMuxTypeManager() : RefCount(1), Types(nullptr), TypeCount(0), Configurations(nullptr), ConfigurationCount(0)
    {
        InitializeCriticalSection(&Section);
    }

    HRESULT
    Initialize(
        _In_ IMFCollection* Collection)
    {
        RxComPtr<IUnknown> Element;
        DWORD Count = 0;
        DWORD Index;
        HRESULT hr;

        hr = Collection->GetElementCount(&Count);
        if (FAILED(hr) || Count == 0)
            return hr;

        Types = static_cast<IMFMediaType**>(CoTaskMemAlloc(Count * sizeof(*Types)));
        if (Types == nullptr)
            return E_OUTOFMEMORY;
        for (Index = 0; Index < Count; Index++)
        {
            hr = Collection->GetElement(Index, Element.Put());
            if (SUCCEEDED(hr))
                hr = Element->QueryInterface(IID_PPV_ARGS(&Types[Index]));
            if (FAILED(hr))
                return hr;
            TypeCount++;
        }
        return S_OK;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _COM_Outptr_ void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IMFMuxStreamMediaTypeManager)))
        {
            *ppvObject = static_cast<IMFMuxStreamMediaTypeManager*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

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

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* pdwMuxStreamCount) override
    {
        *pdwMuxStreamCount = TypeCount;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaType(
        _In_ DWORD dwMuxStreamIndex,
        _COM_Outptr_ IMFMediaType** ppMediaType) override
    {
        *ppMediaType = nullptr;
        if (dwMuxStreamIndex >= TypeCount)
            return MF_E_INVALIDSTREAMNUMBER;
        *ppMediaType = Types[dwMuxStreamIndex];
        (*ppMediaType)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    GetStreamConfigurationCount(
        _Out_ DWORD* pdwCount) override
    {
        MpLock Lock(&Section);

        *pdwCount = ConfigurationCount;
        return S_OK;
    }

    STDMETHODIMP
    AddStreamConfiguration(
        _In_ ULONGLONG ullStreamMask) override
    {
        MpLock Lock(&Section);
        ULONGLONG* Grown;
        DWORD Position;

        /* A combination may only name streams the type has */
        if (TypeCount < 64 && (ullStreamMask >> TypeCount) != 0)
            return MF_E_INVALIDREQUEST;

        /* The list stays sorted, so finding the place also finds a duplicate */
        for (Position = 0; Position < ConfigurationCount && Configurations[Position] < ullStreamMask; Position++)
        {
        }
        if (Position < ConfigurationCount && Configurations[Position] == ullStreamMask)
            return S_FALSE;

        Grown = static_cast<ULONGLONG*>(CoTaskMemRealloc(Configurations,
                                                          (ConfigurationCount + 1) * sizeof(*Configurations)));
        if (Grown == nullptr)
            return E_OUTOFMEMORY;
        Configurations = Grown;
        memmove(&Configurations[Position + 1], &Configurations[Position],
                (ConfigurationCount - Position) * sizeof(*Configurations));
        Configurations[Position] = ullStreamMask;
        ConfigurationCount++;
        return S_OK;
    }

    STDMETHODIMP
    RemoveStreamConfiguration(
        _In_ ULONGLONG ullStreamMask) override
    {
        MpLock Lock(&Section);
        DWORD Position;

        for (Position = 0; Position < ConfigurationCount; Position++)
        {
            if (Configurations[Position] == ullStreamMask)
            {
                memmove(&Configurations[Position], &Configurations[Position + 1],
                        (ConfigurationCount - Position - 1) * sizeof(*Configurations));
                ConfigurationCount--;
                return S_OK;
            }
        }
        return S_FALSE;
    }

    STDMETHODIMP
    GetStreamConfiguration(
        _In_ DWORD ulIndex,
        _Out_ ULONGLONG* pullStreamMask) override
    {
        MpLock Lock(&Section);

        *pullStreamMask = 0;
        if (ulIndex >= ConfigurationCount)
            return MF_E_INVALIDINDEX;
        *pullStreamMask = Configurations[ulIndex];
        return S_OK;
    }

private:
    ~MpMuxTypeManager()
    {
        DWORD Index;

        for (Index = 0; Index < TypeCount; Index++)
            Types[Index]->Release();
        CoTaskMemFree(Types);
        CoTaskMemFree(Configurations);
        DeleteCriticalSection(&Section);
    }

    LONG RefCount;
    CRITICAL_SECTION Section;
    IMFMediaType** Types;
    DWORD TypeCount;
    ULONGLONG* Configurations;
    DWORD ConfigurationCount;
};

STDAPI
MFCreateMuxStreamMediaType(
    _In_ IMFCollection* pMediaTypesToMux,
    _COM_Outptr_ IMFMediaType** ppMuxMediaType)
{
    RxComPtr<IMFMediaType> Type;
    MpMuxTypeManager* Manager;
    HRESULT hr;

    *ppMuxMediaType = nullptr;
    Manager = new (std::nothrow) MpMuxTypeManager;
    if (Manager == nullptr)
        return E_OUTOFMEMORY;

    hr = Manager->Initialize(pMediaTypesToMux);
    if (SUCCEEDED(hr))
        hr = MpCreateMediaType(Type.Put());
    if (SUCCEEDED(hr))
        hr = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_MultiplexedFrames);
    if (SUCCEEDED(hr))
        hr = Type->SetUnknown(MF_MEDIATYPE_MULTIPLEXED_MANAGER, Manager);
    Manager->Release();
    if (FAILED(hr))
        return hr;

    *ppMuxMediaType = Type.Copy();
    return S_OK;
}
