"""Hair-type map for Snake's hair texture (strand hair phase 1): which parts of the texture are scalp, beard or sideburn.

Labels only (our own data, not game content): every hair card triangle of capture materials-frame2406 is labelled by
where it sits on Snake's head in that frame (the same pixel regions as tests/hair_groom.py classify_roots: below the eyes
and in front of the ear = beard, the band in front of the ear = sideburn, the rest = scalp), and its UV footprint votes for
that label in a coarse grid over the texture. The plugin's groom bake (mgsvcs_hairgroom_bake.h) reads the grid.

Snake's head comes in more than one hair mesh (same texture, different cards: 585/1605/1248 indices in the materials
captures, 621/1677/2016 in the bike captures of 2026-10-14). Each known mesh gets its own exact per-triangle table: the first
from the frame regions above, the others by transfer - a triangle with the same texture coordinates as one of the first
mesh's keeps that label, the rest take the majority label of their nearest matched triangles on the head (view space of
their own capture). The grid stays as the fallback for a mesh nobody has labelled yet.

Needs the strand lab exports (tools/rdc_export_hair.py, tag _fox) of every capture in MESHES.
Usage: python tools/hair_type_map.py   -> src/plugin/mgsvcs_hairgroom_types.h (+ previews in captures/results/hair_lab/)
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from hair_strands_data import load_cards, to_pixels  # noqa: E402

GW, GH = 64, 128   # grid over the 512 x 1024 texture: 8 x 8 texels per cell
# Snake's known hair meshes: (capture of the strand lab export, its three hair draws' EIDs). The first is labelled from its
# frame (label() below), the others by transfer from the first.
MESHES = [("materials-frame2406", (1962, 1973, 1984)), ("bike_turn", (3042, 3053, 3064))]
NEAREST = 5   # matched neighbours that vote for an unmatched triangle


def label(px, py):
    if py > 250 and px < 1500:
        return 1   # beard / moustache
    if 175 < py <= 250 and 1430 < px < 1500:
        return 2   # sideburn
    return 0       # scalp


def uv_key(uv3):
    """A triangle's texture coordinates, order-free (the same card in two meshes)."""
    q = np.round(np.asarray(uv3) * 4096.0).astype(np.int64)
    return tuple(sorted(tuple(r) for r in q))


def transfer(src, src_lab, dst):
    """Labels for mesh dst from mesh src: same texture coordinates -> same label, else the nearest matched triangles' vote."""
    by_key = {}
    for i, t in enumerate(src["tris"]):
        by_key.setdefault(uv_key(src["uv"][t]), []).append(int(src_lab[i]))
    tris = dst["tris"]
    lab = np.full(len(tris), 255, np.uint8)
    mixed = 0
    for i, t in enumerate(tris):
        votes = by_key.get(uv_key(dst["uv"][t]))
        if votes:
            lab[i] = np.bincount(votes, minlength=3).argmax()
            mixed += len(set(votes)) > 1
    matched = lab != 255
    cent = dst["view"][tris].mean(1)
    mc, ml = cent[matched], lab[matched]
    for i in np.nonzero(~matched)[0]:
        near = np.argsort(np.linalg.norm(mc - cent[i], axis=1))[:NEAREST]
        lab[i] = np.bincount(ml[near], minlength=3).argmax()
    print(f"  {int(matched.sum())} of {len(tris)} triangles matched by texture coordinates ({mixed} with mixed labels), "
          f"{int((~matched).sum())} by their {NEAREST} nearest")
    return lab


def preview(c, lab, path):
    """The mesh's triangles over its own frame, coloured by type (scalp grey, beard orange, sideburn blue)."""
    from PIL import ImageDraw
    px = to_pixels(c["pos"])
    lo, hi = px.min(0) - 20, px.max(0) + 20
    s = 900.0 / max(hi - lo)
    img = Image.new("RGB", (int((hi - lo)[0] * s) + 1, int((hi - lo)[1] * s) + 1), (20, 20, 20))
    d = ImageDraw.Draw(img)
    pal = [(150, 150, 150), (230, 130, 60), (80, 160, 240)]
    order = np.argsort(-c["view"][c["tris"]].mean(1)[:, 2])   # far first
    for i in order:
        p = [tuple(((px[v] - lo) * s).tolist()) for v in c["tris"][i]]
        d.polygon(p, fill=pal[int(lab[i])], outline=(0, 0, 0))
    img.save(path)


def table(name, lab):
    rows = ["    " + ", ".join(str(int(v)) for v in lab[i:i + 32]) + "," for i in range(0, len(lab), 32)]
    return f"static const unsigned char {name}[{len(lab)}] = {{\n" + "\n".join(rows) + "\n};\n"


def main():
    c = load_cards(*MESHES[0])
    tris = c["tris"]
    px = to_pixels(c["pos"])
    votes = np.zeros((GH, GW, 3))
    for t in tris:
        cx, cy = px[t].mean(0)
        lab = label(cx, cy)
        uv = c["uv"][t] * [GW, GH]
        lo, hi = np.floor(uv.min(0)).astype(int), np.ceil(uv.max(0)).astype(int)
        a, b, cc = uv
        for gy in range(max(lo[1], 0), min(hi[1], GH)):
            for gx in range(max(lo[0], 0), min(hi[0], GW)):
                p = np.array([gx + 0.5, gy + 0.5])
                v0, v1, v2 = b - a, cc - a, p - a
                den = v0[0] * v1[1] - v1[0] * v0[1]
                if abs(den) < 1e-12:
                    continue
                w1 = (v2[0] * v1[1] - v1[0] * v2[1]) / den
                w2 = (v0[0] * v2[1] - v2[0] * v0[1]) / den
                if w1 >= -0.05 and w2 >= -0.05 and w1 + w2 <= 1.05:
                    votes[gy, gx, lab] += 1
    grid = np.argmax(votes, -1).astype(np.uint8)
    grid[votes.sum(-1) == 0] = 0
    counts = [int((grid == k).sum()) for k in range(3)]
    mixed = int(((votes > 0).sum(-1) > 1).sum())
    print(f"cells: scalp {counts[0]}, beard {counts[1]}, sideburn {counts[2]}; cells used by more than one type: {mixed}")
    # exact per triangle (the hair mesh's triangles come in the same order every frame: the three hair draws, index order)
    tri_lab = np.array([label(*px[t].mean(0)) for t in tris], np.uint8)
    print(f"triangles: scalp {(tri_lab == 0).sum()}, beard {(tri_lab == 1).sum()}, sideburn {(tri_lab == 2).sum()}")
    lab_dir = ROOT / "captures" / "results" / "hair_lab"
    meshes = [(c, tri_lab)]
    preview(c, tri_lab, lab_dir / f"hair_types_{MESHES[0][0]}.png")
    for cap, eids in MESHES[1:]:
        print(f"mesh {cap}:")
        m = load_cards(cap, eids)
        lab = transfer(c, tri_lab, m)
        print(f"  triangles: scalp {(lab == 0).sum()}, beard {(lab == 1).sum()}, sideburn {(lab == 2).sum()}")
        preview(m, lab, lab_dir / f"hair_types_{cap}.png")
        meshes.append((m, lab))
    rows = []
    for gy in range(GH):
        rows.append("    " + ", ".join(str(int(v)) for v in grid[gy]) + ",")
    tables = "".join(table("kHgTriType" if i == 0 else f"kHgTriType{i}", lab) for i, (_, lab) in enumerate(meshes))
    entries = []
    for i, ((cap, eids), (m, lab)) in enumerate(zip(MESHES, meshes)):
        # the index counts of the three draws (what the plugin recognises the mesh by), from the export's index buffers
        idx = [len(np.frombuffer((ROOT / "captures" / "emu" / f"hair_{cap}_fox" / f"hair_{e}_ib.bin").read_bytes(),
                                 np.uint16)) for e in eids]
        assert sum(idx) == 3 * len(lab), (cap, idx, len(lab))
        entries.append(f"    {{ {{ {idx[0]}, {idx[1]}, {idx[2]} }}, {len(lab)}, "
                       f"{'kHgTriType' if i == 0 else f'kHgTriType{i}'} }},   // {cap}")
    text = (
        "// Generated by tools/hair_type_map.py (labels only, our own data): Snake's hair types, 0 scalp, 1 beard / moustache,\n"
        "// 2 sideburn, from where each hair card triangle sits on his head in capture materials-frame2406 (other meshes by\n"
        "// transfer, see the tool).\n"
        "// kHgTriType*: per hair-card triangle in draw order, one table per known hair mesh (kHgMeshes: the three draws' index\n"
        "// counts, which the plugin recognises the mesh by); kHgTriType / kHgTriCount = the first mesh;\n"
        "// kHgTypeMap: per 8 x 8 texel cell of the 512 x 1024 hair texture (fallback; ~10 % of cells are shared by two types).\n"
        "// Read by mgsvcs_hairgroom_bake.h / mgsvcs_hairgroom.h.\n"
        "#pragma once\n"
        f"static const int kHgTriCount = {len(tri_lab)};\n"
        + tables +
        "struct HgMesh\n{\n    unsigned idx[3];   // index counts of the three hair draws, in draw order\n"
        "    int tris;\n    const unsigned char* type;\n};\n"
        f"static const int kHgMeshCount = {len(meshes)};\n"
        f"static const HgMesh kHgMeshes[{len(meshes)}] = {{\n" + "\n".join(entries) + "\n};\n"
        f"static const int kHgTypeW = {GW}, kHgTypeH = {GH};\n"
        f"static const unsigned char kHgTypeMap[{GW * GH}] = {{\n" + "\n".join(rows) + "\n};\n")
    out = ROOT / "src" / "plugin" / "mgsvcs_hairgroom_types.h"
    out.write_text(text, encoding="utf-8")
    pal = np.array([[90, 90, 90], [220, 120, 60], [80, 160, 230]], np.uint8)
    Image.fromarray(pal[grid]).resize((GW * 4, GH * 4), Image.NEAREST).save(lab_dir / "hair_type_map.png")
    print(out)


if __name__ == "__main__":
    main()
