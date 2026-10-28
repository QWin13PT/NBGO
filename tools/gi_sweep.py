"""Usage (repo root): python tools/gi_sweep.py . captures/emu/ref_snap_<time>_ours [...]   (GI_SWEEP_PNG=<dir> for pictures)
Screen-space GI strength vs the path-traced truth, rebuilt per snapshot under today's settings (2026-10-23).

    python gi_sweep.py <repo> <ref_snap_*_ours folder> [...]

Step 1 (this): print what each snapshot's combine had (GI strength, radius sign = rays own, AO source, ambient level,
contact share) and check that rebuilding 'as shown' reproduces ref_in/amb_shown.npy.
Step 2: rebuild the shade with the AO stand-in (bitmask AO only) and the GI at several strengths; score with rtgi_score.
"""
import os
import sys

import numpy as np

repo = sys.argv[1]
sys.path.insert(0, os.path.join(repo, "tools"))
from ref_io import Scene  # noqa: E402
from rtgi_score import scores, images, LUM  # noqa: E402

STRENGTHS = (0.0, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0)


def load(folder):
    s = Scene(folder)
    ce = s.event("COMBINE")
    depth = s.srv_texture(ce, 11)[..., 0]
    H0, W0 = depth.shape
    p = {}
    for line in open(os.path.join(folder, "ref_in", "params.txt")):
        f = line.split()
        if f:
            p[f[0]] = f[1:]
    W, H = int(p["trace_size"][0]), int(p["trace_size"][1])
    step = None
    for st in (1, 2, 3, 4, 6, 8):
        if (H0 + st - 1) // st == H and (W0 + st - 1) // st == W:
            step = st
            break
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    P = s.cb_raw(s.cb_slots[ce][12]).astype(np.float64)
    gi4 = s.srv_texture(ce, 14).astype(np.float64)
    gh, gw = gi4.shape[:2]
    g = gi4[np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)]
    fox_ao = s.srv_texture(ce, 13)[..., 0][py, px].astype(np.float64)
    dark = s.srv_texture(ce, 16)[..., 1][py, px] if 16 in s.srvs.get(ce, {}) else None
    ri = os.path.join(folder, "ref_in")
    fox_amb = np.load(os.path.join(ri, "fox_amb.npy")).astype(np.float64)
    shown = np.load(os.path.join(ri, "amb_shown.npy")).astype(np.float64)
    valid = np.load(os.path.join(ri, "valid.npy"))
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    seeds = [d for d in ("ref_out", "ref_out_s2") if os.path.exists(os.path.join(folder, d, "bounce.bin"))]
    ld3 = lambda d, n: np.fromfile(os.path.join(folder, d, n), np.float32).reshape(H, W, 3).astype(np.float64)
    truth = np.mean([ld3(d, "sky.bin") + ld3(d, "bounce.bin") for d in seeds], 0)
    return dict(P=P, g=g, fox_ao=fox_ao, dark=dark, fox_amb=fox_amb, shown=shown, valid=valid, dist=dist, truth=truth,
                seeds=len(seeds), size=(W0, H0), step=step)


def rebuild(d, gi_scale=1.0, ao_src=None, ao_exp=None, level_v=None, share_v=None):
    """The combine copy's ambient maths (ref_prepare.py), with chosen settings in place of the captured ones."""
    P, g = d["P"], d["g"]
    gi = g[..., :3] * gi_scale
    lum = gi @ np.array([0.2125, 0.7154, 0.0721])
    gi = np.maximum(lum[..., None] + (gi - lum[..., None]) * P[2, 1], 0.0)
    ao_bit = np.clip(1.0 - g[..., 3], 0, 1) ** (P[2, 2] if ao_exp is None else ao_exp)
    src = P[2, 3] if ao_src is None else ao_src
    fox_ao = d["fox_ao"]
    ao_use = fox_ao if src < 0.5 else (ao_bit if src < 1.5 else fox_ao * ao_bit)
    share = (P[8, 0] if P[8, 0] > 0 else 1.0) if share_v is None else share_v
    ao_use = 1.0 + (ao_use - 1.0) * share
    level = np.ones_like(ao_use)
    lv = P[3, 1] if level_v is None else level_v
    if P[1, 3] > 0.5 and d["dark"] is not None:
        level = np.where(d["dark"] > 0.5, lv, 1.0)
    if P[8, 1] > 0.5:
        gi = gi * ao_use[..., None]
    return ao_use[..., None] * level[..., None] * d["fox_amb"] + gi


def main():
    for folder in sys.argv[2:]:
        d = load(folder)
        P = d["P"]
        name = os.path.basename(os.path.normpath(folder))
        print("== %s  %dx%d step %d, truth seeds %d" % (name, d["size"][0], d["size"][1], d["step"], d["seeds"]))
        print("  captured: GI strength %.2f, radius %.2f (%s), saturation %.2f, ao_strength %.2f, ao_source %.0f, "
              "ambient level %.2f (on %d), multibounce %.2f, contact share %.2f, gi x ao %.0f" % (
                  P[0, 0], P[0, 1], "rays own: contact band only" if P[0, 1] < 0 else "full SSILVB", P[2, 1], P[2, 2],
                  P[2, 3], P[3, 1], int(P[1, 3] > 0.5), P[3, 0], P[8, 0], P[8, 1]))
        v = d["valid"]
        re = rebuild(d)
        err = np.abs(re[v] - d["shown"][v]).max() / max(np.abs(d["shown"][v]).max(), 1e-9)
        print("  rebuild check vs amb_shown.npy: max rel diff %.2e" % err)
        gl = (d["g"][..., :3] @ LUM)[v]
        print("  captured GI mean lum %.4f; Fox ambient mean %.4f; truth mean %.4f; fox_ao mean %.3f; bitmask AO mean %.3f" % (
            gl.mean(), (d["fox_amb"] @ LUM)[v].mean(), (d["truth"] @ LUM)[v].mean(), d["fox_ao"][v].mean(),
            (1 - d["g"][..., 3])[v].mean()))
        st = scores(d["truth"].astype(np.float32), d["shown"].astype(np.float32), v)
        print("  as captured: level %.3f placed9 %.1f %% |log2|5 %.3f r/g %.2f b/g %.2f" % (
            st["level"], 100 * st["placed9"], st["log5"], st["rg"], st["bg"]))
        if P[0, 1] < 0 or P[0, 0] <= 0:
            print("  NOT USABLE for the sweep: the GI pass was not the full screen-space GI in this capture")
            continue
        tr = d["truth"].astype(np.float32)
        t_rg = (tr[v].mean(0)[0] / tr[v].mean(0)[1], tr[v].mean(0)[2] / tr[v].mean(0)[1])
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(tr.shape)[..., 0]
        shade = v & (vis < 0.5)   # the reference's sky visibility < 50 %: under roofs, in corners, beside walls
        print("  truth colour r/g %.2f b/g %.2f; shade pixels (sky vis < 50 %%) %.1f %%" % (t_rg[0], t_rg[1],
                                                                                         100 * shade.sum() / v.sum()))
        print("  %-34s %6s %7s %7s %6s %6s %6s %8s" % ("AO / GI strength", "level", "placed", "|log2|", "r/g", "b/g",
                                                     "detail", "shade lv"))
        rows = [("bitmask AO x1.0 (today)", 1.0, sv) for sv in STRENGTHS]
        rows += [("bitmask AO x%.1f" % e, e, sv) for e in (1.5, 2.0) for sv in (0.75, 1.0, 1.5)]
        est = {}
        for ao_label, ao_exp, sv in rows:
            a = rebuild(d, gi_scale=sv / P[0, 0], ao_src=1, ao_exp=ao_exp, level_v=1.0).astype(np.float32)
            st = scores(tr, a, v)
            st_s = scores(tr, a, shade) if shade.sum() > 500 else {"level": float("nan")}
            RESULTS.append((name, ao_exp, sv, st["level"], st["placed9"], st["log5"], st_s["level"]))
            print("  %-28s %5.2f %6.3f %6.1f%% %7.3f %6.2f %6.2f %6.2f %8.3f" % (
                ao_label, sv, st["level"], 100 * st["placed9"], st["log5"], st["rg"], st["bg"], st["detail"],
                st_s["level"]))
            if ao_exp == 1.0 and sv in (0.0, 1.0, 1.5):
                est["GI %.1f (bitmask AO x1)" % sv] = a
        for lo, hi in ((0, 10), (10, 40), (40, 1e9)):
            m = v & (d["dist"] >= lo) & (d["dist"] < hi)
            if m.sum() > 500:
                parts = []
                for sv in (0.0, 1.0, 1.5):
                    a = rebuild(d, gi_scale=sv / P[0, 0], ao_src=1, ao_exp=1.0, level_v=1.0).astype(np.float32)
                    parts.append("GI %.1f: %.3f" % (sv, scores(tr, a, m)["level"]))
                print("  level %3.0f-%-4s m (%4.1f %% of pixels): %s" % (lo, "inf" if hi > 1e8 else "%.0f" % hi,
                                                                       100 * m.sum() / v.sum(), ", ".join(parts)))
        if OUT:
            os.makedirs(OUT, exist_ok=True)
            alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
            images(name.replace("ref_snap_", ""), tr, est, v, alb, OUT, show=list(est))


RESULTS = []
OUT = os.environ.get("GI_SWEEP_PNG", "")


def summary():
    if not RESULTS:
        return
    print("\n== all scenes (median of the scenes' scores)")
    keys = sorted(set((r[1], r[2]) for r in RESULTS))
    for e, sv in keys:
        rs = [r for r in RESULTS if r[1] == e and r[2] == sv]
        print("  bitmask AO x%.1f GI %.2f: level %.3f (scenes %s), |log2|5 %.3f, placed %.1f %%, shade level %.3f" % (
            e, sv, np.median([r[3] for r in rs]), " ".join("%.2f" % r[3] for r in rs), np.median([r[5] for r in rs]),
            100 * np.median([r[4] for r in rs]), np.nanmedian([r[6] for r in rs])))


if __name__ == "__main__":
    main()
    summary()
