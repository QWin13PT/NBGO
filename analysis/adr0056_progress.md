# ADR-0056 progress: one sun-visibility system and a persistent ray world

Started 2026-10-21 night (human: "keep working so in the morning I have something to test. Remember, focus on architecture, and on
everything working together seamless, from fox engine to everything we are currently modding and planning on adding in the
future. For the end user, everything should be stable with no visual noises/bugs"). Order as the ADR: step 0, T1, N1, V1 (one
consumer at a time), W1, S1, G1.

## Step 0: stability harness and baselines (done)

`tools/rt_stability.py <prepared snapshot folder>`: the same frame under changes that move nothing in the world, only what a
camera move, a zoom or the game's culling changes: `shuffle` (triangle order), `keys` (every world-position key shifted 1-2 cm,
`MGSVCS_IG_EOFF` in `tests/rt/rtgi2_ingame.cpp`, now for the RTGI passes too), `churn` (2 % of the triangles removed). Measured:
the far sun rays with the game's R2a settings (fixed leaves off and on) and RTGI v2 with the game's settings (leaf 0.6, steady,
strict). Gate: <= 0.5 % of traced pixels changing by more than 0.25 (RTGI: relative > 25 %).

Baseline, snapshot 20261021_180653 (the snapshot's geometry, 60,078 leaf cards), % of traced pixels, by distance (m):

| result, perturbation | 0-50 | 50-100 | 100-200 | 200-400 | 400- |
|---|---|---|---|---|---|
| far sun, fixed leaves off, shuffle | 0.02 | 0.07 | 0.53 | 3.79 | 5.17 |
| far sun, fixed leaves off, keys | 0.16 | 0.24 | 0.45 | 2.48 | 3.36 |
| far sun, fixed leaves off, churn | 0.02 | 0.08 | 0.61 | 3.95 | 5.40 |
| far sun, fixed leaves on, shuffle | 0.00 | 0.00 | 0.00 | 0.00 | 0.00 |
| far sun, fixed leaves on, keys | 0.17 | 0.20 | 0.29 | 1.30 | 1.43 |
| far sun, fixed leaves on, churn | 0.01 | 0.00 | 0.01 | 0.10 | 0.08 |
| RTGI v2, still view (last two frames) | 0.05 | 0.04 | 0.04 | 0.00 | 0.00 |
| RTGI v2, shuffle | 0.17 | 0.12 | 0.37 | 0.13 | 0.19 |
| RTGI v2, keys | 0.10 | 0.05 | 0.12 | 0.02 | 0.01 |
| RTGI v2, churn | 0.15 | 0.16 | 0.43 | 0.14 | 0.18 |

Reading: RTGI v2 passes. The per-pixel far sun rays fail the gate on `keys` past 200 m even with fixed leaves (1.3-1.4 %): their
samples are the screen's points, which slide with the view. That is what S1 (a world-anchored, cached far sun map) removes; until
then the few-pass history (`rt_sun_far_steady`) hides most of it in game.

## T1: terrain sun visibility at every distance (built, verified offline, NOT deployed)

Why: Fox's sun-shadow map holds no terrain (FINDINGS 2026-10-20: its terrain shadow draws write 0 texels). Inside its range no
hill ever shaded the land, in vanilla too; past it only the per-frame rays did, so terrain shadows appeared and vanished with the
view (the human's "terrain shadows, seen from afar" flicker on zoom and aiming).

What (`src/plugin/mgsvcs_sunvis.h`, `src/shaders/custom/sunvis_terrain_cs.hlsl`, lookup `src/shaders/common/sunvis.hlsli`):

- Three levels of 512 x 512 world-snapped nodes round the camera: 2 m (to ~0.5 km each side), 8 m (~2 km), 16 m (~4 km).
- Per level: heights (Fox's terrain through `river_terrain.hlsli`, as the RT terrain grid; verified there: baked minus drawn,
  median 0.00-0.01 m) and the **shadow top**: the height below which the terrain blocks the light at that (x, z),
  top = max over s of H(p + s d) - s tan(e), marched toward the light through the finest level holding each point from 2 cells
  out (the slope at the point itself is Fox's N.L), early exit when no height left on the map can rise above the best; plus the
  penumbra width from the occluder's distance (the sun disc, 0.53 deg x `sunvis_softness`).
- Lookup (every consumer): a point at any height is in terrain shadow when it lies below the top at its (x, z); bilinear, the
  finest level that holds it, blended into the next near its border; bias 0.2 m + 0.002 m per metre of view distance (Fox's far
  terrain is drawn coarser). One texture read per level, no screen sampling, no dice: the same answer from any view.
- Scheduling (`sunvis_tick`, immediate context, once per sun draw): one job a frame, either a level's height bake (its window
  moved: 32 / 128 / 256 m steps) or an eighth of a level's tops for the current light; a level's new tops go into its second slice
  and are published only when all eight parts are done (the published windows + slices are one snapshot the draws on other
  threads read atomically: no half-updated or one-frame-shifted map). Rebuilt when the light moved > ~0.05 deg (the light is the
  atmosphere state's, read back twice a second; sun by day, moon by night) or the window moved. With the sun still (photo mode,
  held time) nothing runs.
- Consumers (V1, the same lookup): our sun pass (main and distant copies: `outShadow *= TerrainSunVis`, before the clouds and the
  specular share, faded by the weather as the rest; b10 / t17) and the river surface (`river3_surface_ps.hlsl`, after Fox's
  distance correction so the terrain's shadow does not fade with distance; b11 / t31, every variant). The far sun rays leave
  terrain casters to it while it is live (`g_sunRays` bit 31: terrain triangles and the heightfield march skipped), so no
  terrain shadow is counted twice; Fox's maps have none.
- Switch: developer tools > NOW TESTING "Terrain shadows at every distance (ADR-0056 T1)", on; softness slider; status line
  (levels built, height bakes). INI `[lighting] sunvis_terrain = 1`, `sunvis_softness`, `sunvis_bias`, `sunvis_bias_per_m`; safe
  defaults off. Home captures save the tops in use (`SUNVISTEX`, 512 x 1536 R32G32F, + the `SUNVIS` line with windows and the
  light they were built for).

Verified offline (`tests/emu/sunvis_emu.cpp` runs the plugin's own shadow pass on the GPU; `tools/sunvis_check.py` ports the
lookup and compares with a brute-force march over the same terrain: the 18:06 snapshot's RTTERRAIN grid, the game's own bake):

| light | points | marched shade | agree outside the penumbra | false shade | missed shade |
|---|---|---|---|---|---|
| the snapshot's (40 deg) | snapshot pixels / ground / 5 m / 30 m up | 0.1 / 0.0 / 0.0 / 0.0 % | 100 % each | 0.00 % | 0.00 % |
| same azimuth, 15 deg | same | 1.3 / 3.1 / 1.4 / 0.0 % | 100 % each | 0.00 % | 0.00 % |
| crossing, 25 deg | same | 4.2 / 0.8 / 0.3 / 0.0 % | 100 % each | 0.00 % | 0.00 % |

Stability (the same world points, the eye moved, the windows re-snapped): 37 m: 0.00-0.03 %; 150 m: 0.01-0.70 %; 600 m:
0.01-1.51 % change by > 0.25. Small moves pass the gate; the larger numbers are points passing from the 2 m level to the 8 m level
over a long move (a cross-fade along the level border, not flicker). Cost: shadow-top job (an eighth of a level) <= ~0.4 ms at a
15 deg sun on the RTX 4060 Laptop (a quarter level measured 0.19-0.36 ms mean, 0.48-0.76 ms worst); the bake is one height lookup
per node. Shader compiles (fxc O3): sun_light_ps 0.15-0.53 s per variant, sunvis_terrain_cs 0.03-0.04 s, river3_surface_ps
3.3-5.7 s (unchanged from HEAD: 5.66 s for the chain + look variant).

Known limits: needs the river code's terrain capture (water on, a river v3 terrain draw seen; else it waits and changes nothing);
the light it was built for lags Fox's by up to ~1 s (readback + rebuild; the game runs ~29 fps with RT on, one job a frame, so a
whole rebuild is ~1 s): dragging the photo-mode time slider shows the terrain shadows following a moment later; off with Sun
shadows = GAME (our sun PS carries it); the sea and Fox's own light shafts do not read it (no terrain at sea; the shafts are
Fox's); heights come from Fox's streamed terrain, so a far shadow edge moves when Fox swaps that terrain tile's detail (the hill
itself changes on screen at the same moment).

### Hardening before the first test (2026-10-22, 00:00-00:30)

Reviewed for everything a player does besides standing in daylight:

| case | before | now |
|---|---|---|
| load / map change (ACC, Africa <-> Afghanistan, checkpoint) | heights and tops of the last map kept where the windows did not move: the last map's hills could shade the new one | our sun pass paused > 2 s and the camera moved > 2 m -> everything thrown away (log line "the sun pass paused ... rebuilt from the new terrain"); bakes wait for a terrain capture made after that and 0.1 s old (its constant copy executed) |
| Mother Base, ACC (no terrain drawn) | the river capture keeps the last map's terrain: T1 and the RT terrain grid (rays, `mgsvcs_rt_terrain.h`) would bake phantom hills | capture older than 3 s -> T1 off (menu "no terrain here"); RT terrain grid not baked (cleared), and only after the capture has been current 0.2 s |
| Fox streams finer terrain in after a load / where you stand | heights baked once per window: a coarse or half-streamed bake stayed until the window moved | re-bake every 3 / 6 / 12 s (levels 0 / 1 / 2), tops rebuilt from it; identical heights give bitwise identical tops (nothing changes on screen) |
| T1 partly built (start, after a load) | live as soon as one level existed: the rays dropped terrain everywhere, the outer distances had none for ~1 s | live only with all three levels; until then the rays keep the terrain |
| the light jumps (moon at 18:14:13, photo-mode time slider) | tops for the old light used until rebuilt: shadows the wrong way for ~1 s | every level within 2 deg of the current light, else T1 off (the rays take terrain back) until rebuilt |
| sun at or below 1 deg (sunrise, sunset, the moon switch) | no terrain shadow at all below 1 deg: a jump from long shadows to none | shades as a 1 deg light (long shadows); cost at 4-0 deg: 0.29-0.33 ms mean, 0.58 ms worst per job |
| softness slider | changed nothing until the next light rebuild | tops remember their softness, rebuilt on change |
| a slice reused while an older command list may still read it | possible one-frame band | a retired slice is not rewritten for 3 ticks |
| river glint and foam sparks (our river look) | used the raw map shadow: the sun still glinted in a hill's shade | the raw term takes the terrain shadow too |

Re-verified offline after the changes (`tools/sunvis_check.py`, now with a 4 deg dusk light): every light 100 % agreement
outside the penumbra, 0.00 % false / missed shade; the dusk light shades 26 % of the ground; stability 37 m 0.02 %, 150 m
0.62 %, 600 m 2.62 % (cross-fade between levels over a long move). Compiles: sunvis_terrain_cs 0.03-0.04 s, river3_surface_ps
variants 2.7-4.6 s (as before). Test card: `tests/human/adr0056_t1_card.md`.

## N1: the game's own shadow range, extended (built, off by default)

`[sun_shadow] range_mult` (0 = the game's): `mgsvcs_sunpreset.h` multiplies every sun shadow preset's CascadeShadowRangeScale where
the game parses `gr_init_dx11.lua` (the detour of ADR-0041 step 1, now installed when the log or the multiplier is set; values
read in memory only, idempotent: each node's own value remembered, so a second parse never compounds). Range only: resolution and
the 2 x 2 cascade atlas our sun pass and shafts read stay. Log line `sun shadow range x ... (Extra High's range scale 2.00 -> ...)`.
Read at start-up: restart after changing. Not tried in game; off so the first test is T1 alone.

## First in-game test of T1 (2026-10-22 morning) and the fixes after it

Deployed 07:3x. Human: "the shadows start flicking / going on off as I get close" and "snake leaves a trail if he's blocking
the rt shadows at the distance". The Home capture was NOT taken (log: only 1.04 GB free on the game drive, needs 1.5 GB), and T1
had no status line, so which layer flickers is not known yet. Built (not deployed):

- **Trail behind near silhouettes**: the far-shadow lookup (`sun_light_ps.hlsl` RaySunVis) found no stored point of a surface
  the rays' frame saw only behind Snake (the camera turned since), and the far shadow fell back to lit until the next rays.
  Now a ring search (2 / 4 / 6 / 8 half-res pixels, 1.5 x tolerance) answers from the same surface beside the silhouette.
  GPU test `tests/rt/raysunvis_test.cpp` (the shader's own function, synthetic frame): 6 / 6 PASS, incl. the trail case
  (the old 3 x 3 had no answer there) and no answer for near untraced points.
- **Rays start at 30 m** (was 50): Fox's fade can start at 37 m in one frame and 81 m in another; with 50 m a frame whose fade
  started at 37 m had no ray data for 37-50 m (lit there).
- **Test view** (developer tools > NOW TESTING, not saved): shade by source, red = far rays, green = the game's map, blue =
  T1, white = rays wanted but no answer (lit).
- **T1 status line** every 30 s in `mgsvcs_core.log` (live %, why not, light angle vs the built one).

### Second test (2026-10-22, ~09:20) and G1 step 1

Human: "still flickers. But I think it's a ray tracing issue overall, global illumination also does it but it's less
noticeable". The new log line: T1 live 100 % of the frames except while the time slider moved the light (75-93 % then), so
the flickering shadows are not terrain shadows (no Home capture or test-view screenshot this round). What is left that moves
with the view is the ray tracing itself: the far sun rays sample the screen's points (S1's job) and the GI / sky / lamp rays
still decided leaf cards by the triangle's index in this frame's list.

Built: **`[lighting] rt_leaf_fixed`** (NOW TESTING, on): every ray kind decides a leaf card by where it is (25 cm cells, the
same hash as the far sun rays: one card is the same card for the sun, the sky and the GI), `rt_vis_cs` CasterQ /
CardBlocksFixed and SkyRayHit, `rtgi_v2_cs` RayHit / CasterQ (g_charCast bit 1). `tools/rt_stability.py --no-sun` on the 18:06
snapshot, RTGI v2 with the game's settings, % of traced pixels changing > 25 %:

| perturbation | leaves by index (0-50 / 50-100 / 100-200 / 200-400 / 400+ m) | leaves fixed |
|---|---|---|
| still view | 0.06 / 0.06 / 0.05 / 0.01 / 0.00 | 0.06 / 0.05 / 0.02 / 0.00 / 0.00 |
| shuffle (draw order) | 0.12 / 0.15 / 0.37 / 0.12 / 0.19 | 0.08 / 0.08 / 0.04 / 0.01 / 0.02 |
| churn (culling, 2 %) | 0.18 / 0.18 / 0.37 / 0.17 / 0.18 | 0.08 / 0.05 / 0.07 / 0.02 / 0.01 |
| keys (all world keys shifted 1-2 cm) | 0.08 / 0.05 / 0.09 / 0.01 / 0.01 | 0.15 / 0.12 / 0.16 / 0.05 / 0.13 |

Draw order and culling (what changes while the camera moves) 3-15x less; "keys" a little more, as expected (cards near a 25
cm cell border flip when every world key moves; in game a static card's world position does not move with the camera).

### S1: the cached far sun map (built 2026-10-22 ~10:10, verified offline, not deployed)

Human: deploy the GI leaf fix, then "start building S1". Design, build and offline numbers: `analysis/adr0056_s1.md`. In
short: a sun-space map of the casters (0.5 m / 1 km and 2 m / 4 km), each texel a fixed line through the world, traced from
above with the RT stage's rays, cached and refreshed in the background (shadows appear at once, disappear after two empty
refreshes); the sun pass reads it where the game's map fades and in the distant pass, the far rays only outside it. On the
18:06 snapshot: 95-97 % agreement with the far rays; 0.00 % of pixels change within 400 m when the camera moves 37 or 150 m
(the rays: 1.3-1.4 % past 200 m); 0 % on draw order; <= 0.30 % on 2 % culling. 0.05 ms a pass. Switch: NOW TESTING "Far
shadows from a cached world map (ADR-0056 S1)", `[lighting] rt_sun_cache = 1`.

### S1 in game, then "make it stable now" (2026-10-22 ~11:15)

S1's first deploy read its shared texture while the next pass wrote it (far land evenly half-shaded; offline on the capture's
own frame the map was right) -> private copy (deployed 10:35). Then: "The cache world map issue still works bad. But now we are
still dealing with the problem of rtgi and far shadows having popin/flickering/not being stable". The log: the sun moved
0.3-0.7 deg every 30 s, so S1 started a new map every 10-15 s, each traced from that frame's draws (55 maps in ~3 min).
Human chose: stable now (far rays and S1 off, the game's own map x1.5, T1 on), then W1. Built (not deployed): those defaults
and the W1a key probe (`src/plugin/mgsvcs_w1probe.h`, log only). Plan: `analysis/adr0056_w1_plan.md`.

## W1 recon (done offline, 2026-10-22 00:20-00:45)

`analysis/adr0056_w1_recon.md`, tool `tools/rdc_object_identity.py` on two captures. In short: an object's key is (index
buffer + range, world translation from `cVSObject`), unique per object and visible to the plugin on the CPU at the draw (the
motorcycle layer's Unmap hook already reads both uploads); Fox's object-velocity pass is the static / dynamic answer (only moving
objects are in it, so trees and bone-weighted props can be kept); Fox's shadow pass adds 40-60 off-screen casters near the
player; the bone palette is useless for this.

## Next

1. The human tests T1 (`tests/human/adr0056_t1_card.md`).
2. W1 step 1, log-only probe in game: object keys + the velocity set over 120 frames (are keys stable while walking?).
3. W1 build (object table + arena, shadow-pass casters), then S1 (cached far sun map from W1), V1 for the rest, G1.
