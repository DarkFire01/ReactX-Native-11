/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Runs the same Media Foundation pipeline scenarios on the system or the ReactX modules
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "check.hpp"

#include <d3d10.h>
#include <stdio.h>

/*
 * The MF modules are delay loaded. Each one is loaded up front, by path from
 * the ReactX directory or from System32, so the imports of the others bind to
 * the copy picked here.
 */
static
BOOLEAN
LoadModule(
    _In_z_ PCWSTR Name,
    _In_ BOOLEAN FromReactX,
    _In_ const std::wstring& Directory,
    _Out_opt_ HMODULE* Loaded)
{
    WCHAR Path[MAX_PATH];
    HMODULE Module;

    if (FromReactX)
    {
        swprintf_s(Path, L"%s\\%s", Directory.c_str(), Name);
        Module = LoadLibraryExW(Path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
    else
    {
        Module = LoadLibraryExW(Name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    if (Loaded != nullptr)
        *Loaded = Module;
    if (Module == nullptr)
    {
        CheckNote("%ls did not load (%lu)", Name, GetLastError());
        return FALSE;
    }

    GetModuleFileNameW(Module, Path, _countof(Path));
    CheckNote("%ls: %ls", Name, Path);
    return TRUE;
}

static
VOID
CreateDevice(
    _Inout_ CheckContext& Context)
{
    ComPtr<ID3D10Multithread> Multithread;
    D3D_FEATURE_LEVEL Level;
    HRESULT hr;

    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                           D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, &Context.Device, &Level, nullptr);
    if (FAILED(hr))
    {
        CheckNote("no hardware D3D11 video device (0x%08lX)", (ULONG)hr);
        return;
    }

    if (SUCCEEDED(Context.Device.As(&Multithread)))
        Multithread->SetMultithreadProtected(TRUE);

    hr = MFCreateDXGIDeviceManager(&Context.ResetToken, &Context.Manager);
    if (SUCCEEDED(hr))
        hr = Context.Manager->ResetDevice(Context.Device.Get(), Context.ResetToken);
    if (FAILED(hr))
    {
        CheckNote("no DXGI device manager (0x%08lX)", (ULONG)hr);
        Context.Manager.Reset();
    }
}

static
VOID
Usage(VOID)
{
    fprintf(stderr,
            "mfpipelinecheck [-rx mf,mfreadwrite,mfsrcsnk,mfplat|all] [-dir <reactx dir>] [-clips <dir>]\n"
            "                [-out <dir>] [-make] [section...]\n"
            "sections: resolver topology session reader writer sources sinks (default: all)\n");
}

int
__cdecl
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    CheckContext Context = {};
    std::vector<std::wstring> Sections;
    std::wstring Directory;
    WCHAR Self[MAX_PATH];
    PWSTR Slash;
    BOOLEAN Make = FALSE;
    HRESULT hr;
    int Index;

    GetModuleFileNameW(nullptr, Self, _countof(Self));
    Slash = wcsrchr(Self, L'\\');
    if (Slash != nullptr)
        *Slash = UNICODE_NULL;
    Directory = std::wstring(Self) + L"\\reactx";
    Context.Clips.Directory = std::wstring(Self) + L"\\mfclips";
    Context.OutDirectory = std::wstring(Self) + L"\\mfout";

    for (Index = 1; Index < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-rx") == 0 && Index + 1 < argc)
        {
            PWSTR Next = nullptr;
            PWSTR Name = wcstok_s(argv[++Index], L",", &Next);

            for (; Name != nullptr; Name = wcstok_s(nullptr, L",", &Next))
            {
                if (_wcsicmp(Name, L"all") == 0)
                    Context.ReactXMf = Context.ReactXReadWrite = Context.ReactXSrcSnk = TRUE;
                else if (_wcsicmp(Name, L"mf") == 0)
                    Context.ReactXMf = TRUE;
                else if (_wcsicmp(Name, L"mfreadwrite") == 0)
                    Context.ReactXReadWrite = TRUE;
                else if (_wcsicmp(Name, L"mfsrcsnk") == 0)
                    Context.ReactXSrcSnk = TRUE;
                else if (_wcsicmp(Name, L"mfplat") == 0)
                    Context.ReactXPlat = TRUE;
            }
        }
        else if (_wcsicmp(argv[Index], L"-dir") == 0 && Index + 1 < argc)
        {
            Directory = argv[++Index];
        }
        else if (_wcsicmp(argv[Index], L"-clips") == 0 && Index + 1 < argc)
        {
            Context.Clips.Directory = argv[++Index];
        }
        else if (_wcsicmp(argv[Index], L"-out") == 0 && Index + 1 < argc)
        {
            Context.OutDirectory = argv[++Index];
        }
        else if (_wcsicmp(argv[Index], L"-make") == 0)
        {
            Make = TRUE;
        }
        else if (argv[Index][0] == L'-')
        {
            Usage();
            return 2;
        }
        else
        {
            Sections.push_back(argv[Index]);
        }
    }

    if (Context.ReactXPlat)
        LoadModule(L"rtworkq.dll", TRUE, Directory, nullptr);
    if (!LoadModule(L"mfplat.dll", Context.ReactXPlat, Directory, nullptr) ||
        !LoadModule(L"mf.dll", Context.ReactXMf, Directory, nullptr) ||
        !LoadModule(L"mfsrcsnk.dll", Context.ReactXSrcSnk, Directory, &Context.SrcSnk) ||
        !LoadModule(L"mfreadwrite.dll", Context.ReactXReadWrite, Directory, nullptr))
    {
        return 1;
    }
    if (!Context.ReactXSrcSnk)
        Context.SrcSnk = nullptr;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr))
    {
        CheckNote("MFStartup failed (0x%08lX)", (ULONG)hr);
        return 1;
    }

    CreateDevice(Context);
    CreateDirectoryW(Context.OutDirectory.c_str(), nullptr);
    CheckFindClips(Context);
    if (Make)
        CheckMakeClips(Context);

    auto Wanted = [&](PCWSTR Name)
    {
        if (Sections.empty())
            return TRUE;
        for (const std::wstring& Section : Sections)
        {
            if (_wcsicmp(Section.c_str(), Name) == 0)
                return TRUE;
        }
        return FALSE;
    };

    if (Wanted(L"resolver"))
        CheckResolver(Context);
    if (Wanted(L"topology"))
        CheckTopology(Context);
    if (Wanted(L"session"))
        CheckSession(Context);
    if (Wanted(L"reader"))
        CheckReader(Context);
    if (Wanted(L"writer"))
        CheckWriter(Context);
    if (Wanted(L"sources"))
        CheckSources(Context);
    if (Wanted(L"sinks"))
        CheckSinks(Context);

    Context.Manager.Reset();
    Context.Device.Reset();
    MFShutdown();
    CoUninitialize();
    return 0;
}
