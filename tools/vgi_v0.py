"""ADR-0068 V0 (offline): voxel GI v2 against the path tracer, on the traced plugin snapshots.

Usage (repo root): python tools/vgi_v0.py [--run] [--scenes 20261025_124851,...] [--sets v2,today,skymap,contact]
                                          [--rays 128] [--passes 3] [--siderays 64] [--png <dir>]

--run   first runs the path tracer's voxel GI mode for each scene and set (tests/ref/ref_trace.cpp REF_VOXGI=1, the exe built
        by tests/ref/run_ref.bat at %TEMP%/mgsvcs_ref/ref_trace.exe) into captures/emu/ref_snap_<stamp>_ours/vg_<set>/
sets    v2       bricks on levels 0-1, the sun from the shadow-map stand-in (sun + lamp memory on levels 0-1), sky radiance
        today    whole cells, the sun traced through the voxels (the game's voxel world now), sky radiance
        skymap   v2 with the sky read as the game's voxel GI reads it (its irradiance map as radiance)
        contact  v2 with a 0.3 m contact band from the exact triangles (the ceiling of a screen-space contact pass)
        conv     v2 with a converged surface cache (2048 rays per side on the finished lit grid)
        side2    conv with the lit grid and the cache per side of 2 x 2 x 2 blocks (the game's 0.5 m radiance grid)
        side2c   side2 with the 0.3 m contact band
        bricks_vsun / cells_msun   diagnosis: v2's bricks with the sun traced through the voxels / whole cells with the
                 shadow-map sun
Per snapshot, the same quantity as the truth (ambient irradiance per traced pixel: sky + bounce, Fox's light-buffer units):
  vanilla   Fox's ambient (UPSAMPLE) x the game's AO slot (t13), as tools/ssgi_v2_s0.py
  today     what our build showed (ref_in/amb_shown.npy; meaningless on the six RT-era snapshots, whose ambient pass was ours)
  <set>:rays / rays_c2 / cone0 / cone1 / cache   the gathers of voxGiMode (see ref_trace.cpp)
Scores (tools/rtgi_score.py): level (median ratio after 9 x 9 boxes), placed (within 25 % after 9 x 9 boxes), |log2| (5 x 5),
b/g; masks: all surface pixels, covered (truth sky visibility < 0.5). Gate (ADR-0068): main-six median placed >= 55 % at level
0.85-1.15x, rooms >= 50 %, alley >= 60 %, outdoors no worse than today, cones within 10 points of rays.
"""
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0], REPO]
import gi_sweep as gs  # noqa: E402
import ssgi_v2_s0 as s0  # noqa: E402
from ref_io import Scene  # noqa: E402
from rtgi_score import scores  # noqa: E402

EXE = ARGS[ARGS.index("--exe") + 1] if "--exe" in ARGS else os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_ref", "ref_trace.exe")
SCENES = ARGS[ARGS.index("--scenes") + 1].split(",") if "--scenes" in ARGS else s0.MAIN + s0.OLD
SETS = ARGS[ARGS.index("--sets") + 1].split(",") if "--sets" in ARGS else ["v2", "today", "skymap", "contact"]
RAYS = ARGS[ARGS.index("--rays") + 1] if "--rays" in ARGS else "128"
PASSES = ARGS[ARGS.index("--passes") + 1] if "--passes" in ARGS else "3"
SIDE_RAYS = ARGS[ARGS.index("--siderays") + 1] if "--siderays" in ARGS else "64"
PNG = ARGS[ARGS.index("--png") + 1] if "--png" in ARGS else None
ENV = {"v2": {}, "today": {"REF_VG_WORLD": "today"}, "skymap": {"REF_VG_SKY": "map"}, "contact": {"REF_VG_CONTACT": "0.3"},
       "bricks_vsun": {"REF_VG_SUN": "voxel"}, "cells_msun": {"REF_VG_VCOV": "0"},   # diagnosis sets
       "conv": {"REF_VG_CACHERAYS": "2048"}, "side2": {"REF_VG_SIDE2": "1", "REF_VG_CACHERAYS": "2048"},
       "side2c": {"REF_VG_SIDE2": "1", "REF_VG_CACHERAYS": "2048", "REF_VG_CONTACT": "0.3"}}
GATHERS = ("rays", "rays_c2", "cone0", "cone1", "cache")
ROOMS = ("20261024_103702", "20261024_103725")
ALLEY = ("20261025_124851",)
OUTDOOR = ("20261023_131609", "20261023_131632", "20261023_131724")


def run(folder, name):
    env = dict(os.environ, REF_VOXGI="1", REF_VG_SIDERAYS=SIDE_RAYS, **ENV[name])
    r = subprocess.run([EXE, folder, RAYS, PASSES, "1", "vg_" + name], cwd=REPO, env=env, capture_output=True, text=True)
    if "DONE_VOXGI" not in r.stdout:
        raise RuntimeError(r.stdout[-2000:] + r.stderr[-2000:])
    return [l for l in r.stdout.splitlines() if l.startswith(("voxels:", "lit grid:", "  lit pass 2"))]


def vanilla(folder, d):
    s = Scene(folder)
    rids = s0.event_tex(folder, ("UPSAMPLE", "AMB_OURS"))
    fox = s.texture(rids["UPSAMPLE"]) if "UPSAMPLE" in rids else s.texture(rids["AMB_OURS"])
    return s0.to_trace(fox[..., :3].astype(np.float64), d, d["size"]) * d["fox_ao"][..., None]


def png(path, truth, est, v, alb):
    from PIL import Image, ImageDraw
    lt = (truth * alb) @ s0.LUM if hasattr(s0, "LUM") else (truth * alb).mean(-1)
    ex = 0.7 / max(np.percentile(lt[v], 70), 1e-6)
    tm = lambda x: (np.clip(1 - np.exp(-np.maximum(x * alb, 0) * ex), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)
    tiles = [("PATH TRACED", tm(truth))] + [(k.upper(), tm(a)) for k, a in est.items()]
    H, W = truth.shape[:2]
    sc = 480.0 / W
    w, h = int(W * sc), int(H * sc)
    cols = 3
    out = Image.new("RGB", (cols * w, ((len(tiles) + cols - 1) // cols) * (h + 18)), (0, 0, 0))
    dr = ImageDraw.Draw(out)
    for k, (name, im) in enumerate(tiles):
        x, y = (k % cols) * w, (k // cols) * (h + 18)
        out.paste(Image.fromarray(im).resize((w, h)), (x, y + 18))
        dr.text((x + 4, y + 3), name, fill=(255, 255, 255))
    out.save(path)


def main():
    if not os.path.exists(EXE):
        print("build the path tracer first: tests\\ref\\run_ref.bat (or the build step in it)")
        return
    rows = {}
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        if not os.path.exists(os.path.join(folder, "ref_out", "sky.bin")):
            print("== %s: not traced, skipped" % t)
            continue
        d = gs.load(folder)
        tr, v = d["truth"], d["valid"]
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        cov = v & (vis < 0.5)
        est = {"vanilla": vanilla(folder, d)}
        if t not in s0.OLD:
            est["today"] = d["shown"]
        for name in SETS:
            od = os.path.join(folder, "vg_" + name)
            if "--run" in ARGS or not os.path.exists(os.path.join(od, "vg_cone1.bin")):
                info = run(folder, name)
                print("   ran %s/%s: %s" % (t, name, " | ".join(x.strip() for x in info)))
            for g in GATHERS:
                if not os.path.exists(os.path.join(od, "vg_%s.bin" % g)):
                    continue
                est["%s:%s" % (name, g)] = np.fromfile(os.path.join(od, "vg_%s.bin" % g), np.float32).reshape(H, W, 3).astype(np.float64)
                if g == "cache":
                    # the cache with the game's AO slot (t13) on top, as the combine would multiply it
                    est["%s:cache_ao" % name] = est["%s:cache" % name] * d["fox_ao"][..., None]
        print("== %s: %d px, covered %.0f %%" % (t, v.sum(), 100 * cov.sum() / max(v.sum(), 1)))
        print("   %-18s %8s %6s %7s %6s %5s" % ("", "mask", "level", "placed", "|log2|", "b/g"))
        for k, a in est.items():
            for key, m in (("all", v), ("covered", cov)):
                if m.sum() < 100:
                    continue
                st = scores(tr, a, m)
                rows.setdefault(k, {}).setdefault(key, {})[t] = st
                print("   %-18s %8s %6.3f %6.1f%% %6.3f %5.2f" % (k if key == "all" else "", key, st["level"], 100 * st["placed9"],
                                                              st["log5"], st["bg"]))
        if PNG:
            os.makedirs(PNG, exist_ok=True)
            alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float64)
            show = {k: est[k] for k in ("vanilla", "today", "v2:rays", "v2:cache", "v2:cone0") if k in est}
            png(os.path.join(PNG, "vgi_v0_%s.png" % t), tr, show, v, alb)
    print("\nmedians (mask all): placed / level")
    for grp, members in (("main six", s0.MAIN), ("older six", s0.OLD), ("rooms", ROOMS), ("alley", ALLEY), ("outdoors", OUTDOOR)):
        line = []
        for k, by in rows.items():
            r = [by["all"][t] for t in members if t in by.get("all", {})]
            if r:
                line.append("%s %.1f%% %.2fx" % (k, 100 * np.median([x["placed9"] for x in r]), np.median([x["level"] for x in r])))
        if line:
            print("  %-10s " % grp + " | ".join(line))


if __name__ == "__main__":
    main()
