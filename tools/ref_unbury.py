"""The path-traced truth without its buried pixels (ADR-0058 round 4, analysis/rtgi_v3_design.md section 9).

    python tools/ref_unbury.py <prepared snapshot folder> [more] [--spp 256] [--bounces 3]

The mod's ground relief (tessellation) draws the ground lower than the triangles the rays see. A pixel drawn there starts its
rays under the flat ground: they hit its underside at once, and the reference tracer (tests/ref/ref_trace.cpp) reads it dark.
That was 12-30 % of the pixels of the fire, dusk and cloudy snapshots (VERIFIED: a camera ray meets a solid surface 1-100 cm in
front of them). Here:

1. tests/rt/rtgi3_offline.exe MGSVCS_G3_DBGDEPTH=1: per pixel, how far in front of it the camera ray meets the ray scene (no
   leaf cards); buried = more than 1 cm + 0.2 % of the distance, within 1 m. Writes ref_in/buried.npy. (The covers: drawn
   geometry over the fire scene's relief ground, the shadow pass's copies in the shed and at dusk.)
2. ref_in/buried_mask.bin: those pixels as bytes.
3. The tracer on those pixels only, with REF_UNBURY=1 (a pixel's first ray segment goes on past a back face within 25 cm + 2 %
   of the distance, as round 3's probe rays do), both seeds as the original (1, 2), into ref_out_ub / ref_out_ub_s2. (Moving
   the pixels onto the surface in front instead lit the shed's open drawer: the rays see it closed, in its shadow-pass copy.)
4. ref_out_unburied / ref_out_unburied_s2 = the original truth, those pixels replaced. The original ref_out stays as it was.

tools/rtgi3_compare.py scores against ref_out_unburied when it exists.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = os.environ.get("TEMP", ROOT)
RT3 = os.path.join(TMP, "mgsvcs_rtgi3", "rtgi3_offline.exe")
REF = os.path.join(TMP, "mgsvcs_ref", "ref_trace.exe")
FILES = ("sun.bin", "sky.bin", "bounce.bin", "lamps.bin", "vis.bin")


def dims(folder):
    W, H, pitch = [int(v) for v in open(os.path.join(folder, "ref_in", "ig_params.txt")).readline().split()[1:4]]
    return W, H, pitch


def buried(folder):
    W, H, _ = dims(folder)
    env = dict(os.environ, MGSVCS_G3_DBGDEPTH="1", MGSVCS_G3_ROUND="3")
    r = subprocess.run([RT3, folder, os.path.dirname(RT3), "ub", "1"], env=env, capture_output=True, text=True)
    if "DONE_RTGI3_OFFLINE" not in r.stdout:
        sys.exit("depth pass failed: %s" % (r.stdout + r.stderr)[-800:])
    p = os.path.join(folder, "dbgdepth_ub.bin")
    d = np.fromfile(p, np.float32).reshape(H, W, 4)
    os.remove(p)
    surf = d[..., 2] > 0
    mask = surf & (d[..., 3] > 0.005) & (d[..., 0] > 0.01 + 0.002 * d[..., 2])
    np.save(os.path.join(folder, "ref_in", "buried.npy"), mask)
    return mask, d[..., 0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--spp", type=int, default=256)
    ap.add_argument("--bounces", type=int, default=3)
    a = ap.parse_args()
    for folder in a.folders:
        folder = folder.rstrip("/\\")
        W, H, _ = dims(folder)
        mask, front = buried(folder)
        mask.astype(np.uint8).tofile(os.path.join(folder, "ref_in", "buried_mask.bin"))
        print("%s: %.1f %% of the pixels buried, median %.3f m under" % (os.path.basename(folder), 100 * mask.mean(),
                                                                          float(np.median(front[mask])) if mask.any() else 0.0))
        env = dict(os.environ, REF_UNBURY="1", REF_MASK="buried_mask.bin")
        for seed, part, orig, out in ((1, "ref_out_ub", "ref_out", "ref_out_unburied"),
                                      (2, "ref_out_ub_s2", "ref_out_s2", "ref_out_unburied_s2")):
            if not os.path.exists(os.path.join(folder, orig, "bounce.bin")):
                continue
            r = subprocess.run([REF, folder, str(a.spp), str(a.bounces), str(seed), part], env=env, capture_output=True,
                               text=True)
            if "DONE_REF_TRACE" not in r.stdout:
                sys.exit("ref_trace failed: %s" % (r.stdout + r.stderr)[-800:])
            os.makedirs(os.path.join(folder, out), exist_ok=True)
            for f in FILES:
                o = np.fromfile(os.path.join(folder, orig, f), np.float32).reshape(H, W, 3)
                n = np.fromfile(os.path.join(folder, part, f), np.float32).reshape(H, W, 3)
                np.where(mask[..., None], n, o).astype(np.float32).tofile(os.path.join(folder, out, f))
            shutil.rmtree(os.path.join(folder, part))
            print("  seed %d -> %s" % (seed, out))


if __name__ == "__main__":
    main()
