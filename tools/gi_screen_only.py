"""Screen-space GI as the only GI, indoors (2026-10-24, human: "how about a pure screenspace gi, similar to how days gone
remastered did?").

Usage (repo root): python tools/gi_screen_only.py captures/emu/ref_snap_<time>_ours [...]

1. Best fit: the game's ambient x f (x our AO) + our screen-space GI (SSILVB, the plugin's own shaders via
   tests/emu/gi_emu.cpp on the snapshot's inputs) x s, scored against the path tracer's truth (tools/rtgi_score.scores).
2. View dependence: the same pass with the left third of the screen blanked (no depth, no light: as if turned away), scored
   on the right two thirds: how much the light there changes when part of the room leaves the screen.
"""
import os
import shutil
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
FOLDERS = sys.argv[1:]
sys.argv = [sys.argv[0], os.path.dirname(HERE)]
import gi_res_check as grc  # noqa: E402
import gi_sweep as gs  # noqa: E402
from ref_io import Scene  # noqa: E402
from rtgi_score import scores, LUM  # noqa: E402


def run_ss(folder, blank_left=False):
    """The screen GI at the snapshot's own settings (8 frames, multi-bounce), half-res RGBA; optionally left third blanked."""
    s = Scene(folder)
    ce, se = s.event("COMBINE"), s.event("SUN")
    depth = s.srv_texture(ce, 11)[..., 0].copy()
    dif = s.srv_texture(ce, 9).copy()
    H, W = depth.shape
    if blank_left:
        depth[:, : W // 3] = 0.0
        dif[:, : W // 3] = 0.0
    work = os.path.join(grc.EMU, "ssonly_" + os.path.basename(folder) + ("_b" if blank_left else ""))
    os.makedirs(work, exist_ok=True)
    try:
        s.cb(ce, "cPSScene").astype(np.float32)[:30].tofile(os.path.join(work, "gi_scene.f32"))
        s.cb_raw(s.cb_slots[ce][12]).astype(np.float32).reshape(-1)[:16].tofile(os.path.join(work, "gi_params.f32"))
        tag = os.path.join(work, "gi_%dx%d_" % (W, H))
        depth.astype(np.float32).tofile(tag + "depth.f32")
        grc.rgba(s.srv_texture(se, 0)).tofile(tag + "nrm.f32")
        grc.rgba(dif).tofile(tag + "dif.f32")
        grc.rgba(s.srv_texture(ce, 8)).tofile(tag + "alb.f32")
        o = os.path.join(work, "o.f32")
        subprocess.run([grc.EXE, work, str(W), str(H), "8", o], cwd=os.path.dirname(HERE), check=True, capture_output=True)
        return np.fromfile(o, np.float32).reshape((H + 1) // 2, (W + 1) // 2, 4).astype(np.float64), (W, H)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def to_trace(img, d, size):
    W0, H0 = size
    step = d["step"]
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    gh, gw = img.shape[:2]
    return img[np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)]


def main():
    for folder in FOLDERS:
        name = os.path.basename(os.path.normpath(folder)).replace("ref_snap_", "")
        d = gs.load(folder)
        tr = d["truth"].astype(np.float32)
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        room = d["valid"] & (vis < 0.5) & (d["dist"] < 25)
        ss, size = run_ss(folder)
        ss_t = to_trace(ss, d, size)
        s_cap = d["P"][0, 0]
        print("== %s (screen GI captured at strength %.1f)" % (name, s_cap))
        best = []
        for f in (1.0, 0.5, 0.3, 0.2, 0.1):
            for sv in (2.1, 6.0, 12.0, 20.0, 30.0):
                g = np.concatenate([ss_t[..., :3] * (sv / s_cap), ss_t[..., 3:4]], -1)
                a = gs.rebuild(dict(d, g=g, fox_amb=d["fox_amb"] * f), gi_scale=1.0).astype(np.float32)
                st = scores(tr, a, room)
                best.append((st["placed9"], f, sv, st["level"], st["log5"]))
        best.sort(reverse=True)
        print("   best five (game ambient x f, screen GI strength s): " + "; ".join(
            "placed %.1f %% (f %.1f, s %.1f) level %.2f |log2| %.2f" % (p * 100, f, sv, lv, lg) for p, f, sv, lv, lg in best[:5]))
        # view dependence: left third blanked, scored on the right two thirds
        ssb, _ = run_ss(folder, blank_left=True)
        ssb_t = to_trace(ssb, d, size)
        right = room.copy()
        right[:, : int(W / 3 + 8)] = False   # a margin past the cut
        lf, lsv = best[0][1], best[0][2]
        mk = lambda x: gs.rebuild(dict(d, g=np.concatenate([x[..., :3] * (lsv / s_cap), x[..., 3:4]], -1),
                                       fox_amb=d["fox_amb"] * lf), gi_scale=1.0).astype(np.float32)
        a_full, a_cut = mk(ss_t), mk(ssb_t)
        st_full, st_cut = scores(tr, a_full, right), scores(tr, a_cut, right)
        ch = np.abs(np.log2(np.maximum(a_cut @ LUM, 1e-6) / np.maximum(a_full @ LUM, 1e-6)))[right]
        gi_ch = np.abs(np.log2(np.maximum(ssb_t[..., :3] @ LUM, 1e-6) / np.maximum(ss_t[..., :3] @ LUM, 1e-6)))[right]
        print("   turned away (left third off screen), on the right two thirds at the best fit: placed %.1f -> %.1f %%;"
              " the shown ambient changes > 3 %% on %.1f %%, > 10 %% on %.1f %% of the pixels; the screen GI itself changes"
              " > 10 %% on %.1f %%, median %.0f %%" % (
                  100 * st_full["placed9"], 100 * st_cut["placed9"], 100 * (2 ** ch - 1 > 0.03).mean(),
                  100 * (2 ** ch - 1 > 0.10).mean(), 100 * (2 ** gi_ch - 1 > 0.10).mean(), 100 * np.median(2 ** gi_ch - 1)))


if __name__ == "__main__":
    main()
