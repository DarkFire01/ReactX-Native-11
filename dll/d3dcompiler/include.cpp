/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Standard include handler and source names
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "preproc.hpp"

#include <strsafe.h>

static HRESULT
HcLastError(VOID)
{
    DWORD Error = GetLastError();

    return (LONG)Error > 0 ? HRESULT_FROM_WIN32(Error) : (HRESULT)Error;
}

/* File names arrive as UTF-8 and are cut to MAX_PATH characters */
static VOID
HcWidenName(
    _In_z_ PCSTR Name,
    _Out_writes_(MAX_PATH) PWSTR Wide)
{
    memset(Wide, 0, MAX_PATH * sizeof(*Wide));
    MultiByteToWideChar(CP_UTF8, 0, Name, -1, Wide, MAX_PATH);
    Wide[MAX_PATH - 1] = 0;
}

std::string
HcFullSourcePath(
    _In_z_ PCSTR Name)
{
    std::string Path;
    DWORD Length;

    /* d3dcompiler_33 shows the name as it was given */
    if (HcVersion.Number <= 33)
        return Name;

    /* A name GetFullPathNameA refuses, like an empty one, is shown as an empty string */
    Length = GetFullPathNameA(Name, 0, nullptr, nullptr);
    Path.resize(Length);
    if (Length != 0)
        GetFullPathNameA(Name, Length, &Path[0], nullptr);
    Path.resize(strlen(Path.c_str()));
    return Path;
}

std::string
HcSourceDisplayName(
    _In_opt_z_ PCSTR SourceName)
{
    return HcFullSourcePath(SourceName != nullptr ? SourceName : "<memory>");
}

std::string
HcCompileSourceName(
    _In_opt_ LPCVOID Source,
    _In_opt_z_ PCSTR SourceName)
{
    CHAR Name[256];

    if (SourceName != nullptr)
        return SourceName;

    Name[0] = 0;
    StringCbPrintfA(Name, 0xFF, "Shader@0x%p", Source);
    return Name;
}

HRESULT
HcReadSourceFile(
    _In_z_ LPCWSTR FileName,
    _Out_ std::string& SourceName,
    _Outptr_ ID3DBlob** Contents)
{
    CHAR Name[MAX_PATH + 12];

    SourceName.clear();
    if (WideCharToMultiByte(CP_UTF8, 0, FileName, -1, Name, MAX_PATH, nullptr, nullptr) == 0)
        return E_FAIL;

    Name[MAX_PATH - 1] = 0;
    SourceName = Name;
    return D3DReadFileToBlob(FileName, Contents);
}

/* Includes resolve against the folder of the top level source, then the current directory */
HRESULT
HcFileInclude::Initialize(
    _In_opt_z_ PCSTR SourceName)
{
    WCHAR Wide[MAX_PATH];
    PWSTR FilePart = nullptr;

    Directory[0] = 0;
    if (SourceName == nullptr)
        return S_OK;

    HcWidenName(SourceName, Wide);
    if (GetFullPathNameW(Wide, MAX_PATH, Directory, &FilePart) == 0)
        return HcLastError();

    if (FilePart != nullptr)
        *FilePart = 0;
    return S_OK;
}

STDMETHODIMP
HcFileInclude::Open(
    _In_ D3D_INCLUDE_TYPE IncludeType,
    _In_z_ LPCSTR pFileName,
    _In_opt_ LPCVOID pParentData,
    _Outptr_result_bytebuffer_(*pBytes) LPCVOID* ppData,
    _Out_ UINT* pBytes)
{
    WCHAR Wide[MAX_PATH];
    WCHAR Path[MAX_PATH];
    PWSTR FilePart = nullptr;
    LARGE_INTEGER Size;
    HANDLE File;
    BYTE* Buffer = nullptr;
    DWORD Read = 0;
    DWORD Length;
    HRESULT hr = E_FAIL;

    UNREFERENCED_PARAMETER(IncludeType);
    UNREFERENCED_PARAMETER(pParentData);

    if (ppData == nullptr || pBytes == nullptr)
        return E_FAIL;

    HcWidenName(pFileName, Wide);
    StringCchPrintfW(Path, MAX_PATH, L"%s%s", Directory, Wide);
    File = CreateFile2(Path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (File == INVALID_HANDLE_VALUE)
    {
        Length = GetFullPathNameW(Wide, MAX_PATH, Path, &FilePart);
        if (Length == 0 || Length > MAX_PATH || FilePart == nullptr)
            return E_FAIL;

        File = CreateFile2(Path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return E_FAIL;
    }

    Size.QuadPart = 0;
    if (GetFileSizeEx(File, &Size) && Size.HighPart == 0)
    {
        Buffer = new (std::nothrow) BYTE[Size.LowPart];
        if (Buffer == nullptr)
        {
            hr = E_OUTOFMEMORY;
        }
        else if (ReadFile(File, Buffer, Size.LowPart, &Read, nullptr) && Read == Size.LowPart)
        {
            *ppData = Buffer;
            *pBytes = Size.LowPart;
            Buffer = nullptr;
            hr = S_OK;
        }
    }

    delete[] Buffer;
    CloseHandle(File);
    return hr;
}

STDMETHODIMP
HcFileInclude::Close(
    _In_ LPCVOID pData)
{
    delete[] static_cast<const BYTE*>(pData);
    return S_OK;
}
