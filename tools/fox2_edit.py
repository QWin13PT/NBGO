"""Structural editor for Fox DataSetFile2 files (.fox2 / .parts / .veh / .ph / ...): change array lengths, add strings,
then write the file back with every size and offset recomputed. Complements tools/fox2_patch.py (in-place values).

Layout (verified 2026-10-13 on plv0_main0_def.parts and plv.veh; unedited files round-trip byte-identical):
  header 0x20: magic f2 62 6f 78 35 00 00 00, u32 entityCount, u32 stringTableOffset, u32 firstEntity (0x20), 0...
  entity: 0x40 header (+0x0A u32 address, +0x1C u64 class hash, +0x24 u16 static / u16 dynamic property count,
          +0x28 u32 property offset (0x40), +0x2C u32 size, +0x30 u32 size), then the properties
  property: 0x20 header (u64 name hash, u8 type, u8 container, u16 count, u16 0x20, u16 size, padding) + values,
          padded to 16. Strings / paths are u64 hashes into the string table.
  string table: {u64 hash, u32 len, bytes} ..., u64 0, zero pad to 16, footer 00 00 'end' + 11 x 00.
  Hashes = GzsTool Hashing.HashFileNameLegacy (tools/fmdl_names.ps1 has the same loader).
"""
from __future__ import annotations

import struct

FOOTER = b"\0\0end" + b"\0" * 11


class Prop:
    def __init__(self, raw: bytes):
        self.hash, self.type, self.cont, self.count, _, size = struct.unpack_from("<QBBHHH", raw, 0)
        self.pad = raw[16:32]
        self.values = raw[32:32 + size - 32]

    def elem_size(self) -> int:
        return len(self.values) // self.count if self.count else 0

    def pack(self) -> bytes:
        v = self.values + b"\0" * (-len(self.values) % 16)
        return struct.pack("<QBBHHH", self.hash, self.type, self.cont, self.count, 0x20, 0x20 + len(v)) + self.pad + v


class Entity:
    def __init__(self, raw: bytes):
        self.head = bytearray(raw[:0x40])
        nst, ndy = struct.unpack_from("<HH", raw, 0x24)
        self.nst = nst
        self.props: list[Prop] = []
        p = struct.unpack_from("<I", raw, 0x28)[0]
        for _ in range(nst + ndy):
            size = struct.unpack_from("<H", raw, p + 14)[0]
            self.props.append(Prop(raw[p:p + size]))
            p += size

    @property
    def class_hash(self) -> int:
        return struct.unpack_from("<Q", self.head, 0x1C)[0]

    def pack(self) -> bytes:
        body = b"".join(p.pack() for p in self.props)
        size = 0x40 + len(body)
        struct.pack_into("<HH", self.head, 0x24, self.nst, len(self.props) - self.nst)
        struct.pack_into("<III", self.head, 0x28, 0x40, size, size)
        return bytes(self.head) + body


class Fox2:
    def __init__(self, path: str):
        d = open(path, "rb").read()
        self.magic = d[:8]
        count, strtab, first = struct.unpack_from("<III", d, 8)
        self.entities: list[Entity] = []
        o = first
        for _ in range(count):
            size = struct.unpack_from("<I", d, o + 0x30)[0]
            self.entities.append(Entity(d[o:o + size]))
            o += size
        self.strings: list[tuple[int, bytes]] = []
        o = strtab
        while True:
            h, n = struct.unpack_from("<QI", d, o)
            if h == 0:
                break
            self.strings.append((h, d[o + 12:o + 12 + n]))
            o += 12 + n
        self.names = {h: s.decode("utf-8", "replace") for h, s in self.strings}

    def find(self, class_name: str, nth: int = 0) -> Entity:
        seen = 0
        for e in self.entities:
            if self.names.get(e.class_hash) == class_name:
                if seen == nth:
                    return e
                seen += 1
        raise KeyError(f"{class_name}#{nth}")

    def find_by(self, class_name: str, prop: str, value: str) -> Entity:
        """First entity of a class whose String property `prop` equals `value` (e.g. partName)."""
        for e in self.entities:
            if self.names.get(e.class_hash) != class_name:
                continue
            p = self.prop(e, prop)
            if p.count and self.names.get(struct.unpack_from("<Q", p.values, 0)[0]) == value:
                return e
        raise KeyError(f"{class_name} {prop}={value}")

    def prop(self, e: Entity, name: str) -> Prop:
        for p in e.props:
            if self.names.get(p.hash) == name:
                return p
        raise KeyError(name)

    def add_string(self, s: str, h: int) -> int:
        if h not in self.names:
            self.strings.append((h, s.encode("utf-8")))
            self.names[h] = s
        return h

    def set_array(self, e: Entity, name: str, elems: list[bytes]) -> None:
        p = self.prop(e, name)
        if p.cont == 2:
            raise ValueError("StringMap properties are not supported")
        p.count = len(elems)
        p.values = b"".join(elems)

    def pack(self) -> bytes:
        body = b"".join(e.pack() for e in self.entities)
        strtab = 0x20 + len(body)
        st = b"".join(struct.pack("<QI", h, len(s)) + s for h, s in self.strings) + b"\0" * 8
        st += b"\0" * (-(strtab + len(st)) % 16)
        head = self.magic + struct.pack("<III", len(self.entities), strtab, 0x20) + b"\0" * 12
        return head + body + st + FOOTER

    def save(self, path: str) -> None:
        open(path, "wb").write(self.pack())


if __name__ == "__main__":
    import sys
    for f in sys.argv[1:]:
        same = Fox2(f).pack() == open(f, "rb").read()
        print(("round-trip OK  " if same else "round-trip DIFF ") + f)
