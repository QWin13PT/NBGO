"""Fox vs ours *specular* output of the sun emulator, per material (BRDF upgrade, analysis/materials.md).

Usage: python tests/emu/sun_spec_png.py <capture> [crop x0 y0 x1 y1] [gain] [tag] [spec_id]
Reads %TEMP%/mgsvcs_sun_emu/sun_<capture>_{fox,ours}_spec.f32 and captures/emu/<capture>/tex_<spec_id>_m0_s0.bin (t1, default 2274).
Prints, for every material index with visible specular, Fox / ours mean specular luminance and the ratio; writes
captures/results/sunspec_<capture>[_tag]_strip.png (Fox | ours, sqrt-encoded) and _diff.png.
"""
import os
import sys

import numpy as np
from PIL import Image

cap = sys.argv[1]
crop = [int(v) for v in sys.argv[2:6]] if len(sys.argv) >= 6 else None
gain = float(sys.argv[6]) if len(sys.argv) >= 7 else 4.0
tag = ("_" + sys.argv[7]) if len(sys.argv) >= 8 else ""
sid = sys.argv[8] if len(sys.argv) >= 9 else "2274"
tmp = os.environ.get("EMU_DIR") or os.path.join(os.environ.get("TEMP", "."), "mgsvcs_sun_emu")   # EMU_DIR: e.g. %TEMP%\mgsvcs_light_emu


def load(name):
    with open(os.path.join(tmp, "sun_%s_%s.f32" % (cap, name)), "rb") as f:
        w, h = np.frombuffer(f.read(8), dtype=np.int32)
        return np.frombuffer(f.read(), dtype=np.float32).reshape(h, w, 4)[..., :3]


fox, ours = load("fox_spec"), load("ours_spec")
H, W = fox.shape[:2]
t1 = np.fromfile(os.path.join("captures", "emu", cap, "tex_%s_m0_s0.bin" % sid), np.uint8).reshape(H, W, 4)
idx = t1[..., 0]
lum = lambda x: x @ np.array([0.2126, 0.7152, 0.0722], np.float32)
lf, lo = lum(fox), lum(ours)
print("idx   pixels   fox mean    ours mean   ratio   | peak fox / ours")
for k in np.unique(idx):
    m = idx == k
    if m.sum() < 500 or lf[m].mean() < 1e-4:
        continue
    print("%3d %8d  %9.5f  %9.5f  %6.2f  | %8.3f %8.3f" % (k, m.sum(), lf[m].mean(), lo[m].mean(), lo[m].mean() / lf[m].mean(), lf[m].max(), lo[m].max()))
enc = lambda x: (np.clip(np.sqrt(np.clip(x * gain, 0, 1)), 0, 1) * 255).astype(np.uint8)
if crop:
    x0, y0, x1, y1 = crop
    fox, ours = fox[y0:y1, x0:x1], ours[y0:y1, x0:x1]
os.makedirs(os.path.join("captures", "results"), exist_ok=True)
Image.fromarray(np.concatenate([enc(fox), enc(ours)], 1)).save(os.path.join("captures", "results", "sunspec_%s%s_strip.png" % (cap, tag)))
Image.fromarray(enc(np.abs(ours - fox) * 2)).save(os.path.join("captures", "results", "sunspec_%s%s_diff.png" % (cap, tag)))
