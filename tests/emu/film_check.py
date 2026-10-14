"""Compare the plugin's C++ film LUT / tables (tests/emu/film_emu.cpp output) with tools/film_model.py (ADR-0047)."""
import math
import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import film_model as fm  # noqa: E402

d = sys.argv[1]
n = 65
c = np.fromfile(os.path.join(d, "film_lut65.bin"), np.uint16).reshape(n, n, n, 4)[..., :3] / 65535.0   # [b][g][r]
py = fm.srgb_encode(fm.build_lut(n=n)).transpose(2, 1, 0, 3)                                               # [r][g][b] -> [b][g][r]
e = np.abs(c - py) * 255
print("LUT C++ vs Python: mean %.4f  max %.3f (8-bit levels)" % (e.mean(), e.max()))
t = np.fromfile(os.path.join(d, "film_tables.bin"), np.float32)
inv, timing = t[:1024], t[1024:]
m = np.linspace(0, 1, 1024)
lo = m <= 0.5
ref = np.log2(np.maximum(fm.tpp_tonemap_inverse(np.maximum(m, 1e-6)), 1e-8))
print("inverse table vs Fox curve inverse below 0.5: max %.5f stops" % np.abs(inv[lo][1:] - ref[lo][1:]).max())
ok = e.max() < 1.0 and np.abs(inv[lo][1:] - ref[lo][1:]).max() < 0.01
print("timing at grey: %+.3f stops, at -4 stops: %+.3f" % (np.interp(0, np.linspace(-9, 7, 1024), timing), np.interp(-4, np.linspace(-9, 7, 1024), timing)))
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
