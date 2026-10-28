// Hardware ray tracing test (ADR-0042 step 1b): per-pixel inputs for the D3D12 ray pass. Half resolution, one thread per pixel,
// run right after Fox's ambient upsample (where the near-field pass runs). Positions are in the voxelizer's frame: world - E,
// E = the eye snapped to 8 m (vx_cam), the same frame the stream-out triangles are written in, so rays and triangles meet.
//
// t0 depth, t1 Fox G-buffer normal; b2 cPSScene (deferred style); b13 (x,y half-res size, z,w full-res size; the triangles'
// origin E, passed from the voxelizer camera so pixels and triangles always share it).
// u0 = (world - E, distance to the camera; 0 = sky) plus one extra row: texel (0, h) = sun / moon direction (world, w = 1
// valid), texels 1..6 = this frame's camera (rows 8..10, projection, centre offset + full-res size, camera - E); u1 = (shading normal octahedral xy, geometric normal octahedral zw); u2 small state (last frame's camera rows);
// b3 = copy of the last sun pass's cPSLight.
// The textures are 16-texel aligned in width: the D3D12 side copies them into plain buffers (rows of 256-byte multiples).

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsRt : register(b13)
{
    float4 g_size;
    float4 g_E;   // xyz = origin the frame's triangles were streamed in, w = 1 when known (else the eye snapped here)
    float4 g_misc;   // x = 1 when b3 holds a copy of the sun pass's cPSLight
};
cbuffer cPSLight : register(b3)
{
    float4 g_light[9];   // copy of the last sun pass's cPSLight: [0].xyz = direction to the sun / moon, in THAT frame's view space
};

Texture2D<float> g_depth : register(t0);
Texture2D<float4> g_normal : register(t1);
RWTexture2D<float4> g_outPos : register(u0);
RWTexture2D<float4> g_outNrm : register(u1);
RWStructuredBuffer<float4> g_state : register(u2);   // [0..2] camera rows 8..10 of the previous frame, [3].x = 1 when set
// RTGI v2 (mgsvcs_rtgi2.h): the resolve's sky light as order-2 SH ([0..8] rgb, [9].x = 1 valid), last frame's; unbound = zeros
StructuredBuffer<float4> g_skySh : register(t2);

float2 OctEncode(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}

float3 ViewPos(int2 q)
{
    q = clamp(q, int2(0, 0), int2(g_size.zw) - 1);
    float dq = g_depth.Load(int3(q, 0));
    float4 proj = g_scene[21];
    float vzq = proj.z / (max(dq, 1e-9) - proj.w);
    float2 cq = float2((q.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (q.y + 0.5) / g_size.w * 2.0);
    return float3((cq - g_scene[28].xy) * proj.xy * vzq, vzq);
}

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (all(id.xy == 0))
    {
        // sun / moon direction in world space for the ray pass, in the extra row below the image. The light copy is from the
        // last sun pass, i.e. last frame's view space: turn it with last frame's camera rows, then keep this frame's rows.
        float4 s = float4(0.0, 0.0, 0.0, 0.0);
        if (g_misc.x > 0.5 && g_state[3].x > 0.5)
        {
            float3 Lv = g_light[0].xyz;
            float3 Lw = float3(dot(g_state[0].xyz, Lv), dot(g_state[1].xyz, Lv), dot(g_state[2].xyz, Lv));
            float l = length(Lw);
            s = l > 1e-4 ? float4(Lw / l, 1.0) : s;
        }
        uint hr = (uint)g_size.y;
        g_outPos[uint2(0, hr)] = s;
        // the camera of this frame, so the ray pass can find where a ray's hit point lies on screen (bounce light)
        float3 eye = g_scene[20].xyz;
        float3 E = g_E.w > 0.5 ? g_E.xyz : floor(eye / 8.0) * 8.0;
        g_outPos[uint2(1, hr)] = g_scene[8];
        g_outPos[uint2(2, hr)] = g_scene[9];
        g_outPos[uint2(3, hr)] = g_scene[10];
        g_outPos[uint2(4, hr)] = g_scene[21];
        g_outPos[uint2(5, hr)] = float4(g_scene[28].xy, g_size.zw);
        g_outPos[uint2(6, hr)] = float4(float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - E, 1.0);
        // RTGI v2: 7 = the sun's (moon's) colour as Fox's sun pass lights with it (exposure x cPSLight[1]; our true sun may
        // differ: only surfaces no pixel has shown use it), 8..16 = the sky light SH, 17.x = 1 when that is valid
        g_outPos[uint2(7, hr)] = g_misc.x > 0.5 ? float4(g_scene[23].z * g_light[1].xyz, 1.0) : 0.0;
        [unroll]
        for (uint k = 0; k < 10; ++k)
        {
            g_outPos[uint2(8 + k, hr)] = g_skySh[k];
        }
        // 18 = Fox's exposure (cPSScene[23].z), w 1: RTGI v2's lamp light for unseen cells (the lamp memory keeps Fox's raw lamp
        // colour and diffuse rate, voxel_lamps_cs.hlsl)
        g_outPos[uint2(18, hr)] = float4(g_scene[23].z, 0.0, 0.0, 1.0);
        // 19 = how near the game's sun shadow maps can start fading out (2026-10-21, R2a; human: "as I got closer / farther away,
        // it happens again"): the sun pass fades them by the distance from a point g_light[8].x ahead, from radius g_light[8].y on,
        // and only at or beyond that point's depth, so the nearest fading point is sqrt(x^2 + y^2) (37 m in some views, 81 m in
        // others). The far sun rays start there at the latest, so the fade never hands over to untraced pixels (lit). w 1 valid
        g_outPos[uint2(19, hr)] = g_misc.x > 0.5 && g_light[8].y > 0.0 ?
            float4(sqrt(g_light[8].x * g_light[8].x + g_light[8].y * g_light[8].y), 0.0, 0.0, 1.0) : 0.0;
        g_state[0] = g_scene[8];
        g_state[1] = g_scene[9];
        g_state[2] = g_scene[10];
        g_state[3] = float4(1.0, 0.0, 0.0, 0.0);
    }
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0)
    {
        g_outPos[id.xy] = 0.0;
        g_outNrm[id.xy] = 0.0;
        return;
    }
    float3 v = ViewPos(px);
    float3 eye = g_scene[20].xyz;
    float3 E = g_E.w > 0.5 ? g_E.xyz : floor(eye / 8.0) * 8.0;
    // world - E without adding the large world coordinates first (precision)
    float3 p = ToWorldDir(v) + (float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - E);
    float3 enc = g_normal.Load(int3(px, 0)).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = 2.0 * enc.z * enc.z - 1.0;
    float k = 1.0 - nz * nz;
    float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
    float3 nv = float3(n2, nz);
    float3 N = normalize(ToWorldDir(nv));
    // geometric normal from depth, on the side with the smaller depth step (silhouettes do not bend it)
    float3 Ng = N;
    float3 dxp = ViewPos(px + int2(1, 0)) - v, dxm = v - ViewPos(px - int2(1, 0));
    float3 dyp = ViewPos(px + int2(0, 1)) - v, dym = v - ViewPos(px - int2(0, 1));
    float3 ddx = abs(dxp.z) < abs(dxm.z) ? dxp : dxm;
    float3 ddy = abs(dyp.z) < abs(dym.z) ? dyp : dym;
    float3 gv = cross(ddx, ddy);
    float gl = length(gv);
    if (gl > 1e-12)
    {
        gv /= gl;
        gv = dot(gv, nv) < 0.0 ? -gv : gv;
        Ng = normalize(ToWorldDir(gv));
    }
    g_outPos[id.xy] = float4(p, length(v));
    g_outNrm[id.xy] = float4(OctEncode(N), OctEncode(Ng));
}
