"""Character light (rim) prototype, offline, on our in-game snapshots (captures/emu/ref_snap_*_ours).

The snapshot holds the lighting combine's inputs (DR_VolFog_TppTonemap: inAlbedo, inLightDiffuse, inLightSpecular, inDepth)
and the sun pass's G-buffer (g_NormalTexture, g_SpecularTexture: .z = the material index), with cPSScene. This builds:
  1. the character mask from the material index (analysis/materials.md: 110 skin, 129 hair, 109 cloth / leather, 140 headband)
  2. the rim term the in-game pass would add to the diffuse light before the combine
and writes before / after pictures (one plain exposure + Reinhard for both) and the mask over the frame, with numbers.

Usage: python -I tools/char_light_proto.py [snapshot dir ...] [--out DIR] [--strength 0.6] [--power 3]
Outputs go to --out (default: the scratch folder given, else captures/results/char_light); delete them when done (disk).
"""
import argparse
import re
import struct
import sys
from pathlib import Path

import numpy as np

CHAR_IDS = (110, 129, 109, 140)


def parse_scene(path):
    tex, srv, cbs = {}, {}, {}
    event = None
    for line in path.read_text(errors="replace").splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "EVENT":
            event = (p[1], p[2])
        elif p[0] == "TEX":
            tex[p[1]] = (p[2], int(p[3]), int(p[4]))
        elif p[0] == "SRV" and event:
            srv[(event[0], p[3])] = p[4]
        elif p[0] == "CB" and event:
            cbs[(event[0], p[2])] = p[5]
    return tex, srv, cbs


def load_tex(d, tex, tid):
    fmt, w, h = tex[tid]
    raw = (d / f"tex_{tid}.bin").read_bytes()
    if fmt.startswith("B8G8R8A8") or fmt.startswith("R8G8B8A8"):
        a = np.frombuffer(raw, np.uint8)[: w * h * 4].reshape(h, w, 4).astype(np.float32) / 255.0
        return a
    if fmt.startswith("R16G16B16A16"):
        return np.frombuffer(raw, np.float16)[: w * h * 4].reshape(h, w, 4).astype(np.float32)
    if fmt.startswith("R32G8X24"):
        return np.frombuffer(raw, np.float32)[: w * h * 2].reshape(h, w, 2)[..., 0]
    if fmt.startswith("R8_"):
        return np.frombuffer(raw, np.uint8)[: w * h].reshape(h, w).astype(np.float32) / 255.0
    raise ValueError(fmt)


def decode_normal(enc):
    nxy = enc[..., :2] * 2.0 - 1.0
    nz = 2.0 * enc[..., 2] ** 2 - 1.0
    om = 1.0 - nz * nz
    n2 = om[..., None] * nxy / np.sqrt(np.maximum((nxy * nxy).sum(-1) * om, 1e-12))[..., None]
    return np.concatenate([n2, nz[..., None]], -1)


def blur_avg(img, mask, radius_px):
    """Mean of img over a box, counting only mask pixels (via summed-area tables)."""
    h, w = mask.shape
    def sat(a):
        return np.pad(a, ((1, 0), (1, 0)) + ((0, 0),) * (a.ndim - 2)).cumsum(0).cumsum(1)
    s = sat(img * mask[..., None])
    c = sat(mask.astype(np.float64))
    y0 = np.clip(np.arange(h) - radius_px, 0, h); y1 = np.clip(np.arange(h) + radius_px + 1, 0, h)
    x0 = np.clip(np.arange(w) - radius_px, 0, w); x1 = np.clip(np.arange(w) + radius_px + 1, 0, w)
    Y0, X0 = np.meshgrid(y0, x0, indexing="ij"); Y1, X1 = np.meshgrid(y1, x1, indexing="ij")
    tot = s[Y1, X1] - s[Y0, X1] - s[Y1, X0] + s[Y0, X0]
    cnt = c[Y1, X1] - c[Y0, X1] - c[Y1, X0] + c[Y0, X0]
    return tot / np.maximum(cnt, 1)[..., None], cnt


def save_png(path, rgb):
    from PIL import Image
    Image.fromarray((np.clip(rgb, 0, 1) ** (1 / 2.2) * 255 + 0.5).astype(np.uint8)).save(path)


def run(d, out, strength, power):
    tex, srv, cbs = parse_scene(d / "scene.txt")
    sun = next(e for (e, n) in srv if n == "g_SpecularTexture")
    comb = next(e for (e, n) in srv if n == "inLightDiffuse")
    spec = load_tex(d, tex, srv[(sun, "g_SpecularTexture")])
    norm = decode_normal(load_tex(d, tex, srv[(sun, "g_NormalTexture")])[..., :3])
    albedo = load_tex(d, tex, srv[(comb, "inAlbedo")])[..., :3] ** 2.2
    diff = load_tex(d, tex, srv[(comb, "inLightDiffuse")])[..., :3]
    spl = load_tex(d, tex, srv[(comb, "inLightSpecular")])[..., :3]
    depth = load_tex(d, tex, srv[(comb, "inDepth")])
    scene = np.frombuffer((d / cbs[(comb, "cPSScene")]).read_bytes(), np.float32).reshape(-1, 4)
    h, w = depth.shape
    idx = np.rint(spec[..., 2] * 255).astype(int)
    mask = np.isin(idx, CHAR_IDS) & (depth > 0)
    frac = mask.mean()

    # view vector: screen (NDC - centre offset) x projection params; view space looks down +z (Fox)
    py, px = np.mgrid[0:h, 0:w].astype(np.float32)
    sx = (px + 0.5) / w * 2 - 1 - scene[28, 0]
    sy = 1 - (py + 0.5) / h * 2 - scene[28, 1]
    vz = scene[21, 2] / np.where(np.abs(depth - scene[21, 3]) > 1e-9, depth - scene[21, 3], 1e-9)
    vpos = np.stack([sx * scene[21, 0] * vz, sy * scene[21, 1] * vz, vz], -1)
    E = vpos / np.linalg.norm(vpos, axis=-1, keepdims=True)
    nv = np.clip(-(norm * E).sum(-1), 0, 1)
    fres = (1 - nv) ** power

    # the light around the character: the diffuse light of the non-character ground within ~1/8 of the screen, its mean
    env, cnt = blur_avg(diff.astype(np.float64), (~mask) & (depth > 0), max(8, w // 16))
    env = env.astype(np.float32)
    # a sky-side bias: more rim on normals facing up (view-space y up) than down
    up = np.clip(0.6 + 0.4 * norm[..., 1], 0, 1)
    rim = strength * fres[..., None] * up[..., None] * env * mask[..., None]

    def shade(dl):
        return albedo * dl + spl

    exp = 0.18 / max(np.median(shade(diff)[depth > 0].mean(-1)), 1e-6)
    tm = lambda c: (c * exp) / (1 + c * exp)
    before, after = tm(shade(diff)), tm(shade(diff + rim))
    name = d.name
    save_png(out / f"{name}_before.png", before)
    save_png(out / f"{name}_after.png", after)
    over = before.copy(); over[mask] = over[mask] * 0.4 + np.array([1.0, 0.2, 0.6]) * 0.6
    save_png(out / f"{name}_mask.png", over)
    # numbers: mask share, rim added vs the character's own light, near the silhouette
    own = (albedo * diff)[mask].mean() if mask.any() else 0
    add = (albedo * rim)[mask].mean() if mask.any() else 0
    ids, counts = np.unique(idx[mask], return_counts=True)
    print(f"{name}: {w}x{h} mask {100 * frac:.2f} % ({dict(zip(ids.tolist(), counts.tolist()))}), exposure {scene[23, 2]:.3g}, "
          f"rim adds {100 * add / max(own, 1e-9):.1f} % of the characters' diffuse light")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snaps", nargs="*")
    ap.add_argument("--out", default="captures/results/char_light")
    ap.add_argument("--strength", type=float, default=0.6)
    ap.add_argument("--power", type=float, default=3.0)
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    snaps = [Path(s) for s in a.snaps] or sorted(Path("captures/emu").glob("ref_snap_*_ours"))
    for d in snaps:
        try:
            run(d, out, a.strength, a.power)
        except Exception as e:
            print(f"{d.name}: skipped ({e})")


if __name__ == "__main__":
    main()
