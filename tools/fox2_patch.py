"""Patch fixed-size values of a Fox DataSetFile2 (.fox2 / .parts / .veh / .ph ...) in place. Same walk as
tools/fox2_dump.py; only numeric/vector/bool properties (file size never changes).

edits.json: [{"entity": "PhxWheelConstraintParam#1", "prop": "radius", "value": 0.32},
             {"entity": "PhPrimitiveShapeParam#0", "prop": "size", "value": [0.25, 0.3, 1.0, 0]}, ...]
  entity = <class>#<n-th occurrence of that class, from 0>; array properties take "index" (default 0).

Usage: python tools/fox2_patch.py in.fox2 out.fox2 edits.json      (prints old -> new for every edit)
"""
from __future__ import annotations

import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fox2_dump import TYPES, strings  # noqa: E402

PATCHABLE = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 14, 15, 16, 19}


def props(d: bytes):
    """yield (entityKey, propName, typeId, container, count, valueOffset)."""
    names = strings(d)
    count, first = struct.unpack_from("<I", d, 8)[0], struct.unpack_from("<I", d, 0x10)[0]
    seen: dict[str, int] = {}
    off = first
    for _ in range(count):
        cls = names.get(struct.unpack_from("<Q", d, off + 0x1C)[0], "?")
        key = f"{cls}#{seen.get(cls, 0)}"
        seen[cls] = seen.get(cls, 0) + 1
        nst, ndy = struct.unpack_from("<HH", d, off + 0x24)
        size = struct.unpack_from("<I", d, off + 0x30)[0]
        p = off + struct.unpack_from("<I", d, off + 0x28)[0]
        for _k in range(nst + ndy):
            h, t, cont, n, poff, psize = struct.unpack_from("<QBBHHH", d, p)
            yield key, names.get(h, f"#{h:x}"), t, cont, n, p + poff
            p += psize
        off += size


def main() -> None:
    src, dst, ed = sys.argv[1:4]
    d = bytearray(open(src, "rb").read())
    edits = json.load(open(ed))
    table = {(k, pn): (t, c, n, vo) for k, pn, t, c, n, vo in props(d)}
    for e in edits:
        k = (e["entity"], e["prop"])
        if k not in table:
            raise SystemExit(f"not found: {k}")
        t, cont, n, vo = table[k]
        idx = e.get("index", 0)
        if t not in PATCHABLE or cont == 2 or idx >= n:
            raise SystemExit(f"cannot patch {k} (type {t}, container {cont}, count {n})")
        _, tsize, tf = TYPES[t]
        at = vo + idx * tsize
        old = struct.unpack_from(tf, d, at)
        new = e["value"] if isinstance(e["value"], list) else [e["value"]]
        struct.pack_into(tf, d, at, *new)
        print(f"{k[0]}.{k[1]}[{idx}]: {[round(x, 4) for x in old]} -> {new}")
    open(dst, "wb").write(d)


if __name__ == "__main__":
    main()
