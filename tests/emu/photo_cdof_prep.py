"""Prepare / view inputs for tests/emu/photo_cdof_emu.exe (photo-mode lens blur v2, ADR-0055 amendment 1).

prep: a captured DepthOfFieldBlurRatio frame (rgb + alpha = Fox's DOF ratio) -> in.rgba (colour + a = Fox-style
      sqrt(L / 32), with --hdr L for pixels near white, simulating a lamp's real brightness) + in.depth (view
      distance, float32, metres; rebuilt from Fox's ratio as in photo_dof_preview.py).
view: out.rgba -> PNG, side by side with the input.

Usage: python tests/emu/photo_cdof_prep.py prep rgb.png a.png outdir [--hdr 16]
       python tests/emu/photo_cdof_prep.py view outdir/in.rgba outdir/out.rgba W H out.png
"""
from __future__ import annotations

import sys

import numpy as np
from PIL import Image

FOX_FOCUS = 8.75
FOX_NEAR_GAIN = 0.036


def prep(rgb_path: str, a_path: str, outdir: str, hdr: float) -> None:
    rgb = np.asarray(Image.open(rgb_path).convert("RGB")).astype(np.float32) / 255.0
    a = np.asarray(Image.open(a_path).convert("L")).astype(np.float32) / 255.0
    h, w = a.shape
    coc = a * 2.0 - 1.0
    r = np.clip(np.where(coc < 0, coc / FOX_NEAR_GAIN, coc), -50.0, 0.999)
    z = (FOX_FOCUS / (1.0 - r)).astype(np.float32)
    luma = rgb @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    L = np.where(luma > 0.92, hdr, luma)            # lamps: real brightness above white
    alpha = np.sqrt(np.clip(L / 32.0, 0, 1))
    rgba = np.concatenate([rgb, alpha[..., None]], axis=2)
    (np.clip(rgba, 0, 1) * 255 + 0.5).astype(np.uint8).tofile(f"{outdir}/in.rgba")
    z.tofile(f"{outdir}/in.depth")
    print(f"{w} {h}  depth {np.percentile(z, 5):.1f}..{np.percentile(z, 95):.1f} m, {int((luma > 0.92).sum())} lamp pixels")


def view(in_path: str, out_path: str, w: int, h: int, png: str) -> None:
    a = np.fromfile(in_path, np.uint8).reshape(h, w, 4)[..., :3]
    b = np.fromfile(out_path, np.uint8).reshape(h, w, 4)[..., :3]
    Image.fromarray(np.concatenate([a, b], axis=1)).save(png)
    print("saved", png)


if __name__ == "__main__":
    if sys.argv[1] == "prep":
        hdr = float(sys.argv[sys.argv.index("--hdr") + 1]) if "--hdr" in sys.argv else 16.0
        prep(sys.argv[2], sys.argv[3], sys.argv[4], hdr)
    else:
        view(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), sys.argv[6])
