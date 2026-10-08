"""Render the frames written by tests/run_wave_test.bat (wave_120 / wave_299 / wave_599.f32, 512 x 512 float32 heights) as one PNG:
red = water pushed up, blue = pulled down, +-2 cm full scale, cropped around the wader.
usage: python tests/river_wave_png.py <wave test dir> <out.png> [wader world x z at the end of the walk]"""
import math
import os
import sys

import numpy as np
from PIL import Image

d = sys.argv[1]
out = sys.argv[2]
wx = float(sys.argv[3]) if len(sys.argv) > 4 else 2687.0
wz = float(sys.argv[4]) if len(sys.argv) > 4 else -1853.5
cx = int(math.floor(wx / 0.25)) & 511
cz = int(math.floor(wz / 0.25)) & 511
tiles = []
for f in (120, 299, 599):
    h = np.fromfile(os.path.join(d, "wave_%d.f32" % f), np.float32).reshape(512, 512)
    ys = [(cz + k) & 511 for k in range(-40, 41)]
    xs = [(cx + k) & 511 for k in range(-40, 41)]
    crop = h[np.ix_(ys, xs)]
    v = np.clip(crop / 0.02, -1, 1)
    img = np.zeros(crop.shape + (3,), np.uint8)
    img[..., 0] = (np.clip(v, 0, 1) * 255).astype(np.uint8)
    img[..., 2] = (np.clip(-v, 0, 1) * 255).astype(np.uint8)
    tiles.append(Image.fromarray(img).resize((81 * 5, 81 * 5), Image.NEAREST))
sheet = Image.new("RGB", (sum(t.width + 6 for t in tiles), tiles[0].height), (255, 255, 255))
x = 0
for t in tiles:
    sheet.paste(t, (x, 0))
    x += t.width + 6
sheet.save(out)
print("wrote", out)
