"""Offline driving-physics simulator for the motorcycle test packs (no game needed).

A generic raycast-vehicle model (how most game vehicles of this kind work; Fox's own internals are not documented):
one rigid body (mass, box inertia, centre of mass), each physics wheel a spring + damper probing the ground straight
below its bone, tyre forces at the contact (grip-limited lateral force, drive / brake force along the wheel), engine
curve and brakes from the pack. It replays a scripted ride (accelerate, turn left, turn right, slalom, brake) and
plots the body's roll (lean) and the path, for several setups side by side.

Validation against the human's rides: T6 (centre of mass -0.6) rolled OUT of turns; T7 (-1.5) fell to one side and
stayed there, not recovering when accelerating. The model has two unknowns, tested as variants:
  - where the centre-of-mass offset is measured from (the model origin on the ground, or the collision boxes' centre)
  - where the sideways tyre forces act (at the ground contact, or at wheel-centre height, a common arcade trick).
The variant that reproduces BOTH rides is the one to tune with.

Usage: python tools/bike_physics.py [--out sheet.png]
"""
from __future__ import annotations

import argparse
import math
import os

import numpy as np

G = 9.81
DRIVE_SCALE = 2.5   # calibration: the stock 4WD then pulls ~2.7 m/s^2 from rest (an ordinary jeep); same for every setup
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

BIKE = {
    "mass": 350.0,
    # collision boxes (centre, half size) from plv.ph as patched (T6/T7)
    "boxes": [((0, 0.62, 0.0), (0.25, 0.28, 0.95)), ((0, 0.98, -0.25), (0.20, 0.10, 0.45))],
    # physics wheels: bone positions (front pair on the axle, rear at +-0.30), radius, suspension
    "wheels": [((0.0, 0.330, 0.785), 0), ((0.0, 0.330, 0.785), 0), ((0.30, 0.320, -0.716), 1), ((-0.30, 0.320, -0.716), 1)],
    "radius": (0.33, 0.32), "susp_len": (0.35, 0.32), "susp_force": (1.8, 1.8), "damp": (0.02, 0.02),
    "wheel_offset_y": (-0.162, -0.122), "friction": (1.20, 1.05), "brake": (6000.0, 2500.0), "share": (0.0, 1.0),
    "rpm": (0, 1250, 2500, 3750, 5000, 6250, 7500, 15000), "torque": (95, 110, 125, 135, 140, 128, 100, 25),
    "com": (0.0, -0.60, 0.0), "max_steer": 30.0,
}


STOCK_4WD = dict(BIKE, mass=1000.0, boxes=[((0, 0.875, -0.13), (0.85, 0.325, 1.85)), ((0, 1.3, -0.5), (0.8, 0.205, 0.2))],
                 wheels=[((0.75, 0.355, 1.197), 0), ((-0.75, 0.355, 1.197), 0), ((0.75, 0.355, -1.197), 1),
                         ((-0.75, 0.355, -1.197), 1)],
                 radius=(0.34, 0.34), susp_len=(0.35, 0.32), friction=(0.94, 1.34), brake=(1.5e4, 1.5e4),
                 share=(0.5, 0.5), rpm=(0, 1000, 2000, 3000, 4000, 5000, 6000, 12000),
                 torque=(190, 208, 230, 250, 260, 220, 160, 20), com=(0, -0.48, 0.5))
# T8: rear physics wheels +-0.60, rear springs 5.0, rear damping 0.06, centre of mass -0.6 (best of a 54-layout search)
T8 = dict(BIKE, wheels=[((0.0, 0.330, 0.785), 0), ((0.0, 0.330, 0.785), 0), ((0.60, 0.320, -0.716), 1),
                        ((-0.60, 0.320, -0.716), 1)], susp_force=(1.8, 5.0), damp=(0.02, 0.06), com=(0.0, -0.6, 0.0),
          friction=(1.15, 1.30))   # 1.20 / 1.05 spun round in a hard turn at ~95 km/h


def box_centre(p):
    vols = [8 * h[0] * h[1] * h[2] for _, h in p["boxes"]]
    return sum(np.array(c) * v for (c, _), v in zip(p["boxes"], vols)) / sum(vols)


def inertia(p, com):
    m = p["mass"]
    vols = np.array([8 * h[0] * h[1] * h[2] for _, h in p["boxes"]])
    I = np.zeros((3, 3))
    for ((c, h), v) in zip(p["boxes"], vols):
        mi = m * v / vols.sum()
        a, b, d = (2 * np.array(h)) ** 2
        Ib = mi / 12 * np.diag([b + d, a + d, a + b])
        r = np.array(c) - com
        I += Ib + mi * (np.dot(r, r) * np.eye(3) - np.outer(r, r))
    return I


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz])


def quat_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def interp(xs, ys, x):
    return float(np.interp(x, xs, ys))


def script(t):
    """Scripted ride -> (throttle 0..1, brake 0..1, steer -1..1; + = left)."""
    if t < 6:
        return 1.0, 0.0, 0.0
    if t < 9:
        return 0.5, 0.0, 0.35
    if t < 12:
        return 0.5, 0.0, -0.35
    if t < 16:
        return 0.6, 0.0, 0.4 * math.sin((t - 12) * math.pi / 1.5)
    if t < 18:
        return 0.0, 1.0, 0.0
    return 0.0, 0.0, 0.0


def simulate(p, com_from="origin", lateral_at="ground", t_end=20.0, dt=1 / 1000, script_fn=None, hook=None, hook_dt=1 / 30):
    """Columns: t, roll deg (+ right), forward speed km/h, x, z, steer input, yaw rate (body), slip angle deg
    (velocity vs heading, + = sliding to the left), world yaw rate (rad/s), heading (rad). `hook(t, R, v, w)` runs every
    hook_dt like the plugin's once-per-frame layer and may change v / w in place (tools/bike_ride_sim.py)."""
    script_fn = script_fn or script
    next_hook = 0.0
    com = np.array(p["com"], float) + (box_centre(p) if com_from == "boxes" else 0.0)
    I = inertia(p, com)
    Iinv = np.linalg.inv(I)
    m = p["mass"]
    x = np.array([0.0, 0.0, 0.0]) + com          # world position of the centre of mass (model origin on the ground)
    q = np.array([0.0, 0.0, 0.0, 1.0])
    v = np.zeros(3)
    w = np.zeros(3)
    rng = np.random.default_rng(1)
    w += rng.normal(0, 0.02, 3)                   # a tiny nudge so unstable setups show themselves
    n_axle = [sum(1 for _, a in p["wheels"] if a == k) for k in (0, 1)]
    prev_comp = [0.0] * len(p["wheels"])
    out = []
    t = 0.0
    while t < t_end:
        R = quat_mat(q)
        if hook is not None and t >= next_hook:
            hook(t, R, v, w)
            next_hook += hook_dt
        thr, brk, st = script_fn(t)
        F = np.array([0.0, -m * G, 0.0])
        T = np.zeros(3)
        fwd_body = R @ np.array([0, 0, 1.0])
        speed = float(np.dot(v, fwd_body))
        for k, (hp, axle) in enumerate(p["wheels"]):
            r = p["radius"][axle]
            L = p["susp_len"][axle]
            # spring top = the wheel bone (wheel centre at rest) raised by half the travel: at rest the spring sits
            # mid-travel and the tyre touches the ground (bone height ~ wheel radius in every pack)
            hp_w = x + R @ (np.array(hp) + np.array([0, L * 0.5, 0]) - com)
            down = -(R @ np.array([0, 1.0, 0]))
            if down[1] >= -0.2:
                prev_comp[k] = 0.0
                continue
            dist = hp_w[1] / -down[1]                  # ray down to the flat ground y = 0
            comp = (L + r) - dist
            if comp <= 0 or dist < 0:
                prev_comp[k] = 0.0
                continue
            comp = min(comp, L)
            # maxSuspensionForce read as full-compression force / static wheel load (HYPOTHESIS); damping ratio
            # 0.4 + 10 x the pack's damping factor (0.02 -> 0.6)
            load = m * G / len(p["wheels"])
            kspring = p["susp_force"][axle] * load / L
            cdamp = (0.4 + 10 * p["damp"][axle]) * 2 * math.sqrt(kspring * load / G)
            fs = kspring * comp + cdamp * (comp - prev_comp[k]) / dt
            prev_comp[k] = comp
            N = max(fs, 0.0)
            up_w = np.array([0, 1.0, 0])
            contact = hp_w + down * dist
            rel = contact - x
            vel = v + np.cross(w, rel)
            steer = math.radians(p["max_steer"] * st) if axle == 0 else 0.0
            f_dir = R @ np.array([math.sin(steer), 0, math.cos(steer)])
            f_dir[1] = 0
            f_dir /= np.linalg.norm(f_dir)
            l_dir = np.cross(up_w, f_dir)
            mu = p["friction"][axle]
            v_lat = float(np.dot(vel, l_dir))
            f_lat = -mu * N * math.tanh(v_lat / 1.5)   # full grip at ~1.5 m/s side slip
            wheel_w = math.degrees(abs(speed) / r)
            drive = DRIVE_SCALE * thr * interp(p["rpm"], p["torque"], wheel_w) * p["share"][axle] * 2 / n_axle[axle] / r
            brake = brk * p["brake"][axle] / r * math.copysign(1, speed) if abs(speed) > 0.2 else 0.0
            f_lon = drive - brake - 0.015 * N * math.copysign(1, speed)
            cap = mu * N
            mag = math.hypot(f_lat, f_lon)
            if mag > cap > 0:
                f_lat, f_lon = f_lat * cap / mag, f_lon * cap / mag
            susp = N * up_w
            tyre = f_lat * l_dir + f_lon * f_dir
            F += susp + tyre
            app = contact if lateral_at == "ground" else contact + up_w * r
            T += np.cross(contact - x, susp) + np.cross(app - x, tyre)
        F += -0.4 * v * np.linalg.norm(v)                 # air drag
        v += F / m * dt
        Iw = R @ Iinv @ R.T
        w += Iw @ (T - np.cross(w, R @ I @ R.T @ w)) * dt
        w *= 0.9995
        x += v * dt
        q = q + 0.5 * quat_mul(np.r_[w, 0.0], q) * dt
        q /= np.linalg.norm(q)
        R = quat_mat(q)
        right = R @ np.array([-1.0, 0, 0])                # +X is the bike's left
        roll = math.degrees(math.asin(np.clip(-right[1], -1, 1)))   # + = leaning to the right
        yaw_rate = float((R.T @ w)[1])
        fwd_now = R @ np.array([0, 0, 1.0])
        left_now = R @ np.array([1.0, 0, 0])
        vf, vl = float(np.dot(v, fwd_now)), float(np.dot(v, left_now))
        slip = math.degrees(math.atan2(vl, abs(vf))) if math.hypot(vf, vl) > 1.0 else 0.0
        heading = math.atan2(fwd_now[0], fwd_now[2])
        out.append((t, roll, speed * 3.6, x[0], x[2], st, yaw_rate, slip, float(w[1]), heading))
        if os.environ.get("BIKE_DEBUG") and abs(t - 1.0) < dt / 2:
            print("debug t=1: F", np.round(F, 1), "v", np.round(v, 3), "speed", round(speed, 3))
        t += dt
        if abs(roll) > 80:
            break
    return np.array(out)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "game_dumps", "bike_build", "physics.png"))
    a = ap.parse_args()
    from PIL import Image, ImageDraw
    setups = [("stock 4WD", STOCK_4WD), ("T6 (rode: leaned out)", dict(BIKE, com=(0, -0.6, 0))),
              ("T7 (rode: fell to one side)", dict(BIKE, com=(0, -1.5, 0))), ("T8 (new)", T8)]
    # calibrated 2026-10-14: this variant reproduces all three rides (the 4WD leans out a little, T6 leans out of both
    # turns, T7 lurches and falls to one side); "hub" made T6 fall over, which it did not; "origin" puts the 4WD's
    # centre of mass under the ground
    variants = [("boxes", "ground")]
    W, H = 1500, 260 * ((len(setups) + 1) // 2) + 40
    img = Image.new("RGB", (W, H), (250, 250, 247))
    d = ImageDraw.Draw(img)
    d.text((10, 8), "Roll (lean) over a scripted ride: 0-6 s accelerate, 6-9 left turn, 9-12 right turn, 12-16 slalom, "
                    "16-18 brake. Positive = leaning RIGHT. A real bike leans into the turn: right during right turns.",
           fill=(0, 0, 0))
    cf, la = variants[0]
    for i, (name, p) in enumerate(setups):
        if True:
            y0 = 40 + (i // 2) * 260
            res = simulate(p, cf, la)
            x0 = 20 + (i % 2) * 740
            gx, gy, gw, gh = x0, y0 + 20, 700, 200
            d.rectangle([gx, gy, gx + gw, gy + gh], outline=(190, 190, 190))
            d.line([gx, gy + gh / 2, gx + gw, gy + gh / 2], fill=(220, 220, 220))
            for tt in range(0, 21, 2):
                d.line([gx + gw * tt / 20, gy + gh - 4, gx + gw * tt / 20, gy + gh], fill=(150, 150, 150))
            for lo, hi, col in ((6, 9, (225, 235, 250)), (9, 12, (250, 232, 225))):
                d.rectangle([gx + gw * lo / 20, gy + 1, gx + gw * hi / 20, gy + gh - 1], fill=col)
            scale = gh / 2 / 45.0
            pts = [(gx + gw * row[0] / 20, gy + gh / 2 - row[1] * scale) for row in res[::8]]
            if len(pts) > 1:
                d.line(pts, fill=(200, 60, 40), width=2)
            spd = [(gx + gw * row[0] / 20, gy + gh - row[2] * gh / 160) for row in res[::8]]
            if len(spd) > 1:
                d.line(spd, fill=(120, 160, 200), width=1)
            tl = res[(res[:, 0] > 7.5) & (res[:, 0] < 9)][:, 1].mean() if len(res) else float("nan")
            tr = res[(res[:, 0] > 10.5) & (res[:, 0] < 12)][:, 1].mean() if len(res) and res[-1, 0] > 11 else float("nan")
            fell = "FELL OVER at %.1f s" % res[-1, 0] if abs(res[-1, 1]) > 80 else "stayed up"
            d.text((gx + 4, gy + 4), f"{name}: left turn roll {tl:+.1f} deg, right turn roll {tr:+.1f} deg, {fell}",
                   fill=(30, 30, 30))
            d.text((gx + 4, gy + gh - 16), "red = roll (+-45 deg full scale), blue = speed (0-160 km/h); shaded: "
                                           "blue = left turn, red = right turn", fill=(110, 110, 110))
    img.save(a.out)
    print("wrote", a.out)
    for cf, la in variants:
        for name, p in setups:
            res = simulate(p, cf, la)
            tl = res[(res[:, 0] > 7.5) & (res[:, 0] < 9)][:, 1].mean()
            tr = res[(res[:, 0] > 10.5) & (res[:, 0] < 12)][:, 1].mean() if res[-1, 0] > 11 else float("nan")
            print("%-7s %-7s %-12s left-turn roll %+6.1f  right-turn roll %+6.1f  end roll %+6.1f  %s" % (
                cf, la, name, tl, tr, res[-1, 1], "FELL" if abs(res[-1, 1]) > 80 else ""))


if __name__ == "__main__":
    main()
