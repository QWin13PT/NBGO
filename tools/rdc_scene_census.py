"""Which vertex shaders draw into the main depth, and which of them read the 480-byte scene cb?

DLAA jitter (ADR-0024 d) only shifts draws whose VS is a provable "scene projector"
(mgsvcs_scene_shader.h). Anything else drawn into the main depth stays unjittered while DLAA is
told it was jittered -> sub-pixel vibration on exactly those objects. This lists them.

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_River_africa.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_scene_census.py

Writes analysis/frames/rdc_scene_census_<capture>.txt (hashes + counts + cbuffer shapes only).
VS bytecode goes to MGSVCS_VS_DIR (a scratch folder, never into the repo) so the classifier tool
can read it. Does not write pixels.
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "water_River_africa.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_scene_census_%s.txt" % NAME)
VS_DIR = os.environ.get("MGSVCS_VS_DIR", "")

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


def shader(pipe, stage):
    # Reflection + hashing the bytecode is slow; one shader object is the same every draw.
    try:
        key = (int(stage), int(pipe.GetShader(stage)))
    except Exception:
        key = None
    if key is not None and key in _SHADER_CACHE:
        return _SHADER_CACHE[key]
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        return None, None, []
    if refl is None:
        out = (None, None, [])
    else:
        raw = bytes(getattr(refl, "rawBytes", b"") or b"")
        cbs = [(getattr(cb, "fixedBindNumber", i), getattr(cb, "name", ""), getattr(cb, "byteSize", 0))
               for i, cb in enumerate(getattr(refl, "constantBlocks", None) or [])]
        out = ((fnv1a64(raw) if raw else None), raw, cbs)
    if key is not None:
        _SHADER_CACHE[key] = out
    return out


def scan(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("rdc_scene_census capture=%s" % RDC, fh)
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
        h, _, _ = shader(controller.GetPipelineState(), rd.ShaderStage.Pixel)
        if h in COMBINE_PS:
            combine = a.eventId
            break
    log("combine EID=%s" % combine, fh)

    # Main depth = the depth target used by most full-res draws before the combine.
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
        outs = tuple(rid_int(o) for o in a.outputs if rid_int(o))
        if not outs or textures[outs[0]].width != full_w:
            continue
        controller.SetFrameEvent(a.eventId, False)
        pipe = controller.GetPipelineState()
        vs_h, vs_raw, vs_cb = shader(pipe, rd.ShaderStage.Vertex)
        ps_h, _, _ = shader(pipe, rd.ShaderStage.Pixel)
        if vs_h is None:
            continue
        indexed = bool(int(a.flags) & int(rd.ActionFlags.Indexed))
        key = (vs_h, ps_h)
        g = groups.setdefault(key, dict(n=0, idx=0, first=a.eventId, outs=set(), cb=vs_cb, indexed=indexed,
                                        tess=False))
        g["n"] += 1
        g["idx"] += getattr(a, "numIndices", 0)
        g["outs"].add(len(outs))
        g.setdefault("fmt", ",".join("%dx%d:%s" % (textures[o].width, textures[o].height, textures[o].format.Name())
                                      for o in outs))
        g.setdefault("eids", []).append(a.eventId)
        if VS_DIR and vs_raw:
            p = os.path.join(VS_DIR, "vs_%016x.bin" % vs_h)
            if not os.path.exists(p):
                with open(p, "wb") as f:
                    f.write(vs_raw)

    log("", fh)
    log("=== VS/PS GROUPS INTO MAIN DEPTH (before combine) ===", fh)
    log("vs_hash ps_hash draws indices first_eid n_outputs indexed vs_cbuffers(bind:name:size)", fh)
    for (vs_h, ps_h), g in sorted(groups.items(), key=lambda kv: -kv[1]["n"]):
        log("VS=%016x PS=%016x draws=%d idx=%d first=%d outs=%s indexed=%s cb=%s" % (
            vs_h, ps_h or 0, g["n"], g["idx"], g["first"], g["fmt"], g["indexed"],
            ",".join("%s:%s:%d" % c for c in g["cb"])), fh)
    log("DONE_SCENE_CENSUS", fh)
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
