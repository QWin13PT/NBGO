"""Compare Fox's lighting (or ours) with the offline reference (ADR-0040 R3 / R4).

    python tools/ref_compare.py captures/emu/ref_sky_sun_clear_day [--seed2 <ref_out dir of a second seed>]

Reads <dir>/ref_in/*.npy (Fox's terms at the traced pixels) and <dir>/ref_out/*.bin (tests/ref/ref_trace.cpp).
Prints the gates and the scores, writes PNGs to <dir>/ref_png/ and appends a summary row to bench_report.md
only with --report.

All numbers are irradiance in Fox's light-buffer units (before albedo, exposure and tonemap).
  R3 sky gate   open ground (Fox: no probe, w = 1; reference: sky visibility > 0.95): reference sky / Fox sky(N)
  R3 sun gate   pixels where both see the sun: reference sun / Fox sun; shadow agreement
  R4 ambient    Fox ambient vs reference (sky + bounce): median log2 ratio, share within +-25 %, per distance band
"""

from __future__ import annotations

import argparse
import os

import numpy as np
from PIL import Image


def load_out(d, name, shape):
    return np.fromfile(os.path.join(d, name), np.float32).reshape(*shape, 3)


def tonemap(x, exposure):
    y = 1.0 - np.exp(-np.maximum(x, 0) * exposure)
    return (np.clip(y, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)


def ratio_png(r, valid):
    """log2(ratio) in [-2, 2]: blue = too dark, white = right, red = too bright, black = no surface."""
    t = np.clip(np.log2(np.maximum(r, 1e-6)) / 2.0, -1, 1)
    img = np.ones(r.shape + (3,))
    img[..., 0] = np.where(t < 0, 1 + t, 1)
    img[..., 1] = 1 - np.abs(t)
    img[..., 2] = np.where(t > 0, 1 - t, 1)
    img[~valid] = 0
    return (img * 255).astype(np.uint8)


def stats(fox, ref, m):
    lf, lr = fox[m].sum(-1), ref[m].sum(-1)
    ok = (lr > 1e-4) & (lf > 1e-4)
    if ok.sum() == 0:
        return None
    lg = np.log2(lf[ok] / lr[ok])
    return {"n": int(ok.sum()), "median_ratio": float(2 ** np.median(lg)), "within25": float((np.abs(lg) < np.log2(1.25)).mean()),
            "mean_abs_log2": float(np.abs(lg).mean()), "too_dark50": float((lg < -1).mean()), "too_bright2x": float((lg > 1).mean())}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--seed2", default="")
    ap.add_argument("--report", action="store_true")
    a = ap.parse_args()
    ri, ro = os.path.join(a.folder, "ref_in"), os.path.join(a.folder, "ref_out")
    valid = np.load(os.path.join(ri, "valid.npy"))
    shape = valid.shape
    fox_amb, fox_sun = np.load(os.path.join(ri, "fox_amb.npy")), np.load(os.path.join(ri, "fox_sun.npy"))
    fox_lamps = np.load(os.path.join(ri, "fox_lamps.npy"))
    sky_n = np.load(os.path.join(ri, "fox_sky_n.npy"))
    probe_w, shmask = np.load(os.path.join(ri, "fox_probe_w.npy")), np.load(os.path.join(ri, "fox_sh_mask.npy"))
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    sun, sky, bounce = (load_out(ro, n, shape) for n in ("sun.bin", "sky.bin", "bounce.bin"))
    lamps, vis = load_out(ro, "lamps.bin", shape), load_out(ro, "vis.bin", shape)
    ref_amb = sky + bounce
    name = os.path.basename(os.path.normpath(a.folder))
    print("== %s: %d surface pixels" % (name, valid.sum()))

    # convergence (two seeds)
    if a.seed2:
        sky2, b2 = load_out(a.seed2, "sky.bin", shape), load_out(a.seed2, "bounce.bin", shape)
        st = stats(ref_amb, sky2 + b2, valid)
        print("convergence (seed A vs B, ambient): median ratio %.4f, mean |log2| %.4f (gate: median within 2 %%)" % (
            st["median_ratio"], st["mean_abs_log2"]))

    # R3 sky gate
    open_ = valid & (probe_w > 0.99) & (shmask < 0.01) & (vis[..., 0] > 0.95)
    if open_.sum() > 50:
        r = sky[open_].sum(-1) / np.maximum(sky_n[open_].sum(-1), 1e-6)
        rf = fox_amb[open_].sum(-1) / np.maximum(sky_n[open_].sum(-1), 1e-6)
        print("R3 sky gate: %d open-sky pixels; reference sky / Fox sky(N) median %.3f (p10 %.3f, p90 %.3f); "
              "Fox ambient / sky(N) median %.3f (gate: 0.95 .. 1.05)" % (
                  open_.sum(), np.median(r), np.percentile(r, 10), np.percentile(r, 90), np.median(rf)))
    else:
        print("R3 sky gate: too few open-sky pixels (%d)" % open_.sum())

    # R3 sun gate
    fs, rs = fox_sun.sum(-1), sun.sum(-1)
    both = valid & (fs > 1e-3) & (rs > 1e-3)
    if both.sum() > 50:
        rr = fs[both] / rs[both]
        ndl = np.load(os.path.join(ri, "ndl.npy"))
        pr = open(os.path.join(ri, "params.txt")).read().split()
        sun_lum = sum(float(x) for x in pr[pr.index("sun_col") + 1: pr.index("sun_col") + 4])
        sel = valid & (ndl > 0.05)  # every surface facing the sun
        lit_ref = vis[..., 2] > 0.5
        lit_fox = fs > 0.5 * ndl * sun_lum
        agree = (lit_ref == lit_fox)[sel].mean()
        print("R3 sun gate: Fox sun / reference sun where both lit: median %.3f (gate 0.95 .. 1.05); "
              "shadow agreement %.1f %% of the %d pixels facing the sun; ref lit + Fox shadowed %.1f %%, ref shadowed + Fox lit %.1f %%" % (
                  np.median(rr), 100 * agree, sel.sum(), 100 * (lit_ref & ~lit_fox)[sel].mean(), 100 * (~lit_ref & lit_fox)[sel].mean()))

    # R3 lamp gate: Fox's lamp light (everything added after the sun passes) vs the reference's lamps
    fl, rl = fox_lamps.sum(-1), lamps.sum(-1)
    both = valid & (fl > 1e-3) & (rl > 1e-3)
    if both.sum() > 50:
        rr = fl[both] / rl[both]
        lit_area = valid & ((fl > 1e-3) | (rl > 1e-3))
        print("R3 lamp gate: %d pixels lit by both; Fox / reference median %.3f (p25 %.3f, p75 %.3f) (gate 0.9 .. 1.1); "
              "lit by Fox only %.1f %%, by the reference only %.1f %% of the lamp-lit pixels" % (
                  both.sum(), np.median(rr), np.percentile(rr, 25), np.percentile(rr, 75),
                  100 * ((fl > 1e-3) & (rl <= 1e-3))[lit_area].mean(), 100 * ((rl > 1e-3) & (fl <= 1e-3))[lit_area].mean()))

    # R4: Fox ambient vs reference
    fox_ao = np.load(os.path.join(ri, "fox_ao.npy"))
    fox_shown = fox_amb * fox_ao[..., None]
    if os.path.exists(os.path.join(ri, "amb_shown.npy")):
        fox_shown = np.load(os.path.join(ri, "amb_shown.npy"))   # ours: the combine copy's AO / GI maths (ref_prepare.py)
    mod = os.path.exists(os.path.join(ri, "mod_active.npy")) and int(np.load(os.path.join(ri, "mod_active.npy"))[0]) == 1
    mode_f = os.path.join(ri, "mode.txt")
    mode = open(mode_f).read().strip() if os.path.exists(mode_f) else "fox"
    print("build in the capture: %s, mode %s" % ("OURS (mod active)" if mod else "Fox (vanilla)", mode))
    rows = []
    for label, fox in (("Fox ambient (light buffer, before AO)", fox_amb), ("Fox ambient x Fox AO (as shown)", fox_shown)):
        print("R4 %s / reference (sky + bounce):" % label)
        for lo, hi in ((0, 10), (10, 40), (40, 150), (150, 1e9)):
            m = valid & (dist >= lo) & (dist < hi)
            st = stats(fox, ref_amb, m)
            if st:
                print("  %5.0f-%-5s m: n %7d  median ratio %.2f  within +-25 %% %5.1f %%  <half %5.1f %%  >2x %5.1f %%" % (
                    lo, "inf" if hi > 1e8 else "%.0f" % hi, st["n"], st["median_ratio"], 100 * st["within25"],
                    100 * st["too_dark50"], 100 * st["too_bright2x"]))
        st = stats(fox, ref_amb, valid)
        if st:
            print("  all       : median ratio %.2f, within +-25 %% %.1f %%, mean |log2| %.3f" % (
                st["median_ratio"], 100 * st["within25"], st["mean_abs_log2"]))
            rows.append((label, st))
    print("  reference split: sky %.3f, bounce %.3f (mean luminance over surfaces); Fox lamps term mean %.4f, ref lamps %.4f" % (
        sky[valid].sum(-1).mean(), bounce[valid].sum(-1).mean(), fox_lamps[valid].sum(-1).mean(), lamps[valid].sum(-1).mean()))

    png = os.path.join(a.folder, "ref_png")
    os.makedirs(png, exist_ok=True)
    expo = 1.0 / max(np.percentile(ref_amb[valid].sum(-1) / 3, 90), 1e-4)
    for nm, img in (("fox_ambient", fox_amb), ("ref_ambient", ref_amb), ("ref_sky", sky), ("ref_bounce", bounce),
                    ("fox_sun", fox_sun), ("ref_sun", sun)):
        Image.fromarray(tonemap(img, expo)).save(os.path.join(png, nm + ".png"))
    lr = np.maximum(fox_amb.sum(-1), 1e-6) / np.maximum(ref_amb.sum(-1), 1e-6)
    Image.fromarray(ratio_png(lr, valid)).save(os.path.join(png, "ratio_fox_over_ref_ambient.png"))
    lr = np.maximum(fox_shown.sum(-1), 1e-6) / np.maximum(ref_amb.sum(-1), 1e-6)
    Image.fromarray(ratio_png(lr, valid)).save(os.path.join(png, "ratio_fox_ao_over_ref_ambient.png"))
    Image.fromarray(tonemap(fox_shown, expo)).save(os.path.join(png, "fox_ambient_x_ao.png"))
    v = vis[..., 0]
    Image.fromarray((np.clip(v, 0, 1) * 255).astype(np.uint8)).save(os.path.join(png, "ref_sky_visibility.png"))
    print("PNGs in %s (ratio map: blue = Fox darker than the reference, red = brighter, white = equal)" % png)


if __name__ == "__main__":
    main()
