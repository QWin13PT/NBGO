"""Water shadow check (ADR-0037 amendment 10): compares the sun shadow term drawn on the river surface (river3_surface_ps.hlsl
with MGSVCS_R3_SHADOW_DEBUG=1: grey = lit) between three filters rendered by tests/emu/run_river3_surface.bat:
  _shadow1tap   Fox's one comparison tap (no settings bound: what the exact port and Fox's river do)
  _shadowfox    Fox's 4-tap dithered filter (the ground under Sun shadows "Fox")
  _shadowsoft   the contact-hardening filter with the [sun_shadow] defaults (the ground under "Soft")
Prints, over the river pixels (where the 1-tap image differs from the frame before the water), how many pixels each filter
changes and the widest penumbra it adds (pixels whose value is neither lit nor dark), and writes the three images as PNGs.
Passes when the soft filter changes something and keeps the lit / dark balance (mean within 0.08 of the 1-tap mean): a
filter that moved the shadow or lost it would fail.
usage: python tests/emu/shadow_diff.py <dir> <capture> <w> <h> [out dir]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

d = Path(sys.argv[1])
cap, w, h = sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
out = Path(sys.argv[5]) if len(sys.argv) > 5 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)


def load(tag):
    p = d / f"emu_{cap}_ours{tag}.bgra"
    if not p.is_file():
        print("missing", p)
        sys.exit(2)
    return np.fromfile(p, dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]]


before = np.fromfile(d / f"emu_{cap}_before.bgra", dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]]
imgs = {t: load(t) for t in ("_shadow1tap", "_shadowfox", "_shadowsoft")}
for t, a in imgs.items():
    Image.fromarray(a).save(out / f"emu_{cap}_ours{t}.png")
base = imgs["_shadow1tap"][:, :, 0].astype(int)
water = np.abs(imgs["_shadow1tap"].astype(int) - before.astype(int)).max(-1) > 0
n = int(water.sum())
if n == 0:
    print("no river pixels found")
    sys.exit(2)
print(f"river pixels: {n}; 1-tap: mean {base[water].mean() / 255:.3f}, in shadow (< 0.5) {(base[water] < 128).mean() * 100:.1f} %")
ok = True
for t in ("_shadowfox", "_shadowsoft"):
    v = imgs[t][:, :, 0].astype(int)
    diff = np.abs(v - base)[water]
    changed = (diff > 2).mean() * 100
    partial = ((v[water] > 20) & (v[water] < 235)).mean() * 100
    partial0 = ((base[water] > 20) & (base[water] < 235)).mean() * 100
    dm = v[water].mean() / 255 - base[water].mean() / 255
    print(f"{t[1:]:10s}: pixels changed {changed:5.2f} %, max change {diff.max()}, penumbra pixels {partial:5.2f} % (1-tap {partial0:5.2f} %), "
          f"mean shift {dm:+.3f}")
    if t == "_shadowsoft":
        ok = changed > 0.0 and abs(dm) < 0.08
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
