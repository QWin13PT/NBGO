"""Terrain sun visibility check (ADR-0056 T1, 2026-10-22): the plugin's shadow-top pass (tests/emu/sunvis_emu.exe runs
sunvis_terrain_cs.hlsl SV_PASS_S on the GPU) and the sun pass's lookup (sun_light_ps.hlsl TerrainSunVis, ported here) against a
brute-force march over the same terrain, and how much moves when only the camera moves.

    python tools/sunvis_check.py <plugin snapshot folder with RTTERRAIN> [--exe <sunvis_emu.exe>]

Terrain: the snapshot's RTTERRAIN grid (Fox's terrain as the game baked it, 512 x 512 nodes 16 m apart), bilinear; the three
levels (2 / 8 / 16 m, 512 nodes, windows snapped round the eye as mgsvcs_sunvis.h does) sample it. Points: the snapshot's own
pixels (ref_in/gi_pos.bin + the eye, if the folder was prepared), points on the ground, 5 m and 30 m above it.
Lights: the snapshot's own light, the same direction at 15 deg and at 4 deg (dusk), a crossing light at 25 deg.
Scores: agreement with the march outside the penumbra band, false shade (lookup dark, march lit), missed shade; stability = the
share of points whose visibility changes by > 0.25 when the eye moves 37 m / 150 m / 600 m (the windows re-snap).
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
N = 512
CELLS = (2.0, 8.0, 16.0)


class Grid:
    def __init__(self, folder):
        txt = open(os.path.join(folder, "scene.txt")).read()
        tid = int(re.search(r"^RTTERRAIN (\d+)", txt, re.M).group(1))
        g = np.fromfile(os.path.join(folder, "tex_%d.bin" % tid), np.float32).reshape(521, 128, 4)
        self.h = g[:512].reshape(512, 512)
        self.ox, self.oz, self.cell = [float(v) for v in g[520, 0, :3]]

    def at(self, x, z):
        fx = (x - self.ox) / self.cell
        fz = (z - self.oz) / self.cell
        ok = (fx >= 0) & (fz >= 0) & (fx < 511) & (fz < 511)
        fx = np.clip(fx, 0, 510.999)
        fz = np.clip(fz, 0, 510.999)
        i = np.floor(fx).astype(int)
        j = np.floor(fz).astype(int)
        tx = fx - i
        tz = fz - j
        h = (self.h[j, i] * (1 - tx) * (1 - tz) + self.h[j, i + 1] * tx * (1 - tz) + self.h[j + 1, i] * (1 - tx) * tz +
             self.h[j + 1, i + 1] * tx * tz)
        return np.where(ok & (h > -1e5), h, -1e6)


def windows(eye):
    w = []
    for c in CELLS:
        snap = c * 16.0
        w.append((np.floor(eye[0] / snap) * snap - c * N / 2, np.floor(eye[2] / snap) * snap - c * N / 2, c))
    return w


def run_emu(exe, grid, eye, light, tmp):
    w = windows(eye)
    hs = []
    for ox, oz, c in w:
        zz, xx = np.mgrid[0:N, 0:N]
        hs.append(grid.at(ox + xx * c, oz + zz * c).astype(np.float32))
    buf = np.concatenate([np.stack(hs).ravel(), np.array([v for t in w for v in t], np.float32)])
    path = os.path.join(tmp, "sv_heights.bin")
    buf.astype(np.float32).tofile(path)
    r = subprocess.run([exe, path, tmp, "%.7f" % light[0], "%.7f" % light[1], "%.7f" % light[2], "3"], cwd=ROOT,
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("emu failed: " + r.stdout + r.stderr)
    tops = np.fromfile(os.path.join(tmp, "tops.bin"), np.float32).reshape(3, N, N, 2)
    timing = [ln for ln in r.stdout.splitlines() if ln.startswith("shadow-top")]
    return w, tops, timing[0] if timing else ""


def level_vis(k, w, tops, p, bias):
    ox, oz, c = w[k]
    fx = (p[:, 0] - ox) / c
    fz = (p[:, 2] - oz) / c
    inside = (fx >= 0) & (fz >= 0) & (fx <= N - 1.001) & (fz <= N - 1.001)
    edge = np.clip(np.minimum(np.minimum(fx, fz), np.minimum(N - 1 - fx, N - 1 - fz)) / (N * 0.06), 0, 1)
    fx = np.clip(fx, 0, N - 1.001)
    fz = np.clip(fz, 0, N - 1.001)
    i = np.floor(fx).astype(int)
    j = np.floor(fz).astype(int)
    tx = (fx - i)[:, None]
    tz = (fz - j)[:, None]
    t = tops[k]
    a, b, cc, d = t[j, i], t[j, i + 1], t[j + 1, i], t[j + 1, i + 1]
    none = np.minimum(np.minimum(a[:, 0], b[:, 0]), np.minimum(cc[:, 0], d[:, 0])) < -1e5
    v = (a * (1 - tx) + b * tx) * (1 - tz) + (cc * (1 - tx) + d * tx) * tz
    vis = np.clip((p[:, 1] + bias - v[:, 0]) / np.maximum(v[:, 1], 0.05) + 0.5, 0, 1)
    vis = np.where(none, 1.0, vis)
    return np.where(inside, vis, 1.0), inside, edge


def lookup(w, tops, p, dist, bias0=0.2, bias_m=0.002):
    bias = bias0 + bias_m * dist
    v0, i0, e0 = level_vis(0, w, tops, p, bias)
    v1, i1, e1 = level_vis(1, w, tops, p, bias)
    v2, i2, e2 = level_vis(2, w, tops, p, bias)
    out = np.where(i2, np.interp(e2, [0, 1], [0, 1]) * (v2 - 1.0) + 1.0, 1.0)
    out = np.where(i1, np.where(i2, v2 + (v1 - v2) * e1, v1), out)
    out = np.where(i0, np.where(i1, v1 + (v0 - v1) * e0, v0), out)
    return out


def march(grid, p, light, smin):
    """max over s of H(p + s d) - (p.y + s tanE) (> 0 = the terrain blocks the light), for s >= smin, fine steps"""
    lh = np.hypot(light[0], light[2])
    d = np.array([light[0], light[2]]) / lh
    tanE = light[1] / lh
    s = np.concatenate([np.arange(0, 1000, 1.0), np.arange(1000, 8000, 4.0)])
    best = np.full(len(p), -1e6)
    for k in range(0, len(s), 256):
        ss = s[k:k + 256]
        x = p[:, 0:1] + d[0] * ss[None, :]
        z = p[:, 2:3] + d[1] * ss[None, :]
        h = grid.at(x, z)
        m = h - (p[:, 1:2] + ss[None, :] * tanE)
        m = np.where((h > -1e5) & (ss[None, :] >= smin[:, None]), m, -1e6)
        best = np.maximum(best, m.max(1))
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--exe", default=os.path.join(os.environ.get("TEMP", ROOT), "mgsvcs_sunvis_emu", "sunvis_emu.exe"))
    a = ap.parse_args()
    tmp = os.path.dirname(a.exe)
    grid = Grid(a.folder)
    rng = np.random.default_rng(22)
    # the eye: the snapshot's (prepared folder) or the grid's centre
    eye = np.array([grid.ox + 256 * grid.cell, 0.0, grid.oz + 256 * grid.cell])
    params = os.path.join(a.folder, "ref_in", "ig_params.txt")
    pix = None
    if os.path.exists(params):
        eye = np.array([float(v) for v in open(params).read().split("eye")[1].split()[:3]])
        W, H, _ = [int(v) for v in open(params).readline().split()[1:4]]
        gp = np.fromfile(os.path.join(a.folder, "ref_in", "gi_pos.bin"), np.float32).reshape(-1, 4)
        gp = gp[gp[:, 3] > 0]
        gp = gp[rng.choice(len(gp), min(30000, len(gp)), replace=False)]
        pix = gp[:, :3] + eye
    # points: on the ground within 3 km, 5 m and 30 m above it
    r = np.sqrt(rng.random(30000)) * 3000.0
    ang = rng.random(30000) * 2 * np.pi
    xz = np.stack([eye[0] + r * np.cos(ang), eye[2] + r * np.sin(ang)], 1)
    hg = grid.at(xz[:, 0], xz[:, 1])
    keep = hg > -1e5
    xz, hg = xz[keep], hg[keep]
    sets = [("ground", np.stack([xz[:, 0], hg, xz[:, 1]], 1)), ("5 m up", np.stack([xz[:, 0], hg + 5, xz[:, 1]], 1)),
            ("30 m up", np.stack([xz[:, 0], hg + 30, xz[:, 1]], 1))]
    if pix is not None:
        sets.insert(0, ("snapshot pixels", pix))
    # lights: the snapshot's (from its sun pass constants, world), the same azimuth at 15 deg, crossing at 25 deg
    lights = []
    txt = open(os.path.join(a.folder, "scene.txt")).read()
    eid = re.search(r"^EVENT SUN (\d+)", txt, re.M)
    if eid:
        S = np.fromfile(os.path.join(a.folder, "cb_%s_PS_2.bin" % eid.group(1)), np.float32).reshape(-1, 4)
        Lc = np.fromfile(os.path.join(a.folder, "cb_%s_PS_3.bin" % eid.group(1)), np.float32).reshape(-1, 4)
        Lw = np.array([S[8, :3] @ Lc[0, :3], S[9, :3] @ Lc[0, :3], S[10, :3] @ Lc[0, :3]])
        Lw /= np.linalg.norm(Lw)
        lights.append(("snapshot light (%.0f deg)" % np.degrees(np.arcsin(Lw[1])), Lw))
        az = np.arctan2(Lw[2], Lw[0])
    else:
        az = 0.6
    for el, azo, name in ((15.0, 0.0, "same azimuth, 15 deg"), (25.0, 1.9, "crossing, 25 deg"), (4.0, 0.0, "same azimuth, 4 deg (dusk)")):
        e = np.radians(el)
        lights.append((name, np.array([np.cos(e) * np.cos(az + azo), np.sin(e), np.cos(e) * np.sin(az + azo)])))
    print("terrain grid from (%.0f, %.0f), 16 m; eye (%.1f, %.1f, %.1f)" % (grid.ox, grid.oz, *eye))
    for lname, L in lights:
        w, tops, timing = run_emu(a.exe, grid, eye, L, tmp)
        print("\n## %s: L = %s   %s" % (lname, np.round(L, 3), timing))
        print("| points | n | marched shade | agree (outside penumbra) | false shade | missed shade |")
        print("|---|---|---|---|---|---|")
        for sname, p in sets:
            dist = np.linalg.norm(p - eye, axis=1)
            vis = lookup(w, tops, p, dist)
            # s_min as the lookup's level: 2 cells of the finest level holding the point
            lvl = np.full(len(p), 2)
            for k in (1, 0):
                ox, oz, c = w[k]
                fx = (p[:, 0] - ox) / c
                fz = (p[:, 2] - oz) / c
                lvl = np.where((fx >= 0) & (fz >= 0) & (fx <= N - 1.001) & (fz <= N - 1.001), k, lvl)
            smin = 2.0 * np.array(CELLS)[lvl]
            m = march(grid, p, L, smin)
            # penumbra band: within the lookup's own soft width plus its bias (1 m floor) of the marched margin
            band = np.abs(m) < (1.0 + 0.2 + 0.002 * dist + 0.0093 * 500)
            sure = ~band
            dark = m > 0
            agree = ((vis < 0.5) == dark)[sure].mean()
            fs = ((vis < 0.5) & ~dark)[sure].mean()
            ms = ((vis >= 0.5) & dark)[sure].mean()
            print("| %s | %d | %.1f %% | %.2f %% | %.2f %% | %.2f %% |" % (sname, len(p), 100 * dark.mean(), 100 * agree, 100 * fs,
                                                                       100 * ms))
        # stability: the eye moves, the windows re-snap; the same world points
        p = sets[0][1]
        dist = np.linalg.norm(p - eye, axis=1)
        v_base = lookup(w, tops, p, dist)
        for move in (37.0, 150.0, 600.0):
            eye2 = eye + np.array([move, 0.0, move * 0.5])
            w2, tops2, _ = run_emu(a.exe, grid, eye2, L, tmp)
            v2 = lookup(w2, tops2, p, np.linalg.norm(p - eye2, axis=1))
            print("stability, eye moved %.0f m: %.2f %% of %s change by > 0.25" % (move, 100 * (np.abs(v2 - v_base) > 0.25).mean(),
                                                                                sets[0][0]))


if __name__ == "__main__":
    main()
