"""Offline handling comparison for the motorcycle (no game needed): stock 4WD vs current test pack vs a tuned profile.

Fox's vehicle physics are not documented, so this is a SIMPLE model with stated assumptions, meant for RELATIVE
comparison against the stock 4WD (whose in-game feel the human knows), not absolute numbers:
  - drive: each driven wheel gets engine torque x its axle's share (torqueDistributions; empty = even split over the
    axles, as the 4WD), force = torque / wheel radius, capped by tyre grip (friction x the axle's static load).
    The engine curve's x axis (specPointAngularVelocity) is read as wheel speed in degrees per second. HYPOTHESIS.
  - resistance: aerodynamic drag c * v^2, c calibrated so the stock 4WD tops out at ~110 km/h (assumption), the bike
    and rider have ~35 % of the 4WD's frontal area; rolling resistance 1.5 % of weight.
  - brakes: per-wheel brake torque / radius, capped by grip; engine braking ignored.
  - cornering: grip-limited lateral acceleration = min axle friction x g; tip-over limit for a narrow track =
    g x (half track) / centre-of-gravity height (the bike's four physics wheels: rear at +-0.30, front on the axle).
  - turning radius at a given steering angle = wheelbase / tan(angle) (low-speed geometry).
Outputs a chart (speed vs time, braking distance, cornering) and a table, so a profile can be judged before any
in-game test.

Usage: python tools/bike_handling.py [--out chart.png]
"""
from __future__ import annotations

import argparse
import math
import os
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

G = 9.81

# Stock west 4WD (plv.veh / plv.ph, read 2026-10-14).
STOCK_4WD = {
    "name": "stock 4WD", "mass": 1000.0, "wheelbase": 2.394, "track": 1.50, "cg_height": 0.40, "area": 1.0,
    "radius": (0.34, 0.34), "friction": (0.94, 1.34), "brake": (1.5e4, 1.5e4), "share": (0.5, 0.5),
    "rpm": (0, 1000, 2000, 3000, 4000, 5000, 6000, 12000), "torque": (190, 208, 230, 250, 260, 220, 160, 20),
}
# T5 = what the test packs so far use: the 4WD's engine / brakes / mass on the bike's wheels and wheelbase.
T5 = dict(STOCK_4WD, name="T5 (4WD settings on the bike)", wheelbase=1.501, track=0.60, cg_height=0.05, area=0.35,
          radius=(0.33, 0.32))
# Tuned motorcycle profile (proposal): real T140 proportions + Days Gone-style feel.
BIKE = dict(
    T5, name="T6 tuned bike",
    mass=350.0,                      # 200 kg bike + rider and kit (the 4WD's 1000 kg made it a truck in disguise)
    share=(0.0, 1.0),                # rear-wheel drive (torqueDistributions [0, 1], as the APC / tank use the array)
    torque=(95, 110, 125, 135, 140, 128, 100, 25),   # ~0.53x the 4WD's curve for 0.35x the mass: ~1.6x the pull
    rpm=(0, 1250, 2500, 3750, 5000, 6250, 7500, 15000),   # curve stretched 1.25x: higher top speed
    friction=(1.15, 1.30),           # T8: 1.20 / 1.05 (loose rear) spun round in the physics sim; rear grippier
    brake=(6000.0, 2500.0),          # front-biased brakes, like the real bike (front disc does most of the work)
)
PROFILES = [STOCK_4WD, T5, BIKE]


def interp(xs, ys, x):
    if x <= xs[0]:
        return ys[0]
    for (x0, y0), (x1, y1) in zip(zip(xs, ys), zip(xs[1:], ys[1:])):
        if x <= x1:
            return y0 + (y1 - y0) * (x - x0) / (x1 - x0)
    return ys[-1]


def drag_coeff() -> float:
    """Calibrate c so the stock 4WD's drive force equals resistance at 110 km/h."""
    p = STOCK_4WD
    v = 110 / 3.6
    f = drive_force(p, v)
    return (f - 0.015 * p["mass"] * G) / (v * v)


def drive_force(p, v: float) -> float:
    f = 0.0
    for axle in (0, 1):
        r = p["radius"][axle]
        w_deg = math.degrees(v / r)
        t = interp(p["rpm"], p["torque"], w_deg) * p["share"][axle]
        grip = p["friction"][axle] * p["mass"] * G * 0.5      # static 50/50 load
        f += min(2 * t / r, grip)
    return f


def accel_run(p, c, t_end=40.0, dt=0.01):
    v, t, out = 0.0, 0.0, []
    while t < t_end:
        a = (drive_force(p, v) - c * p["area"] * v * v - 0.015 * p["mass"] * G) / p["mass"]
        v = max(0.0, v + a * dt)
        t += dt
        out.append((t, v * 3.6))
    return out


def time_to(run, kmh):
    for t, v in run:
        if v >= kmh:
            return t
    return float("nan")


def top_speed(p, c):
    lo, hi = 0.0, 120.0
    for _ in range(60):
        v = (lo + hi) / 2
        if drive_force(p, v) - c * p["area"] * v * v - 0.015 * p["mass"] * G > 0:
            lo = v
        else:
            hi = v
    return lo * 3.6


def braking_distance(p, v_kmh=100.0):
    decel = 0.0
    for axle in (0, 1):
        f = min(2 * p["brake"][axle] / p["radius"][axle], p["friction"][axle] * p["mass"] * G * 0.5)
        decel += f / p["mass"]
    v = v_kmh / 3.6
    return v * v / (2 * decel), decel


def cornering(p):
    grip = min(p["friction"]) * G
    tip = G * (p["track"] / 2) / max(p["cg_height"], 0.01)
    return min(grip, tip), grip, tip


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "game_dumps", "bike_build", "handling.png"))
    a = ap.parse_args()
    c = drag_coeff()
    rows = []
    runs = []
    for p in PROFILES:
        run = accel_run(p, c)
        runs.append(run)
        dist, decel = braking_distance(p)
        lat, grip, tip = cornering(p)
        r20 = p["wheelbase"] / math.tan(math.radians(20))
        balance = "oversteer (rear lets go first)" if p["friction"][1] < p["friction"][0] else "understeer (front lets go first)"
        rows.append((p["name"], time_to(run, 50), time_to(run, 80), top_speed(p, c), dist, lat / G, r20, balance))
    print("%-30s %7s %7s %9s %9s %9s %8s  %s" % ("profile", "0-50", "0-80", "top km/h", "brake 100", "corner g", "R@20deg", "balance"))
    for r in rows:
        print("%-30s %6.1fs %6.1fs %9.0f %8.1fm %9.2f %7.1fm  %s" % r)
    ref = rows[0]
    for r in rows[1:]:
        print("  %s vs stock 4WD: accelerates %.1fx quicker (0-50), top speed %.2fx, turns %.0f %% tighter at the same "
              "steering angle" % (r[0], ref[1] / r[1], r[3] / ref[3], 100 * (1 - r[6] / ref[6])))
    # chart
    from PIL import Image, ImageDraw
    W, H = 1200, 520
    img = Image.new("RGB", (W, H), (250, 250, 247))
    d = ImageDraw.Draw(img)
    cols = [(120, 120, 120), (200, 120, 40), (40, 110, 200)]
    x0, y0, w, h = 60, 40, 560, 400
    d.rectangle([x0, y0, x0 + w, y0 + h], outline=(180, 180, 180))
    d.text((x0, 12), "speed (km/h) vs time (s), full throttle on flat ground", fill=(0, 0, 0))
    vmax = 160.0
    for k in range(0, 161, 20):
        yy = y0 + h - h * k / vmax
        d.line([x0, yy, x0 + w, yy], fill=(232, 232, 232))
        d.text((x0 - 32, yy - 6), str(k), fill=(90, 90, 90))
    for s in range(0, 41, 5):
        xx = x0 + w * s / 40
        d.text((xx - 4, y0 + h + 6), str(s), fill=(90, 90, 90))
    for run, col in zip(runs, cols):
        pts = [(x0 + w * t / 40, y0 + h - h * min(v, vmax) / vmax) for t, v in run[::5]]
        d.line(pts, fill=col, width=3)
    # bars
    bx = 700
    d.text((bx, 12), "comparison (bars relative to the stock 4WD)", fill=(0, 0, 0))
    metrics = [("0-80 km/h (s, lower = quicker)", 2), ("top speed (km/h)", 3), ("braking 100-0 (m, lower = better)", 4),
               ("cornering grip (g)", 5), ("turning radius at 20 deg (m)", 6)]
    yy = 50
    for label, idx in metrics:
        d.text((bx, yy), label, fill=(30, 30, 30))
        ref = rows[0][idx]
        for k, (r, col) in enumerate(zip(rows, cols)):
            val = r[idx]
            ln = 380 * (val / ref if ref else 0) / 2
            d.rectangle([bx, yy + 16 + k * 14, bx + ln, yy + 26 + k * 14], fill=col)
            d.text((bx + ln + 6, yy + 14 + k * 14), "%.1f" % val, fill=(30, 30, 30))
        yy += 16 + 3 * 14 + 14
    for k, (r, col) in enumerate(zip(rows, cols)):
        d.rectangle([x0 + 10, y0 + 10 + k * 18, x0 + 24, y0 + 22 + k * 18], fill=col)
        d.text((x0 + 30, y0 + 9 + k * 18), r[0], fill=(30, 30, 30))
    d.text((10, H - 22), "Simple model, assumptions in tools/bike_handling.py; compare against the stock 4WD, not absolute.",
           fill=(110, 110, 110))
    img.save(a.out)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
