// Radiance / surface grid of the voxel world (ADR-0039 steps 3-5). Needs voxel_gi.hlsli.
// Per level 64 x 32 x 64 cells of 2 x the voxel cell (0.5 / 1 / 2 / 4 / 8 / 16 m), origin snapped to whole radiance cells.
//
// Three buffers (raw):
//   accum   (per frame, cleared): 10 uints per cell = lit r,g,b, count, albedo r,g,b, normal+1 x,y,z (all fixed point x256)
//           from this frame's visible pixels (voxel_rad_inject_cs.hlsl).
//   surface (persistent, world-locked): 32 bytes per SLOT = uint4 albedo rgb8, octahedral normal 2 x 16 bit, world tag, valid;
//           uint4 remembered ambient (f16 rgb: Fox's light minus our direct part, measured on screen), -, -, known.
//           Slots are addressed toroidally (world cell mod grid size) and tagged with the world "lap", so moving the window
//           never needs a copy and a stale slot is recognised. Surface data plus the slowly varying ambient; direct light is never stored.
//   lit     (per frame): uint2 per cell = light leaving the surface (f16 rgb) computed by voxel_light_cs.hlsl.
#define VR_DX 64
#define VR_DY 32
#define VR_DZ 64
#define VR_COUNT (VR_DX * VR_DY * VR_DZ)
#define VR_ACC_STRIDE 40
#define VR_FIXED 256.0

float VrCell(int level)
{
    return 2.0 * kVgCell[level];
}

float3 VrDims()
{
    return float3(VR_DX, VR_DY, VR_DZ);
}

float3 VrOrigin(float3 eye, int level)
{
    float c = VrCell(level);
    return floor(eye / c) * c - VrDims() * c * 0.5;
}

bool VrInside(int3 c)
{
    return all(c >= 0) && c.x < VR_DX && c.y < VR_DY && c.z < VR_DZ;
}

// window cell of a world position in a level (may be outside)
int3 VrCellOf(float3 eye, float3 p, int level)
{
    return int3(floor((p - VrOrigin(eye, level)) / VrCell(level)));
}

uint VrIndex(int3 c, int level)
{
    return (uint)level * VR_COUNT + (uint)((c.z * VR_DY + c.y) * VR_DX + c.x);
}

// world cell (integer) of a window cell
int3 VrWorldCell(float3 eye, int3 c, int level)
{
    return int3(floor(VrOrigin(eye, level) / VrCell(level) + 0.5)) + c;
}

// grid sizes are powers of two: & masks wrap and >> floors correctly for negative world cells too
int3 VrWrap(int3 w)
{
    return w & int3(VR_DX - 1, VR_DY - 1, VR_DZ - 1);
}

uint VrTag(int3 w)
{
    int3 lap = int3(w.x >> 6, w.y >> 5, w.z >> 6);   // log2 of 64, 32, 64
    return (uint)((lap.x + 512) & 1023) | ((uint)((lap.y + 512) & 1023) << 10) | ((uint)((lap.z + 512) & 1023) << 20);
}

float2 OctEncode(float3 n)
{
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e * 0.5 + 0.5;
}

float3 OctDecode(float2 e)
{
    e = e * 2.0 - 1.0;
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

// Light leaving surfaces around p in a level, interpolated between the 8 nearest cells (cell centres). Only cells that hold a
// surface count (weights renormalised over them), so the light near a surface is not diluted by the empty air around it.
// Returns rgb and the covered fraction. Needs a ByteAddressBuffer of the lit grid (8 bytes per cell, f16 rgb).
float4 VrLitSmooth(ByteAddressBuffer lit, float3 eye, float3 p, int level)
{
    float3 g = (p - VrOrigin(eye, level)) / VrCell(level) - 0.5;
    int3 c0 = int3(floor(g));
    float3 f = g - float3(c0);
    float3 sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        int3 o = int3(i & 1, (i >> 1) & 1, i >> 2);
        int3 c = c0 + o;
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) * (o.z ? f.z : 1.0 - f.z);
        if (VrInside(c))
        {
            uint2 h = lit.Load2(VrIndex(c, level) * 8u);
            float3 L = f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u));
            if (dot(L, 1.0) > 0.0)
            {
                sum += L * w;
                wsum += w;
            }
        }
    }
    return wsum > 1e-4 ? float4(sum / wsum, wsum) : float4(0.0, 0.0, 0.0, 0.0);
}
