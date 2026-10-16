"""Side-by-side zoom of strand-lab results (tests/hair_strands.py outputs): game | variant A | variant B ...

Usage: python tests/hair_lab_sheet.py <light> <tag>[=label] [<tag>[=label] ...] [--crop x0,y0,x1,y1] [--out name]
Each tag is the suffix given to hair_strands.py --tag; the game panel comes from the first sheet. Writes
captures/results/hair_lab/<out>.png (local: made from game data).
"""

import argparse
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
D = ROOT / "captures" / "results" / "hair_lab"


def panels(light, tag):
    sheet = Image.open(D / f"strands_{light}{tag}.png")
    w = (sheet.width - 12) // 3
    return sheet.crop((0, 22, w, sheet.height)), sheet.crop((w + 6, 22, 2 * w + 6, sheet.height))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("light")
    ap.add_argument("tags", nargs="+")
    ap.add_argument("--crop", default="60,0,460,430")
    ap.add_argument("--scale", type=int, default=2)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    x0, y0, x1, y1 = (int(v) for v in a.crop.split(","))
    items = []
    for i, t in enumerate(a.tags):
        tag, _, label = t.partition("=")
        game, ours = panels(a.light, tag)
        if i == 0:
            items.append((game, "game"))
        items.append((ours, label or tag.strip("_")))
    tiles = []
    for img, label in items:
        im = img.crop((x0, y0, x1, y1)).resize(((x1 - x0) * a.scale, (y1 - y0) * a.scale), Image.LANCZOS)
        c = Image.new("RGB", (im.width, im.height + 22), (255, 255, 255))
        c.paste(im, (0, 22))
        ImageDraw.Draw(c).text((5, 5), f"{label}, sun {a.light}", fill=(0, 0, 0))
        tiles.append(c)
    out = Image.new("RGB", (sum(t.width for t in tiles) + 8 * (len(tiles) - 1), tiles[0].height), (150, 150, 150))
    x = 0
    for t in tiles:
        out.paste(t, (x, 0))
        x += t.width + 8
    path = D / f"{a.out or 'compare_' + a.light}.png"
    out.save(path)
    print(path)


if __name__ == "__main__":
    main()
