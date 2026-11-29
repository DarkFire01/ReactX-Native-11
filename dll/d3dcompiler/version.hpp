/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Which d3dcompiler_NN this build is and how that version behaves
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* Interface ID that version's D3DReflect hands out */
enum HC_REFLECT_KIND
{
    /* D3DReflectCode: ID3D10ShaderReflection and ID3D10ShaderReflection1 */
    HcReflectD3D10,
    /* D3DReflect with the beta ID3D11ShaderReflection of the August 2009 SDK */
    HcReflectBeta,
    /* D3DReflect with the ID3D11ShaderReflection of the June 2010 SDK */
    HcReflectJune2010,
    /* D3DReflect with the Windows 8 and later ID3D11ShaderReflection and ID3D12ShaderReflection */
    HcReflectCurrent,
};

typedef struct _HC_VERSION
{
    /* The NN in d3dcompiler_NN */
    UINT Number;
    /* Creator string of RDEF and the shader PDB */
    PCSTR Creator;
    HC_REFLECT_KIND Reflect;
} HC_VERSION;

extern const HC_VERSION HcVersion;

/* Messages give a column range "(line,start-end)" instead of the start column alone */
inline BOOL
HcVersionColumnRanges(VOID)
{
    return HcVersion.Number >= 46;
}

/* D3DCompile flags this version refuses */
inline UINT
HcVersionInvalidFlags(VOID)
{
    if (HcVersion.Number >= 47)
        return 0xDF0301C0u;
    return HcVersion.Number >= 42 ? 0xDFFB01C0u : 0xDFFF01C0u;
}

/* Shader model 5 targets and their intrinsics */
inline BOOL
HcVersionHasModel5(VOID)
{
    return HcVersion.Number >= 40;
}

/*
 * Whether a target name is known to this version. Names outside the shared list
 * are refused before anything is compiled.
 */
BOOL
HcVersionKnowsTarget(
    _In_z_ PCSTR Name);

/* Intrinsic functions and methods that appeared after d3dcompiler_33 are unknown names before their version */
BOOL
HcVersionHasIntrinsic(
    _In_z_ PCSTR Name);

/* "Microsoft (R) HLSL Shader Compiler" and the version number, when that version gives one */
PCSTR
HcVersionCreator(VOID);

/* Creator of the constant tables in shader model 1 to 3 code and expressions */
PCSTR
HcVersionTableCreator(VOID);
