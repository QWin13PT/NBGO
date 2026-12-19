"""ADR-0073 S1: fit the E3 2013 and MGS Delta looks (tools/filter_system.py) with the gates as constraints.

  python -I tools/filter_fit.py e3      -> fitted E3Look.P (paste into filter_system.py)
  python -I tools/filter_fit.py delta   -> fitted DeltaLook.P

E3 2013: distance to the demo frame's statistics (tests/filter_gates.py stats) at the horse spot (new lighting, HDR dump,
and the older SDR capture of the same spot), plus G1 (shade detail >= 85 %, black <= game + 1) at HIGH on every frame.
MGS Delta: the Delta frames' Oklab chroma and tint by dark / middle / bright third against the mean over the day frames
(content differs: desert vs jungle, so the mean over frames, not each frame), plus G1 at HIGH on every frame. Nelder-Mead
(no scipy here), parameters bounded by clipping.
"""
from __future__ import annotations

import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import filter_system as fs  # noqa: E402
import filter_gates as fg  # noqa: E402

DAY = ("horse", "dof_cut", "sky_sun_low", "river", "sky_sun_clear")


def nelder_mead(f, x0, step, iters=160):
    n = len(x0)
    pts = [np.array(x0, float)] + [np.array(x0, float) + np.eye(n)[i] * step[i] for i in range(n)]
    vals = [f(p) for p in pts]
    for it in range(iters):
        o = np.argsort(vals)
        pts = [pts[i] for i in o]
        vals = [vals[i] for i in o]
        c = np.mean(pts[:-1], 0)
        xr = c + (c - pts[-1])
        fr = f(xr)
        if fr < vals[0]:
            xe = c + 2 * (c - pts[-1])
            fe = f(xe)
            pts[-1], vals[-1] = (xe, fe) if fe < fr else (xr, fr)
        elif fr < vals[-2]:
            pts[-1], vals[-1] = xr, fr
        else:
            xc = c + 0.5 * (pts[-1] - c)
            fc = f(xc)
            if fc < vals[-1]:
                pts[-1], vals[-1] = xc, fc
            else:
                pts = [pts[0]] + [pts[0] + 0.5 * (p - pts[0]) for p in pts[1:]]
                vals = [vals[0]] + [f(p) for p in pts[1:]]
        if it % 20 == 0:
            print("  iter %d best %.5f" % (it, vals[0]), flush=True)
    i = int(np.argmin(vals))
    return pts[i], vals[i]


def g1_penalty(f, game, out):
    d, c, gc = fg.g1(game, out)
    return max(0.0, 88.0 - d) ** 2 * 1e-4 + max(0.0, c - gc - 0.5) ** 2 * 1e-3


def fit_e3(frames):
    """am. 3: the demo frame by region (sky, hills, cast shadow, sunlit ground) at the matching capture; G1 elsewhere
    only guards black (crushed) and a detail floor of 70 % (the demo's shadows ARE darker: the human asked for them)."""
    keys = ["wb_r", "wb_b", "sat", "pol_sat", "pol_dark", "pol_lo", "warm_desat", "mid", "high", "shade", "band_stops",
            "band_desat"]
    lo = np.array([0.85, 0.95, 0.9, 1.0, 0.0, -1.0, 0.0, -1.2, -1.2, -0.5, -2.0, 0.0])
    hi = np.array([1.05, 1.2, 1.5, 3.0, 0.8, 2.0, 0.7, 0.5, 0.3, 0.3, 0.3, 1.0])
    games = [fs.dec(f.game) for f in frames]
    spot = [i for i, f in enumerate(frames) if f.name.startswith("dof_cut")]
    # am. 4: the new lighting's horse-spot frames lead (the human plays with it); the old capture keeps the hills
    new_light = [i for i, f in enumerate(frames) if f.name.startswith(("horse", "sdrdisplay"))]

    def obj(v):
        v = np.clip(v, lo, hi)
        lk = fs.E3Look(**dict(zip(keys, v)), pol_hi=float(v[5]) + 2.0)
        cost = 0.0
        for i, f in enumerate(frames):
            out = fs.grade(lk, f)
            if i in spot:
                de = fg.e3_region_de(out)
                cost += sum(de[k] ** 2 for k in ("sky", "hills", "shadow", "sunlit", "grass")) * 0.5e-3
            if i in new_light:
                de = fg.e3_content_de(games[i], out)
                cost += sum(de[k] ** 2 for k in de if k != "mean") * 1e-3
            # night frames keep the game's shade (the shadow band is a daylight move); day frames may go darker
            floor = 70.0 if fs.day_weight(f.avg) > 0.5 else 85.0
            d, c, gc = fg.g1(games[i], out)
            cost += max(0.0, floor - d) ** 2 * 1e-4 + max(0.0, c - gc - 0.5) ** 2 * 1e-3
        return cost

    x0 = np.array([fs.E3Look.P[k] for k in keys])
    x0[keys.index("band_stops")] = -0.5
    x0[keys.index("band_desat")] = 0.5
    x, val = nelder_mead(obj, x0, (hi - lo) * 0.15, iters=260)
    x = np.clip(x, lo, hi)
    p = dict(zip(keys, np.round(x, 3).tolist()))
    p["pol_hi"] = round(p["pol_lo"] + 2.0, 3)
    return p, val


def blue_chroma(lin):
    """Mean Oklab chroma of blue things (hue 200-290)."""
    lab = fs.oklab(np.clip(lin, 0, None)).reshape(-1, 3)
    C = np.hypot(lab[:, 1], lab[:, 2])
    hue = np.degrees(np.arctan2(lab[:, 2], lab[:, 1])) % 360
    m = (hue > 200) & (hue < 290) & (C > 0.01)
    return float(C[m].mean()) if m.sum() > 50 else None


# am. 5 (human 2026-10-29: "take into account delta, the blues doesnt have much saturation, and the shadows seem to have a
# blueish tone"): the darkest third aims at a cool blue-grey (Delta frames: teal-green to grey-blue, hue 112-167; ours was
# warm yellow, hue 87), blue things at the Delta frames' chroma
DELTA_SHADE_AB = (-0.004, 0.0)
DELTA_BLUE_C = 0.019


def fit_delta(frames):
    keys = ["sat", "sat_sh", "sat_hi", "g_r", "g_b", "sh_r", "sh_b", "hi_r", "hi_b", "sh_gamma", "bias"]
    lo = np.array([0.3, 0.6, 0.6, 0.93, 0.93, 0.85, 0.95, 0.93, 0.9, 1.0, -1.0])
    hi = np.array([1.0, 1.4, 1.4, 1.05, 1.05, 1.05, 1.2, 1.07, 1.05, 1.6, 0.5])
    target = fg.delta_target()
    target[0, 1:] = DELTA_SHADE_AB
    games = [fs.dec(f.game) for f in frames]
    day = [i for i, f in enumerate(frames) if f.name.startswith(DAY + ("sdrdisplay",))]

    def look(v):
        p = dict(zip(keys, v))
        return fs.DeltaLook(sat=p["sat"], sat_sh=p["sat_sh"], sat_hi=p["sat_hi"], gain_sh=(p["sh_r"], 1.0, p["sh_b"]),
                            gain_mid=(p["g_r"], 1.0, p["g_b"]), gain_hi=(p["hi_r"], 1.0, p["hi_b"]),
                            sh_gamma=p["sh_gamma"], bias=p["bias"])

    def obj(v):
        v = np.clip(v, lo, hi)
        lk = look(v)
        bands = []
        cost = 0.0
        for i, f in enumerate(frames):
            out = fs.grade(lk, f)
            if i in day:
                bands.append(fg.band_stats(out))
                bc = blue_chroma(out)
                if bc is not None:
                    cost += ((bc - DELTA_BLUE_C) * 100) ** 2 * 0.01
            cost += g1_penalty(f, games[i], out)
        m = np.mean(bands, 0)
        cost += (((m - target) * 100) ** 2).sum() * 0.01
        return cost

    P = fs.DeltaLook.P
    x0 = np.array([P["sat"], P["sat_sh"], P["sat_hi"], P["gain_mid"][0], P["gain_mid"][2], 0.95, 1.05, P["gain_hi"][0],
                   P["gain_hi"][2], P["sh_gamma"], P["bias"]])
    x, val = nelder_mead(obj, x0, (hi - lo) * 0.15)
    x = np.clip(x, lo, hi)
    return dict(zip(keys, np.round(x, 3).tolist())), val


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "e3"
    frames = fg.frames(step=4)
    p, v = (fit_e3 if which == "e3" else fit_delta)(frames)
    print(which, "fitted", p, "cost %.5f" % v)
