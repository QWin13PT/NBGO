"""Export what the offline strand lab needs from one capture (tests/hair_strands.py), optionally with shaders replaced.

Writes captures/emu/hair_<capture><tag>/ (gitignored: game data, never commit):
  hair_<eid>_vs.bin + .txt   post-VS vertices of each hair draw (stride and output signature in the .txt), hair_<eid>_ib.bin
  cvsscene.bin               the hair draws' VS cb2 (cVSScene: m_projectionView, m_projection, m_view, ...)
  tex_t0..t3.png             the hair textures (diffuse + alpha, srm, translucency, shift), mip 0, decoded
  combine_t8..t11.bin/.txt   at the lighting combine: albedo, light diffuse, light specular, depth (raw texels, format in .txt)
  ambient_diffuse.bin/.txt   the light diffuse buffer just before the sun pass (ambient + lamps, no sun)
  final.png                  the graded image (before FXAA / HUD)

Replacements as tools/rdc_replace_test.py (MGSVCS_REPLACE / MGSVCS_DEFINES), applied before anything is read.
Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\materials-frame2406.rdc
  set MGSVCS_HAIR_EIDS=1962,1973,1984
  set MGSVCS_SUN_EID=9790
  set MGSVCS_COMBINE_EID=9875
  set MGSVCS_FINAL_EID=11152
  set MGSVCS_TAG=_lab      (output folder suffix)
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_export_hair.py
Prints DONE_EXPORT_HAIR.
"""

from __future__ import annotations

import os
import re
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
TAG = os.environ.get("MGSVCS_TAG", "")
OUT = os.path.join(ROOT, "captures", "emu", "hair_" + NAME + TAG)
HAIR_EIDS = [int(x) for x in os.environ.get("MGSVCS_HAIR_EIDS", "").split(",") if x.strip()]
SUN_EID = int(os.environ.get("MGSVCS_SUN_EID", "0") or 0)
COMBINE_EID = int(os.environ.get("MGSVCS_COMBINE_EID", "0") or 0)
FINAL_EID = int(os.environ.get("MGSVCS_FINAL_EID", "0") or 0)
DEFINES = [d for d in os.environ.get("MGSVCS_DEFINES", "").split(";") if d.strip()]


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def inline_includes(path, seen=None):
    seen = seen or set()
    path = os.path.normpath(path)
    if path in seen:
        return ""
    seen.add(path)
    out = []
    base = os.path.dirname(path)
    for line in open(path, encoding="utf-8").read().splitlines():
        m = re.match(r'\s*#include\s+"([^"]+)"', line)
        if m:
            inc = os.path.join(base, m.group(1))
            if not os.path.isfile(inc):
                inc = os.path.join(ROOT, "src", "shaders", "common", os.path.basename(m.group(1)))
            out.append(inline_includes(inc, seen))
        else:
            out.append(line)
    return "\n".join(out)


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def replace_shaders(c, rd, log):
    reps = []
    for item in os.environ.get("MGSVCS_REPLACE", "").split(";"):
        if ":" in item:
            h, path = item.split(":", 1)
            reps.append((int(h, 16), os.path.join(ROOT, path)))
    if not reps:
        return
    acts = []
    flatten(c.GetRootActions(), acts)
    found = {}
    for a in acts:
        if len(found) == len(reps):
            break
        if not (int(a.flags) & int(rd.ActionFlags.Drawcall)):
            continue
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        for st in (rd.ShaderStage.Pixel, rd.ShaderStage.Vertex):
            refl = pipe.GetShaderReflection(st)
            if refl is None:
                continue
            h = fnv1a64(bytes(refl.rawBytes))
            for rh, path in reps:
                if rh == h and rh not in found:
                    found[rh] = (pipe.GetShader(st), st, path)
    for rh, (orig, st, path) in found.items():
        src = inline_includes(path)
        src = "".join("#define %s %s\n" % tuple((d.split("=", 1) + ["1"])[:2]) for d in DEFINES) + src
        newid, errs = c.BuildTargetShader("main", rd.ShaderEncoding.HLSL, src.encode("utf-8"), rd.ShaderCompileFlags(), st)
        log.write("build %016x -> %s %s\n" % (rh, newid, errs))
        if int(newid) != 0:
            c.ReplaceResource(orig, newid)


def descriptors(c, rd, stage_mask):
    d = c.GetD3D11PipelineState()
    r = rd.DescriptorRange()
    r.offset = 0
    r.count = d.descriptorCount
    r.descriptorSize = d.descriptorByteSize
    locs = c.GetDescriptorLocations(d.descriptorStore, [r])
    descs = c.GetDescriptors(d.descriptorStore, [r])
    return [(lo, de) for lo, de in zip(locs, descs) if int(lo.stageMask) & int(stage_mask)]


def save_raw(c, rd, texs, rid, path, log):
    t = texs.get(int(rid))
    data = bytes(c.GetTextureData(rid, rd.Subresource(0, 0, 0)))
    open(path + ".bin", "wb").write(data)
    desc = "%dx%d %s bytes=%d" % (t.width, t.height, t.format.Name(), len(data)) if t else "? bytes=%d" % len(data)
    open(path + ".txt", "w").write(desc + "\n")
    log.write("raw %s %s\n" % (os.path.basename(path), desc))


def save_png(c, rd, rid, path, log):
    ts = rd.TextureSave()
    ts.resourceId = rid
    ts.destType = rd.FileType.PNG
    ts.alpha = rd.AlphaMapping.Preserve
    ts.mip = 0
    ts.slice.sliceIndex = 0
    log.write("png %s %s\n" % (os.path.basename(path), c.SaveTexture(ts, path)))


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    log = open(os.path.join(OUT, "export.log"), "w", encoding="utf-8")
    try:
        replace_shaders(c, rd, log)
        texs = {int(t.resourceId): t for t in c.GetTextures()}
        for i, eid in enumerate(HAIR_EIDS):
            c.SetFrameEvent(eid, True)
            pipe = c.GetPipelineState()
            refl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
            mf = c.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
            vdata = bytes(c.GetBufferData(mf.vertexResourceId, mf.vertexByteOffset, 0))
            istride = mf.indexByteStride or 4
            idata = bytes(c.GetBufferData(mf.indexResourceId, mf.indexByteOffset, mf.numIndices * istride))
            open(os.path.join(OUT, "hair_%d_vs.bin" % eid), "wb").write(vdata)
            open(os.path.join(OUT, "hair_%d_ib.bin" % eid), "wb").write(idata)
            with open(os.path.join(OUT, "hair_%d_vs.txt" % eid), "w") as f:
                f.write("stride %d indices %d istride %d baseVertex %d\n" % (mf.vertexByteStride, mf.numIndices, istride,
                                                                            getattr(mf, "baseVertex", 0)))
                for s in refl.outputSignature:
                    f.write("out %s%d comps=%d reg=%d\n" % (s.semanticName, s.semanticIndex, s.compCount, s.regIndex))
            if i == 0:
                for lo, de in descriptors(c, rd, rd.ShaderStageMask.Vertex):
                    if lo.category == rd.DescriptorCategory.ConstantBlock and lo.logicalBindName == "b2":
                        open(os.path.join(OUT, "cvsscene.bin"), "wb").write(
                            bytes(c.GetBufferData(de.resource, de.byteOffset, 480)))
                for lo, de in descriptors(c, rd, rd.ShaderStageMask.Pixel):
                    if lo.logicalBindName in ("t0", "t1", "t2", "t3") and int(de.resource) != 0:
                        save_png(c, rd, de.resource, os.path.join(OUT, "tex_%s.png" % lo.logicalBindName), log)
        if SUN_EID:
            c.SetFrameEvent(SUN_EID, True)
            outs = c.GetPipelineState().GetOutputTargets()
            rid = outs[0].resource
            c.SetFrameEvent(SUN_EID - 1, True)
            save_raw(c, rd, texs, rid, os.path.join(OUT, "ambient_diffuse"), log)
        if COMBINE_EID:
            c.SetFrameEvent(COMBINE_EID, True)
            for lo, de in descriptors(c, rd, rd.ShaderStageMask.Pixel):
                if lo.logicalBindName in ("t8", "t9", "t10", "t11") and int(de.resource) != 0:
                    save_raw(c, rd, texs, de.resource, os.path.join(OUT, "combine_%s" % lo.logicalBindName), log)
        if FINAL_EID:
            c.SetFrameEvent(FINAL_EID, True)
            outs = c.GetPipelineState().GetOutputTargets()
            save_png(c, rd, outs[0].resource, os.path.join(OUT, "final.png"), log)
    except Exception:
        traceback.print_exc(file=log)
    log.write("DONE_EXPORT_HAIR\n")
    log.close()
    print("DONE_EXPORT_HAIR")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
