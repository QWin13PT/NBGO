"""Score the near-field traced ambient (voxel band) against the offline reference (ADR-0040 U2c).

    python tools/nf_compare.py snap_20261011_214946_unified [more ...] [--game]

Per snapshot (needs ref_run.py output and tests/emu/run_nf_emu.bat output, or --game to score the game's own saved output):
  R      our factor on Fox's ambient   (voxel_nf_cs u1.rgb)      vs ideal R = (reference sky + bounce) / Fox's sky(N)
  T      sky the cones see             (u0.a, cone-weighted)      vs the reference's sky visibility (cosine-weighted rays)
  H      bounce the cones bring back   (u0.rgb / sky(N))          vs reference bounce / sky(N)
Only pixels inside the voxel band (u1.a fade > 0.5). Medians per distance band, and an overall "R error" = median |log2|.
"""

from __future__ import annotations

import argparse
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from ref_io import Scene  # noqa: E402

EMU = os.path.join(os.path.dirname(HERE), "captures", "emu")
LUM = np.array([0.2125, 0.7154, 0.0721])


def load_outputs(d, s, game):
    vx = {int(l.split()[1]): int(l.split()[2]) for l in open(os.path.join(d, "scene.txt")) if l.startswith("VXOUT")}
    if game:
        return s.texture(vx[0]), s.texture(vx[1])
    hw, hh = s.tex[vx[1]][1], s.tex[vx[1]][2]
    rd = lambda n: np.fromfile(os.path.join(d, "nf_emu_%s.bin" % n), np.float16).astype(np.float32).reshape(hh, hw, 4)
    return rd("B"), rd("R")


def score(name, game=False, quiet=False):
    d = os.path.join(EMU, "ref_" + name)
    s = Scene(d)
    ri = os.path.join(d, "ref_in")
    valid = np.load(os.path.join(ri, "valid.npy"))
    sh = valid.shape
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    skyn = np.load(os.path.join(ri, "fox_sky_n.npy")) @ LUM
    sky = np.fromfile(os.path.join(d, "ref_out", "sky.bin"), np.float32).reshape(*sh, 3) @ LUM
    bnc = np.fromfile(os.path.join(d, "ref_out", "bounce.bin"), np.float32).reshape(*sh, 3) @ LUM
    vis = np.fromfile(os.path.join(d, "ref_out", "vis.bin"), np.float32).reshape(*sh, 3)[..., 0]
    B, R = load_outputs(d, s, game)
    h, w = min(sh[0], R.shape[0]), min(sh[1], R.shape[1])
    sl = (slice(0, h), slice(0, w))
    ours_R = R[sl][..., :3] @ LUM
    fade = R[sl][..., 3]
    T = B[sl][..., 3]
    H = (B[sl][..., :3] @ LUM) / np.maximum(skyn[sl], 1e-6)
    ideal = (sky[sl] + bnc[sl]) / np.maximum(skyn[sl], 1e-6)
    m0 = valid[sl] & (fade > 0.5) & (skyn[sl] > 1e-4) & np.isfinite(ours_R) & (ideal > 1e-3) & (ours_R > 1e-3)
    out = {}
    if not quiet:
        print("== %s (%s)" % (name, "game output" if game else "emulator"))
        print("  band      pixels   ideal R   our R   ratio    sky seen ref / ours   bounce ref / ours")
    for lo, hi in ((0, 10), (10, 40), (40, 1e9)):
        m = m0 & (dist[sl] >= lo) & (dist[sl] < hi)
        if m.sum() < 200:
            continue
        med = lambda a: float(np.median(a[m]))
        r = med(ours_R / ideal)
        out[lo] = r
        if not quiet:
            print("  %3.0f-%-4s %8d   %6.2f   %6.2f   %5.2f      %5.2f / %5.2f        %5.2f / %5.2f" % (
                lo, "inf" if hi > 1e8 else "%.0f" % hi, m.sum(), med(ideal), med(ours_R), r, med(vis[sl]), med(T),
                med(bnc[sl] / np.maximum(skyn[sl], 1e-6)), med(H)))
    err = float(np.median(np.abs(np.log2(ours_R[m0] / ideal[m0])))) if m0.any() else float("nan")
    out["err"] = err
    if not quiet:
        print("  R error (median |log2|, 0 = perfect): %.3f   (ratio %.2f median)" % (err, float(np.median((ours_R / ideal)[m0]))))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snaps", nargs="+")
    ap.add_argument("--game", action="store_true")
    a = ap.parse_args()
    for n in a.snaps:
        score(n, a.game)


if __name__ == "__main__":
    main()
