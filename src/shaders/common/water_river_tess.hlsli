#ifndef MGSVCS_WATER_RIVER_TESS_HLSLI
#define MGSVCS_WATER_RIVER_TESS_HLSLI

// GAME_BUILD: 1.0.15.4
// 3D rivers (ADR-0031 amendment 3): tessellate Fox's own river meshes (TppPrimRiverTl / Ol draws are
// triangle lists) and displace them, keeping Fox's vertex and pixel shaders. The control point is
// exactly Fox's river VS output (VS 92210d1703fadd70 / 7764cb7bf24c6b10, identical signatures), so the
// hull shader passes it through and the domain shader hands Fox's pixel shader the same inputs, with
// position-dependent ones recomputed and the tangent frame tilted to match the displacement.

struct RiverCP
{
    float4 color : COLOR0;
    float4 pos : SV_Position;     // clip space
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;        // z = view distance (clip w)
    float4 t2 : TEXCOORD2;        // cascade-0 shadow position
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;     // world position
    float3 tbn0 : TEXCOORD6;
    float3 tbn1 : TEXCOORD7;
    float3 tbn2 : TEXCOORD8;
};

struct RiverPC
{
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

// Fox's VS scene constants (same buffer the VS reads, b2).
cbuffer cVSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
    float4 g_viewportSize;   // xy = viewport size
};

// Our settings (b12, same buffer as the water pixel shaders).
cbuffer cMgsvcsWater : register(b12)
{
    float4 g_w0;   // y time
    float4 g_w1;
    float4 g_w2;
    float4 g_w3;
    float4 g_w4;
    float4 g_w5;
    float4 g_w6;
    float4 g_w7;
    float4 g_w8;
    float4 g_w9;   // z river wave amplitude (m), w tessellation target edge (pixels)
    float4 g_w10;  // x debug (1 forced waves, 2 gates, 3 flow map), w flow map in use
    float4 g_w11;  // x assumed flow speed (m/s), y wavelength scale, zw per-draw uv velocity (0 = from the mesh)
    float4 g_w12;  // x interaction height scale (field metres -> surface), y interaction field valid
    float4 g_w13;  // caustics: x surface map valid, y ocean present (sea level copied), z underwater strength, w reflected strength
};

// Interaction field (water_field_cs, river mode): 64 m around the camera, 0.25 m cells, addressed by world
// cell mod 256, so a wrap sampler at world xz / 64 reads it directly. x = height (m).
Texture2D<float4> g_field : register(t1);
SamplerState g_fieldSampler : register(s1);
#define FIELD_SIZE 64.0
#define FIELD_FADE_START 24.0
#define FIELD_FADE_END 30.0

// River flow map (water_river_flow_*): world-space flow (m/s) in rg, coverage in b, built from the river
// meshes themselves top-down. Every river and overlay draw reads the same map, so the displacement is a
// function of world position only (no cracks, overlays stay on the surface).
Texture2D<float4> g_riverFlow : register(t0);
SamplerState g_riverFlowSampler : register(s0);

#define TESS_MAX_DIST 50.0
#define WAVE_FADE_START 25.0

// Exactly what Fox's river VS does: clip = m_projection * (m_view * world). In-game, m_projectionView
// and m_eyepos did not match the world the river is drawn in (2026-10-05: a fade from m_eyepos removed
// every wave, obstacles found nothing), so everything here uses m_view / m_projection only.
float4 ViewOf(float3 p)
{
    float4 q = float4(p, 1.0);
    return float4(dot(g_view[0], q), dot(g_view[1], q), dot(g_view[2], q), dot(g_view[3], q));
}

float4 ClipOf(float3 p)
{
    float4 v = ViewOf(p);
    return float4(dot(g_proj[0], v), dot(g_proj[1], v), dot(g_proj[2], v), dot(g_proj[3], v));
}

// Camera position from the (rigid) view matrix: eye = -R^T t.
float3 FoxEye()
{
    float3 t = float3(g_view[0].w, g_view[1].w, g_view[2].w);
    return -(g_view[0].xyz * t.x + g_view[1].xyz * t.y + g_view[2].xyz * t.z);
}

// ---- smooth 3D gradient noise (world xz + time), analytic-free: gradient by finite differences
float3 Hash33(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx) * 2.0 - 1.0;
}

float GradNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float n000 = dot(Hash33(i + float3(0, 0, 0)), f - float3(0, 0, 0));
    float n100 = dot(Hash33(i + float3(1, 0, 0)), f - float3(1, 0, 0));
    float n010 = dot(Hash33(i + float3(0, 1, 0)), f - float3(0, 1, 0));
    float n110 = dot(Hash33(i + float3(1, 1, 0)), f - float3(1, 1, 0));
    float n001 = dot(Hash33(i + float3(0, 0, 1)), f - float3(0, 0, 1));
    float n101 = dot(Hash33(i + float3(1, 0, 1)), f - float3(1, 0, 1));
    float n011 = dot(Hash33(i + float3(0, 1, 1)), f - float3(0, 1, 1));
    float n111 = dot(Hash33(i + float3(1, 1, 1)), f - float3(1, 1, 1));
    return lerp(lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
                lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y), u.z);
}

// Calm river surface height (metres, before amplitude): three octaves, slowly evolving.
float RiverHeight(float2 xz, float t)
{
    return GradNoise(float3(xz / 2.4, t * 0.30)) * 0.60 +
           GradNoise(float3(xz / 1.0, t * 0.55 + 7.1)) * 0.28 +
           GradNoise(float3(xz / 0.45, t * 0.90 + 3.3)) * 0.12;
}

// The flow map is anchored to the world, not the camera: texel = world cell (0.5 m) mod 256, so it
// stays valid across frames and each river draw adds itself when Fox draws it (Fox streams river
// vertices through a per-frame ring buffer: a copy for later is not reliable, in-game 2026-10-05).
// b = 1 + the 128 m world tile that wrote the texel, so data left over from 128 m away never reads as river.
#define FLOW_N 256
#define FLOW_CELL 0.5
#define FLOW_TILE (FLOW_N * FLOW_CELL)

float RiverFlowStamp(int2 tile)
{
    return 1.0 + float((tile.x + 2048) * 4096 + (tile.y + 2048));   // exact in float32 (< 2^24)
}

// Texel for world cell c, with x,y = flow (m/s), z = coverage (0/1), w = surface height.
float4 RiverFlowCell(int2 c)
{
    float4 f = g_riverFlow.Load(int3(c & (FLOW_N - 1), 0));
    int2 tile = int2(floor(float2(c) / FLOW_N));
    bool ok = abs(f.b - RiverFlowStamp(tile)) < 0.5;
    return ok ? float4(f.rg, 1.0, f.a) : 0.0;
}

// Bilinear over valid texels: flow premultiplied by coverage (fades to still water at the banks).
float4 RiverFlowBilinear(float2 xz)
{
    float2 p = xz / FLOW_CELL - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 a = RiverFlowCell(i);
    float4 b = RiverFlowCell(i + int2(1, 0));
    float4 c = RiverFlowCell(i + int2(0, 1));
    float4 d = RiverFlowCell(i + int2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Flow (m/s, world xz), smoothed over ~3 m so seams between river meshes blend.
float2 RiverFlowAt(float2 xz)
{
    if (g_w10.w < 0.5)
    {
        return 0.0;
    }
    float e = 1.5;
    float2 f = RiverFlowBilinear(xz).rg + RiverFlowBilinear(xz + float2(e, 0)).rg + RiverFlowBilinear(xz - float2(e, 0)).rg +
               RiverFlowBilinear(xz + float2(0, e)).rg + RiverFlowBilinear(xz - float2(0, e)).rg;
    return f / 5.0;
}

// River surface at world xz (nearest texel): x = height, y = coverage.
float2 RiverSurfaceAt(float2 xz)
{
    float4 f = RiverFlowCell(int2(floor(xz / FLOW_CELL)));
    return float2(f.w, f.z);
}

#define RIVER_FLOW_PERIOD 1.6

// Flowing surface: the calm pattern in the flow's frame (crests across the current, shorter along it),
// carried downstream with two staggered phases (Vlachos flow maps), variance-preserving blend.
// No rotation into the flow's frame: rotating ABSOLUTE world coordinates (~1500 m) by a direction that varies
// across the river shears the pattern (0.06 deg of flow change moves it 1.5 m) into straight tear lines in
// bends (found 2026-10-06 in the caustics, same function). Only the flow-map offset carries it downstream.
float RiverFlowHeight(float2 xz, float t, float2 flow)
{
    float lambda = max(g_w11.y, 0.1);
    float ph0 = frac(t / RIVER_FLOW_PERIOD);
    float ph1 = frac(t / RIVER_FLOW_PERIOD + 0.5);
    float wA = 1.0 - abs(1.0 - 2.0 * ph0);
    float wB = 1.0 - wA;
    float hA = RiverHeight((xz - flow * (ph0 * RIVER_FLOW_PERIOD)) / lambda, t);
    float hB = RiverHeight((xz - flow * (ph1 * RIVER_FLOW_PERIOD)) / lambda + 17.3, t);
    return (hA * wA + hB * wB) * rsqrt(max(wA * wA + wB * wB, 1e-4));
}

// ---- hull
RiverPC RiverPatchConstants(InputPatch<RiverCP, 3> p)
{
    RiverPC o;
    float target = max(g_w9.w, 2.0);
    float2 vp = g_viewportSize.xy;
    float2 s[3];
    bool nearAny = false;
    bool flatAll = true;
    [unroll]
    for (int k = 0; k < 3; ++k)
    {
        float w = max(p[k].pos.w, 1e-3);
        s[k] = p[k].pos.xy / w * 0.5 * vp;
        nearAny = nearAny || (p[k].pos.w < TESS_MAX_DIST && p[k].pos.w > 0.0);
        flatAll = flatAll && (normalize(p[k].tbn2).y > 0.6);
    }
    bool dbg = g_w10.x > 0.5;
    bool on = (nearAny || dbg) && (flatAll || dbg) && (g_w9.z > 0.0 || g_w12.y > 0.5 || dbg);
    o.edge[0] = on ? clamp(length(s[1] - s[2]) / target, 1.0, 32.0) : 1.0;
    o.edge[1] = on ? clamp(length(s[2] - s[0]) / target, 1.0, 32.0) : 1.0;
    o.edge[2] = on ? clamp(length(s[0] - s[1]) / target, 1.0, 32.0) : 1.0;
    o.inside = (o.edge[0] + o.edge[1] + o.edge[2]) / 3.0;
    return o;
}

// ---- domain
RiverCP RiverDomain(RiverPC pc, float3 b, const OutputPatch<RiverCP, 3> p)
{
    RiverCP o;
#define BARY(f) (p[0].f * b.x + p[1].f * b.y + p[2].f * b.z)
    o.color = BARY(color);
    o.uv0 = BARY(uv0);
    o.uv1 = BARY(uv1);
    o.t1 = BARY(t1);
    o.t2 = BARY(t2);
    o.t3 = BARY(t3);
    o.tbn0 = BARY(tbn0);
    o.tbn1 = BARY(tbn1);
    o.tbn2 = BARY(tbn2);
    float3 wp = BARY(world);
    float4 clip0 = BARY(pos);
#undef BARY
    float3 n = normalize(o.tbn2);
    float dist = clip0.w;   // view depth (Fox's own; does not depend on reading the eye position)
    float flat = saturate((n.y - 0.6) * 5.0);
    float amp = g_w9.z * saturate(1.0 - (dist - WAVE_FADE_START) / (TESS_MAX_DIST - WAVE_FADE_START)) * flat;
    float fieldAmp = g_w12.y > 0.5 ? g_w12.x * saturate(1.0 - (dist - FIELD_FADE_START) / (FIELD_FADE_END - FIELD_FADE_START)) * flat : 0.0;
    if (g_w10.x > 2.5)
    {
        // flow map view: green = river found in the flow map here, red = not
        float cov = RiverSurfaceAt(wp.xz).y;
        o.color.rgb *= cov > 0.5 ? float3(0.4, 1.0, 0.4) : float3(1.0, 0.3, 0.3);
    }
    else if (g_w10.x > 1.5)
    {
        o.color.rgb *= amp > 0.0 ? float3(0.4, 1.0, 0.4) : float3(0.4, 0.4, 1.0);   // gates view
    }
    else if (g_w10.x > 0.5)
    {
        // debug: proves this domain shader draws what is on screen (red) and that displacement shows
        amp = 0.5;
        o.color.rgb *= float3(1.0, 0.25, 0.25);
    }
    if (amp > 0.0 || fieldAmp > 0.0)
    {
        float t = g_w0.y;
        float e = 0.05;
        float2 flow = RiverFlowAt(wp.xz);
        float h = 0.0, hx = 0.0, hz = 0.0;
        if (amp > 0.0)
        {
            h = RiverFlowHeight(wp.xz, t, flow) * amp;
            hx = RiverFlowHeight(wp.xz + float2(e, 0.0), t, flow) * amp;
            hz = RiverFlowHeight(wp.xz + float2(0.0, e), t, flow) * amp;
        }
        float2 grad = float2(hx - h, hz - h) / e;
        if (fieldAmp > 0.0)
        {
            // wakes, ripples and bow waves from the interaction field
            float fe = FIELD_SIZE / 256.0;
            float f0 = g_field.SampleLevel(g_fieldSampler, wp.xz / FIELD_SIZE, 0).x;
            float fx = g_field.SampleLevel(g_fieldSampler, (wp.xz + float2(fe, 0.0)) / FIELD_SIZE, 0).x;
            float fz = g_field.SampleLevel(g_fieldSampler, (wp.xz + float2(0.0, fe)) / FIELD_SIZE, 0).x;
            h += f0 * fieldAmp;
            grad += float2(fx - f0, fz - f0) / fe * fieldAmp;
        }
        float3 disp = n * h;
        // shading: tilt Fox's tangent frame to the displaced surface (its PS lights through it)
        float3 n2 = normalize(n - float3(grad.x, 0.0, grad.y));
        float3 axis = cross(n, n2);
        float s = length(axis);
        if (s > 1e-5)
        {
            float c = dot(n, n2);
            axis /= s;
            // Rodrigues rotation of each frame vector (keeps their lengths)
            o.tbn0 = o.tbn0 * c + cross(axis, o.tbn0) * s + axis * dot(axis, o.tbn0) * (1.0 - c);
            o.tbn1 = o.tbn1 * c + cross(axis, o.tbn1) * s + axis * dot(axis, o.tbn1) * (1.0 - c);
            o.tbn2 = o.tbn2 * c + cross(axis, o.tbn2) * s + axis * dot(axis, o.tbn2) * (1.0 - c);
        }
        wp += disp;
        float4 clip = ClipOf(wp);
        // keep Fox's own interpolated values where nothing moved; shift the position-dependent ones
        o.pos = clip0 + (clip - ClipOf(wp - disp));
        o.t1.z += (clip.w - ClipOf(wp - disp).w);
    }
    else
    {
        o.pos = clip0;
    }
    o.world = wp;
    return o;
}

#endif
