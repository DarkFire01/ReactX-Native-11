/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 12 runs on WARP for shader model 5.1, which the Direct3D 11 runtime does not take
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 *
 * Included by main.cpp. Each shader gets a root signature made from its own reflection, one descriptor
 * table per binding, and resources seeded by binding name so both runs read the same data.
 */

#define HK12_UNBOUNDED_ELEMENTS 8
#define HK12_TEXTURE_SIZE 16
#define HK12_HEAP_DESCRIPTORS 1024
#define HK12_SAMPLER_DESCRIPTORS 256

/* One reflected binding and the resources made for its elements */
typedef struct _HK12_BINDING
{
    D3D12_SHADER_INPUT_BIND_DESC Bind;
    std::string Name;
    D3D12_DESCRIPTOR_RANGE_TYPE RangeType;
    UINT Elements;
    BOOL Unbounded;
    UINT First;
    HK_SHAPE Shape;
    D3D12_RESOURCE_DIMENSION Dimension;
    UINT Width;
    UINT Height;
    UINT Slices;
    std::vector<ComPtr<ID3D12Resource>> Objects;
} HK12_BINDING;

static ComPtr<ID3D12Device> Hk12Device;
static ComPtr<ID3D12CommandQueue> Hk12Queue;
static ComPtr<ID3D12CommandAllocator> Hk12Allocator;
static ComPtr<ID3D12GraphicsCommandList> Hk12List;
static ComPtr<ID3D12Fence> Hk12Fence;
static UINT64 Hk12FenceValue;
static HANDLE Hk12Event;
static BOOL Hk12Tried;
static std::string Hk12StartFailure;
/* Upload buffers have to live until the copies that read them ran */
static std::vector<ComPtr<ID3D12Resource>> Hk12Keep;
static PFN_D3D12_SERIALIZE_ROOT_SIGNATURE Hk12Serialize;

typedef HRESULT (WINAPI* PFN_HK12_CREATE_FACTORY)(REFIID, void**);

static BOOL
Hk12Start(
    _Out_ std::string* Failure)
{
    HMODULE Dxgi;
    HMODULE Runtime;
    PFN_HK12_CREATE_FACTORY CreateFactory;
    PFN_D3D12_CREATE_DEVICE CreateDevice;
    ComPtr<IDXGIFactory4> Factory;
    ComPtr<IDXGIAdapter> Adapter;
    D3D12_COMMAND_QUEUE_DESC QueueDesc = {};
    HRESULT hr;

    if (Hk12Tried)
    {
        *Failure = Hk12StartFailure;
        return Hk12Device != nullptr;
    }
    Hk12Tried = TRUE;

    Dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Runtime = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    CreateFactory = Dxgi ? reinterpret_cast<PFN_HK12_CREATE_FACTORY>(GetProcAddress(Dxgi, "CreateDXGIFactory1")) : nullptr;
    CreateDevice = Runtime ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(Runtime, "D3D12CreateDevice")) : nullptr;
    Hk12Serialize = Runtime ? reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(GetProcAddress(Runtime, "D3D12SerializeRootSignature"))
                            : nullptr;
    if (CreateFactory == nullptr || CreateDevice == nullptr || Hk12Serialize == nullptr)
    {
        Hk12StartFailure = "no Direct3D 12 runtime";
        *Failure = Hk12StartFailure;
        return FALSE;
    }

    hr = CreateFactory(IID_PPV_ARGS(&Factory));
    if (SUCCEEDED(hr))
        hr = Factory->EnumWarpAdapter(IID_PPV_ARGS(&Adapter));
    if (SUCCEEDED(hr))
        hr = CreateDevice(Adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&Hk12Device));
    QueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateCommandQueue(&QueueDesc, IID_PPV_ARGS(&Hk12Queue));
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&Hk12Allocator));
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, Hk12Allocator.Get(), nullptr, IID_PPV_ARGS(&Hk12List));
    if (SUCCEEDED(hr))
        hr = Hk12List->Close();
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&Hk12Fence));
    if (SUCCEEDED(hr))
    {
        Hk12Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (Hk12Event == nullptr)
            hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(hr))
    {
        Hk12Device.Reset();
        Hk12StartFailure = "Direct3D 12 WARP device not created, " + HkHr(hr);
        *Failure = Hk12StartFailure;
        return FALSE;
    }
    return TRUE;
}

static HRESULT
Hk12Begin(VOID)
{
    HRESULT hr = Hk12Allocator->Reset();

    if (SUCCEEDED(hr))
        hr = Hk12List->Reset(Hk12Allocator.Get(), nullptr);
    return hr;
}

/* Runs what was recorded and waits for it */
static HRESULT
Hk12Finish(VOID)
{
    ID3D12CommandList* Lists[] = { Hk12List.Get() };
    HRESULT hr = Hk12List->Close();

    if (FAILED(hr))
        return hr;
    Hk12Queue->ExecuteCommandLists(1, Lists);
    hr = Hk12Queue->Signal(Hk12Fence.Get(), ++Hk12FenceValue);
    if (SUCCEEDED(hr) && Hk12Fence->GetCompletedValue() < Hk12FenceValue)
    {
        hr = Hk12Fence->SetEventOnCompletion(Hk12FenceValue, Hk12Event);
        if (SUCCEEDED(hr))
            WaitForSingleObject(Hk12Event, INFINITE);
    }
    Hk12Keep.clear();
    if (SUCCEEDED(hr))
        hr = Hk12Device->GetDeviceRemovedReason();
    return hr;
}

static VOID
Hk12Barrier(
    _In_ ID3D12Resource* Resource,
    _In_ D3D12_RESOURCE_STATES Before,
    _In_ D3D12_RESOURCE_STATES After)
{
    D3D12_RESOURCE_BARRIER Barrier = {};

    if (Before == After)
        return;
    Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    Barrier.Transition.pResource = Resource;
    Barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    Barrier.Transition.StateBefore = Before;
    Barrier.Transition.StateAfter = After;
    Hk12List->ResourceBarrier(1, &Barrier);
}

static HRESULT
Hk12Buffer(
    _In_ UINT64 Size,
    _In_ D3D12_HEAP_TYPE Heap,
    _In_ D3D12_RESOURCE_FLAGS Flags,
    _In_ D3D12_RESOURCE_STATES State,
    _Out_ ComPtr<ID3D12Resource>* Buffer)
{
    D3D12_HEAP_PROPERTIES Properties = {};
    D3D12_RESOURCE_DESC Desc = {};

    Properties.Type = Heap;
    Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    Desc.Width = std::max<UINT64>(Size, 256);
    Desc.Height = 1;
    Desc.DepthOrArraySize = 1;
    Desc.MipLevels = 1;
    Desc.SampleDesc.Count = 1;
    Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Desc.Flags = Flags;
    return Hk12Device->CreateCommittedResource(&Properties, D3D12_HEAP_FLAG_NONE, &Desc, State, nullptr,
                                               IID_PPV_ARGS(Buffer->ReleaseAndGetAddressOf()));
}

/* Copies Data into a resource in the copy destination state through an upload buffer */
static HRESULT
Hk12Upload(
    _In_ ID3D12Resource* Resource,
    _In_ const std::vector<std::vector<BYTE>>& Subresources,
    _In_ UINT TexelBytes)
{
    D3D12_RESOURCE_DESC Desc = Resource->GetDesc();
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> Layouts(Subresources.size());
    std::vector<UINT> Rows(Subresources.size());
    std::vector<UINT64> RowBytes(Subresources.size());
    ComPtr<ID3D12Resource> Upload;
    UINT64 Total = 0;
    BYTE* Mapped = nullptr;
    HRESULT hr;

    if (Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    {
        hr = Hk12Buffer(Subresources[0].size(), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                        D3D12_RESOURCE_STATE_GENERIC_READ, &Upload);
        if (FAILED(hr))
            return hr;
        hr = Upload->Map(0, nullptr, reinterpret_cast<void**>(&Mapped));
        if (FAILED(hr))
            return hr;
        memcpy(Mapped, Subresources[0].data(), Subresources[0].size());
        Upload->Unmap(0, nullptr);
        Hk12List->CopyBufferRegion(Resource, 0, Upload.Get(), 0, Subresources[0].size());
        Hk12Keep.push_back(Upload);
        return S_OK;
    }

    Hk12Device->GetCopyableFootprints(&Desc, 0, (UINT)Subresources.size(), 0, Layouts.data(), Rows.data(), RowBytes.data(), &Total);
    hr = Hk12Buffer(Total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, &Upload);
    if (FAILED(hr))
        return hr;
    hr = Upload->Map(0, nullptr, reinterpret_cast<void**>(&Mapped));
    if (FAILED(hr))
        return hr;
    for (UINT Index = 0; Index < Subresources.size(); Index++)
    {
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& Layout = Layouts[Index];
        UINT SourceRow = Layout.Footprint.Width * TexelBytes;

        for (UINT Z = 0; Z < Layout.Footprint.Depth; Z++)
        {
            for (UINT Row = 0; Row < Rows[Index]; Row++)
            {
                size_t From = (static_cast<size_t>(Z) * Rows[Index] + Row) * SourceRow;

                if (From + SourceRow <= Subresources[Index].size())
                {
                    memcpy(Mapped + Layout.Offset + (static_cast<size_t>(Z) * Rows[Index] + Row) * Layout.Footprint.RowPitch,
                           Subresources[Index].data() + From, SourceRow);
                }
            }
        }
    }
    Upload->Unmap(0, nullptr);

    for (UINT Index = 0; Index < Subresources.size(); Index++)
    {
        D3D12_TEXTURE_COPY_LOCATION To = {};
        D3D12_TEXTURE_COPY_LOCATION From = {};

        To.pResource = Resource;
        To.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        To.SubresourceIndex = Index;
        From.pResource = Upload.Get();
        From.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        From.PlacedFootprint = Layouts[Index];
        Hk12List->CopyTextureRegion(&To, 0, 0, 0, &From, nullptr);
    }
    Hk12Keep.push_back(Upload);
    return S_OK;
}

/* Reads every subresource of a resource in the copy source state into words */
static BOOL
Hk12Read(
    _In_ ID3D12Resource* Resource,
    _In_ UINT Channels,
    _In_ UINT ChannelBytes,
    _Inout_ HK_OUTPUT* Output)
{
    D3D12_RESOURCE_DESC Desc = Resource->GetDesc();
    UINT Count = Desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1 : Desc.DepthOrArraySize;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> Layouts(Count);
    std::vector<UINT> Rows(Count);
    std::vector<UINT64> RowBytes(Count);
    ComPtr<ID3D12Resource> Readback;
    UINT64 Total = 0;
    const BYTE* Mapped = nullptr;

    if (Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    {
        Count = 1;
        Total = Desc.Width;
    }
    else
    {
        Hk12Device->GetCopyableFootprints(&Desc, 0, Count, 0, Layouts.data(), Rows.data(), RowBytes.data(), &Total);
    }
    if (FAILED(Hk12Buffer(Total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, &Readback)))
        return FALSE;
    if (FAILED(Hk12Begin()))
        return FALSE;
    if (Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    {
        Hk12List->CopyBufferRegion(Readback.Get(), 0, Resource, 0, Desc.Width);
    }
    else
    {
        for (UINT Index = 0; Index < Count; Index++)
        {
            D3D12_TEXTURE_COPY_LOCATION To = {};
            D3D12_TEXTURE_COPY_LOCATION From = {};

            To.pResource = Readback.Get();
            To.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            To.PlacedFootprint = Layouts[Index];
            From.pResource = Resource;
            From.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            From.SubresourceIndex = Index;
            Hk12List->CopyTextureRegion(&To, 0, 0, 0, &From, nullptr);
        }
    }
    if (FAILED(Hk12Finish()))
        return FALSE;
    if (FAILED(Readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<BYTE**>(&Mapped)))))
        return FALSE;

    Output->Words.clear();
    Output->ElementWords = Channels;
    if (Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    {
        HkStoreWords(Mapped, static_cast<UINT>(Desc.Width / ChannelBytes), ChannelBytes, &Output->Words);
        Output->Width = static_cast<UINT>(Output->Words.size() / std::max(Channels, 1u));
        Output->Height = 1;
    }
    else
    {
        Output->Width = static_cast<UINT>(Desc.Width);
        Output->Height = Desc.Height;
        for (UINT Index = 0; Index < Count; Index++)
        {
            for (UINT Z = 0; Z < Layouts[Index].Footprint.Depth; Z++)
            {
                for (UINT Row = 0; Row < Rows[Index]; Row++)
                {
                    const BYTE* Line = Mapped + Layouts[Index].Offset +
                                       (static_cast<size_t>(Z) * Rows[Index] + Row) * Layouts[Index].Footprint.RowPitch;

                    HkStoreWords(Line, Layouts[Index].Footprint.Width * Channels, ChannelBytes, &Output->Words);
                }
            }
        }
    }
    Readback->Unmap(0, nullptr);
    return TRUE;
}

static UINT
Hk12Seed(
    _In_ const std::string& Name)
{
    UINT Hash = 0;

    for (char Letter : Name)
        Hash = Hash * 31 + static_cast<BYTE>(Letter);
    return Hash % 97;
}

static BOOL
Hk12IsUav(
    _In_ D3D_SHADER_INPUT_TYPE Type)
{
    return HkIsUav(Type);
}

/* The state a binding's resources stay in while shaders run */
static D3D12_RESOURCE_STATES
Hk12State(
    _In_ const HK12_BINDING* Binding)
{
    if (Binding->RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV)
        return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (Binding->RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV)
        return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
}

/* Constant or texture buffer contents from the variables reflection lists */
static BOOL
Hk12ConstantBytes(
    _In_ ID3D11ShaderReflection* Reflection,
    _In_ const std::string& Name,
    _In_ UINT Seed,
    _Out_ std::vector<BYTE>* Bytes)
{
    ID3D11ShaderReflectionConstantBuffer* Constants = Reflection->GetConstantBufferByName(Name.c_str());
    D3D11_SHADER_BUFFER_DESC Desc;
    std::vector<HK_SCALAR> Scalars;

    if (Constants == nullptr || FAILED(Constants->GetDesc(&Desc)) || Desc.Size == 0)
    {
        Constants = Reflection->GetConstantBufferByName(("$$" + Name).c_str());
        if (Constants == nullptr || FAILED(Constants->GetDesc(&Desc)) || Desc.Size == 0)
            return FALSE;
    }
    Bytes->assign((Desc.Size + 255) & ~255u, 0);
    for (UINT Variable = 0; Variable < Desc.Variables; Variable++)
    {
        ID3D11ShaderReflectionVariable* Var = Constants->GetVariableByIndex(Variable);
        D3D11_SHADER_VARIABLE_DESC VarDesc;

        if (Var == nullptr || FAILED(Var->GetDesc(&VarDesc)))
            continue;
        Scalars.clear();
        HkWalkType(Var->GetType(), VarDesc.StartOffset, FALSE, &Scalars);
        for (UINT Index = 0; Index < Scalars.size(); Index++)
            HkWriteScalar(*Bytes, &Scalars[Index], Seed + Variable, Index);
    }
    return TRUE;
}

/* Makes the resources of one binding element and writes its view or sampler */
static BOOL
Hk12CreateElement(
    _In_ ID3D11ShaderReflection* Reflection,
    _Inout_ HK12_BINDING* Binding,
    _In_ UINT Element,
    _In_ D3D12_CPU_DESCRIPTOR_HANDLE Slot,
    _Out_ std::string* Failure)
{
    const D3D12_SHADER_INPUT_BIND_DESC& Bind = Binding->Bind;
    UINT Seed = Hk12Seed(Binding->Name) + Element * 13;
    BOOL Unordered = Hk12IsUav(Bind.Type);
    D3D12_RESOURCE_FLAGS Flags = Unordered ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    D3D12_SHADER_RESOURCE_VIEW_DESC ViewDesc = {};
    D3D12_UNORDERED_ACCESS_VIEW_DESC UavDesc = {};
    std::vector<std::vector<BYTE>> Data(1);
    ComPtr<ID3D12Resource> Resource;
    D3D12_RESOURCE_DESC Desc = {};
    D3D12_HEAP_PROPERTIES Heap = {};
    UINT TexelBytes = 4;
    HRESULT hr;

    ViewDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    Heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    if (Bind.Type == D3D_SIT_SAMPLER)
    {
        D3D12_SAMPLER_DESC Sampler = {};

        Sampler.Filter = (Bind.uFlags & D3D_SIF_COMPARISON_SAMPLER) ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT
                                                                     : D3D12_FILTER_MIN_MAG_MIP_POINT;
        Sampler.AddressU = Sampler.AddressV = Sampler.AddressW =
            (Element % 2) ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        Sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        Sampler.MaxLOD = D3D12_FLOAT32_MAX;
        Sampler.MaxAnisotropy = 1;
        Hk12Device->CreateSampler(&Sampler, Slot);
        return TRUE;
    }

    if (Bind.Type == D3D_SIT_CBUFFER)
    {
        D3D12_CONSTANT_BUFFER_VIEW_DESC Constant = {};

        if (!Hk12ConstantBytes(Reflection, Binding->Name, Seed, &Data[0]))
        {
            *Failure = "no constant buffer description for " + Binding->Name;
            return FALSE;
        }
        hr = Hk12Buffer(Data[0].size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, &Resource);
        if (FAILED(hr) || FAILED(Hk12Upload(Resource.Get(), Data, 1)))
        {
            *Failure = "constant buffer " + Binding->Name + " not created";
            return FALSE;
        }
        Constant.BufferLocation = Resource->GetGPUVirtualAddress();
        Constant.SizeInBytes = static_cast<UINT>(Data[0].size());
        Hk12Device->CreateConstantBufferView(&Constant, Slot);
        Binding->Objects.push_back(Resource);
        return TRUE;
    }

    if (Bind.Type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER || Bind.Type == D3D_SIT_UAV_APPEND_STRUCTURED ||
        Bind.Type == D3D_SIT_UAV_CONSUME_STRUCTURED)
    {
        *Failure = "UAV counters are not driven on Direct3D 12";
        return FALSE;
    }

    Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    Desc.Height = 1;
    Desc.DepthOrArraySize = 1;
    Desc.MipLevels = 1;
    Desc.SampleDesc.Count = 1;
    Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Desc.Flags = Flags;

    if (Bind.Type == D3D_SIT_TBUFFER)
    {
        if (!Hk12ConstantBytes(Reflection, Binding->Name, Seed, &Data[0]))
        {
            *Failure = "no tbuffer description for " + Binding->Name;
            return FALSE;
        }
        HkPickFormat(D3D_RETURN_TYPE_UINT, 4, &Binding->Shape);
        Desc.Width = Data[0].size();
        ViewDesc.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        ViewDesc.Buffer.NumElements = static_cast<UINT>(Data[0].size() / 16);
    }
    else if (Bind.Type == D3D_SIT_STRUCTURED || Bind.Type == D3D_SIT_UAV_RWSTRUCTURED)
    {
        std::vector<HK_SCALAR> Scalars;
        UINT Stride = std::max(Bind.NumSamples, 4u);

        HkElementKinds(Reflection, Binding->Name, Stride, &Scalars, &Binding->Shape.Kinds);
        Binding->Shape.Channels = Stride / 4;
        Binding->Shape.ChannelBytes = 4;
        Binding->Shape.Kind = HkRaw;
        Data[0].assign(static_cast<size_t>(Stride) * HK_BUFFER_ELEMENTS, 0);
        if (!Unordered)
            HkFillElements(Data[0], Stride, HK_BUFFER_ELEMENTS, Scalars, Seed);
        Desc.Width = Data[0].size();
        ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        ViewDesc.Buffer.NumElements = HK_BUFFER_ELEMENTS;
        ViewDesc.Buffer.StructureByteStride = Stride;
        UavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        UavDesc.Buffer.NumElements = HK_BUFFER_ELEMENTS;
        UavDesc.Buffer.StructureByteStride = Stride;
    }
    else if (Bind.Type == D3D_SIT_BYTEADDRESS || Bind.Type == D3D_SIT_UAV_RWBYTEADDRESS)
    {
        Binding->Shape.Channels = 1;
        Binding->Shape.ChannelBytes = 4;
        Binding->Shape.Kind = HkUint;
        Binding->Shape.Kinds.assign(1, static_cast<BYTE>(HkUint));
        Data[0].assign(HK_RAW_BYTES, 0);
        for (UINT Word = 0; !Unordered && Word < HK_RAW_BYTES / 4; Word++)
        {
            UINT Value = (Word * 3 + Seed) % 16;

            memcpy(&Data[0][Word * 4], &Value, sizeof(Value));
        }
        Desc.Width = HK_RAW_BYTES;
        ViewDesc.Format = UavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
        ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        ViewDesc.Buffer.NumElements = HK_RAW_BYTES / 4;
        ViewDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        UavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        UavDesc.Buffer.NumElements = HK_RAW_BYTES / 4;
        UavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
    }
    else
    {
        UINT Components = ((Bind.uFlags & D3D_SIF_TEXTURE_COMPONENTS) >> 2) + 1;
        UINT Width = HK12_TEXTURE_SIZE;
        UINT Height = 1;
        UINT Depth = 1;
        UINT Slices = 1;

        HkPickFormat(Bind.ReturnType, Components, &Binding->Shape);
        TexelBytes = Binding->Shape.Channels * Binding->Shape.ChannelBytes;
        ViewDesc.Format = UavDesc.Format = Binding->Shape.Format;
        switch (Bind.Dimension)
        {
            case D3D_SRV_DIMENSION_BUFFER:
                Width = HK_BUFFER_ELEMENTS;
                ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                ViewDesc.Buffer.NumElements = Width;
                UavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                UavDesc.Buffer.NumElements = Width;
                break;
            case D3D_SRV_DIMENSION_TEXTURE1D:
            case D3D_SRV_DIMENSION_TEXTURE1DARRAY:
                Desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
                Slices = Bind.Dimension == D3D_SRV_DIMENSION_TEXTURE1DARRAY ? 4 : 1;
                ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1DARRAY;
                ViewDesc.Texture1DArray.MipLevels = 1;
                ViewDesc.Texture1DArray.ArraySize = Slices;
                UavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1DARRAY;
                UavDesc.Texture1DArray.ArraySize = Slices;
                break;
            case D3D_SRV_DIMENSION_TEXTURE2D:
            case D3D_SRV_DIMENSION_TEXTURE2DARRAY:
                Desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                Height = HK12_TEXTURE_SIZE;
                Slices = Bind.Dimension == D3D_SRV_DIMENSION_TEXTURE2DARRAY ? 4 : 1;
                ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                ViewDesc.Texture2DArray.MipLevels = 1;
                ViewDesc.Texture2DArray.ArraySize = Slices;
                UavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                UavDesc.Texture2DArray.ArraySize = Slices;
                break;
            case D3D_SRV_DIMENSION_TEXTURECUBE:
            case D3D_SRV_DIMENSION_TEXTURECUBEARRAY:
                Desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                Height = Width;
                Slices = Bind.Dimension == D3D_SRV_DIMENSION_TEXTURECUBEARRAY ? 12 : 6;
                if (Bind.Dimension == D3D_SRV_DIMENSION_TEXTURECUBE)
                {
                    ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                    ViewDesc.TextureCube.MipLevels = 1;
                }
                else
                {
                    ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
                    ViewDesc.TextureCubeArray.MipLevels = 1;
                    ViewDesc.TextureCubeArray.NumCubes = 2;
                }
                break;
            case D3D_SRV_DIMENSION_TEXTURE3D:
                Desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
                Height = HK12_TEXTURE_SIZE;
                Depth = 4;
                ViewDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                ViewDesc.Texture3D.MipLevels = 1;
                UavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                UavDesc.Texture3D.WSize = Depth;
                break;
            default:
                *Failure = HkFormat("%s has a dimension not driven on Direct3D 12", Binding->Name.c_str());
                return FALSE;
        }

        if (Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
        {
            Desc.Width = static_cast<UINT64>(Width) * TexelBytes;
            Data[0].assign(static_cast<size_t>(Desc.Width), 0);
            if (!Unordered)
                HkTexelData(&Binding->Shape, Width, 1, 1, 0, Seed, &Data[0]);
        }
        else
        {
            Desc.Width = Width;
            Desc.Height = Height;
            Desc.DepthOrArraySize = static_cast<UINT16>(Desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? Depth : Slices);
            Desc.Format = Binding->Shape.Format;
            Desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            Data.assign(Desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1 : Slices, std::vector<BYTE>());
            for (UINT Slice = 0; Slice < Data.size(); Slice++)
            {
                HkTexelData(&Binding->Shape, Width, Height, Depth, 0, Seed + Slice, &Data[Slice]);
                if (Unordered)
                    std::fill(Data[Slice].begin(), Data[Slice].end(), 0);
            }
        }
        Binding->Width = Width;
        Binding->Height = Height;
        Binding->Slices = Slices;
    }

    Binding->Dimension = Desc.Dimension;
    hr = Hk12Device->CreateCommittedResource(&Heap, D3D12_HEAP_FLAG_NONE, &Desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&Resource));
    if (SUCCEEDED(hr))
        hr = Hk12Upload(Resource.Get(), Data, TexelBytes);
    if (FAILED(hr))
    {
        *Failure = HkFormat("%s[%u] not created, %s", Binding->Name.c_str(), Element, HkHr(hr).c_str());
        return FALSE;
    }

    if (Unordered)
        Hk12Device->CreateUnorderedAccessView(Resource.Get(), nullptr, &UavDesc, Slot);
    else
        Hk12Device->CreateShaderResourceView(Resource.Get(), &ViewDesc, Slot);
    Binding->Objects.push_back(Resource);
    return TRUE;
}

/* The root signature and descriptors of one shader, from its own reflection */
static BOOL
Hk12CreateBindings(
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Reflection,
    _In_ BOOL Graphics,
    _In_ ID3D12DescriptorHeap* Views,
    _In_ ID3D12DescriptorHeap* Samplers,
    _Out_ std::vector<HK12_BINDING>* Bindings,
    _Out_ ComPtr<ID3D12RootSignature>* Signature,
    _Out_ std::string* Failure)
{
    ComPtr<ID3D12ShaderReflection> Reflection12;
    std::vector<D3D12_DESCRIPTOR_RANGE> Ranges;
    std::vector<D3D12_ROOT_PARAMETER> Parameters;
    D3D12_ROOT_SIGNATURE_DESC RootDesc = {};
    D3D12_SHADER_DESC Desc;
    ComPtr<ID3DBlob> Serialized;
    ComPtr<ID3DBlob> Errors;
    UINT ViewSize = Hk12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    UINT SamplerSize = Hk12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    UINT NextView = 0;
    UINT NextSampler = 0;
    HRESULT hr;

    hr = HkRef.Reflect(Code->GetBufferPointer(), Code->GetBufferSize(), IID_ID3D12ShaderReflection,
                       reinterpret_cast<void**>(Reflection12.GetAddressOf()));
    if (FAILED(hr) || FAILED(Reflection12->GetDesc(&Desc)))
    {
        *Failure = "no Direct3D 12 reflection";
        return FALSE;
    }

    Bindings->clear();
    for (UINT Index = 0; Index < Desc.BoundResources; Index++)
    {
        HK12_BINDING Binding = {};

        if (FAILED(Reflection12->GetResourceBindingDesc(Index, &Binding.Bind)))
            continue;
        Binding.Name = Binding.Bind.Name;
        Binding.Unbounded = Binding.Bind.BindCount == 0 || Binding.Bind.BindCount == UINT_MAX;
        Binding.Elements = Binding.Unbounded ? HK12_UNBOUNDED_ELEMENTS : Binding.Bind.BindCount;
        Binding.RangeType = Binding.Bind.Type == D3D_SIT_SAMPLER   ? D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER
                            : Binding.Bind.Type == D3D_SIT_CBUFFER ? D3D12_DESCRIPTOR_RANGE_TYPE_CBV
                            : Hk12IsUav(Binding.Bind.Type)         ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV
                                                                   : D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        if (Binding.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER)
        {
            Binding.First = NextSampler;
            NextSampler += Binding.Elements;
        }
        else
        {
            Binding.First = NextView;
            NextView += Binding.Elements;
        }
        if (NextView > HK12_HEAP_DESCRIPTORS || NextSampler > HK12_SAMPLER_DESCRIPTORS)
        {
            *Failure = "too many descriptors";
            return FALSE;
        }
        Bindings->push_back(Binding);
    }

    /* One table per binding keeps unbounded ranges apart */
    Ranges.resize(Bindings->size());
    for (UINT Index = 0; Index < Bindings->size(); Index++)
    {
        HK12_BINDING& Binding = (*Bindings)[Index];
        D3D12_DESCRIPTOR_RANGE& Range = Ranges[Index];
        D3D12_ROOT_PARAMETER Parameter = {};
        D3D12_CPU_DESCRIPTOR_HANDLE Slot;

        Range.RangeType = Binding.RangeType;
        Range.NumDescriptors = Binding.Unbounded ? UINT_MAX : Binding.Elements;
        Range.BaseShaderRegister = Binding.Bind.BindPoint;
        Range.RegisterSpace = Binding.Bind.Space;
        Range.OffsetInDescriptorsFromTableStart = 0;
        Parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        Parameter.DescriptorTable.NumDescriptorRanges = 1;
        Parameter.DescriptorTable.pDescriptorRanges = &Range;
        Parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        Parameters.push_back(Parameter);

        for (UINT Element = 0; Element < Binding.Elements; Element++)
        {
            if (Binding.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER)
            {
                Slot = Samplers->GetCPUDescriptorHandleForHeapStart();
                Slot.ptr += static_cast<SIZE_T>(Binding.First + Element) * SamplerSize;
            }
            else
            {
                Slot = Views->GetCPUDescriptorHandleForHeapStart();
                Slot.ptr += static_cast<SIZE_T>(Binding.First + Element) * ViewSize;
            }
            if (!Hk12CreateElement(Reflection, &Binding, Element, Slot, Failure))
                return FALSE;
        }
    }

    RootDesc.NumParameters = static_cast<UINT>(Parameters.size());
    RootDesc.pParameters = Parameters.empty() ? nullptr : Parameters.data();
    RootDesc.Flags = Graphics ? D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT : D3D12_ROOT_SIGNATURE_FLAG_NONE;
    hr = Hk12Serialize(&RootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &Serialized, &Errors);
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateRootSignature(0, Serialized->GetBufferPointer(), Serialized->GetBufferSize(), IID_PPV_ARGS(Signature->ReleaseAndGetAddressOf()));
    if (FAILED(hr))
    {
        *Failure = "root signature not made, " + HkHr(hr) + " " + HkBlobText(Errors.Get());
        return FALSE;
    }
    return TRUE;
}

static VOID
Hk12SetTables(
    _In_ BOOL Graphics,
    _In_ const std::vector<HK12_BINDING>& Bindings,
    _In_ ID3D12DescriptorHeap* Views,
    _In_ ID3D12DescriptorHeap* Samplers)
{
    UINT ViewSize = Hk12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    UINT SamplerSize = Hk12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

    for (UINT Index = 0; Index < Bindings.size(); Index++)
    {
        BOOL Sampler = Bindings[Index].RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        D3D12_GPU_DESCRIPTOR_HANDLE Table = Sampler ? Samplers->GetGPUDescriptorHandleForHeapStart()
                                                    : Views->GetGPUDescriptorHandleForHeapStart();

        Table.ptr += static_cast<UINT64>(Bindings[Index].First) * (Sampler ? SamplerSize : ViewSize);
        if (Graphics)
            Hk12List->SetGraphicsRootDescriptorTable(Index, Table);
        else
            Hk12List->SetComputeRootDescriptorTable(Index, Table);
    }
}

/* Reads back every UAV element after the run */
static VOID
Hk12ReadUavs(
    _In_ std::vector<HK12_BINDING>& Bindings,
    _Inout_ HK_RUN* Run)
{
    for (HK12_BINDING& Binding : Bindings)
    {
        if (Binding.RangeType != D3D12_DESCRIPTOR_RANGE_TYPE_UAV)
            continue;
        for (UINT Element = 0; Element < Binding.Objects.size(); Element++)
        {
            HK_OUTPUT Output;

            Output.Name = Binding.Elements > 1 ? HkFormat("u:%s[%u]", Binding.Name.c_str(), Element) : "u:" + Binding.Name;
            if (FAILED(Hk12Begin()))
            {
                Run->Failure = "command list reset failed";
                return;
            }
            Hk12Barrier(Binding.Objects[Element].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            if (FAILED(Hk12Finish()) ||
                !Hk12Read(Binding.Objects[Element].Get(), Binding.Shape.Channels, Binding.Shape.ChannelBytes, &Output))
            {
                Run->Failure = "readback of " + Output.Name + " failed";
                return;
            }
            Output.Kinds = Binding.Shape.Kinds;
            Run->Outputs.push_back(Output);
        }
    }
}

/* Draws the feeder grid with a pixel shader, or dispatches a compute shader, and reads what it wrote */
static VOID
Hk12Run(
    _In_ HK_STAGE Stage,
    _In_ ID3DBlob* Code,
    _In_ ID3D11ShaderReflection* Own,
    _In_opt_ ID3DBlob* Feeder,
    _Out_ HK_RUN* Run)
{
    BOOL Graphics = Stage == HkStagePixel;
    ComPtr<ID3D12DescriptorHeap> Views;
    ComPtr<ID3D12DescriptorHeap> Samplers;
    ComPtr<ID3D12DescriptorHeap> TargetHeap;
    ComPtr<ID3D12RootSignature> Signature;
    ComPtr<ID3D12PipelineState> Pipeline;
    ComPtr<ID3D12Resource> Targets[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT];
    D3D11_SIGNATURE_PARAMETER_DESC TargetParams[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    std::vector<HK12_BINDING> Bindings;
    D3D12_DESCRIPTOR_HEAP_DESC HeapDesc = {};
    D3D11_SHADER_DESC Desc;
    UINT TargetCount = 0;
    HRESULT hr;

    Run->CreateResult = S_OK;
    HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    HeapDesc.NumDescriptors = HK12_HEAP_DESCRIPTORS;
    HeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = Hk12Device->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&Views));
    HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    HeapDesc.NumDescriptors = HK12_SAMPLER_DESCRIPTORS;
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&Samplers));
    HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    HeapDesc.NumDescriptors = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
    HeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (SUCCEEDED(hr))
        hr = Hk12Device->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&TargetHeap));
    if (FAILED(hr) || FAILED(Hk12Begin()))
    {
        Run->Failure = "descriptor heaps not created";
        return;
    }

    if (!Hk12CreateBindings(Code, Own, Graphics, Views.Get(), Samplers.Get(), &Bindings, &Signature, &Run->Failure))
    {
        Hk12List->Close();
        return;
    }
    for (HK12_BINDING& Binding : Bindings)
    {
        for (ComPtr<ID3D12Resource>& Object : Binding.Objects)
            Hk12Barrier(Object.Get(), D3D12_RESOURCE_STATE_COPY_DEST, Hk12State(&Binding));
    }

    if (Graphics)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC PipelineDesc = {};
        UINT TargetSize = Hk12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE TargetViews[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        D3D12_VIEWPORT Viewport = { 0.0f, 0.0f, HK_TARGET_SIZE, HK_TARGET_SIZE, 0.0f, 1.0f };
        D3D12_RECT Scissor = { 0, 0, HK_TARGET_SIZE, HK_TARGET_SIZE };

        Own->GetDesc(&Desc);
        for (UINT Index = 0; Index < Desc.OutputParameters; Index++)
        {
            D3D11_SIGNATURE_PARAMETER_DESC Param;
            D3D12_HEAP_PROPERTIES Heap = {};
            D3D12_RESOURCE_DESC TextureDesc = {};
            D3D12_CLEAR_VALUE Clear = {};
            UINT Slot;

            if (FAILED(Own->GetOutputParameterDesc(Index, &Param)))
                continue;
            if (Param.SystemValueType != D3D_NAME_TARGET || Param.SemanticIndex >= D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT)
            {
                Run->Failure = "outputs other than render targets are not driven on Direct3D 12";
                Hk12List->Close();
                return;
            }
            Slot = Param.SemanticIndex;
            Heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            TextureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            TextureDesc.Width = TextureDesc.Height = HK_TARGET_SIZE;
            TextureDesc.DepthOrArraySize = 1;
            TextureDesc.MipLevels = 1;
            TextureDesc.SampleDesc.Count = 1;
            TextureDesc.Format = Param.ComponentType == D3D_REGISTER_COMPONENT_UINT32 ? DXGI_FORMAT_R32G32B32A32_UINT :
                                 Param.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? DXGI_FORMAT_R32G32B32A32_SINT :
                                 DXGI_FORMAT_R32G32B32A32_FLOAT;
            TextureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            Clear.Format = TextureDesc.Format;
            Clear.Color[0] = Param.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? 0.25f : 7.0f;
            Clear.Color[1] = Param.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? 0.5f : 7.0f;
            Clear.Color[2] = Param.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? 0.75f : 7.0f;
            Clear.Color[3] = Param.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? 1.0f : 7.0f;
            hr = Hk12Device->CreateCommittedResource(&Heap, D3D12_HEAP_FLAG_NONE, &TextureDesc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                     &Clear, IID_PPV_ARGS(&Targets[Slot]));
            if (FAILED(hr))
            {
                Run->Failure = HkFormat("render target %u not created, %s", Slot, HkHr(hr).c_str());
                Hk12List->Close();
                return;
            }
            TargetViews[Slot] = TargetHeap->GetCPUDescriptorHandleForHeapStart();
            TargetViews[Slot].ptr += static_cast<SIZE_T>(Slot) * TargetSize;
            Hk12Device->CreateRenderTargetView(Targets[Slot].Get(), nullptr, TargetViews[Slot]);
            Hk12List->ClearRenderTargetView(TargetViews[Slot], Clear.Color, 0, nullptr);
            PipelineDesc.RTVFormats[Slot] = TextureDesc.Format;
            TargetParams[Slot] = Param;
            TargetCount = std::max(TargetCount, Slot + 1);
        }
        for (UINT Slot = 0; Slot < TargetCount; Slot++)
        {
            /* Gaps between targets still need a view to bind */
            if (Targets[Slot] == nullptr)
            {
                TargetViews[Slot] = TargetHeap->GetCPUDescriptorHandleForHeapStart();
                TargetViews[Slot].ptr += static_cast<SIZE_T>(Slot) * TargetSize;
                Hk12Device->CreateRenderTargetView(nullptr, nullptr, TargetViews[Slot]);
            }
        }

        PipelineDesc.pRootSignature = Signature.Get();
        PipelineDesc.VS.pShaderBytecode = Feeder->GetBufferPointer();
        PipelineDesc.VS.BytecodeLength = Feeder->GetBufferSize();
        PipelineDesc.PS.pShaderBytecode = Code->GetBufferPointer();
        PipelineDesc.PS.BytecodeLength = Code->GetBufferSize();
        for (UINT Slot = 0; Slot < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; Slot++)
            PipelineDesc.BlendState.RenderTarget[Slot].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        PipelineDesc.SampleMask = UINT_MAX;
        PipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        PipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        PipelineDesc.RasterizerState.DepthClipEnable = TRUE;
        PipelineDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        PipelineDesc.NumRenderTargets = TargetCount;
        PipelineDesc.SampleDesc.Count = 1;
        Run->CreateResult = Hk12Device->CreateGraphicsPipelineState(&PipelineDesc, IID_PPV_ARGS(&Pipeline));
        if (FAILED(Run->CreateResult))
        {
            Hk12List->Close();
            return;
        }

        ID3D12DescriptorHeap* Heaps[] = { Views.Get(), Samplers.Get() };
        Hk12List->SetDescriptorHeaps(2, Heaps);
        Hk12List->SetGraphicsRootSignature(Signature.Get());
        Hk12SetTables(TRUE, Bindings, Views.Get(), Samplers.Get());
        Hk12List->SetPipelineState(Pipeline.Get());
        Hk12List->OMSetRenderTargets(TargetCount, TargetViews, FALSE, nullptr);
        Hk12List->RSSetViewports(1, &Viewport);
        Hk12List->RSSetScissorRects(1, &Scissor);
        Hk12List->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        Hk12List->DrawInstanced(HK_GRID * HK_GRID * 6, 1, 0, 0);
        for (UINT Slot = 0; Slot < TargetCount; Slot++)
        {
            if (Targets[Slot] != nullptr)
                Hk12Barrier(Targets[Slot].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        }
    }
    else
    {
        D3D12_COMPUTE_PIPELINE_STATE_DESC PipelineDesc = {};
        UINT X = 1;
        UINT Y = 1;
        UINT Z = 1;

        PipelineDesc.pRootSignature = Signature.Get();
        PipelineDesc.CS.pShaderBytecode = Code->GetBufferPointer();
        PipelineDesc.CS.BytecodeLength = Code->GetBufferSize();
        Run->CreateResult = Hk12Device->CreateComputePipelineState(&PipelineDesc, IID_PPV_ARGS(&Pipeline));
        if (FAILED(Run->CreateResult))
        {
            Hk12List->Close();
            return;
        }

        Own->GetThreadGroupSize(&X, &Y, &Z);
        X = std::max(X, 1u);
        Y = std::max(Y, 1u);
        Z = std::max(Z, 1u);
        ID3D12DescriptorHeap* Heaps[] = { Views.Get(), Samplers.Get() };
        Hk12List->SetDescriptorHeaps(2, Heaps);
        Hk12List->SetComputeRootSignature(Signature.Get());
        Hk12SetTables(FALSE, Bindings, Views.Get(), Samplers.Get());
        Hk12List->SetPipelineState(Pipeline.Get());
        Hk12List->Dispatch(std::min(std::max((HK_TARGET_SIZE + X - 1) / X, 2u), 64u),
                           Y > 1 ? std::min((HK_TARGET_SIZE + Y - 1) / Y, 64u) : 1,
                           Z > 1 ? std::min((4 + Z - 1) / Z, 4u) : 1);
    }

    hr = Hk12Finish();
    if (FAILED(hr))
    {
        Run->Failure = "Direct3D 12 run failed, " + HkHr(hr);
        return;
    }

    for (UINT Slot = 0; Slot < TargetCount; Slot++)
    {
        HK_OUTPUT Output;

        if (Targets[Slot] == nullptr)
            continue;
        Output.Name = HkFormat("rt%u", Slot);
        if (!Hk12Read(Targets[Slot].Get(), 4, 4, &Output))
        {
            Run->Failure = "readback of " + Output.Name + " failed";
            return;
        }
        for (UINT Channel = 0; Channel < 4; Channel++)
        {
            Output.Kinds.push_back(static_cast<BYTE>((TargetParams[Slot].Mask & (1u << Channel))
                                                     ? HkComponentKind(TargetParams[Slot].ComponentType)
                                                     : HkIgnore));
        }
        Run->Outputs.push_back(Output);
    }
    Hk12ReadUavs(Bindings, Run);
}
