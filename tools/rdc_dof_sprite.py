"""Cutscene DOF extras: the bokeh aperture texture and the sprite vertex shader of Fox's DOF_Scatter chain.

Usage (close other qrenderdoc first; one capture at a time), after tools/rdc_find_dof.py:
  set MGSVCS_RDC=captures\\inbox\\dof_cut_frame4014.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dof_sprite.py

At the first DOF_ScatterSprite draw it saves:
  - the PS t0 (inTexture, the aperture shape) as PNG + raw bytes;
  - the VS DXBC blob (run tools/dxbc_source.py on it for Fox's HLSL) and RenderDoc's disassembly;
  - the VS constant buffers (sprite size / aspect live there if anywhere).
Also saves the final composite's input and output (scene before / after DOF) as PNG.
Everything goes to analysis/raw/ (gitignored game data). Log: analysis/frames/rdc_dofsprite_<capture>.txt.
"""

from __future__ import annotations

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_dofsprite_%s.txt" % NAME)
RAW = os.path.join(ROOT, "analysis", "raw")
SRC_DIR = os.path.join(RAW, "dof_src")


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def flatten(actions, out):
    for a in actions:
        out.append(a)
        flatten(a.children, out)


def run():
    import renderdoc as rd

    os.makedirs(SRC_DIR, exist_ok=True)
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    fh = open(OUT, "w", encoding="utf-8")

    def log(s=""):
        fh.write(s + "\n")
        fh.flush()

    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    acts = sorted(acts, key=lambda a: a.eventId)
    draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    log("rdc_dof_sprite capture=%s" % RDC)

    def ps_src(pipe):
        refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is None:
            return ""
        return os.path.basename(refl.debugInfo.files[0].filename) if len(refl.debugInfo.files) else ""

    def save_png(rid, path):
        ts = rd.TextureSave()
        ts.resourceId = textures[rid].resourceId
        ts.destType = rd.FileType.PNG
        ts.mip = 0
        ts.alpha = rd.AlphaMapping.Discard
        c.SaveTexture(ts, path + "_rgb.png")
        ts.channelExtract = 3
        c.SaveTexture(ts, path + "_a.png")

    def dump_cb(pipe, stage, refl):
        for i, cb in enumerate(refl.constantBlocks):
            bind = pipe.GetConstantBlock(stage, i, 0)
            res = bind.descriptor.resource
            if int(res) == 0:
                continue
            data = c.GetBufferData(res, bind.descriptor.byteOffset, min(cb.byteSize, 512))
            rows = len(data) // 16
            log("    cb '%s' size=%d" % (cb.name, cb.byteSize))
            for k in range(rows):
                log("      [%2d] %s" % (k, "  ".join("%.6g" % x for x in struct.unpack_from("<4f", data, k * 16))))

    sprite_done = False
    final_done = False
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        src = ps_src(pipe)
        if not sprite_done and "DOF_ScatterSprite" in src:
            sprite_done = True
            log("EID %d %s" % (a.eventId, src))
            for s in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
                rid = int(s.descriptor.resource)
                slot = getattr(s.access, "index", -1)
                if slot == 0 and rid in textures:
                    path = os.path.join(RAW, "dof_%s_aperture" % NAME)
                    save_png(rid, path)
                    with open(path + ".bin", "wb") as g:
                        g.write(bytes(c.GetTextureData(textures[rid].resourceId, rd.Subresource(0, 0, 0))))
                    t = textures[rid]
                    log("  aperture t0 res=%d %dx%d mips=%d fmt=%s saved %s_{rgb,a}.png"
                        % (rid, t.width, t.height, t.mips, t.format.Name(), os.path.relpath(path, ROOT)))
            vrefl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
            if vrefl is not None:
                blob = bytes(vrefl.rawBytes)
                vname = os.path.basename(vrefl.debugInfo.files[0].filename) if len(vrefl.debugInfo.files) else "vs"
                vpath = os.path.join(SRC_DIR, "%s_%s" % (fnv1a64(blob), os.path.splitext(vname)[0]))
                with open(vpath + ".dxbc", "wb") as g:
                    g.write(blob)
                try:
                    dis = c.DisassembleShader(pipe.GetGraphicsPipelineObject(), vrefl, "")
                    with open(vpath + ".asm.txt", "w", encoding="utf-8") as g:
                        g.write(dis)
                except Exception as e:
                    log("  vs disassembly failed: %s" % e)
                log("  VS %s blob -> %s.dxbc" % (vname, os.path.relpath(vpath, ROOT)))
                dump_cb(pipe, rd.ShaderStage.Vertex, vrefl)
            vp = pipe.GetViewport(0)
            log("  viewport %gx%g, numIndices=%d" % (vp.width, vp.height, a.numIndices))
        if not final_done and "DOF_ScatterCompositeFinal" in src:
            final_done = True
            log("EID %d %s" % (a.eventId, src))
            for s in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
                rid = int(s.descriptor.resource)
                slot = getattr(s.access, "index", -1)
                if rid in textures and textures[rid].width >= 1280:
                    path = os.path.join(RAW, "dof_%s_final_in_t%d" % (NAME, slot))
                    save_png(rid, path)
                    log("  in t%d res=%d saved" % (slot, rid))
            outs = [int(o.resource) for o in pipe.GetOutputTargets() if int(o.resource) != 0]
            if outs:
                # the output is only written once the draw runs: step past it
                c.SetFrameEvent(a.eventId, True)
                save_png(outs[0], os.path.join(RAW, "dof_%s_final_out" % NAME))
                log("  out res=%d saved" % outs[0])
    if not sprite_done:
        log("no DOF_ScatterSprite draw in this capture")
    log("DONE_DOFSPRITE")
    fh.close()
    c.Shutdown()
    cap.Shutdown()
    print("DONE_DOFSPRITE")


try:
    run()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_DOFSPRITE")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
