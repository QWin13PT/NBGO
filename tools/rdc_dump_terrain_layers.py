"""Terrain layers of one capture (footprint surface types, ADR-0043): which terrain layer maps to which G-buffer
material index, and what each layer looks like.

At the first NewTerrain_PackedMaterial_ps draw (4ee9adc038d68116) the shader reads (disassembly, FINDINGS "Terrain
layers"): t0 albedo atlas (4 x 4 layer tiles), t4 tile map, t6 material weight map, t7 material select map (4 layer
ids per texel), t8 material indices (16 x 1: layer -> G-buffer material index, read as .z of a BGRA view = byte 0).
Writes into MGSVCS_OUT (scratch, never the repo: game textures): atlas_<capture>.png (t0 mip 0), select/weight maps,
and layers_<capture>.txt (texture sizes / formats, the 16-entry layer -> index table, mean colour per atlas tile).

  set MGSVCS_RDC=captures\\inbox\\materials-frame3483.rdc
  set MGSVCS_OUT=<scratch folder>
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dump_terrain_layers.py
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.environ.get("MGSVCS_OUT", "")
TERRAIN_PS = {0x4EE9ADC038D68116, 0xB712A123BDFFFA62}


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
    fh = open(os.path.join(OUT, "layers_%s.txt" % NAME), "w")
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    cache = {}
    target = None
    for a in acts:
        if not (int(a.flags) & int(rd.ActionFlags.Drawcall)):
            continue
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        key = int(pipe.GetShader(rd.ShaderStage.Pixel))
        if key not in cache:
            refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
            raw = bytes(getattr(refl, "rawBytes", b"") or b"") if refl else b""
            cache[key] = fnv1a64(raw) if raw else None
        if cache[key] in TERRAIN_PS:
            target = a
            break
    if target is None:
        fh.write("no terrain draw\n")
        fh.close()
        return
    fh.write("terrain draw EID %d\n" % target.eventId)
    pipe = c.GetPipelineState()
    tex = {int(t.resourceId): t for t in c.GetTextures()}
    slots = {}
    for u in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
        idx = getattr(getattr(u, "access", None), "index", None)
        res = u.descriptor.resource
        if idx is not None and int(res):
            slots[idx] = res
    for i in sorted(slots):
        t = tex.get(int(slots[i]))
        if t is not None:
            fh.write("t%d res %d %dx%d mips %d %s\n" % (i, int(slots[i]), t.width, t.height, t.mips, t.format.Name()))

    def save(rid, name, mip=0):
        s = rd.TextureSave()
        s.resourceId = rid
        s.mip = mip
        s.destType = rd.FileType.PNG
        s.alpha = rd.AlphaMapping.Discard
        c.SaveTexture(s, os.path.join(OUT, name))

    # resource ids differ from bind slots in this API: map by the shader's resource order (t0 t1 t2 t4 t6 t7 t8 t9)
    refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
    names = [r.name for r in refl.readOnlyResources]
    fh.write("shader resources in order: %s\n" % ", ".join(names))
    byname = {}
    for i, n in enumerate(names):
        if i in slots:
            byname[n] = slots[i]
    fh.write("by name: %s\n" % ", ".join("%s=%d" % (n, int(r)) for n, r in byname.items()))
    if "inAlbedoTexture" in byname:
        save(byname["inAlbedoTexture"], "atlas_%s.png" % NAME)
    for n in ("inMaterialSelectMapTexture", "inMaterialWeightMapTexture", "inTileMapTexture"):
        if n in byname:
            save(byname[n], "%s_%s.png" % (n, NAME))
    if "inMaterialIndicesTexture" in byname:
        rid = byname["inMaterialIndicesTexture"]
        t = tex[int(rid)]
        data = bytes(c.GetTextureData(rid, rd.Subresource(0, 0, 0)))
        bpp = max(1, len(data) // max(1, t.width * t.height))
        fh.write("material indices %dx%d %s, %d bytes/texel\n" % (t.width, t.height, t.format.Name(), bpp))
        for x in range(t.width):
            px = data[x * bpp:(x + 1) * bpp]
            fh.write("layer %2d -> bytes %s\n" % (x, " ".join("%3d" % b for b in px)))
    fh.write("DONE\n")
    fh.close()


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)

    def _ui(c):
        try:
            run(c)
        except Exception:
            with open(os.path.join(OUT, "layers_%s.txt" % NAME), "a") as f:
                traceback.print_exc(file=f)
    pyrenderdoc.Replay().BlockInvoke(_ui)
    os._exit(0)
