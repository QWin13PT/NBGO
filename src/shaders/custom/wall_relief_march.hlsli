// Wall relief march (ADR-0062 W4). Not compiled on its own: the plugin pastes this text into Fox's own model pixel
// shader source (taken from the shader's bytecode, mgsvcs_fox_source.h fox_patch_parallax) in front of Fox's parallax
// node NGetParallaxUV. That node is a stub in Fox's build (outUV = inTexcoord) and every texture the shader reads takes
// its outUV, so albedo, normal, specular and the rest move together. The patch makes the node's body WrParallaxUV and
// fills its two unused inputs (Fox sets both to 0): the view ray in tangent space (WrRay) and the distance fade
// (WrFade). Off (wrf0.x = 0, or a texture without heights) the uv is Fox's, unchanged, and so is the whole shader's
// output (tests/emu/blinn_ps_emu.cpp checks it bit for bit).
// Heights are the relief build's texture mode (ground_relief_cs.hlsl, r_tile = 0): carved heights <= 0 on an n x n
// grid over the whole texture, in grid texels along u (square texels assumed: texture aspect = height / width).
// Fox's frame (inTangentToView: tangent, binormal, normal, view space) has the tangent along +dP/du and the binormal
// along -dP/dv, as the terrain's, and its normal maps have y along -dP/dv, which the build assumes (emulator frame
// check, 4wd_night: every draw, 98-100 % of pixels). Mirrored uv islands flip both (eid 3272: 26 %), so the march
// takes the two signs per pixel from the screen derivatives of the view position and the uv.
// WR_MODE 1 / 2 (amendment 5): Fox's layered rock (fox3ddf_blin_lym_subnm*) and cliff (fox3ddf_blin_ly_sbl_2snm*)
// shaders. Their relief is in tiling detail normal maps (g_tex_subNormal, and g_tex_subNormal_Small on cliffs) read at
// the normal map's uv set (inBaseUV.zw) x a scale from Fox's material (m_materials[2 / 3].yz), weighted by a layer mask
// channel and a strength (.x); the albedo is on inBaseUV.xy (the node's uv), the layer albedo on inSubUV. The march
// runs in the zw set over those detail heights; its shift then moves all three sets together, converted through the
// screen derivatives of each (zw -> screen -> xy / sub). The patch adds the zw and sub shifts where ps_main reads them.
// WR_MODE 3 (ADR-0074): Fox's road decals (NewTerrain_Decal / _DecalOrthogonal, mgsvcs_fox_source.h fox_patch_road). Their uv
// is made in the pixel shader (across and along the road strip), so the march takes +u and +v straight from the screen
// derivatives instead of the vertex frame, corrects v's stretch as the layered modes, and caps the carve in metres
// (wrf3.x); otherwise the walls' march over the road's own normal map (wrt1.x = 1: the stretch is measured).

#ifndef WR_MODE
#define WR_MODE 0   // 0 walls: the parallax uv's own normal map; 1 rocks, 2 cliffs: Fox's layered detail maps; 3 roads
#endif
#if WR_MODE == 0 || WR_MODE == 3
#define WR_CALLSITE_PREP
#define WR_HEIGHT_UV NGetParallaxUV_getParallaxUV_inTexcoord
#define WR_DZW float2(0.0, 0.0)
#define WR_DSUB float2(0.0, 0.0)
#define WR_ALBEDO_POST
#else
#define WR_CALLSITE_PREP WrPrepare(inBaseUV, inSubUV);
#define WR_HEIGHT_UV inBaseUV.zw
#define WR_DZW g_wrDzw
#define WR_DSUB g_wrDsub
// amendment 7: the crevice shading, on the albedo Fox hands to its G-buffer
#define WR_ALBEDO_POST NNormalGBufferOut_ourGBuffer_Albedo *= (half)g_wrCavity;
#endif

cbuffer cWallReliefFrame : register(b12)
{
    float4 wrf0;   // x live, y strength, z most march steps, w largest sideways travel per depth
    float4 wrf1;   // xy Fox's projectionParam.xy (clip xy -> view xy / z), zw 1 / viewport size
    float4 wrf2;   // x full depth up to (m), y gone at (m), z deepest carve (grid texels, x strength x gain), w gone at
                   // height mip (full two mips finer: further out the heights are blurred flat and a march would only
                   // slide the texture)
    float4 wrf3;   // layered and roads: x deepest carve in metres (the main map spans a whole rock or cliff: its texels can be
                   // tens of cm); crevice shading (amendment 7): y strength (0 = off), z the depth below the
                   // neighbourhood that is fully dark (m), w the neighbourhood (height mips coarser)
};
cbuffer cWallReliefTex : register(b11)
{
    float4 wrt0;   // x live (heights built), y slice in the pool (layered: of g_tex_subNormal), z gain, w grid n
    float4 wrt1;   // walls: x texture aspect (height / width); layered: x slice of g_tex_subNormal_Small (cliffs), y its
                   // live, z slice of the main normal map g_tex_normal (unique per model, 0..1 on zw), w its weight (0 off)
};
Texture2DArray<float> t_wrHeight : register(t13);
SamplerState s_wrWrap : register(s13);

static float g_wrMetresPerU = 0.0;   // |dP/du| of the zw set (WrRay; roads: of their uv), for the carve cap in metres
static float g_wrDist = 0.0;         // the pixel's distance (WrFade)
#if WR_MODE == 1 || WR_MODE == 2
// the uv sets at the call site and their screen derivatives (WrPrepare), and the shifts the march leaves for the
// reads of zw and sub
static float2 g_wrH, g_wrHdx, g_wrHdy, g_wrXYdx, g_wrXYdy, g_wrSdx, g_wrSdy;
static float g_wrMaskLod;
static float g_wrCavity = 1.0;       // amendment 7: albedo x this (crevice shading), 1 = none
static float2 g_wrDzw = float2(0.0, 0.0);
static float2 g_wrDsub = float2(0.0, 0.0);

void WrPrepare(float4 base, float2 sub)
{
    g_wrH = base.zw;
    g_wrHdx = ddx(base.zw);
    g_wrHdy = ddy(base.zw);
    g_wrXYdx = ddx(base.xy);
    g_wrXYdy = ddy(base.xy);
    g_wrSdx = ddx(sub);
    g_wrSdy = ddy(sub);
    g_wrMaskLod = g_tex_layerMask.CalculateLevelOfDetail(g_sampler_layerMask, base.zw);
}
#endif

#ifdef WR_DEBUG
// Emulator only: frame check counters (tests/emu/blinn_ps_emu.cpp), the first draw target after Fox's three.
RWByteAddressBuffer u_wrDbg : register(u3);
#endif

// The pixel's view ray (eye -> pixel, Fox's view looks down +z) and view position.
float3 WrViewRay(float4 vpos, out float3 viewPos)
{
    float4 p = vpos + 0.5;   // Fox's ToVPos took half a pixel off every component of SV_Position
    float2 ndc = float2(p.x * wrf1.z * 2.0 - 1.0, 1.0 - p.y * wrf1.w * 2.0);
    float3 r = float3(ndc * wrf1.xy, 1.0);
    viewPos = r * p.w;       // SV_Position.w = view z
    return normalize(r);
}

// Tangent-space view ray: xy sideways travel per unit of depth along +u and +v (capped), z how steeply it enters.
#if WR_MODE == 3
#define WR_T2V TANGENT2VIEW    // roads: Fox's full-precision frame (float3[3])
#else
#define WR_T2V HTANGENT2VIEW   // the model shaders' half3[3]
#endif
float3 WrRay(float4 vpos, WR_T2V t2v, float2 uv)
{
    float3 viewPos;
    float3 ray = WrViewRay(vpos, viewPos);
    float3 t = normalize((float3)t2v[0]);
    float3 b = normalize((float3)t2v[1]);
    float3 n = normalize((float3)t2v[2]);
    // dP/du and dP/dv (x det) from the screen derivatives of the view position and the uv: exact per triangle
    float3 px = ddx(viewPos), py = ddy(viewPos);
    float2 ux = ddx(uv), uy = ddy(uv);
    float det = ux.x * uy.y - uy.x * ux.y;
    float3 pu = (px * uy.y - py * ux.y) * det;   // the sign of dP/du (x det^2 >= 0)
    float3 pv = (py * ux.x - px * uy.x) * det;
    float su = dot(t, pu) < 0.0 ? -1.0 : 1.0;    // Fox's tangent along +u (mirrored islands: -u)
    float sv = dot(b, pv) > 0.0 ? 1.0 : -1.0;    // Fox's binormal along -v (mirrored: +v)
#if WR_MODE == 3
    // roads: the uv is the pixel shader's own (across and along the strip): +u and +v from the derivatives themselves
    if (length(pu) < 1e-36 || length(pv) < 1e-36)
    {
        return 0.0;
    }
    t = normalize(pu);
    b = normalize(pv);
    su = 1.0;
    sv = 1.0;
#endif
#if WR_MODE > 0
    g_wrMetresPerU = length(pu) / max(det * det, 1e-36);   // pu is dP/du x det^2 (before any early return: the crevices)
#endif
#ifdef WR_DEBUG
    // Fox's frame against dP/du, dP/dv and the face normal
    if (abs(det) > 1e-12)
    {
        float lu = length(pu), lv = length(pv);
        float3 ng = normalize(cross(pu, pv));
        if (lu > 0.0 && lv > 0.0)
        {
            float tu = dot(t, pu / lu), bv = dot(b, pv / lv), nn = dot(n, ng);
            u_wrDbg.InterlockedAdd(0, 1);
            u_wrDbg.InterlockedAdd(4, tu > 0.0 ? 1 : 0);
            u_wrDbg.InterlockedAdd(8, bv > 0.0 ? 1 : 0);
            u_wrDbg.InterlockedAdd(12, (uint)round(abs(tu) * 1000.0));
            u_wrDbg.InterlockedAdd(16, (uint)round(abs(bv) * 1000.0));
            u_wrDbg.InterlockedAdd(20, nn > 0.0 ? 1 : 0);
            u_wrDbg.InterlockedAdd(24, (uint)round(abs(nn) * 1000.0));
            u_wrDbg.InterlockedAdd(28, dot(n, -ray) > 0.0 ? 1 : 0);
            u_wrDbg.InterlockedAdd(32, (uint)round(min(lv / lu, 64.0) * 1000.0));
        }
    }
#endif
    float down = -dot(ray, n);
    if (down <= 0.02)
    {
        return 0.0;
    }
    float2 side = float2(dot(ray, t) * su, dot(ray, b) * sv) / down;
    float sl = length(side);
    side *= min(sl, wrf0.w) / max(sl, 1e-4);
#if WR_MODE > 0
    // the zw set may be stretched (a cliff's v runs along its height): v per unit of u from the derivatives
    side.y *= clamp(length(pu) / max(length(pv), 1e-30), 1.0 / 64.0, 64.0);
#endif
    return float3(side, down);
}

// x: 1 near, 0 from the "gone at" distance on.
float3 WrFade(float4 vpos)
{
    float3 viewPos;
    float3 ray = WrViewRay(vpos, viewPos);
    float dist = length(viewPos);
#if WR_MODE > 0
    g_wrDist = dist;
#endif
    return float3(saturate((wrf2.y - dist) / max(wrf2.y - wrf2.x, 0.01)), 0.0, 0.0);
}

#if WR_MODE == 0 || WR_MODE == 3
// Depth of the carved surface below Fox's surface at a uv (grid texels, >= 0).
float WrDepth(float2 uv, float lod, float scale, float deepest)
{
    return min(-t_wrHeight.SampleLevel(s_wrWrap, float3(uv, wrt0.y), lod) * scale, deepest);
}

// Parallax occlusion: march the view ray down through the carved surface (linear steps, then the crossing
// interpolated, as the ground relief's ParallaxShift) and return the uv where it lands.
float2 WrParallaxUV(float2 uv, float3 ray, float3 fade)
{
    const float n = wrt0.w;
    float2 g = uv * n;
    float2 gx = ddx(g), gy = ddy(g);   // before any branch: the march samples with explicit lods
#ifdef WR_DEBUG
    if (wrf0.x >= 0.5 && wrt0.x >= 0.5)
    {
        u_wrDbg.InterlockedAdd(36, fade.x <= 0.0 ? 1 : 0);
        u_wrDbg.InterlockedAdd(40, ray.z <= 0.02 ? 1 : 0);
    }
#endif
    [branch]
    if (wrf0.x < 0.5 || wrt0.x < 0.5 || fade.x <= 0.0 || ray.z <= 0.02)
    {
        return uv;
    }
    float lod = max(0.0, 0.5 * log2(max(dot(gx, gx), dot(gy, gy))));
    float k = wrf0.y * wrt0.z * fade.x * saturate((wrf2.w - lod) * 0.5);
    float scale = k * saturate(ray.z * 4.0);
    float deepest = wrf2.z * k;
#if WR_MODE == 3
    deepest = min(deepest, wrf3.x * k * n / max(g_wrMetresPerU, 1e-6));   // roads: at most wrf3.x metres (a grid texel = |dP/du| / n)
#endif
    if (deepest <= 1e-3)
    {
        return uv;
    }
    float2 perDepth = float2(ray.x, ray.y / max(wrt1.x, 1e-3)) / n;   // uv per grid texel of depth
    int steps = (int)clamp(wrf0.z * (1.0 - 0.5 * ray.z), 4.0, 64.0);
    float stepDepth = deepest / steps;
    float prevRay = 0.0, prevSurf = WrDepth(uv, lod, scale, deepest);
    float hit = deepest;
    [loop]
    for (int s = 1; s <= steps; ++s)
    {
        float rayDepth = s * stepDepth;
        float surf = WrDepth(uv + perDepth * rayDepth, lod, scale, deepest);
        if (rayDepth >= surf)
        {
            float a = prevSurf - prevRay, b = rayDepth - surf;
            hit = prevRay + stepDepth * saturate(a / max(a + b, 1e-6));
            break;
        }
        prevRay = rayDepth;
        prevSurf = surf;
    }
#ifdef WR_DEBUG
    u_wrDbg.InterlockedAdd(44, 1);
    u_wrDbg.InterlockedAdd(48, (uint)round(hit * 1000.0));
    u_wrDbg.InterlockedAdd(52, (uint)round(length(perDepth * hit * n) * 1000.0));   // grid texels
    u_wrDbg.InterlockedAdd(56, (uint)round(lod * 1000.0));
    u_wrDbg.InterlockedAdd(60, (uint)round(prevSurf * 1000.0));
#endif
    return uv + perDepth * hit;
}
#else
// Layered: depth below Fox's surface at a zw uv, in zw units (along u): each detail map's carved heights (grid texels
// of that map) x 1 / (n x its repeats per zw unit), x Fox's strength for it and its mask channel there; plus, when
// wrt1.w > 0, the main normal map's own (one repeat over zw: the model's big shapes, slabs and cracks).
float WrDepthLayered(float2 H, float lod0, float lod1, float lodM, float scale, float deepest)
{
    const float n = wrt0.w;
    const float4 m2 = g_psMaterial.m_materials[2];
    const float3 mask = (float3)g_tex_layerMask.SampleLevel(g_sampler_layerMask, H, g_wrMaskLod).xyz;
#if WR_MODE == 1   // rocks: g_tex_subNormal x mask.y
    float d = mask.y * m2.x * -t_wrHeight.SampleLevel(s_wrWrap, float3(H * m2.yz, wrt0.y), lod0) / (n * max(m2.y, 1e-3));
#else              // cliffs: g_tex_subNormal x mask.x + g_tex_subNormal_Small x mask.y
    const float4 m3 = g_psMaterial.m_materials[3];
    float d = mask.x * m2.x * -t_wrHeight.SampleLevel(s_wrWrap, float3(H * m2.yz, wrt0.y), lod0) / (n * max(m2.y, 1e-3));
    if (wrt1.y > 0.5)
    {
        d += mask.y * m3.x * -t_wrHeight.SampleLevel(s_wrWrap, float3(H * m3.yz, wrt1.x), lod1) / (n * max(m3.y, 1e-3));
    }
#endif
    if (wrt1.w > 0.0)
    {
        d += wrt1.w * -t_wrHeight.SampleLevel(s_wrWrap, float3(H, wrt1.z), lodM) / n;
    }
    return min(d * scale, deepest);
}

// Amendment 7, crevice shading: how much darker this point is, from how far it lies below its neighbourhood (the same
// heights wrf3.w mips coarser, i.e. their local mean), in metres against wrf3.z (half dark), x the strength wrf3.y.
// Unlike the march it reads at any distance; it fades out from twice the march's "gone at" distance on.
float WrCavity(float2 H, float lod0, float lod1, float lodM)
{
    if (wrf3.y <= 0.0)
    {
        return 1.0;
    }
    const float fadeC = saturate((2.0 * wrf2.y - g_wrDist) / max(wrf2.y, 1.0));
    if (fadeC <= 0.0)
    {
        return 1.0;
    }
    const float here = WrDepthLayered(H, lod0, lod1, lodM, 1.0, 1e9);
    const float around = WrDepthLayered(H, lod0 + wrf3.w, lod1 + wrf3.w, lodM + wrf3.w, 1.0, 1e9);
    const float below = max(here - around, 0.0) * g_wrMetresPerU / max(wrf3.z, 1e-4);
    return 1.0 - wrf3.y * fadeC * below / (1.0 + below);   // soft: half dark at wrf3.z, no hard patch edges
}

float WrLod(float2 dx, float2 dy)
{
    return max(0.0, 0.5 * log2(max(dot(dx, dx), dot(dy, dy))));
}

// The march in the zw set; its shift goes to the zw and sub reads (g_wrDzw, g_wrDsub) and, returned, to the node's uv.
float2 WrParallaxUV(float2 uv, float3 ray, float3 fade)
{
    const float n = wrt0.w;
    const float4 m2 = g_psMaterial.m_materials[2];
    const float lod0 = WrLod(g_wrHdx * m2.yz * n, g_wrHdy * m2.yz * n);
#if WR_MODE == 2
    const float4 m3 = g_psMaterial.m_materials[3];
    const float lod1 = WrLod(g_wrHdx * m3.yz * n, g_wrHdy * m3.yz * n);
#else
    const float lod1 = 0.0;
#endif
    const float lodM = WrLod(g_wrHdx * n, g_wrHdy * n);
    // amendment 7: crevices also where the march does not run (far, grazing, rocks' parallax off = strength 0)
    if (wrt0.x >= 0.5)
    {
        g_wrCavity = WrCavity(g_wrH, lod0, lod1, lodM);
    }
#ifdef WR_DEBUG
    if (wrf0.x >= 0.5 && wrt0.x >= 0.5)
    {
        u_wrDbg.InterlockedAdd(36, fade.x <= 0.0 ? 1 : 0);
        u_wrDbg.InterlockedAdd(40, ray.z <= 0.02 ? 1 : 0);
    }
#endif
    [branch]
    if (wrf0.x < 0.5 || wrt0.x < 0.5 || fade.x <= 0.0 || ray.z <= 0.02)
    {
        return uv;
    }
    // the finest heights in play set the fade by mip and the deepest carve: the main map's texels when it counts
    const bool useMain = wrt1.w > 0.0;
    // wrt0.z: the rocks' own strength (the walls' wrf0.y is theirs alone)
    float k = wrt0.z * fade.x * saturate((wrf2.w - (useMain ? lodM : lod0)) * 0.5);
    float scale = k * saturate(ray.z * 4.0);
    float deepest = wrf2.z * k / (n * (useMain ? 1.0 : max(m2.y, 1e-3)));   // grid texels, in zw units
    deepest = min(deepest, wrf3.x * k / max(g_wrMetresPerU, 1e-6));            // and at most wrf3.x metres
    if (deepest <= 1e-9)
    {
        return uv;
    }
    int steps = (int)clamp(wrf0.z * (1.0 - 0.5 * ray.z), 4.0, 64.0);
    float stepDepth = deepest / steps;
    float prevRay = 0.0, prevSurf = WrDepthLayered(g_wrH, lod0, lod1, lodM, scale, deepest);
    float hit = deepest;
    [loop]
    for (int s = 1; s <= steps; ++s)
    {
        float rayDepth = s * stepDepth;
        float surf = WrDepthLayered(g_wrH + ray.xy * rayDepth, lod0, lod1, lodM, scale, deepest);
        if (rayDepth >= surf)
        {
            float a = prevSurf - prevRay, b = rayDepth - surf;
            hit = prevRay + stepDepth * saturate(a / max(a + b, 1e-12));
            break;
        }
        prevRay = rayDepth;
        prevSurf = surf;
    }
    // zw -> screen -> xy and sub: the shift as screen steps of the zw set, then those steps in the other sets
    float2 dH = ray.xy * hit;
    g_wrCavity = WrCavity(g_wrH + dH, lod0, lod1, lodM);   // where the ray landed
    float det = g_wrHdx.x * g_wrHdy.y - g_wrHdy.x * g_wrHdx.y;
    if (abs(det) < 1e-24)
    {
        return uv;
    }
    float sx = (dH.x * g_wrHdy.y - g_wrHdy.x * dH.y) / det;
    float sy = (g_wrHdx.x * dH.y - dH.x * g_wrHdx.y) / det;
#ifdef WR_DEBUG
    u_wrDbg.InterlockedAdd(44, 1);
    u_wrDbg.InterlockedAdd(48, (uint)round(hit * n * m2.y * 1000.0));                   // grid texels of map 0
    u_wrDbg.InterlockedAdd(52, (uint)round(length(dH * m2.yz * n) * 1000.0));           // grid texels of map 0
    u_wrDbg.InterlockedAdd(56, (uint)round(lod0 * 1000.0));
    u_wrDbg.InterlockedAdd(60, (uint)round(min(length(float2(sx, sy)), 1000.0) * 1000.0));   // pixels
#endif
    g_wrDzw = dH;
    g_wrDsub = g_wrSdx * sx + g_wrSdy * sy;
    return uv + g_wrXYdx * sx + g_wrXYdy * sy;
}
#endif
