"""Where do Fox's grass copies come from? (procedural vegetation recon, 2026-10-25)

For every draw with a per-instance vertex stream: VS / PS names (from the DXBC), instance count, which buffer and offset
feeds the instances. For every such instance buffer: its size and bind flags, and every event in the frame that touches it
(CPU Map/Unmap, UpdateSubresource, copies, compute writes, stream-out), so we can tell "written by the CPU this frame",
"made on the GPU" or "loaded once and kept". Then the instances of the grass draws (world rows + sway) go to a CSV for
tools/grass_layout_stats.py.

  set MGSVCS_RDC=captures\\inbox\\africa_water.rdc
  set MGSVCS_CSV=<scratch>\\grass_africa_water.csv      (optional)
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_grass_origin.py
Writes analysis/frames/rdc_grass_origin_<capture>.txt (names, counts, event lists; no pixels).
"""

from __future__ import annotations

import os
import re
import struct
import sys
import traceback
from collections import defaultdict

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "africa_water.rdc"))
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_grass_origin_%s.txt" % NAME)
CSV = os.environ.get("MGSVCS_CSV", "")
GRASS_VS = 0x1bd79dceb3e4db32
NAME_RE = re.compile(rb"[A-Za-z0-9_]{3,80}_(?:ps|vs|cs)(?:\.hlsl)?(?![A-Za-z0-9_])")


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


def half(u):
    return struct.unpack("<e", struct.pack("<H", u))[0]


def log(line, fh):
    fh.write(line + "\n")
    fh.flush()


def scan(c):
    import renderdoc as rd
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("capture: %s" % RDC, fh)
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    sf = c.GetStructuredFile()
    names = {a.eventId: a.GetName(sf) for a in acts}
    bufs = {int(b.resourceId): b for b in c.GetBuffers()}
    shader_cache = {}

    def shader(pipe, stage):
        refl = pipe.GetShaderReflection(stage)
        if refl is None:
            return 0, "-", None
        k = int(refl.resourceId)
        if k not in shader_cache:
            raw = bytes(refl.rawBytes)
            found = NAME_RE.findall(raw)
            files = [n for n in found if n.endswith(b".hlsl")]
            pick = files or sorted(found, key=len)
            shader_cache[k] = (fnv1a64(raw), pick[0].decode() if pick else "?")
        h, n = shader_cache[k]
        return h, n, refl

    inst_draws = []
    for a in acts:
        if not (a.flags & rd.ActionFlags.Drawcall):
            continue
        c.SetFrameEvent(a.eventId, False)
        d = c.GetD3D11PipelineState()
        lay = [l for l in d.inputAssembly.layouts if l.perInstance]
        if not lay:
            continue
        p = c.GetPipelineState()
        vh, vn, vrefl = shader(p, rd.ShaderStage.Vertex)
        ph, pn, _ = shader(p, rd.ShaderStage.Pixel)
        slot = lay[0].inputSlot
        vb = d.inputAssembly.vertexBuffers[slot]
        nrt = sum(1 for t in d.outputMerger.renderTargets if int(t.resource) != 0)
        vs_srvs = len(vrefl.readOnlyResources) if vrefl is not None else 0
        sems = ",".join("%s%d@%d+%d" % (l.semanticName, l.semanticIndex, l.inputSlot, l.byteOffset) for l in lay)
        inst_draws.append(dict(eid=a.eventId, vs=vh, vn=vn, ps=ph, pn=pn, inst=a.numInstances, inst0=a.instanceOffset,
                               idx=a.numIndices, vb=int(vb.resourceId), vbo=vb.byteOffset, stride=vb.byteStride,
                               nrt=nrt, sems=sems, vs_srvs=vs_srvs, rid=vb.resourceId, lay=lay))

    log("", fh)
    log("== instanced draws by vertex shader (pass = render-target count: 3 = G-buffer, 0 = depth/shadow)", fh)
    groups = defaultdict(list)
    for r in inst_draws:
        groups[(r["vs"], r["vn"], r["pn"], r["nrt"])].append(r)
    for (vh, vn, pn, nrt), rs in sorted(groups.items(), key=lambda kv: -sum(r["inst"] for r in kv[1])):
        log("VS %016x %-40s PS %-44s RTs %d draws %4d instances %6d stride %s VS-SRVs %d per-inst %s" % (
            vh, vn[:40], pn[:44], nrt, len(rs), sum(r["inst"] for r in rs),
            sorted({r["stride"] for r in rs}), rs[0]["vs_srvs"], rs[0]["sems"]), fh)

    log("", fh)
    log("== instance buffers: size, flags, and every event that touches them", fh)
    seen = {}
    for r in inst_draws:
        seen.setdefault(r["vb"], r["rid"])
    for vb, rid in seen.items():
        b = bufs.get(vb)
        users = [r for r in inst_draws if r["vb"] == vb]
        log("", fh)
        log("buffer %d: %s bytes, flags %s, drawn by %d draws (%s)" % (
            vb, b.length if b else "?", str(b.creationFlags) if b else "?", len(users),
            ", ".join(sorted({r["vn"] for r in users}))[:160]), fh)
        kinds = defaultdict(int)
        for u in c.GetUsage(rid):
            k = str(u.usage).replace("ResourceUsage.", "")
            kinds[k] += 1
            if k not in ("VertexBuffer",):
                log("   EID %6d %-22s %s" % (u.eventId, k, names.get(u.eventId, "")[:100]), fh)
        log("   usage totals: %s" % dict(kinds), fh)

    # the grass instances: world rows TEXCOORD2..4 + sway TEXCOORD5
    grass = [r for r in inst_draws if r["vs"] == GRASS_VS or "wave" in r["vn"].lower()]
    log("", fh)
    log("== grass draws: %d, instances %d" % (len(grass), sum(r["inst"] for r in grass)), fh)
    rows_out = []
    for r in grass:
        c.SetFrameEvent(r["eid"], False)
        by = {(l.semanticName.upper(), l.semanticIndex): l for l in r["lay"]}
        need = [("TEXCOORD", 2), ("TEXCOORD", 3), ("TEXCOORD", 4), ("TEXCOORD", 5)]
        if not all(k in by for k in need):
            log("EID %d: unexpected layout %s" % (r["eid"], r["sems"]), fh)
            continue
        n = r["inst"]
        stride = r["stride"]
        raw = bytes(c.GetBufferData(r["rid"], r["vbo"] + r["inst0"] * stride, stride * n))
        pos = []
        for k in range(n):
            vals = []
            for key in need:
                l = by[key]
                o = k * stride + l.byteOffset
                fmt = l.format.Name()
                if "16" in fmt:
                    vals.append(tuple(half(x) for x in struct.unpack_from("<4H", raw, o)))
                elif fmt.endswith("R32G32_FLOAT") or "R32G32_" in fmt and "B32" not in fmt:
                    vals.append(struct.unpack_from("<2f", raw, o) + (0.0, 0.0))
                else:
                    vals.append(struct.unpack_from("<4f", raw, o))
            m0, m1, m2, sw = vals
            rows_out.append((r["eid"], k, r["idx"]) + m0 + m1 + m2 + sw[:2])
            pos.append((m0[3], m1[3], m2[3]))
        xs = [q[0] for q in pos]
        zs = [q[2] for q in pos]
        log("EID %6d idx %3d inst %4d (first instance %6d, vb offset %8d) x %.1f..%.1f z %.1f..%.1f y %.1f..%.1f  %s / %s" % (
            r["eid"], r["idx"], n, r["inst0"], r["vbo"], min(xs), max(xs), min(zs), max(zs),
            min(q[1] for q in pos), max(q[1] for q in pos), r["vn"], r["pn"]), fh)
    if CSV and rows_out:
        with open(CSV, "w", encoding="utf-8") as f:
            f.write("eid,k,idx,m00,m01,m02,m03,m10,m11,m12,m13,m20,m21,m22,m23,phase,strength\n")
            for t in rows_out:
                f.write(",".join(("%d" % v) if i < 3 else ("%.6g" % v) for i, v in enumerate(t)) + "\n")
        log("instances written to %s" % CSV, fh)
    fh.close()
    print("DONE_GRASS")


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


def _entry(controller):
    try:
        scan(controller)
    except Exception:
        with open(OUT, "a", encoding="utf-8") as fh:
            traceback.print_exc(file=fh)
        print("FAILED_GRASS")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_entry)
    os._exit(0)
else:
    try:
        run_headless()
    except Exception:
        with open(OUT, "a", encoding="utf-8") as fh:
            traceback.print_exc(file=fh)
