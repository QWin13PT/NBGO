"""Copy MGSV's UI font from your own unpacked game files into the deploy payload.

The menu reads [menu] game_font (default mgsvcs_ui\\font_def_ltn.ffnt) from the game folder. The font is the
game's, so it is never committed: it comes from game_dumps/ (gitignored, unpacked with GzsTool from a copy of
master/data1.dat) and goes to dist/ (gitignored); tools/deploy.py then deploys it like any payload file and
--rollback removes it.

Usage: python tools/stage_ui_font.py [--font font_def_ltn]
"""

from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = ROOT / "game_dumps" / "qar" / "data1_dat" / "Assets" / "tpp" / "font"
OUT_DIR = ROOT / "dist" / "mgsvcs_ui"


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--font", default="font_def_ltn", help="FFNT name in /Assets/tpp/font (default font_def_ltn)")
    args = p.parse_args()

    src = FONT_DIR / f"{args.font}.ffnt"
    if not src.is_file():
        print(f"Not found: {src}\nUnpack a copy of master/data1.dat into game_dumps/qar/ with GzsTool first.")
        return 1
    if src.read_bytes()[:4] != b"FXFT":
        print(f"{src} is not an FFNT (no FXFT header)")
        return 1
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    dest = OUT_DIR / src.name
    shutil.copy2(src, dest)
    print(f"staged {dest.relative_to(ROOT)} ({dest.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
