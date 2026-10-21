"""Motorcycle side project - test packs: the Prologue Triumph driving on the west light vehicle (4WD) body.

The test packs deliberately REPLACE the west 4WD (same file paths as the stock pack), to learn how the game moves
the bike. Adding it as an extra vehicle comes later (see analysis/motorcycle_recon.md).
  T1 (2026-10-13, human: drives, wheels spin): hands not on the bars, feet not on the pegs, smoke from one pipe,
     something turns the wrong way when steering, a flat see-through plank = the 4WD windshield model.
  T2: windshield model emptied, hand targets on the grips, smoke from both pipes (exhaust effect gets a second
     attachment point, like the tail lamp has).

Inputs (local, gitignored): game_dumps/vehicles (stock veh_rl_west_lv unpacked), game_dumps/bike (s10010_s06 unpacked).
Output: game_dumps/bike_build/<TAG>/Assets/tpp/pack/vehicle/veh_rl_west_lv.fpk/.fpkd (+ previews), <TAG>_mod/ for MakeBite.

Usage: python tools/bike_build_test.py
"""
from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys

import numpy as np

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fcnp_tool import Fcnp  # noqa: E402
from fmdl_tool import Fmdl, apply_edits, render  # noqa: E402
from fox2_edit import Fox2  # noqa: E402

TAG = "T10"   # T10 (2026-10-18): headlamp glow always on + beam on the steering head
GZS = os.path.join(ROOT, "game_dumps", "tools", "GzsTool", "GzsTool.exe")
STOCK = os.path.join(ROOT, "game_dumps", "vehicles", "Assets", "tpp", "pack", "vehicle")
BIKE = os.path.join(ROOT, "game_dumps", "bike", "s10010_s06_fpk", "Assets", "tpp", "mecha", "bik", "Scenes")
WORK = os.path.join(ROOT, "game_dumps", "bike_work")
OUT = os.path.join(ROOT, "game_dumps", "bike_build", TAG)
PACK = os.path.join(OUT, "Assets", "tpp", "pack", "vehicle")
PLV_SCENES = "Assets/tpp/mecha/plv/Scenes"
PLV_PARTS = "Assets/tpp/parts/mecha/plv"

# ---- 1. skeleton: bike bones take the 4WD bone names --------------------------------------------------------
# What the game does to each 4WD bone (measured from what each carries, recon note): WHEELxx spin + steer (front) +
# suspension; SPRxF = front hubs, steer + suspension, no spin; SPRxB = rear hubs, suspension; SUSxx = suspension arms
# (swing); HANDLE = steering wheel (turns ~3x the wheels about a tilted column).
# T2 (in game: the front deformed when steering; bike_sim.py reproduces it): bars on HANDLE, lower fork on SUSLF, wheel
# on a wheel bone 0.3 m to the side -> three different motions.
# T3: like a real bike, the WHOLE front end (bars, grips, levers, mirrors, headlight, fork, mudguard) is one rigid part
# on the front hub SKL_112_SPRLF, whose pivot is the bike's front axle; both front physics wheels sit on that axle
# (x = 0), so the wheel turns in place inside the fork. Rear: swingarm + shock lower on the rear hub SKL_132_SPRLB
# (moves with the rear suspension); rear physics wheels stay at x = +-0.30 for balance.
# Every other 4WD name goes on a part-less bone (no geometry), so nothing else moves.
# T4: a single hub turns about a VERTICAL line, so the T3 front end (pivot at the axle) swung its top away from the
# frame (sim). Now both front hubs steer it: SKL_112_SPRLF pivots at the axle, SKL_122_SPRRF at the steering head,
# and each front-end vertex is split between them by its height along the steering axis. Every slice then turns
# about the point where the real (raked) steering axis crosses it: attached at the head and at the axle.
FRONT_AXLE, REAR_AXLE = (0.0, 0.330, 0.785), (0.0, 0.320, -0.716)
STEER_HEAD = (0.0, 0.943, 0.390)   # bike bone 8 (SKL_008_FCENTER) = top of the steering axis
# T5: the wheel itself can only turn about the axle (its own bone), so in T4 the blended lower fork leaned against the
# tyre (human: "the tire is inclining, it should match the fork"). Now everything below the top of the tyre (wheel,
# mudguard, lower fork) turns rigidly with the wheel; only the fork between the tyre top and the steering head blends.
BLEND_FROM_Y = 0.68                # tyre top is y 0.66
# T8: rear physics wheels at +-0.60 (was 0.30). The physics simulator (tools/bike_physics.py), calibrated on the human's
# rides (stock 4WD leans out a little, T6 leaned out of both turns, T7 lurched and fell to one side), picked this from
# 54 layouts: with the front pair on the centre line the bike stood on a narrow tripod. A rear wheel spins about a
# sideways axis, so its bone can sit anywhere along that axis without any visible change.
TRACK_F, TRACK_R = 0.0, 0.60
BONES = {
    "15": {"name": "SKL_110_WHEELLF", "world": [TRACK_F, 0.330, 0.785]},    # front wheel
    "16": {"name": "SKL_120_WHEELRF", "world": [-TRACK_F, 0.330, 0.785]},   # (no geometry) 2nd front physics wheel
    "21": {"name": "SKL_130_WHEELLB", "world": [TRACK_R, 0.320, -0.716]},   # rear wheel
    "17": {"name": "SKL_140_WHEELRB", "world": [-TRACK_R, 0.320, -0.716]},  # (no geometry) 2nd rear physics wheel
    "8": {"name": "SKL_112_SPRLF", "world": list(FRONT_AXLE)},              # front end, bottom (was SKL_008_FCENTER)
    "12": {"name": "SKL_122_SPRRF", "world": list(STEER_HEAD)},             # front end, top
    "1": {"name": "SKL_132_SPRLB", "world": list(REAR_AXLE)},               # swingarm (was SKL_001_REAR)
    "13": {"name": "SKL_142_SPRRB", "world": list(REAR_AXLE)},              # (no geometry)
    "9": {"name": "SKL_001_HANDLE", "world": [0.0, 1.094, 0.351]},          # (no geometry after the rebind)
    "10": {"hash": "b23c787cc254"},                                          # 4WD bone 3, name never cracked
    "4": {"name": "SKL_004_GUNBASE", "world": list(STEER_HEAD)},           # (no geometry) see HAND_PARENT
    "11": {"name": "SKL_005_GUN", "parent": 4},
    "22": {"name": "SKL_002_WINDOW"},
    "19": {"name": "SKL_006_MIRROR"},
    "14": {"name": "SKL_115_SUSLF"},
    "2": {"name": "SKL_125_SUSRF"},
    "3": {"name": "SKL_135_SUSLB"},
    "5": {"name": "SKL_145_SUSRB"},
}
for _k, _e in BONES.items():
    _e.setdefault("parent", 0)
for _k in ("20", "23", "24", "6", "7", "18"):
    BONES.setdefault(_k, {"parent": 0})   # flat skeleton like the 4WD's: every bone a child of ROOT
# vertices move from bone A to bone B (front end onto the front hub, rear shock lower onto the swingarm, small parts
# that now carry a 4WD name onto the body)
REBIND = {"9": 8, "10": 8, "11": 8, "14": 8, "19": 8, "20": 8, "24": 1, "2": 0, "3": 0, "5": 0}
# bone groups are fixed-size lists (in-place edit): group 0 trades bone 9 (no geometry after the rebind) for 12 so
# the front end can use both hubs; mesh 11 (mirrors, group 1 = [19]) sits above the steering head -> top hub.
GROUPS = {"0": [0, 1, 2, 3, 5, 6, 7, 8, 12, 10, 11, 14, 15, 18, 19, 20, 21, 23, 24], "1": [12]}

# ---- 2. connection points (world positions, model space: +Z forward, +X = left) -------------------------------
SEAT, PILLION = (0.0, 0.807, -0.385), (0.0, 0.859, -0.710)  # the bike's own cutscene seat points
CNP_WORLD = {
    "CNP_ppos_b": SEAT,                        # driver seat (4WD driver sits at ppos_b)
    "CNP_ppos_a": PILLION,                     # front passenger -> pillion
    "CNP_ppos_c": (0.0, 0.88, -0.80),          # rear (side-facing) seats -> behind pillion
    "CNP_ppos_d": (0.0, 0.88, -0.80),
    "CNP_LFOOT": (0.275, 0.326, -0.202),       # bike CNP_FOOTSTEP_L/R
    "CNP_RFOOT": (-0.275, 0.326, -0.202),
    "CNP_light_l0": (0.0, 0.930, 0.670),       # both headlights -> the one headlight
    "CNP_light_r0": (0.0, 0.930, 0.670),
    "CNP_light_l1": (0.0, 0.754, -1.063),      # both tail lights -> the one tail light
    "CNP_light_r1": (0.0, 0.754, -1.063),
    "CNP_smo_def": (0.27, 0.30, -1.06),        # exhaust tip (left pipe)
    "CNP_dmg_middle": (0.0, 0.62, 0.05),       # engine
    "CNP_dmg_large": (0.0, 0.95, 0.20),        # tank
    "CNP_HUB_FL": (0.10, 0.330, 0.785), "CNP_HUB_FR": (-0.10, 0.330, 0.785),
    "CNP_HUB_RL": (0.10, 0.320, -0.716), "CNP_HUB_RR": (-0.10, 0.320, -0.716),
    # fulton balloon attach points pulled in to the bike outline
    "CNP_FLTN_A": (0.15, 0.55, 0.95), "CNP_FLTN_B": (-0.15, 0.55, 0.95),
    "CNP_FLTN_C": (0.25, 0.65, 0.30), "CNP_FLTN_D": (0.25, 0.65, -0.30),
    "CNP_FLTN_E": (-0.25, 0.65, 0.30), "CNP_FLTN_F": (-0.25, 0.65, -0.30),
    "CNP_FLTN_G": (0.15, 0.60, -1.05), "CNP_FLTN_H": (-0.15, 0.60, -1.05),
}
# hands: the 4WD's targets sit ON its steering-wheel rim, and in T1 the hands went to our targets (the IK works), but
# the bike's cutscene hand points are 0.13 m behind the grips. T2: targets on the grips (bike bones 9/10 at
# x +-0.259, y 1.094, z 0.351), a little inboard of the bar ends; rotation from the bike's cutscene points.
# T3: the targets hung on SKL_001_HANDLE, which the game turns like a steering wheel (3x, about a tilted column):
# the hands circled. Re-parented to the body (ROOT): they stay on the grips going straight and drift a little from
# them at large steering angles (low speed only).
# T5: the hands should turn with the bars = hang on SKL_122_SPRRF (steering-head hub). The fcnp names a parent by text
# + a 32-bit hash whose function is unknown, so: the unused gun point CNP_awp_a's parent string "SKL_004_GUNBASE" is
# overwritten in place with "SKL_122_SPRRF" and the hands use that record. If the game reads the text, the hands
# follow the steering; if it reads the old hash, they hang on SKL_004_GUNBASE, which T5 puts at the steering head
# (a part-less bone): still on the grips, just not turning. Either way it is safe, and the test tells which.
# T7 (in game T6: hands on the inner end of the grips / the bar near the mirror stems): the rubber grips run from
# x +-0.23 to +-0.41 (bike bones 9 / 10), so the targets go to the middle of each grip.
GRIP_WORLD = {"CNP_LHAND": (0.32, 1.094, 0.345), "CNP_RHAND": (-0.32, 1.094, 0.345)}
# T8 (in game T7: "hands bent outwards"): the bike's cutscene hand rotations turned each hand ~30 deg out and back in
# vehicle space. Neutral grip = the hand continues the forearm, palm down: T-pose hand axis (+X left / -X right) turned
# onto the forearm direction of the simulated riding pose (bike_sim, 25 deg seat tilt, grip-centre targets).
HAND_ROT = {"CNP_LHAND": (0.0, -0.6129, -0.2203, 0.7589), "CNP_RHAND": (0.0, 0.5972, 0.2118, 0.7736)}
HAND_PARENT = "SKL_122_SPRRF"
HAND_PARENT_DONOR = "SKL_004_GUNBASE"
# feet: the foot targets did nothing in T1/T2 (feet stay where the car-driving pose puts them: ~0.17 m below and
# ~0.64 m ahead of the seat point, on pedals). T3: tilt the whole seated pose forward about the seat point, so the
# legs swing down towards the footpegs and the body leans forward like a rider. Rotation about +X (Y towards +Z).
SEAT_PITCH = 25.0   # degrees; T5: 25 chosen by the human from the simulator sweep (0 / 15 / 25 / 35) (HYPOTHESIS: the game applies the seat point's rotation to the rider, as for the 4WD's
                    # side-facing rear seats ppos_c/d, which are turned 90 deg)
SEAT_T3 = (0.0, 0.807, -0.44)
SMOKE_BACK = (0.0, 1.0, 0.0, 0.0)  # 180 deg yaw: exhaust smoke blows backwards
# second exhaust: the effect gets a second attachment point; CNP_mzf_cann (the 4WD's gun muzzle point, on the gun
# bone, which this vehicle never moves: no weapon) becomes the right pipe tip.
SMOKE2_CNP = "CNP_mzf_cann"
SMOKE2_WORLD = (-0.27, 0.30, -1.06)

# ---- 3. wheels (plv.veh) and body (plv.ph) ------------------------------------------------------------------
# T6 handling (human: "improve how it handles, inspiration Days Gone / the real Triumph"; compared offline with
# tools/bike_handling.py against the stock 4WD): T1-T5 drove like a 1000 kg four-wheel-drive car. Now: 350 kg (T140
# ~200 kg + rider), rear-wheel drive (torqueDistributions [0, 1]: the APC / tank use this array), engine curve ~0.53x
# for 0.35x the mass (~1.7x the 4WD's pull) stretched 1.25x in speed (~1.3x top speed), front-biased brakes, a bit
# more grip at the front than at the rear (rear steps out under power / hard braking; the 4WD is the other way
# round). Suspension unchanged (one change at a time).
BIKE_MASS = 350.0
ENGINE_SPEED = [0, 1250, 2500, 3750, 5000, 6250, 7500, 15000]       # stock 0..6000, 12000 (stretched 1.25x)
ENGINE_TORQUE = [95, 110, 125, 135, 140, 128, 100, 25]              # stock 190..260..20
ENGINE_BRAKE = [6, 11, 19, 21, 31, 38, 50, 25]                      # engine braking, stock x0.5
VEH = [  # axle 0 = front, axle 1 = back
    {"entity": "PhxWheelConstraintParam#0", "prop": "radius", "value": 0.33},
    {"entity": "PhxWheelConstraintParam#1", "prop": "radius", "value": 0.32},
    # T8: front 1.15 / rear 1.30 (T6/T7 had 1.20 / 1.05 for a Days Gone-style loose rear; the calibrated physics sim
    # spins the bike right round in a hard turn at ~95 km/h with that, and even with equal grip; 1.15 / 1.30 holds)
    # T9 (human: still slides like the 4WD in fast turns): the steering lock is fixed in the exe (no steering property
    # in plv.veh / veh_rl_west_lv.fox2), and the bike keeps ~95 km/h through the sim's turns where the 4WD scrubs down
    # to 65, so the tyres saturate. More grip, rear still above front (equal grip spins it): sim worst slide 14 -> 10 deg
    {"entity": "PhxWheelConstraintParam#0", "prop": "friction", "value": 1.40},    # stock 0.94
    {"entity": "PhxWheelConstraintParam#1", "prop": "friction", "value": 1.60},    # stock 1.34
    {"entity": "PhVehicleAxisParam#0", "prop": "maxBreakTorque", "value": 6000.0},  # stock 15000
    {"entity": "PhVehicleAxisParam#1", "prop": "maxBreakTorque", "value": 2500.0},  # stock 15000
    # T8: stiffer, better-damped rear springs (sim: max lean on the test ride 21 deg -> 2.8 deg)
    {"entity": "PhxWheelConstraintParam#1", "prop": "maxSuspensionForce", "value": 5.0},    # stock 1.8
    {"entity": "PhxWheelConstraintParam#1", "prop": "dampingFactorElong", "value": 0.06},   # stock 0.02
    {"entity": "PhxWheelConstraintParam#1", "prop": "dampingFactorCompress", "value": 0.01},  # stock 0.003
] + [{"entity": "PhVehicleNormalEngineParam#0", "prop": p, "index": i, "value": float(v[i])}
     for p, v in (("specPointAngularVelocity", ENGINE_SPEED), ("specPointTorque", ENGINE_TORQUE),
                  ("specPointBreakTorque", ENGINE_BRAKE)) for i in range(8)]
DRIVE_SHARE = [0.0, 1.0]   # torqueDistributions of PhxVehicleNormalEngine (front, back); structural edit
PH = [
    {"entity": "PhRigidBodyParam#0", "prop": "mass", "value": BIKE_MASS},                     # stock 1000
    # T7 lean test (in game T6 the bike rolled OUT of turns like a car): a car body rolls outward because the cornering
    # force acts at the centre of gravity, above the pivot the tyres push about; with the centre of gravity BELOW that
    # pivot the body swings into the turn like a pendulum. -0.6 still rolled outward, so the pivot is lower than
    # assumed: -1.5. If the bike then leans in, tune the amount; if not, fall back to a stiffer rear suspension.
    # T8: back to -0.6. -1.5 (T7) made the body unstable (in game and in the simulator); the lean into turns will be
    # drawn by the plugin layer instead of faked by the physics.
    {"entity": "PhRigidBodyParam#0", "prop": "centerOfMassOffset", "value": [0, -0.60, 0.0, 0]},
    {"entity": "PhPrimitiveShapeParam#0", "prop": "offset", "value": [0, 0.62, 0.0, 0]},    # main box: frame/engine
    {"entity": "PhPrimitiveShapeParam#0", "prop": "size", "value": [0.25, 0.28, 0.95, 0]},  # half sizes
    {"entity": "PhPrimitiveShapeParam#1", "prop": "offset", "value": [0, 0.98, -0.25, 0]},  # tank + seat
    {"entity": "PhPrimitiveShapeParam#1", "prop": "size", "value": [0.20, 0.10, 0.45, 0]},
]


def split_front_end(m: Fmdl, low: int = 8, high: int = 12) -> None:
    """Share every front-end weight between the axle hub (low) and the steering-head hub (high) by the vertex's
    height: 0 up to the tyre top (rigid with the wheel), rising to 1 at the steering head and above."""
    y0, y1 = BLEND_FROM_Y, STEER_HEAD[1]
    for mesh in m.meshes():
        bones, w = m.skin(mesh)
        if not (bones == low).any():
            continue
        y = m.positions(mesh)[:, 1]
        t = np.clip((y - y0) / (y1 - y0), 0.0, 1.0)
        for v in np.nonzero(((bones == low) & (w > 0)).any(axis=1))[0]:
            k = int(np.nonzero((bones[v] == low) & (w[v] > 0))[0][0])
            wl = w[v, k]
            free = [j for j in range(4) if w[v, j] == 0 and j != k]
            if free:
                w[v, k], bones[v, free[0]], w[v, free[0]] = wl * (1 - t[v]), high, wl * t[v]
            elif t[v] >= 0.5:
                bones[v, k] = high
        m.set_skin(mesh, bones, w)


# T9 lights (human: "at night the bike projects light but the lamp looks off"): the 4WD's "lights on" look is a set of
# mesh groups hidden by default that the game shows by name hash when the lights switch on (plv0_main0_def.fmdl:
# group 10 / 11 = a glow quad on each headlight, group 7 / 13 = rear quads with two materials = tail + brake light).
# tools/fmdl_add.py copies them into the bike with their hashes, materials, textures and parameters: one headlight quad
# on the bike's round headlight (on the steering-head hub bone, bone group 1 = [12]) and both rear groups merged onto
# the single tail lamp (on ROOT, bone group 0 slot 0).
LIGHT_HEAD_GROUP, LIGHT_REAR_GROUPS = 10, (7, 13)
HEADLAMP_AT = (0.0, 0.93, 0.68)       # in front of the bike's headlight glass (mesh 6: z 0.65-0.67, y 0.84-1.02)
TAILLAMP_AT = (0.0, 0.754, -1.075)    # just behind the bike's CNP_REARLIGHT (0, 0.754, -1.063)


def add_light_pieces(model_path: str) -> None:
    from fmdl_add import FmdlFile, copy_mesh_group
    dst = FmdlFile(model_path)
    src = FmdlFile(os.path.join(STOCK, "veh_rl_west_lv_fpk", PLV_SCENES, "plv0_main0_def.fmdl"))
    cache: dict = {}

    def to_head(pts):
        c = [sum(p[k] for p in pts) / len(pts) for k in range(3)]
        return [tuple(p[k] - c[k] + HEADLAMP_AT[k] for k in range(3)) for p in pts]

    def to_tail(pts):
        # each side's quad onto the centre line, then the pair onto the tail lamp
        side = [(p[0] - (0.65 if p[0] > 0 else -0.65), p[1], p[2]) for p in pts]
        c = [sum(p[k] for p in side) / len(side) for k in range(3)]
        return [tuple(p[k] - c[k] + TAILLAMP_AT[k] for k in range(3)) for p in side]

    head_group = len(dst.blocks[1])
    copy_mesh_group(dst, src, LIGHT_HEAD_GROUP, 1, to_head, cache)
    # T10 (human 2026-10-18 night tests: "the lamp ... it's dark"): the copied lights-on quad never showed - the game
    # does not switch it on for the bike (it names the 4WD's groups some other way). It is now always visible: the lamp
    # is lit day and night, like a modern bike's (the Bonneville's headlight is always on). mesh group: +2 u16 invisible
    struct.pack_into("<H", dst.blocks[1][head_group], 2, 0)
    for g in LIGHT_REAR_GROUPS:
        copy_mesh_group(dst, src, g, 0, to_tail, cache)
    open(model_path, "wb").write(dst.pack())
    assert FmdlFile(model_path).pack() == open(model_path, "rb").read()
    print("light pieces added: head group %d, rear groups %s" % (LIGHT_HEAD_GROUP, LIGHT_REAR_GROUPS))


def legacy_hash(*names: str) -> dict[str, int]:
    """GzsTool Hashing.HashFileNameLegacy (fox2 strings, fmdl names) through PowerShell."""
    dll = os.path.join(ROOT, "game_dumps", "tools", "GzsTool", "GzsTool.Core.dll")
    ps = ("[Reflection.Assembly]::LoadFrom('%s') | Out-Null; " % dll) + "; ".join(
        "'{0:x}' -f [GzsTool.Core.Utility.Hashing]::HashFileNameLegacy('%s', $false)" % n for n in names)
    out = run(["powershell", "-NoProfile", "-Command", ps]).split()
    return {n: int(h, 16) for n, h in zip(names, out)}


def run(cmd: list[str]) -> str:
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f"failed: {cmd}\n{r.stdout}\n{r.stderr}")
    return r.stdout


def main() -> None:
    names = json.load(open(os.path.join(WORK, "names.json")))
    inv = {v: int(k, 16) for k, v in names.items()}
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(PACK)
    for n in ("veh_rl_west_lv_fpk", "veh_rl_west_lv_fpkd"):
        shutil.copytree(os.path.join(STOCK, n), os.path.join(PACK, n))
    for n in ("veh_rl_west_lv.fpk.xml", "veh_rl_west_lv.fpkd.xml"):
        shutil.copy(os.path.join(STOCK, n), os.path.join(PACK, n))
    fpk = os.path.join(PACK, "veh_rl_west_lv_fpk")
    fpkd = os.path.join(PACK, "veh_rl_west_lv_fpkd")

    # 1. model
    m = Fmdl(os.path.join(BIKE, "bik0_main0_def.fmdl"))
    apply_edits(m, {"bones": BONES, "group": {"1": GROUPS["1"]}}, lambda s: inv[s])
    apply_edits(m, {"rebind": REBIND}, lambda s: inv[s])   # before group 0 changes: bone 9 is still in it
    apply_edits(m, {"group": {"0": GROUPS["0"]}}, lambda s: inv[s])
    split_front_end(m)
    model_out = os.path.join(fpk, PLV_SCENES, "plv0_main0_def.fmdl")
    m.save(model_out)
    add_light_pieces(model_out)
    m = Fmdl(model_out)
    bone_world = {names.get("%x" % b["hash"], "#%x" % b["hash"]): b["world"] for b in m.bones()}
    for need in ("SKL_000_ROOT", "SKL_001_HANDLE", "SKL_002_WINDOW", "SKL_004_GUNBASE", "SKL_005_GUN",
                 "SKL_006_MIRROR", "SKL_110_WHEELLF", "SKL_120_WHEELRF", "SKL_130_WHEELLB", "SKL_140_WHEELRB",
                 "SKL_115_SUSLF", "SKL_125_SUSRF", "SKL_135_SUSLB", "SKL_145_SUSRB", "SKL_132_SPRLB",
                 "SKL_142_SPRRB", "SKL_112_SPRLF", "SKL_122_SPRRF", "#b23c787cc254"):
        assert need in bone_world, need   # every 4WD bone name exists once

    # 2. connection points (stock 4WD file, positions moved)
    c = Fcnp(os.path.join(STOCK, "veh_rl_west_lv_fpk", PLV_SCENES, "plv0_main0_def.fcnp"))
    bike_c = Fcnp(os.path.join(BIKE, "bik0_main0_def.fcnp"))
    for cnp, w in CNP_WORLD.items():
        pw = bone_world[c.get(cnp)["parent"]]
        c.patch(cnp, pos=[w[k] - pw[k] for k in range(3)])
    c.patch("CNP_smo_def", rot=SMOKE_BACK)
    assert bone_world[HAND_PARENT] == bone_world[HAND_PARENT_DONOR]   # same spot whichever one the game picks
    c.rename_parent_string(HAND_PARENT_DONOR, HAND_PARENT)
    hw = bone_world[HAND_PARENT]
    for cnp, w in GRIP_WORLD.items():
        c.set_parent(cnp, HAND_PARENT)
        c.patch(cnp, pos=[w[k] - hw[k] for k in range(3)], rot=list(HAND_ROT[cnp]))
    c.set_parent("CNP_CHAND", HAND_PARENT)
    # T10 (human 2026-10-18: "the beam light doesn't follow when curving"): the headlight effects (beam) hang on the
    # steering head like the hands, so the beam swings with the bars (the drawn lean is the plugin's: not on the beam)
    for cnp in ("CNP_light_l0", "CNP_light_r0"):
        c.set_parent(cnp, HAND_PARENT)
        c.patch(cnp, pos=[CNP_WORLD[cnp][k] - hw[k] for k in range(3)])
    c.patch("CNP_CHAND", pos=[0.0, GRIP_WORLD["CNP_LHAND"][1] + 0.05 - hw[1], GRIP_WORLD["CNP_LHAND"][2] - hw[2]])
    half = np.radians(SEAT_PITCH) / 2
    pw = bone_world[c.get("CNP_ppos_b")["parent"]]
    c.patch("CNP_ppos_b", pos=[SEAT_T3[k] - pw[k] for k in range(3)], rot=[float(np.sin(half)), 0.0, 0.0, float(np.cos(half))])
    pw = bone_world[c.get(SMOKE2_CNP)["parent"]]
    c.patch(SMOKE2_CNP, pos=[SMOKE2_WORLD[k] - pw[k] for k in range(3)], rot=SMOKE_BACK)
    c.save(os.path.join(fpk, PLV_SCENES, "plv0_main0_def.fcnp"))

    # 2b. the 4WD windshield (WindowGlassFront, a static 4-vertex quad): every corner to one point = draws nothing
    g = Fmdl(os.path.join(fpk, PLV_SCENES, "plv0_glas0_def.fmdl"))
    for mesh in g.meshes():
        addr, stride, _ = mesh["elems"][0]
        for v in range(mesh["nverts"]):
            g.d[addr + v * stride: addr + v * stride + 12] = struct.pack("<3f", 0.0, 0.6, 0.0)
    g.save(os.path.join(fpk, PLV_SCENES, "plv0_glas0_def.fmdl"))

    # 2c. exhaust smoke on both pipes: ExhaustSmoke gets a second attachment point (same pattern as TailLamp)
    parts_path = os.path.join(fpkd, PLV_PARTS, "plv0_main0_def.parts")
    pf = Fox2(parts_path)
    ex = pf.find_by("EffectDescription", "partName", "ExhaustSmoke")
    cnp_names = pf.prop(ex, "connectDestinationCnpNames")
    h2 = pf.add_string(SMOKE2_CNP, legacy_hash(SMOKE2_CNP)[SMOKE2_CNP])
    pf.set_array(ex, "connectDestinationCnpNames", [cnp_names.values[:8], struct.pack("<Q", h2)])
    for name in ("offsetCnpPositions", "generalCnpParameters"):
        first = pf.prop(ex, name).values[:16]
        pf.set_array(ex, name, [first, first])
    pf.save(parts_path)
    assert Fox2(parts_path).pack() == open(parts_path, "rb").read()

    # 3. wheels + body
    for name, edits in (("plv.veh", VEH), ("plv.ph", PH)):
        ej = os.path.join(OUT, name + ".edits.json")
        json.dump(edits, open(ej, "w"), indent=1)
        p = os.path.join(fpkd, PLV_PARTS, name)
        print(run([sys.executable, "-I", os.path.join(TOOLS, "fox2_patch.py"), p, p, ej]), end="")
    veh_path = os.path.join(fpkd, PLV_PARTS, "plv.veh")
    vf = Fox2(veh_path)
    vf.set_array(vf.find("PhxVehicleNormalEngine"), "torqueDistributions", [struct.pack("<f", s) for s in DRIVE_SHARE])
    vf.save(veh_path)
    print("PhxVehicleNormalEngine.torqueDistributions ->", DRIVE_SHARE)

    # 4. repack, then unpack the result into a scratch dir and compare
    for x in ("veh_rl_west_lv.fpk.xml", "veh_rl_west_lv.fpkd.xml"):
        run([GZS, os.path.join(PACK, x)])
    check = os.path.join(OUT, "_check")
    os.makedirs(check)
    bad = 0
    for x, d in (("veh_rl_west_lv.fpk", fpk), ("veh_rl_west_lv.fpkd", fpkd)):
        shutil.copy(os.path.join(PACK, x), check)
        run([GZS, os.path.join(check, x)])
        for base, _, files in os.walk(d):
            for f in files:
                rel = os.path.relpath(os.path.join(base, f), d)
                got = os.path.join(check, x.replace(".", "_"), rel)
                if open(os.path.join(base, f), "rb").read() != open(got, "rb").read():
                    print("MISMATCH", rel)
                    bad += 1
    shutil.rmtree(check)
    if bad:
        raise SystemExit("repack check failed")
    print("repack check: all files round-trip")

    # 5. previews + report
    for view in ("side", "three", "front"):
        render(m, os.path.join(OUT, f"{TAG}_{view}.png"), view, names=names,
               highlight=[int(k) for k in ("15", "21", "8", "14", "1")])
    mod = os.path.join(ROOT, "game_dumps", "bike_build", TAG + "_mod")
    if os.path.isdir(mod):
        shutil.rmtree(mod)
    os.makedirs(os.path.join(mod, "Assets", "tpp", "pack", "vehicle"))
    for x in ("veh_rl_west_lv.fpk", "veh_rl_west_lv.fpkd"):
        shutil.copy(os.path.join(PACK, x), os.path.join(mod, "Assets", "tpp", "pack", "vehicle", x))
        print(os.path.relpath(os.path.join(PACK, x), ROOT), os.path.getsize(os.path.join(PACK, x)), "bytes")
    open(os.path.join(mod, "readme.txt"), "w").write(
        f"Motorcycle test {TAG} (local test build, not for distribution - contains modified game assets).\n"
        "Replaces the west light vehicle (Africa 4WD) with the Prologue Triumph motorcycle, for testing.\n")
    print("MakeBite folder:", os.path.relpath(mod, ROOT))


if __name__ == "__main__":
    main()
