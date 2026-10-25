# Bike lights that follow the lean - how Fox attaches vehicle lights, and a native fix (recon, 2026-10-21)

Human (2026-10-18/21): the beam, the head glow and the tail glow stay where an upright 4WD would put them; in hard
turns they float beside the bike. Asked for a NATIVE fix (Fox's own mechanism), not lights re-positioned by the plugin.

## 1. How Fox attaches lights and effects to a vehicle (VERIFIED from the 4WD's data)

`veh_rl_west_lv` parts file `plv0_main0_def.parts` (tools/fox2_edit.py dump):

| part | kind | attached to | effect |
|---|---|---|---|
| Body | ModelDescription | - | plv0_main0_def.fmdl + .fcnp (connection points) |
| HeadLightL / HeadLightR | EffectDescription | CNP_light_l0 / r0 | fx_tpp_lgthedamb01_m1MG (LightArea = beam + flare) |
| BreakHeadLightL / R | EffectDescription | CNP_light_l0 / r0 | fx_tpp_brklgtgnt01 (broken lamp) |
| TailLamp | EffectDescription | CNP_light_l1 + r1 | fx_tpp_lgttil00_s0FG |
| ExhaustSmoke | EffectDescription | CNP_smo_def (+ offset) | fx_tpp_mchextsmk02 |
| DamageSmoke / BrokenSmoke | EffectDescription | CNP_dmg_middle / large | smoke |
| LightProbe, VehicleSandstorm, SparkActive | EffectDescription | bone SKL_000_ROOT (+ offset) | probe, sand, sparks |
| (vehicle) | VehicleDescription | plv.veh | PhxVehicleAxis x2: PhxWheelAssociationUnitParam.boneName = SKL_110/120/130/140 wheel bones |

- Every effect hangs on either a connection point (`.fcnp`: a named point with a parent BONE and a local offset) or a
  bone directly (`connectDestinationSkelNames`). `visibleModelWithEffect` / `effectConnect` are flags of that link
  (registered by FUN_1404f1e00 together with connectDestinationCnpNames, Ghidra `bike_lights_2`).
- The physics drives bones (`plv.veh`: wheel -> bone), the vehicle body drives the root. Fox builds ONE skeleton pose
  per vehicle per frame; the renderer skins the mesh from it and the effect system reads the connection points from it.
  The 4WD's lamps stay glued to its body because both come from that one pose.
- Riders / passengers: the 4WD's fcnp has CNP_ppos_a..d (passenger positions) and TppVehicle2AttachmentData has
  `ownerCnpName` / `bodyCnpName` (Ghidra) -> HYPOTHESIS: Snake and passengers are placed from vehicle connection
  points, i.e. from the same pose.

## 2. Why the bike's lights do not lean

The bike's lean is drawn by the plugin only: it rotates the bone palettes on their way to the GPU (VSBones Unmap,
mgsvcs_bike.h). Fox's own skeleton pose stays upright, so everything Fox places from it - beam, flare, tail glow,
smoke, the light's shadow - stays upright. The X5 change (headlight CNPs on SKL_122_SPRRF, the steering head) makes the
beam turn with the bars natively, but cannot add a lean: no Fox bone carries one.

No data-only lean exists: TppVehicle2BodyData / Parameter / ReliefData hold pack bookkeeping only (Ghidra
`bike_lights_3`); plv.veh is wheels, axles, engine; a car's physics body rolls OUTWARD in a turn (a bike leans in).

## 3. The native fix: put the lean into Fox's own pose

Rotate the bike's pose about its ground line (the same rotation the plugin draws) INSIDE the game, after Fox has built
the vehicle's pose for the frame and before effects, attachments and the renderer read it. Then, with no other change:
beam + flare + tail glow + smoke + the light's shadow + (if the hypothesis holds) Snake and D-Dog all lean, all from
Fox's own links; the plugin's draw-time lean for the bike (and probably the rider / passenger rule) retires.
The physics body is NOT touched (collision, wheels on the ground stay as they are).

Needed, in order:
- L1 probe (read-only, plugin): find where the bike's pose lives in memory - scan for the bike's world matrix and its
  root / steering-head bone transforms (the values the plugin already sees at upload; the physics-body scan in
  mgsvcs_bike.h is the template). Then, for a few frames, a hardware write watch on those addresses (debug registers,
  logged instruction addresses, no game change) to learn WHICH game code writes them and in what order relative to the
  effect / light transforms (same watch on the beam light's own position).
- L2 Ghidra: decompile those writers; pick the one call where a vehicle's pose is complete for the frame.
- L3 hook (small): after that call, for our bike only, rotate its root by the lean (computed as now). Plugin draw-time
  lean for the bike off (kept, archived); rider / passenger lean off if they follow.
- Risks: code hooks run on the game's own threads (a mistake = crash, never save corruption: offline, read-only probe
  first); the 4WDs of the world must not be touched (match our bike only).

## L1 probe (built + deployed 2026-10-21, untested)
`src/plugin/mgsvcs_bike_lights.h`, `[bike] light_probe = 1` (game INI only; repo default 0). A: stopped 1.5 s with Snake
seated -> scan private RW memory for the six points (origin, steering head, front hub, headlamp, tail lamp, Snake root;
3 cm, contiguous or 16-byte stride). B: after 5 m of riding, six checks 0.5 s apart in the bike's frame. C: hardware
write watches (Dr0-3, every game thread, 1 s) on the best headlamp / steering-head / origin / Snake copies; logs the
writing instruction + 5 callers as exe RVAs and the order against the plugin's own sight of the bike's bone upload.
Log lines start "mgsvcs_core: bike light probe".

## L1 result (2026-10-21 21:58, mgsvcs_core.log "bike light probe")
- A (7.5 GB scanned, 27 s): world copies only of the bike's origin (12) and Snake's root (184); NONE of the steering
  head, front hub, headlamp or tail lamp -> Fox keeps no world position per bone / connection point / light: bones live
  in model space (as the GPU gets them: VSBones model-space palette + one cVSObject world per object).
- B: one live origin copy (0x4634F914, a row-major 3x4 world matrix, rotation rows then translation); live Snake-root
  copies are vec4 (x, y, z, 1.0) every 0x180 bytes (0x45AE8840...) plus the plugin's own copy.
- C (1 s, 147 threads, 700 events): the only writer caught was the plugin (its own Snake copy, under the game's Unmap);
  the live origin matrix had NO write in that second (bike standing still: Fox likely skips unchanged transforms).
- Conclusion so far: the native lean point is the bike model's WORLD matrix (the one absolute transform the CNPs, the
  effects and maybe the rider are placed from), not a bone array. L1b: watch it while the bike moves (2 s, > 3 m/s);
  find the model-space pose by its rare values (mirror bones (0.203, 1.104, 0.341) / (-0.206, 1.104, 0.373), the rear
  wheel (0.6, 0.32, -0.716)). Built 2026-10-21, deploy waits for the game to close.

## L1b result + L2 (2026-10-21 22:10; Ghidra bike_lights_5..8)
- Model-space pose found: translations as vec4 (x, y, z, w) every 16 bytes in bone order (front wheel R, rear wheel R,
  bone 18, mirror R (0.203, 1.104, 0.341), mirror L, rear wheel L ...). Written every frame on a game thread, ~5-7 ms
  before the render sees the bike's bones, by exe+1a84970 (FUN_141a84630: pose from the sampled animation) then
  exe+1d62e91 (FUN_141d62d30: a pose modifier, rot' = rec (x) rot, t' = rec t + rec.t - Fox composes parent (x) child).
- The vehicle update FUN_140bc5db0 (per body instance, per model): FUN_141a6b2c0 (pose) -> vtable+0x190 -> FUN_141ab6cf0
  (model WORLD matrix from the pose buffer's root: P = *(animator+0x10), position P[0..2] / P[4..6], quaternion
  P[8..11] / P[12..15] by flag bit 5 of P+0x40) -> FUN_141a6c9d0 (modifier groups 1-3); then heading / pitch / roll
  read back from the result.
- NATIVE LEAN (src/plugin/mgsvcs_bike_native.h, built + deployed 2026-10-21, UNTESTED): the call at exe+bc5f6f
  (FUN_141ab6cf0, vehicles only) goes through a stub; for our bike (mirror bones at their spots) the root rotation is
  turned root (x) Rz(-lean), the world is built, the root is restored. Draw-time palette lean skipped for the bike (and
  rider / passengers with native_rider); the handling gets the world un-rolled; the planted foot's ground frame too.
  [bike] native_lean / native_rider (menu, saved).

## Native test 1 (2026-10-22) + mode 2
- First install failed: "no memory near the game for the jump" (fixed 64 KB steps below the exe all reserved) -> the
  stub now goes in the nearest FREE region (VirtualQuery walk, +-1.9 GB).
- Mode 1 (model world root) then INSTALLED and applied 874 times (lean up to +-51 deg) but nothing leaned on screen:
  FUN_141ab6cf0 -> FUN_1401ce7f0 only stores the matrix in the model's own fields (+0x40 / +0xa0 / *(+0x190)); the drawn
  world comes from elsewhere. Only ~18 bike poses / s were seen at that call (vs 60 pose writes / s in L1b) - unexplained.
- Mode 2 (default, deployed 2026-10-22, untested): after FUN_141a6c9d0 (exe+bc5f7a, the last modifier groups), every
  bone of the bike's pose (rotations P+*(P+0x58), positions P+*(P+0x5c), count *(u16*)(P+0x48)) turned by Rz(-lean);
  undo of the last lean when the pose was not rebuilt; native_pose_all = 0 = root bone only. Rider / passengers stay
  leaned by the plugin. Log line "bike native lean: mode 2, hook calls, bike poses seen, leaned".
- Mode 2 test (2026-10-22): hook calls ~112 / s (all vehicles' models), the bike's pose seen ~28 / s (not every frame),
  leaned 3829 times up to +-52 deg - and NOTHING leaned on screen (human: "only Snake leans" = the plugin's rider lean).
  So the pose arrays after the modifier groups are not what the renderer draws from either: the GPU palette comes from a
  later copy / conversion (pose -> skin matrices) not yet found, and the bike's pose is updated about every other frame.
  native_lean set back to 0 in the game INI (the plugin's draw-time lean is back).

## Plugin route: how Fox draws vehicle lights (2026-10-22, captures 4wd_night / 4wd_night_back, tools/rdc_vehicle_lights.py)
- Lit glass (head + tail) = "lights on" meshes in the G-buffer, RIGID VS 5f6c711f0bf8817e / PS 442bef675bfc9989 (4WD
  EIDs 1497 / 1505 head, 1914 tail), placed by cVSObject world only; the halo = bloom. No glow sprites at all. That is
  why the bike's glows floated: the plugin leaned bones only.
- Beam = spot light VS dccec69b497644e2 / PS 7014cf235ab58128 (48-index volume, stencil draw + light draw per lamp;
  4WD EIDs 10356/10360, 10371/10375); tail = point light VS 69390e708db5e350 / PS 248ad7509db8e272 (17685/17689 ...).
  Both read the 176-byte material buffer b3: row 3 = position in VIEW space (lighting-pass b2 rows 8-10 = view -> world;
  checked: (-1.335, -0.758, 5.142) -> (631.67, 278.21, 2302.14) = right headlight), row 4 colour, row 5 spot direction
  (view), rows 6-7 range / cone; fixed rows 1 = 0.25 x4, 8 = (0, 1, 0, 0). Forward pass: a world-space light list in its
  own 176-byte b3 (rows 2 / 4 / 6 positions, 1/r^2 = 0.0039 -> 16 m).
- cVSObject (208 B): rows 0-3 view x world, rows 4-7 world, row 9 eye, row 10 a direction; no previous-frame matrix.
- Built (src/plugin/mgsvcs_bike_lightsfollow.h, [bike] lights_follow, deployed 2026-10-22, UNTESTED): bike object
  uploads get world x Rz(-lean) (rows 0-2 and 4-6) instead of the bone lean; V latched from the bike's main-pass upload
  ((view x world) x world^-1, accepted when the eye maps to 0); light buffers with the signature and a position inside
  the bike's outline get V W L W^-1 V^-1 on position and direction.
- 2026-10-25: ARCHIVED. Human: the world-matrix lean made turning / leaning feel worse; the beam still did not follow
  (no diagnostic ride recorded with the logging build). Game INI lights_follow = 0 (bone lean back); code kept, menu row
  marked archived. Lights stay as before (beam / glows upright on the bike).
