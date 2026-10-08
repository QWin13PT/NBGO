"""Compare two emulator renders (.bgra) and say whether they are the same frame (max channel difference <= 1).
usage: python tests/emu/port_check.py <a.bgra> <b.bgra>
Used by run_river3_surface.bat: Fox's own river pixel shader against our port of it (river3_surface_ps.hlsl with v3 off)."""
import sys

import numpy as np

a = np.fromfile(sys.argv[1], np.uint8).astype(int)
b = np.fromfile(sys.argv[2], np.uint8).astype(int)
if a.size != b.size or a.size == 0:
    print("size mismatch or empty:", a.size, b.size)
    sys.exit(2)
d = np.abs(a - b)
px = d.reshape(-1, 4)[:, :3].max(1)
print("port check: max channel difference %d, mean %.5f, pixels differing by more than 1: %d of %d" % (d.max(), d.mean(), int((px > 1).sum()), px.size))
ok = d.max() <= 1
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
