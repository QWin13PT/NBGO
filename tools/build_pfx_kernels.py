"""Compile the vendored Phantom FX ray-tracing kernels (src/plugin/pfx/shaders) to DXIL headers (ADR-0069).

Same entry points and DXC flags as Phantom FX's CMakeLists.txt (cs_6_5, HLSL 2021, -O3 -WX), one header per entry point
(`GI_<entry>` byte array) in build/pfx_kernels/, which gi_renderer.cpp includes. Skips a header newer than its sources.

Usage: python -I tools/build_pfx_kernels.py [--dxc <path>] [--force]
"""
import argparse
import glob
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PFX = REPO / "src" / "plugin" / "pfx"
OUT = REPO / "build" / "pfx_kernels"
KERNELS = {
    "gi_scene.hlsl": ["ClearNewGeometries", "DebugScene", "TerrainGrid", "Skin"],
    "gi_light.hlsl": ["ClearCounters", "GenerateDispatch", "PrepareGuides", "TraceLight", "LearnAlbedo", "PurgeTiles",
                      "PopulateMultibounceCells", "PopulateCells", "UpdateTiles", "UpdateMultibounceCells", "ResolveLight",
                      "UpdateFoliageMemory", "CompositeLight"],
    "gi_shadow.hlsl": ["TraceSunShadows", "ClassifyShadowTiles", "DebugShadows", "ProbeShadows", "TraceLocalLightShadows",
                       "FilterLocalLightShadows"],
    "gi_shadow_filter.hlsl": ["FilterShadows"],
}


def find_dxc() -> str:
    dirs = sorted(glob.glob(r"C:\Program Files (x86)\Windows Kits\10\bin\10.*\x64"), reverse=True)
    for d in dirs:
        exe = Path(d) / "dxc.exe"
        if exe.is_file():
            return str(exe)
    raise SystemExit("dxc.exe not found (Windows SDK 10 bin\\<version>\\x64)")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dxc")
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args()
    dxc = a.dxc or find_dxc()
    OUT.mkdir(parents=True, exist_ok=True)
    deps = list((PFX / "shaders").glob("*")) + list((PFX / "third_party").rglob("*.h*"))
    newest = max(p.stat().st_mtime for p in deps if p.is_file())
    failed = 0
    built = 0
    for source, entries in KERNELS.items():
        for entry in entries:
            out = OUT / f"{entry}.h"
            if not a.force and out.is_file() and out.stat().st_mtime > newest:
                continue
            t0 = time.perf_counter()
            cmd = [dxc, "-nologo", "-T", "cs_6_5", "-E", entry, "-HV", "2021", "-O3", "-WX",
                   "-I", str(PFX / "third_party"), "-I", str(PFX / "third_party" / "nrd"),
                   "-Fh", str(out), "-Vn", f"GI_{entry}", str(PFX / "shaders" / source)]
            r = subprocess.run(cmd, capture_output=True, text=True)
            dt = time.perf_counter() - t0
            if r.returncode != 0:
                failed += 1
                print(f"FAIL {source}:{entry} ({dt:.1f} s)\n{r.stdout}{r.stderr}")
            else:
                built += 1
                print(f"ok   {source}:{entry} ({dt:.1f} s)")
    print(f"{built} built, {failed} failed, headers in {OUT}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
