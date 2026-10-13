"""Score the hardware ray-traced sky light (tests/rt/rt_proto.cpp) against the offline reference (ADR-0042).

    python tools/rt_compare.py snap_20261011_214946_unified [--radius 3]

Both are the same quantity (sky light seen through the frame's triangles, bounce 0): rt_sky.bin (few rays per pixel, GPU)
vs ref_out/sky.bin (64+ rays, CPU). Prints bias (median ratio), error (median |log2|) raw and after an edge-aware spatial
blur (no history: depth + normal weights over a (2r+1)^2 window), and the per-pixel noise.
"""

from __future__ import annotations

import argparse
import os

import numpy as np

EMU = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "captures", "emu")
LUM = np.array([0.2125, 0.7154, 0.0721])


def edge_blur(img, dist, nrm, valid, r):
    acc = np.zeros_like(img)
    wsum = np.zeros(img.shape[:2])
    h, w = img.shape[:2]
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            ys = slice(max(0, dy), h + min(0, dy))
            yd = slice(max(0, -dy), h + min(0, -dy))
            xs = slice(max(0, dx), w + min(0, dx))
            xd = slice(max(0, -dx), w + min(0, -dx))
            wd = np.exp(-np.abs(dist[ys, xs] - dist[yd, xd]) / np.maximum(0.02 * dist[yd, xd], 0.05))
            wn = np.clip((nrm[ys, xs] * nrm[yd, xd]).sum(-1), 0, 1) ** 8
            wgt = wd * wn * valid[ys, xs] * np.exp(-(dx * dx + dy * dy) / (2.0 * (r * 0.6 + 0.5) ** 2))
            acc[yd, xd] += img[ys, xs] * wgt[..., None]
            wsum[yd, xd] += wgt
    return acc / np.maximum(wsum, 1e-6)[..., None]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snap")
    ap.add_argument("--radius", type=int, default=3)
    a = ap.parse_args()
    d = os.path.join(EMU, "ref_" + a.snap)
    ri = os.path.join(d, "ref_in")
    v = np.load(os.path.join(ri, "valid.npy"))
    sh = v.shape
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    nrm = np.load(os.path.join(ri, "px_nrm.npy"))
    ref = np.fromfile(os.path.join(d, "ref_out", "sky.bin"), np.float32).reshape(*sh, 3)
    rt = np.fromfile(os.path.join(d, "rt_sky.bin"), np.float32).reshape(*sh, 4)[..., :3]
    blur = edge_blur(rt, dist, nrm, v.astype(np.float32), a.radius)
    for label, img in (("raw", rt), ("spatial blur r=%d" % a.radius, blur)):
        lr, lo = ref @ LUM, img @ LUM
        m = v & (lr > 1e-4) & (lo > 1e-4)
        lg = np.log2(lo[m] / lr[m])
        print("%-18s bias (median ratio) %.3f   error (median |log2|) %.3f   within +-25 %%: %.0f %%" % (
            label, 2 ** np.median(lg), np.median(np.abs(lg)), 100 * (np.abs(lg) < np.log2(1.25)).mean()))
    np.save(os.path.join(d, "rt_sky_blur.npy"), blur)


if __name__ == "__main__":
    main()
