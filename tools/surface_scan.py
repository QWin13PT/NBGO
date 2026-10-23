"""Score Fox normal maps for parallax relief (ADR-0054 follow-up: walls, bricks, stone; 2026-10-23), read-only.

For every <name>_nrm.ftex under a folder of textures unpacked with tools/qar_pick.ps1 -Textures (scratch only: game
data), at the first mip at most 512 wide:
  repeats   opposite edges continuous (wrap step / inside step < 2 on both axes) and content reaching the edges
  depth     the height rebuilt from the normals as the ground relief does (slopes, periodic FFT integration, drift
            removed), its spread in texels of a 512 version
  crisp     the share of steep slopes (brick and stone edges, mortar walls)
  grid      the strongest repeat of the height inside the tile (autocorrelation peak) and the weight of straight rows /
            columns (mortar lines)
  score     what POM would make of it: repeats x (depth, crisp, grid); 0 when it does not repeat
Usage of each map comes from tools/fmdl_materials.py + tools/fmdl_hashes.ps1 (the technique and triangles of the
model materials naming it as NormalMap_Tex_NRM / SubNormalMap_Tex_NRM).
Writes <out>/scan.json and <out>/thumbs/<n>_{a,r}.jpg (colour map, shaded height): game data, scratch only.

Usage: python -I tools/surface_scan.py <texture folder> <materials.json> <hashes.json[,more.json]> <out folder> [pairs.json]
(pairs.json: normal map path -> colour map path, from the models' materials)
"""
from __future__ import annotations

import json
import os
import struct
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ftex_tool import decode_bc, read_mip_bytes  # noqa: E402

MAX_W = 512
THUMB = 128
NORMAL_PARAMS = {"NormalMap_Tex_NRM": "normal", "SubNormalMap_Tex_NRM": "detail"}


def load_mip(path: str, max_w: int = MAX_W) -> np.ndarray | None:
    d = open(path, "rb").read()
    fmt, w, h = struct.unpack_from("<HHH", d, 8)
    mips = d[0x10]
    mip = 0
    while mip + 1 < mips and (w >> mip) > max_w:
        mip += 1
    raw, fmt, mw, mh = read_mip_bytes(path, mip)
    if fmt == 0:
        return np.frombuffer(raw[:mw * mh * 4], np.uint8).reshape(mh, mw, 4)
    if fmt in (2, 4):
        return decode_bc(raw, mw, mh, fmt)
    return None


def normals(img: np.ndarray) -> np.ndarray:
    a = img.astype(np.float32) / 255.0
    x = a[..., 3] if a[..., 3].std() > a[..., 0].std() else a[..., 0]   # BC3: x in alpha (Fox), else red
    nx, ny = x * 2.0 - 1.0, a[..., 1] * 2.0 - 1.0
    nz = np.sqrt(np.clip(1.0 - nx * nx - ny * ny, 0.01, 1.0))
    return np.stack([nx, ny, nz], -1)


def height(n: np.ndarray) -> np.ndarray:
    """Frankot-Chellappa on the torus, the ground relief's slope convention (gx = -nx/nz, gy = +ny/nz, |g| <= 2)."""
    gx = np.clip(-n[..., 0] / n[..., 2], -2.0, 2.0)
    gy = np.clip(n[..., 1] / n[..., 2], -2.0, 2.0)
    h, w = gx.shape
    fx = np.fft.fftfreq(w)[None, :] * 2.0 * np.pi
    fy = np.fft.fftfreq(h)[:, None] * 2.0 * np.pi
    den = fx * fx + fy * fy
    den[0, 0] = 1.0
    H = (-1j * fx * np.fft.fft2(gx) - 1j * fy * np.fft.fft2(gy)) / den
    H[0, 0] = 0.0
    # drift removed: wavelengths longer than half the tile
    H[(np.abs(np.fft.fftfreq(w))[None, :] < 2.0 / w) & (np.abs(np.fft.fftfreq(h))[:, None] < 2.0 / h)] = 0.0
    return np.real(np.fft.ifft2(H))


def metrics(n: np.ndarray, hgt: np.ndarray) -> dict:
    h, w = hgt.shape
    xy = n[..., :2]
    ins_x = np.abs(xy[:, 1:] - xy[:, :-1]).mean() + 1e-6
    ins_y = np.abs(xy[1:] - xy[:-1]).mean() + 1e-6
    wrap_x = np.abs(xy[:, 0] - xy[:, -1]).mean() / ins_x
    wrap_y = np.abs(xy[0] - xy[-1]).mean() / ins_y
    # content at the edges (a padded atlas or decal has flat borders)
    edge_act = (np.abs(xy[:, 1] - xy[:, 0]).mean() + np.abs(xy[1] - xy[0]).mean()) / (ins_x + ins_y)
    repeats = wrap_x < 2.0 and wrap_y < 2.0 and edge_act > 0.35
    s = float(hgt.std()) * (512.0 / w)                      # texels of a 512 version
    slope = np.sqrt((n[..., 0] / n[..., 2]) ** 2 + (n[..., 1] / n[..., 2]) ** 2)
    crisp = float((slope > 0.8).mean())
    hz = hgt - hgt.mean()
    ac = np.real(np.fft.ifft2(np.abs(np.fft.fft2(hz)) ** 2))
    ac /= max(ac[0, 0], 1e-9)
    yy, xx = np.meshgrid(np.minimum(np.arange(h), h - np.arange(h)), np.minimum(np.arange(w), w - np.arange(w)), indexing="ij")
    far = (yy > h // 32) | (xx > w // 32)
    grid = float(np.where(far & ((yy < h // 2) | (xx < w // 2)), ac, -1).max())
    rows = float(hz.mean(1).var() / max(hz.var(), 1e-9))
    cols = float(hz.mean(0).var() / max(hz.var(), 1e-9))
    lines = max(rows, cols)
    flat = float((slope < 0.02).mean())
    score = 0.0
    if repeats:
        # continuous over the range the 967 Afghanistan / Africa maps span (depth 1-20 texels, crisp 0-0.75)
        score = min(s / 10.0, 1.0) * 0.40 + min(crisp / 0.6, 1.0) * 0.30 + min(max(grid, 0.0), 1.0) * 0.15 + \
            min(lines / 0.6, 1.0) * 0.15
        score *= 1.0 - min(flat, 0.8)
    return dict(repeats=bool(repeats), wrap=[round(float(wrap_x), 2), round(float(wrap_y), 2)],
                edges=round(float(edge_act), 2), depth=round(s, 2), crisp=round(crisp, 3), grid=round(grid, 3),
                lines=round(lines, 3), flat=round(flat, 3), score=round(float(score), 3))


def shaded(hgt: np.ndarray) -> np.ndarray:
    gy, gx = np.gradient(hgt)
    nrm = np.stack([-gx, -gy, np.full_like(gx, 0.6)], -1)
    nrm /= np.linalg.norm(nrm, axis=-1, keepdims=True)
    l = np.array([-0.5, -0.6, 0.62])
    l /= np.linalg.norm(l)
    v = np.clip(nrm @ l, 0.0, 1.0)
    ao = np.clip(0.5 + (hgt - hgt.mean()) / (4.0 * hgt.std() + 1e-6), 0.0, 1.0)
    return (np.clip(v * (0.55 + 0.45 * ao), 0, 1) * 255).astype(np.uint8)


def usage(materials: str, hashes: str) -> dict:
    mats = json.load(open(materials))
    hs = {}
    for hf in hashes.split(","):   # several tools/fmdl_hashes.ps1 outputs (different name candidate lists)
        for k, v in json.load(open(hf, encoding="utf-8-sig")).items():
            hs.setdefault(k, v["value"] if isinstance(v, dict) else v)
    use = {}
    for model, insts in mats.items():
        for mi in insts:
            for t in mi["textures"]:
                role = NORMAL_PARAMS.get(hs.get(t["param"], ""))
                path = hs.get(t["path"])
                if role is None or path is None:
                    continue
                u = use.setdefault(path.lower(), {"models": set(), "techniques": {}, "tris": 0, "roles": set()})
                u["models"].add(model)
                tech = hs.get(mi["type"], mi["type"])
                u["techniques"][tech] = u["techniques"].get(tech, 0) + mi["tris"]
                u["tris"] += mi["tris"]
                u["roles"].add(role)
    return use


def main(tex: str, materials: str, hashes: str, out: str, pairs: str = "") -> None:
    os.makedirs(os.path.join(out, "thumbs"), exist_ok=True)
    use = usage(materials, hashes)
    # normal map -> the colour map its materials use most (written by the gallery step; optional)
    pair = {k.lower(): v for k, v in json.load(open(pairs)).items()} if pairs else {}
    rows = []
    files = []
    for root, _, fs in os.walk(tex):
        for f in fs:
            if f.endswith("_nrm.ftex"):
                files.append(os.path.join(root, f))
    files.sort()
    for k, p in enumerate(files):
        asset = "/" + os.path.relpath(p, tex).replace("\\", "/")[:-len(".ftex")]
        try:
            img = load_mip(p)
            if img is None:
                continue
            n = normals(img)
            hgt = height(n)
            m = metrics(n, hgt)
        except Exception as e:
            print("skip", asset, e)
            continue
        u = use.get(asset.lower(), {"models": set(), "techniques": {}, "tris": 0, "roles": set()})
        m.update(id=k, asset=asset, size=list(img.shape[1::-1]), models=len(u["models"]), tris=u["tris"],
                 techniques=dict(sorted(u["techniques"].items(), key=lambda kv: -kv[1])), roles=sorted(u["roles"]))
        # thumbnails: the colour map (same name, _bsm) and the shaded height
        Image.fromarray(shaded(hgt)).resize((THUMB, THUMB), Image.LANCZOS).save(os.path.join(out, "thumbs", "%d_r.jpg" % k), quality=80)
        cands = [os.path.join(tex, pair[asset.lower()].lstrip("/") + ".ftex")] if asset.lower() in pair else []
        cands += [p[:-len("_nrm.ftex")] + "_bsm.ftex", p[:-len("_nrm.ftex")] + "_bsm_alp.ftex"]
        bsm = next((c for c in cands if os.path.exists(c)), "")
        m["colour"] = bool(bsm)
        if m["colour"]:
            try:
                a = load_mip(bsm, 256)
                Image.fromarray(a[..., :3]).resize((THUMB, THUMB), Image.LANCZOS).save(os.path.join(out, "thumbs", "%d_a.jpg" % k), quality=80)
            except Exception:
                m["colour"] = False
        rows.append(m)
        if k % 100 == 0:
            print(k, "/", len(files))
    json.dump(rows, open(os.path.join(out, "scan.json"), "w"), indent=0)
    rep = sum(r["repeats"] for r in rows)
    print("%d normal maps scored, %d repeat, %d used by a scanned model -> %s" % (
        len(rows), rep, sum(1 for r in rows if r["models"]), os.path.join(out, "scan.json")))


if __name__ == "__main__":
    main(*sys.argv[1:6])
