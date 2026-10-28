"""ADR-0056 W1 recon: can every object Fox draws into the G-buffer be told apart, frame after frame, by what the plugin sees
at the draw? (The persistent ray world v2 keys objects, not triangles: the same tree must keep one entry while it sways, a
moving soldier must never leave a copy behind, and a rock that changes its detail level must not stay twice.)

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\africa_water.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_object_identity.py
Writes analysis/frames/rdc_objid_<capture>.txt (prints DONE_OBJID at the end). Reads only: no shader bytes or pixels.

Per G-buffer draw (3+ colour targets and a depth target): VS hash, index count / first index / base vertex, instances,
index and vertex buffers (capture-local ids + offsets), whether the input layout has bone weights or per-instance streams,
cull mode, and the object's world position: cVSObject rows 4-7 translation (VERIFIED for skinned draws, motorcycle recon), or
for instanced draws the per-instance world rows (TEXCOORD2..4, as Fox's grass: FINDINGS "grass"). Then the summary the W1
design needs: draws per kind, how many share a mesh (same buffers + range), whether (mesh, position) is unique, the first
cVSObject rows of each VS (to confirm the layout for static meshes).
"""

from __future__ import annotations

import os
import struct
import sys
import traceback
from collections import defaultdict

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "africa_water.rdc"))
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_objid_%s.txt" % NAME)
MAX_INST = 64   # per-instance positions read per instanced draw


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


def enum_name(v):
    s = str(v)
    return s.split(".")[-1]


def half(u):
    return struct.unpack("<e", struct.pack("<H", u))[0]


def scan(c):
    import renderdoc as rd
    fh = open(OUT, "w", encoding="utf-8")
    log("capture: %s" % RDC, fh)
    acts = []
    flatten(c.GetRootActions(), acts)
    draws = [a for a in acts if (a.flags & rd.ActionFlags.Drawcall) and a.numIndices]
    log("indexed draws: %d" % len(draws), fh)
    bufs = {int(b.resourceId): b for b in c.GetBuffers()}
    texs = {int(t.resourceId): t for t in c.GetTextures()}
    vs_hash = {}
    rows_logged = set()
    recs = []
    shadow = []   # Fox's square depth-only targets >= 2048 (the sun-shadow atlas, spot shadows): the casters it draws
    velo = []     # Fox's object-velocity pass (one BGRA8 target + depth): the objects Fox itself treats as moving
    eye = None
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        p = c.GetPipelineState()
        d = c.GetD3D11PipelineState()
        om = d.outputMerger
        nrt = sum(1 for t in om.renderTargets if int(t.resource) != 0) if hasattr(om.renderTargets[0], "resource") else \
            sum(1 for t in om.renderTargets if int(t.resourceId) != 0)
        dt = om.depthTarget
        has_depth = int(getattr(dt, "resource", getattr(dt, "resourceId", 0))) != 0
        if nrt == 0 and has_depth:
            t = texs.get(int(getattr(dt, "resource", getattr(dt, "resourceId", 0))))
            if t is not None and t.width == t.height and t.width >= 2048:
                srefl = p.GetShaderReflection(rd.ShaderStage.Vertex)
                spos = None
                for i, cb in enumerate(srefl.constantBlocks if srefl is not None else []):
                    if cb.name == "cVSObject":
                        b = p.GetConstantBlock(rd.ShaderStage.Vertex, i, 0)
                        if int(b.descriptor.resource):
                            data = bytes(c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, 128))
                            if len(data) >= 128:
                                m = struct.unpack_from("<12f", data, 64)
                                spos = (m[3], m[7], m[11])
                        break
                sib = d.inputAssembly.indexBuffer
                svb = d.inputAssembly.vertexBuffers[0] if len(d.inputAssembly.vertexBuffers) else None
                shadow.append(dict(eid=a.eventId, n=a.numIndices, first=a.indexOffset, base=a.baseVertex,
                                   inst=max(a.numInstances, 1), ib=(int(sib.resourceId), sib.byteOffset),
                                   vb=(int(svb.resourceId), svb.byteOffset) if svb is not None else (0, 0), pos=spos,
                                   size=t.width))
            continue
        if nrt == 1 and has_depth:
            rt0 = [t for t in om.renderTargets if int(getattr(t, "resource", getattr(t, "resourceId", 0))) != 0][0]
            t0 = texs.get(int(getattr(rt0, "resource", getattr(rt0, "resourceId", 0))))
            if t0 is not None and "B8G8R8A8" in str(getattr(t0.format, "Name", lambda: str(t0.format))()):
                vrefl = p.GetShaderReflection(rd.ShaderStage.Vertex)
                vpos = None
                vh = None
                if vrefl is not None:
                    vk = int(vrefl.resourceId)
                    if vk not in vs_hash:
                        vs_hash[vk] = fnv1a64(bytes(vrefl.rawBytes))
                    vh = vs_hash[vk]
                    for i, cb in enumerate(vrefl.constantBlocks):
                        if cb.name == "cVSObject":
                            b = p.GetConstantBlock(rd.ShaderStage.Vertex, i, 0)
                            if int(b.descriptor.resource):
                                data = bytes(c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, 128))
                                if len(data) >= 128:
                                    m = struct.unpack_from("<12f", data, 64)
                                    vpos = (m[3], m[7], m[11])
                            break
                if vpos is not None:
                    vib = d.inputAssembly.indexBuffer
                    velo.append(dict(eid=a.eventId, vs=vh, n=a.numIndices, first=a.indexOffset,
                                     ib=(int(vib.resourceId), vib.byteOffset), pos=vpos))
            continue
        if nrt < 3 or not has_depth:
            continue
        refl = p.GetShaderReflection(rd.ShaderStage.Vertex)
        if refl is None:
            continue
        key = int(refl.resourceId)
        if key not in vs_hash:
            vs_hash[key] = fnv1a64(bytes(refl.rawBytes))
        h = vs_hash[key]
        sems = [(l.semanticName.upper(), l.semanticIndex, l.inputSlot, l.byteOffset, bool(l.perInstance), l.format)
                for l in d.inputAssembly.layouts]
        skinned = any(s[0].startswith("BLEND") for s in sems)
        inst_sems = [s for s in sems if s[4]]
        bones = any("bone" in cb.name.lower() for cb in refl.constantBlocks)
        ib = d.inputAssembly.indexBuffer
        vb0 = d.inputAssembly.vertexBuffers[0] if len(d.inputAssembly.vertexBuffers) else None
        cull = enum_name(d.rasterizer.state.cullMode)
        # the object's world position from cVSObject (rows 4-7 = world, row-major 3x4: translation in .w)
        pos = None
        obj_rows = None
        for i, cb in enumerate(refl.constantBlocks):
            if cb.name == "cVSObject":
                b = p.GetConstantBlock(rd.ShaderStage.Vertex, i, 0)
                rid = int(b.descriptor.resource)
                if rid:
                    data = bytes(c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, min(cb.byteSize, 208)))
                    if len(data) >= 128:
                        obj_rows = [struct.unpack_from("<4f", data, r * 16) for r in range(len(data) // 16)]
                        pos = (obj_rows[4][3], obj_rows[5][3], obj_rows[6][3])
                        if eye is None and len(obj_rows) > 9 and obj_rows[4][0] != 1.0:
                            eye = obj_rows[9][:3]
                break
        # the bone palette (VSBones: 32 x 3x4 model-space bones at 0, the previous frame's at +1536): how far its bones moved
        # since the last frame (0 = still; a static prop drawn through the skinned path keeps its palette, characters move)
        bdev = None
        for i, cb in enumerate(refl.constantBlocks):
            if "bone" in cb.name.lower():
                b = p.GetConstantBlock(rd.ShaderStage.Vertex, i, 0)
                if int(b.descriptor.resource) and cb.byteSize >= 3072:
                    data = bytes(c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, 3072))
                    if len(data) >= 3072:
                        bdev = 0.0
                        for k in range(32):
                            m = struct.unpack_from("<12f", data, k * 48)
                            q = struct.unpack_from("<12f", data, 1536 + k * 48)
                            if all(v == 0.0 for v in m) or any(not (abs(v) < 1e4) for v in m + q):
                                continue   # unused bone slot (zero or never written)
                            bdev = max(bdev, max(abs(m[j] - q[j]) for j in range(12)))
                break
        # instanced: the per-instance world rows (TEXCOORD2..4 float4 or half4), also for a single instance drawn that way
        inst_pos = []
        if inst_sems:
            rows = sorted([s for s in inst_sems if s[0] == "TEXCOORD" and s[1] in (2, 3, 4)], key=lambda s: s[1])
            if len(rows) == 3:
                slot = rows[0][2]
                vb = d.inputAssembly.vertexBuffers[slot]
                stride = vb.byteStride
                n = min(a.numInstances, MAX_INST)
                raw = bytes(c.GetBufferData(vb.resourceId, vb.byteOffset + a.instanceOffset * stride, stride * n))
                fmt = enum_name(rows[0][5].Name() if hasattr(rows[0][5], "Name") else rows[0][5])
                for k in range(n):
                    base = k * stride
                    t = []
                    for s in rows:
                        o = base + s[3]
                        if "16" in fmt or "Half" in fmt or "FLOAT16" in fmt.upper():
                            w = half(struct.unpack_from("<4H", raw, o)[3]) if o + 8 <= len(raw) else float("nan")
                        else:
                            w = struct.unpack_from("<4f", raw, o)[3] if o + 16 <= len(raw) else float("nan")
                        t.append(w)
                    inst_pos.append(tuple(t))
        rec = dict(eid=a.eventId, vs=h, n=a.numIndices, first=a.indexOffset, base=a.baseVertex, inst=max(a.numInstances, 1),
                   inst0=a.instanceOffset, ib=(int(ib.resourceId), ib.byteOffset),
                   vb=(int(vb0.resourceId), vb0.byteOffset) if vb0 is not None else (0, 0), skinned=skinned, bones=bones,
                   inst_streams=len(inst_sems), cull=cull, pos=pos, inst_pos=inst_pos, bdev=bdev)
        recs.append(rec)
        if h not in rows_logged and obj_rows is not None:
            rows_logged.add(h)
            log("", fh)
            log("VS %016x first draw EID %d (skinned %d, bones cb %d, instanced streams %d): cVSObject rows" % (
                h, a.eventId, skinned, bones, len(inst_sems)), fh)
            for r, f in enumerate(obj_rows):
                log("   [%2d] % .5g % .5g % .5g % .5g" % ((r,) + tuple(f)), fh)
    log("", fh)
    log("== G-buffer draws: %d" % len(recs), fh)
    for r in recs:
        log("EID %6d VS %016x idx %6d first %7d base %7d inst %4d ib %s vb %s sk %d bones %d bdev %s instS %d cull %-5s pos %s%s" % (
            r["eid"], r["vs"], r["n"], r["first"], r["base"], r["inst"], r["ib"], r["vb"], r["skinned"], r["bones"],
            "%.4f" % r["bdev"] if r["bdev"] is not None else "-",
            r["inst_streams"], r["cull"], "(%.2f, %.2f, %.2f)" % r["pos"] if r["pos"] else "-",
            (" inst0 (%.2f, %.2f, %.2f) .. %d" % (r["inst_pos"][0] + (len(r["inst_pos"]),))) if r["inst_pos"] else ""), fh)
    # summary
    log("", fh)
    log("== summary", fh)
    kinds = defaultdict(lambda: [0, 0, 0])
    for r in recs:
        k = ("instanced" if r["inst"] > 1 else "single") + (" skinned" if r["skinned"] else " static") + \
            (" two-sided" if r["cull"] == "NoCull" else "")
        kinds[k][0] += 1
        kinds[k][1] += r["n"] // 3 * r["inst"]
        kinds[k][2] += r["inst"]
    for k, v in sorted(kinds.items()):
        log("%-32s draws %5d objects %6d triangles %8d" % (k, v[0], v[2], v[1]), fh)
    mesh = defaultdict(list)
    for r in recs:
        mesh[(r["ib"], r["vb"], r["first"], r["base"], r["n"])].append(r)
    shared = [m for m in mesh.values() if len(m) > 1]
    log("meshes (index + vertex buffer + range): %d for %d draws; %d drawn more than once (%d draws)" % (
        len(mesh), len(recs), len(shared), sum(len(m) for m in shared)), fh)
    objs = defaultdict(list)
    nopos = 0
    for r in recs:
        if r["inst"] > 1 and r["inst_pos"]:
            for q in r["inst_pos"]:
                objs[(r["ib"], r["vb"], r["first"], r["base"], r["n"], tuple(round(x * 10) for x in q))].append(r["eid"])
        elif r["pos"] is not None:
            objs[(r["ib"], r["vb"], r["first"], r["base"], r["n"], tuple(round(x * 10) for x in r["pos"]))].append(r["eid"])
        else:
            nopos += 1
    dup = {k: v for k, v in objs.items() if len(v) > 1}
    log("objects keyed (mesh, position to 10 cm): %d; keys seen more than once: %d; draws with no position found: %d" % (
        len(objs), len(dup), nopos), fh)
    for k, v in list(dup.items())[:20]:
        log("   duplicate key idx %d at %s: EIDs %s" % (k[4], tuple(x / 10.0 for x in k[5]), v[:8]), fh)
    # LOD: the same position drawn with different meshes (another detail level of one object, or parts of one object)
    at = defaultdict(set)
    for k in objs:
        at[k[5]].add(k[:5])
    multi = {p: m for p, m in at.items() if len(m) > 1}
    log("positions holding more than one mesh (multi-part objects): %d of %d" % (len(multi), len(at)), fh)
    vs_tab = defaultdict(lambda: [0, 0, 0, 0, set()])
    for r in recs:
        v = vs_tab[r["vs"]]
        v[0] += 1
        v[1] += r["inst"]
        v[2] += r["skinned"]
        v[3] += r["cull"] == "NoCull"
        v[4].add(r["n"])
    # rigid (bones at identity) vs bent, per VS
    rig = defaultdict(lambda: [0, 0, 0.0])
    for r in recs:
        if r["bdev"] is None:
            continue
        v = rig[r["vs"]]
        v[0 if r["bdev"] < 1e-5 else 1] += 1
        v[2] = max(v[2], r["bdev"])
    log("", fh)
    log("== bone palettes per VS: draws whose bones did not move since the last frame (still), draws whose bones moved, "
        "largest move (matrix entries; translations in m)", fh)
    for h, v in sorted(rig.items(), key=lambda kv: -(kv[1][0] + kv[1][1])):
        log("VS %016x still %5d moved %5d max %.5f" % (h, v[0], v[1], v[2]), fh)
    log("", fh)
    log("== per VS: draws, objects, skinned draws, two-sided draws, index counts", fh)
    for h, v in sorted(vs_tab.items(), key=lambda kv: -kv[1][1]):
        log("VS %016x draws %5d objects %6d skinned %5d two-sided %5d idx %s" % (
            h, v[0], v[1], v[2], v[3], sorted(v[4])[:12]), fh)
    # Fox's shadow-pass casters: which of them the G-buffer did not draw (off screen), and how far
    log("", fh)
    log("== shadow-pass casters (square depth-only targets >= 2048): %d draws; eye %s" % (
        len(shadow), "(%.1f, %.1f, %.1f)" % tuple(eye) if eye is not None else "?"), fh)
    gb = set()
    for r in recs:
        if r["pos"] is not None:
            gb.add((r["ib"], r["first"], r["n"], tuple(round(x * 10) for x in r["pos"])))
    sobj = {}
    nopos_s = 0
    for r in shadow:
        if r["pos"] is None or r["inst"] > 1:
            nopos_s += 1
            continue
        k = (r["ib"], r["first"], r["n"], tuple(round(x * 10) for x in r["pos"]))
        sobj.setdefault(k, r)
    off = [k for k in sobj if k not in gb]
    log("shadow objects (index buffer + range + position): %d (+ %d draws instanced or without a position); "
        "also in the G-buffer: %d; only in the shadow pass: %d" % (len(sobj), nopos_s, len(sobj) - len(off), len(off)), fh)
    if eye is not None:
        bins = [0, 0, 0, 0, 0]
        tri = [0, 0, 0, 0, 0]
        for k in off:
            q = sobj[k]["pos"]
            dd = ((q[0] - eye[0]) ** 2 + (q[2] - eye[2]) ** 2) ** 0.5
            j = 0 if dd < 25 else (1 if dd < 50 else (2 if dd < 100 else (3 if dd < 200 else 4)))
            bins[j] += 1
            tri[j] += sobj[k]["n"] // 3
        log("only-in-shadow-pass objects by distance from the eye (0-25 / 25-50 / 50-100 / 100-200 / 200+ m): %s, "
            "triangles %s" % (bins, tri), fh)
    sizes = defaultdict(int)
    for r in shadow:
        sizes[r["size"]] += 1
    log("shadow draws per target size: %s" % dict(sizes), fh)
    # Fox's object-velocity pass: which G-buffer objects (and VS families) it draws = Fox's own "this one moves"
    log("", fh)
    gbk = {}
    for r in recs:
        if r["pos"] is not None:
            gbk[(r["ib"], r["first"], r["n"], tuple(round(x * 10) for x in r["pos"]))] = r
    vmatch = [v for v in velo if (v["ib"], v["first"], v["n"], tuple(round(x * 10) for x in v["pos"])) in gbk]
    log("== object-velocity pass: %d draws with an object position; matching a G-buffer object: %d" % (len(velo), len(vmatch)),
        fh)
    fam = defaultdict(lambda: [0, 0])
    for r in recs:
        if r["pos"] is None:
            continue
        k = (r["ib"], r["first"], r["n"], tuple(round(x * 10) for x in r["pos"]))
        moving = any((v["ib"], v["first"], v["n"], tuple(round(x * 10) for x in v["pos"])) == k for v in vmatch)
        fam[r["vs"]][1 if moving else 0] += 1
    log("per G-buffer VS: objects not in the velocity pass / in it", fh)
    for h, v in sorted(fam.items(), key=lambda kv: -(kv[1][0] + kv[1][1])):
        log("VS %016x not %5d moving %5d" % (h, v[0], v[1]), fh)
    near = defaultdict(int)
    if eye is not None:
        for v in velo:
            q = v["pos"]
            near[int(((q[0] - eye[0]) ** 2 + (q[2] - eye[2]) ** 2) ** 0.5 // 10 * 10)] += 1
    log("velocity draws by distance from the eye (10 m bins): %s" % dict(sorted(near.items())), fh)
    log("", fh)
    log("DONE_OBJID", fh)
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
