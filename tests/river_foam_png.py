"""PNGs and checks for tests/river_foam_test.cpp (travelling foam, ADR-0037 amendment 33).

Reads the foam_<tag>_<sec>s_<w>x<h>.rgba images, writes captures/results/foam_<tag>_<sec>s.png and checks, on the 45 s images:
  - it travels: foam is still on the water at least 12 m downstream of the first boulder (the old foam stops ~3 m behind it),
  - it stays thin: it covers at most 12 % of the water in the overview (the human: "rivers do not have that much all around"),
  - it is no blob: in the close views its outline is long for its area (lace, streaks and flecks): edge pixels / foam pixels
    >= 0.12 (a solid disc of the same area would give ~0.03), and it has holes (water pixels enclosed in foam).
Usage: python -I tests/river_foam_png.py <dir> [png dir]
"""
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

d = Path(sys.argv[1])
out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)
imgs = {}
for p in sorted(d.glob("foam_*.rgba")):
    m = re.match(r"foam_(.+)_(\d+)s_(\d+)x(\d+)\.rgba", p.name)
    if not m:
        continue
    tag, sec, w, h = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
    a = np.fromfile(p, dtype=np.uint8).reshape(h, w, 4)[:, :, :3]
    imgs[(tag, sec)] = a
    Image.fromarray(a).save(out / f"foam_{tag}_{sec}s.png")
print(f"wrote {len(imgs)} PNGs to {out}")


def masks(a):
    f = a.astype(float) / 255.0
    lum = f @ np.array([0.2126, 0.7152, 0.0722])
    # water is dark (<= ~0.2), banks brown, rocks grey: foam = bright and not brown / grey ground
    water = (f[..., 2] >= f[..., 0] - 0.02) | (lum > 0.32)
    foam = lum > 0.36
    return water, foam


ok = True
last = max(s for (_, s) in imgs) if imgs else 0
ov = imgs.get(("overview", last))
if ov is not None:
    water, foam = masks(ov)
    cover = foam.sum() / max(int(water.sum()), 1)
    # columns: x = 26 + col * 0.02 m; the first boulder is at x = 30 m
    cols = np.where(foam.any(axis=0))[0]
    reach = (26.0 + cols.max() * 0.02 - 30.0) if cols.size else 0.0
    print(f"overview ({last} s): foam covers {cover * 100:.1f} % of the water; it reaches {reach:.1f} m downstream of the first boulder")
    if reach < 12.0:
        print("  FAIL: the foam does not travel")
        ok = False
    if cover > 0.12:
        print("  FAIL: too much foam on the water")
        ok = False
for tag in ("zoom_rock1", "zoom_down"):
    z = imgs.get((tag, last))
    if z is None:
        continue
    water, foam = masks(z)
    n = int(foam.sum())
    if n == 0:
        print(f"{tag}: no foam in view")
        ok = False
        continue
    e = foam ^ np.roll(foam, 1, 0) | foam ^ np.roll(foam, 1, 1)
    edge = int((e & foam).sum())
    # holes: water pixels whose four neighbours at 3 px are all foam
    k = 3
    enclosed = (~foam) & np.roll(foam, k, 0) & np.roll(foam, -k, 0) & np.roll(foam, k, 1) & np.roll(foam, -k, 1)
    print(f"{tag} ({last} s): foam {n} px, outline / area {edge / n:.3f}, enclosed water px {int(enclosed.sum())}")
    if edge / n < 0.12:
        print("  FAIL: the foam is a blob (short outline for its area)")
        ok = False
    if enclosed.sum() == 0:
        print("  FAIL: the foam has no holes")
        ok = False
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
