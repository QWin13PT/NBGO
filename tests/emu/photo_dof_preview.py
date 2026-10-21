"""Offline preview of the photo-mode DOF pass (src/shaders/custom/photo_dof.hlsl, ADR-0055): the same three passes in
numpy, line for line, on a captured frame. Depth is rebuilt from Fox's own DOF ratio (the scene alpha written by
DepthOfFieldBlurRatio, analysis/dof_recon.md section 2: r = (z - S) / z, near side x p.z, alpha = r * 0.5 + 0.5),
which is coarse (7 bits per side) but real.

Usage: python tests/emu/photo_dof_preview.py <..._DepthOfFieldBlurRatio_ps_rgb.png> <..._a.png> out.png
       [--focus 3] [--focal 50] [--fnum 1.4] [--boost 0.8] [--blades 0] [--step 1.5]
Game data stays in analysis/raw (gitignored); the output PNG goes there or to game_dumps.
"""
from __future__ import annotations

import argparse
import math

import numpy as np
from PIL import Image

FOX_FOCUS = 8.75      # gameplay capture's focus (recon table)
FOX_NEAR_GAIN = 0.036
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)


def depth_from_fox_alpha(a: np.ndarray) -> np.ndarray:
    coc = a * 2.0 - 1.0
    r = np.where(coc < 0, coc / FOX_NEAR_GAIN, coc)
    r = np.clip(r, -50.0, 0.999)
    return FOX_FOCUS / (1.0 - r)   # z = S / (1 - r)


def coc_px(z, focus, focal, fnum, H):
    s = max(focus, focal * 1.01)
    k = focal * focal / (fnum * (s - focal))
    return k * (z - s) / np.maximum(z, 1e-4) / 0.024 * H


def bilinear(img, x, y):
    h, w = img.shape[:2]
    x = np.clip(x, 0, w - 1.001); y = np.clip(y, 0, h - 1.001)
    x0 = np.floor(x).astype(int); y0 = np.floor(y).astype(int)
    fx = (x - x0)[..., None]; fy = (y - y0)[..., None]
    a = img[y0, x0]; b = img[y0, x0 + 1]; c = img[y0 + 1, x0]; d = img[y0 + 1, x0 + 1]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("rgb"); ap.add_argument("alpha"); ap.add_argument("out")
    ap.add_argument("--focus", type=float, default=3.0)
    ap.add_argument("--focal", type=float, default=50.0)
    ap.add_argument("--fnum", type=float, default=1.4)
    ap.add_argument("--boost", type=float, default=0.8)
    ap.add_argument("--blades", type=float, default=0.0)
    ap.add_argument("--step", type=float, default=1.5)
    a = ap.parse_args()
    sharp = np.asarray(Image.open(a.rgb).convert("RGB")).astype(np.float32) / 255.0
    alpha = np.asarray(Image.open(a.alpha).convert("L")).astype(np.float32) / 255.0
    H, W = sharp.shape[:2]
    H2, W2 = H // 2, W // 2
    z = depth_from_fox_alpha(alpha)
    f = a.focal / 1000.0
    maxR = 32.0 * H / 1080.0

    # prefilter (half res)
    lin = np.clip(sharp, 0, 1) ** 2.2
    l = lin @ LUMA
    lin = lin / np.maximum(1.0 - a.boost * np.clip(l, 0, 1), 0.05)[..., None]
    q = lin[:H2 * 2, :W2 * 2].reshape(H2, 2, W2, 2, 3).mean(axis=(1, 3))
    zn = z[:H2 * 2, :W2 * 2].reshape(H2, 2, W2, 2).min(axis=(1, 3))
    r = np.clip(coc_px(zn, a.focus, f, a.fnum, H) * 0.25, -maxR, maxR)
    half = np.concatenate([q, r[..., None]], axis=2)

    # gather (half res)
    yy, xx = np.mgrid[0:H2, 0:W2].astype(np.float32)
    c = half
    cr = np.abs(c[..., 3])
    acc = c[..., :3].copy(); tot = np.ones((H2, W2), np.float32); nearW = np.zeros((H2, W2), np.float32)
    radius, ang, n = a.step, 0.0, 0
    seg = 2 * math.pi / a.blades if a.blades > 2.5 else 0.0
    while radius < maxR and n < 4096:
        sc = 1.0
        if seg:
            t = math.fmod(ang + 62.831853, seg) - seg * 0.5
            sc = math.cos(seg * 0.5) / math.cos(t)
        s = bilinear(half, xx + 0.0 + math.cos(ang) * radius * sc, yy + math.sin(ang) * radius * sc)
        sr = np.abs(s[..., 3])
        sr = np.where(s[..., 3] > c[..., 3], np.minimum(sr, cr * 2.0), sr)
        m = np.clip((sr - (radius - 0.5)) / 1.0, 0, 1); m = m * m * (3 - 2 * m)
        acc += (acc / tot[..., None]) * (1 - m[..., None]) + s[..., :3] * m[..., None]
        tot += 1.0
        nearW += np.where(s[..., 3] < c[..., 3], m, 0.0)
        radius += a.step / radius; ang += 2.39996323; n += 1
    blurA = np.maximum(np.clip(cr - 0.5, 0, 1), np.clip(3.0 * nearW / tot, 0, 1))
    gathered = np.concatenate([acc / tot[..., None], blurA[..., None]], axis=2)

    # composite (full res)
    up = bilinear(gathered, (np.mgrid[0:H, 0:W][1] + 0.5) / 2 - 0.5, (np.mgrid[0:H, 0:W][0] + 0.5) / 2 - 0.5)
    rf = np.abs(coc_px(z, a.focus, f, a.fnum, H)) * 0.5
    al = np.clip(np.maximum(np.clip(rf - 1.0, 0, 1), up[..., 3]), 0, 1)[..., None]
    b = up[..., :3]
    b = b / (1.0 + a.boost * (b @ LUMA))[..., None]
    out = sharp * (1 - al) + (np.maximum(b, 0) ** (1 / 2.2)) * al
    side = np.concatenate([sharp, np.clip(out, 0, 1)], axis=1)
    Image.fromarray((side * 255).astype(np.uint8)).save(a.out)
    print(f"saved {a.out}: {n} spiral samples, max radius {maxR:.0f} half-res px, "
          f"depth {np.percentile(z, 5):.1f}..{np.percentile(z, 95):.1f} m")


if __name__ == "__main__":
    main()
