# STATE

Last updated: 2026-10-06

## Current phase

**Phase 7 water: river v2 + unified plan (plan approved 2026-10-05, `~/.claude/plans/structured-orbiting-garden.md`)** — ADR-0031 + amendments, checklist below. 2026-10-06 overnight: flow-map root cause fixed (own input layout), caustics on everything near water, ocean weather/swell, rain rings; all awaiting in-game test.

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

## HUMAN ACTION REQUIRED

Test (already deployed 2026-10-06): (1) river: Water > Rivers > 3D river debug "Flow map" should be green; Off, walk through water past rocks -> wakes / ripples; (2) caustics on riverbed + bridge/rock faces near water (Water > Caustics sliders); (3) rain: rings on water, Weather "Rain now" climbs; (4) Mother Base ocean: swell + gusts, F2 A/B. Screenshots; log is read directly.

## Next

Phase 6 step 1: logging launch to find the sky draw (draws after the combine on far-depth pixels, Sky_* precompute already known), its inputs (transmittance/inscatter LUTs, sun), and why it clips white near the sun.

**Parked (Phase 4.4):** DLAA (ADR-0024 amendment 2026-10-04). **Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Menu:** pulled forward (ADR-0028).
