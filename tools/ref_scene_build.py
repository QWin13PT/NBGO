"""World-space triangles from a reference-scene export (ADR-0040 R1).

    python tools/ref_scene_build.py captures/emu/ref_sky_sun_clear_day

Reads geom.bin (post-VS clip positions of every depth-writing mesh draw), maps each draw's vertices back to world
space with the inverse of that draw's own cVSScene rows 0..3 (projection x view; G-buffer, sun cascades and lamp
shadow maps each have their own), removes duplicates (the same mesh drawn into the G-buffer and 1-4 cascades), and
writes tris.npy (N,3,3 float32 world), tri_cat.npy (0 G-buffer, 1 sun shadow, 2 other shadow), tri_eid.npy.

Self-check (the R1 gate): every G-buffer vertex that lands on screen must lie at or behind Fox's final depth at that
pixel (reversed-Z: stored >= vertex). The violation rate is printed; a wrong transform gives ~50 %.
"""

from __future__ import annotations

import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ref_io import Scene  # noqa: E402

CAT = {"G": 0, "S": 1, "O": 2}


def strip_to_list(idx):
    tris = []
    for i in range(len(idx) - 2):
        a, b, c = idx[i], idx[i + 1], idx[i + 2]
        tris.append((a, b, c) if i % 2 == 0 else (b, a, c))
    return np.array(tris, np.int64).reshape(-1)


def build(folder):
    s = Scene(folder)
    main_depth = s.srv("COMBINE", 11)
    try:
        sun_atlas = s.srv("SUN", 3)   # plugin snapshots do not copy the shadow atlas: categories only, not needed
    except (KeyError, TypeError):
        sun_atlas = -1
    geom = open(os.path.join(folder, "geom.bin"), "rb")
    all_t, all_c, all_e, all_a = [], [], [], []
    # pixel shaders that cut out alpha (tools/rdc_ps_alpha_flags.py): leaf cards, grass, fences
    cutout = set()
    flags = os.path.join(folder, "ps_flags.txt")
    if os.path.exists(flags):
        for line in open(flags):
            f = line.split()
            if f and f[0] == "PS" and f[2] == "1":
                cutout.add(f[1])
    else:
        print("no ps_flags.txt: alpha-cut-out triangles count as solid")
    bad_w = 0
    for g in s.geom:
        geom.seek(g["voff"])
        vb = np.frombuffer(geom.read(g["vbytes"]), np.uint8)
        nv = g["vbytes"] // g["stride"]
        if nv == 0:
            continue
        pos = np.ndarray((nv, 4), np.float32, vb, 0, (g["stride"], 4)).astype(np.float64)
        if g["ioff"] >= 0:
            geom.seek(g["ioff"])
            ib = geom.read(g["nidx"] * g["istride"])
            idx = np.frombuffer(ib, np.uint16 if g["istride"] == 2 else np.uint32).astype(np.int64)
            idx = idx + g["base"]
        else:
            idx = np.arange(g["nidx"], dtype=np.int64)
        if g["topo"].startswith("TriangleStrip"):
            idx = strip_to_list(idx)
        idx = idx[: len(idx) // 3 * 3]
        ok = (idx >= 0) & (idx < nv)
        idx = idx.reshape(-1, 3)[ok.reshape(-1, 3).all(1)]
        if len(idx) == 0:
            continue
        m = s.cb_raw(g["cb"])[0:4].astype(np.float64)  # clip = m @ (world, 1)
        try:
            inv = np.linalg.inv(m)
        except np.linalg.LinAlgError:
            continue
        wh = pos @ inv.T
        w = wh[:, 3:4]
        # clip w ~ 0: vertices a VS parks at w = 0 (culled grass / fade-out) or on the camera plane; their world position
        # explodes to ~1e11 m and spans giant false triangles across the scene (sky_sun_low_day: 1599 of them)
        good = np.abs(pos[:, 3]) > 1e-3
        bad_w += int((~good).sum())
        world = np.where(good[:, None], wh[:, :3] / np.where(good[:, None], w, 1.0), np.nan)
        tri = world[idx]  # (n,3,3)
        keep = np.isfinite(tri).all((1, 2)) & (np.abs(tri) < 2e4).all((1, 2))  # the maps lie within +-5 km
        keep &= np.linalg.norm(tri[:, [1, 2, 0]] - tri, axis=2).max(1) < 2000.0
        e1 = tri[:, 1] - tri[:, 0]
        e2 = tri[:, 2] - tri[:, 0]
        area = np.linalg.norm(np.cross(e1, e2), axis=1)
        keep &= area > 1e-8
        tri = tri[keep]
        all_t.append(tri.astype(np.float32))
        cat_g = 0 if g["dsv"] == main_depth else (1 if g["dsv"] == sun_atlas else 2)
        all_c.append(np.full(len(tri), cat_g, np.uint8))
        all_e.append(np.full(len(tri), g["eid"], np.int32))
        all_a.append(np.full(len(tri), 1 if g["ps"] in cutout else 0, np.uint8))
    tris = np.concatenate(all_t)
    cat = np.concatenate(all_c)
    eid = np.concatenate(all_e)
    alpha = np.concatenate(all_a)
    n_raw = len(tris)
    # de-duplicate: vertices on a 1 cm grid, order-independent key; G-buffer copies win (cat 0 sorts first)
    q = np.round(tris.astype(np.float64) * 100.0).astype(np.int64)
    qs = np.sort(q.view([("x", np.int64), ("y", np.int64), ("z", np.int64)]).reshape(-1, 3), axis=1)
    key = np.ascontiguousarray(qs).view(np.uint8).reshape(len(q), -1)
    pri = np.argsort(cat, kind="stable")
    _, first = np.unique(key[pri], axis=0, return_index=True)
    sel = np.sort(pri[first])
    tris, cat, eid, alpha = tris[sel], cat[sel], eid[sel], alpha[sel]
    np.save(os.path.join(folder, "tris.npy"), tris)
    np.save(os.path.join(folder, "tri_cat.npy"), cat)
    np.save(os.path.join(folder, "tri_eid.npy"), eid)
    np.save(os.path.join(folder, "tri_alpha.npy"), alpha)
    print("alpha cut-out triangles: %d of %d (%d cut-out pixel shaders)" % (alpha.sum(), len(alpha), len(cutout)))
    lo, hi = tris.reshape(-1, 3).min(0), tris.reshape(-1, 3).max(0)
    print("draws %d, triangles raw %d -> unique %d (G %d, sun shadow %d, other %d), w~0 vertices %d" % (
        len(set(g["eid"] for g in s.geom)), n_raw, len(tris), (cat == 0).sum(), (cat == 1).sum(), (cat == 2).sum(), bad_w))
    print("bounds min %s max %s" % (np.round(lo, 1), np.round(hi, 1)))
    check_depth(s, tris[cat == 0])
    return s, tris, cat


def check_depth(s, tris):
    ce = s.event("COMBINE")
    sc = s.cb(ce, "cPSScene").astype(np.float64)
    depth = s.srv_texture(ce, 11)[..., 0]
    h, w = depth.shape
    print("eye (cPSScene[20]) %s" % np.round(sc[20, :3], 2))
    v = tris.reshape(-1, 3).astype(np.float64)
    clip = np.c_[v, np.ones(len(v))] @ sc[0:4].T
    front = clip[:, 3] > 1e-4
    ndc = clip[front, :3] / clip[front, 3:4]
    px = ((ndc[:, 0] * 0.5 + 0.5) * w).astype(np.int64)
    py = ((0.5 - ndc[:, 1] * 0.5) * h).astype(np.int64)
    on = (px >= 0) & (px < w) & (py >= 0) & (py < h) & (ndc[:, 2] > 0) & (ndc[:, 2] <= 1)
    vz = ndc[on, 2]
    # nearest surface within the 3x3 neighbourhood: vertices on silhouettes round to the background pixel
    pad = np.pad(depth, 1, mode="edge")
    near = np.max([pad[j:j + h, i:i + w] for j in range(3) for i in range(3)], axis=0)
    dz = near[py[on], px[on]]
    # reversed-Z: the stored depth is the nearest surface, so stored >= vertex depth (small tolerance)
    viol = vz > dz * 1.002 + 1e-6
    close = np.abs(vz - dz) <= np.maximum(dz * 0.002, 1e-6)
    print("depth check: %d G-buffer vertices on screen, %.2f %% in front of Fox's depth (should be ~0), "
          "%.1f %% on it (gate: < 1 %%)" % (on.sum(), 100.0 * viol.mean() if on.any() else -1, 100.0 * close.mean() if on.any() else -1))


if __name__ == "__main__":
    build(sys.argv[1] if len(sys.argv) > 1 else os.path.join("captures", "emu", "ref_sky_sun_clear_day"))
