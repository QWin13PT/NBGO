"""ADR-0064 amendment 13: does the game's own voxel world (occupancy + 6 cm bricks, saved by a Home snapshot) let the probes'
rays through walls that the snapshot's triangles close?

From the offline prototype's probe positions (ref_trace REF_PROBES ... REF_PROBE_EXPORT=voxexp: gpu_probes.bin, eye-relative,
placed and on), the same rays are marched through
  game      the snapshot's pg_occ.bin + pg_brick.bin (toroidal slots, the PGVOX origins), as probe_update_cs.hlsl reads them:
            an occupied cell on levels 0-1 with brick bits is solid only where its 6 cm piece is set, with none it is solid
  game-cell the same occupancy with every occupied cell solid (no bricks)
  offline   the prototype's own voxelization of the snapshot's triangles (gpu_occ.bin + gpu_brick.bin, same rules)
and the share of rays that leave the voxel world (the sky) is compared per probe. A point march (a quarter of a 6 cm piece
on levels 0-1, a quarter cell beyond), not the exact cell walk: the two worlds are read the same way.

    python tools/probe_voxel_leak_check.py captures/emu/ref_snap_<stamp>_ours [probe_out_vexp/voxexp] [rays]
"""

import os
import sys

import numpy as np

VC = 128 * 64 * 128
DIMS = np.array([128, 64, 128])
CELLS = np.array([0.25, 0.5, 1.0, 2.0, 4.0, 8.0])


def fib(n):
    i = np.arange(n) + 0.5
    z = 1.0 - 2.0 * i / n
    r = np.sqrt(np.maximum(1.0 - z * z, 0.0))
    phi = np.arange(n) * 2.39996323
    return np.stack([r * np.cos(phi), z, r * np.sin(phi)], -1)


class World:
    def __init__(self, occ_bytes, brick_u32, org, toroidal, eye):
        self.bits = np.unpackbits(np.frombuffer(occ_bytes, np.uint8), bitorder="little")
        b = brick_u32.reshape(-1, 2).astype(np.uint64)
        self.brick = b[:, 0] | (b[:, 1] << np.uint64(32))
        self.org = org            # per level: window cell 0 (toroidal: world cell index) or eye-relative origin (m)
        self.toroidal = toroidal
        self.eye = eye
        self.use_bricks = True

    def solid(self, p):
        """p: N x 3 eye-relative points -> solid (bool), level of the answer (-1 = outside every level)."""
        n = len(p)
        out = np.zeros(n, bool)
        lev = np.full(n, -1)
        todo = np.ones(n, bool)
        for L in range(6):
            if not todo.any():
                break
            cell = CELLS[L]
            if self.toroidal:
                wc = np.floor((p + self.eye) / cell).astype(np.int64)
                c = wc - self.org[L]
                inside = todo & np.all((c >= 0) & (c < DIMS), 1)
                s = wc & (DIMS - 1)
                idx = L * VC + (s[:, 2] * 64 + s[:, 1]) * 128 + s[:, 0]
                g = (p + self.eye) / cell - wc
            else:
                gg = (p - self.org[L]) / cell
                c = np.floor(gg).astype(np.int64)
                inside = todo & np.all((c >= 0) & (c < DIMS), 1)
                cc = np.clip(c, 0, DIMS - 1)
                idx = L * VC + (cc[:, 2] * 64 + cc[:, 1]) * 128 + cc[:, 0]
                g = gg - c
            k = np.where(inside)[0]
            if len(k) == 0:
                continue
            todo[k] = False
            lev[k] = L
            occ = self.bits[idx[k]] != 0
            sol = occ.copy()
            if L < 2 and self.use_bricks:
                bm = self.brick[idx[k] - L * VC + L * VC]   # bricks are laid out per level the same way
                has = bm != 0
                sb = np.clip(np.floor(g[k] * 4.0).astype(np.int64), 0, 3)
                bit = ((sb[:, 2] * 4 + sb[:, 1]) * 4 + sb[:, 0]).astype(np.uint64)
                piece = ((bm >> bit) & np.uint64(1)) != 0
                sol = occ & (~has | piece)
            out[k] = sol
        return out, lev


def march(world, origins, dirs, tmax=400.0):
    n = len(origins)
    t = np.zeros(n)
    alive = np.ones(n, bool)
    sky = np.zeros(n, bool)
    hit = np.zeros(n, bool)
    for _ in range(6000):
        k = np.where(alive)[0]
        if len(k) == 0:
            break
        p = origins[k] + dirs[k] * t[k, None]
        sol, lev = world.solid(p)
        out = lev < 0
        sky[k[out]] = True
        hit[k[sol & ~out]] = True
        alive[k[out | sol]] = False
        step = np.where(lev < 2, CELLS[np.maximum(lev, 0)] / 16.0, CELLS[np.maximum(lev, 0)] / 4.0)
        t[k] += step
        far = t > tmax
        sky[alive & far] = True
        alive &= ~far
    return sky, hit


def main():
    snap = sys.argv[1]
    sub = sys.argv[2] if len(sys.argv) > 2 else os.path.join("probe_out_vexp", "voxexp")
    rays = int(sys.argv[3]) if len(sys.argv) > 3 else 128
    ex = os.path.join(snap, sub)
    eye = None
    org = np.zeros((6, 3), np.int64)
    for line in open(os.path.join(snap, "scene.txt"), encoding="utf-8", errors="replace"):
        q = line.split()
        if len(q) > 1 and q[0] == "PGVOX" and q[1] == "eye":
            eye = np.array([float(q[2]), float(q[3]), float(q[4])])
        elif len(q) > 1 and q[0] == "PGVOX" and q[1] == "org":
            org[int(q[2])] = [int(q[3]), int(q[4]), int(q[5])]
    game = World(open(os.path.join(snap, "pg_occ.bin"), "rb").read(),
                 np.fromfile(os.path.join(snap, "pg_brick.bin"), np.uint32), org, True, eye)
    lv = {}
    for line in open(os.path.join(ex, "gpu_scene.txt")):
        q = line.split()
        if q and q[0] == "level":
            lv[int(q[1])] = np.array([float(q[3]), float(q[4]), float(q[5])])
    off_org = np.array([lv[L] for L in range(6)])
    offline = World(open(os.path.join(ex, "gpu_occ.bin"), "rb").read(),
                    np.fromfile(os.path.join(ex, "gpu_brick.bin"), np.uint32), off_org, False, eye)
    pr = np.fromfile(os.path.join(ex, "gpu_probes.bin"), np.float32).reshape(-1, 4)
    pr = pr[pr[:, 3] > 0.5, :3].astype(np.float64)
    nb = (game.brick != 0).sum()
    occ01 = game.bits[: 2 * VC].sum()
    print(f"game world: eye {np.round(eye, 2)}, occupied cells levels 0-1 {occ01}, with brick bits {nb} "
          f"({100.0 * nb / max(occ01, 1):.0f} %); offline occupied levels 0-1 {offline.bits[: 2 * VC].sum()}")
    d = fib(rays)
    O = np.repeat(pr, rays, 0)
    D = np.tile(d, (len(pr), 1))
    res = {}
    for name, w, ub in (("offline", offline, True), ("game", game, True), ("game-cell", game, False)):
        w.use_bricks = ub
        s0, sol0 = w.solid(pr)
        sky, hit = march(w, O, D)
        f = sky.reshape(len(pr), rays).mean(1)
        res[name] = f
        print(f"   {name:9s}: probes starting in solid {100 * sol0.mean():4.1f} % | rays to the sky {100 * sky.mean():5.1f} % "
              f"(probe median {100 * np.median(f):5.1f} %, p90 {100 * np.percentile(f, 90):5.1f} %)")
    for name in ("game", "game-cell"):
        dd = res[name] - res["offline"]
        print(f"   {name} - offline per probe: mean {100 * dd.mean():+5.1f} points, probes seeing > 10 points more sky "
              f"{100 * (dd > 0.10).mean():4.1f} %, > 25 points {100 * (dd > 0.25).mean():4.1f} %, less sky > 10 points "
              f"{100 * (dd < -0.10).mean():4.1f} %")


if __name__ == "__main__":
    main()
