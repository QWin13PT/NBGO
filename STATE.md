# STATE

Last updated: 2026-10-13

## Current phase

**Film look / "80s movie filter" (ADR-0047) — DONE (human 2026-10-14: "Done").** Image > Film print (5247-style negative -> measured Kodak 2383 print), Print timing, Halation, Film grain + Advanced sliders; old Colour grade archived (developer tools only). Offline: C++ model = Python, game shaders on GPU = reference. Open, separate: F4 damage burnt-film overlay (needs a capture while hurt); optional "Game colours kept" slider (offered, not asked for). 2026-10-15: Image > FILTERS = Filter (OFF / 80s MOVIE / E3 2013) + indented Intensity (LOW / MEDIUM / HIGH, hidden when off); E3 2013 grade fitted to the demo at the same spot; deployed, UNVERIFIED in game.

**One lighting system (ADR-0044, human 2026-10-13: no ray-traced / classic modes; archive, do not remove; start step A).**
Step A done 2026-10-13, deployed, UNVERIFIED in game: new end-user menu (`src/plugin/mgsvcs_ui.h`, Insert: pages Light /
Atmosphere / Water / Image / System in the pause-menu style; the old menu = developer tools, D or System page), voxel ambient
tracing archived (`[voxel_gi] rt_ao = 0`), GI cap and bounce switch fixed, whole tree tagged
`archive/2026-10-13-before-menu-rework`. Offline preview: `tests\emu\run_ui_emu.bat` -> `captures/results/ui_*.png`.
Committed 2026-10-13 as one combined commit of every session's working tree (human's choice). Menu tested by the human
(choices saved to [ui]; restart persistence shows in the next log). Step B = one physical chain, GI from rays (ADR-0044
amendment): B1 built + deployed 2026-10-13, UNVERIFIED in game: Light > Global illumination: RAY TRACED (developer tools on)
runs the ray sky light + bounce with no voxel band and collects triangles without the voxel world. Next: B2 clouds dim the
sun + cloud light in the sky (needs the clouds session's sun transmittance), B3 brightness from the sun's real strength,
calibrated against the reference (human snapshots: open area, under a roof, interior, night camp), B4 verdict A/B.

**Unified lighting (ADR-0040, human 2026-10-10: "yes" to the staged plan; keep old work, deprecate it in the menu; account for every other effect).** Stage 0 R1-R4 DONE offline: scene export + reference path tracer + gates + scores on 8 vanilla captures (`python tools/ref_run.py <capture>`, table in `bench_report.md`, facts in FINDINGS "Light transport vs an offline reference"). Gates pass (sky 0.97-0.99, sun 0.995-0.999, lamps 1.00). Fox vs reference: distant daylight terrain within 3-15 %, near geometry / characters 1.2-2x too bright, nights under probes ~1.9x, no sun shadows beyond the cascades, no-shadow lamps light 7-16 % of pixels through geometry. **U1 built + deployed 2026-10-10** (menu "Lighting model", Unified default: screen-space GI capped to a 1 m contact band, deprecated paths held off, old voxel controls in a collapsed deprecated group; a blanket night correction was scored offline and rejected). Next: human A/B of Unified vs Legacy, then U2 (captures with the mod active), then Stage 1 DXR test. Captures still wanted: daytime shelter at noon, cave / interior.

**Phase 7 water, river v3 (ADR-0037, human 2026-10-08: a new, terrain-aware river system; tessellation vs shallow water: both, see the ADR).** R0 recon and R1 built and verified offline: Fox's terrain heightmap is readable (FINDINGS "River v3 recon": 82 % of depth pixels within 10 cm), `depth - terrain` isolates boulders and bodies, the river flow is projected around them (numpy reference == GPU on the real capture, `tests/run_river_test.bat`, 0.18 ms per frame), and the result is painted per pixel over Fox's surface (`river3_*` views). Vertex displacement turned out useless on Fox's huge flat polygons (amendment in the ADR). Human's first in-game round: no view selector (NUL bytes in the menu strings), the river looked identical to Fox (v3 drew nothing with the view Off and only ran inside the old 3D-river branch), and the menu mixed old and new techs. Fixed the same night: v3 draws foam lace around rocks, Snake and rapids, carried by the solved flow (rocks leave trails), plus streaks in fast water, on top of Fox's untouched surface; it no longer needs the old 3D-river switch; the old v1 / v2 / v1b controls sit under a collapsed "Old river experiments (outdated)". Built and deployed 2026-10-08 20:50 (untested). The human then pointed out that the deformation / interaction is the main part of the proposal, not foam, so in the same night the surface itself got changed: Fox's river pixel shader was ported exactly (within 1/255 of Fox's own frame), and on top of that the ripples follow the solved current (bending around rocks, faster through narrows), rocks and waves tilt the surface (Fox's own refraction and reflection react), and wading bodies push a wave field (bow wave, wake). First Afghanistan test of that build (human): foam far too high, a trail left behind the player, a square instead of the legs, too heavy. Fixed the same night (ADR-0037 amendment 4): foam only at impacts, ghost-proof obstacles, waves driven by waterline contact on a 0.25 m grid, a lighter river (v2 field off, per-pixel bookkeeping removed, one prepared surface map). Built and deployed (see below), untested.

**Voxel lighting (ADR-0038 / ADR-0039), RESUMED 2026-10-09; overnight 2026-10-10 build deployed, untested (see ADR-0039 last amendments: persistence + carving, watertight voxels, consistency pass, flashlight spot port, night limit, water reflection fallback).; ambient takeover slider added 2026-10-10 (Fox's baked probe ambient -> its live sky light x voxel AO + RTGI; menu "Fox ambient takeover", default 0), deployed; voxel path tracing (path_traced = 1, world-space average, unlimited bounce, Fox sky map) + lamp shadow targets lifted out of housings, deployed 2026-10-10, untested; then near-field traced ambient (B / B2 slider, ADR-0039 "Near traced, far Fox") deployed 2026-10-10 as the default, untested.** Earlier status: Verified in game: voxelization of Fox's own draws, voxel AO on the ambient light, RTGI v1 and six levels ("works very well", draw distance was the main issue). Built and deployed, NOT yet tested in game: lamp shadows traced through the voxels (cone, flame size), lit voxels (persistent surface grid + sun / sky / lamps), reflections, spot lamps + flashlight in the voxel lighting (lamp shaders classified by source name), lamp memory (8 s), second bounce, RTGI v2 cone tracing (after the grainy / orange interior screenshot) with screen-space GI share 0.35, and slower eye adaptation ([exposure]: darkens by how far Fox's exposure jumps above a 45 s average, after Fox's meter). Cost measured once: 60 -> 45-55 FPS at 99 % GPU (performance deferred by the human). Next when resumed: in-game test of the list above, then flashlight direct-light shadows (port its spot shader; the log names it), bloom vs eye adaptation, performance (static voxel cache), FPS cap (`TPP_GRAPHICS_CONFIG` framerate_control).

**Phase 5b/6 "light and air" (ADR-0033, human 2026-10-06: do soft sun shadows, light shafts and the sky first, ambient-source recon alongside; water and DLAA stay on hold).** Done and deployed 2026-10-07, awaiting the in-game test below: (1) soft sun shadows = our copy of Fox's sun pass (ADR-0032, fidelity gate passed offline), (2) light shafts (ADR-0034, half-res march through Fox's shadow atlas), (3) ambient source found (FINDINGS "Ambient source + sun shadow system"): Fox ambient = SH probe volumes + sky SH, half res, upsampled at EID 9221. Sky (Phase 6): scan ran on the night field capture, shader sources of the far-plane draws being identified (`tools/rdc_find_sky.py`).

**DLAA WORKS (human 2026-10-11 21:40, "worked well"; log: 16158 DLAA frames, no stale camera data, no unjittered main-view draws).** Open: dither rotation (leaf/hair dots) off by default, retest alone later; voxel world misses instanced draws while DLAA jitter is on (its hook made the start screen black, reverted); real camera cuts still reset in bursts (menus/cutscenes). Earlier 2026-10-11: human reported blink + fine shimmer + some black geometry with DLAA on. Log: history reset every ~2 s (false camera cuts + jitter flips) — fixed in the build deployed 2026-10-11 evening; dither rotation off by default (black-geometry suspect); health line in the log. Test = F6 A/B, then PageDown if black persists.

**DLAA resumed (human 2026-10-06, water on hold).** Velocity pass decoded from a capture (FINDINGS "DLAA resume 2026-10-06"); decode and jitter sign are right, all geometry VS are jittered. Suspect = jitter index race between object-velocity draws and DLAA. Probe build deployed 2026-10-06 (`[dlaa] enable/jitter/float_velocity/probe = 1`), awaiting the human run below.

**Phase 7 water: river v2 + unified plan (plan approved 2026-10-05, `~/.claude/plans/structured-orbiting-garden.md`)** — ADR-0031 + amendments, checklist below. 2026-10-06 overnight: flow-map root cause fixed (own input layout), caustics on everything near water, ocean weather/swell, rain rings; all awaiting in-game test.

**Clouds = atmosphere stage 5 (human 2026-10-13: "RDR2 look, start C0 recon and the offline preview now"; ADR-0030 amendment 2026-10-13).** C1 offline preview built and iterated (`tests\run_cloud_preview.bat` → `captures/results/clouds/`, contact_sheet.png): noise-carved cumulus with domes and flat bases, silver linings, sunset colour from the sky model, dark grey rain deck, cirrus, cloud shadows. Full-res march 8-17 ms at 720p, so C2 (in game) needs the human's choice of panorama vs quarter-res + reprojection. C0 recon: `tools/rdc_find_clouds.py` (FINDINGS "Clouds"); Fox's generativeClouds is a 4-step march of 2D-slice noise. C2 (option b, quarter-resolution march + reprojection) built + deployed 2026-10-13, UNVERIFIED: menu Weather and atmosphere > Volumetric clouds (off by default), INI [clouds]; offline game-path test matches the reference (mean 1.1/255). HUMAN ACTION pending: first in-game look.

**Phase 6 — sky, atmosphere, clouds (planning).** Phase 5 gate passed (human 2026-10-04): contact shadows (Bend) + GI package (SSILVB, bitmask AO, AO on indirect, multi-bounce, ambient level), menu-tunable. Open, non-blocking: contact-shadow wedge artefacts, draw-distance blue-coverage check, lamp/ambient split.

## Game / environment

Exe 1.0.15.4. IHHook on. **Never FOB.** GPU: **RTX 4060 Laptop** (human 2026-10-03) — DLSS SR/DLAA capable.

## Checklist

- [x] GTAO v1 working (human 2026-10-03)
- [x] Bloom composite probe (F9) — swap ran, sun unchanged
- [x] Bloom grade `inBloom` probe (F9, loud glow map)
- [x] Bloom generate dump (14480/14611)
- [x] Status HUD (blit corner text)
- [x] Bloom extract kill (F9)
- [x] Quality bloom — **shelved** ADR-0021 (did not beat Fox)
- [x] Grade skip-LUT probe (F10)
- [x] Grade HUD label (human 2026-10-03)
- [x] Grade skip-LUT + keep bloom mix (F10)
- [x] Grade LUT+bloom fidelity (human 2026-10-03: identical)
- [x] Grade upgrade v1 (human 2026-10-03: subtle, looks good)
- [x] Tonemap recon: combine permutations + curves (Hable, TppTonemap, none)
- [x] Identify live combine permutation in free roam (`b94d…` DR_VolFog_TppTonemap)
- [x] Tonemap ADR-0025 (route A, vanilla-exact copy first)
- [x] Tonemap fidelity: F11 A/B identical (human 2026-10-04, log confirms ours loaded)
- [x] Tonemap debug view: shoulder only on small highlights; sky drawn after combine (human 2026-10-04)
- [x] Phase 4 gate (2026-10-04): toggles OK, iDroid + main menu OK, 60 FPS stable both ways (capped, ms unmeasured, bench_report.md), LEARNING.md. **Open:** cutscene not yet checked
- [x] Phase 5 recon: per-light deferred; sun = SunLight_DL_CS(_ES)_ps 1/frame; shadow + cloud + BRDF read (2026-10-04)
- [x] Sun pass hook: redirect design (ADR-0027 amendment), no port
- [x] Sun draw state logged (Draw(3), additive, stencil ref 10)
- [x] Contact shadows v1/v2 (our march): darkened all near sun light (human 2026-10-04)
- [x] Contact shadows v3: all modes identical → composite never drawn (stencil written by first draw, HYPOTHESIS)
- [x] Contact shadows v4: draws now (stencil root cause VERIFIED)
- [x] light_axis -1 1 -1: wrong (human); reverted to 1 1 1, axis diagnostic withdrawn (albedo-tinted)
- [x] Contact shadows work (human 2026-10-04: much better than before)
- [x] Foliage translucency (human 2026-10-04: works great)
- [ ] Draw distance: fade 80→120 m; blue coverage tint (built, untested); wedge artefacts
- [x] Indirect light runs; normals VERIFIED correct (F3 normal check); too weak at 1.0
- [ ] GI intensity 6 (applied in CS): look + tuning
- [x] GI live in the menu (human used it); honest bounce view + saturation
- [x] CS-style GI package works (human 2026-10-04); human-tuned defaults: GI steps 20, contact darkness 0.45
- [x] **Phase 5 gate** (human 2026-10-04): works, no NaN/Inf seen, no errors in log; day combine in all census windows
- [ ] Phase 6 recon: sky pass, moon/stars, fog, time-of-day source
- [x] SMAA 1x built (ADR-0026, F5)
- [x] SMAA in-game A/B vs Fox FXAA (human 2026-10-04: works)
- [x] DLSS mod source reviewed; velocity/FXAA hashes VERIFIED created (2026-10-03)
- [x] DLAA (a) observe: velocity + FXAA run 1/frame, deferred, 2560×1440 (human 2026-10-03)
- [x] DLAA (b) velocity debug view (F7) — objects light up (human 2026-10-03)
- [x] DLAA (c) cPSScene rows decoded; rt0 = full motion (human 2026-10-03)
- [x] DLAA (f-lite) runs: NGX after FXAA, rt0 motion, no jitter (human 2026-10-03)
- [x] DLAA still-camera trails: dead zone → much better (human 2026-10-04)
- [x] DLAA input = FXAA t0: sharper, now *too* sharp (human 2026-10-04) → needs jitter
- [x] DLAA (d) jitter v1 (global upload patch): hung before menu (human 2026-10-04)
- [x] DLAA (d) jitter v2: loads fine, static world stable; objects vibrate (human 2026-10-04)
- [x] Jitter v2 + float object velocity #6: Snake still jitters (human 2026-10-04) → **DLAA paused**
- [x] DLAA (e) float camera motion runs (log 2026-10-04); Snake still smears slightly
- [x] DLAA object_bias: 1 = shimmer on Snake (human 2026-10-04); stopgap only, default 0.5
- [x] Velocity textures = creation #6 (t3) / #7 (rt0), stable over 2 launches
- [x] Float velocity #6+#7 (all sizes): hung on level load (human 2026-10-04)
- [x] Float velocity #6 only, width ≥ 1024: loads fine (human 2026-10-04); face still jittery
- [ ] Foliage dots under DLAA: read Fox foliage PS, confirm dither (HYPOTHESIS) — video `aB5qxp6SPPQ`: 8×8 Bayer texture (we have 4 unique 8×8 BGRA8)
- [x] AO stacking: **no** — upsample does `min(GTAO, LIAO)` (asm 2026-10-04). Found GTAO bug: `.y` must be depth (blur/upsample edge key); fixed, F8 A/B pending. Also fixed: camera from cPSScene b2 + Fox normal decode; new `[ao] radius` (m, default 2.0). Human 2026-10-04: fixed GTAO runs, "too strong" at intensity 1.0 → trying 0.6
- [ ] Indirect upsample: depth-only → depth+normal bilateral (video note C)
- [ ] (parked) float object velocity: re-target Fox's t3 writers

- [x] Water recon script `tools/rdc_find_water.py` runs headless; baseline found Fox forward-transparent path (FINDINGS § Water)
- [x] Water captures: MB ocean day + overcast, Afghanistan river (human 2026-10-05)
- [x] Water scan → FINDINGS § Water, passes.md; ADR-0031 proposed (W0–W8)
- [x] W0: Fox ocean = TppFourierOceanHQ (64x64 FFT), river PS decoded; sky drawn after ocean (FINDINGS § Water)
- [x] ADR-0031 open questions: defaults taken overnight (W1 first, calm sea, rivers included); human can change all in menu
- [x] Water build v1 (ADR-0031 amendment): FFT 3 cascades, 3D grid, ocean PS, river PS, caustics, interaction field; F2 + menu; compiles + plugin builds
- [x] Offline replay checks: ocean (MB day/overcast, analytic fallback), river 3 tuning passes (refraction, caustics, foam)
- [ ] **In-game first test (human)**: Mother Base ocean + an Afghanistan/Africa river; F2 A/B; menu Water views
- [x] Offline perf (RTX 4060, 1440p, tests/run_water_preview.bat): FFT 0.17 ms, ocean 1.7 ms (0.9 without SSR) -> bench_report.md
- [x] Offline full-pipeline preview: foam brightness + whitecap shape fixed
- [x] In-game first run (log 2026-10-05 11:58): water ready, FFT + grid + copy + field run, no errors; river not visited yet; no screenshots yet
- [x] Wind direction from the game (Fox ocean material)
- [x] River shallow-water simulation W9 (bed cache from depth, Fox surface/flow coupling, solver, flow-mapped ripples + foam); GPU test PASS (speed 1.48 beside rock vs 1.26 upstream, wake 0.81, foam downstream 7.8 vs 3.1)
- [ ] In-game perf (uncapped) incl. river + interaction + simulation
- [ ] Map fox3dfw_water_cover_ps (ffb6ee165c26f1ee)
- [x] River flow reacts to obstacles: world velocity from Fox UV scroll -> field advection (foam/wakes downstream)
- [x] GPU tests pass: FFT vs numpy (tests/run_water_fft_test.bat), field stability + downstream foam (tests/run_water_field_test.bat)
- [x] 3D rivers: Fox river / overlay draws tessellated (HS/DS), Fox VS/PS kept; works in-game (human 2026-10-05, debug views)
- [x] Flow map empty in-game: root cause = reused Fox input layout with our VS (registers shifted); own layout (emulator repro: 0 vs 24066 texels)
- [x] Obstacles from depth (above the surface only) -> field river mode (waves on open->obstacle change, bow waves) -> 3D surface
- [x] Caustics on everything near water (combine): refracted under water, reflected onto bridges/rocks, sunlit-water check; emulator EMU_COMBINE (combine copy = Fox at caustics 0, mean diff 0.13)
- [x] Fox PS cPSScene rows 8..10 = inverse view (FINDINGS); fixed in water_common / river ripple / SWE
- [x] Ocean: weather wind (rain x1.6, clouds, gusts), real swell (11 s, 0..1.2 m), cascade 0 = 1 km; FFT test PASS
- [x] Rain drops ring rivers + sea (field impulses, rain level from Fox's rain combine)
- [ ] In-game test (human): river wakes, caustics, rain rings, ocean weather/swell
- [ ] Not built: underwater camera, night/NVG check, cutscene check, water detail pass (impact-only foam), wetness, RainFilter combine support
- [x] In-game menu (ADR-0028) steps 1–3: **VERIFIED** human 2026-10-04 ("works great"; log: menu visible, 6 live AO recompiles, Save). Corner HUD now off by default. deploy.py keeps menu-saved INI values. Next: step 4 (live sliders for the rest) / 5 (presets)

- [x] Phase 5b ambient-source recon (2026-10-06): `tools/rdc_find_ambient.py`; Fox ambient = `SSLighting2_SH_MultiBlend` volumes + `SSLighting2_SH_SkyLight_Encode` + `BilateralUpscale2x2` (FINDINGS)
- [x] Sun pass copy `sun_light_ps.hlsl` = Fox pixel for pixel (emulator `tests/emu/run_sun_emu.bat`: forest 83 of 11 M channels > 1 %, Mother Base 12 of 2.7 M)
- [x] Soft sun shadows built (PCSS on Fox's cascades, Fox filter kept for thin casters), menu + `[sun_shadow]`; offline cost 1.4-1.6 ms worst case
- [ ] Soft sun shadows: in-game A/B (human), cost, grain, decide defaults (softness 0.12 = real sun; Fox's own crisp leaf shadows are not physical)
- [x] Light shafts built (`sun_shafts_cs.hlsl`, 1.2 ms at 24 steps half res offline, default 16 steps), menu + `[shafts]`
- [ ] Light shafts: in-game look + cost (human); fog-volume modulation idea parked (Fox's fog.rgb content unverified)
- [x] Phase 6.0 sky draws identified (night field capture): `Sky_Draw_TppBaked_ps` `050f9005…` (baked in-scatter texture lookup + moon), stars `e1fc2619…`, `constant_sky` clouds `7e8e97ce…`, `generativeClouds` `2d68d478…` (FINDINGS Sky)
- [ ] Phase 6.0b: read `Sky_Draw_TppBaked` asm (sun disc / why it clips white), check a day capture (Africa / Mother Base), find what writes the baked `inInscattering` texture; then 6.1 copy + 6.2 highlight fix
- [ ] Next after the test: half-res soft shadow term (cost), far-field shadows, ambient takeover (ADR-0033 steps 5-6)

- [x] 2026-10-08 human test: sun shadows and shafts work. Feedback sorted into **ADR-0035** (waves A/B/C/D). Next: A1 toggle independence, A2 master hotkey, A3 GPU profiler, then A4-A9
- [x] A1 toggle independence, A2 master hotkey (End), A3 GPU profiler (menu > Performance): built + deployed 2026-10-08, untested in game (code: combine copy bound for any of GI / shafts / caustics; GI-off feeds neutral params and a zeroed t14; Tonemap 'Fox' = curve only)
- [x] A5 two blocker layers (near/far penumbra, product), A7 haze follows Fox's fog volume (+ clear-air floor), A8 stronger default (2.0) + wide phase lobe, A9 moonlight boost: built + deployed 2026-10-08 (A5 checked in the emulator, cost up to 2.7 ms worst case; A7-A9 not testable offline: no fog texture in the exports)
- [x] A4 menu redo (categories, what-it-does/what-you-get, Advanced groups), C1 ocean test weather + follow-game switch, C2 depth exaggeration (water depth_scale 2.0): built + deployed 2026-10-08, untested
- [ ] A6 shadow resolution (needs a screenshot spot), B1..B4, C3..C5, D (ADR-0035)

- [x] River v3 R0 recon (2026-10-08): terrain = R16 heightmap via tile table (`tools/rdc_find_terrain.py`, `tools/terrain_height.py`), both maps; river = huge flat polygons over a ~0.2 m deep bed; ripple texture; river PS/VS read
- [x] River v3 R1 offline: bed / obstacles / geometry / projection / Froude / Bernoulli (`river_sim_cs.hlsl`) GPU == numpy on real data; terrain self-check pass; frame emulator `tests/emu/run_river3_emu.bat`
- [x] River v3: vertex displacement cannot resolve Fox's polygons (7-12 m vertices on a 30 m channel) -> per-pixel overlay pass (`river3_overlay_ps.hlsl`), displacement opt-in
- [x] River v3 plugin integration (`mgsvcs_river.h`): terrain capture at terrain draws, measured scroll rate in the flow-map PS, per-frame passes, log counters, menu "River v3", INI `river3_*`; builds clean (not yet deployed / in-game tested)
- [x] River v3 in-game, Africa (human 2026-10-08): terrain capture VERIFIED (82 % / 96 %); the only visible change was buggy caustics = noisy measured flow (Fox's tick-quantised scroll); fixed with a time filter (`river_scroll_cs.hlsl`), built + deployed 19:52, untested
- [x] River v3 R3 foam + independence + menu (2026-10-08 night): `river_foam_cs.hlsl` (persistent foam advected by the solved flow; rocks / rapids / shore sources), lace + streaks in `river3_overlay_ps.hlsl`, v3 without `river_3d` (default now 0), menu restructured, NUL-byte combo bug fixed; checked in the frame emulator on the real Africa capture and the GPU solver test (PASS); deployed together with the surface build below (the game was running until 20:49)
- [x] River v3 R2 surface reaction (2026-10-08 night): `river3_surface_ps.hlsl` = exact port of Fox's `ac5c` river PS (port check PASS, within 1/255) + flow-following normal layers, macro slope from Bernoulli + wave field, foam; `river_wave_cs.hlsl` wave field (`tests/run_wave_test.bat` PASS, `tests/emu/run_river3_surface.bat`); menu "Surface reacts" group, INI `river3_surface / flow_follow / slope / wave_source / wave_damp`; built + deployed 2026-10-08 20:50, untested
- [x] River v3 round 3 (2026-10-08 night, after the Afghanistan test): obstacle clearing + static coverage + 0.9 m height cap, waterline contact wave field (512^2), impact-only foam, cost cuts + `river v3 gpu` log; port check also on the Afghanistan capture; `tests/run_wave_test.bat` rewritten for the fine grid (peak 3.9 cm, trail 1.5 m, settles in 1.5 s); built, deployed, untested
- [x] River v3 round 3 tested (human 2026-10-09): better with less deformation / foam; log: v3 costs ~0.3-0.5 ms compute + 0.45-0.6 ms surface draws
- [x] River v3 round 4 (2026-10-09): contact bow + impact at once, Fox's whitewater (second material) at every impact instead of its painted patches, reflected caustics near the water only, screen-space reflections, map log, lower defaults; e6fc ported (exact, unused); built, deploy pending
- [x] River v3 round 4 tested (human 2026-10-09): deformation 0.2 / foam 0.8 much more natural; caustics and reflections did not show; the splashes meant were Fox's spray particles
- [x] River v3 round 5 (2026-10-09): caustics from narrow-band waves (bed + walls), reflections that hit (Fresnel), our spray at every rock and leg (Fox's hidden), smooth contours, ripples on their own slider, defaults = human's; deployed
- [ ] **River v3 in-game test, round 5 (human)**: spray at rocks / legs, caustics on the bed and under the bridge, reflections of banks / cliffs, smoother water at rocks, ripples
- [x] River v3 round 6 (2026-10-09): fine ripples (4 cm grid round the camera: rings when wading, V behind a leg in a current); ripple test PASS; deployed
- [x] River v3 round 6b (2026-10-09): rings that spread (two wave speeds) and show (stronger tilt, refraction, light bands); our spray drawn with Fox's own Liquid2Final shader and atlas; tests PASS; deployed
- [x] River v3 round 7 (2026-10-09): fine ripples as Airy waves in Fourier space (Jeschke & Wojtan 2023): exact dispersion (test 0.0 %), dispersive rings and V wakes; deployed
- [x] Water review (2026-10-11, `~/.claude/plans/do-a-full-analysis-replicated-gosling.md`): what to keep / fix / consolidate / add, ordered; human: no underwater (Snake never swims), RT reflections into the water, fix the water shadows
- [x] River v3 round 8 (2026-10-11, ADR-0037 amendment 10): the water's sun shadow filtered like the ground (`water_shadow.hlsli`: the sun pass's soft filter and settings at PS b9, river + ocean); fxc + port checks + emulator shadow runs PASS; built, deploy pending (game running), untested
- [x] Water consolidation step 1 (2026-10-11, ADR-0031 amendment 4): shader bytecode cache (`mgsvcs_cache\`, `[water] shader_cache`) + v1 / v2 / shallow-water / v3-displacement compiled only when switched on; log `water shaders (<stage>): N compiled in X ms, M from the cache`; built, deployed, untested (read the log of the next two launches: cold, then warm)
- [x] Water consolidation step 2 (2026-10-11, ADR-0031 amendment 5): ocean timed in game (compute / draw / copy / caustics map), seven water lines in menu Performance, ocean log line with gpu ms, presets Performance / Quality / Custom (`[water] preset`, menu); built, deployed, untested: read `water ocean last 5 s ... gpu ms` at Mother Base with Measure on, then fill `bench_report.md`
- [x] Water consolidation step 3 (2026-10-11, ADR-0031 amendment 6): one screen-space reflection march (`WSsrTrace`, river v3's gap-closing hit test) for the ocean and river v3; river bit-identical in the emulator, ocean preview 0.2-0.3 % of pixels changed; built, deployed, untested at Mother Base
- [x] River wet banks (2026-10-12, ADR-0037 amendment 11, visual item C): banks / rocks / roots dark and glossy above the water, higher at fast water, rocks hit by foam and where you wade, drying after; emulator PASS on the Africa walking capture; built, deployed, untested
- [x] River eddies (2026-10-12, ADR-0037 amendment 12, visual item F): ripples and foam swirl in the dead water behind rocks (curl-noise swirl scaled by the wake); emulator: active on 49 % of the river in view; built, untested
- [x] Waterfall foot (2026-10-12, ADR-0037 amendment 13, visual item D): the pool at the foot of any drop > ~1 m churns white (foam + wave kicks; wets the rocks round it); synthetic weir tests PASS; built, deployed, untested
- [x] River fixes (2026-10-12, human: the water no longer piles up / dips at rocks): log shows river v3 running but rock detection at 0 obstacle cells from the 11 Oct builds until this morning (cause unknown; place-dependent or a change in the depth / scene inputs); new log line `river v3 obstacle test` says why pixels are rejected; eddies off by default (suspected of hiding the rock effect); deploys now keep the river v3 sliders (every deploy reset them before); built, deployed
- [x] River restored to its 9 October state (2026-10-12, human request; ADR-0037 amendment 14): river shaders = 9a885f6, today's river features (river shadow filter, wet banks, eddies, waterfall foot) off and out of the menu; tests PASS; built, deployed, untested
- [x] River standing waves at rocks (2026-10-12, human: "do 1 and 2"; ADR-0037 amendment 15): V of crests + hump behind rocks in fast water, `river3_standing_waves` (default 2, 0 = off), faint at ~1 m/s by physics; emulator verified (off = identical); built, deployed, untested
- [x] River flow look (2026-10-12, ADR-0037 amendment 16): ripples stretched into streaks along fast water (`river3_flow_stretch`, default 1) and the ripple cycle offset by place (`river3_flow_phase`, default 1); emulator verified (off = identical); built, deployed, untested
- [x] Standing waves + flow look tested (human 2026-10-12): the V idea is liked but it does not look good; the previous water looked better because the flow seemed to adapt to the obstacles. All three now default 0 (= the 9 October river, verified pixel-identical), code kept; built, deployed. Next: a V that comes from the flow round the obstacle itself
- [x] River shadows like the ground again (2026-10-12, human: "fix the shadows on the water"; ADR-0037 amendment 17): the river shader reads the sun pass's shadow filter again (lost in the 9 October restore), switch `river3_soft_shadow` (default 1); emulator PASS; built, deploy on game close, untested
- [x] River wakes (2026-10-12, human: "build the V from the wave simulation"; ADR-0037 amendment 18): `river_wake_cs.hlsl`, slow waves carried by the full current, held up at rocks (dipole) and legs; V at asin(0.35 / v); `river3_v_wakes` default 6, `river3_v_wake_speed` 0.35; emulator verified (off = identical); built, deploy on game close, untested
- [x] Caustics in step with river v3 and our lighting (2026-10-12/13, human: caustics "do not look good"; ADR-0031 amendment 7): the net moves with v3's current on the visible ripples' 2 s cycle, v3 waves / wakes / 4 cm ripples focus the light, reflected caustics use the sun pass's shadow filter, atmosphere sun colour and diffuse-sky fade, old 3 x boost off; four switches `caustics_river_sync` / `caustics_river_waves` / `caustics_reflect_sync` / `caustics_reflect_boost`; emulator: off = identical; built, untested
- [x] River models (2026-10-16, human: africa_water captures "not affected by our water system"; ADR-0037 amendment 19): Fox's river-model shader ported exactly (both outputs within 1/255) and run through river v3 (river map, flow, deformation, foam, wakes, caustics); `river3_model_rivers` (default 1); built, deployed, untested
- [x] Tiled river port writes Fox's second target too (2026-10-16, human: "fix the tiled river second output too"): SV_Target1 (soft blend vs the second depth layer) for both river shaders; run_river3_surface.bat checks it on both captures (EMU_RT1, PASS); built, deployed
- [x] Plants in the water are soft (2026-10-16, human: plants "shouldn't produce ripples, and should produce less foam"; ADR-0037 amendment 20): G-buffer material 43 at the obstacle pass = no waves / ripples / wakes / rock foam, a little foam through them; `river3_soft_plants` (1), `river3_plant_foam` (0.3); log line `river v3 plants`; built, deployed, untested
- [x] Bullets / rain on the river and region looks (2026-10-16, human request; ADR-0037 amendments 21, 22): splash marker after Fox's Liquid2Final + raindrop rings in the fine ripples (`river3_bullet_hits`, `river3_rain_ripples`, both off); per-map water absorption / silt (`river3_region_look`, off); ripple test rain case PASS; built, deploy on game close, untested
- [x] Water menu (2026-10-16, human: "fix/improve the menu"; ADR-0037 amendment 23): developer Water > Rivers = approved core, 'New layers: try them one at a time' (every untested layer + a button that turns them all off), Tuning, Archived; end-user WATER page gets a Rivers row (GAME / IMPROVED); built, deploy on game close, untested
- [ ] Water reflection chain (review item R): SSR -> voxel cone -> sky in one helper with a debug view, ready for DXR; then wet shore bands, eddies behind rocks, waterfalls, real sky in the reflections, region profiles, bullet impacts, ocean foam pass; the 3D river surface last
- [ ] Photo mode / trainer (research 2026-10-11, FINDINGS "UI files"): menu font from the game's FFNT done (untested in game); P1 built + deployed (pause, ToD, weather, DOF, FOV; ADR-0042), untested; next: options-menu .uif (chunk0), IGCS-style camera / ToD / weather / DOF hooks, needs an ADR
- [ ] Ripples from bullet hits on water (recon of Fox's hit effects first); rain already ripples through Fox's ripple texture
- [ ] Maybe later: the paper's bulk half (a live shallow-water solver: eddies behind rocks), a separate project
- [ ] River v3 R2 waves + interaction sources, R3 rest (per-pixel shore line, contact rings), R4 waterfall, R5 gunfire taps (recon), R6 Afghanistan / Africa profiles, R7 cost + edge cases (ADR-0037)

## HUMAN ACTION REQUIRED

**Water, 2026-10-11 builds (four commits a4330a4 .. 663d1a2, deployed, untested): shadows, shader cache + lazy init, ocean timing + presets, one SSR march.** One session covers all four: (a) start through Steam twice; after the first launch the log must show `water shaders (<stage>): N compiled in X ms, 0 from the cache` lines and `water deferred until switched on`, after the second `0 compiled ..., N from the cache` (the cache works; the start should feel faster); (b) Insert > Performance > Measure on, then at Mother Base read the seven `Water:` lines (and the log line `water ocean last 5 s ... gpu ms per frame`), switch Water > Preset Performance / Quality and read them again; send me the numbers or let me read the log; (c) at the sea, the struts and the platform mirrored in the water must still look right (new reflection march); (d) the shadow test below. **Water shadows (ADR-0037 amendment 10).** Start through Steam as usual. Afghanistan or Africa, a river with a rock, a tree or Snake casting a shadow onto the water, sun low. Insert > Sun shadows: flip Soft / Fox / Copy of Fox and look at the shadow edge where it crosses from the bank onto the water: with Soft the edge on the water should be as soft as on the bank beside it (and get softer the farther the caster is above the water); with Fox both should be Fox's crisp edge; the shadow must not move or vanish between the modes. Then Mother Base: the platform's shadow edge on the sea, same test. Tell me what you see and whether the frame rate changed; I read `river v3 gpu` in the log myself. If the water looks wrong: `[sun_shadow] enable = 0` gives the water Fox's own shadow back.

**Footprints and tracks (ADR-0043, 2026-10-12, deployed 2nd build, untested).** First human launch: ImGui ID clash (fixed), and no G-buffer targets caught (`G-buffer 0`: terrain PS matched only its first instance / only DrawIndexed; fixed, the log now counts terrain draws). Surface types added (amendment 1): softness per terrain class (sand 1, soil 0.8, grass 0.4, rock 0.1), Ground test view shows blue (hard) .. yellow (soft). Human: prints on roads -> amendment 2 (road mask from Fox's terrain decals, `soft_road` 0), deployed, untested. Human asked for something that is not lighting (the DXR work runs in another chat) and chose "contact map and footprints". Recon done offline (FINDINGS "Ground recon"): hook = Fox's camera-velocity draw (G-buffer complete, moving pixels marked, nothing lit); ground = G-buffer material index (19 / 20 / 21 / 25 / 42; the stencil does not mark terrain); inverse view in cPSScene rows 16..18 at that draw. `tests/ground_check.py` on the desert capture: the 10 cm contact band selects exactly the soldier's boots. Built: `mgsvcs_ground.h` + `ground_prints.hlsl` (contact map 2048^2 x 2.5 cm, "seen free" rule, decal with rim / parallax / compacted soil), menu WORLD > Footprints and tracks, `[ground]` in the INI. Next: deploy when the game is closed, then the in-game test below; step 2 = terrain-heightmap test so rocks sharing a ground material never print.

**Photo mode P3b (2026-10-12, deployed, untested):** panel fixed bottom-right (not movable); focus overlay only while a lens slider is held, gone on release ("Always show" removed). **Photo mode P3 + focus overlay (2026-10-11 build, deployed, untested).** Human: P2b "works much better". New: the photo panel styled from the game's pause menu data (black 64 % panel, white text / cursor, chromatic RGB title, square corners; FINDINGS "UI files"); DOF: dragging focus / focal length / aperture tints the sharp zone cyan and draws a white line at the focus distance (1.5 s, or "Always show the sharp zone"), plus "Sharp from X m to Y m" (thin-lens model, HYPOTHESIS vs Fox's DOF). Overlay uses Fox's depth (combine t11) + a GPU copy of cPSScene, drawn via an ImGui callback; log `photo: focus overlay compiled`. **Photo mode P2b (2026-10-11): pause REMOVED** (human: still bugs the game; log shows the timestop byte 0 -> 1 -> 0 exactly as IGCS, so the method itself misbehaves on 1.0.15.4). The timestop site is no longer patched; photo mode no longer pauses. A better pause needs recon (later). **Photo mode P2 (ADR-0042, 2026-10-11 build, deployed, untested in game).** P1 human result: weather, FOV, DOF work; pause froze but did not come back (fixed: restores the exact state value); time of day did nothing (fixed: the real clock is the float at [rbp+ED0] of the clock object, the +4C field we wrote is a per-frame copy). P2: own window on **Delete** with a free camera (WASD, Q/E, right mouse look, wheel zoom, H hides the panel), pause, time, weather, DOF; the settings menu only has an 'Open photo mode' button now. Test: free roam, walk a few seconds, press Delete; fly; unpause and move the time slider; exit with Delete and check Snake's camera is back. Log: 7 `photo: ... hooked` lines, `photo mode on/off`, `pause: state was ...`. Crash: `[photo] enable = 0`. Offline: `tests\emu\run_photo_stub_emu.bat` PASS (7 stubs + camera round trip).

**Menu in MGSV's own font (2026-10-11 build, untested in game).** `python tools/stage_ui_font.py` then `python tools/deploy.py` (agent can run both). Start through Steam, press Insert: the menu text should be in the game's UI typeface. Log line `menu font: mgsvcs_ui\font_def_ltn.ffnt (186 glyphs ...)`. If it is too big or small, `[menu] game_font_size` (17 default); `game_font =` (empty) goes back to ImGui's font. Offline check: `tests\emu
un_ffnt_emu.bat` PASS.

**U2 snapshots (ADR-0040 U2b, 2026-10-11 build, untested).** RenderDoc is no longer needed: start the game through Steam, stand still at a spot, press **Home** (or menu > Lighting model > Take snapshot): beep, ~3 s of flicker (Fox / Legacy / Unified), log line 'snapshot written'. Spots: daytime shade under a roof / tent, Snake close up in the open. Then `python tools/snap_import.py` (agent).

**Lighting model A/B (ADR-0040 U1, 2026-10-10 build).** Start through Steam as usual. Insert > LIGHTING AND SHADOWS > Lighting model: switch Unified / Legacy (deprecated) in the same spot: (1) a day spot with shade near walls / under a roof, (2) Snake close up in sun and in shade, (3) a lamp-lit camp at night. Unified should give less doubled darkening in corners and less heavy bounce up close; 'Voxel band running' must say yes. Screenshots of each spot in both modes; I read the log myself.

**River v3 test, round 5 (2026-10-09 build).** Start the game through Steam as usual. Your settings are the new defaults (deformation 0.2, foam 0.8). 1) A fast river with rocks: drops and a little mist fly up where the current hits every rock (not only the few Fox placed), and splash at your legs when you wade; Fox's own spray is hidden (menu: "Hide Fox's spray"; note it also hides the mist at a waterfall's foot for now). 2) Sunny shallow water: a moving net of bright lines on the riverbed; under the bridge / on rock walls right above the water a fainter net of light, softer higher up. 3) Look along the river: the banks, cliffs and Snake show in the water ("Reflections of the scene"; "Sky in the reflections" = how much sky where nothing is found). 4) Water round a rock and your legs: smooth, no blocky outline (try "Surface deformation" higher to see it). 5) "Ripples (waves from bodies)": the waves from your legs, now on their own slider. 6) Round 6b, fine ripples: wade through calm water: rings should now spread out from each step and keep spreading after you stop, with light bands on the bed in sunlight; stand in a current: a V behind your legs ("Fine ripples" 6, "Fine ripples: how strongly legs make them"). 7) Spray: the drops at rocks and legs should now look like Fox's own spray (Fox's water-blob texture); it switches to that look once Fox has drawn any spray of its own in view (log: "took Fox's liquid particle look"); "Spray drawn with Fox's own liquid look" toggles it. Tell me what you see; I read the log myself.

**Load problems (2026-10-08, log read):** no crash and no error in 6 sessions, but the combine rate fell from 300 draws / 5 s (60 FPS) in the first session to 150-165 (about 31 FPS, vsync halving) in the later ones, same build. Fixed a NaN risk (combine drawn with no GI texture bound -> black). To isolate: (1) End key = all effects off: does loading/black go away? (2) set `[dlaa] enable = 0` and retry (DLAA jitter + float velocity hung level loads before); (3) Menu > Performance > Measure and send the list. Tell me which screen it was (title, loading, in-game) when it went black.

**Also in the 2026-10-08 build:** new menu layout; Water > Weather has 'Follow the game's weather' + a Test weather dropdown (Clear / Overcast / Rain / Storm, greyed while following); Water > 'Depth exaggeration' (2.0 default): look at Mother Base's legs from the side and from above, try 1 / 2 / 4.

**Test of the A5/A7-A9 build:** light shafts now follow Fox's fog: compare Afghanistan, Africa and Mother Base, a clear and a foggy/rainy moment, and night with the moon (your saved Strength 1.0 was kept; the new default is 2.0, try it). Menu > Light shafts: 'Follow Fox fog', 'Moonlight boost'. Shadows: look at where Snake's shadow meets a building/tree shadow (should now be blurred there). Send screenshots plus the Performance list.

**Test of the 2026-10-08 build (A1-A3):** (1) turn GI off in the menu: light shafts and water caustics must stay; turn shafts off: GI stays; Tonemap 'Fox': GI/shafts stay with Fox's curve. (2) press End: everything off / back on (beep). (3) Menu > Performance > Measure: send me the ms list with everything on, then each effect off.

**Test of 2026-10-07 build (soft sun shadows + light shafts), deployed.** Free roam, day, somewhere with trees or rocks and the sun in front of you; open the menu (Sun shadows / Light shafts sections): (1) Sun shadows: flip Soft / Fox / Copy of Fox, screenshot each from the same spot (Copy of Fox must look identical to Fox; Soft should soften shadow edges of tall things, keep contact edges sharp); try Softness 0 and 0.5. (2) Light shafts: face the sun with trees/rocks between you and it; On vs off, then Haze density 0.006. (3) Tell me the frame cost (F-key HUD or the menu) with both on vs both off. I read `mgsvcs_core.log` myself (expect lines `sun soft shadows compiled`, `light shafts compiled`, `light shafts ran`).

DLAA probe run (deployed 2026-10-06): start the game, go to free roam with Snake visible, stand still with the camera still for ~30 s (then walk a bit, then stand still again). Tell me how Snake/trees look (vibrating? smearing?), and whether F6 on/off differs. I read `mgsvcs_core.log` myself.

(older, water) 
Test (already deployed 2026-10-06): (1) river: Water > Rivers > 3D river debug "Flow map" should be green; Off, walk through water past rocks -> wakes / ripples; (2) caustics on riverbed + bridge/rock faces near water (Water > Caustics sliders); (3) rain: rings on water, Weather "Rain now" climbs; (4) Mother Base ocean: swell + gusts, F2 A/B. Screenshots; log is read directly.

## Next

**Side project, hitmarker (2026-10-13):** Lua recon done (`analysis/hitmarker_recon.md`), no sound. Next: IHHook 1.0.15.4 Lua address table, then offline shader preview, then a log-only Lua bridge.

Phase 6 step 1: logging launch to find the sky draw (draws after the combine on far-depth pixels, Sky_* precompute already known), its inputs (transmittance/inscatter LUTs, sun), and why it clips white near the sun.

**Parked (Phase 4.4):** DLAA (ADR-0024 amendment 2026-10-04). **Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Menu:** pulled forward (ADR-0028).
- [ ] River spray OFF by default (human 2026-10-09: still white glows with Fox's liquid shader on our drops, likely its inputs / lighting); Fox's own spray is back while ours is off. To debug in the emulator with a capture of our drops.

