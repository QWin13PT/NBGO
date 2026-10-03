"""Dump the 480x270 inBloom generate chain (writes 2335/2340/2345).

In RenderDoc (same .rdc already open):
  Window → Python Scripting → Open this file → Run
  Wait for DONE_BLOOM_DUMP.

Headless (close other qrenderdoc first):
  python tools/rdc_dump_bloom.py
  (PYTHONPATH must include the RenderDoc install)

Writes analysis/frames/rdc_dump_bloom.txt
Does not dump shader bytes to disk — only size + FNV-1a 64 hash.
"""

from __future__ import annotations

import os
import sys
import traceback

_RD_PY = r"C:\Program Files\RenderDoc"
if _RD_PY not in sys.path:
    sys.path.insert(0, _RD_PY)

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_dump_bloom.txt")
RDC = os.path.join(ROOT, "captures", "inbox", "phase2a_field_exhigh.rdc")
STAMP = os.path.join(ROOT, "analysis", "frames", "rdc_bloom_py_started.txt")

try:
    os.makedirs(os.path.dirname(STAMP), exist_ok=True)
    with open(STAMP, "w", encoding="utf-8") as _sf:
        _sf.write("started pyrenderdoc=%s\n" % ("pyrenderdoc" in globals()))
except Exception:
    pass

# Bright-pass / blur ping-pong / resolve to inBloom 2345.
EIDS = (14480, 14496, 14512, 14527, 14594, 14611)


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
        rid = pipe.GetShader(stage)
        log("  %s shader=%s" % (label, rid), fh)
    except Exception as exc:
        log("  %s GetShader: %s" % (label, exc), fh)
        rid = None
    try:
        log("  %s entry=%s" % (label, pipe.GetShaderEntryPoint(stage)), fh)
    except Exception:
        pass
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception as exc:
        log("  %s refl error: %s" % (label, exc), fh)
        return
    if refl is None:
        log("  %s refl=None" % label, fh)
        return
    raw = getattr(refl, "rawBytes", None)
    if raw:
        blob = bytes(raw)
        log(
            "  %s bytes=%d fnv1a64=%016x" % (label, len(blob), fnv1a64(blob)),
            fh,
        )
    for res in getattr(refl, "readOnlyResources", None) or []:
        log(
            "  %s RO name=%s bind=%s" % (label, getattr(res, "name", ""), getattr(res, "bindPoint", "")),
            fh,
        )
    for res in getattr(refl, "readWriteResources", None) or []:
        log(
            "  %s RW name=%s bind=%s" % (label, getattr(res, "name", ""), getattr(res, "bindPoint", "")),
            fh,
        )
    for cb in getattr(refl, "constantBlocks", None) or []:
        log(
            "  %s CB name=%s size=%s" % (label, getattr(cb, "name", ""), getattr(cb, "byteSize", "")),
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


def dump_one(controller, a, textures, fh, rd):
    log("", fh)
    log("--- EID %s ---" % a.eventId, fh)
    log("  flags=%s name=%r" % (int(a.flags), a.customName or ""), fh)
    for attr in (
        "numIndices",
        "numInstances",
        "numVertices",
        "baseVertex",
        "vertexOffset",
        "indexOffset",
        "instanceOffset",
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
    try:
        di = rid_int(getattr(a, "depthOut", None) or getattr(a, "depth", None))
        if di is not None:
            extra = fmt_tex(textures[di]) if di in textures else ""
            log("  depth=%s %s" % (di, extra), fh)
    except Exception:
        pass

    controller.SetFrameEvent(a.eventId, True)
    pipe = controller.GetPipelineState()
    try:
        log("  topology=%s" % pipe.GetPrimitiveTopology(), fh)
    except Exception as exc:
        log("  topology error: %s" % exc, fh)
    dump_refl(pipe, rd.ShaderStage.Vertex, textures, fh, rd, "VS")
    dump_refl(pipe, rd.ShaderStage.Pixel, textures, fh, rd, "PS")
    try:
        d3d = controller.GetD3D11PipelineState()
        log("  D3D11 VS=%s" % d3d.vertexShader.resourceId, fh)
        log("  D3D11 PS=%s" % d3d.pixelShader.resourceId, fh)
    except Exception as exc:
        log("  D3D11 error: %s" % exc, fh)


def walk(actions, wanted, found):
    for a in actions:
        if a.eventId in wanted:
            found[a.eventId] = a
        if a.children:
            walk(a.children, wanted, found)


def dump_draws(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        log("rdc_bloom_dump eids=%s" % list(EIDS), fh)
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
        log("", fh)
        log("DONE_BLOOM_DUMP", fh)


def run_headless():
    try:
        import renderdoc as rd
    except Exception as exc:
        os.makedirs(os.path.dirname(OUT), exist_ok=True)
        with open(OUT, "w", encoding="utf-8") as fh:
            log("import renderdoc failed: %s" % exc, fh)
            traceback.print_exc(file=fh)
        sys.exit(1)

    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    cap = rd.OpenCaptureFile()
    result = cap.OpenFile(os.path.abspath(RDC), "", None)
    code = getattr(result, "result", result)
    if code != rd.ResultCode.Succeeded:
        os.makedirs(os.path.dirname(OUT), exist_ok=True)
        with open(OUT, "w", encoding="utf-8") as fh:
            log("OpenFile failed: %s" % result, fh)
        sys.exit(1)
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    code = getattr(result, "result", result)
    if code != rd.ResultCode.Succeeded:
        os.makedirs(os.path.dirname(OUT), exist_ok=True)
        with open(OUT, "w", encoding="utf-8") as fh:
            log("OpenCapture failed: %s" % result, fh)
        cap.Shutdown()
        rd.ShutdownReplay()
        sys.exit(1)
    dump_draws(controller)
    controller.Shutdown()
    cap.Shutdown()
    rd.ShutdownReplay()
    sys.exit(0)


if "pyrenderdoc" in globals():
    try:
        loaded = pyrenderdoc.IsCaptureLoaded()
    except Exception:
        loaded = False
    if not loaded:
        import renderdoc as rd

        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(dump_draws)
else:
    run_headless()
