"""Render the frames written by tests/run_ripple_test.bat (ripple_walk_* / ripple_current_*.f32, 512 x 512 float32 heights, 4 cm
cells) as one PNG: top row the walk (still water), bottom row a leg standing in a 1 m/s current (+x to the right).
Shading: the ripples lit from the upper left (what the eye sees of them), with red / blue for water up / down (+-3 mm full scale).
usage: python tests/river_ripple_png.py <ripple test dir> <out.png>"""
import glob
import math
import os
import sys

import numpy as np
from PIL import Image

d = sys.argv[1]
out = sys.argv[2]
CELL = 0.04
EYE = (1003.0, -497.0)
X0, Z0 = EYE[0] - 2.5, EYE[1] + 1.5


def tile(path, cx, cz, half):
    h = np.fromfile(path, np.float32).reshape(512, 512)
    ix = int(math.floor(cx / CELL))
    iz = int(math.floor(cz / CELL))
    ys = [(iz + k) & 511 for k in range(-half, half + 1)]
    xs = [(ix + k) & 511 for k in range(-half, half + 1)]
    c = h[np.ix_(ys, xs)][::-1]   # +z up in the picture
    gx = np.gradient(c, axis=1) / CELL
    gz = -np.gradient(c, axis=0) / CELL
    shade = np.clip(0.5 + (-gx + gz) * 2.5, 0, 1)
    v = np.clip(c / 0.003, -1, 1)
    img = np.zeros(c.shape + (3,), np.float32)
    img[..., 0] = shade * 0.7 + np.clip(v, 0, 1) * 0.3
    img[..., 1] = shade * 0.7
    img[..., 2] = shade * 0.7 + np.clip(-v, 0, 1) * 0.3
    return Image.fromarray((img * 255).astype(np.uint8)).resize((c.shape[1] * 3, c.shape[0] * 3), Image.NEAREST)


rows = []
for scen, cx in (("walk", X0 + 3.0), ("current", X0 + 1.0)):
    files = sorted(glob.glob(os.path.join(d, "ripple_%s_*.f32" % scen)), key=lambda p: int(p.rsplit("_", 1)[1].split(".")[0]))
    rows.append([tile(p, cx, Z0 + 0.15, 60) for p in files])
w = max(sum(t.width + 6 for t in r) for r in rows)
sheet = Image.new("RGB", (w, sum(r[0].height + 6 for r in rows)), (255, 255, 255))
y = 0
for r in rows:
    x = 0
    for t in r:
        sheet.paste(t, (x, y))
        x += t.width + 6
    y += r[0].height + 6
os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
sheet.save(out)
print("wrote", out)
