// Edge-aware 5 x 5 blur of the two half-res near-field results (voxel_nf_cs.hlsl): depth and normal weights so light does not
// bleed across silhouettes. Spatial only (no history).
// FILL_HOLES (ADR-0044 B1, the ray-traced GI on its own, rt_resolve_cs.hlsl): every sample is also weighted by its R.a (fade =
// "a ray result belongs to this pixel"), so pixels without one (fast turns, moving things) take their valid neighbours' light
// instead of passing Fox's ambient through; with no valid neighbour they stay neutral (Fox's ambient).
// FILL_PYRAMID (with FILL_HOLES; rt_resolve_cs.hlsl g_rtP2.z): the resolve marks a pixel without a ray result with a negative
// fade and its sky model's guess Rm in rgb. With no valid neighbour in the 5 x 5 it takes Rm x the nearest pixels' C (ray
// result / their guess) from the fill pyramid (t4, rt_fill_pyr_cs.hlsl; s0 linear), read from fine to coarse, so any hole,
// however wide (the strip of a fast turn), gets what the rays found nearby in this light; no rays anywhere: the guess alone.
// t0 depth, t1 Fox G-buffer normal, t2 raw B (H, T), t3 raw R (ratio, fade); u0 blurred B, u1 blurred R; b2 cPSScene, b13 sizes.
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_inB : register(t2);
Texture2D g_inR : register(t3);
RWTexture2D<float4> g_outB : register(u0);
RWTexture2D<float4> g_outR : register(u1);
#ifdef FILL_PYRAMID
Texture2D<float4> g_pyr : register(t4);
SamplerState g_lin : register(s0);

// the nearest rays' C at this pixel: each level's mean C (premultiplied by coverage) composited front to back, finest first
float3 PyrC(int2 hp, int2 hs)
{
    uint w;
    uint h;
    uint levels;
    g_pyr.GetDimensions(0, w, h, levels);
    float2 uv = (float2(hp) + 0.5) / float2(hs);
    float3 c = 0.0;
    float a = 0.0;
    [loop]
    for (uint l = 1; l < levels && a < 0.99; ++l)
    {
        float4 v = g_pyr.SampleLevel(g_lin, uv, (float)l);
        if (v.a > 1e-5)
        {
            float k = (1.0 - a) * saturate(v.a * 4.0);
            c += k * v.rgb / v.a;
            a += k;
        }
    }
    return a > 1e-4 ? c / a : float3(1.0, 1.0, 1.0);
}
#endif

float ViewZ(float d)
{
    return g_scene[21].z / (d - g_scene[21].w);
}

float3 Nrm(int2 fpx)
{
    float3 enc = g_normal.Load(int3(fpx, 0)).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = 2.0 * enc.z * enc.z - 1.0;
    float k = 1.0 - nz * nz;
    float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
    return normalize(float3(n2, nz));
}

#ifdef FILL_SURFACE
// FILL_SURFACE (with FILL_PYRAMID; [lighting] rt_fill_surface): before the pyramid, the nearest pixels with a ray result on
// the same surface (on this pixel's plane, facing the same way), along rings out to 64 half-res pixels, nearest ring first.
// A surface a moving camera uncovers behind a pole, a TV or a character is filled from its own visible part instead of the
// pyramid's mean, which carried the foreground's light into it and dragged it along with the camera (the RTGI v2 "geometry
// trail", 2026-10-20; tools/rtgi_fill_test.py: shed, 0.4 m sideways, uncovered pixels 2.1x too bright -> 1.24x). Returns C
// (the rays' correction, the pyramid's mip 0), or -1 when no ring has one (a face nothing showed yet): then the pyramid.
static const int kFillRings[10] = { 3, 4, 6, 8, 11, 16, 23, 32, 45, 64 };

float3 ViewPos(int2 fp, float d)
{
    float vz = ViewZ(d);
    float2 clip = float2((fp.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (fp.y + 0.5) / g_size.w * 2.0);
    return float3((clip - g_scene[28].xy) * g_scene[21].xy * vz, vz);
}

float3 SurfaceC(int2 hp0, int2 hs, int2 fmax, float3 pc, float3 nc)
{
    const float tol = 0.02 * length(pc) + 0.05;
    [loop]
    for (int i = 0; i < 10; ++i)
    {
        const float r = (float)kFillRings[i];
        const float a0 = (i & 1) != 0 ? 0.3926991 : 0.0;
        float3 s = 0.0;
        float ws = 0.0;
        [loop]
        for (int k = 0; k < 8; ++k)
        {
            float a = 0.7853982 * (float)k + a0;
            int2 hp = clamp(hp0 + int2(round(float2(cos(a), sin(a)) * r)), int2(0, 0), hs - 1);
            float4 c = g_pyr.Load(int3(hp, 0));
            if (c.a <= 0.0)
            {
                continue;
            }
            int2 fp = clamp(hp * 2 + 1, int2(0, 0), fmax);
            float d = g_depth.Load(int3(fp, 0));
            if (d <= 0.0)
            {
                continue;
            }
            float w = exp(-abs(dot(ViewPos(fp, d) - pc, nc)) / tol) * pow(saturate(dot(Nrm(fp), nc)), 8.0) * c.a;
            s += w * c.rgb / c.a;
            ws += w;
        }
        if (ws > 0.05)
        {
            return s / ws;
        }
    }
    return float3(-1.0, -1.0, -1.0);
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 hs = int2(g_size.xy);
    if (any(id.xy >= uint2(hs)))
    {
        return;
    }
    int2 fmax = int2(g_size.zw) - 1;
    int2 cpx = clamp(int2(id.xy) * 2 + 1, int2(0, 0), fmax);
    float dc = g_depth.Load(int3(cpx, 0));
    float4 b = g_inB.Load(int3(id.xy, 0));
    float4 r = g_inR.Load(int3(id.xy, 0));
    if (dc > 0.0)
    {
        float zc = ViewZ(dc);
        float3 nc = Nrm(cpx);
        float4 sb = 0.0;
        float4 sr = 0.0;
        float wsum = 0.0;
        [loop]
        for (int dy = -2; dy <= 2; ++dy)
        {
            for (int dx = -2; dx <= 2; ++dx)
            {
                int2 hp = clamp(int2(id.xy) + int2(dx, dy), int2(0, 0), hs - 1);
                int2 fp = clamp(hp * 2 + 1, int2(0, 0), fmax);
                float d = g_depth.Load(int3(fp, 0));
                if (d <= 0.0)
                {
                    continue;
                }
                float wz = exp(-abs(ViewZ(d) - zc) / (0.03 * zc + 0.05));
                float wn = pow(saturate(dot(Nrm(fp), nc)), 8.0);
                float w = wz * wn * exp(-0.18 * float(dx * dx + dy * dy));
                float4 rs = g_inR.Load(int3(hp, 0));
#ifdef FILL_HOLES
                w *= saturate(rs.a);
#endif
                sb += g_inB.Load(int3(hp, 0)) * w;
                sr += rs * w;
                wsum += w;
            }
        }
#ifdef FILL_PYRAMID
        if (wsum <= 1e-4 && r.a < 0.0)
        {
            float3 C = float3(-1.0, -1.0, -1.0);
#ifdef FILL_SURFACE
            C = SurfaceC(int2(id.xy), hs, fmax, ViewPos(cpx, dc), nc);
#endif
            C = C.x >= 0.0 ? C : PyrC(int2(id.xy), hs);
            r = float4(clamp(r.rgb * C, 0.0, 8.0), -r.a);   // 8: the resolve's own limit
        }
#elif defined(FILL_HOLES)
        if (wsum <= 1e-4 && saturate(r.a) <= 0.0)
        {
            // no valid neighbour on the same surface (a moving character, the edge of a fast turn): the light ratio of what is
            // around it, wider and regardless of depth, so it is not left with the game's flat ambient (13 x 13, every 2nd)
            [loop]
            for (int ey = -6; ey <= 6; ey += 2)
            {
                for (int ex = -6; ex <= 6; ex += 2)
                {
                    int2 hp = clamp(int2(id.xy) + int2(ex, ey), int2(0, 0), hs - 1);
                    float4 rs = g_inR.Load(int3(hp, 0));
                    float w = saturate(rs.a) * exp(-0.04 * float(ex * ex + ey * ey));
                    sb += g_inB.Load(int3(hp, 0)) * w;
                    sr += rs * w;
                    wsum += w;
                }
            }
            // still nothing (a strip at the screen edge that turned into view since the rays were traced): the nearest ring,
            // 16 .. 128 half-res pixels out, that holds valid results, so the edge of a dark place stays dark instead of
            // flashing to the game's brighter ambient for the frames the rays need to catch up
            [loop]
            for (int ring = 16; ring <= 128 && wsum <= 1e-4; ring *= 2)
            {
                for (int k = 0; k < 8; ++k)
                {
                    float a = 0.7853982 * float(k);
                    int2 hp = clamp(int2(id.xy) + int2(round(float2(cos(a), sin(a)) * float(ring))), int2(0, 0), hs - 1);
                    float4 rs = g_inR.Load(int3(hp, 0));
                    float w = saturate(rs.a);
                    sb += g_inB.Load(int3(hp, 0)) * w;
                    sr += rs * w;
                    wsum += w;
                }
            }
        }
#endif
        if (wsum > 1e-4)
        {
            b = sb / wsum;
            r = sr / wsum;
        }
    }
#ifdef FILL_PYRAMID
    r.a = abs(r.a);   // a hole marker that got no fill (no depth) leaves as its plain fade
#endif
    g_outB[id.xy] = b;
    g_outR[id.xy] = r;
}
