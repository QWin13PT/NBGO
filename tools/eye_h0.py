"""Usage (repo root): python tools/eye_h0.py . captures/emu/ref_snap_<time>_ours [...]
ADR-0063 H0 (offline): an absolute light scale and the proposed meter on plugin snapshots.

    python eye_h0.py <repo> <ref_snap folder> [...]

Per snapshot (tools/ref_prepare.py's ref_in arrays at the traced pixels):
  scale     cd/m^2 per Fox unit from the sun: Fox's sun colour (cPSLight[1], before exposure) is the radiance of a white
            Lambert surface facing the sun; a clear-day sun (~100 klux) gives 100000 / pi cd/m^2. Only meaningful by day
            (sun elevation > ~25 deg), so the median of the day snapshots is the constant.
  meter     the light leaving each surface, albedo x (ambient as shown + sun + lamps), divided by Fox's exposure (scene light,
            not exposed light), centre-weighted (Gaussian, sigma 0.3 of the width, + a 0.2 floor), the darkest 5 % and the
            brightest 10 % (by weight) left out, log-averaged. Sky pixels are not in the trace (no surface).
  truth     the same meter on the path tracer's light (sun + sky + bounce + lamps) when ref_out exists.
  fox       what the game shows: the meter x Fox's exposure (its own target brightness on screen).
"""
import os
import sys

import numpy as np

repo = sys.argv[1]
sys.path.insert(0, os.path.join(repo, "tools"))
from ref_io import Scene  # noqa: E402

LUM = np.array([0.2126, 0.7152, 0.0722])


def meter(lum, valid):
    H, W = lum.shape
    yy, xx = np.mgrid[0:H, 0:W]
    w = 0.2 + np.exp(-(((xx - W / 2) / (0.3 * W)) ** 2 + ((yy - H / 2) / (0.3 * W)) ** 2) / 2)
    m = valid & (lum > 0)
    l, ww = np.log(lum[m]), w[m]
    o = np.argsort(l)
    l, ww = l[o], ww[o]
    c = np.cumsum(ww) / ww.sum()
    keep = (c > 0.05) & (c < 0.90)
    return float(np.exp(np.sum(l[keep] * ww[keep]) / ww[keep].sum()))


def main():
    rows = []
    for folder in sys.argv[2:]:
        name = os.path.basename(os.path.normpath(folder)).replace("ref_snap_", "")
        s = Scene(folder)
        ce, se = s.event("COMBINE"), s.event("SUN")
        e_fox = float(s.cb(ce, "cPSScene")[23, 2])
        light = s.cb(se, "cPSLight").astype(np.float64)
        sc = s.cb(ce, "cPSScene").astype(np.float64)
        ldir = sc[8:11, :3] @ light[0, :3]
        ldir /= np.linalg.norm(ldir)
        elev = float(np.degrees(np.arcsin(np.clip(ldir[1], -1, 1))))
        ls = float(light[1, :3] @ LUM)
        # a clear sky's direct sun at this elevation (direct normal illuminance ~ 120 klux x exp(-0.2 x air mass)); the game
        # dims a low sun much more than that (art), so only high-sun snapshots set the constant
        e_dn = 120000.0 * np.exp(-0.2 / max(np.sin(np.radians(elev)), 0.05)) if elev > 0 else 0.0
        scale = (e_dn / np.pi) / ls if ls > 0 and elev > 0 else float("nan")
        ri = os.path.join(folder, "ref_in")
        v = np.load(os.path.join(ri, "valid.npy"))
        alb = np.load(os.path.join(ri, "px_alb.npy")).astype(np.float64)
        shown = np.load(os.path.join(ri, "amb_shown.npy")).astype(np.float64)
        fs, fl = np.load(os.path.join(ri, "fox_sun.npy")), np.load(os.path.join(ri, "fox_lamps.npy"))
        if not (fs > 0).any() and 15 in s.srvs.get(ce, {}):
            # our contact-shadow sun split keeps the sun's diffuse in t15 (this frame's sun-only light), not the light buffer
            d15 = s.srv_texture(ce, 15)[..., :3].astype(np.float64)
            H0, W0 = d15.shape[:2]
            step = int(round(H0 / v.shape[0]))
            ys, xs = np.mgrid[0:H0:step, 0:W0:step]
            fs = d15[np.minimum(ys + step // 2, H0 - 1), np.minimum(xs + step // 2, W0 - 1)][:v.shape[0], :v.shape[1]]
        out_fox = ((alb * (shown + fs + fl)) @ LUM) / e_fox
        m_fox = meter(out_fox, v)
        ro = os.path.join(folder, "ref_out")
        m_true = float("nan")
        if os.path.exists(os.path.join(ro, "bounce.bin")):
            H, W = v.shape
            ld = lambda n: np.fromfile(os.path.join(ro, n), np.float32).reshape(H, W, 3).astype(np.float64)
            tl = ld("sun.bin") + ld("sky.bin") + ld("bounce.bin") + ld("lamps.bin")
            # the tracer works in Fox's exposed light-buffer units: divide by the exposure too
            m_true = meter((alb * tl) @ LUM / e_fox, v)
        rows.append((name, e_fox, elev, ls, scale, m_fox, m_true))
    day = [r[4] for r in rows if r[2] > 33]
    C = float(np.median(day)) if day else float("nan")
    print("cd/m^2 per Fox unit (median of %d high-sun snapshots, sun > 33 deg): %.2f   (each: %s)" % (
        len(day), C, ", ".join("%.2f" % d for d in day)))
    print("%-18s %10s %6s %8s | %14s %14s %8s | %s" % ("snapshot", "Fox expo", "sun", "sun col", "meter (game)",
                                                    "meter (truth)", "game/truth", "on screen (game): meter x expo"))
    for name, e, elev, ls, scale, mf, mt in rows:
        print("%-18s %10.3g %5.1f° %8.2f | %9.0f cd/m2 %9s cd/m2 %8s | %.3f" % (
            name, e, elev, ls, mf * C, "%.0f" % (mt * C) if mt == mt else "-",
            "%.2f" % (mf / mt) if mt == mt else "-", mf * e))
    np.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), "eye_h0_rows.npy"), np.array(rows, dtype=object),
            allow_pickle=True)


if __name__ == "__main__":
    main()
