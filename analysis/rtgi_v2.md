# RTGI v2 (ADR-0042 RT stage): G0 scoring set + G2 screen probes, offline (2026-10-20)

Human 2026-10-19: "Can we focus on vastly improving/remaking our rtgi first or maybe rtao if makes sense?" After the first
truth comparison (below): "Yes: start RTGI v2 offline with G0 (scoring set: the shed plus two outdoor snapshots, the current
RTGI as the baseline) and G2 (screen probes). Show me the scores and before/after images before anything goes in game."

Nothing here runs in the game yet. Plan: G0 scoring set, G1 light memory v2 (our own multi-bounce light at the hits), G2 screen
probes (the gather), G3 contact rays (detail below a probe tile), then the in-game port behind NOW TESTING with RTGI v1
archived (never deleted).

## G0: the scoring set

| Frame | What | Sun |
|---|---|---|
| 20261019_230110 | shed interior (TV on a shelf), snapshot taken with RT GI + bounce live | none on screen |
| 20261018_215005 | Africa river canyon: cliffs, water, grass | 49 deg |
| 20261018_162810 | desert canyon with the Ridgeback | high |

- **Truth**: `tests/ref/ref_trace.cpp` (CPU path tracer, 3 bounces, 128 spp, two seeds; ~10 min per seed). The truth's own
  seeds agree on 99 % of pixels within 25 % after a 9 x 9 box, so the score below is the estimator's error, not the truth's
  noise. Its sun matches the drawn sunlight exactly (ratio 1.00 on both outdoor frames).
- **Quantity**: ambient irradiance per traced pixel (sky + bounce), Fox's light-buffer units, at the half-res grid.
- **Estimators**: in game now (the snapshot's ambient as our build showed it); the game (Fox, the paired _fox snapshot); and
  offline on the GPU (`tests/rt/rtgi_v2.cpp`): the baseline = the RTGI v1 gather (8 rays per traced pixel around the
  shading normal with the game's sample pattern, then 3 a-trous passes with rt_denoise_cs's weights) and G2, each fed two
  ways: **game light** (a hit on screen brings albedo x the game's diffuse light with Fox's own ambient, as rt_rad_cs gives the
  ray pass today; an off-screen hit brings a stand-in for the light memory: albedo x (sun with a shadow ray + sky), averaged)
  and **true light** (on-screen hits bring albedo x (direct + the truth's ambient); off-screen hits an ideal light memory: a
  3-bounce path, 16 samples), so a difference between the two is the light fed in, and a difference between baseline and G2
  under the same light is the gather alone.
- **Scores** (`tools/rtgi_score.py`): level (median ratio), placed (share within 25 % after 9 x 9 boxes), |log2| at 5 x 5,
  colour (r/g, b/g of the mean light), detail (correlation of the 5..31 px band of log luminance with the truth's), flicker
  (two runs with different seeds, 3 x 3 box: what changes from frame to frame without history).
- Tools: `tests/rt/rtgi_prep.py` (bundle -> GPU inputs), `tests/rt/rtgi_common.hlsli` (bindings, the shared ray rules),
  `tests/rt/rtgi_passes_cs.hlsl` (baseline + G2 passes + a where-do-rays-land diagnostic), `tests/rt/rtgi_v2.cpp`,
  `tests/rt/build_rtgi_v2.bat`, `tests/rt/run_rtgi_v2.bat <snapshot folder>`; the portable probe rules are in
  `src/shaders/custom/rtgi_probe.hlsli`. Images: `captures/results/rt/rtgi_<frame>_{lit,light}.jpg` (gitignored: game frames).

## Results (final G2 setting)

| Frame | Estimator | level | placed | \|log2\|5 | r/g | b/g | detail | flicker |
|---|---|---|---|---|---|---|---|---|
| shed | truth | 1.00 | - | - | 1.30 | 0.96 | - | - |
| | in game now | 0.94 | 45 % | 0.62 | 1.10 | 1.03 | 0.57 | - |
| | game (Fox) | 1.28 | 38 % | 0.77 | 1.01 | 1.14 | -0.51 | - |
| | baseline, game light | 0.84 | 45 % | 0.49 | 1.12 | 1.04 | 0.80 | 0.125 |
| | **G2, game light** | 0.97 | **72 %** | 0.37 | 1.11 | 1.06 | 0.89 | **0.089** |
| | baseline, true light | 0.95 | 79 % | 0.29 | 1.36 | 0.92 | 0.85 | 0.115 |
| | **G2, true light** | 1.07 | **95 %** | 0.21 | 1.32 | 0.95 | 0.87 | **0.080** |
| river canyon | truth | 1.00 | - | - | 0.74 | 1.48 | - | - |
| | in game now | 0.92 | 87 % | 0.19 | 0.77 | 1.58 | 0.20 | - |
| | game (Fox) | 1.11 | 68 % | 0.32 | 0.78 | 1.42 | 0.05 | - |
| | baseline, game light | 1.01 | 98 % | 0.07 | 0.73 | 1.49 | 0.95 | 0.018 |
| | **G2, game light** | 1.00 | 97 % | 0.08 | 0.74 | 1.48 | 0.93 | **0.011** |
| | baseline, true light | 1.02 | 99 % | 0.06 | 0.74 | 1.48 | 0.95 | 0.018 |
| | **G2, true light** | 1.01 | 98 % | 0.08 | 0.75 | 1.47 | 0.94 | **0.010** |
| desert | truth | 1.00 | - | - | 0.79 | 1.50 | - | - |
| | in game now | 0.98 | 97 % | 0.09 | 0.79 | 1.49 | 0.14 | - |
| | game (Fox) | 0.92 | 73 % | 0.23 | 0.81 | 1.47 | 0.08 | - |
| | baseline, game light | 1.00 | 99 % | 0.04 | 0.78 | 1.51 | 0.97 | 0.011 |
| | **G2, game light** | 0.99 | 98 % | 0.06 | 0.78 | 1.51 | 0.97 | **0.006** |
| | baseline, true light | 1.00 | 99 % | 0.04 | 0.79 | 1.50 | 0.97 | 0.011 |
| | **G2, true light** | 1.00 | 98 % | 0.05 | 0.79 | 1.50 | 0.97 | **0.006** |

Cost (offline, RTX 4060 Laptop, 1280 x 720 traced grid = the game's half res; gather only, an off-screen hit costing no ray as
the game's memory read): baseline 8.0-9.5 ms (7.37 M rays), G2 2.7-4.1 ms (3.7-4.2 M rays). In game today the whole ray pass
(sky + bounce + sun + lamps + R1 + memory writes) is 15-22 ms.

## What the numbers say

1. **Indoors the light fed to the rays is the biggest error (G1).** In the shed 78 % of the rays land on surfaces the frame
   does not show, and today's hit light is albedo x Fox's ambient, which indoors is a flat bluish 0.49 (three times the true
   0.16). With that light both gathers stay grey (r/g 1.11-1.12 vs the truth's 1.30) whatever the gather; fed the true light
   both get the warm wood bounce (1.32-1.36). The colour bleeding that reads as ray tracing comes from G1, not G2.
2. **G2 is the better gather.** Same light, G2 vs the RTGI v1 gather: indoors 72 vs 45 % placed (game light), 95 vs 79 %
   (true light), less flicker everywhere (0.089 vs 0.125 indoors, 0.006-0.011 vs 0.011-0.018 outdoors), about half the rays,
   2-3x cheaper. Outdoors both are already within a few % of the truth.
3. **G2 is soft below its tile.** Its probes sit every 8 traced pixels (16 on screen); the crisp shading where the shelf meets
   the wall, the corner and the TV's foot is smoothed away (visible in the images; the 5..31 px detail band still scores
   0.87-0.97, the 1..5 px band is what is missing). That band is G3's job (short contact rays per pixel).
4. **The in-game chain loses detail outdoors**: in game now scores detail 0.14-0.20 against the offline baseline's 0.95-0.97 on
   the same frames (half-res apply, the extra blur, the 2-frame-old position match, the hole fill; and our sky model where the
   truth uses Fox's sky map). A G2 port replaces that chain.

## G2 design as settled by the scores

- One base probe per 8 x 8 traced pixels at the valid pixel nearest the tile centre, **no per-frame jitter** (jitter is for
  history, which we do not keep: it tripled outdoor flicker, 0.048 -> 0.010).
- **256 rays per base probe** (8 x 8 cosine strata x 4), gathered around the **shading normal** and mirrored above the
  geometric one: probes along the geometric normal looked sideways out of grass cards (the game lights grass with up-facing
  normals) and came out 15 % dark on the canyon's grass and riverbank.
- Neighbour probes on the same surface share (radius 2 tiles, plane + facing weights).
- Pixel weights: same plane (geometric normals, tolerance 2 cm + 1 % of distance), facing (shading normals, soft cos^2: diffuse
  light changes slowly with the normal), near on screen (sigma 0.75 tile).
- Adaptive probes (64 rays) for 4 x 4 sub-tiles the base probes do not cover: 0.6 % (shed) to 15 % (canyon grass) of
  sub-tiles; pixels left with no probe trace 8 rays of their own (0-121 pixels).
- Tried and rejected: 64 rays per probe (blotches at the probe spacing: flicker 0.25 indoors), sharing radius 1, the cos^8
  facing term (more adaptive probes, no better), 256-ray adaptive probes (no gain).
- Risk to check in game: probes fixed on the screen grid may make the light "swim" slightly while the camera moves.

## Bugs found on the way (offline only)

- The snapshot does not keep the sun pass's own output: the on-screen hit light lacked the sunlight (prep now takes direct
  light = combine input - our ambient).
- 1655 pixels of the canyon have a zero geometric normal from the depth (degenerate neighbours): NaN in G2 until the shading
  normal stands in.

## G1: light memory v2, offline (2026-10-20)

Human: "Build G1 offline next: the light memory with our own multi-bounce light at the hits, scored on the same three frames.
Show me scores and images before anything goes in game."

Design (`src/shaders/custom/rtgi_cache.hlsli`, portable; the offline passes in `tests/rt/rtgi_passes_cs.hlsl`):
- The v1 memory's cells (0.25 m up to 8 m from the camera, doubling with distance, one per facing axis; hashed, 1 M slots).
  A cell keeps albedo + direct light (sun, lamps) averaged over the visible pixels in it (fixed-point sums, resolved per
  frame), and our indirect light, double-buffered.
- Relight (once per frame per cell, 16 cosine rays): the sky where a ray escapes, else the cell it lands on (made there if
  missing: the triangle's albedo guess and its sun through one shadow ray), bringing albedo x (direct + indirect). Each
  relight adds a bounce; blend 1, 1/2, 1/3, then 1/4 per frame.
- A gather ray (G2's probes, or the baseline's) brings: on screen the pixel's albedo x (its direct light + its cell's
  indirect); off screen the cell's albedo x (direct + indirect); the sky where it escapes. The gather makes the cells it
  lands on, so the memory follows what the rays need.
- Offline, "frames standing still": K times (G2 gather, relight), then the scored gather. World space: turning the camera never
  smears it; a change of light takes a few frames.

Results (truth = 3-bounce reference, 2 seeds):

| Frame | Estimator | level | placed | \|log2\|5 | r/g | b/g | detail | flicker |
|---|---|---|---|---|---|---|---|---|
| shed | truth | 1.00 | - | - | 1.30 | 0.96 | - | - |
| | in game now | 0.94 | 45 % | 0.62 | 1.10 | 1.03 | 0.57 | - |
| | G2, game light | 0.97 | 72 % | 0.37 | 1.11 | 1.06 | 0.89 | 0.089 |
| | **G2, G1 after 4 frames** | 1.02 | **95 %** | 0.22 | **1.30** | **0.96** | 0.94 | - |
| | G2, G1 after 16 frames | 1.12 | 94 % | 0.24 | 1.38 | 0.93 | 0.95 | 0.093 |
| | G2, true light (ceiling) | 1.07 | 95 % | 0.21 | 1.32 | 0.95 | 0.87 | 0.080 |
| | baseline, G1 after 16 frames | 1.00 | 87 % | 0.28 | 1.43 | 0.90 | 0.91 | 0.130 |
| river canyon | truth | 1.00 | - | - | 0.74 | 1.48 | - | - |
| | G2, game light | 1.00 | 97 % | 0.08 | 0.74 | 1.48 | 0.93 | 0.011 |
| | **G2, G1 after 16 frames** | 1.02 | 97 % | 0.08 | 0.75 | 1.47 | 0.93 | 0.013 |
| desert | truth | 1.00 | - | - | 0.79 | 1.50 | - | - |
| | G2, game light | 0.99 | 98 % | 0.06 | 0.78 | 1.51 | 0.97 | 0.006 |
| | **G2, G1 after 16 frames** | 1.00 | 98 % | 0.06 | 0.79 | 1.50 | 0.97 | 0.008 |

- Indoors G1 delivers what the true light did: the shed's warm wood bounce (r/g 1.30 at 4 frames) from our own light, 95 %
  placed. Outdoors nothing moves (the sky dominates; G1 changes no frame for the worse).
- Cells: 20 k after 1 frame, 76 k after 4, 102 k after 16 (shed: 169 from the visible pixels, the rest made where rays
  landed); 114 k (river canyon), 51 k (desert). Final gather hits: 21-35 % on screen, 65-77 % from a cell, 0.3-1.9 % on a
  cell not made yet.
- Cost offline: relight 2.8-5.1 ms per frame at 16 rays for every cell (0.8-1.8 M rays); the G2 gather with cache reads ~4 ms.
  In game it needs a budget (fewer rays per cell, or a share of the cells per frame), which slows the first convergence.
- G1 after 16 frames is 12 % brighter and warmer than the 3-bounce truth. Checked with an 8-bounce truth of the shed
  (`ref_out_b8`, 1 seed, `tools/rtgi_score.py --truth ref_out_b8`): more bounces make the truth warmer, r/g 1.38 b/g 0.94 =
  exactly G2 + G1 at 16 frames (1.38 / 0.93), but only 4 % brighter. So G1's colour is right (the 3-bounce truth stopped the
  warmth short) and its light level too (the baseline fed by G1: level 1.00 against the 8-bounce truth); the remaining +11 %
  of G2 + G1 is G2's own bias (probes miss the darkening close to edges and corners: G2 alone with the true light was +6 %),
  G3's job.

## G3: contact rays + a direction term per probe, offline (2026-10-20)

Human: "Build G3 offline next: short contact rays per pixel plus a direction term per probe, scored on the same three frames.
Show me scores and images before anything goes in game."

**First, a correction to the scores above.** The "level" column was the median of the raw per-pixel ratio. Indoors the
128-sample truth is noisy and its per-pixel distribution skewed, which pulls a raw median low (the 8-rays-per-pixel gather
reads 0.45 that way against a mean of 0.90): the "+11 % bright" of G2 + G1 was that. `tools/rtgi_score.py` now takes the
median after 9 x 9 boxes on both (the truth's runs agree there): G2 + G1 at 16 frames is +1.7 % against the 8-bounce truth
(mean +1.9 %), the RTGI v1 gather fed the same light -10 %. The final table below uses the new measure.

Design (`src/shaders/custom/rtgi_probe.hlsli` G3 part; offline `ContactTrace`, `ContactFilter`, `ProbeInterp` g_mode):
- Each gather is split at a contact radius rc (scale x one probe tile's footprint at that distance, at least 5 cm). The
  probes keep their far light (rays beyond rc) and their open share V_p; each pixel traces 8 short rays out to rc (its own
  shading normal, mirrored above the geometric one), keeps the light of what they hit (G1's light) and its open share V_px,
  smoothed by two a-trous passes on its own surface. Pixel = probes' far light x V_px / V_p (within 0..2) + its own near light.
- Direction term: each probe keeps D (per channel) = mean(L d / cos) over its far rays, so its far light can be turned to a
  pixel's own shading normal.

What the scores said (shed, river canyon, desert; G1 light, 16 frames):
- Where it matters is near creases and contacts (pixels within 6 px of geometric normals 35 deg apart: 11 % of the shed,
  49-63 % of the outdoor frames' grass and rock). There G2 alone was the weak spot indoors (70 % placed vs the per-pixel
  gather's 80 %).
- Contact rays at 10 tiles: shed creases 70 -> 80 % (|log2| 0.45 -> 0.34), outdoor creases slightly better (0.077 -> 0.066,
  0.065 -> 0.052), open surfaces unchanged (G2 keeps its lead over the per-pixel gather there). 3 tiles helped less (75 %),
  30 tiles no more than 10.
- The direction term does not pay: as n . D it read the canyon and the desert 10-12 % dark (rays mirrored above a grass card's
  geometric normal fall below the up-facing shading normal the game gives grass); as a ratio per probe (exact at the probe's
  normal) the bias drops to 2-3 % but outdoor errors still double (open |log2| 0.03-0.05 -> 0.07), while indoors it gains less
  than the contact rays (creases 76 %) and its extra detail on the TV front correlates worse with the truth's (0.60 vs 0.69,
  1..7 px band). Kept in the code, off (g_mode bit 0).
- Visible result (shed crop, `captures/results/rt/rtgi_shed_crop_{light,lit}.jpg`): the contact rays bring back the TV's
  bottom edge and feet, the frame's edge and the wall's plank seams that the probes smoothed. (In game now also shows fine
  detail there: our full-res screen-space AO multiplies the game's ambient; the offline estimators have none.)
- Cost offline (timing hit model, gather only): contact rays 5.1-5.7 ms at 8 rays per traced pixel, 3.7 ms at 4 rays, same
  crease scores (4 rays: shed 81 %, canyon 97 %; flicker outdoors 0.019 vs 0.016). G2's probes ~4 ms. In game: 4 rays.

Final table (G2 + G1 at 16 frames + G3 contact rays, 8 rays, 10 tiles; the shed scored against the mean of its three truth runs,
3-bounce x 2 + 8-bounce x 1, so its colour target is 1.33 / 0.95; the 8-bounce run alone is 1.38 / 0.94):

| Frame | Estimator | level | placed | \|log2\|5 | r/g | b/g | crease \|log2\| | crease placed | flicker |
|---|---|---|---|---|---|---|---|---|---|
| shed | in game now | 0.92 | 44 % | 0.62 | 1.10 | 1.03 | 1.10 | 30 % | - |
| | game (Fox) | 1.31 | 40 % | 0.74 | 1.01 | 1.14 | 1.41 | 31 % | - |
| | RTGI v1 gather, game light | 0.79 | 43 % | 0.50 | 1.12 | 1.04 | 0.57 | 43 % | 0.125 |
| | G2, game light | 0.88 | 69 % | 0.36 | 1.11 | 1.06 | 0.61 | 50 % | 0.089 |
| | G2 + G1 | 1.05 | 95 % | 0.22 | 1.38 | 0.93 | 0.44 | 69 % | 0.096 |
| | **G2 + G1 + G3** | **1.05** | **96 %** | **0.20** | **1.38** | **0.93** | **0.33** | **80 %** | **0.093** |
| | G2, true light (ceiling) | 1.00 | 95 % | 0.19 | 1.32 | 0.95 | 0.40 | 72 % | 0.080 |
| river canyon | in game now | 0.94 | 87 % | 0.19 | 0.77 | 1.58 | 0.21 | 82 % | - |
| | RTGI v1 gather, game light | 1.01 | 98 % | 0.07 | 0.73 | 1.49 | 0.06 | 98 % | 0.018 |
| | **G2 + G1 + G3** | **1.00** | **98 %** | **0.07** | **0.75** | **1.47** | **0.07** | **98 %** | **0.016** |
| desert | in game now | 0.99 | 97 % | 0.09 | 0.79 | 1.49 | 0.11 | 95 % | - |
| | RTGI v1 gather, game light | 1.00 | 99 % | 0.04 | 0.78 | 1.51 | 0.04 | 99 % | 0.011 |
| | **G2 + G1 + G3** | **1.00** | **99 %** | **0.05** | **0.79** | **1.50** | **0.05** | **98 %** | **0.012** |

Truth colour: canyon 0.74 / 1.48, desert 0.79 / 1.50. The in-game rows are the build of their day (shed 10-19, outdoor
frames 10-18) and use our sky model where the truth uses Fox's sky map, so their colour outdoors differs by that too.

## In-game port (2026-10-20): built, checked offline with the game's own shaders, deployed for the in-game A/B

Human: "Port RTGI v2 into the game: G2 screen probes + G1 light memory (relight on a per-frame budget) + G3 contact rays (4 rays),
behind a NOW TESTING switch with RTGI v1 archived. Build it, don't deploy yet."

Where it sits (the D3D11 resolve, sky model, S3 / S6, takeover, R1, water rays and shadows are unchanged):
- `src/shaders/custom/rtgi_v2_cs.hlsl` (D3D12, 11 passes, `tools/build_plugin.bat` -> `dist/mgsvcs_shaders/rtgi2_<Pass>.cso`),
  run by `src/plugin/mgsvcs_rtgi2.h` in the ray pass's submission right after `rt_vis_cs` (whose sky rays are off while v2
  runs: `consts[3] = 0`; its shadows, R1 and the water rays stay). It writes the GI half of the ray output in v1's format (bent
  normal, sky visibility, bounce; sun visibility kept), so the D3D11 resolve turns it into the shade exactly as for v1; the
  denoiser then filters only the shadows (two passes).
- G1's inputs: `rt_rad_cs.hlsl` writes a second output at the combine (albedo + direct light = the diffuse light minus our
  ambient, from the ambient capture; halves) into a per-slot texture, shared and copied like the radiance; the relight's sky =
  the resolve's own sky light projected on order-2 SH (`rt_resolve_cs.hlsl` RTGI_SKY_SH, one group) and written into the
  positions' extra row by `rt_prep_cs.hlsl` (texels 8..16; texel 7 = the sun colour, exposure x cPSLight[1], used only for
  surfaces no pixel has shown).
- The light memory v2: 512 k cells (48 MB), the v1 memory's cell sizes, a cell unused for 1800 passes gives its slot to a new
  one (cells are never removed: the probe sequences stay whole); relight 4 rays per used cell every 2nd pass (cells unused for
  2 s are not relit); the albedo of a surface no pixel has shown = the frame's MEDIAN pixel albedo (a 64-bin histogram per
  channel: with the mean, the shed's white map made the bounce 13 % too bright and grey in the first in-game check).
- Hooks in `mgsvcs_rt.h` are marked "RTGI v2 hook" (include, init, radiance, prep, resolve, kick: stats read, two copies, sky
  rays off, the passes, the shadow-only denoiser); one guard in `rt_vis_cs.hlsl` for zero sky rays.
- Switches: `[lighting] rtgi2 = 1` (NOW TESTING, on), `rtgi2_probe_rays = 4` (x 64), `rtgi2_near = 1`, `rtgi2_near_rays = 4`,
  `rtgi2_near_radius = 10` (probe tiles), `rtgi2_cell_rays = 4`, `rtgi2_cell_every = 2`. Developer tools > NOW TESTING > "RT
  STAGE: RTGI v2"; ARCHIVED > "RTGI v1 gather (archived 2026-10-20)" runs v1 again; the safe-defaults button sets v1. Without
  the .cso files or on any failure in its init, v1 runs (log `RTGI v2 not available (...)`).

Check offline with the game's own shaders (`tests/rt/rtgi2_ingame_prep.py` lays a snapshot out as the game hands it over;
`tests/rt/rtgi2_ingame.cpp` runs the 11 passes in `rtgi2_dispatch`'s order with its constants for K frames standing still;
`tests/rt/rtgi2_ingame_score.py` applies the sky as the resolve does, visibility x the sky light at the bent direction, from the
same SH; Fox's sky there, as the truth):

| Frame | Estimator | level | placed | \|log2\|5 | r/g | b/g | crease placed | flicker |
|---|---|---|---|---|---|---|---|---|
| shed (truth 1.33 / 0.95) | in game now (v1) | 0.92 | 44 % | 0.62 | 1.10 | 1.03 | 30 % | - |
| | **in-game v2, 64 frames** | **1.01** | **96 %** | **0.18** | 1.41 | 0.91 | **82 %** | **0.076** |
| | in-game v2, 8 frames | 0.96 | 95 % | 0.20 | 1.34 | 0.93 | 77 % | 0.081 |
| river canyon (0.74 / 1.48) | in game now (v1) | 0.94 | 87 % | 0.19 | 0.77 | 1.58 | 82 % | - |
| | **in-game v2, 64 frames** | 1.02 | **98 %** | 0.08 | 0.79 | 1.41 | **98 %** | 0.017 |
| desert (0.79 / 1.50) | in game now (v1) | 0.99 | 97 % | 0.09 | 0.79 | 1.49 | 95 % | - |
| | **in-game v2, 64 frames** | 1.00 | **99 %** | 0.05 | 0.82 | 1.46 | **99 %** | 0.012 |

GPU (offline, RTX 4060 Laptop, half res 1280 x 720): all v2 passes 6.9-8.8 ms per frame (probes, contact rays, light memory
write / resolve / relight of 50-110 k cells), in place of v1's 8 sky rays per pixel + bounce + 3 a-trous passes. Outdoors the
bent-normal sky (the resolve's, kept as for v1) reads a little warm (r/g 0.79 vs 0.74); v1 reads too blue (b/g 1.58 vs 1.48).

Not checkable offline: the persistent world's instance (the snapshots have one frame's triangles), the per-slot timing of the
real frame loop (results 2 frames old, the resolve's position match: unchanged from v1), a moving camera (probes sit on the
screen grid: the light may "swim" a little; the memory is world space), night and lamps (the memory takes lamps from the visible
pixels' direct light).

## In-game test 1 (2026-10-20): "a geometry trail when I move the camera"

Human: v2 "looks better", but moving the camera leaves a trail of geometry, "like a screen-space effect". Two causes found,
both fixed in a build deployed 2026-10-20 (in-game test 2 pending):

1. **The hole fill dragged edge light along (shared with v1).** The ray result is 2+ frames old (v2's pass costs ~15-21 ms on
   the GPU in game vs v1's 7-11 ms, so it is older); the resolve reprojects it and keeps it where it belongs to the same point.
   A surface the old frame did not see (uncovered behind a pole, a TV, Snake) gets the 5 x 5 same-surface neighbours, else the
   fill pyramid's mean of the nearest rays, which does not care which surface they are on: behind an edge that is the edge's
   own light. New: `voxel_nf_blur_cs.hlsl` FILL_SURFACE, before the pyramid: the nearest pixels with a result on the same plane
   and facing (8 taps on each of 10 rings out to 64 half-res px, nearest ring first). `[lighting] rt_fill_surface` (NOW
   TESTING, on; safe defaults off). Offline check `tools/rtgi_fill_test.py` (one old frame emulated on a snapshot: the pixels
   warped into a moved camera, z-buffered; the uncovered pixels filled both ways, compared with the settled value):

   | Snapshot, camera moved 0.4 m sideways | uncovered | fill | median \|log2\| | p90 | off > 25 % | level |
   |---|---|---|---|---|---|---|
   | shed | 2.2 % | today's (pyramid) | 0.731 | 6.33 | 59 % | 2.12 |
   | | | **same surface** | **0.113** | 4.49 | **30 %** | **1.24** |
   | river canyon | 14.9 % | today's | 0.062 | 0.37 | 12 % | 1.01 |
   | | | **same surface** | **0.053** | 0.27 | **8 %** | 1.01 |
   | desert | 7.0 % | today's | 0.034 | 0.20 | 6 % | 0.99 |
   | | | **same surface** | **0.029** | 0.14 | **5 %** | 1.00 |

   (0.15 m + a 4 degree turn: shed 42 -> 15 % off by > 25 %, level 2.54 -> 1.46.) Image: `captures/results/rtgi_trail_fill_shed.png`
   (today's fill puts the TV's light on the wall beside its edge and a ghost line beside the antenna; the new one keeps the
   contact shadow). Left: a face nothing showed yet (the TV's side as it turns into view) still takes the pyramid. The strip a
   turn brings in at the screen edge has no data at all (shed: 0.55 log2 off either way); only a world-space lookup could fill
   it (the light memory is D3D12-only; a shared texture would be needed).

2. **The light memory filled up.** Log: 524,288 of 524,288 cells, "some pixels found no free cell". Relight rays made cells
   and counted as use, so every surface reachable from any relit cell stayed for 30 s. Now: relight rays never count as use, make
   cells only while the memory is under a quarter full, and unused cells give their slot back after 300 passes (~5 s, was 1800).
   With no cells from relight at all the shed came out 7 % dark (level 0.94; the bounce of the bounce off screen is lost); with
   the quarter-full limit the scores equal the deployed build (shed 1.01 / 96 % / flicker 0.076, outdoors unchanged) and the
   memory levels off: 400 frames on the canyon = 114,507 cells, no failures.

## 3D ground relief and the rays (2026-10-20)

Human: "when 3d geometry, it show some weird shadows, while it looks normal with pom" (screenshots 20261020151600 /
151610). The relief session's A/B (20261020160313 / 160315, photo mode, 12:47 clear): only Global illumination RAY TRACED
-> SCREEN-SPACE clears the blobs; contact shadows and AO off change nothing; shading normals are identical in both relief
modes and Fox's shadow map holds no ground. The blobs are as dark as full shade at noon, so the SUN is blocked there:
the ray-traced sun shadows (developer tools, off by default, not saved) trace from P + 0.5 cm along the geometric normal
with Fox's flat terrain as a caster; 3D GEOMETRY puts the visible ground up to 10 cm below that flat copy (and tilts the
depth-built geometric normal up to ~60 deg), so a sun ray from a dip hits the flat ground from below. PARALLAX keeps the
depth flat. The GI itself is not it: carved-snapshot test (`tests/rt/rt_lift_carve.py`: two octaves, -8..+8 cm, geometric
normals rebuilt from the carved points as rt_prep does; `rtgi2_ingame.exe` with MGSVCS_IG_POS / MGSVCS_IG_NRM /
MGSVCS_IG_LIFT, which traces no sun rays): RTGI v2 light in the dips 1.03x the flat ground's (1 % below half), 1.00x lifted.

Fix (deployed 2026-10-20 16:25 with the relief session's build; VERIFIED in game, human via the relief session: "It seems blobs gone" with 3D geometry + ray-traced sun shadows; the later lid-up-the-shading-normal version went out in the ~16:40 and evening deploys): `rt_lift_cs.hlsl` + `mgsvcs_rt_lift.h` ([lighting] rt_relief_lift, NOW TESTING, on; safe
defaults off), before every ray pass while the relief is live as geometry: one short ray up the shading normal (not tilted
by the relief), else the geometric one, up to relief_max x strength + 3 cm; when it crosses Fox's static ground lying across
it, the pixel's rays start 5 mm above it and its geometric normal becomes the ground's. Sun rays, R1 reflections and the GI
then see what the flat ground sees. To confirm in game: the blobs follow the "Ray-traced sun shadows" checkbox.

## In-game test 2 (2026-10-20 evening): flicker, dark scenes, the memory limit

Human: "ray tracing is heavy (performance pass later)", "when little to no light, there's a lot of issues and looks bad at
shadow" (Home captures 20261020_210912 fire + lamp, 211436 dark dusk), "sometimes the light flickers".

1. **Flicker = new random rays every frame.** Probe rays (jitter seeded by the pass number), contact rays (the noise pattern
   turns over 64 passes) and leaf decisions all changed every frame, with no history, so every frame showed new noise: small
   against bright light, large in the dark (few rays find the few lit spots). **Steady rays** (`[lighting] rtgi2_steady = 1`,
   NOW TESTING; `rtgi_v2_cs.hlsl` PatSeed, g_insert bit 1): the gathers use one fixed pattern, and the light memory, which still
   varies its relight rays to converge, blends over its last ~12 relights instead of ~4 (a lamp settles in ~0.4 s). Frame-to-frame
   flicker with the game's shaders (64 frames, last two compared): shed 0.076 -> **0.001**, canyon 0.017 -> **0.002**, desert
   0.012 -> **0.001**; light placed unchanged (96 / 99 / 100 %), shed level 1.02 -> 0.98.
2. **The memory limit counted stale cells.** The log showed 524,288 of 524,288 cells and "0 made by rays": stale cells keep
   their slot until a new key takes it, and the relight's quarter-full limit counted them, so once the memory had aged full the
   relight never made cells again (the bounce of the bounce off screen lost: shed 7 % dark). Now only cells used within the
   maximum age count (log: "live cells").
3. **Dark scenes: the rays' sky light was black at night.** Snapshot 211436 (no direct light at all): Fox's own ambient 0.288,
   after our ray-traced GI 0.013 (22x darker); the game's v2 shaders lit by Fox's sky map give 0.172 offline. Cause: S3 (the
   rays' sky light from our sky model, matched to Fox's sky map by a gain) - after sunset the model follows the sun below the
   horizon and is black, so the matched sky is ~0 whatever the gain (and `AtmoSkyMatched` returns 0 when the match is not valid),
   while Fox's sky map, which Fox's ambient is built from, holds the night sky. Fix `[lighting] rt_night_sky = 1` (NOW TESTING):
   `rt_resolve_cs.hlsl` SkyLight hands back to Fox's sky map by Fox's day factor (g_rtP3.x = g_atmo.day; cb 48 -> 64 bytes) and
   wherever the match is not valid. Everything that uses SkyLight follows: the shade, the holes' guess Rm, RTGI v2's light memory
   (its sky SH) and S6 without the rays. Built, compiles (1.1 s), UNVERIFIED-GPU. Path-traced truth for 210912 / 211436 running.

### In-game test 2, overnight work (2026-10-20/21; deployed 2026-10-21 morning, untested in game)

Scored on 6 snapshots against the path-traced truth (3 day, 3 night/dusk: 20261020_210912 fire + lamp, 211436 dusk cloudy, 225120
cloudy 17:58 with our clouds), the game's own shaders offline (`tests/rt/rtgi2_ingame.exe`, MGSVCS_IG_STEADY / _STRICT / _LAMPS /
_LIFT):

| Snapshot | in game now (level / placed) | all fixes (level / placed / flicker) |
|---|---|---|
| shed (day) | 0.92 / 44 % | 0.98 / 96 % / 0.002 |
| canyon (day) | 0.94 / 87 % | 1.02 / 99 % / 0.002 |
| desert (day) | 0.99 / 97 % | 1.00 / 99 % / 0.001 |
| fire + lamp (night) | 0.85 / 42 % | **0.98 / 81 %** / 0.004 |
| dusk, cloudy, no direct light | **0.06 / 1 %** | 0.88 / 64 % / 0.010 |
| cloudy 17:58, our clouds | **0.02 / 0 %** | 0.96 / 91 % / 0.002 |

4. **S6 was 16-50x too dark at dusk / under our clouds** (the two dusk rows): S6 lit the shade with our clear sky at its PHYSICAL
   level (S1 anchor x calibration: never measured in a fresh session; and Fox keeps its light >= 24 deg up while the visible sun
   has set: physical 0.044x the matched level), times our clouds' dimming. In game the near shade was 0.046x / 0.015x Fox's ambient
   (measured from the snapshots' light buffer before / after our pass). `[lighting] cloud_shade_level = 1`: S6 takes the GAME level
   - the sky under our clouds scaled so that straight up it equals the match to Fox's sky map; our clouds keep its colour and shape
   (not the match's gain alone: Fox's cloudy sky map already is the weather's sky, our deck dimmed it again). Same rule for the
   clouds' haze in the fog pass (sunbeams). The offline rows use Fox's sky map for the sky light, i.e. this level; UNVERIFIED-GPU.
5. **Strict hits** (`rtgi2_strict = 1`): a ray takes a visible pixel's light only within 2 cm + 1 % and with the same facing (was
   5 cm + 2 %, any facing): the outside of the fire barrel took its lit rim's light (orange glow on the ground, smudges on crates).
   Fire scene: |log2| 0.81 -> 0.65, detail 0.13 -> 0.57; day scenes unchanged.
6. **Lamps for the cells no pixel shows** (`rtgi2_lamps = 1`): unseen cells had the sun only, so at night a lamp brought no bounce
   from behind crates, inside barrels, under tents (the human's old "lamps aren't bouncing any light"). LampsAt: the 4 lamps
   lighting the cell most (Fox's falloffs, as rt_vis_cs), a shadow ray each, colour x diffuse rate x exposure (rt_prep_cs extra
   row texel 18). Fire scene: placed 45 -> 81 %, |log2| 0.65 -> 0.28, r/g 1.31 -> 2.29 (truth 2.09). **In game the lamp memory was
   only merged inside the archived voxel GI**: now `rtlamp_ensure` / `rtlamp_merge` (core, next to vg_run) make and merge it when
   the ray pass wants it (`g_rtWantsLamps`, set in rt_kick), and lamp_capture records lamps then too; the ray-traced lamp shadows
   get it as well. Order checked in a snapshot: list cleared at the ambient upsample, the frame's lamps after it, the merge at the
   combine.
7. **Relief lift false lids**: offline with the lift on, "any static surface over the pixel" also lifted pixels under sandbags /
   crate lids (fire scene 80 -> 68 % placed, cloudy 91 -> 81 %). Lids are now Fox's terrain only: the ray capture flags terrain
   triangles 1.25 (kind 4, `ground_terrain_kind` == 1; still a static one-sided caster everywhere else). Offline this could not be
   checked (the snapshot names draws' VS by pointer and the near terrain has its own VS): UNVERIFIED in game - recheck the 3D relief
   blobs.
8. **Census for the far terrain** (log only): one frame every 600 passes, "RT capture skipped (one frame): N G-buffer draws, Xk
   triangles | VS <hash>: ... (terrain) (Fox tessellation)" - the draws the ray capture does not take (VS not a registered static
   VS, or Fox's own tessellation). Next session: read it at a vista to see what draws the very far terrain.
9. **Leaves let light through** (`rtgi2_leaf = 0.6`, RTGI v2 only): the ray pass treated leaf cards as solid (leaf share 1), the
   truth lets 20-60 % through (each card's measured opacity). The offline prep now flags cards 2 as in game (two-sided draws).
   Dusk among trees: 64 -> **90 %** placed, |log2| 0.53 -> 0.34, creases 66 -> 88 %; other scenes equal or +1 %; ~1-2 ms more
   (the non-opaque ray kind). The far sun rays (R2a) keep 1.0: no difference there in these snapshots.

## Next

- In game (test 2, after the trail build): compare RTGI v2 and v1 (ARCHIVED switch) indoors (sheds, hangars, Mother Base corridors) and outdoors, standing and
  moving; the log's `RTGI v2 running` line (cells, adaptive probes) and the RT line's rays+denoise ms.
- After that: the probes' direction term needs another design (scored worse outdoors); reflections from the memory (R1 rays
  could read v2 cells); the water's DXR link.
