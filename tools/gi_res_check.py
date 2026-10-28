"""Does the screen-space GI (SSILVB, ADR-0029) give the same light at every resolution? (2026-10-23, human: "the res
shouldn't matter, it should adapt to every res / frame-rate / etc".)

    python tools/gi_res_check.py captures/emu/ref_snap_<time>_ours [more] [--res 1920x1080,1280x720,960x540] [--frames 8]

Per snapshot: the GI pass's inputs as the plugin binds them at the combine (depth t11, Fox's normal from the sun pass t0,
diffuse light t9, albedo t8 as the sRGB view reads it, cPSScene, the GI settings b12 as captured) are point-sampled to each
resolution (what the game would draw there, minus its own aliasing) and run through the plugin's own shaders
(tests/emu/gi_emu.cpp: gather + blur, `frames` times standing still for the multi-bounce). Checks:
  emulator    at the snapshot's own resolution, against the GI target the game drew (t14)
  resolution  every resolution against the snapshot's own, on a common 240 x 135 grid (box average of each result):
              mean bounce luminance and AO, the median per-cell ratio and its spread, by distance band
Temporary inputs go to %TEMP%/mgsvcs_gi_emu/<snapshot> and are deleted afterwards (disk).
"""

import argparse
import os
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from ref_io import Scene  # noqa: E402

LUM = np.array([0.2126, 0.7152, 0.0722])
EMU = os.path.join(os.environ.get("TEMP", ROOT), "mgsvcs_gi_emu")
EXE = os.path.join(EMU, "gi_emu.exe")
GRID = (240, 135)


def point(a, w, h):
    H, W = a.shape[:2]
    ys = np.minimum(((np.arange(h) + 0.5) * H / h).astype(int), H - 1)
    xs = np.minimum(((np.arange(w) + 0.5) * W / w).astype(int), W - 1)
    return a[ys][:, xs]


def rgba(a):
    a = a.astype(np.float32)
    if a.shape[-1] == 3:
        a = np.concatenate([a, np.ones(a.shape[:2] + (1,), np.float32)], -1)
    return np.ascontiguousarray(a)


def to_grid(a):
    """Box average of one channel onto the common grid (PIL 'F' images keep float precision)."""
    return np.asarray(Image.fromarray(a.astype(np.float32), "F").resize(GRID, Image.BOX))


def run(folder, res, frames):
    s = Scene(folder)
    ce, se = s.event("COMBINE"), s.event("SUN")
    depth = s.srv_texture(ce, 11)[..., 0]
    nrm = s.srv_texture(se, 0)
    dif = s.srv_texture(ce, 9)
    alb = s.srv_texture(ce, 8)
    H0, W0 = depth.shape
    work = os.path.join(EMU, os.path.basename(os.path.normpath(folder)))
    os.makedirs(work, exist_ok=True)
    s.cb(ce, "cPSScene").astype(np.float32)[:30].tofile(os.path.join(work, "gi_scene.f32"))
    P = s.cb_raw(s.cb_slots[ce][12]).astype(np.float32).reshape(-1)[:16]
    P.tofile(os.path.join(work, "gi_params.f32"))
    print("== %s (%dx%d): GI strength %.2f, radius %.2f m, steps %d, rotations %d, multi-bounce %.2f" % (
        os.path.basename(os.path.normpath(folder)), W0, H0, P[0], P[1], int(P[5]), int(P[6]), P[12]))
    sizes = [(W0, H0)] + [r for r in res if r != (W0, H0)]
    out = {}
    try:
        for (w, h) in sizes:
            tag = os.path.join(work, "gi_%dx%d_" % (w, h))
            point(depth, w, h).astype(np.float32).tofile(tag + "depth.f32")
            rgba(point(nrm, w, h)).tofile(tag + "nrm.f32")
            rgba(point(dif, w, h)).tofile(tag + "dif.f32")
            rgba(point(alb, w, h)).tofile(tag + "alb.f32")
            o = os.path.join(work, "out_%dx%d.f32" % (w, h))
            r = subprocess.run([EXE, work, str(w), str(h), str(frames), o], cwd=ROOT, capture_output=True, text=True)
            if r.returncode != 0:
                print(r.stdout, r.stderr)
                raise SystemExit("gi_emu failed")
            hw, hh = (w + 1) // 2, (h + 1) // 2
            out[(w, h)] = np.fromfile(o, np.float32).reshape(hh, hw, 4)
            print("  " + r.stdout.strip())
    finally:
        shutil.rmtree(work, ignore_errors=True)

    # 1) the emulator against the game's own result at the snapshot's resolution
    game = s.srv_texture(ce, 14)
    emu = out[(W0, H0)]
    gv = point(depth, game.shape[1], game.shape[0]) > 0
    lg, le = (game[..., :3] @ LUM)[gv], (emu[..., :3] @ LUM)[gv]
    print("  emulator vs the game's GI target (%dx%d): bounce mean %.4f vs %.4f (ratio %.3f), corr %.3f; "
          "occluded mean %.3f vs %.3f" % (game.shape[1], game.shape[0], le.mean(), lg.mean(), le.mean() / max(lg.mean(), 1e-9),
                                          np.corrcoef(le, lg)[0, 1], emu[..., 3][gv].mean(), game[..., 3][gv].mean()))

    # 2) every resolution against the native one, on the common grid
    view_z = lambda d: s.cb(ce, "cPSScene")[21, 2] / (d - s.cb(ce, "cPSScene")[21, 3])
    zg = to_grid(np.where(depth > 0, view_z(np.where(depth > 0, depth, 1.0)), 0.0))
    geo = to_grid((depth > 0).astype(np.float32)) > 0.999   # cells fully covered by surfaces
    ref = out[(W0, H0)]
    ref_l, ref_o = to_grid(ref[..., :3] @ LUM), to_grid(ref[..., 3])
    print("  %-10s %-12s %-10s %-26s %-28s %s" % ("res", "bounce mean", "vs native", "per-cell ratio p25/50/p75",
                                                 "by distance <10 / 10-40 / >40 m", "AO mean (vs native)"))
    for (w, h), o in out.items():
        l, oc = to_grid(o[..., :3] @ LUM), to_grid(o[..., 3])
        r = l[geo] / np.maximum(ref_l[geo], 1e-6)
        bands = []
        for lo, hi in ((0, 10), (10, 40), (40, 1e9)):
            m = geo & (zg >= lo) & (zg < hi)
            bands.append("%.3f" % (l[m].mean() / max(ref_l[m].mean(), 1e-9)) if m.sum() > 50 else "  -  ")
        print("  %-10s %-12.4f %-10.3f %-26s %-28s %.3f (%.3f)" % (
            "%dx%d" % (w, h), l[geo].mean(), l[geo].mean() / max(ref_l[geo].mean(), 1e-9),
            "%.3f / %.3f / %.3f" % tuple(np.percentile(r, [25, 50, 75])), " / ".join(bands),
            1 - oc[geo].mean(), (1 - oc[geo].mean()) / max(1 - ref_o[geo].mean(), 1e-9)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--res", default="1920x1080,1280x720,960x540")
    ap.add_argument("--frames", type=int, default=8)
    a = ap.parse_args()
    if not os.path.exists(EXE):
        subprocess.run(["cmd", "/c", os.path.join("tests", "emu", "run_gi_emu.bat")], cwd=ROOT, check=True)
    res = [tuple(int(v) for v in r.split("x")) for r in a.res.split(",")]
    for f in a.folders:
        run(f, res, a.frames)


if __name__ == "__main__":
    main()
