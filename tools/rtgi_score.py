"""RTGI v2 scoring (G0): every GI estimator of a frame against the path-traced reference, same quantity and units.

    python tools/rtgi_score.py captures/emu/ref_snap_<time>_ours [more folders] [--png captures/results/rt]

Quantity: ambient irradiance per traced pixel (sky + bounce; Fox's light buffer, before albedo / exposure / tone curve).
  truth          tests/ref/ref_trace.cpp: sky.bin + bounce.bin, mean of the seeds traced (ref_out, ref_out_s2)
  in game now    the snapshot's ambient as our build showed it (ref_in/amb_shown.npy: tools/ref_prepare.py)
  game (Fox)     the paired _fox snapshot's ambient x its AO (if prepared)
  offline        tests/rt/rtgi_v2.cpp: rtgi_<light>_<estimator>.bin, light = game (the hits bring what the game's ray pass
                 reads today: albedo x Fox's light), reflight (the hits bring albedo x the reference's light: the ceiling) or
                 g1 (the hits bring our light memory v2's light, built over frames standing still)
Scores (luminance, surface pixels):
  level        median over pixels of estimator / truth after a 9 x 9 box on both (1 = right brightness; a raw per-pixel median
               is pulled low by the truth's own noise indoors: the shed's 128-sample truth reads 11 % dark that way)
  placed 9     share of pixels within 25 % of the truth after a 9 x 9 box on both (the truth's own two seeds agree to 99 %
               there, so what is left is the estimator's error: blotches, light in the wrong place)
  |log2| 5     mean |log2 ratio| after a 5 x 5 box (0.32 = typically 25 % off, 1 = 2x off)
  r/g, b/g     colour of the mean light (the truth's warmth from coloured bounce shows here)
  detail       correlation of the band 5..31 px (box5 - box31 of log luminance) with the truth's: contact shading and
               light falloff in the right places (1 = all of it, 0 = none)
  crease       |log2| after 9 x 9 boxes and the placed share on pixels within 6 px of a crease or contact (geometric normals
               35 deg apart): where a probe a few pixels away sees more of the world than the pixel (G3's target)
  flicker      offline estimators only: mean |log2| between two runs with different seeds (rtgi_<light>_b_*), after a 3 x 3
               box: what changes from one frame to the next with no history (blotches that crawl); 0.05 = 3.5 %
"""

import argparse
import os

import numpy as np
from PIL import Image, ImageDraw

LUM = np.array([0.2126, 0.7152, 0.0722])


def box(a, n):
    r = n // 2
    c = np.pad(a, r, mode="edge").cumsum(0).cumsum(1)
    c = np.pad(c, ((1, 0), (1, 0)))
    h, w = a.shape
    return (c[n:n + h, n:n + w] - c[:h, n:n + w] - c[n:n + h, :w] + c[:h, :w]) / (n * n)


def load_params(folder):
    p = {}
    for line in open(os.path.join(folder, "ref_in", "params.txt")):
        s = line.split()
        if s:
            p[s[0]] = s[1:]
    return int(p["trace_size"][0]), int(p["trace_size"][1])


def estimators(folder, extra=(), truth_dirs=("ref_out", "ref_out_s2")):
    W, H = load_params(folder)
    ld3 = lambda d, n: np.fromfile(os.path.join(folder, d, n), np.float32).reshape(H, W, 3)
    seeds = [d for d in truth_dirs if os.path.exists(os.path.join(folder, d, "bounce.bin"))]
    truth = np.mean([ld3(d, "sky.bin") + ld3(d, "bounce.bin") for d in seeds], 0)
    est = {}
    est["in game now"] = np.load(os.path.join(folder, "ref_in", "amb_shown.npy")).astype(np.float32)
    fox = folder.replace("_ours", "_fox")
    if fox != folder and os.path.exists(os.path.join(fox, "ref_in", "amb_shown.npy")):
        est["game (Fox)"] = np.load(os.path.join(fox, "ref_in", "amb_shown.npy")).astype(np.float32)
    names = [("game", "base", "baseline, game light"), ("game", "g2", "G2 probes, game light"),
             ("reflight", "base", "baseline, true light"), ("reflight", "g2", "G2 probes, true light"),
             ("g1", "base", "baseline, G1 light"), ("g1", "g2", "G2 probes, G1 light"),
             ("g3", "g2", "G2 + G1 + G3 contact")]
    second = {}
    for light, e, label in names:
        f = os.path.join(folder, "rtgi_%s_%s.bin" % (light, e))
        if os.path.exists(f):
            est[label] = np.fromfile(f, np.float32).reshape(H, W, 4)[..., :3]
        f2 = os.path.join(folder, "rtgi_%s_b_%s.bin" % (light, e))
        if os.path.exists(f2):
            second[label] = np.fromfile(f2, np.float32).reshape(H, W, 4)[..., :3]
    for spec in extra:   # "<tag>=<label>": rtgi_<tag>_g2.bin (and rtgi_<tag>_b_g2.bin for the flicker)
        tag, label = spec.split("=", 1)
        f = os.path.join(folder, "rtgi_%s_g2.bin" % tag)
        if os.path.exists(f):
            est[label] = np.fromfile(f, np.float32).reshape(H, W, 4)[..., :3]
        f2 = os.path.join(folder, "rtgi_%s_b_g2.bin" % tag)
        if os.path.exists(f2):
            second[label] = np.fromfile(f2, np.float32).reshape(H, W, 4)[..., :3]
    valid = np.load(os.path.join(folder, "ref_in", "valid.npy"))
    gn = np.fromfile(os.path.join(folder, "ref_in", "gi_gnrm.bin"), np.float32).reshape(H, W, 4)[..., :3]
    crease = np.zeros((H, W), bool)
    for dy in range(-6, 7, 2):
        for dx in range(-6, 7, 2):
            crease |= (gn * np.roll(np.roll(gn, dy, 0), dx, 1)).sum(-1) < np.cos(np.radians(35))
    est["_crease"] = crease
    alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
    return truth, est, valid, alb, len(seeds), second


def scores(truth, a, v, crease=None):
    lt, la = truth @ LUM, a @ LUM
    lvl = float(np.median(box(la, 9)[v] / np.maximum(box(lt, 9)[v], 1e-9)))
    b9 = np.log2(np.maximum(box(la, 9)[v], 1e-6) / np.maximum(box(lt, 9)[v], 1e-6))
    b5 = np.log2(np.maximum(box(la, 5)[v], 1e-6) / np.maximum(box(lt, 5)[v], 1e-6))
    m = a[v].mean(0)
    ll = lambda x: np.log2(np.maximum(x, 1e-6))
    band = lambda l: box(l, 5) - box(l, 31)
    bt, ba = band(ll(lt)), band(ll(la))
    det = float(np.corrcoef(bt[v], ba[v])[0, 1]) if ba[v].std() > 1e-9 else 0.0
    cr = (0.0, 0.0)
    if crease is not None:
        c9 = np.log2(np.maximum(box(la, 9)[v & crease], 1e-6) / np.maximum(box(lt, 9)[v & crease], 1e-6))
        cr = (float(np.abs(c9).mean()), float((np.abs(c9) < np.log2(1.25)).mean()))
    return {"crease": cr, "level": lvl, "placed9": float((np.abs(b9) < np.log2(1.25)).mean()), "log5": float(np.abs(b5).mean()),
            "rg": float(m[0] / max(m[1], 1e-9)), "bg": float(m[2] / max(m[1], 1e-9)), "detail": det}


def images(name, truth, est, v, alb, out, show=()):
    keys = list(show) or ["in game now", "baseline, game light", "G2 probes, game light", "baseline, true light",
                          "G2 probes, true light"]
    keys = [k for k in keys if k in est]
    lt = (truth * alb) @ LUM
    ex = 0.7 / max(np.percentile(lt[v], 70), 1e-6)

    def tm(x, e):
        return (np.clip(1 - np.exp(-np.maximum(x, 0) * e), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)

    ex2 = 0.7 / max(np.percentile((truth @ LUM)[v], 70), 1e-6)
    for kind, f, e in (("lit", lambda x: x * alb, ex), ("light", lambda x: x, ex2)):
        tiles = [("PATH TRACED (truth)", tm(f(truth), e))] + [(k.upper(), tm(f(est[k]), e)) for k in keys]
        w, h = 640, 360
        img = Image.new("RGB", (w * 3, h * ((len(tiles) + 2) // 3)), (0, 0, 0))
        dr = ImageDraw.Draw(img)
        for i, (label, arr) in enumerate(tiles):
            x, y = (i % 3) * w, (i // 3) * h
            img.paste(Image.fromarray(arr).resize((w, h), Image.BILINEAR), (x, y))
            dr.rectangle([x, y, x + 8 * len(label) + 12, y + 16], fill=(0, 0, 0))
            dr.text((x + 6, y + 3), label, fill=(255, 230, 0))
        p = os.path.join(out, "rtgi_%s_%s.jpg" % (name, kind))
        img.save(p, quality=90)
        print("  wrote %s" % p)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--png", default="")
    ap.add_argument("--extra", nargs="*", default=[], help="<tag>=<label> G2 variants run with tests/rt/rtgi_v2.cpp")
    ap.add_argument("--show", nargs="*", default=[], help="labels for the image grid (default: the main four)")
    ap.add_argument("--truth", default="ref_out,ref_out_s2", help="reference output folders to average (e.g. ref_out_b8)")
    a = ap.parse_args()
    rows = []
    for folder in a.folders:
        folder = folder.rstrip("/\\")
        name = os.path.basename(folder).replace("ref_snap_", "")
        truth, est, v, alb, ns, second = estimators(folder, a.extra, a.truth.split(","))
        print("%s (truth: %d seeds)" % (name, ns))
        crease = est.pop("_crease")
        print("  %-24s %6s %8s %7s %5s %5s %7s %13s %8s" % ("estimator", "level", "placed9", "|log2|5", "r/g", "b/g", "detail",
                                                           "crease", "flicker"))
        t = scores(truth, truth, v)
        print("  %-24s %6.2f %8s %7s %5.2f %5.2f %7s" % ("truth", 1.0, "-", "-", t["rg"], t["bg"], "-"))
        for k, e in est.items():
            s = scores(truth, e, v, crease)
            fl = "-"
            if k in second:
                la, lb = box(e @ LUM, 3), box(second[k] @ LUM, 3)
                fl = "%.3f" % float(np.abs(np.log2(np.maximum(la[v], 1e-6) / np.maximum(lb[v], 1e-6))).mean())
            rows.append((name, k, s))
            print("  %-24s %6.2f %7.0f%% %7.2f %5.2f %5.2f %7.2f %6.2f %4.0f%% %8s" % (
                k, s["level"], 100 * s["placed9"], s["log5"], s["rg"], s["bg"], s["detail"], s["crease"][0],
                100 * s["crease"][1], fl))
        if a.png:
            os.makedirs(a.png, exist_ok=True)
            images(name, truth, est, v, alb, a.png, a.show)


if __name__ == "__main__":
    main()
