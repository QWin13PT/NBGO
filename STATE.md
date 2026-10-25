# STATE

Last updated: 2026-10-16 (clean-up: one line per thread). The full history up to this date, with every build, test and
amendment note, is kept in `docs/state_history/STATE_2026-10-16.md`. Read that before resuming a thread; add only short
lines here. Checkpoint tag: `checkpoint/2026-10-16-before-cleanup` (whole tree, one commit per area).

## Focus (agreed with the human 2026-10-16)

1. **Save everything** — DONE 2026-10-16: one commit per area + tag, this file rewritten, HUMAN ACTION pruned.
2. **One deploy, one test session** — deployed 2026-10-16 (rebuilt from b74b2db), card `tests/human/step2_checkpoint_card.md`, waiting for the human. One card, lighting items first, then the side projects' pending checks.
   Anything not reached stays off by default and gets parked.
3. **Lighting only** until the "Lighting v1" preset is frozen (ADR-0044 A2 -> A3 -> A4). Hair highlights, water
   reflections, clouds, DXR and the fate of soft shadows / shafts all depend on it.

Rule until Lighting v1: no new threads. Side projects only finish their pending tests, then park with a next-step line.

## Game / environment

Exe 1.0.15.4. IHHook on. **Never FOB.** GPU: **RTX 4060 Laptop** (human 2026-10-03) — DLSS SR/DLAA capable.
Launch through Steam as usual. Long ACC "stuck on loading" = LIKELY Konami's MB server sync, not the plugin
(FINDINGS "ACC deploy stall").

## Threads

Status: **DONE** (human verified, closed) · **PROVISIONAL** (works, may be replaced by the lighting rework) ·
**NEEDS TEST** (built + deployed, waits for the human) · **WIP** (being built) · **PARKED** (waits on something named) ·
**CLOSED** (replaced; code kept, archived per keep-old-work).

### Main track: lighting and air (ADR-0044)

| Thread | Status | Next step |
|---|---|---|
| One lighting system, plan A (A1 test card, A2 anchor, A3 wiring, A4 "Lighting v1") | DONE | **Lighting v1 FROZEN 2026-10-21** (ADR-0044 amendment): every switch in developer tools > LIGHTING V1 as ticked, code defaults = INI = the tested install; ENHANCED preset; GI RAY TRACED opt-in. Freeze card + re-tests 1-3 in `analysis/lighting_v1_progress.md`. Open after: dawn colour seam, R2b, casters behind the camera, near RT hybrid, perf pass |
| Lamp housing shadow on the wall (`local_light_ps`) | NEEDS TEST | Deployed (already in the 16:37 build; confirmed 2026-10-16): card A1 |
| Rain sky (`sky_overcast`, A3 step 1) | NEEDS TEST | Deployed: card A3 |
| Interior lift | NEEDS TEST | Deployed, off by default: A/B next to lamps (human chose "keep today's look" for interiors) |
| Ray sky light, DXR (ADR-0042) | DONE (sky light) | Ray sun / lamp shadows and bounce built, newer layers off by default; judged inside plan A |
| RTGI v2: screen probes + light memory v2 + contact rays (ADR-0042 RT stage, `analysis/rtgi_v2.md`) | DONE | Part of Lighting v1 (frozen 2026-10-21); v1 gather archived |
| RT stage R2a: ray-traced sun shadows past the shadow maps (`analysis/rt_sun_r2.md`) | DONE | Part of Lighting v1; far leaf share 0.5 + steady world-keyed rays (2026-10-21, truth 30 % sunlit, solid 2 %). Next: R2b exact leaf cut-outs, casters behind the camera (height map) |
| Night / dusk / flicker fixes, overnight 2026-10-20/21 (`analysis/rtgi_v2.md` 'In-game test 2') | DONE | Part of Lighting v1; plus the freeze card fixes 2026-10-21: game night sky behind our clouds, deck at the game's sky level, far backdrop darkened with the land (`mgsvcs_backdrop.h`) |
| Soft sun shadows + light shafts (ADR-0032/0034) | PROVISIONAL | Work in game (2026-10-08). Keep, absorb or replace: decided by the lighting rework |
| Volumetric clouds C2 (ADR-0030) | WIP | Human 2026-10-14: "glowing white blobs". Fix the look (shading, dark bases) inside A3 before anything uses clouds |
| Atmosphere state, plan C | PARKED | After Lighting v1 ("A before C", human 2026-10-14) |
| World state design (ADR-0044 amendment 2026-10-17, `analysis/world_state_research.md`) | NEEDS TEST (S0 deployed 2026-10-17 11:53) | Human: GAME look default, no cost cap yet, Africa rain + overcast first. **S0 built + deployed 2026-10-17** (one weather table, id 5 accepted, "world" log line; amendment (3)): human runs the photo-mode weather sweep (Africa, noon / 18:00 / 23:00), then I read the "world" log lines. Then S1 anchor, S2 rain combine copy. Recon R3 + R4 DONE 2026-10-17 (`analysis/rain_combine_distant_sun_recon.md`, FINDINGS Lighting): S2 and S5 build paths in ADR-0044 amendment 2026-10-17 (2) |
| Sky (Phase 6 recon, sky dome copy) | PARKED | Folds into A3 (model sky -> sky light) |
| Materials / BRDF | PARKED (GGX lobe ON) | GGX + skin dual lobe on by default since the Lighting v1 install (`[sun_brdf]`, never A/B'd on its own). Gap analysis 2026-10-22 (`analysis/materials.md`): biggest gap = reflection strength, now **ADR-0057 PROPOSED, amendments 1-2 2026-10-23 (no rays)**: environment BRDF weight with the reflection moved into the combine (E1), occlusion from the AO we have (E2a Frostbite; E2b bitmask cone only if needed), diffuse energy (E3), optional own SSR (E4) after E0; E0 offline measurement is the go / no-go. Waits on nothing: starts when the human picks it; then wet surfaces |
| Unified lighting U1 (ADR-0040) | CLOSED | Replaced by ADR-0044. The reference renderer + scores (`tools/ref_run.py`) stay in use |
| Voxel GI (ADR-0038/0039) | CLOSED | Archived by ADR-0044 (`[voxel_gi] rt_ao = 0`), code kept |

### Water (ADR-0031, ADR-0037)

| Thread | Status | Next step |
|---|---|---|
| River v3 approved core (the 9 Oct river + menu defaults) | DONE | — |
| River v3 new layers (model rivers, 2nd target, soft plants, bullets, rain, region look) + water menu | NEEDS TEST | Water > Rivers > "New layers": one at a time |
| River v3 in Afghanistan (Fox's other river shader build, ADR-0037 am. 25) | NEEDS TEST | Built 2026-10-17: the rivers there were never seen by river v3; check the log for `Fox's other build` and that the river reacts |
| Calm water: no wading foam on still water, crisper ripples, splash droplets (ADR-0037 am. 26) | NEEDS TEST | Built 2026-10-18; Water > Rivers > New layers > "Splash droplets" 2; calm Africa lake |
| Swirling flow (FluidNinja-style eddies behind rocks) + wet banks back (ADR-0037 am. 27) | NEEDS TEST | Built 2026-10-18, GPU test PASS (0.115 ms). Water > Rivers > New layers > "Swirling flow" 1 at a river with rocks in a current (Debug view Speed shows the eddies). Log: `river swirl ready`. Wet banks: the human's value 1 is the default since 2026-10-20 (no longer in New layers off); the V of small waves (am. 18) default 6 -> 0.5, the human's value |
| Our river look: reflections, sun on the ripples, refraction, depth colour (ADR-0037 am. 28) | NEEDS TEST | Built 2026-10-18, first test the same day: sun highlight showed through mountains -> fixed in am. 30 (reflected ray + raw shadow). Water > Rivers > "Our river look" first in the menu, flip against Fox's |
| Fine ripples v2: 2 cm grid near Snake + 8 cm far grid (~18 m), bounce off rocks / banks / standing legs, bullet craters (ADR-0037 am. 29) | NEEDS TEST | First test 2026-10-18: bullet ripples were square -> one round crater per impact (am. 30, ripple test "impact" PASS). GPU ~2.2 ms (over budget, optimise after the verdict) |
| River fixes after the first test (ADR-0037 am. 30): round bullet rings, sun behind mountains, caustics under 0.5, water menu rebuilt, Afghanistan flicker | NEEDS TEST | Built + deployed 2026-10-18 23:10, tests PASS. Afghanistan 2026-10-19: the frame clock now matches the game's frames (log "river passes (5 s)": river frames = combine frames), but the human still saw the water go back and forth -> am. 32 |
| Ripples take a new pattern every cycle (ADR-0037 am. 32): the "back and forth" in the reflections | NEEDS TEST | Built + deployed 2026-10-19 09:01, emulator PASS (`tests/emu/run_river_cycle.bat`: the old pattern looped every 2 s, the new one does not, no pop). On by default (`[water] river3_flow_jump = 1`); Water > Rivers > "New ripple pattern every cycle" flips it to compare |
| Travelling foam: bubble rafts carried by the current (ADR-0037 am. 33) | NEEDS TEST | Built + deployed 2026-10-19, foam test + look emulator PASS (`captures/results/foam_*_45s.png`). New layer, off: Water > Rivers > New layers > "Travelling foam" = 1 (best with Swirling flow) at rapids or a rock in a current; log `river foam rafts (5 s)` |
| Mud stirred up from the bed when wading (ADR-0037 am. 34) | DONE (0.10) | Built + deployed 2026-10-19, mud test + look emulator PASS (`captures/results/mud_*_40s.png`). New layer, off: Water > Rivers > New layers > "Mud stirred up when wading" = 1; wade slowly in calm shallow water (Africa: strongest), then across a current |
| 2026-10-24 round: in-water shadow volume (the double shadow), one ring per shot, per-pixel rain rings, murkier Africa water, mud 0.10 approved; dev menu Water cleanup (ADR-0037 am. 36-37) | NEEDS TEST | Deployed 2026-10-24. Calm Africa lake: Snake's shadow single; one shot = one ring; rain at a distance |
| River surface cost (~8 ms; ADR-0037 am. 39) | NEEDS TEST | Deployed 2026-10-24: two cheap cuts + Water > "Measure the river's cost" (stand still at a river ~20 s; log `river cost test`) -> pick the next cut |
| Ray-traced reflections from the water: RT stage R1 for the sea and rivers (ADR-0037 am. 35) | NOW TESTING | Built 2026-10-19, deployed 2026-10-20, offline matching test PASS (`tests/rt/run_rt_water_read.bat`); committed 2026-10-21 on top of R1 (fd23bcb). 2026-10-20: the human saw screen space only - the water's own switch was off; now the water follows R1 (`rt_reflections` default 1 = opt-out), deployed 2026-10-20 (deployed INI: rt_reflections 1, river3_wet 1.0, river3_v_wakes 0.5), untested. Needs Lighting > R1 "Ray-traced reflections" on (Global illumination: RAY TRACED); log `RT water rays (10 s)` |
| Under water in photo mode (ADR-0037 am. 31) | NEEDS TEST | Built + deployed 2026-10-18 23:10 (new layer, `[water] underwater_photo = 0`). Water > "Under water view (photo mode)", then take the photo camera below a river or the sea; log `underwater view drawn at the grade` |
| 2026-10-11 builds (shader cache, ocean timing + presets, one SSR march, water shadows) | NEEDS TEST | Two launches for the cache log; Mother Base reflections; shadow edge on the water |
| Water reflection chain (review item R: SSR -> voxel -> real sky, blocked rays; ADR-0037 am. 24) | NEEDS TEST | Built 2026-10-16 (human: "do it" before Lighting v1). Water > Rivers > New layers > "Reflection chain", then View 10 to see which link answers; open river with sky in view vs under a cliff / bridge. DXR link reserved |
| River spray | PARKED | Off by default; white glows with Fox's liquid shader |

### Image and post

| Thread | Status | Next step |
|---|---|---|
| Film print + FILTERS (80s MOVIE, E3 2013) (ADR-0047) | DONE | 80s human 2026-10-14, E3 2013 human 2026-10-16. Optional: F4 damage overlay (needs a capture while hurt) |
| Tonemap, grade v1, GTAO, SMAA, DLAA, Phase 4/5 gates | DONE | DLAA leftovers (dither rotation off) parked |
| Cutscene lens (ADR-0050) | NEEDS TEST | A/B in a close-up cutscene |
| Photo-mode DOF pass (ADR-0055) | NEEDS TEST | **v2 deployed 2026-10-21 (CinematicDOF port, before Fox's bloom; Lens type SPHERICAL / ANAMORPHIC, Real highlights; offline GPU test run_photo_cdof_emu: clean round / oval / hexagonal bokeh, ~12 ms STANDARD, ~67 ms HIGH at 1080p).** v1 (archived, `[photo] dof_v1 = 1`) built + deployed 2026-10-21: CAMERA SETTINGS > Depth of field > Lens blur PHOTO (off by default) replaces Fox's DOF_0_ImageBlend; bokeh brightness, blades, max blur, quality. Log `photo dof: lens blur compiled` and every 5 s the ImageBlend / scatter draw counts (gate 1). Offline: tests/emu/photo_dof_preview.py on the campfire capture |
| Quality bloom (ADR-0021), screen-space sun shadows (ADR-0015) | PARKED | Shelved by ADR |

### Menu and side projects

| Thread | Status | Next step |
|---|---|---|
| End-user menu (Insert, ADR-0044 step A) | DONE | Menu font (game's FFNT): NEEDS TEST |
| Hitmarker (ADR-0046) | DONE, CLOSED 2026-10-22 (human: "tested hitmarker, it works well, call it done") | None. Not pursued: tranquilizer hits never seen in a log (non-lethal knock-outs show blue through `Unconscious`, LIKELY) |
| **Grass (ADR-0065, WIP)**: our grass anchored to Fox's copies (human 2026-10-25: "more lush foliage ... like mgs delta") | ARCHIVED 2026-10-25 (human: "not now"): G1 ran clean in game on the 2nd test; off, out of the menu, developer tools > Archived: grass | Offline: ground field + placement rules, researched Africa species table (`analysis/africa_grass_species.md`, 7 grasses + 3 understory), Fox's cards kept as the ground cover, near card fade (tests/emu/run_grass_place_emu.bat, rules off = Fox-exact). In game (`mgsvcs_grass.h`): WORLD > Grass (WIP) OFF / PLACED / PLANTS; plant pass on the immediate context between Fox's grass and terrain command lists; first switch-on compiles ~6 s of shaders. To resume: ADR-0065 amendment 6 (near-camera colour, leaves at the lens, then shadows / motion vectors / stepping / water / presets) |
| Footprints and tracks (ADR-0043, ADR-0051) | PARKED 2026-10-17 | Prints, road mask, real depth (tessellation), contact from below VERIFIED in game; sand prints keep the sand colour. Grass bend ARCHIVED (off). Untested when resumed: ground types / mud (off by default). Ideas for later: explosion craters + scorch (needs a capture of an explosion first), wet prints, dust puffs |
| Ground relief (ADR-0054) | TESTED 2026-10-21 (amendment 4, human: "looks better") | TESSELLATION = real geometry for the big shapes + a parallax march for the detail finer than the triangles (`relief_tess_detail`, developer tools checkbox for A/B); POM stays its own option. Read-backs fixed (7b19461): centred bumps (lift) and the atlas fingerprints work in game for the first time (log: sigma 0.8-3.1 texels). River pebbles were NOT under road decals (road-mask log: 0 % flattened near the camera). Open: GPU cost of the detail march not measured; no `Fox rewrote atlas layer(s)` seen yet. Menu: WORLD > Ground detail. Rocks (models): separate thread (proposed) |
| Wall relief (ADR-0062) | W1 + W2 b8e4466, W1b + W3 3cb0dd1; W4 + W5 menu row BUILT and DEPLOYED 2026-10-24, works in game | POM on the brick / stone / plaster walls the human picked from a scan of the game's normal maps (74), recognised at their first draw by a GPU read-back of the normal map's 16-wide mip. W3: Fox's own shader source, taken from its bytecode at runtime, rebuilds the six wall shaders bit for bit. W4: the march pasted into Fox's parallax node (wall_relief_march.hlsli), heights built per texture at its first draw, the patched shader bound only on listed walls; a lock re-entry that froze the first W1b launch fixed (amendment 4). Menu: WORLD > 3D Walls (WIP), off by default; developer tools: WALL RELIEF (WIP) header near the top. Next: the human's look verdict and slider values, frame time, _nc |
| Ridgeback buddy | WIP | D-Dog swap WORKS. B2 ears + names: NEEDS TEST (swap B1 -> B2 in SnakeBite), pick the portrait. Then the BATTLE_GEAR slot spike for a true 2nd dog (after Lighting v1) |
| Motorcycle | WIP | Rideable + extra bike spawn VERIFIED (Africa). Afghanistan check, HUD icon: NEEDS TEST. Engine sound on hold (no speakers, needs X2_mod) |
| Snake's hair (ADR-0048/0049/0052) | ARCHIVED 2026-10-17 | Lit strands in game did not work well (blond / scalp outdoors, nothing in the helicopter). `[hair] enable = 0`, developer tools > Hair (archived) only. Plan: analysis/hair_strands_plan.md |
| Photo mode (ADR-0045 P4 + P5) | NEEDS TEST | Deployed 2026-10-21 with: accordion panel; game HUD hidden in photo mode (Lua TppUiStatusManager, UI_STATUS_TYPE_ALL except PauseMenu, UnsetStatus on leave; IMAGE > Hide game HUD, on; hitmarker hidden too; run_photolua_emu 20/20); animated aperture iris icon. Accordion: CAMERA / CAMERA SETTINGS / IMAGE / TIME AND WEATHER, one open at a time, game-style headers, fixed width. | P4: Lua pause, filters, crop, grid, roll. P5 (deployed 2026-10-20): left-click the picture = focus there (depth readback), DOF focal length follows the zoom (35 mm equiv. from m_projection, "Lens follows zoom"), log `photo: view = N mm lens`. Hi-res capture: options given to the human, not built. P5b (deployed 10:01 2026-10-21; human: Focal length did not zoom = my steering bug, fixed in P5c: Fox zoom = mm / 1.777 measured per session, DOF gets Fox units; P5c deployed 2026-10-21 with ADR-0055): wheel = move speed; CAMERA SETTINGS section = Focal length in mm (steers Fox's zoom to the measured lens; offline sim converges both ways), Exposure (EV on the combine factor), DOF (uses the view's focal length) |
| ACC deploy stall | PARKED | LIKELY Konami's server. Worktree sessions hold the tools; never force or skip the sync |
| Landing page (website/) | PARKED | Docs only |

## HUMAN ACTION REQUIRED

**Step 2 test session (deployed 2026-10-16).** Card: `tests/human/step2_checkpoint_card.md`. Order:
lamp shadow + rain sky + interior lift -> clouds on/off -> water new layers one at a time -> cutscene lens ->
footprints (grass, contact from below, ground types) -> Ridgeback B2 -> bike icon / Afghanistan -> photo mode -> menu
font. Older test lists (water rounds of 6-11 Oct, DLAA probes, Unified vs Legacy, voxel builds) are superseded; their
text is in `docs/state_history/STATE_2026-10-16.md`.

## Next

1. Lighting v1 frozen 2026-10-21: commit (R1 alone first for the water session, then the rest, own hunks only).
2. After the freeze (human picks): dawn colour seam, R2b leaf cut-outs, casters behind the camera, near RT shadow hybrid,
   reflections from the light memory, performance pass; plan C (atmosphere) and materials were waiting on Lighting v1.
