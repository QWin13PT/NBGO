"""Read-only check: does mgsvtpp.exe match the wiki CheckModuleHook signature?

Never patches. Source of bytes: MGSV Modding Wiki
https://mgsvmoddingwiki.github.io/Attaching_graphics_debuggers/
(raw: wiki/Attaching_graphics_debuggers.md on mgsvmoddingwiki/mgsvmoddingwiki.github.io)
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

# Wiki: "memory pattern / signature for fox::gr::dg::CheckModuleHook"
# tested 1.0.15.3 and 1.0.15.4, English and Japanese.
CHECKMODULEHOOK_MASKED = bytes.fromhex("75 2D FF 15")  # then 4 wildcard bytes, then:
CHECKMODULEHOOK_SUFFIX = bytes.fromhex("49 8B 14 FF")

# Wiki table: 1.0.15.4 English file offset and the two-byte jump edit.
WIKI_EN_1514_FILE_OFFSET = 0x2B90AB
WIKI_ORIGINAL_JNZ = bytes.fromhex("75 2D")
WIKI_REPLACE_JMP = bytes.fromhex("EB 2D")

# Wiki: DgDx11::Initialize JZ pattern (do not confuse with the 2-byte table edit).
INITIALIZE_JZ_PREFIX = bytes.fromhex("0F 84 1F 04 00 00 C7 44 24 48 40 00 00 00")

OLD_WIKI_FILE_OFFSET = 0x2BA642  # 1.0.15.3-era prose; must not be used on 1.0.15.4 if bytes differ.


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def game_exe_from_config(root: Path, cli_game_dir: str | None) -> Path:
    if cli_game_dir:
        return Path(cli_game_dir).expanduser().resolve() / "mgsvtpp.exe"
    cfg_path = root / "config.local.json"
    if not cfg_path.is_file():
        raise SystemExit("No --game-dir and no config.local.json")
    data = json.loads(cfg_path.read_text(encoding="utf-8"))
    return Path(data["game_dir"]).expanduser().resolve() / "mgsvtpp.exe"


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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify wiki CheckModuleHook bytes (read-only).")
    parser.add_argument("--game-dir", help="Folder that contains mgsvtpp.exe")
    args = parser.parse_args(argv)
    exe = game_exe_from_config(repo_root(), args.game_dir)
    if not exe.is_file():
        print(f"error: missing {exe}", file=sys.stderr)
        return 1
    data = exe.read_bytes()
    print(f"exe: {exe}")
    print(f"size: {len(data)}")

    at_table = data[WIKI_EN_1514_FILE_OFFSET : WIKI_EN_1514_FILE_OFFSET + 12]
    print(f"wiki EN 1.0.15.4 file+0x{WIKI_EN_1514_FILE_OFFSET:X}: {at_table.hex(' ')}")
    table_ok = at_table[:2] == WIKI_ORIGINAL_JNZ
    print(f"table two-byte JNZ 75 2D: {'MATCH' if table_ok else 'MISMATCH — STOP'}")

    cmh = find_masked(data, CHECKMODULEHOOK_MASKED, CHECKMODULEHOOK_SUFFIX, 4)
    print(f"CheckModuleHook signature hits: {[hex(h) for h in cmh]}")
    init = []
    start = 0
    while True:
        i = data.find(INITIALIZE_JZ_PREFIX, start)
        if i < 0:
            break
        init.append(i)
        start = i + 1
    print(f"DgDx11.Initialize JZ signature hits: {[hex(h) for h in init]}")

    old = data[OLD_WIKI_FILE_OFFSET : OLD_WIKI_FILE_OFFSET + 6]
    print(f"old prose file+0x{OLD_WIKI_FILE_OFFSET:X}: {old.hex(' ')} (do not use if not 0F 84 1F 04 00 00)")

    patched_already = at_table[:2] == WIKI_REPLACE_JMP
    if patched_already:
        print("NOTE: two bytes already look like the wiki JMP (EB 2D).")

    ok = table_ok and cmh == [WIKI_EN_1514_FILE_OFFSET]
    print("RESULT:", "OK — English 1.0.15.4 table offset matches unique signature" if ok else "FAIL")
    return 0 if ok else 2


if __name__ == "__main__":
    sys.exit(main())
