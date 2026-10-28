"""ADR-0056 S1 check (2026-10-22): the cached far sun map against the per-pixel far rays, and how much moves when only the camera,
the draw order or the culling changes.

    python tools/s1_check.py captures/emu/ref_snap_<time>_ours

Runs the harness (%TEMP%/mgsvcs_rtgi2/rtgi2_ingame.exe, the game's shaders in dist/mgsvcs_shaders) on the prepared snapshot:
  - S1 traced with the game's settings (leaf share 0.5, bone-weighted casters), MGSVCS_IG_S1;
  - the far sun rays as in game (R2a: 4 rays, leaf share 0.5, bone-weighted casters, fixed leaves), MGSVCS_IG_SUN;
then looks S1 up at every traced pixel exactly as sunvis_s1.hlsli does (normal offset half a texel, 4 x 4 tent, depth bias
0.15 m + half a texel, level 0 blended into level 1 near its edge) and reports, by distance band:
  agreement   share of the rays' traced pixels where |S1 - rays| < 0.5 (the rays are 4 samples of the sun disc + leaf dice:
              not a truth; a large disagreement is what to look at)
  shade       mean shade (1 - visibility) of each
  stability   share of pixels whose S1 answer changes by > 0.25 when the camera moves 37 m / 150 m (the window re-snaps, the
              world stays), when the triangles are shuffled (draw order) and when 2 % are removed (culling); for the rays the
              same perturbations come from tools/rt_stability.py (keys = the camera's sample points moving)
"""

from __future__ import annotations

import os
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(os.environ.get("TEMP", ROOT), "mgsvcs_rtgi2", "rtgi2_ingame.exe")
CSO = os.path.join(ROOT, "dist", "mgsvcs_shaders")
BANDS = ((0, 50), (50, 100), (100, 200), (200, 400), (400, 1e9))
N = 2048


def run(folder, tag, env_extra):
    env = dict(os.environ)
    env.update(env_extra)
    r = subprocess.run([EXE, folder, CSO, tag], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        sys.exit("harness failed: %s" % tag)
    return r.stdout.strip().splitlines()[-1]


def load_s1(folder, tag):
    codes = np.fromfile(os.path.join(folder, "s1_%s.bin" % tag), np.uint32).reshape(2, N, N)
    meta = {}
    levels = []
    for line in open(os.path.join(folder, "s1_%s.txt" % tag)):
        p = line.split()
        if p[0] == "level":
            levels.append((float(p[3]), int(p[5]), int(p[6])))
        else:
            meta[p[0]] = np.array([float(v) for v in p[1:]])
    return codes, meta, levels


def s1_lookup(codes, meta, levels, pw, nw, margin=32):
    """sunvis_s1.hlsli SunCacheVis on numpy arrays (pw, nw: (n, 3) world). Returns (vis, ok)."""
    X, Y, L = meta["X"], meta["Y"], meta["L"]
    dref = float(meta["dref"][0])
    res = []
    for k, (cell, iu0, iv0) in enumerate(levels):
        p = pw + nw * (0.5 * cell)
        u = p @ X / cell - 0.5
        v = p @ Y / cell - 0.5
        lo, hi = margin + 2.0, N - margin - 3.0
        fu, fv = u - iu0, v - iv0
        inside = (fu >= lo) & (fv >= lo) & (fu <= hi) & (fv <= hi)
        edge = np.clip(np.minimum(np.minimum(fu - lo, fv - lo), np.minimum(hi - fu, hi - fv)) / (N * 0.06), 0.0, 1.0)
        recv = (p @ L - dref + 0.15 + 0.5 * cell) * 64.0
        iu = np.floor(u).astype(np.int64)
        iv = np.floor(v).astype(np.int64)
        tu, tv = u - iu, v - iv
        lit = np.zeros(len(pw))
        ws = np.zeros(len(pw))
        for oy in range(-1, 3):
            wy = np.maximum(0.0, 1.5 - np.abs(oy - tv))
            for ox in range(-1, 3):
                w = np.maximum(0.0, 1.5 - np.abs(ox - tu)) * wy
                c = codes[k][(iv + oy) & (N - 1), (iu + ox) & (N - 1)] & 0x3FFFFFFF
                rel = np.where(c == 0, -1e9, c.astype(np.float64) - 0x20000000)
                lit += np.where(rel <= recv, w, 0.0)
                ws += w
        vis = np.where(ws > 0, lit / np.maximum(ws, 1e-9), 1.0)
        res.append((vis, inside, edge))
    (v0, in0, e0), (v1, in1, e1) = res
    vis = np.where(in0, np.where(in1, v1 + (v0 - v1) * e0, v0), np.where(in1, v1, 1.0))
    return vis, in0 | in1


def band_rows(dist, label, mask_fn):
    row = []
    for lo, hi in BANDS:
        m = (dist >= lo) & (dist < hi)
        row.append(mask_fn(m))
    return "| %s | %s |" % (label, " | ".join(row))


def main():
    folder = sys.argv[1]
    ri = os.path.join(folder, "ref_in")
    W, H, pitch = [int(v) for v in open(os.path.join(ri, "ig_params.txt")).readline().split()[1:4]]
    gp = np.fromfile(os.path.join(ri, "gi_pos.bin"), np.float32).reshape(H, W, 4)
    gn = np.fromfile(os.path.join(ri, "gi_nrm.bin"), np.float32).reshape(H, W, 4)[..., :3]
    dist = gp[..., 3].reshape(-1)
    pw = gp[..., :3].reshape(-1, 3).astype(np.float64)
    nw = gn.reshape(-1, 3).astype(np.float64)
    nw /= np.maximum(np.linalg.norm(nw, axis=1, keepdims=True), 1e-9)
    valid = dist > 0
    game = {"MGSVCS_IG_SUNLEAF": "0.5", "MGSVCS_IG_SUNSKIN": "1"}
    # --vb <file in ref_in>: the triangles to trace (ig_vb_game.bin = the game's own, from the snapshot's RTGEOM, with its flags)
    if "--vb" in sys.argv:
        game["MGSVCS_IG_VB"] = sys.argv[sys.argv.index("--vb") + 1]
    print(run(folder, "s1_base", {**game, "MGSVCS_IG_S1": "1"}))
    codes, meta, levels = load_s1(folder, "s1_base")
    s1, ok = s1_lookup(codes, meta, levels, pw, nw)
    # the rays, as in game
    print(run(folder, "s1_rays", {**game, "MGSVCS_IG_SUN": "4", "MGSVCS_IG_SUNFIXED": "1"}))
    rays = np.fromfile(os.path.join(folder, "rtsun_s1_rays.bin"), np.float32).reshape(-1)
    traced = valid & (rays >= 0) & ok
    lines = ["S1 check `%s` (%d x %d): the cached far sun map (S1) vs the per-pixel far rays (R2a), by distance (m)." % (
        os.path.basename(folder.rstrip("/\\")), W, H), "",
        "| measure | " + " | ".join("%d-%s" % (lo, "" if hi > 1e8 else int(hi)) for lo, hi in BANDS) + " |",
        "|---|" + "---|" * len(BANDS)]
    lines.append(band_rows(dist, "pixels the rays traced (S1 answers)", lambda m: "%d" % (traced & m).sum()))
    lines.append(band_rows(dist, "agreement |S1 - rays| < 0.5", lambda m: "%.1f %%" % (
        100.0 * (np.abs(s1 - rays)[traced & m] < 0.5).mean()) if (traced & m).any() else "-"))
    lines.append(band_rows(dist, "mean shade, S1", lambda m: "%.3f" % (1.0 - s1[traced & m].mean()) if (traced & m).any() else "-"))
    lines.append(band_rows(dist, "mean shade, rays", lambda m: "%.3f" % (1.0 - rays[traced & m].mean()) if (traced & m).any() else "-"))
    lines.append(band_rows(dist, "S1 lit, rays shaded (> 0.5)", lambda m: "%.1f %%" % (
        100.0 * ((s1 > 0.75) & (rays < 0.25))[traced & m].mean()) if (traced & m).any() else "-"))
    lines.append(band_rows(dist, "S1 shaded, rays lit (> 0.5)", lambda m: "%.1f %%" % (
        100.0 * ((s1 < 0.25) & (rays > 0.75))[traced & m].mean()) if (traced & m).any() else "-"))
    # stability: camera moves (the world stays), draw order, culling
    base_ok = valid & ok
    pert = [("camera moved 37 m", {"MGSVCS_IG_S1CAM": "30 0 21.6"}), ("camera moved 150 m", {"MGSVCS_IG_S1CAM": "-120 4 90"}),
            ("draw order shuffled", {"MGSVCS_IG_VB": "stab_shuffle.bin"}), ("2 % culled", {"MGSVCS_IG_VB": "stab_churn.bin"})]
    if "--quick" in sys.argv:
        pert = pert[:1]
    for name, env in pert:
        if "MGSVCS_IG_VB" in env and not os.path.exists(os.path.join(ri, env["MGSVCS_IG_VB"])):
            lines.append("| %s | (run tools/rt_stability.py first: it makes %s) |" % (name, env["MGSVCS_IG_VB"]))
            continue
        run(folder, "s1_p", {**game, "MGSVCS_IG_S1": "1", **env})
        c2, m2, l2 = load_s1(folder, "s1_p")
        s2, ok2 = s1_lookup(c2, m2, l2, pw, nw)
        both = base_ok & ok2
        lines.append(band_rows(dist, "S1 stability, %s (> 0.25)" % name, lambda m: "%.2f %%" % (
            100.0 * (np.abs(s1 - s2)[both & m] > 0.25).mean()) if (both & m).any() else "-"))
    lines += ["", "For the rays' own stability under the same changes: tools/rt_stability.py (2026-10-21 baseline: keys 1.30-1.43 % "
              "past 200 m, the gate is 0.5 %)."]
    print("\n".join(lines))


if __name__ == "__main__":
    main()
