/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Presentation and stream descriptors, media type handlers and their serialized form
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <vector>

/* Descriptors marshal free threaded, through a marshaler made on first use */
static
HRESULT
MpQueryFreeThreadedMarshaler(
    _In_ IUnknown* Outer,
    _Inout_ IUnknown** Slot,
    _COM_Outptr_ void** Object)
{
    IUnknown* Created;
    HRESULT hr;

    if (ReadPointerAcquire(reinterpret_cast<PVOID*>(Slot)) == nullptr)
    {
        hr = CoCreateFreeThreadedMarshaler(Outer, &Created);
        if (FAILED(hr))
        {
            *Object = nullptr;
            return hr;
        }
        if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID*>(Slot), Created, nullptr) != nullptr)
            Created->Release();
    }
    return (*Slot)->QueryInterface(IID_IMarshal, Object);
}

/* A stream descriptor is its own media type handler */
class MpStreamDescriptor final : public MpAttributes<IMFStreamDescriptor>, public IMFMediaTypeHandler
{
public:
    MpStreamDescriptor(
        _In_ DWORD Identifier) : RefCount(1), Identifier(Identifier), Marshaler(nullptr)
    {
    }

    HRESULT
    AddType(
        _In_opt_ IMFMediaType* Type)
    {
        Types.emplace_back(Type);
        return S_OK;
    }

    RX_DECLARE_IUNKNOWN

    /* IMFStreamDescriptor */
    STDMETHODIMP
    GetStreamIdentifier(
        _Out_ DWORD* Result) override
    {
        *Result = Identifier;
        return S_OK;
    }

    STDMETHODIMP
    GetMediaTypeHandler(
        _Outptr_ IMFMediaTypeHandler** Handler) override
    {
        *Handler = static_cast<IMFMediaTypeHandler*>(this);
        AddRef();
        return S_OK;
    }

    /* IMFMediaTypeHandler */
    STDMETHODIMP
    IsMediaTypeSupported(
        _In_ IMFMediaType* MediaType,
        _Outptr_opt_result_maybenull_ IMFMediaType** Closest) override;

    STDMETHODIMP
    GetMediaTypeCount(
        _Out_ DWORD* Count) override;

    STDMETHODIMP
    GetMediaTypeByIndex(
        _In_ DWORD Index,
        _Outptr_ IMFMediaType** Type) override;

    STDMETHODIMP
    SetCurrentMediaType(
        _In_ IMFMediaType* MediaType) override;

    STDMETHODIMP
    GetCurrentMediaType(
        _Outptr_ IMFMediaType** MediaType) override;

    STDMETHODIMP
    GetMajorType(
        _Out_ GUID* MajorType) override;

    /* Used by MFStreamDescriptorProtectMediaType */
    HRESULT
    Protect(
        _In_ REFGUID Subtype);

    std::vector<RxComPtr<IMFMediaType>> Types;
    RxComPtr<IMFMediaType> Current;

private:
    ~MpStreamDescriptor()
    {
        if (Marshaler != nullptr)
            Marshaler->Release();
    }

    LONG RefCount;
    DWORD Identifier = 0;
    IUnknown* Marshaler;
};

RX_IMPLEMENT_REFCOUNT(MpStreamDescriptor)

/* Private identity, so the module can find its own stream descriptors behind an interface */
static const GUID MpStreamDescriptorIdentity =
    { 0x5a1c6e0d, 0x0f27, 0x4d8e, { 0x9b, 0x64, 0x1d, 0x52, 0xa0, 0xc3, 0x77, 0x18 } };

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) ||
        IsEqualIID(riid, IID_IMFStreamDescriptor))
    {
        *ppvObject = static_cast<IMFStreamDescriptor*>(this);
    }
    else if (IsEqualIID(riid, IID_IMFMediaTypeHandler))
    {
        *ppvObject = static_cast<IMFMediaTypeHandler*>(this);
    }
    else if (IsEqualIID(riid, IID_IMarshal))
    {
        return MpQueryFreeThreadedMarshaler(static_cast<IMFStreamDescriptor*>(this), &Marshaler, ppvObject);
    }
    else if (IsEqualIID(riid, MpStreamDescriptorIdentity))
    {
        *ppvObject = this;
    }
    else
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

/* A type fits when the major type and subtype agree and every attribute both carry is equal */
static
BOOLEAN
MpIsTypeAccepted(
    _In_ IMFMediaType* Offered,
    _In_ IMFMediaType* Listed)
{
    GUID OfferedMajor;
    GUID OfferedSubtype;
    GUID ListedMajor;
    GUID ListedSubtype;
    BOOL Same = FALSE;

    if (FAILED(Offered->GetGUID(MF_MT_MAJOR_TYPE, &OfferedMajor)) ||
        FAILED(Offered->GetGUID(MF_MT_SUBTYPE, &OfferedSubtype)) ||
        FAILED(Listed->GetGUID(MF_MT_MAJOR_TYPE, &ListedMajor)) ||
        FAILED(Listed->GetGUID(MF_MT_SUBTYPE, &ListedSubtype)))
    {
        return FALSE;
    }

    if (!IsEqualGUID(OfferedMajor, ListedMajor) || !IsEqualGUID(OfferedSubtype, ListedSubtype))
        return FALSE;

    return SUCCEEDED(Listed->Compare(Offered, MF_ATTRIBUTES_MATCH_INTERSECTION, &Same)) && Same;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::IsMediaTypeSupported(
    _In_ IMFMediaType* MediaType,
    _Outptr_opt_result_maybenull_ IMFMediaType** Closest)
{
    MpLock Guard(&Attributes.Section);

    if (Closest != nullptr)
        *Closest = nullptr;
    if (MediaType == nullptr)
        return E_POINTER;

    for (const RxComPtr<IMFMediaType>& Each : Types)
    {
        if (Each.Get() != nullptr && MpIsTypeAccepted(MediaType, Each.Get()))
            return S_OK;
    }
    return MF_E_INVALIDMEDIATYPE;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::GetMediaTypeCount(
    _Out_ DWORD* Count)
{
    MpLock Guard(&Attributes.Section);

    if (Count == nullptr)
        return E_POINTER;
    *Count = static_cast<DWORD>(Types.size());
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::GetMediaTypeByIndex(
    _In_ DWORD Index,
    _Outptr_ IMFMediaType** Type)
{
    MpLock Guard(&Attributes.Section);

    if (Type == nullptr)
        return E_POINTER;
    if (Index >= Types.size())
        return MF_E_NO_MORE_TYPES;
    *Type = Types[Index].Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::SetCurrentMediaType(
    _In_ IMFMediaType* MediaType)
{
    MpLock Guard(&Attributes.Section);

    if (MediaType == nullptr)
        return E_POINTER;
    Current = MediaType;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::GetCurrentMediaType(
    _Outptr_ IMFMediaType** MediaType)
{
    MpLock Guard(&Attributes.Section);

    if (MediaType == nullptr)
        return E_POINTER;
    *MediaType = nullptr;
    if (Current.Get() == nullptr)
        return MF_E_NOT_INITIALIZED;
    *MediaType = Current.Copy();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
MpStreamDescriptor::GetMajorType(
    _Out_ GUID* MajorType)
{
    MpLock Guard(&Attributes.Section);
    IMFMediaType* Source;

    if (MajorType == nullptr)
        return E_POINTER;

    Source = Current.Get();
    if (Source == nullptr && !Types.empty())
        Source = Types[0].Get();
    if (Source == nullptr)
        return MF_E_NOT_INITIALIZED;
    return Source->GetGUID(MF_MT_MAJOR_TYPE, MajorType);
}

HRESULT
MpStreamDescriptor::Protect(
    _In_ REFGUID Subtype)
{
    MpLock Guard(&Attributes.Section);
    RxComPtr<IMFMediaType> Wrapped;
    HRESULT hr;

    /* Every listed type moves behind the protected major type; the current type stays as it is */
    for (RxComPtr<IMFMediaType>& Each : Types)
    {
        if (Each.Get() == nullptr)
            continue;
        hr = MFWrapMediaType(Each.Get(), MFMediaType_Protected, Subtype, Wrapped.Put());
        if (FAILED(hr))
            return hr;
        Each = Wrapped;
    }
    return S_OK;
}

STDAPI
MFCreateStreamDescriptor(
    _In_ DWORD dwStreamIdentifier,
    _In_ DWORD cMediaTypes,
    _In_reads_(cMediaTypes) IMFMediaType** apMediaTypes,
    _Outptr_ IMFStreamDescriptor** ppDescriptor)
{
    MpStreamDescriptor* Created;
    DWORD Index;

    if (ppDescriptor == nullptr)
        return E_POINTER;
    if (cMediaTypes == 0 || apMediaTypes == nullptr)
        return E_INVALIDARG;

    Created = new (std::nothrow) MpStreamDescriptor(dwStreamIdentifier);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < cMediaTypes; Index++)
        Created->AddType(apMediaTypes[Index]);

    *ppDescriptor = Created;
    return S_OK;
}

/* Subtype is what the protected wrappers announce */
EXTERN_C
HRESULT
WINAPI
MFStreamDescriptorProtectMediaType(
    _In_ IMFStreamDescriptor* Descriptor,
    _In_ REFGUID Subtype)
{
    MpStreamDescriptor* Own;
    HRESULT hr;

    if (Descriptor == nullptr)
        return E_POINTER;
    if (FAILED(Descriptor->QueryInterface(MpStreamDescriptorIdentity, reinterpret_cast<void**>(&Own))))
        return E_INVALIDARG;

    hr = Own->Protect(Subtype);
    Own->Release();
    return hr;
}

struct MpStreamEntry
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    BOOL Selected;
};

class MpPresentationDescriptor final : public MpAttributes<IMFPresentationDescriptor>
{
public:
    MpPresentationDescriptor() : RefCount(1), Marshaler(nullptr) {}

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetStreamDescriptorCount(
        _Out_ DWORD* Count) override
    {
        MpLock Guard(&Attributes.Section);

        *Count = static_cast<DWORD>(Streams.size());
        return S_OK;
    }

    STDMETHODIMP
    GetStreamDescriptorByIndex(
        _In_ DWORD Index,
        _Out_ BOOL* Selected,
        _Outptr_ IMFStreamDescriptor** Descriptor) override
    {
        MpLock Guard(&Attributes.Section);

        if (Index >= Streams.size())
            return E_INVALIDARG;
        *Selected = Streams[Index].Selected;
        *Descriptor = Streams[Index].Descriptor.Copy();
        return S_OK;
    }

    STDMETHODIMP
    SelectStream(
        _In_ DWORD Index) override
    {
        MpLock Guard(&Attributes.Section);

        if (Index >= Streams.size())
            return E_INVALIDARG;
        Streams[Index].Selected = TRUE;
        return S_OK;
    }

    STDMETHODIMP
    DeselectStream(
        _In_ DWORD Index) override
    {
        MpLock Guard(&Attributes.Section);

        if (Index >= Streams.size())
            return E_INVALIDARG;
        Streams[Index].Selected = FALSE;
        return S_OK;
    }

    STDMETHODIMP
    Clone(
        _Outptr_ IMFPresentationDescriptor** Copy) override;

    std::vector<MpStreamEntry> Streams;

private:
    ~MpPresentationDescriptor()
    {
        if (Marshaler != nullptr)
            Marshaler->Release();
    }

    LONG RefCount;
    IUnknown* Marshaler;
};

RX_IMPLEMENT_REFCOUNT(MpPresentationDescriptor)

HRESULT
STDMETHODCALLTYPE
MpPresentationDescriptor::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) ||
        IsEqualIID(riid, IID_IMFPresentationDescriptor))
    {
        *ppvObject = static_cast<IMFPresentationDescriptor*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IMarshal))
        return MpQueryFreeThreadedMarshaler(static_cast<IMFPresentationDescriptor*>(this), &Marshaler, ppvObject);

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
STDMETHODCALLTYPE
MpPresentationDescriptor::Clone(
    _Outptr_ IMFPresentationDescriptor** Copy)
{
    MpPresentationDescriptor* Created;
    HRESULT hr;

    if (Copy == nullptr)
        return E_POINTER;

    Created = new (std::nothrow) MpPresentationDescriptor;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    {
        MpLock Guard(&Attributes.Section);

        Created->Streams = Streams;
        hr = Attributes.CopyAllItems(Created);
    }
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Copy = Created;
    return S_OK;
}

STDAPI
MFCreatePresentationDescriptor(
    _In_ DWORD cStreamDescriptors,
    _In_reads_opt_(cStreamDescriptors) IMFStreamDescriptor** apStreamDescriptors,
    _Outptr_ IMFPresentationDescriptor** ppPresentationDescriptor)
{
    MpPresentationDescriptor* Created;
    MpStreamEntry Entry;
    DWORD Index;

    if (ppPresentationDescriptor == nullptr)
        return E_POINTER;
    if (cStreamDescriptors != 0 && apStreamDescriptors == nullptr)
        return E_INVALIDARG;

    for (Index = 0; Index < cStreamDescriptors; Index++)
    {
        if (apStreamDescriptors[Index] == nullptr)
            return E_INVALIDARG;
    }

    Created = new (std::nothrow) MpPresentationDescriptor;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Entry.Selected = FALSE;
    for (Index = 0; Index < cStreamDescriptors; Index++)
    {
        Entry.Descriptor = apStreamDescriptors[Index];
        Created->Streams.push_back(Entry);
    }

    *ppPresentationDescriptor = Created;
    return S_OK;
}

/* Grows a serialized descriptor */
class MpWriter
{
public:
    VOID
    Put(
        _In_reads_bytes_(Size) const VOID* Data,
        _In_ SIZE_T Size)
    {
        const BYTE* Bytes = static_cast<const BYTE*>(Data);

        Buffer.insert(Buffer.end(), Bytes, Bytes + Size);
    }

    VOID
    PutDword(
        _In_ DWORD Value)
    {
        Put(&Value, sizeof(Value));
    }

    /* The size of an attribute blob, then the blob */
    HRESULT
    PutAttributes(
        _In_ IMFAttributes* Attributes)
    {
        UINT32 Size;
        SIZE_T Start;
        HRESULT hr;

        hr = MFGetAttributesAsBlobSize(Attributes, &Size);
        if (FAILED(hr))
            return hr;

        PutDword(Size);
        Start = Buffer.size();
        Buffer.resize(Start + Size);
        return MFGetAttributesAsBlob(Attributes, Buffer.data() + Start, Size);
    }

    std::vector<BYTE> Buffer;
};

/* Walks a serialized descriptor, failing on anything that runs past the end */
class MpReader
{
public:
    MpReader(
        _In_reads_bytes_(Size) const BYTE* Data,
        _In_ DWORD Size) : Data(Data), Size(Size), Offset(0)
    {
    }

    HRESULT
    GetDword(
        _Out_ DWORD* Value)
    {
        if (Size - Offset < sizeof(*Value))
            return E_INVALIDARG;
        memcpy(Value, Data + Offset, sizeof(*Value));
        Offset += sizeof(*Value);
        return S_OK;
    }

    HRESULT
    GetAttributes(
        _In_ IMFAttributes* Attributes)
    {
        DWORD Length;
        HRESULT hr;

        hr = GetDword(&Length);
        if (FAILED(hr))
            return hr;
        if (Size - Offset < Length)
            return E_INVALIDARG;

        hr = MFInitAttributesFromBlob(Attributes, Data + Offset, Length);
        Offset += Length;
        return hr;
    }

    HRESULT
    GetMediaType(
        _Outptr_ IMFMediaType** Type)
    {
        HRESULT hr;

        hr = MFCreateMediaType(Type);
        if (FAILED(hr))
            return hr;
        hr = GetAttributes(*Type);
        if (FAILED(hr))
        {
            (*Type)->Release();
            *Type = nullptr;
        }
        return hr;
    }

private:
    const BYTE* Data;
    DWORD Size;
    DWORD Offset;
};

/* The version and reserved fields that open the serialized form */
#define MP_PD_VERSION           1

STDAPI
MFSerializePresentationDescriptor(
    _In_ IMFPresentationDescriptor* pPD,
    _Out_ DWORD* pcbData,
    _Outptr_result_bytebuffer_(*pcbData) BYTE** ppbData)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    RxComPtr<IMFMediaTypeHandler> Handler;
    RxComPtr<IMFMediaType> Type;
    MpWriter Writer;
    DWORD StreamCount = 0;
    DWORD TypeCount = 0;
    DWORD Identifier = 0;
    DWORD Stream;
    DWORD Index;
    BOOL Selected;
    HRESULT hr;

    if (pPD == nullptr || pcbData == nullptr || ppbData == nullptr)
        return E_POINTER;

    hr = pPD->GetStreamDescriptorCount(&StreamCount);
    if (FAILED(hr))
        return hr;

    Writer.PutDword(MP_PD_VERSION);
    Writer.PutDword(0);
    Writer.PutDword(StreamCount);

    for (Stream = 0; Stream < StreamCount && SUCCEEDED(hr); Stream++)
    {
        hr = pPD->GetStreamDescriptorByIndex(Stream, &Selected, Descriptor.Put());
        if (SUCCEEDED(hr))
            hr = Descriptor->GetStreamIdentifier(&Identifier);
        if (SUCCEEDED(hr))
            hr = Descriptor->GetMediaTypeHandler(Handler.Put());
        if (FAILED(hr))
            break;

        Writer.PutDword(Selected ? 1 : 0);
        Writer.PutDword(Identifier);

        if (SUCCEEDED(Handler->GetCurrentMediaType(Type.Put())))
        {
            Writer.PutDword(1);
            hr = Writer.PutAttributes(Type.Get());
        }
        else
        {
            Writer.PutDword(0);
        }

        if (SUCCEEDED(hr))
            hr = Handler->GetMediaTypeCount(&TypeCount);
        if (SUCCEEDED(hr))
            Writer.PutDword(TypeCount);
        for (Index = 0; Index < TypeCount && SUCCEEDED(hr); Index++)
        {
            hr = Handler->GetMediaTypeByIndex(Index, Type.Put());
            if (FAILED(hr))
                break;
            if (Type.Get() == nullptr)
            {
                Writer.PutDword(0);
                continue;
            }
            Writer.PutDword(1);
            hr = Writer.PutAttributes(Type.Get());
        }

        if (SUCCEEDED(hr))
            hr = Writer.PutAttributes(Descriptor.Get());
    }

    if (SUCCEEDED(hr))
        hr = Writer.PutAttributes(pPD);
    if (FAILED(hr))
        return hr;
    Writer.PutDword(0);

    *ppbData = static_cast<BYTE*>(CoTaskMemAlloc(Writer.Buffer.size()));
    if (*ppbData == nullptr)
        return E_OUTOFMEMORY;
    memcpy(*ppbData, Writer.Buffer.data(), Writer.Buffer.size());
    *pcbData = static_cast<DWORD>(Writer.Buffer.size());
    return S_OK;
}

/* One stream of a serialized descriptor */
static
HRESULT
MpReadStream(
    _Inout_ MpReader& Reader,
    _Out_ BOOL* Selected,
    _Outptr_ IMFStreamDescriptor** Result)
{
    RxComPtr<IMFMediaType> Current;
    RxComPtr<IMFMediaType> Type;
    MpStreamDescriptor* Created;
    DWORD Identifier = 0;
    DWORD HasCurrent = 0;
    DWORD TypeCount = 0;
    DWORD Present;
    DWORD Flag;
    DWORD Index;
    HRESULT hr;

    hr = Reader.GetDword(&Flag);
    if (SUCCEEDED(hr))
        hr = Reader.GetDword(&Identifier);
    if (SUCCEEDED(hr))
        hr = Reader.GetDword(&HasCurrent);
    if (FAILED(hr))
        return hr;

    if (HasCurrent != 0)
    {
        hr = Reader.GetMediaType(Current.Put());
        if (FAILED(hr))
            return hr;
    }

    hr = Reader.GetDword(&TypeCount);
    if (FAILED(hr))
        return hr;

    Created = new (std::nothrow) MpStreamDescriptor(Identifier);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < TypeCount && SUCCEEDED(hr); Index++)
    {
        hr = Reader.GetDword(&Present);
        if (FAILED(hr))
            break;
        Type.Reset();
        if (Present != 0)
            hr = Reader.GetMediaType(Type.Put());
        if (SUCCEEDED(hr))
            hr = Created->AddType(Type.Get());
    }

    if (SUCCEEDED(hr))
        hr = Reader.GetAttributes(Created);
    if (SUCCEEDED(hr) && Current.Get() != nullptr)
        hr = Created->SetCurrentMediaType(Current.Get());
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Selected = Flag != 0;
    *Result = Created;
    return S_OK;
}

STDAPI
MFDeserializePresentationDescriptor(
    _In_ DWORD cbData,
    _In_reads_(cbData) BYTE* pbData,
    _Outptr_ IMFPresentationDescriptor** ppPD)
{
    RxComPtr<IMFStreamDescriptor> Descriptor;
    MpPresentationDescriptor* Created;
    MpReader Reader(pbData, cbData);
    MpStreamEntry Entry;
    DWORD Version;
    DWORD Reserved;
    DWORD StreamCount = 0;
    DWORD Trailer;
    DWORD Index;
    HRESULT hr;

    if (pbData == nullptr || ppPD == nullptr)
        return E_POINTER;

    hr = Reader.GetDword(&Version);
    if (SUCCEEDED(hr))
        hr = Reader.GetDword(&Reserved);
    if (SUCCEEDED(hr))
        hr = Reader.GetDword(&StreamCount);
    if (FAILED(hr))
        return hr;

    Created = new (std::nothrow) MpPresentationDescriptor;
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < StreamCount && SUCCEEDED(hr); Index++)
    {
        hr = MpReadStream(Reader, &Entry.Selected, Descriptor.Put());
        if (SUCCEEDED(hr))
        {
            Entry.Descriptor = Descriptor;
            Created->Streams.push_back(Entry);
        }
    }

    if (SUCCEEDED(hr))
        hr = Reader.GetAttributes(Created);
    if (SUCCEEDED(hr))
        hr = Reader.GetDword(&Trailer);
    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *ppPD = Created;
    return S_OK;
}
