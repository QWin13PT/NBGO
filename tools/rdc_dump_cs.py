"""Dump FNV hashes for the five compute shaders (no bytecode files).

In RenderDoc (same .rdc already open):
  Window → Python Scripting → Open this file → Run
  Wait for DONE_CS_DUMP.

Writes analysis/frames/rdc_cs_dump.txt
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_cs_dump.txt")
EIDS = (8674, 8679, 8688, 13254, 13261)


def log(line, fh):
    fh.write(line + "\n")
    fh.flush()
    print(line)


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def rid_int(rid):
    if rid is None:
        return None
    try:
        if int(rid) == 0:
            return None
    except Exception:
        return None
    return int(rid)


def fmt_tex(tex):
    fmt = getattr(tex, "format", None)
    name = str(fmt)
    try:
        name = fmt.Name()
    except Exception:
        pass
    return "%ux%ux%u fmt=%s" % (
        tex.width,
        tex.height,
        getattr(tex, "depth", 1),
        name,
    )


def dump_cs(controller, a, textures, fh, rd):
    log("", fh)
    log("--- EID %s dim=%s ---" % (a.eventId, list(a.dispatchDimension)), fh)
    controller.SetFrameEvent(a.eventId, True)
    pipe = controller.GetPipelineState()
    try:
        log("  CS shader=%s" % pipe.GetShader(rd.ShaderStage.Compute), fh)
        log("  CS entry=%s" % pipe.GetShaderEntryPoint(rd.ShaderStage.Compute), fh)
    except Exception as exc:
        log("  CS GetShader: %s" % exc, fh)
    try:
        refl = pipe.GetShaderReflection(rd.ShaderStage.Compute)
    except Exception as exc:
        log("  CS refl error: %s" % exc, fh)
        refl = None
    if refl is not None:
        raw = getattr(refl, "rawBytes", None)
        if raw:
            blob = bytes(raw)
            log("  CS bytes=%d fnv1a64=%016x" % (len(blob), fnv1a64(blob)), fh)
        for res in getattr(refl, "readOnlyResources", None) or []:
            log("  CS RO name=%s" % getattr(res, "name", ""), fh)
        for res in getattr(refl, "readWriteResources", None) or []:
            log("  CS RW name=%s" % getattr(res, "name", ""), fh)
        for cb in getattr(refl, "constantBlocks", None) or []:
            log(
                "  CS CB name=%s size=%s"
                % (getattr(cb, "name", ""), getattr(cb, "byteSize", "")),
                fh,
            )
    try:
        descs = pipe.GetAllUsedDescriptors(True)
    except Exception:
        descs = []
    for d in descs:
        try:
            access = d.access
            if getattr(access, "stage", None) != rd.ShaderStage.Compute:
                continue
            desc = d.descriptor
            r = rid_int(getattr(desc, "resource", None))
            extra = ""
            if r is not None and r in textures:
                extra = " " + fmt_tex(textures[r])
            log(
                "  CS used %s %s res=%s%s"
                % (getattr(access, "category", ""), getattr(access, "name", ""), r, extra),
                fh,
            )
        except Exception:
            continue
    try:
        d3d = controller.GetD3D11PipelineState()
        log("  D3D11 CS=%s" % d3d.computeShader.resourceId, fh)
    except Exception as exc:
        log("  D3D11 CS error: %s" % exc, fh)


def walk(actions, wanted, found):
    for a in actions:
        if a.eventId in wanted:
            found[a.eventId] = a
        if a.children:
            walk(a.children, wanted, found)


def dump_all(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        log("rdc_cs_dump eids=%s" % list(EIDS), fh)
        textures = {int(t.resourceId): t for t in controller.GetTextures()}
        found = {}
        walk(controller.GetRootActions(), set(EIDS), found)
        for eid in EIDS:
            a = found.get(eid)
            if a is None:
                log("MISSING EID %s" % eid, fh)
                continue
            try:
                dump_cs(controller, a, textures, fh, rd)
            except Exception:
                traceback.print_exc(file=fh)
        log("", fh)
        log("DONE_CS_DUMP", fh)


if "pyrenderdoc" in globals():
    pyrenderdoc.Replay().BlockInvoke(dump_all)
else:
    sys.stderr.write("Open this in RenderDoc Python Scripting with the .rdc loaded.\n")
    sys.exit(2)
