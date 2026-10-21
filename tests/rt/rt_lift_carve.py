"""Relief lift check (2026-10-20): a snapshot's ray-pass inputs with the ground carved as 3D ground relief does.

[ground] relief = 1 moves the visible ground along its normal by a height from Fox's normal maps: centred (relief_balance 1),
+-5 cm typical, clamped at relief_max 0.10 m, full up to relief_near 10 m, gone at relief_far 25 m. The ray pass keeps
Fox's flat triangles. This writes, next to tests/rt/rtgi2_ingame_prep.py's files in ref_in:
  ig_pos_carved.bin    ig_pos.bin with every up-facing pixel nearer than 25 m moved by a bump field of that size (two
                       octaves of value noise, 0.4 m and 0.12 m cells, on world x / z)
  ig_nrm_carved.bin    the geometric normals rebuilt from those points as rt_prep_cs.hlsl does from the depth (per axis
                       the side with the smaller step); the shading normals kept (the relief does not tilt Fox's normal map)
  ig_carved_mask.npy   pixels moved below the flat ground by more than 1 cm
for (cmd):
    set MGSVCS_IG_POS=ig_pos_carved.bin& set MGSVCS_IG_NRM=ig_nrm_carved.bin& rtgi2_ingame.exe <folder> <cso> carved 64
    ... and set MGSVCS_IG_LIFT=0.13 for the lifted run (tag lifted)

    python tests/rt/rt_lift_carve.py captures/emu/ref_snap_<time>_ours
"""
import os
import sys

import numpy as np


def oct_decode(e):
    n = np.concatenate([e, (1.0 - np.abs(e[..., :1]) - np.abs(e[..., 1:2]))], -1)
    neg = n[..., 2] < 0
    xy = (1.0 - np.abs(n[..., [1, 0]])) * np.where(n[..., :2] >= 0, 1.0, -1.0)
    n[..., :2] = np.where(neg[..., None], xy, n[..., :2])
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)


def oct_encode(n):
    n = n / np.maximum(np.abs(n).sum(-1, keepdims=True), 1e-12)
    e = n[..., :2].copy()
    neg = n[..., 2] < 0
    e2 = (1.0 - np.abs(n[..., [1, 0]])) * np.where(n[..., :2] >= 0, 1.0, -1.0)
    e[neg] = e2[neg]
    return e


def value_noise(x, z, cell):
    gx, gz = np.floor(x / cell), np.floor(z / cell)
    fx, fz = x / cell - gx, z / cell - gz
    h = lambda i, j: (np.sin(i * 127.1 + j * 311.7) * 43758.5453) % 1.0
    sx, sz = fx * fx * (3 - 2 * fx), fz * fz * (3 - 2 * fz)
    a, b = h(gx, gz), h(gx + 1, gz)
    c, d = h(gx, gz + 1), h(gx + 1, gz + 1)
    return (a + (b - a) * sx) * (1 - sz) + (c + (d - c) * sx) * sz


def main():
    folder = sys.argv[1]
    ri = os.path.join(folder, "ref_in")
    W, H, pitch = [int(v) for v in open(os.path.join(ri, "ig_params.txt")).readline().split()[1:4]]
    eye = None
    for line in open(os.path.join(ri, "ig_params.txt")):
        if line.startswith("eye"):
            eye = np.array([float(v) for v in line.split()[1:4]])
    pos = np.fromfile(os.path.join(ri, "ig_pos.bin"), np.float32).reshape(H + 1, pitch, 4).copy()
    nrm = np.fromfile(os.path.join(ri, "ig_nrm.bin"), np.float32).reshape(H, pitch, 4).copy()
    gn = oct_decode(nrm[..., 2:].astype(np.float64))
    p = pos[:H].astype(np.float64)
    dist = p[..., 3]
    wx, wz = p[..., 0] + eye[0], p[..., 2] + eye[2]
    fade = np.clip((25.0 - dist) / 15.0, 0.0, 1.0)
    ground = (dist > 0) & (gn[..., 1] > 0.6)
    h = 0.06 * (2.0 * value_noise(wx, wz, 0.4) - 1.0) + 0.03 * (2.0 * value_noise(wx + 7.3, wz - 3.1, 0.12) - 1.0)
    h = np.clip(h, -0.1, 0.1) * fade * ground
    p[..., :3] += gn * h[..., None]
    pos[:H, :, :3] = p[..., :3].astype(np.float32)
    pos.tofile(os.path.join(ri, "ig_pos_carved.bin"))
    # geometric normals from the carved points, as rt_prep_cs.hlsl from the depth: per axis the side with the smaller step
    q = p[..., :3]
    d = p[..., 3]

    def side(axis):
        fwd = np.roll(q, -1, axis) - q
        bwd = q - np.roll(q, 1, axis)
        df = np.abs(np.roll(d, -1, axis) - d)
        db = np.abs(d - np.roll(d, 1, axis))
        return np.where((df < db)[..., None], fwd, bwd)

    g = np.cross(side(1), side(0))
    g /= np.maximum(np.linalg.norm(g, axis=-1, keepdims=True), 1e-12)
    g = np.where(((g * q).sum(-1) > 0)[..., None], -g, g)   # facing the camera (positions are eye-relative)
    # pixels next to unmoved ones (grass, stones, the 25 m edge) take a step across two surfaces: keep their own normal there
    moved = (np.abs(h) > 1e-4) & (d > 0) & ((g * gn).sum(-1) > np.cos(np.radians(75.0)))
    nrm[..., 2:][moved] = oct_encode(g[moved]).astype(np.float32)
    nrm.tofile(os.path.join(ri, "ig_nrm_carved.bin"))
    tilt = np.degrees(np.arccos(np.clip((g * gn).sum(-1), -1, 1)))[moved]
    mask = (h < -0.01)[:, :W]
    np.save(os.path.join(ri, "ig_carved_mask.npy"), mask)
    print("%s: %.1f %% of the pixels carved below the flat ground by > 1 cm (deepest %.1f cm), %.1f %% moved; "
          "geometric normals tilted by %.0f deg median, %.0f deg 90th" % (
              folder, 100.0 * mask.mean(), -100.0 * h.min(), 100.0 * moved[:, :W].mean(), np.median(tilt),
              np.percentile(tilt, 90)))


if __name__ == "__main__":
    main()
