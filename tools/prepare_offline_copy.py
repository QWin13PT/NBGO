"""Copy mgsvtpp.exe to mgsvtpp_offline.exe and apply the wiki two-byte hook-check patch.

Never writes mgsvtpp.exe. Requires --i-consent-offline-copy.
Wiki: https://mgsvmoddingwiki.github.io/Attaching_graphics_debuggers/
English 1.0.15.4 table: file 0x2B90AB, 75 2D -> EB 2D.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
from pathlib import Path

WIKI_EN_1514_FILE_OFFSET = 0x2B90AB
WIKI_ORIGINAL_JNZ = bytes.fromhex("75 2D")
WIKI_REPLACE_JMP = bytes.fromhex("EB 2D")
CHECKMODULEHOOK_MASKED = bytes.fromhex("75 2D FF 15")
CHECKMODULEHOOK_SUFFIX = bytes.fromhex("49 8B 14 FF")
OFFLINE_NAME = "mgsvtpp_offline.exe"
PRISTINE_NAME = "mgsvtpp.exe"


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def game_dir(cli: str | None) -> Path:
    if cli:
        return Path(cli).expanduser().resolve()
    cfg = repo_root() / "config.local.json"
    data = json.loads(cfg.read_text(encoding="utf-8"))
    return Path(data["game_dir"]).expanduser().resolve()


def find_masked(data: bytes, prefix: bytes, suffix: bytes, wild: int) -> list[int]:
    hits: list[int] = []
    start = 0
    while True:
        i = data.find(prefix, start)
        if i < 0:
            break
        if data[i + len(prefix) + wild : i + len(prefix) + wild + len(suffix)] == suffix:
            hits.append(i)
        start = i + 1
    return hits


def verify_pristine(data: bytes) -> None:
    at = data[WIKI_EN_1514_FILE_OFFSET : WIKI_EN_1514_FILE_OFFSET + 2]
    if at != WIKI_ORIGINAL_JNZ:
        raise SystemExit(
            f"STOP: pristine bytes at 0x{WIKI_EN_1514_FILE_OFFSET:X} are {at.hex(' ')}, expected 75 2D"
        )
    hits = find_masked(data, CHECKMODULEHOOK_MASKED, CHECKMODULEHOOK_SUFFIX, 4)
    if hits != [WIKI_EN_1514_FILE_OFFSET]:
        raise SystemExit(f"STOP: CheckModuleHook hits { [hex(h) for h in hits] }")


def status(gdir: Path) -> int:
    orig = gdir / PRISTINE_NAME
    offline = gdir / OFFLINE_NAME
    if not orig.is_file():
        print(f"missing {orig}", file=sys.stderr)
        return 1
    data = orig.read_bytes()
    print(f"pristine: {orig} size={len(data)}")
    print(f"pristine+0x{WIKI_EN_1514_FILE_OFFSET:X}: {data[WIKI_EN_1514_FILE_OFFSET:WIKI_EN_1514_FILE_OFFSET+2].hex(' ')}")
    if offline.is_file():
        od = offline.read_bytes()
        print(f"offline: {offline} size={len(od)}")
        print(f"offline+0x{WIKI_EN_1514_FILE_OFFSET:X}: {od[WIKI_EN_1514_FILE_OFFSET:WIKI_EN_1514_FILE_OFFSET+2].hex(' ')}")
    else:
        print("offline: not created yet")
    return 0


def apply_copy(gdir: Path) -> int:
    orig = gdir / PRISTINE_NAME
    dest = gdir / OFFLINE_NAME
    data = orig.read_bytes()
    verify_pristine(data)
    patched = bytearray(data)
    patched[WIKI_EN_1514_FILE_OFFSET : WIKI_EN_1514_FILE_OFFSET + 2] = WIKI_REPLACE_JMP
    dest.write_bytes(patched)
    check = orig.read_bytes()
    if check[WIKI_EN_1514_FILE_OFFSET : WIKI_EN_1514_FILE_OFFSET + 2] != WIKI_ORIGINAL_JNZ:
        raise SystemExit("STOP: pristine mgsvtpp.exe changed — abort")
    got = dest.read_bytes()[WIKI_EN_1514_FILE_OFFSET : WIKI_EN_1514_FILE_OFFSET + 2]
    if got != WIKI_REPLACE_JMP:
        raise SystemExit("STOP: offline copy did not take EB 2D")
    print(f"wrote {dest}")
    print("pristine mgsvtpp.exe unchanged (75 2D). Offline only. Never FOB.")
    return 0


def remove_copy(gdir: Path) -> int:
    dest = gdir / OFFLINE_NAME
    if dest.is_file():
        dest.unlink()
        print(f"removed {dest}")
    else:
        print("offline copy already absent")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Copy-only wiki hook-check patch (never mgsvtpp.exe).")
    parser.add_argument("--game-dir")
    parser.add_argument("--status", action="store_true")
    parser.add_argument("--remove", action="store_true", help="Delete mgsvtpp_offline.exe only")
    parser.add_argument(
        "--i-consent-offline-copy",
        action="store_true",
        help="Required to create/patch mgsvtpp_offline.exe",
    )
    args = parser.parse_args(argv)
    gdir = game_dir(args.game_dir)
    if args.status:
        return status(gdir)
    if args.remove:
        return remove_copy(gdir)
    if not args.i_consent_offline_copy:
        print("Refusing: pass --i-consent-offline-copy after you agree to ADR-0010.", file=sys.stderr)
        return 2
    return apply_copy(gdir)


if __name__ == "__main__":
    sys.exit(main())
