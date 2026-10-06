// River obstacles for the interaction field (ADR-0031 amendment 3, river v2): what breaks the river's
// surface, found from Fox's depth buffer at the first river draw (opaque scene complete, no water yet).
// Each depth pixel is put back into the world and compared with the river surface height under it (from
// the flow map, drawn from Fox's river meshes):
//   - from 6 cm below to 60 cm above the surface -> obstacle (Snake's legs, rocks, logs, banks at the
//     waterline): marks low byte = 255
//   - deeper below the surface -> riverbed seen through the water: that cell is open water (bit 8)
// Only things sticking out of the water count: the riverbed is always below the surface, so shallow water
// no longer reads as an obstacle (the 2026-10-05 "white banks / foam sheets" bug).
// The field (water_field_cs, river mode) makes waves only when a cell changes between open water and
// obstacle, so rocks coming on screen when the camera turns do not splash.
//
// main:       one thread per 2x2 pixels. t1 = Fox depth, u0 = marks (R32_UINT, field cells).
// cells_main: one thread per field cell: river flow from the flow map -> u1 (packed half2 m/s), which the
//             field uses to carry waves and foam downstream.
// b2 = Fox cVSScene, b12 = our water constants (flow map size/validity), t0 = flow map.
#include "water_river_tess.hlsli"

Texture2D<float> g_depth : register(t1);
RWTexture2D<uint> g_marks : register(u0);
RWTexture2D<uint> g_flowVel : register(u1);
// diagnostics (plugin log every 5 s): [0] px with depth, [1] in window, [2] over river, [3] obstacle,
// [4] open water, [5] flow map coverage at the eye, [8..10] eye from m_view, [11..13] m_eyepos
RWBuffer<uint> g_diag : register(u2);
// Ocean (no river under the point): surface = sea level + our FFT wave height there. b5 = copy of Fox's ocean
// cVSObject (m_world row 1 w = sea level), t2 = FFT displacement (3 cascades), s2 = wrap sampler.
cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};
Texture2DArray<float4> g_fftDisp : register(t2);
SamplerState g_wrap : register(s2);

float2 OceanSurfaceAt(float2 xz)
{
    if (g_w13.y < 0.5)
    {
        return 0.0;
    }
    float sea = g_w7.w != 0.0 ? g_w7.w : g_seaObj[5].w;
    float h = 0.0;
    if (g_w7.z > 0.5)
    {
        h = (g_fftDisp.SampleLevel(g_wrap, float3(xz / g_w4.x, 0), 0).y + g_fftDisp.SampleLevel(g_wrap, float3(xz / g_w4.y, 1), 0).y +
             g_fftDisp.SampleLevel(g_wrap, float3(xz / g_w4.z, 2), 0).y);   // FFT already has the height setting
    }
    return float2(sea + h, 1.0);
}

#define FIELD_N 256
#define FIELD_CELL 0.25

float4x4 Inverse(float4x4 m)
{
    float n11 = m[0][0], n12 = m[1][0], n13 = m[2][0], n14 = m[3][0];
    float n21 = m[0][1], n22 = m[1][1], n23 = m[2][1], n24 = m[3][1];
    float n31 = m[0][2], n32 = m[1][2], n33 = m[2][2], n34 = m[3][2];
    float n41 = m[0][3], n42 = m[1][3], n43 = m[2][3], n44 = m[3][3];
    float t11 = n23 * n34 * n42 - n24 * n33 * n42 + n24 * n32 * n43 - n22 * n34 * n43 - n23 * n32 * n44 + n22 * n33 * n44;
    float t12 = n14 * n33 * n42 - n13 * n34 * n42 - n14 * n32 * n43 + n12 * n34 * n43 + n13 * n32 * n44 - n12 * n33 * n44;
    float t13 = n13 * n24 * n42 - n14 * n23 * n42 + n14 * n22 * n43 - n12 * n24 * n43 - n13 * n22 * n44 + n12 * n23 * n44;
    float t14 = n14 * n23 * n32 - n13 * n24 * n32 - n14 * n22 * n33 + n12 * n24 * n33 + n13 * n22 * n34 - n12 * n23 * n34;
    float det = n11 * t11 + n21 * t12 + n31 * t13 + n41 * t14;
    float idet = 1.0 / det;
    float4x4 r;
    r[0][0] = t11 * idet;
    r[0][1] = (n24 * n33 * n41 - n23 * n34 * n41 - n24 * n31 * n43 + n21 * n34 * n43 + n23 * n31 * n44 - n21 * n33 * n44) * idet;
    r[0][2] = (n22 * n34 * n41 - n24 * n32 * n41 + n24 * n31 * n42 - n21 * n34 * n42 - n22 * n31 * n44 + n21 * n32 * n44) * idet;
    r[0][3] = (n23 * n32 * n41 - n22 * n33 * n41 - n23 * n31 * n42 + n21 * n33 * n42 + n22 * n31 * n43 - n21 * n32 * n43) * idet;
    r[1][0] = t12 * idet;
    r[1][1] = (n13 * n34 * n41 - n14 * n33 * n41 + n14 * n31 * n43 - n11 * n34 * n43 - n13 * n31 * n44 + n11 * n33 * n44) * idet;
    r[1][2] = (n14 * n32 * n41 - n12 * n34 * n41 - n14 * n31 * n42 + n11 * n34 * n42 + n12 * n31 * n44 - n11 * n32 * n44) * idet;
    r[1][3] = (n12 * n33 * n41 - n13 * n32 * n41 + n13 * n31 * n42 - n11 * n33 * n42 - n12 * n31 * n43 + n11 * n32 * n43) * idet;
    r[2][0] = t13 * idet;
    r[2][1] = (n14 * n23 * n41 - n13 * n24 * n41 - n14 * n21 * n43 + n11 * n24 * n43 + n13 * n21 * n44 - n11 * n23 * n44) * idet;
    r[2][2] = (n12 * n24 * n41 - n14 * n22 * n41 + n14 * n21 * n42 - n11 * n24 * n42 - n12 * n21 * n44 + n11 * n22 * n44) * idet;
    r[2][3] = (n13 * n22 * n41 - n12 * n23 * n41 - n13 * n21 * n42 + n11 * n23 * n42 + n12 * n21 * n43 - n11 * n22 * n43) * idet;
    r[3][0] = t14 * idet;
    r[3][1] = (n13 * n24 * n31 - n14 * n23 * n31 + n14 * n21 * n33 - n11 * n24 * n33 - n13 * n21 * n34 + n11 * n23 * n34) * idet;
    r[3][2] = (n14 * n22 * n31 - n12 * n24 * n31 - n14 * n21 * n32 + n11 * n24 * n32 + n12 * n21 * n34 - n11 * n22 * n34) * idet;
    r[3][3] = (n12 * n23 * n31 - n13 * n22 * n31 + n13 * n21 * n32 - n11 * n23 * n32 - n12 * n21 * n33 + n11 * n22 * n33) * idet;
    return r;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    g_depth.GetDimensions(w, h);
    uint2 px = id.xy * 2u;
    if (all(id.xy == 0u))
    {
        float3 e = FoxEye();
        g_diag[8] = asuint(e.x);
        g_diag[9] = asuint(e.y);
        g_diag[10] = asuint(e.z);
        g_diag[11] = asuint(g_eyepos.x);
        g_diag[12] = asuint(g_eyepos.y);
        g_diag[13] = asuint(g_eyepos.z);
        g_diag[5] = uint(RiverSurfaceAt(e.xz).y > 0.5);
    }
    if (px.x >= w || px.y >= h || (g_w10.w < 0.5 && g_w13.y < 0.5))   // no river map and no sea
    {
        return;
    }
    float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0 || d >= 1.0)
    {
        return;   // sky / cleared
    }
    InterlockedAdd(g_diag[0], 1u);
    float2 ndc = float2((px.x + 0.5) / w * 2.0 - 1.0, 1.0 - (px.y + 0.5) / h * 2.0);
    float4x4 pv = mul(float4x4(g_proj[0], g_proj[1], g_proj[2], g_proj[3]),
        float4x4(g_view[0], g_view[1], g_view[2], g_view[3]));   // rows: clip = proj * view * world (as Fox's VS)
    float4 q = mul(Inverse(pv), float4(ndc, d, 1.0));
    float3 p = q.xyz / q.w;
    if (any(abs(p.xz - FoxEye().xz) > FIELD_N * FIELD_CELL * 0.5 - 1.0))
    {
        return;   // outside the field window
    }
    InterlockedAdd(g_diag[1], 1u);
    float2 s = RiverSurfaceAt(p.xz);
    if (s.y < 0.5)
    {
        s = OceanSurfaceAt(p.xz);
    }
    if (s.y < 0.5)
    {
        return;   // no water here
    }
    InterlockedAdd(g_diag[2], 1u);
    float dy = p.y - s.x;
    uint bits = 0u;
    if (dy > -0.06 && dy < 0.6)
    {
        bits = 255u;          // breaks the surface
    }
    else if (dy <= -0.06 && dy > -4.0)
    {
        bits = 256u;          // riverbed under open water
    }
    int2 c = int2(floor(p.xz / FIELD_CELL));
    if (bits != 0u)
    {
        InterlockedAdd(g_diag[bits == 255u ? 3 : 4], 1u);
    }
    if (bits == 255u)
    {
        // a body pushes the water around it, not only the cell it stands in: 3x3 cells (0.75 m)
        [unroll]
        for (int j = -1; j <= 1; ++j)
        {
            [unroll]
            for (int i = -1; i <= 1; ++i)
            {
                InterlockedOr(g_marks[uint2((c + int2(i, j)) & (FIELD_N - 1))], 255u);
            }
        }
    }
    else if (bits != 0u)
    {
        InterlockedOr(g_marks[uint2(c & (FIELD_N - 1))], bits);
    }
}

// World cell represented by texel t for a window centred on the camera's cell (as water_field_cs).
int2 WorldCell(int2 t)
{
    int2 lo = int2(floor(FoxEye().xz / FIELD_CELL)) - FIELD_N / 2;
    int2 m = lo & (FIELD_N - 1);
    int2 dd = (t - m) & (FIELD_N - 1);
    return lo + dd;
}

[numthreads(8, 8, 1)]
void cells_main(uint3 id : SV_DispatchThreadID)
{
    if (g_w10.w < 0.5)
    {
        return;
    }
    float2 xz = (float2(WorldCell(int2(id.xy))) + 0.5) * FIELD_CELL;
    float2 v = RiverFlowAt(xz);
    if (dot(v, v) < 1e-4)
    {
        return;
    }
    v = clamp(v, -6.0, 6.0);
    uint packed = f32tof16(v.x) | (f32tof16(v.y) << 16);
    g_flowVel[id.xy] = packed == 0u ? 1u : packed;
}
