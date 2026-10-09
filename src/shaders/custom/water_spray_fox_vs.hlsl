// River spray drawn with FOX'S OWN liquid particle pixel shader (Primitive_Liquid2Final_ps, 8b4c56640bbdec9b), so the drops thrown
// at every rock and leg (river_spray_cs) look exactly like Fox's spray (human 2026-10-09: "the spray vfx effect does not match the
// Fox one"). This vertex shader takes our particles and outputs what Fox's Liquid2Final_vs (a1c82a34057dbbbe) outputs
// (disassembly, FINDINGS "River v3 round 6: Fox's spray"):
//   TEXCOORD0  xy uv of this flipbook frame, zw uv of the next one (Fox's atlas: 8 x 8 frames of a splash breaking apart)
//   TEXCOORD1  x luminance, y exposure value (unused by the pixel shader), z view depth (fog), w blend between the two frames
//   TEXCOORD2  quaternion of the particle's frame: Fox's pixel shader turns the atlas normals to the world with it; verified on
//              Fox's own vertices (EID 14918): the rows of R(q) are the quad's +u direction, its up direction (-v) and the
//              direction it faces (towards the camera)
//   TEXCOORD3  xyz world position (w 0)
//   TEXCOORD4  colour and alpha (Fox: light grey ~0.75-0.9, alpha ~0.8)
//   TEXCOORD5  shadow position (not read by the pixel shader)
//   TEXCOORD6  cubemap scales from the exposure (Fox's GetCubemapCorrectionParameter, material rows 4 and 5)
// Only river drops (kind 0 with a river level in info.w); everything else collapses (our mist is drawn by water_spray_vs / ps).
// b2 = Fox cVSScene (the river draw's), b4 / b5 = copies of Fox's VS material / object constants taken at one of Fox's own
// Liquid2Final draws, t0 = particles.
#include "water_spray.hlsli"

cbuffer cVSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
    float4 g_viewportSize;
    float4 g_exposure;
};

cbuffer cVSMaterial : register(b4)
{
    float4 g_vsMat[8];   // [4] / [5]: min EV, max EV, scale at min, scale at max (total / directional cubemap scale)
};

cbuffer cVSObject : register(b5)
{
    float4 g_vsObj[13];  // [10] sun colour, [12] x luminance
};

StructuredBuffer<SprayParticle> g_spray : register(t0);

struct FoxLiquidVsOut
{
    float4 pos : SV_Position;
    float4 uv : TEXCOORD0;
    float4 params : TEXCOORD1;
    float4 quat : TEXCOORD2;
    float4 world : TEXCOORD3;
    float4 color : TEXCOORD4;
    float4 shadowPos : TEXCOORD5;
    float2 cube : TEXCOORD6;
};

// quaternion (x, y, z, w) of the rotation matrix whose rows are a, b, c
float4 QuatFromRows(float3 a, float3 b, float3 c)
{
    float m00 = a.x, m01 = a.y, m02 = a.z;
    float m10 = b.x, m11 = b.y, m12 = b.z;
    float m20 = c.x, m21 = c.y, m22 = c.z;
    float tr = m00 + m11 + m22;
    float4 q;
    if (tr > 0.0)
    {
        float s = sqrt(tr + 1.0) * 2.0;
        q = float4((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25 * s);
    }
    else if (m00 > m11 && m00 > m22)
    {
        float s = sqrt(1.0 + m00 - m11 - m22) * 2.0;
        q = float4(0.25 * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
    }
    else if (m11 > m22)
    {
        float s = sqrt(1.0 + m11 - m00 - m22) * 2.0;
        q = float4((m01 + m10) / s, 0.25 * s, (m12 + m21) / s, (m02 - m20) / s);
    }
    else
    {
        float s = sqrt(1.0 + m22 - m00 - m11) * 2.0;
        q = float4((m02 + m20) / s, (m12 + m21) / s, 0.25 * s, (m10 - m01) / s);
    }
    return normalize(q);
}

float ScaleForEv(float4 p, float ev)
{
    float t = saturate((ev - p.x) / max(p.y - p.x, 1e-3));
    return lerp(p.z, p.w, t);
}

FoxLiquidVsOut main(uint vid : SV_VertexID)
{
    FoxLiquidVsOut o = (FoxLiquidVsOut)0;
    uint i = vid / 6u;
    uint c = vid % 6u;
    SprayParticle p = g_spray[i];
    const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
    float2 k = corners[c];
    float life = p.posLife.w;
    if (life <= 0.0 || p.info.x > 0.5 || p.info.w == 0.0)
    {
        o.pos = float4(0, 0, -1, 1);   // dead, mist / flake, or sea spray: not drawn here
        return o;
    }
    float maxLife = max(p.velMax.w, 0.01);
    float age = saturate(1.0 - life / maxLife);
    float rnd = frac(float(i) * 0.618034);
    float3 eye = g_eyepos.xyz;
    float3 centre = p.posLife.xyz;
    float3 facing = normalize(eye - centre);
    float3 upCam = g_view[1].xyz;                                     // rows of the view rotation: camera axes in the world
    float3 u0 = normalize(cross(upCam, facing));
    float3 up0 = cross(facing, u0);
    float ang = rnd * 6.2831853;                                      // each particle turned at random about the view axis
    float3 uDir = u0 * cos(ang) + up0 * sin(ang);
    float3 upDir = cross(facing, uDir);
    // the clump spreads as it breaks up (the atlas goes from a dense blob to scattered drops)
    float size = (0.28 + 0.3 * frac(rnd * 7.13)) * max(p.info.y, 0.6) * (1.0 + 0.7 * age);
    float3 wp = centre + uDir * ((k.x - 0.5) * size) - upDir * ((k.y - 0.5) * size);
    // flipbook: 64 frames over the particle's life, blended between neighbours
    float fIndex = age * 63.0;
    float f0 = min(floor(fIndex), 63.0);
    float f1 = min(f0 + 1.0, 63.0);
    float2 cell0 = float2(fmod(f0, 8.0), floor(f0 / 8.0));
    float2 cell1 = float2(fmod(f1, 8.0), floor(f1 / 8.0));
    float4 q = float4(wp, 1.0);
    o.pos = float4(dot(g_pv[0], q), dot(g_pv[1], q), dot(g_pv[2], q), dot(g_pv[3], q));
    o.uv = float4((cell0 + k) / 8.0, (cell1 + k) / 8.0);
    float ev = -log2(max(g_exposure.z, 1e-8));
    o.params = float4(abs(g_vsObj[12].x), g_exposure.z, o.pos.w, fIndex - f0);
    o.quat = QuatFromRows(uDir, upDir, facing);
    o.world = float4(wp, 0.0);
    float alpha = 0.82 * saturate(age * 20.0) * saturate((1.0 - age) * 4.0);
    o.color = float4(0.85, 0.85, 0.85, alpha);
    float3 sunAdj = g_vsObj[10].xyz * g_exposure.z;
    float invMaxLum = 1.0 / max(max(max(sunAdj.x, 1.0), sunAdj.y), sunAdj.z);
    o.cube = float2(ScaleForEv(g_vsMat[4], ev), ScaleForEv(g_vsMat[5], ev) * invMaxLum);
    return o;
}
