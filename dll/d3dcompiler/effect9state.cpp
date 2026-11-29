/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 9 effect states, their numbers in the effect binary and the values they accept
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effect9.hpp"

/* Named values, spelled like the Direct3D 9 enumerations without their prefix */
static const HC_FX_ENUM HcFx9ZenableValues[] = {
    { "TRUE", 1 }, { "FALSE", 0 }, { "USEW", 2 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9FillmodeValues[] = {
    { "POINT", 1 }, { "WIREFRAME", 2 }, { "SOLID", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ShademodeValues[] = {
    { "FLAT", 1 }, { "GOURAUD", 2 }, { "PHONG", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ZwriteenableValues[] = {
    { "FALSE", 0 }, { "TRUE", 1 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9SrcblendValues[] = {
    { "ZERO", 1 }, { "ONE", 2 }, { "SRCCOLOR", 3 }, { "INVSRCCOLOR", 4 }, { "SRCALPHA", 5 }, { "INVSRCALPHA", 6 },
    { "DESTALPHA", 7 }, { "INVDESTALPHA", 8 }, { "DESTCOLOR", 9 }, { "INVDESTCOLOR", 10 }, { "SRCALPHASAT", 11 },
    { "BOTHSRCALPHA", 12 }, { "BOTHINVSRCALPHA", 13 }, { "BLENDFACTOR", 14 }, { "INVBLENDFACTOR", 15 },
    { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9CullmodeValues[] = {
    { "NONE", 1 }, { "CW", 2 }, { "CCW", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ZfuncValues[] = {
    { "NEVER", 1 }, { "LESS", 2 }, { "EQUAL", 3 }, { "LESSEQUAL", 4 }, { "GREATER", 5 }, { "NOTEQUAL", 6 },
    { "GREATEREQUAL", 7 }, { "ALWAYS", 8 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9FogtablemodeValues[] = {
    { "NONE", 0 }, { "EXP", 1 }, { "EXP2", 2 }, { "LINEAR", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9StencilfailValues[] = {
    { "KEEP", 1 }, { "ZERO", 2 }, { "REPLACE", 3 }, { "INCRSAT", 4 }, { "DECRSAT", 5 }, { "INVERT", 6 },
    { "INCR", 7 }, { "DECR", 8 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9Wrap0Values[] = {
    { "U", 1 }, { "V", 2 }, { "W", 4 }, { "COORD0", 1 }, { "COORD1", 2 }, { "COORD2", 4 }, { "COORD3", 8 },
    { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9DiffusematerialsourceValues[] = {
    { "MATERIAL", 0 }, { "COLOR1", 1 }, { "COLOR2", 2 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9VertexblendValues[] = {
    { "DISABLE", 0 }, { "0WEIGHTS", 256 }, { "1WEIGHTS", 1 }, { "2WEIGHTS", 2 }, { "3WEIGHTS", 3 },
    { "TWEENING", 255 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ClipplaneenableValues[] = {
    { "CLIPPLANE0", 1 }, { "CLIPPLANE1", 2 }, { "CLIPPLANE2", 4 }, { "CLIPPLANE3", 8 }, { "CLIPPLANE4", 16 },
    { "CLIPPLANE5", 32 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9PatchedgestyleValues[] = {
    { "DISCRETE", 0 }, { "CONTINUOUS", 1 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ColorwriteenableValues[] = {
    { "RED", 1 }, { "GREEN", 2 }, { "BLUE", 4 }, { "ALPHA", 8 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9BlendopValues[] = {
    { "ADD", 1 }, { "SUBTRACT", 2 }, { "REVSUBTRACT", 3 }, { "MIN", 4 }, { "MAX", 5 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9PositiondegreeValues[] = {
    { "LINEAR", 1 }, { "QUADRATIC", 2 }, { "CUBIC", 3 }, { "QUINTIC", 5 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9SrcblendalphaValues[] = {
    { "ZERO", 1 }, { "ONE", 2 }, { "SRCALPHA", 5 }, { "INVSRCALPHA", 6 }, { "DESTALPHA", 7 }, { "INVDESTALPHA", 8 },
    { "SRCALPHASAT", 11 }, { "BLENDFACTOR", 14 }, { "INVBLENDFACTOR", 15 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9ColoropValues[] = {
    { "DISABLE", 1 }, { "SELECTARG1", 2 }, { "SELECTARG2", 3 }, { "MODULATE", 4 }, { "MODULATE2X", 5 },
    { "MODULATE4X", 6 }, { "ADD", 7 }, { "ADDSIGNED", 8 }, { "ADDSIGNED2X", 9 }, { "SUBTRACT", 10 },
    { "ADDSMOOTH", 11 }, { "BLENDDIFFUSEALPHA", 12 }, { "BLENDTEXTUREALPHA", 13 }, { "BLENDFACTORALPHA", 14 },
    { "BLENDTEXTUREALPHAPM", 15 }, { "BLENDCURRENTALPHA", 16 }, { "PREMODULATE", 17 },
    { "MODULATEALPHA_ADDCOLOR", 18 }, { "MODULATECOLOR_ADDALPHA", 19 }, { "MODULATEINVALPHA_ADDCOLOR", 20 },
    { "MODULATEINVCOLOR_ADDALPHA", 21 }, { "BUMPENVMAP", 22 }, { "BUMPENVMAPLUMINANCE", 23 }, { "DOTPRODUCT3", 24 },
    { "MULTIPLYADD", 25 }, { "LERP", 26 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9Colorarg0Values[] = {
    { "SELECTMASK", 15 }, { "DIFFUSE", 0 }, { "CURRENT", 1 }, { "TEXTURE", 2 }, { "TFACTOR", 3 }, { "SPECULAR", 4 },
    { "TEMP", 5 }, { "CONSTANT", 6 }, { "COMPLEMENT", 16 }, { "ALPHAREPLICATE", 32 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9TexcoordindexValues[] = {
    { "PASSTHRU", 0 }, { "CAMERASPACENORMAL", 65536 }, { "CAMERASPACEPOSITION", 131072 },
    { "CAMERASPACEREFLECTIONVECTOR", 196608 }, { "SPHEREMAP", 262144 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9TexturetransformflagsValues[] = {
    { "FALSE", 0 }, { "DISABLE", 0 }, { "COUNT1", 1 }, { "COUNT2", 2 }, { "COUNT3", 3 }, { "COUNT4", 4 },
    { "PROJECTED", 256 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9FvfValues[] = {
    { "NULL", 0 }, { "XYZ", 2 }, { "XYZRHW", 4 }, { "XYZB1", 6 }, { "XYZB2", 8 }, { "XYZB3", 10 }, { "XYZB4", 12 },
    { "XYZB5", 14 }, { "XYZW", 16386 }, { "LASTBETA_UBYTE4", 4096 }, { "LASTBETA_D3DCOLOR", 32768 },
    { "NORMAL", 16 }, { "PSIZE", 32 }, { "DIFFUSE", 64 }, { "SPECULAR", 128 }, { "TEX0", 0 }, { "TEX1", 256 },
    { "TEX2", 512 }, { "TEX3", 768 }, { "TEX4", 1024 }, { "TEX5", 1280 }, { "TEX6", 1536 }, { "TEX7", 1792 },
    { "TEX8", 2048 }, { "TEXCOORDSIZE1_0", 196608 }, { "TEXCOORDSIZE1_1", 786432 },
    { "TEXCOORDSIZE1_2", 0x00300000 }, { "TEXCOORDSIZE1_3", 0x00C00000 }, { "TEXCOORDSIZE1_4", 0x03000000 },
    { "TEXCOORDSIZE1_5", 0x0C000000 }, { "TEXCOORDSIZE1_6", 0x30000000 }, { "TEXCOORDSIZE1_7", 0xC0000000 },
    { "TEXCOORDSIZE2_0", 0 }, { "TEXCOORDSIZE2_1", 0 }, { "TEXCOORDSIZE2_2", 0 }, { "TEXCOORDSIZE2_3", 0 },
    { "TEXCOORDSIZE2_4", 0 }, { "TEXCOORDSIZE2_5", 0 }, { "TEXCOORDSIZE2_6", 0 }, { "TEXCOORDSIZE2_7", 0 },
    { "TEXCOORDSIZE3_0", 65536 }, { "TEXCOORDSIZE3_1", 262144 }, { "TEXCOORDSIZE3_2", 0x00100000 },
    { "TEXCOORDSIZE3_3", 0x00400000 }, { "TEXCOORDSIZE3_4", 0x01000000 }, { "TEXCOORDSIZE3_5", 0x04000000 },
    { "TEXCOORDSIZE3_6", 0x10000000 }, { "TEXCOORDSIZE3_7", 0x40000000 }, { "TEXCOORDSIZE4_0", 131072 },
    { "TEXCOORDSIZE4_1", 524288 }, { "TEXCOORDSIZE4_2", 0x00200000 }, { "TEXCOORDSIZE4_3", 0x00800000 },
    { "TEXCOORDSIZE4_4", 0x02000000 }, { "TEXCOORDSIZE4_5", 0x08000000 }, { "TEXCOORDSIZE4_6", 0x20000000 },
    { "TEXCOORDSIZE4_7", 0x80000000 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9LighttypeValues[] = {
    { "POINT", 1 }, { "SPOT", 2 }, { "DIRECTIONAL", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9PixelshaderValues[] = {
    { "NULL", 0 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9AddressuValues[] = {
    { "CLAMP", 3 }, { "WRAP", 1 }, { "MIRROR", 2 }, { "BORDER", 4 }, { "MIRRORONCE", 5 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9MagfilterValues[] = {
    { "POINT", 1 }, { "NONE", 0 }, { "LINEAR", 2 }, { "ANISOTROPIC", 3 }, { "PYRAMIDALQUAD", 6 },
    { "GAUSSIANQUAD", 7 }, { "MIN_MAG_MIP_POINT", 1 }, { "MIN_MAG_POINT_MIP_LINEAR", 1 },
    { "MIN_POINT_MAG_LINEAR_MIP_POINT", 2 }, { "MIN_POINT_MAG_MIP_LINEAR", 2 }, { "MIN_LINEAR_MAG_MIP_POINT", 1 },
    { "MIN_LINEAR_MAG_POINT_MIP_LINEAR", 1 }, { "MIN_MAG_LINEAR_MIP_POINT", 2 }, { "MIN_MAG_MIP_LINEAR", 2 },
    { "ANISOTROPIC", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9MinfilterValues[] = {
    { "POINT", 1 }, { "NONE", 0 }, { "LINEAR", 2 }, { "ANISOTROPIC", 3 }, { "PYRAMIDALQUAD", 6 },
    { "GAUSSIANQUAD", 7 }, { "MIN_MAG_MIP_POINT", 1 }, { "MIN_MAG_POINT_MIP_LINEAR", 1 },
    { "MIN_POINT_MAG_LINEAR_MIP_POINT", 1 }, { "MIN_POINT_MAG_MIP_LINEAR", 1 }, { "MIN_LINEAR_MAG_MIP_POINT", 2 },
    { "MIN_LINEAR_MAG_POINT_MIP_LINEAR", 2 }, { "MIN_MAG_LINEAR_MIP_POINT", 2 }, { "MIN_MAG_MIP_LINEAR", 2 },
    { "ANISOTROPIC", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9MipfilterValues[] = {
    { "POINT", 1 }, { "NONE", 0 }, { "LINEAR", 2 }, { "ANISOTROPIC", 3 }, { "PYRAMIDALQUAD", 6 },
    { "GAUSSIANQUAD", 7 }, { "MIN_MAG_MIP_POINT", 1 }, { "MIN_MAG_POINT_MIP_LINEAR", 2 },
    { "MIN_POINT_MAG_LINEAR_MIP_POINT", 1 }, { "MIN_POINT_MAG_MIP_LINEAR", 2 }, { "MIN_LINEAR_MAG_MIP_POINT", 1 },
    { "MIN_LINEAR_MAG_POINT_MIP_LINEAR", 2 }, { "MIN_MAG_LINEAR_MIP_POINT", 1 }, { "MIN_MAG_MIP_LINEAR", 2 },
    { "ANISOTROPIC", 3 }, { nullptr, 0 },
};

static const HC_FX_ENUM HcFx9MaxanisotropyValues[] = {
    { " ", 1 }, { nullptr, 0 },
};

static const HC_FX9_STATE HcFx9States[] = {
    { "ZENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000007, HcFx9ZenableValues },
    { "FILLMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000008, HcFx9FillmodeValues },
    { "SHADEMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000009, HcFx9ShademodeValues },
    { "ZWRITEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100000E, HcFx9ZwriteenableValues },
    { "ALPHATESTENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100000F, HcFx9ZwriteenableValues },
    { "LASTPIXEL", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000010, HcFx9ZwriteenableValues },
    { "SRCBLEND", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000013, HcFx9SrcblendValues },
    { "DESTBLEND", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000014, HcFx9SrcblendValues },
    { "CULLMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000016, HcFx9CullmodeValues },
    { "ZFUNC", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000017, HcFx9ZfuncValues },
    { "ALPHAREF", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000018, nullptr },
    { "ALPHAFUNC", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000019, HcFx9ZfuncValues },
    { "DITHERENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100001A, HcFx9ZwriteenableValues },
    { "ALPHABLENDENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100001B, HcFx9ZwriteenableValues },
    { "FOGENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100001C, HcFx9ZwriteenableValues },
    { "SPECULARENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100001D, HcFx9ZwriteenableValues },
    { "FOGCOLOR", HcFx9StateDword, TRUE, 1, 1, 1, 0x01000022, nullptr },
    { "FOGTABLEMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000023, HcFx9FogtablemodeValues },
    { "FOGSTART", HcFx9StateFloat, FALSE, 1, 1, 1, 0x01000024, nullptr },
    { "FOGEND", HcFx9StateFloat, FALSE, 1, 1, 1, 0x01000025, nullptr },
    { "FOGDENSITY", HcFx9StateFloat, FALSE, 1, 1, 1, 0x01000026, nullptr },
    { "RANGEFOGENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000030, HcFx9ZwriteenableValues },
    { "STENCILENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000034, HcFx9ZwriteenableValues },
    { "STENCILFAIL", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000035, HcFx9StencilfailValues },
    { "STENCILZFAIL", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000036, HcFx9StencilfailValues },
    { "STENCILPASS", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000037, HcFx9StencilfailValues },
    { "STENCILFUNC", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000038, HcFx9ZfuncValues },
    { "STENCILREF", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000039, nullptr },
    { "STENCILMASK", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100003A, nullptr },
    { "STENCILWRITEMASK", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100003B, nullptr },
    { "TEXTUREFACTOR", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100003C, nullptr },
    { "WRAP0", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000080, HcFx9Wrap0Values },
    { "WRAP1", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000081, HcFx9Wrap0Values },
    { "WRAP2", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000082, HcFx9Wrap0Values },
    { "WRAP3", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000083, HcFx9Wrap0Values },
    { "WRAP4", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000084, HcFx9Wrap0Values },
    { "WRAP5", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000085, HcFx9Wrap0Values },
    { "WRAP6", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000086, HcFx9Wrap0Values },
    { "WRAP7", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000087, HcFx9Wrap0Values },
    { "WRAP8", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C6, HcFx9Wrap0Values },
    { "WRAP9", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C7, HcFx9Wrap0Values },
    { "WRAP10", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C8, HcFx9Wrap0Values },
    { "WRAP11", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C9, HcFx9Wrap0Values },
    { "WRAP12", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CA, HcFx9Wrap0Values },
    { "WRAP13", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CB, HcFx9Wrap0Values },
    { "WRAP14", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CC, HcFx9Wrap0Values },
    { "WRAP15", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CD, HcFx9Wrap0Values },
    { "CLIPPING", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000088, HcFx9ZwriteenableValues },
    { "LIGHTING", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000089, HcFx9ZwriteenableValues },
    { "AMBIENT", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100008B, nullptr },
    { "FOGVERTEXMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100008C, HcFx9FogtablemodeValues },
    { "COLORVERTEX", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100008D, HcFx9ZwriteenableValues },
    { "LOCALVIEWER", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100008E, HcFx9ZwriteenableValues },
    { "NORMALIZENORMALS", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100008F, HcFx9ZwriteenableValues },
    { "DIFFUSEMATERIALSOURCE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000091, HcFx9DiffusematerialsourceValues },
    { "SPECULARMATERIALSOURCE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000092, HcFx9DiffusematerialsourceValues },
    { "AMBIENTMATERIALSOURCE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000093, HcFx9DiffusematerialsourceValues },
    { "EMISSIVEMATERIALSOURCE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000094, HcFx9DiffusematerialsourceValues },
    { "VERTEXBLEND", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000097, HcFx9VertexblendValues },
    { "CLIPPLANEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000098, HcFx9ClipplaneenableValues },
    { "POINTSIZE", HcFx9StateFloat, FALSE, 1, 1, 1, 0x0100009A, nullptr },
    { "POINTSIZE_MIN", HcFx9StateFloat, FALSE, 1, 1, 1, 0x0100009B, nullptr },
    { "POINTSIZE_MAX", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000A6, nullptr },
    { "POINTSPRITEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100009C, HcFx9ZwriteenableValues },
    { "POINTSCALEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0100009D, HcFx9ZwriteenableValues },
    { "POINTSCALE_A", HcFx9StateFloat, FALSE, 1, 1, 1, 0x0100009E, nullptr },
    { "POINTSCALE_B", HcFx9StateFloat, FALSE, 1, 1, 1, 0x0100009F, nullptr },
    { "POINTSCALE_C", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000A0, nullptr },
    { "MULTISAMPLEANTIALIAS", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A1, HcFx9ZwriteenableValues },
    { "MULTISAMPLEMASK", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A2, nullptr },
    { "PATCHEDGESTYLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A3, HcFx9PatchedgestyleValues },
    { "DEBUGMONITORTOKEN", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A5, nullptr },
    { "INDEXEDVERTEXBLENDENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A7, HcFx9ZwriteenableValues },
    { "COLORWRITEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000A8, HcFx9ColorwriteenableValues },
    { "TWEENFACTOR", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000AA, nullptr },
    { "BLENDOP", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000AB, HcFx9BlendopValues },
    { "POSITIONDEGREE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000AC, HcFx9PositiondegreeValues },
    { "NORMALDEGREE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000AD, HcFx9PositiondegreeValues },
    { "SCISSORTESTENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000AE, HcFx9ZwriteenableValues },
    { "SLOPESCALEDEPTHBIAS", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000AF, nullptr },
    { "ANTIALIASEDLINEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000B0, HcFx9ZwriteenableValues },
    { "MINTESSELLATIONLEVEL", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B2, nullptr },
    { "MAXTESSELLATIONLEVEL", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B3, nullptr },
    { "ADAPTIVETESS_X", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B4, nullptr },
    { "ADAPTIVETESS_Y", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B5, nullptr },
    { "ADAPTIVETESS_Z", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B6, nullptr },
    { "ADAPTIVETESS_W", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000B7, nullptr },
    { "ENABLEADAPTIVETESSELLATION", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000B8, HcFx9ZwriteenableValues },
    { "TWOSIDEDSTENCILMODE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000B9, HcFx9ZwriteenableValues },
    { "CCW_STENCILFAIL", HcFx9StateDword, FALSE, 1, 1, 1, 0x01000035, HcFx9StencilfailValues },
    { "CCW_STENCILZFAIL", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000BB, HcFx9StencilfailValues },
    { "CCW_STENCILPASS", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000BC, HcFx9StencilfailValues },
    { "CCW_STENCILFUNC", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000BD, HcFx9ZfuncValues },
    { "COLORWRITEENABLE1", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000BE, HcFx9ColorwriteenableValues },
    { "COLORWRITEENABLE2", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000BF, HcFx9ColorwriteenableValues },
    { "COLORWRITEENABLE3", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C0, HcFx9ColorwriteenableValues },
    { "BLENDFACTOR", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C1, nullptr },
    { "SRGBWRITEENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000C2, HcFx9ZwriteenableValues },
    { "DEPTHBIAS", HcFx9StateFloat, FALSE, 1, 1, 1, 0x010000C3, nullptr },
    { "SEPARATEALPHABLENDENABLE", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CE, HcFx9ZwriteenableValues },
    { "SRCBLENDALPHA", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000CF, HcFx9SrcblendalphaValues },
    { "DESTBLENDALPHA", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000D0, HcFx9SrcblendalphaValues },
    { "BLENDOPALPHA", HcFx9StateDword, FALSE, 1, 1, 1, 0x010000AB, HcFx9BlendopValues },
    { "COLOROP", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000001, HcFx9ColoropValues },
    { "COLORARG0", HcFx9StateDword, FALSE, 1, 1, 8, 0x0200001A, HcFx9Colorarg0Values },
    { "COLORARG1", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000002, HcFx9Colorarg0Values },
    { "COLORARG2", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000003, HcFx9Colorarg0Values },
    { "ALPHAOP", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000004, HcFx9ColoropValues },
    { "ALPHAARG0", HcFx9StateDword, FALSE, 1, 1, 8, 0x0200001B, HcFx9Colorarg0Values },
    { "ALPHAARG1", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000005, HcFx9Colorarg0Values },
    { "ALPHAARG2", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000006, HcFx9Colorarg0Values },
    { "RESULTARG", HcFx9StateDword, FALSE, 1, 1, 8, 0x0200001C, HcFx9Colorarg0Values },
    { "BUMPENVMAT00", HcFx9StateFloat, FALSE, 1, 1, 8, 0x02000007, nullptr },
    { "BUMPENVMAT01", HcFx9StateFloat, FALSE, 1, 1, 8, 0x02000008, nullptr },
    { "BUMPENVMAT10", HcFx9StateFloat, FALSE, 1, 1, 8, 0x02000009, nullptr },
    { "BUMPENVMAT11", HcFx9StateFloat, FALSE, 1, 1, 8, 0x0200000A, nullptr },
    { "TEXCOORDINDEX", HcFx9StateDword, FALSE, 1, 1, 8, 0x0200000B, HcFx9TexcoordindexValues },
    { "BUMPENVLSCALE", HcFx9StateFloat, FALSE, 1, 1, 8, 0x02000016, nullptr },
    { "BUMPENVLOFFSET", HcFx9StateFloat, FALSE, 1, 1, 8, 0x02000017, nullptr },
    { "TEXTURETRANSFORMFLAGS", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000018, HcFx9TexturetransformflagsValues },
    { "CONSTANT", HcFx9StateDword, FALSE, 1, 1, 8, 0x02000020, nullptr },
    { "PATCHSEGMENTS", HcFx9StateFloat, FALSE, 1, 1, 1, 0x04000000, nullptr },
    { "FVF", HcFx9StateDword, TRUE, 1, 1, 1, 0x05000000, HcFx9FvfValues },
    { "PROJECTIONTRANSFORM", HcFx9StateFloat, FALSE, 4, 4, 1, 0x06000000, nullptr },
    { "VIEWTRANSFORM", HcFx9StateFloat, FALSE, 4, 4, 1, 0x06000001, nullptr },
    { "WORLDTRANSFORM", HcFx9StateFloat, FALSE, 4, 4, 256, 0x06000002, nullptr },
    { "TEXTURETRANSFORM", HcFx9StateFloat, FALSE, 4, 4, 8, 0x06000003, nullptr },
    { "MATERIALDIFFUSE", HcFx9StateFloat, FALSE, 1, 4, 1, 0x07000000, nullptr },
    { "MATERIALAMBIENT", HcFx9StateFloat, FALSE, 1, 4, 1, 0x07000001, nullptr },
    { "MATERIALSPECULAR", HcFx9StateFloat, FALSE, 1, 4, 1, 0x07000002, nullptr },
    { "MATERIALEMISSIVE", HcFx9StateFloat, FALSE, 1, 4, 1, 0x07000003, nullptr },
    { "MATERIALPOWER", HcFx9StateFloat, FALSE, 1, 1, 1, 0x07000004, nullptr },
    { "LIGHTTYPE", HcFx9StateDword, FALSE, 1, 1, 0, 0x08000000, HcFx9LighttypeValues },
    { "LIGHTDIFFUSE", HcFx9StateFloat, FALSE, 1, 4, 0, 0x08000001, nullptr },
    { "LIGHTSPECULAR", HcFx9StateFloat, FALSE, 1, 4, 0, 0x08000002, nullptr },
    { "LIGHTAMBIENT", HcFx9StateFloat, FALSE, 1, 4, 0, 0x08000003, nullptr },
    { "LIGHTPOSITION", HcFx9StateFloat, FALSE, 1, 3, 0, 0x08000004, nullptr },
    { "LIGHTDIRECTION", HcFx9StateFloat, FALSE, 1, 3, 0, 0x08000005, nullptr },
    { "LIGHTRANGE", HcFx9StateFloat, FALSE, 1, 1, 0, 0x08000006, nullptr },
    { "LIGHTFALLOFF", HcFx9StateFloat, FALSE, 1, 1, 0, 0x08000007, nullptr },
    { "LIGHTATTENUATION0", HcFx9StateFloat, FALSE, 1, 1, 0, 0x08000008, nullptr },
    { "LIGHTATTENUATION1", HcFx9StateFloat, FALSE, 1, 1, 0, 0x08000009, nullptr },
    { "LIGHTATTENUATION2", HcFx9StateFloat, FALSE, 1, 1, 0, 0x0800000A, nullptr },
    { "LIGHTTHETA", HcFx9StateFloat, FALSE, 1, 1, 0, 0x0800000B, nullptr },
    { "LIGHTPHI", HcFx9StateFloat, FALSE, 1, 1, 0, 0x0800000C, nullptr },
    { "LIGHTENABLE", HcFx9StateDword, FALSE, 1, 1, 0, 0x0800000D, HcFx9ZwriteenableValues },
    { "VERTEXSHADER", HcFx9StateVertexShader, FALSE, 1, 1, 1, 0x0A000000, HcFx9FvfValues },
    { "PIXELSHADER", HcFx9StatePixelShader, FALSE, 1, 1, 1, 0x0B000000, HcFx9PixelshaderValues },
    { "VERTEXSHADERCONSTANTF", HcFx9StateFloat, FALSE, 0, 0, 0, 0x0C000000, nullptr },
    { "VERTEXSHADERCONSTANTB", HcFx9StateBool, FALSE, 0, 0, 0, 0x0C010000, HcFx9ZwriteenableValues },
    { "VERTEXSHADERCONSTANTI", HcFx9StateInt, FALSE, 0, 0, 0, 0x0C020000, nullptr },
    { "VERTEXSHADERCONSTANT", HcFx9StateFloat, FALSE, 0, 0, 0, 0x0C000000, nullptr },
    { "VERTEXSHADERCONSTANT1", HcFx9StateFloat, FALSE, 1, 4, 0, 0x0C000001, nullptr },
    { "VERTEXSHADERCONSTANT2", HcFx9StateFloat, FALSE, 2, 4, 0, 0x0C000002, nullptr },
    { "VERTEXSHADERCONSTANT3", HcFx9StateFloat, FALSE, 3, 4, 0, 0x0C000003, nullptr },
    { "VERTEXSHADERCONSTANT4", HcFx9StateFloat, FALSE, 4, 4, 0, 0x0C000004, nullptr },
    { "PIXELSHADERCONSTANTF", HcFx9StateFloat, FALSE, 0, 0, 0, 0x0D000000, nullptr },
    { "PIXELSHADERCONSTANTB", HcFx9StateBool, FALSE, 0, 0, 0, 0x0D010000, HcFx9ZwriteenableValues },
    { "PIXELSHADERCONSTANTI", HcFx9StateInt, FALSE, 0, 0, 0, 0x0D020000, nullptr },
    { "PIXELSHADERCONSTANT", HcFx9StateFloat, FALSE, 0, 0, 0, 0x0D000000, nullptr },
    { "PIXELSHADERCONSTANT1", HcFx9StateFloat, FALSE, 1, 4, 0, 0x0D000001, nullptr },
    { "PIXELSHADERCONSTANT2", HcFx9StateFloat, FALSE, 2, 4, 0, 0x0D000002, nullptr },
    { "PIXELSHADERCONSTANT3", HcFx9StateFloat, FALSE, 3, 4, 0, 0x0D000003, nullptr },
    { "PIXELSHADERCONSTANT4", HcFx9StateFloat, FALSE, 4, 4, 0, 0x0D000004, nullptr },
    { "TEXTURE", HcFx9StateTexture, FALSE, 1, 1, 261, 0x09000000, HcFx9PixelshaderValues },
    { "ADDRESSU", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000001, HcFx9AddressuValues },
    { "ADDRESSV", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000002, HcFx9AddressuValues },
    { "ADDRESSW", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000003, HcFx9AddressuValues },
    { "BORDERCOLOR", HcFx9StateDword, TRUE, 1, 1, 261, 0x03000004, nullptr },
    { "MAGFILTER", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000005, HcFx9MagfilterValues },
    { "MINFILTER", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000006, HcFx9MinfilterValues },
    { "MIPFILTER", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000007, HcFx9MipfilterValues },
    { "MIPMAPLODBIAS", HcFx9StateFloat, FALSE, 1, 1, 261, 0x03000008, nullptr },
    { "MAXMIPLEVEL", HcFx9StateDword, FALSE, 1, 1, 261, 0x03000009, nullptr },
    { "MAXANISOTROPY", HcFx9StateDword, FALSE, 1, 1, 261, 0x0300000A, nullptr },
    { "SRGBTEXTURE", HcFx9StateDword, FALSE, 1, 1, 261, 0x0300000B, HcFx9ZwriteenableValues },
    { "ELEMENTINDEX", HcFx9StateDword, FALSE, 1, 1, 261, 0x0300000C, nullptr },
    { "DMAPOFFSET", HcFx9StateDword, FALSE, 1, 1, 261, 0x0300000D, nullptr },
    { "SAMPLER", HcFx9StateSampler, FALSE, 1, 1, 261, 0x0F000000, HcFx9PixelshaderValues },
    { "STATEBLOCK", HcFx9StateBlock, FALSE, 1, 1, 1, 0x0E000000, HcFx9PixelshaderValues },
    { "$PRESHADER_VS", HcFx9StateVertexShader, FALSE, 1, 1, 1, 0x10000000, nullptr },
    { "$PRESHADER_PS", HcFx9StatePixelShader, FALSE, 1, 1, 1, 0x11000000, nullptr },
    { "FILTER", HcFx9StateDword, FALSE, 1, 1, 261, 0x00000000, nullptr },
    { "MIPLODBIAS", HcFx9StateFloat, FALSE, 1, 1, 261, 0x03000008, nullptr },
};

static const HC_FX9_STATE HcFx9SamplerStates[] = {
    { "TEXTURE", HcFx9StateTexture, FALSE, 1, 1, 1, 0x09000000, HcFx9PixelshaderValues },
    { "ADDRESSU", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000001, HcFx9AddressuValues },
    { "ADDRESSV", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000002, HcFx9AddressuValues },
    { "ADDRESSW", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000003, HcFx9AddressuValues },
    { "BORDERCOLOR", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000004, nullptr },
    { "MAGFILTER", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000005, HcFx9MagfilterValues },
    { "MINFILTER", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000006, HcFx9MinfilterValues },
    { "MIPFILTER", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000007, HcFx9MipfilterValues },
    { "MIPMAPLODBIAS", HcFx9StateFloat, FALSE, 1, 1, 1, 0x03000008, nullptr },
    { "MAXMIPLEVEL", HcFx9StateDword, FALSE, 1, 1, 1, 0x03000009, nullptr },
    { "MAXANISOTROPY", HcFx9StateDword, FALSE, 1, 1, 1, 0x0300000A, HcFx9MaxanisotropyValues },
    { "SRGBTEXTURE", HcFx9StateDword, FALSE, 1, 1, 1, 0x0300000B, HcFx9ZwriteenableValues },
    { "ELEMENTINDEX", HcFx9StateDword, FALSE, 1, 1, 1, 0x0300000C, nullptr },
    { "DMAPOFFSET", HcFx9StateDword, FALSE, 1, 1, 1, 0x0300000D, nullptr },
    { "FILTER", HcFx9StateDword, FALSE, 1, 1, 1, 0x00000000, nullptr },
    { "MIPLODBIAS", HcFx9StateFloat, FALSE, 1, 1, 1, 0x03000008, nullptr },
};

const HC_FX9_STATE*
HcFx9FindState(
    _In_ const std::string& Name,
    _In_ BOOL Sampler,
    _Out_ UINT* Number)
{
    const HC_FX9_STATE* Found = nullptr;

    *Number = 0;
    if (Sampler)
    {
        for (const HC_FX9_STATE& State : HcFx9SamplerStates)
        {
            if (_stricmp(State.Name, Name.c_str()) == 0)
            {
                Found = &State;
                break;
            }
        }
        if (Found == nullptr)
            return nullptr;
    }

    /* The binary numbers a state by its place in the pass table */
    for (UINT Index = 0; Index < ARRAYSIZE(HcFx9States); Index++)
    {
        if (_stricmp(HcFx9States[Index].Name, Name.c_str()) == 0)
        {
            *Number = Index;
            return Found != nullptr ? Found : &HcFx9States[Index];
        }
    }
    return nullptr;
}

const HC_FX9_STATE*
HcFx9StateByNumber(
    _In_ UINT Number)
{
    return Number < ARRAYSIZE(HcFx9States) ? &HcFx9States[Number] : nullptr;
}

BOOL
HcFx9FindEnum(
    _In_ const HC_FX9_STATE* State,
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
