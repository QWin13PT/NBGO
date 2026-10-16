"""Motorcycle side project: the bike's HUD icon, drawn like the game's vehicle icons (our own art, rendered from the
Prologue Triumph model's side silhouette).

The game shows the 4WD icon when Snake stands at the bike (the bike is a 4WD to the game). The icon comes from a
128 x 128 atlas of four vehicle icons (car_icon.rdc, texture 7175: horse, truck / APC, 4WD; the prompt draws UV
0.5-1.0 x 0.5-1.0 = the 4WD cell). Style measured from that cell: white silhouette, anti-aliased, facing left, full
64 px wide, y 14-51 (wheels on y 51), a soft dark shadow down-right. The plugin puts this cell over the 4WD cell of
its own copy of the atlas while Snake is at the bike (src/plugin/mgsvcs_bike_icon.h).

Usage:
  python tools/bike_icon.py            -> game_dumps/bike_build/bike_icon_x8.png (+ _atlas_mock.png when the capture's
                                          atlas export is present)
  python tools/bike_icon.py --emit-header -> src/plugin/mgsvcs_bike_icon_data.h (64 x 64 RGBA, our pixels only)
"""
from __future__ import annotations

import argparse
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fmdl_tool import Fmdl  # noqa: E402

BIKE = os.path.join(ROOT, "game_dumps", "bike", "s10010_s06_fpk", "Assets", "tpp", "mecha", "bik", "Scenes",
                    "bik0_main0_def.fmdl")
ATLAS = os.path.join(ROOT, "game_dumps", "ui_capture", "car_icon", "tex_7175_128x128.png")
OUT = os.path.join(ROOT, "game_dumps", "bike_build")
CELL = 64
SS = 8                 # supersampling
TOP, BOTTOM = 14, 51   # the 4WD icon's rows (wheels on the bottom row)
MARGIN = 1


WHEEL_MESHES = (4, 5)   # bik0_main0_def: 4 = tyres, 5 = rims / spokes (spokes become noise at 64 px)
SKIP_MESHES = (11,)     # the mirrors: a spike on top (3rd render)
CLEAR = 1.08            # the body keeps this far (x the tyre radius) from each wheel: wheels stand apart, mudguards = arcs
# axles (model space, y up, z forward) and radii, from the tyre mesh's extents
WHEELS = (((0.330, 0.785), 0.330), ((0.320, -0.716), 0.320))
TYRE_IN = 0.66            # inner edge of the tyre ring, x the radius
HUB = 0.17                # hub disc, x the radius
# the parts that join each hub to the frame (2nd render: the solid body filled the wheels = "C" shapes, so the inside of
# each tyre ring is cleared and only these are drawn back): front fork to the steering head, rear swingarm to its pivot
STEER_HEAD = (0.943, 0.390)
SWINGARM_PIVOT = (0.470, -0.200)
LINK_W = 0.055            # m


def silhouette() -> Image.Image:
    """the body (all meshes but the wheels) as one clean solid shape, plus the wheels drawn as rings with a hub. 1st
    render: the raw triangles gave speckles (gaps between parts) and thin mirror stalks; the game's icons are clean
    solid shapes"""
    f = Fmdl(BIKE)
    tris = []
    for i, m in enumerate(f.meshes()):
        if i in WHEEL_MESHES or i in SKIP_MESHES:
            continue
        p = f.positions(m)
        tris.append(p[f.faces(m)])
    t = np.concatenate(tris)
    # the box is set by the whole bike, wheels included: z from the rear tyre's back to the front tyre's front
    z_lo = WHEELS[1][0][1] - WHEELS[1][1]
    z_hi = WHEELS[0][0][1] + WHEELS[0][1]
    y_lo = 0.0
    y_hi = float(t[..., 1].max())
    # side view, front to the LEFT like the 4WD icon: screen x = -z, screen y = -y
    w_px = (CELL - 2 * MARGIN) * SS
    scale = w_px / (z_hi - z_lo)
    h_px = (y_hi - y_lo) * scale
    max_h = (BOTTOM - TOP) * SS
    if h_px > max_h:
        scale *= max_h / h_px
        h_px = max_h
    ox = (CELL * SS - (z_hi - z_lo) * scale) / 2
    oy = BOTTOM * SS - h_px

    def to_px(y, z):
        return ox + (z_hi - z) * scale, oy + (y_hi - y) * scale

    body = Image.new("L", (CELL * SS, CELL * SS), 0)
    d = ImageDraw.Draw(body)
    for k in range(len(t)):
        d.polygon([to_px(t[k, j, 1], t[k, j, 2]) for j in range(3)], fill=255)
    # close the gaps between parts (~1.3 px), then drop lines thinner than ~0.6 px (mirror stalks, cables)
    body = body.filter(ImageFilter.MaxFilter(15)).filter(ImageFilter.MinFilter(15))
    body = body.filter(ImageFilter.MinFilter(9)).filter(ImageFilter.MaxFilter(9))
    wheels = Image.new("L", body.size, 0)
    wd = ImageDraw.Draw(wheels)
    for (y, z), r in WHEELS:
        cx, cy = to_px(y, z)
        R = r * scale
        wd.ellipse([cx - R, cy - R, cx + R, cy + R], fill=255)
        ri = R * TYRE_IN
        wd.ellipse([cx - ri, cy - ri, cx + ri, cy + ri], fill=0)
        rh = R * HUB
        wd.ellipse([cx - rh, cy - rh, cx + rh, cy + rh], fill=255)
    # inside each tyre ring: nothing of the body, only the hub and the fork / swingarm back to the frame
    bd = ImageDraw.Draw(body)
    for (y, z), r in WHEELS:
        cx, cy = to_px(y, z)
        ri = r * scale * CLEAR
        bd.ellipse([cx - ri, cy - ri, cx + ri, cy + ri], fill=0)
    for (hub, _), end in ((WHEELS[0], STEER_HEAD), (WHEELS[1], SWINGARM_PIVOT)):
        wd.line([to_px(*hub), to_px(*end)], fill=255, width=max(1, int(LINK_W * scale)))
    out = Image.fromarray(np.maximum(np.asarray(body), np.asarray(wheels)))
    return out.resize((CELL, CELL), Image.BOX)


def icon_rgba(alpha: Image.Image) -> Image.Image:
    # the game's look: white shape, soft dark shadow offset down-right under it
    shadow = alpha.filter(ImageFilter.GaussianBlur(1.0))
    sh = Image.new("RGBA", (CELL, CELL), (0, 0, 0, 0))
    sh.paste((20, 20, 22, 255), (1, 1), shadow.point(lambda a: int(a * 0.55)))
    white = Image.new("RGBA", (CELL, CELL), (255, 255, 255, 0))
    white.putalpha(alpha)
    out = Image.alpha_composite(sh, white)
    return out


def emit_header(icon: Image.Image) -> None:
    px = np.asarray(icon.convert("RGBA"), dtype=np.uint8)
    path = os.path.join(ROOT, "src", "plugin", "mgsvcs_bike_icon_data.h")
    lines = ["// Generated by tools/bike_icon.py --emit-header (do not edit): the motorcycle's HUD icon, 64 x 64 RGBA",
             "// (our own drawing: the Prologue Triumph's side silhouette in the style of the game's vehicle icons).",
             "static const unsigned char kBikeIconRGBA[64 * 64 * 4] = {"]
    flat = px.reshape(-1)
    for i in range(0, len(flat), 32):
        lines.append("    " + ", ".join(str(int(v)) for v in flat[i:i + 32]) + ",")
    lines.append("};")
    # the game's vehicle icon atlas, recognised at creation by its coarse alpha: 16 x 16 cells of 8 x 8 texels, mean alpha
    # (from the car_icon.rdc export; the plugin decodes the BC3 data the same way)
    atlas = np.asarray(Image.open(ATLAS).convert("RGBA"), dtype=np.float32)[..., 3]
    sig = atlas.reshape(16, 8, 16, 8).mean(axis=(1, 3)).round().astype(int).reshape(-1)
    lines.append("// the game's vehicle icon atlas (128 x 128 BC3: horse, truck / APC, 4WD): mean alpha of 16 x 16 cells of 8 x 8")
    lines.append("static const unsigned char kBikeAtlasSig[256] = {")
    for i in range(0, 256, 32):
        lines.append("    " + ", ".join(str(int(v)) for v in sig[i:i + 32]) + ",")
    lines.append("};")
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    print("wrote", path)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--emit-header", action="store_true")
    a = ap.parse_args()
    alpha = silhouette()
    icon = icon_rgba(alpha)
    os.makedirs(OUT, exist_ok=True)
    big = Image.new("RGBA", (CELL * 8, CELL * 8), (40, 45, 50, 255))
    big.alpha_composite(icon.resize((CELL * 8, CELL * 8), Image.NEAREST))
    big.convert("RGB").save(os.path.join(OUT, "bike_icon_x8.png"))
    print("bbox", alpha.getbbox())
    if os.path.exists(ATLAS):
        atlas = Image.open(ATLAS).convert("RGBA")
        mock = atlas.copy()
        mock.paste((0, 0, 0, 0), (64, 64, 128, 128))
        mock.alpha_composite(icon, (64, 64))
        side = Image.new("RGBA", (128 * 2 + 8, 128), (40, 45, 50, 255))
        side.alpha_composite(atlas, (0, 0))
        side.alpha_composite(mock, (136, 0))
        side.resize((side.width * 3, side.height * 3), Image.NEAREST).convert("RGB").save(
            os.path.join(OUT, "bike_icon_atlas_mock.png"))
    if a.emit_header:
        emit_header(icon)


if __name__ == "__main__":
    main()
