"""Compile every src/shaders/**/*.hlsl with fxc (SM 5.0). Fail on warnings."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

PROFILE_MARKERS: tuple[tuple[tuple[str, ...], str], ...] = (
    (("-ps_", "_ps.", ".ps.", "-ps."), "ps_5_0"),
    (("-vs_", "_vs.", ".vs.", "-vs."), "vs_5_0"),
    (("-cs_", "_cs.", ".cs.", "-cs."), "cs_5_0"),
    (("-gs_", "_gs.", ".gs.", "-gs."), "gs_5_0"),
    (("-hs_", "_hs.", ".hs.", "-hs."), "hs_5_0"),
    (("-ds_", "_ds.", ".ds.", "-ds."), "ds_5_0"),
)

KITS_ROOTS = (
    Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Windows Kits" / "10" / "bin",
    Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Windows Kits" / "10" / "bin",
)


class ValidateError(Exception):
    pass


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def shaders_root(root: Path | None = None) -> Path:
    return (root or repo_root()) / "src" / "shaders"


def infer_profile(path: Path) -> str | None:
    name = path.name.lower()
    for markers, profile in PROFILE_MARKERS:
        if any(token in name for token in markers):
            return profile
    return None


def find_fxc(explicit: str | None = None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_file():
            raise ValidateError(f"fxc not found at {path}")
        return path
    env = os.environ.get("FXC") or os.environ.get("MGSVCS_FXC")
    if env:
        path = Path(env)
        if path.is_file():
            return path
        raise ValidateError(f"FXC env points at missing file: {path}")
    which = shutil_which("fxc")
    if which:
        return Path(which)
    found: list[Path] = []
    for root in KITS_ROOTS:
        if not root.is_dir():
            continue
        found.extend(root.glob("*/x64/fxc.exe"))
    if not found:
        raise ValidateError(
            "Could not find fxc.exe. Install the Windows SDK "
            "(search: 'Windows SDK microsoft download') and tick "
            "'Windows SDK for Desktop C++ x86/x64 Apps'. "
            "Then re-run, or set FXC to the full path of fxc.exe."
        )
    found.sort(key=lambda p: p.as_posix(), reverse=True)
    return found[0]


def shutil_which(name: str) -> str | None:
    from shutil import which

    return which(name)


def iter_hlsl(root: Path) -> list[Path]:
    if not root.is_dir():
        raise ValidateError(f"Shader folder missing: {root}")
    files = [p for p in sorted(root.rglob("*.hlsl")) if p.is_file()]
    return files


def compile_one(
    fxc: Path,
    shader: Path,
    profile: str,
    entry: str,
    include_dir: Path,
) -> subprocess.CompletedProcess[str]:
    cmd = [
        str(fxc),
        "/nologo",
        "/O3",
        "/WX",
        "/Zi",
        f"/E{entry}",
        f"/T{profile}",
        f"/I{include_dir}",
        str(shader),
    ]
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Compile MGSV-CS HLSL with fxc (SM 5.0, warnings as errors).")
    parser.add_argument("--fxc", help="Path to fxc.exe (otherwise search Windows Kits / PATH / FXC).")
    parser.add_argument("--entry", default="main", help="Entry function (default: main).")
    parser.add_argument("--repo-root", default=None, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)

    root = Path(args.repo_root).resolve() if args.repo_root else repo_root()
    src = shaders_root(root)

    try:
        files = iter_hlsl(src)
        if not files:
            print(f"No .hlsl files under {src}")
            return 0

        pending: list[tuple[Path, str]] = []
        skipped: list[Path] = []
        for path in files:
            profile = infer_profile(path)
            if profile is None:
                skipped.append(path)
            else:
                pending.append((path, profile))

        if skipped:
            names = ", ".join(p.relative_to(src).as_posix() for p in skipped)
            raise ValidateError(
                "Could not infer shader profile from filename "
                f"(want *ps* / *vs* / *cs* …): {names}"
            )

        fxc = find_fxc(args.fxc)
        print(f"fxc: {fxc}")
        failed = 0
        for path, profile in pending:
            rel = path.relative_to(src).as_posix()
            result = compile_one(fxc, path, profile, args.entry, src / "common")
            blob = (result.stdout or "") + (result.stderr or "")
            print(f"== {rel} ({profile}) exit={result.returncode}")
            if blob.strip():
                print(blob.rstrip())
            if result.returncode != 0:
                failed += 1

        if failed:
            print(f"{failed} shader(s) failed", file=sys.stderr)
            return 1
        print(f"OK: {len(pending)} shader(s) compiled")
        return 0
    except ValidateError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
