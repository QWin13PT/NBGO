"""Offline check of strand hair phase 2: builds and runs tests/emu/hair_strands_emu.cpp (the lit-strand shaders the plugin
will run, src/shaders/custom/hair_strands.hlsl, on the GPU) on a capture's character, then puts its strands into the frame
the way the strand lab does (light -> screen colour through the curve fitted on the frame, the skin under the hair relit
with the GPU's hair opacity toward the sun), next to the game (and, for Snake's lab capture, the lab's render).

Light: side / back = the strand lab's exports of materials-frame2406 under the lab sun (`_fox`, `_bald`, `_fox_back`,
`_bald_back`); game = the capture's own sun (`--sun` direction + colour from Fox's sun pass, exports `_fox` / `_bald`).
Usage (repo root, needs MSVC): python tests/hair_strands_gpu_check.py [--light side|back|game] [--capture NAME]
    [--eids 1962,1973,1984] [--crop x0,y0,x1,y1] [--zoom x0,y0,x1,y1] [--sun dx,dy,dz,r,g,b] [--typemap]
    [--width 0.00018] [--tip-width 0.35] [--lock-vary 0.3] [--opacity 0.4] [--bake name=value ...] [--tag _x] [--terms]
--surface-eids E,E [--surface-strands 40000]: sculpted hair (a head mesh drawn with the skin shader, hair painted into its
texture; export kind `_head`): strands over the hair the bake finds in that texture, the game's hair under them.
--terms: the strands' light term by term (ambient, sun diffuse, shine, light through, multiple scattering) against the
game's own lighting at the same pixels (albedo x diffuse light, specular light), mean luminance in light-buffer units.
Writes captures/results/hair_lab/strands_[<capture>_]<light>_gpu<tag>.png and _zoom (local only: built from game data).
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hair_strands as hs  # noqa: E402
import hair_strands_data as hsd  # noqa: E402
from hair_strands_data import export_dir, load_cards, load_frame  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
LAB = ROOT / "captures" / "results" / "hair_lab"
# the lab's render of the same groom to compare with (render_and_save sheet: game | strands | frame without hair)
LAB_REF = {"side": ("strands_side_cpp.png", "lab: plugin bake"), "back": ("strands_back_g_tuned.png", "lab: Python groom")}


def build(tmp: Path) -> Path:
    exe = tmp / "hair_strands_emu.exe"
    bat = tmp / "build.bat"
    bat.write_text(
        "@echo off\r\n"
        'set "VSWHERE=%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe"\r\n'
        'for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires '
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"\r\n'
        'call "%VS%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n'
        f'cl /nologo /O2 /EHsc /W4 /WX "{ROOT / "tests" / "emu" / "hair_strands_emu.cpp"}" '
        f'/Fe:"{exe}" /Fo:"{tmp}\\\\" >"{tmp / "build.log"}"\r\n'
        "if errorlevel 1 type \"" + str(tmp / "build.log") + "\" & exit /b 1\r\n",
        encoding="utf-8")
    r = subprocess.run(["cmd", "/c", str(bat)], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout, r.stderr)
        raise SystemExit("build failed")
    return exe


def frame_size(capture: str) -> tuple[int, int]:
    """The capture's frame size, from the export's description of the light buffer ("2560x1440 R16G16B16A16 ...")."""
    w, h = (export_dir(capture, "fox") / "combine_t9.txt").read_text().split()[0].split("x")
    return int(w), int(h)


def sun_of(a) -> tuple:
    if a.light == "game":
        if not a.sun:
            raise SystemExit("--light game needs --sun dx,dy,dz,r,g,b (Fox's sun pass: cPSLight g_light[0], colour)")
        return tuple(float(v) for v in a.sun.split(","))
    return (*hs.LIGHTS[a.light], *hs.SUN_RGB)


def kinds(light: str) -> tuple[str, str]:
    sfx = "_back" if light == "back" else ""
    return "fox" + sfx, "bald" + sfx


def write_job(tmp: Path, a, k) -> Path:
    fox_dir = export_dir(a.capture, "fox")
    # undercoat: the game's hair cards stay under the strands (the frame with them is the background)
    bald_dir = export_dir(a.capture, kinds(a.light)[0 if a.undercoat else 1])
    lines = [f"cards\t{fox_dir}\t{a.eids}", f"frame\t{bald_dir}", f"out\t{tmp}", f"size\t{hsd.W}\t{hsd.H}",
             f"typemap\t{1 if a.typemap else 0}"]
    t0 = np.asarray(Image.open(fox_dir / "tex_t0.png").convert("RGBA"))
    t0[..., 3].astype(np.uint8).tofile(tmp / "alpha.r8")
    lines.append(f"alpha\t{tmp / 'alpha.r8'}\t{t0.shape[1]}\t{t0.shape[0]}")
    for name, t in (("diffuse", "t0"), ("srm", "t1"), ("shift", "t3")):
        im = np.asarray(Image.open(fox_dir / f"tex_{t}.png").convert("RGBA")).astype(np.uint8)
        im.tofile(tmp / f"{name}.rgba")
        lines.append(f"tex\t{name}\t{tmp / (name + '.rgba')}\t{im.shape[1]}\t{im.shape[0]}")
    lines.append("\t".join(["sun"] + ["%g" % v for v in sun_of(a)]))
    lines.append("\t".join(["k"] + ["%g" % v for v in (k.opacity, k.shadow, k.ao, k.spec, k.spec_exp, k.second, k.ms,
                                                     k.root, k.tip, k.glint, k.width, 0.02 if a.undercoat else 0.004,
                                                     0.015, k.tip_width,
                                                     k.lock_vary)]))
    if a.surface_eids:
        head_dir = export_dir(a.capture, "head")
        im = np.asarray(Image.open(head_dir / "tex_t0.png").convert("RGBA")).astype(np.uint8)
        im.tofile(tmp / "head.rgba")
        lines.append(f"surface\t{head_dir}\t{a.surface_eids}\t{tmp / 'head.rgba'}\t{im.shape[1]}\t{im.shape[0]}")
        lines.append(f"surfstrands\t{a.surface_strands}")
    for kv in a.bake:
        name, value = kv.split("=", 1)
        lines.append(f"bake\t{name}\t{value}")
    job = tmp / "job.txt"   # one setting per line, tab-separated (paths hold spaces)
    job.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return job


def tone_curve_surfaces(frame, crop):
    """hair_strands.tone_curve fitted on lit surfaces only: sky (no depth) and unlit pixels (no albedo) show bright on screen
    with almost no light in the buffers, and would map everything bright (Ocelot's sunny frame; Snake's interior has none)."""
    x0, y0, x1, y1 = crop
    A = frame["albedo"][y0:y1, x0:x1, :3]
    C = A * frame["light_d"][y0:y1, x0:x1, :3] + frame["light_s"][y0:y1, x0:x1, :3]
    F = frame["final"][y0:y1, x0:x1]
    valid = (frame["depth"][y0:y1, x0:x1] > 0) & (A.max(-1) > 0.02)
    curves = []
    for ch in range(3):
        x = np.log(np.maximum(C[..., ch][valid], 1e-5))
        y = F[..., ch][valid]
        bins = np.linspace(np.percentile(x, 0.5), np.percentile(x, 99.9), 48)
        xc, yc = [], []
        for i in range(len(bins) - 1):
            m = (x >= bins[i]) & (x < bins[i + 1])
            if m.sum() > 30:
                xc.append(np.median(x[m]))
                yc.append(np.median(y[m]))
        curves.append((np.array(xc), np.maximum.accumulate(np.array(yc))))
    return curves


def check_compose(tmp, bald, crop, curves, lab_out, path) -> None:
    """The game's way (ps_compose writes the strands into the frame's diffuse / specular light, Fox's combine makes the
    screen colour): albedo x diffuse + specular through the same light -> screen curve, against the lab-style composite."""
    x0, y0, x1, y1 = crop
    ld = np.fromfile(tmp / "compose_ld.f32", np.float32).reshape(hsd.H, hsd.W, 4)[y0:y1, x0:x1, :3]
    ls = np.fromfile(tmp / "compose_ls.f32", np.float32).reshape(hsd.H, hsd.W, 4)[y0:y1, x0:x1, :3]
    A = bald["albedo"][y0:y1, x0:x1, :3]
    lit = (A * ld + ls).reshape(-1, 3).astype(np.float64)
    game = hs.apply_tone(lit, curves).reshape(A.shape)
    d = np.abs(game - lab_out).mean()
    print(f"compose check: game path vs lab composite, mean difference {d * 255:.2f} / 255")
    im = np.concatenate([np.clip(lab_out, 0, 1), np.clip(game, 0, 1)], 1)
    Image.fromarray((im * 255).astype(np.uint8)).save(path)


def report_terms(args, exe, job, tmp, fox, cards, crop, h) -> None:
    """Mean luminance (light-buffer units) of each light term of the strands where they cover the hair, against the
    game's own lighting at the same pixels (the frame with Fox's hair: albedo x diffuse light, specular light)."""
    x0, y0, x1, y1 = crop
    lw = np.array([0.2126, 0.7152, 0.0722])
    a = h[..., 3]
    z_head = float(np.median(cards["view"][:, 2]))
    fz = hsd.view_z(fox["depth"][y0:y1, x0:x1].astype(np.float64), cards["cb"])
    region = (a > 0.3) & (np.abs(fz - z_head) < 0.25)   # strands over the head (not over the far background)
    A = fox["albedo"][y0:y1, x0:x1, :3]
    gd = (A * fox["light_d"][y0:y1, x0:x1, :3]) @ lw
    gs = fox["light_s"][y0:y1, x0:x1, :3] @ lw
    print(f"terms over {int(region.sum())} px (strand coverage > 0.3 on the head), mean luminance:")
    print(f"  game: diffuse {gd[region].mean():.4f} + specular {gs[region].mean():.4f} = {(gd + gs)[region].mean():.4f}")
    names = {0: "all", 1: "ambient", 2: "sun diffuse", 3: "shine R+TRT", 4: "light through TT", 5: "multiple scattering"}
    heat = []
    base = job.read_text(encoding="utf-8")
    for term in range(6):
        job.write_text(base + f"debug\t{term}\n", encoding="utf-8")
        r = subprocess.run([str(exe), str(job)], capture_output=True, text=True, cwd=ROOT)
        if r.returncode != 0:
            print(r.stdout, r.stderr)
            raise SystemExit("GPU run failed")
        t = np.fromfile(tmp / "hair_rgba.f32", np.float32).reshape(hsd.H, hsd.W, 4)[y0:y1, x0:x1]
        lit = (t[..., :3] / np.maximum(t[..., 3:4], 1e-6)) @ lw
        print(f"  strands, {names[term]:20s} {lit[region].mean():.4f}")
        heat.append((names[term], np.where(t[..., 3] > 0.05, lit, 0.0)))
    # one heat map per term, the same scale (0 .. twice the game's mean on the head)
    top = 2.0 * max(float((gd + gs)[region].mean()), 1e-4)
    tiles = []
    for name, m in heat:
        v = (np.clip(m / top, 0.0, 1.0) * 255).astype(np.uint8)
        im = Image.fromarray(np.stack([v, (v * 0.8).astype(np.uint8), (v * 0.4).astype(np.uint8)], -1))
        im = im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
        ImageDraw.Draw(im).text((4, 4), name, fill=(255, 255, 255))
        tiles.append(im)
    sheet = Image.new("RGB", (tiles[0].width * 3 + 12, tiles[0].height * 2 + 6), (90, 90, 90))
    for i, im in enumerate(tiles):
        sheet.paste(im, ((i % 3) * (im.width + 6), (i // 3) * (im.height + 6)))
    stem = f"strands_{args.light}_gpu{args.tag}" if args.capture == hs.CAPTURE else f"strands_{args.capture}_{args.light}_gpu{args.tag}"
    sheet.save(LAB / f"{stem}_terms.png")
    job.write_text(base, encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--light", default="side", choices=["side", "back", "game"])
    ap.add_argument("--capture", default=hs.CAPTURE)
    ap.add_argument("--eids", default="1962,1973,1984", help="the character's hair draws in the export")
    ap.add_argument("--crop", default=",".join(str(v) for v in hs.CROP), help="x0,y0,x1,y1 of the head in the frame")
    ap.add_argument("--zoom", default="80,10,330,200", help="x0,y0,x1,y1 of the close-up, inside the crop")
    ap.add_argument("--zoom-scale", type=int, default=3)
    ap.add_argument("--sun", default="", help="game light: dx,dy,dz (view space, toward the sun),r,g,b (light-buffer units)")
    ap.add_argument("--typemap", action="store_true", help="Snake's texture-cell hair types for an unknown mesh")
    ap.add_argument("--width", type=float, default=0.00018, help="hair width (m) the strands are drawn with")
    ap.add_argument("--tip-width", type=float, default=0.35, help="strand width at the tip, share of the root's")
    ap.add_argument("--lock-vary", type=float, default=0.3, help="colour difference from lock to lock")
    ap.add_argument("--glint", type=float, default=0.03, help="shine tilt spread (per lock and per strand)")
    ap.add_argument("--bake", nargs="*", default=[], help="groom bake settings, name=value (HgParams)")
    ap.add_argument("--opacity", type=float, default=0.4, help="strand opacity (fullness)")
    ap.add_argument("--tag", default="", help="output name suffix")
    ap.add_argument("--terms", action="store_true", help="brightness of each light term against the game's")
    ap.add_argument("--undercoat", action="store_true",
                    help="the game's hair cards stay under the strands (in game: [hair] strand_undercoat = 1)")
    ap.add_argument("--surface-eids", default="", help="sculpted hair: the head mesh draws (export kind _head)")
    ap.add_argument("--surface-strands", type=int, default=40000)
    args = ap.parse_args()
    # the frame's size for the lab's helpers (they read it from their modules)
    hsd.W, hsd.H = frame_size(args.capture)
    hs.W, hs.H = hsd.W, hsd.H
    W, H = hsd.W, hsd.H
    # the strand lab's tuned settings (hair_groom_bake_check.py)
    k = SimpleNamespace(opacity=args.opacity, shadow=0.2, ao=0.3, spec=0.13, spec_exp=50.0, second=0.4, ms=0.2, root=0.8,
                        tip=1.12, glint=args.glint, skin=0.6, skin_ao=0.35, width=args.width, tip_width=args.tip_width,
                        lock_vary=args.lock_vary)
    tmp = Path(tempfile.gettempdir()) / "mgsvcs_hair_strands_gpu"
    tmp.mkdir(exist_ok=True)
    exe = build(tmp)
    job = write_job(tmp, args, k)
    r = subprocess.run([str(exe), str(job)], capture_output=True, text=True, cwd=ROOT)
    print(r.stdout.strip())
    if r.returncode != 0:
        print(r.stderr)
        raise SystemExit("GPU run failed")

    hair = np.fromfile(tmp / "hair_rgba.f32", np.float32).reshape(H, W, 4)
    skin = np.fromfile(tmp / "skin_opacity.f32", np.float32).reshape(H, W)
    fox_kind, bald_kind = kinds(args.light)
    fox = load_frame(args.capture, fox_kind)
    bald = load_frame(args.capture, fox_kind if args.undercoat else bald_kind)
    truly_bald = load_frame(args.capture, bald_kind) if args.undercoat else bald
    cards = load_cards(args.capture, tuple(int(v) for v in args.eids.split(",")))
    x0, y0, x1, y1 = crop = tuple(int(v) for v in args.crop.split(","))
    curves = tone_curve_surfaces(fox, crop)
    h = hair[y0:y1, x0:x1]
    cov = np.clip(h[..., 3], 0.0, 1.0)
    C = h[..., :3] / np.maximum(h[..., 3:4], 1e-6)
    col = hs.apply_tone(C.reshape(-1, 3).astype(np.float64), curves).reshape(C.shape)
    query = lambda P: skin[y0:y1, x0:x1].reshape(-1).astype(np.float64)  # noqa: E731
    bg = hs.relight_skin(bald, cards, crop, query, cov, curves, k)
    out = bg * (1 - cov[..., None]) + col * cov[..., None]
    game = fox["final"][y0:y1, x0:x1]
    bg0 = truly_bald["final"][y0:y1, x0:x1]
    mask = np.abs(game - bg0).max(-1) > 0.03
    lum = lambda im: im @ np.array([0.2126, 0.7152, 0.0722])  # noqa: E731
    print(f"hair area {mask.sum()} px: luminance game {lum(game)[mask].mean():.3f} GPU strands {lum(out)[mask].mean():.3f} "
          f"bald {lum(bg0)[mask].mean():.3f}; strand coverage there {cov[mask].mean():.2f}")

    def panel(img, name):
        im = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
        c = Image.new("RGB", (im.width, im.height + 22), (255, 255, 255))
        c.paste(im, (0, 22))
        ImageDraw.Draw(c).text((4, 5), name, fill=(0, 0, 0))
        return c

    panels = [panel(game, "game: hair cards"), panel(out, "GPU: the plugin's strand shaders")]
    lab_img = None
    if args.capture == hs.CAPTURE and args.light in LAB_REF and (LAB / LAB_REF[args.light][0]).exists():
        sheet = Image.open(LAB / LAB_REF[args.light][0]).convert("RGB")
        cw, ch = x1 - x0, y1 - y0
        lab_img = np.asarray(sheet.crop((cw + 6, 22, 2 * cw + 6, 22 + ch))).astype(np.float32) / 255.0
        panels.append(panel(lab_img, LAB_REF[args.light][1]))
    else:
        panels.append(panel(bg0, "frame without hair"))
    sheet = Image.new("RGB", (sum(p.width for p in panels) + 6 * (len(panels) - 1), panels[0].height), (150, 150, 150))
    x = 0
    for p in panels:
        sheet.paste(p, (x, 0))
        x += p.width + 6
    LAB.mkdir(parents=True, exist_ok=True)
    stem = f"strands_{args.light}_gpu{args.tag}" if args.capture == hs.CAPTURE else f"strands_{args.capture}_{args.light}_gpu{args.tag}"
    path = LAB / f"{stem}.png"
    sheet.save(path)
    zx0, zy0, zx1, zy1 = (int(v) for v in args.zoom.split(","))
    zsc = args.zoom_scale
    zooms = [img[zy0:zy1, zx0:zx1] for img in (game, out) + ((lab_img,) if lab_img is not None else ())]
    zs = Image.new("RGB", ((zx1 - zx0) * zsc * len(zooms) + 6 * (len(zooms) - 1), (zy1 - zy0) * zsc), (150, 150, 150))
    for i, z in enumerate(zooms):
        im = Image.fromarray((np.clip(z, 0, 1) * 255).astype(np.uint8)).resize(((zx1 - zx0) * zsc, (zy1 - zy0) * zsc), Image.NEAREST)
        zs.paste(im, (i * ((zx1 - zx0) * zsc + 6), 0))
    zs.save(LAB / f"{stem}_zoom.png")
    print(path)
    if (tmp / "compose_ld.f32").exists():
        check_compose(tmp, bald, crop, curves, out, LAB / f"{stem}_compose.png")
    if args.terms:
        report_terms(args, exe, job, tmp, fox, cards, crop, h)
    return 0


if __name__ == "__main__":
    sys.exit(main())
