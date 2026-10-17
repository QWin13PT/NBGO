"""Ask the analysed mgsvtpp.exe questions through Ghidra headless (read-only) and write a plain-text report.

Setup (one time, done 2026-10-17): Ghidra 12.1.4 + Temurin JDK 21 unzipped in C:/Users/Miguel/Tools, Ghidra's
support/launch.properties JAVA_HOME_OVERRIDE pointing at the JDK, project C:/Users/Miguel/GhidraProjects/mgsvtpp_1_0_15_4
(auto-analysed import of a checksummed copy of the 1.0.15.4 exe; the game folder is never touched).
Override paths with MGSVCS_GHIDRA / MGSVCS_GHIDRA_PROJECT.

Queries: one per line, commands listed at the top of tools/ghidra/MgsvQuery.java. Examples in tools/ghidra/queries/.
Usage: python -I tools/ghidra_query.py tools/ghidra/queries/<name>.txt [--out <report.txt>] [--program mgsvtpp.exe]
Default report: analysis/raw/ghidra/<name>.txt (gitignored: it holds decompiled game code). Put conclusions in analysis/*.md.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
GHIDRA = Path(os.environ.get("MGSVCS_GHIDRA", r"C:\Users\Miguel\Tools\ghidra_12.1.4_PUBLIC"))
PROJECT = Path(os.environ.get("MGSVCS_GHIDRA_PROJECT", r"C:\Users\Miguel\GhidraProjects\mgsvtpp_1_0_15_4"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("queries", type=Path)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--program", default="mgsvtpp.exe", help="program name inside the Ghidra project")
    ap.add_argument("--maxmem", default="8G")
    a = ap.parse_args()

    out = a.out or REPO / "analysis" / "raw" / "ghidra" / (a.queries.stem + ".txt")
    out.parent.mkdir(parents=True, exist_ok=True)
    bat = GHIDRA / "support" / "analyzeHeadless.bat"
    if not bat.is_file() or not PROJECT.with_suffix(".gpr").is_file():
        print(f"missing Ghidra ({bat}) or project ({PROJECT}.gpr)", file=sys.stderr)
        return 2
    if PROJECT.with_suffix(".lock").exists():
        print("project is locked: another Ghidra (the analysis or a query) is still running", file=sys.stderr)
        return 3

    # analyzeHeadless.bat trips over brackets and is touchy about spaces, so every path it sees is a plain temp path.
    with tempfile.TemporaryDirectory(prefix="mgsvcs_ghidra_") as tmp:
        t = Path(tmp)
        shutil.copy2(REPO / "tools" / "ghidra" / "MgsvQuery.java", t / "MgsvQuery.java")
        shutil.copy2(a.queries, t / "queries.txt")
        cmd = [str(bat), str(PROJECT.parent), PROJECT.name, "-process", a.program, "-noanalysis", "-readOnly",
               "-scriptPath", str(t), "-postScript", "MgsvQuery.java", str(t / "report.txt"), str(t / "queries.txt"),
               "-log", str(t / "ghidra.log")]
        env = dict(os.environ, GHIDRA_HEADLESS_MAXMEM=a.maxmem)
        t0 = time.time()
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, errors="replace")
        if not (t / "report.txt").is_file():
            sys.stderr.write(r.stdout[-4000:] + r.stderr[-4000:])
            print(f"no report (exit {r.returncode})", file=sys.stderr)
            return 1
        shutil.copy2(t / "report.txt", out)
        errors = [ln for ln in r.stdout.splitlines() if "ERROR" in ln or "Exception" in ln]
    print(f"{out}  ({out.stat().st_size // 1024} KB, {time.time() - t0:.0f} s)")
    for ln in errors[:10]:
        print("  ghidra:", ln.strip())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
