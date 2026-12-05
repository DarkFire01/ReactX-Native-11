/*
 * PROJECT:     ReactX DirectWrite
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Font face references: a file, a face index, simulations and axis values
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "fontreference.hpp"
#include "fontface.hpp"

/* Private interface standalone references answer to; faces acting as references do not */
static constexpr GUID RxFontReferenceIid = { 0x2d7e61c4, 0x0b93, 0x4f58, { 0xa6, 0x3e, 0x71, 0xc9, 0x05, 0xd2, 0x8b, 0x4f } };

/* File helpers shared with faces */

BOOLEAN
RxSameFontFile(
    _In_ IDWriteFontFile* First,
    _In_ IDWriteFontFile* Second)
{
    RxComPtr<IDWriteFontFileLoader> FirstLoader;
    RxComPtr<IDWriteFontFileLoader> SecondLoader;
    const VOID* FirstKey;
    const VOID* SecondKey;
    UINT32 FirstSize;
    UINT32 SecondSize;

    if (First == Second)
        return TRUE;
    if (FAILED(First->GetLoader(FirstLoader.Put())) || FAILED(Second->GetLoader(SecondLoader.Put())) ||
        FirstLoader.Get() != SecondLoader.Get())
        return FALSE;
    if (FAILED(First->GetReferenceKey(&FirstKey, &FirstSize)) || FAILED(Second->GetReferenceKey(&SecondKey, &SecondSize)))
        return FALSE;
    return FirstSize == SecondSize && memcmp(FirstKey, SecondKey, FirstSize) == 0;
}

static
HRESULT
RxOpenFileStream(
    _In_ IDWriteFontFile* File,
    _Outptr_ IDWriteFontFileStream** Stream)
{
    RxComPtr<IDWriteFontFileLoader> Loader;
    const VOID* Key = nullptr;
    UINT32 KeySize = 0;
    HRESULT hr;

    *Stream = nullptr;
    hr = File->GetLoader(Loader.Put());
    if (SUCCEEDED(hr))
        hr = File->GetReferenceKey(&Key, &KeySize);
    if (SUCCEEDED(hr))
        hr = Loader->CreateStreamFromKey(Key, KeySize, Stream);
    return hr;
}

UINT64
RxReferenceFileSize(
    _In_ IDWriteFontFile* File,
    _In_ BOOLEAN LocalPart)
{
    RxComPtr<IDWriteFontFileStream> Stream;
    RxComPtr<IDWriteRemoteFontFileStream> Remote;
    UINT64 Size = 0;

    if (FAILED(RxOpenFileStream(File, Stream.Put())))
        return 0;

    /* Only a remote stream can hold less than the whole file */
    if (LocalPart && SUCCEEDED(Stream->QueryInterface(IID_PPV_ARGS(Remote.Put()))))
    {
        if (FAILED(Remote->GetLocalFileSize(&Size)))
            Size = 0;
        return Size;
    }
    if (FAILED(Stream->GetFileSize(&Size)))
        Size = 0;
    return Size;
}

HRESULT
RxReferenceFileTime(
    _In_ IDWriteFontFile* File,
    _Out_ FILETIME* LastWriteTime)
{
    RxComPtr<IDWriteFontFileStream> Stream;
    UINT64 Time = 0;
    HRESULT hr;

    hr = RxOpenFileStream(File, Stream.Put());
    if (SUCCEEDED(hr))
        hr = Stream->GetLastWriteTime(&Time);
    if (FAILED(hr))
        Time = 0;

    LastWriteTime->dwLowDateTime = static_cast<DWORD>(Time);
    LastWriteTime->dwHighDateTime = static_cast<DWORD>(Time >> 32);

    /* A loader that keeps no time is not an error */
    return hr == E_NOTIMPL ? S_OK : hr;
}

DWRITE_LOCALITY
RxReferenceLocality(
    _In_ IDWriteFontFile* File)
{
    RxComPtr<IDWriteFontFileLoader> Loader;
    RxComPtr<IDWriteRemoteFontFileLoader> Remote;
    DWRITE_LOCALITY Locality = DWRITE_LOCALITY_LOCAL;
    const VOID* Key;
    UINT32 KeySize;

    if (FAILED(File->GetLoader(Loader.Put())) || FAILED(Loader->QueryInterface(IID_PPV_ARGS(Remote.Put()))))
        return DWRITE_LOCALITY_LOCAL;
    if (FAILED(File->GetReferenceKey(&Key, &KeySize)) || FAILED(Remote->GetLocalityFromKey(Key, KeySize, &Locality)))
        return DWRITE_LOCALITY_LOCAL;
    return Locality;
}

/* RxFontFaceReference */

HRESULT
RxFontFaceReference::Create(
    _In_ IDWriteFontFile* File,
    _In_ UINT32 FaceIndex,
    _In_ DWRITE_FONT_SIMULATIONS Simulations,
    _In_reads_opt_(ValueCount) const DWRITE_FONT_AXIS_VALUE* Values,
    _In_ UINT32 ValueCount,
    _COM_Outptr_ IDWriteFontFaceReference1** Reference)
{
    RxFontFaceReference* Result;

    *Reference = nullptr;
    if (File == nullptr || (Simulations & ~(DWRITE_FONT_SIMULATIONS_BOLD | DWRITE_FONT_SIMULATIONS_OBLIQUE)) != 0 ||
        (ValueCount != 0 && Values == nullptr))
        return E_INVALIDARG;

    Result = new (std::nothrow) RxFontFaceReference();
    if (Result == nullptr)
        return E_OUTOFMEMORY;

    Result->File = RxComPtr<IDWriteFontFile>(File);
    Result->FaceIndex = FaceIndex;
    Result->Simulations = Simulations;
    for (UINT32 Index = 0; Index < ValueCount; Index++)
        Result->Values.push_back({ Values[Index].axisTag, RxFloatToFixed(Values[Index].value) });

    *Reference = Result;
    return S_OK;
}

RxFontFaceReference*
RxFontFaceReference::FromInterface(
    _In_opt_ IUnknown* Reference)
{
    RxFontFaceReference* Result = nullptr;

    if (Reference == nullptr || FAILED(Reference->QueryInterface(RxFontReferenceIid, reinterpret_cast<void**>(&Result))))
        return nullptr;

    Result->Release();
    return Result;
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void** ppvObject)
{
    if (ppvObject == nullptr)
        return E_POINTER;

    if (riid == RxFontReferenceIid || riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteFontFaceReference) ||
        riid == __uuidof(IDWriteFontFaceReference1))
    {
        *ppvObject = static_cast<IDWriteFontFaceReference1*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

RX_IMPLEMENT_REFCOUNT(RxFontFaceReference)

BOOLEAN
RxFontFaceReference::SameInstance(
    _In_ IDWriteFontFile* OtherFile,
    _In_ UINT32 OtherIndex,
    _In_ DWRITE_FONT_SIMULATIONS OtherSimulations,
    _In_ const std::vector<RxAxisValue>& OtherValues) const
{
    if (OtherIndex != FaceIndex || OtherSimulations != Simulations || OtherValues.size() != Values.size())
        return FALSE;
    for (SIZE_T Index = 0; Index < Values.size(); Index++)
    {
        if (OtherValues[Index].Tag != Values[Index].Tag || OtherValues[Index].Value != Values[Index].Value)
            return FALSE;
    }
    return RxSameFontFile(File.Get(), OtherFile);
}

/* The face index is only checked here, against the faces the file holds */
HRESULT
RxFontFaceReference::MakeFace(
    _In_ DWRITE_FONT_SIMULATIONS FaceSimulations,
    _Outptr_ RxFontFace** Face)
{
    BOOL Supported;
    DWRITE_FONT_FILE_TYPE FileType;
    DWRITE_FONT_FACE_TYPE FaceType;
    UINT32 FaceCount;
    HRESULT hr;

    *Face = nullptr;
    hr = File->Analyze(&Supported, &FileType, &FaceType, &FaceCount);
    if (FAILED(hr))
        return hr;
    if (!Supported || FaceIndex >= FaceCount)
        return DWRITE_E_FILEFORMAT;

    return RxFontFace::Create(File.Get(), FaceIndex, FaceSimulations, Values.data(), static_cast<UINT32>(Values.size()),
                              Face);
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::CreateFontFace(
    _COM_Outptr_ IDWriteFontFace3** fontFace)
{
    RxFontFace* Face;
    HRESULT hr;

    if (fontFace == nullptr)
        return E_INVALIDARG;
    *fontFace = nullptr;

    hr = MakeFace(Simulations, &Face);
    if (SUCCEEDED(hr))
        *fontFace = Face;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::CreateFontFace(
    _COM_Outptr_ IDWriteFontFace5** fontFace)
{
    RxFontFace* Face;
    HRESULT hr;

    if (fontFace == nullptr)
        return E_INVALIDARG;
    *fontFace = nullptr;

    hr = MakeFace(Simulations, &Face);
    if (SUCCEEDED(hr))
        *fontFace = Face;
    return hr;
}

/* The flags are taken as given, without the check creation makes */
HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::CreateFontFaceWithSimulations(
    DWRITE_FONT_SIMULATIONS fontFaceSimulationFlags,
    _COM_Outptr_ IDWriteFontFace3** fontFace)
{
    RxFontFace* Face;
    HRESULT hr;

    if (fontFace == nullptr)
        return E_INVALIDARG;
    *fontFace = nullptr;

    hr = MakeFace(fontFaceSimulationFlags, &Face);
    if (SUCCEEDED(hr))
        *fontFace = Face;
    return hr;
}

/* DWriteCore only matches other standalone references; dwrite.dll also matches faces */
BOOL
STDMETHODCALLTYPE
RxFontFaceReference::Equals(
    IDWriteFontFaceReference* fontFaceReference)
{
    RxFontFaceReference* Other = FromInterface(fontFaceReference);
    RxFontFace* Face;

    if (Other != nullptr)
        return SameInstance(Other->File.Get(), Other->FaceIndex, Other->Simulations, Other->Values);
    if (RxCoreModule)
        return FALSE;

    Face = RxFontFace::FromInterface(fontFaceReference);
    if (Face == nullptr)
        return FALSE;
    return SameInstance(Face->Tables()->File(), Face->Tables()->Index(), Face->GetSimulations(), Face->Requested());
}

UINT32
STDMETHODCALLTYPE
RxFontFaceReference::GetFontFaceIndex(VOID)
{
    return FaceIndex;
}

DWRITE_FONT_SIMULATIONS
STDMETHODCALLTYPE
RxFontFaceReference::GetSimulations(VOID)
{
    return Simulations;
}

/* The very file object the reference was made from */
HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::GetFontFile(
    _COM_Outptr_ IDWriteFontFile** fontFile)
{
    if (fontFile == nullptr)
        return E_INVALIDARG;

    *fontFile = File.Get();
    (*fontFile)->AddRef();
    return S_OK;
}

UINT64
STDMETHODCALLTYPE
RxFontFaceReference::GetLocalFileSize(VOID)
{
    return RxReferenceFileSize(File.Get(), TRUE);
}

UINT64
STDMETHODCALLTYPE
RxFontFaceReference::GetFileSize(VOID)
{
    return RxReferenceFileSize(File.Get(), FALSE);
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::GetFileTime(
    _Out_ FILETIME* lastWriteTime)
{
    if (lastWriteTime == nullptr)
        return E_INVALIDARG;
    return RxReferenceFileTime(File.Get(), lastWriteTime);
}

DWRITE_LOCALITY
STDMETHODCALLTYPE
RxFontFaceReference::GetLocality(VOID)
{
    return RxReferenceLocality(File.Get());
}

/* Nothing is ever downloaded, so every request is already satisfied */
HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::EnqueueFontDownloadRequest(VOID)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::EnqueueCharacterDownloadRequest(
    _In_reads_(characterCount) WCHAR const* characters,
    UINT32 characterCount)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::EnqueueGlyphDownloadRequest(
    _In_reads_(glyphCount) UINT16 const* glyphIndices,
    UINT32 glyphCount)
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::EnqueueFileFragmentDownloadRequest(
    UINT64 fileOffset,
    UINT64 fragmentSize)
{
    return S_OK;
}

UINT32
STDMETHODCALLTYPE
RxFontFaceReference::GetFontAxisValueCount(VOID)
{
    return static_cast<UINT32>(Values.size());
}

HRESULT
STDMETHODCALLTYPE
RxFontFaceReference::GetFontAxisValues(
    _Out_writes_(fontAxisValueCount) DWRITE_FONT_AXIS_VALUE* fontAxisValues,
    UINT32 fontAxisValueCount)
{
    memset(fontAxisValues, 0, fontAxisValueCount * sizeof(*fontAxisValues));
    if (fontAxisValueCount < Values.size())
        return E_NOT_SUFFICIENT_BUFFER;

    for (SIZE_T Index = 0; Index < Values.size(); Index++)
    {
        fontAxisValues[Index].axisTag = Values[Index].Tag;
        fontAxisValues[Index].value = RxFixedToFloat(Values[Index].Value);
    }
    return S_OK;
}
