// RT stage R1 (ray-traced reflections, [lighting] ray_reflections): the D3D12 ray pass's reflection rays (rt_vis_cs.hlsl, in the
// lamp output's zw) turned into a change to the game's own reflection, half res, per frame, no history. Fed to the combine as
// the voxel reflections were (t23: rgb = signed change to the specular light, a = the share that hit something).
// The game's reflection (our sun-pass copy, MGSVCS_SUN_ES; as voxel_refl_cs.hlsl): envSpecular = specColor x specularMap x
// fresnel x (1 - roughness) / 2 x the sky reflection map in the mirror direction x envRate. Where the ray landed on a known
// surface, that surface's light replaces the sky through the same material factor: change = reflectance x (L - sky) x a.
// The ray result is two frames old: each pixel takes it only from the same surface point (3 x 3 position match around where
// the point was in the traced frame, as rt_resolve_cs.hlsl), and rough surfaces average their neighbours' rays (up to 5 x 5,
// weighted by position) since each pixel has one ray.
// envRate: the game scales the sky reflection by the sun's shadow at the pixel; not known here, taken as lit (assumption: in
// shade the reflection of a hit comes out slightly darker than the hit's light).
//
// t0 depth, t1 Fox G-buffer normal, t2 G-buffer specular (x roughness, y specular map, z material index), t3 material table,
// t4 fresnel LUT, t5 the ray pass's lamp output (zw: reflection), t6 its positions (world - E_rt, distance; extra row = its
// camera), t8 sky reflection map (dual paraboloid); s0 linear clamp; b2 cPSScene, b11 sun cPSLight copy ([2] env params,
// [3] sky tint), b12 (E_rt xyz, w 1 = valid; x strength, y highest roughness, z blur scale), b13 sizes (x,y half, z,w full);
// u0 half-res RGBA16F.

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSunLight : register(b11)
{
    float4 g_sun[9];
};
cbuffer cMgsvcsRtRefl : register(b12)
{
    float4 g_rfE;   // origin of the traced pass (world = position + E), w 1 = a ray result is there
    float4 g_rfP;   // x strength, y highest roughness reflected, z blur scale (1 = default)
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_specTex : register(t2);
Texture2D g_material : register(t3);
Texture2D g_lut1 : register(t4);
Texture2D<uint4> g_rl : register(t5);
Texture2D<float4> g_rtPos : register(t6);
Texture2D g_skyReflect : register(t8);
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_out : register(u0);

float2 Unpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    float4 result = 0.0;
    float4 st = g_specTex.Load(int3(px, 0));
    float roughness = st.x;
    float specularMap = st.y;
    if (d > 0.0 && g_rfE.w > 0.5 && g_rfP.x > 0.0 && roughness <= g_rfP.y && specularMap > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float dist = length(v);
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float k = 1.0 - nz * nz;
        float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
        float3 Nv = float3(n2, nz);
        float3 E = normalize(v);
        // --- the game's material factor and its sky reflection (as in sun_light_ps.hlsl, ES variant; voxel_refl_cs.hlsl) ---
        uint mw;
        uint mh;
        g_material.GetDimensions(mw, mh);
        int mx = clamp((int)(st.z * mw), 0, (int)mw - 1);
        float4 material1 = g_material.Load(int3(mx, (int)(0.25 * mh), 0));
        float4 material0 = g_material.Load(int3(mx, (int)(0.75 * mh), 0));
        float3 Rv = E - 2.0 * dot(E, Nv) * Nv;
        float EH = saturate(dot(-E, Nv));
        float fres = g_lut1.SampleLevel(g_lin, float2(EH, max(material0.x, g_sun[2].z)), 0).x;
        float3 reflectance = material1.xyz * (specularMap * (fres * ((1.0 - roughness) * 0.5)));
        float2 cc = -Rv.xy;
        cc = cc * 0.96875 * 0.5 + 0.5;
        float2 skyUv = cc * float2(0.25, 0.125);
        if (Rv.z > 0.0)
        {
            skyUv.x += 0.25;
        }
        float2 skyRate = g_skyReflect.SampleLevel(g_lin, skyUv, 0).xy * 4.0;
        float roughSky = saturate(roughness * 1.428 - 0.3);
        float3 skyRef = (skyRate.x + roughSky * (skyRate.y - skyRate.x)) * g_sun[3].xyz;
        float envRate = max(1.0, g_sun[2].x) * g_sun[2].y;   // sun visibility taken as 1 (see the header)
        float3 skyEst = skyRef * envRate;
        if (dot(reflectance, 1.0) > 1e-4)
        {
            // --- the same surface point in the (older) ray result: where it was in the traced frame, then a 3 x 3 match ---
            float3 pnow = ToWorldDir(v) + (float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - g_rfE.xyz);
            int2 c0 = int2(id.xy);
            {
                uint hr = (uint)g_size.y;
                float4 r8 = g_rtPos[uint2(1, hr)];
                float4 r9 = g_rtPos[uint2(2, hr)];
                float4 r10 = g_rtPos[uint2(3, hr)];
                float4 pj = g_rtPos[uint2(4, hr)];
                float4 c28 = g_rtPos[uint2(5, hr)];
                float4 ce = g_rtPos[uint2(6, hr)];
                if (ce.w > 0.5 && c28.z > 0.0)
                {
                    float3 dd = pnow - ce.xyz;
                    float3 vv = dd.x * r8.xyz + dd.y * r9.xyz + dd.z * r10.xyz;
                    if (vv.z > 0.01)
                    {
                        float2 cl = vv.xy / (pj.xy * vv.z) + c28.xy;
                        float2 pf = float2((cl.x * 0.5 + 0.5) * c28.z, (0.5 - cl.y * 0.5) * c28.w);
                        float2 hq = (pf - 1.0) * 0.5 + 0.5;
                        c0 = all(abs(hq) < 1e6) ? int2(floor(hq)) : c0;
                    }
                }
            }
            float tol = 0.03 + 0.01 * dist;
            float best = tol;
            int2 bq = int2(-1, -1);
            [unroll]
            for (int oy = -1; oy <= 1; ++oy)
            {
                [unroll]
                for (int ox = -1; ox <= 1; ++ox)
                {
                    int2 q = c0 + int2(ox, oy);
                    if (any(q < 0) || any(q >= int2(g_size.xy)))
                    {
                        continue;
                    }
                    float4 P = g_rtPos[q];
                    float e = P.w > 0.0 ? length(P.xyz - pnow) : 1e9;
                    if (e < best)
                    {
                        best = e;
                        bq = q;
                    }
                }
            }
            if (bq.x >= 0)
            {
                // one ray per pixel: a rough surface averages its neighbours' rays (radius by roughness), weighted by how close
                // their surface points are to this one (no smear: the same traced frame, no history)
                int rad = roughness < 0.08 ? 0 : (roughness < 0.25 ? 1 : 2);
                rad = (int)min((float)rad * max(g_rfP.z, 0.0), 3.0);
                float3 Pc = g_rtPos[bq].xyz;
                float sig = (0.15 + 0.004 * dist) * (1.0 + 4.0 * roughness);
                float3 Lsum = 0.0;
                float hitW = 0.0;
                float allW = 0.0;
                [loop]
                for (int yy = -rad; yy <= rad; ++yy)
                {
                    [loop]
                    for (int xx = -rad; xx <= rad; ++xx)
                    {
                        int2 q = bq + int2(xx, yy);
                        if (any(q < 0) || any(q >= int2(g_size.xy)))
                        {
                            continue;
                        }
                        float4 P = g_rtPos[q];
                        if (P.w <= 0.0)
                        {
                            continue;
                        }
                        float3 dp = P.xyz - Pc;
                        float w = exp(-dot(dp, dp) / (sig * sig)) * exp(-0.5 * (xx * xx + yy * yy) / max(rad * rad, 1));
                        uint4 o = g_rl[q];
                        float2 rg = Unpack2(o.z);
                        float2 ba = Unpack2(o.w);
                        allW += w;
                        if (ba.y > 0.5 && all(rg == rg) && ba.x == ba.x)
                        {
                            Lsum += w * float3(rg, ba.x);
                            hitW += w;
                        }
                    }
                }
                if (allW > 1e-6 && hitW > 1e-6)
                {
                    float a = saturate(hitW / allW);
                    float3 L = Lsum / hitW;
                    float3 delta = reflectance * (L - skyEst) * a * g_rfP.x;
                    result = all(delta == delta) && all(abs(delta) < 1e4) ? float4(delta, a) : float4(0.0, 0.0, 0.0, 0.0);
                }
            }
        }
    }
    g_out[id.xy] = result;
}
