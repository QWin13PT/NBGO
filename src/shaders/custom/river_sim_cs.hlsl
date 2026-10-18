// River v3 (ADR-0037) steady flow: terrain bed, obstacles, depth-aware projection, Froude and Bernoulli surface.
// World-anchored toroidal grid, 256 x 256 cells of 0.5 m around the camera (river_common.hlsli).
//
// Passes, dispatched by the plugin at the first main-pass river draw of a frame (before Fox's river meshes):
//   obs_main     (one thread per 2x2 depth pixels) Fox depth -> world position -> height above the terrain heightmap.
//                A pixel clearly above it, near the river surface, is a prop or body (rock, log, Snake): max-encoded
//                top height into u1; a pixel on (or below) the terrain is a "clear" observation (value 1). The heightmap
//                is not exact everywhere (Afghanistan: rock beds sit 0.1-0.5 m off it), so "clear" means "not a prop",
//                not "within 12 cm of the terrain": otherwise a prop that left (Snake) would never be forgotten.
//                Also marks the waterline contact map u7 (0.25 m cells): depth pixels 3-50 cm above the river surface,
//                independent of the heightmap (legs, rock edges, logs) for the wave field, and the fine ripple contact
//                (pixels 2-30 cm above the surface: the legs' outline) on the ripples' two grids for river_ripple_cs:
//                u4 near (2 cm, 4 m ahead of the camera), u5 far (8 cm, round the camera).
//   prep_main    per cell: terrain bed (u0), persistent obstacle state (u5), geometry (u2): x = depth H (0 if not
//                fluid), y = kind, zw = authored flow (m/s) scaled by the reach slope. Resets cells the window just wrapped.
//                A prop only becomes an OBSTACLE once it has been there for about five seconds (static coverage w > 0.7):
//                a wading body passes through cells without ever becoming a wall, a rock is a wall at first sight.
//   div_main     per cell: divergence of the authored discharge q* = H * u0 across open faces -> u4
//   gs_main      one red-black Gauss-Seidel (SOR) half sweep on the pressure p (u3); the plugin runs K x 2 per frame,
//                warm-started: the geometry is mostly static, so the solution converges over frames
//   vel_main     per cell: q = q* - grad p on open faces -> velocity, bank taper, wake behind obstacles, Froude number,
//                Bernoulli surface height -> u7 (xy = velocity, z = surface offset (m), w = Froude)
//   centre_main  stores this frame's camera cell (wrap detection next frame)
//   check_main   terrain-vs-depth self-check for the log (counters in g_centre[8..16], only when r3.w = 1)
// Reference + test: tests/river_flow_ref.py, tests/river_gpu_test.cpp.
#include "river_common.hlsli"
#include "river_ripple_common.hlsli"

Texture2D<float> g_depth : register(t1);
Texture2D<float4> g_geomIn : register(t2);
Texture2D<float4> g_rhsIn : register(t3);

RWTexture2D<float> g_bed : register(u0);
RWTexture2D<uint> g_obsMax : register(u1);      // 0 nothing seen, 1 terrain seen (clear), >= 2 encoded top of a prop
RWTexture2D<float4> g_geom : register(u2);
RWTexture2D<float> g_p : register(u3);
RWTexture2D<float4> g_rhs : register(u4);        // x rhs, y open face count, z open mask (bit0 L, 1 R, 2 B, 3 T)
RWStructuredBuffer<float4> g_obsState : register(u5);   // x top height (-1e9 = none), y frames since observed, z clear streak (frames), w static coverage (-1 = unknown)
RWBuffer<int> g_centre : register(u6);
RWTexture2D<float4> g_flow : register(u7);       // vel_main
RWTexture2D<uint> g_contact : register(u7);      // obs_main only: waterline contact map, 512 x 512 (0.25 m cells)
RWTexture2D<uint> g_ripContact : register(u4);   // obs_main only: fine ripple contact, NEAR grid (2 cm, 4 m ahead of the camera)
RWTexture2D<uint> g_ripContactFar : register(u5); // obs_main only: fine ripple contact, FAR grid (8 cm, round the camera)
// Plants (ADR-0037 amendment 20; human 2026-10-16: "the plants shouldn't produce ripples, and should produce less foam since they are
// not a hard obstacle"): Fox's G-buffer material index tells them apart (43 = grass / foliage, analysis/materials.md).
Texture2D<float4> g_matIn : register(t9);        // obs_main only: Fox's "specular" G-buffer target, z = material index / 255 (unbound: none)
RWTexture2D<uint> g_plant : register(u3);        // obs_main only: 1 where a plant stands in / over the water this frame (256^2, cleared)
static const float kPlantMaterial = 43.0;

static const int2 kDir[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };   // L R B T (world x, z)

// ------------------------------------------------------------------ obstacles from the depth buffer
float3 WorldFromDepth(float2 pix, float2 size, float d, float3 eye)
{
    float viewZ = g_projParam.z / (d - g_projParam.w);
    float2 ndc = float2(pix.x / size.x * 2.0 - 1.0, 1.0 - pix.y / size.y * 2.0);
    float3 v = float3(ndc.x * viewZ / g_proj[0].x, ndc.y * viewZ / g_proj[1].y, viewZ);
    return eye + g_view[0].xyz * v.x + g_view[1].xyz * v.y + g_view[2].xyz * v.z;
}

[numthreads(8, 8, 1)]
void obs_main(uint3 id : SV_DispatchThreadID)
{
    uint2 dim;
    g_depth.GetDimensions(dim.x, dim.y);
    uint2 px = id.xy * 2u + 1u;
    if (any(px >= dim) || !TerrainValid())
    {
        return;
    }
    float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0 || d >= 1.0)
    {
        return;   // sky / cleared
    }
    float3 eye = FoxEye();
    float3 wp = WorldFromDepth(float2(px) + 0.5, float2(dim), d, eye);
    int2 lo = int2(floor(eye.xz / r0.x)) - RN / 2;
    int2 c = int2(floor(wp.xz / r0.x));
    if (!InWindow(c, lo))
    {
        return;
    }
    float4 rm = RiverCell(c);
    if (rm.z < 0.5)
    {
        return;   // not under a river mesh
    }
    float above = wp.y - TerrainHeight(wp.xz);
    float dy = wp.y - rm.w;                 // height above the river surface
    if (r13.x > 0.5)
    {
        uint2 md;
        g_matIn.GetDimensions(md.x, md.y);
        if (md.x > 0u)
        {
            uint2 mp = min(uint2((float2(px) + 0.5) / float2(dim) * float2(md)), md - 1u);
            float mi = g_matIn.Load(int3(mp, 0)).z * 255.0;
            if (abs(mi - kPlantMaterial) < 0.5)
            {
                // a plant: the water flows through it; it starts no waves, ripples or wakes and is no rock (only a little foam, from
                // the plant map). Counted for the log: [30] plant pixels over the river, [31] of them standing in the water
                if (r3.w > 0.5)
                {
                    InterlockedAdd(g_centre[30], 1);
                }
                if (dy > -0.3 && dy < r2.y)
                {
                    g_plant[TexelOf(c)] = 1u;
                    if (r3.w > 0.5)
                    {
                        InterlockedAdd(g_centre[31], 1);
                    }
                }
                return;
            }
        }
    }
    if (r3.w > 0.5)
    {
        // why rocks are (not) found (log "river v3 obstacle test"): [18] pixels over the river; [20..29] the pixels standing more
        // than r2.x above the terrain, by height above the river surface (< -0.5, -0.5..0, 0..0.3, 0.3..0.6, 0.6..0.9, 0.9..1.5,
        // 1.5..3, 3..6, 6..12, > 12 m); [17] of those, rejected as more than r2.y above the surface
        InterlockedAdd(g_centre[18], 1);
        if (above > r2.x)
        {
            int bin = dy < -0.5 ? 0 : (dy < 0.0 ? 1 : (dy < 0.3 ? 2 : (dy < 0.6 ? 3 : (dy < 0.9 ? 4 : (dy < 1.5 ? 5 : (dy < 3.0 ? 6 :
                (dy < 6.0 ? 7 : (dy < 12.0 ? 8 : 9))))))));
            InterlockedAdd(g_centre[20 + bin], 1);
            if (dy >= r2.y)
            {
                InterlockedAdd(g_centre[17], 1);
            }
        }
    }
    if (r8.x > 0.0 && dy > 0.03 && dy < 0.5)
    {
        // waterline contact: something that stands in the water here (legs, a rock's edge, a log): independent of the heightmap
        g_contact[uint2(int2(floor(wp.xz / (0.5 * r0.x))) & 511)] = 1u;
    }
    if (r11.x > 0.0 && dy > 0.02 && dy < 0.3)
    {
        // the fine ripples' two grids (river_ripple_common.hlsli, amendment 29): what stands in the water at the waterline
        int2 cn = int2(floor(wp.xz / kRipCellNear));
        int2 dn = cn - RipLoAt(RipCentreNear(eye, g_view[2].xyz), kRipCellNear);
        if (all(dn >= 0) && all(dn < RIP_PN))
        {
            g_ripContact[uint2(cn & RIP_PMASK)] = 1u;
        }
        int2 cf = int2(floor(wp.xz / kRipCellFar));
        int2 df = cf - RipLoAt(eye.xz, kRipCellFar);
        if (all(df >= 0) && all(df < RIP_PN))
        {
            g_ripContactFar[uint2(cf & RIP_PMASK)] = 1u;
        }
    }
    if (above > r2.x && dy < r2.y)
    {
        InterlockedMax(g_obsMax[TexelOf(c)], EncodeH(wp.y));
        if (r3.w > 0.5)
        {
            InterlockedAdd(g_centre[11], 1);
        }
    }
    else if (above <= r2.x)
    {
        InterlockedMax(g_obsMax[TexelOf(c)], 1u);   // not a prop: what the camera sees here is the ground (or a rock bed)
        if (r3.w > 0.5)
        {
            InterlockedAdd(g_centre[12], 1);
            if (dy < -0.02)
            {
                // how far the visible bed is from the heightmap, 10 cm bins from -1.5 m (log: median / p10 / p90)
                InterlockedAdd(g_centre[32 + clamp((int)floor((above + 1.5) * 10.0), 0, 29)], 1);
            }
        }
    }
}

// Self-check of the terrain capture against Fox's depth buffer (plugin log every 5 s): how many of the depth pixels in
// view lie on the heightmap. Needs no river. g_centre[8] tested, [9] within 10 cm, [10] within 50 cm.
[numthreads(8, 8, 1)]
void check_main(uint3 id : SV_DispatchThreadID)
{
    uint2 dim;
    g_depth.GetDimensions(dim.x, dim.y);
    uint2 px = id.xy * 4u + 2u;
    if (any(px >= dim) || !TerrainValid())
    {
        return;
    }
    float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0 || d >= 1.0)
    {
        return;
    }
    float viewZ = g_projParam.z / (d - g_projParam.w);
    if (viewZ < 1.0 || viewZ > 150.0)
    {
        return;
    }
    float3 wp = WorldFromDepth(float2(px) + 0.5, float2(dim), d, FoxEye());
    float above = abs(wp.y - TerrainHeight(wp.xz));
    InterlockedAdd(g_centre[8], 1);
    if (above < 0.1)
    {
        InterlockedAdd(g_centre[9], 1);
    }
    if (above < 0.5)
    {
        InterlockedAdd(g_centre[10], 1);
    }
}

// ------------------------------------------------------------------ geometry
[numthreads(8, 8, 1)]
void prep_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 cNow = int2(floor(FoxEye().xz / r0.x));
    int2 lo = cNow - RN / 2;
    int2 c = WorldCell(t, lo);
    int2 prev = int2(g_centre[0], g_centre[1]);
    bool wrapped = prev.x == 2147483647 || any(WorldCell(t, prev - RN / 2) != c);
    float2 xz = CellCentre(c);
    float4 rm = RiverCell(c);
    bool terrain = TerrainValid();
    float bed = terrain ? TerrainHeight(xz) : 0.0;
    g_bed[id.xy] = bed;

    // persistent obstacle state. A prop is remembered while the cell is out of sight and forgotten after three frames in which
    // the camera sees the ground there. w = how long the prop has been there (EMA over ~1.5 s of "prop seen" frames): a body
    // walking through a cell never reaches 0.7, a rock does at first sight (a cell without history takes its first value). A body that
    // stands still becomes one after ~5 s; until then its waterline contact acts on the water directly (river_wave_cs: bow, impact).
    uint o = g_obsMax[id.xy];
    g_obsMax[id.xy] = 0u;
    uint si = id.y * RN + id.x;
    float4 os = wrapped ? float4(-1e9, 0.0, 0.0, -1.0) : g_obsState[si];
    float ema = 1.0 - exp(-r5.y / 4.0);
    if (o >= 2u)
    {
        os.x = DecodeH(o);
        os.y = 0.0;
        os.z = 0.0;
        // only a prop that reaches the water surface counts as "there": where the heightmap is off (Afghanistan: the bed itself reads
        // as a prop 0.3 m above it) a bed below the surface must not look like a rock
        float reach = os.x > rm.w - 0.03 ? 1.0 : 0.0;
        os.w = os.w < 0.0 ? reach : lerp(os.w, reach, ema);
    }
    else if (o == 1u)
    {
        os.y = 0.0;
        os.z += 1.0;
        os.w = os.w < 0.0 ? 0.0 : lerp(os.w, 0.0, ema);
        if (os.z >= 3.0)
        {
            os.x = -1e9;
        }
    }
    else
    {
        os.y += 1.0;
        if (os.y > r3.z)
        {
            os.x = -1e9;
            os.w = -1.0;
        }
    }
    g_obsState[si] = os;
    if (wrapped)
    {
        g_p[id.xy] = 0.0;
    }

    float kind = KIND_NONE;
    float H = 0.0;
    float2 u0 = 0.0;
    if (rm.z > 0.5 && terrain)
    {
        float Hs = rm.w;
        if (bed > Hs - 0.03)
        {
            kind = KIND_BANK;       // dry ground: props on it (grass, bushes, trees) are not in the water
        }
        else if (os.x > Hs - 0.03 && os.w > 0.7)
        {
            kind = KIND_OBSTACLE;   // a prop pokes through the surface and has been there for a while (rock, log, a body standing still)
        }
        else
        {
            kind = KIND_WATER;
            // a submerged prop makes the water shallower; a passing body (pokes through, not static) does not
            H = Hs - (os.x > Hs - 0.03 ? bed : max(bed, os.x));
        }
        // authored flow, smoothed over 3 x 3 cells (mesh seams)
        float2 fs = 0.0;
        float fn = 0.0;
        [unroll]
        for (int j = -1; j <= 1; ++j)
        {
            [unroll]
            for (int i = -1; i <= 1; ++i)
            {
                float4 n = RiverCell(c + int2(i, j));
                fs += n.xy * n.z;
                fn += n.z;
            }
        }
        u0 = fn > 0.0 ? fs / fn : 0.0;
        // reach slope (Manning: speed ~ sqrt(slope)): faster on steeper reaches, authored speed on flat ones
        float sp = length(u0);
        if (kind == KIND_WATER && sp > 1e-3)
        {
            float2 dir = u0 / sp;
            float s = (TerrainHeight(xz - dir * 4.0) - TerrainHeight(xz + dir * 4.0)) / 8.0;
            u0 *= clamp(sqrt(max(s, 0.0) / 0.01), 1.0, 2.5);
        }
    }
    g_geom[id.xy] = float4(H, kind, u0);
    if (r3.w > 0.5 && kind != KIND_NONE)
    {
        InterlockedAdd(g_centre[16], 1);
        InterlockedAdd(g_centre[kind == KIND_WATER ? 13 : (kind == KIND_OBSTACLE ? 14 : 15)], 1);
    }
}

[numthreads(1, 1, 1)]
void centre_main(uint3 id : SV_DispatchThreadID)
{
    int2 c = int2(floor(FoxEye().xz / r0.x));
    g_centre[0] = c.x;
    g_centre[1] = c.y;
}

// ------------------------------------------------------------------ projection
float FacePair(float4 Gc, float4 Gn, bool nInWin, int dir, out bool open)
{
    bool fc = Gc.x > 0.0;
    float2 q;
    if (!nInWin)
    {
        open = fc;   // the window edge is open to fluid cells (p = 0 beyond it)
        q = Gc.x * Gc.zw;
    }
    else
    {
        open = fc && Gn.x > 0.0;
        q = 0.5 * (Gc.x * Gc.zw + Gn.x * Gn.zw);
    }
    return open ? (dir < 2 ? q.x : q.y) : 0.0;
}

float PAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_p[TexelOf(c)] : 0.0;
}

[numthreads(8, 8, 1)]
void div_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    float4 G = g_geomIn.Load(int3(t, 0));
    float qf[4];
    float mask = 0.0;
    float nb = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 n = c + kDir[k];
        bool inw = InWindow(n, lo);
        float4 Gn = inw ? g_geomIn.Load(int3(TexelOf(n), 0)) : float4(0, 0, 0, 0);
        bool open;
        qf[k] = FacePair(G, Gn, inw, k, open);
        if (open)
        {
            mask += float(1 << k);
            nb += 1.0;
        }
    }
    float div = (qf[1] - qf[0] + qf[3] - qf[2]) / r0.x;
    g_rhs[id.xy] = float4(div * r0.x * r0.x, nb, mask, 0.0);
}

[numthreads(8, 8, 1)]
void gs_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    if (((c.x + c.y) & 1) != (int)r0.w)
    {
        return;
    }
    float4 R = g_rhsIn.Load(int3(t, 0));
    if (R.y < 0.5)
    {
        g_p[id.xy] = 0.0;
        return;
    }
    uint mask = (uint)R.z;
    float s = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        if (mask & (1u << k))
        {
            s += PAt(c + kDir[k], lo);
        }
    }
    float pn = (s - R.x) / (R.y + r1.y);
    g_p[id.xy] = lerp(g_p[id.xy], pn, r1.x);
}

// ------------------------------------------------------------------ velocity
[numthreads(8, 8, 1)]
void vel_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    float4 G = g_geomIn.Load(int3(t, 0));
    if (G.x <= 0.0)
    {
        g_flow[id.xy] = float4(0, 0, 0, 0);
        return;
    }
    float pc = g_p[id.xy];
    float qf[4];
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 n = c + kDir[k];
        bool inw = InWindow(n, lo);
        float4 Gn = inw ? g_geomIn.Load(int3(TexelOf(n), 0)) : float4(0, 0, 0, 0);
        bool open;
        float q = FacePair(G, Gn, inw, k, open);
        if (open)
        {
            float pn = PAt(n, lo);
            // gradient across the face, positive towards +axis: (p_hi - p_lo) / dx
            q -= (k & 1) ? (pn - pc) / r0.x : (pc - pn) / r0.x;
        }
        qf[k] = q;
    }
    float H = G.x;
    float Heff = max(H, r0.z);
    float2 u = float2(0.5 * (qf[0] + qf[1]), 0.5 * (qf[2] + qf[3])) / Heff;
    float2 ubar = G.zw;
    float potential2 = dot(u, u);

    // bank friction: fewer fluid cells around = nearer a bank
    float fluid = 0.0;
    [loop]
    for (int j = -2; j <= 2; ++j)
    {
        [loop]
        for (int i = -2; i <= 2; ++i)
        {
            int2 n = c + int2(i, j);
            fluid += InWindow(n, lo) ? (g_geomIn.Load(int3(TexelOf(n), 0)).x > 0.0 ? 1.0 : 0.0) : 1.0;
        }
    }
    float bank = lerp(1.0, smoothstep(0.30, 0.75, fluid / 25.0), r2.w);
    u *= bank * smoothstep(0.03, 0.15, H);

    // wake: dead water behind obstacles, along the authored flow
    float sp0 = length(ubar);
    float wake = 0.0;
    if (sp0 > 1e-3 && r3.x > 0.0)
    {
        float2 dir = ubar / sp0;
        [loop]
        for (int m = 1; m <= 8; ++m)
        {
            int2 n = c - int2(round(dir.x * m), round(dir.y * m));
            if (InWindow(n, lo) && g_geomIn.Load(int3(TexelOf(n), 0)).y == KIND_OBSTACLE)
            {
                wake = max(wake, exp(-0.25 * m));
            }
        }
    }
    u *= 1.0 - r3.x * wake;
    float sp = length(u);
    u = sp > r3.y ? u * (r3.y / sp) : u;
    sp = min(sp, r3.y);

    float Fr = sp / sqrt(r0.y * Heff);
    // Bernoulli: the free surface dips where the potential flow speeds up and bulges where it stalls
    float bern = (dot(ubar, ubar) - potential2) / (2.0 * r0.y) * r2.z;
    bern = clamp(bern, -0.7 * H, 0.35);
    g_flow[id.xy] = float4(u, bern, Fr);
}
