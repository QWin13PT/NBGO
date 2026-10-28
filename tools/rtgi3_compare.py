"""RTGI v3 vs RTGI v2 vs the path-traced truth (ADR-0058, analysis/rtgi_v3_design.md section 5.1).

    python tools/rtgi3_compare.py <prepared snapshot folder> [more] [--versions v2,r1,r2,r3] [--stability] [--path]
                                  [--png captures/results/rt] [--lag 2]

For each snapshot: runs the game's RTGI v2 (the game's settings: leaf 0.6, steady, strict, lamps, fixed leaves) and the RTGI v3
rounds (tests/rt/rtgi3_offline.cpp; %TEMP%/mgsvcs_rtgi3 from tests/rt/build_rtgi3.bat): round 1 = the light volume + per-pixel
near rays, round 2 = + RTGI v2's screen probes, round 3 = surface probes + a current-frame contact pass. 64 frames standing
still each, scored against the truth with tools/rtgi_score.py's measures (level, placed, |log2|, colour, detail, creases).
--stability: the flicker meter's tests (tools/rtgi_flicker_meter.py) for --stab-versions (v2,r3): still view, a quarter-pixel
            jitter (two runs: with and without it), the same jitter inside one run (every other frame jittered, as DLAA does:
            what a world-fixed memory meets in game; the two-run test also counts where a run happened to place its probes),
            keys shifted 1-2 cm; share of traced pixels whose ambient changes by > 3 / 10 / 25 %.
--path:     the camera-move test for --path-versions (all): the harness walks the camera (sideways a quarter of the median view
            distance, at most 1.5 m, + a 10 deg turn, over 48 frames, after 64 still frames; the snapshot's points splatted into
            each new view) WITH THE IN-GAME LAG (--lag frames, default 2: the rays run on the inputs of an older frame; what a
            version keeps per screen pixel is pushed into the frame shown as rt_resolve does, holes filled from a pyramid; what
            it keeps in the world is read at the frame shown). Every frame is compared with the frame before AT THE SAME WORLD
            POINT: what a moving camera sees change on surfaces that did not.
--png:      truth + one tile per version (lit = x albedo, and the light alone) and, with --path, an animated GIF of the walk
            (v2 | round 2 | round 3).

v3's output covers what it holds (w); the rest takes Fox's own ambient (ref_in/fox_amb.npy), as the game's far fallback would.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import rtgi_score as rs  # noqa: E402

TMP = os.environ.get("TEMP", ROOT)
EXE = os.path.join(TMP, "mgsvcs_rtgi3", "rtgi3_offline.exe")
CSO3 = os.path.join(TMP, "mgsvcs_rtgi3")
LUM = np.array([0.2126, 0.7152, 0.0722])
V2_ENV = {"MGSVCS_G3_V2": "1", "MGSVCS_G3_V2CSO": os.path.join(ROOT, "dist", "mgsvcs_shaders"), "MGSVCS_IG_LEAF": "0.6",
          "MGSVCS_IG_STEADY": "1", "MGSVCS_IG_STRICT": "1", "MGSVCS_IG_LAMPS": "1", "MGSVCS_IG_LEAFFIXED": "1"}
V3_ENV = {"MGSVCS_IG_LEAF": "0.6", "MGSVCS_IG_STRICT": "1", "MGSVCS_IG_LAMPS": "1", "MGSVCS_IG_LEAFFIXED": "1"}
# key: (run tag, label, environment, v2's packed output?)
VERSIONS = {
    "v2": ("v2g", "RTGI v2 (today)", V2_ENV, True),
    "r1": ("v3r1", "v3 round 1", {**V3_ENV, "MGSVCS_G3_ROUND": "1"}, False),
    "r2": ("v3r2", "v3 round 2", {**V3_ENV, "MGSVCS_G3_ROUND": "2"}, False),
    "r3": ("v3r3", "v3 round 3", {**V3_ENV, "MGSVCS_G3_ROUND": "3"}, False),
    # the in-game path (V3-2): round 3's result packed in RTGI v2's layout, read back through v2's conversion (must score as r3);
    # and every pixel sent down the moving-object path (the volume + the contact pass, what the game gives characters)
    "r3g": ("v3r3g", "v3 round 3, in-game output", {**V3_ENV, "MGSVCS_G3_ROUND": "3", "MGSVCS_G3_GAMEOUT": "1"}, True),
    "r3o": ("v3r3o", "v3 round 3, all as moving objects", {**V3_ENV, "MGSVCS_G3_ROUND": "3", "MGSVCS_G3_OBJTEST": "1"}, False),
}
EXTRA_ENV = {}   # --set NAME=VALUE: passed to every v3 run (tuning)
# --preset: round 3's cost presets (the RTX 4060 Laptop measures them; ray and probe counts are per frame, the same on any GPU).
# High = the harness defaults. Balanced (round 4): the volume (now only the fallback and the light at unseen hits) at a quarter of
# the rays and a quarter of the update rate, 5/8 of the probe updates per pass (half: the shed's 17 k probes updated every other
# pass, still view 0.26 -> 1.3 % > 3 %), 3 contact directions of 8, the surface memory fed by a quarter of the pixels a pass,
# the probes touched by half, the contact smoothing with 3 x 3 kernels
PRESETS = {"high": {}, "balanced": {"MGSVCS_G3_RAYS": "32", "MGSVCS_G3_INTERVALS": "8 16 24 32 48 64",
                                    "MGSVCS_G3_PBUDGET": "20480", "MGSVCS_G3_PSLICES": "3", "MGSVCS_G3_QUARTER": "1",
                                    "MGSVCS_G3_THALF": "1", "MGSVCS_G3_CSMALL": "1"}}


def dims(folder):
    W, H, pitch = [int(v) for v in open(os.path.join(folder, "ref_in", "ig_params.txt")).readline().split()[1:4]]
    return W, H, pitch


def run(folder, tag, env_extra, frames=64):
    env = dict(os.environ)
    env.update(env_extra)
    if "MGSVCS_G3_V2" not in env_extra:
        env.update(EXTRA_ENV)
    r = subprocess.run([EXE, folder, CSO3, tag, str(frames)], env=env, capture_output=True, text=True)
    if r.returncode != 0 or "DONE_RTGI3_OFFLINE" not in r.stdout:
        sys.exit("rtgi3_offline failed (%s): %s" % (tag, (r.stdout + r.stderr)[-1500:]))
    return r.stdout


def unpack2(u):
    lo = (u & 0xFFFF).astype(np.uint16).view(np.float16).astype(np.float32)
    hi = (u >> 16).astype(np.uint16).view(np.float16).astype(np.float32)
    return lo, hi


def oct_decode(e):
    n = np.concatenate([e, (1.0 - np.abs(e[..., :1]) - np.abs(e[..., 1:2]))], -1)
    neg = n[..., 2] < 0
    x = np.where(neg, (1.0 - np.abs(n[..., 1])) * np.where(n[..., 0] >= 0, 1.0, -1.0), n[..., 0])
    y = np.where(neg, (1.0 - np.abs(n[..., 0])) * np.where(n[..., 1] >= 0, 1.0, -1.0), n[..., 1])
    n = np.stack([x, y, n[..., 2]], -1)
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)


def v2_ambient(folder, packed_path, pos_file="ig_pos.bin"):
    """The game's resolve on v2's packed output (tests/rt/rtgi2_ingame_score.py): bounce + sky visibility x sky(bent)."""
    W, H, pitch = dims(folder)
    pos = np.fromfile(os.path.join(folder, "ref_in", pos_file), np.float32).reshape(H + 1, pitch, 4)
    sh = pos[H, 8:17, :3]
    o = np.fromfile(packed_path, np.uint32).reshape(H, pitch, 4)[:, :W]
    bx, by = unpack2(o[..., 0])
    vis, _ = unpack2(o[..., 1])
    hr, hg = unpack2(o[..., 2])
    hb, _ = unpack2(o[..., 3])
    d = oct_decode(np.stack([bx, by], -1))
    b = np.stack([np.full(d.shape[:2], 0.282095), 0.488603 * d[..., 1], 0.488603 * d[..., 2], 0.488603 * d[..., 0],
                  1.092548 * d[..., 0] * d[..., 1], 1.092548 * d[..., 1] * d[..., 2], 0.315392 * (3 * d[..., 2] ** 2 - 1),
                  1.092548 * d[..., 0] * d[..., 2], 0.546274 * (d[..., 0] ** 2 - d[..., 1] ** 2)], -1)
    E = np.stack([hr, hg, hb], -1) + np.clip(vis, 0, 1)[..., None] * np.maximum(b @ sh, 0.0)
    valid = pos[:H, :W, 3] > 0
    return np.where(valid[..., None] & np.isfinite(E), E, 0.0).astype(np.float32), valid


def v3_ambient(folder, raw_path):
    """v3's output where it holds the point, Fox's own ambient for the rest (the game's far fallback)."""
    W, H, pitch = dims(folder)
    raw = np.fromfile(raw_path, np.float32).reshape(H, W, 4)
    fox = np.load(os.path.join(folder, "ref_in", "fox_amb.npy")).astype(np.float32)
    w = np.clip(raw[..., 3:4], 0.0, 1.0)
    E = w * raw[..., :3] + (1.0 - w) * fox
    # sky pixels stay 0, as the truth's and v2's do: Fox's ambient there (the first version) leaked into every 5-31 px box at
    # the horizon and pulled v3's detail score down (canyon 0.34 -> per distance band the same as v2's)
    surf = np.fromfile(os.path.join(folder, "ref_in", "ig_pos.bin"), np.float32).reshape(H + 1, pitch, 4)[:H, :W, 3] > 0
    E = np.where(surf[..., None] & np.isfinite(E), E, 0.0)
    return E.astype(np.float32), raw[..., 3]


def ambient_pair(folder, ver, tag):
    """the last two still frames of a run, as ambient light"""
    if VERSIONS[ver][3]:
        return (v2_ambient(folder, os.path.join(folder, "ig_%s_a.bin" % tag))[0],
                v2_ambient(folder, os.path.join(folder, "ig_%s_b.bin" % tag))[0])
    return (v3_ambient(folder, os.path.join(folder, "v3raw_%s_a.bin" % tag))[0],
            v3_ambient(folder, os.path.join(folder, "v3raw_%s_b.bin" % tag))[0])


def save_est(folder, tag, a, b):
    """rtgi_<tag>_g2.bin (+ _b_) in rtgi_score.py's estimator format: float4, w = valid"""
    valid = np.load(os.path.join(folder, "ref_in", "valid.npy"))
    for arr, name in ((a, "rtgi_%s_g2.bin" % tag), (b, "rtgi_%s_b_g2.bin" % tag)):
        out = np.concatenate([arr, valid[..., None].astype(np.float32)], -1).astype(np.float32)
        out.tofile(os.path.join(folder, name))


def static_runs(folder, vers, log):
    cover = float("nan")
    for ver in vers:
        tag, label, env, _ = VERSIONS[ver]
        out = run(folder, tag, env)
        log.append("%s: %s" % (label, out.strip().splitlines()[-2]))
        a, b = ambient_pair(folder, ver, tag)
        save_est(folder, tag, a, b)
        if ver == "r3":
            cover = float((np.fromfile(os.path.join(folder, "v3info_%s_a.bin" % tag), np.float32).reshape(-1, 4)[:, 1] > 0.999).mean())
    return cover


TRUTH_FIXED = ("ref_out_unburied", "ref_out_unburied_s2")   # tools/ref_unbury.py
TRUTH_ORIG = ("ref_out", "ref_out_s2")


def score(folder, vers, png):
    """against the truth without its buried pixels (tools/ref_unbury.py) when it exists; rows_orig: the original truth, as
    rounds 1-3 were scored"""
    labels = [(VERSIONS[v][0], VERSIONS[v][1]) for v in vers]
    fixed = os.path.exists(os.path.join(folder, TRUTH_FIXED[0], "bounce.bin"))
    truth, est, v, alb, ns, second = rs.estimators(folder, ["%s=%s" % t for t in labels],
                                                   truth_dirs=TRUTH_FIXED if fixed else TRUTH_ORIG)
    crease = est.pop("_crease")
    name = os.path.basename(folder.rstrip("/\\")).replace("ref_snap_", "").replace("_ours", "")
    rows = []
    for k in ["game (Fox)"] + [l for _, l in labels]:
        if k in est:
            rows.append((k, rs.scores(truth, est[k], v, crease)))
    rows_ok = []
    if fixed:
        truth0, est0, v0, _, _, _ = rs.estimators(folder, ["%s=%s" % t for t in labels], truth_dirs=TRUTH_ORIG)
        c0 = est0.pop("_crease")
        for k in ["game (Fox)"] + [l for _, l in labels]:
            if k in est0:
                rows_ok.append((k, rs.scores(truth0, est0[k], v0, c0)))
    t = rs.scores(truth, truth, v)
    if png:
        images(name, truth, est, v, alb, png, [l for _, l in labels])
    return name, t, rows, rows_ok


def tm(x, e):
    return (np.clip(1 - np.exp(-np.maximum(x, 0) * e), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)


def images(name, truth, est, v, alb, out, keys):
    from PIL import Image, ImageDraw
    os.makedirs(out, exist_ok=True)
    lt = (truth * alb) @ LUM
    ex = 0.7 / max(np.percentile(lt[v], 70), 1e-6)
    ex2 = 0.7 / max(np.percentile((truth @ LUM)[v], 70), 1e-6)
    for kind, f, e in (("lit", lambda x: x * alb, ex), ("light", lambda x: x, ex2)):
        tiles = [("PATH TRACED (truth)", tm(f(truth), e))] + [(k.upper(), tm(f(est[k]), e)) for k in keys]
        w, h = 480, 270
        img = Image.new("RGB", (w * len(tiles), h), (0, 0, 0))
        dr = ImageDraw.Draw(img)
        for i, (label, arr) in enumerate(tiles):
            img.paste(Image.fromarray(arr).resize((w, h), Image.BILINEAR), (i * w, 0))
            dr.rectangle([i * w, 0, i * w + 8 * len(label) + 12, 16], fill=(0, 0, 0))
            dr.text((i * w + 6, 3), label, fill=(255, 230, 0))
        p = os.path.join(out, "rtgi3_%s_%s.jpg" % (name, kind))
        img.save(p, quality=90)
        print("  wrote %s" % p)


def changed(a, b, ok, thr):
    rel = np.abs(a - b) / np.maximum(np.maximum(a, b), 1e-4)
    return 100.0 * (rel[ok] > thr).mean()


def stability(folder, vers):
    """still / jitter / keys at 3 / 10 / 25 %"""
    W, H, pitch = dims(folder)
    import rtgi_flicker_meter as fm
    jname, _ = fm.jittered_positions(os.path.join(folder, "ref_in"), W, H, pitch)
    lum = lambda x: x @ LUM
    valid = np.load(os.path.join(folder, "ref_in", "valid.npy"))
    # the pixels the slide keeps on their surface (moved by less than 2 pixel footprints): at edges a quarter pixel shows another
    # surface (0.66 % of the shed's pixels), a change no GI can avoid
    pa = np.fromfile(os.path.join(folder, "ref_in", "ig_pos.bin"), np.float32).reshape(H + 1, pitch, 4)
    pj = np.fromfile(os.path.join(folder, "ref_in", jname), np.float32).reshape(H + 1, pitch, 4)[:H, :W]
    foot = 2.0 * abs(float(pa[H, 4, 1])) / H
    pa = pa[:H, :W]
    same_surface = np.linalg.norm(pa[..., :3] - pj[..., :3], axis=-1) < 2.0 * foot * np.maximum(pa[..., 3], 1e-3)
    res = {"_moved": 100.0 * float(1.0 - same_surface[(pa[..., 3] > 0)].mean())}
    for ver in vers:
        env = VERSIONS[ver][2]
        t0, tj, tk, ta = "st%s0" % ver, "st%sj" % ver, "st%sk" % ver, "st%sa" % ver
        run(folder, t0, env)
        a0, b0 = ambient_pair(folder, ver, t0)
        run(folder, tj, {**env, "MGSVCS_IG_POS": jname})
        aj, _ = ambient_pair(folder, ver, tj)
        run(folder, tk, {**env, "MGSVCS_IG_EOFF": "0.013 0.007 0.021"})
        ak, _ = ambient_pair(folder, ver, tk)
        # the jitter inside one run (as DLAA does it every frame): the last frame jittered, the one before not
        run(folder, ta, {**env, "MGSVCS_G3_ALTPOS": jname})
        aa_j, aa_0 = ambient_pair(folder, ver, ta)
        L0, Lb, Lj, Lk = lum(a0), lum(b0), lum(aj), lum(ak)
        ok = valid & (L0 > 0)
        res[ver] = {name: [changed(L0, x, ok & (x > 0), t) for t in (0.03, 0.10, 0.25)]
                    for name, x in (("still", Lb), ("jitter", Lj), ("keys", Lk))}
        La0, Laj = lum(aa_0), lum(aa_j)
        ok2 = valid & (La0 > 0) & (Laj > 0) & same_surface
        res[ver]["jitter in a run"] = [changed(La0, Laj, ok2, t) for t in (0.03, 0.10, 0.25)]
        cleanup_tags(folder, [t0, tj, tk, ta])
    return res


def camera_path(folder, vers, png, lag, nframes=48):
    """the walk (tests/rt/rtgi3_offline.cpp MGSVCS_G3_WALK, after 64 still frames, MGSVCS_G3_LAG): each frame against the one
    before AT THE SAME WORLD POINT; the per-frame rows in walk_<tag>.txt, every 2nd frame (ambient x albedo, half size) in
    walkimg_<tag>.bin"""
    W, H, _ = dims(folder)
    # the walk scales with the scene: a quarter of the median view distance sideways, at most 1.5 m (the shed is 2 m across)
    side = min(1.5, 0.25 * float(np.median(np.load(os.path.join(folder, "ref_in", "px_dist.npy")))))
    walk = {"MGSVCS_G3_WALK": "%.3f 10 %d 64" % (side, nframes), "MGSVCS_G3_LAG": str(lag)}
    out = {}
    imgs = {}
    for ver in vers:
        tag = "wk%s" % ver
        log = run(folder, tag, {**VERSIONS[ver][2], **walk})
        line = [l for l in log.splitlines() if l.startswith("WALK")]
        out[ver] = (np.atleast_2d(np.loadtxt(os.path.join(folder, "walk_%s.txt" % tag))), line)
        raw = np.fromfile(os.path.join(folder, "walkimg_%s.bin" % tag), np.float32)
        imgs[ver] = raw.reshape(-1, H // 2, W // 2, 3)
        for f in ("walk_%s.txt" % tag, "walkimg_%s.bin" % tag):
            if os.path.exists(os.path.join(folder, f)):
                os.remove(os.path.join(folder, f))
    if png:
        gif(folder, {k: imgs[k] for k in ("v2", "r2", "r3") if k in imgs}, png, side, lag)
    return out, side


def gif(folder, imgs, out, side, lag):
    from PIL import Image, ImageDraw
    name = os.path.basename(folder.rstrip("/\\")).replace("ref_snap_", "").replace("_ours", "")
    keys = list(imgs)
    ref = imgs[keys[-1]]
    l = ref[len(ref) // 2] @ LUM
    ex = 0.7 / max(np.percentile(l[l > 0], 70), 1e-6)
    names = {"v2": "RTGI V2 (TODAY)", "r1": "V3 ROUND 1", "r2": "V3 ROUND 2", "r3": "V3 ROUND 3"}
    frames = []
    for f in range(min(len(imgs[k]) for k in keys)):
        tiles = []
        for k in keys:
            im = Image.fromarray(tm(imgs[k][f], ex))
            ImageDraw.Draw(im).text((6, 3), "%s  walking %.2f m + 10 deg, lag %d, frame %d" % (names[k], side, lag, 2 * f),
                                    fill=(255, 230, 0))
            tiles.append(im)
        img = Image.new("RGB", (tiles[0].width * len(tiles), tiles[0].height))
        for i, t in enumerate(tiles):
            img.paste(t, (i * t.width, 0))
        frames.append(img)
    p = os.path.join(out, "rtgi3_%s_walk.gif" % name)
    frames[0].save(p, save_all=True, append_images=frames[1:], duration=100, loop=0)
    print("  wrote %s" % p)


def cleanup_tags(folder, tags):
    for t in tags:
        for f in ("v3raw_%s_a.bin", "v3raw_%s_b.bin", "v3full_%s_a.bin", "v3info_%s_a.bin", "rtgi_%s_g2.bin", "rtgi_%s_b_g2.bin",
                  "ig_%s_a.bin", "ig_%s_b.bin"):
            q = os.path.join(folder, f % t)
            if os.path.exists(q):
                os.remove(q)


def cleanup(folder):
    """this tool's run outputs (14.7 MB each): the scores are printed, the images saved"""
    tags = ["v2g", "v3", "v3r1", "v3r2", "v3r3", "v3vol", "stv20", "stv2j", "stv2k", "stv30", "stv3j", "stv3k"]
    tags += ["st%s%s" % (v, k) for v in VERSIONS for k in "0jka"]
    tags += [v[0] for v in VERSIONS.values() if v[0] not in tags]   # every version's run tag (r3g, r3o, ...)
    cleanup_tags(folder, tags)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folders", nargs="+")
    ap.add_argument("--versions", default="v2,r1,r2,r3")
    ap.add_argument("--stability", action="store_true")
    ap.add_argument("--stab-versions", default="v2,r3")
    ap.add_argument("--path", action="store_true")
    ap.add_argument("--path-versions", default="v2,r1,r2,r3")
    ap.add_argument("--lag", type=int, default=2)
    ap.add_argument("--png", default="")
    ap.add_argument("--set", action="append", default=[], help="NAME=VALUE for every v3 run (tuning)")
    ap.add_argument("--preset", default="high", choices=sorted(PRESETS))
    ap.add_argument("--no-run", action="store_true", help="score the existing outputs only")
    ap.add_argument("--keep", action="store_true", help="keep the run outputs (14.7 MB each) instead of removing them")
    a = ap.parse_args()
    EXTRA_ENV.update(PRESETS[a.preset])
    for kv in a.set:
        k, v = kv.split("=", 1)
        EXTRA_ENV[k] = v
    vers = [v for v in a.versions.split(",") if v]
    for folder in a.folders:
        folder = folder.rstrip("/\\")
        log = []
        cover = static_runs(folder, vers, log) if not a.no_run else float("nan")
        name, t, rows, rows_ok = score(folder, vers, a.png)
        print("\n%s  (truth colour r/g %.2f b/g %.2f; round 3's probes hold %.0f %% of the pixels fully)" % (name, t["rg"], t["bg"],
                                                                                                         100 * cover))
        for line in log:
            print("  " + line)
        print("  | estimator | level | placed | \\|log2\\|5 | r/g | b/g | detail | crease \\|log2\\| | crease placed |")
        print("  |---|---|---|---|---|---|---|---|---|")
        for k, s in rows:
            print("  | %s | %.2f | %.0f %% | %.2f | %.2f | %.2f | %.2f | %.2f | %.0f %% |" % (
                k, s["level"], 100 * s["placed9"], s["log5"], s["rg"], s["bg"], s["detail"], s["crease"][0], 100 * s["crease"][1]))
        if rows_ok:
            nb = 100.0 * float(np.load(os.path.join(folder, "ref_in", "buried.npy")).mean())
            print("  (scored against the truth with its %.1f %% buried pixels re-traced from the surface; against the original truth, "
                  "as rounds 1-3 were:)" % nb)
            for k, s in rows_ok:
                print("  | %s | %.2f | %.0f %% | %.2f | %.2f | %.2f | %.2f | %.2f | %.0f %% |" % (
                    k, s["level"], 100 * s["placed9"], s["log5"], s["rg"], s["bg"], s["detail"], s["crease"][0], 100 * s["crease"][1]))
        sys.stdout.flush()
        if a.stability:
            sv = [v for v in a.stab_versions.split(",") if v]
            res = stability(folder, sv)
            print("  stability, %% of traced pixels changing by > 3 / 10 / 25 %%:")
            print("  | test | " + " | ".join(VERSIONS[v][1] for v in sv) + " |")
            print("  |---|" + "---|" * len(sv))
            print("  (jitter in a run: on the pixels the quarter-pixel slide keeps on their surface; %.2f %% move to another one)" % res["_moved"])
            for test in ("still", "jitter", "jitter in a run", "keys"):
                print("  | %s | %s |" % (test, " | ".join(" / ".join("%.2f" % x for x in res[v][test]) for v in sv)))
            sys.stdout.flush()
        if a.path:
            pv = [v for v in a.path_versions.split(",") if v]
            res, side = camera_path(folder, pv, a.png, a.lag)
            print("  camera walk (%.2f m sideways + 10 deg over 48 frames, after 64 still frames, the rays %d frames behind): %% of pixels "
                  "whose ambient changes at the same world point between frames, > 3 / 10 / 25 %%:" % (side, a.lag))
            for ver in pv:
                rws, line = res[ver]
                m = rws.mean(0)
                worst = rws.max(0)
                holes = line[0].split("lag")[-1].strip() if line else ""
                print("    %s: mean %.2f / %.2f / %.2f, worst frame %.2f / %.2f / %.2f (compared %.0f %% of the view); lag %s" % (
                    VERSIONS[ver][1], m[0], m[1], m[2], worst[0], worst[1], worst[2], m[3], holes))
            sys.stdout.flush()
        if not a.keep:
            cleanup(folder)


if __name__ == "__main__":
    main()
