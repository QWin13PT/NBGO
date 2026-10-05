"""Convert water_preview .bgra dumps (1280x720) to PNG. Usage: python tests/water_preview.py <dir> <out dir>"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

src = Path(sys.argv[1])
dst = Path(sys.argv[2])
dst.mkdir(parents=True, exist_ok=True)
for f in sorted(src.glob("preview_*.bgra")):
    a = np.fromfile(f, dtype=np.uint8).reshape(720, 1280, 4)
    Image.fromarray(a[:, :, [2, 1, 0]]).save(dst / (f.stem + ".png"))
    print("wrote", dst / (f.stem + ".png"))
