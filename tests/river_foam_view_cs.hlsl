// Offline view for tests/river_foam_test.cpp (ADR-0037 amendment 33): the synthetic river from above, the travelling foam drawn
// with the surface shader's own RaftFoamAt (src/shaders/common/river_foamraft.hlsli) and lit like the river lights it (sun x shadow
// x wrapped N.L + sky light, the pinpoint highlight on the bubbles). Banks brown, rocks grey, water darker with depth.
// b2 Fox's scene (the camera for the far map), b8 cRiverSim, b11 cView: x0 z0 (world origin of the image), pixel (m), life (s);
// L (sun direction, up = +y). t2 geom, t23 rafts, t24 bins, t25 far coverage. u0 the image (RGBA8).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#define RAFT_SHADING
#include "river_common.hlsli"
#include "river_foamraft.hlsli"

cbuffer cView : register(b11)
{
    float4 v0;   // x0, z0, pixel size (m), fade time (s)
    float4 v1;   // sun direction (xyz), w 1 = the far map only (no near rafts)
    float4 v2;   // x, y image size (pixels)
};

Texture2D<float4> g_geomIn : register(t2);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w = (uint)v2.x, h = (uint)v2.y;
    if (id.x >= w || id.y >= h)
    {
        return;
    }
    // image row 0 = north (largest z)
    float2 xz = float2(v0.x + (id.x + 0.5) * v0.z, v0.y + (h - 1 - id.y + 0.5) * v0.z);
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    float4 G = InWindow(c, lo) ? g_geomIn.Load(int3(TexelOf(c), 0)) : float4(0.0, KIND_NONE, 0.0, 0.0);
    float3 col;
    if (G.y == KIND_OBSTACLE)
    {
        col = float3(0.33, 0.32, 0.30);
    }
    else if (G.y != KIND_WATER)
    {
        col = float3(0.30, 0.25, 0.18);
    }
    else
    {
        float3 L = normalize(v1.xyz);
        float3 sun = float3(1.0, 0.95, 0.85);
        float3 amb = float3(0.30, 0.34, 0.40);
        float3 water = lerp(float3(0.20, 0.22, 0.18), float3(0.06, 0.12, 0.13), saturate(G.x / 0.35));
        float3 Hv = normalize(L + float3(0.0, 1.0, 0.0));
        RaftFoam f;
        if (v1.w > 0.5)
        {
            // far map only: as seen beyond the near window
            float2 eye = FoxEye().xz;
            float2 gp = xz / kRaftFarCell - 0.5;
            int2 i0 = int2(floor(gp));
            float2 fr = gp - float2(i0);
            uint m = (uint)RAFT_FAR_N - 1u;
            float c00 = (float)g_raftFar.Load(int3(uint2(i0) & m, 0));
            float c10 = (float)g_raftFar.Load(int3(uint2(i0 + int2(1, 0)) & m, 0));
            float c01 = (float)g_raftFar.Load(int3(uint2(i0 + int2(0, 1)) & m, 0));
            float c11 = (float)g_raftFar.Load(int3(uint2(i0 + int2(1, 1)) & m, 0));
            float C = lerp(lerp(c00, c10, fr.x), lerp(c01, c11, fr.x), fr.y) / kRaftFarScale;
            float cov = 1.0 - exp(-C * 1.6);
            float lace = RaftNoise(xz / 0.06, 77u) * 0.6 + RaftNoise(xz / 0.025, 78u) * 0.4;
            f.a = saturate((lace - (1.0 - cov)) * 2.5) * 0.85 * saturate(cov * 4.0);
            f.albedo = float3(0.88, 0.87, 0.84);
            f.n = float3(0.0, 1.0, 0.0);
            f.spark = 0.0;
        }
        else
        {
            f = RaftFoamAt(xz, v0.z, FoxEye().xz, Hv, v0.w, RaftNoise(xz / 0.06, 77u) * 0.6 + RaftNoise(xz / 0.025, 78u) * 0.4);
        }
        float wrapNL = saturate((dot(f.n, L) + 0.3) / 1.3);
        float3 foam = f.albedo * (amb + sun * wrapNL) * 0.85;
        col = lerp(water, foam, f.a) + sun * f.spark;
    }
    g_out[id.xy] = float4(saturate(col), 1.0);
}
