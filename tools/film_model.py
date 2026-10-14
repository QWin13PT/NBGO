"""Film look reference model ("80s movie filter", ADR-0047): negative -> print -> projection, in numpy.

This is the offline reference. The in-game version bakes the same maths into a 3D LUT; the GPU build
must match this file (same pattern as the river / cloud reference tests).

Chain (Genesis / Filmbox style: one physical chain, scene light in, projected print out):
  1. Scene-linear RGB (game, Rec.709 primaries) -> exposure of the three negative layers
     (a small spectral-overlap matrix: each layer also sees a little of its neighbours' light).
  2. Negative characteristic curves: density vs log exposure, toe -> straight line -> shoulder.
     Eastman Color Negative II 5247 (1974-1983, the stock Apocalypse Now was shot on) has no data sheet
     online, so these curves are RECONSTRUCTED from its documented traits: more contrast and less
     latitude than VISION3 (~7-8 stops between toe and shoulder), shadows that crush, saturated reds.
  3. Inter-image effect (DIR couplers): each layer's density is pushed away from the others,
     which raises saturation without changing grey (Genesis calls this "interlayer").
  4. Printing: print exposure = printer lights - negative printing density. The lights are solved so
     a scene 18 % grey lands on Kodak's Laboratory Aim Density for the print (Status A 1.09/1.06/1.03),
     the way a lab times a print. Printer points move each colour by 0.025 log exposure (Kodak's point).
  5. Print characteristic curves: MEASURED, Kodak VISION 2383 data sheet (tools/data/film).
  6. Projection: each dye's MEASURED spectral density (2383 data sheet) gives the light that passes
     the print; xenon lamp x CIE 1931 observer -> XYZ -> adapted to D65 -> display linear sRGB.

Usage as a library: build_lut(params) -> (N,N,N,3) display-linear output on a log-exposure cube.
Run directly for a self-check printout.
"""

from __future__ import annotations

import csv
import math
import os

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data", "film")

# Log-exposure cube that the 3D LUT spans, in stops relative to scene grey 0.18.
CUBE_MIN_STOPS = -9.0
CUBE_MAX_STOPS = 7.0
GREY = 0.18

# Kodak's Laboratory Aim Density for 2383 (Status A R, G, B), H-61 LAD publication.
LAD_2383 = np.array([1.09, 1.06, 1.03])
PRINTER_POINT_LOGE = 0.025

# Rec.709 / sRGB luminance weights.
LUMA = np.array([0.2126, 0.7152, 0.0722])

DEFAULTS = {
    # Camera / negative (5247 reconstruction).
    "exposure_stops": 0.0,          # camera exposure; + = denser negative, brighter print
    "flash": 0.08,                  # negative flashing: uniform pre-exposure, fraction of grey (lifts shadows;
                                    # 1970s practice, e.g. Zsigmond on McCabe & Mrs. Miller). 0 = none
    "neg_gamma": (0.60, 0.62, 0.66),  # straight-line slope of R, G, B layers (ECN-2 negatives ~0.55-0.68)
    "neg_toe_stops": -3.5,          # where the toe starts, stops below grey (VISION3 sits near -5)
    "neg_toe_sharp": 3.5,           # toe sharpness (higher = shadows fall off faster)
    "neg_shoulder_stops": 5.0,      # where the negative shoulder starts, stops above grey
    "neg_shoulder_sharp": 2.5,
    "layer_overlap": 0.07,          # spectral overlap between neighbouring layers
    "interlayer": 0.22,             # inter-image effect strength (saturation in density)
    "interlayer_red": 0.10,         # extra push on the red record (5247: punchy, saturated reds)
    "dye_crosstalk": 0.04,          # negative dye unwanted absorption left after the orange mask
    # Print.
    "printer_points": (0.0, 0.0, 0.0),  # R, G, B; + adds that light = more of its dye (cyan / magenta / yellow)
    "print_contrast": 1.0,          # 1 = Kodak 2383 as measured (scales log exposure around LAD)
    # Projection / display.
    "lamp_kelvin": 5900.0,          # xenon short-arc projector lamp, approximated by a black body
    "projection_flare": 0.004,      # stray light on the screen, fraction of white (theatres: ~0.2-1 %)
    "surround": 1.0,                # <1 lightens mid-tones a little: dark cinema -> dim room
}


def _read_csv(name):
    rows = []
    with open(os.path.join(DATA, name), newline="") as f:
        for line in f:
            if line.startswith("#"):
                continue
            rows.append(line)
    r = list(csv.reader(rows))
    head, body = r[0], np.array([[float(v) for v in row] for row in r[1:]])
    return head, body


def load_print_data():
    _, hd = _read_csv("kodak_2383_hd.csv")
    _, dyes = _read_csv("kodak_2383_dyes.csv")
    return {
        "loge": hd[:, 0],
        "d": hd[:, 1:4],              # Status A density R, G, B
        "wl": dyes[:, 0],
        "dye": dyes[:, 3:0:-1],       # columns cyan, magenta, yellow (absorb R, G, B)
    }


# --- colour science helpers -------------------------------------------------------------------

def _g(x, mu, s1, s2):
    s = np.where(x < mu, s1, s2)
    return np.exp(-0.5 * ((x - mu) / s) ** 2)


def cie1931_cmf(wl):
    """CIE 1931 2-degree observer, multi-lobe fit (Wyman, Sloan, Shirley 2013, JCGT 2(2))."""
    x = 1.056 * _g(wl, 599.8, 37.9, 31.0) + 0.362 * _g(wl, 442.0, 16.0, 26.7) - 0.065 * _g(wl, 501.1, 20.4, 26.2)
    y = 0.821 * _g(wl, 568.8, 46.9, 40.5) + 0.286 * _g(wl, 530.9, 16.3, 31.1)
    z = 1.217 * _g(wl, 437.0, 11.8, 36.0) + 0.681 * _g(wl, 459.0, 26.0, 13.8)
    return np.stack([x, y, z], -1)


def planck(wl_nm, kelvin):
    lam = wl_nm * 1e-9
    c1, c2 = 3.741771852e-16, 1.438776877e-2
    return c1 / (lam ** 5 * (np.exp(c2 / (lam * kelvin)) - 1.0))


XYZ_TO_SRGB = np.array([[3.2404542, -1.5371385, -0.4985314],
                        [-0.9692660, 1.8760108, 0.0415560],
                        [0.0556434, -0.2040259, 1.0572252]])
BRADFORD = np.array([[0.8951, 0.2664, -0.1614],
                     [-0.7502, 1.7135, 0.0367],
                     [0.0389, -0.0685, 1.0296]])
D65_XYZ = np.array([0.95047, 1.0, 1.08883])


def bradford(src_white_xyz, dst_white_xyz):
    s = BRADFORD @ src_white_xyz
    d = BRADFORD @ dst_white_xyz
    return np.linalg.inv(BRADFORD) @ np.diag(d / s) @ BRADFORD


# --- the chain ----------------------------------------------------------------------------------

def _softplus(x, k):
    return np.logaddexp(0.0, k * x) / k


class Film:
    def __init__(self, params=None):
        p = dict(DEFAULTS)
        if params:
            p.update(params)
        self.p = p
        self.data = load_print_data()
        wl = self.data["wl"]
        self.wl = wl
        self.cmf = cie1931_cmf(wl)
        lamp = planck(wl, p["lamp_kelvin"])
        self.lamp = lamp / lamp.max()
        # Print white = clear print (minimum density of each dye).
        dmin = self.data["d"].min(0)
        self.dmin = dmin
        white = self._xyz_of_amounts(dmin[None, :])[0]
        self.white_xyz = white
        self.adapt = bradford(white / white[1], D65_XYZ)
        o = p["layer_overlap"]
        m = np.array([[1 - 2 * o, 2 * o, 0.0], [o, 1 - 2 * o, o], [0.0, 2 * o, 1 - 2 * o]])
        self.sens = m / m.sum(1, keepdims=True)
        c = p["dye_crosstalk"]
        self.neg_dye = np.array([[1.0, c, c * 0.5], [c * 0.5, 1.0, c], [c * 0.25, c, 1.0]])
        # Printer lights, the way a lab times a print: start on Kodak's LAD (grey -> Status A
        # 1.09/1.06/1.03), then trim red and blue until grey projects visually neutral (green fixed).
        grey = np.full((1, 3), math.log10(GREY))
        pd_grey = self.printing_density(grey)[0]
        target_loge = np.array([np.interp(LAD_2383[i], self.data["d"][:, i], self.data["loge"]) for i in range(3)])
        self.lights = target_loge + pd_grey
        self.gain = 1.0
        saved = p["printer_points"]
        p["printer_points"] = (0.0, 0.0, 0.0)
        for _ in range(40):
            g = self._display_raw(self.print_density(grey))[0]
            # More red light -> more cyan dye -> less red on screen (and likewise blue / yellow).
            self.lights[0] += 0.5 * math.log10(max(g[0], 1e-9) / g[1])
            self.lights[2] += 0.5 * math.log10(max(g[2], 1e-9) / g[1])
        p["printer_points"] = saved
        # Display white = the brightest neutral this negative + print can project (open gate is never
        # reached by a scene: the negative's shoulder stops the print short of its clear base).
        top = self._display_raw(self.print_density(np.full((1, 3), math.log10(GREY) + 12 * math.log10(2.0))))[0]
        self.gain = 1.0 / max(float(top.max()), 1e-6)

    # 1-3: scene -> negative printing density
    def printing_density(self, log10_rgb):
        p = self.p
        rgb = 10.0 ** log10_rgb
        e = np.maximum(rgb @ self.sens.T, 0.0) + p["flash"] * GREY
        e = np.maximum(e, 1e-9)
        u = np.log10(e / GREY) + p["exposure_stops"] * math.log10(2.0)
        ut = p["neg_toe_stops"] * math.log10(2.0)
        us = p["neg_shoulder_stops"] * math.log10(2.0)
        gam = np.array(p["neg_gamma"])
        d = gam * (_softplus(u - ut, p["neg_toe_sharp"] / 0.30) - _softplus(u - us, p["neg_shoulder_sharp"] / 0.30))
        # Inter-image: push each layer away from the mean of the three (grey unchanged).
        mean = d.mean(-1, keepdims=True)
        ii = p["interlayer"] + np.array([p["interlayer_red"], 0.0, 0.0])
        d = d + ii * (d - mean)
        return d @ self.neg_dye.T

    # 4-5: printing density -> print Status A density
    def print_density(self, log10_rgb):
        p = self.p
        pd = self.printing_density(log10_rgb)
        loge = self.lights - pd + np.array(p["printer_points"]) * PRINTER_POINT_LOGE
        out = np.empty_like(loge)
        for i in range(3):
            lad_e = np.interp(LAD_2383[i], self.data["d"][:, i], self.data["loge"])
            x = lad_e + (loge[..., i] - lad_e) * p["print_contrast"]
            out[..., i] = np.interp(x, self.data["loge"], self.data["d"][:, i])
        return out

    def _xyz_of_amounts(self, amounts):
        # Status A channel density ~ dye amount (Kodak normalizes the dyes so equal amounts are neutral).
        dens = amounts @ self.data["dye"].T            # (..., n_wl)
        t = 10.0 ** (-dens)
        spec = t * self.lamp
        return spec @ self.cmf

    # 6: projection -> display linear
    def _display_raw(self, dprint):
        xyz = self._xyz_of_amounts(dprint) / self.white_xyz[1]
        xyz = xyz @ self.adapt.T
        return xyz @ XYZ_TO_SRGB.T

    def display(self, log10_rgb):
        # Print white (clear film) = display white; projection flare lifts the blacks a little.
        fl = self.p["projection_flare"]
        rgb = (self._display_raw(self.print_density(log10_rgb)) * self.gain + fl) / (1.0 + fl)
        # Gamut: print colours outside sRGB -> pull toward their own luminance until all channels >= 0.
        y = np.maximum(rgb @ LUMA, 0.0)[..., None]
        lo = rgb.min(-1, keepdims=True)
        t = np.where(lo < 0.0, y / np.maximum(y - lo, 1e-9), 1.0)
        rgb = y + (rgb - y) * np.clip(t, 0.0, 1.0)
        rgb = np.maximum(rgb, 0.0)
        # Surround: viewing in a dim room instead of a dark theatre.
        lum = np.maximum(rgb @ LUMA, 1e-9)[..., None]
        rgb = rgb * lum ** (self.p["surround"] - 1.0)
        return np.minimum(rgb, 1.0)


def build_lut(params=None, n=33):
    """(n,n,n,3) display-linear output, indexed [r][g][b] on log2 exposure CUBE_MIN..CUBE_MAX stops."""
    f = Film(params)
    s = np.linspace(CUBE_MIN_STOPS, CUBE_MAX_STOPS, n)
    l10 = math.log10(GREY) + s * math.log10(2.0)
    r, g, b = np.meshgrid(l10, l10, l10, indexing="ij")
    return f.display(np.stack([r, g, b], -1))


# --- game side helpers (offline preview) ---------------------------------------------------------

def srgb_decode(v):
    v = np.asarray(v, dtype=np.float64)
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def srgb_encode(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def tpp_tonemap_inverse(y, a=4.9, t=0.60, b=0.45):
    """Inverse of Fox TppTonemap (FINDINGS: linear to T, hyperbolic shoulder to T + b)."""
    y = np.minimum(y, t + b - 1e-4)
    return np.where(y <= t, y, t - b + 1.0 / (a * (t + b - y)))


def gt_tonemap(x, P=1.0, a=1.0, m=0.22, l=0.4, c=1.33, b=0.0):
    """Gran Turismo curve (Uchimura, CEDEC 2017) exactly as in our combine copy."""
    l0 = ((P - m) * l) / a
    S0 = m + l0
    S1 = m + a * l0
    C2 = (a * P) / max(P - S1, 1e-5)
    CP = -C2 / P
    x = np.asarray(x, dtype=np.float64)
    w0 = 1.0 - np.clip((x / m), 0, 1) ** 2 * (3 - 2 * np.clip(x / m, 0, 1))
    w2 = (x >= m + l0).astype(np.float64)
    w1 = 1.0 - w0 - w2
    T = m * np.abs(np.maximum(x, 0.0) / m) ** c + b
    S = P - (P - S1) * np.exp(CP * (x - S0))
    L = m + a * (x - m)
    return T * w0 + L * w1 + S * w2


def gt_tonemap_inverse(y, **kw):
    """Numerical inverse of gt_tonemap (monotonic), by table lookup."""
    xs = np.concatenate([np.linspace(0, 1, 4000), np.geomspace(1.0001, 64.0, 4000)])
    ys = gt_tonemap(xs, **kw)
    ys = np.maximum.accumulate(ys)
    return np.interp(y, ys, xs)


if __name__ == "__main__":
    f = Film()
    stops = np.arange(-8, 8)
    l10 = math.log10(GREY) + stops * math.log10(2.0)
    rgb = np.repeat(l10[:, None], 3, 1)
    dp = f.print_density(rgb)
    disp = f.display(rgb)
    print("printer lights (log E):", np.round(f.lights, 3), " print white Dmin:", np.round(f.dmin, 3))
    print("stops  print StatusA R/G/B      display linear       sRGB 8-bit")
    for s, d, o in zip(stops, dp, disp):
        print("%+3d   %5.2f %5.2f %5.2f   %.4f %.4f %.4f   %3d %3d %3d" % (
            s, d[0], d[1], d[2], o[0], o[1], o[2], *np.round(srgb_encode(o) * 255).astype(int)))
