"""ADR-0064 P3: a short-range contact AO on top of the probe GI, scored indoors and outdoors with the corners.

Usage (repo root): python tools/gi_probe_ao.py [--probes probe_out_k10y] [--stability] [--png <dir>]

AO candidates, each applied to the probes' light (sky + bounce) plain, at half strength (AO^0.5) and with GTAO's multi-bounce
fit (Jimenez et al. 2016: light that bounces back into the corner off bright surfaces):
  exact r   the path tracer's unblocked fraction within r m (tests/ref/ref_trace.cpp REF_AO, <snapshot>/ao_exact/px_ao.bin,
            radii 0.1 / 0.25 / 0.5 / 1.0): the ceiling of what a contact AO can do
  ours r    our own bitmask AO pass (ssilvb_cs.hlsl's occluded fraction, the plugin's shaders via tests/emu/gi_emu.cpp) with a
            hard world-space radius r (g_p0.y = -r: samples farther than r from the pixel do not occlude)
Masks: rooms (20261024_*): truth sky visibility < 0.5, within 25 m, a probe reaches the pixel; outdoors (20261023_*): every
valid pixel within 25 m a probe reaches. Corners = creases (within 6 px of a normal break > 35 deg), as tools/gi_probe_score.py.
Gate: corners placed +5 points without lowering the whole mask's placed.
--stability: for the chosen candidates, ours r with the left third of the screen blanked (turned away; the change on the right
two thirds) and with every input moved one pixel right (4x DLAA's largest jitter; the change after moving back).
"""
import os
import shutil
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
ARGS = sys.argv[1:]
sys.argv = [sys.argv[0], REPO]
import gi_res_check as grc  # noqa: E402
import gi_sweep as gs  # noqa: E402
from gi_probe_score import creases  # noqa: E402
from ref_io import Scene  # noqa: E402
from rtgi_score import scores, LUM  # noqa: E402

PROBES = ARGS[ARGS.index("--probes") + 1] if "--probes" in ARGS else "probe_out_k10y"
PNG = ARGS[ARGS.index("--png") + 1] if "--png" in ARGS else ""
SCENES = ["20261024_103702", "20261024_103725", "20261023_131609", "20261023_131632", "20261023_131724"]
EXACT_R = (0.1, 0.25, 0.5, 1.0)
OURS_R = (0.25, 0.5, 1.0)


def run_ours(folder, radius, blank_left=False, shift=0):
    """Our bitmask AO pass with a hard radius: AO (1 - occluded fraction) at half resolution, 8 frames."""
    s = Scene(folder)
    ce, se = s.event("COMBINE"), s.event("SUN")
    depth = s.srv_texture(ce, 11)[..., 0].copy()
    nrm, dif, alb = s.srv_texture(se, 0).copy(), s.srv_texture(ce, 9).copy(), s.srv_texture(ce, 8).copy()
    H, W = depth.shape
    if blank_left:
        depth[:, : W // 3] = 0.0
        dif[:, : W // 3] = 0.0
    if shift:
        depth, nrm, dif, alb = (np.roll(a, shift, axis=1) for a in (depth, nrm, dif, alb))
    work = os.path.join(grc.EMU, "p3_%s_%g_%d_%d" % (os.path.basename(folder), radius, blank_left, shift))
    os.makedirs(work, exist_ok=True)
    try:
        s.cb(ce, "cPSScene").astype(np.float32)[:30].tofile(os.path.join(work, "gi_scene.f32"))
        prm = s.cb_raw(s.cb_slots[ce][12]).astype(np.float32).reshape(-1)[:16].copy()
        prm[1] = -radius
        prm.tofile(os.path.join(work, "gi_params.f32"))
        tag = os.path.join(work, "gi_%dx%d_" % (W, H))
        depth.astype(np.float32).tofile(tag + "depth.f32")
        grc.rgba(nrm).tofile(tag + "nrm.f32")
        grc.rgba(dif).tofile(tag + "dif.f32")
        grc.rgba(alb).tofile(tag + "alb.f32")
        o = os.path.join(work, "o.f32")
        subprocess.run([grc.EXE, work, str(W), str(H), "8", o], cwd=REPO, check=True, capture_output=True)
        out = np.fromfile(o, np.float32).reshape((H + 1) // 2, (W + 1) // 2, 4).astype(np.float64)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return np.clip(1.0 - out[..., 3], 0.0, 1.0), (W, H)


def to_trace(img, d, size, shift=0):
    """Half-res result at the trace pixels; shift = the inputs were moved this many full-res pixels right (read there)."""
    W0, H0 = size
    step = d["step"]
    ys, xs = np.mgrid[0:H0:step, 0:W0:step]
    px, py = np.minimum(xs + step // 2 + shift, W0 - 1), np.minimum(ys + step // 2, H0 - 1)
    gh, gw = img.shape[:2]
    return img[np.minimum(py * gh // H0, gh - 1), np.minimum(px * gw // W0, gw - 1)]


def multibounce(ao, alb):
    a = 2.0404 * alb - 0.3324
    b = -4.7951 * alb + 0.6417
    c = 2.7552 * alb + 0.6903
    x = ao[..., None]
    return np.maximum(x, ((x * a + b) * x + c) * x)


def main():
    rows = {}
    stab = "--stability" in ARGS
    tiles = []
    for t in SCENES:
        folder = os.path.join(REPO, "captures", "emu", "ref_snap_%s_ours" % t)
        d = gs.load(folder)
        tr = d["truth"].astype(np.float32)
        H, W = tr.shape[:2]
        vis = np.fromfile(os.path.join(folder, "ref_out", "vis.bin"), np.float32).reshape(H, W, 3)[..., 0]
        pr = np.fromfile(os.path.join(folder, PROBES, "probe_irr.bin"), np.float32).reshape(H, W, 3)
        pw = np.fromfile(os.path.join(folder, PROBES, "probe_w.bin"), np.float32).reshape(H, W)
        indoor = t.startswith("20261024")
        m = d["valid"] & (d["dist"] < 25) & (pw > 0) & ((vis < 0.5) if indoor else True)
        cr = creases(folder, (H, W))
        alb = np.load(os.path.join(folder, "ref_in", "px_alb.npy")).astype(np.float32)
        kind = "room" if indoor else "outdoors"
        print("== %s (%s): %d px, corners %d" % (t, kind, m.sum(), (m & cr).sum()))
        print("   %-28s %6s %7s %6s | corners %6s %7s | level-matched: placed corners" % ("", "level", "placed", "|log2|", "|log2|",
                                                                                         "placed"))
        cands = [("probes alone", pr)]
        ex = np.fromfile(os.path.join(folder, "ao_exact", "px_ao.bin"), np.float32).reshape(H, W, len(EXACT_R))
        ours = {}
        for r in OURS_R:
            ao, size = run_ours(folder, r)
            ours[r] = to_trace(ao, d, size).astype(np.float32)
        for name, A in [("exact %.2f" % r, ex[..., k]) for k, r in enumerate(EXACT_R)] + [("ours %.2f" % r, ours[r]) for r in OURS_R]:
            cands.append(("x %s" % name, pr * A[..., None]))
            cands.append(("x %s ^0.5" % name, pr * np.sqrt(A)[..., None]))
            cands.append(("x %s multi-bounce" % name, pr * multibounce(A, alb)))
        row = [("PATH TRACED", tr), ("PROBES", pr)]
        for lab, a in cands:
            st = scores(tr, a, m, crease=cr)
            sm = scores(tr, a / st["level"], m, crease=cr)   # the shape alone: the level set to the truth's
            print("   %-28s %6.3f %6.1f%% %6.3f | %13.3f %6.0f%% | %20.1f%% %6.0f%%" % (
                lab, st["level"], 100 * st["placed9"], st["log5"], st["crease"][0], 100 * st["crease"][1], 100 * sm["placed9"],
                100 * sm["crease"][1]))
            rows.setdefault((kind, lab), []).append((st["level"], st["placed9"], st["crease"][1], st["crease"][0], sm["placed9"],
                                                     sm["crease"][1]))
            if lab in ("x exact 0.25 multi-bounce", "x ours 0.50 multi-bounce"):
                row.append((lab.upper()[2:], a))
        tiles.append((t, row, alb, m))
        if stab:
            for r in (0.25, 0.5):
                aob, size = run_ours(folder, r, blank_left=True)
                b = to_trace(aob, d, size).astype(np.float32)
                right = np.zeros((H, W), bool)
                right[:, W // 3 + W // 20:] = True   # leave a margin: the blanked edge itself
                mm = m & right
                ch = np.abs(b - ours[r])[mm] / np.maximum(ours[r][mm], 1e-3)
                aos, size = run_ours(folder, r, shift=1)
                sft = to_trace(aos, d, size, shift=1).astype(np.float32)
                ch2 = np.abs(sft - ours[r])[m] / np.maximum(ours[r][m], 1e-3)
                print("   stability ours %.2f: turned away (left third blanked): right part > 3 %% %.2f %%, > 10 %% %.2f %%; "
                      "inputs moved 1 px: > 3 %% %.2f %%, > 10 %% %.2f %%" % (r, 100 * (ch > 0.03).mean(), 100 * (ch > 0.10).mean(),
                                                                       100 * (ch2 > 0.03).mean(), 100 * (ch2 > 0.10).mean()))
    print("\nmedians (rooms: 2 scenes, outdoors: 3)          level  placed  corners placed  corners |log2| | level-matched: "
          "placed corners")
    for kind in ("room", "outdoors"):
        for (k, lab), r in rows.items():
            if k != kind:
                continue
            r = np.array(r)
            print("   %-9s %-28s %6.3f %6.1f%% %8.0f%% %10.3f | %6.1f%% %5.0f%%" % (
                kind, lab, np.median(r[:, 0]), 100 * np.median(r[:, 1]), 100 * np.median(r[:, 2]), np.median(r[:, 3]),
                100 * np.median(r[:, 4]), 100 * np.median(r[:, 5])))
    if PNG:
        from PIL import Image, ImageDraw
        os.makedirs(PNG, exist_ok=True)
        w, h = 512, 288
        cols = max(len(r) for _, r, _, _ in tiles)
        out = Image.new("RGB", (w * cols, h * len(tiles)))
        dr = ImageDraw.Draw(out)
        for ri, (name, row, alb, m) in enumerate(tiles):
            ref = (row[0][1] * alb) @ LUM
            exn = 0.6 / max(np.percentile(ref[m], 80), 1e-9)
            for ci, (lab, img) in enumerate(row):
                rgb = np.clip(1 - np.exp(-np.maximum(img * alb, 0) * exn), 0, 1) ** (1 / 2.2)
                out.paste(Image.fromarray((rgb * 255).astype(np.uint8)).resize((w, h), Image.BILINEAR), (ci * w, ri * h))
                dr.rectangle([ci * w, ri * h, ci * w + 7 * len(lab) + 10, ri * h + 15], fill=(0, 0, 0))
                dr.text((ci * w + 5, ri * h + 2), lab, fill=(255, 230, 0))
        p = os.path.join(PNG, "probe_gi_contact_ao.jpg")
        out.save(p, quality=88)
        print("wrote", p)


if __name__ == "__main__":
    main()
