"""Dump the node records of a Fox UI model (.uif) from your own unpacked game files (read-only).

Layout per pt-pc docs/formats/ui.md (MIT), adjusted for MGSV's version 0x0202 (FINDINGS "UI files"):
header u16 version at 0x04, node count 0x0A, node table 0x10 of {u16 id, u16 type, u32 offset};
node record (types 1-3) 76 bytes in MGSV (P.T.: 80 with a draw-order float): u16 parent, u16 ?, u16 flags,
u16 flags2, f32[2] size, f32[2] scale, f32[4] rotation, f32[4] translation, f32[4] colour, i32 palette.
Only these fields are decoded; mesh / text payloads after the record are not.

Usage: python tools/uif_dump.py file.uif [file.uif ...]
"""
from __future__ import annotations

import struct
import sys

TYPES = {0: "root", 1: "null", 2: "mesh", 3: "text"}


def dump(path: str) -> None:
    d = open(path, "rb").read()
    if d[:4] != b"UIF ":
        print(f"{path}: not a UIF")
        return
    ver = struct.unpack_from("<H", d, 4)[0]
    count = struct.unpack_from("<H", d, 0x0A)[0]
    table = struct.unpack_from("<I", d, 0x10)[0]
    name = path.replace("\\", "/").rsplit("/", 1)[-1]
    print(f"== {name}  version {ver:#06x}  nodes {count}")
    for i in range(count):
        nid, ntype, off = struct.unpack_from("<HHI", d, table + 8 * i)
        if ntype == 0:
            print(f"  [{nid:3d}] root")
            continue
        parent, _, flags, flags2 = struct.unpack_from("<HHHH", d, off)
        size = struct.unpack_from("<2f", d, off + 8)
        scale = struct.unpack_from("<2f", d, off + 16)
        trans = struct.unpack_from("<4f", d, off + 40)
        col = struct.unpack_from("<4f", d, off + 56)
        pal = struct.unpack_from("<i", d, off + 72)[0]
        rgba = "#" + "".join(f"{max(0, min(255, round(c * 255))):02x}" for c in col)
        print(f"  [{nid:3d}] {TYPES.get(ntype, ntype):4s} parent {parent:3d} flags {flags:#06x}/{flags2:#06x} "
              f"size ({size[0]:.3g},{size[1]:.3g}) scale ({scale[0]:.3g},{scale[1]:.3g}) "
              f"pos ({trans[0]:.3g},{trans[1]:.3g}) colour {rgba} ({col[0]:.3f},{col[1]:.3f},{col[2]:.3f},{col[3]:.3f})"
              f"{'' if pal == -1 else f' palette {pal}'}")


if __name__ == "__main__":
    for p in sys.argv[1:]:
        dump(p)
