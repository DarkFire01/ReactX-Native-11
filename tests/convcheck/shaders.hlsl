/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     RGB to NV12 conversion shaders laid out the way OBS's format conversion effect uses them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

cbuffer VertexConstants : register(b0)
{
    float WidthInverse;
};

cbuffer PixelConstants : register(b0)
{
    float4 ColorVec0;
    float4 ColorVec1;
    float4 ColorVec2;
};

Texture2D Image : register(t0);
SamplerState LinearClamp : register(s0);

struct PosOnly
{
    float4 Pos : SV_Position;
};

struct PosAndUv
{
    float4 Pos : SV_Position;
    float3 Uuv : TEXCOORD0;
};

/* One triangle over the whole target, from the vertex id alone */
PosOnly VSPos(uint Id : SV_VertexID)
{
    PosOnly Out;
    float X = (float)(Id >> 1) * 4.0f - 1.0f;
    float Y = (float)(Id & 1) * 4.0f - 1.0f;

    Out.Pos = float4(X, Y, 0.0f, 1.0f);
    return Out;
}

/* The same triangle with the two source columns each chroma texel averages */
PosAndUv VSTexPosLeft(uint Id : SV_VertexID)
{
    PosAndUv Out;
    float X = (float)(Id >> 1) * 4.0f - 1.0f;
    float Y = (float)(Id & 1) * 4.0f - 1.0f;
    float U = (float)(Id >> 1) * 2.0f;
    float V = 1.0f - (float)(Id & 1) * 2.0f;

    Out.Pos = float4(X, Y, 0.0f, 1.0f);
    Out.Uuv = float3(U - WidthInverse, U + WidthInverse, V);
    return Out;
}

float PSY(PosOnly In) : SV_Target
{
    float3 Rgb = Image.Load(int3(In.Pos.xy, 0)).rgb;

    return dot(ColorVec0.xyz, Rgb) + ColorVec0.w;
}

float2 PSUV(PosAndUv In) : SV_Target
{
    float3 Rgb = (Image.Sample(LinearClamp, In.Uuv.xz).rgb + Image.Sample(LinearClamp, In.Uuv.yz).rgb) * 0.5f;

    return float2(dot(ColorVec1.xyz, Rgb) + ColorVec1.w, dot(ColorVec2.xyz, Rgb) + ColorVec2.w);
}
