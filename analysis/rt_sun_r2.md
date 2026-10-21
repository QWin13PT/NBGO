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
