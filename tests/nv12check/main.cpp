/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per plane views of NV12 and P010 textures the way OBS converts RGB to NV12, on one runtime
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * nv12check [-runtime system|reactx]
 */

#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>

#include <cstdarg>
#include <cstdio>
#include <string>

#include "CoverVS.h"
#include "FillPS.h"
#include "ReadPS.h"
#include "FillCS.h"

#define NC_SIZE 64
#define NC_READ_SIZE 8

/* A planar format, the view formats of its planes and the plane values each pass writes */
struct NcPlanar
{
    DXGI_FORMAT Format;
    const char* Name;
    DXGI_FORMAT Luma;
    DXGI_FORMAT Chroma;
    DXGI_FORMAT LumaUint;
    DXGI_FORMAT ChromaUint;
    DXGI_FORMAT WrongSize;
    UINT Bytes;
    UINT Clear[3];
    UINT Draw[3];
    UINT Compute[3];
};

/* Low bits stay clear so P010 keeps every value exactly */
static const NcPlanar NcFormats[] =
{
    { DXGI_FORMAT_NV12, "NV12", DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8_UINT,
      DXGI_FORMAT_R8G8_UINT, DXGI_FORMAT_R16_UNORM, 1, { 100, 50, 200 }, { 30, 220, 90 }, { 170, 10, 240 } },
    { DXGI_FORMAT_P010, "P010", DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16_UINT,
      DXGI_FORMAT_R16G16_UINT, DXGI_FORMAT_R8_UNORM, 2, { 0x6400, 0x3200, 0xC800 }, { 0x1E00, 0xDC00, 0x5A00 },
      { 0xAA00, 0x0A00, 0xF000 } },
};

/* The four views a conversion pass needs */
struct NcPlaneViews
{
    ID3D11ShaderResourceView* LumaSrv;
    ID3D11ShaderResourceView* ChromaSrv;
    ID3D11RenderTargetView* LumaRtv;
    ID3D11RenderTargetView* ChromaRtv;
};

struct NcShaders
{
    ID3D11VertexShader* Cover;
    ID3D11PixelShader* Fill;
    ID3D11PixelShader* Read;
    ID3D11ComputeShader* FillCompute;
    ID3D11Buffer* Constants;
};

static
VOID
NcReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Args;

    printf("%s: ", Key);
    va_start(Args, Format);
    vprintf(Format, Args);
    va_end(Args);
    printf("\n");
}

static
const char*
NcFormatName(
    _In_ DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_UNKNOWN: return "UNKNOWN";
        case DXGI_FORMAT_R8_UNORM: return "R8_UNORM";
        case DXGI_FORMAT_R8_UINT: return "R8_UINT";
        case DXGI_FORMAT_R8G8_UNORM: return "R8G8_UNORM";
        case DXGI_FORMAT_R8G8_UINT: return "R8G8_UINT";
        case DXGI_FORMAT_R16_UNORM: return "R16_UNORM";
        case DXGI_FORMAT_R16_UINT: return "R16_UINT";
        case DXGI_FORMAT_R16G16_UNORM: return "R16G16_UNORM";
        case DXGI_FORMAT_R16G16_UINT: return "R16G16_UINT";
        case DXGI_FORMAT_R32_UINT: return "R32_UINT";
        case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
        case DXGI_FORMAT_NV12: return "NV12";
        case DXGI_FORMAT_P010: return "P010";
        default: return "other";
    }
}

static
float
NcUnorm(
    _In_ const NcPlanar& Planar,
    _In_ UINT Value)
{
    return static_cast<float>(Value) / static_cast<float>((Planar.Bytes == 1) ? 0xFF : 0xFFFF);
}

static
UINT
NcSample(
    _In_ const BYTE* Data,
    _In_ UINT Bytes)
{
    return (Bytes == 1) ? Data[0] : *reinterpret_cast<const USHORT*>(Data);
}

/* Copies the planar texture to staging and compares every Y and UV sample with the expected values */
static
VOID
NcVerifyPlanes(
    _In_z_ PCSTR Key,
    _In_ ID3D11Device* Device,
    _In_ ID3D11DeviceContext* Context,
    _In_ ID3D11Texture2D* Texture,
    _In_ const NcPlanar& Planar,
    _In_reads_(3) const UINT* Expected)
{
    D3D11_TEXTURE2D_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ID3D11Texture2D* Staging = nullptr;
    UINT LumaBad = 0, ChromaBad = 0;
    UINT FirstLuma = 0, FirstU = 0, FirstV = 0;
    HRESULT hr;
    UINT x, y;

    Texture->GetDesc(&Desc);
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.MiscFlags = 0;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Staging);
    if (FAILED(hr))
    {
        NcReport(Key, "staging 0x%08lX", hr);
        return;
    }

    Context->CopyResource(Staging, Texture);
    hr = Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped);
    if (FAILED(hr))
    {
        NcReport(Key, "map 0x%08lX", hr);
        Staging->Release();
        return;
    }

    for (y = 0; y < Desc.Height; y++)
    {
        const BYTE* Row = static_cast<const BYTE*>(Mapped.pData) + static_cast<SIZE_T>(y) * Mapped.RowPitch;

        for (x = 0; x < Desc.Width; x++)
        {
            UINT Value = NcSample(Row + x * Planar.Bytes, Planar.Bytes);

            if (Value != Expected[0] && LumaBad++ == 0)
                FirstLuma = Value;
        }
    }

    /* The chroma plane starts right after the last luma row */
    for (y = 0; y < Desc.Height / 2; y++)
    {
        const BYTE* Row = static_cast<const BYTE*>(Mapped.pData) +
                          static_cast<SIZE_T>(Mapped.RowPitch) * (Desc.Height + y);

        for (x = 0; x < Desc.Width / 2; x++)
        {
            UINT U = NcSample(Row + x * 2 * Planar.Bytes, Planar.Bytes);
            UINT V = NcSample(Row + (x * 2 + 1) * Planar.Bytes, Planar.Bytes);

            if ((U != Expected[1] || V != Expected[2]) && ChromaBad++ == 0)
            {
                FirstU = U;
                FirstV = V;
            }
        }
    }

    Context->Unmap(Staging, 0);
    Staging->Release();

    if (LumaBad == 0 && ChromaBad == 0)
        NcReport(Key, "ok");
    else
        NcReport(Key, "bad luma %u (first %X) chroma %u (first %X,%X) want %X %X,%X", LumaBad, FirstLuma, ChromaBad,
                 FirstU, FirstV, Expected[0], Expected[1], Expected[2]);
}

static
HRESULT
NcCreatePlanar(
    _In_ ID3D11Device* Device,
    _In_ const NcPlanar& Planar,
    _In_ UINT BindFlags,
    _In_ UINT MiscFlags,
    _Outptr_result_maybenull_ ID3D11Texture2D** Texture)
{
    D3D11_TEXTURE2D_DESC Desc = {};

    Desc.Width = NC_SIZE;
    Desc.Height = NC_SIZE;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = Planar.Format;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.BindFlags = BindFlags;
    Desc.MiscFlags = MiscFlags;
    *Texture = nullptr;
    return Device->CreateTexture2D(&Desc, nullptr, Texture);
}

static
VOID
NcSetViewport(
    _In_ ID3D11DeviceContext* Context,
    _In_ UINT Width,
    _In_ UINT Height)
{
    D3D11_VIEWPORT Viewport = { 0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height), 0.0f, 1.0f };

    Context->RSSetViewports(1, &Viewport);
}

static
VOID
NcSetFill(
    _In_ ID3D11DeviceContext* Context,
    _In_ const NcShaders& Shaders,
    _In_ float X,
    _In_ float Y,
    _In_ float Z)
{
    float Color[4] = { X, Y, Z, 1.0f };

    Context->UpdateSubresource(Shaders.Constants, 0, nullptr, Color, 0, 0);
}

/* Clears, draws and reads back the planes through one set of views */
static
VOID
NcRunPlanes(
    _In_z_ PCSTR Prefix,
    _In_ ID3D11Device* Device,
    _In_ ID3D11DeviceContext* Context,
    _In_ ID3D11Texture2D* Texture,
    _In_ const NcPlanar& Planar,
    _In_ const NcPlaneViews& Views,
    _In_ const NcShaders& Shaders)
{
    std::string Key;
    float Luma[4] = { NcUnorm(Planar, Planar.Clear[0]), 0.0f, 0.0f, 1.0f };
    float Chroma[4] = { NcUnorm(Planar, Planar.Clear[1]), NcUnorm(Planar, Planar.Clear[2]), 0.0f, 1.0f };
    D3D11_TEXTURE2D_DESC ReadDesc = {};
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ID3D11Texture2D* ReadTarget = nullptr;
    ID3D11Texture2D* ReadStaging = nullptr;
    ID3D11RenderTargetView* ReadView = nullptr;
    ID3D11ShaderResourceView* Planes[2] = { Views.LumaSrv, Views.ChromaSrv };
    ID3D11ShaderResourceView* NoPlanes[2] = {};
    HRESULT hr;

    Context->ClearRenderTargetView(Views.LumaRtv, Luma);
    Context->ClearRenderTargetView(Views.ChromaRtv, Chroma);
    Key = std::string(Prefix) + " clear";
    NcVerifyPlanes(Key.c_str(), Device, Context, Texture, Planar, Planar.Clear);

    /* OBS draws the luma pass at full size and the chroma pass at half size */
    Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Context->IASetInputLayout(nullptr);
    Context->VSSetShader(Shaders.Cover, nullptr, 0);
    Context->PSSetShader(Shaders.Fill, nullptr, 0);
    Context->PSSetConstantBuffers(0, 1, &Shaders.Constants);

    NcSetFill(Context, Shaders, NcUnorm(Planar, Planar.Draw[0]), 0.0f, 0.0f);
    Context->OMSetRenderTargets(1, &Views.LumaRtv, nullptr);
    NcSetViewport(Context, NC_SIZE, NC_SIZE);
    Context->Draw(3, 0);

    NcSetFill(Context, Shaders, NcUnorm(Planar, Planar.Draw[1]), NcUnorm(Planar, Planar.Draw[2]), 0.0f);
    Context->OMSetRenderTargets(1, &Views.ChromaRtv, nullptr);
    NcSetViewport(Context, NC_SIZE / 2, NC_SIZE / 2);
    Context->Draw(3, 0);
    Context->OMSetRenderTargets(0, nullptr, nullptr);

    Key = std::string(Prefix) + " draw";
    NcVerifyPlanes(Key.c_str(), Device, Context, Texture, Planar, Planar.Draw);

    /* Sample both planes back through the shader resource views */
    ReadDesc.Width = NC_READ_SIZE;
    ReadDesc.Height = NC_READ_SIZE;
    ReadDesc.MipLevels = 1;
    ReadDesc.ArraySize = 1;
    ReadDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    ReadDesc.SampleDesc.Count = 1;
    ReadDesc.Usage = D3D11_USAGE_DEFAULT;
    ReadDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
    Key = std::string(Prefix) + " read";
    hr = Device->CreateTexture2D(&ReadDesc, nullptr, &ReadTarget);
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(ReadTarget, nullptr, &ReadView);
    ReadDesc.Usage = D3D11_USAGE_STAGING;
    ReadDesc.BindFlags = 0;
    ReadDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(hr))
        hr = Device->CreateTexture2D(&ReadDesc, nullptr, &ReadStaging);
    if (FAILED(hr))
    {
        NcReport(Key.c_str(), "setup 0x%08lX", hr);
    }
    else
    {
        Context->OMSetRenderTargets(1, &ReadView, nullptr);
        Context->PSSetShader(Shaders.Read, nullptr, 0);
        Context->PSSetShaderResources(0, 2, Planes);
        NcSetViewport(Context, NC_READ_SIZE, NC_READ_SIZE);
        Context->Draw(3, 0);
        Context->PSSetShaderResources(0, 2, NoPlanes);
        Context->OMSetRenderTargets(0, nullptr, nullptr);
        Context->CopyResource(ReadStaging, ReadTarget);

        hr = Context->Map(ReadStaging, 0, D3D11_MAP_READ, 0, &Mapped);
        if (FAILED(hr))
        {
            NcReport(Key.c_str(), "map 0x%08lX", hr);
        }
        else
        {
            const float* Pixel = static_cast<const float*>(Mapped.pData);
            UINT Got[3];
            UINT Index;
            BOOLEAN Match = TRUE;

            for (Index = 0; Index < 3; Index++)
            {
                Got[Index] = static_cast<UINT>(Pixel[Index] * ((Planar.Bytes == 1) ? 255.0f : 65535.0f) + 0.5f);
                Match = Match && Got[Index] == Planar.Draw[Index];
            }
            if (Match)
                NcReport(Key.c_str(), "ok");
            else
                NcReport(Key.c_str(), "bad %X %X,%X want %X %X,%X", Got[0], Got[1], Got[2], Planar.Draw[0],
                         Planar.Draw[1], Planar.Draw[2]);
            Context->Unmap(ReadStaging, 0);
        }
    }

    if (ReadStaging)
        ReadStaging->Release();
    if (ReadView)
        ReadView->Release();
    if (ReadTarget)
        ReadTarget->Release();
}

static
VOID
NcReleaseViews(
    _Inout_ NcPlaneViews* Views)
{
    if (Views->LumaSrv)
        Views->LumaSrv->Release();
    if (Views->ChromaSrv)
        Views->ChromaSrv->Release();
    if (Views->LumaRtv)
        Views->LumaRtv->Release();
    if (Views->ChromaRtv)
        Views->ChromaRtv->Release();
    ZeroMemory(Views, sizeof(*Views));
}

/* What a view reports about itself, including the plane its newer desc names */
static
VOID
NcDescribeSrv(
    _In_z_ PCSTR Key,
    _In_ HRESULT hr,
    _In_opt_ ID3D11ShaderResourceView* View)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc;
    D3D11_SHADER_RESOURCE_VIEW_DESC1 Desc1;
    ID3D11ShaderResourceView1* View1 = nullptr;

    if (FAILED(hr) || View == nullptr)
    {
        NcReport(Key, "0x%08lX", hr);
        return;
    }

    View->GetDesc(&Desc);
    if (FAILED(View->QueryInterface(IID_PPV_ARGS(&View1))))
    {
        NcReport(Key, "0x%08lX format %s dimension %u mips %u+%u no desc1", hr, NcFormatName(Desc.Format),
                 Desc.ViewDimension, Desc.Texture2D.MostDetailedMip, Desc.Texture2D.MipLevels);
        return;
    }

    View1->GetDesc1(&Desc1);
    View1->Release();
    NcReport(Key, "0x%08lX format %s dimension %u mips %u+%u plane %u", hr, NcFormatName(Desc.Format),
             Desc.ViewDimension, Desc.Texture2D.MostDetailedMip, Desc.Texture2D.MipLevels,
             (Desc1.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) ? Desc1.Texture2DArray.PlaneSlice
                                                                         : Desc1.Texture2D.PlaneSlice);
}

static
VOID
NcDescribeRtv(
    _In_z_ PCSTR Key,
    _In_ HRESULT hr,
    _In_opt_ ID3D11RenderTargetView* View)
{
    D3D11_RENDER_TARGET_VIEW_DESC Desc;
    D3D11_RENDER_TARGET_VIEW_DESC1 Desc1;
    ID3D11RenderTargetView1* View1 = nullptr;

    if (FAILED(hr) || View == nullptr)
    {
        NcReport(Key, "0x%08lX", hr);
        return;
    }

    View->GetDesc(&Desc);
    if (FAILED(View->QueryInterface(IID_PPV_ARGS(&View1))))
    {
        NcReport(Key, "0x%08lX format %s dimension %u mip %u no desc1", hr, NcFormatName(Desc.Format),
                 Desc.ViewDimension, Desc.Texture2D.MipSlice);
        return;
    }

    View1->GetDesc1(&Desc1);
    View1->Release();
    NcReport(Key, "0x%08lX format %s dimension %u mip %u plane %u", hr, NcFormatName(Desc.Format), Desc.ViewDimension,
             Desc.Texture2D.MipSlice,
             (Desc1.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) ? Desc1.Texture2DArray.PlaneSlice
                                                                         : Desc1.Texture2D.PlaneSlice);
}

static
VOID
NcDescribeUav(
    _In_z_ PCSTR Key,
    _In_ HRESULT hr,
    _In_opt_ ID3D11UnorderedAccessView* View)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc;
    D3D11_UNORDERED_ACCESS_VIEW_DESC1 Desc1;
    ID3D11UnorderedAccessView1* View1 = nullptr;

    if (FAILED(hr) || View == nullptr)
    {
        NcReport(Key, "0x%08lX", hr);
        return;
    }

    View->GetDesc(&Desc);
    if (FAILED(View->QueryInterface(IID_PPV_ARGS(&View1))))
    {
        NcReport(Key, "0x%08lX format %s dimension %u mip %u no desc1", hr, NcFormatName(Desc.Format),
                 Desc.ViewDimension, Desc.Texture2D.MipSlice);
        return;
    }

    View1->GetDesc1(&Desc1);
    View1->Release();
    NcReport(Key, "0x%08lX format %s dimension %u mip %u plane %u", hr, NcFormatName(Desc.Format), Desc.ViewDimension,
             Desc.Texture2D.MipSlice,
             (Desc1.ViewDimension == D3D11_UAV_DIMENSION_TEXTURE2DARRAY) ? Desc1.Texture2DArray.PlaneSlice
                                                                         : Desc1.Texture2D.PlaneSlice);
}

/* Legacy view descs pick the plane from the format alone */
static
VOID
NcCheckLegacyViews(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11Device* Device,
    _In_ ID3D11Texture2D* Texture,
    _In_ BOOLEAN WithUav)
{
    const DXGI_FORMAT Formats[] =
    {
        Planar.Luma, Planar.Chroma, Planar.LumaUint, Planar.ChromaUint, Planar.WrongSize, DXGI_FORMAT_R32_UINT,
        DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM, Planar.Format, DXGI_FORMAT_UNKNOWN,
    };
    char Key[160];
    HRESULT hr;

    for (DXGI_FORMAT Format : Formats)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC SrvDesc = {};
        D3D11_RENDER_TARGET_VIEW_DESC RtvDesc = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC UavDesc = {};
        ID3D11ShaderResourceView* Srv = nullptr;
        ID3D11RenderTargetView* Rtv = nullptr;
        ID3D11UnorderedAccessView* Uav = nullptr;

        SrvDesc.Format = Format;
        SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        SrvDesc.Texture2D.MipLevels = 1;
        hr = Device->CreateShaderResourceView(Texture, &SrvDesc, &Srv);
        sprintf_s(Key, "%s legacy srv %s", Planar.Name, NcFormatName(Format));
        NcDescribeSrv(Key, hr, Srv);
        if (Srv)
            Srv->Release();

        RtvDesc.Format = Format;
        RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        hr = Device->CreateRenderTargetView(Texture, &RtvDesc, &Rtv);
        sprintf_s(Key, "%s legacy rtv %s", Planar.Name, NcFormatName(Format));
        NcDescribeRtv(Key, hr, Rtv);
        if (Rtv)
            Rtv->Release();

        if (!WithUav)
            continue;

        UavDesc.Format = Format;
        UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        hr = Device->CreateUnorderedAccessView(Texture, &UavDesc, &Uav);
        sprintf_s(Key, "%s legacy uav %s", Planar.Name, NcFormatName(Format));
        NcDescribeUav(Key, hr, Uav);
        if (Uav)
            Uav->Release();
    }

    /* No desc at all, an array desc over the one slice, and a mip count of everything */
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC SrvDesc = {};
        D3D11_RENDER_TARGET_VIEW_DESC RtvDesc = {};
        ID3D11ShaderResourceView* Srv = nullptr;
        ID3D11RenderTargetView* Rtv = nullptr;

        hr = Device->CreateShaderResourceView(Texture, nullptr, &Srv);
        sprintf_s(Key, "%s legacy srv null desc", Planar.Name);
        NcDescribeSrv(Key, hr, Srv);
        if (Srv)
            Srv->Release();
        Srv = nullptr;

        hr = Device->CreateRenderTargetView(Texture, nullptr, &Rtv);
        sprintf_s(Key, "%s legacy rtv null desc", Planar.Name);
        NcDescribeRtv(Key, hr, Rtv);
        if (Rtv)
            Rtv->Release();
        Rtv = nullptr;

        SrvDesc.Format = Planar.Chroma;
        SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        SrvDesc.Texture2DArray.MipLevels = (UINT)-1;
        SrvDesc.Texture2DArray.ArraySize = 1;
        hr = Device->CreateShaderResourceView(Texture, &SrvDesc, &Srv);
        sprintf_s(Key, "%s legacy srv chroma array", Planar.Name);
        NcDescribeSrv(Key, hr, Srv);
        if (Srv)
            Srv->Release();

        RtvDesc.Format = Planar.Chroma;
        RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        RtvDesc.Texture2DArray.ArraySize = 1;
        hr = Device->CreateRenderTargetView(Texture, &RtvDesc, &Rtv);
        sprintf_s(Key, "%s legacy rtv chroma array", Planar.Name);
        NcDescribeRtv(Key, hr, Rtv);
        if (Rtv)
            Rtv->Release();
    }
}

/* Newer view descs name the plane, which has to agree with the format */
static
VOID
NcCheckPlaneSliceViews(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11Device3* Device3,
    _In_ ID3D11Texture2D* Texture,
    _In_ BOOLEAN WithUav)
{
    const struct
    {
        DXGI_FORMAT Format;
        UINT Plane;
        BOOLEAN Array;
    } Cases[] =
    {
        { Planar.Luma, 0, FALSE }, { Planar.Chroma, 1, FALSE }, { Planar.Chroma, 0, FALSE },
        { Planar.Luma, 1, FALSE }, { Planar.Luma, 2, FALSE }, { Planar.Chroma, 2, FALSE },
        { Planar.LumaUint, 0, FALSE }, { Planar.ChromaUint, 1, FALSE }, { DXGI_FORMAT_UNKNOWN, 0, FALSE },
        { DXGI_FORMAT_UNKNOWN, 1, FALSE }, { Planar.Format, 0, FALSE }, { Planar.Chroma, 1, TRUE },
        { Planar.Luma, 1, TRUE }, { DXGI_FORMAT_R32_UINT, 0, FALSE }, { DXGI_FORMAT_R32_UINT, 1, FALSE },
    };
    char Key[160];
    HRESULT hr;

    for (const auto& Case : Cases)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC1 SrvDesc = {};
        D3D11_RENDER_TARGET_VIEW_DESC1 RtvDesc = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC1 UavDesc = {};
        ID3D11ShaderResourceView1* Srv = nullptr;
        ID3D11RenderTargetView1* Rtv = nullptr;
        ID3D11UnorderedAccessView1* Uav = nullptr;
        const char* Shape = Case.Array ? " array" : "";

        SrvDesc.Format = Case.Format;
        RtvDesc.Format = Case.Format;
        UavDesc.Format = Case.Format;
        if (Case.Array)
        {
            SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            SrvDesc.Texture2DArray.MipLevels = 1;
            SrvDesc.Texture2DArray.ArraySize = 1;
            SrvDesc.Texture2DArray.PlaneSlice = Case.Plane;
            RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            RtvDesc.Texture2DArray.ArraySize = 1;
            RtvDesc.Texture2DArray.PlaneSlice = Case.Plane;
            UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            UavDesc.Texture2DArray.ArraySize = 1;
            UavDesc.Texture2DArray.PlaneSlice = Case.Plane;
        }
        else
        {
            SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            SrvDesc.Texture2D.MipLevels = 1;
            SrvDesc.Texture2D.PlaneSlice = Case.Plane;
            RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            RtvDesc.Texture2D.PlaneSlice = Case.Plane;
            UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
            UavDesc.Texture2D.PlaneSlice = Case.Plane;
        }

        hr = Device3->CreateShaderResourceView1(Texture, &SrvDesc, &Srv);
        sprintf_s(Key, "%s srv1 %s plane %u%s", Planar.Name, NcFormatName(Case.Format), Case.Plane, Shape);
        NcDescribeSrv(Key, hr, Srv);
        if (Srv)
            Srv->Release();

        hr = Device3->CreateRenderTargetView1(Texture, &RtvDesc, &Rtv);
        sprintf_s(Key, "%s rtv1 %s plane %u%s", Planar.Name, NcFormatName(Case.Format), Case.Plane, Shape);
        NcDescribeRtv(Key, hr, Rtv);
        if (Rtv)
            Rtv->Release();

        if (!WithUav)
            continue;

        hr = Device3->CreateUnorderedAccessView1(Texture, &UavDesc, &Uav);
        sprintf_s(Key, "%s uav1 %s plane %u%s", Planar.Name, NcFormatName(Case.Format), Case.Plane, Shape);
        NcDescribeUav(Key, hr, Uav);
        if (Uav)
            Uav->Release();
    }
}

static
HRESULT
NcCreateLegacyViews(
    _In_ ID3D11Device* Device,
    _In_ ID3D11Texture2D* Texture,
    _In_ const NcPlanar& Planar,
    _Out_ NcPlaneViews* Views)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC SrvDesc = {};
    D3D11_RENDER_TARGET_VIEW_DESC RtvDesc = {};
    HRESULT hr;

    ZeroMemory(Views, sizeof(*Views));
    SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    SrvDesc.Texture2D.MipLevels = 1;
    RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

    SrvDesc.Format = Planar.Luma;
    hr = Device->CreateShaderResourceView(Texture, &SrvDesc, &Views->LumaSrv);
    SrvDesc.Format = Planar.Chroma;
    if (SUCCEEDED(hr))
        hr = Device->CreateShaderResourceView(Texture, &SrvDesc, &Views->ChromaSrv);
    RtvDesc.Format = Planar.Luma;
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(Texture, &RtvDesc, &Views->LumaRtv);
    RtvDesc.Format = Planar.Chroma;
    if (SUCCEEDED(hr))
        hr = Device->CreateRenderTargetView(Texture, &RtvDesc, &Views->ChromaRtv);
    if (FAILED(hr))
        NcReleaseViews(Views);
    return hr;
}

static
HRESULT
NcCreatePlaneSliceViews(
    _In_ ID3D11Device3* Device3,
    _In_ ID3D11Texture2D* Texture,
    _In_ const NcPlanar& Planar,
    _Out_ NcPlaneViews* Views)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC1 SrvDesc = {};
    D3D11_RENDER_TARGET_VIEW_DESC1 RtvDesc = {};
    ID3D11ShaderResourceView1* Srv = nullptr;
    ID3D11RenderTargetView1* Rtv = nullptr;
    HRESULT hr;

    ZeroMemory(Views, sizeof(*Views));
    SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    SrvDesc.Texture2D.MipLevels = 1;
    RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

    SrvDesc.Format = Planar.Luma;
    hr = Device3->CreateShaderResourceView1(Texture, &SrvDesc, &Srv);
    Views->LumaSrv = Srv;
    SrvDesc.Format = Planar.Chroma;
    SrvDesc.Texture2D.PlaneSlice = 1;
    Srv = nullptr;
    if (SUCCEEDED(hr))
        hr = Device3->CreateShaderResourceView1(Texture, &SrvDesc, &Srv);
    Views->ChromaSrv = Srv;
    RtvDesc.Format = Planar.Luma;
    if (SUCCEEDED(hr))
        hr = Device3->CreateRenderTargetView1(Texture, &RtvDesc, &Rtv);
    Views->LumaRtv = Rtv;
    RtvDesc.Format = Planar.Chroma;
    RtvDesc.Texture2D.PlaneSlice = 1;
    Rtv = nullptr;
    if (SUCCEEDED(hr))
        hr = Device3->CreateRenderTargetView1(Texture, &RtvDesc, &Rtv);
    Views->ChromaRtv = Rtv;
    if (FAILED(hr))
        NcReleaseViews(Views);
    return hr;
}

/* Planes are separate subresources, so one plane can be read while the other is written */
static
VOID
NcCheckHazards(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11DeviceContext* Context,
    _In_ const NcPlaneViews& Views)
{
    ID3D11ShaderResourceView* Bound[2] = {};
    ID3D11ShaderResourceView* NoPlanes[2] = {};
    char Key[96];

    Context->PSSetShaderResources(0, 1, &Views.LumaSrv);
    Context->OMSetRenderTargets(1, &Views.ChromaRtv, nullptr);
    Context->PSSetShaderResources(1, 1, &Views.ChromaSrv);
    Context->PSGetShaderResources(0, 2, Bound);
    sprintf_s(Key, "%s hazard chroma target", Planar.Name);
    NcReport(Key, "luma srv %s chroma srv %s", Bound[0] ? "bound" : "null", Bound[1] ? "bound" : "null");
    for (ID3D11ShaderResourceView*& View : Bound)
    {
        if (View)
            View->Release();
        View = nullptr;
    }

    Context->OMSetRenderTargets(1, &Views.LumaRtv, nullptr);
    Context->PSSetShaderResources(1, 1, &Views.ChromaSrv);
    Context->PSGetShaderResources(0, 2, Bound);
    sprintf_s(Key, "%s hazard luma target", Planar.Name);
    NcReport(Key, "luma srv %s chroma srv %s", Bound[0] ? "bound" : "null", Bound[1] ? "bound" : "null");
    for (ID3D11ShaderResourceView*& View : Bound)
    {
        if (View)
            View->Release();
    }

    Context->OMSetRenderTargets(0, nullptr, nullptr);
    Context->PSSetShaderResources(0, 2, NoPlanes);
}

/* Compute writes through typed plane UAVs, when the texture can have them */
static
VOID
NcCheckUavWrites(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11Device* Device,
    _In_opt_ ID3D11Device3* Device3,
    _In_ ID3D11DeviceContext* Context,
    _In_ ID3D11Texture2D* Texture,
    _In_ const NcShaders& Shaders,
    _In_ BOOLEAN UsePlaneSlice)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC1 Desc1 = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};
    ID3D11UnorderedAccessView* Uavs[2] = {};
    ID3D11UnorderedAccessView* NoUavs[2] = {};
    ID3D11UnorderedAccessView1* Uav1 = nullptr;
    char Key[96];
    HRESULT hr;

    sprintf_s(Key, "%s uav %s write", Planar.Name, UsePlaneSlice ? "plane slice" : "legacy");
    if (UsePlaneSlice)
    {
        if (Device3 == nullptr)
            return;
        Desc1.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        Desc1.Format = Planar.Luma;
        hr = Device3->CreateUnorderedAccessView1(Texture, &Desc1, &Uav1);
        Uavs[0] = Uav1;
        Uav1 = nullptr;
        Desc1.Format = Planar.Chroma;
        Desc1.Texture2D.PlaneSlice = 1;
        if (SUCCEEDED(hr))
            hr = Device3->CreateUnorderedAccessView1(Texture, &Desc1, &Uav1);
        Uavs[1] = Uav1;
    }
    else
    {
        Desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        Desc.Format = Planar.Luma;
        hr = Device->CreateUnorderedAccessView(Texture, &Desc, &Uavs[0]);
        Desc.Format = Planar.Chroma;
        if (SUCCEEDED(hr))
            hr = Device->CreateUnorderedAccessView(Texture, &Desc, &Uavs[1]);
    }

    if (FAILED(hr))
    {
        NcReport(Key, "views 0x%08lX", hr);
    }
    else
    {
        NcSetFill(Context, Shaders, NcUnorm(Planar, Planar.Compute[0]), NcUnorm(Planar, Planar.Compute[1]),
                  NcUnorm(Planar, Planar.Compute[2]));
        Context->CSSetShader(Shaders.FillCompute, nullptr, 0);
        Context->CSSetConstantBuffers(0, 1, &Shaders.Constants);
        Context->CSSetUnorderedAccessViews(0, 2, Uavs, nullptr);
        Context->Dispatch(NC_SIZE / 8, NC_SIZE / 8, 1);
        Context->CSSetUnorderedAccessViews(0, 2, NoUavs, nullptr);
        NcVerifyPlanes(Key, Device, Context, Texture, Planar, Planar.Compute);
    }

    for (ID3D11UnorderedAccessView* Uav : Uavs)
    {
        if (Uav)
            Uav->Release();
    }
}

/* Shared NVENC textures: clear both planes through legacy views, holding the keyed mutex if there is one */
static
VOID
NcCheckShared(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11Device* Device,
    _In_ ID3D11DeviceContext* Context,
    _In_ UINT MiscFlags,
    _In_z_ PCSTR Name)
{
    float Luma[4] = { NcUnorm(Planar, Planar.Clear[0]), 0.0f, 0.0f, 1.0f };
    float Chroma[4] = { NcUnorm(Planar, Planar.Clear[1]), NcUnorm(Planar, Planar.Clear[2]), 0.0f, 1.0f };
    ID3D11Texture2D* Texture = nullptr;
    IDXGIKeyedMutex* Mutex = nullptr;
    NcPlaneViews Views;
    char Key[96];
    HRESULT hr;

    sprintf_s(Key, "%s %s", Planar.Name, Name);
    hr = NcCreatePlanar(Device, Planar, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, MiscFlags, &Texture);
    if (FAILED(hr))
    {
        NcReport(Key, "texture 0x%08lX", hr);
        return;
    }

    hr = NcCreateLegacyViews(Device, Texture, Planar, &Views);
    if (FAILED(hr))
    {
        NcReport(Key, "views 0x%08lX", hr);
        Texture->Release();
        return;
    }

    if (SUCCEEDED(Texture->QueryInterface(IID_PPV_ARGS(&Mutex))))
        Mutex->AcquireSync(0, INFINITE);
    Context->ClearRenderTargetView(Views.LumaRtv, Luma);
    Context->ClearRenderTargetView(Views.ChromaRtv, Chroma);
    NcVerifyPlanes(Key, Device, Context, Texture, Planar, Planar.Clear);
    if (Mutex)
    {
        Mutex->ReleaseSync(0);
        Mutex->Release();
    }

    NcReleaseViews(&Views);
    Texture->Release();
}

static
VOID
NcCheckPlanar(
    _In_ const NcPlanar& Planar,
    _In_ ID3D11Device* Device,
    _In_opt_ ID3D11Device3* Device3,
    _In_ ID3D11DeviceContext* Context,
    _In_ const NcShaders& Shaders)
{
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 Support2 = {};
    ID3D11Texture2D* Texture = nullptr;
    ID3D11Texture2D* UavTexture = nullptr;
    NcPlaneViews Views;
    UINT Support = 0;
    char Key[96];
    HRESULT hr;

    hr = Device->CheckFormatSupport(Planar.Format, &Support);
    sprintf_s(Key, "%s format support", Planar.Name);
    NcReport(Key, "0x%08lX bits %08X", hr, Support);
    Support2.InFormat = Planar.Format;
    hr = Device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &Support2, sizeof(Support2));
    sprintf_s(Key, "%s format support2", Planar.Name);
    NcReport(Key, "0x%08lX bits %08X", hr, Support2.OutFormatSupport2);

    hr = NcCreatePlanar(Device, Planar, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, &Texture);
    sprintf_s(Key, "%s texture", Planar.Name);
    NcReport(Key, "0x%08lX", hr);
    if (FAILED(hr))
        return;

    hr = NcCreatePlanar(Device, Planar,
                        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0,
                        &UavTexture);
    sprintf_s(Key, "%s uav texture", Planar.Name);
    NcReport(Key, "0x%08lX", hr);

    NcCheckLegacyViews(Planar, Device, Texture, FALSE);
    if (Device3)
        NcCheckPlaneSliceViews(Planar, Device3, Texture, FALSE);
    if (UavTexture)
    {
        NcCheckLegacyViews(Planar, Device, UavTexture, TRUE);
        if (Device3)
            NcCheckPlaneSliceViews(Planar, Device3, UavTexture, TRUE);
    }

    hr = NcCreateLegacyViews(Device, Texture, Planar, &Views);
    sprintf_s(Key, "%s legacy views", Planar.Name);
    NcReport(Key, "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        sprintf_s(Key, "%s legacy", Planar.Name);
        NcRunPlanes(Key, Device, Context, Texture, Planar, Views, Shaders);
        NcCheckHazards(Planar, Context, Views);
        NcReleaseViews(&Views);
    }

    if (Device3)
    {
        hr = NcCreatePlaneSliceViews(Device3, Texture, Planar, &Views);
        sprintf_s(Key, "%s plane slice views", Planar.Name);
        NcReport(Key, "0x%08lX", hr);
        if (SUCCEEDED(hr))
        {
            sprintf_s(Key, "%s plane slice", Planar.Name);
            NcRunPlanes(Key, Device, Context, Texture, Planar, Views, Shaders);
            NcReleaseViews(&Views);
        }
    }

    if (UavTexture)
    {
        NcCheckUavWrites(Planar, Device, Device3, Context, UavTexture, Shaders, FALSE);
        NcCheckUavWrites(Planar, Device, Device3, Context, UavTexture, Shaders, TRUE);
        UavTexture->Release();
    }

    NcCheckShared(Planar, Device, Context, D3D11_RESOURCE_MISC_SHARED, "shared");
    NcCheckShared(Planar, Device, Context, D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, "shared keyed mutex");
    NcCheckShared(Planar, Device, Context, D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX | D3D11_RESOURCE_MISC_SHARED_NTHANDLE,
                  "shared nt keyed mutex");
    Texture->Release();
}

/* Textures that are not planar only have plane 0 */
static
VOID
NcCheckPlainPlaneSlice(
    _In_ ID3D11Device* Device,
    _In_ ID3D11Device3* Device3)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    ID3D11Texture2D* Texture = nullptr;
    char Key[96];
    HRESULT hr;
    UINT Plane;

    Desc.Width = NC_SIZE;
    Desc.Height = NC_SIZE;
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    hr = Device->CreateTexture2D(&Desc, nullptr, &Texture);
    NcReport("RGBA texture", "0x%08lX", hr);
    if (FAILED(hr))
        return;

    for (Plane = 0; Plane < 2; Plane++)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC1 SrvDesc = {};
        D3D11_RENDER_TARGET_VIEW_DESC1 RtvDesc = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC1 UavDesc = {};
        ID3D11ShaderResourceView1* Srv = nullptr;
        ID3D11RenderTargetView1* Rtv = nullptr;
        ID3D11UnorderedAccessView1* Uav = nullptr;

        SrvDesc.Format = Desc.Format;
        SrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        SrvDesc.Texture2D.MipLevels = 1;
        SrvDesc.Texture2D.PlaneSlice = Plane;
        hr = Device3->CreateShaderResourceView1(Texture, &SrvDesc, &Srv);
        sprintf_s(Key, "RGBA srv1 plane %u", Plane);
        NcDescribeSrv(Key, hr, Srv);
        if (Srv)
            Srv->Release();

        RtvDesc.Format = Desc.Format;
        RtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        RtvDesc.Texture2D.PlaneSlice = Plane;
        hr = Device3->CreateRenderTargetView1(Texture, &RtvDesc, &Rtv);
        sprintf_s(Key, "RGBA rtv1 plane %u", Plane);
        NcDescribeRtv(Key, hr, Rtv);
        if (Rtv)
            Rtv->Release();

        UavDesc.Format = Desc.Format;
        UavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        UavDesc.Texture2D.PlaneSlice = Plane;
        hr = Device3->CreateUnorderedAccessView1(Texture, &UavDesc, &Uav);
        sprintf_s(Key, "RGBA uav1 plane %u", Plane);
        NcDescribeUav(Key, hr, Uav);
        if (Uav)
            Uav->Release();
    }

    Texture->Release();
}

static
HRESULT
NcCreateShaders(
    _In_ ID3D11Device* Device,
    _Out_ NcShaders* Shaders)
{
    D3D11_BUFFER_DESC Desc = {};
    HRESULT hr;

    ZeroMemory(Shaders, sizeof(*Shaders));
    hr = Device->CreateVertexShader(g_CoverVS, sizeof(g_CoverVS), nullptr, &Shaders->Cover);
    if (SUCCEEDED(hr))
        hr = Device->CreatePixelShader(g_FillPS, sizeof(g_FillPS), nullptr, &Shaders->Fill);
    if (SUCCEEDED(hr))
        hr = Device->CreatePixelShader(g_ReadPS, sizeof(g_ReadPS), nullptr, &Shaders->Read);
    if (SUCCEEDED(hr))
        hr = Device->CreateComputeShader(g_FillCS, sizeof(g_FillCS), nullptr, &Shaders->FillCompute);

    Desc.ByteWidth = 16;
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (SUCCEEDED(hr))
        hr = Device->CreateBuffer(&Desc, nullptr, &Shaders->Constants);
    return hr;
}

static
VOID
NcReleaseShaders(
    _Inout_ NcShaders* Shaders)
{
    if (Shaders->Cover)
        Shaders->Cover->Release();
    if (Shaders->Fill)
        Shaders->Fill->Release();
    if (Shaders->Read)
        Shaders->Read->Release();
    if (Shaders->FillCompute)
        Shaders->FillCompute->Release();
    if (Shaders->Constants)
        Shaders->Constants->Release();
    ZeroMemory(Shaders, sizeof(*Shaders));
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t** argv)
{
    D3D_FEATURE_LEVEL Levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                   D3D_FEATURE_LEVEL_10_0 };
    D3D11_FEATURE_DATA_D3D11_OPTIONS4 Options4 = {};
    PCWSTR Runtime = L"system";
    std::wstring Folder;
    WCHAR Module[MAX_PATH];
    HMODULE D3D11;
    PFN_D3D11_CREATE_DEVICE CreateDevice;
    ID3D11Device* Device = nullptr;
    ID3D11Device3* Device3 = nullptr;
    ID3D11DeviceContext* Context = nullptr;
    D3D_FEATURE_LEVEL Level = {};
    NcShaders Shaders;
    HRESULT hr;
    int Index;

    setvbuf(stdout, nullptr, _IONBF, 0);
    for (Index = 1; Index + 1 < argc; Index++)
    {
        if (_wcsicmp(argv[Index], L"-runtime") == 0)
            Runtime = argv[Index + 1];
    }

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
    NcReport("device", "0x%08lX level %X", hr, Level);
    if (FAILED(hr))
        return 1;

    hr = Device->QueryInterface(IID_PPV_ARGS(&Device3));
    NcReport("device3", "0x%08lX", hr);

    hr = Device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS4, &Options4, sizeof(Options4));
    NcReport("options4", "0x%08lX extended nv12 shared %d", hr, Options4.ExtendedNV12SharedTextureSupported);

    if (Device3)
        NcCheckPlainPlaneSlice(Device, Device3);

    hr = NcCreateShaders(Device, &Shaders);
    NcReport("shaders", "0x%08lX", hr);
    if (SUCCEEDED(hr))
    {
        for (const NcPlanar& Planar : NcFormats)
            NcCheckPlanar(Planar, Device, Device3, Context, Shaders);
    }

    NcReleaseShaders(&Shaders);
    if (Device3)
        Device3->Release();
    Context->Release();
    Device->Release();
    return 0;
}
