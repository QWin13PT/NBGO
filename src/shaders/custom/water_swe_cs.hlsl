// River shallow-water simulation (ADR-0031 W9). World-space toroidal grid around the camera:
// 512 x 512 cells of 0.25 m (128 m), cell = floor(world xz / 0.25) & 511 (follows the camera
// without copying; cells that wrap in are reset).
//
// Passes (all dispatched at the first river draw of a frame, before Fox's river meshes):
//   observe_main  depth buffer (half res) -> world positions -> highest geometry within a band around
//                 the known river surface, per cell (rocks, banks, Snake's legs). Atomic max into u2.
//   merge_main    folds this frame's observations into the persistent terrain (bed, Fox surface, Fox
//                 flow target), clears the per-frame marks.
//   main          one shallow-water step (run twice per frame): semi-Lagrangian advection of velocity
//                 and foam, depth from the upwind flux divergence, gravity from the free-surface slope,
//                 dry cells act as walls; relaxation toward Fox's surface level and flow keeps the
//                 simulation consistent with the game. Writes the shading texture.
//   centre_main   stores this frame's centre cell.
// Shallow-water scheme after Chentanez & Mueller, "Real-time simulation of large bodies of water
// with small scale details" (SCA 2010): collocated simplification, written for MGSV-CS.

#define SN 512
#define SMASK (SN - 1)

cbuffer cPSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
    float4 g_viewportSize;
    float4 g_exposure;
    float4 g_fogParam[3];
    float4 g_fogColor;
    float4 g_cameraCenterOffset;
    float4 g_shadowMapRes;
};

cbuffer cMgsvcsSwe : register(b13)
{
    float4 g_s0;   // x cell (m), y dt (s, per substep), z gravity, w depth-buffer size x
    float4 g_s1;   // x depth-buffer size y, y level relax (1/s), z flow relax (1/s), w damping (1/s)
    float4 g_s2;   // x foam from obstacles, y foam from speed, z foam decay (s), w default depth (m)
    float4 g_s3;   // x band below surface (m), y band above surface (m), z frame index, w flow scale
};

// persistent terrain: x bed height, y Fox surface height, z ages (surface frames + 4096 * bed frames),
// w Fox flow target (packed half2 as uint bits)
Texture2D<float4> g_terrainPrev : register(t0);
RWTexture2D<float4> g_terrain : register(u0);
// solver state: x depth h, y u, z v, w foam
Texture2D<float4> g_statePrev : register(t1);
RWTexture2D<float4> g_state : register(u1);
RWTexture2D<uint> g_obs : register(u2);        // bed observations this frame (encoded height)
RWTexture2D<uint> g_surfMark : register(u3);   // river PS: surface height this frame (encoded)
RWTexture2D<uint> g_flowMark : register(u4);   // river PS: Fox flow this frame (packed half2)
RWTexture2D<float4> g_out : register(u5);      // shading: x surface perturbation (m), y u, z v, w foam
RWBuffer<int> g_centre : register(u6);
Texture2D<float> g_depth : register(t2);       // Fox scene depth (reversed Z), observe pass only

static const uint kNoAge = 0xffff;

uint EncodeH(float y) { return (uint)clamp((y + 3000.0) * 256.0, 1.0, 4294967040.0); }
float DecodeH(uint e) { return e / 256.0 - 3000.0; }

int2 CentreCell()
{
    return int2(floor(g_eyepos.xz / g_s0.x));
}

int2 WorldCell(int2 t, int2 c)
{
    int2 lo = c - SN / 2;
    int2 m = lo & SMASK;
    int2 d = (t - m) & SMASK;
    return lo + d;
}

float4 TerrainAt(int2 t) { return g_terrainPrev[uint2(t & SMASK)]; }
float4 StateAt(int2 t) { return g_statePrev[uint2(t & SMASK)]; }

float4 StateBilinear(float2 p)
{
    float2 f = frac(p);
    int2 i = int2(floor(p));
    return lerp(lerp(StateAt(i), StateAt(i + int2(1, 0)), f.x), lerp(StateAt(i + int2(0, 1)), StateAt(i + int2(1, 1)), f.x), f.y);
}

// ------------------------------------------------------------------ observe
[numthreads(8, 8, 1)]
void observe_main(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(g_s0.w, g_s1.x);
    float2 pix = float2(id.xy) * 2.0 + 1.0;          // half resolution
    if (any(pix >= size))
    {
        return;
    }
    float d = g_depth[uint2(pix)];
    if (d <= 0.0)
    {
        return;   // sky
    }
    float viewZ = g_projParam.z / (d - g_projParam.w);
    float2 ndc = float2(pix.x / size.x * 2.0 - 1.0, 1.0 - pix.y / size.y * 2.0);
    float3 v = float3(ndc.x * viewZ / g_proj[0].x, ndc.y * viewZ / g_proj[1].y, viewZ);
    // b2 = Fox's river-draw cPSScene: rows 8..10 are the view there (forward pass); the deferred passes hold
    // the inverse (eye in the w column). Handle both: world = eye + R^T v, or eye + Rinv v.
    bool inv = all(abs(float3(g_view[0].w, g_view[1].w, g_view[2].w) - g_eyepos.xyz) < 0.05);
    float3 wd = inv ? float3(dot(g_view[0].xyz, v), dot(g_view[1].xyz, v), dot(g_view[2].xyz, v))
                    : g_view[0].xyz * v.x + g_view[1].xyz * v.y + g_view[2].xyz * v.z;
    float3 wp = g_eyepos.xyz + wd;
    int2 c = int2(floor(wp.xz / g_s0.x));
    float4 ter = TerrainAt(c);
    uint surfAge = (uint)ter.z & 4095u;
    if (surfAge > 600u)
    {
        return;   // no river known here
    }
    if (wp.y < ter.y - g_s3.x || wp.y > ter.y + g_s3.y)
    {
        return;   // bridges, canopy, deep bed
    }
    InterlockedMax(g_obs[uint2(c & SMASK)], EncodeH(wp.y));
}

// ------------------------------------------------------------------ merge
[numthreads(8, 8, 1)]
void merge_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 cNow = CentreCell();
    int2 cPrev = int2(g_centre[0], g_centre[1]);
    bool wrapped = (cPrev.x == int(0x7fffffff)) || any(WorldCell(t, cNow) != WorldCell(t, cPrev));
    float4 ter = wrapped ? float4(0.0, 0.0, 4095.0 + 4096.0 * 4095.0, 0.0) : g_terrainPrev[id.xy];
    uint ages = (uint)ter.z;
    uint surfAge = ages & 4095u;
    uint bedAge = ages >> 12;
    uint obs = g_obs[id.xy];
    uint surf = g_surfMark[id.xy];
    uint flow = g_flowMark[id.xy];
    if (surf != 0u)
    {
        ter.y = DecodeH(surf);
        surfAge = 0u;
    }
    else
    {
        surfAge = min(surfAge + 1u, 4095u);
    }
    if (obs != 0u)
    {
        ter.x = DecodeH(obs);
        bedAge = 0u;
    }
    else
    {
        bedAge = min(bedAge + 1u, 4095u);
    }
    if (bedAge >= 4095u)
    {
        ter.x = ter.y - g_s2.w;   // never seen: assume a default depth under Fox's surface
    }
    if (flow != 0u)
    {
        ter.w = asfloat(flow);
    }
    ter.z = (float)(surfAge + (bedAge << 12));
    g_terrain[id.xy] = ter;
    g_obs[id.xy] = 0u;
    g_surfMark[id.xy] = 0u;
    g_flowMark[id.xy] = 0u;
    if (wrapped)
    {
        g_state[id.xy] = 0.0;   // also reset the solver state of wrapped cells (written to the
                                // ping-pong target the next solve reads as 'previous')
    }
}

// ------------------------------------------------------------------ solve
float2 UnpackFlow(float w)
{
    uint p = asuint(w);
    return p != 0u ? float2(f16tof32(p & 0xffffu), f16tof32(p >> 16)) : 0.0;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float dx = g_s0.x;
    float dt = g_s0.y;
    float g = g_s0.z;
    float4 ter = g_terrainPrev[id.xy];   // (the merged terrain is bound as 'prev' for the solve)
    uint surfAge = (uint)ter.z & 4095u;
    bool river = surfAge < 120u;         // Fox drew river here within ~2 s
    float B = ter.x;
    float Hs = ter.y;

    float4 s = StateAt(t);
    if (!river)
    {
        g_state[id.xy] = float4(0.0, 0.0, 0.0, s.w * 0.9);
        g_out[id.xy] = 0.0;
        return;
    }
    // 1) advect velocity and foam (semi-Lagrangian)
    float2 vel = s.yz;
    float2 back = vel * dt / dx;
    float4 adv = StateBilinear(float2(t) - back);
    vel = adv.yz;
    float foam = adv.w;
    float h = s.x;

    // 2) depth from the upwind flux divergence (neighbours from the previous state)
    float4 sE = StateAt(t + int2(1, 0)), sW = StateAt(t - int2(1, 0));
    float4 sN = StateAt(t + int2(0, 1)), sS = StateAt(t - int2(0, 1));
    float uE = 0.5 * (s.y + sE.y), uW = 0.5 * (s.y + sW.y);
    float vN = 0.5 * (s.z + sN.z), vS = 0.5 * (s.z + sS.z);
    float fE = uE * (uE > 0.0 ? s.x : sE.x);
    float fW = uW * (uW > 0.0 ? sW.x : s.x);
    float fN = vN * (vN > 0.0 ? s.x : sN.x);
    float fS = vS * (vS > 0.0 ? sS.x : s.x);
    h -= dt / dx * (fE - fW + fN - fS);

    // 3) gravity from the free-surface slope; dry neighbours are walls (no slope through them)
    const float wet = 0.02;
    float eta = B + s.x;
    float etaE = (sE.x > wet) ? TerrainAt(t + int2(1, 0)).x + sE.x : eta;
    float etaW = (sW.x > wet) ? TerrainAt(t - int2(1, 0)).x + sW.x : eta;
    float etaN = (sN.x > wet) ? TerrainAt(t + int2(0, 1)).x + sN.x : eta;
    float etaS = (sS.x > wet) ? TerrainAt(t - int2(0, 1)).x + sS.x : eta;
    vel -= dt * g * float2(etaE - etaW, etaN - etaS) / (2.0 * dx);
    if (sE.x <= wet) vel.x = min(vel.x, 0.0);
    if (sW.x <= wet) vel.x = max(vel.x, 0.0);
    if (sN.x <= wet) vel.y = min(vel.y, 0.0);
    if (sS.x <= wet) vel.y = max(vel.y, 0.0);

    // 4) stay with the game: level toward Fox's surface, flow toward Fox's flow (where known)
    float target = max(Hs - B, 0.0);
    h += (target - h) * saturate(g_s1.y * dt);
    float2 foxFlow = UnpackFlow(ter.w) * g_s3.w;
    if (any(foxFlow != 0.0))
    {
        vel += (foxFlow - vel) * saturate(g_s1.z * dt);
    }
    vel *= saturate(1.0 - g_s1.w * dt);
    h = max(h, 0.0);
    if (h <= wet)
    {
        vel = 0.0;
    }
    float sp = length(vel);
    vel = sp > 8.0 ? vel * (8.0 / sp) : vel;

    // 5) foam: water hitting an obstacle (dry neighbour) and fast / converging water makes white water
    float dryN = (sE.x <= wet) + (sW.x <= wet) + (sN.x <= wet) + (sS.x <= wet);
    float div = (sE.y - sW.y + sN.z - sS.z) / (2.0 * dx);
    foam *= exp(-dt / max(g_s2.z, 0.05));
    // obstacle foam is strongest where water slides past the obstacle (fast), so it streams off the
    // rock's sides into a trail; converging water in front adds a smaller bow-wave share.
    foam += dt * (g_s2.x * dryN * 0.25 * (0.15 + sp * sp * 0.6) + g_s2.y * saturate(sp - 2.0) + saturate(-div * 0.15));
    foam = saturate(foam);

    g_state[id.xy] = float4(h, vel, foam);
    float pert = (h > wet) ? clamp(B + h - Hs, -0.5, 0.5) : 0.0;
    g_out[id.xy] = float4(pert, vel, foam);
}

// ------------------------------------------------------------------ centre
[numthreads(1, 1, 1)]
void centre_main(uint3 id : SV_DispatchThreadID)
{
    int2 c = CentreCell();
    g_centre[0] = c.x;
    g_centre[1] = c.y;
}
