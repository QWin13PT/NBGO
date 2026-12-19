# Motorcycle recon (side project, 2026-10-13)

Goal: an extra rideable motorcycle (the Prologue/Truth Triumph) added to a menu, not replacing a vehicle.
Built from the chat with Python tools, no Blender. Install route agreed: SnakeBite with backup, offline only
(exception to rule 3 for this side project only).

Files (local, gitignored): `game_dumps/bike/` (s10010_s06.fpk unpacked), `game_dumps/vehicles/` (veh_rl_{west,east}_lv).
Scratch tools (to promote into `tools/` when we build): `qar_pick.ps1` (pull single files out of the game .dat
archives through GzsTool.Core, read-only), `fmdl.py` (FMDL 2.04 reader), `hashnames.ps1` (bone-name brute force).

## Bike model — VERIFIED (file read)

- `/Assets/tpp/mecha/bik/Scenes/bik0_main0_def.fmdl` (+ .fcnp, .frdv); textures `bik0_main0_def_{c00_bsm,nrm,srm,mtm}`.
- Used in: `pack/mission2/story/s10010/s10010_s06.fpk` (Prologue), `s10280_d11.fpkd` (M46 Truth),
  `demo_stream/p21_010100.fsm`, `p21_030040_000_final.fsm`.
- 25 bones, 12 meshes, 8 material instances, 23 textures, 1 LOD, ~8.7k verts / ~8.3k tris.
- Size 2.23 x 0.82 x 1.31 m. Model space: +Z forward, +X = vehicle left.
- Front wheel: bone 15 (child of SKL_014_FRONT <- 13 <- 12 <- 8), axle y 0.330 z +0.785, radius ~0.33.
- Rear wheel: bone 21 (child of SKL_001_REAR = swingarm pivot y 0.398 z -0.229), axle y 0.320 z -0.716, radius ~0.32.
- Bone 8 (0, 0.943, 0.390) = handlebar root; children 9/10/11/19/20 = grips, levers, mirrors.
- Bones 4,12,13,16,17,22 have no geometry (locators). Mesh group 0 skinned to 19 bones incl. both wheels.

## 4WD (west LV, `plv`) — VERIFIED (file read)

- Pack: `chunk1.dat` -> `/Assets/tpp/pack/vehicle/veh_rl_west_lv.fpk/.fpkd`.
- `veh_rl_west_lv.fox2`: `TppVehicle2BodyData` { vehicleTypeIndex 1, partsFile plv0_main0_def.parts, fovaFiles [] }.
- `.parts` ties: model fmdl + fcnp, `.gskl` skeleton, `plv.ph` physics, `plv.veh` vehicle, `plv.phsd` sound,
  effects attached to CNPs (lights, exhaust, damage smoke).
- Skeleton (19 bones, all children of ROOT): SKL_001_HANDLE (steering wheel), 002_WINDOW, 004_GUNBASE/005_GUN,
  006_MIRROR, 110/120/130/140 WHEEL{LF,RF,LB,RB} at x ±0.75, y 0.355, z ±1.197, plus SUS*/SPR* suspension bones.
- `plv.veh`: two PhxVehicleAxis (front, back). Wheels bound to the skeleton BY BONE NAME (`boneName: SKL_110_WHEELLF`...).
  radius 0.34, suspension 0.35/0.32, friction 0.94/1.34, engine torque curve, useDifferential.
- `plv.ph`: one rigid body, mass 1000, centerOfMassOffset (0, -0.48, 0.5), two box shapes (main half-size 0.85 x 0.325 x 1.85).
- `.fcnp` points: CNP_LHAND/RHAND/LFOOT/RFOOT/CHAND (driver hand/foot targets), CNP_ppos_a..d (seats, HYPOTHESIS),
  CNP_HUB_*, lights, exhaust, damage.
- Bone names in fmdl = `Hashing.HashFileNameLegacy(name)` (GzsTool) — verified on SKL_000_ROOT and SKL_110_WHEELLF.

## What this means

- Physics, wheel placement, collision and the driver's hand/foot points are all DATA, not exe code. A bike body can be
  our own pack (new file paths) with its own skeleton, physics box, centre of mass and wheel spacing — nothing replaced.
- Wheels: physics wheels sit on the named wheel bones. Bike wheels skinned to one wheel bone each spin correctly if the
  bone's axle height/front-back position matches (spin axis is X; a sideways offset does not matter).
- Stability: a narrow wheel track tips over; the 4WD already uses a low centre of mass, we can push it lower (arcade trick).

## How vehicles get spawned — VERIFIED (Infinite Heaven source, github TinManTex/InfiniteHeaven, read 2026-10-13)

- Vehicles are not created from nothing: a mission has named TppVehicle2 slots (locators). Script sends
  `{id="Respawn", name=locator, type=Vehicle.type.X, subType=..., paintType=..., class=...}` / `{id="Despawn"}`,
  and `SetPosition {position, rotY}` (IH `InfVehicle.lua`).
- The game itself loads a vehicle pack at runtime: `TppReinforceBlock.lua` does `ScriptBlock.Load(blockId, fpk)`
  (e.g. `/Assets/tpp/pack/soldier/reinforce/reinforce_veh_east_wav.fpk`), then `Respawn` on the reserved slot
  `reinforce_vehicle_0000`. Closest stock example of "spawn a vehicle on demand".
- `Vehicle.paintType.FOVA_0/1/2` selects an entry of the body's `fovaFiles` per instance (PF reinforcements use FOVA_0).
- IH ships its own vehicle packs under new names (`veh_rl_east_tnk_ih.fpk`...) that keep the stock vehicleTypeIndex and
  are loaded in place of the stock pack for that mission; it raised `bodyInstanceCount` (invisible-vehicle issue when
  instances run out).

Routes for "add, not replace" (pick by in-game test):
- R1 fova: bike as a `fovaFiles` entry of the west LV + paintType FOVA_n. Lowest risk, but keeps 4WD skeleton/physics.
- R2 own body: our own pack (own parts/physics/skeleton, vehicleTypeIndex 1) loaded into a script block like the
  reinforce block, then Respawn a reserved slot near the player. Unknown: two bodies with the same type loaded at once.

## Tooling (2026-10-13)

- `tools/fmdl_tool.py`: info / render (PNG preview coloured by bone, no Blender) / patch (bone names, positions,
  parents, skin rebind; in place, file size unchanged). `tools/fmdl_names.ps1`: names file for it.
- Bike part -> bone (from render): 15 front wheel, 14 lower fork (SKL_014_FRONT), 8 bars+headlight+upper fork,
  21 rear wheel, 1 swingarm (SKL_001_REAR), 23/24 rear shock, 19 mirrors, 18 exhaust.
- v0 test patch (`game_dumps/bike_work/edits_v0.json`): 15->SKL_110_WHEELLF, 16->SKL_120_WHEELRF, 21->SKL_130_WHEELLB,
  17->SKL_140_WHEELRB, wheel bones at x ±0.30 (0.6 m physics track), parent ROOT. 112 bytes changed.
- Still to write: `.gskl` (geom skeleton, the 4WD has one, the bike pack has none), `.fcnp`, our `.parts/.veh/.ph`
  (fox2 writer), fpk repack (GzsTool from xml).

## Test pack T1 (built 2026-10-13, UNVERIFIED — needs human test)

- Build: `python tools/bike_build_test.py` -> `game_dumps/bike_build/T1/` (+ MakeBite folder `T1_mod/`).
  Replaces the stock west LV pack (same paths) for one test. GzsTool repack of the unmodified stock pack is
  byte-identical to the game's (verified), and every file in T1 round-trips.
- `.gskl` = per-bone bullet-collision hulls (not a skeleton) -> kept stock (4WD-shaped hit volume) for T1.
- `.fcnp` decoded (tools/fcnp_tool.py): 32 points, local to a parent bone. 4WD driver = CNP_ppos_b (left seat),
  hands CNP_LHAND/RHAND on SKL_001_HANDLE, feet CNP_LFOOT/RFOOT on ROOT. Bike's own fcnp has the cutscene rider
  points: seat ppos_a (0, 0.807, -0.385), pillion ppos_b, CNP_HAND_L/R on SKL_008_FCENTER, FOOTSTEP_L/R.
- T1 bone map: 15 front wheel->WHEELLF, 21 rear wheel->WHEELLB, locators 16/17->WHEELRF/RB (physics wheels at
  x ±0.30); PROBES: 8 bars->SKL_001_HANDLE, 14 lower fork->SKL_115_SUSLF, 1 swingarm->SKL_135_SUSLB.
  Other 4WD names on small parts/locators; 3 uncracked 4WD names copied as raw hashes.
- plv.veh radius 0.33/0.32; plv.ph CoM (0,-0.6,0), boxes 0.25x0.28x0.95 @y0.62 and 0.2x0.1x0.45 @(0,0.98,-0.25).
- Where it shows up: west LV = Africa (IH `locationVehiclePrefix` mafr=WESTERN_) enemy 4WDs.

## T1 result (human, 2026-10-13, offline) and T2

- VERIFIED in game: the bike loads in place of the Africa 4WD, drives, both wheels spin, Snake sits centred on the
  seat (so CNP_ppos_b = driver seat), Footprints prints its tyre tracks. The deploy stall seen first was the online
  check (loads fine offline), not the pack.
- Problems: hands hover ~0.13 m behind the grips (= exactly the bike-cutscene hand points we used -> the 4WD's hand IK
  targets ARE used); feet stay forward like on car pedals (CNP_LFOOT/RFOOT at the pegs had no visible effect ->
  foot pose comes from the car-driving animation); smoke from one pipe only; "when turning, it turns to the
  opposite side" (which part: open); a flat see-through plank = WindowGlassFront (`plv0_glas0_def.fmdl`, a static
  4-vertex quad at the 4WD windshield spot); reversing = car-style reverse (wanted: Snake looks back and paddles).
- T2 (built): hand targets on the grips; glass quad collapsed to one point; ExhaustSmoke gets a 2nd attachment point
  (`CNP_mzf_cann` on the unused gun bone moved to the right pipe tip) like TailLamp has two.
- New `tools/fox2_edit.py`: structural fox2 writer (array lengths, new strings); all 14 stock vehicle fox2 files
  round-trip byte-identical.
- Needs animation work (not possible with current tooling): feet on pegs / straddle pose, paddle-reverse.

## How the game moves the 4WD's bones (from what each bone carries, 2026-10-13)

| bone | carries | motion (HYPOTHESIS, consistent with T1/T2) |
|---|---|---|
| SKL_110/120/130/140_WHEELxx | tyre + rim only | spin, steer (front), suspension |
| SKL_112_SPRLF / SKL_122_SPRRF (cracked) | front hubs: drum + steering arm | steer + suspension, no spin |
| SKL_132_SPRLB / SKL_142_SPRRB | rear hubs | suspension |
| SKL_115/125/135/145_SUSxx | small arms from x~0.1 out to the hubs | suspension swing |
| SKL_001_HANDLE | steering wheel | turns about its tilted column |

T2 in game: "the structure deforms when turning" = bars on HANDLE + lower fork on SUSLF + wheel on a wheel bone 0.3 m
to the side. `tools/bike_sim.py` (offline motion check, sheet + steering GIF) reproduces it with the table above.
T3 (built, sim clean): whole front end rebound onto SKL_112_SPRLF with its pivot at the front axle, both front physics
wheels on the axle (x 0), swingarm + shock lower on SKL_132_SPRLB, every other 4WD name on a part-less bone; hand
targets re-parented to ROOT (`Fcnp.set_parent`); seat point tilted 35 deg forward (feet come from the car pose, the
foot targets did nothing). Limit: the hub turns about a vertical line through the axle, not the raked steering axis,
so at full lock the bars swing sideways more than a real bike's. fcnp parent records hold a 32-bit hash whose
function is not identified yet (not legacy64 low bits, not CityHash32) -> new parent names not possible yet.

## Simulator with Snake, T4 (2026-10-14)

- `tools/bike_sim.py` now poses Snake (`sna3_main0_def.fmdl` from the same prologue pack: T-pose, hips at origin,
  facing +Z; hips 0, spine 1, chest 2, arms 6-8 / 10-12, legs 13-16 / 17-20, identified by position) with FK + two-bone
  IK, skinned with his own weights. "Game estimate" = hips on the seat point turned by its rotation, car-pose feet,
  hands on the hand targets; "goal" = feet on the pegs. Tilt 0 reproduces the T1/T2 screenshots (feet up at the engine).
- T4: front end split between SKL_112_SPRLF (pivot = front axle) and SKL_122_SPRRF (pivot = steering head) by height
  along the steering axis -> each slice turns about the raked axis; sim: attached at both ends at +-25 deg.
  Bone group 0 swaps bone 9 for 12; mirrors (group 1) on the top hub.
- Seat tilt sweep (sim): 0 = chair pose, 25 = slight lean, feet beside the engine, 35 = crouch, feet nearest the pegs.

## T5 (2026-10-14, sim only so far)

- Human feedback on the T4 sim: 25 deg seat tilt looks good; the tyre "inclines" against the fork; hands must turn
  with the bars; wants the goal-pose legs (feet on pegs).
- Fork blend now only between the tyre top (y 0.68) and the steering head: wheel + mudguard + lower fork rigid on the
  axle pivot (match in the sim at +-25 deg).
- fcnp parent records = text + a 32-bit hash; the hash is none of: low/high bits of legacy64 / CityHash64 / seeded
  CityHash64, CityHash32, FNV-1(a), CRC32, djb2, Murmur3, MD5 (as is / lower / upper). Workaround: the unused gun point
  CNP_awp_a's parent text "SKL_004_GUNBASE" overwritten in place with "SKL_122_SPRRF" (hash left), hands + CHAND use
  that record; the part-less SKL_004_GUNBASE bone moved to the steering head. In game: hands turn with the bars =>
  the game reads the text; hands still but on the grips => it reads the hash.
- Legs: the pose is the game's 4WD driving animation (foot targets ignored). The player's animations live in big
  shared packs `/Assets/tpp/pack/player/motion/player2_resident_motion` (+ location / mtbs variants), which also hold
  the horse-riding pose (straddling, feet in stirrups = close to a motorcycle). Changing the legs = finding and
  editing / swapping the 4WD driving clip inside those packs (format not decoded yet); it would also change the
  driver pose of every 4WD unless the extra vehicle can get its own clip.

## Animation research (2026-10-14)

Goal reminder (human): an EXTRA vehicle spawned from a menu; the stock 4WD must stay as it is -> the rider pose must
change for the bike only, never for every 4WD.

Where the rider pose lives (VERIFIED by listing the game's files):
- Player animation packs: `/Assets/tpp/pack/player/motion/player2_resident_motion.fpk` (patched copy now in
  `a_chunk7.dat` after SnakeBite; older copy in chunk0) = motion graph `TppPlayer2_layers.mog` (state machine that
  picks clips), `player2_resident.mtar` (1285 clips), `player2_camera_anim.caar`; and
  `player2_location_motion.fpk` (chunk0) = 16 more archives incl. `player2_vehicle.mtar` (137) and
  `player2_horse.mtar` (129). `tools/qar_pick.ps1 -Only '^a_chunk7'` pulls the patched copy.
- Clips are grouped per vehicle model: `snapplv_*` = Snake in the light vehicle (both 4WDs share it): drive pose
  `snapplv_s_dve_lp`, turns `dve_trn_r` / `dve_tun_l` / `dve_b_trn_*`, REVERSE pose `dve_lp_b` (+ `dve_st_b`,
  `dve_ed_b`), get on / off `rde_*`, damage / bail-out `drv_div`, `dve_faint` ... Others: `snapnmt`, `snapwav`,
  `snapsav`, `snapwkg` (Walker Gear).
- Horse riding = `snakadsn_*` in `player2_horse.mtar` (123 clips): idle `idl_2/3/4`, `trot_lp`, `canter_lp`,
  `gllp_*` gallop, turns `*_trnb_l/r`, walk back `wlk_back_lp`, mounted aim `_rdy_idl_aim_*`. Straddling with feet in
  stirrups = the closest existing pose to a motorcycle rider.
- Formats: mtar type 2 (MtarTool by BobDoleOwndU: header u32 sig, u32 count, track offset @0x14, 0x20-byte entries
  {u64 hash, u32 offset, u16 size/16, u16, u16 exchunk/16, ..., u32 endchunk}); clip hash = 0xFC5<<52 |
  (CityHash64WithSeeds(path without "/Assets/", k2, last-8-chars-reversed) & 0x3FFFFFFFFFFFF); MtarTool's
  mtar_dictionary.txt names 1255 / 1285 resident clips and all location clips. `.gani` curves: not fully documented
  for TPP; pes-gani (MIT, PES 2021, same Fox engine) decodes PES gani with the rig (.frig) + skeleton. Snake's rig is
  most likely `sna3_main0_def.frdv` (magic FRDV) next to the model.
- fcnp parent hash is NOT Fox StrCode32 either (pes-gani's strcode32 = low 32 bits of the legacy64 hash).

Routes for a bike-only rider pose:
1. Preview first (offline): decode TPP gani (adapt pes-gani) + rig, pose Snake in bike_sim with `snakadsn_idl_*`
   and `snapplv_s_dve_lp` to compare before any game test.
2. Test (temporary, all 4WDs): swap `snapplv_s_dve_lp` for a horse idle clip inside `player2_vehicle.mtar` (repack),
   to see the horse pose on the bike in game. NOT the final solution.
3. Final (bike only): the clip choice is per vehicle TYPE (motion graph), and the bike is a light vehicle, so a
   bike-only pose needs a runtime switch: the plugin (with the Lua bridge from ADR-0046) redirects the drive clip to
   the bike's clip only while the player rides the bike. Needs exe research (motion graph / clip lookup).

## Step 1 done: game clips decoded and previewed (2026-10-14)

- `tools/gani_tool.py` decodes MGSV mtar type 2 + gani (format in its docstring). Validation: every channel of every
  test clip ends on the clip's last frame; horse turn clips end at exactly 180.0 / 120.0 deg about +Y (left turn =
  +Y, same axes as our model space); CityHash port matches pes-gani on 132 strings.
- Rig `/Assets/tpp/rig/frig/human_finger.frig` (resident00.fpk; also in an unnamed 00.dat pack): 18 units / 56
  channels; parses with pes-gani's frig reader; bone numbers = Snake fmdl (0 hips .. 20 toes, fingers 21+).
- Channel meaning (from the 4WD drive clip `snapplv_s_dve_lp`): root pos (0.396, 0, -0.227) under the 4WD seat,
  hips 0.938 above it, arm POS channels = hand IK targets in vehicle space ON the steering wheel (0.592 / 0.202,
  1.22), leg POS channels = foot IK targets on the pedals. The pelvis rotation (48 deg back) tilts only the pelvis:
  with it inherited by the spine the arms cannot reach their own targets (0.74-0.82 m vs 0.54 m arm), with the spine on
  the root they reach (0.47 / 0.54). `dve_trn_r` / `dve_tun_l` are 1-frame steering poses.
- Horse idle on the bike: feet hang below the bike / outside it (stirrups 0.8 m below the hips, legs spread for a
  horse's width) -> the horse clip as-is does not fit a motorcycle.
- `bike_sim.py` now poses Snake from the decoded clips. Best look: the game's 4WD drive clip on our seat point with
  25 deg tilt, hands on the grips (pack hand points) and the two leg POS channels moved to the footpegs.
- Since legs are IK target POSITIONS in the clip, a bike clip = the drive clip with ch16 / ch19 rewritten (float
  triples, same size, in place). Getting it on screen for the bike only still needs the runtime clip switch (route 3).

## Handling (T6, 2026-10-14, built, untested)

- Tunable per vehicle (compared across plv / slv / smt / nmt / sav / mbt .veh / .ph): per axle wheel radius,
  suspensionLength, maxSuspensionForce (not proportional to mass: truck 2.45 / 8 t, tank 0.93 / 42 t -> likely
  relative), damping, friction, maxBreakTorque, useDifferential, wheelPositionOffset (tank: x +-0.5 shifts the physics
  wheel off its bone); engine torque curve vs specPointAngularVelocity + engine-braking curve; torqueDistributions per
  axle (APC 0.25 x4, tank 0.125 x8; 4WD empty); body mass, centre of mass, velocity damping.
- Real T140 Bonneville (third-party spec sheets, Wikipedia): 744 cc twin, 49-54 hp, ~57 Nm, 180-200 kg dry,
  ~175-190 km/h, wheelbase 1.40-1.42 m, rake 27-28 deg, trail ~110 mm, length 2.22 m, seat 0.79-0.81 m (our model:
  2.23 m long, seat point 0.807 -> same bike).
- `tools/bike_handling.py`: simple relative model vs the stock 4WD (assumptions in its docstring). T5 = a 1000 kg
  4WD in disguise (understeer, 4x4). T6: 350 kg, RWD [0, 1], torque curve ~0.53x stretched 1.25x, brakes front 6000 /
  rear 2500, friction front 1.20 / rear 1.05 (rear steps out first), engine braking x0.5 -> model: ~1.7x quicker
  0-50, ~1.3x top speed, same braking (grip-limited), turns 37 % tighter at the same steering angle (wheelbase).
- Next knobs (one at a time): calmer steering at speed (longer physics wheelbase via wheelPositionOffset z,
  untested semantics), lean into turns (centre of mass below the roll axis), softer bike suspension, engine sound.

## T6 in game and T7 (2026-10-14)

- T6 ridden (human, Steam screenshots 20261014092038 / 092152): 25 deg forward lean looks right; hands land on the bar
  inboard of the grips (targets were x +-0.24 = the grips' inner end; grips run +-0.23..+-0.41) -> the game puts the
  hands where the targets are; feet forward at the engine front (driving clip, as the sim predicted); reversing turns
  the whole torso and takes the hands off (wanted: only the head turns); the bike rolls OUT of turns like a car.
- T7 (built): hand targets at grip centre x +-0.32 (sim: reached, follow the bars); lean test centre of mass
  y -1.5 (was -0.6). Feet on pegs + head-only reverse = bike-only clips (drive clip with leg targets on the pegs;
  reverse clip = forward body + turned head) -> need the runtime clip switch.

## T7 in game, physics simulator, T8 (2026-10-14)

- T7 ridden (human): with centre of mass -1.5 the bike tipped to the right, did not right itself when accelerating,
  lean inconsistent left / right; hands now on the grips but "bent outwards".
- `tools/bike_physics.py`: rigid body + 4 spring/damper raycast wheels + grip-limited tyres + engine / brakes.
  First version was wrong (ground ray sign: no wheel force at all; suspension started fully compressed) - fixed and
  validated on the stock 4WD before use. Calibrated variant = centre of mass measured from the collision boxes,
  sideways tyre force at the ground contact: reproduces the stock 4WD (leans out +-6.6 deg), T6 (leans out of both
  turns, +17.9 / -7.5) and T7 (lurches up to 75 deg, falls to one side). The "hub" variant made T6 fall (not seen).
- Cause: both front physics wheels on the centre line + rear only +-0.30 = a narrow tripod; the low centre of mass
  (T7) made it unstable, not lean in. Search over 54 layouts (rear track x springs x damping x centre of mass):
  best = rear physics wheels +-0.60, rear maxSuspensionForce 5.0, damping 0.06 / 0.01, centre of mass -0.6.
  Also: the T6 grip balance (front 1.20 / rear 1.05) spins the bike round in a hard turn at ~95 km/h; 1.15 / 1.30 holds.
- T8 (built): that chassis + grip 1.15 / 1.30 -> sim lean +-2.6 deg both ways, no spin, upright. Hands: neutral
  rotation = T-pose hand axis turned onto the simulated forearm direction (wrist straight, palm down).
- The motorcycle lean into turns is now the plugin layer's job (hybrid plan), not the physics'.

## Plugin layer P0 recon (2026-10-14, captures bike_straight / bike_turn, `tools/rdc_find_bike.py`)

- VERIFIED (bike_turn.rdc): bike draws found by index count in every pass: G-buffer EID 1712-1795 (VS 9e23b398...,
  4a96768b... wheels/spokes, 14caf565..., 61920bfa...), object velocity EID 8548-8622 (VS e2ecdca3... = Fox's
  GBufferVelocity_vs), sun shadow cascades EID 10021 / 10636 / 11300... (VS b79424af..., 2048x2048 depth). Three other
  objects share an index count (EID 2976 / 3205 / 3211) but sit elsewhere -> match count AND world position.
- Every skinned draw's VS: `cVSScene` b2 (480 B), `cVSObject` b5 (208 B, one unnamed struct: rows 0-3 = view x world,
  rows 4-7 = WORLD (bike at 1377.49, -12.04, 1351.5), row 9 = eye), `VSBones` b6 (3072 B: `g_vsBone` 32 x 3x4 in model
  space at 0, `g_vsPrevBone` at +1536 = previous frame).
- Snake = ~40 skinned draws (EID 1184-1694, 1815, 3042...) sharing world origin (1376.91, -11.91), ~0.6 m from the bike.
- Plugin already hooks Map / Unmap / UpdateSubresource and edits the scene cbuffer in place before the GPU (exposure
  lock) -> the bike layer can edit cVSObject / VSBones uploads the same way.
- Design P1 (lean): latch the bike's world matrix at its 19305-index draw; next frames' cVSObject uploads near it =
  bike (same matrix) or rider (other matrix within ~1 m). Lean phi = atan(v * yaw rate / g) from the bike's world matrix
  frame to frame, clamped, smoothed; at the VSBones Unmap: bone' = L * bone (bike: rotation about the model Z axis
  through the ground; rider: the same world rotation in his model space), previous bones with the previous phi.
- In game T8 (human): "better", still drifts sideways in turns like the 4WD. Physics sim slip angle: T8 grip 1.15 / 1.30
  mean 5.9 deg / max 14.1 (4WD 2.7 / 3.6); 1.40 / 1.60 -> max 9.6, lean 3.7 deg.

## Plugin layer P1 built (2026-10-14, UNVERIFIED in game)

- Upload order VERIFIED (bike_turn.rdc, Map chunks before EID 1712 on deferred context 46, all WRITE_DISCARD):
  buffer 2635, 2642, 2644 = cVSObject (208 B), 2646 = VSBones (3072 B), then DrawIndexed; the bike's next mesh draw
  (EID 1720) maps one other buffer and reuses b5 / b6. Separate b5 / b6 buffers per pass (velocity 2647 / 2650,
  shadows 2174 / 2176).
- `src/plugin/mgsvcs_bike.h` + 6 one-line hooks in mgsvcs_core.cpp (Map, Unmap, DrawIndexed, include, INI, fwd decls)
  + one menu entry (developer tools, "Motorcycle (side project)"). `[bike] enable = 1` (arms; nothing happens without
  the bike pack), `lean = 0` (live switch, off by default). Lean = atan(forward speed x yaw rate / g) x gain, clamp
  40 deg, smoothing 0.15 s, fade below 1.5 m/s; rider = objects within 1.5 m with the bike's heading; previous-frame
  bones get the previous lean. Compile-checked (/WX), built 2026-10-14 12:54, deployed ~13:00 (tools/deploy.py; game folder plugin identical to the build).
- Sim preview (`lean_preview.png`): 60 km/h R 60 m -> 25 deg, 50 km/h R 25 m -> 38 deg, 30 km/h R 10 m -> 35 deg.

## P1 in game, rider fix, T9 (2026-10-14)

- Human test of P1: the bike leans, Snake does not follow. Cause VERIFIED in bike_turn.rdc
  (`analysis/frames/rdc_bike_rider_upload_bike_turn.txt`, `rdc_bike_rider_mats_bike_turn.txt`): Snake's object
  matrix (EID 1184..1815, 40 G-buffer draws, b5 / b6 re-uploaded only every few meshes) is the bike's frame pitched
  ~26 deg forward about its side axis (column 0 identical to the bike's, columns 1-2 rotated; rigid). The rider test
  compared forward axes (dot 0.90 < 0.95), so he was never classed as the rider. Fix: compare side axes (column 0).
  Rebuilt + deployed 2026-10-14; UNVERIFIED in game. Snake's draws come BEFORE the bike's in the frame (classified
  against the previous frame's latch + velocity, dt < 0.5 s; fine).
- T9 = T8 + (a) the 4WD's lights-on glow pieces (plv mesh groups 10 -> headlamp, 7 + 13 -> tail lamp; same group
  name hashes + hidden flag, material instances byte-identical, `tools/fmdl_add.py` structural FMDL writer, 7 models
  round-trip) + (b) grip 1.40 / 1.60. Drift: no steering property exists in plv.veh or veh_rl_west_lv.fox2 (lock is
  in the exe); sim: the slide comes from corner speed (bike ~95 km/h through the turns vs the 4WD's 65), not the
  wheelbase; equal front / rear grip spins it; 1.40 / 1.60 = worst slide 14 -> 10 deg. Next lever if still too
  loose: speed-sensitive steering in the plugin (scale the stick's X by speed, as a rider would).

## Open questions (need in-game tests)

1. Steering: does the game yaw WHEELLF/RF themselves (then a bike wheel on WHEELLF swings by track/2 * sin(steer))
   or a separate frame? Can SKL_001_HANDLE drive the fork about the bike's steering axis? fmdl bones carry positions only.
2. Can a second body with the same vehicleTypeIndex coexist with the stock 4WD, or do we go through `fovaFiles`?
3. Spawning from a menu: Infinite Heaven (not installed yet — only IHHook) Lua: how it respawns/places TppVehicle2.
4. Rider pose: 4WD seated pose + moved CNP hand/foot targets — how bad does it look?

## Own bike physics: recon R1 (2026-10-14)

Plan (human chose option 3): the 4WD stays as the carrier (get on / off, collisions, damage, AI, missions, sound); the
plugin reads the input, runs a motorcycle model (`tools/bike_physics.py` becomes the reference) and drives the body.
Steps: R1 recon (find the body + input), R2 speed-sensitive steering (input only), R3 full takeover (carrier grip and
engine near 0, plugin writes the motion).

Static facts (mgsvtpp.exe 1.0.15.4, Steam):
- Input imports: `USER32` raw input (`RegisterRawInputDevices`, `GetRawInputData`, `GetKeyboardState`), `DINPUT8.dll`
  `DirectInput8Create`, `XINPUT1_3.dll` (named `XInputSetState`, `XInputGetCapabilities`; `XInputGetState` has no
  name string -> imported by ordinal 2), `HID.DLL`. The import walk past `SHELL32` stalls (protected image, `.xtext`
  code / 111 MB `.xdata`), not needed.
- Physics: no Havok / PhysX / Bullet strings, no RTTI (`.?AV`) names: Fox's own physics (`PhVehicle*Param`,
  `PhxVehicleAxis`, `PhxVehicleNormalEngine`, `PhxVehicleTransmission`, `PhxWheelConstraintParam`). No public layout
  -> find the body dynamically.

Recon build (`mgsvcs_bike.h`, menu "Motorcycle (side project)" -> Recon; read-only except the input passthrough):
- Scan: bike stopped -> every float triple in private RW memory within 1 m of the drawn bike origin (contiguous, or a
  3x4 translation column), stored with its offset in the bike frame. Ride 40 m -> survivors = triples that stay rigid
  with the bike (tolerance 0.3 m + 0.1 s x speed); logged with lead / lag (s), velocity-matching triples within
  +-256 bytes (world and bike-local), 512 bytes of floats around.
- Input: the exe's pointer slots holding xinput1_3 ordinal 2 / 100 are swapped for a logging passthrough (left stick,
  triggers, once a second while the bike is on screen).

R1 run 1 (2026-10-14, human, log `mgsvcs_core.log`): 5004 MB scanned in 4.0 s, 2853 candidates within 1 m, 346
rigid with the bike after 40 m. Only the first 48 by address were dumped: Snake's skeleton (rotation rows of the
26-deg pitched rider frame, 4x4 with w = 1, offsets round the seat), exact copies of the drawn matrix (err 0.000),
one-frame-old copies (lead -0.035 s, err 0.45 m), two axis points (0, 0, +0.65) / (0, 0, -0.90) and an oriented box
(centre y 0.39, axes + half sizes 0.41 / 1.115 / 1.188). None had a velocity within 256 bytes -> the body not seen
yet. Input: XInputGetState found in 1 exe slot (ordinal 100 in none); no input line, because only successful reads
were logged (gamepad unused or not connected).
Run 2 build (deployed 2026-10-14): all position survivors listed (with allocation base), dumps for those near the
origin / centre of mass or ahead of the drawing; phase B velocity hunt (scan at a straight steady ride, keep through
150 m + 90 deg of turning, nearest position survivor per velocity); input counters + raw-input / GetKeyboardState
passthroughs.

R1 run 2 (2026-10-14, human rode with the KEYBOARD): the scan ran while riding (18 s, 470 candidates, 43 survivors)
and the velocity phase never triggered (needed 1 s at < 0.05 rad/s). Still VERIFIED:
- Input: keyboard only. The game reads it through BOTH GetRawInputData (WM_INPUT, vk 57 W / 41 A / 44 D / 53 S) and
  GetKeyboardState; A / D are digital (full steer while held, the game ramps the angle). XInputGetState polled ~6000
  times, always 1167 (no pad connected).
- Physics data: one heap allocation holds the T8 physics wheel layout exactly: front pair (0, -0.18, 0.78), rear
  (+-0.60, 0.85 / -0.15, -0.72) (hardpoint top / ray bottom, 1.0 m apart), in three time states: lead 0 (= drawn),
  +0.017 s and +0.035 s, plus a body point (0, 0.69..0.71, -0.01) at lead 0 / +0.017 / +0.035 / +0.057 s (centre of
  the two collision boxes, volume-weighted ~ (0, 0.66, -0.03)). The physics runs 1-3 substeps AHEAD of the drawing.
  Triples matching the bike-frame velocity sit 0x400-0x7C0 bytes after the wheel rows (not checked over time yet).
- Front wheel not spinning (human): it IS on SKL_110_WHEELLF (mesh 4 / 5 -> bone 15); since T6 the bike is
  rear-wheel drive and the game evidently spins only driven wheels. Fix in the plugin: roll bone 15 (group 0 slot 12)
  by distance / 0.33 m about the axle at draw time (`[bike] spin = 1`, menu toggle).
Run 3 build (deployed): scan discarded if the bike moves > 0.5 m during it; steady trigger 0.15 rad/s for 0.5 s at
> 5 m/s; after the positions, 4 KB dumps of the two candidates furthest ahead and a pointer search (8-byte values up
to 4 KB below the four furthest-ahead candidates, private memory + exe image = static anchors).
Run 3 build replaced before testing (human: "can't we have a simpler test"): the recon now runs by itself
(`[bike] recon = 1`, once per session, starts when the bike first moves > 2 m/s; set back to 0 after the recon).
The position scan works while riding: target and frame refreshed per 4 MB chunk (tolerance 1 m + 0.1 s x speed);
tracking allows a time lead of up to 0.1 s against the change of bike-frame velocity since the scan, and the lead is
fitted as e.d / d.d with d = v - R vl0. Human test = ride normally for ~2 minutes with some straight stretches.

R1 run 4 (2026-10-14, automatic recon, human rode with a GAMEPAD): position scan while riding worked (6.5 GB in
13.5 s, 2638 -> 600 rigid survivors). VERIFIED / learned:
- Gamepad input via XInputGetState (ordinal 2): left stick X steers (-32768..32767), right trigger = throttle (255),
  left trigger = brake / reverse; raw input / GetKeyboardState not called while the pad is in use.
- The furthest-ahead candidates (lead +0.03 s, allocation with 57 survivors) sit 1.3-1.5 m up round the seat with
  tilted quaternions and capsule-like 4th components: Snake's ragdoll / character physics, NOT the bike.
- The vehicle block again: front wheel row (0, -0.18, 0.78) at +0, rear rows at +0x50 / +0x60, body point
  (0, 0.71, 0) at +0x450 (allocation 0x13D400000 this session). Not dumped (dump cap spent on lower addresses).
- Pointer search: no exe-image (static) holder within 4 KB of any target; dropped. Global velocity scan: 16384
  candidates (list full) at 0.68 m/s tolerance, 0 kept after 37 m; dropped.
Run 5 build (deployed): after the positions, find the block by the wheel layout, dump 8 KB, then for 1500 moving
frames count per float in +-4 KB how often it matches the measured velocity (world / bike frame), the turn rate
(+-) and (0, +-rate, 0); offsets matching > 70 % are logged, then a second 8 KB dump.

R1 run 5 (2026-10-14): front wheel roll VERIFIED in game (human: "front wheel spins now"). The "vehicle block" (found
by the wheel layout, 8 KB dumped at start and end, 1500 moving frames correlated) holds NO velocity / turn rate: it is
the physics RAYCAST REQUEST list: records `{type 4, ray start (x, y+1, z), ray end (x, y, z)}` 1 m long per wheel,
pointer + flags `#00800700 #01300001`, for every vehicle on the map (other sets parked at 575 / 1287 / 1571 m).
Body search rethought: a run-4 survivor sat at exactly the predicted centre of mass (shape centre (0, 0.66, -0.03) +
centerOfMassOffset (0, -0.6, 0) = (0, 0.06, -0.03)) with a 1.85 m error (dropped in run 5, not dumped).
Run 6 build (deployed): orientation search. Fox rigid-body records (Snake's ragdoll, run 4) = position (x, y, z, w)
then quaternion. Scan 16-byte records: unit quaternion within 0.06 of the bike's drawn orientation (8 conventions:
conjugate / w-first / negated) right after a position within 3 m; keep through 60 m + 90 deg of turning (quat err
< 0.12); dump the survivors' records (-256 / +768 bytes) and correlate those windows with velocity / turn rate.

R1 run 6 (2026-10-14, keyboard): FOUND the bike's rigid body (orientation search: 10 records -> 4 kept the bike's
orientation through 60 m / 142 deg; all in one record, allocation 0x1F5800000 this session). Layout, byte offsets
from the first position field P (record also reachable through its self-pointers; logged dumps Q1 / QE1):
- P+0: position (x, y, z, w = 0.33) + quaternion (x, y, z, w) (convention 0 = same as our matrix->quat);
  P+32: linear velocity (world), P+48: angular velocity (world)
- P+176 / P+208: position + quaternion again (two more states), P+240 / P+256: (x, y, z, r) pairs (bounds?),
  P+272: linear velocity, P+288: angular velocity, P+304 / P+320: linear / angular velocity (another state)
- P+384: centre of mass in the body frame (0, 0.06291, -0.0298, 0) = shape centre + centerOfMassOffset (predicted)
- P+400: world inertia tensor 3x3 (rows of 4), P+448: its inverse, P+496: mass 350, P+500: 1 / mass 0.002857
- before P: the shape list with our box offsets (0, 0.62, 0) and (0, 0.98, -0.25) and a (0, 0.71, 0) point
Velocity check: measured (3.46, -3.44, 17.25) vs P+32 (2.77, -3.48, 16.89) at the start; (1.61, 0.79, -5.95) vs
P+224-ish (1.24, 0.66, -5.60) at the end (other record copy). The per-frame correlation logged nothing: the velocity
measured from drawn positions is too noisy for its tolerance; the two dumps are conclusive.
Runtime finder: signature = mass 350.0 followed by 1/350 at P+496, centre of mass (0, 0.06291, -0.0298) at P+384,
quaternion at P+16 matching the drawn orientation. Next: a write test (add velocity, see the bike react), then the
bike-feel layer (cancel sideways slip, limit the turn rate by speed) by writing linear / angular velocity.

## R2: write test + first handling layer (built + deployed 2026-10-14, UNVERIFIED in game)

- Body finder (`mgsvcs_bike.h` bike_find_thread): background scan of private RW memory for mass 350.0 followed by
  1/350 (16-byte aligned, at P+496), accepted when P+0 lies within 5 m of the drawn bike and P+16 matches its
  orientation (quat err < 0.15); re-checked every frame, searched again after 30 bad frames (despawn / reload).
- Write test: F1 (`[bike] push_key`) adds 4 m/s along the bike's forward axis to all three velocity copies
  (P+32, P+272, P+304) and logs the copies before, right after, and for 6 frames -> which copy the solver keeps.
- Handling (`[bike] grip`, menu "Motorcycle handling", default OFF): per frame, read P+272 / P+288; remove the
  sideways velocity with time constant slip_time 0.08 s, at most grip_side 15 m/s^2; clamp the yaw rate (world Y)
  to min(turn_low 0.47 x speed, turn_lat_g 1.0 x 9.81 / speed) (steering geometry 35 deg / 1.5 m at low speed,
  1 g = 45 deg lean at speed); changes written as deltas to all three copies. Only when upright (drawn up.y > 0.8)
  and |forward speed| > 1 m/s.
- Offline check before the in-game test (human asked for a simulation first): `tools/bike_ride_sim.py` = the
  calibrated physics (bike_physics.simulate, now with a per-frame hook + slip / heading columns) with T9, with and
  without the layer applied at 60 fps (the game's rate in the log). Results (game_dumps/bike_build/ride_sim.png):
  fast full-lock corner slide 4 -> 1 deg, radius 50 -> 58 m at ~90 km/h; slalom radius 51 -> 76 m; hard braking in
  a turn: as-is SPINS (90 deg), with the layer 6 deg; keyboard corner same as gamepad; slow U-turn radius 3 m either
  way but 10 -> 6 km/h (slip removal costs speed at full lock); reverse slide 24 -> 10 deg; F1 push +14 km/h. No
  oscillation or roll-over. The yaw clamp leaks between frames (1 g formula -> ~1.3 g effective), so the drawn lean
  sits at its 40 deg cap in fast turns; corner force 0.8 if that looks too tight.
- 2026-10-15 tuning (sim sweep, mean lateral g over the corner): leak compensation (aim lower by half the turn rate
  gained since the last write, smoothed 0.3) puts a 1 g setting at 1.02 g (fast corner) / 0.99 g (slalom), was
  1.16 / 1.17; slip_fade 3 m/s (slide removal faded in from 1 m/s) -> full-lock U-turn 6 -> 7 km/h with no extra slide
  when braking in a turn (5 m/s made that 10 deg). Final sim: fast corner 66 m at 93 km/h (a real bike at 45 deg,
  1 g: 68 m), slalom 89 m, brake-in-turn 6 deg (as-is spins), keyboard = gamepad. Ported to C++ + `[bike] slip_fade`,
  built + deployed 2026-10-15, UNVERIFIED in game.

## P2 legs (2026-10-15, built + deployed, UNVERIFIED in game)

- Snake's base body = `sna8_main0_def.fmdl` (plparts_naked; gold / silver share it): 26 of the 41 rider draws in
  bike_turn.rdc match its meshes; the other 15 are parts from another model (outfit / head / arm). Leg bones (one
  skeleton, identical bind positions in all 43 plparts models): left 13 hip, 14 knee, 15 ankle, 16 toe; right 17-20;
  sna8 bone group 4 holds them at slots 2-5 / 6-9 (meshes 20-23, draws 1556-1590).
- VERIFIED from the capture (palettes dumped to `analysis/frames/rdc_bike_rider_palettes_bike_turn.json`, skinned
  offline in `tools/bike_legs.py`): in game the ankles sit at z +0.14..+0.17 in the bike frame, 0.35 m AHEAD of the
  pegs (CNP_FOOTSTEP (+-0.275, 0.326, -0.202)) = "feet where the motor is" (human).
- Two-bone IK (knee kept in its bending plane, foot carried with its animated orientation): pegs (ankle at peg +
  (0, 0.08, -0.07)), stopped (left ankle at (0.36, 0.09, -0.12)). Preview `game_dumps/bike_build/legs_preview.png`.
- Plugin: `src/plugin/mgsvcs_bike_legs.h` generated (`tools/bike_legs.py --emit-header`): 71 leg-mesh index counts
  from all 43 outfits with their slots (4 ambiguous counts left out). At the rider's bone upload the palette is
  copied (lean included); at the first draw of a listed leg mesh the IK runs on the copy (slots validated: hip
  within 0.35 m of the pelvis, thigh 0.43 / shin 0.44 m) and the palette is mapped again WRITE_DISCARD before that
  draw (own Map / Unmap skipped by the hooks via t_bikeRemap). Feet: left down when |forward speed| < 0.8 m/s
  (up again above 1.5), both down when reversing, eased 0.25 s. `[bike] legs = 0`, menu "Feet on the pegs, foot
  down when stopped".

## First in-game test of R2 + P2 (2026-10-15, human: "gameplay still doesn't work well, S doesn't slow / stop, feet
## not working") and fixes
- Push test VERIFIED: F1 adds 4 m/s and it stays in all three velocity copies over the next frames (5 pushes logged)
  -> writing the body's velocity drives the bike.
- Body tracking broke: found in 0.6-1.2 s, then "lost" and "not found" for minutes: the check accepted only one
  quaternion sign (q and -q are the same rotation) -> the handling layer was mostly inactive. Fix: either sign in
  the finder; once found, the record stays valid while it keeps mass 350 + 1/350 at P+496 and lies within 10 m.
- Legs never applied: the validation required the hip within 0.35 m of the model origin; in the capture the hip is
  0.98-1.0 m from it (bone lengths 0.430 / 0.440 m do match). Fix: lengths only.
- Brake: S / left trigger did not slow the bike (cause not measured: our pack lowered maxBreakTorque to 6000 / 2500,
  or the game brake model differs). Added a plugin brake with the handling on: up to `[bike] brake` 8 m/s^2 (0.8 g)
  against forward motion while S (GetAsyncKeyState) or the left trigger (xinput1_3 ordinal 2 called directly) is
  held. Once-a-second log line "bike handling: km/h, sideways, turn (limit), brake input, legs".

## Second in-game test (2026-10-15) and round 3
- Log VERIFIED: body tracked the whole ride (found once, never lost); legs 80 000+ palettes re-posed, 0 skipped;
  sideways slide <= 0.4 m/s at up to 67 km/h (no drift); turn-rate limit active (37 deg/s vs 31 limit at 65 km/h);
  S read as brake input 1.0; reverse reached -16 km/h. At 23 km/h the game itself turned only 37 deg/s (10 m circle).
- Human + Steam screenshot 20261015105207: stopped pose distorted: the boot went down, the camo trousers stayed in the
  riding pose. Cause: sna8 ("Naked" outfit = shirtless + camo trousers) skins the trousers mostly to HELPER bones that
  are children of the leg chain (left thigh 112 / 113, left shin 118 / 141 / 142, right thigh 115 / 116 / 143 + 123,
  right shin 144); the IK moved only 13-20. Fix: helpers get their segment's change (thigh / shin / foot); header now
  lists them per mesh (102 index counts); palettes with helpers only (pouches, groups 5 / 6) reuse the changes
  computed for the leg palette earlier in the same pass (< 20 ms). Preview `game_dumps/bike_build/legs_helpers.png`
  (no helpers = the in-game distortion; helpers = clean; foot ahead of the peg = more natural -> ground target
  (+-0.40, 0.09, +0.06), not leaned with the drawn lean; stopped bike + rider lean 6 deg onto the planted foot).
- Human: "should curve / lean much more, especially at slow speed": steering assist (`[bike] assist`): the plugin
  follows the stick / A-D (A / D ramped 4 / s) toward min(assist_low 0.4 x speed, assist_g 1 g x g / speed), time
  constant 0.15 s, minus half the game's push between frames; armed only after 30 turning frames show which way
  the physics turn rate counts vs the drawn heading. Sim (tools/bike_ride_sim.py, assist on): fast corner on target
  1.01 g, tightest circle 2.5 m, proportional to the stick.
- Human: reverse should be slow (paddling) and the 4WD look-back / arm-up animation makes no sense: reverse capped
  at `rev_max` 1.5 m/s (braking unaffected: it acts only while rolling forward); `rev_pose`: while reversing every
  non-leg palette slot comes from the rider's palettes kept while riding forward upright (keyed by index count +
  start index + base vertex, which needed bike_note_draw(ctx, count, start, base) in core).

## Third in-game test (2026-10-15) and round 4
- Human: "much better"; legs / clothes tear off the skeleton when fast; something leaves the rig when reversing; lean
  not in sync with the physics; make it more fun (Days Gone). Log: assist armed and on target (e.g. 15 km/h: 87 deg/s
  of a 97 limit; 72 km/h: 23 of 28), riding pose reused ~97k, legs re-posed 362k / SKIPPED 84k (rejected palettes).
- Causes + fixes:
  - Snake is drawn before the bike each frame -> the IK used a frame-old bike world (0.37 m at 80 km/h). Now
    rel = Ws^-1 * Wb is paired in the same frame (rider world kept at his upload, combined at the bike's latch).
  - Rejected palettes (other LOD / shadow meshes sharing an index count) still moved their helper slots with
    another palette's change -> cloth torn. Helpers now move only if their own palette's leg IK ran (helper-only
    palettes still use the pass's fresh change).
  - Reverse pose kept only non-leg slots in the rider's own space while the reverse animation moved hips / root:
    now the WHOLE kept palette is used, placed where it was on the bike (M = rel_now * rel_kept^-1 * M_kept), then
    the legs IK to the ground.
  - Lean: from the physics body's own forward speed and turn rate (heading convention via the sign check) instead of
    the twice-smoothed drawn heading; lean_smooth 0.15 -> 0.10.
  - Fun: `accel` 3 m/s^2 extra pull at full throttle (W / right trigger) fading to 0 at `accel_vmax` 35 m/s;
    `slide` 0.5 power slide (throttle x |steer| removes up to 85 % less of the sideways slide, turns up to 35 %
    harder). Sim: stable, no spin; corner speed 93 -> 115 km/h.

## Fourth in-game test (2026-10-15) and round 5
- Human: improved; "something stiff behind Snake" (screenshots 2026101512xxxx: a straight pink rod stretched from
  his neck / shoulder back over the seat = skin triangles pulled by one wrongly moved bone); the 4WD look-back reverse
  animation still sometimes (top-down shots: camera far = other LOD meshes, not in the riding-pose cache); should
  curve / lean more; left foot points up (kept the 4WD clip's pedal angle).
- Fixes: helper bones move only if their current position lies within 0.25 m of their leg segment (0.35 m of the
  ankle for foot helpers) - header now carries each helper's bind position (101 index counts); foot turned about
  the new ankle so ankle -> toe points (bike frame) (+-0.15, -0.30, 1) on the peg, (+-0.20, -0.05, 1) on the ground
  (preview legs_preview.png); plugin reverse (`rev_plugin`): below 0.8 m/s forward with Snake SEATED (root at
  ~(0, 0.11, -0.84) in the bike frame) S / left trigger are hidden from the game (XInput LT zeroed, raw-input S ->
  VK_NONAME, GetKeyboardState S cleared, via the exe-slot passthroughs) and the plugin paddles backwards at up to
  rev_max -> the game never enters its reverse state; above 1.5 m/s S reaches the game again as a brake. Turning:
  assist_low 0.4 -> 0.5 (2 m circle), assist_g 1.0 -> 1.25 g, lean_max 40 -> 52 deg, drawn lean from the assist's
  own turn rate (leads the physics). Sim: stable, 2.0 m tightest circle, 74 m at 114 km/h.

## Lean / grip / crash design (2026-10-15, simulation only) + tip-over test (deployed)
- Human: lean from curve / speed / terrain, and the bike falls when it leans too much. `tools/bike_lean_sim.py`
  (ride-sim physics + assist, per surface): lean needed = atan(speed x turn rate / g); lean allowed = atan(mu) -
  off-camber; grip used = friction circle sqrt(side^2 + brake^2) / (mu g); states grip < 0.85 < warning < 1.0 <
  slide. Surfaces mu: asphalt / rock 1.15 (49 deg), packed dirt 0.75 (37), grass 0.60 (31), sand / gravel 0.45
  (24); rain x 0.7.
- Rules found by iterating: a slide counts toward a fall only with real lean (side force > half the grip; upright
  overuse = wheelspin / lock-up warning); measure over 100 ms like the plugin's per-frame view; full stick = 85 %
  of the grip (95 % overshot by 6-13 %); front tuck (no throttle) falls after 0.25 s or > 125 %; throttle drift
  falls after 1 s or > 130 %.
- Design A "hardcore" (full stick = asphalt limit everywhere): loose ground needs a gentle stick (60 % stick
  crashes on grass / sand). Design B "surface-aware" (full stick = this surface's limit): steering alone is safe
  (warnings), falls come from holding a throttle drift > 1 s, riding from asphalt onto loose ground mid-turn,
  off-camber sand; braking mid-corner stands the bike up (warning). Charts game_dumps/bike_build/lean_sim_A/B.png.
  Recommendation B, with A as a "hardcore" switch. Open: surface detection in game (wheel raycast results' material,
  or the footprints G-buffer class), and what the game does with a vehicle on its side.
- Tip-over test deployed: Shift + push key (F1) rolls the body about its forward axis at 6 rad/s for 0.35 s; logs
  tilt / speed / Snake seated / rider last seen every 0.2 s for 4 s ("bike tip test").
- 2026-10-15: human chose design B only. Built + deployed (UNVERIFIED in game), `[bike] grip_model` / menu "Lean limits
  and falls": lean allowed = atan(ground_mu) - off-camber (carrier's left axis rising while turning left), assist
  full-stick limit = grip_safe 0.85 x that grip; friction-circle monitor (side force 100 ms, along 50 ms); states as in
  the sim; warning = 7 Hz drawn wobble 2-5 deg; fall = drawn lean to 85 deg onto the inside in ~0.4 s, body slides at
  0.55 g with yaw damped, W / A / S / D, triggers and stick hidden from the game; 1.5 s after stopping it is picked
  up (1.2 s). Surface = one `ground_mu` (default 0.75 packed dirt) until surface detection; Snake stays on the bike
  when it is down until the tip-over test shows how the game handles a fallen vehicle.
- 2026-10-15 crashes (human: "it's crashing the game"): dumps 14:23 / 14:27 = 0xc0000409 fail-fast code 5 (invalid
  parameter) in ucrtbase called from the plugin: the "bike handling" log line grew with the grip fields past its
  220-byte buffer and sprintf_s fails fast. Fix: every bike log line uses _snprintf_s(..., _TRUNCATE) (45 calls), that
  line has 512 bytes. Dump 14:14 = access violation inside d3d11.dll in a session with NO bike on screen (RT test +
  hair features running) -> not the bike. Dumps 12:53 / 13:15 = code 7 abort (game exit).
- 2026-10-15 human: "the game walks without input, even after getting off the bike". Cause: the raw-input
  passthrough hid S (plugin reverse) and W/A/S/D (bike down) for key RELEASES too; a key pressed before the hiding
  began never got its release -> held forever in the game. Fix: only key presses are hidden (RI_KEY_BREAK passes).
  XInput / GetKeyboardState are polled states (no stuck keys possible there).

## Tip-over test result (2026-10-15) and physical falls
- VERIFIED (log "bike tip test"): one 0.35 s roll push reaches ~45 deg and the carrier rights itself (low centre of
  mass); repeated pushes took it to 108-114 deg: then "Snake seated 0" while still next to the bike (the game throws
  him off by itself), and within ~1 s the game stands the empty vehicle up again (tilt back to 0-1 deg).
- First fall in game: "front tuck, 21 km/h, grip used 131 %, lean 30 / 35 deg": a braking spike, unfair.
- Changes: instant falls only from the side force (> 125 %, drift > 130 %), braking / driving overuse must last
  0.25 s; the plugin brake is cornering-ABS (only the grip left after the turn); a fall rolls the carrier at 8 rad/s
  onto the inside until > 105 deg (or 1.5 s) so the game ejects Snake; scraping at 0.55 g; driving inputs hidden only
  while Snake is still seated; state 5 = down with Snake off: drawn on its side (85 deg) once the game has stood the
  carrier up, until Snake is seated again -> picked up over 1.2 s. If the game keeps him on, the old pick-up after 3 s.
  Rider lean and leg IK now only for a SEATED rider (Snake walking round the bike after a fall was classed as rider).
- Dumps 14:38 / 14:46: code 7 abort in msvcr110 = the game's own exit, not the plugin.

## Sixth test (2026-10-15 15:xx) and round 6
- Human: falls too buggy -> remove; floating thing still; look-back reverse still (screenshots 151506 / 151510);
  reverse / forward keys sometimes dead; body sometimes flashes. Log: allowed lean jumped 3-72 deg (carrier roll from
  every suspension bump read as off-camber), falls held W / A / S / D hidden (state 3-5), riding pose reused 28k
  times (the game still reversed).
- Causes / fixes: S pressed while rolling (a brake, passed to the game) and held through the stop = the game's own
  reverse -> on taking over, the plugin sends one S key-up (SendInput) and hides the held key's repeats; the riding-pose
  cache stitched cached parts onto uncached LOD parts (floating piece, flashing) -> `rev_pose` default 0; the seated
  test flipped for single frames (lean / legs / key hiding toggled) -> bounds widened (|lat| < 0.35, along -1.4..-0.3,
  up -0.4..0.6) + hysteresis (seated after 0.15 s in place, unseated after 0.5 s out); falls ARCHIVED (grip_model INI
  only, no menu). Hair strands in 145519 / 145536 are another session's test.

## Code review (2026-10-15, human asked for major bugs / edge cases) and fixes (built + deployed, UNVERIFIED)
1. Key hiding flags were set inside the handling block, which stops running when the body is lost, the carrier tips
   past ~37 deg or the menu switch goes off -> S could stay hidden from the game, on foot too. Now a 0.15 s watchdog:
   the hiding counts only while confirmed every frame (bike_sup_rev / bike_sup_drive).
2. "Rider" was anyone within 1.5 m facing the bike's way (soldier, D-Dog, Quiet) and overwrote Snake's world (legs,
   seated test, rel). Now kind 2 only on the driver's seat (root within the seat bounds in the predicted bike frame,
   looser for 0.3 s after he was seen there = hysteresis); "seated" = a rider upload in the last 0.3 s.
3. Several bikes of this type exist (the replaced Africa 4WD: patrols, parked; 4 mass-350 bodies in the log); the
   first one drawn each frame was latched. Now, within a frame, the candidate closest to the predicted position of
   last frame's bike wins (camera distance only with no history).
4. The body record stayed valid on mass + 10 m: a parked bike's record could be driven. Now also position < 5 m and
   orientation (either quaternion sign) every frame.
5. Index counts two outfits use differently were dropped from the leg table (right-thigh holster / pouch 411 / 186 of
   the Naked outfit never moved = the floating piece). Now every variant is a row (154 rows, 119 counts); rows with a
   chain: the first whose IK passes the bone lengths; rows without one (pouches, a lone hip bone): the one with the
   most bones on the legs. Leg bones of an incomplete chain follow their segment like helpers (position-checked).
6. Only the palette's first draw was tried; if that mesh was not in the table the group was skipped that frame (which
   mesh draws first varies with culling / LOD = flashing). Now later draws are tried until a table mesh comes.
7. Boost, brake, slide and steering read W / S / A / D directly and pushed an empty rolling bike: now only with Snake
   seated (else no assist: the old turn-rate limit).
8. F1 push / Shift+F1 tip-over were always on: now only with `[bike] dev_tests` / the menu checkbox.
9. The steering input was read only above 1 m/s (a key pressed while stopped steered the first metres): every frame.
10. The rider lean used the frame-old bike world: now rel * Rz * rel^-1 with the same-frame rel.

## Seventh test (2026-10-15 ~15:45) and fixes
- Human: something still floats (screenshots 154441 / 154455 / 154520: thin rods up from Snake's back / neck and NO
  rifle on his back although the AM MRS-4R is equipped = the rifle's palette stretched); reverse does nothing; the
  bike keeps rolling off the throttle; lean better with less.
- Causes / fixes:
  - Rods: since the review, palettes are tried at later draws and rows without a chain were accepted on a distance
    check -> the rifle's palette (drawn with Snake's world) could take a leg change. Now the leg palette of the pass
    records every leg / helper bone (by bone id, header carries hbone; 191 rows) before / after the change, and any
    other palette is touched only if one of its bones EXACTLY matches a "before" (same bone, same pass); its matched
    bones take the very same "after", its other helpers follow their segment. Rifle / head / neck never match.
    (sna8 groups 5 / 6 = pelvis 0 / 1 + helpers 115 / 123: helper 115 is also in group 4, so they anchor.)
  - Reverse: the paddle added 2.5 m/s^2 x dt (0.04 m/s a frame) and the game holds a stopped vehicle every step: the
    bike never moved (log: 0 km/h with brake 1.00). The paddle speed now ramps at 2 m/s^2 and the body is SET to it
    each frame.
  - Coasting: `engine_brake` 0.8 m/s^2 + 0.0015 v^2 drag off the throttle (seated, with the handling on).
  - lean_gain 1.0 -> 0.75.

## The rod behind Snake: found (2026-10-15 ~16:20)
- Human A/B: the rod (pink strip from Snake's right shoulder backwards, screenshots 161826 / 161828) appears only with
  "Feet on the pegs" on (161701: off, no rod). Not the rifle (vehicles hide it, 14 Oct screenshot), not strand hair.
- Cause VERIFIED in bike_turn.rdc: Fox writes only a group's own bones into a palette; the slots after them keep
  LEFTOVERS of the previous upload at the same slot numbers (pouch palettes 1608 / 1620 = the leg palette's slots
  2-20 verbatim). The exact-match anchor matched such a leftover and wrote leg matrices into slots that are real
  shoulder / neck bones in that palette.
- Fix: a match counts only when the bone sits at a slot different from its leg-palette slot (a leftover sits at the
  same slot); a row is accepted only with >= 1 real match and no contradicting bone; chain rows whose hip slot is a
  leftover copy are skipped; a leg chain must also be posed (hip >= 0.3 m from its rest position: identity / unanimated
  slots pass the bone-length check exactly - the bike's palette did, hip offset 0.000 m; Snake 0.999 / 1.105 m).
- Offline emulation of the rules on the captured frame (Python copy over every rider palette in draw order): touched
  = leg palette 1556 (chain), pouches 1608 / 1620 (anchored, 1 real match each), outfit palette 1241 (chain, posed);
  untouched = 1340 / 1370 / 1388 / 1658 (incl. the other model's same-size 411 mesh that the old rule could take).

## 9th test (2026-10-15): rod still there after the leftover fix

- Log: riding pose cache was ON (74 133 reuses) but the rod shows at 0 km/h, where the cache is not applied: not the cache.
- Weak spot found: a helper bone was accepted by POSITION only (bind point within 0.25 m of its leg segment). A pelvis /
  spine bone at that slot (a row of another outfit with the same index count) passes that and then takes the thigh's
  rotation about the hip = skin pulled from the back. New check: the helper's skin matrix must be turned like its
  segment's (skin = world x bind^-1, a rigid child has the SAME skin matrix). bike_turn.rdc leg palette 2994: real
  helpers cos >= 0.93, pelvis cloth 111 / 114 = 0.81-0.86, pelvis 0 = 0.58, spine 1 = -0.16 -> cut at 0.87.
- Evidence for the next test: the log names every mesh (index count) / slot / bone the leg code moves, once each
  ("bike legs: mesh N slot S (bone B) moved: ..."); dev tests show three switches (leg bones / trouser helpers /
  pouches) to find the culprit part in one session.
- Human guess: "could it be Snake's tongue?" (pink rod). bike_turn.rdc supports a non-body culprit: draw 1782 (444
  indices) is drawn in its OWN object world 0.85 m from the body yet matches table row 444 (some outfit's leg mesh);
  draws 1241 (288) / 1370 (144) also hit the table but share the body's world. New guard: once the leg palette ran this
  pass, chain rows and the other-palette copy only run for draws with the SAME b5 world (exact). The log line now gives
  the moved object's distance from the body's.
- 10th test: dev switches -> rod goes with "trouser helpers" off (and with "leg bones" off, which stops helpers too).
  Log named it: mesh 288 (same object world as the body; capture draw 1241) took the leg chain IK on slots 3-10 plus
  "helpers" 82 / 83 / 85 / 86. In the capture every bone of palette 288 has the SAME matrix (rigid, head-attached
  piece: face / mouth, the human's tongue guess): a rigid transform keeps the rest lengths and the head is > 0.3 m from
  rest, so both IK checks passed. Fix: the leg must be articulated, thigh vs shin skin rotation cos <= 0.985 (real
  leg palette 0.51 / 0.55, palette 288: 1.000).
- 11th test: rod GONE (human confirmed). New: legs flicker peg pose <-> game pose. Cause: the same-object guard on the
  chain rows compared with the last chain pass within 0.02 s, but a 60 fps frame is 16.7 ms: while moving, the previous
  frame's body world differs -> every other frame skipped. Guard removed from the chain rows (the knee-bend check covers
  the rigid piece); kept on the other-palette copy (same-frame exact matches only).
- Frame-rate audit (human: "what if the user has more or less than 60 fps?"):
  - leg pass windows 0.02 s -> kBikePassWindow 0.1 s as a backup only; exact matrix matches decide. The leftover test
    skips the leg palette's own draw (count / start / base), else a paused or photo-mode frame above 50 fps (identical
    matrices) would flag the real legs as a leftover of the last frame = flicker.
  - same-frame rider / bike pairing: fixed 12 ms -> half the measured frame time (clamped 2-12 ms); above 83 fps the
    old value paired the previous frame (legs a frame behind at speed).
  - bike position prediction: fixed 0.016 s -> measured frame time (smoothed).
  - physics / handling / hysteresis already use measured dt or seconds.

## Extra vehicle: spawn recon (2026-10-15)

Offline (free-roam packs extracted to `game_dumps/free/`, gitignored; `tools/fox2_dump.py`):
- Free roam loads its vehicles INSIDE the mission pack (`f30010.fpkd` / `f30020.fpkd`, `*_item.fox2`), not from the
  `veh_mc_*` packs: one `Vehicle2GameObject` (TppVehicle2, totalCount 22, realizedCount 3) + `TppVehicle2Parameter`
  maxBodyTypeCount 4 + named `GameObjectLocator`s (veh_lv_0000.., veh_trc_0000..) + `TppVehicle2BodyData`.
- Body data per map (VERIFIED, fox2): Afghanistan 30010 = east LV (vehicleTypeIndex 2, slv parts) + east truck (4, smt);
  Africa 30020 = west LV (1, plv parts) + west truck (3, nmt). Each: proxyVehicleTypeIndex = its type, bodyImplTypeIndex
  1 (light vehicle) / 2 (truck), bodyInstanceCount 3. So 2 of 4 body types are free in each map.
- Spawn lists: f30010 13 east LV + 6 east trucks (instanceCount 2+6+13+1); f30020 11 west LV + 10 west trucks (2+10+11+1).
- Reinforcements (TppReinforceBlock): Afghanistan east WAV / WAV rocket / east tank, Africa west WAV / cannon / tank,
  into slot `reinforce_vehicle_0000` (Respawn type=9 in the decompiled script). Sortie vehicles are always WEST types
  (veh_rl_west_lv = the pack our test build replaces).
- Plan (HYPOTHESIS until tested): our bike pack = its own TppVehicle2BodyData (own parts / physics / skeleton) with a
  vehicleTypeIndex the map does not use (Africa: an EAST type, none loaded there; Afghanistan: a WEST type, only the
  sortie vehicle uses one), bodyImplTypeIndex 1 + proxyVehicleTypeIndex of a light vehicle (riding animations), added to
  the free-roam pack list at mission load through the game's Lua (route of mgsvcs_dog.h, written but never run), then
  Respawn a slot + SetPosition next to Snake from our menu.

In game, test S1/S2 (`src/plugin/mgsvcs_bikespawn.h`, built + deployed, UNTESTED): developer tests -> "Spawn test":
logs the Vehicle enums (numbers), instance counts, every slot's id / position; then Respawns the farthest stock LV slot
with the map's own LV type and SetPositions it 6 m in front of Snake; logs the result after ~1.5 s. Proves the menu
spawn path with stock content only, before any pack is built.

### S1 / S2 result (human: "it did", 2026-10-15) — VERIFIED
- Afghanistan 30010: Respawn veh_lv_0011 (5094 m away) type 2 -> true; SetPosition 6 m ahead (rotY = vars.playerRotY,
  degrees) -> the Soviet 4WD stood 6.1 m from Snake 1.5 s later; human saw it.
- Vehicle.type values = the body data's vehicleTypeIndex (EASTERN_LIGHT_VEHICLE = 2). Full map from the rl packs'
  body data: 1 west LV, 2 east LV, 3 west truck, 4 east truck, 6 east WAV, 8 east tank (5 / 7 = west WAV / tank,
  HYPOTHESIS). bodyImplTypeIndex: 1 LV, 2 truck, 3 WAV, 5 tank. The Vehicle.* enum tables are userdata-backed (pairs
  gives nothing useful).
- Slot ids: TppVehicle2 25600 = the player's sortie vehicle (vars.playerVehicleGameObjectId; the bike), 25601
  reinforce_vehicle_0000 (no position = not spawned), 25602-07 trucks, 25608-20 veh_lv_0000-0012. Vehicle.instanceCountMax 60.
- Sortie packs (veh_rl_*) carry bodyInstanceCount 1: the sortie bike cannot be spawned twice. The extra bike needs its
  own pack + body data.

### S3 plan (next)
- `tools/bike_build_test.py` gains an "extra" target: pack `/Assets/mgsvcs/pack/bike/mgsvcs_bike.fpk(d)`; the files
  whose content differs from the stock 4WD (fmdl, fcnp, .ph, .veh, .parts, body fox2) get new paths
  (`/Assets/mgsvcs/bike/...`, FilePtr hashes rewritten with fox2_edit); identical files keep stock paths.
  Body data: bodyInstanceCount 1, bodyImplTypeIndex 1, proxyVehicleTypeIndex 1 (4WD riding), vehicleTypeIndex per
  map (Africa 2 = east LV, unused there; Afghanistan 1 = west LV, clashes only with a sortie 4WD -> two pack variants).
- Plugin Lua: free-roam pack-list wrap adds the map's variant (dog route A code); menu button "Spawn the motorcycle":
  Respawn a slot with the bike type + SetPosition. Then the stock veh_rl_west_lv comes back (test pack uninstalled).

### S3 built (2026-10-15, UNTESTED in game)
- `tools/bike_build_extra.py` (from the T9 build): packs `mgsvcs_bike_afgh` (vehicleTypeIndex 1) / `mgsvcs_bike_mafr`
  (2), proxy 1, impl 1, bodyInstanceCount 1; renamed: model `/Assets/tpp/mecha/mgsvcs_bike/Scenes/mgb0_main0_def.fmdl`,
  windshield, fcnp, `/Assets/tpp/parts/mecha/mgsvcs_bike/mgb0_main0_def.parts` / `mgb.ph` / `mgb.veh`, body
  `/Assets/tpp/level_asset/vehicle/mgsvcs_bike_<map>.fox2` (entity names mgsvcs_bike_<map>|...). The parts file's
  EntityLinks (archivePath = its own path, 18) are renamed too. Repack round-trip + stale-reference check pass.
  MakeBite folder `game_dumps/bike_build/X1_mod`.
- Plugin (`mgsvcs_bikespawn.h`): [bike] extra = 1; GetMissionPackagePath wrap adds the map's pack when snakebite.xml
  lists it (returns a table: TppPackList.MakeMissionPackList); menu "Spawn the motorcycle next to Snake" = Respawn
  the farthest veh_lv slot with type 1 / 2 + SetPosition; the same slot again on later presses.
- Test rule for now: in Afghanistan do not bring a 4WD on sortie (its pack is also body type 1; the T9 sortie pack is
  still the bike until it is uninstalled).
- S3 1st try (human: "nothing spawned"): packs installed (snakebite.xml lists both), Lua wraps in, but the game was
  Mission 1 (10020, Phantom Limbs), not free roam: every press logged "free roam only". Fix: the menu now shows the
  last result line under the button. Retest in free roam (ACC -> Free Roam -> Afghanistan).

### S3 result (human: "it worked", 2026-10-16) — VERIFIED in Africa
- Log: "bike pack added to mission 30020: mgsvcs_bike_mafr.fpk"; Respawn veh_lv_0008 (4236 m away) type 2 -> true;
  SetPosition -> 1.6 m from Snake; 2nd press re-used the same slot. The plugin's bike layer found the new body (mass
  350, 5.9 s), steering assist armed, legs re-posed: the extra bike rides like the test one.
- So: an extra body with vehicleTypeIndex 2 / proxy 1 in a map whose own 4WDs are type 1 works, and the pack-list wrap
  (first in-game use of that route) loads a new pack into free roam.
- Open: Afghanistan variant (type 1) not tried yet; uninstall the T9 test pack (stock 4WD back) and recheck both maps.

### "The bike no longer spawns" (2026-10-29) — same cause as the 1st S3 try
- Latest session's log: the press reached our Lua (bridge + update wrap fine under companion mode) and was refused:
  "bike spawn: bike: free roam only - this is mission 10020". Sessions 656 / 657 / 660 / 661 are all Mission 1
  (Afghanistan, no "bike pack added" at load); the last free-roam loads (654 / 655) added the packs normally, and no
  free-roam press happened since the 10-16 success. Packs still in snakebite.xml, [bike] extra = 1, spawn_probe = 1.
- Fix (UX, the spawn path is unchanged): Lua passes vars.missionCode to MgsvCsBikeWant every update; the menu shows
  "Free roam only: this is mission N" and disables the button in a story mission (poll < 3 s old); refusals are also
  put on screen with TppUiCommand.AnnounceLogView (pcall; a failure logs "on-screen message failed").
- Story missions are NOT supported on purpose: their vehicles are mission-scripted slots (Respawning one could break
  the mission) and their body types are unknown per mission.

## Engine sound (2026-10-16)
- No motorcycle sound in the game: vehicle banks are plv / wav / smt / slv / nmt / sav / mbt / nbt only; the bike's
  Prologue pack (s10010_s06) carries no sound; the `p11_*` Prologue banks in the name dictionary are in no archive
  (the five `e2f*.dat` are ASF/WMV videos, header 30 26 b2 75 8e 66 cf 11). Human chose: synthesized.
- `src/plugin/mgsvcs_bike_engine.h` (plain C++, shared by the plugin and the preview): Bonneville-style 360-degree
  parallel twin (one firing per revolution, A/B imbalance = throb), pulse -> pipe comb -> throttle-opened muffler +
  chest band, intake noise, tappets, chain whine, overrun pops; BikeDrivetrain = 5 gears (overall 12.2 / 8.4 / 6.4 /
  5.4 / 4.9, wheel 0.33 m), clutch slip launch, throttle cut on upshifts, blip on downshifts, free revving stopped.
- Preview: `tests\emu\run_bike_engine_emu.bat` -> `game_dumps/bike_build/engine_preview.wav` / `.png` (scripted ride).
  1st render fix: gear hunting while braking (no closed-throttle upshift below 92 % redline).
- In game (built + deployed 2026-10-16, UNTESTED): `src/plugin/mgsvcs_bike_audio.h` (included at the end of
  mgsvcs_bike.h): game thread once per frame -> BikeDrivetrain (forward speed, W / RT, S / LT) -> revs; audio thread
  on its own XAudio2 voice (XAudio2_9.dll + ole32 CoInitializeEx loaded at run time; offline check: without COM init
  CreateMasteringVoice = CO_E_NOTINITIALIZED), 3 x 10 ms buffers, fades out when the game stops updating (pause /
  loading / no bike). On while Snake is seated (+2 s), volume = engine_volume x min(1, 6 m / camera distance).
  Menu: "Engine sound", "Engine volume" (saved). Pack X2 (`tools/bike_build_extra.py`): the bike's SoundPackage
  points at `mgsvcs_bike_silent.sdf` (loadBanks empty) instead of vehicle_plv_media.sdf. Open: whether the 4WD engine
  is really gone (Africa loads the plv bank for its own 4WDs); no panning yet.
- 1st in-game sound test (Africa, X2): the 4WD engine still plays (Africa's own 4WDs load vehicle_100_plv_media) with
  our twin on top, "buggy, not continuous". Fixes: no camera-distance fall-off (the frame's first bike draw can be a
  shadow pass with the sun's far "camera" = volume ~0 on some frames, HYPOTHESIS); revs from the physics body's
  forward speed; log "bike engine sound:" every 2 s (rpm, gear, speed source, underruns, updates/s).
- X3 packs: Africa's bike gets proxyVehicleTypeIndex 2 (test: is the 4WD engine chosen by the proxy type? Africa never
  loads the Soviet 4WD bank). Afghanistan unchanged (type 1 / proxy 1; Afghanistan never loads the plv bank).

## HUD icon (2026-10-16)
- car_icon.rdc (`tools/rdc_ui_draws.py`, `tools/rdc_draw_verts.py`): the HUD is drawn into the 1920 x 1080 target 2285
  from ~EID 17718. The "get in" prompt = two 6-index quads (EIDs 17810 / 17821, same corners, different strength)
  sampling texture 7175 at PS t0: a 128 x 128 BC3 (6 mips) atlas of four vehicle icons (horse | truck / APC | 4WD),
  UV 0.5-1.0 x 0.5-1.0 = the 4WD cell, screen x 1036-1150 y 731-845. Key boxes ("E") come from a 512 x 512 key atlas.
  No motorcycle icon exists in the game (no rideable motorcycle).
- `tools/bike_icon.py`: our icon = the Triumph's side silhouette (wheel meshes 4 / 5 replaced by rings + hub, mirrors
  left out, gaps closed, a 1.08 R clearance round the wheels) in the game's style (white, anti-aliased, soft shadow,
  64 px wide, rows 14-51, facing left); `--emit-header` -> `src/plugin/mgsvcs_bike_icon_data.h` (+ the atlas's coarse
  alpha signature). Preview `game_dumps/bike_build/bike_icon_atlas_mock.png`.
- Plugin `mgsvcs_bike_icon.h` (+ pure `mgsvcs_bike_icon_match.h`): at creation, 128 x 128 BC3 textures with initial
  data are decoded and matched (offline `tests\emu\run_bike_icon_emu.bat`: real atlas worst cell 1, others > 250);
  our RGBA8 copy has the motorcycle over the 4WD cell. Draws of 6 indices / vertices with that atlas at t0 get our copy
  while the bike was drawn within 9 m of the camera in the last 0.25 s. Built + deployed, UNTESTED in game.
- 1st in-game icon test (human: "still shows the 4WD"): no "atlas found" line = nothing recognised at creation (the HUD
  textures are probably created before the device hook, or without initial data). Added draw-time recognition: a
  6-index draw near the bike with an unchecked 128 x 128 BC3 at t0 queues it; at the final blit (immediate context)
  one queued texture per frame is copied to staging, read and checked; every check is logged ("bike icon: checked").
- 2nd icon test: still no check logged. The icon draws are plain DrawIndexed(6) (car_icon.rdc EID 17810), so the queue
  should fill; the read-back was guarded by "immediate context" at the final blit, which is most likely a deferred
  context (nothing ran). Now the read-back runs after ExecuteCommandList on the immediate context (like the hair /
  snapshot read-backs), plus a 5 s diagnostic line at the bike: 6-index draws looked at / queued / checked.
- 3rd / 4th icon tests: the read-back works (dumps mgsvcs_bike_icon_1/2.bc3 decode to two soft glow textures,
  correctly rejected), but near the bike no 6-index draw ever had the vehicle atlas (nor the action-icon atlas 7167) at
  t0, while the key atlas (512 x 512) did. Now the search runs on every 6-index draw anywhere (any 4WD's prompt, up to
  256 textures), the swap still only at the bike. Need: a screenshot of the bike's prompt (which icon, where).
- MGSV Modding Wiki (human pointed to it, 2026-10-16), relevant pages: V_Framework_UI (game UI = window -> .uilb layout
  -> .uif model -> mesh nodes with "Base_Texture" / "Mask_Texture" slots; SetUvShift(mesh, cell, gridSize) "shows one
  cell of an icon sheet" = what the 4WD prompt does with the 2 x 2 vehicle atlas; SetTextureName / GetIconFtexPath
  could swap it at UI level), UILB / UIGB (layout / graph formats, mostly unknown), FTEX(S) + FtexTool (texture
  format), Wwise / Creating_a_Custom_Sound_Bank / How_to_add_custom_sounds (a real game sound bank for the engine
  later). V_FrameWork (an Infinite Heaven add-on) is NOT installed here (only IHHook), so its Lua UI calls are not
  available without installing it.
- 5th icon test (2026-10-17): 5 candidates checked anywhere on the HUD, all effect textures (glows, smoke, coloured
  lights; dumps decoded), so the 128 x 128 vehicle sheet is never drawn in the live game. Lead: the user plays at
  2560 x 1440, the capture was 1920 x 1080; near the bike the HUD also uses 256 x 256 BC3 textures. Last attempt:
  256 x 256 BC3 sheets accepted (decoded, box-downsampled to 128, same signature; our 128 copy keeps the UVs), dumps
  up to 24. Per the focus order (memory project-focus-order) the icon parks after this test whatever the result.

## Icon works; freeze at ~100 km/h (2026-10-17)
- Icon: the 256 x 256 variant matched (2560 x 1440 loads the larger vehicle sheet; the capture was 1920 x 1080) - human:
  "it now shows the correct icon".
- Freeze (human: at a certain speed "the bike and player stop completely, like frozen"): log 99-101 km/h at full
  throttle (gear 4 synth), then the speed fell smoothly 28 -> 8.6 m/s over ~17 s exactly as the plugin's own brake +
  engine braking would, while legs / HUD kept drawing = the game stopped simulating the body (HYPOTHESIS: beyond the
  speed the game's vehicle / streaming is built for; the extra pull reached 101 km/h, the 4WD's own engine does not).
  Fixes: accel_vmax 35 -> 25 m/s (the extra pull fades out by 90 km/h); frozen detector (every 0.5 s the body position
  must follow its velocity; else one "bike FROZEN" log line and no plugin writes until it moves again).
- 2nd speed test: no freeze (cap + detector), but "skeleton issues when reaching high speeds". Log: up to 152 km/h
  (the extra pull ends at 90: slope / the game's own engine), then 152 -> 14 km/h in a second and the leg counter
  stops = a crash, Snake off the seat. Screenshots of that session were a hair test, none of the bike. Lead: the
  rider / bike pairing for the legs; at 150 km/h one frame = 0.7 m, and the half-frame time window can still mix two
  frames. Guard: seated, the bike sits still in the rider's frame, so above 5 m/s a pairing that jumps > 12 cm is
  refused (the last one kept; 30 in a row accepted). The handling log line now gives refusals + the largest kept change.
- Engine start (human: "plays too soon, it should start as Snake inserts the key"): BikeEngineStarter in
  mgsvcs_bike_engine.h (off -> starter cranking ~0.55 s at ~250 rpm with a geared whine, combustion held back -> catch
  and flare to ~1900 rpm in 0.3 s -> the drivetrain settles to idle). Plugin: on ~1.1 s after Snake is seated (the
  get-in animation; kBikeKeyDelay) or at once on the throttle; off 2 s after he gets off. Preview re-rendered (key at
  0.1 s). Built + deployed, untested.
- Human: "the previous sound was better", then "a specific digital noise at the beginning": the steady sound is unchanged
  (same RMS per section), the noise was the starter whine (pure sines at ~275 / 550 Hz in 0.12-0.62 s). The crank is now
  OFF by default ([bike] engine_crank = 0, kept as an option): the engine comes in at idle when the key delay (1.1 s
  after seated, or the throttle) is over. Preview re-rendered without the crank; deployed.

## The Triumph's cutscene audio (2026-10-17, human asked; decoder download approved)
- The bike model is loaded by the last Prologue cutscene packs: s10010_d10 (p21_020010) and s10010_d11 (p21_020030,
  p21_020040; also M46 s10280_d11 replays p21_020040 with a bike headlight effect fx_tpp_lgthedbik01). The demo fox2
  points its audio at /Assets/tpp/sound/external/demo/<demo>.mas, which no archive holds (path hashes checked);
  the only cutscene bank shipped is /Assets/tpp/sound/asset/p21_020030.sbp (SBPL container: bnk + stp; the stp holds
  one Wwise Vorbis .wem, stereo 48 kHz, 2:21). cutscene_common.sbp holds two more (6 ch 5 s, 8 ch 1:33).
- Decoder: vgmstream-cli (official GitHub release vgmstream-win64.zip, 4.5 MB) in game_dumps/tools/vgmstream.
  Decoded: game_dumps/bike_cutscene/wem/*.wav; p21_020030: silent 0-44 s (dialogue lives in vox banks), a dense mix
  44-131 s. An engine cannot be told from fire / horses / music by spectrogram: human listens to
  game_dumps/bike_cutscene/p21_020030_cutscene_audio_43-132s.wav.
- Human: the Triumph is in "The Truth" ending (M46), not the Prologue. Cutscene p61_000030 (s10280_d11): parts include
  bik0, ish0 (Ishmael), oce1, amb0 (ambulance). Its audio is INTERLEAVED in the demo stream
  /Assets/tpp/demo/demo_stream/p61_000030.fsm (chunks SYS / DEMO (animation) / SND / END; 96 SND chunks of ~131 KB, first
  with a 32-byte header, the rest 16): joined = one Wwise Vorbis .wem, 8 ch 48 kHz, 3:17.4 (vgmstream decodes it).
  The 8 channels are a 7.1 mix (FL FR C LFE BL BR SL SR): centre = dialogue only, LFE empty, the rest music + effects.
  Stereo without the dialogue: game_dumps/bike_cutscene/truth_ending_no_dialogue.wav; the human finds the engine.
  (The other .fsm demo streams likely carry their audio the same way: p21_020010 / 020030 / 020040 / p61_000040.)
- Music removal (human asked): the ending's music is not one of the 51 tp_bgm tapes (coarse fingerprint 0.62 vs ~0.5
  for the rest, but only edge overlaps: tapes too short for the alignment = chance). Front-minus-surround (per-bin
  adaptive gain, soft mask) removes only part of it (some music is front-only after ~118 s): truth_ending_front_only.wav.
  Candidate engine moments before the music: ~33-40 s (broadband swell into a low burst at 39-40 s), ~68-70 s, ~88 s;
  clips truth_candidate_A/B/C_*.wav for the human to judge.
- FOUND (human pointed to a YouTube "Bike Scene" clip, 2:02 of 2:22 = ~173-180 s here): the Triumph's engine sits in
  the CENTRE channel (ch 2) of p61_000030's 7.1 mix, 178.5-191.5 s, with no music there (music is in fronts /
  surrounds only). ~176 s a click (the key), 178.5 s start, idle with harmonic spacing 18-20 Hz = 1100-1200 rpm for a
  360-degree twin (our synth idles at 1050), ~183.5 s a rev dip, ~189 s rev to ~2800 rpm, then away. Music-free clip:
  game_dumps/bike_cutscene/truth_bike_engine_centre_174-193s.wav (game audio: local only, never committed).
- Hybrid engine preview (human asked): `tools/bike_engine_hybrid.py` - TD-PSOLA grains from the Truth centre channel:
  idle bank 81 grains (179.5-182.6 + 184.1-185.6 s, ~1100 rpm, 92-117 ms), rev bank 33 (189.1-189.9 s, 2900-3400 rpm,
  38-55 ms), each grain = 2 periods around a pitch-synchronous mark; one grain per firing of the same scripted ride as
  the synth preview (its CSV), idle bank < 1600 rpm, rev > 2800, crossfade between; a grain longer than 2 output periods
  keeps its centre (pitch up, tone kept). Checks: idle pitch 17.6 Hz for 17.5 expected; time-domain firing period = T
  or 2T (twin pattern) everywhere but the bank crossfade (~2000 rpm). Output game_dumps/bike_build/
  engine_hybrid_preview.wav + engine_hybrid_grains.npz (local, game-derived, never committed). Waiting for the human's ear.
- Human on the pure-grain hybrid: "the low grunt is great, but when it revs it is awful". Blend: real grains below
  1800 rpm, the approved synth above 3000 rpm, equal-power crossfade, real grains x4.3 to meet the synth's level in the
  band; levels along the ride rise smoothly (idle -24.6 dB ... 5600 rpm -10.2 dB). engine_hybrid_preview.wav = the blend,
  engine_grains_only.wav = grains alone.
- Human on the synth blend: "doesn't match, let's use more of the original sound". Real-only rework: grains in their
  RECORDED order (keeps the twin's A-B rhythm; random skipping broke it), stroke marks aligned to the mean stroke by
  cross-correlation (envelope peaks wandered a few ms), idle -> rev bank crossfade 2000-3200 rpm. High revs were a
  "fast idle" buzz (only ~20 ms of each 100 ms idle stroke kept), so two variants: A respacing only, B grains also
  sped up by (rpm / source rpm)^0.5 (resonances rise; spectral centroid at 5600 rpm 688 Hz vs 473). Files
  engine_hybrid_preview_A_fixed_tone.wav / _B_tone_rises.wav. (The 2.2 s "0.10 periodicity" was a standing rev sweep,
  not a defect.)
- Human on the grain variants A / B: "it should sound more like the original". New: `tools/bike_engine_loops.py`,
  the racing-game method - the recording itself as two loops played faster / slower: idle loop 179.6-182.5 s cut at
  stroke marks (2.84 s, 52 strokes, 40 ms seam crossfade), rev loop 189.1-189.9 s varispeeded to a steady 3100 rpm
  (0.66 s, 34 strokes); equal-power crossfade 1400-2000 sound-rpm. The ride's revs are squeezed for the SOUND only
  (sound rpm = 1100 + (rpm - 1050) x 0.55: 5900 -> 3750) because the recording tops out ~3400 and 1.9-2.4x playback
  went chipmunk; now rev loop <= 1.21x. engine_loops_preview.wav + engine_loops.npz (local, game-derived).
- Loop version: human "awful". Human chose: keep the synth, tune its TONE to the Triumph. `tools/bike_engine_match.py`:
  1/6-octave long-term spectra, real (idle + rev) vs the synth without EQ (engine_preview_noeq.wav), each
  level-normalised; target = mean difference, clamped +-12 dB; 11-band peaking EQ (63 Hz - 6.3 kHz, Q 1.4) by least
  squares (fit error 0.7 dB rms) -> src/plugin/mgsvcs_bike_engine_eq.h. The real bike has far more 1-5 kHz (clatter,
  rasp: +5..+8 dB) and less 250-630 Hz (the synth was boxy: -4..-9 dB). In the synth (BikeEngineParams eqOn / eqMakeup
  1.53 for equal loudness). Tonal distance to the real recording: idle 10.9 -> 5.0 dB, rev 9.2 -> 5.0 dB. Preview only
  (not deployed until the human approves).
- EQ'd synth: human "too synth instead of the raw Triumph sound". More game material? tools/fsm_audio.py pulled the
  audio of p21_020010 / p21_020030_000 / p21_020040 / p21_020040_001 / p61_000040 (7.1 each; p21_020030 has none):
  no clear bike above ~1900 rpm anywhere (hits at the detector's 835 rpm floor = voices / ambience). The game holds
  only the Truth ending's ~13 s.
- Human chose a real recording: freesound pack 41640 "triumph bonneville speedmaster motorcycle" (fluctuating_frequency,
  CC0): HQ preview MP3s downloaded with the human's OK (622418, 2:49 mono, 3.8 MB; 622419, 0:33 stereo, 0.76 MB) to
  game_dumps/real_triumph/, decoded with vgmstream. 0:33: 0-10 s riding / pass (spacing 38-47 Hz), 14-19.5 + 22-31.5 s
  a clean loud steady idle; 2:49: accelerating 0-18 s, pass-bys at ~33 / 52 / 80 / 97 / 122 s (Doppler V), idle from
  ~145 s. No standing rev sweep. Sent to the human to judge the raw sound before building.

### Passengers lean (2026-10-17)
- Human: D-Dog jumps on the bike and rides it, but stays upright while the bike leans; asked for one rule for every buddy
  and outfit. Cause: only objects on the driver's seat box (kind 2) got the lean.
- Built `[bike] lean_passengers` (default 0, menu "Passengers lean too", saved): kind 3 = any skinned object inside the
  bike's outline (|lat| < 0.8, along -2.0..0.9, up -0.6..1.8 m, any facing) while the bike moves > 1.5 m/s that stays
  within 0.3 m of where it was first seen for 0.2 s (bike_pax_track; passers-by / ground drift through and never age).
  Same tilt as the rider, moved into its model space via the bike's world advanced to now (no same-frame pairing).
  Leg IK and the rider latch stay kind 2 only. Log: "passenger N" in the bike line every 2 s while it is on.
- Limits: rigid (unskinned) objects are not leaned (bones only). Leg IK still uses the per-outfit mesh table (outfit-proof
  legs = skeleton-slot recon, after Lighting v1). Deployed, UNTESTED.
- Test 2 (2026-10-17, human: "a lot better - but on bigger turns or when going very fast, still happens a little; even
  Snake trembles a bit"): log 59k passenger palettes leaned, but "settling" rose while riding fast = D-Dog dropped out
  and re-qualified. Fixes (deployed, untested): (1) ONE lean per frame - uploads within half a frame after the bike's
  lean step get the pre-step value (leanPrev / leanPrev2), so pieces recorded on other threads after the bike's draw
  match the rest (hard turn ~2 deg per frame apart before); (2) passenger bike world = this frame's latch or the last
  one + one whole frame (not CPU time: ~15 cm off at 100 km/h); (3) accepted passengers stay accepted (match 0.5 m,
  0.3 s gaps).
- Test 3 (2026-10-17, human: "better!"; reversing twitches Snake + D-Dog; stopped, the left foot floats). Settling stayed
  flat while riding (passengers kept). Screenshots: reversing = Snake doubled, bike sharp. Causes + fixes (deployed,
  untested): (1) the game INI had rev_pose = 1; with rev_plugin the game shows its STOPPED pose while the plugin paddles,
  and the kept riding parts mixed with it -> the riding pose now only applies while the GAME reverses (!g_bikeSuppressRev);
  (2) D-Dog dropped out below 1.5 m/s while the bike kept its stop / steering lean -> accepted passengers stay accepted
  slow / stopped / reversing (only NEW ones need speed); (3) the planted foot: fixed spot 40 cm out could be past
  thigh + shin (0.87 m) -> bike_foot_ground pulls the ground spot in towards this palette's hip until 0.97 x leg length
  reaches it (any outfit); "planted foot out of reach N" in the handling log / menu if even straight down is too far.
  Uneven ground (the spot is the bike's ground plane, not the terrain) is not handled.
- Test 4 (2026-10-18, human: "done"): "planted foot out of reach" on every frame - the 4WD drive pose sits the hips
  ~1 m up (gani: hips 0.938 over the root, root ~0.11 over the bike) vs a 0.84 m reach; the fallback (straight under
  the hip) hung the foot by the engine (night screenshot). Now: the foot never nearer the bike than 0.30 m; too high
  there -> tiptoe (ankle up to 8 cm, toes pointed down); flat-footed when it reaches, out towards the old spot as far
  as the leg goes. The handling log shows "left hip X m over the ground spot, leg reach Y m" to size anything more
  (hip slide / pelvis drop). Deployed, untested. Reverse: "riding pose reused 0" in that session (fix in place).

### Headlamp glow (2026-10-18)
- Human (night screenshot 20261018145047): the beam lights the road but the lamp glass is dark; in the cutscene it
  glows. The T9 lights-on glow quad (4WD group 10 on the lamp) does not show (never verified; cause unknown).
- 4WD parts (plv0_main0_def.parts): HeadLightL / HeadLightR = EffectDescription on CNP_light_l0 / r0 playing
  fx_tpp_lgthedamb01_m1MG (LightArea = the beam + a lens flare), visibleModelWithEffect 1; TailLamp = fx_tpp_lgttil00
  on l1 / r1; LightProbe = fx_tpp_mchlpbplv00 by file pointer (/Assets/... path hash = HashFileNameLegacy, checked).
  The bike build puts both headlight CNPs on the one lamp (two beams in one spot).
- The cutscene's bike headlight effect fx_tpp_lgthedbik01_m1MG (s10280_d11 fpkd, p61_000030): a lens flare only
  (fx_tpp_flrlnshedlgt01: flare/fx_flrlgt01_iy_alp_clp + water/fx_wtrrin01_iy_alp textures, resident), no light.
- X4 (tools/bike_build_extra.py; X2 variants, X3 kept as VARIANTS_X3): HeadLightR plays that file from our fpkd by
  file pointer; HeadLightL keeps the beam. Diff vs X2: the parts file + the vfx only (fpk identical). UNTESTED.
  If the lamp still looks dark from the side: flares fade off-axis -> next is a plugin emissive draw of the lens.
- X4 test (2026-10-18, human: "doesn't look good; the beam doesn't follow when curving"): the cutscene effect drew a
  lens-flare ghost (orange blob by the rear wheel, screenshot 20261018151034) - flare ghosts run along the screen axis,
  right only head-on as in the cutscene; the lamp glass stayed dark from the front. Log: left hip 0.78-0.96 m (mostly
  0.81) over the ground spot vs 0.84 m reach.
- 4WD lights-on pieces (plv fmdl): g10 / g11 headlight quads (4 verts, shader #b2ce620c96ed, one texture, param
  #e40a3a2518cf = 4000 = intensity), g7 / g13 rear (shader #a522b7a6de4e, red 1/0.1/0.1). In the bike model they are
  groups 2-4 (hidden); the game never shows them on the bike (it must address the 4WD's groups some other way).
- T10 / X5: the head glow group always visible (lamp lit day and night, like the real bike); CNP_light_l0 / r0 on
  SKL_122_SPRRF (the steering head, like the hands) at the same world spot, so the beam turns with the bars; flare off
  (HEAD_FLARE = False, code kept). Diff vs X2: model + connection points only. UNTESTED. The beam does not lean (the
  lean is drawn by the plugin; a leaning beam = plugin edit of the light in the lighting pass, later if wanted).

## iDroid delivery (2026-10-29, Ghidra bike_idroid_1..4 + game Lua)
- The vehicle you bring is the "relief vehicle" (TppMission SeizeReliefVehicle*, TppVehicle2 index 0), a buddy of
  EntryBuddyType.VEHICLE (TppLandingZone.OverwriteBuddyVehiclePosForALZ, Vehicle.SaveCarry / LoadCarry). Light vehicles
  are no Mother Base resource (always available); trucks / APCs / tanks are captured resources (MbmCommonSetting20).
- The exe keeps the 10 relief packs in one list (FUN_140b3a1e0, start-up): veh_rl_west_lv, east_lv, west_trc, east_trc,
  west_wav_machinegun, west_wav_cannon, east_wav, east_wav_rocket, west_tnk, east_tnk - each a 64-bit Fox path hash
  (FUN_1400858d0 -> FUN_14003db30(path)), list at *(u64**)(exe+0x2c36a00), count exe+0x2c369f8. The relief block loads
  list[type - 1] each time (FUN_140b39340 / FUN_140b3abf0, type byte +0x2b of the request): 1 = west 4WD, 2 = east 4WD.
- Built (src/plugin/mgsvcs_bike_idroid.h, [bike] idroid_bike, menu, deployed 2026-10-29, UNTESTED): verified against the
  game's own hashes of the two 4WD paths, then entries 0 / 1 = mgsvcs_bike_afgh (type 1) / mgsvcs_bike_mafr (type 2);
  off restores them. The free-roam extra pack is not added while it is on. Open: whether the relief bike conflicts with
  enemy 4WDs of the same type on the map.
