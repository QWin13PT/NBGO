"""Light-shaft pass preview: Fox's sun diffuse light with the shaft term added (same units), plus the shaft term alone.

Usage: python tests/emu/shafts_png.py <capture> [tag] [gain]
Reads %TEMP%/mgsvcs_sun_emu/sun_<capture>_{fox_diff,shafts}.f32 (run tests/emu/run_sun_emu.bat with EMU_SHAFTS=1 first).
Writes captures/results/shafts_<capture>[_tag]_{sum,only}.png
"""
import os
import sys

import numpy as np
from PIL import Image

cap = sys.argv[1] if len(sys.argv) > 1 else "water_River_africa_sun"
tag = ("_" + sys.argv[2]) if len(sys.argv) > 2 else ""
gain = float(sys.argv[3]) if len(sys.argv) > 3 else 1.0
tmp = os.path.join(os.environ.get("TEMP", "."), "mgsvcs_sun_emu")


def load(name):
    with open(os.path.join(tmp, "sun_%s_%s.f32" % (cap, name)), "rb") as f:
        w, h = np.frombuffer(f.read(8), dtype=np.int32)
        return np.frombuffer(f.read(), dtype=np.float32).reshape(h, w, 4)


fox = load("fox_diff")[..., :3]
sh = load("shafts")
H, W = fox.shape[:2]
up = np.repeat(np.repeat(sh[..., :3], 2, axis=0), 2, axis=1)[:H, :W]
enc = lambda x: (np.clip(np.sqrt(np.clip(x * gain, 0, 1)), 0, 1) * 255).astype(np.uint8)
print("shafts: mean %.5f max %.4f; fox diffuse mean %.5f" % (up.mean(), up.max(), fox.mean()))
out = os.path.join("captures", "results")
Image.fromarray(enc(fox + up)).save(os.path.join(out, "shafts_%s%s_sum.png" % (cap, tag)))
Image.fromarray(enc(up * 4.0)).save(os.path.join(out, "shafts_%s%s_only.png" % (cap, tag)))
