"""The flow-following ripples' cycle (ADR-0037 amendment 32), from tests/emu/run_river_cycle.bat: our river look rendered at
t = 10.30 and 12.30 s (one 2 s period apart) and in 0.04 s steps mid-cycle (10.48 -> 10.52), across the second copy's restart
(10.98 -> 11.02) and across the first copy's restart (11.98 -> 12.02), with the pattern jump off (_cyc0) and on (_cyc1).
PASS when
  - jump off: the frame one period later is the same frame (the pattern loops: the "back and forth" the human saw),
  - jump on: it is not (the mean change over the water is more than 4 x that of a 0.04 s step), and
  - jump on: a step across a restart changes the water no more than the same step mid-cycle (x 1.5 + 0.05 / 255), mean and
    99.9th percentile: the jump happens where that copy's weight is 0, so it is never seen.
Usage: python tests/emu/cycle_check.py <dir> <capture> <w> <h>
"""
import sys
from pathlib import Path

import numpy as np

d, cap, w, h = Path(sys.argv[1]), sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
TIMES = ("10.30", "12.30", "10.48", "10.52", "10.98", "11.02", "11.98", "12.02")


def load(j, t):
    return np.fromfile(d / f"emu_{cap}_ours_cyc{j}_{t}.bgra", dtype=np.uint8).reshape(h, w, 4)[:, :, :3].astype(float)


f = {(j, t): load(j, t) for j in (0, 1) for t in TIMES}
# the water the cycle moves: any pixel that differs between any two of the frames
water = np.zeros((h, w), bool)
for j in (0, 1):
    for t in TIMES[1:]:
        water |= np.abs(f[(j, t)] - f[(j, TIMES[0])]).max(-1) > 0
n = int(water.sum())
if n == 0:
    print("cycle: no water pixel changes with time (no flow under the water?) -> FAIL")
    sys.exit(1)


def diff(a, b):
    e = np.abs(a - b).max(-1)[water]
    return e.mean(), np.percentile(e, 99.9)


ok = True
print(f"cycle: {n} water pixels change with time")
for j in (0, 1):
    loop = diff(f[(j, "10.30")], f[(j, "12.30")])
    mid = diff(f[(j, "10.48")], f[(j, "10.52")])
    rb = diff(f[(j, "10.98")], f[(j, "11.02")])
    ra = diff(f[(j, "11.98")], f[(j, "12.02")])
    print(f"jump {'on ' if j else 'off'}: 2 s apart mean {loop[0]:.3f} (p99.9 {loop[1]:.1f}); 0.04 s steps: mid-cycle {mid[0]:.3f} "
          f"(p99.9 {mid[1]:.1f}), across copy B's restart {rb[0]:.3f} ({rb[1]:.1f}), across copy A's restart {ra[0]:.3f} ({ra[1]:.1f}) /255")
    if j == 0 and loop[0] > 0.01:
        print("  jump off: the frame 2 s later should be the same frame (is something else moving with time?)")
        ok = False
    if j == 1:
        if loop[0] <= 4.0 * mid[0]:
            print("  jump on: the frame 2 s later is still (nearly) the same frame")
            ok = False
        for name, r in (("B", rb), ("A", ra)):
            if r[0] > 1.5 * mid[0] + 0.05 or r[1] > 1.5 * mid[1] + 0.05:
                print(f"  jump on: the step across copy {name}'s restart is larger than mid-cycle (a visible pop)")
                ok = False
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
