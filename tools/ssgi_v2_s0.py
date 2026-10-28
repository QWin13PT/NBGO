"""ADR-0066 S0 (offline): screen-space GI v2 candidates against the path tracer, on the traced plugin snapshots.

Usage (repo root): python tools/ssgi_v2_s0.py [--scenes 20261025_124851,...] [--variants A1,B1,...] [--offscreen] [--noise]
                   [--png <dir>]

Per snapshot (captures/emu/ref_snap_<stamp>_ours with ref_out from tools/ref_run.py), the same quantity as the truth
(ambient irradiance per traced pixel: sky + bounce, Fox's light-buffer units, before albedo):
  vanilla     Fox's ambient (UPSAMPLE) x the game's AO slot (t13)
  shown       what our build showed in that snapshot (ref_in/amb_shown.npy: the combine's ambient maths as captured)
  candidates  tests/emu/ssgi_v2_emu.exe (tests/emu/ssgi_v2_cs.hlsl) on the snapshot's inputs, then the one mix rule
              ambient = Fox's ambient x T + B (T = open share of the hemisphere, B = bounce)
Scores (tools/rtgi_score.py): level (median ratio after 9 x 9 boxes), placed (within 25 %), |log2| (5 x 5), b/g; masks:
all surface pixels, "covered" (truth sky visibility < 0.5).
--offscreen: the candidate again with the left third of the screen blanked (as if turned away), scored on the right two thirds:
how much the light there changes. --noise: the per-frame budget (4 slices / 4 rays, one pass on the converged bounce) with two
seeds: the frame-to-frame change with no history (mean |log2| after a 3 x 3 box, share of pixels > 3 %).
--fit: the same candidates with three global knobs, scored for every combination and summarised as medians over the scenes:
ambient = f x Fox's ambient x T^k + s x B (k > 1 = a stronger AO, s = bounce scale, f = Fox's fill dimmed everywhere).
"""
FIT_K = (1.0, 1.5, 2.0, 3.0)
FIT_S = (1.0, 2.0)
FIT_F = (1.0, 0.7, 0.5)
import os
import shutil
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0], REPO]
import gi_sweep as gs  # noqa: E402
from ref_io import Scene  # noqa: E402
from rtgi_score import scores, LUM, box  # noqa: E402

EXE = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_ssgi_v2", "ssgi_v2_emu.exe")
WORK = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_ssgi_v2", "work")
MAIN = ["20261025_124851", "20261024_103702", "20261024_103725", "20261023_131609", "20261023_131632", "20261023_131724"]
OLD = ["20261018_162810", "20261018_215005", "20261019_230110", "20261020_210912", "20261020_211436", "20261020_225120"]
SCENES = ARGS[ARGS.index("--scenes") + 1].split(",") if "--scenes" in ARGS else MAIN + OLD

# name: (mode, passes, reach m, steps, directions, thickness m, thickness per m, multi-bounce, backface, step exponent, ray start m)
VARIANTS = {
    "A0": (0, 3, 5.0, 20, 4, 1.0, 0.0, 1, 0, 1.0, 0.0),      # the bitmask at today's SSILVB reach / budget, new mix rule
    "A1": (0, 3, 15.0, 32, 32, 0.5, 0.02, 1, 0, 1.0, 0.0),   # gathered: 32 slices (time), 15 m
    "A1f": (0, 3, 15.0, 32, 32, 0.5, 0.02, 1, 1, 1.0, 0.0),  # A1 with the hit's front light on backfaces
    "B1": (1, 3, 15.0, 48, 64, 0.3, 0.02, 1, 0, 1.0, 0.05),  # rays, gathered: 64 rays (time), 15 m
    "B1f": (1, 3, 15.0, 48, 64, 0.3, 0.02, 1, 1, 1.0, 0.05),
}
if "--variants" in ARGS:
    VARIANTS = {k: v for k, v in VARIANTS.items() if k in ARGS[ARGS.index("--variants") + 1].split(",")}


def rgba(a):
    a = np.asarray(a, np.float32)
    if a.shape[-1] == 4:
        return a
    out = np.zeros(a.shape[:2] + (4,), np.float32)
    out[..., : a.shape[-1]] = a
    return out


def event_tex(folder, tags):
    rids, tag = {}, None
    for line in open(os.path.join(folder, "scene.txt"), encoding="utf-8", errors="replace"):
        p = line.split()
        if not p:
            continue
        if p[0] == "EVENT":
            tag = p[1]
        elif p[0] == "TEX" and tag in tags and tag not in rids:
            rids[tag] = int(p[1])
    return rids


def prepare(folder, blank_left=False):
    s = Scene(folder)
    ce, se = s.event("COMBINE"), s.event("SUN")
    depth = s.srv_texture(ce, 11)[..., 0].astype(np.float32).copy()
    H, W = depth.shape
    rids = event_tex(folder, ("UPSAMPLE", "AMB_OURS"))
    fox = s.texture(rids["UPSAMPLE"]) if "UPSAMPLE" in rids else s.texture(rids["AMB_OURS"])
    ours = s.texture(rids["AMB_OURS"]) if "AMB_OURS" in rids else fox
    ins = {"nrm": s.srv_texture(se, 0), "dif": s.srv_texture(ce, 9), "alb": s.srv_texture(ce, 8), "fox": fox, "ours": ours}
    if blank_left:
        depth[:, : W // 3] = 0.0
        for k in ("dif", "fox", "ours"):
            ins[k] = ins[k].copy()
            ins[k][:, : W // 3] = 0.0
    os.makedirs(WORK, exist_ok=True)
    tag = os.path.join(WORK, "s0_%dx%d_" % (W, H))
    depth.tofile(tag + "depth.f32")
    for k, v in ins.items():
        rgba(v).tofile(tag + k + ".f32")
    s.cb(ce, "cPSScene").astype(np.float32)[:30].tofile(os.path.join(WORK, "s0_scene.f32"))
    return (W, H), fox


def run(size, var, seed=1, passes=None, dirs=None):
    mode, ps, reach, steps, nd, thick, tpm, mb, bf, sexp, start = var
    p = np.array([reach, steps, dirs or nd, thick, tpm, mb, bf, seed, sexp, start, 0, 0], np.float32)
    p.tofile(os.path.join(WORK, "s0_params.f32"))
    out = os.path.join(WORK, "o.f32")
    r = subprocess.run([EXE, WORK, str(size[0]), str(size[1]), str(passes or ps), str(mode), out], cwd=REPO,
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(r.stdout + r.stderr)
    ms = float(r.stdout.split("last pass")[1].split("ms")[0]) if "last pass" in r.stdout else -1.0
    W, H = size
    return np.fromfile(out, np.float32).reshape((H + 1) // 2, (W + 1) // 2, 4).astype(np.float64), ms


def to_trace(img, d, size):
    W0, H0 = size
    step = d["step"]
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    gh, gw = img.shape[:2]
    return img[np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)]


def main():
    rows = {}
    tiles = []
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        if not os.path.exists(os.path.join(folder, "ref_out", "sky.bin")):
            print("== %s: not traced, skipped" % t)
            continue
        d = gs.load(folder)
        tr = d["truth"]
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        v = d["valid"]
        cov = v & (vis < 0.5)
        size, fox_full = prepare(folder)
        fox = to_trace(fox_full[..., :3].astype(np.float64), d, size)
        est = {"vanilla": fox * d["fox_ao"][..., None], "shown": d["shown"]}
        info = {}
        outs = {}
        for name, var in VARIANTS.items():
            o, ms = run(size, var)
            o = to_trace(o, d, size)
            outs[name] = o
            est[name] = fox * o[..., 3:4] + o[..., :3]
            info[name] = (o[..., 3][v].mean(), (o[..., :3] @ LUM)[v].mean() / max((est[name] @ LUM)[v].mean(), 1e-9), ms)
        print("== %s: %d px, covered %.0f %%; truth b/g %.2f" % (t, v.sum(), 100 * cov.sum() / v.sum(),
                                                                  tr[v].mean(0)[2] / tr[v].mean(0)[1]))
        print("   %-10s %-8s %6s %7s %6s %5s   %s" % ("", "mask", "level", "placed", "|log2|", "b/g", "open share, bounce share, GPU ms"))
        for name, a in est.items():
            for key, m in (("all", v), ("covered", cov)):
                if m.sum() < 1000:
                    continue
                st = scores(tr, a, m)
                mm = a[m].mean(0)
                extra = "   T %.2f, B %.0f %%, %.2f ms" % (info[name][0], 100 * info[name][1], info[name][2]) if (
                    name in info and key == "all") else ""
                print("   %-10s %-8s %6.3f %6.1f%% %6.3f %5.2f%s" % (name, key, st["level"], 100 * st["placed9"], st["log5"],
                                                                  mm[2] / max(mm[1], 1e-9), extra))
                rows.setdefault((name, key), []).append((t, st["level"], st["placed9"], st["log5"]))
        if "--fit" in ARGS:
            for name, var in VARIANTS.items():
                o = outs[name]
                for k in FIT_K:
                    for sb in FIT_S:
                        for f in FIT_F:
                            a = f * fox * o[..., 3:4] ** k + sb * o[..., :3]
                            for key, m in (("all", v), ("covered", cov)):
                                if m.sum() >= 1000:
                                    st = scores(tr, a, m)
                                    rows.setdefault(("%s k%.1f s%.0f f%.1f" % (name, k, sb, f), key), []).append(
                                        (t, st["level"], st["placed9"], st["log5"]))
        best = max(VARIANTS, key=lambda k: scores(tr, est[k], v)["placed9"]) if VARIANTS else None
        if "--offscreen" in ARGS and best is not None:
            size_b, _ = prepare(folder, blank_left=True)
            ob, _ = run(size_b, VARIANTS[best])
            ob = to_trace(ob, d, size)
            prepare(folder)   # restore the full inputs for later runs
            a_cut = fox * ob[..., 3:4] + ob[..., :3]
            right = v.copy()
            right[:, : int(W / 3 + 8)] = False
            ch = np.abs(np.log2(np.maximum(a_cut @ LUM, 1e-6) / np.maximum(est[best] @ LUM, 1e-6)))[right]
            print("   off screen (left third blanked), %s on the right two thirds: placed %.1f -> %.1f %%; changes > 3 %% on %.1f %%,"
                  " > 10 %% on %.1f %% of the pixels" % (best, 100 * scores(tr, est[best], right)["placed9"],
                                                         100 * scores(tr, a_cut, right)["placed9"], 100 * (2 ** ch - 1 > 0.03).mean(),
                                                         100 * (2 ** ch - 1 > 0.10).mean()))
        if "--noise" in ARGS:
            for name, var in VARIANTS.items():
                budget = 4
                a1, _ = run(size, var, seed=11, dirs=budget)
                a2, _ = run(size, var, seed=12, dirs=budget)
                e1 = fox * to_trace(a1, d, size)[..., 3:4] + to_trace(a1, d, size)[..., :3]
                e2 = fox * to_trace(a2, d, size)[..., 3:4] + to_trace(a2, d, size)[..., :3]
                f = np.abs(np.log2(np.maximum(box(e1 @ LUM, 3), 1e-6) / np.maximum(box(e2 @ LUM, 3), 1e-6)))[v]
                print("   noise %s at %d directions a frame, no history: mean |log2| %.3f, pixels > 3 %%: %.1f %%" % (
                    name, budget, f.mean(), 100 * (2 ** f - 1 > 0.03).mean()))
        alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
        tiles.append((t, [("PATH TRACED", tr), ("VANILLA", est["vanilla"]), ("SHOWN (TODAY)", est["shown"])] +
                      [(k, est[k]) for k in VARIANTS], alb, v))
    shutil.rmtree(WORK, ignore_errors=True)
    print("\nmedian over the scenes (main = the six 2026-10-23..25 snapshots; old = the six 10-18..20):")
    for (name, key), r in rows.items():
        for grp, members in (("main", MAIN), ("old", OLD)):
            rr = np.array([x[1:] for x in r if x[0] in members])
            if len(rr):
                print("   %-10s %-8s %-4s n=%d level %.3f placed %5.1f %% |log2| %.3f" % (
                    name, key, grp, len(rr), np.median(rr[:, 0]), 100 * np.median(rr[:, 1]), np.median(rr[:, 2])))
    if "--fit" in ARGS:
        for grp, members in (("main", MAIN), ("old", OLD), ("all twelve", MAIN + OLD)):
            cand = []
            for (name, key), r in rows.items():
                if key != "all" or " k" not in name:
                    continue
                rr = np.array([x[1:] for x in r if x[0] in members])
                if len(rr) == len([m for m in members if m in SCENES]) and len(rr):
                    cand.append((np.median(rr[:, 1]), name, np.median(rr[:, 0]), np.median(rr[:, 2]), rr[:, 1].min()))
            cand.sort(reverse=True)
            print("best fitted (median placed over %s):" % grp)
            for pl, name, lv, lg, mn in cand[:8]:
                print("   %-22s placed %5.1f %% (worst scene %5.1f %%) level %.3f |log2| %.3f" % (name, 100 * pl, 100 * mn, lv, lg))
    if "--png" in ARGS and tiles:
        from PIL import Image, ImageDraw
        out_dir = ARGS[ARGS.index("--png") + 1]
        os.makedirs(out_dir, exist_ok=True)
        w, h = 384, 216
        cols = max(len(r) for _, r, _, _ in tiles)
        im = Image.new("RGB", (w * cols, h * len(tiles)))
        dr = ImageDraw.Draw(im)
        for ri, (name, row, alb, v) in enumerate(tiles):
            ref = (row[0][1] * alb) @ LUM
            ex = 0.6 / max(np.percentile(ref[v], 80), 1e-9)
            for ci, (lab, img) in enumerate(row):
                rgb = np.clip(1 - np.exp(-np.maximum(img * alb, 0) * ex), 0, 1) ** (1 / 2.2)
                im.paste(Image.fromarray((rgb * 255).astype(np.uint8)).resize((w, h), Image.BILINEAR), (ci * w, ri * h))
                dr.rectangle([ci * w, ri * h, ci * w + 7 * len(lab) + 10, ri * h + 15], fill=(0, 0, 0))
                dr.text((ci * w + 5, ri * h + 2), lab if ci else "%s %s" % (lab, name), fill=(255, 230, 0))
        p = os.path.join(out_dir, "ssgi_v2_s0.jpg")
        im.save(p, quality=88)
        print("wrote", p)


if __name__ == "__main__":
    main()
