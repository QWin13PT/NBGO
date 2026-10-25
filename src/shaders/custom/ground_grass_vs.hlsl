// GAME_BUILD: 1.0.15.4
// ORIGINAL_HASH: 1bd79dceb3e4db32 (fox3ddf_fast_wave2_clone_vs: Fox's instanced grass)
// Grass that bends and stays flattened (ADR-0051): Fox's grass vertex shader rewritten from its disassembly (scratch
// only; nothing pasted) so a bend can follow Fox's own wind. Without GRASS_BEND (or with no trample) it must reproduce
// Fox's outputs exactly (tests/emu/run_grass_vs_emu.bat streams both and compares every vertex).
//
// Fox's maths: the blade card is placed by a 3 x 4 instance matrix (TEXCOORD2..4, TEXCOORD5.xy = phase and sway
// strength); wind = normalize(materials[2].xyz) * (strength * materials[3].y * sin(phase + materials[3].x) +
// materials[2].w), plus materials[4].xyz * materials[3].y, all scaled by a tip weight from the uv (1 at the tip, 0 at
// the root); the normal leans up with the wind. Positions are projected camera-relative (eye subtracted first).
//
// GRASS_BEND (ADR-0051): after the wind, the whole blade is rotated about its root (the instance origin) away from
// whatever pressed the ground there, by up to g_grass.x radians, from the trample field of the footprint contact map
// (ground_prints.hlsl cell_main): rises at once where a leg, a hoof or a body moves through, recovers over time.
//
// GRASS_PLACE (offline test 2026-10-25, tests/emu/run_grass_place_emu.bat): copies dropped, resized and dried from the
// ground field (ground_field_cs.hlsl) + a patch noise (grass_place.hlsli: cGrassPlace b13, field t6 / s1). Not wired
// into the plugin.

cbuffer cVSScene : register(b2)
{
    float4 m_projectionView[4];
    float4 m_projection[4];
    float4 m_view[4];
    float4 m_shadowProjection[4];
    float4 m_shadowProjection2[4];
    float4 m_eyepos;
    float4 m_projectionParam;
    float4 m_viewportSize;
    float4 m_exposure;
    float4 m_fogParam[3];
    float4 m_fogColor;
    float4 m_cameraCenterOffset;
    float4 m_shadowMapResolutions;
};

cbuffer cVSMaterial : register(b4)
{
    float4 m_materials[8];   // [1].zw tip weight across (power, bias), [2] wind direction + base sway, [3] (phase,
                             // amount, along power, along bias), [4] constant push, [5].w normal lean from the sway
};

struct VsIn
{
    float4 pos : POSITION;
    float4 normal : NORMAL;
    float4 tangent : TANGENT;
    uint4 blendIndices : BLENDINDICES;
    float4 blendWeight : BLENDWEIGHT;
    float2 uv : TEXCOORD0;
    float2 uv1 : TEXCOORD1;
    float4 row0 : TEXCOORD2;   // instance matrix rows (world = row . pos)
    float4 row1 : TEXCOORD3;
    float4 row2 : TEXCOORD4;
    float4 inst : TEXCOORD5;   // x sway phase, y sway strength (also COLOR.w)
};

struct VsOut
{
    float4 pos : SV_Position;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float3 tangent : TEXCOORD5;
    float3 binormal : TEXCOORD6;
    float3 normal : TEXCOORD7;
};

#ifdef GRASS_BEND
// Same layout as cGround in ground_prints.hlsl (mgsvcs_ground.h GroundParams): keep in step.
cbuffer cGround : register(b12)
{
    float4 g0;   // x cell size (m), y range (m)
    float4 g1;
    float4 g2;
    float4 g3;
    float4 g4;
    float4 g5;
    float4 g6;   // x max bend (radians), y sample radius (m), z grass bend on
    float4 g7;   // x low-body height (m), y low-body press, z rain level (0..1), w terrain layer tables on
    float4 g8;   // contact from below (amendment 6): x live, yz window origin cell (x, z), w lowest height (m)
    float4 g_layerAfgh[4];   // softness per terrain layer, Afghanistan atlas (FINDINGS "Terrain layers"); +2 = mud
    float4 g_layerMafr[4];   // the same for Africa
    float4 g_soft[64];
};
Texture2D<float> t_trample : register(t5);   // trample amount per cell (0..1), filterable, wraps with the world
SamplerState s_gLinearWrap : register(s0);

#define GN 2048

float Trample(float2 xz)
{
    return t_trample.SampleLevel(s_gLinearWrap, xz / (g0.x * GN), 0);
}

// Rodrigues rotation of v about the unit axis k by angle a.
float3 Rotate(float3 v, float3 k, float a)
{
    float s, c;
    sincos(a, s, c);
    return v * c + cross(k, v) * s + k * dot(k, v) * (1.0 - c);
}

// Bend of a blade rooted at o: how far (radians) and about which axis. Direction = away from the most pressed side
// (gradient of the trample field round the root); on a flat trail, a direction hashed from the root position.
bool BladeBend(float3 o, out float3 axis, out float angle)
{
    axis = float3(1.0, 0.0, 0.0);
    angle = 0.0;
    if (g6.z < 0.5 || any(abs(o.xz - m_eyepos.xz) > g0.y))
    {
        return false;
    }
    float r = g6.y;
    float t0 = Trample(o.xz);
    float tx = Trample(o.xz + float2(r, 0.0)) - Trample(o.xz - float2(r, 0.0));
    float tz = Trample(o.xz + float2(0.0, r)) - Trample(o.xz - float2(0.0, r));
    float amount = saturate(max(t0, 0.5 * max(abs(tx), abs(tz))));
    if (amount < 1e-3)
    {
        return false;
    }
    float2 g = float2(tx, tz);
    float2 away;
    if (dot(g, g) > 1e-6)
    {
        away = -normalize(g);
    }
    else
    {
        float h = frac(sin(dot(floor(o.xz * 20.0), float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
        away = float2(cos(h), sin(h));
    }
    axis = normalize(float3(away.y, 0.0, -away.x));   // up x away: tips go towards `away`
    angle = amount * g6.x;
    return true;
}
#endif

#ifdef GRASS_PLACE
// Grass from the real ground (analysis/grass_placement_recon.md, rules shared in grass_place.hlsli): per copy, from its
// root, the ground field (wet / harsh / track / under water) and a patch noise decide whether it stays, its size and how
// dry it looks. Wet ground near water and in hollows: every copy, tall, green. Dry ground: fewer, shorter, straw. Slopes,
// rock and tracks: thinned and short. In water: only a few tall reeds where it is shallow. Every input is the copy's root
// position, which Fox uploads bit-identical every frame, so nothing flickers. Copies are only removed or resized, never
// moved, so the grass stays inside Fox's own patches (the areas stealth knows about).
#include "grass_place.hlsli"
#endif

VsOut vs_main(VsIn i)
{
    VsOut o;
    float3 w = float3(dot(i.pos, i.row0), dot(i.pos, i.row1), dot(i.pos, i.row2));
    float3 n = float3(dot(i.normal.xyz, i.row0.xyz), dot(i.normal.xyz, i.row1.xyz), dot(i.normal.xyz, i.row2.xyz));
    float3 t = float3(dot(i.tangent.xyz, i.row0.xyz), dot(i.tangent.xyz, i.row1.xyz), dot(i.tangent.xyz, i.row2.xyz));

    // tip weight: along the blade (1 - v) and across it (|u|)
    float along = saturate(exp2(log2(saturate(1.0 - i.uv.y) + 0.00001) * m_materials[3].z) + m_materials[3].w);
    float across = saturate(exp2(log2(max(-i.uv.x, i.uv.x) + 0.00001) * m_materials[1].z) + m_materials[1].w);
    float weight = along * across;

    // wind
    float3 dir = m_materials[2].xyz + 0.0;
    float len = sqrt(dot(dir, dir));
    dir = len == 0.0 ? dir : dir / len;
    float s = sin(i.inst.x + m_materials[3].x);
    float sway = i.inst.y * m_materials[3].y * s + m_materials[2].w;
    float3 p = dir * sway * weight + w;
    p += weight * m_materials[4].xyz * m_materials[3].y;
    float3 lean = n + weight * float3(0.0, 1.0, 0.0) * m_materials[3].y;
    lean = lean * rsqrt(dot(lean, lean));
    n = n + (lean - n) * (max(-s, s) * m_materials[5].w);
    n = n * rsqrt(dot(n, n));

#ifdef GRASS_BEND
    float3 axis;
    float angle;
    float3 root = float3(i.row0.w, i.row1.w, i.row2.w);
    if (BladeBend(root, axis, angle))
    {
        p = root + Rotate(p - root, axis, angle);
        n = Rotate(n, axis, angle);
        t = Rotate(t, axis, angle);
    }
#endif

    // Fox's COLOR0.rgb (its PS reads only .a). GRASS_PLACE, for our PS: r = dryness, g = height up the blade (0 root,
    // 1 tip, from the uv Fox's wind uses), b = moisture
    float3 tint = float3(1.0, 1.0, 1.0);
    float fade = i.inst.y;
#ifdef GRASS_PLACE
    if (gp0.x > 0.5)
    {
        float3 o = float3(i.row0.w, i.row1.w, i.row2.w);
        float dryness, moisture;
        float k = GpCopyScale(o, dryness, moisture);
        k = distance(o, m_eyepos.xyz) < gp5.w ? 0.0 : k;   // nearer than this our blades draw this copy (ADR-0065)
        float3 d = p - o;
        d.y *= 1.0 + gp2.x * (1.0 - dryness);
        p = o + d * k;
        tint = float3(dryness, saturate(1.0 - i.uv.y), moisture);
        if (gp6.y > 0.0)
        {
            fade *= smoothstep(gp6.x, gp6.y, distance(o, m_eyepos.xyz));   // near the camera our plants take over
        }
    }
#endif

    // camera-relative projection
    float3 rel = p - m_eyepos.xyz;
    float4 v = float4(dot(rel, m_view[0].xyz), dot(rel, m_view[1].xyz), dot(rel, m_view[2].xyz), 1.0);
    o.pos = float4(dot(v, m_projection[0]), dot(v, m_projection[1]), dot(v, m_projection[2]), dot(v, m_projection[3]));

    float3 nv = float3(dot(n, m_view[0].xyz), dot(n, m_view[1].xyz), dot(n, m_view[2].xyz));
    nv = nv * rsqrt(dot(nv, nv));
    float3 tv = float3(dot(t, m_view[0].xyz), dot(t, m_view[1].xyz), dot(t, m_view[2].xyz));
    tv = tv * rsqrt(dot(tv, tv));
    float3 b = cross(nv, tv);
    b = b * rsqrt(dot(b, b)) * i.tangent.w;

    o.color = float4(tint, fade);
    o.uv = i.uv;
    o.tangent = tv;
    o.binormal = b;
    o.normal = nv;
    return o;
}
