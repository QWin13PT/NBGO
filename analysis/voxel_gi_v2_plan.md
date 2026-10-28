# Voxel GI v2: the voxel world owns the shade (ADR-0068, PROPOSED 2026-10-26)

Human, 2026-10-26: "The new ssgi isnt working that well, we should focus on improving the voxel instead".

## Where the voxel GI stands (VERIFIED unless marked)

What Light > Global Illumination: VOXEL runs in the human's install (`[voxel_gi]`: rt_gi 1, rt_light 1, multi_bounce 0.6,
rt_gi_intensity 0.3, ambient_keep 1.0, path_traced 0):

- **The game's whole ambient stays** (x our AO), and the voxel bounce is **added on top** at 0.3. The game's ambient already
  holds a flat, neutral "bounce": indoors it is 3.8x the true bounce (ADR-0029 amendment 2026-10-24), in the Mother Base
  container alley 1.89x the truth (4.2x on the floor, ADR-0064 amendment 13). The 0.3 is a fudge that makes the sum fit
  outdoors; it cannot fix rooms (no mix of today's parts placed more than 33 % of a room within 25 % of the truth).
- **The world is too coarse to let light in:** whole 25 cm cells close window bars and the gaps the sun comes through. Rays
  through the game's voxel world as it is today placed 2.5 % of a room within 25 % of the truth (level 0.13x); with 6 cm
  occupancy bricks and the sun taken from the game's shadow map, 54-59 % (exact triangles 64-65 %; ADR-0064 P1).
- **The sun through the voxels loses half the sun patch** even with bricks (295 of 655 sunlit pixels): the sun on the world
  must come from the game's shadow map, remembered per voxel side (ADR-0064 P1 point 2). Not built.
- **Mother Base is empty:** every Mother Base mesh shader takes bone inputs, so `vx_classify_vs` files it with the characters
  (per-frame layer, rebuilt every frame from what is drawn); the persistent world there holds 0 cells on levels 0-1
  (Africa: 23-29 thousand per level). The fix built for probe GI (bones unchanged for 3 frames = static) never ran: its
  30-second log line never appeared in 4 sessions with it on; LIKELY its per-frame counter (called from `HookPresent`) never
  advances, i.e. that hook is not the game's present path.
- **The sky through the world is read wrong** in the path-traced mode (`voxel_gi_cs.hlsl` / `voxel_light_cs.hlsl` `FoxSky`):
  the game's sky map is irradiance (per surface), read there as radiance (per direction): 0.79x looking up, 2.40x down
  (FINDINGS "the sky map is not radiance"; the probes' fix is in `probe_update_cs.hlsl`).

Scores so far against the path tracer (placed = pixels within 25 % after 9 x 9 boxes, main six snapshots):
today 24.7 % (level 1.59x), vanilla 23.5 %, screen GI v2 (ADR-0066 S1 replay) 35.7 %; rays through bricks + shadow-map sun
(probe prototype) 54-59 % in the rooms, 79-84 % outdoors, 84-85 % in the Mother Base alley (with a full world).

## Design (one system)

Inside the voxel volume, the ambient on screen = **sky light that reaches the pixel through the voxel world + light bounced
off the voxel world**, in physical units (no strength fudge), the game's ambient only where the voxel world has nothing to
say (outside the volume, cells never seen). Per pixel (no probe flatness), deterministic per frame (no screen history).

| piece | today | v2 |
|---|---|---|
| geometry | whole cells; Mother Base empty | + 6 cm bricks on levels 0-1 (built for probe GI, P4-1); bone-input draws static when their bones did not move (fix the static test's frame counter) |
| sun on the world | traced through the voxels | the game's shadow map, remembered per voxel side while it was in a cascade; the voxel trace only for sides never covered |
| sky on the world and at the pixel | tint x upward visibility; path-traced mode reads irradiance as radiance | sky radiance from the game's map (the probes' deconvolution), through the world |
| bounce | lit grid, multi_bounce 0.6 | lit grid fed back (last frame), unlimited bounces, physically normalised |
| gather | 6 cones, bounce only, x 0.3, added to the game's ambient | 6 cones carry sky + bounce = the whole ambient; at levels 0-1 the cone density from the bricks' coverage (gaps let light through) |
| contact | GTAO x screen bitmask (x0.36 in the alley) | the screen bitmask AO only inside the first cell (<= 0.5 m) |
| mix | Fox x AO + bounce | voxel ambient x contact AO inside the volume, fading to the game's at its edge |

Stability rules (feedback "stable, no artifacts"): no screen-space history; the lit grid's only time average is the world-space
bounce feedback; gates measured offline before building.

## Steps and gates

- **V0 (offline, no game change).** `tests/ref/ref_trace.cpp` gets a per-pixel mode through its game-like voxel world
  (REF_PROBE_VOXEL's world: the snapshot's triangles voxelised the game's way, bricks, shadow-map sun, sky radiance, lamps):
  (a) cosine rays per pixel = the upper bound of a voxel gather; (b) the GPU's method: 6 cones through a prefiltered density
  pyramid (bricks' coverage at levels 0-1). Variants: whole cells vs bricks, voxel sun vs shadow-map sun, with / without the
  contact AO, the mix at the volume's edge. Scored on the six main traced snapshots (Mother Base alley 124851, rooms
  103702 / 103725, tent 131609, open 131632, tower 131724) and the six older ones, with `tools/rtgi_score.py`'s measures,
  plus frame-to-frame change with a moving cone rotation if one is needed.
  Gate: main median >= 55 % placed at level 0.85-1.15x (today 24.7 %, screen GI v2 35.7 %), rooms >= 50 %, alley >= 60 %,
  outdoors no worse than today; cones within 10 points of rays (else the gather changes before V2).
- **V1 (in game, behind a switch, off by default).** Mother Base's world: find the frame point that really runs once a
  frame, fix the static test, log how many bone draws go to the persistent world. Gate: a Mother Base snapshot's
  `pg_occ.bin` holds thousands of cells on levels 0-1, like Africa; characters stay per-frame (the debug view).
- **V2 (in game, off by default).** The v2 gather + shadow-map sun memory + sky radiance + bricks as one choice: Light >
  Global Illumination: VOXEL v2 (VOXEL today unchanged and selectable). Gates: the in-game flicker meter (photo mode, camera
  still) no worse than VOXEL today; a snapshot replayed offline matches V0's (b) within 5 points.
- **V3 (human A/B, tuning).** A room with a light breach, the Mother Base alley, outdoors by day, dusk, night. Cost measured
  last (feedback "visuals first").

## Not in this plan

- Hardware ray tracing (ADR-0060, archived until the human brings it back).
- Screen GI v2 (ADR-0066): the human's verdict ends its tuning. Proposed: it leaves the Light menu (Developer tools > archived,
  off), per "keep old work"; its visibility-bitmask AO is the candidate contact AO for V2.
- Reflections (the voxel reflections stay as they are).

## Results and the in-game build (2026-10-26)

V0 (ADR-0068 amendment 1): rays 84.6 % / surface cache 74.4 % placed on the main six (today 24.7 %); cones 2.9 %; per-pixel rays
too noisy without history; sides at 25 cm required. V2 (amendment 2) is the surface cache: `src/plugin/mgsvcs_vgi2.h`,
`src/shaders/custom/vgi2_cs.hlsl`, deployed off by default as Light > Global Illumination: VOXEL 2, checked on a game snapshot
with `tests/emu/vgi2_emu.cpp` + `tools/vgi2_check.py`. Its limit now is the game's voxel world: 44 % of the visible surfaces
in the checked frame; V2 only replaces the game's ambient where the world knows the surface. Next: why whole buildings are
missing (the census log line), then Mother Base (V1).
