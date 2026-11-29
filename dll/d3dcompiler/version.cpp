/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per version table, built once for every d3dcompiler_NN target
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

#ifndef HC_COMPILER_VERSION
#define HC_COMPILER_VERSION 47
#endif

static constexpr HC_VERSION HcVersions[] = {
    { 33, "Microsoft (R) HLSL Shader Compiler", HcReflectD3D10 },
    { 34, "Microsoft (R) HLSL Shader Compiler", HcReflectD3D10 },
    { 35, "Microsoft (R) HLSL Shader Compiler 9.19.949.1104", HcReflectD3D10 },
    { 36, "Microsoft (R) HLSL Shader Compiler 9.19.949.2111", HcReflectD3D10 },
    { 37, "Microsoft (R) HLSL Shader Compiler 9.22.949.2248", HcReflectD3D10 },
    { 38, "Microsoft (R) HLSL Shader Compiler 9.23.949.2378", HcReflectD3D10 },
    { 39, "Microsoft (R) HLSL Shader Compiler 9.24.949.2307", HcReflectD3D10 },
    { 40, "Microsoft (R) HLSL Shader Compiler 9.24.950.2656", HcReflectBeta },
    { 41, "Microsoft (R) HLSL Shader Compiler 9.26.952.2844", HcReflectBeta },
    { 42, "Microsoft (R) HLSL Shader Compiler 9.27.952.3022", HcReflectBeta },
    { 43, "Microsoft (R) HLSL Shader Compiler 9.29.952.3111", HcReflectJune2010 },
#ifdef _WIN64
    { 46, "Microsoft (R) HLSL Shader Compiler 9.30.9200.20546", HcReflectCurrent },
#else
    { 46, "Microsoft (R) HLSL Shader Compiler 9.30.9200.20499", HcReflectCurrent },
#endif
    { 47, "Microsoft (R) HLSL Shader Compiler 10.1", HcReflectCurrent },
};

static constexpr const HC_VERSION&
HcPickVersion(
    _In_ UINT Number)
{
    for (const HC_VERSION& Entry : HcVersions)
    {
        if (Entry.Number == Number)
            return Entry;
    }
    return HcVersions[ARRAYSIZE(HcVersions) - 1];
}

constinit const HC_VERSION HcVersion = HcPickVersion(HC_COMPILER_VERSION);

/* Names that appeared after d3dcompiler_33, with the first version knowing them */
typedef struct _HC_NAME_AGE
{
    PCSTR Name;
    UINT First;
} HC_NAME_AGE;

static const HC_NAME_AGE HcTargetAges[] = {
    { "ps.3.0", 35 },
    { "vs_4_0_level_9_1", 37 },
    { "vs_4_0_level_9_3", 37 },
    { "ps_4_0_level_9_1", 37 },
    { "ps_4_0_level_9_3", 37 },
    { "cs_4_0", 40 },
    { "cs_4_1", 40 },
    { "cs_5_0", 40 },
    { "ds_5_0", 40 },
    { "gs_5_0", 40 },
    { "hs_5_0", 40 },
    { "ps_5_0", 40 },
    { "vs_5_0", 40 },
    { "fx_2_0", 41 },
    { "fx_5_0", 42 },
    { "vs_4_0_level_9_0", 43 },
    { "ps_4_0_level_9_0", 43 },
};

BOOL
HcVersionKnowsTarget(
    _In_z_ PCSTR Name)
{
    size_t Length = strlen(Name);

    if (HcVersion.Number >= 47)
        return TRUE;

    /* Shader model 5.1 and root signatures are d3dcompiler_47 only, libraries came with 46 */
    if ((Length > 4 && strcmp(Name + Length - 4, "_5_1") == 0) || strncmp(Name, "rootsig_", 8) == 0 ||
        (strncmp(Name, "lib_", 4) == 0 && HcVersion.Number < 46))
    {
        return FALSE;
    }

    for (const HC_NAME_AGE& Age : HcTargetAges)
    {
        if (strcmp(Age.Name, Name) == 0)
            return HcVersion.Number >= Age.First;
    }
    return TRUE;
}

/* First version knowing each intrinsic that d3dcompiler_33 does not have */
static const HC_NAME_AGE HcIntrinsicAges[] = {
    { "countbits", 38 },
    { "ddx_coarse", 38 },
    { "ddy_coarse", 38 },
    { "firstbithigh", 38 },
    { "firstbitlow", 38 },
    { "reversebits", 38 },
    { "f16tof32", 40 },
    { "f32tof16", 40 },
    { "rcp", 40 },
    { "AllMemoryBarrier", 40 },
    { "AllMemoryBarrierWithGroupSync", 40 },
    { "DeviceMemoryBarrier", 40 },
    { "DeviceMemoryBarrierWithGroupSync", 40 },
    { "GroupMemoryBarrier", 40 },
    { "GroupMemoryBarrierWithGroupSync", 40 },
    { "InterlockedAdd", 40 },
    { "InterlockedAnd", 40 },
    { "InterlockedCompareExchange", 40 },
    { "InterlockedCompareStore", 40 },
    { "InterlockedExchange", 40 },
    { "InterlockedMax", 40 },
    { "InterlockedMin", 40 },
    { "InterlockedOr", 40 },
    { "InterlockedXor", 40 },
    { "EvaluateAttributeAtSample", 40 },
    { "EvaluateAttributeSnapped", 40 },
    { "Process2DQuadTessFactorsAvg", 40 },
    { "ProcessQuadTessFactorsMax", 40 },
    { "ProcessTriTessFactorsAvg", 40 },
    { "ProcessIsolineTessFactors", 40 },
    { "asdouble", 41 },
    { "GatherRed", 41 },
    { "GatherGreen", 41 },
    { "GatherBlue", 41 },
    { "GatherAlpha", 41 },
    { "GatherCmp", 41 },
    { "GatherCmpRed", 41 },
    { "GatherCmpGreen", 41 },
    { "GatherCmpBlue", 41 },
    { "GatherCmpAlpha", 41 },
    { "IncrementCounter", 42 },
    { "DecrementCounter", 42 },
    { "mad", 41 },
    { "ddx_fine", 42 },
    { "ddy_fine", 42 },
    { "abort", 43 },
    { "errorf", 43 },
    { "printf", 43 },
    { "fma", 46 },
    { "msad4", 46 },
    { "NonUniformResourceIndex", 47 },
    { "CheckAccessFullyMapped", 47 },
};

BOOL
HcVersionHasIntrinsic(
    _In_z_ PCSTR Name)
{
    for (const HC_NAME_AGE& Age : HcIntrinsicAges)
    {
        if (strcmp(Age.Name, Name) == 0)
            return HcVersion.Number >= Age.First;
    }
    return TRUE;
}

PCSTR
HcVersionTableCreator(VOID)
{
    return HcVersion.Number <= 34 ? "Microsoft (R) D3DX9 Shader Compiler " : HcVersionCreator();
}

PCSTR
HcVersionCreator(VOID)
{
    return HcVersion.Creator;
}
