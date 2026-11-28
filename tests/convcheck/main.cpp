/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The RGB to NV12 conversion every OBS encoder takes its frames from, frame by frame
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * convcheck [-runtime system|reactx] [-compiler <dll>]
 *
 * Each frame clears an RGBA render target to a new color, converts it into the planes of an NV12
 * texture with vertex id triangles and no vertex buffer, and reads the planes back through a
 * staging copy. The constant buffers holding the color matrix are dynamic and written once, on the
 * first frame, as OBS writes them only when they change.
 *
 * With -compiler the shaders are built from shaders.hlsl at run time through D3DCompile of the given DLL,
 * as OBS builds its effects, instead of using the fxc output.
 */

#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "VSPos.h"
#include "VSTexPosLeft.h"
#include "PSY.h"
#include "PSUV.h"
#include "ShaderSource.h"

#define CC_WIDTH 256
#define CC_HEIGHT 144
#define CC_FRAMES 8
#define CC_STAGES 3

#define CC_VS_POS 0
#define CC_VS_LEFT 1
#define CC_PS_Y 2
#define CC_PS_UV 3

/* BT.709 limited range, as OBS fills color_vec0, color_vec1 and color_vec2 */
static const float CcColorVec[3][4] =
{
    { 0.182586f, 0.614231f, 0.062007f, 0.062745f },
    { -0.100644f, -0.338572f, 0.439216f, 0.501961f },
    { 0.439216f, -0.398942f, -0.040274f, 0.501961f },
};

typedef struct _CC_SHADER
{
    PCSTR Entry;
    PCSTR Profile;
    const void* Code;
    SIZE_T Size;
    ID3DBlob* Blob;
} CC_SHADER;

static CC_SHADER CcShaders[] =
{
    { "VSPos", "vs_5_0", g_VSPos, sizeof(g_VSPos), nullptr },
    { "VSTexPosLeft", "vs_5_0", g_VSTexPosLeft, sizeof(g_VSTexPosLeft), nullptr },
    { "PSY", "ps_5_0", g_PSY, sizeof(g_PSY), nullptr },
    { "PSUV", "ps_5_0", g_PSUV, sizeof(g_PSUV), nullptr },
};

static UINT CcFailures;

static
VOID
CcReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    CHAR Value[512];
    CHAR Line[640];
    va_list Args;

    va_start(Args, Format);
    vsnprintf(Value, sizeof(Value), Format, Args);
    va_end(Args);
    snprintf(Line, sizeof(Line), "%s: %s\n", Key, Value);
    fputs(Line, stdout);

    /* Also in the kernel debugger's log, for a machine whose console output is hard to get at */
    snprintf(Value, sizeof(Value), "convcheck: %s", Line);
    OutputDebugStringA(Value);
}

/* What the conversion should write for one color, one byte per plane channel */
static
BYTE
CcExpected(
    _In_ UINT Vec,
    _In_reads_(3) const float* Rgb)
{
    float Value = CcColorVec[Vec][0] * Rgb[0] + CcColorVec[Vec][1] * Rgb[1] + CcColorVec[Vec][2] * Rgb[2] +
                  CcColorVec[Vec][3];

    Value = Value < 0.0f ? 0.0f : (Value > 1.0f ? 1.0f : Value);
    return (BYTE)std::lround(Value * 255.0f);
}

static
HRESULT
CcMakeDynamicBuffer(
    _In_ ID3D11Device* Device,
    _In_ UINT Size,
    _Out_ ID3D11Buffer** Buffer)
{
    D3D11_BUFFER_DESC Desc = {};

    Desc.ByteWidth = (Size + 15) & ~15u;
    Desc.Usage = D3D11_USAGE_DYNAMIC;
    Desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return Device->CreateBuffer(&Desc, nullptr, Buffer);
}

static
VOID
CcUpload(
    _In_ ID3D11DeviceContext* Context,
    _In_ ID3D11Buffer* Buffer,
    _In_reads_bytes_(Size) const void* Data,
    _In_ UINT Size)
{
    D3D11_MAPPED_SUBRESOURCE Mapped;

    if (SUCCEEDED(Context->Map(Buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &Mapped)))
    {
        memcpy(Mapped.pData, Data, Size);
        Context->Unmap(Buffer, 0);
    }
}

/* Builds every entry point from the embedded source through the compiler DLL at Path */
static
BOOL
CcCompileShaders(
    _In_z_ PCWSTR Path)
{
    WCHAR Module[MAX_PATH];
    HMODULE Compiler;
    pD3DCompile Compile;
    BOOL Result = TRUE;

    Compiler = LoadLibraryW(Path);
    if (Compiler == nullptr)
    {
        CcReport("compiler", "cannot load %ls, error %lu", Path, GetLastError());
        return FALSE;
    }
    GetModuleFileNameW(Compiler, Module, _countof(Module));
    CcReport("compiler", "%ls", Module);

    Compile = reinterpret_cast<pD3DCompile>(GetProcAddress(Compiler, "D3DCompile"));
    if (Compile == nullptr)
    {
        CcReport("compiler", "no D3DCompile export");
        return FALSE;
    }

    for (CC_SHADER& Shader : CcShaders)
    {
        const SIZE_T FxcSize = Shader.Size;
        ID3DBlob* Errors = nullptr;
        CHAR Key[64];
        HRESULT hr;

        hr = Compile(g_ShaderSource, sizeof(g_ShaderSource) - 1, "shaders.hlsl", nullptr, nullptr, Shader.Entry,
                     Shader.Profile, 0, 0, &Shader.Blob, &Errors);
        snprintf(Key, sizeof(Key), "compile.%s", Shader.Entry);
        if (SUCCEEDED(hr) && Shader.Blob)
        {
            Shader.Code = Shader.Blob->GetBufferPointer();
            Shader.Size = Shader.Blob->GetBufferSize();
            CcReport(Key, "0x%08lX size %Iu (fxc %Iu)", hr, Shader.Size, FxcSize);
        }
        else
        {
            CcReport(Key, "0x%08lX", hr);
            Result = FALSE;
        }

        if (Errors)
        {
            fprintf(stdout, "%.*s\n", (int)Errors->GetBufferSize(), static_cast<const char*>(Errors->GetBufferPointer()));
            Errors->Release();
        }
    }

    return Result;
}

/* Converts frame after frame into one NV12 texture made with the given flags */
static
VOID
CcRun(
    _In_ ID3D11Device* Device,
    _In_ ID3D11DeviceContext* Context,
    _In_z_ PCSTR Name,
    _In_ UINT MiscFlags)
{
    ID3D11Texture2D* Source = nullptr;
    ID3D11RenderTargetView* SourceTarget = nullptr;
    ID3D11ShaderResourceView* SourceView = nullptr;
    ID3D11Texture2D* Nv12 = nullptr;
    ID3D11RenderTargetView* LumaTarget = nullptr;
    ID3D11RenderTargetView* ChromaTarget = nullptr;
    ID3D11Texture2D* Stages[CC_STAGES] = {};
    ID3D11VertexShader* PosShader = nullptr;
    ID3D11VertexShader* LeftShader = nullptr;
    ID3D11PixelShader* LumaShader = nullptr;
    ID3D11PixelShader* ChromaShader = nullptr;
    ID3D11Buffer* LeftConstants = nullptr;
    ID3D11Buffer* LumaConstants = nullptr;
    ID3D11Buffer* ChromaConstants = nullptr;
    ID3D11SamplerState* Sampler = nullptr;
    D3D11_TEXTURE2D_DESC Desc = {};
    D3D11_RENDER_TARGET_VIEW_DESC TargetDesc = {};
    D3D11_SAMPLER_DESC SamplerDesc = {};
    D3D11_MAPPED_SUBRESOURCE Mapped;
    D3D11_VIEWPORT Viewport = {};
    ID3D11Buffer* NoBuffer = nullptr;
    UINT Zero = 0;
    CHAR Key[64];
    HRESULT hr;
    UINT Frame;

    Desc.Width = CC_WIDTH;
    Desc.Height = CC_HEIGHT;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Source);
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(Source, nullptr, &SourceTarget);
    if (SUCCEEDED(hr))
        hr = Device->CreateShaderResourceView(Source, nullptr, &SourceView);
    snprintf(Key, sizeof(Key), "%s.source", Name);
    CcReport(Key, "0x%08lX", hr);

    /* OBS makes its conversion target this way and picks each plane by the view format alone */
    Desc.Format = DXGI_FORMAT_NV12;
    Desc.MiscFlags = MiscFlags;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Nv12);
    TargetDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    TargetDesc.Format = DXGI_FORMAT_R8_UNORM;
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(Nv12, &TargetDesc, &LumaTarget);
    TargetDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(Nv12, &TargetDesc, &ChromaTarget);
    snprintf(Key, sizeof(Key), "%s.nv12", Name);
    CcReport(Key, "0x%08lX", hr);

    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    for (UINT Index = 0; SUCCEEDED(hr) && Index < CC_STAGES; Index++)
        hr = Device->CreateTexture2D(&Desc, nullptr, &Stages[Index]);

    if (SUCCEEDED(hr))
        hr = Device->CreateVertexShader(CcShaders[CC_VS_POS].Code, CcShaders[CC_VS_POS].Size, nullptr, &PosShader);
    if (SUCCEEDED(hr))
        hr = Device->CreateVertexShader(CcShaders[CC_VS_LEFT].Code, CcShaders[CC_VS_LEFT].Size, nullptr, &LeftShader);
    if (SUCCEEDED(hr))
        hr = Device->CreatePixelShader(CcShaders[CC_PS_Y].Code, CcShaders[CC_PS_Y].Size, nullptr, &LumaShader);
    if (SUCCEEDED(hr))
        hr = Device->CreatePixelShader(CcShaders[CC_PS_UV].Code, CcShaders[CC_PS_UV].Size, nullptr, &ChromaShader);
    if (SUCCEEDED(hr))
        hr = CcMakeDynamicBuffer(Device, sizeof(float), &LeftConstants);
    if (SUCCEEDED(hr))
        hr = CcMakeDynamicBuffer(Device, sizeof(CcColorVec), &LumaConstants);
    if (SUCCEEDED(hr))
        hr = CcMakeDynamicBuffer(Device, sizeof(CcColorVec), &ChromaConstants);
    SamplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    SamplerDesc.AddressU = SamplerDesc.AddressV = SamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    SamplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr))
        hr = Device->CreateSamplerState(&SamplerDesc, &Sampler);
    snprintf(Key, sizeof(Key), "%s.pipeline", Name);
    CcReport(Key, "0x%08lX", hr);

    for (Frame = 0; SUCCEEDED(hr) && Frame < CC_FRAMES; Frame++)
    {
        const float Rgb[3] = { (float)((Frame * 37) % 200 + 30) / 255.0f, (float)((Frame * 71) % 200 + 20) / 255.0f,
                               (float)((Frame * 113) % 200 + 40) / 255.0f };
        const FLOAT Clear[4] = { Rgb[0], Rgb[1], Rgb[2], 1.0f };
        const float WidthInverse = 1.0f / CC_WIDTH;
        ID3D11Texture2D* Stage = Stages[Frame % CC_STAGES];
        IDXGIKeyedMutex* Mutex = nullptr;
        UINT LumaWrong = 0;
        UINT ChromaWrong = 0;
        BYTE FirstY = 0;
        BYTE FirstU = 0;
        BYTE FirstV = 0;

        if (MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
        {
            Nv12->QueryInterface(IID_PPV_ARGS(&Mutex));
            if (Mutex)
                Mutex->AcquireSync(0, INFINITE);
        }

        /* The frame OBS converts is a render target it just drew */
        Context->OMSetRenderTargets(1, &SourceTarget, nullptr);
        Context->ClearRenderTargetView(SourceTarget, Clear);

        /* The color matrix only goes up on the first frame; later frames draw with what is there */
        if (Frame == 0)
        {
            CcUpload(Context, LeftConstants, &WidthInverse, sizeof(WidthInverse));
            CcUpload(Context, LumaConstants, CcColorVec, sizeof(CcColorVec));
            CcUpload(Context, ChromaConstants, CcColorVec, sizeof(CcColorVec));
        }

        Context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        Context->IASetInputLayout(nullptr);
        Context->IASetVertexBuffers(0, 1, &NoBuffer, &Zero, &Zero);
        Context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
        Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        /* Luma, full size */
        Context->OMSetRenderTargets(1, &LumaTarget, nullptr);
        Viewport.Width = CC_WIDTH;
        Viewport.Height = CC_HEIGHT;
        Viewport.MaxDepth = 1.0f;
        Context->RSSetViewports(1, &Viewport);
        Context->VSSetShader(PosShader, nullptr, 0);
        Context->VSSetConstantBuffers(0, 1, &NoBuffer);
        Context->PSSetShader(LumaShader, nullptr, 0);
        Context->PSSetConstantBuffers(0, 1, &LumaConstants);
        Context->PSSetShaderResources(0, 1, &SourceView);
        Context->PSSetSamplers(0, 1, &Sampler);
        Context->Draw(3, 0);

        /* Chroma, half size */
        Context->OMSetRenderTargets(1, &ChromaTarget, nullptr);
        Viewport.Width = CC_WIDTH / 2;
        Viewport.Height = CC_HEIGHT / 2;
        Context->RSSetViewports(1, &Viewport);
        Context->VSSetShader(LeftShader, nullptr, 0);
        Context->VSSetConstantBuffers(0, 1, &LeftConstants);
        Context->PSSetShader(ChromaShader, nullptr, 0);
        Context->PSSetConstantBuffers(0, 1, &ChromaConstants);
        Context->PSSetShaderResources(0, 1, &SourceView);
        Context->Draw(3, 0);

        /* What an encoder that reads system memory gets, copied while the key is still held */
        Context->CopyResource(Stage, Nv12);
        if (Mutex)
        {
            Mutex->ReleaseSync(0);
            Mutex->Release();
        }
        hr = Context->Map(Stage, 0, D3D11_MAP_READ, 0, &Mapped);
        if (FAILED(hr))
        {
            snprintf(Key, sizeof(Key), "%s.frame%u.map", Name, Frame);
            CcReport(Key, "0x%08lX", hr);
            break;
        }

        const BYTE Y = CcExpected(0, Rgb);
        const BYTE U = CcExpected(1, Rgb);
        const BYTE V = CcExpected(2, Rgb);
        for (UINT Row = 0; Row < CC_HEIGHT; Row++)
        {
            const BYTE* Line = static_cast<const BYTE*>(Mapped.pData) + Row * Mapped.RowPitch;
            for (UINT Column = 0; Column < CC_WIDTH; Column++)
                LumaWrong += (abs((int)Line[Column] - (int)Y) > 1);
        }
        for (UINT Row = 0; Row < CC_HEIGHT / 2; Row++)
        {
            const BYTE* Line = static_cast<const BYTE*>(Mapped.pData) + (CC_HEIGHT + Row) * Mapped.RowPitch;
            for (UINT Column = 0; Column < CC_WIDTH; Column += 2)
                ChromaWrong += (abs((int)Line[Column] - (int)U) > 1) || (abs((int)Line[Column + 1] - (int)V) > 1);
        }
        FirstY = static_cast<const BYTE*>(Mapped.pData)[0];
        FirstU = static_cast<const BYTE*>(Mapped.pData)[CC_HEIGHT * Mapped.RowPitch];
        FirstV = static_cast<const BYTE*>(Mapped.pData)[CC_HEIGHT * Mapped.RowPitch + 1];
        Context->Unmap(Stage, 0);

        if (LumaWrong || ChromaWrong)
            CcFailures++;
        snprintf(Key, sizeof(Key), "%s.frame%u", Name, Frame);
        CcReport(Key, "y %u uv %u,%u expected y %u uv %u,%u, wrong luma %u, wrong chroma %u", FirstY, FirstU, FirstV, Y,
                 U, V, LumaWrong, ChromaWrong);
    }

    Context->ClearState();
    if (Sampler) Sampler->Release();
    if (ChromaConstants) ChromaConstants->Release();
    if (LumaConstants) LumaConstants->Release();
    if (LeftConstants) LeftConstants->Release();
    if (ChromaShader) ChromaShader->Release();
    if (LumaShader) LumaShader->Release();
    if (LeftShader) LeftShader->Release();
    if (PosShader) PosShader->Release();
    for (ID3D11Texture2D* Stage : Stages)
    {
        if (Stage) Stage->Release();
    }
    if (ChromaTarget) ChromaTarget->Release();
    if (LumaTarget) LumaTarget->Release();
    if (Nv12) Nv12->Release();
    if (SourceView) SourceView->Release();
    if (SourceTarget) SourceTarget->Release();
    if (Source) Source->Release();
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    D3D_FEATURE_LEVEL Levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                   D3D_FEATURE_LEVEL_10_0 };
    PCWSTR Runtime = L"system";
    PCWSTR CompilerPath = nullptr;
    std::wstring Folder;
    WCHAR Module[MAX_PATH];
    HMODULE D3D11;
    PFN_D3D11_CREATE_DEVICE CreateDevice;
    ID3D11Device* Device = nullptr;
    ID3D11DeviceContext* Context = nullptr;
    D3D_FEATURE_LEVEL Level = {};
    HRESULT hr;
    int Index;

    setvbuf(stdout, nullptr, _IONBF, 0);
    for (Index = 1; Index + 1 < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-runtime") == 0)
            Runtime = argv[Index + 1];
        else if (_wcsicmp(argv[Index], L"-compiler") == 0)
            CompilerPath = argv[Index + 1];
    }

    if (CompilerPath && !CcCompileShaders(CompilerPath))
        return 1;

    if (_wcsicmp(Runtime, L"reactx") == 0)
    {
        GetModuleFileNameW(nullptr, Module, _countof(Module));
        *(wcsrchr(Module, L'\\') + 1) = L'\0';
        Folder = std::wstring(Module) + L"reactx\\";
        LoadLibraryW((Folder + L"dxgi.dll").c_str());
    }

    D3D11 = LoadLibraryW((Folder + L"d3d11.dll").c_str());
    if (D3D11 == nullptr)
    {
        fprintf(stderr, "error: cannot load the runtime\n");
        return 1;
    }
    GetModuleFileNameW(D3D11, Module, _countof(Module));
    fprintf(stderr, "runtime = %ls (%ls)\n", Runtime, Module);
    CreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(D3D11, "D3D11CreateDevice"));
    if (CreateDevice == nullptr)
        return 1;

    /* Made as libobs-d3d11 makes its device */
    hr = CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, Levels,
                      _countof(Levels), D3D11_SDK_VERSION, &Device, &Level, &Context);
    CcReport("device", "0x%08lX level %X", hr, Level);
    if (FAILED(hr))
        return 1;

    CcRun(Device, Context, "plain", 0);
    CcRun(Device, Context, "keyed", D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX);

    CcReport("failures", "%u", CcFailures);
    Context->Release();
    Device->Release();
    for (CC_SHADER& Shader : CcShaders)
    {
        if (Shader.Blob)
            Shader.Blob->Release();
    }
    return CcFailures ? 1 : 0;
}
