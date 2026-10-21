"""Hole fill under camera motion (RTGI v2 trail, 2026-10-20): what a pixel the rays have not reached yet gets.

The ray result is a few frames old; the resolve reprojects it with the traced frame's camera and keeps it where it belongs to
the same surface point. A surface the old frame did not see (uncovered behind a foreground edge, or turned into view at the
screen edge) has no ray result: voxel_nf_blur_cs.hlsl fills it from same-surface neighbours in a 5 x 5, else from the fill
pyramid (rt_fill_pyr_cs.hlsl), which averages the nearest rays' correction regardless of surface - behind a pole or a
character that is the pole's own light, dragged along as the camera moves (the "geometry trail").

This emulates one old frame on a snapshot: the current pixels warped into a camera moved by --move metres (view space) and
turned by --yaw degrees; a pixel is matched when it is the nearest surface at its old spot, else a hole. Holes are filled
  pyramid   today's rule (5 x 5 same surface, else the pyramid)
  surface   5 x 5, else the nearest same-surface pixels with a result along rings out to 64 px (FILL_SURFACE), else pyramid
and compared with the full estimate at those pixels (the value the rays will settle on). C = estimate / Fox's sky at the
normal, filled as the ratio and multiplied back by the hole's own sky, as in game.

    python tools/rtgi_fill_test.py captures/emu/ref_snap_<time>_ours [more] --tag ig64b [--move 0.4 0 0] [--yaw 3]
           [--png <folder>]
"""
import argparse
import os

import numpy as np
from PIL import Image

LUM = np.array([0.2125, 0.7154, 0.0721])
RINGS = (3, 4, 6, 8, 11, 16, 23, 32, 45, 64)


def load(folder, tag):
    p = {}
    for line in open(os.path.join(folder, "ref_in", "params.txt")):
        s = line.split()
        if s:
            p[s[0]] = s[1:]
    W, H = int(p["trace_size"][0]), int(p["trace_size"][1])
    rot = np.array([float(x) for x in p["inv_view_rot"]]).reshape(3, 3)
    ri = os.path.join(folder, "ref_in")
    pos = np.fromfile(os.path.join(ri, "px_pos.bin"), np.float32).reshape(H, W, 3).astype(np.float64)
    nrm = np.load(os.path.join(ri, "px_nrm.npy"))
    valid = np.load(os.path.join(ri, "valid.npy"))
    sky = np.load(os.path.join(ri, "fox_sky_n.npy")) @ LUM
    est = np.fromfile(os.path.join(folder, "rtgi_%s_g2.bin" % tag), np.float32).reshape(H, W, 4)[..., :3]
    return W, H, rot, pos, nrm, valid, sky, est.astype(np.float64)


def camera(W, H, rot, pos, valid):
    """view-space positions and the pinhole fit (px = cx + fx x/z) - whichever of rot / rot^T is the world->view turn"""
    yy, xx = np.mgrid[0:H, 0:W] + 0.5
    best = None
    for M in (rot, rot.T):
        v = pos @ M   # row vectors: v = M^T p
        z = v[..., 2]
        ok = valid & (np.abs(z) > 0.1)
        for sz in (1.0, -1.0):
            zz = z * sz
            ok2 = ok & (zz > 0.1)
            if ok2.sum() < 1000:
                continue
            ax = np.stack([v[..., 0][ok2] / zz[ok2], np.ones(ok2.sum())], -1)
            fx, r1 = np.linalg.lstsq(ax, xx[ok2], rcond=None)[:2]
            ay = np.stack([v[..., 1][ok2] / zz[ok2], np.ones(ok2.sum())], -1)
            fy, r2 = np.linalg.lstsq(ay, yy[ok2], rcond=None)[:2]
            err = float(np.sqrt((r1[0] + r2[0]) / ok2.sum())) if len(r1) and len(r2) else 1e9
            if best is None or err < best[0]:
                best = (err, M, sz, fx, fy)
    err, M, sz, fx, fy = best
    v = pos @ M
    v[..., 2] *= sz
    return v, fx, fy, err


def holes_after_move(W, H, v, fx, fy, valid, move, yaw):
    """True where the old (moved) camera did not see this pixel's surface point; and which of those were outside its frame"""
    a = np.radians(yaw)
    R = np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]])
    vo = (v - np.asarray(move)) @ R
    z = vo[..., 2]
    ox = fx[0] * vo[..., 0] / np.maximum(z, 1e-3) + fx[1]
    oy = fy[0] * vo[..., 1] / np.maximum(z, 1e-3) + fy[1]
    inside = valid & (z > 0.05) & (ox >= 0) & (ox < W) & (oy >= 0) & (oy < H)
    # z-buffer of the old frame (2 x 2 splat so the forward warp leaves no cracks)
    zb = np.full((H, W), np.inf)
    ix, iy = np.floor(ox).astype(int), np.floor(oy).astype(int)
    for dy in (0, 1):
        for dx in (0, 1):
            jx, jy = np.clip(ix + dx, 0, W - 1), np.clip(iy + dy, 0, H - 1)
            np.minimum.at(zb, (jy[inside], jx[inside]), z[inside])
    jx, jy = np.clip(ix, 0, W - 1), np.clip(iy, 0, H - 1)
    seen = inside & (z <= zb[jy, jx] * 1.02 + 0.02)
    return valid & ~seen, valid & ~inside


def shift(a, dx, dy):
    """a[y + dy, x + dx], clamped at the edges (as the shaders' clamp)"""
    H, W = a.shape[:2]
    ys = np.clip(np.arange(H) + dy, 0, H - 1)
    xs = np.clip(np.arange(W) + dx, 0, W - 1)
    return a[ys][:, xs]


def pyramid_c(C, have):
    """voxel_nf_blur_cs.hlsl PyrC: each level's mean C (premultiplied), composited front to back, finest (level 1) first"""
    H, W = C.shape
    levels = [(C * have, have.astype(np.float64))]
    while levels[-1][0].shape[0] > 1 or levels[-1][0].shape[1] > 1:
        c, w = levels[-1]
        h2, w2 = max((c.shape[0] + 1) // 2, 1), max((c.shape[1] + 1) // 2, 1)
        def down(a):
            ys = np.minimum(np.arange(h2)[:, None] * 2 + np.array([0, 1]), a.shape[0] - 1)
            xs = np.minimum(np.arange(w2)[:, None] * 2 + np.array([0, 1]), a.shape[1] - 1)
            return 0.25 * (a[ys[:, 0]][:, xs[:, 0]] + a[ys[:, 0]][:, xs[:, 1]] + a[ys[:, 1]][:, xs[:, 0]] +
                           a[ys[:, 1]][:, xs[:, 1]])
        levels.append((down(c), down(w)))
    out_c = np.zeros((H, W))
    out_a = np.zeros((H, W))
    yy, xx = np.mgrid[0:H, 0:W]
    for c, w in levels[1:]:
        lh, lw = c.shape
        u = (xx + 0.5) / W * lw - 0.5
        t = (yy + 0.5) / H * lh - 0.5
        x0, y0 = np.floor(u).astype(int), np.floor(t).astype(int)
        fx_, fy_ = u - x0, t - y0
        def samp(a):
            g = lambda yi, xi: a[np.clip(yi, 0, lh - 1), np.clip(xi, 0, lw - 1)]
            return ((1 - fx_) * (1 - fy_) * g(y0, x0) + fx_ * (1 - fy_) * g(y0, x0 + 1) +
                    (1 - fx_) * fy_ * g(y0 + 1, x0) + fx_ * fy_ * g(y0 + 1, x0 + 1))
        vc, va = samp(c), samp(w)
        k = np.where((va > 1e-5) & (out_a < 0.99), (1 - out_a) * np.clip(va * 4, 0, 1), 0.0)
        out_c += k * np.where(va > 1e-5, vc / np.maximum(va, 1e-9), 0.0)
        out_a += k
    return np.where(out_a > 1e-4, out_c / np.maximum(out_a, 1e-9), 1.0)


def fill(C, have, valid, v, nrm, rule):
    H, W = C.shape
    z = v[..., 2]
    # 5 x 5 same surface (voxel_nf_blur_cs.hlsl: depth and normal weights, only pixels with a result)
    s = np.zeros((H, W))
    ws = np.zeros((H, W))
    for dy in range(-2, 3):
        for dx in range(-2, 3):
            zq, nq, hq, cq = shift(z, dx, dy), shift(nrm, dx, dy), shift(have, dx, dy), shift(C, dx, dy)
            w = np.exp(-np.abs(zq - z) / (0.03 * z + 0.05)) * np.clip((nq * nrm).sum(-1), 0, 1) ** 8
            w *= np.exp(-0.18 * (dx * dx + dy * dy)) * hq
            s += w * cq
            ws += w
    out = np.where(have, C, np.where(ws > 1e-4, s / np.maximum(ws, 1e-9), np.nan))
    need = valid & ~have & ~(ws > 1e-4)
    if rule == "surface":
        dist = np.linalg.norm(v, axis=-1)
        tol = 0.02 * dist + 0.05
        s = np.zeros((H, W))
        ws = np.zeros((H, W))
        done = ~need
        for i, r in enumerate(RINGS):
            rs = np.zeros((H, W))
            rw = np.zeros((H, W))
            for k in range(8):
                a = np.pi / 4 * k + (np.pi / 8 if i % 2 else 0.0)
                dx, dy = int(round(np.cos(a) * r)), int(round(np.sin(a) * r))
                vq, nq, hq, cq = shift(v, dx, dy), shift(nrm, dx, dy), shift(have, dx, dy), shift(C, dx, dy)
                plane = np.abs(((vq - v) * nrm).sum(-1)) / tol
                w = np.exp(-plane) * np.clip((nq * nrm).sum(-1), 0, 1) ** 8 * hq
                rs += w * cq
                rw += w
            take = ~done & (rw > 0.05)
            s[take] = rs[take]
            ws[take] = rw[take]
            done |= take
        found = need & (ws > 0.05)
        out[found] = s[found] / ws[found]
        need &= ~found
    out[need] = pyramid_c(C, have)[need]
    return out


def to_png(img, path):
    a = np.clip(img / max(np.percentile(img[np.isfinite(img)], 99), 1e-6), 0, 1) ** (1 / 2.2)
    Image.fromarray((np.nan_to_num(a) * 255).astype(np.uint8)).save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--tag", default="ig64b")
    ap.add_argument("--move", nargs=3, type=float, default=(0.4, 0.0, 0.0))
    ap.add_argument("--yaw", type=float, default=3.0)
    ap.add_argument("--png", default="")
    a = ap.parse_args()
    print("camera of the old frame: moved %s m, turned %.1f deg" % (tuple(a.move), a.yaw))
    print("  %-26s %7s  %-9s %8s %8s %8s %9s" % ("snapshot", "holes", "fill", "|log2|", "p90", ">25%", "level"))
    for f in a.folders:
        W, H, rot, pos, nrm, valid, sky, est = load(f, a.tag)
        v, fx, fy, err = camera(W, H, rot, pos, valid)
        holes, edge = holes_after_move(W, H, v, fx, fy, valid, a.move, a.yaw)
        have = valid & ~holes
        L = est @ LUM
        C = np.where(sky > 1e-6, L / np.maximum(sky, 1e-6), 1.0)
        name = os.path.basename(os.path.normpath(f)).replace("ref_snap_", "")
        res = {}
        for rule in ("pyramid", "surface"):
            got = fill(C, have, valid, v, nrm, rule) * sky
            res[rule] = got
            # behind things (the trail) and the strip at the frame's edge (no data there at all), apart
            for part, m in (("behind", holes & ~edge), ("edge", edge)):
                if m.sum() == 0:
                    continue
                e = np.log2(np.maximum(got[m], 1e-6) / np.maximum(L[m], 1e-6))
                print("  %-26s %6.1f%%  %-9s %8.3f %8.3f %7.0f%% %9.3f" % (
                    name + " " + part, 100.0 * m.sum() / max(valid.sum(), 1), rule, np.median(np.abs(e)),
                    np.percentile(np.abs(e), 90), 100.0 * np.mean(np.abs(e) > np.log2(1.25)),
                    np.median(got[m]) / max(np.median(L[m]), 1e-9)))
        if a.png:
            os.makedirs(a.png, exist_ok=True)
            mark = np.where(holes & ~edge, 1.0, np.where(edge, 0.6, 0.25))
            to_png(L, os.path.join(a.png, "%s_full.png" % name))
            to_png(L * mark, os.path.join(a.png, "%s_holes.png" % name))
            for rule, got in res.items():
                to_png(got, os.path.join(a.png, "%s_%s.png" % (name, rule)))
        print("  (pinhole fit %.2f px)" % err)


if __name__ == "__main__":
    main()
