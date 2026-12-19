"""Cases of the wall relief W2 test (ADR-0062), run by tests/emu/run_wall_height_emu.bat after it built the emulator:
each case uploads a wall normal map as the game may hold it (top mips dropped), builds its heights on the GPU
(wall_height_emu.exe) and compares them with tools/relief_reference.py's texture mode. RESULT PASS / FAIL.

Usage: python -I tests/emu/wall_height_cases.py <out folder with wall_height_emu.exe and the mips>
"""
import os
import subprocess
import sys

CASES = [("cm_afgh_wall071_nrm", 0), ("cm_afgh_wall071_nrm", 1), ("cm_afgh_wall071_nrm", 2),
         ("cm_afgh_wall023_a2_nrm", 0), ("mafr_tnwl003_ir_nrm", 0),
         # picks 2 (2026-10-29): a 512 x 128 decal that does not tile (aspect 4, new), a wall decal, an Africa mud wall
         ("cm_afgh_rock001_dc_nrm", 0), ("cm_afgh_wall036_d1_nrm", 0), ("mafr_mudd001_nrm", 0)]
N = 512


def main(out: str) -> int:
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    exe = os.path.join(out, "wall_height_emu.exe")
    bad = 0
    for name, drop in CASES:
        r = subprocess.run([exe, out, name, str(drop), str(N)], cwd=root, capture_output=True, text=True)
        src = [l for l in r.stdout.splitlines() if l.startswith("SRC ")]
        if r.returncode != 0 or not src:
            print("%s drop %d: emulator failed\n%s" % (name, drop, r.stdout + r.stderr))
            bad += 1
            continue
        p = src[0].split()
        w, h, n, aspect, xred, sigma = p[1], p[2], p[3], p[4], p[5], p[6]
        tag = os.path.join(out, "%s_%d" % (name, drop))
        ref = subprocess.run([sys.executable, "-I", os.path.join(root, "tools", "relief_reference.py"), "--texture",
                              tag + ".src.f32", w, h, n, aspect, xred, "--compare", tag + ".gpu.f32"],
                             capture_output=True, text=True)
        lines = ref.stdout.strip().splitlines()
        print("%-24s top mips dropped %d (sampled %sx%s, aspect %s, GPU sigma %s): %s" % (
            name, drop, w, h, aspect, sigma, " | ".join(lines[-2:])))
        bad += ref.returncode != 0
    print("RESULT %s" % ("PASS" if bad == 0 else "FAIL (%d)" % bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
