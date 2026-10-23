// GAME_BUILD: 1.0.15.4
// Ground relief (ADR-0054): a carve-only height per terrain layer, rebuilt from Fox's own terrain normal atlas
// (NewTerrain_PackedMaterial[_Near]_ps t1, BC3: x in A, y in G, FINDINGS "Ground relief from the terrain textures").
// Nothing is read back or written to disk; the result lives in an R16_FLOAT array the terrain domain shader samples.
//
// Per layer (mgsvcs_ground_relief.h runs the chain; tests/emu/relief_emu.cpp runs the same chain offline):
//   cs_slopes  slopes of the layer's 480-texel period (the tile minus its 16-texel wrapped border; f x f texels averaged
//              when the atlas is larger), clamped to |g| <= slope_max, packed as one complex field z = gx + i gy
//   cs_dft     one 1D DFT per row or column (axis), forward or inverse (dir): exact for any period, no power of two
//   cs_solve   split Gx / Gy by Hermitian symmetry, H = (-i wx Gx - i wy Gy) / |w|^2, high-pass at cutoff x period
//   cs_rowsq   sum of h^2 per row (h = Re / N^2 after the inverse), for sigma
//   cs_final   carve: smooth-min(h - top x sigma, 0), in texels, into the layer's slice
// The maths is tools/relief_reference.py's (numpy); relief_emu compares the two on the exported atlas.
// Texture mode (r_tile = 0, ADR-0062 wall relief): one whole texture that repeats (a wall's normal map) into slice
// r_layer of a pool, on an n x n grid whatever size the game holds it at: cs_slopes samples it (linear, wrap) at the
// grid's texel centres from mip r_srcLod, x in A (BC3) or R (r_xRed, BC1), and scales the y slope by r_aspect (height /
// width of the texture, square texels on the model), so heights are in grid texels along u. tests/emu/wall_height_emu.cpp.

#define RELIEF_MAXN 512
#define TWO_PI 6.28318531

cbuffer cRelief : register(b0)
{
    uint r_n;          // period in texels after decimation (<= RELIEF_MAXN)
    uint r_tile;       // atlas tile size in texels (atlas width / 4)
    uint r_border;     // wrapped border of a tile (tile / 32)
    uint r_decim;      // atlas texels per relief texel (1, 2 or 4)
    uint r_layer;      // atlas layer (tile column = layer % 4, row = layer / 4) = output slice
    uint r_axis;       // cs_dft: 0 = rows, 1 = columns
    int r_dir;         // cs_dft: -1 forward, +1 inverse (unscaled)
    uint r_pad;
    float r_slopeMax;  // largest slope kept (2 = 63 degrees): compressed normals lying flat make spikes
    float r_cutoff;    // high-pass: wavelengths above cutoff x period are removed
    float r_top;       // carve: heights above top x sigma are the plateau at 0
    float r_soft;      // carve: smooth-min width in sigma
    float r_srcLod;    // texture mode: the mip sampled
    float r_aspect;    // texture mode: height / width of the texture (y slopes x this)
    uint r_xRed;       // texture mode: 1 = x in R (BC1), 0 = x in A (BC3, Fox's normal maps)
    uint r_pad2;
};

SamplerState s_src : register(s0);                 // texture mode: linear, wrap
Texture2D<float4> t_nrm : register(t0);            // Fox's terrain normal atlas (texture mode: the wall's normal map)
StructuredBuffer<float2> t_src : register(t1);     // complex field, row-major N x N
RWStructuredBuffer<float2> u_dst : register(u0);
RWStructuredBuffer<float> u_part : register(u1);   // per row sum of h^2 (N), then [RELIEF_MAXN + layer] = sigma
RWTexture2DArray<float> u_relief : register(u2);

// ------------------------------------------------------------------------------------------------ slopes
[numthreads(8, 8, 1)]
void cs_slopes(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= r_n || id.y >= r_n)
    {
        return;
    }
    if (r_tile == 0u)
    {
        float4 t = t_nrm.SampleLevel(s_src, ((float2)id.xy + 0.5) / (float)r_n, r_srcLod);
        float tx = (r_xRed != 0u ? t.r : t.a) * 2.0 - 1.0;
        float ty = t.g * 2.0 - 1.0;
        float tz = sqrt(saturate(1.0 - tx * tx - ty * ty));
        float2 ts = float2(-tx, ty) / max(tz, 1e-3);
        float tm = length(ts);
        ts = tm > r_slopeMax ? ts * (r_slopeMax / tm) : ts;
        u_dst[id.y * r_n + id.x] = float2(ts.x, ts.y * r_aspect);
        return;
    }
    uint2 origin = uint2((r_layer & 3u) * r_tile + r_border, (r_layer >> 2) * r_tile + r_border);
    float2 g = 0.0;
    for (uint j = 0; j < r_decim; ++j)
    {
        for (uint i = 0; i < r_decim; ++i)
        {
            float4 c = t_nrm.Load(int3(origin + id.xy * r_decim + uint2(i, j), 0));
            float nx = c.a * 2.0 - 1.0;
            float ny = c.g * 2.0 - 1.0;
            float nz = sqrt(saturate(1.0 - nx * nx - ny * ny));
            float2 s = float2(-nx, ny) / max(nz, 1e-3);
            float m = length(s);
            g += m > r_slopeMax ? s * (r_slopeMax / m) : s;
        }
    }
    u_dst[id.y * r_n + id.x] = g / (float)(r_decim * r_decim);
}

// ------------------------------------------------------------------------------------------------ DFT
groupshared float2 s_line[RELIEF_MAXN];
groupshared float2 s_tw[RELIEF_MAXN];

[numthreads(256, 1, 1)]
void cs_dft(uint3 gid : SV_GroupID, uint t : SV_GroupIndex)
{
    uint ln = gid.x;
    for (uint i = t; i < r_n; i += 256)
    {
        s_line[i] = t_src[r_axis == 0 ? ln * r_n + i : i * r_n + ln];
        float s, c;
        sincos(TWO_PI * (float)i / (float)r_n, s, c);
        s_tw[i] = float2(c, (float)r_dir * s);
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint k = t; k < r_n; k += 256)
    {
        float2 acc = 0.0;
        uint j = 0;
        for (uint n = 0; n < r_n; ++n)
        {
            float2 a = s_line[n];
            float2 w = s_tw[j];
            acc += float2(a.x * w.x - a.y * w.y, a.x * w.y + a.y * w.x);
            j += k;
            j = j >= r_n ? j - r_n : j;
        }
        u_dst[r_axis == 0 ? ln * r_n + k : k * r_n + ln] = acc;
    }
}

// ------------------------------------------------------------------------------------------------ integration
float Freq(uint k)
{
    // numpy fftfreq: 0 .. (N-1)/2 positive, the rest negative
    return (k <= (r_n - 1u) / 2u ? (float)k : (float)k - (float)r_n) / (float)r_n;
}

[numthreads(8, 8, 1)]
void cs_solve(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= r_n || id.y >= r_n)
    {
        return;
    }
    uint kx = id.x, ky = id.y;
    float2 z = t_src[ky * r_n + kx];
    float2 zm = t_src[((r_n - ky) % r_n) * r_n + (r_n - kx) % r_n];
    zm.y = -zm.y;                                   // conj(Z(-k))
    float2 gx = 0.5 * (z + zm);                     // spectrum of the real field gx
    float2 d = z - zm;
    float2 gy = 0.5 * float2(d.y, -d.x);            // -i/2 (Z - conj Z(-k)): spectrum of gy
    float wx = TWO_PI * Freq(kx);
    float wy = TWO_PI * Freq(ky);
    float den = wx * wx + wy * wy;
    float2 num = wx * float2(gx.y, -gx.x) + wy * float2(gy.y, -gy.x);   // -i wx Gx - i wy Gy
    float kc = TWO_PI / (r_cutoff * (float)r_n);
    float q = den / (kc * kc);
    float hp = 1.0 - exp(-q * q);
    u_dst[ky * r_n + kx] = (kx == 0 && ky == 0) ? float2(0.0, 0.0) : num / den * hp;
}

// ------------------------------------------------------------------------------------------------ sigma + carve
groupshared float s_sum[256];

[numthreads(256, 1, 1)]
void cs_rowsq(uint3 gid : SV_GroupID, uint t : SV_GroupIndex)
{
    float inv = 1.0 / ((float)r_n * (float)r_n);
    float s = 0.0;
    for (uint i = t; i < r_n; i += 256)
    {
        float h = t_src[gid.x * r_n + i].x * inv;
        s += h * h;
    }
    s_sum[t] = s;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint w = 128; w > 0; w >>= 1)
    {
        if (t < w)
        {
            s_sum[t] += s_sum[t + w];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (t == 0)
    {
        u_part[gid.x] = s_sum[0];
    }
}

groupshared float s_red[64];

[numthreads(8, 8, 1)]
void cs_final(uint3 id : SV_DispatchThreadID, uint t : SV_GroupIndex, uint3 gid : SV_GroupID)
{
    float s = 0.0;
    for (uint i = t; i < r_n; i += 64)
    {
        s += u_part[i];
    }
    s_red[t] = s;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint w = 32; w > 0; w >>= 1)
    {
        if (t < w)
        {
            s_red[t] += s_red[t + w];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    float sigma = sqrt(s_red[0] / ((float)r_n * (float)r_n));
    if (id.x >= r_n || id.y >= r_n)
    {
        return;
    }
    if (all(gid.xy == 0u) && t == 0)
    {
        u_part[RELIEF_MAXN + r_layer] = sigma;   // for the log (texels)
    }
    float h = t_src[id.y * r_n + id.x].x / ((float)r_n * (float)r_n);
    float k = max(r_soft * sigma, 1e-4);
    float x = -(h - r_top * sigma) / k;
    float softplus = max(x, 0.0) + log(1.0 + exp(-abs(x)));
    u_relief[uint3(id.xy, r_layer)] = -k * softplus;   // smooth-min(h - top sigma, 0) <= 0
}

// ------------------------------------------------------------------------------------------------ road decal planes
// ADR-0054 amendment 1: Fox clips each road decal by four planes in the camera's clip space (VS b7). Drawn from above,
// they must be moved into the top-down clip space: plane_out = xf x plane_in (xf from relief_roadtop_matrices).
cbuffer cPlanes : register(b1)
{
    float4 g_planeXf[4];
};
ByteAddressBuffer t_planesIn : register(t2);       // copy of Fox's g_clipPlaneList (64 bytes)
RWByteAddressBuffer u_planesOut : register(u3);

[numthreads(4, 1, 1)]
void cs_planes(uint i : SV_GroupThreadID)
{
    float4 p = asfloat(t_planesIn.Load4(i * 16));
    float4 o = float4(dot(g_planeXf[0], p), dot(g_planeXf[1], p), dot(g_planeXf[2], p), dot(g_planeXf[3], p));
    u_planesOut.Store4(i * 16, asuint(o));
}

// ------------------------------------------------------------------------------------------------ atlas probe
// ADR-0054 amendment 3: Fox can rewrite the atlas layers in place (another area's ground, or higher mips streaming in)
// without a new texture object, so the relief would keep the old shapes. One fingerprint per layer from 64 texels of
// mip 0 spread over its period; the plugin compares it with the one taken when the layer was built.
RWStructuredBuffer<float> u_probe : register(u4);   // [16]
groupshared float s_probe[64];

[numthreads(64, 1, 1)]
void cs_probe(uint3 gid : SV_GroupID, uint t : SV_GroupIndex)
{
    uint layer = gid.x;
    uint2 origin = uint2((layer & 3u) * r_tile + r_border, (layer >> 2) * r_tile + r_border);
    uint period = r_tile - 2u * r_border;
    uint step = period / 8u;
    uint2 q = uint2((t & 7u) * step + (t * 37u) % max(step, 1u), (t >> 3) * step + (t * 53u) % max(step, 1u));
    float4 c = t_nrm.Load(int3(origin + min(q, period - 1u), 0));
    s_probe[t] = dot(c, float4(1.0, 2.17, 3.31, 5.03)) * (1.0 + 0.013 * (float)t);
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint w = 32; w > 0; w >>= 1)
    {
        if (t < w)
        {
            s_probe[t] += s_probe[t + w];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (t == 0)
    {
        u_probe[layer] = s_probe[0];
    }
}
