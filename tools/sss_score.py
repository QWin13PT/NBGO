"""ADR-0061 X0 (2026-10-23): the screen-space shadow jobs, offline, against the path-traced truth.

Runs the plugin's own Bend shaders (tests/emu/sss_emu.cpp, built by tests/emu/run_sss_emu.bat) on each scored snapshot's own
depth and sun constants, for each job of analysis/screen_shadows_design.md (contact as in game, mid on a half-res depth, far
on a quarter-res depth, variants of reach / thickness / reduction), and scores the sun visibility the game would show:

  today       the frame as shown (its direct light / N.L, ref_in/gi_direct.bin, as tools/rt_sun_score.py): the game's maps
              to ~100 m (with our soft filter and today's contact shadows), nothing past them
  + job       min(today, the job's mask), the job faded in from its start distance (one rule: the darker source wins)

against the truth's sun visibility (ref_out/vis.bin z; the scores of tools/rt_sun_score.py: placed = within 0.25, lit-wrong =
truth < 0.5 but estimate > 0.7, dark-wrong = the reverse), per distance band. --stability reruns each job with the depth moved
by one full-res pixel (x, then y) and counts the traced pixels in the job's range whose estimate changes by > 0.25 (a stand-in
for DLAA's sub-pixel jitter: a whole pixel is the harder test). The masks live in memory; the emulator's files are removed.

    python tools/sss_score.py [snapshot names ...] [--jobs C,M,F] [--stability] [--out analysis/x0_results.md]
"""
import argparse
import os
import subprocess
import sys
import tempfile

import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
EMU = os.path.join(tempfile.gettempdir(), "mgsvcs_sss_emu", "sss_emu.exe")
LUM = np.array([0.2125, 0.7154, 0.0721])
BANDS = ((0, 50), (50, 100), (100, 200), (200, 1e9))
SNAPS = {"20261018_215005": "river canyon, day", "20261018_162810": "desert, day", "20261020_211436": "dusk, cloudy",
         "20261020_225120": "cloudy 17:58", "20261019_230110": "shed (interior)", "20261020_210912": "fire + lamp (night)"}
# job: (label, scale, samples, thickness, reduce, start m, ramp m)
JOBS = {
    "C": ("contact as in game, unfaded", 1, 60, 0.005, 0, 0.0, 1.0),
    "M": ("mid: half res, 60", 2, 60, 0.005, 0, 30.0, 20.0),
    "Mn": ("mid: half res, 60, nearest", 2, 60, 0.005, 1, 30.0, 20.0),
    "F": ("far: quarter res, 64", 4, 64, 0.005, 0, 80.0, 40.0),
    "Fn": ("far: quarter res, 64, nearest", 4, 64, 0.005, 1, 80.0, 40.0),
    "F96": ("far: quarter res, 96, nearest", 4, 96, 0.005, 1, 80.0, 40.0),
    "Ft2": ("far: quarter res, 64, nearest, thick 2 %", 4, 64, 0.02, 1, 80.0, 40.0),
    "Ft5": ("far: quarter res, 64, nearest, thick 5 %", 4, 64, 0.05, 1, 80.0, 40.0),
    "Fh": ("far: half res, 120, nearest", 2, 120, 0.005, 1, 80.0, 40.0),
    # full resolution: no resampling (the 1-pixel test showed the reduced depths flicker, today's full-res job does not)
    "F1": ("far: full res, 60", 1, 60, 0.005, 0, 80.0, 40.0),
    "F1x": ("far: full res, 120", 1, 120, 0.005, 0, 80.0, 40.0),
    "F1y": ("far: full res, 240", 1, 240, 0.005, 0, 80.0, 40.0),
    "F1t": ("far: full res, 120, thick 2 %", 1, 120, 0.02, 0, 80.0, 40.0),
}


def load(name, W=1280, H=720):
    f = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % name)
    ri = os.path.join(f, "ref_in")
    ch = os.path.getsize(os.path.join(ri, "gi_direct.bin")) // (W * H * 4)
    direct = np.fromfile(os.path.join(ri, "gi_direct.bin"), np.float32).reshape(H, W, ch)[..., :3] @ LUM
    dist = np.load(os.path.join(ri, "px_dist.npy"))
    valid = np.load(os.path.join(ri, "valid.npy"))
    ndl = np.load(os.path.join(ri, "ndl.npy"))
    truth = np.fromfile(os.path.join(f, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 2]
    m = valid & (ndl > 0.1)
    r = direct / np.maximum(ndl, 1e-6)
    ref = np.median(r[m & (truth > 0.99) & (dist < 50)]) if (m & (truth > 0.99) & (dist < 50)).sum() > 100 else np.median(r[m])
    today = np.clip(r / max(ref, 1e-9), 0.0, 1.0)
    return dict(dist=dist, m=m, truth=truth, today=today, W=W, H=H)


def run_job(name, job, shift=(0, 0)):
    """the job's mask on the traced (half-res) grid: pixel (x, y) is full-res (2x + 1, 2y + 1) (tools/ref_prepare.py)"""
    _, scale, samples, thick, reduce, _, _ = JOBS[job]
    fox = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_fox" % name)
    out = os.path.join(tempfile.gettempdir(), "mgsvcs_sss_emu", "mask_%s_%s.bin" % (name, job))
    cmd = [EMU, fox, out, str(scale), str(samples), str(thick), str(reduce), str(shift[0]), str(shift[1]), "15"]
    res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if res.returncode != 0 or not os.path.exists(out):
        sys.exit("sss_emu failed: %s %s" % (res.stdout, res.stderr))
    line = res.stdout.strip().splitlines()[-1]
    ms = float(line.split("GPU ")[1].split(" ms")[0])
    Wf, Hf = 2560, 1440
    w, h = Wf // scale, Hf // scale
    mask = np.fromfile(out, np.float32).reshape(h, w)
    os.remove(out)
    ys, xs = np.mgrid[0:720, 0:1280]
    fx = np.clip(2 * xs + 1 + shift[0], 0, Wf - 1) // scale
    fy = np.clip(2 * ys + 1 + shift[1], 0, Hf - 1) // scale
    return np.clip(mask[np.minimum(fy, h - 1), np.minimum(fx, w - 1)], 0.0, 1.0), ms


def combine(d, job, mask):
    _, _, _, _, _, start, ramp = JOBS[job]
    wgt = np.clip((d["dist"] - start) / max(ramp, 1e-3), 0.0, 1.0)
    return np.minimum(d["today"], 1.0 - wgt * (1.0 - mask))


def score(est, truth, m):
    e, tv = est[m], truth[m]
    return (100.0 * np.mean(np.abs(e - tv) < 0.25), 100.0 * np.mean((tv < 0.5) & (e > 0.7)), 100.0 * np.mean((tv > 0.7) & (e < 0.5)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snaps", nargs="*", default=list(SNAPS))
    ap.add_argument("--jobs", default=",".join(JOBS))
    ap.add_argument("--stability", action="store_true")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    if not os.path.exists(EMU):
        sys.exit("build the emulator first: tests\\emu\\run_sss_emu.bat")
    jobs = [j for j in a.jobs.split(",") if j]
    md = []
    for name in a.snaps:
        d = load(name)
        md.append("\n**%s** (%s): placed / lit-wrong / dark-wrong %%, per distance band\n" % (name, SNAPS.get(name, "")))
        md.append("| estimate | " + " | ".join("%d-%s m" % (lo, "inf" if hi > 1e8 else "%d" % hi) for lo, hi in BANDS) +
                  " | GPU ms | jitter > 0.25 (x / y) |")
        md.append("|---|" + "---|" * (len(BANDS) + 2))

        def row(label, est, ms="", stab=""):
            cells = []
            for lo, hi in BANDS:
                mm = d["m"] & (d["dist"] >= lo) & (d["dist"] < hi)
                cells.append("%3.0f / %4.1f / %4.1f" % score(est, d["truth"], mm) if mm.sum() > 50 else "-")
            md.append("| %s | %s | %s | %s |" % (label, " | ".join(cells), ms, stab))

        row("today", d["today"])
        for j in jobs:
            mask, ms = run_job(name, j)
            est = combine(d, j, mask)
            stab = ""
            if a.stability:
                _, _, _, _, _, start, ramp = JOBS[j]
                inr = d["m"] & (d["dist"] >= start + ramp)
                ch = []
                for sh in ((1, 0), (0, 1)):
                    m2, _ = run_job(name, j, sh)
                    e2 = combine(d, j, m2)
                    ch.append(100.0 * np.mean(np.abs(e2[inr] - est[inr]) > 0.25) if inr.sum() > 50 else float("nan"))
                stab = "%.2f / %.2f %%" % tuple(ch)
            row("+ %s (%s)" % (j, JOBS[j][0]), est, "%.2f" % ms, stab)
        print("\n".join(md[-(len(jobs) + 4):]), flush=True)
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            f.write("\n".join(md) + "\n")


if __name__ == "__main__":
    main()
