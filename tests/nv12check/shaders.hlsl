/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shaders that write and read the planes of a planar video texture
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

cbuffer FillConstants : register(b0)
{
    float4 FillColor;
};

Texture2D<float> LumaPlane : register(t0);
Texture2D<float2> ChromaPlane : register(t1);

RWTexture2D<float> LumaOut : register(u0);
RWTexture2D<float2> ChromaOut : register(u1);

/* One triangle that covers the whole viewport */
float4 CoverVS(uint Id : SV_VertexID) : SV_Position
{
    float2 Corner = float2((Id << 1) & 2, Id & 2);

    return float4(Corner * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
}

float4 FillPS(float4 Position : SV_Position) : SV_Target
{
    return FillColor;
}

/* Luma of the pixel and chroma of its 2x2 block, as a converter reading the planes back would */
float4 ReadPS(float4 Position : SV_Position) : SV_Target
{
    uint2 Pixel = uint2(Position.xy);

    return float4(LumaPlane.Load(uint3(Pixel, 0)), ChromaPlane.Load(uint3(Pixel / 2, 0)), 1.0f);
}

[numthreads(8, 8, 1)]
void FillCS(uint3 Id : SV_DispatchThreadID)
{
    LumaOut[Id.xy] = FillColor.x;
    ChromaOut[Id.xy / 2] = FillColor.yz;
}
