"""Our river look (ADR-0037 amendment 28) against Fox's look, from tests/emu/run_river_look.bat:
  _fox0 / _foxrip     Fox's look (river v3 surface) without / with a fine-ripple field laid on the water
  _look0 / _lookrip   our look (MGSVCS_R3_LOOK) without / with the same field
  _lookdbg1..4        our look's debug views: Fresnel, reflection, the water below, sun highlight
PASS when the look changes only the water (nothing outside the river draws differs from Fox's look), no water pixel is NaN-black
where Fox's is lit, the rings show (at least 5 % of the water pixels change by more than 3 / 255, and more than in Fox's look) and the reflection view
mirrors the scene (its water is not one flat colour). Whether it looks better is for the eye (the side-by-side PNG): a pixel count
cannot say it - Fox's look with the 6 x tilt and the painted light bands changes slightly more pixels, but reads as a blotchy bed.
Writes PNGs: side by side (Fox | ours), a close crop with rings, and the four debug views.
Usage: python tests/emu/look_check.py <dir> <capture> <w> <h> [png dir]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

d, cap, w, h = Path(sys.argv[1]), sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
out = Path(sys.argv[5]) if len(sys.argv) > 5 else None


def load(tag):
    return np.fromfile(d / f"emu_{cap}_ours_{tag}.bgra", dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]].astype(int)


fox0, foxrip, look0, lookrip = load("fox0"), load("foxrip"), load("look0"), load("lookrip")
dbg = [load(f"lookdbg{k}") for k in (1, 2, 3, 4)]
before = np.fromfile(d / f"emu_{cap}_before.bgra", dtype=np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0]].astype(int) \
    if (d / f"emu_{cap}_before.bgra").is_file() else None
# water = what the river draws repaint: the Fresnel debug view writes every water pixel the look shades
water = np.abs(dbg[0] - fox0).max(-1) > 0
n = max(int(water.sum()), 1)
outside = (np.abs(look0 - fox0).max(-1) > 0) & ~water
black = ((lookrip.max(-1) == 0) & (foxrip.max(-1) > 8) & water).sum()
rip_fox = ((np.abs(foxrip - fox0).max(-1) > 3) & water).sum() / n
rip_look = ((np.abs(lookrip - look0).max(-1) > 3) & water).sum() / n
mean_fox = np.abs(foxrip - fox0)[water].mean()
mean_look = np.abs(lookrip - look0)[water].mean()
lum = lambda a: (a[..., 0] * 0.2126 + a[..., 1] * 0.7152 + a[..., 2] * 0.0722)
print(f"look: water pixels {n}; pixels changed outside the water {int(outside.sum())}; black water pixels {int(black)}")
# travelling foam (amendment 33), if run: it changes only the water, adds foam to a share of it, stays finite
foam_ok = True
if (d / f"emu_{cap}_ours_lookfoam.bgra").is_file():
    lookfoam, foxfoam = load("lookfoam"), load("foxfoam")
    for name, a, b0 in (("our look", lookfoam, lookrip), ("Fox's look", foxfoam, foxrip)):
        ch = np.abs(a - b0).max(-1) > 3
        out_ch = int((ch & ~water).sum())
        share = (ch & water).sum() / n
        print(f"foam rafts, {name}: {share * 100:.1f} % of the water changed, {out_ch} pixels changed outside the water")
        if out_ch > 0 or share < 0.002:
            foam_ok = False
# mud (amendment 34), if run: it changes only the water and clouds a share of it
if (d / f"emu_{cap}_ours_lookmud.bgra").is_file():
    lookmud, foxmud = load("lookmud"), load("foxmud")
    for name, a, b0 in (("our look", lookmud, lookrip), ("Fox's look", foxmud, foxrip)):
        ch = np.abs(a - b0).max(-1) > 3
        out_ch = int((ch & ~water).sum())
        share = (ch & water).sum() / n
        print(f"mud, {name}: {share * 100:.1f} % of the water changed, {out_ch} pixels changed outside the water")
        if out_ch > 0 or share < 0.005:
            foam_ok = False
print(f"rings visible (pixels changed > 3/255 by the ripple field): Fox's look {rip_fox * 100:.1f} %, our look {rip_look * 100:.1f} % "
      f"(mean change {mean_fox:.2f} vs {mean_look:.2f} / 255)")
print(f"water brightness: Fox {lum(fox0)[water].mean():.1f}, ours {lum(look0)[water].mean():.1f} (0-255); "
      f"Fresnel view mean {dbg[0][..., 0][water].mean() / 255:.3f}")
if out is not None:
    out.mkdir(parents=True, exist_ok=True)
    side = np.concatenate([foxrip, lookrip], axis=1).astype(np.uint8)
    im = Image.fromarray(side)
    dr = ImageDraw.Draw(im)
    dr.text((8, 8), "Fox's look (+ rings)", fill=(255, 255, 0))
    dr.text((w + 8, 8), "our look (+ rings)", fill=(255, 255, 0))
    im.save(out / f"emu_{cap}_look_side.png")
    # close crop round the water's centre of mass, 3 x
    ys, xs = np.nonzero(water)
    cy, cx = int(np.median(ys)), int(np.median(xs))
    y0, x0 = max(0, min(h - 120, cy - 60)), max(0, min(w - 200, cx - 100))
    crop = np.concatenate([foxrip[y0:y0 + 120, x0:x0 + 200], lookrip[y0:y0 + 120, x0:x0 + 200]], axis=1).astype(np.uint8)
    Image.fromarray(crop).resize((crop.shape[1] * 3, crop.shape[0] * 3), Image.NEAREST).save(out / f"emu_{cap}_look_crop.png")
    names = ["fresnel", "reflection", "below", "sun"]
    for k, a in enumerate(dbg):
        Image.fromarray(a.astype(np.uint8)).save(out / f"emu_{cap}_look_dbg_{names[k]}.png")
    Image.fromarray(look0.astype(np.uint8)).save(out / f"emu_{cap}_look0.png")
    Image.fromarray(fox0.astype(np.uint8)).save(out / f"emu_{cap}_fox0.png")
    if (d / f"emu_{cap}_ours_lookfoam.bgra").is_file():
        # the foam rafts: side by side (Fox's look | our look) and a 3 x crop of our look without | with them
        Image.fromarray(np.concatenate([foxfoam, lookfoam], axis=1).astype(np.uint8)).save(out / f"emu_{cap}_foam_side.png")
        crop = np.concatenate([lookrip[y0:y0 + 120, x0:x0 + 200], lookfoam[y0:y0 + 120, x0:x0 + 200]], axis=1).astype(np.uint8)
        Image.fromarray(crop).resize((crop.shape[1] * 3, crop.shape[0] * 3), Image.NEAREST).save(out / f"emu_{cap}_foam_crop.png")
    if (d / f"emu_{cap}_ours_lookmud.bgra").is_file():
        # the mud: side by side (Fox's look | our look) and ours without | with it
        Image.fromarray(np.concatenate([foxmud, lookmud], axis=1).astype(np.uint8)).save(out / f"emu_{cap}_mud_side.png")
        Image.fromarray(np.concatenate([lookrip, lookmud], axis=1).astype(np.uint8)).save(out / f"emu_{cap}_mud_before_after.png")
refl_spread = dbg[1][water].std()
print(f"reflection view: spread {refl_spread:.1f} / 255 over the water (a flat sky colour would be ~0)")
# rings: they must show (5 % of the water: the field is a sparse rain of 2 cm drops laid 5 x larger) and show more than through
# Fox's light (since amendment 29 Fox's look gets the 2 cm field too, with its bands; until then a 4 cm one at 2.5 x)
ok = outside.sum() == 0 and black == 0 and rip_look >= 0.05 and rip_look > rip_fox and refl_spread > 8.0 and foam_ok
print("RESULT:", "PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
