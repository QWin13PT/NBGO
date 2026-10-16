"""Find code that points at a data address (RIP-relative disp32) in the exe on disk, read-only, and disassemble it.

Usage: python tools/xref_scan.py <mgsvtpp.exe> <rva_lo hex> <rva_hi hex> [--context N]
Every 4-byte value whose RIP-relative target (next byte after it + disp, also +1/+4 for an immediate after the disp)
lands in [lo, hi) is a candidate; candidates are confirmed by disassembling back from it (needs: pip install capstone).
"""
from __future__ import annotations

import argparse
import struct

import capstone
import numpy as np


def sections(data: bytes):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    base = struct.unpack_from("<Q", data, pe + 48)[0]
    out = []
    for i in range(nsec):
        o = pe + 24 + opt + 40 * i
        vsz, va, rsz, raw = struct.unpack_from("<IIII", data, o + 8)
        ch = struct.unpack_from("<I", data, o + 36)[0]
        out.append((data[o:o + 8].rstrip(b"\0").decode(errors="replace"), va, rsz, raw, ch))
    return base, out


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("lo")
    ap.add_argument("hi")
    ap.add_argument("--context", type=int, default=6)
    a = ap.parse_args()
    lo, hi = int(a.lo, 16), int(a.hi, 16)
    data = open(a.exe, "rb").read()
    base, secs = sections(data)
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    for name, va, rsz, raw, ch in secs:
        if not ch & 0x20000000:   # executable sections only
            continue
        code = np.frombuffer(data, dtype=np.uint8, count=rsz - (rsz % 4) - 4, offset=raw)
        n = len(code) - 4
        disp = (code[0:n].astype(np.int64) | code[1:n + 1].astype(np.int64) << 8 |
                code[2:n + 2].astype(np.int64) << 16 | code[3:n + 3].astype(np.int64) << 24)
        disp = np.where(disp >= 1 << 31, disp - (1 << 32), disp)
        pos = np.arange(n, dtype=np.int64) + va
        hits = set()
        for extra in (0, 1, 4):   # disp32 last, or followed by imm8 / imm32
            tgt = pos + 4 + extra + disp
            hits.update(np.nonzero((tgt >= lo) & (tgt < hi))[0].tolist())
        for k in sorted(hits):
            # find an instruction that starts before k and covers k as its RIP-relative disp
            for back in range(1, 12):
                start = k - back
                if start < 0:
                    continue
                buf = data[raw + start: raw + start + 16]
                ins = next(md.disasm(buf, base + va + start), None)
                if ins is None or ins.size <= back:
                    continue
                md.detail = False
                if "rip" in ins.op_str:
                    t = ins.address + ins.size + struct.unpack_from("<i", buf, back)[0] - base
                    if lo <= t < hi and ins.size >= back + 4:
                        print(f"\n== {name} rva {va + start:#x}: {ins.mnemonic} {ins.op_str}  -> data rva {t:#x}")
                        s0 = max(0, start - a.context * 5)
                        for i2 in md.disasm(data[raw + s0: raw + start + a.context * 7], base + va + s0):
                            mark = "  <==" if i2.address == ins.address else ""
                            print(f"   {i2.address - base:#9x}  {i2.mnemonic:8s} {i2.op_str}{mark}")
                        break


if __name__ == "__main__":
    main()
