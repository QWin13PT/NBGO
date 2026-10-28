"""ADR-0064 stability gates for the probe GI prototype (tests/ref/ref_trace.cpp REF_PROBES), inside the room mask.

Usage (repo root):
  python tools/gi_probe_stability.py noise  <snapshot> <out seed A> <out seed B> <rays per run>
  python tools/gi_probe_stability.py jitter <snapshot> <out made with REF_PROBE_JITTER=1>
  python tools/gi_probe_stability.py view   <snapshot> <out, voxels from every triangle> <out, voxels from REF_PROBE_VOXMASK>
  python tools/gi_probe_stability.py leak   <snapshot> <out> [<out> ...]
  python tools/gi_probe_stability.py walk   <snapshot> <out> <out, REF_PROBE_SHIFT=0.5,0,0.5> [<out, other seed>]

noise:  two runs that differ only in the seed give each pixel's single-frame noise s (|A - B| / sqrt 2, relative to the
        mean). An in-game blend with time constant tau at 60 fps (alpha = 1 - exp(-1 / (60 tau))) fed N rays per probe per
        frame moves a still pixel by about alpha * s * sqrt(N0 / N) per frame; counted: pixels whose change is > 3 % / > 1 %.
jitter: probe_irr.bin vs probe_irr_j.bin (each pixel's point a quarter of the way to its right neighbour: DLAA's jitter).
view:   the voxel world from all triangles vs only the camera's draws (the G-buffer: what the game would voxelize while
        looking this way); the pixels' change and both runs' score against the truth.
walk:   the probe grid moved by half a cell (a camera that moved and a grid that did not scroll by whole cells: the worst
        case); the same run with another seed shows how much of that difference is ray noise.
leak:   light where the truth has none: room pixels more than 2x (and 4x) the truth after 9 x 9 boxes, overall and on
        creases (within 6 px of a normal break > 35 deg: the inside corners where a wall meets the floor or the roof).
Room mask as tools/gi_probe_score.py: truth sky visibility < 0.5, within 25 m, a probe reaches the pixel; --all (outdoors,
ADR-0064 P2): every valid pixel within 25 m a probe reaches.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
ARGS = [a for a in sys.argv[1:] if a != "--all"]
ALL = "--all" in sys.argv[1:]
sys.argv = [sys.argv[0], os.path.dirname(HERE)]
import gi_sweep as gs  # noqa: E402
from rtgi_score import scores, box, LUM  # noqa: E402
from gi_probe_score import creases  # noqa: E402


def load(folder, sub, name="probe_irr.bin"):
    d = gs.load(folder)
    H, W = d["truth"].shape[:2]
    vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
    pw = np.fromfile(os.path.join(folder, sub, "probe_w.bin"), np.float32).reshape(H, W)
    room = d["valid"] & ((vis < 0.5) | ALL) & (d["dist"] < 25) & (pw > 0)
    return d, room, np.fromfile(os.path.join(folder, sub, name), np.float32).reshape(H, W, 3)


def change(a, b, room):
    la, lb = a @ LUM, b @ LUM
    m = room & (la + lb > 1e-6)
    r = np.abs(la - lb)[m] / np.maximum(0.5 * (la + lb)[m], 1e-9)
    return r, m


def main():
    mode, folder = ARGS[0], ARGS[1]
    name = os.path.basename(os.path.normpath(folder)).replace("ref_snap_", "")
    if mode == "noise":
        d, room, a = load(folder, ARGS[2])
        _, _, b = load(folder, ARGS[3])
        n0 = int(ARGS[4])
        r, m = change(a, b, room)
        s = r / np.sqrt(2.0)
        print("== %s noise: %d rays per run, single-run noise median %.1f %%, 90th pct %.1f %% (room px %d)" % (
            name, n0, 100 * np.median(s), 100 * np.percentile(s, 90), m.sum()))
        print("   %-6s %-5s %12s %12s %8s" % ("tau", "N", "px > 3 %", "px > 1 %", "mean"))
        for tau in (0.55, 0.82, 1.66, 3.32):
            al = 1.0 - np.exp(-1.0 / (60.0 * tau))
            for n in (64, 128, 256):
                c = al * s * np.sqrt(n0 / n)
                print("   %-6.2f %-5d %11.1f%% %11.1f%% %7.2f%%" % (tau, n, 100 * (c > 0.03).mean(), 100 * (c > 0.01).mean(),
                                                                    100 * c.mean()))
    elif mode == "jitter":
        d, room, a = load(folder, ARGS[2])
        _, _, b = load(folder, ARGS[2], "probe_irr_j.bin")
        r, m = change(a, b, room & np.isfinite(b).all(-1) & ((b @ LUM) > 0))
        print("== %s jitter (quarter pixel): px > 3 %% %.2f %%, > 1 %% %.2f %%, > 10 %% %.2f %%, mean %.2f %% (room px %d)" % (
            name, 100 * (r > 0.03).mean(), 100 * (r > 0.01).mean(), 100 * (r > 0.10).mean(), 100 * r.mean(), m.sum()))
        # the same with the neighbour on the same surface only (normals within ~25 deg, gap under max(5 cm, 1 % of the
        # depth)): at an edge the moved point can lie in the air between two surfaces, which no jittered pixel samples
        H, W = room.shape
        ri = os.path.join(folder, "ref_in")
        n = np.fromfile(os.path.join(ri, "px_nrm.bin"), np.float32).reshape(H, W, 3)
        p = np.fromfile(os.path.join(ri, "px_pos.bin"), np.float32).reshape(H, W, 3)
        nd = np.pad((n[:, :-1] * n[:, 1:]).sum(-1), ((0, 0), (0, 1)))
        gap = np.pad(np.linalg.norm(p[:, 1:] - p[:, :-1], axis=-1), ((0, 0), (0, 1)))
        same = ((nd > 0.9) & (gap < np.maximum(0.05, 0.01 * d["dist"])))[m]
        print("   same surface only (%.0f %% of the px): > 3 %% %.2f %%, > 1 %% %.2f %%" % (
            100 * same.mean(), 100 * (r[same] > 0.03).mean(), 100 * (r[same] > 0.01).mean()))
    elif mode == "view":
        d, room_a, a = load(folder, ARGS[2])
        _, room_b, b = load(folder, ARGS[3])
        room = room_a & room_b
        r, m = change(a, b, room)
        tr = d["truth"].astype(np.float32)
        sa, sb = scores(tr, a, room), scores(tr, b, room)
        print("== %s view (all triangles vs camera draws only): px > 3 %% %.1f %%, > 10 %% %.1f %%, mean %.1f %%" % (
            name, 100 * (r > 0.03).mean(), 100 * (r > 0.10).mean(), 100 * r.mean()))
        print("   placed %.1f %% vs %.1f %% (difference %.1f points); level %.3f vs %.3f" % (
            100 * sa["placed9"], 100 * sb["placed9"], 100 * abs(sa["placed9"] - sb["placed9"]), sa["level"], sb["level"]))
    elif mode == "walk":
        d, room_a, a = load(folder, ARGS[2])
        _, room_b, b = load(folder, ARGS[3])
        room = room_a & room_b
        r, m = change(a, b, room)
        line = "== %s walk (grid moved, %s vs %s): px > 3 %% %.2f %%, > 1 %% %.2f %%, > 10 %% %.2f %%, mean %.2f %%" % (
            name, ARGS[2], ARGS[3], 100 * (r > 0.03).mean(), 100 * (r > 0.01).mean(), 100 * (r > 0.10).mean(), 100 * r.mean())
        if len(ARGS) > 4:   # the same run with another seed: the ray noise in that difference
            _, room_c, c = load(folder, ARGS[4])
            rn, _ = change(a, c, room & room_c)
            line += " | ray noise alone (other seed): > 3 %% %.2f %%, mean %.2f %%" % (100 * (rn > 0.03).mean(), 100 * rn.mean())
        print(line)
    elif mode == "leak":
        tr = None
        for sub in ARGS[2:]:
            d, room, a = load(folder, sub)
            if tr is None:
                tr = d["truth"].astype(np.float32)
                cr = creases(folder, tr.shape[:2])
                bt = box(tr @ LUM, 9)
            ba = box(a @ LUM, 9)
            q = ba / np.maximum(bt, 1e-9)
            print("== %s leak %-22s over 2x %.1f %%, over 4x %.1f %% | on creases: over 2x %.1f %%, over 4x %.1f %%" % (
                name, sub, 100 * (q[room] > 2).mean(), 100 * (q[room] > 4).mean(), 100 * (q[room & cr] > 2).mean(),
                100 * (q[room & cr] > 4).mean()))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
