"""ADR-0068 V0 (offline): how noisy per-pixel voxel rays are at an in-game budget, frame to frame, with no history.

Usage (repo root): python tools/vgi_v0_noise.py [--scenes 20261024_103702,...] [--rays 4,8,16]

For each ray count, the path tracer's voxel GI mode (REF_VOXGI=1, set v2) runs twice with different seeds (two frames, the
same converged lit grid), into captures/emu/ref_snap_<stamp>_ours/vg_noise_r<rays>_s<seed>/. Reported for the rays gather:
placed / level against the truth (as tools/vgi_v0.py), and the frame-to-frame change: share of pixels whose light changes by
more than 3 % between the two seeds, raw and after a 5 x 5 box (a stand-in for an edge-aware spatial filter, no history).
The surface cache (vg_cache) gets the same numbers for comparison (its own rays are world-space and accumulate over frames in
game; here both seeds rebuild it from scratch, so its change is an upper bound).
Gate (ADR-0068 stability rules): standing still, <= 1 % of the pixels change > 3 % between frames.
"""
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0], REPO]
import gi_sweep as gs  # noqa: E402
import ssgi_v2_s0 as s0  # noqa: E402
from rtgi_score import box, scores  # noqa: E402

EXE = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_ref", "ref_trace.exe")
SCENES = ARGS[ARGS.index("--scenes") + 1].split(",") if "--scenes" in ARGS else s0.MAIN
COUNTS = [int(x) for x in ARGS[ARGS.index("--rays") + 1].split(",")] if "--rays" in ARGS else [4, 8, 16]


def run(folder, rays, seed):
    name = "vg_noise_r%d_s%d" % (rays, seed)
    od = os.path.join(folder, name)
    if not os.path.exists(os.path.join(od, "vg_rays.bin")):
        env = dict(os.environ, REF_VOXGI="1", REF_VG_SIDERAYS="64")
        r = subprocess.run([EXE, folder, str(rays), "3", str(seed), name], cwd=REPO, env=env, capture_output=True, text=True)
        if "DONE_VOXGI" not in r.stdout:
            raise RuntimeError(r.stdout[-2000:] + r.stderr[-2000:])
    return od


def main():
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        if not os.path.exists(os.path.join(folder, "ref_out", "sky.bin")):
            continue
        d = gs.load(folder)
        tr, v = d["truth"], d["valid"]
        H, W = tr.shape[:2]
        print("== %s" % t)
        for n in COUNTS:
            out = {}
            for seed in (1, 2):
                od = run(folder, n, seed)
                for g in ("rays", "cache"):
                    out[(g, seed)] = np.fromfile(os.path.join(od, "vg_%s.bin" % g), np.float32).reshape(H, W, 3).astype(np.float64)
            for g in ("rays", "cache"):
                a, b = out[(g, 1)] @ s0.LUM, out[(g, 2)] @ s0.LUM
                ch = lambda x, y: np.abs(np.log2(np.maximum(x, 1e-6) / np.maximum(y, 1e-6)))[v]
                raw, filt = ch(a, b), ch(box(a, 5), box(b, 5))
                st = scores(tr, out[(g, 1)], v)
                print("   %-5s %3d rays: placed %5.1f %% level %.2f | frame to frame > 3 %%: raw %5.1f %%, after 5 x 5 %5.1f %%" % (
                    g, n, 100 * st["placed9"], st["level"], 100 * (2 ** raw - 1 > 0.03).mean(), 100 * (2 ** filt - 1 > 0.03).mean()))


if __name__ == "__main__":
    main()
