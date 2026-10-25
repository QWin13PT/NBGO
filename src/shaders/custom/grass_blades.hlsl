// GAME_BUILD: 1.0.15.4
// Procedural grass anchored to Fox's grass (ADR-0065; G0 offline prototype, tests/emu/run_grass_place_emu.bat).
// Fox's grass copies become plants of real species (amendment 2, analysis/africa_grass_species.md): each copy is one
// species, picked from the ground field (water depth, wetness, harsh ground, tracks) and a slow per-species stand noise.
// A species is a row of the species table: its tufts, leaves (count, length, width, droop, how far they arch out, grass
// blade or broad leaf), flowering stems (count, height, droop) and heads or leaves along them (racemes / rays / pinnae:
// count, length, spread, droop, where on the stem) and colours. Amendment 4: a clump may also get an understory companion
// (broadleaf forbs, ferns, low shrubs) in its own share of the element budget. Every random
// choice is a hash of the copy's root (Fox uploads it bit-identical every frame) and the element index: no flicker.
//
// One pass per frame: cs_compact walks every Fox grass draw's copies (the range table), keeps those within the cutoff
// whose rules keep them, picks their species and works out their rules once; one indirect draw (vs_blade_list) builds
// every element from SV_VertexID: element e of a clump is a leaf, a stem or one ray of a stem's head; each is a strip of
// S segments (2 triangles each, 1 at the tip).
// The PS writes Fox's three G-buffer targets with true values: albedo (species colour, dried by the ground, shaded at
// the root, bleached at the tip), a normal rounded across the element and bent towards up (lit as a canopy, as Fox's card
// VS leans its normal), Fox's roughness / specular / material class, and real translucency.
//
// Bindings: Fox's own at its last grass draw (VS b2 cVSScene; PS b0, b4 cPSMaterial), plus ours: b11 cBlades,
// b13 cGrassPlace, t6 / s1 the ground field, t7 the near list, t8 the range table, t9 the species table.

cbuffer cVSScene : register(b2)
{
    float4 m_projectionView[4];
    float4 m_projection[4];
    float4 m_view[4];
    float4 m_shadowProjection[4];
    float4 m_shadowProjection2[4];
    float4 m_eyepos;
    float4 m_projectionParam;
    float4 m_viewportSize;
    float4 m_exposure;
    float4 m_fogParam[3];
    float4 m_fogColor;
    float4 m_cameraCenterOffset;
    float4 m_shadowMapResolutions;
};

cbuffer cBlades : register(b11)
{
    float4 bl0;   // x elements per clump (budget), y segments per element, z of those: the understory companion's share
                  // (amendment 4), w -
    float4 bl1;   // x -, y the element count starts falling (m), z no plants beyond (m: Fox's cards there), w narrowest
                  // element (pixels)
    float4 bl2;   // x species in the table, y debug: 1 = every element in its species' flat colour, z test: wetness
                  // taken off the land for the species pick (shows the dry-ground species where the frame has none), w -
    float4 bl3;   // x translucency at a leaf tip, yz -, w normal bent towards up (0..1)
};

#include "grass_place.hlsli"

// One species (analysis/africa_grass_species.md has the plants and sources).
struct Species
{
    float4 s0;    // x leaves, y leaf length min (m), z leaf length max (m), w leaf width (m)
    float4 s1;    // x leaf droop, y leaf lean outwards (rad), z stems, w stem height min (m)
    float4 s2;    // x stem height max (m), y stem width (m), z rays per head, w ray length (m)
    float4 s3;    // x ray droop (< 0: stiff, straight on), y ray width (m), z ray spread from the stem (rad), w tufts per copy
    float4 s4;    // x tuft base radius (m), y stand radius (m: where a copy's tufts sit), z size spread (+-),
                  // w share of leaves spread over the whole stand as short undergrowth (the grass between the tufts)
    float4 s5;    // rgb leaf colour, w share of leaves borne along the stems (reeds) instead of from the base
    float4 s6;    // rgb dry colour, w how strongly it dries
    float4 s7;    // rgb stem colour, w -
    float4 s8;    // rgb head colour, w head translucency
    float4 s9;    // pick: x wetness it likes, y width of that liking, z shallowest water (m), w deepest water (m; 0 = never)
    float4 s10;   // pick: x tolerance of harsh ground, y liking of tracks / disturbed ground, z weight, w stand size (m)
    float4 s11;   // shape: x leaf broadness (0 grass blade .. 1 broad leaf on a stalk), y the same for rays, z rays along the
                  // top part of the stem (0: just the head; > 0.3 also two-ranked: ginger leaves, fern pinnae), w stem droop
                  // (0 = Fox's grass default; fern fronds arch)
    float4 s12;   // understory: x 1 = an understory plant (broadleaf: forbs, ferns, low shrubs), y for a main species: the
                  // share of its clumps that get an understory companion, zw -
};
StructuredBuffer<Species> t_species : register(t9);

struct BladeOut
{
    float4 pos : SV_Position;
    float4 info : COLOR0;      // x dryness, y height up the element (0 base, 1 tip), z 1 = head (no root shade), w translucency
    float3 normal : TEXCOORD0; // view space
    float3 viewPos : TEXCOORD1;
    nointerpolation float3 colour : TEXCOORD2;
};

// Fox's wind of the draw a copy came from (its cVSMaterial rows).
struct Wind
{
    float4 w2, w3, w4;   // [2] direction + base sway, [3] (phase, amount, ..), [4] constant push
};

float H(uint2 key, uint e, uint n)
{
    return GpHash01(key ^ uint2(e * 0x9e3779b9u + n * 0x7feb352du, e * 0x85ebca6bu + n * 0xc2b2ae35u + 1u));
}

BladeOut Culled()
{
    BladeOut o;
    o.pos = float4(2.0, 2.0, 0.5, 1.0);   // every vertex off screen: the triangles are clipped
    o.info = 0.0;
    o.normal = float3(0.0, 0.0, -1.0);
    o.viewPos = 0.0;
    o.colour = 0.0;
    return o;
}

// A point of a strip: from base along dir, bending down with droop (gravity), t = 0..1.
float3 StripPoint(float3 base, float3 dir, float3 up, float len, float droop, float t)
{
    float d = max(droop, 0.0);
    float3 horiz = dir - up * dot(dir, up);
    return base + len * (dir * t * (1.0 - 0.25 * d * t) + horiz * 0.3 * d * t * t - up * 0.55 * d * t * t);
}

float3 StripTangent(float3 base, float3 dir, float3 up, float len, float droop, float t)
{
    return normalize(StripPoint(base, dir, up, len, droop, min(t + 0.02, 1.0)) -
        StripPoint(base, dir, up, len, droop, max(t - 0.02, 0.0)));
}

// The ground-plane directions of a copy and a point in a disc of radius r on it.
float3 OnDisc(float3 gx, float3 gz, float r, float u, float v)
{
    float a = 6.2831853 * v;
    return (gx * cos(a) + gz * sin(a)) * r * sqrt(u);
}

// A direction tilted from `up` by angle `tilt` towards azimuth `az` in the copy's ground plane.
float3 Tilt(float3 up, float3 gx, float3 gz, float tilt, float az)
{
    return normalize(up * cos(tilt) + (gx * cos(az) + gz * sin(az)) * sin(tilt));
}

float StemDroop(Species sp)
{
    return sp.s11.w > 0.0 ? sp.s11.w : 0.06;
}

// A stem of the clump: base, direction, length (the same numbers wherever they are needed: for the stem and its rays).
void Stem(uint2 key, uint c, Species sp, float3 o, float3 up, float3 gx, float3 gz, float size, out float3 base,
    out float3 dir, out float len)
{
    uint tufts = max((uint)sp.s3.w, 1u);
    uint tu = c % tufts;
    float3 centre = o + (tu == 0u ? 0.0 : OnDisc(gx, gz, sp.s4.y, H(key, 900u + tu, 1u), H(key, 900u + tu, 2u)));
    base = centre + OnDisc(gx, gz, sp.s4.x * 0.6, H(key, 500u + c, 1u), H(key, 500u + c, 2u));
    dir = Tilt(up, gx, gz, 0.05 + 0.18 * H(key, 500u + c, 3u), 6.2831853 * H(key, 500u + c, 4u));
    len = lerp(sp.s1.w, sp.s2.x, H(key, 500u + c, 5u)) * size;
}

// One vertex of element e of the clump round copy i, species sp (k = the copy's size factor from the rules). vid counts
// from this species' first element; budget = its share of the clump's elements; salt gives a companion species its own
// random numbers.
BladeOut Element(float4 row0, float4 row1, float4 row2, float4 inst, Wind wind, Species sp, uint spIndex, float k, float dryness,
    uint vid, uint budget, uint salt)
{
    float3 o = float3(row0.w, row1.w, row2.w);
    float dist = distance(o, m_eyepos.xyz);
    uint segs = (uint)bl0.y;
    uint perEl = 6u * (segs - 1u) + 3u;
    uint e = vid / perEl;
    uint l = vid - e * perEl;
    uint2 key = uint2(asuint(o.x), asuint(o.z)) ^ uint2(salt, salt * 0x27d4eb2du);

    BladeOut ou = Culled();
    uint nLeaf = (uint)sp.s0.x, nStem = (uint)sp.s1.z, nRay = (uint)sp.s2.z;
    uint total = nLeaf + nStem + nStem * nRay;
    float lod = saturate((dist - bl1.y) / max(bl1.z - bl1.y, 1e-3));
    float keepShare = lerp(1.0, 0.35, lod);   // fewer leaves with distance, each wider so the tuft covers the same
    bool isLeaf = e < nLeaf;
    if (k <= 0.0 || dist > bl1.z || e >= total || e >= budget || H(key, e, 50u) >= inst.y ||
        (isLeaf && H(key, e, 51u) >= keepShare))
    {
        return ou;
    }

    // the copy's frame: its up axis (tilted with the slope) and scale; ground directions in its plane
    float3 cx = float3(row0.x, row1.x, row2.x);
    float3 cy = float3(row0.y, row1.y, row2.y);
    float3 cz = float3(row0.z, row1.z, row2.z);
    float sc = length(cy);
    float3 up = cy / sc;
    float3 gx = normalize(cx);
    float3 gz = normalize(cz);
    float size = k * clamp(sc, 0.7, 1.2) * lerp(1.0 - sp.s4.z, 1.0 + sp.s4.z, H(key, 0u, 77u));

    float3 base = o, dir = up;
    float len = 0.0, width = 0.0, droop = 0.0;
    float3 colour = 0.0;
    float trans = bl3.x;
    float head = 0.0;
    float tipT = 0.0;   // where on the element the wind weight starts (0 = the ground)
    float broad = 0.0;  // 0 grass blade, 1 broad leaf on a stalk
    float swayLen = 0.0;
    float3 dryC = sp.s6.rgb;
    float dryK = dryness * sp.s6.w;
    if (isLeaf)
    {
        // leaves rise from a tuft's crown and arch outwards
        uint tufts = max((uint)sp.s3.w, 1u);
        uint tu = (uint)(H(key, e, 1u) * tufts) % tufts;
        float3 centre = o + (tu == 0u ? 0.0 : OnDisc(gx, gz, sp.s4.y, H(key, 900u + tu, 1u), H(key, 900u + tu, 2u)));
        float u = H(key, e, 2u), v = H(key, e, 3u);
        bool under = H(key, e, 12u) < sp.s4.w;   // undergrowth: anywhere in the stand, shorter, scattered directions
        base = under ? o + OnDisc(gx, gz, sp.s4.y * 1.15, u, v) : centre + OnDisc(gx, gz, sp.s4.x, u, v);
        float az = 6.2831853 * v + (H(key, e, 4u) - 0.5) * 0.8;   // outwards from the crown, a little scattered
        float lean = sp.s1.y * (0.35 + 0.9 * H(key, e, 5u));
        dir = Tilt(up, gx, gz, lean, az);
        if (nStem > 0u && H(key, e, 13u) < sp.s5.w)
        {
            // borne on a stem (reeds): from a point up the cane, angled out from it
            float3 sBase, sDir;
            float sLen;
            Stem(key, e % nStem, sp, o, up, gx, gz, size, sBase, sDir, sLen);
            float at = 0.12 + 0.75 * H(key, e, 14u);
            base = StripPoint(sBase, sDir, up, sLen, StemDroop(sp), at);
            dir = Tilt(sDir, gx, gz, 0.5 + 0.6 * H(key, e, 15u), 6.2831853 * H(key, e, 16u));
        }
        float hl = H(key, e, 6u);
        len = lerp(sp.s0.y, sp.s0.z, hl) * size * (under ? 0.6 : 1.0);
        width = sp.s0.w * (0.7 + 0.6 * H(key, e, 7u)) / keepShare;
        droop = sp.s1.x * (0.5 + 0.8 * hl);
        colour = lerp(sp.s5.rgb, dryC, dryK) * (0.85 + 0.3 * H(key, e, 8u));
        swayLen = len;
        broad = sp.s11.x;
    }
    else if (e < nLeaf + nStem)
    {
        uint c = e - nLeaf;
        Stem(key, c, sp, o, up, gx, gz, size, base, dir, len);
        width = sp.s2.y;
        droop = StemDroop(sp);
        colour = lerp(sp.s7.rgb, dryC, dryK * 0.6) * (0.9 + 0.2 * H(key, e, 8u));
        trans = bl3.x * 0.5;
        swayLen = len;
    }
    else
    {
        // a ray of a stem's head: from the top of the stem, spread round it, drooping (racemes, panicles, umbrellas)
        uint ri = e - nLeaf - nStem;
        uint c = ri / max(nRay, 1u);
        uint r = ri - c * max(nRay, 1u);
        float3 sBase, sDir;
        float sLen;
        Stem(key, c, sp, o, up, gx, gz, size, sBase, sDir, sLen);
        float span = sp.s11.z > 0.0 ? sp.s11.z : 0.15;
        float at = 1.0 - span * r / max((float)nRay - 1.0, 1.0);
        base = StripPoint(sBase, sDir, up, sLen, StemDroop(sp), at);
        float3 tan = StripTangent(sBase, sDir, up, sLen, StemDroop(sp), at);
        // a head: rays all round the stem; leaves / pinnae along it: two-ranked (alternate sides in one plane per stem)
        float az = span > 0.3 ? 3.1415927 * (r & 1u) + 6.2831853 * H(key, 500u + c, 6u) + 0.3 * (H(key, e, 2u) - 0.5)
                              : 6.2831853 * (r + 0.6 * H(key, e, 2u)) / max((float)nRay, 1.0);
        float3 a = normalize(cross(tan, abs(tan.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
        float3 b = cross(tan, a);
        float spread = sp.s3.z * (0.75 + 0.5 * H(key, e, 3u));
        dir = normalize(tan * cos(spread) + (a * cos(az) + b * sin(az)) * sin(spread));
        len = sp.s2.w * (0.7 + 0.6 * H(key, e, 4u)) * sqrt(size);
        width = sp.s3.y;
        droop = sp.s3.x * (0.7 + 0.6 * H(key, e, 5u));
        colour = lerp(sp.s8.rgb, dryC, dryK * 0.3) * (0.9 + 0.2 * H(key, e, 8u));
        trans = sp.s8.w;
        head = span > 0.3 ? 0.0 : 1.0;   // leaves along a stem keep the root shade off but are not a flower head
        tipT = 1.0;
        swayLen = sLen;
        broad = sp.s11.y;
    }

    // which vertex: segment quads (two triangles) then the tip triangle
    uint seg;
    float edge;
    if (l < 6u * (segs - 1u))
    {
        uint q = l / 6u, cc = l - q * 6u;
        seg = q + ((cc == 2u || cc == 3u || cc == 5u) ? 1u : 0u);
        edge = (cc == 1u || cc == 4u || cc == 5u) ? 1.0 : -1.0;
    }
    else
    {
        uint cc = l - 6u * (segs - 1u);
        seg = cc == 2u ? segs : segs - 1u;
        edge = cc == 0u ? -1.0 : (cc == 1u ? 1.0 : 0.0);
    }
    float t = seg / (float)segs;
    float3 p = StripPoint(base, dir, up, len, droop, t);
    float3 tan = StripTangent(base, dir, up, len, droop, t);
    float3 side = normalize(cross(tan, abs(dot(tan, up)) < 0.95 ? up : gx));
    // far away a thin leaf covers less than a pixel: widen with distance (beyond 12 m) so a tuft keeps its body on screen
    float pixel = 2.0 / (m_projection[1].y * m_viewportSize.y);
    float taper = head > 0.5 ? (1.0 - 0.6 * t) : pow(max(1.0 - 0.85 * t, 0.0), 0.8);
    // a broad leaf: a narrow stalk, widest in the middle, a pointed tip
    float leafShape = t < 0.12 ? 0.25 : pow(max(sin(3.1415927 * saturate((t - 0.08) / 0.92)), 0.0), 0.7);
    taper = lerp(taper, leafShape, broad);
    width *= pow(max(1.0, dist / 12.0), 0.6);
    float w = max(width, bl1.w * pixel * distance(p, m_eyepos.xyz)) * taper;
    p += side * edge * 0.5 * w;

    // Fox's wind (its card VS's formula); tall things sway more; heads ride on their stem's top
    float3 wd = wind.w2.xyz;
    float wl = sqrt(dot(wd, wd));
    wd = wl == 0.0 ? wd : wd / wl;
    float s = sin(inst.x + 0.6 * H(key, e / 4u, 9u) + wind.w3.x);
    float sway = inst.y * wind.w3.y * s + wind.w2.w;
    float reach = sqrt(max(swayLen, 0.05) / 0.6);
    float weight = pow(max(t, tipT), 1.5) * reach + head * 0.3 * t;
    p += (wd * sway + wind.w4.xyz * wind.w3.y) * weight;

    // normal: the element's face, rounded across its width, bent towards the copy's up (the canopy)
    float3 face = normalize(cross(side, tan));
    face = dot(face, up) < 0.0 ? -face : face;
    float3 n = normalize(face + side * edge * 0.55);
    n = normalize(lerp(n, up, bl3.w));

    float3 rel = p - m_eyepos.xyz;
    float4 vv = float4(dot(rel, m_view[0].xyz), dot(rel, m_view[1].xyz), dot(rel, m_view[2].xyz), 1.0);
    ou.pos = float4(dot(vv, m_projection[0]), dot(vv, m_projection[1]), dot(vv, m_projection[2]), dot(vv, m_projection[3]));
    ou.normal = float3(dot(n, m_view[0].xyz), dot(n, m_view[1].xyz), dot(n, m_view[2].xyz));
    ou.viewPos = vv.xyz;
    ou.info = float4(dryK, t, head, trans * (0.35 + 0.65 * t));
    ou.colour = colour;
    if (bl2.y > 0.5)
    {
        static const float3 kDebug[12] = { float3(1, 0.2, 0.1), float3(1, 0.8, 0.1), float3(0.2, 0.9, 0.2), float3(1, 1, 1),
            float3(0.2, 0.4, 1), float3(0.1, 0.9, 0.9), float3(0.8, 0.2, 0.9), float3(1, 0.5, 0), float3(1, 0.4, 0.7),
            float3(0.45, 0.25, 0.1), float3(0.5, 0.5, 0.5), float3(0, 0, 0) };
        ou.colour = kDebug[min(spIndex, 11u)];
        ou.info.xy = float2(0.0, 1.0);
    }
    return ou;
}

// The near list: the copies within the cutoff that the rules keep, with their rules, species and Fox draw.
struct BladeCopy
{
    float4 row0, row1, row2, inst;
    float4 rule;   // x size factor, y dryness, z moisture, w packed: bits 0-9 range (Fox draw), 10-13 species, 14-17 the
                   // understory companion, 18 has a companion
};
struct BladeRange
{
    uint4 at;      // x first byte in Fox's instance buffer, y copies, z first copy in the whole pass, w -
    float4 mesh;   // (unused since the species table: Fox's mesh colour and card height)
    float4 wind2, wind3, wind4;
};
StructuredBuffer<BladeCopy> t_nearList : register(t7);
StructuredBuffer<BladeRange> t_ranges : register(t8);

BladeOut vs_blade_list(uint vid : SV_VertexID, uint id : SV_InstanceID)
{
    BladeCopy c = t_nearList[id];
    uint packed = (uint)c.rule.w;
    BladeRange r = t_ranges[packed & 1023u];
    Wind wind;
    wind.w2 = r.wind2;
    wind.w3 = r.wind3;
    wind.w4 = r.wind4;
    uint perEl = 6u * ((uint)bl0.y - 1u) + 3u;
    uint underBudget = (uint)bl0.z;
    uint mainBudget = (uint)bl0.x - underBudget;
    uint mainSp = (packed >> 10u) & 15u, underSp = (packed >> 14u) & 15u;
    if (vid < mainBudget * perEl)
    {
        return Element(c.row0, c.row1, c.row2, c.inst, wind, t_species[mainSp], mainSp, c.rule.x, c.rule.y, vid, mainBudget, 0u);
    }
    if (((packed >> 18u) & 1u) == 0u)
    {
        return Culled();
    }
    // the understory companion: its own random numbers, a little smaller where the main plant is small
    return Element(c.row0, c.row1, c.row2, c.inst, wind, t_species[underSp], underSp, sqrt(c.rule.x), c.rule.y,
        vid - mainBudget * perEl, underBudget, 0x6b43a9b5u);
}

// Which species a copy becomes: each scores how it likes this ground (water depth, wetness, harsh ground, tracks) times
// a slow noise of its own (stands, not a mix), with a little per-copy chance; the best wins.
// understory = true: only among the understory plants (the companion), else only among the main ones.
uint PickSpecies(float3 o, float4 f, uint2 key, bool understory)
{
    uint n = (uint)bl2.x;
    float depth = f.a;   // 1 = 1 m under water
    float best = -1.0;
    uint pick = 0;
    for (uint i = 0; i < n; ++i)
    {
        Species sp = t_species[i];
        if ((sp.s12.x > 0.5) != understory)
        {
            continue;
        }
        float score;
        if (depth > 0.02)
        {
            score = (sp.s9.w > 0.0 && depth >= sp.s9.z && depth <= sp.s9.w) ? 1.0 : 0.0;
        }
        else
        {
            float d = (saturate(f.r - bl2.z) - sp.s9.x) / max(sp.s9.y, 1e-3);
            score = exp(-d * d);
            score *= lerp(1.0, sp.s10.x, f.g);                     // harsh ground
            score *= lerp(1.0, sp.s10.y, saturate(f.b * 2.0));     // tracks
        }
        float stand = GpValueNoise(o.xz / sp.s10.w + float2(37.1, 11.7) * i);
        score *= sp.s10.z * (0.25 + stand * stand * 1.5) * (0.85 + 0.3 * GpHash01(key ^ (0x2545f491u * (i + 1u))));
        if (score > best)
        {
            best = score;
            pick = i;
        }
    }
    return pick;
}

cbuffer cList : register(b0)
{
    uint4 c_list;   // x ranges, y copies in the whole pass, z the near list's capacity (0 = unlimited: the emulator)
};
ByteAddressBuffer t_foxCopies : register(t0);
RWStructuredBuffer<BladeCopy> u_nearList : register(u0);
RWByteAddressBuffer u_args : register(u1);   // the indirect draw: (vertices per clump, copies, 0, 0)

[numthreads(64, 1, 1)]
void cs_compact(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= c_list.y)
    {
        return;
    }
    uint ri = 0;
    for (uint k = 1; k < c_list.x; ++k)
    {
        ri = t_ranges[k].at.z <= id.x ? k : ri;   // the last range starting at or before this copy
    }
    BladeRange r = t_ranges[ri];
    uint at = r.at.x + (id.x - r.at.z) * 64u;
    BladeCopy c;
    c.row0 = asfloat(t_foxCopies.Load4(at));
    c.row1 = asfloat(t_foxCopies.Load4(at + 16u));
    c.row2 = asfloat(t_foxCopies.Load4(at + 32u));
    c.inst = asfloat(t_foxCopies.Load4(at + 48u));
    float3 o = float3(c.row0.w, c.row1.w, c.row2.w);
    if (distance(o, m_eyepos.xyz) > bl1.z)
    {
        return;
    }
    float dryness = 0.0, moisture = 0.6;
    float sizeK = gp0.x > 0.5 ? GpCopyScale(o, dryness, moisture) : 1.0;
    if (sizeK <= 0.0)
    {
        return;
    }
    uint2 key = uint2(asuint(o.x), asuint(o.z));
    float4 f = GpField(o.xz);
    uint species = PickSpecies(o, f, key, false);
    uint under = PickSpecies(o, f, key ^ 0x5bd1e995u, true);
    bool hasUnder = f.a <= 0.02 && GpHash01(key ^ 0x1b873593u) < t_species[species].s12.y;
    c.rule = float4(sizeK, dryness, moisture, (float)(ri + (species << 10u) + (under << 14u) + (hasUnder ? (1u << 18u) : 0u)));
    uint slot;
    u_args.InterlockedAdd(4, 1u, slot);
    if (c_list.z != 0u && slot >= c_list.z)
    {
        u_args.InterlockedAdd(4, 0xffffffffu, slot);   // full: take the count back, so the draw never reads past the list
        return;
    }
    u_nearList[slot] = c;
}

cbuffer cPSMaterial : register(b4)
{
    float4 m_psMaterials[8];   // Fox's: [0].x material index (x 255), [1].xy specular / roughness
};

struct PsOut
{
    float4 c0 : SV_Target0;
    float4 c1 : SV_Target1;
    float4 c2 : SV_Target2;
};

PsOut ps_blade(BladeOut i)
{
    float3 n = normalize(i.normal);
    n = dot(n, i.viewPos) > 0.0 ? -n : n;   // two-sided: the side the camera sees
    float3 rgb = i.colour;
    float up = i.info.y;
    if (i.info.z < 0.5)
    {
        // leaves and stems: shade inside the tuft near the root, sun-bleached tips (more on dry plants)
        float lum = dot(rgb, float3(0.299, 0.587, 0.114));
        rgb = lerp(rgb, saturate(lum * float3(1.30, 1.12, 0.78) * 1.1), gp2.z * up * up * (0.3 + 0.7 * i.info.x));
        rgb *= lerp(1.0 - gp2.w, 1.0, smoothstep(0.0, 0.45, up));
    }
    PsOut o;
    o.c0 = float4(saturate(rgb), 1.0);
    o.c1 = float4(n.xy * 0.5 + 0.5, sqrt(n.z * 0.5 + 0.5), 0.0);
    o.c2 = float4(m_psMaterials[1].y, m_psMaterials[1].x, m_psMaterials[0].x / 255.0, i.info.w);
    return o;
}
