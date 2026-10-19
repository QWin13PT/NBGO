// Cloud shadow map (ADR-0044 step B2): how much sunlight gets through the volumetric clouds (atmosphere stage 5), for the sun
// pass (sun_light_ps.hlsl t16), so the clouds you see dim the sun and their shadows drift over the ground, in place of Fox's
// flat-cloud shadow texture. Uses the clouds' own model read-only (cloud_common.hlsli CloudShadowT: the density along the sun
// direction through the cloud layer, without the detail erosion, as the clouds' own shadows).
//
// One texel = the transmittance toward the sun from a point just below the cloud base, on the plane y = base (world m). A point
// p is looked up where the sun ray from it crosses that plane: xz = p.xz + L.xz / L.y x (base - p.y), so the map does not
// depend on terrain height. The map is centred on the camera (origin snapped by the plugin so it moves rarely).
//
// b12 (x, z origin of texel (0,0)'s corner in world m, z size in m, w the cloud base plane y); the clouds' bindings as their
// march pass (b2 cPSScene, b4 cClouds, t20 base noise, t22 weather map, t23 / t24 the atmosphere LUTs, t26 the atmosphere state,
// s4 / s5); u0 the map (R16_FLOAT).

#define CLOUD_GAME 1
#define CLOUD_SUN_ROW 0   // shadows on the ground follow Fox's light direction, as its own shadows do
#include "cloud_common.hlsli"

cbuffer cMgsvcsCloudShadow : register(b12)
{
    float4 g_map;
};

RWTexture2D<float> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    g_out.GetDimensions(w, h);
    if (id.x >= w || id.y >= h)
    {
        return;
    }
    CloudInit();
    float2 xz = g_map.xy + (float2(id.xy) + 0.5) / float2(w, h) * g_map.z;
    float3 p = float3(xz.x, g_map.w - 1.0, xz.y);
    // sun (or moon) below about 1 degree: no direct light to shadow
    float t = s_cloudSun.y > 0.02 ? CloudShadowT(p) : 1.0;
    g_out[id.xy] = all(t == t) ? saturate(t) : 1.0;
}
