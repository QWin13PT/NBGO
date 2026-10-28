"""ADR-0064 P2: the probe GI outdoors vs today's GI, on the three 2026-10-23 outdoor snapshots, against the path tracer.

Usage (repo root): python tools/gi_probe_outdoor.py [--subs probe_out_10y=exact,probe_out_k10y=bricks] [--png <dir>]
                                                  [--scenes 20261025_124851,...]   (default: the three 2026-10-23 scenes)

today      the shade as tools/gi_split.py rebuilds it (the game's fill x the AO stand-in + the screen-space GI at the
           install's 1.5 + the voxel GI x k): k 0.2 = the 2026-10-23 fit, k 0.3 = the human's install now
probes     what the probes give the pixel (sky + bounce, the truth's quantity); x AO = times the AO stand-in, as today's fill
mixed      probes where a probe reaches the pixel, today (k 0.2) elsewhere (the volume's edge: no fade here)
Masks: "reach" = valid pixels a probe reaches, split into open (truth sky visibility >= 0.5) and covered (< 0.5); "all" = every
valid pixel (mixed and today only). Scores as tools/rtgi_score.py: level (median ratio), placed (within 25 % after 9 x 9
boxes), |log2| (5 x 5), b/g colour.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
ARGS = sys.argv[1:]
sys.argv = ["gi_split.py", REPO, HERE]
import gi_split as gsp  # noqa: E402
import gi_sweep as gs  # noqa: E402
from rtgi_score import scores, LUM  # noqa: E402

SUBS = ([tuple(e.split("=", 1)) if "=" in e else (e, e) for e in ARGS[ARGS.index("--subs") + 1].split(",")] if "--subs" in ARGS
        else [("probe_out_10y", "exact"), ("probe_out_k10y", "bricks")])
PNG = ARGS[ARGS.index("--png") + 1] if "--png" in ARGS else ""
if "--scenes" in ARGS:
    gsp.SCENES = ARGS[ARGS.index("--scenes") + 1].split(",")
SV = 1.5   # [gi] intensity in the human's install (screen-space GI)


def today_parts(folder):
    """The pieces gi_split.py rebuilds the shade from, at the trace resolution."""
    ss, game, share, geo = gsp.emulate_ss(folder)
    vx = np.maximum(game[..., :3] - share[..., None] * ss[..., :3], 0.0)
    d = gs.load(folder)
    H0, W0 = d["size"][1], d["size"][0]
    step = d["step"]
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    gh, gw = game.shape[:2]
    iy, ix = np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)
    return d, ss[iy, ix, :3], vx[iy, ix], share[iy, ix], game[iy, ix, 3]


def today(d, ss_t, vx_t, sh_t, a_t, k):
    g = np.concatenate([sh_t[..., None] * ss_t * (SV / d["P"][0, 0]) + k * vx_t, a_t[..., None]], -1)
    dd = dict(d)
    dd["g"] = g
    return gs.rebuild(dd, gi_scale=1.0, ao_src=1, ao_exp=1.0, level_v=1.0).astype(np.float32)


def main():
    tiles = []
    rows = {}
    for t in gsp.SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        d, ss_t, vx_t, sh_t, a_t = today_parts(folder)
        tr = d["truth"].astype(np.float32)
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        v = d["valid"]
        t2, t3 = today(d, ss_t, vx_t, sh_t, a_t, 0.2), today(d, ss_t, vx_t, sh_t, a_t, 0.3)
        ao = np.clip(1.0 - a_t, 0, 1).astype(np.float32)
        print("== %s: valid px %d, open %.0f %% (truth sky visibility >= 0.5)" % (t, v.sum(), 100 * (v & (vis >= 0.5)).sum() / v.sum()))
        print("   %-24s %-7s %6s %7s %6s %5s" % ("", "mask", "level", "placed", "|log2|", "b/g"))

        def show(lab, a, m, key):
            if m.sum() < 1000:
                return
            st = scores(tr, a, m)
            mm = a[m].mean(0)
            print("   %-24s %-7s %6.3f %6.1f%% %6.3f %5.2f" % (lab, key, st["level"], 100 * st["placed9"], st["log5"], mm[2] / mm[1]))
            rows.setdefault((lab, key), []).append((st["level"], st["placed9"], st["log5"]))

        tr_m = tr[v].mean(0)
        print("   truth b/g %.2f; covered pixels %d" % (tr_m[2] / tr_m[1], (v & (vis < 0.5)).sum()))
        show("today voxel 0.2 (fit)", t2, v, "all")
        show("today voxel 0.3 (now)", t3, v, "all")
        row = [("PATH TRACED", tr), ("TODAY VOXEL 0.2", t2)]
        for sub, lab in SUBS:
            pf = os.path.join(folder, sub, "probe_irr.bin")
            if not os.path.exists(pf):
                print("   (no %s)" % sub)
                continue
            pr = np.fromfile(pf, np.float32).reshape(H, W, 3)
            pw = np.fromfile(os.path.join(folder, sub, "probe_w.bin"), np.float32).reshape(H, W)
            reach = v & (pw > 0)
            print("   -- %s: probes reach %.0f %% of the valid pixels" % (lab, 100 * reach.sum() / v.sum()))
            mixed = np.where((pw > 0)[..., None], pr, t2)
            for key, m in (("reach", reach), ("open", reach & (vis >= 0.5)), ("covered", reach & (vis < 0.5))):
                if m.sum() >= 1000:
                    mt = tr[m].mean(0)
                    print("   %-24s %-7s %29s %5.2f" % ("truth", key, "", mt[2] / mt[1]))
                show("today voxel 0.2", t2, m, key)
                show("probes " + lab, pr, m, key)
                show("probes %s x AO" % lab, pr * ao[..., None], m, key)
            show("mixed " + lab, mixed, v, "all")
            row.append(("PROBES " + lab.upper(), mixed))
        alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
        tiles.append((t, row, alb, v))
    print("\nmedian of the scenes:")
    for (lab, key), r in rows.items():
        r = np.array(r)
        if len(r) == len(gsp.SCENES):
            print("   %-24s %-7s level %.3f placed %5.1f %% |log2| %.3f" % (lab, key, np.median(r[:, 0]), 100 * np.median(r[:, 1]),
                                                                      np.median(r[:, 2])))
    if PNG:
        from PIL import Image, ImageDraw
        os.makedirs(PNG, exist_ok=True)
        w, h = 512, 288
        cols = max(len(r) for _, r, _, _ in tiles)
        out = Image.new("RGB", (w * cols, h * len(tiles)))
        dr = ImageDraw.Draw(out)
        for ri, (name, row, alb, v) in enumerate(tiles):
            ref = (row[0][1] * alb) @ LUM
            ex = 0.6 / max(np.percentile(ref[v], 80), 1e-9)
            for ci, (lab, img) in enumerate(row):
                rgb = np.clip(1 - np.exp(-np.maximum(img * alb, 0) * ex), 0, 1) ** (1 / 2.2)
                out.paste(Image.fromarray((rgb * 255).astype(np.uint8)).resize((w, h), Image.BILINEAR), (ci * w, ri * h))
                dr.rectangle([ci * w, ri * h, ci * w + 7 * len(lab) + 10, ri * h + 15], fill=(0, 0, 0))
                dr.text((ci * w + 5, ri * h + 2), lab, fill=(255, 230, 0))
        p = os.path.join(PNG, "probe_gi_outdoor.jpg")
        out.save(p, quality=88)
        print("wrote", p)


if __name__ == "__main__":
    main()
