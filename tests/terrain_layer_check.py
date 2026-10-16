"""Offline check of the terrain layer lookup (ADR-0043 amendment 5, ground_prints.hlsl TerrainLayer).

Fox's terrain pixel shader writes, as the G-buffer material index, inMaterialIndicesTexture[dominant layer]. So if our
replica of the dominant-layer rule is right, table[our layer] must equal the G-buffer index at terrain pixels.
Inputs: the terrain export (tools/rdc_export_draws.py, MGSVCS_EMU_TAG=_terrain: textures of the terrain PS, its
cPSMaterial, the VS cVSObject) and a ground-input dump (tools/rdc_dump_ground_inputs.py: depth, object velocity,
G-buffer RT2, cPSScene at the camera-velocity draw). Both are game data in gitignored / scratch folders.

  python tests/terrain_layer_check.py <terrain export folder> <ground dump folder>
Prints the match rate on terrain pixels within 60 m and PASS when it is >= 98 % where Fox's class is not 19: rock and
cliff models also write class 19 over sand (they are not terrain; the shader keeps their class softness by exactly
this comparison).
"""

from __future__ import annotations

import os
import sys

import numpy as np


def load_tex(folder, tid, w, h, bpp=4):
    return np.fromfile(os.path.join(folder, "tex_%d_m0_s0.bin" % tid), dtype=np.uint8).reshape(h, w, bpp)


def scene_textures(folder):
    """id -> (fmt, w, h) from scene.txt, and the PS SRV slot -> id of the first terrain colour draw."""
    tex, slots, cbs = {}, {}, {}
    cur = None
    for line in open(os.path.join(folder, "scene.txt")):
        k = line.split()
        if not k:
            continue
        if k[0] == "TEX":
            tex[int(k[1])] = (int(k[2]), int(k[3]), int(k[4]))
        elif k[0] == "DRAW":
            cur = int(k[1])
        elif k[0] == "SRV" and k[1] == "PS" and cur is not None and not slots.get("eid"):
            slots.setdefault(cur, {})[int(k[2])] = int(k[3])
        elif k[0] == "CB" and cur is not None:
            cbs.setdefault(cur, {})[(k[1], int(k[2]))] = k[3]
    return tex, slots, cbs


def point_wrap(img, uv):
    h, w = img.shape[:2]
    x = np.floor(uv[..., 0] * w).astype(np.int64) % w
    y = np.floor(uv[..., 1] * h).astype(np.int64) % h
    return img[y, x].astype(np.float64) / 255.0


def linear_wrap(img, uv):
    h, w = img.shape[:2]
    fx = uv[..., 0] * w - 0.5
    fy = uv[..., 1] * h - 0.5
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.floor(fy).astype(np.int64)
    ax = (fx - x0)[..., None]
    ay = (fy - y0)[..., None]
    def at(x, y):
        return img[y % h, x % w].astype(np.float64) / 255.0
    top = at(x0, y0) * (1 - ax) + at(x0 + 1, y0) * ax
    bot = at(x0, y0 + 1) * (1 - ax) + at(x0 + 1, y0 + 1) * ax
    return top * (1 - ay) + bot * ay


def main():
    tdir, gdir = sys.argv[1], sys.argv[2]
    tex, slots, cbs = scene_textures(tdir)
    eid = next(e for e in sorted(slots) if 8 in slots[e])          # a colour draw (it binds the layer table, t8)
    s = slots[eid]
    def rgba(tid):
        fmt, w, h = tex[tid]
        a = load_tex(tdir, tid, w, h)
        return a[..., [2, 1, 0, 3]]                                # stored BGRA -> RGBA as the shader reads it
    tile, weight, select, table = rgba(s[4]), rgba(s[6]), rgba(s[7]), rgba(s[8])
    tm = np.fromfile(os.path.join(tdir, cbs[eid][("PS", 4)]), dtype=np.float32).reshape(-1, 4)
    vo = np.fromfile(os.path.join(tdir, cbs[eid][("VS", 5)]), dtype=np.float32).reshape(-1, 4)
    layer_class = table[0, :, 0].astype(np.int64)                 # R = class per layer
    print("layer -> class:", list(layer_class))

    # ground dump: world positions of every pixel (same as tests/ground_check.py)
    W, H = 1920, 1080
    for line in open(os.path.join(gdir, "meta.txt")):
        if line.startswith("albedo.u8"):
            W, H = (int(v) for v in line.split()[1].split("x"))
    raw = np.fromfile(os.path.join(gdir, "depth.raw"), dtype=np.uint8).reshape(H, W, 8)
    depth = raw[:, :, :4].copy().view(np.float32)[:, :, 0]
    obj = np.fromfile(os.path.join(gdir, "objvel.u8"), dtype=np.uint8).reshape(H, W, 4)
    mat = np.fromfile(os.path.join(gdir, "mat.u8"), dtype=np.uint8).reshape(H, W, 4)
    sc = np.fromfile(os.path.join(gdir, "scene.f32"), dtype=np.float32).reshape(30, 4)
    inv = sc[16:19]
    eye = inv[:, 3]
    pp, cco = sc[21], sc[28, :2]
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float64)
    ndc = np.stack([(xs + 0.5) / W * 2 - 1, 1 - (ys + 0.5) / H * 2], -1)
    with np.errstate(divide="ignore", invalid="ignore"):
        vz = pp[2] / (depth.astype(np.float64) - pp[3])
    v = np.concatenate([(ndc - cco) * pp[:2] * vz[..., None], vz[..., None]], -1)
    P = eye + np.einsum("ij,...j->...i", inv[:, :3].astype(np.float64), v)

    gidx = mat[:, :, 0].astype(np.int64)
    dyn = obj[:, :, 2] > 127
    near = (depth > 0) & (np.abs(P[..., 0] - eye[0]) < 60) & (np.abs(P[..., 2] - eye[2]) < 60)
    terrain = near & ~dyn & np.isin(gidx, np.unique(layer_class[layer_class > 0]))

    # TerrainLayer, vectorised
    xz = P[..., [0, 2]][terrain]
    p = (xz - vo[11, [0, 2]]) / vo[10, [0, 2]]
    snap = np.floor(p * tm[3, :2]) / tm[3, :2]
    t = np.floor(point_wrap(tile, snap)[:, :3] * 255.4)
    a = np.mod(p * tm[0, :2] * np.exp2(-t[:, 2:3]), 1.0) + t[:, :2]
    a = a * tm[0, 2:4] + tm[1, :2]
    ids = np.floor(point_wrap(select, p) * 255.4)
    w = np.floor(linear_wrap(weight, a) * 256.0)
    key = w + ids / 256.0
    best = key.max(axis=1)
    layer = np.round(np.mod(best, 1.0) * 256.0).astype(np.int64)
    pred = layer_class[np.clip(layer, 0, 15)]
    got = gidx[terrain]
    match = (pred == got).mean() if got.size else 0.0
    print("terrain pixels within 60 m: %d; our layer gives Fox's class at %.2f %%" % (got.size, 100 * match))
    vals, counts = np.unique(layer, return_counts=True)
    print("layers seen (layer:pixels):", ", ".join("%d:%d" % (v_, c) for v_, c in zip(vals, counts)))
    bad = pred != got
    if bad.any():
        pairs, pc = np.unique(np.stack([pred[bad], got[bad]], 1), axis=0, return_counts=True)
        print("mismatches (ours -> Fox's):", ", ".join("%d->%d x%d" % (a_[0], a_[1], c) for a_, c in zip(pairs, pc)))
    nb = got != 19
    m2 = (pred[nb] == got[nb]).mean() if nb.any() else 0.0
    print("where Fox's class is not 19 (rock models share it): %.3f %%" % (100 * m2))
    print("RESULT", "PASS" if m2 >= 0.98 else "FAIL")


if __name__ == "__main__":
    main()
