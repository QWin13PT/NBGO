// Tracing through the voxel world's density volume (ADR-0039 step 2), shared by voxel_ao_cs.hlsl and local_light_ps.hlsl.
// A sample at distance t along a ray uses the finest level that contains it AND whose cell is at least t * kVgConeSlope (so long
// rays read coarse levels, like a cone), and steps about one cell of that level. Outside every level = open sky.
// Needs: voxel_gi.hlsli, a Texture3D<float> density and a linear-clamp sampler passed in.

static const float kVgConeSlope = 0.12;

// Density at p (0..1) from the finest level that contains p and whose cell is >= minCell; the step to take and the level used.
// inside = false when p is beyond the coarsest level (open sky).
float VgSample(Texture3D<float> dens, SamplerState smp, float3 eye, float3 p, float minCell, out float stepLen, out bool inside,
    out int usedLevel)
{
    inside = false;
    stepLen = kVgCell[VG_LEVELS - 1];
    usedLevel = VG_LEVELS - 1;
    float result = 0.0;
    [unroll]
    for (int level = 0; level < VG_LEVELS; ++level)
    {
        float cell = kVgCell[level];
        float3 g = (p - VgOrigin(eye, level)) / cell;
        bool usable = !inside && (cell >= minCell || level == VG_LEVELS - 1) && all(g >= 0.5) && all(g <= VgDims() - 0.5);
        if (usable)
        {
            inside = true;
            stepLen = cell * 0.8;
            usedLevel = level;
            result = dens.SampleLevel(smp, VgDensUvw(g, level), 0);
        }
    }
    return result;
}

// Finest level cell containing p (for the start offset off a surface); the coarsest when outside all.
float VgCellAt(float3 eye, float3 p)
{
    [unroll]
    for (int level = 0; level < VG_LEVELS; ++level)
    {
        float3 g = (p - VgOrigin(eye, level)) / kVgCell[level];
        if (all(g >= 1.0) && all(g <= VgDims() - 1.0))
        {
            return kVgCell[level];
        }
    }
    return kVgCell[VG_LEVELS - 1];
}

// Transmittance from 'start' along 'dir' over 'len' metres: exp(-k * sum(density * dt * falloff(t))). falloff 1 = none.
float VgTransmittance(Texture3D<float> dens, SamplerState smp, float3 eye, float3 start, float3 dir, float len, float jitter,
    float k, bool distanceFalloff)
{
    float t = kVgCell[0] * (0.5 + jitter);
    float absorb = 0.0;
    [loop]
    for (int s = 0; s < 48 && t < len; ++s)
    {
        float stepLen;
        bool inside;
        int lv;
        float d = VgSample(dens, smp, eye, start + dir * t, t * kVgConeSlope, stepLen, inside, lv);
        if (!inside)
        {
            break;
        }
        float w = distanceFalloff ? (1.0 - saturate(t / len)) : 1.0;
        absorb += d * stepLen * w;
        if (absorb * k > 6.0)
        {
            break;   // fully blocked
        }
        t += stepLen;
    }
    return exp(-k * absorb);
}

// Soft shadow toward an area light of radius 'lightRadius' at distance 'len': a cone from the receiver (radius 0) to the light
// (radius lightRadius) read from ever coarser levels as it widens. Deterministic (no jitter): no dither in the penumbra.
float VgConeTransmittance(Texture3D<float> dens, SamplerState smp, float3 eye, float3 start, float3 dir, float len, float lightRadius,
    float k)
{
    float t = kVgCell[0] * 0.5;
    float absorb = 0.0;
    [loop]
    for (int s = 0; s < 48 && t < len; ++s)
    {
        float r = max(kVgCell[0] * 0.5, lightRadius * t / max(len, 1e-3));
        float stepLen;
        bool inside;
        int lv;
        float d = VgSample(dens, smp, eye, start + dir * t, r, stepLen, inside, lv);
        if (!inside)
        {
            break;
        }
        // a wide cone partly passes a blocker: scale the absorption by how much of the cone the cell covers
        float cover = saturate(kVgCell[lv] / max(2.0 * r, kVgCell[lv]));
        absorb += d * stepLen * cover;
        if (absorb * k > 6.0)
        {
            break;
        }
        t += stepLen;
    }
    return exp(-k * absorb);
}

// Where a lamp's light really leaves from, for shadow rays only. Fox places some lights INSIDE their housing (a fire inside its
// barrel, a bulb inside its cage): every ray toward that point crosses the housing's own walls and the lamp lit nothing (human
// 2026-10-10: "even that fire is not casting light"). The point is lifted in 12.5 cm steps (up to 75 cm) while it sits in a filled
// voxel or is walled in on 3 or 4 sides within 40 cm; the first free point is returned (the original when none is found).
float3 VgFreeLightPos(Texture3D<float> dens, SamplerState smp, float3 eye, float3 lw)
{
    // One full level search at the lamp; every height and wall tap then reads that level directly (the lift is at most
    // 75 cm). A full VgSample per tap (6 levels unrolled x 5 taps x 7 heights, inlined into the callers' loops) made
    // voxel_lamps_cs take 4-6 minutes to compile: a white screen at start-up (2026-10-10).
    float stepLen;
    bool inside;
    int lv;
    VgSample(dens, smp, eye, lw, 0.0, stepLen, inside, lv);
    if (!inside)
    {
        return lw;
    }
    float cell = kVgCell[lv];
    float3 org = VgOrigin(eye, lv);
    float3 hi = VgDims() - 0.5;
    [loop]
    for (int h = 0; h < 7; ++h)
    {
        float3 p = lw + float3(0.0, 0.125 * h, 0.0);
        float3 g = (p - org) / cell;
        if (any(g < 0.5) || any(g > hi))
        {
            return p;   // left the level's window: open
        }
        if (dens.SampleLevel(smp, VgDensUvw(g, lv), 0) > 0.3)
        {
            continue;   // inside a filled voxel: lift further
        }
        int walls = 0;
        [loop]
        for (int k = 0; k < 4; ++k)
        {
            float2 o = k == 0 ? float2(0.4, 0.0) : (k == 1 ? float2(-0.4, 0.0) : (k == 2 ? float2(0.0, 0.4) : float2(0.0, -0.4)));
            float3 gw = clamp(g + float3(o.x, 0.0, o.y) / cell, 0.5, hi);
            walls += dens.SampleLevel(smp, VgDensUvw(gw, lv), 0) > 0.3 ? 1 : 0;
        }
        if (walls < 3)
        {
            return p;
        }
    }
    return lw;
}

// As VgSample, but only levels 0..maxLevel are used: a point outside them reads as open (inside = false). For the near-field trace,
// which must never read the coarse levels (2 .. 8 m cells: a cell touching any surface is solid there, "fat" voxels).
float VgSampleMax(Texture3D<float> dens, SamplerState smp, float3 eye, float3 p, float minCell, int maxLevel, out float stepLen,
    out bool inside, out int usedLevel)
{
    inside = false;
    stepLen = kVgCell[0];
    usedLevel = 0;
    float result = 0.0;
    [unroll]
    for (int level = 0; level < VG_LEVELS; ++level)
    {
        float cell = kVgCell[level];
        float3 g = (p - VgOrigin(eye, level)) / cell;
        bool usable = !inside && level <= maxLevel && (cell >= minCell || level == maxLevel) && all(g >= 0.5) &&
            all(g <= VgDims() - 0.5);
        if (usable)
        {
            inside = true;
            stepLen = cell * 0.8;
            usedLevel = level;
            result = dens.SampleLevel(smp, VgDensUvw(g, level), 0);
        }
    }
    return result;
}
