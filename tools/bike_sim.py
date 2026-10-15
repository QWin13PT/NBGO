"""Offline motion check for the motorcycle test packs (no game needed).

Poses a built vehicle model the way the game is believed to move the 4WD's bones, then renders a sheet of
pictures (steering left / straight / right, suspension compressed) plus an animated steering sweep, with the rider
targets (hands, feet, seat) drawn as rings. Lets us see deformation before building a mod.

Engine model (HYPOTHESIS, from what each 4WD bone carries, analysis/motorcycle_recon.md "How the game moves the
4WD's bones"):
  SKL_110/120_WHEELxF   steer (yaw about the bone) + spin (about X) + front suspension (up/down)
  SKL_130/140_WHEELxB   spin + rear suspension
  SKL_112/122_SPRxF     front hubs: steer + front suspension, no spin
  SKL_132/142_SPRxB     rear hubs: rear suspension
  SKL_115/125/135/145_SUSxx  suspension arms: roll about Z at the bone, outer end follows the hub
  SKL_001_HANDLE        steering wheel: turns about its column (axis from the 4WD wheel geometry), 3x the steer
  everything else       fixed to the body
Fox skins with the bind positions only (fmdl bones carry no rotation), so a bone's motion = rotation about its own
bind position + translation.

Usage: python tools/bike_sim.py <built pack dir, e.g. game_dumps/bike_build/T2> [--out sheet.png]
"""
from __future__ import annotations

import argparse
import json
import os
import sys

import numpy as np

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fcnp_tool import Fcnp  # noqa: E402
from fmdl_tool import Fmdl, render  # noqa: E402

SCENES = os.path.join("Assets", "tpp", "pack", "vehicle", "veh_rl_west_lv_fpk", "Assets", "tpp", "mecha", "plv", "Scenes")
STOCK_PLV = os.path.join(ROOT, "game_dumps", "vehicles", SCENES, "plv0_main0_def.fmdl")
NAMES = os.path.join(ROOT, "game_dumps", "bike_work", "names.json")
HANDLE_RATIO = 3.0   # steering-wheel turns per wheel turn (HYPOTHESIS)


def rot_axis(axis, deg: float) -> np.ndarray:
    a = np.asarray(axis, float)
    a = a / np.linalg.norm(a)
    t = np.radians(deg)
    k = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    return np.eye(3) + np.sin(t) * k + (1 - np.cos(t)) * (k @ k)


def about(pivot, r: np.ndarray, move=(0.0, 0.0, 0.0)) -> np.ndarray:
    """4x4: rotate r about pivot, then translate."""
    m = np.eye(4)
    m[:3, :3] = r
    p = np.asarray(pivot, float)
    m[:3, 3] = p - r @ p + np.asarray(move, float)
    return m


def handle_axis() -> np.ndarray:
    """Steering-column axis of the stock 4WD: the thinnest direction of its steering-wheel geometry."""
    f = Fmdl(STOCK_PLV)
    pts = []
    for m in f.meshes():
        b, w = f.skin(m)
        sel = (b[:, 0] == 1) & (w[:, 0] > 0.5)
        pts.append(f.positions(m)[sel])
    p = np.concatenate(pts)
    _, _, vt = np.linalg.svd(p - p.mean(0))
    ax = vt[2]
    return ax if ax[1] > 0 else -ax   # pointing up, towards the driver


def pose(bones: list[dict], names: dict, steer: float, spin: float, dy_f: float, dy_r: float, hax) -> list:
    nm = {b["i"]: names.get("%x" % b["hash"], "") for b in bones}
    world = {b["i"]: np.array(b["world"]) for b in bones}
    by = {v: k for k, v in nm.items()}
    out = []
    for b in bones:
        n, p = nm[b["i"]], world[b["i"]]
        if n in ("SKL_110_WHEELLF", "SKL_120_WHEELRF"):
            m = about(p, rot_axis((0, 1, 0), steer) @ rot_axis((1, 0, 0), spin), (0, dy_f, 0))
        elif n in ("SKL_130_WHEELLB", "SKL_140_WHEELRB"):
            m = about(p, rot_axis((1, 0, 0), spin), (0, dy_r, 0))
        elif n in ("SKL_112_SPRLF", "SKL_122_SPRRF"):
            m = about(p, rot_axis((0, 1, 0), steer), (0, dy_f, 0))
        elif n in ("SKL_132_SPRLB", "SKL_142_SPRRB"):
            m = about(p, np.eye(3), (0, dy_r, 0))
        elif n.startswith("SKL_1") and "_SUS" in n:
            hub = world.get(by.get(n.replace("SUS", "SPR").replace("115", "112").replace("125", "122")
                                   .replace("135", "132").replace("145", "142")), p + (0.4, 0, 0))
            arm = hub[0] - p[0]
            arm = arm if abs(arm) > 0.05 else 0.4
            dy = dy_f if n[5] in "12" and n[-1] == "F" else dy_r
            m = about(p, rot_axis((0, 0, 1), np.degrees(np.arctan2(dy, arm))))
        elif n == "SKL_001_HANDLE":
            m = about(p, rot_axis(hax, -HANDLE_RATIO * steer))
        else:
            m = np.eye(4)
        out.append(m)
    return out


def deformer(mats):
    def deform(mesh, p, bones, w):
        hp = np.c_[p, np.ones(len(p))]
        acc = np.zeros_like(p)
        for k in range(4):
            idx = np.clip(bones[:, k], 0, len(mats) - 1)
            M = np.stack([mats[i] for i in idx])
            acc += w[:, k:k + 1] * np.einsum("nij,nj->ni", M, hp)[:, :3]
        return acc
    return deform


# The 4WD driver's car pose relative to its seat point CNP_ppos_b (0.377, 0.779, -0.159): feet on the pedals
# (CNP_LFOOT / RFOOT world positions) and shoulders ~0.5 m above the hips (estimate). In game the foot targets did
# nothing, so the feet are where this pose puts them, turned with the seat point's rotation.
CAR_SEAT = np.array([0.377, 0.779, -0.159])
CAR_FEET = {"L foot": np.array([0.604, 0.607, 0.406]) - CAR_SEAT, "R foot": np.array([0.329, 0.602, 0.565]) - CAR_SEAT}
CAR_SHOULDERS = {"L shoulder": np.array([0.20, 0.50, -0.05]), "R shoulder": np.array([-0.20, 0.50, -0.05])}


def quat_mat(q) -> np.ndarray:
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def cnp_markers(c: Fcnp, world: dict, mats_by_name: dict) -> list:
    want = {"CNP_LHAND": ((210, 40, 40), "L hand"), "CNP_RHAND": ((210, 40, 40), "R hand"),
            "CNP_ppos_b": ((30, 150, 60), "hips")}
    out = []
    for e in c.entries:
        if e.get("parent") not in world:
            continue
        p = np.r_[np.array(world[e["parent"]]) + np.array(e["pos"]), 1.0]
        q = (mats_by_name.get(e["parent"], np.eye(4)) @ p)[:3]
        if e["name"] in want:
            rgb, label = want[e["name"]]
            out.append((label, q, rgb))
    for s, p in PEGS.items():
        out.append((f"{s} peg", p, (40, 90, 210)))
    return out


SNAKE = os.path.join(ROOT, "game_dumps", "bike", "s10010_s06_fpk", "Assets", "tpp", "chara", "sna", "Scenes",
                     "sna3_main0_def.fmdl")
# sna3 skeleton (T-pose, hips at the origin, facing +Z, +X = his left), identified by position (names hashed):
SN_SPINE, SN_CHEST = 1, 2
SN_ARM = {"L": (6, 7, 8), "R": (10, 11, 12)}        # upper arm, forearm, hand
SN_LEG = {"L": (13, 14, 15, 16), "R": (17, 18, 19, 20)}   # thigh, shin, ankle, toes
PEGS = {"L": np.array([0.275, 0.326, -0.202]), "R": np.array([-0.275, 0.326, -0.202])}   # bike CNP_FOOTSTEP_L/R
HIP_ABOVE_SEAT = 0.08   # m: hip joints above the seat point (estimate; in T1 he sat on the seat, not in it)


def rot_between(u, v) -> np.ndarray:
    u = u / np.linalg.norm(u)
    v = v / np.linalg.norm(v)
    c = float(np.dot(u, v))
    ax = np.cross(u, v)
    s = np.linalg.norm(ax)
    if s < 1e-8:
        return np.eye(3) if c > 0 else rot_axis(np.cross(u, [1, 0, 0]) if abs(u[0]) < 0.9 else np.cross(u, [0, 1, 0]), 180)
    return rot_axis(ax, np.degrees(np.arctan2(s, c)))


def two_bone(a, l1, l2, target, pole):
    """Joint position for a two-bone chain from a towards target, bending towards pole; returns (joint, end)."""
    d_vec = target - a
    d = np.clip(np.linalg.norm(d_vec), abs(l1 - l2) + 1e-4, l1 + l2 - 1e-4)
    di = d_vec / np.linalg.norm(d_vec)
    end = a + di * d
    x = (l1 * l1 + d * d - l2 * l2) / (2 * d)
    h = np.sqrt(max(l1 * l1 - x * x, 0.0))
    p = pole - di * np.dot(pole, di)
    p = p / (np.linalg.norm(p) + 1e-9)
    return a + di * x + p * h, end


class Rider:
    def __init__(self):
        self.f = Fmdl(SNAKE)
        self.b = self.f.bones()
        self.bind = np.array([b["world"] for b in self.b])
        self.par = [b["parent"] for b in self.b]

    def pose(self, hips, rot, lean, hands, feet):
        """hips = hip-joint position, rot = seat rotation, lean = extra forward bend at the spine (deg),
        hands / feet = {"L": xyz, "R": xyz} targets (hand = grip, foot = sole on the peg / pedal)."""
        n = len(self.b)
        Rw, Pw = [None] * n, [None] * n
        over = {}

        def fk(i):
            p = self.par[i]
            if p < 0:
                Rw[i], Pw[i] = rot, np.asarray(hips, float)
            else:
                Pw[i] = Pw[p] + Rw[p] @ (self.bind[i] - self.bind[p])
                Rw[i] = over[i] if i in over else Rw[p] @ (rot_axis((1, 0, 0), lean) if i == SN_SPINE else np.eye(3))

        for i in range(n):        # parents always precede children in this file
            fk(i)
        side = {"L": 1.0, "R": -1.0}
        for s, (th, sh, an, _) in SN_LEG.items():
            a, l1, l2 = Pw[th], *(np.linalg.norm(self.bind[j] - self.bind[k]) for j, k in ((sh, th), (an, sh)))
            ankle_target = np.asarray(feet[s], float) + rot @ np.array([0, 0.08, -0.04])
            knee, ankle = two_bone(a, l1, l2, ankle_target, rot @ np.array([0.25 * side[s], 0.3, 1.0]))
            over[th] = rot_between(self.bind[sh] - self.bind[th], knee - a)
            over[sh] = rot_between(self.bind[an] - self.bind[sh], ankle - knee)
            over[an] = np.eye(3)
        for s, (up, fo, ha) in SN_ARM.items():
            for i in range(n):
                fk(i)
            a, l1, l2 = Pw[up], *(np.linalg.norm(self.bind[j] - self.bind[k]) for j, k in ((fo, up), (ha, fo)))
            wrist_target = np.asarray(hands[s], float) + np.array([0.0, 0.03, -0.07])
            elbow, wrist = two_bone(a, l1, l2, wrist_target, np.array([0.6 * side[s], -1.0, -0.3]))
            over[up] = rot_between(self.bind[fo] - self.bind[up], elbow - a)
            over[fo] = rot_between(self.bind[ha] - self.bind[fo], wrist - elbow)
        for i in range(n):
            fk(i)
        return Rw, Pw

    def pose_clip(self, clip, frame, A, hands=None, feet=None, hand_rots=None):
        """Snake posed by a decoded game clip (tools/gani_tool.py). A = 4x4 from the clip's actor space (the 4WD's
        vehicle space for snapplv clips) into the bike's model space. hands / feet = {"L","R": xyz} override the clip's
        IK targets (bike space), e.g. the pack's hand points. Rig facts (recon note): the pelvis rotation tilts only
        the pelvis; the spine chain hangs on the root (with the pelvis rotation inherited the arms cannot reach the
        clip's own hand targets: 0.74-0.82 m vs 0.54 m arm length; on the root: 0.47 / 0.54)."""
        n = len(self.b)
        Ar, At = A[:3, :3], A[:3, 3]
        q = lambda ch: quat_mat(clip.sample(ch, frame))
        tp = lambda ch: Ar @ np.array(clip.sample(ch, frame)) + At
        Rroot = Ar @ q(0)
        hips = tp(1) + Rroot @ np.array(clip.sample(3, frame))
        Rw, Pw = [None] * n, [None] * n
        rot = {0: Rroot @ q(2), 1: Rroot @ q(4)}
        local = {2: 5, 3: 6, 4: 7, 5: 8, 9: 12, 8: 11, 12: 15, 15: 18, 19: 21}
        over = {}

        def fk():
            for i in range(n):
                p = self.par[i]
                if p < 0:
                    Rw[i], Pw[i] = rot[0], hips
                    continue
                Pw[i] = Pw[p] + Rw[p] @ (self.bind[i] - self.bind[p])
                if i in over:
                    Rw[i] = over[i]
                elif i in rot:
                    Rw[i] = rot[i]
                elif i in local:
                    Rw[i] = Rw[p] @ q(local[i])
                else:
                    Rw[i] = Rw[p]
        fk()
        side = {"L": 1.0, "R": -1.0}
        limbs = [("L", 13, 14, 15, 16, np.array([0.25, 0.3, 1.0])), ("R", 17, 18, 19, 19, np.array([-0.25, 0.3, 1.0])),
                 ("L", 6, 7, 8, 9, np.array([0.6, -1.0, -0.3])), ("R", 10, 11, 12, 13, np.array([-0.6, -1.0, -0.3]))]
        for s, a_, b_, c_, ch, pole in limbs:
            fk()
            leg = a_ in (13, 17)
            tgt = (feet if leg else hands)
            tgt = np.asarray(tgt[s], float) + (Rroot @ np.array([0, 0.08, -0.04]) if leg else 0) if tgt else tp(ch)
            l1 = np.linalg.norm(self.bind[b_] - self.bind[a_])
            l2 = np.linalg.norm(self.bind[c_] - self.bind[b_])
            mid, end = two_bone(Pw[a_], l1, l2, tgt, Rroot @ pole)
            over[a_] = rot_between(self.bind[b_] - self.bind[a_], mid - Pw[a_])
            over[b_] = rot_between(self.bind[c_] - self.bind[b_], end - mid)
        for s, hb in (("L", 8), ("R", 12)):   # hand orientation from the pack's hand points (vehicle space)
            if hand_rots and s in hand_rots:
                over[hb] = hand_rots[s]
        fk()
        return Rw, Pw

    def deformer(self, Rw, Pw):
        R = np.stack(Rw)
        P = np.stack(Pw)

        def deform(mesh, p, bones, w):
            acc = np.zeros_like(p)
            for k in range(4):
                idx = np.clip(bones[:, k], 0, len(R) - 1)
                acc += w[:, k:k + 1] * (np.einsum("nij,nj->ni", R[idx], p - self.bind[idx]) + P[idx])
            return acc
        return deform


def rider_targets(c: Fcnp, world: dict, mats_by_name: dict, goal: bool):
    """Hip position, seat rotation, hand and foot targets. goal=False: the game's estimate (car-pose feet);
    goal=True: feet on the pegs."""
    pts = {e["name"]: e for e in c.entries}

    def at(name):
        e = pts[name]
        p = np.r_[np.array(world[e["parent"]]) + np.array(e["pos"]), 1.0]
        return (mats_by_name.get(e["parent"], np.eye(4)) @ p)[:3]
    seat = at("CNP_ppos_b")
    rot = quat_mat(pts["CNP_ppos_b"]["rot"])
    hands = {"L": at("CNP_LHAND"), "R": at("CNP_RHAND")}
    if goal:
        return seat + np.array([0, HIP_ABOVE_SEAT, 0]), np.eye(3), 15.0, hands, PEGS
    feet = {"L": seat + rot @ CAR_FEET["L foot"], "R": seat + rot @ CAR_FEET["R foot"]}
    return seat + rot @ np.array([0, HIP_ABOVE_SEAT, 0]), rot, 0.0, hands, feet


MOTION = os.path.join(ROOT, "game_dumps", "motion", "Assets", "tpp", "pack", "player", "motion")
RESIDENT_MTAR = os.path.join(MOTION, "player2_resident_motion_fpk", "Assets", "tpp", "motion", "mtar", "player2",
                             "player2_resident.mtar")
HORSE_MTAR = os.path.join(MOTION, "player2_location_motion_fpk", "Assets", "tpp", "motion", "mtar", "player2",
                          "player2_horse.mtar")
_CLIPS: dict = {}


def game_clip(name: str):
    if name not in _CLIPS:
        import gani_tool as gt
        path = HORSE_MTAR if name.startswith("snakadsn") else RESIDENT_MTAR
        _CLIPS[name] = gt.Clip(gt.Mtar(path).clip(name)) if os.path.exists(path) else None
    return _CLIPS[name]


def rider_from_clip(rider: Rider, c: Fcnp, world: dict, mats_by_name: dict, mode: str, frame: float = 0.0):
    """mode 'game': the 4WD driving clip as the game plays it on our seat point (the clip is moved so the 4WD's seat
    point lands on ours and turned by our seat tilt), hands on the pack's hand points (T1: the hands follow them),
    feet from the clip (T1/T2: our foot points did nothing). mode 'horse': the horse idle pose, hips on the seat,
    feet where the clip puts them (stirrups). Returns (Rw, Pw) or None when the motion files are missing."""
    pts = {e["name"]: e for e in c.entries}

    def at(name):
        e = pts[name]
        p = np.r_[np.array(world[e["parent"]]) + np.array(e["pos"]), 1.0]
        return (mats_by_name.get(e["parent"], np.eye(4)) @ p)[:3]
    seat = at("CNP_ppos_b")
    hands = {"L": at("CNP_LHAND"), "R": at("CNP_RHAND")}
    A = np.eye(4)
    if mode == "game":
        clip = game_clip("snapplv_s_dve_lp")
        if clip is None:
            return None
        A[:3, :3] = quat_mat(pts["CNP_ppos_b"]["rot"])
        A[:3, 3] = seat - A[:3, :3] @ CAR_SEAT
    else:
        clip = game_clip("snakadsn_idl_4")
        if clip is None:
            return None
        hips0 = np.array(clip.sample(1, frame)) + np.array(clip.sample(3, frame))
        A[:3, 3] = seat + np.array([0, HIP_ABOVE_SEAT, 0]) - hips0
    hand_rots = {"L": quat_mat(pts["CNP_LHAND"]["rot"]), "R": quat_mat(pts["CNP_RHAND"]["rot"])}
    return rider.pose_clip(clip, frame, A, hands=hands, hand_rots=hand_rots)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("pack")
    ap.add_argument("--out")
    ap.add_argument("--no-rider", action="store_true")
    a = ap.parse_args()
    from PIL import Image, ImageDraw
    names = json.load(open(NAMES))
    f = Fmdl(os.path.join(a.pack, SCENES, "plv0_main0_def.fmdl"))
    c = Fcnp(os.path.join(a.pack, SCENES, "plv0_main0_def.fcnp"))
    bones = f.bones()
    world = {names.get("%x" % b["hash"], "#%x" % b["hash"]): b["world"] for b in bones}
    hax = handle_axis()
    tag = os.path.basename(os.path.normpath(a.pack))
    out = a.out or os.path.join(a.pack, f"{tag}_sim.png")

    rider = Rider() if os.path.exists(SNAKE) and not a.no_rider else None
    skin = (0.86, 0.70, 0.56)   # 0..1 like the renderer palette
    moving = [b["i"] for b in bones if names.get("%x" % b["hash"], "").startswith(
        ("SKL_11", "SKL_12", "SKL_13", "SKL_14", "SKL_001"))]

    def draw(view, steer, goal, title, size, frame, spin=0.0, dyf=0.0, dyr=0.0):
        mats = pose(bones, names, steer, spin, dyf, dyr, hax)
        byname = {names.get("%x" % b["hash"], "#%x" % b["hash"]): mats[b["i"]] for b in bones}
        extra = []
        if rider is not None:
            posed = rider_from_clip(rider, c, world, byname, goal) if goal in ("game", "horse") else None
            if posed is None:   # motion files missing: the older IK estimate
                hips, rot, lean, hands, feet = rider_targets(c, world, byname, goal is True)
                posed = rider.pose(hips, rot, lean, hands, feet)
            extra = [(rider.f, rider.deformer(*posed), skin)]
        return render(f, None, view, size=size, deform=deformer(mats), markers=cnp_markers(c, world, byname),
                      frame=frame, title=title, show_bones=False, highlight=moving, extra=extra)

    cols = [("steer right 25 (game pose)", -25, "game"), ("straight (game pose)", 0, "game"),
            ("steer left 25 (game pose)", 25, "game"), ("horse riding pose", 0, "horse"), ("GOAL: IK feet on pegs", 0, True)]
    views = [("top", (0, 90)), ("rider's view", (180, 35)), ("side", (90, 0))]
    sheet = Image.new("RGB", (420 * len(cols), 420 * len(views) + 30), (255, 255, 255))
    for r, (vname, view) in enumerate(views):
        img, frame = draw(view, 0, "game", "", 420, None)   # fixed framing per row
        for k, (label, steer, goal) in enumerate(cols):
            img, _ = draw(view, steer, goal, f"{label} - {vname}", 420, frame)
            sheet.paste(img, (k * 420, 30 + r * 420))
    ImageDraw.Draw(sheet).text((10, 8), f"{tag}: simulated in-game motion (HYPOTHESIS engine model). Snake (skin colour) "
                               "= the game's own 4WD driving clip (decoded) on our seat; horse = the game's horse idle clip; last = hand-made IK goal. Rings: red "
                               "hand targets, blue footpegs, green hips (seat point).", fill=(0, 0, 0))
    sheet.save(out)
    # steering sweep animation, rider's view
    frames, frame = [], None
    for s in list(range(-30, 31, 5)) + list(range(25, -30, -5)):
        img, fr = draw((200, 30), s, "game", f"{tag} steer {s:+d} deg", 480, frame, spin=s * 4)
        frame = frame or fr
        frames.append(img)
    gif = out.replace(".png", ".gif")
    frames[0].save(gif, save_all=True, append_images=frames[1:], duration=90, loop=0)
    print("wrote", out, "and", gif)


if __name__ == "__main__":
    main()
