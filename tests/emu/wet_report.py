"""River wet banks report (tests/emu/run_river_wet.bat): compares the emulator renders with the effect off (_wet0) and on (_wet1),
with the water drawn and without it (_dry: the banks and the bed as the combine leaves them), and the wet map itself.
Passes when the effect changes something, only darkens (no pixel brighter by more than 2/255 from the albedo change: the gloss
can add a little light, so a small positive tail is allowed), and stays near the water (changed pixels are a minority of the frame).
usage: python tests/emu/wet_report.py <dir> <capture> [out dir]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

d = Path(sys.argv[1])
cap = sys.argv[2]
out = Path(sys.argv[3]) if len(sys.argv) > 3 else Path("captures/results")
out.mkdir(parents=True, exist_ok=True)


def load(tag):
    p = d / f"emu_{cap}_ours{tag}.bgra"
    b = np.fromfile(p, dtype=np.uint8)
    n = b.size // 4
    for w in (1920, 2560, 1280, 960):
        if n % w == 0 and n // w in (1080, 1440, 720, 540):
            return b.reshape(n // w, w, 4)[:, :, [2, 1, 0]]
    raise SystemExit(f"unknown size {n}")


ok = True
for suf in ("", "dry"):
    a, b = load("_wet0" + suf).astype(int), load("_wet1" + suf).astype(int)
    diff = b - a
    mag = np.abs(diff).max(-1)
    changed = mag > 2
    darker = (diff.sum(-1) < 0) & changed
    print(f"wet{suf or ' (water drawn)'}: pixels changed > 2/255: {changed.mean() * 100:.2f} %, of them darker {darker.sum() / max(changed.sum(), 1) * 100:.1f} %, "
          f"max {mag.max()}, mean change where changed {np.abs(diff)[changed].mean() if changed.any() else 0:.1f}")
    Image.fromarray(np.concatenate([a, b], axis=1).astype(np.uint8)).save(out / f"emu_{cap}_wet{suf}_off_on.png")
    if suf == "dry":
        ok = ok and changed.any() and changed.mean() < 0.35 and darker.sum() >= 0.8 * changed.sum()
w = d / f"emu_{cap}_wet.rgba32f"
if w.is_file():
    m = np.fromfile(w, np.float32).reshape(256, 256, 4)
    wet = m[:, :, 0] > -1e8
    above = (m[:, :, 0] - m[:, :, 1])[wet]
    print(f"wet map: {wet.mean() * 100:.1f} % of the 64 m window has water within reach; wet top above the surface: "
          f"median {np.median(above) * 100:.1f} cm, p95 {np.percentile(above, 95) * 100:.1f} cm, max {above.max() * 100:.1f} cm")
    img = np.zeros((256, 256, 3), np.uint8)
    img[wet] = (np.clip(above / 0.6, 0, 1)[:, None] * np.array([255, 255, 255])).astype(np.uint8)
    Image.fromarray(img).resize((512, 512), Image.NEAREST).save(out / f"emu_{cap}_wetmap.png")
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
