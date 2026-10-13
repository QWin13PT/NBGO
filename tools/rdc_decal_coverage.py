"""Which pixels each Fox decal family paints (footprints on roads, ADR-0043 amendment 2).

Dumps G-buffer RT0 (albedo) and RT2 (roughness, spec, material index) just before the first decal draw and after
the last draw of each decal family, into MGSVCS_OUT (scratch, never the repo). tests/ground_decals.py diffs them.
Families (FINDINGS "Ground recon"): fox3ddf_blin_decal f35dbee02ba20683, NewTerrain_Decal c0083949156c6f00,
NewTerrain_DecalOrthogonal 375663097f33f17b, DecalOnModel b604358c817c57bd.

  set MGSVCS_RDC=captures\\inbox\\materials-frame3483.rdc
  set MGSVCS_OUT=<scratch folder>
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_decal_coverage.py
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.environ.get("MGSVCS_OUT", "")
FAMILIES = {0xF35DBEE02BA20683: "blin_decal", 0xC0083949156C6F00: "terrain_decal",
            0x375663097F33F17B: "terrain_decal_ortho", 0xB604358C817C57BD: "decal_on_model"}


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    fh = open(os.path.join(OUT, "decals_%s.txt" % NAME), "w")
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    cache = {}
    seq = []          # (eid, family or None, outputs)
    prev = None
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        key = int(pipe.GetShader(rd.ShaderStage.Pixel))
        if key not in cache:
            refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
            raw = bytes(getattr(refl, "rawBytes", b"") or b"") if refl else b""
            cache[key] = fnv1a64(raw) if raw else None
        seq.append((a.eventId, FAMILIES.get(cache[key]), [o for o in a.outputs if int(o)]))
    fam_idx = [i for i, s in enumerate(seq) if s[1]]
    if not fam_idx:
        fh.write("no decal draws\n")
        fh.close()
        return
    first = fam_idx[0]
    gb = seq[first][2]
    fh.write("G-buffer %s\n" % [int(x) for x in gb])
    # family runs in draw order
    runs = []
    for i in fam_idx:
        if runs and runs[-1][0] == seq[i][1] and runs[-1][2] == i - 1:
            runs[-1][2] = i
        else:
            runs.append([seq[i][1], i, i])
    for r in runs:
        fh.write("run %s draws %d EID %d-%d\n" % (r[0], r[2] - r[1] + 1, seq[r[1]][0], seq[r[2]][0]))
    sub = rd.Subresource(0, 0, 0)

    def dump(eid, tag):
        c.SetFrameEvent(eid, True)
        for k, rid in ((0, gb[0]), (2, gb[2])):
            open(os.path.join(OUT, "rt%d_%s.u8" % (k, tag)), "wb").write(bytes(c.GetTextureData(rid, sub)))

    dump(seq[first - 1][0], "before")
    for n, r in enumerate(runs):
        dump(seq[r[2]][0], "after%02d_%s" % (n, r[0]))
    tex = {int(t.resourceId): t for t in c.GetTextures()}
    fh.write("size %dx%d\nDONE\n" % (tex[int(gb[0])].width, tex[int(gb[0])].height))
    fh.close()


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)

    def _ui(c):
        try:
            run(c)
        except Exception:
            with open(os.path.join(OUT, "decals_%s.txt" % NAME), "a") as f:
                traceback.print_exc(file=f)
    pyrenderdoc.Replay().BlockInvoke(_ui)
    os._exit(0)
