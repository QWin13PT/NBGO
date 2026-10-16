"""Read, preview and patch Fox Engine FMDL 2.04 models (MGSV TPP) from your own unpacked game files.
Also reads FMDL 2.03 (Ground Zeroes): same blocks, but names are plain strings (block 12 -> sec1 block 3)
instead of hashes (block 22); verified on GZ dog0_main0_def.fmdl, 2026-10-14.

No Blender. Edits are in place (file size never changes), so the rest of the model stays byte-identical:
bone names / positions / parents, and which bone each vertex follows.

Layout (verified on bik0_main0_def.fmdl and plv0_main0_def.fmdl, 2026-10-13):
  header 0x40: 'FMDL', f32 version, u64 blockTableOffset, u64 flags0, u64 flags1, u32 count0, u32 count1,
               u32 sec0Offset, u32 sec0Len, u32 sec1Offset, u32 sec1Len
  table: count0 x {u16 id, u16 count, u32 offset(rel sec0)}, count1 x {u32 id, u32 offset(rel sec1), u32 len}
  sec0 blocks: 0 bones(0x30) 3 meshes(0x30) 5 boneGroups(0x44) 9 meshFormatInfo(8) 10 meshFormats(8)
               11 vertexFormats(4) 14 bufferOffsets(0x10) 22 names (u64 StrCode = GzsTool HashFileNameLegacy)
  sec1 block 2: buffers [0]=positions [1]=vertex data [2]=u16 indices
  vertex elements: usage 0 pos f32x3, 2 normal f16x4, 14 tangent f16x4, 1 weights unorm8x4, 7 bone idx u8x4 (into
  the mesh's bone group), 8 uv0 f16x2.

Usage:
  python tools/fmdl_tool.py info  model.fmdl [--names names.json]
  python tools/fmdl_tool.py render model.fmdl out.png [--names names.json] [--view side|top|front|three]
  python tools/fmdl_tool.py patch model.fmdl out.fmdl edits.json   (see apply_edits for the format)
names.json maps 'hex hash' -> name (make it with tools/fmdl_names.ps1).
"""
from __future__ import annotations

import argparse
import json
import struct

import numpy as np

BONE, MESH, BONEGROUP, MFINFO, MFORMAT, VFORMAT, STRINGS, BUFOFF, NAMES = 0, 3, 5, 9, 10, 11, 12, 14, 22


class Fmdl:
    def __init__(self, path: str):
        self.path = path
        self.d = bytearray(open(path, "rb").read())
        d = self.d
        if d[:4] != b"FMDL":
            raise ValueError("not an FMDL file")
        table, _, _, c0, c1, s0, _, s1, _ = struct.unpack_from("<QQQIIIIII", d, 8)
        self.blk, self.cnt, self.blk1 = {}, {}, {}
        o = table
        for _ in range(c0):
            bid, n, off = struct.unpack_from("<HHI", d, o)
            o += 8
            self.blk[bid], self.cnt[bid] = s0 + off, n
        for _ in range(c1):
            bid, off, ln = struct.unpack_from("<III", d, o)
            o += 12
            self.blk1[bid] = (s1 + off, ln)
        self.version = struct.unpack_from("<f", d, 4)[0]
        self.strings = None  # FMDL 2.03 (GZ): {u16 sec1 block, u16 length, u32 offset} into sec1 block 3
        if NAMES not in self.blk and STRINGS in self.blk:
            base = self.blk1[3][0]
            self.strings = []
            for i in range(self.cnt[STRINGS]):
                _, ln, off = struct.unpack_from("<HHI", d, self.blk[STRINGS] + i * 8)
                self.strings.append(bytes(d[base + off: base + off + ln]).decode("ascii", "replace"))

    # ---- names ---------------------------------------------------------------------------------------------
    def name_hash(self, idx: int) -> int:
        if self.strings is not None:  # 2.03 has no hashes; tools/fmdl_names.ps1 hashes the strings if needed
            return 0
        return struct.unpack_from("<Q", self.d, self.blk[NAMES] + idx * 8)[0]

    def set_name_hash(self, idx: int, h: int) -> None:
        struct.pack_into("<Q", self.d, self.blk[NAMES] + idx * 8, h)

    # ---- bones ---------------------------------------------------------------------------------------------
    def bone_off(self, i: int) -> int:
        return self.blk[BONE] + i * 0x30

    def bones(self) -> list[dict]:
        out = []
        for i in range(self.cnt[BONE]):
            o = self.bone_off(i)
            n, p, bb, fl = struct.unpack_from("<HhhH", self.d, o)
            out.append(dict(i=i, name_idx=n, hash=self.name_hash(n), parent=p, bbox=bb, flags=fl,
                            name=self.strings[n] if self.strings is not None else None,
                            local=struct.unpack_from("<3f", self.d, o + 0x10),
                            world=struct.unpack_from("<3f", self.d, o + 0x20)))
        return out

    def set_bone(self, i: int, world=None, parent=None) -> None:
        o = self.bone_off(i)
        b = self.bones()
        if parent is not None:
            struct.pack_into("<h", self.d, o + 2, parent)
        if world is not None:
            struct.pack_into("<3f", self.d, o + 0x20, *world)
        # keep local = world - parent.world (fmdl bones carry positions only, no rotation)
        p = struct.unpack_from("<h", self.d, o + 2)[0]
        w = struct.unpack_from("<3f", self.d, o + 0x20)
        pw = b[p]["world"] if p >= 0 else (0.0, 0.0, 0.0)
        struct.pack_into("<3f", self.d, o + 0x10, *(w[k] - pw[k] for k in range(3)))

    # ---- meshes --------------------------------------------------------------------------------------------
    def bone_group(self, g: int) -> list[int]:
        o = self.blk[BONEGROUP] + g * 0x44
        n = struct.unpack_from("<H", self.d, o + 2)[0]
        return list(struct.unpack_from(f"<{n}H", self.d, o + 4))

    def meshes(self) -> list[dict]:
        bufbase = self.blk1[2][0]
        bufs = [struct.unpack_from("<4I", self.d, self.blk[BUFOFF] + i * 16) for i in range(self.cnt[BUFOFF])]
        out = []
        for m in range(self.cnt[MESH]):
            o = self.blk[MESH] + m * 0x30
            mat, grp, _, nv = struct.unpack_from("<4H", self.d, o + 4)
            first_idx, n_idx = struct.unpack_from("<II", self.d, o + 16)
            nmf, nvf, _, _, mf0, vf0 = struct.unpack_from("<BBBBHH", self.d, self.blk[MFINFO] + m * 8)
            elems, vf = {}, vf0
            for k in range(nmf):
                bi, cnt, stride, _, off = struct.unpack_from("<BBBBI", self.d, self.blk[MFORMAT] + (mf0 + k) * 8)
                base = bufbase + bufs[bi][2] + off
                for _ in range(cnt):
                    usage, fmt, eoff = struct.unpack_from("<BBH", self.d, self.blk[VFORMAT] + vf * 4)
                    elems[usage] = (base + eoff, stride, fmt)
                    vf += 1
            out.append(dict(i=m, material=mat, group=grp, nverts=nv, first_idx=first_idx, n_idx=n_idx,
                            elems=elems, idx_base=bufbase + bufs[2][2]))
        return out

    def _read(self, m: dict, usage: int, dtype: str, n: int) -> np.ndarray:
        addr, stride, _ = m["elems"][usage]
        size = np.dtype(dtype).itemsize * n
        raw = np.frombuffer(self.d, dtype=np.uint8, count=stride * (m["nverts"] - 1) + size, offset=addr)
        raw = np.lib.stride_tricks.as_strided(raw, shape=(m["nverts"], np.dtype(dtype).itemsize * n),
                                              strides=(stride, 1)).copy()
        return raw.view(dtype).reshape(m["nverts"], n)

    def positions(self, m: dict) -> np.ndarray:
        return self._read(m, 0, "<f4", 3)

    def skin(self, m: dict) -> tuple[np.ndarray, np.ndarray]:
        """(bone indices into the skeleton, weights 0..1), shape (n,4)."""
        grp = self.bone_group(m["group"])
        idx = self._read(m, 7, "u1", 4).astype(int)
        w = self._read(m, 1, "u1", 4).astype(np.float32) / 255.0
        bones = np.vectorize(lambda k: grp[k] if k < len(grp) else -1)(idx)
        return bones, w

    def faces(self, m: dict) -> np.ndarray:
        a = np.frombuffer(self.d, dtype="<u2", count=m["n_idx"], offset=m["idx_base"] + m["first_idx"] * 2)
        return a.reshape(-1, 3).astype(int)

    def set_skin(self, m: dict, bones: np.ndarray, weights: np.ndarray) -> None:
        """bones: skeleton bone ids (n,4); they must already be in the mesh's bone group."""
        grp = self.bone_group(m["group"])
        slot = {b: k for k, b in enumerate(grp)}
        missing = {int(b) for b in np.unique(bones[weights > 0]) if int(b) not in slot}
        if missing:
            raise ValueError(f"mesh {m['i']}: bones {sorted(missing)} not in bone group {m['group']} {grp}")
        idx = np.vectorize(lambda b: slot.get(int(b), 0))(bones).astype(np.uint8)
        w = np.clip(np.round(weights * 255), 0, 255).astype(np.uint8)
        for k in range(len(w)):  # weights must sum to 255
            s = int(w[k].sum())
            if s and s != 255:
                w[k, int(np.argmax(w[k]))] += 255 - s
        for usage, arr in ((7, idx), (1, w)):
            addr, stride, _ = m["elems"][usage]
            for v in range(m["nverts"]):
                self.d[addr + v * stride: addr + v * stride + 4] = arr[v].tobytes()

    def set_group(self, g: int, bones: list[int]) -> None:
        if len(bones) != len(self.bone_group(g)):
            raise ValueError("bone group size must stay the same (in-place edit)")
        struct.pack_into(f"<{len(bones)}H", self.d, self.blk[BONEGROUP] + g * 0x44 + 4, *bones)

    def save(self, path: str) -> None:
        open(path, "wb").write(self.d)


# ---- edits ---------------------------------------------------------------------------------------------------
def apply_edits(f: Fmdl, edits: dict, hash_of) -> None:
    """edits = {
         "bones": {"15": {"name": "SKL_110_WHEELLF", "world": [x,y,z], "parent": 0}, ...},  ("hash": "hex" instead of name)
         "group": {"0": [bone ids, same length]},
         "rebind": {"from": to, ...}    # every vertex weight on bone 'from' moves to bone 'to' (all meshes)
       }"""
    for k, e in edits.get("bones", {}).items():
        i = int(k)
        if "name" in e:
            f.set_name_hash(f.bones()[i]["name_idx"], hash_of(e["name"]))
        elif "hash" in e:  # names we never cracked: copy the raw hash from the donor model
            f.set_name_hash(f.bones()[i]["name_idx"], int(e["hash"], 16))
        f.set_bone(i, world=e.get("world"), parent=e.get("parent"))
    for g, lst in edits.get("group", {}).items():
        f.set_group(int(g), lst)
    remap = {int(a): int(b) for a, b in edits.get("rebind", {}).items()}
    if remap:
        for m in f.meshes():
            bones, w = f.skin(m)
            nb = np.vectorize(lambda b: remap.get(int(b), int(b)))(bones)
            f.set_skin(m, nb, w)


# ---- preview -------------------------------------------------------------------------------------------------
PALETTE = [(0.62, 0.62, 0.62), (0.85, 0.33, 0.31), (0.30, 0.55, 0.85), (0.36, 0.72, 0.42), (0.93, 0.68, 0.25),
           (0.62, 0.42, 0.80), (0.20, 0.75, 0.78), (0.90, 0.45, 0.70), (0.55, 0.45, 0.30), (0.75, 0.80, 0.30)]

VIEWS = {  # yaw, pitch in degrees; model space +Z forward, +X left, +Y up
    "side": (90, 0), "front": (0, 0), "top": (0, 90), "three": (55, 20), "rear3": (215, 20)}


def render(f: Fmdl, out: str, view: str = "three", size: int = 900, names=None, highlight=None, deform=None,
           markers=None, frame=None, title=None, show_bones=True, extra=None):
    """deform(mesh, positions, bones, weights) -> posed positions (tools/bike_sim.py); markers = [(label, xyz, rgb)];
    frame = fixed (lo, hi) of the projected view so several poses line up; extra = [(Fmdl, deform, rgb)] drawn in
    one flat colour (a rider); returns the legend unless out is None, then (PIL image, frame)."""
    from PIL import Image, ImageDraw
    if isinstance(view, tuple):
        yaw, pitch = (np.radians(a) for a in view)
    else:
        yaw, pitch = (np.radians(a) for a in VIEWS[view])
    ry = np.array([[np.cos(yaw), 0, -np.sin(yaw)], [0, 1, 0], [np.sin(yaw), 0, np.cos(yaw)]])
    rx = np.array([[1, 0, 0], [0, np.cos(pitch), -np.sin(pitch)], [0, np.sin(pitch), np.cos(pitch)]])
    rot = rx @ ry
    tris, cols, legend = [], [], {}
    color_of = {}
    for m in f.meshes():
        bones, w = f.skin(m)
        p = f.positions(m)
        if deform is not None:
            p = deform(m, p, bones, w)
        p = p @ rot.T
        dom = bones[np.arange(len(bones)), np.argmax(w, axis=1)]
        for t in f.faces(m):
            b = int(dom[t[0]])
            if b not in color_of:
                color_of[b] = PALETTE[len(color_of) % len(PALETTE)] if highlight is None else (
                    PALETTE[1 + list(highlight).index(b) % 9] if b in highlight else PALETTE[0])
                legend[b] = color_of[b]
            tris.append(p[t])
            cols.append(color_of[b])
    for ef, edef, rgb in (extra or []):
        for m in ef.meshes():
            bones, w = ef.skin(m)
            p = ef.positions(m)
            if edef is not None:
                p = edef(m, p, bones, w)
            p = p @ rot.T
            for t in ef.faces(m):
                tris.append(p[t])
                cols.append(rgb)
    tris = np.array(tris)
    cols = np.array(cols)
    lo, hi = tris.reshape(-1, 3).min(0), tris.reshape(-1, 3).max(0)
    if frame is not None:
        lo, hi = frame
    scale = 0.86 * size / max(hi[0] - lo[0], hi[1] - lo[1])
    cx, cy = (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2
    n = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
    light = np.array([0.35, 0.6, -0.72])
    light /= np.linalg.norm(light)
    shade = 0.35 + 0.65 * np.abs(n @ light)
    order = np.argsort(-tris[:, :, 2].mean(1))  # painter's algorithm, far (+z) first
    img = Image.new("RGB", (size, size), (246, 246, 243))
    dr = ImageDraw.Draw(img)
    for k in order:
        pts = [((x - cx) * scale + size / 2, size / 2 - (y - cy) * scale) for x, y, _ in tris[k]]
        c = tuple(int(255 * min(1, v * shade[k])) for v in cols[k])
        dr.polygon(pts, fill=c)
    # bones: dot + index
    for b in (f.bones() if show_bones else []):
        x, y, _ = np.array(b["world"]) @ rot.T
        px, py = (x - cx) * scale + size / 2, size / 2 - (y - cy) * scale
        dr.ellipse([px - 4, py - 4, px + 4, py + 4], fill=(20, 20, 20))
        dr.text((px + 6, py - 6), str(b["i"]), fill=(20, 20, 20))
    for label, xyz, rgb in (markers or []):
        x, y, _ = np.array(xyz) @ rot.T
        px, py = (x - cx) * scale + size / 2, size / 2 - (y - cy) * scale
        dr.ellipse([px - 7, py - 7, px + 7, py + 7], outline=rgb, width=3)
        dr.text((px + 9, py + 2), label, fill=rgb)
    if title:
        dr.text((size // 2 - 4 * len(title), 8), title, fill=(20, 20, 20))
    if out is None:
        return img, (lo, hi)
    y0 = 10
    for b, c in sorted(legend.items()):
        bb = f.bones()[b] if b >= 0 else {}
        nm = bb.get("name") or (names.get("%x" % bb["hash"], f"bone {b}") if names and b >= 0 else f"bone {b}")
        dr.rectangle([10, y0, 24, y0 + 12], fill=tuple(int(255 * v) for v in c))
        dr.text((30, y0), f"{b}: {nm}", fill=(20, 20, 20))
        y0 += 16
    dr.text((10, size - 20), f"{view} view", fill=(90, 90, 90))
    img.save(out)
    return legend


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["info", "render", "patch"])
    ap.add_argument("model")
    ap.add_argument("rest", nargs="*")
    ap.add_argument("--names")
    ap.add_argument("--view", default="three", choices=list(VIEWS))
    ap.add_argument("--highlight", help="comma-separated bone ids to colour, rest grey")
    a = ap.parse_args()
    names = json.load(open(a.names)) if a.names else {}
    f = Fmdl(a.model)
    if a.cmd == "info":
        for b in f.bones():
            nm = b["name"] or names.get("%x" % b["hash"], "#%x" % b["hash"])
            print("bone %2d %-18s parent=%2d world=(%s)" % (b["i"], nm, b["parent"],
                                                             ", ".join("%.3f" % v for v in b["world"])))
        for m in f.meshes():
            bones, w = f.skin(m)
            used = sorted({int(x) for x in np.unique(bones[w > 0])})
            lo, hi = f.positions(m).min(0), f.positions(m).max(0)
            print("mesh %2d mat=%d group=%d verts=%5d tris=%5d bones=%s box=(%s)..(%s)" % (
                m["i"], m["material"], m["group"], m["nverts"], m["n_idx"] // 3, used,
                ", ".join("%.2f" % v for v in lo), ", ".join("%.2f" % v for v in hi)))
    elif a.cmd == "render":
        hl = [int(x) for x in a.highlight.split(",")] if a.highlight else None
        render(f, a.rest[0], a.view, names=names, highlight=hl)
    elif a.cmd == "patch":
        out, edits = a.rest[0], json.load(open(a.rest[1]))
        inv = {v: int(k, 16) for k, v in names.items()}

        def hash_of(name: str) -> int:
            if name not in inv:
                raise SystemExit(f"no hash for {name}; add it to the names file")
            return inv[name]

        apply_edits(f, edits, hash_of)
        f.save(out)
        print("wrote", out)


if __name__ == "__main__":
    main()
