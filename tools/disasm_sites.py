"""Disassemble the code round each IGCS pattern hit (tools/aob_scan.py) in the exe on disk (read-only).

Usage: python tools/disasm_sites.py mgsvtpp.exe [site ...]   (needs: pip install capstone)
"""
from __future__ import annotations
import struct, sys
import capstone
sys.path.insert(0, __file__.rsplit("\\", 1)[0].rsplit("/", 1)[0])
import aob_scan


def sections(data: bytes):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    base = struct.unpack_from("<Q", data, pe + 48)[0]
    out = []
    for i in range(nsec):
        o = pe + 24 + opt + 40 * i
        vsz, va, rsz, raw = struct.unpack_from("<IIII", data, o + 8)
        out.append((data[o:o + 8].rstrip(b"\0").decode(), va, rsz, raw))
    return base, out


def main() -> int:
    data = open(sys.argv[1], "rb").read()
    want = set(sys.argv[2:])
    base, secs = sections(data)
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    for key, pat in aob_scan.PATTERNS.items():
        if want and key not in want:
            continue
        hits = [m.start() for m in aob_scan.to_regex(pat).finditer(data)]
        if len(hits) != 1:
            print(f"== {key}: {len(hits)} hits, skipped")
            continue
        off = hits[0]
        sec = next(s for s in secs if s[3] <= off < s[3] + s[2])
        rva = sec[1] + off - sec[3]
        print(f"== {key}: file {off:#x}  rva {rva:#x}")
        start = off - 0x30
        for ins in md.disasm(data[start:off + 0x50], base + sec[1] + start - sec[3]):
            mark = ">>" if base + rva <= ins.address < base + rva + len(pat.split()) else "  "
            print(f"  {mark} {ins.address - base:#09x}  {ins.bytes.hex(' '):30s} {ins.mnemonic} {ins.op_str}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
