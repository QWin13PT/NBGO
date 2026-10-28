"""ADR-0061 X2 (2026-10-23): every lamp of the scored snapshots, the lamp shadow methods against each lamp's path-traced truth.

For each lamp draw recorded in a snapshot (scene.txt EVENT LAMP; Fox draws each lamp twice, the pair is one lamp), the lamp of
ref_in/params.txt at its position (cPSLight[3], view -> world by cPSScene rows 8..10) is traced alone with and without its shadow
rays (tests/ref/ref_trace.cpp REF_LAMP / REF_LAMP_NOSHADOW, spp 1, 0 bounces; outputs removed after use), and scored as
tools/sss_lamp_score.py does: per lamp, the share of its light (unshadowed, per pixel) on pixels whose estimate is within 0.25
of the truth ("light placed"), and the light on pixels shadowed by mistake (estimate < 0.5, truth > 0.7) or lit by mistake
(estimate > 0.7, truth < 0.5), on the pixels 0.5 m or more from the lamp (closer ones see its own housing, which the truth's
shadow ray skips by 25 cm and the game's march by its body radius). Totals weight every lamp by its light on screen.

    python tools/sss_lamp_batch.py [snapshot ...] [--out md]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sss_lamp_score as sl  # noqa: E402

ROOT = sl.ROOT
TRACER = os.path.join(tempfile.gettempdir(), "mgsvcs_ref", "ref_trace.exe")
LUM = sl.LUM
METHODS = [
    ("no shadow (no map, Lamp shadows OFF)", None),
    ("lamp march 1 m / 0.35 m / 32 (today, Lamp shadows ON)", ("lls", 1.0, 0.35, 32)),
    ("lamp march 3 m / 0.35 m / 48", ("lls", 3.0, 0.35, 48)),
    ("lamp march 3 m / 0.6 m / 48", ("lls", 3.0, 0.6, 48)),
    ("lamp march 6 m / 0.6 m / 48", ("lls", 6.0, 0.6, 48)),
    ("Bend core 60 samples", ("bend", 60, 0.005)),
    ("Bend core 120 samples", ("bend", 120, 0.005)),
]


def lamp_draws(name):
    fox = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_fox" % name)
    ri = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % name, "ref_in")
    txt = open(os.path.join(fox, "scene.txt")).read().splitlines()
    sun = [l.split()[2] for l in txt if l.startswith("EVENT SUN")][0]
    scn = [l.split()[5] for l in txt if l.startswith("CB %s cPSScene" % sun)][0]
    rot = np.fromfile(os.path.join(fox, scn), np.float32).reshape(30, 4)[8:11, :3]
    P = np.array([[float(x) for x in l.split()[2:5]] for l in open(os.path.join(ri, "params.txt")) if l.startswith("lamp")])
    out, seen = [], set()
    for l in txt:
        if not l.startswith("EVENT LAMP"):
            continue
        eid, shader = l.split()[2], l.split()[4]
        L = np.fromfile(os.path.join(fox, "cb_%s_PS_3.bin" % eid), np.float32).reshape(11, 4)
        w = rot @ L[3, :3]
        d = np.linalg.norm(P - w, axis=1)
        k = int(np.argmin(d))
        key = tuple(np.round(w, 1))
        if d[k] > 0.05 or key in seen:
            continue
        seen.add(key)
        out.append((eid, k, float(np.linalg.norm(w)), shader))
    return out


def trace(name, k, noshadow):
    f = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % name)
    tag = "ref_out_x2b%d%d" % (k, noshadow)
    env = dict(os.environ, REF_LAMP=str(k), REF_LAMP_NOSHADOW=str(noshadow))
    subprocess.run([TRACER, f, "1", "0", "1", tag], env=env, capture_output=True, text=True, check=True)
    v = np.fromfile(os.path.join(f, tag, "lamps.bin"), np.float32).reshape(720, 1280, 3) @ LUM
    shutil.rmtree(os.path.join(f, tag))
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("snaps", nargs="*", default=["20261020_210912", "20261020_211436", "20261020_225120"])
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    md = ["| snapshot / lamp | metres from camera | lamp light on screen | " + " | ".join(m[0] for m in METHODS) + " |",
          "|---|---|---|" + "---|" * len(METHODS)]
    tot = np.zeros((len(METHODS), 3))
    wsum = 0.0
    for name in a.snaps:
        ri = os.path.join(ROOT, "captures", "emu", "ref_snap_%s_ours" % name, "ref_in")
        valid = np.load(os.path.join(ri, "valid.npy"))
        pos = np.fromfile(os.path.join(ri, "px_pos.bin"), np.float32).reshape(720, 1280, 3)
        P = np.array([[float(x) for x in l.split()[2:5]] for l in open(os.path.join(ri, "params.txt")) if l.startswith("lamp")])
        for eid, k, dist, shader in lamp_draws(name):
            lit, un = trace(name, k, 0), trace(name, k, 1)
            if not (valid & (un > 0)).any():
                continue
            thr = 0.02 * np.percentile(un[valid & (un > 0)], 99)
            dl = np.linalg.norm(pos - P[k], axis=-1)
            m = valid & (un > thr) & (dl >= 0.5)
            if m.sum() < 200:
                continue
            truth = lit[m] / np.maximum(un[m], 1e-12)
            w = un[m]
            row = []
            for i, (_, meth) in enumerate(METHODS):
                if meth is None:
                    est = np.ones(m.sum())
                elif meth[0] == "lls":
                    est = sl.lls_vis(name, eid, meth[1], meth[2], meth[3])[m]
                else:
                    est = sl.bend(name, eid, meth[1], meth[2])[0][m]
                placed = (w * (np.abs(est - truth) < 0.25)).sum() / w.sum()
                darkw = (w * ((est < 0.5) & (truth > 0.7))).sum() / w.sum()
                litw = (w * ((est > 0.7) & (truth < 0.5))).sum() / w.sum()
                tot[i] += np.array([placed, darkw, litw]) * w.sum()
                row.append("%3.0f / %4.1f / %4.1f" % (100 * placed, 100 * darkw, 100 * litw))
            wsum += w.sum()
            md.append("| %s lamp %d (%s) | %.1f | %d px, %.0f %% shadowed | %s |" % (name, k, shader.replace(".hlsl", ""), dist,
                      m.sum(), 100 * np.mean(truth < 0.5), " | ".join(row)))
            print(md[-1], flush=True)
    md.append("| **all lamps, by light** | | | " + " | ".join("**%3.0f / %4.1f / %4.1f**" % tuple(100 * tot[i] / wsum)
                                                         for i in range(len(METHODS))) + " |")
    print(md[-1])
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            f.write("light placed / shadowed by mistake / lit by mistake (% of each lamp's light, pixels >= 0.5 m from it)\n\n")
            f.write("\n".join(md) + "\n")


if __name__ == "__main__":
    main()
