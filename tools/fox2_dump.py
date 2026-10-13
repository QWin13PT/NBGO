"""Dump a Fox DataSetFile2 (.fox2) from your own unpacked game files (read-only): entities and their properties,
names resolved through the file's own string table.

Layout per pt-pc docs/formats/fox2.md (MIT; same format version 0x35 as MGSV): 0x20 header, entities (0x40 header,
static then dynamic properties of 0x20-byte headers + payload), string table {u64 hash, u32 len, bytes}.

Usage: python tools/fox2_dump.py file.fox2 [--types Color,float,String]
"""
from __future__ import annotations

import argparse
import struct

TYPES = {0: ("int8", 1, "<b"), 1: ("uint8", 1, "<B"), 2: ("int16", 2, "<h"), 3: ("uint16", 2, "<H"),
         4: ("int32", 4, "<i"), 5: ("uint32", 4, "<I"), 6: ("int64", 8, "<q"), 7: ("uint64", 8, "<Q"),
         8: ("float", 4, "<f"), 9: ("double", 8, "<d"), 10: ("bool", 1, "<B"), 11: ("String", 8, "<Q"),
         12: ("Path", 8, "<Q"), 13: ("EntityPtr", 8, "<Q"), 14: ("Vector3", 16, "<4f"), 15: ("Vector4", 16, "<4f"),
         16: ("Quat", 16, "<4f"), 17: ("Matrix3", 36, "<9f"), 18: ("Matrix4", 64, "<16f"), 19: ("Color", 16, "<4f"),
         20: ("FilePtr", 8, "<Q"), 21: ("EntityHandle", 8, "<Q"), 22: ("EntityLink", 32, "<4Q"), 24: ("WideVector3", 16, "<3f2H")}


def strings(d: bytes) -> dict[int, str]:
    off = struct.unpack_from("<I", d, 0x0C)[0]
    out = {}
    while off + 12 <= len(d):
        h, n = struct.unpack_from("<QI", d, off)
        if h == 0:
            break
        out[h] = d[off + 12:off + 12 + n].decode("utf-8", "replace")
        off += 12 + n
    return out


def fmt(t: int, v, names: dict[int, str]) -> str:
    if t in (11, 12, 20):
        return repr(names.get(v, f"#{v:x}"))
    if t == 19:
        return "rgba(" + ", ".join(f"{c:.3f}" for c in v) + ")"
    if isinstance(v, tuple):
        return "(" + ", ".join(f"{c:.4g}" if isinstance(c, float) else str(c) for c in v) + ")"
    return f"{v:.4g}" if isinstance(v, float) else str(v)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--types", default="")
    args = ap.parse_args()
    want = set(t for t in args.types.split(",") if t)
    d = open(args.file, "rb").read()
    names = strings(d)
    count, first = struct.unpack_from("<I", d, 8)[0], struct.unpack_from("<I", d, 0x10)[0]
    off = first
    for _ in range(count):
        cls = names.get(struct.unpack_from("<Q", d, off + 0x1C)[0], "?")
        nst, ndy = struct.unpack_from("<HH", d, off + 0x24)
        size = struct.unpack_from("<I", d, off + 0x30)[0]
        p = off + struct.unpack_from("<I", d, off + 0x28)[0]
        lines = []
        ename = ""
        for _k in range(nst + ndy):
            h, t, cont, n, poff, psize = struct.unpack_from("<QBBHHH", d, p)
            pname = names.get(h, f"#{h:x}")
            if t in TYPES:
                tname, tsize, tf = TYPES[t]
                q = p + poff
                vals = []
                for _e in range(n):
                    if cont == 2:  # StringMap: key hash, value, pad to 16
                        key = struct.unpack_from("<Q", d, q)[0]
                        v = struct.unpack_from(tf, d, q + 8)
                        vals.append(f"{names.get(key, hex(key))}={fmt(t, v if len(v) > 1 else v[0], names)}")
                        q += (8 + tsize + 15) // 16 * 16
                    else:
                        v = struct.unpack_from(tf, d, q)
                        vals.append(fmt(t, v if len(v) > 1 else v[0], names))
                        q += tsize
                if pname == "name" and t == 11:
                    ename = vals[0] if vals else ""
                if not want or tname in want:
                    shown = ", ".join(vals[:12]) + (" ..." if len(vals) > 12 else "")
                    lines.append(f"    {pname}: {tname}[{n}] {shown}")
            p += psize
        if lines:
            print(f"{cls} {ename}")
            print("\n".join(lines))
        off += size


if __name__ == "__main__":
    main()
