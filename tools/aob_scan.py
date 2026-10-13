"""Scan an exe's code sections (on disk, read-only) for byte patterns with ?? wildcards.

Used to check whether IGCS MGS5 camera-tool patterns (Otis_Inf, BSD-2; written for 1.0.12) still match our exe.
Usage: python tools/aob_scan.py mgsvtpp.exe
"""
from __future__ import annotations
import re, struct, sys

# IGCS Cameras/MGS5/InjectableGenericCameraSystem/InterceptorHelper.cpp, adjusted where 1.0.15.4 differs
PATTERNS = {
    "camera": "0F 28 02 0F 29 81 F0 00 00 00 0F 28 4A 10 0F 29 89 00 01 00 00 C3",
    "camera_cutscene": "0F 29 88 20 01 00 00 0F 28 44 24 40 0F 29 80 30 01 00 00 41 8B 46 60",
    "camera_cutscene_write1": "0F 29 80 20 01 00 00 0F 29 88 30 01 00 00 48 8B 81 80 00 00 00 F3 0F 10 05 ?? ?? ?? ??",  # rip offset wildcarded
    "fov_write": "F3 0F 59 8E B8 05 00 00 F3 0F 58 C8 F3 0F 11 49 0C 8B 86 24 02 00 00",
    "gamespeed_write": "F3 0F 11 7F 08 F3 0F 11 77 0C 48 8B 47 28 48 85 C0",
    "timestop_read": "48 BA 2B 15 1D 5C E5 A6 00 00 49 8B 1E 4C 8B 08 45 33 C0 48 8B C8",  # 1.0.15.4 encoding
    "fov_write1_cutscene": "F3 0F 11 40 3C 48 ?? ?? E8 ?? ?? ?? ?? 4C 8B AC 24",  # mov rcx,rsi encoding wildcarded
    "fov_write2_cutscene": "F3 0F 11 40 3C 0F B6 05 ?? ?? ?? ?? A8 01 74",
    "dof_address": "F3 41 0F 10 4E 38 F3 0F 11 8F 08 01 00 00 F3 41 0F 10 56 4C",
    "dof_write": "F3 0F 10 4D 17 F3 0F 11 8F 10 01 00 00 F3 0F 10 45 07 F3 0F 11 87 14 01 00 00",
    "weather_address": "44 8B 68 14 44 8B 60 10 F3 44 0F 10 80 D8 0E 00 00",
    "tod_address": "48 8B 03 48 8B CB F3 0F 10 8D D4 0E 00 00 FF 50 10",  # 1.0.15.4 encoding
}


def to_regex(pat: str) -> re.Pattern:
    return re.compile(b"".join(b"." if t == "??" else re.escape(bytes([int(t, 16)])) for t in pat.split()), re.S)


def main() -> int:
    data = open(sys.argv[1], "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    secs = []
    for i in range(nsec):
        o = pe + 24 + opt + 40 * i
        name = data[o:o + 8].rstrip(b"\0").decode(errors="replace")
        vsz, va, rsz, raw, chars = struct.unpack_from("<IIII", data, o + 8) + (struct.unpack_from("<I", data, o + 36)[0],)
        secs.append((name, va, rsz, raw, chars))
    print("sections:", ", ".join(f"{n}{' (code)' if c & 0x20 else ''}" for n, *_, c in secs))
    found = 0
    for key, pat in PATTERNS.items():
        rx = to_regex(pat)
        hits = []
        for name, va, rsz, raw, chars in secs:
            for m in rx.finditer(data, raw, raw + rsz):
                hits.append(f"{name}+{m.start() - raw:#x} (va {base + va + m.start() - raw:#x})")
        found += len(hits) == 1
        print(f"{key:24s} {len(hits)} hit(s) {' '.join(hits[:3])}")
    print(f"unique matches: {found}/{len(PATTERNS)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
