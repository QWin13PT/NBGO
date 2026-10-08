"""Find sky / cloud / sun / star draw candidates in one RenderDoc capture (Phase 6.0 recon).

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_mb_day.rdc
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_sky.py
Or in RenderDoc with the capture open: Window -> Python Scripting -> Open -> Run.

Writes analysis/frames/rdc_sky_<capture name>.txt and prints DONE_SKY_SCAN.

What it does: every draw *after* the deferred combine that writes a full-res
target with depth bound is listed with its VS/PS hash (FNV-1a 64 of bytecode,
same as mgsvcs_core.asi), counts, bound textures and a score. Score rules
(heuristic, not evidence): reads a depth texture, reads a copy of the scene,
reads a cubemap, VS samples a texture, tessellation, large index count.
Candidates still need a human-confirmed debug view before they are VERIFIED.

Does not write shader bytes or pixels to disk.
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "phase2a_field_exhigh.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_sky_%s.txt" % NAME)

# Known deferred-combine PS hashes (analysis/passes.md). Scan starts after it.
COMBINE_PS = {0xB94D5406D4AFC98B}
CB_FLOAT4_DUMP = 24  # float4 rows dumped per cbuffer for top candidates
TOP_DETAIL = 24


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


def tex_str(t):
    try:
        fmt = t.format.Name()
    except Exception:
        fmt = str(t.format)
    cube = " cube" if getattr(t, "cubemap", False) else ""
    return "%ux%ux%u a%u m%u %s%s" % (
        t.width, t.height, getattr(t, "depth", 1), t.arraysize, t.mips, fmt, cube)


def is_depth_fmt(t):
    try:
        n = t.format.Name().upper()
    except Exception:
        return False
    return n.startswith("D") or "R32G8X24" in n or "R24G8" in n or n.startswith("R32_T")


def shader_info(pipe, stage):
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        return None, []
    if refl is None:
        return None, []
    raw = getattr(refl, "rawBytes", None)
    h = fnv1a64(bytes(raw)) if raw else None
    cbs = []
    for i, cb in enumerate(getattr(refl, "constantBlocks", None) or []):
        cbs.append((i, getattr(cb, "name", ""), getattr(cb, "byteSize", 0),
                    getattr(cb, "fixedBindNumber", i)))
    return h, cbs


def used_srvs(pipe, stage, textures):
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
            out.append((str(getattr(d.access, "index", "")), r, textures[r]))
        except Exception:
            continue
    return out


def scan(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("rdc_find_sky capture=%s" % RDC, fh)
    textures = {int(t.resourceId): t for t in controller.GetTextures()}
    acts = []
    flatten(controller.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)

    draw_flag = int(rd.ActionFlags.Drawcall)
    copy_flag = int(rd.ActionFlags.Copy)
    draws = [a for a in acts if int(a.flags) & draw_flag]
    log("draws=%d" % len(draws), fh)

    # Back-buffer-sized width = widest colour RT seen.
    full_w = 0
    for a in draws:
        for o in a.outputs:
            r = rid_int(o)
            if r in textures:
                full_w = max(full_w, textures[r].width)
    log("full_width=%d" % full_w, fh)

    # Copy destinations (scene copies used as refraction source, if any).
    copy_dst = {}
    for a in acts:
        if int(a.flags) & copy_flag:
            r = rid_int(getattr(a, "copyDestination", None))
            if r:
                copy_dst.setdefault(r, []).append(a.eventId)
    log("copy destinations=%d" % len(copy_dst), fh)

    # Find combine.
    start = None
    for a in draws:
        controller.SetFrameEvent(a.eventId, False)
        pipe = controller.GetPipelineState()
        h, _ = shader_info(pipe, rd.ShaderStage.Pixel)
        if h in COMBINE_PS:
            start = a.eventId
            break
    if start is None:
        start = draws[len(draws) // 2].eventId
        log("COMBINE NOT FOUND (new permutation?) -> scanning from midpoint EID %d" % start, fh)
    else:
        log("combine EID=%d" % start, fh)

    rows = []
    for a in draws:
        if a.eventId <= start:
            continue
        depth = rid_int(getattr(a, "depthOut", None))
        outs = [rid_int(o) for o in a.outputs if rid_int(o)]
        if not outs or depth is None:
            continue
        if textures[outs[0]].width < full_w // 2:
            continue
        controller.SetFrameEvent(a.eventId, True)
        pipe = controller.GetPipelineState()
        vs_h, vs_cb = shader_info(pipe, rd.ShaderStage.Vertex)
        ps_h, ps_cb = shader_info(pipe, rd.ShaderStage.Pixel)
        hs_h, _ = shader_info(pipe, rd.ShaderStage.Hull)
        ds_h, _ = shader_info(pipe, rd.ShaderStage.Domain)
        ps_srv = used_srvs(pipe, rd.ShaderStage.Pixel, textures)
        vs_srv = used_srvs(pipe, rd.ShaderStage.Vertex, textures)
        ds_srv = used_srvs(pipe, rd.ShaderStage.Domain, textures)

        score, why = 0, []
        try:
            _d3d = controller.GetD3D11PipelineState()
            _ds = _d3d.outputMerger.depthStencilState
            _fn = str(_ds.depthFunction)
            if ("GreaterEqual" in _fn or "Equal" in _fn) and "Not" not in _fn:
                score += 3; why.append("far-test(%s%s)" % (_fn.split(".")[-1], ",nowrite" if not _ds.depthWrites else ""))
        except Exception:
            pass
        for _, r, t in ps_srv:
            if is_depth_fmt(t) and t.width >= full_w // 2:
                score += 3; why.append("ps-depth")
            prior = [e for e in copy_dst.get(r, []) if e < a.eventId]
            if prior and t.width >= full_w // 2:
                score += 3; why.append("scene-copy(%s)" % prior[-1])
            if getattr(t, "cubemap", False):
                score += 1; why.append("cube")
        if vs_srv or ds_srv:
            score += 2; why.append("vtx-tex")
        if hs_h or ds_h:
            score += 2; why.append("tess")
        n = getattr(a, "numIndices", 0) * max(1, getattr(a, "numInstances", 1))
        if n >= 30000:
            score += 1; why.append("big-mesh")
        if n <= 6 and not vs_srv:
            score += 1; why.append("quad/tri")
        if any(textures[r2].width in (256, 512, 1024, 2048) and textures[r2].height in (128, 256, 512, 1024) for _, r2, _t in ps_srv):
            score += 1; why.append("lut-or-noise-size")
        rows.append(dict(eid=a.eventId, n=n, inst=getattr(a, "numInstances", 1),
                         vs=vs_h, ps=ps_h, hs=hs_h, ds=ds_h, ps_srv=ps_srv,
                         vs_srv=vs_srv + ds_srv, outs=outs, depth=depth,
                         score=score, why=sorted(set(why)), vs_cb=vs_cb, ps_cb=ps_cb))

    def hx(v):
        return "%016x" % v if v else "-"

    log("", fh)
    log("=== ALL POST-COMBINE FULL-RES DRAWS (%d) ===" % len(rows), fh)
    for r in rows:
        log("EID %6d idx*inst=%7d VS=%s PS=%s%s score=%d %s" % (
            r["eid"], r["n"], hx(r["vs"]), hx(r["ps"]),
            " HS/DS" if (r["hs"] or r["ds"]) else "", r["score"], ",".join(r["why"])), fh)

    log("", fh)
    log("=== PS HASH SUMMARY ===", fh)
    by_ps = {}
    for r in rows:
        by_ps.setdefault(r["ps"], []).append(r)
    for ps, rs in sorted(by_ps.items(), key=lambda kv: -max(x["score"] for x in kv[1])):
        log("PS=%s draws=%d max_score=%d first=%d last=%d" % (
            hx(ps), len(rs), max(x["score"] for x in rs), rs[0]["eid"], rs[-1]["eid"]), fh)

    log("", fh)
    log("=== TOP %d CANDIDATES (detail) ===" % TOP_DETAIL, fh)
    seen_ps = set()
    top = []
    for r in sorted(rows, key=lambda x: -x["score"]):
        if r["ps"] in seen_ps or r["score"] <= 0:
            continue
        seen_ps.add(r["ps"])
        top.append(r)
        if len(top) >= TOP_DETAIL:
            break
    for r in top:
        log("", fh)
        log("--- EID %d score=%d %s ---" % (r["eid"], r["score"], ",".join(r["why"])), fh)
        log("  VS=%s PS=%s HS=%s DS=%s idx*inst=%d inst=%d" % (
            hx(r["vs"]), hx(r["ps"]), hx(r["hs"]), hx(r["ds"]), r["n"], r["inst"]), fh)
        log("  outs=%s" % "; ".join("%d %s" % (o, tex_str(textures[o])) for o in r["outs"]), fh)
        log("  depth=%d %s" % (r["depth"], tex_str(textures[r["depth"]])), fh)
        for slot, rid, t in r["ps_srv"]:
            tag = " <copy dst at EID %s>" % copy_dst[rid] if rid in copy_dst else ""
            log("  PS t%s res=%d %s%s" % (slot, rid, tex_str(t), tag), fh)
        for slot, rid, t in r["vs_srv"]:
            log("  VS/DS t%s res=%d %s" % (slot, rid, tex_str(t)), fh)
        controller.SetFrameEvent(r["eid"], True)
        pipe = controller.GetPipelineState()
        try:
            d3d = controller.GetD3D11PipelineState()
            om = d3d.outputMerger
            bl = om.blendState.blends[0]
            log("  blend0 enabled=%s src=%s dst=%s op=%s" % (
                bl.enabled, bl.colorBlend.source, bl.colorBlend.destination,
                bl.colorBlend.operation), fh)
            ds = om.depthStencilState
            log("  depth test=%s write=%s func=%s stencil=%s ref=%s" % (
                ds.depthEnable, ds.depthWrites, ds.depthFunction,
                ds.stencilEnable, getattr(ds.frontFace, "reference", "?")), fh)
        except Exception as exc:
            log("  d3d state error: %s" % exc, fh)
        for stage, label, cbs in ((rd.ShaderStage.Vertex, "VS", r["vs_cb"]),
                                  (rd.ShaderStage.Pixel, "PS", r["ps_cb"])):
            for idx, name, size, bind in cbs:
                log("  %s cb%s %r size=%d" % (label, bind, name, size), fh)
                try:
                    bind_obj = pipe.GetConstantBlock(stage, idx, 0)
                    buf = rid_int(bind_obj.descriptor.resource)
                    off = bind_obj.descriptor.byteOffset
                    if buf is None:
                        continue
                    nbytes = min(size, CB_FLOAT4_DUMP * 16)
                    data = bytes(controller.GetBufferData(bind_obj.descriptor.resource, off, nbytes))
                    import struct
                    for row in range(len(data) // 16):
                        f = struct.unpack_from("<4f", data, row * 16)
                        log("    [%2d] % .5g % .5g % .5g % .5g" % ((row,) + f), fh)
                except Exception as exc:
                    log("    cb read error: %s" % exc, fh)

    log("", fh)
    log("DONE_SKY_SCAN", fh)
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
