"""Ride simulator for the motorcycle: the game's vehicle physics (tools/bike_physics.py, calibrated on the human's
rides) with the T9 pack, with and without the plugin's R2 handling layer (src/plugin/mgsvcs_bike.h bike_body_frame),
over the situations that matter: a fast corner at full lock (the drift the human reported), a slow U-turn, a slalom,
braking in a turn, reversing while steering, a corner on the keyboard, and the F1 push test.

What is modelled:
- physics: one rigid body (350 kg, the two collision boxes, centre of mass -0.6), four raycast wheels at the T8/T9
  layout (front pair on the centre line, rear +-0.60), spring / damper, grip-limited tyre forces (T9 grip 1.40 /
  1.60), rear-wheel drive, engine and brake curves, air drag; 1 ms physics steps (bike_physics.simulate)
- the plugin layer exactly as written in C++, applied once per game frame (60 fps): sideways velocity removed with
  time constant slip_time, at most grip_side m/s^2; yaw rate clamped to min(turn_low x speed, turn_lat_g x g / speed)
  (between frames the physics steps on unclamped, so the effective limit is softer than the formula)
- input: gamepad = the stick value directly; keyboard = A / D on-off, the game ramps the steering angle (ASSUMED
  4 / s, full lock in a quarter second; the real ramp is not measured)
- what you see: the plugin's drawn lean (atan(speed x turn rate / g), 40 deg max, 0.15 s smoothing) on top of the
  physics body's own roll
Not modelled: terrain (flat ground), Snake's weight, collisions, the game's own steering filters beyond the ramp.

Usage: python tools/bike_ride_sim.py [--out game_dumps/bike_build/ride_sim.png]
"""
from __future__ import annotations

import argparse
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bike_physics as bp  # noqa: E402

T9 = dict(bp.T8, friction=(1.40, 1.60))
LAYER = {"grip_side": 15.0, "slip_time": 0.08, "turn_lat_g": 1.0, "turn_low": 0.47,   # [bike] defaults
         "leak_comp": 1, "slip_fade": 3.0,   # sweep 2026-10-15: on target (1.02 g for 1 g), U-turn 6 -> 7 km/h
         # 2nd in-game test (human: "should curve / lean much more, especially at slow speed"; log: 37 deg/s at 23 km/h
         # = a 10 m circle, the game's own steering, under our limit): the plugin steers itself from the stick / A-D
         # toward a motorcycle's turn rate min(assist_low x speed, assist_g x g / speed) (assist_low 0.4 = 2.5 m
         # tightest circle), time constant steer_tau; reverse capped at rev_max m/s (paddling with the feet)
         "steer_assist": 1, "assist_low": 0.5, "assist_g": 1.25, "steer_tau": 0.15, "rev_max": 1.5,
         # 3rd in-game test (human: "more fun, like Days Gone"): extra pull at full throttle fading out at accel_vmax,
         # and a power slide: throttle x |steer| removes less of the sideways slide and turns 35 % harder
         "accel": 3.0, "accel_vmax": 35.0, "slide": 0.5}
FRAME = 1 / 60   # the game ran ~60 fps (mgsvcs_core.log: 300 frames per 5 s); the layer acts once per frame


def make_layer(cfg, stats, script=None):
    """The C++ bike_body_frame handling block, per frame.
    leak_comp: between two writes the tyres turn the bike further, so a plain clamp averages ~30 % over the limit
    (first sim run); the turn rate gained since the last frame's write is measured and half of it subtracted from the
    next write, so the average over the frame sits on the limit. slip_fade (m/s): the slide removal fades in from 1 m/s
    to this speed (at walking pace it only drained speed in full-lock U-turns: 10 -> 6 km/h)."""
    last = {"w": None, "leak": 0.0}

    def hook(t, R, v, w):
        fwd, side, up = R @ np.array([0, 0, 1.0]), R @ np.array([1.0, 0, 0]), R @ np.array([0, 1.0, 0])
        if up[1] <= 0.8:
            last["w"] = None
            return
        vf, vs = float(np.dot(v, fwd)), float(np.dot(v, side))
        sp = abs(vf)
        if sp <= 1.0:
            last["w"] = None
            return
        if cfg["steer_assist"] and vf < -cfg["rev_max"]:
            v -= fwd * (vf + cfg["rev_max"])           # reverse: no faster than paddling
            vf = -cfg["rev_max"]
            sp = abs(vf)
        fade = min(1.0, (sp - 1.0) / max(cfg["slip_fade"] - 1.0, 0.01)) if cfg["slip_fade"] > 1.0 else 1.0
        thr, _, st_in = script(t) if script is not None else (0.0, 0.0, 0.0)
        slide_amt = min(1.0, cfg.get("slide", 0.0) * max(thr, 0.0) * abs(st_in) * min(1.0, sp / 5.0))
        fade *= 1.0 - 0.85 * slide_amt
        k = 1.0 - vf / max(cfg.get("accel_vmax", 35.0), 1.0)
        if cfg.get("accel", 0.0) > 0 and thr > 0.05 and k > 0 and vf > -0.5:
            v += fwd * cfg["accel"] * thr * k * FRAME
        cut = vs * (1.0 - math.exp(-FRAME / max(cfg["slip_time"], 0.005))) * fade
        lim = cfg["grip_side"] * FRAME
        cut = max(-lim, min(lim, cut))
        v -= side * cut
        if cfg["steer_assist"] and script is not None:
            st = script(t)[2]                            # + = left = yaw rate > 0 (heading toward the bike's +X)
            om_t = st * min(cfg["assist_low"] * sp, cfg["assist_g"] * 9.81 / sp) * (1.0 if vf >= 0 else -1.0) * (1.0 + 0.35 * slide_amt)
            # the game's tyres keep turning the bike between writes (first try: 1.7 g for a 1 g target): measure what
            # they added since the last write and aim that much lower / higher (half, as for the clamp)
            if last.get("aw") is not None:
                last["push"] = last.get("push", 0.0) + ((w[1] - last["aw"]) - last.get("push", 0.0)) * 0.3
            want = last.get("want", w[1]) + (om_t - last.get("want", w[1])) * (1.0 - math.exp(-FRAME / cfg["steer_tau"]))
            last["want"] = want
            w[1] = want - 0.5 * last.get("push", 0.0)
            last["aw"] = float(w[1])
            return
        om_max = min(cfg["turn_low"] * sp, cfg["turn_lat_g"] * 9.81 / sp)
        if abs(w[1]) > om_max:
            stats["clamped"] = stats.get("clamped", 0) + 1
            if cfg["leak_comp"] and last["w"] is not None and last["w"] * w[1] > 0:
                gained = abs(w[1]) - abs(last["w"])
                last["leak"] += (max(gained, 0.0) - last["leak"]) * 0.3
            else:
                last["leak"] = 0.0
            target = max(0.0, om_max - 0.5 * last["leak"]) if cfg["leak_comp"] else om_max
            w[1] = math.copysign(target, w[1])
            last["w"] = float(w[1])
        else:
            last["w"] = None
            last["leak"] = 0.0
    return hook


def push_hook(at, inner=None):
    done = []

    def hook(t, R, v, w):
        if inner is not None:
            inner(t, R, v, w)
        if t >= at and not done:
            v += (R @ np.array([0, 0, 1.0])) * 4.0
            done.append(t)
    return hook


def keyboard(target_fn, rate=4.0):
    """A / D: the steering angle moves toward the key's target at `rate` per second (game ramp, assumed)."""
    state = {"t": 0.0, "s": 0.0}

    def steer(t):
        dt = t - state["t"]
        state["t"] = t
        tgt = target_fn(t)
        d = tgt - state["s"]
        state["s"] += max(-rate * dt, min(rate * dt, d))
        return state["s"]
    return steer


def script_of(throttle, brake, steer):
    return lambda t: (throttle(t), brake(t), steer(t))


SCENARIOS = [
    ("Fast corner, full lock (gamepad)", 13.0, (6.0, 10.0), lambda:
     script_of(lambda t: 1.0 if t < 6 else 0.6, lambda t: 0.0, lambda t: 1.0 if 6 <= t < 10 else 0.0)),
    ("Slow U-turn, full lock (gamepad)", 11.0, (3.0, 9.0), lambda:
     script_of(lambda t: 0.3 if t < 3 else 0.15, lambda t: 0.0, lambda t: 1.0 if t >= 3 else 0.0)),
    ("Mid-speed corner, ~25 km/h, full lock (gamepad)", 12.0, (4.0, 10.0), lambda:
     script_of(lambda t: 0.45 if t < 4 else 0.3, lambda t: 0.0, lambda t: 1.0 if 4 <= t < 10 else 0.0)),
    ("Slalom at speed (gamepad)", 13.0, (5.0, 13.0), lambda:
     script_of(lambda t: 1.0 if t < 5 else 0.7, lambda t: 0.0, lambda t: 0.6 * math.sin((t - 5) * math.pi) if t >= 5 else 0.0)),
    ("Hard braking in a turn (gamepad)", 11.0, (6.0, 10.0), lambda:
     script_of(lambda t: 1.0 if t < 6 else 0.0, lambda t: 1.0 if t >= 7 else 0.0, lambda t: 0.6 if 6 <= t < 10 else 0.0)),
    ("Reversing while steering (gamepad)", 8.0, (1.0, 8.0), lambda:
     script_of(lambda t: -0.5, lambda t: 0.0, lambda t: 0.8 if t >= 2 else 0.0)),
    ("Corner on the keyboard (A held, released, held)", 13.0, (6.0, 11.0), lambda:
     script_of(lambda t: 1.0 if t < 6 else 0.7, lambda t: 0.0,
               keyboard(lambda t: 1.0 if (6 <= t < 8 or 8.5 <= t < 11) else 0.0))),
]


def drawn_lean(res):
    """The plugin's drawn lean (deg, + = top to the left), from the simulated motion."""
    lean, out = 0.0, []
    t, fwd, hd = res[:, 0], res[:, 2] / 3.6, np.unwrap(res[:, 9])
    for i in range(len(res)):
        if i % 33:
            out.append(lean)
            continue
        j = max(0, i - 33)
        dt = t[i] - t[j]
        yr = (hd[i] - hd[j]) / dt if dt > 0 else 0.0
        target = math.atan(fwd[i] * yr / 9.81)
        target = max(-math.radians(40), min(math.radians(40), target))
        if abs(fwd[i]) < 1.5:
            target *= abs(fwd[i]) / 1.5
        lean += (target - lean) * (dt / (0.15 + dt)) if dt > 0 else 0.0
        out.append(lean)
    return np.degrees(np.array(out))


def metrics(res, win):
    m = (res[:, 0] >= win[0]) & (res[:, 0] <= win[1])
    r = res[m]
    sp = np.abs(r[:, 2]) / 3.6
    yr = np.abs(r[:, 8])
    radius = np.where(yr > 0.05, sp / np.maximum(yr, 1e-6), np.inf)
    fell = abs(res[-1, 1]) > 80
    return {"slip_max": float(np.abs(r[:, 7]).max()), "slip_mean": float(np.abs(r[:, 7]).mean()),
            "speed": float(np.abs(r[:, 2]).mean()), "radius": float(np.median(radius[np.isfinite(radius)])) if np.isfinite(radius).any() else float("inf"),
            "yaw_max": float(np.degrees(yr.max())), "roll_max": float(np.abs(r[:, 1]).max()), "fell": fell}


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(bp.ROOT, "game_dumps", "bike_build", "ride_sim.png"))
    a = ap.parse_args()
    from PIL import Image, ImageDraw
    rows = len(SCENARIOS) + 1
    RH, W = 300, 1560
    img = Image.new("RGB", (W, 60 + RH * rows), (250, 250, 247))
    d = ImageDraw.Draw(img)
    d.text((10, 8), "Motorcycle ride simulator: game physics with the T9 pack (GREY = as now) vs + the plugin's motorcycle handling "
                    "(RED). Left: path seen from above, a tick every 0.5 s along the bike's heading (heading not along the path = "
                    "sliding).", fill=(0, 0, 0))
    d.text((10, 26), "Right: slip angle (how far the bike slides sideways, deg), speed (km/h, thin), drawn lean of the red run "
                     "(dashed, deg). Shaded = the manoeuvre.", fill=(0, 0, 0))
    print("%-48s %-6s %8s %8s %8s %8s %8s %8s" % ("scenario", "run", "slip max", "slip avg", "km/h", "radius m", "turn d/s", "roll max"))

    def run(script, t_end, layer, extra=None):
        stats = {}
        hook = make_layer(LAYER, stats, script) if layer else None
        if extra is not None:
            hook = extra(hook)
        res = bp.simulate(T9, "boxes", "ground", t_end=t_end, script_fn=script, hook=hook, hook_dt=FRAME)
        return res, stats

    def panel(row, name, t_end, win, runs):
        y0 = 50 + row * RH
        # path
        px, py, pw, ph = 10, y0 + 18, 420, RH - 30
        d.rectangle([px, py, px + pw, py + ph], outline=(190, 190, 190))
        allx = np.concatenate([r[:, 3] for r, _ in runs])
        allz = np.concatenate([r[:, 4] for r, _ in runs])
        span = max(allx.max() - allx.min(), allz.max() - allz.min(), 10.0) * 1.1
        cx, cz = (allx.max() + allx.min()) / 2, (allz.max() + allz.min()) / 2
        sc = min(pw, ph) / span

        def P(xx, zz):
            return px + pw / 2 - (xx - cx) * sc, py + ph / 2 - (zz - cz) * sc   # +X (bike left at start) drawn left

        for (res, _), col in zip(runs, ((150, 150, 150), (210, 50, 40))):
            pts = [P(r[3], r[4]) for r in res[::20]]
            d.line(pts, fill=col, width=2)
            for r in res[::500]:
                x0, z0 = P(r[3], r[4])
                hx, hz = math.sin(r[9]), math.cos(r[9])
                d.line([x0, z0, x0 - hx * 9, z0 - hz * 9], fill=col, width=3)
        d.text((px + 4, py + 4), "%.0f m across" % span, fill=(120, 120, 120))
        # plots
        gx, gy, gw, gh = 450, y0 + 18, 700, RH - 30
        d.rectangle([gx, gy, gx + gw, gy + gh], outline=(190, 190, 190))
        d.rectangle([gx + gw * win[0] / t_end, gy + 1, gx + gw * min(win[1], t_end) / t_end, gy + gh - 1], fill=(236, 240, 247))
        d.line([gx, gy + gh / 2, gx + gw, gy + gh / 2], fill=(215, 215, 215))
        sc_s = gh / 2 / 45.0
        for (res, _), col in zip(runs, ((150, 150, 150), (210, 50, 40))):
            d.line([(gx + gw * r[0] / t_end, gy + gh / 2 - r[7] * sc_s) for r in res[::10]], fill=col, width=2)
            d.line([(gx + gw * r[0] / t_end, gy + gh - abs(r[2]) * gh / 140) for r in res[::10]], fill=col, width=1)
        lean = drawn_lean(runs[1][0])
        res1 = runs[1][0]
        for k in range(0, len(res1) - 40, 40):
            if (k // 40) % 2 == 0:
                d.line([gx + gw * res1[k, 0] / t_end, gy + gh / 2 - lean[k] * sc_s, gx + gw * res1[k + 40, 0] / t_end,
                        gy + gh / 2 - lean[k + 40] * sc_s], fill=(60, 110, 200), width=1)
        d.text((gx + 4, gy + 4), "slip angle +-45 deg (thick), speed 0-140 km/h (thin), drawn lean (blue dashes)", fill=(110, 110, 110))
        # numbers
        tx = 1165
        d.text((tx, y0), name, fill=(0, 0, 0))
        for k, ((res, stats), label) in enumerate(zip(runs, ("as now", "+ handling"))):
            mt = metrics(res, win)
            txt = ("%s:\n  slide up to %.0f deg (avg %.1f)\n  %.0f km/h, turn radius %.0f m\n  turn rate up to %.0f deg/s\n"
                   "  body roll up to %.0f deg%s") % (label, mt["slip_max"], mt["slip_mean"], mt["speed"], mt["radius"],
                                                      mt["yaw_max"], mt["roll_max"], "  FELL OVER" if mt["fell"] else "")
            d.multiline_text((tx, y0 + 20 + k * 110), txt, fill=(150, 150, 150) if k == 0 else (190, 40, 30))
            print("%-48s %-6s %8.1f %8.1f %8.0f %8.1f %8.0f %8.1f%s" % (name[:48], "now" if k == 0 else "layer", mt["slip_max"],
                  mt["slip_mean"], mt["speed"], mt["radius"], mt["yaw_max"], mt["roll_max"], " FELL" if mt["fell"] else ""))
        if len(runs[1][0]):
            d.text((tx, y0 + 250), "drawn lean of the red run: up to %.0f deg" % np.abs(lean).max(), fill=(60, 110, 200))

    for i, (name, t_end, win, make) in enumerate(SCENARIOS):
        runs = [run(make(), t_end, False), run(make(), t_end, True)]
        panel(i, name, t_end, win, runs)
    # push test: cruise, F1 at 5 s
    cruise = script_of(lambda t: 0.4, lambda t: 0.0, lambda t: 0.0)
    runs = [run(cruise, 10.0, False), run(cruise, 10.0, False, extra=lambda h: push_hook(5.0, h))]
    panel(len(SCENARIOS), "F1 push test at 5 s (grey: no push, red: push)", 10.0, (5.0, 6.0), runs)
    r0, r1 = runs[0][0], runs[1][0]
    i5 = np.searchsorted(r1[:, 0], 5.2)
    print("push: speed at 5.2 s %.1f km/h without, %.1f km/h with the shove" % (r0[i5, 2], r1[i5, 2]))
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    img.save(a.out)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
