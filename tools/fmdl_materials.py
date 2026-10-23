"""Materials of Fox FMDL 2.04 models (MGSV TPP), read-only: for every material instance, its shader and technique
name hashes and its textures (parameter name hash -> texture path hash), plus how many triangles use it.

Blocks (section 0; layout as FmdlTool by BobDoleOwndU / Atvaark, checked here by index bounds on every file):
   4 material instances (0x10): u16 name, u16 pad, u16 material, u8 textureCount, u8 parameterCount,
                                u16 firstTexture, u16 firstParameter, u32 pad
   6 textures (4): u16 name, u16 path (index into block 21)
   7 material parameters (4): u16 name, u16 reference (a texture index for the texture entries)
   8 materials (4): u16 name (the shader), u16 type (the technique)
  21 path codes (u64, the texture path hash), 22 names (u64 StrCode: GzsTool HashFileNameLegacy)
  meshes (block 3): u16 material instance at +4 (tools/fmdl_tool.py)
Names and paths are hashes; tools/fmdl_hashes.ps1 resolves them.

Usage: python -I tools/fmdl_materials.py <folder with .fmdl files> <out.json>
"""
from __future__ import annotations

import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmdl_tool import Fmdl  # noqa: E402

MATINST, TEXTURE, MATPARAM, MATERIAL, PATHS, NAMES = 4, 6, 7, 8, 21, 22


def materials(path: str) -> list[dict]:
    f = Fmdl(path)
    d, blk, cnt = f.d, f.blk, f.cnt
    if f.version < 2.035 or any(b not in blk for b in (MATINST, TEXTURE, MATPARAM, MATERIAL, PATHS, NAMES)):
        return []
    q = lambda b, i: struct.unpack_from("<Q", d, blk[b] + i * 8)[0]
    tris = {}
    for m in f.meshes():
        tris[m["material"]] = tris.get(m["material"], 0) + m["n_idx"] // 3
    out = []
    for i in range(cnt[MATINST]):
        name, _, mat, ntex, npar, tex0, par0 = struct.unpack_from("<HHHBBHH", d, blk[MATINST] + i * 0x10)
        if mat >= cnt[MATERIAL] or tex0 + ntex > cnt[MATPARAM]:
            raise ValueError("material instance %d out of range" % i)
        sname, stype = struct.unpack_from("<HH", d, blk[MATERIAL] + mat * 4)
        texs = []
        for k in range(tex0, tex0 + ntex):
            pname, ref = struct.unpack_from("<HH", d, blk[MATPARAM] + k * 4)
            if ref >= cnt[TEXTURE]:
                raise ValueError("texture reference %d out of range" % ref)
            tname, tpath = struct.unpack_from("<HH", d, blk[TEXTURE] + ref * 4)
            texs.append({"param": "%x" % q(NAMES, pname), "texname": "%x" % q(NAMES, tname), "path": "%x" % q(PATHS, tpath)})
        out.append({"name": "%x" % q(NAMES, name), "shader": "%x" % q(NAMES, sname), "type": "%x" % q(NAMES, stype),
                    "textures": texs, "tris": tris.get(i, 0)})
    return out


def main(folder: str, out: str) -> None:
    res, bad = {}, 0
    for root, _, files in os.walk(folder):
        for fn in files:
            if fn.endswith(".fmdl"):
                p = os.path.join(root, fn)
                try:
                    res[os.path.relpath(p, folder).replace("\\", "/")] = materials(p)
                except Exception as e:
                    bad += 1
                    if bad <= 5:
                        print("skip", fn, e)
    json.dump(res, open(out, "w"), indent=0)
    n = sum(len(v) for v in res.values())
    print("%d models, %d material instances, %d unreadable -> %s" % (len(res), n, bad, out))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
