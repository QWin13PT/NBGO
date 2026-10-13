"""Motorcycle side project - test pack T1: the Prologue Triumph driving on the west light vehicle (4WD) body.

T1 deliberately REPLACES the west 4WD for one test session (same file paths as the stock pack), to answer:
does it drive, do the wheels spin, how do steering / suspension bones move, does Snake sit right.
Adding it as an extra vehicle comes after T1 (see analysis/motorcycle_recon.md).

Inputs (local, gitignored): game_dumps/vehicles (stock veh_rl_west_lv unpacked), game_dumps/bike (s10010_s06 unpacked).
Output: game_dumps/bike_build/T1/Assets/tpp/pack/vehicle/veh_rl_west_lv.fpk/.fpkd (+ previews).

Usage: python tools/bike_build_test.py
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fcnp_tool import Fcnp  # noqa: E402
from fmdl_tool import Fmdl, apply_edits, render  # noqa: E402

GZS = os.path.join(ROOT, "game_dumps", "tools", "GzsTool", "GzsTool.exe")
STOCK = os.path.join(ROOT, "game_dumps", "vehicles", "Assets", "tpp", "pack", "vehicle")
BIKE = os.path.join(ROOT, "game_dumps", "bike", "s10010_s06_fpk", "Assets", "tpp", "mecha", "bik", "Scenes")
WORK = os.path.join(ROOT, "game_dumps", "bike_work")
OUT = os.path.join(ROOT, "game_dumps", "bike_build", "T1")
PACK = os.path.join(OUT, "Assets", "tpp", "pack", "vehicle")
PLV_SCENES = "Assets/tpp/mecha/plv/Scenes"
PLV_PARTS = "Assets/tpp/parts/mecha/plv"

# ---- 1. skeleton: bike bones take the 4WD bone names --------------------------------------------------------
# bike bone -> 4WD name. Geometry bones marked PROBE are there to learn how the game moves that bone.
TRACK = 0.30  # physics wheels at x = +-TRACK (4WD: 0.75). Bike wheels themselves stay at x = 0.
BONES = {
    "15": {"name": "SKL_110_WHEELLF", "world": [TRACK, 0.330, 0.785], "parent": 0},   # front wheel
    "16": {"name": "SKL_120_WHEELRF", "world": [-TRACK, 0.330, 0.785], "parent": 0},  # (locator) 2nd front wheel
    "21": {"name": "SKL_130_WHEELLB", "world": [TRACK, 0.320, -0.716], "parent": 0},  # rear wheel
    "17": {"name": "SKL_140_WHEELRB", "world": [-TRACK, 0.320, -0.716], "parent": 0},  # (locator) 2nd rear wheel
    "8": {"name": "SKL_001_HANDLE"},                    # PROBE bars + headlight + upper fork (was SKL_008_FCENTER)
    "14": {"name": "SKL_115_SUSLF", "parent": 0},       # PROBE lower fork
    "1": {"name": "SKL_135_SUSLB"},                     # PROBE swingarm
    "19": {"name": "SKL_006_MIRROR"},                   # mirrors
    "22": {"name": "SKL_002_WINDOW"},                   # (locator)
    "4": {"name": "SKL_004_GUNBASE"},                   # (locator)
    "13": {"name": "SKL_005_GUN", "parent": 4},         # (locator)
    "12": {"hash": "b23c787cc254", "parent": 0},        # (locator) uncracked 4WD name, bone 3 there
    "6": {"hash": "8ebc29f0b895"},                      # uncracked 4WD name (front spring L?)
    "7": {"hash": "5586eba5794b"},                      # uncracked 4WD name (front spring R?)
    "2": {"name": "SKL_125_SUSRF"},
    "3": {"name": "SKL_145_SUSRB"},
    "24": {"name": "SKL_132_SPRLB", "parent": 0},       # rear shock lower
    "5": {"name": "SKL_142_SPRRB"},
    "23": {"parent": 0},                                # rear shock upper, was child of 22
}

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
# hands: copy the bike's own grip points (local to its steering bone, now SKL_001_HANDLE) incl. rotation
HAND_FROM_BIKE = {"CNP_LHAND": "CNP_HAND_L", "CNP_RHAND": "CNP_HAND_R"}
SMOKE_BACK = (0.0, 1.0, 0.0, 0.0)  # 180 deg yaw: exhaust smoke blows backwards

# ---- 3. wheels (plv.veh) and body (plv.ph) ------------------------------------------------------------------
VEH = [  # axle 0 = front, axle 1 = back
    {"entity": "PhxWheelConstraintParam#0", "prop": "radius", "value": 0.33},
    {"entity": "PhxWheelConstraintParam#1", "prop": "radius", "value": 0.32},
]
PH = [
    {"entity": "PhRigidBodyParam#0", "prop": "centerOfMassOffset", "value": [0, -0.60, 0.0, 0]},  # very low = no tip
    {"entity": "PhPrimitiveShapeParam#0", "prop": "offset", "value": [0, 0.62, 0.0, 0]},    # main box: frame/engine
    {"entity": "PhPrimitiveShapeParam#0", "prop": "size", "value": [0.25, 0.28, 0.95, 0]},  # half sizes
    {"entity": "PhPrimitiveShapeParam#1", "prop": "offset", "value": [0, 0.98, -0.25, 0]},  # tank + seat
    {"entity": "PhPrimitiveShapeParam#1", "prop": "size", "value": [0.20, 0.10, 0.45, 0]},
]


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
    apply_edits(m, {"bones": BONES}, lambda s: inv[s])
    model_out = os.path.join(fpk, PLV_SCENES, "plv0_main0_def.fmdl")
    m.save(model_out)
    m = Fmdl(model_out)
    bone_world = {names.get("%x" % b["hash"], "#%x" % b["hash"]): b["world"] for b in m.bones()}
    for need in ("SKL_000_ROOT", "SKL_001_HANDLE", "SKL_002_WINDOW", "SKL_004_GUNBASE", "SKL_005_GUN",
                 "SKL_006_MIRROR", "SKL_110_WHEELLF", "SKL_120_WHEELRF", "SKL_130_WHEELLB", "SKL_140_WHEELRB",
                 "SKL_115_SUSLF", "SKL_125_SUSRF", "SKL_135_SUSLB", "SKL_145_SUSRB", "SKL_132_SPRLB",
                 "SKL_142_SPRRB"):
        assert need in bone_world, need

    # 2. connection points (stock 4WD file, positions moved)
    c = Fcnp(os.path.join(STOCK, "veh_rl_west_lv_fpk", PLV_SCENES, "plv0_main0_def.fcnp"))
    bike_c = Fcnp(os.path.join(BIKE, "bik0_main0_def.fcnp"))
    for cnp, w in CNP_WORLD.items():
        pw = bone_world[c.get(cnp)["parent"]]
        c.patch(cnp, pos=[w[k] - pw[k] for k in range(3)])
    c.patch("CNP_smo_def", rot=SMOKE_BACK)
    for cnp, src in HAND_FROM_BIKE.items():
        e = bike_c.get(src)
        assert c.get(cnp)["parent"] == "SKL_001_HANDLE"
        c.patch(cnp, pos=list(e["pos"]), rot=list(e["rot"]))
    hand = bike_c.get("CNP_HAND_L")["pos"]
    c.patch("CNP_CHAND", pos=[0.0, hand[1] + 0.05, hand[2]])  # one-hand point: bar centre
    c.save(os.path.join(fpk, PLV_SCENES, "plv0_main0_def.fcnp"))

    # 3. wheels + body
    for name, edits in (("plv.veh", VEH), ("plv.ph", PH)):
        ej = os.path.join(OUT, name + ".edits.json")
        json.dump(edits, open(ej, "w"), indent=1)
        p = os.path.join(fpkd, PLV_PARTS, name)
        print(run([sys.executable, "-I", os.path.join(TOOLS, "fox2_patch.py"), p, p, ej]), end="")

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
        render(m, os.path.join(OUT, f"T1_{view}.png"), view, names=names,
               highlight=[int(k) for k in ("15", "21", "8", "14", "1")])
    for f in (os.path.join(PACK, "veh_rl_west_lv.fpk"), os.path.join(PACK, "veh_rl_west_lv.fpkd")):
        print(os.path.relpath(f, ROOT), os.path.getsize(f), "bytes")


if __name__ == "__main__":
    main()
