"""Offline check of the plugin's groom bake: builds and runs tests/emu/hair_groom_bake_emu.cpp on the strand lab's capture
export, then renders its strands with the strand lab's renderer (tests/hair_strands.py render_and_save) under the lab sun,
next to the Python groom (tests/hair_groom.py, tag _g_tuned) and the game.

Usage (repo root, needs MSVC): python tests/hair_groom_bake_check.py [--light side]
Writes captures/results/hair_lab/strands_<light>_cpp.png and groom_cpp_vs_python_<light>.png (local: game data).
"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hair_strands as hs  # noqa: E402
from hair_strands_data import export_dir, load_cards, load_frame, load_hair_textures  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]


def build_and_run(out_bin: Path) -> None:
    tmp = Path(tempfile.gettempdir()) / "mgsvcs_hair_bake"
    tmp.mkdir(exist_ok=True)
    tex = export_dir(hs.CAPTURE, "fox") / "tex_t0.png"
    a = np.asarray(Image.open(tex).convert("RGBA"))[..., 3]
    alpha_path = tmp / "alpha.r8"
    a.astype(np.uint8).tofile(alpha_path)
    bat = tmp / "build.bat"
    bat.write_text(
        "@echo off\r\n"
        'set "VSWHERE=%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe"\r\n'
        'for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires '
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"\r\n'
        'call "%VS%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n'
        f'cl /nologo /O2 /EHsc /W4 /WX "{ROOT / "tests" / "emu" / "hair_groom_bake_emu.cpp"}" '
        f'/Fe:"{tmp / "hair_groom_bake_emu.exe"}" /Fo:"{tmp}\\\\" >"{tmp / "build.log"}"\r\n'
        "if errorlevel 1 type \"" + str(tmp / "build.log") + "\" & exit /b 1\r\n",
        encoding="utf-8")
    r = subprocess.run(["cmd", "/c", str(bat)], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout, r.stderr)
        raise SystemExit("build failed")
    r = subprocess.run([str(tmp / "hair_groom_bake_emu.exe"), str(export_dir(hs.CAPTURE, "fox")), str(alpha_path),
                        str(a.shape[1]), str(a.shape[0]), str(out_bin)], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0:
        raise SystemExit("bake check failed")


def load_strands(path: Path):
    d = path.read_bytes()
    n, npts = np.frombuffer(d[:8], np.int32)
    o = 8
    count = np.frombuffer(d[o:o + 4 * n], np.int32); o += 4 * n
    typ = np.frombuffer(d[o:o + n], np.uint8); o += n
    uv = np.frombuffer(d[o:o + 8 * n], np.float32).reshape(n, 2); o += 8 * n
    nrm = np.frombuffer(d[o:o + 12 * n], np.float32).reshape(n, 3); o += 12 * n
    xyz = np.frombuffer(d[o:o + 12 * npts], np.float32).reshape(npts, 3)
    polys, first = [], 0
    for s in range(n):
        c = int(count[s])
        q = xyz[first:first + c].astype(np.float64)
        first += c
        short = typ[s] != 0
        t = np.linspace(0.6 if short else 0.0, 1.0, c)
        alpha = np.clip(1.0 - np.maximum(t - 0.6, 0) / 0.4 * 0.8, 0.2, 1.0) * (0.6 if short else 1.0)
        polys.append({"pos": q, "nrm": np.repeat(nrm[s][None].astype(np.float64), c, 0),
                      "uv": np.repeat(uv[s][None].astype(np.float64), c, 0), "alpha": alpha, "t": t})
    return polys


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--light", default="side")
    a = ap.parse_args()
    out_bin = Path(tempfile.gettempdir()) / "mgsvcs_hair_bake" / "strands.bin"
    build_and_run(out_bin)
    polys = load_strands(out_bin)
    cards = load_cards(hs.CAPTURE)
    tex = load_hair_textures(hs.CAPTURE)
    sfx = "" if a.light == "side" else "_" + a.light
    fox = load_frame(hs.CAPTURE, "fox" + sfx)
    bald = load_frame(hs.CAPTURE, "bald" + sfx)
    k = SimpleNamespace(ss=4, opacity=0.4, shadow=0.2, ao=0.3, spec=0.13, spec_exp=50.0, second=0.4, ms=0.2, root=0.8,
                        tip=1.12, glint=0.03, skin=0.6, skin_ao=0.35, light=a.light, tag="_cpp")
    import time
    hs.render_and_save(polys, cards, tex, fox, bald, k, time.time())
    subprocess.run([sys.executable, "-I", str(ROOT / "tests" / "hair_lab_sheet.py"), a.light, "_g_tuned=groom (Python)",
                    "_cpp=groom (plugin C++ bake)", "--out", f"groom_cpp_vs_python_{a.light}"], check=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
