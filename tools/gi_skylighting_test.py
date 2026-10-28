"""Community Shaders' recipe on our rooms (2026-10-24, human: "how does nexusmods skyrimspecialedition mod 130375 handle it?").

Usage (repo root): python tools/gi_skylighting_test.py captures/emu/ref_snap_<time>_ours [...]

Community Shaders (Skyrim, GPL-3.0; source read, nothing copied): Screen Space GI (mod 130375: screen-space AO + one bounce)
plus Skylighting (mod 139352: a 3D grid of sky-visibility probes, ~0.55 m, filled over frames from the game's rain-occlusion
depth map re-rendered from a jittered sky direction each frame; the ambient is multiplied by each point's directional sky
visibility). No colour bounce comes from Skylighting. Best case of that recipe here, with an IDEAL sky occlusion (the path
tracer's own):
  A  the game's ambient x the truth's sky visibility (Skylighting on the game's fill) + our screen GI x s
  B  the truth's sky light itself (perfect sky occlusion and sky colour) + our screen GI x s
Scored like tools/gi_probe_score.py (room = truth sky visibility < 0.5, within 25 m).
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
FOLDERS = sys.argv[1:]
sys.argv = [sys.argv[0], os.path.dirname(HERE)]
import gi_screen_only as gso  # noqa: E402
import gi_sweep as gs  # noqa: E402
from rtgi_score import scores  # noqa: E402


def main():
    for folder in FOLDERS:
        name = os.path.basename(os.path.normpath(folder)).replace("ref_snap_", "")
        d = gs.load(folder)
        tr = d["truth"].astype(np.float32)
        H, W = tr.shape[:2]
        ro = os.path.join(folder, "ref_out")
        ld = lambda n: np.fromfile(os.path.join(ro, n), np.float32).reshape(H, W, 3)
        vis = ld("vis.bin")[..., 0]
        sky = ld("sky.bin")
        room = d["valid"] & (vis < 0.5) & (d["dist"] < 25)
        ss, size = gso.run_ss(folder)
        ss_t = gso.to_trace(ss, d, size)[..., :3]
        s_cap = d["P"][0, 0]
        print("== %s" % name)
        for label, base in (("A  game fill x ideal sky visibility", d["fox_amb"] * vis[..., None]),
                            ("B  ideal sky light (truth's sky term)", sky.astype(np.float64))):
            best = []
            for sv in (0.0, 2.1, 6.0, 12.0, 20.0, 30.0, 45.0):
                a = (base + ss_t * (sv / s_cap)).astype(np.float32)
                st = scores(tr, a, room)
                best.append((st["placed9"], sv, st["level"], st["log5"]))
            best.sort(reverse=True)
            p, sv, lv, lg = best[0]
            print("   %-40s best: screen GI %.0f -> placed %.1f %%, level %.2f, |log2| %.2f   (no screen GI: placed %.1f %%)" % (
                label, sv, 100 * p, lv, lg, 100 * [b for b in best if b[1] == 0.0][0][0]))


if __name__ == "__main__":
    main()
