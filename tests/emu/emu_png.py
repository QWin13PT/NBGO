"""Compare the water emulator output with RenderDoc's reference and write PNGs.

Usage: python tests/emu/emu_png.py <dir with emu_*.bgra> <capture> <w> <h> [out dir]
Prints max / mean absolute difference (0-255) between ours and Fox (RenderDoc) over the whole frame.
"""

import sys
from pathlib import Path

import numpy as np
from PIL import Image

d = Path(sys.argv[1])
cap, w, h = sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
out = Path(sys.argv[5]) if len(sys.argv) > 5 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)
imgs = {}
import os
tag = os.environ.get("EMU_TAG", "")
for k in ("before", "ours" + tag, "fox"):
    p = d / f"emu_{cap}_{k}.bgra"
    if p.is_file():
        a = np.fromfile(p, dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]]
        imgs[k] = a
        Image.fromarray(a).save(out / f"emu_{cap}_{k}.png")
if "ours" + tag in imgs and "fox" in imgs:
    imgs["ours"] = imgs["ours" + tag]
    diff = np.abs(imgs["ours"].astype(int) - imgs["fox"].astype(int))
    changed = (np.abs(imgs["fox"].astype(int) - imgs.get("before", imgs["fox"]).astype(int)).max(-1) > 0)
    print(f"ours vs Fox: max diff {diff.max()}, mean diff {diff.mean():.4f}, "
          f"pixels differing > 2: {(diff.max(-1) > 2).sum()} of {changed.sum()} pixels the draws touched")
    Image.fromarray(np.clip(diff * 16, 0, 255).astype(np.uint8)).save(out / f"emu_{cap}_diff{tag}.png")
print("wrote", out)
