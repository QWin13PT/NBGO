"""Read / patch Fox Engine connection-point files (.fcnp, MGSV TPP) in place.

Layout (verified on plv0_main0_def.fcnp, 2026-10-13):
  0x00 header (0x20): u32 0, u32 0x20, u32 fileLen, u32 hash, ...
  entries from 0x20, 0x60 each: +0x00 u32 hash, +0x04 u32 nameOff (relative to entry start), ...,
      +0x30 position f32x4 (local to the parent bone, w=1), +0x40 rotation quat f32x4, +0x50 scale f32x4
  then one 0x14 record per entry, same order: u32 1, u32 keyHash, u32 keyOff ('Parent'), u32 valueHash, u32 valueOff
      (each offset counts from the hash field just before it)
  then the zero-terminated strings.

Usage:
  python tools/fcnp_tool.py info file.fcnp [--fmdl model.fmdl --names names.json]   (adds world positions)
  python tools/fcnp_tool.py patch file.fcnp out.fcnp edits.json
      edits.json = {"CNP_LHAND": {"pos": [x,y,z], "rot": [x,y,z,w]}, ...}   (pos is local to the parent bone)
"""
from __future__ import annotations

import argparse
import json
import struct

ENTRY = 0x60


def cstr(d: bytes, o: int) -> str:
    return d[o:d.index(b"\0", o)].decode("ascii")


class Fcnp:
    def __init__(self, path: str):
        self.d = bytearray(open(path, "rb").read())
        d = self.d
        # entries run until the first attribute record (u32 1 followed by the 'Parent' key)
        self.entries = []
        o = 0x20
        while True:
            name_off = struct.unpack_from("<I", d, o + 4)[0]
            if struct.unpack_from("<I", d, o)[0] == 1 or o + name_off >= len(d):
                break
            self.entries.append(dict(off=o, name=cstr(d, o + name_off),
                                     pos=struct.unpack_from("<3f", d, o + 0x30),
                                     rot=struct.unpack_from("<4f", d, o + 0x40)))
            o += ENTRY
        for k, e in enumerate(self.entries):
            r = o + k * 0x14
            if r + 0x14 > len(d) or struct.unpack_from("<I", d, r)[0] != 1:
                break
            key = cstr(d, r + 4 + struct.unpack_from("<I", d, r + 8)[0])
            val = cstr(d, r + 12 + struct.unpack_from("<I", d, r + 16)[0])
            e[key.lower()] = val

    def get(self, name: str) -> dict:
        for e in self.entries:
            if e["name"] == name:
                return e
        raise KeyError(name)

    def patch(self, name: str, pos=None, rot=None) -> None:
        e = self.get(name)
        if pos is not None:
            struct.pack_into("<3f", self.d, e["off"] + 0x30, *pos)
        if rot is not None:
            struct.pack_into("<4f", self.d, e["off"] + 0x40, *rot)

    def set_parent(self, name: str, parent: str) -> None:
        """Re-parent a point to another bone whose name the file already holds (some point already uses it): the
        record's value hash + offset are copied from that point's record, the offset re-based (in place)."""
        recs = self.entries[-1]["off"] + ENTRY
        k = next(i for i, e in enumerate(self.entries) if e["name"] == name)
        j = next(i for i, e in enumerate(self.entries) if e.get("parent") == parent)
        src, dst = recs + j * 0x14, recs + k * 0x14
        h, off = struct.unpack_from("<II", self.d, src + 12)
        struct.pack_into("<II", self.d, dst + 12, h, off + (src - dst))
        self.entries[k]["parent"] = parent

    def rename_parent_string(self, old: str, new: str) -> None:
        """Overwrite a parent-name string in place (new must not be longer). The record's 32-bit hash is left as it
        was (its function is unknown), so the game finds the parent by the new text only if it reads the text."""
        if len(new) > len(old):
            raise ValueError("new name longer than the old one")
        at = self.d.index(old.encode("ascii") + b"\0")
        self.d[at:at + len(old)] = new.encode("ascii") + b"\0" * (len(old) - len(new))
        for e in self.entries:
            if e.get("parent") == old:
                e["parent"] = new

    def save(self, path: str) -> None:
        open(path, "wb").write(self.d)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["info", "patch"])
    ap.add_argument("file")
    ap.add_argument("rest", nargs="*")
    ap.add_argument("--fmdl")
    ap.add_argument("--names")
    a = ap.parse_args()
    f = Fcnp(a.file)
    if a.cmd == "info":
        world = {}
        if a.fmdl:
            import os
            import sys
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            from fmdl_tool import Fmdl
            names = json.load(open(a.names)) if a.names else {}
            for b in Fmdl(a.fmdl).bones():
                world[names.get("%x" % b["hash"], "#%x" % b["hash"])] = b["world"]
        for e in f.entries:
            p = world.get(e.get("parent"))
            w = "" if p is None else " world=(%s)" % ", ".join("%.3f" % (e["pos"][k] + p[k]) for k in range(3))
            print("%-15s parent=%-16s local=(%s) rot=(%s)%s" % (
                e["name"], e.get("parent", "?"), ", ".join("%.3f" % v for v in e["pos"]),
                ", ".join("%.2f" % v for v in e["rot"]), w))
    else:
        out, edits = a.rest[0], json.load(open(a.rest[1]))
        for name, e in edits.items():
            f.patch(name, e.get("pos"), e.get("rot"))
        f.save(out)
        print("wrote", out)


if __name__ == "__main__":
    main()
