"""Tiling check of the normal maps rdc_find_surfaces.py saved, and a picture of which shader family owns which pixels.

Tiling: a texture that repeats has its opposite edges continuous, so the step across the wrap (last column -> first,
last row -> first) is about as small as a step between neighbours inside. An unwrapped model texture (pieces of the
model laid out on one image) has unrelated content at its edges and gutters between pieces: the wrap step is several
times the inside step. ratio = wrap step / inside step, per axis; TILES when both ratios are below 2.
Normal channels: Fox stores x in A (BC3) or R (BC5 / BC1), y in G; the channel pair that varies is used.

Usage (scratch only, the inputs are game data):
  python -I tools\\surface_tiling.py <surf folder> <capture name>
Prints one line per saved normal map; writes <surf folder>/owners_<capture>.png (the albedo, tinted per family).
"""

import os
import sys

import numpy as np
from PIL import Image

PALETTE = [(230, 25, 75), (60, 180, 75), (255, 225, 25), (0, 130, 200), (245, 130, 48), (145, 30, 180),
           (70, 240, 240), (240, 50, 230), (210, 245, 60), (250, 190, 212), (0, 128, 128), (220, 190, 255)]


def tiling(path):
    a = np.asarray(Image.open(path).convert("RGBA"), np.float32) / 255.0
    r, g, al = a[..., 0], a[..., 1], a[..., 3]
    x = al if al.std() > r.std() else r
    xy = np.stack([x, g], -1)
    inside_x = np.abs(xy[:, 1:] - xy[:, :-1]).mean()
    inside_y = np.abs(xy[1:] - xy[:-1]).mean()
    wrap_x = np.abs(xy[:, 0] - xy[:, -1]).mean()
    wrap_y = np.abs(xy[0] - xy[-1]).mean()
    rx = wrap_x / max(inside_x, 1e-6)
    ry = wrap_y / max(inside_y, 1e-6)
    # flat texels (gutters / blank): no change to any neighbour
    d = np.zeros(xy.shape[:2], np.float32)
    d[:, 1:] = np.maximum(d[:, 1:], np.abs(xy[:, 1:] - xy[:, :-1]).max(-1))
    d[1:] = np.maximum(d[1:], np.abs(xy[1:] - xy[:-1]).max(-1))
    flat = (d < 0.75 / 255.0).mean()
    strength = np.abs(xy - 0.5).mean()   # how far the normals lean on average (0 = flat map)
    return a.shape[1], a.shape[0], rx, ry, flat, strength


def main(folder, cap):
    rows = []
    for f in sorted(os.listdir(folder)):
        if f.startswith(cap + "_f") and "_n" in f and f.endswith(".png"):
            w, h, rx, ry, flat, s = tiling(os.path.join(folder, f))
            verdict = "TILES" if rx < 2.0 and ry < 2.0 else ("tiles one way" if min(rx, ry) < 2.0 else "unwrapped")
            rows.append((f, w, h, rx, ry, flat, s, verdict))
            print("%-44s %4dx%-4d wrap/inside x %5.2f y %5.2f  flat %4.1f%%  lean %.3f  %s" % (
                f, w, h, rx, ry, 100 * flat, s, verdict))
    own = os.path.join(folder, "owner_%s.u16" % cap)
    rgba = os.path.join(folder, "rt0_%s.rgba" % cap)
    if os.path.exists(own) and os.path.exists(rgba):
        with open(own, "rb") as f:
            sw, sh = np.frombuffer(f.read(8), np.uint32)
            o = np.frombuffer(f.read(), np.uint16).reshape(sh, sw)
        with open(rgba, "rb") as f:
            W, H = np.frombuffer(f.read(8), np.uint32)
            im = np.frombuffer(f.read(), np.uint8).reshape(H, W, 4)[..., [2, 1, 0]].astype(np.float32)   # BGRA
        step = int(round(W / sw))
        im = im[::step, ::step][:sh, :sw]
        names = {}
        for line in open(os.path.join(folder, "owner_%s.txt" % cap), encoding="utf-8"):
            k, n = line.split(" ", 1)
            names[int(k)] = n.strip()
        ids, counts = np.unique(o[o != 0xFFFF], return_counts=True)
        top = ids[np.argsort(-counts)][:len(PALETTE)]
        col = im * 0.45
        for i, k in enumerate(top):
            col[o == k] = im[o == k] * 0.35 + np.array(PALETTE[i], np.float32) * 0.65
            print("colour %-3d %-44s %5.1f %%" % (i, names.get(int(k), "?"), 100.0 * (o == k).mean()))
        Image.fromarray(np.clip(col, 0, 255).astype(np.uint8)).save(os.path.join(folder, "owners_%s.png" % cap))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
