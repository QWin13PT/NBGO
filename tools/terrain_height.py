"""Reference implementation of Fox's terrain height lookup (NewTerrain_Depth_vs), for river v3.

Fox's terrain is a flat 32x32 grid per 64 m tile whose vertex shader reads the height from an R16_UNORM atlas
through a 128x128 tile table (VS t0 = samplerTileMapTexture, t1 = samplerHeightMapTexture). The VS math
(asm lines 3-30 of `analysis/raw/asm_river_africa_walking_216.txt`, FINDINGS "Terrain heightmap"):

    p      = grid.xy * localParam[0].xy + localParam[0].zw            (tile-table space, 0..1 over the map)
    p      = min(p, 0.999756)
    tile   = floor(tileMap.SamplePoint(p).rgb * 255.4)                (atlas tile x, y, lod; asm round_ni)
    a      = frac(p * materials[0].xy * exp2(-lod)) + tile.xy         (position inside the tile + tile index)
    h      = height.SampleLinear(a * materials[0].zw + materials[1].xy).r
    world  = (p.x, h, p.y) * localParam[1].xyz + localParam[2].xyz    (m_world is the identity for terrain)

This tool evaluates the same function at an arbitrary world (x, z) so it can be compared against the depth
buffer and against our HLSL port (src/shaders/common/river_terrain.hlsli). Inputs are a capture export made with
tools/rdc_export_draws.py on one terrain draw (captures/emu/<capture>_terrain: tex_*.bin, cb_<eid>_VS_*.bin).

  python tools/terrain_height.py captures/emu/river_africa_walking_terrain --eid 216 --at 2687.38 -1843.26
  python tools/terrain_height.py captures/emu/river_africa_walking_terrain --eid 216 \
      --verify captures/emu/river_africa_walking_river --depth-tex 2257 --scene-cb cb_14773_PS_2.bin --size 960 540

No game data is stored in the repo: the export folder is gitignored.
"""

from __future__ import annotations

import argparse
import os
import re
import sys

import numpy as np


class Terrain:
    def __init__(self, folder: str, eid: int):
        scene = open(os.path.join(folder, "scene.txt")).read()
        # TEX <id> <fmt> <w> <h> ... ; SRV VS <slot> <id> ...
        tex = {}
        for m in re.finditer(r"^TEX (\d+) \d+ (\d+) (\d+) ", scene, re.M):
            tex[int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
        srv = {int(m.group(1)): int(m.group(2)) for m in re.finditer(r"^SRV VS (\d+) (\d+) ", scene, re.M)}
        tile_id, height_id = srv[0], srv[1]
        tw, th = tex[tile_id]
        hw, hh = tex[height_id]
        self.tile = np.frombuffer(open(os.path.join(folder, "tex_%d_m0_s0.bin" % tile_id), "rb").read(),
                                  dtype=np.uint8).reshape(th, tw, 4)           # BGRA8
        self.atlas = np.frombuffer(open(os.path.join(folder, "tex_%d_m0_s0.bin" % height_id), "rb").read(),
                                   dtype="<u2").reshape(hh, hw).astype(np.float32) / 65535.0
        obj = np.frombuffer(open(os.path.join(folder, "cb_%d_VS_5.bin" % eid), "rb").read(), dtype="<f4").reshape(-1, 4)
        mat = np.frombuffer(open(os.path.join(folder, "cb_%d_VS_4.bin" % eid), "rb").read(), dtype="<f4").reshape(-1, 4)
        self.lp0 = obj[9]          # per patch (ignored here: we evaluate in map space)
        self.scale = obj[10][:3]   # localParam[1].xyz: map size in x, height range, map size in z
        self.offset = obj[11][:3]  # localParam[2].xyz: world position of the map corner / height bias
        self.m0 = mat[0]           # xy: tiles across the map, zw: atlas uv size of one tile
        self.m1 = mat[1][:2]       # atlas uv offset (half texel)
        self.tile_w, self.tile_h = tw, th
        self.atlas_w, self.atlas_h = hw, hh

    # --- atlas bilinear, wrap
    def _atlas(self, u, v):
        x = u * self.atlas_w - 0.5
        y = v * self.atlas_h - 0.5
        x0 = np.floor(x).astype(np.int64)
        y0 = np.floor(y).astype(np.int64)
        fx = x - x0
        fy = y - y0
        g = lambda xx, yy: self.atlas[yy % self.atlas_h, xx % self.atlas_w]
        return (g(x0, y0) * (1 - fx) * (1 - fy) + g(x0 + 1, y0) * fx * (1 - fy) +
                g(x0, y0 + 1) * (1 - fx) * fy + g(x0 + 1, y0 + 1) * fx * fy)

    def height(self, wx, wz):
        wx = np.asarray(wx, dtype=np.float64)
        wz = np.asarray(wz, dtype=np.float64)
        u = np.minimum((wx - self.offset[0]) / self.scale[0], 0.999756)
        v = np.minimum((wz - self.offset[2]) / self.scale[2], 0.999756)
        tx = np.clip(np.floor(u * self.tile_w).astype(np.int64), 0, self.tile_w - 1)
        ty = np.clip(np.floor(v * self.tile_h).astype(np.int64), 0, self.tile_h - 1)
        t = self.tile[ty, tx].astype(np.float64) / 255.0 * 255.4              # point sample, *255.4 like the VS
        tr, tg, lod = np.floor(t[..., 2]), np.floor(t[..., 1]), np.floor(t[..., 0])   # asm round_ni = floor
        a_u = u * self.m0[0] * np.exp2(-lod)
        a_v = v * self.m0[1] * np.exp2(-lod)
        a_u = (a_u - np.floor(a_u) + tr) * self.m0[2] + self.m1[0]
        a_v = (a_v - np.floor(a_v) + tg) * self.m0[3] + self.m1[1]
        return self._atlas(a_u, a_v) * self.scale[1] + self.offset[1]


def verify(terrain: Terrain, folder: str, depth_tex: int, scene_cb: str, w: int, h: int) -> None:
    """Unproject a depth buffer (D32S8 dump, reversed Z) and compare with the terrain function."""
    cb = np.frombuffer(open(os.path.join(folder, scene_cb), "rb").read(), dtype="<f4").reshape(-1, 4)
    view, eye, proj, pp = cb[8:11], cb[20][:3], cb[4:8], cb[21]
    raw = np.frombuffer(open(os.path.join(folder, "tex_%d_m0_s0.bin" % depth_tex), "rb").read(), dtype="<u4").reshape(h, w, 2)
    d = raw[..., 0].view("<f4")
    ys, xs = np.mgrid[0:h, 0:w]
    ndcx = (xs + 0.5) / w * 2 - 1
    ndcy = 1 - (ys + 0.5) / h * 2
    vz = pp[2] / (d - pp[3])
    vx = ndcx * vz / proj[0][0]
    vy = ndcy * vz / proj[1][1]
    wp = np.stack([vx, vy, vz], -1) @ view[:, :3] + eye       # forward-pass cPSScene: rows 8..10 = view (world -> camera)
    sel = (d > 0) & (d < 1) & (vz > 1) & (vz < 150)
    diff = wp[..., 1][sel] - terrain.height(wp[..., 0][sel], wp[..., 2][sel])
    print("pixels compared: %d" % sel.sum())
    for lim in (0.1, 0.25, 0.5, 1.0, 2.0):
        print("  |depth y - terrain y| < %.2f m: %.1f %%" % (lim, 100.0 * (np.abs(diff) < lim).mean()))
    print("  median %.3f m, p10 %.3f, p90 %.3f" % (np.median(diff), np.percentile(diff, 10), np.percentile(diff, 90)))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", help="export folder of one terrain draw (captures/emu/..._terrain)")
    ap.add_argument("--eid", type=int, required=True, help="event id of that terrain draw (cb_<eid>_VS_*.bin)")
    ap.add_argument("--at", nargs=2, type=float, metavar=("X", "Z"), help="print the terrain height at world x z")
    ap.add_argument("--verify", metavar="RIVER_EXPORT", help="folder with a depth dump + scene cbuffer to compare against")
    ap.add_argument("--depth-tex", type=int)
    ap.add_argument("--scene-cb")
    ap.add_argument("--size", nargs=2, type=int, metavar=("W", "H"))
    a = ap.parse_args()
    t = Terrain(a.folder, a.eid)
    print("map %.0f x %.0f m, height range %.2f m from %.2f, atlas %dx%d, tile table %dx%d" % (
        t.scale[0], t.scale[2], t.scale[1], t.offset[1], t.atlas_w, t.atlas_h, t.tile_w, t.tile_h))
    if a.at:
        print("height at (%.2f, %.2f) = %.3f m" % (a.at[0], a.at[1], float(t.height(a.at[0], a.at[1]))))
    if a.verify:
        if not (a.depth_tex and a.scene_cb and a.size):
            ap.error("--verify needs --depth-tex, --scene-cb and --size")
        verify(t, a.verify, a.depth_tex, a.scene_cb, a.size[0], a.size[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
