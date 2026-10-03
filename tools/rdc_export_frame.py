"""Export one field capture to a text file the agent can read.

In RenderDoc (capture already open):
  Window → Python Scripting → Open this file → Run
  Wait until the output panel prints DONE_FRAME_EXPORT (can take a minute).

Writes analysis/frames/rdc_frame_export.txt
Does not dump pixels. No __file__ (RenderDoc UI has none).
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_frame_export.txt")


def log(line, fh):
    fh.write(line + "\n")
    fh.flush()
    print(line)


def flag_names(rd, flags):
    names = []
    for name in (
        "Drawcall",
        "Dispatch",
        "Clear",
        "Copy",
        "Resolve",
        "GenMip",
        "PassBoundary",
        "PushMarker",
        "PopMarker",
        "SetMarker",
        "MultiAction",
    ):
        bit = getattr(rd.ActionFlags, name, None)
        if bit is not None and flags & bit:
            names.append(name)
    return ",".join(names) if names else str(int(flags))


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


def rid_int(rid):
    if rid is None:
        return None
    try:
        if int(rid) == 0:
            return None
    except Exception:
        return None
    return int(rid)


def dump_descriptors(pipe, stage, textures, fh, label):
    try:
        descs = pipe.GetAllUsedDescriptors(True)
    except Exception as exc:
        log("  %s GetAllUsedDescriptors: %s" % (label, exc), fh)
        return
    n = 0
    for d in descs:
        try:
            access = d.access
            if getattr(access, "stage", None) != stage:
                continue
            desc = d.descriptor
            rid = rid_int(getattr(desc, "resource", None))
            name = getattr(access, "name", "")
            cat = getattr(access, "category", "")
            extra = ""
            if rid is not None and rid in textures:
                extra = " " + fmt_tex(textures[rid])
            log("  %s %s %s res=%s%s" % (label, cat, name, rid, extra), fh)
            n += 1
        except Exception:
            continue
    if n == 0:
        log("  %s (no used descriptors)" % label, fh)


def dump_dispatch_detail(controller, a, textures, fh, rd):
    controller.SetFrameEvent(a.eventId, True)
    pipe = controller.GetPipelineState()
    log("  CS=%s" % pipe.GetShader(rd.ShaderStage.Compute), fh)
    dump_descriptors(pipe, rd.ShaderStage.Compute, textures, fh, "CS")
    try:
        d3d = controller.GetD3D11PipelineState()
        log("  D3D11 CS=%s" % d3d.computeShader.resourceId, fh)
    except Exception as exc:
        log("  D3D11 CS error: %s" % exc, fh)


def walk_tree(actions, fh, rd, indent, textures, all_rows):
    for a in actions:
        flags = flag_names(rd, a.flags)
        outs = []
        try:
            for o in a.outputs:
                ri = rid_int(o)
                if ri is not None:
                    extra = fmt_tex(textures[ri]) if ri in textures else ""
                    outs.append("%s %s" % (ri, extra))
        except Exception:
            pass
        depth = ""
        try:
            di = rid_int(getattr(a, "depthOut", None) or getattr(a, "depth", None))
            if di is not None:
                extra = fmt_tex(textures[di]) if di in textures else ""
                depth = " depth=%s %s" % (di, extra)
        except Exception:
            pass
        marker = a.customName.replace("\n", " ") if a.customName else ""
        dim = ""
        if a.flags & rd.ActionFlags.Dispatch:
            dim = " dim=%s" % list(a.dispatchDimension)
        line = "%sEID=%s [%s]%s outs=[%s]%s %s" % (
            indent,
            a.eventId,
            flags,
            dim,
            "; ".join(outs),
            depth,
            marker,
        )
        log(line, fh)
        all_rows.append(a)
        if a.children:
            walk_tree(a.children, fh, rd, indent + "  ", textures, all_rows)


def export_frame(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        log("rdc_frame_export", fh)
        textures = {}
        for t in controller.GetTextures():
            textures[int(t.resourceId)] = t
        log("texture_count=%d" % len(textures), fh)
        log("=== TEXTURES ===", fh)
        for rid in sorted(textures):
            t = textures[rid]
            log("tex %s %s name=%r" % (rid, fmt_tex(t), getattr(t, "name", "")), fh)

        log("", fh)
        log("=== ACTION TREE ===", fh)
        all_rows = []
        walk_tree(controller.GetRootActions(), fh, rd, "", textures, all_rows)

        dispatches = [a for a in all_rows if a.flags & rd.ActionFlags.Dispatch]
        log("", fh)
        log("=== DISPATCH DETAILS (%d) ===" % len(dispatches), fh)
        for a in dispatches:
            log("", fh)
            log("--- EID %s dim=%s ---" % (a.eventId, list(a.dispatchDimension)), fh)
            try:
                dump_dispatch_detail(controller, a, textures, fh, rd)
            except Exception:
                traceback.print_exc(file=fh)

        log("", fh)
        log("DONE_FRAME_EXPORT", fh)


if "pyrenderdoc" in globals():
    pyrenderdoc.Replay().BlockInvoke(export_frame)
else:
    sys.stderr.write("Open this in RenderDoc Python Scripting with the .rdc loaded.\n")
    sys.exit(2)
