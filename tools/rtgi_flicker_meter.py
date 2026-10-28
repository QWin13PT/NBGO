"""RTGI v2 stability at the in-game flicker meter's thresholds (3 % / 10 % of the ambient), not the ADR-0056 gate's 25 %.
Perturbations: still view (last two frames), keys (E moved 1-2 cm), jitter (every traced point slid a quarter half-res pixel
along its own surface, a stand-in for DLAA's sub-pixel camera jitter; silhouettes are left unmoved, so this is a lower bound).
    python tools/rtgi_flicker_meter.py <prepared snapshot folder> [<more folders>]   (2026-10-22, analysis/rtgi_v3_design.md 1.1)
"""
import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import rt_stability as rs  # noqa: E402

BANDS = ((0, 10), (10, 50), (50, 200), (200, 1e9))


def jittered_positions(ri, W, H, pitch):
    full = np.fromfile(os.path.join(ri, "ig_pos.bin"), np.float32).reshape(H + 1, pitch, 4)   # + the extra row
    pos = full[:H, :W].copy()
    p00 = pos[:-1, :-1]
    p10 = pos[:-1, 1:]
    p01 = pos[1:, :-1]
    p11 = pos[1:, 1:]
    f = 0.25
    blend = (1 - f) * (1 - f) * p00 + f * (1 - f) * p10 + (1 - f) * f * p01 + f * f * p11
    d = np.stack([p00[..., 3], p10[..., 3], p01[..., 3], p11[..., 3]], -1)
    same = (d.min(-1) > 0) & (d.max(-1) - d.min(-1) < 0.02 * d.max(-1) + 0.02)
    out = pos.copy()
    sub = out[:-1, :-1]
    sub[same] = blend[same]
    out[:-1, :-1] = sub
    full[:H, :W] = out
    name = "stab_jitter_pos.bin"
    full.astype(np.float32).tofile(os.path.join(ri, name))
    return name, float(same.mean())


def main():
    for folder in sys.argv[1:]:
        ri = os.path.join(folder, "ref_in")
        W, H, pitch = [int(v) for v in open(os.path.join(ri, "ig_params.txt")).readline().split()[1:4]]
        d = np.fromfile(os.path.join(ri, "gi_pos.bin"), np.float32).reshape(H, W, 4)[..., 3]
        rs.make_variants(folder, "ig_vb.bin")
        jname, moved = jittered_positions(ri, W, H, pitch)
        score = os.path.join(ROOT, "tests", "rt", "rtgi2_ingame_score.py")

        def gi(tag, env_extra):
            rs.run(folder, tag, env_extra)
            import subprocess
            subprocess.run([sys.executable, score, folder, tag], check=True, capture_output=True)
            g = np.fromfile(os.path.join(folder, "rtgi_%s_g2.bin" % tag), np.float32).reshape(H, W, 4)
            gb = np.fromfile(os.path.join(folder, "rtgi_%s_b_g2.bin" % tag), np.float32).reshape(H, W, 4)
            lum = lambda x: np.where(x[..., 3] > 0, x[..., :3] @ np.array([0.2126, 0.7152, 0.0722]), np.nan)
            return lum(g), lum(gb)

        gset = {"MGSVCS_IG_VB": "ig_vb.bin", "MGSVCS_IG_LEAF": "0.6", "MGSVCS_IG_STEADY": "1", "MGSVCS_IG_STRICT": "1",
                "MGSVCS_IG_LEAFFIXED": "1"}
        g0, g0b = gi("f3_b", gset)
        gk, _ = gi("f3_k", {**gset, "MGSVCS_IG_EOFF": "0.013 0.007 0.021"})
        gj, _ = gi("f3_j", {**gset, "MGSVCS_IG_POS": jname})
        print("\n%s (%d x %d traced; jitter moved %.0f %% of the points)" % (os.path.basename(folder), W, H, 100 * moved))
        print("| perturbation | threshold | " + " | ".join("%d-%s m" % (lo, "" if hi > 1e8 else int(hi)) for lo, hi in BANDS)
              + " | all |")
        for name, a, b in (("still view", g0, g0b), ("keys 1-2 cm", g0, gk), ("jitter 1/4 px", g0, gj)):
            for thr in (0.03, 0.10, 0.25):
                cells = []
                ok = np.isfinite(a) & np.isfinite(b) & (a >= 0) & (b >= 0)
                ch = np.abs(a - b) / np.maximum(np.maximum(a, b), 1e-4) > thr
                for lo, hi in BANDS + ((0, 1e9),):
                    m = ok & (d >= lo) & (d < hi)
                    cells.append("%.2f" % (100.0 * ch[m].mean()) if m.sum() > 100 else "-")
                print("| %s | > %d %% | %s |" % (name, int(thr * 100), " | ".join(cells)))


if __name__ == "__main__":
    main()
