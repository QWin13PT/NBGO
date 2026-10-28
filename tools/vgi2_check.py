"""ADR-0068 V2 check (offline): the plugin's own voxel GI v2 passes on a plugin snapshot that holds the game's voxel world.

Usage (repo root): python tools/vgi2_check.py <snapshot folder (with pg_occ.bin + pg_brick.bin)> [--frames 90] [--png <file>]
                   (build the harness first: tests\\emu\\run_vgi2_emu.bat)

Prepares the snapshot's inputs for tests/emu/vgi2_emu.cpp (depth, Fox's G-buffer normal at the sun pass, albedo, cPSScene, the
sun's cPSLight, the sky map and its cPSObject, the game's static voxel layer and 6 cm bricks), runs <frames> frames of the
plugin's inject + blocks + update and then its apply, and compares the result with the game's own ambient (UPSAMPLE: Fox's
ambient before our passes) on the surface pixels: how much of the picture the cache covers, our level against Fox's (median
ratio, by distance band), the colour, non-finite values, the pool's fill, the GPU times of the last frame. Not a score against
the truth (the snapshot is not path traced): a check that the passes run and give a sane picture before the game sees them.
No shadow map (snapshots do not keep it): the sun is traced through the voxels, V2's fallback.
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
from ref_io import Scene  # noqa: E402

EXE = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_vgi2", "vgi2_emu.exe")
WORK = os.path.join(os.environ.get("TEMP", REPO), "mgsvcs_vgi2", "work")
LUM = np.array([0.2126, 0.7152, 0.0722])


def event_tex(folder, tag):
    cur = None
    for line in open(os.path.join(folder, "scene.txt"), encoding="utf-8", errors="replace"):
        p = line.split()
        if not p:
            continue
        if p[0] == "EVENT":
            cur = p[1]
        elif p[0] == "TEX" and cur == tag:
            return int(p[1])
    return None


def rgba(a):
    a = np.asarray(a, np.float32)
    if a.ndim == 2:
        a = a[..., None]
    out = np.zeros(a.shape[:2] + (4,), np.float32)
    out[..., : min(4, a.shape[-1])] = a[..., :4]
    return out


def main():
    folder = ARGS[0]
    frames = ARGS[ARGS.index("--frames") + 1] if "--frames" in ARGS else "90"
    png = ARGS[ARGS.index("--png") + 1] if "--png" in ARGS else None
    s = Scene(folder)
    ce, se, ke = s.event("COMBINE"), s.event("SUN"), s.event("SKY_ENCODE")
    depth = s.srv_texture(ce, 11)[..., 0].astype(np.float32)
    H, W = depth.shape
    os.makedirs(WORK, exist_ok=True)
    tag = os.path.join(WORK, "vg2_%dx%d_" % (W, H))
    rgba(depth).tofile(tag + "depth.f32")
    rgba(s.srv_texture(se, 0)).tofile(tag + "nrm.f32")
    alb = s.srv_texture(ce, 8)[..., :3].astype(np.float32)
    rgba(alb).tofile(tag + "alb.f32")
    s.cb(ce, "cPSScene").astype(np.float32).tofile(os.path.join(WORK, "vg2_scene.f32"))
    s.cb(se, "cPSLight").astype(np.float32).tofile(os.path.join(WORK, "vg2_light.f32"))
    s.cb(ke, "cPSObject").astype(np.float32).tofile(os.path.join(WORK, "vg2_skyobj.f32"))
    sky = s.srv_texture(ke, 3)
    rgba(sky).tofile(os.path.join(WORK, "vg2_sky.f32"))
    open(os.path.join(WORK, "vg2_sky_size.txt"), "w").write("%d %d\n" % (sky.shape[1], sky.shape[0]))
    sh = os.path.join(WORK, "shaders")
    os.makedirs(sh, exist_ok=True)
    for f in ("custom/vgi2_cs.hlsl", "custom/probe_blocks_cs.hlsl", "common/voxel_gi.hlsli"):
        shutil.copyfile(os.path.join(REPO, "src", "shaders", f), os.path.join(sh, os.path.basename(f)))
    shutil.copyfile(os.path.join(folder, "pg_occ.bin"), os.path.join(WORK, "vg2_occ.bin"))
    shutil.copyfile(os.path.join(folder, "pg_brick.bin"), os.path.join(WORK, "vg2_brick.bin"))
    out = os.path.join(WORK, "out.f32")
    r = subprocess.run([EXE, WORK, str(W), str(H), frames, out], cwd=REPO, capture_output=True, text=True)
    print(r.stdout.strip())
    if "DONE_VGI2_EMU" not in r.stdout:
        print(r.stderr)
        return
    o = np.fromfile(out, np.float32).reshape(H, W, 4).astype(np.float64)
    fox = s.texture(event_tex(folder, "UPSAMPLE"))[..., :3].astype(np.float64)
    v = depth > 0.0
    bad = ~np.isfinite(o).all(-1)
    cov = o[..., 3]
    covered = v & (cov > 0.5)
    lo, lf = o[..., :3] @ LUM, fox @ LUM
    sc = s.cb(ce, "cPSScene").astype(np.float64)
    proj = sc[21]
    vz = proj[2] / (np.where(v, depth, 1.0) - proj[3])
    print("surface pixels %d; covered by the cache (a > 0.5) %.1f %%; non-finite %d" % (v.sum(), 100 * covered.sum() / max(v.sum(), 1),
                                                                                        int((bad & v).sum())))
    if covered.sum() > 100:
        ratio = lo[covered] / np.maximum(lf[covered], 1e-6)
        print("ours / the game's ambient (luma), covered pixels: median %.2f, 10-90 %% %.2f - %.2f" % (
            np.median(ratio), np.percentile(ratio, 10), np.percentile(ratio, 90)))
        for a, b in ((0, 5), (5, 15), (15, 40), (40, 1e9)):
            m = covered & (np.abs(vz) >= a) & (np.abs(vz) < b)
            if m.sum() > 100:
                rr = lo[m] / np.maximum(lf[m], 1e-6)
                print("   %3.0f-%-4s m: %5.1f %% of the covered pixels, median ratio %.2f" % (a, "%.0f" % b if b < 1e8 else "far",
                                                                                         100 * m.sum() / covered.sum(), np.median(rr)))
        mo, mf = o[covered][:, :3].mean(0), fox[covered].mean(0)
        print("colour (b/g): ours %.2f, the game's %.2f" % (mo[2] / max(mo[1], 1e-9), mf[2] / max(mf[1], 1e-9)))
    if png:
        from PIL import Image
        ex = 0.7 / max(np.percentile(lf[v], 70), 1e-6)
        tm = lambda x: (np.clip(1 - np.exp(-np.maximum(x, 0) * ex), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)
        a = tm(fox * alb)
        b = tm(np.where(covered[..., None], o[..., :3], fox) * alb)
        c = (np.clip(cov, 0, 1)[..., None] * np.array([255, 255, 255])).astype(np.uint8)
        img = np.concatenate([a, b, c], 1)
        Image.fromarray(img).resize((img.shape[1] // 3, img.shape[0] // 3)).save(png)
        print("wrote", png)


if __name__ == "__main__":
    main()
