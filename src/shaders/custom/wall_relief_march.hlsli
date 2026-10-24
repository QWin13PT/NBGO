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

cbuffer cWallReliefFrame : register(b12)
{
    float4 wrf0;   // x live, y strength, z most march steps, w largest sideways travel per depth
    float4 wrf1;   // xy Fox's projectionParam.xy (clip xy -> view xy / z), zw 1 / viewport size
    float4 wrf2;   // x full depth up to (m), y gone at (m), z deepest carve (grid texels, x strength x gain), w gone at
                   // height mip (full two mips finer: further out the heights are blurred flat and a march would only
                   // slide the texture)
};
cbuffer cWallReliefTex : register(b11)
{
    float4 wrt0;   // x live (heights built), y slice in the pool, z gain, w grid n
    float4 wrt1;   // x texture aspect (height / width), yzw unused
};
Texture2DArray<float> t_wrHeight : register(t13);
SamplerState s_wrWrap : register(s13);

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
float3 WrRay(float4 vpos, HTANGENT2VIEW t2v, float2 uv)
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
    return float3(side, down);
}

// x: 1 near, 0 from the "gone at" distance on.
float3 WrFade(float4 vpos)
{
    float3 viewPos;
    float3 ray = WrViewRay(vpos, viewPos);
    float dist = length(viewPos);
    return float3(saturate((wrf2.y - dist) / max(wrf2.y - wrf2.x, 0.01)), 0.0, 0.0);
}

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
