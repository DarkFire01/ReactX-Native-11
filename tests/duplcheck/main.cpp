/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Desktop duplication the way OBS display capture drives it, on one runtime
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * duplcheck [-runtime system|reactx] [-output N] [-ms N]
 */

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <string>

typedef HRESULT (WINAPI* PFN_CREATE_FACTORY1)(REFIID, void**);

/* What a captured frame looked like once it was read back */
struct DcFrameStats
{
    UINT Width;
    UINT Height;
    DXGI_FORMAT Format;
    double NonBlack;
    UINT Sample[4];
};

static
const char*
DcFormatName(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
        case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
        default: return "other";
    }
}

/* Reads a frame back through a staging copy, as OBS would after CopyResource */
static
HRESULT
DcReadFrame(
    _In_ ID3D11Device* Device,
    _In_ ID3D11DeviceContext* Context,
    _In_ ID3D11Texture2D* Frame,
    _Out_ DcFrameStats* Stats)
{
    D3D11_TEXTURE2D_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ID3D11Texture2D* Copy = nullptr;
    ID3D11Texture2D* Staging = nullptr;
    ULONGLONG Lit = 0;
    HRESULT hr;
    UINT x, y;

    ZeroMemory(Stats, sizeof(*Stats));
    Frame->GetDesc(&Desc);
    Stats->Width = Desc.Width;
    Stats->Height = Desc.Height;
    Stats->Format = Desc.Format;

    /* OBS copies the frame into its own default texture first */
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    Desc.CPUAccessFlags = 0;
    Desc.MiscFlags = 0;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Copy);
    if (FAILED(hr))
        return hr;
    Context->CopyResource(Copy, Frame);

    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Staging);
    if (FAILED(hr))
    {
        Copy->Release();
        return hr;
    }
    Context->CopyResource(Staging, Copy);

    hr = Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped);
    if (SUCCEEDED(hr))
    {
        UINT Bpp = (Desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 : 4;

        for (y = 0; y < Desc.Height; y += 8)
        {
            const BYTE* Row = static_cast<const BYTE*>(Mapped.pData) + static_cast<SIZE_T>(y) * Mapped.RowPitch;

            for (x = 0; x < Desc.Width; x += 8)
            {
                const BYTE* Pixel = Row + static_cast<SIZE_T>(x) * Bpp;
                BOOL Any = FALSE;
                UINT i;

                for (i = 0; i < Bpp - (Bpp == 4 ? 1 : 2); i++)
                    Any = Any || Pixel[i] != 0;
                Lit += Any ? 1 : 0;
            }
        }

        Stats->NonBlack = static_cast<double>(Lit) / ((Desc.Height + 7) / 8) / ((Desc.Width + 7) / 8);
        {
            const BYTE* Center = static_cast<const BYTE*>(Mapped.pData) +
                                 static_cast<SIZE_T>(Desc.Height / 2) * Mapped.RowPitch +
                                 static_cast<SIZE_T>(Desc.Width / 2) * Bpp;
            for (x = 0; x < 4; x++)
                Stats->Sample[x] = Center[x];
        }
        Context->Unmap(Staging, 0);
    }

    Staging->Release();
    Copy->Release();
    return hr;
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    const wchar_t* Runtime = L"system";
    UINT OutputIndex = 0;
    DWORD RunMs = 2000;
    std::wstring Folder;
    WCHAR Module[MAX_PATH];
    HMODULE Dxgi, D3D11;
    PFN_CREATE_FACTORY1 CreateFactory1;
    PFN_D3D11_CREATE_DEVICE CreateDevice;
    IDXGIFactory1* Factory = nullptr;
    IDXGIAdapter1* Adapter = nullptr;
    IDXGIOutput* Output = nullptr;
    IDXGIOutput1* Output1 = nullptr;
    IDXGIOutput5* Output5 = nullptr;
    ID3D11Device* Device = nullptr;
    ID3D11DeviceContext* Context = nullptr;
    IDXGIOutputDuplication* Duplication = nullptr;
    DXGI_OUTDUPL_DESC DuplDesc;
    DXGI_OUTPUT_DESC OutputDesc;
    D3D_FEATURE_LEVEL Level;
    ULONGLONG Start;
    UINT Frames = 0, Timeouts = 0, Empty = 0, Errors = 0;
    HRESULT hr;
    int i;

    for (i = 1; i + 1 < argc; i += 2)
    {
        if (_wcsicmp(argv[i], L"-runtime") == 0)
            Runtime = argv[i + 1];
        else if (_wcsicmp(argv[i], L"-output") == 0)
            OutputIndex = _wtoi(argv[i + 1]);
        else if (_wcsicmp(argv[i], L"-ms") == 0)
            RunMs = _wtoi(argv[i + 1]);
    }

    if (_wcsicmp(Runtime, L"reactx") == 0)
    {
        GetModuleFileNameW(nullptr, Module, MAX_PATH);
        *(wcsrchr(Module, L'\\') + 1) = 0;
        Folder = std::wstring(Module) + L"reactx\\";
    }

    Dxgi = LoadLibraryW((Folder + L"dxgi.dll").c_str());
    D3D11 = LoadLibraryW((Folder + L"d3d11.dll").c_str());
    if (!Dxgi || !D3D11)
    {
        fprintf(stderr, "error: cannot load the runtime\n");
        return 1;
    }

    GetModuleFileNameW(Dxgi, Module, MAX_PATH);
    printf("runtime = %ls (%ls)\n", Runtime, Module);

    CreateFactory1 = reinterpret_cast<PFN_CREATE_FACTORY1>(GetProcAddress(Dxgi, "CreateDXGIFactory1"));
    CreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(D3D11, "D3D11CreateDevice"));

    hr = CreateFactory1(IID_PPV_ARGS(&Factory));
    printf("factory = %08lX\n", hr);
    if (FAILED(hr))
        return 1;

    hr = Factory->EnumAdapters1(0, &Adapter);
    printf("adapter = %08lX\n", hr);
    if (FAILED(hr))
        return 1;

    hr = Adapter->EnumOutputs(OutputIndex, &Output);
    printf("output %u = %08lX\n", OutputIndex, hr);
    if (FAILED(hr))
        return 1;

    Output->GetDesc(&OutputDesc);
    printf("output desc = %ls attached %d rect (%ld,%ld)-(%ld,%ld) rotation %d\n",
           OutputDesc.DeviceName, OutputDesc.AttachedToDesktop,
           OutputDesc.DesktopCoordinates.left, OutputDesc.DesktopCoordinates.top,
           OutputDesc.DesktopCoordinates.right, OutputDesc.DesktopCoordinates.bottom,
           OutputDesc.Rotation);

    /* OBS creates its device on the adapter with BGRA support */
    hr = CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                      nullptr, 0, D3D11_SDK_VERSION, &Device, &Level, &Context);
    printf("device = %08lX level %x\n", hr, Level);
    if (FAILED(hr))
        return 1;

    /* OBS asks for HDR or BGRA through DuplicateOutput1, then falls back to DuplicateOutput */
    if (SUCCEEDED(Output->QueryInterface(IID_PPV_ARGS(&Output5))))
    {
        const DXGI_FORMAT Formats[] = { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM };

        hr = Output5->DuplicateOutput1(Device, 0, ARRAYSIZE(Formats), Formats, &Duplication);
        printf("DuplicateOutput1 = %08lX\n", hr);
    }
    if (!Duplication)
    {
        hr = Output->QueryInterface(IID_PPV_ARGS(&Output1));
        printf("IDXGIOutput1 = %08lX\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = Output1->DuplicateOutput(Device, &Duplication);
            printf("DuplicateOutput = %08lX\n", hr);
        }
    }
    if (!Duplication)
        return 1;

    Duplication->GetDesc(&DuplDesc);
    printf("dupl desc = %ux%u %s rotation %d desktop-in-sysmem %d\n",
           DuplDesc.ModeDesc.Width, DuplDesc.ModeDesc.Height, DcFormatName(DuplDesc.ModeDesc.Format),
           DuplDesc.Rotation, DuplDesc.DesktopImageInSystemMemory);

    /* OBS polls once per video frame without waiting */
    Start = GetTickCount64();
    while (GetTickCount64() - Start < RunMs)
    {
        DXGI_OUTDUPL_FRAME_INFO Info;
        IDXGIResource* Resource = nullptr;
        ID3D11Texture2D* Texture = nullptr;
        DcFrameStats Stats;

        hr = Duplication->AcquireNextFrame(0, &Info, &Resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
        {
            Timeouts++;
            Sleep(16);
            continue;
        }
        if (FAILED(hr))
        {
            printf("AcquireNextFrame = %08lX\n", hr);
            Errors++;
            break;
        }

        if (Info.LastPresentTime.QuadPart == 0 && Info.AccumulatedFrames == 0)
            Empty++;

        hr = Resource->QueryInterface(IID_PPV_ARGS(&Texture));
        if (SUCCEEDED(hr) && Frames < 3)
        {
            HRESULT ReadHr = DcReadFrame(Device, Context, Texture, &Stats);

            printf("frame %u: present %lld accumulated %u pointer %lld visible %d shape %u | "
                   "read %08lX %ux%u %s non-black %.3f center %02X %02X %02X %02X\n",
                   Frames, Info.LastPresentTime.QuadPart, Info.AccumulatedFrames,
                   Info.LastMouseUpdateTime.QuadPart, Info.PointerPosition.Visible,
                   Info.PointerShapeBufferSize, ReadHr, Stats.Width, Stats.Height,
                   DcFormatName(Stats.Format), Stats.NonBlack,
                   Stats.Sample[0], Stats.Sample[1], Stats.Sample[2], Stats.Sample[3]);
        }
        else if (FAILED(hr))
        {
            printf("frame %u: no texture %08lX\n", Frames, hr);
        }

        if (Texture)
            Texture->Release();
        Resource->Release();
        hr = Duplication->ReleaseFrame();
        if (FAILED(hr))
        {
            printf("ReleaseFrame = %08lX\n", hr);
            Errors++;
        }
        Frames++;
        Sleep(16);
    }

    printf("summary: frames %u timeouts %u empty %u errors %u\n", Frames, Timeouts, Empty, Errors);

    Duplication->Release();
    if (Output5)
        Output5->Release();
    if (Output1)
        Output1->Release();
    Context->Release();
    Device->Release();
    Output->Release();
    Adapter->Release();
    Factory->Release();
    return 0;
}
