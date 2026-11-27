/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Plays clips through the system and ReactX media engine and EVR and compares what they report
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * mfenginecheck [-clip <video file>] [-out <dir>] [-section <name>]
 *     Runs every section once per runtime in a child process, then compares the event
 *     sequences, states, durations and the transferred frames.
 *
 * mfenginecheck -runtime system|reactx -out <dir> -video <file> -av <file> -audio <file> [-section <name>]
 *     Runs the sections against one runtime and writes <dir>\<runtime>.log.
 */

#define INITGUID
#include "mfenginecheck.hpp"

#include <evr.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <algorithm>
#include <map>

McConfig McRun;

static FILE* McLogFile;
static CHAR McCurrentSection[64];

BOOLEAN
McWant(
    _In_z_ PCSTR Name)
{
    WCHAR Wide[64];

    if (McRun.Section == nullptr)
        return TRUE;
    MultiByteToWideChar(CP_ACP, 0, Name, -1, Wide, _countof(Wide));
    return _wcsicmp(McRun.Section, Wide) == 0;
}

VOID
McSection(
    _In_z_ PCSTR Name)
{
    strcpy_s(McCurrentSection, Name);
    printf("== %s\n", Name);
}

static
VOID
McWriteLine(
    _In_ CHAR Kind,
    _In_z_ PCSTR Format,
    _In_ va_list Arguments)
{
    CHAR Line[1024];

    vsnprintf_s(Line, _countof(Line), _TRUNCATE, Format, Arguments);
    printf("%s%s\n", Kind == '~' ? "  ~ " : "  ", Line);
    if (McLogFile != nullptr)
    {
        fprintf(McLogFile, "%s|%c|%s\n", McCurrentSection, Kind, Line);
        fflush(McLogFile);
    }
}

VOID
McLog(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    McWriteLine('=', Format, Arguments);
    va_end(Arguments);
}

VOID
McNote(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    McWriteLine('~', Format, Arguments);
    va_end(Arguments);
}

PCSTR
McHr(
    _In_ HRESULT hr)
{
    static __declspec(thread) CHAR Text[4][16];
    static __declspec(thread) UINT Next;
    PSTR Slot = Text[Next++ % 4];

    sprintf_s(Slot, 16, "0x%08lX", static_cast<ULONG>(hr));
    return Slot;
}

VOID
McDumpFrame(
    _In_z_ PCSTR Name,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_reads_bytes_(Pitch * Height) const BYTE* Pixels,
    _In_ UINT Pitch)
{
    WCHAR Path[MAX_PATH];
    FILE* File;
    UINT Row;

    swprintf_s(Path, L"%s\\%s-%S.bgra", McRun.OutDir.c_str(), McRun.Runtime.c_str(), Name);
    if (_wfopen_s(&File, Path, L"wb") != 0)
        return;
    fwrite(&Width, sizeof(Width), 1, File);
    fwrite(&Height, sizeof(Height), 1, File);
    for (Row = 0; Row < Height; Row++)
        fwrite(Pixels + (SIZE_T)Row * Pitch, 4, Width, File);
    fclose(File);

    if (McLogFile != nullptr)
    {
        fprintf(McLogFile, "%s|#|%s %u %u\n", McCurrentSection, Name, Width, Height);
        fflush(McLogFile);
    }
}

std::wstring
McRuntimeModule(
    _In_z_ PCWSTR Dll)
{
    WCHAR Module[MAX_PATH];
    PWSTR Slash;

    if (_wcsicmp(McRun.Runtime.c_str(), L"system") == 0)
    {
        GetSystemDirectoryW(Module, _countof(Module));
        return std::wstring(Module) + L"\\" + Dll;
    }

    GetModuleFileNameW(NULL, Module, _countof(Module));
    Slash = wcsrchr(Module, L'\\');
    if (Slash != nullptr)
        *(Slash + 1) = L'\0';
    return std::wstring(Module) + L"reactx\\" + Dll;
}

/* One line of a child log */
struct McLine
{
    CHAR Kind;
    std::string Text;
};

typedef std::map<std::string, std::vector<McLine>> McSections;

static
BOOLEAN
McReadLog(
    _In_z_ PCWSTR Path,
    _Out_ McSections& Sections,
    _Out_ std::vector<std::string>& Order)
{
    CHAR Line[1200];
    FILE* File;

    Sections.clear();
    Order.clear();
    if (_wfopen_s(&File, Path, L"rt") != 0)
        return FALSE;
    while (fgets(Line, sizeof(Line), File) != nullptr)
    {
        PSTR First = strchr(Line, '|');
        PSTR Second;
        McLine Entry;

        if (First == nullptr)
            continue;
        Second = strchr(First + 1, '|');
        if (Second == nullptr)
            continue;
        Line[strcspn(Line, "\r\n")] = '\0';
        *First = '\0';
        Entry.Kind = First[1];
        Entry.Text = Second + 1;
        if (Sections.find(Line) == Sections.end())
            Order.push_back(Line);
        Sections[Line].push_back(Entry);
    }
    fclose(File);
    return TRUE;
}

static
BOOLEAN
McReadFrame(
    _In_z_ PCWSTR Path,
    _Out_ UINT* Width,
    _Out_ UINT* Height,
    _Out_ std::vector<BYTE>& Pixels)
{
    FILE* File;
    BOOLEAN Read = FALSE;

    *Width = 0;
    *Height = 0;
    if (_wfopen_s(&File, Path, L"rb") != 0)
        return FALSE;
    if (fread(Width, sizeof(*Width), 1, File) == 1 && fread(Height, sizeof(*Height), 1, File) == 1 &&
        *Width <= 8192 && *Height <= 8192)
    {
        Pixels.resize((SIZE_T)*Width * *Height * 4);
        Read = fread(Pixels.data(), 1, Pixels.size(), File) == Pixels.size();
    }
    fclose(File);
    return Read;
}

/* PSNR over the color channels, 99 when identical */
static
double
McFramePsnr(
    _In_ const std::vector<BYTE>& First,
    _In_ const std::vector<BYTE>& Second)
{
    double Error = 0;
    SIZE_T Count = 0;
    SIZE_T Index;

    if (First.size() != Second.size() || First.empty())
        return 0;
    for (Index = 0; Index < First.size(); Index++)
    {
        double Delta;

        if ((Index & 3) == 3)
            continue;
        Delta = (double)First[Index] - (double)Second[Index];
        Error += Delta * Delta;
        Count++;
    }
    if (Error == 0)
        return 99;
    return 10.0 * log10(255.0 * 255.0 / (Error / Count));
}

static
UINT
McCompare(
    _In_z_ PCWSTR OutDir)
{
    std::wstring SystemLog = std::wstring(OutDir) + L"\\system.log";
    std::wstring ReactxLog = std::wstring(OutDir) + L"\\reactx.log";
    std::vector<std::string> Order;
    std::vector<std::string> ReactxOrder;
    McSections System;
    McSections Reactx;
    UINT Failed = 0;

    if (!McReadLog(SystemLog.c_str(), System, Order) || !McReadLog(ReactxLog.c_str(), Reactx, ReactxOrder))
    {
        printf("FAIL: a child log is missing\n");
        return 1;
    }

    printf("\n==== comparison\n");
    for (const std::string& Name : Order)
    {
        const std::vector<McLine>& Want = System[Name];
        std::vector<McLine>& Got = Reactx[Name];
        std::vector<const McLine*> WantChecked;
        std::vector<const McLine*> GotChecked;
        UINT Mismatches = 0;
        UINT FrameFailures = 0;
        SIZE_T Index;

        for (const McLine& Line : Want)
        {
            if (Line.Kind == '=')
                WantChecked.push_back(&Line);
        }
        for (const McLine& Line : Got)
        {
            if (Line.Kind == '=')
                GotChecked.push_back(&Line);
        }

        for (Index = 0; Index < WantChecked.size() || Index < GotChecked.size(); Index++)
        {
            PCSTR WantText = Index < WantChecked.size() ? WantChecked[Index]->Text.c_str() : "<missing>";
            PCSTR GotText = Index < GotChecked.size() ? GotChecked[Index]->Text.c_str() : "<missing>";

            if (strcmp(WantText, GotText) == 0)
                continue;
            if (Mismatches < 6)
                printf("  %s: line %zu\n     system: %s\n     reactx: %s\n", Name.c_str(), Index, WantText, GotText);
            Mismatches++;
        }

        for (const McLine& Line : Want)
        {
            CHAR FrameName[64];
            UINT Width;
            UINT Height;
            WCHAR SystemPath[MAX_PATH];
            WCHAR ReactxPath[MAX_PATH];
            std::vector<BYTE> SystemPixels;
            std::vector<BYTE> ReactxPixels;
            double Psnr;

            if (Line.Kind != '#' || sscanf_s(Line.Text.c_str(), "%63s %u %u", FrameName, (unsigned)sizeof(FrameName), &Width, &Height) != 3)
                continue;
            swprintf_s(SystemPath, L"%s\\system-%S.bgra", OutDir, FrameName);
            swprintf_s(ReactxPath, L"%s\\reactx-%S.bgra", OutDir, FrameName);
            if (!McReadFrame(SystemPath, &Width, &Height, SystemPixels) ||
                !McReadFrame(ReactxPath, &Width, &Height, ReactxPixels))
            {
                printf("  %s: frame %s missing from a runtime\n", Name.c_str(), FrameName);
                FrameFailures++;
                continue;
            }
            Psnr = McFramePsnr(SystemPixels, ReactxPixels);
            printf("  %s: frame %s psnr %.2f dB\n", Name.c_str(), FrameName, Psnr);
            if (Psnr < 30.0)
                FrameFailures++;
        }

        if (Mismatches == 0 && FrameFailures == 0)
        {
            printf("PASS %s (%zu lines)\n", Name.c_str(), WantChecked.size());
        }
        else
        {
            printf("FAIL %s (%u of %zu lines differ, %u frames)\n", Name.c_str(), Mismatches,
                   std::max(WantChecked.size(), GotChecked.size()), FrameFailures);
            Failed++;
        }
    }

    for (const std::string& Name : ReactxOrder)
    {
        if (System.find(Name) == System.end())
        {
            printf("FAIL %s (only reactx ran it)\n", Name.c_str());
            Failed++;
        }
    }
    return Failed;
}

static
DWORD
McRunChild(
    _In_z_ PCWSTR Runtime,
    _In_z_ PCWSTR Section)
{
    WCHAR Module[MAX_PATH];
    STARTUPINFOW Startup = {};
    PROCESS_INFORMATION Process = {};
    std::wstring Command;
    DWORD ExitCode = 1;

    GetModuleFileNameW(NULL, Module, _countof(Module));
    Command = L"\"" + std::wstring(Module) + L"\" -runtime " + Runtime + L" -out \"" + McRun.OutDir + L"\" -video \"" +
              McRun.VideoClip + L"\" -av \"" + McRun.AvClip + L"\" -audio \"" + McRun.AudioClip + L"\"";
    if (Section != nullptr)
        Command += std::wstring(L" -section ") + Section;

    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(nullptr, &Command[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Startup, &Process))
    {
        printf("FAIL: could not start the %S child (%lu)\n", Runtime, GetLastError());
        return 1;
    }
    if (WaitForSingleObject(Process.hProcess, 10 * 60 * 1000) != WAIT_OBJECT_0)
        TerminateProcess(Process.hProcess, 1);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    if (ExitCode != 0)
        printf("note: the %S child exited with 0x%08lX\n", Runtime, ExitCode);
    return ExitCode;
}

static
LONG
WINAPI
McCrashFilter(
    _In_ PEXCEPTION_POINTERS Exception)
{
    printf("CRASH 0x%08lX at %p in section %s\n", Exception->ExceptionRecord->ExceptionCode,
           Exception->ExceptionRecord->ExceptionAddress, McCurrentSection);
    if (McLogFile != nullptr)
    {
        fprintf(McLogFile, "%s|=|crashed\n", McCurrentSection);
        fflush(McLogFile);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

int
__cdecl
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    std::wstring ClipOverride;
    WCHAR Temp[MAX_PATH];
    int Index;
    UINT Failed;

    setvbuf(stdout, nullptr, _IONBF, 0);
    for (Index = 1; Index < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-runtime") == 0 && Index + 1 < argc)
            McRun.Runtime = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-out") == 0 && Index + 1 < argc)
            McRun.OutDir = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-video") == 0 && Index + 1 < argc)
            McRun.VideoClip = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-clip") == 0 && Index + 1 < argc)
            ClipOverride = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-av") == 0 && Index + 1 < argc)
            McRun.AvClip = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-audio") == 0 && Index + 1 < argc)
            McRun.AudioClip = argv[++Index];
        else if (_wcsicmp(argv[Index], L"-section") == 0 && Index + 1 < argc)
            McRun.Section = argv[++Index];
        else
        {
            printf("usage: mfenginecheck [-clip <file>] [-out <dir>] [-section <name>]\n");
            return 2;
        }
    }

    if (McRun.OutDir.empty())
    {
        GetTempPathW(_countof(Temp), Temp);
        McRun.OutDir = std::wstring(Temp) + L"mfenginecheck";
    }
    CreateDirectoryW(McRun.OutDir.c_str(), nullptr);

    if (!McRun.Runtime.empty())
    {
        std::wstring LogPath = McRun.OutDir + L"\\" + McRun.Runtime + L".log";
        HRESULT hr;

        SetUnhandledExceptionFilter(McCrashFilter);
        if (_wfopen_s(&McLogFile, LogPath.c_str(), L"wt") != 0)
            return 1;
        hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr))
            hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(hr))
            return 1;
        printf("runtime %S\n", McRun.Runtime.c_str());
        McRunEngine();
        McRunEvr();
        MFShutdown();
        CoUninitialize();
        fclose(McLogFile);
        return 0;
    }

    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL)))
        return 1;
    if (FAILED(McWriteClips(McRun.OutDir.c_str(), McRun.AvClip, McRun.AudioClip)))
    {
        printf("FAIL: could not write the test clips\n");
        return 1;
    }
    McRun.VideoClip = ClipOverride.empty() ? McRun.AvClip : ClipOverride;
    MFShutdown();
    CoUninitialize();

    printf("clips: %S, %S, %S\n", McRun.VideoClip.c_str(), McRun.AvClip.c_str(), McRun.AudioClip.c_str());
    McRunChild(L"system", McRun.Section);
    McRunChild(L"reactx", McRun.Section);
    Failed = McCompare(McRun.OutDir.c_str());
    printf("\n%s: %u section(s) differ\n", Failed == 0 ? "PASS" : "FAIL", Failed);
    return Failed == 0 ? 0 : 1;
}
