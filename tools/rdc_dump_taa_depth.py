"""TAA/velocity candidates + reversed-Z depth samples.

In RenderDoc (same .rdc already open):
  Window → Python Scripting → Open this file → Run
  Wait for DONE_TAA_DEPTH.

Writes analysis/frames/rdc_taa_depth.txt
Does not dump shader bytes — hash + a few depth pixels only.
"""

from __future__ import annotations

import os
import sys
import traceback
import struct

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_taa_depth.txt")

# Colour Pass #10 (half-res RGBA16), first Colour Pass #17 draw, empty Copies.
EIDS = (9184, 13719, 13428, 13790, 15554)
DEPTH_EVENT = 13288
DEPTH_RID = 2162
PICKS = ((16, 16), (960, 80), (960, 540), (960, 1000), (1900, 20))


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


def dump_refl(pipe, stage, textures, fh, rd, label):
    try:
        log("  %s shader=%s" % (label, pipe.GetShader(stage)), fh)
        log("  %s entry=%s" % (label, pipe.GetShaderEntryPoint(stage)), fh)
    except Exception as exc:
        log("  %s GetShader: %s" % (label, exc), fh)
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception as exc:
        log("  %s refl error: %s" % (label, exc), fh)
        return
    if refl is None:
        return
    raw = getattr(refl, "rawBytes", None)
    if raw:
        blob = bytes(raw)
        log("  %s bytes=%d fnv1a64=%016x" % (label, len(blob), fnv1a64(blob)), fh)
    for res in getattr(refl, "readOnlyResources", None) or []:
        log("  %s RO name=%s" % (label, getattr(res, "name", "")), fh)
    for cb in getattr(refl, "constantBlocks", None) or []:
        log(
            "  %s CB name=%s size=%s"
            % (label, getattr(cb, "name", ""), getattr(cb, "byteSize", "")),
            fh,
        )
    try:
        descs = pipe.GetAllUsedDescriptors(True)
    except Exception:
        descs = []
    for d in descs:
        try:
            access = d.access
            if getattr(access, "stage", None) != stage:
                continue
            desc = d.descriptor
            r = rid_int(getattr(desc, "resource", None))
            extra = ""
            if r is not None and r in textures:
                extra = " " + fmt_tex(textures[r])
            log(
                "  %s used %s %s res=%s%s"
                % (label, getattr(access, "category", ""), getattr(access, "name", ""), r, extra),
                fh,
            )
        except Exception:
            continue


def pix_str(pv):
    try:
        fv = list(pv.floatValue)
        return "float=%s" % fv[:4]
    except Exception:
        return repr(pv)


def dump_depth(controller, textures, fh, rd):
    log("", fh)
    log("=== DEPTH 2162 at EID %s ===" % DEPTH_EVENT, fh)
    controller.SetFrameEvent(DEPTH_EVENT, True)
    tex = textures.get(DEPTH_RID)
    if tex is None:
        log("  missing tex %s" % DEPTH_RID, fh)
        return
    rid = tex.resourceId
    log("  tex %s rid=%s" % (fmt_tex(tex), rid), fh)
    sub = rd.Subresource()
    try:
        mn, mx = controller.GetMinMax(rid, sub)
        log("  min %s" % pix_str(mn), fh)
        log("  max %s" % pix_str(mx), fh)
    except Exception as exc:
        log("  GetMinMax: %s" % exc, fh)
        traceback.print_exc(file=fh)
    for x, y in PICKS:
        try:
            pv = controller.PickPixel(rid, x, y, sub, rd.CompType.Depth)
            log("  pick(%d,%d) %s" % (x, y, pix_str(pv)), fh)
        except Exception:
            try:
                pv = controller.PickPixel(rid, x, y, sub, rd.CompType.Float)
                log("  pick(%d,%d) %s" % (x, y, pix_str(pv)), fh)
            except Exception as exc:
                log("  pick(%d,%d) error: %s" % (x, y, exc), fh)


def dump_cb_floats(controller, fh, rd):
    log("", fh)
    log("=== PS constant buffers at EID %s ===" % DEPTH_EVENT, fh)
    controller.SetFrameEvent(DEPTH_EVENT, True)
    pipe = controller.GetPipelineState()
    for i in range(8):
        try:
            cbuf = pipe.GetConstantBuffer(rd.ShaderStage.Pixel, i, 0)
        except Exception as exc:
            log("  GetConstantBuffer[%d]: %s" % (i, exc), fh)
            break
        if rid_int(cbuf) is None:
            continue
        try:
            data = controller.GetBufferData(cbuf, 0, 64)
        except Exception as exc:
            log("  CB[%d] GetBufferData: %s" % (i, exc), fh)
            continue
        n = (len(data) // 4) * 4
        if n == 0:
            log("  CB[%d] rid=%s empty" % (i, cbuf), fh)
            continue
        floats = struct.unpack("%df" % (n // 4), data[:n])
        log("  CB[%d] rid=%s f[0:16]=%s" % (i, cbuf, list(floats[:16])), fh)


def dump_one(controller, a, textures, fh, rd):
    log("", fh)
    log("--- EID %s ---" % a.eventId, fh)
    log("  flags=%s name=%r" % (int(a.flags), a.customName or ""), fh)
    for attr in (
        "numIndices",
        "numInstances",
        "copySource",
        "copyDestination",
    ):
        if hasattr(a, attr):
            log("  %s=%s" % (attr, getattr(a, attr)), fh)
    outs = []
    try:
        for o in a.outputs:
            ri = rid_int(o)
            if ri is not None:
                extra = fmt_tex(textures[ri]) if ri in textures else ""
                outs.append("%s %s" % (ri, extra))
    except Exception:
        pass
    log("  outputs=[%s]" % "; ".join(outs), fh)
    controller.SetFrameEvent(a.eventId, True)
    if a.flags & rd.ActionFlags.Copy:
        return
    pipe = controller.GetPipelineState()
    try:
        log("  topology=%s" % pipe.GetPrimitiveTopology(), fh)
    except Exception:
        pass
    dump_refl(pipe, rd.ShaderStage.Pixel, textures, fh, rd, "PS")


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
        log("rdc_taa_depth", fh)
        textures = {int(t.resourceId): t for t in controller.GetTextures()}
        found = {}
        walk(controller.GetRootActions(), set(EIDS), found)
        for eid in EIDS:
            a = found.get(eid)
            if a is None:
                log("MISSING EID %s" % eid, fh)
                continue
            try:
                dump_one(controller, a, textures, fh, rd)
            except Exception:
                traceback.print_exc(file=fh)
        try:
            dump_depth(controller, textures, fh, rd)
        except Exception:
            traceback.print_exc(file=fh)
        try:
            dump_cb_floats(controller, fh, rd)
        except Exception:
            traceback.print_exc(file=fh)
        log("", fh)
        log("DONE_TAA_DEPTH", fh)


if "pyrenderdoc" in globals():
    pyrenderdoc.Replay().BlockInvoke(dump_all)
else:
    sys.stderr.write("Open this in RenderDoc Python Scripting with the .rdc loaded.\n")
    sys.exit(2)
