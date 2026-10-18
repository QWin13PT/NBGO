"""Ridgeback: give the Ground Zeroes dog's ears a hanging pose in the model itself (B4).

The GZ model's rest pose holds both ears straight out to the side (ear bones SKL_610 -> 611 and 620 -> 621 point along
+-x at y ~0.35); GZ's cutscene animation folded them down. D-Dog's animations never move those bones, so in game the
ears stood out like wings (human 2026-10-18, compared with Nexus mod 472's screenshots: drop ears hanging beside the
head). Here every vertex weighted to an ear bone turns about the ear's root on the skull edge, by DROP degrees times
that weight, about the dog's forward axis (z): the ear hangs down with a slight outward lean; normals and tangents turn
with it (half floats, w kept). Positions only change for ear vertices; the file size stays the same.

Usage (from tools/ridgeback_build.py, before the ear vertices are rebound to the head):
    hang_ears(Fmdl) -> number of vertices moved
"""
from __future__ import annotations

import numpy as np

EAR_BONES = {64: +1, 65: +1, 66: -1, 67: -1}   # SKL_610/611 (left, +x) and SKL_620/621 (right, -x): side sign
DROP = 78.0          # degrees down from straight out
ROOT_X = 0.088       # the skull's half-width at the ear (measured: 0.089 at y 0.30)
ROOT_Y = 0.347       # the ear bones' height


def _rot(v: np.ndarray, ang: np.ndarray) -> np.ndarray:
    """rotate (n, 3) vectors about z by per-vertex angles (radians)"""
    c, s = np.cos(ang), np.sin(ang)
    return np.stack([v[:, 0] * c - v[:, 1] * s, v[:, 0] * s + v[:, 1] * c, v[:, 2]], 1)


def _f16(f, m, usage):
    addr, stride, _ = m["elems"][usage]
    n = m["nverts"]
    raw = np.lib.stride_tricks.as_strided(np.frombuffer(f.d, np.uint8, count=stride * (n - 1) + 8, offset=addr),
                                          shape=(n, 8), strides=(stride, 1)).copy()
    return addr, stride, raw.view(np.float16).reshape(n, 4).astype(np.float32)


def hang_ears(f) -> int:
    moved = 0
    for m in f.meshes():
        bones, w = f.skin(m)
        side = np.zeros(len(bones))
        share = np.zeros(len(bones))
        for b, sgn in EAR_BONES.items():
            wb = (w * (bones == b)).sum(1)
            share += wb
            side += wb * sgn
        sel = share > 0
        if not sel.any():
            continue
        sgn = np.where(side >= 0, 1.0, -1.0)
        ang = np.radians(-DROP) * share * sgn          # left ear (+x) turns clockwise seen from the front, right mirrored
        p = f.positions(m).astype(np.float64)
        root = np.stack([sgn * ROOT_X, np.full(len(p), ROOT_Y), p[:, 2]], 1)
        q = p.copy()
        q[sel] = root[sel] + _rot(p[sel] - root[sel], ang[sel])
        addr, stride, _ = m["elems"][0]
        for v in np.nonzero(sel)[0]:
            f.d[addr + v * stride: addr + v * stride + 12] = q[v].astype(np.float32).tobytes()
        for usage in (2, 14):   # normal, tangent: same turn (w kept)
            if usage not in m["elems"]:
                continue
            a2, s2, nv = _f16(f, m, usage)
            nv[sel, :3] = _rot(nv[sel, :3], ang[sel])
            for v in np.nonzero(sel)[0]:
                f.d[a2 + v * s2: a2 + v * s2 + 8] = nv[v].astype(np.float16).tobytes()
        moved += int(sel.sum())
    return moved
