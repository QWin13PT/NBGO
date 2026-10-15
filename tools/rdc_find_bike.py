"""Motorcycle plugin layer recon (P0): find the bike's and the rider's draws in a RenderDoc capture and dump the vertex
constants a draw-time lean / pose override would change.

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\bike_turn.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_bike.py
Writes analysis/frames/rdc_bike_<capture>.txt (prints DONE_BIKE_SCAN).

What it does:
  1. bike draws = indexed draws whose index count is one of the bike model's mesh counts (bik0_main0_def.fmdl:
     19305 main body, 1248, 1770, 630, ...), in every pass (G-buffer, velocity, shadow cascades);
  2. for the bike's main-body draws: the VS constant-buffer reflection (cbuffer names, sizes, every variable's name /
     offset / size) and the contents of every VS cbuffer (float4 rows);
  3. every draw whose VS has a cbuffer named like *Bone* (skinned): index count, VS hash, pass target, and the
     translation of its object matrix (when a cbuffer has a 4x4 / 3x4 matrix variable), so the rider's draws can be
     picked as the skinned draws sitting on the bike.
Reads only; writes no shader bytes or pixels.
"""

from __future__ import annotations

import os
import struct
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "bike_turn.rdc"))
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_bike_%s.txt" % NAME)

BIKE_IDX = {19305: "body", 198: "m1", 1248: "m2", 630: "m3", 1770: "wheels", 648: "spokes", 444: "m7", 336: "m8"}
MAIN = 19305
DUMP_ROWS = 160          # float4 rows per cbuffer for the main-body draws (bones: 1536 B = 96 rows + previous)


def log(line, fh):
    fh.write(line + "\n")
    fh.flush()


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def rid_int(rid):
    try:
        v = int(rid)
    except Exception:
        return None
    return v or None


def scan(controller):
    import renderdoc as rd
    fh = open(OUT, "w", encoding="utf-8")
    log("capture: %s" % RDC, fh)
    actions = []
    flatten(controller.GetRootActions(), actions)
    draws = [a for a in actions if (a.flags & rd.ActionFlags.Drawcall) and a.numIndices]
    log("indexed draws: %d" % len(draws), fh)
    vs_hash_cache = {}
    textures = {int(t.resourceId): t for t in controller.GetTextures()}

    def vs_info(pipe):
        refl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
        if refl is None:
            return None, None
        key = rid_int(refl.resourceId)
        if key not in vs_hash_cache:
            vs_hash_cache[key] = fnv1a64(bytes(refl.rawBytes))
        return refl, vs_hash_cache[key]

    def cb_bytes(pipe, stage, idx, size):
        b = pipe.GetConstantBlock(stage, idx, 0)
        if rid_int(b.descriptor.resource) is None:
            return b"", None, 0
        n = min(size, DUMP_ROWS * 16)
        return bytes(controller.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, n)), \
            rid_int(b.descriptor.resource), b.descriptor.byteOffset

    def target_str(pipe):
        out = []
        for o in pipe.GetOutputTargets()[:3]:
            t = textures.get(rid_int(o.resource))
            if t is not None:
                out.append("%dx%d" % (t.width, t.height))
        d = pipe.GetDepthTarget()
        t = textures.get(rid_int(d.resource))
        if t is not None:
            out.append("depth %dx%d" % (t.width, t.height))
        return " ".join(out) or "-"

    # 1+2: bike draws
    log("", fh)
    log("== bike draws (index count matches bik0_main0_def.fmdl)", fh)
    main_done = 0
    bike_eids = []
    for a in draws:
        if a.numIndices not in BIKE_IDX:
            continue
        controller.SetFrameEvent(a.eventId, True)
        pipe = controller.GetPipelineState()
        refl, h = vs_info(pipe)
        if refl is None:
            continue
        names = [cb.name for cb in refl.constantBlocks]
        log("EID %6d %-7s idx %6d inst %3d VS %016x targets %s cbs %s" % (
            a.eventId, BIKE_IDX[a.numIndices], a.numIndices, a.numInstances, h, target_str(pipe), names), fh)
        bike_eids.append(a.eventId)
        if a.numIndices == MAIN and main_done < 4:
            main_done += 1
            for i, cb in enumerate(refl.constantBlocks):
                log("   cbuffer %r bind %s size %d" % (cb.name, getattr(cb, "fixedBindNumber", "?"), cb.byteSize), fh)
                for v in cb.variables:
                    log("      %-28s off %5d rows %d cols %d elems %d" % (
                        v.name, v.byteOffset, v.type.rows, v.type.columns, v.type.elements), fh)
                data, res, off = cb_bytes(pipe, rd.ShaderStage.Vertex, i, cb.byteSize)
                log("      (buffer %s offset %d, %d bytes read)" % (res, off, len(data)), fh)
                for row in range(len(data) // 16):
                    f = struct.unpack_from("<4f", data, row * 16)
                    log("      [%3d] % .5g % .5g % .5g % .5g" % ((row,) + f), fh)

    # 3: skinned draws and their object position
    log("", fh)
    log("== skinned draws (VS has a *Bone* cbuffer): EID, idx, VS, targets, object translation", fh)
    n_sk = 0
    for a in draws:
        controller.SetFrameEvent(a.eventId, True)
        pipe = controller.GetPipelineState()
        refl, h = vs_info(pipe)
        if refl is None:
            continue
        if not any("bone" in cb.name.lower() for cb in refl.constantBlocks):
            continue
        n_sk += 1
        pos = "?"
        for i, cb in enumerate(refl.constantBlocks):
            if cb.name == "cVSObject":   # one unnamed struct; rows 4-7 = world matrix (rdc_bike_bike_turn.txt)
                data, _, _ = cb_bytes(pipe, rd.ShaderStage.Vertex, i, 128)
                if len(data) >= 128:
                    m = struct.unpack_from("<12f", data, 64)
                    pos = "world=(%.2f, %.2f, %.2f) yawcos %.2f" % (m[3], m[7], m[11], m[0])
                break
        log("EID %6d idx %6d %s VS %016x tgt %s %s" % (
            a.eventId, a.numIndices, "BIKE" if a.eventId in bike_eids else "    ", h, target_str(pipe), pos), fh)
    log("skinned draws: %d" % n_sk, fh)
    log("", fh)
    log("DONE_BIKE_SCAN", fh)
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
