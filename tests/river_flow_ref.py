"""Numpy reference for the river v3 steady flow (ADR-0037), mirroring src/shaders/custom/river_sim_cs.hlsl.

It runs the same passes on the same inputs as the GPU test (tests/river_gpu_test.cpp):
  obs (depth -> props above the terrain), prep (bed, obstacle state, geometry, authored flow with reach slope),
  div (rhs of the projection), K red-black SOR sweeps, vel (bank taper, wake, Froude, Bernoulli)
and either renders the result or compares it with a GPU dump.

Real inputs come from RenderDoc exports (captures/emu/..., gitignored, never committed):
  python tests/river_flow_ref.py prepare            # builds captures/emu/river_real/ (river map, depth, scene cb)
  python tests/river_flow_ref.py render             # numpy result as PNG in captures/results/
  python tests/river_flow_ref.py check <gpu_dump>   # compare a GPU dump (see river_gpu_test.cpp) with the reference

Window space: arrays are indexed by the cell offset from the window origin (lo = cameraCell - 128); the GPU stores
texel = worldCell & 255, which is `np.roll(window_array, lo & 255)` along each axis.
"""

from __future__ import annotations

import argparse
import os
import re
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
from terrain_height import Terrain  # noqa: E402

RN = 256
DIRS = [(-1, 0), (1, 0), (0, -1), (0, 1)]   # L R B T on (x, z)

TERRAIN_DIR = os.path.join(ROOT, "captures", "emu", "river_africa_walking_terrain")
RIVER_DIR = os.path.join(ROOT, "captures", "emu", "river_africa_walking_river")
REAL_DIR = os.path.join(ROOT, "captures", "emu", "river_real")

DEFAULT_PARAMS = dict(
    cell=0.5, gravity=9.81, min_depth=0.08, omega=1.6, kappa=0.004,
    obs_min=0.30, obs_top=3.0, bern_scale=4.0, bank_taper=1.0,
    wake=0.8, speed_cap=4.0, persist=3600.0,
)


# --------------------------------------------------------------------------------------------- inputs
def stamp(tile_x, tile_z):
    return 1.0 + float((tile_x + 2048) * 4096 + (tile_z + 2048))


def read_scene_cb(path):
    cb = np.frombuffer(open(path, "rb").read(), dtype="<f4").reshape(-1, 4).astype(np.float64)
    view, proj, pp = cb[8:11], cb[4:8], cb[21]
    t = view[:, 3]
    eye = -(view[0, :3] * t[0] + view[1, :3] * t[1] + view[2, :3] * t[2])
    return dict(view=view[:, :3], proj=proj, pp=pp, eye=eye)


def rasterize_river_map(cam_cell, cell=0.5, flow=(0.0, 1.0), speed=1.0):
    """River meshes of the capture -> the 256x256 world-anchored river map (xy flow, z tile stamp, w surface)."""
    vb = open(os.path.join(RIVER_DIR, "buf_2689.bin"), "rb").read()
    ib = np.frombuffer(open(os.path.join(RIVER_DIR, "buf_3528.bin"), "rb").read(), dtype="<u2")
    txt = open(os.path.join(RIVER_DIR, "scene.txt")).read()
    lo = (cam_cell[0] - RN // 2, cam_cell[1] - RN // 2)
    rmap = np.zeros((RN, RN, 4), np.float32)
    for blk in txt.split("\nEND\n"):
        m = re.search(r"^DRAW (\d+) (\d+) (\d+) (-?\d+)", blk, re.M)
        v = re.search(r"^VB 0 (\d+) (\d+) (\d+)", blk, re.M)
        ps = re.search(r"^SHADER PS (\w+)", blk, re.M)
        if not (m and v and ps) or ps.group(1) != "ac5ca67fc05aac36":
            continue
        cnt, start, base = int(m.group(2)), int(m.group(3)), int(m.group(4))
        stride, voff = int(v.group(2)), int(v.group(3))
        idx = ib[start:start + cnt].astype(np.int64) + base
        nv = int(idx.max()) + 1
        arr = np.frombuffer(vb, dtype=np.uint8, offset=voff, count=nv * stride).reshape(nv, stride)
        pos = arr[:, 0:12].copy().view("<f4").reshape(-1, 3).astype(np.float64)
        for tri in idx.reshape(-1, 3):
            p = pos[tri]
            n = np.cross(p[1] - p[0], p[2] - p[0])
            nl = np.linalg.norm(n)
            if nl < 1e-9 or abs(n[1]) / nl < 0.6:
                continue   # steep: waterfalls keep their own look (the flow-map pass drops them too)
            gx = p[:, 0] / cell - lo[0]
            gz = p[:, 2] / cell - lo[1]
            x0, x1 = max(int(np.floor(gx.min())), 0), min(int(np.ceil(gx.max())), RN - 1)
            z0, z1 = max(int(np.floor(gz.min())), 0), min(int(np.ceil(gz.max())), RN - 1)
            if x0 > x1 or z0 > z1:
                continue
            X, Z = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(z0, z1 + 1) + 0.5)
            d = (gz[1] - gz[2]) * (gx[0] - gx[2]) + (gx[2] - gx[1]) * (gz[0] - gz[2])
            if abs(d) < 1e-9:
                continue
            l0 = ((gz[1] - gz[2]) * (X - gx[2]) + (gx[2] - gx[1]) * (Z - gz[2])) / d
            l1 = ((gz[2] - gz[0]) * (X - gx[2]) + (gx[0] - gx[2]) * (Z - gz[2])) / d
            l2 = 1 - l0 - l1
            ins = (l0 >= 0) & (l1 >= 0) & (l2 >= 0)
            y = l0 * p[0, 1] + l1 * p[1, 1] + l2 * p[2, 1]
            zz, xx = np.nonzero(ins)
            for a, b in zip(zz, xx):
                c = (lo[0] + x0 + b, lo[1] + z0 + a)               # world cell
                tile = (c[0] // RN, c[1] // RN)
                tx, tz = c[0] & (RN - 1), c[1] & (RN - 1)
                rmap[tz, tx] = (flow[0] * speed, flow[1] * speed, stamp(*tile), y[a, b])
    return rmap


def prepare():
    os.makedirs(REAL_DIR, exist_ok=True)
    scene = read_scene_cb(os.path.join(RIVER_DIR, "cb_14773_VS_2.bin"))
    cam_cell = (int(np.floor(scene["eye"][0] / 0.5)), int(np.floor(scene["eye"][2] / 0.5)))
    rmap = rasterize_river_map(cam_cell)
    print("river map: %d texels covered" % int((rmap[..., 2] > 0).sum()))
    rmap.tofile(os.path.join(REAL_DIR, "river_map.f32"))
    raw = np.frombuffer(open(os.path.join(RIVER_DIR, "tex_2257_m0_s0.bin"), "rb").read(), dtype="<u4").reshape(540, 960, 2)
    raw[..., 0].view("<f4").astype("<f4").tofile(os.path.join(REAL_DIR, "depth.f32"))
    open(os.path.join(REAL_DIR, "scene_cb.bin"), "wb").write(open(os.path.join(RIVER_DIR, "cb_14773_VS_2.bin"), "rb").read())
    open(os.path.join(REAL_DIR, "info.txt"), "w").write("depth 960 540\ncam_cell %d %d\n" % cam_cell)
    print("wrote", REAL_DIR)


# --------------------------------------------------------------------------------------------- reference
def shift_to_window(a, lo):
    """texel array -> window array (inverse of np.roll(window, lo & 255))."""
    return np.roll(np.roll(a, -(lo[1] & (RN - 1)), axis=0), -(lo[0] & (RN - 1)), axis=1)


def to_texels(w, lo):
    return np.roll(np.roll(w, lo[1] & (RN - 1), axis=0), lo[0] & (RN - 1), axis=1)


def reference(terrain: Terrain, scene, rmap_tex, depth, P, iters):
    cell = P["cell"]
    g = P["gravity"]
    eye = scene["eye"]
    cam = (int(np.floor(eye[0] / cell)), int(np.floor(eye[2] / cell)))
    lo = (cam[0] - RN // 2, cam[1] - RN // 2)
    # window arrays, index [z, x]
    wz, wx = np.mgrid[0:RN, 0:RN]
    cx, cz = lo[0] + wx, lo[1] + wz
    X, Z = (cx + 0.5) * cell, (cz + 0.5) * cell
    bed = terrain.height(X, Z)

    def river_at(ccx, ccz):
        tx, tz = ccx & (RN - 1), ccz & (RN - 1)
        f = rmap_tex[tz, tx].astype(np.float64)
        tile_x, tile_z = np.floor(ccx / RN).astype(np.int64), np.floor(ccz / RN).astype(np.int64)
        ok = np.abs(f[..., 2] - (1.0 + (tile_x + 2048) * 4096.0 + (tile_z + 2048))) < 0.5
        return np.where(ok, f[..., 0], 0.0), np.where(ok, f[..., 1], 0.0), ok.astype(np.float64), np.where(ok, f[..., 3], 0.0)

    fx, fz, valid, Hs = river_at(cx, cz)

    # --- obstacles from the depth buffer (obs_main): one thread per 2x2 pixels, pixel (2i+1, 2j+1)
    h, w = depth.shape
    iy, ix = np.mgrid[0:h // 2 + 1, 0:w // 2 + 1]
    py, px = 2 * iy + 1, 2 * ix + 1
    sel = (py < h) & (px < w)
    py, px = py[sel], px[sel]
    d = depth[py, px].astype(np.float64)
    okd = (d > 0) & (d < 1)
    py, px, d = py[okd], px[okd], d[okd]
    vz = scene["pp"][2] / (d - scene["pp"][3])
    ndc_x = (px + 0.5) / w * 2 - 1
    ndc_y = 1 - (py + 0.5) / h * 2
    v = np.stack([ndc_x * vz / scene["proj"][0, 0], ndc_y * vz / scene["proj"][1, 1], vz], -1)
    wp = eye + v @ scene["view"]
    ccx, ccz = np.floor(wp[:, 0] / cell).astype(np.int64), np.floor(wp[:, 2] / cell).astype(np.int64)
    inw = (ccx >= lo[0]) & (ccx < lo[0] + RN) & (ccz >= lo[1]) & (ccz < lo[1] + RN)
    wp, ccx, ccz = wp[inw], ccx[inw], ccz[inw]
    rvx, rvz, rvv, rvh = river_at(ccx, ccz)
    riv = rvv > 0.5
    wp, ccx, ccz, rvh = wp[riv], ccx[riv], ccz[riv], rvh[riv]
    above = wp[:, 1] - terrain.height(wp[:, 0], wp[:, 2])
    obs_max = np.zeros((RN, RN), np.uint32)
    prop = (above > P["obs_min"]) & (wp[:, 1] < rvh + P["obs_top"])
    enc = np.clip((wp[:, 1] + 3000.0) * 256.0, 2.0, 4294967040.0).astype(np.uint32)
    np.maximum.at(obs_max, (ccz[prop] - lo[1], ccx[prop] - lo[0]), enc[prop])
    clear = (~prop) & (above <= P["obs_min"])   # not a prop: the ground (or a rock bed) is what the camera sees
    np.maximum.at(obs_max, (ccz[clear] - lo[1], ccx[clear] - lo[0]), np.uint32(1))

    # --- prep (first frame: every cell counts as wrapped, so the obstacle state starts empty)
    os_top = np.full((RN, RN), -1e9)
    hit = obs_max >= 2
    os_top[hit] = obs_max[hit] / 256.0 - 3000.0
    os_top[obs_max == 1] = -1e9
    kind = np.zeros((RN, RN))
    H = np.zeros((RN, RN))
    u0x, u0z = np.zeros((RN, RN)), np.zeros((RN, RN))
    river = valid > 0.5
    is_bank = river & (bed > Hs - 0.03)
    is_obs = river & ~is_bank & (os_top > Hs - 0.03)
    is_water = river & ~is_bank & ~is_obs
    kind[is_obs], kind[is_bank], kind[is_water] = 3.0, 2.0, 1.0
    H[is_water] = (Hs - np.maximum(bed, os_top))[is_water]
    # authored flow smoothed over 3 x 3 cells
    fs_x, fs_z, fn = np.zeros((RN, RN)), np.zeros((RN, RN)), np.zeros((RN, RN))
    for j in (-1, 0, 1):
        for i in (-1, 0, 1):
            nx, nz, nv, _ = river_at(cx + i, cz + j)
            fs_x += nx * nv
            fs_z += nz * nv
            fn += nv
    inside = river
    u0x = np.where(inside & (fn > 0), fs_x / np.maximum(fn, 1), 0.0)
    u0z = np.where(inside & (fn > 0), fs_z / np.maximum(fn, 1), 0.0)
    sp = np.hypot(u0x, u0z)
    dx_, dz_ = u0x / np.maximum(sp, 1e-9), u0z / np.maximum(sp, 1e-9)
    slope = (terrain.height(X - dx_ * 4.0, Z - dz_ * 4.0) - terrain.height(X + dx_ * 4.0, Z + dz_ * 4.0)) / 8.0
    mult = np.clip(np.sqrt(np.maximum(slope, 0.0) / 0.01), 1.0, 2.5)
    apply = is_water & (sp > 1e-3)
    u0x = np.where(apply, u0x * mult, np.where(river, u0x, 0.0))
    u0z = np.where(apply, u0z * mult, np.where(river, u0z, 0.0))
    fl = H > 0

    # --- div: open faces, discharge q* = H * u0
    def shifted(a, dxs, dzs, fill):
        out = np.full_like(a, fill)
        zs = slice(max(dzs, 0), RN + min(dzs, 0))
        zd = slice(max(-dzs, 0), RN + min(-dzs, 0))
        xs = slice(max(dxs, 0), RN + min(dxs, 0))
        xd = slice(max(-dxs, 0), RN + min(-dxs, 0))
        out[zd, xd] = a[zs, xs]
        return out

    qx0, qz0 = H * u0x, H * u0z
    qf = []
    opens = []
    for k, (dxs, dzs) in enumerate(DIRS):
        inwin = shifted(np.ones((RN, RN)), dxs, dzs, 0.0) > 0
        Hn = shifted(H, dxs, dzs, 0.0)
        qxn = shifted(qx0, dxs, dzs, 0.0)
        qzn = shifted(qz0, dxs, dzs, 0.0)
        op = np.where(inwin, fl & (Hn > 0), fl)
        qc = qx0 if k < 2 else qz0
        qn = qxn if k < 2 else qzn
        q = np.where(inwin, 0.5 * (qc + qn), qc)
        qf.append(np.where(op, q, 0.0))
        opens.append(op)
    div = (qf[1] - qf[0] + qf[3] - qf[2]) / cell
    rhs = div * cell * cell
    nb = sum(o.astype(np.float64) for o in opens)

    # --- red-black SOR
    p = np.zeros((RN, RN))
    parity = (cx + cz) & 1
    for it in range(iters):
        for colour in (0, 1):
            s = np.zeros((RN, RN))
            for k, (dxs, dzs) in enumerate(DIRS):
                pn = shifted(p, dxs, dzs, 0.0)
                s += np.where(opens[k], pn, 0.0)
            pnew = (s - rhs) / (nb + P["kappa"])
            upd = (parity == colour) & (nb > 0.5)
            p = np.where(upd, p + P["omega"] * (pnew - p), p)
            p = np.where((parity == colour) & ~(nb > 0.5), 0.0, p)

    # --- vel
    qfin = []
    for k, (dxs, dzs) in enumerate(DIRS):
        pn = shifted(p, dxs, dzs, 0.0)
        grad = (pn - p) / cell if (k & 1) else (p - pn) / cell
        qfin.append(np.where(opens[k], qf[k] - grad, 0.0))
    Heff = np.maximum(H, P["min_depth"])
    ux = 0.5 * (qfin[0] + qfin[1]) / Heff
    uz = 0.5 * (qfin[2] + qfin[3]) / Heff
    potential2 = ux * ux + uz * uz

    def smoothstep(a, b, x):
        t = np.clip((x - a) / (b - a), 0, 1)
        return t * t * (3 - 2 * t)

    fluid = np.zeros((RN, RN))
    for j in range(-2, 3):
        for i in range(-2, 3):
            inwin = shifted(np.ones((RN, RN)), i, j, 0.0) > 0
            fluid += np.where(inwin, (shifted(H, i, j, 0.0) > 0).astype(np.float64), 1.0)
    bank = 1.0 + (smoothstep(0.30, 0.75, fluid / 25.0) - 1.0) * P["bank_taper"]
    f = bank * smoothstep(0.03, 0.15, H)
    ux, uz = ux * f, uz * f
    sp0 = np.hypot(u0x, u0z)
    wake = np.zeros((RN, RN))
    kind_obs = (kind == 3.0).astype(np.float64)
    for m in range(1, 9):
        ox = np.round(-dx_ * m).astype(np.int64)
        oz = np.round(-dz_ * m).astype(np.int64)
        # neighbour at c - round(dir*m) in window coordinates
        zi = np.clip(wz + oz, 0, RN - 1)
        xi = np.clip(wx + ox, 0, RN - 1)
        inwin = (wz + oz >= 0) & (wz + oz < RN) & (wx + ox >= 0) & (wx + ox < RN)
        hitm = np.where(inwin, kind_obs[zi, xi], 0.0)
        wake = np.maximum(wake, np.where((sp0 > 1e-3) & (hitm > 0.5), np.exp(-0.25 * m), 0.0))
    ux, uz = ux * (1 - P["wake"] * wake), uz * (1 - P["wake"] * wake)
    s2 = np.hypot(ux, uz)
    scale = np.where(s2 > P["speed_cap"], P["speed_cap"] / np.maximum(s2, 1e-9), 1.0)
    ux, uz, s2 = ux * scale, uz * scale, np.minimum(s2, P["speed_cap"])
    Fr = s2 / np.sqrt(g * Heff)
    bern = np.clip((sp0 ** 2 - potential2) / (2 * g) * P["bern_scale"], -0.7 * H, 0.35)
    flow = np.stack([ux, uz, bern, Fr], -1) * fl[..., None]
    geom = np.stack([H, kind, u0x, u0z], -1)
    return dict(lo=lo, bed=bed, geom=geom, p=p, flow=flow, obstacle=(kind == 3.0), fluid=fl, rhs=rhs, nb=nb,
                obs_max=obs_max)


def load_real():
    with open(os.path.join(REAL_DIR, "info.txt")) as f:
        info = f.read()
    dw, dh = [int(x) for x in re.search(r"depth (\d+) (\d+)", info).groups()]
    rmap = np.fromfile(os.path.join(REAL_DIR, "river_map.f32"), dtype="<f4").reshape(RN, RN, 4)
    depth = np.fromfile(os.path.join(REAL_DIR, "depth.f32"), dtype="<f4").reshape(dh, dw)
    scene = read_scene_cb(os.path.join(REAL_DIR, "scene_cb.bin"))
    terrain = Terrain(TERRAIN_DIR, 216)
    return terrain, scene, rmap, depth


def render(res, name="river_ref"):
    from PIL import Image, ImageDraw
    fl = res["fluid"]
    flow = res["flow"]
    sp = np.hypot(flow[..., 0], flow[..., 1])
    bed = res["bed"]

    def cmap(v):
        v = np.clip(v, 0, 1)
        return np.stack([np.clip(2 * v - 0.4, 0, 1), np.clip(1.6 - np.abs(2 * v - 1) * 2.2, 0, 1) * 0.9, np.clip(1.2 - 2.2 * v, 0, 1)], -1)

    img = np.zeros((RN, RN, 3))
    img[:] = (np.clip((bed - bed.min()) / 40, 0, 1) * 0.45)[..., None]
    img = np.where(fl[..., None], cmap(sp / 1.8), img)
    img = np.where(res["obstacle"][..., None], np.array([1.0, 1.0, 1.0]), img)
    im = Image.fromarray((img * 255).astype(np.uint8)).resize((RN * 3, RN * 3), Image.NEAREST)
    dr = ImageDraw.Draw(im)
    for z in range(4, RN, 8):
        for x in range(4, RN, 8):
            if fl[z, x]:
                dr.line([(x * 3, z * 3), (x * 3 + flow[z, x, 0] * 12, z * 3 + flow[z, x, 1] * 12)], fill=(255, 255, 255))
    out = os.path.join(ROOT, "captures", "results")
    os.makedirs(out, exist_ok=True)
    im.save(os.path.join(out, name + "_speed.png"))
    Fr = flow[..., 3]
    Image.fromarray((np.clip(Fr / 1.6, 0, 1) * 255).astype(np.uint8)).resize((RN * 3, RN * 3), Image.NEAREST).save(
        os.path.join(out, name + "_froude.png"))
    bern = flow[..., 2]
    Image.fromarray((np.clip(bern * 4 + 0.5, 0, 1) * 255).astype(np.uint8)).resize((RN * 3, RN * 3), Image.NEAREST).save(
        os.path.join(out, name + "_bernoulli.png"))
    print("wrote", out)


def stats(res):
    fl = res["fluid"]
    flow = res["flow"]
    sp = np.hypot(flow[..., 0], flow[..., 1])
    print("fluid cells %d, obstacle cells %d" % (fl.sum(), res["obstacle"].sum()))
    print("speed over fluid: mean %.2f p5 %.2f p95 %.2f max %.2f" % (sp[fl].mean(), np.percentile(sp[fl], 5), np.percentile(sp[fl], 95), sp.max()))
    print("Froude: median %.2f p95 %.2f; Bernoulli: min %.3f max %.3f" % (np.median(flow[..., 3][fl]), np.percentile(flow[..., 3][fl], 95), flow[..., 2].min(), flow[..., 2].max()))


def check(dump_dir, iters, P):
    """Compare a GPU dump (river_gpu_test.exe) with the reference. Dump files are float32 256x256xN in texel order."""
    terrain, scene, rmap, depth = load_real()
    res = reference(terrain, scene, rmap, depth, P, iters)
    lo = res["lo"]
    ok = True

    def load(name, ch):
        a = np.fromfile(os.path.join(dump_dir, name), dtype="<f4")
        return a.reshape(RN, RN, ch) if ch > 1 else a.reshape(RN, RN)

    def cmp(label, gpu_tex, ref_win, tol, mask=None):
        nonlocal ok
        g = shift_to_window(gpu_tex, lo)
        d = np.abs(g - ref_win)
        if mask is not None:
            d = np.where(mask[..., None] if d.ndim == 3 else mask, d, 0.0)
        mx = float(d.max())
        status = "PASS" if mx <= tol else "FAIL"
        ok &= mx <= tol
        print("%-28s max abs diff %.5f (tol %.4f) %s" % (label, mx, tol, status))

    cmp("bed (m)", load("bed.f32", 1), res["bed"], 0.01)
    gg = load("geom.f32", 4)
    gw = shift_to_window(gg, lo)
    kind_agree = float(np.mean(gw[..., 1] == res["geom"][..., 1]))
    print("%-28s agree %.4f%% (cells with the same kind; borderline 3 cm depth cells may differ in float32)" % ("geom kind", 100 * kind_agree))
    ok &= kind_agree > 0.999
    same = gw[..., 1] == res["geom"][..., 1]
    cmp("geom depth H (m)", gg[..., 0], res["geom"][..., 0], 0.02, mask=same)
    fluid = res["fluid"] & (gw[..., 0] > 0)
    nf = max(int(fluid.sum()), 1)

    def robust(label, a, b, p99_tol, mean_tol):
        nonlocal ok
        d = np.abs(a - b)[fluid]
        p995 = float(np.percentile(d, 99.5))
        mean = float(d.mean())
        good = p995 <= p99_tol and mean <= mean_tol
        ok &= good
        print("%-28s mean %.5f p99.5 %.4f max %.4f over %d fluid cells (tol mean %.3f, p99.5 %.3f) %s" % (
            label, mean, p995, float(d.max()), nf, mean_tol, p99_tol, "PASS" if good else "FAIL"))

    robust("pressure p", shift_to_window(load("p.f32", 1), lo), res["p"], 0.02, 0.005)
    ff = load("flow.f32", 4)
    fw = shift_to_window(ff, lo)
    robust("velocity x (m/s)", fw[..., 0], res["flow"][..., 0], 0.05, 0.01)
    robust("velocity z (m/s)", fw[..., 1], res["flow"][..., 1], 0.05, 0.01)
    robust("bernoulli (m)", fw[..., 2], res["flow"][..., 2], 0.01, 0.002)
    robust("froude", fw[..., 3], res["flow"][..., 3], 0.05, 0.01)
    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["prepare", "render", "check"])
    ap.add_argument("dump", nargs="?")
    ap.add_argument("--iters", type=int, default=400)
    a = ap.parse_args()
    if a.cmd == "prepare":
        prepare()
        return 0
    if a.cmd == "render":
        terrain, scene, rmap, depth = load_real()
        res = reference(terrain, scene, rmap, depth, DEFAULT_PARAMS, a.iters)
        stats(res)
        render(res)
        return 0
    return check(a.dump, a.iters, DEFAULT_PARAMS)


if __name__ == "__main__":
    sys.exit(main())
