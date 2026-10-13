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

## Open questions (need in-game tests)

1. Steering: does the game yaw WHEELLF/RF themselves (then a bike wheel on WHEELLF swings by track/2 * sin(steer))
   or a separate frame? Can SKL_001_HANDLE drive the fork about the bike's steering axis? fmdl bones carry positions only.
2. Can a second body with the same vehicleTypeIndex coexist with the stock 4WD, or do we go through `fovaFiles`?
3. Spawning from a menu: Infinite Heaven (not installed yet — only IHHook) Lua: how it respawns/places TppVehicle2.
4. Rider pose: 4WD seated pose + moved CNP hand/foot targets — how bad does it look?
