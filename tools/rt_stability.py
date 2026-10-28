"""Stability check for the ray-traced light (ADR-0056 step 0, 2026-10-21): how much of the result changes when nothing in the
world changed, only what a camera move, a zoom or the game's culling changes. The 2026-10-21 far-shadow fixes were all found by
the human in game, one at a time, because every offline score so far was single-frame accuracy; this measures the other half.

    python tools/rt_stability.py captures/emu/ref_snap_<time>_ours [--vb ig_vb.bin] [--no-gi] [--out <md file>]

Needs the folder prepared (tools/ref_scene_build.py + ref_prepare.py, tests/rt/rtgi_prep.py, tests/rt/rtgi2_ingame_prep.py), the
harness %TEMP%/mgsvcs_rtgi2/rtgi2_ingame.exe and the game's shaders in dist/mgsvcs_shaders.

Perturbations of the same frame (the world is identical in all of them):
  shuffle   the triangle order shuffled: what a different draw order / culling order does to anything keyed by triangle index
  keys      E moved 1-2 cm (MGSVCS_IG_EOFF): every world-position key re-sampled, as the sampled points move with the camera
  churn     2 % of the triangles removed at random: culling / level-of-detail differences between two views
Results, per distance band, as the share of traced pixels that change visibly:
  far sun   the game's R2a settings (4 rays, leaf share 0.5, bone-weighted casters), fixed leaves off and on: |change| > 0.25
  RTGI v2   the ambient the game's resolve would make (tests/rt/rtgi2_ingame_score.py): relative change > 25 %, and between the
            last two frames of a still view (flicker at rest)
Gate (ADR-0056): <= 0.5 % of pixels in every band and perturbation.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(os.environ.get("TEMP", ROOT), "mgsvcs_rtgi2", "rtgi2_ingame.exe")
CSO = os.path.join(ROOT, "dist", "mgsvcs_shaders")
BANDS = ((0, 50), (50, 100), (100, 200), (200, 400), (400, 1e9))


def run(folder, tag, env_extra, frames=None):
    env = dict(os.environ)
    env.update(env_extra)
    args = [EXE, folder, CSO, tag] + ([str(frames)] if frames else [])
    r = subprocess.run(args, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("harness failed (%s): %s" % (tag, (r.stdout + r.stderr)[-400:]))


def ntri(folder):
    for line in open(os.path.join(folder, "ref_in", "ig_params.txt")):
        if line.startswith("ntri"):
            return int(line.split()[1])
    return int(open(os.path.join(folder, "ref_in", "ig_params.txt")).read().split("ntri")[1].split()[0])


def make_variants(folder, vb_name):
    ri = os.path.join(folder, "ref_in")
    n = ntri(folder)
    vb = np.fromfile(os.path.join(ri, vb_name), np.float32).reshape(-1, 3, 4)
    tri = vb[:n]
    rng = np.random.default_rng(20261021)
    shuf = vb.copy()
    shuf[:n] = tri[rng.permutation(n)]
    shuf.tofile(os.path.join(ri, "stab_shuffle.bin"))
    keep = rng.random(n) >= 0.02
    churn = np.zeros_like(vb)   # same count (the harness reads params.txt's), removed triangles = zero-area, flag 0
    churn[: keep.sum()] = tri[keep]
    churn.tofile(os.path.join(ri, "stab_churn.bin"))


def band_table(d, maps, changed):
    rows = []
    for name, a, b in maps:
        cells = []
        for lo, hi in BANDS:
            m = (d >= lo) & (d < hi) & np.isfinite(a) & np.isfinite(b) & (a >= 0) & (b >= 0)
            cells.append("%.2f" % (100.0 * changed(a[m], b[m]).mean()) if m.sum() > 100 else "-")
        rows.append("| %s | %s |" % (name, " | ".join(cells)))
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--vb", default="ig_vb.bin")
    ap.add_argument("--no-gi", action="store_true")
    ap.add_argument("--no-sun", action="store_true")
    ap.add_argument("--out")
    a = ap.parse_args()
    folder = a.folder
    ri = os.path.join(folder, "ref_in")
    W, H, pitch = [int(v) for v in open(os.path.join(ri, "ig_params.txt")).readline().split()[1:4]]
    d = np.fromfile(os.path.join(ri, "gi_pos.bin"), np.float32).reshape(H, W, 4)[..., 3]
    make_variants(folder, a.vb)
    base = {"MGSVCS_IG_VB": a.vb}
    pert = {"shuffle": {"MGSVCS_IG_VB": "stab_shuffle.bin"}, "keys": {"MGSVCS_IG_EOFF": "0.013 0.007 0.021"},
            "churn": {"MGSVCS_IG_VB": "stab_churn.bin"}}
    lines = ["Stability `%s` (%s, %d x %d traced): share of traced pixels that change visibly, by distance (m)." % (
        os.path.basename(folder.rstrip("/\\")), a.vb, W, H), "",
        "| result, perturbation | " + " | ".join("%d-%s" % (lo, "" if hi > 1e8 else int(hi)) for lo, hi in BANDS) + " |",
        "|---|" + "---|" * len(BANDS)]
    # far sun, the game's R2a settings, fixed leaves off / on
    sun = {"MGSVCS_IG_SUN": "4", "MGSVCS_IG_SUNLEAF": "0.5", "MGSVCS_IG_SUNSKIN": "1"}
    for fixed in (() if a.no_sun else (False, True)):
        extra = dict(sun)
        if fixed:
            extra["MGSVCS_IG_SUNFIXED"] = "1"
        label = "far sun, fixed leaves %s" % ("on" if fixed else "off")
        run(folder, "stab_b", {**base, **extra})
        b0 = np.fromfile(os.path.join(folder, "rtsun_stab_b.bin"), np.float32).reshape(H, W)
        maps = []
        for pname, penv in pert.items():
            run(folder, "stab_p", {**base, **extra, **penv})
            p = np.fromfile(os.path.join(folder, "rtsun_stab_p.bin"), np.float32).reshape(H, W)
            maps.append(("%s, %s" % (label, pname), b0, p))
        lines += band_table(d, maps, lambda x, y: np.abs(x - y) > 0.25)
    if not a.no_gi:
        score = os.path.join(ROOT, "tests", "rt", "rtgi2_ingame_score.py")

        def gi(tag, env_extra):
            run(folder, tag, env_extra)
            subprocess.run([sys.executable, score, folder, tag], check=True, capture_output=True)
            g = np.fromfile(os.path.join(folder, "rtgi_%s_g2.bin" % tag), np.float32).reshape(H, W, 4)
            gb = np.fromfile(os.path.join(folder, "rtgi_%s_b_g2.bin" % tag), np.float32).reshape(H, W, 4)
            lum = lambda x: np.where(x[..., 3] > 0, x[..., :3] @ np.array([0.2126, 0.7152, 0.0722]), np.nan)
            return lum(g), lum(gb)

        gset = {"MGSVCS_IG_LEAF": "0.6", "MGSVCS_IG_STEADY": "1", "MGSVCS_IG_STRICT": "1"}   # the game's rtgi2_leaf / _steady / _strict
        rel = lambda x, y: np.abs(x - y) / np.maximum(np.maximum(x, y), 1e-4) > 0.25
        # leaves by the triangle's index (as before 2026-10-22) and by where they are ([lighting] rt_leaf_fixed)
        for lf in (False, True):
            gb = {**base, **gset, **({"MGSVCS_IG_LEAFFIXED": "1"} if lf else {})}
            tagl = "RTGI v2, leaves %s" % ("fixed" if lf else "by index")
            g0, g0b = gi("stab_gi_b", gb)
            maps = [("%s, still view (last two frames)" % tagl, g0, g0b)]
            for pname, penv in pert.items():
                gp, _ = gi("stab_gi_p", {**gb, **penv})
                maps.append(("%s, %s" % (tagl, pname), g0, gp))
            lines += band_table(d, maps, rel)
    lines += ["", "Gate (ADR-0056): <= 0.5 % in every band and perturbation."]
    text = "\n".join(lines)
    print(text)
    if a.out:
        with open(a.out, "a", encoding="utf-8") as f:
            f.write(text + "\n\n")


if __name__ == "__main__":
    main()
