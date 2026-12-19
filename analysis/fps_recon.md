# FPS mode recon (ADR-0076 F0, 2026-10-30)

Ghidra queries: `tools/ghidra/queries/fps_f0_1..8.txt` (reports in `analysis/raw/ghidra/`, gitignored). Offline table:
`tools/fps_head_table.py` -> `src/plugin/mgsvcs_fps_head.h`. In-game probe: `src/plugin/mgsvcs_fps.h`, `[fps] probe = 1`.

## 1. The game's own player camera (static, VERIFIED unless marked)

| What | Where | Evidence |
|---|---|---|
| Player | `*(exe+0x2a82c28 + 8)` (FUN_140aec8d0 returns the holder) | ghidra_recon.md §10, every Player.* Lua function |
| **Camera controller** | **player + 0xB8** | every Player.*Camera* Lua function below reads it |
| `Player.RequestToSetCameraRotation{rotX, rotY, interpTime}` | FUN_1409daf90: degrees x pi/180 (DAT_142a66f18), then controller vtable **+0xE0** with { interpTime, 0.4, 0.8, flags 0x400126, rotX, rotY } | decompiled |
| `Player.ChangeCameraParameter{offset, distance, focalLength, rotVelMaxX, rotVelMaxY}` | FUN_1409d0b90 -> controller vtable **+0x2A0** with a mask of the given fields | decompiled. **rotVelMax = the camera's turn-speed cap** (a responsiveness lever) |
| `Player.SetAroundCameraManualMode(bool)` / `...Params{offset, distance, focalLength, focusDistance, rotationLimitMinX/MaxX, aperture, target, targetIsPlayer, targetOffsetFromPlayer, rotationBasedOnPlayer, interpImmediately, ...}` / `UpdateAroundCameraManualModeParams()` | FUN_1409dcd80 / FUN_1409dce00 / FUN_1409e1800: globals at exe+2c1c0c0..2c1c1e4 (flags byte 2c1c1e4: bit 0 manual on, 1 update, 2 targetIsPlayer, 4 rotationBasedOnPlayer, 7 interpImmediately); controller +0x1F0 / +0x200 = collision-ignore object | decompiled |
| `Player.RequestToSetCameraStock{direction}` | FUN_1409db0d0: controller **+0x32C bit 3** = shoulder side | decompiled |
| `Player.SetEnableDOFInSubjectiveCameraAtGen7` | FUN_1409de050: byte exe+2c1c2aa bit 1 | decompiled |
| Lua enum `PlayerCamera` | Around 5, (unnamed, DAT_1422992c8) 2, **Subjective 1**, Vehicle 3 | FUN_1409d3630 |
| `PlayerDisableAction` | SUBJECTIVE_CAMERA 0x200, LOOK_CAMERA_DIR 0x8000, BEHIND 0x2000, RIDE_VEHICLE 0x1000, ... | FUN_1409d3630 |
| Pad Lua vars | `rightStickX/Y` exe+2c1c084 / 088, `...Direct` 094 / 098, `cameraZoomRate` 0a4 | FUN_1409d3630 (PlayerVars table) |
| Saved vars | `playerCameraRotation` vars+0x12C, `playerRotY`, `playerPosX..` (vars = `[0x142c16920]`) | FUN_140996b70; live or save-only: HYPOTHESIS |
| Gameplay camera struct (photo mode's) | setter at exe+44e960 (no Ghidra function): movaps [rcx+F0] = rotation, [rcx+100] = position; the setter sits in **four vtables** (142157e68, 14215a698, 14215aa28, 14215acf8): several camera classes share it | bytes + ptrs |
| Player world transform | player+0x58 (dirt plugin) -> [+0x10] vtable +0x388(player index) -> record: position +0x20, rotation (quat) +0x60 | FUN_1409dd4e0 (`Player.SetBloodToModel`) |

**Reading:** the controller is the one object the game's Lua uses to turn, place and tune the gameplay camera. Where it
keeps the current yaw / pitch is not in these functions (they post requests): the F0 probe finds it by correlation.

## 2. Snake's head (offline VERIFIED, in game NEEDS the probe)

- Bone 3 = `SKL_003_NECK`, bone 4 = `SKL_004_HEAD` in every player outfit model: fmdl name hashes =
  HashFileNameLegacy of those names (GzsTool). Bind positions identical in all 43 outfits: neck (0, 0.463, 0), head
  (0, 0.534, -0.015) above the pelvis origin. `SKL_004_HEAD` is also hashed by the exe at start (FUN_14206cd90 -> global
  exe+2c93550; who reads it: not found statically).
- 188 rows / 160 index counts of meshes whose bone group holds the neck or head (`mgsvcs_fps_head.h`).
- In game (method VERIFIED by the bike layer, `motorcycle_recon.md` "Plugin layer P0"): each skinned draw uploads
  cVSObject (208 B, rows 4-6 world) and VSBones (3072 B, 32 x 3x4 model-space bone matrices) before its DrawIndexed. Head
  joint = world x palette[slot] x bind. A mesh holding both bones is checked rigidly (joint distance = 7.25 cm).
- HYPOTHESIS: the uploads of frame N arrive after the camera of frame N is set, so the head drives the camera one
  frame late (position only; rotation comes from the mouse).

## 3. F0 questions and how the probe answers them

| Question | Probe output | Pass |
|---|---|---|
| Q1 where the controller keeps yaw / pitch (then: writing it turns camera + aim together) | `fps probe A:` top floats by correlation with sin / cos yaw, pitch and their per-frame changes, with slope (57.3 = degrees, 1 = radians) | one float (or a sin / cos pair) at abs(r) > 0.98 |
| Q2 head joint per frame on the CPU | `fps probe B: head found x / y frames`, height above origin, shake | found in > 90 % of gameplay frames |
| Q3 how the body follows the camera today | `fps probe B:` body vs camera yaw (mean), lag of the body's turn behind the camera's | a number (baseline for F1) |

Not answered by F0a (needs the write test F0b, after Q1): writing the angle field turns the aim too; setting the body's
facing directly.

## 4. F0a run 1 (2026-10-30 ~13:50, human played via remote desktop; log lines 784057-784429)

- **Controller:** two instances seen (mission change), both vtable **rva 23b8250**; no readable heap pointers in its
  first 0x200 bytes (0 sub-objects), so only its own 4 KB were scanned.
- **Q1 pitch: VERIFIED.** ctrl **+0x268, +0x270, +0x278** = -(camera pitch) in radians: r -1.000, slope -1.000 over 6 080
  moving-camera samples. Limits seen +-1.396 (+-80 deg). Three copies (HYPOTHESIS: target / current / previous).
- **Q1 yaw: NOT FOUND YET.** No float tracks the per-frame yaw change (best r -0.70, ctrl +0x2AC / +0x7E4, both 0 when
  still, slope -0.99: LIKELY the per-frame rotate INPUT, i.e. how far the camera turns this frame). sin(yaw) best
  r -0.91 at **+0x26C / +0x274 / +0x27C**, the floats right after the three pitch copies: LIKELY the yaw in radians
  (each pair = (pitch, yaw)), hidden from the delta test because a radian angle jumps 2 pi when it wraps and the run-1
  delta test only unwrapped degrees. Run 2 adds a wrap-proof test (circular mean of v -/+ yaw).
- **Q2 head: NOT PASSED.** Heads in 3 327 / 8 573 frames (39 %, but the count included menus and loading), 2 652 frames
  with several player-model characters near, head above the model origin -0.45..1.72 m (mean 0.49), shake 1.8 cm.
  Head-only table rows (no neck in the mesh's bone group) cannot be rigid-checked: 209 k neck checks failed against
  292 k heads, so many hits were other models sharing an index count. Run 2: neck + head rows only (125 of 188),
  Snake = the character nearest the view line 0.5-8 m ahead, only frames where the camera moved.
- **Q3 (vanilla baseline, from noisy head picks):** body vs camera yaw 31-49 deg mean; the body's turn rate follows
  the camera's best at 2-3 frames (63-91 ms) but weakly (r 0.24-0.48): standing Snake does not turn with the camera.
- Remote-desktop mouse: no effect on what the probe measures (it reads the game's camera, not the mouse).

## 5. F0a run 2 (F0a-2 build, 2026-10-30 afternoon; log lines 786636-787482)

- **Q1 yaw: VERIFIED.** ctrl **+0x26C, +0x274, +0x27C** = -(camera yaw) in radians, constant offset 0.0 deg: circular
  resultant R 1.000 over 34 571 moving-camera samples while the camera's own yaw spread was R 0.954 (it turned); next
  best floats 0.976. With run 1's pitch: **the controller keeps three (pitch, yaw) pairs at +0x268 / +0x270 / +0x278,
  both negated, radians** (pitch limit +-1.396 = +-80 deg). Which copy the game reads and which it writes: write watch.
- Note: the first ~7.5 min of "live" frames (about 1 100 per 15 s, yaw fixed: camera spread R 1.000) were a menu /
  loading / helicopter scene with no Snake head draws (0 found). The live-frame test counts any camera position change,
  so those frames are not gameplay.
- **Q2 head: PASSED (narrowly).** The last three 15 s windows (gameplay): 423 / 540, 487 / 492, 518 / 537 = **1 428 /
  1 569 frames (91 %)**, gate 90 %. Caveat: 1 059 of the frames with a head had other player-skeleton characters near
  (soldiers share the skeleton and pass the rigid check). Head shake 3.1 cm rms per frame^2 includes switches between
  characters. Head to camera 2.6 m (third person). An exact pick needs Snake's own transform (recon §1, player+0x58
  record: position +0x20, rotation +0x60), read directly next run.
- **Q3 baseline (vanilla):** body vs camera yaw 65-85 deg mean; the body's turn follows the camera's at 2 frames
  (58 ms) when it follows at all (r 0.52).
- Run 1's process kept running after the read (old build, lines 784432-786636): its head counts used the head-only rows
  and are not comparable.

## 6. F0a-3 build (2026-10-30, deployed; log lines "fps probe R" / "fps probe W1" / "W2")

- **R (Snake's own record):** every 2 s the probe calls the getter `Player.SetBloodToModel` uses (obj = [[player+0x58]+0x10],
  vtable +0x388, player index at player+0x218, guarded by __try) and logs its object vtable / getter RVAs. Every
  frame it reads position +0x20 and quaternion +0x60 (rejected unless a unit quaternion). Snake = the draw hit whose
  origin is within 10 cm of that position. Logged: frames with the record, frames with his head, nearest origin
  distance, record yaw vs his draw's world yaw (same facing?).
- **W1 (2 s, once, when the camera turns > 0.8 rad/s for 8 frames):** hardware write watches on ctrl +0x268 (pitch)
  and the three yaw copies +0x26C / +0x274 / +0x27C. Every write gives the writing instruction + 5 callers (exe RVAs)
  and the order of the copies in time.
- **W2 (2 s, once, after W1, when Snake moves > 1 m/s for 10 frames):** the same on the record's position x / z and
  quaternion y / w: who writes his body position and facing.
- Tools reused from the bike-lights recon (`bike_lp_set_drs`, `bike_lp_unwind`, `bike_lp_where`); own trap handler.

## 7. F0a-3 run (2026-10-30 evening; log lines 788286-788826; Ghidra `fps_f0_9..11`)

### The camera's turn (W1 + Ghidra, VERIFIED)
- All writes on game job threads (9476 most frames, others now and then), **once per frame**, in this order:
  1. `FUN_1411115a0(B, inX, inY, dt, device)` (B = ctrl - 0x20): **the camera turn**. Writes B+0x290 = ctrl+0x270
     (pitch) and B+0x294 = ctrl+0x274 (yaw), wraps yaw to [-pi, pi], clamps pitch (FUN_141025510) and yaw
     (FUN_1409bd6c0: range B+0x288..B+0x28C, or relative to Snake's facing B+0x2A4 +- B+0x298 / 0x29C when flag
     B+0x204 bit 20 is set, e.g. on vehicles / cover), per-frame rates kept at B+0x800 / 0x804.
     - **Mouse (device vtable +0x98 true): direct.** angle += input x (B+0x7E0 or 0x7E4 / device+0x38 or 0x3C) x B+0x4C4
       x pi / 100. No acceleration, no smoothing, no dead zone. **The game already turns the camera 1:1 with the mouse.**
     - Gamepad: dead zone (B+0x2F0 / 0x2F4), response curve pow(B+0x810), acceleration toward max rates
       (B+0x7F0..0x7FC, B+0x808 / 0x80C), velocity state B+0x800 / 0x804: the stick path is the smoothed one.
     - Mask B+0x814: bits 0 / 1 freeze x / y, bits 2 / 3 invert.
  2. exe+1123681: ctrl+0x268 / +0x26C = ctrl+0x270 / +0x274 (and ctrl+0x2AC = ctrl+0x7E4); again at exe+101cec3 / 101cef0.
  3. exe+11191d7 / 11191e3 (called from FUN_14111cba0): ctrl+0x278 / +0x27C = +0x270 / +0x274 (last frame's copy).
- **So: ctrl+0x270 / +0x274 = THE camera angles; +0x268 / 26C = the copy the view is built from; +0x278 / 27C =
  previous frame.** A write to +0x270 / +0x274 between frames is the same as mouse input.
- FUN_14111cba0 (the controller's per-frame update) reads Snake's facing from the same record getter (vtable +0x388,
  quat +0x60 -> yaw at B+0x2A4).

### Snake's record (R + W2 + Ghidra)
- Getter FUN_140af1130 (object vtable rva 22e6070): `rec = *(obj+0x10 + (index - obj+0xC) * 0xC0 + 0x60) + 0x10`:
  a plain array read, no call needed. Index 0 for the player.
- The record is his **physics body**: base = rec - 0x10; position +0x20 (vec4), position delta / velocity +0x30,
  rotation quaternion +0x60. Written by FUN_141ad2900's body integrator (exe+1ad1f5e position, exe+1ad206d /
  1ad2351 / 1ad2408 rotation: blended in steps) on job threads ~50 Hz, via FUN_140b6c3a0. Setting the facing by
  writing the quaternion would fight the integrator: F1 must steer the body's *wanted* facing instead (not found yet).
- **Head: the draw-table route failed for Snake.** The record was read in 2 980 / 2 981 live frames, but Snake's head
  was picked in 0: no rigid-checked head hit within 10 cm of his body. Hits were rare and ~0.7 m away (soldiers), so
  run 2's 91 % were mostly Mother Base staff. Snake's own head / face mesh is a head-only row (no neck bone in its
  group), which the rigid check excludes. Also the body's position is not the model origin (offset still to measure).

## 8. What others already found (research 2026-10-30)

Sources: Nexus 1939 / 237 (read in the browser), the game's own Lua (eur0pa/MGSV.LUA dump, archived), IHHook
(kapuragu fork, MIT), V_Framework (Yazed0071, MIT), dynamite (unknown321, co-op, 1.0.15.3), MGSV Modding Wiki
(Ghidra_tips), bobdoleowndu.github.io (model docs). Downloads went to the session scratchpad only; nothing vendored.

### Existing TPP first-person mods (all one technique)
- Lineage: mxmstr's **Custom Camera Script** (Nexus 237) found `Player.SetAroundCameraManualModeParams` in the game's
  Lua -> guibillyboy's FPS mod (2018) -> Real_Mindmaster's port (Nexus, 1.0.12) -> LilTOJustice's **Immersive First
  Person** (Nexus 1939, 2024, Lua module for Infinite Heaven, open permissions). They use the around camera in manual
  mode with distance ~0 at a fixed offset: no head bone; prone / horse / crouch heights are hand-tuned per stance.
- Their open problems (Nexus 1939 posts): **arms and weapon see-through / dithered** (the near-camera fade; a Cheat
  Engine "dither removal" table is mentioned, never shared); no helicopter flag; third person in cover works, CQC
  switch lags; FOV only by editing the Lua; helicopter view clips the ACC roof. ZioPao: Ground Zeroes could put the
  camera on the head bone; "nothing like that exposed in TPP".
- Our recon already holds the dither knob: `alphaDistance` (default 0.6) in `SetAroundCameraManualModeParams` and
  `Player.SetAroundCameraMaxDistanceForAlphaExamination` (§1). HYPOTHESIS: these set the fade distance.

### The engine already hides the head in first person
- bobdoleowndu "Perfect First-Person with Any Model": mesh groups named **MESH_head** vanish in first person and with
  an integrated scope; MESH_body vanishes with the scope (maybe first person); **MESH_arm stays**. The engine's own
  subjective view has native head hiding, so F1 can switch that mode on instead of collapsing bones.

### Snake's head on the CPU (V_Framework HeadMotion.cpp, VERIFIED against our exe)
- Model layout: model+0xA0 = skeleton (its first 16 floats = the model's WORLD matrix), model+0xE0 = bone matrices
  (model space, 64-byte stride), +0xE8 = bone name hashes (uint32 per bone), +0xF0 = bone info (0x20 stride, parent +0,
  local bind +0x10), +0xF8 = bone count (int16).
- `FUN_140216050(skeleton, out[16], bone)` = world (skeleton) x bone[i] (decompiled 2026-10-30: bone array at
  skeleton+0x40, stride 0x40). **Head world = two memory reads, on the CPU, every frame, before render.** Replaces the
  draw-table route (§7). Still to find: the path from the player to his model (V_Framework reaches it from the motion
  "container" inside its hooks; `workActMotion` exe+AEF070 is the player's).

### The game's own Lua (TppPlayer.lua, TppPlayer2InitializeScript.lua, TppPlayer2CallbackScript.lua)
- `Player.RequestToPlayCameraNonAnimation{characterId, skeletonNames={"SKL_004_HEAD"}, isFollowPos, ...}`: the
  engine's own bone-following camera (title screen, game over).
- **The engine calls Lua on camera events** (`Player.RegisterScriptFunc`): StartCameraAnimation / StopCameraAnimation
  (CQC throws, trash box, ...), SetHighSpeeCameraOnCQC*, SetCameraNoiseStepOn / StepDown / StepJumpEnd / FallDamage /
  Ladder / CqcHit / DamageBlow / OnMissileFire. F3 can switch to third person the moment a CQC camera starts and back
  on Stop. Footsteps and landings come for free (head bob, landing dip).
- `Player.RequestToSetCameraNoise{levelX, levelY, time, decayRate}`: native camera shake (recoil, impacts).
- `vars.playerDisableActionFlag = PlayerDisableAction.SUBJECTIVE_CAMERA` is how Konami blocks first person.
- `PlayerInfo.AndCheckStatus{PlayerStatus.*}` / `OrCheckStatus`: STAND, SQUAT, CRAWL, CARRY, NORMAL_ACTION.

### Named functions (IHHook 1.0.15.4 table, V_Framework day3900 table; spot-checked: function starts in our exe)
- `tpp::gamecore::camera::Player2CameraController::UpdateCamera` = exe+1115ED0 (our FUN_14111cba0 calls it); IHHook's
  FOV hook rewrites its target focal length at this+0x2FC (defaults: third person 21 mm, shoulder 22, hiding 26, CQC
  32, scope 29 / 42; source: mon/MGSV-TPP-FoV).
- Fire: `AttackAction_Fire` exe+1041110, `EquipObject_DoFire` exe+1302F50 (recoil trigger). Sights: `SightManager_Update`
  exe+1280000. Status: `PlayerInfo_CheckStatusBit` exe+1E02520 (bit test on a status array +0xC0).
  Helicopter: `RideHeliActionPluginImpl_*` (the "no heli flag" problem). Attach points:
  `Vehicle_GetConnectPointWorldMatrix` exe+124A040. dynamite (1.0.15.3 names): `StatusControllerImpl::IsSet`,
  `Player2GameObjectImpl::Warp`, `ClimbActionPluginImpl::CheckActionState`, `PlayerInfoService::GetPositionAtIndex`.

### The shared Ghidra project (biggest accelerator)
- Modding wiki (Ghidra_tips) + dynamite's MAKING_OF: a **Ghidra server project** with the retail exe and a **debug exe
  `Tpp_main_win64.exe` with real names**; Version Tracking renamed ~30 000 retail functions. Access: ask in the
  **Modders' Heaven Discord** (https://discord.gg/3XwAsWV). Only the human can request it. Provenance of the debug exe
  is theirs; we would use names only, never commit binaries or decompiled code.

### Not useful here
- dynamite is online co-op (rule 1: never network) and needs a rolled-back 1.0.15.3 exe: names only.
- Cheat Engine dither tables: unshared, unverified; we have the game's own knob.

## 9. The F0a-3 freeze (2026-10-30 ~14:32, VERIFIED from a thread dump)

- Symptom: after W2 the game drew nothing more; "world (minute)" kept logging with the clock stuck at 22.33 h; the
  process stayed alive, one core busy (PID 31280, ended by the human ~14:52).
- Thread dump (MiniDumpWriteDump from the same user, no admin, 632 KB; `tools/hang_threads.py` from the
  nifty-meninsky worktree): main game thread 9476 = KiUserExceptionDispatcher at **exe+1ad2072 (a W2 watch site)** ->
  __C_specific_handler -> RtlUnwindEx -> the game's C++ frame handler -> exe+64681 -> NBGO-Lighting.addon64+0x128f9f
  -> exe+7f865 -> exe+241d0 spinning in SwitchToThread (a lock already held). Debug registers on all 144 threads: none
  armed.
- Cause: one data-watch trap was in flight when the watches were cleared. The clearing SetThreadContext also zeroes Dr6,
  so the probe's handler saw no watch bit, passed the trap on, and the game's catch-all unwound into a held lock.
  The 200 ms grace before removing the handler did not cover it.
- Fix (deployed 14:5x): the watches are behind `[fps] watch = 0` (off; their results are in, §7); the handler, once
  installed, stays for the session and owns every single-step trap that is not a trap-flag step, clearing the
  thread's Dr7 when not recording.
- Same pattern exists in the bike-lights recon (`mgsvcs_bike_lights.h`, `[bike] light_probe`, off): fix it the same
  way before it is ever turned on again.

## 10. F0a-4 + F0b build (2026-10-31; log lines "fps probe M" / "fps probe C" / "fps nudge")

- **Head from the model (M / C):** once per session, after ~300 live frames with Snake's record read, a background
  read-only scan of committed private RW memory looks for a model whose world translation (model+0xD0) lies within
  3 m of the record and whose bone hash list (model+0xE8) holds SKL_004_HEAD: the game's own hash (low 32 bits of the
  global exe+2c93550, written by FUN_14206cd90 at start) or the legacy hash's low 32 bits (0x0A8D1D1B). Candidates are
  logged with head position, origin and flags. Snake's = head < 0.8 m beside the record. Then the player object
  (0x2000 B) and every object one pointer away (0x1000 B) are searched for a pointer to the model / its skeleton, and
  the path is logged so the next build reads the head without a scan. Per frame: head = bone x world as
  FUN_140216050 does it. Logged every 15 s: frames with the head, height above the record, distance to the camera,
  shake.
- **F0b yaw nudge:** `[fps] nudge = 1` + Ctrl+Shift+Y writes ctrl+0x274 -= 30 deg (stored negated). Logs the value
  before, the write, and ctrl+0x274 + the camera's turn 1 and 5 frames later. Refused when vars.missionCode
  (vars+0x12, uint16) is 50000-59999 (FOB) or unreadable. Human check: does the view turn, and do shots land at the
  crosshair right after.
- `vars.missionCode` = vars+0x12 (uint16; FUN_140996b70 registration, Ghidra fps_f0_16 / 17).

## 11. F0a-4 / F0b run (2026-10-31; log lines 795392-796416) + F0a-5

- **F0b PASSED (log):** 9 nudges with Ctrl+Shift+Y. Each time ctrl+0x274 held exactly the written value 1 and 5
  frames later, and the gameplay camera's yaw turned exactly +30.0 deg, across the +-pi wrap too (2.8760 -> 2.3524 ...).
  **Writing the controller's yaw = a real camera turn; the game does not overwrite it.** Aim after the nudge:
  **human 2026-10-31: "Yes, on target"** (shots landed on the crosshair right after a nudge). **F0b PASSED: the aim
  follows a written yaw.**
- **Head scan: 0 models.** It ran three log lines after a mission change (new controller + record at 795610 / 795611),
  most likely before Snake's model existed. 6 300 MB in 1.5 s, no faults. The game's own hash of "SKL_004_HEAD"
  (global exe+2c93550, low 32 bits) = **0x05e6e040**; the legacy hash's low 32 bits 0x0a8d1d1b differ (both searched).
- **F0a-5 (deployed 2026-10-31):** scan 300 live frames after the record last changed, re-scan up to 3 times a session
  (60 s apart) while no model is chosen; 8-byte steps (16 skipped 8-aligned structs); affine test with 1e-3 tolerance;
  logs up to 8 "near misses" (model-like structures on Snake's spot without either hash: bone count, hashes[3..5],
  origin, flags) so a wrong hash or layout shows itself.

## 12. F0a-5 run (2026-10-31) + F0a-6

- **0 models in all 3 scans** (6 000-6 750 MB each, 1.3-2.0 s, no faults; record live 3 200 frames). The 8 "near misses"
  each time were junk at 0x146AF0-0x566D40 with NaN origins: **NaN passes every `dx > 3` test**, so they filled the list.
- **Root cause: the searched "game hash" was not a hash.** exe+2c93550 read 0x05e6e040 in one session and 0x0626e040
  in the next: a fixed string's hash cannot change. Ghidra: FUN_14206cd90 stores `FUN_14001d920("SKL_004_HEAD", 2)` there
  (not the hash). The model's list holds `(uint32)StrCode64(name)` (V_Framework `FindBoneSEH`), and StrCode64 =
  **FUN_141a098b0** (strlen + ff_stringid_hash_n 0x141a09ac0; same rvas in IHHook's 1.0.15.4 table and V_Framework's
  first day3900 set, whose FoxStrHash32 0x1400234c0 / FoxPath 0x140085700 also match). The §11 value 0x05e6e040 is WRONG.
- Also: V_Framework never reads a world matrix at model+0xA0; it passes model+0xA0 to an engine function
  (`boneWorldMatrix(skeleton, out, bone)`), so the "+0xA0 = 16 floats of world" guess is unconfirmed.
- **F0a-6 (deployed 2026-10-31):** the head hashes come from the game's own functions at scan time (StrCode64 low 32,
  StrCode32, legacy). Pass 1 = every uint32 equal to one of them (private + mapped, never the image). Pass 2 = every
  qword in private read/write memory pointing at most 2 KB below a hit = a model's hash list at +0xE8; checked by bone
  count (+0xF8, 8-512) and a bone matrix pointer (+0xE0). Each model's log line shows +0xA0 rows 0 and 3 and the head
  bone's raw translation, so the layout shows itself even if the world-matrix guess is wrong. Up to 64 models.

## 13. F0a-6 run (2026-10-31) + F0a-7

- **Q2 ANSWERED: Snake's head from his model on the CPU works.** Hashes from the game's own functions: StrCode64 low 32
  = StrCode32 = **0xc3a88a1b** ("SKL_004_HEAD"); legacy 0x0a8d1d1b differs. One scan: 8.2 GB hash pass + 6.2 GB owner
  pass in 6.3 s, 301 hash hits, 64 models (cap reached).
- **Layout CONFIRMED in game:** model+0xA0 = 16 floats of world (row 0 = rotation (-0.375, 0, 0.927, 0), row 3 =
  translation (2439.74, 71.41, -1192.57, 1) = Snake's spot: x / z = the record, y = 0.80 m below the record, so the model
  origin = his feet and the record = his capsule centre). +0xE0 bones (4x4, translation in row 3), +0xE8 uint32 hashes,
  +0xF8 count, +0xFA bit 0 = model space (Snake: flags 01).
- Snake = two models on the same world: **13 bones (head = index 2)** and **57 bones (head = index 2)**, same head.
  Other hits: 74-bone copies at the identity world with the bind head (0, 0.534, -0.015) (unposed templates), and junk.
- **Head readout: 3 259 / 3 259 live frames, lost 0.** First ~45 s: head 0.75 m above the feet, 0.48 m forward, still
  (shake 0.05 cm) = most likely crouched; then -0.39..+0.75 m around the record = 0.41..1.55 m above the feet (prone ..
  standing). Head to camera 3.4-3.75 m (third-person camera). Shake while moving 2.3-2.8 cm rms per frame^2 (walking
  included): F1 needs a smoothed head, as planned.
- **No pointer from the player to the model within one hop.**
- **F0a-7 (built 2026-10-31, deploy waits for the game to close):** forward pointer-chain search, up to 3 hops, from the
  player, [player+0xB8] (camera controller), [[player+0x58]+0x10] (plug-in object) and Snake's record; only pointers into
  private read / write regions are followed (sorted region table), visited set, caps 4 096 / 262 144 nodes. Targets =
  Snake's models (same world). Each chain found is re-walked every live frame and scored in the C lines: lands on a
  head model on Snake's spot / a head model elsewhere / broken. A chain that stays "Snake's" through a mission change is
  F1's way to the head.
- F0a-7 also logs the game's OWN first-person view (camera within 0.6 m of the head bone): camera - head bone in the
  model's axes = where the game puts the eye (mean + sd). Deployed 2026-10-31 with F0a-7.

## 14. F0a-7 run (2026-10-31) + F0a-8

- **The game's own first-person eye = the head bone.** 1 347 first-person frames: camera - SKL_004_HEAD in model axes
  = (-0.001, +0.008, -0.001) m, sd 1-2 cm. F1 puts the camera on the head bone (plus our smoothing), no offset guess.
- **Two chains found** (0.12 s, 306 + 2 049 nodes), both from the player, both 3 hops, straight to the 13-bone model:
  `player -> [+2F8] -> [+80] -> [+40]` and `player -> [+11A0] -> [+70] -> [+210]`. Both landed on Snake's head
  model in 4 396 / 4 396 frames, then **both broke at a loading screen and stayed broken** (7 040 broken by the end).
- Across that load the record and the scanned model kept their addresses (lost 0, no new "R" line), so the model
  survived and something in the middle of both chains was rebuilt. (One frame during the load: head 70.6 m above the
  record.)
- **F0a-8 (deployed 2026-10-31):** each chain keeps what it read when found (root, each hop's pointer, the exe vtable
  rva at each hop); a break logs root same / changed and every hop now vs then with its vtable, so we see which object
  was rebuilt and what class it is. When every chain stays broken 300 live frames while the scanned model still is
  Snake's, the chain search runs again from that model (up to 3 more times a session) and appends the new routes;
  the C lines tag each chain with the search that found it, so the next load shows whether any route survives.

## 15. F0a-8 run (2026-10-31): the route to the head that survives loads

- The scan ran in the ACC (record at (0.04, 1198.10, -1.04)) and found 13 models, among them **Snake's full body model:
  153 bones, SKL_004_HEAD at index 4, class vtable rva 20f4d90**, on the same world as the 13- and 57-bone part
  models. (In the field the 64-model cap had hidden it from F0a-7's search, which only targeted the part models.)
- 12 chains (cap). Three record changes = three loading screens (ACC -> field -> ACC -> field). At each one the body
  model and the record are rebuilt (new addresses, same classes), every chain reads null for exactly one frame, then:
  - **record -> [+0x700] = body model + 0xA0** (its world matrix / skeleton): Snake's head model in 16 514 frames,
    bad in 4 (one per load). 1 hop from the record, which we already get every 2 s through the game's own getter
    FUN_140af1130.
  - record -> [+4F8/+500/+588/+590/+618/+620/+6C8] -> [...] = body + 0xA0, [[player+58]+10] -> [+10] -> [+68] = body,
    and player -> [+58] -> [+190] -> [+368] = body: all survive the same way.
  - player -> [+50] -> [+300/+310] -> [...] (via an object of class 24f21b8): **broke for good** at the first load
    (like both F0a-7 chains): not usable.
- **Q2 CLOSED: head = bone 4 (found by hash) of the model at `*(record + 0x700) - 0xA0`, record from the game's getter.**
  Read it every frame; a null pointer for a frame = a load in progress (keep the last head / fall back to the game's
  camera). The head bone itself is the game's first-person eye (§14).

## 16. F2 aim probe runs 2-3 (2026-10-31; log lines 818693-819817)
- Run 2: 2 + 2 snapshots, game closed before the 15 s compare -> compare now runs after each snapshot.
- Run 3: 4 first-person / 5 shoulder snapshots, same list every time. Player object (8 KB): only player+0x1B0
  (a rotation quaternion UpdateCamera FUN_141115ed0 reads; not a mode). Camera controller: only camera NUMBERS in the
  first 40 shown (ctrl+0x230..0x23B 0 -> 1.2, ctrl+0x240 / 0x2E0 0.1 -> 0.3, ctrl+0xFC 0 -> ~1 (blend weight?),
  ctrl+0x4F8 / 538 / 570 / 5A0 / 5D0 0.78 -> 0.8 at stride 0x30-0x38 = per-mode parameter tables); the one "one-bit
  flip" ctrl+0x7C3 is a float's top byte. 35 more were cut off. No on/off flag seen.
- Build for run 4: every steady difference as a 4-byte value (small whole numbers first: PlayerCamera Subjective 1 /
  Around 5 is the expected shape), controller and globals snapshots doubled (8 KB / 4 KB), listing after >= 3 of each.
- Run 4 (21:48-21:50, game closed cleanly): only 1 shoulder + 1 first-person snapshot (run 3 got 4 + 5), so no listing.
  Cause unknown: each view the camera holds for >= 10 frames is now logged to see what the probe saw.
- Run 5 (2026-11-01, log 822307-822519): 4 first-person / 4 shoulder snapshots, 20 steady differences, all in the
  camera controller (none in the player object or the globals):
  - **ctrl+0x1719 (byte) = 1 in the game's first-person aim, 0 over the shoulder** (dword at +0x1718: 0x101 vs 0x001).
  - ctrl+0x16A4 float 0.524 vs 1.0 (first-person zoom / FOV scale?).
  - ctrl+0x230/234/238 floats 0 vs 1.2; ctrl+0x4F8..0x7B0 (stride 0x30, 20 entries) 0.78 vs 0.8.
- Ghidra `fps_f2_3` (byte patterns for [reg+0x1719] loads/stores, [reg+0x1718] dword): no code touches +0x1719 directly;
  the dword hits are stack tables / other classes. So the byte is reached through a sub-object base (or the
  controller is smaller than 0x1718 and it belongs to a neighbouring object).
- Next (build ready 11-01): write test Ctrl+Shift+J (only with aim_probe = 1) forces ctrl+0x1719 = 1 every frame and
  logs once a second whether the game reset it and how far the camera is from the head.
- Write test run (2026-11-01, log 823995-824111): the game NEVER put ctrl+0x1719 back to 0 while it was forced (0 resets
  in every second), so the game writes it only on a mode change. With our first person on and the byte forced, aiming
  still went over the shoulder (camera 1.1-1.5 m from the head): the byte alone does not switch the aim camera there.
  The forced-only part with our first person off lasted under a second each time: no data. The game ran at ~18 fps
  (fps_cam_frame calls, Lua target writes 276 / 15 s vs 1266 on 10-31); a Ctrl+Shift+U tap was missed ->
  FPS hotkeys are now latched from the window procedure (menu_wndproc -> fps_key_message), polling only as fallback.
- Part 1 again (2026-11-01, log 825109-825282, our first person OFF, byte forced, no R1): aiming still went over the
  shoulder (camera 1.5-1.6 m from the head). **ctrl+0x1719 is a report, not the switch.** (The earlier 824142-824239
  first-person runs with the byte forced were the human still pressing R1: the game cleared the byte once at each exit.)
  Frame rate note: fps_cam_frame ~18 calls/s with all effects on, ~84 with them off (same session).
- Next (deployed 11-01): Ctrl+Shift+H (aim_probe only) = 20 s debug-register write watch on ctrl+0x1718..0x171B on
  every game thread; each write logged with the value and 5 callers -> the code that switches the mode (for Ghidra).
- Watch run 1 (2026-11-06, log 827255-827326, session still open): Ctrl+Shift+J was on when Ctrl+Shift+H armed, so the
  64-write limit filled in 0.9 s with our own force (mgsvcs_core.asi+7268e). 68 writes, none by the game, no R1 caught.
  Armed on 125 threads, no freeze. Arming now switches the force off (source only, deploys with the next build).
- Watch run 2 (2026-11-06, log 827557-827624, Ghidra `fps_f2_4..7`): 74 writes, all the game's, starting 3.07 s in (when
  aiming began), a pair every frame: exe+129eb7d clears (FUN_14129ea90) then exe+10544ee sets (FUN_141054480). Chain:
  UpdateCamera FUN_141115ed0 at exe+1118f27 calls `[[ctrl+0xD50] vtable +0x48]` = FUN_14129ea90, the update of an aim
  sub-camera that walks 10 parts by a mask; FUN_141054480 is one part (a zoom). **ctrl+0x1719 = [[ctrl+0x360]+0xB9]**,
  ctrl+0x16A4 = [[ctrl+0x360]+0x44] (ctrl+0x360 points inside ctrl, at +0x1660): "zoom on" + zoom factor (0.524 vs 1.0),
  recomputed each frame. That is why forcing it did nothing and the game never appeared to reset it (its 0 is
  overwritten within the frame). The zoom part switches off when: part+0x330 bit 0, part+0x348 != 1, and bit 15 of
  +0x3C4 in a 0x610-stride per-index record (set and cleared in FUN_14103eb70; UNVERIFIED what that bit means, the
  neighbours look like weapon state: +0x24C, +0x27C, +0x3C0). The pointer at ctrl+0xD50 did not differ between the
  views (not in the steady list), so the mode is not a swap of that object.
- Next: stop hunting the mode. R1 test Ctrl+Shift+G (aim_probe only): 1 s later R1 held 120 ms through the exe's
  XInputGetState slots (bike_swap_exe_slots), result logged with the byte as the status. Pressing G before the bike's
  own slot install would leave the bike's input layer with 0 slots: test only; chain properly before any real build.
