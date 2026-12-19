# DECISIONS

Architecture Decision Records. Newest first.

---

## ADR-0077 — Leg waves: Crest's dynamic waves + foam simulation around the Mother Base legs, on ocean v2

**Status:** PROPOSED 2026-10-30. Licence checked the same day (below). **C0 BUILT + all gates PASSED 2026-10-30**
(amendment 1). Waiting on the human's lab A/B. Nothing in the game yet; not committed.
**Date:** 2026-10-30
**Phase:** water (ocean v2 follow-up, ADR-0067).

### Amendment 1 (2026-10-30): C0 built, gates passed

- **Files (all new except the three sea shaders):**
  - `src/shaders/custom/leg_waves_cs.hlsl` has four entries: `boxes_main` (legs as boxes, lab / tests), `water_main` (v2's
    horizontal displacement + the water's velocity from its change since last frame, plus the legs' signed distance +
    outward normal, searched 4 cells), `step_main` (Crest's wave step + the leg push), and `foam_main` (Crest's foam +
    impact foam, carried by the water; output = height, ripple displacement, foam).
  - `tests/leg_waves_sim.h` is the driver: a 256 × 0.25 m window around the camera, fixed 60 Hz steps, at most 8 per frame.
  - `tests/leg_waves_gpu_test.cpp` + `tests/run_leg_waves_test.bat` run the gates.
  - The lab (`tests/ocean_lab.cpp`, ocean model "v2 with the game's shaders") has a *Leg waves* panel, plus
    `OCEAN_LAB_LEGWAVES="on push impact pinch"` and `OCEAN_LAB_DT` (a fixed step for self-tests).
- **Window is not toroidal.** The passes read the previous state at texel + shift; anything outside the window reads 0.
  Our older field (`water_field_cs`) takes its Laplacian neighbours with `& (FN-1)` on toroidal addressing. Its texture
  edge is not the window edge, so the window's low edge has the high edge (64 m away) as a neighbour. That is the leak
  the plan suspected, now **confirmed by reading the code**, not measured.
- **Sea shaders (inert in the game):** `ocean2_game.hlsli` gains `g_o2I` (row 14: window origin, cell, on) and `g_o2J`
  (row 15: strengths) plus `Ocean2LegWaves()` at t33. `ocean2_grid_vs.hlsl` adds the ripples' height + displacement.
  `ocean2_ps.hlsl` adds their tilt and puts their foam into the contact-foam transfer. The plugin fills row 14 with
  zeros and row 15 is past its 240-byte buffer (out-of-bounds cbuffer reads return 0), so **the game draws exactly as
  before** until C1/C2 bind them. The contact-foam path is unchanged when leg foam is 0. The sea PS takes 7.7 s to
  compile (HEAD: 6.8 s, +0.9 s).
- **Gates (synthetic Gerstner wave 0.7 m / 30 m, four 8 × 8 m legs; all PASS):**

| Gate | Result |
|---|---|
| 1 stable, 10 min at 30 / 60 / 144 fps | 0 NaN; max ripple 0.18 m; energy last minute / minute 2 = 0.956 (all three) |
| 2 frame rate | ring radius after 2 s = 1.961 m at all three rates (spread 0.0 %) |
| 3 no wrap | 0.0000 % of a drop's energy reaches the opposite 8 m strip; 0.2 % left in the window after 30 s |
| 4 physics | ring speed 0.887 m/s vs grid wave speed 0.884 m/s (+0.4 %) |
| 5 moving camera (added) | camera at 5.6 m/s for 2 s: ring radius about its world centre 1.961 m = still camera |

  Reported: energy at 30 / 144 fps = 1.000 / 0.999 × the 60 fps run; foam > 8 m from the legs 0.000.
- **Tuning (by the test's numbers + a lab look):** push 1 gave 5 cm ripples and a hairline of foam. Defaults are now
  **push 3** (ripple peak 0.15 m 0.5-1.5 m from a leg), **impact foam 4, band 2 m** (foam mean 0.21 there). Lab shot
  `build\ocean_lab\lw_ab.png`: off = the contact line only; on = a white-water ring round the leg's foot with ripples.
  The foam is smooth (little texture). That is a look question for the human's A/B.
- **Known limit (as the plan said):** one grid holds one wave speed (0.88 m/s at 0.25 m cells). Rings pushed out at
  the incident wave's period come out shorter than real deep-water waves of that period (≈ 4 m instead of ≈ 30 m).
  They read as slap ripples. The long scattered waves would need C4's coarser grid.
- **Not measured:** the GPU cost of the four passes (the lab's FFT timer moved 0.02 ms, which is not a measurement).

### Context

- **The ask:** human, after an open-source shader shortlist: "Yes, plan Crest legs". The legs' effects "need improvement".
- **Source:** Crest Ocean System 4 (`github.com/wave-harmonic/crest`, branch `master`). **MIT, "Copyright (c) 2019 Wave
  Harmonic and contributors"** (LICENSE read 2026-10-30). Crest 4 targets Unity's built-in renderer. Crest 5 is a paid
  Asset Store product: **do not use anything from it**. Files read: `Shaders/Resources/UpdateDynWaves.compute`,
  `UpdateFoam.compute`, `Shaders/OceanInputs/Resources/DynWavesSphereWaterInteraction.shader`,
  `Scripts/Interaction/SphereWaterInteraction.cs`, `Scripts/LodData/Settings/SimSettingsWave.cs`.
- **What the legs have today, under ocean v2 (FINDING, code read 2026-10-30):** our interaction field
  (`water_field_cs.hlsl`: wave equation, wave impacts, spray bursts, foam flakes, wet line) **does not run while ocean v2
  is on**. `mgsvcs_water.h` gates it with `oceanObs = !v2 && ...`. So at Mother Base the legs get only:
  - contact foam: a screen-depth band in `ocean2_ps.hlsl`, with no memory and no motion of its own;
  - waterline weathering;
  - caustics, which read **the previous sea's FFT**. That FFT still runs only for them (`ocean2_run` comment), so the
    caustics are not in step with the waves you see.
  No ripples leave the legs, the wet line is not updated, and nothing hits the legs.

### What Crest does that we want (plain words)

1. **Dynamic waves** = a small extra water surface simulated on a grid, added on top of the big FFT waves. Each cell
   stores height and vertical speed. Each step, every cell is pulled toward the average of its four neighbours (the
   *wave equation*), so a bump spreads out as rings. Crest's version is better than ours in four ways:
   - **Wave speed from physics:** deep-water speed for the shortest wave the grid can hold (2 cells), `c = sqrt(g λ / 2π)`.
     Ours uses a hand-set constant.
   - **Courant clamp:** `c ≤ 0.7 · cell / dt`. *Courant number* = how many cells a wave may cross per step. Above 1 the
     simulation blows up. Ours has no clamp, only a ±0.6 m height clamp.
   - **Fixed simulation rate** (60 steps/s, sub-stepped). The waves look the same at 30 or 144 fps. Ours steps with
     the frame time (up to 50 ms).
   - **Edge feather + NaN reset:** waves fade out near the window edge, and any non-finite cell is zeroed. Ours is
     toroidal (wraps around), so its neighbour lookups wrap too. HYPOTHESIS: a ripple leaving one edge comes back in on
     the opposite edge, 64 m away. The C0 lab will measure this.
2. **Object interaction:** an object pushes the water with a force shaped by its outline. The push is up/down from
   vertical motion, and *ahead up / behind down* from motion relative to the water. It uses a falloff that stays
   smooth at any grid size (`InteractionFalloff`, after Ottosson's band-filtered step). A Mother Base leg does not
   move, but the **water moves past it** (the FFT waves' orbital motion). So relative velocity = minus the water's
   velocity at the leg, and each passing crest radiates rings from the leg. Cells inside a leg are walls, so rings
   also reflect off the legs.
3. **Foam simulation:** a foam texture that remembers. Each step: last step's foam × `(1 − fade · dt)`, plus new foam
   where the surface is pinched or overlapping, plus foam near solid things. *Pinched* means the determinant of the
   displacement *Jacobian* is low. The Jacobian measures how much a patch of water is squeezed (< 1) or folded over
   (< 0); it is the classic whitecap test. Because the dynamic waves are part of the displacement, **ripples that
   steepen off a leg make their own foam**, and the foam lingers and fades. That is the look the screen-space band
   cannot give.
4. **Horizontal displacement** of the dynamic waves along their slope (`_horizDisplace` 3, clamp 0.3), so the ripples
   have sharp crests, not sine bumps.

### Decision

- **Port Crest's solver, interaction and foam into our existing field** (`water_field_cs.hlsl`). We do not add a second
  system. Our field's parts that Crest lacks stay: obstacle marks from Fox's depth, wave impacts, spray, foam flakes,
  wet line, rain rings. One coherent, scalable system (human goal 2026-10-21).
- **Everything reads ocean v2's displacement** (t21 maps) instead of the previous sea's FFT: field impacts, spray, wet
  line and the leg caustics. Once nothing reads the previous FFT, it stops running under v2 (kept for
  `ocean_model = 0`; never deleted).
- **v2's surface adds the field:** height (+ horizontal displacement) in `ocean2_grid_vs.hlsl`, slope + foam in
  `ocean2_ps.hlsl`. The field's foam goes into `srf.foamRaw` before the same transfer the contact foam uses (human
  2026-10-26: leg foam = the waves' own foam).
- **New layer, off by default**, one menu row Water > Sea > *Leg waves*, A/B alone.
  Contact foam stays the fallback when it is off.
- **Attribution:** every ported file keeps a header naming Crest Ocean System 4, Wave Harmonic and contributors, MIT,
  and the source file it came from. The repo has no third-party notice file yet; add one before release (shared with
  GodotOceanWaves, Phantom FX, CinematicDOF).

### Steps (each with a measured gate; offline first; automatic in-game runs, no per-step human tests)

| Step | What | Gate |
|---|---|---|
| C0 | **Lab** (`tests/ocean_lab.cpp`, which already has 4 legs of 8 × 8 m + deck, "no interaction yet"): Crest solver in a copy of the field CS; forcing from v2's water velocity at the legs; legs as walls; field height / slope / foam added to v2's surface | **Stable:** 10 min of simulated time at 30 / 60 / 144 fps, no NaN, field energy bounded. **Frame-rate independent:** ring radius after 2 s within 5 % across the three rates. **No wrap leak:** energy that leaves one edge and appears on the opposite edge < 1 %. **Physics:** ring speed within 10 % of deep-water speed for its wavelength. Then human A/B in the lab: today's contact foam vs leg waves |
| C1 | **Rewire in game** (no new look): field, impacts, spray, wet line and caustics run under v2 and read v2's displacement | Autotest at Mother Base: field runs every frame, impacts in step with v2's crests (impact time vs crest-at-leg time, cross-correlation peak at lag 0 ± 1 frame), 0 NaN |
| C2 | **Crest solver + interaction + foam in game**, behind *Leg waves* (off) | Autotest: same stability numbers as C0 in game; GPU cost of field + foam measured (the 4060 Laptop is the measuring tool, not the target); human A/B at Mother Base |
| C3 | **Remembered legs:** a world-space obstacle cache that keeps a leg once seen and clears a cell only when it is seen as open water, so legs off screen or behind Snake keep making waves | HYPOTHESIS to test first in C2's autotest: obstacle cells flicker as the camera turns (count of cells that toggle per second) |
| C4 | Optional: a second, coarser field (e.g. 1 m cells, 256 m) for views from the deck, where the 64 m window is too small | Only if the human sees the window's edge from the deck |

### Open questions

- **The FFT waves still pass through the legs.** Crest has the same limit: the leg makes new rings, but the big waves
  behind it are not shadowed. A *wave shadow* (damping the FFT height in the lee of a leg) is a possible C5, not in scope.
- **Water velocity from v2:** finite difference of two frames' displacement at the leg (cheap, one extra map read) vs
  analytic from the spectrum (exact, more work). C0 picks by measurement.
- **Forcing scale:** Crest's object weight is tuned for boats (`3.75 × weight`). A leg standing in 1-2 m waves will need
  its own scale. Tuned in C0 against the look, not guessed.
- **ADR number:** parallel sessions share this file. If another session also took 0077, renumber this one.

---

## ADR-0076 — FPS mode: the game's own camera turned by the mouse, placed at Snake's head, the body follows

**Status:** PROPOSED 2026-10-30. F0a (feasibility probe, log only) BUILT + DEPLOYED 2026-10-30, `[fps] probe = 1` in the
human's install (repo default 0). Nothing changes on screen. Run 1 read the same day (`analysis/fps_recon.md` §4): camera
pitch = -ctrl +0x268 / +0x270 / +0x278 (radians, r -1.000), yaw LIKELY the floats after them, head pick too noisy;
F0a-2 (wrap-proof yaw test, rigid-checked heads, view-line pick) run 2 (§5): **yaw = -ctrl +0x26C / +0x274 / +0x27C**
(radians, R 1.000): Q1 PASSED. Q2 PASSED narrowly (head in 91 % of gameplay frames, soldiers can be mis-picked). Next:
F0a-3 = write watch on the angle pairs + Snake's own transform, then F0b. F0a-3 BUILT + DEPLOYED 2026-10-30 (recon §6).
**F0a-3 read (recon §7):** the camera turn is FUN_1411115a0; **ctrl+0x270 / +0x274 are THE angles** (+0x268 / 26C a
copy for the view, +0x278 / 27C last frame); **with a mouse the game already turns 1:1** (no acceleration / smoothing;
the gamepad path has dead zone, curve and acceleration). Snake's record = his physics body (rotation set by an
integrator). The head from draw tables FAILED for Snake (his face mesh is head-only; run 2's 91 % were staff): Q2 reopened.

### Amendment 1 (2026-10-30, after F0a-3)

- **Rotation:** the mouse path is already direct, so F1 does not replace it. The FPS camera keeps the game's turn
  (aim, HUD and limits stay native). F1 changes the camera's *position* and, where a state clamps yaw to the body
  (B+0x204 bit 20), the clamp. The gamepad path keeps its curve; a "raw stick" option can come later. `rotVelMax`
  (`ChangeCameraParameter`) is not needed for the mouse.
- **Body:** never write the body quaternion (the physics integrator owns it); find the movement controller's wanted
  facing (the code that feeds FUN_141ad2900) in F0b.
- **Head:** from Snake's own draws (origin near his body record), all head rows, clustered per frame.

### Amendment 2 (2026-10-30, community research, `analysis/fps_recon.md` §8)

- **Head (replaces amendment 1's draw route):** from Snake's model on the CPU. Bone matrices at model+0xE0, model world
  at model+0xA0, as the game's own FUN_140216050 combines them (layout from V_Framework, MIT, verified in Ghidra). Same
  frame, no draw tables. Next: the path from the player to his model.
- **Head hiding:** prefer the engine's own first-person rule (mesh group MESH_head hides in the subjective view) over
  collapsing bones.
- **Arms / weapon fade:** try the game's own fade distance (`alphaDistance`, `SetAroundCameraMaxDistanceForAlphaExamination`)
  first. This is the problem every existing TPP first-person mod left open.
- **State switching (F3):** wrap the engine's Lua camera-event callbacks (StartCameraAnimation / StopCameraAnimation,
  SetHighSpeeCameraOnCQC*). Footstep / landing callbacks + `Player.RequestToSetCameraNoise` cover head bob, landing dip
  and recoil shake.
- **Names:** IHHook / V_Framework tables now; ask for the shared named Ghidra project (Modders' Heaven Discord, human).

### Amendment 3 (2026-10-31, F0b + F0a-4/5, `analysis/fps_recon.md` §10-11)

- **F0b PASSED.** Writing the controller's yaw (ctrl+0x274, negated radians) turned the gameplay camera exactly +30.0 deg
  on all 9 presses and the game kept the value. Human: "Yes, on target" (shots landed on the crosshair right after a
  nudge). Q1 is fully answered: **the FPS camera can turn the game's own camera, and aim / HUD follow.**
- Head from the model (F0a-4): the first scan ran during a mission load and found nothing. F0a-5 (later and repeated
  scan, 8-byte steps, near-miss log) deployed, waiting for a session. ~~The game's hash of SKL_004_HEAD = 0x05e6e040~~
  (wrong, see amendment 4).

### Amendment 4 (2026-10-31, F0a-5 run + F0a-6, `analysis/fps_recon.md` §12)

- F0a-5 found 0 models in 3 scans. Cause: the value searched as "the game's hash" (exe+2c93550) is not a hash (it changed
  between sessions; FUN_14206cd90 stores `FUN_14001d920("SKL_004_HEAD", 2)` there). The model's list holds
  `(uint32)StrCode64`, and StrCode64 = FUN_141a098b0 (IHHook + V_Framework tables agree for 1.0.15.4).
- F0a-6 (deployed, log only): hashes computed by the game's own functions; models found by their hash list (hash hits,
  then the pointers to them = model+0xE8), not by a guessed world matrix. Q2 still open until it runs.

### Amendment 5 (2026-10-31, F0a-6 run + F0a-7, `analysis/fps_recon.md` §13)

- **Q2 ANSWERED: the head comes from Snake's model on the CPU** (head hash 0xc3a88a1b; model layout confirmed in game:
  +0xA0 world with the origin at his feet, +0xE0 bones in model space). Read in 3 259 / 3 259 live frames, never lost;
  0.41-1.55 m above the feet across stances. Two models share his world (13 and 57 bones, head index 2 in both).
- A 6 s memory scan per load is not a product: F1 needs a pointer path. None within one hop of the player. F0a-7
  (built, log only) searches up to 3 hops from the player and its parts, then re-checks each chain every frame.

### Amendment 6 (2026-10-31, F0a-7 run + F0a-8, `analysis/fps_recon.md` §14)

- The game's own first-person camera sits ON the head bone (within ~1 cm over 1 347 frames): F1's eye = SKL_004_HEAD.
- Two 3-hop chains from the player reached Snake's model and held 4 396 / 4 396 frames, then both broke at a loading
  screen although the model itself survived it. F0a-8 (deployed, log only) logs which hop changed (with vtables) and
  searches again after a break, to find a route that survives loads (or show that F1 must re-find the model per load).

### Amendment 7 (2026-10-31, F0a-8 run, `analysis/fps_recon.md` §15): Q2 CLOSED

- **Head = SKL_004_HEAD (by hash; index 4) of Snake's body model at `*(record + 0x700) - 0xA0`**, the record coming from
  the game's own getter FUN_140af1130. Held through three loading screens (ACC <-> field): Snake's head model in
  16 514 frames, null for exactly one frame per load. The body model is 153 bones, class vtable rva 20f4d90; it and
  the record are rebuilt at each load. Routes through player+0x50 do not survive loads. No memory scan in F1.
- F0 open: Q3 (steer the body's wanted facing instead of its physics rotation).

### Amendment 8 (2026-10-31, human: "Build F1"): F1 BUILT + DEPLOYED, untested

- **Placement changes from the Decision's "move the controller's position" to the game's own around camera in manual
  mode** (`Player.SetAroundCameraManualMode` / `...Params` / `Update...`, recon §1 + §8: the lever every TPP
  first-person mod uses). The game still computes the camera, turns it with its own mouse / pad path and aims from it;
  we only feed its target. Ghidra (`fps_f1_around`): Params writes target exe+2c1c0c0, Update copies it to +0d0 and sets
  flags exe+2c1c1e4 bit 1; bit 0 = manual mode on.
- `src/plugin/mgsvcs_fps_cam.h`, a Lua module like photo mode's pause (`mgsvcs_photolua.h`): wraps
  TppMain.SetUpdateFunction (never in FOB); Ctrl+Shift+U on -> SetAroundCameraManualMode(true) + Params{distance 0,
  target = head, targetIsPlayer false, targetInterpTime 0, ignoreCollisionGameObjectName 'Player', alphaDistance,
  rotationBasedOnPlayer false, interpImmediately} + Update; then every frame on the game's Lua thread the C step writes
  the target the way Update does (only while bit 0 is set). Off / photo mode / FOB -> SetAroundCameraManualMode(false).
- Eye = the body record's position now + (head bone - record), smoothed `[fps] smooth_ms` 60 (only the animation's bob
  is smoothed, never the body's motion); `eye_forward` / `eye_up` 0 (the game's own eye is the bone, §14).
- Head hiding in F1 = the game's near-camera fade (`alpha_distance` 0.6, its Lua default); arms / weapon = F2.
- Self-check every 15 s while on: "mgsvcs_core: fps camera (15 s)": targets written, frames without a head, and the
  game camera's distance from our target (mean / max / within 5 cm). Gate: camera within 5 cm of the target in
  > 90 % of frames, then the human's "feels responsive", no nausea.
- `[fps] camera = 1` in the human's install (deploy.py keeps it); the F0 test keys probe / nudge dropped from deploy.py.

### Amendment 9 (2026-10-31, F1 played): F1 WORKS; F1.1 focal length

- Human: "Feels good ... its responsive"; "The fov is way to low"; "cant see the body"; right click "goes to over the
  shoulder". Log: target written every frame, head never missing; the game camera within 5 cm of the target in
  86-90 % of frames (100 % in the last 407), single frames up to 1.7 m off (likely the aim camera taking over).
- **F1.1 (built + deployed 19:36):** the manual camera's `focalLength` (default `[fps] focal_mm` = 16, the game's third
  person uses 21), Ctrl+Shift+O wider / Ctrl+Shift+P narrower in game, 1 mm a press, saved to the INI (deploy.py keeps it);
  the module applies Params again when it changes.
- No body + over-the-shoulder aim are F2: aim -> hand over to the game's own first-person sights; show body / arms with
  only the head hidden (today the near-camera fade, alpha 0.6, hides everything).
- The helicopter-landing freezes the same evening (4 in a row) were not F1 (froze with `[fps] camera = 0`) nor the
  add-on's 17:47 edits (froze with the 12:55 add-on); then a landing worked (human: maybe the map zone).

### Amendment 10 (2026-10-31, human: "Start F2"): F2 recon step deployed

- Ghidra (`fps_f2_1`): the Player Lua library has no call that forces the first-person camera (only the PlayerCamera
  enum "Subjective" and the disable flag SUBJECTIVE_CAMERA); UpdateCamera (exe+1115ED0) is 13.6 KB, too big to read the
  mode switch out of statically first.
- **Aim probe (`[fps] aim_probe`, log only, on in the human's install):** with our camera off, the camera's distance
  from the head sorts frames into the game's first-person aim (< 0.15 m) and its shoulder aim (0.3-1.5 m); snapshots of
  the player object (8 KB), camera controller (4 KB) and camera globals exe+2c1c000 (1 KB); every 15 s the bytes that
  hold one value in every first-person snapshot and another in every shoulder one (single-bit flips first). That byte
  is what F2a sets when the player aims in our first person.
- **Near fade live:** Ctrl+Shift+K less / Ctrl+Shift+L more (0.1 m a press, saved to `alpha_distance`, applied at once),
  to see what of the body shows; hiding only the head comes after (F2b).
**Date:** 2026-10-30
**Phase:** side project (gameplay).

### Context

- **The ask:** human: "a real fps mode thats fun to play, reponsive and not just a camera placed on the eyes", then
  "Yes, start F0".
- The game already has a first-person view while aiming (the `Subjective` player camera). Existing mods hang a camera on
  the head and let the third-person game run under it. The result is jitter, aim that doesn't match the view, and a body
  that turns late.

### Decision (architecture; each step off by default, A/B alone)

- **The game's camera stays the owner.** The mouse writes the controller's own yaw / pitch (player + 0xB8, recon §1),
  so the game's aim, Snake's turning and the HUD keep agreeing with the view. We only move its position (to the head)
  and cap / remove its smoothing (`ChangeCameraParameter` rotVelMax, recon §1). We do not override the final camera
  struct the way photo mode does.
- **Position = Snake's head joint from his own bone uploads** (recon §2), smoothed. Rotation never comes from the head.
- **Body:** the body turns toward the camera past a dead zone (about 60 degrees), as fast as the game allows. Aiming hands
  over to the vanilla `Subjective` view (sights already line up there).
- **Head hidden** by collapsing the head / hair / headgear slots in the G-buffer and velocity passes only. The shadow
  passes use their own buffers (motorcycle recon P1), so the shadow keeps its head.
- **Weapon FOV** (a separate field of view for the gun and hands) by a vertex-shader change on the player's weapon and
  hand draws. **Recoil, sway and landing dip** are procedural.
- **State switching:** third person for CQC, cutscenes, climbing, Fulton, cover. A first-person seat camera on vehicles.
- **Never in FOB / online**, like everything else.

### Steps

| Step | What | Gate |
|---|---|---|
| F0a | Probe: controller floats vs camera (Q1), head joint per frame (Q2), body-vs-camera lag today (Q3) | Q1 one float at abs(r) > 0.98; Q2 head in > 90 % of gameplay frames |
| F0b | Write test: the Q1 float turned by a fixed step; does the aim follow (bullet holes at the crosshair), how fast does the body follow | aim follows; no fight with the game's own write |
| F1 | Camera: head position (smoothed), raw mouse, body follows, head hidden | human: "feels responsive", no nausea |
| F2 | Weapon: weapon FOV, recoil / sway, hand-over to the vanilla sights | |
| F3 | State switching (third person for CQC / cutscenes / climbing / Fulton; vehicle seat camera) | |
| F4 | Lean, landing dip, menu row | |

### F0a build (`src/plugin/mgsvcs_fps.h`, `tools/fps_head_table.py` -> `mgsvcs_fps_head.h`, recon `analysis/fps_recon.md`)

- **A:** while the camera moves, every frame: 4 KB of controller floats plus 48 sub-objects (1 KB each) from its first
  64 pointers. Each is correlated with sin / cos of the camera yaw, the pitch, and the per-frame yaw / pitch change. The top 5
  per feature are logged every 15 s, with the slope (degrees or radians). Floats that ever hold pointer bits or non-finite
  values drop out.
- **B:** cVSObject / VSBones uploads within 8 m of the camera are copied (thread-local, like the bike layer). At the
  DrawIndexed of a neck / head mesh (index-count table), the head joint is computed and the neck-head distance checked.
  Once per frame, the hits nearest the camera give Snake. Logged: frames with a head, head height, head shake (second
  difference, cm), body-vs-camera yaw, and the lag of the body's turn rate behind the camera's (cross-correlation over
  0-60 frames).
- Cost while on: one 4-52 KB read + 13 k accumulators per frame, a 1.5 KB copy per nearby skinned upload. Off: one flag test
  per hook.

## ADR-0075 — Character light: a rim light on the moving characters, masked from Fox's velocity pass

**Status:** ARCHIVED 2026-10-30 (amendment 5): developer tools only, off. Was built and deployed 2026-10-29 ~14:0x, OFF by
default (LIGHT > CHARACTERS > Character Light: OFF / RIM, with strength 0.5 and width 3).
**Date:** 2026-10-29
**Phase:** 5 (lighting).

### Context

- **The ask:** human: "Should we add a accent/rim/spot light? I noticed some games such as horizon, last of us 2, and others
  add a light on charcters during gameplay ... Does it make sense here?", then "Do it, and on lighting menu".
- **Agreed shape:** follow the scene, fade in the dark, never light from nowhere. Rim first, on the characters only.
  Off by default, A/B alone.

### Recon (offline; `tools/char_light_proto.py`, `tools/rdc_char_stencil.py`)

- **Material indices alone fail** (`analysis/materials.md`: 110 skin, 129 hair, 109 cloth, 140 headband). On two
  character-free snapshots that mask hit props: container paint and scratches, table legs, ceiling specks.
- **Fox's stencil bit 0 marks the movers.** The G-buffer draws write stencil 0; the object-velocity pass (GBufferVelocity /
  GBufferMaskedVelocity) writes 1 there for the meshes it redraws.
  - Right after that pass, bit 0 was exactly Snake and his launcher in `africa_water_shooting` (plus one swaying trunk). In
    `phase2a_field_exhigh` it was Snake plus wind-blown bushes (the masked, alpha-cut draws).
  - Bit 0 OR material > 43 left only Snake in both.
  - **But by the lighting combine the bit is reused** (100 % and 63 % of those frames): it can't be read there.
- **Chosen:** the solid velocity draws only (GBufferVelocity_vs `e2ecdca3ad9fbcda`, the VS the footprints already capture).
  This drops the swaying foliage without any material test.

### Decision (`src/plugin/mgsvcs_charlight.h`, `src/shaders/custom/char_light_ps.hlsl`)

- **The mask:** after each solid velocity draw, the same draw again, depth-only, into our own D32 target (Fox's VS, bones, PS,
  viewport and rasterizer; LESS or GREATER after Fox's depth direction; cleared once a frame). This is the footprints'
  "from below" replay pattern. A pixel is a character's where that depth matches the scene's (1 % + 3 cm): the visible part,
  walls in front excluded.
- **The normals:** Fox's G-buffer normals, taken at the sky light pass (SSLighting2_SH_SkyLight_Encode, t0).
- **The light:**
  - A Fresnel rim (power = width) on the decoded view normals, 0.6 to 1 from below to above.
  - Its level is `strength / exposure` in the game's light units: as visible against the scene at noon as at night.
  - It fades with the exposure's rise above a clear day's (2e-4, 0.12 per stop), to 35 % at the floor (rooms about 70 %,
    moonlight the floor).
- **Where it goes:** additively into the diffuse light the combine reads (t9: the game's, or the lighting add-on's
  `diffuseWithLight` when its GI runs), at `eye_companion_combine`, the main view only, before the combine draws. So the
  albedo, fog, exposure, eye adaptation and night darkness apply as to any light.
- **The cost:** about 60 depth-only redraws plus one full-screen pass (estimated, not measured). The vertex-shader hook was
  already on in companion sessions, so nothing new runs while it's off.
- **Test view:** `[char_light] debug = 1` shows the mask alone, bright green.

### Open

- **In game:** the look, a default strength, and stability at the silhouette (DLAA follows the combine).
- **Hair is not lit:** its cards are alpha-cut, in the masked pass.
- **Vehicles and moving props get it too**, like the one trunk seen.
- **No velocity pass, no mask:** the lighting add-on makes the engine draw velocity every frame with DLSS / DLAA on; without
  them, it depends on the game's motion blur setting.
- **No offline look render:** RenderDoc hung on start-up twice, so the strength was set by reasoning, not by a picture.

### Amendment 1 (2026-10-29, first in-game session: "I tried it, check") — the mask follows the GPU's order

- **Seen:** the mask was built (34 000–77 000 velocity replays per 10 s, about 90 a frame), normals were found, and every
  combine had a usable target. But the light was applied only **2–8 times per 10 s out of ~800 frames**: in effect never.
- **Why:** the mask was cleared on the first velocity draw of each present and used only when the stamp matched. The game
  records the velocity pass and the combine on worker threads (deferred contexts), so a present nearly always fell between
  them.
- **Fix:** no stamps. A velocity replay marks the mask as dirty. The main view's combine uses the mask when dirty, then
  clears it right after its own draw, on its own context (`cl_after_combine`). In the GPU's order, the mask then holds the
  velocity draws since the last combine. That is one frame's, because there is about one main-view combine per frame
  (720–770 combine binds per 10 s at ~80 fps).
- **Log:** "applied at A of C main-view combines". A should be close to C whenever a character is in view.
- **INI:** the `[ui]` template now has `char_light`, `char_light_strength` and `char_light_width`. deploy.py keeps only the
  keys the template has a line for, so the saved choices would otherwise drop at the next deploy.

### Amendment 2 (2026-10-29, second session + the human's screenshot) — the rim in the light's own units

- **Seen:** the order fix works. The light was applied at 685 of 689, 668 of 671 and 730 of 731 main-view combines. The
  216 and 138 combines without a usable target came at the start, while the session loaded, then 0.
- **Screenshot (Mother Base, overcast morning):** the mask is exact: Snake, his rifle and his launcher, and no wall, floor or
  rail. But he glowed white all over, with bloom around him.
- **Why:** Fox's combine is AO × (specular + diffuse × albedo) into the tone curve, with no exposure step
  (b94d5406d4afc98b-ps_replace.hlsl). So the diffuse light is already exposed, and the divide by the exposure (~1e-3) made
  the rim about 1000× too bright.
- **Fix:** the rim is now strength × Fresnel × sky side × night fade, in the diffuse light's own units. The night fade now
  measures from the eye adaptation's clear-day exposure (3e-5), not a guessed 2e-4. The debug green is a constant 2.
- **Shader only:** char_light_ps.hlsl, about 0.1 s to compile; deployed 15:4x.

### Amendment 3 (2026-10-29, human: "Is that the same approach done on games like last of us 2, or horizon?" ... "Yes, make it directional") — a kicker

- **Why:** those games give characters real lights that only affect characters: a direction, highlights, tuned per area.
  Ours was a Fresnel glow, the same all round the silhouette, diffuse only.
- **The direction:** a kicker from behind the character (view-space z 0.8, a little above). Its side comes from the sun:
  - Back-lit (the sun beyond the character): on the sun's side.
  - Front-lit: on the far side, as a film's three-point kicker against the key.
  - In between: the side scales with the sun's x times a blend on its z, so with the sun straight to the side the kicker is
    straight behind, and turning the camera never flips it.
  - The colour is the sun's at 60 % (the moon's at night). With no sun seen in the last 2 s (indoors, loading) it is a cool
    light from behind right.
- **Where the sun comes from:** under the lighting add-on, Fox's sun draw never reaches HookDraw. The add-on draws its own
  shader and skips the game's, but binds Fox's shader back after its draw. So `cl_on_bind_ps` (from HookPSSetShader)
  copies cPSLight rows 0-1 on the GPU when a Fox sun shader is bound (94ebfbaef8847e35 / 88bb7688e2536007, offsets
  honoured), and takes the G-buffer RT2 at t1. The last copy before the combine is that frame's sun.
- **The light:**
  - Diffuse: N·K × (1 − N·V)^(width/2) into t9.
  - Highlight: GGX on Fox's roughness × specular map, Schlick, Kelemen visibility, capped at 3, into t10 (the specular
    light) through a second render target. It is dropped when t10 can't be drawn into.
  - Level 1.5 × strength × night fade; the highlight is at half that.
- **Menu:** the row reads OFF / KICKER.
- **Log:** adds "(with the highlight N)" and "sun copied N times (last now / never)".
- **State:** built and deployed 16:23; the shader compiles in about 0.2 s. Untested.

### Amendment 4 (2026-10-29, the kicker's first session) — the mask while the game is paused

- **Seen:**
  - The sun was copied every frame ("last now"), and the highlight drew whenever the light did.
  - But in photo mode with the game paused there were **0 mask draws in a 10 s window of 878 frames**, and 109 of 779 in
    the next. The game draws no velocity while paused, so the light went out exactly where characters are looked at most.
  - At the start of the session (and of the one before), most combines (182 of 185, 242 of 244) had no usable target, for
    a reason not logged.
- **Fix, the mask:** the velocity pass now only says WHICH meshes are characters. It records a key per solid velocity draw:
  index buffer, offset, first index, base vertex, index count. The mask is then drawn from the G-buffer draws (three or
  more targets bound) of those meshes, which Fox makes every frame, paused or not.
  - The keys live in an open-addressed table of 4096.
  - A key is forgotten after 600 frames in which the velocity pass ran without it (a vehicle parked), never while paused.
  - Bonus: a G-buffer replay writes exactly the scene's depth, so the match is exact.
- **Fix, the target:** the diffuse and specular targets may also be R11G11B10_FLOAT or RGBA32F. A combine with no usable
  target now logs why (format, bind flags, sizes) once for each new kind.
- **Log:** adds "velocity draws N, new meshes N".
- **State:** built and deployed 16:40; untested.

### Amendment 5 (2026-10-30, human: "the player accent light is not working, archive it for now") — ARCHIVED

- **Seen (session of 10-30, log 10:35):** the am. 4 mask works, paused or not: about 13,800 mask draws per 10 s.
  But the light was applied at **0 of 160** main-view combines. 157 to 159 had no usable target, for one reason:
  "diffuse light 1920x1080 format 10 bind 0x88, view not made". The add-on's diffuse light (t9) was RGBA16F with bind
  flags shader resource + unordered access only, **no render-target flag**, so no draw can add into it. On 10-29 it could
  (applied at ~99 %); the add-on's light path must have changed its target (a GI / lighting choice, or their 1.9.0 port).
- **Done:** the Character Light row, its strength and width sliders and their [ui] keys left the end-user menu (and
  deploy.py's saved keys). Developer tools > CHARACTER LIGHT (ARCHIVED) has the switch, the sliders and the mask view,
  live, not saved. All code stays.
- **Pick-up:** add the kicker through a UAV when the target has no RTV, as a compute pass over t9/t10 with the same
  shader body, or into a copy that is bound in its place. Then judge the look, which has still not been seen.

## ADR-0074 — Road relief: Fox's road decals get their own parallax (the wall relief's march, a road patch)

**Status:** ACCEPTED 2026-10-29 (human, on a Steam screenshot of a pebble path with 3D Terrain on: "that ground texture on
afeganistan still isnt 3d, why?", then "Do it"). Built, offline PASS, DEPLOYED 2026-10-29 12:53 (human "Deploy").
**Date:** 2026-10-29

**Context.** The path in the screenshot is a terrain decal (Fox's `NewTerrain_Decal`, PS c0083949156c6f00; the
orthogonal variant `NewTerrain_DecalOrthogonal` 375663097f33f17b): a strip mesh laid on the ground with its own albedo,
normal and roughness. The ground relief (ADR-0054) flattens the ground under every such decal on purpose (its road mask:
bumps under a road would not match the road's own stones, and the strip would float or sink); that session's log had
54-61 % of the ground within 6 m of the camera under decals. The decal's own texture had no relief: no patched shader
reached it (3D Walls patches Fox's model shaders; the "road" picks of the second picker are model decals).

**Decision.** The wall relief's way (ADR-0062 W3 / W4), as a sixth family of its module:
- Fox's road shader rebuilt from the source in its own bytecode (SDBG): bit-exact with no extra defines
  (`run_blinn_ps_emu.bat 4wd_night_road`: 97 draws, 7,640 px; export `captures/emu/4wd_night_road` with
  `rdc_export_draws.py`, `MGSVCS_PS_ONLY` = the two hashes).
- `mgsvcs_fox_source.h` `fox_patch_road`: no parallax node there; its `NMakeGBufferColor` makes the road's uv (across and
  along the strip) and then reads albedo, srm and normal at it, so the march goes right before those reads (all three
  move together); `ps_main` keeps the pixel position in a static for it.
- `wall_relief_march.hlsli` WR_MODE 3: the walls' march over the road's own normal map, with +u / +v taken from the
  screen derivatives (the uv is the pixel shader's, not the vertex frame's), v's stretch corrected as the layered modes
  (aspect 1 in b11), the carve capped in metres (rock_cap, 5 cm), Fox's full-precision frame type (`TANGENT2VIEW`).
- Heights per road texture (t1) in the rocks' per-texture pool slices (no list: every road), built at first sight.
- `[wall_relief] road_visual` (0) / `road_strength` (1); WORLD > 3D Roads (WIP) + Intensity (kept by deploys);
  developer tools: WALL RELIEF > Roads and tracks; the 30 s log line counts road draws and patched draws.
- The orthogonal variant is in no capture kept: not verified bit for bit, so not patched (kWrDefines NULL, as `_nc`);
  ~10-20 % of road draws in the old DOF captures' frames.

**Offline.** Relief off = Fox to 1/255 on 39 of 91,644 values (the walls' driver tolerance); the derivative frame along
+u / +v on every pixel, Fox's normal towards the eye; compile 37 ms. The capture's roads are all far (heights at mip 4,
where the march fades out by design), so a close-up was added to the emulator: a flat 4 x 8 m patch, eye 1.7 m, down 35 /
15 degrees, drawn with Fox's patched road source compiled as its orthogonal variant (uv = the texcoord through Fox's
`m_materials[4]`; the march is the same after the uv) and each road texture's own textures and constants
(`w4_road*` images): on the pebbly dirt road the stones stand up and the ruts sink; a little stepping at stone edges
(the walls' march has the same); the fine sand road barely changes. Walls and rocks re-checked after the march edit:
`4wd_night_blinn`, `4wd_night_rock` REBUILD and W4 OFF PASS.

**Alternatives.** Carving the road into the ground's tessellated geometry (ADR-0054's GEOMETRY mode) instead of the
flattening: rejected for now, the strip mesh would have to follow the carved ground (Fox's decal VS) or it floats / sinks.

**Not verified in game:** the look on real roads, the cost, the orthogonal roads (flat).

**In game (2026-10-29):** human: "It works". Log: NewTerrain_Decal patched (64 ms), road heights built (2048 and 1024
textures), 527,281 of 717,121 road draws marched (the rest: the unpatched orthogonal variant and draws before heights).
Human asked POM or tessellation: POM kept (cm-deep stones; carving the strip would sink it under the flat ground below).

**Amendment 1 (2026-10-29): part of 3D Terrain.** Human: "now add it to the main menu. maybe it should be part of the
3d terrain, no need to have a separate option no?" WORLD > 3D Roads (WIP) and its Intensity removed; roads take the
parallax while 3D Terrain is on (`g_gRelief`, tessellation or POM: roads are POM in both), at its Intensity
(`g_gReliefStrength`) x `road_strength`. `[wall_relief] road_visual` = 1 by default, now only a developer-tools override
(0 = never), dropped from the deploy-kept keys. 3D Terrain's help texts name roads and tracks. Built 13:09, DEPLOYED 13:10.

---

## ADR-0073 — One filter system: every filter = scene light, a baked look table, a shared display step

**Status:** ACCEPTED 2026-10-28 (human: "Now that we have improved lightning, I want to improve the current filters and add
another one - MGS Delta Filter", then "Yes, step 1", then "Accept, build it"); S0 DONE (amendment 1). Supersedes the per-filter code paths of ADR-0047 (80s MOVIE) and the
E3 2013 grade; both old paths stay, archived (off), per the keep-old-work rule.
**Date:** 2026-10-28

**Problem (measured, step 0).** Automatic runs 20261028_193016 / _193141 (Africa, day, the lighting add-on, HDR10 picture;
`tools/autotest_report.py` "filters" lines, against the game's own grade):
- E3 2013 crushes shade under the new lighting: detail left in the darkest fifth 57-69 % (MEDIUM) / 32-52 % (HIGH),
  pixels turned black 3-8 % / 14-22 % (game 0.3-0.8 %); Snake becomes a silhouette. Its deep-shade darkening was fitted
  when the game's shade was flatter; the new lighting already darkens it, so the two stack.
- 80s MOVIE keeps shade (90-121 %) but turns a blue sky cream / white in HDR: the print's shoulder desaturates near
  white in the SDR grade, then the HDR step scales that pale colour up by the light the game's curve took.
- Both filters were written as their own code (`e3_grade`, `film_print` in the grade copy), each with its own idea of
  scene light, exposure and highlights, and each fitted against one lighting. A third filter (MGS Delta) would be a
  third such path.

**Decision (proposed): every filter is the same three stages, in our grade copy (47d41359f6b415ce-ps_replace.hlsl).**
1. **Scene light in.** One input for every filter: linear scene light `L`. HDR: the add-on's light (already there).
   SDR: the grade input with the game's tone curve undone (the captured TppTonemap curve the eye step and the HDR form
   already use), bloom included as the game blends it. Fox's per-scene LUT: its colour moves kept on request per filter
   (`film_fox_colour`, as today), its S-curve never (the display step owns contrast).
2. **Look (LMT) = a baked 3D table per filter.** Input `x = log2(L) - k * log2(avg / 0.18)`: `avg` = the frame's
   smoothed average scene light (film meter, exists), `k` per filter (1 = graded relative to the frame, so nights stay
   nights and shade is judged against the frame, which is what E3's deep-shade band needed; 0 = absolute). 33^3, -10..+6
   stops, output = graded scene light (RGBA16F, log2). Pure colour and tone of the look, NO display shoulder. Baked
   offline by `tools/filter_bake.py` from one Python reference function per filter (the film model, the E3 fit, later
   Delta); the plugin loads `mgsvcs_shaders/filters/<name>.lut`. Adding a filter = a Python function + a bake + a menu
   name, no shader code.
3. **Display step, shared, SDR and HDR from one curve.** Each filter names its display curve: `game` (TppTonemap, as
   the game shows it), `print2383` (the 80s print's measured curve), later `ue_filmic` (Delta). SDR: curve to paper white,
   sRGB. HDR: the same curve up to paper white, then continued per channel in hue-preserving form (max-RGB ratio kept,
   chroma rolled off only past the display's peak) instead of scaling a pale SDR colour up. Below paper white SDR and
   HDR are the same picture.
4. **Intensity** mixes the filtered and the game's picture in Oklab (perceptual), not in sRGB.
5. **Extras stay passes** with the same inputs: halation (scene light), grain (after anti-aliasing), later Delta's lens
   extras, each its own row, off by default.

**Gates (pass / fail, offline on captured frames, then in game with the automatic run, Page Down):**
- G1 shade: every filter at every intensity keeps >= 85 % of the game's shade detail and turns <= game + 1 point of
  pixels black (E3 today: 32-69 %, 3-22 %).
- G2 HDR sky: in HDR, sky pixels keep >= 70 % of their SDR chroma and their hue within 5 deg (80s today: cream).
- G3 look kept: E3 2013 against the demo frame (dof_cut_frame6242) mean CIELAB dE <= 13.6 (its accepted fit); 80s
  MOVIE SDR within dE 2 of today's approved print where G1 / G2 do not apply.
- G4 SDR = HDR below paper white: dE <= 2.
- G5 cost: <= today's filter pass (GPU timer, same frame).
- G6 stability: still-frame change = the game's (grain excluded).

**Steps.** S0 offline input: the automatic run also saves the grade's input light (one RGBA16F frame per place) so the
bake and gates run on real frames of the new lighting. S1 `filter_bake.py` + offline preview, E3 2013 and 80s MOVIE
ported, G1-G4 offline. S2 shader + loader in the plugin (old paths archived), G5-G6 and G1-G2 in game. S3 MGS Delta as
the third filter (ADR to follow: UE5 Filmic display curve + a look fitted from Delta frames by content).

**Not done.** Old filters are not deleted (archived, developer tools). No change to the game's own grade when every
filter is off.

**Amendment 1 (2026-10-28, S0 done; the E3 target re-read).** S0 (`mgsvcs_filterdump.h`) saved the grade's inputs at
the horse spot (run 20261028_224600, HDR10, kept in `captures/recon/filter_s0/horse_20261028_224600/`): image RGBA16F
2560x1440 (gamma-2 light, 0.009..1.43, no NaN), bloom, Fox's LUT strip, the eye curve (a 4.87, T 0.6, b 0.45) and the
film meter. The automatic run now reads Windows HDR on the game's monitor per run (a 10-bit picture is SDR when HDR is
off; the add-on's `hdr=1` and its log say nothing about that). Same spot, the user's full demo frame
(`captures/reference/e3_2013/demo_horse_frame6242.jpg`, other time of day and horse, so statistics only):

| frame | luma p5 / p50 / p95 | saturation | warm (r-b) | shade rgb |
|---|---|---|---|---|
| E3 demo | 0.18 / 0.51 / 0.82 | 0.19 | -0.08 | 0.21 0.23 0.21 (neutral-green) |
| game | 0.21 / 0.61 / 0.91 | 0.14 | +0.11 | 0.27 0.25 0.21 |
| E3 2013 MEDIUM | 0.11 / 0.61 / 0.89 | 0.12 | +0.06 | 0.17 0.15 0.11 |
| E3 2013 HIGH | 0.06 / 0.60 / 0.89 | 0.12 | +0.03 | 0.13 0.10 0.07 |

Today's E3 filter moves the wrong end: it darkens shade (G1 fails: detail 72 % / 58 %, black 2.3 % / 7.3 %) and keeps
the bright mid-tones and highlights, while the demo keeps shade at the game's level and lowers mid-tones (~0.6 -> 0.5)
and highlights (0.9 -> 0.8), is cooler (white balance toward blue, deep blue sky) and more saturated (0.19 vs 0.12). The
S1 E3 port is fitted to this: mid/highlight compression + cooler balance + saturation, shade kept (G1), G3 measured on
the full demo frame by these statistics. 80s MOVIE here keeps shade (95 %) and reads paler (saturation 0.08). Test
glitch: the first run of a session (22:45:32) saved frame 0 one variant late; frames 1-2 and the second run are right.

**Amendment 2 (2026-10-29, S1 done, MGS Delta added, S2 built + deployed; human: "Do it, start s1. Also do a mgs delta
filter, by analysing the screenshots i will add, and your research on ue5 lightning and color grading", then "do it
auto").**
- **Reference + bake:** `tools/filter_system.py` (scene light from the S0 dump or the older SDR dumps; looks; displays
  game / print2383 / UE5 Filmic; Oklab mix; `bake` -> `src/shaders/filters/<name>.lut`, NBGOLUT1, 33^3 RGBA16F, within
  0.023 stops of the direct maths). Fits: `tools/filter_fit.py` (Nelder-Mead, gates as constraints). Gates:
  `tests/filter_gates.py` on 8 frames (horse spot HDR dump + 7 SDR dumps). Fidelity: the offline game grade is within
  0.3-0.5 levels of the game's own output.
- **Exposure rule:** the frame average keeps the brightness the game's tone curve gives it (the 80s lab timing,
  ADR-0047), per look on its display's grey axis, plus a bias. With Fox's LUT lift in the target instead, the 80s port
  was 1 stop off on sunny frames.
- **80s MOVIE port:** look = the film model's output through the print's own grey curve inverted; dE to today's print
  0.03-1.86 on all 8 frames (G3 PASS). Built and baked, NOT switched on: the 80s keeps its own path for now (halation,
  grain and timing are wired there).
- **E3 2013 (system look, replaces the old one in the menu; old one archived: `[film] e3_legacy = 1`):** fitted to the
  demo statistics with G1 as a constraint: cooler white balance (0.914 / 1 / 1.08), saturation 1.2, warm taming 0.66,
  highlights -0.98 stops, mid-tones and shade kept (+0.04 / -0.16); polarizer eased by eye from the fit's 2.1 / 0.7
  (electric sky) to 1.6 / 0.5. Demo distance 0.139 at the horse spot (today's filter 0.238, the game 0.295). G1 88-114 %
  at every intensity on every frame, campfire included (today's: 23-27 % at HIGH indoors / at night).
- **MGS DELTA (new):** Konami's Delta has four filters (Normal, Legacy = green MGS3 tint, Retro, Sepia); the target is
  Normal, i.e. Delta's own look. Measured on six Delta frames (`captures/reference/mgs_delta/`, gitignored): Oklab chroma
  only 0.013 / 0.018 / 0.021 in the dark / middle / bright thirds (the game: ~0.02-0.04), faintly green (a -0.005), olive
  in shade, blacks kept. Built as UE5's own chain (PostProcessCombineLUTs): ColorCorrect per shadows (< 0.09) / midtones
  / highlights (> 0.5) in ACEScg, blue correction 0.6, the ACES RRT glow and red modifier, pre-desaturation 0.96, then
  the Filmic curve (slope 0.88, toe 0.55, shoulder 0.26, black clip 0, white clip 0.04; confirmed against UE's
  documented defaults), post-desaturation 0.93. Fitted settings: saturation 0.61 (shadows x1.29, highlights x0.82), gain
  0.976 / 1 / 0.959, shadow gamma 1.155 (UE's toe crushed night frames: campfire 17 % black before), bias +0.07 stops.
  Fire and lamps keep their colour (saturated warm light excluded at 0.8; without it the campfire went grey-pink).
  Not modelled: UE's Expand Gamut, Delta's lens extras. The blue-correction matrix is from UE's source as remembered (not
  found online); its AP1 form comes out clean (two zeros per row), which supports it.
- **Gates (all 8 frames):** E3 2013 and MGS DELTA pass G1, G2, G4; G3 E3 PASS, 80s PASS. G2 amended: an HDR sky hue that
  moves toward the scene light's own hue passes past 5 deg (the SDR shoulder bends a bright sky's hue; HDR was closer to
  the scene by 2-7 deg in every case, chroma kept 100-144 %). G4 measured where the SDR picture is below half paper white.
  Still failing: 80s MOVIE G1 at twilight / campfire / indoors (66 / 52 / 30 % at HIGH), exactly as today's approved print
  (the print's toe): not a port regression; changing it means changing the approved look (human's call).
- **S2 (plugin):** grade copy: `g_film2.y = 2` = the system (scene light: SDR from the game's curve undone on the
  brightest channel, HDR from the add-on's light, bloom's light added; the table at t20; displays game / UE Filmic
  analytic with the HDR knee constants from the reference; HDR: UE Filmic continued past half paper white into the
  display peak, the game display in the add-on's own HDR form; Oklab intensity mix). `mgsvcs_film.h`: tables loaded from
  `mgsvcs_shaders\filters\` at first use (missing = filter off, logged); g_e3On 0 / 1 E3 / 2 DELTA; cbuffer 64 bytes.
  **Meter fix:** a float grade input (the add-on's HDR form) is metered as scene light; before, every highlight counted
  as clipped and the HDR frame average came out too bright (likely the 80s cream sky of step 0; this also changes the
  80s HDR timing). Menu: Filter row OFF / KOJIMA 80s / E3 2013 REVEAL / MGS DELTA (also in photo mode). Autotest:
  `fltd` / `fltdh` (Delta at the human's intensity / HIGH). Compiles 0.15-0.36 s. Deployed 2026-10-29 00:05; NOT run in
  game yet (G5 cost, G6 stability and the in-game look open).

**Amendment 3 (2026-10-29, E3 2013 refitted by region; human on the offline sheet: "the e3 is not really the same. look at
the shadows and the sky mostly").** The frame-wide statistics of am. 1-2 cannot see where colour sits. The demo frame and
`dof_cut_frame6242` share the composition, so E3 is now judged by region (Oklab dE x100, `filter_gates.py
region_colours`): sky, far hills, cast shadow (darkest 15 % of the lower right), sunlit ground, dry grass. Before: the am. 2
look kept the game's light, blue-filled shadows (63/71/78 vs the demo's 39/37/33) and pushed the hills blue with the sky.
- Look changes: a cast-shadow band (3 to 0.5 stops under the frame average, fading out toward the deepest blacks) that
  darkens and neutralises; the polarizer's brightness window (keeps the hills out); a cap on the new-lighting sky's
  colour at the demo sky's own chroma (today's sky is brighter: the same push went electric).
- **Daylight-only tone (table alpha):** the demo is a daylight frame, so all of the look's tone (shade / mid / highlights
  / the shadow band) is stored in the table's alpha as stops and taken back out as the frame average falls to night
  (`day_weight`: log2 average -5.5 .. -3; grade copy `t.a * (1 - day)`). At night only the colour moves stay.
- Fit (`filter_fit.py e3`): white balance 0.911 / 1 / 0.95, saturation 1.03, polarizer 1.99 / 0.57 from -1 to +1 stops,
  warm taming 0.7, mid -0.24, highlights +0.3, shade -0.5, shadow band -2.0 stops and 60 % less colour.
- Result (dof_cut, new / today / game): sky 1.5 / 8.4 / 25.0, hills 1.4 / 6.3 / 7.1, shadow 3.8 / 1.5 / 11.2 (our horse
  is black, the demo's white: the region catches it), sunlit 5.5 / 7.0 / 5.1, grass 2.1 / 7.0 / 7.1, mean 2.9 / 6.1 / 11.1.
  G1: every day frame passes (94-122 %); campfire 84 % and helicopter interior 80 % at HIGH (gate 85; today's E3 27 / 23 %).
  Deployed 2026-10-29 09:49; not run in game yet.

**Amendment 4 (2026-10-29, human: "Still doesnt look right. Are you taking into account the photo I published being sdr,
and the game hdr on/off?").** Checked with the human's 09:42 run (Windows HDR off, add-on hdr = 1, am. 2 E3 and Delta):
- The demo grab is full range (0..255, 1.5 % of pixels under 16), compared as SDR against SDR pictures: right as it was.
- HDR off + add-on hdr = 1: the add-on still draws its HDR grade ("NBGO's HDR form" = our copy's HDR form) and the grade's
  input is scene light (float, up to 1.4) even on an SDR screen; the picture is that form clipped at paper white. At the
  horse spot 1.6 % of pixels pass paper white, so it equals the SDR model (in-game vs model: game dE 2.6, E3 3.3 either
  way; tone by brightness band within 0.02-0.03).
- **Bug (MGS DELTA in game):** everything under the frame average went black. The HLSL Filmic curve lacked UE's
  `t = ShoulderMatch < ToeMatch ? 1 - t : t` (with the defaults the shoulder match, -0.61, IS below the toe match,
  -0.39); the Python reference had it. Fixed; the HLSL maths now equals the reference exactly. Deployed 10:2x.
- **The real E3 cause:** am. 3 was fitted on dof_cut_frame6242, a capture from BEFORE the new lighting. Under the new
  lighting (brighter sky with clouds, darker shade, brighter highlights) the same grade overshot: cobalt sky (dE 7.5),
  shadows worse than the game's (5.8-8.1), bleached rock. Now fitted on the new lighting's horse-spot frames
  (`sdrdisplay_20261029_094252` = this run's S0 dump, and `horse_20261028_224600`), regions found by content
  (`filter_gates.py content_regions`: blue sky between clouds, cast shadow, sunlit ground, dry grass), the old capture at
  half weight. Fit: white balance 0.865 / 1 / 0.95, saturation 1.27, no extra sky saturation (polarizer 1.0) but the sky
  darkened 0.62, warm taming 0.7, mid -0.30, highlights +0.3, shade -0.34, shadow band -0.30 and 56 % less colour.
  New lighting, dE to the demo (game -> E3): sky 31 -> 2.4-2.7, shadow 3.1-5.3 -> 1.0-2.0, sunlit 3.8-4.4 -> 0.6-0.8,
  grass 6.1-7.0 -> 1.7-2.2. G1 at HIGH: day 85-98 %, campfire 83 %, interior 80 %. Deployed 11:1x (table only; the
  plugin build collided with another session's, no C++ changed). Not run in game yet. With Windows HDR ON the E3 adds
  back the light above paper white (2-6 % of this frame): brighter highlights than the SDR demo could show.

**Amendment 5 (2026-10-29 afternoon, the human's runs 11:27-16:35, Windows HDR off).** In game, E3 and the fixed Delta
equal the reference within 0.02 per brightness band (horse spot, 11:27): the shader is right; Delta's shade is no longer
black (shade detail 102-103 %). Two loads were black frames (fade), three runs stopped by the player.
- E3: the 11:27 frame (another sun angle) added to the fit: mean dE to the demo 2.0 / 2.3 / 4.2 on the three new-lighting
  horse-spot frames (game 11.1 / 11.9 / 9.0). At 11:27 sunlit ground stays ~6 off, as the game's own (6.5): the sun, not
  the grade.
- Delta (human: "the blues doesnt have much saturation, and the shadows seem to have a blueish tone"): measured, blues
  were already at Delta's chroma (0.016-0.024 vs Delta 0.013-0.023, game ~0.035); the shade was the miss (ours warm
  yellow, hue 87; Delta teal-green to grey-blue, hue 112-167). One white balance for every zone made the shade yellow.
  Now UE's ColorCorrect gains per zone: shadows 0.90 / 1 / 1.17 (blue-grey), midtones 0.958 / 1 / 0.994, highlights
  0.991 / 1 / 0.943 (warm sunlit), saturation 0.59, blue things held at C 0.019 in the fit.
- Delta known trade-off: dark scenes come out ~0.07 brighter than the game (keep-average exposure against UE's steep toe).
  The game's exposure fed straight into UE's curve crushes nights (campfire 28 % detail, 25 % black); half the correction
  still crushes (11 % black). Kept: nothing crushed, nights a little brighter. The human's new Delta screenshot (snow,
  Shagohod) was not on disk, so it is not in the fit.
  Deployed 2026-10-29 (plugin + both tables, hashes checked). Not run in game yet.

---

## ADR-0072 — Terrain blending: where a still object meets the ground, its base takes the ground's own material

**Status:** ARCHIVED 2026-10-29 (amendment 9). ACCEPTED 2026-10-28 (human: "Start B0"); B0 PASSED (amendment 1), B1 PASSED offline (amendment 2), B2
BUILT and DEPLOYED 2026-10-28 19:03 (amendment 3), off by default; B3 = the human's test in game; terrain over
(the Skyrim method, amendment 7) deployed 22:41, measured from the ground under the rock (amendment 8, built). Human (after rock
tessellation, ADR-0062 am. 8, was stopped): "how about we build terrain blending instead?"
**Date:** 2026-10-28

**Problem.** Rocks, cliffs, walls, posts and buildings stand on Fox's terrain with a hard line where they cut into it:
the model's texture stops and the ground's starts, with a crease in the lighting along it. Modern engines hide that line
by giving the object's foot the ground's colour, normal and roughness over a short height, so the object looks set into
the ground (sand drifted against it) rather than placed on it.

**What we already have (evidence).**
- Fox's G-buffer pass draws the terrain's depth first, then every model, then the terrain's colour, then the decals
  (FINDINGS "Ground recon", VERIFIED, materials-frame3483). After that comes the camera-velocity draw, where the
  footprints (ADR-0043) already edit the finished, unlit G-buffer, with every moving pixel marked by Fox's velocity
  stencil (characters, vehicles, animals).
- The terrain heightmap is read at runtime (river v3: tile map + R16 height atlas + Fox's constants; VERIFIED 82 % of
  ground pixels within 10 cm, Afghanistan and Africa use the same path): the height of any point above the ground.
- Our rewrite of Fox's two terrain pixel shaders (`ground_terrain_ps.hlsl`, ADR-0054, matched to Fox's in
  `terrain_ps_emu.cpp`): `SelectMaterials` / `FetchMaterial` give the ground's albedo, normal and roughness at any map
  position from Fox's own atlases, weight and select maps.
- Under the lighting add-on (ADR-0070) the footprint pass still runs (log: "ground active again" in a companion
  session). LIKELY, not yet seen on screen.

**Decision (proposed): one deferred pass on the finished G-buffer, at the footprints' place, for every still object.**
Per pixel: world position from depth; height above the ground `h = y - terrain(xz)`; weight
`w = 1 - smoothstep(0, H, h + noise)` (H ~0.3-0.6 m, noise so the edge is ragged, not a ruler line), x a distance fade;
the ground's material at xz from our terrain port; albedo and roughness blended by w, the normal turned toward the
ground's (heightmap slope + the terrain normal map) so the lighting crease goes, the material index switched to the
ground's where w > 0.5 (footprints and lighting then treat it as ground). Never touched: terrain pixels (the depth
equals a copy of the terrain-only depth taken before the first model, so roads and decals stay), moving pixels (the
velocity stencil), the sky, Mother Base (no heightmap there: off by itself). One pass for all objects instead of
patching each model shader family (rocks, cliffs, walls, Africa variants...).

**Steps and gates.**
- B0 offline recon (no build): from `phase2a_field_exhigh.rdc` and `4wd_night.rdc`, the finished G-buffer, depth,
  stencil and terrain textures; `h` for every model pixel; an image of the contact band over the frame; the material
  indices of rocks, buildings, trees and characters. Gate: the band hugs the bases of rocks and walls, nothing on
  characters.
- B1 offline blend in an emulator: Fox's frame vs blended (images), terrain pixels bit-exact, moving pixels untouched.
  Gate: the human likes the images.
- B2 plugin: the pass at the camera-velocity draw, off by default, WORLD > Terrain Blend (WIP) + height / strength,
  log line, deploy. B3 human test and tuning. Later (B4, separate): ground material on up-facing ledges (dust / sand
  lying on rocks).

**Unknowns.** Whether the add-on's lighting reads the G-buffer after this point (HYPOTHESIS: yes, as the footprints'
edit would show); the heightmap is 2 m per texel, so under a rock base `h` may be off by ~10 cm (H and the noise must
cover it); cost (one full-screen pass with an early out outside the band, measured in B2).

**Amendment 1 (2026-10-28): B0 PASSED** (FINDINGS "Terrain blending B0"; `tools/rdc_terrain_blend_b0.py`,
`tools/terrain_blend_b0.py`, field + night captures). Terrain pixels lie on the heightmap to 10 cm on 99.9-100 % (median
0.000 m), so `h` is exact; the terrain-only depth (after the last pre-pass draw) marks terrain pixels exactly. Gates
decided by the data: moving = stencil bit 0 (Snake, the jeep, grass in the wind); grass and bushes = RT2 class 43, left
out (they stand on the ground everywhere: with them the band was 36 % of the screen, without 2-3 %, all rocks and
trunks). The band hugs the cliff and boulder bases. For B1: flat stones (class 19, 10-30 cm tall) lie wholly inside a
0.5 m band, so the blend needs a ceiling below full or a lower H there; the band thins to 1-2 px far away (H may grow
with distance); camera -> world comes from the camera-velocity draw's cPSScene rows 16..18. Walls and buildings were
not in these captures: a capture near a village before they are judged.

**Amendment 2 (2026-10-28, human: "Start B1"): B1 built and PASSED offline** (FINDINGS "Terrain blending B1";
`tests\emu\run_terrain_blend_emu.bat <capture>`). The pass is `src/shaders/custom/terrain_blend_ps.hlsl` (full-screen
`vs_fullscreen` + `ps_blend`, cTerrainBlend b12, terrain VS constant copies b6 / b7, height atlas t5, G-buffer copies
t10-t12, depth / stencil / terrain-only depth t14-t16) on Fox's terrain bindings (b4, s8 / s10 / s11 / s13, t0-t2, t4,
t6-t8), which `src/shaders/custom/terrain_material.hlsli` reads: Fox's material functions as `ground_terrain_ps.hlsl`
rewrote them, with gradients passed in (to be shared with that shader later). Our ground material matches Fox's terrain
pixels (albedo 0-0.3 / 255 median, normal 4-4.5 deg), untouched pixels are bit for bit Fox's. Changed from the plan after
the first images: a full band dissolved the flat stones lying in the grass, so the weight now also needs the thing to
stand up (probes 0.6 m and 1.2 m straight above the pixel must still show it, `StandsUp`); up-facing surfaces get a
taller band (x1.6: sand on ledges), edge noise 0.15 m. Defaults: band 0.5 m, strength 1, fade 100-140 m. Not yet:
walls / buildings (no capture), the plugin (B2: copies of the G-buffer and of the depth after the terrain pre-pass, the
pass at the camera-velocity draw, Fox's terrain bindings kept from its terrain colour draw, menu row off by default).

**Amendment 3 (2026-10-28, human: "Build B2", then "Deploy now"): B2 BUILT and DEPLOYED 19:03** (the shared tree's
19:02 build, its strings checked; game INI `[terrain_blend]` visual = 0, `[ground]` enable = 1). `src/plugin/mgsvcs_terrain_blend.h`
(included after the wall relief module). Changed from the plan: the terrain test cannot be a depth copy taken "before
the first model" in game, because Fox records the terrain colour draws in a list of their own, run after the model lists
(FINDINGS "Fox's grass and terrain command lists"), from parallel threads. Instead each terrain colour draw is drawn once
more (as the road mask is) with `ps_terrain_mask` into our A8 terrain mask, Fox's depth with its EQUAL test and writes
off, its own vertex stages: on the ground relief's carved terrain from inside `ground_terrain_draw` (one call there, so
the mask matches the carved depth). The mask is cleared after its use at the camera-velocity draw (Fox's next terrain
lists execute after it). The camera is Fox's cPSScene, left bound at b2 (the emulator binds the capture's). Fox's
terrain textures (PS t0-t2, t4, t6-t8, VS t1) and constants (PS b4, VS b4 / b5, copied on the GPU once a frame) are kept
at its terrain colour draws; our samplers copy Fox's four. The pass copies the three targets, draws full screen into
Fox's targets (our PS bound past the hook so the footprints still see Fox's camera-velocity shader), restores every slot
it touched. Offline: `run_terrain_blend_emu.bat` PASS on both captures with the plugin's shader (same numbers as
amendment 2; LINK: `ps_terrain_mask`'s inputs = Fox's terrain VS outputs, same registers); the three entries compile in
95 ms (fxc from the deployed flat folder: 60 / 146 / 35 ms). `[terrain_blend]` visual = 0 + tuning keys; WORLD > Terrain
Blend (WIP) + Height (0.3 / 0.5 / 0.8 m), kept by deploys; developer tools header "TERRAIN BLEND (WIP, ADR-0072)" with
sliders and the weight / ground views. Needs `[ground] enable = 1` (it uses that module's shader lists). Not verified in
game: the mask replay under the lighting add-on, whether the add-on's lighting shows the edit, the cost.

**Amendment 4 (2026-10-28, B3 first test; human: "It has potential, but is not so good. the goal is mostly to blend
rocks/cliffs with terrain", "it looked [right] on some places (after I mess around with settings), on others looks like
stretched textures"):** the log shows it ran (257-382 frames per 30 s, the game at ~13 fps with the add-on, the river
counter the same, so not this pass) under the add-on; the human's rock screenshots (ON / OFF, height 0.10 m, no ragged
edge) show the blend at the foot. Cause of the stretching: the ground's textures were read from above (map xz), so on a
steep rock face one row of the ground smeared up the face; the human had to shrink the band to hide it. Changes, offline
PASS on both captures: (1) rocks and cliffs only (class 19, `[terrain_blend] rock_class` / `rock_class2`); (2) the
textures projected on the rock: from above where it faces up, from the side (the face's horizontal axis, -y) on steep
faces, both in between; the layers still from the map at xz; (3) the normal: the ground's at the very foot turning back to
the rock's own up the band (`fillet` power 2), the ground's normal-map detail on it in each projection's frame. STRETCH
(detail up-down / across on the changed pixels): from above only 0.88 / 1.00, projected 1.01 / 1.14, Fox's rock there
0.99 / 1.18 (night / field); KEEP exact. Also: the 30 s line counts Fox's terrain colour draws against mask draws and
misses (the first test logged only 3-31 mask draws per frame: to see whether the mask misses ground), and debug view 3
paints the mask red and the rocks blue. Built 19:34, DEPLOYED 19:37 (human: "Deploy").
**Amendment 5 (2026-10-28, second test; human: "Still not looking great"):** the mask is complete (30 s: Fox's terrain
colour draws 186,133, mask drawn 184,702, missed 1,431 = 0.8 %, the first frames). The screenshots (photo mode, tan rock
blocks and ruin blocks on grey gravel, height 0.5 m): ON gives the block's lower third a mottled grey band, darker than
the face: the ground's texture (another scale and contrast) pasted on the rock and the fillet tilting a sunlit face's
normal toward the ground's. Not stretched any more, but it reads as a stain, not as the block sitting in the ground.
Proposed next (waiting for the human): keep the rock's own texture and lighting, tint its foot toward the ground's average
colour (dust), higher in its cracks and hollows than on its bumps (an irregular edge, not a level band), the ground's
own texture and normal only in the last few cm at the contact; the current look kept as a switch for an A/B. If that
fails too: stop and archive.
**Amendment 6 (2026-10-28, human: "It should only affect the bottom of each model"): FOOT DUST style built (20:12), not
deployed.** The band is no longer "height above the heightmap" (2 m per texel, it runs inside rocks on mounds and under
half-buried blocks, so the middle of a model could count as its foot; below it the old weight was full) but the distance
straight down to the visible ground (`FootDistance`: 8 screen probes down the band; ground = our terrain mask at or in
front of the probed point; where grass hides the ground the heightmap decides, never where the probe sees rock); no
ground below = untouched (ledges, mid-face, blocks on blocks). Look: the rock keeps its texture and lighting, tinted
toward the ground's colour (its mips x16 blurred) with its own light / dark pattern kept (ratio to the rock's local mean,
4 taps 6 px away), the ground's own texture and normal only in the last `contact` 0.08 m. Defaults band 0.35 m, noise
0.10 m; WORLD Height LOW / MEDIUM / HIGH = 0.2 / 0.35 / 0.6 m. `[terrain_blend] style` 0 = foot dust, 1 = the texture
look of amendments 2-4 (developer tools: Style). Offline PASS (KEEP exact, LINK): foot dust changes 10,930 night / 2,668
field rock pixels (texture: 28,891 / 6,373); at 30-50 m the dust is gentle (the captures are far; the human's tests
were at 1-3 m).
**Note (2026-10-28, human asked how this differs from Skyrim's "ENB Terrain Blending Fix", nexusmods SSE 140041):** that
mod (doodlum, from Community Shaders) only reorders Skyrim's rendering so the terrain draws after the objects; the
blending itself is ENB's / Community Shaders' (a terrain depth of its own, `DepthBlend.hlsl` merges it with the main
depth): the terrain is drawn over objects where its surface runs a small depth gap behind them, fading with the gap. So
the real ground (its own textures, mapping, lighting) covers the object's foot, only where they meet. Ours repaints the
object with a rebuilt ground, hence the stretching and the stain. Proposed (B5, waiting for the human): the same in
Fox's frame: our existing replay of each terrain colour draw (the mask) becomes a terrain-over-object draw (depth behind
the object, alpha from the gap, decal-style blend into the G-buffer as Fox's ground decals; our bit-exact terrain PS
port); to solve: rocks-only gate during the G-buffer pass, cost.
**Amendment 7 (2026-10-28, human: "Do it Skyrim's way"): TERRAIN OVER built (style 2, the new default), not deployed.**
Right after each of Fox's terrain colour draws (core hooks; on the relief's carved terrain inside `ground_terrain_draw`,
the same call the mask used) the draw runs once more with `ps_terrain_over`: its own vertex stages, Fox's terrain textures
and constants as bound, Fox's depth through our read-only view with test LESS (reversed depth: the ground only where it
lies behind something), the decal blend (source alpha into colour rgb, normal rgb, roughness / specular rg; the class
stays). In the pixel shader, from the fragment's depth and the stored one (camera: the draw's own VS b2, read inside
JitterScope, bound as PS b3): the rock's surface height above the ground on that ray (`dy`) gives the alpha (1 at the
contact, 0 at `band`, world noise on the edge); nothing where the ground lies more than `max_gap` (3 m) behind (a hill
behind a rock), where the stored surface is not a rock (class from a copy of target 2 taken at the first terrain colour
draw of each command list; `tblend_on_finish` from HookFinishCommandList, which now also installs with `[terrain_blend]
enable`), or where the rock does not stand up (the flat-stone probes, on the depth and the class copy). The material is
Fox's (our bit-exact port's functions with the draw's own derivatives), its normal from the draw's own tangent frame.
No full-screen pass and no mask for this style; styles 0 / 1 archived (developer tools: Style). Offline
(`MGSVCS_TB_STYLE=2 run_terrain_blend_emu.bat`, every terrain colour draw of the capture exported with the new
`MGSVCS_PS_ONLY` filter of `rdc_export_draws.py`): LINK PASS (its inputs = Fox's terrain VS outputs), KEEP exact on both
captures (non-rock pixels and the ground itself bit for bit Fox's; rock pixels that Fox's later velocity pass marks
round Snake are rock when this runs), 47,696 night / 22,213 field rock pixels changed: on the night hill the real ground
runs up onto the rock's foot (a sand drift, strong where Fox's terrain runs close behind the rock inside the hill).
Plugin built 20:30 (fxc from the deployed folder 95 ms); the 30 s line counts terrain-over draws, misses and target-2
copies. Not verified in game: the look, the add-on's lighting of the blended G-buffer, the cost (one more terrain draw per
terrain draw, its pixel shader mostly an early discard). The grey water in two of the
human's Africa screenshots predates this deploy (19:01): not this pass.
**Amendment 8 (2026-10-28): terrain over measured from the ground UNDER the rock; built, not deployed.** Deployed 22:41
(human "Deploy"); after a short A/B in game the human: "[doesn't] look great. Seems like is not following the ground and
the object, it should happen on the exact line where objects and ground connect, and be blurred in a smooth gradient".
Cause, offline (the weight image): `dy` measured the rock's height above the ground the ray meets BEHIND it, so a hill
rising behind a rock or the ground beyond a cliff's edge counted as a foot: patches far up slanted faces and on ledge
tops (22,213 field / 47,696 night pixels, most off the feet). Now the alpha is the rock's height above Fox's heightmap
straight under it (`h`, the texture style's measure: 0 exactly on the contact line, B0's band that hugs rock bases):
`strength x (1 - smoothstep(0, band, h))`, faded out as the ground behind lies between half of `max_gap` and `max_gap`
(no hard edge where it runs out), nothing below -0.3 m (a hole in the ground); the texture is still the real ground on
its own mapping (no stretch). Edge noise default 0 (a smooth gradient). The replay binds the draw's own VS t1 / b5 / b4
as PS t5 / b6 / b7 (Fox's terrain PS reads none of them; put back) and draws nothing, counted as missed, without them.
Offline: new checks HEIGHTS (the hidden ground fragments on the heightmap: median 1.3 cm field / 0.7 cm night, so the
lookup and the draw's camera agree) and FOOT (changed pixels higher than the band above the ground under them: 0 of
3,197 field, 0 of 12,313 night); KEEP exact, LINK PASS, both PASS; the night cliff: ground from the contact line fading
up the face. `max_gap` 6 / 10 m add 1-2 % pixels; 10 m let one ground pixel (the ground's own rock layer, class 19, with
more ground behind a ridge) change in the emulator, whose class copy has every ground pixel's final class (in game the
copy is taken before the ground's colour draws; stale classes from the last frame are not ruled out): kept at 3 m. The
30 s log line also comes when the blend is switched off (the first test's on-periods were all under 30 s: no line).
Plugin built 23:05 (fxc from the deployed folder 69-378 ms), DEPLOYED 23:34 (human "Deploy"). Not verified in game: the look under the add-on, the cost.
**Amendment 9 (2026-10-29): ARCHIVED.** Human, after amendment 8 in game: "That doesnt look good - lets archive that."
Out of the end-user menu (WORLD rows Terrain Blend (WIP) + Height removed, deploy keys `visual` / `band` dropped);
developer tools header TERRAIN BLEND (ARCHIVED, ADR-0072); `[terrain_blend] enable = 0` (nothing hooked; restart to
arm). All code, the shader, the emulator and its checks kept. DEPLOYED 2026-10-29 10:20 (with ADR-0062 am. 9).

---

## ADR-0071 — Ray-traced reflections in NBGO Lighting (the add-on's scene, the game's reflection weight)

**Status:** accepted 2026-10-28. Human: "add them and after that work on ray traced reflections while I test the menu"
(the lighting improvements list, RT reflections first). R1 built offline; not deployed during the human's test session.
**Date:** 2026-10-28

### Context
- **The game's reflection:** the sun pass computes the environment reflection, as rebuilt in the add-on's `SunLight`
  replacement (shadows_shaders.hpp, `SKY_REFLECTION`, the ES variants):
  - `environmentSpecular = material1 x specularRate x skyColor`;
  - `outSpecular += environmentRate x environmentSpecular`.
  - `skyColor` comes from a 2D sky map and knows no geometry: no objects, terrain or buildings in reflections, and only
    `environmentRate` (the shadow, a floor) to darken it where something should block the sky.
  - `specularRate` = specular map x Fresnel x (1 - roughness) / 2: the game's own reflection strength.
- **The add-on's ray tracing** (D3D12, gi_renderer) already has what a reflection ray needs: the scene (models,
  characters, terrain), `TraceFromSurface`, the hit's surface and albedo (`HitSurface`, `HitAlbedo`), and `HitDirectLight`
  (sun with a shadow ray, sky through an occlusion ray, a sampled lamp with its shadow), in the game's diffuse light units
  times albedo. That is what the screen shows for that surface before exposure.
  - Its outputs carry the exposure (`nearFar.w`), as `CompositeLight` writes the GI.
  - The sun pass already waits on the same fence for the ray-traced shadow, so an output of the same submission is
    ready there.
  - The pack pass already reads the G-buffer's specular target (x roughness, y specular intensity); albedo's alpha is
    unused (1).

### Decision
- **R1, built now:**
  - Pack: albedo alpha = roughness where the specular map is above 0.01, else 1 (not reflective).
  - `TraceReflections` (gi_light.hlsl), one ray a render pixel where roughness < 0.6: a GGX visible-normal sample
    (Heitz 2018) around the mirror direction. A hit gives `HitDirectLight` at the hit; a miss gives 0 with a hit share of 0.
  - `ResolveReflections`: a 3x3 neighbourhood (mean and spread, mixed in by roughness), then history reprojected through
    the reflection's mirror image: the hit distance along the view ray behind the surface, through the last frame's
    view-projection.
    - The history is clamped to mean ± 1.25 sigma and blended at 0.15.
    - Out: rgb the reflected light x exposure, a the hit share; -1 where nothing was traced.
  - `gi_reflect::Reflections` holds its textures (u40-u45), in the shape of `gi_shadow::Shadows`.
  - The sun pass (`NBGO_REFLECT` in its b6 options' padding, t16 the output), where traced:
    `env = traced.rgb + (1 - traced.a) x skyColor x m_lightParams[2].y` (a miss sees the sky, unshadowed), faded back to
    the game's term from roughness 0.4 to 0.6. The game's weight (`material1 x specularRate`) stays on both.
  - Needs ray-traced sun shadows (their sun pass replacement and the scene). Setting `ray_traced_reflections`, off by
    default. Menu: LIGHT > Reflections GAME / RAY TRACED, greyed without ray-traced sun shadows.
- **R2, next:** NRD's RELAX specular denoiser in place of R1's own accumulation, for glossy surfaces past 0.6; hit
  lighting from the GI's radiance cache when the GI runs (bounce light in reflections).
- **R3:** our water's reflections from the same rays (our ocean and rivers keep their own until then).

### Gates
- R1 off by default; one layer at a time.
- In game:
  - wet or polished surfaces and metal show the objects around them;
  - no sky glow under roofs;
  - no ghosting while turning (the history clamp);
  - the cost is measured with the add-on's own timers (the rays are marked under its GI ray timer).

### Amendment 1 (2026-10-28): our clouds in the rays; our water from the same rays

Human: "Does it take into account our clouds too? also do 'the same rays for our water'".
- **Before this, no:** the D3D12 hits (the GI's and the reflections') had the game's sun unshadowed by our clouds and dimmed
  by its overcast, and a reflection ray that reached the sky showed the game's sky map, without our clouds.
- **Clouds in the hits' sun:** `NbgoCloudSun` (gi_light.hlsl), in `SunLight`. It multiplies by our cloud shadow map where
  the hit's sun ray crosses the cloud base, times the clear weather's sun lift (sky-parameter texel 7, 1 to 8), as the
  ground's sun pass does.
  - The inputs are copied to D3D12 at the kick (`copyShared` of `nbgo_clouds::shadowViews`: the map, its placement and the
    sky parameters; t18 - t20; `nbgoFlags.x`). They are a frame old, since the map is made at the fog fill.
  - This also closes "the GI's sun under clouds" (ADR-0070 am. 4's open item).
- **Clouds in reflected sky:** in the sun pass, a traced miss whose reflected ray crosses the cloud base under the map takes
  the map's transmittance there as the cloud share.
  - The clouds' light is the sky's luminance x 1.2 x (0.6 + 0.8 transmittance): grey-white, darker where thick.
  - This is a stand-in for marching the clouds along the reflected ray (R2 candidate).
- **Water:** the water's link 2 (water_reflect.hlsli, made for our archived RT stage) is fed by the add-on.
  - Plugin (mgsvcs_rt_water.h `nbw_*`): two request grids (R32G32B32A32_UINT, half the render size, as `WRtWaterWrite`
    writes them). At `companion_present` this frame's grid goes to the add-on (`NbgoSetWaterRays`) and the other is cleared.
    `rt_water_origin_uav` / `rt_water_result` take this path in companion mode.
  - Add-on: copied at the next kick; `TraceWaterReflections` (gi_light.hlsl, u46 / u47) traces one ray per request (the
    mirror of the eye's ray about the request's normal, GGX-spread by its roughness), lit by `HitDirectLight` (with our
    clouds).
    - Answers in the old lamp layout (zw halves, -2 a hit, -3 the sky) plus the water point traced from.
    - Read back through `NbgoWaterResults` at t29 / t30, with `g_rtw0.w = 2`.
  - Shader: `WNbWaterRead` finds the answers by the pixel's cell (from `WRtWaterWrite`), weighted by the distance between
    the point traced from and this one (within 2 m), since the camera moves in the frame between asking and reading.
    - One rolled loop: unrolled, it added ~5 s to the sea's compile (7.1 s -> 12.4 s; back to 7.1 s).
  - On with LIGHT > Reflections: RAY TRACED (and the ray-traced sun shadows) and `[water] rt_reflections = 1`.
  - The water's own chain stays around it: screen space first, then these rays, then voxels, then the sky.

### Amendment 2 (2026-10-28): R2, NRD's specular denoiser and the GI's bounce in reflections

Human: "Reflections, step 2".
- **Denoiser:** `gi_denoiser::Denoiser` gets a `Signal`.
  - `DiffuseSh` (the light's, unchanged) or `Specular` (RELAX_SPECULAR; IN / OUT_SPEC_RADIANCE_HITDIST; the same history
    lengths as the light's).
  - `gi_reflect::Reflections` holds one at the render size.
- **Guides:** `PrepareReflectionGuides` builds them at the render size, as PrepareGuides does at the light's size, but
  with the G-buffer roughness (albedo alpha), foliage as NRD's strands, and the view depth by parity for moving meshes.
  - Pixels not traced sit beyond the denoising range.
  - The light's camera is reused with the jitter doubled (a render pixel, not a light pixel).
- **Signal:**
  - `TraceReflections` also writes `RELAX_FrontEnd_PackRadianceAndHitDist(light, hit distance)`. A miss is no light, at
    MISS_DISTANCE.
  - `ResolveReflections` takes rgb from NRD's output; the hit share stays R1's own clamped accumulation.
- **Rougher surfaces:** traced below 0.85 (was 0.6); the sun pass fades back to the game's sky reflection from 0.7 to 0.85
  (was 0.4 to 0.6).
- **Bounce:** `HitCachedIndirect` adds the GI's multibounce light at the hit (reflections and our water's rays).
  - `HashGridCache_FindCell` is InsertCell's search without the insert, so the cache grows only from the GI's rays.
  - Only while the GI runs (`lightLayout.z` > 0: the cache is bound then). The direct part stays traced per hit (sharp
    shadows).
- **Safety:** creating or recording the reflections is caught in gi_renderer. On failure the reflections stay off for the
  session ("Ray-traced reflections are off: ..."), and the other rays carry on.
- Compiled: DXC all kernels; fxc the sun pass. Built, deployed 2026-10-28, untested. The cost grows with the traced pixels
  (rougher surfaces now) and NRD's passes; measure in game.
- **First run (2026-10-28 18:18-18:30, a river map, 2560x1440 DLAA, every lighting option on):**
  - The reflections ran all session and were rebuilt cleanly on each End toggle; no "are off" line, no device loss.
  - The water rays run end to end: 80-270 frames per 10 s sent requests, and the water drew with 1,500-12,000 answer reads.
  - Frame rate (the river's frame count as the clock): about 13 fps with the lighting on, about 75 fps with End off. Not
    split: the reflections are timed inside the GI's passes, and the add-on's cost measurement has no reflections step.
  - Look: not reported.
- Built offline 2026-10-28:
  - DXC: all changed kernels;
  - fxc: the sun pass x4, ocean2_ps, river3_surface_ps;
  - the add-on and the plugin build.
  - Not deployed.

### Amendment 3 (2026-10-30): the reflections' noise, two switches

Human: "Should we improve reflections noise?", then "Yes, do it" (measure first, then each fix behind its own switch).

- **Causes found in the code:**
  1. **Two signals, two filters.** A miss left no light and a hit share of 0. The sun pass added the game's sky by
     (1 - share). The light went through NRD, but the share went through R1's short history (a 3 x 3 mean, 15 % a
     frame, clamped). The two never agreed, so glossy surfaces that mirror both things and the sky flickered between them.
  2. **Plain random lobe samples**, white noise each frame.
  3. **Rare bright hits** (a lamp's random choice in the shade), with NRD's anti-firefly as the only guard.
- **Fix 1, `reflections_sky_in_rays`:**
  - At the game's sun pass, `ray_tracing::noteSun` keeps the sky reflection map (t15) and its colour (cPSLight c3.rgb x
    c2.y). At the kick the map is copied shared like the clouds (t22), and the colour over the output scale goes into
    `GIFrameConstants.nbgoSkyColor`, with the engine's world-to-view as `nbgoView`.
  - In `TraceReflections`, a miss carries `NbgoMissSky`: the sun pass's own lookup, for the mirror direction in view
    space, with its roughness blend and our clouds over it (as am. 1 has them in the sun pass). Its share is 1.
  - NRD now cleans one signal. The sun pass is unchanged: with share 1 its `(1 - a) x missSky` term is 0.
  - With no map (a sun pass without sky reflection), misses fall back to R1's behaviour.
- **Fix 2+3, `reflections_steady_rays`:**
  - The lobe samples are interleaved gradient noise per pixel (Jimenez 2014), stepped from frame to frame by the R2
    sequence (Roberts 2018).
  - Each ray's light is capped at 8 exposed (luminance).
- **Switches:** both are add-on settings, off by default. In our plugin they are developer tools > REFLECTION NOISE (NOW
  TESTING), live, sent with the other lighting settings and not saved by the menu.
- **Measurement:** autotest variants refl0 (the game's reflection), refl1 (ray traced as before), refl2 (+ fix 1) and
  refl3 (+ fix 2+3). `tools/autotest_report.py` measures only where refl1 changes the picture against refl0 (more than 2 %):
  - flicker there;
  - temporal noise (each pixel's spread);
  - grain (|pixel - 5 x 5 mean| over the game's);
  - the level against refl1.
  - Gate for turning a fix on: less flicker and noise than refl1, with the level within 5 %.
- Built 2026-10-30 (the add-on with all of its DXC kernels, and the plugin) and deployed 13:1x. The human's [autotest]
  set to refl0-refl3 with 6 frames; it runs on Page Down (auto = 0). Not yet run.

### Amendment 4 (2026-10-31): the river in the rays; the steadier rays on the water

Human: "Our water simulation (river v3) is using our ray tracing reflections?", then "Yes, wire it".

- **What was there:**
  - The sea (ocean v2) sends its rays to the add-on (am. 1) whenever Reflections is RAY TRACED.
  - The river asks only from its chain variant (ADR-0037 am. 24) or our look. With the approved Fox's look (chain 0,
    look 0) it drew its screen-space reflection over Fox's sky picture, and never asked for a ray.
  - The water's own kernel, `TraceWaterReflections`, had neither of am. 3's fixes.
- **River, `[water] river3_ray_reflections` (default 0):**
  - When the switch is on, with the chain and our look off and the add-on's water rays live (`nbw_on`), the river draws
    with the chain variant in a "rays only" form (`river3_rays_only`).
  - No sky map is bound, so the sky is Fox's picture × Fox's look's shadow factor, as without the chain.
  - r16.z = -1 means no blocked-ray guess.
  - The rays answer between the screen and the sky.
  - Two differences from Fox's look are left: the chain's march (with its "behind something solid" case), and the voxel
    link, which answers nothing while the voxel world is unbound.
  - Menu: Water > "Ray-traced reflections (Fox's look)" and developer tools > REFLECTION NOISE > "The river in the rays"
    are the same switch. The first time it is on, the two chain shaders compile (fxc: 12 s + 9 s).
- **Water rays, `reflections_steady_rays`:**
  - `TraceWaterReflections` takes the same IGN + R2 lobe sample.
  - Its light (already exposed there) is capped at 8. The water has no denoiser, so the cap matters more there.
  - A miss still answers "sky" (-3), and the water uses its own sky.
- **Measurement:** the same refl0-refl3. refl0 turns the add-on's reflections off and with them the water rays, so at a
  river the reflection mask covers the river too. The river keeps moving under the pause, so its flicker is judged
  against refl0's.
- **Build trap:** MSVC here prints its /showIncludes lines in Portuguese, so ninja never sees that gi_renderer.cpp depends
  on the generated gi_shaders/*.h. After a shader-only change, touch gi_renderer.cpp, or the add-on is not relinked (the
  first build today kept yesterday's 15:26 binary).
- Built and deployed 2026-10-31 12:55. The human's INI has `river3_ray_reflections = 1` for the test. Untested.
- **Why no run ever started:** the first menu start (12:5x) logged "variants is empty". `at_parse_variants` let through
  only the names on its fixed list. refl0-refl3, the lens variants and the weather variants (wxc*) were applied by
  `at_apply_variant` but dropped by the parser. They are let through now; deployed 17:04.
- **The river first on:** the river's chain shaders compiled in 20 s in game (logged), a one-time pause. After that the
  river read the rays: about 200 frames a 10 s with answers.
- **Measured (read 2026-11-06 from the runs of 2026-10-31):**
  - 20261031_192735 (2.49 % of the picture, a still view): temporal noise refl1 0.0034, refl2 0.0015, refl3 0.0012; flicker
    0.09 % -> 0.00 %; level within 0.3 %. Both fixes pass the gate.
  - 20261031_173137 (7.17 %, the game's own reflection already flickers 10.5 %, so something moves in view): refl1 12.47 %
    / 0.0183, refl2 12.26 % / 0.0185, refl3 12.95 % / 0.0193. No gain; refl3 is slightly worse (mean flicker 10.32 against 9.17).
  - The defaults stay off for now: Phantom FX 2.0.0 (2026-11-05) has its own traced reflections and DLSS Ray
    Reconstruction, which may replace this path.

---

## ADR-0070 — Companion mode: Phantom FX as its author ships it, ours steps aside where they overlap

**Status:** accepted 2026-10-27 (human: "Analyse the mod again and our approach. lets simplify things. what do you
suggest?", then "Do it"). Supersedes ADR-0069's built-in copy (archived, off; code kept).
**Date:** 2026-10-27

### Context
- ADR-0069 copied Phantom FX's code unchanged into our plugin. Their code is written for ReShade's events. Our hooks and
  `pfx_bridge.cpp` stood in for ReShade, and every place they differed was a separate bug:
  - their fog never saw the game's shaders (black ground, am. 18);
  - lists run inside lists (black DLSS input, am. 17);
  - lamp frames ending at the present (am. 19);
  - Mother Base's ray-traced world: 29 objects against 173,000 in Africa, so the sun shadows vanished (2026-10-27).
    Their own previews show Mother Base ray-traced.
- Their DLSS ran only once End had turned our effects off. Our bind-time shader swaps hide the passes their code knows by
  the bound shader.
- Their mod alone was never run on this machine, so no fault could be pinned on their code or on our hosting.

### Decision
1. **Baseline first:** one session of their release alone (ReShade 6.8+ with add-ons, installed by the human).
   - Our plugin is idle that session: new `[core] idle = 1`, nothing hooked.
   - Check the Mother Base spot (sun shadows) and a lit outpost at night (lamp flashing / black blinks).
2. **Companion mode** (`[phantom_fx] companion`: -1 auto = on when `PhantomFX.addon*` is in the game folder, 0, 1):
   - The built-in copy is forced off: rt4, smooth sun, their fog / upscaler / fps / draw distance, and the autotest.
     Our DLAA's NGX start-up is off too.
   - Every live switch in End's list is held off every 50 ms (`companion_tick`), except the allow-list: water.
   - Hit marker, photo mode, bike, dog and the menu are not on the list and keep running.
   - In the player menu, the Light, Atmosphere and Image rows read PHANTOM FX (unavailable). A footer line points to
     their menu (Home).
   - Layers come back one at a time, each after an A/B with Phantom FX on.
3. The built-in copy is archived:
   - Player-menu rows from ADR-0069 am. 20 (Lamp Lighting, Ray Tracing, Smooth Sun, Volumetric Fog) are listed only
     while it runs.
   - The RAY TRACED choices are refused while it is off.
   - The developer tools label it ARCHIVED.
   - The human's INI: rt4 0, rt4_pfx_look 0, volumetric_fog 0, upscale_mode 0.
4. Keys freed for ReShade:
   - Home was our snapshot key (about 200 MB a mode to C:) and is ReShade's overlay: `snapshot_hotkey = None`.
   - `parse_hotkey` now reads `None` and `0` as no key. "0 = none" in the INI used to give F8.

### Consequences
- Their settings live in ReShade's overlay, not our menu. Mixing per row (their rays + our soft sun) is gone.
- Their fixes, DLSS, frame generation and HDR arrive as they test them.
- Not yet known whether ReShade and our hooks run together: the first companion session tells.
- Built and deployed 2026-10-27, untested. The human's INI is set for the baseline (`idle = 1`).
- **Installed for the human 2026-10-27 15:17** (their OK for both downloads):
  - Phantom FX v1.8.0 from the GitHub release (`PhantomFX-1.8.0.zip`, SHA-256 `3b62f772…66bb` matched), extracted into
    MGS_TPP (147 MB, no file there before): `PhantomFX.addon64`, the `PhantomFX` folder (licences), `nvngx_dlss.dll`,
    `nvngx_dlssg.dll`, `sl.*.dll` (5) and `amd_fidelityfx_*.dll` (3).
  - ReShade 6.8.0 with add-ons from reshade.me: `ReShade64.dll` unpacked from `ReShade_Setup_6.8.0_Addon.exe` (the
    installer was not run) as `dxgi.dll`. ReShade writes its own `ReShade.ini` / `ReShade.log` on first start.
  - Uninstall: delete those files, plus `ReShade.ini` / `ReShade.log` and `PhantomFX.ini` / `PhantomFX.log`.
- **Baseline session 2026-10-28 09:16-09:20, their mod alone (our plugin idle):** human: "It works".
  - PhantomFX.log: start-up device check passed; motion blur, FXAA, visibility tests and object brush hooked; NGX
    initialised, DLSS available (Quality).
  - Their settings (PhantomFX.ini): the ray-traced set (shadows, lights, GI, ray quality 4), volumetric fog physical,
    soft and screen-space shadows, GTVBAO, SSILVB, HDR on, uncapped frame rate.
  - Verdict: the Mother Base shadow loss and the lamp blinks were our hosting, not their code.
- **First companion starts (2026-10-28 09:24-09:33): the game crashed at start, 4 times.**
  - Every time: an access violation in NVIDIA's D3D11 driver (`nvwgf2umx.dll+0x421309`) on a driver worker thread.
    `tools/hang_stacks.py` now reads a crash dump's exception stream, which showed it.
  - Cause (from the logs): our start-up creates a dummy D3D11 device to find the vtables. Under ReShade it went through
    ReShade, which loaded its add-ons on it. PhantomFX.log shows Phantom FX initialising on our start-up thread
    ("Immediate context ..." on thread 7452). We then released the device under it.
  - Also seen: their photo mode reported "camera, input or pause code is unexpected; photo mode is unavailable": our photo
    hooks patch the same code first.
  - **Fix:** with ReShade present (`dxgi.dll` exports `ReShadeRegisterAddon`) there is no dummy device. MinHook (through
    `pfxb::hook_function`) hooks `d3d11!D3D11CreateDevice` over ReShade's own hook. Our vtable hooks go into the device
    and context the game gets, once (`install_device_hooks`, the old tail of `init_hooks_thread`). The tint / Present
    paths are off under ReShade. Built and deployed 2026-10-28, untested.
- **Second companion start (09:42-09:46): the game ran, Phantom FX worked, no crash.**
  - Human: "our insert and delete didnt work". The log had "menu visible=1 (hotkey)" and the blit captured, so the
    keys arrived and our after-blit ran.
  - Phantom FX builds the final picture after the game's last 2D pass (DLSS output, HUD at full size, HDR) and drew
    over ours.
  - **Fix:**
    - Our plugin registers with ReShade as an add-on of its own module (`src/plugin/pfx_shim/reshade_glue.cpp`, ReShade's
      headers v6.8.0 in `third_party/reshade`, BSD-3, downloaded with the human's OK).
    - At `reshade_present` (after the add-ons' present work, before ReShade's overlay), `companion_present` draws the hit
      marker, the menu and photo mode on the native immediate context, into a back-buffer view made for that frame only.
    - The after-blit path skips them while `g_reshadeDraw`.
    - Same UI. HDR may tint its colours (the back buffer is HDR while their HDR is on).
  - Built and deployed 2026-10-28, untested.
- **Third companion start (2026-10-28):** human: our photo mode and Insert menu work, but "our effects such as water is
  not working".
  - The water's 5 s line read "combine frames 0, main depth 0x0" all session.
  - The game never created `b94d5406` (the lighting combine the water takes its frame clock and depth from). With
    Phantom FX it draws the volumetric-fog family instead: DR_VolFog_TppTonemap `37946ec9`, _MD `e0eed987`, rain
    `16e4e3e2` / `33ffeb71`. Same inputs (t11 depth).
  - **Fix:** `mgsvcs_water.h` takes that family as the combine and as the rain combine. Built and deployed, untested.
  - Every other layer of ours is held off by design (companion allow-list = water only).
- **Fourth companion start (10:16-10:18, Mother Base):** human: "Checked ocean mb, still not working".
  - The volumetric-fog combine was now captured, but there was no "water ready": the ocean was never taken.
  - The game drew Fox's ocean with another permutation of Primitive_TppFourierOceanHQ, `8562c7a855d9a206`. It appears
    only in today's Phantom FX runs (the old ones: `a0f77767` 187 times, `fb36ea86` 340 times). Same textures and
    constants as `a0f77767`, but other code, so the water's "other build" code-hash match missed it.
  - **Fix:** `g_waterFoxPs3` keeps it as ocean slot 0's permutation (`water_fox_ps_slot` checks it). Built and deployed,
    untested.
  - Lesson for the companion allow-list: Phantom FX changes which shader permutations the game picks. Each layer we
    bring back needs its Fox shaders re-checked under it.
- **Fifth start (2026-10-28): water and the Mother Base ocean work (human: "Its working now").**

### Amendment 1 (2026-10-28): our own build of the lighting add-on, NBGO Lighting

Human: remove every mention of Phantom FX and use the technique names; drop our outdated lighting for theirs; the whole
mod controlled from our menu, not ReShade's; End turns everything off and on. Then "start building our own version of
their addon".
- **Source:** their repository cloned into `third_party/phantom_fx_addon`, branch `nbgo` from tag `v1.8.0` (the release
  tested on 10-28; HEAD was 55 commits ahead). Their CMake fetched its pinned, SHA-256-checked dependencies (human's OK).
  Built unchanged first (`tools/build_addon.bat`, VS Build Tools 18 CMake + Ninja): 106 steps, no errors.
- **Our changes** (`src/addon/nbgo-lighting.patch`, README there; `third_party` is not in git):
  - `src/nbgo_control.cpp` exports `NbgoApplySettingsFile`, `NbgoWriteSettingsFile` (their own settings format and
    parser; `applySettings` also saves), `NbgoSetEnhancements` and `NbgoEnhancementsOn` (F1's switch).
  - Their tab in ReShade's overlay is out (`NBGO_OVERLAY` option, off).
  - Names: `NBGO-Lighting.addon64`, `.ini`, `.log`; add-on NAME "NBGO Lighting".
- **Licences:** their MIT LICENSE and every third-party licence (16) ship in `NBGO-Lighting/` beside the add-on
  (`src/addon/licenses`, copied into `dist` by the build). Their copyright notice must stay with the add-on, and a
  credits line is planned for the menu.
- **Plugin:**
  - Companion mode recognises `NBGO-Lighting.addon*` (or the original).
  - `menu_set_all_off` calls `NbgoSetEnhancements`, so End, the menu's all-off and the snapshot Fox pass switch the
    add-on too.
  - Menu texts name it NBGO Lighting.
- **Installed 10-28:** via `deploy.py` (add-on + licence folder). The original release files moved to
  `MGS_TPP/_disabled_PhantomFX_1.8.0/`, not deleted. The human's settings were copied to `NBGO-Lighting.ini`. The runtime
  DLLs are the same pinned files.
- **Gap until the next step:** the add-on's options have no menu now (its overlay tab is gone). It runs with the copied
  settings.
- **Next:**
  - our Light / Atmosphere / Image pages write its settings through `NbgoApplySettingsFile`;
  - our old lighting to the developer tools' archive;
  - a credits line.
### Amendment 2 (2026-10-28): NBGO Lighting's options on our pages

Human: "Yes, menu rows next". Built in `src/plugin/mgsvcs_nblight.h`:
- **Settings:** `g_nl` copies the add-on's `NBGO-Lighting.ini` at start. A change held 250 ms is written to a temp file
  in its own format and sent through `NbgoApplySettingsFile` (the 50 ms feature tick, `nl_tick`). The add-on applies it
  live and saves its file, which stays the only place the settings live.
- **Rows** (technique names only), where the add-on's ray-traced option already wins over its screen-space one:
  - **Light:** Sun Shadows (GAME / SOFT / RAY TRACED, + Shadow Map Detail), Contact Shadows, Lamp Shadows (GAME /
    CONTACT / RAY TRACED), Ambient Occlusion (GAME / GTVBAO), Global Illumination (GAME / SCREEN-SPACE / RAY TRACED),
    lamp and bounce ray counts. Advanced: sun size, flashlight, occlusion, bounce strengths.
  - **Atmosphere:** Volumetric Fog (GAME / VOLUMETRIC / PHYSICAL). Advanced: physical haze.
  - **Image:** Upscaling (GAME / DLAA / QUALITY … CUSTOM), Upscaler (DLSS / FSR), Frame Generation, Frame Rate (60 FPS /
    UNLOCKED), HDR. Advanced: sharpening, custom scale, HDR paper white. Frame generation, HDR and the upscaler under
    frame generation note "restart".
- **Pages:** `nl_install_pages` (companion start) points the Light, Atmosphere and Image pages at these rows. Our old
  lighting rows stay only for the plugin without the add-on, plus the developer tools: the archive.
- **Credits:** System > ABOUT > Credits names the original (Phantom FX by Bustanity, MIT) and the third-party parts. The
  licences sit in the NBGO-Lighting folder.
- Built and deployed 2026-10-28. **Verified in game the same day** (human: "Seems to be working"):
  - 48 menu changes sent with none refused.
  - End 13 off / 12 on, matched by "Visual enhancements off / on" in NBGO-Lighting.log.
### Amendment 3 (2026-10-28): our sky = NBGO Lighting's physical sky, with our volumetric clouds in it

Human: "analyse their physical sky and turn it ours (make it better) and implement our volumetric clouds in that system",
then "Yes, build C0". Design and analysis: `analysis/sky_clouds_design.md` (gaps G1-G7; steps C0, C1 deck from the
clouds, C2 cloud shadows, S1 night, S2 sun disc / region albedo).
- **C0 built** (one change from the design: the cloud march stays in the plugin, with its tested weather, region, fade and
  formation logic; it is lit by the add-on's tables, so the sky still has one light):
  - **Add-on** (`nbgo-lighting.patch`, now 402 lines):
    - `atmosphere::skyTables` gives the plugin its transmittance, sky-view and sky-parameter views (physical look only).
    - `atmosphere::setClouds` takes the plugin's cloud image. `drawSky` binds it at t9 (a clear 1x1 image without
      clouds, or when the image is older than 250 ms).
    - `SkyDraw` composites `color = color x a + rgb x sunlight` after the sky, sprite and deck, before the height fog.
    - Exports `NbgoSkyTables` and `NbgoSetClouds`.
    - All 4 SkyDraw variants (MOON x HDR) compiled offline with fxc before deploying.
  - **Plugin:**
    - `cloud_common.hlsli` `CLOUD_NBGO`: the sun from its sky parameters (texel 1), the sky light from its sky-view
      table read with its own UV layout, transmittance from its table (same layout as ours).
    - `g_cloudCsNb` (the 4 passes with `CLOUD_NBGO`, companion only).
    - `clouds_draw`: at Fox's sky draw in companion mode it runs the passes with its tables, hands the image over and
      lets the draw continue. The Fox cloud-layer skip and the star dimming stay as they were.
    - `skydome_bind` does not swap the sky shader in companion mode.
    - `g_cloudsOn` joins the companion allow-list.
  - **Menu:** Atmosphere > Volumetric Clouds (key `clouds`; notes "needs Volumetric Fog: PHYSICAL"). Advanced: Cloud
    amount (`cloud_amount`), Cloud brightness (`cloud_light`, 1 = physical, new saved key).
  - **Human's INI:** `cloud_amount` 2.0 -> 1.0 for this test (2.0 closed the breaks into a deck, 10-23 review). `clouds`
    stays 1. Their fog's look is the game's: clouds need PHYSICAL.
- Built and deployed 2026-10-28, untested in game.
- **First C0 start (11:23):** human: "Not working".
  - `NBGO-Lighting.ini` still had `atmosphere_look=mgsv` and no menu change was sent, so the physical sky never ran and
    the clouds never started (no "clouds ready").
  - **Fix:** Volumetric Clouds ON now sets Volumetric Fog to PHYSICAL. At start, clouds on with another look switches
    it (logged). Deployed.
- **Second and third C0 starts:** human: "Still not showing". The physical sky ran (`atmosphere_look=physical`, "the
  physical sky draws in place of the game's"), but no "clouds ready".
  - Counters (`clouds (10 s)` line, kept for now): sky-shader draws seen through Draw 0, DrawIndexed 0, DrawInstanced 0,
    DrawIndexedInstanced 0, with the clouds switch on.
  - Cause: Fox draws its sky instanced. In companion mode none of the conditions for hooking instanced draws held (our
    DLAA, rt4, their upscaler and fog copy all off), so those hooks were not installed. The cloud path only ran at
    Draw / DrawIndexed.
  - **Fix:** instanced draws are hooked in companion mode too (and the Vx variant is not). `clouds_draw_instanced` runs
    the shared `clouds_companion_sky` and skips Fox's cloud layers. Deployed.
- **Fourth C0 start:** still zero sky draws through all four draw kinds.
  - The real cause (LIKELY): our PSSetShader hook is patched with `patch_slot` on the first context vtable only, while
    the draws are patched per vtable (24 under ReShade). On the other contexts `t_lastPs` never sees the sky shader.
  - Human asked whether the lighting was being adapted to the clouds or the reverse: the clouds to the lighting. Picked
    the proper version: "do it".
- **C0 redone as designed: the clouds are marched inside the add-on.**
  - `src/nbgo_clouds.cpp`: noise once; at the physical sky's draw, the ambient, march, rebuild and camera passes on its
    context, lit by its tables. CS state is saved and restored. Composited at t9 as before.
  - Shaders: our files embedded by `tools/gen_addon_cloud_shaders.py` into `nbgo_cloud_shaders.hpp`
    (`CLOUD_GAME` + `CLOUD_NBGO`). All 7 passes compiled offline from the embedded text.
  - The game's cloud layers (`inPotentialTexture` / `inCylCloudTexture`) are skipped in `atmosphere::draw` while ours
    drew in the last 250 ms. Stars are not dimmed yet (S1).
  - **Plugin:** `clouds_params` (the old `clouds_run`'s weather, region, wind, fade and formation part) sends the 15
    cClouds rows every frame at ReShade's present through `NbgoSetCloudParams`. No send for 1 s means no clouds. The
    plugin-side march, the instanced-hook detour and the counters are gone.
  - Patch now 2165 lines (mostly the generated shader header). Built and deployed, untested.
- **C0 in game: works** (human: "It worked").

### Amendment 4 (2026-10-28): the weather is our clouds' (C1 + C2)

Human: "some things that were fixed on clouds now return, like the overcast. the sky brightness should always be the same,
and overcast means our cloud system filling the sky instead, with the shadows being based on that".
All in the add-on (`nbgo-lighting.patch`, 3273 lines), active only while our clouds draw (`Fog.NbgoClouds`, the old
`Padding`):
- **C1, sky:** `SkyParameterPass` takes overcast = 0 for the sky, sun and deck, so the sky keeps its clear level and
  the cover is our clouds. The game's overcast still thickens the height fog (rain, mist).
- **C1, sun level:** sky-parameter texel 7 (`ClearSunTexel`, the table is now 8 wide) holds the ground's sunlight per
  unit of the sky's from clear weather (5 % a frame). The sun pass multiplies the game's (overcast-dimmed) light by held
  / now (1 to 8).
- **C2, cloud shadow map:** `nbgo_clouds::shadows` at the fog fill, after the sky tables. Our `CloudShadowT` (no
  detail), 256 x 256 over 20 km on the cloud base's plane, re-centred in 2.5 km steps, toward the sun pass's sun
  (cPSLight c0 through m_view, as the ground's shadows fall). A 1x1 placement texture carries origin / size / plane.
  Kernel = generated `commonSource()` + `ShadowKernel`.
- **C2, fog:** `FogMedia` multiplies the froxel's sun share (not its history) by the map where the sun ray crosses the
  cloud base (t8 / t9; saved compute views 8 -> 10).
- **C2, ground:** their `SunLight` replacement multiplies the shadow by the map (`g_nbgoClouds` in the b6 options'
  padding; t5 sky parameters, t13 map, t14 placement, restored after the draw). World = `mul(float4(v, 1), m_view)`:
  their column-major `m_view` is the fog's view-to-world rows.
  - Needs their sun shader to draw (soft, contact or ray-traced sun shadows on). The human has ray-traced on.
- Every changed shader compiled offline in every variant (SkyParameterPass, FogMedia, SunLight x4, SkyDraw, the shadow
  kernel). Built and deployed 2026-10-28, untested.
- Not yet: stars behind the clouds, the GI's sun under clouds, night.
- **Next: first companion session.** The human's `[core] idle = 0`. Our `unlock_fps = 1` / `draw_distance = 1` keys
  stay in the INI, but companion mode zeroes them before our extras start, so only their hooks go in.

### Amendment 5 (2026-10-28): our other effects back with the add-on

Human: "All our efects (eye adaption, filters, 3d terrain/walls, footprints, motorcycle, dog, etc)".
- **What blocked them:** `kCompanionAllowed` held off every live switch but water and clouds.
  - Motorcycle, Ridgeback, hit marker and photo mode were never on that list. They kept working.
- **Why holding them off was right until now:** the add-on knows the game's passes by the shader bound at a draw.
  - Its PS role maps are in `atmosphere`, `hdr`, `indirect_light`, `upscaler` (passOf), `shadows` (sunOf) and
    `global_illumination` (sky probe, camera velocity). `gi_inputs` keeps a VS kind map: NewTerrain_Depth / Shadow,
    fox3ddf_*, tpp3ddf_*.
  - Three of our effects draw a watched pass with a copy of the game's shader:
    - the grade (filters, our grade): the upscaler and HDR watch `Tonemap`;
    - the terrain VS (3D ground tessellation): the ray-traced scene's terrain;
    - the grass VS (footprints' grass bend): the ray-traced scene's models.
  - Bloom too, as a precaution: HDR's `CopyReductionX4` may be the bloom extract `c852`.
- **Fix, `nbgo_alias`:** a lock-free table of up to 64 pairs (our shader -> the game's) in the add-on, exported as
  `NbgoAliasShader`.
  - Every lookup above asks it first. The table is cleared when the device goes.
  - Our plugin sends each pair once (`companion_alias`):
    - from `HookPSSetShader`, when our copy takes the grade, the bloom chain or GammaControl;
    - from `mgsvcs_ground.h`, at the tessellation and grass-bend binds.
- **Back on the allowed list:** eye adaptation (all three modes), filters, our grade, bloom, footprints, 3D ground,
  3D walls.
  - Wall relief swaps model **PS** only, which the add-on does not watch.
  - Lighting, AO, GI, fog, sky, tonemap and AA stay the add-on's.
- **Eye adaptation, new path (`mgsvcs_eye.h`):**
  - Our combine copy carried the factor (b94d5406 `g_toneP1.z`). Under the add-on the game's own combine draws (the
    add-on changes its inputs), so that copy cannot run.
  - `eye_companion_combine` runs at the combine draw (any form: the volumetric-fog family or b94d5406):
    - before it: `exposure_update` (NATURAL / OFF / HUMAN / photo Exposure, unchanged);
    - before it: `eye_curve_cs.hlsl` copies the combine's cPSMaterial c0 (TppTonemap a, T, b) plus the factor into a
      one-element buffer;
    - before it: photo mode's focus inputs. These had been missing in companion sessions.
    - after it: HUMAN's meter. It reads the combine target's alpha, the game's own meter input either way.
  - The grade copy (`MGSVCS_EYE`, t24) decodes sRGB, undoes the curve (x = T - b + 1 / (a (T + b - y))), scales, and
    applies the curve again.
    - With the eye on and no other copy of ours on the grade, an eye-only copy is bound: vanilla contrast and saturation,
      plus dither.
  - With `MGSVCS_EYE` off, the grade compiles to the same bytecode as before (checked: grade and film variants).
  - **Known limits:**
    - The 8-bit combine target clips at 1, which is light 4 with the usual curve. A clipped highlight comes back as 4 x
      factor.
    - With the add-on's HDR on, its own grade replaces the game's, so no filters and no eye factor. The menu rows say so.
- **Menu:** the add-on's rows replace the Light and Image pages, which had hidden our rows there. Copies of our rows
  (same keys) now follow its rows:
  - Light: Eye Adaptation, plus the Exposure / Adaptation strength / Night darkness sliders;
  - Image: Filter, Intensity, Print timing, Halation, Film grain, the cutscene-lens rows and all of their sliders.
  - The World page (footprints, 3D ground, 3D walls) was never replaced.
- **Built and deployed 2026-10-28, untested.**
  - Compiled offline: the grade with the eye step (normal and film), eye_curve_cs.
  - The human's saved state brings back eye adaptation NATURAL, footprints, 3D ground (tessellation) and 3D walls at
    once. Filters, bloom and grade are saved off.

### Amendment 6 (2026-10-28): the clouds get the weather again; filters and eye adaptation with HDR

Human, after the first am. 5 session: "Adapt the filters for hdr too, so they can work simultaneously" and "the cloud
overcast and rain is not working like it should and did previously, where the clouds changed as the weather comes. have
you taken into account those advanced options we had?"
- **Clouds, cause:** no companion session ever read the game's weather.
  - Every session before companion mode logged "atmosphere: weather ..."; none since.
  - The clouds sat on their no-weather fallback all session: cover 0.11, base 1600 m.
  - The advanced cloud options (formation lead / lag, sync fade, cloud scale, region, rain darkness, cover rise and fall)
    are all still in `clouds_params`. Every weather-dependent one waits for a known weather.
  - Not pinned down: whether photo mode's weather hook site stopped running, or the update in `HookExecuteCommandList`.
    The add-on does not patch that code (its weather menu follows pointers; its only code patch is the sun step).
- **Clouds, fix (`mgsvcs_atmo.h`):**
  - `atmo_weather_block` reads the weather manager's state block directly: global exe+2bd3600, block at +0x80
    (ghidra_recon.md, VERIFIED the same block the hook site captures and the clock object). The hook site stays first.
  - The clock falls back to the same block.
  - In companion mode `atmo_update` runs on the feature thread (companion_tick, CPU only) instead of after command lists.
  - The weather line now says where it read the weather. A once-a-minute line says why it is unknown, while it is.
- **Eye adaptation:** the am. 5 session logged no line from it.
  - Now a line every 10 s while an eye mode is on: combine draws, the game's exposure, the factor, curve and grade state.
  - `scene_capture_armed` now counts HUMAN too (it reads the scene constants).
- **HDR filters:** with HDR on, the add-on draws its own grade (hdr_shaders.hpp Grade) at the game's grade draw.
  - That grade tonemaps the HDR scene with the game's curve (t8) to rebuild the SDR image, runs the game's grade, then
    gives back the light the curve took (RenoDX UpgradeToneMap).
  - Our grade copy gets the same form (`MGSVCS_HDR`):
    - the curve, then our grade and filter (80s Movie / E3 2013) on the rebuilt image, then the give-back;
    - the eye factor scales the scene light itself (exact: nothing is clipped in HDR);
    - no dither.
  - The add-on: `nbgo_alias::setHdrTwin` / `hdrTwin`, exported as `NbgoHdrTwin`. At `Role::Grade`, `hdr::draw` draws our
    twin when the bound shader has one, else its own grade.
  - The plugin: `companion_grade_twin` (mgsvcs_nblight.h) compiles the twin of each grade copy (grade v1, film, eye
    step) at its first bind while `g_nl.hdr`, and sends it once.
  - Without the define, both SDR variants compile to the same bytecode as before (checked).
  - The HDR-limit notes from am. 5 are gone from the menu.
  - **Known limit:** with HDR, the film's halation and print-timing meter read the grade's input, which is now HDR
    light. Highlights above the curve read clipped at the table's top, so the timing may sit a little dark in bright
    scenes.
- Built and deployed 2026-10-28, untested. The human's NBGO-Lighting.ini has `hdr=0`; HDR takes a restart.

### Amendment 7 (2026-10-28): no combine swaps with the add-on; the weather's exposure hold

Human, after the am. 6 sessions: "Filters do not work when HDR is on, they should. hdr off is buggy, looks like theres no
lightning. when cloudy, the sky is brighter than when clear sky, instead of being the same (and the clouds overcasting the
light)".
- **"No lighting" with HDR off, cause:** the combine's form follows the add-on's HDR.
  - With HDR on, its HDR patches the resolves at creation. The game then binds the volumetric-fog family (37946ec9 ...): the
    "other permutations" of am. 5.
  - With HDR off, it binds b94d5406, which our old tonemap / rain swaps match ("tonemap bind-time swap active", "rain
    combine bind-time swap active").
  - `combine_extras_live()` (the water caustics' extras) then bound our combine copy. The add-on did not know that pass, so
    its light, bounce and fog never reached the picture.
  - The game's exposure sat at 0.0045-0.005, ~6 stops above a clear day's 8e-5.
- **Fix:** `HookPSSetShader`'s tone and rain branches are skipped in companion mode. The combine is the add-on's; the eye
  handler of am. 5 still meters it.
  - `scene_capture_armed` counts companion mode, for the hold below.
- **Cloudy sky brighter than clear:** the game meters the land. When our clouds shade it, its exposure rises and lifts the
  sky and the clouds too.
  - `eye_weather_hold` (mgsvcs_eye.h, `[clouds] weather_exposure = 1`): by day (atmo day weight), while our clouds draw, the
    rise of the game's exposure since clear weather is taken back.
    - "Since clear weather" = log2 against a 5 s average taken in clear weather with the sun up.
    - At most the dimming the cover can cause: -log2(1 - 0.8 x 0.95 x cover).
  - Applied as the eye factor (t24 / the HDR form's scene-light scale), on top of any eye mode.
  - Indoors in bad weather a room loses at most that limit.
  - The eye's 10 s line now shows the hold, whether the clear level is known, and the time of day.
- **HDR filters:** the am. 6 session registered the film copy and sent its HDR form, but the human saw no filter; the cause
  is not found yet.
  - The add-on now logs once which grade the HDR draw used: NBGO's form, a copy with no form, or the game's grade.
  - Its log also said "Windows HDR is off for this display, so the game shows SDR": the HDR pipeline runs, output SDR.
- Built and deployed 2026-10-28, untested.
- **Menu: options that do nothing look disabled.**
  - Human: "improve the menu so options look disabled (for example when ray tracing shadows are enabled, the gtbao and
    screen space stuff should be disabled right)".
  - New `off` hook on `UiRow` and `UiSlider`: NULL, or the reason. While set, the row or slider is greyed and locked, and
    the reason shows in the help box. Its choice is kept for when it applies again. Presets still set it.
  - The rules are the add-on's own (its overlay help, upscaler_menu.cpp), wired in `nl_wire_off` on its pages:
    - ray-traced sun shadows -> Contact Shadows (soft shadows are the same row);
    - ray-traced GI -> Ambient Occlusion (GTVBAO) and the AO / screen-space bounce sliders (SSILVB is the same row);
    - sun size needs soft / ray-traced sun shadows or ray-traced GI;
    - flashlight brightness needs ray-traced lamp shadows;
    - haze needs PHYSICAL fog; the cloud sliders need the clouds;
    - sharpening needs upscaling; custom scale needs CUSTOM; paper white needs HDR;
    - Exposure needs eye adaptation OFF / HUMAN; adaptation strength and night darkness need NATURAL;
    - the film sliders need 80s MOVIE (halation and grain also need their own row on);
    - the bokeh sliders need their rows on.
  - Ray-traced sun shadows do not turn off GTVBAO or the screen-space bounce; ray-traced GI does.

### Amendment 8 (2026-10-28): the companion menu, reorganised

Human: "improve the menu organization as well, to something more simple, appealing and easier to understand", then on my
proposal: "Replace 'CAMERA' with 'IMAGE' and its good. Also for the top header, instead of repeating the name of the
section, have the NBGO text instead".
- **Six pages** (`nl_install_pages`, mgsvcs_nblight.h), named for what they change:
  - HOME: Quality, Original game look, Photo mode;
  - LIGHT: shadows, bounce light and shade, exposure;
  - SKY & WEATHER: Sky & Fog, Clouds, Clouds Darken the Land;
  - WORLD: Water, River Flow, 3D Terrain, Footprints, Deep Prints, 3D Walls;
  - IMAGE: upscaling and frames, HDR, filters, cutscene lens;
  - MORE: hit marker, buddy dog, status text, developer tools, credits, reset.
  - `kUiPageCount` is no longer const (6 in companion mode). The old layout stays for the plugin without the add-on.
- **Rows are copies** of the add-on's and our own: same keys and switches.
  - Saved choices are applied through our original pages before companion_start, and keep saving under their keys.
  - Sub-rows are indented and listed only while their parent is on.
- **Merged rows:**
  - Water GAME / HIGH / ULTRA = the overhaul off / on at PERFORMANCE / on at QUALITY.
  - 3D Terrain OFF / PARALLAX / GEOMETRY = off / POM / tessellation.
  - Both set the original rows, which save as before. Their own keys (`nbgo_water`, `nbgo_terrain`) exist only for the
    page reset.
- **Clouds Darken the Land** is am. 7's `[clouds] weather_exposure` as a row (added to deploy.py's MENU_SAVED_KEYS).
- **HOME > Quality** (ORIGINAL / BALANCED / HIGH / ULTRA, else CUSTOM) sets the Light, Sky & Weather and World rows from a
  table (`kNlLevels`):
  - Balanced = our effects with no ray tracing;
  - High = ray-traced sun, lamps and GI at the lowest ray counts;
  - Ultra = more rays, shadow-map detail, water ULTRA, terrain GEOMETRY.
  - Image, 3D Walls (WIP) and the frame options are left alone. The per-page GAME / ENHANCED presets are gone in this layout.
- **Tune sub-rows** (`UiSlider::owner`, `UI_TUNE`): each feature's sliders sit under a Tune row beneath it, not in one
  Advanced fold per page. Sliders without an owner would still go to Advanced.
- **Look:**
  - The header is the NBGO chromatic title (the tab names the page).
  - The selected row is a lighter band with a white bar at its label (was a white block with black text).
  - The window is 620 px wide (was 540).
  - The help box shows the first sentence of the help, with the rest on TAB. A line about ray-tracing hardware appears on
    rows with a RAY TRACED choice.
- Built and deployed 2026-10-28, untested in game.
- Known gap: Reset everything clears the [ui] keys of the rows on these pages. The original water / terrain rows behind the
  merged ones are reset through them only by "Reset this page".

### Amendment 9 (2026-10-28): the add-on's last settings in the menu; the HDR filter, still open

- **Rows** (human: "add them"), the add-on's settings that had none:
  - IMAGE > DLSS Preset (DEFAULT / J / K / L / M, DLSS only, under Upscaler);
  - Texture detail (`mip_bias_offset`, Upscaling's Tune);
  - HDR peak brightness (`hdr_peak_nits`, HDR's Tune);
  - Free camera f-stop (`f_number`, HOME > Photo mode's Tune: the add-on's F2 camera).
  - A slider now goes on a page only where its row is (`nl_add_sliders`).
- **The HDR filter** (human: "Filter not working yet", then "the filters need to work with it on, so lets fix it"). What is
  known:
  - The plugin binds the film copy at the game's grade and sends its HDR form ("the filter's HDR form goes to the lighting
    add-on").
  - The add-on's `hdr::draw` drew that form at least once: logOnce "the grade draws NBGO's HDR form of the bound grade
    copy".
  - The shader is right: tests/emu/grade_hdr_emu.cpp (run_grade_hdr.bat) draws the grade's HDR and SDR forms with E3 on and
    off over the same scene. Mean change: 0.058 (HDR) vs 0.057 (SDR) at full strength, 0.023 vs 0.023 at LOW (the human's
    saved Intensity). Shadows and mid-tones are identical between the forms.
  - Nothing in the add-on after the grade regrades or replaces it:
    - the upscaler's output-size redirect does not apply at DLAA;
    - the HDR copy hook only decodes;
    - the output pass reads the graded image.
  - So the open question is whether the HDR form draws every frame. The session after this had the filter off (add-on
    count: the game's grade every frame), so it does not say.
- **Changes (robustness, diagnostics):**
  - The plugin re-sends each shader alias and HDR form every 3 s (in case the add-on dropped them).
  - The plugin logs the grade's binds every 10 s (the filter's copy / another copy of ours / the game's, filter and HDR state).
  - The add-on logs its HDR grade draws every 10 s (our HDR form / a copy of ours without one / the game's).
  - Deployed 2026-10-28; the next session with a filter and HDR on decides.
- Also seen in that session: the ray-traced reflections ran ("Ray-traced reflections at 1920x1080", the sun pass with
  them). The water sent no ray requests (probably none on screen).

### Amendment 10 (2026-10-28): the HDR grade takes our filter from the plugin, not from the bound shader

Human: "Filter still not work (but grain works!)".
- **The counts from that session** (80s MOVIE, HDR on, DLAA):
  - the plugin bound its filter copy at the game's grade ~36 times a second;
  - the add-on's HDR grade draws numbered ~112 a second, and every one had the game's grade shader bound ("our HDR form 0,
    the game's 1120 / 10 s").
  - So the add-on's draws do not see the bind our hook made (why is not found: one Tonemap instance on both sides, no
    redraw of the grade in the upscaler).
  - The grain works because it is our own pass after the grade.
- **Fix, independent of the bound shader:**
  - At every grade bind the plugin sends `NbgoHdrGradeOverride` (mgsvcs_nblight.h `nl_send_grade_override`) with:
    - the bound copy's HDR form;
    - the filter's inputs (t20 the print LUT, t21 its tables, t22 the meter state, t23 the halation, t24 the eye curve while
      the eye factor runs);
    - b12 the film parameters.
  - While a send is less than 0.5 s old, `hdr::draw` draws every grade with that shader and binds those inputs itself
    around the draw (saved and put back).
  - Without sends (filter and eye off), HDR's own grade is back within half a second.
  - The add-on logs once "the grade draws NBGO's filter (sent by the plugin, with its own inputs)".
- Built, deployed 2026-10-28, untested.

### Amendment 11 (2026-10-28): View Distance, their removed draw distance, restored in our build

Human: "the mod had a option to chanve distance view and stuff like that, can you add it to our menu as well".
- **Theirs:** Draw distance (Vanilla / Extended / Far) existed in their 1.5.0 to 1.7.0. Their commit c5999de removed it
  for 1.8.0, which our build is cut from, without a stated reason. Their DEVELOPMENT.md "Draw distance" keeps the research.
  - Extended: full detail in 7 x 7 blocks (about 450 m, the game's 320 m), the coarser copies to about 900 m and 1.8 km.
    It also sets the level of detail's resolution to 8192 and the model / vegetation cull lengths to 1024 / 2048.
  - Far: the coarser copies 9 x 9 (about 1.2 km and 2.3 km).
  - The windows apply when a location loads (Continue from the title screen); the detail at once.
  - Known: 9 x 9 full detail crashes while loading (they stop at 7). Not tested by them in Central Africa, at Mother Base
    (its own controller class) or for frame time.
- **Restored:** `git apply -R` of c5999de's source part on our branch.
  - draw_distance.cpp / .hpp, its hooks (MinHook, exe bytes checked), the frame-start call, the `draw_distance` key and
    their overlay item. The CMake line is by hand.
  - NBGO: `configureDrawDistance` also needs the visual enhancements on, so End gives the game's distance back (the windows at
    the next location load), and `setEnhancements` re-applies it.
- **Menu:** WORLD > VIEW DISTANCE: GAME / EXTENDED / FAR (`draw_distance=vanilla|extended|far` in NBGO-Lighting.ini through
  `NlSettings`). GAME by default; not in the HOME quality levels (its cost is CPU and memory, not GPU).
- The plugin's own vendored copy (ADR-0069 am. 16, `[phantom_fx] draw_distance`) stays off in companion mode
  (`companion_start` zeroes it), so only one hook exists.
- Built; not deployed while the game ran (2026-10-28 19:1x).
- 2026-10-29, human: "View distance is working at least."

### Amendment 12 (2026-10-29): NBGO Lighting moved onto their 1.9.0

Human: "check that github again to see if therse more updats", then "Yes, port it".
- **Theirs (tag v1.9.0, 0d8099b, 100 commits after 1.8.0):** mostly shadows.
  - Cheap lamp contact shadows; Lamp soft shadows (PCSS), off by default; four contact-shadow sliders and a distance fade.
  - Grass, bushes and leaves cast contact shadows.
  - Sun no longer through indoor walls with RT shadows; hair and tarp RT shadows; faded-out models left out of the RT scene.
  - The game's 8x8 dither taken out of 42 pixel shaders as they are made (`game_dither.cpp`): the grid in dark areas and fog.
  - HDR sun disc; motion blur with the upscaler on, with an on / off switch and a strength.
  - A restructure: `src/features/<feature>/` (settings described once: ini, ranges, menu), `src/passes/`, `src/core.*`
    (settings, F1), `src/modules.cpp` (one row per module), `game_shaders` (one table of the game's shaders, looked up once
    a draw). The ini keys are unchanged.
- **Port:** a merge of our branch (dry run: 21 conflicting files, 6 of ours deleted upstream), on branch `nbgo` (the 1.8.0
  one kept as `nbgo-1.8`, f2d8a0d). Add-on commits d9ffb0a (merge) and 198cb1e (build fixes); `src/addon/nbgo-lighting.patch`
  regenerated against v1.9.0 (reverse-apply check passes).
  - Our shader copies: `nbgo_alias::game` now sits in `game_shaders` (the pixel and the vertex lookup), which covers every
    feature at once; in 1.8.0 it was in six places. The HDR grade override and twins kept in `hdr.cpp`.
  - View Distance: `features/draw_distance/` as one of their features (settings + a module). `Configuration` gained
    `enhancements`, so End still gives the game's distance back.
  - Ray-traced reflections: a toggle of the ray-traced shadows' feature (`ray_traced_reflections`), read by `ray_tracing` and
    `sun_light_pass`.
  - Clouds: the game's cloud layers are recognised in `nbgo_clouds::shaderCreated` (called beside `game_shaders`, with the
    game's own code) and hidden through `hidesGameLayer` at the sky's draw.
  - Sun pass: cloud shadow, the moon fix (sun lift by day only) and the reflections applied unchanged to
    `sun_light_pass_shaders.hpp` / `sun_light_pass.cpp` (the shader matched 1.8.0 at every anchor).
  - Control link on `core` (apply, write, End). The alias table moved to `nbgo_alias.cpp`, so their tests link.
  - Their 7 test programs pass; the add-on and the plugin build clean.
- **Menu (plugin, `mgsvcs_nblight.h`):** their new settings, so none are stuck at defaults.
  - LIGHT: Lamp Soft Shadows (under Lamp Shadows, hidden with RAY TRACED lamps, OFF by default).
  - Contact Shadows' tune: contrast, reach, thickness and fade.
  - IMAGE > MOTION BLUR: on / off (on = the game's own, their default) and its strength.
- **Unverified (deployed 2026-10-29 ~10:1x, not run):**
  - The log should show "Took the dither out of shader ..." lines.
  - Our eye adaptation should still find the VolFog combine. `DR_VolFog_TppTonemap_MD` is one of the dithered shaders; our
    device hook sees the game's code before ReShade's, so its hash should still match.
  - Also to check: the HDR grade lines, the clouds hiding the game's layers, reflections, View Distance.

### Amendment 13 (2026-10-29): the add-on's own photo mode archived; photo lens checks in the autotest

Human: "With this new light build, both dof and focal lenght stopped working on photo mode. You can remove the reshade f2
photo mode".
- **Archived, not deleted:** the add-on's photo mode (F2 / F3 / F4, its camera-selector and raw-input hooks, its pause and
  the Camera page) is behind a new CMake option `NBGO_PHOTO_MODE` (OFF). Its detour sat on the game's camera selector
  (exe+437B60), the function that holds our DOF sites (exe+437CED, exe+437D38). It only changes anything while its own
  photo mode flies, so it is not proven to be the cause; with it gone our plugin's photo mode (ADR-0045) is alone on the lens.
- **Cause not found from the code:** our sites still hook, the lens factor is still measured (1.778), and Fox's ImageBlend
  still draws (~76 a second). Between 1.8.0 and 1.9.0 the add-on's game hooks differ only in the motion blur's setting.
- **Measured instead:** each lens and camera stub counts its runs (`g_phHits`, pushfq / lock inc / popfq). In photo mode a
  status line every 5 s: site runs per frame, struct pointer changes between frames (two cameras through one site?), the
  view's mm against the wanted mm, Fox's zoom value ours against the struct's, the DOF struct against ours.
- **Autotest variants** `lens0, lens24, lens85, lens200, dof, blur` (dof = 85 mm, focus 3 m, f/1.4; blur = that through our
  lens blur). `autotest_report.py` prints "FOLLOWS" / "DOES NOT FOLLOW" for the zoom and "BLURS" / "NO VISIBLE DOF" for the DOF
  (sharpness = mean |Laplacian| against lens85).
- **Unverified (built 2026-10-29):** the next run's lens lines decide the fix.

### Amendment 14 (2026-10-30): cloud shape light (the clouds' soft light by the depth inside them)

Human, 2026-10-29: "make the NBGO volumetric clouds look better, without touching anything that already works"; from the
ranked research (`analysis/clouds_research_2026-10-29.md`, item 1) the human picked "Shape lighting first".
- **Why the clouds read flat (measured in the model):** away from the sun almost all of a cloud's light is the diffuse part,
  the scattering octaves and the deck floor above single scattering. At the sun 45 deg up the floor is ~0.23 against single
  scattering 0.04 and octaves 0.04. That part was the same at a cloud's outline as in its core, so a sunlit face and a
  shaded fold differed by under 2:1.
- **Decision (Nubis Evolved, Schneider 2022: multiple scattering x a remap of the dimensional profile, ambient x
  pow(1 - profile, 0.5)):**
  - `CloudDensityP` hands out `prof`, the coarse shape before the detail erosion. It is the v3 cells' distance field, or
    else the thresholded shape noise, times the vertical profile.
  - The diffuse part of the sun phase is weighted `lerp(edge, core, smoothstep(0.25, 0.85, prof))`. Single scattering is
    untouched (silver linings stay).
  - The sky light is weighted `sqrt(1 - 0.75 d)`.
  - Decks are excluded (x `1 - CloudDeckW()`): a deck's light has crossed the whole deck, and the floor was fitted to it.
  - The range 0.25-0.85 is what the camera sees, measured with the debug view: the opacity-weighted prof runs p10 0.30,
    p50 0.50, p90 0.81 on cumulus and 0.36 / 0.52 / 0.71 on storms.
- **Off = before, proven:**
  - The code is only under `CLOUD_SHAPE_LIGHT` (the preview and `CLOUD_NBGO`). The plugin's own cloud passes 0-3 and its
    cloud shadow compile to byte-identical DXBC (fxc).
  - With strength 0 the preview's 58 images (two regions) are byte-identical to before.
- **Offline (tests/cloud_preview.cpp, new args 10-13 and a statistics line), edge 0.5 / core 1.5:**
  - Fair-weather and storm clouds are 3-10 % darker on average, with local contrast +12..+44 %.
  - Decks are unchanged (7 shots identical), and the sunset silver lining is kept.
  - March time is unchanged: three runs each of the two shots whose first timing jumped are within 1 %.
  - Edge 0.35 / core 1.0 had been 13-26 % darker.
- **Plumbing:**
  - `cClouds` has a 16th row, `g_cShapeL` (strength, edge, core, debug); the plugin's buffer is 16 rows.
  - `NbgoSetCloudParams` sends 64 floats. The add-on takes 16 rows, and 15 from an older plugin (shape light off).
  - `[clouds] shape_light` = 0, `shape_light_edge` = 0.5, `shape_light_core` = 1.5, `shape_light_debug` = 0.
  - Developer tools > CLOUD SHAPE LIGHT (NOW TESTING), live.
  - NBGO pass 1 compiles in 1.6-1.8 s (before 1.7 s).
- **Not changed:** pass 0's sky light under the clouds (the haze, C1), the cloud shadow map, powder.
- **Deployed 2026-10-30 09:19, off. UNVERIFIED in game:** the human A/Bs the switch. The add-on edits (`nbgo_clouds.cpp`
  Rows 16, the regenerated `nbgo_cloud_shaders.hpp`) are uncommitted in `third_party/phantom_fx_addon`, so
  `nbgo-lighting.patch` is not regenerated yet.
- **Adopted 2026-10-30:**
  - The human A/B'd it in game (session 11:50-11:55, Africa, clear: the log shows the clouds compiled and running, no
    errors) and answered "Keep it on".
  - Now ON by default: `[clouds] shape_light = 1`, code default 1.0, edge 0.5 / core 1.5.
  - The developer tools section stays for tuning.
  - Deployed 11:59.

### Amendment 15 (2026-10-30): the cloud droplet phase (silver lining)

The human chose "Build #2", item 2 of `analysis/clouds_research_2026-10-29.md`.
- **Decision:**
  - The sun's single scattering (`ph0` in `CloudMarch`) takes the approximate Mie phase of Jendersie and d'Eon 2023:
    `(1 - wD) HG(gHG) + wD Draine(gD, alpha)`. The parameters come from the droplet diameter d (paper eq. 4-7, fitted for
    5-50 um; at 20 um gHG 0.995, gD 0.594, alpha 27.1, wD 0.498). It is written from the paper; their `draine.hlsl` is MIT.
  - The scattering octaves keep the dual HG: light scattered many times is smoother, and Nubis also splits a primary
    and a secondary phase.
  - It blends in with strength `g_cMie.x` (0 = the dual HG as before).
- **Correction:** the paper says the fit does NOT give fogbows or glories. The research note claimed it did and is fixed.
- **Against the dual HG (0.8 / -0.3, 0.25):**
  - 7-10x brighter 2 deg from the sun, 1-2x at 5 deg, 0.5-0.9x at 10 deg, the same at 45 deg.
  - 0.05-0.1x at 90 deg (real droplets scatter little sideways) and 0.2x straight back.
- **The peak:** the fit's gHG 0.995 is ~0.3 deg wide, the sun's own radius and a few pixels of the half-size image, so it is
  capped at `g_cMie.z`. CloudHG's clamp also ends exactness at g 0.99.
- **Offline (`cloud_preview`, shape light on as in game; new shots `clear_towards_sun` / `storm_towards_sun`; a ring line
  near the sun):**
  - Off: the 66 images (two regions) are byte-identical to the code with the phase compiled out. The plugin's own passes
    0-3 and its cloud shadow are byte-identical DXBC to HEAD.
  - On, 20 um, cap 0.95: thin cloud 0-3 deg from the sun 2.4-3.9x brighter, 3-10 deg +16-47 % (the silver lining),
    10-30 deg the same.
  - Away-from-sun shots change -1..0 % (the deck floor dominates there), and decks are unchanged.
  - Cap 0.98 / 0.99 concentrates the glow (0-3 deg 7-9x, 3-10 deg about the same); 10 vs 20 um barely differs.
  - 0.95 is picked: the broader silver lining in the images, and a peak several pixels wide. No NaN; march +1.5 % in
    single-frame timings (noise level).
  - NBGO pass 1 compiles in 1.8-1.9 s.
- **Plumbing:** `cClouds` row 17 `g_cMie` (strength, diameter, cap); the plugin sends 68 floats; the add-on's Rows are 17
  and it takes 15-17 (missing rows = 0 = off). `[clouds] mie_phase` = 0, `mie_droplet` = 20, `mie_peak` = 0.95. Developer
  tools > CLOUD SILVER LINING (NOW TESTING), live.
- **Not changed:** pass 0 (the sky light under the clouds), the mid-level sheet's and cirrus' own phases (cirrus are ice:
  no droplet phase).
- **Deployed 2026-10-30 12:37, off. UNVERIFIED in game:** A/B looking toward the sun with broken cloud around it. The add-on
  edits are uncommitted as in am. 14.

### Amendment 16 (2026-10-30): the mid-level sheet v2 (no patches in clear skies, light by the sun's height)

The human, on screenshot `20261030134537` (06:37, clear, photo mode): "do you see those white things? does it make sense to
have that formation as well as the big blob clouds?". Then: "Yes, do both" (remove them from clear weather and fix their
light).
- **What they were:** formation v2's mid-level sheet ("altocumulus", one flat layer, 6 km in clear weather). Its table
  amount is 0.05 for clear and sandstorm, so only the patch field's peaks showed, cut by its Worley cells into flat white
  blobs with round holes. The long streaks are the cirrus (9 km), kept.
- **Faults:**
  - It is flat, with no shading, so it reads as a sticker beside the shaded cumulus.
  - Its light had a fixed diffuse term (0.06 x sun) that did not fall with the sun's height, plus 0.8 x the open sky.
    At dawn it stayed bright white over dim orange cumulus, whose floor falls as mu / pi.
  - At 5 % it matched no common formation.
- **Decision (`[clouds] sheet_v2`, off by default, `g_cMie.w`, `CLOUD_SHEET_V2` under the same gate as am. 14/15):**
  1. **Clear-sky weathers carry no sheet.** `clouds_weather` treats the sheet amount of rows 0 (clear) and 3 (sandstorm)
     as 0, so it fades with the weather blend. The table itself is untouched (the developer tools' sliders still edit it).
  2. **The sheet's diffuse term follows the sun's height:** `0.06 x saturate(sun.y / 0.5)`. It is the same as before with
     the sun 30 deg or more up, and falls to 0 at the horizon. Its single scattering and sky term are unchanged.
- **Offline (`cloud_preview`, shape light on; argv[17]; new shot `clear_dawn_up`, the screenshot's view):**
  - Off: the 70 images (two regions) are byte-identical to the code with it compiled out. The plugin's own passes 0-3 and
    its cloud shadow are byte-identical DXBC to HEAD.
  - On: the clear-weather patches are gone; the cirrus and cumulus are unchanged.
  - The sheet behind the decks is dimmer and greyer below 30 deg sun (storm 16 deg; cloudy sunset, mostly hidden by its
    deck). Shots with the sun 30 deg or higher are pixel-identical (cloudy afternoon, rain, high above the valley).
  - NBGO pass 1 compiles in 2.0-2.1 s.
- **Not done:** the sheet is still a flat layer. A real altocumulus (small shaded 3D cloudlets) would be its own, larger job.
- **Deployed 2026-10-30 14:24, off** (by the FPS session's deploy from the shared tree; checked: plugin, add-on, shaders
  and `sheet_v2 = 0` in the game match this build). **UNVERIFIED in game.**

### Amendment 17 (2026-10-30): a cloud amount slider in photo mode

Human: "could you add to photo mode, a slider to drag so I can select the amount of clouds I want in the screen and its
impact on weather?"
- **Decision:** photo mode's TIME AND WEATHER gets **Clouds** (0-100 %) under Weather, plus **Clouds follow the weather**.
  - Dragging the slider sets `g_cloudsCoverTest`, the existing `[clouds] cover_override`: that cover everywhere, at once,
    with cirrus and the sheet following the weather as at amount 1, and 0 = no clouds at all.
  - The box puts the cover back on weather x map. Unticking it starts from the cover shown now, so there is no jump.
  - Photo mode saves the value on entry and restores it on exit (a developer override survives), with a log line.
- **The weather's impact:** nothing new is needed.
  - Under NBGO Lighting our clouds own the weather (ADR-0070 am. 4). Their shadow map shades the sun on the ground, in
    the fog and in the add-on's sun pass, and the flat overcast deck is off.
  - By day the picture keeps the clear weather's exposure (am. 7), so the land darkens under more cloud.
  - A cover of 0.7 or more turns the layer into a deck (`CloudDeckW`).
  - The Weather list still decides the kind of cloud (cumulus, storm, rain deck, its wetness) and the game's rain, wet
    ground and fog.
- **Deployed 2026-10-30 14:52 (plugin only). UNVERIFIED in game.** That game session had stopped drawing ~17 min before it was
  closed (the last log line before the gap: the FPS session's "fps probe W: done"), and its process stayed after the window
  closed until it was ended by hand (reported to the FPS session).

### Amendment 18 (2026-10-30): the clouds make the weather's light (W1 sky light, W2 sky level, W3 test)

Human, after the slider: "the weather doesnt change to cloudy as I increase the clouds in the sky"; "if I change to cloudy on
photograph mode, I notice the sky brightness increases. the sky brightness should be the same across the weathers, what should
impact the lighting on the ground is the amount of clouds"; "is the lighting coming from the sun/moon? ... light casting through
that cloud hole?". Then "Build all three".
- **Found (code + log, 2026-10-30):**
  - Our clouds only take the direct sun: am. 4's shadow map acts in the sun pass, the fog and the RT GI's hits, toward the
    sun pass's light (the moon at night). So a hole on the line to the sun lights the ground through it. Not seen in game yet.
  - The light in every shade is the game's own and ignores our clouds: its baked SH probes and sky light, made per weather
    (FINDINGS "Ambient source"), upscaled by `BilateralUpscale2x2` (blending off) into both light buffers before the lamps and
    the sun. With the human's add-on settings (GI 0, screen-space bounce 0) nothing replaces it.
  - The am. 7 hold measures the game exposure's rise against the last clear moment (any time of day). In photo mode the
    time jumps, and after the switch to cloudy at 08:50 the hold went 0.31 -> 0.66 -> 1.00 -> 0.88.
  - The sky's level in the add-on is `SkyMaterial[3].w x m_exposure.z`, both per weather. Which of the two lifts the cloudy
    sky is not measured yet (W3 does).
- **W1 `[clouds] sky_light_v2` (strength, off):**
  - The add-on runs the clouds' ambient pass (pass 0) a second time with the cover the game's weather makes (row 17's y:
    `g_cloudCoverNow`, the weather x map, before the menu's amount and the slider).
  - Both results are read back without waiting: a ring of 3 staging buffers, mapped at present on the immediate context
    inside `atmosphere::logSkyParameters` (lock order atmosphere -> clouds, as `shadows`).
  - The sky light's share per channel is `[4].x + [3].c / colour_c`, where `colour` = `[0]` / its luminance.
  - Scale = ours / the weather's, clamped 0.1-2, followed with 0.5 s, x strength.
  - `nbgo_clouds::drawAmbient` redraws the game's `IndirectUpscale` draw with `SrcBlend = BLEND_FACTOR`, `DestBlend = ZERO`.
    It only acts if the game's blend for it is off (logged once otherwise), and it comes after `indirect_light_pass` (its
    SSILVB owns the draw when on). So the slider beyond the weather dims and greys the shade, and following the weather =
    scale 1 exactly.
  - Not with the add-on's RT GI or SSILVB on: their sky light is the game's.
- **W2 `[clouds] exposure_v2` (off):** `eye_weather_lock` in place of `eye_weather_hold`.
  - G = the game's sky sun x exposure (the add-on's sky parameter texel 5.y, now read back every 250 ms in every build;
    export `NbgoWeatherLight`) x the eye factor.
  - Clear weather, by day, cover < 0.3: G is learned per half hour of the game's clock (2 s average). It learns with W2 off
    too, so a clear moment teaches it.
  - Otherwise by day, weighted by max(non-clear share, (cover - 0.3) / 0.4): the factor is moved so G = the clear G
    interpolated over learned half hours within 3 h, at most -3 / +2 EV.
  - At night, or with the sky's level capped (>= 999), nothing changes.
- **W3 (autotest):** variants `wxc0`, `wxc100` (clear, clouds 0 / 100 %), `wxcl`, `wxcl0` (cloudy, its own clouds / none),
  with suffixes `_w1` / `_w2` / `_w12`.
  - The weather is set as photo mode's list does; the weather, the cover override and both switches are restored.
  - Each variant settles 4 s more and writes a report line: ambient scale, sky sun x exposure, game exposure, eye factor,
    lock, hold, cover, weather, time.
  - `autotest_report.py` "weather light" section: sky = top fifth, ground = bottom two fifths (display-linear), each against
    wxc0. Gates: "SKY SAME" within 10 % (wxcl_w12 / wxc100_w12); "OVERCAST" for ground <= 0.5x (wxc100_w1).
  - The human's INI `[autotest] variants` now has `wxc0,wxc100,wxcl,wxc100_w1,wxcl_w2,wxc100_w12,wxcl_w12` after the pending
    `refl0-refl3`.
- **Plumbing:** `cClouds` 18 rows. Row 17 is the add-on's alone (no shader reads it). The add-on takes 15-18.
- **Deployed 2026-10-30 15:32, both off** (without the Water session's undeployed ocean shaders: the game's copies were kept).
  The add-on built with `/W4 /WX`. **UNVERIFIED in game:** one PageDown run by day decides W2's cause and both gates.
- **2026-10-31, the first run never started.** The human pressed PageDown twice and used the menu's "Run the test now"; the log
  says "hotkey ignored: [autotest] variants is empty" each time.
  - Cause: `at_parse_variants` keeps only names on its list, and the `refl*` (ADR-0071 am. 3), lens and `wxc*` names were
    never added, so they were dropped silently. The reflection run of 10-31 never started either.
  - Fixed (the names added). Built 14:58, deploy pending: the game was running, and other sessions' files had changed since
    the 12:58 deploy.
  - The human's manual A/B the same morning (log): W1's scale at 100 % cover on Clear 07:20 was 1.59 / 0.92 / 0.49 (the same
    luminance, warmer) and at 0 % 0.67 / 0.83 / 0.95. W2's lock was 0.45 at 100 % cover (it took back the eye's ~2.2x lift).
    W2 had learned 8 half hours.
- **First W3 run, 2026-10-31 (`mgsvcs_autotest/20261031_173137`, Mother Base deck, 08:08, HDR10).** Measured on frames
  2-5; frames 0-1 of every variant were darker, which the report counts as 24 % flicker.
  - **Our clouds do not block the sun.** At Clear with 100 % clouds the sky is a grey deck, but the deck floor keeps hard
    sun shadows and its level (bottom 12 %: x0.95). Only the sea changes (x0.68: it mirrors the grey deck). C2's ground
    shadow, built 10-28 and logged as bound ("the sun pass draws with our clouds' shadow"), has no visible effect: the map or
    its lookup gives ~1. This is the human's "the weather doesnt change to cloudy".
  - **The sky's exposure chain is flat**, so W2 has nothing to correct:
    - The sky's sun x exposure goes 13.6 -> 14.45 (+6 %) and the eye factor 1.023 -> 0.975, so the gain moves +1 %.
    - W2's lock is 0.97-0.98, and the sky is the same with and without it.
  - **The brighter sky is the clouds themselves.** The top 20 % goes x1.12 at 100 % on Clear (blue -> neutral grey) and
    x1.20 on Cloudy. A sunlit deck is brighter than the blue sky it covers (physically plausible).
  - **W1 changes colour, not level.** Its scale at 100 % was 1.55 / 0.99 / 0.57 (luminance 1.08). The floor turns warmer
    (blue share 0.65 -> 0.55); its level is unchanged.
  - **Next: diagnose C2.** Log the cloud shadow map's values, the sun direction the kernel used and the placement, and add a
    debug view of the cloud shadow on the ground. W1 and W2 stay off until it works.

### Amendment 19 (2026-10-31): the cloud shadow (C2), measured in game

Human: "Fix the cloud shadow" (am. 18's first run: 100 % cloud, the deck still in full sun).
- **Read through (no fault found in the code):**
  - The kernel's sun is the sun pass's cPSLight c0 through its cPSScene c8-c10. In a light pass those are view to world
    (`game_constants.hpp`), the same as the sun shader's `mul(v, m_view)`.
  - The copies are full size (30 registers).
  - The sun pass binds the map (t13) and placement (t14) for its draw and multiplies its shadow (ray-traced, soft or
    contact) by the clouds' factor.
  - The human's add-on has soft and contact shadows on, so the add-on takes every sun pass (the early return that leaves one
    to the game needs all three off).
- **Measured instead.** Every 5 s the add-on copies the map and its placement to staging and logs "NBGO clouds
  (diagnostics, am. 19)" at present:
  - the map's min, mean and max and its share below 0.5;
  - the placement (origin, size, plane);
  - the kernel's sun (placement texel 1, now 2 x 1) and the clouds' transmittance over the camera;
  - the cover;
  - the sun passes in those 5 s: drawn by the add-on with our clouds' shadow, drawn without it, or left to the game.
- **What the log decides:**
  - map ~1 at full cover -> the kernel's inputs (sun, cover, plane);
  - map dark but passes "without" or "left to the game" -> the binding / ownership;
  - both fine -> the lookup in the sun shader (world position, uv).
- The shadow kernel compiles offline (1.3 s). The add-on is built and deployed 2026-10-31 17:48.
- **Taken out again 18:51 (A/B for a landing freeze).** The FPS session reported, at the human's request, three helicopter
  landings at 18:09, 18:35 and ~18:50 that never reached the field. Each map load began and rendering kept running. The
  last good landings were ~17:20, before this deploy.
  - Read through, these edits do nothing at load time: every map is DO_NOT_WAIT, `copyShared` follows the placement's new
    size, and the locks keep the order atmosphere -> clouds -> params.
  - The FPS session's thread dump looks like the older ACC / landing stall (`project-acc-deploy-stall`).
  - Still, the add-on was rebuilt without them (the 12:55 add-on's sources) and deployed. The edits are kept in the
    session's scratchpad (`am19_saved/`) and the edit script.
  - Next: one landing with it. If it freezes, the add-on is cleared and the diagnostics go back in. If it doesn't, they are
    the suspect and get rethought.
  - **Result:** the human's landing with the 18:51 add-on (no diagnostics) still froze ("Still froze"), so the add-on is
    cleared: it is the old ACC / landing stall. The diagnostics went back (saved copies restored) and were deployed 18:59.
    The FPS session was told.

### Amendment 20 (2026-10-31): two cloud systems at once (the game's layers drew), and the cloud shadow's lookup

The human (19:27, PageDown run `20261031_192735`, camera on the sky, Afghanistan): "Right now, Im seeing two different clouds
systems too - ours and vanilla".
- **Cause:**
  - The game's cloud layers (`tpp3dfw_constant_sky`, `tpp3dfw_generativeClouds`) draw indexed: 1632 indices (FINDINGS "Sky").
  - The add-on's skip (`hidesGameLayer`) sat in `atmosphere::draw`, which only plain draws (`onDraw`) reach. `onDrawIndexed`
    never checked it, so since C0 the game's soft painted / generated clouds drew behind ours in companion mode.
  - Seen in the run: `wxc0` (our clouds at 0 %) still showed a sky full of soft streaky clouds.
- **Fix:** `onDrawIndexed` returns early for `hidesGameLayer(shader)` (while our clouds draw), after `ray_tracing::note`.
- **Am. 19's log, same run:**
  - The cloud shadow map is right: at 100 % cover min = mean = max = 0, at 0 % all 1.
  - Every sun pass is the add-on's with the map bound: 170-530 per 5 s with our clouds, 0-4 without, 0-2 left to the game.
  - The kernel's sun was 26 deg up and the placement followed the camera.
  - So the 17:31 Mother Base frames, sunlit under 100 % cloud, come from the lookup in the sun shader, or from another sun
    light adding on top.
- **Debug view to tell which:**
  - `[clouds]` debug (not saved): `g_cloudsShadowDebug`, the cClouds row 17's z, Developer tools > CLOUD WEATHER LIGHT >
    "Debug: show only the sun through our clouds".
  - The add-on's sun pass then outputs `lightColor x nbgoCloud`: no other shadow, no specular (option `nbgoDebug`, in all 4
    variants; they compile offline).
  - Autotest suffix `_dbg` (`wxc100_dbg`).
- **Built 19:31-19:35.** The add-on was deployed 19:35 alone, with the game's 17:44 plugin kept: the FPS session's files were
  mid-edit. The debug switch needs the plugin.
- **Plugin deployed 19:36** by the FPS session from the shared tree; it carries the 19:31 edits (checked: the menu string is in
  the installed plugin, and the installed add-on = the 19:32 build). The human's `[autotest] variants` is now
  `wxc0,wxc100,wxc100_dbg,wxcl`.
- **Run 2026-11-01 (`mgsvcs_autotest/20261101_145726`, Afghanistan, 07:59). Measured on frames 2-5, display-linear, against
  wxc0:**
  - **The game's clouds are gone:** wxc0's sky is clean blue.
  - **Our clouds shade the ground:**
    - Clear at 100 %: the ground x0.46, the sun gone, no hard shadows, an even grey overcast; the sky x0.84, a grey deck.
    - The debug view agrees (ground x0.25 with only sun x cloud factor).
    - Cloudy, 68 % broken: the sun through a gap, the ground x0.98, the sky x1.38 (sunlit cumulus).
  - So C2 works here. The 17:31 Mother Base frames (deck sunlit under 100 %, before the diagnostics) are still unexplained:
    MB-specific (sea region, plane 650 m), to check with the same variants there.
  - W1 / W2 are not needed for the overcast look; they stay off (archive candidates).
- **The human, 2026-11-01: "Cloudy still makes the sky brighter/less saturated".** Measured in the same run (bands of the top
  third):
  - Cloudy's blue gaps are the clear sky exactly: luminance 0.447 / 0.450 / 0.507 vs 0.443 / 0.477 / 0.517, blue / red 1.59 /
    1.65 / 1.47 vs 1.61 / 1.54 / 1.46.
  - What brightens and greys the sky is the cloud itself: 68 % of it covered by sunlit white cumulus (the whole band x1.38),
    brighter than the blue it hides. That is physical.
  - Two answers, the human's to choose:
    - (a) Cloudy's clouds greyer and deeper (the weather table: depth / wetness), as real cloudy days are: physical.
    - (b) Hold the sky's mean level: our clouds' light scaled so the sky's average (pass 0's [3] / [4]) stays the clear
      sky's, which makes the clouds greyer the more there are. A look choice, not physical.

### Amendment 21 (2026-11-06): the add-on on Phantom FX 2.0.0

Human: "Any new update there that we should add?", then "Yes, merge it".

- **Branches (add-on repository, nothing pushed):**
  - `nbgo` = 1.9.0 with everything as it stood, committed first (25b18ae): the fallback.
  - `nbgo-2.0` = the merge (8f1668d). Checked out now. `src/addon/nbgo-lighting.patch` is the diff against `v2.0.0`.
- **How our work moved:**
  - 2.0 replaced how ray passes are registered: the kernel list is generated from CMake, slots are named from the HLSL
    (`binding::`).
  - Our reflections and water rays are now `features/global_illumination/nbgo_reflections.hlsl`, kernels `Nbgo*` (2.0's path
    tracing has its own `TraceReflections`). They keep their place in `gi_renderer.cpp`, not a `trace::Trace` of their own.
  - Slots: clouds t28-t30, sky reflection map t11, water requests t31. `NbgoCloudSun` is in `gi_hit_light.hlsli`, on `SunReaching`.
  - Renamed where 2.0 uses the name: `ray_tracing::nbgoReflection`, `Textures::nbgoReflection`.
  - The albedo alpha now holds both: under 0.5 = 2.0's sea, 0.5 to 1 = our roughness (`NbgoRoughnessAt`).
  - `SunLightConstants` was renamed upstream: the sky colour is `padding8[0] x padding2[1]`, still c3 x c2.y.
- **What stays off by default (one layer at a time):**
  - Their caustics (their default is on) and sea: our water draws its own. The plugin also writes `water_caustics=0`, `sea=0`.
  - Their Lens background blur (their default is Lens): `depth_of_field_far_blur = mgsv`.
  - **Their pass over the game's river draws** (`forward_water_pass`): new `nbgo_forward_rivers`, default 0. It redraws the river for
    its light and swaps the river's shadow map, which could fight river v3 (not tested together).
  - Path tracing, Ray Reconstruction, opacity micromaps.
- **Taken as they are:** the ray-traced scene, GI, shadow and denoiser fixes, and Short rays (their default, on). "Light keeps bouncing"
  and the corner fix change the look of the GI (dim rooms about twice as dark, by their changelog).
- **Their settings change:** one soft-shadow and one screen-space switch for the sun and lamps. `soft_local_shadows` and
  `light_screen_space_shadows` are no longer read. So the plugin's Lamp Soft Shadows row is gone, and the Lamp Shadows row's
  Contact choice sets the one screen-space switch. Lamps now take soft shadows with `soft_shadows = 1`, which the human has on.
- **Files:** `nvngx_dlssd.dll` beside the add-on; `NBGO-Lighting\D3D12\D3D12Core.dll` (their `PhantomFX\D3D12` renamed), added to
  `tools/build_addon.bat`.
- **Downloads at the build (the human's OK):** `nvngx_dlssd.dll` + 3 headers (NVIDIA/DLSS), Agility SDK 1.620.1 (nuget.org). Also
  `nlohmann/json` `json.hpp` + licence, which were not in the list the human was shown; all pinned by SHA-256.
- **Menu and test:** developer tools > PHANTOM FX 2.0: Ultra, short rays, micromaps, Lens, their river pass. Autotest variants
  `ultra0`, `ultra1` (reported by `autotest_report.py` as usual).
- **Checked offline:** the add-on builds and links; their 14 test programs pass; the merged Direct3D 11 shaders compile with fxc (the sun
  pass's 6 variants, the kick's 2, the atmosphere's 9). The plugin builds.
- **Not checked:** nothing has run in the game. Whether the reflections, water rays and clouds in the rays still work, the cost, and how Ultra
  behaves with our river and sea. Their numbers are their machine's. Deployed 2026-11-06 17:26; the human's `[autotest] variants` =
  ultra0, ultra1, refl0, refl1, refl3 (it held the clouds session's wxc0, wxc100, wxc100_dbg, wxcl).
- If the run goes badly: `git switch nbgo` in the add-on, `tools\build_addon.bat`, deploy. The plugin's new keys are ignored by 1.9, but
  its lamp keys are no longer written, so re-check the Lamp rows then.

### Amendment 22 (2026-11-07): Local Air, the physical sky's air per map

Human: "should it be the same on all locations ... or does it change like real life based on location?", then "Do it, and add that
note on the menu, so users know how much we go into detail".

- **Why:** the physical sky had one air and one ground for every map: Hillaire's constants and a ground albedo of 0.3 (chosen upstream for
  Afghanistan's and Africa's sand, rock and dry grass, and wrong over Mother Base's sea). Only our clouds changed by map.
- **What changes, what does not:** the gas (Rayleigh's blue, ozone) is the same over the whole Earth and stays. The haze (aerosols: amount,
  scale height, absorption, phase g) and the ground's albedo change by map. The sun's path and the time of day stay the game's (shadows and
  the day cycle depend on it; whether Fox's sun path differs by map was not checked).
- **Values** (`mgsvcs_clouds.h` `kLocalAir`; literature starting points, set by eye, no measured sky to fit):

  | Map | Haze x | Air x | g | Haze depth | Absorption x (rgb) | Ground albedo (rgb) |
  |---|---|---|---|---|---|---|
  | unknown | 1 | 1 | 0.8 | 1.2 km | 1, 1, 1 | 0.30 (Hillaire's, the add-on's own) |
  | Afghanistan | 0.8 | 0.8 (real land ~1.8 km up: e^(-1.8/8)) | 0.78 | 1.5 km | 1, 1.15, 1.4 (dust) | 0.32, 0.28, 0.22 |
  | Central Africa | 2.2 | 1 | 0.72 | 2.0 km | 1.6, 2.0, 2.8 (smoke) | 0.20, 0.19, 0.13 |
  | Mother Base | 1.6 | 1 | 0.78 | 0.8 km | 0.25 (sea salt) | 0.05, 0.06, 0.07 |

  The map is the clouds' (`g_skyRegion`, the game's TppLocation); no weather yet (title, ACC) = Mother Base, as for the clouds.
- **Add-on** (branch `nbgo-2.0`, uncommitted): `atmosphere_shaders.hpp` takes the constants from `cbuffer NbgoLocalAir : register(b10)`
  (Off = exactly the old values); `atmosphere.cpp` binds it at b10 of the fill's passes (written every fill), and makes the
  transmittance and multiple scattering tables again when the air changes (a map loads, the switch flips); `setLocalAir` + export
  `NbgoSetLocalAir` (`nbgo_control.cpp`). fxc: the six passes that read it bind cb10; SkyDraw (inside the game's draw) does not.
- **Plugin:** `local_air_send()` once a frame beside `clouds_send_params`; our clouds' air in front of them (`g_cLight.w`) takes the
  same haze amount. Menu: Sky & Fog > **Local Air** under Volumetric Fog, with the per-map note in its help; greyed unless Volumetric Fog is
  PHYSICAL. `[phantom_fx] local_air`, default 0 (one layer at a time; not in HOME's Quality), kept by deploy.py.
- **Not done:** our clouds' own ground albedo (0.3 in `nbgo_cloud_shaders.hpp`) and their phase stay as they were. The haze does not follow
  the weather (dust storms, rain) beyond what the game's fog already adds through Physical haze.
- **Checked offline:** fxc for all of the atmosphere's shaders; add-on and plugin build. Deployed 2026-11-07. **Not checked:** nothing has run
  in the game; the look per map and whether the exposure shifts.

---

## ADR-0069 — Ray-traced lighting v4: one engine scene (Phantom FX's) under one sun / lamp / GI / reflection stack, with our stability gates

**Status:** accepted 2026-10-26 (human). Brings hardware RT back after ADR-0060. Human: "I want the best version available
possible, take the best from both versions and build it", after the comparison `analysis/phantom_fx_rt_compare.md`.
L0 done, L1a built (log only, off). RTGI v2 / v3, R2a and S1 stay archived (keep old work). They are not resumed.
**Date:** 2026-10-26
**Phase:** 5 (lighting).

### Context

- Our RT stage failed for one root cause (ADR-0056 context, ADR-0060): the ray scene was **what Fox drew for this view**
  (stream-out, rebuilt every frame). Off-screen casters were missing. Trees were filed as characters. Leaves had no textures (a
  random share). The scene changed with culling, LOD, FOV and draw order. RTGI v3 also overran its slots and cost 19-28 ms.
- Phantom FX (Nexus 2672, MIT, same exe) built the scene we planned as ADR-0056 W1, from Fox's own memory. That means every
  loaded model from its FMDL in memory (BLAS cached and compacted), the object brush's vegetation, terrain rings from Fox's
  heightmap, characters skinned from their palettes with the draw's bones, and **real textures** for alpha tests. Their GI
  review found our faults in their own first version and replaced it: fresh hit lighting each frame, a cache only at the end
  of the path, and NRD. They have **no** ray-traced reflections, **no** offline stability gates and **no** path-traced truth.
  We have all three.
- **L0 VERIFIED (2026-10-26, `tools/verify_pfx_addresses.py`, report `analysis/pfx_address_check.md`):** our Steam exe matches
  their build at all 25 addresses the scene and loop use. That covers 13 code prologues byte for byte (each a .pdata function
  start), 9 vtables in read-only data pointing into code, and 3 writable globals.

### Decision: one stack, each layer from whichever project did it better

| Layer | Taken from | What |
|---|---|---|
| L1 scene | **Phantom FX** | Engine scene reader: visibility managers + instance groups + model list + FMDL parse; BLAS per model cached / compacted; object brush; terrain rings; characters skinned in compute; base textures from Fox's texture manager; FMDL alpha / shadow bit rules; hidden-pass mask |
| L2 sun | **Phantom FX** rays + **our** V1 | 1 ray / pixel to the sun disc + FidelityFX shadow denoiser, *composed into our one sun-visibility function* (N1 maps near, T1 terrain, cloud shadow), so the sun pass, light shafts, water and GI hits read one answer. Their ray-start rules (scene triangle start, 16-ULP lift) |
| L3 lamps | **Phantom FX** | Fox's lights redrawn with Fox's shaders + one traced share per pixel (Heitz et al. 2018 ratio estimator), clipped to Fox's light volumes, no history, 128 lights by screen coverage |
| L4 GI | **Phantom FX** recipe, **our** gates | Per-pixel half-res rays, first hit lit fresh (sun + one lamp by WRS), hash-grid cache only at path end, NRD RELAX (diffuse SH), foliage world memory; replaces Fox's baked probe light. Scored against our path-traced truth (`tests/ref`) and gated by `tools/rt_stability.py` |
| L5 reflections | **Ours** (R1) on L1 | Ray-traced reflections (water, wet ground, metal, glass) on the textured scene; Phantom FX has none |
| Debug | **Both** | Their in-game shadow probe + "ray starts" view; our snapshots, offline harness and stability metrics |
| Interop | **Ours** (ADR-0042 1b, unchanged) | D3D12 device on the game's adapter, shared textures + shared fence, inline ray queries; no Present hook (IHHook-safe) |

### Build order and gates (one layer at a time, each off by default, developer tools > NOW TESTING)

- **L0** address check. **PASSED** (above).
- **L1a: scene census, log only.** Detours on Fox's two visibility tests (`0x22C6F0`, `0x22C8B0`; prologue checked; our
  14-byte jump at the 16-byte instruction boundary). Every 5 s a census is logged: managers, records in use, owners by kind
  (groups, single models, other), group placements, hidden models, model-list size (rigid vs skinned), distinct FMDL files
  (magic checked). `[rt_world] scene_log = 0` (restart to change). **Gate:** in Afghanistan, Africa and Mother Base: counts of
  the order Phantom FX logged (thousands of placements, hundreds of models, characters present), stable while standing still,
  no hang or crash across 3 loads. Nothing is drawn or changed.
- **L1b: geometry.** FMDL LOD0 parse into a geometry pool on our D3D12 device; BLAS per model (fast trace, compaction,
  per-frame budget); TLAS of the placements. **Gate:** coverage against our snapshot system's drawn triangles: the share of
  G-buffer triangles within 2 cm of a scene triangle. It must reach at least 95 % rigid on the standard snapshots and keep
  100 % of casters with the camera turned 180 degrees (the off-screen test ADR-0056 W1 set).
- **L1c-f:** characters (palettes + draw bones), object brush, terrain rings, textures + alpha. Each has its own coverage /
  probe gate.
- **L2-L5** in that order. Each gate = our stability harness first (draw-order shuffle, key shift, culling churn,
  camera move; pass ≤ 0.5 % pixels > 3 %), then the path-traced truth where one exists, then your in-game A/B. Cost is
  measured per preset on the 4060 Laptop (the measuring tool, not the target) and recorded in `bench_report.md`.

### Alternatives

- **Resume RTGI v3 / S1 on the old scene.** Rejected: the scene was the cause.
- **Run Phantom FX as it is.** Rejected: a ReShade add-on. Its frame chain clashes with ours (DLAA, our sun pass, water), and
  we would lose reflections, our water and our gates.
- **Port all of Phantom FX at once.** Rejected (one layer at a time, safe defaults). Each layer is ported, gated, then the next.

### Consequences

- New files only (`mgsvcs_rtw_*.h`); the archived RT code stays and still builds. The D3D12 device code of `mgsvcs_rt.h` is
  reused from L1b.
- Licences: Phantom FX MIT (attribution in our licence notes before any release). AMD FidelityFX denoiser MIT. **NRD's licence
  must be checked before L4 ships** (HYPOTHESIS: redistributable).
- Hooks are in-memory exe detours with prologue checks, like ADR-0041 / 0045 / 0046 (offline only, never FOB).
- Rollback: `[rt_world] scene_log = 0` (L1a); each later layer has its own switch, and all off = today's game.

### Amendment 1 (2026-10-26): port Phantom FX's core unchanged + one adapter, instead of rewriting it

Human: "won't copying the mod be easier?", then "Lets start. Our goal is to build the supreme version of the mod."
Rewriting their scene reader in our style was slower and would lose fixes they found in game. Their RT core does not touch
ReShade (only `frame_log.cpp` and `upscaler_addon.cpp` do: VERIFIED, grep of `reshade::`).

- **Vendored unchanged** by `tools/vendor_pfx.py` (pinned commits, `src/plugin/pfx/VENDORED.md`): 44 Phantom FX files
  @ e4af1ef (engine scene + brush, FMDL, D3D12 renderer, scene / textures / shadows / light, GI orchestrator, camera,
  helpers, 4 HLSL kernel files), AMD's shadow denoiser, NRD v4.18.0's `NRD.hlsli` (NVIDIA RTX SDKs licence, the same
  licence as our DLSS SDK) + its generated config, MinHook v1.3.4 (BSD-2). Licences in `src/plugin/pfx/licenses/`.
- **Shims** (`src/plugin/pfx_shim/`) for what their ReShade side gave: `performance` (no-op timing), `ui_redirect`
  (DrawCall only), `indirect_light` (the specular target), `local_lights` (no lamps until L3), `log` (into
  `mgsvcs_core.log`, prefix `rt4:`), `game_loop` (frame count read from `0x2C6C7BC`, no loop hooks), and a
  `gi_denoiser` stub that refuses to start the light until NRD's library is built (L4). The sun's shadows do not use it.
- **Bridge** `pfx_bridge.hpp/.cpp`: a plain-C++ API for our C++14 plugin. It also recognises Fox's passes by their DXBC
  checksums (their table: sky light, bilateral upscale = the kick, sun pass in / out of the map range, indoor sky
  specular, the resolves) at the draw, using the pixel shader **Fox** bound (`t_lastPs`), because we may bind a replacement.
- **Adapter** `mgsvcs_rt4.h`: our hooks call it (shader creation, VS bind, Map / Unmap, all five draw kinds,
  FinishCommandList, ExecuteCommandList before / after, the final blit). `present()` runs once a frame, after the list holding
  the final blit has executed (the blit is often recorded on a deferred context). Their shadow debug view is drawn over
  the image after the blit (`rt4_overlay.hlsl`).
- **Build:** `tools/build_pfx_kernels.py` (DXC, their flags: 24 / 24 kernels compile), `tools/build_pfx_core.bat`
  (C++20 static library `build/pfx/pfx_core.lib`), linked by `build_plugin.bat` (+ d3d12.lib, dxgi.lib). VERIFIED
  2026-10-26: their core, the shims and the plugin build with no warning under our `/WX`. Their D3D12 device is made on the
  D3D11 device's own adapter (`d3d12_helpers.hpp`), not the default one (the laptop's default is the integrated GPU).
- **Switches** (`[rt_world]`, restart): `rt4` (0), `rt4_sun_rays` (1), `rt4_debug` (1), `rt4_sun_size` (0.53). With `rt4 = 1`
  the L1a census is not installed (both hook the same visibility tests). The INI parser's else-if chain reached MSVC's
  nesting limit (C1061), so `[rt_world]` is parsed as its own section block.
- **Steps now:** L1a census test (yours, running), then **L1b + L2a**: `rt4 = 1`, nothing lit, the debug view + `rt4:`
  status lines (engine scene counts, textures, BLAS, notes per Fox pass, problem). Gate: the debug view colours blockers
  where the game's shadows are, steady with the camera still, the scene status counts placements, characters and terrain,
  no hang over 3 loads. Then **L2b**: their shadow into our sun pass (V1).
- **Known risks (HYPOTHESIS until the test):** their camera / sky notes read the bound PS (`PSGetShader`) where we may have
  swapped Fox's for ours (the camera-velocity and sky-probe passes); list release is not hooked, so notes of a list
  never executed stay in memory (small); IHHook and our MinHook copy are separate and patch different functions.

### Amendment 2 (2026-10-26): first in-game run of rt4: the engine scene works inside our mod

Human ran `rt4 = 1` (the L1a census did not run: `rt4` was on too, and it takes the census's place; its status line covers
the census). **VERIFIED (`mgsvcs_core.log`, session from line 663354; no crash dump, no hang):**
- Hooks: the visibility tests and the object brush's constructors / destructors hooked; attached to the game's device;
  D3D12 started on the game's GPU; their shadow debug overlay compiled and drawn (`overlays` = frames, e.g. 300 / 300).
- Fox's passes noted once a frame each: sky light, upscale (the kick), sun in the map range, resolve (sky specular 0:
  no indoor sun-less scene visited). The bridge's recognition by Fox's bound PS works through our replacements.
- The scene in the field (Afghanistan, last line): **69,816 instances, 3,909k triangles** (69,704 of 201 models), the
  object brush **67,489 placements in 25 blocks** (vegetation), **108 characters posed** (116k vertices), **terrain rings
  4 / 4**, 1,336 model files parsed (0 failed), 248 game textures held (BC1 / BC3 copies), geometry pool 7 %, structures
  10 % (142 compacted to 46 %). Mother Base / ACC: 6,417 instances, 106 characters.
- The centre probe reports blockers and ray starts (on the scene's own triangle where it is found; from the depth point
  inside the ACC helicopter: the scene's surface not found there, a known case of theirs).
- **Cost (their D3D12 timestamps, 1920 x 1080, RTX 4060 Laptop):** scene 1.2-4.4 ms, sun rays + denoiser 2.5-6.6 ms a
  frame. The light (L4) is off. To be reduced in the performance pass (per preset), not now (visuals first).
- **Not yet judged:** whether the debug view's blockers match the game's shadows (human verdict / screenshot pending).
- Next: **L2b**: their sun shadow (`sun_shadow()`, R16, render size) into our sun pass, behind `[rt_world] rt4_sun_apply`,
  with the debug view kept as the check.

### Amendment 3 (2026-10-26): L2b built: the ray-traced shadow lights the game (off by default)

Human: "the tinted areas matched where the game's shadows are and stayed steady. Go ahead with L2b."
- `sun_light_ps.hlsl` (both variants, near and Fox's distant pass) gets **b7 / t20**: their denoised shadow at the render
  size. `rt4_sun_apply = 1`: the rays **are** the sun's shadow, in place of the game's maps, R2a / S1, the screen-space far
  mask (X1) and T1 terrain shadows. They hold all of those casters, so nothing is counted twice. `= 2`: the darker of the
  game's maps and the rays. Clouds (ours or Fox's) and the weather fade still apply after, and the specular share follows.
  Unbound or no shadow traced yet at the sun pass's size: zeros, today's shadows.
- `mgsvcs_rt4.h` `rt4_sun_bind` / `rt4_sun_unbind` round our sun draws (`sun_bind` and its two unbinds). The sun pass's list
  already waits for the ray frame (their `noteSun`). The status line counts sun draws lit by the rays vs without.
- Offline: both sun variants compile under `/WX` (1.6 s / 0.7 s, fxc); the plugin builds clean. **Not tested in game.**
- Gate (human): mode 1 vs 0 A/B in Afghanistan (trees, buildings, Snake), steady with the camera still, no shadow
  missing where the game had one, far shadows present, cutscene + photo mode + 3 loads; then mode 2 as the fallback if
  near contact detail is lost. **Replaced by the automatic run (amendment 4).**

### Amendment 4 (2026-10-26): the automatic in-game test run replaces the per-step human tests

Human: "I dont want to test every single step - I want to run this in the most auto way possible."
- `mgsvcs_autotest.h`, `[autotest] enable` (the human's install: on). While the human plays with `rt4 = 1`: after 45 s of
  3D view, then at each new place (camera moved 250 m) or every 10 min, at most 6 runs a session. A run enters photo mode
  (our Lua pause: world and camera still, HUD hidden) and, for each variant (`sun0`, `sun1`, `sun2`, `debug`), sets
  it live, waits 2.5 s, and grabs three frames 250 ms apart after Fox's final blit (before the HUD and our menus). Read-back
  is on the immediate context without waiting, then a background WIC PNG writer, into `<game>/mgsvcs_autotest/<time>/` with
  `report.txt` (variant + ray-tracing status, GPU ms). Then the human's settings come back and photo mode ends (~15 s).
- `tools/autotest_report.py`: flicker per variant (share of pixels > 3 % between still frames, the stability gate
  ≤ 0.5 %), darker / lighter vs `sun0`, a contact sheet (`sheet.png`) for the agent to look at; `--clean` deletes the
  frames (C: nearly full). VERIFIED on synthetic frames (the planted shadow and flicker measured exactly).
- The human's part: play normally (any place, a few minutes each), then say so. The agent reads the runs, judges them, and
  continues with the next layer without a separate test request when the numbers pass.
- Later layers add their own variants to the same run (L3 lamps, L4 GI, L5 reflections). The F-key hotkey is left empty:
  every free key in our INI is taken or the game's.

### Amendment 5 (2026-10-26): first automatic runs: rays match the game's shade; a separate "dark ground" fault found

Three runs in the human's session (ACC, two in Afghanistan), `tools/autotest_report.py`. **VERIFIED:**
- **The rays (sun1) against the game's shadows (sun0), brightest-ground frames:** about 8 % of pixels darker and 6 % lighter,
  mean ±0.001. The same amount of shade, slightly different shapes (grass blades, Snake's outline). Debug view plausible:
  Snake's back (away from the sun) blocked, grass shading the ground, far cliffs. Rays-only frames steady within the wind
  (1.6-3 %).
- **Fault, not the rays:** in some frames the whole terrain loses its sun (lower-half luminance 0.43 -> 0.28, rocks and
  grass still lit), in every mode that uses the game's shadow map (sun0 2 / 6 frames, sun2 4 / 6) and rarely with rays alone
  (sun1 1 / 6). The human: the flashes show "only when effects are on" (End = all our effects off: none). Not T1
  (sun2 skips T1 and is the worst). LIKELY in our map-based sun path, or a timing interaction of rt4 with it.
  HYPOTHESIS list, cheapest test first: the next run's variants `norelief` (3D Terrain off), `not1` (T1 off) and `off`
  (rays idle), 6 frames each.
- **Side finding:** T1 never ran in earlier sessions (0 builds, no terrain capture). With rt4 on it is live 100 % and rebuilds
  a level about 3 times a second as the sun moves. Its retired-slice guard is 3 sun-draw ticks (~1.5 recorded frames). The
  slice index is baked into deferred lists at record time, so the guard is thin. Not the dark-ground cause (above), but
  to be widened.
- **Autotest fix:** photo mode's game pause is opt-in (the "Pause the game" box). The runs had not paused, so wind and time
  moved. The run now sets it and waits for the Lua pause (or 6 s) before the first variant, and logs which.

### Amendment 6 (2026-10-26): the dark-ground fault is 3D Terrain + the shadow-map sun path, not the rays

Run 20261026_150730 (paused, 6 frames a variant). **VERIFIED:** dark-ground frames sun0 3 / 6, sun1 (rays only) **0 / 6**,
sun2 2 / 6, debug 1 / 6, **norelief (3D Terrain off) 0 / 6** (flicker 1.0 %), not1 1 / 6, off (rays idle) 2 / 6. So the
fault needs our 3D Terrain (ADR-0054) and a sun shadow read from the game's map. The rays avoid it, and idling them does not
remove it.
- LIKELY mechanism: the relief carves the ground in the main view but stays out of the sun-shadow pass (ground.h,
  amendment 1 of ADR-0054). A per-frame input of the carved surface (live, roads mask `roadsNow` = an exact "previous
  frame" match, the lift's statistics, detail) that flips from frame to frame moves the ground against the map's depth.
- Built: a log line every 5 s, "ground relief per-frame inputs", counting each input's flips. Also: the autotest's 45 s
  countdown needs the mission script alive (`photo_lua_alive`), after run 150138 fired on a loading screen.
- With rays only (`rt4_sun_apply = 1`) the fault does not show. The fix itself is still needed for players without RT.

### Amendment 7 (2026-10-26): two faults, not one; road-mask race fixed; our effects bisected automatically

- **VERIFIED (relief flip log, 17 lines):** the road-mask flag `roadsNow` flipped 6-37 times in 5 s. The decals that draw the
  mask are recorded on another thread than the check (an exact "frame - 1" match). **Fixed:** held 30 frames once seen
  (`mgsvcs_ground.h`); the mask is complete every frame.
- **VERIFIED (run 154622):** a second fault: the terrain drawn **pure black** (luminance ratio 0.04, hard edges) in 1-3 of 6
  frames in every variant, rays-only and 3D-Terrain-off included. Not in the debug variant in any run. LIKELY a timing race in
  one of our effects (the debug pass's extra GPU work moves the timing). End (all our effects off) removes it (human).
  Not Phantom FX's code: it shows with their core idle.
- **Bisection:** variants `alloff` (End's list) and `x_ground` / `x_water` / `x_sun` / `x_gi` / `x_air` / `x_post` (each
  turns one group of End's switches off; snapshot and put back per variant), 12 frames each. `autotest_report.py` adds
  BLACK (frames with 2 points more near-black pixels in the lower two thirds than the variant's cleanest frame).
- **Run 160122 (VERIFIED):** `alloff` 0 / 12 dark frames, flicker 0.001 % (perfectly still). Every `x_<group>` 1-3 / 12
  (ground 0.48 -> 0.32), our sun pass off (`x_sun`, Fox's sun) included. The terrain goes near-black (a dark teal, missed by the
  BLACK threshold, caught by "dark ground"), rocks / grass / Snake lit. No single group is the cause: several groups can each
  trigger it, or any of our GPU work exposes a race. Next session: `rt4 = 0` (no Phantom FX code or hook at all) with
  `only_<group>` variants (End's list off but that group). The autotest now also runs without rt4.

### Amendment 8 (2026-10-26): the L1a census stopped the game at start-up; archived

Human: "Now the game doesnt work." **VERIFIED (log):** 8 starts in a row ended about 14 lines in, right after the Lua bridge
and before photo mode's hooks. That is where the census installs. `scene_log = 1` had stayed in the human's INI since the first test
(deploy kept it as a saved key), and the census had never run ("ray world census" never in the log): `rt4 = 1` always took
its place. With `rt4 = 0` it installed for the first time. Its installer suspends every other thread and then allocates (a
`std::vector` grows), and a thread held while it owns the heap lock deadlocks the game. LIKELY the cause (consistent with the stop
point; dump of 17:03 not opened).
- Fixed: `scene_log = 0` in the human's INI; the census is archived (never installed, a log line says so; code kept); the key
  removed from deploy's saved keys. rt4's status line has the same counts.
- Lesson: a switch combination that never ran is untested code. Before deploying a new combination (here `rt4 = 0` after the
  census existed), list the paths it newly enables.

### Amendment 9 (2026-10-26): without the integration there is no black terrain; the integration's always-on parts bisected

**VERIFIED (session `rt4 = 0`, runs 181228 / 181603 / 182411; human: "It doesnt seem to happen now"):** no dark or black
ground in any variant: all our effects on (flicker 0.017-0.025 %), all off, and each group alone. With `rt4 = 1` the
fault showed with our effects on and also in the idle variant `off` (their D3D12 work stopped). So it needs the
integration's always-on parts together with our effects. The 18:14 dump is the known quit path (`msvcr110.dll+0x740c4`
from `mgsvtpp.exe+0x1a0634f`, FINDINGS), not a crash.
- Ruled out: their visibility-test detour corrupting float arguments (capstone on both tests: no `xmm1-3` read before
  written; args 5-7 on the stack).
- Built: variants `nohooks` (MinHook's patches lifted at runtime: `MH_DisableHook(MH_ALL_HOOKS)`), `nofeed` (our hooks stop
  calling the bridge: draws, Map / Unmap, VS binds, FinishCommandList, ExecuteCommandList), `bare` (both). A run now also
  waits for the camera (photo mode took none at 181228 / 181603 and left at once).
- **Run 183352 (`rt4 = 1`, sunlit Afghan ground):** 0 / 12 dark in every variant, everything on included. The fault did not
  reproduce, so this run decides nothing. It is intermittent, or a change since run 160122 removed it. The autotest
  stays on as a watch in normal play.
- 2026-10-26, human: "When can we implement the lighting seen on the mod in here?" -> `rt4_sun_apply = 1` set in the human's
  install (L2b: the rays are the sun's shadow). Next: L4 GI (NRD's library: CMake + NRD's build), then L3 lamps.

### Amendment 10 (2026-10-26): L4 ray-traced GI built; NOW TESTING menu block; our GI / AO step aside while it is on

Human: "Start gi now. Also make it part of our menu, place it on 'now testing' and when enabled, it should disable our
lighting implementation."
- **NRD v4.18.0** (the pinned commit, e06852b): `tools/build_nrd.bat` (CMake from pip, NMake inside vcvars64, static `/MD`,
  DXIL embedded, normal encoding 2, roughness 1) -> `build/nrd_src/_Bin/NRD.lib` + `ShaderMakeBlob.lib`. Their
  `gi_denoiser.cpp` is vendored and the stub is gone. VERIFIED: their 24 kernels, their core and the plugin build with
  no warning (`/WX`); `rt4_gi_add_cs.hlsl` compiles (fxc `/WX`).
- **Apply in our pipeline** (`mgsvcs_rt4.h`), as their `indirect_light.cpp` does (`drawUpscaleForGlobal`,
  `drawResolveForGlobal`), but with the combine drawn by us. At Fox's probe upscale, the same draw goes once more into our
  probe target. At the combine, `rt4_gi_add_cs.hlsl` (their `AddLight`, MIT) makes diffuse − probe + traced into t9, with
  white occlusion at t13; Fox's bindings come back after the draw (`Rt4DrawScope`). The bridge now returns each draw's Fox pass.
- **Exclusive:** `[rt_world] rt4_gi` (live) on = our `g_giLive`, `g_aoLive`, `g_vxLive` forced off each frame, the values
  kept and put back when it goes off.
- **Menu:** developer tools > NOW TESTING > "RAY-TRACED LIGHTING v4 (Phantom FX core)": core on / off (INI, restart),
  Ray-traced GI + strength, Sun shadows game / ray-traced / darker of both, the debug tint, a status line.
- **Autotest:** variants `gi`, `nogi`, `gi_sun1`. The human's install: `sun0,sun1,gi,gi_sun1,alloff,nohooks,nofeed`, 12 frames.
- New paths with `rt4 = 1`: NRD runs only while GI is on; the draw scope and the exclusivity are no-ops while it is off.
  **Not tested in game.**

### Amendment 11 (2026-10-26): first GI session; End covers rt4; GI cost knob; per-variant GPU time; the "theirs vs ours" plan

Human: "Played. But cant disable the effects to test", then "also important to compare our versions with theirs, like the pcss
soft shadows, and check whats more realistic/better performance".
- **VERIFIED (log, run 190249):** the GI applies: "GI 1: 102 combines lit by the traced light", no skips. **Cost: light
  17-20 ms a frame** at 2560 x 1440 (RTX 4060 Laptop, 2 rays a light pixel), sun rays + denoiser 6.8-10 ms, scene 1.1-2.8 ms.
- **Why the effects "could not be disabled":** End's list (`g_menuLiveSwitches`) had no rt4 switch, so the ray-traced GI went
  on lighting with End. Fixed: `g_rt4Gi`, `g_rt4SunApply`, `g_rt4Debug` added. The GI exclusivity no longer gives our GI / AO
  back while End holds everything off. Any switch change (End, autotest) now reaches the core (`rt4_configure` on change).
- **Why sun1 matched sun0 (0.07 %):** `[ui] sun_shadows = 0` (Light > PCSS Soft Shadows = Game) in the human's settings, so our
  sun pass, which carries the rays, was off ("0 draws lit by the rays, 0 without"). The menu now switches it to Soft when a
  ray-traced sun mode is picked (and says so when it is Game). The autotest's ray variants turn it on for their frames.
  The human's install: back to Soft (it was this morning).
- **GI cost knob:** `[rt_world] rt4_gi_rays` 1 / 2 / 4 (menu radio); autotest `gi_r1` / `gi_r4`.
- **Per-variant GPU time:** the autotest times the frame interval on the GPU (timestamps at each frame end, only during
  a run) over each variant's grabbed frames ("GPU frame N ms" in report.txt and the report).
- **Theirs vs ours (plan, nothing built yet):** each pair is measured in the same paused frames for cost (GPU frame time) and,
  where a physical reference exists, for realism. (1) Soft sun shadows: our PCSS vs their PCSS (`shadows.cpp`,
  `shadows_shaders.hpp`), with the rays at the real 0.53 deg sun as the reference (sun1). (2) AO: our GTAO vs their GTVBAO, with
  the GI's own occlusion and our offline path tracer (`tests/ref`) as references. (3) Screen-space indirect light: our SSILVB vs
  theirs vs the ray-traced GI. (4) Contact shadows (both Bend). (5) Fog / sky: side-by-side sheets for the human (taste). Order:
  (1) first. Their sun shader and ours both replace Fox's sun pass, so it is a third "Sun shadows" choice, not a second layer.

### Amendment 12 (2026-10-26): their PCSS as the third Sun Shadows choice, measured against ours and the rays

Human: "port their PCSS soft shadows as a third Sun Shadows choice and add it to the automatic comparison."
- **Fair by construction:** their whole sun pass would also differ in sun colour, cloud and terrain shadows. So only their
  PCSS function is ported, into our sun pass as shadow mode 2: `src/shaders/common/pfx_pcss.hlsli` (their `SoftShadow`, the
  soft branch of `SunShadow`, `Tangent`; MIT; renamed to our cPSScene rows; their constants unchanged: 16 gathers, 24
  comparisons, 20 m occluder reach, Vogel discs, IGN). Same cascade pick and atlas uv as ours (identical maths). The
  receiver plane comes from neighbour depths, as theirs. Sun size = `[rt_world] rt4_sun_size` (0.53 deg, as the rays), disc
  turn still (their no-DLSS behaviour; a turning one would make a new constant buffer every frame).
- **Light > PCSS Soft Shadows:** GAME / SOFT / PHANTOM FX (`[ui] sun_shadows` 0 / 1 / 2). Autotest `pcss_ours`,
  `pcss_pfx` (our sun pass on, rays off).
- **Realism measure** (`tools/autotest_report.py`): sun0 / pcss_ours / pcss_pfx against sun1 (the rays at the real sun
  size) in the same frame of our pass, lower two thirds: mean |diff| and the share off by > 3 %. VERIFIED on synthetic
  penumbrae (the one closest to the reference ranks first). Cost: the per-variant GPU frame time.
- Compiled from the game's shader folder after deploy (near 2.1 s, distant 0.6 s). The first deploy missed
  `pfx_pcss.hlsli` in `build_plugin.bat`'s copy list, caught before any launch. New shared includes need that list.

### Amendment 13 (2026-10-26): the first PCSS run had no rays; autotest fixes; a whole valley in shade

- **No verdict on PCSS yet.** Session 1 (rt4 on): its one run (19:36) got no frames (photo mode did not start, camera at
  (0.2 1198.2 0.1), as in four earlier failed runs) and still used up its place. Session 2 started with `rt4 = 0`, so its
  run (21:06, Africa canyon road) had no rays: sun1 = sun0, and the realism lines compared against nothing.
- What it did show (no rays): sun0 / pcss_ours / pcss_pfx / gi / gi_r1 within 0.03 % of pixels of each other (the road
  was all in shade, so there were no shadow edges to tell PCSS apart); no flicker > 0.06 %, no dark or black frames. GPU frame
  ~35.0-35.2 ms for every variant (PCSS theirs vs ours: no measurable difference) vs 11.2 ms with End = all off. The 21:08
  dump = the known IHHook quit-path signature.
- **Suspect, unproven:** with our stack on, the whole valley was in shade (lower-half luminance 0.34 vs 0.61 all off), even
  canyon walls hundreds of metres away. Only the high cliff top stayed lit, and Snake cast no shadow. The sun was 28.9 deg
  up, and with everything off the road was sunlit with Snake's shadow. Likely T1 terrain sun visibility (ADR-0056), which had
  just rebuilt after a 949 m load at 37 % live. Next run adds `not1` and the rays (sun1 replaces T1) to settle it.
- **Autotest fixes:** a run whose photo mode does not start no longer counts (runs, last place put back, 45 s more of play
  first). With `rt4 = 0`, the variants that need the rays (sun1, sun2, debug, gi*, nogi, nohooks, nofeed) are left out with
  a report line. `autotest_report.py` prints no realism lines without rays.

### Amendment 14 (2026-10-26): one switch for Phantom FX's lighting, for the human's own testing

Human: "Cant you just copy the mod lightning? whats the issue?", then "Yes, just for me to test". What is copied is their core,
unchanged. What could not be copied as is: the ReShade glue (rewritten as `mgsvcs_rt4.h`), and the fact that each lighting
slot can be filled by theirs or ours, not both.
- `[rt_world] rt4_pfx_look` (deploy-saved, live, needs rt4 = 1), menu NOW TESTING > PHANTOM FX LIGHTING. While on
  (`rt4_pfx_look` in `mgsvcs_rt4.h`, once a frame): the rays' sun shadow (`rt4_sun_apply = 1`, our sun pass on as the
  vehicle), their GI (which turns our GI, GTAO and voxel world off), and our contact, lamp and far screen shadows, light
  shafts, world light cache, sky shadowing, weather light and fog all off. The player's settings come back when it is off.
  It leaves the switches alone while End or an autotest run sets them.
- Still ours or the game's in that mode: the sun shader itself (their sun colour and cloud shadows not copied), lamps
  (their local_lights, L3), GTVBAO, SSILVB and fog. So it is close to their mod, not identical.
- Known: with it on, the autotest's snapshot is the forced state, so its non-GI variants keep GI on. Untested in game.
- Human after the first session: "Works pretty good." Log: GI 143/143 combines lit, sun pass 286/286 lit by the rays,
  GPU light 11.6 ms + shadows 5.7 ms, no dump.

### Amendment 15 (2026-10-26): L3 their ray-traced lamps + their smooth sun, copied unchanged

Human: "Now the rest of the effects". Their lighting not yet in, from their source: ray-traced lamps (`local_lights`),
smooth sun movement (`sun_movement`), volumetric fog with light shafts and a physical sky (`atmosphere`), and Bend
screen-space shadows (`shadows`; moot under the rays). GTVBAO / SSILVB turn themselves off under their GI, so the Phantom FX
look never uses them. Order: smallest first, one at a time: sun movement, lamps (this amendment), then fog.
- **Vendored unchanged** (`tools/vendor_pfx.py`, still e4af1ef): `local_lights.*`, `game_lights.hpp`, `sun_movement.*`. New
  shims: `frame_log.hpp` (no frame recording), `resource_dump.hpp` (saveTexture saves nothing). The lamps stub is gone.
- **Bridge:** their event order kept (their `upscaler_addon.cpp`). Lamp code is told of pixel shaders, draws, the draw points
  (sun pass, sky specular, resolve: as their `indirect_light.cpp`), recorded / forgotten / executing lists after the GI's,
  and present. Their code draws through the context, so our hooks see those draws again. A thread-local guard sends them
  straight through, so the ray tracing hears each draw once. Fox's pixel shader is bound for their lamp test where our
  plugin swapped in a replacement, and ours is put back after. A lamp draw they take returns `kTaken`, and our indexed draw
  hooks then skip the game's draw.
- **Switches:** `[rt_world] rt4_lights` (live, deploy-saved; End's list; on in PHANTOM FX LIGHTING; our Bend lamp shadows
  `g_llsLive` step aside while on). `rt4_smooth_sun` (start-up patch, bytes checked, deploy-saved). The status line adds
  "ray-traced lamps: N lamp draws taken" and why they wait.
- `rt4 = 0` was found in the human's INI twice (only the menu's core checkbox writes it; it acts from the next start). The
  label now says so and points at PHANTOM FX LIGHTING / End for comparing.
- Built + deployed, untested in game. Human's INI: rt4 1, rt4_pfx_look 1 (lamps on through it), rt4_smooth_sun 1,
  autotest off.
- **First test: lamps flash.** Their lamp file is now built with their diagnostic log (only that file,
  `/DPHANTOM_FX_DIAGNOSTIC_LOG=1`). Per 10 s: e.g. 1652 drawn with their shadow, 224 without, 424 lost. About 10 % without
  (their documented limit: "Lights recorded after the kick are drawn without their shadow"), plus lost ones (no draw point
  after them). Their docs: the game finishes all ~44 lists of a frame before running any, so recording time is not the
  cause; list ORDER against the kick is. Our bridge now logs, per 10 s, the lamp draws run before / after the frame's kick
  and before / after its first draw point, and frames with lamps but no kick or no draw point. Fix pending that log.

### Amendment 16 (2026-10-26): the rest of Phantom FX: frame rate, draw distance, upscaling, fog, HDR, frame generation

Human: "Add 1., 4, 5, 6, 7 and 8": volumetric fog + light shafts + physical sky, DLSS / FSR upscaling, frame generation,
HDR10, uncapped frame rate, draw distance. Order, smallest and safest first, each off by default and A/B-able alone:

1. **Uncapped frame rate + draw distance: BUILT, deployed off.** `frame_rate.*` and `draw_distance.*` vendored unchanged.
   Our game-loop shim now hooks the main loop's frame start as theirs does (same address and byte check), calling only
   `draw_distance::onFrameStart`. `[phantom_fx] unlock_fps` / `draw_distance` (0 / 1 Extended / 2 Far; their presets).
   Hooks go in at start-up only when one is on, then switch live (menu NOW TESTING > PHANTOM FX EXTRAS). Address check
   (`tools/verify_pfx_addresses.py`): stream controller creation, LOD select, LOD resolution setter and the sun step test
   all byte-match our exe (the setter is a leaf and the step test mid-function, so they have no .pdata start: expected).
2. **DLSS / DLAA and FSR upscaling, with render scale.** Their `upscaler.cpp` (2000 lines) + `render_scale`,
   `motion_blur` (character velocity without blur), `fxaa` (keep the pass DLSS replaces) hooks, their real `ui_redirect`
   (the HUD at output size while the scene renders smaller), sampler LOD bias, jitter at the scene constants' Map.
   DLSS uses the SDK + runtime we already have. FSR needs AMD's signed DLLs (loader 26 KB, upscaler 28.8 MB, frame
   generation 40.1 MB; FidelityFX SDK @ 60f4ea8). Our DLAA (ADR-0059's slot) and its jitter step aside while theirs runs.
3. **Volumetric fog + light shafts + physical sky** (`atmosphere.*`). It enlarges Fox's 512 x 256 fog texture at creation
   (our `HookCreateTexture2D` already sees it), refills it shadowed at the resolve, and optionally draws Hillaire's sky.
   Our atmosphere fog, sky dome and clouds step aside while it runs (PHANTOM FX LIGHTING already turns our fog off).
4. **HDR10.** The swap chain becomes R10G10B10A2 flip model, the scene targets become FP16 at creation, and TppTonemap is
   removed from Fox's shaders as they are made. Needs a hook on DXGI swap-chain creation BEFORE the game makes it (our init
   thread runs beside the game's start-up: a race to settle first). It collides with our shader replacements (resolve
   b94d5406), tone, grade, bloom and filters: those need HDR-aware paths or step aside.
5. **Frame generation (DLSS FG via Streamline 2.14.1, 276 MB archive; or FSR FG).** Their presenter gives the game a
   stand-in swap chain and presents through D3D12. IHHook detours the game's Present for its own menu (FINDINGS:
   unchecked GetDevice; our own Present hooks crashed), so this goes last, after a recon of IHHook on a stand-in chain.

Downloads (2, 4, 5) need the human's yes: Streamline 276 MB (only its DLLs kept), FSR DLLs 69 MB in total.

**Step 2 BUILT, deployed off, untested (2026-10-26).** Human: "download ... then continue with upscaling".
- Downloads, hash-checked against Phantom FX's CMake pins: FidelityFX SDK v2.3.0 headers + signed DLLs into
  `third_party/fidelityfx-sdk` (66 MB). Streamline 2.14.1 archive (SHA-256 92c4d954...) with only its headers, licence
  and six runtime DLLs kept, in `third_party/streamline-sdk` (11 MB, archive deleted). C: has 1.3-2.2 GB free.
- Vendored unchanged: `upscaler.*`, `upscaler_settings.*`, `upscaler_shaders.hpp`, `fsr_upscaler.*`, `fidelityfx.*`,
  `render_scale.*`, `motion_blur.*`, `fxaa.*`, `ui_redirect.*` (replaces our stand-in), `focus.*`. Headers only:
  `frame_generation`, `hdr` (+ `hdr_shaders`), `atmosphere`, `shadows`, `indirect_light`, `photo_mode`. Their upscaler is
  their mod's hub: its `applySettings` configures their GI, lamps, frame rate and draw distance. `pfx_shim/pfx_stubs.cpp`
  gives the modules we do not run (Bend / soft shadows, GTVBAO / SSILVB, their photo mode; fog and HDR until their steps)
  do-nothing `configure`s, HDR off.
- **One settings record** in the bridge (`wanted`): our rt4 switches and the extras fill it; with the upscaler running it
  goes through their `applySettings` / `applyDiagnostics`, without it the modules are configured directly as before.
- **Events as their glue gives them:** pixel shaders, VS creation / binding (HUD redirect), Map / Unmap (jitter before the
  GI reads the constants), draws (their order: GI notes, `beforePostDraw` makes the grading's full-size draws at the output
  size, our role notes, then `upscaler::draw` may take FXAA / the 2D pass / GammaControl), FinishCommandList (plus the HUD
  redirect's context state), execution (upscaler before the GI's kick), and three new context hooks while it runs:
  ClearRenderTargetView, ClearDepthStencilView, PSSetSamplers (LOD bias). Re-entry guards: their own draws, DLSS's work and
  their clears pass straight through.
- **Frame end:** their present runs after the list holding GammaControl (the last pass, into the back buffer), not at our
  blit (before the HUD). The GammaControl draw also gives the output size (`setOutputSize`).
- **Ours steps aside:** `[phantom_fx] upscale_mode != 0` starts it at start-up and turns our `[dlaa]` off for that
  session. Both take the FXAA slot and start NGX. Hooks our DLAA used to install for the ray tracing (command lists, Map,
  instanced draws, VS) now also go in for `rt4` / the upscaler, so turning our DLAA off does not starve the rays.
- Data folder `<game>/mgsvcs_pfx`: nvngx_dlss.dll + AMD's three DLLs + licence (deployed). Menu NOW TESTING > PHANTOM FX
  EXTRAS > Upscaling (mode, FSR, sharpening, custom scale, status line). Keys deploy-saved.

### Amendment 17 (2026-10-27): first upscaler session: DLAA ran; DLSS Performance blurred the whole picture

Human, with a Steam screenshot: "I checked dlss performance, and this is what happened". The shot (09:56:47) is the whole
frame heavily blurred, tens of pixels wide, and dark: sky grey-blue, ground near black.
- **Log:** NGX started, all six of their passes identified, DLAA created and ran its first frame (1920x1080, with the
  engine's object velocity). Photo mode was on (free camera, the game's DOF: about one ImageBlend draw a frame). From the
  menu: DLAA, then Performance (960x540 -> 1920x1080). Then: UI target made, the 2D pass redirected (67 VS known), GI and
  shadows rebuilt at 960x540, DLSS Performance created. No "Not upscaled" reason after the first ("no plan yet"), no
  failure, no crash dump. The game closed 4 s after the shot.
- **Not found from the log.** Their release build logs once per message, and "First DLSS frame" only once a session.
  So the log cannot say whether Performance frames were evaluated. The look (blurred and dark) fits the grading
  (Tonemap = image^2 screen bloom) reading an empty scene: only the bloom left. That happens if the UI target is not
  filled before the redirected grade, or if a half-size layer is copied opaquely over it. Their `beforePostDraw`
  redirects every CopyRenderBuffer from a smaller source into a render-size target (they expect only the lens-flare
  layer). Photo mode's gameplay-DOF chain is the case their mod may not hit.
- **Diagnostics, deployed:**
  - The upscaler's status line (frames upscaled / without, last fallback) is logged every 10 s.
  - A **post trace** in the bridge runs 60 frames after each render size change, and every 2 min while upscaling. It
    covers two frames' fullscreen draws: Fox's shader by our hash (the analysis/frames names), target and t0 size and
    format, blending, and who drew it (P their redirect / U their upscaler / G the game). It also logs the clears and
    the order the lists run in against DLSS.
  - The human's INI keeps `upscale_mode = 4` (Performance) so the next session traces it.
- **Second run (10:20), in plain play:** still blurred, now overexposed. The HUD is sharp (the 2D pass at the output
  size works). The scene shows big oval bokeh blobs, like a depth of field blurring everything. The trace never ran,
  because **our frame end never ran in Performance.** It hangs on Fox's blit (GammaControl), and below the output
  size their upscaler draws GammaControl itself (taken), so the hook returned before `rt4_after_blit`. That left
  `pfxb::present` (their GI / lamps' per-frame present, our status lines, the trace), the PFX look and the autotest
  frame end not running. In DLAA GammaControl is not taken. **Fixed:** both draw hooks call `rt4_after_blit` when the
  taken draw is the blit. Trace period now 60 s. Whether this was also the blur's cause: the next run's trace says.
- **Third run (10:30):** still blurred, the human says even at the title. The trace ran and shows their chain as
  designed:
  - DLSS ran on 2922 frames, 40 without ("lists not recorded in step"). In the title menu it did not run (no FXAA
    there), so the UI target is the stretched scene.
  - Each frame: half-size layer copy P (ONE / SRC_ALPHA), LUT, Tonemap P, FXAA U (DLSS before that list), GammaControl U.
  - The game's chain follows the render size: bloom 240x135, DOF blur ratio 960x540 from 240x135, ImageBlend 960x540.
  - Nothing of ours is bound in that stretch, only our resolve (b94d5406) earlier.
  - Open: is the scene already blurred before DLSS (the game's DOF at the render size; the shot's oval bokeh), or after it?
  - **Next build:** each trace also saves DLSS's input (FXAA's target, before its list runs) and DLSS's output (the UI
    target) as `mgsvcs_pfx/trace_dlss_in.bmp` / `_out.bmp`.
- **Fourth run (10:49): cause found.** Both pictures are pure black (every pixel 0, alpha 255): DLSS read an empty
  scene and wrote black. The grading (Tonemap: image^2, screen with bloom) then drew only the bloom: the blurred glow
  and bokeh-like stars of every screenshot. The trace shows why. The game runs most of its lists INSIDE other lists:
  ctx2 records no draws and finishes the bundles. Only a few lists run on the immediate context (list1, list17,
  list13 in a window of 40). Their glue gets those nested `ExecuteCommandList` calls as `execute_secondary_command_list`
  on a deferred context and moves the list's notes into that context (`recorded(context, list)`). Our bridge only
  handled the immediate context, so the grading note stayed on a list that never runs on the immediate context, and
  DLSS ran at the wrong list (the start of the next frame), reading a cleared scene target. In DLAA the same fault was
  hidden: the black went back over the scene target before the frame drew it again, so **DLAA most likely never
  did anything visible**. The GI's kick / wait notes are also kept per list, and lost the same way.
  - **Fixed:** `pfxb::nested(context, list)` makes their calls for that case (upscaler, GI, lamps, our gamma and lamp
    traces). `rt4_before_execute` calls it for deferred contexts and moves our frame-end list to the context too.
  - Their `local_lights::recorded` looks only in its by-context map, so a lamp list run inside another list still
    loses its lamps in their code. It is the same in their mod; not changed (copy unchanged).
- **Menu and photo mode (Insert / Delete) "not working":** both are drawn right after the blit (`menu_after_blit`),
  and so are the hit marker and the bike / dog icons. Below the output size the blit is taken, so none of them drew.
  **Fixed:** one `after_blit_all()` runs the whole tail after the blit, also when their upscaler drew it.
- **Fifth run (11:09), DLAA + nested-list fix:** DLSS's input is no longer black (the trace picture has real colour),
  so the nested-list fix works. In the menu the human also tried FSR: "Creating the FSR context failed (unknown
  structure, 2)", sticky until restart. Human: "Its the dlss thats not working. lets leave it for last".
  **PARKED 2026-10-27:** `upscale_mode = 0` / `upscaler = 0` in the human's INI (our DLAA is back). Pick-up list:
  - Look at a DLSS Performance frame again with the fixes (black input, the blit tail, nested lists).
  - The FSR context failure (an AMD DLL / FidelityFX API version mismatch?).
  - Remove the per-minute post trace once done.
- Lamp order data from the same session: lamp draws run mostly after the frame's kick (7420 vs 140 in 364 frames), after
  a draw point 2140 vs before 5420, and 74 frames had 2+ kicks. The fix is still pending.

### Amendment 18 (2026-10-27): step 3 built: their volumetric fog + light shafts + physical sky

Human: "Go on with Phantom FX's volumetric fog, light shafts and physical sky." **BUILT, deployed, untested.**
- **Vendored unchanged:** `atmosphere.cpp`, `atmosphere.hpp`, `atmosphere_shaders.hpp` (byte-checked against e4af1ef). The
  atmosphere stand-in left `pfx_stubs.cpp`.
- **What it does** (their header): the game's 512 x 256 fog texture is made larger at its creation (7680 x 544, same
  layout), so every pass that reads it gets finer fog unchanged. At the resolve the fog is filled again slice by slice,
  with the sun's share shadowed by the shadow map: light shafts. The physical look uses Hillaire's sky and air for the
  fog and draws the sky in place of the game's sky draw.
- **Their glue's events, ours:**
  - CreateTexture2D: `upgradeTexture` + UAV, then `textureCreated`. The bridge holds the fog texture, because we don't
    see its destruction.
  - Pixel shader creation.
  - Non-indexed draws: the atmosphere goes first, as in their onDraw. It fills at the resolve, notes the sun pass, and
    draws the fog pass at the larger size and the physical sky itself (kTakenOther).
  - `present` once a frame. `attach` with the device.
  - Configured from the bridge's one settings record (their upscaler's `configureAtmosphere` when it runs).
- **Fox's pixel shader for recognition:** their code knows a pass by the PS bound. Our resolve, sun and sky are bind-time
  replacements, so the bridge binds Fox's PS through the context's own PSSetShader (past our hook, whose swaps would
  rebind ours) and puts ours back. The lamp path now uses the same raw bind.
- **Switches:** `[phantom_fx] volumetric_fog` arms it at start-up (before our device hooks, so the texture is caught at
  creation) and turns it on; then on / off, `atmosphere_look` (0 the game's colours, 1 physical) and `atmosphere_haze`
  switch live. Menu: NOW TESTING > PHANTOM FX EXTRAS. It runs without the ray tracing (rt4 = 0) too; the frame end and
  the hooks it needs go in for it. Our fog (`g_atmoFogOn`) steps aside while theirs is on.
- **Menu fix:** the Ray tracing core box showed this session's state, so a click looked like nothing. The log shows 8
  "UNticked" writes in the last session, which is how `rt4 = 0` kept coming back. It now shows the next start's state,
  with an "ON / OFF from the next start" line.
- Human's INI: `volumetric_fog = 1`, look 0. `rt4 = 0` (from those clicks) is left as is for this fog-alone test.
- **First run (11:41), rt4 = 1:**
  - The fog went in: "the game's fog texture is 7680x544", "Volumetric fog ready".
  - The human's screenshots, photo mode, Phantom FX lighting on: a bright sky over near-black ground, with a few blurred
    glints.
  - The ray tracing waited through ~4 min of title / loading, then lit every sun draw (scene 168,900 instances). The GI
    applied at every combine and the lamps got their shadows.
  - Our resolve reads the fog atlas with Fox's own normalised constants, so the larger texture alone is not the cause.
    Not settled from the log whether it is their fog, their lighting or a backlit low sun.
  - **Automatic A/B added:** autotest variants `fog0` (their fog off), `fog1` (on, the game's colours), `fogphys` (on,
    physical). They are left out unless the fog is armed. `autotest_report.py` compares against `fog0` when there is no
    `sun0`.
  - The human's INI: `[autotest] enable = 1`, variants fog0,fog1,fogphys, 4 frames, settle 3000 ms, 2 runs.
  - `rt4 = 0` again: one deliberate untick in that session, with the new "OFF from the next start" line showing.
- **Second run (11:49), rt4 = 0, physical look, DLAA (theirs):**
  - Same picture: white sky, near-black ground, sun at 29-37 deg. That was with our lighting (their lighting needs rt4)
    and with the game's colours before, so their fog is the prime suspect.
  - Fox's light 1.77e4 x exposure 1.4e-4 is the game's normal daytime (earlier sessions alike), not a cause.
  - The autotest did not run: the session started before its INI keys were set.
  - **Added:** once a minute while the fog is on, the fog atlas is read back at our frame end. The log line gives the
    transmittance mean / min / max and the share below 0.05 and above 0.95, plus the in-scatter luminance. Pictures go
    to `mgsvcs_pfx/trace_fog_alpha.bmp` and `trace_fog_rgb.bmp`.
- **Third run (12:58-13:25), CAUSE FOUND (VERIFIED):**
  - The atlas readback: 97 % of the 7680x544 texels had transmittance < 0.05. The picture shows only the game's own
    512x256 corner filled. Everything past it stayed 0, which reads as opaque fog, so the ground went black (and at 13:05
    the sky too).
  - Their fog pass redraw (`drawFogPass`, the whole larger texture) and the fill never ran. Their code knows its passes
    by `atmosphere::shaderCreated`, and our bridge never called it (only the upscaler's, GI's and the lamps').
  - The autotest ran twice (title and a loading view). fog0 / fog1 / fogphys came out identical, as expected with no
    fill.
  - **Fix:** `pfxb::pixel_shader_created` calls `atmosphere::shaderCreated` while the fog is armed (their code
    unchanged). The readback line now also gives the share of opaque texels past the game's corner; its pictures are
    written once a session (C: had 0.2 GB free). Built and deployed 2026-10-27.
- **Fourth run (13:33-13:38), FIX VERIFIED:**
  - Past the game's corner, opaque texels went from 100 % to 0-11 %; mean transmittance 0.72-0.93 (was 0.02).
  - Their log: the fill ran with the sun's shadow map, the physical sky drew in place of the game's, and the atmosphere
    tables were made. No errors.
  - Autotest run 133759 (Africa field, rt4 = 0): the ground is normal in all three variants.
    - fog1 vs fog0: darker 6.8 % of pixels (trees, water), mean -0.004.
    - fogphys vs fog0: a different sky and distance haze, mean +0.005.
    - GPU cost +1.7-1.8 ms at 26 ms.
  - Frame-to-frame change by screen band: the same with the fog off (sky particles, near grass, water). Their fog adds no
    flicker.
  - Light shafts were not judged: the sun was behind the camera.
  - **Diagnostics switched off:** `TraceDiagnostics = false` in `pfx_bridge.cpp` covers the post trace, the DLSS
    pictures and the fog read-back (the log had reached 83 MB). The human's `[autotest] enable = 0`.

### Amendment 19 (2026-10-27): the lamps' flashing: nested lamp lists and the lamp frame's end

Human: "Go on with the lamp flashing in Phantom FX's lamp lighting." Their `local_lights.cpp` is unchanged; the fix is in
`pfx_bridge.cpp`.
- **Data (am. 15-17 sessions, their 10 s counts):** 85-90 % of lights drawn with their ray-traced shadow, 10-20 % without,
  up to 13 % lost (no draw point after them). Our order counts: 20 % of the present intervals had 2+ kicks, some had lamps and
  no draw point, and 16 % of lamp draws ran after a draw point.
- **Cause 1 (VERIFIED in code):** their lamp notes live in two maps (by recording context, by finished list). The GI's and
  the upscaler's notes use one map, so their `recorded(into, from)` also works for a list run inside another; the lamps'
  does not. The game runs its lists inside ctx2's bundle, so lamps and draw points recorded there were dropped (also in
  their mod).
  - **Fix:** each finished list gets its own key in their notes (`LampKeyBase | n`, never a pointer). A nested list's key
    follows the context into the list it finishes as. When the immediate context runs a list, their `executing()` gets
    its nested keys first, in the order they ran, then the list's own. `forget` only covers lists released before they
    ran.
- **Cause 2 (LIKELY, from the counts):** their lamp frame ends at their `present()`, which drops the lamps not drawn yet
  and forgets the draw point. The game's frames do not line up with the swap chain's presents, so lamps run before a
  present whose draw point came after it were never drawn.
  - **Fix:** the lamp frame ends after the first draw point that follows a kick, at the next list. It ends at a present
    only when no such end came since the last one (kick-less scenes, menus).
- **Log:** the 10 s "lamp lists" line adds "lists run inside others N" and "lamp frames ended at a draw point X, at a
  present Y". Their "Lights in ten seconds" line should show fewer "lost" and "without".
- **Autotest:** variants `lamp0` / `lamp1` (their lamps off / on; skipped with rt4 = 0). Flicker in the still photo-mode
  frame with lamp1 and not lamp0 = the flashing.
- The human's INI: `rt4 = 1` (lamps need the rays), `[autotest] enable = 1`, variants lamp0,lamp1, 6 frames, 3 runs.
- Built and deployed 2026-10-27.
- **First run (14:05-14:30), rt4 = 1:**
  - "Lists run inside others" was 0 all session. Lamp lists are not nested here, so cause 1 did not apply in this session
    (the fix stays harmless).
  - In two lamp-heavy 10 s windows the lamp frames ended at the draw point every frame: 1400 and 8695 lights drawn with
    their shadow, 0 without, 0 lost (before: 10-20 % without, up to 13 % lost).
  - Later windows: 5442 / 238 / 88 and 2027 / 272 / 320. Those windows had many intervals with 2+ kicks and lamp frames
    ending at a present (202-334), so some scene still kicks without a draw point after it. **Open:** find that kick (a
    second view?).
  - The autotest ran in daylight with no lamps (lamp0 / lamp1 flicker equal, 0.18 %): no verdict.
- **End (human: "the 'end' key is not working properly"), FIXED:**
  - End only reached our live switches. Their fog and physical sky, their upscaler (DLAA) and their ray-traced sun
    shadows stayed on.
  - The log also showed their DLAA *starting* at End: DLSS only runs once our effects are off. A clue for the parked
    DLSS work: one of our passes stops it from recognising the frame.
  - Now `pfx_atmo_options` / `pfx_up_options` / `rt4_configure` use the switches with End taken in, and are re-sent when
    End changes.
  - The river dump key was also End (`[water] dump_key`): now `None` (new `parse_hotkey` value = no key).

### Amendment 20 (2026-10-27): Phantom FX's lighting in the player menu

Human: "lets start placing this new lightning taken from the mod, on our mod menu instead". Picked: a RAY TRACED choice
inside the row that owns each light term (ADR-0044's one owner per term), not a separate section. In `mgsvcs_ui.h`:
- **Light > Sun Shadows** (was "PCSS Soft Shadows"): GAME / SOFT / PCSS (was "PHANTOM FX") / RAY TRACED.
- **Light > Lamp Lighting** (new, [ui] `lamp_lighting`): GAME / RAY TRACED. Dynamic Light Shadows notes it steps aside.
- **Light > Global Illumination:** + RAY TRACED (their GI). GTAO notes it steps aside.
- **Light > RAY TRACING:**
  - Ray Tracing (writes `[rt_world] rt4`, next start).
  - Smooth Sun (`rt4_smooth_sun`, next start).
  - Both show the next start's state, shared with the developer tools (`g_rt4Next`, `g_rt4SmoothNext`).
- **Atmosphere > Volumetric Fog:** GAME / VOLUMETRIC / PHYSICAL (writes `[phantom_fx]`; arming takes a restart).
  Advanced > Physical fog haze ([ui] `atmosphere_haze`, live).
- RAY TRACED choices are refused while the core is off this session, with a note saying what to do.
- A player-menu choice ends the developer tools' PHANTOM FX LIGHTING switch first (`rt4_pfx_look_release`: the player's
  settings back at once, saved off).
- Leaving RAY TRACED GI gives our GI / GTAO / voxel world back at once (`rt4_gi_release`), so the new choice is not undone
  next frame.
- The ENHANCED preset leaves the new rows alone (best = -1); Reset page skips the key-less rows.
- Not in the menu yet: their upscaler (DLSS parked), frame rate, draw distance (developer tools).
- Built and deployed 2026-10-27, untested in game.

---

## ADR-0068 — Voxel GI v2: the voxel world owns the shade (sky + bounce through the world), the game's ambient only past it

**Status:** PROPOSED 2026-10-26; plan `analysis/voxel_gi_v2_plan.md`; V0 offline done (amendment 1: rays 84.6 % / surface cache 74.4 % placed vs today's 24.7 %, cones fail); V2 BUILT and deployed 2026-10-26 12:26, off by default (amendment 2: Light > Global Illumination: VOXEL 2, the surface cache; limited by the game's voxel world, 44 % of the visible surfaces in the checked frame); not tested in game yet. Human: "The new ssgi isnt working that
well, we should focus on improving the voxel instead". Takes over from ADR-0066 (screen GI v2) as the direction for indirect
light; builds on ADR-0039 (voxel GI) and reuses ADR-0064's findings and in-game parts (bricks, the static test, the sky
radiance fix).
**Date:** 2026-10-26
**Phase:** 5 (lighting)

### Context (VERIFIED unless marked; details and sources in the plan)

- Today's VOXEL keeps the game's whole ambient (x our AO) and adds the voxel bounce on top at 0.3 (`rt_gi_intensity`). The
  game's ambient is a flat neutral fill: 3.8x the true bounce in the rooms, 1.89x the truth in the Mother Base alley. No mix
  of today's parts places more than 33 % of a room within 25 % of the truth; main-six median 24.7 % (vanilla 23.5 %, screen
  GI v2 35.7 %).
- The voxel world as built today (whole 25 cm cells, sun through the voxels) let rays place 2.5 % of a room; 6 cm bricks plus
  the sun from the game's shadow map: 54-59 % (exact triangles 64-65 %), outdoors 79-84 %, the Mother Base alley 84-85 %
  (ADR-0064 P0-P2, with a full world).
- Mother Base's persistent world is empty (bone-input mesh shaders filed as characters). The fix built for probe GI never
  ran: no 30-second log line in 4 sessions with it on; LIKELY its frame counter (`HookPresent`) never advances.
- The path-traced mode reads the game's sky irradiance map as radiance (0.79x up, 2.40x down).

### Decision (proposed)

Inside the voxel volume the ambient on screen is the sky light reaching the pixel through the voxel world plus the light
bounced off it, in physical units, per pixel and per frame (no screen history); the game's ambient only outside the volume
and where cells were never seen. Pieces: bricks on levels 0-1 as part of the world; bone-input draws static when their bones
did not move; the sun on the world from the game's shadow map remembered per voxel side; sky radiance from the game's map
(the probes' deconvolution); the 6 cones carry sky + bounce (brick coverage as their density at levels 0-1); the screen
bitmask AO only inside the first cell. Steps V0 (offline: per-pixel rays and cones through the snapshot's game-like voxel
world vs the path tracer; gate main median >= 55 % placed at 0.85-1.15x, rooms >= 50 %, alley >= 60 %, cones within 10
points of rays), V1 (in game, off: Mother Base's world), V2 (in game, off: Light > Global Illumination: VOXEL v2, today's
VOXEL unchanged), V3 (human A/B). Each step waits for the human.

### Alternatives

- Keep tuning today's VOXEL (strength, ambient_keep): cannot fix rooms, the fill it adds to is the wrong light.
- Screen GI v2 (ADR-0066): the human's verdict; off-screen and covered places stay the game's.
- Probes (ADR-0064): accurate offline but flat on screen and empty at Mother Base in game; the per-pixel gather keeps detail.
- Hardware rays: archived (ADR-0060).

### Amendment 1 (2026-10-26): V0 offline results: rays and a surface cache pass, cones fail

Human: "Yes: run V0 offline (per-pixel rays and the 6-cone gather through the snapshots' game-like voxel world, with bricks,
shadow-map sun and sky radiance, scored against the path tracer on the traced snapshots)." `tests/ref/ref_trace.cpp` REF_VOXGI
(the probe prototype's voxel world, a lit grid per cell side in 3 passes, then the gathers), `tools/vgi_v0.py`,
`tools/vgi_v0_noise.py`. Placed = within 25 % of the truth after 9 x 9 boxes (VERIFIED):

| gather | main six median | rooms | alley | outdoors |
|---|---|---|---|---|
| today's GI as shown | 24.7 % (1.59x) | 22.9 % | 38.2 % | 25.0 % |
| **rays per pixel, v2 world** (bricks on levels 0-1, shadow-map sun, sky radiance, light per cell side) | **84.6 % (0.95x)** | 74.7 % | 92.7 % | 85.7 % |
| surface cache (the sides' own light read at the pixel; 256 rays a side) | 74.4 % (0.90x) | 48.1 % | 80.5 % | 80.0 % |
| surface cache converged (2048 rays a side) | - | 57.3 / 57.8 % | 81.0 % | - |
| today's 6 cones, v2 lighting | 2.9 % (0.47x) | 1.0 % (7.9x) | 1.1 % (0.26x) | 11.5 % |

- **Cones fail both ways** (VERIFIED): 7-9x too bright in the rooms (thin walls and roofs blurred into wide cones let the sunlit
  outside in), 4x too dark in the alley; the anisotropic variant (brick coverage per axis) no better. Out.
- **Light per 0.5 m cell (the game's radiance grid) leaks** (VERIFIED): the same rays reading one colour per 0.5 m cell put the
  rooms at 3-4x (7-10 % placed); sides of 2 x 2 x 2 blocks: rooms 47-52 % (rays), 25-27 % (cache), alley cache 13 %. The store
  must be per side at 25 cm.
- **The game's world today** (whole cells, voxel sun): rays 59.9 % median, rooms 2.6 % (0.20x: the gaps the sun comes through
  close). A rays' start of a third of a cell on whole-cell levels put far cliffs in blocky shade: one full cell there (as the
  game's cones) is the rule.
- **Noise** (VERIFIED, two seeds, no history): rays at 4-16 per pixel change > 3 % on 85-98 % of the pixels (60-95 % after a 5 x 5
  box): per-pixel rays need a screen-space history, which the stability rule excludes. The cache is world-space and averages
  over frames in game.
- Sky read as the game does (irradiance as radiance): rays 83.7 % (0-6 points less). A 0.3 m contact band: rays +1-3 points,
  the cache -0.4 to -4 (a few grass scenes +5-13). The game's AO multiplied on the cache: room 57 -> 32 %: none on its light.
- **Decision for V2:** the surface cache (stable, 74 % / 81 % alley / 80 % outdoors, rooms 57 % converged), sides at 25 cm.

### Amendment 2 (2026-10-26): V2 built and deployed (in game, off by default)

Human: "Yes: start building V2 in game now (per-side light grid with shadow-map sun and sky radiance, bricks, the new gather once
the noise test picks rays or cache), off by default as a new Global Illumination choice, then deploy so I can test."
- **Built:** `src/shaders/custom/vgi2_cs.hlsl` (VGI2_INJECT / UPDATE / APPLY) + `src/plugin/mgsvcs_vgi2.h`.
  - Store: an index per voxel slot (6 x 1 M uints, 25 MB) and a pool of cells allocated where a pixel lands (`[vgi2] capacity`
    524288 x 208 bytes = 109 MB): per cell 6 sides of 32 bytes (albedo, point, normal, sun visibility, light leaving, the cache),
    tagged with their world cell (toroidal slots re-used as the window moves).
  - Inject (at the combine): a quarter of the pixels a frame (2 x 2 jitter) write their side in every level (characters,
    dynamic-only voxels, are skipped).
  - Update (at the combine): 32768 pool cells a frame, round-robin, a thread per side. The sun comes from the game's shadow
    cascades at the side's point (kept when out of them, traced through the voxels when never in them); lamps from the lamp
    memory (shadow rays through the voxels); 4 cosine rays through the voxel world (bricks on levels 0-1, the start cell
    skipped as in V0). A hit brings the light leaving the side it hit, an escape the sky's radiance (the probes'
    deconvolution). World-space blend, tau 1.5 s.
  - Apply (at Fox's ambient pass): ambient cube by the pixel's normal, trilinear over the 8 nearest cells; drawn over Fox's
    ambient with its coverage (probe GI's blend); the combine's probe row takes the screen-space AO and the old bounce off it.
  - Bricks come on with it (`pg_bricks_on`).
- **Guards found with the GPU harness** (`tests/emu/vgi2_emu.cpp`, `tools/vgi2_check.py`, snapshot `20261025_151836`, the game's
  own voxel world + bricks, no shadow map):
  - **The game's voxel world held only 44 % of the visible surfaces** (33 % within 8 m, 81 % beyond 25 m; the house in front
    of the camera absent). Rays leaving its room through walls it lacks lit the doorway 69x the game's ambient. Now the rays
    also stop at the per-frame layer, and a pixel takes our light only where its surface is in the voxel world (one of the 8
    cells it reads is occupied). With that the doorway and the missing wall keep the game's ambient, and the cache covers
    41 % of that frame at 1.10x the game's ambient (0.71-1.38).
  - Without the start-cell skip, rays from bumpy ground began inside its own 6 cm pieces: black streaks. Fixed (V0's rule).
  - Harness GPU times on the laptop, 1440p, 7260 cells: inject 0.44 ms, update 1.0 ms, apply 0.8 ms. fxc 0.1 / 3.6 / 0.1 s.
    No NaN.
- **Menu:** Light > Global Illumination: OFF / VOXEL / SCREEN / VOXEL 2 (`[ui] bounce_light` 3, `[vgi2] enable`
  menu-saved). Status line and views (its light alone / on grey) in the developer tools; safe defaults turn it off. A log line
  every 30 s gives the pool's fill and the voxel world's census (draws in, to the per-frame layer, instanced, tessellated,
  skipped for no voxel GS, no scene copy). Built (/WX), deployed 2026-10-26 12:26.
- **Not yet:** tested in game. At Mother Base everything is per-frame: the game's ambient stays (V1). Surfaces never seen are
  grey. No cloud shadow on the cache's sun. **The next step is the voxel world's completeness** (why whole buildings are
  missing), from the census line of the human's test and the voxel debug view (green = the surface is in the world, red = a
  hole).

---

## ADR-0067 — Ocean v2: the GodotOceanWaves port replaces our FFT ocean (ours archived, ocean_model = 0)

**Status:** ACCEPTED 2026-10-25 (human, after the ocean lab: "That looks much better than what we had and what I wanted!");
in the game 330b319, deployed 2026-10-25, NEEDS TEST at Mother Base. Supersedes ADR-0031's ocean surface (the previous sea stays,
archived: `[water] ocean_model = 0`, Water > Sea > Previous sea). Rivers (ADR-0037) are untouched.

**Context:** human 2026-10-25: our ocean "doesn't look that 3D, even the original water looks more 3D" and "looks or behaves
nothing like Sea of Thieves" -> an ocean lab (`tests/ocean_lab.cpp`, `tests\run_ocean_lab.bat`) running the game's own sea with
every setting a slider; spectrum shape controls (octaves, peak wavelength) and a sea-look pass (crest glow, Stokes crests) did
not get there ("massive teal blobs with no shape"); then "Lets discard our ocean water and try this implementation:
github.com/2Retr0/GodotOceanWaves" (MIT).

**Decision:** port GodotOceanWaves as faithfully as HLSL allows and make it the sea.
- Simulation (`src/shaders/custom/ocean2_waves_cs.hlsl`, driven by `src/plugin/mgsvcs_ocean2.h` like its wave_generator.gd):
  TMA spectrum x Hasselmann / flat spread with swell and detail, per-cascade full spectra (88 / 57 / 16 m from the demo + our
  1 km far swell), Stockham FFT, foam grown / decayed in place. HLSL-only fixes: tanh clamped (overflows to NaN past ~44),
  atan2(0, 0) guarded (NaN at k = 0) - one NaN spreads through the whole FFT.
- Why it looks better (measured in the lab): small overlapping tiles, each a full spectrum with its own wind, give steep
  separate waves (Hs 6-8 m at the demo values vs ~2 m that JONSWAP gives those winds), whitecaps that build and fade.
- Far field (ours; the port flattens the sea past 150 m and hides it in fog at 200-350 m, Mother Base has no such fog):
  mipmapped displacement / normal maps, displacement full to waves_to / 2 then gone at waves_to (4 km), the mip of the grid's
  vertex spacing, normals from the hardware mips with roughness raised by the mip level. waves_to = 0 = the original.
- Lit by the game (`src/shaders/custom/ocean2_ps.hlsl`): the port's surface and Atlas light (GDC 2019) with Fox's sun (Godot's
  energy x pi -> Fox's sun colour x pi), the sun pass's shadow at the wave's rest position, sky light from our sky map, our
  reflection chain (SSR -> voxel world -> sky) x Godot's environment BRDF, contact foam from Fox's depth at the legs, Fox's
  fog / tone curve / soft edge. Geometry: our polar grid (`ocean2_grid_vs.hlsl`, the same draw as before).
- The previous FFT still runs (the leg caustics in the combine and the spray read it); its interaction field does not.

**Verification:** the lab renders the port with Godot's environment (sky panorama, fog, Filmic + BCS) and, model 'v2 with the
game's shaders', the game's VS / PS on the v2 waves under the lab's Fox stand-in; shader compiles timed (PS 2.1 s); the
staged set built alone in a temp worktree. Not yet seen in the game.

**Consequences / next:** in-game test at Mother Base (sun / sky / reflection strengths are the human's to set: Water > Sea);
then tiling (the 88 m tile repeats from the deck), waves reacting to the legs (an interaction sim), the port's sea mist and
spray, cost (wave sim 1-4 ms on the 4060 Laptop: update rate / smaller maps per preset), wave height vs Fox's physics.

## ADR-0066 — Screen-space GI v2: one screen-space bounce + occlusion pass in the style of McFly's RTGI, the game's ambient off screen

**Status:** PROPOSED 2026-10-25; plan `analysis/ssgi_v2_plan.md`; S0 offline done, partly passed (amendment 1: bitmask + adaptive AO, main median 38 % placed vs today's 25 %); S1 DEPLOYED 2026-10-25 19:15, off by default, camera motion only (amendment 2); human: "Looks good" (amendment 3); Light > Global Illumination: SCREEN, off by default, deployed 20:21 (amendment 4). Human 2026-10-26: "isnt working that well": tuning stopped, ADR-0068 takes over (amendment 5). Supersedes ADR-0064 (probe
GI, archived, amendment 15) as the direction for indirect light; a path-traced version is a later, separate ADR.

**Context:** human 2026-10-25, after the probe GI tests: "Is nto working propelrly (check last captures). Lets instead just have a
screenspace solution like mcflypg and in the future we work on a path tracing version. For off screen we rely on vanilla."
Today: SSILVB (SSRT3 port of the 2023 visibility-bitmask method) without temporal gathering, 1.4-3.1 % of the GI target; the
visible bounce is the voxel GI; the darkness is two stacked AOs (x 0.36 in the Mother Base alley). Truth there: vanilla 1.89x,
today's mix 1.38x. Screen-only offline (2026-10-24 rooms): 33-36 % placed, 27-31 % of pixels change > 3 % with a third off
screen (the accepted price of "off screen = vanilla").

**Decision (proposed):** the bitmask march with per-frame rotation + reprojected history (Fox's previous matrices + velocity
target), reach ~15 m, light at hits = this frame's diffuse x albedo + last frame's bounce; ambient = Fox x T + B (T = open
share = the one AO, B = bounce); edge-aware filter; voxel GI / near field off in this mode; NOW TESTING, off by default. S0
offline in `tests/emu/gi_emu.cpp` against the path tracer on the 7 traced snapshots (also a stochastic-ray variant), S1 in game
with the flicker and cost gates, S2 the human's tuning.

**Consequences:** stable, cheap, no voxel world needed; the light changes when things leave the screen (accepted); thin objects
and missing motion vectors are the known risks. McFly's RTGI is closed source: nothing is copied, only published methods.

### Amendment 1 (2026-10-25): S0 offline results

Human: "Approved: run S0 offline ...". `tools/ssgi_v2_s0.py` + `tests/emu/ssgi_v2_emu.cpp` / `ssgi_v2_cs.hlsl` on the 12 traced
snapshots (main six 2026-10-23..25: Mother Base alley, two rooms, tent, open ground, tower; six older 10-18..20), scored like
the probe tests (placed = pixels within 25 % of the path tracer's ambient after 9 x 9 boxes).
- **Plain rule (Fox x T + B), physically normalised:** bitmask A0 (today's 4 slices / 5 m budget) main median 30.6 % placed,
  level 1.49x; gathered A1 (32 slices, 15 m) 25.6 %, 1.59x; rays B1 (64 rays, 15 m) 26.4 %, 1.54x; today (as shown) 24.7 %,
  1.59x; vanilla 23.5 %, 1.65x. Outdoors the plain rule wins (tent / open / tower 44 / 65 / 67 % vs today 25 / 35 / 2 %);
  covered and indoors it loses (alley 17 % vs 38 %, rooms 8 / 9 % vs 22 / 24 %, levels 1.7-2.7x).
- **Why:** the screen sees about twice the true open sky (alley: open share 0.80 vs the truth's sky visibility 0.37; 0.44 vs
  0.21 in the alley centre): what blocks the sky off screen (stacked containers above the frame, the ceiling right above the
  near floor) counts as open, and Fox's fill there is 1.9x (alley) to 3.7x (rooms) the truth. The bounce the screen does see is
  about right (alley centre 0.021 vs the truth's 0.025). Today's look is darker indoors only through two stacked AOs.
- **Adaptive AO (one setting for every scene):** ambient = Fox x T^(1 + c (1 - T)) + B with c = 3: main median 38.4 % placed,
  level 1.13x (today 24.7 %, 1.59x); per scene alley 26 % (today 38), rooms 22 / 25 % (today 21 / 24), tent / open / tower 51 /
  50 / 51 % (today 25 / 35 / 2); older six 49.1 % (vanilla 35.0 %). Fixed curves (k = 2-3) trade outdoor for indoor; a global
  dimming of Fox's fill never won; bounce x 2 did not help with c = 3.
- **Bitmask over rays:** same accuracy or better, and 2-3x less per-frame noise (4 directions a frame, no history: bitmask 13-56
  % of the pixels change > 3 %, rays 50-78 %): both need history in S1; bitmask chosen. A longer reach (15 m) did not help.
- **Off screen (left third blanked):** 2-41 % of the remaining pixels change > 3 % (rooms 35 %, alley 29 %, outdoors 2-22 %),
  about today's screen GI (27-31 % in the rooms, 2026-10-24).
- **Cost (emulator, NOT representative):** 25-97 ms a pass at 1440p (float32 inputs, a 32-sector weight loop per sample); S1
  needs the cheap path (prefix sums or uniform sector weights, half-float inputs) and measures in game.
- Gate: level better than today in 5 of 6 main scenes, placed better in 3 (outdoors), equal in 2 (rooms), worse in 1 (alley);
  off-screen change about today's: PARTLY PASSED. Indoors stays ~1.3-1.4x too bright and flat (better than today's 1.5-1.7x),
  the dark room with window light of the truth cannot come from the screen alone.

### Amendment 2 (2026-10-25): S1 built (in game, off by default)

Human: "Yes: build S1 in game (bitmask + adaptive AO Fox x T^(1+3(1-T)) + bounce, history with motion vectors, off by default
under NOW TESTING), then deploy so I can test."
- `src/shaders/custom/ssgi2_cs.hlsl` (SSGI2_GATHER / _TEMPORAL / _FILTER) + `src/plugin/mgsvcs_ssgi2.h`, at the lighting combine
  in place of SSILVB (gi_draw): gather = the bitmask march (5 m, 20 steps, 4 slices a frame with a new rotation every frame,
  thickness 1 m), sector measure in closed form (GTAO's slice integral of cos x |sin|), light at hits = albedo x (diffuse light
  with the ambient there swapped for last frame's result; the ambient copied at Fox's ambient pass, `ss2_amb_copy`); history =
  camera reprojection from last frame's cPSScene rows 8-10 / 21 / 28, kept where the depth agrees (3 % + 5 cm), blend
  max(1 / frames, 1 - exp(-dt / tau)), tau 0.25 s moving / 1.5 s still, cap 16 / 64 frames, reset on a > 3 m jump; filter =
  5 x 5 depth / normal guided; output at t14: rgb bounce, a = 1 - T^(1 + 3 (1 - T)); the combine set to that AO alone (source 1,
  strength 1, no voxel-AO share); vg_run skips its bounce gather + blur (`g_ss2Ran`), its reflections stay.
- **Motion vectors: the camera's only.** Fox's object velocity is not used yet: moving characters / vehicles fail the depth test
  and use the current frame (a little noisier on them).
- **Offline check of the exact passes** (`tests/emu/ssgi2_emu.cpp`, `tools/ssgi2_s1_check.py`, camera still, 64 frames): main six
  median 35.7 % placed, level 0.93x (today 24.7 %, 1.59x); frame-to-frame change > 3 % on 0.05-0.56 % of the pixels (median
  0.22 %; the open-ground scene 0.56 %, over the 0.5 % gate); no NaN. (The six RT-era snapshots replace Fox's ambient in their
  AMB_OURS buffer, so their S1 replay is not meaningful.)
- **Cost (emulator, float32 inputs, room scene, NVIDIA GPU):** gather 62.6 ms (50.5 without the ambient swap), history 0.16 ms,
  filter 2.3 ms; today's SSILVB in the same emulator on the same GPU 78.7 ms (alley 42 vs ours 20, tower 15 vs 6): about
  today's cost or less. A 96-frame run read 279 ms on its last frame (LIKELY the laptop throttling under sustained load).
- Menu: Developer tools > NOW TESTING > "Screen-space GI v2 (ADR-0066)", `[ssgi2] enable = 0` (menu-saved, deploy.py
  MENU_SAVED_KEYS); the safe-defaults button switches it off; GPU time under Performance > Indirect light (GI). fxc: gather
  0.32 s, temporal 0.08 s, filter 0.36 s. Built (/WX). Deployed 2026-10-25 19:15 with the game closed (the Water session
  confirmed its uncommitted ocean edits are game-neutral first). Not yet seen in game.

### Amendment 3 (2026-10-25): first in-game look: "Looks good"

Human, after the 19:15 deploy: "Looks good". Log of that session: v2 compiled and ran (1280 x 720, the ambient copy worked); no
device loss, no errors; the INI was saved with `[ssgi2] enable = 0`. The photo-mode flicker meter read 15-55 % of the pixels
changing > 3 % a frame early in the session and 2-15 % later (this morning's readings elsewhere: ~0.5 %); the log does not say
whether v2 was on at those moments, and drifting clouds / water count too (NOT attributed). Next per the plan: S2 (tuning, then
the Light menu's Global Illumination choice), object motion for moving characters.

### Amendment 4 (2026-10-25): in the Light menu as a Global Illumination choice (off by default), deployed

Human: "Yes: move screen-space GI v2 into the Light menu as the Global Illumination choice (keep today's GI selectable), still
off by default." Light > Global Illumination is now OFF / VOXEL (today's GI: the voxel GI + SSILVB; saved value 1, as before)
/ SCREEN (v2: `g_giLive` + `g_ss2Enable`), `[ui] bounce_light` 0 / 1 / 2; the ENHANCED preset still picks VOXEL; SCREEN is
offered only while v2 can run, and the row's help box shows v2's waiting reason. The NOW TESTING checkbox is replaced by a
status line pointing there (one owner). Built (/WX), deployed 2026-10-25 20:21 with the game closed (only Water-lab files had
changed since 19:15, none of them deployed).

### Amendment 5 (2026-10-26): the human's verdict, tuning stops

Human: "The new ssgi isnt working that well, we should focus on improving the voxel instead". VERIFIED (snapshot
`20261025_232445`, taken with SCREEN running): the Mother Base container alley reads much darker than the game's own frame.
S2 (tuning) and object motion vectors are dropped; ADR-0068 (voxel GI v2) takes over. SCREEN stays in the Light menu, off by
default, until the human decides; proposed: Developer tools > archived (keep old work), its bitmask AO kept as the candidate
contact AO of ADR-0068.

---

## ADR-0065 — Procedural grass of our own, anchored to Fox's grass: blade clumps, true G-buffer values, stepping and water, shadows, motion vectors, cost per preset

**Status:** ARCHIVED 2026-10-25 (human: "Archive this for now, maybe in the future we can continue but not now"): off by default, out of the end-user menu, developer tools > "Archived: grass"; code, offline test and research kept. Was: proposed 2026-10-25. The human: "Should we create new procedural grass as well, so it can be pbr, have the
correct animations when stepping or on water, and all other things?", then "write the design (ADR) for our own procedural
grass anchored to Fox's grass ... Then the offline prototype". G0 (offline prototype) run 2026-10-25: built, Fox-exact
with everything off, cost within the proposed gates, look verdict pending (amendment 1). G1 (amendment 5) BUILT + DEPLOYED 2026-10-25
12:59: `[grass] mode = 0` by default, WORLD > Grass (WIP); NEEDS TEST.
**Date:** 2026-10-25
**Phase:** 8 (world extras). Builds on the grass placement recon and the ground field (`analysis/grass_placement_recon.md`).

### Context

- **Where Fox's grass comes from (VERIFIED, FINDINGS "Grass copies"):**
  - The CPU refills one 1 MiB instance buffer every frame (`Map(WRITE_DISCARD)` at frame start) from fixed positions, in 128 m blocks.
  - Every copy is 64 B: a 3 x 4 world matrix, a sway phase, and a per-copy fade, the alpha-test input written each frame.
  - Copies sit in patches about 1.7 m apart. Each is a flat card of 4-170 triangles, alpha-tested against an 8 x 8 screen dither.
- **What Fox's grass lacks (VERIFIED):**
  - It is not in the sun-shadow pass, the depth pre-pass or the object-velocity pass, so it casts no shadow and gives temporal AA no motion.
  - It writes translucency 0 (RT2.w), although material class 43 has a translucency scale of 0.7, so it never glows backlit.
  - Its normals are the card's.
  - It stands in water: 22.5 % of the copies in africa_water.
- **Ground field + placement rules (built offline 2026-10-25, recon section 5):**
  - Per world metre round the camera, the field says wet / harsh / track / under water.
  - Ports of Fox's grass VS / PS and terrain PS read it, and are exact with the rules off.
- **Stealth (HYPOTHESIS, unverified):** the game decides "hidden in grass" from its own data, not from these GPU copies. That
  data is unknown to us, so grass must stay where Fox has it, or the picture lies to the player.
- **What exists to build on:**
  - the grass VS swap path (ADR-0051: Fox's grass VS replaced at its draws; the swap ran in game);
  - the footprint contact map, including "contact from below": Fox's velocity-pass bodies seen from under the ground, which
    finds boot soles (ADR-0043 amendment 6);
  - the river v3 terrain copy and flow field (ADR-0037);
  - the road mask from above (ADR-0054);
  - our sun-shadow work (ADR-0056 T1, ADR-0061).
- **Reference:** Ghost of Tsushima's procedural grass (GDC 2021, "Procedural Grass in 'Ghost of Tsushima'", Eric Wohllaib).
  - Blades are generated on the GPU in tiles, each blade a curved strip with a few segments.
  - Blades are widened with distance, and clumps share a direction.
  - One wind field moves the blades.
  - Exact numbers are not quoted here (LIKELY, from memory of the talk).

### Decision

1. **Anchor: one clump per Fox copy.**
   - Our grass draws only where Fox drew a copy, inside a disc of about the copy's spacing (0.8 m).
   - Copies the placement rules drop (in water, harsh ground, tracks, dry thinning) get no clump.
   - Fox's buffer stays the truth for "where grass is". Nothing is added outside Fox's patches.
2. **Geometry: blades from the vertex id, no new buffers.**
   - At each Fox grass draw, the plugin issues our draw instead: the same instance stream (Fox's 64 B copies, slot 3, per instance) and no vertex buffer.
   - It draws `DrawInstanced(blades x vertices per blade, copies)`. The VS rebuilds blade b, vertex v from `SV_VertexID`.
   - Each blade is a tapered, curved strip of S segments: 2 triangles per segment, 1 at the tip.
   - Height, width, lean, yaw and curve come from a hash of the copy's root (bit-identical every frame, so nothing flickers).
   - The copy's size comes from the ground-field rules.
   - Blades widen to at least about 1 pixel with distance; the blade count falls with distance.
   - Past a cutoff, Fox's own card is drawn (with the placement rules) instead of blades.
   - Colour: the mean of Fox's card texture (its opaque texels, at a low mip) sets each mesh's base hue, so the game's palette is kept. The ground field (wet / dry) and per-blade variation sit on top.
3. **True G-buffer values (Fox's lighting, our inputs).** Our pixel shader writes Fox's three targets:
   - RT0: albedo with a root-to-tip gradient (root darker, tip bleached by dryness).
   - RT1: a rounded normal across the blade's width (not the flat card), flipped to the viewer's side.
   - RT2: roughness and specular per blade, class 43, and real translucency, highest near the thin tip. Fox's sun term and our Lighting v1 then light it as foliage, backlit glow included.
   - Sky-reflection strength (RT1.w) falls towards the root (occlusion inside the tuft).
   - There is no alpha test, so the dither dots of Fox's cards are gone.
4. **Stepping:** blades bend away from what presses them.
   - The signal is "contact from below": bodies seen from under the ground, a reliable boot / body / hoof footprint. It is not the screen-space trample that failed in ADR-0051 (bushes pressed grass).
   - Pressed cells recover over seconds. The bend is a rotation about the blade root, so blade length is kept.
5. **Water:**
   - Copies under water become reeds only where it is shallow (rules as built).
   - Reeds lean downstream from the river v3 flow field and sway with it.
   - The submerged part is darker and smoother (wet G-buffer values).
6. **Motion vectors:**
   - Our blades also draw into Fox's object-velocity pass: stencil 1 plus the velocity target.
   - Previous positions come from last frame's wind time and bend field, so the anti-aliasing (DLAA) gets real motion and stops smearing swaying grass.
7. **Shadows:**
   - Our blades draw into the near sun-shadow cascades: depth only, the same VS with the cascade's matrix, inserted with Fox's shadow draws.
   - Far grass keeps the contact / screen-space shadows (ADR-0061).
   - The receiver translucency scaling (foliage 0.35, FINDINGS "Bend contact shadows") keeps grass shadows light.
8. **Presets** (one WORLD > Grass row; defaults OFF; the cost gates are measured on the RTX 4060 Laptop, our measuring tool and not the target):

   | preset | what | gate (GPU, grass only) |
   |---|---|---|
   | OFF | Fox's grass | 0 |
   | PLACED | Fox's cards + ground-field rules (built offline) | <= 0.2 ms |
   | BLADES | blades to 20 m, cards beyond, no shadow, motion vectors | <= 1.0 ms |
   | HIGH | blades to 35 m, near-cascade shadows, stepping, water | <= 2.0 ms |
   | ULTRA | blades to 50 m, denser clumps | <= 3.5 ms |

   The gates are proposals until G0 measures the real cost; the human sets them.
9. **One layer at a time:** each stage is its own switch, off by default, A/B'd alone. Fox's grass is one setting away.

### Stages and gates

- **G0 (offline, now):** in the africa_water G-buffer replay, blades replace Fox's grass draws within the cutoff; Fox's cards with the rules show beyond it.
  - Gates: the replay with everything off is still Fox-exact; GPU time of the grass draws is measured (timestamp queries) against Fox's; lit before / after images for the human's verdict.
- **G1 (in game):** the draw swap behind the BLADES switch (off), using the ground field built in the plugin. Human A/B.
- **G2 stepping.** **G3 water.** **G4 motion vectors.** **G5 shadows.** **G6 presets and LOD**, with the measured gates.
- Each in-game stage needs the human's look verdict before the next.

### Consequences and risks

- **Fox stays the truth for where grass is.** Our grass is a better picture of Fox's grass, not more of it. Density can still rise inside Fox's patches (more blades per clump).
- **Pop at the blade / card cutoff** until a cross-fade exists (G6): the cards' dither could fade them in.
- **Cost scales with blades.** The far field stays Fox's cards.
- **Thin blades alias.** The pixel-width clamp and distance LOD handle it; without motion vectors (before G4) the anti-aliasing may smear moving blades, as it does Fox's grass today.
- **Lighting changes for grass** (translucency, rounded normals). Fox's lighting must be A/B'd against Fox's grass in day, dusk and night.
- **Risky unknowns to settle in G1 recon:**
  - whether the swap can skip Fox's draw on its deferred context (the ADR-0051 path suggests yes);
  - the cascade matrices for G5;
  - whether the stealth data really ignores the GPU copies.

### Amendment 1 — G0 offline prototype (2026-10-25, `tests\emu\run_grass_place_emu.bat`, africa_water G-buffer pass)

What was built:
- `src/shaders/custom/grass_blades.hlsl`:
  - `vs_blade`: straight from Fox's stream, the slow baseline;
  - `cs_compact` + `vs_blade_list`: one compaction pass and one indirect draw per frame;
  - `ps_blade`;
  - `cs_mean`: the mean colour of a grass texture's opaque texels.
- `common/grass_place.hlsli` now holds the per-copy rules (`GpCopyScale`) and the grass colour (`GpGrassColour`), shared by the card port and the blades.
- Frame B of the emulator: Fox's cards (with the rules) beyond the cutoff (`gp5.w`), blades nearer.

**Design change — one pass per frame, not one per Fox draw (VERIFIED, timing):**
- Per-draw compaction (67 compute passes, each followed by a dependent indirect draw) cost 2.2 ms for 6 clumps. Nearly all of it was GPU wait between each compute pass and its draw.
- One compaction over every grass copy of the frame, then one indirect draw, costs 0.08 ms. A range table carries each Fox draw's buffer range, mesh colour, card height and wind.
- In game: the plugin collects the grass draws' ranges as Fox records them, and issues the one pass after the last grass draw.
- The blade rules now run once per copy in the compute pass, not once per vertex. The slow baseline that ran every vertex for every copy cost 5-7 ms.

**Timing method (VERIFIED):**
- Each variant is recorded once into a deferred-context command list, and only its execution is timed. Timestamps around single draws in the emulator had counted the emulator's own CPU work: Fox's cards then read 1.5-2 ms instead of 0.6.
- This is the RTX 4060 Laptop, our measuring tool, not the target. The draws run over finished frames, so early depth rejection differs from the real frame.

| blade cutoff | clumps (64 blades) | blade pass | Fox's cards beyond | total | Fox's grass, same run |
|---|---|---|---|---|---|
| 20 m (BLADES) | 6 | 0.09 ms | 0.66 ms | 0.74 ms | 0.67 ms |
| 35 m (HIGH) | 80 | 0.21 ms | 0.43 ms | 0.64 ms | 0.64 ms |
| 50 m (ULTRA) | 125 | 0.26 ms | 0.31 ms | 0.57 ms | 0.52 ms |

- The cards with the rules cost the same as Fox's own cards.
- The blade pass costs about 2 ms per 1000 clumps (0.26 ms / 125). This frame has little grass near the camera (it stands in a channel), so a dense meadow needs its own measurement before the gates are set.

Look (the agent's eye, lit preview: Fox's dominant light, no shadows; the human's verdict pending):
- The first try (32 blades of 2 cm, normals from the blade faces) gave dark, sparse sticks.
- Now: 64 blades of 3 cm in a 0.85 m disc (Fox's copies are about 1.7 m apart); fewer but wider blades with distance; droop 0.6; lean up to 0.35 rad.
- Normals bend 80 % towards the copy's up, a shortcut that lights the grass as a canopy, as Fox's card VS leans its normal up.
- Base colour = the texture mean x 1.2 (chosen from three settings: it matches the brightness of Fox's grass).
- It reads as clumps of drooping wild grass and standing reeds at the water's edge, not flat cards.
- Not checked: the backlit translucency (RT2.w) under Fox's real lighting, which the preview ignores.

Next: the human's verdict on the images. Then G1 (in game, BLADES switch off by default), whose recon settles the deferred-context draw swap.

### Amendment 2 — real species instead of one generic grass (2026-10-25)

**Human verdict on amendment 1:** "Not really - it looks too generic grass and equal all around, with no diversity in size, and shape. Research what type of grass those locations have and do it".

**Research** (`analysis/africa_grass_species.md`, with sources):
- The map is the Angola–Zaire border region (fan sources: modelled on Katanga). Its real belt is the Congolian forest–savanna mosaic.
- **Savanna:** Hyparrhenia (thatching / red grass), Andropogon (*A. schirensis*), Loudetia (*L. simplex*, dominant on wet drainage lines).
- **Disturbed ground:** Imperata (cogon).
- **River swamps (Cuanza, Luando):** papyrus, Phragmites mauritianus, Typha capensis.
- The plants' sizes, leaf widths and head shapes come from the floras (Kew GrassBase, Naturalis Grasses of Africa, SANBI, PROTA).

**Decision:**
- Each Fox copy becomes one species from a table: 7 rows of 11 x float4, data, not code.
- The compute pass picks the species from the ground field: water depth for papyrus / Typha / Phragmites; a liked wetness and its width; tolerance of harsh ground; a liking of tracks. Each species also has its own slow "stand" noise, so stands form (papyrus is near-pure in nature) instead of a salt-and-pepper mix.
- A clump has a budget of 224 elements. Each element is a leaf, a stem or one ray of a stem's head, built in the VS from `SV_VertexID`:
  - leaves rise from 1-4 tuft crowns and arch outwards; a share spread over the stand as short undergrowth; on reeds, a share borne along the canes;
  - stems carry heads of the species' kind: Hyparrhenia's red-brown drooping racemes, Andropogon's V of two racemes, Loudetia's awned panicle, Imperata's white upright plume, Phragmites' drooping plume, papyrus' umbrella of rays, Typha's brown spike.
- Sizes vary per clump (+-25-35 %) and per element.
- Thin elements widen with distance beyond 12 m, at least 1.5 pixels (1-pixel strips broke into dashes).
- Colours: leaf, dry, stem and head colours per species; the ground's dryness moves leaves to the species' own dry colour (Hyparrhenia tawny-red, Loudetia straw).
- The texture-mean colour of amendment 1 is dropped.

**Result (offline, africa_water, plants within 50 m):**
- The frame stands in a flooded channel. The clumps became Loudetia 58, papyrus 41, Phragmites 30, Typha 7, Imperata 4: a papyrus / reed margin at the water, short awned Loudetia tufts and Imperata on the flat.
- With a test switch that takes 0.5 wetness off the land (`drytest`; this frame has no dry ground near), Hyparrhenia takes the land (95 clumps): tall tussocks with red-brown heads.
- A debug switch (`debug`) paints each species a flat colour; it found that the "sparse bank" was reeds and papyrus, not Loudetia.
- Rules off: still Fox-exact (0 px).
- Cost (command-list timing, laptop): plants 0.16 ms for 140 clumps (659 k vertices run), Fox's cards beyond 50 m with the rules 0.10 ms. This run's Fox grass took 0.12 ms: the GPU clocks differ from amendment 1's runs, so compare within a run only.

**Not done / limits:**
- Only Africa has a species table. Afghanistan needs its own (steppe grasses), chosen by the map, as the terrain layer table already does.
- Echinochloa floating mats are not modelled.
- Ground between bunchgrass tufts stays visible. That is realistic for savanna, but less lush than Fox's painted cards.
- The look is pending the human's verdict.

### Amendment 3 — lush: Fox's cards stay as the ground cover under our plants (2026-10-25)

**Human:** "I like the idea, but the goal is to have more lush foliage to create a more realistic look, like mgs delta."

**Measured (grass pixels, G-buffer class 43, in the left-bank box of africa_water):**

| frame | grass cover |
|---|---|
| Fox's cards | 42.2 % |
| Fox's cards + placement rules | 50.6 % |
| our species, amendment 2 | 30.2 % |
| our species, denser (448-element budget, 120-320 leaves, 1 m stands, more undergrowth, few copies dropped) | 36.2 % |
| **our species over Fox's cards (with the rules)** | **52.7 %** |

- The species pass alone was sparser than Fox. The bank here is mostly reeds and papyrus, stemmy by nature.
- Denser plants alone do not close the gap.

**Decision:**
- Two layers, as lush game foliage is built:
  - Fox's cards, with the ground-field placement and colour rules, stay everywhere as the continuous ground cover;
  - our species plants stand in it for height, shape and variety.
- Plants-only stays a switch (`under=0`).
- Placement keeps more copies: dry ground keeps 85 % (was 45 %), harsh ground thins 40 % (was 70 %).

**Cost:**
- In one run, the denser plants took 0.34 ms against Fox's cards at 0.13 ms (Fox's cards beyond 50 m with the rules: 0.11 ms).
- In the under-layer run the GPU clocks were lower: plants 2.07 ms, cards everywhere 0.94 ms, Fox's grass 0.68 ms.
- So the plants are about 2.6-3x Fox's card pass. The gates need a measurement on fixed clocks.

**Next:**
- Near the camera, Fox's flat cards show among our plants. Fading the cards out within ~8 m, where our plants are densest, is the obvious step.
- Things MGS Delta's look leans on that are still missing: broadleaf undergrowth (forbs, ferns, shrubs), shade inside the foliage (AO, contact shadows: the existing passes), and wind gusts.

### Amendment 4 — broadleaf undergrowth, and Fox's cards fade out near the camera (2026-10-25, offline)

**Human:** "add broadleaf undergrowth (forbs, ferns, low shrubs) and fade Fox's flat cards out near the camera where our plants are densest, still offline."

**Research** (`analysis/africa_grass_species.md`, "Broadleaf undergrowth", with sources):
- Aframomum (wild ginger): giant herbs by rivers and streams and in clearings; leafy shoots 1.5–4 m.
- Bracken (*Pteridium aquilinum* subsp. *centrali-africanum*): open, disturbed, burnt ground; fronds about 80 x 45 cm.
- Angola's geoxylic suffrutices (Parinari, Syzygium, Cryptosepalum): low woody shoots, co-dominant with the grasses in the grasslands.
- A swamp fern was not confirmed for the area; forbs such as Commelina were not researched. Neither is modelled.

**Decision (`grass_blades.hlsl`, species table now 13 x float4 per row):**
- Shapes:
  - a leaf or ray can be a broad leaf: a narrow stalk, widest in the middle, a pointed tip;
  - rays can run down the top part of a stem, two-ranked in one plane: ginger leaves, fern pinnae, shrub leaves;
  - stems can arch (fern fronds).
- **Understory companion:**
  - The compaction pass also picks an understory plant per clump, by the same ground scoring, among the understory rows only.
  - A main species' share decides how many of its clumps get one: reeds 0.3, Loudetia 0.45, papyrus 0.
  - The companion draws in its own part of the element budget (112 of 512), with its own random numbers.
  - The near-list rule packs the Fox draw, the main species, the companion and whether there is one.
- **Fox's cards near the camera:**
  - The card port lowers the copy's fade (COLOR0.a) by a 4 → 10 m ramp (`gp6`), so Fox's own 8 x 8 dither dissolves the cards where our plants are densest.
  - It is only for cards under our plants: the cards-only frame (the PLACED preset) has no fade.

**Result (africa_water, plants within 50 m):**
- Companions: wild ginger 39 among the reeds, bracken 6.
- With the drier-land test: bracken 28, low shrubs 22, ginger 1.
- The species debug colours (now one per species) show the ginger mixed into the reed beds.
- Grass cover in the left-bank box: 52.9 % (52.7 % before; the understory stands among taller plants here).
- Rules off: still Fox-exact.
- Cost: plants 2.86 ms against Fox's cards at 0.89 ms in the same run (clocks low again). The plants are about 3.2x Fox's grass; 1.8 M vertices run for 169 clumps.
- **Not testable here:** the near fade. This frame has only 23 Fox copies within 20 m of the camera, all in the water, so the 4–10 m ramp touches almost nothing. It needs a frame with grass at the camera's feet.

### Amendment 5 — G1: in the game behind a switch, off by default (plan 2026-10-25)

**Human:** "Skip the new capture; plan G1 and put it in the game behind a switch, off by default, so I can judge it there."

**Recon (VERIFIED, `tools/rdc_cmdlist_map.py` on africa_water):**
- Fox's grass draws sit in their own command lists: EID 5765 (2 draws) and EID 5830 (65 of 99 draws).
- The terrain colour draws are a separate list (EID 7139, 208 draws).
- Fox may record these lists on parallel threads, so a draw inside the terrain list cannot know that the grass is done.
- On the immediate context, the lists run in order: grass first, then terrain.

**Design:** a new module, `src/plugin/mgsvcs_grass.h` (a new file, for the shared tree).

1. **Captures (its own, not gated by other features):**
   - at terrain depth draws: Fox's tile map, height atlas, cVSObject and cVSMaterial (as river v3 does);
   - at terrain colour draws: the weight / select / class textures and cPSMaterial (as the ground module does).
   - Twice a second at most.
2. **Ground field:**
   - Built on the immediate context: every 0.5 s, or when the camera moved 16 m.
   - Water levels come from river v3's river map (`g_waterRiverFlowSrv`: surface height per 0.5 m cell, tile-stamped) through a small CS. With the water's river features off there is no water information, and every copy is treated as land.
   - Tracks: none in G1.
3. **At each Fox grass draw (deferred context, inside the DLAA jitter scope):**
   - The card shaders (`ground_grass_vs` / `ps` with GRASS_PLACE) replace Fox's, with cGrassPlace, the field and its sampler bound; with plants on, the cards fade near the camera.
   - With plants on, the draw also records, in its own command list:
     - a GPU copy of its slice of Fox's instance buffer into a 4 MiB ring;
     - its wind rows (cVSMaterial rows 2-4) into a range ring;
     - (per list) the G-buffer targets, the viewport and a copy of its cVSScene, jittered when DLAA jitters.
   - The CPU keeps a per-context record: its ranges and where they went.
4. **FinishCommandList:** the record is sealed with the list.
5. **ExecuteCommandList (immediate):**
   - After a list with a record runs, the record is pending.
   - Before the first list without one runs (the terrain list), the plant pass runs: the range table is uploaded and the wind rows copied in, one compaction pass, one indirect draw into the recorded G-buffer targets, then ClearState.
   - The next list sets its own state.
6. **Switch:** `[grass] mode` = 0 OFF / 1 PLACED (Fox's cards with the rules) / 2 PLANTS (cards + our species).
   - WORLD > "Grass (WIP)" row, saved as `[ui] grass`, with `[grass] mode` kept in step.
   - Also `plant_range` (m, default 35) and `debug_species`.
   - Off by default. Plants only on the Africa map: the species table is Africa's, and Afghanistan is excluded by the terrain class table.
7. **Logs every 5 s:** grass draws seen, records, copies, near clumps, field builds, both eye positions (m_eyepos vs the view matrix's), and failures.

**Not in G1:**
- the ground's grass-layer recolour (it would have to be wired into the tessellation / POM paths, and the human runs tessellation);
- tracks;
- motion vectors and shadows (G4 / G5);
- stepping and water flow (G2 / G3).

**Rollback:** `[grass] mode = 0`, which is the default. With mode 0 nothing is hooked beyond a pointer compare per draw.

### Amendment 6 — G1 in-game results, then ARCHIVED (2026-10-25)

- 1st test: the plant draw went to the immediate context (uninitialised indirect arguments with Fox's state), giving device hung `887a0006`. The camera was read from CPU scene copies that exist only while snapshots are armed. Both fixed (FINDINGS "Grass G1 in game").
- 2nd test (15:14): runs clean.
  - A plant pass every frame; the field rebuilds as the camera moves.
  - PLANTS shows a reed bed with cattails on the far bank.
  - Open: near-camera blades too lime-bright, a few long leaves crossing the lens, no shadows, GPU cost not measured in game.
- **ARCHIVED by the human the same day.**
  - The WORLD menu row was removed; the switch is in the developer tools ("Archived: grass (ADR-0065 G1, paused)").
  - `[grass] mode = 0`; deploy no longer keeps the grass keys.
- **To resume:**
  - colour / brightness against Fox's grass near the camera, and fading leaves within ~1 m of the lens;
  - then G5 shadows, G4 motion vectors, G2 stepping, G3 water flow, G6 presets with a measured cost;
  - an Afghanistan species table; the terrain grass-layer recolour on the tessellation path; tracks.

---

## ADR-0064 — Probe GI: irradiance probes with visibility (DDGI) traced through our voxel world, the owner of indoor light

**Status:** proposed 2026-10-24; P0 (offline prototype, exact rays) done and passed; stability rules + gates added (amendment 1); stability-first profile (amendment 2: the human wants "stable with no artifacts"); P1 (rays through the voxel world) run offline, not passed (close on accuracy and noise, four gates missed), ACCEPTED by the human with the design changes of amendment 3; P2 (outdoors, offline) PASSED: 79-84 % placed vs today's 43-68 % (amendment 4); P3 (contact AO, offline): none on top of the probes (amendment 5); P4 build plan approved by the human (amendment 6, `analysis/probe_gi_p4_plan.md`); P4-0 offline done (amendment 7): the GPU trace matches the CPU, the sun memory passes, the trace costs ~8 ms per million rays on the laptop (4x the estimate), P4-0b (a cheaper trace, offline): 3.8-4.8 ms per million rays from ~8, target 3 not reached, cost accepted by the human (amendments 8-9); P4-1a (the voxel bricks) BUILT + DEPLOYED off by default 2026-10-25, untested in game (amendment 10); first visible version (probes + apply, hits lit by the voxel lighting's lit grid) DEPLOYED off by default 2026-10-25 10:48 (amendment 11); human's first look: "worse, like it's removing the GI"; sky radiance error found and fixed, redeployed 11:21 (amendment 12); at Mother Base the probes' voxel world was EMPTY (Fox's main mesh shaders take bone inputs, so the voxelizer files them as characters): the cause of the vanilla look, per-draw static test (same place + same current pose, 3 frames) DEPLOYED 14:33 behind step 1, untested (amendments 13-14). **ARCHIVED 2026-10-25 (amendment 15)**: superseded by ADR-0066 (screen-space GI v2). Human: "Is there a
better solution/technique? what do you suggest", then "write the probe GI plan as a proposed ADR and prototype it offline on my
room snapshots against the path tracer, scoring the dark corners too". Pointed at NVIDIA's RTXGI-DDGI ("Is this the one you
mentioned?"): yes, the same algorithm.
**Date:** 2026-10-24
**Phase:** 5 (lighting): the "Bounce" and "Sky light indoors" owners of ADR-0044's light budget.

### Context

- **Indoors today (VERIFIED, ADR-0029 amendment 2026-10-24):** the room is as bright as the path-traced truth with no GI of
  ours, but lit by the game's flat, neutral fill (3.8x the true bounce, p95/p50 2.0) where the truth is 50-62 % warm bounce
  with a strong falloff from the openings. Our voxel GI adds 60 % of the true bounce, lopsided and orange. No mix of the
  existing parts places more than 33 % of the room within 25 % of the truth.
- **Why the voxel GI goes wrong (VERIFIED, code):** its lit cells are 0.5 m at the finest (64 x 32 x 64 per level; shape cells
  0.25 m), about a wall's thickness, so a wall's sunlit outside and shaded inside share one cell; its sun visibility is traced
  through those cells; each pixel gathers with wide cones that read coarser levels still.
- **The technique:** DDGI, Majercik, Guertin, Nowrouzezahrai, McGuire 2019, "Dynamic Diffuse Global Illumination with
  Ray-Traced Irradiance Fields" (JCGT), and Majercik, Marrs, Spjut, McGuire 2021, "Scaling Probe-Based Real-Time Dynamic Global
  Illumination for Production" (JCGT: relocation, classification). Probes on a grid store irradiance and depth moments on
  octahedral maps; a surface blends its 8 probes with a Chebyshev visibility test, so a probe on the far side of a wall does
  not count (no leaks). It is low frequency by design and pairs with an AO for the small scale.
- **RTXGI-DDGI (NVIDIA's implementation) is not usable as code (LIKELY, its License.txt read 2026-10-24):** it needs
  hardware ray tracing (DXR / Vulkan RT; the game is D3D11 and ray tracing is archived, ADR-0060), and the NVIDIA RTX SDKs
  License forbids use that subjects it to licences requiring free redistribution and allows modifying only sample code. We
  implement from the papers.

### Decision

Probe GI as one system that owns the light arriving indoors (sky through openings + bounce), on the voxel world we have:

- **Probes:** a 1 m grid round the camera (with coarser cascades farther out: 2 m, 4 m), scrolling with the camera as the
  voxel levels do; relocation (a probe inside geometry moves out through the nearest back face, one too near a surface moves
  away; offsets within 0.45 of the spacing) and classification (a probe still inside stays off).
- **Rays:** traced in software through the voxel density (0.25 m shape cells near, coarser levels far), a few dozen rays per
  probe per frame, blended into the probe over frames in world space (DDGI's hysteresis). That gives the probe thousands of
  rays (P0: 4096 needed) with no screen-space ghosting; a lighting change takes a fraction of a second to settle.
- **What a ray brings back:** a miss = Fox's sky for that direction; a hit = the surface's albedo (the voxel world's surface
  memory) x (direct sun + lamps + the probes' own light at the hit for the next bounce). The sun at a hit is tested against the
  game's own shadow map where the hit is inside it, so light enters a room exactly where the game draws its sun patches;
  outside the shadow map the voxel trace.
- **At the combine:** each pixel's probe light (sky + bounce) takes the place of the game's ambient where the probe volume
  covers it, fading to the game's ambient at the volume's edge; a short-range contact AO on top (redesigned: P0 shows the
  current AO double counts with probes).
- **Menu:** Light > Global Illumination gets PROBES next to today's (screen + voxel) and OFF; NOW TESTING first, off by
  default; today's GI kept selectable (keep old work).

### Build order and gates

0. **P0 — offline prototype, exact rays. DONE 2026-10-24, PASSED.** `tests/ref/ref_trace.cpp` `REF_PROBES=<m>` (probe mode:
   the same scene, sun, sky and albedos as the truth; 4 passes = 5 bounces), `tools/gi_probe_score.py`. Gate: >= 60 % of the
   room within 25 % of the truth. Results, the two room snapshots (truth vs itself: 94-95 %):

   | | today | probes 1 m, relocation, 4096 rays |
   |---|---|---|
   | placed (room) | 21.7 / 24.7 % | **64.5 / 65.1 %** |
   | mean abs log2 (5 x 5) | 1.09 / 0.89 | **0.36 / 0.36** |
   | level | 1.73 / 1.48 | **0.93 / 0.94** |
   | colour r/g, b/g (truth 1.19, 0.91 / 1.32, 0.82) | 1.51, 0.59 / 1.63, 0.58 | **1.24, 0.86 / 1.42, 0.79** |
   | spread (truth 20.3 / 21.8) | 6.1 / 6.5 | **19.6 / 22.3** |
   | corners: placed | 19 / 23 % | **61 / 60 %** |

   On the way: 512 rays 52-56 %, 1024 rays 59-64 %, 4096 64-65 %: the probe's ray count is the main lever (the game version
   accumulates over frames). 0.5 m spacing is no better than 1 m (50-55 %, darker). Relocation alone +-3 points. A strict
   "behind the surface" cut raises the level to 0.99 but loses corners (44-45 %). Probes x today's AO: 0.33-0.38x, 2-6 %:
   today's AO (GTAO x the GI pass's 5 m bitmask, mean 0.43 in the room) darkens what the probes already hold; its fine part
   alone (AO over its 31 px blur) changes nothing. The truth misses half the game's interior sun (both sides share the same
   geometry, so the comparison holds; the absolute bounce is underestimated).
1. **P1 — offline, the game's tracing.** The same prototype with rays marched through the snapshot's scene voxelised at our
   resolution (0.25 m, our levels) and the sun from the game's shadow map vs voxel shadows. Gate: >= 55 % placed, no wall leak
   (the outside of the room's sunlit walls must not light its inside: a band check along the walls).
2. **P2 — offline, outdoors.** The three 2026-10-23 snapshots: probes vs today's (voxel 0.2). Gate: no worse than today
   (level within +-10 %, placed within 5 points), else the probes own interiors only (blend by enclosure).
3. **P3 — contact AO.** A short-range AO (<= 0.5 m) on top of the probes. Gate: corners placed +5 points without lowering the
   room's placed.
4. **P4 — in game.** Compute passes (relocate / trace / blend / apply), NOW TESTING off by default. Budgets (laptop, the
   measuring tool): probe update <= 1.0 ms, apply <= 0.3 ms. Human A/B in this room and outdoors.
5. **Then** ADR-0063 H1 (eye adaptation) on the corrected light.

### Alternatives

- **Today's voxel cone tracing** (ADR-0039 step 5): fails indoors for structural reasons (cell size, cone mips); tuning
  cannot fix it (ADR-0029 amendment 2026-10-24).
- **Light propagation volumes** (Kaplanyan, Dachsbacher 2010): cheap, but blurry and leaky in the same way.
- **Screen-space GI only** (human 2026-10-24: "how about a pure screenspace gi, similar to how days gone remastered
  did?"; Days Gone Remastered's GI is not documented in public sources beyond 'improved screen-space indirect lighting
  and AO' and 'entirely relit'): measured offline on the two rooms (`tools/gi_screen_only.py`): at best 33-36 % of the
  room within 25 % (probes 64-65 %), and view dependent: turning so a third of the room leaves the screen changes the light
  on what stays in view by > 3 % on 27-31 % of its pixels. It stays as the contact / detail layer.
- **Community Shaders' recipe** (Skyrim; human 2026-10-24: "how does nexusmods skyrimspecialedition mods/130375 handle
  it?"; GPL-3.0 source read, nothing copied): Screen Space GI (mod 130375: screen-space AO + one bounce, the same family as
  our SSILVB) plus Skylighting (mod 139352: a 256 x 256 x 128 grid of sky-visibility probes, ~0.55 m, scrolled with the
  camera, filled over frames from the game's rain-occlusion depth map re-rendered from a jittered sky direction each frame,
  stored as L1 spherical harmonics, multiplying the ambient; no colour bounce). Best case on the two rooms with a perfect
  sky occlusion (the path tracer's own; `tools/gi_skylighting_test.py`): 24-27 % (game fill x sky visibility + our screen
  GI) and 29-30 % (true sky light + screen GI) of the room within 25 %; probes 64-65 %. Half or more of the room's light is
  bounce, which neither part carries. Ideas kept: amortised world-space probe updates with a confidence fade-in for new
  probes (matches amendment 1's rules).
- **A Lumen-style surface cache with distance fields:** excellent, far too large for a hook into another engine.
- **Hardware ray tracing / RTXGI SDK:** archived (ADR-0060); licence and API mismatch.

### Consequences

- Interiors change look: warm bounce falling off from the openings instead of the game's even grey fill; darker deep
  rooms (the eye adaptation, ADR-0063, then makes them readable). This revisits the 2026-10-16 "keep today's interior look".
- Light changes (a door, the time of day) settle over a fraction of a second (world-space blending), never smeared on
  screen.
- Today's AO needs a short-range version for the probes; the 5 m bitmask AO stays for today's GI mode.
- Memory: ~1800 probes per 1 m cascade x (64 x rgb + 256 x 2) floats = ~5 MB per cascade.


### Amendment 1 (2026-10-24): stability rules and gates (no repeat of the old GI's flicker and pop-in)

Human: "Will that bring the same inconsistency issues / flicker / pop-in that the old GI we had did?"

**Why the old GI was unstable (VERIFIED, ADR-0056 / ADR-0058 records):** (1) the ray scene was rebuilt every frame from what
the game drew for this view (culling, levels of detail, draw order: five far-shadow bugs in one evening, leaves re-rolled when
aiming); (2) screen-space probes depended on which points the pixels sampled (DLAA's quarter-pixel jitter alone moved 4.3-6.1 %
of the pixels); (3) the light memory's 4-ray relight never converged (1.9 % of pixels > 3 % with nothing changing); (4) cell
size by camera distance (pops; inside and outside merged far away); (5) only single-frame accuracy was scored, never stability.

**Measured for the probes (VERIFIED offline, `tests/ref/ref_trace.cpp` probe mode, room `20261024_103702`, two ray seeds =
two frames):** probes rebuilt from fresh rays every frame flicker badly (4096 rays: 59 % of the room's pixels change > 3 %,
21 % > 10 %; 64 rays: 96 % / 87 %). With DDGI's blending (each frame adds 64 rays and keeps h of the old value) the change
from one frame to the next, derived from the two 64-ray sets: h 0.95: 28 % > 3 % (1.1 % > 10 %); h 0.97: 10.8 % (0 %), mean
1.4 %; h 0.98: 3.4 % (0 %), mean 0.9 %. For scale: the whole picture today, photo mode, camera still: 4-10 % of pixels > 3 %
(DLAA, wind), and the archived ray GI 1.2-1.5 %.

**Rules (part of the decision):**
1. **The probe scene is the persistent voxel world** (once seen, kept; carved only where the camera sees empty space), not a
   per-frame list of draws. Characters are lit by the probes but are not in the probes' rays (no moving dark blobs).
2. **Probes live at fixed world positions**: each cascade scrolls by whole probe cells, so a pixel's probe blend never
   depends on the camera, the jitter or the draw order. Cascade borders fade over a band; a probe entering the window starts
   from the coarser cascade's value, not from black (no pop when walking).
3. **Blending is in time, not frames**: h = exp(-dt / tau), so 30, 60 and 144 fps settle the same; tau ~0.5-1 s, and a probe
   whose new light differs a lot from its old one blends faster (the 2021 paper's change detection), so a door or an explosion
   catches up quickly.
4. **The sun at a probe ray's hit is view independent**: the voxel trace plus the terrain height map (T1), not the game's
   shadow cascades (which are fitted to the view and fade with it: the old far-shadow bug 3). The game's shadow map stays for
   each pixel's own direct sun, as today. (This replaces the Decision's "game's shadow map where the hit is inside it".)

**Stability gates (added to P1-P4):**
- **Noise:** with the in-game ray budget and blending, <= 1 % of the room's pixels change > 3 % between frames with nothing
  moving (two seeds, the blend applied), and 0 % > 10 %.
- **Jitter:** a quarter-pixel shift of every pixel's position changes <= 0.5 % of pixels > 3 %.
- **View:** the probes from a voxel world built only from what one view saw vs the full scene: <= 5 % placed difference, and
  after turning round once (both views seen) the same as the full scene.
- **Walking:** a grid scrolled by half a probe cell (camera moved) changes <= 1 % of pixels > 3 % once settled.
- **In game:** the photo-mode flicker meter with probes on vs off at the same spot: no more than +0.5 % of pixels > 3 %.

### Amendment 2 (2026-10-24): stability first

Human: "I want something stable with no artifacts." This profile is the design; anything that trades stability for speed or
detail is out unless the human asks.

**Measured (VERIFIED offline, room `20261024_103702`, the two 64-ray seeds scaled to other budgets):** frame-to-frame change of
the probe light with the blend as a time constant tau (60 fps) and N rays per probe per frame:

| tau | N | pixels > 3 % | pixels > 1 % | mean |
|---|---|---|---|---|
| 0.55 s | 64 / 128 / 256 | 10.8 / 4.1 / 0.7 % | 49 / 37 / 24 % | 1.4 / 1.0 / 0.7 % |
| 0.82 s | 64 / 128 / 256 | 3.4 / 0.3 / 0 % | 35 / 22 / 11 % | 0.9 / 0.6 / 0.5 % |
| 1.66 s | 64 / 128 / 256 | 0 / 0 / 0 % | 10 / 3.9 / 0.6 % | 0.45 / 0.32 / 0.22 % |
| 3.32 s | 64 / 128 / 256 | 0 / 0 / 0 % | 0.6 / 0 / 0 % | 0.22 / 0.16 / 0.11 % |

**The profile (part of the decision):**
1. **Blend:** tau ~1.7 s with 128-256 rays per probe per frame (or a quarter of the probes per frame with 4x the rays), so
   nothing standing still moves by more than ~1 %. Large input changes (the sun behind a cloud, a door, an explosion) blend
   faster by change detection, bounded so it cannot pump.
2. **Settle and hold:** a probe whose light has converged stops updating until its inputs change (sun direction or colour,
   sky, weather, lamps in reach, newly seen geometry in reach). Standing still with nothing changing = a frozen, baked-like
   field: zero flicker by construction.
3. **Nothing screen-space inside the GI:** the screen-space GI is not part of the probe mode. The AO stays GTAO (the human's
   2026-10-23 verdict: "It works great"), and P3 decides whether a short-range part is needed at all.
4. **Leaks guarded four ways:** visibility (Chebyshev), relocation, classification, and thin walls thickened in the probe
   scene (every wall at least two voxels) so no probe sees through one. The tent (`20261023_131609`: thin cloth) joins the P1
   set as the hard case.
5. **No edges, no pops:** cascades fade into each other over a band; beyond the last cascade the game's own ambient
   (stable, baked) takes over in a fade; probes entering the window start from the coarser cascade's value; characters are
   not in the probes' rays.
6. **Low frequency only:** the probes carry the room-scale light; nothing grainy reaches a pixel (no per-pixel rays, no
   denoiser to smear or fizz).

**Gates tightened:** standing still, 0 % of the room's pixels change > 3 % and <= 1 % change > 1 % between frames (offline
and with the in-game flicker meter: no increase over GI OFF beyond the meter's own noise); after "settle and hold", 0 % > 1 %.
Leaks: no lit band along the inside of a sunlit wall (P1). If a gate fails, the step stops and the human hears why.

**What stays possible (said plainly):** slight lag (~2 s, faster for big changes) when the light changes; a first-time look
at a new place can shift the light once as the voxel world learns it; very thin single-sided geometry may still need its own
fix (the tent test shows it).

### Amendment 3 (2026-10-24): P1 offline, rays through the voxel world: close, but four gates missed

Human: "Yes: run P1 offline with the stability-first profile (voxel-resolution rays, the tent as the hard case, all
stability gates)." `tests/ref/ref_trace.cpp` `REF_PROBE_VOXEL`, `tools/gi_probe_score.py --subs`, `tools/gi_probe_stability.py`
(new: noise, jitter, view, walk, leak). Findings: FINDINGS.md "Probe GI through the game's voxel world".

**What it took to get close (VERIFIED, room `20261024_103702`, 1024 rays, placed / level):**

| voxel world | placed | level |
|---|---|---|
| whole 0.25 m cells, sun through the voxels (the game's voxel world today) | 2.5 % | 0.13 |
| whole cells, sun from the shadow-map stand-in | 13 % | 0.56 |
| + per-axis 4 x 4 coverage masks | 48 % | 0.94 |
| **+ a 4 x 4 x 4 occupancy brick per cell, marched by the ray (6 cm)** | **54 %** | **0.93** |
| bricks, sun through the voxels | 34-39 % | 0.75-0.78 |
| exact triangles (P0) | 64 % | 0.98 |

Whole cells close window bars and the gap the sun comes through (the room's light is a 0.1 % sun patch and its bounce).
The per-axis masks leak (tested only where the ray's middle crosses the cell). Bricks also stop the ray at the surface, not
on the cell's boundary.

**Gates (VERIFIED; bricks + shadow-map sun, 1 m probes; rooms 103702 / 103725, tent 131609):**

| gate | result | |
|---|---|---|
| placed >= 55 % (4096 rays) | 58.9 / 54.7 / 77.3 % (exact rays 64.5 / 65.1 / 80.6, today 21.7 / 24.7) | room 2 misses by 0.3 |
| no wall leak | over 2x the truth: 4.3 / 4.6 / 3.8 % (exact 3.0 / 2.9 / 3.4); no lit band | pass |
| noise, still, 1.66 s blend: 0 % > 3 %, <= 1 % > 1 % | 0 % > 3 %; > 1 %: 1.6 / 1.5 / 0 % at 128 rays a frame, 0 / 0 / 0 % at 256 | pass at 256 |
| jitter <= 0.5 % > 3 % | 0.46 / 0.46 / 0.70 % (tent with exact rays 0.64 %) | tent misses |
| view <= 5 points (one look vs everything) | camera draws only 48.1 vs 54.3 % (6.3 points), + the cascades' shapes 46.7 % | misses |
| walking (grid moved half a cell) <= 1 % > 3 % | mean change 14.5 % vs 6.3 % from ray noise alone | misses |

**What P1 changes in the design (part of the decision if the plan goes on):**
1. **Occupancy bricks in the voxel world:** 64 bits per cell (4 x 4 x 4), written by the voxelizer (rasterising at four times
   the cell resolution, or a coverage test per fragment), at least at the finest three levels (about 8 MB per level; cost not
   measured). The probe rays march them; whole-cell occupancy stays for the rest.
2. **The sun at a probe hit from Fox's sun shadow map, remembered:** the voxel sun loses half the sun patch even with 6 cm
   bricks (295 of 655 sunlit pixels; blocked at the opening), so rule 4 of amendment 1 changes: each lit voxel side keeps the
   sun visibility it last read from the shadow map while it was inside a cascade; out of the cascades it keeps that value until
   the sun moves (a few degrees), and only a side never covered uses the voxel trace. View independent once learned, as the
   surface memory is.
3. **Rule 4 of amendment 2 changes:** walls are not thickened (that closes windows); the bricks keep thin walls solid (the tent
   leaks no more than with exact rays) and openings open.
4. **256 rays per probe per frame** (or 128 with a 3.3 s blend) for the noise gate.
5. **Probes at fixed world positions are required, not just preferred:** their placement moves the light by ~13 % per pixel
   (walk gate), so relocation must depend only on the voxel world, never on the camera.
6. **First look:** voxelise the sun's shadow-cascade draws too (shapes only: they hold the walls behind the camera), colour
   unknown surfaces with the mean colour of the surfaces seen nearby until the camera draws them; the light still shifts once
   (mean 10 %) as a room is first seen, spread over the blend (~2 s), not a pop.

**Verdict:** not passed. Room 2's accuracy misses by 0.3 points, the tent's jitter misses (as it does with exact rays: the
lookup on thin cloth), the first-look view misses by 1.3-2.7 points, and the walking gate as written (grid moved by half a
cell) fails; with world-fixed probes and the voxel world snapped to 2 m as in the game, walking reuses the same probes, which
was not tested offline (the window edges and cascade fades are not in these snapshots). Per amendment 2 the step stops here;
the human decides whether P2 (outdoors) goes ahead with points 1-6, needs another offline round first, or the plan stops.
Still to test with the human's help: two snapshots in the same room facing the other way (the view gate after looking
around once).

**Human's call (2026-10-24):** "Accept P1 with the listed design changes and go on to P2 (outdoors) offline." P1 is accepted
with points 1-6 as part of the design; the missed gates stay on record and come back in game (P4: the in-game flicker
meter, and the view gate once snapshots facing the other way exist).

### Amendment 4 (2026-10-24): P2 offline, outdoors: passed, the probes own the near field outdoors too

Human: "Accept P1 with the listed design changes and go on to P2 (outdoors) offline." `tools/gi_probe_outdoor.py` (new):
the three 2026-10-23 outdoor snapshots, today rebuilt as `tools/gi_split.py` does (the game's fill x the AO stand-in + the
screen-space GI at 1.5 + the voxel GI x k), probes as in P1 (bricks + shadow-map sun, 1 m, 4096 rays, 4 passes), today's GI
beyond the probes' 25 m box. FINDINGS.md "Probe GI outdoors".

| VERIFIED (scenes 131609 / 131632 / 131724) | today, voxel x 0.2 (the fit) | probes (bricks), today beyond them |
|---|---|---|
| placed, whole picture | 42.5 / 64.6 / 67.8 % | **83.8 / 81.1 / 79.4 %** |
| level, whole picture | 1.29 / 0.93 / 1.08 | **0.95 / 0.96 / 1.06** |
| placed, open ground the probes reach | 67.3 / 66.5 / 78.3 % | **95.7 / 96.7 / 92.4 %** |
| placed, covered ground the probes reach | 28.0 / 27.4 / 59.1 % | **76.6 / 53.7 / 67.9 %** |
| colour b/g where they reach (truth 1.04 / 1.63 / 1.32) | 0.97 / 1.30 / 1.15 | **1.04 / 1.59 / 1.31** |

The install's voxel x 0.3 scores 57.7 % (median), below the fit's 64.6 %. **Gate (no worse than today: level within +-10 %,
placed within 5 points): passed on all three**, by 12-41 points, so the fallback "probes own interiors only" is not needed:
the probes own the sky light and bounce wherever they reach, indoors and out. Stability outdoors: standing still 0 % of
pixels > 1 % per frame even at 128 rays; jitter 0.42-0.56 % > 3 % with the neighbour on the same surface (the tent scene's
cloth stays just over 0.5 %, as in P1).

**Notes for P3-P4:**
- Probes x the AO stand-in double counts outdoors too (level 0.62-0.71, 12-32 % placed). P3 tests a short-range AO (<= 0.5 m)
  on top: the probes lack the contact darkening under crates and table legs (`captures/results/probe_gi_p2/`).
- The probes reached 48-82 % of the valid pixels (one 1 m box of 25 m); the 2 m and 4 m cascades (not prototyped) carry them
  further, and beyond them today's GI (voxel x 0.2) stays.
- Caveat (LIKELY): the truth and the probes trace the same rebuilt scene while today's fill is the game's baked ambient, so
  shared gaps in the rebuilt scene favour the probes; the in-game A/B (P4) is the real test.

### Amendment 5 (2026-10-24): P3 offline, contact AO: none on top of the probes

Human: "Yes: run P3 offline (a short-range contact AO on top of the probes, scored indoors and outdoors with the corners)."
`tools/gi_probe_ao.py` (new), `tests/ref/ref_trace.cpp` `REF_AO` (the exact short-range AO: the ceiling). FINDINGS.md
"Contact AO on top of the probe GI".

| VERIFIED, medians (rooms: 2, outdoors: 3) | rooms placed / corners | outdoors placed / corners |
|---|---|---|
| probes alone | 56.8 / 55 % | 80.1 / 74 % |
| x exact AO 0.1 m ^0.5 (the best) | 58.4 / **60 %** | 80.7 / 75 % |
| x exact AO 0.25 m ^0.5 | 58.2 / 59 % | 81.2 / 76 % |
| x exact AO 0.25 m, GTAO multi-bounce | 56.7 / 55 % | 80.0 / 74 % |
| x our bitmask AO 0.5 m (hard radius) ^0.5 | 47.0 / 49 % | 63.6 / 56 % |

**Gate (corners +5 points without lowering placed):** met only by the path-traced AO itself, only indoors and only just; no
AO we can run in game comes close (our bitmask AO lowers every score at every radius and strength tried). **Decision:** in
probe mode no AO multiplies the probes' light (today's AO double counts, P0 / P2; a contact AO adds at most 5 corner points
in the best case). Where the probes do not reach, today's fill x AO stays as it is. This also keeps every screen-space part
out of the probe-lit pixels (amendment 2, rule 3). Revisit only if the in-game A/B (P4) shows the missing contact darkening
under props as a problem: then a very short (<= 0.1-0.25 m), half-strength AO as its own layer, off by default.

**Open for P4 (VERIFIED offline, cause not found):** the brick probes are ~10 % dark indoors (level 0.90-0.91; exact rays
0.93-0.94); the strict lookup does not change it. The in-game A/B checks the level first.

### Amendment 6 (2026-10-24): P4 build plan proposed (waiting for the human's approval)

Human: "Yes: write the P4 in-game build plan (architecture, steps, costs, what stays off by default) for my approval before
any code." Plan: `analysis/probe_gi_p4_plan.md`. In short:
- **Architecture:** (A) the voxel world gets 4 x 4 x 4 bricks on levels 0-1 and voxelizes the sun's cascade 0-1 draws (shapes
  only, every 4th frame, mean-colour fill); (B) a sun memory per voxel side (8 bits from 4 shadow-atlas reads, kept outside the
  cascades until the sun moves 2 deg); (C) three world-fixed probe cascades of 32 x 16 x 32 at 1 / 2 / 4 m, relocation from the
  voxel world only, a brick DDA trace, tau 1.7 s with change detection and a settled trickle rate; (D) apply in our sky-light
  pass (Fox's ambient x (1 - w)) and the combine (probe light x w in the GI term, no AO on it; today's GI where w = 0).
- **Steps:** P4-0 offline first (the trace shader timed on the laptop in a D3D11 harness and checked against the CPU
  prototype; the sun memory checked in the prototype, within 2 points), then P4-1 voxel world, P4-2 sun memory, P4-3 probes
  (debug views only, snapshot replay within 5 points of the prototype), P4-4 apply (NOW TESTING, off by default; flicker meter
  +0.5 % max; the human's A/B).
- **Costs:** none of today's voxel passes has a measured GPU time; estimate 2-6 ms total and ~90 MB (HYPOTHESIS), so the
  earlier "update <= 1.0 ms, apply <= 0.3 ms" is likely too tight; ray caps per preset 0.25 / 0.5 / 1 M rays a frame (a full
  cascade-0 refresh in 4.5 / 2.2 / 1.1 s). P4-0 replaces the estimates with measurements before any game code.
- **Off by default:** `[probe_gi] enable = 0`; off = no new passes and no extra voxelization; today's GI untouched and kept.

### Amendment 7 (2026-10-24): P4-0 offline: the GPU trace is faithful, the sun memory passes, the cost is ~4x the estimate

Human: "Approved: start P4-0 offline (time the probe trace shader on my laptop in a D3D11 harness, check it against the CPU
prototype, and test the sun memory in the prototype)." `tests/emu/probe_emu.cpp`, `tests/emu/probe_emu_cs.hlsl`,
`tests/emu/run_probe_emu.bat` (new); `tests/ref/ref_trace.cpp` REF_PROBE_EXPORT / REF_PROBE_IMPORT / REF_PROBE_FULL /
REF_PROBE_SUNMEM / REF_PROBE_BRICKLEVELS. FINDINGS.md "Probe GI P4-0".

| gate | result | |
|---|---|---|
| (a) GPU field = CPU field within the ray noise | mean pixel difference 0.1 % (two CPU seeds: 5.7 %), placed 59.5 vs 59.4 % (room), 77.4 vs 77.4 % (outdoors) | **pass** |
| (a) rays per ms measured | full trace 110-152 k rays per ms = **~8 ms per million rays** on the laptop; the march alone 4-5 ms per million | measured |
| (b) sun memory within 2 points of the exact sun | 15 cm lift: rooms 59.4 / 51.9 vs 58.3 / 51.8 %, outdoors 81.1 vs 81.1 % | **pass** |

**What this changes in the plan (`analysis/probe_gi_p4_plan.md`):**
1. **Cost:** the plan's High budget (1 M rays a frame) costs ~8 ms on the laptop for the trace alone, Low (0.25 M) ~2 ms; the
   estimate was 1-3 ms for 1 M. Half is the march, half the light at the hits (the voxel-traced sun on the coarse levels and
   the 8-probe bounce lookup). The integration as written is naive (every texel reads every ray: 35 ms per 7 M rays); DDGI's
   shared-memory blend is the known fix.
2. **Sun memory:** 15 cm lift (the shadow-map normal offset to use in game), 4 surface points per side.
3. **Surface data per voxel side** (6 per cell on levels 0-1): needed by the trace (the P1 prototype's per-side buckets); the
   game's surface memory today keeps one colour and normal per 0.5 m cell. Not in the plan's list yet: it is now.
4. **Bricks on levels 0-1:** confirmed (cost 0-2.9 points against bricks everywhere).

**Proposed next (the human decides):** P4-0b, offline in the same harness, the trace made cheaper with the field checked
against the CPU each time: (i) the sun memory on every level (no shadow ray at coarse hits; the voxel trace only for sides
never covered), (ii) empty-space skipping (a coarse "any occupied below" bit per 4 x 4 x 4 cells), (iii) cascade 0's rays
cut at a few metres and continued with cascade 1's light (DDGI's usual trick, fewer long marches outdoors), (iv) the
shared-memory integration. Target: <= 3 ms per million rays and the integration <= 0.5 ms per million, before any game code.

### Amendment 8 (2026-10-25): P4-0b in progress: ~6.5 ms per million rays, the march alone 3.3-4.6

Human: "Yes: run P4-0b offline (sun memory on every level, empty-space skipping, short cascade-0 rays, shared-memory
integration), checking the field against the CPU each time, target <= 3 ms per million rays." FINDINGS.md "Probe GI P4-0b".
All four done and checked against the CPU: the integration 5x faster (about 1 ms per million rays); empty-space skipping and
the sun memory on every level the same light as the CPU at 15-20 % less trace time; short rays only pay outdoors (4 m: about
35 % less, 2.6 points lost). The trace is at about 6.5 ms per million rays (from 8). Found on the way: half of it is the
lighting code at the hits, which stays slow even when its lamp and sun marches do not run (LIKELY the march code inside it);
the march alone is 3.3-4.6 ms per million. Left before the target: take every march out of the shading pass (lamps from a
per-side lamp memory like the sun's, or their own pass; expected: shading ~0.5 ms per million, total ~4 indoors, ~5 outdoors),
then a faster march (3D textures, coarser skipping) or short rays outdoors for the last step to 3. Not yet built: the lamp
memory, the faster march.

### Amendment 9 (2026-10-25): P4-0b continued: lamp memory, cheaper bricks; ~3.8-4.8 ms per million rays

Human: "Keep going on P4-0b: lamp memory per voxel side so the shading pass has no marches, then a faster march, checking
against the CPU each time." Lamp memory per voxel side (like the sun's; in game refreshed when a lamp changes): no quality
change, and the shading pass, now free of marches, falls from ~3.2 to ~0.5 ms per million rays. The march: block masks in
registers gave nothing, brick boxes ~5 %. The trace is at **3.8 ms per million rays indoors and 4.1-4.8 outdoors** (P4-0: ~8),
the integration ~1 ms per million (P4-0: ~4.8); every step's field equal to the CPU's (mean pixel difference 0.1 %). The 3 ms
target is not reached: what is left is the march itself (3.3-4.2 ms per million), a third of it the 6 cm bricks that keep
windows and gaps open. Remaining levers, each with a price: short rays outdoors (4 m: ~35 % less outdoors, ~2.6 points lost
with the stand-in continuation; to be re-checked with a real 2 m cascade), bricks on level 0 only (~15 % less, quality not yet
measured), or a smaller ray budget per preset. In plan terms: Low 0.25 M rays a frame ~1 ms, Medium 0.5 M ~2 ms, High 1 M
~4 ms on the laptop, plus ~0.25-1 ms of integration.
Design additions (part of the plan if it goes on): (B) the sun memory on every voxel level and a lamp memory per voxel side, so
no march runs at a hit; the trace as two passes, a lean march and a shading pass.

### Amendment 10 (2026-10-25): P4-1a built and deployed: the voxel bricks in game (off by default), untested

Human: "Accept the measured cost (Low ~1 ms, Medium ~2, High ~4 on the laptop) and go on to P4-1: the voxel world upgrades in
game, off by default." P4-1 is split: **P4-1a** (this) the bricks; **P4-1b** (next) the sun cascades' draws voxelized as
shapes. Per-side surface data and the mean-colour fill move to P4-2 with the sun and lamp memories (all three are per-side
memories).
- `src/plugin/mgsvcs_probes.h` (new): `[probe_gi] enable` (default 0, menu-saved, in deploy.py's MENU_SAVED_KEYS), the 16 MB
  brick buffer (levels 0-1, 64 bits per cell, the occupancy's toroidal slots), the whole-frame GPU timer (Present to Present,
  Performance list: a layer's whole cost on vs off).
- Shader variants, each behind its own define (off: the same code as before): `voxel_vox_gs.hlsl` VXGS_BRICK (levels 0-1 once
  more to viewports 3-5 at 4x, VXLEVEL | 0x80), `voxel_occ_ps.hlsl` VXPS_BRICK (the 6 cm bits, u1), `voxel_carve_cs.hlsl`
  VXCARVE_BRICK (a cleared cell's brick cleared), `voxel_debug_cs.hlsl` VXDBG_BRICK (green / cyan / blue / red at the surface).
  Built only once the switch is on (the brick GS per Fox VS on first use). fxc: 43-151 ms each.
- Static re-issued draws only (characters and tessellated draws get none: the trace will treat "occupied, no brick bits" as
  solid). Snapshot (Home): `PGVOX` lines + pg_occ.bin / pg_brick.bin for the offline check (gate: in-game bricks agree with
  the snapshot's own triangles voxelized offline on >= 95 % of occupied cells; tool to write when the snapshot exists).
- Menu: Developer tools > NOW TESTING > "Probe GI, step 1: 6 cm voxel bricks", "Show the bricks (debug view)" (sets the voxel
  debug view and the GI's bounce-only view itself, restores them when unticked); the safe-defaults button switches it off.
Built (/WX) and deployed 2026-10-25 00:36 with the game closed. Not yet seen in game.

### Amendment 11 (2026-10-25): the first visible version in game (probes + apply, off by default), deployed, not yet seen

Human, after testing P4-1a: "Just tested, now implement in game so I can see the results." So P4-3 (probes) and P4-4 (apply)
come before P4-1b (cascade draws) and P4-2 (per-side sun memory), with stand-ins said plainly:
- **Hits are lit by the voxel lighting's lit grid** (`voxel_light_cs.hlsl`: 0.5 m cells, sun with voxel shadows, lamps, plus
  the light measured on screen), not by per-side sun / lamp memories. Only cells whose remembered surface faces the ray count; a
  hit where they all face away is a back (no light, counts toward "inside geometry"); a surface never seen gets grey 0.3 x the
  probes' own light there. So the voxel sun's lost half of the sun patch (P1 finding) is back for now, and the probe GI needs
  the voxel GI on (its lit grid). Because the probes' light replaces Fox's ambient in the light buffer, the lit grid's on-screen
  measurement picks it up next frame: the bounce feeds back through the surfaces seen (gain = albedo < 1, smoothed: converges).
- **Walls behind the camera are known only once seen** (no cascade draws yet).

Built (`/WX` clean; fxc: update 0.9 s, others < 0.2 s, the combine 6.8-6.9 s = unchanged from 7.1 s):
- `src/shaders/common/probe_gi.hlsli`: 3 cascades x 32 x 16 x 32 probes at 1 / 2 / 4 m (32 / 64 / 128 m wide), world-fixed
  toroidal slots tagged with the world index; irradiance 8 x 8 f16, distance moments 16 x 16 f16 (capped 4 x spacing); the P1
  sampling profile (wrap wb^2 + 0.2, Chebyshev, crush 0.2, bias 0.25 x spacing); cascades fade into each other over their last
  probes, the coarsest into Fox's ambient.
- `probe_blocks_cs.hlsl`: empty world-aligned 4 x 4 x 4 blocks of the static layer per frame (6 x 16384 bits).
- `probe_update_cs.hlsl`: one group per probe, 128 rays (Fibonacci set, new random rotation every round): placement from the
  voxel world only (lattice point, else the first free of 26 fixed points, at most 0.45 x spacing), the bit + brick DDA ported
  from the harness with empty-block jumps (the per-frame layer, characters, not in the rays), hits as above, escapes = Fox's sky
  map x the voxel sky scale; integration in group-shared memory; history blend per round from tau 1.7 s and the measured frame
  time (a new probe averages its first rounds); off above 25 % backs, on again under 15 %, history kept.
- `probe_apply_cs.hlsl` (full res: world position + Fox's G-buffer normal -> rgb light, a coverage) and `probe_apply_ps.hlsl`
  drawn at Fox's ambient pass (`amb_after_draw`, after our other ambient passes): ambient = Fox x (1 - a) + probes x a (blend
  ONE / INV_SRC_ALPHA on the diffuse buffer; ambient specular untouched; lamps and the sun are added by Fox after it).
- Combine (`b94d5406d4afc98b-ps_replace.hlsl`): b12 row 9 `g_pgP0`, t29: where a > 0 the screen-space AO stays off the diffuse
  ambient (amendment 5) and the screen-space / voxel bounce (t14) is scaled by 1 - a; views: the probes' light alone on the
  surfaces' colours or on grey. `g_giParamsCb` 144 -> 160 bytes, `params[40]`.
- `src/plugin/mgsvcs_probe_light.h` (new): buffers (~73 MB + the per-pixel texture), the update at the combine after the voxel
  world's upkeep, the apply, two profiler slots ("Probe GI: probes traced", "Probe GI: light on screen"), status / reasons.
- INI / menu: `[probe_gi] light = 0` (off), `quality = 1` (1024 / 2048 / 4096 probes a frame), `strength = 1.0`, all
  menu-saved and in deploy.py's MENU_SAVED_KEYS; Developer tools > NOW TESTING > "Probe GI, step 2: the probes' light on screen"
  (under step 1), views, status line; the safe-defaults button switches it off.
Deployed 2026-10-25 10:48 with the game closed (the five new shader files added to `tools/build_plugin.bat`'s copy list: the first deploy missed them). Not run on the GPU yet: no flicker or cost numbers; the P4-1 brick check (snapshot vs offline) still needs a Home snapshot taken
with the bricks on. The human's P4-1a test ended with the game's D3D device removed (887a0005, ~5 min after the bricks went on,
the first in the whole log); cause not known (HYPOTHESIS list: the bricks' voxelizer work, a driver fault, unrelated).

### Amendment 12 (2026-10-25): first in-game look: "worse, like it's removing the global illumination"; the sky error fixed

Human, after the first run of amendment 11 (log: update 2048 probes a frame, blend 0.297 per round; light drawn at 2560 x 1440;
eye near (-995, -6, -555), the ocean in view): "It looks worse with the probes, like its removing the global illumination
instead." No snapshot was taken, so nothing was measured on the picture.
- **Found (VERIFIED by computation, `tools/probe_sky_check.py`):** the update shader read Fox's sky map as the sky's radiance.
  The map is the cosine mean for a surface facing each way (order-2 SH, FINDINGS 2026-10-23); the offline prototype that scored
  well turns it back into radiance (`ref_prepare.py`), the game version did not. Effect on a probe under open sky: up-facing
  surfaces 0.79x, tilted 0.83x, down-facing 2.4x Fox's own sky ambient: darker on top and flatter.
- **Fixed:** `SkyRadiance` in `probe_update_cs.hlsl`: radiance = 4 x even part + 1.5 x odd part - 3 x E0 (E0 = the map's mean
  over the 6 axes, band 0); open sky now gives 1.00x up, 1.02x sideways, 1.00x tilted, 1.34x straight down (clamp at 0).
  Shader-only; fxc 0.99 s; deployed 2026-10-25 11:21 with the game closed.
- **Still possible (HYPOTHESIS, not measured):** (1) where the probes hold the light the screen-space / voxel bounce (t14) and
  the screen AO are taken away by design (amendment 5); if the probes' own bounce is weaker than the voxel GI's it reads as
  "GI removed"; (2) indoors the game's fill is 3.8x the true bounce (2026-10-24 rooms), so a correct probe light darkens shaded
  interiors; (3) the hits' stand-in lighting (0.5 m lit grid). The measurement: Home snapshots with the probe light on and off
  at the same spot (the snapshot already keeps Fox's ambient (UPSAMPLE) and the ambient after ours (AMB_OURS)), then the
  path tracer on them.

### Amendment 13 (2026-10-25): why the probes looked like vanilla at Mother Base: their voxel world was empty there

Human (two Home snapshots at Mother Base, 20261025_124851 and _124907): the probe light makes the scene "more close to vanilla
with everything bright"; the darker previous GI looks better. Neither snapshot holds the probe light (step 1 was off when each
was saved: `PGVOX ... bricks 0`, combine row 9 = 0, AMB_OURS = UPSAMPLE), but the alley one was traced and replayed:
- **VERIFIED (path tracer, `tools/ref_run.py snap_20261025_124851_ours --spp 128`; sky gate 0.94 / 0.99, seeds agree):** in the
  container alley the game's ambient is 1.89x the true light (4.2x on the alley floor), the previous GI (the game's ambient x
  our two AOs) 1.38x (1.58x on the floor): the truth is darker than both. The previous GI's darkness there is the AO (x 0.36 in
  the alley centre: the game's AO 0.82 x the bitmask AO 0.42), not bounce (t14 0.010 vs ambient 0.667).
- **VERIFIED (offline prototype on the same alley, `tools/gi_probe_outdoor.py --scenes 20261025_124851`):** probes 1.01x the
  truth (exact rays) / 1.02x (bricks), 84-85 % of the pixels within 25 % (open 98 %, covered 78-80 %; the previous GI 24 %):
  the method is right here.
- **VERIFIED (snapshot `pg_occ.bin`):** the game's persistent voxel world at the alley holds 0 occupied cells on levels 0-1 and
  27-128 on levels 2-5 (both Mother Base snapshots); last night's Africa snapshots: ~23-29 thousand per level. Through it,
  `tools/probe_voxel_leak_check.py` sends 99.9 % of the probes' rays to the sky (the offline voxelization of the same
  triangles: 22 %).
- **VERIFIED (code, `vx_classify_vs`):** a vertex shader with BLENDINDICES / BLENDWEIGHT inputs is "skinned": its draws go to the
  per-frame layer (cleared at the combine, before the probes' update; the probes read the persistent layer only, by design, to
  keep characters out). **VERIFIED (`analysis/frames/rdc_family_mb_water-frame10247.txt`):** Fox's main mesh shaders at Mother
  Base (`fox3ddf_blin`, `_nc`, `_subnorm`, `_decal`) all take those inputs. **LIKELY:** the containers and the deck are drawn
  with them, so the probes saw no geometry at all, every ray reached the sky, and their light was Fox's open-sky ambient (no
  baked probes there: `fox_probe_w` 1.00), i.e. vanilla. The same happens wherever buildings use those shaders.
- Fix proposed to the human (not built): decide per draw instead of per shader: a draw whose bones did not move since the
  last frame (Fox keeps this frame's and last frame's bones side by side, `VSBones` g_vsBone / g_vsPrevBone, for motion
  vectors) is static and goes to the persistent world; moving characters, animals and vehicles stay per-frame. Behind the probe
  GI switch at first; checked with a Mother Base snapshot (`probe_voxel_leak_check.py`: game vs offline sky share).

### Amendment 14 (2026-10-25): bone-shader props join the probes' voxel world (behind step 1), deployed, untested

Human: "Yes: build the per-draw static test (bones unchanged since last frame = static), behind the probe GI switch, then
deploy." Changed in the build: the "previous bones" block (VSBones +1536) is stale outside Fox's velocity pass (FINDINGS
2026-10-22, W1 recon), and the velocity pass's objects do not match the G-buffer's by mesh + place in game (W1 probe log: "0 of
them in the G-buffer set"), so neither can label a G-buffer draw. Built instead (`mgsvcs_probes.h` pg_track_map / pg_on_unmap /
pg_static_draw, called from HookMap / HookUnmap / vx_after_draw): a non-instanced, non-tessellated G-buffer draw whose VS takes
bone inputs goes to the persistent layer when the same object (index buffer + range + base vertex + count + its cVSObject
world rows 4-6, bit-exact) was drawn with the same current bone block (VSBones first 1536 B, bit-exact) in each of the last 3
frames (gaps up to 2 frames). Only with `[probe_gi] enable = 1`; off = exactly as before. Log line every 30 s: bone-shader
draws, put in the persistent world, without a known upload, kept per-frame, objects tracked. Built (/WX), C++ only, deployed
2026-10-25 14:33 with the game closed.
Also: the session that froze at 14:26 (DXGI 887a0006, device hung) never had the probe GI on (no probe GI lines in its log;
snapshot 20261025_142549 with both steps off): device losses happen without it too.

### Amendment 15 (2026-10-25): ARCHIVED

Human, after three Africa / Mother Base snapshots (20261025_151116, _151836 probe light on, _152353): "Is nto working propelrly
(check last captures). Lets instead just have a screenspace solution like mcflypg ... For off screen we rely on vanilla."
- **VERIFIED (snapshot 151836, `tools/probe_gi_snapcheck.py`):** with the probe light on the ambient came out at about the game's
  own level (median 0.93x, 0.78x within 5 m) with the AO taken off: a flat look.
- **VERIFIED (log):** the amendment 14 static test never wrote its 30 s line in any session; LIKELY its frame counter (advanced in
  pg_frame_tick at Present) never moved, so no bone-shader object could ever reach 3 frames in a row. Not fixed (archived).
- Archived per "keep old work": all code kept, `[probe_gi]` keys off by default, the menu rows folded under "Probe GI (ADR-0064):
  ARCHIVED 2026-10-25, off" in NOW TESTING. The offline tools stay (`gi_probe_*.py`, `probe_*check.py`, the harness). Direction
  for indirect light: ADR-0066.
---

## ADR-0063 — Human eye adaptation: our own meter, partial and asymmetric adaptation, local adaptation, night vision, dazzle

**Status:** proposed 2026-10-23; H0 done 2026-10-24 (amendment 1: go, after the interior light); H1 BUILT 2026-10-25, off by default (amendment 2: Light > Eye Adaptation: HUMAN), deployed, not tested in game yet. Human: "we should improve the eye adaption to be much more realistic based on
how eyes work", then "write the realistic eye adaptation design as a proposed ADR (no code yet)". Raised with: "on interiors
where a small breach of light enters, it should bounce to the entire room with the colour of the thing reflecting the light"
(tested with Eye adaptation OFF; the bounce side is measured separately, ADR-0029 amendment 2026-10-23 + interior snapshots).
**Date:** 2026-10-23
**Phase:** 5 (lighting): the "Exposure" owner of ADR-0044's light budget.

### Context

- **What we have (VERIFIED, `mgsvcs_core.cpp` `exposure_update`):**
  - GAME: Fox's own auto exposure (`cPSScene[23].z`, multiplied into every light).
  - NATURAL (`[exposure] enable`): a 45 s log average of *Fox's exposure value*. k = exp(0.6 x (slow - now)), capped at 1, so
    it only slows Fox's brightening when entering the dark. It never meters the picture and never brightens on its own.
    Night limit (`night_strength`, off) and a floor (`max_darken` 0.15).
  - OFF (`[exposure] fixed`, 2026-10-22): a fixed total exposure, k = 8e-5 x 2^EV / Fox's (EV 0 = a clear day).
  - One factor `g_expK` feeds the combine (b12 [22], before the tone curve), the sky model (`mgsvcs_atmo.h` v[10]) and the
    far backdrop (`mgsvcs_backdrop.h`, S7 one curve). Photo mode's Exposure multiplies it.
- **How dark rooms really are (VERIFIED, ADR-0044 amendment 2026-10-16):** the path tracer put a one-window hut at 1/16 of
  ours and 1/33-1/60 of Fox's (a daylight factor of ~1-2 %). With a fixed day exposure a room lit through a gap is right to look
  near black on screen; people still see such a room because their eyes adapt.
- **How eyes work (LIKELY: vision literature, values to be fitted, sources below):**
  1. The eye adapts to what it looks at, weighted to the centre of view, not to a camera's average.
  2. It compensates only part of the way: a dim room after adaptation still looks dimmer than daylight, a night stays dark.
  3. Getting used to brightness is fast (most of it in about a second, with a short dazzle); getting used to the dark is slow
     and has two steps: cones within a few minutes, rods over up to ~30 min (the classic rod-cone break near 7-10 min).
  4. Below roughly 3 cd/m^2 vision turns mesopic and below ~0.001-0.01 cd/m^2 scotopic (rods only): colours fade, the
     picture shifts a little towards blue (Purkinje), fine detail is lost.
  5. Bright light seen with dark-adapted eyes glares (veiling glare, bloom).
  6. The eye sees into a room and out of its window at the same time: local adaptation gives it more usable range than one
     exposure can hold.
- **Sources (to read before H0):** Ferwerda, Pattanaik, Shirley, Greenberg 1996 "A Model of Visual Adaptation for Realistic
  Image Synthesis"; Pattanaik, Tumblin, Yee, Greenberg 2000 "Time-Dependent Visual Adaptation for Fast Realistic Image Display";
  Durand, Dorsey 2000 "Interactive Tone Mapping"; Krawczyk, Myszkowski, Seidel 2005 "Perceptual Effects in Real-time Tone
  Mapping" (automatic key from the adaptation luminance, rod / cone time constants, scotopic colour loss); Reinhard et al.
  2002 "Photographic Tone Reproduction" (key, local dodging and burning); Spencer et al. 1995 "Physically-Based Glare Effects";
  CIE 191:2010 (mesopic photometry).

### Decision

A new Eye adaptation choice, **HUMAN**, next to GAME / NATURAL / OFF (those stay unchanged and selectable: keep old work). It
becomes the one owner of the total exposure: K = E_target / Fox's exposure, so Fox's meter is cancelled as OFF does today, and
every consumer of `g_expK` (combine, sky model, backdrop, photo mode on top) gets the same value. Five layers, each its own
switch, off by default, A/B one at a time (feedback: one layer at a time).

- **H1 — our own meter and adaptation.**
  - Meter: at the combine, the lit picture before the tone curve, divided by Fox's exposure (scene light, not exposed light).
    Reduced on the GPU to a small fixed grid (e.g. 64 x 36, so resolution independent), log luminance, centre-weighted
    (a broad Gaussian round the view centre plus some periphery), a histogram with the darkest and brightest few per cent left
    out (a small bright breach or the sky must not set the exposure alone).
  - Absolute scale: one constant from Fox units to cd/m^2, fitted in H0 from the sun (clear-day sunlit ground is a few
    thousand cd/m^2), so the photopic / mesopic / scotopic thresholds mean something.
  - Partial adaptation: the target exposure brings a scene only part of the way to the daylight look: on screen the brightness
    falls by (1 - c) x the scene's fall, c ~ 0.6-0.75 by day, less in mesopic light (the automatic key of Krawczyk 2005 is
    the reference shape). Outdoors by day = today's EV 0 look.
  - Time: asymmetric, frame-rate independent (exp(-dt / tau) on the real dt): towards brighter tau ~0.3-1 s; towards darker
    two phases, e.g. ~3-5 s then ~30-60 s (real eyes take minutes; a "realism" slider stretches or squeezes it). Paused in
    photo mode and in the menus; reset after loads (as NATURAL does when dt > 3 s).
  - Where the state lives: a tiny GPU buffer updated by one thread a frame; the combine reads it directly (no readback lag).
    The sky model and backdrop either read the same buffer or a 1-frame CPU copy; land and sky must never disagree.
- **H2 — local adaptation (seeing the room and the window together).** A low-resolution log-luminance map of the same frame,
  blurred edge-aware (bilateral grid or guided filter, no history so nothing ghosts), and per pixel a gentle factor
  (local / global)^(-alpha), alpha ~ 0.3, clamped to about +-2 EV: large bright and dark areas move towards each other, edges
  and texture keep their contrast. This is what keeps a sun patch and the room it lights both readable.
- **H3 — night vision.** From the adapted luminance: a rod share s = 0.04 / (0.04 + L) (Krawczyk 2005), colour blended
  towards a slightly blue-shifted grey by s, only in mesopic and scotopic light; optional loss of fine detail at scotopic levels
  later. Depends on H0's absolute scale and on how much Fox already lifts nights (our night limit).
- **H4 — dazzle.** The bloom's strength (our bloom copy) raised by how much brighter a pixel is than what the eye is adapted
  to, mostly in the first second after stepping into light; a bright breach seen from a dark room glares a little.
- **Menu:** Light > Eye Adaptation gains HUMAN; under it, indented, Local Adaptation, Night Vision and Dazzle (OFF / ON), and
  under Advanced the adaptation speed and how much the eye compensates. ENHANCED keeps NATURAL until HUMAN passes its tests.

### Build order and gates

0. **H0 — measurement (offline, no game change).**
   - The cd/m^2 constant from the snapshots' sun pass; the meter's value (centre-weighted, percentile-clipped) on today's
     snapshots `20261023_131609/_131632/_131724` and the interior snapshots the human takes (a room with a breach of sun).
   - With the path-traced truth of those interiors: what each scene's light really is, and so the exposure H1 would pick
     after adaptation. A table: outdoor day, tent shade, interior with a breach, night.
   - Go / no-go: H1's settled exposure differs from NATURAL's by at least 1 EV indoors (else a slider on NATURAL is enough).
1. **H1.** Offline: the adaptation on a recorded walk (a log-only build first writes the meter once a second; the curve is
   then simulated offline at 30 / 60 / 144 fps: the same result within 2 %). Human A/B: sunlight into a dark shed and back out;
   overcast; dusk. Budget <= 0.1 ms.
2. **H2.** Offline on snapshots (the emulator applies the local factor to the snapshot's picture): no halo wider than a few
   pixels at window and door edges, interior detail visible with the breach in view. Human A/B in the breach room. Budget
   <= 0.4 ms.
3. **H3.** Night snapshots: colour unchanged above the mesopic threshold (bit for bit by day). Human A/B at night.
4. **H4.** Human A/B stepping out of a tunnel or shed. Budget ~0.05 ms.

Budgets are measured into `bench_report.md` on the laptop (the measuring tool, not the target).

### Alternatives

- **Keep NATURAL** and only tune it: it cannot brighten a room by itself and it follows Fox's meter, which lifts nights and
  interiors its own way.
- **A camera auto exposure** (histogram, symmetric speeds, full compensation, as most engines ship): looks like a camera, every
  room ends as bright as outside; not how eyes work.
- **The full physiological model** (Pattanaik 2000: cone and rod bleaching per pixel): heavy and many parameters for little
  visible gain over H1-H4.
- **Fixed exposure (OFF)**: right for a camera on a tripod, near-black rooms; it stays as an option.

### Consequences

- Interiors and nights change look: rooms slowly brighten as the eyes adapt, but stay darker than daylight; the colour of the
  bounce (ADR-0029 / the voxel GI) becomes visible as the exposure rises, so the bounce strength must be right indoors first
  (interior snapshots, path tracer).
- Fox's interior ambient is 16-60x brighter than physical light (2026-10-16): with HUMAN metering the real picture, a lifted
  interior gets less adaptation. Which light owns interiors (Fox's ambient, the voxel GI, an interior lift) is decided with
  the interior measurement, not here.
- Risk: exposure "breathing" when turning past windows; guarded by the centre weighting, the percentile clipping and the slow
  dark phase. Guards: every layer off by default, NATURAL and OFF unchanged, safe-defaults resets to NATURAL.


### Amendment 1 (2026-10-24): H0 measured: go, but interior light comes first

Data: the human's two room snapshots `20261024_103702` / `_103725` (a stone house, two windows and a door, sun patches on
the floor; 2560 x 1440; Eye adaptation GAME) and the three outdoor ones of 2026-10-23, all path-traced (`tools/ref_run.py`,
rooms at 128 spp, 4 bounces, 2 seeds). Meter and scale: `tools/eye_h0.py`.
- **Scale (LIKELY):** 1.30 cd/m^2 per Fox unit (before exposure), from the two high-sun snapshots (1.25, 1.35) against a
  clear sky's direct sun at their elevation. The game dims a low sun far more than the sky does (its sun at 26 deg is a third
  of its sun at 43 deg; real sunlight drops ~15 %), so low-sun frames do not set it.
- **Meter (VERIFIED on these frames):** outdoors 600-4000 cd/m^2 (game's light) and 330-2700 (truth); the room 20 and 2
  cd/m^2 (game; the sun dimmed 15x between the two captures, 23 s apart) and 8 and 1 (truth). Plausible against real scenes
  (sunny outdoor 10^3-10^4, a dim room with small windows ~10).
- **Compensation (VERIFIED, first room capture):** the scene drops ~6.8 EV from outdoors into the room. OFF shows that drop
  in full (the room near black); the game's own exposure showed it as 3.7 EV darker (about half compensated, not settled:
  its exposure rose another 3.6x by the second capture). HUMAN with c ~0.7 would show ~2.4 EV darker: ~1.3 EV brighter than
  the game, ~5 EV brighter than OFF. **Go** (the gate was 1 EV), with the caveat of one room and an unsettled exposure.
- **But:** the game's light in the room is 2-2.4x the truth's, and of the wrong kind (ADR-0029 amendment 2026-10-24). An eye
  model on top of the game's interior light would adapt to the wrong light. The interior light comes first.

### Amendment 2 (2026-10-25): H1 built (in game, off by default)

Human: "Yes: build H1 (HUMAN eye adaptation: our own centre-weighted meter, partial compensation c 0.7, fast to bright / slow
two-step to dark), off by default as Light > Eye Adaptation: HUMAN, with a once-a-second log line for tuning; then deploy."
- **Built:** `src/shaders/custom/eye_meter_cs.hlsl` + `src/plugin/mgsvcs_eye.h`.
  - Meter, right after the combine draw (gi_draw and tone_params_draw): 128 x 72 cells of 4 points on the combine target's
    alpha (Fox's own meter input, sqrt(L / 32), 8-bit), divided by Fox's exposure of this frame; sky (depth 0) left out; the
    log-average per cell (a point at alpha 0 counts as 0.2 of a step); weight 0.2 + Gaussian, sigma 0.3 of the width; a
    128-bin log2 histogram (4 bins a stop from 2^-14). It is read back on the immediate context (3 staging buffers,
    DO_NOT_WAIT: it never stalls), and the 5-90 % weight band is log-averaged (H0's meter).
  - Eye: its level A follows the meter. Toward brighter light tau 0.5 s; toward darker light 4 s while more than 1 stop away,
    then 40 s. Held in photo mode; starts adapted after a gap of more than 3 s.
  - Exposure: E = 8e-5 x 2^(Exposure slider - 0.7 (A - log2(3000 / 1.29))); the combine factor = E / Fox's exposure
    (1/1024..1024), with photo mode's Exposure on top. Until the first reading, the game's own exposure is used.
  - The reference 3000 cd/m^2 is the meter reading at which the game's own exposure is 8e-5 on the clear-day frames
    (between 131632 and 131724).
- **The meter input is coarse in the dark (VERIFIED offline):** in the second room frame `20261024_103725` the game's exposure
  was still rising, and the room's points sat at 1-2 of the alpha's 255 levels. Black points then fell into the bottom bin
  (-14 stops) and the meter read 0.78 stop low. Counting alpha 0 as 0.2 of a step fixed it. A plain (not log) average per cell
  read 0.06-0.09 stop high; the cells now log-average.
- **Offline check** (`tools/eye_h1_check.py`, the plugin's maths on the five H0 snapshots):
  - The in-game path is within 0.016 stop of H0's exact meter (PASS, gate 0.1).
  - Settled HUMAN exposure vs the game's own: clear day -0.00 / -0.02 EV; low sun +0.52; rooms +1.69 / +1.97 EV brighter
    (the game had not settled there).
  - Once settled, the room is 2.05 stops below outdoors (OFF 6.83, the game about 3.7).
  - Walking in (2265 to 20 cd/m^2), against the settled room: -4.8 stops at once, -1.8 after 4 s, -0.7 after 8 s, -0.4
    after 30 s, -0.1 after 90 s.
  - Walking out: +4.7 stops at once, +1.7 after 0.5 s, +0.6 after 1 s, +0.1 after 2 s.
  - The rule at 30 / 60 / 144 fps: worst 0.002 stop (PASS, gate 2 %). The 3-frame read-back adds a lag of about 0.1 s at 30 fps
    (0.02 s at 144).
- **Menu:** Light > Eye Adaptation gains HUMAN (index 3, saved as `[ui] eye_adaptation = 3`; GAME / NATURAL / OFF unchanged).
  Its brightness is Advanced > Exposure (that slider now applies to OFF and HUMAN). "All off" and the lighting safe-defaults
  button turn HUMAN off.
- **INI** (`[exposure]`, INI only: the repo's values on every deploy): human_c, human_up_seconds, human_dark_fast_seconds,
  human_dark_slow_seconds, human_dark_split_ev, human_reference, human_log. Log: `mgsvcs_core: eye HUMAN: ...` once a second
  (meter, eye level, step, exposure in EV vs a clear day, ours and the game's, factor).
- **Not yet:** tested in game; the cost is unmeasured (one 8 x 9-group dispatch, expected < 0.05 ms). fxc 0.07 s; built (/WX);
  deployed 2026-10-25 22:23. Amendment 1's caveat stands: indoors HUMAN adapts to the game's fill light (2-2.4x the truth's).

### Amendment 3 (2026-10-28): nights, and the eye under the lighting add-on's HDR

Human: "at night is way to light (moon is producing way to light), and eye adaption is not wokring", then "Yes, build it".
- **Why the eye did nothing.**
  - With the add-on's HDR on, the game creates each volumetric-fog combine twice (two objects, the same bytecode) and binds
    the one we did not keep (`g_waterVolFogPs` held the last).
  - So `eye_companion_combine` never ran: no eye lines in the 2026-10-28 18:18 session with HUMAN set, and the river's
    "main depth 0x0, combine frames 0".
  - With HDR off (b94d5406) the eye did run: the 10-28 afternoon sessions logged it.
  - Fix: `water_is_volfog` checks every object of each kind (the current one plus three earlier ones), for the water and
    for the eye.
  - New log line every 10 s: `volumetric-fog combine binds: N of objects we hold, M of others`. M should be 0.
- **Why nights are bright.**
  - The game's exposure is 0.004-0.03 at night and 5e-5-2e-4 by day (the 2026-10 world-state logs): it lifts a moonlit
    night about 7 stops, to near daylight.
  - On screen (light x exposure), vanilla moonlight is about 0.05-0.15 against the sun's about 2: roughly 4 stops below.
  - NATURAL's night limit (`night_strength` 0.09) took back about half a stop (factor 0.70 at night in those logs).
  - Its "day" was the lowest exposure seen in the session, so a session starting at night got no limit at all.
- **Night darkness** (`[exposure] night_darkness`, stops, 3 by default; menu: Light > Eye Adaptation > Night darkness,
  `[ui] night_stops`, a new key so the old 0-1 value is not read): the darkening is `night_darkness x (1 - g_atmo.day)`.
  - It follows the time of day.
  - Capped at the game's lift above the day's exposure: the lowest seen in full day this session, else 4e-5.
  - NATURAL: multiplies the factor, outside `max_darken`.
  - HUMAN: adds only what its partial adaptation does not already leave: `(1 - human_c) x` the drop below the reference.
  - GAME and OFF: unchanged.
  - The old night limit applies only while `night_darkness` is 0.
- **The moon's lift** (the add-on, ADR-0070 am. 3 code):
  - The sun pass and the GI hits raised the game's light toward the clear weather's level, by up to 8 times.
  - That ratio is held from the sun's clear weather, so at night it lifted the moon too.
  - The plugin now sends its day weight in the cloud rows (row 14 w = 1 + day), and the lift is weighted by it: none while
    the light is the moon.
- **Not measured:** the moonlit ground against the shade (the game's light level is not read back in companion mode).
  HUMAN's meter line (`eye HUMAN: meter ... cd/m2`, once a second) gives the whole scene's level by night and by day; the
  eye's 10 s line now has the night EV, the day weight and the day exposure.
- Built (/WX), the add-on with DXC, the sun pass with fxc (4 variants). Deployed 2026-10-28 19:02, untested.
- **Same day, 19:1x, the human playing on that build:**
  - `volumetric-fog combine binds: ~990 of objects we hold, 0 of others`, but still no eye lines with HUMAN set.
  - The second cause: with its GI on, the add-on skips the game's combine `Draw` and redraws it with `DrawInstanced`
    (indirect_light.cpp `drawResolveForGlobal`). We did not hook DrawInstanced in companion mode, and HookDraw never saw it.
  - The afternoon sessions where the eye ran had the GI off.
  - Fix: `DrawInstanced` patched in companion mode (that slot only, when no older feature patched it).
  - HookDrawInstanced calls `eye_companion_combine_instanced`: one instance, the combine bound. It notes the water's main
    depth, then runs the eye as at the Draw.
  - The 10 s eye line counts those as "redrawn by its GI". Built; deploy waits for the game to close.

### Amendment 4 (2026-10-29): HUMAN's meter never read back under the lighting add-on

- **The first 1.9.0 session (and the 1.8.0 one before it):** the combine was found every time ("1100 combine draws (1100
  redrawn by its GI)", binds "0 of others"). But there was not one "eye HUMAN: meter" line (`human_log = 1`), so
  `eye_human_factor` never passed "waiting for the meter" and returned 0.
  - The factor's 0.95 values were the weather hold alone.
  - The night darkness showed 0 EV at 03:45, because it is only worked out inside the eye.
- **Cause:** `eye_readback` ran only after `HookExecuteCommandList` on the immediate context, which never runs under the
  add-on (the walls' trap, ADR-0062 am. 6). The meter dispatched; its histogram was never collected.
- **Fix:** `eye_readback` also runs from `companion_present` (the native immediate context). It never waits, so a second
  call is harmless.
- **Also, on suspicion (about 110 combines a second):**
  - Only the main view's combine (the largest target, within 10 %) drives the eye. Another view's combine is drawn as it
    is: no factor, curve or meter.
  - A main-view combine whose scene constants can't be read keeps the last good factor for 0.5 s, not 0 ("off").
  - The 10 s line counts both cases ("of another view, main WxH; scene constants unread at N").
- Built and deployed 2026-10-29 ~11:0x. Untested.

### Amendment 5 (2026-10-30, human: "Eye adaption is not working properly") — photo mode held a night eye over the day

- **Seen (10-30 log, the session of ~10:1x):**
  - Am. 4 works: HUMAN metered once a second under the add-on, and at night it sat about 1 stop below the game.
  - Then the time was set to day inside photo mode. Photo mode holds the eye, so it stayed at 1.14 cd/m² while the meter
    read 300-750 cd/m². The exposure stayed +7.95 EV against a clear day, a factor of 125-222: the picture was white for as
    long as photo mode was open.
  - The same cause explains the 10-29 overshoot after a time skip (factor 235).
  - The human then switched to NATURAL with Adaptation strength 0, which is the game's own adaptation (factor 1.000).
- **Fix:** photo mode still holds the eye while the meter stays within `[exposure] human_photo_snap_ev` (2.5 stops) of it,
  which covers framing the shot. Once the meter has stayed further away than that for 0.5 s, the eye re-adapts at once.
  - Log phase: "re-adapted (photo mode: the light changed)".
- Built and deployed 2026-10-30 11:3x. Untested; HUMAN must be chosen again in Light > Eye Adaptation.
---

## ADR-0062 — Wall relief: parallax on Fox's brick, stone and plaster walls, chosen from the game's own textures

**Status:** ACCEPTED 2026-10-23 (human: "Approve ADR-0062. Start W1 and W2 now"). W1 and W2 built, offline tests PASS, not deployed yet. Asked for: "I want mostly houses that have solid brick walls, and that type of stuff that looks good with POM"; "isn't there a better way, more automatic, that checks MGSV texture data".
**Built (2026-10-23):** W1 `src/plugin/mgsvcs_wall_relief.h` + `src/ini/mgsvcs_wall_relief.txt` (74 fingerprints from `tools/tex_fingerprints.py --allowlist`): recognition in HookCreateTexture2D from the texture's initial data, a table texture object -> list index (`wall_relief_lookup` for W4), log lines per recognised name and the counts of compressed textures created with / without their data (`[wall_relief] enable = 1`, `log = 1`: no visual change). `tests/emu/run_wall_relief_emu.bat`: 3 picked textures recognised (rows padded, 512 x 1024 included), a rock not, a reused address forgotten: PASS. W2 texture mode of the relief build (`relief_create_pool`, `relief_build_texture`; `cs_slopes` samples the texture at the grid's centres, y slopes x height / width): `tests/emu/run_wall_height_emu.bat` GPU vs `tools/relief_reference.py --texture` on wall071 held at 1024 / 512 / 256, wall023_a2 (512 x 1024) and tnwl003: max 0.0035 sigma, PASS; the atlas build unchanged (`run_relief_emu.bat` PASS, 0.0047 sigma).
**Date:** 2026-10-23
**Phase:** follow-up of ADR-0054 (ground relief), same height build and march

**Context.** Recon in `analysis/surface_relief_scan.md`. A read-only scan of the Afghanistan / Africa environment data (967 normal maps, 2,843 models, 6,767 material instances) scored every normal map for POM (repeats, depth, crisp edges, brick grid); the human ticked 74 in a gallery (`analysis/surface_relief/picks_20261023.txt`): brick, coursed and stacked stone, mud plaster, tin, a few floors and roads. All 74 repeat (one height per texture, the ground's periodic integration works unchanged); 61 are 512 x 512. They are used 540 times; three Fox techniques draw 85 % of their triangles: an unresolved Blinn-slot technique (hash `18ecaba1dbcf`, 37 %), `fox3DDF_Blin_SubNorm_LNM` (28 %), `fox3DDF_Blin_LNM` (20 %). VERIFIED (`tools/rdc_tex_fingerprints.py` on `4wd_night`): the game uploads the files' BC blocks unchanged: 51 of 319 textures in the frame match the unpacked files by the FNV-1a 64 of their 16-texel-wide mip, even where the game holds them at half or a quarter of the file size (texture setting / streaming).

**Decision (proposed).** One system, data-driven, off by default:
1. **Allow-list by fingerprint.** `tools/tex_fingerprints.py` turns the picks into a small data file (fingerprint, depth scale): numbers only, no game data. In game, the first time a model draw binds an unknown normal map, its 16-wide mip is copied and read back on the immediate context (the 7b19461 path), hashed and looked up once.
2. **Heights on the GPU** from the bound texture, at the size the game holds: the ADR-0054 build chain generalised from 16 atlas layers to single textures (cached per texture, R16F + mips, ~0.7 MB at 512; evicted when unused).
3. **Our copies of the three Fox pixel shaders** (and their runtime variants: `_nu`, `_nmu`, two-sided), each matched to Fox in an emulator before anything is added, as the terrain PS was; then the march (ADR-0054's, in the material's UV space, per-draw on/off and depth from step 1, faded with distance).
4. WORLD menu row "Wall detail" OFF / ON + intensity; developer tools A/B.

**Steps.** W0 (human): one RenderDoc capture, mods off, close to brick / stone walls in an Afghan village: names the runtime shader of `18ecaba1dbcf` and is the offline test frame. W1 allow-list file + in-game recognition (small). W2 single-texture height build + emulator vs the numpy reference (small, reuses the chain). W3 the three shader ports, matched to Fox (largest; ~6-9 pixel shaders with variants). W4 the march in the ports + offline check of sign and scale (medium). W5 in game: menu, A/B, frame time.
**Later:** shadows inside the relief (horizon from the march: mortar lines in shade, the biggest gain on walls); the layered cliff / rock shaders (`blin_ly_sbl_2snm`, `blin_lym_subnm`); more picks (the scan and gallery rerun in minutes).
**Not covered:** outlines stay flat (POM); Mother Base (its structures use trim sheets and atlases, poor fit).
**Amendment 1 (2026-10-23, human: "isn't there a better way, since you already know the textures to use?"):** W0 dropped:
the existing captures answer it (`analysis/surface_relief_scan.md` "Offline answers"). `18ecaba1dbcf` = `fox3ddf_blin_decal`
(the model decal layers, blended over the wall); the three shaders are `fox3ddf_blin`, `fox3ddf_blin_subnorm`,
`fox3ddf_blin_decal` with their variants, all present in captures already on disk (W3 needs no new frame: a port is
checked against Fox's maths on any draw of that shader). Fox creates compressed textures empty and uploads later (320 of
321), so W1 recognition moves from texture creation to the first draw of those shaders: the bound normal map's 16-wide
mip is copied and read back once (W1b); creation only marks an address as unknown again.
**Amendment 2 (2026-10-23, W3 done differently):** no hand port. Fox's pixel shaders carry their whole HLSL in the SDBG
debug chunk; the plugin takes it from the bytecode at CreatePixelShader (`mgsvcs_fox_source.h`), changes only Fox's own
parallax node `NGetParallaxUV` (every texture read of these shaders goes through it) and the call site's view vector,
and compiles it (~0.04 s a shader). Nothing of Fox's is kept in the repository. VERIFIED (`run_blinn_ps_emu.bat`): the
six shaders compiled again unchanged match Fox bit for bit on the three targets, with Fox's compile-line macros per shader
(none; `_subnorm_nmu` USE_NRMMASKUV; `_decal` USE_DECAL): the plugin rebuilds only hashes in that verified table
(`_nc` not yet). The same patch can later serve every Fox model shader that has the node (rocks, cliffs).
**Amendment 3 (2026-10-23, W4 built; human: "Start W4: patch Fox's parallax node with the march, offline test first"):**
`src/shaders/custom/wall_relief_march.hlsli` is pasted in front of Fox's node by `fox_patch_parallax`
(`mgsvcs_fox_source.h`): the node's body becomes the march, and its two inputs Fox sets to 0 carry the tangent-space
view ray and the distance fade (view ray from VPOS + Fox's projectionParam, as the ground relief). Heights = W2's
texture mode (carved <= 0, grid texels along u, square texels assumed). Fades: distance (20 -> 50 m) and the height mip
(full to lod 2, gone at 4: past that the march would only slide the texture by the mean depth, seen on the far draws of
the test frame). VERIFIED offline (`run_blinn_ps_emu.bat`, 4wd_night, 9 draws, 6 shaders): relief off = Fox to 1/255 on
at most 4 isolated values per draw (fox3ddf_blin: 0), the same in skip-optimisation and O3, so the driver's compile of
a different program, not the patch (the eye-blend node ignores the parallax inputs); the plugin binds the patched
shader only on listed walls with the relief on. Fox's tangent frame (TEXCOORD5-7) is view space with the tangent along
+dP/du and the binormal along -dP/dv (as the terrain's; |cos| 0.90-0.99 against the screen derivatives) on every pixel
except mirrored uv islands (eid 3272: 26 %, both flipped), so the march takes the two signs per pixel from the
derivatives. A test wall (our vertex shader, Fox's patched fox3ddf_blin, cm_afgh_wall071) at 55 and 75 degrees: bricks
stand out and hide the mortar; at grazing angles the mortar smears (the usual parallax stretch: side_max, deepest).
The patched compile is about 35 ms a shader (cached on disk after). Plugin (`mgsvcs_wall_relief.h`, `WallReliefScope`
in the two indexed-draw hooks): at a draw whose t1 is listed, the entry's heights are built on that draw's context
(one pool, a slice per list entry, one build per 50 ms), the patched shader is bound past the PSSetShader hook (the
draw's other hooks still see Fox's), with b11 (the texture's constants), b12 (the frame's, from Fox's VS scene
constants), t13 / s13 (heights); Fox's bindings back after the draw. `[wall_relief] visual = 0` (Developer tools >
Wall relief (testing)); the snapshot's Fox pass turns it off. Not yet seen in game; `_nc` still not patched; scale per
texture (metres per repeat) is the artist's mapping, unknown: depth is in texels of the texture, like the ground.
**Amendment 4 (2026-10-24, in game; human: "It worked", then "Add that to the menu, with a wip tag/note"):** the first
launch with W1b froze on the Konami screen: a deadlock, not the server stall (log silent, no frames; thread dump: two game
workers on the wall relief's SRW lock). `wall_relief_note_draw` held the lock while `wall_relief_request` created the
read-back's staging texture, and that creation came back through our `HookCreateTexture2D` into `wall_relief_on_create`,
which took the lock again. Fixed: the creation is marked (`t_wrCreating`) and `wall_relief_on_create` skips textures a
shader cannot read. `run_wall_relief_emu.bat` now hooks the device's CreateTexture2D as the plugin does, with a 30 s
watchdog (it fails without the fix). VERIFIED in game after the fix (log): 26 listed textures found, heights built for 10,
about 860,000 wall draws with the march, none skipped for want of Fox's projection. W5 (first part): the end-user menu's
WORLD page has "3D Walls (WIP)" (on / off, with a work-in-progress note; Intensity LOW / MEDIUM / HIGH = strength 0.5 / 1
/ 1.6), saved to `[wall_relief] visual` / `strength` (kept by deploys); the developer controls are a collapsed
"WALL RELIEF (WIP, ADR-0062)" header above LIGHTING V1. Still open: the human's verdict on the look and the slider values, the frame time, `_nc`.
**Amendment 5 (2026-10-28, rocks and cliffs; human: "How about rocks/cliffs ... deal with cliffs/Rocks first"):** R0
offline done. Afghan cliffs = `fox3ddf_blin_ly_sbl_2snm_nu` (PS `709aad56cac3109a`, compile line USE_SRGB_BLEND; 26 % of
4wd_night's frame), field rocks = `fox3ddf_blin_lym_subnm_nu` (PS `9eb0160f77826c1a`, none; 11 % of phase2a_field):
both rebuild bit-exact from their source and take the W4 patch unchanged (relief off = Fox to 1/255 on a few values).
Their layout differs from the walls: albedo on `inBaseUV.xy` (the node's uv, tiling), the main normal map and the layer
mask on `inBaseUV.zw` (0..1: one unique map per model, its big shapes), tiling detail normal maps on zw x Fox's
`m_materials[2 / 3].yz` (8-34 repeats) weighted by the mask (rocks: `g_tex_subNormal` t5 x mask.y; cliffs: t5 x mask.x +
`g_tex_subNormal_Small` t6 x mask.y), the layer albedo on `inSubUV`. Built (`wall_relief_march.hlsli` WR_MODE 1 / 2,
`fox_patch_parallax` adds the shift to ps_main's zw and sub reads): the march runs in zw over the detail heights (and,
weighted, the main map's: wrt1.zw), then moves all three uv sets together through their screen derivatives (zw ->
screen -> xy / sub); v per u of zw from the derivatives (a cliff's zw is stretched 12:1); a depth cap in metres
(wrf3.x, metres per zw unit from the derivatives), because the main map's texels span tens of cm on a cliff. VERIFIED
offline (`run_blinn_ps_emu.bat` on `4wd_night_rock` + `phase2a_field_exhigh_rock`, new exports): Fox's frame belongs
to zw (tangent +u, binormal -v on 100 % of pixels); detail heights alone move the picture little (fine grain, faded out
past their mip); with the main map at weight 1 and a 3-8 cm cap the rock's slabs and the cliff move coherently, no
seams seen; uncapped (5 main texels on a cliff = ~1 m) it smears badly. Close-ups (our vertex shader, the draws' own
textures and material, 2 m away): a gentle relief, much softer than bricks. Next, R1 in the plugin: the two hashes ->
modes, heights per texture at first draw for t5 / t6 / t1 of those shaders (no allow-list), b11 cached per texture
triple, the frame buffer grown to 64 bytes (wrf3, also for walls), WORLD > "3D Rocks (WIP)" off by default with its own
depth cap and main-map weight; then frame time in game. Other variants of the two families (`_mu`, `_clone`, ...) are
added when the log shows them.
**Amendment 6 (2026-10-28, human after the first rocks test: "is not much noticeable, if not anything noticeable. Also
turns out the 3d walls were not working since we changed to new lighting"):** R1 built and deployed (WORLD > 3D Rocks
(WIP); no list; heights per texture into 128 pool slices after the wall list's; rock strength in wrt0.z; the rock
switch kept out of the live-switch list, which companion mode zeroes, and asks `menu_all_off_now()` instead). In game the
rock shader was patched and 14 rock textures got heights. The walls: since ADR-0070's companion mode the read-backs of
the wall recognition and of the ground relief (its lift statistics: "lift stats now 0" in every companion session,
"now 1" before) were never mapped: they wait for HookExecuteCommandList on the immediate context, which under the
lighting add-on is never reached there, although the hook is installed. Fixed: they are also tried at Fox's own draws on
the immediate context, once per 16 ms (`wall_relief_immediate_tick`). First only in the indexed-draw hooks: the human's
next test still had no walls and the log no tick (Fox's immediate context issues plain Draw calls, its full-screen
passes; the geometry is indexed on deferred contexts); then also at the top of HookDraw. The 30 s summary is now written
from the draw hooks too (with the read-backs still waiting), so the next log shows walls found, rock draws with the march
and draws skipped for want of Fox's projection. `run_wall_relief_emu.bat` PASS. That log: none of our hooks sees the
native immediate context under the add-on at all (16 read-backs waiting, no tick line), while rock draws did march
(18,620). Fixed by one line at the top of `companion_present` (the add-on's once-a-frame callback on the native context;
the lighting session's ADR-0070 function, uncommitted when this was added). Human after it: "walls work".
**Amendment 7 (2026-10-28, human: walls "look good, but the cliffs and rocks don't, the difference is almost null";
"Try crevice shading"):** the rocks' parallax is real but small where rocks are seen (a 5 cm carve moves the picture a
pixel or two at 20-50 m, and soft rock has no step edges to read). Crevice shading uses the same heights another way: in
the layered march (`WrCavity`) the albedo Fox hands to its G-buffer is darkened where the heights lie below their
neighbourhood (the same heights wrf3.w mips coarser), in metres from the derivatives, half dark at wrf3.z, x strength
wrf3.y, soft response; out to twice the march's "gone at" distance, with the march off too (rock strength 0). The patch
puts WR_ALBEDO_POST before Fox's NNormalGBufferOut (empty for walls). Geometry, silhouettes and shadow maps unchanged.
Offline (field capture, real distances; crevices only): a first try (2.5 mips, full dark at 2 cm, 0.6) made hard-edged
blotches on the cliff; 1-1.5 mips with the soft response follows cracks and gullies (mean change 14-19 / 255 on half
the pixels). Shipped defaults 1.5 mips, half dark at 3 cm, 0.5; walls and patch-off unchanged (`run_blinn_ps_emu.bat`
PASS). Plugin: `[wall_relief] rock_crevices` (0) / `rock_crevice_strength` / `_depth` / `_blur`; WORLD > "Rock
Crevices (WIP)" + Intensity (0.3 / 0.5 / 0.7), kept by deploys; developer sliders. Deployed 2026-10-28, not yet seen in
game. ARCHIVED the same day (human: "Crevice shading is not the answer, you can remove it"): the WORLD rows and the
deploy keys removed, `rock_crevices = 0`, the code kept behind the developer tools' archived checkbox.
**Amendment 8 (2026-10-28, human: "How about pom/tesselation, do you think we have enough information to improve it,
like we did with terrain?", then "Start offline test"): rock / cliff tessellation, offline only.** Fox's rock and cliff
meshes are coarse (65-440 triangles for 15-53 m, edges 1.4-6 m); their detail is all in the textures. Fox's two vertex
shaders carry their source too (rebuilt bit-exact, no defines); `src/shaders/custom/rock_tess.hlsli` is appended to it:
`vs_tess` runs Fox's `vs_main` unchanged, `hs_main` splits each triangle by its edges' length on screen (8 px target,
fractional odd), `ds_main` interpolates Fox's outputs and moves the point along the normal by the main normal map's
heights (the relief pool, texture mode), then projects with Fox's matrix. The rock G-buffer draws test and write depth
(`DEPTH 1 1 7`), so moved geometry needs no equal pre-pass. Learned on the way (`tests/emu/rock_tess_emu.cpp`, both
captures, six draws):
- per triangle metres-per-uv and mip opened cracks along every edge (48-80 px at the view, 622-749 px at 4x); everything
  that decides the displacement must come from the vertices: a per-vertex buffer (t14, by SV_VertexID) holds metres per
  zw unit (mean over the triangles at that position), a seam flag, an open-edge flag and a stretch weight; the mip comes
  from the point's distance and the domain-point spacing. Holes now 0-2 px on all six draws.
- the relief build puts 0 at the top of the heights, ~2 sd above their mean (-2.2 to -2.4 texels): used as is, the
  whole surface sank to the cap. Centred on the slice's mean (its last mip) and softly limited either way
  (x / sqrt(1 + (x / limit)^2), 0.3 m), the relief goes in and out of Fox's surface, which is the sculpt's average; sd
  18-30 cm on these maps.
- holding open edges froze whole 2-6 m triangles; off by default (rt2.y), the outline is the point. Stretch: against
  the mesh's own median texel ratio (one cliff's whole map is stretched by design), 2x-3x off held.
Result: the outlines and the depth buffer carry the relief (ledges on the boulders' sides, a bumpy cliff top); Fox's
lighting is unchanged (the normal maps), so the still picture changes little away from edges; full strength smears the
albedo on steep new walls of one cliff, half strength less. Not built into the plugin. Open for the plugin: the
per-vertex buffer per mesh (a compute pass over Fox's vertex and index buffers, cached by buffer), SV_VertexID under
indexed draws (base vertex), the sun-shadow pass (undisplaced; rocks are closed, so Fox's front-face culling there should
keep carved points lit; to check in a capture), the frame time.
STOPPED the same day (human on the comparison sheet: "it doesn't really work that good"). Offline only: nothing was
built into the plugin. `rock_tess.hlsli`, `rock_tess_emu.cpp` and `run_rock_tess_emu.bat` are kept as the record and
as a base if rocks get geometry again. The rocks stay with R1's parallax (WORLD > 3D Rocks (WIP), off by default).
**Amendment 9 (2026-10-29): the list grows to 179 textures (second picker).** Human: "I want to focus on terrain and
wall textures again, because there are still several textures and decals that arent 3d"; a second page
(`tools/relief_gallery.py`, same scan, all 967 normal maps, the 74 picks shown as done, per card the share of its material
uses drawn by a shader this ADR patches); 123 ticked. 105 of them are drawn wholly (97) or partly (8) by the Blinn,
two-sided, detail-normal or decal shaders and join `src/ini/mgsvcs_wall_relief.txt` (`analysis/surface_relief/
picks_20261029.txt`; `tex_fingerprints.py --allowlist` takes several picks files; the first 74 lines unchanged). The
other 18 (mostly layered rock and cliff shaders, Afghan and Africa) wait for another Fox shader to be patched. New:
walls 43, decals 36 (wall and road cracks, patches), rocks, rubble and gravel 26; 76 of the 105 do not tile
(trims, decal sheets: the periodic height build may seam at their edges); three are 512 x 128 (aspect 4, new: added to
`run_wall_height_emu.bat` with a wall decal and an Africa mud wall). Checked against all 1,943 unpacked textures: one
fingerprint is shared, `afgh_wtct001_br_nrm` with `mafr_wtct002_br_nrm` (same header and small mips: the Africa copy of
the watchtower brick also gets relief). Pool 256 x 256 x (179 + 128 rock) slices, ~54 MB. Recognition test control
changed from `cm_afgh_rock001_nrm` (now picked) to `afgh_clff007_nrm`. WORLD > 3D Walls help text names the new kinds.
Tests PASS (height: 8 cases incl. the aspect-4 decal, max 0.0071 sigma; recognition). Built 10:17, DEPLOYED 2026-10-29 10:20.

---

## ADR-0061 — One screen-space shadow system: contact, mid and far sun shadows and lamp shadows from one core

**Status:** proposed 2026-10-23; X0 (amendment 1): the far and mid jobs stopped; X2 offline (amendment 2): the Bend core loses
to the existing lamp march for lamps, stopped; X1 built anyway at the human's request (amendment 3: NOW TESTING, off); X3
(contact) remains. Human: "let's suggest only other features to improve the lighting, like
improving contact shadows, lights that don't produce shadows, distant shadows if possible with screen space", then "Do it" to
a design before code. Full design: `analysis/screen_shadows_design.md`.
**Date:** 2026-10-23
**Phase:** 5 (lighting), after ADR-0060 (no hardware ray tracing).

### Context

- **Today's shadows without rays:**
  - Sun: the game's cascades (~97 m; ~150 m with N1 `range_mult` 1.5, on in the human's install since 2026-10-23) with
    our soft filter.
  - Contact: Bend Studio's screen-space shadows, sun only, 60 px, faded out at 30-50 m.
  - Terrain: T1 at every distance.
  - Lamps without a game shadow map: a 1 m depth march inside each lamp's draw.
- **Gaps:**
  - No object shadows past the game's maps; Fox's distant pass has its shadow fixed at 1 (VERIFIED).
  - Lamp shadows only 1 m long.
  - Contact shadows of a fixed screen length (useless at 30-100 m); sun only.
  - Masks multiplied instead of taking the darker one.

### Decision

- **One core for every screen-space shadow:** Bend's wavefront march (`bend_sss_gpu.hlsli`), already ported and verified in
  game.
- **Four jobs:**
  - contact (today's);
  - mid (half-res depth, double reach, 30-150 m);
  - far (quarter-res depth, 256-384 px of reach, past the game's map fade, into the sun pass's `FarSunVis` slot where R2a
    was);
  - up to 4 lamps without a game map (full res, one mask channel each).
- **One combination rule:** per light, the darkest of the sources that see objects wins; terrain (T1) multiplies, since the
  maps hold no terrain.
- **One lookup** in `sunvis.hlsli` for every consumer.
- **Stable by construction:** the current frame's depth only (no lag, no history, no dice, nothing keyed by triangle lists).
- **Limits, stated:** casters off screen cast nothing (edge fade; the maps and T1 carry those); front-surface depth only
  (thickness by distance and by G-buffer material class).
- **Steps,** each behind NOW TESTING, off by default, A/B singly:
  - X0: offline score against the path-traced truth with `tools/rt_sun_score.py`. Gates: >= 90 % placed at 100-200 m,
    lit-wrong <= 3 %, jitter <= 0.5 % of pixels > 0.25, far + mid <= 0.7 ms.
  - X1: far sun.
  - X2: lamps.
  - X3: contact and mid.
  - L-SM: lamp shadow maps from re-issued draws, only if X2 is not enough.

### Alternatives

- **Hardware ray tracing (R2a, RTGI's lamp rays):** archived (ADR-0060); it flickered with draw order and culling.
- **Only the game's maps farther (N1):** done as far as it goes. Past ~150 m the same map spread wider gets blurry, and its
  resolution is not raised yet (ADR-0041 can try 16384 later).
- **A cached far shadow map from re-issued draws (S1 rasterized):** sees only what the game draws this frame too, and pops
  when the sun moves (S1's lesson). Screen space is cheaper and holds still; the re-issue stays the lamp option (L-SM).
- **A longer per-pixel march (today's lamp method) for everything:** cost grows with every step and every lamp; Bend's
  wavefront shares samples between pixels.

### Consequences

- **Distant shadows** of what is on screen without rays. Off-screen casters past ~150 m stay unshadowed, and a shadow can
  shrink as its caster leaves the picture (edge fade).
- **Lamps** get real-length shadows from what is on screen; walls behind the camera still leak until L-SM.
- **It touches the sun pass, the contact composite and the lamp shader** (owned by the lighting threads): stage own hunks
  only (shared tree).

### Amendment 1 (2026-10-23): X0, the far and mid jobs miss their gates

Human: "Approved. Start X0." Offline: `tests/emu/sss_emu.cpp` runs the plugin's own Bend shaders on each snapshot's depth and
sun constants; `tools/sss_score.py` scores them against the path-traced sun visibility. Full numbers in
`analysis/screen_shadows_design.md` section 7.

- **Far job, best setting (full res, 120 samples, 0.73 ms):**
  - Canyon at 100-200 m: 72 -> 82 % placed, lit-wrong 27.6 -> 10.2 %. Past 200 m: 84 -> 91 %.
  - It adds ~4 % new false shadows. Desert: 94 -> 95 %.
  - **Misses** the 90 % / 3 % gates on the canyon.
  - Reach, thickness and reduction all land at 79-83 %.
- **Why** (VERIFIED with the ray harness as a measuring tool): rays against only the triangles inside the picture still
  place 98 %. The limit is the front-surface depth: hidden parts of rocks and ledges, and what lies past the screen edge. It
  is not off-screen casters.
- **Cheaper reduced-depth jobs** (0.05-0.22 ms) flicker: 1.7-6.9 % of the far pixels change in a 1-pixel move (gate 0.5 %).
  The full-res job: 0.0-1.1 %, like today's contact shadows.
- **Mid job:** worse than today at 50-100 m (dark-wrong 0.6 -> 4.8 %).
- **Decision (the design's own rule): the far and mid jobs stop.**
  - Distant object shadows come from the game's maps, farther: N1 `range_mult` (1.5, on since 2026-10-23); next, a higher
    map resolution, not built. Terrain comes from T1.
  - X2 (lamps) and X3 (contact) remain, where the full-res core is accurate and stable.
  - The human may still ask for the far job as an off-by-default test.

### Amendment 2 (2026-10-23): X2 offline, the Bend core loses to the existing lamp march; nothing built

Human: "Go with X2: lamp shadows from the Bend core for the 4 most visible lamps without a game shadow map. Offline check first
where possible, then build it off by default." Full numbers in `analysis/screen_shadows_design.md` section 8.

- **Measured** on the only snapshot whose lamps the reference traced (night fire scene: a fire barrel, a hand lamp, a
  floodlight).
  - The truth per lamp: `ref_trace.cpp` `REF_LAMP` / `REF_LAMP_NOSHADOW`.
  - Bend with the new `BEND_POINT_LIGHT` setup, in `sss_emu.cpp`.
  - The game's current lamp march, ported in `tools/sss_lamp_score.py`. Scored with `tools/sss_lamp_batch.py`.
- **Share of the lamps' light placed right:**
  - no shadow 63 %;
  - today's march (1 m) 58 %;
  - Bend 56-57 %;
  - the march with 3 m reach, 0.6 m blocker, 48 steps 62 %.
  - On the one lamp with real shadows to find (the hand lamp): 43 / 50 / 48-51 / 66 %.
- **Why Bend loses:**
  - Its thickness is relative to distance (2.5 cm at 5 m), so crates and rims look paper-thin.
  - It has no lamp body, so housings shadow their surroundings.
  - It is stable (0.5 % in the 1-pixel move) and costs 0.42 ms per lamp; its advantage is cost, not quality.
- **Decision:** X2 (Bend for lamps) stops; nothing is built.
  - The numbers point at the existing march with a longer reach. That needs no code: the menu's sliders already go there.
  - It is the human's call to try it in game: three lamps only, false shadows on the floodlight, cost unmeasured.
  - `BEND_POINT_LIGHT` stays in `bend_setup_cs.hlsl` for the emulator; the game's build does not define it.

### Amendment 3 (2026-10-23): X1 built anyway, off by default, for the human to judge in game

Human: "Yes, build the screen-space far sun shadows (full res, 120 samples, from 80 m) as an off-by-default NOW TESTING switch
so I can judge them in game." Built and deployed; not yet seen in game. Test card: `tests/human/ssfar_x1_card.md`.

- **The pass:** `src/plugin/mgsvcs_ssfar.h` (new).
  - The contact shadows' Bend shaders run once more at Fox's near sun draw: 120 samples, full resolution, the contact job's
    thickness, bilinear threshold and contrast.
  - They have their own compiled shaders, buffers and an R8 mask, so they work with contact shadows off.
  - They are compiled at the first switch-on (fxc 227 + 95 ms).
  - The hook is `sun_bind`: the mask is made at the near draw and bound (t19, settings at b9) for every one of our sun draws,
    near and distant. `cs_draw` unbinds it after each.
- **The shader:** `sun_light_ps.hlsl` `SsFarVis`:
  - shadow = min(shadow, lerp(1, mask, w)), w = saturate((distance - start) / ramp) x strength, before the weather fade.
  - That is exactly the estimate scored in X0.
  - Switch off: b9 is unbound, so it reads zeros and the result is unchanged by construction.
  - The compile time is unchanged (1.6 s, near copy, measured with and without the hunk). The sun emulator could not run:
    no exported sun draw is left on disk.
- **The switch:**
  - `[sun_shadow] screen_far = 0`, with `screen_far_samples 120`, `_start 80`, `_ramp 40` and `_strength 1.0`.
  - Menu: the first item of Developer tools > NOW TESTING (switch, start, strength, status).
  - In the safe-defaults reset.
- **Found on the way (VERIFIED):** `tools/deploy.py` resets every INI key that is not in `MENU_SAVED_KEYS` to the repo's value.
  - This morning's `range_mult = 1.5` in the human's install had gone back to 0 at this deploy.
  - `range_mult` and the `screen_far*` keys are now kept, and the human's 1.5 is restored.
- **Human verdict 2026-10-23:** "The far shadows work great!" X1 stays in NOW TESTING (off by default) until the A/B rounds
  close; next it may become the default.

---

### Amendment 4 (2026-10-23): distant shadows in the end-user menu

Human: "shouldn't distant screen-space shadows be part of the menu screen-space shadows (and below that have each one like
distant shadows, contact shadows)?" after "The far shadows work great!".
- Light > SHADOWS: **Screen-Space Shadows** (no key of its own: turns both below on or off, CUSTOM when they differ), then
  indented **Contact Shadows** (`[ui] contact_shadows`, as before) and **Distant Shadows** (X1, `[ui] distant_shadows`, new,
  kept by deploy). Distant needs PCSS Soft Shadows: SOFT (note in the help box). The ENHANCED preset turns both on.
- The INI default stays off (`[sun_shadow] screen_far = 0`); the menu choice is saved and wins at the next start. The
  developer tools' NOW TESTING switch is the same variable.
- Same day (human: "move Dynamic Light Shadows (lamps) under Screen-Space Shadows as a third sub-row"): Dynamic Light
  Shadows (`[ui] lamp_shadows`) is the third indented row; the Screen-Space Shadows row now turns all three on or off
  (CUSTOM when the available ones differ). Built, deployed.

## ADR-0060 — Lighting without hardware ray tracing: every ray-traced feature archived

**Status:** accepted 2026-10-23 (human). Archives ADR-0042's RT stage, the ray parts of ADR-0056 (S1, W1, G1, the R2a far-ray
fixes) and ADR-0058 (RTGI v3, V3-2 included). ADR-0056 T1 (terrain shadows from a height map) and N1 (the game's shadow range)
are not ray tracing and stay.
**Date:** 2026-10-23
**Phase:** 5 (lighting).

### Context

- **The first in-game test of RTGI v3 (V3-2), 2026-10-23.** Human: "That's not working correctly yet, still lots of issues
  and light is not behaving properly. Let's pause this ray tracing light feature for now."
- **The game log of that session (VERIFIED):**
  - v3 took 19-28 ms on the GPU (offline: 6.8-10 ms).
  - Every status line reported cells or probes with no free slot.
  - Up to 184,000 pixels (a fifth of the screen) were on the moving-object path.
  - Up to 31,000 pixels had no light.
- **Then, 2026-10-23:** "I meant every ray tracing feature, let's archive it for now. For now let's suggest only other features
  to improve the lighting, like improving contact shadows, lights that don't produce shadows, distant shadows if possible with
  screen space, and other suggestions you may have."
- **Earlier problems of the RT stage:**
  - The 2026-10-22 bisection put the flicker in the ray-traced GI.
  - S1 popped.
  - The far ray shadows flickered.
  - RTGI v2 swims.

### Decision

- **Off by default and out of the end-user menu:** every hardware ray-traced feature.
  - Light page > Global illumination: OFF / SCREEN-SPACE. RAY TRACED is removed, and a saved choice 2 reads as SCREEN-SPACE
    (`mgsvcs_ui.h`).
  - Developer tools: one collapsed header, ARCHIVED > "Ray-traced lighting (archived 2026-10-23)".
    - It holds a master switch that does what RAY TRACED did (on for the session only).
    - It also holds every ray-traced switch, moved unchanged from NOW TESTING and LIGHTING V1: S1; far sun shadows from
      trees and props; far leaf shadows held still; leaves held still for the GI rays; steady far shadows; terrain for the
      rays; the far rays' leaf share; RTGI v2; RTGI v3; the relief lift; R2a; R1.
    - The raw ray test stays under Lighting model, labelled archived.
  - `[lighting] rt_test = 0` (unchanged), with an archive note in the INI.
  - No code is deleted, and all of it still builds.
- **What lights the game now (no ray tracing):**
  - Fox's ambient and its sky re-colouring where that runs without rays.
  - SSILVB screen-space GI (ADR-0029), GTAO, Bend contact shadows, soft sun shadows.
  - T1 terrain shadows at every distance (ADR-0056).
  - The screen-space lamp shadows (Light page > Lamp shadows; OFF in the human's install).
  - Clouds and sunbeams.

### Consequences

- **The frozen Lighting v1 look changes:**
  - Its shade, bounce and lamp shadows come from the screen-space layers again.
  - Past the game's shadow maps (~100 m) objects cast no sun shadow; terrain still does (T1).
  - Reflections are the game's own, and the water's.
- **ADR-0059 (upscaling)** was queued behind ADR-0058. It now waits behind the lighting work the human picks next.
- **Next:** the human picks from the non-ray-traced suggestions given in the session (2026-10-23).

---

## ADR-0059 — Upscaling: DLSS Super Resolution in DLAA's slot, Fox drawing its scene smaller, one draw size for every pass

**Status:** proposed 2026-10-22; nothing built. 2026-10-26 amendment 1: frame generation step U4 + U0 answers from
Phantom FX (docs only). Human: "Write the upscaling ADR (proposed, Wave D), queued after the GI
flicker work / RTGI v3. Docs only, no code." **Queued:** no step starts before ADR-0058 (RTGI v3) passes its gates. Wave D
of ADR-0035. Desk check behind it: FINDINGS "Upscaling / frame generation feasibility".
**Date:** 2026-10-22
**Phase:** 4 (the TAA / DLAA slot, ADR-0024), run as the performance pass after Lighting v1 (STATE "Next" 2).

### Context

- **DLAA works in game** (ADR-0024; human 2026-10-11 "worked well"): NGX on D3D11 through the command-list cut after FXAA,
  Halton jitter in a per-draw private copy of `cPSScene`, float camera motion + Fox's object velocity, reversed-Z depth.
  These are the inputs DLSS Super Resolution needs, through the same call (VERIFIED: `NGX_D3D11_CREATE_DLSS_EXT`;
  `mgsvcs_dlaa.h` sets `InWidth = InTargetWidth`, SR = a smaller `InWidth`).
- **What SR adds:** (1) Fox must draw its scene smaller than the screen. We know of no game setting for it; Nexus 2615 uses
  4 exe hooks (scene alloc `0x24b2a0`, gfx apply `0x2496a0`, gfx task `0x24ce80`, window task `0x24ce60`; LIKELY,
  third-party, their source is no longer on disk). (2) Our plugin finds Fox's buffers by size: 17 of 61 plugin files
  compare widths or viewports with "the screen". (3) Fox's HUD draws into FXAA's target before `GammaControl_ps`
  `4ec0a8a72d2b4f2c` (FINDINGS "Post chain and the film look"): if that target shrinks, the HUD is drawn small and blurred.
- **Why it matters:** RTGI v2 alone costs 6.9-8.8 ms per frame (offline, half of 2560 x 1440, the human's RTX 4060 Laptop)
  of the 16.7 ms a 60 FPS frame has. At DLSS Quality (2/3 per axis, ~44 % of the pixels) every per-pixel pass, Fox's and
  ours, gets cheaper roughly in proportion (ESTIMATE, unmeasured).
- **Why after RTGI v3:** a lower draw size changes every per-pixel signal the flicker work measures, and DLSS's jitter
  becomes 1.5-2x larger in screen pixels. RTGI v2 moves 4.3-6.1 % of the pixels under a quarter-pixel jitter (ADR-0058);
  v3 is designed not to depend on the camera.

### Decision

DLSS Super Resolution as one more mode of the existing DLAA path, in four steps. Each step is off by default behind its own
switch (`[upscale] enable = 0`, developer tools > NOW TESTING); off = today's DLAA exactly.

- **U0 — recon, no game change.** (a) The human downloads the Nexus 2615 developer package again (0BSD original code); read
  its SR path: what the 4 hooks change, which targets shrink, how the HUD and `GammaControl_ps` reach full size, whether the
  size applies at boot only or on a settings change. (b) Ghidra (`tools/ghidra_query.py`): find the same 4 functions on exe
  1.0.15.4, record what each does in `analysis/ghidra_recon.md`. (c) From the existing captures: which of Fox's targets and
  half / quarter chains follow the scene size, which the window. (d) Our passes: which must run at draw size, which at
  screen size. (e) The DLSS programming guide: jitter phase count and texture mip bias at a lower draw size.
  Output: `analysis/upscale_u0.md` + an amendment here. Gate: every open question below answered with evidence, or marked
  HYPOTHESIS with the test that settles it.
- **U1 — one draw size, no visual change.** One owner (new file `mgsvcs_rendersize.h`): `drawSize` (what Fox renders) and
  `screenSize` (the swapchain); every size check in the plugin reads it instead of its own guess. With the upscale off,
  drawSize = screenSize. Gate: standard capture set pixel-identical to the build before (pixel diff; the
  `diff_captures.py` named in the testing rules does not exist yet and is written here), same module log lines, 3 level
  loads, a cutscene, photo mode.
- **U2 — Fox draws smaller.** The U0 hooks, in memory only (the exe file is never changed; same class as ADR-0041 / 0045 /
  0046), set at boot from the INI (restart to change) and armed only once DLSS is proven live (ADR-0024 amendment
  2026-10-04: nothing invasive during startup or loading before the heartbeat). DLSS gets `InWidth < InTargetWidth`, sizes
  from `NGX_DLSS_GET_OPTIMAL_SETTINGS` (Quality / Balanced / Performance; DLAA = today); jitter phases and mip bias per
  U0 (e); HUD and `GammaControl_ps` at screen size per U0 (a). Gate: log `upscale: Fox draws WxH -> WxH`, no hang over 3
  loads, HUD and menu sharp, DLSS evaluates every gameplay frame.
- **U3 — image and cost.** Human A/B against DLAA on the standard capture set and the stress list (loading, cutscenes,
  pause, binoculars, NVG, fast pans, weather, alt-tab); GPU timestamps for the frame and per module at DLAA / Quality /
  Balanced into `bench_report.md`. Gate: human verdict + measured saving. Only then a row in the end-user menu.

**Placement:** DLSS stays where DLAA is (after Fox's FXAA, before the HUD), so the grain (ADR-0047 F3, after AA) and
everything after it already run on the full-size picture. Fox's bloom, DOF, motion blur and grade run at draw size before
DLSS, as they run before DLAA today. Moving DLSS earlier (before the bloom build, in HDR) is a later amendment, decided by U3.

### Alternatives

- **Viewport-only shrink** (full-size targets, smaller viewports, DLSS reads a sub-rectangle): every Fox fullscreen pass
  would have to rescale its UVs (LIKELY: they sample the whole texture) = many Fox shader copies. Rejected for U2; possible
  later for dynamic resolution.
- **Lower game resolution + DLSS into a bigger swapchain:** needs control of swapchain creation / resize, which IHHook owns
  (Present / ResizeBuffers; ADR-0008). Rejected.
- **Run the Nexus 2615 mod itself:** both mods hook the same context methods (ADR-0024 point 4), and ours would lose
  DLAA's fixes. Rejected.
- **FSR / XeSS:** same inputs once U1-U2 exist; not needed on the human's RTX GPU; their D3D11 support unverified. Later,
  behind the same interface.

### Not in this ADR: frame generation

Not possible in the plugin now: the DLSS-G helpers have D3D12 and Vulkan entry points only (VERIFIED, pinned SDK), NVIDIA
requires DX12, and frame generation has to sit at Present, which crashes beside IHHook (ADR-0008). DX11 mods that force it
pin old Streamline / DLSSG DLLs (fragile). Revisit only if one of those facts changes. **2026-10-26: two of them did:
amendment 1 (step U4).** The human's no-code option: NVIDIA
Smooth Motion (driver level, NVIDIA app, RTX 40 + DX11). It helps only when the screen refreshes faster than the game's
frame rate, and our menu and Fox's HUD may smear.

### Open questions (U0)

1. Which of Fox's targets follow the scene size, which the window? Does the HUD target shrink with the scene?
2. Can the draw size change live (graphics-menu path) or only at boot?
3. Do Fox's half / quarter chains (FXAA binds 1280x720, 640x360, 80x45 at 2560x1440) follow the scene size by themselves?
4. Jitter phase count and mip bias from the DLSS guide; how the bias reaches Fox's material samplers (needs a
   `CreateSamplerState` hook: none exists today).
5. Which RT passes and RTGI v3 parts size from the depth buffer (cheaper at draw size), and must any stay at screen size?

### Consequences

- Every pass, Fox's and ours, gets cheaper at a lower draw size. U1 is worth keeping even if U2 fails: our passes stop
  guessing "the screen".
- DLSS rebuilds the fine detail: thin wires, leaves (Fox's 8x8 screen-door dither, FINDINGS "DLAA 2026-10-11") and GI noise
  are the likely weak spots; judged in U3.
- Photo mode: click-to-focus and its depth readback map screen to draw coordinates; a hi-res capture (not built) would want
  the upscale off.
- Rollback: `[upscale] enable = 0` (Fox draws at screen size, DLAA as today); `[dlaa] enable = 0` clears DLSS entirely.
- Risk: the allocation hooks are the most invasive change since the DLAA load hangs of 2026-10-04. U2 arms only behind the
  heartbeat; a hang gets `tools/hang_stacks.py` before any retry.

### Amendment 1 (2026-10-26): frame generation becomes possible (step U4); Phantom FX answers most of U0

Human: "Yes: add the frame generation step as an ADR-0059 amendment and a FINDINGS entry pointing at
analysis/phantom_fx_recon.md. Docs only." Source: Phantom FX (Nexus 2672, MIT, same exe 1.0.15.4, a ReShade add-on), desk
read of its code and dev notes: `analysis/phantom_fx_recon.md`, FINDINGS "Phantom FX (Nexus 2672)". Nothing built.

**What changed.** Two of the three facts behind "Not in this ADR: frame generation" no longer stop it:
- *DLSS-G is D3D12 / Vulkan only:* Phantom FX keeps Fox on D3D11 and presents through D3D12. It detours DXGI's
  `IDXGIFactory::CreateSwapChain` (slot 10) and hands the game a stand-in `IDXGISwapChain4`. Its back buffer is a shared
  D3D11 texture. A D3D12 device on the same adapter copies it into the real flip-model swap chain (Streamline's or AMD's)
  under a shared fence (VERIFIED, source).
- *FG must sit at Present, which crashes beside IHHook (ADR-0008):* the route hooks no Present. The game calls the
  stand-in's own `Present` (VERIFIED, source).
- *Still in the way, new, ours only:* IHHook MinHooks DXGI's Present and calls `GetDevice(ID3D11Device)` there without
  checking the result (VERIFIED, IHHook source `D3D11Hook.cpp`). Under a stand-in: (1) the D3D12 chain's presents
  probably reach that detour and it runs its D3D11 ImGui with no device: LIKELY crash. (2) IHHook's overlay probably stops
  drawing: LIKELY. (3) Whether our `.asi` (loaded by IHHook from a thread) is in before the game's `CreateSwapChain` (render
  thread, 1024x576 then resize): HYPOTHESIS.

**Decision: step U4, after U3, off by default** (`[upscale] framegen = 0`, developer tools > NOW TESTING; restart to
change, as in Phantom FX):
- **U4a: recon, no game change.** A log-only `CreateSwapChain` detour: our init time vs the game's first call. A one-run log
  inside IHHook's present path (or a stack sample): which swap chains reach it. Gate: (3) answered with a log line, and (1)
  either VERIFIED or ruled out.
- **U4b: IHHook coexistence.** Ranked: a small IHHook patch (MIT; checked `GetDevice`, skip non-D3D11 chains, an entry so
  that we drive its overlay from the stand-in's `Present`) shipped as our build or sent upstream; otherwise our own presents
  through DXGI's original bytes (read from `dxgi.dll`'s file, as Phantom FX does for `CreateSwapChain`), which cannot
  cover Streamline's internal presents. Gate: IH menu draws and nothing crashes with a stand-in that only copies.
- **U4c: stand-in, copy only, no FG.** Gate: standard capture set pixel-identical to the build before, IH menu drawn, 3
  loads, a cutscene, alt-tab, a resolution change, photo mode, clean exit.
- **U4d: Streamline DLSS-G + Reflex.** Inputs: U2's render-size depth and motion (shared), a hudless colour (a second
  `GammaControl` draw from a copy taken after DLSS, before the HUD: VERIFIED, Phantom FX source), the Streamline camera
  (Fox's mirrored-x view converted). Reflex markers on the main loop's frame start `0x7F840` / end `0x7FDB0`. Frames with no
  DLSS run turn FG off. Gate: human A/B at 2x on the stress list (menu and HUD smear, cuts, loading, photo mode) + measured
  presented / rendered fps. FSR FG = later, same stand-in.

**U0 answers taken from Phantom FX (VERIFIED in their source; their in-game claims, ours to re-check in U2):**
- Q2: the draw size changes live. One detour on the renderer's per-frame step `0x24C220` (prologue checked): write the
  wanted size (`+0x188`) and set flag 2 (`+0x198`). Fox then rebuilds its size-dependent targets (`0x24B2A0`) between
  frames. Leave it alone while flag 4 is set. This replaces Nexus 2615's four hooks, so U0 (a) no longer needs their package.
- Q1: the HUD target does shrink. Fix: an output-size copy of the scene target that DLSS composites into. `Tonemap` and
  every `Draw2D` draw into the scene target are re-issued on it with scaled viewports and patched `cPSSystem` (b0) /
  `cPSScene.m_viewportSize` (b2) copies, and `GammaControl` reads it.
- Q4: jitter phases `ceil(8 x (output/render)^2)`. LOD bias `log2(render/output)` on re-bound copies of the mipmapped
  wrap / mirror samplers only (not clamp / point, not the 2D pass). No `CreateSamplerState` hook is needed.
- Q3 (half / quarter chains) and Q5 (our passes) stay open.

**Consequences.** U4 depends on U2 (FG needs DLSS's depth / motion / hudless at render size). U1-U3 are unchanged. The
no-code Smooth Motion option stays until U4d passes. Reusing Phantom FX code is fine under MIT with attribution; the parts
that lean on ReShade's add-on events (`push_descriptors`, `bind_pipeline`, proxy unwrapping) need our own hooks. Rollback:
`framegen = 0` = the game's own swap chain, untouched.

---

## ADR-0058 — RTGI v3: a world light volume (probe clipmap traced with the hardware rays) + a near field, in place of screen probes

**Status:** proposed 2026-10-22; 2026-10-23: round 3 in game as V3-2 (amendment 6), OFF by default, NOW TESTING, not yet seen in game. Human: redesign the RTGI and ray-traced system, "substantially better, not incremental patches", phases 1-3 + architecture first, code in the next message. Full review: `analysis/rtgi_v3_design.md`. Changes ADR-0056 G1 ("RTGI v2's probes, light memory and contact rays stay"); the rest of ADR-0056 (T1, N1, W1, S1, V1) is unchanged and this ADR consumes it.
**Date:** 2026-10-22
**Phase:** 5 (lighting), RT stage (ADR-0042), the "bounce + sky light" owners of ADR-0044.

### Context

- Bisection 2026-10-22: "Its the gi that flickers" (meter 1.2-1.5 % of pixels > 3 % with everything on, 0.3-0.5 % End).
- Reproduced offline (`tools/rtgi_flicker_meter.py`, game shaders): with **nothing changing**, RTGI v2 moves 1.9 % of the
  canyon's pixels > 3 % (the light memory's 4-ray relight never converges); **a quarter-pixel jitter** (DLAA's largest
  offset) moves 4.3-6.1 % (the screen probes depend on exactly which points the pixels sample). The ADR-0056 gate (25 %) passed
  both.
- Other root causes found (design file 1.2-1.3): a read / write race in the relight; cell direct light from dithered pixels;
  cell size by camera distance (pops, inside / outside merged far away); fixed-point direct with a 1/64 step (dark scenes);
  FOV-dependent contact radius (aiming changes the GI); exposure-scaled storage (GI and eye adaptation feed each other); a
  2-3 frame old screen-space output (trails, edge strip, cuts); 15-21 ms per pass in game.
- What is sound: the D3D12 side device and sharing (DXR in this D3D11 game is solved), the truth / scoring / stability
  tooling, the surface-memory idea, one sky owner, T1 / V1, the lamp memory, AMB_CAP, the B / R apply interface.

### Decision

RTGI v3, built behind NOW TESTING (`[lighting] rtgi3`, default 0; v2 archived only after the human's A/B):

- **Light volume:** 3-4 nested boxes of probes round the camera (Balanced 24 x 12 x 24 each, 0.5 / 1.5 / 4.5 / 13.5 m),
  scrolled in whole probe steps (probes fixed in the world); irradiance (6 x 6 octahedral texels, sky visibility in alpha)
  + distance (14 x 14) per probe, Chebyshev visibility, relocation and classification; fixed probe budget per pass, rays
  rotated per update, hysteresis 0.97 with change detection; scrolled-in probes seeded from the coarser box.
- **Hit lighting:** surface memory v3 (fixed 0.5 m cells + a 4 m layer, exposure-free values, per-pass scale with
  stochastic rounding, one running mean, no relight); indirect at hits from the volume itself; never-seen surfaces: sun via
  T1 + one shadow ray (V1 later) + a lamp shortlist; characters and water masked out of probe rays.
- **Near field:** E = E_volume x V_near + L_near; Balanced V_near from GTAO (current frame, world radius); High 4 short rays
  per half-res pixel seeded by world position, GTAO in their holes.
- **Apply in D3D11, current frame:** a resolve variant samples private copies of the shared atlases (and a header copied with
  them, so box origins always match the atlas) and writes today's B / R targets; the upsample, apply, takeover, interior
  lift and specular share are unchanged; past the last box, Fox's ambient x Rm.
- **Gates** (`analysis/rtgi_v3_design.md` 5.1): accuracy within 3 points of v2 against the path-traced truth; stability at
  3 % / 10 % (still <= 0.3 %, jitter <= 0.5 %); camera-path, cut, leak and lag tests; Balanced <= 4 ms by timestamps.

### Alternatives

Scored in the design file 2.5 (stability weighted x2): screen probes without history (today, 24.5), with screen history
(24.0), ReSTIR GI + ReLAX (23.0: screen history, still a late screen picture), radiance cascades (19.5: no 3D reference at this
scale), surfels (26.0: complex spawning, characters), voxels / SDF (25.0: archived, rays are better), SSGI (22.0), DLSS RR (not
possible in D3D11). The chosen hybrid scores 34.0. Fallbacks: F-A volume looked up on the D3D12 side if D3D11 cannot read it;
F-B G2 screen probes back for the near field indoors if v3 fails the interior accuracy gate; F-C the Low preset.

### Consequences

- The GI stops depending on the camera (jitter, motion, zoom, cuts); no reprojection, hole fill or edge strip for the GI.
- Light changes take ~0.1-0.5 s (world-space history); moving enclosures (helicopter cabin) hand back to Fox's ambient.
- GPU: ~2-3 ms Balanced (ESTIMATE) in place of the v2 passes; memory ~120 MB Balanced, ~260 MB High.
- W1 removes the remaining culled-wall leaks; S1 on W1 then removes the shadow ray per hit.

### Amendment 1 (2026-10-22): V3-1 built offline - stable, but not yet good enough

Human: "build v3 offline with short rays as the default near field and their reach tied to the box spacing, then show me
shed, canyon and night snapshots side by side (truth / v2 / v3) plus a camera-move test." Built offline only
(`src/shaders/common/rtgi3_volume.hlsli`, `src/shaders/custom/rtgi3_surface.hlsli`, `src/shaders/custom/rtgi3_cs.hlsl`,
`tests/rt/rtgi3_offline.cpp`, `tools/rtgi3_compare.py`); full numbers in `analysis/rtgi_v3_design.md` section 7.

- Stability as intended. Still camera: 0-0.37 % of pixels change by > 10 %, against v2's up to 2.3 %. Quarter-pixel
  jitter: 1.4-9x fewer changes. Camera walk: 2.6-8x fewer pixels changing by > 3 %.
- Accuracy below v2. Placed is -4 to -15 points on five snapshots and level with v2 on the desert. Fine shading detail is
  lower indoors and by the fire (shed 0.77 against 0.96, fire 0.51 against 0.68). The shed and the canyon are 10-12 % too
  bright, and the shed greyer than the truth. (First reported as 0.20-0.77 everywhere: outdoors that was a scoring bug,
  Fox's ambient left in the sky pixels; outdoors round 1 is level with v2. Found in amendment 2.)
- Cost above v2: 12-21 ms offline against 6.9-8.8 ms. The near field is most of it (4.7-9.7 ms).
- Design changes measured on the way: the finest box is 0.25 m, not 0.5 m. The winding is inverted: the game's front faces
  are DXR's back faces on every snapshot. The near-field ratio floor is 1e-3. The light-change detector must beat 4x the
  probe's own noise. New probes fade in. The near-field patterns stay per pixel: world-cell patterns walk better but jitter
  worse. Tried and kept off: visibility rays to the probes, and the volume's light cached per surface cell.
- Fails its gates (accuracy, jitter, walk, cost), so it does not go in game. The two next steps are in section 7 "Next": a
  round-2 hybrid (the volume as the base, v2's screen probes for the near and mid field), or fixing v2's measured bugs first.
  The human picks.

### Amendment 2 (2026-10-22): round 2 (the volume + v2's screen probes) - v2's accuracy back, and v2's swimming too

Human: "Do v3 round 2 offline: keep the light volume as the stable base and far field, bring v2's screen probes back for the
near and mid field with their rays ending in the volume. Same gates, same comparison." Offline only; full numbers in
`analysis/rtgi_v3_design.md` section 8.

- Built: v2-style screen probes (8 x 8 half-res tiles, 256 rays, shared on the same surface, adaptive 4 x 4 probes), contact
  rays with a radius of 0.0715 x the distance, and the round-1 volume underneath.
- Rays ending at the volume's split radius, as asked, gained little over round 1. The default now lets the probe rays go on
  to the sky (v2's gather): the volume lights only their hits, and hits on surfaces the camera has shown take those pixels'
  own GI (feedback through the surface cells).
- Accuracy is v2's: equal or better on four of six snapshots (dusk +4 points placed). The shed stays 8 % bright and grey
  (r/g 1.00 against 1.30), as in round 1. The fire scene is -8 points.
- Stability is v2's again. The still view loses round 1's calm (canyon 0.00 -> 1.98 % > 3 %). Under jitter it lands between
  v2 and round 1. The camera walk is v2's (shed 54.5 against 54.6 % of pixels > 3 %).
- Cost 18-35 ms, 2.5-4x v2's; the screen probes alone take 9-19 ms (LIKELY the extra sun ray and volume reads per hit).
- What it shows: the screen probes carry v2's detail and v2's swimming together, because they sit on a grid fixed to the
  screen and re-roll every frame with no memory. Fails the still, jitter, walk and cost gates; not for the game.
- Next, the human picks: round 3 with surface probes (recommended after a second look: fixed in the world and read in the
  current frame, so no 2-3 frame old screen picture to push into place), round 3 with a per-pixel world-position history
  (Lumen-like; screen history, question Q1), or fixing v2's bugs first. Path tracing, ReSTIR GI, DDGI and SDF radiance
  caching were weighed again (design file section 8 "Next").

### Amendment 3 (2026-10-22): the cost gate is per preset; the laptop is not the reference

Human: "this game wont be used just on my laptop, so this isnt a point of reference. also we can use dlss and smooth motion in
the future."

- Replaces "Balanced <= 4 ms by timestamps" in the gates. Each preset's cost is recorded. Balanced fits the testing rules'
  target (RTX 3060-class, 1440p, whole mod 5-6 ms), at DLSS's internal resolution once ADR-0059 lands. High and above scale
  with no fixed cap. Spikes are still a gate (no pass > 2x its mean).
- The RTX 4060 Laptop stays the measuring instrument. Ray and probe counts per frame are logged too, because they do not
  depend on the GPU.
- DLSS SR makes the screen-sized passes about 2-3x cheaper (ESTIMATE); the world-space ones are unchanged. Smooth Motion
  changes neither the cost per rendered frame nor the stability needs.
- The round-3 recommendation (surface probes) is unchanged: it rests on the 2-3 frame lag and on stability, not on cost.

### Amendment 4 (2026-10-22): round 3 (surface probes + a world-fixed contact pass) - the first version that holds still

Human: "Build round 3 offline with surface probes (volume far field, current-frame contact pass), and add the 2-3 frame lag to
the walk test for every version. Same gates, cost per preset." Offline only; full numbers in `analysis/rtgi_v3_design.md`
section 9.

- **Built:**
  - Surface probes fixed on the surfaces in the world, in two levels round each pixel's distance (about 16 pixels apart, a
    world constant). Each traces 16 rays per pass to the sky, is shared with its neighbours on the same surface, and blended
    up to 0.98 (`src/shaders/custom/rtgi3_sprobe.hlsli`, `rtgi3_cs.hlsl`).
  - A contact pass on the current frame, with its directions fixed in the world.
  - A resolve that reads the probes at each pixel's world position and the contact pass against its own local mean.
  - The light volume of round 1, kept as the fallback.
- **The harness now has:**
  - the 2-3 frame lag in the walk for every version (screen-space results pushed into the frame shown as `rt_resolve` does);
  - a jitter test inside one run (as DLAA does it);
  - a map of the pixels the truth cannot be trusted on.
- **Found:** the path-traced truth reads relief-mapped ground dark. 12-30 % of the pixels of the fire, dusk and cloudy
  snapshots lie under the triangles the rays see (VERIFIED with camera rays). Scores are given with and without them.
- **Stability:**
  - Still view: passes its gate on all six snapshots (0.00-0.25 % > 3 %), the first version that does.
  - Camera walk with the lag: passes on all three (0.02-0.19 % > 10 %; v2 4.7-14.5 %).
  - Jitter in a run: 1.5-7x better than v2, but above the 3 % gate (1.1-4.7 %).
  - The probes alone do not move: what is left is the contact pass.
- **Accuracy** on the trusted pixels: as v2 on the canyon, desert, dusk and cloudy, better on the shed (99 against 98 %),
  weaker by the lamp at night (77 against 86 %). The shed is still grey (r/g 1.05 against 1.30), as in every round.
- **Cost:** High 16-25 ms, Balanced 11.6-15.8 ms on the laptop, against v2's 6.9-8.8 ms. It fails the per-preset gate.
- **Next, the human picks:** round 4 offline (fix the truth, the fire scene, the shed's colour, characters, cost; recommended)
  or the in-game prototype (V3-2) now.

### Amendment 5 (2026-10-22): round 4 - the truth fixed, the grey shed found, Balanced below v2's cost

Human: "Do round 4 offline: fix the truth's buried pixels and rescore, then the fire scene, the shed's grey, characters, and
bring Balanced down to v2's cost. Same gates." Offline only; full numbers in `analysis/rtgi_v3_design.md` section 10.

- **The truth:**
  - `tests/ref/ref_trace.cpp` gained REF_UNBURY / REF_MASK / REF_POS, and `tools/ref_unbury.py` re-traces the buried pixels.
    A pixel's first ray segment now carries on past a back face within 25 cm + 2 % of the distance, the probes' rule.
  - Moving the pixels onto the surface in front, tried first, lit the shed's open drawer: the rays see it closed, in its
    shadow-pass copy.
  - The original `ref_out` is kept, and its scores are printed too.
- **The shed's grey** was a bug in every round (`HitLight`, VERIFIED): surface cells made by rays kept the albedo guess of
  their first pass, a flat 0.3 grey. They now take the current guess; the shed reads r/g 1.29 against the truth's 1.30.
- **The fire scene:** against the corrected truth, round 3 places 83 % (v2 70 %).
- **Characters:** Snake reads 4 % dark (v2 10 % bright). In game, character pixels should take the volume and the contact pass,
  because world-fixed probes do not follow a moving character. The snapshots cannot test that.
- **Cost:**
  - The contact pass's smoothing was 4 of its 5 ms. It now uses 3 x 3 local means, and 3 x 3 smoothing at Balanced.
  - A ray hit's indirect light comes from one probe cell.
  - Balanced uses a lighter volume, 20,480 probe updates a pass, 3 contact directions, and quarter / half pixel feeds.
  - Balanced costs 6.8-10.0 ms against v2's 8.1-21.9 ms, timed the same way on all six snapshots.
  - Tried and dropped: local means on a 4 x 4 grid. It is fixed to the screen, and the walk swam (1.9 -> 5.6 %).
- **Gates, High:**
  - Passed: accuracy (placed, creases) on all six; still on all six (<= 0.28 %); the walk with the lag on all three
    (<= 0.12 % > 10 %).
  - Missed: level on the shed (1.08) and the fire scene (0.94); jitter in a run at 3 % (0.9-4.3 %, v2 1.4-17.6 %).
- **Gates, Balanced:** accuracy and the walk pass. Still misses on the fire scene (0.37 %) and at dusk (0.31 %).
- **Next, the human picks:** the in-game prototype V3-2 at Balanced (recommended), or one more offline round (cut, leak and
  light-change tests; the contact pass's jitter).

### Amendment 6 (2026-10-23): V3-2, round 3 in game at Balanced, off by default, for the A/B against RTGI v2

Human: "Build the in-game prototype of round 3 (V3-2) at Balanced: behind NOW TESTING, off by default, character pixels on the
volume + contact pass, so I can A/B it against v2." Built and deployed; not yet seen in game. Details in
`analysis/rtgi_v3_design.md` section 11, test card `tests/human/rtgi3_v3_2_ab_card.md`.

- **Where it runs (V3-2a):**
  - `src/plugin/mgsvcs_rtgi3.h`: every round-3 pass in the ray pass's D3D12 submission, right after rt_vis_cs, in v2's place
    while `[lighting] rtgi3 = 1` (v2 skips itself).
  - The contact pass and the resolve run on the ray frame too, 2-3 frames late. The design's V3-2 step put them on the current
    frame in D3D11; that is now V3-2b. V3-2a changes no D3D11 pass.
- **Inputs and output are v2's:**
  - Inputs: the albedo / direct texture and the sky SH, which now run while either version is on (`rtgi_gi_live`).
  - Output: Rtgi3Resolve3 (g_flags bit 26) packs its result into the ray output in v2's layout: the shading normal as the bent
    normal, the rays' sky share as the visibility, the rest as the bounce.
  - So the D3D11 resolve, apply, takeover and the denoiser (shadows only) are unchanged.
  - Offline check (harness `MGSVCS_G3_GAMEOUT`, compare version r3g, read back through v2's conversion): the same scores as
    round 3 itself (shed 97 % / 84 % / 1.04, canyon 99 / 99 / 0.99). VERIFIED offline.
- **Exposure:** in game the memory's exposure-free scale comes from Fox's exposure in the positions' extra row (row 18):
  8e-5 / exposure. Offline it stays 1.
- **Moving characters:**
  - rt_rad_cs.hlsl marks the half-res pixels where Fox's object velocity is set (the DLAA velocity map, r > 0.5) in the
    AD texture's w.
  - With `rtgi3_objects = 1` those pixels make no surface probe, and take the volume with the contact pass's local detail.
  - The velocity map also marks wind-swayed trees (FINDINGS), so they take that path too.
  - Offline stress test (`MGSVCS_G3_OBJTEST`: every pixel on that path): shed 59 % placed / level 1.10, canyon 88 % / 1.09,
    against the probes' 97 / 99. It is coarser and about 10 % bright.
  - On Snake alone it is untested. If it shows, the next candidate is round 1's per-pixel near rays on those pixels only.
- **Stale memory:** after more than 600 passes off, a new key epoch (b1 g_epoch, mixed into the surface memory's and the
  probes' keys) makes them start empty, rather than show light from another place or hour.
- **Cost:**
  - Offline Balanced: 6.9 ms (shed), 9.6 ms (canyon); v2 11.0 / 11.8 ms.
  - In game the status line shows v3's own GPU time (its timestamps).
  - Memory: ~300 MB of video memory, made the first time the switch is on (one hitch), then kept.
- **Next:** the human A/B (the card); then V3-2b (contact pass + resolve on the current frame in D3D11) or the character path,
  by what the A/B shows.

---

## ADR-0057 — Reflection strength: one environment-BRDF weight for every reflection, specular occlusion from ray visibility, diffuse energy balance

**Status:** proposed 2026-10-22; amended 2026-10-23 (no rays, ADR-0060: amendment 1; the reflection in the combine, AO-based occlusion, optional own SSR: amendment 2; **E0 measured: Fox's reflections are not too weak, E1 as designed not built: amendment 3**; **R-a + E2a measured on four frames, three of them at night: too bright at night, too dim in the one day frame, so no fixed switch; needs the per-frame sky level: amendment 4**; **R-a v2 checked: Fox's sky irradiance map predicts the level (0.85-1.25x), form to build = sky map x one per-frame k from the 0-45 deg band, day frames first: amendment 5**); nothing built. The title predates ADR-0060: occlusion is screen space since amendment 1. Human: "Draft the reflection-strength upgrade (environment BRDF + specular occlusion + diffuse energy) as a proposed ADR, queued after ADR-0056. No code yet." (ADR-0053 stays reserved by the world-state proposal.)
**Date:** 2026-10-22
**Phase:** 5 (lighting & PBR): the "Indirect specular" owner of ADR-0044's light budget; materials thread (`analysis/materials.md` "Fox vs modern PBR").

### Context

- **Fox's reflection weight** (VERIFIED: DXBC of `SunLight_DL_CS_ES_ps` / `SunLight_DL_ES_ps`, our emulator-matched copies in `sun_light_ps.hlsl`; `analysis/rain_combine_distant_sun_recon.md` rows 13-14): `env = skyMap(R, rough) x cPSLight[3] x specColour x specMap x lut1(N.V, max(F0, cPSLight[2].z)) x (1 - r) / 2`, added to the specular light as `max(sunShadow, cPSLight[2].x) x cPSLight[2].y x env`.
- Against a split-sum environment BRDF (Karis 2013) on the same reflected light, that weight keeps **3-44 %** (`tools/env_brdf_vs_fox.py`: terrain 3-13 %, rock 11-41 %, skin 12-34 %, rifle 21-44 %, straight-on to grazing). The `(1 - r) / 2` goes to 0 at r = 1, where a real rough surface still reflects ~2-5 % of a blurred sky. Least is kept on the rough surfaces that fill a field frame (66 % of pixels above r 0.75).
- **Occlusion is the sun shadow:** open shade (sky in view) loses its reflection, a covered spot in sun keeps it. The combine copy (`b94d5406d4afc98b-ps_replace.hlsl`, `hdr = aoUse * spec + ...`) also multiplies all specular by the AO, the sun's highlight included.
- **The same weight is copied in three places:** the sun pass ES (near) and its distant copy (`MGSVCS_SUN_DISTANT`, ADR-0044 S5); R1 `rt_refl_cs.hlsl` (change = reflectance x (L - sky) x hit share; only roughness <= `ray_refl_max_rough` = 0.6, so terrain never gets ray reflections); the archived `voxel_refl_cs.hlsl`. A stronger weight must move them together, or R1's change no longer matches the sky it replaces.
- **Diffuse is not reduced** by what the surface reflects. Raising the reflection without that counts the light twice, most at grazing views.
- **Unknown (blocks the on-screen size):** the absolute scale of Fox's sky map (`x 4`, `cPSLight[3]`) against the drawn sky / the RTGI sky SH; the values of `cPSLight[2]`; how Fox's SSR (`bdfd4a5c326018e2`, after the combine, reads the material target 2183) weights its result. If it adds on top of the sky reflection instead of replacing it, a stronger sky term double counts there.
- **Why after ADR-0056:** occlusion and hit lighting must come from view-independent sources. RTGI's bent normal + sky visibility (v1 ray-output format, `analysis/rtgi_v2.md`) are stable once G1 traces W1 (off-screen occluders kept), and R1's hit light needs V1's sun visibility. Built on today's per-frame scene, this would inherit the view dependence ADR-0056 removes.

### Decision

One reflection weight in a new `src/shaders/common/env_brdf.hlsli`, used by every pass that weights a reflection. Layers behind NOW TESTING switches, default off (= Fox's weight), A/B one at a time; Fox's weight stays selectable in developer tools (keep old work).

- **E0 — measurement (offline, no game change).** Read Fox's SSR PS weight; read `cPSLight[2]` / `[3]` from captures; compare Fox's sky map in the mirror direction with the RTGI sky SH and the drawn sky; with `tools/ref_run.py` on the reference snapshots, predict what E1-E3 change (mean and p95 luminance per material class, sun and shade). **Go / no-go:** continue only if the predicted change is visible (proposal: > 2 % mean on shaded ground or > 5 % on characters). Otherwise this ADR closes as "not worth it" with the numbers recorded.
- **E1 — environment-BRDF weight.** `reflectance = specColour x specMap x (F0 x A + B)`. (A, B) come from a small table over (N.V, alpha), baked offline (32 x 32) or Karis' 2014 analytic fit. Alpha comes from Fox's roughness as in `sun_brdf.hlsli` (alpha^2 = 2 / (n + 2), n = 2 exp(7.6 (1 - r))). Fox's `(1 - r) / 2` is dropped. The spec map stays as the per-pixel multiplier: artists use it to switch reflection off (foliage 0.08-0.15; hair writes its strand term into it). HYPOTHESIS that it should stay; E0 checks per class. A `strength` blend 0..1 from Fox's weight to E1's lets the human stop in between. The same function goes in the near sun pass, the distant copy and `rt_refl_cs` (R1's `L - sky` uses the same reflectance). Hair (aniso >= 0.02) keeps Fox's weight, as the lobe swap does.
- **E2 — specular occlusion.** `max(sunShadow, floor)` is replaced by the sky visibility inside the reflection cone. That is the cone-cone intersection of RTGI's visibility cone (bent normal, aperture from sky visibility) with the specular cone (mirror direction, aperture from alpha) (Jimenez et al. 2016, GTSO). Where R1 traced, R1's own hit share is used, since R1 already swaps the blocked part for the hit's light. On rough surfaces the blocked share is filled with the RTGI bounce / light memory instead of black (HYPOTHESIS: needed against dark crevices; E0 scores both). The AO stops multiplying the sun's direct highlight, which is already shadowed (A/B).
- **E3 — diffuse energy.** In the combine, the non-sun diffuse (Fox ambient + RTGI bounce) is multiplied by `(1 - E_spec)`, with E_spec = the same `F0 x A + B`, so the added reflection comes out of the diffuse at the same pixel. Sun and lamp diffuse stay untouched (their share would be ~1-4 % and belongs with their lobes).
- **Out of scope:** the lobe (`[sun_brdf]`, done); a metallic workflow (the G-buffer has no metalness); rain's wet sheen (Fox's cube-map term in the rain combine; goes with the wet-surface work / world state); water (own Fresnel and reflections, ADR-0037); multi-scatter energy compensation.

### Build order and gates

0. Starts after ADR-0056 V1 + G1 pass their gates. E0 is offline only and may run earlier if the human asks.
1. **E0.** Go / no-go above.
2. **E1.** Emulator: strength 0 = Fox bit for bit (`tests/emu/sun_emu.cpp`, near + distant, the S5 day / night captures). Strength 1: per-material mean change within ±10 % of E0's prediction. `tools/rt_stability.py` unchanged. Human A/B in photo mode: shaded rock, grazing ground, Snake's face; noon and 18:00.
3. **E2.** `tools/rt_stability.py` <= 0.5 % (ADR-0056's gate) with the new occlusion; no dark halos at contacts (reference score). A/B under a roof edge and in open shade.
4. **E3.** Total light per material within ±5 % of the path-traced truth (`tools/ref_run.py`); A/B.

Budgets (proposed, measured into `bench_report.md`, never assumed): E1 arithmetic + one small lookup <= 0.05 ms; E2 reads the RTGI resolve output already in memory <= 0.1 ms; E3 in the combine <= 0.05 ms.

### Alternatives

- **Keep Fox's weight** (today). Consistent with the art, but rough surfaces reflect almost nothing and shade removes reflections, so the RT reflections can never show on most of a frame.
- **Only raise `ray_refl_max_rough`** (rays on terrain). At r 0.8-1, one ray per pixel is noisy and still goes through Fox's <= 4 % weight: cost without a visible gain.
- **Scale Fox's weight by a constant.** Wrong shape: the gap is 3 % on terrain but 44 % on a grazing rifle, so smooth surfaces over-brighten before rough ones change.
- **Local reflection probes** (cube maps captured in the world): what engines use without rays. R1 and the light memory already see the real scene; probes would be a third reflection source to keep consistent. Rejected for now.
- **Build before ADR-0056.** Possible on today's RTGI visibility, but it inherits the view dependence (off-screen occluders missing) that ADR-0056 exists to remove.

### Consequences

- Every reflection (sky map, R1 rays) goes through one weight. Later sources (S1-lit hits, wet surfaces) plug into the same function.
- Expected look (HYPOTHESIS until E0): rough ground in shade and at grazing angles gets a faint sky-tinted sheen; characters and gear reflect more; open shade keeps its reflections.
- It changes Fox's authored balance. Where artists tuned around `(1 - r) / 2`, some materials may read too glossy. The guards are the strength blend, the per-class E0 numbers, and Fox's weight as the default.
- Touches files the lighting session owns (sun pass, combine, `rt_refl_cs`): stage own hunks only (shared tree).

### Amendment 1 (2026-10-23): without ray tracing (ADR-0060); the "Snake in front" reflection question

- **The ray parts are gone with ADR-0060:** R1, RTGI's bent normal and sky visibility, the V1 / G1 gate.
  - E1 now goes into the near sun pass and its distant copy only (R1 is archived).
  - E2's specular occlusion comes from GTAO's visibility cone instead: the GTSO cone-cone test of Jimenez et al. 2016 on
    GTAO's bent normal, the screen-space source. It is screen space, so a thin dark halo can appear on a wall right round a
    character standing in front of it (HYPOTHESIS; E2's A/B checks it, with GTAO's thickness limit).
  - The queue: no longer "after ADR-0056"; it can start after ADR-0061's X0, or earlier if the human picks it.
- **Human question 2026-10-23:** will the stronger reflections get the effect where "if the snake character goes in front of
  it, the reflections distort"?
  - That effect belongs to screen-space reflections: the game's own SSR pass (`bdfd4a5c326018e2`, after the combine) and
    the water's.
  - They can only reflect what is on screen. When Snake stands between the camera and what is reflected, the reflection
    loses that part and fills it from Snake's pixels, or stretches.
  - This ADR adds no reflection of its own: it changes how strong the existing ones are. But a stronger weight on the game's
    SSR would make that artifact easier to see.
  - So E0 measures first how the game's SSR is weighted.
  - If E1 makes the SSR artifact more visible: the SSR result is dropped where its hit point is hidden behind something
    nearer (a depth test at the hit), and the sky map fills in there. HYPOTHESIS until E0 has read the SSR pass.

### Amendment 2 (2026-10-23): the reflection moves into the combine; occlusion from the AO we have; optional own SSR

Human: "Write amendment 2 to ADR-0057: environment reflection moved into the combine, E2a Frostbite occlusion from the AO
we have, E2b bitmask cone only if needed, optional E4 own SSR after E0. No code."

**Why amendment 1's E2 source does not hold (VERIFIED, code + game log):**
- Our GTAO makes no bent normal. It writes one occlusion value into the game's SSAO slot, and the game's blur / upsample
  chain carries nothing else (`5d24a5d512d7ed88-ps_replace.hlsl` header).
- Since 2026-10-23 the game has not bound its SSAO PS in any session (FINDINGS "GTAO missing..."). The combine then uses the
  stand-in: the bitmask AO from the screen-space GI pass (ADR-0014 amendment, untested in game).
- The sun pass sums the sun's highlight and the sky reflection into one specular light buffer (o1). The combine cannot tell
  them apart, so today it multiplies both by the AO (`hdr = aoUse * spec + ...`), on top of the sun-shadow scale the sky
  term already carries.

**Decision changes:**

1. **The environment reflection moves into the combine** (`b94d5406d4afc98b-ps_replace.hlsl`, our copy).
   - With the switch on, the sun pass skips its ES term, near and distant. The combine adds the reflection for every
     distance from one formula (E1's `env_brdf.hlsli`). With the switch off, the sun pass keeps Fox's term unchanged:
     Fox bit for bit.
   - The combine then has everything in one place: the AO (GTAO or the stand-in, whichever ran), the screen-space bounce,
     and the sun-split targets the contact-shadow path already gives it (t15 sun-only diffuse, t16 applied darkness).
   - It needs the sky reflection map, the material table and the Fresnel LUT bound at the combine, plus the sun
     `cPSLight` rows 2-3. The archived R1 (`rt_refl_cs`) captured and bound exactly these, so the plumbing exists.
   - **The combine adds the reflection only where the game drew a sun variant with it** (`SunLight_DL_CS_ES_ps`
     `94ebfbaef8847e35`, `SunLight_DL_ES_ps` `ed19abbea3709f3e`). Fox draws versions without it (`88bb7688e2536007`,
     `5be2263f291b5ed3` in rain); the plugin already knows which hash drew.
   - E1's interim occlusion, before E2a: Fox's `max(sun visibility, cPSLight[2].x)`. The sun visibility reaches the combine
     through the sun-split path (a value added there); where there is no split (contact shadows off), visibility = 1.
     The exact channel is a build detail. HYPOTHESIS that it fits the existing R8G8 darkness target or its sibling.
2. **E2a: specular occlusion from the scalar AO** (Lagarde & de Rousiers 2014, "Moving Frostbite to PBR",
   `computeSpecOcclusion`):
   - `SO = saturate(pow(N.V + AO, exp2(-16 alpha - 1)) - 1 + AO)`, with alpha from Fox's roughness as in E1 and AO =
     `aoUse` (GTAO, the bitmask AO, or both, per `[gi] ao_source`).
   - It replaces the sun-shadow scale for the reflection only, and the reflection is no longer multiplied by the AO a
     second time.
   - No bent normal, no new pass, a few instructions.
   - The direct highlights left in the light buffer (sun, lamps) keep today's AO multiply. Dropping it for the sun's
     highlight stays a separate A/B, as in the decision.
3. **E2b: the bitmask cone, only if E2a fails its gate** (A/B or the reference score shows wrong reflections beside walls
   or under overhangs: scalar AO has no direction).
   - Inside `ssilvb_cs.hlsl`, each slice projects the reflection direction and the specular cone (aperture from alpha)
     into its plane, and counts the free sectors of its `globalOccludedBitfield` inside that range. Averaged over the
     slices, written as one extra half-res value, upsampled like the bounce.
   - This is our extension, not part of the SSILVB paper. Its constant thickness should halo less behind a character than a
     horizon method (HYPOTHESIS).
   - It only exists while the GI pass runs (GI SCREEN-SPACE, or the AO stand-in). Otherwise E2a is used.
4. **E4 (optional): our own screen-space reflections, decided after E0.**
   - Built only if E0 shows the game's SSR (`bdfd4a5c326018e2`) is the weak point: it adds on top of the sky reflection,
     its artifacts dominate once E1 is on, or its roughness cutoff hides E1.
   - River v3's verified march (`WSsrTrace`) on solid surfaces, weighted by E1's reflectance, with amendment 1's
     hidden-hit test and the sky map filling misses. In the game's SSR slot; the game's SSR stays selectable.
   - It matters most for wet surfaces (rain, the wet-surface work).

**Order and gates (replacing the amendment 1 queue):** E0 -> E1 -> E2a -> (E2b if needed) -> E3 -> (E4 if E0 says).
Nothing waits on another ADR; it starts when the human picks it.
- E1 with strength 0 in the combine matches the sun-pass term to rounding, offline on captures. Today `sun_emu.cpp`
  covers only the sun pass, so the combine needs an emulator first.
- E2a / E2b: stability as ADR-0061's X0 (`tools/sss_score.py --stability`, a 1-pixel depth move): <= 0.5 % of pixels
  change by more than 0.25. A/B with Snake in front of a wall (halo), under a roof edge and in open shade.
- Ray-based checks (`tools/rt_stability.py`, RTGI comparisons) are dropped.

**Budgets (proposed, measured into `bench_report.md`):**
- E1 in the combine <= 0.1 ms (a sky map, material table and LUT read per full-res pixel).
- E2a ~0.
- E2b <= 0.2 ms.
- E4 <= 1.5 ms (the SSR budget in `.cursor/rules/40-testing.mdc`).

### Amendment 3 (2026-10-23): E0 measured: Fox's reflections are not too weak; E1 as designed is not built

Human: "Meanwhile, can we work on the reflections or anything else?" (while the GI truth was tracing).

**How (offline, one frame):** `captures/inbox/phase2a_field_exhigh.rdc` (field, ExtraHigh, 1920 x 1080), draws 13203 (near
sun, ES), 13288 (combine), 13719 (SSR) exported (`captures/emu/phase2a_field_exhigh_e0`). `tools/env_e0_predict.py` rebuilds
Fox's sky reflection per pixel from the draw's own inputs. It matches the sun emulator (Fox's DXBC with the term minus our
copy without it): correlation 1.0000, median error 0.04 % (VERIFIED). Then it swaps the weight for E1's split sum on the same
light and measures the change against the pixel's light before the tone curve (albedo x diffuse buffer + specular buffer).

**Found (VERIFIED, data / DXBC):**
- **Fox floors its sky-reflection Fresnel at `cPSLight[2].z` = 0.21** (every one of 24 captures). `tools/env_brdf_vs_fox.py`
  used Schlick with F0 0.04, so the Context's "Fox keeps 3-44 %" was wrong. On this frame Fox keeps a median 0.63 (ground),
  0.75 (foliage in shade) and 1.2-2.2 (characters and gear) of E1's weight.
- **`cPSLight[2].x` = 1 in all 24 captures**, so `max(sunShadow, L2.x)` = 1: the sun shadow never dims the sky reflection.
  The Context's "Occlusion is the sun shadow" is wrong. The only dimming per frame is `cPSLight[2].y` (0.22-0.8). Its meaning
  is open (HYPOTHESIS: cover and time of day; today's snapshots: under the tent 0.32, open ground 0.60-0.80; this field 0.22).
- **The sky map is bright:** on rough open ground its reflected radiance is 12.8x the sky radiance that Fox's own ambient
  implies (Fox's light buffer of an open surface = the sky's radiance, since outgoing = albedo x buffer).
- **Fox's SSR** (`LocalReflectionAddBuffer_ps`, `bdfd4a5c326018e2`) runs after the tone curve on the LDR picture:
  `out = lerp(colour, specMap x k x ref.rgb, specMap x ref.a x k)`, k = `localParam[3].x` = 0.63, blur mip =
  saturate(roughness + `localParam[3].y`) x 5. No Fresnel, no N.V. It replaces rather than adds, so it cannot double count
  with the sky term. Its weight (mean: hard surfaces 0.145, characters 0.079, ground 0.041) is already larger than E1's
  reflectance (0.041, 0.019, 0.042).

**Predicted (share of the pixel's light from the sky reflection; mean, p95 in brackets):**

| class | light | Fox today | E1 as designed | E1 with the sky made consistent with the ambient |
|---|---|---|---|---|
| ground / rock (53 % of pixels) | sun | 7.5 % (19) | 17.5 % (35) | 6.2 % (12) |
| ground / rock | shade | 9.9 % (30) | 14.2 % (40) | 5.0 % (14) |
| foliage (41 %) | sun | 2.1 % (15) | 2.6 % (17) | 0.9 % (6) |
| foliage | shade | 25 % (63) | 31 % (82) | 11 % (29) |
| characters + gear (5.6 %) | sun | 20 % (60) | 12 % (44) | 4.3 % (16) |
| characters + gear | shade | 25 % (74) | 22 % (65) | 7.6 % (23) |

E3 on top of E1 takes 2-6 points back (ground in shade: E1 +4.3 % -> E1 + E3 -1.7 %).

**Verdict:** the go / no-go numbers pass (E1 changes shaded ground by +4.3 % and characters by -7.9 %), but in the wrong
direction. As designed, E1 doubles the ground's reflection of a sky map that is already ~13x too bright. A weight and sky
that are consistent with the game's own ambient give *less* reflection than Fox today almost everywhere. So E1 (and E3 on
it) is not built as designed. "Reflection strength is the biggest gap" (the 2026-10-22 gap analysis) does not hold.

**Left to pick from (HYPOTHESIS until built and A/B'd):**
- **R-a consistent sky reflection:** E1's weight, the sky map scaled to Fox's ambient, per-pixel occlusion (E2a) in place of
  the per-frame `L2.y`. Net: about the same on sunlit ground, half in shade, a fifth on characters. That changes the art (less
  sheen), so it is the human's call, behind a switch.
- **R-b the reflected sky's colour:** the map is one luminance x a fixed tint (`cPSLight[3]` = 0.6, 0.75, 1 by day, 0.7 grey
  in the other captures), so a sunset or overcast sky still reflects blue-white. The tint could come from the real sky in the
  mirror direction (our atmosphere model or Fox's SH sky).
- **R-c the SSR (E4):** the hidden-hit test for "Snake in front", and a Fresnel / N.V aware weight.

**Limits:** one frame, with `L2.y` = 0.22. Frames at 0.8 carry 3.6x Fox's share. The plugin snapshots do not save the sun
draw's diffuse / specular buffers or the sky map (t15). Adding them would let E0 run on every snapshot.

### Amendment 4 (2026-10-23): R-a + E2a measured on four frames; Fox's sky reflection is too bright at night, too dim by day; no switch built

Human: "Start reflections in shade (ADR-0057 R-a + E2a): offline measurement first, then a switch I can A/B."

**How (offline, `tools/env_ra_predict.py`):** four exports of the near sun draw (ES) + the combine (`tools/rdc_export_draws.py`,
tag `_ra`), with the sun emulator's Fox output for the sun's diffuse: `phase2a_field_exhigh` (E0's frame), `africa_water`,
`mb_water-frame10106` (2560 x 1440), `4wd_night`. Today = Fox's term x `L2.y`, then x AO in the combine (light split: the
sun's diffuse not AO'd). R-a = split sum (E0's LUT) x spec colour x spec map x the same sky, scaled to the sky the game's own
ambient implies, x E2a's SO in place of `L2.y` x AO. Two scalings: one k per frame (median on rough open ground, as amendment
3), and per pixel (ambient diffuse light / the map's blurriest level at the normal).

**Found (VERIFIED, data):**
- **Three of the four frames are night** (moon through the sun pass, FINDINGS "Lighting model"): the field frame (exposure
  0.00745, light 5.3 / 7.5 / 10.7), Mother Base (0.0065) and the 4wd (0.0193). Only `africa_water` is day (0.000125, light
  8069). Amendment 3's single frame was a night frame.
- **The sky map against the game's own ambient changes ~18x between frames:** 12.8x (field, night), 10.3x (4wd, night),
  0.7x (Africa, day). `L2.y` (0.22, 0.22, 0.725) compensates only in part: on screen Fox shows the sky at **2.8x and 2.3x the
  level its ambient implies at night, 0.48x by day**. Mother Base has no rough open ground to measure k.
- **R-a with one k per frame therefore moves both ways** (mean change of the pixel's light; shaded ground / characters in
  shade / characters in sun): field night -4.9 / -17.8 / -15.4 %; 4wd night -4.2 / +9.2 / +4.0 %; Africa day +26 / +16 /
  +31 %. The go / no-go gate (> 2 % / > 5 %) passes in every frame, but not in one direction.
- **The per-pixel scaling fails:** characters in shade +93 % (field), +27 % (4wd, Mother Base). The map's blurriest level at a
  side-facing normal is far darker than the ambient there (it is not an irradiance), so the ratio blows up.
- **E2a is a small part:** SO averages 0.84-1.00 here (AO means 0.92-0.99; Africa and the 4wd bind a BGRA8 target in the
  combine's AO slot, means 0.99 / 0.95). The change is the sky's level, not the occlusion.
- **Karis' analytic split sum** (UE4 `EnvBRDFApprox`, roughness = sqrt(alpha) from Fox's lobe match) is 9-30 % below the LUT
  on these frames (median |rel| 0.10-0.30): the shader needs the LUT (32 x 32) or a refit, not that fit.

**Verdict:** "reflections in shade are too bright" holds at night (two frames: a blue-white sheen 2-3x the moonlit ambient),
not in the one day frame, where Fox reflects about half the consistent level. A switch with a fixed scale would be wrong by
day or by night, so none is built.

**Proposed next (HYPOTHESIS until measured; the human picks):**
1. **R-a v2, one sky for the ambient and the reflection.** Take the reflected sky's level (and colour: R-b) from Fox's own sky
   irradiance map, which already is the open-sky ambient (FINDINGS "Light transport vs an offline reference": ratio
   0.996-0.999), deconvolved to radiance; the sharp sky map keeps only its shape (map / its own mean). Consistent by
   construction in every frame, day or night, no per-frame constant to guess. The archived RTGI v2 code read that map
   (`rtgi2_prep_srv`); reusable, not checked.
2. **Offline first:** export the sky-light draw (`SSLighting2_SH_SkyLight_Encode_ps` `0e9ee951836c5a19`) with these four
   frames; gate: the k it predicts within +-25 % of the measured k (field, 4wd, Africa).
3. **More day frames** before any build: a RenderDoc capture by day (clear and overcast), or the plugin snapshot saves the sun
   draw's sky map + `cPSLight` (then every snapshot can be scored).
4. Then the switch (NOW TESTING, off = Fox bit for bit), the reflection in the combine as amendment 2.

### Amendment 5 (2026-10-23): R-a v2 checked offline; Fox's sky irradiance map predicts the reflection level

Human: "Go with R-a v2: export the sky-light draw for the four frames and check offline whether Fox's sky irradiance map
predicts the right reflection level."

**How:** the sky-light draw (`SSLighting2_SH_SkyLight_Encode_ps` `0e9ee951836c5a19`: EID 9201 field, 10391 Africa, 10216 4wd,
4705 Mother Base) exported with tag `_sky`; `tools/env_ra_predict.py` takes it as a third argument. Fox's irradiance map
(`g_sphericalMaps`, its own equal-area lookup x `cPSObject[9].zw`) is projected on order-2 SH (fit error 1.1-1.4 %) and
deconvolved to radiance in light-buffer units (bands x 1, 3/2, 4; an open surface under a uniform sky then reads the sky's
radiance, as the ambient does).

**Found (VERIFIED, data, unless marked):**
- **The map is the ambient's sky in these frames too:** ambient / map at the normal on rough open ground 0.999 (field),
  0.999 (Africa), 0.927 (4wd).
- **It predicts the level:** SH radiance / sky map in the mirror direction, on rough open ground, against amendment 4's
  measured k: 0.85x (field), 0.90x (Africa), 1.25x (4wd, at the gate's edge). The ~18x day / night swing is reproduced
  (predicted 0.066 at night, 1.35 by day).
- **Its radiance as the reflection source over-brightens side-facing surfaces:** characters and walls in shade +60 to +105 %
  in three of four frames. Not cover: ambient / open-sky irradiance at the normal is 0.84-1.0. HYPOTHESIS: order-2 SH cannot
  hold the step at the horizon, so the low directions those surfaces reflect come out too bright.
- **The sharp sky map scaled by one constant per frame behaves per class.** Constants from the two maps, ratio to the
  measured k (field, Africa, 4wd): whole upper hemisphere 0.80 / 0.67 / 0.90; irradiance at up 0.72 / 0.58 / 0.76; low sky
  0-30 deg 1.04 / 0.90 / 1.27; **0-45 deg 0.91 / 0.78 / 1.10, the only one within +-25 % on all three**; 10-40 deg 0.86 /
  0.73 / 1.03. LIKELY, not proven: several were tried on the same three frames, only one of them by day.
- **Predicted change with the 0-45 deg constant** (pixel's light; shaded ground / characters in shade / characters in sun):
  field night -5.3 / -18.4 / -15.7 %; 4wd night -2.9 / +11.6 / +6.8 %; Mother Base night (no ground in view) characters in
  shade +19.3 %; Africa day +19.8 / +10.9 / +21.3 %. Whole frame in sun / shade: field -2.3 / -8.1 %, 4wd +0.9 / 0.0 %,
  Africa +9.6 / +18.5 %, Mother Base +25.8 / +18.5 %.
- **Colour (R-b):** Fox's tint is a fixed grey 0.7 in Africa and Mother Base; the irradiance map's sky at Mother Base is blue
  (0.86 / 1.00 / 1.39 per unit luminance). In the field and 4wd frames the tint already matches it.

**Verdict:** R-a v2's premise holds: the reflection's level can come from Fox's own sky, the one its ambient uses, with no
per-frame guess, day and night. Form to build: E1's split sum (the 32 x 32 LUT, not Karis' fit) x spec colour x spec map x
Fox's sky map x k, with k = SH radiance / sky map over the 0-45 deg band, made each frame from the two maps (view
independent: no screen reduction, works with no ground in view), then x AO in the combine as today (E2a's SO is within a
few % of the AO in these frames, so the reflection can stay in the sun pass; amendment 2's move to the combine waits until
an occlusion change needs it).

**Proposed next (the human picks):**
1. **Day frames held out** before any build: one or two RenderDoc captures by day (clear, overcast), or the plugin snapshot
   saving the sun draw's sky map (t15), `cPSLight` and the sky-light draw's map (then every snapshot can be scored). Gate: the
   0-45 deg k within +-25 % of the measured k on frames it was not chosen on.
2. **The switch:** the sun pass ES term (near + distant) takes the LUT weight x k, drops `L2.y`; a per-frame CS writes k (and
   the sky colour for R-b, as its own switch) from the two maps into a small buffer. Off = Fox bit for bit (`sun_emu.cpp`
   gate). Budget ~0.02 ms.

**Step 1 built 2026-10-23 (human: "extend the plugin snapshot ... I'll take two day snapshots"):** `mgsvcs_snapshot.h`
saves the ES sun draw's Fresnel LUT (t9), material table (t10) and sky reflection map (t15), and the combine's specular
light (t10); the sky-light map and `cPSLight` were already saved. `tools/env_ra_predict.py` reads a snapshot's `_fox` half
as one argument (`load_snap`; the sun's diffuse = final diffuse - the ambient upsample's light buffer). Checks: the plugin
compiles (`/W3 /WX`, compile only, `dist\` untouched); the RenderDoc path gives the same 152 lines as before the refactor;
the Africa frame repackaged in the snapshot format gives the same k (1.4960 measured, 1.3460 / 0.9952 / 0.8613 predicted),
only foliage rows move by 0.1-0.2 points (the ambient stored at half precision, as the snapshot stores it). Not deployed
(waits for the stall fix); card `tests/human/env_day_snapshots_card.md`.

---

## ADR-0056 — One sun-visibility system and a persistent ray world: world-anchored, cached, shared (replaces the per-frame far-shadow rays; foundation for RTGI)

**Status:** proposed 2026-10-21; step 0 and T1 built 2026-10-22 (T1 deployed, live in game); S1 and G1's leaf rule built 2026-10-22 (amendments 1-2, `analysis/adr0056_progress.md`). Human, after five far-shadow fixes in one evening: "is this the best approach? remember that our goal is a polish system that takes into account everything, its scalable", then "how about rtgi?", then "Yes" to one ADR for both.
**Date:** 2026-10-21
**Phase:** 5 (lighting), RT stage (ADR-0042) beside Lighting v1 (ADR-0044). Changes the RT stage R2 plan (`analysis/rt_sun_r2.md`: "casters + leaf cut-outs, then near as a hybrid") and makes ADR-0041 step 2 one of its layers.

### Context

What the far-shadow work of 2026-10-21 found (`analysis/rt_sun_r2.md`, in order; each fixed and deployed or built behind a NOW TESTING switch):

1. No far tree ever cast a ray shadow: 69 % of the ray triangles carry bone weights and were tagged as characters (flag 3), which sun rays skip; Fox draws its trees and many props that way (`rt_sun_far_skinned`, flag 3.5 for two-sided).
2. Far shadows vanished while the camera moved: the sun pass looked the 2-pass-old result up at its own pixel (reprojection added).
3. A band with no shadow source: the game's map fade sphere moves with the view (nearest fading point 37 m in some views, 81 m in others) while the rays started at a fixed 50 m (rays now start at it).
4. Far terrain shadows flickered while the view moved: half-resolution rays restart every pass and their points slide over distant ground (`rt_sun_far_steady`, a few-pass history).
5. Aiming down the sights re-rolled every leaf: the leaf choice was keyed by the triangle's index in this frame's list and by the ray (`rt_sun_far_leaf_fixed`; offline, draw order alone changed 3.8-5.2 % of the pixels past 200 m).

All five come from one cause: **the ray scene is rebuilt every frame from what the game drew for this view** (G-buffer stream-out; the persistent world keeps only flag 1 / 2 triangles, so no trees; the terrain grid is the only thing off screen). Culling, level of detail, field of view and draw order change the scene; what is off screen does not exist. RTGI v2 shares it: its rays trace the same scene, its sky and bounce rays use the same index-keyed leaf dice (`LeafPasses(prim, rayKey)`), and unseen cells get their own extra sun ray; only its light memory is already world-anchored.

Other facts this rests on:

- Fox's sun-shadow map holds **no terrain** (FINDINGS 2026-10-20: the terrain shadow draws write 0 texels, CULL_FRONT). Inside the maps' range no hill ever shades terrain, in vanilla too; terrain shadows exist only where our rays take over, so they appear and vanish as the game refits its range (64 m and 128 m seen) or the camera moves. This is the human's "terrain shadows, seen from afar" flicker.
- Fox's maps include every caster it draws, with real alpha-tested leaves; the rays have no textures (leaf cards are a share).
- What we can get: only geometry the game draws (G-buffer, its shadow pass); Fox's terrain heights for the whole map (the `mgsvcs_rt_terrain.h` bake: baked minus drawn height, median 0.00-0.01 m, p90 0.27-0.36 m out to 3 km, snapshot 20261021_180653); and any draw re-issued with a private camera (the voxelizer, the RT stream-out, the relief road mask drawn from above).
- ADR-0041 (native range): the presets are read in memory (Extra High: sun 8192, CascadeShadowRangeScale 2, blend on; `analysis/fox_quality_settings.md`); step 2 (override) not built.
- Cost in game (last 40 passes, 2026-10-21, 1280 x 720 half res): BLAS + TLAS + world 4.9 ms, rays + denoise 26.1 ms (peaks 48 ms), the scene rebuilt every pass.
- All offline scoring so far was single-frame accuracy (placed %), which cannot see view-dependence; stability was never measured. That is why the five problems were found by the human, one at a time.

### Decision

One sun-visibility answer per world point, computed in world-anchored, cached textures and read by every consumer; one persistent ray world, traced by every ray. Built in layers, one at a time, each behind a NOW TESTING switch (safe defaults off), A/B in game and measured offline:

- **N1 — native near-mid maps (ADR-0041 step 2).** Raise CascadeShadowRangeScale (2 -> 3-4) and, if the cost allows, the resolution (8192 -> 16384), in memory where the game reads them. Keeps Fox's look, characters and real leaf cut-outs out to roughly 150-250 m. Range only (no fifth cascade): our sun pass and shafts keep the 2 x 2 atlas.
- **T1 — terrain sun visibility at every distance.** A sun-space terrain shadow clipmap round the camera (for example 1 m texels to 512 m, 4 m to 2 km, 16 m to 8 km; texels snapped to the world) from the terrain heights (the existing bake, finer near): per texel the horizon toward the sun, by a sweep along the sun's azimuth. Rebuilt only when the sun moves more than ~0.05 deg or the window shifts a block, spread over frames. Multiplied into the sun light at all distances (Fox's maps have no terrain, so nothing is counted twice), and read by the rays' hits and RTGI. Stable by construction: no screen sampling, no per-frame dice.
- **W1 — persistent ray world v2.** The geometry every ray uses. Static meshes kept whatever the view, bone-weighted props and trees included (a draw that does not move between passes counts as static); one level of detail per object (keyed by draw identity and transform); carved only where its place is seen empty; leaf cards with a per-card opacity (the share for now); every random choice keyed by world position (as `SunCasterFixed`) for sun, sky and bounce rays. Window re-origin as today (1.5 km).
- **S1 — cached far sun map (objects).** A sun-space object shadow clipmap (world-snapped, for example 0.5 / 1 / 2 / 4 m texels), filled by tracing W1 from each texel toward the sun (or rasterizing W1) under a per-frame tile budget, refreshed progressively when the sun moves; soft by blocker distance. Read past N1's range and where Fox's maps fade. Replaces the per-pixel far rays (R2a), which are then archived (developer tools only).
- **V1 — one sun-visibility function for every consumer.** Sun visibility at a world point = N1 (near) x T1 x S1 (past N1) x the cloud shadow. Read by our sun pass, the light shafts (along the view ray), water, RTGI's hit lighting and unseen cells (in place of their own sun ray) and the reflections' hit lighting.
- **G1 — RTGI on W1 and V1.** RTGI v2's probes, light memory and contact rays stay; their rays trace W1 (off-screen occluders kept), leaves keyed by world position, hit lighting from V1 and the light memory. Then the performance pass (amortized updates, recorded budgets).

### Build order and gates

0. **Stability harness first, before any layer.** Multi-frame metrics on snapshots: the share of pixels whose result changes by more than 0.25 under a draw-order shuffle, a sample-key shift (`MGSVCS_IG_EOFF`), a field-of-view change (reprojected), a culling change (a triangle subset) and a camera move; an off-screen test (the caster outside the frame); single-frame accuracy against the path-traced truth (`tools/rt_sun_score.py`, `tools/rtgi_score.py`). Baseline: today's R2a and RTGI v2. Gate for every later layer: stability <= 0.5 % of pixels, accuracy no worse than the baseline, cost within its budget.
1. **T1** (cheapest; removes the terrain-shadow gap seen in game). Budget <= 0.3 ms per frame amortized, <= 0.2 ms for the lookups.
2. **N1** (independent; can run beside T1). Measure Fox's shadow-pass cost and the near texel density at each scale.
3. **W1**, recon first: draw identity across passes, object transforms in Fox's constant buffers, a moving-draw test, memory. Gate: off-screen occlusion kept when the camera turns 180 deg; coverage against the snapshot geometry.
4. **S1** on W1. Gate: R2a's offline accuracy (98-100 % placed on the R2 snapshots) with the stability gate; then R2a archived.
5. **V1**, wiring one consumer at a time.
6. **G1**, then the performance pass. The whole RT and sun system's budget is set once step 0 has measured today's frame (visuals first, performance last; budgets are still recorded per layer).

### Alternatives

- **Keep patching the per-frame rays.** Each fix removes one symptom of a view-dependent design (five in one evening). Rejected as the far-shadow foundation; kept as the archived R2a, and its methods (reprojection, history, world-keyed choices) carry over.
- **Native range alone (N1).** No terrain at any range, and resolution and cost limit the reach. Kept as the near-mid layer.
- **Screen-space far shadows.** On-screen casters only, halos at depth edges, double counting with the rays. Rejected; contact shadows stay to 120 m for small detail.
- **Re-issuing the game's draws into a sun-space map.** Real alpha-tested leaves, but objects off screen cannot be redrawn when the sun moves. Kept as a later option for leaf detail (W1 storing UVs and texture references) if per-card opacity is not enough.

### Consequences

- Far shadows and terrain shadows stop depending on the view (field of view, culling, level of detail, draw order), and every consumer gets the same sun answer.
- The RT stage keeps doing what rays do well (reflections, bounce, contact); ray cost is bounded by budgets instead of growing with the screen.
- More GPU memory (clipmaps, W1); W1 needs recon on draw identity before it is safe.
- Days of work in layers. Until a layer passes its gate the current switches stay as they are (keep old work): today's R2a fixes (bone-weighted casters, reprojection, fade-band start, history, fixed leaves) remain NOW TESTING in game until S1 replaces them.

### Amendment 1 (2026-10-22): step 0 and T1 as built

- Step 0: `tools/rt_stability.py` (shuffle, key shift, culling churn on a prepared snapshot). Baseline: RTGI v2 passes the gate
  (<= 0.43 %); the per-pixel far sun rays fail it past 200 m on a key shift even with fixed leaves (1.30-1.43 %) - S1's job.
- T1 stores a **shadow top** per texel instead of a horizon angle: the height below which the terrain blocks the light,
  top = max over s of H(p + s d) - s tan(e), plus a penumbra width from the occluder's distance. One value answers any point
  at that (x, z) (ground, a building, a tree, the water), so the lookup is one bilinear read per level. Levels 2 / 8 / 16 m
  (512^2 each), not 1 / 4 / 16: the terrain's own data is ~2 m at best. One job a frame (a bake or an eighth of a level),
  double-buffered slices, a level swapped in only when complete.
- All or nothing: T1 is live (and the far rays leave terrain to it, bit 31) only with all three levels built from a current
  terrain capture for a light within 2 deg of Fox's; anything else (a load, Mother Base, the moon taking over) hands terrain
  back to how it was. Consumers wired (V1, first two): our sun pass and the river surface (glint included).
- N1 built as `[sun_shadow] range_mult` (default 0 = the game's), not tried in game.

### Amendment 2 (2026-10-22): S1 before W1, and G1's first piece

In game T1 was live 100 % of the time and far shadows still flickered (human: "a ray tracing issue overall, global
illumination also does it"). S1 was built ahead of W1 on the per-frame ray scene (+ the persistent world's static
triangles): its cache and refresh rule (a caster shows at once, leaves after two empty refreshes) already take the view out
of the answer; W1 later fills it with off-screen casters. G1's first piece built at the same time: every ray kind decides a
leaf card by where it is (`rt_leaf_fixed`). Numbers: `analysis/adr0056_s1.md`, `analysis/adr0056_progress.md`.

### Amendment 3 (2026-10-22): stable first, then W1

S1 in game: the first version read its shared texture while the next pass wrote it (evenly half-shaded far land; fixed with a
private copy); after the fix it still popped: re-traced from each frame's draws whenever the sun moved (0.3-0.7 deg every 30 s,
a new map every 10-15 s), and RTGI flickers for the same reason. Human: "Make it stable now: S1 and the far ray shadows off by
default, the game's own shadow map extended (N1, try 1.5x), T1 stays. Then start W1 (the persistent ray world) for RTGI and far
shadows." Defaults now: `rt_sun_far = 0`, `rt_sun_cache = 0`, `[sun_shadow] range_mult = 1.5`, T1 on. The order returns to the
ADR's: W1 before any ray effect that must be stable (S1, G1). Plan: `analysis/adr0056_w1_plan.md`; step W1a (log-only key
probe, `w1_probe`) built.

---

## ADR-0055 — Photo mode lens blur: our own depth of field in place of Fox's DOF_0_ImageBlend

Date: 2026-10-21. Status: built, off by default ("Lens blur: GAME'S"), untested in game. Human 2026-10-16: "we can build a specific one just for that, no need to be the same"; 2026-10-21: "yes, build the photo mode dof pass". Design and evidence: `analysis/dof_recon.md` sections 4, 7 and 10.

**Why.** Fox's gameplay DOF is an 8-bit, 1/4 and 1/8-resolution, unweighted gather. In gameplay it has far radius 0 and an 18 % far blend. That gives clipped grey bokeh, haloes around in-focus edges, a grass smear, and almost no background blur whatever the aperture. Those flaws are structural, so tuning Fox's parameters cannot fix them.

**Decision.**
1. **Slot:** Fox's last DOF draw, `DOF_0_ImageBlend` (`223322ed5a0638a2`), recognised at CreatePixelShader. In HookDraw, while photo mode's DOF is on with Lens blur = PHOTO, our passes draw into Fox's target and Fox's draw is skipped. The bloom and grade still follow, so the result is graded like the frame. Fox's other 7 DOF draws still run, unused. Anything missing (depth, lens, compile) = Fox's draw runs.
2. **Lens:** thin lens on a 35 mm frame. Focal length = the view's own 35 mm equivalent (12 mm x `m_projection[1][1]`), so the blur follows the framing. Focus and f-number come from the panel. The CoC is signed and monotonic in depth. The focus overlay's limits use the same model.
3. **Passes** (`src/shaders/custom/photo_dof.hlsl`):
   - prefilter at half res: linear colour, highlights expanded by an inverse Reinhard on luminance ("bokeh brightness"; Fox's image here is 8-bit, so this stands in for HDR);
   - golden-angle scatter-as-gather at half res (after D. Gustafsson 2018): a sample counts where its own blur reaches the pixel; samples behind the centre are capped at twice the centre's blur, so there are no haloes; near blur spreads over sharp pixels; optional 5-9 blades;
   - composite at full res: sharp where in focus, using the full-res CoC.
   Our own slots (b6 / b7, s6 / s7, t0..t2) and every piece of state touched are saved and put back.
4. **Menu** (photo mode > CAMERA SETTINGS, with DOF on): Lens blur GAME'S / PHOTO, Bokeh brightness, Aperture shape (round, 5-9 blades), Blade rotation, Max blur, Quality STANDARD / HIGH.
5. **Gate 1** (which DOF chain runs in photo mode) is closed by the log, not by a capture. Every 5 s in photo mode the plugin logs the ImageBlend and scatter draw counts.

**Amendment 1 (2026-10-21, human: "it changes, but it doesn't work properly"; asked for anamorphic vs spherical and for a proven algorithm).**
- **What went wrong (screenshots + log):**
  - Lamps stayed small, blocky squares instead of large discs. The 8-bit input had too little highlight energy, and the boost was folded back after the upsample, which made the stair steps.
  - Fox's bloom and lens flare are built from the sharp image before the DOF and added after it, so they pasted sharp shapes back on top.
- **Gate 1 is closed:** photo mode runs the gameplay chain (about 130 ImageBlend draws per 5 s, 0 scatter), and v1 ran every frame.
- **v2:** a port of **Otis_Inf's CinematicDOF v1.2.10** (OtisFX, BSD-2, notice kept; scatter-as-gather after Jimenez 2014 / Nilsson 2012, for LDR screenshots), in `src/shaders/custom/photo_cdof.hlsl`: CoC, near tiles, near CoC blur, pre-blur, far and near ring blurs, tent filter, combiner, post smoothing.
  - Adapted: real thin-lens CoC in pixels; procedural N-blade aperture; anamorphic factors from Squeeze / Cat's eye; "Real highlights" = Fox's scene-alpha HDR luminance (sqrt(L / 32)) above white.
- **New slot:** before Fox's bloom extract (`c852433179703ced`, its first full-res draw). The scene is copied, blurred and written back, so the bloom and flare follow the blur and the alpha still has Fox's HDR. ImageBlend becomes a pass-through (`ps_copy`). If the bloom slot is missed, the whole blur runs at ImageBlend instead.
- **Output alpha:** Fox's value where the image is sharp, the blurred luminance where it is blurred.
- **v1** (single pass) is archived: `[photo] dof_v1 = 1`.
- **Offline GPU test** (`tests\emu\run_photo_cdof_emu.bat`, the plugin's own `pd2_run` on the campfire capture), 1080p on an RTX 4060 Laptop:
  - bright, clean round fire bokeh, no stair steps;
  - Squeeze 1.8 gives tall ovals, 6 blades a hexagon;
  - STANDARD about 12 ms, HIGH about 67 ms.

**Checks:** fxc with warnings as errors (gather compiles in 0.12 s). `tests/emu/photo_dof_preview.py` is the same three passes in numpy on the campfire capture, with depth rebuilt from Fox's own DOF ratio. At 135 mm, f/1.4, focus 25 m: a bright fire bokeh, a clean foreground blur, no haloes. A faint dotted texture shows at STANDARD; HIGH uses more samples. **Open:** cost at 1440p (STANDARD / HIGH) and the in-game look.

---

## ADR-0054 — Ground relief: real bumps on the terrain from Fox's own normal maps, carved down on the footprint tessellation path

**Status:** accepted, built 2026-10-20 (human: "This won't impact lighting, we can work on it... let's try it"); off by default (`[ground] relief = 0`), UNVERIFIED in game. (ADR-0053 is reserved by the world-state proposal in `analysis/world_state_research.md`.)
**Date:** 2026-10-20
**Phase:** world extras, beside ADR-0043 (footprints)

### Context

FINDINGS "Ground relief from the terrain textures" (2026-10-19): Fox's terrain has no height texture (the normal atlas uses A and G only; the other channels are constant). A height rebuilt from the normals by FFT integration is physically right on the sand-ripple layers (29 cm apart, 2 cm high); with the slopes clamped at 2 (63 deg: compressed normals lying flat made 1-2 m spikes) every layer comes out between sigma 0.56 cm (sand) and 3.4 cm (rock slabs). One texture repeat is 4 m (Afghanistan, `m_materials[2]` = 2048). Since ADR-0043 amendment 4 every terrain draw near the camera (depth pre-pass, colour pass, sun shadow) already goes through our VS + HS + DS (`[ground] tessellation = 1` by default since 2026-10-17). Fox's road decals (`NewTerrain_Decal`, reversed Z GreaterEqual, depth write on, no bias) sit on the same flat heightmap.

### Decision

1. **Height build on the GPU, in memory only** (`ground_relief_cs.hlsl`, nothing written to disk, no game file touched): when the plugin first sees Fox's normal atlas (terrain PS t1) it rebuilds one layer per frame: slopes (gx = -nx/nz, gy = +ny/nz, |g| <= `relief_slope_max`) -> DFT (exact for the 480-texel period of a tile, no power of two needed) -> integration with a high-pass (wavelengths above `relief_cutoff` x repeat removed: 1 m) -> inverse -> **carve**: h' = smooth-min(h - `relief_top` x sigma, 0). Result: an R16_FLOAT array (one slice per atlas layer) with mips, in texels. A new atlas (other map, texture setting) rebuilds it.
2. **Carve only (h' <= 0).** The ground only goes down: road decals (flat heightmap, GreaterEqual) always draw and keep roads flat in depth; nothing Fox placed on the ground (grass roots, props, feet on the collision ground) is buried. Cost: things can float up to the trough depth (about 1-3 cm on sand and dirt).
3. **Displacement in our domain shader**: Fox's two strongest layers and weights at the vertex (replica of `NSelectMaterials`, as amendment 5's contact pass), heights blended like Fox blends albedo, x per-map per-layer gain (`relief_afgh` / `relief_mafr`, default 1 = the normals' own amplitude) x `relief_strength`, clamped to `relief_max`, faded out between `relief_near` and `relief_far` from the camera, along world up. All three passes use the same code (`precise`), so the colour pass still finds the pre-pass depth (EQUAL).
4. **Tessellation by distance**: edge factor = edge length / max(`relief_edge`, distance x `relief_edge_per_m`) inside `relief_far`, max with the print factor; partitioning changed from integer to fractional_odd (no popping as the camera moves); patches outside the current pass's view (with the carve depth as margin) get factor 0 (culled) - Fox draws the whole 64 m near patch.
5. **Latch**: relief live for a frame only when the tessellation stages are live, the atlas is rebuilt and Fox's terrain tables / constants are captured; latched at the camera-velocity draw like the tessellation switch. Works with footprints switched off (relief-only frame: prints off, same latch). Needs Fox's Motion Blur on (same hook).
6. Toggles: `[ground] relief` (default 0, NOW TESTING row in the developer tools), the parameters above, debug view none (the displaced depth shows in every depth-based effect).

### Verification

Offline: (1) `tests/emu/run_relief_emu.bat` runs the build CS on the exported atlas and compares every layer with the numpy reference (`tools/relief_reference.py`, same maths); (2) `tests/emu/run_terrain_tess_emu.bat` test C on exported terrain patches of `phase2a_field_exhigh`: relief on -> carve only (never nearer than Fox's ground), zero holes for the EQUAL colour pass, relief off = Fox's depth (test A), triangle counts. In game: log line `ground relief built` (layers, ms) and `ground relief live`; human A/B on sand, dirt and rock, roads still drawn, no holes / flicker, frame time.

### Rejected

Parallax occlusion mapping now (needs our own copy of Fox's terrain pixel shader; breaks down at the low grazing view of third person; can come later for pebbles under ~3 cm). Height from albedo brightness (flat on the ripple layers, which have one colour). Mean-centred bumps (hide road decals where the ground rises). A CPU FFT (BC3 read-back and decode, worker thread; the GPU DFT is < 1 ms per layer).

### Amendment 1 (2026-10-20, human after the first test: "works surprisingly well on Afghanistan"; "pushes stuff down: won't that make things float?"; "dark squares with sides and corners in 3D geometry"; "add a POM option so users can choose")

1. **Dark squares = sun shadows (fixed).** Fox draws terrain into the sun-shadow map with front faces culled and no depth bias (EID 9943.., FINDINGS), which only works for ground that is smooth at shadow-texel size. Carved dimples put their sun-away walls into the map and the ground round them tested as shadowed: the finest cascade went dark, its border the straight edge (human screenshots 2026-10-20 13:23). The relief now stays out of the sun-shadow pass (`NewTerrain_Shadow_vs` draws get an all-zero cRelief): the map keeps Fox's ground, and the shadow pass keeps Fox's triangle count. Small-scale shading of the bumps comes from AO / ray-traced light. Correction (same day, measured): Fox's terrain shadow draws write 0 texels (the map holds no ground), so the cause of the squares is not shown; see FINDINGS. The later 3D-only grey ground with dark blobs (Africa) points at the effects that read depth (AO, contact shadows, ray sun shadows over Fox's flat copy); A/B pending. Open: the ray-traced light's own copy of the terrain (vx_after_draw re-issue) is Fox's flat ground, so deep carves may be a little darker in ambient (lighting session's code, untouched).
2. **Centred bumps, roads kept flat.** `relief_balance` (default 1 = centred: lift = balance x top x sigma per layer, read back after the build; 0 = carve only). Things float at most half as much and sink a little into bumps instead. Roads: Fox's road decals (`NewTerrain_Decal`) are drawn again from above into a 1024^2 world mask (5 cm, 51.2 m round the camera) during the G-buffer pass; the next frame's domain shader flattens the relief on it and 15 cm round it. The decal VS's position math is the terrain's (rows 4..7 x m_viewWorld), so rows 4..7 := orthographic x inverse view lands it from above; Fox clips each road segment by four planes in the camera's clip space (VS b7), which a small compute pass moves into the top-down clip space per decal (`relief_roadtop_matrices` in `mgsvcs_ground_relief.h`, `cs_planes`). Verified on `bike_straight` (road under the camera): Fox 599,756 road pixels; carve only 599,756; centred + mask 599,754; centred without mask 426,764 (29 % of the road hidden: the reason for the mask).
3. **Parallax mode** (`[ground] relief = 2`, menu `PARALLAX`): Fox's two terrain pixel shaders ported (`ground_terrain_ps.hlsl`, matches Fox's three G-buffer targets on all 226 colour patches: albedo bit for bit, 1 / 3 px at 1 / 255 in the others) with a parallax occlusion march through the same relief array (carve heights; `relief_pom_steps`, `relief_pom_travel` caps the sideways shift at grazing views). Swapped in at terrain colour draws, with or without our tessellation path; the depth pre-pass and EQUAL test are untouched. Checked against the geometry mode as ground truth: where the carved geometry changes the picture, parallax is closer to it than Fox's flat ground (mean difference 27.6 vs 38.2); flipping either axis or both makes it worse (33.4 / 32.1 / 34.0).
4. Menu: WORLD > Ground relief = OFF / 3D GEOMETRY / PARALLAX (saved as `[ground] relief` 0 / 1 / 2, kept across deploys); developer tools: balance (geometry), steps and sideways limit (parallax).
5. Rocks (human: "could we do the same to some rocks?"): answered, not built. Rocks are models drawn by about a dozen Fox model shaders (mainly `fox3ddf_blin_clone`, 19 instanced draws, ~1 M indices in the field capture), each with its own textures and UV seams (displacement opens cracks along seams); a separate thread, starting with recon and parallax on the rock pixel shader.

### Amendment 2 (2026-10-20, human A/B: "it's only fixed when I press the rtgi"; "Ground Detail an on/off switch; when on, below it the technique (pom or tessellation) and intensity")

1. The 3D-only grey ground with dark blobs comes from Global illumination RAY TRACED: contact shadows off and AO off change nothing; SCREEN-SPACE clears it (screenshots 20261020160313 / 160315). The ray pass keeps Fox's flat terrain, and points the relief puts below it are darkened. Fix on the lighting side: rt_lift (rays start above Fox's flat ground), built by the lighting session, deployed with its next round.
2. Player menu, WORLD: **Ground detail** OFF / ON; when on, **Technique** POM / TESSELLATION and **Intensity** LOW / MEDIUM / HIGH (relief_strength 0.5 / 1.0 / 1.6). Saved as [ui] ground_detail / ground_detail_tech / ground_detail_intensity; [ground] relief and relief_tech (new: the technique kept while off) follow.

### Amendment 3 (2026-10-20, human at an Afghanistan river: "it shows the textures I mentioned")

The river cobbles (under the water and on the bank) are terrain: class 21 in plugin snapshot 20261020_225327, which in Afghanistan is layer 14 alone, but layer 14 in the field capture's atlas is dark soil. So the atlas layers hold other ground at the river, and the log shows no rebuild between the field and the river: LIKELY Fox rewrites the atlas in place. The relief would keep the old area's shapes. Each layer now gets a fingerprint (`cs_probe`: 64 mip-0 texels) when it is built; every 120 footprint frames all layers are probed again, and a layer that changed is rebuilt (one per frame, ~2 ms), then the mips and sigmas are refreshed. This also covers higher mips streaming in after the first build. Log: `ground relief: Fox rewrote atlas layer(s) ... rebuilding` / `rewritten layers rebuilt`. Offline: `run_relief_emu.bat` copies layer 3's tile over layer 14 in a copy of the atlas: only layer 14 is flagged, and its rebuild equals layer 3's slice exactly.

**Read-backs fixed (2026-10-21, 7b19461):** Fox records the footprint frame on a deferred context, where `Map(READ)` always fails. No `ground relief sigma per layer` line was ever logged, so until then the lift stayed 0 (carve only: `relief_balance` had no effect in game) and this amendment's fingerprints never came back. The copies stay on the frame's context; `ground_after_execute` (HookExecuteCommandList) maps them on the immediate context 6 footprint frames later.

### Amendment 4 (2026-10-21, human: "pom seems to be more detailed regarding how the tiny little pebbles are highed, while in tesselation seems more random")

The triangles are never finer than `relief_edge` (3 cm), the GPU splits a patch edge at most 64 times, and the domain shader reads the heights blurred to the triangle size (lod = log2(spacing / texel), 0..4) so they do not flicker: pebbles of 1-3 cm come out as lumps that only roughly follow the painted ones. Denser triangles were rejected: about 0.5-1 cm triangles would be needed (1-3 px each, several times the shading work), and the 64-split limit caps them on Fox's large patches. Decided with the human: **TESSELLATION = real geometry for the big shapes + a parallax march for the finer detail; POM stays its own option.** On the tessellated colour draws our port of Fox's terrain PS is swapped in with `RELIEF_POM_DETAIL`: it marches only the residual depth (the pixel's own lod minus the geometry's lod). Stored heights are <= 0, so the detail can rise above the triangles by at most the blurred depth; the ray starts 1.25 x that far above them and the crossing is refined by 4 halvings. `[ground] relief_tess_detail` (1, developer tools checkbox for A/B). Not covered: the road mask (the geometry is flat under road decals, the march is not; the decal hides the terrain there). Offline (`run_terrain_ps_emu.bat`, phase2a field, 226 colour draws): where today's triangles miss the finest geometry the tessellator gives (87,796 px), the mean albedo difference to it drops from 27.4 (triangles) to 21.7 (triangles + detail; parallax alone 30.1); closer on 56.3 %, clearly worse on 4.6 %. GPU cost not measured yet.

---

## ADR-0052 — Strand hair in game: lit strands written into Fox's light buffers right before its lighting combine

**Status:** archived 2026-10-17 (amendment 2), with ADR-0048 / 0049: [hair] enable = 0, developer tools > Hair (archived) only. Built 2026-10-16 (human: "go, do the in-game version").
**Date:** 2026-10-16
**Phase:** side project "Snake's hair" (analysis/hair_strands_plan.md phase 2), after ADR-0048 / 0049

### Context

Phase 1 (debug lines, passed in game) grows a groom from Snake's hair cards. The lit look was built offline (tests/hair_strands_gpu_check.py: hair_strands.hlsl on captures, calibrated against the game's own hair in real sun). Recon (bike_turn, 2026-10-16): Fox's lighting combine (b94d5406d4afc98b, DR_VolFog_TppTonemap_ps) also fogs and tonemaps (output 8-bit), its inputs are albedo t8, diffuse light t9, specular light t10 (both R16G16B16A16, the sun pass's two targets) and depth t11. The plan's H5 (a hook inside our combine copy, the lighting session's file) would only work while that copy is live.

### Decision

1. Characters, not Snake only: every fox3ddf_hair_ps draw belongs to the character whose hair texture (t0) it reads; its draws are learnt over 3 frames, then streamed out into its own region of one buffer (4 characters x 4096 triangles), read back, baked (hair types from the painted length; Snake's known meshes keep their exact tables). A new draw (another mesh) relearns.
2. In STRANDS mode the cards stay out of the G-buffer (still in the shadow pass) while the strands are drawn.
3. At Fox's first sun draw of a frame: the diffuse light buffer is copied (light before the sun) and cPSScene rows 0-23 / cPSLight rows 0-8 are copied (their bound ranges) for the sun's direction and colour.
4. Right before Fox's combine: per character cs_points, deep opacity map, lit strands into an HDR target, the hair's opacity at the surface; then ps_compose writes into Fox's own light buffers: diffuse = (ambient x occlusion + sun x hair shadow) x uncovered share, specular = specular x hair shadow x uncovered share + the strands' light. Fox's combine (or our copy of it) then fogs, exposes, tonemaps and grades the hair like everything else; no change to the lighting session's shaders.
5. Sculpted hair (ADR-less offline work: hair modelled into a head mesh) stays offline: the texture detector also fires on Snake's stubble and on clothing drawn with the skin shader.

### Consequences

Every effect after the combine sees the hair; fog on the strands is Fox's. Cost ~3 ms per close-up character (no level of detail yet: performance after the look, human 2026-10-12). Strands have no object velocity of their own (the skin under them moves the same way). Card shadows from Fox's shadow map and our hair shadow both darken the scalp (watch for too dark). Verification offline: hair_strands_emu runs the same shaders incl. ps_compose on materials-frame2406.

**Amendment (2026-10-17, first human test: "working, but the colour is wrong, Snake shows as blond; too few lines, parts of scalp without hair", screenshots in the ACC interior):** the log shows everything ran (Snake's known mesh, 59,998 strands baked in 4.5 s, lit pass at 2560x1440, ~1.05 M segments). Cause: with the cards left out, the scalp shows between strands, and strands more than 1.5 cm from the skin took the sun by their own normal (no world shadow: the hull's shade did not reach them) -> golden. Fix (built, deployed when the game is closed): `[hair] strand_undercoat = 1` (default): the game's hair cards stay drawn under the strands - full coverage, and each strand's ambient / sun at its root then come from the lit card (the game's own light and shade); depth tolerance 2 cm (strands under the outer card still show); light-through (TT) also gated by the sun at the root. Offline `--undercoat`: `undercoat_compare.png`. Open: Fox's shadow-map lookup for strands far from any surface (the lighting session's cascade code).

**Amendment 2 (2026-10-17, human after the helicopter retest: "that's not working properly. Let's archive everything hair related and commit for now"):** the second test (helicopter) showed no difference between OFF and STRANDS: the ACC frame has no Fox sun pass and the lit pass waited for one (log: shaders ready, never "lit strands drawn"). A no-sun fallback was added (the combine's own t9 / t10 as the light; `hs_light_at_combine`) but not tested. Archived with soft edges / highlights / glow (ADR-0048 / 0049): the end-user menu's HAIR rows and their saved [ui] keys are gone, `[hair] enable = 0` by default (no hair hook installed), every switch kept in the developer tools section "Hair (archived)" (mgsvcs_hairgroom.h `hair_menu_section`, needs enable = 1 and a restart). Nothing removed: code, shaders, offline tools and the plan stay. Open when it comes back: the look outdoors (blond, scalp), interiors (no-sun path untested), sculpted hair, LOD.

---

## ADR-0051 — Grass that bends and stays flattened: Fox's grass vertex shader ported, bent by the footprint contact map

**Status:** ARCHIVED 2026-10-17 (human: still not working after amendment 1; "remove that functionality for now"): off, menu entry in a collapsed 'Archived' node, code kept. Was: accepted, built + deployed 2026-10-16 (human: "do the 3" = grass from the footprints follow-ups), off by default, untested in game
**Date:** 2026-10-16
**Phase:** 8 (world extras), on the ADR-0043 contact map

### Context

Fox's grass is one instanced vertex shader (`fox3ddf_fast_wave2_clone_vs` 1bd79dceb3e4db32, PS 6910…): a small card mesh drawn up to 264 times per draw from a 3 x 4 instance matrix, with its own wind sway weighted to the blade tip (FINDINGS "Grass vertex shader"). Grass draws only into the G-buffer: no depth pre-pass, no sun-shadow draw, no object velocity. So one VS swap reaches all of it.

### Decision

1. Port the VS exactly (`src/shaders/custom/ground_grass_vs.hlsl`), proven against Fox in `tests\emu\run_grass_vs_emu.bat` (all outputs identical on 4 draws, 8,000+ vertices).
2. GRASS_BEND: after Fox's wind, rotate the whole blade about its root (the instance origin) by up to `grass_angle` (1.2 rad), away from the most pressed side (gradient of the trample field round the root, radius `grass_radius`); on a flat trail a direction hashed from the root. Normals and tangents rotate with it, so lighting follows.
3. Trample field in the footprint compute pass (ground_prints.hlsl): a body part below `block_height` above known ground that moves (object motion > 0.75 px) or stands on ground seen free presses a 30 cm disc; it decays over `grass_recover` (30 s). Wind-swayed trunks barely move at their base and never stand on free ground, so they do not flatten the grass round them.
4. Plugin: Fox's grass VS captured by hash, ours swapped in at its draws inside the DLAA jitter scope (same input / output signature, Fox's input layout and PS stay), switch latched once a frame. `[ground] grass_bend` off by default (one layer at a time).

**Amendment 1 (2026-10-17, human screenshots: grass round every bush turned dark and spiky with the bend on):** wind-swayed bushes and shrubs write object velocity, so the screen trample marked the grass round them. Now foliage pixels (class 43 or RT2 translucency > 0.25) never press grass or ground (they still keep their cells from counting as free), the from-below replay skips the alpha-cut velocity VS (GBufferMaskedVelocity: leaves), and the default bend is 0.9 rad (1.2 laid the blades flat enough to turn dark).

### Consequences

Grass writes no object velocity, so DLAA has no motion vectors for the bend (same as Fox's own wind): possible slight smear while blades move. Trample needs known ground under the grass: in grass so dense that the terrain is never visible, nothing bends.

---

## ADR-0050 — Cutscene lens test: Fox's own HDR bokeh switched on, and oval (anamorphic) bokeh, both off by default

**Status:** built + deployed 2026-10-16, bit-exact in capture replay (switches off), UNVERIFIED in game (both switches off by default).
**Date:** 2026-10-15
**Phase:** side project "depth of field" (`analysis/dof_recon.md` section 8; FINDINGS "Depth of field")

### Context

Recon of the human's cutscene captures (`captures/inbox/dof_cut_frame*.rdc`, 2560x1440) found that cutscenes do not use
the gameplay DOF. They run a separate sprite-scatter bokeh chain, `DOF_Scatter*`, at half resolution in RGBA16F
(bake `971f77fd83bf5c66` ... final `7e121273c301f9d1`). Two facts make a cheap test possible:

- **HDR bokeh is already in Fox's bake shader, switched off.** `ColorDecode` in `DOF_ScatterBakeFirst` rebuilds HDR from
  the scene alpha (`a^2 * MAX_LUMINANCE`) and rescales the colour when that is >= 1, capped by `localParam[2].y`. The cap
  is 0 in all six analysed shots, so out-of-focus highlights stay LDR (dull grey discs).
- **The bokeh shape is a round quad.** `DOF_ScatterSprite_vs` (`786feb31ca8af0d0`) sizes each sprite as
  `offset * scaleFactor * localParam[2].xy` (per-pixel NDC steps, same in x and y). Its energy is normalised by
  `pi r^2 * 0.93`. The PS maps a round 64x64 aperture texture across the quad, so a taller quad gives an oval disc
  with the same texture.

Kojima's cinematic camera work is the motivation for anamorphic. We have not confirmed any statement of his about
anamorphic lenses, so the look is judged by eye, not matched to a reference.

### Decision

Two independent switches, both **off by default** (one layer at a time), in a new `[cutscene_lens]` ini section and the
Image menu ("Cutscene lens"). They only touch the `DOF_Scatter*` shaders, and gameplay never runs those.

1. **Bright bokeh** (`[cutscene_lens] hdr_bokeh = 0`, `hdr_cap = 8`).
   - Our copy of `DOF_ScatterBakeFirst` (`971f77fd83bf5c66-ps_replace.hlsl`, Fox's HLSL from the SDBG chunk, same
     signature and registers) is bound in place of Fox's at bind time (HookPSSetShader, as ADR-0049).
   - The only change: the cap reads `max(localParam[2].y, b12.hdr_cap)`.
   - b12 is bound around the draw. All-zero b12 gives Fox's math.
2. **Oval bokeh** (`[cutscene_lens] anamorphic = 0`, `squeeze = 1.6`, vertical stretch).
   - Our copy of `DOF_ScatterSprite_vs` (`786feb31ca8af0d0-vs_replace.hlsl`) is bound in place of Fox's at bind time,
     through HookVSSetShader (already hooked: `t_lastVs`).
   - It multiplies the quad's y extent by `squeeze`, and `cocAreaSize` by `squeeze` too, so a disc keeps its energy.
   - Same b12 scheme; squeeze 1 gives Fox's math.
   - No new texture: the round aperture texture stretches with the quad.
   - Optional later: an oval texture with a brighter rim (the "anamorphic" edge), only if the plain stretch looks thin.
3. Nothing else changes: the gameplay `DepthOfField*` chain, the cutscene focus / lens data and the composite all stay as
   they are. Stronger blur, horizontal flare streaks and gameplay use are out of scope (see Limits).

### Gate 0 (before building switch 1)

The HDR rebuild only works if the scene alpha still holds the combine's luminance (`sqrt(L/32)`) when the bake reads it.
In gameplay the DOF overwrites it, and in cutscenes transparents may have written to it.

- **Check:** in `dof_cut_frame6131` and `4014`, read the alpha of the bake input (res 2146 at the `DOF_ScatterBakeFirst`
  draw). Compare it to the combine's alpha on the same pixels.
- **If it matches:** build switch 1 as above.
- **If it doesn't:** switch 1 needs our own luminance copy taken at the combine, which ADR-0044's HDR copy may already
  provide. Re-scope switch 1 then. Switch 2 does not depend on this.

**Gate 0 result (2026-10-15, `tools/rdc_dof_alpha.py`, `analysis/frames/rdc_dofalpha_dof_cut_frame6131.txt`): PASSED for
`6131`.**
- **The luminance survives.** Between the combine (EID 21813) and the bake (EID 22807), the sky draw sets alpha to 0
  on the sky (750k px) and glass changes 57k px. Everything else is untouched: 9,433 of the 9,434 HDR pixels reach the
  bake unchanged.
- **Sky gets no expansion.** Its alpha is 0, so the bright bokeh never applies to the sky.
- **The effect is modest in daylight.** The brightest pixel in this frame is a = 62/255, i.e. L = 1.9x white, and only
  0.26% of pixels exceed 1. Bright bokeh shows mostly on small lights at night.
- **4014 doesn't count either way.** It is the dusty ground shot, with no pixel above L = 0.64 at the combine. Its
  later readbacks alternated between two states and are not trusted, so the run was stopped.
- **Remaining check:** a night cutscene capture (already listed under Verification) to see real bright highlights.

### Verification

- **Offline, capture replay** (`tools/rdc_replace_test.py` with the PS / VS swap):
  - With b12 = 0, the DOF composite output is **bit-identical** to Fox on `dof_cut_frame6131` (shallow focus) and
    `4014`.
  - With switch 2 on, discs on blurred areas are `squeeze` times taller than wide (measured on an isolated highlight).
  - Mean brightness of the far image stays within 2% (the energy term).
  - With switch 1 on, pixels with alpha luminance > 1 in out-of-focus areas get brighter. Pixels in focus stay identical.
- **Capture needed (human):** a cutscene with small bright lights out of focus, e.g. a night cutscene or Mother Base
  lights behind a character. None of the current captures has them, so switch 1 cannot be judged by eye offline.
- **In game (human):** play the same cutscene with each switch on alone, then both. Check:
  - discs look oval, not smeared;
  - no flicker or edge seams;
  - no blown-out blobs. If there are, lower `hdr_cap`.
- **Cost:** two shader swaps, no extra passes. Expected cost is within noise; the bigger HDR discs may add fill on the
  160x90-480x270 sprite levels. Measure once with the frame timer (visuals first: report it, do not optimise yet).

### Built (2026-10-16)

- `src/plugin/mgsvcs_dof.h`: captures Fox's `971f77fd83bf5c66` / `786feb31ca8af0d0` at creation and swaps in our copies at bind
  time (HookPSSetShader / HookVSSetShader) only while a switch is on. `DofScope` binds b12 (`cMgsvcsDof`: x = squeeze,
  y = HDR cap) around the bake `Draw` and the sprite `DrawIndexed`, and puts Fox's b12 back afterwards. `[cutscene_lens]`
  in the ini; menu Image > CUTSCENE LENS (Bright bokeh, Oval bokeh; Advanced: Bokeh brightness cap, Oval squeeze).
- **Our copies keep Fox's operation order.** `src/shaders/replacements/971f77fd83bf5c66-ps_replace.hlsl` and
  `786feb31ca8af0d0-vs_replace.hlsl` were written from the DXBC, with every intermediate marked `precise`. Fox compiled
  without optimisation, so plain `/O3` fused multiply-adds and folded pi x 0.93. That gave +-1 level on 20,583 px of
  the final image; `precise` removed it.
- **Approach change from the Decision section.** The sprite VS change was first planned as a cbuffer patch. It became a
  shader copy instead: the replay tool can only swap shaders, so a copy is the only route that can be verified offline.

### Verification results (2026-10-16, `captures/inbox/dof_cut_frame6131.rdc`, final composite EID 23609)

- `tools/rdc_replace_test.py`, both copies, `MGSVCS_DOF_TEST_SQUEEZE=1;MGSVCS_DOF_TEST_CAP=0`: **0 pixels differ** from
  Fox at 2560x1440 (`captures/results/replace_dof_cut_frame6131_23609_{fox,ours}_off2.png`).
- **Squeeze 2** (`_oval2`): 2.4 M px change, max 44 levels. Image mean 131.92 -> 132.17 (+0.2 %): energy kept. The
  blurred background smears vertically, so horizontal edges blur more than vertical ones (vertical ovals).
- **Cap 8** (`_cap8`): 124 k px change, max 33 levels, all on out-of-focus sunlit highlights (stone tops). In-focus
  pixels and the sky are unchanged.
- Sheet: `captures/results/dof_lens_6131_sheet.png`.
- **Not yet checked:**
  - in game (switch each on alone during a close-up cutscene);
  - a night cutscene with small lights (the real test for bright bokeh);
  - clipped discs at large squeeze (Open, below).

### Open

- **Does photo mode use this chain or the gameplay one?** The planned photo-mode capture at f/1.4 answers it. If it is the
  scatter chain, both switches work in photo mode too.
- **Disc-size clamp:** the sprite levels cap `halfCoC` at `localParam[2].z/.w` (20 / 6 half-res px). A taller disc can hit
  the level's quad size limit. Check for clipped discs in the replay.

### Limits

- **Cutscenes only.** Gameplay keeps its gather DOF (halo / grass smear, recon sections 4 and 7) until a separate
  replacement.
- **Fox's per-shot settings stay authoritative.** In wide shots the CoC is under 1 px, so neither switch shows. The
  effect is visible mainly in close-ups (frames 4937, 5215, 6131).
- **No horizontal flare streaks.** They belong to the bloom / lens-flare pass (`SSLensFlarePass*`), and get their own
  ADR if wanted.
- **ADR number:** parallel sessions have collided on numbers before. If another session took 0050, renumber this one.

---

## ADR-0049 — Hair shading: our copy of the hair G-buffer shader (second highlight, backlight glow), no lighting file touched

**Status:** built 2026-10-14, Fox-exact in capture replay, UNVERIFIED in game (both switches off by default).
**Date:** 2026-10-14
**Phase:** side project "Snake's hair" (after ADR-0048)

### Context

`fox3ddf_hair_ps` (`d5e8cbe4ed6207cf`, analysis/materials.md "Hair") bakes ONE Kajiya-Kay highlight for ONE light
(`m_dominantLightDir`) into RT2.y; the sun / lamp passes multiply it by a broad flat lobe. Hair translucency (RT2.w) feeds
only Fox's wrap term `max(t * m.w, N.L + t (1 - N.L^2))`, and the material table's hair translucency scale is 0
(idx 129 row 0 .w), so there is no backlit glow. The lighting session owns the sun / lamp shaders (ADR-0044), so a per-light
strand highlight there is out of reach for now.

### Decision

1. `src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl`: Fox's shader rewritten from the DXBC, same signature and
   registers, plus `cMgsvcsHair` at b12. All-zero b12 = Fox's math. Bound in place of Fox's at bind time (HookPSSetShader ->
   `hair_bind_ps`; `t_lastPs` stays Fox's so the draw still knows it is hair), b12 bound around the draw (`HairEdgeScope`).
2. **Highlights** (`[hair] highlights`, menu Image > Hair highlights GAME / IMPROVED): textbook Kajiya-Kay on the strand
   (binormal) shifted along the normal by `g_tex_shift` (Scheuermann 2004) with Fox's exponent, plus a second, wider highlight
   shifted the other way (Marschner TRT), strength 0.35 x the hair's brightness x shift-texture variation. RT2.y is one 8-bit
   number: the second highlight cannot be coloured (said so in the menu help).
3. **Backlight glow** (`[hair] glow_on`, menu Image > Hair backlight glow): translucency = max(texture, 0.8 x
   saturate(-V.L)^4). Fox's wrap term then lights the hair only near the silhouette (N.L ~ 0), with the sun shadow; the
   camera-facing side (N.L ~ -1) gets nothing extra. Also softens lamp terminators on hair and lightens contact shadows there
   (both read RT2.w).
4. Works with any anti-aliasing. Advanced sliders: highlight strength, second highlight, glow strength, glow sharpness.

### Verification

- Capture replay (`tools/rdc_replace_test.py`, `materials-frame2406`, EID 1984, new `MGSVCS_ALL_TARGETS=1`): with b12 = 0, RT0,
  RT1 and RT2 are **bit-identical** to Fox over the whole 1920x1080 frame. With the look on, only RT2.y changes, and only on the
  29,864 hair pixels.
- Light lab (offline-only `MGSVCS_HAIR_FAKE_L`, `captures/results/hair/hair_light_lab.png`): side light: highlight mean on hair
  0.019 (Fox) -> 0.028 (ours), same placement plus a faint second band; backlight: translucency 0.115 -> 0.369.
- `tests\emu\run_hair_emu.bat`: our copy builds through the same compile path; bound only for the hair shader, only while a switch
  is on; b12 holds the settings during the draw and Fox's b12 is restored.
- Not verifiable offline: the lit result. The captures have no sunlit close-up (2406 is indoors, lit from the front; 3483's
  soldier is far). In game: pending.
- **Amendment 2026-10-14 (human: "didn't notice any difference"; hair lab `tests/hair_lab.py`, 2406 relit by a white sun, no
  shadow):** the defaults change the graded image by a mean of 3.4 / 5.0 levels on changed pixels (side / back): invisible, as
  the human saw. Strong settings (highlight x3 + second 1; glow 1, sharpness 1): max 83 / 93, mean 5.4 / 9.5: visible, but as
  whitish streaks and lighter hair, not a Delta-like sheen. Conclusion: changing only what the hair shader stores cannot give
  the look; the lighting passes must shade hair per light, which needs the strand direction there.

### Limits

The highlight is still baked for one light and scaled by Fox's broad lobe: a Delta-like per-light strand highlight needs the
sun / lamp passes (lighting session, later). Hair self-shadowing stays a lighting-roadmap item (ADR-0044 owners).

---

## ADR-0048 — Soft hair edges: a hair-only stochastic cut-out that DLAA averages

**Status:** built 2026-10-14, offline GPU test passes, UNVERIFIED in game (off by default).
**Date:** 2026-10-14
**Phase:** side project "Snake's hair" (human compared MGSV with MGS Delta, asked to improve the hair)

### Context

Recon (FINDINGS "G-buffer", `analysis/materials.md` "Hair"): Snake's hair is alpha-tested cards drawn by `fox3ddf_hair_ps`
(`d5e8cbe4ed6207cf`), which discards when `alpha < t15.w * m_param.w`. t15 is Fox's shared 8x8 `g_tex_mesh` with A = 64 in
every texel and `m_param.w` = 1, so every strand tip is cut hard at alpha 0.25. Only the object fade (t15.x, a Bayer rank) is
dithered. The global "dither rotation" (`[dlaa] dither_rotate`) moves only that fade pattern, for every G-buffer shader, and is
off since 2026-10-11 (suspected of blinking fading objects).

### Decision

1. For draws whose bound PS is Fox's hair shader only (`HairEdgeScope` around DrawIndexed / DrawIndexedInstanced), t15 is
   swapped for our own 8x8 texture and put back after the draw. R = Fox's fade ranks (captured when Fox creates g_tex_mesh,
   fallback = the ranks dumped from the River Africa capture), so fades match the body. A = a cut per pixel:
   `cut + cut * softness * ((rank + 39 n mod 64 + 0.5) / 32 - 1)`, n = DLAA frame. Defaults cut 0.25 (Fox's), softness 1, so
   the cuts spread evenly over 0..0.5 and every pixel visits all 64 in turn. Converged coverage = min(1, alpha / 0.5): the same
   total as Fox's step, with a soft ramp instead of a step.
2. Only while DLAA evaluates (fresh within 300 ms); FXAA / SMAA / F6 / a stall keep Fox's texture. The texture is updated on
   the immediate context after each DLAA evaluation (same point as the dither rotation).
3. Our texture has G = 0 so the create hook never takes it for Fox's g_tex_mesh.
4. Toggles: `[hair] enable` (arms, restart), `soft_edges` (live, default 0), `softness`, `cut`; menu Image > Soft hair edges
   + Advanced "Hair edge softness" / "Hair thickness cut" (saved to [ui]). New file `src/plugin/mgsvcs_hair.h`, one-line hooks.

### Verification

`tests\emu\run_hair_emu.bat` (GPU, the plugin's own header; Fox's cut-out lines copied into a test PS): Fox's step at 64/255;
64-frame coverage identical for every pixel of a column, within 0.008 of the ideal ramp, total coverage 0.750 vs 0.750;
softness 0 = Fox bit for bit; no swap when DLAA is stalled or another shader is bound; Fox's t15 restored after every hair draw.
Preview: `captures/results/hair_soft_edges.png` (synthetic strands). In game: pending (HUMAN ACTION).

### Risks

DLAA keeps a shorter history than 64 frames, so some grain may remain on fine strands (fallback: lower softness). Dithered depth at
hair edges reaches GTAO and velocity (expected to be absorbed by DLAA). Fox's hair shadow-map pass is unchanged (hard edges in
shadows).

---

## ADR-0047 — Film look ("80s movie filter"): 5247-style negative -> measured Kodak 2383 print, as one baked LUT plus halation and grain

**Status:** accepted, done (human 2026-10-14: "Done", feature closed). F4 (damage burnt-film overlay) stays open as a separate item.
**Date:** 2026-10-14
**Phase:** 4 (post / grading, Tier 1)

### Context

Kojima's cut MGSV full-screen effect was the 「80年代映画フィルター」 ("80s movie filter"), also called the "Apocalypse Now
filter" (his JP tweet 433937825684131841, 13 Feb 2014; cut for processing cost; the damage burnt-film overlay is the
leftover). Human 2026-10-14: emulate it precisely, the way film-emulation plugins (Genesis, Filmbox, Dehancer) do,
taking Fox's existing grade into account.

Research (sources in the human report): Apocalypse Now (Storaro, 1976-77 shoot) was on Eastman Color Negative II 100T
**5247** (35 mm, Technovision anamorphic), printed by Technicolor (dye-transfer only for Redux, 2001). 5247 has no data
sheet online (the 1974 / 1980 sheets exist in Brian Pritchard's archive, on request). Documented traits: more contrast
and less latitude than VISION3 (~7-8 stops), shadows that crush, saturated reds, deeper / cooler greens, blues lifting
toward white / magenta, bronzed skin. Kodak's current print stock 2383 (descendant of the 1980s 5384) has a public data
sheet (H-1-2383, 2022): characteristic curves, dye spectra, sensitivities. Genesis models the same stages we do
(negative stock, development / push-pull, interlayer, printer points, print stock, halation, grain); its internals are
not public, and spektrafilm (open spectral simulator) is GPL-3, so neither is copied.

Recon (FINDINGS "Post chain and the film look"): grade `47d41359f6b415ce` -> FXAA `b728ad3b…` -> HUD (Draw2D) ->
GammaControl blit `4ec0a8a7…`; the grade input has no HDR luminance left (alpha 0); Fox's per-scene LUT
(`ColorCorrection_BlndLut_Tex_Tex_ps`, two 16³ LUTs blended) carries a strong S-curve plus colour moves; `inBloom` is
read through an sRGB view.

### Decision

1. **Model** (`tools/film_model.py`, reference): scene light -> negative layer exposure (small spectral overlap) ->
   5247-style negative curves (RECONSTRUCTED from the documented traits; toe -3.5 stops, shoulder +5, gamma
   0.60/0.62/0.66) + inter-image saturation + flash -> printing density -> printer lights timed so grey lands on
   Kodak's LAD and projects visually neutral -> **measured** 2383 curves (digitized, `tools/data/film/`) -> dye
   amounts x **measured** 2383 dye spectra x xenon lamp x CIE 1931 -> D65 display. Display white = the brightest the
   negative + print can project; 0.4 % projection flare.
2. **Fox's grade is kept as a colour grade, not a tone curve:** delta = FoxLUT(v) - grey_curve(v), divided by the grey
   curve's slope, added to the pre-LUT value. The film supplies the contrast. (`fox_contrast` blends back to Fox's LUT.)
3. **Game -> scene light:** brightest channel through the inverse of the game curve, others scaled with it; toward
   white the inverse hands over to the film's own inverse (8-bit near-white cannot say how bright the scene was; the
   sky is drawn after the curve). This removed a hard sky contour seen in the first preview.
4. **Lab timing** (on by default): the print exposure is chosen per frame so the frame's log-average brightness lands
   where the game's curve put it (night stays night). In game: one tiny reduction pass + a smoothed value.
5. **In game** (each step its own toggle, off by default, one at a time):
   - F1 colour: compute pass bakes a **65³** LUT (stored sRGB-encoded: 0.3 mean / 2.8 p99 levels vs the direct model on
     natural colours) whenever Fox's LUT strip or a setting changes; our grade copy samples it after the bloom.
   - F2 halation: scene-light blur at quarter res, red-weighted (1 / 0.35 / 0.05), 1.5 %, ~18 px at 1080p
     (5247 has a rem-jet backing: weak).
   - F3 grain: **after AA, before the HUD** (FXAA / SMAA / DLAA would smear it): negative density noise (RMS 0.0045 at
     48 µm, scaled to the pixel), carried by the film's own slope at that brightness, optional 24 fps cadence.
   - F4: damage burnt-film overlay recon (needs a capture while hurt); gate weave / flicker only if asked.
6. Menu: Image page, "Film print" group: on/off, timing, exposure, printer points (R/G/B, 0.025 log E each), flash,
   interlayer, print contrast, Fox grade kept, halation, grain.

### Consequences

The print side is measured, the negative is a documented reconstruction (HYPOTHESIS until a 5247 sheet is found).
Film contrast is much higher than the game's in the shadows (2 stops under grey -> ~1 % display, the same as the
standard 2383 -> Rec.709 conversion): the MGS4 "Munich filter" lesson (crushed detail) is handled by flash, timing and
the print-contrast control, judged in game. Rollback: the film switch; all steps are separate toggles.

### Amendment 2026-10-14 — F1 built and deployed (human: "keep it, add it to the menu with an explanation")

Look approved from the offline sheet. F1 = colour, contrast and print timing in game, **UNVERIFIED in game**:
- `src/plugin/mgsvcs_film_model.h`: C++ port of the model (LUT + tables); `tests/emu/run_film_emu.bat`: equals
  `tools/film_model.py` within 0.002 / 255 (65³ LUT), inverse table exact.
- `src/plugin/mgsvcs_film.h`: worker-thread bake on any setting / tone-curve change, upload at the next grade bind,
  `film_bind` swaps in the `MGSVCS_FILM` variant of our grade copy (t20 LUT, t21 tables, t22 timing, b12), restores at
  the next PSSetShader and runs `film_meter_cs.hlsl` there (one 16x16 group, 64x48 samples, eased 0.04 / frame).
- `tests/run_film_gpu_test.bat`: the real shaders on a GPU over the four dumped grade inputs vs the Python reference:
  mean 0.26-0.29 / 255, max 3; the GPU meter's timing +0.18 / +0.07 / +1.26 / +1.77 stops vs the preview's
  +0.13 / +0.11 / +1.25 / +1.75.
- Menu Image page: **Film print** (OFF / 80s MOVIE, with the explanation of the stock and why), **Print timing**
  (FIXED / AUTO), Advanced: strength, exposure, shadow flashing, saturation, print contrast, printer lights R/G/B,
  game contrast kept. `[film]` in mgsvcs.ini; menu keys kept by deploy. Off by default; "Original game look" turns it off.
- The Enhanced preset leaves it alone (a style, not an upgrade). Halation and grain stay offline until F2 / F3.

### Amendment 2026-10-14 (2) — F2 halation + F3 grain in game, old colour grade archived (human: "looks great")

Human: halation and grain as their own on/off options; remove the old colour grade that changed saturation.
- **Halation** (Image > Halation, ON by default once Film print is on): `film_hal_cs.hlsl` at the grade bind turns the
  grade's input (remembered at the previous restore; the same texture every frame) into scene light at quarter
  resolution and blurs it (sigma = 18 / 2 px at 1080p); the film path adds 0.015 x (1, 0.35, 0.05) of it before the print.
- **Grain** (Image > Film grain): after AA and before the HUD = at the first `Draw2D_*` / `GammaControl` shader bound after
  a film grade on that context (works with FXAA, SMAA and DLAA, and in scenes without a HUD); the grade's target is
  copied and redrawn by `film_grain_ps.hlsl`: per-layer Gaussian density noise (RMS 0.0045 at 48 µm, scaled to the pixel
  width), 60 % shared between layers, clumped over ~0.5 px, carried by the film's slope (table row 2), 24 patterns a
  second. Sliders: Halation strength, Grain amount.
- Offline GPU test (`tests/run_film_gpu_test.bat`, the game's shaders on the four dumps): halation adds R > G > B
  (mean 0.5-1.4 / 255, up to 90 at the campfire); grain std in mid-tones 1.03-1.07x the model's expectation.
- **Grade v1 archived**: `g_gradeLive = 0` at start, the "Colour grade" row is gone from the end-user menu, `[grade]`
  contrast / saturation defaults 1.0 (developer tools / F10 keep it).

### Amendment 2026-10-14 (3) — meter / halation read the film's own output (bug, fixed)

Human: in game the print looks stronger than the offline sheet. Cause (VERIFIED, FINDINGS "Post chain"): Fox copies the graded image over the grade's input right after the grade draw, and the meter and halation read that slot at the next PSSetShader, i.e. the film's own output, a feedback loop the offline GPU test (which feeds the real input) could not see. Both now run at the grade bind, where the slot holds this frame's input (no frame of lag either). Also: the halation textures failed to create in game (unknown HRESULT); the error is now logged and R32_FLOAT is tried after R16_FLOAT.

### Amendment 2026-10-14 (4) — SUBTLE look is the default (human: "a bit too strong", then "yes")

Offline, the full print changes mean saturation by -36 % (clear day) to +109 % (campfire night) and lifts nights by up to 1.7 stops of print timing. Film print row is now OFF / SUBTLE / STRONG (`film_look_set`): SUBTLE = inter-image 0.12, print contrast 0.85, flash 0.15, timing strength 0.6 (default, [film] in mgsvcs.ini); STRONG = the first shipped values (0.22, 1.0, 0.08, 1.0). Moving a slider shows CUSTOM. The physical reference (film_defaults / tools/film_model.py) is unchanged.

### Amendment 2026-10-15 (5) — Filters: 80s MOVIE and E3 2013, each with an Intensity

Human: separate filters (the 80s one and the E3 2013 demo look), an Intensity option below, indented, hidden when off. Image > FILTERS: **Filter** OFF / 80s MOVIE / E3 2013 (key film_print) and **Intensity** LOW / MEDIUM / HIGH (filter_intensity, listed only while a filter is on); Print timing, Halation and Film grain are listed only with 80s MOVIE. Menu rows gained `shown` + `indent`. 80s MOVIE: LOW = SUBTLE at strength 0.5, MEDIUM = SUBTLE, HIGH = STRONG (intensity also saves the film sliders it moves). E3 2013 (grade copy, `g_film2.y = 1`, `e3_grade`): the game's per-area contrast without its tint, white balance (0.95, 1, 1.06), saturation 1.04, sky "polarizer" (pale bright blue: saturation x2.0, brightness -55 %), S-curve 0.25; strength 0.4 / 0.7 / 1.0. Fitted to the E3 2013 demo frame against a capture of the same spot (FINDINGS); a lower-dE fit that tinted everything teal was rejected by eye. GPU = reference within 1 level. Same day (human: "shadows way too warm"): warm colours (red over blue: the release's yellow sun and bounce) lose 60 % chroma, except near-pure orange (fire, lamps: smoothstep 0.85-0.97 of (r-b)/r) - ground dE vs the demo 12.4 -> 8.2. Then (human: "the floor"): deep shade darker and neutral (x0.3 brightness, red +0.2, blue -0.28 at full weight) below 0.116..0.696 x the frame's average scene light (the film meter now also runs for E3 and passes its average, state z), so nights keep their shadows; floor-shadow dE 13.9 -> 5.6. 2026-10-16 (human: in Africa faces and the jungle went bluish): the warm taming acts only on the hue band 20-65 deg (HSV of linear RGB; sand, dry grass, yellow sunlight ~27-36), so skin (~17), fire and foliage (70+) keep their colour. Film grain: OFF / FINE / FILM (FINE = TLOU2-like: brightness only, pixel-fine, every frame, 0.35 strength). Photo mode: filters VANILLA / B&W / 80s MOVIE / E3 2013 / CODEC + Intensity, starting on the game's filter and restoring it on leaving.

---

## ADR-0046 — Hitmarker: game hit messages via a Lua listener injected at runtime (lua_load call sites)

Date: 2026-10-13. Status: accepted; **VERIFIED in game 2026-10-14** (bridge: 24 messages logged; overlay: human "Works great!"). **Closed 2026-10-22** (human: tested, works well, done).
(Number picked as the next free one on 2026-10-13; parallel sessions also add ADRs, so renumber if it collides.)

**Context.** The human wants a modern crosshair hitmarker (no sound). Recon (`analysis/hitmarker_recon.md`): the
game's Lua receives `GameObject` `Damage` / `HeadShot` / `Dead` / `Unconscious` / `Neutralize` messages with attacker
ids, and every library in `Tpp._requireList` that has an `OnMessage` receives every message
(`TppMain.SetMessageFunction`). Lua C API addresses for 1.0.15.4 are verified (`analysis/frames/lua_api_addresses_1_0_15_4.md`).
`luaL_openlibs` is never called by the game, so the usual "register at start-up" entry point is unavailable. IHHook
already hooks the prologues of `lua_load`, `luaL_loadbuffer`, `lua_pcall`, `lua_cpcall`, `lua_error`, `lua_atpanic`,
`lua_newstate`, `lua_newthread`, `luaL_openlibs` (IHHook `Hooks_Lua.cpp` CreateHooks).
A second hook on a function IHHook already hooks is what crashed on `Present` (ADR-0007/0008).

**Decision.** `src/plugin/mgsvcs_hitlua.h`, `[hitmarker] lua_log`:
1. Re-point the five `call/jmp rel32 lua_load` instructions in the exe (Fox's script loader tail jump exe+bf30e4 and
   four inside the Lua library) at a near stub -> `hl_load`. Prologues are untouched, so IHHook's hook still runs.
2. After each load, under `lua_pcall`: once per Lua state, register `MgsvCsHitLog` and run a small Lua module; then
   `MgsvCsHitEnsure()` appends `"MgsvCsHit"` to `Tpp._requireList` if it is missing (rebuilt lists get it back).
3. `MgsvCsHit.OnMessage` filters the hit messages; all of its work is `pcall`-protected, so it can never break the
   game's message loop. It does nothing in FOB (`TppMission.IsFOBMission`).
No game file changes, no SnakeBite.

**Alternatives.** SnakeBite edit of `Tpp.lua` (`requires`): touches game data, conflicts with Infinite Heaven, and
still needs the native bridge. Hooking `lua_load` / `lua_pcall` prologues: same functions as IHHook. Hooking the
engine's damage code: unknown, hard.

**Verification.** Offline: `tests\emu\run_hitlua_emu.bat <lua-5.1.5\src>` runs the real bridge code on stock Lua
5.1.5 against an imitation of TppMain's plumbing: 24/24 checks pass (2026-10-13). In game: pending (log lines in
`mgsvcs_core.log`).

**In-game run 1 (2026-10-13/14, six launches):** `Lua functions not where expected ... nothing patched`. The
safety check worked: `luaL_loadbuffer` starts with IHHook's jump at runtime (missed in the first hook list). Fix: a
prologue that is a jump (`E9` / `FF 25`) is accepted and logged as "hooked by another mod" (we only call these
functions); a real mismatch now names the function and its bytes.

**In-game run 2 (2026-10-14):** works. 5/5 sites, listener added, 24 hit messages logged, game normal (FINDINGS
"Hit messages ... in game").

**Overlay step (2026-10-14, human: "rather see the marker on screen first"; VERIFIED in game, human: "Works great!"):**
`src/plugin/mgsvcs_hitmarker.h` draws `hitmarker_ps.hlsl` (the approved `hitmarker.hlsli`) right after Fox's final blit
(HUD already in the image), under the menu, scissored to the box around the screen centre, only while a marker is live.
`hm_classify` (mgsvcs_hitlua.h) uses the in-game argument positions: Damage / HeadShot attacker = arg 2, Dead /
Unconscious attacker = arg 1, target must not be the player; messages < 8 ms apart are one shot (Damage + Dead +
HeadShot = one red kill with the gold headshot ring; Damage + Unconscious = blue). INI: `[hitmarker] enable, size,
opacity, lua_log`. Offline: bridge emulator 29/29 (adds the in-game bursts). The tranquilizer case is not yet seen in
data. Needs `[menu] enable = 1` (the blit is only recognised then).

**Menu (2026-10-14, human: "add them to menu under a gameplay section"; UNVERIFIED in game):** end-user menu
(`mgsvcs_ui.h`) page GAMEPLAY, section HITMARKER: on/off row (`[ui] hitmarker`), Advanced: size 0.5-2, opacity
0.2-1 (`[ui] hitmarker_size / hitmarker_opacity`), kept across deploys (deploy.py MENU_SAVED_KEYS). Switching it on
when the bridge was not installed at start-up says "Restart the game"; [ui] is applied before the bridge starts, so a
saved ON starts it on the next launch. `lua_log` now 0 by default.

**Risk / rollback.** A boot-time crash during script loading if an assumption is wrong. Rollback: `lua_log = 0`
(nothing patched). Every function's first bytes and every call site's target are checked before patching; any
mismatch = that part is skipped and logged.

---

## ADR-0044 — One lighting system: one owner per light term, an end-user menu, older layers archived (not removed)

Date: 2026-10-13. Status: accepted (human 2026-10-13: "I don't want a raytraced + classic mode. I want to improve the lighting
system"; on the retired layers: "Hide/archive, do not remove since we can use that info. Start step A").

**Context.** By 2026-10-13 the light in a pixel could come from up to four of our layers per term (sky light: Fox x GTAO, the
voxel AO, the voxel band, the ray sky light with takeover; bounce: SSGI, voxel RTGI, the light cache, ray bounce), each built to
stay close to Fox so it never broke the picture, all in one ~230-control menu. Human test the same day: the ray-traced sun
shadows and the voxel ambient tracing made the image worse.

**Decision.**
1. Five light terms, one owner each: sun (our sun pass: soft shadows, contact shadows, materials, sunlight colour from the
   atmosphere), sky light (Fox's ambient x GTAO for now), bounce (screen-space GI; the voxel RTGI follows its switch), lamps
   (Fox's + our lamp shadows), air (the atmosphere state: sky, fog, clouds). Reflections stay as they are (Fox + voxel
   reflections, which the water also uses).
2. Ray tracing is not a mode. It is evaluated per term against the current owner (offline reference + in-game A/B), sky light
   first (step B), then bounce, then lamp shadows; a winner becomes that term's top quality level with a fallback for GPUs
   without DXR, a loser is archived. Until then it lives only in the developer tools.
3. Archived = off by default, still built, still in the developer tools (never deleted; the whole tree before this change is
   tagged `archive/2026-10-13-before-menu-rework`): the voxel ambient tracing and the voxel band on it (`[voxel_gi] rt_ao = 0`),
   the ray tracing test, the light cache, voxel path tracing, the ambient takeovers, the Unified / Legacy switch. The old
   light shafts stay as the cheap "Sunbeams" level of Fog and sunbeams until the volumetric fog is validated.
4. The menu a player sees is new (`src/plugin/mgsvcs_ui.h`): pages Light, Atmosphere, Water, Image, System in the game's
   pause-menu style (photo panel colours, chromatic title, the game's font), one line of help and a cost per option, a
   GAME / ENHANCED preset per page, an Advanced fold for strengths, Reset per page. Every row reads and writes the same live
   switches as the old menu, which becomes the developer tools (opened from the menu when `[ui] developer_tools = 1`).
   Choices are saved to `[ui]` as they are made and applied after the INI is read; tools/deploy.py keeps them.
5. Two couplings fixed so a switch means what it says: the screen-space GI is capped to the contact band only while the voxel
   band actually runs (`lm_gi_radius`), and Bounce light off also zeroes the voxel RTGI bounce (its gather keeps running for
   the voxel reflections).

**Consequences.** The visible default changes in one way: no voxel ambient tracing (the human's own finding), so the shade
is Fox's ambient x GTAO + SSGI + voxel RTGI bounce, with the GI at its full radius. The ray-traced sky light needs the voxel
band, so it stops too until step B decouples the ray triangle collection from the voxelizer. Water rows beyond the master
switch and the water's own preset are for the water work to add (same table). Verified offline: build with /WX, and
`tests\emu\run_ui_emu.bat` renders every page with the game's font (`captures/results/ui_*.png`). In game: UNVERIFIED.

**Amendment 2026-10-13, step B1 (human: "ok, start B1"): ray-traced GI without the voxels.** Step B tests one physical chain
(sun / moon -> air -> clouds -> fog -> direct sun + GI, GI = sky light + bounce from the same rays). B1, built:
- The ray result no longer needs the voxel band: with the band off, `rt_resolve` runs stand-alone (`rt_resolve_cs.hlsl`
  g_rtP2.x): pixels without a matching ray result are neutral and a hole-filling variant of the band's blur
  (`voxel_nf_blur_cs.hlsl` FILL_HOLES, weights x fade) fills them from valid neighbours; the band's apply pass puts
  Fox's ambient x the ray ratio on the light buffer (mix 0). Bounce of rays that land off screen is estimated from the
  on-screen hits of the same pixel (x (1 - vis) / seen-hit share, at most 4; HYPOTHESIS, checked in B3).
- The ray triangles no longer need the voxel world: when it is off or its buffers are missing, `rt_only_draw` streams each
  G-buffer draw on its own (only the voxel code's vertex-shader sorting, `[voxel_gi] enable = 1`, is still used).
- While the ray GI runs: the screen-space GI keeps only the contact band, GTAO keeps its contact share, the voxel RTGI bounce
  is zeroed (its gather still feeds the voxel reflections).
- The atmosphere's sky model is computed in the ambient pass even with every voxel and ray layer off (before, it silently
  stopped with them, and the sky dome, clouds, fog and sunlight colour with it).
- Menu: Light > Global illumination OFF / SCREEN-SPACE / RAY TRACED (key `bounce_light`, 2 = rays). RAY TRACED turns on the
  ray test, ray light, ray bounce and the persistent ray world; it is offered only with the developer tools on, and the page
  preset never picks it, until the B4 verdict.
Sky colour and brightness: unchanged in B1 (Fox's sky map, or the matched model sky with its own switch); clouds into the sky
light and the sun's real strength are B2 / B3. Built with /WX, shaders checked with fxc, deployed; in game: UNVERIFIED.

B1 human test 2026-10-13 (screenshots: a tarp shelter): darker under roofs as intended, but (1) the effect vanished while the
camera turned or the player ran and came back when still, (2) tilting the camera up turned the tarp's underside nearly black
("like it's screen-spaced"). Causes: (1) the 2-frame-old ray result was searched at the same screen position, so any camera
motion broke the match; (2) the bounce of rays that land off screen was only estimated from on-screen hits, and looking up
took the sunlit ground off screen. Fixes (built, not yet deployed): (1) the resolve reprojects each point with the ray frame's
camera (the positions' extra row) before the 3x3 match; pixels still without a result (moving characters) take a wider,
depth-agnostic average of their surroundings in the FILL_HOLES blur; (2) a world-space light memory in the ray pass
(`rt_vis_cs.hlsl` u2, 16 MB, like NVIDIA's SHaRC): every visible pixel writes the light leaving it into a hashed cell
(0.25 m near, doubling with distance, per facing axis, blended), rays that land off screen read it (30 s lifetime), so bounce
no longer depends on what is on screen as long as the surface was seen recently.

Second test 2026-10-14: turning was fixed except at the screen edges (distracting in dark places), and parts of the image went
black and blinked. Log: the ray factor sometimes 0 over the whole screen. Causes: (a) feedback: the bounce read each surface's
light after our ambient change, so a darker shade made the next frame's bounce darker, down to black in dark places (the
light memory kept the darkened values); (b) the ratio on Fox's ambient darkened shelters twice (Fox's probe ambient is already
darker there); (c) newly visible screen-edge strips had no result and fell back to Fox's brighter ambient. Fixes (deployed
2026-10-14, untested): (a) Fox's ambient is captured right before and after our ambient pass (`rt_rad_cs.hlsl` AMB_CAP) and
the bounce radiance adds our change back (the rays bring the light as the game made it: no feedback); (b) stand-alone mode
always takes over (ambient = the rays' bounce + the sky they see, in Fox's units); (c) the FILL_HOLES blur searches rings
16..128 half-res pixels out for pixels still without a result. RAY TRACED also turns on the denoiser.

B3 first numbers (2026-10-14, plugin snapshots + `tools/snap_import.py`, reference = `tests/ref/ref_trace.cpp`): open field with
trees: Fox's shade 2.4x the reference at 10-40 m, ours 1.5x (0-10 m 1.05, 40 m+ 0.95-0.99); hangar interior: Fox 0.72 / 1.13,
ours 0.05 / 0.04 (near black; the reference lights it mostly by bounce through the door). Cause: the bounce capture was bound by
a "captured this frame" flag, but the game records its command lists on several threads, so the combine was often recorded
before that frame's ambient pass and the bounce fell back into the feedback. Fix: rt_radiance binds the latest capture (the GPU
runs the ambient pass's list first); the RT log line now counts captures and radiance passes with / without it. Snapshots
now record Fox then ours (no Legacy), and "all off" includes the newer layers (rays, weather light, fog, clouds, eye
adaptation, footprints). Caveat: snapshots carry no cut-out flags, so the reference treats leaves and grass as solid.

**B2 (2026-10-14): the volumetric clouds in the lighting, step 1.** `atmo_cloudshadow_cs.hlsl` (mine, reads the clouds' model
read-only via cloud_common.hlsli CloudShadowT; the clouds session's files unchanged) writes a 256 x 256 map, 20 km across around
the camera, of the transmittance toward the sun on the cloud-base plane, every frame at Fox's ambient upsample
(`mgsvcs_cloudlight.h`). The sun pass (`sun_light_ps` t16, b12 g_sunP3.w / g_sunP4) uses it in place of Fox's flat-cloud
shadow texture while the volumetric clouds draw, and the weather's guessed shadow fade / softening is then not applied. Next:
the same map for the fog's sunbeams, and the clouds in the sky light. Built, deployed, UNVERIFIED in game.

**Amendment 2026-10-14 (2): audit before new features (human: "A" before "C").** Review of the whole light + air system: the
parts exist but do not form the chain step B describes. Model sky matched to Fox's brightness at three directions (visible
change = shape only) and not read by the sky light (`g_atmoSkyLight` 0); clouds feed only the sun's shadow; the sky dome keeps
Fox's fog (t12) while the ground gets ours; nights (Fox probes ~1.9x the reference) untouched; no brightness anchor (14 Oct
log: RT GI vs Fox median 0.29-1.70); ~12 layers never judged in game. Options weighed: A connect + calibrate, B RT GI as owner,
C atmosphere drives everything, D structural clean-up. Decision: A first, then C (C's physical sky level needs A's anchor, and
C extends layers without a verdict). A1 guided test (`tests/human/a1_light_air_card.md`), A2 one anchor (Fox's sun, physical to
0.1 % per the reference gate -> model sky via the sun-to-sky balance -> rays) with one correction factor from the reference,
A3 model sky -> sky light, clouds -> sky light + fog, our fog over the sky dome, A4 a frozen "Lighting v1" preset (what passed);
the rest archived per the keep-old-work rule. B's screen-edge strip stays a small separate item.

**Amendment 2026-10-14 (3), A2 step 1: no AO stacked on the rays (human: "fix the AO stacking").** Measured first (11 plugin
snapshot pairs, `tools/ref_run.py --spp 64`, bench_report): outdoors the ray-traced shade alone is 0.98-1.04 of the reference
(84-97 % of pixels within +-25 %), but the shade as shown is 0.90-0.99, 10-40 m down to 0.81, because the combine still
multiplied the rays by the screen-space bitmask AO of a 1 m band (contact share 0.5), although the rays already see every
blocker from 2 cm + 0.2 % of the distance (`rt_vis_cs` tmin). Change: while the rays own the shade (`lm_rays_own`), the
screen-space GI / AO keep only `[lighting] ray_contact_radius` (default 0.1 m) as a hard world-space limit (negative radius
to `ssilvb_cs`, which skips farther samples; its 20-pixel march minimum alone reached metres far away), and the shade's AO is
that band only (AO source forced to the bitmask: GTAO's 2 m reach would stack the same way). 0 = the previous behaviour.
fxc /WX 0.6 s (was 0.35 s), plugin /WX, deployed; effect on the score UNVERIFIED (needs new snapshots: there is no offline
emulator of the screen-space GI pass).
VERIFIED 2026-10-16 (plugin snapshot 20261016_091541, Africa, rays on, 2560x1440): rays alone 1.00 (94.1 % within +-25 %), as shown 0.96 (94.2 %), 10-40 m 1.00 -> 0.95 (before the change 0.98-0.99 -> 0.90-0.93, share 94-97 % -> 75-81 %, 10-40 m down to 0.81); Fox 1.09 (81 %). A rays-off snapshot the same week (20261015_234419, screen-space GI only at strength 6 on Fox's ambient) scored 1.56x the reference (Fox 0.96): the screen-space GI strength is an A2 calibration item.

**Amendment 2026-10-16, interior calibration (human: "Keep today's look").** Enclosed spaces are physically very dark (the
reference puts a one-window hut at 1/16 of ours, 1/33-1/60 of Fox's; daylight factor ~1-2 %), while the human calls ours
realistic. Options weighed: keep today's interior level, physical light + eye adaptation, halfway. Decision: outdoors is
calibrated to the reference (A2); indoors keeps today's look, made a deliberate, tunable lift (driven by how enclosed a point
is, e.g. the rays' sky visibility) instead of the side effect it is now (the bounce reads Fox's probe-lit ambient back
through AMB_CAP). Eye adaptation stays for transitions only.

**Amendment 2026-10-16 (2), A2 step 2: screen-space GI strength 6 -> 1.5 (human: "fix the screen-space GI strength").** With the rays off, the screen-space GI adds its bounce on top of Fox's ambient; the Phase 5 strength 6 (chosen when the bounce first looked too weak) made the shade 1.56x the reference (16 % of pixels within +-25 %; Fox alone 0.96 / 79 %). Rebuilding the shade as shown at other strengths from the same snapshot (20261015_234419, Afghanistan, day; the bounce scales ~linearly with the strength): 0 -> 0.85 (73 %), 1.0 -> 0.97 (86 %), 1.5 -> 1.02 (86 %, lowest mean |log2| 0.213), 2 -> 1.08 (82 %), 6 -> 1.56 (16 %). New default `[gi] intensity = 1.5` (code, INI, menu help). Calibrated on one scene: held-out snapshots with the screen-space GI only are wanted (shade, Mother Base, night). The player's saved value is kept by deploy (menu-saved key), so an existing install changes only via Light > Advanced > Bounce strength.

**Amendment 2026-10-16 (3), A2 step 3: the interior lift made deliberate (human: "make the interior lift deliberate").** Measured first what today's look is (plugin snapshot 20261016_091541, rays on): our ray-traced shade / the reference, by the reference's sky visibility: 1.00 above 70 % sky, 1.11 at 50-70 %, 1.19 at 35-50 %, 1.48 at 20-35 %, 1.97 at 10-20 %, 2.74 at 5-10 %, 3.89 at 2-5 %, 8.5 below 2 % (the day hut, ~0.3 % sky: ~16). That is (0.6 / sky)^0.5 within a few per cent at every bin. Cause of today's lift: AMB_CAP hands the bounce Fox's ambient (its probe light indoors). New (`[lighting] interior_lift`, default 0 = as before, developer tools, A/B first): phase 1 of AMB_CAP hands the bounce the physical shade (Fox's ambient x the blurred ray ratio, lerp(1, R, fade)) and the apply pass (voxel_ao_apply_ps AMB_NF_MUL) multiplies the ratio by min((knee / T)^power, max), T = the rays' blurred sky visibility; knee 0.6, power 0.5, max 16 (`interior_lift_knee/power/max`). The lift is applied once on screen and removed again before the next frame's bounce, so it cannot feed on itself. Only with the rays on their own (no voxel band). fxc /WX all variants <= 0.25 s, plugin /WX; deployed 2026-10-16 13:53 (by another session's deploy); UNVERIFIED in game.

**Amendment 2026-10-16 (4), A3 step 1: the rain sky (human: "fix the rain sky").** A1 snapshot 155423 (rain, Sky PHYSICAL, clouds off): a clear-sky gradient, blue top and a yellow-green band. The model sky (Hillaire) has haze per weather but no cloud layer, and it is matched to Fox's CLEAR scattering. Fix: the sky copy hands the model back to Fox's own overcast sky by ov = max(Fox's flattening cPSObject[10].x, the weather's overcast) (`sky_dome_ps.hlsl`, weight x (1 - ov)); the weather's overcast per id (clear 0, cloudy 0.6, rain 1, sandstorm 0.7, fog 1, developer sliders) travels in g_skyP.w, which carries the cloud brightness only while our volumetric clouds draw (z = 1), and with them ov = 0 (they are the overcast). `[lighting] sky_overcast` (default 1; 0 = as before). Blend 0 stays Fox-exact (the change sits in the model branch). fxc /WX 0.73 s, plugin /WX; not deployed (the hair session has undeployed changes); UNVERIFIED in game. The physical alternative (a CIE overcast sky lit through the cloud layer) waits for the cloud look (A3).

**Amendment 2026-10-17, plan C made concrete: one world state, shared products, no per-effect weather tables (human: "Record the proposed ADR-0044 amendment").** Research and design in `analysis/world_state_research.md` (Part 1 Fox's data, Part 2 our pieces, Part 3 outside research, Part 4 design; every claim tagged with its source). Context: Fox already has a full weather manager (`TppWeather.lua`: per-region odds, durations, a 20 s blend; ids 0-5 incl. POURING = 5 in `TppDefine.lua`; mission priorities and fog arguments; its own cloudy-sky coefficients, fog entities, thunder and wind systems named in the exe), while our layers read its decision through six tables in three files or not at all. Twenty broken links were found; the worst: our combine copy is not used in rain (Fox swaps to `DR_TonemapRainFilter_ps` d7138b85, we hook only b94d5406, `mgsvcs_core.cpp:2484`); the clouds reach only the near sun pass (no fog, rays, water, nor Fox's distant-sun pass ed19abbe); the sky light and the ray sky light read Fox's sky map, not our sky or clouds (`g_atmoSkyLight` 0, which also gates the water's sun colour); the water has its own rain detection, a fixed cloud cover 0.3 and its own wind; the sky dome keeps Fox's fog column, Fox's tone curve and no eye adaptation; weather id 5 is rejected by our reader (`mgsvcs_atmo.h:43`).
Decision:
1. Fox stays the only source of *what* the weather and time are. `AtmoState` grows into one **world state** (CPU, 20 Hz read + per-frame smoothing, one GPU buffer with one documented layout): sun / moon, one weather table (cloud and aerosol separated, id 5 included), wind, precipitation, wetness / puddle integrators, region, the brightness anchor `k_anchor` (Fox's sun, physical to 0.1 %), the art knobs.
2. No consumer keeps a weather table; diffuseness, overcast and the sky hand-back are computed from cloud + aerosol optical depth.
3. Shared products in a fixed order at hooks we already own: atmosphere LUTs -> anchor -> cloud field -> cloud Beer shadow map -> one sky radiance product (panorama + SH, with clouds) -> air / aerial perspective (per frame, no history) -> cloud image -> one exposure.
4. Consumers read only the state and the products: near and distant sun, sky light (our copy of Fox's sky-light pass and the ray resolve), bounce, lamps, sky dome (our aerial perspective, the scene's tone curve and adaptation), fog in both combines (normal and rain), sea / rivers / reflection chain, wet surfaces, film timing.
5. One `look` knob per term blends a GAME anchor (Fox's brightness, fog and art tints) with a PHYSICAL anchor (model x `k_anchor`). **GAME is the default of Lighting v1** (human 2026-10-17); "all effects off" stays the original game.
6. Ray tracing stays a per-term owner candidate (point 2) reading the same products (sky radiance as the miss value, cloud + fog transmittance on shadow rays). Ray sun shadows stay archived; a retry is limited to the far field beyond the cascades, with exact leaf cut-outs and static casters (report Part 3.7).
7. Stages, each default off or behind a preset, with a GAME fallback and an A/B: S0 world state v0 (no visible change) and S1 the anchor, inside A2; then S2 rain combine (Fox-exact copy first, then our layers in it), S3 sky product -> sky light, S4 clouds look, S5 clouds -> sun everywhere, S6 clouds -> sky light, S7 one air / one curve, inside A3; S8 = A4 "Lighting v1"; then C1-C6 (look knob + one exposure owner, water on the state, wet world, transitions, night, lightning).
Human answers 2026-10-17 (multiple choice): default look GAME-anchored; no frame-time cap yet, every layer measured ("visuals first"); **Africa rain + overcast first**; the rain combine (S2) right after the anchor. Consequences: S2 is tested in MAFR rain first, and the captures to ask for first are a still snapshot pair in MAFR rain and an overcast MAFR noon; the water session's weather code is replaced by the state in C1-C2 (coordinated, its files stay its own until then); costs are measured with the profiler before Lighting v1 freezes, without optimisation work. Recon items R1-R9 of the report (id 5 in play, missing sandstorm / fog / heavy-rain frames, rain combine and distant-sun disassembly, wind / thunder objects, sky-before-sea order, the durations clock, Fox's fog rows per weather) come before the stages that rely on them; R3 + R4 started 2026-10-17 in their own session. Verification: reference gates and shade bands as today, plus the report's new scores (one sky, cloud shadows match clouds, sun-to-sky balance, seams, rain parity, exposure) on its scene matrix. Nothing built yet; in game: UNVERIFIED.

**Amendment 2026-10-17 (2), recon R3 + R4 answered: build paths for S2 and S5 (human: "No, you decided on whats best"; the agent chose).** Evidence: `analysis/rain_combine_distant_sun_recon.md`, FINDINGS Lighting > "Rain combine and distant sun in full". What changes the plan: the rain combine is our normal combine plus one rain-sheen term (added before the fog); wetness also has a G-buffer pass of its own (EID 11356); the rain "depth capture" is a shelter map of blocker quads, not scene depth; Fox's near / far sun split is a stencil partition along a cascade box (74-112 m), with no blend band; in rain the sun pair is the non-ES one (`88bb7688` near, `5be2263f` far).
Decision:
1. **S2 = our copy of `d7138b85de8a18b7`** (and `ecc2ed5838132f1a`, `_NoIR`): `src/shaders/replacements/d7138b85de8a18b7-ps_replace.hlsl`, built from our `b94d5406` copy plus Fox's rain term with Fox's slots (t0-t4, b4 as 8 rows), samplers and quirks (half-pixel offset in screen units, cube bias -2). Our layers keep the normal copy's order, with `+ rain` before the shaft / our-fog block (Fox fogs the sheen). The plugin binds every extra slot explicitly (NULL when off), never relying on what Fox left bound (t14, t15, b5 are). Create-time capture, bind-time swap and the draw-time handlers that test `g_toneOrigPs` cover both rain hashes; the water module's rain detector (`mgsvcs_water.h:3454`) keeps firing.
2. **Gate before any deploy:** `tools/rdc_replace_test.py` on `rain_africa.rdc` EID 19400 with every extra off matches Fox to rounding; then the extras one at a time; fxc compile timed before deploy.
3. Fox's wetness pass and shelter map stay Fox's (not copied); the wet-world stage (C3) starts from them.
4. **S5 = our copy of the distant passes** `ed19abbea3709f3e` (ES) and `5be2263f291b5ed3` (rain, non-ES), as a `MGSVCS_SUN_DISTANT` variant of `sun_light_ps.hlsl` (no cascade lookup, no range fade, shadow = 1; the near copy's switches for the cloud map, air colour, BRDF option and ray shadows, each off by default), drawn under Fox's stencil split unchanged. Post-multiplying the light buffers is rejected (they already hold ambient and lamps). Gate: `tests/emu/sun_emu.cpp` against Fox's DXBC with extras off (night 13219, day 19303), then the seam score M5 in game.
5. The rivers' bed and shore height keep the terrain heightmap (ADR-0037); the shelter map is not a height source.
Open, not blocking S2: which rain constants follow rain strength (a second rain frame or the S0 log), when Fox picks `_NoIR`, which matrix builds the cascade box. Nothing built; in game: UNVERIFIED.

**Amendment 2026-10-19 (4), the fog belongs to the game (human: "It doesn't work very well. Let's use vanilla fog instead";
then "make the game's fog plus our sunbeams the default (ENHANCED preset too), and move our volumetric fog to the developer
tools' archive, off by default").** Evidence (`analysis/lighting_v1_progress.md`, "Our fog vs the game's"): the game's fog is
a volume (128 log-depth slices, its weather's, places' and missions' fogs, its sky and far backdrop mountains take the same
fog); measured on two captures ours was 10-20x thinner at 0.3-4 km; with the game's thickness our own light made a white veil
(screenshots 20261019153253 / 153345); the version with the game's light and ours as structure did not satisfy the human
either. Decision: (1) the term "fog / haze" is owned by the game; the player menu's "Fog and sunbeams" is OFF / SUNBEAMS (the
game's fog + our light shafts, ADR-0034), ENHANCED picks SUNBEAMS, a saved VOLUMETRIC loads as SUNBEAMS; (2) ADR-0030 stage 4
(`atmo_fog_cs`, with S7's sky haze, `fog_game_thickness`, `fog_game_light`) is archived: developer tools > ARCHIVED > "Our
volumetric fog", off by default, nothing deleted; (3) S7 keeps only "one curve" in NOW TESTING. Consequence: our clouds' shadows
no longer reach the air, and the sky keeps the game's fog over it (with the S6 clear-weather hold).

**Amendment 2026-10-17 (3), S0 built: world state v0 (human: "continue").** No visible change except one fix. (1) **One weather table** `g_atmoWx[6]` (`mgsvcs_lightmodel.h`): diffuseness, haze, overcast, ground fog + height and the clouds' five values per Fox weather id, replacing six tables in three files (`g_atmoDiffuseOf`, `g_atmoHazeOf`, `g_atmoOvercastOf`, `g_atmoFogGround`, `g_atmoFogHeight`, `g_cloudsWx`); rows 0-4 keep their values exactly; every consumer blends through `atmo_wx_mix` (the same lerp as before); the developer sliders point at the table and gained a "pouring" row. (2) **Id 5 (`POURING`, `TppDefine.lua`) accepted** (`atmo_update` took only 0-4, so a downpour read as "weather unknown" = clear); its row is a heavier rain (HYPOTHESIS until the log shows the game using it). (3) **Log only:** `atmo_sky_cs.hlsl` pass 0 copies Fox's raw light colour + exposure (state [17]) and the scene's fog rows 24-27 (state [18..21]) into spare rows of the state buffer; the menu readback (now all 24 rows) brings them to the CPU; one line "world (change / blending / minute)" with ids, blend, time, our d / haze, Fox's light elevation, raw strength, exposure and fog rows, on every weather change, every 2 s while a change blends and once a minute (recon R1 / R7 / R9 and the S1 anchor's data); `_snprintf_s(_TRUNCATE)`. Day / night still from the time of day: whether Fox's light constant tells sun from moon is read from this log first. Checks: fxc /WX all 5 passes 0.08-0.44 s, passes 1-4 byte-identical to before, pass 0 changed; plugin compile /W3 /WX clean (scratch build, `dist\` untouched). Deployed 2026-10-17 11:53 (human: "Build and deploy S0", the build also carries the motorcycle session's uncommitted changes); in game: UNVERIFIED.

**Amendment 2026-10-23, one light path for the clouds: the sky's physical level, their own sun, the moon (REVERTED
2026-10-25, see the end; proposed, then BUILT the same day, NOW TESTING off by default: see "Built" at its end; human: "write the ADR amendment for one cloud light path (real sun with no floor, moon as a second light, one
brightness scale), then show me before building").** From the clouds code review of the same day; every fact below was read in
the code or in the game's log (`mgsvcs_core.log`), tags as marked.

Why:
- The clouds' light reaches the screen through a stack of factors: the march's light per unit sun above the air (model units)
  x `kk x sunI` (the sky copy's per-frame match of the model to Fox's sky in three directions, x Fox's sky intensity and
  exposure) x brightness x Fox's day factor (0 at 18:14:13, 1 a quarter hour inside the day; `mgsvcs_clouds.h:911`) x `sunUp`
  (Fox's sky sun from +2.9 deg to -2.9 deg; `sky_dome_ps.hlsl:287`) x `CloudGameLift` (up to x16 in overcast and at night;
  `sky_dome_ps.hlsl:148`), + 0.5 x Fox's night glow. The human's install shows the result: player-menu clouds off,
  `cloud_brightness = 0.49`, `cloud_amount = 2.0` (VERIFIED, INI 2026-10-23).
- The clouds' sun is [25]: with `true_sun` the visible sun held at 4 deg or more while Fox's light is the sun
  (`atmo_sky_cs.hlsl:168-183`). Log: 6.08 h visible sun -4.0 deg, 6.20 h -2.5 deg with the model lit at 4.0 deg (VERIFIED). So
  the clouds are lit by a 4 deg sun, then faded out by the day factor and `sunUp`: no glow after the ground's sunset can happen,
  although the march already darkens each sample in the earth's shadow (`cloud_common.hlsli:440`).
- At night [25] = [26] = the moon (log: visible 28.5 / 42.2 / 51.6 deg at 20.3 / 21.5 / 22.5 h, Fox's light the same;
  VERIFIED): the march already lights the clouds by the moon, and the composite multiplies that by the day factor 0. Fox's
  moonlight is steady: raw 7.26 (5.28 / 7.50 / 10.67, bluish) at 20.9 h and 21.8 h against 2.26e4 at clear noon (3.2e-4 of the
  sun), exposure 0.0106-0.0121 against 8.4e-5: the moonlit land is ~1/21 of the noon land on screen (VERIFIED, log).
- One scale already exists: state [28] = the physical sky level (S1: the held anchor x this frame's exposure x the held
  calibration to Fox's sky; at night the live moon in the anchor's place; `atmo_sky_cs.hlsl:445-471`), used by the S3 sky light,
  the S6 shade and the clouds' haze. Log: anchor 25 000-26 800 and calibration x9.2-x9.8 across sessions; M3 at clear 9.6 h:
  physical sky 28.2-28.5 % against Fox-matched 28.2-28.3 % (1.00-1.01x) (VERIFIED).
- The archived physical cloud level (S4a, `cloud_sun_level`) is pi x anchor x exposure, without the calibration: pi / ~9.5 =
  about a third of the sky's level, the "too dark" of 2026-10-19 (LIKELY: the ratio fits; not re-tested).

Decision: the clouds are lit in the model's units by one key light and turned into screen units by [28] alone. One switch,
`[clouds] light_path` (developer tools > NOW TESTING, default 0; 0 = today's path exactly, nothing removed).
1. **One scale.** The sky copy takes the cloud light as cloud x brightness x [28].x, day and night (new `g_skyP.z = 3`, the
   state bound at t7), in place of `kk x sunI x day factor x sunUp`. No day factor, no `sunUp`: the earth's shadow and the air
   (the transmittance LUT in the march) dim the light. Brightness keeps its meaning (x the level), so 1.0 = the sky's own
   physical level; the human's 0.49 is re-tuned from 1.0 on the new path. Until the anchor and the calibration are held
   ([22].w, [24].w) the copy keeps today's path, as S4a did.
2. **Their own sun, no floor.** The clouds take [26] (the visible sky's sun) in place of [25], and [25] when [26] is missing
   (title, ACC). Their sky light comes from a second sky view LUT lit by that sun (`atmo_sky_cs` pass 3 run again into its own
   192 x 108 target; it differs from the land's only while [26] is under the floor, so it can be skipped otherwise). Pass 0's
   rows [0], [1] (the march's own sky light) use it; rows [2]-[4] (read by the S6 shade and the fog) keep the land's sun and LUT,
   so nothing outside the cloud image changes. Cloud shadows keep Fox's light (row 0), as the land's own shadows do.
3. **The hand-over at Fox's switch (18:14:13 / 06:04:33).** The sun is then ~-3.5 to -4 deg (log above; `atmo_sky_cs.hlsl:163`).
   The earth's shadow covers every layer we draw by then (dip angle sqrt(2h / R): 1.3 deg at a 1.6 km base, 1.6 deg at 2.6 km,
   3.05 deg at the 9 km top), so the direct sun is already 0 there by itself and is never faded. Only the twilight sky light
   of (2) fades with Fox's day factor (15 min), because from the switch the sky behind the clouds is Fox's night sky
   (`sky_night_game`); then [26] and [28] carry the moon.
4. **The moon is the key light at night.** No second light march: by Fox's day the sun lights the clouds, by its night the moon
   (3.2e-4 of the sun), and they swap at the switch, where (3) leaves nothing directly lit. The march's earth-shadow test sets
   the moon too. Fox's night glow stays as today (0.5 x night x the clouds' opacity). Step 0 is log only: on clear nights, the
   ratio of Fox's night sky (`FoxOwnSky` at the zenith, its glow removed) to our moonlit sky at [28]; only if it is far from 1
   (the day calibration need not hold at night) a held night calibration, measured like [24].
5. **One GAME factor, once.** `cloud_game_level` (the lift to the game's own sky in its overcast and at night) stays the GAME
   look of the clouds' light (plan C point 5; GAME is the default, human 2026-10-17), applied after (1); it is then the only
   match left on the path. HYPOTHESIS: by day its lift falls toward 1, at night it shrinks (moonlit clouds are no longer black).
6. **The scale from the first frame.** The anchor and the calibration are measured only on clear days with the sun above 15 /
   30 deg, so a session started at night or in rain has none until then. Persist the last held anchor and calibration per region
   in `[lighting]` (seeded into rows [22], [24] at start, written when they update; a measurement more than 4x off replaces the
   stored one at once, as now; added to `MENU_SAVED_KEYS`).

Rejected: (a) more holds on the per-frame match to Fox's sky: it is what explodes at dusk and night and needs the fades;
(b) the archived pi x anchor level: a third of the sky's level; (c) a sun path fitted past Fox's switch: every layer is in the
earth's shadow at the switch, and from then on the sky behind is Fox's night sky; (d) lowering the visible sky to physical units:
changes the frozen look, which stays GAME-anchored.

Out of scope (follow-ups): the visible model sky on the same [28] in place of `kk x sunI` (only if thin cloud edges show a
fringe against the sky at dusk); one air over the clouds (review item 14); the review's image-stability items (history reset on
camera cuts, reprojection by the cloud's depth, blue-noise jitter, noise mips).

Gates before deploy: G0 switch off = today (preview and sky copy, worst pixel <= 1/255); fxc compile timed. G1 offline dusk
sweep (`tests/cloud_preview.cpp`; sun +10, +4, +2, 0, -1, -2, -3, -4 deg; cumulus at 1.6 and 2.6 km, cirrus): bases lit orange
to pink until the sun passes their dip angle, then dark; no jump above 25 % between neighbouring steps. G2 offline night (moon at
30 deg): rims toward the moon, the far side at least 3x darker. G3 cost: the extra LUT pass <= 0.1 ms (profiler). Log once a
minute: path, [28].x, the clouds' sun height and key light, Fox's day factor. In game (human, one session; UNVERIFIED until
then): clear Afghanistan 17:45-18:20 with the switch on / off, a clear night with the moon, cloudy noon (`cloud_game_level` on /
off on the new path), cloud brightness 1.0.

Files when built: `sky_dome_ps.hlsl`, `cloud_common.hlsli`, `cloud_march_cs.hlsl` (pass 0), `atmo_sky_cs.hlsl` (second pass 3
target), `mgsvcs_atmo.h`, `mgsvcs_clouds.h`, `mgsvcs_menu.h`, `src/ini/mgsvcs.ini`, `tools/deploy.py`, `tests/cloud_preview.cpp`.
Other sessions edit some of these: stage only this work's hunks.

**Built 2026-10-23 (human: "Build the cloud light path as designed ... gates G0-G3 offline first, then deploy for my test").**
`[clouds] light_path` (developer tools > NOW TESTING, default 0). Shaders: `cloud_common.hlsli` (cbuffer row `g_cPath`, the
clouds' own sun [26] and LUT at t27 for the march only, `CloudSkyDirLand` for pass 0's land rows), `cloud_march_cs.hlsl`,
`atmo_sky_cs.hlsl` (`ATMO_SV_CLOUD_SUN`; row [35] the night calibration, log only; state now 36 rows), `sky_dome_ps.hlsl`
(z = 3). Plugin: `mgsvcs_lightmodel.h`, `mgsvcs_atmo.h`, `mgsvcs_clouds.h`, `mgsvcs_menu.h`, `mgsvcs_core.cpp` (profiler line
"Volumetric clouds (light, march, rebuild)": the clouds' cost was never measured in game). Changes against the plan:
- (6) the saved values live in the plugin's own `mgsvcs_measured.ini` (game folder; per map, written at most once a minute
  while the clouds draw, when this session's anchor updated on a clear day and moved > 0.5 %), not in `[lighting]` keys:
  deploys never merge or reset it and the human's `mgsvcs.ini` is never rewritten behind their back. Used only by the sky
  copy's z = 3 fallback; S1 / S3 are unchanged.
- (3) a **key-light crossfade** at Fox's switch: the sun and then the moon pass through 0 over 4 game minutes either side
  (`g_cPath.z`). Found by G1: cirrus far toward the sun keeps 0.26-0.7 % of its +10 deg light at -3.5 to -4 deg (the earth
  curves under it), and the game's exposure at 18:14 is still ~7e-4 (log), so the hand-over to the ~3e-4 moon would cut it
  ~16x in one frame. Only the far cirrus is still lit there (the cumulus' direct light ends by -2.25 / -3.25 deg).
- (2) the extra sky view pass runs only while the clouds' sun differs from the land's (readback: [26] under the floor at
  twilight, or `true_sun` off); otherwise the land's LUT is bound at t27 (identical content).
Gates (offline; `tests/cloud_preview.cpp lightpath`, scratch output; contact sheet
`captures/results/clouds_light/lightpath_sweep.png`):
- **G0 PASS.** Switch off: the 14 preview shots + the game-path (reprojection) run, 30 images, worst pixel 0/255 against
  the pre-change build. Sky copy: compiled before / after, the old path's brightness and sun fade are the same instructions
  in the same order, selected unchanged (z <= 2.5), so bit-identical; the new branch adds 22 instruction slots (735 -> 757).
  fxc: every changed variant compiles, warning lists identical to HEAD (two old ones: X4000 in `CloudAirHazeT`, X4008 in
  pass 4); slowest 1.8 s (march pass 1).
- **G1 PASS on the physics, the literal step rule only partly.** Direct sun ends (< 1 % of the clouds' light): 1.6 km base
  toward the sun -2.25 deg, away -1.5 deg; 2.6 km base -3.25 deg; cirrus still lit at -4 deg (covered by the crossfade).
  Colour: red / blue 4.5-4.8 at +0.25..+0.75 deg, 2.9-3.8 at -1 deg (orange to pink after the ground's sunset), cirrus 33 at
  -2 deg. Smooth and monotone everywhere; the worst fall between neighbouring 0.25 deg steps (~1.2 game minutes) is 24.5 %
  (cumulus toward the sun), 28 % (away), 40 % (cirrus as the earth's shadow crosses it, -3.0 -> -3.25): the 25 % rule as
  written is not met for those two. They are smooth physical fades, not jumps; the one real jump (the switch) is what the
  crossfade above removes.
- **G2 PASS (front-lit), toward the moon below the mark.** Key light at 30 deg, model units: away from the moon p90 / p10 =
  3.25 (lit tops vs shaded sides), toward it 2.58 (bright rims, the darker cores between). Screen units with the game's
  numbers (log: moon above the air k ~9.1 against the sun's ~25 000, night exposure ~0.0115, calibration x9.3-9.9): scale ~1.0
  at night against ~20 by day; the flat night glow on the clouds is ~0.0025, so the moonlit term (0.04-0.14) carries the
  shading; today's path draws only the flat glow (ratio 1).
- **G3: 0.109 ms per dispatch** (64 timed, RTX 4060 laptop), the same as the land's own sky view pass (0.109 ms), 9 % over the
  0.1 ms mark; with the skip above it costs that only in the twilight window (sun under 4 deg in Fox's day), 0 otherwise.
Expected in game (HYPOTHESIS until seen): by day the new scale is near today's (the M3 log has the physical and matched sky
levels within 1 % at clear 9.6 h); at night the moonlit clouds may come out up to ~2x brighter against the night sky than a
match to Fox's moonlit sky would give (Fox's night sky intensity 31.4 x its match vs our 9.1 x the day calibration): the night
calibration log ([35]) measures exactly that. Built and deployed 2026-10-23 14:50 (asi md5 de9eebd3); in game:
UNVERIFIED. Test card: `tests/human/cloud_light_path_card.md`.
After the deploy (human, 2026-10-23 evening: "It does look better"): the log shows `light path off` in every line of the four
sessions since 14:50 (the player menu's clouds turned on, cloud brightness still 0.49), so that verdict is on the clouds as they
were, not on the new path; the path is still unjudged. The night calibration measured meanwhile (FINDINGS "Cloud light at
dusk and night"): x16.8 at a 34-40 deg moon against the day's x9.8, far more at a low moon. That reverses the expectation
above: on the day's calibration the moonlit clouds would be ~1.7x darker than a match to Fox's night sky, not brighter, and
darker still at a low moon. Step 1 of the moon (a held night calibration) is therefore wanted; not built.
**Human A/B 2026-10-24 (clear Afghanistan, ~noon, sun 47 deg, cloud brightness 0.49, the switch toggled 8 times; log):**
"that tick makes it look way brighter with bloom, it looks better as it is now". Verdict: the light path is **not adopted**;
`light_path` stays 0 (NOW TESTING, off; nothing removed), today's path stays the look. Dusk and night were not judged. Cause
(HYPOTHESIS, not measured): [28] is calibrated against Fox's sky MAP (the light the land gets; M3 1.00x), but the clouds are
seen against Fox's VISIBLE sky, which today's path matches (kk x sunI): new / old = anchor x calibration / (kk x Fox's sky
intensity) = 26 800 x 9.2 / (kk x 1.57e5) = 1.57 / kk, so the new path is brighter whenever kk < 1.57; the human saw it
"way brighter". The design's "by day the new scale is near today's" rested on M3, which compares against the wrong sky.
**Rework built 2026-10-24 (human: "Rework the light path so daytime stays exactly as now; only add the sunset glow and the
moonlit clouds").** Same switch (`light_path`, NOW TESTING, off). The scale is no longer [28]: it is today's match to the
game's VISIBLE sky (kk x sunI), live while the sun is >= 4 deg up in Fox's day (mode 2: the sky copy computes it exactly as
z = 1, and the march is today's, its own sun and LUT being the land's above the floor) and while the moon is >= 20 deg up at
night (mode 1: the same match to Fox's moonlit sky, without the day factor and the sun-height fade). Below those heights the new
`cloud_scale_cs.hlsl` (one thread at the sky draw; the same match code as the sky copy, moved to `fox_sky.hlsli`, the compute
copy reading the table at level 0) holds the ratio match / physical level from its last live frame (mode 0), so the clouds
keep the match's level and dim only by their own light; without a ratio yet (this session's or the map's saved one in
`mgsvcs_measured.ini`, now also rday / rnight) the sky copy keeps today's match with its fades (mode -1). State rows [36]-[39]
(40 rows). The march's moonlit sky light now also comes in with the key-light crossfade after Fox's switch. Needs
`true_sun`. Profiler line kept. Gates (offline):
- `tests/sky_dome_check.cpp` (new: the real sky copy on the GPU, synthetic inputs, Fox's clear-day and night constants, float
  target; lift off and on): switch off against the pre-light-path sky copy at noon, dusk (day factor 0.6) and night:
  **bit-identical**; switch on, mode 2 against today at sun 30 and 5 deg: **bit-identical**; mode 1 against the match without
  the fades at a 40 deg moon: **bit-identical**; mode -1: identical; the hand-over (the scale pass's held scale against the sky
  copy's own match in the same frame): worst 2.4e-7 (0.00006 / 255); below 4 deg the pass holds the ratio bit for bit. With
  these inputs the 10-23 scale was 2.4x the match (synthetic, but Fox's constants are real: consistent with "way brighter").
- The fox_sky.hlsli move: the sky copy compiles to identical code (757 slots, disassembly equal).
- `tests/cloud_preview.cpp temporal ... 1` (argv[10] = light path): the game-path march with the switch on vs off at a 35 deg
  sun, 24 turning frames: 0 values differ.
- fxc: sky copy 0.34 s, scale pass 0.18 s.
Deployed 2026-10-24 (asi md5 b54c1762). In game: UNVERIFIED (dusk and night); the table's mip count is logged once (the
compute copy reads level 0).
**REVERTED 2026-10-25 (human, after the 10-25 test: "it looks worse now, like the sky is darker", then "Revert the
clouds/sky before all those new changes").** All of this amendment's code and the ADR-0030 steadier-image amendment's
(the clouds' and the sky copy's state of 2026-10-22) are gone from the tree: `light_path`, the scale pass, `fox_sky.hlsli`,
the sky-copy z = 3 mode, the saved levels (`mgsvcs_measured.ini`), the clouds' profiler line, the preview modes and the sky
copy harness. The sky copy compiles to the pre-change code (735 slots, disassembly equal). No cloud cause for the darker sky
was found before the revert (the switches were off in that session; the darker frames were the enclosed-space level seen
on 10-24 too), so if the sky still looks darker with this build, the cause is elsewhere. Kept, not deleted (keep-old-work
rule): `analysis/archive/clouds_light_path_2026-10-24/` (`before_revert/` full files, `new_files/`, `game_leftovers/`,
and `my_changes.patch`, which `git apply` puts back on the reverted tree). Deployed 2026-10-25 (asi md5 1deeb87d). The
findings (FINDINGS "Cloud light at dusk and night") stand.

---

## ADR-0043 — Footprints and tracks: a world contact map from Fox's motion pass, pressed into the G-buffer before lighting

**Status:** accepted, step 1 built + deployed (human 2026-10-12: "start with the contact map and footprints"; not lighting work, so it stays clear of the DXR session)
**Date:** 2026-10-12
**Phase:** 8 (world extras), pulled forward by the human

### Context

Fox draws flat footprint decals only (`Primitive_TppFootPrint_ps` in water; none on dry ground in the desert capture). The frame recon (FINDINGS "Ground recon") gives one slot where everything needed exists and no light is computed yet: Fox's camera-velocity draw (`MotionBlurCameraVelocity_ps` 6c37…, EID 11543 in materials-frame3483). There the G-buffer (RT0 albedo, RT1 view normal, RT2 roughness/spec/material index) is complete including Fox's own decals, and the object-velocity pass has written r = 1 on every moving pixel (characters, animals, vehicles, wind-animated trees). The stencil does not mark terrain (0 everywhere at the end of the G-buffer); the material index does (ground 19 / 20 in the desert, 21 in the river captures).

### Decision

One new module (`mgsvcs_ground.h`, `ground_prints.hlsl`), hooked at that draw, before it runs:
1. **Contact map**: a toroidal 2048² grid of 2.5 cm cells (51 m) round the camera. Static ground pixels (material in `[ground] materials`, not moving) record the ground height of their cell; moving pixels within `contact_height` above a known ground press it (print depth, atomic max). Prints recover slowly (`recover_seconds`).
2. **"Seen free" rule** instead of a list of what may press: a cell takes prints only after its ground was seen two frames in a row with nothing moving below `block_height` on it. Wind-animated trees always stand on their cells (no prints round trunks); a step lands on ground the camera saw a moment earlier. A cell never seen free (under Snake at load) takes no print until it is.
3. **Decal into the G-buffer** (RT0 / RT1, from copies): depression + raised rim from a smoothed print field, parallax march (the ground's own texture read where the pressed surface is seen), slopes added to Fox's detail normal, compacted (darker) albedo. Lighting, shadows, GI and the DXR work then light it like any ground. Depth is not changed (shadows inside a print come only from its normals).
4. Toggles: `[ground] enable` (hooks, restart), menu switch + sliders (WORLD > Footprints and tracks), debug views (prints red; contact map; ground test).

Rejected: tessellating Fox's terrain (2 m vertices, ADR-0037 lesson); replacing the terrain pixel shader (two large Fox shaders to port per map style, more fragile than a decal on its output); a CPU hook on character feet (reverse engineering per entity type, misses vehicles and bodies).

### Consequences

**Amendment 1 (2026-10-12, human: "check surface types first"):** the terrain writes the class of its top layer as the G-buffer index (FINDINGS "Terrain layers"), so softness is per class: sand / dusty dirt (20) 1.0, soil / earth (21) 0.8, grass (42) 0.4, rock / stones (19) 0.1, unknown ground (25) 0.5, everything else 0 (concrete, buildings, rock models: no prints). Stored per cell (3 bits) from the ground pixels, scales the press. Step 2 if mud must differ from dry soil: the dominant layer per pixel from Fox's select / weight maps (captured at the terrain draw) and a per-map 16-layer table; wetness from Fox's rain state.

**Amendment 2 (2026-10-12, human: footprints on roads):** roads, paths and pads are Fox terrain decals that leave the ground's class in RT2 (FINDINGS "Road decals"). Each decal draw is replayed into a road mask (alpha written as max, depth writes off); softness there falls to `soft_road` (default 0, menu slider). Cost: one extra small draw per terrain decal (about 200 a frame in the desert).

**Amendment 4 (2026-10-16, human: "yes" to tessellation for real depth):** the terrain grid is 2 m (unlike the river's 441 m polygons), so tessellation factor 64 gives ~3 cm vertices, the contact map's scale. Steps: T0 port Fox's terrain VS exactly (done, emulator PASS, FINDINGS "Terrain vertex shaders ported"); T1 hull + domain stages behind the port for the depth pre-pass, colour pass and sun-shadow pass of patches near the camera with prints (all three displaced identically or the depth test punches holes), domain shader = Fox's flat triangle minus the print depth along world up, factors 1 where no print; T2 contact detection adds the print depth back so ground heights stay undisplaced; normals + parallax decal stays for the detail. Untouched patches keep Fox's own shaders. **T1 built 2026-10-16** (emulator PASS, FINDINGS; works in game, human same day): every terrain draw (depth pre-pass, colour pass, sun shadow; Fox VS d5c4 / 0ea3 / 63e7 / 71a3) goes through our stages while `[ground] tessellation` is live; the switch is latched once a frame at the camera-velocity draw, so a frame's pre-pass and colour pass always take the same path (edge-pixel depth differs from Fox's by up to 6e-5 of the distance, see FINDINGS). Off by default; the decal skips its parallax while live; the contact pass adds the print depth back to recorded ground heights (T2).

**Amendment 5 (2026-10-16, human: build the three follow-ups before testing):** (a) **ground types from the terrain layers**: the contact pass replicates Fox's dominant-layer rule (select map + weight map, FINDINGS "Terrain layers") from copies of the terrain PS tables taken at a terrain draw, and reads a 16-entry softness table per map (Afghanistan / Africa, picked by layer 0's class 20 / 21; +2 = mud: x1.5 deeper, darker). Applied only where Fox's G-buffer class equals the class of that layer, i.e. on terrain: rock and cliff models that share class 19 keep their class softness (this also closes the rock-model gap of the consequences above). Rain (water module's eased rain level) softens ground by up to 40 % and darkens prints. `[ground] terrain_layers` off by default. (b) **crawling / lying bodies**: surfaces facing up (world normal y > 0.5) below `body_height` (0.45 m) on ground seen free press the ground beneath at `body_press` (0.6) of a foot; a standing leg faces sideways and adds nothing. Meta tags shortened to 11 bits per axis to hold the mud flag. (c) grass bend: ADR-0051.

**Amendment 6 (2026-10-16, human: "go ahead" on contact from below instead of screen-space detection):** each Fox object-velocity draw (GBufferVelocity / GBufferMaskedVelocity: every moving animated model with its current bones) is drawn a second time into a 1024 x 1024 D32 map (2.5 cm cells, 25.6 m round the camera) with Fox's own VS and PS, our cVSScene copy whose rows 4..7 = orthographic-from-below x inverse camera view (the VS computes clip = rows 4..7 x m_viewWorld x skinned position, VERIFIED), depth LESS: the lowest moving surface over each cell. A compute pass (`under_main`) presses cells whose lowest surface is within the contact height of the recorded ground, only after the cell was seen from below with nothing low over it (trees never are). Gives true sole / hoof / tyre / body shapes and contact the camera cannot see (grass, behind Snake); the camera matrices for the map come from the CPU copy of Fox's scene upload (load_scene_upload). Screen-space presses stay as the fallback (`[ground] contact_from_below = 0`, the default). Limits: ground heights still come from what the camera has seen; models Fox culls (off-screen) are not drawn.

Needs Fox's Motion Blur on (same as DLAA). Rocks or props that share a ground material index can take prints where something moving stands on them (step 2: compare against Fox's terrain heightmap as river v3 does). Cost: one full-res compute pass, two 4M-cell passes, two G-buffer copies, one fullscreen pass that discards outside active 16x16-cell tiles (to be measured).

---

## ADR-0042 — Stage 1: hardware ray tracing (DXR) beside the game, starting with per-pixel sky light / AO

**Status:** accepted, step 1 (offline prototype) done 2026-10-12 (human: "It still looks bad, nothing like the path tracing version", then "Yes" to starting the DXR test instead of polishing the voxel band)
**Date:** 2026-10-12
**Phase:** 5c (ADR-0040 Stage 1)

### Context

The voxel band is right on average after calibration (ADR-0040 U2c) but cannot look like path tracing where geometry is thin and dense (Mother Base: railings, pipes, grating): 0.25-2 m voxels, 6 cones per half-res pixel, and it reshapes Fox's ambient instead of replacing it. The snapshot system (ADR-0040 U2b) already extracts the frame's triangles (verified against Fox's depth), the main unknown of route 2.

### Step 1 result (offline, `tests/rt/rt_proto.cpp` + `rt_sky_cs.hlsl`, `tools/rt_compare.py`)

D3D12 device on the high-performance adapter (the default adapter on the laptop is the integrated GPU: tier 0), **RTX 4060 Laptop: DXR tier 1.2**. One snapshot (349 k triangles, 1280x720 half-res pixels): BLAS build 2.6 ms (23 MB), TLAS 0.03 ms; inline ray queries in a compute shader, sky light per pixel: 1 ray 0.5 ms, **4 rays 2.0 ms**, 16 rays 8.1 ms. Against the 64-ray reference (same quantity): **no bias (ratio 1.000)**; error after an edge-aware spatial blur (no history) 0.238 / **0.173** / 0.151 for 1 / 4 / 16 rays, vs about 0.25 for the calibrated voxel band on the same frame, with triangle-level detail.

### Next steps

1b. In game: D3D12 device on the game's adapter, a shared texture + shared fence with the game's D3D11 device (`ID3D11Device5::OpenSharedFence`, `OpenSharedResource1`), D3D11 signals after the G-buffer, D3D12 traces, D3D11 waits before the ambient apply. Test: a ray-traced sky-visibility debug view.
1c. Triangles every frame: stream output folded into the voxelizer's single re-issue (one GS with a stream-output declaration and rasterized stream 0) into a buffer shared with D3D12; BLAS rebuilt per frame first (budget check: ~1 M triangles), static caching / refit later.
1d. RT sky light / AO replaces the voxel band's sky term up close (voxel band keeps bounce + far field); scored with snapshots like U2. Then lamp and sun shadow rays, then bounce.

**Amendment 2026-10-19, the RT stage (human: "it doesn't really look like ray tracing"; "Start the RT stage now with R1").**
Today's rays carry only diffuse light (sky visibility + bounce, 8 rays per half-res pixel, denoised): none of what reads as
ray tracing. Stage plan: **R1 ray-traced reflections** (water, wet ground, glass, metal, vehicles), **R2 ray sun shadows
beyond the cascades** (with exact leaf cut-outs: the retry conditions of world_state_research 3.7), **R3 a stronger bounce**
(spatial reuse, no history), **R4 short contact rays**. Each behind a NOW TESTING switch, checked offline first.
R1 built (not deployed): the light pass marks reflective pixels (rt_rad_cs a = roughness), the ray pass traces one ray per
reflective pixel along the mirror direction spread by roughness (shared rt_refl.hlsli), hit light from the frame or the light
memory, into the lamp output's spare zw (no new D3D12 / D3D11 sharing); rt_refl_cs.hlsl turns it into the change to the game's
own reflection (its material factor, as voxel_refl_cs) into the combine's t23, with the position match of rt_resolve and a
roughness blur over neighbours. `[lighting] ray_reflections` (NOW TESTING, on), `ray_refl_strength`, `ray_refl_max_rough`,
`ray_refl_blur`. Offline: tests/rt/run_rt_refl.bat (synthetic scene through the shared ray code).

**Amendment 2026-10-20, RTGI v2 (human: "Can we focus on vastly improving/remaking our rtgi first or maybe rtao if makes
sense?"; then G0 + G2, G1, G3 offline, then "Port RTGI v2 into the game ... behind a NOW TESTING switch with RTGI v1 archived.
Build it, don't deploy yet").** Scored against a path-traced truth on three snapshots (G0, `tools/rtgi_score.py`), the v1
gather had the right brightness but misplaced, blotchy light indoors (shed: 45 % within 25 %) and grey bounce where the truth
is warm, because its hits bring the game's own flat ambient. Decision: the ray-traced GI is gathered by **screen probes** (G2:
one per 8 x 8 half-res tile, 256 rays around the shading normal, shared with same-surface neighbours, adaptive probes, no
placement jitter), fed by the **light memory v2** (G1: cells keep the visible pixels' albedo and direct light and OUR indirect
light, relit by their own short gathers: multi-bounce from our light), with **contact rays** per pixel (G3: far light from the
probes x the pixel's open share, its own near light). A per-probe direction term was tried and dropped (dark outdoors on grass,
kept off in the offline code). In game (`src/plugin/mgsvcs_rtgi2.h`, `rtgi_v2_cs.hlsl`) it writes v1's output format, so the
resolve, sky model, S3 / S6 and the takeover are unchanged; `[lighting] rtgi2 = 1` NOW TESTING, v1 archived (developer tools).
Checked offline with the game's own shaders: shed 96 % (v1 44 %), outdoors 98-100 %, less flicker, 7-9 ms GPU. Deployed 2026-10-20 for the in-game A/B.
Details, scores and what was tried: `analysis/rtgi_v2.md`.

**Amendment 2026-10-21, Lighting v1 frozen (A4; human after the freeze card and its re-tests: "It seems fixed", then "go").**
The look is every switch in the developer tools' LIGHTING V1 block as ticked, with the code defaults equal to `src/ini/mgsvcs.ini`
and to the human's tested install (checked for all ~50 keys on 2026-10-21): S1 anchor + visible sun (4 deg floor), S2 rain combine copy +
fog hand-back, S3 sky light from our sky (night hand-back), S4 clouds (scale v3, formation v2, clear sky behind them, the
game's weather fade), S5 distant sun copy (cloud shadows past ~100 m), S6 shade from our clouds' sky at the game's level (also
without the rays), S7 one curve (the sky takes the land's eye adaptation); RT: RTGI v2 (steady rays, strict hits, lamps for
unseen surfaces, leaf share 0.6, relief lift, turn-edge fill from the same surface), R2a far sun shadows (from 50 m, far leaf
share 0.5 with steady world-keyed rays), R1 reflections; the freeze card fixes: the game's night sky behind our clouds
(`sky_night_game`), our deck at the game's sky level in overcast and at night (`cloud_game_level`, lift up to x16), and the
game's far mountain backdrop darkened with the land (`backdrop_exposure`: our eye adaptation x, at night, the sunbeams' haze
dimming at ~4 km; `mgsvcs_backdrop.h`). Player menu: the ENHANCED preset (Volumetric clouds ON, Sky PHYSICAL, Sunlight colour
PHYSICAL, Fog SUNBEAMS, Eye adaptation NATURAL); Global illumination stays SCREEN-SPACE in ENHANCED, RAY TRACED is the opt-in
for DXR cards until the performance pass. Archived at the freeze (developer tools > ARCHIVED, off): the physical cloud level.
Dropped before shipping: the game's fog volume over our clouds (offline it erased every cloud below ~30 deg). Open after the
freeze: the dawn colour seam (our peach dawn sky behind the game's near-white haze, 06:54), R2b exact leaf cut-outs, casters
behind the camera, the near ray-traced shadow hybrid, reflections from the light memory, the performance pass. Evidence and
measurements: `analysis/lighting_v1_progress.md` (freeze card round and re-tests 1-3), `tests/human/lighting_v1_freeze_card.md`.

---

## ADR-0041 — Sun shadow range and resolution set natively (in memory), not by editing gr_init_dx11.lua

**Status:** accepted, step 1 (log only) built (human 2026-10-11: "yes" to doing natively what Nexus mod 1011 "Beyond Ultra Settings" does)
**Date:** 2026-10-11
**Phase:** 5c

### Context

Beyond Ultra (Nexus 1011, read 2026-10-11) edits the game's `gr_init_dx11.lua` through SnakeBite: an extra shadow "cascade" (shadows further out), shadow resolution up to 16k, longer LOD / draw distance. It targets exactly the gap ADR-0040 measured (no sun shadows beyond ~100 m: 19-35 % of sunward far terrain unshadowed). We do not edit game files (rule 3), and our sun pass copy / shafts assume Fox's 4 cascades in a 2x2 atlas (VERIFIED from the disassembly), so the mod cannot simply be installed.

Recon (static, exe 1.0.15.4, `mgsvtpp.exe` and `mgsvtpp_offline.exe` identical here): strings `DirectionalLightShadowResolution`, `CascadeShadowRangeScale`, `EnableCascadeShadowBlend` are referenced only inside one function at **RVA 0x1f07e0** (refs 0x1f0ad2 / 0x1f0b96 / 0x1f0bd8), whose 14-byte prologue is identical to the lamp-budget preset reader at 0x20bc00 (ADR-0035 B1, detour proven). Separately `shadowRange`, `shadowRangeExtra`, `shadowRangeHi`, `hiResShadowRange`, `isCascadeBlend` are referenced from entity-loading code (0x771506.., 0x1c46fc3..): **LIKELY** per-level sun-light entity properties (fox2), a second layer.

### Decision

Change the values where the game reads them, before the renderer sizes anything (overwriting lamp counts after the fact broke the game, ADR-0035 B1): (1) log-only detour on 0x1f07e0 (`[sun_shadow] preset_log`, `mgsvcs_sunpreset.h`) to find the shipped values and their layout; (2) overrides with menu values, off by default; (3) adapt the sun copy / shafts if the cascade layout changes; (4) measure the far-shadow gap and the frame cost. In memory only, bytes checked first, offline play only (rule 3b).

---

## ADR-0045 — Photo mode / trainer: IGCS-style code hooks in our plugin, menu in the game's own UI style

**Amendment 2026-10-14 (pause, filters, frame).** IGCS's timestop byte bugged the game (removed 2026-10-11). The pause now uses the game's own Lua: `TppPause.RegisterPause / UnregisterPause` + `TppGameStatus.Set / Reset(.., "S_DISABLE_PLAYER_PAD")`, exactly what `TppException.lua` does around its dialogs. A module (`mgsvcs_photolua.h`) rides the hitmarker's Lua bridge (ADR-0046: one forward declaration, one call and the enable condition added to `mgsvcs_hitlua.h`). It wraps `TppMain.SetUpdateFunction` so the mission's update list calls its `OnUpdate` every frame; never in FOB; everything pcall-protected. Offline: `tests\emu\run_photolua_emu.bat` 16/16 on Lua 5.1.5; the hitmarker's test still passes. It is active from the next mission start / checkpoint after launch. Filters: VANILLA, BLACK & WHITE and MGS1 CODEC (`photo_filter.hlsl` over a copy of the swapchain image), 80s MOVIE (switches ADR-0047's film print; the previous state is put back on leaving). Letterbox / crop (10 aspects) and a grid (thirds, golden ratio, centre) are drawn with ImGui; the grid hides with the panel. Roll on Z / C.

Date: 2026-10-11. Status: accepted (human asked for it: photo mode with time of day, weather, DOF, free camera, in a menu styled like the game's).

Options weighed: Infinite Heaven (Lua; not installed, its own menu); Zeta (an IH mod manager, no photo features); Otis_Inf's IGCS MGS5 camera (BSD-2, source public, but its menu uses a Present hook, which crashes with IHHook: ADR-0007/0008); our own.

Decision:
1. **Game controls by in-memory code hooks, the IGCS way, inside `mgsvcs_core`.** Byte-pattern scan (no fixed addresses), each site jumps to a small stub that records the game struct's address and, while ours is active, skips the game's write. Offsets and patterns from IGCS `Cameras/MGS5` (credited, BSD-2 notice kept). Memory only, offline only (rules 1, 3); the game's hook check looks at modules, not code (FINDINGS "Hook check"; the local-lights hook already patches code).
2. **Menu: our ImGui menu, restyled after the game's.** Step 1 (done, untested look): MGSV's own font from the player's files (`mgsvcs_ffnt.h`, FINDINGS "UI files"). Next: colours / bars / layout read from the game's options-menu `.uif` (format per pt-pc, MIT), else measured from screenshots. Fox's own UI system (authoring `.uif` screens) rejected: no tooling, months of work.
3. **Every hook toggleable** (`[photo] enable`), installed only if all its patterns match exactly once; any mismatch = that feature off + a log line, never a guess.

Evidence: `tools/aob_scan.py` on the 1.0.15.4 exe (2026-10-11): all 12 IGCS sites found exactly once. 8 match the 1.0.12 bytes, 2 match once the rip-relative bytes are wildcarded, and 2 (time of day, timestop) differ only in instruction encoding (`48 8B CB` vs `48 89 D9`).

Milestones: P1 game state without a free camera (pause, time of day, weather, Fox DOF, FOV), P2 free camera (keyboard / mouse / pad, cutscenes), P3 menu look (options-menu `.uif`), P4 photo extras on our passes (exposure, grading, letterbox, hide HUD, capture without the menu).

---

## ADR-0040 — Unified lighting: one owner per light term, an offline reference renderer, then a DXR feasibility step

**Status:** accepted, Stage 0 in progress (human 2026-10-10: "yes" to the staged plan; "don't remove the old work, just deactivate it in the menu with a deprecated note, and add the new one, so it's easier to test things out. Also take into account all other effects we built")
**Date:** 2026-10-10
**Phase:** 5c (lighting), supersedes the open-ended additions of ADR-0039

### Context

Human asked what full ray tracing / path tracing / "Lumen" would take: every light casting its own light and shadow, sky light driven by sun and moon, everything dynamic, without bugs, done systematically. Answer recorded (chat 2026-10-10): three routes. (1) The voxel system on a clean base, (2) a hybrid with hardware ray tracing (a D3D12 device beside the game's D3D11 device, shared textures + fences; the game's device answers QueryInterface for `ID3D11Device5`, which has the fence API; triangles from Fox's own vertex shaders by stream output), (3) a full path tracer replacing Fox's lighting (RTX Remix scale: out of reach). Prior art checked: `github.com/LoreanXavier/pt-pc` (MIT, native Vulkan re-implementation of P.T.; ray-traced shadows / AO / floor reflections, not path tracing; its `raytracing.cpp` layout = BLAS per static submesh cached, skinned meshes skinned in compute and rebuilt per frame, TLAS per frame, alpha-tested instances non-opaque) is the blueprint for route 2's data layout, not code we can drop in (it owns its renderer).

Why the last rounds kept producing new bugs (ADR-0039 amendments: black shade, flicker, leaks, hills going black, double darkening), three root causes:
1. **Scene data** is what Fox draws (frustum-culled, no grass, fat coarse voxels, never-seen surfaces have no colour).
2. **No owner per light term.** Fox's ambient (sky SH + probes with baked bounce and artist lift) x GTAO x bitmask AO x voxel AO/near-field + SSILVB + RTGI + path tracing: every fix moved the balance.
3. **No ground truth.** Judged by eye from screenshots.

### Decision

**The light budget.** Every pixel's light is the sum of these terms, each computed by exactly one owner; the screen-space / voxel / Fox estimators split a term by **distance band**, never stack on the same band:

| Term | Owner (unified mode) | Band split |
|---|---|---|
| Sun / moon direct | our sun pass copy (soft shadows, BRDF; ADR-0032, `sun_brdf`) | cascades for everything they resolve; Bend contact shadows only below a shadow texel |
| Lamp / fire direct | Fox lamp shaders; ours (`local_light_ps`) for no-shadow point lamps + flashlight | visibility = min(screen-space contact march <= 1 m, voxel cone) |
| Sky light (ambient diffuse) | one estimator: sky visibility x Fox's live sky map | screen space 0 .. ~0.5 m (contact AO), voxels 0.5 m .. reach, Fox's ambient beyond reach and as fallback |
| Bounce (indirect diffuse) | same estimator as the sky light (the rays that do not see the sky see a lit surface) | same bands; Fox's baked probe bounce only beyond reach |
| Indirect specular | a chain, not a sum: SSR -> voxel cone -> Fox sky / cubemap | first one that hits wins |
| Participating media | Fox fog + our shafts (ADR-0034) | shafts' extinction must not repeat Fox's fog extinction (checked against the reference) |
| Exposure | Fox's meter + our eye adaptation | outside the comparison point: references are compared in light-buffer units before exposure / tonemap |

Concrete double counts this removes in unified mode: GTAO radius 2 m and the bitmask AO's 5 m both overlap the voxel band (both shrink to the contact band), SSILVB's bounce (intensity 6) overlaps the voxel bounce (contact band only), Fox's probe bounce overlaps the traced bounce inside the reach.

**Inventory of every effect and its place** (nothing deleted; "deprecated" = default off, controls moved to a collapsed menu group "Older lighting experiments (deprecated)" with a one-line note naming what replaces it):

| Effect (ADR) | Today | Unified mode |
|---|---|---|
| Sun pass copy + soft shadows (0032), BRDF (materials) | on | kept, sun / moon owner |
| Contact shadows, Bend (0027) | on | kept, below-texel band |
| GTAO (0014) | on, 2 m | kept, radius capped to the contact band |
| SSILVB GI + bitmask AO (0029) | on, intensity 6, 5 m | kept, contact band only |
| Fox ambient (SkyLight_Encode) | base | far band + fallback |
| Ambient takeover (`sky_light_ps`, 0039) | slider 0 | deprecated (the unified estimator replaces it) |
| Voxel AO `rt_ao` (0038) | superseded by near_field | deprecated |
| Near-field traced ambient (0039 "near traced, far Fox") | on, mix 0 | becomes the voxel-band owner; its mix / reach set from reference numbers |
| RTGI gather `rt_gi`, RTGI v2 cones | adds nothing while near_field runs | deprecated (folded into near-field) |
| Lit voxels, lamp memory, path-traced voxels (0039) | on / pt off | kept as the radiance source the near-field reads; path tracing judged against the reference |
| Second bounce pass `multi_bounce` | on | deprecated if path-traced voxels match the reference |
| `pt_ambient` (0039) | off | deprecated |
| Radiance cache / sky occlusion (0036) | off | deprecated (already off) |
| Lamp screen-space + voxel cone shadows (0035 B1, 0039) | on | kept, lamp owner's visibility |
| Voxel reflections `rt_refl` (0039) | on | kept, middle link of the specular chain |
| Water SSR + voxel water reflections, caustics (0031 / 0037, water session) | on | untouched; same specular chain; caustics stay a direct-light modifier |
| Light shafts (0034) | on | kept; extinction checked against Fox fog |
| Eye adaptation `[exposure]` (0039) | on | kept; outside the comparison point |
| Tonemap GT, grade, SMAA / DLAA, bloom | | outside the light budget |

The switch is a new top-level menu combo **"Lighting model: Unified (ADR-0040) / Legacy stack (deprecated)"**; Legacy restores today's behaviour exactly, so every step stays A/B-able in game.

### Stage 0 (now): reference + scoring, then the unified mode

| # | Work | Gate |
|---|---|---|
| R1 | `tools/rdc_export_scene.py` (headless qrenderdoc): world-space triangles of every G-buffer and sun-shadow draw (post-VS positions x inverse of each draw's own cVSScene rows 0..3; shadow draws add geometry behind / beside the camera), the lighting inputs (sun cPSLight, every lamp's cPSLight, Fox's sky map + its cPSObject at SkyLight_Encode), the G-buffer, and Fox's light buffer after ambient / sun / lamps | export loads, triangle count sane, a depth image rendered from the triangles matches Fox's depth |
| R2 | `tests/ref/` CPU path tracer (BVH, multithreaded, minutes per frame): primary surface = Fox's G-buffer (exact), secondary hits = triangles; outputs per term: sun direct (ray shadow), lamps (ray shadow), sky light, bounce (N bounces), in light-buffer units | deterministic, converged (two seeds agree within 2 %) |
| R3 | **Calibration gate**: on open flat ground the reference sky term equals Fox's ambient (Fox: `w = 1` -> ambient = sky(N)); reference sun direct equals Fox's sun pass where both see the sun | within 5 % median |
| R4 | Score vanilla Fox against the reference on the test set (below): per-term error tables + false-colour images in `bench_report.md` | table exists |
| U1 | Unified mode in game (menu combo, band rule, deprecations), defaults from R4; Legacy = today | human A/B |
| U2 | Score our build: the same scenes captured with the mod active (`disable_in_renderdoc = 0`), same export | our error < Fox's in the voxel band, no scene worse |

**Test set v1** (existing captures, vanilla): `sky_sun_clear_day`, `sky_sun_low_day`, `sky_overcast_day`, `sky_twilight_africa`, `phase2a_field_exhigh` (night, moon), `light_campfire_night`, `light_camp_lamps_night`, `materials-frame3483` (Snake in sun). Missing: a daytime shelter (tent / roof at noon, the scene that failed in ADR-0039) and a cave or interior: two captures to ask for.

**Reference limits (recorded up front):** geometry is what the frame drew (G-buffer + shadow cascades): nothing the frame skipped; secondary-hit albedo = Fox's G-buffer where the hit is visible on screen, else the draw's mean visible albedo, else 0.3 grey; diffuse only in v1 (specular reference later); grass / alpha-tested leaves treated as opaque in v1.

### Stage 1: DXR feasibility (after U1)

(a) D3D12 device beside the game's, one shared texture + shared fence, paint a test colour into the game's frame; (b) stream output of world-space triangles at the G-buffer draws we already re-issue for voxelization (ADR-0039 step 2), BLAS cached per static mesh, rebuilt per frame for skinned (pt-pc layout); (c) sun shadow rays for one frame vs Fox's shadow map in the emulator. If (a) fails, route 2 is dropped and the voxel band keeps the job. If it works: DXR takes sun / moon / lamp shadows, AO and sharp reflections; voxels keep multi-bounce.

### Stage 3: sky from sun and moon

ADR-0030's Hillaire sky becomes the single sky source read by the sky light, the voxel lighting and the reflections. Open: whether Fox lights the night through the sun pass with the moon's direction (recon).

### Consequences

- No new visual feature lands until R1-R4 exist; every later change gets a number per scene plus the human's look.
- Denoising stays spatial / world-space only (ADR-0039 constraint); DLSS Ray Reconstruction stays an option the human may choose later (needs the DLAA motion-vector work; pt-pc's `docs/upscaling.md` approach noted).

### Stage 0 progress (2026-10-10): R1-R4 done on 8 vanilla scenes

Built: `tools/rdc_export_scene.py`, `rdc_ps_alpha_flags.py`, `ref_io.py`, `ref_scene_build.py`, `ref_prepare.py`, `ref_compare.py`, `ref_run.py`, `ref_summary.py`, `tests/ref/ref_trace.cpp` + `run_ref.bat` (CPU path tracer, binned-SAH BVH, threads). Gates pass in every scene where they apply: geometry (< 1 % of vertices off Fox's depth), sky 0.969-0.991, sun 0.995-0.999, lamps 1.001 / 1.002, two seeds within 0.01 %. Table in `bench_report.md`, facts in FINDINGS "Light transport vs an offline reference".

Fixed on the way (each would have produced a wrong reference): unflushed scene file read for categories; sRGB albedo view; post-VS vertices parked at w ~ 0 (giant false triangles); ray start offset (geometric normal from depth + 2 cm / 0.2 % minimum hit distance: thin grass and normal-mapped surfaces hit themselves); sky radiance = order-2 SH deconvolution of Fox's irradiance map (map / pi was 9 % low overcast); grass / leaf cards measured per material from Fox's depth (most G-buffer shaders discard, so the discard flag alone is useless); lamps drawn twice (stencil pass) and before the sun pass (terms split per event in draw order).

What the numbers say for U1:
- **Near band is where Fox is wrong**: 0-10 m Fox's ambient is 1.2-2x the reference (characters ~2x, Fox's AO ~1 on them); beyond 40 m in daylight it is within 3-15 %. So the voxel band (0.5 m .. reach) carries the correction and "Fox beyond the reach" is justified **by day**.
- **Nights are not**: under probes Fox is ~1.8-1.9x at every distance (campfire). The far band at night needs Fox's live sky (moon) term instead of the probes, i.e. the measured version of `ambient_takeover`, gated by the sun pass colour (moon = dim blue sun).
- **Characters need occlusion** (skinned meshes: dynamic voxel layer + the contact band).
- Candidates for later stages, now measurable: far-field sun shadows (Fox has none beyond its cascades: 19-35 % of sunward far terrain should be shadowed), lamp shadows for no-shadow lamps (7-16 % of lamp-lit pixels lit through geometry; our `local_light_ps` shadows target exactly this).

Next: U1 (unified mode + deprecated group in the menu), then U2 needs captures with the mod active (`[core] disable_in_renderdoc = 0`); and two new vanilla scenes the set lacks (daytime shelter at noon, a cave / interior).

### U1 built (2026-10-10), deployed, human A/B pending

Checked offline first: a blanket night correction (Fox's probes replaced by its live sky term = `ambient_takeover` 1 at night, night detected from the raw sun constant: day >= 7 773, night <= 21 in the 8 captures) scored campfire 1.80 -> 1.05 but camp lamps 1.21 -> 1.33, night field 1.22 -> 1.20 and every day scene slightly worse: **not adopted**. The campfire's 1.8x is more likely its probes baking the fire's glow on top of Fox's live fire light (HYPOTHESIS).

Built (`src/plugin/mgsvcs_lightmodel.h`, `[lighting] model` / `contact_radius`, menu "Lighting model"): Unified (default) caps the screen-space GI / bitmask AO reach at the contact band (1 m), holds the deprecated paths without dependents off (path-traced pixels, ambient takeover, radiance cache + sky shadowing) and shows the voxel band (near-field) controls first; the voxel-world and light-cache sections sit in a collapsed "Older lighting experiments (deprecated)" group (still the voxel world's own switches). Legacy = the previous behaviour exactly. Everything else unchanged until U2 measures Unified vs Legacy.

**White screen at start-up (human, first U1 launch), fixed:** not U1. `VgFreeLightPos` (ADR-0039 lamp housings, `voxel_trace.hlsli`, 11:19) ran a full 6-level `VgSample` for 5 taps x 7 heights, inlined into `voxel_lamps_cs`'s loops: fxc needed 223 s, the game ~6 min (log: 15:09 "gi compiled" -> 15:15 "light shafts compiled"), the screen white meanwhile. Now one level search at the lamp, then direct reads of that level: 9 s (2 s without the lift). Every custom shader time-compiled: none other above 7 s.

### U2 prepared (2026-10-10)

Human: "couldn't the too-bright-up-close issue be the auto exposure? should we remove it for now, so we have a standard?" Answer recorded: no for the measurement (Fox's sky, sun and lamps all carry the frame's exposure, the reference uses the same values, and near / far differ within one frame: 1.6x vs 1.04x), yes for testing (auto exposure re-adapts and hides an A/B change). Done: our eye adaptation `[exposure] enable` now 0 by default (code + menu kept); new **exposure lock** (`[lighting] exposure_lock`, menu toggle, never saved by the menu, off by default): Fox's exposure row `cPSScene[23]` captured from the first camera upload after locking and written into every later upload (the only place the plugin now edits Fox's uploads; risky kind of hook, ADR-0024 jitter v1).

U2 tooling: the plugin sets RenderDoc markers when a capture tool listens (`lm_marker`: "mgsvcs:combine" after our combine draw, "mgsvcs:ambient" after our ambient passes). `rdc_export_scene.py` finds our copies by their constant buffers (cMgsvcsSun / cMgsvcsSky / cMgsvcsParams / cMgsvcsLocalLight) as well as Fox's hashes, exports `AMB_OURS` (light buffer after our ambient passes) and `MOD_ACTIVE`; `ref_prepare.py` rebuilds what our combine shows as ambient (AO source, contact share, bitmask AO, screen-space GI, ambient level) into `amb_shown.npy`; `ref_compare.py` scores that. Vanilla export re-checked (same draws and data). Protocol: per spot three captures, Fox (End key: all effects off), Legacy, Unified; game INI `[core] disable_in_renderdoc = 0` while capturing.

**Under RenderDoc (human 2026-10-10, offline exe):** no menu, no beeps, no visible effects; two captures taken (`outside.rdc`, `inside.rdc`), not usable for U2 (mod only half active). Log of both RenderDoc sessions: plugin hooked, bind-time swaps active (AO, grade, combine), but every draw-time handler silent (no "menu ready", no GI, no "saw Fox's ambient upsample draw", no voxel world) while Steam sessions show all of them. **HYPOTHESIS:** a game call passes our hooks twice under RenderDoc (its wrapper context, then the real one), with different context / shader pointers, so the "this shader is bound on this context" tests fail. Fix built: re-entrancy guards on PSSetShader / VSSetShader / Draw / DrawIndexed / DrawIndexedInstanced hooks (the inner call goes straight to the original; never nested in normal play) + one log line the first time nesting happens. Capture cycle (`[lighting] capture_cycle`) added because the menu does not work there either: Fox / Legacy / Unified every N s with 1 / 2 / 3 beeps, mode stored as a "mgsvcs:mode=" marker per frame and read by the export.

### U2b: the plugin's own snapshots instead of RenderDoc (2026-10-11)

Second RenderDoc run with the guards: still no beeps and no draw-time effects, and **no nesting logged**: the hypothesis above is wrong (guards kept: harmless, never nested in normal play). Cause still unknown (the game binds far fewer shaders under RenderDoc). Human: "Is there a better way for you to work on this in an auto way?" -> "yes, build the snapshot system". **Decision:** the plugin records what the reference needs itself, during normal Steam play (`src/plugin/mgsvcs_snapshot.h`, `snap_so_gs.hlsl`): one request (menu button, `[lighting] snapshot_hotkey` = Home, or `auto_snapshot_minutes`) runs Fox (all off), Legacy, Unified for `snapshot_frames` (30) each and records the last frame of each into `<game>/mgsvcs_snapshots/<time>_<mode>/` in the RenderDoc export format: sky pass inputs, light buffer after Fox's ambient and after ours, sun / lamp constants, normals, combine inputs (incl. our GI / AO / params), and the frame's triangles by stream output from every depth-writing cVSScene draw (G-buffer + shadow passes; tessellated draws skipped as in the RenderDoc export). Staging copies during the frame, readback at the next combine on the immediate context, files written by a background thread. `tools/snap_import.py` copies them to `captures/emu/ref_snap_*` and runs the reference + summary. Differences from the RenderDoc path: no per-lamp / sun light buffers (sun and lamp gates skipped; lamps deduplicated by identical constants), card opacity pooled per bound pixel shader pointer. UNVERIFIED in game. First run (human, 2 snapshots): every frame recorded, all six dropped: **Fox records the lighting combine on a deferred context** (VERIFIED by the log: "combine never ran on the immediate context"). Readback moved to right after Fox's ExecuteCommandList on the immediate context, two frames after recording.

### U2 results and U2c: voxel band calibrated offline (2026-10-11)

U2 (3 spots x Fox / Legacy / Unified, plugin snapshots): Fox's ambient 1.45-3.74x the reference within 40 m; ours 0.15-0.56 (too dark); beyond 40 m all near 1. Split of ours (spot 1): the screen-space AO / GI on top change it by 5-15 %, the voxel band's factor R was 0.27-0.34 where the reference asks 0.48-0.60. Decision: replay the near-field pass offline. Snapshots now also save the density volume, the lit grid, the pass's parameters / scene constants and outputs; `tests/emu/nf_emu.cpp` replays `voxel_nf_cs.hlsl` on them (VERIFIED: matches the game's own output to 0.05 %); `tools/nf_compare.py` scores R and its parts (sky seen T, bounce H) against the reference. Measured: cones saw ~4x too little sky and up close brought back ~10x too much bounce (self-hits on the dilated voxels around the surface). Knobs added (`NF_START`, `NF_DCUT`, `NF_ABSORB`, `NF_HIT_GAIN`), swept on 2 snapshots, checked on 2 held out: **R error 1.37 -> 0.47 on the held-out pair** (0.59 -> 0.20 on the tuning pair); new defaults start 3 cells out, density < 0.3 empty, absorption 1.0, hit gain 0.75. Open: hit gain is a correction (lit voxels read too bright: find why), one held-out scene still 1.5-1.9 beyond 40 m.

**Soft sun shadow fix (human, snapshot 20261011_215531: tree penumbra "like a negative" over Snake / tripod shadows):** the two-layer path's wide far layer skipped texels whose stored blocker was a near caster, so it read them as open sun and brightened around near shadows. Now the far layer counts every blocker and the layers combine by min. Sun emulator on materials-frame3483 (no near / far overlap): unchanged (0 pixels differ); the bug spot itself needs the in-game check (snapshots do not save the shadow atlas).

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

### Amendment 2026-10-09 (9) — the fine ripples become Airy waves (after Jeschke & Wojtan 2023)

Human: asked whether the paper applies, then "go ahead". `river_ripple_cs.hlsl` now holds the surface height and its velocity potential, carried by the current and given the legs' sources as before, then FFT (`river_ripple_fft_cs.hlsl`, 512-point, rows / columns, forward / inverse), a rotation by omega dt per wave number with the full dispersion relation (gravity, surface tension, tanh of a 0.3 m depth), damping 0.2 /s + 1.5e-4 k^2, inverse FFT, dry cells still, a 1.3 m sponge at the window's edge (the FFT is periodic like the toroidal window). The two-speed layers of amendment 8 are gone. Not taken from the paper: its bulk shallow-water solver and the decomposition (our current is Fox's flow solved around obstacles; a live solver in a moving window of an open river is a separate project), and its depth sampling (ripples are deep-water waves at river depths).

### Amendment 2026-10-12 (11) — wet banks: ground, rocks and roots dark and glossy above the river

Human 2026-10-12: performance last, visual improvements now (water review item C). River banks and rocks in RDR2-class rivers are soaked for a band above the waterline. Decision: `river_wet_cs.hlsl` turns last frame's river v3 solution (surface = bed + depth, speed, foam, wave activity) into a wet-line map of 256 x 256 cells of 0.25 m round the camera, the addressing of the sea's wet line, so the lighting combine already samples it at t21 (`water_wet_srv` returns it while a river and no sea is in view). Per cell: the highest the water reaches within 1.25 m (7 cm along calm water, + up to 12 cm at fast water, + 45 cm x foam where the current hits a rock, + 30 cm x a wader's wave activity), falling off with the square of the distance from the water; splashes dry at `wet_dry_speed`; the river surface under it is kept so the bed under the water is left to Fox. In the combine (`water_caustics.hlsli` `RiverWetBanks`, called by `WaterlineWeathering` when no sea is in view): soaked up to the wet top (ragged edge, +-2 cm), damp at 45 % for 25 cm above it; soaked = albedo x 0.58 with a 25 % saturation lift, specular x 2.5. `[water] river3_wet` (1, menu "Wet banks and rocks"). The map is 4 channels now (the sea's R32F reads `.x`).

Verified offline: `tests/emu/run_river_wet.bat` (new export `river_africa_walking_combine`: sun pass 14308, combine 14393, river draws; the river solver dump of the same capture): the effect only darkens (99.8 % of changed pixels), 6.4 % of the frame changes with the water hidden (banks, the rock's base, the grass edge), 0.3 % with it drawn (this reach is flat and wide); wet top median 11 cm above the surface. The combine compiles about 2 s slower (same load: 65 vs 67 s; that combine already takes ~40 s alone, lighting-side). UNVERIFIED in game.

### Amendment 2026-10-12 (12) — eddies behind rocks

Water review visual item F. Behind an obstacle the solver gives dead water (its wake term), so the flow-following ripples and the foam simply stopped there; real water swirls. Decision (`river_common.hlsli`): a swirl velocity = the curl of a smooth two-octave noise stream function (divergence free: moves ripples and foam around without piling them up), drifting downstream at half the free stream and slowly evolving, scaled by the wake `(1 - |v| / |authored|)^2` (only where the authored flow exceeds ~0.3 m/s) and by the free-stream speed (up to 0.45 x). It is added to the solved velocity in the surface shader's flow-following ripples (authored flow read from the geometry map, now bound at t18) and in the foam advection, where foam also lingers up to 2.5 x longer in the wake. `[water] river3_eddies` (1, menu "Eddies behind rocks"; r10.w). Debug view `MGSVCS_R3_EDDY_DEBUG` (r = swirl speed, g = wake, b = flow-following weight).

Verified offline: port checks unchanged; on the Africa walking dump the swirl is non-zero on 49 % of the river pixels in view (behind the boulders, the slack water along the banks, behind Snake); the still frame changes on 11.6 % of the pixels (max 59/255), the swirl itself is motion, to be judged in game. The river surface shader compiles in 5 s (was 1 s). UNVERIFIED in game.

### Amendment 2026-10-12 (13) — the foot of a waterfall churns white

Water review visual item D (human 2026-10-12 picked waterfalls). Recon (`captures/emu/water_river_afegan`): the Afghanistan fall is part of a river surface mesh (Fox's `ac5c`, EID 35752, with Fox's whitewater layer `e6fc` on the same mesh, 35816): flat top at 295.6 m, lip 291.3-291.5 m, a vertical section (normal y -0.02) from 291.3 down to 284.6 m, under the pool surface at 287.0 m. The flow-map pass drops steep triangles, so the river map holds the upper river and the pool at their own heights, a cell or two apart; the vertical section projects to slivers of ~1.6 cells from above, too thin to rasterise reliably. Decision: the plunge is found in the river grid itself (`river_common.hlsli` `R3Plunge`): a water cell whose surface (bed + depth) lies more than 0.8 m below another water cell within 1 m is at the foot of a fall (strength 0..1 up to a 4 m drop). The foam pass adds 3 x that as a foam source (Fox's own whitewater material shows it, `river3_whitewater`; the wet banks and the eddies carry it on), the wave pass kicks the pool's vertical speed with evolving ~0.7 m noise blobs (churn, rings running out; also activity for the foam). `[water] river3_plunge` (1, menu "Waterfall foot"; r12.x, the river constants grow to 52 floats). The falling sheet keeps Fox's look (its exact port `river3_whitewater_ps.hlsl` stays unused) and Fox's own mist stays (river spray is off by default).

Verified offline (synthetic weir, no capture of a fall has a river dump): the Africa dump with its bed raised 3 m on one side of a line (`EMU_R3_STEP`, `WAVE_STEP`): foam at the foot 0.8 (0 without the weir), fading over ~6 m downstream, unchanged elsewhere; waves at the foot mean 6 mm, peak 11 cm, zero 8 m away, finite; the wader wave test, the solver test, the ripple test and the three port checks are unchanged. UNVERIFIED in game (Afghanistan falls, Africa waterfall).

### Amendment 2026-10-12 (14) — the river back to its 9 October state

Human 2026-10-12: the water no longer piles up and dips at rocks ("the RDR2 / Crimson Desert behaviour"); asked for the river as on 9 October. Done: the river shaders (`river3_surface_ps.hlsl`, `river_foam_cs.hlsl`, `river_wave_cs.hlsl`, `river_common.hlsli`, `river_constants.hlsli`) are the 9a885f6 versions again (the lighting session's uncommitted voxel-reflection lines in the surface shader are kept in the working tree); today's river features are off and out of the menu / INI / deploy list: the river shadow filter (amendment 10; the sea keeps it), wet banks (11), eddies (12), waterfall foot (13): their code stays in the commits 9266476, 0d85732, 5eb2102 and the wet pass file. Kept: the shader cache, lazy loading, the GPU timing, the deploy fix (river sliders survive deploys), the `river v3 obstacle test` log line. Port checks, solver, wave and ripple tests PASS. Note: the log shows rock detection at zero from the 11 Oct builds, before today's work; if the effect is still missing, that line will say why.

### Amendment 2026-10-12 (15) — standing waves at rocks

Human 2026-10-12, after the restore: river improvements 1 and 2 ("do 1 and 2"); the rule from the regression is kept: one change at a time, each with its own switch, A/B at the same rock. Water running past a rock leaves a pattern that stands still in the world: a V of crests opening downstream and a hump just behind the rock (a crest stands still because it moves upstream through the water as fast as the water carries it down). Decision: `river_stand_cs.hlsl` turns every rock cell (of a rock of at least 3 cells: lone cells are mostly heightmap offsets and cross-hatched the whole river) with water faster than 0.4 m/s beside it into an emitter (at most 1024). Free stream = the authored flow of its fastest water neighbour, Froude number from that cell's depth; wedge = Mach angle above Fr 1.05, else the Kelvin 19.47 degrees; crest spacing 2 pi H (shallow) or 2 pi v^2 sin^2(theta) / g, clamped to 1-4 m (4 fine cells per crest; shorter crests are the fine ripples' job); height 0.35 v^2 / 2g up to 8 cm, times rock size / 8 cells; a train of ~6 crests, 2-8 m (`river_stand.hlsli`). Each emitter lays its pattern on the 0.25 m fine grid; the emitters of one rock are AVERAGED where they overlap (weighted by their envelopes), not summed: coherent copies 0.5 m apart interfere into noise. `river_surf_cs.hlsl` differentiates the result with the waves' Sobel kernel and adds it x r10.w to the surface tilt; the surface shader only reads the tilt map when r10.w > 0 as well. Switch `[water] river3_standing_waves` (0-6, default 2; 0 = the passes do not run), menu Water > Rivers.

Verified offline (Africa walking dump, `EMU_R3_STAND`, emulator dump `emu_<cap>_stand.i32`): 323 rock cells emit; the top view shows the V trains opening downstream; heights -4.7 to +6.0 cm; gain 1 changes 33 k pixels (max 44 / 255), gain 4 makes crest bands read between the far rocks. This river runs at ~1 m/s, where the physics gives ~2 cm waves: faint by design; rapids (Afghanistan, ~4 m/s) reach the 8 cm cap. Off = pixel-identical to the 9 October frame; port checks PASS. Found on the way: `run_river3_surface.bat` drew its v3 frame with the whitewater port left set by the check before it (a black frame); fixed. Not verified in game.

### Amendment 2026-10-12 (16) — ripples stretched along fast water, no river-wide pulse

The flow-following ripples (amendment 2) are Fox's round ripple texture dragged by the current, with one two-phase cycle (2 s) for the whole river. Decision, in `river3_surface_ps.hlsl`, two switches. (a) `river3_flow_stretch` (r12.x, 0-3, default 1): the pattern is stretched along the current by up to 1 + 1.5 r12.x at 2.5 m/s (round below 0.1 m/s) and its slope along the flow divided by the same factor (a stretched bump is less steep). One axis for the whole river would warp the pattern where the river turns (the coordinates run to tens of uv units), so this is directional flow: 3 m world cells, each stretched about its own centre along its own current, the four nearest blended bilinearly; the texture is sampled with gradients stretched the same way (hardware derivatives jump at cell borders and drew thin seams of the wrong mip level). Cost: 16 normal-map fetches instead of 4. (b) `river3_flow_phase` (r12.y, 0-1, default 1): the cycle time is offset by smooth value noise over ~16 m, so each part of the river renews its pattern at its own time. Debug define `MGSVCS_R3_FLOW_DEBUG`: 1 = ripple relief, 2 = solved flow direction. Emulator: `EMU_R3_STRETCH`, `EMU_R3_PHASE` (default 0).

Verified offline: off = pixel-identical to the 9 October frame, port checks PASS; the relief view shows the streaks running along the solved flow (toward the vanishing point on the Africa frame), no seams after the explicit gradients; phase: no seams or warping in a still frame. A measure over one cycle (8 frames 0.25 s apart) shows no global contrast change either way (spread 0.6 vs 0.8 on 27.5): whether the pulse is gone is a matter of motion, to be judged in game. Not verified in game.

### Amendment 2026-10-12 (17) — the river's sun shadow filtered like the ground again

Human 2026-10-12: "fix the shadows on the water". Amendment 10 (the water takes the sun pass's own shadow filter and settings, so a shadow edge continues from the bank onto the water) was removed from the river with the 9 October restore (amendment 14); the plugin still bound the settings at b9 but the restored shader no longer read them. Now back in `river3_surface_ps.hlsl` (the same two hunks as a4330a4), behind its own switch `[water] river3_soft_shadow` (default 1; 0 = nothing at b9 = Fox's single tap), menu Water > Rivers. Verified offline: port checks PASS (b9 unbound = Fox's tap), shadow runs restored in `run_river3_surface.bat` (Afghanistan pool: 0.47 % of river pixels change with the soft filter, penumbra 12.8 % -> 13.0 %, mean unchanged), the v3 frame unchanged. Not verified in game.

### Amendment 2026-10-12 (18) — wakes: the V behind rocks and legs out of a wave simulation

Human 2026-10-12, after amendments 15 and 16 were turned off: likes the idea of the V at Snake and the rocks, but the painted pattern did not look good; the old water looked better because the flow seemed to adapt to the obstacles. Decision: `river_wake_cs.hlsl`, a second wave field on the fine grid (512^2 x 0.25 m, ping-pong R16G16_FLOAT), (a) carried by the FULL solved current (semi-Lagrangian with clamped Catmull-Rom: bilinear blurred the V by ~1.4 m over its length since each frame moves the field ~1/15 of a cell), so it bends round obstacles with the flow; (b) slow waves h_tt = c_w^2 lap(h), c_w = r12.w (0.35 m/s, the speed of the short waves that draw a real river V), reflecting at banks and obstacles, damped over ~5 s; (c) every water cell beside a rock is held at A x facing, A = v^2 / 2g up to 8 cm, facing = cos(current, direction to the rock): raised where the current hits the rock, lowered in its lee (a pressure dipole; a raise-only source built a plateau behind every rock), and every contact cell of a leg (the wave pass's waterline contact map) at max(A, 1 cm), so a walking body in still water leaves a V too. Where the current is faster than c_w the disturbance is swept into two ridges at the Mach angle asin(c_w / v) (~20 degrees at 1 m/s). `river_surf_cs.hlsl` adds its Sobel slope x r12.z. Switches `[water] river3_v_wakes` (gain, default 6, 0 = off and the pass does not run) and `river3_v_wake_speed` (0.1-1.5 m/s), menu Water > Rivers. (`river3_wake` was taken: the solver's dead water.)

Verified offline (Africa walking dump, 600 steps = 10 s, `EMU_R3_WAKE`, dump `emu_<cap>_wake.f16x2`): a thin V opens downstream from every rock, crest and trough, heights -2.6 to +3.3 cm at the rocks, a few mm 2 m out; frame: gain 4 changes 42 k pixels, gain 8 75 k (the near rock's V shows as two diagonal lines); off = pixel-identical, port and shadow checks PASS. Legs are not in the capture (no contact map offline). Not verified in game.

### Amendment 2026-10-16 (19) — the river MODELS: Fox's second river shader ported, river v3 on it too

Human 2026-10-16, captures `africa_water.rdc` / `africa_water_shooting.rdc`: "that water is not being affected by our water system". Confirmed (`analysis/frames/rdc_water_africa_water*.txt`, the session's log): the water there is Fox's river-MODEL shader `Prim_TppRiverModelShHnmRpl` (PS f108564bdf3ece9c; a7f926bb5a2ec8a6 is the same code, other debug line numbers; VS 1873e63ed65651bb / 9883214591bdf719), 35 pieces drawn into the half-resolution targets; river v3, the river map and the caustics only knew the tiled river (VS 92210d17, PS ac5c), so none of them ran there. The model shader is the tiled river's shading without the second material (no second texture or mask; t4 = ripples), material rows [1] transparency / depth blend / reflection / distortion, [2] shadow rate / ripple power / shifts, [3] normal uv scales, cubemap intensity, oil, [4] weather colour; a cubemap intensity branch (> 1.1: the picture as it is) and the oil fringes on the reflection; inputs without the second uv (TBN in TEXCOORD5..7); a second, soft-blend target against the second depth layer. Its vertex format and world-space positions equal the tiled river's (normals / tangents in object space, rotated by cVSObject rows 4..6). Decision: `river3_surface_ps.hlsl` gets `MGSVCS_RIVER_MODEL` (one file: every v3 change applies to both kinds); `water_river_flow_vs/ps.hlsl` and `river_scroll_rec_cs.hlsl` get model variants (rotated normals; scales from row 3 and the material slot hashed from rows that exist); the plugin captures the model VS / PS and routes their pieces through the same path as the tiled river (frame start, river map, our port at the main view; no tessellation, no debug overlay). Switch `[water] river3_model_rivers` (default 1), menu Water > Rivers.

Verified offline (export `captures/emu/africa_water`, EIDs 14580-14878; `run_river3_surface.bat`): the port reproduces Fox's frame within 1/255 on both outputs (the emulator gained `EMU_RT1`: a second target), the in-game build (v3 compiled in, nothing to add) too; the water changes 329 k of 518 k pixels of the target and a 1.3 x reflection fails the check (the check has teeth). Tiled-river port checks and the shadow check unchanged (exports re-made after the temp clean-up). Found on the way: our tiled-river port never wrote Fox's second target (SV_Target1); its check compares the first only. Not verified in game.

### Amendment 2026-10-16 (20) — plants in the water are soft

Human 2026-10-16, after testing amendment 19: "the plants shouldn't produce ripples, and should produce less foam since they are not a hard obstacle". Cause: the obstacle pass (`river_sim_cs.hlsl` obs_main) takes every depth pixel standing out of the terrain near the surface as a prop: grass, reeds and foliage marked the waterline (waves, bow, 4 cm ripples) and, after a few seconds, became OBSTACLE cells (impact foam, spray, the V wake, standing waves, the flow deflected). Decision: obs_main reads Fox's G-buffer material index at the pixel (the "specular" target the sun pass binds at t1, z = index / 255; index 43 = grass / foliage, `analysis/materials.md`); a plant pixel is skipped for the waterline contact, the ripple contact and the obstacle map, and marks a per-frame plant map instead (256^2, cleared each frame); `river_foam_cs.hlsl` adds a weak source where the current runs through plants (saturate(speed / 1.5) x r13.y, a rock face is 0.9 x its impact term). Switches `[water] river3_soft_plants` (1; 0 = plants count as rocks, as before) and `river3_plant_foam` (0.3), menu Water > Rivers. Log line `river v3 plants (5 s)`: plant pixels over the river and those standing in the water (0 / 0 near reeds would mean the G-buffer target no longer holds the index when the water draws). Constants grew to r13 (56 floats). Not testable offline (the emulator has no obstacle pass); river tests unchanged (8 PASS). Not verified in game.

### Amendment 2026-10-16 (21) — bullets, grenades and rain hitting the river

Human 2026-10-16: "Bullets and rain hitting the water". Recon (`africa_water_shooting.rdc`): a bullet's splash is Fox's `Primitive_Liquid2Final` particle (PS e519156fc19a1d55, another build of 8b4c..., 10 quads per volley, one 960 x 540 target, view in cPSScene rows 8..10, cPSSystem row 1 = target size); `LiqSprt2Final` (31f6..., another build of 433e...) is the steady spray at rocks and falls and is left alone. Bullets: right after each Liquid2Final draw over a river, the plugin draws the same particles again with `water_hit_ps.hlsl` (no colour, Fox's depth test): each splash pixel within 1.2 m of the river surface (river map) marks a 0.25 m and a 4 cm hit grid; `river_hits_cs.hlsl` folds them into the next frame's waterline contact maps, which the wave field and the fine ripples already turn into waves, rings and a little foam (a contact that arrives and leaves). Rain: while Fox's rain combine is drawn (level fades over ~3 s) each 4 cm cell of the fine-ripple field draws drops (25 per m^2 per second at strength 1) shaped as a crater with a crown of the same water (a dip alone made the mean level sink); ring at 4 mm. Switches `[water] river3_bullet_hits` (0) and `river3_rain_ripples` (0..4, 0) - new layers, off until tried; log line `river v3 hits (5 s)`. Verified offline: the ripple test's new rain case (finite, RMS 0.6 mm, rings on two thirds of the cells; 3 x 3 / 400 per m^2 looked like noise, 5 x 5 at 15-25 reads as rings); the marker's maths checked against the capture's splash constants (eye from rows 8..10 = m_eyepos). Not verified in game; the sea keeps its own rain ripples and Fox's splashes.

### Amendment 2026-10-16 (22) — region looks: each map's river water

Human 2026-10-16: "region looks". The river shows its bed as it is at any depth; real water absorbs (clear mountain water red first, silty / tannic water blue first) and its silt scatters light back. Decision, in `river3_surface_ps.hlsl` (both kinds): the scene copy seen through the water is attenuated over the view ray's path to the bed (scene depth - water depth, capped at 15 m, x strength) and gains back-scattered light (scatter colour x the light the surface gets x (1 - e^(-turbidity path))): Afghanistan clear and cold (absorption 0.35 / 0.09 / 0.06 per m, scatter (0.03, 0.08, 0.09), turbidity 0.12), Africa silty and warm (0.25 / 0.35 / 0.60, (0.20, 0.15, 0.08), 0.8). The map comes from Fox's terrain height scale (566.6 m Afghanistan, 266.3 m Africa; log `river v3 region`). Switch `[water] river3_region_look` (0, a new layer) and `river3_region_afghanistan` / `_africa` amounts (1). Constants grew to r15 (64 floats). Verified offline: emulator `EMU_R3_REGION` on the Africa frame (browner, the bed fading in silt / cooler, the bed clear), off = pixel-identical. Not verified in game.

### Amendment 2026-10-16 (23) — the water menu: approved core, new layers to try one at a time, an end-user Rivers row

Human 2026-10-16: "fix/improve the menu". Developer tools, Water > Rivers: the core the human approved (flow follow, deformation, ripples, fine ripples, reflections, Fox's whitewater) first; then "New layers: try them one at a time" with every change not yet confirmed in game (shadows like the ground, river models, soft plants, wakes, bullets / rain, region look, the caustics' four sync switches, moved from Water > Caustics) and a button "Turn all new layers off (the last look you approved)" (`water_new_layers_off`: the 9 October river, the caustics' old pattern with the boost; feedback "one layer at a time"); then Tuning and the Archived experiments (standing waves, the flow look), collapsed. Every control kept (120 labels before and after). End-user WATER page: a Rivers row (GAME / IMPROVED = river v3 off / on, saved to `[water] river3_enable`), the part of the river work the human approved; the rest stays in the developer tools until confirmed. Preview: `tests/emu/run_ui_emu.bat` (it currently needs stand-ins for other sessions' hair / depth-of-field names).

### Amendment 2026-10-24 (36) — developer tools > Water: obsolete rows hidden

Human 2026-10-24: "cleanup the dev menu first, there's a lot of older stuff that we no longer need there" (chose: hide behind a switch; the Water section only). The archived group and the rows that no longer apply - the water's RT R1 row (ray tracing archived 2026-10-23, ADR-0060), the Fox's-look extras (region look, reflection chain and its tuning: our look always does both), the parked river spray and vertex displacement - are drawn only while "Show archived water settings" is ticked (off at every launch). Code and INI keys unchanged; 145 water controls before and after (c01d898).

### Amendment 2026-10-25 (40) — the rivers' voxel reflections cut to where they show

In-game cost test (amendment 39), human's run 2026-10-25, two runs agreeing: river surface 5.8-6.0 ms per frame (46 draws); off in turn saves: voxel reflections 2.4-2.7 ms, screen march 1.0-1.7, blocked-ray test 0.7-1.4, soft sun shadow 0.5-0.8, fine ripples / rafts / mud ~0. The voxel march (VxWaterReflect) has no empty-space skipping: every ray took up to 40 small steps (a fraction of a voxel, widening with the cone) through open air. Decision for the rivers (our look; the sea and Fox's look keep 40 steps / 60-120 m): only where the smooth surface mirrors more than ~4 % (faded in to 5 %, `WReflIn.voxScale`), at most 24 steps (`voxSteps`, VxWaterReflect's new maxSteps) out to 40 m, cone 0.10 (was 0.05: longer strides; it is the blurry answer behind the screen's). Not measurable offline (no voxel world in the emulator); the cost test in game gives the new split. Not verified in game.

### Amendment 2026-10-24 (39) — the river surface's cost: measured, two cheap cuts, an in-game cost test

Human 2026-10-24: "the river surface costs ~8 ms, can we optimize it?" (log: "river v3 gpu ... surface draws" 6-11 ms per frame, ~39 draws, our look). Measured first: the frame emulator times our swapped river draws on the GPU (`EMU_GPU_TIME=<repeats>`, with a ~1.5 s warm-up: the laptop GPU idles at 210 MHz and short bursts gave 0.8-5 ms for the same shader) and counts their pixels; `MGSVCS_R3_COST` (bits, emulator only, 0 = nothing changes) compiles one part out at a time. africa_water, our look, soft shadow, mud, rafts, ripples, Africa water: 0.80 ms at 960 x 540 (0.63 of the frame, no overdraw: ~5.7 ms at 2560 x 1440). Each part's share: the reflection chain 46 % (screen-space march 25 %, blocked-ray test 19 %), soft sun shadow 12 %, foam lace + rafts 7 %, in-water shadow taps 4 %, fine ripples 2 %, sky map 1 %; all of them out 0.09 ms. Decisions (no visible change on the capture: 0 px changed, then 2 px of rounding): (1) where the smooth surface mirrors under ~2.5 % (looking down at the water) our look skips the screen march and the blocked-ray test, the march's answer fading in up to 4 % (`WReflIn.ssrScale`); (2) the blocked-ray test runs only where the screen did not fully answer; (3) its walk steps the shadow position linearly (the sun's shadow projection is orthographic, row 3 = (0, 0, 0, 1), VERIFIED in the capture) instead of two full transforms per step: 0.798 -> 0.768 ms on this view (seen at a low angle, where (1) does not apply). The emulator cannot see the voxel reflections (t40 / t41 bound in game: `[voxel_gi] rt_refl`, `water_refl`), the game's real coverage or its shadows, so a developer-tools button (Water: "Measure the river's cost") times the surface draws in game for 2.5 s per phase with one part off each (voxel reflections, blocked-ray test, screen march via r21.z, soft shadow, fine ripples, rafts + mud) and logs the table (`river cost test`). The next cut is chosen from that table. Not verified in game.

### Amendment 2026-10-24 (38) — no bullet marks while it rains (rain was clouding every river with mud)

Human 2026-10-24 (screenshot in rain: the whole river under a light brown cloud, a clear patch round Snake): "could it have to do with rain hitting the river and mud showing up, or is it more complex?". Log: "river v3 hits" jumped from ~100 splash draws per 5 s (shots) to ~4500 (~900 a second) as soon as it rained (VERIFIED). Cause: Fox draws its raindrop splashes with the same Liquid2Final shader as a shot's, so the hit marker (amendment 21) marked every drop as a bullet: contact in the wave field over the whole river, its waves stirred the mud (amendment 34: source = wave activity) everywhere, plus craters. Decision: `river3_hits_after_splash` does nothing while the rain level is above 0.02 (the per-pixel rain rings of amendment 37 dot the water then anyway); the menu help says so. Not verified in game.

### Amendment 2026-10-24 (37) — in-water shadow volume, one ring per shot, per-pixel rain rings, murkier Africa water, mud approved

Human 2026-10-24 (screenshot of a calm Africa lake with our look): "fix double shadow issue"; "when I took a single shot at water, it shows several ripples, instead of just one where the shot hit"; "does water refraction happen?" (yes: our look refracts the bed by the surface tilt x up to 2 m of depth; Fox's look its own screen distortion); "on africa lakes, the still water is mostly transparent, does it make sense?"; "the ripples from rain should be way smaller and can be seen from further away"; "Mud stirred up when wading (make it 0.10)".
- Double shadow (VERIFIED in the frame emulator, africa_water, old shader: a sharp copy of Snake's shadow at the surface over the bed's soft one, strongest in murky water): our look lit the water's in-scattered light with the sun shadow at the SURFACE, so the silt drew a surface shadow on top of the bed's own (seen through the water, shifted along the sun). Now four taps of Fox's map from the surface to the refracted bed point, with Fox's distance correction and the terrain's shadow (ADR-0056 V1): one shadow volume, soft where it reaches down.
- One ring per shot: a splash covered several 1 m buckets and drifted into new ones, each ringing. A bucket rings only if it leads its splash (most pixels within 2 buckets, none of them splashing the frame before), at the centre of the splash's pixels (river_ripple_cs ImpactDip). Ripple test case "splash over 3 buckets": PASS (round 0.91 / 0.85 about the centre), the old code FAILS (0.23 / 0.32).
- Rain rings per pixel (river3_surface_ps R3RainRings, r21; R3_CB_FLOATS 88): 25 cm cells in two layers, at most one drop per cell per 0.5 s period (rate x area x period), a ring running out at 0.26 m/s to ~12 cm in 0.45 s, three crests 1.5 cm apart; where the crests are under the pixels they merge into one ring ~2.5 px wide, fading only once the whole ring is under ~1.5 px. The drops no longer fall into the ripple simulation (their 5 x 5-cell craters were ~40 cm rings, none past ~18 m; `[water] river3_rain_sim = 1` brings that back). Emulator: visible as fine sparkle at 15-60 m in the 960 x 540 capture; the look in game is untested.
- Africa water: 1.4 -> ~3.5 per metre (absorption 0.60 / 0.90 / 1.60, turbidity 2.5; savanna ponds are silty / tannic, seeing 0.3-0.6 m deep); the Africa amount slider scales it.
- Mud approved at 0.10: default and INI, in the approved core (no longer in the new-layers off button).
Compile: river look variant 6.2 -> 7.7 s (the rain and volume loops are not unrolled; unrolled they took 12 s). Not verified in game.

### Amendment 2026-10-19 (35) — ray-traced reflections from the water (RT stage R1 for the sea and the rivers; NOW TESTING)

Human 2026-10-19, relayed by the lighting session: "Apply r1 to the water". The user saw only screen-space reflections on the Mother Base sea with R1 on.

Why the water got nothing: R1's rays (lighting session, ADR-0044 / ADR-0042) start from the depth buffer right after Fox's ambient upsample (`rt_prep_cs.hlsl`), and only G-buffer pixels are marked reflective (`rt_rad_cs.hlsl`). The sea and the rivers are drawn later, so no water pixel was ever a ray origin, and link 2 of `water_reflect.hlsli` ("hardware rays: reserved") stayed empty.

**Decision** (`[water] rt_reflections`, 0 = off; developer tools > Water > "NOW TESTING: ray-traced reflections from the water"; works only while the RT test runs):
1. **Water origins.**
   - The river (chain and look variants) and the sea leave their surface for the NEXT ray pass, from the main view only.
   - The writer is `water_reflect.hlsli WRtWaterWrite`, into UAV u6. Only the half-res cell's sample pixel (2q + 1, as `rt_prep_cs` samples) writes: absolute world position, the octahedral normal that mirrors the view into the reflected ray (12 + 12 bits), roughness 0.12 (7 bits), a water bit.
   - Storage: a private R32G32B32A32_UINT texture per ray slot (`mgsvcs_rt_water.h`). The frame whose prep filled the slot writes it; it is cleared when the slot is reused (`rt_water_prep` from `rt_prep`) and copied into one shared texture at the hand-over (`rt_water_kick` from `rt_kick`, the radiance's frame rule).
   - D3D12 copies it into a buffer (`rt_water_copy12`); the ray pass reads it at t7.
2. **Rays** (`rt_water_refl.hlsli`, included by `rt_vis_cs.hlsl` before main).
   - Where a cell has water, its R1 reflection ray starts from the water point instead of the bed: `ReflRayDir` about the water's normal, the plane y-up as geometric normal. Also over sky pixels (the far sea), before the sky early-out.
   - The answer goes into R1's lamp zw with a negative a: -2 hit (rgb = the light of the surface, on screen or in the light memory), -3 open sky, -1 unknown surface. R1's resolve takes only a > 0.5, so it ignores water rays; the denoiser copies zw through.
   - The bed under the water gives up its own R1 ray.
3. **Reading** (`WRtWaterRead`, link 2 of the chain, after screen space, for both looks and the sea).
   - The water point is projected with the traced frame's camera (the extra row of `g_rtShowPosSrv`, E = `g_rtShowE`). The 3 x 3 half-res cells round it that carry a WATER ray are weighted by distance, so a rock or a leg in front then cannot lend its own reflection.
   - Hits give their light (HDR; the river's soft shoulder, as the voxel link). Open sky gives the caller's sky in full, unblocked. Unanswered rays fall through to voxel world and sky as before.
   - Ray hits count as geometry for the sun-glint test (links.y); their open sky raises the sky visibility.
   - The answer is 2-3 frames old.
4. **Bindings:** t29 lamp output, t30 positions, b10 cRtWater (E, valid, grid size, write flag, roughness). b10 is always bound in the chain variants, zeros when off.
5. **Hooks in the lighting session's files**, announced to it before writing and marked "water session hook":
   - `rt_vis_cs.hlsl`: the include; `RtWaterRefl` before the sky early-out (its zw in that branch); `refl = wRefl` before the lamp write.
   - `mgsvcs_rt.h`: the include; `rt_water_init` in `rt_init`; root parameter 11 = SRV t7; `rt_water_kick`; `rt_water_copy12`; `SetComputeRootShaderResourceView(11)`; `rt_water_prep`.
   - These sit on the lighting session's uncommitted R1 code (the `refl` variable), so they are committed after R1 lands.
6. **Gating** (the lighting session's review, 2026-10-19: without it the water rays would mostly answer "unknown" whenever the G-buffer R1 is off):
   - `rt_radiance` also runs for the water rays (the on-screen hit light, g_rad).
   - Root constant [14] is a bit mask: bit 0 the G-buffer's R1 rays (`g_rtRefl`), bit 1 the water rays. The light-memory write keeps "nonzero"; the G-buffer ray block takes bit 0, `RtWaterRefl` bit 1, so stale water origins are never traced with the switch off.
   - The ray pass runs only while `g_rtLive` (Global illumination: RAY TRACED, or the RT test); the switch's note says so, with the limits: reflected surfaces show their diffuse light only, never-seen surfaces give no answer, the answer is about 2 frames old.

**Verified offline:**
- `tests/rt/run_rt_water_read.bat` (synthetic traced frame built the way `rt_prep_cs` writes one):
  - Water points read their own cell's colour (mean error 0.0001, max 0.0002, 1400 points).
  - The G-buffer's own R1 cells are never read as water (0 of 36).
  - The sky share mixes next to sky columns (140 of 140).
  - The write side round-trips: positions exact, normals within 0.05 degrees, roughness and the water bit right.
- dxc cs_6_5 compiles `rt_vis_cs.hlsl`. fxc /WX compiles all river variants (look up to 6.5 s) and the sea (near 5.5 s, far 2.9 s: +1.3 / +0.8 s from the chain's new link). The plugin builds /W3 /WX.
- `tests/emu/run_river_look.bat`: unchanged with no ray results bound (rings 13.6 %, brightness 113.1, reflection spread 27.7), 0 pixels outside the water.

Not tested offline: the ray pass itself with water origins (no DXR harness of `rt_vis_cs`). Cost: one ray per half-res cell under water while the switch is on (HYPOTHESIS: ~10-20 % of R1's ray time where water fills the view). In game: UNVERIFIED.

**Follow-up 2026-10-20: the water follows R1.** Human, after the deploy: "the reflections still are screenspaced". Cause (the session's log, the deployed INI): the water's own switch was never on. `[water] rt_reflections` was 0, while `[lighting] ray_reflections` (R1) was 1 and the ray pass ran at Mother Base (87k triangles); no `RT water rays (10 s)` line was logged.
- Decision: the water takes part whenever R1 is on. `water_rt_on()` = `rt_reflections && g_rtRefl`, and it gates the origins, the reading, bit 1 of root constant [14] and the log line.
- `rt_reflections` default 1, now an opt-out (untick it to keep the water on screen space only). The menu line shows the state.
- Since the water now needs R1, the extra `rt_radiance` condition (point 6) was redundant and was taken back out of the lighting session's file.
- Water > New layers off still turns it off.
- Plugin /W3 /WX builds. No shader change. Deployed 2026-10-20, and the deployed INI was set by hand to rt_reflections 1, river3_wet 1.0 and river3_v_wakes 0.5. In game: UNVERIFIED.

### Amendment 2026-10-19 (34) — mud stirred up from the bed (a new layer)

Human 2026-10-19: "Also add the mud effect you suggested on calmer water" (item 4 of the list toward RDR2 / Crimson Desert rivers: "walking, a horse or D-Walker crossing shallow water stirs up a brown cloud that drifts downstream and settles").

**Decision** (`river_mud_cs.hlsl`, `river_mud.hlsli`, `river3_surface_ps.hlsl` both looks; `[water] river3_mud` 0 = off, a new layer; `river3_mud_settle` 30 s; developer tools > Water > Rivers > New layers; constants r19-r20, 84 floats):
1. **Where mud comes from:** the wave field's activity (`river_wave_cs.hlsl`: contact arriving and leaving = legs, hooves and wheels moving; the current pushing on what stands in it). It counts only in shallow water (full below 0.7 m, none past 1.6 m, where nothing touches the bed). It comes in puffs (random per cell and frame), scaled by the map's bed: Africa 1 (mud), Afghanistan 0.5 (gravel), unknown 0.75.
2. **How it moves:** a concentration on the wave field's own grid (512 x 512 cells of 0.25 m, toroidal, the same window).
   - Carried by the current with its eddies, using MacCormack advection (a forward step corrected by stepping back, clamped to the cells it came from). It keeps the cloud's shape instead of blurring it the way plain semi-Lagrangian steps do.
   - Mixed: D = 0.004 + 0.02 x speed m^2/s.
   - Settles back to the bed over `mud_settle` in 0.4 m of water (0.5-2.5 x that with depth). Nothing over banks or rocks.
   - Result: in calm water the cloud hangs round the walker and slowly spreads; a current draws it out into a plume that breaks into puffs.
3. **Drawn in the water, under the reflection:**
   - Our look adds the mud to its light under the surface: it absorbs and scatters along the view path (6 per unit of concentration per metre), in-scattering in the map's silt colour, weighted against the water's own scattering. Silt colours: Africa (0.30, 0.24, 0.16), Afghanistan (0.28, 0.27, 0.23), unknown (0.29, 0.25, 0.19). It hides the bed, takes the sun shadow (turbid water shows shadows), and leaves the reflection and the sun highlight above it.
   - Fox's look: the transmitted part (1 - Fresnel) fades into the lit silt colour by the same path rule, under the foam.
   - Billows: the 0.25 m field x swirled, contrasty integer-hashed noise of 10-40 cm (0.2-2.6 x), drifting slowly.
4. **Tuned on images:**
   - First version: orange, too saturated; smooth smudges; too faint in 20-30 cm of water looking down, at strength 2.5.
   - Fixes: greyer silt, swirled contrasty billows, strength 6.
   - On the Africa frame the silt still read milky, so the colours went darker.

**Verified offline:**
- `tests/run_mud_test.bat`: the synthetic channel with swirl, 40 s, one walker pacing in the calm water behind the groyne and one wading back and forth across the current at x = 40 m.
  - The calm cloud peaks at 3.7, with 5.8 m^2 above 0.15.
  - The crossing's plume is carried 25 m downstream (it reaches x = 65 m).
  - 4.4 % of the water is above 0.15; nothing on banks or rocks; the field stays finite.
  - Mud passes 0.02 ms per frame. Images: `captures/results/mud_*_40s.png`.
- `tests/emu/run_river_look.bat` with `EMU_R3_MUD=1` (30 clouds laid on the Africa river-model frame): the mud changes only the water, in both looks. PASS. `captures/results/emu_africa_water_mud_before_after.png`.
- fxc /WX: mud passes 0.2 s; the surface shader's variants 2.7 s / 4.1 s (unchanged by the mud). The plugin builds /WX.

In game: UNVERIFIED. HYPOTHESIS: the wave field marks horses and vehicles as it marks Snake (it reads depth contact, whoever makes it).

### Amendment 2026-10-19 (33) — travelling foam: bubble rafts carried by the current (a new layer)

Human 2026-10-19, after the list of improvements toward RDR2 / Crimson Desert rivers: "do 1 first. but don't make just a white blob for foam, need something realistic".

What was there: foam is born only where water hits something, as the human asked on 8 October (a rock or log face, a leg in a current, plants; `river_foam_cs.hlsl`). It lives on the 0.5 m grid and is capped at about 3 m of trail. A grid can only draw smooth white smudges, and semi-Lagrangian advection blurs whatever travels on it.

**Decision** (`river_foamraft_cs.hlsl`, `river_foamraft.hlsli`, `river3_surface_ps.hlsl` both looks; `[water] river3_foam_rafts` 0 = off, a new layer; `river3_foam_life` 25 s; `river3_foam_size` 1; developer tools > Water > Rivers > New layers):
1. **Same birthplaces.** `river_foam_cs` also writes its source per cell (u1). The churn at the rock stays as it was.
2. **Foam rafts, carried one by one** (GPU, a ring of 131072, the oldest overwritten first):
   - Born in proportion to the source: 10 rafts / s per unit x the amount. Fewer are born where last frame's foam already covers the water, so foam does not pile up for ever.
   - 3.5-21 cm across, most of them small.
   - Carried by the solved current, including the swirl (midpoint rule, so eddies keep their rafts), and spread by a random walk: D = 0.0012 + 0.004 x speed m^2/s. A plume widens behind a rock.
   - Banks and rocks stop them (they slide along or stay), so foam gathers there.
   - They spin with the water (half the curl) and are drawn out along the stretching direction, up to 1.8 x with the area kept.
   - Their foam fades over `foam_life` (exponential; dead below 3 %).
   - Carried one by one, the rafts keep sharp lines: they line up behind rocks, gather on the eddy line and along banks, and spin in eddies.
3. **Drawn as bubbles, per pixel, in each raft's own frame**, so the pattern travels and turns with the raft. Every 10 cm bin of a 51 m window round the camera lists up to 16 rafts. Each raft draws:
   - a ragged, lobed outline (three noise octaves) that frays into islands, with dense and thin parts inside;
   - a web of 3-5 cm holes: the foam fills each cell up to W from its walls, and W grows with the foam left, so fresh foam has small holes and old foam is a thin web;
   - larger 8-12 cm holes as it thins;
   - a mat of 6 mm bubbles;
   - a few big clear bubbles (1.5-3 cm) with a bright rim and a pinpoint of sun.
   Each scale fades to its mean when it is under ~2 pixels.
   Lighting is like the lace: Fox's sun x shadow, wrapped, plus sky light. Albedo goes from white to slightly beige with age. The sun pinpoints show only where the real sun shadow is lit.
   Beyond ~20 m: a 0.25 m coverage map of the same rafts, drawn through the flow-carried lace (`OvFlowLace`).
4. **Look tuned on images** (synthetic channel, from above). The first version gave identical stretched ovals, like rice grains, with a regular honeycomb of bubbles. Then came the lace web, the two scales of holes, rounder lobed outlines and less stretch. Full bins (8 slots) cut straight edges into dense foam, so bins went to 16 slots and crowding was added. The view also had a framing bug: the image height was read from the texture, not the shot.

**Verified offline:**
- `tests/run_foam_test.bat`: the synthetic channel with two boulders, swirl on, 45 s.
  - Foam reaches 51.6 m downstream of the first boulder (the old trail stopped at ~3 m) and covers 1.4 % of the water.
  - Close views: outline / area 0.13-0.27 (a solid disc would be ~0.03), holes present, no bin slot dropped.
  - About 2000 rafts alive; the raft passes take 0.12 ms per frame (RTX 4060 laptop).
  - Images: `captures/results/foam_*_45s.png`.
- `tests/emu/run_river_look.bat` with `EMU_R3_RAFTS=6000` (rafts scattered on the Africa river-model frame): the rafts change 4.5 % of the water in our look and 4.6 % in Fox's, 0 pixels outside the water. PASS. `captures/results/emu_africa_water_foam_side.png`.
- fxc /WX: the surface shader's variants 2.8-3.9 s (1.5-2 s more than before, once per new build: the cache keeps them); raft passes 0.2 s. The plugin builds /WX.

Not measured: the surface shader's cost in game where many rafts overlap. HYPOTHESIS: small, since most water pixels have an empty bin. In game: UNVERIFIED.

### Amendment 2026-10-19 (32) — the flow-following ripples take a new pattern every cycle (no more back and forth)

Human 2026-10-19, in Afghanistan with our look on: "I still see some kind of flicker, like the water is going back and forth at some places, mostly noticeable in reflections".

What was wrong: the ripples that follow the solved current (amendments 2-4, part of the approved river) are a two-phase flow map. Each of two copies of Fox's normal maps is dragged along the current for one 2 s period and cross-faded with the other, half a period apart. Each copy restarted from the same spot every period, so the water was exactly periodic: the emulator frame 2 s later is the same frame, pixel for pixel. Still water swaps between the same two patterns every second; fast water slides downstream and snaps back. Through Fox's light (~5 % reflection, flattened glint normal) this hardly showed; our look reflects 30-60 % at river angles with the full normal, so the reflections showed the loop. HYPOTHESIS that this is what the human saw, until the in-game check: the mechanism is proven, the match is by description.

**Decision** (`river3_surface_ps.hlsl`, both looks; `[water] river3_flow_jump`, default 1; constants grew to r18, 76 floats):
- Each copy jumps to another offset of the normal maps when its own phase wraps, the moment its weight is 0. The jump is 5/16 and 3/32 of the map per cycle, so a pattern returns only after 32 cycles (64 s). The water clock's wrap (4096 s = 2048 cycles) lands on the same step. The stretched flow look (archived) takes the same jumps.
- On by default: it fixes the reported flicker in the approved river rather than adding a layer. Developer tools > Water > Rivers > "The river you approved" has the switch ("New ripple pattern every cycle") to compare against the old loop. "Turn all new layers off" leaves it on.
- The caustics keep their own cycle: their net is procedural with continuously changing terms, so it never repeated the same picture.

**Verified offline** (`tests/emu/run_river_cycle.bat`, our look on the Africa river-model capture with the river test's solved flow):
- Jump off: frames 2 s apart are identical (mean 0.000 / 255). This is the loop.
- Jump on: frames 2 s apart differ by a mean 7.67 / 255.
- A 0.04 s step across either copy's restart changes the water less than the same step mid-cycle (mean 1.16 vs 1.38, 99.9th percentile 51 vs 48 / 255): no pop.
- `tests/emu/run_river_look.bat` PASS. fxc /WX: our look's variants 1.7-2.1 s. The plugin builds /WX.

In game: UNVERIFIED.

### Amendment 2026-10-18 (31) — under water in photo mode (a new layer)

Human 2026-10-18: "on this game we can't go underwater, but the camera on photo mode can. can we add a simple underwater stuff, just for those edge cases?"

**Decision** (`water_underwater_ps.hlsl`, `mgsvcs_underwater.h`; `[water] underwater_photo`, 0 = off, a new layer; developer tools > Water > "Under water view (photo mode)"):
1. **Where:** at Fox's colour grade draw (display space, after every water draw), only while photo mode is on and water was drawn in the last second. The grade's input image is copied and drawn back over itself with one fullscreen triangle; the grade then runs as usual (film filters too).
2. **Under or not, decided on the GPU:** the eye is under water when it is at least 2 cm below the river map's surface height in the eye's 0.5 m cell (a cell some river mesh covered) or below the sea level (Fox's ocean cVSObject, when the sea drew in the last second). Above the water the pass copies the image unchanged.
3. **The look under water:**
   - What the pixel shows fades into the water's colour over its distance (Fox's depth; the sky counts as 400 m): Beer-Lambert absorption plus silt scatter. Each map's numbers from amendment 22 (Afghanistan clear, Africa silty); the sea 0.45 / 0.07 / 0.03 per m with turbidity 0.08. Seen from inside, the coefficients are doubled, because the water around the eye is murkier than the bed looks from above (by eye, not measured).
   - The water's own colour dims with the eye's depth (the light came down through the water above).
   - Looking up, the surface from below: inside Snell's window (48.6 degrees round the vertical, n = 1.333) the world above shows through, with a shimmer; outside it the water's colour stands in for total internal reflection (the real mirrored water is not traced).
   - A faint wobble of the image (0.15 % of the screen).
4. **Inputs:** Fox's scene constants (VS b2, copied into our buffer) and depth (PS t13), taken at the first main-view river draw of each frame (amendment 30's frame clock) or the first main-view ocean draw.

Limits:
- Fox's river surface is not drawn from below, so what the pixel shows above the surface is the world beyond it. HYPOTHESIS: Fox culls its back faces.
- No light shafts, no caustics on the camera, no particles.
- A camera beside a river but over a bank cell counts as dry.

Checks: fxc /WX vs 0.03 s, ps 0.05 s; plugin builds /W3 /WX. No capture with the camera under water exists, so it is UNVERIFIED offline and in game.

### Amendment 2026-10-18 (30) — after the first test of our look and ripples v2: round bullet rings, the sun behind mountains, weaker caustics, the menu, the Afghanistan flicker

Human 2026-10-18 after testing: "bullets make square ripples instead of round, thin ones"; "sometimes there's a mountain between the sun and the water, but it still reflects the sun"; "caustics underwater are too strong"; "the menu is a mess, too much outdated water stuff"; "some stuff at the top of the water is flickering on rivers in Afghanistan".

**Decision:**
1. **Bullets: one round crater per impact.**
   - Before, `water_hit_ps` marked the ripple cells under every splash pixel, frame after frame. The ripples read those marks as a crater, so the crater took the square shape of the splash sprite's pixels.
   - Now `water_hit_ps` sums the splash pixels per 1 m world bucket (u7: a 64 x 64 toroidal table of fixed-point offsets x 4095, pixel count and a stamp that rejects aliases).
   - `river_ripple_cs` stamps ONE round Mexican-hat crater (1.5 cm deep, sigma = max(3.5 cm, 1.25 cells)) at the bucket's centroid. This happens only on the first frame a bucket appears (it was not in the previous frame's copy) and only when at least 8 pixels splashed.
   - The plugin copies the table to "previous" after both grids, then clears it.
   - The dispersion turns the crater into a train of thin rings. On the far grid a sigma of 1 cell drew a cross (roundness 0.21); 1.25 cells is round.
2. **The sun behind mountains (our look only; Fox's look stays an exact port).** The sun highlight is the reflection of the sun, so its reflected ray points at the sun. It is now multiplied by three terms:
   - 1 - the SSR and voxel links' hit coverage: a mountain or bank the reflected ray hits hides the sun, even beyond the shadow map's range;
   - the chain's sky visibility along the reflected ray (`skyVis`: the ray tested against the sun's shadow map, where reflection occlusion is on);
   - the raw sun shadow term, in place of Fox's correction-blended shadow.
3. **Caustics under water:** `caustics_under` default 1.0 -> 0.5, in the INI and the plugin. Deploy keeps menu values (`MENU_SAVED_KEYS`), so the deployed INI is set by hand once.
4. **Menu:** developer tools > Water rebuilt:
   - Rivers: our look first, then "The river you approved", New layers, Tuning;
   - Sea (Mother Base): preset, waves, look, foam / legs / spray, weather;
   - Caustics, including the sync switches;
   - Under water (amendment 31);
   - Debug views;
   - Archived (collapsed): standing waves, flow stretch / phase, the old 3 x caustics boost, rivers v1 / v1b / v2.
   All 121 controls are kept (checked by script).
5. **The Afghanistan flicker.** HYPOTHESIS. The log showed Afghanistan's river with 0 river cells, 0 flow-map draws, about 6 river v3 frames per 5 s, and rain. The river's "new frame" was a 4 ms gap between main river draws, and rain and Afghanistan's other shader builds (amendment 25) draw several river passes. So the per-frame steps (ripple time, the look's state) ran irregularly, or a side pass was taken as the main view.
   - The frame clock is now the lighting combine's counter (`g_waterCombineSerial`, counted at each combine). The 4 ms gap is used only when no combine was seen for 0.5 s.
   - The main-view rule also accepts a river draw into a depth of the main depth's size with a full-width viewport.
   - A log line "river passes (5 s)" counts the main draws by reason, the other draws, combine frames and river frames. The next Afghanistan visit confirms or rejects the cause.

Checks: ripple test PASS on both grids, with the new test "impact" (roundness, weakest / strongest direction: near 0.84, far 0.75). `tests/emu/run_river_look.bat` PASS (rings 13.4 % of the water in our look against 5.6 % through Fox's). All shaders compile with fxc /WX (river look 1.5-1.8 s; the combine's GI variant 4.8 s). The plugin builds /WX. In game: UNVERIFIED.

### Amendment 2026-10-18 (29) — fine ripples: two grids (2 cm near Snake, 8 cm far), reflecting walls, bullet craters

Human 2026-10-18: "do the ripples interact between each ripple or just go through?", the Jeschke & Wojtan paper (NVIDIA PDF, the basis of round 7), then the ripple upgrade as proposed: ripples bounce off rocks, banks and legs, a 2 cm grid near Snake, real bullet craters, longer range.

What was wrong:
- Ripples superpose linearly, which is right for small ripples. But `finalize_main` zeroed h and phi wherever the coarse map was not water, so a ring that reached a rock or the bank disappeared, and legs never blocked anything.
- One 4 cm grid of 20 m round the camera could not hold the 1-3 cm ringlets of a real wade (Nyquist 8 cm) and was drawn only to 9 m.
- Bullets entered as a contact that arrives and leaves.

**Decision:**
1. **Flow-rate form, the paper's (sec. 4.6) walls.**
   - State: h on cell centres, flow rates q on the +x / +z faces, plus a contact coverage.
   - `spectrum_main` computes the dispersive gradient c(k)^2 G h in Fourier space. G is the staggered gradient symbol e^(i k dx/2) i K, with K = (2/dx) sin(k dx/2), the grid's own wave number, and c^2 = omega^2 / K^2. Combined with the finite-volume `h -= dt div q`, the dispersion is exact.
   - Symplectic Euler (q from h, then h from the new q) with omega_e = (2/dt) sin(omega dt / 2): exact at a constant dt and stable at any dt. The paper's exponential q step relies on its bulk shallow-water solver for h; alone it damps (determinant cos(omega dt)).
   - Closed faces (q = 0) at dry cells and, on the near grid, at the waterline contact of what has STOOD in a cell for a while (coverage over ~0.4 s > 0.7): rocks, banks, a standing leg. Walls that moved with a walking leg threw grid-sized stripes into the wake (ripple test images). A walking leg is a source only.
   - Water inside a contact wall settles (0.15 s). Damping is on q (2 x the old amplitude rate; short waves through 4 x the viscosity as diffusion of q). The mean level relaxes at 0.05 /s.
2. **Two grids** (`river_ripple_common.hlsli`, `river_ripple_cs.hlsl` built twice with `MGSVCS_RIP_CASCADE`):
   - NEAR: 2 cm cells, 10.24 m, centred 4 m ahead of the camera on the ground (round Snake in the third-person view). Legs, splash drops, close rain and bullets; contact walls.
   - FAR: 8 cm cells, 40.96 m round the camera, drawn to ~18 m (twice the old range). Bullets and rain far out, the coarse version of everything else.
   - The surface shader draws the near grid where it reaches (faded over its last 0.8 m) and the far grid elsewhere, not both. The caustics read the far grid (8 cm constants).
   - Drops: 5 x 5 cells near (10 cm), 3 x 3 far.
3. **Bullets:** `water_hit_ps` marks both ripple grids (u5 far, u6 near). The ripples read last frame's marks themselves as a crater (3 x 3 smoothed, 4 mm of level per frame of marking; the dispersion turns it into the ring train). The plugin clears them after the ripple passes. `river_hits_cs` keeps the wave field's marks and only counts the ripples'.

**Verified offline** (`tests/run_ripple_test.bat`, both grids):
- Dispersion: 3-32 cells per wavelength match real water within 0.19 % (near) / 0.29 % (far).
- Walls: a drop beside a dry rock keeps 103 % / 101 % of the open-water wave energy (it was lost before), with 0 inside the rock.
- Walk, current and rain: PASS. The images show a clean walking wake, standing legs reflecting rings, a V wake behind a leg in a current, and crisp raindrop rings.
- All shaders compile with fxc /WX (the near advect pass 0.7 s once the drop-shape mean was made a constant; it took 7.5 s before). The combine's GI variant compiles in 6.6 s. The plugin builds /WX.
- `tests/emu/run_river_look.bat` still PASSes; the rings show 2.4 x more in our look than through Fox's light.
- **Cost:** ~1.1 ms per grid per frame (near 1.17, far 1.04 on an RTX 4060 laptop), ~2.2 ms in all, against the 0.7 ms water budget. Performance comes after the visual verdict (human 2026-10-12). The far grid could step every other frame, or stop where the near grid covers the view.

UNVERIFIED in game.

### Amendment 2026-10-18 (28) — our river look: Fox's surface lit like water (a new layer, switchable against Fox's)

Human 2026-10-18, after testing the ripples: "Those ripples do not look good. Should we try replacing the fox system with ours instead of building on top of it?", then "build our own river look (reflections, sun highlights on the ripples, refraction, depth colour) on Fox's meshes, switchable against Fox's, then the ripple upgrade in it".

Why the ripples could not look right in Fox's light (our exact port, FINDINGS "River v3 surface round"): Fox computes its sun glint on a normal flattened 4 x, reflects a static cubemap at its reflection rate (~0.1) x a Fresnel term, and is otherwise see-through water with the bed shifted by a pixel or two. Real ripples show through reflections and sun sparkle, so the rings needed a 6 x tilt gain and painted light bands on the bed to show at all. Those read as a blotchy sandy bed, not as water (emulator side-by-side).

**Decision:** the `MGSVCS_R3_LOOK` variant of `river3_surface_ps.hlsl`, built on the chain variant. It keeps Fox's meshes, coverage, normal layers, flow-following, foam, whitewater (Fox's second material keeps Fox's look), fog, gamma and soft blend. Only the light is replaced, in Fox's display space (after its tone curve, like the chain):
- **Fresnel:** F0 = 0.02 on the full rippled normal.
- **Reflection:** the reflection chain (screen space, then the voxel world, then the real sky over Fox's sky picture; blocked rays mirror the underside). It uses the rippled normal (r17.y of it) and lets the sky answer in full.
- **Sun:** GGX with height-correlated Smith on the full normal, roughness r17.x, plus specular anti-aliasing (alpha^2 += 0.5 x |dN|^2): sharp sparkles on near ripples, a soft glitter path far away. Fox's sun colour is irradiance / pi, hence the pi.
- **Refraction:** the bed point is displaced by 0.25 x the tilt x its depth (Snell, n = 1.33, at most 2 m), projected, and discarded when it lands on something in front of the water.
- **Depth colour:** absorption and silt over the view path with the map's numbers (amendment 22's Afghanistan / Africa values whenever the look is on; an unknown map uses clear water and Fox's own colour).
- **Composition:** (1 - F) x below + F x reflection + sun.
- **Removed in the look:** Fox's screen-space ring texture (the fine ripples replace it) and the painted light bands.
- **Debug view r17.w:** Fresnel, reflection, the water below, sun.

Keys: `[water] river3_look` (0), `river3_look_roughness` (0.06), `river3_look_ripple_reflect` (1), `river3_look_fox_waves` (1), `river3_look_debug`. Menu: Water > Rivers > New layers > "Our river look" (the off button includes it). The constants grow to r17 (72 floats).

**Verified offline:**
- fxc: Fox's port, the v3 default and the chain variants (tiled and model) are byte-identical to HEAD, so with the look off the game draws exactly what it drew. The look variants compile in 2.0 / 1.6 s.
- Plugin builds with /W3 /WX.
- `tests/emu/run_river_look.bat` (frame emulator, africa_water river models, a ripple-test rain field laid on the water through the emulator-only define `MGSVCS_R3_FORCE_WATER`, 2.5 x scale): nothing outside the water changes and no black pixels. The rings change 52 % of the water pixels (Fox's look 58 %, through its painted bands). The reflection view mirrors the scene (spread 29 / 255; it shows the reeds, the sky and Snake's legs). Water brightness is 113 against Fox's 111.
- The sun term is dark in that capture, because the sun is behind the camera (correct, and Fox's glint is absent there too).

The look itself is for the human's eye: `captures/results/emu_africa_water_look_side.png`. UNVERIFIED in game.

### Amendment 2026-10-18 (27) — swirling flow (FluidNinja-style) and the wet banks back, both new layers

Human 2026-10-18, after comparing FluidNinja LIVE-2 (2D Navier-Stokes) and Fluid Flux (full shallow water) with river v3: "Can we try ninjalive swirling flow instead and wetmap?" (the human chose this over the 2026-10-16 focus order, lighting only). Neither tool can be used here (Unreal-only Niagara / Blueprint projects); the ideas can. Why river v3 does not swirl: `vel_main` projects Fox's flow once and the warm start settles it into a steady current, which never changes. Grid fluids carry the velocity along with itself every frame, so shear layers roll up into eddies.

**Decision (`river_swirl_cs.hlsl`, nine passes after `vel_main`, the same toroidal 256 x 0.5 m window):** an unsteady perturbation u' of the steady current U, written back as U + u' into the flow texture that the waves, fine ripples, foam, wakes, surface map, surface shader and wet banks all read. With u' = 0 the result is exactly the steady current, and with the layer off nothing is dispatched. The prototype (`tests/river_swirl_ref.py`, a synthetic curved channel with two boulders and a groyne) fixed each choice:
1. Staggered (MAC) faces: cell-centred velocities gave checkerboard noise.
2. The full current is carried, minus what U alone would do. U is not a solution of the full equations (bank taper, wake term), so carrying it alone pushed it around for ever and hit the 4 m/s cap.
3. Slip walls: no-slip walls made a one-cell shear layer along every bank, which turned into grid noise.
4. The swirl feeds on U smoothed over 3 x 3 cells, because the steady current's bank taper is a one-cell step (0.14 to 1.25 m/s).
5. Vorticity confinement acts on u' only: confining the total spin was a steady push along every bank.
6. Bed friction is tau x depth / 0.3 m, with tau = 20 s.
7. A swirl cap of 0.6 x the local current + 0.15 m/s.
8. **Explicit vortex shedding at rocks.** At 0.5 m cells the semi-Lagrangian step is effectively very viscous (Reynolds number about 6; shedding needs about 50), so rocks do not shed on their own, and more confinement only gave cell-sized noise everywhere. A water cell beside a KIND_OBSTACLE cell, on its left or right along the current, releases eddies of that side's spin in pulses (sin^2 gate). The two sides run half a cycle apart at the Strouhal frequency f = 0.2 |U| / D, where D is the rock width scanned across the current. Each cell keeps its own clock, so the current changing never makes it jump. A stream function at the cell corners, blurred to about 1.5 m, gives divergence-free face velocities.

Then the projection: div(H u') = 0, variable-coefficient red-black SOR, warm-started, `[water] river3_iterations` sweeps. Eddy cores dip the surface: the Q criterion x 1 m^2 / 2g, blurred, x the Bernoulli exaggeration, added to the flow's Bernoulli channel, so `river_surf_cs` tilts it. Froude is recomputed from the new speed. Wrapped-in texels read as still water through a tile stamp in the state. The pass is built lazily the first time it is switched on, and its state is cleared whenever it is switched back on. Keys: `[water] river3_swirl` (shedding strength, 0 = off, 1 = natural, up to 3), `river3_swirl_dip` (1), `river3_swirl_friction` (20 s). Menu: Water > Rivers > New layers > "Swirling flow: eddies behind rocks" (plus dimples and eddy life when on); the new-layers off button includes it. Debug view Speed shows the eddies.

**Verified offline** (`tests/run_swirl_test.bat`): after 60 frames the GPU result equals the numpy mirror within float16 rounding (state 1e-4, flow 1e-3), with the same 40 shedding cells and clocks. A 25 s run gives the same numbers on both (peak 2.680 m/s against 2.43 steady; lateral speed 6 m behind the first boulder oscillates at 0.19 m/s rms, about 0.2 Hz; discharge through the channel unchanged, 3.871 against 3.868; the rest of the river untouched). Stable at 30, 60 and 144 fps and over 90 s (prototype). Cost 0.115 ms per frame with 8 sweeps on an RTX 4060 laptop; fxc for all nine passes takes 1.0 s. UNVERIFIED in game.

**Wet banks back** (amendment 11's pass, unchanged since and still wired: `river3_wet_pass`, the combine's `RiverWetBanks`): `[water] river3_wet` returns to the INI (0 = off, a new layer), the menu ("Wet banks and rocks", in the new layers and their off button), the deploy keep list and the menu's save table. This is the FluidNinja "wet map": soaked where the water reaches (the band at the waterline, fast water, foam, waders), drying slowly. It now also follows the swirl, because it reads the flow. Offline: `river_wet_cs` and the combine's GI variant compile (0.1 s / 6.9 s). Its 12 October emulator check cannot be re-run, because the capture was wiped on 2026-10-17. UNVERIFIED in game.

### Amendment 2026-10-18 (26) — calm water: no foam from wading in still water, crisper ripples, splash droplets

Human 2026-10-18 (screenshots of a calm Africa lake): "on those calm lakes, foam doesn't make sense"; the ripples of Snake walking "look low res and don't look like a water sim ... even Skyrim ripples look better". Causes (code + `tests/run_ripple_test.bat`): (1) `river_foam_cs` turned the wave field's activity of any body into foam whatever the current, so a still pond got a lasting whitewater trail drawn with Fox's whitewater texture (the stamped blobs); (2) the fine ripples' extra short-wave damping was 1.5e-4 m^2/s x k^2 (150 x water's viscosity): every wavelet under ~10 cm died in half a second, leaving only soft rings of the leg's own size; (3) the leg's push only makes waves of its size, while the crisp ringlets of a real wade come from the water thrown up falling back as drops. Decisions: (1) foam from bodies x 0.1 in still water, full from ~1 m/s (`smoothstep(0.15, 1.0, speed)`); (2) damping 2e-5 (`[water] river3_ripple_damping`, the old 0.00015 kept as a value); (3) splash droplets (`river_ripple_cs` `SplashDip`, r16.w, `[water] river3_splash_drops`, a new layer, off; menu "Splash droplets round moving legs", in the new-layers group and its off button): where a leg's outline moved this frame a drop lands with probability r16.w x the change, the raindrop's shape, 1 mm deep (3 mm and 1.5 mm pushed the walking peak past the test's 2 cm bound). Ripple test: PASS at 0, 1 and 2 (2: visibly finer, choppier wake). Not verified in game. The emulator could not show it: `captures/emu` was emptied on 2026-10-17 and `river_africa_walking.rdc` / `water_river_afegan.rdc` are gone from the inbox (africa_water re-exported); the wave test runs but writes nothing.

### Amendment 2026-10-17 (25) — Fox's other shader builds: the rivers of Afghanistan

Human 2026-10-17: "now the rivers don't have any effects". Log: in every Afghanistan session river v3's river map stayed empty (0 river cells, one surface draw a frame of ~17 pixels) while Africa filled it (65 536 cells, ~30 draws); this predates the reflection chain (the same in sessions with the cached older shaders). Cause (VERIFIED, the shader bind census of the log + the disassembly): Fox ships its river shaders in more than one build whose code is identical and only the debug info differs (other `#line` numbers): PS `ac5c` / `5ef3` (TlHnmRpl), `a7f9` / `f108` (river models), `e6fc` / `834442` (OlHnm), the splash `8b4c` / `e519`; even the tiled river's "surface" and "overlay" VS (`92210d` / `7764cb`) are one shader (same code hash). The rivers there were drawn by the `5ef3` build with a VS build we did not know, so they never reached river v3 (routing by file hash). Decision (`mgsvcs_water.h`): `dxbc_code_hash` (FNV-1a of the SHEX / SHDR chunk) recognises other builds: a VS with the river VS's code (`0xcbbb5b0329c299a4`, from the captures) is a river VS whatever its file hash (`g_waterRiverVsOther`), and is the surface when its pixel shader is one of the Tl family's slots; a PS with a water slot's code (`ac5c`'s from the captures, the others learned when the known build is created) is that slot (`g_waterFoxPs2`, `water_fox_ps_slot`). Our port of `ac5c` is exact for `5ef3` (same instructions). Checked: the C function gives the Python values on the captured `92210d`, `7764cb`, `ac5c`. Log lines `water captured ... (Fox's other build ...)`. Not verified in game.

### Amendment 2026-10-16 (24) — the reflection chain: one helper for the sea and the rivers, the real sky, blocked rays

Human 2026-10-16: "do the reflection chain" (water review item R; STATE had it parked until Lighting v1, the human chose to do it now). Before, the sea and the river each built their reflection their own way: the sea had SSR -> voxel world -> its sky (Fox's palette + the real sky map, amendment 7 of ADR-0031) with reflection occlusion; the river had its own march (`R3Ssr`), the voxel world, then Fox's static sky picture x the surface shadow. Decision: one helper, `src/shaders/common/water_reflect.hlsli` (`WaterReflect`, `WSkyPanoOver`, `WReflLinksColour`): links front to back, first answer wins (ADR-0040's specular chain): (1) screen space, the shared march `WSsrTrace` (with the sea's "behind something solid" case: what is in front, x 0.6); (2) reserved for DXR (ADR-0042) reflection rays; (3) the voxel world (`VxWaterReflect`); (4) the caller's sky with the real sky map over it, darkened where the sun's shadow map says the ray is blocked (`WReflectionSkyVisibility`; a blocked ray mirrors the underside in full, not the caller's share of the sky). Colour spaces: the sea before the tone curve (`W_REFL_HDR`), the river after it like Fox's river shader (`W_REFL_DISPLAY`: Fox's decode of its scene copy, a soft shoulder for the HDR voxel light). It returns premultiplied colour + coverage, and how much each link answered (debug view).
- The sea calls it in place of its own code: preview (`tests/water_preview.cpp`, SSR + sky map on) pixel-identical at winds 6.5 and 12, and in debug view 9.
- The river draws it from a new variant of its surface shader, `MGSVCS_R3_CHAIN` (tiled rivers and river models), compiled the first time `[water] river3_reflect_chain` is on (default 0, a new layer in "New layers"; `water_new_layers_off` turns it off). The default river shader is byte-identical to before (fxc, both kinds), so the approved river does not change and pays nothing. The real sky for the rivers: the sky map (`water_skypano_cs.hlsl`) is fed at the first river draw of a frame from that draw's own scene copy (t3) and bound at t27 / t28; VERIFIED in the `africa_water` capture that Fox's sky is already in the river's scene copy (depth 0 pixels, overcast grey ~180). Settings: `river3_real_sky` (share of the real sky where the map has seen it, 1; Fox's picture keeps its r9.y share elsewhere), `river3_reflect_occlusion` (1). Constants grew to r16 (68 floats): x debug view, y real sky share, z occlusion. Debug view: water View 10 "Reflection chain" (sea and rivers): red screen space, green voxel world, blue real sky, grey Fox's sky / a blocked ray.
- Compile time: the occlusion walk is now a loop, not unrolled: the chain variant compiles in 1.8 s (4.0 s unrolled); the sea's near shader went from 8.8 s to 4.8 s.
- Verified offline: `run_river3_surface.bat` part 4 + `tests/emu/chain_check.py` on `africa_water` (model rivers, sky in view): the real sky answers on 63.5 % of the water, the screen space on 6.2 % (tree trunks, Snake's legs), 42 % of the water changes, nothing outside it; the port checks still PASS. Afghanistan canyon: no sky in view (Fox's picture stays), the cliffs mirror as before, occlusion changes 14.5 k pixels, no artefacts. The voxel link is unbound offline (untested here). Not verified in game.

### Amendment 2026-10-11 (10) — the water's sun shadow is filtered like the ground (soft shadows on the river and the sea)

Human (water review 2026-10-11, `~/.claude/plans/do-a-full-analysis-replicated-gosling.md`): "the current shadows are not being rendered correctly in the water", rivers, "edges differ from the ground". Cause (code): the river port takes Fox's river rule, ONE hardware comparison tap in the shadow atlas (`WFoxSunShadow`), and the ocean nine of them, while the ground beside the water is lit by our sun pass copy whose shadow is Fox's 4-tap dithered filter plus the contact-hardening filter (`sun_shadow_soft.hlsli`, ADR-0032). The same caster therefore had a soft edge on the bank and a jagged one on the water. The lighting work does not touch the atlas or `cPSLight`; it is a water-side gap.

Decision: the water calls the sun pass's own filter with the sun pass's own settings, nothing new to tune. `src/shaders/common/water_shadow.hlsli` includes `sun_shadow_soft.hlsli` unchanged and supplies what it expects (the shader's t14 as `g_ShadowTexture`, s9 / s15, a static copy of cPSScene's shadow rows, Fox's 4-tap `FoxShadow` repeated from `sun_light_ps.hlsl` so that file stays untouched, and the settings as `cMgsvcsSunW` at **PS b9**: the plugin binds `sun_settings_cb` there for the river surface draw and the ocean draws; b9 is free at both, VERIFIED on the river_africa_walking_river / water_river_afegan / water_ocean_mb_oceanone exports). `WSunShadowSoft`: b9 unbound (zero blocker taps: emulator port check, `[sun_shadow] enable = 0`, sun pass failed) = Fox's one tap, so the exact port stays exact; Sun shadows "Fox" / "Copy of Fox" = Fox's 4-tap filter (what the ground gets); "Soft" = the contact-hardening filter, receiver plane = the flat water in view space (the ripples' tilt must not bias the depth test), sun disc radius = Fox's 0.0436 as a named constant (the river draw's `cPSLight` holds the hemisphere ambient, not the sun). Then Fox's range fade and offset as before. River: `river3_surface_ps.hlsl` (v3 builds only); ocean: `water_ocean.hlsli`, one filtered lookup at the rest position replaces the nine taps when settings are bound. No menu control: the water follows "Sun shadows".

Verified offline: fxc `/WX` on every variant (river 3.0 s, near ocean 22.3 s, far 5.9 s); `tests/emu/run_river3_surface.bat` port checks unchanged (Africa 0 / 518 400, Afghanistan 0 / 3 686 400 pixels off by more than 1/255); new shadow runs (`MGSVCS_R3_SHADOW_DEBUG=1`, `EMU_SUN`) on the Afghanistan pool, `tests/emu/shadow_diff.py`: the soft filter changes 0.47 % of the river pixels, mean shadow unchanged (shift 0.000), dark area within 1 %: Snake's shadow on the water goes from a stair-stepped edge (1 tap) to a smooth one (4 taps) to a penumbra widening with the distance from his legs (soft), `captures/results/emu_water_river_afegan_ours_shadow{1tap,fox,soft}.png`. UNVERIFIED in game (the ocean's soft path runs only there). Cost not measured yet (`river v3 gpu` before / after; the filter is the sun pass's: 12 blocker + up to 16 filter taps per water pixel).

---

## ADR-0039 — RT-style lighting on the voxel world: nested levels + distance field first, then surface data, RTGI, reflections

**Status:** accepted as a roadmap; step 2 in progress (human 2026-10-09: "start thinking on implementing RTAO, RTGI and RT world-space reflections"; after ADR-0038 step 3 worked: "tons of improvements to make (draw distance, light leaks) but it works")
**Date:** 2026-10-09
**Phase:** 5c

### Constraints (human)

No temporal smear: lighting is never accumulated over frames; only static *surface data* (colour, normal) may persist, and only for surfaces once seen. Every step on its own toggle with a debug view checked in game.

### Steps

| # | Work | Gate |
|---|---|---|
| 1 | ADR-0038 ambient AO confirmed running | done 2026-10-09 |
| 2 | **Nested levels + single-pass voxelization + distance field**: levels 0.25 / 0.5 / 1 / 2 m (128 x 64 x 128 each: 32 m .. 256 m across). Each static draw re-issued ONCE (not 3x): our VS-side matrix makes Fox's VS output world position (relative to the eye), our geometry shader picks the dominant axis per triangle and emits it to every level (viewport array index = level x 3 + axis), the PS writes the voxel. Thin triangles are widened in the GS (conservative raster is not available). Distance field per level by jump flooding; tracing steps by the distance, finest level that contains the point | AO reaches 128 m, fewer leaks indoors, cost <= today's |
| 3 | Albedo + normal from the screen into a persistent world-locked volume (surface data only) | debug view: coloured voxel world, stable while walking |
| 4 | Direct light into the voxels each frame: sun (traced / Fox cascades), lamps (constants captured at each lamp draw), sky visibility | debug view of lit voxels matches the scene |
| 5 | RTGI: cosine rays per half-res pixel through the distance field, hit = lit voxel colour; spatial denoise only | lantern light bounces off walls indoors |
| 6 | Reflections: screen-space first, voxel trace on miss, Fox cubemaps last | puddles / water show off-screen objects |

Budget: 4-7 ms at 1440p for all of it, measured per step.


### Step 2 built (2026-10-09), human test pending

Occupancy = bits, 4 levels x 128x64x128 (0.25 / 0.5 / 1 / 2 m). Voxelizer: one re-issue per draw; private cVSScene makes Fox's VS output (world - E, 1); `voxel_vox_gs.hlsl` (input struct generated per Fox VS from its output signature: register order, types, widths; compiled the first time that VS is seen) picks the dominant axis and emits to every touched level, viewport = level x 3 + axis, triangles widened ~0.75 cell; `voxel_occ_ps.hlsl` sets the bit. Tessellated draws (hull shader bound) keep the orthographic path, 12 re-issues, DS cb2 swapped too. Density volume 128x64x512 (levels stacked); tracing (`voxel_trace.hlsli`) uses the finest level that contains the sample and whose cell >= 0.12 x distance (cone-like), step 0.8 cell, open sky outside 256 m. AO reach default 12 m (max 60). Distance field deferred: level-stepping keeps rays short enough for AO; revisit for reflections. Menu counters: voxelized / instanced / tessellated / no camera copy / no GS. **Risk:** a generated GS input that does not match a VS's packing makes that draw silently produce nothing (shows as holes in the debug view).

### Step 5 (RTGI v1) and lamp shadow fixes built (2026-10-09), human test pending

Human asked for RTGI before testing step 2, and better lamps (screenshot: right shapes, halftone dither at edges, hard edges). **Bug found:** the lamp voxel-shadow amount was written to b12 float 6 (`g_llP1.z`) but read from `.w` (always 0): voxel lamp shadows had never been active. Fixed; `.w` now = flame radius (`light_size`, default 0.15 m) for a **deterministic cone trace** (`VgConeTransmittance`: ever coarser levels as the cone to the light widens; no jitter, so no dither); screen-space lamp march default reach cut from 6 m to 1 m (contact detail only; the game INI was set too). RTGI v1: at the combine, lit screen (diffuse x albedo) -> radiance grid (4 levels x 64x32x64, 2x the voxel cell, atomic average, per frame); 8 cosine rays per half-res pixel through the density, first hit (density > 0.35) reads the radiance cell; mean x intensity; edge-aware 5x5 blur; added to the GI target (works with screen-space GI on or off). Limits: only surfaces visible this frame carry light (off-screen ones block but add nothing until step 4 lights the voxels). INI parser: the voxel / lamp / cache keys moved to `parse_voxel_keys` (MSVC C1061 nesting limit).

### Draw distance (2026-10-09): six levels

Human: "It works very well! I believe the main issue is the draw distance." The coarsest level ended at 128 m (64 m vertically). Now six levels, 0.25 / 0.5 / 1 / 2 / 4 / 8 m (out to 512 m, 512 m up and down at the coarsest); E snapped to 8 m. D3D11 allows only 16 viewports, so the GS now uses viewport = axis (3) and passes the level as a `nointerpolation` attribute (`VXLEVEL`); any level count works. Density 128x64x768, occupancy 6 x 1M bits, radiance grid 6 levels. The tessellated 3-axis path is 18 re-issues per draw. Test pending.

### Steps 3-4 built (2026-10-09): lit voxels, test pending

Human: "start lighting the voxels, we deal with fps after". Radiance grid (6 levels x 64x32x64, 2x voxel cell, `voxel_rad.hlsli`). (1) `voxel_rad_inject_cs.hlsl`: visible pixels add lit radiance, albedo and world normal (fixed point x256, radiance clamped at 8 against overflow in coarse cells). (2) `voxel_light_cs.hlsl`, one thread per cell: cells seen this frame write colour + octahedral normal into a **persistent world-locked surface grid** (toroidal slots, world-lap tag, valid flag; surface data only) and keep Fox's exact light; other cells with a remembered surface are lit now by the sun (direction/colour from the copied sun cPSLight, shadow traced through the voxel density over 150 m), the sky (Fox's sky tint `cPSLight[3]` x upward visibility) and every lamp drawn this frame (`lamp_capture`: at draws of `ba4c81e1f2d4e250` / `226e94c143753ba4` the first 144 bytes of b3 are copied into a 32-slot list, cleared at the ambient upsample draw; spot lamps are not captured yet, their cPSLight layout is unknown). (3) RTGI gather reads this lit grid. Scales per source in the menu. **HYPOTHESES:** CopySubresourceRegion from Fox's constant buffer works (menu counter "Lamps captured"); the lamp list reset at the ambient draw comes before the lamp draws in record order; sky tint units.

### Step 6 built (2026-10-09): reflections, test pending

Human chose reflections over spot lamps / lamp memory / multi-bounce ("visual improvements and features only, performance later"). `voxel_refl_cs.hlsl` (half res, in `vg_run` after the voxel light pass): Fox's own sky-reflection maths from the ES sun pass (material table t10, fresnel LUT t9, G-buffer specular t1, sky map t15, all captured at the sun draw) gives the material factor `specColor x specularMap x fresnel x (1 - roughness)/2` and Fox's sky term (sun-shadow factor envRate estimated by a voxel ray to the sun). A cone along the mirror direction (half-angle lerp(0.02, 0.6, roughness^2) x blur) is traced through the density volume with front-to-back compositing of the lit grid (unseen surfaces: 0.25 x sky); output = signed change `factor x (L_hit - blocked x sky)` + blocked fraction. The combine copy (shared file, small edit: t23 + `refl_upsample`, `g_giP3.w` flag) adds it to the specular light, clamped at 0. Also fixed: the voxel sky term used exposure x sky tint; Fox uses the tint without exposure.

### Spot lamps in the voxel lighting (2026-10-09), test pending

Decoded from the disassembly (`analysis/raw/mgsvcs_asm_fd5e07cb10796392.txt` Lighting_Spot_NA, `9cc3e1a202c8a662` SSLighting2_Spot): cPSLight (176 bytes) [3] position (view), [4] colour (w size), [5] spot direction (view), [6] attenuation, [7] cone = (umbra cos, 1 / penumbra range, exponent), cone = pow(saturate((dot(spotDir, -toLight) - umbra) * invPenumbra), e), [8] rates. Attenuation: SSLighting2 spot `1/len^2 - len^2 x [6].w`; Lighting_*_NA `(1 - (len^2)^8 x [6].z) / len^2`; SSLighting2 point `1/d^2 - d^2 x [6].w`, d = len + [6].x. Lamp shaders are now classified at creation (`lamp_classify`: reflection finds the 176-byte cPSLight, the disassembly's source file name gives the family), so variants never captured (e.g. the spot without shadow map the flashlight may use) are included; three lamp lists of 32. The log names every lamp shader found. Not done: screen-space / voxel shadows on Fox's direct light of spot lamps without a shadow map (needs a port of that shader, its hash will now appear in the log).

### Lamp memory + multi-bounce (2026-10-09), test pending

**Lamp memory** (`voxel_lamps_cs.hlsl`, one thread per frame, before the voxel light pass): this frame's lamp lists (view space) are merged into a 128-entry world-space table (position, type, colour, rate, spot direction, attenuation, cone, last-seen time). Matching: same type, within 2 m, colour within 25 % (a moving flashlight updates one entry, no trail). Entries not drawn this frame are dropped at once when their position is on screen (Fox would have drawn them: switched off / destroyed), otherwise after `lamp_memory` seconds (default 8). Light sources only, never light on surfaces. The voxel light pass now reads this table. **Multi-bounce** (`voxel_bounce_cs.hlsl`, same frame, no history): each remembered surface cell traces 6 cosine rays through the density; the lit-grid light they hit x albedo x `multi_bounce` (default 0.6) is added -> lit2, which RTGI and reflections read.

### RTGI v2: cone tracing (2026-10-09), test pending

Human screenshot: a dark room lit by a small sun patch came out blown-out orange and blotchy ("do we need a better denoiser?"). Causes: 8 random rays per pixel cannot sample a small very bright source (variance far beyond what a 5x5 blur hides), and three bounce sources stacked (Fox ambient + screen-space GI at intensity 6 + voxel RTGI + second bounce). Fix: the gather is now **voxel cone tracing** (6 cones of 60 degrees, VXGI weights, front-to-back compositing, coarser level as the cone widens, light read with `VrLitSmooth`: trilinear over the 8 nearest cells that hold a surface): deterministic, no grain, no history. Reflections and the second bounce read the same smooth lookup. While RTGI runs the screen-space bounce is scaled by `rt_gi_ss_share` (default 0.35) instead of added in full.


### Stability pass (2026-10-09): persistent static voxels, consistent voxel light, test pending

Human: "when it works it works great", but lighting changes rapidly while looking around, the background gets no light, light flickers. The log only showed a clean start (all passes compiled, 32 lamp shader variants classified), so causes came from the code: (1) the voxel world was rebuilt every frame from Fox's draws, and **Fox frustum-culls**: everything behind or beside the camera vanished from occlusion and bounce as the view turned. Now the static layer is **persistent and world-locked** (toroidal slots; PS gets origin cells in b11) and `voxel_carve_cs.hlsl` erases only (a) voxels the camera sees through (centre on screen, in front of the visible depth by > 1.5 cells + 2 %) and (b) slots re-used since the window moved; skinned meshes (BLENDINDICES / BLENDWEIGHT inputs) go to a per-frame dynamic layer. (2) Cells on screen used Fox's light, off-screen ones our computed light: the light jumped whenever a surface crossed the screen edge. Now always computed. (3) The screen-space GI share (0.35) applied at every distance, darkening the background beyond the RTGI reach: it now fades back to 1 beyond half the reach. (4) Lamp memory dropped on-screen lamps after one missed frame: now after 0.5 s. (5) `Lighting_Point_NA*` lamps used the SSLighting2 falloff: own list with the NA falloff.

### Watertight voxels, calmer carving, night limit (2026-10-09), test pending

Human screenshots (debug view in the normal image, then in the F3 view): vertical yellow stripes on a bridge wall and yellow triangles on slopes, flashing, red grass; bright nights "with light from nowhere" (also with all effects off: vanilla exposure). Findings: (1) stripes / triangles = a surface tilted against the grid crosses two voxel layers per pixel and the PS marked only the layer at the pixel-centre depth; now it marks every layer within depth +- half its change across the pixel (ddx/ddy) + 0.25 (max 4): watertight surfaces, fewer leaks. (2) Flashing = carving fought the voxelizer at silhouettes (the voxel centre projected onto the background); carving now needs the nearest of 5 depth taps over the voxel's screen footprint to lie 2.5 cells + 3 % behind it; a menu switch turns carving off (old per-frame layer). (3) Debug view only in the bounce-only view. (4) Red grass = grass is drawn outside the hooked G-buffer draws; not voxelized (harmless). (5) Eye adaptation never brightens (factor capped at 1), plus a night limit: darken once Fox's exposure exceeds `night_allow` (3) x the daytime exposure (lowest seen this session, or `day_exposure`), strength `night_strength` (0.5).

### Consistency pass + water reflections (2026-10-10, overnight, test pending)

Human: "do 1 and 2" (consistency pass, water reflection fallback). (1) **AO overlap:** the combine b12 grew to 144 bytes (`g_vxP0`); while the voxel AO runs, the screen-space AO (GTAO / GI bitmask) is kept at `contact_ao` (0.5): contact detail only, corners no longer darkened two or three times. (2) **Bounce overlap:** with RTGI + voxel lighting on, the ambient apply pass keeps `ambient_keep` (0.85) of Fox's probe ambient (it contains baked bounce). (3) **Surface memory:** the voxel light pass forgets a remembered surface whose cell has no geometry any more (density < 0.05: carved, moved, destroyed) and the inject pass skips pixels that sit in a dynamic voxel with no static one (characters): no more "light from nowhere" from ghosts. (4) **Sky term:** four rays instead of one. (5) **Flashlight:** `SSLighting2_Spot_NoShadow_ps` is recognised by source name at creation and replaced by `local_light_ps.hlsl` with `LL_SPOT` (attenuation `1/len^2 - len^2 x [6].w` clamped to maxAttenuate, cone cut from [5] / [7], from the disassembly of the shadowed twin 9cc3e1a202c8a662), so it gets the screen-space + voxel cone shadows; not verified against Fox's output (no capture of that shader). (6) **Water:** `voxel_water.hlsli` (t40 density, t41 lit grid, s14) traces a cone along the reflected ray; ocean (`water_ocean.hlsli`): the voxel hit is composited in front of the sky before the SSR; river v3 (`river3_surface_ps.hlsl`): same behind its SSR, with a soft shoulder `1 - exp(-x)` because the river works after the tone curve. The plugin binds the data right before our ocean and river surface draws (`vxw_bind`, two call lines in `mgsvcs_water.h`, the water session's file). Not done: bloom vs eye adaptation (bloom and Fox's exposure meter read the same alpha luminance, so darkening it would make Fox push the exposure back up; needs a hook in the bloom extract).

### Bounce restored: remembered ambient per surface (2026-10-10), test pending

Human (Afghanistan): debug view mostly green (watertight voxels worked, scattered yellow specks remain); but RTGI / RTAO looked worse than in the Africa tests: under a bridge in daylight mostly dark, sides of the bridge not lit by bounce. Cause: the stability pass made every voxel use only our computed light (sun + lamps + a rough sky term). Under a bridge every surface around is in shade, where Fox's light is almost all ambient (probes, sky, baked bounce), which our computed light lacks; plus Fox ambient was cut to 85 % and the screen-space bounce to 35 %. Fix: direct light (sun, lamps) is always ours (no switching at the screen edge); the remainder `max(Fox light - our direct, 0)` is measured whenever the surface is on screen and **remembered with the surface** (surface slots now 32 bytes; updated with a 0.25 blend); surfaces never measured use the sky estimate. Defaults back: `ambient_keep` 1.0, `rt_gi_ss_share` 0.6 (game INI set too).

### Over-darkening found (2026-10-10), test pending

Human (Afghanistan, 12 screenshots, day clear / overcast): shadows all the same dark tone, cliffs patchy, distant hills black; asked whether the goal is to remove Fox's ambient. Answer recorded: no; Fox's ambient (sky + probes) stays the base, RTAO only removes it where geometry blocks the sky, RTGI only adds bounce. Causes: (1) the eye-adaptation night limit learned the "daytime exposure" from the brightest sunny moment; overcast or a shaded view raised Fox's exposure past 3x that and the whole image was darkened as if night: `night_strength` now 0 by default (game INI too) until night is detected from the sun's elevation instead of exposure. (2) Voxel AO far away: the 2-8 m voxels are as big as the 8 m reach, every distant surface found its own neighbouring cells as blockers: AO now fades out as the cell exceeds ~1/3 of the reach. (3) The F3 validate view showed NaN / Inf specks on sunlit ground: guards on every voxel output (AO, lit grid, RTGI merge, reflections).
### Ambient takeover (2026-10-10), test pending

Human: "Why do we need fox ambient lighting as a base and not work around it?", then "Yes" to a takeover. Recon (FINDINGS, sky ambient): Fox's half-res ambient is written by `SSLighting2_SH_SkyLight_Encode_ps` (`0e9ee951836c5a19`) as `(1 - shMask) x (w x sky(N) + (1 - w) x probes)`: `sky(N)` = `g_sphericalMaps` (Fox's live sky irradiance for the time of day and weather, looked up by the view-space normal), `probes` = the baked SH probe sum (`inDiffuseAccBuf` rgb), `w` = its alpha (1 = open sky). **Decision:** our copy of that pass (`sky_light_ps.hlsl`, Fox-exact at 0) is swapped in at draw time with a slider `ambient_takeover` (0..1, default 0): the probe part blends toward Fox's sky term. Open sky is unchanged; indoors / sheltered places get the live sky light, darkened by the voxel AO (applied right after, at the upsample) and lit by RTGI, instead of Fox's baked values. Probes stay as they are at 0, so it is fully reversible. **Known risk:** the voxel AO reach (12 m, distance falloff) is now the only thing keeping big interiors and caves dark; if they glow, the next step is a long-range sky-visibility trace inside this pass. Not yet: feeding `g_sphericalMaps` to the voxel lighting (its sky fallback still uses Fox's sky tint).

### Voxel path tracing (2026-10-10), test pending

Human (Afghanistan, sunset, 4 screenshots, takeover about 0.1): sunlit places good, shade and overcast "look awful" (near black), a barrel fire under a tent lit nothing; "I want something like pathtracing". Answer recorded: triangle path tracing needs DXR (D3D12) or a software BVH, and 1-2 rays per pixel need a screen-space temporal denoiser (the smear the human rejects). **Decision:** world-space voxel path tracing (Teardown / Lumen surface-cache style). The human accepted a short catch-up time for bounce light ("its acceptable"). In `voxel_light_cs.hlsl` (`path_traced = 1`):
- every remembered surface shoots 6 cosine rays (new rotation each frame);
- a hit reads LAST frame's lit grid (lit2, looked up with last frame's eye), which already contains the bounce, so the feedback gives unlimited bounces;
- an escape (or 40 m `pt_reach`) reads Fox's live sky irradiance map (`g_sphericalMaps` + its cPSObject, captured at SkyLight_Encode, view-space lookup);
- the incoming light is averaged per surface slot in world space (`pt_blend` 0.15, about 0.1 s; plain average for the first frames), stored where the remembered Fox ambient was (flag 2);
- `lit = albedo x (direct + traced)`; Fox's ambient is no longer read for voxels; the separate bounce pass only copies.
Pixels: Fox's sky x voxel AO (with `ambient_takeover = 1`, set in the game INI) + RTGI gather of the path-traced voxels. **Lamp housings:** shadow rays now aim at `VgFreeLightPos` (light lifted up to 75 cm while inside a filled voxel or walled in on 3+ sides within 40 cm): pixels (`local_light_ps`, screen-space and voxel tests) and voxels (lamp memory +80). **HYPOTHESIS:** the fire's light sits inside its barrel; not verified. Known limits: geometry never seen on screen has no colour (rays hitting it bring back nothing); one frame of lit-grid shift is avoided by the previous-eye lookup.

### Path-traced ambient on screen (2026-10-10), test pending

Human A/B at a desert camp (Fox left, ours right): ours has strong contrast, but the shade under a tent and on the shaded cliff is far too dark (should get a lot of bounce from the bright sand and the sky). Cause (reasoning, not measured): on screen the ambient was still Fox's sky x voxel AO (strength, power 1.5, distance falloff: an artistic darkening, not physics) + the RTGI bounce, so what the AO took away was not given back by the same rays. **Decision (`pt_ambient = 1`):** while the voxel lighting, path tracing and RTGI all ran in the last 0.5 s, our SkyLight pass outputs 0 (Fox's ambient off) and the RTGI cone gather is the whole ambient: each cone composites the lit (path-traced) voxels it hits, and its remaining transmittance sees Fox's sky for its direction (escape or reach = max(rt_gi_reach, pt_reach)). The combine applies the contact AO share to this gi term. Otherwise Fox's ambient stays (no black frames if a pass stalls).

### Near traced, far Fox (2026-10-10), test pending

Human A/B (desert camp noon + sunset, river bridge): with Fox's ambient replaced (pt_ambient) shade was near black under the tent and on the shaded bridge face; Fox's own image is bright and flat (no sky occlusion at all, artist probes). Cause found in `voxel_dens_cs.hlsl` (VERIFIED by reading): every level is filled on/off on its own and spread +0.25 into face neighbours, so a 2 - 8 m cell touching any surface is solid and the cells beside it a quarter solid; long rays switch to those levels and are stopped near the ground or by their own wall ("fat" voxels). Options laid out for the human (A Fox + short RTAO, B near traced + Fox far, B2 Fox x traced ratio, C full takeover, D screen space, E triangle RT); human: "Yes" to B + B2 with a slider. **Decision:**
- `voxel_nf_cs.hlsl` replaces the AO rays at Fox's ambient upsample: 6 cones (VXGI layout), fine levels only (`VgSampleMax`, levels <= 3, cell <= 0.3 x distance so a cone never reads its start surface's cell), up to `near_field_reach` (12 m). Per pixel: H = light of the voxels hit (last frame's lit grid, last frame's eye), T = remaining transmittance, R = (H + sum T_i sky(dir_i)) / sky(N) with Fox's sky map.
- Apply (`voxel_ao_apply_ps` AMB_NF_MUL then AMB_NF_ADD): ambient = Fox x lerp(R, T, mix) + mix x H, faded to Fox 40 - 64 m from the camera. mix 0 = B2 (default), 1 = B. Specular ambient x T (share 0.7).
- While it runs the RTGI gather adds nothing (no double bounce); the screen-space bounce keeps its share. Path-traced pixels stay off.
- Coarse fix: no face spread on levels >= 2 (1 m and up keep the plain on/off cell).
- Defaults: path_traced 0 (its hit light still comes through the coarse levels), pt_ambient 0.

---

## ADR-0038 — Voxel GI from Fox's own geometry draws (feasibility step first)

**Status:** proposed; feasibility step in progress (human 2026-10-08: "I want to still have that ray tracing AO / shadows / GI look, so the illumination is accurate everywhere, including interiors. What's the best approach?" then "start the feasibility step")
**Date:** 2026-10-08
**Phase:** 5c

### Context

Everything built so far (SSILVB, local-light shadows, the ADR-0036 cache) reads the depth buffer, so it cannot see off-screen geometry, the rest of a room, or what hides behind a character. No hardware RT exists in D3D11, and the per-frame screen cache (ADR-0036) was judged not worth it. What is missing is **geometry**, not tracing maths.

### Decision

Build a persistent, world-anchored voxel volume of the **static** world from Fox's own G-buffer draws, light it every frame, and trace it for AO, bounce, sky visibility and lamp shadows (cone tracing: no noise, no history on the *lighting*).

1. **Voxelize:** at each static G-buffer DrawIndexed (main depth bound, VS without `VSBones`), re-issue the draw with Fox's own VS and a private copy of `cVSScene` whose projection rows are replaced by `Ortho_axis x InverseView` (so `clip = Ortho x world`, see `jitter_shadow`: private per-draw copies from the CPU copy of each 480-byte scene upload already exist), our PS (no colour output) writing occupancy (later albedo/normal) into a 3D UAV by `SV_Position`. 3 axes per draw (or conservative raster). Skinned/moving draws are skipped.
2. **Light:** inject the sun (Fox cascades), lanterns/lamps/fires into the volume each frame.
3. **Read back:** cone/ray tracing from every pixel; replaces SSILVB's blind spots, shadows lamps correctly through the volume.

### Feasibility gate (this step, occupancy only)

Re-issue static draws into a 3D occupancy volume and paint it into the GI target (like the ADR-0036 debug view) so the human can SEE the voxelized world: walls and floors solid, no holes or sliding, cost per frame logged. If the projection override or draw re-issue does not work (VS variants using other matrices, instancing, deferred-context recording) the step stops here and the result is recorded. No lighting change in this step.

### Feasibility run 1 (human 2026-10-08, outdoor camp, screenshots)

**VERIFIED:** the world-anchored orthographic override works: terrain/ground is mostly green (visible surface inside a filled voxel) at every distance, matching the depth buffer, so the matrices, the draw re-issue on deferred contexts and the UAV-only output are right. No crash, no load problem. Defects found: (1) props (tent, watchtower, sandbags, cliff, poles) were red above a thin band of ground neighbours = not voxelized: I had excluded every VS with a `VSBones` buffer, but Fox uses it for static props; (2) 8.4M draws voxelized vs 2.7M skipped and flickering ground: my per-upload matrix cache ran out of slots; (3) triangular yellow patterns on terrain = coverage holes of single-voxel rasterization (needs a dilated read or conservative raster); (4) instanced draws are not hooked at all. Fixed in run 2: every VS with `cVSScene` is voxelized (characters too, the grid is rebuilt every frame), matrices cached by camera content, scene-upload lookup falls back across contexts, `DrawIndexedInstanced` hooked.

### Feasibility run 2 (human 2026-10-08, night camp, 5 screenshots): PASSED

**VERIFIED:** with every static VS voxelized, the instanced hook and camera-keyed matrices, the debug view is almost entirely green: terrain, rocks, trees, grass, fences, Snake. The remaining red is geometry thinner than a 0.5 m cell (telephone pole, fence post tops, barbed wire): single-sample rasterization misses it. Yellow triangles on slopes: the surface crosses several voxels per column, only the centre one is written; the other axes and a one-voxel dilation on read cover it. Built: hardware conservative rasterization (D3D11.3) with fallback. Not yet measured: GPU cost of the extra draws (human to report FPS on/off). Next if the cost is acceptable: albedo/normal capture into the volume, direct lighting injection, tracing.

### Step 2 built (2026-10-08): ray-traced AO / sky shadowing against the voxel world

`voxel_ao_cs.hlsl`: half-res, 12 cosine rays per pixel around the world-space normal, 16 steps each (packed near the surface) through the occupancy grid, hit weight 1 - t/reach; per-pixel ray rotation (IGN), the existing depth-aware GI blur/upsample smooths it, no history. Raises the occluded fraction (alpha) of the GI target, which the combine already applies to ambient (sun split by `ao_indirect_only`); works with GI off (same alpha-only path as ADR-0036's sky shadowing). Unlike ADR-0036 it sees off-screen roofs and walls because the occupancy comes from Fox's draws, not the depth buffer. Settings `[voxel_gi] rt_ao, rt_ao_strength, rt_ao_radius`, menu live. Limits: 0.5 m cells (no fine contact detail, SSILVB keeps that), lamps are scaled too (non-sun diffuse), thin geometry relies on conservative raster. Human test pending.

### Step 3 built (2026-10-09): AO quality pass, applied to the ambient light only

Human feedback on step 2 ("doesn't look bad, can be vastly improved"; blocky, noisy, wrong places darkened, too weak; priority: AO quality first). Changes: (1) occupancy -> smooth density volume (`voxel_dens_cs.hlsl`, R8 3D, self + 0.25 per face neighbour) traced with trilinear sampling and transmittance `exp(-k * sum(density * dt * (1 - t/reach)))` instead of binary hits; (2) 16 rays, edge-aware 5x5 blur by depth and normal at half res (`voxel_ao_blur_cs.hlsl`) and an edge-aware 4-tap upsample (still no history); (3) **applied at Fox's ambient upsample draw** (`BilateralUpscale2x2` `21753ba508632260`, FINDINGS "Ambient source"), which writes the whole ambient into both full-res light buffers before any lamp or the sun: a multiply-blend fullscreen pass (`voxel_ao_apply_ps.hlsl`) darkens ambient diffuse and 70 % of that on ambient specular, so lamps and sun are never dimmed and GI on/off is irrelevant; the step-2 combine-stage path was removed; (4) contrast power (default 1.5) and strength/reach sliders. Scene constants come from the upsample pass's own cPSScene when it holds the inverse view (else a CPU-inverted copy); logged which path. **HYPOTHESES to verify in game:** the upsample pass binds a 480-byte cPSScene at b2 and a full-res depth SRV (both found at run time; counters "Ambient passes run / skipped" in the menu). Human test pending.

### Step 3 VERIFIED (human 2026-10-09): ambient AO runs

After the depth fix (Fox binds its depth as R32G8X24 twice, depth view `R32_FLOAT_X8X24_TYPELESS` + stencil view; pick by view format), the log shows `voxel AO uses the upsample pass's own scene constants (inverse view)` and `voxel AO compiled`. Human: "It's working. Tons of improvements to make (like draw distance, some light leaks, etc) but it works." **Finding:** no `conservative rasterization` log line: `CreateRasterizerState2` with conservative raster is not available on the game's device (likely its feature level), so thin geometry relies on plain rasterization. Next: ADR-0039.

### Honest limits

Voxel size 25 cm to 2 m (nested levels) leaks light through thin walls; rooms never seen are empty; extra draws cost GPU time (estimate 1-3 ms for voxelization, spread: static chunks could be cached once voxelized, later); about 3-5 ms total for the full pipeline.

---

## ADR-0036 — "Pseudo-Lumen": a world-space radiance cache for off-screen and far-field indirect light

**Status:** proposed (human 2026-10-08: "continue with the pseudo Lumen"); milestone 1 not started
**Date:** 2026-10-08
**Phase:** 5b/6 (ADR-0033 step 5 "ambient takeover", backlog B4)

### Context

What we have: SSILVB (screen-space bounce + AO, ADR-0029) on top of Fox's ambient (SH probe volumes + sky SH, half res, FINDINGS "Ambient source"). Its limits are the ones every screen-space method has: nothing off screen or behind the camera contributes, light that left the screen vanishes with a camera turn, and Fox's probe ambient is baked/coarse and ignores sun, lanterns and weather. The two blockers named when this was first discussed are now answered: (1) the ambient source is known; (2) a *world-space* cache needs **no motion vectors** (the grid does not move with the camera, only its window does), and the deferred passes hold the inverse view with the eye position (FINDINGS "cPSScene [8..11]"), so world positions are available per pixel.

### Decision (what "pseudo-Lumen" means here)

A camera-centred, toroidally addressed 3D radiance clipmap (not triangle tracing: this is D3D11 with no scene geometry):

1. **Inject** (compute, every frame, ~1/4 of the pixels): world position from depth + inverse view, voxel index; accumulate this frame's *lit* surface radiance (Fox diffuse light x albedo, plus our shadowed sun and lamps) and a surface-presence/opacity weight in a uint fixed-point buffer (InterlockedAdd, D3D11 has no float atomics).
2. **Resolve** (compute): blend the accumulation into a persistent RGBA16F volume (RGB radiance, A opacity) with an exponential history (rate by distance), clear slices that scroll out of the window, build 3-4 mips (clipmap levels: 1 m / 2 m / 4 m / 8 m voxels, ~64 voxels per side each).
3. **Gather** (compute, half res, replaces/extends the SSILVB far term): per pixel 6 cones over the normal hemisphere marched through the mip chain (opacity-weighted, sky fallback = Fox's sky SH where a cone leaves the volume or finds no opacity). Result is added where SSILVB has no hit, and as the fallback for ambient takeover (scale Fox's probe term down by how well the cache covers the pixel).
4. **Lights:** lanterns, lamps and fires already add into Fox's light buffer, so they feed the cache for free: that is the bounce from every light the human asked for. The local-light shadows (ADR-0035 B1) keep them from lighting through walls.

### Milestones and gates

| # | Work | Gate |
|---|---|---|
| M1 | Inject + resolve + a debug slice view (menu), world-position check | The slice shows the lit world where you stand and does not swim when the camera moves/turns (static world = static voxels) |
| M2 | Gather (cones) added as a separate buffer, indirect-only view | Light from behind the camera / off screen visibly bounces onto shade; no flicker on camera turns |
| M3 | Combine integration, ambient takeover scale, sky fallback | A/B vs Fox + SSILVB only; shade no longer flat; no light leaks through thin walls at gate distance |
| M4 | Tuning, cost, per-area (Afghanistan / Africa / MB, day / night / rain) | cost <= 1.5 ms at 1440p; settings in menu with reset |

### Risks (honest)

- Light leaking through thin walls and foliage (voxel size 1 m): mitigated by opacity from depth, larger leak near coarse mips; will never be perfect.
- Surfaces seen only from one side are cached from that side only: backfaces/inside rooms fill in over a few seconds of play, not instantly.
- Cost: inject + resolve + 6-cone gather is the budget item. Fallback levers: half the cones, fewer clip levels, quarter-res gather.
- Moving objects (Snake, enemies) smear into the cache: they are excluded by the object-velocity mask if available, else tolerated (low history rate near the camera).
- Not hardware ray tracing and not Unreal's Lumen: no screen-independent specular reflections, no emissive meshes that never appear on screen.

### Amendment 2026-10-08 — no temporal effects by default (human: "I'm trying to avoid smear/temporal effects")

The cache is **per-frame by default**: the volume is rebuilt from this frame only (no history blend, no ghosting, nothing to smear). Gain: a far-field, noise-free bounce much wider than SSILVB's 5 m. Cost: no light from off screen or behind the camera. **Persistence is an opt-in menu toggle (default off)**: history only for static surfaces (objects excluded from injection), fast rate, and stored voxels are dropped where the new frame disagrees strongly (lamps, time of day, doors). M1 and M2 are built per-frame first; persistence is added at M3 only if the human judges the off-screen light worth any lag.

### Amendment 2026-10-08 (2) — the human's reference is Skylighting (Community Shaders, Nexus SSE 139352)

Human: "I meant something like this". Skylighting = **large-scale sky occlusion** (world-space ambient occlusion from the sky): a camera-centred grid of sky-visibility SH, baked progressively over frames by rasterizing static geometry from many sky directions, read by every lit surface, so ground under roofs, canopies and dense woods gets darker ambient; also used for wetness (no puddles under cover) and sky reflections. Dynamic objects only receive it. It is meant to be combined with SSGI (what we have: SSILVB). Fox's own ambient (baked SH probes) does not follow trees/roofs dynamically, which is why shade looks flat.
Mapping to our plan: the grid built in M1 also stores a surface-presence (opacity) count per voxel; **M2 becomes "sky visibility"**: from each voxel march a set of upward directions through the grid (opacity-weighted) and store the visible fraction (+ dominant direction), then scale Fox's sky/probe ambient by it (M3 = ambient takeover, wetness/reflection occlusion later). Radiance bounce (M2b) is secondary.
Limit of the per-frame mode (no history): only surfaces on screen fill the grid, so a canopy above the top of the screen is unknown when you look down at the ground under it. Skylighting avoids this with temporal accumulation (static geometry only). Honest recommendation: per-frame by default; for sky visibility the opt-in **persistence of static-only occupancy** (no radiance history, so nothing glows or smears, only "a surface was here") is the part worth enabling; to be judged by the human at M2.

### Result 2026-10-08 — M1 passed, M2 not worth it, cache off by default

M1 (human in game): grid lines stay glued to the world, the only magenta is the far background beyond the 9 m level window. M2 sky shadowing (built, per-frame): human judgement "the gains do not make up for the issues" (it fades when the roof is off screen, and it darkens lamp light too). **Decision:** `[radiance_cache] enable = 0` and `sky_occlusion = 0` by default; code stays in the tree (radiance_cache_cs.hlsl, sky_vis_cs.hlsl, radiance_cache.hlsli) for a possible persistent version later. Wide-range bounce from the cache (old M2b/M3) is not pursued: per-frame it sees the same screen as SSILVB, so the gain over SSILVB's 5 m is small for the cost.

### First step proposed

M1 only, with a debug view, so we can SEE whether world positions and the clipmap scroll are right before any lighting changes. No gameplay-visible change until M3.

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

**2026-10-22:** written as ADR-0059 (proposed; queued after RTGI v3).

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

### Amendment 2026-10-11 (4) — consolidation step 1 after the water review: nothing deprecated compiles at launch, bytecode cache

Water review (plan file `~/.claude/plans/do-a-full-analysis-replicated-gosling.md`, approved by the human): `water_prepare_locked` compiled and allocated every river generation on the first water draw, with `D3DCompile` and no cache: ~37 compiles (the near ocean shader alone 22 s with fxc), eight 512^2 textures for the shallow-water solver nobody switches on, the v1 river shaders, the v2 hull / domain shaders. Keep-old-work (ADR-0040) says keep them, not pay for them every launch.

Decision: (1) **bytecode cache** (`water_compile_entry`): the compiled blob is stored in `mgsvcs_cache\` in the game folder under a key of the source text, every `.hlsli` in `mgsvcs_shaders\` (includes resolve from there; hashed once per launch), the macros, the entry and the target; a hit skips `D3DCompile`. `[water] shader_cache = 0` compiles every launch. A rollback leaves the folder behind (harmless, not in the deploy manifest). (2) **Lazy preparation**: v1 river shading (`water_prepare_river_v1_locked`, [water] river = 1), the shallow-water solver (`water_prepare_swe_locked`, simulation = 1), the v2 hull / domain shaders (`water_prepare_tess_locked`, river_3d = 1) and river v3's opt-in domain shader (`river3_prepare_ds_locked`, river3_displacement > 0; `river3_surface_ready` no longer needs it) are compiled the first time a river draws with the switch on. (3) Every prepare stage logs `water shaders (<stage>): N compiled in X ms, M from the cache`, and the launch logs what was deferred. Behaviour with everything at its defaults is unchanged; the first river draw after switching a deprecated path on pays its compile once (logged).

Verified: builds; the log lines are the measurement (cold launch: compiled count and ms; warm launch: all from the cache). UNVERIFIED in game until the next launch's log is read. Not done yet (steps 2-3 of the review): the ocean's in-game cost and presets, one SSR helper.

### Amendment 2026-10-11 (5) — consolidation step 2: the ocean measured in game, water in the Performance list, presets

The review found the ocean had never been timed in game (offline 1.7 ms, over the 0.7 ms budget) and the menu's Performance list said "the water is not in this list yet". Decision: the river v3 timestamp profiler (`mgsvcs_river.h`) grows to eight slots and is armed by `river3_profile` or the menu's Measure; the ocean path times its per-frame compute (legs / field / spray + FFT), the 3D grid + spray draw, the scene copy and the caustics surface map at the combine; every slot keeps a smoothed ms value. The Performance menu lists the seven water lines under the lighting passes (river lines at a river, ocean lines at sea), and the ocean's 5 s log line carries `gpu ms per frame: compute, draw, copy, caustics map`. **Presets** (`[water] preset`, menu "Preset"): Performance turns off the ocean SSR, the sun glitter, the spray, the legs' interaction field, the reflection occlusion, the river's 4 cm ripple solver and its scene reflections and halves the flow sweeps; Quality turns them all on at their defaults; Custom (the default) leaves the keys as they are. No cost is claimed for either until the log / menu numbers exist (`bench_report.md` then). UNVERIFIED in game.

### Amendment 2026-10-11 (6) — consolidation step 3: one screen-space reflection march for the ocean and river v3

Three SSR implementations (ocean `TraceSsr`: screen-space steps with a thickness test, which let rays jump through legs and cliffs; river v3 `R3Ssr`: world-space steps, bisected crossing accepted only when the gap closes; the v1 river's `RvSsr`) become one: `WSsrTrace` in `water_common.hlsli` is river v3's march. It fetches the raw scene colour itself, with the ocean's optional roughness blur (five taps) and its "still behind something solid at the end" fallback (what is in front, returned with a negative weight; the ocean dims it and keeps the old 0.8 x 0.6, the river treats it as a miss as before); the callers only decode (river: Fox's cubic, ocean: gamma + tonemap inverse). Why the fetch lives in the helper: fxc raises X4000 ("potentially uninitialized", under `/WX` an error) for a texture fetch in the caller at a uv the helper returned, whatever the helper's shape (out parameters, inout, struct, packed float4, no `break`, no texture parameter: fourteen variants tried); a fetch inside the helper compiles clean. The v1 river keeps its own copy (deprecated, lazily compiled, untouched).

Verified: fxc `/WX` on the three shaders (the near ocean PS now compiles in 5 s instead of 22 s); river v3 bit-identical in the emulator (SSR debug view on both captures and the full v3 frame: 0 pixels differ); ocean preview (`tests/run_water_preview.bat`, synthetic strut): 0.22-0.28 % of the pixels change in the two frames where SSR runs, max 90 / 255, the other four frames identical. UNVERIFIED in game (Mother Base: the struts and the platform in the sea).

---


### Amendment 2026-10-12 (7) — caustics in step with river v3 and our lighting

Human 2026-10-12: the caustics "do not look good, either the movement or the way they are reflected"; asked whether it is a lighting or a water problem. Review (code): mostly water. The caustic surface map (`water_surface_cs.hlsl`) was built from the old river path (Fox's straight authored flow, the v2 procedural waves), so the light net on the bed ignored river v3's solved flow (which bends round rocks), its waves, wakes and 4 cm ripples, and renewed on its own 1.6 s cycle with its own in-place shimmer while the visible ripples renew every 2 s: the bed light pulsed out of step with the surface. The reflected light (rocks, bridges, Snake's legs) used Fox's sun colour, Fox's single shadow tap and a 3 x boost of its net. The lighting coupling was only the sun light the under-water term multiplies (our sun pass's split, already in step). Decision, four switches (`[water]`, menu Water > Caustics; flags on top of g_w13.x = 1, so readers that test > 0.5 are unchanged): `caustics_river_sync` (bit 2: v3's solved flow in the map, the same 2 s two-phase cycle and phase, the net's in-place evolution x 0.3), `caustics_river_waves` (bit 4: v3 waves + wakes instead of the v2 procedural waves in the map, v3's fine ripples' curvature added under water within 9 m), `caustics_reflect_sync` (bit 8: reflected light uses the sun pass's own shadow filter and settings at PS b9, the atmosphere's sun colour (transmittance LUT at t24, the sun pass's maths), and the atmosphere's diffuse-sky fade (g_sunP3.x) on shadows and on both caustics' contrast), `caustics_reflect_boost` (bit 16: keep the old 3 x net; default off). River inputs come only while v3 drew within the last second (`river3_caustic_inputs`); the combine's extra bindings (b9, t24, t25) are set and restored around the combine draw (`water_caustics_bind_extra`). The reflection march now only finds the water point; the light is computed once after it (inside the loop the shadow filter took the combine's compile from 5.5 s to 14.5 s; now 6.4 s).

Verified offline (`river_africa_walking_combine`, EMU_COMBINE with the flow map, `EMU_CA_FLAGS`): all switches off = byte-identical to the previous caustics; caustics on vs off 6.5 k pixels; sync 7.1 k pixels changed, + river waves / wakes 7.2 k, the reflected net without the boost 281 pixels (the visible change is the net on Snake's legs); the lighting sync has no atmosphere or shadowed water point offline, so its colour / fade / filter parts are untested. Motion (the point of the change) only shows in game. Not verified in game.

### Amendment 2026-10-16 (8) — the sea's reflection through the shared chain

The sea's reflection (SSR, voxel world, sky with the real sky map, reflection occlusion) now runs through `water_reflect.hlsli`, the helper the rivers share (ADR-0037 amendment 24). No change in the image (preview pixel-identical); new debug view 10 "Reflection chain" (red SSR, green voxel world, blue real sky, grey Fox's palette or a blocked ray). `TraceSsr` is gone (its body is the chain's first link); `SkyRadiance` reports how much of the sky is the real one.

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

### Amendment 2026-10-13 — 6.4 clouds: our own volumetric layer (atmosphere stage 5), RDR2 look

**Human (2026-10-13):** "RDR2 look, start C0 recon and the offline preview now." Clouds become stage 5 of the atmosphere system (one weather/air state drives sun, shadows, sky, fog, clouds; memory `project-atmosphere`).

**What we replace (C0, FINDINGS "Clouds"):** Fox's `generativeClouds` is a 4-step march of 3D noise faked from slices of a 2D 512² texture, on a 2 km × 500 m dome around the camera; `constant_sky` is a painted 2048² texture (loaded from disk) on a 3.8 km dome plus a horizon band. Neither has real height, neither is lit by our sky model, and Fox's cloud-shadow texture in the sun pass is a 1×1 white texture in all 7 captures (clear, overcast, rain, twilight, night): Fox draws no cloud shadows.

**Decision (answers the open question):** add ours and fade Fox's out (Fox's draws stay as a deprecated option, per the keep-old-work rule), not an in-place upgrade: Fox's layer has no 3D data to upgrade.

**Model** (`src/shaders/common/cloud_common.hlsli`, `custom/cloud_noise_cs.hlsl`, `custom/cloud_march_cs.hlsl`; written from Schneider 2015/2017 (Nubis), Wrenninge 2013 / Hillaire 2016, no code copied):
- Noise generated at start-up: base 128³ (Perlin-Worley + Worley fbm, stretched to 0..1 after measuring), detail 32³, a 512² weather map (regional coverage / type / wetness / cirrus variation around 0.5, so a weather change only moves thresholds, no map rebuild).
- Shape: the weather map sets *how cloudy a region is*; single clouds come from the 3D noise; coverage is the noise threshold and the threshold rises with height (each puff rounds into a dome); flat bases; type sets thickness (stratus 0.5 km, cumulus 1.6 km, cumulonimbus to the layer top). Rejected along the way (preview): drawing single clouds into the 2D map (extruded walls / spires), multiplying the height profile before the threshold (cones).
- Light: sun through the sky model's transmittance LUT (sunset colour for free) and the earth's shadow; three scattering octaves (a = b = c = 0.5) with a two-lobe phase (g 0.8 / −0.3); a two-stream diffuse floor 1 / (1 + 0.15 τ) (without it rain decks render blue); powder darkening away from the sun; sky light from the sky view LUT (top) and the ground (bottom); rain darkens (albedo, ambient). Air in front of the clouds from the sky model; under an overcast that air turns grey.
- Cirrus: a single-scattering sheet at 9 km from the same noise.
- Fox weather ids → cloud weather (`tests/cloud_preview.cpp` kWx): clear 0.32 cover cumulus + cirrus, cloudy 0.62 towering, rain 0.97 low dark deck, sandstorm 0.35, fog 0.75 low stratus. Starting values, to be tuned in game.

**C1 result (offline, `tests\run_cloud_preview.bat` → `captures/results/clouds/`):** cumulus fields, silver linings toward the sun, orange-lit sunset cumulus, dark grey rain deck, cloud shadows on the ground. Full-resolution march 8-17 ms at 1280×720 on the RTX 4060 laptop, white-noise grain without averaging (the preview averages 8 frames): the in-game path cannot be a full-resolution per-pixel march.

**Next (C2, in game), open for the human:** how to make it affordable without the smear the human dislikes: (a) a world-space sky panorama refreshed a slice per frame (no smear when turning; blurrier near clouds; parallax lag when flying), or (b) quarter-resolution march + reprojection by the clouds' own depth (sharper; the usual game approach, Nubis / RDR2). Composite on far pixels in place of Fox's `generativeClouds` / `constant_sky`, with the sky draw's own tone curve. Then C3 cloud shadows from the same field (sun pass `g_CloudTexture` slot / our sun copy, the fog pass), C4 sky light and reflections.

**C2 (human 2026-10-13: "b, go ahead with the in-game version"), built + deployed 2026-10-13, UNVERIFIED — needs human test.** `src/plugin/mgsvcs_clouds.h` + `cloud_march_cs.hlsl` passes 0-3 (`CLOUD_GAME`):
- At Fox's sky draw (our `sky_dome_ps.hlsl` copy is bound whenever clouds are on, also with the visible-sky blend at 0, where it is Fox-exact): ambient → march one pixel of every 2×2 block of a half-resolution image (rotating over 4 frames) → rebuild the image (last frame's, reprojected through the distance to the cloud base, × (1 − 0.35) + this frame's sample; unmarched pixels drift 6 %/frame toward the quarter image) → store the camera. Camera from that draw's cPSScene on the GPU (rows 8..10 view axes, 20 eye, 21 inverse projection; view +x points left, Fox's negative x scale), sun / moon from the atmosphere state, weather from `g_atmo` (per-weather table, blended).
- The sky copy composites the image (t5) before Fox's tint, height fog, tone curve and sRGB, in Fox's units via the same three-direction match as the model sky (× sun intensity), and writes the cloud opacity to alpha. Fox's `constant_sky` / `generativeClouds` draws are skipped while ours drew within 250 ms ("Game's clouds too" keeps them); Fox's stars get blend INV_DEST_ALPHA (× cloud transmittance).
- Offline check of the game path (`tests\run_cloud_preview.bat temporal`: Fox-style camera rows, 24 frames turning 1.5°/frame): matches the full-resolution reference, mean |Δ| 1.1/255, no misregistration or smear; softer fine detail (half resolution).
- Menu "Volumetric clouds" (off by default, per the one-layer-at-a-time rule), INI `[clouds]`. Needs the physical sky model (atmo pass) running. Cost not measured in game; the march is ~1/4 of the preview's full-resolution cost at the game's half resolution.

### Amendment 2026-10-24 — a steadier cloud image (review items 5-9; human: "do it", then the stability rule: "I want something stable with no artifacts") — REVERTED 2026-10-25

Four switches, each its own, off by default (`[clouds]` and developer tools > NOW TESTING > "Clouds: steadier image"); none
changes a still frame's look. Shader row `g_cStab` in `cloud_common.hlsli` (17 rows).
1. `cut_reset`: pass 2 drops the history when the camera moved > 25 m or turned > 30 deg since last frame (cutscene cuts,
   loads, teleports); continuous motion never trips it (72 m/s or 1 deg / frame in the tests).
2. `own_distance`: pass 1 writes each marched pixel's (opacity x distance, opacity) over every layer (volume, mid-level
   sheet, cirrus; R32G32 quarter image), pass 2 reprojects through that distance (its own where marched, else the opacity-
   weighted nearest samples) instead of the cloud base's; the base where the sky is clear.
3. `blue_noise`: the step offset from our 64 x 64 blue noise (`tools/make_bluenoise.py`, void-and-cluster, seed 7, written
   from the paper: `src/plugin/mgsvcs_bluenoise.h`) over this frame's marched pixels, shifted each frame at random (1) or by
   the golden ratio (2).
4. `noise_mips`: the noise volumes get mip chains (made once, level 0 unchanged) and the march reads the level where a texel
   falls under the pixel's footprint at that distance (base 55 m, detail 16 m texels: only far clouds; shadows and the sky
   light keep level 0).
Gates (offline, `tests/cloud_preview.cpp stability`: the game path against references = the full-resolution march averaged
over 16-64 jittered frames at each camera; "flicker" = % of pixels whose visible value changes > 3 % per frame, as the
in-game flicker meter; gate declared before the run: >= 10 % better on its own target, no scene > 5 % worse):

| variant | still: flicker / error | heli 72 m/s | storm drive | cut 120 deg f+1 / f+4 | cut overlap f+1 / f+4 | far: flicker / error |
|---|---|---|---|---|---|---|
| as before | 3.08 / 1.77 % | 1.81 % | 2.75 % | 3.16 / 2.28 % | 8.15 / 5.39 % | 3.26 / 1.43 % |
| cut reset | same | same | same | same | **4.31 / 3.05 %** | same |
| own distance | same | 1.80 % | **2.57 %** | same | **5.71 / 3.98 %** | same |
| blue, golden | 3.30 / 1.61 % | 1.81 % | 2.75 % | 3.18 / 2.23 % | 8.12 / 5.35 % | 3.69 / 1.30 % |
| blue, random | 3.02 / 1.77 % | 1.81 % | 2.75 % | 3.14 / 2.32 % | 8.14 / 5.39 % | 3.12 / 1.44 % |
| noise mips | 2.86 / 1.81 % | 1.83 % | 2.83 % | 3.14 / 2.28 % | 8.14 / 5.40 % | 3.10 / 1.46 % |
| all, random | 2.80 / 1.81 % | 1.83 % | 2.64 % | 3.11 / 2.30 % | 4.24 / 3.04 % | 2.97 / 1.47 % |

Verdicts: **cut reset PASS** (-47 % after a cut between overlapping shots; a 120 deg cut already lost its history to the
reprojection, so the review's "~10 frames of ghosts" holds only for overlapping shots); **own distance PASS** (-30 % after
the overlapping cut, -6.5 % driving past storm towers, nothing worse); **blue noise FAIL** (golden: less error but +7 % /
+13 % flicker, as each pixel's successive samples land on opposite sides of the mean; random: -2 / -4 % flicker only);
**noise mips below the bar** (-7 / -5 % flicker, +2-3 % error: softer far detail). Recommended on: the first two.
G0 (all four off, 14 preview shots + the 24-frame game path against the pre-change build): worst 1 / 255 in 1-9 values
per still image and 203 in the game-path run (float rounding of the reordered shader), the ADR's <= 1 / 255 rule. fxc: march
pass 1 6.2 s against 5.3 s for HEAD measured at the same time (machine under load; 1.8 s for HEAD the day before).
Built + deployed 2026-10-24 16:34 (asi md5 7466f9ac); in game UNVERIFIED; card `tests/human/cloud_steady_card.md`.
**REVERTED 2026-10-25** with the ADR-0044 cloud light path (human: "Revert the clouds/sky before all those new changes"):
the four switches, `g_cStab`, the blue-noise table (`mgsvcs_bluenoise.h`, `tools/make_bluenoise.py`), the noise mips and the
per-layer distance target are gone; the code is kept in `analysis/archive/clouds_light_path_2026-10-24/` (`my_changes.patch`
re-applies it). The offline verdicts above stand if the work is picked up again (cut reset and own distance were the two worth
having).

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

### Amendment 2026-10-23 — the bounce checked against the path tracer: 1.75x too bright; the voxel GI, not this pass, carries it (rt_gi_intensity 0.2 fits)

- **Human** (after the AO stand-in, ADR-0014): "GI I would say could be a bit less bright tho, but compare it with path
  tracing". Their install: `[ui] bounce_strength = 1.5` (the 2026-10-16 fit, ADR-0044 amendment A2 step 2: one scene,
  2560 x 1440, the game's AO pass running).
- **What changed since that fit:** the ray-traced stage is archived (ADR-0060), and the game draws no AO pass at the 1080p
  desktop, so the AO is the bitmask alone (`ao_strength` 1.0), lighter than the game's AO x bitmask. HYPOTHESIS: part of the
  extra brightness is the AO, not the bounce.
- **The six saved snapshots with a path-traced truth (2026-10-18 .. 10-20) cannot answer it (VERIFIED):** every one has the
  rays owning the shade (GI radius -0.10 = the 10 cm contact band only, strength 18.7, Fox's ambient replaced by ours), so
  their GI target is not today's 5 m screen-space GI.
- **Measured (2026-10-23, VERIFIED offline):** three plugin snapshots the human took in today's set-up (Afghanistan outpost,
  1920 x 1080, GI strength 1.5 at 5 m, the AO stand-in): `20261023_131609` (under a tent), `_131632` (open ground, a tree,
  cliffs), `_131724` (a watchtower, a tent, crates). Truth: `tools/ref_run.py`, 128 spp, 3 bounces, 2 seeds (they agree to
  0.02 %). The shade rebuilt at other strengths from each snapshot's own GI target (the bounce is linear in the strength:
  `ssilvb_cs` multiplies by it and divides it back out of the multi-bounce feed). Scores: median of the 3 scenes.

  | bounce strength | level (1 = truth) | per scene | placed (within 25 %) | mean abs log2 |
  |---|---|---|---|---|
  | 0 | 0.87 | 1.15 / 0.79 / 0.87 | 45 % | 0.50 |
  | **0.3** | **1.07** | 1.27 / 0.92 / 1.07 | **64 %** | **0.357** |
  | 0.4 | 1.13 | 1.31 / 0.96 / 1.13 | 63 % | 0.355 |
  | 0.5 | 1.20 | 1.35 / 0.99 / 1.20 | 55 % | 0.40 |
  | 1.0 | 1.54 | 1.56 / 1.18 / 1.54 | 32 % | 0.70 |
  | 1.5 (the human's) | 1.75 | 1.75 / 1.35 / 1.88 | 25 % | 0.97 |

  - A stronger bitmask AO does not beat it: x1.5 with 0.6 scores 1.13 / 60 % / 0.373; x2 with 0.7 scores 1.05 / 52 % / 0.436.
  - Colour: the truth's sky light is bluer (b/g 1.10 / 1.56 / 1.31); ours at 0.3 is 1.02 / 1.31 / 1.16, at 1.5 0.92 / 1.11 /
    0.92. Less bounce means less warm ground light, so closer.
  - Left at 0.3: under the tent the shade stays 1.27x too bright even with no bounce at all (1.15x). That is the game's
    ambient under cover, not the GI.
  - Pictures: `captures/results/gi_strength_1023/gi_strength_compare.jpg` (ambient light only, truth / 0.3 / 1.5).
- **Correction, same day (VERIFIED offline): the table above scaled the whole GI target (t14), and that target is 97-98 %
  the voxel GI.** In the human's install the voxel GI (ADR-0039 step 5, `[voxel_gi] rt_gi = 1`, `rt_gi_intensity = 1.0`, a
  software cone trace through the voxel world, not the archived hardware rays) merges into the same target:
  t14 = share x this pass + the voxel bounce, share = lerp(0.6, 1, saturate((z - 10 m) / 10 m)) (`voxel_gi_blur_cs`).
  - Split per pixel with `tests/emu/gi_emu.cpp` (this pass's own shaders on the snapshot's inputs; its AO matches the game's
    t14 alpha in all three scenes: 0.335 / 0.332, 0.332 / 0.326, 0.338 / 0.331): this pass is 3.1 / 1.4 / 1.9 % of t14.
  - So `bounce_strength` (this pass) moves the level by at most 0.03 from 0 to 3. The knob that matches the truth is
    **`rt_gi_intensity` 0.2**: level 1.06-1.10, placed 64-65 %, |log2| 0.355 (any bounce strength 0-3). Voxel GI off: level
    0.87-0.91 whatever this pass's strength, placed 44 %.
  - The human's `bounce_strength` was set to 0.3 on the first reading: harmless (within 1 %), not the fix.
  - Human: "Set [voxel_gi] rt_gi_intensity to 0.3 in my install instead, a bit less of a change, so I can judge it in
    game." Set 2026-10-23 (offline score at 0.3: level 1.17, placed 60 %). Repo default stays 1.0 until the human's verdict.
  - Menu (human: "instead of screen-space GI just have GI, and allow user to set on and off"): the Light row is now
    **Global Illumination** ON / OFF (`[ui] bounce_light`, same switch: OFF also zeroes the voxel bounce, `bounceOff`),
    and Advanced > **Bounce strength** drives the voxel GI (`g_vxGiIntensity`, 0-2, saved to [ui] and [voxel_gi]
    rt_gi_intensity). This pass keeps `[gi] intensity` (developer tools; the human's was a stale 6.0, set to 1.5).
  - HYPOTHESIS (LIKELY): the 2026-10-16 fit (A2 step 2: "the bounce scales ~linearly with the strength") made the same
    attribution: it scaled t14 by 1.5 / 6 = 0.25 and then lowered this pass alone. That would leave the voxel bounce at
    full strength since, and explains the "5x" difference noted above.
- **Resolution (the human: "the res shouldn't matter"), VERIFIED offline for this pass** (`tools/gi_res_check.py`, the
  three snapshots, inputs point-sampled to 1280 x 720 and 960 x 540, 8 frames for the multi-bounce): the mean bounce is
  1.000-1.039 / 1.010-1.038 of 1080p, the AO 1.004-1.017. Past 40 m it is 3-14 % brighter at the lower resolutions: the
  march's 20-pixel minimum (`stepRadius = max(radius x scale / z, steps)`) reaches farther in metres there. The voxel GI is
  resolution independent by design (LIKELY, code: per-cell average of the injected pixels, `count` in
  `voxel_rad_inject_cs` / `voxel_light_cs`; cones in world space); not emulated.


### Amendment 2026-10-24 — indoors: the room is already as bright as the truth, but lit by the wrong light

Human: "The VoxelGI or AO isn't strong enough ... on interiors where a small breach of light enters, it should bounce to
the entire room with the colour of the thing reflecting the light". Data: the two room snapshots of ADR-0063 amendment 1
(screen GI 2.1 with multi-bounce 1.0, voxel GI 0.3, GTAO x bitmask AO). `tools/gi_interior.py`, `tools/gi_interior_mix.py`,
pictures in `captures/results/interior_gi_1024/`. All VERIFIED offline on these two frames of one room:
- **Level:** with no GI of ours at all, the game's ambient x our AO already gives 0.97-1.01x the truth's ambient (sky +
  bounce; 9 x 9 box median). Our GI as captured makes it 1.48-1.73x, voxel 1.0 2.3-2.8x. Nothing is too weak in energy.
- **Kind of light:** in the truth, bounce is 50-62 % of the room's light and warm (r/g 1.25-1.41, b/g 0.77-0.84); the sky
  only reaches the room near the openings. The game's ambient is a flat, neutral fill (mean 3.8x the true bounce, p95/p50
  2.0, r/g 1.04 b/g 0.99) that stands in for both. Our voxel GI brings 60 % of the true bounce but lopsided (a glow on the
  right wall and ceiling, little on the left wall and the floor; p95/p50 10.7 against the truth's 5.4) and too orange
  (r/g 1.51, b/g 0.59 at 0.3; more orange with strength). The screen GI is smooth but ~10 % of the true bounce.
- **No mix of the existing parts fits the shape:** game ambient x 0.2..1, voxel x 0..1.5, GI saturation 0.6 / 1: placed
  (within 25 %) never above 33 %. Level and colour can be matched (ambient x 0.3, voxel 0.3, saturation 0.6: level
  1.01 / 0.83, r/g 1.24 b/g 0.75), not where the light falls (26 %).
- **The truth misses some sun (VERIFIED):** the game lights 1.3 % of the room with direct sun, the rebuilt scene only 0.6 %
  (a subset): something in the rebuilt geometry blocks sun that the game lets in. So the true bounce is underestimated here;
  the gap to the game's flat fill is if anything larger. To fix before calibrating (tools/ref_unbury.py, or find the blocker).
- **Meaning:** indoors the shade is the game's own fill light, not bounce. A stronger voxel GI only adds an orange glow in
  the wrong places. What would match the truth: the game's fill dimmed by how enclosed a point is (sky only near the
  openings), and a bounce that fills the room evenly. The interior calibration of 2026-10-16 ("keep today's look", with the
  ray-based lift since archived) is the earlier decision this revisits: the human's call.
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


### Amendment (2026-10-23): our AO no longer depends on the game drawing its own SSAO pass

- **Human:** "the gtao is not working right now (it worked in the past)", then on the resolution: "the res shouldn't matter,
  it should adapt to every res / frame-rate / etc".
- **Found (VERIFIED, game log, FINDINGS "GTAO missing..."):** since the morning of 2026-10-23 the game drew no SSAO generate
  pass at all.
  - Same sessions: the desktop's 1920 x 1080, borderless, with the game set to 2560 x 1440.
  - `range_mult`: ruled out.
  - Our GTAO lives inside that pass (a bind-time swap of its pixel shader, then the game's blur and upsample), so it never ran.
- **Decision:** when the game has not bound its AO shader for half a second, the GI pass's visibility-bitmask AO stands in.
  - That AO is our own compute pass at the combine (ADR-0029), independent of the game's passes and of the resolution.
  - With the GI on, the combine takes the bitmask instead of the missing input (`ao_source` forced to 1 while it lasts).
  - With the GI off, the GI pass runs for its AO alone (no bounce, ambient level 1).
  - When the game draws its pass again, GTAO is back in it.
  - Code: `mgsvcs_core.cpp` `g_aoFoxTick` (set in HookPSSetShader's AO swap) and `aoStandIn` at the combine. The developer
    tools' AO section shows which AO is live; the log says when it switches.
- **Not done:** GTAO itself as a stand-alone compute pass. The bitmask AO is the same horizon idea with thickness, and the
  stand-in uses it. If the human wants GTAO's own look everywhere, port the generate shader to a compute pass at the combine.
- **Tested in game (2026-10-23):** log VERIFIED (the game again drew no AO pass; the stand-in was on from the first lit frame).
  Human: "It works great." Also: "GI I would say could be a bit less bright tho, but compare it with path tracing" (the GI
  strength check against the path tracer is in ADR-0029's amendment of the same day).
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
