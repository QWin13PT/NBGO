"""Hair lab: Snake's hair through the game's full frame (lighting, combine, tone, grade) under a chosen sun, game vs ours.

Replays a RenderDoc capture (default materials-frame2406, Snake close up) with two shaders replaced:
  - Fox's hair G-buffer shader -> ours (src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl), settings via defines
    (MGSVCS_HAIR_L0 / L1; all zero = Fox's math, bit-exact, ADR-0049)
  - Fox's sun pass -> a lab copy of src/shaders/custom/sun_light_ps.hlsl (written to a temp folder, the repo file is not
    changed) with a chosen sun direction, no shadow and a brightness scale. Without the lab defines it is Fox's math.
The hair highlight is baked for the same direction (MGSVCS_HAIR_FAKE_L), as outdoors where the hair's light is the sun.
Then crops the head from the graded image (before FXAA / HUD) and writes a comparison sheet.

Usage (repo root, close other qrenderdoc first; ~1 min per case):
  python tests/hair_lab.py [--capture materials-frame2406] [--view-eid 11152] [--sun 1.0] [--cases side,back]
Writes captures/results/hair_lab/hair_lab_<light>.png (+ the raw frames). Game data stays local (captures/ is gitignored).

Soft hair edges are not in this lab: they rely on DLAA's jitter over many frames, which a replay cannot reproduce.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
QRD = r"C:\Program Files\RenderDoc\qrenderdoc.exe"
HAIR_PS = "src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl"
SUN_SRC = ROOT / "src" / "shaders" / "custom" / "sun_light_ps.hlsl"
SUN_HASH = "94ebfbaef8847e35"
HAIR_HASH = "d5e8cbe4ed6207cf"

# View-space directions toward the sun (x right, y up, z away from the camera)
LIGHTS = {
    "side": "float3(-0.60,0.55,-0.55)",   # high, from the left and in front: a sunny portrait
    "back": "float3(0.35,0.45,0.82)",     # behind Snake, a little above and to the right
}
FOX = "MGSVCS_HAIR_L0=float4(0,0,0,0);MGSVCS_HAIR_L1=float4(0,0,0,0)"
# L0 = (highlights on, primary shift, second shift, second strength); L1 = (second width, glow, glow sharpness, main strength)
CASES = {
    "side": [
        ("game", FOX),
        ("ours: highlights (default)", "MGSVCS_HAIR_L0=float4(1,0,0.15,0.35);MGSVCS_HAIR_L1=float4(0.25,0,4,1)"),
        ("ours: highlights x3, second 1", "MGSVCS_HAIR_L0=float4(1,0,0.15,1.0);MGSVCS_HAIR_L1=float4(0.25,0,4,3)"),
    ],
    "back": [
        ("game", FOX),
        ("ours: glow (default)", "MGSVCS_HAIR_L0=float4(0,0,0,0);MGSVCS_HAIR_L1=float4(0,0.8,4,0)"),
        ("ours: glow 1, sharpness 1", "MGSVCS_HAIR_L0=float4(0,0,0,0);MGSVCS_HAIR_L1=float4(0,1.0,1,0)"),
    ],
}


def lab_sun_shader(out_dir: Path) -> Path:
    """sun_light_ps.hlsl with lab-only overrides behind MGSVCS_LAB_L (direction, no shadow) and MGSVCS_LAB_SUN (scale)."""
    src = SUN_SRC.read_text(encoding="utf-8")

    def patch(anchor: str, new: str) -> None:
        nonlocal src
        if src.count(anchor) != 1:
            raise SystemExit(f"sun_light_ps.hlsl changed: anchor not found once: {anchor!r}")
        src = src.replace(anchor, new)

    patch("    float3 L = g_light[0].xyz;\n",
          "#ifdef MGSVCS_LAB_L\n    float3 L = normalize(MGSVCS_LAB_L);   // hair lab: chosen sun direction\n#else\n"
          "    float3 L = g_light[0].xyz;\n#endif\n")
    patch("    float discRadius = g_light[1].w;\n",
          "    float discRadius = g_light[1].w;\n#ifdef MGSVCS_LAB_WHITE\n"
          "    lightColor = dot(lightColor, float3(0.2126, 0.7152, 0.0722)) * float3(1.0, 0.96, 0.9);   // neutral daylight\n"
          "#endif\n#ifdef MGSVCS_LAB_SUN\n    lightColor *= MGSVCS_LAB_SUN;\n#endif\n")
    patch("    outShadow *= fadePower * fadePower;\n",
          "    outShadow *= fadePower * fadePower;\n#ifdef MGSVCS_LAB_L\n    outShadow = 1.0;   // hair lab: no shadow\n#endif\n")
    path = out_dir / "sun_lab_ps.hlsl"
    path.write_text(src, encoding="utf-8")
    return path


def replay(capture: str, view_eid: int, defines: str, tag: str, sun_path: Path) -> Path:
    env = dict(os.environ)
    env.update({
        "MGSVCS_RDC": f"captures\\inbox\\{capture}.rdc",
        "MGSVCS_REPLACE": f"{HAIR_HASH}:{HAIR_PS};{SUN_HASH}:{sun_path}",
        "MGSVCS_VIEW_EID": str(view_eid),
        "MGSVCS_DEFINES": defines,
        "MGSVCS_TAG": tag,
        "MGSVCS_ALL_TARGETS": "0",
        "MGSVCS_RDC_QUIT": "1",
    })
    subprocess.run([QRD, "--py", "tools\\rdc_replace_test.py"], cwd=ROOT, env=env, check=False)
    out = ROOT / "captures" / "results" / f"replace_{capture}_{view_eid}_ours{tag}.png"
    log = ROOT / "analysis" / "raw" / f"replace_{capture}.log"
    text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
    if not out.exists() or text.count("build ") < 2 or "error" in text.lower():
        print(text[-2000:])
        raise SystemExit(f"replay failed for {tag}")
    return out


def label(img: Image.Image, text: str) -> Image.Image:
    c = Image.new("RGB", (img.width, img.height + 22), (255, 255, 255))
    c.paste(img, (0, 22))
    ImageDraw.Draw(c).text((4, 5), text, fill=(0, 0, 0))
    return c


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--capture", default="materials-frame2406")
    ap.add_argument("--view-eid", type=int, default=11152)   # Fox's grade (the image before FXAA and the HUD)
    ap.add_argument("--sun", type=float, default=1.0, help="scale on the sun's brightness")
    ap.add_argument("--cases", default="side,back")
    ap.add_argument("--variants", default="", help="e.g. 0,2: only these variants of each light (0 = game)")
    ap.add_argument("--white", action="store_true", help="neutral white sun (same brightness) instead of the frame's colour")
    ap.add_argument("--crop", default="1150,0,1650,480", help="x0,y0,x1,y1 of the head in the frame")
    a = ap.parse_args()
    out_dir = ROOT / "captures" / "results" / "hair_lab"
    out_dir.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.gettempdir()) / "mgsvcs_hair_lab"
    tmp.mkdir(exist_ok=True)
    sun_path = lab_sun_shader(tmp)
    x0, y0, x1, y1 = (int(v) for v in a.crop.split(","))
    for light in a.cases.split(","):
        lab = f"MGSVCS_LAB_L={LIGHTS[light]};MGSVCS_HAIR_FAKE_L={LIGHTS[light]};MGSVCS_LAB_SUN={a.sun}"
        if a.white:
            lab += ";MGSVCS_LAB_WHITE=1"
        crops = []
        keep = {int(v) for v in a.variants.split(",") if v.strip()}
        for i, (name, defs) in enumerate(CASES[light]):
            if keep and i not in keep:
                continue
            png = replay(a.capture, a.view_eid, f"{lab};{defs}", f"_hairlab_{light}{i}", sun_path)
            crops.append((name, np.asarray(Image.open(png).convert("RGB"))[y0:y1, x0:x1]))
            print(f"{light} {name}: done")
        base = crops[0][1].astype(int)
        panels = [label(Image.fromarray(c), n) for n, c in crops]
        for name, c in crops[1:]:
            d = np.abs(c.astype(int) - base).max(-1)
            print(f"{light} {name}: pixels changed {int((d > 0).sum())}, max {d.max()}/255, mean on changed "
                  f"{d[d > 0].mean() if (d > 0).any() else 0:.1f}")
            heat = np.clip(d * 8, 0, 255).astype(np.uint8)
            panels.append(label(Image.fromarray(np.stack([heat] * 3, -1)), f"difference x8: {name.split(':')[1].strip()}"))
        gap = 6
        sheet = Image.new("RGB", (sum(p.width for p in panels) + gap * (len(panels) - 1), panels[0].height), (160, 160, 160))
        x = 0
        for p in panels:
            sheet.paste(p, (x, 0))
            x += p.width + gap
        path = out_dir / f"hair_lab_{light}.png"
        sheet.save(path)
        print(path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
