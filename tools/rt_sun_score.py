"""RT stage R2 (ray-traced sun shadows), offline score (2026-10-20).

Sun visibility per traced pixel, against the path-traced truth (tests/ref/ref_trace.cpp ref_out/vis.bin z: every captured
triangle, alpha-cut cards at their measured opacity), by distance band:
  today        the game as shown: its direct light / N.L (ref_in/gi_direct.bin), normalised to 1 where the truth is lit
               near; the shadow maps reach ~100 m, past them Fox's distant pass has no shadow at all
  rays         the game's ray pass (rt_vis_cs.cso) sun rays everywhere (tests/rt/rtgi2_ingame.exe, MGSVCS_IG_SUN -> rtsun_<tag>.bin)
  R2a          today up to --near m, the rays past --far m, blended in between (the near pass's own range fade hands over)
Scores per band: placed = |estimate - truth| < 0.25; lit-wrong = truth < 0.5 but estimate > 0.7; dark-wrong = truth > 0.7
but estimate < 0.5. --png writes the visibility maps and an approximate relit preview of the frame.

    python tools/rt_sun_score.py captures/emu/ref_snap_<time>_ours [more] --tag sun4 [--near 80 --far 120] [--png <dir>]
"""
import argparse
import os

import numpy as np
from PIL import Image, ImageDraw

LUM = np.array([0.2125, 0.7154, 0.0721])
BANDS = ((0, 50), (50, 100), (100, 200), (200, 1e9))


def load(folder, tag, W=1280, H=720):
    ri = os.path.join(folder, "ref_in")
    ch = os.path.getsize(os.path.join(ri, "gi_direct.bin")) // (W * H * 4)
    direct = np.fromfile(os.path.join(ri, "gi_direct.bin"), np.float32).reshape(H, W, ch)[..., :3] @ LUM
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    valid = np.load(os.path.join(ri, "valid.npy"))
    ndl = np.load(os.path.join(ri, "ndl.npy"))
    truth = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 2]
    rays = np.fromfile(os.path.join(folder, "rtsun_%s.bin" % tag), np.float32).reshape(H, W)
    amb = np.load(os.path.join(ri, "amb_shown.npy")) @ LUM
    m = valid & (ndl > 0.1)
    r = direct / np.maximum(ndl, 1e-6)
    ref = np.median(r[m & (truth > 0.99) & (dist < 50)])
    today = np.clip(r / max(ref, 1e-9), 0.0, 1.0)
    return dict(direct=direct, dist=dist, valid=valid, ndl=ndl, truth=truth, rays=rays, today=today, amb=amb, m=m)


def r2a(d, near, far):
    t = np.clip((d["dist"] - near) / max(far - near, 1e-3), 0.0, 1.0)
    rays = np.where(d["rays"] >= 0.0, d["rays"], d["today"])
    return d["today"] * (1.0 - t) + rays * t


def score(est, truth, m):
    e, tv = est[m], truth[m]
    return (100.0 * np.mean(np.abs(e - tv) < 0.25), 100.0 * np.mean((tv < 0.5) & (e > 0.7)), 100.0 * np.mean((tv > 0.7) & (e < 0.5)))


def to_img(v):
    return Image.fromarray((np.clip(np.nan_to_num(v), 0, 1) * 255).astype(np.uint8))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--tag", default="sun4")
    ap.add_argument("--near", type=float, default=80.0)
    ap.add_argument("--far", type=float, default=120.0)
    ap.add_argument("--png", default="")
    a = ap.parse_args()
    for f in a.folders:
        d = load(f, a.tag)
        name = os.path.basename(os.path.normpath(f)).replace("ref_snap_", "")
        ests = {"today": d["today"], "rays (%s)" % a.tag: np.where(d["rays"] >= 0, d["rays"], 1.0),
                "R2a (%g-%g m)" % (a.near, a.far): r2a(d, a.near, a.far)}
        print("%s: placed (within 0.25) / lit where the truth is shadowed / shadowed where the truth is lit, by distance" % name)
        print("  %-18s" % "estimator" + "".join("  %13s" % ("%d-%s m" % (lo, "inf" if hi > 1e8 else "%d" % hi)) for lo, hi in BANDS))
        for k, e in ests.items():
            row = "  %-18s" % k
            for lo, hi in BANDS:
                m = d["m"] & (d["dist"] >= lo) & (d["dist"] < hi)
                row += "  %13s" % ("%3.0f/%4.1f/%4.1f" % score(e, d["truth"], m) if m.sum() > 50 else "-")
            print(row)
        if a.png:
            os.makedirs(a.png, exist_ok=True)
            H, W = d["truth"].shape
            v = d["valid"]
            panels = [("truth (path traced)", np.where(v, d["truth"], 1.0)), ("today (game)", np.where(v, d["today"], 1.0)),
                      ("R2a", np.where(v, ests["R2a (%g-%g m)" % (a.near, a.far)], 1.0))]
            sheet = Image.new("L", (W // 2 * 3, H // 2 + 20), 0)
            for i, (t, img) in enumerate(panels):
                im = to_img(img).resize((W // 2, H // 2))
                sheet.paste(im, (i * W // 2, 20))
                ImageDraw.Draw(sheet).text((i * W // 2 + 6, 4), t, fill=230)
            sheet.save(os.path.join(a.png, "%s_sunvis.png" % name))
            # approximate relit preview: the shown frame x (ambient + direct x R2a / today) / (ambient + direct), gamma 2.2
            fin = os.path.join(f, "final.bmp")
            if os.path.exists(fin):
                img = Image.open(fin).convert("RGB")
                fr = np.asarray(img.resize((W, H)), np.float32) / 255.0
                L0 = d["amb"] + d["direct"]
                Ln = d["amb"] + d["direct"] * np.where(d["today"] > 0.05, ests["R2a (%g-%g m)" % (a.near, a.far)] / np.maximum(d["today"], 0.05), 1.0)
                k = np.where(v & (L0 > 1e-6), np.clip(Ln / np.maximum(L0, 1e-6), 0.0, 1.5), 1.0) ** (1.0 / 2.2)
                out = np.clip(fr * k[..., None], 0, 1)
                both = Image.new("RGB", (W, H // 2 + 20), (0, 0, 0))
                both.paste(img.resize((W // 2, H // 2)), (0, 20))
                both.paste(Image.fromarray((out * 255).astype(np.uint8)).resize((W // 2, H // 2)), (W // 2, 20))
                dr = ImageDraw.Draw(both)
                dr.text((6, 4), "today (as shown in game)", fill=(255, 230, 120))
                dr.text((W // 2 + 6, 4), "R2a: ray-traced sun shadows past %g m (approximate preview)" % a.near, fill=(255, 230, 120))
                both.save(os.path.join(a.png, "%s_preview.png" % name))


if __name__ == "__main__":
    main()
