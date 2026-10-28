"""ADR-0063 H1 check (offline): the in-game meter's own maths against H0's exact meter, the exposure HUMAN settles at on each
snapshot, and the adaptation curve (frame-rate independence).

Usage (repo root): python tools/eye_h1_check.py [--c 0.7] [--ref 3000] [--scenes 20261023_131632,...]

1. Meter: the snapshot's exposed light (albedo x (ambient as shown + sun + lamps), tools/eye_h0.py) through the in-game path:
   the combine's alpha (sqrt(L / 32), 8-bit), decoded, / Fox's exposure, 128 x 72 cells of 4 points (sky / untraced points
   left out), centre weights x 256 as integers, 4 bins a stop from 2^-14, the 5 % - 90 % weight band log-averaged
   (src/shaders/custom/eye_meter_cs.hlsl + mgsvcs_eye.h eye_read_hist). Gate: within 0.1 stop of H0's exact meter.
2. Settled exposure: E = 8e-5 x 2^(-c (log2 meter - log2 ref)), against the game's own exposure in that frame.
3. Curve: outdoors 5 s -> room 90 s -> outdoors 5 s with mgsvcs_eye.h eye_human_factor's rule at 30 / 60 / 144 fps (meter
   read back 3 frames late). Gate: the brightness on screen agrees within 2 % (0.03 stop) between frame rates.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0], REPO]
import eye_h0 as h0  # noqa: E402

C = float(ARGS[ARGS.index("--c") + 1]) if "--c" in ARGS else 0.7
REF = float(ARGS[ARGS.index("--ref") + 1]) if "--ref" in ARGS else 3000.0
SCENES = (ARGS[ARGS.index("--scenes") + 1].split(",") if "--scenes" in ARGS else
          ["20261023_131609", "20261023_131632", "20261023_131724", "20261024_103702", "20261024_103725"])
CD = 1.29            # cd/m^2 per Fox unit (H0)
E_REF = 8.0e-5       # kExpFixedRef
BINS, BIN_MIN, PER_EV = 128, -14.0, 4.0
GW, GH = 128, 72
UP, FAST, SLOW, SPLIT = 0.5, 4.0, 40.0, 1.0


def exposed_light(folder):
    """The exposed light leaving each traced surface (luminance) and Fox's exposure, as tools/eye_h0.py builds it."""
    s = h0.Scene(folder)
    ce = s.event("COMBINE")
    e_fox = float(s.cb(ce, "cPSScene")[23, 2])
    ri = os.path.join(folder, "ref_in")
    v = np.load(os.path.join(ri, "valid.npy"))
    alb = np.load(os.path.join(ri, "px_alb.npy")).astype(np.float64)
    shown = np.load(os.path.join(ri, "amb_shown.npy")).astype(np.float64)
    fs, fl = np.load(os.path.join(ri, "fox_sun.npy")), np.load(os.path.join(ri, "fox_lamps.npy"))
    if not (fs > 0).any() and 15 in s.srvs.get(ce, {}):
        d15 = s.srv_texture(ce, 15)[..., :3].astype(np.float64)
        H0, W0 = d15.shape[:2]
        step = int(round(H0 / v.shape[0]))
        ys, xs = np.mgrid[0:H0:step, 0:W0:step]
        fs = d15[np.minimum(ys + step // 2, H0 - 1), np.minimum(xs + step // 2, W0 - 1)][:v.shape[0], :v.shape[1]]
    return (alb * (shown + fs + fl)) @ h0.LUM, v, e_fox


def ingame_meter(lexp, valid, e_fox):
    """log2 of the meter (Fox units) through the plugin's path, or None (almost all sky)."""
    H, W = lexp.shape
    lum = lexp / 32.0
    a = np.where(lum >= 1.0 / 512.0, np.sqrt(np.maximum(lum, 0)), lum * np.sqrt(512.0))
    a = np.round(np.clip(a, 0, 1) * 255.0) / 255.0                   # 8-bit target alpha
    a = np.maximum(a, 0.2 / 255.0)                                    # alpha 0: 0.2 of the first step
    dec = 32.0 * np.where(a >= 0.0441942, a * a, a / 22.627417)
    hist = np.zeros(BINS)
    kept = 0
    s = 0.3 * W
    for gy in range(GH):
        for gx in range(GW):
            tot, n = 0.0, 0
            for k in range(4):
                u = (gx + (0.75 if k & 1 else 0.25)) / GW
                vv = (gy + (0.75 if k & 2 else 0.25)) / GH
                px, py = min(int(u * W), W - 1), min(int(vv * H), H - 1)
                if valid[py, px]:
                    tot += np.log2(dec[py, px] / e_fox)
                    n += 1
            if n == 0:
                continue
            cx, cy = ((gx + 0.5) / GW - 0.5) * W, ((gy + 0.5) / GH - 0.5) * H
            w = 0.2 + np.exp(-(cx * cx + cy * cy) / (2 * s * s))
            l2 = tot / n
            b = int(np.clip(np.floor((l2 - BIN_MIN) * PER_EV), 0, BINS - 1))
            hist[b] += np.floor(w * 256.0 + 0.5)
            kept += 1
    total = hist.sum()
    if kept < 64 or total <= 0:
        return None
    lo, hi = 0.05 * total, 0.90 * total
    cum, sl, sw = 0.0, 0.0, 0.0
    for b in range(BINS):
        a0 = cum
        cum += hist[b]
        ov = min(cum, hi) - max(a0, lo)
        if ov > 0:
            sl += ov * (BIN_MIN + (b + 0.5) / PER_EV)
            sw += ov
    return sl / sw


def settle_ev(m_l2):
    return -C * (m_l2 - np.log2(REF / CD))


def simulate(m_out, m_room, fps, delay=3):
    """Brightness on screen (log2 of E x scene light) through outdoors 5 s -> room 90 s -> outdoors 5 s."""
    dt = 1.0 / fps
    t_all = np.arange(100 * fps) / float(fps)   # frame i at i / fps exactly (the switches land on a frame at every rate)
    scene = np.where((t_all >= 5.0) & (t_all < 95.0), m_room, m_out)
    A = m_out
    shown = []
    for i, t in enumerate(t_all):
        target = scene[max(i - delay, 0)]   # the read-back lags 3 frames
        gap = target - A
        tau = UP if gap >= 0 else (FAST if -gap > SPLIT else SLOW)
        A += gap * (1.0 - np.exp(-dt / tau))
        shown.append(np.log2(E_REF) + settle_ev(A) + scene[i])
    return t_all, np.array(shown)


def main():
    rows = []
    print("1) meter: in-game path vs H0's exact meter (cd/m^2), and 2) the exposure HUMAN settles at (c %.2f, ref %.0f cd/m^2)"
          % (C, REF))
    print("%-18s %10s %10s %8s | %8s %10s %10s %s" % ("snapshot", "H0 exact", "in-game", "diff", "HUMAN EV", "HUMAN E",
                                                       "game E", "HUMAN vs game on screen"))
    worst = 0.0
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        if not os.path.exists(os.path.join(folder, "ref_in", "valid.npy")):
            print("%-18s (no ref_in)" % t)
            continue
        lexp, v, e_fox = exposed_light(folder)
        exact = h0.meter(lexp / e_fox, v)
        m = ingame_meter(lexp, v, e_fox)
        if m is None:
            print("%-18s almost all sky" % t)
            continue
        d = m - np.log2(exact)
        worst = max(worst, abs(d))
        ev = settle_ev(m)
        e = E_REF * 2.0 ** ev
        print("%-18s %10.1f %10.1f %+7.3f EV | %+7.2f %10.3g %10.3g %+.2f EV" % (
            t, exact * CD, 2.0 ** m * CD, d, ev, e, e_fox, np.log2(e / e_fox)))
        rows.append((t, m))
    print("meter gate (within 0.1 stop): %s (worst %.3f stop)" % ("PASS" if worst <= 0.1 else "FAIL", worst))
    out = [m for t, m in rows if t.startswith("20261023_131632")]
    room = [m for t, m in rows if t.startswith("20261024_103702")]
    if not out or not room:
        return
    m_out, m_room = out[0], room[0]
    print("\n3) outdoors (%.0f cd/m^2) 5 s -> room (%.0f cd/m^2) 90 s -> outdoors: brightness on screen against the settled"
          " room / outdoors, in stops" % (2 ** m_out * CD, 2 ** m_room * CD))
    # the rule alone: last frame's target held over this frame's dt (the exact discrete form; the game's meter is older still)
    curves = {fps: simulate(m_out, m_room, fps, 1) for fps in (30, 60, 144)}
    settled_room = np.log2(E_REF) + settle_ev(m_room) + m_room
    settled_out = np.log2(E_REF) + settle_ev(m_out) + m_out
    print("settled room vs settled outdoors: %+.2f stops (OFF would show %+.2f, the game at its own exposure about H0's -3.7)"
          % (settled_room - settled_out, m_room - m_out))
    # marks on multiples of 1 / 6 s: a frame boundary at 30, 60 and 144 fps alike
    marks_in = [0.0, 0.5, 1, 2, 4, 6, 8, 10, 20, 30, 45, 60, 89.5]
    marks_out = [0.0, 1.0 / 6, 1.0 / 3, 0.5, 1.0, 2.0, 4.5]
    at = lambda fps, s, t: s[int(round(t * fps))]
    s30 = curves[30][1]
    print("after walking in  : " + ", ".join("%gs %+.2f" % (m, at(30, s30, 5.0 + m) - settled_room) for m in marks_in))
    print("after walking out : " + ", ".join("%.2gs %+.2f" % (m, at(30, s30, 95.0 + m) - settled_out) for m in marks_out))
    worst = 0.0
    for fps in (60, 144):
        s = curves[fps][1]
        for m in marks_in[1:]:
            worst = max(worst, abs(at(fps, s, 5.0 + m) - at(30, s30, 5.0 + m)))
        for m in marks_out[1:]:
            worst = max(worst, abs(at(fps, s, 95.0 + m) - at(30, s30, 95.0 + m)))
    print("frame-rate gate, the rule (30 / 60 / 144 fps within 0.03 stop = 2 %%): %s (worst %.3f stop)" % (
        "PASS" if worst <= 0.03 else "FAIL", worst))
    # the read-back's 3 frames: 0.1 s late at 30 fps, 0.02 s at 144 (not part of the rule; shown for the record)
    tl, sl = simulate(m_out, m_room, 30, 3)
    print("3-frame read-back at 30 fps, after walking out: " + ", ".join(
        "%.2gs %+.2f" % (m, at(30, sl, 95.0 + m) - settled_out) for m in marks_out))


if __name__ == "__main__":
    main()
