"""Turn the sun emulator's raw dumps into PNGs and print statistics.

Usage: python tests/emu/sun_png.py <capture> [crop x0 y0 x1 y1] [gain] [tag]
Reads  %TEMP%/mgsvcs_sun_emu/sun_<capture>_{fox,ours}_{diff,spec}.f32
Writes captures/results/sun_<capture>[_tag]_{fox,ours,diff}.png (diffuse, x gain, sqrt-encoded) and
       a side-by-side strip. Diff = |ours - fox| x 8.
"""

import os
import sys

import numpy as np
from PIL import Image

cap = sys.argv[1] if len(sys.argv) > 1 else "water_ocean_mb_combine"
crop = [int(v) for v in sys.argv[2:6]] if len(sys.argv) >= 6 else None
gain = float(sys.argv[6]) if len(sys.argv) >= 7 else 1.0
tag = ("_" + sys.argv[7]) if len(sys.argv) >= 8 else ""
tmp = os.path.join(os.environ.get("TEMP", "."), "mgsvcs_sun_emu")
out = os.path.join("captures", "results")


def load(name):
    with open(os.path.join(tmp, "sun_%s_%s.f32" % (cap, name)), "rb") as f:
        w, h = np.frombuffer(f.read(8), dtype=np.int32)
        return np.frombuffer(f.read(), dtype=np.float32).reshape(h, w, 4)


def enc(x):
    return (np.clip(np.sqrt(np.clip(x[..., :3] * gain, 0, 1)), 0, 1) * 255).astype(np.uint8)


fox = load("fox_diff")
ours = load("ours_diff")
# geometry mask: the exported depth (D32S8, 8 bytes per pixel, depth float first). Sky (depth 0) never draws in-game
# (Fox's sun draw is depth-tested), but the replay has no depth test.
dpath = os.path.join("captures", "emu", cap, "tex_2162_m0_s0.bin")
H, W = fox.shape[:2]
geo = np.ones((H, W), bool)
if os.path.exists(dpath):
    raw = np.fromfile(dpath, dtype=np.uint32).reshape(-1, 2)[:, 0].view(np.float32)
    if raw.size == H * W:
        geo = raw.reshape(H, W) > 0.0
        print("geometry pixels: %.1f%%" % (100.0 * geo.mean()))
fox = np.where(geo[..., None], fox, 0.0)
ours = np.where(geo[..., None], ours, 0.0)
if crop:
    x0, y0, x1, y1 = crop
    fox = fox[y0:y1, x0:x1]
    ours = ours[y0:y1, x0:x1]
d = np.abs(ours[..., :3] - fox[..., :3])
if crop is None:
    rel = d / (np.abs(fox[..., :3]) + 1e-3)
    g3 = np.broadcast_to(geo[..., None], d.shape)
    print("geometry only: mean abs %.7f  max abs %.6f  max rel %.5f  channels >1%% off: %d of %d" % (
        d[g3].mean(), d[g3].max(), rel[g3].max(), int((rel[g3] > 0.01).sum()), int(g3.sum())))
print("diffuse: fox mean %.5f max %.4f | ours mean %.5f max %.4f | |diff| mean %.6f max %.5f" % (
    fox[..., :3].mean(), fox[..., :3].max(), ours[..., :3].mean(), ours[..., :3].max(), d.mean(), d.max()))
os.makedirs(out, exist_ok=True)
Image.fromarray(enc(fox)).save(os.path.join(out, "sun_%s%s_fox.png" % (cap, tag)))
Image.fromarray(enc(ours)).save(os.path.join(out, "sun_%s%s_ours.png" % (cap, tag)))
Image.fromarray((np.clip(d * 8.0, 0, 1) * 255).astype(np.uint8)).save(os.path.join(out, "sun_%s%s_diff.png" % (cap, tag)))
strip = np.concatenate([enc(fox), enc(ours)], axis=1)
Image.fromarray(strip).save(os.path.join(out, "sun_%s%s_strip.png" % (cap, tag)))
print("wrote", out)
