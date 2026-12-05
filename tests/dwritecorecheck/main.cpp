/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Prints what a DWriteCore DLL answers so two builds can be compared line by line
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <windows.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

typedef HRESULT (WINAPI *DcCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
typedef HRESULT (WINAPI *DcRegisterSink)(IUnknown*);
typedef VOID (WINAPI *DcUnregisterSink)(IUnknown*);

static DcCreateFactory DcCreate;

static
std::wstring
DcName(
    _In_opt_ IDWriteLocalizedStrings* Names)
{
    UINT32 Index = 0;
    BOOL Exists = FALSE;
    UINT32 Length = 0;

    if (Names == nullptr || Names->GetCount() == 0)
        return L"<none>";
    if (FAILED(Names->FindLocaleName(L"en-us", &Index, &Exists)) || !Exists)
        Index = 0;
    if (FAILED(Names->GetStringLength(Index, &Length)))
        return L"<error>";

    std::wstring Text(Length + 1, L'\0');
    Names->GetString(Index, &Text[0], Length + 1);
    Text.resize(Length);
    return Text;
}

static
HRESULT
DcTryCreate(
    _In_ DWRITE_FACTORY_TYPE Type,
    _In_ REFIID Iid,
    _Outptr_result_maybenull_ IUnknown** Factory)
{
    __try
    {
        return DcCreate(Type, Iid, Factory);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return static_cast<HRESULT>(GetExceptionCode());
    }
}

/* Serves one font file from memory, as a browser does for web fonts */
class DcStreamLoader final : public IDWriteFontFileLoader, public IDWriteFontFileStream
{
public:
    std::vector<BYTE> Bytes;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteFontFileLoader))
            *ppvObject = static_cast<IDWriteFontFileLoader*>(this);
        else if (riid == __uuidof(IDWriteFontFileStream))
            *ppvObject = static_cast<IDWriteFontFileStream*>(this);
        else
        {
            *ppvObject = nullptr;
            return E_NOINTERFACE;
        }
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE CreateStreamFromKey(const void* fontFileReferenceKey, UINT32 fontFileReferenceKeySize,
                                                  IDWriteFontFileStream** fontFileStream) override
    {
        *fontFileStream = this;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ReadFileFragment(const void** fragmentStart, UINT64 fileOffset, UINT64 fragmentSize,
                                               void** fragmentContext) override
    {
        *fragmentContext = nullptr;
        if (fileOffset > Bytes.size() || fragmentSize > Bytes.size() - fileOffset)
        {
            *fragmentStart = nullptr;
            return E_FAIL;
        }
        *fragmentStart = Bytes.data() + fileOffset;
        return S_OK;
    }
    void STDMETHODCALLTYPE ReleaseFileFragment(void* fragmentContext) override {}
    HRESULT STDMETHODCALLTYPE GetFileSize(UINT64* fileSize) override
    {
        *fileSize = Bytes.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLastWriteTime(UINT64* lastWriteTime) override
    {
        *lastWriteTime = 0;
        return E_NOTIMPL;
    }
};

class DcSink final : public IUnknown
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
    {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
};

static
VOID
DcFactoryTypes(VOID)
{
    static const INT Types[] = { 0, 1, 2, 3, -1 };
    IUnknown* First = nullptr;
    IUnknown* Second = nullptr;
    IUnknown* Out;
    HRESULT hr;

    for (INT Type : Types)
    {
        Out = reinterpret_cast<IUnknown*>(1);
        hr = DcTryCreate(static_cast<DWRITE_FACTORY_TYPE>(Type), __uuidof(IDWriteFactory), &Out);
        printf("create type %d: hr %08lx out %s\n", Type, hr, Out == nullptr ? "null" : (Out == reinterpret_cast<IUnknown*>(1) ? "untouched" : "set"));
        if (SUCCEEDED(hr) && Out != nullptr)
            Out->Release();
    }

    hr = DcTryCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), nullptr);
    printf("create null out: hr %08lx\n", hr);

    Out = reinterpret_cast<IUnknown*>(1);
    hr = DcTryCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFontFile), &Out);
    printf("create bad iid: hr %08lx out %s\n", hr, Out == nullptr ? "null" : "set");

    DcCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &First);
    DcCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &Second);
    printf("shared twice same: %d\n", First == Second);
    Second->Release();
    DcCreate(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory), &Second);
    printf("isolated is shared: %d\n", First == Second);
    Second->Release();

    {
        static const struct { PCSTR Name; IID Iid; } Iids[] =
        {
            { "IDWriteFactory1", __uuidof(IDWriteFactory1) }, { "IDWriteFactory2", __uuidof(IDWriteFactory2) },
            { "IDWriteFactory3", __uuidof(IDWriteFactory3) }, { "IDWriteFactory4", __uuidof(IDWriteFactory4) },
            { "IDWriteFactory5", __uuidof(IDWriteFactory5) }, { "IDWriteFactory6", __uuidof(IDWriteFactory6) },
            { "IDWriteFactory7", __uuidof(IDWriteFactory7) }, { "IDWriteFactory8", __uuidof(IDWriteFactory8) },
        };

        for (const auto& Entry : Iids)
        {
            ComPtr<IUnknown> Interface;
            hr = First->QueryInterface(Entry.Iid, &Interface);
            printf("qi %s: %08lx\n", Entry.Name, hr);
        }
    }
    First->Release();
}

static
VOID
DcSinks(
    _In_ HMODULE Module)
{
    DcRegisterSink Register = reinterpret_cast<DcRegisterSink>(GetProcAddress(Module, "DWriteCoreRegisterEventSink"));
    DcUnregisterSink Unregister = reinterpret_cast<DcUnregisterSink>(GetProcAddress(Module, "DWriteCoreUnregisterEventSink"));
    DcSink Sink;

    printf("export DWriteCoreRegisterEventSink: %d\n", Register != nullptr);
    printf("export DWriteCoreUnregisterEventSink: %d\n", Unregister != nullptr);
    printf("export DWriteCreateFactory: %d\n", GetProcAddress(Module, "DWriteCreateFactory") != nullptr);
    if (Register == nullptr || Unregister == nullptr)
        return;

    printf("register null: %08lx\n", Register(nullptr));
    Unregister(nullptr);
    printf("register sink: %08lx\n", Register(&Sink));
    printf("register sink again: %08lx\n", Register(&Sink));
    Unregister(&Sink);
    Unregister(&Sink);
    Unregister(&Sink);
    printf("unregister done\n");
}

static
VOID
DcCollection(
    _In_ DWRITE_FACTORY_TYPE Type)
{
    ComPtr<IDWriteFactory> Factory;
    ComPtr<IDWriteFontCollection> Collection;
    static const PCWSTR Names[] = { L"Arial", L"Segoe UI", L"Marlett", L"Consolas", L"Segoe UI Emoji", L"Times New Roman" };
    HRESULT hr;

    hr = DcCreate(Type, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(Factory.GetAddressOf()));
    if (FAILED(hr))
    {
        printf("collection type %d: create %08lx\n", Type, hr);
        return;
    }
    hr = Factory->GetSystemFontCollection(&Collection, FALSE);
    printf("collection type %d: hr %08lx families %u\n", Type, hr, SUCCEEDED(hr) ? Collection->GetFontFamilyCount() : 0);
    if (FAILED(hr))
        return;

    for (PCWSTR Name : Names)
    {
        UINT32 Index = 0;
        BOOL Exists = FALSE;
        UINT32 Fonts = 0;

        Collection->FindFamilyName(Name, &Index, &Exists);
        if (Exists)
        {
            ComPtr<IDWriteFontFamily> Family;
            Collection->GetFontFamily(Index, &Family);
            Fonts = Family->GetFontCount();
            printf("  find %ls: %d fonts %u\n", Name, Exists, Fonts);
            for (UINT32 Item = 0; Item < Fonts && Type == DWRITE_FACTORY_TYPE_SHARED; Item++)
            {
                ComPtr<IDWriteFont> Font;
                ComPtr<IDWriteLocalizedStrings> Faces;

                Family->GetFont(Item, &Font);
                Font->GetFaceNames(&Faces);
                printf("    %ls w %u s %u st %u sim %u\n", DcName(Faces.Get()).c_str(), Font->GetWeight(), Font->GetStretch(),
                       Font->GetStyle(), Font->GetSimulations());
            }
            continue;
        }
        printf("  find %ls: %d fonts %u\n", Name, Exists, Fonts);
    }
}

static
VOID
DcLayout(
    _In_ IDWriteFactory* Factory)
{
    ComPtr<IDWriteTextFormat> Format;
    ComPtr<IDWriteTextLayout> Layout;
    DWRITE_TEXT_METRICS Metrics;
    static const WCHAR Text[] = L"Hello, world. The quick brown fox jumps over the lazy dog.";
    HRESULT hr;

    hr = Factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"en-us", &Format);
    printf("text format: %08lx\n", hr);
    if (FAILED(hr))
        return;

    hr = Factory->CreateTextLayout(Text, _countof(Text) - 1, Format.Get(), 200.0f, 400.0f, &Layout);
    printf("text layout: %08lx\n", hr);
    if (FAILED(hr))
        return;

    memset(&Metrics, 0, sizeof(Metrics));
    hr = Layout->GetMetrics(&Metrics);
    printf("  metrics hr %08lx\n", hr);
    printf("  metrics width %.2f height %.2f lines %u wslw %.2f\n", Metrics.width, Metrics.height, Metrics.lineCount,
           Metrics.widthIncludingTrailingWhitespace);

    {
        BOOL Trailing;
        BOOL Inside;
        DWRITE_HIT_TEST_METRICS Hit;

        Layout->HitTestPoint(50.0f, 30.0f, &Trailing, &Inside, &Hit);
        printf("  hit pos %u trailing %d inside %d left %.2f top %.2f\n", Hit.textPosition, Trailing, Inside, Hit.left, Hit.top);
    }
}

static
VOID
DcFallback(
    _In_ IDWriteFactory* Factory)
{
    ComPtr<IDWriteFactory2> Factory2;
    ComPtr<IDWriteFontFallback> Fallback;
    ComPtr<IDWriteFontCollection> Collection;
    static const PCWSTR Samples[] = { L"abc", L"\x4E2D\x6587", L"\x0627\x0644\x0639\x0631\x0628\x064A\x0629", L"\xD83D\xDE00", L"\x05E9\x05DC\x05D5\x05DD", L"\x0E44\x0E17\x0E22", L"\x2603" };
    HRESULT hr;

    if (FAILED(Factory->QueryInterface(IID_PPV_ARGS(&Factory2))))
        return;
    hr = Factory2->GetSystemFontFallback(&Fallback);
    printf("fallback: %08lx\n", hr);
    if (FAILED(hr))
        return;
    Factory->GetSystemFontCollection(&Collection, FALSE);

    for (PCWSTR Sample : Samples)
    {
        class Source final : public IDWriteTextAnalysisSource
        {
        public:
            PCWSTR Text;
            UINT32 Length;

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
            {
                *ppvObject = nullptr;
                return E_NOINTERFACE;
            }
            ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
            ULONG STDMETHODCALLTYPE Release() override { return 1; }
            HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 textPosition, WCHAR const** textString, UINT32* textLength) override
            {
                *textString = textPosition < Length ? Text + textPosition : nullptr;
                *textLength = textPosition < Length ? Length - textPosition : 0;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 textPosition, WCHAR const** textString, UINT32* textLength) override
            {
                *textString = textPosition <= Length ? Text : nullptr;
                *textLength = textPosition <= Length ? textPosition : 0;
                return S_OK;
            }
            DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override
            {
                return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
            }
            HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 textPosition, UINT32* textLength, WCHAR const** localeName) override
            {
                *localeName = L"en-us";
                *textLength = Length - textPosition;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32 textPosition, UINT32* textLength, IDWriteNumberSubstitution** numberSubstitution) override
            {
                *numberSubstitution = nullptr;
                *textLength = Length - textPosition;
                return S_OK;
            }
        } Analysis;
        UINT32 Mapped = 0;
        ComPtr<IDWriteFont> Font;
        FLOAT Scale = 0.0f;

        Analysis.Text = Sample;
        Analysis.Length = static_cast<UINT32>(wcslen(Sample));
        hr = Fallback->MapCharacters(&Analysis, 0, Analysis.Length, Collection.Get(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, &Mapped, &Font, &Scale);
        if (SUCCEEDED(hr) && Font != nullptr)
        {
            ComPtr<IDWriteFontFamily> Family;
            ComPtr<IDWriteLocalizedStrings> Names;

            Font->GetFontFamily(&Family);
            Family->GetFamilyNames(&Names);
            printf("  map U+%04X: hr %08lx length %u family %ls scale %.2f\n", Sample[0], hr, Mapped, DcName(Names.Get()).c_str(), Scale);
        }
        else
        {
            printf("  map U+%04X: hr %08lx length %u no font\n", Sample[0], hr, Mapped);
        }
    }
}

/* What Skia does for a downloaded font */
static
VOID
DcStreamFont(
    _In_ IDWriteFactory* Factory)
{
    DcStreamLoader Loader;
    ComPtr<IDWriteFactory3> Factory3;
    ComPtr<IDWriteFontFile> File;
    ComPtr<IDWriteFontFaceReference> Reference;
    ComPtr<IDWriteFontFace3> Face3;
    ComPtr<IDWriteRenderingParams> Params;
    UINT32 Key = 0;
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    HRESULT hr;

    hr = Factory->CreateRenderingParams(&Params);
    if (SUCCEEDED(hr))
        printf("rendering params: gamma %.2f contrast %.2f\n", Params->GetGamma(), Params->GetEnhancedContrast());

    GetWindowsDirectoryW(Path, MAX_PATH);
    wcscat_s(Path, L"\\Fonts\\arial.ttf");
    Handle = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (Handle == INVALID_HANDLE_VALUE)
        return;
    Loader.Bytes.resize(GetFileSize(Handle, nullptr));
    DWORD Read;
    ReadFile(Handle, Loader.Bytes.data(), static_cast<DWORD>(Loader.Bytes.size()), &Read, nullptr);
    CloseHandle(Handle);

    hr = Factory->RegisterFontFileLoader(&Loader);
    printf("register loader: %08lx\n", hr);
    printf("register loader again: %08lx\n", Factory->RegisterFontFileLoader(&Loader));
    if (FAILED(Factory->QueryInterface(IID_PPV_ARGS(&Factory3))))
        return;

    hr = Factory3->CreateCustomFontFileReference(&Key, sizeof(Key), &Loader, &File);
    printf("custom file: %08lx\n", hr);
    if (FAILED(hr))
        return;

    hr = Factory3->CreateFontFaceReference(File.Get(), 0, DWRITE_FONT_SIMULATIONS_NONE, &Reference);
    printf("face reference: %08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ComPtr<IDWriteFontFile> Back;
        ComPtr<IDWriteFontFaceReference1> Reference1;

        printf("  index %u simulations %u same file %d\n", Reference->GetFontFaceIndex(), Reference->GetSimulations(),
               SUCCEEDED(Reference->GetFontFile(&Back)) && Back.Get() == File.Get());
        printf("  local size %llu locality %d\n", Reference->GetLocalFileSize(), Reference->GetLocality());
        hr = Reference->QueryInterface(IID_PPV_ARGS(&Reference1));
        printf("  qi reference1: %08lx axes %u\n", hr, SUCCEEDED(hr) ? Reference1->GetFontAxisValueCount() : 0);

        hr = Reference->CreateFontFace(&Face3);
        printf("  create face: %08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ComPtr<IDWriteFontFaceReference> Again;
            ComPtr<IDWriteFontFace5> Face5;
            DWRITE_FONT_METRICS Metrics;

            Face3->GetMetrics(&Metrics);
            printf("  face index %u glyphs %u upem %u simulations %u\n", Face3->GetIndex(), Face3->GetGlyphCount(), Metrics.designUnitsPerEm,
                   Face3->GetSimulations());
            hr = Face3->GetFontFaceReference(&Again);
            printf("  face get reference: %08lx equals %d\n", hr, SUCCEEDED(hr) ? Again->Equals(Reference.Get()) : -1);
            if (SUCCEEDED(hr))
            {
                ComPtr<IDWriteFontFaceReference> Twice;
                ComPtr<IDWriteFontFace> AsFace;
                ComPtr<IDWriteFontFaceReference> AsReference;
                ComPtr<IDWriteFontFace3> FromFace;
                ComPtr<IDWriteFontFile> FaceFile;
                ComPtr<IDWriteFontFile> RefFile;
                UINT32 FileCount = 1;

                Face3->GetFontFaceReference(&Twice);
                printf("  face reference stable %d reverse equals %d\n", Twice.Get() == Again.Get(), Reference->Equals(Again.Get()));
                printf("  face reference is face %d\n", SUCCEEDED(Again->QueryInterface(IID_PPV_ARGS(&AsFace))));
                printf("  face qi reference %d\n", SUCCEEDED(Face3->QueryInterface(IID_PPV_ARGS(&AsReference))));
                printf("  reference qi face %d\n", SUCCEEDED(Reference->QueryInterface(IID_PPV_ARGS(&AsFace))));
                hr = Again->CreateFontFace(&FromFace);
                printf("  face reference create face %08lx same %d\n", hr, FromFace.Get() == Face3.Get());
                Face3->GetFiles(&FileCount, &FaceFile);
                Again->GetFontFile(&RefFile);
                printf("  face file same %d reference file same %d\n", FaceFile.Get() == File.Get(), RefFile.Get() == File.Get());
                FromFace.Reset();
                hr = Reference->CreateFontFace(&FromFace);
                printf("  create twice same face %d\n", FromFace.Get() == Face3.Get());
                FromFace.Reset();
                hr = Reference->CreateFontFaceWithSimulations(DWRITE_FONT_SIMULATIONS_BOLD, &FromFace);
                printf("  with bold %08lx simulations %u\n", hr, SUCCEEDED(hr) ? FromFace->GetSimulations() : 99);
                hr = Reference->CreateFontFaceWithSimulations(static_cast<DWRITE_FONT_SIMULATIONS>(4), &FromFace);
                printf("  with bad simulations %08lx\n", hr);
                {
                    FILETIME Time = { 1, 1 };
                    hr = Reference->GetFileTime(&Time);
                    printf("  file time %08lx %08lx%08lx size %llu\n", hr, Time.dwHighDateTime, Time.dwLowDateTime, Reference->GetFileSize());
                }
                printf("  enqueue font %08lx\n", Reference->EnqueueFontDownloadRequest());
                printf("  enqueue chars %08lx\n", Reference->EnqueueCharacterDownloadRequest(L"ab", 2));
                printf("  enqueue glyphs %08lx\n", Reference->EnqueueGlyphDownloadRequest(reinterpret_cast<const UINT16*>(L"ab"), 2));
                printf("  enqueue fragment %08lx\n", Reference->EnqueueFileFragmentDownloadRequest(0, 16));
            }
            hr = Face3->QueryInterface(IID_PPV_ARGS(&Face5));
            printf("  qi face5: %08lx variations %d\n", hr, SUCCEEDED(hr) ? Face5->HasVariations() : -1);

            /* Rasterize a short run the way Skia's scaler context does */
            {
                static const UINT32 Points[] = { 'W', 'g', '&' };
                UINT16 Glyphs[_countof(Points)];
                DWRITE_GLYPH_RUN Run = {};
                ComPtr<IDWriteGlyphRunAnalysis> Analysis;
                RECT Bounds = {};

                Face3->GetGlyphIndices(Points, _countof(Points), Glyphs);
                Run.fontFace = Face3.Get();
                Run.fontEmSize = 20.0f;
                Run.glyphCount = _countof(Glyphs);
                Run.glyphIndices = Glyphs;
                hr = Factory->CreateGlyphRunAnalysis(&Run, 1.0f, nullptr, DWRITE_RENDERING_MODE_NATURAL,
                                                     DWRITE_MEASURING_MODE_NATURAL, 0.0f, 0.0f, &Analysis);
                printf("  glyph analysis: %08lx\n", hr);
                if (SUCCEEDED(hr))
                {
                    Analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &Bounds);
                    std::vector<BYTE> Alpha(static_cast<SIZE_T>(Bounds.right - Bounds.left) * (Bounds.bottom - Bounds.top) * 3);
                    hr = Analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1, &Bounds, Alpha.data(),
                                                      static_cast<UINT32>(Alpha.size()));
                    ULONG Sum = 0;
                    for (BYTE Value : Alpha)
                        Sum += Value;
                    printf("  bounds %ld %ld %ld %ld texture %08lx alpha sum %lu\n", Bounds.left, Bounds.top, Bounds.right,
                           Bounds.bottom, hr, Sum);
                }
            }
        }
    }

    {
        ComPtr<IDWriteFontFaceReference> Bold;
        ComPtr<IDWriteFontFaceReference> Bad;

        hr = Factory3->CreateFontFaceReference(File.Get(), 0, DWRITE_FONT_SIMULATIONS_BOLD, &Bold);
        printf("bold reference: %08lx equals plain %d\n", hr, SUCCEEDED(hr) && Reference != nullptr ? Bold->Equals(Reference.Get()) : -1);
        hr = Factory3->CreateFontFaceReference(File.Get(), 0, static_cast<DWRITE_FONT_SIMULATIONS>(8), &Bad);
        printf("bad simulations reference: %08lx\n", hr);
        hr = Factory3->CreateFontFaceReference(File.Get(), 7, DWRITE_FONT_SIMULATIONS_NONE, &Bad);
        printf("index 7 reference: %08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ComPtr<IDWriteFontFace3> Face;
            printf("  index 7 create face: %08lx\n", Bad->CreateFontFace(&Face));
        }
        hr = Factory3->CreateFontFaceReference(static_cast<IDWriteFontFile*>(nullptr), 0, DWRITE_FONT_SIMULATIONS_NONE, &Bad);
        printf("null file reference: %08lx\n", hr);
    }

    {
        ComPtr<IDWriteFontFaceReference> ByPath;
        FILETIME Time = {};

        hr = Factory3->CreateFontFaceReference(Path, nullptr, 0, DWRITE_FONT_SIMULATIONS_NONE, &ByPath);
        printf("path reference: %08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ComPtr<IDWriteFontFace3> Face;
            printf("  path create face: %08lx\n", ByPath->CreateFontFace(&Face));
            if (Face != nullptr)
            {
                ComPtr<IDWriteFontFaceReference> Own;

                Face->GetFontFaceReference(&Own);
                printf("  path face equals reference %d reference equals face %d\n", Own->Equals(ByPath.Get()),
                       ByPath->Equals(Own.Get()));
            }
            printf("  path local size %llu\n", ByPath->GetLocalFileSize());
        }
        hr = Factory3->CreateFontFaceReference(Path, &Time, 0, DWRITE_FONT_SIMULATIONS_NONE, &ByPath);
        printf("path zero time reference: %08lx\n", hr);
    }

    printf("unregister loader: %08lx\n", Factory->UnregisterFontFileLoader(&Loader));
}

static
VOID
DcFontSet(
    _In_ IDWriteFactory* Factory)
{
    ComPtr<IDWriteFactory3> Factory3;
    ComPtr<IDWriteFontSet> Set;
    HRESULT hr;

    if (FAILED(Factory->QueryInterface(IID_PPV_ARGS(&Factory3))))
        return;
    hr = Factory3->GetSystemFontSet(&Set);
    printf("system font set: %08lx fonts %u\n", hr, SUCCEEDED(hr) ? Set->GetFontCount() : 0);
}

INT
__cdecl
wmain(
    _In_ INT argc,
    _In_reads_(argc) PWSTR* argv)
{
    HMODULE Module;
    PCSTR Export = "DWriteCoreCreateFactory";
    ComPtr<IDWriteFactory> Factory;

    if (argc < 2)
    {
        printf("usage: dwritecorecheck <dll> [export]\n");
        return 1;
    }

    Module = LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (Module == nullptr)
    {
        printf("load failed: %lu\n", GetLastError());
        return 1;
    }
    std::string Name;
    if (argc > 2)
    {
        for (PCWSTR Char = argv[2]; *Char; Char++)
            Name.push_back(static_cast<CHAR>(*Char));
        Export = Name.c_str();
    }
    DcCreate = reinterpret_cast<DcCreateFactory>(GetProcAddress(Module, Export));
    if (DcCreate == nullptr)
    {
        printf("no %s\n", Export);
        return 1;
    }

    DcSinks(Module);
    DcFactoryTypes();
    DcCollection(DWRITE_FACTORY_TYPE_SHARED);
    DcCollection(DWRITE_FACTORY_TYPE_ISOLATED);
    DcCollection(static_cast<DWRITE_FACTORY_TYPE>(2));

    DcCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(Factory.GetAddressOf()));
    DcLayout(Factory.Get());
    DcFallback(Factory.Get());
    DcStreamFont(Factory.Get());
    DcFontSet(Factory.Get());

    /* An isolated2 factory has no installed fonts to offer */
    Factory.Reset();
    if (SUCCEEDED(DcCreate(static_cast<DWRITE_FACTORY_TYPE>(2), __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(Factory.GetAddressOf()))))
    {
        printf("isolated2:\n");
        DcLayout(Factory.Get());
        DcFallback(Factory.Get());
        DcFontSet(Factory.Get());
    }
    return 0;
}
