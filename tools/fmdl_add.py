"""Structural FMDL 2.04 (MGSV TPP) writer: parse every block into records, append meshes copied from another model,
write the file back with all counts / offsets recomputed. Complements tools/fmdl_tool.py (in-place edits).

Layout (record sizes measured on bik0_main0_def.fmdl / plv0_main0_def.fmdl, 2026-10-14; unedited files round-trip
byte-identical, see main()):
  header 0x40, block table (count0 x 8 B, count1 x 12 B), section 0 = blocks packed back to back, padded to 16;
  section 1 = block 0 (material parameter float4s) + block 2 (buffers: positions, vertex data, u16 indices).
  section-0 record sizes: 0 bone 0x30, 1 mesh group 8, 2 mesh group entry 0x20, 3 mesh 0x30, 4 material instance 0x10,
  5 bone group 0x44, 6 texture 4, 7 material param 4, 8 material 4, 9 mesh format info 8, 10 mesh format 8,
  11 vertex format 4, 13 bounding box 0x20, 14 buffer offset 0x10, 16 LOD info 0x10, 17 face info 8, 18 8,
  20 0x80, 21 path code 8, 22 name code 8.
  mesh (0x30): u8 alpha, u8 shadow, u16, u16 material instance, u16 bone group, u16 index, u16 vertex count, u32,
     u32 first index, u32 index count, u64 first face info.
  mesh group (8): u16 name, u16 invisible, i16 parent, i16 -1.   group entry (0x20): +4 u16 group, +6 u16 mesh count,
     +8 u16 first mesh, +10 u16 entry index, +16 u16 first face info.
  material instance (0x10): u16 name, u16, u16 material, u8 textures, u8 params, u16 first texture, u16 first param.
  texture (block 6): u16 name, u16 path (21). material param (block 7): u16 name, u16 ref = a block-6 index for the
     instance's textures (listed first), a sec1-block-0 float4 index for its parameters. material (8): u16 name, u16 type.
  mesh format info (8): u8 formats, u8 vertex formats, u8, u8, u16 first format, u16 first vertex format.
  mesh format (8): u8 buffer, u8 vertex formats, u8 stride, u8 type, u32 offset in that buffer.
  vertex format (4): u8 usage, u8 format, u16 offset.   buffer offset (0x10): u32 last, u32 length, u32 offset, u32.

Usage: python tools/fmdl_add.py roundtrip <model.fmdl>...
"""
from __future__ import annotations

import struct
import sys

REC = {0: 0x30, 1: 8, 2: 0x20, 3: 0x30, 4: 0x10, 5: 0x44, 6: 4, 7: 4, 8: 4, 9: 8, 10: 8, 11: 4, 12: 8, 13: 0x20,
       14: 0x10, 15: 8, 16: 0x10, 17: 8, 18: 8, 19: 8, 20: 0x80, 21: 8, 22: 8}


class FmdlFile:
    def __init__(self, path: str):
        d = open(path, "rb").read()
        self.head = bytearray(d[:0x40])
        table, _, _, c0, c1, s0, s0len, s1, s1len = struct.unpack_from("<QQQIIIIII", d, 8)
        self.order0, self.blocks, self.order1, self.sec1 = [], {}, [], {}
        o = table
        offs = []
        for _ in range(c0):
            bid, n, off = struct.unpack_from("<HHI", d, o)
            o += 8
            offs.append((bid, n, off))
        for bid, n, off in offs:
            self.order0.append(bid)
            self.blocks[bid] = [bytearray(d[s0 + off + i * REC[bid]: s0 + off + (i + 1) * REC[bid]]) for i in range(n)]
        for _ in range(c1):
            bid, off, ln = struct.unpack_from("<III", d, o)
            o += 12
            self.order1.append(bid)
            self.sec1[bid] = bytearray(d[s1 + off: s1 + off + ln])
        self.table = table
        self.s0 = s0
        self.tail_s0 = d[s0 + s0len - 0:s0 + s0len] if False else b""

    # ---- buffers (sec1 block 2): [0] positions, [1] vertex data, [2] indices, located by block 14 -------------------
    def buffer_parts(self):
        out = []
        for rec in self.blocks[14]:
            last, length, off, _ = struct.unpack_from("<IIII", rec, 0)
            out.append(bytearray(self.sec1[2][off:off + length]))
        return out

    def set_buffer_parts(self, parts):
        blob = bytearray()
        for k, (rec, part) in enumerate(zip(self.blocks[14], parts)):
            blob += b"\0" * (-len(blob) % 16)
            struct.pack_into("<III", rec, 0, 1 if k == len(parts) - 1 else 0, len(part), len(blob))
            blob += part
        blob += b"\0" * (-len(blob) % 16)
        self.sec1[2] = blob

    def pack(self) -> bytes:
        c0, c1 = len(self.order0), len(self.order1)
        table = 0x40
        s0 = table + c0 * 8 + c1 * 12
        s0 = (s0 + 15) // 16 * 16
        sec0 = bytearray()
        tab = bytearray()
        for bid in self.order0:
            if bid == 13:   # only the bounding-box block starts 16-aligned (measured on 6 models)
                sec0 += bytes(-len(sec0) % 16)
            tab += struct.pack("<HHI", bid, len(self.blocks[bid]), len(sec0))
            for rec in self.blocks[bid]:
                sec0 += rec
        sec0 += b"\0" * (-len(sec0) % 16)
        sec1 = bytearray()
        for bid in self.order1:
            sec1 += b"\0" * (-len(sec1) % 16)
            tab += struct.pack("<III", bid, len(sec1), len(self.sec1[bid]))
            sec1 += self.sec1[bid]
        head = bytearray(self.head)
        s1 = s0 + len(sec0)
        struct.pack_into("<Q", head, 8, table)
        struct.pack_into("<IIIIII", head, 0x20, c0, c1, s0, len(sec0), s1, len(sec1))
        out = head + tab
        out += b"\0" * (s0 - len(out))
        return bytes(out + sec0 + sec1)


# ---- copying meshes ----------------------------------------------------------------------------------------------
def _name(f: FmdlFile, h: int) -> int:
    """index of a name hash in block 22, appended if missing"""
    for i, rec in enumerate(f.blocks[22]):
        if struct.unpack_from("<Q", rec)[0] == h:
            return i
    f.blocks[22].append(bytearray(struct.pack("<Q", h)))
    return len(f.blocks[22]) - 1


def _path(f: FmdlFile, h: int) -> int:
    for i, rec in enumerate(f.blocks[21]):
        if struct.unpack_from("<Q", rec)[0] == h:
            return i
    f.blocks[21].append(bytearray(struct.pack("<Q", h)))
    return len(f.blocks[21]) - 1


def copy_material_instance(dst: FmdlFile, src: FmdlFile, mi: int, cache: dict) -> int:
    if mi in cache:
        return cache[mi]
    rec = src.blocks[4][mi]
    name, _, mat, ntex, npar, ftex, fpar = struct.unpack_from("<HHHBBHH", rec)
    sname = lambda i: struct.unpack_from("<Q", src.blocks[22][i])[0]
    spath = lambda i: struct.unpack_from("<Q", src.blocks[21][i])[0]
    mrec = src.blocks[8][mat]
    mname, mtype = struct.unpack_from("<HH", mrec)
    dst.blocks[8].append(bytearray(struct.pack("<HH", _name(dst, sname(mname)), _name(dst, sname(mtype)))))
    new_mat = len(dst.blocks[8]) - 1
    # block 7 holds both kinds of references, a material's textures first then its parameters: a texture reference
    # = (name, index into block 6 {name, path}), a parameter reference = (name, float4 index in sec1 block 0)
    new_ftex = len(dst.blocks[7])
    for t in range(ntex):
        rn, ti = struct.unpack_from("<HH", src.blocks[7][ftex + t])
        tn, tp = struct.unpack_from("<HH", src.blocks[6][ti])
        dst.blocks[6].append(bytearray(struct.pack("<HH", _name(dst, sname(tn)), _path(dst, spath(tp)))))
        dst.blocks[7].append(bytearray(struct.pack("<HH", _name(dst, sname(rn)), len(dst.blocks[6]) - 1)))
    new_fpar = len(dst.blocks[7])
    for p in range(npar):
        pn, pr = struct.unpack_from("<HH", src.blocks[7][fpar + p])
        dst.sec1[0] += src.sec1[0][pr * 16:(pr + 1) * 16]
        dst.blocks[7].append(bytearray(struct.pack("<HH", _name(dst, sname(pn)), len(dst.sec1[0]) // 16 - 1)))
    out = bytearray(rec)
    struct.pack_into("<HHHBBHH", out, 0, _name(dst, sname(name)), 0, new_mat, ntex, npar, new_ftex, new_fpar)
    dst.blocks[4].append(out)
    cache[mi] = len(dst.blocks[4]) - 1
    return cache[mi]


def copy_mesh_group(dst: FmdlFile, src: FmdlFile, group: int, bone_group: int, transform, cache: dict) -> list[int]:
    """Append every mesh of src mesh-group `group` to dst as a new mesh group with the same name hash and visibility.
    transform(positions list of (x, y, z)) -> new positions; all vertices are bound 100 % to slot 0 of `bone_group`."""
    grec = src.blocks[1][group]
    gname, ginv, gpar, gunk = struct.unpack_from("<HHhh", grec)
    entry = next(e for e in src.blocks[2] if struct.unpack_from("<H", e, 4)[0] == group)
    count, first = struct.unpack_from("<HH", entry, 6)
    sname = struct.unpack_from("<Q", src.blocks[22][gname])[0]
    dst.blocks[1].append(bytearray(struct.pack("<HHhh", _name(dst, sname), ginv, 0, gunk)))
    new_group = len(dst.blocks[1]) - 1
    src_parts = src.buffer_parts()
    parts = dst.buffer_parts()
    new_meshes = []
    first_new = len(dst.blocks[3])
    for m in range(first, first + count):
        mrec = src.blocks[3][m]
        mi, _, _, nv = struct.unpack_from("<HHHH", mrec, 4)
        fidx, nidx = struct.unpack_from("<II", mrec, 16)
        # formats
        nmf, nvf, u2, u3, fmf, fvf = struct.unpack_from("<BBBBHH", src.blocks[9][m])
        new_fmf, new_fvf = len(dst.blocks[10]), len(dst.blocks[11])
        vf = fvf
        pos_elem = None
        skin_elems = {}
        for k in range(nmf):
            bi, cnt, stride, typ, off = struct.unpack_from("<BBBBI", src.blocks[10][fmf + k])
            data = bytearray(src_parts[bi][off: off + stride * nv])
            for j in range(cnt):
                usage, fmt, eoff = struct.unpack_from("<BBH", src.blocks[11][vf + j])
                dst.blocks[11].append(bytearray(src.blocks[11][vf + j]))
                if usage == 0:
                    pos_elem = (data, stride, eoff)
                if usage in (1, 7):
                    skin_elems[usage] = (data, stride, eoff)
            vf += cnt
            if pos_elem is not None and pos_elem[0] is data:
                pts = [struct.unpack_from("<3f", data, v * stride + pos_elem[2]) for v in range(nv)]
                for v, p in enumerate(transform(pts)):
                    struct.pack_into("<3f", data, v * stride + pos_elem[2], *p)
            for usage, (sd, ss, so) in skin_elems.items():
                if sd is data:
                    for v in range(nv):
                        sd[v * ss + so: v * ss + so + 4] = bytes([255, 0, 0, 0]) if usage == 1 else bytes(4)
            parts[bi] += b"\0" * (-len(parts[bi]) % 16)
            new_off = len(parts[bi])
            parts[bi] += data
            out = bytearray(src.blocks[10][fmf + k])
            struct.pack_into("<I", out, 4, new_off)
            dst.blocks[10].append(out)
        dst.blocks[9].append(bytearray(struct.pack("<BBBBHH", nmf, nvf, u2, u3, new_fmf, new_fvf)))
        # indices (mesh-local, u16)
        first_new_idx = len(parts[2]) // 2
        parts[2] += src_parts[2][fidx * 2:(fidx + nidx) * 2]
        new_index = len(dst.blocks[3])
        out = bytearray(mrec)
        struct.pack_into("<HHHH", out, 4, copy_material_instance(dst, src, mi, cache), bone_group, new_index, nv)
        struct.pack_into("<II", out, 16, first_new_idx, nidx)
        struct.pack_into("<Q", out, 24, len(dst.blocks[17]))
        dst.blocks[3].append(out)
        dst.blocks[17].append(bytearray(struct.pack("<II", first_new_idx, nidx)))
        new_meshes.append(new_index)
    dst.set_buffer_parts(parts)
    e = bytearray(0x20)
    struct.pack_into("<HHHH", e, 4, new_group, count, first_new, len(dst.blocks[2]))
    struct.pack_into("<H", e, 16, first_new)
    dst.blocks[2].append(e)
    return new_meshes


def main() -> None:
    if len(sys.argv) >= 3 and sys.argv[1] == "roundtrip":
        for p in sys.argv[2:]:
            same = FmdlFile(p).pack() == open(p, "rb").read()
            print(("round-trip OK   " if same else "round-trip DIFF  ") + p)


if __name__ == "__main__":
    main()
