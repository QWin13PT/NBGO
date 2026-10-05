"""Which draws wrote a given pixel? (pixel history, for recon: "what draws the waterfall / wet ground").

Usage (another qrenderdoc may stay open):
  set MGSVCS_RDC=captures\\inbox\\water_waterfall_africa.rdc
  set MGSVCS_PX=1200,400;1300,600        (full-resolution pixel coordinates, ';' separated)
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_pixel_history.py

Target: every full-resolution colour target that any draw wrote (LDR scene target, HDR lighting targets,
G-buffer), so a pixel's whole life is listed. For each modification: EID, VS/PS hash (FNV-1a 64 of the
bytecode, same as mgsvcs_core.asi), target id/format, depth test result, colour after the draw.
Writes analysis/frames/rdc_pixels_<capture>.txt and prints DONE_PIXEL_HISTORY.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_pixels_%s.txt" % NAME)
PIXELS = [tuple(int(v) for v in p.split(",")) for p in os.environ.get("MGSVCS_PX", "").split(";") if p.strip()]


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def main():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    fh = open(OUT, "w", encoding="utf-8")

    def log(s):
        fh.write(s + "\n")
        print(s)

    log("rdc_pixel_history capture=%s pixels=%s" % (RDC, PIXELS))
    textures = {t.resourceId: t for t in controller.GetTextures()}
    # full-res colour targets written by any draw
    draws = []

    def walk(actions):
        for a in actions:
            if a.flags & rd.ActionFlags.Drawcall:
                draws.append(a)
            walk(a.children)

    walk(controller.GetRootActions())
    targets = {}
    # screen width = the most common colour-target width (the widest texture is the 8192 shadow map)
    widths = {}
    for a in draws:
        for o in a.outputs:
            if o != rd.ResourceId.Null() and o in textures:
                widths[textures[o].width] = widths.get(textures[o].width, 0) + 1
    full_w = max(widths, key=widths.get) if widths else 0
    for a in draws:
        for o in a.outputs:
            if o != rd.ResourceId.Null() and o in textures and textures[o].width == full_w:
                targets[o] = textures[o]
    log("full-res colour targets: " + ", ".join("%d %s" % (int(r), t.format.Name()) for r, t in targets.items()))

    shader_cache = {}

    def shader_hash(eid, stage):
        key = (eid, stage)
        if key in shader_cache:
            return shader_cache[key]
        controller.SetFrameEvent(eid, False)
        pipe = controller.GetPipelineState()
        refl = pipe.GetShaderReflection(stage)
        h = "-"
        if refl is not None:
            h = "%016x" % fnv1a64(bytes(refl.rawBytes))
        shader_cache[key] = h
        return h

    if os.environ.get("MGSVCS_MODE", "pick") == "pick":
        # Robust mode (PixelHistory crashed replay on this deferred-context capture): step through every draw,
        # read each pixel of the draw's first colour target after it, and report draws that changed a pixel.
        last = {}
        for a in draws:
            outs = [o for o in a.outputs if o != rd.ResourceId.Null() and o in targets]
            if not outs:
                continue
            controller.SetFrameEvent(a.eventId, True)
            o = outs[0]
            for (x, y) in PIXELS:
                v = controller.PickPixel(o, x, y, rd.Subresource(0, 0, 0), rd.CompType.Typeless).floatValue
                v = tuple(round(c, 4) for c in v)
                key = (int(o), x, y)
                if key in last and last[key] != v:
                    log("  px %4d,%4d EID %6d VS=%s PS=%s -> %d %s  (%.3f %.3f %.3f %.3f)" % (
                        x, y, a.eventId, shader_hash(a.eventId, rd.ShaderStage.Vertex),
                        shader_hash(a.eventId, rd.ShaderStage.Pixel), int(o), targets[o].format.Name(),
                        v[0], v[1], v[2], v[3]))
                last[key] = v
        log("DONE_PIXEL_HISTORY")
        fh.close()
        controller.Shutdown()
        cap.Shutdown()
        return

    for (x, y) in PIXELS:
        log("")
        log("=== pixel %d,%d ===" % (x, y))
        rows = []
        for rid, tex in targets.items():
            sub = rd.Subresource(0, 0, 0)
            try:
                hist = controller.PixelHistory(rid, x, y, sub, tex.format.compType)
            except Exception as e:  # noqa: BLE001
                log("  target %d: history failed %s" % (int(rid), e))
                continue
            for m in hist:
                if not m.EventPassed():
                    continue
                c = m.postMod.col.floatValue
                rows.append((m.eventId, int(rid), tex.format.Name(), c))
        rows.sort()
        for eid, rid, fmt, c in rows:
            log("  EID %6d VS=%s PS=%s -> %d %s  (%.3f %.3f %.3f %.3f)" % (
                eid, shader_hash(eid, rd.ShaderStage.Vertex), shader_hash(eid, rd.ShaderStage.Pixel),
                rid, fmt, c[0], c[1], c[2], c[3]))
    log("DONE_PIXEL_HISTORY")
    fh.close()
    controller.Shutdown()
    cap.Shutdown()


try:
    main()
except Exception:  # noqa: BLE001
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
