"""Leg pose preview for the motorcycle (plugin layer P2, analysis/motorcycle_recon.md "P2 legs").

Takes Snake's real bone uploads from a RenderDoc capture of the bike (analysis/frames/rdc_bike_rider_palettes_*.json,
made by the scratch RenderDoc script: every rider draw's cVSObject + VSBones), skins Snake's base body
(sna8_main0_def.fmdl = the body under the outfits; its meshes match 26 of the 41 rider draws) with them, places him on
the T9 bike in the bike's frame, and moves the leg bones by a two-bone IK (hip -> knee -> ankle, knee kept in its
current bending plane, foot keeps its animated orientation and is only carried) to:
  - pegs: both feet on the footpegs (riding)
  - stopped: left foot on the ground beside the bike, right foot on its peg
The same math is what the plugin will run on the leg slots of Snake's palettes at draw time.

Leg bones (sna8, same human skeleton for all outfits): left = 13 hip, 14 knee, 15 ankle, 16 toe; right = 17-20;
bone group 4 holds them at slots 2-5 / 6-9 (meshes 20-23, capture draws 1556-1590).

Usage: python tools/bike_legs.py [--out game_dumps/bike_build/legs_preview.png]
"""
from __future__ import annotations

import argparse
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmdl_tool import Fmdl, render  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CAPTURE = os.path.join(ROOT, "analysis", "frames", "rdc_bike_rider_palettes_bike_turn.json")
SNAKE = os.path.join(ROOT, "game_dumps", "snake", "Assets", "tpp", "pack", "player", "parts", "plparts_naked_fpk", "Assets", "tpp",
                     "chara", "sna", "Scenes", "sna8_main0_def.fmdl")
BIKE = os.path.join(ROOT, "game_dumps", "bike_build", "T9", "Assets", "tpp", "pack", "vehicle", "veh_rl_west_lv_fpk", "Assets", "tpp",
                    "mecha", "plv", "Scenes", "plv0_main0_def.fmdl")
BIKE_EID = 1712
LEGS = {"L": (13, 14, 15, 16), "R": (17, 18, 19, 20)}
# targets in the bike frame (+X left, +Y up, +Z forward, origin on the ground under the bike)
PEG = {"L": (0.275, 0.326, -0.202), "R": (-0.275, 0.326, -0.202)}   # the bike's own CNP_FOOTSTEP_L / R
ANKLE_ABOVE_PEG = np.array([0.0, 0.08, -0.07])   # ball of the foot on the peg: ankle a little above and behind it
GROUND_FOOT = {"L": (0.40, 0.09, 0.06)}          # stopped: left ankle 9 cm up, a little ahead of the peg (legs_helpers.png)
# 4th in-game test (human: "the left foot points up instead of down / neutral"): the foot kept the 4WD clip's pedal
# angle. The ankle -> toe direction is now turned to these (bike frame): on the peg toes forward, a bit down and out;
# on the ground forward and flat
TOE_DIR_PEG = {"L": (0.15, -0.30, 1.0), "R": (-0.15, -0.30, 1.0)}
TOE_DIR_GROUND = {"L": (0.20, -0.05, 1.0), "R": (-0.20, -0.05, 1.0)}


def mat4(m34):
    m = np.eye(4)
    m[:3, :] = np.asarray(m34, float).reshape(3, 4)
    return m


def rot_between(a, b):
    a, b = a / np.linalg.norm(a), b / np.linalg.norm(b)
    v, c = np.cross(a, b), float(np.dot(a, b))
    if np.linalg.norm(v) < 1e-8:
        return np.eye(3)
    k = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + k + k @ k * (1.0 / (1.0 + c))


def about(point, R):
    """4x4: rotate by R about point."""
    t = np.eye(4)
    t[:3, :3] = R
    t[:3, 3] = point - R @ point
    return t


def leg_ik(pal, slots, bind, target, toe_dir=None):
    """pal: dict slot -> 4x4 skin matrix (model space); slots = (hip, knee, ankle, toe) slot indices; bind = their bind
    positions; target = new ankle position. Returns the changed matrices."""
    M = {s: pal[s] for s in slots}
    H, K, A = (M[slots[i]] @ np.r_[bind[i], 1.0] for i in range(3))
    H, K, A = H[:3], K[:3], A[:3]
    l1, l2 = np.linalg.norm(K - H), np.linalg.norm(A - K)
    to = target - H
    d = np.clip(np.linalg.norm(to), abs(l1 - l2) + 1e-3, l1 + l2 - 1e-3)
    u = to / np.linalg.norm(to)
    pole = (K - H) - np.dot(K - H, u) * u
    pole = pole / np.linalg.norm(pole) if np.linalg.norm(pole) > 1e-6 else np.array([0, 0, 1.0])
    ca = (l1 * l1 + d * d - l2 * l2) / (2 * l1 * d)
    Kn = H + l1 * (ca * u + np.sqrt(max(0.0, 1 - ca * ca)) * pole)
    T1 = about(H, rot_between(K - H, Kn - H))
    A1 = (T1 @ np.r_[A, 1.0])[:3]
    Tn = H + u * d
    T2 = about(Kn, rot_between(A1 - Kn, Tn - Kn))
    carry = np.eye(4)
    carry[:3, 3] = Tn - A
    if toe_dir is not None:
        # foot: carried to the new ankle, then turned about it so ankle -> toe points along toe_dir (model space)
        Toe = (carry @ M[slots[3]] @ np.r_[bind[3], 1.0])[:3]
        carry = about(Tn, rot_between(Toe - Tn, np.asarray(toe_dir, float))) @ carry
    deltas = (T1, T2 @ T1, carry)   # thigh, shin, foot: helper bones on a segment get the same change
    return {slots[0]: T1 @ M[slots[0]], slots[1]: T2 @ T1 @ M[slots[1]], slots[2]: carry @ M[slots[2]],
            slots[3]: carry @ M[slots[3]]}, deltas


# helper bones (fmdl children of the leg chain that are not the chain itself, e.g. sna8 112 / 113 on the left thigh,
# 118 / 141 / 142 on the left shin; the trousers are skinned mostly to them): segment 0-2 = left thigh / shin / foot,
# 3-5 = right. First in-game test: the boots went down, the trousers stayed in the riding pose (helpers not moved).
SEGMENT_OF = {13: 0, 14: 1, 15: 2, 16: 2, 17: 3, 18: 4, 19: 5, 20: 5}


def helper_segments(f):
    bones = f.bones()
    out = {}
    for b in bones:
        if b["i"] in SEGMENT_OF:
            continue
        a = b["parent"]
        while a >= 0 and a not in SEGMENT_OF:
            a = bones[a]["parent"]
        if a >= 0:
            out[b["i"]] = SEGMENT_OF[a]
    return out


def emit_header(path: str) -> None:
    """src/plugin/mgsvcs_bike_legs.h: for every mesh of every player outfit (game_dumps/snake, all 43 plparts packs)
    that uses a leg bone: its index count and the palette slots of bones 13-20 in its bone group; plus the leg bind
    positions (one set for all 43 outfits, checked). Index counts two outfits use with different slots are left out."""
    import collections
    import glob
    leg = LEGS["L"] + LEGS["R"]
    entries, binds, models = collections.defaultdict(set), set(), []
    for p in sorted(glob.glob(os.path.join(ROOT, "game_dumps", "snake", "Assets", "tpp", "pack", "player", "parts", "*_fpk", "**",
                                           "Scenes", "*.fmdl"), recursive=True)):
        try:
            f = Fmdl(p)
            bones = f.bones()
        except Exception:
            continue
        if len(bones) < 21:
            continue
        pos = tuple(tuple(round(float(v), 3) for v in bones[b]["world"]) for b in leg)
        if not (abs(pos[0][0] + pos[4][0]) < 0.01 and pos[1][1] < pos[0][1]):
            continue
        models.append(os.path.basename(p))
        binds.add(pos)
        helpers = helper_segments(f)
        for m in f.meshes():
            g = f.bone_group(m["group"])
            hs = tuple((g.index(x), helpers[x], tuple(round(float(v), 3) for v in bones[x]["world"]), x) for x in g if x in helpers)
            if not (set(g) & set(leg)) and not hs:
                continue
            entries[m["n_idx"]].add((tuple(g.index(x) if x in g else -1 for x in leg), hs))
    assert len(binds) == 1, "leg bind positions differ between outfits"
    bind = next(iter(binds))
    # every variant kept (review 2026-10-15: dropping index counts two outfits use differently left the right-thigh
    # holster / pouch meshes 411 / 186 of the "Naked" outfit unmoved); the plugin tries each until its checks pass
    rows = sorted((k, var) for k, v in entries.items() for var in v)
    nh = max(len(var[1]) for _, var in rows)
    lines = ["// Generated by tools/bike_legs.py --emit-header (do not edit): Snake's leg meshes in all %d player outfit models" % len(models),
             "// (plparts packs). Per mesh index count (every mesh whose bone group holds a leg or leg-helper bone): palette",
             "// slots of bones 13-16 (left hip, knee, ankle, toe) and 17-20 (right) in its bone group (-1 = not in the group),",
             "// and its helper bones (children of the leg chain, e.g. the trousers' thigh / knee bones): slot + segment",
             "// (0-2 left thigh / shin / foot, 3-5 right). %d rows for %d index counts: a count two outfits use differently has"
             % (len(rows), len(entries)),
             "// one row per variant, the plugin tries them in order (leg bone lengths / helper positions decide).",
             "struct BikeLegMesh", "{", "    unsigned short idx;", "    signed char slot[8];", "    unsigned char nh;",
             "    signed char hslot[%d];" % nh, "    unsigned char hseg[%d];" % nh, "    float hbind[%d][3];" % nh,
             "    unsigned char hbone[%d];   // the helper's bone id (the plugin matches palettes by exact bone matrices)" % nh, "};",
             "static const BikeLegMesh kBikeLegMeshes[] = {"]
    for k, (sl, hs) in rows:
        hsl = [h[0] for h in hs] + [-1] * (nh - len(hs))
        hsg = [h[1] for h in hs] + [0] * (nh - len(hs))
        hb = [h[2] for h in hs] + [(0.0, 0.0, 0.0)] * (nh - len(hs))
        hid = [h[3] for h in hs] + [0] * (nh - len(hs))
        lines.append("    { %d, { %s }, %d, { %s }, { %s }, { %s }, { %s } }," % (k, ", ".join(str(x) for x in sl), len(hs),
                     ", ".join(str(x) for x in hsl), ", ".join(str(x) for x in hsg),
                     ", ".join("{ %.3ff, %.3ff, %.3ff }" % b for b in hb), ", ".join(str(x) for x in hid)))
    lines += ["};", "// bind (rest) positions of bones 13-20 in Snake's model space (pelvis origin), identical in every outfit",
              "static const float kBikeLegBind[8][3] = {"]
    for p in bind:
        lines.append("    { %.3ff, %.3ff, %.3ff }," % p)
    lines.append("};")
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    print("wrote", path, len(rows), "rows for", len(entries), "index counts from", len(models), "models")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "game_dumps", "bike_build", "legs_preview.png"))
    ap.add_argument("--emit-header", action="store_true", help="write src/plugin/mgsvcs_bike_legs.h and exit")
    a = ap.parse_args()
    if a.emit_header:
        emit_header(os.path.join(ROOT, "src", "plugin", "mgsvcs_bike_legs.h"))
        return
    from PIL import Image, ImageDraw
    cap = {x["eid"]: x for x in json.load(open(CAPTURE))["draws"]}
    snake, bike = Fmdl(SNAKE), Fmdl(BIKE)
    bind = {b["i"]: np.array(b["world"], float) for b in snake.bones()}
    # which capture draw (palette) belongs to each sna8 mesh: same index count, among the body's draws (1400+)
    mesh_eid = {}
    for mi, m in enumerate(snake.meshes()):
        for eid in sorted(cap):
            if 1400 <= eid < 1700 and cap[eid]["idx"] == m["n_idx"] and eid not in mesh_eid.values():
                mesh_eid[mi] = eid
                break
    Ws = mat4(np.array(cap[1556]["obj"]).reshape(13, 4)[4:7])
    Wb = mat4(np.array(cap[BIKE_EID]["obj"]).reshape(13, 4)[4:7])
    to_bike = np.linalg.inv(Wb) @ Ws          # Snake model space -> bike model space
    from_bike = np.linalg.inv(to_bike)
    grp4 = snake.bone_group(snake.meshes()[20]["group"])
    slots = {s: tuple(grp4.index(b) for b in LEGS[s]) for s in LEGS}
    base_pal = {s: mat4(np.array(cap[1556]["bones"][s * 12:(s + 1) * 12])) for s in range(32)}

    def targets(mode):
        out = {}
        for s in LEGS:
            if mode == "stopped" and s in GROUND_FOOT:
                tb = np.array(GROUND_FOOT[s])
            else:
                tb = np.array(PEG[s]) + ANKLE_ABOVE_PEG
            out[s] = (from_bike @ np.r_[tb, 1.0])[:3]
        return out

    helpers = helper_segments(snake)

    def palettes(mode, with_helpers=True):
        pals = {}
        deltas = {}
        for mi in sorted(mesh_eid, key=lambda k: mesh_eid[k]):   # draw order: the leg group comes before the pouches
            eid = mesh_eid[mi]
            pal = {s: mat4(np.array(cap[eid]["bones"][s * 12:(s + 1) * 12])) for s in range(32)}
            grp = snake.bone_group(snake.meshes()[mi]["group"])
            if mode != "game":
                if snake.meshes()[mi]["group"] == snake.meshes()[20]["group"]:
                    for k, (side, tgt) in enumerate(targets(mode).items()):
                        down = mode == "stopped" and side in GROUND_FOOT
                        tdir = from_bike[:3, :3] @ np.array(TOE_DIR_GROUND[side] if down else TOE_DIR_PEG[side], float)
                        changed, dl = leg_ik(pal, slots[side], [bind[b] for b in LEGS[side]], tgt, tdir)
                        pal.update(changed)
                        for j in range(3):
                            deltas[k * 3 + j] = dl[j]
                if with_helpers:
                    for b in grp:
                        if b in helpers and helpers[b] in deltas:
                            pal[grp.index(b)] = deltas[helpers[b]] @ pal[grp.index(b)]
            pals[mi] = pal
        return pals

    def deform_of(pals):
        meshes = snake.meshes()

        def deform(m, p, bones, w):
            mi = meshes.index(m) if m in meshes else next(i for i, x in enumerate(meshes) if x["i"] == m["i"])
            if mi not in pals:
                return np.zeros_like(p)              # parts not in this capture collapse to a point (invisible)
            grp = snake.bone_group(m["group"])
            pal = pals[mi]
            out = np.zeros_like(p)
            for k in range(4):
                for j, b in enumerate(bones[:, k]):
                    if w[j, k] <= 0 or b < 0:
                        continue
                    M = to_bike @ pal[grp.index(b)]
                    out[j] += w[j, k] * (M[:3, :3] @ p[j] + M[:3, 3])
            return out
        return deform

    views = [("side", (90, 0)), ("front", (0, 8)), ("three", (35, 20))]
    modes = [("game", "In game now (captured pose)"), ("pegs", "P2: feet on the pegs"), ("stopped", "P2 stopped: left foot down")]
    cell = 430
    sheet = Image.new("RGB", (cell * len(views), 40 + (cell + 24) * len(modes)), (250, 250, 247))
    dr = ImageDraw.Draw(sheet)
    dr.text((10, 10), "Snake's real captured pose (bike_turn.rdc) on the T9 bike, legs re-posed by the P2 IK. Red dots = footpegs "
                      "(the bike's CNP_FOOTSTEP points).", fill=(0, 0, 0))
    frame = None
    for r, (mode, label) in enumerate(modes):
        dfm = deform_of(palettes(mode))
        for c, (vname, view) in enumerate(views):
            markers = [("peg", PEG["L"], (220, 40, 40)), ("peg", PEG["R"], (220, 40, 40))]
            img, fr = render(bike, None, view, size=cell, show_bones=False, markers=markers, frame=None,
                             extra=[(snake, dfm, (0.35, 0.47, 0.67))], title="%s - %s" % (label, vname))
            sheet.paste(img, (c * cell, 40 + r * (cell + 24)))
    sheet.save(a.out)
    # numbers: where the ankles end up vs the pegs (bike frame)
    for mode, _ in modes:
        pals = palettes(mode)
        pal = pals[20]
        for s in LEGS:
            sl = slots[s]
            ank = (to_bike @ pal[sl[2]] @ np.r_[bind[LEGS[s][2]], 1.0])[:3]
            knee = (to_bike @ pal[sl[1]] @ np.r_[bind[LEGS[s][1]], 1.0])[:3]
            print("%-8s %s ankle (%.2f %.2f %.2f) knee (%.2f %.2f %.2f) peg (%.2f %.2f %.2f)" % (mode, s, *ank, *knee, *PEG[s]))
    print("wrote", a.out)


if __name__ == "__main__":
    main()
