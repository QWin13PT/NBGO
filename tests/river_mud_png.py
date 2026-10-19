"""PNGs and checks for tests/river_mud_test.cpp (river mud, ADR-0037 amendment 34).

Reads the mud_<tag>_<sec>s_<w>x<h>.rgba images (PNGs to captures/results/mud_<tag>_<sec>s.png) and the 40 s mud field
(mud_field_40s.f32: 512 x 512 float32, texel (x, z) = world ((x + 0.5) * 0.25, (z + 0.5) * 0.25) m) with the scene's geometry
(swirl_geom.f32, 256 x 256 cells of 0.5 m). PASS when
  - calm water: a cloud hangs round walker A behind the groyne (x 75.5-81.5, z 58.8-62.5): concentration above 0.4 somewhere and at
    least 1 m^2 above 0.15,
  - a current: the crossing at x = 40 m leaves a plume carried downstream (above 0.08 somewhere at x 44-52 m),
  - it stays local: at most 10 % of the water above 0.15, and none on the banks or rocks.
Usage: python -I tests/river_mud_png.py <dir> [png dir]
"""
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

d = Path(sys.argv[1])
out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)
n = 0
for p in sorted(d.glob("mud_*.rgba")):
    m = re.match(r"mud_(.+)_(\d+)s_(\d+)x(\d+)\.rgba", p.name)
    if not m:
        continue
    tag, sec, w, h = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
    a = np.fromfile(p, dtype=np.uint8).reshape(h, w, 4)[:, :, :3]
    Image.fromarray(a).save(out / f"mud_{tag}_{sec}s.png")
    n += 1
print(f"wrote {n} PNGs to {out}")

field = np.fromfile(d / "mud_field_40s.f32", dtype=np.float32).reshape(512, 512)   # [z, x]
geom = np.fromfile(d / "swirl_geom.f32", dtype=np.float32).reshape(256, 256, 4)
kind = np.repeat(np.repeat(geom[..., 1], 2, axis=0), 2, axis=1)                      # per 0.25 m cell
water = kind == 1.0
X = (np.arange(512) + 0.5) * 0.25
xs, zs = np.meshgrid(X, X)
ok = True
if not np.isfinite(field).all():
    print("FAIL: non-finite mud")
    ok = False
calm = (xs > 75.5) & (xs < 81.5) & (zs > 58.8) & (zs < 62.5)
cmax = float(field[calm].max())
carea = float((field[calm] > 0.15).sum()) * 0.0625
print(f"calm water (behind the groyne): peak {cmax:.2f}, {carea:.1f} m^2 above 0.15")
if cmax < 0.4 or carea < 1.0:
    print("  FAIL: no cloud round the walker in calm water")
    ok = False
down = (xs >= 44.0) & (xs <= 52.0) & water
dmax = float(field[down].max())
plume_x = float(xs[(field > 0.08) & water & (xs > 40.0) & (xs < 70.0)].max()) if ((field > 0.08) & water & (xs > 40.0) & (xs < 70.0)).any() else 40.0
print(f"current (crossing at x = 40 m): peak {dmax:.2f} at x 44-52 m; the plume (> 0.08) reaches x = {plume_x:.1f} m")
if dmax < 0.08:
    print("  FAIL: no plume carried downstream")
    ok = False
share = float((field[water] > 0.15).sum()) / max(int(water.sum()), 1)
banks = float(np.abs(field[~water]).max()) if (~water).any() else 0.0
print(f"local: {share * 100:.1f} % of the water above 0.15; largest value on banks / rocks {banks:.3f}")
if share > 0.10 or banks > 0.0:
    print("  FAIL: the mud spreads too far or sits on dry ground")
    ok = False
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
