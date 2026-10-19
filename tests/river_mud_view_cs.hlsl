// Offline view for tests/river_mud_test.cpp (ADR-0037 amendment 34): the synthetic river from above. The bed (sand and pebbles) seen
// through clear water, clouded by the mud with the surface shader's own formula (our look's light under the surface: absorption +
// scattering along the view path, the mud's colour weighted by how much it scatters), R3MudAt for the billows. The walkers' legs dark.
// b2 Fox's scene, b8 cRiverSim (r4.w time, r19 mud colour / strength), b11 cView. t2 geom, t26 mud. u0 the image (RGBA8).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "water_common.hlsli"
#include "river_common.hlsli"
#include "river_mud.hlsli"

cbuffer cView : register(b11)
{
    float4 v0;   // x0, z0, pixel size (m), -
    float4 v1;   // x, y image size; z, w unused
    float4 v2;   // walker A legs (x, z, x, z)
    float4 v3;   // walker B legs
};

Texture2D<float4> g_geomIn : register(t2);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w = (uint)v1.x, h = (uint)v1.y;
    if (id.x >= w || id.y >= h)
    {
        return;
    }
    float2 xz = float2(v0.x + (id.x + 0.5) * v0.z, v0.y + (h - 1 - id.y + 0.5) * v0.z);   // row 0 = north (largest z)
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    float4 G = InWindow(c, lo) ? g_geomIn.Load(int3(TexelOf(c), 0)) : float4(0.0, KIND_NONE, 0.0, 0.0);
    float pebble = RaftNoise(xz * 9.0, 7u) * 0.6 + RaftNoise(xz * 23.0, 8u) * 0.4;
    float3 col;
    if (G.y == KIND_OBSTACLE)
    {
        col = float3(0.33, 0.32, 0.30);
    }
    else if (G.y != KIND_WATER)
    {
        col = float3(0.30, 0.25, 0.18) * (0.85 + 0.3 * pebble);
    }
    else
    {
        float3 bed = lerp(float3(0.42, 0.38, 0.30), float3(0.55, 0.50, 0.40), pebble);   // sand and pebbles, lit
        float path = max(G.x, 0.05);                                                       // looking straight down: the depth
        float3 sigA = float3(0.35, 0.09, 0.06);
        float sigS = 0.12;
        float3 scatC = float3(0.03, 0.08, 0.09) / 0.12 * 0.12;
        float3 inLight = float3(1.25, 1.22, 1.15);
        float sigM = r19.w * R3MudAt(xz, FoxEye().xz, r4.w);
        float3 below = bed * exp(-(sigA + sigS + sigM) * path) +
            (scatC * sigS + r19.xyz * sigM) / max(sigS + sigM, 1e-4) * inLight * (1.0 - exp(-(sigS + sigM) * path));
        col = below * 0.98 + float3(0.55, 0.62, 0.70) * 0.02;   // straight down: 2 % of the sky mirrored
    }
    // the walkers' legs
    float legs = min(min(length(xz - v2.xy), length(xz - v2.zw)), min(length(xz - v3.xy), length(xz - v3.zw)));
    if (legs < 0.09)
    {
        col = float3(0.08, 0.08, 0.07);
    }
    g_out[id.xy] = float4(saturate(col), 1.0);
}
