"""Turn the end-user menu previews (tests/emu/ui_emu.cpp) into PNGs, cropped to the menu, plus one sheet of all pages.

Usage: python tests/emu/ui_png.py <dir with ui_*.ppm> [out dir]
"""

import sys
from pathlib import Path

from PIL import Image

src = Path(sys.argv[1])
out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)
crops = []
for ppm in sorted(src.glob("ui_*.ppm")):
    img = Image.open(ppm).convert("RGB")
    crop = img.crop((0, 0, 820, 1080))
    crop.save(out / (ppm.stem + ".png"))
    crops.append(crop)
    print("wrote", out / (ppm.stem + ".png"))
if crops:
    sheet = Image.new("RGB", (820 * len(crops), 1080))
    for i, c in enumerate(crops):
        sheet.paste(c, (820 * i, 0))
    sheet.thumbnail((820 * len(crops) // 2, 540))
    sheet.save(out / "ui_pages_sheet.png")
    print("wrote", out / "ui_pages_sheet.png")
