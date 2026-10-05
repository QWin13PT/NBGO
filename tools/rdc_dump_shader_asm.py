"""Dump DXBC disassembly + reflection (cbuffer variable names, signatures, IA layout)
for chosen draws, into analysis/raw/ (gitignored — never commit full dumps).

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_EIDS=22939,22534
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dump_shader_asm.py

Writes analysis/raw/asm_<capture>_<eid>.txt per EID. Prints DONE_ASM_DUMP.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
EIDS = [int(x) for x in os.environ.get("MGSVCS_EIDS", "").split(",") if x.strip()]
OUTDIR = os.path.join(ROOT, "analysis", "raw")


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def dump_vars(fh, vars_, indent):
    for v in vars_:
        t = v.type
        fh.write("%s+%d %s %s rows=%d cols=%d elems=%d\n" % (
            indent, v.byteOffset, v.name, getattr(t, "name", ""), t.rows, t.columns, t.elements))
        if t.members:
            dump_vars(fh, t.members, indent + "  ")


def dump_stage(controller, pipe, rd, stage, label, fh):
    refl = pipe.GetShaderReflection(stage)
    if refl is None:
        return
    raw = bytes(refl.rawBytes)
    fh.write("\n######## %s fnv1a64=%016x bytes=%d entry=%s\n" % (
        label, fnv1a64(raw), len(raw), pipe.GetShaderEntryPoint(stage)))
    fh.write("-- input signature\n")
    for s in refl.inputSignature:
        fh.write("  %s%d reg=%d comps=%d sys=%s\n" % (
            s.semanticName, s.semanticIndex, s.regIndex, s.compCount, s.systemValue))
    fh.write("-- output signature\n")
    for s in refl.outputSignature:
        fh.write("  %s%d reg=%d comps=%d sys=%s\n" % (
            s.semanticName, s.semanticIndex, s.regIndex, s.compCount, s.systemValue))
    fh.write("-- constant blocks\n")
    for cb in refl.constantBlocks:
        fh.write("  cb %s bind=%s size=%d\n" % (cb.name, getattr(cb, "fixedBindNumber", "?"), cb.byteSize))
        dump_vars(fh, cb.variables, "    ")
    fh.write("-- read-only resources\n")
    for r in refl.readOnlyResources:
        fh.write("  t%s %s type=%s\n" % (getattr(r, "fixedBindNumber", "?"), r.name, r.textureType))
    fh.write("-- samplers\n")
    for s in refl.samplers:
        fh.write("  s%s %s\n" % (getattr(s, "fixedBindNumber", "?"), s.name))
    targets = controller.GetDisassemblyTargets(True)
    tgt = targets[0]
    for t in targets:
        if "DXBC" in t or "asm" in t.lower():
            tgt = t
            break
    pso = pipe.GetGraphicsPipelineObject()
    fh.write("-- disassembly (%s)\n" % tgt)
    fh.write(controller.DisassembleShader(pso, refl, tgt))
    fh.write("\n")


def run(controller):
    import renderdoc as rd
    os.makedirs(OUTDIR, exist_ok=True)
    for eid in EIDS:
        path = os.path.join(OUTDIR, "asm_%s_%d.txt" % (NAME, eid))
        with open(path, "w", encoding="utf-8") as fh:
            try:
                controller.SetFrameEvent(eid, True)
                pipe = controller.GetPipelineState()
                d3d = controller.GetD3D11PipelineState()
                fh.write("EID %d capture %s\n" % (eid, RDC))
                fh.write("topology=%s\n" % pipe.GetPrimitiveTopology())
                fh.write("-- IA layout\n")
                for l in d3d.inputAssembly.layouts:
                    fh.write("  %s%d fmt=%s slot=%d off=%d\n" % (
                        l.semanticName, l.semanticIndex, l.format.Name(), l.inputSlot, l.byteOffset))
                for vb in d3d.inputAssembly.vertexBuffers:
                    if int(vb.resourceId) != 0:
                        fh.write("  vb %s stride=%d off=%d\n" % (vb.resourceId, vb.byteStride, vb.byteOffset))
                ib = d3d.inputAssembly.indexBuffer
                fh.write("  ib %s stride=%s off=%d\n" % (ib.resourceId, getattr(ib, "byteStride", "?"), ib.byteOffset))
                rs = d3d.rasterizer.state
                fh.write("raster cull=%s fill=%s\n" % (rs.cullMode, rs.fillMode))
                for stage, label in ((rd.ShaderStage.Vertex, "VS"), (rd.ShaderStage.Hull, "HS"),
                                     (rd.ShaderStage.Domain, "DS"), (rd.ShaderStage.Pixel, "PS")):
                    dump_stage(controller, pipe, rd, stage, label, fh)
                for i, smp in enumerate(d3d.pixelShader.samplers):
                    if int(smp.resourceId) != 0:
                        fh.write("PS sampler s%d addr=%s/%s filter=%s\n" % (
                            i, smp.addressU, smp.addressV, smp.filter))
            except Exception:
                traceback.print_exc(file=fh)
        print("wrote", path)
    print("DONE_ASM_DUMP")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
