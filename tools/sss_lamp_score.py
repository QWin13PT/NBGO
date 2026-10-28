"""ADR-0061 X2 (2026-10-23): lamp shadows from the Bend core, offline, against the path-traced truth of one lamp.

The truth for lamp i of a snapshot (tests/ref/ref_trace.cpp REF_LAMP=i, spp 1, 0 bounces; a point lamp's shadow is one ray):
  ref_out_x2l<i>n0/lamps.bin   that lamp's light with its shadow rays
  ref_out_x2l<i>n1/lamps.bin   the same without them (REF_LAMP_NOSHADOW=1)
  visibility = shadowed / unshadowed where the lamp lights the pixel (unshadowed > 2 % of its 99th percentile)
The estimates:
  no shadow     the game's lamps without a shadow map (visibility 1)
  Bend          the plugin's Bend shaders with the setup's BEND_POINT_LIGHT (tests/emu/sss_emu.cpp, the lamp draw's cPSLight),
                full resolution, per setting (samples, thickness)
Scores by the pixel's distance to the lamp: placed = within 0.25, lit-wrong = truth < 0.5 but estimate > 0.7, dark-wrong =
the reverse, and "light placed" = the share of the lamp's light (unshadowed, per pixel) that falls on placed pixels. --stability:
the depth moved by one pixel (x, y), pixels whose estimate changes by > 0.25.

    python tools/sss_lamp_score.py <snapshot> <ref lamp index> <lamp draw eid> [--settings 60:0.005,120:0.005] [--stability]
"""
import argparse
import os
import subprocess
import sys
import tempfile

import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
EMU = os.path.join(tempfile.gettempdir(), "mgsvcs_sss_emu", "sss_emu.exe")
LUM = np.array([0.2125, 0.7154, 0.0721])
BANDS = ((0.0, 1.0), (1.0, 3.0), (3.0, 1e9))


def bend(name, eid, samples, thick, shift=(0, 0)):
    fox = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_fox" % name)
    out = os.path.join(tempfile.gettempdir(), "mgsvcs_sss_emu", "lamp_%s_%s.bin" % (name, eid))
    cmd = [EMU, fox, out, "1", str(samples), str(thick), "0", str(shift[0]), str(shift[1]), "15", "4", "8", "0.02", "4",
           "cb_%s_PS_3.bin" % eid]
    res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if res.returncode != 0 or not os.path.exists(out):
        sys.exit("sss_emu failed: %s %s" % (res.stdout, res.stderr))
    ms = float(res.stdout.strip().splitlines()[-1].split("GPU ")[1].split(" ms")[0])
    mask = np.fromfile(out, np.float32).reshape(1440, 2560)
    os.remove(out)
    ys, xs = np.mgrid[0:720, 0:1280]
    fx = np.clip(2 * xs + 1 + shift[0], 0, 2559)
    fy = np.clip(2 * ys + 1 + shift[1], 0, 1439)
    return np.clip(mask[fy, fx], 0.0, 1.0), ms


def lls_vis(name, eid, ray=1.0, thick=0.35, steps=32, body=0.3, bias=0.03):
    """local_light_ps.hlsl LocalLightVisibility, ported (the lamp march the game runs today with Lamp shadows ON), on the
    traced pixels (full-res (2x+1, 2y+1)), Fox's full-res depth and the shading normals"""
    fox = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_fox" % name)
    txt = open(os.path.join(fox, "scene.txt")).read().splitlines()
    dep = [l.split()[4] for l in txt if l.startswith("SRV") and " inDepth " in l][0]
    sun = [l.split()[2] for l in txt if l.startswith("EVENT SUN")][0]
    scn = [l.split()[5] for l in txt if l.startswith("CB %s cPSScene" % sun)][0]
    sc = np.fromfile(os.path.join(fox, scn), np.float32).reshape(30, 4)
    D = np.fromfile(os.path.join(fox, "tex_%s.bin" % dep), np.float32).reshape(1440, 2560, 2)[..., 0]
    L = np.fromfile(os.path.join(fox, "cb_%s_PS_3.bin" % eid), np.float32).reshape(11, 4)
    lp = L[3, :3].astype(np.float64)
    proj = sc[21].astype(np.float64)
    ys, xs = np.mgrid[0:720, 0:1280]
    fx, fy = 2 * xs + 1, 2 * ys + 1
    d = D[fy, fx].astype(np.float64)
    vz = proj[2] / (d - proj[3])
    cx = (fx + 0.5) / 2560 * 2.0 - 1.0 - sc[28, 0]
    cy = 1.0 - (fy + 0.5) / 1440 * 2.0 - sc[28, 1]
    vp = np.stack([cx * proj[0] * vz, cy * proj[1] * vz, vz], -1)
    rot = sc[8:11, :3].astype(np.float64)
    nw = np.load(os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % name, "ref_in", "px_nrm.npy")).astype(np.float64)
    N = nw @ rot   # world -> view (rot rows = inverse view)
    toL = lp - vp
    ln = np.linalg.norm(toL, axis=-1)
    Ld = toL / np.maximum(ln, 1e-4)[..., None]
    rayLen = np.minimum(ln - body, ray)
    oc = lp - vp
    tc = (oc * Ld).sum(-1)
    h2 = (oc * oc).sum(-1) - tc * tc
    entry = np.where(h2 < body * body, np.maximum(tc - np.sqrt(np.maximum(body * body - h2, 0)), 0.0), 1e30)
    rayLen = np.minimum(rayLen, entry)
    pxy = np.stack([fx, fy], -1).astype(np.float64)
    jit = np.modf(52.9829189 * np.modf(pxy[..., 0] * 0.06711056 + pxy[..., 1] * 0.00583715)[0])[0]
    start = vp + N * (bias * 0.5) + Ld * bias
    occ = np.zeros(vz.shape)
    alive = rayLen > 0.05
    for i in range(steps):
        u = (i + 0.25 + jit * 0.5) / steps
        t = rayLen * u * u + bias
        q = start + Ld * t[..., None]
        ok = alive & (q[..., 2] > 0.05)
        ndx = q[..., 0] / (q[..., 2] * proj[0]) + sc[28, 0]
        ndy = q[..., 1] / (q[..., 2] * proj[1]) + sc[28, 1]
        uu, vv = ndx * 0.5 + 0.5, 0.5 - ndy * 0.5
        ok &= (uu >= 0) & (uu <= 1) & (vv >= 0) & (vv <= 1)
        alive &= ok | ~alive   # a ray that left the screen stops (open)
        ix = np.clip((uu * 2560).astype(np.int64), 0, 2559)
        iy = np.clip((vv * 1440).astype(np.int64), 0, 1439)
        dd = D[iy, ix].astype(np.float64)
        sz = proj[2] / (dd - proj[3])
        behind = q[..., 2] - sz
        def sstep(e0, e1, x):
            tt = np.clip((x - e0) / (e1 - e0), 0, 1)
            return tt * tt * (3 - 2 * tt)
        hit = sstep(bias, bias * 4.0, behind) * (1.0 - sstep(thick * 0.5, thick, behind))
        occ = np.where(ok & (dd > 0.0), np.maximum(occ, hit), occ)
        alive &= ok
    return np.where(rayLen > 0.05, 1.0 - occ, 1.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snap")
    ap.add_argument("lamp", type=int)
    ap.add_argument("eid")
    ap.add_argument("--settings", default="60:0.005,120:0.005,240:0.005,120:0.02")
    ap.add_argument("--stability", action="store_true")
    a = ap.parse_args()
    W, H = 1280, 720
    f = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % a.snap)
    ri = os.path.join(f, "ref_in")
    lit = np.fromfile(os.path.join(f, "ref_out_x2l%dn0" % a.lamp, "lamps.bin"), np.float32).reshape(H, W, 3) @ LUM
    unsh = np.fromfile(os.path.join(f, "ref_out_x2l%dn1" % a.lamp, "lamps.bin"), np.float32).reshape(H, W, 3) @ LUM
    valid = np.load(os.path.join(ri, "valid.npy"))
    pos = np.fromfile(os.path.join(ri, "px_pos.bin"), np.float32).reshape(H, W, 3)
    lamp = None
    for l in open(os.path.join(ri, "params.txt")):
        if l.startswith("lamp"):
            if lamp is None:
                lamp = []
            lamp.append([float(x) for x in l.split()[2:5]])
    lp = np.array(lamp[a.lamp])
    dl = np.linalg.norm(pos - lp, axis=-1)
    thr = 0.02 * np.percentile(unsh[valid & (unsh > 0)], 99)
    m = valid & (unsh > thr)
    truth = np.where(m, lit / np.maximum(unsh, 1e-12), 1.0)
    print("%s lamp %d (draw %s, %.1f m from the camera): %d lit pixels, %.1f %% of them shadowed in the truth" % (
        a.snap, a.lamp, a.eid, np.linalg.norm(lp), m.sum(), 100.0 * np.mean(truth[m] < 0.5)))

    def scores(est):
        cells = []
        for lo, hi in BANDS:
            mm = m & (dl >= lo) & (dl < hi)
            if mm.sum() < 50:
                cells.append("-")
                continue
            e, t, w = est[mm], truth[mm], unsh[mm]
            ok = np.abs(e - t) < 0.25
            cells.append("%3.0f / %4.1f / %4.1f (light %3.0f)" % (100 * ok.mean(), 100 * np.mean((t < 0.5) & (e > 0.7)),
                                                              100 * np.mean((t > 0.7) & (e < 0.5)), 100 * (w * ok).sum() / w.sum()))
        return cells

    print("| estimate | " + " | ".join("%g-%s m from the lamp" % (lo, "inf" if hi > 1e8 else "%g" % hi) for lo, hi in BANDS) +
          " | GPU ms | 1-px move (x / y) |")
    print("|---|" + "---|" * (len(BANDS) + 2))
    print("| no shadow (today, no map) | " + " | ".join(scores(np.ones_like(truth))) + " | | |")
    for (ray, th, st) in ((1.0, 0.35, 32), (3.0, 0.35, 32), (3.0, 0.35, 48), (3.0, 0.6, 48), (6.0, 0.6, 48)):
        print("| lamp march %g m, thickness %g m, %d steps%s | %s | | |" % (ray, th, st, " (today's ON)" if ray == 1.0 else "",
              " | ".join(scores(lls_vis(a.snap, a.eid, ray, th, st)))), flush=True)
    if a.settings == "none":
        return
    for st in a.settings.split(","):
        n, th = st.split(":")
        est, ms = bend(a.snap, a.eid, int(n), float(th))
        stab = ""
        if a.stability:
            ch = []
            for sh in ((1, 0), (0, 1)):
                e2, _ = bend(a.snap, a.eid, int(n), float(th), sh)
                ch.append(100.0 * np.mean(np.abs(e2[m] - est[m]) > 0.25))
            stab = "%.2f / %.2f %%" % tuple(ch)
        print("| Bend %s samples, thickness %s | %s | %.2f | %s |" % (n, th, " | ".join(scores(est)), ms, stab), flush=True)


if __name__ == "__main__":
    main()
