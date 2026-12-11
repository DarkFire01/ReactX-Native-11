/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 HAL device on the WARP driver: caps, formats, clears, draws and presents
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * d3d9halcheck [seconds]
 * Run inside ReactOS only. Prints PASS or FAIL per step and leaves the frame on screen.
 */

#include <windows.h>
#include <d3d9.h>

#include <cstdio>
#include <cstdlib>

static const UINT HcWidth = 640;
static const UINT HcHeight = 480;
static UINT HcFailures;
static BOOL HcQuiet;     /* frames after the first are only drawn, not reported */

typedef struct _HC_TL_COLOR
{
    FLOAT X, Y, Z, Rhw;
    D3DCOLOR Color;
} HC_TL_COLOR;

typedef struct _HC_TL_TEXTURE
{
    FLOAT X, Y, Z, Rhw;
    FLOAT U, V;
} HC_TL_TEXTURE;

typedef struct _HC_COLOR
{
    FLOAT X, Y, Z;
    D3DCOLOR Color;
} HC_COLOR;

/* vs_2_0: dcl_position v0; mov oPos, v0 */
static const DWORD HcVertexCode[] =
{
    0xFFFE0200,
    0x0200001F, 0x80000000, 0x900F0000,
    0x02000001, 0xC00F0000, 0x90E40000,
    0x0000FFFF,
};

/* ps_2_0: mov oC0, c0 */
static const DWORD HcPixelCode[] =
{
    0xFFFF0200,
    0x02000001, 0x800F0800, 0xA0E40000,
    0x0000FFFF,
};

static
VOID
HcReport(
    _In_ BOOL Passed,
    _In_z_ const char *Step,
    _In_ HRESULT Result)
{
    if (HcQuiet)
        return;
    printf("%s %s (hr %08lX)\n", Passed ? "PASS" : "FAIL", Step, Result);
    if (!Passed)
        HcFailures += 1;
}

static
LRESULT
CALLBACK
HcWindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    if (Message == WM_CLOSE)
    {
        DestroyWindow(Window);
        return 0;
    }
    return DefWindowProcW(Window, Message, WParam, LParam);
}

/* Reads one pixel of the back buffer as 0xRRGGBB */
static
BOOL
HcReadPixel(
    _In_ IDirect3DDevice9 *Device,
    _In_ IDirect3DSurface9 *Copy,
    _In_ UINT X,
    _In_ UINT Y,
    _Out_ DWORD *Pixel)
{
    IDirect3DSurface9 *Back = nullptr;
    D3DLOCKED_RECT Locked;
    HRESULT hr;

    *Pixel = 0;
    hr = Device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &Back);
    if (FAILED(hr))
        return FALSE;
    hr = Device->GetRenderTargetData(Back, Copy);
    Back->Release();
    if (FAILED(hr))
        return FALSE;
    hr = Copy->LockRect(&Locked, nullptr, D3DLOCK_READONLY);
    if (FAILED(hr))
        return FALSE;
    *Pixel = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(Locked.pBits) + (SIZE_T)Y * Locked.Pitch)[X] & 0xFFFFFF;
    Copy->UnlockRect();
    return TRUE;
}

static
VOID
HcExpectPixel(
    _In_ IDirect3DDevice9 *Device,
    _In_ IDirect3DSurface9 *Copy,
    _In_z_ const char *Step,
    _In_ UINT X,
    _In_ UINT Y,
    _In_ DWORD Want)
{
    DWORD Got;
    BOOL Read = HcReadPixel(Device, Copy, X, Y, &Got);

    printf("%s %s at %u,%u: got %06lX want %06lX%s\n", (Read && Got == Want) ? "PASS" : "FAIL", Step, X, Y, Got, Want,
           Read ? "" : " (readback failed)");
    if (!Read || Got != Want)
        HcFailures += 1;
}

static
VOID
HcCheckAdapter(
    _In_ IDirect3D9 *Nine)
{
    static const D3DFORMAT Depths[] = { D3DFMT_D16, D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D32 };
    D3DADAPTER_IDENTIFIER9 Id = {};
    D3DCAPS9 Caps = {};
    HRESULT hr;
    char Step[96];

    printf("adapters %u\n", Nine->GetAdapterCount());
    hr = Nine->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &Id);
    printf("adapter '%s' driver '%s' vendor %04lX device %04lX (hr %08lX)\n", Id.Description, Id.Driver, Id.VendorId, Id.DeviceId, hr);

    hr = Nine->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &Caps);
    HcReport(SUCCEEDED(hr), "GetDeviceCaps HAL", hr);
    printf("  DevCaps %08lX VS %08lX PS %08lX MaxTexture %lux%lu MaxStreams %lu RTs %lu\n", Caps.DevCaps, Caps.VertexShaderVersion,
           Caps.PixelShaderVersion, Caps.MaxTextureWidth, Caps.MaxTextureHeight, Caps.MaxStreams, Caps.NumSimultaneousRTs);
    HcReport(SUCCEEDED(hr) && Caps.VertexShaderVersion >= D3DVS_VERSION(3, 0) && Caps.PixelShaderVersion >= D3DPS_VERSION(3, 0),
             "HAL reports shader model 3", hr);

    hr = Nine->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, TRUE);
    HcReport(SUCCEEDED(hr), "CheckDeviceType HAL X8R8G8B8 windowed", hr);
    hr = Nine->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, TRUE);
    HcReport(SUCCEEDED(hr), "CheckDeviceType HAL A8R8G8B8 back buffer", hr);

    for (D3DFORMAT Depth : Depths)
    {
        hr = Nine->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, Depth);
        printf("  CheckDeviceFormat depth %u = %08lX\n", (UINT)Depth, hr);
        if (FAILED(hr))
            continue;
        hr = Nine->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, Depth);
        sprintf_s(Step, sizeof(Step), "CheckDepthStencilMatch format %u", (UINT)Depth);
        HcReport(SUCCEEDED(hr), Step, hr);
    }
    hr = Nine->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_D16);
    HcReport(SUCCEEDED(hr), "CheckDepthStencilMatch D16", hr);
}

static
IDirect3DDevice9 *
HcCreateDevice(
    _In_ IDirect3D9 *Nine,
    _In_ HWND Window)
{
    static const DWORD Processing[] =
    {
        D3DCREATE_HARDWARE_VERTEXPROCESSING, D3DCREATE_MIXED_VERTEXPROCESSING, D3DCREATE_SOFTWARE_VERTEXPROCESSING
    };
    D3DPRESENT_PARAMETERS Present = {};
    IDirect3DDevice9 *Device = nullptr;
    HRESULT hr = E_FAIL;

    Present.BackBufferWidth = HcWidth;
    Present.BackBufferHeight = HcHeight;
    Present.BackBufferFormat = D3DFMT_X8R8G8B8;
    Present.BackBufferCount = 1;
    Present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Present.hDeviceWindow = Window;
    Present.Windowed = TRUE;
    Present.EnableAutoDepthStencil = TRUE;
    Present.AutoDepthStencilFormat = D3DFMT_D16;
    Present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    for (DWORD Flags : Processing)
    {
        D3DPRESENT_PARAMETERS Copy = Present;

        hr = Nine->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Window, Flags, &Copy, &Device);
        printf("  CreateDevice HAL flags %08lX = %08lX\n", Flags, hr);
        if (SUCCEEDED(hr))
            break;
    }
    HcReport(SUCCEEDED(hr), "CreateDevice HAL with a D16 depth buffer", hr);
    return SUCCEEDED(hr) ? Device : nullptr;
}

static
VOID
HcDrawScene(
    _In_ IDirect3DDevice9 *Device,
    _In_opt_ IDirect3DTexture9 *Texture,
    _In_opt_ IDirect3DVertexShader9 *VertexShader,
    _In_opt_ IDirect3DPixelShader9 *PixelShader,
    _In_opt_ IDirect3DVertexDeclaration9 *Declaration)
{
    static const HC_TL_COLOR Triangle[] =
    {
        { 320.0f, 140.0f, 0.5f, 1.0f, 0xFF00FF00 },
        { 420.0f, 340.0f, 0.5f, 1.0f, 0xFF00FF00 },
        { 220.0f, 340.0f, 0.5f, 1.0f, 0xFF00FF00 },
    };
    static const HC_TL_TEXTURE Textured[] =
    {
        { 10.0f, 400.0f, 0.5f, 1.0f, 0.0f, 0.0f },
        { 110.0f, 400.0f, 0.5f, 1.0f, 1.0f, 0.0f },
        { 10.0f, 470.0f, 0.5f, 1.0f, 0.0f, 1.0f },
        { 110.0f, 470.0f, 0.5f, 1.0f, 1.0f, 1.0f },
    };
    static const HC_COLOR Untransformed[] =
    {
        { -0.9f, 0.2f, 0.5f, 0xFFFFFF00 },
        { -0.5f, 0.2f, 0.5f, 0xFFFFFF00 },
        { -0.9f, -0.2f, 0.5f, 0xFFFFFF00 },
        { -0.5f, -0.2f, 0.5f, 0xFFFFFF00 },
    };
    static const FLOAT Shaded[4][3] =
    {
        { 0.5f, 0.2f, 0.5f },
        { 0.9f, 0.2f, 0.5f },
        { 0.5f, -0.2f, 0.5f },
        { 0.9f, -0.2f, 0.5f },
    };
    static const HC_TL_COLOR Cover[] =
    {
        { 0.0f, 0.0f, 0.75f, 1.0f, 0xFFFFFFFF },
        { 640.0f, 0.0f, 0.75f, 1.0f, 0xFFFFFFFF },
        { 0.0f, 480.0f, 0.75f, 1.0f, 0xFFFFFFFF },
        { 640.0f, 480.0f, 0.75f, 1.0f, 0xFFFFFFFF },
    };
    static const FLOAT Blue[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    HRESULT hr;

    hr = Device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFF0000, 1.0f, 0);
    HcReport(SUCCEEDED(hr), "Clear red, depth 1", hr);
    hr = Device->BeginScene();
    HcReport(SUCCEEDED(hr), "BeginScene", hr);

    Device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    Device->SetRenderState(D3DRS_LIGHTING, FALSE);
    Device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    Device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);

    /* Fixed function, pretransformed */
    Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, Triangle, sizeof(Triangle[0]));
    HcReport(SUCCEEDED(hr), "DrawPrimitiveUP pretransformed triangle", hr);

    if (Texture != nullptr)
    {
        Device->SetTexture(0, Texture);
        Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Textured, sizeof(Textured[0]));
        HcReport(SUCCEEDED(hr), "DrawPrimitiveUP textured quad", hr);
        Device->SetTexture(0, nullptr);
        Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    }

    /* Fixed function, transformed by identity matrices */
    Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    Device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Untransformed, sizeof(Untransformed[0]));
    HcReport(SUCCEEDED(hr), "DrawPrimitiveUP fixed function quad", hr);

    /* Shader model 2 */
    if (VertexShader != nullptr && PixelShader != nullptr && Declaration != nullptr)
    {
        Device->SetVertexDeclaration(Declaration);
        Device->SetVertexShader(VertexShader);
        Device->SetPixelShader(PixelShader);
        Device->SetPixelShaderConstantF(0, Blue, 1);
        hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Shaded, sizeof(Shaded[0]));
        HcReport(SUCCEEDED(hr), "DrawPrimitiveUP vs_2_0 and ps_2_0 quad", hr);
        Device->SetVertexShader(nullptr);
        Device->SetPixelShader(nullptr);
    }

    /* A full screen cover behind everything drawn so far: only the cleared depth lets it through */
    Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Cover, sizeof(Cover[0]));
    HcReport(SUCCEEDED(hr), "DrawPrimitiveUP depth tested cover", hr);

    hr = Device->EndScene();
    HcReport(SUCCEEDED(hr), "EndScene", hr);
}

int
__cdecl
main(
    _In_ int argc,
    _In_reads_(argc) char **argv)
{
    WNDCLASSW Class = {};
    IDirect3D9 *Nine;
    IDirect3DDevice9 *Device;
    IDirect3DSurface9 *Copy = nullptr;
    IDirect3DTexture9 *Texture = nullptr;
    IDirect3DVertexShader9 *VertexShader = nullptr;
    IDirect3DPixelShader9 *PixelShader = nullptr;
    IDirect3DVertexDeclaration9 *Declaration = nullptr;
    D3DVERTEXELEMENT9 Elements[] =
    {
        { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        D3DDECL_END()
    };
    DWORD Seconds = (argc > 1) ? (DWORD)atoi(argv[1]) : 5;
    ULONGLONG Until;
    HWND Window;
    HRESULT hr;
    MSG Message;

    Class.lpfnWndProc = HcWindowProc;
    Class.hInstance = GetModuleHandleW(nullptr);
    Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    Class.lpszClassName = L"D3D9HalCheck";
    RegisterClassW(&Class);
    RECT Frame = { 0, 0, (LONG)HcWidth, (LONG)HcHeight };
    AdjustWindowRect(&Frame, WS_OVERLAPPEDWINDOW, FALSE);
    Window = CreateWindowW(Class.lpszClassName, L"d3d9halcheck", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, Frame.right - Frame.left,
                           Frame.bottom - Frame.top, nullptr, nullptr, Class.hInstance, nullptr);
    if (Window == nullptr)
    {
        printf("FAIL CreateWindow %lu\n", GetLastError());
        return 1;
    }

    Nine = Direct3DCreate9(D3D_SDK_VERSION);
    if (Nine == nullptr)
    {
        printf("FAIL Direct3DCreate9\n");
        return 1;
    }
    HcCheckAdapter(Nine);
    Device = HcCreateDevice(Nine, Window);
    if (Device == nullptr)
    {
        Nine->Release();
        printf("%u failure(s)\n", HcFailures);
        return 1;
    }

    hr = Device->CreateOffscreenPlainSurface(HcWidth, HcHeight, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &Copy, nullptr);
    HcReport(SUCCEEDED(hr), "CreateOffscreenPlainSurface for readback", hr);

    /* One magenta texel */
    hr = Device->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &Texture, nullptr);
    HcReport(SUCCEEDED(hr), "CreateTexture managed A8R8G8B8", hr);
    if (SUCCEEDED(hr))
    {
        D3DLOCKED_RECT Locked;

        hr = Texture->LockRect(0, &Locked, nullptr, 0);
        HcReport(SUCCEEDED(hr), "LockRect texture", hr);
        if (SUCCEEDED(hr))
        {
            *static_cast<DWORD *>(Locked.pBits) = 0xFFFF00FF;
            Texture->UnlockRect(0);
        }
    }

    hr = Device->CreateVertexShader(HcVertexCode, &VertexShader);
    HcReport(SUCCEEDED(hr), "CreateVertexShader vs_2_0", hr);
    hr = Device->CreatePixelShader(HcPixelCode, &PixelShader);
    HcReport(SUCCEEDED(hr), "CreatePixelShader ps_2_0", hr);
    hr = Device->CreateVertexDeclaration(Elements, &Declaration);
    HcReport(SUCCEEDED(hr), "CreateVertexDeclaration", hr);

    HcDrawScene(Device, Texture, VertexShader, PixelShader, Declaration);
    if (Copy != nullptr)
    {
        HcExpectPixel(Device, Copy, "pretransformed triangle is green", 320, 240, 0x00FF00);
        HcExpectPixel(Device, Copy, "fixed function quad is yellow", 96, 240, 0xFFFF00);
        HcExpectPixel(Device, Copy, "shader quad is blue", 544, 240, 0x0000FF);
        if (Texture != nullptr)
            HcExpectPixel(Device, Copy, "textured quad is magenta", 60, 435, 0xFF00FF);
        HcExpectPixel(Device, Copy, "cover passes the cleared depth", 630, 10, 0xFFFFFF);
    }
    hr = Device->Present(nullptr, nullptr, nullptr, nullptr);
    HcReport(SUCCEEDED(hr), "Present", hr);

    /* Keep the frame up for the tester */
    HcQuiet = TRUE;
    Until = GetTickCount64() + (ULONGLONG)Seconds * 1000;
    while (GetTickCount64() < Until && IsWindow(Window))
    {
        while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        HcDrawScene(Device, Texture, VertexShader, PixelShader, Declaration);
        if (FAILED(Device->Present(nullptr, nullptr, nullptr, nullptr)))
            break;
        Sleep(16);
    }

    if (Declaration != nullptr)
        Declaration->Release();
    if (PixelShader != nullptr)
        PixelShader->Release();
    if (VertexShader != nullptr)
        VertexShader->Release();
    if (Texture != nullptr)
        Texture->Release();
    if (Copy != nullptr)
        Copy->Release();
    Device->Release();
    Nine->Release();
    HcQuiet = FALSE;
    printf("%u failure(s)\n", HcFailures);
    return HcFailures != 0;
}
