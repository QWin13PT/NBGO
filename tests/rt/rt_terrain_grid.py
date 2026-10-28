"""Terrain heightfield check (2026-10-21, mgsvcs_rt_terrain.h): from a snapshot's ray triangles (ref_in/ig_vb.bin, the game's
vertex flags: 1.25 = Fox's terrain), write
  ref_in/ig_terrain.bin     the grid the game bakes (rt_terrain_cs.hlsl layout: 128 x 521 float4; 512 x 512 nodes 16 m apart
                            around the origin snapped to 128 m, the 64 x 64 block maxima, the header with flags = 1 sun shadows),
                            here from the terrain triangles the frame drew (the game bakes Fox's whole terrain)
  ref_in/ig_vb_noterr.bin   the same triangles with the terrain's flag set to 0 (it casts nothing)
so tests/rt/rtgi2_ingame.exe can show whether the grid alone gives the terrain's shadows (MGSVCS_IG_VB=ig_vb_noterr.bin
MGSVCS_IG_TERR=ig_terrain.bin) and whether it adds false ones next to the triangles (MGSVCS_IG_TERR alone).
    python tests/rt/rt_terrain_grid.py captures/emu/ref_snap_<time>_ours
"""
import os
import sys

import numpy as np

N, CELL, BLOCK, NB = 512, 16.0, 8, 64
folder = sys.argv[1]
ri = os.path.join(folder, "ref_in")
vb = np.fromfile(os.path.join(ri, "ig_vb.bin"), np.float32).reshape(-1, 4)
ntri = len(vb) // 3
tri = vb[: ntri * 3].reshape(ntri, 3, 4)
terr = np.abs(tri[:, 0, 3] - 1.25) < 0.1
print("%d triangles, %d terrain" % (ntri, terr.sum()))

# grid around the origin of the ray frame (the harness's E = 0), snapped to the 128 m blocks as the game does
ox = np.floor(0.0 / (CELL * BLOCK)) * CELL * BLOCK - CELL * N / 2
oz = ox
H = np.full((N, N), -1e6, np.float32)   # [z, x]
T = tri[terr][:, :, :3]
for a, b, c in T:
    xs = np.array([a[0], b[0], c[0]])
    zs = np.array([a[2], b[2], c[2]])
    i0 = int(np.ceil((xs.min() - ox) / CELL))
    i1 = int(np.floor((xs.max() - ox) / CELL))
    j0 = int(np.ceil((zs.min() - oz) / CELL))
    j1 = int(np.floor((zs.max() - oz) / CELL))
    if i1 < i0 or j1 < j0 or i1 < 0 or j1 < 0 or i0 >= N or j0 >= N:
        continue
    i0, j0 = max(i0, 0), max(j0, 0)
    i1, j1 = min(i1, N - 1), min(j1, N - 1)
    gx, gz = np.meshgrid(ox + np.arange(i0, i1 + 1) * CELL, oz + np.arange(j0, j1 + 1) * CELL)
    # barycentric in xz
    d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
    if abs(d) < 1e-9:
        continue
    l0 = ((b[2] - c[2]) * (gx - c[0]) + (c[0] - b[0]) * (gz - c[2])) / d
    l1 = ((c[2] - a[2]) * (gx - c[0]) + (a[0] - c[0]) * (gz - c[2])) / d
    l2 = 1.0 - l0 - l1
    inside = (l0 >= -1e-4) & (l1 >= -1e-4) & (l2 >= -1e-4)
    if not inside.any():
        continue
    y = l0 * a[1] + l1 * b[1] + l2 * c[1]
    sub = H[j0:j1 + 1, i0:i1 + 1]
    sub[inside] = np.maximum(sub[inside], y[inside])
filled = H > -1e5
print("nodes with terrain: %d of %d (%.1f %%), heights %.1f .. %.1f m" % (filled.sum(), N * N, 100.0 * filled.mean(),
      H[filled].min() if filled.any() else 0, H[filled].max() if filled.any() else 0))
# block maxima over the 9 x 9 nodes bounding each block
Hp = np.pad(H, ((0, 1), (0, 1)), mode="edge")
Bm = np.full((NB, NB), -1e6, np.float32)
for bz in range(NB):
    for bx in range(NB):
        Bm[bz, bx] = Hp[bz * BLOCK:bz * BLOCK + BLOCK + 1, bx * BLOCK:bx * BLOCK + BLOCK + 1].max()
out = np.zeros((N + 8 + 1, N // 4, 4), np.float32)
out[:N] = H.reshape(N, N // 4, 4)
out[N:N + 8] = Bm.reshape(-1).reshape(8, N // 4, 4)
out[N + 8, 0] = (ox, oz, CELL, 1.0)
out[N + 8, 1] = (CELL * BLOCK, N, NB, 1.0)   # flags 1: sun shadows
out.tofile(os.path.join(ri, "ig_terrain.bin"))
vb2 = vb.copy()
t3 = np.repeat(terr, 3)
vb2[: ntri * 3][t3, 3] = 0.0
vb2.tofile(os.path.join(ri, "ig_vb_noterr.bin"))
print("wrote ig_terrain.bin (%d bytes) and ig_vb_noterr.bin" % out.nbytes)
