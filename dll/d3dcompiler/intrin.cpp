/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Intrinsic functions and object methods: argument checks and result types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "parse.hpp"

/* How an intrinsic picks its argument and result types */
enum HC_SIG
{
    HcSigFloatUnary,
    HcSigNumericUnary,
    HcSigFloatBinary,
    HcSigNumericBinary,
    HcSigFloatTernary,
    HcSigNumericTernary,
    HcSigSign,
    HcSigPredicate,
    HcSigReduce,
    HcSigDot,
    HcSigLength,
    HcSigDistance,
    HcSigNormalize,
    HcSigCross,
    HcSigReflect,
    HcSigRefract,
    HcSigMul,
    HcSigTranspose,
    HcSigDeterminant,
    HcSigReinterpret,
    HcSigBits,
    HcSigF32ToF16,
    HcSigF16ToF32,
    HcSigClip,
    HcSigSinCos,
    HcSigModf,
    HcSigLit,
    HcSigDst,
    HcSigColor,
    HcSigMsad,
    HcSigBarrier,
    HcSigInterlocked,
    HcSigInterlockedCompare,
    HcSigTexture,
    HcSigRasterizer,
    HcSigNonUniform,
};

struct HC_INTRINSIC_ENTRY
{
    PCSTR Name;
    HC_INTRINSIC Id;
    HC_SIG Sig;
    UCHAR MinArgs;
    UCHAR MaxArgs;
};

static const HC_INTRINSIC_ENTRY HcIntrinsics[] = {
    { "abs", HcIntrinsicAbs, HcSigNumericUnary, 1, 1 },
    { "acos", HcIntrinsicAcos, HcSigFloatUnary, 1, 1 },
    { "all", HcIntrinsicAll, HcSigReduce, 1, 1 },
    { "any", HcIntrinsicAny, HcSigReduce, 1, 1 },
    { "asfloat", HcIntrinsicAsFloat, HcSigReinterpret, 1, 1 },
    { "asint", HcIntrinsicAsInt, HcSigReinterpret, 1, 1 },
    { "asuint", HcIntrinsicAsUint, HcSigReinterpret, 1, 3 },
    { "asdouble", HcIntrinsicAsDouble, HcSigReinterpret, 2, 2 },
    { "asin", HcIntrinsicAsin, HcSigFloatUnary, 1, 1 },
    { "atan", HcIntrinsicAtan, HcSigFloatUnary, 1, 1 },
    { "atan2", HcIntrinsicAtan2, HcSigFloatBinary, 2, 2 },
    { "ceil", HcIntrinsicCeil, HcSigFloatUnary, 1, 1 },
    { "clamp", HcIntrinsicClamp, HcSigNumericTernary, 3, 3 },
    { "clip", HcIntrinsicClip, HcSigClip, 1, 1 },
    { "cos", HcIntrinsicCos, HcSigFloatUnary, 1, 1 },
    { "cosh", HcIntrinsicCosh, HcSigFloatUnary, 1, 1 },
    { "countbits", HcIntrinsicCountBits, HcSigBits, 1, 1 },
    { "cross", HcIntrinsicCross, HcSigCross, 2, 2 },
    { "D3DCOLORtoUBYTE4", HcIntrinsicD3DColorToUbyte4, HcSigColor, 1, 1 },
    { "ddx", HcIntrinsicDdx, HcSigFloatUnary, 1, 1 },
    { "ddx_coarse", HcIntrinsicDdxCoarse, HcSigFloatUnary, 1, 1 },
    { "ddx_fine", HcIntrinsicDdxFine, HcSigFloatUnary, 1, 1 },
    { "ddy", HcIntrinsicDdy, HcSigFloatUnary, 1, 1 },
    { "ddy_coarse", HcIntrinsicDdyCoarse, HcSigFloatUnary, 1, 1 },
    { "ddy_fine", HcIntrinsicDdyFine, HcSigFloatUnary, 1, 1 },
    { "degrees", HcIntrinsicDegrees, HcSigFloatUnary, 1, 1 },
    { "determinant", HcIntrinsicDeterminant, HcSigDeterminant, 1, 1 },
    { "distance", HcIntrinsicDistance, HcSigDistance, 2, 2 },
    { "dot", HcIntrinsicDot, HcSigDot, 2, 2 },
    { "dst", HcIntrinsicDst, HcSigDst, 2, 2 },
    { "exp", HcIntrinsicExp, HcSigFloatUnary, 1, 1 },
    { "exp2", HcIntrinsicExp2, HcSigFloatUnary, 1, 1 },
    { "f16tof32", HcIntrinsicF16ToF32, HcSigF16ToF32, 1, 1 },
    { "f32tof16", HcIntrinsicF32ToF16, HcSigF32ToF16, 1, 1 },
    { "faceforward", HcIntrinsicFaceForward, HcSigFloatTernary, 3, 3 },
    { "firstbithigh", HcIntrinsicFirstBitHigh, HcSigBits, 1, 1 },
    { "firstbitlow", HcIntrinsicFirstBitLow, HcSigBits, 1, 1 },
    { "floor", HcIntrinsicFloor, HcSigFloatUnary, 1, 1 },
    { "fma", HcIntrinsicFma, HcSigFloatTernary, 3, 3 },
    { "fmod", HcIntrinsicFmod, HcSigFloatBinary, 2, 2 },
    { "frac", HcIntrinsicFrac, HcSigFloatUnary, 1, 1 },
    { "frexp", HcIntrinsicFrexp, HcSigModf, 2, 2 },
    { "fwidth", HcIntrinsicFwidth, HcSigFloatUnary, 1, 1 },
    { "isfinite", HcIntrinsicIsFinite, HcSigPredicate, 1, 1 },
    { "isinf", HcIntrinsicIsInf, HcSigPredicate, 1, 1 },
    { "isnan", HcIntrinsicIsNan, HcSigPredicate, 1, 1 },
    { "ldexp", HcIntrinsicLdexp, HcSigFloatBinary, 2, 2 },
    { "length", HcIntrinsicLength, HcSigLength, 1, 1 },
    { "lerp", HcIntrinsicLerp, HcSigFloatTernary, 3, 3 },
    { "lit", HcIntrinsicLit, HcSigLit, 3, 3 },
    { "log", HcIntrinsicLog, HcSigFloatUnary, 1, 1 },
    { "log10", HcIntrinsicLog10, HcSigFloatUnary, 1, 1 },
    { "log2", HcIntrinsicLog2, HcSigFloatUnary, 1, 1 },
    { "mad", HcIntrinsicMad, HcSigNumericTernary, 3, 3 },
    { "max", HcIntrinsicMax, HcSigNumericBinary, 2, 2 },
    { "min", HcIntrinsicMin, HcSigNumericBinary, 2, 2 },
    { "modf", HcIntrinsicModf, HcSigModf, 2, 2 },
    { "msad4", HcIntrinsicMsad4, HcSigMsad, 3, 3 },
    { "mul", HcIntrinsicMul, HcSigMul, 2, 2 },
    { "NonUniformResourceIndex", HcIntrinsicNonUniformResourceIndex, HcSigNonUniform, 1, 1 },
    { "normalize", HcIntrinsicNormalize, HcSigNormalize, 1, 1 },
    { "pow", HcIntrinsicPow, HcSigFloatBinary, 2, 2 },
    { "radians", HcIntrinsicRadians, HcSigFloatUnary, 1, 1 },
    { "rcp", HcIntrinsicRcp, HcSigFloatUnary, 1, 1 },
    { "reflect", HcIntrinsicReflect, HcSigReflect, 2, 2 },
    { "refract", HcIntrinsicRefract, HcSigRefract, 3, 3 },
    { "reversebits", HcIntrinsicReverseBits, HcSigBits, 1, 1 },
    { "round", HcIntrinsicRound, HcSigFloatUnary, 1, 1 },
    { "rsqrt", HcIntrinsicRsqrt, HcSigFloatUnary, 1, 1 },
    { "saturate", HcIntrinsicSaturate, HcSigFloatUnary, 1, 1 },
    { "sign", HcIntrinsicSign, HcSigSign, 1, 1 },
    { "sin", HcIntrinsicSin, HcSigFloatUnary, 1, 1 },
    { "sincos", HcIntrinsicSinCos, HcSigSinCos, 3, 3 },
    { "sinh", HcIntrinsicSinh, HcSigFloatUnary, 1, 1 },
    { "smoothstep", HcIntrinsicSmoothStep, HcSigFloatTernary, 3, 3 },
    { "sqrt", HcIntrinsicSqrt, HcSigFloatUnary, 1, 1 },
    { "step", HcIntrinsicStep, HcSigFloatBinary, 2, 2 },
    { "tan", HcIntrinsicTan, HcSigFloatUnary, 1, 1 },
    { "tanh", HcIntrinsicTanh, HcSigFloatUnary, 1, 1 },
    { "transpose", HcIntrinsicTranspose, HcSigTranspose, 1, 1 },
    { "trunc", HcIntrinsicTrunc, HcSigFloatUnary, 1, 1 },
    { "AllMemoryBarrier", HcIntrinsicAllMemoryBarrier, HcSigBarrier, 0, 0 },
    { "AllMemoryBarrierWithGroupSync", HcIntrinsicAllMemoryBarrierWithGroupSync, HcSigBarrier, 0, 0 },
    { "DeviceMemoryBarrier", HcIntrinsicDeviceMemoryBarrier, HcSigBarrier, 0, 0 },
    { "DeviceMemoryBarrierWithGroupSync", HcIntrinsicDeviceMemoryBarrierWithGroupSync, HcSigBarrier, 0, 0 },
    { "GroupMemoryBarrier", HcIntrinsicGroupMemoryBarrier, HcSigBarrier, 0, 0 },
    { "GroupMemoryBarrierWithGroupSync", HcIntrinsicGroupMemoryBarrierWithGroupSync, HcSigBarrier, 0, 0 },
    { "InterlockedAdd", HcIntrinsicInterlockedAdd, HcSigInterlocked, 2, 3 },
    { "InterlockedAnd", HcIntrinsicInterlockedAnd, HcSigInterlocked, 2, 3 },
    { "InterlockedCompareExchange", HcIntrinsicInterlockedCompareExchange, HcSigInterlockedCompare, 4, 4 },
    { "InterlockedCompareStore", HcIntrinsicInterlockedCompareStore, HcSigInterlockedCompare, 3, 3 },
    { "InterlockedExchange", HcIntrinsicInterlockedExchange, HcSigInterlocked, 3, 3 },
    { "InterlockedMax", HcIntrinsicInterlockedMax, HcSigInterlocked, 2, 3 },
    { "InterlockedMin", HcIntrinsicInterlockedMin, HcSigInterlocked, 2, 3 },
    { "InterlockedOr", HcIntrinsicInterlockedOr, HcSigInterlocked, 2, 3 },
    { "InterlockedXor", HcIntrinsicInterlockedXor, HcSigInterlocked, 2, 3 },
    { "tex1D", HcIntrinsicTex1D, HcSigTexture, 2, 4 },
    { "tex1Dbias", HcIntrinsicTex1DBias, HcSigTexture, 2, 2 },
    { "tex1Dgrad", HcIntrinsicTex1DGrad, HcSigTexture, 4, 4 },
    { "tex1Dlod", HcIntrinsicTex1DLod, HcSigTexture, 2, 2 },
    { "tex1Dproj", HcIntrinsicTex1DProj, HcSigTexture, 2, 2 },
    { "tex2D", HcIntrinsicTex2D, HcSigTexture, 2, 4 },
    { "tex2Dbias", HcIntrinsicTex2DBias, HcSigTexture, 2, 2 },
    { "tex2Dgrad", HcIntrinsicTex2DGrad, HcSigTexture, 4, 4 },
    { "tex2Dlod", HcIntrinsicTex2DLod, HcSigTexture, 2, 2 },
    { "tex2Dproj", HcIntrinsicTex2DProj, HcSigTexture, 2, 2 },
    { "tex3D", HcIntrinsicTex3D, HcSigTexture, 2, 4 },
    { "tex3Dbias", HcIntrinsicTex3DBias, HcSigTexture, 2, 2 },
    { "tex3Dgrad", HcIntrinsicTex3DGrad, HcSigTexture, 4, 4 },
    { "tex3Dlod", HcIntrinsicTex3DLod, HcSigTexture, 2, 2 },
    { "tex3Dproj", HcIntrinsicTex3DProj, HcSigTexture, 2, 2 },
    { "texCUBE", HcIntrinsicTexCube, HcSigTexture, 2, 4 },
    { "texCUBEbias", HcIntrinsicTexCubeBias, HcSigTexture, 2, 2 },
    { "texCUBEgrad", HcIntrinsicTexCubeGrad, HcSigTexture, 4, 4 },
    { "texCUBElod", HcIntrinsicTexCubeLod, HcSigTexture, 2, 2 },
    { "texCUBEproj", HcIntrinsicTexCubeProj, HcSigTexture, 2, 2 },
    { "GetRenderTargetSampleCount", HcIntrinsicGetRenderTargetSampleCount, HcSigRasterizer, 0, 0 },
    { "GetRenderTargetSamplePosition", HcIntrinsicGetRenderTargetSamplePosition, HcSigRasterizer, 1, 1 },
};

static VOID
HcNoMatch(
    _Inout_ HcParser& Parser,
    _In_ const HC_LOCATION& Location,
    _In_z_ PCSTR Name,
    _In_ UINT Count);

/* Common shape and kind of numeric arguments; NULL with an error reported when they do not fit */
static const HC_TYPE*
HcUnifyArgs(
    _Inout_ HcParser& Parser,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ UINT Count,
    _In_ const HC_LOCATION& Location,
    _In_z_ PCSTR Name)
{
    const HC_TYPE* Common = nullptr;
    BOOL Truncated = FALSE;

    for (UINT Index = 0; Index < Count; Index++)
    {
        const HC_TYPE* Type = Args[Index]->Type;
        const HC_TYPE* Next;

        if (!HcIsNumeric(Type))
        {
            HcNoMatch(Parser, Location, Name, (UINT)Args.size());
            return nullptr;
        }

        if (Common == nullptr)
        {
            Common = Type;
            continue;
        }

        if (HcComponentCount(Common) > 1 && HcComponentCount(Type) > 1 &&
            (Common->Rows != Type->Rows || Common->Columns != Type->Columns))
        {
            Truncated = TRUE;
        }

        Next = Parser.ArithmeticType(Common, Type, Location, Name, FALSE);
        if (Next == nullptr)
        {
            HcNoMatch(Parser, Location, Name, (UINT)Args.size());
            return nullptr;
        }
        Common = Next;
    }

    if (Truncated)
        Parser.Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Name);

    return Common;
}

static const HC_TYPE*
HcFloatOf(
    _Inout_ HcParser& Parser,
    _In_ const HC_TYPE* Type)
{
    if (HcIsFloatBase(Type->Base))
        return Type;
    return Parser.Program.WithBase(Type, HcBaseFloat);
}

/*
 * Overloads listed after X3013 when no intrinsic overload matches. Parameters are separated by commas and
 * overloads by semicolons; a letter names a list of types (see HcTypeList) and .S appends S to each of them,
 * =T is the type T as written, and out and a trailing name are printed as they are.
 */
static const struct
{
    PCSTR Name;
    PCSTR Forms;
} HcCandidates[] = {
    { "abs", "N" },
    { "acos", "F" },
    { "all", "B" },
    { "any", "B" },
    { "asfloat", "X" },
    { "asint", "X" },
    { "asuint", "=double,out =uint x,out =uint y;X" },
    { "asdouble", "=uint,=uint" },
    { "asin", "F" },
    { "atan", "F" },
    { "atan2", "F,F" },
    { "ceil", "F" },
    { "clamp", "N,N,N" },
    { "clip", "H" },
    { "cos", "F" },
    { "cosh", "F" },
    { "countbits", "=uint" },
    { "cross", "F.3,F.3" },
    { "D3DCOLORtoUBYTE4", "H.4" },
    { "ddx", "F" },
    { "ddx_coarse", "F" },
    { "ddx_fine", "F" },
    { "ddy", "F" },
    { "ddy_coarse", "F" },
    { "ddy_fine", "F" },
    { "degrees", "F" },
    { "determinant", "F.NxN" },
    { "distance", "F.M,F.M" },
    { "dot", "N.M,N.M" },
    { "dst", "N.4,N.4" },
    { "exp", "F" },
    { "exp2", "F" },
    { "f16tof32", "=uint" },
    { "f32tof16", "F" },
    { "faceforward", "F.M,F.M,F.M" },
    { "firstbithigh", "I" },
    { "firstbitlow", "=uint" },
    { "floor", "F" },
    { "fma", "=double,=double,=double" },
    { "fmod", "F,F" },
    { "frac", "F" },
    { "frexp", "H,out H exp" },
    { "fwidth", "F" },
    { "isfinite", "H" },
    { "isinf", "H" },
    { "isnan", "H" },
    { "ldexp", "F,F" },
    { "length", "F.M" },
    { "lerp", "F,F,F" },
    { "lit", "F,F,F" },
    { "log", "F" },
    { "log10", "F" },
    { "log2", "F" },
    { "mad", "N,N,N" },
    { "max", "N,N" },
    { "min", "N,N" },
    { "modf", "F,out F ip" },
    { "msad4", "=uint,=uint2,=uint4" },
    { "mul", "N,N;N,N.K;N,N.LxK;N.M,N;N.M,N.M;N.M,N.MxK;N.NxM,N;N.NxM,N.M;N.NxM,N.MxK" },
    { "NonUniformResourceIndex", "B" },
    { "normalize", "F.M" },
    { "pow", "F,F" },
    { "radians", "F" },
    { "rcp", "D" },
    { "reflect", "F.M,F.M" },
    { "refract", "F.M,F.M,H" },
    { "reversebits", "=uint" },
    { "round", "F" },
    { "rsqrt", "F" },
    { "saturate", "D" },
    { "sign", "N" },
    { "sin", "F" },
    { "sincos", "F,out F s,out F c" },
    { "sinh", "F" },
    { "smoothstep", "F,F,F" },
    { "sqrt", "F" },
    { "step", "F,F" },
    { "tan", "F" },
    { "tanh", "F" },
    { "transpose", "B.NxM" },
    { "trunc", "F" },
    { "AllMemoryBarrier", "" },
    { "AllMemoryBarrierWithGroupSync", "" },
    { "DeviceMemoryBarrier", "" },
    { "DeviceMemoryBarrierWithGroupSync", "" },
    { "GroupMemoryBarrier", "" },
    { "GroupMemoryBarrierWithGroupSync", "" },
    { "InterlockedAdd", "I,=uint;I,=uint,out I original" },
    { "InterlockedAnd", "I,=uint;I,=uint,out I original" },
    { "InterlockedCompareExchange", "I,=uint,=uint,out I original" },
    { "InterlockedCompareStore", "I,=uint,=uint" },
    { "InterlockedExchange", "X,X,out X original" },
    { "InterlockedMax", "I,I;I,I,out I original" },
    { "InterlockedMin", "I,I;I,I,out I original" },
    { "InterlockedOr", "I,=uint;I,=uint,out I original" },
    { "InterlockedXor", "I,=uint;I,=uint,out I original" },
    { "tex1D", "=sampler1D,F;=sampler1D,F.1,F.1,F.1" },
    { "tex1Dbias", "=sampler1D,F.4" },
    { "tex1Dgrad", "=sampler1D,F.1,F.1,F.1" },
    { "tex1Dlod", "=sampler1D,F.4" },
    { "tex1Dproj", "=sampler1D,F.4" },
    { "tex2D", "=sampler2D,F.2;=sampler2D,F.2,F.2,F.2" },
    { "tex2Dbias", "=sampler2D,F.4" },
    { "tex2Dgrad", "=sampler2D,F.2,F.2,F.2" },
    { "tex2Dlod", "=sampler2D,F.4" },
    { "tex2Dproj", "=sampler2D,F.4" },
    { "tex3D", "=sampler3D,F.3;=sampler3D,F.3,F.3,F.3" },
    { "tex3Dbias", "=sampler3D,F.4" },
    { "tex3Dgrad", "=sampler3D,F.3,F.3,F.3" },
    { "tex3Dlod", "=sampler3D,F.4" },
    { "tex3Dproj", "=sampler3D,F.4" },
    { "texCUBE", "=samplerCUBE,F.3;=samplerCUBE,F.3,F.3,F.3" },
    { "texCUBEbias", "=samplerCUBE,F.4" },
    { "texCUBEgrad", "=samplerCUBE,F.3,F.3,F.3" },
    { "texCUBElod", "=samplerCUBE,F.4" },
    { "texCUBEproj", "=samplerCUBE,F.4" },
    { "GetRenderTargetSampleCount", "" },
    { "GetRenderTargetSamplePosition", "=int" },
};

/* The type lists the candidate forms use */
static PCSTR
HcTypeList(
    _In_ CHAR Letter)
{
    switch (Letter)
    {
        case 'F':
            return "float|half|min10float|min16float";
        case 'D':
            return "float|half|double|min10float|min16float";
        case 'N':
            return "float|half|double|min10float|min16float|int|uint|min12int|min16int|min16uint";
        case 'B':
            return "float|half|double|min10float|min16float|int|uint|min12int|min16int|min16uint|bool";
        case 'I':
            return "int|uint";
        case 'H':
            return "float|half";
        case 'X':
            return "float|half|int|uint";
        default:
            return "";
    }
}

/* Spells out one parameter of a candidate form */
static std::string
HcCandidateParameter(
    _In_ const std::string& Text)
{
    std::string Rest = Text;
    std::string Result;
    std::string Name;
    std::string Suffix;
    size_t Space;

    if (Rest.compare(0, 4, "out ") == 0)
    {
        Result = "out ";
        Rest = Rest.substr(4);
    }
    Space = Rest.find(' ');
    if (Space != std::string::npos)
    {
        Name = Rest.substr(Space);
        Rest = Rest.substr(0, Space);
    }
    if (!Rest.empty() && Rest[0] == '=')
        return Result + Rest.substr(1) + Name;

    if (Rest.size() > 2 && Rest[1] == '.')
        Suffix = Rest.substr(2);

    std::string List = Rest.empty() ? "" : HcTypeList(Rest[0]);
    size_t Start = 0;

    for (;;)
    {
        size_t Bar = List.find('|', Start);

        Result += List.substr(Start, Bar == std::string::npos ? std::string::npos : Bar - Start) + Suffix;
        /* Before d3dcompiler_47 only the first type of each list is shown */
        if (Bar == std::string::npos || HcVersion.Number < 46)
            break;
        Result += "|";
        Start = Bar + 1;
    }
    return Result + Name;
}

/* Reports X3013 with the overloads of the intrinsic */
static VOID
HcNoMatch(
    _Inout_ HcParser& Parser,
    _In_ const HC_LOCATION& Location,
    _In_z_ PCSTR Name,
    _In_ UINT Count)
{
    if (HcVersion.Number == 43 && Count > 7)
    {
        Parser.Diag.Error(&Location, 3013, "'%s': intrinsic functions are limited to no more than 7 parameters (%u given)",
                          Name, Count);
        return;
    }
    if (HcVersion.Number < 46)
        Parser.Diag.Error(&Location, 3013, "'%s': intrinsic function does not take %u parameters", Name, Count);
    else
        Parser.Diag.Error(&Location, 3013, "'%s': no matching %u parameter intrinsic function", Name, Count);
    if (HcVersion.Number <= 34)
        return;
    for (const auto& Candidate : HcCandidates)
    {
        std::string Forms = Candidate.Forms;
        size_t Start = 0;

        if (strcmp(Candidate.Name, Name) != 0)
            continue;
        Parser.Diag.Error(&Location, 3013, HcVersion.Number <= 36 ? "Possible intrinsics are:" : "Possible intrinsic functions are:");
        for (;;)
        {
            size_t End = Forms.find(';', Start);
            std::string Form = Forms.substr(Start, End == std::string::npos ? std::string::npos : End - Start);
            std::string Line = std::string(Name) + "(";
            size_t Next = 0;

            while (!Form.empty() && Next != std::string::npos)
            {
                size_t Comma = Form.find(',', Next);

                if (Next != 0)
                    Line += ", ";
                Line += HcCandidateParameter(Form.substr(Next, Comma == std::string::npos ? std::string::npos : Comma - Next));
                Next = Comma == std::string::npos ? std::string::npos : Comma + 1;
            }
            Parser.Diag.Error(&Location, 3013, "    %s)", Line.c_str());
            if (End == std::string::npos)
                break;
            Start = End + 1;
        }
        return;
    }
}

/* Object methods the same way; an object shown under another name in the list is written Object=Shown */
static const struct
{
    PCSTR Object;
    PCSTR Method;
    PCSTR Forms;
} HcMethodCandidates[] = {
    { "AppendStructuredBuffer", "Append", "=<unknown>" },
    { "AppendStructuredBuffer", "GetDimensions", "out =uint count,out =uint stride" },
    { "Buffer", "GetDimensions", "out =uint width" },
    { "Buffer", "Load", "=int1;=int1,out =uint status" },
    { "ByteAddressBuffer", "GetDimensions", "out =uint width" },
    { "ByteAddressBuffer", "Load", "=uint;=uint,out =uint status" },
    { "ByteAddressBuffer", "Load2", "=uint;=uint,out =uint status" },
    { "ByteAddressBuffer", "Load3", "=uint;=uint,out =uint status" },
    { "ByteAddressBuffer", "Load4", "=uint;=uint,out =uint status" },
    { "ConsumeStructuredBuffer", "Consume", "" },
    { "ConsumeStructuredBuffer", "GetDimensions", "out =uint count,out =uint stride" },
    { "RWByteAddressBuffer", "GetDimensions", "out =uint width" },
    { "RWByteAddressBuffer", "InterlockedAdd", "=uint,=uint;=uint,=uint,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedAnd", "=uint,=uint;=uint,=uint,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedCompareExchange", "=uint,=uint,=uint,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedCompareStore", "=uint,=uint,=uint" },
    { "RWByteAddressBuffer", "InterlockedExchange", "=uint,X,out X original" },
    { "RWByteAddressBuffer", "InterlockedMax", "=uint,I;=uint,I,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedMin", "=uint,I;=uint,I,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedOr", "=uint,=uint;=uint,=uint,out =uint original" },
    { "RWByteAddressBuffer", "InterlockedXor", "=uint,=uint;=uint,=uint,out =uint original" },
    { "RWByteAddressBuffer", "Load", "=uint;=uint,out =uint status" },
    { "RWByteAddressBuffer", "Load2", "=uint;=uint,out =uint status" },
    { "RWByteAddressBuffer", "Load3", "=uint;=uint,out =uint status" },
    { "RWByteAddressBuffer", "Load4", "=uint;=uint,out =uint status" },
    { "RWByteAddressBuffer", "Store", "=uint,=uint" },
    { "RWByteAddressBuffer", "Store2", "=uint,=uint2" },
    { "RWByteAddressBuffer", "Store3", "=uint,=uint3" },
    { "RWByteAddressBuffer", "Store4", "=uint,=uint4" },
    { "RWStructuredBuffer", "DecrementCounter", "" },
    { "RWStructuredBuffer", "GetDimensions", "out =uint count,out =uint stride" },
    { "RWStructuredBuffer", "IncrementCounter", "" },
    { "RWStructuredBuffer", "Load", "=int;=int,out =uint status" },
    { "StructuredBuffer", "GetDimensions", "out =uint count,out =uint stride" },
    { "StructuredBuffer", "Load", "=int;=int,out =uint status" },
    { "Texture1D", "CalculateLevelOfDetail", "=sampler1D,F.1" },
    { "Texture1D", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.1" },
    { "Texture1D", "GetDimensions", "=uint,out =uint width,out =uint levels;=uint,out F width,out F levels;out =uint width;out F width" },
    { "Texture1D", "Load", "=int2;=int2,=int1;=int2,=int1,out =uint status" },
    { "Texture1D", "Sample", "=SamplerState,F.1;=SamplerState,F.1,=int1;=SamplerState,F.1,=int1,F.1;=SamplerState,F.1,=int1,F.1,out =uint status" },
    { "Texture1D", "SampleBias", "=SamplerState,F.1,F.1;=SamplerState,F.1,F.1,=int1;=SamplerState,F.1,F.1,=int1,F.1;=SamplerState,F.1,F.1,=int1,F.1,out =uint status" },
    { "Texture1D", "SampleCmp", "=SamplerComparisonState,F.1,F.1;=SamplerComparisonState,F.1,F.1,=int1;=SamplerComparisonState,F.1,F.1,=int1,F.1;=SamplerComparisonState,F.1,F.1,=int1,F.1,out =uint status" },
    { "Texture1D", "SampleCmpLevelZero", "=SamplerComparisonState,F.1,F.1;=SamplerComparisonState,F.1,F.1,=int1;=SamplerComparisonState,F.1,F.1,=int1,out =uint status" },
    { "Texture1D", "SampleGrad", "=SamplerState,F.1,F.1,F.1;=SamplerState,F.1,F.1,F.1,=int1;=SamplerState,F.1,F.1,F.1,=int1,F.1;=SamplerState,F.1,F.1,F.1,=int1,F.1,out =uint status" },
    { "Texture1D", "SampleLevel", "=SamplerState,F.1,F.1;=SamplerState,F.1,F.1,=int1;=SamplerState,F.1,F.1,=int1,out =uint status" },
    { "Texture1DArray", "CalculateLevelOfDetail", "=SamplerState,F.1" },
    { "Texture1DArray", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.1" },
    { "Texture1DArray", "GetDimensions", "=uint,out =uint width,out =uint elements,out =uint levels;=uint,out F width,out F elements,out F levels;out =uint width,out =uint elements;out F width,out F elements" },
    { "Texture1DArray", "Load", "=int3;=int3,=int1;=int3,=int1,out =uint status" },
    { "Texture1DArray", "Sample", "=SamplerState,F.2;=SamplerState,F.2,=int1;=SamplerState,F.2,=int1,F.1;=SamplerState,F.2,=int1,F.1,out =uint status" },
    { "Texture1DArray", "SampleBias", "=SamplerState,F.2,F.1;=SamplerState,F.2,F.1,=int1;=SamplerState,F.2,F.1,=int1,F.1;=SamplerState,F.2,F.1,=int1,F.1,out =uint status" },
    { "Texture1DArray", "SampleCmp", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int1;=SamplerComparisonState,F.2,F.1,=int1,F.1;=SamplerComparisonState,F.2,F.1,=int1,F.1,out =uint status" },
    { "Texture1DArray", "SampleCmpLevelZero", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int1;=SamplerComparisonState,F.2,F.1,=int1,out =uint status" },
    { "Texture1DArray", "SampleGrad", "=SamplerState,F.2,F.1,F.1;=SamplerState,F.2,F.1,F.1,=int1;=SamplerState,F.2,F.1,F.1,=int1,F.1;=SamplerState,F.2,F.1,F.1,=int1,F.1,out =uint status" },
    { "Texture1DArray", "SampleLevel", "=SamplerState,F.2,F.1;=SamplerState,F.2,F.1,=int1;=SamplerState,F.2,F.1,=int1,out =uint status" },
    { "Texture2D", "CalculateLevelOfDetail", "=SamplerState,F.2" },
    { "Texture2D", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.2" },
    { "Texture2D", "Gather", "=SamplerState,F.2;=SamplerState,F.2,=int2;=SamplerState,F.2,=int2,out =uint status" },
    { "Texture2D", "GatherAlpha", "=SamplerState,F.2;=SamplerState,F.2,=int2;=SamplerState,F.2,=int2,out =uint status;=SamplerState,F.2,=int2,=int2,=int2,=int2,out =uint status;=SamplerState,F.2,=int2,=int2,=int2,=int2" },
    { "Texture2D", "GatherBlue", "=SamplerState,F.2,=int2,=int2,=int2,=int2;=SamplerState,F.2,=int2,out =uint status;=SamplerState,F.2,=int2,=int2,=int2,=int2,out =uint status;=SamplerState,F.2;=SamplerState,F.2,=int2" },
    { "Texture2D", "GatherCmp", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status" },
    { "Texture2D", "GatherCmpAlpha", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GatherCmpBlue", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GatherCmpGreen", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GatherCmpRed", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status;=SamplerComparisonState,F.2,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GatherGreen", "=SamplerState,F.2;=SamplerState,F.2,=int2;=SamplerState,F.2,=int2,=int2,=int2,=int2;=SamplerState,F.2,=int2,out =uint status;=SamplerState,F.2,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GatherRed", "=SamplerState,F.2;=SamplerState,F.2,=int2;=SamplerState,F.2,=int2,=int2,=int2,=int2;=SamplerState,F.2,=int2,out =uint status;=SamplerState,F.2,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2D", "GetDimensions", "=uint,out =uint width,out =uint height,out =uint levels;=uint,out F width,out F height,out F levels;out =uint width,out =uint height;out F width,out F height" },
    { "Texture2D", "Load", "=int3;=int3,=int2;=int3,=int2,out =uint status" },
    { "Texture2D", "Sample", "=SamplerState,F.2;=SamplerState,F.2,=int2;=SamplerState,F.2,=int2,F.1;=SamplerState,F.2,=int2,F.1,out =uint status" },
    { "Texture2D", "SampleBias", "=SamplerState,F.2,F.1;=SamplerState,F.2,F.1,=int2;=SamplerState,F.2,F.1,=int2,F.1;=SamplerState,F.2,F.1,=int2,F.1,out =uint status" },
    { "Texture2D", "SampleCmp", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,F.1;=SamplerComparisonState,F.2,F.1,=int2,F.1,out =uint status" },
    { "Texture2D", "SampleCmpLevelZero", "=SamplerComparisonState,F.2,F.1;=SamplerComparisonState,F.2,F.1,=int2;=SamplerComparisonState,F.2,F.1,=int2,out =uint status" },
    { "Texture2D", "SampleGrad", "=SamplerState,F.2,F.2,F.2;=SamplerState,F.2,F.2,F.2,=int2;=SamplerState,F.2,F.2,F.2,=int2,F.1;=SamplerState,F.2,F.2,F.2,=int2,F.1,out =uint status" },
    { "Texture2D", "SampleLevel", "=SamplerState,F.2,F.1;=SamplerState,F.2,F.1,=int2;=SamplerState,F.2,F.1,=int2,out =uint status" },
    { "Texture2DArray", "CalculateLevelOfDetail", "=SamplerState,F.2" },
    { "Texture2DArray", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.2" },
    { "Texture2DArray", "Gather", "=SamplerState,F.3;=SamplerState,F.3,=int2;=SamplerState,F.3,=int2,out =uint status" },
    { "Texture2DArray", "GatherAlpha", "=SamplerState,F.3;=SamplerState,F.3,=int2;=SamplerState,F.3,=int2,out =uint status;=SamplerState,F.3,=int2,=int2,=int2,=int2,out =uint status;=SamplerState,F.3,=int2,=int2,=int2,=int2" },
    { "Texture2DArray", "GatherBlue", "=SamplerState,F.3,=int2,=int2,=int2,=int2;=SamplerState,F.3,=int2,out =uint status;=SamplerState,F.3,=int2,=int2,=int2,=int2,out =uint status;=SamplerState,F.3;=SamplerState,F.3,=int2" },
    { "Texture2DArray", "GatherCmp", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status" },
    { "Texture2DArray", "GatherCmpAlpha", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GatherCmpBlue", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GatherCmpGreen", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GatherCmpRed", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status;=SamplerComparisonState,F.3,F.1,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GatherGreen", "=SamplerState,F.3;=SamplerState,F.3,=int2;=SamplerState,F.3,=int2,=int2,=int2,=int2;=SamplerState,F.3,=int2,out =uint status;=SamplerState,F.3,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GatherRed", "=SamplerState,F.3;=SamplerState,F.3,=int2;=SamplerState,F.3,=int2,=int2,=int2,=int2;=SamplerState,F.3,=int2,out =uint status;=SamplerState,F.3,=int2,=int2,=int2,=int2,out =uint status" },
    { "Texture2DArray", "GetDimensions", "=uint,out =uint width,out =uint height,out =uint elements,out =uint levels;=uint,out F width,out F height,out F elements,out F levels;out =uint width,out =uint height,out =uint elements;out F width,out F height,out F elements" },
    { "Texture2DArray", "Load", "=int4;=int4,=int2;=int4,=int2,out =uint status" },
    { "Texture2DArray", "Sample", "=SamplerState,F.3;=SamplerState,F.3,=int2;=SamplerState,F.3,=int2,F.1;=SamplerState,F.3,=int2,F.1,out =uint status" },
    { "Texture2DArray", "SampleBias", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,=int2;=SamplerState,F.3,F.1,=int2,F.1;=SamplerState,F.3,F.1,=int2,F.1,out =uint status" },
    { "Texture2DArray", "SampleCmp", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,F.1;=SamplerComparisonState,F.3,F.1,=int2,F.1,out =uint status" },
    { "Texture2DArray", "SampleCmpLevelZero", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,=int2;=SamplerComparisonState,F.3,F.1,=int2,out =uint status" },
    { "Texture2DArray", "SampleGrad", "=SamplerState,F.3,F.2,F.2;=SamplerState,F.3,F.2,F.2,=int2;=SamplerState,F.3,F.2,F.2,=int2,F.1;=SamplerState,F.3,F.2,F.2,=int2,F.1,out =uint status" },
    { "Texture2DArray", "SampleLevel", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,=int2;=SamplerState,F.3,F.1,=int2,out =uint status" },
    { "Texture2DMS", "GetDimensions", "out =uint width,out =uint height,out =uint samples;out F width,out F height,out F samples" },
    { "Texture2DMS", "GetSamplePosition", "=int1" },
    { "Texture2DMS", "Load", "=int2,=int1;=int2,=int1,=int2;=int2,=int1,=int2,out =uint status" },
    { "Texture2DMSArray=Texture2DArrayMS", "GetDimensions", "out =uint width,out =uint height,out =uint elements,out =uint samples;out F width,out F height,out F elements,out F samples" },
    { "Texture2DMSArray=Texture2DArrayMS", "GetSamplePosition", "=int1" },
    { "Texture2DMSArray=Texture2DArrayMS", "Load", "=int3,=int1;=int3,=int1,=int2;=int3,=int1,=int2,out =uint status" },
    { "Texture3D", "CalculateLevelOfDetail", "=SamplerState,F.3" },
    { "Texture3D", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.3" },
    { "Texture3D", "GetDimensions", "=uint,out =uint width,out =uint height,out =uint depth,out =uint levels;=uint,out F width,out F height,out F depth,out F levels;out =uint width,out =uint height,out =uint depth;out F width,out F height,out F depth" },
    { "Texture3D", "Load", "=int4;=int4,=int3;=int4,=int3,out =uint status" },
    { "Texture3D", "Sample", "=SamplerState,F.3;=SamplerState,F.3,=int3;=SamplerState,F.3,=int3,F.1;=SamplerState,F.3,=int3,F.1,out =uint status" },
    { "Texture3D", "SampleBias", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,=int3;=SamplerState,F.3,F.1,=int3,F.1;=SamplerState,F.3,F.1,=int3,F.1,out =uint status" },
    { "Texture3D", "SampleGrad", "=SamplerState,F.3,F.3,F.3;=SamplerState,F.3,F.3,F.3,=int3;=SamplerState,F.3,F.3,F.3,=int3,F.1;=SamplerState,F.3,F.3,F.3,=int3,F.1,out =uint status" },
    { "Texture3D", "SampleLevel", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,=int3;=SamplerState,F.3,F.1,=int3,out =uint status" },
    { "TextureCube", "CalculateLevelOfDetail", "=SamplerState,F.3" },
    { "TextureCube", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.3" },
    { "TextureCube", "Gather", "=SamplerState,F.3;=SamplerState,F.3,out =uint status" },
    { "TextureCube", "GatherAlpha", "=SamplerState,F.3,out =uint status;=SamplerState,F.3" },
    { "TextureCube", "GatherBlue", "=SamplerState,F.3,out =uint status;=SamplerState,F.3" },
    { "TextureCube", "GatherCmp", "=SamplerComparisonState,F.3,F.1,out =uint status;=SamplerComparisonState,F.3,F.1" },
    { "TextureCube", "GatherCmpAlpha", "=SamplerComparisonState,F.3,F.1,out =uint status;=SamplerComparisonState,F.3,F.1" },
    { "TextureCube", "GatherCmpBlue", "=SamplerComparisonState,F.3,F.1,out =uint status;=SamplerComparisonState,F.3,F.1" },
    { "TextureCube", "GatherCmpGreen", "=SamplerComparisonState,F.3,F.1,out =uint status;=SamplerComparisonState,F.3,F.1" },
    { "TextureCube", "GatherCmpRed", "=SamplerComparisonState,F.3,F.1;=SamplerComparisonState,F.3,F.1,out =uint status" },
    { "TextureCube", "GatherGreen", "=SamplerState,F.3;=SamplerState,F.3,out =uint status" },
    { "TextureCube", "GatherRed", "=SamplerState,F.3;=SamplerState,F.3,out =uint status" },
    { "TextureCube", "GetDimensions", "=uint,out =uint width,out =uint height,out =uint levels;=uint,out F width,out F height,out F levels;out =uint width,out =uint height;out F width,out F height" },
    { "TextureCube", "Sample", "=SamplerState,F.3;=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,out =uint status" },
    { "TextureCube", "SampleBias", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,F.1;=SamplerState,F.3,F.1,F.1,out =uint status" },
    { "TextureCube", "SampleCmp", "=SamplerComparisonState,F.3,F;=SamplerComparisonState,F.3,F.1,F.1;=SamplerComparisonState,F.3,F.1,F.1,out =uint status" },
    { "TextureCube", "SampleCmpLevelZero", "=SamplerComparisonState,F.3,F;=SamplerComparisonState,F.3,F.1,out =uint status" },
    { "TextureCube", "SampleGrad", "=SamplerState,F.3,F.3,F.3;=SamplerState,F.3,F.3,F.3,F.1;=SamplerState,F.3,F.3,F.3,F.1,out =uint status" },
    { "TextureCube", "SampleLevel", "=SamplerState,F.3,F.1;=SamplerState,F.3,F.1,out =uint status" },
    { "TextureCubeArray", "CalculateLevelOfDetail", "=SamplerState,F.3" },
    { "TextureCubeArray", "CalculateLevelOfDetailUnclamped", "=SamplerState,F.3" },
    { "TextureCubeArray", "Gather", "=SamplerState,F.4;=SamplerState,F.4,out =uint status" },
    { "TextureCubeArray", "GatherAlpha", "=SamplerState,F.4,out =uint status;=SamplerState,F.4" },
    { "TextureCubeArray", "GatherBlue", "=SamplerState,F.4,out =uint status;=SamplerState,F.4" },
    { "TextureCubeArray", "GatherCmp", "=SamplerComparisonState,F.4,F.1,out =uint status;=SamplerComparisonState,F.4,F.1" },
    { "TextureCubeArray", "GatherCmpAlpha", "=SamplerComparisonState,F.4,F.1,out =uint status;=SamplerComparisonState,F.4,F.1" },
    { "TextureCubeArray", "GatherCmpBlue", "=SamplerComparisonState,F.4,F.1,out =uint status;=SamplerComparisonState,F.4,F.1" },
    { "TextureCubeArray", "GatherCmpGreen", "=SamplerComparisonState,F.4,F.1,out =uint status;=SamplerComparisonState,F.4,F.1" },
    { "TextureCubeArray", "GatherCmpRed", "=SamplerComparisonState,F.4,F.1;=SamplerComparisonState,F.4,F.1,out =uint status" },
    { "TextureCubeArray", "GatherGreen", "=SamplerState,F.4;=SamplerState,F.4,out =uint status" },
    { "TextureCubeArray", "GatherRed", "=SamplerState,F.4;=SamplerState,F.4,out =uint status" },
    { "TextureCubeArray", "GetDimensions", "=uint,out =uint width,out =uint height,out =uint elements,out =uint levels;=uint,out F width,out F height,out F elements,out F levels;out =uint width,out =uint height,out =uint elements;out F width,out F height,out F elements" },
    { "TextureCubeArray", "Sample", "=SamplerState,F.4;=SamplerState,F.4,F.1;=SamplerState,F.4,F.1,out =uint status" },
    { "TextureCubeArray", "SampleBias", "=SamplerState,F.4,F.1;=SamplerState,F.4,F.1,F.1;=SamplerState,F.4,F.1,F.1,out =uint status" },
    { "TextureCubeArray", "SampleCmp", "=SamplerComparisonState,F.4,F;=SamplerComparisonState,F.4,F.1,F.1;=SamplerComparisonState,F.4,F.1,F.1,out =uint status" },
    { "TextureCubeArray", "SampleCmpLevelZero", "=SamplerComparisonState,F.4,F;=SamplerComparisonState,F.4,F.1,out =uint status" },
    { "TextureCubeArray", "SampleGrad", "=SamplerState,F.4,F.3,F.3;=SamplerState,F.4,F.3,F.3,F.1;=SamplerState,F.4,F.3,F.3,F.1,out =uint status" },
    { "TextureCubeArray", "SampleLevel", "=SamplerState,F.4,F.1;=SamplerState,F.4,F.1,out =uint status" },
};

/* Reports X3013 for an object method with the overloads the object has */
static VOID
HcNoMatchMethod(
    _Inout_ HcParser& Parser,
    _In_ const HC_LOCATION& Location,
    _In_ const HC_TYPE* Type,
    _In_ const std::string& Name,
    _In_ UINT Count)
{
    std::string Full = HcTypeName(Type);
    std::string Kind = HcObjectName(Type->Object);
    std::string Inner = Full.size() > Kind.size() ? Full.substr(Kind.size()) : std::string();

    /* Raw buffers are listed as buffers of uint */
    if (Inner.empty() && (Type->Object == HcObjectByteAddressBuffer || Type->Object == HcObjectRWByteAddressBuffer))
        Inner = "<uint>";

    /* Before d3dcompiler_46 objects are shown without their element type */
    if (HcVersion.Number < 46)
        Inner.clear();

    if (HcVersion.Number < 46)
        Parser.Diag.Error(&Location, 3013, "'%s': intrinsic method does not take %u parameters", Name.c_str(), Count);
    else
        Parser.Diag.Error(&Location, 3013, "'%s': no matching %u parameter intrinsic method", Name.c_str(), Count);
    if (HcVersion.Number <= 34)
        return;
    for (const auto& Candidate : HcMethodCandidates)
    {
        std::string Object = Candidate.Object;
        std::string Shown = Object;
        std::string Forms = Candidate.Forms;
        size_t Equal = Object.find('=');
        size_t Start = 0;

        if (Equal != std::string::npos)
        {
            Shown = Object.substr(Equal + 1);
            Object = Object.substr(0, Equal);
        }
        if (Object != Kind || Name != Candidate.Method)
            continue;
        Parser.Diag.Error(&Location, 3013, "Possible intrinsic methods are:");
        for (;;)
        {
            size_t End = Forms.find(';', Start);
            std::string Form = Forms.substr(Start, End == std::string::npos ? std::string::npos : End - Start);
            std::string Line = Shown + Inner + "." + Name + "(";
            size_t Next = 0;
            size_t Offset = Form.find("=int");

            /* Status and clamp arguments came with d3dcompiler_47 */
            if (HcVersion.Number < 47 && (Form.find("status") != std::string::npos ||
                                          (Offset != std::string::npos && Form.find(",F", Offset) != std::string::npos)))
            {
                if (End == std::string::npos)
                    break;
                Start = End + 1;
                continue;
            }

            while (!Form.empty() && Next != std::string::npos)
            {
                size_t Comma = Form.find(',', Next);

                if (Next != 0)
                    Line += ", ";
                Line += HcCandidateParameter(Form.substr(Next, Comma == std::string::npos ? std::string::npos : Comma - Next));
                Next = Comma == std::string::npos ? std::string::npos : Comma + 1;
            }
            Parser.Diag.Error(&Location, 3013, "    %s)", Line.c_str());
            if (End == std::string::npos)
                break;
            Start = End + 1;
        }
        return;
    }
}

/* Intrinsics with a double precision form; the rest compute double arguments in float */
static BOOL
HcTakesDoubles(
    _In_ HC_INTRINSIC Id)
{
    switch (Id)
    {
        case HcIntrinsicAbs:
        case HcIntrinsicMin:
        case HcIntrinsicMax:
        case HcIntrinsicClamp:
        case HcIntrinsicMad:
        case HcIntrinsicFma:
        case HcIntrinsicDot:
        case HcIntrinsicMul:
        case HcIntrinsicSign:
        case HcIntrinsicAny:
        case HcIntrinsicAll:
        case HcIntrinsicSaturate:
        case HcIntrinsicRcp:
        case HcIntrinsicTranspose:
        case HcIntrinsicAsUint:
        case HcIntrinsicAsDouble:
        case HcIntrinsicAsFloat:
        case HcIntrinsicAsInt:
        case HcIntrinsicSinCos:
        case HcIntrinsicModf:
        case HcIntrinsicFrexp:
            return TRUE;
        default:
            return Id >= HcIntrinsicAllMemoryBarrier;
    }
}

static HC_EXPR*
HcNewIntrinsic(
    _Inout_ HcParser& Parser,
    _In_ HC_INTRINSIC Id,
    _In_ const HC_TYPE* Type,
    _In_ const HC_LOCATION& Location)
{
    HC_EXPR* Expr = Parser.Program.NewExpr(HcExprIntrinsic, Location);

    Expr->Intrinsic = Id;
    Expr->Type = Type;
    return Expr;
}

static BOOL
HcCheckOut(
    _Inout_ HcParser& Parser,
    _In_ HC_EXPR* Arg)
{
    if (!Arg->LValue)
    {
        Parser.Diag.Error(&Arg->Location, 3025, "out parameters require l-value arguments");
        return FALSE;
    }

    return Parser.CheckLValue(Arg, Arg->Location);
}

HC_EXPR*
HcParser::MakeIntrinsic(
    _In_ const std::string& Name,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ const HC_LOCATION& Location,
    _Out_ BOOL* Found)
{
    const HC_INTRINSIC_ENTRY* Entry = nullptr;
    const HC_TYPE* Common;
    const HC_TYPE* Result;
    HC_EXPR* Expr;
    PCSTR Text = Name.c_str();
    UINT Count = (UINT)Args.size();

    for (const HC_INTRINSIC_ENTRY& Candidate : HcIntrinsics)
    {
        if (Name == Candidate.Name && HcVersionHasIntrinsic(Candidate.Name))
        {
            Entry = &Candidate;
            break;
        }
    }

    *Found = Entry != nullptr;
    if (Entry == nullptr)
        return nullptr;

    if (Count < Entry->MinArgs || Count > Entry->MaxArgs)
    {
        HcNoMatch(*this, Location, Text, Count);
        return MakeError(Location);
    }

    for (HC_EXPR* Arg : Args)
    {
        if (Arg->Type == nullptr || Arg->Type->Shape == HcShapeVoid)
            return MakeError(Location);
    }

    /* Double arguments of float only intrinsics are converted down, bit operations take them as uint */
    if (!HcTakesDoubles(Entry->Id))
    {
        for (HC_EXPR*& Arg : Args)
        {
            if (!HcIsNumeric(Arg->Type) || Arg->Type->Base != HcBaseDouble)
                continue;
            Diag.Warning(&Location, 3205, "'%s': conversion from larger type to smaller, possible loss of data", Text);
            Arg = Convert(Arg, Program.WithBase(Arg->Type, Entry->Sig == HcSigBits ? HcBaseUint : HcBaseFloat),
                          HcConvertExplicit, Location, Text);
        }
    }

    /* fma only exists for doubles, and the out parameter intrinsics have no double form */
    if (Entry->Id == HcIntrinsicFma || Entry->Sig == HcSigSinCos || Entry->Sig == HcSigModf)
    {
        BOOL Doubles = FALSE;

        for (HC_EXPR* Arg : Args)
        {
            if (HcIsNumeric(Arg->Type) && Arg->Type->Base == HcBaseDouble)
                Doubles = TRUE;
        }
        if (Doubles != (Entry->Id == HcIntrinsicFma))
        {
            HcNoMatch(*this, Location, Text, Count);
            return MakeError(Location);
        }
    }

    switch (Entry->Sig)
    {
        case HcSigRasterizer:
            if (Entry->Id == HcIntrinsicGetRenderTargetSampleCount)
                return HcNewIntrinsic(*this, Entry->Id, Program.Scalar(HcBaseUint), Location);
            if (!HcIsNumeric(Args[0]->Type) || HcComponentCount(Args[0]->Type) != 1)
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Vector(HcBaseFloat, 2), Location);
            Expr->Args.push_back(Convert(Args[0], Program.Scalar(HcBaseInt), HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigFloatUnary:
        case HcSigFloatBinary:
        case HcSigFloatTernary:
            Common = HcUnifyArgs(*this, Args, Count, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigNumericUnary:
        case HcSigNumericBinary:
        case HcSigNumericTernary:
            Common = HcUnifyArgs(*this, Args, Count, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            if (Common->Base == HcBaseBool)
                Common = Program.WithBase(Common, HcBaseInt);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigSign:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            if (Common->Base == HcBaseBool || Common->Base == HcBaseUint)
                Common = Program.WithBase(Common, HcBaseInt);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, HcBaseInt), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigPredicate:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, HcBaseBool), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigReduce:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Scalar(HcBaseBool), Location);
            Expr->Args.push_back(Args[0]);
            return Expr;

        case HcSigDot:
        case HcSigDistance:
        case HcSigReflect:
            Common = HcUnifyArgs(*this, Args, 2, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            if (Common->Shape == HcShapeMatrix)
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            if (Entry->Sig != HcSigDot)
                Common = HcFloatOf(*this, Common);
            else if (Common->Base == HcBaseBool)
                Common = Program.WithBase(Common, HcBaseInt);
            Result = Entry->Sig == HcSigReflect ? Common : Program.Scalar(Common->Base);
            Expr = HcNewIntrinsic(*this, Entry->Id, Result, Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Common, HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigLength:
        case HcSigNormalize:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr || Common->Shape == HcShapeMatrix)
            {
                if (Common != nullptr)
                    HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Entry->Sig == HcSigLength ? Program.Scalar(Common->Base) : Common,
                                  Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigCross:
            Common = HcUnifyArgs(*this, Args, 2, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = Program.Vector(HcIsFloatBase(Common->Base) ? Common->Base : HcBaseFloat, 3);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Common, HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigRefract:
            Common = HcUnifyArgs(*this, Args, 2, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertImplicit, Location, Text));
            Expr->Args.push_back(Convert(Args[1], Common, HcConvertImplicit, Location, Text));
            Expr->Args.push_back(Convert(Args[2], Program.Scalar(Common->Base), HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigMul:
        {
            const HC_TYPE* Left = Args[0]->Type;
            const HC_TYPE* Right = Args[1]->Type;
            HC_BASE Base;
            UINT LeftRows;
            UINT LeftColumns;
            UINT RightRows;
            UINT RightColumns;
            UINT Inner;

            if (!HcIsNumeric(Left) || !HcIsNumeric(Right))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }

            Base = Program.Scalar(Left->Base) == Program.Scalar(Right->Base) ? Left->Base
                   : ArithmeticType(Program.Scalar(Left->Base), Program.Scalar(Right->Base), Location, Text, FALSE)->Base;
            if (Base == HcBaseBool)
                Base = HcBaseInt;

            if (HcComponentCount(Left) == 1 || HcComponentCount(Right) == 1)
            {
                Common = HcComponentCount(Left) == 1 ? Right : Left;
                Common = Program.WithBase(Common, Base);
                Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
                Expr->Args.push_back(Convert(Args[0], HcComponentCount(Left) == 1 ? Program.Scalar(Base) : Common,
                                             HcConvertExplicit, Location, Text));
                Expr->Args.push_back(Convert(Args[1], HcComponentCount(Right) == 1 ? Program.Scalar(Base) : Common,
                                             HcConvertExplicit, Location, Text));
                return Expr;
            }

            /* Vectors act as a row on the left and a column on the right */
            LeftRows = Left->Shape == HcShapeVector ? 1 : Left->Rows;
            LeftColumns = Left->Columns;
            RightRows = Right->Shape == HcShapeVector ? Right->Columns : Right->Rows;
            RightColumns = Right->Shape == HcShapeVector ? 1 : Right->Columns;
            Inner = std::min(LeftColumns, RightRows);
            if (LeftColumns != RightRows)
                Diag.Warning(&Location, 3206, "'%s': implicit truncation of vector type", Text);

            if (Left->Shape == HcShapeVector)
                Left = Program.Vector(Base, Inner);
            else
                Left = Program.Matrix(Base, LeftRows, Inner, Left->Modifiers);
            if (Right->Shape == HcShapeVector)
                Right = Program.Vector(Base, Inner);
            else
                Right = Program.Matrix(Base, Inner, RightColumns, Right->Modifiers);

            if (Args[0]->Type->Shape == HcShapeVector && Args[1]->Type->Shape == HcShapeVector)
                Result = Program.Scalar(Base);
            else if (Args[0]->Type->Shape == HcShapeVector)
                Result = Program.Vector(Base, RightColumns);
            else if (Args[1]->Type->Shape == HcShapeVector)
                Result = Program.Vector(Base, LeftRows);
            else
                Result = Program.Matrix(Base, LeftRows, RightColumns, 0);

            Expr = HcNewIntrinsic(*this, Entry->Id, Result, Location);
            Expr->Args.push_back(Convert(Args[0], Left, HcConvertExplicit, Location, Text));
            Expr->Args.push_back(Convert(Args[1], Right, HcConvertExplicit, Location, Text));
            return Expr;
        }

        case HcSigTranspose:
            Common = Args[0]->Type;
            if (!HcIsNumeric(Common))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            Result = Common->Shape == HcShapeMatrix ? Program.Matrix(Common->Base, Common->Columns, Common->Rows, 0) : Common;
            Expr = HcNewIntrinsic(*this, Entry->Id, Result, Location);
            Expr->Args.push_back(Args[0]);
            return Expr;

        case HcSigDeterminant:
            Common = Args[0]->Type;
            if (Common->Shape != HcShapeMatrix || Common->Rows != Common->Columns)
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Scalar(Common->Base), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigReinterpret:
        {
            HC_BASE Base = Entry->Id == HcIntrinsicAsFloat ? HcBaseFloat
                           : Entry->Id == HcIntrinsicAsInt ? HcBaseInt
                                                           : HcBaseUint;

            if (Entry->Id == HcIntrinsicAsDouble)
            {
                Common = HcUnifyArgs(*this, Args, 2, Location, Text);
                if (Common == nullptr)
                    return MakeError(Location);
                Common = Program.WithBase(Common, HcBaseUint);
                Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, HcBaseDouble), Location);
                for (HC_EXPR* Arg : Args)
                    Expr->Args.push_back(Convert(Arg, Common, HcConvertExplicit, Location, Text));
                return Expr;
            }

            /* asuint(double, out uint, out uint) splits doubles into their halves */
            if (Count == 3 && Entry->Id == HcIntrinsicAsUint && HcIsNumeric(Args[0]->Type) &&
                Args[0]->Type->Base == HcBaseDouble)
            {
                Common = Args[0]->Type;
                if (!HcCheckOut(*this, Args[1]) || !HcCheckOut(*this, Args[2]))
                    return MakeError(Location);
                Expr = HcNewIntrinsic(*this, Entry->Id, Program.VoidType(), Location);
                Expr->Args.push_back(Args[0]);
                Expr->Args.push_back(Args[1]);
                Expr->Args.push_back(Args[2]);
                return Expr;
            }

            Common = Args[0]->Type;
            if (Count != 1 || (HcIsNumeric(Common) && Common->Base == HcBaseDouble))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            if (!HcIsNumeric(Common))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            if (Common->Base == HcBaseBool || Common->Base == HcBaseHalf || Common->Base == HcBaseMin16Float)
                Common = Program.WithBase(Common, Common->Base == HcBaseBool ? HcBaseUint : HcBaseFloat);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, Base), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;
        }

        case HcSigBits:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            if (HcIsFloatBase(Common->Base))
            {
                Diag.Error(&Location, 3082, "int or unsigned int type required");
                return MakeError(Location);
            }
            if (Common->Base == HcBaseBool)
                Common = Program.WithBase(Common, HcBaseUint);
            Result = Common;
            if (Entry->Id == HcIntrinsicCountBits || Entry->Id == HcIntrinsicFirstBitLow)
                Result = Program.WithBase(Common, HcBaseUint);
            Expr = HcNewIntrinsic(*this, Entry->Id, Result, Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigF32ToF16:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = Program.WithBase(Common, HcBaseFloat);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, HcBaseUint), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigF16ToF32:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = Program.WithBase(Common, HcBaseUint);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.WithBase(Common, HcBaseFloat), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigClip:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr)
                return MakeError(Location);
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.VoidType(), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            return Expr;

        case HcSigSinCos:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr || !HcCheckOut(*this, Args[1]) || !HcCheckOut(*this, Args[2]))
                return MakeError(Location);
            Common = HcFloatOf(*this, Common);
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.VoidType(), Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            Expr->Args.push_back(Args[1]);
            Expr->Args.push_back(Args[2]);
            return Expr;

        case HcSigModf:
            Common = HcUnifyArgs(*this, Args, 1, Location, Text);
            if (Common == nullptr || !HcCheckOut(*this, Args[1]))
                return MakeError(Location);
            if (Entry->Id == HcIntrinsicFrexp)
                Common = HcFloatOf(*this, Common);
            if (Common->Base == HcBaseBool)
                Common = Program.WithBase(Common, HcBaseInt);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            Expr->Args.push_back(Convert(Args[0], Common, HcConvertExplicit, Location, Text));
            Expr->Args.push_back(Args[1]);
            return Expr;

        case HcSigLit:
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Vector(HcBaseFloat, 4), Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Program.Scalar(HcBaseFloat), HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigDst:
            Common = Program.Vector(HcBaseFloat, 4);
            Expr = HcNewIntrinsic(*this, Entry->Id, Common, Location);
            for (HC_EXPR* Arg : Args)
                Expr->Args.push_back(Convert(Arg, Common, HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigColor:
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Vector(HcBaseInt, 4), Location);
            Expr->Args.push_back(Convert(Args[0], Program.Vector(HcBaseFloat, 4), HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigNonUniform:
            if (Program.Options.Major != 5 || Program.Options.Minor < 1)
            {
                Diag.Error(&Location, 3535, "'%s' requires shader model 5 or higher", Text);
                return MakeError(Location);
            }
            if (!HcIsNumeric(Args[0]->Type))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            Expr = HcNewIntrinsic(*this, Entry->Id, Args[0]->Type, Location);
            Expr->Args.push_back(Args[0]);
            return Expr;

        case HcSigMsad:
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Vector(HcBaseUint, 4), Location);
            Expr->Args.push_back(Convert(Args[0], Program.Vector(HcBaseUint, 1), HcConvertImplicit, Location, Text));
            Expr->Args.push_back(Convert(Args[1], Program.Vector(HcBaseUint, 2), HcConvertImplicit, Location, Text));
            Expr->Args.push_back(Convert(Args[2], Program.Vector(HcBaseUint, 4), HcConvertImplicit, Location, Text));
            return Expr;

        case HcSigBarrier:
            return HcNewIntrinsic(*this, Entry->Id, Program.VoidType(), Location);

        case HcSigInterlocked:
        case HcSigInterlockedCompare:
        {
            HC_EXPR* Destination = Args[0];
            HC_BASE Base;
            UINT Values = Entry->Sig == HcSigInterlocked ? 1 : 2;

            if (!Destination->LValue || !HcIsNumeric(Destination->Type) || HcComponentCount(Destination->Type) != 1 ||
                HcIsFloatBase(Destination->Type->Base))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }

            Base = Destination->Type->Base == HcBaseInt ? HcBaseInt : HcBaseUint;
            Expr = HcNewIntrinsic(*this, Entry->Id, Program.VoidType(), Location);
            Expr->Args.push_back(Destination);
            for (UINT Index = 1; Index < Count; Index++)
            {
                if (Index > Values)
                {
                    if (!HcCheckOut(*this, Args[Index]))
                        return MakeError(Location);
                    Expr->Args.push_back(Args[Index]);
                }
                else
                {
                    Expr->Args.push_back(Convert(Args[Index], Program.Scalar(Base), HcConvertImplicit, Location, Text));
                }
            }
            return Expr;
        }

        case HcSigTexture:
        {
            HC_OBJECT Kind;
            HC_TEXTURE_FORM Form;
            UINT Width;
            const HC_TYPE* Sampler = Args[0]->Type;

            HcTextureForm(Entry->Id, &Kind, &Form);
            Width = Kind == HcObjectSampler1D ? 1 : Kind == HcObjectSampler2D ? 2 : 3;
            if (Form == HcTextureBias || Form == HcTextureLod || Form == HcTextureProj)
                Width = 4;

            /* The sampler kind must match or be the plain sampler, coordinates widen only from scalars */
            if (Count == 3 || Sampler->Shape != HcShapeObject || (Sampler->Object != Kind && Sampler->Object != HcObjectSampler))
            {
                HcNoMatch(*this, Location, Text, Count);
                return MakeError(Location);
            }
            for (UINT Index = 1; Index < Count; Index++)
            {
                const HC_TYPE* Type = Args[Index]->Type;

                if (!HcIsNumeric(Type) || Type->Shape == HcShapeMatrix ||
                    (HcComponentCount(Type) != 1 && HcComponentCount(Type) < Width))
                {
                    HcNoMatch(*this, Location, Text, Count);
                    return MakeError(Location);
                }
            }

            Expr = HcNewIntrinsic(*this, Entry->Id, Program.Vector(HcBaseFloat, 4), Location);
            Expr->Args.push_back(Args[0]);
            for (UINT Index = 1; Index < Count; Index++)
            {
                const HC_TYPE* Want = Width == 1 ? Program.Scalar(HcBaseFloat) : Program.Vector(HcBaseFloat, Width);

                Expr->Args.push_back(Convert(Args[Index], Want, HcConvertImplicit, Location, Text));
            }
            return Expr;
        }
    }

    return MakeError(Location);
}

static const struct
{
    PCSTR Name;
    HC_METHOD Method;
} HcMethods[] = {
    { "Sample", HcMethodSample },
    { "SampleBias", HcMethodSampleBias },
    { "SampleCmp", HcMethodSampleCmp },
    { "SampleCmpLevelZero", HcMethodSampleCmpLevelZero },
    { "SampleGrad", HcMethodSampleGrad },
    { "SampleLevel", HcMethodSampleLevel },
    { "Load", HcMethodLoad },
    { "Load2", HcMethodLoad2 },
    { "Load3", HcMethodLoad3 },
    { "Load4", HcMethodLoad4 },
    { "Store", HcMethodStore },
    { "Store2", HcMethodStore2 },
    { "Store3", HcMethodStore3 },
    { "Store4", HcMethodStore4 },
    { "GetDimensions", HcMethodGetDimensions },
    { "Gather", HcMethodGather },
    { "GatherRed", HcMethodGatherRed },
    { "GatherGreen", HcMethodGatherGreen },
    { "GatherBlue", HcMethodGatherBlue },
    { "GatherAlpha", HcMethodGatherAlpha },
    { "GatherCmp", HcMethodGatherCmp },
    { "GatherCmpRed", HcMethodGatherCmpRed },
    { "GatherCmpGreen", HcMethodGatherCmpGreen },
    { "GatherCmpBlue", HcMethodGatherCmpBlue },
    { "GatherCmpAlpha", HcMethodGatherCmpAlpha },
    { "CalculateLevelOfDetail", HcMethodCalculateLevelOfDetail },
    { "CalculateLevelOfDetailUnclamped", HcMethodCalculateLevelOfDetailUnclamped },
    { "GetSamplePosition", HcMethodGetSamplePosition },
    { "Append", HcMethodAppend },
    { "Consume", HcMethodConsume },
    { "IncrementCounter", HcMethodIncrementCounter },
    { "DecrementCounter", HcMethodDecrementCounter },
    { "RestartStrip", HcMethodRestartStrip },
    { "InterlockedAdd", HcMethodInterlockedAdd },
    { "InterlockedAnd", HcMethodInterlockedAnd },
    { "InterlockedCompareExchange", HcMethodInterlockedCompareExchange },
    { "InterlockedCompareStore", HcMethodInterlockedCompareStore },
    { "InterlockedExchange", HcMethodInterlockedExchange },
    { "InterlockedMax", HcMethodInterlockedMax },
    { "InterlockedMin", HcMethodInterlockedMin },
    { "InterlockedOr", HcMethodInterlockedOr },
    { "InterlockedXor", HcMethodInterlockedXor },
};

/* Offsets take the dimension of the texture without its array slice */
static UINT
HcOffsetDimension(
    _In_ HC_OBJECT Object)
{
    switch (Object)
    {
        case HcObjectTexture1D:
        case HcObjectTexture1DArray:
            return 1;
        case HcObjectTexture2D:
        case HcObjectTexture2DArray:
        case HcObjectTexture2DMS:
        case HcObjectTexture2DMSArray:
            return 2;
        case HcObjectTexture3D:
            return 3;
        default:
            return 0;
    }
}

static const HC_TYPE*
HcVectorOf(
    _Inout_ HcParser& Parser,
    _In_ HC_BASE Base,
    _In_ UINT Count)
{
    if (Count == 1)
        return Parser.Program.Scalar(Base);
    return Parser.Program.Vector(Base, Count);
}

HC_EXPR*
HcParser::MakeMethod(
    _In_ HC_EXPR* Object,
    _In_ const std::string& Name,
    _In_ std::vector<HC_EXPR*>& Args,
    _In_ const HC_LOCATION& Location)
{
    const HC_TYPE* Type = Object->Type;
    HC_METHOD Method = HcMethodNone;
    HC_OBJECT Kind;
    HC_EXPR* Expr;
    UINT Coordinates;
    UINT Offset;
    UINT Count = (UINT)Args.size();
    UINT Next = 0;
    BOOL Texture;
    const HC_TYPE* Element;
    const HC_TYPE* FloatCoordinates;
    const HC_TYPE* IntOffset;
    const HC_TYPE* Leaf = Type;

    while (Leaf != nullptr && Leaf->Shape == HcShapeArray)
        Leaf = Leaf->Element;
    if (Leaf != nullptr && Leaf->Shape == HcShapeStruct && (Leaf->Struct->Class || Leaf->Struct->Interface))
    {
        std::vector<HC_FUNCTION*> Methods;

        if (FindMethods(Leaf->Struct, Name, Methods) == nullptr)
        {
            Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
            return MakeError(Location);
        }
        return ResolveCall(Methods, Name, Args, Location, Object);
    }

    if (Type == nullptr || Type->Shape == HcShapeVoid)
        return MakeError(Location);

    for (HC_EXPR* Arg : Args)
    {
        if (Arg->Type == nullptr || Arg->Type->Shape == HcShapeVoid)
            return MakeError(Location);
    }

    for (const auto& Entry : HcMethods)
    {
        if (Name == Entry.Name && HcVersionHasIntrinsic(Entry.Name))
        {
            Method = Entry.Method;
            break;
        }
    }

    if (Type->Shape != HcShapeObject || Method == HcMethodNone)
    {
        Diag.Error(&Location, 3018, "invalid subscript '%s'", Name.c_str());
        return MakeError(Location);
    }

    Kind = Type->Object;
    Texture = HcIsTextureObject(Kind);
    Coordinates = HcObjectCoordinates(Kind);
    Offset = HcOffsetDimension(Kind);
    Element = Type->Inner != nullptr ? Type->Inner : Program.Vector(HcBaseFloat, 4);
    FloatCoordinates = HcVectorOf(*this, HcBaseFloat, Coordinates);
    IntOffset = Offset != 0 ? HcVectorOf(*this, HcBaseInt, Offset) : nullptr;

    Expr = Program.NewExpr(HcExprMethod, Location);
    Expr->Intrinsic = Method;
    Expr->Args.push_back(Object);

    auto Fail = [&]() -> HC_EXPR* {
        HcNoMatchMethod(*this, Location, Type, Name, Count);
        return MakeError(Location);
    };

    auto TakeSampler = [&](BOOL Comparison) -> BOOL {
        if (Next >= Count || Args[Next]->Type->Shape != HcShapeObject || !HcIsSamplerObject(Args[Next]->Type->Object))
            return FALSE;
        if (Comparison != (Args[Next]->Type->Object == HcObjectSamplerComparison) && Comparison)
            return FALSE;
        Expr->Args.push_back(Args[Next++]);
        return TRUE;
    };

    auto Take = [&](const HC_TYPE* Want) -> BOOL {
        if (Next >= Count || !HcIsNumeric(Args[Next]->Type))
            return FALSE;
        Expr->Args.push_back(Convert(Args[Next], Want, HcConvertImplicit, Args[Next]->Location, nullptr));
        Next++;
        return TRUE;
    };

    auto TakeOptionalOffset = [&]() -> BOOL {
        if (Next < Count && IntOffset != nullptr)
            return Take(IntOffset);
        return TRUE;
    };

    switch (Method)
    {
        case HcMethodSample:
        case HcMethodSampleBias:
        case HcMethodSampleLevel:
        case HcMethodSampleGrad:
        case HcMethodSampleCmp:
        case HcMethodSampleCmpLevelZero:
        {
            BOOL Comparison = Method == HcMethodSampleCmp || Method == HcMethodSampleCmpLevelZero;

            if (!Texture || Kind == HcObjectTexture2DMS || Kind == HcObjectTexture2DMSArray)
                return Fail();
            if (!TakeSampler(Comparison) || !Take(FloatCoordinates))
                return Fail();
            if (Method == HcMethodSampleBias || Method == HcMethodSampleLevel || Comparison)
            {
                if (Method != HcMethodSampleCmpLevelZero || Comparison)
                {
                    if (!Take(Program.Scalar(HcBaseFloat)))
                        return Fail();
                }
            }
            if (Method == HcMethodSampleGrad)
            {
                const HC_TYPE* Gradient = HcVectorOf(*this, HcBaseFloat, Offset != 0 ? Offset : 3);

                if (!Take(Gradient) || !Take(Gradient))
                    return Fail();
            }
            if (!TakeOptionalOffset() || Next != Count)
                return Fail();
            Expr->Type = Comparison ? Program.Scalar(HcBaseFloat) : Element;
            return Expr;
        }

        case HcMethodGather:
        case HcMethodGatherRed:
        case HcMethodGatherGreen:
        case HcMethodGatherBlue:
        case HcMethodGatherAlpha:
        case HcMethodGatherCmp:
        case HcMethodGatherCmpRed:
        case HcMethodGatherCmpGreen:
        case HcMethodGatherCmpBlue:
        case HcMethodGatherCmpAlpha:
        {
            BOOL Comparison = Method >= HcMethodGatherCmp;

            if (!Texture)
                return Fail();
            if (!TakeSampler(Comparison) || !Take(FloatCoordinates))
                return Fail();
            if (Comparison && !Take(Program.Scalar(HcBaseFloat)))
                return Fail();
            if (!TakeOptionalOffset() || Next != Count)
                return Fail();
            Expr->Type = Program.Vector(Comparison ? HcBaseFloat : Element->Base, 4);
            return Expr;
        }

        case HcMethodCalculateLevelOfDetail:
        case HcMethodCalculateLevelOfDetailUnclamped:
            if (!Texture || !TakeSampler(FALSE) || !Take(FloatCoordinates) || Next != Count)
                return Fail();
            Expr->Type = Program.Scalar(HcBaseFloat);
            return Expr;

        case HcMethodLoad:
            if (Texture)
            {
                BOOL Multisample = Kind == HcObjectTexture2DMS || Kind == HcObjectTexture2DMSArray;

                if (!Take(HcVectorOf(*this, HcBaseInt, Multisample ? Coordinates : Coordinates + 1)))
                    return Fail();
                if (Multisample && !Take(Program.Scalar(HcBaseInt)))
                    return Fail();
                if (!TakeOptionalOffset() || Next != Count)
                    return Fail();
                Expr->Type = Element;
                return Expr;
            }
            if (Kind == HcObjectByteAddressBuffer || Kind == HcObjectRWByteAddressBuffer)
            {
                if (!Take(Program.Scalar(HcBaseUint)) || Next != Count)
                    return Fail();
                Expr->Type = Program.Scalar(HcBaseUint);
                return Expr;
            }
            if (Kind == HcObjectBuffer || Kind == HcObjectRWBuffer || Kind == HcObjectStructuredBuffer ||
                Kind == HcObjectRWStructuredBuffer)
            {
                if (!Take(Program.Scalar(HcBaseInt)) || Next != Count)
                    return Fail();
                Expr->Type = Element;
                return Expr;
            }
            if (Kind >= HcObjectRWTexture1D && Kind <= HcObjectRWTexture3D)
            {
                if (!Take(HcVectorOf(*this, HcBaseInt, Coordinates)) || Next != Count)
                    return Fail();
                Expr->Type = Element;
                return Expr;
            }
            return Fail();

        case HcMethodLoad2:
        case HcMethodLoad3:
        case HcMethodLoad4:
            if (Kind != HcObjectByteAddressBuffer && Kind != HcObjectRWByteAddressBuffer)
                return Fail();
            if (!Take(Program.Scalar(HcBaseUint)) || Next != Count)
                return Fail();
            Expr->Type = Program.Vector(HcBaseUint, 2 + (Method - HcMethodLoad2));
            return Expr;

        case HcMethodStore:
        case HcMethodStore2:
        case HcMethodStore3:
        case HcMethodStore4:
            if (Kind != HcObjectRWByteAddressBuffer)
                return Fail();
            if (!Take(Program.Scalar(HcBaseUint)) || !Take(HcVectorOf(*this, HcBaseUint, 1 + (Method - HcMethodStore))) ||
                Next != Count)
            {
                return Fail();
            }
            Expr->Type = Program.VoidType();
            return Expr;

        case HcMethodGetDimensions:
            for (HC_EXPR* Arg : Args)
            {
                if (Arg != Args[0] || !Texture || Arg->LValue)
                {
                    if (Arg->LValue)
                    {
                        if (!HcIsNumeric(Arg->Type) || HcComponentCount(Arg->Type) != 1)
                            return Fail();
                        Expr->Args.push_back(Arg);
                        continue;
                    }
                }
                Expr->Args.push_back(Convert(Arg, Program.Scalar(HcBaseUint), HcConvertImplicit, Arg->Location, nullptr));
            }
            Expr->Type = Program.VoidType();
            return Expr;

        case HcMethodAppend:
            if (Count != 1)
                return Fail();
            if (Kind == HcObjectAppendStructuredBuffer)
            {
                Expr->Args.push_back(Convert(Args[0], Element, HcConvertImplicit, Args[0]->Location, nullptr));
            }
            else if (Kind >= HcObjectPointStream && Kind <= HcObjectTriangleStream)
            {
                Expr->Args.push_back(Convert(Args[0], Element, HcConvertImplicit, Args[0]->Location, nullptr));
            }
            else
            {
                return Fail();
            }
            Expr->Type = Program.VoidType();
            return Expr;

        case HcMethodRestartStrip:
            if (Count != 0 || Kind < HcObjectPointStream || Kind > HcObjectTriangleStream)
                return Fail();
            Expr->Type = Program.VoidType();
            return Expr;

        case HcMethodConsume:
            if (Count != 0 || Kind != HcObjectConsumeStructuredBuffer)
                return Fail();
            Expr->Type = Element;
            return Expr;

        case HcMethodIncrementCounter:
        case HcMethodDecrementCounter:
            if (Count != 0 || Kind != HcObjectRWStructuredBuffer)
                return Fail();
            Expr->Type = Program.Scalar(HcBaseUint);
            return Expr;

        case HcMethodGetSamplePosition:
            if (Kind != HcObjectTexture2DMS && Kind != HcObjectTexture2DMSArray)
                return Fail();
            if (!Take(Program.Scalar(HcBaseInt)) || Next != Count)
                return Fail();
            Expr->Type = Program.Vector(HcBaseFloat, 2);
            return Expr;

        default:
            /* Interlocked methods of RWByteAddressBuffer */
            if (Kind != HcObjectRWByteAddressBuffer)
                return Fail();
            if (!Take(Program.Scalar(HcBaseUint)))
                return Fail();
            while (Next < Count)
            {
                BOOL Output = (Method == HcMethodInterlockedCompareExchange && Next == 3) ||
                              (Method != HcMethodInterlockedCompareExchange && Method != HcMethodInterlockedCompareStore &&
                               Next == 2);

                if (Output)
                {
                    if (!HcCheckOut(*this, Args[Next]))
                        return MakeError(Location);
                    Expr->Args.push_back(Args[Next++]);
                }
                else if (!Take(Program.Scalar(HcBaseUint)))
                {
                    return Fail();
                }
            }
            Expr->Type = Program.VoidType();
            return Expr;
    }
}
