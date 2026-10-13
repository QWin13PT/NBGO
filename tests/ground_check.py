"""Offline check of the footprint inputs (ADR-0043) on one capture dumped by tools/rdc_dump_ground_inputs.py.

Re-does in numpy what ground_prints.hlsl's contact pass assumes, to verify the assumptions on a real frame:
  1. world positions from Fox's depth + cPSScene (same formula as the shader) are sane (ground flat-ish, eye above it);
  2. the ground test (G-buffer material index in the list, not moving) picks the ground, not the soldier or props;
  3. moving pixels (object velocity r = 1) near the ground sit at the feet: heights above a local ground estimate.
Writes ground_check.png (albedo with yellow = ground, red = moving, green = moving within the contact height of the
ground) next to the dump, prints statistics. The dump folder is a scratch folder (game frames never go in the repo).

  python tests/ground_check.py <dump folder> [materials=19,20,21,25,42] [contact=0.10]
"""

from __future__ import annotations

import os
import sys

import numpy as np


def main():
    d = sys.argv[1]
    mats = [19, 20, 21, 25, 42]
    contact = 0.10
    for a in sys.argv[2:]:
        if a.startswith("materials="):
            mats = [int(x) for x in a.split("=", 1)[1].split(",") if x]
        if a.startswith("contact="):
            contact = float(a.split("=", 1)[1])
    W, H = 1920, 1080
    for line in open(os.path.join(d, "meta.txt")):
        if line.startswith("albedo.u8"):
            W, H = (int(v) for v in line.split()[1].split("x"))
    raw = np.fromfile(os.path.join(d, "depth.raw"), dtype=np.uint8).reshape(H, W, 8)
    depth = raw[:, :, :4].copy().view(np.float32)[:, :, 0]
    obj = np.fromfile(os.path.join(d, "objvel.u8"), dtype=np.uint8).reshape(H, W, 4)
    mat = np.fromfile(os.path.join(d, "mat.u8"), dtype=np.uint8).reshape(H, W, 4)
    alb = np.fromfile(os.path.join(d, "albedo.u8"), dtype=np.uint8).reshape(H, W, 4)
    sc = np.fromfile(os.path.join(d, "scene.f32"), dtype=np.float32).reshape(30, 4)
    view = sc[8:11]
    eyepos = sc[20, :3]
    pp = sc[21]
    cco = sc[28, :2]

    # inverse-view rows: 16..18 at the camera-velocity draw, 8..10 in the lighting passes (same rule as the shader)
    if np.all(np.abs(sc[16:19, 3] - eyepos) < 0.05):
        inv, where = sc[16:19], "rows 16..18"
    elif np.all(np.abs(view[:, 3] - eyepos) < 0.05):
        inv, where = view, "rows 8..10"
    else:
        R, t = view[:, :3], view[:, 3]
        inv, where = np.concatenate([R.T, (-(R.T @ t))[:, None]], 1), "rigid inverse of rows 8..10"
    eye = inv[:, 3].copy()
    to_world = lambda v: np.einsum("ij,...j->...i", inv[:, :3], v)
    print("inverse view from %s; eye %s, m_eyepos %s" % (where, eye, eyepos))

    # BGRA8 storage: channel 2 = red. The shader samples .r through a B8G8R8A8_UNORM view.
    dyn = (obj[:, :, 2] > 127) & (depth > 0)
    # RT2 is (roughness, specularMap, materialIndex, translucent) through a BGRA view: stored bytes are B, G, R, A,
    # so the shader's .b (material index) is stored byte 0.
    idx = mat[:, :, 0]
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float32)
    ndc = np.stack([(xs + 0.5) / W * 2 - 1, 1 - (ys + 0.5) / H * 2], -1)
    with np.errstate(divide="ignore", invalid="ignore"):
        vz = pp[2] / (depth - pp[3])
    vxy = (ndc - cco) * pp[:2] * vz[..., None]
    v = np.concatenate([vxy, vz[..., None]], -1)
    P = eye + to_world(v)

    near = (depth > 0) & (np.abs(P[..., 0] - eye[0]) < 20) & (np.abs(P[..., 2] - eye[2]) < 20)
    ground = near & ~dyn & np.isin(idx, mats)
    print("pixels: %d valid, %d within 20 m; ground (materials %s) %d, moving %d" % (
        (depth > 0).sum(), near.sum(), mats, ground.sum(), (dyn & near).sum()))
    vals, counts = np.unique(idx[near & ~dyn], return_counts=True)
    top = sorted(zip(counts, vals), reverse=True)[:12]
    print("static material indices within 20 m (count:index):", ", ".join("%d:%d" % t for t in top))
    vals, counts = np.unique(idx[dyn], return_counts=True)
    print("moving material indices (count:index):", ", ".join("%d:%d" % t for t in sorted(zip(counts, vals), reverse=True)[:12]))

    if ground.sum() == 0:
        print("no ground pixels: nothing more to check")
        return
    print("ground y: median %.2f m, p5 %.2f, p95 %.2f; eye y %.2f" % (
        np.median(P[..., 1][ground]), np.percentile(P[..., 1][ground], 5), np.percentile(P[..., 1][ground], 95), eye[1]))

    # Local ground height at 0.5 m cells from the ground pixels (in game: the 2.5 cm cells seen free earlier)
    cs = 0.5
    gx = np.floor(P[..., 0][ground] / cs).astype(np.int64)
    gz = np.floor(P[..., 2][ground] / cs).astype(np.int64)
    gy = P[..., 1][ground]
    cells = {}
    for x, z, y in zip(gx, gz, gy):
        cells.setdefault((x, z), []).append(y)
    gh = {k: float(np.median(v)) for k, v in cells.items()}
    dpx = np.argwhere(dyn & near)
    hs = []
    contact_px = []
    for (yy, xx) in dpx:
        p = P[yy, xx]
        k0 = (int(np.floor(p[0] / cs)), int(np.floor(p[2] / cs)))
        best = None
        for ox in (-1, 0, 1):
            for oz in (-1, 0, 1):
                k = (k0[0] + ox, k0[1] + oz)
                if k in gh:
                    best = gh[k] if best is None else min(best, gh[k]) if abs(ox) + abs(oz) else gh[k]
        if best is None:
            continue
        h = p[1] - best
        hs.append(h)
        if -0.1 < h < contact:
            contact_px.append((yy, xx))
    hs = np.array(hs)
    if hs.size:
        print("moving pixels with a ground estimate: %d; height above ground p1 %.2f, p5 %.2f, median %.2f, p95 %.2f m" % (
            hs.size, np.percentile(hs, 1), np.percentile(hs, 5), np.median(hs), np.percentile(hs, 95)))
        print("moving pixels within the contact band (-0.10 .. %.2f m): %d" % (contact, len(contact_px)))
        if contact_px:
            cp = np.array(contact_px)
            print("contact band pixel box: x %d..%d, y %d..%d" % (cp[:, 1].min(), cp[:, 1].max(), cp[:, 0].min(), cp[:, 0].max()))

    img = alb[:, :, [2, 1, 0]].astype(np.float32) * 0.6
    img[ground] = img[ground] * 0.4 + np.array([255, 215, 25]) * 0.6
    img[dyn] = np.array([230, 30, 30])
    for (yy, xx) in contact_px:
        img[max(0, yy - 1):yy + 2, max(0, xx - 1):xx + 2] = np.array([40, 255, 40])
    out = os.path.join(d, "ground_check.png")
    try:
        from PIL import Image
        Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(out)
        print("wrote", out)
    except ImportError:
        np.save(out.replace(".png", ".npy"), img.astype(np.uint8))
        print("PIL missing: wrote .npy")


if __name__ == "__main__":
    main()
