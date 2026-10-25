"""How does Fox lay out its grass copies? Reads the CSV of tools/rdc_grass_origin.py (one row per instance: world rows
m0..m2 as 3x4, sway phase / strength) and prints, per mesh (index count): copies, scale, yaw, tilt, spacing pattern.

Spacing: Clark-Evans ratio R = mean nearest-neighbour distance / (0.5 / sqrt(density)) on the copies' x/z inside their
draw's bounding box: R ~ 1 random (white noise), R > 1.3 even (jittered grid / Poisson disk), R < 1 clumped.
Grid test: the fractional part of x / cell for candidate cells (a jittered grid piles up there).

  python tools\\grass_layout_stats.py <csv>
"""

from __future__ import annotations

import sys

import numpy as np


def main(path):
    d = np.genfromtxt(path, delimiter=",", names=True)
    m = np.stack([d["m%d%d" % (r, k)] for r in range(3) for k in range(4)], 1).reshape(-1, 3, 4)
    pos = m[:, :, 3]
    lin = m[:, :, :3]
    scale = np.linalg.norm(lin, axis=1)            # column lengths: x, y, z scale of the copy
    up = lin[:, :, 1] / np.maximum(scale[:, 1:2], 1e-9)
    tilt = np.degrees(np.arccos(np.clip(up[:, 1], -1, 1)))
    yaw = np.degrees(np.arctan2(lin[:, 2, 0], lin[:, 0, 0]))
    print("copies %d, draws %d" % (len(d), len(np.unique(d["eid"]))))
    print("x %.1f..%.1f  y %.2f..%.2f  z %.1f..%.1f" % (pos[:, 0].min(), pos[:, 0].max(), pos[:, 1].min(),
                                                         pos[:, 1].max(), pos[:, 2].min(), pos[:, 2].max()))
    # duplicates: the same copy drawn twice (two-part meshes share an instance range)
    key = np.round(pos, 3)
    _, first = np.unique(np.c_[key, d["idx"]], axis=0, return_index=True)
    print("unique (position, mesh) %d" % len(first))
    for idx in np.unique(d["idx"]):
        s = d["idx"] == idx
        n = int(s.sum())
        sc = scale[s]
        print("\nmesh idx %3d: copies %5d draws %3d" % (idx, n, len(np.unique(d["eid"][s]))))
        print("  scale x %.2f..%.2f (median %.2f)  y %.2f..%.2f (median %.2f)  uniform %s" % (
            sc[:, 0].min(), sc[:, 0].max(), np.median(sc[:, 0]), sc[:, 1].min(), sc[:, 1].max(), np.median(sc[:, 1]),
            bool(np.allclose(sc[:, 0], sc[:, 1], rtol=1e-3) and np.allclose(sc[:, 0], sc[:, 2], rtol=1e-3))))
        h, _ = np.histogram(yaw[s], bins=8, range=(-180, 180))
        print("  yaw histogram (8 x 45 deg) %s" % h.tolist())
        print("  tilt from vertical: median %.1f deg, max %.1f deg, %.0f %% exactly upright (< 0.1 deg)" % (
            np.median(tilt[s]), tilt[s].max(), 100.0 * np.mean(tilt[s] < 0.1)))
        print("  sway phase %.2f..%.2f  strength %.2f..%.2f (distinct strengths %d)" % (
            d["phase"][s].min(), d["phase"][s].max(), d["strength"][s].min(), d["strength"][s].max(),
            len(np.unique(np.round(d["strength"][s], 3)))))
    # spacing per draw with >= 40 copies
    print("\nspacing per draw (draws with >= 40 copies):")
    rs = []
    for e in np.unique(d["eid"]):
        s = d["eid"] == e
        p = pos[s][:, [0, 2]]
        if len(p) < 40:
            continue
        p = np.unique(np.round(p, 3), axis=0)
        dd = np.linalg.norm(p[:, None] - p[None], axis=2)
        np.fill_diagonal(dd, np.inf)
        nn = dd.min(1)
        lo, hi = p.min(0), p.max(0)
        area = max((hi - lo).prod(), 1e-6)
        r = nn.mean() / (0.5 / np.sqrt(len(p) / area))
        rs.append(r)
        print("  EID %5d idx %3d copies %4d box %5.1f x %5.1f m  density %.3f /m2  nn min %.2f median %.2f m  R %.2f" % (
            e, d["idx"][s][0], len(p), hi[0] - lo[0], hi[1] - lo[1], len(p) / area, nn.min(), np.median(nn), r))
    if rs:
        print("  Clark-Evans R over draws: median %.2f (1 = random, > 1.3 = even, < 1 = clumped)" % np.median(rs))
    # grid test on all copies
    print("\ngrid test (share of copies within 5 %% of a cell line; 10 %% = no grid):")
    for cell in (0.5, 1.0, 2.0, 4.0, 8.0):
        f = np.abs(((pos[:, [0, 2]] / cell) + 0.5) % 1.0 - 0.5)
        print("  cell %.1f m: x %.1f %%  z %.1f %%" % (cell, 100 * np.mean(f[:, 0] < 0.05), 100 * np.mean(f[:, 1] < 0.05)))


if __name__ == "__main__":
    main(sys.argv[1])
