"""Ground relief reference (ADR-0054): the height build of src/shaders/custom/ground_relief_cs.hlsl in numpy.

Input is Fox's decoded terrain normal atlas, either
  --decoded <file> <period>   float32 (A, G) pairs of each layer's period, layer-major (written by tests/emu/relief_emu.cpp
                              from the GPU's own BC3 decode, so both sides start from identical numbers), or
  --png <file>                the atlas saved by RenderDoc (scratch analysis only; game data, never commit).
--compare <file>  float32 [15][n][n] carved heights from the GPU (relief_emu): prints per-layer error, RESULT PASS / FAIL.
--out <file>      writes the reference heights in the same layout.
Parameters as the [ground] relief_* INI keys: --slope-max 2 --cutoff 0.25 --top 2 --soft 0.5.

Maths: slopes gx = -nx/nz, gy = +ny/nz (x = A, y = G; nz = sqrt(1 - nx^2 - ny^2) >= 1e-3), |g| clamped, averaged over
decim x decim texels; z = gx + i gy; Z = DFT(z); Gx / Gy by Hermitian symmetry; H = (-i wx Gx - i wy Gy) / |w|^2 x
(1 - exp(-(|w|^2 / kc^2)^2)), kc = 2 pi / (cutoff x n); h = Re(IDFT(H)); carve = smooth-min(h - top sigma, 0) with
width soft x sigma.
"""

from __future__ import annotations

import argparse
import sys

import numpy as np

LAYERS = 15


def layers_from_png(path: str):
    from PIL import Image
    a = np.asarray(Image.open(path).convert("RGBA")).astype(np.float64) / 255.0
    w = a.shape[1]
    tile, border = w // 4, w // 128
    period = tile - 2 * border
    out = []
    for L in range(LAYERS):
        x, y = (L % 4) * tile + border, (L // 4) * tile + border
        t = a[y:y + period, x:x + period]
        out.append(np.stack([t[..., 3], t[..., 1]], -1))
    return out


def layers_from_decoded(path: str, period: int):
    d = np.fromfile(path, dtype=np.float32).astype(np.float64)
    d = d.reshape(LAYERS, period, period, 2)
    return [d[L] for L in range(LAYERS)]


def build(ag: np.ndarray, decim: int, slope_max: float, cutoff: float, top: float, soft: float):
    nx = ag[..., 0] * 2 - 1
    ny = ag[..., 1] * 2 - 1
    nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
    gx = -nx / np.maximum(nz, 1e-3)
    gy = ny / np.maximum(nz, 1e-3)
    m = np.sqrt(gx * gx + gy * gy)
    s = np.where(m > slope_max, slope_max / np.maximum(m, 1e-12), 1.0)
    gx, gy = gx * s, gy * s
    if decim > 1:
        p = gx.shape[0] // decim
        gx = gx.reshape(p, decim, p, decim).mean((1, 3))
        gy = gy.reshape(p, decim, p, decim).mean((1, 3))
    n = gx.shape[0]
    w = 2 * np.pi * np.fft.fftfreq(n)
    wx, wy = np.meshgrid(w, w)
    den = wx * wx + wy * wy
    den[0, 0] = 1
    kc = 2 * np.pi / (cutoff * n)
    hp = 1 - np.exp(-(den / (kc * kc)) ** 2)
    hp[0, 0] = 0
    Z = np.fft.fft2(gx + 1j * gy)
    Zm = np.conj(np.roll(np.flip(Z, (0, 1)), 1, (0, 1)))
    Gx = 0.5 * (Z + Zm)
    Gy = -0.5j * (Z - Zm)
    h = np.real(np.fft.ifft2((-1j * wx * Gx - 1j * wy * Gy) / den * hp))
    sigma = h.std()
    k = max(soft * sigma, 1e-4)
    x = -(h - top * sigma) / k
    carve = -k * (np.maximum(x, 0) + np.log1p(np.exp(-np.abs(x))))
    return carve, sigma


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--decoded", nargs=2, metavar=("FILE", "PERIOD"))
    ap.add_argument("--png")
    ap.add_argument("--decim", type=int, default=1)
    ap.add_argument("--slope-max", type=float, default=2.0)
    ap.add_argument("--cutoff", type=float, default=0.25)
    ap.add_argument("--top", type=float, default=2.0)
    ap.add_argument("--soft", type=float, default=0.5)
    ap.add_argument("--compare")
    ap.add_argument("--out")
    ap.add_argument("--repeat-m", type=float, default=4.0, help="metres per texture repeat, for the cm columns")
    a = ap.parse_args(argv)
    if a.decoded:
        layers = layers_from_decoded(a.decoded[0], int(a.decoded[1]))
    elif a.png:
        layers = layers_from_png(a.png)
    else:
        ap.error("--decoded or --png")
    ref, sig = [], []
    for ag in layers:
        c, s = build(ag, a.decim, a.slope_max, a.cutoff, a.top, a.soft)
        ref.append(c)
        sig.append(s)
    ref = np.stack(ref).astype(np.float32)
    n = ref.shape[1]
    cm = a.repeat_m * 100.0 / n
    if a.out:
        ref.tofile(a.out)
    if not a.compare:
        for L in range(LAYERS):
            print("L%2d sigma %.2f cm  mean carve %.2f cm  deepest %.2f cm" % (L, sig[L] * cm, -ref[L].mean() * cm, -ref[L].min() * cm))
        return 0
    gpu = np.fromfile(a.compare, dtype=np.float32).reshape(-1, n, n)[:LAYERS]
    worst = 0.0
    for L in range(LAYERS):
        d = np.abs(gpu[L].astype(np.float64) - ref[L])
        rel = d.max() / max(sig[L], 1e-6)
        worst = max(worst, rel)
        print("L%2d sigma %.2f cm  deepest %.2f cm | GPU vs numpy: max %.4f texels (%.4f sigma), rms %.5f" % (
            L, sig[L] * cm, -ref[L].min() * cm, d.max(), rel, np.sqrt((d * d).mean())))
    # R16_FLOAT keeps 11 bits: up to ~0.01 texel at the deepest values; 2 % of sigma allows that and the DFT's rounding
    ok = worst < 0.02
    print("RESULT %s (worst %.4f sigma)" % ("PASS" if ok else "FAIL", worst))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
