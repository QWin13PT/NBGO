"""ADR-0073: one filter system. Every filter = scene light in -> a look (LMT, baked 3D table) -> a shared display step.

Reference maths for the plugin's filter pass (S2 ports this to HLSL; the tables come from `bake`). Inputs are the grade's
own inputs, saved in game by the automatic run (mgsvcs_filterdump.h, S0) or the older SDR dumps in analysis/raw.

  python -I tools/filter_system.py bake         -> src/shaders/filters/<name>.lut (the plugin's tables)
  python -I tools/filter_system.py preview      -> captures/results/filters/*.png (gitignored: game frames)

Stages (ADR-0073 decision):
  1. scene light L (linear sRGB): HDR dumps hold it (sRGB-encoded); SDR dumps get the game's tone curve undone. Bloom is
     added as the light the game's screen blend adds. Fox's per-scene LUT colour moves are kept per filter (80s), never
     its S-curve.
  2. exposure: the frame average keeps the brightness the game gives it under this filter's display curve (night stays
     night), plus the filter's bias in stops.
  3. look (LMT): x = L / avg^k (k = 1: relative to the frame, so shade is judged against the frame); a 33^3 table on
     log2(x / 0.18) in -10..+6 stops, output = graded light in the display's working space, stored as log2(y / 0.18).
  4. display: per channel curve in the display's working space; SDR clipped at paper white, HDR continued past the
     knee (D = 0.5 paper white) by the same slope into a soft roll-off to the display's peak.
  5. intensity: game and filter pictures mixed in Oklab.
"""

from __future__ import annotations

import math
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import film_model as fm  # noqa: E402
import film_preview as fp  # noqa: E402

GREY = 0.18
LUMA = fm.LUMA
LUT_N = 33
LUT_MIN = -10.0
LUT_MAX = 6.0
RAW = os.path.join(ROOT, "analysis", "raw")
S0 = os.path.join(ROOT, "captures", "recon", "filter_s0")
OUT = os.path.join(ROOT, "captures", "results", "filters")
BAKE = os.path.join(ROOT, "src", "shaders", "filters")
HDR_PEAK = 1000.0 / 203.0          # display peak in paper whites (1000 nits over 203 nits)
INTENSITY = {"LOW": 0.4, "MEDIUM": 0.7, "HIGH": 1.0}

# --- colour spaces ------------------------------------------------------------------------------------------------------

def _xyz(x, y):
    return np.array([x / y, 1.0, (1.0 - x - y) / y])


def rgb_to_xyz(prims, white):
    p = np.stack([_xyz(*c) for c in prims], 1)
    return p * np.linalg.solve(p, _xyz(*white))


D65 = (0.3127, 0.3290)
D60 = (0.32168, 0.33767)
SRGB_XYZ = rgb_to_xyz(((0.64, 0.33), (0.30, 0.60), (0.15, 0.06)), D65)
AP0_XYZ = rgb_to_xyz(((0.7347, 0.2653), (0.0, 1.0), (0.0001, -0.0770)), D60)
AP1_XYZ = rgb_to_xyz(((0.713, 0.293), (0.165, 0.830), (0.128, 0.044)), D60)
_CAT = fm.bradford(_xyz(*D65), _xyz(*D60))
SRGB_TO_AP1 = np.linalg.inv(AP1_XYZ) @ _CAT @ SRGB_XYZ
AP1_TO_SRGB = np.linalg.inv(SRGB_TO_AP1)
AP1_TO_AP0 = np.linalg.inv(AP0_XYZ) @ AP1_XYZ
AP0_TO_AP1 = np.linalg.inv(AP1_TO_AP0)
AP1_Y = AP1_XYZ[1]

_OK1 = np.array([[0.4122214708, 0.5363325363, 0.0514459929], [0.2119034982, 0.6806995451, 0.1073969566],
                 [0.0883024619, 0.2817188376, 0.6299787005]])
_OK2 = np.array([[0.2104542553, 0.7936177850, -0.0040720468], [1.9779984951, -2.4285922050, 0.4505937099],
                 [0.0259040371, 0.7827717662, -0.8086757660]])


def oklab(lin):
    return np.cbrt(lin @ _OK1.T) @ _OK2.T


def oklab_inv(lab):
    return (lab @ np.linalg.inv(_OK2).T) ** 3 @ np.linalg.inv(_OK1).T


def enc(x):
    return fm.srgb_encode(x)


def dec(v):
    return fm.srgb_decode(np.clip(v, 0.0, None))


def tpp(x, a=4.9, t=0.60, b=0.45):
    x = np.asarray(x, dtype=np.float64)
    return np.where(x <= t, x, t + b - 1.0 / (a * (np.maximum(x, t) - t + b)))


def tpp_inv(y, a=4.9, t=0.60, b=0.45):
    return fm.tpp_tonemap_inverse(np.asarray(y, dtype=np.float64), a, t, b)


# --- inputs -------------------------------------------------------------------------------------------------------------

_SIZES = {1920 * 1080: (1920, 1080), 2560 * 1440: (2560, 1440), 480 * 270: (480, 270), 640 * 360: (640, 360),
          3840 * 2160: (3840, 2160), 960 * 540: (960, 540), 256 * 16: (256, 16)}


def _load8(path):
    n = os.path.getsize(path) // 4
    w, h = _SIZES[n]
    a = np.fromfile(path, np.uint8).reshape(h, w, 4).astype(np.float64) / 255.0
    return a[..., [2, 1, 0]]


class Frame:
    """The grade's inputs for one frame: L (scene light incl. bloom, linear sRGB), c (Fox's LUT input after the bloom),
    strip (Fox's LUT), curve (a, T, b), avg (the frame's average scene light), game (the game's own SDR picture)."""

    def __init__(self, name, L0, bloom, strip, curve=(4.9, 0.6, 0.45), graded=None):
        self.name = name
        self.strip = strip
        self.curve = curve
        a, t, b = curve
        h, w = L0.shape[:2]
        c0 = enc(np.clip(tpp(L0, a, t, b), 0, 1))
        yy, xx = np.mgrid[0:h, 0:w]
        bl = np.minimum(fp.bilinear(dec(bloom), (xx + 0.5) / w + 2.0 / w, (yy + 0.5) / h + 2.0 / h), 0.5)
        sq = c0 * c0
        c = np.clip(sq + bl - sq * bl, 0, 1)
        self.c = c / np.sqrt(np.maximum(c, 1.0 / 512.0))
        # bloom as scene light: what the screen blend added, through the game's curve undone (capped below its top)
        top = t + b - 1e-3 * b
        add = tpp_inv(np.minimum(dec(self.c), top), a, t, b) - tpp_inv(np.minimum(dec(c0), top), a, t, b)
        self.L = L0 + np.maximum(add, 0.0)
        self.game = graded if graded is not None else fp.sample_strip(strip, self.c)
        y = np.maximum(self.L @ LUMA, 1e-5)
        sub = y[:: max(1, h // 48), :: max(1, w // 64)]     # as the film meter: a 64 x 48 grid, log-average
        self.avg = float(2.0 ** np.clip(np.log2(sub), -16, 6).mean())

    @staticmethod
    def sdr(cap, step=1):
        img = _load8(os.path.join(RAW, "post_%s_image.bin" % cap))[::step, ::step]
        bloom = _load8(os.path.join(RAW, "post_%s_bloom.bin" % cap))
        strip = _load8(os.path.join(RAW, "post_%s_lutstrip.bin" % cap))
        graded = _load8(os.path.join(RAW, "post_%s_graded.bin" % cap))[::step, ::step]
        # the 8-bit image holds TppTonemap(light), sRGB-encoded: undone on the brightest channel, the others keep their
        # ratio to it (per channel, a pale tint near white would come back as a strong scene colour)
        lin = dec(img)
        m = np.maximum(lin.max(-1, keepdims=True), 1e-6)
        L0 = lin * (tpp_inv(np.minimum(m, 0.6 + 0.45 - 4.5e-4)) / m)
        return Frame(cap, L0, bloom, strip, graded=graded)

    @staticmethod
    def hdr(folder, step=1):
        d = os.path.join(S0, folder)
        rows = {}
        for line in open(os.path.join(d, "grade_inputs.txt")):
            p = line.split()
            rows[p[0]] = p
        w, h = int(rows["image"][1]), int(rows["image"][2])
        img = np.fromfile(os.path.join(d, "grade_image.bin"), np.float16).reshape(h, w, 4)[::step, ::step, :3]
        img = img.astype(np.float64)
        bloom = _load8(os.path.join(d, "grade_bloom.bin"))
        strip = _load8(os.path.join(d, "grade_lutstrip.bin"))
        cv = np.fromfile(os.path.join(d, "grade_curve.bin"), np.float32)
        L0 = dec(img)   # the add-on's scene light, sRGB-encoded (above 1 where brighter than paper white)
        if cv[3] > 0:
            L0 = L0 * float(cv[3])   # the eye factor, as the grade copy applies it
        return Frame(folder, L0, bloom, strip, curve=(float(cv[0]), float(cv[1]), float(cv[2])))


# --- display curves -----------------------------------------------------------------------------------------------------
# A display maps graded light (in its working space) to display light, 1 = paper white. Per channel. `sdr` is the curve
# itself, `hdr` the same curve below the knee and a continuation above it.

class Display:
    space = "srgb"          # working space of the look's output and of the per-channel curve

    def curve(self, x, frame):
        raise NotImplementedError

    def to_srgb(self, d):
        return d

    def grey_table(self, frame):
        st = np.linspace(LUT_MIN - 4, LUT_MAX + 4, 1201)
        x = GREY * 2.0 ** st
        y = self.curve(np.repeat(x[:, None], 3, 1), frame) @ np.array([1 / 3, 1 / 3, 1 / 3])
        return st, np.maximum.accumulate(y + np.arange(len(y)) * 1e-10)

    def sdr(self, x, frame):
        return np.clip(self.to_srgb(self.curve(x, frame)), 0, 1)

    def hdr(self, x, frame, peak=HDR_PEAK):
        st, y = self.grey_table(frame)
        knee = 0.5
        sk = float(np.interp(knee, y, st))
        i = np.searchsorted(st, sk)
        slope = (math.log2(y[min(i + 4, len(y) - 1)]) - math.log2(y[max(i - 4, 0)])) / (st[min(i + 4, len(st) - 1)] - st[max(i - 4, 0)])
        d = self.curve(x, frame)
        u = np.log2(np.maximum(x, 1e-12) / GREY)
        lin = math.log2(knee) + slope * (u - sk)                     # the curve's own slope at the knee, continued
        lp = math.log2(peak)
        # soft roll-off into the peak (log domain): equal to `lin` near the knee, -> peak far above
        k = lp - math.log2(knee)
        roll = math.log2(knee) + k * np.tanh(np.maximum(lin - math.log2(knee), 0.0) / k)
        above = u > sk
        out = np.where(above, 2.0 ** roll, d)
        return np.maximum(self.to_srgb(out), 0.0)


class GameDisplay(Display):
    """The game as shown: TppTonemap, then Fox's per-scene LUT grey axis per channel (its contrast, not its tint).
    HDR: the add-on's own form for every HDR grade (the grade copy's MGSVCS_HDR path, RenoDX UpgradeToneMap): the light
    the game's curve took, given back on the graded luminance."""

    def curve(self, x, frame):
        a, t, b = frame.curve
        v = enc(np.clip(tpp(x, a, t, b), 0, 1))
        out = np.empty_like(v)
        for ch in range(3):
            g = fp.sample_strip(frame.strip, np.repeat(v[..., ch:ch + 1], 3, -1))
            out[..., ch] = g @ np.array([0.299, 0.587, 0.114])
        return dec(out)

    def hdr(self, x, frame, peak=HDR_PEAK):
        sdr = self.sdr(x, frame)
        a, t, b = frame.curve
        taken = np.maximum(x @ LUMA - np.clip(tpp(x, a, t, b), 0, 1) @ LUMA, 0.0)
        gl = sdr @ LUMA
        return sdr * np.where(gl > 0, (gl + taken) / np.maximum(gl, 1e-9), 0.0)[..., None]


class PrintDisplay(Display):
    """Kodak 2383 print (the 80s film model's grey axis), per channel."""

    def __init__(self):
        self.lut = fm.build_lut(n=65)
        st = np.linspace(-10, 8, 721)
        f = fp.apply_cube(self.lut, np.repeat((GREY * 2.0 ** st)[:, None], 3, 1)) @ LUMA
        self.st, self.f = st, np.maximum.accumulate(f + np.arange(len(f)) * 1e-9)

    def curve(self, x, frame):
        return np.interp(np.log2(np.maximum(x, 1e-12) / GREY), self.st, self.f)

    def inverse(self, d):
        return GREY * 2.0 ** np.interp(np.minimum(d, self.f[-1]), self.f, self.st)


# UE5 Filmic (TonemapCommon.ush FilmToneMap, defaults: slope 0.88, toe 0.55, shoulder 0.26, black clip 0, white clip 0.04),
# in ACEScg (AP1). Blue correction 0.6 (PostProcessCombineLUTs: corrected before, uncorrected after the curve).
UE_FILM = {"slope": 0.88, "toe": 0.55, "shoulder": 0.26, "black": 0.0, "white": 0.04}
UE_BLUE = 0.6
_BLUE = np.array([[0.9404372683, -0.0183068787, 0.0778696104], [0.0083786969, 0.8286599939, 0.1629613092],
                  [0.0005471261, -0.0008833746, 1.0003362486]])
BLUE_AP1 = AP0_TO_AP1 @ _BLUE @ AP1_TO_AP0
BLUE_INV_AP1 = np.linalg.inv(BLUE_AP1)


def ue_film_curve(x, p=UE_FILM):
    s, toe, sh, bc, wc = p["slope"], p["toe"], p["shoulder"], p["black"], p["white"]
    toe_scale = 1 + bc - toe
    sh_scale = 1 + wc - sh
    in_m, out_m = 0.18, 0.18
    if toe > 0.8:
        toe_m = (1 - toe - out_m) / s + math.log10(in_m)
    else:
        bt = (out_m + bc) / toe_scale - 1
        toe_m = math.log10(in_m) - 0.5 * math.log((1 + bt) / (1 - bt)) * (toe_scale / s)
    straight_m = (1 - toe) / s - toe_m
    sh_m = sh / s - straight_m
    lc = np.log10(np.maximum(x, 1e-10))
    straight = s * (lc + straight_m)
    toe_c = -bc + (2 * toe_scale) / (1 + np.exp((-2 * s / toe_scale) * (lc - toe_m)))
    sh_c = (1 + wc) - (2 * sh_scale) / (1 + np.exp((2 * s / sh_scale) * (lc - sh_m)))
    toe_c = np.where(lc < toe_m, toe_c, straight)
    sh_c = np.where(lc > sh_m, sh_c, straight)
    t = np.clip((lc - toe_m) / (sh_m - toe_m), 0, 1)
    if sh_m < toe_m:
        t = 1 - t
    t = (3 - 2 * t) * t * t
    return toe_c + (sh_c - toe_c) * t


class UeFilmicDisplay(Display):
    space = "ap1"

    def curve(self, x, frame):
        y = ue_film_curve(x)
        lum = (y @ AP1_Y)[..., None]
        return np.maximum(lum + (y - lum) * 0.93, 0.0)       # UE's post-desaturation

    def to_srgb(self, d):
        d = d + UE_BLUE * (d @ BLUE_INV_AP1.T - d)
        return np.maximum(d @ AP1_TO_SRGB.T, 0.0)

    def grey_table(self, frame):
        st = np.linspace(LUT_MIN - 4, LUT_MAX + 4, 1201)
        y = ue_film_curve(GREY * 2.0 ** st)
        return st, np.maximum.accumulate(y + np.arange(len(y)) * 1e-10)


# --- looks (LMTs) -------------------------------------------------------------------------------------------------------
# A look takes x = scene light / (avg / 0.18)^k (linear sRGB) and returns graded light in its display's working space.

class Look:
    name = "none"
    k = 1.0
    bias = 0.0               # exposure bias, stops
    fox_colour = False       # keep Fox's per-scene LUT colour moves
    display: Display = None

    def lmt(self, x):
        return x

    def night_stops(self, x):
        """Stops of the look's output that are a daylight move (am. 3): stored in the table's alpha; the display step takes
        them back out as the frame average falls to night (day_weight), so a night frame keeps its shadows."""
        return np.zeros(x.shape[:-1])


def day_weight(avg):
    """1 for a daylight frame average, 0 at night (log2 average: night ~ -5.8, twilight ~ -4.6, day ~ -2)."""
    return float(smooth(-5.5, -3.0, math.log2(max(avg, 1e-6))))


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def hsv_hue(lin):
    mx = lin.max(-1)
    mn = lin.min(-1)
    d = np.maximum(mx - mn, 1e-9)
    r, g, b = lin[..., 0], lin[..., 1], lin[..., 2]
    h = np.where(mx == r, 60.0 * (g - b) / d, np.where(mx == g, 60.0 * ((b - r) / d + 2.0), 60.0 * ((r - g) / d + 4.0)))
    return np.mod(h, 360.0)


class E3Look(Look):
    """The June 2013 demo (ADR-0073 am. 2, fitted by tools/filter_fit.py e3). The game's per-scene contrast without its tint (GameDisplay), a cooler
    white balance, more colour, a polarizer on bright pale blue (sky), the release's yellow light tamed (hue band of
    sand / dry grass / sunlight; skin, fire, foliage keep theirs), and the demo's tone: highlights about a stop lower,
    mid-tones and shade kept (the old filter's deep-shade darkening is gone: it crushed shade under the new lighting)."""
    name = "e3_2013"
    k = 1.0
    # fitted 2026-10-28 (tools/filter_fit.py e3): the demo frame's statistics at the horse spot, G1 on every frame; the
    # polarizer then eased by eye (fit 2.1 / 0.7 = an electric sky: the demo frame holds more sky, so the frame-wide
    # saturation statistic over-drives ours; demo distance 0.090 -> 0.140, today's filter 0.238)
    # am. 3 (human 2026-10-29: "look at the shadows and the sky mostly"): refitted by region (sky, hills, cast shadow,
    # sunlit ground) against the demo frame at the capture with the same composition (dof_cut_frame6242)
    # am. 4 (human: "Still doesnt look right"): refitted on the NEW lighting's horse-spot frames (regions by content;
    # the am. 3 fit was on a capture from before the new lighting and overshot under it: cobalt sky, bleached rock)
    # (+ the 11:27 horse-spot frame, another sun angle, added 2026-10-29 afternoon)
    P = {"wb_r": 0.876, "wb_b": 0.95, "sat": 1.321, "pol_sat": 1.0, "pol_dark": 0.608, "warm_desat": 0.7,
         "mid": -0.199, "high": 0.3, "shade": -0.283, "pol_lo": -1.0, "pol_hi": 1.0, "band_stops": -0.213,
         "band_desat": 0.495, "band_lo": -6.0}

    def __init__(self, **kw):
        self.P = dict(self.P, **kw)
        self.display = GameDisplay()

    def _band(self, x):
        u = np.log2(np.maximum(x @ LUMA, 1e-12) / GREY)
        return (1.0 - smooth(-3.0, -0.5, u)) * smooth(self.P["band_lo"], self.P["band_lo"] + 2.5, u)

    def _tone_stops(self, x):
        """The demo's tone, in stops relative to the frame average: shade / mid-tones / highlights, plus the cast-shadow
        band (darker, fading out toward the deepest blacks so their detail stays)."""
        p = self.P
        u = np.log2(np.maximum(x @ LUMA, 1e-12) / GREY)
        w_sh = 1.0 - smooth(-4.0, -1.5, u)
        w_hi = smooth(0.0, 2.5, u)
        return p["shade"] * w_sh + p["mid"] * (1.0 - w_sh - w_hi) + p["high"] * w_hi + p["band_stops"] * self._band(x)

    def night_stops(self, x):
        # the whole tone is a daylight move (the demo is a daylight frame): at night only the colour moves stay
        return self._tone_stops(x)

    def lmt(self, x):
        p = self.P
        lin = x * np.array([p["wb_r"], 1.0, p["wb_b"]])
        lum = lin @ LUMA
        # tone (x is already relative to the frame average); a daylight move: night_stops hands it to the display step,
        # which takes it back out at night (am. 3)
        band = self._band(x)
        lin = lin * (2.0 ** self._tone_stops(x))[..., None]
        lum = lin @ LUMA
        # polarizer: bright, pale blue-cyan (sky) gains saturation, loses brightness; the brightness window keeps the
        # distant hills (pale blue too, but darker) out of it
        bright = smooth(p["pol_lo"], p["pol_hi"], np.log2(np.maximum(lum, 1e-12) / GREY))
        w = np.clip((lin[..., 2] - lin[..., 0]) / np.maximum(lin[..., 2], 1e-6) * 3.0, 0, 1) * bright
        ratio = (lin[..., 0] - lin[..., 2]) / np.maximum(lin[..., 0], 1e-6)
        warm = np.clip(ratio * 2.0, 0, 1) * (1.0 - smooth(0.85, 0.97, ratio))
        warm = warm * smooth(20.0, 27.0, hsv_hue(lin)) * (1.0 - smooth(50.0, 65.0, hsv_hue(lin)))
        sat = (p["sat"] + (p["pol_sat"] - 1.0) * w) * (1.0 - np.minimum(p["warm_desat"] * warm, 0.95))
        sat = sat * (1.0 - p["band_desat"] * band)
        lin = lum[..., None] + (lin - lum[..., None]) * sat[..., None]
        lin = lin * (1.0 - p["pol_dark"] * w)[..., None]
        return np.maximum(lin, 1e-9)


class Film80Look(Look):
    """The 80s movie print (ADR-0047): the film model's output carried back through the print's own grey curve, so the
    shared display step (PrintDisplay) gives the print exactly in SDR and continues it in HDR."""
    name = "80s_movie"
    k = 0.0
    fox_colour = True

    def __init__(self):
        self.display = PrintDisplay()

    def lmt(self, x):
        d = fp.apply_cube(self.display.lut, np.maximum(x, 1e-12))
        return np.maximum(self.display.inverse(np.clip(d, 0, None)), 1e-9)


def ue_color_correct(c, sat, con, gam, gain, off):
    """UE's ColorCorrect (ACEScg): saturation, contrast around 0.18, gamma, gain, offset; each an RGB triple."""
    luma = (c @ AP1_Y)[..., None]
    c = np.maximum(luma + (c - luma) * sat, 0.0)
    c = (c / 0.18) ** con * 0.18
    c = c ** (1.0 / gam)
    return c * gain + off


def rrt_sweeteners(ap0):
    """ACES RRT glow + red modifier, as UE's FilmToneMap runs them (AP0)."""
    r, g, b = ap0[..., 0], ap0[..., 1], ap0[..., 2]
    mx = np.maximum(ap0.max(-1), 1e-10)
    mn = np.maximum(ap0.min(-1), 1e-10)
    sat = (mx - mn) / np.maximum(mx, 1e-2)
    chroma = np.sqrt(np.maximum(b * (b - g) + g * (g - r) + r * (r - b), 0.0))
    yc = (b + g + r + 1.75 * chroma) / 3.0
    xs = (sat - 0.4) / 0.2
    t = np.maximum(1 - np.abs(xs / 2), 0)
    s = (1 + np.sign(xs) * (1 - t * t)) / 2
    gain = 0.05 * s
    glow = np.where(yc <= 2 / 3 * 0.08, gain, np.where(yc >= 2 * 0.08, 0.0, gain * (0.08 / np.maximum(yc, 1e-10) - 0.5)))
    ap0 = ap0 * (1 + glow)[..., None]
    r, g, b = ap0[..., 0], ap0[..., 1], ap0[..., 2]
    hue = np.degrees(np.arctan2(math.sqrt(3) * (g - b), 2 * r - g - b))
    hue = np.where((r == g) & (g == b), 0.0, np.mod(hue, 360.0))
    ch = np.where(hue > 180, hue - 360, hue)
    hw = smooth(0, 1, 1 - np.abs(2 * ch / 135.0)) ** 2
    out = ap0.copy()
    out[..., 0] = r + hw * sat * (0.03 - r) * (1 - 0.82)
    return out


class DeltaLook(Look):
    """MGS Delta (Normal filter): UE5's grading chain, as the engine runs it before its Filmic curve
    (PostProcessCombineLUTs): ColorCorrect per shadows / midtones / highlights in ACEScg (shadows max 0.09, highlights
    min 0.5, UE's defaults), blue correction, the RRT glow and red modifier, pre-desaturation 0.96. The settings are fitted
    by content to Delta frames (captures/reference/mgs_delta, ADR-0073 am. 2): low chroma, olive-grey green, neutral shade.
    Not modelled: UE's Expand Gamut (acts on saturated colours only) and Delta's lens extras (bloom haze, grain)."""
    name = "mgs_delta"
    k = 1.0
    # fitted 2026-10-29 (tools/filter_fit.py delta, am. 5): colour of the Delta frames by thirds with the shade aimed at a
    # cool blue-grey (human: "the shadows seem to have a blueish tone"), blue things kept muted (Oklab C 0.019), G1 on
    # every frame. Separate shadows / midtones / highlights gains, as UE's ColorCorrect: blue shade, warm sunlit.
    P = {"sat": 0.587, "sat_sh": 1.081, "sat_hi": 1.091, "con": 1.0, "gain_sh": (0.9, 1.0, 1.174),
         "gain_mid": (0.958, 1.0, 0.994), "gain_hi": (0.991, 1.0, 0.943), "gamma": 1.0, "sh_gamma": 1.173, "bias": 0.082,
         "fire_keep": 0.8}

    def __init__(self, **kw):
        self.P = dict(self.P, **kw)
        self.bias = self.P["bias"]
        self.display = UeFilmicDisplay()

    def lmt(self, x):
        p = self.P
        c = np.maximum(x, 0.0) @ SRGB_TO_AP1.T
        luma = (c @ AP1_Y)
        one = np.ones(3)
        def cc(sat, gain, gamma=1.0):
            return ue_color_correct(c, sat * p["sat"] * one, p["con"] * one, p["gamma"] * gamma * one, np.array(gain), 0.0)
        sh = cc(p["sat_sh"], p["gain_sh"], p["sh_gamma"])
        mid = cc(1.0, p["gain_mid"])
        hi = cc(p["sat_hi"], p["gain_hi"])
        w_sh = (1 - smooth(0.0, 0.09, luma))[..., None]
        w_hi = smooth(0.5, 1.0, luma)[..., None]
        graded = sh * w_sh + hi * w_hi + mid * (1 - w_sh - w_hi)
        # fire and lamps keep their colour: strongly saturated warm light (red well over blue) is left out of the muted
        # grade (the Delta frames hold no fire to fit; Delta's own firelight and flares stay orange)
        xs = np.maximum(x, 0.0)
        ratio = (xs[..., 0] - xs[..., 2]) / np.maximum(xs[..., 0], 1e-9)
        fire = (smooth(0.55, 0.85, ratio) * smooth(-1.0, 1.0, np.log2(np.maximum(xs @ LUMA, 1e-12) / GREY)))[..., None]
        c = graded + (c - graded) * fire * p["fire_keep"]
        c = c + UE_BLUE * (c @ BLUE_AP1.T - c)
        ap0 = rrt_sweeteners(c @ AP1_TO_AP0.T)
        c = np.maximum(ap0 @ AP0_TO_AP1.T, 0.0)
        lum = (c @ AP1_Y)[..., None]
        return np.maximum(lum + (c - lum) * 0.96, 1e-9)


# --- the chain ----------------------------------------------------------------------------------------------------------

def exposure_stops(look, frame):
    """The frame average keeps the brightness the game's tone curve gives it (as the 80s print's lab timing, ADR-0047),
    under this look's display (grey axis), plus bias."""
    if isinstance(look.display, GameDisplay):
        return look.bias
    st, y = look.display.grey_table(frame)
    have = math.log2(frame.avg / GREY)
    target = float(tpp(frame.avg, *frame.curve))
    need = float(np.interp(min(target, y[-1]), y, st))
    return float(np.clip(need - have, -3.0, 3.0)) + look.bias


def scene_in(look, frame):
    L = frame.L
    if look.fox_colour:
        fox = fp.sample_strip(frame.strip, frame.c)
        v = fp.fox_colour_only(frame.c, fox, frame.strip, 0.0)
        r = dec(v) / np.maximum(dec(frame.c), 1e-6)
        L = L * np.clip(r, 0.0, 4.0)
    return L


def grade(look, frame, hdr=False, lut=None):
    """The filter's picture: display light (SDR 0..1, HDR in paper whites), linear sRGB."""
    L = scene_in(look, frame) * 2.0 ** exposure_stops(look, frame)
    norm = (frame.avg / GREY) ** look.k
    x = L / norm
    if lut is not None:
        y, night = apply_lut(lut, x)
    else:
        y, night = look.lmt(x), look.night_stops(x)
    y = y * (2.0 ** (-night * (1.0 - day_weight(frame.avg))))[..., None] * norm
    return look.display.hdr(y, frame) if hdr else look.display.sdr(y, frame)


def game_picture(frame, hdr=False):
    """The game's own picture: SDR = Fox's grade; HDR = the add-on's form (the grade, plus the light the curve took)."""
    sdr = dec(frame.game)
    if not hdr:
        return sdr
    a, t, b = frame.curve
    toned = np.clip(tpp(frame.L, a, t, b), 0, 1)
    taken = np.maximum(frame.L @ LUMA - toned @ LUMA, 0.0)
    gl = sdr @ LUMA
    return sdr * np.where(gl > 0, (gl + taken) / np.maximum(gl, 1e-9), 0.0)[..., None]


def mix(game, filt, a):
    """Intensity: Oklab mix of the game's and the filter's display light."""
    return np.maximum(oklab_inv(oklab(np.maximum(game, 0)) * (1 - a) + oklab(np.maximum(filt, 0)) * a), 0.0)


# --- bake ---------------------------------------------------------------------------------------------------------------

def bake(look, n=LUT_N):
    st = np.linspace(LUT_MIN, LUT_MAX, n)
    x = GREY * 2.0 ** st
    b, g, r = np.meshgrid(x, x, x, indexing="ij")          # [b][g][r]: a D3D 3D texture's z, y, x
    xs = np.stack([r, g, b], -1)
    y = np.log2(np.maximum(look.lmt(xs), 1e-12) / GREY)
    return np.concatenate([y, look.night_stops(xs)[..., None]], -1).astype(np.float32)   # alpha: the daylight-only stops


def apply_lut(lut, x):
    n = lut.shape[0]
    f = (np.clip(np.log2(np.maximum(x, 1e-12) / GREY), LUT_MIN, LUT_MAX) - LUT_MIN) / (LUT_MAX - LUT_MIN) * (n - 1)
    i0 = np.minimum(np.floor(f).astype(int), n - 2)
    t = f - i0
    out = 0
    for db in (0, 1):
        wb = t[..., 2] if db else 1 - t[..., 2]
        for dg in (0, 1):
            wg = t[..., 1] if dg else 1 - t[..., 1]
            for dr in (0, 1):
                wr = t[..., 0] if dr else 1 - t[..., 0]
                out = out + (wr * wg * wb)[..., None] * lut[i0[..., 2] + db, i0[..., 1] + dg, i0[..., 0] + dr]
    return GREY * 2.0 ** out[..., :3], out[..., 3]


DISPLAY_ID = {GameDisplay: 0, PrintDisplay: 1, UeFilmicDisplay: 2}


def write_lut(look, path):
    """NBGOLUT1: magic, n, k, display id, fox colour, bias, min/max stops, then n^3 x RGBA half floats ([b][g][r],
    rgb = log2(y / 0.18) in the display's working space, a = the stops of it that are a daylight move, am. 3)."""
    t = bake(look)
    n = t.shape[0]
    rgba = t.astype(np.float16)
    with open(path, "wb") as f:
        f.write(b"NBGOLUT1")
        f.write(struct.pack("<iiiifff", n, int(look.k), DISPLAY_ID[type(look.display)], int(look.fox_colour),
                            look.bias, LUT_MIN, LUT_MAX))
        f.write(rgba.tobytes())
    return t


LOOKS = {"e3_2013": E3Look, "80s_movie": Film80Look, "mgs_delta": DeltaLook}


def save_png(path, lin):
    from PIL import Image
    Image.fromarray(np.round(enc(np.clip(lin, 0, 1)) * 255).astype(np.uint8)).save(path)


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "bake"
    if cmd == "bake":
        os.makedirs(BAKE, exist_ok=True)
        for name, cls in LOOKS.items():
            write_lut(cls(), os.path.join(BAKE, name + ".lut"))
            print("baked", os.path.join(BAKE, name + ".lut"))


if __name__ == "__main__":
    main()
