"""ADR-0066 S1 check (offline): the plugin's own screen-space GI v2 passes (tests/emu/ssgi2_emu.exe running
src/shaders/custom/ssgi2_cs.hlsl over <frames> frames, camera still) scored against the path tracer like S0, and the
frame-to-frame change of the last two frames (the in-game flicker gate's quantity, without DLAA).

Usage (repo root): python tools/ssgi2_s1_check.py [--scenes 20261025_124851,...] [--frames 96]
ambient = the snapshot's ambient (AMB_OURS: what the combine multiplies) x (1 - a) + rgb, at the trace resolution.
"""
import os
import shutil
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0]]
import ssgi_v2_s0 as s0  # noqa: E402
import gi_sweep as gs  # noqa: E402

EXE = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_ssgi_v2", "ssgi2_emu.exe")
SCENES = ARGS[ARGS.index("--scenes") + 1].split(",") if "--scenes" in ARGS else s0.MAIN + s0.OLD
FRAMES = int(ARGS[ARGS.index("--frames") + 1]) if "--frames" in ARGS else 96


def main():
    rows = []
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        if not os.path.exists(os.path.join(folder, "ref_out", "sky.bin")):
            continue
        d = gs.load(folder)
        tr, v = d["truth"], d["valid"]
        size, _ = s0.prepare(folder)
        W, H = size
        ours_full = np.fromfile(os.path.join(s0.WORK, "s0_%dx%d_ours.f32" % (W, H)), np.float32).reshape(H, W, 4)[..., :3]
        ours = s0.to_trace(ours_full.astype(np.float64), d, size)
        o1, o2 = os.path.join(s0.WORK, "last.f32"), os.path.join(s0.WORK, "prev.f32")
        r = subprocess.run([EXE, s0.WORK, str(W), str(H), str(FRAMES), o1, o2], cwd=REPO, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout, r.stderr)
            return
        ms = float(r.stdout.split("last frame")[1].split("ms")[0])
        ld = lambda p: s0.to_trace(np.fromfile(p, np.float32).reshape((H + 1) // 2, (W + 1) // 2, 4).astype(np.float64), d, size)
        a1, a2 = ld(o1), ld(o2)
        e1 = ours * (1.0 - a1[..., 3:4]) + a1[..., :3]
        e2 = ours * (1.0 - a2[..., 3:4]) + a2[..., :3]
        st = s0.scores(tr, e1, v)
        sh = s0.scores(tr, d["shown"], v)
        ch = np.abs(np.log2(np.maximum(e1 @ s0.LUM, 1e-6) / np.maximum(e2 @ s0.LUM, 1e-6)))[v]
        bad = (~np.isfinite(e1)).any(-1)[v].mean()
        print("== %s: S1 passes level %.2f placed %4.1f %% (today %.2f / %4.1f %%) | frame to frame > 3 %%: %.2f %% of pixels, "
              "> 1 %%: %.1f %% | %.2f ms a frame (emulator) | non-finite %.4f %%" % (
                  t, st["level"], 100 * st["placed9"], sh["level"], 100 * sh["placed9"], 100 * (2 ** ch - 1 > 0.03).mean(),
                  100 * (2 ** ch - 1 > 0.01).mean(), ms, 100 * bad))
        rows.append((t, st["level"], st["placed9"], sh["placed9"], (2 ** ch - 1 > 0.03).mean()))
    shutil.rmtree(s0.WORK, ignore_errors=True)
    for grp, members in (("main", s0.MAIN), ("old", s0.OLD)):
        rr = np.array([x[1:] for x in rows if x[0] in members])
        if len(rr):
            print("median %s (n=%d): level %.3f placed %.1f %% (today %.1f %%), flicker > 3 %%: %.2f %%" % (
                grp, len(rr), np.median(rr[:, 0]), 100 * np.median(rr[:, 1]), 100 * np.median(rr[:, 2]), 100 * np.median(rr[:, 3])))


if __name__ == "__main__":
    main()
