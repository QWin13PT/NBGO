"""Export one capture's scene for the offline reference renderer (ADR-0040 R1).

What it writes (captures/emu/ref_<capture>/, gitignored: game data, never commit):
  scene.txt   line-based index of everything below
  geom.bin    raw post-vertex-shader vertex + index data of every depth-writing geometry draw before the
              lighting combine (G-buffer, sun shadow cascades, lamp shadow maps), appended back to back
  cb_*.bin    constant buffers (each geometry draw's VS b2 = cVSScene; the lighting events' PS buffers)
  tex_*.bin   mip 0 / slice 0 of the textures read by the lighting events (G-buffer, sky maps, light buffers)
  rt_*.bin    a lighting event's colour target 0 right after that event (Fox's light buffer per stage)

tools/ref_scene_build.py turns geom.bin into world-space triangles (numpy, outside RenderDoc).

Headless (close other qrenderdoc first; ~5-10 min per capture):
  set MGSVCS_RDC=captures\\inbox\\sky_sun_clear_day.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_export_scene.py
Optional: MGSVCS_MAX_INST (instances read per instanced draw, default 512).
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "captures", "emu", "ref_" + NAME)
MAX_INST = int(os.environ.get("MGSVCS_MAX_INST", "512"))
MAX_TEX_BYTES = 96 * 1024 * 1024  # the 8192^2 shadow atlas is skipped: its casters are exported as triangles

# Pixel shaders of the lighting stages (FINDINGS "Ambient source + sun shadow system", plugin hashes)
SUN_PS = {0x94EBFBAEF8847E35, 0x88BB7688E2536007}
SKY_ENCODE_PS = {0x0E9EE951836C5A19}
MULTIBLEND_PS = {0xFAE7DF54884B6754}
UPSAMPLE_PS = {0x21753BA508632260}
COMBINE_PS = {0xB94D5406D4AFC98B, 0xD7138B85DE8A18B7, 0xECC2ED5838132F1A}


def fnv(b):
    h = 14695981039346656037
    for x in b:
        h ^= x
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def flat(a, o):
    for x in a:
        o.append(x)
        flat(x.children, o)


def enum_name(v):
    return str(v).split(".")[-1]


def run(c):
    import renderdoc as rd

    os.makedirs(OUT, exist_ok=True)
    log = open(os.path.join(OUT, "export.log"), "w")
    sc = open(os.path.join(OUT, "scene.txt"), "w")
    geom = open(os.path.join(OUT, "geom.bin"), "wb")
    try:
        acts = []
        flat(c.GetRootActions(), acts)
        acts.sort(key=lambda a: a.eventId)
        draw_flag = int(rd.ActionFlags.Drawcall)
        draws = [a for a in acts if int(a.flags) & draw_flag]
        texs = {int(t.resourceId): t for t in c.GetTextures()}
        sc.write("CAPTURE %s\n" % RDC)
        log.write("draws %d\n" % len(draws))

        sh_cache = {}
        cb_cache = {}

        def ps_cbs(p):
            try:
                key = int(p.GetShader(rd.ShaderStage.Pixel))
            except Exception:
                return ()
            if key not in cb_cache:
                names = ()
                try:
                    refl = p.GetShaderReflection(rd.ShaderStage.Pixel)
                    if refl is not None:
                        names = tuple((cb.name, cb.byteSize) for cb in refl.constantBlocks)
                except Exception:
                    pass
                cb_cache[key] = names
            return cb_cache[key]

        def ps_hash(p, stage):
            try:
                key = (int(stage), int(p.GetShader(stage)))
            except Exception:
                key = None
            if key in sh_cache:
                return sh_cache[key]
            h = 0
            try:
                refl = p.GetShaderReflection(stage)
                if refl is not None:
                    h = fnv(bytes(refl.rawBytes))
            except Exception:
                h = 0
            sh_cache[key] = h
            return h

        # ---- pass 1: classify every draw (one SetFrameEvent each) ----
        info = []
        for a in draws:
            c.SetFrameEvent(a.eventId, False)
            p = c.GetPipelineState()
            d = c.GetD3D11PipelineState()
            om = d.outputMerger
            ds = om.depthStencilState
            vbs = [vb for vb in d.inputAssembly.vertexBuffers if int(vb.resourceId) != 0]
            vs_cb2 = 0
            try:
                refl = p.GetShaderReflection(rd.ShaderStage.Vertex)
                for cb in refl.constantBlocks:
                    if cb.fixedBindNumber == 2:
                        vs_cb2 = cb.byteSize
            except Exception:
                pass
            info.append({
                "a": a, "eid": a.eventId,
                "ps": ps_hash(p, rd.ShaderStage.Pixel), "vs": ps_hash(p, rd.ShaderStage.Vertex),
                "dsv": int(om.depthTarget.resource), "dwrite": bool(ds.depthWrites) and bool(ds.depthEnable),
                "rt0": int(om.renderTargets[0].resource) if len(om.renderTargets) else 0,
                "cbs": ps_cbs(p),
                "nvb": len(vbs), "vs_cb2": vs_cb2,
                "topo": enum_name(p.GetPrimitiveTopology()),
            })
        by_ps = lambda hs: [x for x in info if x["ps"] in hs]
        has_cb = lambda x, name: any(n == name for n, _ in x["cbs"])
        combine = [x for x in info if x["ps"] in COMBINE_PS or has_cb(x, "cMgsvcsParams")]
        sun = [x for x in info if x["ps"] in SUN_PS or has_cb(x, "cMgsvcsSun")]
        sky = [x for x in info if x["ps"] in SKY_ENCODE_PS or has_cb(x, "cMgsvcsSky")]
        ours = any(any(n.startswith("cMgsvcs") for n, _ in x["cbs"]) for x in info)
        sc.write("MOD_ACTIVE %d\n" % (1 if ours else 0))
        # our markers (mgsvcs_lightmodel.h lm_marker): the draw right before "mgsvcs:ambient" ends our ambient passes
        marker_flag = int(getattr(rd.ActionFlags, "SetMarker", 0))
        sfile = c.GetStructuredFile()
        act_name = lambda a: a.GetName(sfile) if hasattr(a, "GetName") else getattr(a, "customName", "")
        amb_marks = [a.eventId for a in acts if (int(a.flags) & marker_flag) and "mgsvcs:ambient" in act_name(a)]
        modes = [act_name(a).split("=", 1)[1] for a in acts if (int(a.flags) & marker_flag) and "mgsvcs:mode=" in act_name(a)]
        sc.write("MODE %s\n" % (modes[0] if modes else ("fox" if not ours else "unknown")))
        ups = by_ps(UPSAMPLE_PS)
        mb = by_ps(MULTIBLEND_PS)
        log.write("combine %s sun %s sky %s upsample %s multiblend %d\n" % (
            [x["eid"] for x in combine], [x["eid"] for x in sun], [x["eid"] for x in sky], [x["eid"] for x in ups], len(mb)))
        if not combine:
            raise RuntimeError("no lighting combine found (not a free-roam frame?)")
        combine_eid = combine[0]["eid"]
        upsample_eid = ups[0]["eid"] if ups else 0

        # ---- lighting events: every PS constant buffer + SRV, and RT0 after the event ----
        done_tex = set()

        def dump_tex(rid, tag):
            if rid in done_tex or rid not in texs:
                return rid in done_tex
            t = texs[rid]
            data = c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
            if len(data) > MAX_TEX_BYTES:
                log.write("skip texture %d (%s, %d bytes)\n" % (rid, tag, len(data)))
                return False
            done_tex.add(rid)
            open(os.path.join(OUT, "tex_%d.bin" % rid), "wb").write(bytes(data))
            sc.write("TEX %d %s %d %d %d %d %d\n" % (rid, t.format.Name(), t.width, t.height, t.depth, t.arraysize,
                                                      1 if getattr(t, "cubemap", False) else 0))
            return True

        def dump_event(x, tag):
            eid = x["eid"]
            c.SetFrameEvent(eid, True)
            p = c.GetPipelineState()
            refl = p.GetShaderReflection(rd.ShaderStage.Pixel)
            src = ""
            try:
                files = refl.debugInfo.files
                if len(files):
                    src = os.path.basename(files[0].filename).replace(" ", "_")
            except Exception:
                pass
            sc.write("EVENT %s %d %016x %s\n" % (tag, eid, x["ps"], src or "-"))
            for i, cb in enumerate(refl.constantBlocks):
                b = p.GetConstantBlock(rd.ShaderStage.Pixel, i, 0)
                data = c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, cb.byteSize)
                fn = "cb_%d_PS_%d.bin" % (eid, cb.fixedBindNumber)
                open(os.path.join(OUT, fn), "wb").write(bytes(data))
                sc.write("CB %d %s %d %d %s\n" % (eid, cb.name.replace(" ", "_"), cb.fixedBindNumber, cb.byteSize, fn))
            names = {}
            for r in refl.readOnlyResources:
                names[r.fixedBindNumber] = r.name
            for desc in p.GetAllUsedDescriptors(True):
                acc = desc.access
                if acc.stage != rd.ShaderStage.Pixel:
                    continue
                if enum_name(getattr(acc, "type", getattr(acc, "category", ""))) in (
                        "Sampler", "ConstantBuffer", "ImageSampler", "ReadWriteResource", "ReadWriteImage"):
                    continue
                slot = acc.index
                try:
                    slot = refl.readOnlyResources[acc.index].fixedBindNumber
                except Exception:
                    pass
                rid = int(desc.descriptor.resource)
                if rid == 0:
                    continue
                ok = dump_tex(rid, tag)
                sc.write("SRV %d %d %s %d %s %d\n" % (eid, slot, names.get(slot, "?").replace(" ", "_"), rid,
                                                     desc.descriptor.format.Name(), 1 if ok else 0))
            rt = x["rt0"]
            if rt and rt in texs:
                t = texs[rt]
                data = c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
                fn = "rt_%d.bin" % eid
                open(os.path.join(OUT, fn), "wb").write(bytes(data))
                sc.write("RT %d %d %s %d %d %s\n" % (eid, rt, t.format.Name(), t.width, t.height, fn))

        for x in sky:
            dump_event(x, "SKY_ENCODE")
        for x in ups[:1]:
            dump_event(x, "UPSAMPLE")
        if amb_marks and ups:
            before = [x for x in info if ups[0]["eid"] <= x["eid"] < amb_marks[0]]
            if before and before[-1]["eid"] != ups[0]["eid"]:
                dump_event(before[-1], "AMB_OURS")   # light buffer after our ambient passes (voxel band, takeover...)
        log.write("markers mgsvcs:ambient %s, mod active %d\n" % (amb_marks[:2], 1 if ours else 0))
        for x in sun:
            dump_event(x, "SUN")
        # lamps: draws after the ambient upsample and before the combine whose PS has a 176-byte cPSLight
        nl = 0
        for x in info:
            if not (upsample_eid < x["eid"] < combine_eid) or x["ps"] in SUN_PS:
                continue
            c.SetFrameEvent(x["eid"], False)
            p = c.GetPipelineState()
            try:
                refl = p.GetShaderReflection(rd.ShaderStage.Pixel)
                is_lamp = any(cb.name == "cPSLight" and cb.byteSize == 176 for cb in refl.constantBlocks) or (
                    has_cb(x, "cPSLight") and has_cb(x, "cMgsvcsLocalLight"))
            except Exception:
                is_lamp = False
            if is_lamp:
                src = ""
                try:
                    files = refl.debugInfo.files
                    src = os.path.basename(files[0].filename) if len(files) else ""
                except Exception:
                    pass
                # Fox draws extra sun passes for other stencil groups (e.g. SunLight_DL_ES_ps): not a lamp
                if has_cb(x, "cMgsvcsSun"):
                    continue   # our sun copy (already exported as SUN)
                dump_event(x, "SUN_EXTRA" if "SunLight" in src else ("LAMP_OURS" if has_cb(x, "cMgsvcsLocalLight") else "LAMP"))
                nl += 1
        log.write("lamps %d\n" % nl)
        dump_event(combine[0], "COMBINE")

        # ---- geometry: post-VS positions of every depth-writing mesh draw before the combine ----
        sc.flush()
        main_depth = 0
        for line in open(os.path.join(OUT, "scene.txt")):
            f = line.split()
            if f[0] == "SRV" and int(f[1]) == combine_eid and int(f[2]) == 11:
                main_depth = int(f[4])
        sun_atlas = 0
        if sun:
            for line in open(os.path.join(OUT, "scene.txt")):
                f = line.split()
                if f[0] == "SRV" and int(f[1]) == sun[0]["eid"] and int(f[2]) == 3:
                    sun_atlas = int(f[4])
        sc.write("MAIN_DEPTH %d\nSUN_ATLAS %d\n" % (main_depth, sun_atlas))
        ng = ntri = 0
        for x in info:
            a = x["a"]
            if x["eid"] >= combine_eid or not x["dwrite"] or not x["dsv"] or x["nvb"] == 0 or x["vs_cb2"] < 64:
                continue
            if not x["topo"].startswith("Triangle"):
                continue
            cat = "G" if x["dsv"] == main_depth else ("S" if x["dsv"] == sun_atlas else "O")
            c.SetFrameEvent(x["eid"], True)
            p = c.GetPipelineState()
            b = None
            refl = p.GetShaderReflection(rd.ShaderStage.Vertex)
            for i, cb in enumerate(refl.constantBlocks):
                if cb.fixedBindNumber == 2:
                    b = (p.GetConstantBlock(rd.ShaderStage.Vertex, i, 0), cb.byteSize)
            if b is None:
                continue
            cbdata = bytes(c.GetBufferData(b[0].descriptor.resource, b[0].descriptor.byteOffset, b[1]))
            fn = "cb_%d_VS_2.bin" % x["eid"]
            open(os.path.join(OUT, fn), "wb").write(cbdata)
            ninst = max(a.numInstances, 1)
            for inst in range(min(ninst, MAX_INST)):
                try:
                    mf = c.GetPostVSData(inst, 0, rd.MeshDataStage.VSOut)
                except Exception as e:
                    log.write("postvs fail eid %d: %s\n" % (x["eid"], e))
                    break
                if int(mf.vertexResourceId) == 0 or mf.numIndices == 0:
                    continue
                vdata = bytes(c.GetBufferData(mf.vertexResourceId, mf.vertexByteOffset, 0))
                voff = geom.tell()
                geom.write(vdata)
                ioff, istride = -1, 0
                if int(mf.indexResourceId) != 0:
                    istride = mf.indexByteStride
                    idata = bytes(c.GetBufferData(mf.indexResourceId, mf.indexByteOffset, mf.numIndices * istride))
                    ioff = geom.tell()
                    geom.write(idata)
                sc.write("GEOM %d %s %d %d %d %d %d %d %d %d %d %s %s %016x %016x\n" % (
                    x["eid"], cat, inst, voff, len(vdata), mf.vertexByteStride, ioff, mf.numIndices, istride,
                    mf.baseVertex, x["dsv"], x["topo"], fn, x["vs"], x["ps"]))
                ntri += mf.numIndices // 3
            ng += 1
        sc.write("END\n")
        log.write("geometry draws %d, ~triangles %d, textures %d\n" % (ng, ntri, len(done_tex)))
    except Exception:
        traceback.print_exc(file=log)
    geom.close()
    sc.close()
    log.write("DONE_SCENE_EXPORT\n")
    log.close()
    print("DONE_SCENE_EXPORT")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
