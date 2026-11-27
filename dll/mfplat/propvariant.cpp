/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PROPVARIANT helpers and their stream form
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

/* Bytes a fixed size value takes in the stream form, or zero for a type it does not carry that way */
static
ULONG
MpStreamScalarSize(
    _In_ VARTYPE Type)
{
    switch (Type)
    {
        case VT_I1:
        case VT_UI1:
            return 1;
        case VT_I2:
        case VT_UI2:
        case VT_BOOL:
            return 2;
        case VT_I4:
        case VT_UI4:
        case VT_R4:
        case VT_INT:
        case VT_UINT:
        case VT_ERROR:
            return 4;
        case VT_R8:
        case VT_CY:
        case VT_DATE:
        case VT_I8:
        case VT_UI8:
            return 8;
        default:
            return 0;
    }
}

static
HRESULT
MpStreamWrite(
    _In_ IStream* Stream,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ ULONG Size)
{
    ULONG Written;

    return Stream->Write(Data, Size, &Written);
}

/* Short reads are not errors here, as in Windows, which leaves the rest of the value zero */
static
HRESULT
MpStreamRead(
    _In_ IStream* Stream,
    _Out_writes_bytes_(Size) VOID* Data,
    _In_ ULONG Size)
{
    ULONG Read;

    return Stream->Read(Data, Size, &Read);
}

/* A length, then that many bytes */
static
HRESULT
MpStreamWriteCounted(
    _In_ IStream* Stream,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size)
{
    HRESULT hr;

    hr = MpStreamWrite(Stream, &Size, sizeof(Size));
    if (SUCCEEDED(hr) && Size != 0)
        hr = MpStreamWrite(Stream, Data, Size);
    return hr;
}

HRESULT
MpWritePropVariant(
    _In_ IStream* Stream,
    _In_ const PROPVARIANT* Value)
{
    ULONG Scalar;
    PCWSTR Wide;
    PCSTR Narrow;
    HRESULT hr;

    hr = MpStreamWrite(Stream, &Value->vt, sizeof(Value->vt));
    if (FAILED(hr))
        return hr;

    Scalar = MpStreamScalarSize(Value->vt);
    if (Scalar != 0)
        return MpStreamWrite(Stream, &Value->bVal, Scalar);

    switch (Value->vt)
    {
        case VT_CLSID:
            return MpStreamWrite(Stream, Value->puuid, sizeof(*Value->puuid));
        case VT_LPWSTR:
            Wide = Value->pwszVal != nullptr ? Value->pwszVal : L"";
            return MpStreamWriteCounted(Stream, Wide, static_cast<DWORD>((wcslen(Wide) + 1) * sizeof(*Wide)));
        case VT_LPSTR:
            Narrow = Value->pszVal != nullptr ? Value->pszVal : "";
            return MpStreamWriteCounted(Stream, Narrow, static_cast<DWORD>(strlen(Narrow) + 1));
        case VT_BSTR:
            return MpStreamWriteCounted(Stream, Value->bstrVal, SysStringByteLen(Value->bstrVal));
        case VT_BLOB:
            return MpStreamWriteCounted(Stream, Value->blob.pBlobData, Value->blob.cbSize);
        case VT_VECTOR | VT_UI1:
            return MpStreamWriteCounted(Stream, Value->caub.pElems, Value->caub.cElems);
        default:
            return HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
    }
}

/* Reads a length and that many bytes into a new CoTaskMem block with Extra zero bytes after them */
static
HRESULT
MpStreamReadCounted(
    _In_ IStream* Stream,
    _In_ DWORD Extra,
    _Outptr_result_bytebuffer_(*Size) BYTE** Data,
    _Out_ DWORD* Size)
{
    BYTE* Block;
    HRESULT hr;

    *Data = nullptr;
    *Size = 0;
    hr = MpStreamRead(Stream, Size, sizeof(*Size));
    if (FAILED(hr))
        return hr;
    if (*Size > MAXDWORD - Extra)
        return E_INVALIDARG;

    Block = static_cast<BYTE*>(CoTaskMemAlloc(*Size + Extra));
    if (Block == nullptr)
        return E_OUTOFMEMORY;
    ZeroMemory(Block, *Size + Extra);
    hr = MpStreamRead(Stream, Block, *Size);
    if (FAILED(hr))
    {
        CoTaskMemFree(Block);
        return hr;
    }
    *Data = Block;
    return S_OK;
}

HRESULT
MpReadPropVariant(
    _In_ IStream* Stream,
    _Out_ PROPVARIANT* Value)
{
    VARTYPE Type = VT_EMPTY;
    ULONG Scalar;
    BYTE* Data;
    DWORD Size;
    HRESULT hr;

    PropVariantInit(Value);
    hr = MpStreamRead(Stream, &Type, sizeof(Type));
    if (FAILED(hr))
        return hr;

    Scalar = MpStreamScalarSize(Type);
    if (Scalar != 0)
    {
        hr = MpStreamRead(Stream, &Value->bVal, Scalar);
        if (SUCCEEDED(hr))
            Value->vt = Type;
        return FAILED(hr) ? hr : S_OK;
    }

    switch (Type)
    {
        case VT_CLSID:
            Value->puuid = static_cast<CLSID*>(CoTaskMemAlloc(sizeof(*Value->puuid)));
            if (Value->puuid == nullptr)
                return E_OUTOFMEMORY;
            ZeroMemory(Value->puuid, sizeof(*Value->puuid));
            Value->vt = VT_CLSID;
            hr = MpStreamRead(Stream, Value->puuid, sizeof(*Value->puuid));
            break;
        case VT_LPWSTR:
            hr = MpStreamReadCounted(Stream, sizeof(WCHAR), &Data, &Size);
            if (SUCCEEDED(hr))
            {
                Value->vt = VT_LPWSTR;
                Value->pwszVal = reinterpret_cast<PWSTR>(Data);
            }
            break;
        case VT_LPSTR:
            hr = MpStreamReadCounted(Stream, sizeof(CHAR), &Data, &Size);
            if (SUCCEEDED(hr))
            {
                Value->vt = VT_LPSTR;
                Value->pszVal = reinterpret_cast<PSTR>(Data);
            }
            break;
        case VT_BSTR:
            hr = MpStreamReadCounted(Stream, 0, &Data, &Size);
            if (SUCCEEDED(hr))
            {
                Value->bstrVal = SysAllocStringByteLen(reinterpret_cast<PCSTR>(Data), Size);
                CoTaskMemFree(Data);
                if (Value->bstrVal == nullptr)
                    return E_OUTOFMEMORY;
                Value->vt = VT_BSTR;
            }
            break;
        case VT_BLOB:
            hr = MpStreamReadCounted(Stream, 0, &Data, &Size);
            if (SUCCEEDED(hr))
            {
                Value->vt = VT_BLOB;
                Value->blob.cbSize = Size;
                Value->blob.pBlobData = Data;
            }
            break;
        case VT_VECTOR | VT_UI1:
            hr = MpStreamReadCounted(Stream, 0, &Data, &Size);
            if (SUCCEEDED(hr))
            {
                Value->vt = VT_VECTOR | VT_UI1;
                Value->caub.cElems = Size;
                Value->caub.pElems = Data;
            }
            break;
        default:
            /* The type is kept even though the value cannot be read */
            Value->vt = Type;
            return HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
    }
    return FAILED(hr) ? hr : S_OK;
}

EXTERN_C
HRESULT
WINAPI
PropVariantToStream(
    _In_ IStream* Stream,
    _In_ const PROPVARIANT* Value)
{
    if (Stream == nullptr || Value == nullptr)
        return E_INVALIDARG;
    return MpWritePropVariant(Stream, Value);
}

EXTERN_C
HRESULT
WINAPI
PropVariantFromStream(
    _In_ IStream* Stream,
    _Out_ PROPVARIANT* Value)
{
    if (Stream == nullptr || Value == nullptr)
        return E_INVALIDARG;
    return MpReadPropVariant(Stream, Value);
}

/* A wide string from Size bytes that must hold its terminator */
static
HRESULT
MpCreateWideValue(
    _Out_ PROPVARIANT* Value,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size)
{
    PCWSTR Text = static_cast<PCWSTR>(Data);
    SIZE_T Length;

    if ((Size % sizeof(WCHAR)) != 0)
        return E_INVALIDARG;

    Length = wcsnlen(Text, Size / sizeof(WCHAR));
    if (Length == Size / sizeof(WCHAR))
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    return InitPropVariantFromString(Text, Value);
}

/* An ANSI string becomes a wide one, its last byte taken for the terminator */
static
HRESULT
MpCreateNarrowValue(
    _Out_ PROPVARIANT* Value,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size)
{
    PWSTR Text;
    int Length;

    if (Size == 0)
        return E_INVALIDARG;

    Length = MultiByteToWideChar(CP_ACP, 0, static_cast<PCSTR>(Data), static_cast<int>(Size - 1), nullptr, 0);
    Text = static_cast<PWSTR>(CoTaskMemAlloc((Length + 1) * sizeof(*Text)));
    if (Text == nullptr)
        return E_OUTOFMEMORY;
    if (Length != 0)
        MultiByteToWideChar(CP_ACP, 0, static_cast<PCSTR>(Data), static_cast<int>(Size - 1), Text, Length);
    Text[Length] = UNICODE_NULL;

    Value->vt = VT_LPWSTR;
    Value->pwszVal = Text;
    return S_OK;
}

/* A PROPVARIANT of the given type from raw bytes; integers take up to eight bytes, low first */
EXTERN_C
HRESULT
WINAPI
CreatePropVariant(
    _Out_ PROPVARIANT* Value,
    _In_ VARTYPE Type,
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size)
{
    DWORD Flag = 0;

    PropVariantInit(Value);
    if ((Type & VT_VECTOR) != 0)
    {
        /* Windows leaves the rejected vector type behind, empty */
        Value->vt = Type;
        return MF_E_PROPERTY_VECTOR_NOT_ALLOWED;
    }

    switch (Type)
    {
        case VT_I1:
        case VT_UI1:
        case VT_I2:
        case VT_UI2:
        case VT_I4:
        case VT_UI4:
        case VT_INT:
        case VT_UINT:
        case VT_I8:
        case VT_UI8:
            if (Size == 0 || Size > sizeof(Value->uhVal))
                return E_INVALIDARG;
            memcpy(&Value->uhVal, Data, Size);
            Value->vt = Type;
            return S_OK;
        case VT_UNKNOWN:
        case VT_DISPATCH:
            /* The data is the pointer itself, and the value takes a reference */
            if (Size == 0 || Size > sizeof(Value->punkVal))
                return E_INVALIDARG;
            memcpy(&Value->punkVal, Data, Size);
            Value->vt = Type;
            if (Value->punkVal != nullptr)
                Value->punkVal->AddRef();
            return S_OK;
        case VT_BOOL:
            memcpy(&Flag, Data, Size < sizeof(Flag) ? Size : sizeof(Flag));
            Value->vt = VT_BOOL;
            Value->boolVal = Flag != 0 ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case VT_CLSID:
            if (Size != sizeof(GUID))
                return E_INVALIDARG;
            return InitPropVariantFromCLSID(*static_cast<const GUID*>(Data), Value);
        case VT_LPWSTR:
        case VT_BSTR:
            return MpCreateWideValue(Value, Data, Size);
        case VT_LPSTR:
            return MpCreateNarrowValue(Value, Data, Size);
        case VT_BLOB:
            Value->blob.pBlobData = static_cast<BYTE*>(CoTaskMemAlloc(Size));
            if (Value->blob.pBlobData == nullptr && Size != 0)
                return E_OUTOFMEMORY;
            if (Size != 0)
                memcpy(Value->blob.pBlobData, Data, Size);
            Value->vt = VT_BLOB;
            Value->blob.cbSize = Size;
            return S_OK;
        default:
            return E_INVALIDARG;
    }
}

/* Copies a value into the requested type; one that will not convert leaves a zero of that type */
EXTERN_C
HRESULT
WINAPI
CopyPropVariant(
    _Out_ PROPVARIANT* Destination,
    _In_ const PROPVARIANT* Source,
    _In_ VARTYPE Type)
{
    HRESULT hr;

    if (Destination == nullptr || Source == nullptr)
        return E_INVALIDARG;

    if (Source->vt == Type)
        return PropVariantCopy(Destination, Source);

    PropVariantInit(Destination);
    if (Type == VT_EMPTY)
        return S_OK;

    hr = PropVariantChangeType(Destination, *Source, PVCHF_DEFAULT, Type);
    if (FAILED(hr))
    {
        PropVariantInit(Destination);
        Destination->vt = Type;
    }
    return S_OK;
}

/* PropVariantClear, plus the vectors of objects and blobs Media Foundation keeps */
EXTERN_C
HRESULT
WINAPI
DestroyPropVariant(
    _Inout_ PROPVARIANT* Value)
{
    ULONG Index;

    switch (Value->vt)
    {
        case VT_VECTOR | VT_UNKNOWN:
            for (Index = 0; Index < Value->capropvar.cElems; Index++)
            {
                IUnknown* Element = reinterpret_cast<IUnknown**>(Value->capropvar.pElems)[Index];

                if (Element != nullptr)
                    Element->Release();
            }
            CoTaskMemFree(Value->capropvar.pElems);
            break;
        case VT_VECTOR | VT_BLOB:
            for (Index = 0; Index < Value->capropvar.cElems; Index++)
                CoTaskMemFree(reinterpret_cast<BLOB*>(Value->capropvar.pElems)[Index].pBlobData);
            CoTaskMemFree(Value->capropvar.pElems);
            break;
        case VT_VECTOR | VT_VARIANT:
            for (Index = 0; Index < Value->capropvar.cElems; Index++)
                DestroyPropVariant(&Value->capropvar.pElems[Index]);
            CoTaskMemFree(Value->capropvar.pElems);
            break;
        default:
            return PropVariantClear(Value);
    }

    PropVariantInit(Value);
    return S_OK;
}
