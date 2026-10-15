"""Lean, grip and crash simulator for the motorcycle (human 2026-10-15: "lean calculated from the curve / speed /
terrain, and if it leans too much the bike falls down").

Runs the ride simulator's physics + plugin layer (tools/bike_ride_sim.py, steering assist on) and on top of it the
proposed lean / grip / crash rules, for several surfaces:

- lean needed      = atan(a_side / g), a_side = speed x turn rate (what a real bike needs to balance the turn)
- lean available   = atan(mu) - off-camber slope (ground falling away from the turn takes grip away)
- grip used        = sqrt(a_side^2 + a_brake^2) / (mu g)  (the friction circle: braking and turning share the tyre)
- states           : grip (< 0.85) -> warning 0.85-1.0 (wobble, rear skids) -> sliding (> 1.0);
                     a slide longer than 0.25 s, or grip used > 1.25 at once -> lowside: the bike drops onto its side
                     (drawn lean to 90 deg in 0.4 s) and slides to a stop at mu_slide x g
- surfaces (mu)    : asphalt / rock 1.15 (49 deg), packed dirt 0.75 (37 deg), grass 0.60 (31 deg), sand / gravel
                     0.45 (24 deg); rain x 0.7. The game physics' own tyre grip is scaled by the same ratio.
Two designs for what full stick asks for (first run: with the road limit 1.25 g every sustained full-stick turn
crashed, even on asphalt; keyboard players only have full stick):
  A "hardcore"       full stick = 0.95 x asphalt grip (1.09 g, ~47 deg) everywhere: on loose ground ease off or slow
  B "surface-aware"  full stick = 0.95 x this surface's grip: steering alone never crashes; mistakes do (braking hard
                     mid-corner, throttle slide too far, asphalt -> sand mid-turn, off-camber ground)
A slide only counts toward a crash with real lean (side force > half the surface grip); too much grip used along the
bike alone is wheelspin / lock-up (warning), not a fall (first run crashed accelerating in a straight line on sand).

Usage: python tools/bike_lean_sim.py [--out game_dumps/bike_build/lean_sim.png]
"""
from __future__ import annotations

import argparse
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bike_physics as bp  # noqa: E402
import bike_ride_sim as rs  # noqa: E402

SURFACES = [("asphalt / rock", 1.15), ("packed dirt", 0.75), ("grass", 0.60), ("sand / gravel", 0.45)]
WARN, SLIDE, INSTANT, SLIDE_TIME = 0.85, 1.0, 1.25, 0.25
# throttle on = the rear steps out (a controlled drift, Days Gone): it only falls when extreme or held long
DRIFT_INSTANT, DRIFT_TIME = 1.30, 1.0
SAFE = 0.85   # full stick asks for this share of the grip (0.95 overshot by 6-13 %: the assist's transient)
MU_SLIDE = 0.55   # a bike on its side scraping along: ~0.55 g


def corner(speed_throttle, steer, t_on=6.0, t_off=10.0, brake_at=None):
    return lambda: rs.script_of(lambda t: 1.0 if t < t_on else speed_throttle,
                                (lambda t: 1.0 if brake_at is not None and t >= brake_at else 0.0),
                                lambda t: steer if t_on <= t < t_off else 0.0)


SCENARIOS = [   # (name, t_end, window, script factory, off-camber deg, asphalt until (s) or None)
    ("Fast corner, full stick", 12.0, (6.0, 10.0), corner(0.6, 1.0), 0.0),
    ("Fast corner, 60 % stick", 12.0, (6.0, 10.0), corner(0.6, 0.6), 0.0),
    ("Slow tight turn, full stick (~25 km/h)", 12.0, (4.0, 10.0),
     lambda: rs.script_of(lambda t: 0.45 if t < 4 else 0.3, lambda t: 0.0, lambda t: 1.0 if 4 <= t < 10 else 0.0), 0.0),
    ("Braking hard while leaned (40 % stick)", 12.0, (6.0, 10.0), corner(0.0, 0.4, brake_at=7.0), 0.0),
    ("Fast corner, 60 % stick, 10 deg off-camber", 12.0, (6.0, 10.0), corner(0.6, 0.6), 10.0),
    ("Throttle slide: full throttle + full stick", 12.0, (6.0, 10.0), corner(1.0, 1.0), 0.0),
    ("Full stick turn, asphalt until 7.5 s then this surface", 12.0, (6.0, 10.0), corner(0.6, 1.0), 0.0, 7.5),
]


def evaluate(res, mu, slope_deg, asphalt_until=None, throttle=None):
    """-> per-sample arrays: lean needed (deg), lean available (deg), grip used, state (0 grip, 1 warn, 2 slide,
    3 crashed), and the crash time (or None)."""
    t = res[:, 0]
    v = res[:, 2] / 3.6
    # averaged over 100 ms: the plugin sees the body once per frame, right after its own write (first runs measured
    # every 1 ms physics step, i.e. the tyres' push between two writes, as lean demand)
    a_side = np.convolve(np.abs(v * res[:, 8]), np.ones(100) / 100, mode="same")
    dt = np.gradient(t)
    a_lon = np.abs(np.gradient(v) / np.maximum(dt, 1e-6))
    a_lon = np.convolve(a_lon, np.ones(50) / 50, mode="same")      # 50 ms average (the physics steps are 1 ms)
    need = np.degrees(np.arctan(a_side / 9.81))
    mu_t = np.full_like(t, mu) if asphalt_until is None else np.where(t < asphalt_until, 1.15, mu)
    avail_t = np.degrees(np.arctan(mu_t)) - slope_deg
    mu_eff = np.tan(np.radians(np.maximum(avail_t, 1.0)))
    used = np.sqrt(a_side ** 2 + a_lon ** 2) / (mu_eff * 9.81)
    leaning = a_side > 0.5 * mu_eff * 9.81
    avail = avail_t
    state = np.where(used < WARN, 0, np.where(used < SLIDE, 1, 2))
    crash, slide_t = None, 0.0
    for i in range(len(t)):
        if crash is not None:
            state[i] = 3
            continue
        if state[i] == 2 and not leaning[i]:
            state[i] = 1                 # wheelspin / lock-up with the bike upright: a warning, not a fall
        if state[i] == 2:
            slide_t += dt[i]
            drift = throttle is not None and throttle[i] > 0.1
            if (not drift and (slide_t > SLIDE_TIME or used[i] > INSTANT)) or (drift and (slide_t > DRIFT_TIME or used[i] > DRIFT_INSTANT)):
                crash = t[i]
                state[i] = 3
        else:
            slide_t = 0.0
    return need, avail, used, state, crash


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(bp.ROOT, "game_dumps", "bike_build", "lean_sim_%s.png"))
    a = ap.parse_args()
    for design in ("A", "B"):
        run_design(design, a.out % design)


def run_design(design, out):
    from PIL import Image, ImageDraw
    cw, ch = 380, 210
    W, H = 260 + cw * len(SURFACES), 70 + ch * len(SCENARIOS)
    img = Image.new("RGB", (W, H), (250, 250, 247))
    d = ImageDraw.Draw(img)
    d.text((W - 420, 8), "DESIGN %s: %s" % (design, "full stick = asphalt limit everywhere (hardcore)" if design == "A"
                                                else "full stick = this surface's safe limit"), fill=(150, 20, 10))
    d.text((10, 8), "Lean and crash simulator: RED = lean the turn needs, dashed = lean the surface allows (49 / 37 / 31 / 24 deg), "
                    "background: green = grip, yellow = warning (wobble), orange = sliding, grey = crashed (bike on its side).", fill=(0, 0, 0))
    d.text((10, 26), "Same rides on each surface, steering assist on (full stick = 85 %% of the grip: A asphalt's, B this surface's). Thin blue = speed. "
                     "Lowside: slide > 0.25 s or > 125 %% (throttle drift: > 1 s or > 130 %%).", fill=(0, 0, 0))
    for c, (sname, mu) in enumerate(SURFACES):
        d.text((260 + c * cw + 10, 50), "%s (mu %.2f, %.0f deg max)" % (sname, mu, math.degrees(math.atan(mu))), fill=(0, 0, 0))
    print("%-44s %-15s %8s %8s %8s %s" % ("scenario", "surface", "need max", "allowed", "grip max", "result"))
    for r, sc in enumerate(SCENARIOS):
        name, t_end, win, make, slope = sc[:5]
        asphalt_until = sc[5] if len(sc) > 5 else None
        y0 = 70 + r * ch
        d.multiline_text((10, y0 + 20), name.replace(", ", ",\n"), fill=(0, 0, 0))
        for c, (sname, mu) in enumerate(SURFACES):
            p = dict(rs.T9, friction=tuple(f * mu / 1.15 for f in rs.T9["friction"]))
            cfg = dict(rs.LAYER)
            safe = lambda m: SAFE * math.tan(math.radians(max(math.degrees(math.atan(m)) - slope, 1.0)))
            inner = make()

            def script(t, inner=inner, cfg=cfg, mu=mu):
                m = 1.15 if asphalt_until is not None and t < asphalt_until else mu
                cfg["assist_g"] = SAFE * 1.15 if design == "A" else safe(m)   # the assist's full-stick limit
                return inner(t)
            res = bp.simulate(p, "boxes", "ground", t_end=t_end, script_fn=script,
                              hook=rs.make_layer(cfg, {}, script), hook_dt=rs.FRAME)
            probe = make()
            thr = np.array([probe(tt)[0] for tt in res[:, 0]])
            need, avail, used, state, crash = evaluate(res, mu, slope, asphalt_until, thr)
            gx, gy, gw, gh = 260 + c * cw + 8, y0 + 4, cw - 16, ch - 12
            cols = {0: (226, 240, 222), 1: (250, 238, 190), 2: (250, 205, 160), 3: (205, 205, 205)}
            n = len(res)
            for k in range(0, n, 20):
                x = gx + gw * res[k, 0] / t_end
                d.line([x, gy, x, gy + gh], fill=cols[int(state[k])], width=3)
            d.rectangle([gx, gy, gx + gw, gy + gh], outline=(170, 170, 170))
            sc = gh / 95.0
            for k in range(0, n - 400, 400):
                d.line([gx + gw * res[k, 0] / t_end, gy + gh - avail[k] * sc, gx + gw * res[k + 200, 0] / t_end,
                        gy + gh - avail[k + 200] * sc], fill=(60, 60, 60))
            pts, fall = [], None
            for k in range(0, n, 10):
                lean = need[k]
                if crash is not None and res[k, 0] >= crash:
                    fall = fall if fall is not None else lean
                    lean = min(90.0, fall + (90.0 - fall) * min(1.0, (res[k, 0] - crash) / 0.4))
                pts.append((gx + gw * res[k, 0] / t_end, gy + gh - lean * sc))
            d.line(pts, fill=(200, 40, 30), width=2)
            d.line([(gx + gw * res[k, 0] / t_end, gy + gh - abs(res[k, 2]) * gh / 140) for k in range(0, n, 20)], fill=(70, 110, 200), width=1)
            m = (res[:, 0] >= win[0]) & (res[:, 0] <= win[1])
            result = "CRASH at %.1f s (%.0f km/h)" % (crash, abs(res[np.searchsorted(res[:, 0], crash), 2])) if crash is not None else (
                "warning %.1f s" % (np.sum(state[m] == 1) * 1e-3) if np.any(state[m] == 1) else "fine")
            d.text((gx + 4, gy + 3), result, fill=(160, 20, 10) if crash is not None else (60, 60, 60))
            print("%s %-44s %-15s %7.0f %7.0f %7.0f%% %s" % (design, name[:44], sname, need[m].max(), avail[m].min(), used[m].max() * 100, result))
    img.save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()
