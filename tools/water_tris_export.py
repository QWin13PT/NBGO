"""Fox's water surfaces of one frame as world-space triangles, for the ground field (grass placement, offline test).

Reads a water export (tools/rdc_export_draws.py over the frame's water draws: POSITION float3 at offset 0 of slot 0,
world space) and writes <out>/water_tris.bin: N x 3 x float3 (little-endian float32), one triangle after another.

  python tools/water_tris_export.py captures/emu/africa_water captures/emu/africa_water_gbuf
Both folders are game data (gitignored).
"""

from __future__ import annotations

import os
import re
import sys

import numpy as np


def main(src: str, out: str) -> int:
    scene = open(os.path.join(src, "scene.txt")).read()
    tris = []
    for block in scene.split("\nEND"):
        m = re.search(r"^DRAW (\d+) (\d+) (\d+) (\d+) \d+ \d+ (\d)", block, re.M)
        vb = re.search(r"^VB 0 (\d+) (\d+) (\d+)", block, re.M)
        ib = re.search(r"^IB (\d+) (\d+) (\d+)", block, re.M)
        pos = re.search(r"^LAYOUT POSITION 0 6 0 0 ", block, re.M)   # R32G32B32_FLOAT at offset 0, slot 0
        if not (m and vb and ib and pos):
            continue
        eid, count, start, base, indexed = map(int, m.groups())
        vid, stride, voff = map(int, vb.groups())
        iid, ifmt, ioff = map(int, ib.groups())
        v = np.fromfile(os.path.join(src, "buf_%d.bin" % vid), dtype=np.uint8)
        idx = np.fromfile(os.path.join(src, "buf_%d.bin" % iid), dtype="<u4" if ifmt == 42 else "<u2")
        idx = idx[ioff // idx.itemsize + start: ioff // idx.itemsize + start + count].astype(np.int64) + base
        rows = v[voff + idx[:, None] * stride + np.arange(12)[None, :]]
        tris.append(rows.copy().view("<f4").reshape(-1, 3))
    if not tris:
        print("no water draws with a float3 POSITION in %s" % src)
        return 1
    a = np.concatenate(tris).astype("<f4")
    a.tofile(os.path.join(out, "water_tris.bin"))
    print("%d triangles, y %.2f..%.2f" % (len(a) // 3, a[:, 1].min(), a[:, 1].max()))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
