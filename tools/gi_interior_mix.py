"""Usage (repo root): python tools/gi_interior_mix.py . tools
Interior mix test: the game's ambient x f + the voxel bounce x k (+ the screen GI as captured), and the GI's colour
saturation, scored against the truth (level, placed, |log2|, colour). Uses interior_gi.py's split."""
import os, sys
import numpy as np
repo, sp = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.join(repo, "tools")); sys.path.insert(0, sp)
sys.argv = ["gi_split.py", repo, sp]
import gi_split as gsp, gi_sweep as gs
from rtgi_score import scores, LUM
res = {}
for t in ("20261024_103702", "20261024_103725"):
    folder = os.path.join(repo, "captures", "emu", "ref_snap_%s_ours" % t)
    ss, game, share, geo = gsp.emulate_ss(folder)
    vx = np.maximum(game[..., :3] - share[..., None] * ss[..., :3], 0.0)
    d = gs.load(folder)
    H0, W0, step = d["size"][1], d["size"][0], d["step"]
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    gh, gw = game.shape[:2]
    iy, ix = np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)
    ss_t, vx_t, sh_t, a_t = ss[iy, ix, :3], vx[iy, ix], share[iy, ix], game[iy, ix, 3]
    tr = d["truth"].astype(np.float32)
    H, W = tr.shape[:2]
    vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
    room = d["valid"] & (vis < 0.5) & (d["dist"] < 25)
    for f in (1.0, 0.5, 0.3, 0.2):
        for k in (0.0, 0.3, 0.6, 1.0, 1.5):
            for sat in (1.0, 0.6):
                P = d["P"].copy(); P[2, 1] = sat
                g = np.concatenate([sh_t[..., None] * ss_t + (k / 0.3) * vx_t, a_t[..., None]], -1)
                a = gs.rebuild(dict(d, P=P, g=g, fox_amb=d["fox_amb"] * f), gi_scale=1.0).astype(np.float32)
                st = scores(tr, a, room)
                m = a[room].mean(0)
                res.setdefault((f, k, sat), []).append((st["level"], st["placed9"], st["log5"], m[0] / m[1], m[2] / m[1]))
print("truth colour: scene 1 r/g 1.25 b/g 0.84, scene 2 r/g 1.41 b/g 0.77")
print("%-28s %-12s %7s %7s %13s" % ("game ambient x f, voxel k, sat", "level s1 s2", "placed", "|log2|", "r/g, b/g (s1)"))
best = sorted(res.items(), key=lambda kv: np.mean([r[2] for r in kv[1]]))
for (f, k, sat), r in sorted(res.items()):
    r = np.array(r)
    print("f %.1f  k %.1f  sat %.1f           %4.2f %4.2f   %5.1f%%  %6.3f   %4.2f, %4.2f" % (f, k, sat, r[0, 0], r[1, 0], 100 * r[:, 1].mean(), r[:, 2].mean(), r[0, 3], r[0, 4]))
print("best by |log2|:", ["f %.1f k %.1f sat %.1f (%.3f, placed %.0f%%)" % (kk[0], kk[1], kk[2], np.mean([x[2] for x in v]), 100*np.mean([x[1] for x in v])) for kk, v in best[:4]])
