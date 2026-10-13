// Lamp memory for the voxel lighting (ADR-0039). ONE thread. Fox draws a lamp only while its light can reach the screen, so a
// lantern behind the camera would stop lighting the voxel world. This keeps a world-space table of lamps:
//  - every lamp Fox drew this frame (three lists of cPSLight copies, view space) updates the entry of the same type within 2 m with
//    similar colour (moving lights such as the flashlight update one entry, they do not leave a trail) or takes a free / oldest slot;
//  - an entry not drawn for 0.5 s whose position is in front of the camera and on screen is dropped (switched off, destroyed);
//  - other entries stay for 'memory' seconds, then expire.
// Only light SOURCES are remembered (position, colour, cone), never light on surfaces.
//
// t7 this frame's lists (4 x 32 x 176 bytes: SS points, SS spots, NA spots, NA points), u0 table (TABLE x 96 bytes: pos+type, colour+rate, spot dir+lastSeen, p6, p7, pad),
// t5 density + s0 linear clamp (lamp shadow target at +80, VgFreeLightPos), b2 cPSScene (deferred style), b12 (x now in seconds, y memory seconds).
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"

#define LIST_SLOTS 32
#define LIST_BYTES 176
#define TABLE 128
#define ENTRY 96

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsLampMem : register(b12)
{
    float4 g_lm;   // x now (s), y memory (s)
};

ByteAddressBuffer g_lists : register(t7);
Texture3D<float> g_dens : register(t5);
SamplerState g_lin : register(s0);
RWByteAddressBuffer g_table : register(u0);

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

float3 ToViewPos(float3 w)
{
    float3 d = w - float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
    // rows 8..10 = camera -> world rotation: its transpose takes world back to the camera
    return float3(g_scene[8].x * d.x + g_scene[9].x * d.y + g_scene[10].x * d.z,
        g_scene[8].y * d.x + g_scene[9].y * d.y + g_scene[10].y * d.z,
        g_scene[8].z * d.x + g_scene[9].z * d.y + g_scene[10].z * d.z);
}

bool OnScreen(float3 v)
{
    if (v.z < 0.5)
    {
        return false;
    }
    float2 ndc = v.xy / (v.z * g_scene[21].xy) + g_scene[28].xy;
    return all(abs(ndc) < 0.95);
}

[numthreads(1, 1, 1)]
void main()
{
    float now = g_lm.x;
    uint seenMask[TABLE / 32];
    [unroll]
    for (int m = 0; m < TABLE / 32; ++m)
    {
        seenMask[m] = 0u;
    }
    // 1) merge this frame's lamps
    [loop]
    for (int i = 0; i < LIST_SLOTS * 4; ++i)
    {
        uint b = (uint)i * LIST_BYTES;
        float3 col = asfloat(g_lists.Load3(b + 64));
        if (dot(col, 1.0) <= 0.0)
        {
            continue;
        }
        int type = (int)((uint)i >> 5);
        float3 vpos = asfloat(g_lists.Load3(b + 48));
        float3 wpos = ToWorldDir(vpos) + float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
        float3 wdir = ToWorldDir(asfloat(g_lists.Load3(b + 80)));
        float4 p6 = asfloat(g_lists.Load4(b + 96));
        float4 p7 = asfloat(g_lists.Load4(b + 112));
        float rate = asfloat(g_lists.Load(b + 132));
        int best = -1;
        float bestD = 2.0;
        int freeSlot = -1;
        float oldest = 1e30;
        int oldestSlot = 0;
        [loop]
        for (int e = 0; e < TABLE; ++e)
        {
            uint a = (uint)e * ENTRY;
            float4 pt = asfloat(g_table.Load4(a));
            float4 cr = asfloat(g_table.Load4(a + 16));
            float last = asfloat(g_table.Load(a + 44));
            bool used = dot(cr.xyz, 1.0) > 0.0;
            bool taken = (seenMask[e >> 5] >> (e & 31)) & 1u;
            if (!used)
            {
                if (freeSlot < 0)
                {
                    freeSlot = e;
                }
                continue;
            }
            if (!taken && (int)pt.w == type)
            {
                float d = length(pt.xyz - wpos);
                float cdiff = dot(abs(cr.xyz - col), 1.0) / max(dot(col, 1.0), 1e-4);
                if (d < bestD && cdiff < 0.25)
                {
                    bestD = d;
                    best = e;
                }
            }
            if (last < oldest && !taken)
            {
                oldest = last;
                oldestSlot = e;
            }
        }
        int slot = best >= 0 ? best : (freeSlot >= 0 ? freeSlot : oldestSlot);
        uint a = (uint)slot * ENTRY;
        g_table.Store4(a, asuint(float4(wpos, (float)type)));
        g_table.Store4(a + 16, asuint(float4(col, rate)));
        g_table.Store4(a + 32, asuint(float4(wdir, now)));
        g_table.Store4(a + 48, asuint(p6));
        g_table.Store4(a + 64, asuint(p7));
        g_table.Store4(a + 80, asuint(float4(VgFreeLightPos(g_dens, g_lin, g_scene[20].xyz, wpos), 1.0)));   // shadow target (lifted out of its housing)
        seenMask[slot >> 5] |= 1u << (slot & 31);
    }
    // 2) expire: on screen but not drawn -> gone now; elsewhere after the memory time
    [loop]
    for (int e = 0; e < TABLE; ++e)
    {
        if ((seenMask[e >> 5] >> (e & 31)) & 1u)
        {
            continue;
        }
        uint a = (uint)e * ENTRY;
        float3 col = asfloat(g_table.Load3(a + 16));
        if (dot(col, 1.0) <= 0.0)
        {
            continue;
        }
        float3 wpos = asfloat(g_table.Load3(a));
        float last = asfloat(g_table.Load(a + 44));
        if ((OnScreen(ToViewPos(wpos)) && now - last > 0.5) || now - last > g_lm.y || now < last)
        {
            g_table.Store4(a + 16, uint4(0u, 0u, 0u, 0u));
        }
    }
}
