"""RTGI v2 in-game check: the game's ray pass output (tests/rt/rtgi2_ingame.cpp) turned into ambient light as the game's resolve
does (rt_resolve_cs.hlsl, the takeover: bounce + sky visibility x the sky light at the bent direction), for tools/rtgi_score.py.

    python tests/rt/rtgi2_ingame_score.py captures/emu/ref_snap_<time>_ours <tag>

Reads <dir>/ig_<tag>_a.bin and _b.bin (the last two frames) and writes rtgi_<tag>_g2.bin and rtgi_<tag>_b_g2.bin (float4 per
traced pixel). The sky light: the extra row's irradiance SH (Fox's sky here; in game the resolve's own model sky).
"""

import os
import sys

import numpy as np


def unpack2(u):
    lo = (u & 0xFFFF).astype(np.uint16).view(np.float16).astype(np.float32)
    hi = (u >> 16).astype(np.uint16).view(np.float16).astype(np.float32)
    return lo, hi


def oct_decode(e):
    n = np.concatenate([e, (1.0 - np.abs(e[..., :1]) - np.abs(e[..., 1:2]))], -1)
    neg = n[..., 2] < 0
    x = np.where(neg, (1.0 - np.abs(n[..., 1])) * np.where(n[..., 0] >= 0, 1.0, -1.0), n[..., 0])
    y = np.where(neg, (1.0 - np.abs(n[..., 0])) * np.where(n[..., 1] >= 0, 1.0, -1.0), n[..., 1])
    n = np.stack([x, y, n[..., 2]], -1)
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)


def main():
    folder, tag = sys.argv[1], sys.argv[2]
    ri = os.path.join(folder, "ref_in")
    W, H, pitch = [int(v) for v in open(os.path.join(ri, "ig_params.txt")).readline().split()[1:4]]
    pos = np.fromfile(os.path.join(ri, "ig_pos.bin"), np.float32).reshape(H + 1, pitch, 4)
    sh = pos[H, 8:17, :3]
    for src, dst in (("a", "rtgi_%s_g2.bin" % tag), ("b", "rtgi_%s_b_g2.bin" % tag)):
        o = np.fromfile(os.path.join(folder, "ig_%s_%s.bin" % (tag, src)), np.uint32).reshape(H, pitch, 4)[:, :W]
        bx, by = unpack2(o[..., 0])
        vis, _sun = unpack2(o[..., 1])
        hr, hg = unpack2(o[..., 2])
        hb, _u = unpack2(o[..., 3])
        bent = oct_decode(np.stack([bx, by], -1))
        d = bent
        b = np.stack([np.full(d.shape[:2], 0.282095), 0.488603 * d[..., 1], 0.488603 * d[..., 2], 0.488603 * d[..., 0],
                      1.092548 * d[..., 0] * d[..., 1], 1.092548 * d[..., 1] * d[..., 2], 0.315392 * (3 * d[..., 2] ** 2 - 1),
                      1.092548 * d[..., 0] * d[..., 2], 0.546274 * (d[..., 0] ** 2 - d[..., 1] ** 2)], -1)
        sky = np.maximum(b @ sh, 0.0)
        E = np.stack([hr, hg, hb], -1) + np.clip(vis, 0, 1)[..., None] * sky
        valid = pos[:H, :W, 3] > 0
        E = np.where(valid[..., None] & np.isfinite(E), E, 0.0)
        bad = (~np.isfinite(np.stack([hr, hg, hb], -1))).any(-1) & valid
        out = np.concatenate([E, valid[..., None].astype(np.float32)], -1).astype(np.float32)
        out.tofile(os.path.join(folder, dst))
        print("%s: %s from ig_%s_%s.bin (non-finite pixels %d, vis mean %.3f, bounce mean %.3f)" % (
            folder, dst, tag, src, int(bad.sum()), float(vis[valid].mean()), float(np.stack([hr, hg, hb], -1)[valid].mean())))


if __name__ == "__main__":
    main()
