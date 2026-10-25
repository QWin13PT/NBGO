"""Simple lit preview of the grass placement emulator's frames (tests/emu/run_grass_place_emu.bat writes the inputs).

Not Fox's lighting: a look aid for judging placement and colour in light instead of flat albedo. Per pixel, from the
replayed G-buffer: albedo (RT0, sRGB), view-space normal (RT1: xy * 0.5 + 0.5, sqrt(z * 0.5 + 0.5)), class (RT2.z),
depth (reversed Z) unprojected with the frame's cVSScene. Light: Fox's dominant light direction (cPSSystem
m_dominantLightDir at a grass draw), a sky / ground hemisphere, wrapped diffuse + a little translucency on grass (class
43). No shadows, no AO. Fox's water (drawn after the G-buffer, so missing from the replay) is put back where the ground
is below the water level from the ground field: murky with depth, sky reflection by the view angle.

  python tests/emu/grass_place_preview.py <emulator out folder> <export folder> <png out folder>
Writes fox_lit.png, place_lit.png, lit_before_after.png and, with the blade frame (ADR-0065), blades_lit.png and
lit_fox_vs_blades.png (game data: keep them out of the repo).
"""

from __future__ import annotations

import os
import re
import sys

import numpy as np
from PIL import Image

W, H = 1920, 1080


def load_rgba(path):
    return np.fromfile(path, np.uint8).reshape(H, W, 4).astype(np.float32) / 255.0


def scene(export):
    txt = open(os.path.join(export, "scene.txt")).read()
    grass = next(int(re.match(r"\s*DRAW (\d+)", b).group(1)) for b in txt.split("\nEND") if "SHADER VS 1bd79dceb3e4db32" in b)
    sc = np.fromfile(os.path.join(export, "cb_%d_VS_2.bin" % grass), "<f4").reshape(-1, 4)
    ps0 = np.fromfile(os.path.join(export, "cb_%d_PS_0.bin" % grass), "<f4").reshape(-1, 4)
    return sc, ps0[3, :3]


def aces(x):
    return np.clip((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0)


def shade(prefix, src, sc, light_dir, field):
    alb = load_rgba(os.path.join(src, prefix + "_rt0.bin"))[..., [2, 1, 0]]
    nrm = load_rgba(os.path.join(src, prefix + "_rt1.bin"))[..., [2, 1, 0]]
    cls = np.round(load_rgba(os.path.join(src, prefix + "_rt2.bin"))[..., 0] * 255.0)   # BGRA: z is in R after the swap
    dep = np.fromfile(os.path.join(src, prefix + "_depth.bin"), np.uint8).reshape(H, W, 8)[..., :4].copy().view("<f4")[..., 0]
    sky = dep <= 0.0
    lin = alb ** 2.2
    n = np.empty_like(nrm)
    n[..., 0] = nrm[..., 0] * 2 - 1
    n[..., 1] = nrm[..., 1] * 2 - 1
    n[..., 2] = 2 * nrm[..., 2] ** 2 - 1
    n /= np.linalg.norm(n, axis=-1, keepdims=True) + 1e-6
    R = sc[8:11, :3]                      # world -> view rotation (rows)
    P = sc[4:8]                           # view -> clip
    eye = sc[20, :3]
    L = -light_dir / np.linalg.norm(light_dir)
    Lv = R @ L
    up = R @ np.array([0.0, 1.0, 0.0])
    ndl = n @ Lv
    grass = cls == 43
    diff = np.where(grass, np.clip((ndl + 0.4) / 1.4, 0, 1) + 0.25 * np.clip(-ndl, 0, 1), np.clip(ndl, 0, 1))
    hemi = 0.5 + 0.5 * (n @ up)
    sun = np.array([1.0, 0.93, 0.80]) * 3.2
    amb = np.array([0.30, 0.40, 0.55])[None, None] * hemi[..., None] + np.array([0.20, 0.16, 0.12])[None, None] * (1 - hemi[..., None])
    col = lin * (sun[None, None] * diff[..., None] + amb)

    # world position per pixel (reversed Z, camera-relative projection: world = eye + R^T view)
    ys, xs = np.mgrid[0:H, 0:W]
    ndc = np.stack([(xs + 0.5) / W * 2 - 1, 1 - (ys + 0.5) / H * 2, dep, np.ones_like(dep)], -1)
    v = ndc @ np.linalg.inv(P).T
    v = v[..., :3] / v[..., 3:4]
    world = eye[None, None] + v @ R
    # Fox's water back in, from the field's water levels
    x0, z0, cell, N = field["info"]
    i = np.clip(((world[..., 2] - z0) / cell).astype(int), 0, N - 1)
    j = np.clip(((world[..., 0] - x0) / cell).astype(int), 0, N - 1)
    level = field["level"][i, j]
    depth = level - world[..., 1]
    wet = (~sky) & (level > -1e3) & (depth > 0.0)
    view = world - eye
    view /= np.linalg.norm(view, axis=-1, keepdims=True) + 1e-6
    cosv = np.abs(view[..., 1])
    fres = 0.02 + 0.98 * (1 - cosv) ** 5
    skycol = np.array([0.55, 0.65, 0.80]) * 1.2
    murk = np.array([0.10, 0.09, 0.06])
    a = 1 - np.exp(-np.clip(depth, 0.0, 50.0) * 5.0)
    waterc = col * (1 - a[..., None]) + murk[None, None] * a[..., None]
    waterc = waterc * (1 - fres[..., None]) + skycol[None, None] * fres[..., None]
    col = np.where(wet[..., None], waterc, col)
    # sky
    t = np.clip((1 - ys / H) * 1.5, 0, 1)[..., None]
    skyimg = np.array([0.75, 0.80, 0.85])[None, None] * (1 - t) + np.array([0.35, 0.50, 0.75])[None, None] * t
    col = np.where(sky[..., None], skyimg * 1.3, col)
    out = aces(col * 0.9) ** (1 / 2.2)
    return (out * 255).astype(np.uint8), world, sky


def main(src, export, dst):
    sc, light = scene(export)
    x0, z0, cell, N = open(os.path.join(src, "field.txt")).read().split()
    N = int(N)
    field = {"info": (float(x0), float(z0), float(cell), N),
             "level": np.fromfile(os.path.join(src, "level.bin"), "<f4").reshape(N, N)}
    fox, world, sky = shade("fox", src, sc, light, field)
    place, _, _ = shade("place", src, sc, light, field)
    blades = shade("blades", src, sc, light, field)[0] if os.path.exists(os.path.join(src, "blades_rt0.bin")) else None
    # sanity: the ground under the camera from the unprojection vs the eye height
    g = world[H - 40:H - 20, W // 2 - 300:W // 2 - 100, 1]
    print("unprojected ground height near the bottom of the frame: median %.2f m (eye %.2f m); light %s" % (
        float(np.median(g)), float(sc[20, 1]), np.round(light, 3)))
    os.makedirs(dst, exist_ok=True)
    Image.fromarray(fox).save(os.path.join(dst, "fox_lit.png"))
    Image.fromarray(place).save(os.path.join(dst, "place_lit.png"))
    both = np.concatenate([fox, place], 0)
    Image.fromarray(both).resize((W // 2, H)).save(os.path.join(dst, "lit_before_after.png"))
    if blades is not None:
        Image.fromarray(blades).save(os.path.join(dst, "blades_lit.png"))
        Image.fromarray(np.concatenate([fox, blades], 0)).resize((W // 2, H)).save(os.path.join(dst, "lit_fox_vs_blades.png"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2], sys.argv[3]))
