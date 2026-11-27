/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Drives the Media Foundation transforms of ReactX and of the system the same way
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * mftcheck [-mft system|reactx] [-d3d system|reactx] [-runtime system|reactx] [-suite <name>[,<name>]] [-v] [-dump]
 *
 * Suites: probe, h264dec, mpeg2dec, vproc, h264enc, auddec, all (the default).
 * -runtime sets both the transform and Direct3D copies. Run it once per runtime and compare the output.
 * -dump writes the first decoded picture of each run next to the executable.
 */

#include "mftcheck.hpp"

struct McSuite
{
    PCWSTR Name;
    MC_SUITE* Run;
};

static const McSuite McSuites[] =
{
    { L"probe", McRunProbeSuite },
    { L"h264dec", McRunH264DecoderSuite },
    { L"mpeg2dec", McRunMpeg2DecoderSuite },
    { L"vproc", McRunVideoProcessorSuite },
    { L"h264enc", McRunH264EncoderSuite },
    { L"auddec", McRunAudioDecoderSuite },
};

static
BOOLEAN
McParseRuntime(
    _In_z_ PCWSTR Text,
    _Out_ McRuntime* Runtime)
{
    if (_wcsicmp(Text, L"system") == 0)
    {
        *Runtime = McRuntime::System;
        return TRUE;
    }

    if (_wcsicmp(Text, L"reactx") == 0)
    {
        *Runtime = McRuntime::ReactX;
        return TRUE;
    }

    return FALSE;
}

/* Loads the ReactX DXGI and Direct3D first, so the transforms and the test share one runtime */
static
BOOLEAN
McLoadD3D(VOID)
{
    static const PCWSTR Modules[] = { L"dxgi.dll", L"d3d11.dll" };
    std::wstring Path;

    if (McConfig.D3D == McRuntime::System)
        return LoadLibraryW(L"d3d11.dll") != nullptr;

    for (PCWSTR Module : Modules)
    {
        Path = McConfig.ExeFolder + L"reactx\\" + Module;
        if (LoadLibraryExW(Path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) == nullptr)
        {
            wprintf(L"error: cannot load %s (%lu)\n", Path.c_str(), GetLastError());
            return FALSE;
        }
    }

    return TRUE;
}

int
__cdecl
wmain(
    _In_ int argc,
    _In_reads_(argc) WCHAR** argv)
{
    std::wstring Selected = L"all";
    WCHAR Module[MAX_PATH];
    PWSTR Slash;
    ULONG Failures = 0;
    int Index;

    GetModuleFileNameW(nullptr, Module, MAX_PATH);
    Slash = wcsrchr(Module, L'\\');
    if (Slash != nullptr)
        Slash[1] = 0;
    McConfig.ExeFolder = Module;

    for (Index = 1; Index < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-mft") == 0 && Index + 1 < argc && McParseRuntime(argv[Index + 1], &McConfig.Mft))
        {
            Index++;
        }
        else if (_wcsicmp(argv[Index], L"-d3d") == 0 && Index + 1 < argc && McParseRuntime(argv[Index + 1], &McConfig.D3D))
        {
            Index++;
        }
        else if (_wcsicmp(argv[Index], L"-runtime") == 0 && Index + 1 < argc && McParseRuntime(argv[Index + 1], &McConfig.Mft))
        {
            McConfig.D3D = McConfig.Mft;
            Index++;
        }
        else if (_wcsicmp(argv[Index], L"-suite") == 0 && Index + 1 < argc)
        {
            Selected = argv[++Index];
        }
        else if (_wcsicmp(argv[Index], L"-v") == 0)
        {
            McConfig.Verbose = TRUE;
        }
        else if (_wcsicmp(argv[Index], L"-dump") == 0)
        {
            McConfig.DumpFrames = TRUE;
        }
        else
        {
            wprintf(L"usage: mftcheck [-mft system|reactx] [-d3d system|reactx] [-runtime system|reactx] [-suite names] [-v] [-dump]\n");
            return 2;
        }
    }

    if (!McLoadD3D())
        return 1;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_FULL);

    McReport("mft", "%s", McConfig.Mft == McRuntime::System ? "system" : "reactx");
    McReport("d3d", "%s", McConfig.D3D == McRuntime::System ? "system" : "reactx");

    for (const McSuite& Suite : McSuites)
    {
        std::wstring List = L"," + Selected + L",";
        std::wstring Name = std::wstring(L",") + Suite.Name + L",";

        if (Selected != L"all" && List.find(Name) == std::wstring::npos)
            continue;

        wprintf(L"# suite %s\n", Suite.Name);
        Failures += Suite.Run();
    }

    McReport("failures", "%lu", Failures);

    MFShutdown();
    CoUninitialize();
    return Failures == 0 ? 0 : 1;
}
