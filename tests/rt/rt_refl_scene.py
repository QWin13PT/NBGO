"""RT stage R1 offline test scene: writes <folder>/ref_in/ in the reference-bundle format tests/rt/rt_proto.cpp reads (params.txt,
tris.bin, px_pos.bin, px_nrm.bin, px_gnrm.bin), for tests/rt/rt_refl_test_cs.hlsl.

A flat floor at y = 0 (the "water"), coloured blocks standing on it at 30-160 m, and one tall tower whose top is above the top
of the view (a screen-space reflection cannot show what is off screen; a ray can). Camera 1.7 m up, looking along +z, pitched
down 6 deg, 60 deg horizontal field of view, 640 x 360. The G-buffer per pixel = the nearest surface along the view ray
(position relative to the eye, its normal); sky pixels have position 0.

Usage: python tests/rt/rt_refl_scene.py <folder>
"""
import math
import os
import sys

import numpy as np

W, H = 640, 360
EYE = np.array([0.0, 1.7, 0.0])
PITCH = math.radians(-6.0)
TANX = math.tan(math.radians(30.0))
TANY = TANX * H / W

# boxes: (x0, x1, y1, z0, z1) on the floor (y0 = 0)
BOXES = [
    (-40.0, -25.0, 12.0, 60.0, 75.0),
    (-12.0, -4.0, 6.0, 30.0, 38.0),
    (6.0, 20.0, 18.0, 90.0, 104.0),
    (28.0, 45.0, 9.0, 45.0, 60.0),
    (55.0, 70.0, 25.0, 130.0, 145.0),
    (-5.0, 5.0, 60.0, 150.0, 160.0),   # the tall tower: its top is above the view
]


def box_tris(b):
    x0, x1, y1, z0, z1 = b
    y0 = 0.0
    v = np.array([[x, y, z] for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)])   # index = 4 ix + 2 iy + iz
    faces = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    tris = []
    for a, b2, c, d in faces:
        tris.append([v[a], v[b2], v[c]])
        tris.append([v[a], v[c], v[d]])
    return tris


def main():
    out = os.path.join(sys.argv[1], "ref_in")
    os.makedirs(out, exist_ok=True)
    tris = [[[-400.0, 0.0, -50.0], [400.0, 0.0, -50.0], [400.0, 0.0, 700.0]],
            [[-400.0, 0.0, -50.0], [400.0, 0.0, 700.0], [-400.0, 0.0, 700.0]]]   # the floor: primitives 0, 1
    for b in BOXES:
        tris += box_tris(b)   # 12 primitives each
    tris = np.array(tris, dtype=np.float64)
    # view rays
    ys, xs = np.mgrid[0:H, 0:W]
    cx = ((xs + 0.5) / W * 2.0 - 1.0) * TANX
    cy = (1.0 - (ys + 0.5) / H * 2.0) * TANY
    d = np.stack([cx, cy, np.ones_like(cx)], -1)
    cp, sp = math.cos(PITCH), math.sin(PITCH)
    d = np.stack([d[..., 0], d[..., 1] * cp + d[..., 2] * sp, -d[..., 1] * sp + d[..., 2] * cp], -1)
    d /= np.linalg.norm(d, axis=-1, keepdims=True)
    t_best = np.full((H, W), np.inf)
    n_best = np.zeros((H, W, 3))
    # floor
    with np.errstate(divide="ignore", invalid="ignore"):
        tf = -EYE[1] / d[..., 1]
    ok = (d[..., 1] < 0) & (tf > 0)
    t_best = np.where(ok, tf, t_best)
    n_best[ok] = [0.0, 1.0, 0.0]
    # boxes (slab test, normal of the entry face)
    for x0, x1, y1, z0, z1 in BOXES:
        lo = np.array([x0, 0.0, z0])
        hi = np.array([x1, y1, z1])
        with np.errstate(divide="ignore", invalid="ignore"):
            t1 = (lo - EYE) / d
            t2 = (hi - EYE) / d
        tmin = np.minimum(t1, t2)
        tmax = np.maximum(t1, t2)
        tn = tmin.max(-1)
        tx = tmax.min(-1)
        hit = (tn <= tx) & (tn > 0) & (tn < t_best)
        axis = tmin.argmax(-1)
        for a in range(3):
            m = hit & (axis == a)
            nn = np.zeros(3)
            nn[a] = 1.0
            n_best[m] = np.where(d[m][:, a:a + 1] > 0, -nn, nn)
        t_best = np.where(hit, tn, t_best)
    sky = ~np.isfinite(t_best)
    pos = np.where(sky[..., None], 0.0, d * np.where(sky, 0.0, t_best)[..., None])
    n_best[sky] = [0.0, 1.0, 0.0]
    (tris - EYE).astype(np.float32).tofile(os.path.join(out, "tris.bin"))
    pos.astype(np.float32).tofile(os.path.join(out, "px_pos.bin"))
    n_best.astype(np.float32).tofile(os.path.join(out, "px_nrm.bin"))
    n_best.astype(np.float32).tofile(os.path.join(out, "px_gnrm.bin"))
    with open(os.path.join(out, "params.txt"), "w") as f:
        f.write("ntri %d\ntrace_size %d %d\nsky_sh %s\n" % (len(tris), W, H, " ".join(["0"] * 27)))
    print("wrote %s: %d triangles, %dx%d pixels, %.1f %% sky" % (out, len(tris), W, H, 100.0 * sky.mean()))


if __name__ == "__main__":
    main()
