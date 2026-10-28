"""Usage (repo root): python tools/gi_interior.py . tools [--png captures/results/interior_gi_1024]
Interior bounce vs the path tracer (2026-10-24): the two room snapshots 20261024_103702 / _103725.

    python interior_gi.py <repo> <scratchpad> [--png <dir>]

Splits the combine's GI target into the screen-space GI (emulated, tests/emu/gi_emu.cpp) and the voxel GI (the rest, as
gi_split.py), then rebuilds the ambient as the combine shows it with other strengths and scores it against the truth
(sky + bounce): level, placed, |log2|; the spread of light across the room (how much brighter the brightest tenth of the room
is than its darkest half: a room lit by a patch has a strong gradient, a flat ambient none); the colour (r/g, b/g); and the
share of the room's light that is bounce (truth) vs GI (ours).
"""
import os
import sys

import numpy as np

repo, sp = sys.argv[1], sys.argv[2]
PNG = sys.argv[sys.argv.index("--png") + 1] if "--png" in sys.argv else ""
sys.path.insert(0, os.path.join(repo, "tools"))
sys.path.insert(0, sp)
sys.argv = ["gi_split.py", repo, sp]
import gi_split as gsp  # noqa: E402
import gi_sweep as gs  # noqa: E402
from rtgi_score import scores, box, LUM  # noqa: E402

SCENES = ["20261024_103702", "20261024_103725"]


def spread(lum, m):
    """How unevenly the light falls: mean of the brightest 10 % over the median of the room (box 9 first)."""
    b = box(lum, 9)[m]
    return float(np.mean(b[b >= np.percentile(b, 90)]) / max(np.median(b), 1e-9))


def main():
    rows = []
    imgs = {}
    for t in SCENES:
        folder = os.path.join(repo, "captures", "emu", "ref_snap_%s_ours" % t)
        ss, game, share, geo = gsp.emulate_ss(folder)
        vx = np.maximum(game[..., :3] - share[..., None] * ss[..., :3], 0.0)
        d = gs.load(folder)
        H0, W0 = d["size"][1], d["size"][0]
        step = d["step"]
        ys, xs = np.mgrid[0:H0:step, 0:W0:step]
        px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
        gh, gw = game.shape[:2]
        iy, ix = np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)
        ss_t, vx_t, sh_t, a_t = ss[iy, ix, :3], vx[iy, ix], share[iy, ix], game[iy, ix, 3]
        P = d["P"]
        s_cap = P[0, 0]
        v = d["valid"]
        tr = d["truth"].astype(np.float32)
        ro = os.path.join(folder, "ref_out")
        H, W = tr.shape[:2]
        bounce = np.fromfile(os.path.join(ro, "bounce.bin"), np.float32).reshape(H, W, 3)
        vis = np.fromfile(os.path.join(ro, "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        room = v & (vis < 0.5) & (d["dist"] < 25)
        print("== %s: %dx%d, GI strength %.2f (screen), voxel part from t14; room pixels %.1f %% of the picture" % (
            t, W0, H0, s_cap, 100 * room.sum() / v.sum()))
        print("   t14 bounce mean (room): screen %.4f x share, voxel %.4f; Fox ambient %.4f; truth: sky %.4f + bounce %.4f" % (
            (ss_t @ LUM)[room].mean(), (vx_t @ LUM)[room].mean(), (d["fox_amb"] @ LUM)[room].mean(),
            ((tr - bounce) @ LUM)[room].mean(), (bounce @ LUM)[room].mean()))
        lt = tr @ LUM
        mt = tr[room].mean(0)
        print("   truth in the room: spread %.2f, colour r/g %.2f b/g %.2f; bounce is %.0f %% of its light" % (
            spread(lt, room), mt[0] / mt[1], mt[2] / mt[1], 100 * (bounce @ LUM)[room].sum() / max(lt[room].sum(), 1e-9)))
        fox0 = gs.rebuild(dict(d, g=np.concatenate([0 * ss_t, a_t[..., None]], -1)), gi_scale=1.0)
        variants = [("no GI at all (Fox's ambient x AO)", fox0)]
        for k in (0.3, 0.6, 1.0, 2.0, 3.0):
            for sv in (s_cap,):
                g = np.concatenate([sh_t[..., None] * ss_t * (sv / s_cap) + (k / 0.3) * vx_t, a_t[..., None]], -1)
                variants.append(("voxel %.1f, screen %.1f%s" % (k, sv, " (as captured)" if k == 0.3 else ""),
                                 gs.rebuild(dict(d, g=g), gi_scale=1.0)))
        for sv in (2.1, 6.0, 12.0):
            g = np.concatenate([ss_t * (sv / s_cap), a_t[..., None]], -1)
            variants.append(("voxel off, screen %.1f" % sv, gs.rebuild(dict(d, g=g), gi_scale=1.0)))
        print("   %-40s %6s %7s %7s | %6s %5s %5s | %s" % ("ours", "level", "placed", "|log2|", "spread", "r/g", "b/g",
                                                          "GI share of the room's light"))
        for name, a in variants:
            a = a.astype(np.float32)
            st = scores(tr, a, room)
            la = a @ LUM
            m = a[room].mean(0)
            gi_part = la - (fox0.astype(np.float32) @ LUM)
            print("   %-40s %6.3f %6.1f%% %7.3f | %6.2f %5.2f %5.2f | %.0f %%" % (
                name, st["level"], 100 * st["placed9"], st["log5"], spread(la, room), m[0] / m[1], m[2] / m[1],
                100 * gi_part[room].sum() / max(la[room].sum(), 1e-9)))
            rows.append((t, name, st["level"], st["placed9"], st["log5"], spread(la, room)))
        imgs[t] = (tr, variants, room, np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float64))
    if PNG:
        from PIL import Image, ImageDraw
        os.makedirs(PNG, exist_ok=True)
        tiles_all = []
        for t, (tr, variants, room, alb) in imgs.items():
            pick = [("PATH TRACED (truth)", tr), ("NO GI (game's ambient x AO)", variants[0][1]),
                    ("VOXEL 0.3 (yours)", variants[1][1]), ("VOXEL 1.0", variants[3][1]), ("VOXEL 3.0", variants[5][1])]
            row = []
            for lab, img in pick:
                lit = (img * alb) @ LUM
                ex = 0.6 / max(np.percentile(lit[room], 80), 1e-9)   # each tile exposed to its own room: shows the shape
                rgb = np.clip(1 - np.exp(-np.maximum(img * alb, 0) * ex), 0, 1) ** (1 / 2.2)
                row.append((lab, (rgb * 255).astype(np.uint8)))
            tiles_all.append((t, row))
        w, h = 512, 288
        out = Image.new("RGB", (w * 5, h * len(tiles_all)))
        dr = ImageDraw.Draw(out)
        for r, (t, row) in enumerate(tiles_all):
            for c, (lab, arr) in enumerate(row):
                out.paste(Image.fromarray(arr).resize((w, h), Image.BILINEAR), (c * w, r * h))
                dr.rectangle([c * w, r * h, c * w + 7 * len(lab) + 10, r * h + 15], fill=(0, 0, 0))
                dr.text((c * w + 5, r * h + 2), lab, fill=(255, 230, 0))
        p = os.path.join(PNG, "interior_gi_shape.jpg")
        out.save(p, quality=88)
        print("wrote", p)


if __name__ == "__main__":
    main()
