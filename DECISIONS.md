# DECISIONS

Architecture Decision Records. Newest first.

---

## ADR-0037 — River v3: a terrain-aware river (Fox heightmap bed, projected flow, wave perturbation) on Fox's own tessellated river meshes

**Status:** proposed (human 2026-10-08: "a new river system like RDR2 / Crimson Desert, water that interacts with shore, rocks, grass, player, waterfall, gunfire; tessellated river or shallow water equation, do what you think is best; flow faster/slower with terrain and obstacles; colour/properties by location, Afghanistan or Africa"); R1 in progress
**Date:** 2026-10-08
**Phase:** 7 (ADR-0035 C3 "Rivers restart" + C4 caustics). Supersedes the river parts of ADR-0031 amendments 2-3 (W9 simulation, field "river mode"); the ocean is untouched.

### Why the previous river failed (evidence, not opinion)

Human verdict on v2: "the foam reacts but there is no 3D deformation and it is not better than Fox". Reading our code and the captures:

1. **Everything was inferred from screen space.** Bed = what the depth buffer happened to see, shore = guessed from depth bands, obstacles = "geometry near the surface". The last in-game river log (2026-10-06) shows `0 over river, 0 obstacle` while the flow map held 21 949 river texels: the chain broke at its first link and nothing downstream could move.
2. **Three overlapping mechanisms** (flow map, interaction field "river mode", W9 shallow-water solver), each with its own guesses; none drove the *visible* geometry strongly: the 3D surface was 0.12 m of noise amplitude plus a field bump, hidden under Fox's uniform normal-map scroll.
3. **The flow itself was never measured.** The flow-map pass assumes "flow = along the mesh u axis, 1 m/s". FINDINGS (River v3 recon): the mesh UVs are not aligned with the channel; Fox's direction is the uv-space scroll vector of `cPSMaterial[0]`.
4. **A full nonlinear shallow-water solve needs a perfect bathymetry** and produced the "foam sheets" (small bed errors become spurious pressure gradients). Rivers here are 0.1-0.4 m deep, so every error is large relative to the depth.

### What we now know (VERIFIED, FINDINGS "River v3 recon")

- **Fox's terrain is a heightmap we can read**: the terrain VS (`NewTerrain_Depth_vs`, hash `d5c49820e663fd0e`, same on Afghanistan and Africa) fetches heights from a 1024x2048 R16 atlas through a 128x128 tile table (2 m grid, 64 m tiles). Our port of its math matches the depth buffer: **82 % of pixels within 10 cm, 99.9 % within 2 m**. The riverbed, banks and valley are all in it.
- `depth - terrain` isolates what the heightmap does not contain: **boulders, Snake and NPCs, tree trunks, grass**. That is exactly the obstacle / body set a river needs, with no heuristic depth bands.
- **The shore is exact**: wet = `river polygon surface - terrain > 0`. Fox's flat polygons extend under the banks (36 % of the area in the measured reach); the heightmap clips them.
- The flat reach is **~0.2 m deep, almost no bed relief**: speed variation must come from the banks, the obstacles and the reach slope (cascades), not from bed relief. Prototype on the real data (numpy; moves to `tests/river_flow_ref.py` in R1): an authored 1.0 m/s flow projected around the real boulders and banks gives speeds from p5 0.17 to p95 1.17 m/s over the fluid cells (slow behind and between the boulders, fast through the neck and along the banks; a minimum depth and a bank taper are still needed, banks reach 7 m/s without them), divergence 0.48 -> 0.02. On a synthetic 5-cell rock in a channel: 1.00 far upstream, 1.16 beside, 0.41 in front, 0.59 behind.

### Decision

**Tessellation or shallow-water equations? Both, with different jobs, and not the full nonlinear solver.**

- *Display* = Fox's own river meshes, tessellated and displaced (hull + domain shader, already working in-game). Coverage, UVs, TBN, fog, refraction stay Fox's; no seams, no guessing where water is.
- *Physics* = two cheap, stable layers on a world-anchored toroidal grid around the camera (256 x 256 at 0.5 m = 128 m; waves 512 x 512 at 0.25 m later):
  1. **Steady flow** (depth-aware continuity): authored discharge `q* = H * u_fox` is projected to be divergence free with solid walls at banks and obstacles (Poisson, warm-started red-black Gauss-Seidel, screened with a small leak so cut-off pockets stay solvable). Speed rises in constrictions and shallows, drops in pools and in the wake behind rocks (wake mask added, potential flow has none), tapers near the banks, scales with the reach slope (Manning-style, from the heightmap). Froude number `Fr = |u|/sqrt(g H)` comes out of it.
  2. **Wave perturbation** (linear shallow water about that flow: `eta'`, `u'`, advected by `u`, wave speed `sqrt(g H)`, damped): wakes, rings, bow waves, shore reflection. Sources below. The linear form has an exact rest state, so bed noise cannot create flow (the failure of the nonlinear solve).
- *Displacement* = Bernoulli surface (`(u0^2 - |u|^2)/2g`, art-scaled: bulge in front of rocks, trough beside them) + wave perturbation + Froude-driven flow-aligned chop (rapids rough, pools glassy). Normals follow (Fox's PS lights through our tilted tangent frame).
- *Shading* beyond Fox's PS is **additive** (an extra pass with our own PS: foam, shore line, contact rings), not a rewrite; a Fox-exact PS copy (verified in the emulator, like the sun pass) comes later only if flow-following normal maps need it.
- *Measured flow*: Fox's scroll rate per material (offset history, as in v1) replaces the "1 m/s along u" guess; it gives direction and speed, mapped to world by the mesh's dP/du, dP/dv.

**Interaction sources** (all feed the wave layer or the flow walls):

| What | Source | Status |
|---|---|---|
| Shore | heightmap shoreline (exact), shallow-water speed-up, shore foam + wet line | R1/R3 |
| Rocks, logs, piers | `depth - terrain` above the surface, persistent (static) | R1 |
| Grass / reeds / thin props | contact rings and foam at depth intersections in the PS (cheap); no flow walls (too thin, too noisy) | R3 |
| Player, NPCs, animals, vehicles | the same mask when moving: change of footprint = displacement source (leading edge pushes, trailing edge pulls) | R2 |
| Waterfall | steep river-mesh triangles (the flow-map pass already drops them) = inflow line at the plunge pool: foam, turbulence, spray | R4 |
| Gunfire, grenades, splashes | **HYPOTHESIS:** Fox's own screen-space ripple texture (t6, 512x288; verified: one ring at Snake's feet) and its `Liquid2Final` splash particles mark the events; tap them as impulse positions. Needs recon with a shot captured | R5 |
| Rain | drop impulses (exists in the ocean code, reuse) | R2 |

**Location look (Afghanistan vs Africa):** a *water profile* (absorption/turbidity/scatter colour, foam amount and whiteness, chop, flow multiplier, algae/sediment tint) applied on top of Fox's own per-river colours, so each river keeps its authored character. Selection: menu override, auto by region. **HYPOTHESIS (unverified):** region from the game's location variable; fallback = a fingerprint of the terrain atlas / map extent measured at runtime (both maps load their own atlas and constants). R6; the terrain constants read in R1 are a free first signal and will be logged for both maps.

### Milestones and gates (each with offline verification first, in-game test last)

| # | Work | Gate |
|---|---|---|
| R0 | Recon: terrain heightmap, river polygons, ripple texture, flow prototype | **done 2026-10-08** (FINDINGS, `tools/terrain_height.py`) |
| R1 | Terrain capture in the plugin + bed pass (HLSL port vs numpy), obstacles from `depth - terrain`, steady flow solver, measured scroll rate, debug views (bed, depth, obstacles, speed, Froude), DS displacement from the solution | HLSL bed == numpy within 1 cm; GPU solver test on the real data reproduces the prototype; in-game log self-check "terrain agrees with depth >= 80 %" on both maps; debug views look right |
| R2 | Wave perturbation + sources (moving bodies, rain), wakes visible | wake behind Snake, rings from rain, stable 10 min, no NaN |
| R3 | Foam / shore / contact pass (additive PS), wet line, caustics hookup | A/B vs Fox: rocks and shore read as interacting |
| R4 | Waterfall inflow + plunge pool, cascade foam, spray from the ocean code | Africa waterfall capture + in-game |
| R5 | Gunfire/splash taps (recon first) | a shot into the river makes rings |
| R6 | Water profiles + region detection + menu | Afghanistan vs Africa visibly different, switchable |
| R7 | Cost, edge cases (pause, cutscene, NVG, night, underwater camera), defaults | `bench_report.md` numbers, budget below |

### Budget (target, to be measured in the profiler, never claimed before)

Rivers only cost when a river is in view. Targets at 1440p: bed 0.02 ms, obstacles 0.05, flow solve (12 iterations/frame, warm start) 0.15, waves 0.15, DS tessellation as today, extra pass 0.2: about 0.6 ms, inside the 0.7 ms water budget (`40-testing.mdc`).

### Risks

- Terrain constants and textures are captured from Fox's bound resources at a terrain draw (copy at draw time, same pattern as the ocean's sea-level copy): if Fox rebinds differently in some mode the bed is empty; fallback = the old depth-observed bed (W9 code stays, off). Runtime self-check against the depth buffer logs the agreement.
- Tile table / atlas stream while moving: we read the live resources every frame (no stale copy), the grid snaps cleanly.
- The authored flow direction depends on the scroll measurement; if a material's offsets wrap or reset the direction drops out for a frame (history validity checks, as v1).
- Obstacle mask includes grass and Snake: grass is filtered by persistence + minimum footprint, Snake is a body (R2), not a wall.
- Concurrent work: another session edits `mgsvcs_core.cpp` / `DECISIONS.md` (lighting). River v3 lives in new files (`mgsvcs_river.h`, `river_*.hlsl`, `tests/river_*`) with minimal call sites in `mgsvcs_water.h`.

### Rejected

Full nonlinear SWE (above); a second top-down terrain render (not needed: the heightmap is a texture); Fox PS copy as step one (large, and the additive pass gets the visible interaction sooner).

### Amendment 2026-10-08 (after the frame-emulator check) — the surface is shown per pixel, not by vertex displacement

The R1 pieces (terrain bed, obstacles, projected flow, Froude / Bernoulli) are verified against an independent numpy reference on the real capture (`tests/run_river_test.bat`) and the domain shader's own lookups are exact (compute probe, 0 errors). But the frame emulator showed that **vertex displacement of Fox's river polygons cannot display any of it**: the flat reach is one 441 x 771 m polygon, tessellation tops out at 32-64 segments per edge, so near-camera vertices are 7-12 m apart on a 30 m channel (FINDINGS "River v3 recon"). Changes to the decision:

- *Display* = a **per-pixel pass with our own pixel shader over Fox's own mesh** (`river3_overlay_ps.hlsl`: same VS, premultiplied blend and depth state as Fox's draw, our PS reads the solution per pixel). Today it carries the debug views (depth, solved flow with moving chevrons, Froude, cell kinds, Bernoulli, Fox's measured flow); foam, the shore line, contact rings and flow-following ripples go in the same pass (R3), and a Fox-exact PS copy stays the route if Fox's own scrolling normal maps have to follow the solved flow.
- The v3 domain shader stays but is **opt-in** (`river3_displacement`, default 0). Real geometric displacement would need adaptive pre-subdivision of Fox's triangles (a compute pass splitting triangles near the camera, then Fox's VS + hull/domain on the small pieces): not built, only worth it if the shaded result lacks silhouette changes.
- v3 is **additive in this first build**: the v2 depth-band field keeps running; v3 changes only what the flow-map pass writes (Fox's measured scroll instead of the guessed axis) and adds the solver + views.
- Verification chain used (keep for later steps): numpy reference -> HLSL on the GPU with the real capture inputs -> domain/pixel shader probes -> frame emulator on Fox's captured draws -> in-game log counters (`river v3` lines: terrain check, cell counts, scroll rates).

### Amendment 2026-10-08 (2) — after the first in-game round: foam look by default, v3 independent of the v2 tessellation, one clear menu

Human, first round: "I don't see Menu (Insert) > Water > Rivers > River v3 view. Also it seems like the river is exactly the same as the Fox one. And there's a mix of rivers techs in there, not sure if outdated or not." Causes (FINDINGS "River v3 foam round"): NUL bytes in the combo strings, nothing drawn with the view Off, and v3 only ran inside the v2 "3D river surface" branch. Changes:

- **Foam** (R3, first half): `river_foam_cs.hlsl` keeps a persistent 256 x 256 foam amount on the solver's world grid. Per frame: semi-Lagrangian advection by the solved flow, decay (`river3_foam_decay` 3 s, 1.8x slower in dead water), sources = obstacle contact (strong), rapids (Froude above 0.75), shore (weight `river3_foam_shore` 0.25: human 2026-10-05, "foam should only appear where water hits a hard surface"). The overlay PS draws it as lace (flow-carried two-phase noise cut at a threshold that falls with the amount), lit like Fox's river (sun, cascade shadow, hemisphere ambient, fog, display gamma), plus streaks along fast water. Fox's own shading stays underneath untouched.
- **Independence:** `water_river3d_draw` now also runs with `river_3d = 0`: Fox's draw exactly as Fox issues it, flow map and solver as before, then the overlay. The v2 tessellated path runs only when its switch is on. `river_3d` default is now 0 (v2 is outdated: Fox's polygons are too coarse for its waves).
- **Menu:** River v3 on top with its own sliders; v1 (our river shading), v2 (3D river surface) and v1b (shallow-water simulation) moved under a collapsed "Old river experiments (outdated)". Debug views are now 0 = the look, 1-7 views (7 = foam amount), 8-12 developer tests.
- **Still open for R3:** the per-pixel shore line from the depth buffer, rings where Snake enters the water (R2), waterfall (R4). Flow-following of Fox's own ripples still needs a copy of Fox's PS (unchanged route).
- **ADR numbering:** another session also wrote an ADR-0037 (voxel GI) in the working tree. This ADR was committed first; the other one should be renumbered.

### Amendment 2026-10-08 (3) — the surface itself reacts: exact port of Fox's river pixel shader, flow-following ripples, deformation, wave field

Human, after the foam-only build: "that's the main part from our initial proposal, the deformation / interaction". Right: foam is garnish. The decision (FINDINGS "River v3 surface round"):

- **Our own pixel shader for Fox's main-view river surface** (`river3_surface_ps.hlsl`), but as a **verified exact port** of Fox's `ac5c`, not our old v1 shader (which was never Fox-faithful). With v3 off it matches Fox's frame within 1/255 (`tests/emu/run_river3_surface.bat`), so "Fox's water + our changes" is true by construction. Other river families stay Fox's. `river3_surface = 0` returns to Fox's shader plus the foam overlay.
- **Changes on top of the port:** (1) the two scrolling normal layers are carried by the SOLVED flow (two-phase flow map, velocity in uv units from the screen derivatives), blended with Fox's drift by `river3_flow_follow`; (2) a macro slope = gradient of (Bernoulli surface + wave field) x `river3_slope` tilts the normal before Fox's distortion / reflection / lighting code uses it (that is where the visible reaction comes from: bed refraction shifts, reflections bend); (3) foam lace composited over the water, lit like it.
- **Wave field** (`river_wave_cs.hlsl`, 256 x 256 on the solver grid, ping-pong RGBA16F): wave equation with c = sqrt(g depth), advected by the flow, reflecting at banks and obstacles, damped and relaxed; driven by bodies entering or leaving cells next to water (only cells observed in both frames count, so a rock the camera sees for the first time makes no wave). `tests/run_wave_test.bat` checks stability and settling.
- **Rejected for now:** real geometry displacement (needs our own mesh from a river attribute map); streaks (off by default); using Fox's ripple texture or splash particles as sources for gunfire / rain (recon first).
- **Next:** in-game test; then rain and gunfire taps, the per-pixel shore line, the waterfall, region profiles.

### Amendment 2026-10-08 (4) — after the Afghanistan test: impact-only foam, waterline contact waves on a fine grid, ghost-proof obstacles, a lighter river

Human: foam too high (only where water impacts something, and carried a bit further), the deformation leaves a trail instead of following the player, the deformation of the player is a square instead of following the legs, performance too heavy, the water shader can be improved. Causes in FINDINGS "River v3 round 3". Changes:

- **Obstacles:** a prop is forgotten after three frames in which the camera sees something that is not a prop there (the ground *or a rock bed*: no longer "within 12 cm of the heightmap"); it becomes an OBSTACLE only after it has reached the water surface in about 2 s of observation (an average, `w > 0.7`; a rock counts at first sight, a wading body never does while it moves) and only up to 0.9 m above the water (legs, not torso). A prop that does not reach the surface no longer counts as there at all (Afghanistan: the bed read as a prop).
- **Waves** run on a **0.25 m grid** (512 x 512) and are driven by the **change of waterline contact** (depth pixels 3-50 cm above the surface, independent of the heightmap): a soft footprint minus its 0.3 s average pushes the water up where a leg arrives and down where it leaves. They drift with only 0.3 x the current and die in about a second: the disturbance moves with the legs. Static rocks make no waves.
- **Foam** only from impacts (authored flow into an obstacle face, head-on weighted) and from the wave field's activity (bodies), carried by the flow with the trail capped at about 3 m (decay 1.2 s). No rapids, no bank, shore off by default.
- **Cost:** the v2 interaction field no longer runs while v3 is active; the scroll bookkeeping moved from every pixel of the flow pass to one compute thread per river draw, log counters to one pixel in 64; the surface pixel shader reads one prepared fine surface map (tilt, water fraction, foam: `river_surf_cs.hlsl`) and the flow with two hardware-filtered fetches instead of about 50 loads; red / black solver sweeps use two prepared constant buffers; 8 solver iterations by default. The plugin now measures its own GPU time (`river v3 gpu` in the log).
- **Defaults:** slope gain 6, wake 0.25, wave damping 1.2, foam lasts 1.2 s, shore foam 0, streaks 0.
- **Not decided:** what "the water shader can be improved" should mean (the exact port of Fox's shader is the safe base for changes; options: clarity / depth colour, reflections and sun glints, wave detail, region colours).

### Amendment 2026-10-09 (5) — the player hits the water like a rock, Fox's splashes everywhere, caustics stay near the water, reflections

Human (after round 3): reducing deformation and foam "looks way better", but: reflected caustics are too strong, badly formed and reach too high (rivers and sea); Fox shows splashes at only some rocks: remove those and splash procedurally at every obstacle; the player should impact the water like rocks do, at once; is the river different between locations; take lighting into account. Changes:

- **Contact acts at once:** the same frame's waterline contact makes a steady bow height (water piles up on the upstream side of a leg, dips downstream: `river_wave_cs.hlsl` u1, summed into the surface map) and an impact activity (the current running into the contact) that feeds the foam. A body standing still becomes a solver obstacle only after ~5 s.
- **Fox's splashes everywhere:** inside the v3 window the surface shader replaces the authored mask of Fox's second material (its whitewater) with river v3's impact foam (`river3_whitewater = 1`): Fox's own texture, colour, transparency and reflection, at every rock and at the legs; the lace is only the fallback. Waterfall sheets (`e6fc`) stay Fox's.
- **Reflected caustics** (`CaReflected` in `water_caustics.hlsli`): capped focusing distance, contrast and intensity fading with height, gone at 3.5 m (river) / 10 m (sea), 0.7 x.
- **Lighting:** screen-space reflections of the lit frame (banks, rocks, Snake, lamps) over Fox's cubemap, smoothed normal, faded at screen edges and beyond 80-120 m (`river3_reflections`, 0.8). Local lights on the water, GI on foam: with the lighting work (other session).
- **Locations:** Fox's per-river materials already differ (Africa brown / slow, Afghanistan green-grey / fast); river v3 itself is the same everywhere. The log now prints Fox's terrain constants of the map (`river v3 terrain map`) to tell the maps apart; region profiles (colour, clarity, foam) wait for the human's choice of what the water look should change.

### Amendment 2026-10-09 (6) — caustics and reflections that show, our spray at every rock, smooth contours, ripples on their own

Human (after round 4): with deformation 0.2, wake 0.2, foam 0.8 it is "much more natural"; caustics and reflections don't work; the splashes meant were Fox's spray droplets, placed at a few rocks only: remove them and throw spray procedurally at every obstacle; the waves contouring a rock could be smoother; how about ripples. Changes:

- **Defaults:** deformation 0.2, foam 0.8 (the human's settings).
- **Caustics** (`water_caustics.hlsli`): narrow-band waves (`CaWaveNet`) instead of broadband ripple noise for rivers, held just short of focus so they stay a net; under water sharp from ~0.3 m of water, above water from ~0.4 m up, softer with height, gone at 5 m (sea: 8 m, the FFT waves, net x 1.5); the reflected net x 3 over physics (at a high sun the physical lines vanish on a lit rock).
- **Reflections** (`river3_surface_ps.hlsl`): march to 80 m in 24 steps with bisection and a "gap closes" hit test; added reflection weight = Fresnel (F0 0.02) minus Fox's own (rate x Fox's Fresnel), x `river3_reflections`; on a miss Fox's sky picture x `river3_reflect_sky` (0.35); none on foam or steep sheets.
- **Spray** (`river_spray_cs.hlsl`, new): one thread per coarse cell; a water cell beside an obstacle throws drops (and mist for hard hits) in proportion to the free stream into that face above 0.6 m/s; bodies by the wave field's activity; into the ocean's spray particles (the two never run at the same place), moved by `water_spray_cs` (dies on falling back to the river level it carries in `info.w`), drawn with `water_spray_ps` `MGSVCS_SPRAY_RIVER` (Fox's river sun / sky / fog / shadow, no tonemap) after the last main-view river piece. Fox's liquid particles are hidden while ours runs (`river3_hide_fox_spray`, default 1): that also hides Fox's waterfall-foot mist (same shaders) until our waterfall step.
- **Contours** (`river_surf_cs.hlsl`, `river3_surface_ps.hlsl`): the Bernoulli field's gradient from a cubic B-spline over 4 x 4 coarse cells, Sobel gradients of the fine wave / bow fields, the surface map read through a B-spline in the pixel shader: no grid facets around rocks and legs.
- **Ripples:** the waves' tilt has its own strength (`river3_ripples`, 1), apart from the macro deformation (rocks, legs). The wave grid is 0.25 m: rings of 0.5 m and longer; centimetre ripples (around a leg standing still, rain, bullets) need a finer grid around the player: proposed next.

### Amendment 2026-10-09 (7) — fine ripples round the player

Human: "follow the next step for ripples". `river_ripple_cs.hlsl` (new), three passes a frame after the coarse flow: `mask_main` (this frame's 4 cm waterline contact from `obs_main` u4, 3 x 3 smoothed), `advect_main` (the ripples carried by the solved current at full speed: semi-Lagrangian with a Catmull-Rom read clamped to the four nearest values, since a bilinear read erases ripples a few cells long within frames), `wave_main` (wave equation, 9-point Laplacian so rings stay round; the source moves the water level by the contact's change against its 0.15 s background plus the current running into the contact; dry cells hold still water). 512 x 512 x 4 cm, toroidal, every texel stamped with its 20.48 m world tile. Drawn by `river3_surface_ps.hlsl` (t21) as normal detail, faded beyond 9 m and where a pixel covers more than ~4 cm. `river3_fine_ripples` (normal gain 1.5, 0 = off), `river3_fine_source` (1). Rain already ripples through Fox's own screen-space ripple texture; bullet hits need recon of Fox's hit effects first.

### Amendment 2026-10-09 (8) — rings that spread and show, our spray drawn with Fox's own look

Human (after round 6): "rings do not spread"; "the spray vfx effect does not match the Fox one". Changes:

- **Ripples, two layers** (`river_ripple_cs.hlsl`): a short slow layer (0.35 m/s) and a longer fast one (0.7 m/s, 60 % of the source): real ripples are dispersive and a wader outruns the slow ones; the source acts in the frame the legs' outline changes (12 mm of level per full change). State (hA, vA, hB, vB) + meta (last mask, stamp).
- **Ripples, visible** (`river3_surface_ps.hlsl`): tilt x `river3_fine_ripples` (6) with a soft cap at 0.4, a little extra refraction and the rings' light on the bed (curvature x sun): on Fox's transparent, weakly reflecting river a physical tilt of a few per cent did not show.
- **Spray with Fox's look:** at one of Fox's own `Liquid2Final` draws (still hidden) river v3 keeps Fox's atlas and cubemap and copies its PS / VS material and object constants; our drops are then drawn with Fox's own pixel shader (`8b4c`) through `water_spray_fox_vs.hlsl` (Fox's VS outputs from our particles: flipbook frame by age, a quaternion facing the camera at a random roll, Fox's grey and alpha, exposure-driven cubemap scales); our mist stays ours. Until Fox has drawn one of its own, our drops keep our look. `river3_spray_fox_look` (1).

---

## ADR-0035 — Backlog from the first in-game test of soft shadows and shafts (human 2026-10-08), ordered

**Status:** accepted as an ordering; each item gets its own ADR/gate when its turn comes
**Date:** 2026-10-08

Human: both effects work; list of improvements, bugs and new wishes. Sorted by dependency and risk. "Plan" = decided here, "Research" = needs recon/reading before we promise anything.

### Wave A — make what exists correct, measurable and tidy (next, small steps)

| # | Item | Kind | Notes |
|---|---|---|---|
| A1 | **Toggle independence bug** (GI off kills haze, caustics, waterline weathering) | bug | Cause (read in code): shafts, water caustics, waterline weathering and the GI params all live in the GI variant of our combine copy, which is bound and run only while GI is live (`g_giLive`), and the INI `[gi] enable` is needed to compile it. Fix: one "combine extras" layer: the variant is bound whenever any of GI / shafts / caustics / weathering is live; each part runs on its own flag; the Tonemap toggle only switches the curve, never removes the copy. Sun-pass capture (shadow atlas, light copy) no longer depends on GI |
| A2 | **Master hotkey** for all effects | plan | the menu already has "All effects off"; add `[core] all_effects_hotkey` (default End; F12 is Steam's screenshot key) |
| A3 | **GPU profiler** ("performance impact is significant") | plan | per-pass GPU timestamp queries in the plugin, shown in the menu (sun pass, contact shadows, GI, shafts, water, SMAA, DLAA) and logged: measure before optimising. Offline numbers so far: soft shadows 1.4-1.6 ms worst case, shafts 0.8-1.2 ms, both above target |
| A4 | **Menu redo** | plan | one card per effect: title, one-paragraph "what it is / what it adds to the picture", On switch, Reset, then Basic and Advanced groups; sections ordered Lighting, Shadows, Atmosphere, Water, Image, Interface |
| A5 | **Shadow bug**: where Snake's shadow overlaps a building/tree shadow the join is not blurry | bug | Cause (reading the shader): one nearest-weighted blocker distance per pixel, so the near caster (Snake, 1 m) sets a crisp filter where a far caster's wide penumbra should also act. Fix: two blocker layers (near / far) with their own penumbrae, combined as a product of visibilities |
| A6 | **Shadows look low-res** | research | need the screenshot spot. Facts: cascades are 4096² (3.2 / 7.2 / 13.6 / 23.6 mm per texel, 13 / 29 / 56 / 97 m wide); Fox cuts shadows at about 100 m; far shadows use the "distant sun" pass without shadow maps. Candidates: cascade fit (constants), texel snapping/bias, our filter in far cascades, the 100 m cut (far-field screen-space shadows) |
| A7 | **Haze tied to location, time and weather** | plan | the shaft density is today one constant. Replace by Fox's own fog volume (it is authored per region, time of day and weather): per-step scattering weight = change of Fox's transmittance (`T_i - T_i+1`), times a user multiplier, plus a small clear-air floor. Needs the fog volume (t12, formula in the combine) bound to the shaft pass |
| A8 | **Shafts too weak** | plan | stronger default, a second isotropic phase lobe so beams are visible off-axis, once A7 is in |
| A9 | **Moon shafts** | plan | the moon already goes through the same sun pass (night capture: cPSLight colour is blue and dim), so the shaft pass runs at night but is faint: night gain from the light colour, tested on a night frame |

### Wave B — lights and atmosphere

| # | Item | Kind | Notes |
|---|---|---|---|
| B1 | **Native shadows for local lights** (lanterns, Snake's light, fires) | research | **Recon 2026-10-08: Fox already renders shadow maps for some local lights** (spot 1024², point 2048x1024, 279 / 51 caster draws before the light; others use an unshadowed shader): a per-frame budget, not a missing feature. Options: (a) find and raise the engine's shadow-light budget (unknown where it is set), (b) our screen-space shadows per unshadowed light (Bend per light), (c) replay a recorded caster list for extra lights (superset problem: Fox culls casters per light). The "native way" now means (a) first. Original note: the "native" way = render real shadow maps for the nearest few lights by replaying Fox's own shadow-caster draws with a different view-projection into a spot/cube atlas, then our light pass samples it. Needs recon of the cascade pass (VS, cbuffer layout, draw list on deferred contexts) and a VRAM/cost budget; screen-space (Bend) stays as fallback. High payoff, medium-high effort |
| B2 | **Volumetric light for every light** (sun, moon, lamps, fire) | research | needs B1 (a lamp's cone without shadows is only a halo). Shared design: one froxel/half-res scattering pass that loops over the lights of the frame |
| B3 | **Sky (Phase 6)** | plan | continue ADR-0030: read `Sky_Draw_TppBaked`, day capture, vanilla copy, highlight fix, then model |
| B4 | **Far-field shadows**, ambient takeover | plan | ADR-0033 steps 5-6 |

### Wave C — water v3 (water stays on hold until A is done; ocean items first because they are small)

| # | Item | Kind | Notes |
|---|---|---|---|
| C1 | Ocean weather dropdown + "follow game weather" switch (dropdown disabled when following) | plan | small, menu + params |
| C2 | **Mother Base legs look too short** (no depth gradient below the water) | plan | physically right but reads short: add *optical depth exaggeration* for submerged geometry (path length = k × real depth + offset, k slider) plus a fade of the legs' ends into the deep-water colour; no geometry change |
| C3 | **Rivers restart** | research | the human's verdict: the foam reacts but there is no 3D deformation and it is not better than Fox. New design from what we know (FINDINGS Water: Fox river draws, flow map, obstacle-from-depth, UV-scroll velocity) and the literature (shallow water equations, advected/flow-map textures, Portal 2 flow, RDR2-style rivers): study first, write the design, test in the emulator, then build |
| C4 | **Caustics review** | research | check against geometry, light amount, weather, animation; fold into C3 |
| C5 | "ocean water still doesn't have ..." | question | message cut off, asked back |

### Wave D — upscalers (research ADR)

DLAA is in (human: looks good). Notes for the ADR: DLSS Super Resolution needs the game to render below output resolution (our own resolution scale for Fox's buffers) plus correct jitter/velocity (the same inputs DLAA uses); DLSS frame generation is DX12/Vulkan only (Streamline) so not available to a D3D11 title, driver-level generation (NVIDIA app Smooth Motion, AMD AFMF) or an external tool is the realistic route; FSR upscaling and XeSS share the same inputs as DLSS and are mostly an SDK wrapper once resolution scaling exists (DX11 support of the current FSR SDK to be verified). Verified facts only after reading the SDK docs.

---

## ADR-0034 — Light shafts: half-res march through Fox's sun shadow atlas, added in our combine copy

**Status:** built, offline-checked (pass alone), in-game test pending
**Date:** 2026-10-07
**Phase:** 5b

### Context

Fox's fog is a 512×256 volume (128 slices, about 16×64 texels per slice, `g_tex_fog`): far too coarse for beams, and its in-scatter has no per-pixel sun shadowing we can see (**HYPOTHESIS**: not verified, so we do not modulate it). We hold the sun's shadow atlas and its cascade maths (ADR-0032), the depth buffer and the lighting combine copy (ADR-0025/0029).

### Decision

`src/shaders/custom/sun_shafts_cs.hlsl`, half resolution, dispatched next to SSILVB at the combine draw: for each half-res texel, march the view ray (Fox's view space, `NGetViewPos` maths) from the camera to the surface or `max_distance`, 16 jittered steps; at every step `SunVisibility` = Fox's cascade pick + one comparison tap + Fox's range fade; accumulate `sunColour × π·HG(cos) × σ × Σ exp(−σt)·vis·dt` (sunColour = exposure × `cPSLight[1]`, the product the sun PS uses, so it is in Fox's diffuse-light units). Result t22 (RGBA16F, a = extinction-weighted mean visibility). Our combine copy upsamples it with the same depth-aware 4-tap kernel as GI and adds it to `hdr` before Fox's fog; the haze also dims the scene by `exp(−σ·viewZ)^extinction`. Settings in b12 floats 24..31 (buffer 96 → 128 bytes), INI `[shafts]`, menu "Light shafts". Needs `[gi]` and `[tonemap] probe` (it lives in `gi_draw`).

### Why it behaves as it does

Henyey–Greenstein g = 0.55: looking at the sun the phase is ~2 (π·HG), looking away ~0.05, so beams show toward the sun and stay faint elsewhere, as in real air. The default σ = 0.0025 /m (clear day) gives about 0.35× a lit wall's brightness at the sun direction over 80 m; dusty = 0.006+.

### Offline numbers (RTX 4060, Africa forest frame, sun behind the camera = worst phase)

Pass alone 1.19 ms at 24 steps (≈0.8 ms at 16), mean visibility map shows the right structure (bridge shadow, rock fans, Snake's shadow). Brightness there is ≈ 0.5 % of the lit light (sun behind), i.e. invisible: verifying the beams needs a frame facing the sun (human). Cost is above the 0.7 ms target; levers: quarter-res + temporal (needs reprojection), fewer steps with a blue-noise pattern, early exit for rays fully inside shadow.

### Consequences

Interiors and night: the moon colour is small so shafts are faint by construction; indoor haze dims slightly (extinction fraction). Water caustics, GI and contact shadows are unaffected (separate terms).

---

## ADR-0033 — Phase 5b/6 plan "light and air": soft sun shadows, shafts, ambient takeover, then the sky

**Status:** accepted (human 2026-10-06: "do 1, 3 and 6 first, with the ambient-source recon at the same time"; water and DLAA stay on hold)
**Date:** 2026-10-06
**Phase:** 5b (shadows/volumetrics) + 6 (sky)

### Context

Human asked for a more dramatic lighting change ("ray traced" shadows/GI). A true DXR path is not available (D3D11 title; no scene geometry for a BVH; characters skinned in the VS; ADR-0032 context). Software tracing against data we already hold is: depth, the G-buffer, Fox's own 8192² cascaded sun shadow atlas, and (new) the knowledge of where Fox's ambient comes from.

### Steps

| # | Work | Gate |
|---|---|---|
| 1 | **Sun shadows** (ADR-0032): our copy of the sun pass with contact-hardening shadows on Fox's cascades | Copy identical to Fox (emulator, done); in-game A/B; ≤ 1.5 ms |
| 2 | **Ambient recon** (done, FINDINGS "Ambient source"): Fox ambient = SH probe volumes + sky SH, half-res, upsampled at EID 9221 | Hashes + order recorded |
| 3 | **Light shafts / volumetric sun** (ADR-0034): half-res march of the camera ray through Fox's shadow atlas, in-scatter added before Fox's fog; Fox's coarse fog volume is modulated by the same visibility | Shafts only where geometry shadows the air; ≤ 0.7 ms; no streaks at night |
| 4 | **Sky** (Phase 6, ADR-0030): scan of the sky draws after the combine, highlight fix, Hillaire sky/aerial perspective, clouds | per ADR-0030 gates |
| 5 | **Ambient takeover** (later): scale or replace the 9221 ambient (probe SH) with sky-driven + occlusion-aware ambient once the sky model exists | A/B vs Fox |
| 6 | Far-field sun shadows (screen-space march beyond Fox's ~100 m cascade range) | no popping at the cascade fade |

### Consequences

Each step keeps Fox's pass as the A/B reference (menu radio). Steps 1 and 3 reuse one shadow-atlas library (`PickCascade`, `CascadeAtlasUv`). DLAA/velocity is **not** needed for these (no stochastic temporal accumulation), only for any later world-space GI.

---

## ADR-0032 — Sun pass copy with contact-hardening (PCSS) shadows

**Status:** built and offline-verified 2026-10-06; in-game test pending (HUMAN ACTION in STATE)
**Date:** 2026-10-06
**Phase:** 5b

### Context

Fox filters its cascaded sun shadow with four dithered 2×2 comparison taps (FINDINGS "Ambient source + sun shadow system"): every shadow edge has the same razor width, however far the caster is. The plugin already redirects the sun draw for Bend contact shadows (ADR-0027); a rewrite of the 539-instruction sun PS lets us change the shadow term and, later, specular.

### Decision

1. `src/shaders/custom/sun_light_ps.hlsl` is Fox's `SunLight_DL_CS[_ES]_ps` rewritten from the annotated disassembly (macro `MGSVCS_SUN_ES`); with `g_sunP0.x = 0` it is Fox's maths. Gate **passed**: `tests/emu/sun_emu.cpp` replays the exported draw with Fox's DXBC and ours on the GPU: Africa forest 2560×1440, 83 of 11.06 M geometry channels differ by more than 1 % (cascade-blend noise), mean error 1e-7; Mother Base: 12 of 2.7 M. Our copy is also cheaper than Fox's (0.22 vs 0.33 ms) because it skips the shadow lookups beyond the fade range.
2. Mode 1 (`sun_shadow_soft.hlsli`): blocker search (Vogel disk, centre tap, receiver-plane depth from the G-buffer normal), penumbra = nearest-weighted blocker distance × 2 × (Fox's sun disc radius × softness), then a Vogel-disk comparison filter of that radius. **Fox's own 4-tap filter stays the result wherever the computed penumbra is under ~1.5 texels** (thin leaves, fences keep Fox's detail), blending to the soft filter over the next 3 texels.
3. Plugin: at the sun draw our PS is bound instead of Fox's, inside the contact-shadow redirect (its temporaries then hold our light) or alone when contact shadows are off. Settings in b12 (immutable buffer rebuilt on change). Menu section "Sun shadows (soft)": Soft / Fox / Copy of Fox, softness, widest penumbra, edge contrast, taps, bias. INI `[sun_shadow]`.

### What the offline frames showed (honest)

- A *real* sun disc (softness 0.1) blurs the leaf shadows of tall casters: a palm 25 m up has a 22 cm penumbra, so its fronds (8 cm stripes) become soft blobs. Fox's crisp frond shadows are not physical. Where Fox's look is wanted, softness 0 gives it back. Defaults are near-real (0.12), the human decides.
- First attempts used the mean blocker distance (tall canopy in the same search disk blurred thin low casters) and a "no blocker found → lit" early-out that deleted sparse thin shadows; both fixed (nearest-weighted distance, Fox filter as baseline).
- Cost at 2560×1440 in the emulator (all pixels, worst case): 1.6 ms (12/16 taps) in a forest frame, 1.4 ms at Mother Base; in-game the sky is not shaded. Above the 1.5 ms target in dense scenes; next lever is a half-resolution shadow term with a depth/normal-aware upsample.

### Consequences

The sun pass is now ours: GGX / specular occlusion / sky-visibility can be added in the same shader. A bad compile leaves Fox's pass (`g_sunFailed`).

---

## ADR-0031 — Phase 7 plan: modern water system (FFT ocean, physically based shading, foam, caustics, interaction)

**Status:** proposed (human approval pending)  
**Date:** 2026-10-05  
**Phase:** 7 (pulled forward by human 2026-10-04, after GI)

### Goal

Replace Fox's water look with a modern system: multi-cascade FFT waves with real 3D displacement, physically based reflection/refraction, subsurface scattering, foam, caustics, sun glitter + aureole, and interaction with objects. Keep MGSV's palette and Fox's gameplay water (boats, swimming, buoyancy) consistent.

### What Fox does (evidence: `analysis/frames/rdc_water_water_ocean_mb.txt`, EID 22534–24022)

- Ocean = PS `a0f7776719426909` / VS `84ab40726916e9fe` (shadowed, 210 draws) + PS `30a362a39da5b301` / VS `c0dc4584a21c76fb` (same inputs, no shadow map, 80 draws). **VERIFIED** inputs; split near/far is **HYPOTHESIS**.
- Geometry: 312.5 m tiles, 256 indices each (very coarse). VS displaces with a 64×64 RGBA32F texture uploaded at frame start (EID 18); the PS reads a sibling 64×64 RGBA32F. **HYPOTHESIS:** CPU-side wave sim (so boats/buoyancy match). Sea level −23.4 m at Mother Base (`cVSMaterial[0].z`, object row 5).
- PS reads 4 BC textures (256² ×2, 128², 512²), sky panorama 1710 (512×256 RGBA16), depth, shadow map. **No scene copy, no cubemap → no refraction; reflection = sky panorama only.**
- Drawn **after** Fox's SSR pass (22483) → platforms never reflect in the sea. Writes depth, premultiplied blend.
- Splash around struts: separate particle draws (8b4c…/433e…, scene copy + depth, soft particles). **HYPOTHESIS.**
- Overcast ocean: same hashes (`rdc_water_water2_ocean_mb.txt`) → stable across weather. **VERIFIED.**
- River: different pipeline — PS `ac5ca67fc05aac36` on hand-placed meshes, **already has** refraction (scene copy), depth, cube + sky reflection, no vertex waves, no depth write; plus a second layer PS `e6fc5fe20701a7cc` on the same meshes (whitewater, **HYPOTHESIS**). **VERIFIED** inputs (`rdc_water_water_river_afegan.txt`).

### Architecture

- Hook = existing Draw hooks keyed by VS/PS hash (ADR-0003/0027 pattern). At the **first** ocean draw of a frame we run our passes; later ocean draws are skipped (or shader-swapped in W1).
- All simulation is ours, in compute (`cs_5_0`), world-space, camera-centred → **no motion vectors needed** (foam persistence lives in world-space textures).
- **Fox's 64×64 waves stay as the base swell** (read the same texture), FFT adds detail on top → our big waves move where Fox's physics thinks the water is. Amplitude of our additions capped (`physics_safe`).
- Every step: INI toggle + menu entry + F-key A/B against Fox; default off until human-verified.

### Steps (each gated)

| Step | Work | Gate |
|---|---|---|
| W0 Recon finish | River + overcast scans; decode the two 64×64 textures (heights? normals? foam?) and the 4 BC textures; Fox water constants (wind dir/speed, colours); deferred vs immediate context of the ocean draws; underwater camera capture; wiki FoxKit water entities | FINDINGS § Water table with hashes, inputs, constant meanings |
| W1 Shading on Fox geometry | Replace the ocean PS only (same inputs + our extra SRVs): GGX specular, correct Fresnel, **SSR** on water from a scene copy taken at the first ocean draw, sky fallback (panorama 1710), **refraction** + depth absorption (Beer–Lambert) + in-scatter colour, shore foam from depth difference, **sun glitter + aureole** from slope variance (Bruneton ocean BRDF) | A/B: platforms reflect, shallow water shows the bottom, no edge artefacts |
| W2 FFT simulation | 3 cascades 256² (≈ 250 m / 40 m / 6 m tiles), JONSWAP/Phillips spectrum, wind from Fox constants; IFFT → displacement (xyz) + derivatives + Jacobian; normals into W1 shading (geometry still Fox's) | Stable, no tiling visible at 3 distances; ≤ 0.4 ms |
| W3 3D waves | Our camera-centred grid (clipmap rings, dense near, coarse far) drawn in place of Fox's tiles; displacement = Fox swell + FFT; writes depth (fog/SSR/DOF stay correct); fades to Fox's waves at the horizon | No cracks/popping; Snake/boats not visibly floating or sinking (human) |
| W4 Foam + SSS | Whitecaps from Jacobian with temporal persistence; contact foam from depth intersections; foam texture generated at startup; SSS through wave crests (height × sun-behind term), Fox palette | Foam appears on crests and around struts, fades naturally |
| W5 Caustics | In the sun-pass redirect (ADR-0027): pixels below the water height get a caustic pattern (from last frame's FFT derivatives), depth-faded; optional underwater light shafts | Caustics only underwater, in sun, fade with depth |
| W6 Interaction | Wave-equation ripple sim (≈ 128 m around the camera, compute); impulses where geometry crosses the water surface in the depth buffer (Snake, boats, struts, bullets on screen) | Walking/swimming leaves ripples; off-screen objects don't (documented limit) |
| W7 Rivers | Replace PS `ac5c…` (keep Fox's refraction inputs): GGX + SSR + absorption from W1, flow direction from the two-scale normal sampling (decode `cPSMaterial`), whitewater layer `e6fc…` upgraded with W4 foam, caustics from W5; no FFT/3D waves (meshes are hand-placed) | A/B in ≥ 2 rivers + waterfall pool |
| W8 Edge cases + gate | Underwater camera, rain ripples, night, NVG, cutscenes, iDroid; perf uncapped in `bench_report.md` | AGENTS §8 Phase 7 gate (≥ 4 scenarios) |

### Budget

`40-testing.mdc` says water ≤ 0.7 ms. This scope needs about 1.5 ms on Quality (FFT 0.3, grid + shading 0.6, SSR 0.4, ripples/foam 0.2). Proposal: Performance preset (W1 + W2 normals only) ≤ 0.7 ms; Quality ≤ 1.5 ms. Amend the budget only once measurements exist.

### Risks

- CPU physics stays Fox's: waves larger than Fox's swell → clipping boats/Snake (cap + human check).
- Replacing geometry: other effects (particles, fog, SSR) read our depth — must match.
- If the 64×64 data is not heights, the "Fox swell as base" idea falls back to a matched-amplitude FFT.
- Third-party code: FFT ocean references must be MIT/BSD/Apache (record source in `reference/`), no copied assets.

### Open questions for the human

1. Order: W1 shading first (fastest visible win, low risk) → W2 → W3 (recommended), or FFT/3D waves first?
2. Wave size: Fox-like calm sea (safe for gameplay) or rougher sea with occasional clipping?
3. Rivers in this phase, or ocean first and rivers after?

### Amendment 2026-10-05 — first full build (human asleep; asked for "the most features possible, testable on waking")

Open questions answered by defaults (human can change all of them in the menu): W1 first but everything built; calm sea (wind 6.5 m/s, height 1); rivers included (human asked for RDR2 / Crimson Desert-style rivers that react to rocks and the player).

Built (all toggleable, F2 = ours / Fox, menu "Water", INI `[water]`):
1. **FFT ocean** (W2): 3 cascades 256^2 (250 / 37 / 5.5 m), JONSWAP + cosine-power spread, looping dispersion (256 s), Stockham-style radix-2 IFFT in groupshared, ping-pong (no typed UAV loads); outputs displacement + Jacobian, slopes + squared slopes (mipmapped -> LEAN variance), persistent whitecap foam.
2. **3D waves** (W3): our camera-centred polar grid (200 rings x 192 segments, 0.35 m near -> 25 km) drawn once per frame at the first Fox ocean draw, every Fox tile skipped; FFT displacement filtered by vertex spacing, faded out by `fade_end`. Uses Fox's VS cbuffers (sea level from the tile's world matrix). Off = Fox tiles with our PS.
3. **Ocean shading** (W1/W4): GGX sun with LEAN variance (aureole widens with distance), sun glitter (sparse animated micro-facets), aureole lobe, Fresnel, **SSR** against Fox's depth + a copy of the frame taken before the ocean, sky = Fox's palette blended into Fox's far fog (the sky is not in the frame yet), **refraction + Beer-Lambert absorption**, subsurface glow on crests, foam (Jacobian whitecaps + shore/contact foam on Fox's foam texture), Fox VolFog + TppTonemap + gamma kept exactly.
4. **River shading** (W7): same lighting model in Fox's display space, SSR on Fox's scene copy over Fox's cubemap, refraction + absorption tinted by Fox's per-river base colour, a third flow-scrolled normal layer, Fox's ripple texture kept, white water where rocks/banks/legs break the surface, carried by Fox's UV scroll.
5. **Caustics** (W5, changed): computed in the water shaders on what is seen through the water (ray-convergence Jacobian of the FFT slopes / river normal map, masked by Fox's cascade shadow at the bed point) instead of in the sun pass: no extra hook, and only visible through water anyway.
6. **Interaction** (W6): 64 m toroidal world-space height field (0.25 m cells) around the camera, GPU-centred from Fox's eye position; water PS mark cells where geometry breaks the surface (UAV, atomic max, early depth); damped wave equation with obstacle walls, push from moving bodies (wakes), foam around obstacles; fed back as slopes + foam into both shaders.

Offline verification: `tools/rdc_replace_test.py` replays a capture with our shader swapped in (offline fallback path: analytic waves, no scene copy / FFT) and saves PNGs. In-game behaviour is **UNVERIFIED — needs human test**.

Added later the same night: **river flow** — each river pixel turns the change of Fox's per-material UV scroll since last frame into a world velocity (uv->world from screen derivatives; per-material history in a 64-slot GPU buffer keyed by the material's constants, frame-parity double buffered) and writes it into the field; the field advects heights and foam semi-Lagrangian and bends the flow around obstacles, so foam and wakes trail downstream of rocks and Snake. GPU tests: FFT matches numpy (max rel err 3.5e-5); field stable, foam downstream 43.5 vs upstream 0 (tests/). Spectrum amplitude bug found by the FFT test (Hs 2.5 m -> 1.26 m at 6.5 m/s) fixed; whitecap threshold 0.75.

Not done: underwater camera; rain; night/NVG and cutscene checks; performance not measured.

### Amendment 2026-10-05 (2) — v2 plan after the first in-game run

In-game (log 2026-10-05 11:58, two sessions): water ready, FFT + 3D grid + scene copy run, interaction field ready, no errors. Visual feedback pending. Human asked to continue improving; references discussed: FluidFlux (shallow-water equations), FluidNinja (2D Navier-Stokes), KWS2 (FFT + dynamic flow simulation), three.js demos (height-field waves + ray-traced caustics in controlled scenes). Our v1 ocean is Crest-class; rivers are the weak part.

Order: (1) wind direction from the game [done: cVSMaterial[1].xy, spectrum rebuilt per frame]; (2) **river shallow-water simulation (W9)**; (3) underwater rendering; (4) sky reflection from a later-frame sky copy; (5) wind strength / rain after weather recon (captures needed); (6) shoreline waves, wetness. Also map `fox3dfw_water_cover_ps` (ffb6ee165c26f1ee, seen in the log): a third Fox water type.

W9 design (all GPU, world-space toroidal grid around the camera like the interaction field):
- **Bed cache**: a compute pass projects depth-buffer pixels (half res) to world positions and keeps, per cell, the highest geometry within a band around the river surface (bridges / canopy above are ignored): rocks, banks, Snake's legs. Last observation wins, unseen cells keep their value.
- **Fox surface**: the river PS writes its world height per cell (where the river mesh is), so the solver knows where water is and at what level.
- **Solver**: shallow-water equations, collocated grid, semi-Lagrangian velocity advection, height from the flux divergence (upwind depth), gravity from the free-surface gradient (Chentanez & Mueller 2010 style); dry cells = obstacles; relaxation of the level toward Fox's surface and of the velocity toward Fox's flow (UV scroll) keeps it consistent with the game.
- **Shading**: river normals scrolled by the simulated velocity (two-phase flow map), surface perturbation from the solver for standing waves and wakes, foam generated at obstacles / fast water and advected.
- Toggle + menu; GPU test (rock in a channel: flow splits, speeds up beside it, wake behind) before any in-game build.

### Amendment 2026-10-05 (3) — rivers: augment Fox's shader instead of replacing it

Human (5th river test, Fox vs ours A/B): ours is not better. Reasons found: our shader drops Fox's
authored rapids foam (second base texture t4 through mask t5, which also blends transparency /
reflection); the water body ignores shadow (bright reflection + ambient dominate); SSR with per-pixel
jitter and no temporal filter makes dots; Fox has no SSR on rivers. Process error: for water we wrote a
new shader instead of "Fox-exact copy first, then improve" (the rule used for tonemap / lighting).

Decision: rivers default to Fox's shader (river = 0). River v2 keeps Fox's PS as the source of truth:
- 3D: tessellate Fox's river meshes (triangle lists) and displace in a domain shader that interpolates
  Fox's own VS outputs, so Fox's PS runs unchanged on real geometry;
- extras as separate, switchable passes judged against Fox: water-body shadowing, riverbed caustics,
  impact foam / wakes from the rebuilt simulation, reflected caustics on nearby surfaces, wetness;
- SSR on rivers only if it can be made clean (no per-pixel jitter without a temporal filter).
Validation in the frame emulator against Fox before any in-game build.

---

## ADR-0030 — Phase 6 plan: realistic sky, atmosphere and clouds within Fox's art direction

**Status:** proposed (human approval pending)  
**Date:** 2026-10-04  
**Phase:** 6

### Goal

As realistic as possible while keeping MGSV's look. Fox's own stated aim was photorealism (GDC 2013, "Photorealism Through the Eyes of a FOX"), so realism and the original vision mostly agree; the risk is mood and palette.

### What Fox already does (evidence)

- Sky: approximate Mie + Rayleigh, sun from an earth model; **sunset red boosted by hand, night brighter than reality**; ~5000 stars (mag ≤ 6) from a star chart (CGWorld 2015, `reference/prior_art/cgworld_2015.md`). Bruneton-style precompute shaders `Sky_*` (transmittance, irradiance, single + multiple inscatter) **VERIFIED** dumped.
- Extra High: a **simple raymarched cloud layer** (CGWorld). Cloud **shadows** exist (`g_CloudTexture` in the sun pass, **VERIFIED**).
- The sky is drawn **after** the lighting combine, on far-depth pixels, into the 8-bit buffer (**VERIFIED** human observation); it clips to white near the sun.
- Volumetric fog atlas (128 slices) feeds the combine (**VERIFIED**).

### Guardrails (Kojima vision)

1. Drive everything from Fox's live values (sun colour/direction, fog, cloud coverage, time of day, weather). No fixed presets of ours.
2. Keep the hand-made choices: boosted sunset red, bright nights, heavy haze/dust, per-region FILTERLUT grade last.
3. Copy first (vanilla-identical, hotkey A/B), then improve, as in Phases 4–5.
4. Check cutscenes and every weather state (clear, cloudy, rain, sandstorm, fog) and time (dawn, noon, dusk, night) at each gate.
5. No external copyrighted assets: noise is generated at startup; stars stay Fox's.

### Steps (each gated)

| Step | Work | Gate |
|---|---|---|
| 6.0 Recon | Logging session(s): sky draw(s) after the combine, cloud layer pass, sun disk/moon/stars, VolFog fill pass, which cbuffers carry time of day / weather / cloud coverage. Capture dawn, noon, dusk, night, cloudy, sandstorm. | FINDINGS sky table with hashes, inputs, outputs |
| 6.1 Sky copy | Our copy of the sky PS (redirect or replacement), identical to Fox | F-key A/B identical |
| 6.2 Sky highlights | Give the sky the same tonemap shoulder as the scene (Fox TppTonemap params, ADR-0025) instead of hard clipping, so the sun area keeps its gradient; alpha = scene luminance encoding for bloom/exposure | No white blob near the sun; dusk/night colour unchanged |
| 6.3 Atmosphere quality | Reuse Fox's own scattering tables (higher precision / resolution if needed) for sky and aerial perspective; sun disk limb darkening; keep Fox's sunset boost and night level | Sky and distant haze match each other at all times of day |
| 6.4 Volumetric clouds | Upgrade Fox's simple cloud layer: raymarched (Nubis-style), startup-generated Perlin-Worley noise, coverage from Fox's weather/cloud data so clouds sit where Fox's cloud shadows fall; quarter res + temporal reprojection (a distant layer reprojects from camera rotation alone, which our decoded matrices give); depth-correct compositing with Fox's fog | ≤ 2 ms, no popping through terrain, stable across weather/time |
| 6.5 Light shafts | God rays from sun using depth + cloud transmittance (screen-space first; froxel injection into Fox's VolFog if recon shows it is reachable) | Shafts only where geometry/clouds occlude the sun; no streaks at night |
| 6.6 Phase gate | All weathers × times × cutscenes, budget measured (uncapped FPS) | AGENTS §8 Phase 6 gate |

### Open questions for the human

- Clouds: upgrade Fox's layer in place, or add ours above and fade Fox's out?
- Order: sky highlights → clouds → shafts (recommended) or clouds first?

---

## ADR-0029 — Screen-space indirect light: visibility bitmask (SSILVB) in our combine copy

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 5

### Context

Shaded areas look flat (no bounce). Options: hemisphere sampling (leaky/noisy), stochastic ray-marched SSGI (needs temporal accumulation → motion vectors we lack), horizon-based GI (dark halos behind thin objects, MGSV foliage everywhere), visibility bitmask (horizon walk with sector bitmask and constant thickness; low noise without temporal). Human chose the visibility bitmask.

### Decision

- Algorithm: SSILVB, adapted from SSRT3 (MIT, `reference/ssilvb/`). Half resolution compute, 4 slice rotations x 12 steps, no probe/sky fallback (Fox's own ambient stays), no temporal.
- Inputs, all this frame: depth, Fox diffuse light x albedo (combine t9/t8), G-buffer normal captured from the sun pass (t0). View space built in SSRT3's convention (x/y along screen uv); Fox's normals rotated 180° about z to match (Fox's reconstruction axes point against uv: negative P00 / pp.x, clip y up).
- Depth-aware 5x5 blur (half res), edge-aware 4-tap upsample in our combine copy: `AO * (spec + (diff + gi * intensity) * albedo)`.
- Hotkey **F3**: on → indirect-only view (SMAA's last pass, untinted) → off. Requires our combine copy (F11 "ours").

### Consequences

Cost: two half-res compute passes (≈ 1280×720 at 2560×1440). Risk: double counting with Fox's baked/probe ambient → `intensity` setting. Normal-space convention is reasoned, not yet seen: the indirect-only view is the check (bounce must appear on surfaces facing lit ones).


### Amendment 2026-10-04 — live settings, menu, AO only on indirect light

- All GI settings (strength, radius, thickness, spacing, steps, directions, backface) moved from compile-time macros to a per-frame constant buffer (b12, CS + combine PS), so the in-game menu (ADR-0028) tunes them live; Save writes `[gi]`, deploy keeps them (`MENU_SAVED_KEYS`).
- Human asked to apply our occlusion to Fox's ambient pass. Not done as asked: the combine already multiplies **all** diffuse light (ambient included) by AO, so it would double-darken ambient. The real flaw is the reverse: Fox's AO also darkens **direct sun** (physically wrong; SSRT3's "direct lighting AO" defaults to 0). Done instead: `ao_indirect_only` (default 1). The combine takes the sun out of Fox's diffuse buffer using the contact-shadow redirect's sun-only temporary × (1 − applied darkness), then `AO * spec + (sun + AO * (diff - sun + gi)) * albedo`. Without a fresh sun temporary (contact shadows off) the sun term is 0 → Fox's maths. Specular keeps Fox's AO (sky reflection must stay occluded). Finding Fox's ambient pass is not needed for this and stays open.

### Amendment 2026-10-04 (2) — Community Shaders-style package: bitmask AO, AO on indirect only, multi-bounce

Human compared with Community Shaders' SSGI (ProfJack; XeGTAO + visibility bitmask; source read): its visible impact is mostly **AO from the same pass applied to ambient**, plus multi-bounce (previous-frame radiance) and temporal denoise. Built:
1. `ssilvb_cs` alpha = occluded fraction from the bitmask (blur/upsample now take depth from the depth buffer). Combine `ao_source`: 0 GTAO/Fox input, 1 bitmask (`pow(1 - occ, ao_strength)`), 2 both (default).
2. `ao_indirect_only` default 1 again: AO darkens ambient + lamps (+ sun only without the contact-shadow sun split); bounce is not AO'd (already visibility-weighted): `aoUse * spec + (sun + aoUse * (diff - sun) + gi) * albedo`. "On" = whole package.
3. Multi-bounce: gather adds last frame's blurred bounce (same pixel, no reprojection) × `multibounce / intensity` (gain < 1, no runaway). GI targets cleared on creation.
Views: F3 on → bounce → AO → normal check → off. Temporal denoise and specular GI not done (no motion vectors / scope).

### Amendment 2026-10-04 (3) — ambient level

Human asked whether to reduce/remove ambient. Not removed: screen-space GI cannot provide sky light or off-screen bounce; without Fox's ambient, shade goes black and flickers with camera turns (Community Shaders also keeps the game's ambient). Added `ambient_level` (0..2, default 1): scales the non-sun diffuse (ambient + lamps) in the `ao_indirect_only` path, only on pixels where the redirected sun pass drew (sun split known), to offset double counting with Fox's baked probe bounce. Lamps are scaled too (not separated; would need a point/spot redirect).
---

## ADR-0028 — In-game ImGui menu drawn after Fox's final blit (no Present)

**Status:** accepted (in-game **VERIFIED** human 2026-10-04; corner HUD of ADR-0018 now default off)  
**Date:** 2026-10-04  
**Phase:** 9 work pulled forward (human 2026-10-04: "now, steps 1–3"); supersedes ADR-0020 point 2

### Context

Human wants a Community Shaders / ReShade-style menu: per-feature on/off, sliders, short explanation. Those draw ImGui in `Present`; with IHHook even a no-op Present hook crashes (ADR-0007/0008). IHHook's ImGui menu is Infinite Heaven's and has no plugin API (its loader only `LoadLibrary`s `plugins/`). We already run our own GPU work at the end of the frame without Present: the HUD swaps the final blit PS `4ec0a8a72d2b4f2c` (ADR-0018), DLAA runs NGX after FXAA.

### Decision

1. **Dear ImGui 1.92.9** (MIT), pinned by `tools/fetch_imgui.py` into gitignored `third_party/imgui`. Vendored files unmodified; `mgsvcs_imgui_dx11.cpp` compiles the DX11 backend and adds a setter for its device context.
2. **Draw point:** in our `Draw`/`DrawIndexed` hooks, right after the game's draw with the blit PS bound, render ImGui on **that** (deferred) context into the bound swapchain RTV. Backend saves/restores state. Zero work while hidden.
3. **Input:** subclass the game window (largest visible top-level window of the process). While open: feed ImGui, swallow mouse/keyboard/`WM_INPUT` (DefWindowProc for `WM_INPUT`). ImGui draws its own cursor; keyboard navigation on. HYPOTHESIS: the game reads input through window messages; if not, the game still reacts while the menu is open.
4. **Content (step 3):** one section per feature with explanation; live on/off = the same variables as F4–F11. AO strength/radius recompile on slider release (old shader object leaked on purpose: another render thread may be binding it). Other sliders are marked *(restart)*. **Save** writes values into `mgsvcs.ini` in place.
5. `[menu] enable = 1`, `hotkey = Insert`. `enable = 0` removes every menu path.

### Risks

Deferred-context ImGui draw is new for us (HYPOTHESIS: fine, the backend only uses calls legal on deferred contexts). Window subclass chains with IHHook's. If the blit draw goes through a call we do not hook (e.g. `DrawInstanced`), the menu never appears. Offline only. Rollback: `[menu] enable = 0` or `deploy.py --rollback`.

---

## ADR-0027 — Phase 5 hooks the sun pass: vanilla-exact copy first, then contact shadows

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 5

### Context

Recon (FINDINGS, Lighting): the sun is one fullscreen PS per frame (`SunLight_DL_CS_ES_ps` / `SunLight_DL_CS_ps`, shadow code identical) that computes the cascaded shadow factor `outShadow` and writes sun-only diffuse + sun specular (+ sky reflection in ES). Contact shadows must darken **sun light only**, and later specular work (specular occlusion, GGX) also lives here. Post-multiplying the light buffers after the sun draw would need the draw order / blend state (unknown) and would also hit sky reflection.

### Decision

Same pattern as the combine (ADR-0025): one HLSL reimplementing both variants (macro `ES`), swapped at create time by hash, bind-time A/B on a hotkey. Gate: identical to Fox. Then contact shadows: a short screen-space ray march in depth from each pixel toward `cPSLight[0]` (sun direction, view space **HYPOTHESIS** until a debug view confirms), multiplied into `outShadow` before `outShadowRate`, with INI length/thickness/strength. Bend Studio's SSS (Apache-2.0) is the reference for the march; first version is a simple per-pixel PS march, not their wave-optimised CS.

### Consequences

Largest port so far (~540 instructions); a mistake shows as wrong sun lighting, so the A/B gate is essential. Point/spot lights unchanged.


### Amendment 2026-10-04 — redirect instead of port

Re-reading the sun PS: o0 is sun-only diffuse, and Fox already scales the sky-reflection part of o1 by the sun shadow. So we do **not** port the 540-instruction shader. At the sun draw (Draw or DrawIndexed hook, PS = either sun hash) we (1) draw Fox's sun PS unchanged into two temporaries (same size/RTV formats, cleared, blend off), then (2) draw `contact_shadows_ps.hlsl` with Fox's VS, blend and depth-stencil state into Fox's two light buffers: temporaries × contact shadow. Fox's code stays the source of truth (exact by construction, both variants covered). Cost: one extra fullscreen pass, two clears, two full-res temporaries. First redirect logs the sun draw's call type, blend and depth-stencil state (evidence). Hotkey **F4**. A real port stays the route for later specular work (GGX, specular occlusion).

### Amendment 2026-10-04 (2) — Bend Studio SSS replaces our march

Human asked to drop our march and use Bend's (permission to download given; Apache-2.0 confirmed in the file headers, `reference/bend_sss/`). Bend needs the sun projected like a vertex (`proj × (L, 0)`) and works in non-linear depth, so the dispatch list is built **on the GPU** by a 1-thread port of `BuildDispatchList` (`bend_setup_cs.hlsl`, verified against the CPU original: 200,000 random light positions, 0 mismatches, `tests/bend_dispatch_test.cpp`), then up to 8 `DispatchIndirect` of Bend's CS (adapted for SM5) write an R8 mask. The redirect composite multiplies Fox's sun by the mask. Space mismatch between Fox's light and projection would break Bend the same way, so the same build ships an axis diagnostic and an INI `light_axis` sign fix. F4 cycles ours → mask → axis diagnostic → Fox.
---

## ADR-0026 — Phase 4.4 ships SMAA 1x in place of Fox FXAA (DLAA paused)

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 4

### Context

DLAA paused (ADR-0024 amendment): without trustworthy sub-pixel object motion, Snake jitters/smears. AGENTS §4.4 fallback is a spatial AA (SMAA/CMAA2). Fox FXAA `b728ad3ba40157d9` is a single fullscreen `Draw(3)` (often on a deferred context), reads t0 (scene BGRA8, display-encoded) and writes rt0 with alpha = 0 (**VERIFIED** disassembly + DLAA observe).

### Decision

SMAA 1x, reference implementation (iryoku/smaa, MIT, downloaded with consent, `reference/smaa/`), preset High, luma edge detection, no predication, no stencil early-out. At Fox's FXAA draw (existing Draw hook) we run three passes with Fox's VS still bound: edges → RG8, blend weights → RGBA8 (AreaTex/SearchTex immutable), neighbourhood blend → FXAA's own rt0 (alpha 0). State we touch (PS t0–t2, s0–s1, b13, blend state, RT/DSV, PS) is saved and restored. `[smaa] enable`, hotkey **F5** (SMAA vs Fox FXAA live), `debug` view.

CMAA2 rejected for now: compute + UAV plumbing for similar quality.

### Consequences

- Edges are found and blended in Fox's display encoding (as FXAA does), not linear light. **HYPOTHESIS:** slightly darker blended edges than ideal; acceptable for a first build.
- If the human turns Fox AA off in the game menu, FXAA does not run and neither does SMAA.
- Cost: three fullscreen passes at native res (budget check pending, AGENTS §11).

---

## ADR-0025 — Tonemap: replace the live combine with a vanilla-exact copy, then edit the shoulder

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 4

### Context

Combine census (5 s bind counts): free roam binds **only** `b94d5406d4afc98b` = `DR_VolFog_TppTonemap_ps` once per frame; `9ce87aebefc479b5` and `d7138b85de8a18b7` appear briefly (**VERIFIED** `mgsvcs_core.log`). Its disassembly is 139 instructions: `AO·(spec + diffuse·albedo)`, VolFog atlas, alpha = `sqrt(L709/32)`, then TppTonemap per channel with params `cPSMaterial[0].xyz` (a, T, b). The curve parameters are live cbuffer values we do not know yet.

AGENTS §4.3 options: A edit the curve in the combine (preferred), B undo/redo after it, C 16-bit buffers.

### Decision

Option **A**, in two steps, same pattern as the grade (ADR-0022/0023):

1. Replace `b94d5406d4afc98b` at create time with our HLSL (same maths, same bindings, same output incl. alpha). Bind-time swap on **F11** (`[tonemap] probe`). Gate: F11 A/B shows no difference with `hue = 0`, `debug = 0`.
2. Tonemap options on top, all reading Fox's own (a, T, b) so mid-tones and the grade LUT stay valid:
   - `hue` (0..1): blend to a hue-preserving shoulder (curve on max channel, rgb scaled by one factor).
   - `debug`: magenta = pixel on the shoulder, cyan = channel ≥ 0.99. Shows how much of the frame the curve actually touches and whether the white sky comes from this pass at all (**HYPOTHESIS**: the sky is drawn by a later sky pass, not by the combine).

Only `b94d…` is replaced; other permutations (interiors, rain) stay Fox until the census shows them in use.

### Consequences

Any later curve change is one shader edit. If `debug` shows the sky is not from this pass, sky clipping is a separate item (sky shader), not a tonemap change.


### Amendment 2026-10-04 — measured curve, no curve change shipped yet

Debug readout: T ≈ 0.60, T + b ≈ 1.05, a·b² ≈ 1.0 (FINDINGS). Daylight frames sit almost entirely in the linear part and the sky is drawn after the combine, so reshaping the shoulder has little visible effect. The copy stays (verified identical, `hue = 0`) as the hook for later work (`hue`, exposure, Phase 5 lighting edits). Sky clipping moves to the sky pass (Phase 6).
---

## ADR-0024 — Phase 4.4 targets DLAA by porting the DLAA subset of Nexus 2615

**Status:** accepted (human yes 2026-10-03: "DLAA next")  
**Date:** 2026-10-03  
**Phase:** 4

### Context

ADR-0011 chose SMAA because no velocity or jitter was seen. The Nexus 2615 developer package (0BSD original code, notes `reference/prior_art/mgsv_dlss_2615.md`) uses a Fox velocity pass `6c3754e98c3381c0` that only runs with Motion Blur on, an FXAA insertion point `b728ad3ba40157d9`, and its own Halton jitter in a shadow copy of `cPSScene`. All three hashes are **VERIFIED created** on our exe (FINDINGS, 2026-10-03). Human GPU: RTX 4060 Laptop (DLSS capable). Our plugin hooks only `PSSetShader` (vtable slot patch); DLAA needs draw-after, command-list and constant-buffer hooks plus NGX.

### Decision

1. Phase 4.4 target = **DLAA (native resolution)**. No SR, frame generation or neural pass (needs exe RVA hooks / unclear licenses). SMAA remains the fallback for non-RTX GPUs or if this ADR fails.
2. **Port** from the 0BSD source into `mgsvcs_core`, rewritten to our style, in toggleable steps: (a) observe velocity pass + FXAA binds, (b) velocity debug view, (c) dump `cPSScene`, (d) jitter (shadow cb2), (e) motion build compute pass, (f) NGX DLAA evaluate after FXAA. Each step: INI toggle, offline validation, human check.
3. NVIDIA SDK + runtime DLL fetched by the user from NVIDIA/DLSS (pinned commit) under NVIDIA terms; never committed. MinHook only if vtable patching proves insufficient.
4. Do not run both mods at once (both hook the same context methods).

**Amendment 2026-10-03 (human "A go"):** order changed to (f-lite) DLAA with Fox's 8-bit rt0 motion, no jitter → (d) jitter → (e) float camera motion, so the risky NGX/command-list part is proven first. SDK fetched by `tools/fetch_dlss_sdk.py` (pinned NVIDIA/DLSS commit, SHA-256 checked) into gitignored `third_party/`; runtime `nvngx_dlss.dll` 310.9.1.0 (NVIDIA-signed) copied locally from the Nexus 2615 package. Bridge ported to `src/plugin/mgsvcs_bridge.h` (0BSD). Plugin now builds with `/EHsc /MD`.

**Amendment 2026-10-04 (two load hangs):** jitter v1 patched every main-camera cPSScene upload and was active from game start; float velocity v1 recreated textures at boot (also hit an unrelated 640x360 RT). Both hangs happened with changes active during startup/loading. The Nexus 2615 design avoids exactly this: (a) jitter is a **per-draw private copy** of b2, only for vertex shaders proven to project with cb2 rows 0–7 (and reconstruct PS, row 28 shifted), only into the main depth at full viewport, never the velocity pass; (b) nothing invasive until DLSS is proven live ("StartAfterMenu", `preciseMotionReady`); (c) 8-bit object velocity kept. Decision: jitter v2 ports (a)+(b) (classifier from `scene_shader.hpp`, 0BSD) with a DLAA heartbeat (< 300 ms since last evaluation); float velocity becomes opt-in (`float_velocity = 0`) and is tested alone later. Frame boundary = velocity draw (no Present hook, ADR-0008).

### Consequences

Requires Motion Blur On and Post Processing High+; we must neutralise Fox motion blur's visual effect if unwanted (**HYPOTHESIS**: can skip its composite). Deferred-context NGX evaluation needs the command-list cut technique (`command_bridge.hpp`) — the riskiest step. Grade v1 feedback is still open; finish it first or in parallel only on separate toggles.


### Amendment 2026-10-04 — DLAA paused

Human: Snake still jitters/smears after jitter v2 + float object velocity ("still same issue"); asked to pause DLAA and ship another AA so Phase 4 can close. All `[dlaa]` switches default to 0 (no NGX, no jitter, no float velocity textures, no observe hooks doing work). Code and findings stay; resume needs float object velocity from Fox's t3 writers (parked item). Phase 4.4 continues with a spatial AA (ADR-0026).
---

## ADR-0023 — Grade v1 on the matched pass; tonemap waits for combine asm

**Status:** accepted  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Our `47d41359f6b415ce` copy is **VERIFIED** identical to Fox. Its input is already 8-bit and clipped (bright sky 255/255/255 in human A/B), so a new tonemap here cannot recover highlights (AGENTS §4.3 option B). Real tonemapping is option A: edit the curve in lighting combine `b94d5406d4afc98b`, which we have not read.

### Decision

1. Grade v1 = INI `contrast` / `saturation` (1.0 = vanilla; shipped 1.05 / 1.10) + triangular dither (±1/255) before the 8-bit write. Alpha stays Rec.601 luma, computed before dither.
2. Same build dumps disassembly (`dump_asm`) for the combine and any PS whose debug name contains "tonemap". Tonemap route (A vs C) is decided from that evidence in a later ADR.
3. HDR display output is out of scope (swapchain changes; Present is off-limits with IHHook, ADR-0007/0008).

### Consequences

Dither only removes banding created at this step; banding already baked into the 8-bit input remains (**HYPOTHESIS**: most visible sky banding is upstream).

---

## ADR-0022 — Grade starts with a skip-LUT probe, not a new tonemap

**Status:** accepted (skip-LUT + HUD **VERIFIED**; keep-bloom mix coded, **UNVERIFIED**)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Bloom quality is parked (ADR-0021). Next Tier 1 item is tonemap/grading. Lighting combine 13288 already writes **LDR** 2146 (**LIKELY** tonemap inside). Grade `47d41359f6b415ce` (EID 15553) then reads `inImage` 2149 + `inColorLUT` 1578 + `inBloom` 2345. We do not have a decompile. A second tonemap on 8-bit colour would be a guess on top of Fox’s curve.

### Decision

1. First probe: bind-time swap on `47d41359f6b415ce` that **copies `inImage` only** (skip LUT and bloom mix). `[grade] probe=1`, **F10**. **VERIFIED:** `GRADE ON` = clipped white sky; `GRADE OFF` = Fox sun/haze. HUD label **VERIFIED**.
2. **VERIFIED:** skip LUT + add `inBloom` → arm glow returns; sky still clipped. Additive bloom mix is **LIKELY**.
3. Next probe: sample Fox FILTERLUT (16³ strip) + add `inBloom`. F10 should nearly match vanilla.
4. Do not replace FILTERLUT pack `2cd8477fb4cf8914` or the 16×16×16 volume.
4. Do not hook Present. Quality curve comes after this A/B.
5. Bloom stays vanilla (`[bloom] enable=0`).

### Risks

Wrong `inImage` slot = black or garbage. Skipping bloom mix also kills the sun orbs (expected for this probe). Offline only. Rollback: F10 or `probe=0`.

---

## ADR-0021 — Quality bloom parked

**Status:** accepted (parked)  
**Date:** 2026-10-03  
**Phase:** 4 (shelved; resume later)

### Context

Human: convolution-only bloom “doesn’t look good”; postpone. Prior A/B: luma cutoff = sky disc (veiling glare); local-peak extract = Fox hexagonal orbs and grass glow gone. Extract is LDR 8-bit; we never beat Fox’s own downsample. Chain and kill probe stay documented (ADR-0016/0017/0019).

### Decision

1. **Stop** quality bloom. `[bloom] enable=0`. Vanilla extract + blur + grade mix stay.
2. Keep the hashes, F9 kill (`probe=1`), and separable HLSL in tree for a later resume.
3. Do not start FFT bloom (still parked in ADR-0019).
4. Next Phase 4 item: grade/tonemap (ADR-0022).

### Risks

A later resume still cannot replace extract until it is decompiled. Offline only.

---

## ADR-0020 — Community Shaders–style menu is Phase 9, not a Present overlay

**Status:** superseded by ADR-0028 (menu built now, drawn at the final blit; still no Present)  
**Date:** 2026-10-03  
**Phase:** 9 (later); Phase 4 stays INI + hotkeys + corner HUD

### Context

Human asked for a menu like Skyrim Community Shaders: per-effect on/off, sliders, short descriptions. That *is* the right UX for a modular package named MGSV-CS.

Community Shaders can do it because **it owns** `IDXGISwapChain::Present` and draws ImGui there. We cannot: with IHHook installed, even a no-op Present hook **crashes** (ADR-0007/0008). IHHook already has its own ImGui. Our corner text is a blit-shader HUD, not a real menu (ADR-0018).

### Decision

1. **Should we?** Yes, as the shipping UI (Phase 9). Not before Tier 1 effects exist to put in it.
2. **Can we clone CS now?** No. Do not hook Present. Do not fight IHHook’s overlay.
3. **Until then:** `mgsvcs.ini` + F8/F9 + corner ON/OFF. Descriptions stay in the INI comments (and later a settings README). Optional later: live-reload INI on a key, or a Win32 window that is *not* D3D Present, or an IHHook ImGui tab **if** their ASI API allows it (untested).
4. Sliders that change shader macros still need a recompile or a constant buffer. A menu without a CB/reload path would only flip enable bits.

### Risks

Building ImGui “anyway” on Present will crash. A second overlay stack on IHHook can crash too. Offline only.

---

## ADR-0018 — Status HUD is a blit-shader overlay, not Present

**Status:** accepted (in-game **VERIFIED** 2026-10-03: corner AO/BLOOM ON|OFF)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Human asked for corner text showing which features are ON/OFF. Present overlays and even a no-op Present hook **crash** with IHHook (ADR-0007/0008). IHHook already owns Present/ImGui.

The last write to the swapchain is fullscreen blit EID 15989, PS `4ec0a8a72d2b4f2c` (`inImage` 2146 → 2523). That is a Fox pixel shader we can swap like AO.

### Decision

1. Do **not** hook Present. Draw tiny `AO ON|OFF` / `BLOOM ON|OFF` text inside a replacement of the blit PS.
2. `[core] status_hud=1`. Bind-time pick among four compiled variants (AO×BLOOM). F8/F9 update the next frame.
3. Same deploy as the bloom extract kill. Rollback: `status_hud=0`.

### Risks

Wrong blit slot = black screen. Offline only. HUD sits on top of the final picture, including the pistol widget.

---

## ADR-0019 — Convolution bloom is separable Gaussian in Fox’s ping-pong, not FFT

**Status:** accepted (superseded for quality by ADR-0021; convolution-only **UNVERIFIED**, not shipping)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Human asked for convolution bloom. Unreal-style **FFT / spectral** convolution needs extra full-size buffers and a compute pass we do not own. Fox already has a 480×270 ping-pong (14512 / 14527) after the extract. A separable 1D Gaussian is still a convolution (smear with a kernel, split into H then V). That fits the existing draws.

### Decision

1. **Do** replace 14512 `e0d3afb9baf01d49` with horizontal Gaussian and 14527 `6630cf9525bb2503` with vertical. **Do not** replace extract `c852433179703ced` on the quality path — human 2026-10-03: luma cutoff = sky disc, local-peak = OG orbs/glow gone. Those orbs live in Fox’s extract (LDR 8-bit). `probe=1` may still kill extract. Intensity scales the last convolution pass. Axis assignment is **HYPOTHESIS**; if the glow stretches the wrong way, swap the macros.
2. Keep the bright-pass extract on `c852433179703ced`. Keep Fox’s last blur 14594 and the shared copy 14611.
3. **Park FFT / physical-kernel convolution** until we have spare UAVs or a custom extra pass that does not hook Present.
4. F9 toggles extract + both convolution passes together.

### Risks

Wrong H/V = stretched halo. Shared hash = other blurs change. Offline only. Rollback: F9 or `enable=0`.

---

## ADR-0017 — Quality bloom edits the 480×270 generate, not the grade LUT

**Status:** accepted (generate hashes **VERIFIED**; extract-kill **VERIFIED** 2026-10-03; quality extract coded, in-game **UNVERIFIED**)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

F9 loud probe on grade `47d41359f6b415ce` **VERIFIED** that `inBloom` (texture 2345, 480×270 BGRA8) is the glow the eye sees. HUD still draws on top, so HUD is after grade. Colour Pass #19–#26 → 2402 → 15293 is a **different** pyramid and is not this glow.

Dump `analysis/frames/rdc_dump_bloom.txt` (same night field `.rdc`, no new capture):

| EID | PS hash | IO | Role |
|---|---|---|---|
| 14480 | `c852433179703ced` | 2146 1920×1080 → 2335 | Extract / first downsample |
| 14496 | `c852433179703ced` | 2335 → 2340 | Same shader, second filter |
| 14512 | `e0d3afb9baf01d49` | 2340 → 2335 | Blur ping-pong |
| 14527 | `6630cf9525bb2503` | 2335 → 2340 | Blur ping-pong |
| 14594 | `b800b16deb225457` | 2340 → 2335 | Last blur into 2335 |
| 14611 | `15ec856fdd2eaa32` | 2335 → 2345 | **Shared fullscreen copy** (also 15277 / Pass #10) |

### Decision

1. Keep vanilla colour-grade + FILTERLUT. Do not reimplement the LUT.
2. Do **not** replace `15ec856fdd2eaa32` — it copies other buffers too.
3. First probe: bind-time black on extract `c852433179703ced` (also hits 14496). F9. **VERIFIED (human 2026-10-03):** worked (HUD `BLOOM ON` = ours = halo killed). Quality extract (threshold + 4× downsample) now uses that slot; unique blur hashes stay Fox until needed.
4. No new RenderDoc capture unless in-game hash miss or graphic settings change.

### Risks

If `c852433179703ced` is also a general downsample, F9 may black more than bloom. Offline only. Rollback: F9 or `probe=0`.

---

## ADR-0016 — Bloom starts with a kill-composite probe

**Status:** accepted (15293 kill **VERIFIED** no visual; grade `inBloom` loud probe **VERIFIED** glow map)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

AO v1 works (F8). Next Tier 1 item is bloom. Extra High field frame: Colour Pass #19–#26 build a mip pyramid ending at 2402 (960×540 RGBA16). EID 15293 PS `7e121273c301f9d1` composites `inTexture0` 2402 + `inTexture1` 2259 (LDR copy) → 2146. Grade 15553 samples a separate `inBloom` 2345 (480×270).

### Decision

1. First probe: bind-time swap on 15293 to copy `inTexture1` only. `[bloom] probe=1`, **F9**.
2. **VERIFIED (human 2026-10-03):** looking at the sun did nothing. Log still captured/compiled/swapped 15293. That pass is **not** the visible sun glow (almost certainly overwritten by 15553).
3. Next probe: bind-time swap on grade `47d41359f6b415ce` to draw **only** `inBloom` (loud). Same F9. Do not guess mip hashes.

### Risks

Wrong slot = black or garbage. Offline only. Rollback: `probe=0` or F9 back to original.

---

## ADR-0015 — Screen-space shadows are Phase 5, not inside AO

**Status:** accepted (parked; not started)  
**Date:** 2026-10-03  
**Phase:** 5 (later)

### Context

Human asked if we can add screen-space shadows. GTAO is ambient (all-around hiding). Screen-space shadows march toward the **sun** and fill contact the 8192² shadow maps still miss (feet, small rocks). Combine already has a lighting path; sun direction lives in a constant buffer we have **not** dumped (`cPSScene` 480 bytes — layout unknown).

### Decision

1. **Yes, later.** Do not put sun-ray marches into the SSAO generate slot. That would mix two effects and make F8 A/B meaningless.
2. Wait until **Phase 5** (lighting / shadows), after Phase 4 AO is shipped, shelved, or blocked.
3. Needs: sun vector (dump `cPSScene` or lighting CB), a toggle, and a bind site that is lighting or a small extra pass — not `5d24a5d512d7ed88`.

### Consequences

F8 architecture can host a second hotkey later. No work now.

---

## ADR-0014 — Spatial GTAO, not another SSAO

**Status:** accepted (in-game **VERIFIED** 2026-10-03: F8 A/B shows extra contact; not claimed better than Fox SSAO)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

Fox already ships SSAO that reads the normal map at Extra High (CGWorld 2015, **HYPOTHESIS** for this build; generate PS `5d24a5d512d7ed88` **VERIFIED**). Cloning “better SSAO” is a sidegrade. Combine only samples a scalar `inOcclusion` R8 (**VERIFIED** EID 13288). There is no velocity buffer (**VERIFIED** field frame, ADR-0011), so temporal GTAO cannot accumulate. F8 bind-time swap is **VERIFIED**. Occlusion **0 = fully dark** (**VERIFIED** zero probe).

### Decision

1. **Quality target is spatial GTAO** (horizon search in the generate slot). Keep Fox’s blur H/V + upsample as the denoiser. Do not zero the upsample CS when `enable=1`.
2. **Not** full Jimenez GTAO: no temporal, no multi-bounce, no bent normals. Bent normals would need the combine shader (Phase 5).
3. `[ao] enable=1` arms GTAO generate. `[ao] probe=1` still forces the black-world zeros (debug) and wins over enable. F8 toggles ours vs original.
4. Texture slots come from `D3DReflect` of the original generate bytecode (`inDepthBuffer`, `inNormalBuffer`). FOV 60° and `zNear` 0.1, and D24 reversed-Z, are **HYPOTHESIS** until a capture proves them.

### Consequences

First shippable AO is a horizon pass writing RG16 visibility (1 = open). If it looks wrong, F8 restores vanilla. Next upgrades: radius/intensity from INI without restart, then (only if velocity appears) temporal.

---

## ADR-0013 — Bind-time AO probe + in-game F8 toggle

**Status:** accepted (in-game **VERIFIED** 2026-10-02: black vs vanilla on F8; log bind-time swap + `ao live=`)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

ADR-0012 swapped the SSAO generate pixel shader at `CreatePixelShader`. The log proved the hash match. The picture barely changed: constant RG **1,1** plus live blur/upsample/combine. Create-time replace also **cannot** toggle: the game keeps the probe object forever, and Fox records draws on deferred contexts.

We cannot draw an on-screen ImGui checkbox: Present is banned with IHHook (ADR-0007/0008).

### Decision

1. Keep the original generate PS and upsample CS objects. Compile zero-write replacements (`5d24a5d512d7ed88` PS, `627c7dcb7f702d48` CS).
2. Hook `PSSetShader` / `CSSetShader` on the immediate context **and** every deferred context (`CreateDeferredContext` / `CreateDeferredContext1` / `GetImmediateContext` / `GetImmediateContext1`). When the bound object is ours, choose probe vs original from `g_aoLive`.
3. `[ao] probe=1` arms this. **F8** (INI `hotkey`) flips `g_aoLive` without restart. A beep confirms the key. Restart is still required after changing `probe` or `hotkey`.
4. Same bind-time map is the future path for quality AO / bloom / grade replacements.

### Risks

Context vtable hooks can crash (same class of risk as Present). Offline only. Rollback: `probe=0` and restart, or `python tools/deploy.py --rollback`. Steam exe untouched.

---

## ADR-0012 — SSAO generate probe via CreatePixelShader hash swap

**Status:** superseded for the in-game probe by **ADR-0013** (log still **VERIFIED**; create-time replace kept only as history)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

SSAO generate is PS `5d24a5d512d7ed88` (EID 8657). Present is banned with IHHook. Magenta create-time swap is stable on small shaders (ADR-0009). We do not yet have a decompiled original, so we cannot ship a quality AO.

### Decision

If `[ao] probe = 1`, when `CreatePixelShader` sees that hash, return a tiny constant-RG pixel shader instead (runtime `D3DCompile`, same recursion guard as magenta). Default **0**. Not a visual upgrade — a hook proof. Rollback: `probe = 0` and restart.

### Risks

Signature mismatch can crash or black-screen AO. Offline only. Steam exe untouched.

---

## ADR-0011 — Freeze Phase 2A; TAA uses spatial fallback unless velocity appears

**Status:** accepted (human chose freeze 2026-10-02)  
**Date:** 2026-10-02  
**Phase:** 2A → 3

### Context

One Extra High night field capture (1.0.15.4) named and hashed SSAO, deferred combine, bloom (LIKELY), FILTERLUT + grade, likely SSR, and the swapchain blit. Reversed-Z is VERIFIED. There is **no** 1920×1080 RG16 velocity buffer. Camera CB contents were not dumped (RenderDoc 1.46 API). FXAA was not found on this frame.

Tier 1 still wants TAA (Phase 4.4). TAA needs motion vectors and (usually) projection jitter. We do not have those on this evidence.

### Decision

1. **Freeze Phase 2A.** Do not keep dumping this `.rdc` for new pass names. Open items (camera floats, FXAA hash, day/interior) wait for **Phase 2B** or a later capture.
2. **Enter Phase 3** (shared HLSL + debug views). Then Phase 4 starts with **AO**, then bloom, then grading; TAA last.
3. **TAA fallback:** unless a later capture shows a velocity map or jitter, Phase 4.4 ships **SMAA** (or similar spatial AA), not true TAA. Record a new ADR if velocity appears.
4. Courrèges “FXAA + velocity from depth” stays **HYPOTHESIS** for other scenes.

### Consequences

We can replace SSAO generate `5d24a5d512d7ed88` and upsample CS `627c7dcb7f702d48` without waiting for TAA. We will not claim TAA works.

---

## ADR-0010 — Patched offline copy for RenderDoc (Route D)


**Status:** accepted (human yes 2026-10-02; copy **VERIFIED**)  
**Date:** 2026-10-02  
**Phase:** 2A

### Context

Create-time dumps named buffers (D32, RGBA16F, three UAVs) but cannot bind a shader hash to a pass. Present is banned with IHHook (ADR-0008). Native RenderDoc injects `d3d11.dll` and needs the wiki CheckModuleHook bypass (ADR-0002 still forbids patching the Steam original).

### Decision (if accepted)

1. Leave `mgsvtpp.exe` **untouched**.
2. Copy it to `mgsvtpp_offline.exe` in the same game folder (Fox loads data next to the exe).
3. Apply **only** the wiki English 1.0.15.4 table edit on that copy: file `0x2B90AB`, `75 2D` → `EB 2D`. Never the six-byte JZ at `0x2BA642`.
4. Launch that copy from RenderDoc, Steam **offline**, **no FOB**.
5. For captures, temporarily rename IHHook `dinput8.dll` so RenderDoc is the only injector.
6. Delete `mgsvtpp_offline.exe` when done (`python tools/prepare_offline_copy.py --remove`).

Tool: `tools/prepare_offline_copy.py` (refuses to run without `--i-consent-offline-copy`).

**VERIFIED (2026-10-02):** after `--i-consent-offline-copy`, `mgsvtpp.exe` still `75 2D` at `0x2B90AB`; `mgsvtpp_offline.exe` is `EB 2D` at the same offset. Same file size 166517760.

**VERIFIED (human 2026-10-02):** RenderDoc 1.46 launched the copy and saved `captures/inbox/phase2a_field_exhigh.rdc` (field frame). IHHook was off for that session and restored after.

### Why not patch Steam `mgsvtpp.exe`

Rule 3 / 3b and ADR-0002. Steam verify still has a pristine file. Online/FOB stays on the original.

### Risks

Patched copy may still fail Steam, crash, or fail to start. Rollback is delete the extra exe; original is unchanged.

---

## ADR-0009 — Phase 1 tint without Present (create-time simple PS swap)

**Status:** accepted (visual **VERIFIED** on/off 2026-10-02; default off)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Present is banned with IHHook (ADR-0007/0008). `CreatePixelShader` dump is stable. Phase 1 still wants a reversible tint.

### Decision

If `mgsvcs.ini` `tint_simple_ps = 1`, after the game creates a pixel shader we D3DReflect it. If it is a pixel shader with **exactly one** `SV_Target` (index 0), no extra color targets, no `SV_Depth` / coverage, and bytecode **under 4096 bytes**, we return our solid magenta PS instead (created via the original `CreatePixelShader`, not the hooked path). Toggle off = pass through.

Does not hook Present. Default **0** until a human opts in.

**Visual VERIFIED (human 2026-10-02):** `tint_simple_ps=1` → overlay pink. `tint_simple_ps=0` → overlay normal (human). Log of the off launch: `CreatePixelShader hook installed` only (no `tint_simple_ps=1`). LIKELY ImGui; Fox world shaders start ~68 KB and were not replaced. Default remains 0.

---

## ADR-0008 — No-op Present hook (crash isolation)

**Status:** rejected (crashed)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0007 draw-in-Present crashed after `tint overlay shaders ready`. Dump-only launch then **worked** (human 2026-10-02). We still did not know if the vtable Present hook is lethal by itself.

### Decision (experiment)

Hook Present (same dummy swapchain scrape) but **do not draw**. INI `present_noop = 1`.

**Result (human 2026-10-02):** game **crashes**. Log: `Present no-op hook installed` then `Present no-op called`. The hook ran at least once, then the process died. Forced off (`kPresentHookAllowed = 0`). Dump-only stays.

**VERIFIED:** do **not** patch `IDXGISwapChain::Present` while IHHook already MinHooks it. Phase 1 tint must use another path (`CreatePixelShader` is stable).

Evidence: `analysis/frames/present_noop_crash.md`.

---

## ADR-0007 — Phase 1 tint is an additive Present overlay (not a Fox PS swap)

**Status:** rejected (crashed)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Dump works (ADR-0006, 720 hashes). Replacing an arbitrary Fox pixel shader with a 1-interpolator magenta program would mismatch vertex signatures and likely black-screen. Spec allows additive full-screen passes.

### Decision (experiment)

Hook `IDXGISwapChain::Present` (vtable slot 8) and draw a fullscreen magenta triangle before the original Present.

**Result (human 2026-10-02):** game **crashes**. Log reached `Present hook installed` and `tint overlay shaders ready`, so the overlay ran at least once, then the process died. Overlay is compile-time disabled (`kTintOverlayAllowed = 0`). Dump-only recovery **VERIFIED** (human 2026-10-02): game runs; `mgsvcs_core.log` ended with `CreatePixelShader hook installed` and no Present line. Next: ADR-0008 no-op Present.

HYPOTHESIS (ranked, **superseded**): no-op Present also crashed (ADR-0008). Do not hook Present with IHHook.

Evidence: `analysis/frames/present_tint_crash.md`.

### Not doing

Re-enabling this overlay until a no-op Present hook is proven stable. Putting `d3d11.dll` in the game root.

---

## ADR-0006 — Pixel-shader dump via dummy-device vtable scrape

**Status:** accepted (dump **VERIFIED** 2026-10-02 — 720 unique PS hashes)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0005 load is VERIFIED. Phase 1 still needs unique pixel-shader hashes, then a reversible tint. 3DMigoto-as-ASI is rejected (ADR-0004). MinHook source was not vendored yet (external download blocked in-session).

### Decision

From `mgsvcs_core.asi`, on a worker thread (not `DllMain`): create a throwaway D3D11 device, read `ID3D11Device` vtable slot **15** (`CreatePixelShader`, SDK `d3d11.h`), and swap that pointer for our function. Also QueryInterface Device1–Device5 and patch those vtables. Hash bytecode with **FNV-1a 64-bit**. Log unique hashes only to `mgsvcs_shaders.log`. Toggle: `mgsvcs.ini` `[core] dump_pixel_shaders`.

Does **not** write shader bytecode to disk (that would be a game-asset dump).

**Dump VERIFIED (2026-10-02).** 720 unique hashes. Evidence: `analysis/frames/mgsvcs_ps_dump.md`.

### Fallback (not needed for dump)

Vendor MinHook and hook the function prologue instead of the vtable slot if a later hook misses. Do not put `d3d11.dll` in the game root.

---

## ADR-0005 — First-party IHHook plugin (`mgsvcs_core.asi`) as shader-dump path

**Status:** accepted (load VERIFIED; dump VERIFIED — see ADR-0006)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0004: renaming 3DMigoto to `.asi` fails with Win32 1114. ADR-0003: IHHook r25 is the development loader (`dinput8.dll`). We still need a plugin the loader can `LoadLibrary`.

### Decision

Compile our own tiny plugin (`src/plugin/mgsvcs_core.cpp`) as `mgsvcs_core.asi`. First version only writes `mgsvcs_core.log` on `DLL_PROCESS_ATTACH`.

**Load probe VERIFIED (2026-10-02).** `ihhook_log.txt`: `Successfully loaded plugin 'mgsvcs_core.asi'`. `mgsvcs_core.log`: `mgsvcs_core: loaded`. No 1114. Evidence: `analysis/frames/mgsvcs_core_asi_load.md`.

Build: `tools/build_plugin.bat` (VS Build Tools 2026). Deploy: `python tools/deploy.py` → `MGS_TPP\plugins\mgsvcs_core.asi`.

### Not doing

Retrying 3DMigoto as an ASI. Putting `d3d11.dll` in the game root while IHHook is installed.

---

## ADR-0004 — Shader dump experiment: 3DMigoto as IHHook plugin (not `d3d11.dll`)

**Status:** rejected (2026-10-02)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

IHHook r25 already hooks D3D11 Present. Its log shows it searches `MGS_TPP\plugins\` (folder was missing). `CreateD3DHook` **errors if an unknown `d3d11.dll` sits in the game folder**, so Route A wrapper is incompatible with the IHHook host.

3DMigoto 1.3.16 (bo3b, GPLv3 tool) can hunt/dump/replace shaders. Stock `d3dx.ini` comments `hook=recommended` as **“Used in MGSV.”**

### Decision (experiment)

Keep IHHook `dinput8.dll`. Load 3DMigoto’s `d3d11.dll` as `plugins\3dmigoto.asi` (IHHook plugin loader). Put `d3dx.ini` next to the exe **and** next to the ASI. Settings we changed vs stock:

- `hook=recommended` on
- `load_library_redirect=0` (must not force a missing game-folder `d3d11.dll`)
- `hunting=1`, `marking_mode=pink`, `calls=0`

**Result:** IHHook found `3dmigoto.asi` and `LoadLibrary` failed with **Win32 1114** (`ERROR_DLL_INIT_FAILED`). No 3DMigoto overlay, no hunting keys, no `d3d11_log.txt`. 3DMigoto’s wrapper DllMain expects to be `d3d11.dll` (or its own Loader), not an ASI rename.

Files removed from the game folder; IHHook `dinput8.dll` kept.

**Next:** our own `.asi` under `plugins/` (`src/plugin/mgsvcs_core.cpp`). Compiled 2026-10-02 (VS Build Tools 2026); load still **UNVERIFIED**.

### Not doing

Placing `d3d11.dll` in the game root while IHHook is installed.

---

## ADR-0003 — Primary injection host (Phase 1, load proven; shader tint still open)

**Status:** accepted — load, dump, and Phase 1 tint (overlay) **VERIFIED**  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Route A (`d3d11.dll` wrapper) needs the wiki exe patch we declined. IHHook r25 loaded as `dinput8.dll` on unpatched 1.0.15.4: game runs, `Hooked D3D11`, ImGui draws.

### Decision

**Host:** `dinput8.dll` proxy + D3D11 Present (and later device/context) hooks, with runtime anti-hook handling if needed. Ship our graphics as our own plugin (or an `.asi` under `plugins/` once we write it). Do **not** install Infinite Heaven just to silence IHHook’s intro.

IHHook stays as a **development loader** for now (rollback with `deploy.py --rollback`). We still write our own shader/pass code; we do not fork IH as the product.

### Not decided yet

Hash-targeted Fox shader replacement (later). Phase 1 visual uses an additive Present overlay (ADR-0007). RenderDoc on a patched *copy* remains analysis-only, not the Steam exe.

---

## ADR-0002 — Gate P hook-check method

**Status:** accepted  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Wiki: TPP runs `fox::gr::dg::CheckModuleHook` on `d3d11.dll` around D3D11 setup. RenderDoc / ReShade-style wrappers generally fail. Spec prefers a **runtime bypass inside our plugin (Route C)** over a **patched copy** of the exe (needed by Routes A, B, D unless IHHook already handles it).

On this English 1.0.15.4 Steam exe the wiki **CheckModuleHook** signature is unique at file offset `0x2B90AB` with bytes `75 2D …` (`tools/verify_hookcheck.py`, `reference/prior_art/wiki_hook_check.md`). Vanilla install, no IHHook.

### Options (human chooses before any write to an exe)

1. **Runtime bypass / avoid `d3d11.dll` wrapper (preferred for anything we ship).** Load like IHHook (`dinput8` / ASI) and hook Present (and later device/context) without replacing `d3d11.dll`. If the check still trips, patch **in memory** of our process, never on disk. Nothing permanent in the Steam file.
2. **Patched *copy* of `mgsvtpp.exe`** using the wiki table (`75 2D` → `EB 2D` at file `0x2B90AB` only after a second verification). Backup the pristine file first. Offline only. Never patch the only copy. Needed if we want native RenderDoc and a 3DMigoto wrapper (Route A / D) to even start.

### Decision

**Option 1 (runtime / no on-disk exe patch).** Human chose the spec-preferred path (2026-10-02). `mgsvtpp.exe` stays the Steam original. We will not apply the wiki `75 2D` → `EB 2D` edit unless a later ADR re-opens a **copy-only** patch for analysis (native RenderDoc / 3DMigoto wrapper).

Injection follows IHHook’s shape: **`dinput8.dll` (or another non-`d3d11` proxy)** + MinHook on D3D11 Present/device, not a `d3d11.dll` wrapper. If `CheckModuleHook` still trips, we patch **in memory** inside our plugin, never the file on disk. IHHook **r25** changelog lists “Patched dx11 anti-hook measures” while shipping as `dinput8.dll`.

**Load probe (2026-10-02): VERIFIED.** Human: game runs; ImGui overlay. Log: `Hooked D3D11` on exe 1.0.15.4 EN, no `d3d11.dll` wrapper. `IH mod folder not found` is Infinite Heaven missing, not a D3D failure.

### Why this over a patched copy (for now)

- Matches AGENTS.md preference for Route C.
- Vanilla Steam file stays valid for verify / a future FOB copy.
- Human independently found [IHHook on Nexus](https://www.nexusmods.com/metalgearsolidvtpp/mods/1226) — that project is the existence proof that a `dinput8` proxy can load without replacing DirectX. We still write our own graphics code (MIT study + attribution, no asset scrape).

### Still allowed later (not now)

A **backed-up copy** of the exe plus the wiki two-byte edit, offline only, if Route C cannot dump shaders or native RenderDoc is required for Phase 2. That would be a new ADR, never the only Steam file.

### Notes

- Do not apply the six-byte JZ patch at old file `0x2BA642` — bytes do not match this exe.
- 3DMigoto `hook=recommended` (DarkStarSword) is Route A2, untested here.
- IHHook MIT; 3DMigoto GPLv3 if shipped.

---

## ADR-0001 — Phase 0 baseline

**Status:** accepted  
**Date:** 2026-10-01  
**Phase:** 0

### Context

The repository started as `AGENTS.md` only. We need a safe place to work that never edits the Steam install in-place, never commits game assets, and can be rolled back with one command.

### Decision

- All work lives in this git repository.
- `tools/deploy.py` is the only supported way to copy files into the game folder.
- Game path is stored in gitignored `config.local.json` (from `config.local.json.example`), not hard-coded.
- Deploy will **refuse** to copy `mgsvtpp.exe` or anything under `master/`.
- Payload is assembled in `dist/` (gitignored contents).
- Injection route (3DMigoto vs ASI vs custom hook) is **not** chosen yet; that is Phase 1.
- Target build remains Steam exe **1.0.15.4** / title **1.15**. Other copies are out of scope.

### Alternatives considered

- Editing files directly in `steamapps/common/MGS_TPP` — rejected: no rollback, easy to destroy a working install.
- Committing compiled DLLs and dumps — rejected: license, size, and "never commit game assets".

### Consequences

Phase 0 gate is a human-verified deploy + rollback of a harmless text file, plus an unmodified Steam launch. No overlay or shader replacement is expected to work until Phase 1.
