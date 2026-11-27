/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation objects for transforms
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* Names the activate class through IPersist, as Windows reports it */
static const CLSID MpHardwareActivateClsid =
    { 0xf6b25342, 0x3326, 0x4956, { 0x8b, 0xc6, 0x88, 0xa8, 0x9b, 0x20, 0x3a, 0xa7 } };

/* Adapter instance path a driver registered transform was found under */
static const GUID MpDeviceInstanceIdAttribute =
    { 0x556155e0, 0x8b27, 0x44ac, { 0x8d, 0xbf, 0x25, 0x47, 0xb9, 0xbd, 0x71, 0x12 } };

/*
 * Creates a transform the first time it is asked for and hands that same object out until shut down.
 * With a class factory the object comes from it, otherwise from MFT_TRANSFORM_CLSID_Attribute.
 */
class MpTransformActivate final : public MpAttributes<IMFActivate>, public IPersistStream
{
public:
    explicit
    MpTransformActivate(
        _In_opt_ IClassFactory* Factory) : RefCount(1), Marshaler(nullptr), Factory(Factory), Object(nullptr),
                                           Attempted(FALSE)
    {
        if (Factory != nullptr)
            Factory->AddRef();
    }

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

    STDMETHODIMP
    ActivateObject(
        _In_ REFIID riid,
        _Outptr_ void** ppv) override;

    STDMETHODIMP
    ShutdownObject(VOID) override;

    STDMETHODIMP
    DetachObject(VOID) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetClassID(
        _Out_ CLSID* pClassID) override
    {
        if (pClassID == nullptr)
            return E_POINTER;
        *pClassID = MpHardwareActivateClsid;
        return S_OK;
    }

    STDMETHODIMP
    IsDirty(VOID) override
    {
        return S_OK;
    }

    STDMETHODIMP
    Load(
        _In_ IStream* pStm) override;

    STDMETHODIMP
    Save(
        _In_ IStream* pStm,
        _In_ BOOL fClearDirty) override;

    STDMETHODIMP
    GetSizeMax(
        _Out_ ULARGE_INTEGER* pcbSize) override
    {
        return E_NOTIMPL;
    }

private:
    ~MpTransformActivate()
    {
        if (Object != nullptr)
            Object->Release();
        if (Factory != nullptr)
            Factory->Release();
        if (Marshaler != nullptr)
            Marshaler->Release();
    }

    HRESULT
    CreateFromClsid(VOID);

    HRESULT
    CreateFromFactory(VOID);

    LONG RefCount;
    IUnknown* Marshaler;
    IClassFactory* Factory;
    IUnknown* Object;
    BOOL Attempted;
};

HRESULT
STDMETHODCALLTYPE
MpTransformActivate::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    IUnknown* Created;
    HRESULT hr;

    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) || IsEqualIID(riid, IID_IMFActivate))
    {
        *ppvObject = static_cast<IMFActivate*>(this);
        AddRef();
        return S_OK;
    }

    if (IsEqualIID(riid, IID_IPersist) || IsEqualIID(riid, IID_IPersistStream))
    {
        *ppvObject = static_cast<IPersistStream*>(this);
        AddRef();
        return S_OK;
    }

    /* Activates are free threaded, so the marshaler only passes the pointer along */
    if (IsEqualIID(riid, IID_IMarshal))
    {
        if (ReadPointerAcquire(reinterpret_cast<PVOID*>(&Marshaler)) == nullptr)
        {
            hr = CoCreateFreeThreadedMarshaler(static_cast<IMFActivate*>(this), &Created);
            if (FAILED(hr))
            {
                *ppvObject = nullptr;
                return hr;
            }
            if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID*>(&Marshaler), Created, nullptr) != nullptr)
                Created->Release();
        }
        return Marshaler->QueryInterface(riid, ppvObject);
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

/* CoRegisterDeviceCatalog and CoRevokeDeviceCatalog, which only combase exports */
typedef HRESULT (WINAPI *PFN_REGISTER_DEVICE_CATALOG)(PCWSTR, CO_DEVICE_CATALOG_COOKIE*);
typedef HRESULT (WINAPI *PFN_REVOKE_DEVICE_CATALOG)(CO_DEVICE_CATALOG_COOKIE);

static
FARPROC
MpCombaseExport(
    _In_z_ PCSTR Name)
{
    HMODULE Combase = GetModuleHandleW(L"combase.dll");

    return Combase != nullptr ? GetProcAddress(Combase, Name) : nullptr;
}

/* Verifies the merit a transform claims against the one it was registered with */
static
HRESULT
MpCheckMerit(
    _In_ IMFActivate* Activate,
    _In_ IUnknown* Transform)
{
    UINT32 Registered;
    DWORD Merit = 0;
    HRESULT hr;

    if (FAILED(Activate->GetUINT32(MFT_CODEC_MERIT_Attribute, &Registered)))
        return S_OK;

    hr = MFGetMFTMerit(Transform, 0, nullptr, &Merit);
    if (FAILED(hr))
        return hr;
    return Merit >= Registered ? S_OK : MF_E_INVALID_CODEC_MERIT;
}

static
HRESULT
MpStreamWrite(
    _In_ IStream* Stream,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ ULONG Size)
{
    ULONG Written = 0;
    HRESULT hr;

    hr = Stream->Write(Data, Size, &Written);
    return SUCCEEDED(hr) && Written != Size ? E_FAIL : hr;
}

static
HRESULT
MpStreamRead(
    _In_ IStream* Stream,
    _Out_writes_bytes_(Size) VOID* Data,
    _In_ ULONG Size)
{
    ULONG Read = 0;
    HRESULT hr;

    hr = Stream->Read(Data, Size, &Read);
    return SUCCEEDED(hr) && Read != Size ? E_INVALIDARG : hr;
}

static
HRESULT
MpStreamWriteBool(
    _In_ IStream* Stream,
    _In_ BOOL Value)
{
    return MpStreamWrite(Stream, &Value, sizeof(Value));
}

typedef HRESULT MP_SAVE_VALUE(IUnknown* Value, IStream* Stream);

/* An IUnknown attribute saved as a flag and, when present, what SaveValue writes for it */
static
HRESULT
MpSaveUnknownAttribute(
    _In_ IMFAttributes* Attributes,
    _In_ REFGUID Key,
    _In_ REFIID Riid,
    _In_ IStream* Stream,
    _In_ MP_SAVE_VALUE* SaveValue)
{
    IUnknown* Value;
    HRESULT hr;

    if (FAILED(Attributes->GetUnknown(Key, Riid, reinterpret_cast<void**>(&Value))))
        return MpStreamWriteBool(Stream, FALSE);

    hr = MpStreamWriteBool(Stream, TRUE);
    if (SUCCEEDED(hr))
        hr = SaveValue(Value, Stream);
    Value->Release();
    return hr;
}

/* A preferred output type goes as a second present flag and the type's attributes */
static
HRESULT
MpSaveMediaType(
    _In_ IUnknown* Value,
    _In_ IStream* Stream)
{
    HRESULT hr = MpStreamWriteBool(Stream, TRUE);

    if (SUCCEEDED(hr))
        hr = MFSerializeAttributesToStream(static_cast<IMFMediaType*>(Value), 0, Stream);
    return hr;
}

static
HRESULT
MpSaveProfile(
    _In_ IUnknown* Value,
    _In_ IStream* Stream)
{
    return MFSerializeAttributesToStream(static_cast<IMFAttributes*>(Value), 0, Stream);
}

/* The field of use unlock object is marshaled, with its size and a reserved word ahead of the data */
static
HRESULT
MpSaveMarshaled(
    _In_ IUnknown* Value,
    _In_ IStream* Stream)
{
    IStream* Marshaled;
    HGLOBAL Memory = nullptr;
    STATSTG Stat = {};
    DWORD Header[2];
    HRESULT hr;

    hr = CreateStreamOnHGlobal(nullptr, TRUE, &Marshaled);
    if (FAILED(hr))
        return hr;

    hr = CoMarshalInterface(Marshaled, IID_IUnknown, Value, MSHCTX_LOCAL, nullptr, MSHLFLAGS_NORMAL);
    if (SUCCEEDED(hr))
        hr = Marshaled->Stat(&Stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr))
        hr = GetHGlobalFromStream(Marshaled, &Memory);
    if (SUCCEEDED(hr))
    {
        Header[0] = Stat.cbSize.LowPart;
        Header[1] = 0;
        hr = MpStreamWrite(Stream, Header, sizeof(Header));
        if (SUCCEEDED(hr))
        {
            hr = MpStreamWrite(Stream, GlobalLock(Memory), Header[0]);
            GlobalUnlock(Memory);
        }
    }
    Marshaled->Release();
    return hr;
}

static
HRESULT
MpLoadMarshaled(
    _In_ IStream* Stream,
    _Outptr_ IUnknown** Value)
{
    IStream* Marshaled;
    HGLOBAL Memory;
    DWORD Header[2];
    HRESULT hr;

    hr = MpStreamRead(Stream, Header, sizeof(Header));
    if (FAILED(hr))
        return hr;

    Memory = GlobalAlloc(GMEM_MOVEABLE, Header[0]);
    if (Memory == nullptr)
        return E_OUTOFMEMORY;
    hr = MpStreamRead(Stream, GlobalLock(Memory), Header[0]);
    GlobalUnlock(Memory);
    if (FAILED(hr))
    {
        GlobalFree(Memory);
        return hr;
    }

    hr = CreateStreamOnHGlobal(Memory, TRUE, &Marshaled);
    if (FAILED(hr))
    {
        GlobalFree(Memory);
        return hr;
    }
    hr = CoUnmarshalInterface(Marshaled, IID_IUnknown, reinterpret_cast<void**>(Value));
    Marshaled->Release();
    return hr;
}

/* After the attributes come the preferred output type, the encoder profile and the field of use unlock */
HRESULT
STDMETHODCALLTYPE
MpTransformActivate::Save(
    _In_ IStream* pStm,
    _In_ BOOL fClearDirty)
{
    IMFAttributes* Self = static_cast<IMFActivate*>(this);
    HRESULT hr;

    UNREFERENCED_PARAMETER(fClearDirty);

    if (pStm == nullptr)
        return E_INVALIDARG;

    hr = MFSerializeAttributesToStream(Self, 0, pStm);
    if (SUCCEEDED(hr))
        hr = MpSaveUnknownAttribute(Self, MFT_PREFERRED_OUTPUTTYPE_Attribute, IID_IMFMediaType, pStm, MpSaveMediaType);
    if (SUCCEEDED(hr))
        hr = MpSaveUnknownAttribute(Self, MFT_PREFERRED_ENCODER_PROFILE, IID_IMFAttributes, pStm, MpSaveProfile);
    if (SUCCEEDED(hr))
        hr = MpSaveUnknownAttribute(Self, MFT_FIELDOFUSE_UNLOCK_Attribute, IID_IUnknown, pStm, MpSaveMarshaled);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
MpTransformActivate::Load(
    _In_ IStream* pStm)
{
    IMFAttributes* Self = static_cast<IMFActivate*>(this);
    IMFMediaType* MediaType;
    IMFAttributes* Profile;
    IUnknown* Unlock;
    BOOL Present;
    HRESULT hr;

    if (pStm == nullptr)
        return E_INVALIDARG;

    hr = MFDeserializeAttributesFromStream(Self, 0, pStm);
    if (FAILED(hr))
        return hr;

    hr = MpStreamRead(pStm, &Present, sizeof(Present));
    if (SUCCEEDED(hr) && Present)
    {
        hr = MpStreamRead(pStm, &Present, sizeof(Present));
        if (SUCCEEDED(hr) && Present)
        {
            hr = MpCreateMediaType(&MediaType);
            if (SUCCEEDED(hr))
            {
                hr = MFDeserializeAttributesFromStream(MediaType, 0, pStm);
                if (SUCCEEDED(hr))
                    hr = Self->SetUnknown(MFT_PREFERRED_OUTPUTTYPE_Attribute, MediaType);
                MediaType->Release();
            }
        }
    }

    if (SUCCEEDED(hr))
        hr = MpStreamRead(pStm, &Present, sizeof(Present));
    if (SUCCEEDED(hr) && Present)
    {
        hr = MpCreateAttributes(&Profile);
        if (SUCCEEDED(hr))
        {
            hr = MFDeserializeAttributesFromStream(Profile, 0, pStm);
            if (SUCCEEDED(hr))
                hr = Self->SetUnknown(MFT_PREFERRED_ENCODER_PROFILE, Profile);
            Profile->Release();
        }
    }

    if (SUCCEEDED(hr))
        hr = MpStreamRead(pStm, &Present, sizeof(Present));
    if (SUCCEEDED(hr) && Present)
    {
        hr = MpLoadMarshaled(pStm, &Unlock);
        if (SUCCEEDED(hr))
        {
            hr = Self->SetUnknown(MFT_FIELDOFUSE_UNLOCK_Attribute, Unlock);
            Unlock->Release();
        }
    }
    return hr;
}

HRESULT
MpTransformActivate::CreateFromClsid(VOID)
{
    PFN_REGISTER_DEVICE_CATALOG Register;
    PFN_REVOKE_DEVICE_CATALOG Revoke = nullptr;
    IMFTransform* Transform = nullptr;
    CO_DEVICE_CATALOG_COOKIE Cookie = nullptr;
    PWSTR DeviceInstanceId = nullptr;
    UINT32 Length;
    CLSID Clsid;
    HRESULT hr;

    hr = Attributes.GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid);
    if (FAILED(hr))
        return hr;

    /* A driver registered transform finds its adapter through the device catalog */
    if (SUCCEEDED(Attributes.GetAllocatedString(MpDeviceInstanceIdAttribute, &DeviceInstanceId, &Length)))
    {
        Register = reinterpret_cast<PFN_REGISTER_DEVICE_CATALOG>(MpCombaseExport("CoRegisterDeviceCatalog"));
        Revoke = reinterpret_cast<PFN_REVOKE_DEVICE_CATALOG>(MpCombaseExport("CoRevokeDeviceCatalog"));
        hr = Register != nullptr && Revoke != nullptr ? Register(DeviceInstanceId, &Cookie) : S_OK;
        CoTaskMemFree(DeviceInstanceId);
        if (FAILED(hr))
            return hr;
    }

    hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IMFTransform, reinterpret_cast<void**>(&Transform));
    if (Cookie != nullptr)
        Revoke(Cookie);
    if (FAILED(hr))
        return hr;

    hr = MpCheckMerit(this, Transform);
    if (FAILED(hr))
    {
        Transform->Release();
        return hr;
    }

    Object = Transform;
    return S_OK;
}

HRESULT
MpTransformActivate::CreateFromFactory(VOID)
{
    IMFAttributes* FactoryAttributes;
    PROPVARIANT Value;
    UINT32 Count;
    UINT32 Index;
    GUID Key;
    HRESULT hr;

    /* A factory that keeps attributes gets the activate's copied in before it creates the object */
    if (SUCCEEDED(Factory->QueryInterface(IID_PPV_ARGS(&FactoryAttributes))))
    {
        MpLock Lock(&Attributes.Section);

        Attributes.GetCount(&Count);
        hr = S_OK;
        for (Index = 0; Index < Count && SUCCEEDED(hr); Index++)
        {
            PropVariantInit(&Value);
            hr = Attributes.GetItemByIndex(Index, &Key, &Value);
            if (SUCCEEDED(hr))
                hr = FactoryAttributes->SetItem(Key, Value);
            PropVariantClear(&Value);
        }
        FactoryAttributes->Release();
        if (FAILED(hr))
            return hr;
    }

    return Factory->CreateInstance(nullptr, IID_IUnknown, reinterpret_cast<void**>(&Object));
}

HRESULT
STDMETHODCALLTYPE
MpTransformActivate::ActivateObject(
    _In_ REFIID riid,
    _Outptr_ void** ppv)
{
    MpLock Lock(&Attributes.Section);
    HRESULT hr;

    if (ppv == nullptr)
        return E_POINTER;
    *ppv = nullptr;

    /* After a failed attempt the activate stays unusable until it is shut down */
    if (Attempted)
    {
        if (Object == nullptr)
            return MF_E_INVALIDREQUEST;
        return Object->QueryInterface(riid, ppv);
    }

    Attempted = TRUE;
    hr = Factory != nullptr ? CreateFromFactory() : CreateFromClsid();
    if (FAILED(hr))
        return hr;
    return Object->QueryInterface(riid, ppv);
}

HRESULT
STDMETHODCALLTYPE
MpTransformActivate::ShutdownObject(VOID)
{
    MpLock Lock(&Attributes.Section);
    IMFShutdown* Shutdown;

    /* An activate over a class factory keeps its object, as the Windows base activate does */
    if (Factory != nullptr)
        return E_NOTIMPL;

    Attempted = FALSE;
    if (Object == nullptr)
        return S_OK;

    if (SUCCEEDED(Object->QueryInterface(IID_PPV_ARGS(&Shutdown))))
    {
        Shutdown->Shutdown();
        Shutdown->Release();
    }
    Object->Release();
    Object = nullptr;
    return S_OK;
}

HRESULT
MpCreateTransformActivate(
    _Outptr_ IMFActivate** Activate)
{
    *Activate = new (std::nothrow) MpTransformActivate(nullptr);
    return *Activate != nullptr ? S_OK : E_OUTOFMEMORY;
}

HRESULT
MpCreateFactoryActivate(
    _In_ IClassFactory* Factory,
    _Outptr_ IMFActivate** Activate)
{
    static const GUID* const Copied[] = { &MFT_FRIENDLY_NAME_Attribute, &MFT_ENUM_HARDWARE_VENDOR_ID_Attribute };
    IMFAttributes* FactoryAttributes;
    MpTransformActivate* Created;
    PWSTR Text;
    UINT32 Length;
    HRESULT hr;

    Created = new (std::nothrow) MpTransformActivate(Factory);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    hr = Created->SetUINT32(MFT_PROCESS_LOCAL_Attribute, 1);
    if (SUCCEEDED(hr) && SUCCEEDED(Factory->QueryInterface(IID_PPV_ARGS(&FactoryAttributes))))
    {
        for (const GUID* Key : Copied)
        {
            if (SUCCEEDED(FactoryAttributes->GetAllocatedString(*Key, &Text, &Length)))
            {
                hr = Created->SetString(*Key, Text);
                CoTaskMemFree(Text);
                if (FAILED(hr))
                    break;
            }
        }
        FactoryAttributes->Release();
    }

    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    *Activate = Created;
    return S_OK;
}

STDAPI
MFCreateTransformActivate(
    _Out_ IMFActivate** ppActivate)
{
    if (ppActivate == nullptr)
        return E_POINTER;
    return MpCreateTransformActivate(ppActivate);
}
