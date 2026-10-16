"""Soft hair edges preview from tests/emu/hair_emu.cpp's output (synthetic strands, no game data).

Usage: python tests/emu/hair_png.py <emu out dir> [png dir]
Panels: strand alpha | game (hard cut at 0.25) | ours, one frame | ours, 64 frames averaged (what DLAA converges to).
"""

import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

W, H, RAMP_H, SCALE = 256, 136, 8, 3
d = Path(sys.argv[1])
out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)
names = [("hair_alpha.r8", "strand alpha"), ("hair_fox.r8", "game: hard cut"),
         ("hair_ours1.r8", "soft: one frame"), ("hair_ours64.r8", "soft: 64 frames (DLAA)")]
panels = []
for fn, label in names:
    a = np.fromfile(d / fn, dtype=np.uint8).reshape(H, W)[RAMP_H:, 32:160]   # a strand crop
    img = Image.fromarray(255 - a).resize((a.shape[1] * SCALE, a.shape[0] * SCALE), Image.NEAREST).convert("RGB")
    canvas = Image.new("RGB", (img.width, img.height + 18), (255, 255, 255))
    canvas.paste(img, (0, 18))
    ImageDraw.Draw(canvas).text((4, 3), label, fill=(0, 0, 0))
    panels.append(canvas)
gap = 8
sheet = Image.new("RGB", (sum(p.width for p in panels) + gap * (len(panels) - 1), panels[0].height), (200, 200, 200))
x = 0
for p in panels:
    sheet.paste(p, (x, 0))
    x += p.width + gap
path = out / "hair_soft_edges.png"
sheet.save(path)
print(path)
