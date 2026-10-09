"""Fox's light vs ours (light_emu): python tests/emu/light_png.py <tag> [gain]"""
import os, sys
import numpy as np
from PIL import Image
tag = sys.argv[1] if len(sys.argv) > 1 else "a"
gain = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
tmp = os.path.join(os.environ["TEMP"], "mgsvcs_light_emu")
def load(n):
    with open(os.path.join(tmp, "sun_light_lantern_table_night_light_%s.f32" % n), "rb") as f:
        w, h = np.frombuffer(f.read(8), dtype=np.int32)
        return np.frombuffer(f.read(), dtype=np.float32).reshape(h, w, 4)
fx, ou = load("fox_diff")[..., :3], load("ours_diff")[..., :3]
enc = lambda x: (np.clip(np.sqrt(np.clip(x * gain, 0, 1)), 0, 1) * 255).astype(np.uint8)
print("fox mean %.5f ours mean %.5f (ours/fox %.3f)" % (fx.mean(), ou.mean(), ou.mean() / max(fx.mean(), 1e-9)))
Image.fromarray(np.concatenate([enc(fx), enc(ou)], axis=1)).save(os.path.join("captures", "results", "light_%s_strip.png" % tag))
