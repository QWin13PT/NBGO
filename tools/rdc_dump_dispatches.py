"""Dump compute Dispatch events from the Phase 2A field capture.

In RenderDoc UI (capture already open):
  Window → Python Scripting → Open this file → Run

Headless (close other qrenderdoc first):
  qrenderdoc.exe --py tools/rdc_dump_dispatches.py

Writes analysis/frames/rdc_dispatches.txt
"""

from __future__ import annotations

import os
import sys
import traceback

def _repo_root() -> str:
    here = globals().get("__file__")
    if here:
        return os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(here)), ".."))
    return r"C:\Users\Miguel\Desktop\MGSV Modding"


ROOT = _repo_root()
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_dispatches.txt")
RDC = os.path.join(ROOT, "captures", "inbox", "phase2a_field_exhigh.rdc")


def log(line: str, fh) -> None:
    fh.write(line + "\n")
    fh.flush()


def walk_actions(actions, out, rd):
    for a in actions:
        if a.flags & rd.ActionFlags.Dispatch:
            out.append(a)
        if a.children:
            walk_actions(a.children, out, rd)


def describe_tex(tex) -> str:
    fmt = getattr(tex, "format", None)
    name = str(fmt)
    try:
        name = fmt.Name()
    except Exception:
        pass
    return f"{tex.width}x{tex.height}x{getattr(tex, 'depth', 1)} mips={getattr(tex, 'mips', '?')} fmt={name}"


def dump_pipe(controller, fh, rd) -> None:
    textures = {int(t.resourceId): t for t in controller.GetTextures()}
    pipe = controller.GetPipelineState()
    cs = pipe.GetShader(rd.ShaderStage.Compute)
    log(f"  CS resourceId={cs}", fh)
    try:
        log(f"  CS entry={pipe.GetShaderEntryPoint(rd.ShaderStage.Compute)}", fh)
    except Exception as exc:
        log(f"  CS entry error: {exc}", fh)

    try:
        rws = pipe.GetReadWriteResources(rd.ShaderStage.Compute)
        log(f"  UAV/RW count={len(rws)}", fh)
        for i, rw in enumerate(rws):
            desc = getattr(rw, "descriptor", rw)
            rid = getattr(desc, "resource", getattr(rw, "resourceId", None))
            log(f"  RW[{i}] resource={rid}", fh)
            if rid is not None and int(rid) in textures:
                log(f"       {describe_tex(textures[int(rid)])}", fh)
    except Exception as exc:
        log(f"  GetReadWriteResources error: {exc}", fh)
        traceback.print_exc(file=fh)

    try:
        d3d = controller.GetD3D11PipelineState()
        log(f"  D3D11 CS resourceId={d3d.computeShader.resourceId}", fh)
    except Exception as exc:
        log(f"  D3D11 CS error: {exc}", fh)


def dump_dispatches(controller) -> None:
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        dispatches = []
        walk_actions(controller.GetRootActions(), dispatches, rd)
        log(f"dispatch_count={len(dispatches)}", fh)
        for n, a in enumerate(dispatches, 1):
            dim = list(a.dispatchDimension)
            log("", fh)
            log(f"=== dispatch {n} EID={a.eventId} dim={dim} name={a.customName!r} ===", fh)
            try:
                controller.SetFrameEvent(a.eventId, True)
                dump_pipe(controller, fh, rd)
            except Exception:
                traceback.print_exc(file=fh)
        log("DONE_DISPATCH_DUMP", fh)


if "pyrenderdoc" in globals():
    pyrenderdoc.Replay().BlockInvoke(dump_dispatches)
else:
    import renderdoc as rd

    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    cap = rd.OpenCaptureFile()
    result = cap.OpenFile(os.path.abspath(RDC), "", None)
    code = getattr(result, "result", result)
    if code != rd.ResultCode.Succeeded:
        os.makedirs(os.path.dirname(OUT), exist_ok=True)
        with open(OUT, "w", encoding="utf-8") as fh:
            log(f"OpenFile failed: {result}", fh)
        sys.exit(1)
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    code = getattr(result, "result", result)
    if code != rd.ResultCode.Succeeded:
        os.makedirs(os.path.dirname(OUT), exist_ok=True)
        with open(OUT, "w", encoding="utf-8") as fh:
            log(f"OpenCapture failed: {result}", fh)
        cap.Shutdown()
        rd.ShutdownReplay()
        sys.exit(1)
    dump_dispatches(controller)
    controller.Shutdown()
    cap.Shutdown()
    rd.ShutdownReplay()
    sys.exit(0)
