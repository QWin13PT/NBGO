"""Terrain / bed recon for water (river v3): which draws into the main depth are the ground, and is the
height of the ground reachable as a texture or a vertex buffer?

Why: a river simulation needs the riverbed and bank heights. Without them the bed is only what the depth
buffer happened to see this frame (view dependent, holes behind rocks). If Fox's terrain reads a height
texture in its vertex shader, or draws pre-displaced tiles, we can capture that instead.

Groups every full-res draw into the main depth before the combine by (VS, PS) and prints, for the first
draws of each group: vertex-stage textures (a height texture shows up here), vertex layout, index count,
cbuffers, and the pixel-stage texture count/formats. Biggest groups by triangles first.

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\river_africa_walking.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_terrain.py

Writes analysis/frames/rdc_terrain_<capture>.txt (hashes, sizes, formats; no pixels, no shader bytes).
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "river_africa_walking.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_terrain_%s.txt" % NAME)
PER_GROUP = int(os.environ.get("MGSVCS_PER_GROUP", "2"))

COMBINE_PS = {0xB94D5406D4AFC98B, 0xD7138B85DE8A18B7, 0xECC2ED5838132F1A}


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


_SHADER_CACHE = {}


def shader_hash(pipe, stage):
    try:
        key = (int(stage), int(pipe.GetShader(stage)))
    except Exception:
        key = None
    if key is not None and key in _SHADER_CACHE:
        return _SHADER_CACHE[key]
    h = None
    try:
        refl = pipe.GetShaderReflection(stage)
        if refl is not None:
            raw = bytes(getattr(refl, "rawBytes", b"") or b"")
            h = fnv1a64(raw) if raw else None
    except Exception:
        h = None
    if key is not None:
        _SHADER_CACHE[key] = h
    return h


def used_tex(pipe, stage, textures):
    out = []
    try:
        descs = pipe.GetAllUsedDescriptors(True)
    except Exception:
        return out
    for d in descs:
        try:
            if d.access.stage != stage:
                continue
            r = rid_int(d.descriptor.resource)
            if r is None or r not in textures:
                continue
            t = textures[r]
            out.append("t%s=%dx%d:%s" % (getattr(d.access, "index", "?"), t.width, t.height, t.format.Name()))
        except Exception:
            continue
    return out


def vtx_layout(pipe):
    try:
        ins = pipe.GetVertexInputs()
        vbs = pipe.GetVBuffers()
        parts = []
        for a in ins:
            parts.append("%s@%d+%d:%s" % (a.name, a.vertexBuffer, a.byteOffset, a.format.Name()))
        strides = ",".join("%d" % vb.byteStride for vb in vbs if int(vb.resourceId) != 0)
        return " ".join(parts) + " | strides=" + strides
    except Exception as e:
        return "layout? %s" % e


def scan(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("rdc_find_terrain capture=%s" % RDC, fh)
    textures = {int(t.resourceId): t for t in controller.GetTextures()}
    acts = []
    flatten(controller.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    draw_flag = int(rd.ActionFlags.Drawcall)
    draws = [a for a in acts if int(a.flags) & draw_flag]

    full_w = 0
    for a in draws:
        for o in a.outputs:
            r = rid_int(o)
            if r in textures:
                full_w = max(full_w, textures[r].width)
    log("draws=%d full_width=%d" % (len(draws), full_w), fh)

    combine = None
    for a in draws:
        controller.SetFrameEvent(a.eventId, False)
        if shader_hash(controller.GetPipelineState(), rd.ShaderStage.Pixel) in COMBINE_PS:
            combine = a.eventId
            break
    log("combine EID=%s" % combine, fh)

    count = {}
    for a in draws:
        if combine is not None and a.eventId >= combine:
            break
        d = rid_int(getattr(a, "depthOut", None))
        outs = [rid_int(o) for o in a.outputs if rid_int(o)]
        if d is None or not outs or outs[0] not in textures or textures[outs[0]].width != full_w:
            continue
        count[d] = count.get(d, 0) + 1
    if not count:
        log("no full-res depth draws before the combine", fh)
        fh.close()
        return
    main_depth = max(count, key=lambda k: count[k])
    log("main depth res=%d (%d draws)" % (main_depth, count[main_depth]), fh)

    groups = {}
    for a in draws:
        if combine is not None and a.eventId >= combine:
            break
        if rid_int(getattr(a, "depthOut", None)) != main_depth:
            continue
        outs = [rid_int(o) for o in a.outputs if rid_int(o)]
        if not outs or outs[0] not in textures or textures[outs[0]].width != full_w:
            continue
        controller.SetFrameEvent(a.eventId, False)
        pipe = controller.GetPipelineState()
        vs_h = shader_hash(pipe, rd.ShaderStage.Vertex)
        ps_h = shader_hash(pipe, rd.ShaderStage.Pixel)
        hs_h = shader_hash(pipe, rd.ShaderStage.Hull)
        key = (vs_h, ps_h)
        g = groups.setdefault(key, dict(n=0, idx=0, inst=0, maxidx=0, first=a.eventId, hs=hs_h, samples=[]))
        ni = getattr(a, "numIndices", 0)
        g["n"] += 1
        g["idx"] += ni
        g["inst"] += getattr(a, "numInstances", 1)
        g["maxidx"] = max(g["maxidx"], ni)
        if len(g["samples"]) < PER_GROUP:
            g["samples"].append((a.eventId, ni, getattr(a, "numInstances", 1),
                                 used_tex(pipe, rd.ShaderStage.Vertex, textures),
                                 used_tex(pipe, rd.ShaderStage.Pixel, textures),
                                 vtx_layout(pipe)))

    log("", fh)
    log("=== GROUPS INTO MAIN DEPTH, biggest by indices first ===", fh)
    log("A terrain candidate has big index counts per draw and/or VS textures (vertex texture fetch).", fh)
    for (vs_h, ps_h), g in sorted(groups.items(), key=lambda kv: -kv[1]["idx"]):
        log("VS=%016x PS=%016x HS=%s draws=%d idx_total=%d idx_max=%d instances=%d first=%d" % (
            vs_h or 0, ps_h or 0, ("%016x" % g["hs"]) if g["hs"] else "-", g["n"], g["idx"], g["maxidx"],
            g["inst"], g["first"]), fh)
        for eid, ni, ninst, vt, pt, lay in g["samples"]:
            log("    EID %d idx=%d inst=%d" % (eid, ni, ninst), fh)
            log("      VS tex: %s" % (", ".join(vt) if vt else "(none)"), fh)
            log("      PS tex: %s" % (", ".join(pt) if pt else "(none)"), fh)
            log("      layout: %s" % lay, fh)
    log("DONE_TERRAIN", fh)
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


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_ui_entry)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
else:
    run_headless()
