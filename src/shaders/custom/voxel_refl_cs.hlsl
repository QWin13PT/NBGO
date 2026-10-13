// World-space reflections from the lit voxel world (ADR-0039 step 6). Half res, PER-FRAME, no history.
// Fox's own sky reflection (our sun-pass copy, MGSVCS_SUN_ES): envSpecular = specColor x specularMap x fresnel x (1 - roughness) / 2
// x skyColour, scaled by envRate. Here a cone is traced along the same mirror direction through the voxel world (wider for rougher
// surfaces, read from coarser levels as it widens). Where it hits, the lit voxel light replaces the sky through the SAME material
// factor. Output = the signed change to Fox's specular light (rgb) and the blocked fraction (a); the combine adds it.
//
// t0 depth, t1 Fox G-buffer normal, t2 G-buffer specular (x roughness, y specular map, z material index), t3 material table,
// t4 fresnel LUT, t5 density (3D), t6 lit grid, t8 sky reflection map (dual paraboloid, top-left), s0 linear clamp,
// b2 cPSScene (deferred style), b11 sun cPSLight copy ([2] env params, [3] sky tint), b12 (x strength, y max roughness, z cone
// scale), b13 sizes; u0 half-res RGBA16F.
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"
#include "voxel_rad.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSunLight : register(b11)
{
    float4 g_sun[9];
};
cbuffer cMgsvcsRefl : register(b12)
{
    float4 g_rf;   // x strength, y max roughness, z cone scale
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_specTex : register(t2);
Texture2D g_material : register(t3);
Texture2D g_lut1 : register(t4);
Texture3D<float> g_dens : register(t5);
ByteAddressBuffer g_lit : register(t6);
Texture2D g_skyReflect : register(t8);
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_out : register(u0);

bool Radiance(float3 eye, float3 p, int level, out float3 L)
{
    L = 0.0;
    int3 c = VrCellOf(eye, p, level);
    if (!VrInside(c))
    {
        return false;
    }
    uint2 h = g_lit.Load2(VrIndex(c, level) * 8u);
    L = f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u));
    return dot(L, 1.0) > 0.0;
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
    if (d > 0.0 && g_rf.x > 0.0 && roughness <= g_rf.y && specularMap > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float k = 1.0 - nz * nz;
        float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
        float3 Nv = float3(n2, nz);
        float3 E = normalize(v);
        // --- Fox's material factor and sky reflection (as in sun_light_ps.hlsl, ES variant) ---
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
        if (dot(reflectance, 1.0) > 1e-4)
        {
            // --- world space ---
            float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
                dot(g_scene[10].xyz, v) + g_scene[10].w);
            float3 Nw = normalize(float3(dot(g_scene[8].xyz, Nv), dot(g_scene[9].xyz, Nv), dot(g_scene[10].xyz, Nv)));
            float3 Rw = normalize(float3(dot(g_scene[8].xyz, Rv), dot(g_scene[9].xyz, Rv), dot(g_scene[10].xyz, Rv)));
            float3 eye = g_scene[20].xyz;
            float3 Ls = normalize(float3(dot(g_scene[8].xyz, g_sun[0].xyz), dot(g_scene[9].xyz, g_sun[0].xyz),
                dot(g_scene[10].xyz, g_sun[0].xyz)));
            float3 p0 = world + Nw * (VgCellAt(eye, world) * 0.75);
            // Fox scales the sky reflection by the sun shadow at the pixel (envRate): estimate it through the voxels
            float sunVis = VgTransmittance(g_dens, g_lin, eye, p0, Ls, 60.0, 0.5, 3.0, false);
            float envRate = max(sunVis, g_sun[2].x) * g_sun[2].y;
            float3 skyEst = skyRef * envRate;
            float tanA = lerp(0.02, 0.6, roughness * roughness) * g_rf.z;
            float T = 1.0;
            float3 Lacc = 0.0;
            float t = kVgCell[0] * 0.75;
            [loop]
            for (int s = 0; s < 56; ++s)
            {
                float r = max(kVgCell[0] * 0.5, t * tanA);
                float stepLen;
                bool inside;
                int lv;
                float3 p = p0 + Rw * t;
                float dens = VgSample(g_dens, g_lin, eye, p, r, stepLen, inside, lv);
                if (!inside)
                {
                    break;   // open sky beyond the voxel world: Fox's sky reflection stays
                }
                float a = 1.0 - exp(-3.0 * dens * stepLen);
                if (a > 1e-3)
                {
                    float4 Ls = VrLitSmooth(g_lit, eye, p, lv);
                    float3 L = Ls.a > 0.0 ? Ls.rgb : skyEst * 0.25;   // a surface never seen: dim, not black
                    Lacc += T * a * L;
                    T *= 1.0 - a;
                    if (T < 0.03)
                    {
                        break;
                    }
                }
                t += stepLen;
            }
            float3 delta = reflectance * (Lacc - (1.0 - T) * skyEst) * g_rf.x;
            result = all(delta == delta) && all(abs(delta) < 1e4) ? float4(delta, 1.0 - T) : float4(0.0, 0.0, 0.0, 0.0);   // never NaN / Inf
        }
    }
    g_out[id.xy] = result;
}
