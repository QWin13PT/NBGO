"""Whole reference chain for exported captures (ADR-0040 Stage 0).

    python tools/ref_run.py sky_sun_clear_day [more capture names] [--spp 256] [--bounces 3]

Per capture (needs captures/emu/ref_<name>/ from tools/rdc_export_scene.py):
  1. tools/ref_scene_build.py   world-space triangles + the R1 depth gate
  2. tools/ref_prepare.py       tracer input, sun colour fit
  3. tests/ref/ref_trace.cpp    two seeds (built once by tests/ref/run_ref.bat)
  4. tools/ref_compare.py       R3 gates, R4 scores, PNGs; the text goes to captures/emu/ref_<name>/ref_report.txt
"""

from __future__ import annotations

import argparse
import contextlib
import io
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import ref_prepare  # noqa: E402
import ref_scene_build  # noqa: E402

EXE = os.path.join(os.environ.get("TEMP", ROOT), "mgsvcs_ref", "ref_trace.exe")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("captures", nargs="+")
    ap.add_argument("--spp", type=int, default=256)
    ap.add_argument("--bounces", type=int, default=3)
    a = ap.parse_args()
    if not os.path.exists(EXE):
        subprocess.run(["cmd", "/c", os.path.join("tests", "ref", "run_ref.bat"), a.captures[0], "1", "0", "1",
                        "ref_out_build"], cwd=ROOT, check=True)
    for name in a.captures:
        folder = os.path.join(ROOT, "captures", "emu", "ref_" + name)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            print("#### %s" % name)
            ref_scene_build.build(folder)
            ref_prepare.prepare(folder)
        for seed, out in ((1, "ref_out"), (2, "ref_out_s2")):
            subprocess.run([EXE, folder, str(a.spp), str(a.bounces), str(seed), out], check=True,
                           stdout=subprocess.DEVNULL)
        r = subprocess.run([sys.executable, os.path.join(HERE, "ref_compare.py"), folder, "--seed2",
                            os.path.join(folder, "ref_out_s2")], capture_output=True, text=True, check=True)
        text = buf.getvalue() + r.stdout
        open(os.path.join(folder, "ref_report.txt"), "w", encoding="utf-8").write(text)
        print(text)


if __name__ == "__main__":
    main()
