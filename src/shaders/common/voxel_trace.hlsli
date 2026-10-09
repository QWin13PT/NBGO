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
