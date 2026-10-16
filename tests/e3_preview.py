"""Offline preview of the E3 2013 filter (ADR-0047 amendment: filters): same maths as the grade copy's E3 path.

  python tests/e3_preview.py   -> captures/results/film/e3_options.png (game / LOW / MEDIUM / HIGH on the dumps)

The E3 2013 demo (June 2013) vs the game as released, measured on the same spot (E3 2013 vs GamesCom 2014 frames):
sunlit ground near neutral (127/122/113 vs 126/110/84), deep blue sky (51/137/184 vs 157/185/186), more contrast
(blacks p2 0.007 vs 0.018, whites p98 0.71 vs 0.61). Fitted 2026-10-15 to the demo frame against a capture of the same spot (dof_cut_frame6242): mean CIELAB dE over
sky / hills / canyon / cliff / path 18.5 (release) -> 13.6; a lower-dE fit (12.8) tinted everything teal and was rejected
by eye. Shade and distance stay too bright: that is haze and ambient light, not a grade. Part of the difference is weather
and haze (not a grade); the grade part is:
  1. the game's per-area contrast kept, its colour tint dropped (each channel through the LUT's grey axis);
  2. white balance a little cooler (the release's sunlight reads yellow);
  3. a gentle S-curve on the encoded value (deeper blacks, brighter whites);
  4. "polarizer": bright, pale blue-cyan pixels (sky) gain saturation and lose some brightness.
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import film_preview as fp  # noqa: E402
import film_model as fm  # noqa: E402

LUMA601 = np.array([0.299, 0.587, 0.114])
WB = np.array([0.95, 1.0, 1.06])          # linear gains: cooler, toward the E3 demo's neutral ground
S_CURVE = 0.25                            # blend toward smoothstep on the encoded value
SAT = 1.04                                # gentle global saturation
POL_SAT = 2.0                             # sky: extra saturation at full weight
POL_DARK = 0.55                           # sky: brightness taken away at full weight
WARM_DESAT = 0.6                          # warm (yellow / orange) colours: chroma taken away at full weight
WARM_SHADE = 0.0                          # extra warm-desaturation toward the shadows (0 = same at every brightness)
WARM_HUE = (20.0, 27.0, 50.0, 65.0)       # hue band (degrees, linear RGB) the warm taming acts on: rises 20-27, falls 50-65.
                                          # Sand, dry grass and the yellow sunlight sit at ~27-36; skin (~17) and fire (~15)
                                          # below, foliage (70+) above, so faces and jungle keep their colour (2026-10-16)
SHADE_DARK = 0.7                          # deep shade: brightness taken away (the demo's shadows had less sky fill / haze)
SHADE_RB = (0.2, 0.28)                    # deep shade: red gain, blue cut (neutral grey instead of sky-blue fill)
SHADE_BAND = (0.116, 0.696)               # "deep shade" = below this x the frame's average scene light (fades in between);
                                          # fitted at the horse spot (average 0.259) as 0.03 .. 0.18 absolute. Relative, so
                                          # nights (average ~0.02) keep their shadows: only what is dark for that frame
INTENSITY = {"LOW": 0.4, "MEDIUM": 0.7, "HIGH": 1.0}


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def hue_band(lin):
    """1 inside WARM_HUE's band (HSV hue of linear RGB, red = 0, yellow = 60), 0 outside."""
    mx = lin.max(-1)
    mn = lin.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    r, g, b = lin[..., 0], lin[..., 1], lin[..., 2]
    h = np.where(mx == r, 60.0 * (g - b) / d, np.where(mx == g, 60.0 * ((b - r) / d + 2.0), 60.0 * ((r - g) / d + 4.0)))
    h = np.mod(h, 360.0)
    return smooth(WARM_HUE[0], WARM_HUE[1], h) * (1.0 - smooth(WARM_HUE[2], WARM_HUE[3], h))


def e3_grade(c, strip, avg=0.259):
    """c = Fox's grade input after the bloom (encoded); avg = the frame's average scene light (the film meter's
    log-average, film_meter_cs.hlsl state z). Returns the E3 look (encoded)."""
    # 1. grey-axis curve per channel: Fox's contrast, no tint
    n = np.empty_like(c)
    for ch in range(3):
        g = fp.sample_strip(strip, np.repeat(c[..., ch:ch + 1], 3, -1))
        n[..., ch] = g @ LUMA601
    lin = fm.srgb_decode(n) * WB
    # 4. polarizer on bright, pale blue-cyan: weight from blue over red and brightness
    lum = lin @ fm.LUMA
    w = np.clip((lin[..., 2] - lin[..., 0]) / np.maximum(lin[..., 2], 1e-4) * 3.0, 0, 1) * np.clip(lum * 2.5 - 0.25, 0, 1)
    # warm colours (red over blue: the release's yellow sunlight and bounce) pulled toward neutral, more in the shade
    ratio = (lin[..., 0] - lin[..., 2]) / np.maximum(lin[..., 0], 1e-4)
    t = np.clip((ratio - 0.85) / 0.12, 0, 1)
    warm = np.clip(ratio * 2.0, 0, 1) * (1.0 - t * t * (3 - 2 * t))   # near-pure orange (fire, lamps) keeps its colour
    warm = warm * hue_band(lin)
    shade = 1.0 - np.clip(lum * 2.0, 0, 1)
    wd = np.clip(WARM_DESAT * warm * (1.0 + WARM_SHADE * shade), 0, 0.95)
    sat = (SAT + (POL_SAT - 1.0) * w) * (1.0 - wd)
    lin = lum[..., None] + (lin - lum[..., None]) * sat[..., None]
    lin = lin * (1.0 - POL_DARK * w)[..., None]
    # deep shade (dark for this frame): darker and neutral
    t = np.clip((lum / avg - SHADE_BAND[0]) / (SHADE_BAND[1] - SHADE_BAND[0]), 0, 1)
    sh = 1.0 - t * t * (3 - 2 * t)
    lin = lin * (1.0 - SHADE_DARK * sh)[..., None]
    lin = lin * np.stack([1.0 + SHADE_RB[0] * sh, np.ones_like(sh), 1.0 - SHADE_RB[1] * sh], -1)
    lin = np.clip(lin, 0, 1)
    # 3. S-curve on the encoded value
    v = fm.srgb_encode(lin)
    return np.clip(v + S_CURVE * (v * v * (3 - 2 * v) - v), 0, 1)


_LUT = None


def meter_avg(stored):
    """The film meter's frame average (film_meter_cs.hlsl): 64 x 48 samples of the grade input, the game's curve undone
    on the brightest channel (C++ table row 0, Fox curve), log-average."""
    global _LUT
    if _LUT is None:
        _LUT = fm.build_lut(n=33)
    st, f = fp.film_grey_curve(_LUT)
    h, w = stored.shape[:2]
    ys = ((np.arange(48) + 0.5) / 48 * h).astype(int)
    xs = ((np.arange(64) + 0.5) / 64 * w).astype(int)
    lin = fm.srgb_decode(stored[np.ix_(ys, xs)])
    m = lin.max(-1)
    xg = fm.tpp_tonemap_inverse(np.maximum(m, 1e-6))
    xf = fm.GREY * 2.0 ** np.interp(np.minimum(m, f[-1]), f, st)
    t = np.clip((m - 0.55) / 0.4, 0, 1)
    wgt = t * t * (3 - 2 * t)
    inv = (1 - wgt) * np.log2(np.maximum(xg, 1e-8)) + wgt * np.log2(xf)
    y = (lin @ fm.LUMA) * 2.0 ** inv / np.maximum(m, 1e-6)
    return float(2.0 ** np.clip(np.log2(np.maximum(y, 1e-5)), -16, 6).mean())


def main():
    raw = os.path.join(ROOT, "analysis", "raw")
    caps = ["sky_sun_clear_day", "sky_sun_low_day", "sky_twilight_africa", "light_campfire_night"]
    W, H = 560, 315
    sheet = Image.new("RGB", (4 * (W + 8) + 8, len(caps) * (H + 8) + 30), (20, 20, 20))
    d = ImageDraw.Draw(sheet)
    for k, t in enumerate(["GAME", "E3 2013 LOW", "E3 2013 MEDIUM", "E3 2013 HIGH"]):
        d.text((8 + k * (W + 8), 8), t, fill=(230, 230, 230))
    for r, cap in enumerate(caps):
        img, _ = fp.load_bgra(os.path.join(raw, "post_%s_image.bin" % cap), 1920, 1080)
        bloom, _ = fp.load_bgra(os.path.join(raw, "post_%s_bloom.bin" % cap), 480, 270)
        strip, _ = fp.load_bgra(os.path.join(raw, "post_%s_lutstrip.bin" % cap), 256, 16)
        fox, pre = fp.fox_grade(img, bloom, strip)
        e3 = e3_grade(pre, strip, meter_avg(img))
        outs = [fox] + [fox + (e3 - fox) * a for a in INTENSITY.values()]
        for k, x in enumerate(outs):
            sheet.paste(Image.fromarray(np.round(np.clip(x, 0, 1) * 255).astype(np.uint8)).resize((W, H), Image.LANCZOS),
                        (8 + k * (W + 8), 30 + r * (H + 8)))
        g = (fox[700:1000, 900:1400]).mean((0, 1)) * 255
        e = (e3[700:1000, 900:1400]).mean((0, 1)) * 255
        print("%-22s ground-ish RGB game %s  E3 %s" % (cap, np.round(g).astype(int), np.round(e).astype(int)))
    p = os.path.join(ROOT, "captures", "results", "film", "e3_options.png")
    sheet.save(p)
    print(p)


if __name__ == "__main__":
    main()
