"""Wall relief W4 images (ADR-0062): tests/emu/blinn_ps_emu.exe writes Fox's albedo target and the patched one per draw
as <folder>/w4_<tag>_a_fox.ppm and _b_pom.ppm (game data: a temp folder only). This puts each pair side by side (Fox
left, relief right, small draws enlarged) as <folder>/w4_<tag>.png and deletes the PPMs.

Usage: python -I tests/emu/wall_pom_images.py <folder>
"""
import glob
import os
import sys

from PIL import Image


def main(folder: str) -> int:
    made = 0
    for a in sorted(glob.glob(os.path.join(folder, "*_a_fox.ppm"))):   # w4_* (wall relief), rt_* (rock tessellation)
        b = a.replace("_a_fox.ppm", "_b_pom.ppm")
        if not os.path.exists(b):
            continue
        ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
        w, h = ia.size
        k = max(1, min(4, 600 // max(w, h, 1)))
        ia, ib = ia.resize((w * k, h * k), Image.NEAREST), ib.resize((w * k, h * k), Image.NEAREST)
        out = Image.new("RGB", (w * k * 2 + 8, h * k), (40, 40, 40))
        out.paste(ia, (0, 0))
        out.paste(ib, (w * k + 8, 0))
        png = a.replace("_a_fox.ppm", ".png")
        out.save(png)
        os.remove(a)
        os.remove(b)
        print("image", png)
        made += 1
    print("%d images" % made)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
