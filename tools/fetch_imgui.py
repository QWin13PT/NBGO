"""Fetch the pinned Dear ImGui release into third_party/imgui/ (ADR-0028).

MIT license (third_party/imgui/LICENSE.txt). third_party/ is gitignored; this script is the
record of what we build against. Checks the tag resolves to the pinned commit.

Usage:  python tools/fetch_imgui.py
"""
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DEST = ROOT / "third_party" / "imgui"
REPO = "https://github.com/ocornut/imgui.git"
TAG = "v1.92.9"
COMMIT = "01380c579715e62fb9a8d6ec0502c4ea83bfde6e"


def head(path: pathlib.Path) -> str:
    return subprocess.run(["git", "-C", str(path), "rev-parse", "HEAD"], capture_output=True, text=True,
        check=True).stdout.strip()


def main() -> int:
    if not (DEST / "imgui.cpp").exists():
        DEST.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["git", "clone", "-q", "--depth", "1", "--branch", TAG, REPO, str(DEST)], check=True)
    got = head(DEST)
    if got != COMMIT:
        print(f"MISMATCH: {DEST} is at {got}, expected {TAG} = {COMMIT}")
        return 1
    print(f"ok imgui {TAG} ({COMMIT})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
