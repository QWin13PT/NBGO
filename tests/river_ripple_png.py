"""Render the frames written by tests/run_ripple_test.bat (ripple_<case>_c<grid>.f32, 512 x 512 float32 heights) as one PNG per grid:
rows = the walk (still water), a leg standing in a 1 m/s current (+x to the right), the ring of a drop beside a rock (the rock to the
right, dark), rain. NEAR = 2 cm cells (window 4 m ahead of the camera), FAR = 8 cm (round the camera); the same 2.4 m of water in
every tile, so the two grids compare at the same scale.
Shading: the ripples lit from the upper left (what the eye sees of them), with red / blue for water up / down (+-3 mm full scale).
usage: python tests/river_ripple_png.py <ripple test dir> <out.png>   (writes <out>_near.png and <out>_far.png)"""
import glob
import math
import os
import sys

import numpy as np
from PIL import Image

d = sys.argv[1]
out = sys.argv[2]
EYE = (1003.0, -497.0)
SPAN = 2.4   # m of water per tile


def tile(path, cell, cx, cz):
    h = np.fromfile(path, np.float32).reshape(512, 512)
    half = int(round(SPAN / 2 / cell))
    ix = int(math.floor(cx / cell))
    iz = int(math.floor(cz / cell))
    ys = [(iz + k) & 511 for k in range(-half, half + 1)]
    xs = [(ix + k) & 511 for k in range(-half, half + 1)]
    c = h[np.ix_(ys, xs)][::-1]   # +z up in the picture
    gx = np.gradient(c, axis=1) / cell
    gz = -np.gradient(c, axis=0) / cell
    shade = np.clip(0.5 + (-gx + gz) * 2.5, 0, 1)
    v = np.clip(c / 0.003, -1, 1)
    img = np.zeros(c.shape + (3,), np.float32)
    img[..., 0] = shade * 0.7 + np.clip(v, 0, 1) * 0.3
    img[..., 1] = shade * 0.7
    img[..., 2] = shade * 0.7 + np.clip(-v, 0, 1) * 0.3
    px = 360
    return Image.fromarray((img * 255).astype(np.uint8)).resize((px, px), Image.NEAREST)


base, ext = os.path.splitext(out)
for casc, cell, name in ((0, 0.02, "near"), (1, 0.08, "far")):
    cxc, czc = EYE[0], EYE[1] + (4.0 if casc == 0 else 0.0)
    x0, z0 = cxc - 2.5, czc + 1.0
    rows = []
    for scen, cx, cz in (("walk", x0 + 3.0, z0 + 0.15), ("current", cxc - 2.5 + 1.0, czc + 1.0 + 0.15),
                         ("wall", cxc + 12 * cell, czc), ("impact", cxc + 0.313, czc - 0.471), ("rain", cxc, czc)):
        files = glob.glob(os.path.join(d, "ripple_%s*_c%d.f32" % (scen, casc)))
        files = sorted(files, key=lambda p: int(os.path.basename(p).split("_")[2]) if os.path.basename(p).count("_") >= 3 else 0)
        if files:
            rows.append([tile(p, cell, cx, cz) for p in files])
    if not rows:
        continue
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
    p = "%s_%s%s" % (base, name, ext or ".png")
    sheet.save(p)
    print("wrote", p)
