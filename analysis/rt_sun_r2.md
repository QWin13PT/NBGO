# RT stage R2: ray-traced sun shadows (2026-10-20)

Human 2026-10-20: "Can we go with ray-traced sun shadows?", then "Shouldn't we replace our current blur system from
shadowmaps to rtshadows?" and "Won't a hybrid system affect the looks?". Agreed order: (1) R2a far shadows, where the
game has none; (2) shadow-pass casters + exact leaf cut-outs in the ray pass; (3) near shadows judged offline against the
reference, as a hybrid with ONE source per object (static casters: rays; characters, vehicles, grass: shadow maps) and the
same sun size for both (penumbra = blocker distance x tan(sun radius)). Retry conditions recorded in
`analysis/world_state_research.md` 3.7 (why the 2026-10-13 try looked worse: everything on at once, leaves as cards, min-stacked
with the maps, 17 ms).

## R2a offline (step 1)

Truth: `tests/ref/ref_trace.cpp` sun visibility (`ref_out/vis.bin` z: every captured triangle, G-buffer + sun / lamp shadow
casters, alpha cards at their measured opacity, origin offset along the shading normal). Today: the frame's direct light
(`ref_in/gi_direct.bin`) / N.L, normalised to 1 where the truth is lit near (the snapshots carry no sun-pass output). Rays: the
game's own ray pass `rt_vis_cs.cso`, sun rays only, run by `tests/rt/rtgi2_ingame.exe` (MGSVCS_IG_SUN = rays, _CONE, _LEAF,
_VB) -> `rtsun_<tag>.bin`. R2a = today up to 80 m, rays past 120 m, linear in between (in game: the near sun pass's own range
fade hands over, Fox's distant pass takes the rays). Score `tools/rt_sun_score.py`: placed = within 0.25 of the truth;
lit-wrong = truth < 0.5 but estimate > 0.7; dark-wrong = the reverse.

| Snapshot | Distance | Today (placed / lit-wrong / dark-wrong) | R2a |
|---|---|---|---|
| River canyon, sun 29 deg | 100-200 m | 72 % / 27.6 % / 0.0 % | **98 % / 0.1 % / 0.6 %** |
| | 200 m+ | 84 % / 16.1 % / 0.0 % | **99 % / 0.1 % / 0.2 %** |
| Desert, sun 49 deg | 100-200 m | 94 % / 3.6 % / 0.1 % | **98 % / 0.1 % / 0.5 %** |
| | 200 m+ | 96 % / 3.6 % / 0.0 % | **100 % / 0.0 % / 0.1 %** |

(The shed snapshot has nothing past 3 m.) Images: `captures/results/r2_sun/<snapshot>_sunvis.png` (truth | today | R2a sun
visibility) and `<snapshot>_preview.png` (the frame as shown | an approximate relit preview: shown x (ambient + direct x R2a /
today) / (ambient + direct)). Canyon: the back cliff past ~100 m is sunlit today; the truth and R2a have it in the cliff's
shadow.

Cost (RTX 4060 Laptop, 1280 x 720 half res, every pixel traced): 4 sun rays 1.1-1.5 ms; 16 rays 4.3-5.0 ms with the same scores
(4 is enough). Far pixels only (past ~80 m: 15-40 % of these frames) would cost a fraction of that.

### Fix found on the way (in `rt_vis_cs.hlsl`, affects the archived ray sun shadows too)

The first run had the rays 2-5 % too dark far away (shadowed where the truth is lit). 93-95 % of those pixels face away from the
sun by their triangles (geometric normal from the depth) but toward it by their shading normal (normal maps), so the game lights
them; the ray pass zeroed every geometric back-facer ("Fox's N.L leaves it dark anyway"). Not tracing them (-1) left 4.9 % lit
where a ridge does shade them. Now: such pixels trace from the shading normal's side (as the reference does), so they get the
shadows other things cast and Fox's N.L keeps the rest; facing away both ways = not traced. Leaf cards were not the cause
(letting all of them through changed nothing far away). Rebuilt into dist (`rt_vis_cs.cso`), NOT deployed.

### Limits of this check

- The snapshot's triangles include the frame's sun-shadow casters; in game the ray pass has the G-buffer draws only (and the
  persistent world, off). Far shadows come mostly from what is in view (the far cliffs), but a ridge behind the camera is
  missing in game: the terrain height map (the river code already reads Fox's) is the planned fix.
- Leaves are solid in the harness (all flags 1) as in game (`[lighting]` leaf share 1): exact cut-outs are step 2.
- The truth shares the rays' geometry, so near the camera the comparison favours the rays (rays everywhere: 98-100 % placed
  near vs today 77-89 %); that is a hint for step 3, not a verdict: characters, grass and penumbra width are not scored here.

## In game (built and deployed 2026-10-20 evening, untested)

1. Sun rays only past a distance: `rt_vis_cs` g_sunRays bits 8..31 = start (m), bits 0..7 = rays (`rt_sun_rays_const()` in
   mgsvcs_rt.h). `[lighting] rt_sun_far_start = 50` (Fox's maps fade out from ~55 m ahead: sphere 54.9 m ahead, radius 33.3 m,
   fade 15 m). Offline with the game's shader: nothing nearer than 50 m traced, 0.56-0.59 ms (was 1.1-1.5 ms for every pixel).
2. Our distant sun copy (`sun_light_ps.hlsl` MGSVCS_SUN_DISTANT, S5): its fixed shadow 1 is the rays' visibility where a ray
   result matches the pixel (`RaySunVis`, the old 3 x 3 position-matched lookup as a function); cloud shadow still multiplied.
3. The near copy: `outShadow = shadow + (1 - shadow) x range` (Fox fades to lit) fades to the rays' visibility instead, where
   there is one (g_rtSunP.w = 1). The archived all-distance switch keeps its min-with-the-maps (g_rtSunP.w = 0) and wins when on.
4. `[lighting] rt_sun_far = 1` (NOW TESTING, "RT STAGE R2a"), needs Global illumination RAY TRACED and `distant_sun = 1`;
   safe defaults off. fxc: sun_light_ps 0.2-0.4 s per variant (4); rt_vis_cs dxc clean.
5. Offline with that hand-over (blend 55-90 m in the scorer): canyon 50-100 m 89 -> 92 %, 100-200 m 72 -> 98 %, 200 m+ 84 -> 99 %;
   desert 91 -> 95 %, 94 -> 99 %, 96 -> 100 %.

Not yet: casters behind the camera (terrain height map), exact leaf cut-outs (step 2). UNVERIFIED in game.

## R2 part 2 (2026-10-21, after the Lighting v1 freeze): casters off screen; leaf cut-outs parked

Human: "Do far sun shadows, part 2 (R2) and reflections that see off-screen". The ray scene is this frame's draws only (the
persistent world is off), so nothing off screen casts. Built: the terrain heightfield (`mgsvcs_rt_terrain.h`,
`rt_terrain_cs.hlsl`): Fox's whole terrain is one height lookup (`river_terrain.hlsli`, the river code's port of its terrain
vertex shader, captured at its terrain draws); at every ray pass hand-over it is baked into 512 x 512 nodes 16 m apart around the
slot's origin (snapped to 128 m), with 64 x 64 block maxima and a header, into a shared texture that D3D12 copies to t8 of the ray
pass. `rt_vis_cs` TerrainMarch skips the 128 m blocks the ray stays above and steps the others at 8 m (margin 2 m + 0.3 % of the
distance for the coarse grid); the far sun rays test it from 48 m on, one ray at the sun's centre (`[lighting]
rt_terrain_shadows`). Needs the water on (the river code's capture), else the header stays invalid and nothing changes.

Offline (harness `MGSVCS_IG_TERR`, grids from the snapshots' own terrain triangles, `tests/rt/rt_terrain_grid.py`):
- plumbing: a synthetic 2 km wall 300-400 m around the camera shades every pixel inside it (0 % lit), 5 % lit beyond it;
- no false shadows: with the real grids the sun visibility changed on 0 pixels in all four snapshots (canyon, desert, two dusk);
- in those four frames the terrain casts none of the far shadows at all (the same scores with the terrain triangles removed):
  Fox's light stays >= ~24 deg up and the cliffs and mesas there are rock models, so the heightfield's gain is the occasional
  hill or ridge OFF screen, which these frames cannot show. In-game check: the snapshot now saves the baked grid (RTTERRAIN).

Exact leaf cut-outs (step 2 of the original plan): PARKED. They need per-vertex texture coordinates in the capture (doubling it),
every tree's leaf texture copied into a texture array the D3D12 pass can sample (a descriptor heap, a root table) and a texture
fetch per candidate hit: days of work, and the offline truth cannot judge it (it uses one opacity per card, not the texture). The
share of 0.5 (2026-10-21) already matches the truth's mean on leaves (30 % sunlit).

Cost (harness, every pixel traced, 4 sun rays): +0.02-0.06 ms with the grid (1.49 -> 1.51 ms canyon, 1.17 -> 1.23 ms desert).
Built 2026-10-21 ~14:57 (rt_vis_cs dxc 8 s, the bake fxc 0.07 s per pass), deployed (asi md5 d0a340d1), NEEDS TEST.

## R2a in game: no far tree shadows (2026-10-21, human: "it should have more distant shadows")

Symptom: past ~64 m (Fox's maps fade from ~49 m and end ~64 m ahead on Extra High, cPSLight[6].x / [8].xy) no cast shadow at
all; near ones appear as the camera comes closer. Findings, in order:
- the 15:20 snapshot's sun-only light (COMBINE t15) is N.L x the same constant on the pixels the offline rays shade and on the lit
  ones (ratio 1.00 at 50-1800 m): none of the rays' far shadows reached the image;
- the sun pass's lookup (RaySunVis) replayed on the snapshot matches 100 % of pixels exactly; the new log line ("RT sun inputs")
  shows the sun pass is given the ray result on every draw (b13 on, far only, 960 x 540);
- the shown ray result itself (snapshot RTSUN, t13) is 1.0 on every traced pixel (351k pixels x 4 rays, 17:14 snapshot), while
  the game's own rt_vis_cs.cso (same hash) on the same frame offline shades 13-15 % at 50-200 m. The test view's black far
  shapes were untraced pixels (facing away), not shadows;
- the game's own ray triangles (snapshot RTGEOM, 18:06): 58,620 flag 1, 58,136 flag 1.25 (terrain), 256,028 flag 3 (69 %), no
  flag 2. A draw is flag 3 ("skinned character") when its VS takes BLENDINDICES / BLENDWEIGHT (vx_classify_vs); Fox draws its
  trees and many props that way, and CasterL skipped flag 3 for sun rays (g_charCast). Offline with the game's triangles: 0.5 /
  0.0 / 0.0 / 0.1 % shaded at 50-100 / 100-200 / 200-400 / 400 m+ (= the game); flag 3 as cards 36.5 / 19.2 / 11.3 / 17.0 %,
  as solid 39.8 / 25.9 / 19.4 / 27.2 %; the snapshot's own geometry 41.8 / 32.3 / 11.9 / 17.4 %.

Fix: a skinned draw keeps its sidedness (flag 3 one-sided, new flag 3.5 two-sided = g_rtDrawCb[5]); [lighting]
rt_sun_far_skinned = 1 (g_sunRays bit 29, NOW TESTING) lets the R2a sun rays count them (3 solid, 3.5 by the leaf share). Sky rays,
RTGI v2, lamp rays and the persistent world treat 3.5 as 3, unchanged. Verified offline (harness MGSVCS_IG_SUNSKIN with the game's
triangles): switch off = the old shader exactly; on = the numbers above (this capture has no 3.5 split yet: all solid).
Diagnostics kept: the "RT sun inputs" log line once a minute, snapshot RTSUN (t13 / t14 / b13) and RTGEOM (triangles, normals).
Built 2026-10-21 ~18:15, NOT deployed.

In game after the fix (human 2026-10-21: "It worked"), but "as I move the camera or get near / far (in camera mode), the shadows
keep disappearing and appearing again". Cause: the sun pass looked the 2-frame-old ray result up at its own pixel (RaySunVis
q0 = pixel / 2), so any camera move or zoom left no stored point within the tolerance and the pixel fell back to lit. Fix
(sun_light_ps.hlsl RaySunVis): the point is reprojected with the ray frame's camera from the positions' extra row (rows 1..6), as
rt_resolve_cs.hlsl already does for the ambient; tolerance the resolve's 0.03 + 0.01 x distance, matches weighted by closeness.
Check: every stored ray point of the 18:06 snapshot reprojects onto its own half-res pixel (700,688 / 700,688). fxc /O3: 0.16-0.52 s
per variant. Built 2026-10-21, NOT deployed.

Then (human: "It fixed the move with the camera. But as I got closer / farther away, it happens again"): a band with neither
source. The sun pass fades the game's maps by the distance from a point cPSLight[8].x ahead from radius [8].y on, and only at or
beyond that depth, so the nearest fading point is sqrt(x^2 + y^2): 37 m in the 15:20 and 17:14 snapshots (33.5 / 15.7), 81 m at
18:06 (67 / 46.4; the game switches its shadow range with the view). The rays started at a fixed 50 m, so off to the side at
37-50 m the maps faded toward lit while no ray was traced. Fix: rt_prep_cs writes that distance as extra row 19 (from the main sun
pass's cPSLight copy), rt_vis_cs starts the sun rays at min(rt_sun_far_start, 0.95 x it). The ray shader's harness output is
unchanged (row 19 is 0 there). The 18:06 snapshot's 35-45 m "missing" share (58 % shown) was the canopy shading itself with every
bone-weighted triangle solid (that snapshot predates the 3.5 split), not a gap. Note: in game rays+denoise rose to 31-48 ms at
1280 x 720 half res with the bone-weighted casters (was ~15 ms at 960 x 540): a performance pass is due. Built, NOT deployed.

Then (human: terrain shadows seen from afar "flicker" as the camera moves or zooms). The baked terrain grid is right (18:06:
baked minus drawn terrain height, median 0.00-0.01 m, p90 0.27-0.36 m out to 3 km), so the cause is sampling: the far rays
start fresh every pass at half resolution with 4 rays, one ray pixel covers metres of distant ground, and as the view moves the
points slide, a shadow edge flips, and the game's terrain detail changes. Human chose the few-frame smoothing (over more rays
and blur; it breaks the "no history" rule of the ray results, so it is a switch). Built: rt_sunhist_cs.hlsl + the hook
mgsvcs_rt_sunhist.h ("steady far shadows hook" in mgsvcs_rt.h), after the denoiser: each traced point is found in the previous
pass (that pass's camera from its positions' extra row, the resolve's tolerance), blended by rt_sun_far_steady_new (0.25), reset
when not found or when the sun moved > ~0.5 deg; the smoothed value replaces the result's sun half. [lighting] rt_sun_far_steady
= 1 (NOW TESTING; safe defaults off). Test tests/rt/rt_sunhist_test.cpp (the compiled .cso on a snapshot's RTSUN result and
positions; build with cl like rtgi2_ingame.cpp): 20261021_180653, 354,859 traced points, first pass / still camera / origin moved
(8, 0, -16) m / sun moved 2 deg: 100 % as expected each, untraced points untouched. Built 2026-10-21 ~20:25, NOT deployed.

In game the smoothing ran ("steady far shadows ready") but "I aim down the sights, and the shadows flicker right away". Cause:
leaf cards decided per ray AND by the triangle's index in this frame's list (CasterL -> LeafPassesL(prim, rayKey)); aiming or
turning changes what the game draws (culling), every index shifts and every leaf re-rolls; the sampled points moving re-roll
them too. Offline (18:06, the snapshot's 60,078 cards, leaf 0.5): draw order shuffled alone changes 3.8 / 5.2 % of pixels at
200-400 / 400 m+ by > 0.25; sample keys shifted 1-2 cm 2.5 / 3.4 %. Fix: [lighting] rt_sun_far_leaf_fixed = 1 (g_sunRays bit 30,
NOW TESTING): SunCasterFixed, each card blocks or not by its world centroid (25 cm cells; instance 1 via CandidateObjectToWorld),
the same for every ray and pass. Offline: draw order shuffled 0.00 % at every distance; sample keys shifted 1.30 / 1.43 %; mean
shade unchanged (0.424 / 0.323 / 0.130 / 0.204 vs 0.425 / 0.328 / 0.137 / 0.195); switch off = the previous shader bit for bit.
Harness: MGSVCS_IG_SUNFIXED, MGSVCS_IG_EOFF "x y z" (shifts only what is keyed by world position). Built 22:07, NOT deployed.
