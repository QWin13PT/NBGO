"""Ambient-source recon (Phase 5b): who writes Fox's diffuse light buffer, and what do they read?

The deferred combine reads only albedo, `inLightDiffuse`, `inLightSpecular`, AO and fog (FINDINGS, Lighting), and
the sun pass is additive into the diffuse buffer, so Fox's ambient / sky / probe light must reach that buffer
through some earlier draw or dispatch (or a clear colour). This script finds it:

  1. finds the sun draw (PS 94ebfbaef8847e35 or 88bb7688e2536007) and its render target 0 = the diffuse light buffer;
  2. lists every event that touches that texture (clears, draws, dispatches, copies), in order, with VS/PS/CS hash,
     blend state, depth/stencil test, and the SRVs / cbuffers each one reads;
  3. for every distinct pixel shader that writes it: the cbuffer floats (first rows) and the textures it samples.

Usage (headless, close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\phase2a_field_exhigh.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_ambient.py
Writes analysis/frames/rdc_ambient_<capture>.txt and prints DONE_AMBIENT. No shader bytes or pixels are written.
"""

from __future__ import annotations

import os
import struct
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "phase2a_field_exhigh.rdc"))
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_ambient_%s%s.txt" % (
    NAME, ("_res%s" % os.environ["MGSVCS_RES"]) if os.environ.get("MGSVCS_RES") else ""))

SUN_PS = {0x94EBFBAEF8847E35, 0x88BB7688E2536007}
RES_OVERRIDE = int(os.environ.get("MGSVCS_RES", "0") or 0)   # follow this texture instead of the sun's RT0
CB_ROWS = 32   # cPSScene is 30 rows (shadow matrices rows 12..19, row 29 = shadow map resolutions)


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def rid_int(rid):
    try:
        v = int(rid)
    except Exception:
        return None
    return v or None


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
    cube = " cube" if getattr(t, "cubemap", False) else ""
    return "%ux%ux%u a%u m%u %s%s" % (t.width, t.height, getattr(t, "depth", 1), t.arraysize, t.mips, fmt, cube)


def shader_hash(pipe, stage):
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        return None, None
    if refl is None:
        return None, None
    raw = getattr(refl, "rawBytes", None)
    return (fnv1a64(bytes(raw)) if raw else None), refl


def bound_srvs(controller, stage_mask, textures):
    """(logical bind name, resource id, texture) for every bound SRV of the given stage."""
    import renderdoc as rd

    out = []
    d = controller.GetD3D11PipelineState()
    r = rd.DescriptorRange()
    r.offset = 0
    r.count = d.descriptorCount
    r.descriptorSize = d.descriptorByteSize
    locs = controller.GetDescriptorLocations(d.descriptorStore, [r])
    descs = controller.GetDescriptors(d.descriptorStore, [r])
    for lo, de in zip(locs, descs):
        if not (int(lo.stageMask) & int(stage_mask)):
            continue
        if lo.category != rd.DescriptorCategory.ReadOnlyResource:
            continue
        res = rid_int(de.resource)
        if res is None or res not in textures:
            continue
        out.append((lo.logicalBindName, res, textures[res]))
    return out


def bound_cbs(controller, stage_mask):
    import renderdoc as rd

    out = []
    d = controller.GetD3D11PipelineState()
    r = rd.DescriptorRange()
    r.offset = 0
    r.count = d.descriptorCount
    r.descriptorSize = d.descriptorByteSize
    locs = controller.GetDescriptorLocations(d.descriptorStore, [r])
    descs = controller.GetDescriptors(d.descriptorStore, [r])
    for lo, de in zip(locs, descs):
        if not (int(lo.stageMask) & int(stage_mask)):
            continue
        if lo.category != rd.DescriptorCategory.ConstantBlock:
            continue
        if rid_int(de.resource) is None:
            continue
        out.append((lo.logicalBindName, de))
    return out


def scan(c):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")

    def log(line=""):
        fh.write(line + "\n")
        fh.flush()
        print(line)

    log("rdc_find_ambient capture=%s" % RDC)
    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    sf = c.GetStructuredFile()
    names = {a.eventId: a.GetName(sf) for a in acts}
    draw_flag = int(rd.ActionFlags.Drawcall)
    dispatch_flag = int(rd.ActionFlags.Dispatch)
    draws = [a for a in acts if int(a.flags) & (draw_flag | dispatch_flag)]

    # 1) sun draws -> diffuse light buffer
    sun_evts = []
    diffuse = None
    for a in draws:
        if not (int(a.flags) & draw_flag):
            continue
        c.SetFrameEvent(a.eventId, False)
        h, _ = shader_hash(c.GetPipelineState(), rd.ShaderStage.Pixel)
        if h in SUN_PS:
            sun_evts.append((a.eventId, h))
            outs = [rid_int(o) for o in a.outputs if rid_int(o)]
            if outs and diffuse is None:
                diffuse = outs[0]
                specular = outs[1] if len(outs) > 1 else None
    if RES_OVERRIDE:
        diffuse = RES_OVERRIDE
        specular = None
        log("MGSVCS_RES override: following res %d instead of the sun's render target 0" % diffuse)
    if diffuse is None:
        log("NO SUN DRAW FOUND (new permutation?)")
        fh.close()
        return
    log("sun draws: %s" % ", ".join("EID %d %016x" % e for e in sun_evts))
    log("diffuse light buffer = res %d %s" % (diffuse, tex_str(textures[diffuse])))
    log("specular light buffer = res %s %s" % (specular, tex_str(textures[specular]) if specular else ""))

    # 2) everything that touches the diffuse buffer
    usage = sorted(c.GetUsage(textures[diffuse].resourceId), key=lambda u: u.eventId)
    log("")
    log("=== ALL EVENTS TOUCHING THE DIFFUSE LIGHT BUFFER (%d) ===" % len(usage))
    write_like = ("ColorTarget", "Clear", "CS_RWResource", "Copy", "Resolve", "GenMips", "Discard")
    writers = []
    for u in usage:
        us = str(u.usage).replace("ResourceUsage.", "")
        log("EID %6d %-18s %s" % (u.eventId, us, names.get(u.eventId, "")[:90]))
        if any(w in us for w in write_like):
            writers.append((u.eventId, us))

    # 3) detail for each writer
    log("")
    log("=== WRITERS IN ORDER, WITH WHAT THEY READ ===")
    seen_ps = {}
    for eid, us in writers:
        a = next((x for x in acts if x.eventId == eid), None)
        log("")
        log("--- EID %d %s: %s" % (eid, us, names.get(eid, "")[:90]))
        if a is None or not (int(a.flags) & (draw_flag | dispatch_flag)):
            continue
        c.SetFrameEvent(eid, True)
        pipe = c.GetPipelineState()
        if int(a.flags) & dispatch_flag:
            cs_h, _ = shader_hash(pipe, rd.ShaderStage.Compute)
            log("  CS=%s" % ("%016x" % cs_h if cs_h else "-"))
            for name, res, t in bound_srvs(c, rd.ShaderStageMask.Compute, textures):
                log("  CS %s res=%d %s" % (name, res, tex_str(t)))
            continue
        vs_h, _ = shader_hash(pipe, rd.ShaderStage.Vertex)
        ps_h, ps_refl = shader_hash(pipe, rd.ShaderStage.Pixel)
        log("  VS=%s PS=%s numIndices=%d numInstances=%d" % (
            "%016x" % vs_h if vs_h else "-", "%016x" % ps_h if ps_h else "-", a.numIndices, a.numInstances))
        outs = [rid_int(o) for o in a.outputs if rid_int(o)]
        log("  outs=%s" % "; ".join("%d %s" % (o, tex_str(textures[o])) for o in outs if o in textures))
        try:
            d3d = c.GetD3D11PipelineState()
            om = d3d.outputMerger
            bl = om.blendState.blends[0]
            ds = om.depthStencilState
            log("  blend0 en=%s src=%s dst=%s op=%s | depth en=%s wr=%s fn=%s stencil=%s" % (
                bl.enabled, str(bl.colorBlend.source).split(".")[-1], str(bl.colorBlend.destination).split(".")[-1],
                str(bl.colorBlend.operation).split(".")[-1], ds.depthEnable, ds.depthWrites,
                str(ds.depthFunction).split(".")[-1], ds.stencilEnable))
        except Exception as exc:
            log("  d3d state error: %s" % exc)
        for name, res, t in bound_srvs(c, rd.ShaderStageMask.Pixel, textures):
            log("  PS %s res=%d %s" % (name, res, tex_str(t)))
        if ps_h is not None and ps_h not in seen_ps:
            seen_ps[ps_h] = eid
            for name, de in bound_cbs(c, rd.ShaderStageMask.Pixel):
                try:
                    size = getattr(de, "byteSize", 0) or 0
                    size = min(size, CB_ROWS * 16) if size > 0 else CB_ROWS * 16
                    data = bytes(c.GetBufferData(de.resource, de.byteOffset, size))
                except Exception as exc:
                    log("  PS %s read error %s" % (name, exc))
                    continue
                log("  PS %s (first %d rows):" % (name, len(data) // 16))
                for row in range(len(data) // 16):
                    f = struct.unpack_from("<4f", data, row * 16)
                    log("    [%2d] % .5g % .5g % .5g % .5g" % ((row,) + f))
        elif ps_h is not None:
            log("  (same PS as EID %d; cbuffers not repeated)" % seen_ps[ps_h])

    log("")
    log("=== DISTINCT PIXEL SHADERS THAT WRITE THE DIFFUSE LIGHT BUFFER ===")
    for h, eid in sorted(seen_ps.items(), key=lambda kv: kv[1]):
        log("PS %016x first EID %d" % (h, eid))
    log("DONE_AMBIENT")
    fh.close()


def run_headless():
    import renderdoc as rd

    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        sys.exit(1)
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    if result != rd.ResultCode.Succeeded:
        sys.exit(1)
    scan(controller)
    controller.Shutdown()
    cap.Shutdown()
    rd.ShutdownReplay()


def _ui_entry(controller):
    try:
        scan(controller)
    except Exception:
        with open(OUT, "a", encoding="utf-8") as fh:
            traceback.print_exc(file=fh)
        print("FAILED_AMBIENT")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_ui_entry)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
else:
    run_headless()
