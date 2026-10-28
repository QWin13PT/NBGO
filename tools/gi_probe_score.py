"""ADR-0064 P0: the probe GI prototype (tests/ref/ref_trace.cpp REF_PROBES) against the path tracer, on room snapshots.

Usage (repo root): python tools/gi_probe_score.py captures/emu/ref_snap_<time>_ours [...] [--png <dir>]
                  [--subs probe_out_v10=voxel,probe_out_10y=exact]   (which probe outputs to score; default the P0 set)

Per snapshot and probe spacing (probe_out_10 = 1 m, probe_out_10r = 1 m with relocation, probe_out_05 = 0.5 m; REF_PROBES=<m> ref_trace.exe <dir> 512 4 1 <out>):
  today          the ambient as the combine shows it (the game's fill x our AO + our GI, as captured: tools/gi_sweep.py rebuild)
  probes         what the probes give the pixel (sky + bounce, same quantity as the truth)
  probes x AO    probes x the snapshot's own AO (as the combine applies it: GTAO / bitmask per [gi] ao_source)
Scores against the truth (sky + bounce, both seeds), inside the room (truth sky visibility < 0.5, within 25 m, a probe
reaches the pixel): level, placed (within 25 % after 9 x 9 boxes), |log2| (5 x 5), colour r/g b/g, spread (brightest tenth /
median), detail (band 5..31 px correlation), and on creases (within 6 px of a normal break > 35 deg: corners, contacts):
|log2| and placed there.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.argv, ARGS = [sys.argv[0], os.path.dirname(HERE)], sys.argv[1:]
import gi_sweep as gs  # noqa: E402
from rtgi_score import scores, box, LUM  # noqa: E402

PNG = ARGS[ARGS.index("--png") + 1] if "--png" in ARGS else ""
FOLDERS = [a for a in ARGS if a.startswith("captures") or os.path.isdir(a)]
FOLDERS = [f for f in FOLDERS if f != PNG]
SUBS = ([tuple(e.split("=", 1)) if "=" in e else (e, e) for e in ARGS[ARGS.index("--subs") + 1].split(",")] if "--subs" in ARGS
        else [("probe_out_10", "1 m"), ("probe_out_10r", "1 m relocated"), ("probe_out_10s", "1 m reloc+strict"),
              ("probe_out_10x", "1 m reloc 1024 rays"), ("probe_out_10y", "1 m reloc 4096 rays"), ("probe_out_05r", "0.5 m relocated"),
              ("probe_out_05", "0.5 m")])
FOLDERS = [f for f in FOLDERS if f not in ARGS[ARGS.index("--subs") + 1:ARGS.index("--subs") + 2]] if "--subs" in ARGS else FOLDERS


def ao_use(d):
    P, g = d["P"], d["g"]
    ao_bit = np.clip(1.0 - g[..., 3], 0, 1) ** P[2, 2]
    src = P[2, 3]
    a = d["fox_ao"] if src < 0.5 else (ao_bit if src < 1.5 else d["fox_ao"] * ao_bit)
    share = P[8, 0] if P[8, 0] > 0 else 1.0
    return 1.0 + (a - 1.0) * share


def spread(lum, m):
    b = box(lum, 9)[m]
    return float(np.mean(b[b >= np.percentile(b, 90)]) / max(np.median(b), 1e-9))


def creases(folder, shape):
    H, W = shape
    gn = np.fromfile(os.path.join(folder, "ref_in", "px_gnrm.bin"), np.float32).reshape(H, W, 3)
    c = np.zeros((H, W), bool)
    for dy in range(-6, 7, 2):
        for dx in range(-6, 7, 2):
            c |= (gn * np.roll(np.roll(gn, dy, 0), dx, 1)).sum(-1) < np.cos(np.radians(35))
    return c


def main():
    tiles = []
    for folder in FOLDERS:
        name = os.path.basename(os.path.normpath(folder)).replace("ref_snap_", "")
        d = gs.load(folder)
        tr = d["truth"].astype(np.float32)
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        cr = creases(folder, (H, W))
        today = gs.rebuild(d).astype(np.float32)
        ao = ao_use(d).astype(np.float32)
        alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
        mt = tr[d["valid"] & (vis < 0.5)].mean(0)
        print("== %s: truth in the room r/g %.2f b/g %.2f; our AO mean in the room %.2f" % (
            name, mt[0] / mt[1], mt[2] / mt[1], ao[d["valid"] & (vis < 0.5)].mean()))
        print("   %-26s %6s %7s %6s | %5s %5s %6s %6s | %s" % ("", "level", "placed", "|log2|", "r/g", "b/g", "spread",
                                                              "detail", "corners: |log2|, placed"))
        row = [("PATH TRACED (truth)", tr)]
        first = True
        for sub, lab in SUBS:
            pf = os.path.join(folder, sub, "probe_irr.bin")
            if not os.path.exists(pf):
                continue
            pr = np.fromfile(pf, np.float32).reshape(H, W, 3)
            pw = np.fromfile(os.path.join(folder, sub, "probe_w.bin"), np.float32).reshape(H, W)
            room = d["valid"] & (vis < 0.5) & (d["dist"] < 25) & (pw > 0)
            cands = [("today (game fill + our GI)", today), ("probes %s" % lab, pr), ("probes %s x our AO" % lab, pr * ao[..., None])]
            for vname, a in cands:
                if vname.startswith("today") and not first:
                    continue
                st = scores(tr, a, room, crease=cr)
                m = a[room].mean(0)
                print("   %-26s %6.3f %6.1f%% %6.3f | %5.2f %5.2f %6.2f %6.2f | %.3f, %.0f %%" % (
                    vname, st["level"], 100 * st["placed9"], st["log5"], m[0] / m[1], m[2] / m[1],
                    spread(a @ LUM, room), st["detail"], st["crease"][0], 100 * st["crease"][1]))
                if vname.startswith("today") or vname.endswith("x our AO"):
                    row.append((vname.upper(), a))
            print("   truth spread %.2f, truth on creases = 0 by definition; room pixels %d" % (spread(tr @ LUM, room), room.sum()))
            first = False
        tiles.append((name, row, alb, d["valid"] & (vis < 0.5)))
    if PNG:
        from PIL import Image, ImageDraw
        os.makedirs(PNG, exist_ok=True)
        w, h = 512, 288
        cols = max(len(r) for _, r, _, _ in tiles)
        out = Image.new("RGB", (w * cols, h * len(tiles)))
        dr = ImageDraw.Draw(out)
        for ri, (name, row, alb, room) in enumerate(tiles):
            ref = (row[0][1] * alb) @ LUM
            ex = 0.6 / max(np.percentile(ref[room], 80), 1e-9)   # one exposure per row (the truth's): levels comparable
            for ci, (lab, img) in enumerate(row):
                rgb = np.clip(1 - np.exp(-np.maximum(img * alb, 0) * ex), 0, 1) ** (1 / 2.2)
                out.paste(Image.fromarray((rgb * 255).astype(np.uint8)).resize((w, h), Image.BILINEAR), (ci * w, ri * h))
                dr.rectangle([ci * w, ri * h, ci * w + 7 * len(lab) + 10, ri * h + 15], fill=(0, 0, 0))
                dr.text((ci * w + 5, ri * h + 2), lab, fill=(255, 230, 0))
        p = os.path.join(PNG, "probe_gi_vs_truth.jpg")
        out.save(p, quality=88)
        print("wrote", p)


if __name__ == "__main__":
    main()
