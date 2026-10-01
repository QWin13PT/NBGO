"""Install tools/hooks/pre-commit.py as the repo's .git/hooks/pre-commit."""

from __future__ import annotations

import sys
from pathlib import Path

HOOK_BODY = """#!/bin/sh
# MGSV-CS: block dumps / binaries / oversized files.
ROOT=$(git rev-parse --show-toplevel)
if command -v python >/dev/null 2>&1; then
  exec python "$ROOT/tools/hooks/pre-commit.py"
fi
if command -v python3 >/dev/null 2>&1; then
  exec python3 "$ROOT/tools/hooks/pre-commit.py"
fi
if command -v py >/dev/null 2>&1; then
  exec py -3 "$ROOT/tools/hooks/pre-commit.py"
fi
echo "MGSV-CS pre-commit: Python 3.11+ is required." >&2
exit 1
"""


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent.parent


def install(root: Path | None = None) -> Path:
    root = root or repo_root()
    git_dir = root / ".git"
    if not git_dir.exists():
        raise SystemExit(f"Not a git repository: {root}")
    hooks = git_dir / "hooks"
    hooks.mkdir(parents=True, exist_ok=True)
    dest = hooks / "pre-commit"
    dest.write_text(HOOK_BODY.replace("\r\n", "\n"), encoding="utf-8")
    try:
        dest.chmod(dest.stat().st_mode | 0o111)
    except OSError:
        pass
    return dest


def main() -> int:
    dest = install()
    print(f"Installed {dest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
