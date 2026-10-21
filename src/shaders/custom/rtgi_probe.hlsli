// RTGI v2, G2 (screen probes; ADR-0042 RT stage, 2026-10-20): the probe rules shared by the offline harness
// (tests/rt/rtgi_v2.cpp) and, later, the game's ray pass. No resources here: positions are in one frame (world - origin),
// normals unit length.
//
// Why probes: the RTGI v1 gather traced 8 rays per half-res pixel and smoothed them with an edge-aware a-trous filter, which
// left blotches the size of the filter (scored against the path-traced reference, tools/rtgi_score.py). Here one probe per
// tile of the traced grid traces many rays (64) over the hemisphere of its surface, neighbouring probes on the same surface
// share their result, and each pixel takes its light from the probes around it that lie on its own surface (plane distance
// + facing). Pixels no probe covers (edges, small things) get probes of their own at a finer spacing (adaptive probes,
// as in Lumen's screen probes). No history: everything is from the frame being traced.

#ifndef RTGI_PROBE_HLSLI
#define RTGI_PROBE_HLSLI

// probe rays: 64 = 8 x 8 strata of the cosine-weighted hemisphere, jittered per probe
static const uint kRtgiProbeRays = 64u;
// a pixel needs probe weight at least this much from the base probes, else its sub-tile gets an adaptive probe
static const float kRtgiCoverMin = 0.1;

// The stratified cosine sample k of a probe: (stratum + jitter) / 8 in each axis.
float2 RtgiProbeU(uint k, float2 jitter)
{
    return (float2(k & 7u, k >> 3) + jitter) * 0.125;
}

// How much a probe at Pp speaks for a surface point P: same plane (the distance of each from the other's geometric plane, gn,
// against a tolerance growing with the distance from the camera), facing the same way (the SHADING normals, sn: the light is
// gathered around them, and the game shades grass and leaf cards with up-facing normals whatever way the card faces; cos^facePow,
// soft: diffuse light changes slowly with the normal), near on screen (pixel distance pd2, squared, against sigma in pixels).
float RtgiProbeWeight(float3 P, float3 gn, float3 sn, float dist, float3 Pp, float3 gnp, float3 snp, float pd2, float sigma,
    float facePow)
{
    float tol = 0.02 + 0.01 * dist;
    float plane = abs(dot(P - Pp, gnp)) + abs(dot(Pp - P, gn));
    float wPlane = exp(-plane / tol);
    float wFace = pow(saturate(dot(sn, snp)), facePow);
    float wNear = exp(-0.5 * pd2 / (sigma * sigma));
    return wPlane * wFace * wNear;
}

// Probe-to-probe weight for the probe filter (neighbours share their irradiance): same plane and facing, no screen term.
float RtgiProbeShare(float3 Pa, float3 gna, float3 sna, float dist, float3 Pb, float3 gnb, float3 snb, float facePow)
{
    return RtgiProbeWeight(Pa, gna, sna, dist, Pb, gnb, snb, 0.0, 1.0, facePow);
}

// A probe ray: cosine-weighted around the shading normal, mirrored above the geometric surface (as the RTGI v1 rays,
// rt_vis_cs.hlsl), so a card lit as if facing up gathers the light of the sky above it.
float3 RtgiProbeDir(float3 sn, float3 gn, float3 cosDir)
{
    return dot(cosDir, gn) < 0.0 ? reflect(cosDir, gn) : cosDir;
}

// ---- G3: contact rays and the direction term ----
// Why: a probe's light is the light where the probe sits; next to an edge, under a thing standing on a surface or in a corner
// the pixel sees less of the world than the probe a few pixels away (G2 scored ~10 % bright in the shed, soft at the shelf
// edge). Split each gather at the contact radius rc: the light from beyond rc (far) comes from the probes, scaled by how much
// of the hemisphere the pixel's own short rays find open against the probes' share (V_px / V_p); the light from hits within rc
// (near) the pixel traces itself. The far light also varies with the normal (bumps, normal maps): each probe keeps a direction
// term D (per channel) with E_far(n) ~ n . D, from the same rays: D = mean(L d / cos), cos against the probe's normal.

// the contact radius: scale x one probe tile's footprint at distance dist (tilePx full-res pixels), at least 5 cm
float RtgiContactRadius(float dist, float pxAngle, float tilePx, float scale)
{
    return max(0.05, scale * tilePx * pxAngle * dist);
}

// One probe's far light at a pixel's shading normal sn: the probe's own far light Efar (exact at its normal snp) times how the
// direction term changes it from snp to sn, per channel, within 1/2 .. 2. As a ratio, a probe's level never moves: the first
// try (Efar replaced by n . D) read the canyon and the desert 10-12 % dark, because rays mirrored above a grass card's
// geometric normal fall below the up-facing shading normal the game gives grass.
float3 RtgiFarAtNormal(float3 Efar, float3 Dr, float3 Dg, float3 Db, float3 snp, float3 sn)
{
    float3 at = float3(dot(Dr, sn), dot(Dg, sn), dot(Db, sn));
    float3 at0 = float3(dot(Dr, snp), dot(Dg, snp), dot(Db, snp));
    return Efar * clamp(at / max(at0, 1e-4 + 1e-3 * Efar), 0.5, 2.0);
}

// the pixel's open share against the probes'
float RtgiContactRatio(float vPx, float vProbe)
{
    return clamp(vPx / max(vProbe, 0.05), 0.0, 2.0);
}

#endif
