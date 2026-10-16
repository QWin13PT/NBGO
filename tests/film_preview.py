"""Offline preview of the film look (ADR-0047) on real grade inputs dumped by tools/rdc_find_post.py.

  python tests/film_preview.py                 # all captures with dumps in analysis/raw
  python tests/film_preview.py sky_sun_low_day

For each capture:
  1. Re-runs Fox's grade (Tonemap_ps: image^2, screen bloom, sqrt, FILTERLUT strip) from the dumped
     inputs and checks it against the dumped game output (fidelity of this script's LUT sampling).
  2. Runs the film chain: Fox LUT colour kept, Fox LUT contrast removed (film supplies contrast),
     undo Fox's tone curve -> scene light -> tools/film_model.py 3D LUT -> display.
  3. Writes captures/results/film/<capture>_{fox,film,ab}.png (gitignored: game frames).
Also writes a colour-chart + tone-curve sheet (no game data) to captures/results/film/chart.png.
"""

from __future__ import annotations

import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import film_model as fm  # noqa: E402

RAW = os.path.join(ROOT, "analysis", "raw")
OUT = os.path.join(ROOT, "captures", "results", "film")
LUT_N = 65


def load_bgra(path, w, h):
    a = np.fromfile(path, np.uint8).reshape(h, w, 4).astype(np.float64) / 255.0
    return a[..., [2, 1, 0]], a[..., 3]


def bilinear(img, u, v):
    """Sample img (H,W,C) at normalized coords (clamp), texel centres at (i+0.5)/W."""
    h, w = img.shape[:2]
    x = np.clip(u * w - 0.5, 0, w - 1)
    y = np.clip(v * h - 0.5, 0, h - 1)
    x0 = np.floor(x).astype(int)
    y0 = np.floor(y).astype(int)
    x1 = np.minimum(x0 + 1, w - 1)
    y1 = np.minimum(y0 + 1, h - 1)
    fx = (x - x0)[..., None]
    fy = (y - y0)[..., None]
    top = img[y0, x0] * (1 - fx) + img[y0, x1] * fx
    bot = img[y1, x0] * (1 - fx) + img[y1, x1] * fx
    return top * (1 - fy) + bot * fy


def strip_to_cube(strip):
    """256x16 FILTERLUT strip -> cube [b][g][r] of rgb (Fox layout: x = r + 16 * b, y = g)."""
    cube = np.zeros((16, 16, 16, 3))
    for b in range(16):
        cube[b] = strip[:, b * 16:(b + 1) * 16, :]
    return cube


def sample_strip(strip, rgb):
    """Exactly the shader's sample_filterlut: blue picks two slices, red/green bilinear inside."""
    uvw = np.clip(rgb, 0, 1) * (15.0 / 16.0)
    sl = np.floor(uvw[..., 2] * 16.0) / 16.0
    t = ((uvw[..., 2] - sl) * 16.0)[..., None]
    u0 = uvw[..., 0] / 16.0 + sl + 0.5 / 256.0
    v0 = uvw[..., 1] + 0.5 / 16.0
    a = bilinear(strip, u0, v0)
    b = bilinear(strip, u0 + 1.0 / 16.0, v0)
    return a * (1 - t) + b * t


def fox_grade(img, bloom, strip):
    h, w = img.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w]
    c0 = img * img
    # Fox binds inBloom through an sRGB view: the hardware decodes it on sampling (VERIFIED offline:
    # matching the dumped game output needs this, 0.7 vs 16.9 levels mean error on a sunny frame).
    c1 = np.minimum(bilinear(fm.srgb_decode(bloom), (xx + 0.5) / w + 2.0 / w, (yy + 0.5) / h + 2.0 / h), 0.5)
    c = np.clip(c0 + c1 - c0 * c1, 0, 1)
    c = c / np.sqrt(np.maximum(c, 1.0 / 512.0))
    return sample_strip(strip, c), c


def neutral_curve(strip):
    """Fox LUT's tone curve: luma of its 16 grey-axis entries (input i/15 in the LUT's own domain)."""
    cube = strip_to_cube(strip)
    g = np.array([cube[i, i, i] for i in range(16)]) @ fm.LUMA
    return np.linspace(0, 1, 16), np.maximum.accumulate(g)


def apply_cube(lut, x):
    """Trilinear lookup of the film LUT (n,n,n,3) [r][g][b] on log2-exposure stops."""
    n = lut.shape[0]
    s = np.log2(np.maximum(x, 1e-12) / fm.GREY)
    f = (np.clip(s, fm.CUBE_MIN_STOPS, fm.CUBE_MAX_STOPS) - fm.CUBE_MIN_STOPS) / (fm.CUBE_MAX_STOPS - fm.CUBE_MIN_STOPS) * (n - 1)
    i0 = np.minimum(np.floor(f).astype(int), n - 2)
    t = f - i0
    out = 0
    for dr in (0, 1):
        wr = t[..., 0] if dr else 1 - t[..., 0]
        for dg in (0, 1):
            wg = t[..., 1] if dg else 1 - t[..., 1]
            for db in (0, 1):
                wb = t[..., 2] if db else 1 - t[..., 2]
                out = out + (wr * wg * wb)[..., None] * lut[i0[..., 0] + dr, i0[..., 1] + dg, i0[..., 2] + db]
    return out


def film_grey_curve(lut):
    """Film display luminance vs scene stops along the grey axis (monotone), for inverses."""
    st = np.linspace(-10, 8, 721)
    f = apply_cube(lut, np.repeat((fm.GREY * 2.0 ** st)[:, None], 3, 1)) @ fm.LUMA
    return st, np.maximum.accumulate(f + np.arange(len(f)) * 1e-9)


def scene_from_display(lin, lut, knee=(0.55, 0.95)):
    """Display (after the game's tone curve) -> scene light for the film.
    Brightness only: the brightest channel is inverted and the others scale with it, so display tints
    near white are not blown up into strong scene colours. Shadows and mid-tones: exact inverse of the
    game's curve. Highlights: an 8-bit display value near white cannot say how bright the scene really
    was (the sky is also drawn by its own pass after the tone curve), so toward white the inverse hands
    over to the film's own inverse: the print then reproduces the game's highlight brightness (no hard
    contour where the game clipped) and only adds the print's colour."""
    m = np.maximum(lin.max(-1, keepdims=True), 1e-6)
    st, f = film_grey_curve(lut)
    x_game = fm.tpp_tonemap_inverse(m)
    x_film = fm.GREY * 2.0 ** np.interp(np.minimum(m, f[-1]), f, st)
    t = np.clip((m - knee[0]) / (knee[1] - knee[0]), 0, 1)
    w = t * t * (3 - 2 * t)
    x = np.exp((1 - w) * np.log(x_game) + w * np.log(x_film))
    return lin * (x / m)


def timing_stops(scene, lut, strength=1.0, max_stops=3.0):
    """Lab timing, aimed at the game's own intent: choose the print exposure so the frame's typical
    (log-average) brightness lands where the game's tone curve put it. Night stays night, day stays day;
    the film changes contrast and colour around that point. Uses the film's grey-axis curve F:
    F(avg * 2^s) = game_curve(avg)."""
    y = np.maximum(scene @ fm.LUMA, 1e-5).ravel()
    lo, hi = np.percentile(y, [2, 98])
    avg = math.exp(np.log(np.clip(y, lo, hi)).mean())
    s = np.linspace(-10, 8, 721)
    f = apply_cube(lut, np.repeat((fm.GREY * 2.0 ** s)[:, None], 3, 1)) @ fm.LUMA
    f = np.maximum.accumulate(f + np.arange(len(f)) * 1e-9)
    target = min(float(_tpp(avg)), f[-1])
    need = float(np.interp(target, f, s))           # film stops that give the game's brightness
    have = math.log2(avg / fm.GREY)
    return float(np.clip(strength * (need - have), -max_stops, max_stops)), avg


def fox_colour_only(pre, fox, strip, contrast=0.0):
    """Fox's per-scene LUT = tone curve (its grey axis) + colour moves. Keep the colour moves only:
    delta = FoxLUT(v) - grey_curve(v) per channel, brought back to the LUT's input scale by the grey
    curve's local slope, and added to the pre-LUT value v. Grey pixels are untouched, Fox's tints /
    blue darkening / saturation changes stay, and where Fox's curve clips (slope 0, both sides white)
    the pre-LUT value keeps its real gradation. contrast = 1 gives Fox's full LUT back."""
    # Same as the shader (film_fox_colour): grey curve and its slope read through the LUT itself, central
    # difference of half a LUT cell.
    h = 1.0 / 30.0
    out = np.empty_like(pre)
    for c in range(3):
        x = pre[..., c]
        lo = np.maximum(x - h, 0.0)
        hi = np.minimum(x + h, 1.0)
        g = lambda v: sample_strip(strip, np.repeat(v[..., None], 3, -1))[..., c]
        n = g(x)
        k = (g(hi) - g(lo)) / np.maximum(hi - lo, 1e-4)
        out[..., c] = x + (fox[..., c] - n) / np.maximum(k, 0.5)
    out = np.clip(out, 0, 1)
    return contrast * fox + (1 - contrast) * out


def blur(img, sigma):
    """Separable Gaussian (explicit kernel), edge clamp."""
    r = max(1, int(math.ceil(3 * sigma)))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    out = img
    for axis in (0, 1):
        pad = [(0, 0)] * out.ndim
        pad[axis] = (r, r)
        src = np.pad(out, pad, mode="edge")
        n = out.shape[axis]
        acc = 0
        for i, w in enumerate(k):
            acc = acc + w * np.take(src, np.arange(i, i + n), axis=axis)
        out = acc
    return out


# Halation: light that passes the emulsion, reflects off the film base and comes back through the
# bottom (red-sensitive) layer first. 5247 has a rem-jet anti-halation backing, so it is weak.
HALATION = {"strength": 0.015, "radius_px": 18.0, "rgb": (1.0, 0.35, 0.05)}
# Grain: density noise of the negative layers. RMS granularity at Kodak's 48 um aperture scaled to the
# pixel size (Selwyn: sigma * sqrt(area) = const). 35 mm 2.39 frame ~22 mm wide over 1920 px -> 11.5 um.
GRAIN = {"sigma48": 0.0045, "layer": (1.0, 0.9, 1.4), "clump_px": 0.55, "colour": 0.4, "seed": 7}


def halation(scene, h=HALATION):
    hal = blur(scene @ fm.LUMA, h["radius_px"] / 2.0)[..., None] * np.array(h["rgb"])
    return scene + h["strength"] * hal


def grain_post(out_srgb, lut, g=GRAIN):
    """Grain added after anti-aliasing (as the game must): negative density noise, carried to the screen
    by the film's own slope at that brightness (d display / d log exposure along the grey axis)."""
    st, f = film_grey_curve(lut)
    slope = np.gradient(f, st * math.log10(2.0))                  # d display-linear / d log10 E
    lin = fm.srgb_decode(out_srgb)
    rng = np.random.default_rng(g["seed"])
    sig_px = g["sigma48"] * 48.0 / 11.5
    out = lin.copy()
    clump = (lambda n: blur(n, g["clump_px"])) if g["clump_px"] > 0 else (lambda n: n)   # FINE style: no clumping
    norm = clump(rng.standard_normal((256, 256))).std()
    shared = clump(rng.standard_normal(lin.shape[:2])) / norm
    for c in range(3):
        # Layers are separate emulsions, but grain is seen mostly as brightness: mix a shared part.
        own = clump(rng.standard_normal(lin.shape[:2])) / norm
        n = math.sqrt(1 - g["colour"]) * shared + math.sqrt(g["colour"]) * own
        d_loge = sig_px * g["layer"][c] * n / np.array(fm.DEFAULTS["neg_gamma"])[c]
        k = np.interp(lin[..., c], f, slope)
        out[..., c] = lin[..., c] + k * d_loge
    return fm.srgb_encode(np.clip(out, 0, 1))


def film_grade(pre, fox, lut, strip, fox_contrast=0.0, timing=1.0, hal=True, grain=True, stops=None):
    """pre = Fox grade input after the bloom (stored encoding), fox = Fox LUT output."""
    v = fox_colour_only(pre, fox, strip, fox_contrast)
    scene = scene_from_display(fm.srgb_decode(v), lut)
    if stops is None:
        stops, avg = timing_stops(scene, lut, timing) if timing > 0 else (0.0, 0.0)
        print("    timing: frame log-average %.3f -> print %+.2f stops" % (avg, stops))
    scene = scene * 2.0 ** stops
    if hal:
        scene = halation(scene)
    out = fm.srgb_encode(apply_cube(lut, scene))
    return grain_post(out, lut) if grain else out


def save(path, rgb):
    Image.fromarray(np.round(np.clip(rgb, 0, 1) * 255).astype(np.uint8)).save(path)


def run_capture(cap, lut):
    img, _ = load_bgra(os.path.join(RAW, "post_%s_image.bin" % cap), 1920, 1080)
    bloom, _ = load_bgra(os.path.join(RAW, "post_%s_bloom.bin" % cap), 480, 270)
    strip, _ = load_bgra(os.path.join(RAW, "post_%s_lutstrip.bin" % cap), 256, 16)
    game, _ = load_bgra(os.path.join(RAW, "post_%s_graded.bin" % cap), 1920, 1080)
    fox, pre = fox_grade(img, bloom, strip)
    err = np.abs(fox - game) * 255
    print("%s: Fox grade re-run vs game output: mean %.2f / max %.0f (8-bit levels)" % (cap, err.mean(), err.max()))
    film = film_grade(pre, fox, lut, strip)
    os.makedirs(OUT, exist_ok=True)
    save(os.path.join(OUT, "%s_fox.png" % cap), game)
    save(os.path.join(OUT, "%s_film.png" % cap), film)
    ab = np.concatenate([game[::2, ::2], film[::2, ::2]], 1)
    save(os.path.join(OUT, "%s_ab.png" % cap), ab)
    # 1:1 crop of the centre (grain / halation are only judged at full size).
    cy, cx = 540, 960
    crop = np.concatenate([game[cy - 240:cy + 240, cx - 400:cx + 400], film[cy - 240:cy + 240, cx - 400:cx + 400]], 1)
    save(os.path.join(OUT, "%s_crop.png" % cap), crop)
    lum = lambda x: (fm.srgb_decode(x) @ fm.LUMA)
    print("    mean display luminance fox %.3f film %.3f" % (lum(game).mean(), lum(film).mean()))
    return game, film


# --- chart sheet (no game data) ---------------------------------------------------------------

# ColorChecker Classic, sRGB 8-bit (BabelColor averages, D65), used as scene reflectances.
CHECKER = [(115, 82, 68), (194, 150, 130), (98, 122, 157), (87, 108, 67), (133, 128, 177), (103, 189, 170),
           (214, 126, 44), (80, 91, 166), (193, 90, 99), (94, 60, 108), (157, 188, 64), (224, 163, 46),
           (56, 61, 150), (70, 148, 73), (175, 54, 60), (231, 199, 31), (187, 86, 149), (8, 133, 161),
           (243, 243, 242), (200, 200, 200), (160, 160, 160), (122, 122, 121), (85, 85, 85), (52, 52, 52)]


def chart(lut):
    refl = fm.srgb_decode(np.array(CHECKER, float) / 255.0)
    # Light the chart so its 18 % grey patch (index 21 ~0.19) sits at scene grey.
    scene = refl * (fm.GREY / refl[21].mean())
    rows = []
    for stops in (-2, 0, 2):
        sc = scene * 2.0 ** stops
        game = fm.srgb_encode(np.minimum(_tpp(sc), 1))
        film = fm.srgb_encode(apply_cube(lut, sc))
        rows.append((stops, game, film))
    W, P = 6 * 60, 60
    im = Image.new("RGB", (2 * W + 30, 3 * (4 * P + 30) + 300), (40, 40, 40))
    d = ImageDraw.Draw(im)
    for r, (stops, game, film) in enumerate(rows):
        y0 = r * (4 * P + 30) + 20
        d.text((5, y0 - 15), "exposure %+d stops   left: game curve (TppTonemap)   right: film" % stops, fill=(220, 220, 220))
        for k in range(24):
            x, y = (k % 6) * P, y0 + (k // 6) * P
            d.rectangle([x, y, x + P - 4, y + P - 4], fill=tuple(int(v) for v in np.round(game[k] * 255)))
            d.rectangle([W + 30 + x, y, W + 30 + x + P - 4, y + P - 4], fill=tuple(int(v) for v in np.round(film[k] * 255)))
    # Tone curves: scene stops -> display sRGB
    y0 = 3 * (4 * P + 30) + 20
    gw, gh = 2 * W, 260
    d.rectangle([10, y0, 10 + gw, y0 + gh], outline=(120, 120, 120))
    s = np.linspace(-8, 7, 300)
    x = fm.GREY * 2.0 ** s
    curves = {(160, 160, 160): fm.srgb_encode(np.minimum(_tpp(x), 1)),
              (230, 170, 60): fm.srgb_encode(apply_cube(lut, np.repeat(x[:, None], 3, 1)))[:, 1]}
    for col, cv in curves.items():
        pts = [(10 + (si + 8) / 15 * gw, y0 + gh - c * gh) for si, c in zip(s, cv)]
        d.line(pts, fill=col, width=2)
    for st in range(-8, 8, 2):
        xx = 10 + (st + 8) / 15 * gw
        d.line([(xx, y0 + gh), (xx, y0 + gh + 5)], fill=(150, 150, 150))
        d.text((xx - 6, y0 + gh + 7), "%+d" % st, fill=(180, 180, 180))
    d.text((15, y0 + 5), "grey = game tone curve, orange = film (stops vs display sRGB)", fill=(220, 220, 220))
    os.makedirs(OUT, exist_ok=True)
    im.save(os.path.join(OUT, "chart.png"))


def _tpp(x, a=4.9, t=0.60, b=0.45):
    return np.where(x <= t, x, t + b - 1.0 / (a * (np.maximum(x, t) - t + b)))


def main():
    caps = sys.argv[1:] or sorted({f[5:-10] for f in os.listdir(RAW) if f.startswith("post_") and f.endswith("_image.bin")})
    lut = fm.build_lut(n=LUT_N)
    # LUT resolution check against the direct model on random scene colours.
    rng = np.random.default_rng(1)
    x = fm.GREY * 2.0 ** rng.uniform(-7, 5, (4000, 3))
    direct = fm.srgb_encode(fm.Film().display(np.log10(x)))
    via = fm.srgb_encode(apply_cube(lut, x))
    print("LUT %d^3 vs direct model: mean %.2f / max %.1f (8-bit levels)" % (LUT_N, np.abs(direct - via).mean() * 255, np.abs(direct - via).max() * 255))
    chart(lut)
    for c in caps:
        run_capture(c, lut)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
