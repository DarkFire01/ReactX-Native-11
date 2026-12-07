/*
 * PROJECT:     ReactX XAudio2
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XAPOFX 1.5 from the DirectX redistributable, on top of the XAudio2 2.9 effects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <windows.h>
#include <objbase.h>
#include <xapo.h>
#include <xapofx.h>
#include <new>

typedef HRESULT (__cdecl *XFX_CREATE_FX)(REFCLSID, IUnknown**, const void*, UINT32);

/* 1.5 effect classes; the last digit picks the effect */
static const CLSID XfxClassBase = { 0xA90BC001, 0xE897, 0xE897, { 0x74, 0x39, 0x43, 0x55, 0x00, 0x00, 0x00, 0x00 } };

/* The XAudio2 2.7 interfaces the 1.5 effects are hosted through */
static const IID XfxIidApo = { 0xA90BC001, 0xE897, 0xE897, { 0x55, 0xE4, 0x9E, 0x47, 0x00, 0x00, 0x00, 0x00 } };
static const IID XfxIidParameters = { 0xA90BC001, 0xE897, 0xE897, { 0x55, 0xE4, 0x9E, 0x47, 0x00, 0x00, 0x00, 0x01 } };

enum XFX_KIND
{
    XfxEq,
    XfxLimiter,
    XfxReverb,
    XfxEcho,
    XfxKindCount
};

static XAPO_REGISTRATION_PROPERTIES XfxProperties[XfxKindCount];
static XFX_CREATE_FX XfxCreateInner;

static
VOID
XfxFillProperties(VOID)
{
    static const PCWSTR Names[XfxKindCount] = { L"EQ", L"Mastering Limiter", L"Reverb", L"Echo" };

    for (ULONG Kind = 0; Kind < XfxKindCount; Kind++)
    {
        XAPO_REGISTRATION_PROPERTIES* Properties = &XfxProperties[Kind];

        ZeroMemory(Properties, sizeof(*Properties));
        Properties->clsid = XfxClassBase;
        Properties->clsid.Data4[7] = static_cast<BYTE>(Kind);
        wcscpy_s(Properties->FriendlyName, ARRAYSIZE(Properties->FriendlyName), Names[Kind]);
        wcscpy_s(Properties->CopyrightInfo, ARRAYSIZE(Properties->CopyrightInfo), L"Copyright (c) Microsoft Corporation");
        Properties->MajorVersion = 1;
        Properties->MinorVersion = 0;
        Properties->Flags = XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_FRAMERATE_MUST_MATCH |
                            XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH | XAPO_FLAG_BUFFERCOUNT_MUST_MATCH |
                            XAPO_FLAG_INPLACE_SUPPORTED | XAPO_FLAG_INPLACE_REQUIRED;
        Properties->MinInputBufferCount = 1;
        Properties->MaxInputBufferCount = 1;
        Properties->MinOutputBufferCount = 1;
        Properties->MaxOutputBufferCount = 1;
    }
}

/*
 * A 1.5 effect. The processing is the 2.9 effect's; the two interfaces have the
 * same layout, so only the identity the 2.7 engine asks for differs.
 */
class XfxEffect final : public IXAPO, public IXAPOParameters
{
public:
    XfxEffect(
        _In_ IXAPO* InnerApo,
        _In_ IXAPOParameters* InnerParameters,
        _In_ const XAPO_REGISTRATION_PROPERTIES* Properties)
        : Refs(1), Apo(InnerApo), Parameters(InnerParameters), Registration(Properties), ParametersSet(FALSE)
    {
    }

    STDMETHOD(QueryInterface)(
        _In_ REFIID Iid,
        _Outptr_ void** Object) override
    {
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, XfxIidApo))
            *Object = static_cast<IXAPO*>(this);
        else if (IsEqualIID(Iid, XfxIidParameters))
            *Object = static_cast<IXAPOParameters*>(this);
        else
        {
            *Object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    STDMETHOD_(ULONG, AddRef)(VOID) override
    {
        return InterlockedIncrement(&Refs);
    }

    STDMETHOD_(ULONG, Release)(VOID) override
    {
        ULONG Count = InterlockedDecrement(&Refs);

        if (Count == 0)
        {
            Parameters->Release();
            Apo->Release();
            this->~XfxEffect();
            CoTaskMemFree(this);
        }
        return Count;
    }

    STDMETHOD(GetRegistrationProperties)(
        _Outptr_ XAPO_REGISTRATION_PROPERTIES** Properties) override
    {
        XAPO_REGISTRATION_PROPERTIES* Copy;

        Copy = static_cast<XAPO_REGISTRATION_PROPERTIES*>(CoTaskMemAlloc(sizeof(*Copy)));
        if (Copy == nullptr)
            return E_OUTOFMEMORY;
        *Copy = *Registration;
        *Properties = Copy;
        return S_OK;
    }

    STDMETHOD(IsInputFormatSupported)(
        _In_ const WAVEFORMATEX* OutputFormat,
        _In_ const WAVEFORMATEX* RequestedInputFormat,
        _Outptr_opt_ WAVEFORMATEX** SupportedInputFormat) override
    {
        return Apo->IsInputFormatSupported(OutputFormat, RequestedInputFormat, SupportedInputFormat);
    }

    STDMETHOD(IsOutputFormatSupported)(
        _In_ const WAVEFORMATEX* InputFormat,
        _In_ const WAVEFORMATEX* RequestedOutputFormat,
        _Outptr_opt_ WAVEFORMATEX** SupportedOutputFormat) override
    {
        return Apo->IsOutputFormatSupported(InputFormat, RequestedOutputFormat, SupportedOutputFormat);
    }

    STDMETHOD(Initialize)(
        _In_reads_bytes_opt_(DataByteSize) const void* Data,
        _In_ UINT32 DataByteSize) override
    {
        return Apo->Initialize(Data, DataByteSize);
    }

    STDMETHOD_(void, Reset)(VOID) override
    {
        Apo->Reset();
    }

    STDMETHOD(LockForProcess)(
        _In_ UINT32 InputCount,
        _In_reads_opt_(InputCount) const XAPO_LOCKFORPROCESS_PARAMETERS* Input,
        _In_ UINT32 OutputCount,
        _In_reads_opt_(OutputCount) const XAPO_LOCKFORPROCESS_PARAMETERS* Output) override
    {
        return Apo->LockForProcess(InputCount, Input, OutputCount, Output);
    }

    STDMETHOD_(void, UnlockForProcess)(VOID) override
    {
        Apo->UnlockForProcess();
    }

    STDMETHOD_(void, Process)(
        _In_ UINT32 InputCount,
        _In_reads_opt_(InputCount) const XAPO_PROCESS_BUFFER_PARAMETERS* Input,
        _In_ UINT32 OutputCount,
        _Inout_updates_opt_(OutputCount) XAPO_PROCESS_BUFFER_PARAMETERS* Output,
        _In_ BOOL IsEnabled) override
    {
        Apo->Process(InputCount, Input, OutputCount, Output, IsEnabled);
    }

    STDMETHOD_(UINT32, CalcInputFrames)(
        _In_ UINT32 OutputFrameCount) override
    {
        return Apo->CalcInputFrames(OutputFrameCount);
    }

    STDMETHOD_(UINT32, CalcOutputFrames)(
        _In_ UINT32 InputFrameCount) override
    {
        return Apo->CalcOutputFrames(InputFrameCount);
    }

    STDMETHOD_(void, SetParameters)(
        _In_reads_bytes_(ByteSize) const void* Values,
        _In_ UINT32 ByteSize) override
    {
        Parameters->SetParameters(Values, ByteSize);
        ParametersSet = TRUE;
    }

    STDMETHOD_(void, GetParameters)(
        _Out_writes_bytes_(ByteSize) void* Values,
        _In_ UINT32 ByteSize) override
    {
        /* 1.5 runs on its defaults but reports zeroes until it's given a set */
        if (!ParametersSet)
        {
            ZeroMemory(Values, ByteSize);
            return;
        }
        Parameters->GetParameters(Values, ByteSize);
    }

private:
    ~XfxEffect() = default;

    LONG Refs;
    IXAPO* Apo;
    IXAPOParameters* Parameters;
    const XAPO_REGISTRATION_PROPERTIES* Registration;
    BOOL ParametersSet;
};

static
HRESULT
XfxCreateEffect(
    _In_ XFX_KIND Kind,
    _Outptr_ IUnknown** Effect)
{
    /* 1.5 always sizes the echo for its longest delay */
    static const FXECHO_INITDATA EchoData = { FXECHO_MAX_DELAY };
    static const CLSID* const Classes[XfxKindCount] =
    {
        &__uuidof(FXEQ), &__uuidof(FXMasteringLimiter), &__uuidof(FXReverb), &__uuidof(FXEcho)
    };
    IUnknown* Inner;
    IXAPO* InnerApo = nullptr;
    IXAPOParameters* InnerParameters = nullptr;
    void* Memory;
    HRESULT hr;

    if (XfxCreateInner == nullptr)
    {
        HMODULE Module = LoadLibraryW(L"xaudio2_9.dll");

        if (Module == nullptr)
            return E_OUTOFMEMORY;
        XfxCreateInner = reinterpret_cast<XFX_CREATE_FX>(GetProcAddress(Module, "CreateFX"));
        if (XfxCreateInner == nullptr)
            return E_OUTOFMEMORY;
    }

    hr = XfxCreateInner(*Classes[Kind],
                        &Inner,
                        Kind == XfxEcho ? &EchoData : nullptr,
                        Kind == XfxEcho ? sizeof(EchoData) : 0);
    if (FAILED(hr))
        return hr;

    hr = Inner->QueryInterface(__uuidof(IXAPO), reinterpret_cast<void**>(&InnerApo));
    if (SUCCEEDED(hr))
    {
        hr = Inner->QueryInterface(__uuidof(IXAPOParameters), reinterpret_cast<void**>(&InnerParameters));
        if (FAILED(hr))
            InnerApo->Release();
    }
    Inner->Release();
    if (FAILED(hr))
        return hr;

    Memory = CoTaskMemAlloc(sizeof(XfxEffect));
    if (Memory == nullptr)
    {
        InnerParameters->Release();
        InnerApo->Release();
        return E_OUTOFMEMORY;
    }

    *Effect = static_cast<IXAPO*>(new (Memory) XfxEffect(InnerApo, InnerParameters, &XfxProperties[Kind]));
    return S_OK;
}

/* The 1.5 export is cdecl on x86 */
EXTERN_C
HRESULT
__cdecl
XfxExportCreate(
    _In_ REFCLSID Clsid,
    _Outptr_ IUnknown** Effect)
{
    CLSID Base = Clsid;
    XFX_KIND Kind = XfxEcho;

#if defined(_M_IX86)
    /* The x86 build needs SSE */
    if (!IsProcessorFeaturePresent(PF_XMMI_INSTRUCTIONS_AVAILABLE))
        return E_FAIL;
#endif

    /* Classes outside the first three make an echo, as on Windows */
    Base.Data4[7] = 0;
    if (IsEqualCLSID(Base, XfxClassBase) && Clsid.Data4[7] < XfxEcho)
        Kind = static_cast<XFX_KIND>(Clsid.Data4[7]);

    return XfxCreateEffect(Kind, Effect);
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        XfxFillProperties();
    }
    return TRUE;
}
