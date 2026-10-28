"""Usage (repo root): python tools/gi_split.py . tools   (the three 2026-10-23 outdoor snapshots)
Split the combine's GI target (t14) into the screen-space GI and the voxel GI, then score both strengths vs the truth.

t14 (voxel GI merge ran) = share x SSILVB(bounce strength) + voxel bounce(rt_gi_intensity), share = lerp(0.6, 1,
saturate((z - reach / 2) / (reach / 2))) (voxel_gi_blur_cs). SSILVB at the captured strength comes from the emulator
(tests/emu/gi_emu.cpp, the plugin's own shaders on the snapshot's inputs); the voxel part = t14 - share x SSILVB.
"""
import os
import shutil
import subprocess
import sys

import numpy as np

repo, sp = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.join(repo, "tools"))
sys.path.insert(0, sp)
sys.argv = ["gi_sweep.py", repo]
import gi_res_check as grc  # noqa: E402
import gi_sweep as gs  # noqa: E402
from ref_io import Scene  # noqa: E402
from rtgi_score import scores  # noqa: E402

LUM = np.array([0.2126, 0.7152, 0.0722])
SCENES = ["20261023_131609", "20261023_131632", "20261023_131724"]
REACH, SHARE = 20.0, 0.6


def emulate_ss(folder):
    s = Scene(folder)
    ce, se = s.event("COMBINE"), s.event("SUN")
    depth = s.srv_texture(ce, 11)[..., 0]
    H, W = depth.shape
    work = os.path.join(grc.EMU, "split_" + os.path.basename(folder))
    os.makedirs(work, exist_ok=True)
    try:
        sc = s.cb(ce, "cPSScene").astype(np.float32)[:30]
        sc.tofile(os.path.join(work, "gi_scene.f32"))
        s.cb_raw(s.cb_slots[ce][12]).astype(np.float32).reshape(-1)[:16].tofile(os.path.join(work, "gi_params.f32"))
        tag = os.path.join(work, "gi_%dx%d_" % (W, H))
        depth.astype(np.float32).tofile(tag + "depth.f32")
        grc.rgba(s.srv_texture(se, 0)).tofile(tag + "nrm.f32")
        grc.rgba(s.srv_texture(ce, 9)).tofile(tag + "dif.f32")
        grc.rgba(s.srv_texture(ce, 8)).tofile(tag + "alb.f32")
        o = os.path.join(work, "o.f32")
        subprocess.run([grc.EXE, work, str(W), str(H), "8", o], cwd=repo, check=True, capture_output=True)
        ss = np.fromfile(o, np.float32).reshape((H + 1) // 2, (W + 1) // 2, 4).astype(np.float64)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    game = s.srv_texture(ce, 14).astype(np.float64)
    hh, hw = game.shape[:2]
    cy = np.minimum(np.arange(hh) * 2 + 1, H - 1)
    cx = np.minimum(np.arange(hw) * 2 + 1, W - 1)
    dc = depth[cy][:, cx].astype(np.float64)
    zc = sc[21, 2] / (np.where(dc > 0, dc, 1.0) - sc[21, 3])
    share = np.where(dc > 0, SHARE + (1 - SHARE) * np.clip((zc - REACH * 0.5) / (REACH * 0.5), 0, 1), SHARE)
    return ss, game, share, dc > 0


def main():
    rows = {}
    for t in SCENES:
        folder = os.path.join(repo, "captures", "emu", "ref_snap_%s_ours" % t)
        ss, game, share, geo = emulate_ss(folder)
        vx = game[..., :3] - share[..., None] * ss[..., :3]
        neg = (vx @ LUM)[geo] < -1e-3
        vx = np.maximum(vx, 0.0)
        print("== %s: t14 bounce mean %.4f = screen-space %.4f (x share, %.1f %% of it) + voxel %.4f; voxel part < 0 at %.1f %% "
              "of pixels (clamped); AO emu %.3f vs game %.3f" % (
                  t, (game[..., :3] @ LUM)[geo].mean(), ((share[..., None] * ss[..., :3]) @ LUM)[geo].mean(),
                  100 * ((share[..., None] * ss[..., :3]) @ LUM)[geo].mean() / max((game[..., :3] @ LUM)[geo].mean(), 1e-9),
                  (vx @ LUM)[geo].mean(), 100 * neg.mean(), ss[..., 3][geo].mean(), game[..., 3][geo].mean()))
        d = gs.load(folder)
        H0, W0 = d["size"][1], d["size"][0]
        step = d["step"]
        Ht, Wt = d["g"].shape[:2]
        ys, xs = np.mgrid[0:H0:step, 0:W0:step]
        px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
        gh, gw = game.shape[:2]
        iy, ix = np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)
        ss_t, vx_t, sh_t, a_t = ss[iy, ix, :3], vx[iy, ix], share[iy, ix], game[iy, ix, 3]
        s_cap = d["P"][0, 0]
        v = d["valid"]
        tr = d["truth"].astype(np.float32)
        visf = os.path.join(folder, "ref_out", "vis.bin")
        vis = np.fromfile(visf, np.float32).reshape(tr.shape)[..., 0]
        for k in (0.0, 0.1, 0.2, 0.3, 0.5, 1.0):
            for sv in (0.0, 0.3, 0.75, 1.5, 3.0):
                sh = sh_t if k > 0 else np.ones_like(sh_t)   # voxel GI off: the screen-space bounce kept in full
                g = np.concatenate([sh[..., None] * ss_t * (sv / s_cap) + k * vx_t, a_t[..., None]], -1)
                dd = dict(d)
                dd["g"] = g
                a = gs.rebuild(dd, gi_scale=1.0, ao_src=1, ao_exp=1.0, level_v=1.0).astype(np.float32)
                st, st2 = scores(tr, a, v), scores(tr, a, v & (vis < 0.5))
                rows.setdefault((k, sv), []).append((st["level"], st["placed9"], st["log5"], st2["level"], st["bg"]))
    print("\n%-14s %-12s %-20s %6s %7s %7s %8s  %s" % ("voxel GI", "screen GI", "level per scene", "level", "placed",
                                                     "|log2|", "shade lv", "b/g per scene (truth 1.10 1.56 1.31)"))
    for (k, sv), r in sorted(rows.items()):
        r = np.array(r)
        print("%-14s %-12s %-20s %6.3f %6.1f%% %7.3f %8.3f  %s" % (
            "off" if k == 0 else "x%.1f" % k, "%.2f" % sv, " ".join("%.2f" % x for x in r[:, 0]), np.median(r[:, 0]),
            100 * np.median(r[:, 1]), np.median(r[:, 2]), np.median(r[:, 3]), " ".join("%.2f" % x for x in r[:, 4])))


if __name__ == "__main__":
    main()
