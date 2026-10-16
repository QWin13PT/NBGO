"""Depth-of-field recon: Fox's post chain between the lighting combine and the grade, with DOF candidates in detail.

Usage (close other qrenderdoc first; one capture at a time):
  set MGSVCS_RDC=captures\\inbox\\phase2a_field_exhigh.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_dof.py

What it does:
  1. Lists every draw/dispatch in the frame as runs of the same PS (or CS) with hash, source name,
     first output size/format: the whole pass order, so DOF can be placed relative to transparents,
     SSR, bloom and the LUT grade.
  2. For each run whose shader source name looks like DOF (dof / bokeh / coc / focus / depthoffield),
     dumps inputs, outputs, viewport, blend state and the first cbuffer rows.
  3. Writes those shaders' DXBC blob (Fox ships SDBG debug info with the HLSL text, Shift-JIS comments,
     so RenderDoc's utf-8 source accessor fails) and RenderDoc's disassembly to analysis/raw/dof_src/
     (gitignored: game data, never commit). tools/dxbc_source.py pulls the HLSL out of the blob.

Writes analysis/frames/rdc_dof_<capture>.txt, prints DONE_DOF.
"""

from __future__ import annotations

import os
import re
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_dof_%s.txt" % NAME)
SRC_DIR = os.path.join(ROOT, "analysis", "raw", "dof_src")
RAW = os.path.join(ROOT, "analysis", "raw")
CB_ROWS = 24
DOF_RE = re.compile(r"dof|bokeh|coc|focus|depthoffield", re.I)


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


def tex_str(t):
    try:
        fmt = t.format.Name()
    except Exception:
        fmt = str(t.format)
    return "%ux%ux%u a%u m%u %s" % (t.width, t.height, getattr(t, "depth", 1), t.arraysize, t.mips, fmt)


def progress(msg):
    with open(OUT + ".progress", "a", encoding="utf-8") as f:
        f.write(msg + "\n")


def run():
    import renderdoc as rd

    os.makedirs(SRC_DIR, exist_ok=True)
    progress("start")
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    progress("replay open")
    fh = open(OUT, "w", encoding="utf-8")

    def log(s=""):
        fh.write(s + "\n")
        fh.flush()

    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    sf = c.GetStructuredFile()
    names = {a.eventId: a.GetName(sf) for a in acts}
    acts = sorted(acts, key=lambda a: a.eventId)
    by_eid = {a.eventId: a for a in acts}
    draw_flag = int(rd.ActionFlags.Drawcall) | int(rd.ActionFlags.Dispatch)
    disp_flag = int(rd.ActionFlags.Dispatch)
    draws = [a for a in acts if int(a.flags) & draw_flag]
    log("rdc_find_dof capture=%s" % RDC)
    log("draws+dispatches=%d" % len(draws))

    def stage_of(a):
        return rd.ShaderStage.Compute if int(a.flags) & disp_flag else rd.ShaderStage.Pixel

    cache = {}

    def info_of(pipe, stage):
        key = (int(stage), int(pipe.GetShader(stage)))
        if key in cache:
            return cache[key]
        refl = pipe.GetShaderReflection(stage)
        if refl is None:
            cache[key] = None
            return None
        src = ""
        files = []
        try:
            files = list(refl.debugInfo.files)
            if files:
                src = os.path.basename(files[0].filename)
        except Exception:
            pass
        v = {"hash": fnv1a64(bytes(refl.rawBytes)), "src": src, "refl": refl, "files": files,
             "res": [r.name for r in refl.readOnlyResources]}
        cache[key] = v
        return v

    # Pass 1: every draw, grouped into runs of the same shader.
    rows = []
    for k, a in enumerate(draws):
        if k % 1000 == 0:
            progress("scan %d / %d" % (k, len(draws)))
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        st = stage_of(a)
        rows.append((a.eventId, st, info_of(pipe, st)))

    runs = []
    for eid, st, info in rows:
        h = (int(st), info["hash"] if info else None)
        if runs and runs[-1]["key"] == h:
            runs[-1]["last"] = eid
            runs[-1]["n"] += 1
        else:
            runs.append({"key": h, "start": eid, "last": eid, "n": 1, "info": info, "stage": st})

    grade = None
    for r in runs:
        if r["info"] and "inColorLUT" in r["info"]["res"] and "inBloom" in r["info"]["res"]:
            grade = r["start"]
    log("grade EID=%s" % grade)

    def first_out(eid):
        o = [int(v) for v in by_eid[eid].outputs if int(v)]
        if o and o[0] in textures:
            return "res=%d %s" % (o[0], tex_str(textures[o[0]]))
        d = int(by_eid[eid].depthOut)
        if d and d in textures:
            return "depth res=%d %s" % (d, tex_str(textures[d]))
        return "-"

    log()
    log("=== pass order (runs of the same shader)")
    for r in runs:
        i = r["info"]
        tag = "CS" if r["stage"] == rd.ShaderStage.Compute else "PS"
        log("  EID %d..%d x%d %s %s %-44s out %s" % (
            r["start"], r["last"], r["n"], tag, "%016x" % i["hash"] if i else "-" * 16,
            i["src"] if i else "", first_out(r["start"])))

    # Pass 2: details for DOF-looking runs.
    def srvs(stage_mask):
        d = c.GetD3D11PipelineState()
        rng = rd.DescriptorRange()
        rng.offset = 0
        rng.count = d.descriptorCount
        rng.descriptorSize = d.descriptorByteSize
        out = []
        for lo, de in zip(c.GetDescriptorLocations(d.descriptorStore, [rng]),
                          c.GetDescriptors(d.descriptorStore, [rng])):
            if int(lo.stageMask) & int(stage_mask) and int(de.resource):
                out.append((lo.logicalBindName, int(de.resource)))
        return out

    saved = set()
    log()
    log("=== DOF candidates (source name matches %s)" % DOF_RE.pattern)
    for r in runs:
        i = r["info"]
        if not i or not DOF_RE.search(i["src"] + " " + " ".join(i["res"])):
            continue
        st = r["stage"]
        mask = rd.ShaderStageMask.Compute if st == rd.ShaderStage.Compute else rd.ShaderStageMask.Pixel
        log()
        log("--- EID %d..%d x%d %016x %s  %s" % (r["start"], r["last"], r["n"], i["hash"], i["src"],
                                                names.get(r["start"], "")[:80]))
        c.SetFrameEvent(r["start"], True)
        pipe = c.GetPipelineState()
        nm = {"t%s" % getattr(x, "fixedBindNumber", "?"): x.name for x in i["refl"].readOnlyResources}
        for slot, rid in srvs(mask):
            t = textures.get(rid)
            log("    %-4s %-24s res=%d %s" % (slot, nm.get(slot, ""), rid, tex_str(t) if t else "buf"))
        for x in i["refl"].readWriteResources:
            log("    uav %s" % x.name)
        log("    out: %s" % first_out(r["start"]))
        try:
            vp = pipe.GetViewport(0)
            log("    viewport %.0fx%.0f" % (vp.width, vp.height))
        except Exception:
            pass
        if st != rd.ShaderStage.Compute:
            try:
                bs = c.GetD3D11PipelineState().outputMerger.blendState.blends[0]
                log("    blend en=%s col %s/%s op %s" % (bs.enabled, bs.colorBlend.source,
                                                         bs.colorBlend.destination, bs.colorBlend.operation))
            except Exception:
                pass
        a = by_eid[r["start"]]
        log("    numIndices=%d numInstances=%d dispatch=%s" % (a.numIndices, a.numInstances,
                                                               tuple(a.dispatchDimension)))
        for ci, cb in enumerate(i["refl"].constantBlocks):
            try:
                bind = pipe.GetConstantBlock(st, ci, 0).descriptor
                data = bytes(c.GetBufferData(bind.resource, bind.byteOffset, min(cb.byteSize, CB_ROWS * 16)))
            except Exception as e:
                log("    cb %s: %s" % (cb.name, e))
                continue
            log("    cb%s '%s' size=%d vars=%s" % (getattr(cb, "fixedBindNumber", ci), cb.name, cb.byteSize,
                                                  ",".join("%s@%d" % (v.name, v.byteOffset) for v in cb.variables)))
            for k in range(len(data) // 16):
                v = struct.unpack_from("<4f", data, k * 16)
                log("      [%2d] %s" % (k, "  ".join("%.6g" % x for x in v)))
        if i["hash"] not in saved:
            saved.add(i["hash"])
            base = os.path.join(SRC_DIR, "%016x_%s" % (i["hash"], os.path.splitext(i["src"])[0] or "noname"))
            with open(base + ".dxbc", "wb") as g:
                g.write(bytes(i["refl"].rawBytes))
            try:
                tg = c.GetDisassemblyTargets(True)
                tgt = next((t for t in tg if "DXBC" in t or "asm" in t.lower()), tg[0])
                pso = pipe.GetComputePipelineObject() if st == rd.ShaderStage.Compute else pipe.GetGraphicsPipelineObject()
                with open(base + ".asm.txt", "w", encoding="utf-8", errors="replace") as g:
                    g.write(c.DisassembleShader(pso, i["refl"], tgt))
            except Exception as e:
                log("    disasm failed: %s" % e)
            log("    blob -> %s.dxbc / .asm.txt" % os.path.relpath(base, ROOT))

    # Pass 3: every DOF draw on its own (runs hide the ping-pong), localParam rows, write mask,
    # and PNGs of what each draw wrote (alpha extracted separately: it carries the CoC).
    descs = {int(d.resourceId): d.name for d in c.GetResources()}
    log()
    log("=== DOF draws one by one")
    dof_eids = [eid for eid, st, info in rows if info and DOF_RE.search(info["src"])]
    if dof_eids:
        # Copies / clears between the DOF draws (Fox ping-pongs the scene target with CopyResource).
        for a in acts:
            if dof_eids[0] <= a.eventId <= dof_eids[-1] and not int(a.flags) & draw_flag:
                n = names.get(a.eventId, "")
                if re.search(r"Copy|Clear|Resolve", n):
                    log("  EID %d %s" % (a.eventId, n[:100]))
    for eid in dof_eids:
        c.SetFrameEvent(eid, True)
        pipe = c.GetPipelineState()
        info = info_of(pipe, rd.ShaderStage.Pixel)
        nm = {"t%s" % getattr(x, "fixedBindNumber", "?"): x.name for x in info["refl"].readOnlyResources}
        ins = ["%s=%d(%s)" % (nm[s], rid, descs.get(rid, "")) for s, rid in srvs(rd.ShaderStageMask.Pixel)
               if s in nm]
        outs = [int(v) for v in by_eid[eid].outputs if int(v)]
        try:
            bs = c.GetD3D11PipelineState().outputMerger.blendState.blends[0]
            wm = int(bs.writeMask)
        except Exception:
            wm = -1
        lp = ""
        for ci, cb in enumerate(info["refl"].constantBlocks):
            if cb.name == "cPSObject":
                bind = pipe.GetConstantBlock(rd.ShaderStage.Pixel, ci, 0).descriptor
                data = bytes(c.GetBufferData(bind.resource, bind.byteOffset, 13 * 16))
                lp = " | ".join(" ".join("%.6g" % x for x in struct.unpack_from("<4f", data, k * 16))
                                for k in (9, 10, 11))
        log("  EID %d %s" % (eid, info["src"]))
        log("      in  %s" % ", ".join(ins))
        log("      out %s  writeMask=0x%x" % (", ".join("%d(%s) %s" % (o, descs.get(o, ""), tex_str(textures[o]))
                                                     for o in outs if o in textures), wm))
        log("      localParam[0..2] %s" % lp)
        for o in outs:
            if o not in textures:
                continue
            path = os.path.join(RAW, "dof_%s_eid%d_%s" % (NAME, eid, os.path.splitext(info["src"])[0]))
            try:
                ts = rd.TextureSave()
                ts.resourceId = textures[o].resourceId
                ts.destType = rd.FileType.PNG
                ts.mip = 0
                ts.alpha = rd.AlphaMapping.Discard
                c.SaveTexture(ts, path + "_rgb.png")
                ts.channelExtract = 3
                c.SaveTexture(ts, path + "_a.png")
                with open(path + ".bin", "wb") as g:
                    g.write(bytes(c.GetTextureData(textures[o].resourceId, rd.Subresource(0, 0, 0))))
                log("      saved %s_{rgb,a}.png/.bin" % os.path.relpath(path, ROOT))
            except Exception as e:
                log("      save failed: %s" % e)
    # The sharp input of the blend (alpha = signed CoC), as it stands right before the blend.
    if dof_eids:
        c.SetFrameEvent(dof_eids[-1], False)
        pipe = c.GetPipelineState()
        info = info_of(pipe, rd.ShaderStage.Pixel)
        nm = {"t%s" % getattr(x, "fixedBindNumber", "?"): x.name for x in info["refl"].readOnlyResources}
        for s, rid in srvs(rd.ShaderStageMask.Pixel):
            if nm.get(s) == "inImage" and rid in textures:
                path = os.path.join(RAW, "dof_%s_blend_inImage" % NAME)
                ts = rd.TextureSave()
                ts.resourceId = textures[rid].resourceId
                ts.destType = rd.FileType.PNG
                ts.alpha = rd.AlphaMapping.Discard
                c.SaveTexture(ts, path + "_rgb.png")
                ts.channelExtract = 3
                c.SaveTexture(ts, path + "_a.png")
                log("  blend inImage res=%d saved %s_{rgb,a}.png" % (rid, os.path.relpath(path, ROOT)))
    log()
    log("DONE_DOF")
    fh.close()
    c.Shutdown()
    cap.Shutdown()
    print("DONE_DOF")


try:
    run()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_DOF")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
