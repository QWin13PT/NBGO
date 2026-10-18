"""Ridgeback side project: the dog's HUD icon (the "pet the dog" prompt), drawn like the game's own icon from the
Ground Zeroes dog model's side silhouette, plus our own heart where the game's sits. All our pixels (the game's heart is
only used by --game-heart previews).

The game's icon (read from the game files 2026-10-18 with tools/ftex_tool.py): /Assets/tpp/ui/texture/ActionIcon/
hud_acticon_icon_13_alp.ftex, 256 x 256 BC3, 2 x 2 cells; the top-right cell = D-Dog's wolf + a heart. In 128-px cell
units: wolf x 11-118 / y 29-115 (head left, feet on row 115), heart x 74-108 / y 15-44; white, soft dark shadow (alpha
~50) down-right. The plugin (src/plugin/mgsvcs_dog_icon.h) shows our copy of that sheet while Buddy dog = RIDGEBACK.

Usage:
  python tools/ridgeback_icon.py               -> previews in game_dumps/ridgeback/ (icon_x4.png, icon_sheet_mock.png)
  python tools/ridgeback_icon.py --emit-header -> src/plugin/mgsvcs_dog_icon_data.h (our cell at 128 and 64 px, RGBA,
                                                  + the stock sheet's coarse alpha signature)
"""
from __future__ import annotations

import argparse
import glob
import os
import sys
from collections import deque

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fmdl_tool import Fmdl  # noqa: E402
from ftex_tool import read_ftex  # noqa: E402

SHEET = os.path.join(ROOT, "game_dumps", "ui_icons", "Assets", "tpp", "ui", "texture", "ActionIcon",
                     "hud_acticon_icon_13_alp.ftex")
OUT = os.path.join(ROOT, "game_dumps", "ridgeback")
CELL = 128              # the dog cell at the sheet's full 256 x 256 size
SS = 8                  # supersampling
LEFT, RIGHT, BOTTOM = 11, 118, 115   # the wolf's box in the cell (head left, feet on BOTTOM)
MAX_TOP = 30            # our dog may not reach higher than this row (the heart sits above)
TAIL_BONES = (25, 26, 27, 28)   # SKL_050_TAIL01 .. SKL_054_TAIL04 (25 = the root the tail turns about)
TAIL_DROP = -40.0       # degrees about x (negative = the tail hangs down)
JAW_BONES = (31, 34, 35, 48, 49, 50)   # SKL_410_CHIN (the hinge), the lower lips, the tongue
JAW_CLOSE = 36.0        # degrees: the model's rest pose holds the mouth ~40 deg open
LEG_CUT = -0.54         # model y of the front ankles (SKL_013 / 023): below it the legs go straight down, cut flat
BOLD = 9                # supersampled px of extra width all round (~1 px): the game's icons are chunky
TAIL_GROW = 9           # supersampled px


def model_path() -> str:
    hits = glob.glob(os.path.join(ROOT, "game_dumps", "ridgeback_build", "B3", "**", "dog0_main0_def.fmdl"), recursive=True)
    if not hits:
        raise SystemExit("build the B3 pack first: python tools/ridgeback_build.py")
    return hits[0]


def silhouette() -> Image.Image:
    """the whole dog, side view, head to the LEFT (screen x = -z, screen y = -y), one clean solid shape"""
    f = Fmdl(model_path())
    # the rest pose holds the tail straight back (a thin horizontal line at icon size): for the icon only, the tail
    # hangs TAIL_DROP degrees from its root like the game's wolf, and is drawn a little thicker
    root = np.array(f.bones()[TAIL_BONES[0]]["world"])
    c, s_ = np.cos(np.radians(TAIL_DROP)), np.sin(np.radians(TAIL_DROP))
    hinge = np.array(f.bones()[JAW_BONES[0]]["world"])
    jc, js = np.cos(np.radians(JAW_CLOSE)), np.sin(np.radians(JAW_CLOSE))
    tris, tail_tris = [], []
    for m in f.meshes():
        p = f.positions(m).copy()
        bones, w = f.skin(m)
        jaw = (w * np.isin(bones, JAW_BONES)).sum(1)   # the lower jaw turns up about the chin hinge: mouth closed
        rj = p - hinge
        shut = hinge + np.stack([rj[:, 0], rj[:, 1] * jc + rj[:, 2] * js, rj[:, 2] * jc - rj[:, 1] * js], 1)
        p = p + (shut - p) * jaw[:, None]
        tail = np.isin(bones, TAIL_BONES)
        share = (w * tail).sum(1)                      # how much of each vertex follows the tail
        rel = p - root
        dz = rel[:, 2] * c + rel[:, 1] * s_            # rotate about x in the y-z plane: the tail (z < 0) goes down
        dy = rel[:, 1] * c - rel[:, 2] * s_
        rot = root + np.stack([rel[:, 0], dy, dz], 1)
        p = p + (rot - p) * share[:, None]
        faces = f.faces(m)
        tris.append(p[faces])
        tail_tris.append(p[faces][(share[faces] > 0.5).all(1)])
    t = np.concatenate(tris)
    tail_t = np.concatenate(tail_tris)
    z_lo, z_hi = float(t[..., 2].min()), float(t[..., 2].max())
    y_lo, y_hi = float(t[..., 1].min()), float(t[..., 1].max())
    scale = (RIGHT - LEFT) * SS / (z_hi - z_lo)
    if (y_hi - y_lo) * scale > (BOTTOM - MAX_TOP) * SS:
        scale = (BOTTOM - MAX_TOP) * SS / (y_hi - y_lo)
    ox = LEFT * SS + ((RIGHT - LEFT) * SS - (z_hi - z_lo) * scale) / 2
    oy = BOTTOM * SS - (y_hi - y_lo) * scale
    img = Image.new("L", (CELL * SS, CELL * SS), 0)
    d = ImageDraw.Draw(img)
    for k in range(len(t)):
        d.polygon([(ox + (z_hi - t[k, j, 2]) * scale, oy + (y_hi - t[k, j, 1]) * scale) for j in range(3)], fill=255)
    # close the gaps between parts (~1 px at the end size), drop hair-thin bits (whiskers, the collar's edge)
    img = img.filter(ImageFilter.MaxFilter(9)).filter(ImageFilter.MinFilter(9))
    img = img.filter(ImageFilter.MinFilter(5)).filter(ImageFilter.MaxFilter(5))
    # legs like the game's wolf: no paws, each leg straight down from the ankle at the ankle's width, cut flat
    a = np.asarray(img).copy()
    cut = int(round(oy + (y_hi - LEG_CUT) * scale))
    ground = int(round(oy + (y_hi - y_lo) * scale))
    a[cut + 1:ground] = a[cut]
    a[ground:] = 0
    img = Image.fromarray(a)
    tail = Image.new("L", img.size, 0)
    td = ImageDraw.Draw(tail)
    for k in range(len(tail_t)):
        td.polygon([(ox + (z_hi - tail_t[k, j, 2]) * scale, oy + (y_hi - tail_t[k, j, 1]) * scale) for j in range(3)], fill=255)
    tail = tail.filter(ImageFilter.MaxFilter(TAIL_GROW))    # ~1 px thicker at the end size
    img = Image.fromarray(np.maximum(np.asarray(img), np.asarray(tail))).filter(ImageFilter.MaxFilter(BOLD))
    return img.resize((CELL, CELL), Image.BOX)


def stock_cell() -> np.ndarray:
    img, _ = read_ftex(SHEET)
    return img[0:CELL, CELL:2 * CELL].copy()


def heart_only(cell: np.ndarray) -> np.ndarray:
    """the stock cell with only the heart (its blob + its shadow, which sits within 4 px of it) left"""
    a = cell[..., 3]
    m = a > 128
    lab = np.zeros(m.shape, int)
    blobs = []
    for y in range(CELL):
        for x in range(CELL):
            if m[y, x] and not lab[y, x]:
                n = len(blobs) + 1
                q = deque([(y, x)])
                lab[y, x] = n
                px = []
                while q:
                    cy, cx = q.popleft()
                    px.append((cy, cx))
                    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                        yy, xx = cy + dy, cx + dx
                        if 0 <= yy < CELL and 0 <= xx < CELL and m[yy, xx] and not lab[yy, xx]:
                            lab[yy, xx] = n
                            q.append((yy, xx))
                blobs.append(px)
    heart = min(range(len(blobs)), key=lambda i: len(blobs[i])) + 1     # the small blob
    keep = Image.fromarray(((lab == heart) * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(9))
    wolf = Image.fromarray((((lab > 0) & (lab != heart)) * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(11))
    keep = (np.asarray(keep) > 0) & ((np.asarray(wolf) == 0) | (lab == heart))   # not the wolf's shadow next to it
    out = cell.copy()
    out[~keep] = 0
    return out


HEART = (74, 15, 108, 44)   # the game's heart box in the cell (x0, y0, x1, y1): ours is drawn there (no game pixels)


def heart_alpha() -> Image.Image:
    """our heart: two round lobes and a point, filling HEART like the game's"""
    x0, y0, x1, y1 = (v * SS for v in HEART)
    img = Image.new("L", (CELL * SS, CELL * SS), 0)
    d = ImageDraw.Draw(img)
    w = x1 - x0
    r = w * 0.27
    cy = y0 + r
    for cx in (x0 + r, x1 - r):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    d.polygon([(x0 + w * 0.02, cy + r * 0.25), (x1 - w * 0.02, cy + r * 0.25), ((x0 + x1) / 2, y1)], fill=255)
    return img.resize((CELL, CELL), Image.BOX)


def icon_rgba(alpha: Image.Image, base: np.ndarray) -> np.ndarray:
    # the game's look: white shape, soft dark shadow offset down-right (measured: RGB ~26, alpha ~50 at the edge)
    shadow = alpha.filter(ImageFilter.GaussianBlur(1.6))
    sh = Image.new("RGBA", (CELL, CELL), (0, 0, 0, 0))
    sh.paste((26, 25, 26, 255), (2, 2), shadow.point(lambda a: int(a * 0.55)))
    white = Image.new("RGBA", (CELL, CELL), (255, 250, 255, 0))
    white.putalpha(alpha)
    out = Image.alpha_composite(Image.fromarray(base, "RGBA"), sh)
    return np.asarray(Image.alpha_composite(out, white))


def signature(sheet256: np.ndarray) -> np.ndarray:
    """coarse alpha of the whole sheet at 128 x 128: 16 x 16 cells of 8 x 8, mean (the plugin decodes the same way)"""
    a = sheet256[..., 3].astype(np.float32).reshape(128, 2, 128, 2).mean(axis=(1, 3))
    return a.reshape(16, 8, 16, 8).mean(axis=(1, 3)).round().astype(int).reshape(-1)


def emit_header(cell: np.ndarray, sheet: np.ndarray) -> None:
    small = np.asarray(Image.fromarray(cell, "RGBA").resize((64, 64), Image.BOX))
    path = os.path.join(ROOT, "src", "plugin", "mgsvcs_dog_icon_data.h")
    lines = ["// Generated by tools/ridgeback_icon.py --emit-header (do not edit): the Ridgeback's HUD icon cell, RGBA",
             "// (our drawing: the Ground Zeroes dog's side silhouette + a heart, in the style of the game's icon; no game pixels),",
             "// for the top-right cell of hud_acticon_icon_13_alp: 128 x 128 (256-px sheet) and 64 x 64 (128-px sheet).",
             "static const unsigned char kDogIcon128[128 * 128 * 4] = {"]
    for arr, name in ((cell, None), (small, "kDogIcon64[64 * 64 * 4]")):
        if name:
            lines.append("static const unsigned char %s = {" % name)
        flat = arr.reshape(-1)
        for i in range(0, len(flat), 32):
            lines.append("    " + ", ".join(str(int(v)) for v in flat[i:i + 32]) + ",")
        lines.append("};")
    sig = signature(sheet)
    lines.append("// the game's sheet (hud_acticon_icon_13_alp, read from the game files): mean alpha of 16 x 16 cells of 8 x 8")
    lines.append("// at 128 x 128")
    lines.append("static const unsigned char kDogSheetSig[256] = {")
    for i in range(0, 256, 32):
        lines.append("    " + ", ".join(str(int(v)) for v in sig[i:i + 32]) + ",")
    lines.append("};")
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    print("wrote", path)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--emit-header", action="store_true")
    ap.add_argument("--game-heart", action="store_true", help="preview with the game's heart (not for the header)")
    a = ap.parse_args()
    stock = stock_cell()
    alpha = silhouette()
    if a.game_heart:   # preview only: the game's own heart pixels (never written to the header)
        cell = icon_rgba(alpha, heart_only(stock))
    else:
        both = Image.fromarray(np.maximum(np.asarray(alpha), np.asarray(heart_alpha())))
        cell = icon_rgba(both, np.zeros_like(stock))
    os.makedirs(OUT, exist_ok=True)
    big = Image.new("RGBA", (CELL * 4, CELL * 4), (40, 60, 90, 255))
    big.alpha_composite(Image.fromarray(cell, "RGBA").resize((CELL * 4, CELL * 4), Image.NEAREST))
    big.convert("RGB").save(os.path.join(OUT, "icon_x4.png"))
    sheet, _ = read_ftex(SHEET)
    mock = sheet.copy()
    mock[0:CELL, CELL:2 * CELL] = cell
    side = Image.new("RGBA", (256 * 2 + 16, 256), (40, 60, 90, 255))
    side.alpha_composite(Image.fromarray(sheet, "RGBA"), (0, 0))
    side.alpha_composite(Image.fromarray(mock, "RGBA"), (272, 0))
    side.resize((side.width * 2, side.height * 2), Image.NEAREST).convert("RGB").save(os.path.join(OUT, "icon_sheet_mock.png"))
    print("dog bbox", alpha.getbbox(), "->", os.path.join(OUT, "icon_sheet_mock.png"))
    if a.emit_header:
        if a.game_heart:
            raise SystemExit("--emit-header writes our pixels only: leave out --game-heart")
        emit_header(cell, sheet)


if __name__ == "__main__":
    main()
