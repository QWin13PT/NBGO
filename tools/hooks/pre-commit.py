"""Block game dumps, binaries, and oversized files from being committed."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

MAX_BYTES = 1_000_000
BLOCKED_SUFFIXES = (
    ".bin",
    ".rdc",
    ".cso",
    ".pdb",
    ".dds",
    ".fpk",
    ".fpkd",
    ".dat",
    ".pftxs",
    ".exe",
    ".dll",
    ".asi",
    ".png",
    ".jpg",
    ".jpeg",
    ".bmp",
    ".tga",
    ".gif",
    ".webp",
)
BLOCKED_DIR_PARTS = {
    "analysis/raw",
    "game_dumps",
    "shadercache",
    "_mgsvcs_backup",
}
README_EXCEPTIONS = {"readme.md"}


def git_root() -> Path:
    out = subprocess.check_output(
        ["git", "rev-parse", "--show-toplevel"],
        text=True,
    )
    return Path(out.strip())


def staged_files() -> list[str]:
    raw = subprocess.check_output(
        ["git", "diff", "--cached", "--name-only", "-z"],
    )
    if not raw:
        return []
    return [p.decode("utf-8", errors="replace") for p in raw.split(b"\0") if p]


def is_blocked_dir(rel: str) -> bool:
    posix = rel.replace("\\", "/").lower()
    for prefix in BLOCKED_DIR_PARTS:
        if posix == prefix or posix.startswith(prefix + "/"):
            name = Path(posix).name
            if name in README_EXCEPTIONS:
                return False
            return True
    return False


def looks_binary(path: Path) -> bool:
    try:
        chunk = path.read_bytes()[:8192]
    except OSError:
        return False
    return b"\x00" in chunk


def main() -> int:
    try:
        root = git_root()
    except subprocess.CalledProcessError:
        print("pre-commit: not inside a git work tree", file=sys.stderr)
        return 1

    errors: list[str] = []
    for rel in staged_files():
        path = root / rel
        if not path.is_file():
            continue
        posix = rel.replace("\\", "/")
        suffix = path.suffix.lower()

        if is_blocked_dir(posix):
            errors.append(f"{posix}: dumps belong in gitignored folders, not in git")
            continue
        if suffix in BLOCKED_SUFFIXES:
            errors.append(f"{posix}: blocked extension {suffix} (no game assets / captures in git)")
            continue
        try:
            size = path.stat().st_size
        except OSError as exc:
            errors.append(f"{posix}: {exc}")
            continue
        if size > MAX_BYTES:
            errors.append(f"{posix}: {size} bytes exceeds {MAX_BYTES} byte limit")
            continue
        if looks_binary(path):
            errors.append(f"{posix}: binary files are not allowed in this repo")
            continue
        if suffix in {".hlsl", ".hlsli"} and size == 0:
            errors.append(f"{posix}: empty shader")

    if errors:
        print("pre-commit blocked the commit:", file=sys.stderr)
        for line in errors:
            print(f"  - {line}", file=sys.stderr)
        print(
            "Game dumps, captures, and binaries stay local (see .gitignore).",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
