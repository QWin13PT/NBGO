"""Vehicle lights recon (motorcycle side project, analysis/bike_lights_native.md "plugin route"): how Fox draws a
vehicle's headlight beam, head glow and tail glow, so the plugin can move them with the bike's drawn lean.

For a night capture with a 4WD's lights on (the bike uses the same parts / effects):
  1. every local-light volume draw (FINDINGS "local lights": known lamp PS hashes, or a 36 / 90-index additive draw):
     EID, VS / PS hash, index count, screen rectangle, and the first rows of every VS and PS constant buffer (the
     volume's world matrix, the light's position / direction / colour / range);
  2. every blended small draw after the first lamp (sprites, particles, glows): EID, hashes, index count, blend,
     textures and screen rectangle, so the ones on the lamps can be picked by position.

Usage (headless, close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\4wd_night.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_vehicle_lights.py
Writes analysis/frames/rdc_vehicle_lights_<capture>.txt and prints DONE_VEHICLE_LIGHTS. No shader bytes or pixels.
"""

from __future__ import annotations

import os
import struct
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_vehicle_lights_%s%s.txt" % (
    NAME, ("_" + os.environ["MGSVCS_RANGE"]) if os.environ.get("MGSVCS_RANGE") else (
        "_near" if os.environ.get("MGSVCS_NEAR") else ("_buf" if os.environ.get("MGSVCS_FINDBUF") else ""))))

# FINDINGS "local lights": SSLighting2 point / spot (+ NoShadow), Lighting_Spot_NA, the unshadowed lamp
LAMP_PS = {0x226E94C143753BA4, 0x9CC3E1A202C8A662, 0xBA4C81E1F2D4E250, 0xFD5E07CB10796392}
CB_ROWS = 32
SPRITE_MAX_IDX = 1200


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
        if a.children:
            flatten(a.children, out)
        else:
            out.append(a)


def shader_hash(pipe, stage):
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        return None
    raw = getattr(refl, "rawBytes", None) if refl is not None else None
    return fnv1a64(bytes(raw)) if raw else None


def descriptors(c):
    import renderdoc as rd

    d = c.GetD3D11PipelineState()
    r = rd.DescriptorRange()
    r.offset = 0
    r.count = d.descriptorCount
    r.descriptorSize = d.descriptorByteSize
    return zip(c.GetDescriptorLocations(d.descriptorStore, [r]), c.GetDescriptors(d.descriptorStore, [r]))


def cb_rows(c, stage_mask, rows=CB_ROWS):
    import renderdoc as rd

    out = []
    for lo, de in descriptors(c):
        if not (int(lo.stageMask) & int(stage_mask)) or lo.category != rd.DescriptorCategory.ConstantBlock:
            continue
        if rid_int(de.resource) is None:
            continue
        size = min(int(de.byteSize) if de.byteSize else rows * 16, rows * 16)
        try:
            data = bytes(c.GetBufferData(de.resource, de.byteOffset, size))
        except Exception:
            continue
        real = 0
        try:
            for b_ in c.GetBuffers():
                if b_.resourceId == de.resource:
                    real = int(b_.length)
                    break
        except Exception:
            pass
        out.append((lo.logicalBindName, real or int(de.byteSize), data))
    return out


def srvs(c, stage_mask, textures):
    import renderdoc as rd

    out = []
    for lo, de in descriptors(c):
        if not (int(lo.stageMask) & int(stage_mask)) or lo.category != rd.DescriptorCategory.ReadOnlyResource:
            continue
        res = rid_int(de.resource)
        if res is None or res not in textures:
            continue
        t = textures[res]
        out.append("%s=%d(%dx%d %s)" % (lo.logicalBindName, res, t.width, t.height, t.format.Name()))
    return out


def screen_rect(c, a, rt):
    import renderdoc as rd

    try:
        mesh = c.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
        n = min(a.numIndices, 256)
        if mesh.vertexResourceId == rd.ResourceId.Null() or n <= 0 or rt is None:
            return None
        raw = bytes(c.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, mesh.vertexByteStride * n))
        xs, ys = [], []
        for k in range(n):
            x, y, z, w = struct.unpack_from("<4f", raw, k * mesh.vertexByteStride)
            if w > 1e-6:
                xs.append((x / w * 0.5 + 0.5) * rt.width)
                ys.append((0.5 - y / w * 0.5) * rt.height)
        if not xs:
            return None
        return (min(xs), max(xs), min(ys), max(ys))
    except Exception:
        return None


def scan(c):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")

    def log(line=""):
        fh.write(line + "\n")
        fh.flush()

    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    draws = [a for a in acts if (a.flags & rd.ActionFlags.Drawcall)]
    log("capture %s: %d draws" % (NAME, len(draws)))
    save = os.environ.get("MGSVCS_SAVE", "")
    if save:
        # image mode: MGSVCS_SAVE="eid:res,eid:res" (res 0 = that event's render target 0) -> PNGs in
        # game_dumps/vehicle_lights/ (local only: pixels of the game)
        outdir = os.path.join(ROOT, "game_dumps", "vehicle_lights")
        os.makedirs(outdir, exist_ok=True)
        for item in save.split(","):
            eid, res = (int(x) for x in item.split(":"))
            if eid < 0:
                # -N = the N-th draw from the end that renders into a full-size B8G8R8A8 target (the frame before the HUD)
                cands = []
                for a in draws[::-1]:
                    c.SetFrameEvent(a.eventId, False)
                    d = c.GetD3D11PipelineState()
                    rid = rid_int(d.outputMerger.renderTargets[0].resource) if d.outputMerger.renderTargets else None
                    t = textures.get(rid) if rid else None
                    if t is not None and t.width >= 1920 and "B8G8R8A8" in t.format.Name():
                        cands.append(a.eventId)
                        if len(cands) >= -eid:
                            break
                eid = cands[-1]
                log("picked EID %d" % eid)
            c.SetFrameEvent(eid, True)
            if res == 0:
                d = c.GetD3D11PipelineState()
                res = rid_int(d.outputMerger.renderTargets[0].resource)
            tid = None
            for t in c.GetTextures():
                if int(t.resourceId) == res:
                    tid = t.resourceId
            if tid is None:
                log("no texture %d" % res)
                continue
            st = rd.TextureSave()
            st.resourceId = tid
            st.destType = rd.FileType.PNG
            st.mip = 0
            st.alpha = rd.AlphaMapping.Discard
            path = os.path.join(outdir, "%s_%d_%d.png" % (NAME, eid, res))
            r = c.SaveTexture(st, path)
            log("saved %s (%s)" % (path, r))
        log("DONE")
        fh.close()
        print("DONE_VEHICLE_LIGHTS")
        return
    findbuf = os.environ.get("MGSVCS_FINDBUF", "")
    if findbuf:
        # buffer mode: every draw / dispatch whose bound SRV / UAV BUFFERS (first 256 KB) or constant buffers hold
        # the point (x, y, z) within 2 cm - the light list of a tiled / compute lighting pass
        px, py, pz = (float(v) for v in findbuf.split(","))
        buffers = {int(b.resourceId): b for b in c.GetBuffers()}
        cache = {}
        allacts = [a for a in acts if (a.flags & (rd.ActionFlags.Drawcall | rd.ActionFlags.Dispatch))]
        only = os.environ.get("MGSVCS_ONLY", "")
        if only:
            lo_, hi_ = (int(x) for x in only.split("-"))
            allacts = [a for a in allacts if lo_ <= a.eventId <= hi_]
        nb = 0
        for a in allacts[:1]:
            c.SetFrameEvent(a.eventId, False)
            for lo, de in descriptors(c):
                res = rid_int(de.resource)
                log("  first action %d: %s %s res %s in buffers %s" % (a.eventId, str(lo.category).split(".")[-1],
                    lo.logicalBindName, res, res in buffers))
                nb += 1
                if nb > 12:
                    break
        log("buffer search for (%.3f, %.3f, %.3f) over %d draws / dispatches" % (px, py, pz, len(allacts)))
        for a in allacts:
            c.SetFrameEvent(a.eventId, False)
            hits = []
            for lo, de in descriptors(c):
                res = rid_int(de.resource)
                if res is None or res not in buffers:
                    continue
                key = (res, int(de.byteOffset), a.eventId)   # contents change per event (dynamic buffers): no reuse
                if key not in cache:
                    try:
                        cap_ = 4096 if lo.category == rd.DescriptorCategory.ConstantBlock else 262144
                        size = min(int(buffers[res].length) - int(de.byteOffset), cap_)
                        data = bytes(c.GetBufferData(de.resource, de.byteOffset, size)) if size > 0 else b""
                    except Exception as e:  # noqa: BLE001
                        data = b""
                        if not getattr(scan, "_err", None):
                            scan._err = 1
                            log("  (read error on res %d: %s)" % (res, e))
                    found = []
                    f = struct.unpack_from("<%df" % (len(data) // 4), data) if data else ()
                    for i in range(len(f) - 8):
                        for st in (1, 4):
                            if abs(f[i] - px) < 0.02 and abs(f[i + st] - py) < 0.02 and abs(f[i + 2 * st] - pz) < 0.02:
                                found.append("@%d s%d" % (i, st))
                    cache[key] = found
                if cache[key]:
                    hits.append("%s %s res %d(%d B) %s" % (str(lo.category).split(".")[-1], lo.logicalBindName, res,
                                                          int(buffers[res].length), " ".join(cache[key][:4])))
            if hits:
                pipe = c.GetPipelineState()
                kind = "DISPATCH" if (a.flags & rd.ActionFlags.Dispatch) else "draw idx %d" % a.numIndices
                log("EID %d %s VS %016x PS %016x CS %016x | %s" % (
                    a.eventId, kind, shader_hash(pipe, rd.ShaderStage.Vertex) or 0, shader_hash(pipe, rd.ShaderStage.Pixel) or 0,
                    shader_hash(pipe, rd.ShaderStage.Compute) or 0, "; ".join(hits[:6])))
        log("DONE")
        fh.close()
        print("DONE_VEHICLE_LIGHTS")
        return
    near = os.environ.get("MGSVCS_NEAR", "")
    if near:
        # near mode: every draw whose VS / PS constants (first 4 KB per buffer) hold a point within R of (x, y, z),
        # as 3 consecutive floats or a 3x4 / 4x4 translation column (stride 4); the camera's own position excluded
        nx, ny, nz, nr = (float(v) for v in near.split(","))
        for a in draws:
            c.SetFrameEvent(a.eventId, False)
            pipe = c.GetPipelineState()
            hits = []
            for stage, mask in (("VS", rd.ShaderStageMask.Vertex), ("PS", rd.ShaderStageMask.Pixel)):
                for name, size, data in cb_rows(c, mask, 256):
                    f = struct.unpack_from("<%df" % (len(data) // 4), data)
                    for i in range(len(f) - 8):
                        for st in (1, 4):
                            x, y, z = f[i], f[i + st], f[i + 2 * st]
                            if abs(x - nx) < nr and abs(y - ny) < nr and abs(z - nz) < nr:
                                if st == 1 and i % 4 == 0 and f[i + 3] == 1.0 and abs(x - 629.93) < 0.01:
                                    continue
                                hits.append("%s %s @%d s%d (%.3f %.3f %.3f)" % (stage, name, i, st, x, y, z))
            if hits:
                d = c.GetD3D11PipelineState()
                bl = d.outputMerger.blendState.blends[0]
                log("EID %d idx %d inst %d VS %016x PS %016x blend %s %s/%s | %s" % (
                    a.eventId, a.numIndices, a.numInstances, shader_hash(pipe, rd.ShaderStage.Vertex) or 0,
                    shader_hash(pipe, rd.ShaderStage.Pixel) or 0, bl.enabled, str(bl.colorBlend.source).split(".")[-1],
                    str(bl.colorBlend.destination).split(".")[-1], "; ".join(hits[:6])))
        log("DONE")
        fh.close()
        print("DONE_VEHICLE_LIGHTS")
        return
    rng = os.environ.get("MGSVCS_RANGE", "")
    if rng:
        # list mode: every draw in an EID range (MGSVCS_RANGE=lo-hi), CBs of the ones in MGSVCS_CB (comma EIDs)
        lo, hi = (int(x) for x in rng.split("-"))
        want = {int(x) for x in os.environ.get("MGSVCS_CB", "").split(",") if x.strip()}
        for a in draws:
            if not (lo <= a.eventId <= hi):
                continue
            c.SetFrameEvent(a.eventId, True)
            pipe = c.GetPipelineState()
            d = c.GetD3D11PipelineState()
            bl = d.outputMerger.blendState.blends[0]
            ds = d.outputMerger.depthStencilState
            rt_id = rid_int(d.outputMerger.renderTargets[0].resource) if d.outputMerger.renderTargets else None
            rt = textures.get(rt_id) if rt_id else None
            r = screen_rect(c, a, rt)
            log("EID %d idx %d inst %d VS %016x PS %016x blend %s %s/%s stencil %s rt %s rect %s | %s" % (
                a.eventId, a.numIndices, a.numInstances, shader_hash(pipe, rd.ShaderStage.Vertex) or 0,
                shader_hash(pipe, rd.ShaderStage.Pixel) or 0, bl.enabled, str(bl.colorBlend.source).split(".")[-1],
                str(bl.colorBlend.destination).split(".")[-1], ds.stencilEnable,
                "%d(%dx%d %s)" % (rt_id, rt.width, rt.height, rt.format.Name()) if rt else "-",
                "x %.0f-%.0f y %.0f-%.0f" % r if r else "-", " ".join(srvs(c, rd.ShaderStageMask.Pixel, textures))[:300]))
            if a.eventId in want:
                for stage, mask in (("VS", rd.ShaderStageMask.Vertex), ("PS", rd.ShaderStageMask.Pixel)):
                    for name, size, data in cb_rows(c, mask, 40):
                        log("  %s cb %s (%d B):" % (stage, name, size))
                        for row in range(min(len(data) // 16, 40)):
                            v = struct.unpack_from("<4f", data, row * 16)
                            log("    [%2d] %12.4f %12.4f %12.4f %12.4f" % (row, v[0], v[1], v[2], v[3]))
        log("DONE")
        fh.close()
        print("DONE_VEHICLE_LIGHTS")
        return
    first_lamp = None
    lamps = []
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        ps = shader_hash(pipe, rd.ShaderStage.Pixel)
        d = c.GetD3D11PipelineState()
        bl = d.outputMerger.blendState.blends[0]
        is_lamp = ps in LAMP_PS or (a.numIndices in (36, 90) and bl.enabled and
                                    str(bl.colorBlend.destination).endswith("One"))
        if is_lamp:
            lamps.append(a)
            if first_lamp is None:
                first_lamp = a.eventId
    log("lamp-like draws: %d (first EID %s)" % (len(lamps), first_lamp))
    log("")
    log("== 1. local-light volumes")
    for a in lamps:
        c.SetFrameEvent(a.eventId, True)
        pipe = c.GetPipelineState()
        d = c.GetD3D11PipelineState()
        vs = shader_hash(pipe, rd.ShaderStage.Vertex)
        ps = shader_hash(pipe, rd.ShaderStage.Pixel)
        rt_id = rid_int(d.outputMerger.renderTargets[0].resource) if d.outputMerger.renderTargets else None
        rt = textures.get(rt_id) if rt_id else None
        r = screen_rect(c, a, rt)
        log("EID %d idx %d VS %016x PS %016x rect %s" % (a.eventId, a.numIndices, vs or 0, ps or 0,
                                                       "x %.0f-%.0f y %.0f-%.0f" % r if r else "-"))
        for stage, mask in (("VS", rd.ShaderStageMask.Vertex), ("PS", rd.ShaderStageMask.Pixel)):
            for name, size, data in cb_rows(c, mask):
                log("  %s cb %s (%d B):" % (stage, name, size))
                for row in range(min(len(data) // 16, CB_ROWS)):
                    v = struct.unpack_from("<4f", data, row * 16)
                    log("    [%2d] %12.4f %12.4f %12.4f %12.4f" % (row, v[0], v[1], v[2], v[3]))
        log("  PS SRVs: %s" % " ".join(srvs(c, rd.ShaderStageMask.Pixel, textures)))
    log("")
    log("== 2. blended small draws after the first lamp (sprites / glows), with screen rectangles")
    if first_lamp is None:
        first_lamp = 0
    for a in draws:
        if a.eventId < first_lamp or a.numIndices > SPRITE_MAX_IDX or a.numIndices == 0:
            continue
        c.SetFrameEvent(a.eventId, False)
        d = c.GetD3D11PipelineState()
        bl = d.outputMerger.blendState.blends[0]
        if not bl.enabled:
            continue
        c.SetFrameEvent(a.eventId, True)
        pipe = c.GetPipelineState()
        vs = shader_hash(pipe, rd.ShaderStage.Vertex)
        ps = shader_hash(pipe, rd.ShaderStage.Pixel)
        rt_id = rid_int(d.outputMerger.renderTargets[0].resource) if d.outputMerger.renderTargets else None
        rt = textures.get(rt_id) if rt_id else None
        r = screen_rect(c, a, rt)
        if r is None or rt is None:
            continue
        area = (r[1] - r[0]) * (r[3] - r[2]) / float(rt.width * rt.height)
        if area > 0.25:
            continue
        log("EID %d idx %d inst %d VS %016x PS %016x blend %s/%s rt %d(%dx%d) rect x %.0f-%.0f y %.0f-%.0f | %s" % (
            a.eventId, a.numIndices, a.numInstances, vs or 0, ps or 0,
            str(bl.colorBlend.source).split(".")[-1], str(bl.colorBlend.destination).split(".")[-1],
            rt_id or 0, rt.width, rt.height, r[0], r[1], r[2], r[3],
            " ".join(srvs(c, rd.ShaderStageMask.Pixel, textures))))
    log("DONE")
    fh.close()
    print("DONE_VEHICLE_LIGHTS")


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
        print("FAILED_VEHICLE_LIGHTS")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_ui_entry)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
else:
    run_headless()
