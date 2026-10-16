"""Reflection chain check (ADR-0037 amendment 24) on a river capture run three times by run_river3_surface.bat:
  _chainoff  the river v3 surface without the chain (the approved river)
  _chain     the MGSVCS_R3_CHAIN variant, sky map built from the draw's own scene copy (EMU_R3_PANO)
  _chaindbg  its debug view (r16.x): red = screen space, green = voxel world, blue = real sky, grey = Fox's picture / blocked
PASS when the debug view shows the real sky answering on >= 5 % and the screen space on >= 1 % of the water, the chain changes the
water, and nothing outside the water changes.
Usage: python tests/emu/chain_check.py <dir> <capture> <w> <h> [png dir]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

d, cap, w, h = Path(sys.argv[1]), sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
out = Path(sys.argv[5]) if len(sys.argv) > 5 else None


def load(tag):
    return np.fromfile(d / f"emu_{cap}_ours_{tag}.bgra", dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]].astype(int)


off, on, dbg = load("chainoff"), load("chain"), load("chaindbg")
water = np.abs(dbg - off).max(-1) > 0          # the debug view repaints every water pixel the chain shades
r, g, b = dbg[:, :, 0], dbg[:, :, 1], dbg[:, :, 2]
n = max(int(water.sum()), 1)
ssr = ((r > b + 20) & (r > g + 20) & water).sum() / n
sky = ((b > r + 20) & (b > g + 20) & water).sum() / n
vox = ((g > r + 20) & (g > b + 20) & water).sum() / n
changed = np.abs(on - off).max(-1) > 2
outside = (np.abs(on - off).max(-1) > 0) & ~water
print(f"chain: water pixels {n}; links: screen space {ssr * 100:.1f} %, voxel {vox * 100:.1f} %, real sky {sky * 100:.1f} %; "
      f"water changed {changed.sum() / n * 100:.1f} %; pixels changed outside the water {int(outside.sum())}")
if out is not None:
    out.mkdir(parents=True, exist_ok=True)
    for tag, a in (("chainoff", off), ("chain", on), ("chaindbg", dbg)):
        Image.fromarray(a.astype(np.uint8)).save(out / f"emu_{cap}_{tag}.png")
ok = sky >= 0.05 and ssr >= 0.01 and changed.sum() > 0 and outside.sum() == 0
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
