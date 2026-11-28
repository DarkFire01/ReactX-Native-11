/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Effect state names, their numbers in the effect binary and the values they accept
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect.hpp"

/* Named values a state accepts, spelled like the D3D10 and D3D11 enumerations without their prefix */
static const HC_FX_ENUM HcFxBoolValues[] = {
    { "FALSE", 0 }, { "TRUE", 1 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxFillValues[] = {
    { "WIREFRAME", D3D10_FILL_WIREFRAME }, { "SOLID", D3D10_FILL_SOLID }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxCullValues[] = {
    { "NONE", D3D10_CULL_NONE }, { "FRONT", D3D10_CULL_FRONT }, { "BACK", D3D10_CULL_BACK }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxDepthWriteValues[] = {
    { "ZERO", D3D10_DEPTH_WRITE_MASK_ZERO }, { "ALL", D3D10_DEPTH_WRITE_MASK_ALL }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxComparisonValues[] = {
    { "NEVER", D3D10_COMPARISON_NEVER }, { "LESS", D3D10_COMPARISON_LESS }, { "EQUAL", D3D10_COMPARISON_EQUAL },
    { "LESS_EQUAL", D3D10_COMPARISON_LESS_EQUAL }, { "GREATER", D3D10_COMPARISON_GREATER },
    { "NOT_EQUAL", D3D10_COMPARISON_NOT_EQUAL }, { "GREATER_EQUAL", D3D10_COMPARISON_GREATER_EQUAL },
    { "ALWAYS", D3D10_COMPARISON_ALWAYS }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxStencilOpValues[] = {
    { "KEEP", D3D10_STENCIL_OP_KEEP }, { "ZERO", D3D10_STENCIL_OP_ZERO }, { "REPLACE", D3D10_STENCIL_OP_REPLACE },
    { "INCR_SAT", D3D10_STENCIL_OP_INCR_SAT }, { "DECR_SAT", D3D10_STENCIL_OP_DECR_SAT },
    { "INVERT", D3D10_STENCIL_OP_INVERT }, { "INCR", D3D10_STENCIL_OP_INCR }, { "DECR", D3D10_STENCIL_OP_DECR },
    { nullptr, 0 },
};

static const HC_FX_ENUM HcFxBlendValues[] = {
    { "ZERO", D3D10_BLEND_ZERO }, { "ONE", D3D10_BLEND_ONE }, { "SRC_COLOR", D3D10_BLEND_SRC_COLOR },
    { "INV_SRC_COLOR", D3D10_BLEND_INV_SRC_COLOR }, { "SRC_ALPHA", D3D10_BLEND_SRC_ALPHA },
    { "INV_SRC_ALPHA", D3D10_BLEND_INV_SRC_ALPHA }, { "DEST_ALPHA", D3D10_BLEND_DEST_ALPHA },
    { "INV_DEST_ALPHA", D3D10_BLEND_INV_DEST_ALPHA }, { "DEST_COLOR", D3D10_BLEND_DEST_COLOR },
    { "INV_DEST_COLOR", D3D10_BLEND_INV_DEST_COLOR }, { "SRC_ALPHA_SAT", D3D10_BLEND_SRC_ALPHA_SAT },
    { "BLEND_FACTOR", D3D10_BLEND_BLEND_FACTOR }, { "INV_BLEND_FACTOR", D3D10_BLEND_INV_BLEND_FACTOR },
    { "SRC1_COLOR", D3D10_BLEND_SRC1_COLOR }, { "INV_SRC1_COLOR", D3D10_BLEND_INV_SRC1_COLOR },
    { "SRC1_ALPHA", D3D10_BLEND_SRC1_ALPHA }, { "INV_SRC1_ALPHA", D3D10_BLEND_INV_SRC1_ALPHA }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFxBlendOpValues[] = {
    { "ADD", D3D10_BLEND_OP_ADD }, { "SUBTRACT", D3D10_BLEND_OP_SUBTRACT },
    { "REV_SUBTRACT", D3D10_BLEND_OP_REV_SUBTRACT }, { "MIN", D3D10_BLEND_OP_MIN }, { "MAX", D3D10_BLEND_OP_MAX },
    { nullptr, 0 },
};

static const HC_FX_ENUM HcFxFilterValues[] = {
    { "MIN_MAG_MIP_POINT", D3D10_FILTER_MIN_MAG_MIP_POINT },
    { "MIN_MAG_POINT_MIP_LINEAR", D3D10_FILTER_MIN_MAG_POINT_MIP_LINEAR },
    { "MIN_POINT_MAG_LINEAR_MIP_POINT", D3D10_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT },
    { "MIN_POINT_MAG_MIP_LINEAR", D3D10_FILTER_MIN_POINT_MAG_MIP_LINEAR },
    { "MIN_LINEAR_MAG_MIP_POINT", D3D10_FILTER_MIN_LINEAR_MAG_MIP_POINT },
    { "MIN_LINEAR_MAG_POINT_MIP_LINEAR", D3D10_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR },
    { "MIN_MAG_LINEAR_MIP_POINT", D3D10_FILTER_MIN_MAG_LINEAR_MIP_POINT },
    { "MIN_MAG_MIP_LINEAR", D3D10_FILTER_MIN_MAG_MIP_LINEAR },
    { "ANISOTROPIC", D3D10_FILTER_ANISOTROPIC },
    { "COMPARISON_MIN_MAG_MIP_POINT", D3D10_FILTER_COMPARISON_MIN_MAG_MIP_POINT },
    { "COMPARISON_MIN_MAG_POINT_MIP_LINEAR", D3D10_FILTER_COMPARISON_MIN_MAG_POINT_MIP_LINEAR },
    { "COMPARISON_MIN_POINT_MAG_LINEAR_MIP_POINT", D3D10_FILTER_COMPARISON_MIN_POINT_MAG_LINEAR_MIP_POINT },
    { "COMPARISON_MIN_POINT_MAG_MIP_LINEAR", D3D10_FILTER_COMPARISON_MIN_POINT_MAG_MIP_LINEAR },
    { "COMPARISON_MIN_LINEAR_MAG_MIP_POINT", D3D10_FILTER_COMPARISON_MIN_LINEAR_MAG_MIP_POINT },
    { "COMPARISON_MIN_LINEAR_MAG_POINT_MIP_LINEAR", D3D10_FILTER_COMPARISON_MIN_LINEAR_MAG_POINT_MIP_LINEAR },
    { "COMPARISON_MIN_MAG_LINEAR_MIP_POINT", D3D10_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT },
    { "COMPARISON_MIN_MAG_MIP_LINEAR", D3D10_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR },
    { "COMPARISON_ANISOTROPIC", D3D10_FILTER_COMPARISON_ANISOTROPIC },
    { "TEXT_1BIT", (UINT)D3D10_FILTER_TEXT_1BIT },
    { nullptr, 0 },
};

static const HC_FX_ENUM HcFxAddressValues[] = {
    { "WRAP", D3D10_TEXTURE_ADDRESS_WRAP }, { "MIRROR", D3D10_TEXTURE_ADDRESS_MIRROR },
    { "CLAMP", D3D10_TEXTURE_ADDRESS_CLAMP }, { "BORDER", D3D10_TEXTURE_ADDRESS_BORDER },
    { "MIRROR_ONCE", D3D10_TEXTURE_ADDRESS_MIRROR_ONCE }, { nullptr, 0 },
};

/* Every state of the effect binary; numbers are the state ids the runtime reads */
static const HC_FX_STATE HcFxStates[] = {
    { "RasterizerState", 0, HcFxBlockPass, HcFxLhsRasterizer, 1, 0, nullptr },
    { "DepthStencilState", 1, HcFxBlockPass, HcFxLhsDepthStencil, 1, 0, nullptr },
    { "BlendState", 2, HcFxBlockPass, HcFxLhsBlend, 1, 0, nullptr },
    { "RenderTargetView", 3, HcFxBlockPass, HcFxLhsRenderTargetView, 1, 8, nullptr },
    { "DepthStencilView", 4, HcFxBlockPass, HcFxLhsDepthStencilView, 1, 0, nullptr },
    { "GenerateMips", 5, HcFxBlockPass, HcFxLhsResource, 1, 0, nullptr },
    { "VertexShader", 6, HcFxBlockPass, HcFxLhsVertexShader, 1, 0, nullptr },
    { "PixelShader", 7, HcFxBlockPass, HcFxLhsPixelShader, 1, 0, nullptr },
    { "GeometryShader", 8, HcFxBlockPass, HcFxLhsGeometryShader, 1, 0, nullptr },
    { "DS_StencilRef", 9, HcFxBlockPass, HcFxLhsNumber, 1, 0, nullptr },
    { "AB_BlendFactor", 10, HcFxBlockPass, HcFxLhsNumber, 4, 0, nullptr },
    { "AB_SampleMask", 11, HcFxBlockPass, HcFxLhsNumber, 1, 0, nullptr },
    { "FillMode", 12, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxFillValues },
    { "CullMode", 13, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxCullValues },
    { "FrontCounterClockwise", 14, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "DepthBias", 15, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, nullptr },
    { "DepthBiasClamp", 16, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, nullptr },
    { "SlopeScaledDepthBias", 17, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, nullptr },
    { "DepthClipEnable", 18, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "ScissorEnable", 19, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "MultisampleEnable", 20, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "AntialiasedLineEnable", 21, HcFxBlockRasterizer, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "DepthEnable", 22, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "DepthWriteMask", 23, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxDepthWriteValues },
    { "DepthFunc", 24, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxComparisonValues },
    { "StencilEnable", 25, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "StencilReadMask", 26, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, nullptr },
    { "StencilWriteMask", 27, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, nullptr },
    { "FrontFaceStencilFail", 28, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "FrontFaceStencilDepthFail", 29, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "FrontFaceStencilPass", 30, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "FrontFaceStencilFunc", 31, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxComparisonValues },
    { "BackFaceStencilFail", 32, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "BackFaceStencilDepthFail", 33, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "BackFaceStencilPass", 34, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxStencilOpValues },
    { "BackFaceStencilFunc", 35, HcFxBlockDepthStencil, HcFxLhsNumber, 1, 0, HcFxComparisonValues },
    { "AlphaToCoverageEnable", 36, HcFxBlockBlend, HcFxLhsNumber, 1, 0, HcFxBoolValues },
    { "BlendEnable", 37, HcFxBlockBlend, HcFxLhsNumber, 1, 8, HcFxBoolValues },
    { "SrcBlend", 38, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendValues },
    { "DestBlend", 39, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendValues },
    { "BlendOp", 40, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendOpValues },
    { "SrcBlendAlpha", 41, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendValues },
    { "DestBlendAlpha", 42, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendValues },
    { "BlendOpAlpha", 43, HcFxBlockBlend, HcFxLhsNumber, 1, HC_FX_PER_TARGET, HcFxBlendOpValues },
    { "RenderTargetWriteMask", 44, HcFxBlockBlend, HcFxLhsNumber, 1, 8, nullptr },
    { "Filter", 45, HcFxBlockSampler, HcFxLhsNumber, 1, 0, HcFxFilterValues },
    { "AddressU", 46, HcFxBlockSampler, HcFxLhsNumber, 1, 0, HcFxAddressValues },
    { "AddressV", 47, HcFxBlockSampler, HcFxLhsNumber, 1, 0, HcFxAddressValues },
    { "AddressW", 48, HcFxBlockSampler, HcFxLhsNumber, 1, 0, HcFxAddressValues },
    { "MipLODBias", 49, HcFxBlockSampler, HcFxLhsNumber, 1, 0, nullptr },
    { "MaxAnisotropy", 50, HcFxBlockSampler, HcFxLhsNumber, 1, 0, nullptr },
    { "ComparisonFunc", 51, HcFxBlockSampler, HcFxLhsNumber, 1, 0, HcFxComparisonValues },
    { "BorderColor", 52, HcFxBlockSampler, HcFxLhsNumber, 4, 0, nullptr },
    { "MinLOD", 53, HcFxBlockSampler, HcFxLhsNumber, 1, 0, nullptr },
    { "MaxLOD", 54, HcFxBlockSampler, HcFxLhsNumber, 1, 0, nullptr },
    { "Texture", 55, HcFxBlockSampler, HcFxLhsResource, 1, 0, nullptr },
    { "HullShader", 56, HcFxBlockPass, HcFxLhsHullShader, 1, 0, nullptr },
    { "DomainShader", 57, HcFxBlockPass, HcFxLhsDomainShader, 1, 0, nullptr },
    { "ComputeShader", 58, HcFxBlockPass, HcFxLhsComputeShader, 1, 0, nullptr },
};

const HC_FX_STATE*
HcFxFindState(
    _In_ const std::string& Name)
{
    for (const HC_FX_STATE& State : HcFxStates)
    {
        if (_stricmp(State.Name, Name.c_str()) == 0)
            return &State;
    }
    return nullptr;
}

const HC_FX_STATE*
HcFxStateById(
    _In_ UINT Id)
{
    for (const HC_FX_STATE& State : HcFxStates)
    {
        if (State.Id == Id)
            return &State;
    }
    return nullptr;
}

BOOL
HcFxFindEnum(
    _In_ const HC_FX_STATE* State,
    _In_ const std::string& Name,
    _Out_ UINT* Value)
{
    *Value = 0;
    if (State->Values == nullptr)
        return FALSE;

    for (const HC_FX_ENUM* Entry = State->Values; Entry->Name != nullptr; Entry++)
    {
        if (_stricmp(Entry->Name, Name.c_str()) == 0)
        {
            *Value = Entry->Value;
            return TRUE;
        }
    }
    return FALSE;
}

PCSTR
HcFxBlockName(
    _In_ HC_FX_BLOCK_KIND Kind)
{
    switch (Kind)
    {
        case HcFxBlockPass:
            return "Pass";
        case HcFxBlockRasterizer:
            return "Rasterizer";
        case HcFxBlockDepthStencil:
            return "DepthStencil";
        case HcFxBlockBlend:
            return "Blend";
        case HcFxBlockSampler:
            return "Sampler";
    }
    return "";
}
