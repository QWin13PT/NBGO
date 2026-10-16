"""Hitmarker preview helper (tests/hitmarker_preview.cpp).

  python tests/hitmarker_preview.py prep <work dir> <screenshot.jpg> [...]
      writes <work dir>/bg_<name>.rgba (u32 w, u32 h, RGBA8) per screenshot
  python tests/hitmarker_preview.py build <work dir> <out dir>
      per screenshot: a contact sheet (rows = scenario, columns = time) and a 60 fps GIF of all scenarios,
      crops upscaled 2x (nearest) so stroke edges stay visible
"""
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

SCENARIOS = ["hit", "headshot", "kill", "nonlethal", "burst"]
SHEET_FRAMES = [0, 1, 2, 4, 6, 9, 12, 15, 18, 24, 30, 36]  # 60 fps frame indices shown in the sheet
UPSCALE = 2


def read_rgba(path):
    b = Path(path).read_bytes()
    w, h = struct.unpack_from("<II", b, 0)
    return np.frombuffer(b, dtype=np.uint8, offset=8).reshape(h, w, 4)


def prep(work, shots):
    work.mkdir(parents=True, exist_ok=True)
    for old in work.glob("*.rgba"):
        old.unlink()
    for s in shots:
        im = Image.open(s).convert("RGBA")
        a = np.asarray(im, dtype=np.uint8)
        name = re.sub(r"[^A-Za-z0-9]+", "_", Path(s).stem)
        out = work / f"bg_{name}.rgba"
        with open(out, "wb") as f:
            f.write(struct.pack("<II", a.shape[1], a.shape[0]))
            f.write(a.tobytes())
        print("prepared", out, f"{a.shape[1]}x{a.shape[0]}")


def build(work, out):
    out.mkdir(parents=True, exist_ok=True)
    frames = defaultdict(lambda: defaultdict(dict))  # bg -> scenario -> index -> image
    for f in work.glob("hm_*.rgba"):
        m = re.match(r"hm_(.+)_([a-z]+)_(\d{3})$", f.stem)
        if not m or m.group(2) not in SCENARIOS:
            continue
        a = read_rgba(f)
        im = Image.fromarray(a[:, :, :3].copy())
        im = im.resize((im.width * UPSCALE, im.height * UPSCALE), Image.NEAREST)
        frames[m.group(1)][m.group(2)][int(m.group(3))] = im

    for bg, scen in frames.items():
        cell = next(iter(next(iter(scen.values())).values())).size[0]
        label_w = 110
        sheet = Image.new("RGB", (label_w + cell * len(SHEET_FRAMES), 22 + cell * len(SCENARIOS)), (24, 24, 24))
        d = ImageDraw.Draw(sheet)
        for j, fi in enumerate(SHEET_FRAMES):
            d.text((label_w + j * cell + 4, 4), f"{fi * 1000 // 60} ms", fill=(220, 220, 220))
        for i, sname in enumerate(SCENARIOS):
            d.text((6, 22 + i * cell + cell // 2), sname, fill=(220, 220, 220))
            for j, fi in enumerate(SHEET_FRAMES):
                im = scen.get(sname, {}).get(fi)
                if im is not None:
                    sheet.paste(im, (label_w + j * cell, 22 + i * cell))
        p = out / f"hitmarker_sheet_{bg}.png"
        sheet.save(p)
        print("wrote", p)

        # GIF: every scenario in turn, with a pause of plain background between them.
        # GIF delays are 10 ms steps: 20/20/10 averages 60 fps.
        seq, dur = [], []
        for sname in SCENARIOS:
            fr = scen.get(sname, {})
            for k in sorted(fr):
                seq.append(fr[k])
                dur.append((20, 20, 10)[k % 3])
            if fr:
                seq.append(fr[max(fr)])
                dur.append(500)
        p = out / f"hitmarker_anim_{bg}.gif"
        seq[0].save(p, save_all=True, append_images=seq[1:], duration=dur, loop=0, optimize=False)
        print("wrote", p)


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == "prep":
        prep(Path(sys.argv[2]), sys.argv[3:])
    elif len(sys.argv) == 4 and sys.argv[1] == "build":
        build(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        print(__doc__)
        sys.exit(1)


if __name__ == "__main__":
    main()
