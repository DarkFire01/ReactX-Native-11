/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Object collections
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* An ordered list of objects in which a slot may hold no object */
class MpCollection final : public IMFCollection
{
public:
    MpCollection() : RefCount(1), Elements(nullptr), ElementCount(0), Capacity(0)
    {
        InitializeCriticalSection(&Section);
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetElementCount(
        _Out_ DWORD* pcElements) override;

    STDMETHODIMP
    GetElement(
        _In_ DWORD dwElementIndex,
        _Outptr_ IUnknown** ppUnkElement) override;

    STDMETHODIMP
    AddElement(
        _In_opt_ IUnknown* pUnkElement) override;

    STDMETHODIMP
    RemoveElement(
        _In_ DWORD dwElementIndex,
        _Outptr_ IUnknown** ppUnkElement) override;

    STDMETHODIMP
    InsertElementAt(
        _In_ DWORD dwIndex,
        _In_opt_ IUnknown* pUnknown) override;

    STDMETHODIMP
    RemoveAllElements(VOID) override;

private:
    ~MpCollection();

    HRESULT
    Reserve(
        _In_ DWORD Needed);

    LONG RefCount;
    CRITICAL_SECTION Section;
    IUnknown** Elements;
    DWORD ElementCount;
    DWORD Capacity;
};

RX_IMPLEMENT_REFCOUNT(MpCollection)

MpCollection::~MpCollection()
{
    RemoveAllElements();
    CoTaskMemFree(Elements);
    DeleteCriticalSection(&Section);
}

HRESULT
STDMETHODCALLTYPE
MpCollection::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFCollection))
    {
        *ppvObject = static_cast<IMFCollection*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

HRESULT
MpCollection::Reserve(
    _In_ DWORD Needed)
{
    IUnknown** Grown;
    DWORD NewCapacity;

    if (Needed <= Capacity)
        return S_OK;

    NewCapacity = Capacity == 0 ? 8 : Capacity;
    while (NewCapacity < Needed)
        NewCapacity *= 2;

    Grown = static_cast<IUnknown**>(CoTaskMemRealloc(Elements, NewCapacity * sizeof(*Elements)));
    if (Grown == nullptr)
        return E_OUTOFMEMORY;
    Elements = Grown;
    Capacity = NewCapacity;
    return S_OK;
}

STDMETHODIMP
MpCollection::GetElementCount(
    _Out_ DWORD* pcElements)
{
    MpLock Lock(&Section);

    if (pcElements == nullptr)
        return E_POINTER;
    *pcElements = ElementCount;
    return S_OK;
}

/* An empty slot reads back as E_UNEXPECTED */
STDMETHODIMP
MpCollection::GetElement(
    _In_ DWORD dwElementIndex,
    _Outptr_ IUnknown** ppUnkElement)
{
    MpLock Lock(&Section);

    if (ppUnkElement == nullptr)
        return E_POINTER;

    *ppUnkElement = nullptr;
    if (dwElementIndex >= ElementCount)
        return E_INVALIDARG;
    if (Elements[dwElementIndex] == nullptr)
        return E_UNEXPECTED;

    *ppUnkElement = Elements[dwElementIndex];
    (*ppUnkElement)->AddRef();
    return S_OK;
}

STDMETHODIMP
MpCollection::AddElement(
    _In_opt_ IUnknown* pUnkElement)
{
    MpLock Lock(&Section);
    HRESULT hr;

    hr = Reserve(ElementCount + 1);
    if (FAILED(hr))
        return hr;

    if (pUnkElement != nullptr)
        pUnkElement->AddRef();
    Elements[ElementCount++] = pUnkElement;
    return S_OK;
}

STDMETHODIMP
MpCollection::RemoveElement(
    _In_ DWORD dwElementIndex,
    _Outptr_ IUnknown** ppUnkElement)
{
    MpLock Lock(&Section);

    if (ppUnkElement == nullptr)
        return E_POINTER;

    *ppUnkElement = nullptr;
    if (dwElementIndex >= ElementCount)
        return E_INVALIDARG;

    /* The caller takes over the reference the slot held */
    *ppUnkElement = Elements[dwElementIndex];
    memmove(&Elements[dwElementIndex], &Elements[dwElementIndex + 1],
            (ElementCount - dwElementIndex - 1) * sizeof(*Elements));
    ElementCount--;
    return S_OK;
}

/* Inserting past the end pads the gap with empty slots */
STDMETHODIMP
MpCollection::InsertElementAt(
    _In_ DWORD dwIndex,
    _In_opt_ IUnknown* pUnknown)
{
    MpLock Lock(&Section);
    HRESULT hr;

    if (dwIndex >= ElementCount)
    {
        hr = Reserve(dwIndex + 1);
        if (FAILED(hr))
            return hr;
        ZeroMemory(&Elements[ElementCount], (dwIndex - ElementCount) * sizeof(*Elements));
        ElementCount = dwIndex + 1;
    }
    else
    {
        hr = Reserve(ElementCount + 1);
        if (FAILED(hr))
            return hr;
        memmove(&Elements[dwIndex + 1], &Elements[dwIndex], (ElementCount - dwIndex) * sizeof(*Elements));
        ElementCount++;
    }

    if (pUnknown != nullptr)
        pUnknown->AddRef();
    Elements[dwIndex] = pUnknown;
    return S_OK;
}

STDMETHODIMP
MpCollection::RemoveAllElements(VOID)
{
    MpLock Lock(&Section);
    DWORD Index;

    for (Index = 0; Index < ElementCount; Index++)
    {
        if (Elements[Index] != nullptr)
            Elements[Index]->Release();
    }
    ElementCount = 0;
    return S_OK;
}

HRESULT
MpCreateCollection(
    _Outptr_ IMFCollection** Collection)
{
    *Collection = new (std::nothrow) MpCollection;
    return *Collection != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDAPI
MFCreateCollection(
    _Out_ IMFCollection** ppIMFCollection)
{
    if (ppIMFCollection == nullptr)
        return E_POINTER;
    return MpCreateCollection(ppIMFCollection);
}

/* Adds every element of Source to the end of Destination, stopping at the first that cannot be read */
EXTERN_C
HRESULT
WINAPI
MFAppendCollection(
    _In_ IMFCollection* Destination,
    _In_ IMFCollection* Source)
{
    IUnknown* Element;
    DWORD Count;
    DWORD Index;
    HRESULT hr;

    if (Destination == nullptr || Source == nullptr)
        return E_POINTER;

    hr = Source->GetElementCount(&Count);
    for (Index = 0; Index < Count && SUCCEEDED(hr); Index++)
    {
        hr = Source->GetElement(Index, &Element);
        if (FAILED(hr))
            break;
        hr = Destination->AddElement(Element);
        Element->Release();
    }
    return hr;
}

/* The stream attributes behind a multiplexed stream, kept in the order the collection gave them */
class MpMuxAttributesManager final : public IMFMuxStreamAttributesManager
{
public:
    MpMuxAttributesManager() : RefCount(1), Streams(nullptr), StreamCount(0) {}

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

        Streams = static_cast<IMFAttributes**>(CoTaskMemAlloc(Count * sizeof(*Streams)));
        if (Streams == nullptr)
            return E_OUTOFMEMORY;
        for (Index = 0; Index < Count; Index++)
        {
            hr = Collection->GetElement(Index, Element.Put());
            if (SUCCEEDED(hr))
                hr = Element->QueryInterface(IID_PPV_ARGS(&Streams[Index]));
            if (FAILED(hr))
                return hr;
            StreamCount++;
        }
        return S_OK;
    }

    RX_DECLARE_IUNKNOWN

    STDMETHODIMP
    GetStreamCount(
        _Out_ DWORD* pdwMuxStreamCount) override
    {
        *pdwMuxStreamCount = StreamCount;
        return S_OK;
    }

    STDMETHODIMP
    GetAttributes(
        _In_ DWORD dwMuxStreamIndex,
        _COM_Outptr_ IMFAttributes** ppStreamAttributes) override
    {
        *ppStreamAttributes = nullptr;
        if (dwMuxStreamIndex >= StreamCount)
            return MF_E_INVALIDSTREAMNUMBER;
        *ppStreamAttributes = Streams[dwMuxStreamIndex];
        (*ppStreamAttributes)->AddRef();
        return S_OK;
    }

private:
    ~MpMuxAttributesManager()
    {
        DWORD Index;

        for (Index = 0; Index < StreamCount; Index++)
            Streams[Index]->Release();
        CoTaskMemFree(Streams);
    }

    LONG RefCount;
    IMFAttributes** Streams;
    DWORD StreamCount;
};

RX_IMPLEMENT_REFCOUNT(MpMuxAttributesManager)

HRESULT
STDMETHODCALLTYPE
MpMuxAttributesManager::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IMFMuxStreamAttributesManager)))
    {
        *ppvObject = static_cast<IMFMuxStreamAttributesManager*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

/* A plain store whose one item holds the manager of the streams */
STDAPI
MFCreateMuxStreamAttributes(
    _In_ IMFCollection* pAttributesToMux,
    _COM_Outptr_ IMFAttributes** ppMuxAttribs)
{
    RxComPtr<IMFAttributes> Attributes;
    MpMuxAttributesManager* Manager;
    HRESULT hr;

    if (ppMuxAttribs == nullptr)
        return E_POINTER;
    *ppMuxAttribs = nullptr;
    if (pAttributesToMux == nullptr)
        return E_INVALIDARG;

    Manager = new (std::nothrow) MpMuxAttributesManager;
    if (Manager == nullptr)
        return E_OUTOFMEMORY;

    hr = Manager->Initialize(pAttributesToMux);
    if (SUCCEEDED(hr))
        hr = MpCreateAttributes(Attributes.Put());
    if (SUCCEEDED(hr))
        hr = Attributes->SetUnknown(MF_DEVICESTREAM_MULTIPLEXED_MANAGER, Manager);
    Manager->Release();
    if (FAILED(hr))
        return hr;

    *ppMuxAttribs = Attributes.Copy();
    return S_OK;
}
