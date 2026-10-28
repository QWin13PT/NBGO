# Probe GI in game (ADR-0064 P4): build plan for approval

Status: APPROVED 2026-10-24 ("Approved: start P4-0 offline ..."). P4-0 done offline the same day (ADR-0064 amendment 7):
the GPU trace matches the CPU prototype; the sun memory passes with a 15 cm lift; the trace costs ~8 ms per million rays on
the laptop, about 4x the estimate below, so P4-0b (a cheaper trace, offline) comes before P4-1. No game code yet.
Human: "Yes: write the P4 in-game build plan (architecture, steps, costs, what stays off by default) for my approval before any
code."

## In plain words

The probes are a 3D grid of light-measuring points that stay fixed in the world around the player (1 m apart nearby, 2 m and
4 m farther out). Each one keeps adding rays through our voxel world over time and remembers how much light comes from every
direction. A pixel then takes the light of the 8 probes around it, skipping any probe behind a wall. Offline (P0-P3) this put
79-84 % of the light within 25 % of the path-traced truth outdoors (today 43-68 %) and 55-59 % indoors (today 22-25 %), with
no flicker standing still.

The build changes three things the game already has, adds one new system, and switches it all on only from a NOW TESTING
toggle:
1. the voxel world gets finer insides (6 cm "bricks") and also learns the walls behind you from the sun's shadow drawing;
2. every voxel surface remembers whether the sun reaches it, read from the game's own sun shadow map;
3. the probes themselves (new);
4. where the probes reach, their light replaces the game's ambient light; everywhere else nothing changes.

Step 0 runs offline before any game code: it measures what the probe rays cost on this laptop's GPU and checks the sun memory
idea. If either surprises, this plan comes back to you changed.

## What exists today (VERIFIED, code read 2026-10-24)

- **Voxel world** (`voxel_gi.hlsli`, voxelizer in `mgsvcs_core.cpp`): 6 levels of 128 x 64 x 128 cells (0.25 .. 8 m), one
  occupancy bit per cell in raw buffers set with InterlockedOr; static geometry persists (world-locked toroidal slots, erased
  only where the camera sees empty space, `voxel_carve_cs.hlsl`); characters in a per-frame layer. Each static G-buffer draw
  is re-issued once with our geometry shader (`voxel_vox_gs.hlsl`) and pixel shader (`voxel_occ_ps.hlsl`).
- **Surface memory + lit grid** (`voxel_rad.hlsli`, `voxel_light_cs.hlsl`): 64 x 32 x 64 cells per level at twice the voxel
  size (0.5 m finest), albedo + normal per cell remembered from the screen; a "path-traced" mode already shoots rays per
  surface cell with feedback (unlimited bounces) and uses Fox's sky map for escaping rays.
- **Ambient takeover** (`sky_light_ps.hlsl`): our copy of Fox's sky-light pass, swapped in at draw time.
- **Combine** (`b94d5406d4afc98b-ps_replace.hlsl`): a mode where our GI term holds the whole ambient (`g_vxP0.y`), the sun
  split from Fox's diffuse (t15 / t16), and an AO switch.
- **Sun shadow atlas**: already read by our soft sun shadows (`sun_shadow_soft.hlsli`); the shadow-space layout is known
  (FINDINGS Lighting 2026-10-06: cPSScene rows 12-14 basis, cascades by scale), so a world point can be looked up.
- **GPU profiler**: timestamp slots (`PROF_*` in `mgsvcs_core.cpp`) shown per pass in the menu.

## Architecture

### A. Voxel world upgrades (shared with today's voxel GI, which keeps working as before)

- **Bricks** (ADR-0064 amendment 3, point 1): 64 bits (4 x 4 x 4) per cell for levels 0 and 1 (the 32 m and 64 m windows),
  same toroidal slots as the occupancy bits. Written by `voxel_occ_ps.hlsl` from a 4x finer viewport on those two levels
  (the sub-cell bit from the pixel position and depth), two InterlockedOr on 32-bit words. Levels 2-5 stay whole cells.
  Offline (room 103702, sun from the shadow-map stand-in, 1024 rays): whole cells 13 %, bricks 54 % placed; at 4096 rays
  the bricks give 59 / 55 % in the two rooms.
- **Shadow-cascade draws voxelized, shapes only** (amendment 3, point 6): the sun's cascade draws hold the walls behind the
  camera (snapshot 103702: 23685 triangles within 8 m vs 4111 from the camera's draws). Re-issued like the G-buffer draws, but
  only for cascades 0-1 and only every 4th frame (static geometry persists, so a slower refresh still fills the world). No
  colour: a surface first known this way gets the mean colour of the surfaces seen near it until the camera draws it.

### B. Sun memory (amendment 3, point 2)

Per voxel side (6 per cell, levels 0-1): 8 bits of sun visibility, refreshed by a compute pass that samples Fox's shadow atlas
at 4 points on that side whenever the side lies inside cascades 0-2. Outside the cascades the side keeps its last value while
the sun has moved less than 2 degrees; a side never covered uses the voxel trace to the sun. Probe rays read this when they hit
a surface, so the sun reaches a room exactly through the gaps the game's own shadows let through, and the answer does not
change when the camera turns away.

### C. Probes

- **Grid:** three cascades of 32 x 16 x 32 probes at 1 / 2 / 4 m (32 / 64 / 128 m wide), fixed to the world: each cascade
  scrolls by whole probe cells (a probe never moves with the camera; the walk test showed placement moves the light by ~13 %).
  A probe entering the window starts from the coarser cascade's value, not from black.
- **Relocation and classification:** from the voxel world only (never from the camera): a probe inside geometry moves out (at
  most 0.45 of its spacing), one still inside stays off. Recomputed only when the bricks around it change.
- **Trace:** a compute pass (`probe_trace_cs.hlsl`, new) marches each ray through the occupancy bits and bricks (the DDA of the
  offline prototype, ported). Miss = Fox's sky map for that direction (as the path-traced voxel mode does); hit = the surface
  memory's albedo x (sun memory x sun + lamps from the lamp memory + the probes' own light at the hit point, last frame: the
  bounces). Characters are not in the probes' rays (the per-frame layer is skipped), but are lit by the probes.
- **Blend:** irradiance (8 x 8 octahedral texels per probe) and distance moments (16 x 16), blended in time with tau 1.7 s
  (frame-rate independent), faster for a large change (change detection, bounded). **Two rates**: a probe whose light has
  settled gets a trickle of rays with a 4x longer tau; a probe near a change (sun moved, lamp switched, bricks changed in
  reach, newly seen geometry) gets the full rate. Standing still with nothing changing = nearly frozen light.
- **Ray budget per preset** (cap per frame, shared by all probes, awake ones first): see Costs. The cap decides how many probes
  can be awake at the full 256 rays a frame (High: ~4 k); with more awake, they take turns. Offline, with tau 1.7 s: 256 rays
  a frame = 0 % of pixels > 1 % change per frame; 64 rays = 0 % > 3 % but ~10 % > 1 % (only while the light is changing).

### D. Apply (amendment 5: no AO on the probe light)

- In our sky-light pass: Fox's ambient x (1 - w), with w the probes' coverage (1 inside the cascades, fading to 0 over the last
  4 m of cascade 2).
- In the combine: the probe irradiance x w goes into the GI term that already can "hold the ambient" (the path-traced mode's
  route), with the AO not applied to it; lamps, sun, specular and Fox's ambient x (1 - w) unchanged, with today's AO.
- Today's screen-space GI and voxel GI are not added where w > 0 (they would double count); they stay where w = 0.

## Steps and gates

| step | what | visible in game? | gate (stop and report if missed) |
|---|---|---|---|
| **P4-0** offline, no game code | (a) the trace shader in HLSL run on a snapshot's voxel world in a D3D11 harness like `tests/emu/gi_emu.cpp`, timed on this laptop; its probe field vs the CPU prototype; (b) the sun memory (4 samples per voxel side, 8 bits) in the CPU prototype instead of the exact sun per hit | no | (a) same field within the ray noise; rays per ms measured indoors and out; (b) placed within 2 points of the exact sun per hit |
| **P4-1** voxel world | bricks (levels 0-1), shadow-cascade draws voxelized, mean-colour fill; debug view; profiler slot | no (debug view only) | snapshot: in-game bricks agree with the offline voxelization of the same frame on >= 95 % of occupied cells; cost logged |
| **P4-2** sun memory | the pass + debug view (sun-lit sides shown) | no | the debug view matches Fox's sun on screen (sunlit pixels lit, shaded ones dark) on >= 95 % of the pixels; cost logged |
| **P4-3** probes | relocate / trace / blend / scroll passes, debug view (probe spheres, irradiance), log line every 5 s (ms, awake probes, rays) | no | snapshot replay: the in-game probe field scores within 5 points of the offline prototype on the same frame; cost within the preset cap |
| **P4-4** apply | sky-light pass + combine changes, the menu row | **yes, NOW TESTING, off by default** | in-game flicker meter (photo mode, still): no more than +0.5 % of pixels > 3 % vs probes off; your A/B in the room and outdoors |

After P4-4 passes your A/B: the row moves from Developer tools > NOW TESTING to Light > Global Illumination (as a choice next
to today's GI), still off by default until you say otherwise. ADR-0063 H1 (eye adaptation) follows on the corrected light.

## Costs

**Measured so far (VERIFIED):** none of today's voxel passes has a GPU time on record (the log only holds the archived RTGI
v3: 19-28 ms). P4-0 measures the trace; P4-1 to P4-3 log every pass through the profiler.

**Estimates (HYPOTHESIS, to be replaced by P4-0's numbers):**

| | estimate | basis |
|---|---|---|
| probe trace | 1-3 ms at 1 M rays a frame; **MEASURED: ~8 ms (P4-0), 3.8-4.8 ms after P4-0b** (sun + lamp memories, skipping, brick boxes) | a software DDA on a 4060 Laptop; measured 110-152 M rays per second (P4-0), 210-265 M (P4-0b) |
| relocate + blend + scroll | 0.3-0.5 ms | 49 k probes x 320 texels, mostly idle (settled) |
| sun memory | 0.2-0.5 ms | ~100-300 k visible voxel sides x 4 atlas reads |
| bricks + cascade draws in the voxelizer | +0.5-2 ms | 4x finer viewport on two levels; cascade draws every 4th frame |
| apply | < 0.2 ms | 8 probe reads per half-res pixel |
| **total** | **~2-6 ms** | the ADR's earlier budget (update <= 1.0 ms, apply <= 0.3 ms) is likely too tight with bricks; P4-0 decides |

**Ray budget per preset** (the laptop is only the measuring tool, not the target): Low 0.25 M rays a frame, Medium 0.5 M, High
1 M. A full refresh of cascade 0 (16 k probes x 4096 rays) then takes about 1.1 s at High and 4.5 s at Low; that is the lag
after a big light change (the stability profile accepts ~2 s), not a flicker.

**Memory (estimate):** bricks 2 x 8 MB; probes 49 k x ~1.3 KB = ~64 MB (less with 8 x 8 distance maps on cascades 1-2); sun
memory ~12 MB; total ~90 MB of video memory.

## What stays off by default

- `[probe_gi] enable = 0` (new INI section; menu: Developer tools > NOW TESTING > Probe GI). Off = no new passes run, no extra
  voxelization, no change to any pixel: today's lighting exactly.
- The bricks and the cascade-draw voxelization run only while probe GI is on (they cost).
- Today's voxel GI, screen-space GI, AO and every current menu row keep working and keep their defaults; the safe-defaults
  button switches probe GI off.
- The menu key is added to `tools/deploy.py`'s MENU_SAVED_KEYS so a deploy does not reset it.
- Nothing old is deleted (keep old work): today's GI stays selectable after probes exist.

## What can still go wrong (said plainly)

- **Cost:** the biggest unknown; P4-0 answers it before any game code. If the trace is too slow, fewer rays (longer lag) or a
  smaller cascade 0.
- **First look at a place:** the light shifts once (offline: mean 10 %) while the voxel world learns a new room, spread over
  ~2 s, not a pop.
- **Indoor level:** offline the brick probes are ~10 % darker than the truth indoors (cause not found); P4-3's snapshot replay
  checks it first.
- **Thin cloth** (the tent): its jitter sits just over the gate (0.56 %); DLAA averages it, so it should read as softness.
- **Rooms never seen and out of the sun's cascades:** no walls known there yet; light can enter where it should not until seen.
- **Shared tree:** the plugin files are shared with other sessions; the probe code goes in its own new files
  (`mgsvcs_probes.h`, `probe_*_cs.hlsl`), with small hooks in `mgsvcs_core.cpp`, `mgsvcs_menu.h` and the combine.

## What I need from you

Approval of: the architecture (A-D), the step order with P4-0 first, the presets' ray budgets, and that everything stays off
by default. Optional, for the view gate: two Home snapshots in the same room facing the other way.
