"""ADR-0072 B0 (terrain blending recon): where would the blend go, measured on a capture.

Input: captures/emu/<capture>_tblend/ from tools/rdc_terrain_blend_b0.py (the finished G-buffer, the terrain-only depth,
the heightmap inputs, the camera-velocity draw's cPSScene). Per pixel:
  terrain   the final depth equals the terrain-only depth (the terrain colour pass draws EQUAL against its pre-pass)
  model     nearer than the terrain-only depth (something drawn in front of the ground)
  moving    marked in the stencil by Fox's object-velocity pass (characters, vehicles: never blended)
  h         world height above the heightmap (tools/terrain_height.py, Fox's NewTerrain_Depth_vs maths)
Checks: terrain pixels against the heightmap (how far h can be trusted), the band of still model pixels with
0 <= h < H, the G-buffer RT2 bytes (material index) of terrain pixels, band pixels and moving pixels.
Images (game data: a scratch folder, never the repo): <out>/<capture>_band.png (albedo, band coloured by h, moving
pixels blue), <out>/<capture>_index.png (band coloured by RT2 material byte), crops of the busiest band areas.

Usage: python -I tools/terrain_blend_b0.py <capture> <image folder> [--band 0.5]
"""

from __future__ import annotations

import argparse
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from terrain_height import Terrain  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load(folder):
    info = open(os.path.join(folder, "info.txt")).read()
    eids = dict(re.findall(r"(\w+) (\d+)", info.splitlines()[0][4:]))
    eids = {k: int(v) for k, v in eids.items()}
    w, h = map(int, re.search(r"TARGET gb0 \d+ (\d+) (\d+)", info).groups())
    gb = [np.frombuffer(open(os.path.join(folder, "gb%d.bin" % k), "rb").read(), np.uint8).reshape(h, w, 4) for k in range(3)]

    def ds(name):
        raw = np.frombuffer(open(os.path.join(folder, name), "rb").read(), "<u4").reshape(h, w, 2)
        return raw[..., 0].view("<f4"), (raw[..., 1] & 0xFF).astype(np.uint8)

    return eids, w, h, gb, ds("ds_final.bin"), ds("ds_terrain.bin")


def world(folder, eid, d, w, h):
    """Unproject reversed depth with the camera-velocity draw's cPSScene: rows 4..7 projection (x scale negative),
    20 eye, 21 depth parameters (view z = [21].z / (depth - [21].w)); camera -> world in rows 16..18 (their last column
    is the eye; phase2a_field_exhigh), else river v3's layout (rows 8..10 world -> camera)."""
    cb = np.frombuffer(open(os.path.join(folder, "cb_%d_PS_2.bin" % eid), "rb").read(), dtype="<f4").reshape(-1, 4)
    view, eye, proj, pp = cb[8:11], cb[20][:3], cb[4:8], cb[21]
    if np.allclose(cb[16:19, 3], eye, atol=0.05) and np.allclose(cb[19], [0, 0, 0, 1]):
        view = cb[16:19, :3].T   # rows of the transpose: v @ view = camera -> world rotation
    ys, xs = np.mgrid[0:h, 0:w]
    ndcx = (xs + 0.5) / w * 2 - 1
    ndcy = 1 - (ys + 0.5) / h * 2
    with np.errstate(divide="ignore", invalid="ignore"):
        vz = pp[2] / (d - pp[3])
    vx = ndcx * vz / proj[0][0]
    vy = ndcy * vz / proj[1][1]
    wp = np.stack([vx, vy, vz], -1) @ view[:, :3] + eye
    return wp, vz


def save_png(path, rgb):
    from PIL import Image
    Image.fromarray(rgb).save(path)
    print("image", path)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("capture")
    ap.add_argument("out")
    ap.add_argument("--band", type=float, default=0.5, help="blend height H (m)")
    ap.add_argument("--far", type=float, default=150.0, help="ignore pixels beyond this view distance (m)")
    ap.add_argument("--skip", type=int, nargs="*", default=[43], help="RT2 bytes never blended (43: grass, bushes)")
    a = ap.parse_args()
    folder = os.path.join(ROOT, "captures", "emu", a.capture + "_tblend")
    eids, w, h, gb, (dF, sF), (dT, sT) = load(folder)
    terrain = Terrain(folder, eids["terrain_depth_first"])
    wp, vz = world(folder, eids["camvel"], dF, w, h)
    drawn = (dF > 0) & (vz > 0.3) & (vz < a.far)
    is_terrain = drawn & (dF == dT) & (dT > 0)
    is_model = drawn & (dF > dT)
    print("%s: %dx%d, eye %s" % (a.capture, w, h, np.round(np.frombuffer(open(os.path.join(
        folder, "cb_%d_PS_2.bin" % eids["camvel"]), "rb").read(), "<f4").reshape(-1, 4)[20][:3], 1)))
    vals, cnt = np.unique(sF[drawn], return_counts=True)
    print("stencil values on drawn pixels: " + ", ".join("%d:%d" % (v, c) for v, c in zip(vals, cnt)))
    vals, cnt = np.unique(sF[is_terrain], return_counts=True)
    print("  on terrain pixels: " + ", ".join("%d:%d" % (v, c) for v, c in zip(vals, cnt)))
    vals, cnt = np.unique(sF[is_model], return_counts=True)
    print("  on model pixels: " + ", ".join("%d:%d" % (v, c) for v, c in zip(vals, cnt)))
    # moving = Fox's velocity mark, stencil bit 0 (phase2a_field_exhigh: all of Snake, grass in the wind, ~1 % of the
    # rock pixels round him; the terrain-only depth's stencil is all 0)
    moving = is_model & ((sF & 1) != 0)
    print("moving (stencil bit 0) model pixels: %d" % moving.sum())
    idx = gb[2][..., 0].astype(np.int32)
    v, c = np.unique(idx[is_model & ~moving], return_counts=True)
    print("still model pixels by RT2 byte B: " + " ".join("%d:%d" % (v[i], c[i]) for i in np.argsort(-c)[:10]))
    skip = np.isin(idx, a.skip)   # grass and bushes: they stand on the ground everywhere

    hy = np.full((h, w), np.nan, np.float32)
    sel = is_terrain | is_model
    hy[sel] = wp[..., 1][sel] - terrain.height(wp[..., 0][sel], wp[..., 2][sel])
    ht = hy[is_terrain]
    print("terrain pixels %d (%.1f %%): |h| < 0.1 m %.1f %%, < 0.25 m %.1f %%, < 0.5 m %.1f %%, median %.3f m" % (
        is_terrain.sum(), 100.0 * is_terrain.sum() / drawn.sum(), 100 * (np.abs(ht) < 0.1).mean(),
        100 * (np.abs(ht) < 0.25).mean(), 100 * (np.abs(ht) < 0.5).mean(), np.median(ht)))
    still = is_model & ~moving & ~skip
    hm = hy[still]
    print("still model pixels (grass bytes %s left out) %d: h < 0 %.1f %%, 0-%.2f m %.1f %%, median h %.2f m" % (
        a.skip, still.sum(), 100 * (hm < 0).mean(), a.band, 100 * ((hm >= 0) & (hm < a.band)).mean(), np.median(hm)))
    band = still & (hy > -0.25) & (hy < a.band)
    v, c = np.unique(idx[band], return_counts=True)
    print("band by RT2 byte B: " + " ".join("%d:%d" % (v[i], c[i]) for i in np.argsort(-c)[:10]))
    print("band (still model pixels with -0.25 <= h < %.2f m): %d px = %.2f %% of the drawn screen" % (
        a.band, band.sum(), 100.0 * band.sum() / drawn.sum()))
    near = band & (vz < 30)
    print("  of which nearer than 30 m: %d px" % near.sum())
    # G-buffer RT2 bytes (B, G, R, A in memory): material index candidates
    for name, m in (("terrain", is_terrain), ("band", band), ("moving", moving), ("still models", still)):
        if m.sum() == 0:
            continue
        line = []
        for ch, cname in ((0, "B"), (1, "G"), (2, "R"), (3, "A")):
            v, c = np.unique(gb[2][..., ch][m], return_counts=True)
            top = np.argsort(-c)[:6]
            line.append("%s " % cname + " ".join("%d:%.0f%%" % (v[i], 100.0 * c[i] / m.sum()) for i in top))
        print("RT2 %s: %s" % (name, " | ".join(line)))

    os.makedirs(a.out, exist_ok=True)
    albedo = gb[0][..., [2, 1, 0]].astype(np.float32)
    img = albedo * 0.85
    t = np.clip(hy / a.band, 0, 1)
    col = np.stack([np.full_like(t, 255), 255 * t, np.zeros_like(t)], -1)   # red at the ground -> yellow at H
    img[band] = albedo[band] * 0.35 + col[band] * 0.65
    img[moving] = albedo[moving] * 0.4 + np.array([40, 90, 255]) * 0.6
    img = np.clip(img, 0, 255).astype(np.uint8)
    save_png(os.path.join(a.out, a.capture + "_band.png"), img)
    # the two busiest 480x270 windows of band pixels, 2x, Fox's albedo above and the band below
    cw, ch = 480, 270
    dens = band[: h // ch * ch, : w // cw * cw].reshape(h // ch, ch, w // cw, cw).sum(axis=(1, 3))
    from PIL import Image
    for k, flat in enumerate(np.argsort(-dens, axis=None)[:2]):
        ty, tx = np.unravel_index(flat, dens.shape)
        y0, x0 = ty * ch, tx * cw
        pair = np.concatenate([np.clip(albedo[y0:y0 + ch, x0:x0 + cw], 0, 255).astype(np.uint8),
                               img[y0:y0 + ch, x0:x0 + cw]], axis=0)
        Image.fromarray(pair).resize((cw * 2, ch * 4), Image.NEAREST).save(
            os.path.join(a.out, "%s_crop%d.png" % (a.capture, k)))
        print("image %s_crop%d.png (x %d, y %d, %d band px)" % (a.capture, k, x0, y0, dens[ty, tx]))
    # band by RT2 material byte (the one that varies most between band pixels and terrain), fixed palette
    pal = np.array([[230, 25, 75], [60, 180, 75], [255, 225, 25], [0, 130, 200], [245, 130, 48], [145, 30, 180],
                    [70, 240, 240], [240, 50, 230], [210, 245, 60], [250, 190, 212], [0, 128, 128], [170, 110, 40]])
    img2 = (albedo * 0.5).astype(np.uint8)
    vals, cnt = np.unique(idx[still], return_counts=True)
    order = vals[np.argsort(-cnt)][:len(pal)]
    for k, v in enumerate(order):
        m = still & (idx == v)
        img2[m] = (albedo[m] * 0.3 + pal[k] * 0.7).astype(np.uint8)
    print("index image palette (RT2 byte B of still model pixels, most common first): " + ", ".join(
        "%d=%s" % (v, ["red", "green", "yellow", "blue", "orange", "purple", "cyan", "magenta", "lime", "pink",
                        "teal", "brown"][k]) for k, v in enumerate(order)))
    save_png(os.path.join(a.out, a.capture + "_index.png"), img2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
